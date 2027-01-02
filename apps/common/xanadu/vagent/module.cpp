/**
 * @file module.cpp
 * @brief A VAgent program as a module, and the registration of its image
 *        (vortex-module-abi.md §11.3).
 */
#include "common/xanadu/vagent/module.hpp"

#include <algorithm>
#include <array>
#include <format>
#include <set>

#include "common/xanadu/vagent/interface.hpp"
#include "common/xanadu/vagent/records.hpp"
#include "common/xanadu/vortex/module_descriptor.hpp"
#include "common/xanadu/vortex/module_loader.hpp"
#include "common/xanadu/zigzag/cell_views.hpp"

namespace xanadu::vagent {

namespace abi = zigzag::vortex::abi;

namespace {

/// The key of the Initializer export: `$` names are VAgent's own, so no
/// declaration can take it.
constexpr std::string_view kInitializerKey = "$initialize";

constexpr std::string_view kImageRecordKey = "imageRecord";
constexpr std::string_view kOwnModuleKey   = "ownModule";
constexpr std::string_view kImageExtentKey = "imageExtent";

/// Points @p owner's record @p key at @p value, minting the record when it is
/// absent. Returns the record.
CellRef fileRecord(zigzag::ArenaManifold &arena, VortexCore &core,
                   const CellRef owner, const std::string_view key,
                   const CellRef value) {
  const auto rec = varsRecord(arena, core, owner, key, true);
  zigzag::expectWritten(
      arena.link(*rec, core.dims().values, DimVector::POS, value));
  return *rec;
}

} // namespace

abi::Result<abi::ModuleBuilder> agentModule(VortexCore &core,
                                            const LoweredImage &image,
                                            std::string versionLabel) {
  auto made =
      abi::ModuleBuilder::create(core, image.path, std::move(versionLabel));
  if (!made) return std::unexpected(std::move(made.error()));
  auto &builder = *made;
  auto &arena   = core.arena();
  for (const CellRef op : image.ops)
    if (auto added = builder.addOp(op); !added)
      return std::unexpected(std::move(added.error()));

  // The initializer, and on it the declaration table: the one export every
  // VAgent module has, and an image-class one, so the table is in S_img.
  auto init = builder.addDefinition(image.initializer);
  if (!init) return std::unexpected(std::move(init.error()));
  abi::Export initializer{.key        = std::string{kInitializerKey},
                          .kind       = abi::SymbolKind::Initializer,
                          .definition = *init,
                          .routine    = abi::RoutineDescriptor{
                                 .convention = abi::CallConvention::WingRoutine,
                                 .results    = {abi::ResultPort{}}}};
  initializer.payloads.push_back(
      abi::PayloadBlock{.namespaceId = std::string{kDeclarationsPayload},
                        .version     = kDeclarationsPayloadVersion,
                        .required    = true,
                        .root        = image.declarations,
                        .opaque      = std::nullopt});
  if (auto added = builder.addExport(initializer); !added)
    return std::unexpected(std::move(added.error()));

  // Every `def` of the agent is a Fragment over its head, the form RunCall
  // binds (§9.1 form C); every other declaration is Data over its symbol.
  std::set<std::string, std::less<>> methods;
  for (const auto &[name, head] : image.methods) {
    auto def = builder.addDefinition(head);
    if (!def) return std::unexpected(std::move(def.error()));
    abi::Export method{
        .key = name, .kind = abi::SymbolKind::Fragment, .definition = *def};
    if (const auto signature = image.signatures.find(name);
        signature != image.signatures.end())
      method.payloads.push_back(abi::signaturePayload(core, signature->second));
    if (auto added = builder.addExport(method); !added)
      return std::unexpected(std::move(added.error()));
    methods.insert(name);
  }
  for (const CellRef symbol : image.symbols) {
    const auto name = arena.textOf(symbol);
    if (methods.contains(name)) continue;
    auto def = builder.addDefinition(symbol);
    if (!def) return std::unexpected(std::move(def.error()));
    abi::Export declared{
        .key = name, .kind = abi::SymbolKind::Data, .definition = *def};
    if (const auto shared = image.shared.find(name);
        shared != image.shared.end())
      declared.payloads.push_back(
          abi::PayloadBlock{.namespaceId = std::string{kDeclarationPayload},
                            .version     = kDeclarationPayloadVersion,
                            .required    = false,
                            .root        = shared->second,
                            .opaque      = std::nullopt});
    if (auto added = builder.addExport(declared); !added)
      return std::unexpected(std::move(added.error()));
  }

  // An import that names a module of the core's rank is a dependency on its
  // exact generation. std:agent and std:meta are the checker's catalogs and
  // the executor's verbs, not modules, so they add none. A dependency binds
  // each export the bodies call (OAF-23), and each such call's holder is a
  // link site on that binding.
  if (const auto dims = abi::findModuleDimensions(core)) {
    std::vector<abi::ModuleId> ids;
    for (const auto &path : image.imports)
      if (const auto module = abi::findModuleByPath(core, path))
        if (const auto id = abi::recordedModuleId(core, *dims, *module))
          if (std::ranges::find(ids, *id) == ids.end()) ids.push_back(*id);
    for (const auto &site : image.linkSites)
      if (std::ranges::find(ids, site.id) == ids.end()) ids.push_back(site.id);
    for (const auto &id : ids) {
      std::vector<abi::ImportBinding> bindings;
      for (const auto &site : image.linkSites)
        if (site.id == id &&
            std::ranges::none_of(bindings, [&](const abi::ImportBinding &b) {
              return b.remote == site.key;
            }))
          bindings.push_back(
              {.remote = abi::ExportKey{site.key}, .localAlias = {}});
      if (auto added = builder.addDependency(id, bindings); !added)
        return std::unexpected(std::move(added.error()));
    }
    for (const auto &site : image.linkSites)
      if (auto added = builder.addLinkSite(site.holder, site.id,
                                           abi::ExportKey{site.key});
          !added)
        return std::unexpected(std::move(added.error()));
  }
  return made;
}

std::optional<CellRef> declarationTable(zigzag::ArenaManifold &arena,
                                        VortexCore &core,
                                        const CellRef module) {
  const auto dims = abi::findModuleDimensions(core);
  if (!dims || !arena.contains(module)) return std::nullopt;
  const auto payload = (*dims)[abi::ModuleDim::Payload];
  const auto root    = (*dims)[abi::ModuleDim::PayloadRoot];
  for (const CellRef symbol :
       zigzag::rankAfter(arena, module, core.dims().symbols))
    for (const CellRef record :
         abi::recordChain(arena, symbol, payload, core.dims().step))
      if (arena.textOf(record) == kDeclarationsPayload)
        if (const auto ref = arena.linked(record, root, DimVector::POS))
          return arena.handleTarget(*ref);
  return std::nullopt;
}

std::optional<CellRef> tableAgent(zigzag::ArenaManifold &arena,
                                  VortexCore &core, const CellRef table) {
  const auto holder = core.findDimension("d.holder");
  if (!holder) return std::nullopt;
  const auto ref = arena.linked(table, *holder, DimVector::POS);
  if (!ref) return std::nullopt;
  return arena.handleTarget(*ref);
}

std::optional<CellRef> declarationNamed(zigzag::ArenaManifold &arena,
                                        VortexCore &core, const CellRef table,
                                        const std::string_view name) {
  for (const CellRef symbol :
       zigzag::rankAfter(arena, table, declarationDim(core)))
    if (arena.textOf(symbol) == name) return symbol;
  return std::nullopt;
}

std::optional<CellRef> ownModuleOf(zigzag::ArenaManifold &arena,
                                   VortexCore &core, const CellRef home) {
  const auto rec = varsRecord(arena, core, home, kOwnModuleKey, false);
  if (!rec) return std::nullopt;
  const auto ref = arena.linked(*rec, core.dims().values, DimVector::POS);
  if (!ref) return std::nullopt;
  const auto module = arena.handleTarget(*ref);
  if (!module || !arena.contains(*module)) return std::nullopt;
  return module;
}

std::optional<CellRef> ownDeclarations(zigzag::ArenaManifold &arena,
                                       VortexCore &core, const CellRef home) {
  const auto module = ownModuleOf(arena, core, home);
  if (!module) return std::nullopt;
  return declarationTable(arena, core, *module);
}

std::optional<CellRef> agentModuleOf(zigzag::ArenaManifold &arena,
                                     VortexCore &core, const CellRef agent) {
  const auto dirs   = core.findOrMintDimension("d.dirs");
  const auto agents = core.findOrMintDimension("d.agents");
  for (const CellRef dir : zigzag::rankAfter(arena, core.home(), dirs))
    if (std::ranges::contains(zigzag::rankAfter(arena, dir, agents), agent))
      if (const auto module = ownModuleOf(arena, core, dir)) return module;
  return ownModuleOf(arena, core, core.home());
}

std::optional<CellRef> agentDeclarations(zigzag::ArenaManifold &arena,
                                         VortexCore &core,
                                         const CellRef agent) {
  const auto module = agentModuleOf(arena, core, agent);
  if (!module) return std::nullopt;
  return declarationTable(arena, core, *module);
}

std::expected<AgentRegistration, std::string>
registerAgentImage(zigzag::ArenaManifold &arena, VortexCore &core,
                   const CellRef module) {
  if (arena.outstandingMarks() != 0)
    return std::unexpected(
        "registerAgentImage: refused under a live mark, which would roll the "
        "registration back");
  const auto table = declarationTable(arena, core, module);
  if (!table)
    return std::unexpected(
        std::format("registerAgentImage: module {} carries no {} payload",
                    module, kDeclarationsPayload));
  const auto agent = tableAgent(arena, core, *table);
  if (!agent || !arena.contains(*agent))
    return std::unexpected(
        "registerAgentImage: the module declares no agent to register");
  const auto imageRecord =
      varsRecord(arena, core, *table, kImageRecordKey, false);
  const auto recordRef =
      imageRecord
          ? arena.linked(*imageRecord, core.dims().values, DimVector::POS)
          : std::nullopt;
  const auto opsRecord =
      recordRef ? arena.handleTarget(*recordRef) : std::nullopt;
  if (!opsRecord)
    return std::unexpected(
        "registerAgentImage: the declaration table files no imageRecord");

  AgentRegistration out{.module          = module,
                        .agent           = *agent,
                        .mintedDirectory = false,
                        .imageRecord     = *opsRecord,
                        .imageExtent     = 0};
  const auto home   = core.home();
  const auto dirs   = core.findOrMintDimension("d.dirs");
  const auto agents = core.findOrMintDimension("d.agents");
  // Find-or-replace per module: the fold under the context may already hold
  // a directory (spawn's pinned fold, resume's rebuild, an earlier cycle's
  // promote). A module's agent replaces the head of the directory stamped
  // with the same module path, or of an unstamped one; another module's
  // agent gets a directory of its own, appended and stamped, so several
  // modules' agents share one context (the staged compiler's shape).
  const auto stampedPath = [&](CellRef dir) -> std::optional<std::string> {
    const auto stamped = ownModuleOf(arena, core, dir);
    if (!stamped) return std::nullopt;
    return std::string(arena.textOf(*stamped));
  };
  const std::string path(arena.textOf(module));
  std::optional<CellRef> chosen;
  std::optional<CellRef> last;
  for (const CellRef dir : zigzag::rankAfter(arena, home, dirs)) {
    last = dir;
    if (chosen) continue;
    const auto stamp = stampedPath(dir);
    if (!stamp || *stamp == path) chosen = dir;
  }
  if (chosen) {
    out.directory = *chosen;
  } else {
    out.directory = arena.makeCell();
    zigzag::expectWritten(
        arena.link(last.value_or(home), dirs, DimVector::POS, out.directory));
    out.mintedDirectory = true;
  }
  if (const auto stamp = stampedPath(out.directory); !stamp || *stamp != path)
    fileRecord(arena, core, out.directory, kOwnModuleKey,
               refCell(arena, core, module));
  const auto head = arena.linked(out.directory, agents, DimVector::POS);
  if (head != std::optional{*agent}) {
    const auto second =
        head ? arena.linked(*head, agents, DimVector::POS) : std::nullopt;
    // Each link evicts from both ends, so the old head leaves the rank and
    // the spawned members after it keep their order.
    zigzag::expectWritten(
        arena.link(out.directory, agents, DimVector::POS, *agent));
    if (second && *second != *agent)
      zigzag::expectWritten(
          arena.link(*agent, agents, DimVector::POS, *second));
  }

  fileRecord(arena, core, home, kImageRecordKey, *opsRecord);
  fileRecord(arena, core, home, kOwnModuleKey, refCell(arena, core, module));
  // The extent last, after the image and every other registration cell, and
  // counting its own scalar: regenesisCycle treats a cell above it as
  // state-side.
  const auto extentRecord =
      varsRecord(arena, core, home, kImageExtentKey, true);
  out.imageExtent = static_cast<std::uint32_t>(arena.cellCount() + 1);
  zigzag::expectWritten(arena.link(
      *extentRecord, core.dims().values, DimVector::POS,
      arena.makeScalarCell(static_cast<std::int64_t>(out.imageExtent))));
  return out;
}

void unregisterAgentImage(zigzag::ArenaManifold &arena, VortexCore &core,
                          const AgentRegistration &registration) {
  const auto agents = core.findOrMintDimension("d.agents");
  const auto dirs   = core.findOrMintDimension("d.dirs");
  if (arena.contains(registration.agent) &&
      arena.contains(registration.directory) &&
      std::ranges::contains(
          zigzag::rankAfter(arena, registration.directory, agents),
          registration.agent))
    unlinkRank(arena, registration.agent, agents);
  if (registration.mintedDirectory && arena.contains(registration.directory))
    unlinkRank(arena, registration.directory, dirs);
  const auto key = recordKeyDim(core);
  for (const auto name : {kImageRecordKey, kOwnModuleKey, kImageExtentKey})
    if (const auto rec = varsRecord(arena, core, core.home(), name, false))
      unlinkRank(arena, *rec, key);
}

std::expected<AgentRegistration, std::string>
registerInPlace(VortexCore &core, const LoweredImage &image) {
  auto builder = agentModule(core, image);
  if (!builder)
    return std::unexpected("registerInPlace: " + builder.error().message);
  auto built = builder->build();
  if (!built)
    return std::unexpected("registerInPlace: " + built.error().message);
  return registerAgentImage(core.arena(), core, built->module);
}

std::expected<AgentHost, std::string>
loadAgentImage(const zigzag::Manifold *fold, const xanadu::SpanReader *reader,
               VortexCore &compile, const LoweredImage &image,
               abi::VmSetup setup, const ImportedModules &imports) {
  const auto describe = [](const std::string_view step,
                           const abi::Fault &fault) {
    return std::format("{}: {}", step, fault.message);
  };
  auto runtime = abi::Runtime::create({});
  if (!runtime) return std::unexpected(describe("runtime", runtime.error()));
  (*runtime)->registerPayloadSchema(std::string{kDeclarationsPayload},
                                    kDeclarationsPayloadVersion);
  // A list is read with the opcodes of lazy values, in a program that imports
  // nothing too.
  (*runtime)->enableExtension(std::string{zigzag::vortex::kLazyExtension});
  if (imports.enable) imports.enable(**runtime);
  // The hook stays in the base after this call, so it writes through a slot
  // it shares rather than a local.
  auto vmSlot  = std::make_shared<VortexVM *>(nullptr);
  auto base    = std::make_unique<abi::ContextBase>(abi::ContextBase{
         .manifold = fold,
         .reader   = reader,
         .setup    = [vmSlot, setup = std::move(setup)](VortexVM &vm) {
        *vmSlot = &vm;
        return setup ? setup(vm) : std::vector<abi::ProvidedService>{};
      }});
  auto context = (*runtime)->createContext({.base = base.get()});
  if (!context) return std::unexpected(describe("context", context.error()));
  auto *const vm = *vmSlot;
  if (imports.provide)
    if (auto provided = imports.provide(*vm); !provided)
      return std::unexpected("imports: " + provided.error());
  auto builder = agentModule(compile, image);
  if (!builder) return std::unexpected(describe("module", builder.error()));
  auto module = builder->finish(**context, {});
  if (!module) return std::unexpected(describe("finish", module.error()));
  auto info = (*context)->inspect(*module);
  if (!info) return std::unexpected(describe("inspect", info.error()));
  if (!info->id)
    return std::unexpected("inspect: the finished module carries no id");
  auto set = (*context)->moduleSet();
  if (!set) return std::unexpected(describe("module set", set.error()));
  const std::array modules{*module};
  auto published = (*context)->publish(*set, modules, {});
  if (!published)
    return std::unexpected(describe("publish", published.error()));
  auto instance = (*context)->instantiate(published->set, *info->id, {});
  if (!instance)
    return std::unexpected(describe("instantiate", instance.error()));
  auto imageCell = abi::imageModule(**context, *instance);
  if (!imageCell) return std::unexpected(describe("image", imageCell.error()));
  auto registered =
      registerAgentImage(vm->core().arena(), vm->core(), *imageCell);
  if (!registered) return std::unexpected(registered.error());
  return AgentHost{.runtime      = std::move(*runtime),
                   .base         = std::move(base),
                   .context      = std::move(*context),
                   .vm           = vm,
                   .id           = *info->id,
                   .instance     = *instance,
                   .registration = *registered};
}

std::expected<void, std::string> unloadAgentImage(AgentHost &host) {
  unregisterAgentImage(host.vm->core().arena(), host.vm->core(),
                       host.registration);
  if (auto unloaded = host.context->unload(host.instance); !unloaded)
    return std::unexpected("unload: " + unloaded.error().message);
  return {};
}

} // namespace xanadu::vagent
