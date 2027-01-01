/**
 * @file module.hpp
 * @brief A VAgent program as a module of the Vortex module ABI, and the
 *        registration of its instance image (vortex-module-abi.md §11.3).
 *
 * Lowering writes the program's cells and its declaration table; this file
 * turns them into a ModuleBuilder (exports, ops, dependencies, the
 * initializer and its `vagent.declarations` payload) and registers an image
 * of the built module on home for the executor: the agent on home's first
 * directory, by find-or-replace, and the three `home +d.vars` records
 * (`imageRecord`, `ownModule`, `imageExtent`) that a context over the lineage
 * fold reads back.
 */
#ifndef COMMON_XANADU_VAGENT_MODULE_HPP
#define COMMON_XANADU_VAGENT_MODULE_HPP

#include <cstdint>
#include <expected>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

#include "common/xanadu/vagent/decls.hpp"
#include "common/xanadu/vortex/module_abi.hpp"
#include "common/xanadu/vortex/module_builder.hpp"

namespace xanadu::vagent {

/// The payload block that carries the declaration table on the module's
/// Initializer export. Required: a runtime that does not know it cannot run
/// the module, so it registers the schema (Runtime::registerPayloadSchema).
inline constexpr std::string_view kDeclarationsPayload = "vagent.declarations";
inline constexpr std::uint32_t kDeclarationsPayloadVersion = 1;

/// A ModuleBuilder over @p image's cells in @p core, unbuilt: every
/// declaration a Data export, every agent `def` a Fragment export over its
/// head, the Initializer over the image's status op with the declaration
/// table as its payload, the program's ops, and a dependency on each imported
/// path that names a module of @p core's rank with an id. The caller builds
/// (in place) or finishes (into a context).
[[nodiscard]] zigzag::vortex::abi::Result<zigzag::vortex::abi::ModuleBuilder>
agentModule(VortexCore &core, const LoweredImage &image,
            std::string versionLabel = "1");

/// The declaration table of a VAgent module: the payload root of its
/// `vagent.declarations` block. Absent for a module that has none.
[[nodiscard]] std::optional<CellRef>
declarationTable(zigzag::ArenaManifold &arena, VortexCore &core,
                 CellRef module);

/// The agent a declaration table belongs to (its `+d.holder` reference).
[[nodiscard]] std::optional<CellRef>
tableAgent(zigzag::ArenaManifold &arena, VortexCore &core, CellRef table);

/// The declaration named @p name on @p table's rank.
[[nodiscard]] std::optional<CellRef>
declarationNamed(zigzag::ArenaManifold &arena, VortexCore &core, CellRef table,
                 std::string_view name);

/// The module the `home +d.vars ownModule` record names, if one is filed.
[[nodiscard]] std::optional<CellRef>
ownModuleOf(zigzag::ArenaManifold &arena, VortexCore &core, CellRef home);

/// The declaration table of the module the `ownModule` record names: the
/// explicit own-module table every bare declaration name resolves in. Walked,
/// never cached, so the read survives re-genesis.
[[nodiscard]] std::optional<CellRef>
ownDeclarations(zigzag::ArenaManifold &arena, VortexCore &core, CellRef home);

/// The module of the directory that holds @p agent: the stamp
/// registerAgentImage files on each module's directory, falling back to the
/// home `ownModule` record when the directory carries none.
[[nodiscard]] std::optional<CellRef>
agentModuleOf(zigzag::ArenaManifold &arena, VortexCore &core, CellRef agent);

/// The declaration table of agentModuleOf(@p agent).
[[nodiscard]] std::optional<CellRef>
agentDeclarations(zigzag::ArenaManifold &arena, VortexCore &core,
                  CellRef agent);

/// What registerAgentImage wrote, so teardown unlinks exactly that.
struct AgentRegistration {
  CellRef module{};
  CellRef agent{};
  CellRef directory{};
  /// The directory was minted by this registration, not found on home.
  bool mintedDirectory{false};
  /// The finalizeProgramImage-shaped record of the module's ops.
  CellRef imageRecord{};
  /// The arena's cell count after the registration, its own scalar counted.
  std::uint32_t imageExtent{0};
};

/// Registers @p module's agent for the executor in @p arena (§11.3): the
/// first directory on `home +d.dirs` (minted at the tail when there is
/// none, never a second) gets the agent as its head, replacing a previous
/// head and keeping the members after it; then `home +d.vars` gets
/// `imageRecord` (the module's op enumeration in the image-record shape),
/// `ownModule` (a reference to @p module) and, last, `imageExtent`, the
/// arena's cell count with its own scalar counted. A record already filed
/// is repointed. Refused when the module carries no declaration table or the
/// table names no agent, or under a live mark.
[[nodiscard]] std::expected<AgentRegistration, std::string>
registerAgentImage(zigzag::ArenaManifold &arena, VortexCore &core,
                   CellRef module);

/// Unlinks what @p registration wrote: the agent from its directory (the
/// head it replaced is not restored), the directory from home when the
/// registration minted it, and the three home records. A registration whose
/// cells are gone is a no-op.
void unregisterAgentImage(zigzag::ArenaManifold &arena, VortexCore &core,
                          const AgentRegistration &registration);

/// The modules a program imports from outside the std: catalogs, as the host
/// that built them hands them to a run (module_host.hpp).
struct ImportedModules {
  /// Enables the extensions and payload schemas they need.
  std::function<void(zigzag::vortex::abi::Runtime &)> enable;
  /// Publishes each on the core of a VM, with the modules it depends on, and
  /// tells the VM what each of them could not export.
  std::function<std::expected<void, std::string>(VortexVM &)> provide;
  /// Decides on the capabilities they request of the agent's turns.
  zigzag::vortex::abi::CapabilityDecision grant;
};

/// The ABI side of a run: the runtime and context the module lives in, its
/// published id, its instance, and what the registration of the instance
/// image wrote. Move-only; the context must outlive nothing it holds.
struct AgentHost {
  std::unique_ptr<zigzag::vortex::abi::Runtime> runtime;
  std::unique_ptr<zigzag::vortex::abi::ContextBase> base;
  std::unique_ptr<zigzag::vortex::abi::Context> context;
  /// The context's VM, handed to its setup hook: a producer reaches the
  /// cells imageModule names through it (§11.3).
  VortexVM *vm{nullptr};
  zigzag::vortex::abi::ModuleId id;
  zigzag::vortex::abi::InstanceHandle instance;
  AgentRegistration registration;
};

/// The runner's order (§11.3): builds @p image's module from @p compile,
/// finishes, publishes and instantiates it in a fresh ABI context over
/// @p fold (read through @p reader), then registers the instance image's
/// agent on that context's home. @p setup runs on the context's VM as its
/// own setup hook does; the payload schema is registered here. The program's
/// @p imports, if it has any, are enabled and provided first.
[[nodiscard]] std::expected<AgentHost, std::string>
loadAgentImage(const zigzag::Manifold *fold, const xanadu::SpanReader *reader,
               VortexCore &compile, const LoweredImage &image,
               zigzag::vortex::abi::VmSetup setup = {},
               const ImportedModules &imports     = {});

/// Teardown before unload: unlinks the registration, which roots the agent
/// from home, a base-region cell, then unloads the instance.
[[nodiscard]] std::expected<void, std::string>
unloadAgentImage(AgentHost &host);

/// The in-place path tests and tools use: builds @p image's module in
/// @p core (unpublished) and registers that template as the image. A runner
/// instantiates instead and registers the instance image.
[[nodiscard]] std::expected<AgentRegistration, std::string>
registerInPlace(VortexCore &core, const LoweredImage &image);

} // namespace xanadu::vagent

#endif // COMMON_XANADU_VAGENT_MODULE_HPP
