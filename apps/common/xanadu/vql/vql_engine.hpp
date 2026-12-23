/**
 * @file vql_engine.hpp
 * @brief Direct query evaluation engine for VQL v16.0 operating over
 * ArenaManifold and Store.
 */
#ifndef COMMON_XANADU_VQL_VQL_ENGINE_HPP
#define COMMON_XANADU_VQL_VQL_ENGINE_HPP

#include "common/xanadu/source_budget.hpp"
#include <cstdint>
#include <expected>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "common/xanadu/vortex/shape_limits.hpp"
#include "common/xanadu/vql/query_error.hpp"
#include <gleditor/cpp26.hpp>

#include "common/xanadu/multi_store.hpp"
#include "common/xanadu/vortex/vortex_core.hpp"
#include "common/xanadu/vql/ast.hpp"
#include "common/xanadu/vql/contracts.hpp"
#include "common/xanadu/vql/dynamic_view_registry.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"

namespace zigzag::vortex {
class VortexVM;
}

namespace xanadu::vql {

using zigzag::vortex::ShapeLimits;

/// The token and balanced-delimiter budget for VQL source, run before the
/// engine parses it. It lives with the lexer so a runtime (the mesh
/// evaluator) can bound source without including the tokenizer itself.
[[nodiscard]] std::expected<void, SourceBudgetStop>
checkSourceSyntax(std::string_view source, std::size_t maxTokens,
                  std::size_t maxNesting);

using xanadu::MultiStoreCoordinator;

class VQLEngine {
public:
  using WatchId = std::uint64_t;
  enum class WatchChange : std::uint8_t { Added, Removed, Modified };
  struct WatchEvent {
    zigzag::CellRef cell;
    WatchChange change{WatchChange::Added};
    std::optional<zigzag::vortex::CellValue> beforeValue;
    std::optional<zigzag::vortex::CellValue> afterValue;
    bool topologyChanged{false};
  };
  explicit VQLEngine(MultiStoreCoordinator &coordinator);
  explicit VQLEngine(zigzag::vortex::VortexCore &core);
  explicit VQLEngine(zigzag::ArenaManifold &arena);

  /// Primary API: runs a parsed query and returns its cells, or a typed
  /// error. Query failures, parse errors included, are never thrown.
  [[nodiscard]] std::expected<std::vector<zigzag::CellRef>, QueryError>
  tryExecute(const QueryExpression &query);

  /// Primary API for source text (lexing, parsing, and evaluating).
  [[nodiscard]] std::expected<std::vector<zigzag::CellRef>, QueryError>
  tryExecute(std::string_view queryString);

  /// Throwing wrapper over tryExecute: TypeContractError, ParseError,
  /// std::invalid_argument (Malformed) or QueryRefusal (everything else).
  std::vector<zigzag::CellRef> execute(const QueryExpression &query);

  /// Throwing wrapper over tryExecute for source text.
  std::vector<zigzag::CellRef> execute(std::string_view queryString);

  /// Evaluates a path expression starting from an optional set of context
  /// cells.
  std::vector<zigzag::CellRef>
  evaluatePath(const PathExpression &path,
               const std::vector<zigzag::CellRef> &contextCells = {});

  /// Evaluates a single path step over an input set of cells.
  std::vector<zigzag::CellRef>
  evaluateStep(const PathStep &step,
               const std::vector<zigzag::CellRef> &currentCells);

