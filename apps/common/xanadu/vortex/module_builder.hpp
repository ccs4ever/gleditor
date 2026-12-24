/**
 * @file module_builder.hpp
 * @brief The producer surface of the Vortex module ABI: a compiler's
 *        validated route from its own cells to a module
 *        (vortex-module-abi.md §6.7, §7.1, §9.1).
 *
 * The one ABI header that names a CellRef. A compiler holds its code in its
 * own VortexCore; the builder records the definitions, ops, dependencies,
 * services, extensions and exports, refuses what the topology rules of §6.3
 * or the descriptor validity table of §9.1 forbid, and writes the module's
 * cells unreachable from `d.stdlib`: building never publishes.
 *
 * `build()` writes the cells in the source core and records the ModuleId;
 * `finish(Context &, const LinkOptions &)` verifies the module, imports that
 * closure into a context's arena and registers it there.
 */
#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <variant>
#include <vector>

#include "common/xanadu/vortex/module_abi.hpp"
#include "common/xanadu/vortex/module_descriptor.hpp"
#include "common/xanadu/vortex/module_signature.hpp"
#include "common/xanadu/vortex/vortex_core.hpp"

namespace xanadu {
class SpanReader;
}

namespace zigzag::vortex {
class VortexVM;
class VortexStdLib;
struct InstallerModuleRow;
} // namespace zigzag::vortex

namespace zigzag::vortex::abi {

/// A service a context's setup hook installed (§7.9).
struct ProvidedService {
  std::string service;
  std::uint32_t version{};
};

/// Runs on each new context's VM after its WorkerContext is built and before
/// its cursor pool is spawned (§7.14), and returns the services it installed;
/// MissingService is decided on that list (§7.9). It runs on worker threads
/// concurrently, so it must be reentrant.
using VmSetup = std::function<std::vector<ProvidedService>(VortexVM &)>;

/// What a context runs over: one read-only base (none for a base-less arena),
/// the reader of its text, and the setup hook.
struct ContextBase {
  const Manifold *manifold{nullptr};
  const xanadu::SpanReader *reader{nullptr};
  VmSetup setup;
};

/// Registry-only: records (cell, epochOfCell) for a cell that already exists
/// in @p context's arena (a program running there minted it), mints no cell,
/// and so is legal at any time. The handle goes Stale if a release truncates
/// the cell; a collection renumbers it. InvalidHandle for a cell the arena
/// does not hold.
[[nodiscard]] Result<CellHandle> adopt(Context &context, CellRef cell) noexcept;

/// Registry-only: the module cell of an instance's image (§6.9), valid until
/// the next collection. A frontend that registers its own state against an
/// image starts here (VAgent, §11.3). InvalidState for an instance with no
/// image.
[[nodiscard]] Result<CellRef> imageModule(Context &context,
                                          InstanceHandle instance) noexcept;

/// The actual slots of one call site of an inline template (OAF-19,
/// `ext.inline-templates`), cells of the compiler's own core.
struct TemplateActuals {
  std::span<const CellRef> operands; ///< one per Slot parameter, in order
  std::span<const CellRef> results;  ///< one per Slot result, in order
};
/// The first and last instruction cell of one expansion, for the compiler to
/// splice into its chain; the last is the template's Nop join.
struct TemplateExpansion {
  CellRef first{noCell};
  CellRef last{noCell};
};

/// Reads the InlineTemplate @p tmpl names from @p owner, checks it as verify
/// does, and clones it into the compiler's own core @p into: a fresh cell for
/// every instruction, private slot and constant (so two expansions share no
/// cell and nothing of the template is linked to the compiler's graph), the
/// control targets remapped to the clones, and the actual slots bound where the
/// formal and result slots stood. It runs no code and takes no instance: a
/// template has no runtime entry, and a SymbolHandle already names one
/// generation. InvalidHandle or Stale for a bad handle; Unsupported for an
/// export that is not an InlineTemplate; Refused{ArityMismatch} for a slot
/// count that is not the descriptor's; Refused{WrongValueClass} for an actual
/// that is not a cell of @p into; Malformed{MalformedDescriptor} for a template
/// that does not verify. Nothing is written to @p into on a refusal.
[[nodiscard]] Result<TemplateExpansion>
expandTemplate(const Context &owner, SymbolHandle tmpl, VortexCore &into,
               const TemplateActuals &actuals) noexcept;

/// A frontend payload block (§6.2): a cell subtree plus an optional
/// scalar-only part.
struct PayloadBlock {
  std::string namespaceId; ///< "vql.data-bindings", "vpl.view", ...
  std::uint32_t version{};
  bool required{}; ///< an unknown required block refuses; optional is dropped
  CellRef root{noCell}; ///< becomes a reference cell
  std::optional<std::variant<std::string, double, std::int64_t, bool>> opaque;
};

/// The block by which an export publishes @p signature (kSignaturePayload).
[[nodiscard]] PayloadBlock signaturePayload(VortexCore &core,
                                            const Signature &signature);

/// The producer's export record (§9.1). The consumer sees ExportInfo.
struct Export {
  ExportKey key; ///< a PredicateKey for PredicateSet, a name otherwise
  SymbolKind kind{SymbolKind::Routine};
  DefinitionRef definition{0}; ///< the entry; authoritative
  /// Serialized as a signature record (form D, §9.1). Absent: the descriptor
  /// is derived from the executable records (forms A to C).
  std::optional<RoutineDescriptor> routine;
  /// Form A: the definition is a frame or closure descriptor, and the
  /// signature row is a reference cell naming it. Needs no `routine`.
  bool frameSignature{false};
  std::optional<LogicDescriptor> logic;
  /// A GraphEntry's output slots, in program order (§6.2: `+d.module.output`).
  std::vector<DefinitionRef> outputs;
  std::vector<PayloadBlock> payloads;
};

/// What build() wrote: the unpublished module cell and its id.
struct BuiltModule {
  CellRef module{noCell};
  ModuleId id;
};

class ModuleBuilder {
public:
  /// @p source is the compiler's own core. Mints the module dimensions there,
  /// so it is refused with OpenScope while a mark is outstanding and one is
  /// missing (§6.2).
  [[nodiscard]] static Result<ModuleBuilder>
  create(VortexCore &source, ModulePath path, std::string versionLabel);

