/**
 * @file module_host.cpp
 * @brief The shared module host (module_host.hpp).
 */
#include "common/xanadu/module_host.hpp"

#include <algorithm>
#include <argparse/argparse.hpp>
#include <exception>
#include <format>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <system_error>
#include <tuple>
#include <utility>

#include "common/xanadu/store.hpp"
#include "common/xanadu/user_permascroll.hpp"
#include "common/xanadu/vagent/decls.hpp"
#include "common/xanadu/vagent/frontend.hpp"
#include "common/xanadu/vagent/parser.hpp"
#include "common/xanadu/vagent/self_compiler.hpp"
#include "common/xanadu/vicon/compiler.hpp"
#include "common/xanadu/vicon/parser.hpp"
#include "common/xanadu/vlace/compiler.hpp"
#include "common/xanadu/vlace/parser.hpp"
#include "common/xanadu/vortex/module_capability.hpp"
#include "common/xanadu/vortex/module_descriptor.hpp"
#include "common/xanadu/vortex/module_identity.hpp"
#include "common/xanadu/vortex/module_loader.hpp"
#include "common/xanadu/vortex/module_promotion.hpp"
#include "common/xanadu/vortex/module_runtime.hpp"
#include "common/xanadu/vortex/opcode_table.hpp"
#include "common/xanadu/vortex/result_text.hpp"
#include "common/xanadu/vortex/vortex_stdlib.hpp"
#include "common/xanadu/vpl/compiler.hpp"
#include "common/xanadu/vpl/parser.hpp"
#include "common/xanadu/vprolog/compiler.hpp"
#include "common/xanadu/vprolog/parser.hpp"
#include "common/xanadu/vql/compiler.hpp"
#include "common/xanadu/vql/contract_executor.hpp"
#include "common/xanadu/vql/parser.hpp"
#include "common/xanadu/zigzag/cell_views.hpp"