  /// Variable environment management.
  void setVariable(std::string_view name, zigzag::CellRef value);
  void setVariable(std::string_view name, std::vector<zigzag::CellRef> values);
  [[nodiscard]] std::vector<zigzag::CellRef>
  getVariable(std::string_view name) const;
  void clearVariables() noexcept;
  [[nodiscard]] const ContractBindings &variables() const noexcept {
    return env_;
  }
  using FunctorSteps = std::shared_ptr<const std::vector<PathStep>>;
  [[nodiscard]] std::unordered_map<std::string, std::vector<PathStep>>
  compilerFunctors() const;
  /// A dimension mounted for this session: a walk along it that finds nothing
  /// continues from `roots` when the step's direction matches.
  struct SessionMount {
    zigzag::DimVector direction{zigzag::DimVector::POS};
    std::vector<zigzag::CellRef> roots;
  };
  /// The mount table, keyed by `mountKey`.
  [[nodiscard]] const std::unordered_map<std::string, SessionMount> &
  compilerMounts() const noexcept {
    return sessionMounts_;
  }
  /// Records a mount under `mountKey(dimName)`. Private to this
  /// session: it adds no cell to the arena.
  void publishMount(const std::string &dimName, SessionMount mount);
  /// Removes the mount of @p dimName.
  void publishUnmount(const std::string &dimName);
  void publishCompilerBindings(
      ContractBindings bindings,
      std::unordered_map<std::string, std::vector<PathStep>> functors);

  /// The handles the compiler may resolve, handle cell to an expanded shape
  /// or a lens pair. See publishShapes for the lifetime.
  using ShapeTable = CompiledHandleTable;
  [[nodiscard]] const ShapeTable &compilerShapes() const noexcept {
    return compiledShapes_;
  }
  /// What a collection did (RECLAIM R-C, design §7.4), in cells of the arena.
  struct ReclaimReport {
    std::size_t cellsBefore{0};
    std::size_t cellsAfter{0};
  };
  /// Why a collection changed nothing.
  struct ReclaimDeclined {
    enum class Reason : std::uint8_t {
      MarksOutstanding,    ///< a program, script statement or mark is live
      Unmovable,           ///< a reachable runtime object names cells by number
      LinkedFromOlderCell, ///< an older cell links into the cells that move
      WatchesActive,       ///< a subscription holds cells by number
    };
    Reason reason{Reason::MarksOutstanding};
    std::optional<zigzag::CellRef> cell;
  };
  [[nodiscard]] static std::string_view
  toString(ReclaimDeclined::Reason reason);
  /// Notes the arena before a query runs. A cell someone else minted since this
  /// session last settled (a host, another session) may be held by number, so
  /// it and everything below it is out of every later collection's reach,
  /// unless the host registered what it minted (registerRoot). So is every cell
  /// in @p contextCells: a host that passes a cell in expects its number to
  /// name that cell for as long as it passes it, so the pin floor rises past
  /// the highest one and no collection moves it, a result of an earlier query
  /// included.
  ///
  /// **Rule for hosts.** Collection is on by default (the trigger is
  /// ShapeLimits::reclaimTriggerCells, 16384 cells). A cell number a host
  /// keeps between queries, other than one it passes as context, is only
  /// valid until the next collection unless the host bound it to a variable
  /// (a root, rekeyed for it), registered it (registerRoot), or raised the
  /// trigger.
  void beginQuery(std::span<const zigzag::CellRef> contextCells = {});
  /// Settles a query that ran cleanly: collects if the arena has grown by the
  /// trigger (ShapeLimits::reclaimTriggerCells) since the last collection, and
  /// rewrites @p results to the survivors' new numbers.
  void endQuery(std::vector<zigzag::CellRef> &results);
  /// Called on every way out of a query that began with beginQuery, however it
  /// ended (failure, rollback, a declaration only, a script statement): the
  /// releases the query made are this session's, not a host's. Adopts the
  /// arena's epoch only if the query left its size alone; one that left
  /// cells behind (a kept program, a failure mid-way) stays unsettled, so the
  /// next beginQuery pins what is below.
  void leaveQuery() noexcept;

