/**
 * @file module_search.hpp
 * @brief Where the module at a path is: the folders an import is looked for
 *        in, and the file that answers to it there.
 *
 * Device-free. `lib:a/b` is the file `a/b` with a language's extension
 * (`a/b.vql`), or a folder `a/b` that vortexc saved the module in. The part up
 * to the colon says whose module it is, not where it is.
 *
 * The folders, in order: the one of the file that imports, each `--library` as
 * given, each of the environment's VORTEX_PATH. The first with the source file
 * wins. A saved module is taken only when no folder has the source, so a
 * source file that was edited is never answered for by an older saved copy.
 */
#ifndef COMMON_XANADU_MODULE_SEARCH_HPP
#define COMMON_XANADU_MODULE_SEARCH_HPP

#include <array>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace xanadu {

/// The languages a module can be written in, as its file's extension says.
enum class ModuleLanguage : std::uint8_t {
  Vql,
  Vpl,
  Vlace,
  Vicon,
  Vprolog,
  Vagent
};
inline constexpr std::array kModuleLanguages{
    ModuleLanguage::Vql,   ModuleLanguage::Vpl,     ModuleLanguage::Vlace,
    ModuleLanguage::Vicon, ModuleLanguage::Vprolog, ModuleLanguage::Vagent};

/// The name a command line gives @p language by: `vql`, `vpl`, `vlace`,
/// `vicon`, `vprolog` or `vagent`.
[[nodiscard]] std::string_view moduleLanguageName(ModuleLanguage language);
/// The language @p name names, or nothing.
[[nodiscard]] std::optional<ModuleLanguage>
moduleLanguageNamed(std::string_view name);
/// Every name moduleLanguageNamed knows, for a refusal: "vql, vpl, ...".
[[nodiscard]] std::string moduleLanguageNames();

/// The language of @p file by its extension, or nothing.
[[nodiscard]] std::optional<ModuleLanguage>
moduleLanguageOf(const std::filesystem::path &file);

/// Whether @p folder is a store, as the compilers save a module in one.
[[nodiscard]] bool isStoreFolder(const std::filesystem::path &folder);

/// The environment variable that lists folders of modules, as PATH lists
/// folders of programs.
inline constexpr const char *kModulePathVariable = "VORTEX_PATH";
/// The folders kModulePathVariable names now; none when it is not set.
[[nodiscard]] std::vector<std::string> environmentModuleFolders();

/// The name a module is looked for by: `a/b` of `lib:a/b`.
[[nodiscard]] std::string moduleName(std::string_view path);
/// Whether an import can find a module at @p path: its name is a place inside
/// the folder it is looked for in.
[[nodiscard]] bool isModulePath(std::string_view path);

class ModuleSearch {
public:
  ModuleSearch() = default;
  /// Looks in @p folders after the importing file's own.
  explicit ModuleSearch(std::vector<std::filesystem::path> folders)
      : folders_(std::move(folders)) {}

  /// The source file of the module at @p path, or the folder it was saved in,
  /// for an import written in a file of @p importing. Refused when nothing
  /// answers to it, naming the folders, or when several files of one folder
  /// do, naming them.
  [[nodiscard]] std::expected<std::filesystem::path, std::string>
  find(const std::string &path, const std::filesystem::path &importing) const;
  /// The same, or nothing when nothing answers to @p path.
  [[nodiscard]] std::expected<std::optional<std::filesystem::path>, std::string>
  lookFor(const std::string &path,
          const std::filesystem::path &importing) const;

  /// The path a module in @p file is imported by from anywhere: its place in
  /// the first of the folders that holds it, or else its own name, after
  /// `lib:` and without its extension.
  [[nodiscard]] std::string pathOf(const std::filesystem::path &file) const;

private:
  /// The folders an import written in a file of @p importing is looked for in.
  [[nodiscard]] std::vector<std::filesystem::path>
  foldersFrom(const std::filesystem::path &importing) const;

  std::vector<std::filesystem::path> folders_;
};

} // namespace xanadu

#endif // COMMON_XANADU_MODULE_SEARCH_HPP
