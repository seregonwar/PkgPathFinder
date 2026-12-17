#include "installer.hpp"

#include "logging.hpp"
#include "mono_api.hpp"
#include "paths.hpp"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <sys/stat.h>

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
  unsigned char unknown[6480];
};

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
    g_appinst.module_id = sceKernelLoadStartModule(
        "/system/common/lib/libSceAppInstUtil.sprx", 0, nullptr, 0, 0,
        nullptr);
    if (g_appinst.module_id < 0) {
      PKP_LOGE("installer: load libSceAppInstUtil failed: 0x%x",
               static_cast<unsigned>(g_appinst.module_id));
      return g_appinst.module_id;
    }
  }

  void* initialize = nullptr;
  int rc = sceKernelDlsym(g_appinst.module_id, "sceAppInstUtilInitialize",
                          &initialize);
  if (rc != 0 || !initialize) {
    PKP_LOGE("installer: dlsym initialize failed rc=0x%x", static_cast<unsigned>(rc));
    return rc != 0 ? rc : -2;
  }
  void* install = nullptr;
  rc = sceKernelDlsym(g_appinst.module_id, "sceAppInstUtilInstallByPackage",
                      &install);
  if (rc != 0 || !install) {
    PKP_LOGE("installer: dlsym install failed rc=0x%x", static_cast<unsigned>(rc));
    return rc != 0 ? rc : -2;
  }

  g_appinst.initialize = reinterpret_cast<InitializeFn>(initialize);
  g_appinst.install_by_package =
      reinterpret_cast<InstallByPackageFn>(install);
  rc = g_appinst.initialize();
  if (rc != 0) {
    PKP_LOGE("installer: sceAppInstUtilInitialize failed 0x%x",
             static_cast<unsigned>(rc));
    g_appinst.initialize = nullptr;
    g_appinst.install_by_package = nullptr;
    return rc;
  }
  g_appinst.initialized = true;
  return 0;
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

bool raw_appinstutil_install(const std::string& install_uri,
                             const std::string& display_name) {
  const int init_rc = resolve_appinst_api();
  if (init_rc != 0)
    return false;

  AppInstallPkgInfo pkg_info {};
  PlayGoInfo playgo {};
  MetaInfo meta {};
  meta.uri = install_uri.c_str();
  meta.ex_uri = "";
  meta.playgo_scenario_id = "";
  meta.content_id = "";
  meta.content_name = display_name.c_str();
  meta.icon_url = "";
  const int rc = g_appinst.install_by_package(&meta, &pkg_info, &playgo);
  if (rc != 0) {
    PKP_LOGE("installer: sceAppInstUtilInstallByPackage(%s) failed 0x%x",
             install_uri.c_str(), static_cast<unsigned>(rc));
    return false;
  }
  PKP_LOGI("installer: AppInstUtil accepted %s", install_uri.c_str());
  return true;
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

  // Both the native Package Installer page (SceShellCore's app installer) and
  // libSceAppInstUtil expect internal-drive packages in the /user/data view.
  const std::string install_uri = shell_path;
  PKP_LOGI("installer: installing %s (install uri %s, %lld bytes)",
           system_path.c_str(), install_uri.c_str(),
           static_cast<long long>(st.st_size));

  if (try_native_plugin_install(install_uri))
    return true;

  PKP_LOGW("installer: falling back to raw AppInstUtil call");
  if (raw_appinstutil_install(install_uri, display_name)) {
    pkp::notify_toast("PkgPathFinder: installation started (%s)",
                      display_name.c_str());
    return true;
  }
  pkp::notify_toast("PkgPathFinder: install request failed");
  return false;
}

} // namespace pkp::installer
