#include "pkginstaller_xml.hpp"

namespace pkp {
namespace {

// Native Sce.Vsh.ShellUI.Legacy.dll.sprx resource at file offset 0x543d13
// (resource name: ...Settings.Plugins.PkgInstaller.data.pkginstaller.xml).
// Only the added <link id="id_pkgpathfinder_internal"> line differs from stock.
constexpr const char kNativePkgInstallerXml[] = R"XML(<?xml version="1.0" encoding="UTF-8" ?>

<system_settings version="1.0" plugin="pkginstaller_plugin">

	<!-- Package Installer -->
	<setting_list id="id_pkginstaller" title="Package Installer" restorable="false">
		<message id="id_message" title="msg_wait" busyindicator="true"/>
		<link id="id_pkgpathfinder_internal" title="Internal disk PKG search" file="PkgInstaller/data/pkgpathfinder.xml" second_title="Browse, scan and install PKG files on internal storage"/>
		<option id="_option" list_highlight="false">
			<option id="option_sort" title="msg_sort">
				<option_item id="option_sort_name_asc" title="msg_sort_name_az"/>
				<option_item id="option_sort_name_desc" title="msg_sort_name_za"/>
				<option_item id="option_sort_time" title="msg_updated"/>
			</option>
		</option>
	</setting_list>

	<setting_list id="id_install" title="Package Installer">
		<user_custom id="id_install_panel"/>
		<footer id="_footer">
		</footer>
	</setting_list>
</system_settings>
)XML";

} // namespace

std::string pkg_installer_modified_xml() { return std::string(kNativePkgInstallerXml); }

} // namespace pkp
