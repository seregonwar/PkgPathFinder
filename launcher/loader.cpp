#include <onion/pt.h>
#include <onion/log.h>

#include <elf.h>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <netinet/in.h>
#include <ps5/kernel.h>
#include <ps5/nid.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <unistd.h>
#include <vector>

#include "logging.hpp"

#ifndef IPV6_2292PKTOPTIONS
#define IPV6_2292PKTOPTIONS 25
#endif

#ifndef R_X86_64_JUMP_SLOT
#define R_X86_64_JUMP_SLOT 7
#endif

namespace {

constexpr uintptr_t kPageSize = 0x1000;

uintptr_t round_pg(uintptr_t value) {
  return (value + kPageSize - 1) & ~(kPageSize - 1);
}
uintptr_t trunc_pg(uintptr_t value) { return value & ~(kPageSize - 1); }

int pflags(uint32_t flags) {
  int prot = 0;
  if (flags & PF_R) prot |= PROT_READ;
  if (flags & PF_W) prot |= PROT_WRITE;
  if (flags & PF_X) prot |= PROT_EXEC;
  return prot;
}

std::vector<uint32_t> g_target_modules;
bool g_modules_ready = false;

void collect_target_modules(pid_t pid) {
  if (g_modules_ready)
    return;
  g_modules_ready = true;
  const char* const names[] = {
      "libSceLibcInternal.sprx",
      "libkernel_sys.sprx",
      "libSceNet.sprx",
      "libkernel_web.sprx",
      "libkernel.sprx",
      "libSceSystemService.sprx",
      "libSceUserService.sprx",
      "libSceRegMgr.sprx",
      "libSceNotification.sprx",
      "libSceAppInstUtil.sprx",
  };
  for (const char* name : names) {
    uint32_t handle = 0;
    if (kernel_dynlib_handle(pid, name, &handle) == 0 && handle != 0) {
      bool duplicate = false;
      for (uint32_t existing : g_target_modules)
        duplicate |= (existing == handle);
      if (!duplicate) {
        g_target_modules.push_back(handle);
        PKP_LOGI("[loader] target module %s handle=0x%x", name, handle);
      }
    }
  }
  // OnionHEN's pt_resolve also probes these kernel module ids directly.
  for (uint32_t id : {1u, 0x2001u}) {
    bool duplicate = false;
    for (uint32_t existing : g_target_modules)
      duplicate |= (existing == id);
    if (!duplicate)
      g_target_modules.push_back(id);
  }
}

intptr_t resolve_symbol_in_target(pid_t pid, const char* name) {
  if (!name || !*name)
    return 0;
  collect_target_modules(pid);
  char nid[12] = {};
  nid_encode(name, nid);
  for (uint32_t handle : g_target_modules) {
    const intptr_t address = kernel_dynlib_resolve(pid, handle, nid);
    if (address > 0)
      return address;
  }
  return 0;
}

bool valid_ehdr(const Elf64_Ehdr* ehdr, size_t size) {
  if (!ehdr || size < sizeof(Elf64_Ehdr))
    return false;
  if (ehdr->e_ident[0] != 0x7f || ehdr->e_ident[1] != 'E' ||
      ehdr->e_ident[2] != 'L' || ehdr->e_ident[3] != 'F')
    return false;
  if (ehdr->e_phnum == 0 ||
      ehdr->e_phoff + static_cast<size_t>(ehdr->e_phnum) * sizeof(Elf64_Phdr) >
          size)
    return false;
  return true;
}

} // namespace

