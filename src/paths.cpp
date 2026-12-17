#include "paths.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <limits>

namespace pkp {

bool ascii_iequals(std::string_view a, std::string_view b) {
  if (a.size() != b.size())
    return false;
  for (size_t i = 0; i < a.size(); ++i) {
    const unsigned char ca =
        static_cast<unsigned char>(std::tolower(static_cast<unsigned char>(a[i])));
    const unsigned char cb =
        static_cast<unsigned char>(std::tolower(static_cast<unsigned char>(b[i])));
    if (ca != cb)
      return false;
  }
  return true;
}

bool icase_less(std::string_view a, std::string_view b) {
  const size_t n = std::min(a.size(), b.size());
  for (size_t i = 0; i < n; ++i) {
    const unsigned char ca =
        static_cast<unsigned char>(std::tolower(static_cast<unsigned char>(a[i])));
    const unsigned char cb =
        static_cast<unsigned char>(std::tolower(static_cast<unsigned char>(b[i])));
    if (ca != cb)
      return ca < cb;
  }
  return a.size() < b.size();
}

bool has_pkg_suffix(std::string_view name) {
  if (name.size() < 5 || name.front() == '.')
    return false;
  const size_t start = name.size() - 4;
  return name[start] == '.' &&
         std::tolower(static_cast<unsigned char>(name[start + 1])) == 'p' &&
         std::tolower(static_cast<unsigned char>(name[start + 2])) == 'k' &&
         std::tolower(static_cast<unsigned char>(name[start + 3])) == 'g';
}

bool valid_entry_name(std::string_view name) {
  if (name.empty() || name.size() > 255 || name.front() == '.')
    return false;
  for (const char c : name) {
    const unsigned char uc = static_cast<unsigned char>(c);
    if (uc < 0x20 || c == '/' || c == '\\' || c == '\0')
      return false;
  }
  return true;
}

bool valid_relative_path(std::string_view rel) {
  if (rel.empty())
    return true;
  if (rel.front() == '/' || rel.back() == '/')
    return false;
  size_t start = 0;
  while (start <= rel.size()) {
    const size_t slash = rel.find('/', start);
    const std::string_view part =
        slash == std::string_view::npos ? rel.substr(start)
                                        : rel.substr(start, slash - start);
    if (!valid_entry_name(part))
      return false;
    if (slash == std::string_view::npos)
      break;
    start = slash + 1;
  }
  return true;
}

std::string join_path(std::string_view base, std::string_view child) {
  if (base.empty())
    return std::string(child);
  if (child.empty())
    return std::string(base);
  std::string out(base);
  while (out.size() > 1 && out.back() == '/')
    out.pop_back();
  while (!child.empty() && child.front() == '/')
    child.remove_prefix(1);
  if (child.empty())
    return out;
  if (out.empty())
    out = "/";
  if (out.back() != '/')
    out.push_back('/');
  out.append(child.data(), child.size());
  return out;
}

std::string system_data_path(std::string_view rel_path) {
  if (rel_path.empty())
    return "/data";
  return join_path("/data", rel_path);
}

std::string shellui_data_path(std::string_view rel_path) {
  if (rel_path.empty())
    return "/user/data";
  return join_path("/user/data", rel_path);
}

std::string shellui_path_for_system(std::string_view system_path) {
  if (system_path == "/data")
    return "/user/data";
  if (system_path.rfind("/data/", 0) == 0)
    return "/user" + std::string(system_path);
  if (system_path.rfind("/mnt/", 0) == 0)
    return "/" + std::string(system_path.substr(5));
  return std::string(system_path);
}

std::string format_byte_size(std::uint64_t bytes) {
  char buf[32] = {};
  constexpr double kKiB = 1024.0;
  constexpr double kMiB = kKiB * 1024.0;
  constexpr double kGiB = kMiB * 1024.0;
  if (bytes >= static_cast<std::uint64_t>(kGiB)) {
    std::snprintf(buf, sizeof(buf), "%.2f GB",
                  static_cast<double>(bytes) / kGiB);
  } else if (bytes >= static_cast<std::uint64_t>(kMiB)) {
    std::snprintf(buf, sizeof(buf), "%.1f MB",
                  static_cast<double>(bytes) / kMiB);
  } else if (bytes >= static_cast<std::uint64_t>(kKiB)) {
    std::snprintf(buf, sizeof(buf), "%.1f KB",
                  static_cast<double>(bytes) / kKiB);
  } else {
    std::snprintf(buf, sizeof(buf), "%llu B",
                  static_cast<unsigned long long>(bytes));
  }
  return buf;
}

std::string xml_escape(std::string_view text) {
  std::string out;
  out.reserve(text.size() + 8);
  for (const char c : text) {
    switch (c) {
    case '&':
      out += "&amp;";
      break;
    case '<':
      out += "&lt;";
      break;
    case '>':
      out += "&gt;";
      break;
    case '"':
      out += "&quot;";
      break;
    default:
      // Drop invalid XML control characters.
      if (static_cast<unsigned char>(c) >= 0x20 || c == '\t')
        out += c;
      break;
    }
  }
  return out;
}

bool parse_u64(std::string_view text, std::uint64_t* out) {
  if (!out || text.empty() || text.size() > 20)
    return false;
  std::uint64_t value = 0;
  for (const char c : text) {
    if (c < '0' || c > '9')
      return false;
    const std::uint64_t digit = static_cast<std::uint64_t>(c - '0');
    if (value > (std::numeric_limits<std::uint64_t>::max() - digit) / 10)
      return false;
    value = value * 10 + digit;
  }
  *out = value;
  return true;
}

} // namespace pkp
