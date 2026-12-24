/**
 * @file limits.hpp
 * @brief Every engine limit that is a `system://settings` row: one registry,
 *        one struct, read once from a store and handed to what runs
 *        (design/projects/limits-as-settings.md §3).
 *
 * Device-free and above `vortex/`, `vql/` and `vagent/`, which own their
 * limits structs and the `LimitRow` tables beside them; this file composes
 * them. The default of a row is the member initialiser of its struct, so the
 * seeded setting, the reader and the engine fallback cannot disagree.
 *
 * Nothing on a hot path reads the store: a value is copied into the struct the
 * component already owns, by `apply`, when a host starts and again whenever
 * `system://settings` is edited.
 */
#ifndef COMMON_XANADU_LIMITS_HPP
#define COMMON_XANADU_LIMITS_HPP

#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "common/xanadu/evidence/evidence_limits.hpp"
#include "common/xanadu/identity/identity_limits.hpp"
#include "common/xanadu/interaction_limits.hpp"
#include "common/xanadu/limit_number.hpp"
#include "common/xanadu/limit_row.hpp"
#include "common/xanadu/nesting_limits.hpp"
#include "common/xanadu/publication_limits.hpp"
#include "common/xanadu/quotation_limits.hpp"
#include "common/xanadu/store.hpp"
#include "common/xanadu/store_limits.hpp"
#include "common/xanadu/swarm_limits.hpp"
#include "common/xanadu/system_docs.hpp"
#include "common/xanadu/user_permascroll.hpp"
#include "common/xanadu/vagent/vagent_limits.hpp"
#include "common/xanadu/vicon/parse_limits.hpp"
#include "common/xanadu/vlace/run_limits.hpp"
#include "common/xanadu/vortex/logic_limits.hpp"
#include "common/xanadu/vortex/mesh_limits.hpp"
#include "common/xanadu/vortex/or_parallel.hpp"
#include "common/xanadu/vortex/runtime_limits.hpp"
#include "common/xanadu/vortex/shape_limits.hpp"
#include "common/xanadu/vortex/stdlib_limits.hpp"
#include "common/xanadu/vortex/vortex_stdlib.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"
#include "common/xanadu/vpl/run_limits.hpp"
#include "common/xanadu/vprolog/parse_limits.hpp"
#include "common/xanadu/vql/compile_limits.hpp"
#include "common/xanadu/vql/run_limits.hpp"
#include "common/xanadu/zigzag/arena_limits.hpp"

namespace zigzag::vortex {
struct WorkerContext;
}
namespace xanadu::vql {
class VQLEngine;
struct QueryExecutionOptions;
} // namespace xanadu::vql
namespace xanadu::vpl {
class VPLEngine;
}

namespace xanadu {

/// The UI scheduler's tick and the garbage-collection cadence.
struct SchedulerLimits {
  std::size_t cycleBudget{1000};
  std::size_t gcIntervalFrames{300};
  bool operator==(const SchedulerLimits &) const = default;
};

inline constexpr std::array kSchedulerLimitRows{
    limitRow<&SchedulerLimits::cycleBudget>(
        "vortex.scheduler.cycle_budget", "VM steps",
        "VM steps the UI scheduler may spend on one tick"),
    limitRow<&SchedulerLimits::gcIntervalFrames>(
        "vortex.scheduler.gc_interval_frames", "frames",
        "UI frames between background reachability sweeps"),
};

/// A limit's value: an integer row's `int64_t` or a real row's `double`.
using LimitValue = std::variant<std::int64_t, double>;

/// Every limit in force for one host or program. Each member is the struct the
/// owning subsystem already reads; a card that adds a subsystem's rows adds a
/// member here and one `add(...)` line in `limitRegistry()`.
struct EngineLimits {
  zigzag::vortex::RuntimeLimits abi{};
  zigzag::vortex::FrameLimits frame{};
  zigzag::vortex::LogicLimits logic{};
  zigzag::vortex::ShapeLimits shape{};
  SchedulerLimits scheduler{};
  vagent::VagentLimits vagent{};
  zigzag::vortex::mesh::MeshLimits mesh{};
  // L2: the VM structs, the logic and stdlib bounds, and the run cycles of the
  // four languages.
  zigzag::vortex::StepLimits step{};
  zigzag::vortex::LogicalClosureLimits closure{};
  zigzag::vortex::GuardLimits guard{};
  zigzag::vortex::ScopedChoiceLimits choice{};
  zigzag::vortex::LogicalBindingsLimits bindings{};
  zigzag::vortex::ProjectionLimits projection{};
  zigzag::vortex::OrParallelLimits orParallel{};
  zigzag::vortex::StdLibLimits stdlib{};
  vql::VqlRunLimits vql{};
  vpl::VplRunLimits vpl{};
  vpl::VplParseLimits vplParse{};
  vprolog::VprologParseLimits vprologParse{};
  vicon::ViconParseLimits viconParse{};
  NestingLimits nesting{};
  vlace::VlaceLimits vlace{};
  // L3: the VQL compile and static ceilings.
  vql::VqlCompileLimits vqlCompile{};
  // L6: the ZigZag arena and its readers, and quotation resolution.
  zigzag::ZigzagLimits arena{};
  QuotationLimits quotation{};
  // L8: the evidence adapters (capture, effects, mail, IRC, composition, ...).
  evidence::EvidenceLimits evidence{};
  // L7: the store and session container, publication, swarm, identity, and the
  // view/link/collaborator bounds.
  StoreLimits store{};
  PublicationLimits publication{};
  SwarmLimits swarm{};
  identity::IdentityLimits peerIdentity{};
  InteractionLimits interaction{};

