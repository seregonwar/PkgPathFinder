#include "hooks.hpp"

#include "installer.hpp"
#include "internal_pages.hpp"
#include "logging.hpp"
#include "mono_api.hpp"
#include "navigation.hpp"
#include "pkginstaller_xml.hpp"
#include "resources.hpp"

#include <cstdint>
#include <onion/detour.h>

namespace pkp::hooks {
namespace {

using GetManifestResourceStreamFn = MonoObject* (*)(MonoObject*, MonoString*);
using OnPressedFn = int (*)(MonoObject*, MonoObject*, MonoObject*);
using GetHandlerFn = MonoObject* (*)(MonoObject*, MonoString*);
using GetStringFn = MonoString* (*)(MonoObject*, MonoString*);

GetManifestResourceStreamFn g_orig_get_manifest = nullptr;
OnPressedFn g_orig_on_pressed = nullptr;
GetHandlerFn g_orig_get_handler = nullptr;
GetStringFn g_orig_get_string = nullptr;

MonoObject* g_generic_handler = nullptr;
uint32_t g_generic_handler_handle = 0;

MonoObject* generic_settings_handler() {
  if (g_generic_handler)
    return g_generic_handler;
  MonoImage* legacy = mono::legacy_image();
  MonoDomain* domain = mono::current_domain();
  if (!legacy || !domain || !mono::mono_class_from_name ||
      !mono::mono_class_get_method_from_name || !mono::mono_object_new ||
      !mono::mono_runtime_invoke) {
    PKP_LOGE("hooks: generic SettingsHandler prerequisites unavailable");
    return nullptr;
  }
  MonoClass* klass = mono::mono_class_from_name(
      legacy, "Sce.Vsh.ShellUI.Settings.CoreUI3", "SettingsHandler");
  if (!klass) {
    PKP_LOGE("hooks: SettingsHandler class not found");
    return nullptr;
  }
  MonoMethod* ctor =
      mono::mono_class_get_method_from_name(klass, ".ctor", 0);
  if (!ctor) {
    PKP_LOGE("hooks: SettingsHandler .ctor not found");
    return nullptr;
  }
  MonoObject* object = mono::mono_object_new(domain, klass);
  if (!object) {
    PKP_LOGE("hooks: SettingsHandler allocation failed");
    return nullptr;
  }
  MonoObject* exception = nullptr;
  mono::mono_runtime_invoke(ctor, object, nullptr, &exception);
  if (exception) {
    PKP_LOGE("hooks: SettingsHandler .ctor threw (exc=%p)",
             static_cast<void*>(exception));
    return nullptr;
  }
  if (mono::mono_gchandle_new)
    g_generic_handler_handle = mono::mono_gchandle_new(object, 1);
  g_generic_handler = object;
  PKP_LOGI("hooks: created generic SettingsHandler for custom pages");
  return object;
}

bool hook_method(const char* tag, MonoImage* image, const char* name_space,
                 const char* klass_name, const char* method_name, int argc,
                 void* hook, void** original, bool required) {
  if (!image) {
    if (required)
      PKP_LOGE("hook %s: image unavailable", tag);
    return false;
  }
  MonoClass* klass = mono::mono_class_from_name(image, name_space, klass_name);
  if (!klass) {
    if (required)
      PKP_LOGE("hook %s: class %s.%s not found", tag, name_space, klass_name);
    return false;
  }
  MonoMethod* method = mono::mono_class_get_method_from_name(
      klass, method_name, argc);
  if (!method) {
    if (required)
      PKP_LOGE("hook %s: method %s(%d) not found", tag, method_name, argc);
    return false;
  }
  void* address = mono::compile_method(method);
  if (!address) {
    if (required)
      PKP_LOGE("hook %s: mono_compile_method returned null", tag);
    return false;
  }
  DetourHandle handle{};
  if (!InstallDetourWithHandle(reinterpret_cast<uint64_t>(address), hook,
                               original, &handle, required)) {
    if (required)
      PKP_LOGE("hook %s: detour failed at %p", tag, address);
    return false;
  }
  PKP_LOGI("hook %s: installed at %p -> %p (trampoline %p)", tag, address,
           hook, original ? *original : nullptr);
  return true;
}

MonoObject* GetManifestResourceStream_Hook(MonoObject* instance,
                                            MonoString* file_name) {
  if (!file_name)
    return g_orig_get_manifest ? g_orig_get_manifest(instance, file_name)
                               : nullptr;
  const std::string resource = mono::string_text(file_name);
  if (resource.empty())
    return g_orig_get_manifest ? g_orig_get_manifest(instance, file_name)
                               : nullptr;

  std::string xml;
  bool ours = false;
  if (resource == kPkgInstallerXmlResource) {
    xml = pkg_installer_modified_xml();
    ours = true;
    PKP_LOGI("manifest: serving modified native Package Installer XML");
  } else if (pages::route_resource(resource, &xml)) {
    ours = true;
  }

  if (!ours)
    return g_orig_get_manifest ? g_orig_get_manifest(instance, file_name)
                               : nullptr;

  MonoObject* stream = nullptr;
  if (mono::create_memory_stream(xml, mono::current_domain(), &stream))
    return stream;

  PKP_LOGE("manifest: failed to build MemoryStream for %s", resource.c_str());
  return g_orig_get_manifest ? g_orig_get_manifest(instance, file_name)
                             : nullptr;
}

int OnPressed_Hook(MonoObject* instance, MonoObject* element, MonoObject* event) {
  if (element) {
    const std::string id = mono::property_string(element, "Id");
    if (id == "id_pkgpathfinder_internal") {
      // PageDefault treats any link press on id_pkginstaller as an install
      // target. Consume the press and open our page through UIManager instead.
      if (navigation::push_resource("PkgInstaller/data/pkgpathfinder.xml")) {
        PKP_LOGI("press: opened Internal disk PKG search");
        return 0;
      }
      PKP_LOGE("press: failed to open Internal disk PKG search");
      pkp::notify_toast("PkgPathFinder: navigation unavailable");
      return 0;
    }
    if (!id.empty() && pages::handle_press(id)) {
      PKP_LOGD("press: consumed %s", id.c_str());
      return 0;
    }
  }
  return g_orig_on_pressed
             ? g_orig_on_pressed(instance, element, event)
             : 0;
}

MonoObject* GetHandler_Hook(MonoObject* instance, MonoString* id) {
  if (instance)
    installer::note_plugin_instance(instance);
  if (id) {
    const std::string page_id = mono::string_text(id);
    if (page_id.rfind("id_pkgpathfinder_", 0) == 0) {
      if (MonoObject* handler = generic_settings_handler())
        return handler;
      PKP_LOGE("hooks: no generic handler for custom page %s",
               page_id.c_str());
    } else if (page_id == "id_install" || page_id == "id_pkginstaller") {
      PKP_LOGD("hooks: native PageInstaller handler requested for %s",
               page_id.c_str());
    }
  }
  return g_orig_get_handler ? g_orig_get_handler(instance, id) : nullptr;
}

MonoString* GetString_Hook(MonoObject* instance, MonoString* source) {
  if (!source)
    return g_orig_get_string ? g_orig_get_string(instance, source) : source;
  const std::string key = mono::string_text(source);
  if (key.rfind("msg_", 0) != 0)
    return source;
  return g_orig_get_string ? g_orig_get_string(instance, source) : source;
}

} // namespace

bool install_all() {
  mono::ensure_thread_attached();
  MonoImage* legacy = mono::legacy_image();
  MonoImage* mscorlib = mono::mscorlib_image();
  if (!legacy || !mscorlib) {
    PKP_LOGE("hooks: Mono images unavailable");
    return false;
  }

  bool ok = true;

  // RuntimeAssembly on 4.00+ (Assembly on 3.xx).
  if (!hook_method("GetManifestResourceStream", mscorlib,
                   "System.Reflection", "RuntimeAssembly",
                   "GetManifestResourceStream", 1,
                   reinterpret_cast<void*>(&GetManifestResourceStream_Hook),
                   reinterpret_cast<void**>(&g_orig_get_manifest), false) ||
      !g_orig_get_manifest) {
    if (!hook_method("GetManifestResourceStream.Assembly", mscorlib,
                     "System.Reflection", "Assembly",
                     "GetManifestResourceStream", 1,
                     reinterpret_cast<void*>(&GetManifestResourceStream_Hook),
                     reinterpret_cast<void**>(&g_orig_get_manifest), true))
      ok = false;
  }

  if (!hook_method("SettingPage.OnPressed", legacy,
                   "Sce.Vsh.ShellUI.Settings.CoreUI3", "SettingPage",
                   "OnPressed", 2, reinterpret_cast<void*>(&OnPressed_Hook),
                   reinterpret_cast<void**>(&g_orig_on_pressed), true))
    ok = false;

  if (!hook_method("SettingsPlugin.GetString", legacy,
                   "Sce.Vsh.ShellUI.Settings.CoreUI3", "SettingsPlugin",
                   "GetString", 1, reinterpret_cast<void*>(&GetString_Hook),
                   reinterpret_cast<void**>(&g_orig_get_string), false))
    PKP_LOGW("hooks: SettingsPlugin.GetString hook unavailable");

  if (!hook_method("PkgInstallerUI3.Plugin.GetHandler", legacy,
                   "Sce.Vsh.ShellUI.Settings.PkgInstallerUI3", "Plugin",
                   "GetHandler", 1, reinterpret_cast<void*>(&GetHandler_Hook),
                   reinterpret_cast<void**>(&g_orig_get_handler), false))
    PKP_LOGW("hooks: Plugin.GetHandler hook unavailable");

  if (!installer::initialize(legacy))
    PKP_LOGW("hooks: native SetInstallTarget unavailable; raw AppInstUtil fallback only");

  return ok;
}

} // namespace pkp::hooks
