#pragma once

#include <string>

namespace pkp {

/**
 * Returns the native Package Installer XML with one extra <link> child added
 * to its root page (id_pkginstaller). All native elements, ids and attributes
 * are preserved verbatim; the extra link opens the internal-storage PKG page
 * served by GetManifestResourceStream_Hook under the same pkginstaller_plugin.
 */
std::string pkg_installer_modified_xml();

} // namespace pkp