  /// Names a registration made by registerRoot.
  struct HostRootId {
    std::uint64_t value{0};
    friend bool operator==(HostRootId, HostRootId) = default;
  };
  /// Why a registration call was refused.
  struct HostRootRefused {
    enum class Reason : std::uint8_t {
      NotACell, ///< the number names no cell of the arena
      Unknown,  ///< no live registration has this id (never made, or removed)
      Died,     ///< the cell was released or its number reused
    };
    Reason reason{Reason::NotACell};
  };
  [[nodiscard]] static std::string_view
  toString(HostRootRefused::Reason reason);
  /// Registers a cell the host keeps between queries as a root: every
  /// collection keeps it and what it reaches. Unlike a pinned cell it is not
  /// held at its number: a collection renumbers it, densely and in order, and
  /// rootCell(id) reads the number it has now. (Keeping the number would hold
  /// the arena's size at the highest registered cell for good, and a host that
  /// mints a cell per query would then never see a cell collected.) It also
  /// declares that the host has finished minting what it keeps: the cells
  /// minted since the last query are the host's, they are not the pin
  /// beginQuery would otherwise take, and any of them the host did not
  /// register or link from a registered cell are garbage. Register after
  /// minting, and register every cell kept by number.
  ///
  /// A registration whose cell is released, or whose number a later cell
  /// reuses, is dead: rootCell answers Died by name, and it roots nothing,
  /// until unregisterRoot drops it.
  [[nodiscard]] std::expected<HostRootId, HostRootRefused>
  registerRoot(zigzag::CellRef cell);
  /// Drops a registration, dead or live; the cell becomes garbage unless
  /// something else reaches it. Refused with Unknown for an id not registered.
  [[nodiscard]] std::expected<VQLEngine *, HostRootRefused>
  unregisterRoot(HostRootId id);
  /// The number a registration has now, or Unknown / Died.
  [[nodiscard]] std::expected<zigzag::CellRef, HostRootRefused>
  rootCell(HostRootId id) const;
  /// Collects now, at a query boundary: copies what the session reaches
  /// (variables, @p results, held handles, mounts, the handles they name) into
  /// fresh arena storage and swaps it in, then re-keys the handle table and
  /// the witnesses and rewrites @p results. Declined, changing nothing, with a
  /// mark outstanding, with a watch subscribed, or when a reachable cell must
  /// keep its number; the last two keep every cell from here on.
  [[nodiscard]] std::expected<ReclaimReport, ReclaimDeclined>
  reclaim(std::vector<zigzag::CellRef> &results);
  /// The VM a running query uses, or null. A collection that moves held
  /// closures assembles them again through a VM and prunes the stale entries
  /// of the dead cells from it; a second VM over the same core would replace
  /// the running one's write guard, so the query's own is lent here for its
  /// duration. With none attached, a collection makes a short-lived VM of its
  /// own, which is right only when no other VM is running over the core.
  void attachVm(zigzag::vortex::VortexVM *vm) noexcept { vm_ = vm; }
  /// Cells at and above this number may be renumbered by a collection.
  [[nodiscard]] std::uint32_t reclaimFloor() const noexcept {
    return reclaimFloor_;
  }

  /// Number of shape handles the session can still resolve.
  [[nodiscard]] std::size_t shapeCount() const noexcept {
    return compiledShapes_.size();
  }
  /// Adopts @p shapes after a query succeeded and its variables were
  /// published, keeping only the handles a variable or one of @p results
  /// still names. That is what bounds the table by the shapes held rather
  /// than by the queries run. Called with nothing on failure, so a failed
  /// query registers no shape.
  void publishShapes(ShapeTable shapes,
                     std::span<const zigzag::CellRef> results);
  /// Why a table entry is dropped when its key no longer names the cell it was
  /// published for.
  static constexpr std::string_view staleHandleReason =
      "the handle's cell was released and its number now names a different "
      "cell";
  /// Why an entry is refused when its key is not a cell of the arena.
  static constexpr std::string_view notACellReason =
      "the handle's key is not a cell of the arena";
  /// Drops every entry whose cell was minted in a different release epoch than
  /// the one recorded when it was published, so a released handle's number,
  /// reused by a new cell, cannot hand that cell the old entry. A live handle
  /// keeps its entry across any number of releases of cells above it. Returns
  /// the keys dropped. Run at the start of every query, and by publishShapes
  /// on what it is handed.
  std::vector<zigzag::CellRef> pruneStaleShapes();
  [[nodiscard]] const std::unordered_map<std::string, DefDeclaration> &
  userDefs() const noexcept {
    return userDefs_;
  }
  void publishUserDefs(const std::vector<DefDeclaration> &defs);