  bool operator==(const EngineLimits &) const = default;

  /// A row a store held but the registry refused, and why.
  struct Refusal {
    std::string key;
    std::string reason;
    bool operator==(const Refusal &) const = default;
  };
  struct Loaded;

  /// Reads every row from @p store in one pass. A row the store lacks keeps its
  /// default silently; one that is not an integer, or is outside the row's
  /// `min`/`max`, keeps its default and is reported. An invalid store yields
  /// the defaults.
  [[nodiscard]] static Loaded load(const SystemStoreModel &model);
  /// `load`, with each refusal logged to `xuzz.limits`.
  [[nodiscard]] static EngineLimits fromModel(const SystemStoreModel &model);
  /// `fromModel` over the settings @p store holds.
  [[nodiscard]] static EngineLimits fromStore(const Store &store);

  /// Sets the row named @p key to @p value, checked against the row's range:
  /// the per-row override a command-line flag uses (R4). Names the row when it
  /// refuses.
  /// An integer row refuses a real, whole or not; a real row accepts an
  /// integer that a double says exactly. Nothing is converted silently.
  [[nodiscard]] std::expected<void, Refusal> set(std::string_view key,
                                                 LimitValue value);
  /// The value of the integer row named @p key; nothing for a real row or an
  /// unknown key (`number` reads either kind).
  [[nodiscard]] std::optional<std::int64_t> value(std::string_view key) const;
  /// The value of the row named @p key, whichever type the row has.
  [[nodiscard]] std::optional<LimitValue> number(std::string_view key) const;

