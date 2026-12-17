#pragma once

#include <cstdint>
#include <string>
#include <string_view>

namespace pkp {

bool ascii_iequals(std::string_view a, std::string_view b);
bool icase_less(std::string_view a, std::string_view b);
bool has_pkg_suffix(std::string_view name);
bool valid_entry_name(std::string_view name);
bool valid_relative_path(std::string_view rel);
std::string join_path(std::string_view base, std::string_view child);
std::string system_data_path(std::string_view rel_path);
std::string shellui_data_path(std::string_view rel_path);
std::string shellui_path_for_system(std::string_view system_path);
std::string format_byte_size(std::uint64_t bytes);
std::string xml_escape(std::string_view text);
bool parse_u64(std::string_view text, std::uint64_t* out);

} // namespace pkp