  /// Executes a single statement in the query.
  std::vector<zigzag::CellRef> executeStatement(const Statement &stmt);

  /// Executes a perspective block through the compile-and-run path.
  std::vector<zigzag::CellRef>
  executePerspectiveBlock(const PerspectiveBlock &block);

  /// Executes a one-shot local watch snapshot, optionally diffed from `since`.
  std::vector<zigzag::CellRef> executeWatch(const WatchStatement &watchStmt);

  /// Register a local snapshot query for explicit polling. The first poll
  /// reports its current matches; later polls report membership, value and
  /// topology changes. The callback overload advances the baseline after
  /// callbacks so their writes do not trigger the same subscription again.
  WatchId subscribeWatch(PathExpression path);
  [[nodiscard]] std::vector<WatchEvent> pollWatch(WatchId id);
  [[nodiscard]] std::vector<WatchEvent>
  pollWatch(WatchId id,
            gleditor::cpp26::function_ref<void(const WatchEvent &)> onEvent);
  bool cancelWatch(WatchId id) noexcept;

  /// Records a session mount declaration.
  void executeMount(const MountDeclaration &mount);
  /// Removes a session mount alias without changing any store.
  void executeUnmount(const UnmountDeclaration &unmount);

  /// The ceilings a shape is expanded, validated and written to cells under.
  /// A host that has read system://settings hands them over here; without it
  /// the defaults in shape_limits.hpp apply.
  VQLEngine *setShapeLimits(const ShapeLimits &limits) noexcept {
    shapeLimits_ = limits;
    return this;
  }
  [[nodiscard]] const ShapeLimits &shapeLimits() const noexcept {
    return shapeLimits_;
  }

  /// Resolves dimension name to DimRef, minting dynamically if new.
  zigzag::DimRef resolveDimension(std::string_view name);

  [[nodiscard]] MultiStoreCoordinator &coordinator() noexcept {
    return coordinator_;
  }
  [[nodiscard]] const MultiStoreCoordinator &coordinator() const noexcept {
    return coordinator_;
  }
  [[nodiscard]] zigzag::vortex::VortexCore &core() noexcept { return *core_; }
  [[nodiscard]] const zigzag::vortex::VortexCore &core() const noexcept {
    return *core_;
  }
  [[nodiscard]] zigzag::ArenaManifold &arena() noexcept {
    return core_->arena();
  }
  [[nodiscard]] const zigzag::ArenaManifold &arena() const noexcept {
    return core_->arena();
  }
  [[nodiscard]] DynamicViewRegistry &dynamicViews() noexcept {
    return dynamicViews_;
  }
  [[nodiscard]] const DynamicViewRegistry &dynamicViews() const noexcept {
    return dynamicViews_;
  }

private:
  // Compile-time shape and lens table (decision D4 of the VM restoration):
  // shapes and lens callbacks are syntax, not data, so the handle cell stands
  // for a ShapeLiteral or a LensPair the compiler resolves while lowering and
  // the VM never sees.
  // It is an exception to the "cells and dimensions, not side tables" rule,
  // taken because those paths consume syntax trees; moving the data half into
  // cells is a later card. It follows env_: clearVariables() empties it.
  ShapeTable compiledShapes_;
  ShapeLimits shapeLimits_{};
  /// The epoch each key of compiledShapes_ was minted in when published: the
  /// witness that the number still names that cell.
  std::unordered_map<zigzag::CellRef, zigzag::ArenaManifold::ReleaseEpoch>
      shapeEpochs_;
  /// The epoch of each marked handle a variable holds, keyed by the variable
  /// and the cell, from when it was bound; pruneStaleShapes compares them.
  std::map<std::pair<std::string, zigzag::CellRef>,
           zigzag::ArenaManifold::ReleaseEpoch>
      heldEpochs_;
  void witnessHeldHandles();
  /// R-C: cells below this have been pinned (a retained program, a host's own
  /// cell, a refused collection) and are never renumbered.
  std::uint32_t reclaimFloor_{0};
  zigzag::vortex::VortexVM *vm_{nullptr};
  /// The arena's size when this session last settled a query cleanly; any
  /// other size at the next query means someone else minted cells.
  std::optional<std::size_t> settledCells_;
  /// The arena's release epoch at the same moment. Size alone misses a host
  /// that releases k cells and mints k others between queries: the numbers
  /// below the size name different cells, and a collection would renumber
  /// them. This session's own releases are folded in where they happen (the
  /// query's exit, endQuery, reclaim); a release path missed there reads as
  /// foreign, which pins (a leak), never renumbers a foreign cell.
  std::optional<zigzag::ArenaManifold::ReleaseEpoch> settledEpoch_;
  /// Cells above the pin floor that the last collection kept.
  std::size_t reclaimKept_{0};
  void pinEverything();
  struct HostRoot {
    zigzag::CellRef cell{};
    zigzag::ArenaManifold::ReleaseEpoch epoch{};
    bool died{false};
  };
  [[nodiscard]] bool hostRootHolds(const HostRoot &root) const;
  std::map<std::uint64_t, HostRoot> hostRoots_;
  std::uint64_t nextHostRoot_{1};

