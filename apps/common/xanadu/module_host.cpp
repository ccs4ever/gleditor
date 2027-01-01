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
#include "common/xanadu/vicon/compiler.hpp"
#include "common/xanadu/vicon/parser.hpp"
#include "common/xanadu/vlace/compiler.hpp"
#include "common/xanadu/vlace/parser.hpp"
#include "common/xanadu/vortex/module_capability.hpp"
#include "common/xanadu/vortex/module_descriptor.hpp"
#include "common/xanadu/vortex/module_identity.hpp"
#include "common/xanadu/vortex/module_loader.hpp"
#include "common/xanadu/vortex/module_runtime.hpp"
#include "common/xanadu/vortex/opcode_table.hpp"
#include "common/xanadu/vortex/result_text.hpp"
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

constexpr std::string_view kWithFlag    = "--with";
constexpr std::string_view kLibraryFlag = "--library";
constexpr std::string_view kGrantFlag   = "--grant";
/// The version every module built from a source file records: the file is its
/// current version, and its id is a digest of its code.
constexpr std::string_view kSourceVersion = "1";
/// The name a VPL file's value is exported by.
constexpr std::string_view kViewName = "main";
/// The modules every core already has.
constexpr std::string_view kCatalogPrefix = "std:";

constexpr std::array<std::pair<std::string_view, ModuleLanguage>, 8>
    kExtensions{{{".vql", ModuleLanguage::Vql},
                 {".vpl", ModuleLanguage::Vpl},
                 {".vlace", ModuleLanguage::Vlace},
                 {".icn", ModuleLanguage::Vicon},
                 {".vicon", ModuleLanguage::Vicon},
                 {".pl", ModuleLanguage::Vprolog},
                 {".vlog", ModuleLanguage::Vprolog},
                 {".vagent", ModuleLanguage::Vagent}}};

std::string extensionList() {
  std::string out;
  for (const auto &[extension, language] : kExtensions)
    out += (out.empty() ? "" : ", ") + std::string{extension};
  return out;
}

/// How to say where a module is, for a refusal of one that was not found.
std::string howToName(const std::string &path) {
  return std::format("name its file with {} {}=FILE, or its folder with {} DIR",
                     kWithFlag, path, kLibraryFlag);
}

/// The file whose presence makes a folder a saved store.
constexpr std::string_view kStoreFile = "ops.nodes";
/// Whether @p folder is a store, where vqueryc and vplc save a module.
bool isStore(const fs::path &folder) {
  std::error_code ignored;
  return fs::is_regular_file(folder / kStoreFile, ignored);
}

std::expected<std::string, std::string> readSource(const fs::path &file) {
  std::ifstream input(file, std::ios::binary);
  if (!input) return std::unexpected("cannot open " + file.string());
  std::string source{std::istreambuf_iterator<char>(input), {}};
  if (input.bad()) return std::unexpected("cannot read " + file.string());
  return source;
}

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
    return std::unexpected(std::format(
        "it is `module {}`; name it `module {}`, or import it by that path",
        artifacts->program.module.value_or("(unnamed)"), path));
  auto image =
      vagent::lowerProgram(artifacts->program, at.core, at.vm, {},
                           &artifacts->expansion, &artifacts->fragmentInfo);
  if (!image) return told(image.error());
  // A def that does nothing, or reads a field that has no value, would answer
  // its caller with nothing. The rest of an agent does not run in the module it
  // is imported as.
  std::vector<vagent::Diagnostic> gaps;
  for (const auto &gap : image->unlowered)
    if (gap.inDef) gaps.push_back(gap.why);
  std::ranges::copy(image->unmade, std::back_inserter(gaps));
  if (!gaps.empty()) return told(gaps);
  auto module = vagent::agentModule(at.core, *image);
  if (!module) return std::unexpected(module.error().message);
  return SourceModule{.module = std::move(*module)};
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

