#include "internal_pages.hpp"

#include "installer.hpp"
#include "logging.hpp"
#include "paths.hpp"
#include "resources.hpp"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <map>
#include <string_view>
#include <sys/stat.h>
#include <utility>
#include <vector>

namespace pkp::pages {
namespace {

constexpr const char* kRootPageId = "id_pkgpathfinder_page_root";
constexpr const char* kDirLinkPrefix = "id_pkgpathfinder_dir_";
constexpr const char* kFileButtonPrefix = "id_pkgpathfinder_file_";
constexpr const char* kResultButtonPrefix = "id_pkgpathfinder_result_";
constexpr const char* kNodeFilePrefix = "PkgInstaller/data/pkgpathfinder_node_";
constexpr const char* kPkgDataRelPrefix = "PkgInstaller/data/";

constexpr std::size_t kMaxListingEntries = 200;
constexpr std::size_t kMaxExaminedPerDir = 4000;
constexpr std::size_t kMaxScanEntries = 20000;
constexpr std::size_t kMaxScanDirs = 400;
constexpr std::size_t kMaxScanDepth = 10;
constexpr std::size_t kMaxScanResults = 128;

std::map<std::uint64_t, std::string> g_node_rel;
std::map<std::string, std::uint64_t> g_rel_token;
std::map<std::uint64_t, std::vector<PkgEntry>> g_node_files;
std::vector<PkgEntry> g_results;
std::uint64_t g_next_token = 2;

void ensure_root_token() {
  if (g_rel_token.empty()) {
    g_rel_token.emplace("", 1);
    g_node_rel.emplace(1, "");
  }
}

std::uint64_t token_for_rel(const std::string& rel) {
  ensure_root_token();
  const auto found = g_rel_token.find(rel);
  if (found != g_rel_token.end())
    return found->second;
  const std::uint64_t token = g_next_token++;
  g_rel_token.emplace(rel, token);
  g_node_rel.emplace(token, rel);
  return token;
}

std::string dir_resource_file(std::uint64_t token) {
  return std::string(kPkgDataRelPrefix) + "pkgpathfinder_node_" +
         std::to_string(token) + ".xml";
}

void append_label(std::string& out, std::string_view id,
                  std::string_view title) {
  out += "  <label id=\"";
  out += xml_escape(id);
  out += "\" title=\"";
  out += xml_escape(title);
  out += "\" style=\"left\"/>\n";
}

void append_link(std::string& out, std::string_view id,
                 std::string_view title, std::string_view file,
                 std::string_view second_title) {
  out += "  <link id=\"";
  out += xml_escape(id);
  out += "\" title=\"";
  out += xml_escape(title);
  out += "\" file=\"";
  out += xml_escape(file);
  out += "\" second_title=\"";
  out += xml_escape(second_title);
  out += "\"/>\n";
}

void append_button(std::string& out, std::string_view id,
                   std::string_view title, std::string_view second_title,
                   std::string_view confirm, std::string_view confirm_phrase) {
  out += "  <button id=\"";
  out += xml_escape(id);
  out += "\" title=\"";
  out += xml_escape(title);
  out += "\" second_title=\"";
  out += xml_escape(second_title);
  out += "\" confirm=\"";
  out += xml_escape(confirm);
  out += "\" confirm_phrase=\"";
  out += xml_escape(confirm_phrase);
  out += "\"/>\n";
}

std::string page_begin(std::string_view id, std::string_view title) {
  std::string out;
  out.reserve(1024);
  out += "<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n";
  // Dynamic pages are rendered with the generic Debug Settings handler, which
  // accepts arbitrary setting_list ids (unlike the Package Installer plugin,
  // whose GetHandler only knows id_pkginstaller/id_install).
  out += "<system_settings version=\"1.0\" plugin=\"debug_settings_plugin\">\n";
  out += "  <setting_list id=\"";
  out += xml_escape(id);
  out += "\" title=\"";
  out += xml_escape(title);
  out += "\" restorable=\"false\">\n";
  return out;
}

std::string page_end(std::string out) {
  out += "  </setting_list>\n";
  out += "</system_settings>\n";
  return out;
}

std::string message_page(std::string_view id, std::string_view title,
                         std::string_view message) {
  std::string out = page_begin(id, title);
  append_label(out, "id_pkgpathfinder_message", message);
  return page_end(std::move(out));
}

struct Listing {
  bool accessible = false;
  bool truncated = false;
  std::vector<std::string> dirs;
  std::vector<PkgEntry> files;
};

Listing list_internal_dir(const std::string& rel) {
  Listing result;
  const std::string shell_dir = shellui_data_path(rel);
  DIR* dir = ::opendir(shell_dir.c_str());
  if (!dir) {
    PKP_LOGW("pages: opendir(%s) failed errno=%d", shell_dir.c_str(), errno);
    return result;
  }
  result.accessible = true;
  std::size_t examined = 0;
  std::size_t kept = 0;
  while (const struct dirent* ent = ::readdir(dir)) {
    if (++examined > kMaxExaminedPerDir) {
      result.truncated = true;
      break;
    }
    const std::string_view name(ent->d_name);
    if (!valid_entry_name(name))
      continue;
    const std::string full = join_path(shell_dir, name);
    struct stat st {};
    if (::lstat(full.c_str(), &st) != 0)
      continue;
    if (S_ISLNK(st.st_mode))
      continue;
    if (S_ISDIR(st.st_mode)) {
      if (kept >= kMaxListingEntries) {
        result.truncated = true;
        continue;
      }
      result.dirs.emplace_back(name);
      ++kept;
    } else if (S_ISREG(st.st_mode) && has_pkg_suffix(name)) {
      if (kept >= kMaxListingEntries) {
        result.truncated = true;
        continue;
      }
      PkgEntry entry;
      entry.name.assign(name.data(), name.size());
      entry.system_path = system_data_path(
          rel.empty() ? std::string(entry.name) : rel + "/" + entry.name);
      entry.size_bytes =
          st.st_size > 0 ? static_cast<std::uint64_t>(st.st_size) : 0;
      result.files.emplace_back(std::move(entry));
      ++kept;
    }
  }
  ::closedir(dir);

  std::sort(result.dirs.begin(), result.dirs.end(), icase_less);
  std::sort(result.files.begin(), result.files.end(),
            [](const PkgEntry& a, const PkgEntry& b) {
              return icase_less(a.name, b.name);
            });
  return result;
}

std::string build_root_xml() {
  ensure_root_token();
  std::string out = page_begin(kRootPageId, "Package Installer - Internal disk");
  append_label(out, "id_pkgpathfinder_hint",
               "Search and install .pkg files from folders on the internal disk (/data).");
  append_link(out, "id_pkgpathfinder_browse", "Browse internal storage",
              dir_resource_file(1),
              "Open /data and choose folders or .pkg files");
  append_link(out, "id_pkgpathfinder_scan", "Scan internal storage for PKG",
              "PkgInstaller/data/pkgpathfinder_results.xml",
              "Recursive search for .pkg files under /data");
  return page_end(std::move(out));
}

std::string build_node_xml(std::uint64_t token) {
  ensure_root_token();
  const auto found = g_node_rel.find(token);
  if (found == g_node_rel.end()) {
    return message_page("id_pkgpathfinder_node_missing",
                        "Internal storage",
                        "This folder is no longer available.");
  }
  const std::string rel = found->second;
  const std::string title =
      rel.empty() ? std::string("/data") : "/data/" + rel;
  const std::string page_id = "id_pkgpathfinder_node_" + std::to_string(token);
  std::string out = page_begin(page_id, title);

  Listing listing = list_internal_dir(rel);
  if (!listing.accessible) {
    append_label(out, "id_pkgpathfinder_inaccessible",
                 "This folder cannot be read.");
    return page_end(std::move(out));
  }

  std::size_t kept = 0;
  for (const std::string& name : listing.dirs) {
    const std::string child_rel = rel.empty() ? name : rel + "/" + name;
    const std::uint64_t child_token = token_for_rel(child_rel);
    append_link(out, std::string(kDirLinkPrefix) + std::to_string(child_token),
                name + "/", dir_resource_file(child_token), "Folder");
    ++kept;
  }

  std::vector<PkgEntry>& files = g_node_files[token];
  files.clear();
  for (const PkgEntry& entry : listing.files) {
    files.push_back(entry);
    const std::size_t index = files.size() - 1;
    append_button(out,
                  std::string(kFileButtonPrefix) + std::to_string(token) + "_" +
                      std::to_string(index),
                  entry.name,
                  format_byte_size(entry.size_bytes) + "  |  " +
                      entry.system_path,
                  "Install " + entry.name + "?",
                  "Install,Cancel");
    ++kept;
  }

  if (kept == 0)
    append_label(out, "id_pkgpathfinder_empty",
                 "No folders or .pkg files found in this folder.");
  else if (listing.truncated)
    append_label(out, "id_pkgpathfinder_truncated",
                 "Listing truncated; open a subfolder to see more.");
  return page_end(std::move(out));
}

void scan_internal_recursive(std::vector<PkgEntry>& results, bool* truncated) {
  results.clear();
  *truncated = false;
  struct Job {
    std::string rel;
    std::size_t depth = 0;
  };
  std::vector<Job> stack;
  stack.push_back({"", 0});
  std::size_t examined = 0;
  std::size_t dirs_visited = 0;
  bool stop = false;

  while (!stack.empty() && !stop) {
    Job job = std::move(stack.back());
    stack.pop_back();
    if (dirs_visited >= kMaxScanDirs) {
      *truncated = true;
      break;
    }
    const std::string shell_dir = shellui_data_path(job.rel);
    DIR* dir = ::opendir(shell_dir.c_str());
    if (!dir)
      continue;
    ++dirs_visited;
    const struct dirent* ent = nullptr;
    while ((ent = ::readdir(dir)) != nullptr) {
      if (++examined > kMaxScanEntries) {
        *truncated = true;
        stop = true;
        break;
      }
      const std::string_view name(ent->d_name);
      if (!valid_entry_name(name))
        continue;
      const std::string full = join_path(shell_dir, name);
      struct stat st {};
      if (::lstat(full.c_str(), &st) != 0)
        continue;
      if (S_ISLNK(st.st_mode))
        continue;
      const std::string child_rel =
          job.rel.empty() ? std::string(name.data(), name.size())
                          : job.rel + "/" + std::string(name.data(), name.size());
      if (S_ISDIR(st.st_mode)) {
        if (job.depth + 1 <= kMaxScanDepth)
          stack.push_back({child_rel, job.depth + 1});
        else
          *truncated = true;
        continue;
      }
      if (!S_ISREG(st.st_mode) || !has_pkg_suffix(name))
        continue;
      if (results.size() >= kMaxScanResults) {
        *truncated = true;
        stop = true;
        break;
      }
      PkgEntry entry;
      entry.name.assign(name.data(), name.size());
      entry.system_path = system_data_path(child_rel);
      entry.size_bytes =
          st.st_size > 0 ? static_cast<std::uint64_t>(st.st_size) : 0;
      results.emplace_back(std::move(entry));
    }
    ::closedir(dir);
  }

  std::sort(results.begin(), results.end(),
            [](const PkgEntry& a, const PkgEntry& b) {
              return icase_less(a.system_path, b.system_path);
            });
}

std::string build_results_xml() {
  bool truncated = false;
  scan_internal_recursive(g_results, &truncated);
  std::string out =
      page_begin("id_pkgpathfinder_results", "PKG files on internal disk");
  if (g_results.empty()) {
    append_label(out, "id_pkgpathfinder_empty",
                 "No .pkg files were found under /data.");
    return page_end(std::move(out));
  }
  append_label(out, "id_pkgpathfinder_found",
               "Found " + std::to_string(g_results.size()) +
                   " .pkg file(s). Select one to install.");
  for (std::size_t i = 0; i < g_results.size(); ++i) {
    const PkgEntry& entry = g_results[i];
    append_button(out,
                  std::string(kResultButtonPrefix) + std::to_string(i),
                  entry.name,
                  entry.system_path + "  |  " +
                      format_byte_size(entry.size_bytes),
                  "Install " + entry.name + "?", "Install,Cancel");
  }
  if (truncated)
    append_label(out, "id_pkgpathfinder_truncated",
                 "Search was limited; some files may not be listed.");
  return page_end(std::move(out));
}

bool parse_node_token_resource(const std::string& resource_name,
                               std::uint64_t* token_out) {
  const std::string prefix =
      std::string(kSettingsPluginPrefix) + kNodeFilePrefix;
  constexpr std::string_view suffix = ".xml";
  if (resource_name.rfind(prefix, 0) != 0)
    return false;
  if (resource_name.size() <= prefix.size() + suffix.size())
    return false;
  if (resource_name.compare(resource_name.size() - suffix.size(),
                            suffix.size(), suffix) != 0)
    return false;
  const std::string digits = resource_name.substr(
      prefix.size(), resource_name.size() - prefix.size() - suffix.size());
  return parse_u64(digits, token_out) && *token_out != 0;
}

bool parse_two_numbers(std::string_view text, std::uint64_t* a,
                       std::uint64_t* b) {
  const size_t sep = text.find('_');
  if (sep == std::string_view::npos || sep == 0 || sep + 1 >= text.size())
    return false;
  return parse_u64(text.substr(0, sep), a) &&
         parse_u64(text.substr(sep + 1), b);
}

} // namespace

bool route_resource(const std::string& resource_name, std::string* xml_out) {
  if (!xml_out)
    return false;
  if (resource_name == kInternalRootXmlResource) {
    *xml_out = build_root_xml();
    PKP_LOGD("pages: served internal root page");
    return true;
  }
  if (resource_name == kInternalResultsXmlResource) {
    *xml_out = build_results_xml();
    PKP_LOGI("pages: scanned internal storage, results=%zu",
             g_results.size());
    return true;
  }
  std::uint64_t token = 0;
  if (parse_node_token_resource(resource_name, &token)) {
    *xml_out = build_node_xml(token);
    PKP_LOGD("pages: served node page token=%llu",
             static_cast<unsigned long long>(token));
    return true;
  }
  return false;
}

bool handle_install_press(PkgEntry& entry) {
  if (entry.name.empty() || entry.system_path.rfind("/data/", 0) != 0 ||
      !has_pkg_suffix(entry.name)) {
    PKP_LOGE("pages: invalid install entry '%s' -> '%s'",
             entry.name.c_str(), entry.system_path.c_str());
    return false;
  }
  return installer::request_install(entry.system_path, entry.name);
}

bool handle_press(const std::string& element_id) {
  constexpr std::string_view file_prefix = kFileButtonPrefix;
  constexpr std::string_view result_prefix = kResultButtonPrefix;

  if (element_id.rfind(file_prefix, 0) == 0) {
    std::uint64_t token = 0;
    std::uint64_t index = 0;
    if (!parse_two_numbers(std::string_view(element_id).substr(
                               file_prefix.size()),
                           &token, &index)) {
      PKP_LOGW("pages: malformed file button id %s", element_id.c_str());
      return true;
    }
    const auto found = g_node_files.find(token);
    if (found == g_node_files.end() || index >= found->second.size()) {
      PKP_LOGW("pages: stale file button id %s", element_id.c_str());
      return true;
    }
    PkgEntry entry = found->second[static_cast<std::size_t>(index)];
    (void)handle_install_press(entry);
    return true;
  }

  if (element_id.rfind(result_prefix, 0) == 0) {
    std::uint64_t index = 0;
    if (!parse_u64(std::string_view(element_id).substr(result_prefix.size()),
                   &index) ||
        index >= g_results.size()) {
      PKP_LOGW("pages: stale result button id %s", element_id.c_str());
      return true;
    }
    PkgEntry entry = g_results[static_cast<std::size_t>(index)];
    (void)handle_install_press(entry);
    return true;
  }
  return false;
}

} // namespace pkp::pages
