/* Copyright (C) 2025 OnionHEN / LightningMods
 *
 * Adapted for PkgPathFinder from libonion_detour/source/detour.cpp
 * (GPL-3.0-or-later). See LICENSE and third_party/onion_detour.
 */

#include <onion/detour.h>
#include <onion/hotpatch.h>
#include <onion/trampoline_arena.hpp>
#include <onion/x64_relocator.h>

#include "logging.hpp"

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <sys/mman.h>
#include <unistd.h>
#include <ps5/kernel.h>

extern "C" int sceKernelMprotect(void* addr, size_t len, int prot);
extern "C" int sceKernelLoadStartModule(const char* name, size_t argc,
                                        const void* argv, uint32_t flags,
                                        uint32_t opt, int* result);
extern "C" int sceKernelDlsym(int handle, const char* symbol, void** addrp);

namespace {

constexpr int kProtRwx = PROT_READ | PROT_WRITE | PROT_EXEC;
constexpr size_t kMaxX64InstructionLength = 15;
constexpr size_t kRelocationReadLength =
    HOOK_LENGTH + kMaxX64InstructionLength - 1;

bool existing_absolute_jump_hook(const uint8_t* code, uintptr_t* hook_out) {
  static constexpr uint8_t kPrefix[] = {0xff, 0x25, 0, 0, 0, 0};
  if (!code || !hook_out)
    return false;
  if (std::memcmp(code, kPrefix, sizeof(kPrefix)) != 0)
    return false;
  uint64_t destination = 0;
  std::memcpy(&destination, code + sizeof(kPrefix), sizeof(destination));
  if (destination < 0x10000ULL || destination >= 0x0000800000000000ULL)
    return false;
  *hook_out = static_cast<uintptr_t>(destination);
  return true;
}

struct alignas(16) AtomicPatchBlock {
  uint64_t low;
  uint64_t high;
};
static_assert(sizeof(AtomicPatchBlock) == ONION_X64_ATOMIC_PATCH_SIZE);

uintptr_t page_align_down(uintptr_t addr) {
  return addr & ~static_cast<uintptr_t>(0xfff);
}

bool probe_user_mprotect() {
  alignas(16) char probe[64] = {};
  const int rc = sceKernelMprotect(probe, sizeof(probe), kProtRwx);
  PKP_LOGI("detour: sceKernelMprotect probe rc=%d", rc);
  return rc == 0;
}

int mprotect_rwx(void* addr, size_t len) {
  if (!addr || len == 0)
    return -1;
  static const bool user_ok = probe_user_mprotect();
  if (user_ok) {
    if (sceKernelMprotect(addr, len, kProtRwx) >= 0)
      return 0;
  }
  return kernel_mprotect(::getpid(), reinterpret_cast<uint64_t>(addr), len,
                         kProtRwx);
}

int mprotect_range_rwx(uintptr_t addr, size_t len) {
  const uintptr_t start = page_align_down(addr);
  const uintptr_t end = page_align_down(addr + len - 1) + 0x1000;
  return mprotect_rwx(reinterpret_cast<void*>(start),
                      static_cast<size_t>(end - start));
}

bool protect_trampoline_arena(void* address, size_t length) {
  return mprotect_rwx(address, length) == 0;
}

onion::TrampolineArena g_trampoline_arena(protect_trampoline_arena);

bool compare_exchange_patch(uintptr_t address,
                            const onion_x64_atomic_patch& patch) {
  if ((address % alignof(AtomicPatchBlock)) != 0)
    return false;
  AtomicPatchBlock expected{};
  AtomicPatchBlock desired{};
  std::memcpy(&expected, patch.expected, sizeof(expected));
  std::memcpy(&desired, patch.desired, sizeof(expected));
  unsigned char exchanged = 0;
  auto* target = reinterpret_cast<volatile AtomicPatchBlock*>(address);
  __asm__ volatile("lock; cmpxchg16b %1; sete %0"
                   : "=q"(exchanged), "+m"(*target), "+a"(expected.low),
                     "+d"(expected.high)
                   : "b"(desired.low), "c"(desired.high)
                   : "cc", "memory");
  return exchanged != 0;
}

} // namespace