  /// Copies the limits a context's VM and stdlib hold onto @p context. Called
  /// for the primary context and every worker context, by `makeWorkerContext`
  /// and by each live reload, so a row cannot reach one and miss another.
  void apply(zigzag::vortex::WorkerContext &context) const;
  /// The frame ceilings of one VM, for a program that builds a bare VM rather
  /// than a context.
  void apply(zigzag::vortex::VortexVM &vm) const;
  /// The ABI, goal and logic bounds of one stdlib, for the same.
  void apply(zigzag::vortex::VortexStdLib &stdlib) const;
  /// The shape and path ceilings and the reclaim trigger of a VQL engine.
  void apply(vql::VQLEngine &engine) const;
  /// Puts the mesh limits in force for the process (`setMeshLimits`): mesh
  /// objects read them where they check, so an object made before this call
  /// sees the new values at its next check. `artifactNodes` follows the
  /// module ABI row `vortex.mesh.max_artifact_nodes`. Called by the host's
  /// live reload and by a program's start and refresh.
  void applyMesh() const;
  /// Puts the limits of the language front ends in force for the process, as
  /// `applyMesh` does the mesh's: the VQL compile ceilings, the vlace nesting
  /// bounds and the vagent bounds. Each is read where it checks, so a compile
  /// or a run begun before an edit sees it at its next check. Called by the
  /// host's live reload and by a program's start and refresh, beside
  /// `applyMesh`.
  void applyLanguages() const;
  /// Puts the arena limits in force for the process (`setZigzagLimits`): an
  /// arena, decoder or reader checks them where it checks, so one made before
  /// this call sees the new values at its next check. `promotionCells`
  /// follows the row `vortex.promote.max_cells`. The `lens.sqlite.*` rows
  /// reach a database opened after the call. Called by the host's live reload
  /// and by a program's start and refresh.
  void applyArena() const;
  /// Puts the quotation limits in force for the process
  /// (`setQuotationLimits`), the same way.
  void applyQuotation() const;
  /// Puts the evidence adapters' limits in force for the process
  /// (`evidence::setEvidenceLimits`). A job reads them when it is made and
  /// keeps them to its end, so an edit reaches jobs started after it.
  void applyEvidence() const;
  /// Puts the L7 limits in force for the process (`setStoreLimits`,
  /// `setPublicationLimits`, `setSwarmLimits`, `identity::setIdentityLimits`,
  /// `setInteractionLimits`). Each reader takes its snapshot where it checks,
  /// or, for a service, when the service is made (the row's note says which).
  void applyStoreAndNetwork() const;
  /// The VQL run ceiling of one executor's options.
  void apply(vql::QueryExecutionOptions &options) const;
  /// The VPL cycle budget of one engine.
  void apply(vpl::VPLEngine &engine) const;
  /// The OR-parallel spark bounds of one coordinator.
  void apply(zigzag::vortex::OrParallelCoordinator &coordinator) const;
};

/// The limits a store yields, with every value it refused.
struct EngineLimits::Loaded {
  EngineLimits limits;
  std::vector<Refusal> refused;
};

/// One row of the registry, over `EngineLimits` as a whole. A row has one type:
/// an integer row fills `min`, `max`, `fallback`, `get` and `set`; a real row
/// (`real`) fills the `real*` members and `getReal`/`setReal` instead.
struct LimitEntry {
  std::string_view key;
  std::string_view unit;
  std::int64_t min{0};
  std::int64_t max{0};
  std::int64_t fallback{0};
  bool real{false};
  double realMin{0.0};
  double realMax{0.0};
  double realFallback{0.0};
  /// `Role: <role> (unit: <unit>)[; <cost>]`, the form of the module ABI rows.
  std::string notes;
  std::function<std::int64_t(const EngineLimits &)> get;
  std::function<void(EngineLimits &, std::int64_t)> set;
  std::function<double(const EngineLimits &)> getReal;
  std::function<void(EngineLimits &, double)> setReal;
};

/// Every row, in seed order. Built once.
[[nodiscard]] std::span<const LimitEntry> limitRegistry();
/// The row named @p key.
[[nodiscard]] std::optional<std::reference_wrapper<const LimitEntry>>
findLimit(std::string_view key);

/// The `vagent.*` keys @p model holds that no registry row and no catalogue
/// setting names, sorted: a value saved under a key that was renamed or
/// deleted, which nothing reads any more. Names only; a value is never
/// returned, and the store is not touched.
[[nodiscard]] std::vector<std::string>
unknownVagentKeys(const SystemStoreModel &model);

/// Logs one warning to `xuzz.limits` for every key `unknownVagentKeys` names,
/// without its value and without guessing a new name.
void warnUnknownVagentKeys(const SystemStoreModel &model);

/// The `SettingSpec` of every registry row, for `defaultSettingSpecs` to
/// append: integer-typed, default read from the struct, `Role:` notes.
[[nodiscard]] std::vector<SettingSpec> seedLimitSpecs();

/// No settings store at that place: a fresh machine, not a fault.
struct SettingsStoreAbsent {};
/// A store is there and this build cannot read it.
struct SettingsStoreUnreadable {
  std::string what;
};
using SettingsStoreRefusal =
    std::variant<SettingsStoreAbsent, SettingsStoreUnreadable>;

/// Opens the settings store in @p directory for reading only. It never
/// creates a directory, moves anything aside or writes to the user's files
/// (the store is theirs and `xuzz` owns it): the two files are read into a
/// private copy that `Store::load` opens, because `load` opens in place
/// read-write and `Store::save` rewrites in place, so a reader arriving
/// mid-save could write over the writer's header. A copy that raced a save is
/// detected and taken again. A program with no settings store runs on the
/// defaults.
///
/// The store's text (every setting's name) is spans of the author's
/// permascroll, so it is read over @p permascroll; without one a store opens
/// and reads as empty. The permascroll is the author's append-only primedia,
/// which another process may be appending to, as `xuzz session export` also
/// reads it.
[[nodiscard]] std::expected<std::unique_ptr<Store>, SettingsStoreRefusal>
readSettingsStore(const std::filesystem::path &directory,
                  std::shared_ptr<UserPermascroll> permascroll);
/// `readSettingsStore` over the author's own `system://settings`
/// (`systemDocDirectory(SystemDocKind::Settings)`) and default permascroll
/// (`PermascrollRegistry::defaultUser()`).
[[nodiscard]] std::expected<std::unique_ptr<Store>, SettingsStoreRefusal>
readSettingsStore();

} // namespace xanadu

#endif // COMMON_XANADU_LIMITS_HPP