  /// Records @p entry as the next definition. Malformed when the source
  /// arena does not hold it.
  Result<DefinitionRef> addDefinition(CellRef entry);
  /// Records an instruction of the op enumeration (§6.2). The closure walk
  /// takes an instruction-shaped cell this list omits for another module's.
  Result<void> addOp(CellRef instruction);
  /// Records an exact dependency and its bindings (§6.5). A second record
  /// for one id, or two bindings of one remote key, is
  /// Malformed{MalformedDescriptor}.
  Result<void> addDependency(const ModuleId &id,
                             std::span<const ImportBinding> bindings);
  Result<void> addService(const ServiceRequirement &service);
  Result<void> addExtension(std::string id, bool required);
  /// Makes @p holder, a LinkedCall's first operand, the link site of the
  /// binding @p key of the dependency @p id (ext.linked-calls, OAF-23):
  /// build() points it at that binding row, so the call site is part of the
  /// module's identity. The dependency and binding must already be added;
  /// the extension is named as required the first time. Malformed otherwise.
  Result<void> addLinkSite(CellRef holder, const ModuleId &id,
                           const ExportKey &key);
  /// Records a module-level payload block (§6.2): `+d.module.payload` on the
  /// module cell, a root of the closure walk, so it is inside the ModuleId. A
  /// second block of one namespace, an empty namespace, or a root outside the
  /// source arena is Malformed{MalformedDescriptor}. Written in canonical order
  /// (by namespace), whatever order the producer added them in.
  Result<void> addPayload(const PayloadBlock &block);
  /// Refuses a second export with the same key (DuplicateExport), a key of
  /// the wrong form for the kind, a definition outside the table, a second
  /// Initializer, and a routine descriptor that §9.1's validity table
  /// forbids (Malformed{MalformedDescriptor}).
  Result<void> addExport(const Export &record);

  /// build(), then imports the module's closure into @p context's arena with
  /// importCells (§6.9), verifies it there, and registers its ops: a built,
  /// unpublished ModuleHandle. A module whose id the context already has
  /// returns that generation's handle. OpenScope while a scope is open.
  [[nodiscard]] Result<ModuleHandle> finish(Context &context,
                                            const LinkOptions &options);

  /// Writes the module's cells in the source core, unpublished, computes the
  /// ModuleId over them (module_identity.hpp), and writes the id row last.
  /// Refused with OpenScope while a mark is outstanding: release() would
  /// truncate the cells. A builder builds once.
  Result<BuiltModule> build();

  [[nodiscard]] const ModulePath &path() const noexcept { return path_; }
  [[nodiscard]] std::span<const Export> exports() const noexcept {
    return exports_;
  }

private:
  /// The checks addExport and addPayload share for one payload block.
  [[nodiscard]] std::optional<Fault>
  checkPayload(const PayloadBlock &block, const std::string &owner) const;
  ModuleBuilder(VortexCore &source, ModuleDimensions dims, ModulePath path,
                std::string version)
      : source_(&source), dims_(dims), path_(std::move(path)),
        version_(std::move(version)) {}

