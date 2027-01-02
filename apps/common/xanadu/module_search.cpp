/**
 * @file module_search.cpp
 * @brief The module search path (module_search.hpp).
 */
#include "common/xanadu/module_search.hpp"

#include <algorithm>
#include <cstdlib>
#include <format>
#include <system_error>
#include <utility>

namespace xanadu {

namespace fs = std::filesystem;

namespace {

constexpr std::array<std::pair<std::string_view, ModuleLanguage>, 8>
    kExtensions{{{".vql", ModuleLanguage::Vql},
                 {".vpl", ModuleLanguage::Vpl},
                 {".vlace", ModuleLanguage::Vlace},
                 {".icn", ModuleLanguage::Vicon},
                 {".vicon", ModuleLanguage::Vicon},
                 {".pl", ModuleLanguage::Vprolog},
                 {".vlog", ModuleLanguage::Vprolog},
                 {".vagent", ModuleLanguage::Vagent}}};

/// The file whose presence makes a folder a saved store.
constexpr std::string_view kStoreFile = "ops.nodes";
/// Whose modules a file's are when nothing says so.
constexpr std::string_view kDefaultOwner = "lib:";

#ifdef _WIN32
constexpr char kPathSeparator = ';';
#else
constexpr char kPathSeparator = ':';
#endif

bool isFile(const fs::path &file) {
  std::error_code ignored;
  return fs::is_regular_file(file, ignored);
}

/// Every source file of @p folder that answers to @p name: with a language's
/// extension after it, or the file itself when the name has one.
std::vector<fs::path> sourcesIn(const fs::path &folder, const fs::path &name) {
  std::vector<fs::path> found;
  if (moduleLanguageOf(name) && isFile(folder / name))
    found.push_back(folder / name);
  for (const auto &[extension, language] : kExtensions) {
    auto file = folder / name;
    file += extension;
    if (isFile(file)) found.push_back(std::move(file));
  }
  return found;
}

/// Whether @p name stays inside the folder it is looked for in.
bool staysInside(const fs::path &name) {
  return !name.empty() && name.is_relative() &&
         name.lexically_normal() != "." &&
         std::ranges::none_of(name,
                              [](const auto &part) { return part == ".."; });
}

std::string joined(const std::vector<fs::path> &files,
                   const std::string_view between) {
  std::string out;
  for (const auto &file : files)
    out += std::format("{}{}", out.empty() ? "" : between, file.string());
  return out;
}

} // namespace

std::string_view moduleLanguageName(const ModuleLanguage language) {
  switch (language) {
  case ModuleLanguage::Vql:
    return "vql";
  case ModuleLanguage::Vpl:
    return "vpl";
  case ModuleLanguage::Vlace:
    return "vlace";
  case ModuleLanguage::Vicon:
    return "vicon";
  case ModuleLanguage::Vprolog:
    return "vprolog";
  case ModuleLanguage::Vagent:
    return "vagent";
  }
  return "";
}

std::optional<ModuleLanguage> moduleLanguageNamed(const std::string_view name) {
  const auto found =
      std::ranges::find(kModuleLanguages, name, moduleLanguageName);
  if (found == kModuleLanguages.end()) return std::nullopt;
  return *found;
}

std::string moduleLanguageNames() {
  std::string out;
  for (const auto language : kModuleLanguages)
    out += std::format("{}{}", out.empty() ? "" : ", ",
                       moduleLanguageName(language));
  return out;
}

std::optional<ModuleLanguage> moduleLanguageOf(const fs::path &file) {
  const auto extension = file.extension().string();
  const auto found =
      std::ranges::find(kExtensions, std::string_view{extension},
                        &std::pair<std::string_view, ModuleLanguage>::first);
  if (found == kExtensions.end()) return std::nullopt;
  return found->second;
}

bool isStoreFolder(const fs::path &folder) {
  return isFile(folder / kStoreFile);
}

std::vector<std::string> environmentModuleFolders() {
  std::vector<std::string> out;
  const char *const value = std::getenv(kModulePathVariable);
  if (value == nullptr) return out;
  const std::string_view all{value};
  for (std::size_t from = 0; from <= all.size();) {
    const auto to   = std::min(all.find(kPathSeparator, from), all.size());
    const auto each = all.substr(from, to - from);
    if (!each.empty()) out.emplace_back(each);
    from = to + 1;
  }
  return out;
}

std::string moduleName(const std::string_view path) {
  const auto colon = path.find(':');
  return std::string{colon == std::string_view::npos ? path
                                                     : path.substr(colon + 1)};
}

bool isModulePath(const std::string_view path) {
  return staysInside(moduleName(path));
}

std::vector<fs::path>
ModuleSearch::foldersFrom(const fs::path &importing) const {
  // An empty path is the current folder, as it is for a file named without
  // one.
  std::vector<fs::path> folders{importing.empty() ? fs::path{"."} : importing};
  for (const auto &folder : folders_)
    if (!std::ranges::contains(folders, folder)) folders.push_back(folder);
  return folders;
}

std::expected<std::optional<fs::path>, std::string>
ModuleSearch::lookFor(const std::string &path,
                      const fs::path &importing) const {
  const fs::path name{moduleName(path)};
  const auto folders = foldersFrom(importing);
  if (staysInside(name)) {
    for (const auto &folder : folders) {
      auto found = sourcesIn(folder, name);
      if (found.empty()) continue;
      if (found.size() == 1) return std::move(found.front());
      return std::unexpected(std::format(
          "\"{}\" could be {}: keep one of them, or import the one you mean "
          "with its extension, \"{}\"",
          path, joined(found, " and "),
          path + found.front().extension().string()));
    }
    for (const auto &folder : folders)
      if (isStoreFolder(folder / name)) return folder / name;
  }
  return std::nullopt;
}

std::expected<fs::path, std::string>
ModuleSearch::find(const std::string &path, const fs::path &importing) const {
  auto found = lookFor(path, importing);
  if (!found) return std::unexpected(std::move(found.error()));
  if (*found) return std::move(**found);
  return std::unexpected(std::format(
      "no module \"{}\" in {}: name its folder with --library DIR or in {}",
      path, joined(foldersFrom(importing), ", "), kModulePathVariable));
}

std::string ModuleSearch::pathOf(const fs::path &file) const {
  std::error_code ignored;
  const auto place = [&](const fs::path &at) {
    return fs::weakly_canonical(at, ignored);
  };
  auto name = file.filename();
  for (const auto &folder : folders_) {
    const auto inside = place(file).lexically_relative(place(folder));
    if (!staysInside(inside) || inside == ".") continue;
    name = inside;
    break;
  }
  return std::string{kDefaultOwner} + name.replace_extension().generic_string();
}

} // namespace xanadu
