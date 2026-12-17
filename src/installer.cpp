#include "installer.hpp"

#include "logging.hpp"
#include "mono_api.hpp"
#include "paths.hpp"

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <ps5/kernel.h>
#include <sys/stat.h>
#include <unistd.h>

extern "C" int sceKernelLoadStartModule(const char* name, std::size_t argc,
                                        const void* argv, std::uint32_t flags,
                                        std::uint32_t opt, int* result);
extern "C" int sceKernelDlsym(int handle, const char* symbol, void** addrp);

namespace pkp::installer {
namespace {

constexpr std::size_t kMaxPathLength = 512;
constexpr std::size_t kNumLanguages = 30;
constexpr std::size_t kNumPlayGoIds = 64;
constexpr std::size_t kContentIdSize = 0x30;
constexpr std::size_t kLanguageSize = 8;
constexpr std::size_t kScenarioIdSize = 3;

// Sony's installer service reads internal-drive packages through the
// /user/data view (not the sandboxed /data alias). On 13.60 it also reads the
// eight qwords following icon_url, so the whole ABI block must be zeroed.
struct MetaInfo {
  const char* uri;
  const char* ex_uri;
  const char* playgo_scenario_id;
  const char* content_id;
  const char* content_name;
  const char* icon_url;
  std::uint64_t tail[8];
};

struct AppInstallPkgInfo {
  char content_id[kContentIdSize];
  int content_type;
  int content_platform;
};

struct PlayGoInfo {
  char languages[kNumLanguages][kLanguageSize];
  char playgo_scenario_ids[kNumPlayGoIds][kScenarioIdSize];
  char content_ids[kNumPlayGoIds][kContentIdSize];
  // Verified PS5 AppInstUtil ABI: 0x2708 bytes total.
  unsigned char unknown[6488];
};
static_assert(sizeof(PlayGoInfo) == 0x2708, "PlayGoInfo ABI size mismatch");

using InitializeFn = int (*)();
using InstallByPackageFn = int (*)(MetaInfo*, AppInstallPkgInfo*, PlayGoInfo*);

struct AppInstApi {
  int module_id = -1;
  InitializeFn initialize = nullptr;
  InstallByPackageFn install_by_package = nullptr;
  bool initialized = false;
};

AppInstApi g_appinst;

MonoClass* g_plugin_class = nullptr;
MonoMethod* g_set_install_target = nullptr;
MonoObject* g_plugin_object = nullptr;
std::uint32_t g_plugin_handle = 0;

bool valid_path(const std::string& path) {
  return !path.empty() && path.size() <= kMaxPathLength && path.front() == '/' &&
         path.find_first_of(",\r\n") == std::string::npos;
}

int resolve_appinst_api() {
  if (g_appinst.initialized)
    return 0;
  if (g_appinst.module_id < 0) {
    // libSceAppInstUtil.sprx is already loaded in SceShellUI; resolving it
    // via sceKernelLoadStartModule fails with ENOENT under the vsh sandbox.
    uint32_t handle = 0;
    if (kernel_dynlib_handle(::getpid(), "libSceAppInstUtil.sprx", &handle) == 0 &&
        handle != 0) {
      g_appinst.module_id = static_cast<int>(handle);
      PKP_LOGI("installer: using loaded libSceAppInstUtil handle=0x%x", handle);
    } else {
      PKP_LOGW("installer: libSceAppInstUtil handle lookup failed, trying load");
      g_appinst.module_id = sceKernelLoadStartModule(
          "/system/common/lib/libSceAppInstUtil.sprx", 0, nullptr, 0, 0,
          nullptr);
      if (g_appinst.module_id < 0) {
        g_appinst.module_id = sceKernelLoadStartModule(
            "/system_ex/common/lib/libSceAppInstUtil.sprx", 0, nullptr, 0, 0,
            nullptr);
      }
      if (g_appinst.module_id < 0) {
        PKP_LOGE("installer: load libSceAppInstUtil failed: 0x%x",
                 static_cast<unsigned>(g_appinst.module_id));
        return g_appinst.module_id;
      }
      PKP_LOGI("installer: loaded libSceAppInstUtil handle=0x%x",
               static_cast<unsigned>(g_appinst.module_id));
    }
  }

  const pid_t pid = ::getpid();
  const uint32_t handle = static_cast<uint32_t>(g_appinst.module_id);
  const intptr_t initialize_addr =
      kernel_dynlib_dlsym(pid, handle, "sceAppInstUtilInitialize");
  if (initialize_addr <= 0) {
    PKP_LOGE("installer: dlsym initialize failed (%#llx)",
             static_cast<unsigned long long>(initialize_addr));
    return -2;
  }
  const intptr_t install_addr =
      kernel_dynlib_dlsym(pid, handle, "sceAppInstUtilInstallByPackage");
  if (install_addr <= 0) {
    PKP_LOGE("installer: dlsym install failed (%#llx)",
             static_cast<unsigned long long>(install_addr));
    return -2;
  }

  g_appinst.initialize = reinterpret_cast<InitializeFn>(initialize_addr);
  g_appinst.install_by_package =
      reinterpret_cast<InstallByPackageFn>(install_addr);
  const int rc = g_appinst.initialize();
  // ShellUI may already have initialized AppInstUtil; do not abort on a
  // non-zero return (typically "already initialized"). The install call below
  // will report the real error if initialization really failed.
  if (rc != 0)
    PKP_LOGW("installer: sceAppInstUtilInitialize returned 0x%x; trying install anyway",
             static_cast<unsigned>(rc));
  g_appinst.initialized = true;
  return 0;
}

std::uint16_t read_le16(const unsigned char* p) {
  return static_cast<std::uint16_t>(p[0] | (p[1] << 8));
}

std::uint16_t read_be16(const unsigned char* p) {
  return static_cast<std::uint16_t>((p[0] << 8) | p[1]);
}

std::uint64_t read_le64(const unsigned char* p) {
  std::uint64_t value = 0;
  for (int i = 0; i < 8; ++i)
    value |= static_cast<std::uint64_t>(p[i]) << (i * 8);
  return value;
}

std::string magic_hex(const unsigned char* p, size_t n = 4) {
  char text[32] = {};
  size_t pos = 0;
  for (size_t i = 0; i < n && pos + 2 < sizeof(text); ++i) {
    const int added =
        std::snprintf(text + pos, sizeof(text) - pos, "%02x", p[i]);
    if (added <= 0)
      break;
    pos += static_cast<size_t>(added);
  }
  return std::string(text, pos);
}

bool read_pkg_content_id(const std::string& shell_path,
                         std::string* content_id) {
  if (!content_id)
    return false;
  content_id->clear();
  const int fd = ::open(shell_path.c_str(), O_RDONLY);
  if (fd < 0)
    return false;
  unsigned char header[0x40 + 36] = {};
  const ssize_t got = ::read(fd, header, sizeof(header));
  ::close(fd);
  if (got != static_cast<ssize_t>(sizeof(header)))
    return false;
  // PS5 packages start with \x7fFIH and have no content id in the header;
  // PS4 packages start with \x7fCNT and carry it at 0x40.
  if (std::memcmp(header, "\x7f" "FIH", 4) == 0)
    return false;
  if (std::memcmp(header, "\x7f" "CNT", 4) != 0)
    return false;
  content_id->assign(reinterpret_cast<const char*>(header + 0x40), 36);
  return true;
}

// Log the package container headers so a rejected install (for example
// 0x80f00100 from AppSubcontainerGetNpDrmContentInfo) can be told apart from
// an ABI/path problem without needing the console's klog. AppInstUtil expects
// the NP DRM content container (\x7fCNT) either at offset 0 (PS4 package) or at
// the offset named by the PS5 FIH/LIH header.
void log_pkg_header(const std::string& shell_path, long long file_size) {
  const int fd = ::open(shell_path.c_str(), O_RDONLY);
  if (fd < 0) {
    PKP_LOGW("installer: header inspect open failed");
    return;
  }
  unsigned char head[0x60] = {};
  const ssize_t got = ::pread(fd, head, sizeof(head), 0);
  if (got < 0x60) {
    PKP_LOGW("installer: header inspect short read (%ld)",
             static_cast<long>(got));
    ::close(fd);
    return;
  }
  const std::string magic = magic_hex(head);
  if (std::memcmp(head, "\x7f" "FIH", 4) == 0) {
    const std::uint16_t version = read_le16(head + 6);
    const std::uint64_t pfs_off = read_le64(head + 0x10);
    const std::uint64_t pfs_size = read_le64(head + 0x18);
    const std::uint64_t cnt_off = read_le64(head + 0x58);
    unsigned char cnt_magic[4] = {};
    const ssize_t cnt_got = ::pread(fd, cnt_magic, sizeof(cnt_magic),
                                    static_cast<off_t>(cnt_off));
    PKP_LOGI("installer: PKG header magic=%s FIH signed=0x%02x version=%u "
             "pfs=0x%llx+0x%llx cnt=0x%llx cnt_magic=%s (size=%lld)",
             magic.c_str(), head[5], version,
             static_cast<unsigned long long>(pfs_off),
             static_cast<unsigned long long>(pfs_size),
             static_cast<unsigned long long>(cnt_off),
             cnt_got == 4 ? magic_hex(cnt_magic).c_str() : "short",
             file_size);
  } else if (std::memcmp(head, "\x7f" "LIH", 4) == 0) {
    const std::uint16_t version = read_le16(head + 6);
    const std::uint64_t cnt_off = read_le64(head + 0x30);
    unsigned char cnt_magic[4] = {};
    const ssize_t cnt_got = ::pread(fd, cnt_magic, sizeof(cnt_magic),
                                    static_cast<off_t>(cnt_off));
    PKP_LOGI("installer: PKG header magic=%s LIH version=%u cnt=0x%llx "
             "cnt_magic=%s (size=%lld)",
             magic.c_str(), version,
             static_cast<unsigned long long>(cnt_off),
             cnt_got == 4 ? magic_hex(cnt_magic).c_str() : "short",
             file_size);
  } else if (std::memcmp(head, "\x7f" "CNT", 4) == 0) {
    const std::uint16_t version = read_be16(head + 6);
    PKP_LOGI("installer: PKG header magic=%s CNT be_version=%u (size=%lld)",
             magic.c_str(), version, file_size);
  } else {
    PKP_LOGW("installer: PKG header magic=%s unknown (size=%lld)",
             magic.c_str(), file_size);
  }
  ::close(fd);
}

} // namespace

bool initialize(MonoImage* legacy_image) {
  if (!legacy_image)
    return false;
  g_plugin_class = mono::mono_class_from_name(
      legacy_image, "Sce.Vsh.ShellUI.Settings.PkgInstallerUI3", "Plugin");
  if (!g_plugin_class) {
    PKP_LOGE("installer: PkgInstallerUI3.Plugin class not found");
    return false;
  }
  g_set_install_target = mono::find_method(
      g_plugin_class,
      "Sce.Vsh.ShellUI.Settings.PkgInstallerUI3.Plugin:SetInstallTarget(string)");
  if (!g_set_install_target) {
    PKP_LOGE("installer: Plugin.SetInstallTarget(string) not found");
    return false;
  }
  PKP_LOGI("installer: native plugin method resolved: %p",
           static_cast<void*>(g_set_install_target));
  return true;
}

void note_plugin_instance(MonoObject* plugin) {
  if (!plugin || plugin == g_plugin_object)
    return;
  if (g_plugin_handle != 0 && mono::mono_gchandle_free)
    mono::mono_gchandle_free(g_plugin_handle);
  g_plugin_handle = mono::mono_gchandle_new ? mono::mono_gchandle_new(plugin, 1)
                                            : 0;
  g_plugin_object = plugin;
  PKP_LOGI("installer: captured native Package Installer plugin instance %p",
           static_cast<void*>(plugin));
}

bool try_native_plugin_install(const std::string& install_uri) {
  if (!g_set_install_target || !g_plugin_object) {
    PKP_LOGW("installer: native plugin instance unavailable");
    return false;
  }
  MonoString* arg = mono::new_string(install_uri.c_str());
  if (!arg) {
    PKP_LOGE("installer: mono_string_new failed");
    return false;
  }
  void* args[] = {arg};
  MonoObject* exception = nullptr;
  mono::mono_runtime_invoke(g_set_install_target, g_plugin_object, args,
                            &exception);
  if (exception) {
    PKP_LOGE("installer: SetInstallTarget threw for %s (exc=%p)",
             install_uri.c_str(), static_cast<void*>(exception));
    return false;
  }
  PKP_LOGI("installer: requested native Package Installer for %s",
           install_uri.c_str());
  return true;
}

bool raw_appinstutil_install_once(const std::string& install_uri,
                                  const std::string& display_name,
                                  const std::string& content_id, int* rc_out) {
  if (rc_out)
    *rc_out = -1;
  const int init_rc = resolve_appinst_api();
  if (init_rc != 0) {
    if (rc_out)
      *rc_out = init_rc;
    return false;
  }

  AppInstallPkgInfo pkg_info {};
  PlayGoInfo playgo {};
  MetaInfo meta {};
  meta.uri = install_uri.c_str();
  meta.ex_uri = "";
  meta.playgo_scenario_id = "";
  meta.content_id = content_id.c_str();
  meta.content_name = display_name.c_str();
  meta.icon_url = "";
  const int rc = g_appinst.install_by_package(&meta, &pkg_info, &playgo);
  if (rc != 0) {
    PKP_LOGE("installer: sceAppInstUtilInstallByPackage(%s) failed 0x%x",
             install_uri.c_str(), static_cast<unsigned>(rc));
    if (rc_out)
      *rc_out = rc;
    return false;
  }
  PKP_LOGI("installer: AppInstUtil accepted %s (content_id='%s')",
           install_uri.c_str(), content_id.c_str());
  return true;
}

bool raw_appinstutil_install(const std::string& shell_path,
                             const std::string& system_path,
                             const std::string& display_name,
                             int* last_rc) {
  std::string content_id;
  if (read_pkg_content_id(shell_path, &content_id))
    PKP_LOGI("installer: PS4 package content_id=%s", content_id.c_str());

  int rc = 0;
  if (raw_appinstutil_install_once(shell_path, display_name, content_id, &rc))
    return true;
  if (last_rc)
    *last_rc = rc;

  // Some firmware builds expect the system view of internal storage.
  if (!system_path.empty() && system_path != shell_path) {
    PKP_LOGW("installer: retrying AppInstUtil with system path %s",
             system_path.c_str());
    if (raw_appinstutil_install_once(system_path, display_name, content_id,
                                     &rc))
      return true;
    if (last_rc)
      *last_rc = rc;
  }
  return false;
}

bool request_install(const std::string& system_path,
                     const std::string& display_name) {
  if (!valid_path(system_path) || system_path.rfind("/data/", 0) != 0 ||
      !has_pkg_suffix(display_name)) {
    pkp::notify_toast("PkgPathFinder: invalid PKG path");
    return false;
  }

  const std::string shell_path = shellui_path_for_system(system_path);
  struct stat st {};
  if (::stat(shell_path.c_str(), &st) != 0 || !S_ISREG(st.st_mode) ||
      st.st_size <= 0) {
    PKP_LOGE("installer: PKG missing or invalid: %s -> %s", system_path.c_str(),
             shell_path.c_str());
    pkp::notify_toast("PkgPathFinder: PKG not found");
    return false;
  }

  log_pkg_header(shell_path, static_cast<long long>(st.st_size));

  // SceShellCore's AppPromoter/AppInstaller reads the system path (/data/...).
  PKP_LOGI("installer: installing %s (shell uri %s, %lld bytes)",
           system_path.c_str(), shell_path.c_str(),
           static_cast<long long>(st.st_size));

  int raw_rc = 0;
  if (raw_appinstutil_install(shell_path, system_path, display_name, &raw_rc)) {
    pkp::log_line(pkp::LogLevel::Info,
                  "installer: installation request accepted for %s",
                  display_name.c_str());
    pkp::notify_toast("PkgPathFinder: installation started (%s)",
                      display_name.c_str());
    return true;
  }

  PKP_LOGW("installer: raw AppInstUtil failed (0x%x), trying native plugin",
           static_cast<unsigned>(raw_rc));
  if (try_native_plugin_install(system_path)) {
    pkp::log_line(pkp::LogLevel::Info,
                  "installer: native Package Installer requested for %s",
                  system_path.c_str());
    pkp::notify_toast("PkgPathFinder: native installer requested (%s)",
                      display_name.c_str());
    return true;
  }

  pkp::notify_toast("PkgPathFinder: install failed 0x%x",
                    static_cast<unsigned>(raw_rc));
  return false;
}

} // namespace pkp::installer