namespace xanadu {

namespace abi = zigzag::vortex::abi;
namespace fs  = std::filesystem;
using zigzag::vortex::VortexCore;
using zigzag::vortex::VortexVM;
using zigzag::vortex::WorkerContext;

namespace {

constexpr std::string_view kLibraryFlag = "--library";
constexpr std::string_view kGrantFlag   = "--grant";
/// The version every module built from a source file records: the file is its
/// current version, and its id is a digest of its code.
constexpr std::string_view kSourceVersion = "1";
/// The name a VPL file's value is exported by.
constexpr std::string_view kViewName = "main";
/// The modules every core already has.
constexpr std::string_view kCatalogPrefix = "std:";

/// The path a Vprolog clause imports, when it is an import directive.
std::optional<std::string> importedBy(const vprolog::Clause &clause) {
  if (clause.body.size() != 1) return std::nullopt;
  const auto *goal = clause.body.front().asCompound();
  if (goal == nullptr || goal->functor != "import" || goal->args.empty())
    return std::nullopt;
  if (const auto *text = goal->args.front().asString()) return text->value;
  if (const auto *atom = goal->args.front().asAtom()) return atom->name;
  return std::nullopt;
}

/// A module built from one language's source.
struct SourceModule {
  abi::ModuleBuilder module;
  /// The definitions of the source it does not export, with why.
  std::vector<abi::LeftOut> leftOut{};
};
/// What building one came to.
using Built = std::expected<SourceModule, std::string>;

Built compiledVql(WorkerContext &at, const std::string &path,
                  const std::string &source) {
  const auto query = vql::parseFile(source);
  if (query.defs.empty())
    return std::unexpected("it defines nothing to import");
  vql::VQLCompiler compiler(at.core, at.vm);
  auto built = vql::compileDefinitions(compiler, query, path,
                                       std::string{kSourceVersion});
  if (!built.compiled.success)
    return std::unexpected(built.compiled.errorMessage);
  return SourceModule{.module  = std::move(*built.compiled.module),
                      .leftOut = std::move(built.leftOut)};
}

Built compiledVpl(WorkerContext &at, const std::string &path,
                  const std::string &source) {
  vpl::CompilationOptions options;
  options.module = vpl::CompilationOptions::ModuleBuild{
      .path    = path,
      .version = std::string{kSourceVersion},
      .view    = std::string{kViewName}};
  auto compiled = vpl::VPLCompiler(at.core, at.vm).compile(source, options);
  if (!compiled.success) return std::unexpected(compiled.errorMessage);
  return SourceModule{.module  = std::move(*compiled.module),
                      .leftOut = std::move(compiled.leftOut)};
}

Built compiledVlace(WorkerContext &at, const std::string &path,
                    const std::string &source) {
  const auto program = vlace::Parser(source).parseProgram();
  if (!program)
    return std::unexpected(std::format("{}:{}: {}", program.error().loc.line,
                                       program.error().loc.column,
                                       program.error().detail));
  auto module = vlace::Compiler(at.core, at.vm)
                    .moduleOf(*program, path, std::string{kSourceVersion});
  if (!module) return std::unexpected(module.error().detail);
  return SourceModule{.module = std::move(*module)};
}

Built compiledVicon(WorkerContext &at, const std::string &path,
                    const std::string &source) {
  vicon::Compiler compiler(at.core, at.vm);
  compiler.withExports(path);
  const auto program = compiler.compileSource(source);
  if (!program)
    return std::unexpected(std::format("{}:{}: {}", program.error().loc.line,
                                       program.error().loc.column,
                                       program.error().detail));
  auto module = compiler.moduleOf(*program, path, std::string{kSourceVersion});
  if (!module) return std::unexpected(module.error().message);
  return SourceModule{.module = std::move(*module)};
}

Built compiledVprolog(WorkerContext &at, const std::string &path,
                      const std::string &source) {
  vprolog::Compiler compiler(at.core, at.vm);
  vprolog::Parser parser(source);
  compiler.compileProgram(parser.parseProgram());
  auto module = compiler.moduleOf(path, std::string{kSourceVersion});
  if (!module) return std::unexpected(module.error().message);
  return SourceModule{.module = std::move(*module)};
}

/// The module of @p image, whose cells are on @p core, without the defs that
/// take a turn of their agent.
Built vagentModule(VortexCore &core, vagent::LoweredImage image) {
  for (const auto &def : image.needAgent) {
    std::erase_if(image.methods,
                  [&](const auto &method) { return method.first == def.name; });
    std::erase_if(image.symbols, [&](const vagent::CellRef symbol) {
      return core.arena().textOf(symbol) == def.name;
    });
  }
  auto module = vagent::agentModule(core, image);
  if (!module) return std::unexpected(module.error().message);
  return SourceModule{.module  = std::move(*module),
                      .leftOut = std::move(image.needAgent)};
}

std::string namedOtherwise(const std::string_view named,
                           const std::string_view path) {
  return std::format(
      "it is `module {}`; name it `module {}`, or import it by that path",
      named, path);
}

/// The module at @p path compiled by C++, for what the compiler written in
/// VAgent does not take yet, and for what is wrong with a source that neither
/// takes.
Built compiledVagent(WorkerContext &at, const std::string &path,
                     const std::string &source) {
  const auto told = [](const std::vector<vagent::Diagnostic> &found) {
    std::string out;
    for (const auto &diagnostic : found)
      out += (out.empty() ? "" : "\n") + vagent::formatDiagnostic(diagnostic);
    return std::unexpected(std::move(out));
  };
  const auto imports = vagent::moduleImports(at.vm);
  auto artifacts     = vagent::compileArtifacts(source, {}, &imports);
  if (!artifacts) return told(artifacts.error());
  if (artifacts->program.module != path)
    return std::unexpected(
        namedOtherwise(artifacts->program.module.value_or("(unnamed)"), path));
  auto image =
      vagent::lowerProgram(artifacts->program, at.core, at.vm, {},
                           &artifacts->expansion, &artifacts->fragmentInfo);
  if (!image) return told(image.error());
  // A def that does nothing would answer its caller with nothing. The rest of
  // an agent does not run in the module it is imported as.
  std::vector<vagent::Diagnostic> gaps;
  for (const auto &gap : image->unlowered)
    if (gap.inDef) gaps.push_back(gap.why);
  if (!gaps.empty()) return told(gaps);
  return vagentModule(at.core, *std::move(image));
}

/// The module at @p path compiled by @p compiler, over the modules published
/// on its core.
Built compiledInVagent(vagent::SelfCompiler &compiler, const std::string &path,
                       const std::string &source) {
  auto image = compiler.compile(source);
  if (!image) return std::unexpected(image.error().front());
  if (image->path != path)
    return std::unexpected(namedOtherwise(image->path, path));
  return vagentModule(compiler.context().core, *std::move(image));
}

Built compiled(WorkerContext &at, const std::string &path,
               const ModuleLanguage language, const std::string &source) {
  switch (language) {
  case ModuleLanguage::Vql:
    return compiledVql(at, path, source);
  case ModuleLanguage::Vpl:
    return compiledVpl(at, path, source);
  case ModuleLanguage::Vlace:
    return compiledVlace(at, path, source);
  case ModuleLanguage::Vicon:
    return compiledVicon(at, path, source);
  case ModuleLanguage::Vprolog:
    return compiledVprolog(at, path, source);
  case ModuleLanguage::Vagent:
    return compiledVagent(at, path, source);
  }
  return std::unexpected("its language is unknown");
}

/// Copies the published module @p id of @p from onto @p to and publishes it
/// there, under the id it has. One already there is left as it is.
std::expected<void, std::string> copyModule(const VortexCore &from,
                                            const abi::ModuleId &id,
                                            VortexCore &to,
                                            const std::size_t maxCells) {
  const auto sourceDims = abi::findModuleDimensions(from);
  if (!sourceDims) return std::unexpected("no module is published here");
  // Every dimension the module's core has, not only the ones its cells use: a
  // language's own reader looks each of its dimensions up by name, and a core
  // that got the module with a program (an agent's lineage) has only those.
  const auto dimensions = abi::dimensionRank(from);
  for (const auto dimension : dimensions)
    std::ignore = to.resolveDimension(from.arena().textOf(dimension));
  if (const auto dims = abi::findModuleDimensions(to);
      dims && abi::findModuleById(to, *dims, id))
    return {};
  const auto module = abi::findModuleById(from, *sourceDims, id);
  if (!module) return std::unexpected("module " + id.hex() + " is not here");
  const auto closure = abi::walkModuleClosure(from.arena(), nullptr,
                                              {.module     = *module,
                                               .home       = from.home(),
                                               .dimensions = dimensions,
                                               .maxCells   = maxCells});
  if (!closure) return std::unexpected(closure.error().message);
  if (closure->id != id)
    return std::unexpected("module " + id.hex() + " now hashes to " +
                           closure->id.hex());
  auto imported = abi::importCells(to, from.arena(), nullptr,
                                   {.order      = closure->copySet,
                                    .dimensions = dimensions,
                                    .sourceHome = from.home()});
  if (!imported) return std::unexpected(imported.error().fault.message);
  if (imported->modules.size() != 1)
    return std::unexpected("module " + id.hex() + " is not one module");
  if (const auto done = abi::publishModule(to, imported->modules.front());
      !done)
    return std::unexpected(done.error().message);
  return {};
}

/// The ids of the modules @p module of @p core depends on, as it records them.
std::expected<std::vector<abi::ModuleId>, std::string>
dependenciesOf(const VortexCore &core, const abi::ModuleDimensions &dims,
               const zigzag::CellRef module) {
  std::vector<abi::ModuleId> out;
  for (const zigzag::CellRef record :
       abi::recordChain(core.arena(), module, dims[abi::ModuleDim::Dependency],
                        core.dims().step)) {
    const auto id = abi::ModuleId::fromHex(core.arena().textOf(record));
    if (!id)
      return std::unexpected("module \"" +
                             std::string{core.arena().textOf(module)} +
                             "\" has a malformed dependency record");
    out.push_back(*id);
  }
  return out;
}

/// Calls @p visit with the module @p id of @p core and, before it, with every
/// module it depends on, each once, until one answers with a refusal.
std::expected<void, std::string>
eachOfClosure(const VortexCore &core, const abi::ModuleDimensions &dims,
              const abi::ModuleId &id, std::vector<abi::ModuleId> &seen,
              const std::function<std::expected<void, std::string>(
                  const abi::ModuleId &, zigzag::CellRef)> &visit) {
  if (std::ranges::contains(seen, id)) return {};
  seen.push_back(id);
  const auto module = abi::findModuleById(core, dims, id);
  if (!module) return std::unexpected("module " + id.hex() + " is not here");
  const auto needs = dependenciesOf(core, dims, *module);
  if (!needs) return std::unexpected(needs.error());
  for (const auto &need : *needs)
    if (auto done = eachOfClosure(core, dims, need, seen, visit); !done)
      return done;
  return visit(id, *module);
}

/// copyModule of @p id and, before it, of each module it depends on.
std::expected<void, std::string>
copyWithDependencies(const VortexCore &from, const abi::ModuleDimensions &dims,
                     const abi::ModuleId &id, VortexCore &to,
                     const std::size_t maxCells) {
  std::vector<abi::ModuleId> seen;
  return eachOfClosure(from, dims, id, seen,
                       [&](const abi::ModuleId &each, zigzag::CellRef) {
                         return copyModule(from, each, to, maxCells);
                       });
}

/// Publishes @p module, read from a store onto @p core, after the ones of
/// @p waiting, the store's others, that it depends on, wherever they are in
/// the store. Each is taken from there as it is reached, so a store whose
/// records go in a circle ends in a refusal. A module of the catalog that the
/// core has stays the core's; the store has those that a compiler adds as a
/// module needs them (Prolog's library).
std::expected<void, std::string>
publishSaved(VortexCore &core, const abi::ModuleDimensions &dims,
             std::vector<zigzag::CellRef> &waiting,
             const zigzag::CellRef module) {
  for (const zigzag::CellRef record :
       abi::recordChain(core.arena(), module, dims[abi::ModuleDim::Dependency],
                        core.dims().step)) {
    const auto wanted = abi::ModuleId::fromHex(core.arena().textOf(record));
    // publishModule refuses a record that is no id, and a module that is not
    // here, by name.
    if (!wanted || abi::findModuleById(core, dims, *wanted)) continue;
    const auto found = std::ranges::find_if(waiting, [&](const auto other) {
      return abi::recordedModuleId(core, dims, other) == wanted &&
             !(core.arena().textOf(other).starts_with(kCatalogPrefix) &&
               abi::findModuleByPath(core, core.arena().textOf(other)));
    });
    if (found == waiting.end()) continue;
    const auto dependency = *found;
    waiting.erase(found);
    if (auto published = publishSaved(core, dims, waiting, dependency);
        !published)
      return published;
  }
  if (const auto published = abi::publishModule(core, module); !published)
    return std::unexpected(published.error().message);
  return {};
}

/// Copies the catalog's modules a compiler put on @p from as it needed them
/// (Prolog's library, VLACE's prelude) onto @p to.
std::expected<void, std::string> copyCatalog(const VortexCore &from,
                                             VortexCore &to,
                                             const std::size_t maxCells) {
  const auto dims = abi::findModuleDimensions(from);
  if (!dims) return {};
  for (const zigzag::CellRef module :
       zigzag::rankAfter(from.arena(), from.home(), from.dims().stdlib)) {
    const std::string path{from.arena().textOf(module)};
    if (!path.starts_with(kCatalogPrefix) || abi::findModuleByPath(to, path))
      continue;
    // A module that records no id is this core's own and no one depends on it.
    const auto id = abi::recordedModuleId(from, *dims, module);
    if (!id) continue;
    if (auto copied = copyWithDependencies(from, *dims, *id, to, maxCells);
        !copied)
      return std::unexpected("module \"" + path + "\": " + copied.error());
  }
  return {};
}

/// Whether @p path is a module every core has or a compiler puts there as it
/// needs it, so that no folder is asked for it.
bool ofTheCatalog(const std::string_view path) {
  return path.starts_with(kCatalogPrefix) ||
         std::ranges::contains(zigzag::vortex::VortexStdLib::installerCatalog(),
                               path, &zigzag::vortex::InstallerModuleRow::path);
}

} // namespace

void enableModuleCalls(abi::Runtime &runtime) {
  runtime.enableExtension(std::string{zigzag::vortex::kLinkedCallsExtension})
      ->enableExtension(std::string{zigzag::vortex::kLazyExtension})
      ->enableExtension(std::string{abi::kCapabilitiesExtension})
      ->enableExtension(std::string{zigzag::vortex::kTailCallExtension})
      ->enableExtension(
          std::string{zigzag::vortex::kTailCallCellResultExtension})
      ->registerPayloadSchema(std::string{vagent::kDeclarationsPayload},
                              vagent::kDeclarationsPayloadVersion)
      ->registerPayloadSchema(std::string{vpl::kViewPayload},
                              vpl::kViewPayloadVersion);
}

void dropInterpreterLine(std::string &source) {
  if (source.starts_with("#!"))
    source.erase(0, std::min(source.find('\n'), source.size()));
}

std::expected<std::string, std::string> readSourceFile(const fs::path &file) {
  std::ifstream input(file, std::ios::binary);
  if (!input) return std::unexpected("cannot open " + file.string());
  std::string source{std::istreambuf_iterator<char>(input), {}};
  if (input.bad()) return std::unexpected("cannot read " + file.string());
  dropInterpreterLine(source);
  return source;
}

void addModuleArguments(argparse::ArgumentParser &parser) {
  parser.add_argument(std::string{kLibraryFlag})
      .help("Look for imported modules in this folder (repeatable), after the "
            "importing file's own and before those of VORTEX_PATH: lib:geo is "
            "geo with a language's extension, or saved there by vortexc")
      .append()
      .default_value(std::vector<std::string>{});
  parser.add_argument(std::string{kGrantFlag})
      .help("Grant a service of the host to an imported module that asks for "
            "it, path=service (repeatable); none is granted without it")
      .append()
      .default_value(std::vector<std::string>{});
}

ModuleOptions moduleOptionsOf(const argparse::ArgumentParser &parser) {
  return ModuleOptions{
      .libraries =
          parser.get<std::vector<std::string>>(std::string{kLibraryFlag}),
      .environment = environmentModuleFolders(),
      .grants = parser.get<std::vector<std::string>>(std::string{kGrantFlag})};
}

std::expected<ModuleOptions, std::string>
takeModuleOptions(std::vector<std::string> &arguments) {
  argparse::ArgumentParser parser("modules", "",
                                  argparse::default_arguments::none);
  addModuleArguments(parser);
  std::vector<std::string> raw{"modules"};
  raw.insert(raw.end(), arguments.begin(), arguments.end());
  try {
    arguments = parser.parse_known_args(raw);
  } catch (const std::exception &error) {
    return std::unexpected(std::string{error.what()});
  }
  return moduleOptionsOf(parser);
}

std::vector<std::string> importsOf(const ModuleLanguage language,
                                   const std::string_view source) {
  std::vector<std::string> out;
  const auto add = [&out](const std::string &path) {
    if (!std::ranges::contains(out, path)) out.push_back(path);
  };
  const auto addAll = [&add](const auto &imports) {
    for (const auto &import : imports) add(import.modulePath);
  };
  try {
    switch (language) {
    case ModuleLanguage::Vql:
      addAll(vql::parseFile(source).imports);
      break;
    case ModuleLanguage::Vpl:
      if (const auto program = vpl::Parser(source).parseProgram())
        addAll(program->imports());
      break;
    case ModuleLanguage::Vlace:
      if (const auto program = vlace::Parser(source).parseProgram())
        for (const auto &decl : program->decls)
          if (const auto *import = std::get_if<vlace::ImportDecl>(&decl))
            add(import->modulePath);
      break;
    case ModuleLanguage::Vicon:
      if (const auto program = vicon::Parser(source).parseProgram())
        addAll(program->imports);
      break;
    case ModuleLanguage::Vprolog:
      for (const auto &clause : vprolog::Parser(source).parseProgram().clauses)
        if (const auto path = importedBy(clause)) add(*path);
      break;
    case ModuleLanguage::Vagent:
      if (const auto program = vagent::Parser(source).parseProgram())
        for (const auto &import : program->imports) add(import.path);
      break;
    }
  } catch (const std::exception &) {
    // The program's own compiler reports what does not parse.
    return out;
  }
  return out;
}

// -- ModuleHost ---------------------------------------------------------------

ModuleHost::ModuleHost(ModuleSearch search, const EngineLimits &limits)
    : search_(std::move(search)), limits_(limits),
      base_{.manifold = nullptr,
            .reader   = nullptr,
            .setup    = [this](zigzag::vortex::VortexVM &vm) {
              limits_.apply(vm);
              tellLeftOut(vm);
              return vql::installContractExecutor(vm);
            }} {}

ModuleHost::~ModuleHost() = default;

std::expected<std::unique_ptr<ModuleHost>, std::string>
ModuleHost::open(const ModuleOptions &options, const EngineLimits &limits) {
  std::vector<fs::path> folders;
  for (const auto &directory : options.libraries) {
    std::error_code ignored;
    if (!fs::is_directory(directory, ignored))
      return std::unexpected(
          std::format("{} {}: no such folder", kLibraryFlag, directory));
    folders.emplace_back(directory);
  }
  folders.insert(folders.end(), options.environment.begin(),
                 options.environment.end());
  std::unique_ptr<ModuleHost> host{
      new ModuleHost(ModuleSearch{std::move(folders)}, limits)};
  for (const auto &grant : options.grants) {
    const auto equals = grant.find('=');
    if (equals == std::string::npos || equals == 0 ||
        equals + 1 == grant.size())
      return std::unexpected(
          std::format("{} {}: write path=service", kGrantFlag, grant));
    host->grants_.emplace(grant.substr(0, equals), grant.substr(equals + 1));
  }
  auto runtime = abi::Runtime::create({.limits = limits.abi});
  if (!runtime) return std::unexpected(runtime.error().message);
  host->runtime_ = std::move(*runtime);
  enableModuleCalls(*host->runtime_);
  auto context = host->runtime_->createContext(
      {.base = &host->base_,
       .grantToPlainRun =
           [granting = host.get()](const auto &module, const auto &request) {
             return granting->granted(module, request);
           },
       .hostUsesArena = true});
  if (!context) return std::unexpected(context.error().message);
  host->context_ = std::move(*context);
  host->apply(limits);
  return host;
}

bool ModuleHost::granted(const std::string &module,
                         const abi::CapabilityRequest &request) const {
  const auto *service = std::get_if<abi::ServiceScope>(&request.scope);
  return service != nullptr && grants_.contains({module, service->service});
}

WorkerContext &ModuleHost::worker() noexcept {
  return abi::workerOf(*context_);
}

void ModuleHost::apply(const EngineLimits &limits) {
  limits_ = limits;
  limits_.apply(worker().vm);
  limits_.apply(worker().stdlib);
}

std::expected<void, std::string>
ModuleHost::provide(const ModuleLanguage language,
                    const std::string_view source, const fs::path &folder) {
  std::vector<std::string> trail;
  for (const auto &path : importsOf(language, source))
    if (auto loaded = load(path, folder, trail); !loaded) return loaded;
  return {};
}

std::expected<void, std::string>
ModuleHost::provideModule(const std::string &path) {
  std::vector<std::string> trail;
  return load(path, {}, trail);
}

std::expected<std::string, std::string>
ModuleHost::modulePathOf(const fs::path &file) const {
  const auto language = moduleLanguageOf(file);
  if (!language)
    return std::unexpected(
        std::format("{}: its extension names no language (one of {})",
                    file.string(), moduleLanguageNames()));
  if (*language != ModuleLanguage::Vagent) return search_.pathOf(file);
  const auto source = readSourceFile(file);
  if (!source) return std::unexpected(source.error());
  const auto program = vagent::Parser(*source).parseProgram();
  // Its own compiler says what does not parse.
  if (!program) return search_.pathOf(file);
  if (!program->module)
    return std::unexpected(
        std::format("{}: it has no `module` line to say what it is imported as",
                    file.string()));
  return *program->module;
}

std::expected<std::string, std::string>
ModuleHost::provideFile(const fs::path &file, std::optional<std::string> path) {
  if (!path) {
    auto named = modulePathOf(file);
    if (!named) return named;
    path = std::move(*named);
  }
  if (!isModulePath(*path))
    return std::unexpected(std::format(
        "{}: no import can find a module at \"{}\"; its name has to be a "
        "place inside a folder of modules, such as lib:geo or lib:shapes/geo",
        file.string(), *path));
  std::vector<std::string> trail;
  if (auto loaded = loadFrom(*path, file, trail); !loaded)
    return std::unexpected(loaded.error());
  return std::move(*path);
}

std::expected<void, std::string>
ModuleHost::load(const std::string &path, const fs::path &importing,
                 std::vector<std::string> &trail) {
  if (ofTheCatalog(path)) return {};
  const auto from = search_.find(path, importing);
  if (!from) return std::unexpected(from.error());
  return loadFrom(path, *from, trail);
}

std::expected<void, std::string>
ModuleHost::loadFrom(const std::string &path, const fs::path &from,
                     std::vector<std::string> &trail) {
  if (const auto at = std::ranges::find(trail, path); at != trail.end()) {
    std::string circle;
    for (auto step = at; step != trail.end(); ++step)
      circle += "\"" + *step + "\" imports ";
    return std::unexpected("modules cannot import each other in a circle: " +
                           circle + "\"" + path + "\"");
  }
  if (const auto here = provided_.find(path); here != provided_.end()) {
    // Two files that import one path from folders of their own may mean two
    // modules, and a program has one at a path.
    std::error_code ignored;
    if (fs::equivalent(here->second.from, from, ignored)) return {};
    return std::unexpected(std::format(
        "\"{}\" is {} for one import and {} for another: a program has one "
        "module at a path, so give one of them another name",
        path, here->second.from.string(), from.string()));
  }
  const auto inModule = [&](const std::string &why) {
    return std::unexpected(
        std::format("module \"{}\" ({}): {}", path, from.string(), why));
  };
  // What went wrong in a module it imports names that module already.
  const auto imported =
      [&](const std::string &import) -> std::expected<void, std::string> {
    trail.push_back(path);
    auto loaded = load(import, from.parent_path(), trail);
    trail.pop_back();
    return loaded;
  };
  try {
    if (isStoreFolder(from)) {
      if (auto taken = takeSaved(path, from, trail); !taken)
        return inModule(taken.error());
      return {};
    }
    const auto source = readSourceFile(from);
    if (!source) return inModule(source.error());
    const auto language = moduleLanguageOf(from);
    if (!language) return inModule("its extension names no language");
    const auto imports = importsOf(*language, *source);
    for (const auto &import : imports)
      if (auto loaded = imported(import); !loaded) return loaded;
    if (auto built = build(path, from, *language, *source, imports); !built)
      return inModule(built.error());
  } catch (const std::exception &error) {
    return inModule(error.what());
  }
  return {};
}

std::expected<void, std::string>
ModuleHost::build(const std::string &path, const fs::path &file,
                  const ModuleLanguage language, const std::string &source,
                  const std::vector<std::string> &imports) {
  // Each module is compiled in a context of its own, over copies of the
  // modules it imports: what a compiler leaves on its core (Vprolog's clauses,
  // a kernel's cells) reaches neither the program nor the next module.
  auto scratch = runtime_->createContext({.base = &base_});
  if (!scratch) return std::unexpected(scratch.error().message);
  auto &at = abi::workerOf(**scratch);
  for (const auto &import : imports)
    if (auto copied = copyTo(import, at.core); !copied) return copied;
  Built module = std::unexpected("");
  if (language == ModuleLanguage::Vagent)
    if (const auto compiler = vagentCompiler(imports); compiler != nullptr)
      module = compiledInVagent(*compiler, path, source);
  const bool inVagent = module.has_value();
  if (!module) module = compiled(at, path, language, source);
  if (!module) return std::unexpected(module.error());
  if (auto copied = copyCatalog(at.core, worker().core,
                                limits_.abi.moduleMaxClosureCells);
      !copied)
    return copied;
  auto finished = module->module.finish(*context_, {});
  if (!finished) return std::unexpected(finished.error().message);
  const auto info = context_->inspect(*finished);
  if (!info) return std::unexpected(info.error().message);
  if (!info->id) return std::unexpected("it was finished without an id");
  const auto published =
      context_->publish(std::nullopt, std::array{*finished}, {});
  std::ignore = context_->release(*finished);
  if (!published) return std::unexpected(published.error().message);
  std::ignore = context_->release(published->set);
  const auto &made =
      provided_
          .emplace(path, ProvidedModule{.id       = *info->id,
                                        .from     = file,
                                        .leftOut  = std::move(module->leftOut),
                                        .inVagent = inVagent})
          .first->second;
  if (!made.leftOut.empty()) tellLeftOut(worker().vm);
  return {};
}

vagent::SelfCompiler *
ModuleHost::vagentCompiler(const std::vector<std::string> &imports) {
  if (!vagentCompiler_)
    vagentCompiler_ = std::make_unique<vagent::SelfCompiler>();
  auto &at = vagentCompiler_->context();
  for (const auto &import : imports)
    if (!copyTo(import, at.core)) return nullptr;
  tellLeftOut(at.vm);
  return vagentCompiler_.get();
}

std::expected<void, std::string>
ModuleHost::takeSaved(const std::string &path, const fs::path &folder,
                      std::vector<std::string> &trail) {
  Store store(PermascrollRegistry::instance().defaultUser());
  store.load(folder.string());
  // It is read into a context of its own first, so a store that holds more
  // than this module, or is not as it was saved, leaves nothing here.
  auto scratch = runtime_->createContext({.base = &base_});
  if (!scratch) return std::unexpected(scratch.error().message);
  auto &at          = abi::workerOf(**scratch);
  const auto loaded = at.stdlib.importModuleFromStore(store);
  if (!loaded)
    return std::unexpected(loaded.error().message +
                           "; a saved module has its text in the permascroll "
                           "of whoever saved it");
  // A module saved again is there in each version it was saved in, and the
  // last one answers to the path.
  std::string held;
  std::set<std::string> named;
  std::optional<zigzag::CellRef> module;
  for (const auto saved : *loaded) {
    const std::string name{at.core.arena().textOf(saved)};
    if (named.insert(name).second) held += (held.empty() ? "" : ", ") + name;
    if (name == path) module = saved;
  }
  const auto dims = abi::findModuleDimensions(at.core);
  if (!module || !dims)
    return std::unexpected(
        held.empty() ? "it holds no module"
                     : std::format("it holds {}, and a saved module keeps the "
                                   "path it was saved under",
                                   held));
  auto waiting = *loaded;
  std::erase(waiting, *module);
  if (const auto published = publishSaved(at.core, *dims, waiting, *module);
      !published)
    return std::unexpected(published.error() + "; save it again with vortexc");
  const auto id = abi::recordedModuleId(at.core, *dims, *module);
  if (!id) return std::unexpected("it records no module id");

  // The modules it was saved over are here under the ids it was compiled
  // against. Where one of them is also found as an import is, the program
  // would get that one, so it has to be the same.
  std::vector<abi::ModuleId> seen;
  trail.push_back(path);
  auto agreed = eachOfClosure(
      at.core, *dims, *id, seen,
      [&](const abi::ModuleId &each,
          const zigzag::CellRef module) -> std::expected<void, std::string> {
        const std::string name{at.core.arena().textOf(module)};
        if (each == *id || ofTheCatalog(name)) return {};
        const auto found = search_.lookFor(name, folder.parent_path());
        if (!found) return std::unexpected(found.error());
        if (*found)
          if (auto done = loadFrom(name, **found, trail); !done) return done;
        const auto here = provided_.try_emplace(
            name, ProvidedModule{.id = each, .from = folder});
        if (here.first->second.id == each) return {};
        return std::unexpected(std::format(
            "it was saved over another version of \"{}\" than {}; save it "
            "again with vortexc",
            name, here.first->second.from.string()));
      });
  trail.pop_back();
  if (!agreed) return agreed;
  if (auto copied = copyWithDependencies(at.core, *dims, *id, worker().core,
                                         limits_.abi.moduleMaxClosureCells);
      !copied)
    return copied;
  provided_.emplace(path, ProvidedModule{.id = *id, .from = folder});
  return {};
}

std::expected<void, std::string>
ModuleHost::fileClosure(const abi::ModuleId &id, Store &store) const {
  const auto &core = abi::workerOf(*context_).core;
  const auto dims  = abi::findModuleDimensions(core);
  if (!dims) return std::unexpected("no module is published here");
  std::vector<abi::ModuleId> seen;
  return eachOfClosure(
      core, *dims, id, seen,
      [&](const abi::ModuleId &,
          const zigzag::CellRef module) -> std::expected<void, std::string> {
        if (std::ranges::contains(
                zigzag::vortex::VortexStdLib::installerCatalog(),
                core.arena().textOf(module),
                &zigzag::vortex::InstallerModuleRow::path))
          return {};
        const auto filed = abi::exportModule(
            core, module, store,
            {.maxClosureCells = limits_.abi.moduleMaxClosureCells});
        if (!filed) return std::unexpected(filed.error().message);
        return {};
      });
}

std::expected<void, std::string>
ModuleHost::saveImports(const ModuleLanguage language,
                        const std::string_view source, Store &store) const {
  for (const auto &path : importsOf(language, source))
    if (const auto module = provided_.find(path); module != provided_.end())
      if (auto filed = fileClosure(module->second.id, store); !filed)
        return filed;
  return {};
}

std::expected<bool, std::string>
ModuleHost::save(const std::string &path, const fs::path &folder) const {
  const auto mine = provided_.find(path);
  if (mine == provided_.end())
    return std::unexpected("no module \"" + path + "\" is here to save");
  const auto refused = [&](const std::string &why) {
    return std::unexpected(std::format("cannot save \"{}\" in {}: {}", path,
                                       folder.string(), why));
  };
  const auto user = PermascrollRegistry::instance().defaultUser();
  try {
    if (isStoreFolder(folder)) {
      Store before(user);
      before.load(folder.string());
      const auto state = before.rebuildManifold(
          before.allVersions().empty() ? MicroversionId{}
                                       : before.primaryCurrentVersion());
      std::optional<zigzag::CellRef> last;
      for (const auto module : abi::storeModuleRank(state, before))
        if (state.textOf(module, before) == path) last = module;
      if (!last) return refused("it holds something else");
      if (abi::storeModuleId(state, before, *last) == mine->second.id)
        return false;
    }
    Store store(user);
    if (auto filed = fileClosure(mine->second.id, store); !filed)
      return refused(filed.error());
    store.save(folder.string());
  } catch (const std::exception &error) {
    return refused(error.what());
  }
  return true;
}

void ModuleHost::tellLeftOut(zigzag::vortex::VortexVM &vm) const {
  for (const auto &[path, module] : provided_)
    for (const auto &[name, why] : module.leftOut)
      vm.noteLeftOut(path, name, why);
}

vagent::ImportedModules
ModuleHost::handOut(const ModuleLanguage language,
                    const std::string_view source) const {
  return {.enable  = enableModuleCalls,
          .provide = [this, imports = importsOf(language, source)](
                         VortexVM &vm) -> std::expected<void, std::string> {
            for (const auto &import : imports)
              if (auto copied = copyTo(import, vm.core()); !copied)
                return copied;
            tellLeftOut(vm);
            return {};
          },
          .grant =
              [this](const auto &module, const auto &request) {
                return granted(module, request);
              }};
}

std::expected<void, std::string> ModuleHost::copyTo(const std::string &path,
                                                    VortexCore &core) const {
  const auto found = provided_.find(path);
  // A module of the catalog is on every core.
  if (found == provided_.end()) return {};
  const auto &here = abi::workerOf(*context_).core;
  const auto dims  = abi::findModuleDimensions(here);
  if (!dims) return std::unexpected("no module is published here");
  if (auto copied = copyWithDependencies(here, *dims, found->second.id, core,
                                         limits_.abi.moduleMaxClosureCells);
      !copied)
    return std::unexpected("module \"" + path + "\": " + copied.error());
  return {};
}

vagent::ImportedModules modulesOn(const VortexCore &core,
                                  const ModuleLanguage language,
                                  const std::string_view source,
                                  const std::size_t maxCells) {
  return {.enable  = enableModuleCalls,
          .provide = [&core, maxCells, imports = importsOf(language, source)](
                         VortexVM &vm) -> std::expected<void, std::string> {
            const auto dims = abi::findModuleDimensions(core);
            for (const auto &path : imports) {
              if (ofTheCatalog(path)) continue;
              const auto module = dims ? abi::findModuleByPath(core, path)
                                       : std::optional<zigzag::CellRef>{};
              const auto id     = module
                                      ? abi::recordedModuleId(core, *dims, *module)
                                      : std::nullopt;
              if (!id)
                return std::unexpected("no module at path \"" + path + "\"");
              if (auto copied = copyWithDependencies(core, *dims, *id,
                                                     vm.core(), maxCells);
                  !copied)
                return std::unexpected("module \"" + path +
                                       "\": " + copied.error());
            }
            return {};
          },
          .grant = {}};
}

void offerConsole(zigzag::vortex::VortexVM &vm, std::ostream &out,
                  std::istream &in) {
  namespace vortex = zigzag::vortex;
  std::ignore      = vm.setHostService(
      std::string{vortex::kOutputService},
      [&out](const vortex::HostRequest &request) -> vortex::HostAnswer {
        out << vortex::hostText(request);
        return std::nullopt;
      });
  std::ignore = vm.setHostService(
      std::string{vortex::kInputService},
      [&in](const vortex::HostRequest &request) -> vortex::HostAnswer {
        std::string line;
        if (!std::getline(in, line)) return std::nullopt;
        return std::optional{request.core.arena().makeCell(line)};
      });
  std::ignore = vm.setHostService(
      std::string{vortex::kInputEndService},
      [&in](const vortex::HostRequest &request) -> vortex::HostAnswer {
        const bool ended = in.peek() == std::istream::traits_type::eof();
        return std::optional{vortex::makeValueCell(request.core.arena(),
                                                   vortex::CellValue{ended})};
      });
}

// -- ProgramModules -----------------------------------------------------------

std::expected<ProgramModules, std::string>
ProgramModules::open(const ModuleOptions &options, const EngineLimits &limits,
                     std::ostream &out, std::istream &in) {
  ProgramModules made;
  auto host = ModuleHost::open(options, limits);
  if (!host) return std::unexpected(std::move(host.error()));
  made.host_ = std::move(*host);
  offerConsole(made.vm(), out, in);
  return made;
}

VortexCore &ProgramModules::core() const { return host_->worker().core; }

zigzag::vortex::VortexVM &ProgramModules::vm() const {
  return host_->worker().vm;
}

void ProgramModules::apply(const EngineLimits &limits) const {
  host_->apply(limits);
}

std::expected<void, std::string>
ProgramModules::provide(const ModuleLanguage language,
                        const std::string_view source,
                        const fs::path &folder) const {
  return host_->provide(language, source, folder);
}

} // namespace xanadu