/// copyModule of @p id and, before it, of each module it depends on.
std::expected<void, std::string>
copyWithDependencies(const VortexCore &from, const abi::ModuleDimensions &dims,
                     const abi::ModuleId &id, VortexCore &to,
                     const std::size_t maxCells) {
  const auto module = abi::findModuleById(from, dims, id);
  if (!module) return std::unexpected("module " + id.hex() + " is not here");
  for (const zigzag::CellRef record :
       abi::recordChain(from.arena(), *module, dims[abi::ModuleDim::Dependency],
                        from.dims().step)) {
    const auto dependency = abi::ModuleId::fromHex(from.arena().textOf(record));
    if (!dependency)
      return std::unexpected("module " + id.hex() +
                             " has a malformed dependency record");
    if (auto copied =
            copyWithDependencies(from, dims, *dependency, to, maxCells);
        !copied)
      return copied;
  }
  return copyModule(from, id, to, maxCells);
}

/// Publishes @p module, read from a store onto @p core, after the ones of
/// @p waiting, the store's others, that it depends on, wherever they are in
/// the store. Each is taken from there as it is reached, so a store whose
/// records go in a circle ends in a refusal. The catalog's own modules stay
/// the ones the core has.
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
             !core.arena().textOf(other).starts_with(kCatalogPrefix);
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

std::optional<ModuleLanguage> moduleLanguageOf(const fs::path &file) {
  const auto extension = file.extension().string();
  const auto found =
      std::ranges::find(kExtensions, std::string_view{extension},
                        &std::pair<std::string_view, ModuleLanguage>::first);
  if (found == kExtensions.end()) return std::nullopt;
  return found->second;
}