extern "C" intptr_t elfldr_load(pid_t pid, uint8_t* elf) {
  if (!elf) {
    PKP_LOGE("[loader] elfldr_load: null ELF");
    return 0;
  }
  const Elf64_Ehdr* ehdr = reinterpret_cast<const Elf64_Ehdr*>(elf);
  // OnionHEN's loader does not receive an ELF size; sanity-check fixed headers
  // and program/section headers are validated as far as possible.
  if (!valid_ehdr(ehdr, sizeof(Elf64_Ehdr))) {
    PKP_LOGE("[loader] elfldr_load: invalid ELF header");
    return 0;
  }
  const size_t ph_size =
      static_cast<size_t>(ehdr->e_phnum) * sizeof(Elf64_Phdr);
  if (ehdr->e_phoff + ph_size < ehdr->e_phoff) {
    PKP_LOGE("[loader] elfldr_load: phdr overflow");
    return 0;
  }
  if (ehdr->e_shnum != 0) {
    const size_t sh_size =
        static_cast<size_t>(ehdr->e_shnum) * sizeof(Elf64_Shdr);
    if (ehdr->e_shoff + sh_size < ehdr->e_shoff) {
      PKP_LOGE("[loader] elfldr_load: shdr overflow");
      return 0;
    }
  }

  const Elf64_Phdr* phdr = reinterpret_cast<const Elf64_Phdr*>(elf + ehdr->e_phoff);
  const Elf64_Shdr* shdr = reinterpret_cast<const Elf64_Shdr*>(elf + ehdr->e_shoff);

  const Elf64_Shdr* dynsym = nullptr;
  const Elf64_Shdr* dynstr = nullptr;
  if (ehdr->e_shnum > 0) {
    for (uint16_t i = 0; i < ehdr->e_shnum; ++i) {
      if (shdr[i].sh_type == SHT_DYNSYM) {
        dynsym = &shdr[i];
        if (shdr[i].sh_link < ehdr->e_shnum)
          dynstr = &shdr[shdr[i].sh_link];
        break;
      }
    }
  }

  uintptr_t min_vaddr = ~static_cast<uintptr_t>(0);
  uintptr_t max_vaddr = 0;
  for (uint16_t i = 0; i < ehdr->e_phnum; ++i) {
    if (phdr[i].p_type != PT_LOAD)
      continue;
    if (phdr[i].p_vaddr < min_vaddr)
      min_vaddr = phdr[i].p_vaddr;
    if (phdr[i].p_vaddr + phdr[i].p_memsz > max_vaddr)
      max_vaddr = phdr[i].p_vaddr + phdr[i].p_memsz;
  }
  if (min_vaddr == ~static_cast<uintptr_t>(0)) {
    PKP_LOGE("[loader] elfldr_load: no PT_LOAD segments");
    return 0;
  }

  min_vaddr = trunc_pg(min_vaddr);
  max_vaddr = round_pg(max_vaddr);
  const size_t base_size = max_vaddr - min_vaddr;
  if (base_size == 0) {
    PKP_LOGE("[loader] elfldr_load: empty image");
    return 0;
  }

  intptr_t base_addr = 0;
  int map_flags = MAP_PRIVATE | MAP_ANONYMOUS;
  if (ehdr->e_type == ET_DYN) {
    base_addr = 0;
  } else if (ehdr->e_type == ET_EXEC) {
    base_addr = static_cast<intptr_t>(min_vaddr);
    map_flags |= MAP_FIXED;
  } else {
    PKP_LOGE("[loader] elfldr_load: unsupported ELF type %u", ehdr->e_type);
    return 0;
  }

  uint8_t* mirror = static_cast<uint8_t*>(std::malloc(base_size));
  if (!mirror) {
    PKP_LOGE("[loader] elfldr_load: malloc(%zu) failed", base_size);
    return 0;
  }

  base_addr = pt_mmap(pid, base_addr, base_size, PROT_READ | PROT_WRITE,
                      map_flags, -1, 0);
  if (base_addr == -1) {
    PKP_LOGE("[loader] elfldr_load: pt_mmap failed");
    std::free(mirror);
    return 0;
  }

  // Copy PT_LOAD contents into the mirror buffer (relative to min_vaddr).
  for (uint16_t i = 0; i < ehdr->e_phnum; ++i) {
    if (phdr[i].p_type != PT_LOAD || phdr[i].p_memsz == 0 ||
        phdr[i].p_filesz == 0)
      continue;
    std::memcpy(mirror + (phdr[i].p_vaddr - min_vaddr),
                elf + phdr[i].p_offset, phdr[i].p_filesz);
  }

  bool error = false;
  if (ehdr->e_shnum == 0) {
    PKP_LOGE("[loader] elfldr_load: no section headers, cannot relocate");
    error = true;
  }

  // Apply every SHT_RELA section we find; resolve dynamic imports in target.
  for (uint16_t i = 0; i < ehdr->e_shnum && !error; ++i) {
    if (shdr[i].sh_type != SHT_RELA)
      continue;
    const Elf64_Rela* rela =
        reinterpret_cast<const Elf64_Rela*>(elf + shdr[i].sh_offset);
    const size_t count = shdr[i].sh_size / sizeof(Elf64_Rela);
    for (size_t j = 0; j < count && !error; ++j) {
      const uint32_t type =
          static_cast<uint32_t>(rela[j].r_info & 0xffffffffULL);
      const uint32_t sym_index =
          static_cast<uint32_t>(rela[j].r_info >> 32);
      uintptr_t* slot = reinterpret_cast<uintptr_t*>(
          mirror + (rela[j].r_offset - min_vaddr));
      switch (type) {
      case R_X86_64_RELATIVE:
        *slot = static_cast<uintptr_t>(base_addr) + rela[j].r_addend;
        break;
      case R_X86_64_GLOB_DAT:
      case R_X86_64_JUMP_SLOT:
      case R_X86_64_64: {
        uintptr_t value = 0;
        if (sym_index != 0 && dynsym && dynstr) {
          const Elf64_Sym* symbols =
              reinterpret_cast<const Elf64_Sym*>(elf + dynsym->sh_offset);
          const Elf64_Sym* symbol = &symbols[sym_index];
          if (symbol->st_shndx != SHN_UNDEF) {
            value = static_cast<uintptr_t>(base_addr) + symbol->st_value;
          } else {
            const char* name =
                reinterpret_cast<const char*>(elf + dynstr->sh_offset +
                                              symbol->st_name);
            const intptr_t resolved = resolve_symbol_in_target(pid, name);
            if (resolved <= 0) {
              PKP_LOGE("[loader] unresolved import: %s", name);
              error = true;
              break;
            }
            value = static_cast<uintptr_t>(resolved);
          }
        }
        *slot = value + rela[j].r_addend;
        break;
      }
      default:
        PKP_LOGE("[loader] unsupported relocation type %u at %#llx", type,
                 static_cast<unsigned long long>(rela[j].r_offset));
        error = true;
        break;
      }
    }
  }

  if (!error && pt_copyin(pid, mirror, base_addr, base_size) != 0) {
    PKP_LOGE("[loader] elfldr_load: pt_copyin failed");
    error = true;
  }

  if (!error) {
    for (uint16_t i = 0; i < ehdr->e_phnum; ++i) {
      if (phdr[i].p_type != PT_LOAD || phdr[i].p_memsz == 0)
        continue;
      const uintptr_t target =
          static_cast<uintptr_t>(base_addr) + phdr[i].p_vaddr;
      const int prot = pflags(phdr[i].p_flags);
      const uintptr_t length = round_pg(phdr[i].p_memsz);
      if (phdr[i].p_flags & PF_X) {
        if (kernel_mprotect(pid, target, length, prot) != 0) {
          PKP_LOGE("[loader] elfldr_load: kernel_mprotect failed");
          error = true;
          break;
        }
      } else if (pt_mprotect(pid, target, length, prot) != 0) {
        PKP_LOGE("[loader] elfldr_load: pt_mprotect failed");
        error = true;
        break;
      }
    }
  }

  if (!error && pt_msync(pid, base_addr, base_size, MS_SYNC) != 0) {
    PKP_LOGE("[loader] elfldr_load: pt_msync failed");
    error = true;
  }

  std::free(mirror);
  if (error) {
    pt_munmap(pid, base_addr, base_size);
    return 0;
  }
  return static_cast<intptr_t>(base_addr) +
         static_cast<intptr_t>(ehdr->e_entry);
}

