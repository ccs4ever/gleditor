/**
 * @file module_host.hpp
 * @brief What lets a program run code of modules written in any of the six
 *        languages: one module runtime with linked calls enabled, one context
 *        whose VM the program runs on, and the sources its imports are built
 *        from (design/vortex-module-abi-extensions.md §9.3).
 *
 * Device-free. One helper for the standalone programs, so the flags, the way a
 * module path finds its file and the errors cannot differ between them.
 *
 * A module path names a file in one of two ways: `--with lib:geo=geo.vql`
 * names it outright, and `--library DIR` finds `lib:geo` as `geo.vql` in that
 * folder, in whichever language the file is written. A module that asks for a
 * service of the host gets it only by `--grant lib:geo=SERVICE`. A module is
 * built the first time a program imports it, after the modules it imports
 * itself.
 */
#ifndef COMMON_XANADU_MODULE_HOST_HPP
#define COMMON_XANADU_MODULE_HOST_HPP

#include <array>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <functional>
#include <iostream>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "common/xanadu/limits.hpp"
#include "common/xanadu/vagent/module.hpp"
#include "common/xanadu/vortex/module_abi.hpp"
#include "common/xanadu/vortex/module_builder.hpp"
#include "common/xanadu/vortex/module_link.hpp"
#include "common/xanadu/vortex/worker_context.hpp"

namespace argparse {
class ArgumentParser;
}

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

/// The language of @p file by its extension, or nothing.
[[nodiscard]] std::optional<ModuleLanguage>
moduleLanguageOf(const std::filesystem::path &file);

/// The options that carry a value, so a program that reorders its arguments
/// knows the next token is not a positional.
inline constexpr std::array<std::string_view, 3> kModuleValueOptions{
    "--with", "--library", "--grant"};

/// What the command line said about modules.
struct ModuleOptions {
  /// Every `--with path=file`, in command-line order.
  std::vector<std::string> files;
  /// Every `--library directory`, in command-line order.
  std::vector<std::string> libraries;
  /// Every `--grant path=service`, in command-line order.
  std::vector<std::string> grants;
};

/// Adds `--with`, `--library` and `--grant` (all repeatable) to @p parser.
void addModuleArguments(argparse::ArgumentParser &parser);
/// The module options @p parser parsed.
[[nodiscard]] ModuleOptions
moduleOptionsOf(const argparse::ArgumentParser &parser);
/// For a program that does not use argparse for its own arguments: removes the
/// module flags (and their values) from @p arguments, which holds the
/// program's arguments without its name, and returns what they said.
[[nodiscard]] std::expected<ModuleOptions, std::string>
takeModuleOptions(std::vector<std::string> &arguments);

/// The module paths @p source, written in @p language, imports, in order and
/// each once. Nothing for a source that does not parse: its own compiler says
/// what is wrong with it.
[[nodiscard]] std::vector<std::string> importsOf(ModuleLanguage language,
                                                 std::string_view source);

class ModuleHost {
public:
  /// Refuses a `--with` that is not `path=file`, names a file that is not
  /// there or a folder with no module saved in it, repeats a path or names no
  /// language by its extension, and a
  /// `--library` that is not a directory, or a `--grant` that is not
  /// `path=service`.
  [[nodiscard]] static std::expected<std::unique_ptr<ModuleHost>, std::string>
  open(const ModuleOptions &options, const EngineLimits &limits);

  /// The context's worker: a program that imports compiles and runs on its
  /// core and VM.
  [[nodiscard]] zigzag::vortex::WorkerContext &worker() noexcept;

  /// Builds and publishes every module @p source imports, and the ones those
  /// import, that is not here yet. The refusal names the module, its file and
  /// what is wrong, the whole path of a circle, or how to say where a module
  /// that was not found is.
  [[nodiscard]] std::expected<void, std::string>
  provide(ModuleLanguage language, std::string_view source);

  /// What a run that makes its own contexts, as an agent's does, needs to
  /// give each of them the modules @p source imports, already provided here.
  /// Borrows this host.
  [[nodiscard]] vagent::ImportedModules handOut(ModuleLanguage language,
                                                std::string_view source) const;

  /// Hands the current limits to the context, as a REPL does when they change.
  void apply(const EngineLimits &limits);

  ModuleHost(const ModuleHost &)            = delete;
  ModuleHost &operator=(const ModuleHost &) = delete;
  ~ModuleHost();

private:
  ModuleHost(std::vector<std::filesystem::path> libraries,
             const EngineLimits &limits);