  [[nodiscard]] zigzag::DimRef arenaDimensionFor(zigzag::CellRef cell,
                                                 zigzag::DimRef foreignDim);

  /// Binds a parameter name to an argument, as a functor when it is one.
  void bindName(const std::string &name, std::vector<zigzag::CellRef> cells);

  std::unique_ptr<zigzag::vortex::VortexCore> ownedCore_{nullptr};
  std::unique_ptr<MultiStoreCoordinator> ownedCoordinator_{nullptr};
  MultiStoreCoordinator &coordinator_;
  zigzag::vortex::VortexCore *core_{nullptr};

  std::unordered_map<std::string, std::vector<zigzag::CellRef>> env_;
  /// Names bound to functors rather than cells; a name is in one or the other.
  std::unordered_map<std::string, FunctorSteps> functors_;
  // Runtime-only aliases; mount dispatch must never mint persistent structure.
  std::unordered_map<std::string, SessionMount> sessionMounts_;
  using WatchSourceKey = std::pair<const xanadu::Store *, zigzag::CellRef>;
  struct WatchTopologyLink {
    WatchSourceKey dim;
    /// Absent when nothing is linked on that side.
    std::optional<WatchSourceKey> pos;
    std::optional<WatchSourceKey> neg;
    bool operator==(const WatchTopologyLink &) const = default;
  };
  struct WatchSubscription {
    PathExpression path;
    bool polling{false};
    struct Snapshot {
      std::optional<zigzag::vortex::CellValue> value;
      std::vector<WatchTopologyLink> topology;
    };
    std::unordered_map<zigzag::CellRef, Snapshot> previous;
    std::vector<zigzag::CellRef> order;
  };
  [[nodiscard]] WatchSourceKey watchSourceKey(zigzag::CellRef cell) const;
  [[nodiscard]] std::vector<WatchTopologyLink>
  watchTopology(zigzag::CellRef cell);
  WatchId nextWatchId_{1};
  std::unordered_map<WatchId, WatchSubscription> watches_;
  std::unordered_map<std::string, DefDeclaration> userDefs_;
  DynamicViewRegistry dynamicViews_;
};

} // namespace xanadu::vql

#endif // COMMON_XANADU_VQL_VQL_ENGINE_HPP