extern "C" intptr_t elfldr_payload_args(pid_t pid) {
  intptr_t buf =
      pt_mmap(pid, 0, kPageSize, PROT_READ | PROT_WRITE,
              MAP_ANONYMOUS | MAP_PRIVATE, -1, 0);
  if (buf == -1)
    return 0;

  const int master_sock =
      pt_socket(pid, AF_INET6, SOCK_DGRAM, IPPROTO_UDP);
  if (master_sock < 0)
    return 0;
  pt_setint(pid, buf + 0x00, 20);
  pt_setint(pid, buf + 0x04, IPPROTO_IPV6);
  pt_setint(pid, buf + 0x08, IPV6_TCLASS);
  pt_setint(pid, buf + 0x0c, 0);
  pt_setint(pid, buf + 0x10, 0);
  pt_setint(pid, buf + 0x14, 0);
  if (pt_setsockopt(pid, master_sock, IPPROTO_IPV6, IPV6_2292PKTOPTIONS, buf,
                    24))
    return 0;

  const int victim_sock =
      pt_socket(pid, AF_INET6, SOCK_DGRAM, IPPROTO_UDP);
  if (victim_sock < 0)
    return 0;
  pt_setint(pid, buf + 0x00, 0);
  pt_setint(pid, buf + 0x04, 0);
  pt_setint(pid, buf + 0x08, 0);
  pt_setint(pid, buf + 0x0c, 0);
  pt_setint(pid, buf + 0x10, 0);
  if (pt_setsockopt(pid, victim_sock, IPPROTO_IPV6, IPV6_PKTINFO, buf, 20))
    return 0;
  if (kernel_overlap_sockets(pid, master_sock, victim_sock) != 0)
    return 0;
  if (pt_pipe(pid, buf) != 0)
    return 0;
  const int pipe0 = pt_getint(pid, buf);
  const int pipe1 = pt_getint(pid, buf + 4);

  const intptr_t args = buf;
  const intptr_t rwpipe = buf + 0x100;
  const intptr_t rwpair = buf + 0x200;
  const intptr_t kpipe_addr = kernel_get_proc_file(pid, pipe0);
  const intptr_t payloadout = buf + 0x300;
  const intptr_t getpid_addr = pt_resolve(pid, "HoLVWNanBBc");
  if (!kpipe_addr || !getpid_addr)
    return 0;

  pt_setlong(pid, args + 0x00, getpid_addr);
  pt_setlong(pid, args + 0x08, rwpipe);
  pt_setlong(pid, args + 0x10, rwpair);
  pt_setlong(pid, args + 0x18, kpipe_addr);
  pt_setlong(pid, args + 0x20, KERNEL_ADDRESS_DATA_BASE);
  pt_setlong(pid, args + 0x28, payloadout);
  pt_setint(pid, rwpipe + 0, pipe0);
  pt_setint(pid, rwpipe + 4, pipe1);
  pt_setint(pid, rwpair + 0, master_sock);
  pt_setint(pid, rwpair + 4, victim_sock);
  pt_setint(pid, payloadout, 0);
  return args;
}