bool PrepareDetour(uint64_t address, void* destination, DetourHandle* handle,
                   bool log_failure) {
  if (!address || !destination || !handle)
    return false;
  *handle = DetourHandle{};

  const size_t stub_length = ONION_X64_TRAMPOLINE_CAPACITY;
  void* executable =
      g_trampoline_arena.allocate_near(stub_length, address);
  if (!executable || !g_trampoline_arena.owns(executable)) {
    if (log_failure)
      PKP_LOGE("detour: no near trampoline for %#llx",
               static_cast<unsigned long long>(address));
    return false;
  }

  if (mprotect_range_rwx(address, kRelocationReadLength) < 0) {
    if (log_failure)
      PKP_LOGE("detour: mprotect target failed for %#llx",
               static_cast<unsigned long long>(address));
    return false;
  }

  uintptr_t chained_hook = 0;
  const uint8_t* target_code =
      reinterpret_cast<const uint8_t*>(address);
  const bool chain_existing =
      existing_absolute_jump_hook(target_code, &chained_hook);
  if (chain_existing) {
    // The target is already detoured (for example by a previous injection in
    // this process). Decoding the overwritten bytes as x86 is wrong; instead
    // make the new trampoline jump to the previous hook, producing
    // new hook -> old hook -> original function.
    uint8_t jump[HOOK_LENGTH] = {0xff, 0x25, 0, 0, 0, 0};
    const uint64_t destination = chained_hook;
    std::memcpy(jump + 6, &destination, sizeof(destination));
    std::memcpy(executable, jump, sizeof(jump));
    handle->stolen_size = HOOK_LENGTH;
    handle->emitted_size = HOOK_LENGTH;
    PKP_LOGI("detour: chaining existing detour at %#llx -> old hook %p",
             static_cast<unsigned long long>(address),
             reinterpret_cast<void*>(chained_hook));
  } else {
    onion_x64_relocate_result relocation{};
    if (!onion_x64_relocate(
            target_code, address, reinterpret_cast<uint8_t*>(executable),
            reinterpret_cast<uintptr_t>(executable), HOOK_LENGTH, stub_length,
            &relocation)) {
      if (log_failure)
        PKP_LOGE("detour: relocation failed at +%zu: %s",
                 relocation.error_offset,
                 onion_x64_relocate_error_string(relocation.error));
      return false;
    }
    handle->stolen_size = relocation.source_size;
    handle->emitted_size = relocation.trampoline_size;
  }

  handle->target = address;
  handle->destination = destination;
  handle->trampoline = executable;
  handle->trampoline_capacity = stub_length;
  if ((address % ONION_X64_ATOMIC_PATCH_SIZE) == 0) {
    onion_x64_atomic_patch patch{};
    if (!onion_x64_build_atomic_patch(
            address, reinterpret_cast<const uint8_t*>(address),
            reinterpret_cast<uintptr_t>(destination), &patch)) {
      if (log_failure)
        PKP_LOGE("detour: build patch failed");
      return false;
    }
    handle->patch = patch;
    handle->unaligned = false;
  } else {
    std::memcpy(handle->original_bytes,
                reinterpret_cast<const void*>(address), HOOK_LENGTH);
    handle->unaligned = true;
  }
  handle->prepared = true;
  return true;
}

bool CommitDetour(DetourHandle* handle, bool log_failure) {
  if (!handle || !handle->prepared || handle->committed)
    return false;
  if (handle->unaligned) {
    if (mprotect_range_rwx(handle->target, HOOK_LENGTH) < 0)
      return false;
    uint8_t patch[HOOK_LENGTH] = {0xff, 0x25, 0, 0, 0, 0};
    const uint64_t destination =
        reinterpret_cast<uint64_t>(handle->destination);
    std::memcpy(patch + 6, &destination, sizeof(destination));
    std::memcpy(reinterpret_cast<void*>(handle->target), patch, sizeof(patch));
  } else {
    if (!compare_exchange_patch(handle->target, handle->patch)) {
      if (log_failure)
        PKP_LOGE("detour: commit failed at %#llx",
                 static_cast<unsigned long long>(handle->target));
      return false;
    }
  }
  handle->committed = true;
  PKP_LOGD("detour installed: target=%#llx hook=%p trampoline=%p stolen=%zu "
           "unaligned=%d",
           static_cast<unsigned long long>(handle->target),
           handle->destination, handle->trampoline, handle->stolen_size,
           handle->unaligned ? 1 : 0);
  return true;
}

void AbortDetour(DetourHandle* handle) {
  if (handle)
    *handle = DetourHandle{};
}

bool RevertDetour(DetourHandle* handle, bool log_failure) {
  if (!handle || !handle->committed || !handle->target)
    return false;
  if (mprotect_range_rwx(handle->target, ONION_X64_ATOMIC_PATCH_SIZE) < 0) {
    if (log_failure)
      PKP_LOGE("detour: revert mprotect failed");
    return false;
  }
  if (handle->unaligned) {
    std::memcpy(reinterpret_cast<void*>(handle->target),
                handle->original_bytes, HOOK_LENGTH);
  } else {
    onion_x64_atomic_patch restore{};
    if (!onion_x64_build_restore_patch(handle->target, &handle->patch,
                                       &restore))
      return false;
    if (!compare_exchange_patch(handle->target, restore)) {
      if (log_failure)
        PKP_LOGE("detour: revert compare-exchange failed");
      return false;
    }
  }
  handle->committed = false;
  return true;
}

bool InstallDetourWithHandle(uint64_t address, void* destination,
                             void** original_storage, DetourHandle* out_handle,
                             bool log_failure) {
  DetourHandle handle{};
  if (!PrepareDetour(address, destination, &handle, log_failure))
    return false;
  if (original_storage) {
    void* trampoline = handle.trampoline;
    std::memcpy(original_storage, &trampoline, sizeof(trampoline));
  }
  if (!CommitDetour(&handle, log_failure)) {
    if (original_storage) {
      void* null_original = nullptr;
      std::memcpy(original_storage, &null_original, sizeof(null_original));
    }
    AbortDetour(&handle);
    return false;
  }
  if (out_handle)
    *out_handle = handle;
  return true;
}

void* DetourFunctionWithHandle(uint64_t address, void* destination,
                               DetourHandle* out_handle, bool log_failure) {
  DetourHandle handle{};
  if (!PrepareDetour(address, destination, &handle, log_failure))
    return nullptr;
  if (!CommitDetour(&handle, log_failure)) {
    AbortDetour(&handle);
    return nullptr;
  }
  if (out_handle)
    *out_handle = handle;
  return handle.trampoline;
}