  VortexCore *source_;
  ModuleDimensions dims_;
  ModulePath path_;
  std::string version_;
  std::vector<CellRef> definitions_;
  std::vector<CellRef> ops_;
  std::vector<DependencyInfo> dependencies_;
  std::vector<ServiceRequirement> services_;
  std::vector<ExtensionRequirement> extensions_;
  std::vector<PayloadBlock> payloads_;
  std::vector<Export> exports_;
  struct LinkSiteRecord {
    CellRef holder;
    ModuleId id;
    ExportKey key;
  };
  std::vector<LinkSiteRecord> linkSites_;
  bool built_{false};
};

/// The installer: how the standard library and a host put their in-place
/// modules on a core's rank (§6.7, §7.10, PR-11). An installer module runs in
/// place, so it is written where its routines already are, with the records
/// a context needs at creation and nothing more: the module cell, its header
/// and manifest rows, and one symbol with a kind row per export, plus a
/// signature for a HostRoutine. Its definition table and op enumeration are
/// built lazily (materializeInstallerTables). Its ModuleId is a constant of
/// the installer generation that the caller supplies, checked by a test
/// against recomputeInstallerModuleId on a context that has run nothing.
class ModuleInstaller {
public:
  /// Begins one module over @p stdlib's core. Mints the module dimensions
  /// when missing, so OpenScope while a mark is outstanding.
  [[nodiscard]] static Result<ModuleInstaller> create(VortexStdLib &stdlib,
                                                      ModulePath path,
                                                      std::string versionLabel,
                                                      const ModuleId &id);
  /// The same over module dimensions the caller already holds, so a
  /// catalog of modules finds them once.
  [[nodiscard]] static ModuleInstaller
  create(VortexStdLib &stdlib, const ModuleDimensions &dims, ModulePath path,
         std::string versionLabel, const ModuleId &id);

  /// The module already on the core's rank under this path and id, which a
  /// caller checks before it builds, so a second installation is a no-op
  /// (PR-11).
  [[nodiscard]] std::optional<CellRef> installed() const;

  /// Records @p entry as the export @p name. Its kind follows from how the
  /// stdlib registered the cell: a native routine is a HostRoutine, a cell
  /// with wing parameters a wing Routine, anything else Data. Refuses a
  /// second export of one name (DuplicateExport) and a cell the arena does
  /// not hold.
  Result<void> addExport(std::string name, CellRef entry);

  /// Records @p descriptor, a frame or closure descriptor on this core, as
  /// the export @p name: a frame Routine (§9.1 form A) every caller reaches
  /// by InvokeFrame, ApplyClosure or a linked call. A @p signature, as
  /// module_signature.hpp writes one, is published with it. Refuses as
  /// addExport does, a cell that is no descriptor and a signature that does
  /// not read.
  Result<void> addFrameExport(std::string name, CellRef descriptor,
                              std::string_view signature = {});

  /// Takes @p existing, a generation of this path and id already on the rank
  /// (a base that a VAgent image promote reached), as this library's: each
  /// export's routine is registered on the existing generation's entry, so
  /// a call through the base's cells runs this library's routines. One id is
  /// one module (§6.7); the cells this installer built stay unpublished.
  /// Refused as Malformed{MalformedDescriptor} when an export's cells and the
  /// existing generation's differ in shape, which their equal ids exclude.
  Result<void> adopt(CellRef existing);

  /// Writes the module's cells and publishes it with the one d.stdlib link,
  /// then records it with the stdlib as an installer module. OpenScope while
  /// a mark is outstanding. An installer installs once.
  Result<CellRef> install();

  [[nodiscard]] const ModulePath &path() const noexcept { return path_; }

private:
  struct Entry {
    std::string name;
    CellRef entry{noCell};
    bool frame{false};
    std::optional<Signature> signature{};
  };
  ModuleInstaller(VortexStdLib &stdlib, ModuleDimensions dims, ModulePath path,
                  std::string version, const ModuleId &id)
      : stdlib_(&stdlib), dims_(dims), path_(std::move(path)),
        version_(std::move(version)), id_(id) {}

  VortexStdLib *stdlib_;
  ModuleDimensions dims_;
  ModulePath path_;
  std::string version_;
  ModuleId id_;
  std::vector<Entry> exports_;
  bool installed_{false};
};

/// A host's installation of one catalog module (std:ui, std:xuzz, ...):
/// returns the module already on the rank by @p row's path and id (PR-11),
/// else runs @p build over a fresh installer and installs it. A refusal is a
/// defect of the catalog, so it throws std::logic_error.
CellRef installModule(VortexStdLib &stdlib, const InstallerModuleRow &row,
                      const std::function<void(ModuleInstaller &)> &build);

/// Builds an installer module's definition table (one reference cell per
/// distinct export entry) and op enumeration (every instruction its exports
/// reach before another module's cells) when it has none (§7.10). Run at the
/// first export, verify or digest of the module; a second call writes
/// nothing. OpenScope while a mark is outstanding.
Result<void> materializeInstallerTables(VortexStdLib &stdlib, CellRef module);

/// The ModuleId an installer module's cells hash to (§6.4), with its tables
/// materialized first: what the installer's constant must equal.
/// Refused{Unsupported} once the stdlib has run one of its routines in place,
/// since a run writes the wing cells the digest reads (§6.4).
[[nodiscard]] Result<ModuleId> recomputeInstallerModuleId(VortexStdLib &stdlib,
                                                          CellRef module);

} // namespace zigzag::vortex::abi