  /// Whether @p module was granted what it asks for.
  [[nodiscard]] bool
  granted(const std::string &module,
          const zigzag::vortex::abi::CapabilityRequest &request) const;
  /// The file @p path names, by `--with` first and then by the libraries.
  [[nodiscard]] std::expected<std::filesystem::path, std::string>
  locate(const std::string &path) const;
  /// Provides the module at @p path; @p trail holds the paths being provided
  /// that led here.
  [[nodiscard]] std::expected<void, std::string>
  load(const std::string &path, std::vector<std::string> &trail);
  /// Builds the module at @p path from @p source over the modules it imports,
  /// and publishes it in the context.
  [[nodiscard]] std::expected<void, std::string>
  build(const std::string &path, ModuleLanguage language,
        const std::string &source, const std::vector<std::string> &imports);
  /// Publishes the module at @p path from the store in @p folder, where it was
  /// saved.
  [[nodiscard]] std::expected<void, std::string>
  takeSaved(const std::string &path, const std::filesystem::path &folder);
  /// Copies the module at @p path and every module it depends on, already
  /// provided here, onto @p core.
  [[nodiscard]] std::expected<void, std::string>
  copyTo(const std::string &path, zigzag::vortex::VortexCore &core) const;
  /// Tells @p vm, whose programs may import the modules provided so far, what
  /// each does not export and why.
  void tellLeftOut(zigzag::vortex::VortexVM &vm) const;
  /// Whether the context has a module at @p path.
  [[nodiscard]] bool has(const std::string &path) const;

  std::map<std::string, std::filesystem::path> files_;
  std::vector<std::filesystem::path> libraries_;
  /// The services each module path was granted by name. A module that asks
  /// for anything else is refused it.
  std::set<std::pair<std::string, std::string>> grants_;
  /// The definitions each module does not export, by its path, with why.
  std::map<std::string, std::vector<zigzag::vortex::abi::LeftOut>> leftOut_;
  /// The id of each module built here, by its path.
  std::map<std::string, zigzag::vortex::abi::ModuleId> provided_;
  EngineLimits limits_;
  /// Declared before the runtime and context that borrow it.
  zigzag::vortex::abi::ContextBase base_;
  std::unique_ptr<zigzag::vortex::abi::Runtime> runtime_;
  std::unique_ptr<zigzag::vortex::abi::Context> context_;
};

/// Turns on, in @p runtime, what calls between modules of the six languages
/// need.
void enableModuleCalls(zigzag::vortex::abi::Runtime &runtime);

/// What a run that makes its own contexts, as an agent's does, needs to give
/// each of them the modules @p source imports from those published on
/// @p core, which it borrows. Nothing is granted to them.
[[nodiscard]] vagent::ImportedModules
modulesOn(const zigzag::vortex::VortexCore &core, ModuleLanguage language,
          std::string_view source, std::size_t maxCells);

/// Offers the output and input services of @p vm's programs over @p out and
/// @p in, which must outlive it.
void offerConsole(zigzag::vortex::VortexVM &vm, std::ostream &out,
                  std::istream &in);

/// What a program compiles and runs on: the core and VM of a module host, so
/// every program can call the standard library, and one that was given modules
/// can call those. A program that was given none refuses an import by saying
/// how to give it one.
class ProgramModules {
public:
  /// Opens a host over the modules and libraries @p options name. What the
  /// program or a module of any language writes while it runs goes to @p out as
  /// it is written; a module may read lines from @p in.
  [[nodiscard]] static std::expected<ProgramModules, std::string>
  open(const ModuleOptions &options, const EngineLimits &limits,
       std::ostream &out = std::cout, std::istream &in = std::cin);

  /// The worker to run on.
  [[nodiscard]] zigzag::vortex::WorkerContext *worker() const noexcept {
    return &host_->worker();
  }
  [[nodiscard]] zigzag::vortex::VortexCore &core() const;
  [[nodiscard]] zigzag::vortex::VortexVM &vm() const;
  /// ModuleHost::provide.
  [[nodiscard]] std::expected<void, std::string>
  provide(ModuleLanguage language, std::string_view source) const;
  /// ModuleHost::handOut.
  [[nodiscard]] vagent::ImportedModules handOut(ModuleLanguage language,
                                                std::string_view source) const {
    return host_->handOut(language, source);
  }
  /// Hands @p limits to the VM the program runs on, and to the host's modules.
  void apply(const EngineLimits &limits) const;

private:
  std::unique_ptr<ModuleHost> host_;
};

} // namespace xanadu

#endif // COMMON_XANADU_MODULE_HOST_HPP
