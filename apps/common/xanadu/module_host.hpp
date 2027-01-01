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
 * module_search.hpp finds the file of an import, in whichever language it is
 * written. A module that asks for a service of the host gets it only by
 * `--grant lib:geo=SERVICE`. A module is built the first time a program imports
 * it, after the modules it imports itself.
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
#include "common/xanadu/module_search.hpp"
#include "common/xanadu/vagent/module.hpp"
#include "common/xanadu/vortex/module_abi.hpp"
#include "common/xanadu/vortex/module_builder.hpp"
#include "common/xanadu/vortex/module_link.hpp"
#include "common/xanadu/vortex/worker_context.hpp"

namespace argparse {
class ArgumentParser;
}

namespace xanadu {

class Store;
namespace vagent {
class SelfCompiler;
}

/// The options that carry a value, so a program that reorders its arguments
/// knows the next token is not a positional.
inline constexpr std::array<std::string_view, 2> kModuleValueOptions{
    "--library", "--grant"};

/// What the command line said about modules.
struct ModuleOptions {
  /// Every `--library directory`, in command-line order.
  std::vector<std::string> libraries;
  /// The environment's folders (environmentModuleFolders), looked in after
  /// those. One that is not there is passed over, as it is in PATH.
  std::vector<std::string> environment;
  /// Every `--grant path=service`, in command-line order.
  std::vector<std::string> grants;
};

/// Adds `--library` and `--grant` (both repeatable) to @p parser.
void addModuleArguments(argparse::ArgumentParser &parser);
/// The module options @p parser parsed, and the environment's folders.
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

/// The text of @p file, read as a program or a module of any language. A first
/// line `#!...`, which names the program to run the file with, is left empty:
/// not every language has a comment that looks like it, and the lines after it
/// keep their numbers.
[[nodiscard]] std::expected<std::string, std::string>
readSourceFile(const std::filesystem::path &file);
/// The same for a source already read.
void dropInterpreterLine(std::string &source);

/// A module a ModuleHost has.
struct ProvidedModule {
  zigzag::vortex::abi::ModuleId id;
  /// The source file it was built from, or the folder it was saved in.
  std::filesystem::path from;
  /// The definitions of its source it does not export, with why.
  std::vector<zigzag::vortex::abi::LeftOut> leftOut{};
  /// A VAgent source that the compiler written in VAgent compiled here.
  bool inVagent{false};
};

class ModuleHost {
public:
  /// Refuses a `--library` that is not a directory, and a `--grant` that is
  /// not `path=service`.
  [[nodiscard]] static std::expected<std::unique_ptr<ModuleHost>, std::string>
  open(const ModuleOptions &options, const EngineLimits &limits);

  /// The context's worker: a program that imports compiles and runs on its
  /// core and VM.
  [[nodiscard]] zigzag::vortex::WorkerContext &worker() noexcept;

  /// Builds and publishes every module @p source, a file of @p folder (the
  /// current one when empty), imports, and the ones those import, that is not
  /// here yet. The refusal names the module, its file and what is wrong, the
  /// whole path of a circle, or where a module was looked for.
  [[nodiscard]] std::expected<void, std::string>
  provide(ModuleLanguage language, std::string_view source,
          const std::filesystem::path &folder = {});

  /// Builds and publishes the module in @p file as @p path, or as
  /// modulePathOf() it, after the modules it imports. Returns its path.
  [[nodiscard]] std::expected<std::string, std::string>
  provideFile(const std::filesystem::path &file,
              std::optional<std::string> path = std::nullopt);
  /// The path the module in @p file is imported by: what an agent's `module`
  /// line says, and ModuleSearch::pathOf for any other.
  [[nodiscard]] std::expected<std::string, std::string>
  modulePathOf(const std::filesystem::path &file) const;
  /// Provides the module at @p path as an import of it from the current
  /// folder would.
  [[nodiscard]] std::expected<void, std::string>
  provideModule(const std::string &path);

  /// Every module provided here so far, by its path.
  [[nodiscard]] const std::map<std::string, ProvidedModule> &
  provided() const noexcept {
    return provided_;
  }

