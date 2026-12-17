#pragma once

#include <string>

struct MonoMethod;
struct MonoObject;
struct MonoImage;

namespace pkp::installer {

/** Resolves PkgInstallerUI3.Plugin.SetInstallTarget(string) from Legacy. */
bool initialize(MonoImage* legacy_image);

/** Called from the Plugin.GetHandler hook to remember the live plugin object. */
void note_plugin_instance(MonoObject* plugin);

/** Native Package Installer integration first, native AppInstUtil fallback. */
bool request_install(const std::string& system_path,
                     const std::string& display_name);

bool try_native_plugin_install(const std::string& system_path);
bool raw_appinstutil_install(const std::string& system_path,
                             const std::string& display_name);

} // namespace pkp::installer
