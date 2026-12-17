#pragma once

#include <cstdint>
#include <string>

namespace pkp::pages {

struct PkgEntry {
  std::string name;
  std::string system_path;
  std::uint64_t size_bytes = 0;
};

/** Routes PkgInstaller.data.pkgpathfinder* manifest resources to generated XML. */
bool route_resource(const std::string& resource_name, std::string* xml_out);

/** Handles custom .pkg button presses; returns true when the id belongs to us. */
bool handle_press(const std::string& element_id);

bool handle_install_press(PkgEntry& entry);

} // namespace pkp::pages