  /// Saves the module at @p path, already provided here, with every module it
  /// depends on that is not the standard library's, as the store @p folder,
  /// from which an import takes it back. False when the folder holds just that
  /// already, and then nothing is written: a store's text is never erased, so
  /// saving what has not changed would only add to it. An older copy of the
  /// module there is replaced; a folder that holds anything else is refused.
  [[nodiscard]] std::expected<bool, std::string>
  save(const std::string &path, const std::filesystem::path &folder) const;

  /// Files every module @p source imports, already provided here, in
  /// @p store, as save() does with what a module depends on.
  [[nodiscard]] std::expected<void, std::string>
  saveImports(ModuleLanguage language, std::string_view source,
              Store &store) const;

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
  ModuleHost(ModuleSearch search, const EngineLimits &limits);

  /// Whether @p module was granted what it asks for.
  [[nodiscard]] bool
  granted(const std::string &module,
          const zigzag::vortex::abi::CapabilityRequest &request) const;
  /// Provides the module at @p path for an import written in a file of
  /// @p importing; @p trail holds the paths being provided that led here.
  [[nodiscard]] std::expected<void, std::string>
  load(const std::string &path, const std::filesystem::path &importing,
       std::vector<std::string> &trail);
  /// The same, from @p from, which is the module's file or saved folder.
  [[nodiscard]] std::expected<void, std::string>
  loadFrom(const std::string &path, const std::filesystem::path &from,
           std::vector<std::string> &trail);
  /// Builds the module at @p path from @p source over the modules it imports,
  /// and publishes it in the context.
  [[nodiscard]] std::expected<void, std::string>
  build(const std::string &path, const std::filesystem::path &file,
        ModuleLanguage language, const std::string &source,
        const std::vector<std::string> &imports);
  /// The compiler written in VAgent, over the modules at @p imports; none when
  /// it cannot be had.
  [[nodiscard]] vagent::SelfCompiler *
  vagentCompiler(const std::vector<std::string> &imports);
  /// Publishes the module at @p path from the store in @p folder, where it was
  /// saved, and the modules it was saved over. One of those that is found as
  /// an import is has to be the one it was saved over.
  [[nodiscard]] std::expected<void, std::string>
  takeSaved(const std::string &path, const std::filesystem::path &folder,
            std::vector<std::string> &trail);
  /// Files the module @p id of the context, after every module it depends on,
  /// in @p store. The standard library's own are on every core and left out.
  [[nodiscard]] std::expected<void, std::string>
  fileClosure(const zigzag::vortex::abi::ModuleId &id, Store &store) const;
  /// Copies the module at @p path and every module it depends on, already
  /// provided here, onto @p core.
  [[nodiscard]] std::expected<void, std::string>
  copyTo(const std::string &path, zigzag::vortex::VortexCore &core) const;
  /// Tells @p vm, whose programs may import the modules provided so far, what
  /// each does not export and why.
  void tellLeftOut(zigzag::vortex::VortexVM &vm) const;

  ModuleSearch search_;
  /// The services each module path was granted by name. A module that asks
  /// for anything else is refused it.
  std::set<std::pair<std::string, std::string>> grants_;
  std::map<std::string, ProvidedModule> provided_;
  /// Made for the first VAgent source, and kept for the next.
  std::unique_ptr<vagent::SelfCompiler> vagentCompiler_;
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
/// every program can call the standard library and the modules it finds.
class ProgramModules {
public:
  /// Opens a host over the folders @p options name. What the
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
  provide(ModuleLanguage language, std::string_view source,
          const std::filesystem::path &folder = {}) const;
  /// ModuleHost::handOut.
  [[nodiscard]] vagent::ImportedModules handOut(ModuleLanguage language,
                                                std::string_view source) const {
    return host_->handOut(language, source);
  }
  /// ModuleHost::saveImports.
  [[nodiscard]] std::expected<void, std::string>
  saveImports(ModuleLanguage language, std::string_view source,
              Store &store) const {
    return host_->saveImports(language, source, store);
  }
  /// Hands @p limits to the VM the program runs on, and to the host's modules.
  void apply(const EngineLimits &limits) const;

private:
  std::unique_ptr<ModuleHost> host_;
};

} // namespace xanadu

#endif // COMMON_XANADU_MODULE_HOST_HPP