void addModuleArguments(argparse::ArgumentParser &parser) {
  parser.add_argument(std::string{kWithFlag})
      .help("Let the program import the module at a path from a source file, "
            "path=file (repeatable), such as lib:geo=geo.vql; the file's "
            "extension names its language. A folder that vqueryc or vplc saved "
            "the module in does too")
      .append()
      .default_value(std::vector<std::string>{});
  parser.add_argument(std::string{kLibraryFlag})
      .help("Look for imported modules in this folder (repeatable): lib:geo is "
            "geo with a language's extension")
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
      .files = parser.get<std::vector<std::string>>(std::string{kWithFlag}),
      .libraries =
          parser.get<std::vector<std::string>>(std::string{kLibraryFlag}),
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

ModuleHost::ModuleHost(std::vector<fs::path> libraries,
                       const EngineLimits &limits)
    : libraries_(std::move(libraries)), limits_(limits),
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
  std::vector<fs::path> libraries;
  for (const auto &directory : options.libraries) {
    std::error_code ignored;
    if (!fs::is_directory(directory, ignored))
      return std::unexpected(
          std::format("{} {}: no such folder", kLibraryFlag, directory));
    libraries.emplace_back(directory);
  }
  std::unique_ptr<ModuleHost> host{
      new ModuleHost(std::move(libraries), limits)};
  for (const auto &named : options.files) {
    const auto refuse = [&named](const std::string &why) {
      return std::unexpected(std::format("{} {}: {}", kWithFlag, named, why));
    };
    const auto equals = named.find('=');
    if (equals == std::string::npos || equals == 0 ||
        equals + 1 == named.size())
      return refuse("write path=file, such as lib:geo=geo.vql");
    const auto path = named.substr(0, equals);
    const fs::path file{named.substr(equals + 1)};
    std::error_code ignored;
    if (fs::is_directory(file, ignored)) {
      if (!isStore(file)) return refuse("no module is saved in that folder");
    } else if (!fs::is_regular_file(file, ignored))
      return refuse("no such file");
    else if (!moduleLanguageOf(file))
      return refuse("its extension names no language; one of " +
                    extensionList() + " does");
    if (!host->files_.emplace(path, file).second)
      return refuse(path + " is named twice");
  }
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

bool ModuleHost::has(const std::string &path) const {
  return abi::findModuleByPath(abi::workerOf(*context_).core, path).has_value();
}

std::expected<fs::path, std::string>
ModuleHost::locate(const std::string &path) const {
  if (const auto named = files_.find(path); named != files_.end())
    return named->second;
  // `lib:geo` is the file `geo` of a library: the part before the colon says
  // whose module it is, not where. A path stays inside its library.
  const auto colon = path.find(':');
  const fs::path name{colon == std::string::npos ? path
                                                 : path.substr(colon + 1)};
  const bool inside =
      !name.empty() && name.is_relative() &&
      std::ranges::none_of(name, [](const auto &part) { return part == ".."; });
  std::vector<fs::path> found;
  if (inside)
    for (const auto &library : libraries_)
      for (const auto &[extension, language] : kExtensions) {
        auto file = library / name;
        file += extension;
        std::error_code ignored;
        if (fs::is_regular_file(file, ignored)) found.push_back(file);
      }
  if (found.empty())
    return std::unexpected("no module \"" + path + "\": " + howToName(path));
  if (found.size() > 1) {
    std::string files;
    for (const auto &file : found)
      files += (files.empty() ? "" : " and ") + file.string();
    return std::unexpected(std::format("\"{}\" could be {}: say which with {} "
                                       "{}=FILE",
                                       path, files, kWithFlag, path));
  }
  return found.front();
}

std::expected<void, std::string>
ModuleHost::provide(const ModuleLanguage language,
                    const std::string_view source) {
  std::vector<std::string> trail;
  for (const auto &path : importsOf(language, source))
    if (auto loaded = load(path, trail); !loaded) return loaded;
  return {};
}

std::expected<void, std::string>
ModuleHost::load(const std::string &path, std::vector<std::string> &trail) {
  if (const auto at = std::ranges::find(trail, path); at != trail.end()) {
    std::string circle;
    for (auto step = at; step != trail.end(); ++step)
      circle += "\"" + *step + "\" imports ";
    return std::unexpected("modules cannot import each other in a circle: " +
                           circle + "\"" + path + "\"");
  }
  if (path.starts_with(kCatalogPrefix) || has(path)) return {};
  const auto file = locate(path);
  if (!file) return std::unexpected(file.error());
  const auto inModule = [&](const std::string &why) {
    return std::unexpected(
        std::format("module \"{}\" ({}): {}", path, file->string(), why));
  };
  if (isStore(*file)) {
    try {
      if (auto taken = takeSaved(path, *file); !taken)
        return inModule(taken.error());
    } catch (const std::exception &error) {
      return inModule(error.what());
    }
    return {};
  }
  const auto source = readSource(*file);
  if (!source) return inModule(source.error());
  const auto language = moduleLanguageOf(*file);
  if (!language) return inModule("its extension names no language");
  const auto imports = importsOf(*language, *source);
  trail.push_back(path);
  for (const auto &import : imports)
    if (auto loaded = load(import, trail); !loaded) return loaded;
  trail.pop_back();
  try {
    if (auto built = build(path, *language, *source, imports); !built)
      return inModule(built.error());
  } catch (const std::exception &error) {
    return inModule(error.what());
  }
  return {};
}

std::expected<void, std::string>
ModuleHost::build(const std::string &path, const ModuleLanguage language,
                  const std::string &source,
                  const std::vector<std::string> &imports) {
  // Each module is compiled in a context of its own, over copies of the
  // modules it imports: what a compiler leaves on its core (Vprolog's clauses,
  // a kernel's cells) reaches neither the program nor the next module.
  auto scratch = runtime_->createContext({.base = &base_});
  if (!scratch) return std::unexpected(scratch.error().message);
  auto &at = abi::workerOf(**scratch);
  for (const auto &import : imports)
    if (auto copied = copyTo(import, at.core); !copied) return copied;
  auto module = compiled(at, path, language, source);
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
  provided_.emplace(path, *info->id);
  if (!module->leftOut.empty()) {
    leftOut_.emplace(path, std::move(module->leftOut));
    tellLeftOut(worker().vm);
  }
  return {};
}

std::expected<void, std::string> ModuleHost::takeSaved(const std::string &path,
                                                       const fs::path &folder) {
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
    return published;
  const auto id = abi::recordedModuleId(at.core, *dims, *module);
  if (!id) return std::unexpected("it records no module id");
  if (auto copied = copyWithDependencies(at.core, *dims, *id, worker().core,
                                         limits_.abi.moduleMaxClosureCells);
      !copied)
    return copied;
  provided_.emplace(path, *id);
  return {};
}

void ModuleHost::tellLeftOut(zigzag::vortex::VortexVM &vm) const {
  for (const auto &[path, definitions] : leftOut_)
    for (const auto &[name, why] : definitions) vm.noteLeftOut(path, name, why);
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
  if (auto copied = copyWithDependencies(here, *dims, found->second, core,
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
              if (path.starts_with(kCatalogPrefix)) continue;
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
                        const std::string_view source) const {
  return host_->provide(language, source);
}

} // namespace xanadu
