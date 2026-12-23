/**
 * @file vortex_stdlib.hpp
 * @brief Vortex Standard Library Architecture & Living Manifold Module System.
 *
 * Implements Section 7 of the Vortex Hyperstructural Runtime specification.
 * The standard library lives as zzstructures in the manifold off `d.stdlib`
 * with spatial symbol resolution ("std:<module>/<symbol>") and provides the
 * 7 fundamental modules:
 * 1. std:memoize    (topological caching, LRU, atomic flush, retirement)
 * 2. std:contract   (reusable precondition and postcondition assertion
 * templates)
 * 3. std:pipeline   (parameter pre/postprocessing pipelines along +d.spin)
 * 4. std:functional (map, filter, fold, zip combinators)
 * 5. std:collections (sequences/lists, associative maps, 2D matrix grids)
 * 6. std:math       (abs, min, max, clamp, gcd, lcm, pow, sqrt)
 * 7. std:string     (split, join, starts_with, ends_with, to_upper, to_lower,
 * trim)
 * 8. std:logic      (unification, terms, variables, choice points, resolution)
 * 9. std:goal       (vicon's goal-directed evaluation: generators, outcomes,
 * alternation, limitation, and the d.scan string-scanning environment)
 */
#ifndef COMMON_XANADU_VORTEX_STDLIB_HPP
#define COMMON_XANADU_VORTEX_STDLIB_HPP

#include <array>
#include <cstdint>
#include <expected>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "common/xanadu/vortex/logic_limits.hpp"
#include "common/xanadu/vortex/module_promotion.hpp"
#include "common/xanadu/vortex/runtime_limits.hpp"
#include "common/xanadu/vortex/stdlib_limits.hpp"
#include "common/xanadu/vortex/vortex_core.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"
#include "common/xanadu/zigzag/presentation_surface.hpp"
#include "common/xanadu/zigzag/vlog.hpp"
#include "common/xanadu/zigzag/zzstructure.hpp"
#include <gleditor/cpp26.hpp>

namespace xanadu {
class Store;
}

namespace zigzag::vortex {

/// std:goal's string-scanning cursor rank off home: a cursor's content is
/// &pos and its +d.grab &subject. The stdlib mints it, not core genesis,
/// because no VM opcode reads it.
inline constexpr std::string_view scanDimensionName = "d.scan";

class VortexWorkerPool;
class EpistemicOpEmitter;
struct EpistemicSubgraph;
namespace logic {
struct CompileContext;
}
namespace abi {
class ModuleInstaller;
}

/// One module of an installer generation: its path and the ModuleId its
/// cells hash to (vortex-module-abi.md §7.10), as 64 lowercase hex. The
/// installer writes the id as a constant; a test recomputes it on a context
/// that has run nothing and prints the value to put here when the module's
/// code changes.
struct InstallerModuleRow {
  std::string_view path;
  std::string_view id;
};

/// The version label every installer module carries: presentation only,
/// never identity (§6.1).
inline constexpr std::string_view kInstallerVersion = "installer/1";

/// Why VortexStdLib::runHostRoutine gave no results.
enum class HostRoutineRefusal : std::uint8_t {
  NotAHostRoutine, ///< the cell is no native routine's entry
  NoResult,        ///< the routine ran and produced nothing
};

struct LogicSolution {
  std::vector<std::pair<CellRef, CellRef>> bindings;
  std::unordered_map<CellRef, CellRef> varMap;
  std::unordered_map<std::string, std::string> formatted;
};

/// A grid's head plus its shape. An empty dimension has no head, but retains
/// both requested dimensions so empty grids remain distinguishable values.
struct GridResult {
  std::optional<CellRef> head;
  std::size_t rows{};
  std::size_t cols{};
};

/// Result of running a `std:epistemic` routine via its ScopedEvaluate
/// harness (`I4-D2` §6.2 / `ARCH-1`).
struct EpistemicCallResult {
  bool ok{false};
  std::string status;
  std::vector<CellValue> values;
  std::optional<ScopedRefusal> scopedRefusal;
};

/// Why a library could not be imported. Typed rather than a bare false so the
/// caller can say which reference was the trouble; holder and target are cell
/// or operation numbers of the exporting store, for the message only.
struct LibraryImportRefusal {
  enum class Reason : std::uint8_t {
    NoModule,          ///< The store holds no module cell.
    UnmappedReference, ///< A reference names something the import does not
                       ///< carry.
    Malformed, ///< The store has no d.dims rank, or a link runs along a cell
               ///< that is not on it.
  };
  Reason reason{Reason::NoModule};
  std::string message;
  std::optional<CellRef> holder;
  std::optional<CellRef> target;
};

/// The routines runHostRoutine runs natively instead of through their
/// bindings. The routine's identity is its cell, registered when the cell is
/// minted (the shape of VortexVM::opcodeMap_); the name below is the label
/// written on the cell for display and for people who read the arena, never
/// read back.
enum class RoutineKind : std::uint8_t {
  ArrayIota,
  ArrayTally,
  ArrayTake,
  ArrayDrop,
  ArrayReverse,
  ZzStep,
  ZzInsert,
  ZzUnlink,
  ZzLink,
  ZzDelete,
  ZzCloneChain,
  ZzDuplicate,
  NavHopHead,
  NavHopTail,
  NavJumpHome,
  GcSweep,
  GoalBang,
  GoalEvery,
  GoalIf,
  GoalWhile,
  GoalUntil,
  GoalTab,
  GoalMove,
  GoalMatch,
  GoalFind,
  GoalUpto,
  GoalAny,
  GoalMany,
  GoalBal,
  /// A host's routines (std:ui, std:bridge, installed by VortexHost): the
  /// host owns the effect, so running the routine only acknowledges. Each
  /// carries its own label.
  Acknowledge,
};

/// The one table of routine kinds and their labels. Acknowledge has none: its
/// label is the caller's.
struct RoutineRow {
  RoutineKind kind;
  std::string_view label;
};
inline constexpr std::array<RoutineRow, 29> kRoutineTable{{
    {RoutineKind::ArrayIota, "#ARRAY_IOTA"},
    {RoutineKind::ArrayTally, "#ARRAY_TALLY"},
    {RoutineKind::ArrayTake, "#ARRAY_TAKE"},
    {RoutineKind::ArrayDrop, "#ARRAY_DROP"},
    {RoutineKind::ArrayReverse, "#ARRAY_REVERSE"},
    {RoutineKind::ZzStep, "#ZZ_STEP"},
    {RoutineKind::ZzInsert, "#ZZ_INSERT"},
    {RoutineKind::ZzUnlink, "#ZZ_UNLINK"},
    {RoutineKind::ZzLink, "#ZZ_LINK"},
    {RoutineKind::ZzDelete, "#ZZ_DELETE"},
    {RoutineKind::ZzCloneChain, "#ZZ_CLONE_CHAIN"},
    {RoutineKind::ZzDuplicate, "#ZZ_DUPLICATE"},
    {RoutineKind::NavHopHead, "#NAV_HOP_HEAD"},
    {RoutineKind::NavHopTail, "#NAV_HOP_TAIL"},
    {RoutineKind::NavJumpHome, "#NAV_JUMP_HOME"},
    {RoutineKind::GcSweep, "#GC_SWEEP"},
    {RoutineKind::GoalBang, "#GOAL_BANG"},
    {RoutineKind::GoalEvery, "#GOAL_EVERY"},
    {RoutineKind::GoalIf, "#GOAL_IF"},
    {RoutineKind::GoalWhile, "#GOAL_WHILE"},
    {RoutineKind::GoalUntil, "#GOAL_UNTIL"},
    {RoutineKind::GoalTab, "#GOAL_TAB"},
    {RoutineKind::GoalMove, "#GOAL_MOVE"},
    {RoutineKind::GoalMatch, "#GOAL_MATCH"},
    {RoutineKind::GoalFind, "#GOAL_FIND"},
    {RoutineKind::GoalUpto, "#GOAL_UPTO"},
    {RoutineKind::GoalAny, "#GOAL_ANY"},
    {RoutineKind::GoalMany, "#GOAL_MANY"},
    {RoutineKind::GoalBal, "#GOAL_BAL"},
}};

/// The label a routine kind's cell is minted with; empty for Acknowledge.
[[nodiscard]] constexpr std::string_view
routineLabel(const RoutineKind kind) noexcept {
  for (const auto &row : kRoutineTable)
    if (row.kind == kind) return row.label;
  return {};
}

class VortexStdLib {
public:
  VortexStdLib(VortexCore &core, VortexVM &vm);

  // -- System Bootstrap -------------------------------------------------------
  /// Installs the core modules (installerCatalog()) on the core's d.stdlib
  /// rank through the installer. The constructor calls it; a second call
  /// finds every module by path and id and builds nothing (PR-11).
  void bootstrap();

  /// The core modules the constructor installs, in rank order.
  [[nodiscard]] static std::span<const InstallerModuleRow> installerCatalog();

  /// Materializes the `std:epistemic/*` routines on demand. Never called from
  /// `bootstrap()`, so they stay out of the installer catalog and unrelated
  /// actors keep their 32 KiB upgrade scratch budget (`I4-D2` §6.3).
  /// Idempotent.
  void bootstrapEpistemic();

  /// Runs a `std:epistemic/*` routine, named by its full path, through its
  /// `ScopedEvaluate` harness under `stepScopedStructure` with an explicit
  /// cycle budget (`I4-D2` §6.2).
  [[nodiscard]] EpistemicCallResult
  callEpistemicEx(std::string_view path, const std::vector<CellValue> &args,
                  std::size_t maxCycles             = 100'000,
                  std::optional<CellRef> pinnedRoot = std::nullopt);

  /// Whether bootstrapEpistemic() has made the routine at @p path
  /// ("std:epistemic/sum").
  [[nodiscard]] bool hasEpistemic(std::string_view path) const {
    return epistemicRoutines_.contains(std::string(path));
  }

  /// Convenience wrapper returning decoded output values on `status == "ok"`,
  /// or an empty vector on refusal.
  std::vector<CellValue>
  callEpistemic(std::string_view path, const std::vector<CellValue> &args,
                std::size_t maxCycles             = 100'000,
                std::optional<CellRef> pinnedRoot = std::nullopt);

  [[nodiscard]] VortexCore &core() const noexcept { return core_; }
  [[nodiscard]] VortexVM &vm() const noexcept { return vm_; }

  // -- The installer seam (module ABI §7.10) ----------------------------------
  /// Mints an Acknowledge routine's cell under @p label and registers it: a
  /// host routine whose effect the host owns, so running it only
  /// acknowledges. For a host's installer (std:ui, std:bridge, ...).
  CellRef mintAcknowledgement(std::string_view label);
  /// Registers @p entry as a wing routine whose actuals are written to
  /// @p inputs and whose results are read from @p outputs.
  VortexStdLib *registerWingRoutine(CellRef entry, std::vector<CellRef> inputs,
                                    std::vector<CellRef> outputs) {
    routineBindings_[entry] = {.inputParams  = std::move(inputs),
                               .outputParams = std::move(outputs)};
    return this;
  }
  /// Registers the routine this library minted at @p own on @p mirror, a
  /// cell of the same shape (an installer generation a base already
  /// carries): its native kind, and its wing parameters mapped through a
  /// lockstep walk of the two routines. False when the shapes differ.
  bool mirrorRoutine(CellRef own, CellRef mirror);
  /// Records @p module as one the installer wrote on this core.
  VortexStdLib *noteInstallerModule(const CellRef module) {
    installerModules_.insert(module);
    return this;
  }
  [[nodiscard]] bool isInstallerModule(const CellRef module) const {
    return installerModules_.contains(module);
  }
  /// Records that an installer routine ran in place, writing its wing cells,
  /// so the installer generation's ids can no longer be recomputed here.
  VortexStdLib *noteRanInPlace() noexcept {
    ranInPlace_ = true;
    return this;
  }
  [[nodiscard]] bool ranRoutineInPlace() const noexcept { return ranInPlace_; }

  /// Lists all registered module paths (e.g., "std:math", "std:string", ...).
  [[nodiscard]] std::vector<std::string> modules() const;

  /// Lists all exported symbol names within a module.
  [[nodiscard]] std::vector<std::string>
  symbolsInModule(std::string_view modulePath) const;

  // -- Host routines ----------------------------------------------------------
  /// Runs the native routine @p entry, the entry of a HostRoutine export
  /// (§6.6), over @p args: its results, NotAHostRoutine for a cell that is
  /// no native routine, NoResult when it produced nothing (a failed goal, an
  /// absent operand). Context::invoke is the caller: a host or a test calls
  /// a routine through a module Context, which owns budgets and faults.
  /// Throws ReentrancyRefused (FaultKind::Reentrancy through faultOf) while
  /// the VM is executing a step.
  [[nodiscard]] std::expected<std::vector<CellValue>, HostRoutineRefusal>
  runHostRoutine(CellRef entry, std::span<const CellValue> args);

  /// Services a `#`-labelled host operation the vagent compiler emits inline
  /// (maps, ranks, ranges, hypertime, zigzag cell access, env, io), a native
  /// routine, or a wing routine, over @p args: its results, empty when it
  /// produced none. The VM's host-op handler is the caller (host_ops.cpp).
  std::vector<CellValue> serviceHostOp(CellRef fnOp,
                                       const std::vector<CellValue> &args);

  // -- Module 1: std:memoize --------------------------------------------------
  /// Opt @p op into memoization under @p cacheKey and answer its memo pin.
  /// An opcode whose row is not memoizable is refused by name before any pin
  /// is minted or arena state changes.
  [[nodiscard]] std::expected<CellRef, std::string>
  memoize(CellRef op, std::string_view cacheKey, std::size_t capacity = 100);
  bool flushMemo(std::string_view cacheKey);
  bool retireMemo(std::string_view cacheKey);
  [[nodiscard]] std::size_t memoEntryCount(std::string_view cacheKey) const;

  // -- Module 2: std:contract -------------------------------------------------
  CellRef createRequirePositive(CellRef inParam);
  CellRef createRequireNonNegative(CellRef inParam);
  CellRef createRequireRange(CellRef inParam, double lo, double hi);
  CellRef createRequireNonEmpty(CellRef inParam);
  CellRef createEnsureGrowth(CellRef outParam, CellRef inParam);

  // -- Module 3: std:pipeline -------------------------------------------------
  CellRef createTrimPipeline();
  CellRef createToLowerPipeline();
  CellRef createToUpperPipeline();
  CellRef createClampPipeline(double lo, double hi);
  CellRef createParseNumPipeline();
  CellRef createFormatCurrencyPipeline();

  // -- Module 4: std:functional -----------------------------------------------
  std::optional<CellRef>
  map(CellRef head, DimRef inDim, DimRef outDim,
      gleditor::cpp26::function_ref<CellValue(const CellValue &)> fn);

  std::optional<CellRef>
  filter(CellRef head, DimRef inDim, DimRef outDim,
         gleditor::cpp26::function_ref<bool(const CellValue &)> pred);

  CellValue fold(CellRef head, DimRef inDim, CellValue initial,
                 gleditor::cpp26::function_ref<CellValue(const CellValue &,
                                                         const CellValue &)>
                     fn);

  std::optional<CellRef> zip(CellRef headA, CellRef headB, DimRef dimA,
                             DimRef dimB, DimRef outDim);

  // -- Stage 2: data-parallel execution hook ----------------------------------
  /// Attach a worker pool so map/filter/fold fan their per-element function
  /// across workers when the input length reaches @p threshold. Both the pool
  /// and threshold come from the host, which reads vortex.worker_threads and
  /// vortex.parallel_threshold from system://settings (no magic numbers,
  /// vortex-multithreading-study.md §3.2/§6.2). Null pool or a length below
  /// the threshold runs serially, so the default is byte-identical to before.
  /// Setter chains, as the engine's setters do.
  VortexStdLib *setWorkerPool(VortexWorkerPool *pool,
                              std::size_t threshold) noexcept {
    workerPool_        = pool;
    parallelThreshold_ = threshold;
    return this;
  }

  // -- Module 5: std:collections ----------------------------------------------
  /// The head of a non-empty list; empty input names `emptyListCell()`.
  std::optional<CellRef> createList(const std::vector<CellValue> &items,
                                    std::optional<DimRef> dim = std::nullopt);
  /// The element sequence of either rank shape — the compiler's
  /// container head (-grab→ e0 -step→ e1…) and the stdlib's own
  /// element-headed chain — normalized to rendered values.
  [[nodiscard]] std::vector<CellValue>
  rankElements(CellRef head, std::optional<DimRef> dim = std::nullopt) const;
  [[nodiscard]] std::vector<CellValue>
  listToVector(CellRef head, std::optional<DimRef> dim = std::nullopt) const;
  void pushBack(CellRef head, const CellValue &val,
                std::optional<DimRef> dim = std::nullopt);
  CellRef pushFront(CellRef head, const CellValue &val,
                    std::optional<DimRef> dim = std::nullopt);
  std::optional<CellValue> popBack(CellRef head,
                                   std::optional<DimRef> dim = std::nullopt);
  std::optional<CellRef> popFront(std::optional<CellRef> head,
                                  std::optional<DimRef> dim = std::nullopt);
  [[nodiscard]] std::size_t
  listLength(CellRef head, std::optional<DimRef> dim = std::nullopt) const;

  /// The first cell and dimensions; a zero-sized grid has no head but retains
  /// its shape in the result.
  GridResult
  createGrid(std::size_t rows, std::size_t cols, DimRef dRow, DimRef dCol,
             const CellValue &initVal = static_cast<std::int64_t>(0));
  [[nodiscard]] std::optional<CellValue> getGrid(CellRef gridRoot,
                                                 std::size_t r, std::size_t c,
                                                 DimRef dRow,
                                                 DimRef dCol) const;
  void setGrid(CellRef gridRoot, std::size_t r, std::size_t c, DimRef dRow,
               DimRef dCol, const CellValue &val);

  // -- Module 6: std:math -----------------------------------------------------
  static CellValue mathAbs(const CellValue &x);
  static CellValue mathMin(const CellValue &a, const CellValue &b);
  static CellValue mathMax(const CellValue &a, const CellValue &b);
  static CellValue mathClamp(const CellValue &x, const CellValue &lo,
                             const CellValue &hi);
  static std::int64_t mathGcd(std::int64_t a, std::int64_t b);
  static std::int64_t mathLcm(std::int64_t a, std::int64_t b);
  static double mathPow(double base, double exp);
  static double mathSqrt(double x);

  // -- Module 7: std:string ---------------------------------------------------
  static std::string strToUpper(std::string_view s);
  static std::string strToLower(std::string_view s);
  static bool strStartsWith(std::string_view s, std::string_view prefix);
  static bool strEndsWith(std::string_view s, std::string_view suffix);
  static std::vector<std::string> strSplit(std::string_view s,
                                           std::string_view delim);
  static std::string strJoin(const std::vector<std::string> &parts,
                             std::string_view delim);
  static std::string strTrim(std::string_view s);

  // -- Module 8: std:logic ----------------------------------------------------
  CellRef makeVar(std::string_view name = {});
  CellRef makeTerm(std::string_view functor,
                   std::initializer_list<CellRef> args);
  CellRef makeTerm(std::string_view functor, std::span<const CellRef> args);
  CellRef makeCons(CellRef head, CellRef tail);
  CellRef makeList(std::initializer_list<CellRef> elements);
  CellRef makeList(std::span<const CellRef> elements);
  [[nodiscard]] bool isVar(CellRef cell) const;
  [[nodiscard]] std::optional<CellRef> deref(CellRef cell) const;
  zigzag::UnifyResult unify(CellRef a, CellRef b);
  [[nodiscard]] std::vector<CellRef> argumentsOf(CellRef term) const;
  /// Absence means an invalid reference; an empty atom is an engaged string.
  [[nodiscard]] std::optional<std::string> functorOf(CellRef term) const;
  /// Absence means an invalid term or child reference; empty text stays valid.
  [[nodiscard]] std::optional<std::string> renderTerm(CellRef term) const;

  CellRef createPredicate(std::string_view name);
  CellRef addClause(CellRef predCell, CellRef headTerm,
                    std::span<const CellRef> bodyGoals = {});

  void setBoundStore(xanadu::Store *store) noexcept { boundStore_ = store; }
  [[nodiscard]] xanadu::Store *boundStore() noexcept { return boundStore_; }
  [[nodiscard]] const xanadu::Store *boundStore() const noexcept {
    return boundStore_;
  }

  [[nodiscard]] CellRef predicateEqual() const noexcept { return predEqual_; }
  [[nodiscard]] CellRef predicateUnify() const noexcept { return predUnify_; }
  [[nodiscard]] CellRef predicateMember() const noexcept { return predMember_; }
  [[nodiscard]] CellRef predicateAppend() const noexcept { return predAppend_; }
  [[nodiscard]] CellRef predicateLength() const noexcept { return predLength_; }
  [[nodiscard]] CellRef predicateSetting() const noexcept {
    return predSetting_;
  }
  [[nodiscard]] CellRef predicateSettingShape() const noexcept {
    return predSettingShape_;
  }
  [[nodiscard]] CellRef predicateSettingDefault() const noexcept {
    return predSettingDefault_;
  }
  [[nodiscard]] CellRef predicateCellValue() const noexcept {
    return predCellValue_;
  }
  [[nodiscard]] CellRef predicateCellLink() const noexcept {
    return predCellLink_;
  }
  [[nodiscard]] CellRef predicateTransclude() const noexcept {
    return predTransclude_;
  }
  [[nodiscard]] CellRef predicateXanalink() const noexcept {
    return predXanalink_;
  }
  [[nodiscard]] CellRef predicateCellSpan() const noexcept {
    return predCellSpan_;
  }
  [[nodiscard]] CellRef predicateBridgeEdge() const noexcept {
    return predBridgeEdge_;
  }

  /// The predicate cells bootstrap() seeded, in the order the old solver tried
  /// them (equal, =, member, append, length, then the extensional builtins).
  /// Cells that bootstrap() has not made are omitted.
  [[nodiscard]] std::vector<CellRef> stdlibPredicates() const;
  /// The bounds of one logic solve (`vortex.logic.*`, `vprolog.solve.*`).
  VortexStdLib *setLogicLimits(const LogicLimits &limits) noexcept {
    logicLimits_ = limits;
    return this;
  }
  [[nodiscard]] const LogicLimits &logicLimits() const noexcept {
    return logicLimits_;
  }
  /// The stdlib's own bounds (`vortex.io.*`, `vortex.promote.*`,
  /// `vortex.epistemic.*`).
  VortexStdLib *setStdLibLimits(const StdLibLimits &limits) noexcept {
    stdLimits_ = limits;
    return this;
  }
  [[nodiscard]] const StdLibLimits &stdLibLimits() const noexcept {
    return stdLimits_;
  }
  /// VM cycles one solve may spend; the real budget the logic driver passes to
  /// VortexVM::run, not its 100000 default.
  VortexStdLib *setLogicCycleBudget(std::size_t maxCycles) noexcept {
    logicLimits_.maxCycles = maxCycles;
    return this;
  }
  [[nodiscard]] std::size_t logicCycleBudget() const noexcept {
    return logicLimits_.maxCycles;
  }
  /// Condition re-entries one std:goal `while` or `until` loop may make
  /// (`vortex.goal.max_iterations`).
  VortexStdLib *setGoalIterationBound(std::uint64_t maxIterations) noexcept {
    goalMaxIterations_ = maxIterations;
    return this;
  }
  [[nodiscard]] std::uint64_t goalIterationBound() const noexcept {
    return goalMaxIterations_;
  }
  /// Cells one module's closure walk, and so its promotion, may copy when a
  /// module is exported (`vortex.module.max_closure_cells`).
  VortexStdLib *setModuleClosureBound(std::uint32_t maxCells) noexcept {
    moduleMaxClosureCells_ = maxCells;
    return this;
  }
  [[nodiscard]] std::uint32_t moduleClosureBound() const noexcept {
    return moduleMaxClosureCells_;
  }
  /// The native routine a cell is, if it was minted as one. Only
  /// registration makes a cell a routine: a cell whose label merely spells a
  /// routine's name is not.
  [[nodiscard]] std::optional<RoutineKind> routineOf(CellRef cell) const {
    const auto found = routineKinds_.find(cell);
    if (found == routineKinds_.end()) return std::nullopt;
    return found->second;
  }
  /// The input and output parameter cells of the wing routine @p entry, as
  /// registration recorded them: the execution cache a WingRoutine call
  /// writes its actuals to and reads its results from (§13.1). Absent for a
  /// cell that was not registered with parameters.
  struct WingParameters {
    std::span<const CellRef> inputs;
    std::span<const CellRef> outputs;
  };
  [[nodiscard]] std::optional<WingParameters>
  wingParameters(const CellRef entry) const {
    const auto found = routineBindings_.find(entry);
    if (found == routineBindings_.end()) return std::nullopt;
    return WingParameters{.inputs  = found->second.inputParams,
                          .outputs = found->second.outputParams};
  }
  /// Arena cells that existed when construction finished: the dimensions, the
  /// std modules and the seeded clauses. The relations over cells never
  /// enumerate below this, since those are the engine's own machinery.
  [[nodiscard]] std::size_t bootstrapCellCount() const noexcept {
    return bootstrapCells_;
  }
  /// A compile context over this library's core, VM and bound store, for the
  /// logic lowering (logic_compile.hpp).
  [[nodiscard]] logic::CompileContext
  makeLogicContext(std::span<const CellRef> customPredicates);

  /// Compiles the goals to a Vortex graph and runs it on this VM; a spent cycle
  /// budget or any VM failure throws std::runtime_error, and a builtin or
  /// relation not yet lowered refuses by name (std::logic_error).
  bool solveOnce(CellRef goal, std::span<const CellRef> customPredicates = {});
  /// Compiles the goals to a Vortex graph and runs it on this VM; a spent cycle
  /// budget or any VM failure throws std::runtime_error, and a builtin or
  /// relation not yet lowered refuses by name (std::logic_error).
  bool solveOnce(std::span<const CellRef> goals,
                 std::span<const CellRef> customPredicates = {});

  /// Compiles the goals to a Vortex graph and runs it on this VM; a spent cycle
  /// budget or any VM failure throws std::runtime_error, and a builtin or
  /// relation not yet lowered refuses by name (std::logic_error).
  std::vector<LogicSolution>
  solveQuery(CellRef goal, std::span<const CellRef> customPredicates = {},
             std::optional<std::size_t> maxSolutions = std::nullopt);
  /// Compiles the goals to a Vortex graph and runs it on this VM; a spent cycle
  /// budget or any VM failure throws std::runtime_error, and a builtin or
  /// relation not yet lowered refuses by name (std::logic_error).
  std::vector<LogicSolution>
  solveQuery(std::span<const CellRef> goals,
             std::span<const CellRef> customPredicates = {},
             std::optional<std::size_t> maxSolutions   = std::nullopt);

  /// Compiles the goals to a Vortex graph and runs it on this VM; a spent cycle
  /// budget or any VM failure throws std::runtime_error, and a builtin or
  /// relation not yet lowered refuses by name (std::logic_error).
  bool solve(CellRef goal,
             std::function<bool(const LogicSolution &)> onSolution,
             std::span<const CellRef> customPredicates = {},
             std::optional<std::size_t> maxSolutions   = std::nullopt);
  /// Compiles the goals to a Vortex graph and runs it on this VM; a spent cycle
  /// budget or any VM failure throws std::runtime_error, and a builtin or
  /// relation not yet lowered refuses by name (std::logic_error).
  bool solve(std::span<const CellRef> goals,
             std::function<bool(const LogicSolution &)> onSolution,
             std::span<const CellRef> customPredicates = {},
             std::optional<std::size_t> maxSolutions   = std::nullopt);

  // -- Module 9: sys:array ----------------------------------------------------
  /// Nullopt is the valid empty array for n == 0. A supplied origin must exist.
  std::optional<CellRef>
  arrayIota(std::size_t n, std::optional<DimRef> dim = std::nullopt,
            std::optional<CellRef> origin = std::nullopt);
  /// Absence means the origin is invalid; a present vector is its extents.
  [[nodiscard]] std::optional<std::vector<std::size_t>>
  arrayShape(CellRef origin, std::span<const DimRef> dims) const;
  /// Nullopt is a valid empty result when count is zero or the source rank is
  /// empty. Invalid origins throw std::invalid_argument.
  std::optional<CellRef> arrayTake(CellRef origin, DimRef dim,
                                   std::size_t count);
  std::optional<CellRef> arrayDrop(CellRef origin, DimRef dim,
                                   std::size_t count);
  /// Nullopt is a valid empty result for an empty source rank.
  std::optional<CellRef> arrayReverse(CellRef origin, DimRef dim);
  /// Absence means an invalid origin; a present zero remains a valid tally.
  [[nodiscard]] std::optional<std::size_t> arrayTally(CellRef origin,
                                                      DimRef dim) const;

  // -- Module 10: std:zigzag --------------------------------------------------
  [[nodiscard]] std::optional<CellRef> zzStep(std::optional<CellRef> cursor,
                                              DimRef dim,
                                              DimVector dir = DimVector::POS);
  std::optional<CellRef> zzInsert(CellRef cursor, DimRef dim, DimVector dir,
                                  std::string_view text);
  std::optional<CellRef> zzUnlink(CellRef cursor, DimRef dim,
                                  DimVector dir = DimVector::POS);
  std::optional<CellRef> zzLink(CellRef cellA, CellRef cellB, DimRef dim,
                                DimVector dir = DimVector::POS);
  std::optional<CellRef> zzDelete(CellRef cell);
  std::optional<CellRef> zzCloneToChain(CellRef symbolOp, CellRef targetCell);
  std::optional<CellRef> zzDuplicate(CellRef cell);
  std::optional<CellRef> zzMakeCell(std::string_view text);
  [[nodiscard]] std::optional<std::string> zzTextOf(CellRef cell);
  bool zzSetText(CellRef cell, std::string_view text);
  bool zzSetValue(CellRef cell, const CellValue &val);
  [[nodiscard]] std::optional<DimRef> zzResolveDim(std::string_view name);
  std::optional<std::string>
  zzPromote(CellRef root, std::optional<std::size_t> maxOps = std::nullopt);

  // -- Module 11: std:env -----------------------------------------------------
  void setArgs(std::vector<std::string> args) { cliArgs_ = std::move(args); }
  [[nodiscard]] const std::vector<std::string> &args() const noexcept {
    return cliArgs_;
  }
  std::optional<CellRef> envArgs();
  [[nodiscard]] std::optional<std::string> envGetVar(std::string_view key);

  // -- Module 12: std:io ------------------------------------------------------
  [[nodiscard]] std::optional<std::string> ioReadFile(std::string_view path);
  [[nodiscard]] std::optional<std::string> ioReadStdin();
  void ioPrint(std::string_view text);
  void ioEprint(std::string_view text);

  // -- Module 13: std:map -----------------------------------------------------
  CellRef createMap();
  /// `marks` is the P39 license bitmask (mapSetMarkKey/mapSetMarkValue):
  /// bit 0 marks the key slot, bit 1 the value slot, and only when that
  /// slot's stored payload decodes to an ephemeral cell index.
  bool mapSet(CellRef mapRoot, const CellValue &key, const CellValue &val,
              std::int64_t marks = 0);
  void mapSet(CellRef mapRoot, std::string_view key, const CellValue &val,
              std::int64_t marks = 0);
  void mapSet(CellRef mapRoot, const char *key, const CellValue &val,
              std::int64_t marks = 0) {
    mapSet(mapRoot, std::string_view(key), val, marks);
  }
  [[nodiscard]] std::optional<CellValue> mapGet(CellRef mapRoot,
                                                const CellValue &key) const;
  [[nodiscard]] std::optional<CellValue> mapGet(CellRef mapRoot,
                                                std::string_view key) const;
  [[nodiscard]] std::optional<CellValue> mapGet(CellRef mapRoot,
                                                const char *key) const {
    return mapGet(mapRoot, std::string_view(key));
  }
  [[nodiscard]] bool mapHas(CellRef mapRoot, const CellValue &key) const;
  [[nodiscard]] bool mapHas(CellRef mapRoot, std::string_view key) const;
  [[nodiscard]] bool mapHas(CellRef mapRoot, const char *key) const {
    return mapHas(mapRoot, std::string_view(key));
  }
  [[nodiscard]] std::vector<CellValue> mapKeys(CellRef mapRoot) const;
  [[nodiscard]] std::size_t mapLen(CellRef mapRoot) const;
  [[nodiscard]] std::optional<CellRef> mapKeyCell(CellRef mapRoot,
                                                  const CellValue &key) const;
  [[nodiscard]] std::optional<CellRef> mapKeyCell(CellRef mapRoot,
                                                  std::string_view key) const;
  [[nodiscard]] std::optional<CellRef> mapKeyCell(CellRef mapRoot,
                                                  const char *key) const {
    return mapKeyCell(mapRoot, std::string_view(key));
  }

  // -- Module 14: std:hypertime -----------------------------------------------
  // Decodes a "@…"/HEAD cell argument to a MicroversionId for the hyper ops.
  [[nodiscard]] std::optional<xanadu::MicroversionId>
  resolveMvArg(std::string_view text);
  [[nodiscard]] std::optional<std::int64_t> hyperCmp(std::string_view a,
                                                     std::string_view b);
  [[nodiscard]] std::optional<std::string> hyperLca(std::string_view a,
                                                    std::string_view b);
  [[nodiscard]] std::vector<std::string> hyperPath(std::string_view v);
  [[nodiscard]] bool hyperIsAncestorOf(std::string_view a, std::string_view d);
  [[nodiscard]] std::optional<std::int64_t> hyperDepth(std::string_view v);
  [[nodiscard]] std::optional<std::string>
  hyperJumpAncestor(std::string_view v, std::int64_t steps);
  [[nodiscard]] std::optional<std::string> hyperParent(std::string_view v);
  [[nodiscard]] std::optional<std::string> hyperNext(std::string_view v);
  [[nodiscard]] std::optional<std::vector<std::string>>
  hyperChildren(std::string_view v);
  [[nodiscard]] std::optional<std::string> hyperBranch(std::string_view v,
                                                       std::int64_t ordinal);
  [[nodiscard]] std::string hyperBranchLetters(std::int64_t ordinal);
  [[nodiscard]] std::optional<std::string> hyperLatest();
  [[nodiscard]] std::optional<std::string> hyperHead();
  [[nodiscard]] std::vector<std::string> hyperHeads();
  bool hyperRepointHead(std::string_view v);
  [[nodiscard]] std::optional<std::string> hyperToStr(std::string_view v);
  [[nodiscard]] std::optional<std::string> hyperParse(std::string_view s);

  // -- Module 11: std:gc ------------------------------------------------------
  std::size_t gcSweep();

  // -- View-axis helpers (the std:ui module is the host's, common/ui) --------
  static void swapAxes(ViewAxisBinding &axes);
  static void cycleDims(ViewAxisBinding &axes, bool forward = true);
  static void applyBundle(ViewAxisBinding &axes, DimensionBundle bundle);
  static void setView(ViewAxisBinding &axes, std::string_view dimX,
                      std::string_view dimY, std::string_view dimZ);

  // -- Module 13: std:nav -----------------------------------------------------
  std::optional<CellRef> hopHead(CellRef cursor, DimRef dim);
  std::optional<CellRef> hopTail(CellRef cursor, DimRef dim);
  [[nodiscard]] CellRef jumpHome() const noexcept;

  // -- Bridge helpers (the std:bridge module is the host's, common/ui) -------
  /// Returns primary document text from the store as an ephemeral cell.
  CellRef bridgeDocText(const xanadu::Store &store);
  /// Returns primary version string of the store as an ephemeral cell.
  CellRef bridgeStoreVersion(const xanadu::Store &store);
  /// Links or transcludes a Zigzag cell into a Xanadoc document span.
  bool bridgeCellToDoc(xanadu::Store &store, CellRef cell,
                       std::uint32_t docOffset);
  /// Transcludes a document span into a new Zigzag cell.
  CellRef bridgeDocToCell(xanadu::Store &store, std::uint32_t docOffset,
                          std::uint32_t length);
  /// Queries transcopyright royalty for a Zigzag cell.
  static std::optional<xanadu::TranscopyrightDescriptor>
  bridgeCellRoyalty(const xanadu::ZigzagPresentationSurface &surface,
                    CellRef cell);
  /// Unlocks a transcopyright-locked Zigzag cell, paying royalty via state
  /// channel.
  static bool bridgeCellUnlock(xanadu::ZigzagPresentationSurface &surface,
                               CellRef cell);

  // -- Module 15: std:goal (vicon goal-directed evaluation) -------------------
  //
  // design/vicon-implementation.md's export table, over the suspension
  // protocol it pins: a generator produces by writing its `out` operand cell
  // and jumping to the op its `cont` operand names (prefilled with
  // goalHaltOp()); resuming lands the cursor on a #Fail op (goalFailOp()),
  // which pops the generator's top choice point, releases its Mark, and
  // continues at the recorded altOp; exhaustion is a #Fail finding no choice
  // point, answered as std::nullopt -- Icon failure as a value, never an
  // error (spec section 4.1).

  /// The shared suspension point every std:goal producer's `cont` operand
  /// names by default: run() stops on it without executing, which *is*
  /// Icon's suspension.
  [[nodiscard]] CellRef goalHaltOp() const noexcept { return goalHalt_; }
  /// The shared resume op: landing a suspended cursor on it backtracks into
  /// the generator's top choice point.
  [[nodiscard]] CellRef goalFailOp() const noexcept { return goalFail_; }
  /// The Halt a host-driven activation pushes beneath its generator's frames
  /// so a drained sequence lands on it instead of consuming choice points
  /// that are not its own.
  [[nodiscard]] CellRef goalSentinelOp() const noexcept {
    return goalSentinel_;
  }

  /// Spawn a cursor at @p entryOp, guard it with goalSentinelOp(), and run
  /// to the first produce -- PC == @p haltOp -- or to exhaustion. The live
  /// cursor on produce (its `out` operand holds the result, and the cursor
  /// may be resumed); nullopt is Icon failure, not an error.
  [[nodiscard]] std::optional<CellRef>
  goalProduce(CellRef entryOp, CellRef haltOp, std::string_view name = {});
  /// Resume @p cursor's generator once: land it on @p failOp and run to the
  /// next produce (PC == @p haltOp). nullopt when the #Fail found nothing --
  /// the sequence ran dry.
  [[nodiscard]] std::optional<CellRef>
  goalResume(CellRef cursor, CellRef failOp, CellRef haltOp);

  /// Bounded first produce of the generator at @p entryOp: on produce the
  /// result is read from @p outCell and the live choice points are committed
  /// (discarded, keeping the writes); an absent @p outCell is unit (`true`),
  /// while a present false, zero or empty text value stays present. On
  /// exhaustion the activation is
  /// unwound. This is section 4.4's bounded expression as a host call.
  [[nodiscard]] std::optional<CellValue>
  goalBoundedFirst(CellRef entryOp, std::optional<CellRef> outCell,
                   CellRef haltOp);
  /// Every produce of @p entryOp, collected eagerly -- the synchronous form
  /// of `every e` (spec section 5.1); absent @p outCell produces unit (`true`).
  /// The lazy resume-per-result form is what the vicon compiler emits inline.
  [[nodiscard]] std::vector<CellValue>
  goalResults(CellRef entryOp, std::optional<CellRef> outCell, CellRef haltOp);

  /// The operand cells bound for routine @p entryOp: the argument cells
  /// Context::invoke writes, in contract order. Empty for an unregistered op.
  [[nodiscard]] std::span<const CellRef> routineInputs(CellRef entryOp) const;
  /// Its result cells (what Context::invoke and goal drivers read back).
  [[nodiscard]] std::span<const CellRef> routineOutputs(CellRef entryOp) const;

  // -- d.scan: the &subject/&pos scanning environment (spec section 6.1) ------
  /// Push a scanning cursor for @p subject onto the tail of home's +d.scan
  /// rank -- the posward-most cursor is the current one. The cursor's content
  /// is &pos (1-based, as Icon); its +d.grab is the subject cell. Answers the
  /// cursor, or nullopt when @p subject is not in the arena.
  std::optional<CellRef> scanPush(CellRef subject);
  /// Drop @p cursor out of the d.scan rank, healing the gap so the enclosing
  /// scan's cursor becomes current again.
  void scanPop(CellRef cursor);
  /// The current scanning cursor: the posward-most cell on home's +d.scan
  /// rank, or nullopt when no scan is open.
  [[nodiscard]] std::optional<CellRef> scanCursor() const;
  /// &subject: the current cursor's +d.grab cell.
  [[nodiscard]] std::optional<CellRef> scanSubject() const;
  /// &pos: the current cursor's content as a 1-based position.
  [[nodiscard]] std::optional<std::int64_t> scanPos() const;
  /// Test &pos against @p target (normalizing negative indices: i <= 0 -> len +
  /// 1 + i), or return current &pos when target is nullopt.
  std::optional<std::int64_t>
  scanPos(std::optional<std::int64_t> target,
          std::optional<CellRef> cursor = std::nullopt);
  /// tab: moves 1-based &pos to @p targetPos (normalizing non-positive: len + 1
  /// + i), producing the traversed substring. Fails (nullopt) and leaves &pos
  /// unchanged if targetPos is out of bounds (< 1 || > len + 1).
  std::optional<std::string>
  scanTab(std::int64_t targetPos, std::optional<CellRef> cursor = std::nullopt);
  /// move: relative tab(&pos + offset), producing traversed substring.
  std::optional<std::string>
  scanMove(std::int64_t offset, std::optional<CellRef> cursor = std::nullopt);
  /// match: tests if subject starting at &pos begins with @p prefix.
  /// If match: returns &pos + prefix.size() WITHOUT advancing &pos.
  std::optional<std::int64_t>
  scanMatch(std::string_view prefix,
            std::optional<CellRef> cursor = std::nullopt);
  /// find: generates 1-based start positions in subject at or after &pos where
  /// @p needle occurs, WITHOUT advancing &pos.
  std::vector<std::int64_t>
  scanFind(std::string_view needle,
           std::optional<CellRef> cursor = std::nullopt);
  /// upto: generates 1-based positions in subject at or after &pos whose
  /// character is in @p cset, WITHOUT advancing &pos.
  std::vector<std::int64_t>
  scanUpto(std::string_view cset, std::optional<CellRef> cursor = std::nullopt);
  /// any: tests if character at &pos is in @p cset. If so, returns &pos + 1
  /// WITHOUT advancing &pos.
  std::optional<std::int64_t>
  scanAny(std::string_view cset, std::optional<CellRef> cursor = std::nullopt);
  /// many: matches longest non-empty run of characters from @p cset starting
  /// at &pos. Returns 1-based position past matched run WITHOUT advancing &pos.
  std::optional<std::int64_t>
  scanMany(std::string_view cset, std::optional<CellRef> cursor = std::nullopt);
  /// bal: generates 1-based positions in subject at or after &pos where a
  /// character from @p cset occurs outside balanced open/close delimiters,
  /// WITHOUT advancing &pos.
  std::vector<std::int64_t>
  scanBal(std::string_view cset, std::string_view open = "(",
          std::string_view close        = ")",
          std::optional<CellRef> cursor = std::nullopt);
  /// Set &pos on the current cursor. A write under a live mark is trailed,
  /// so an enclosing #Fail restores it (spec section 6.2). false when no
  /// scan is open.
  bool scanSetPos(std::int64_t pos);

  // String Scanning goal routines (spec section 6.2)
  std::optional<std::string> goalTab(std::int64_t targetPos);
  std::optional<std::string> goalMove(std::int64_t delta);
  std::optional<std::int64_t> goalMatch(std::string_view prefix);
  std::optional<std::int64_t> goalMany(std::string_view charset);
  std::optional<std::int64_t> goalUpto(std::string_view charset);
  std::optional<std::int64_t> goalAny(std::string_view charset);
  std::optional<std::int64_t> goalFind(std::string_view needle);
  std::optional<std::int64_t>
  goalPos(std::optional<std::int64_t> target = std::nullopt);
  std::optional<std::string> goalSubjectText();

  // -- Sovereign Store Library Packaging (Zero YAML) --------------------------
  /// Exports one module with abi::exportModule, bounded by
  /// moduleClosureBound(), building an installer module's definition table
  /// and op enumeration first (module ABI §6.9, §7.10). @p sealedAs names the
  /// scroll the store is published under, for the origin row.
  [[nodiscard]] abi::Result<abi::ExportedModule>
  exportModuleToStore(std::string_view modulePath, xanadu::Store &destStore,
                      const xanadu::Scroll *sealedAs = nullptr);
  /// Exports every module on the d.stdlib rank, one bounded promote and one
  /// publication link each, in rank order.
  [[nodiscard]] abi::Result<std::vector<abi::ExportedModule>>
  exportStandardLibraryToStore(xanadu::Store &destStore);
  /// Imports the modules of @p srcStore and what they reach through
  /// importCells, and answers the module cells in the store's rank order.
  /// Publishes nothing: the caller links each module onto the d.stdlib rank
  /// (abi::publishModule). Refused, by name, when a reference names something
  /// that is not part of that set.
  [[nodiscard]] std::expected<std::vector<CellRef>, LibraryImportRefusal>
  importModuleFromStore(const xanadu::Store &srcStore);

private:
  /// The body of runHostRoutine: what @p routine answers for @p args, empty
  /// when it produced nothing.
  [[nodiscard]] std::vector<CellValue>
  dispatchRoutine(RoutineKind routine, std::span<const CellValue> args);
  /// The texts of the cells on @p from's rank along @p dim, after @p from.
  [[nodiscard]] std::vector<std::string> namesAfter(CellRef from,
                                                    DimRef dim) const;
  /// A fresh arena cell holding @p val.
  CellRef valueCell(const CellValue &val);
  /// A fresh cell with @p source's value: its typed bits when it has them,
  /// its rendering otherwise.
  CellRef copyValueCell(CellRef source);
  /// @p dim, or d.step when a list builtin was handed no dimension.
  [[nodiscard]] DimRef listDim(std::optional<DimRef> dim) const noexcept;
  /// The cell @p r hops along @p dRow then @p c along @p dCol from the root.
  [[nodiscard]] std::optional<CellRef> gridCell(CellRef gridRoot, std::size_t r,
                                                std::size_t c, DimRef dRow,
                                                DimRef dCol) const;

  /// Adds @p entry as export @p name of @p mod; a refusal is a defect of
  /// the installer's own tables, so it throws.
  static void exportTo(abi::ModuleInstaller &mod, std::string_view name,
                       CellRef entry);

  void buildMathModule(abi::ModuleInstaller &mod);
  void buildStringModule(abi::ModuleInstaller &mod);
  void buildContractModule(abi::ModuleInstaller &mod);
  void buildPipelineModule(abi::ModuleInstaller &mod);
  void buildMemoizeModule(abi::ModuleInstaller &mod);
  void buildFunctionalModule(abi::ModuleInstaller &mod);
  void buildCollectionsModule(abi::ModuleInstaller &mod);
  void buildLogicModule(abi::ModuleInstaller &mod);
  void buildGoalModule(abi::ModuleInstaller &mod);
  void buildArrayModule(abi::ModuleInstaller &mod);
  void buildZigzagModule(abi::ModuleInstaller &mod);
  void buildGCModule(abi::ModuleInstaller &mod);
  void buildNavModule(abi::ModuleInstaller &mod);
  void buildShapeModule(abi::ModuleInstaller &mod);
  void buildEnvModule(abi::ModuleInstaller &mod);
  void buildIoModule(abi::ModuleInstaller &mod);
  void buildMapModule(abi::ModuleInstaller &mod);
  void buildHypertimeModule(abi::ModuleInstaller &mod);

  VortexCore &core_;
  VortexVM &vm_;
  DimRef scanDim_;
  /// std:map's binary-tree branch dims, minted beside d.scan.
  DimRef mapLeftDim_;
  DimRef mapRightDim_;
  std::optional<DimRef> mapHeightDim_;

  // -- std:map AVL balancing (Track 1C) ---------------------------------------
  /// The dim map nodes record subtree heights on, minted on first use.
  [[nodiscard]] DimRef mapHeightDim();
  /// @p node's recorded +d.height payload, or nullopt when absent/corrupt.
  [[nodiscard]] std::optional<std::int64_t> mapStoredHeight(CellRef node) const;
  /// @p node's subtree height, deriving and caching it on first touch.
  [[nodiscard]] std::int64_t mapNodeHeight(CellRef node);
  /// Rewrite @p node's +d.height payload in place.
  void mapSetNodeHeight(CellRef node, std::int64_t height);
  /// Refresh @p node's +d.height from its children's recorded heights.
  void mapUpdateHeight(CellRef node);
  /// @p node's child on d.left (left=true) or d.right.
  [[nodiscard]] std::optional<CellRef> mapChild(CellRef node, bool left) const;
  /// Rotations of the subtree rooted at @p x; @return its new root.
  CellRef mapRotateLeft(CellRef mapRoot, CellRef x, CellRef parent,
                        DimRef parentDim);
  CellRef mapRotateRight(CellRef mapRoot, CellRef x, CellRef parent,
                         DimRef parentDim);
  xanadu::Store *boundStore_{nullptr};
  std::vector<std::string> cliArgs_;
  /// Until a caller (the mesh evaluator's budget.maxCycles) sets the cycle
  /// count, a solve runs under the row's own default.
  LogicLimits logicLimits_;
  StdLibLimits stdLimits_;
  std::uint64_t goalMaxIterations_{RuntimeLimits{}.goalMaxIterations};
  std::uint32_t moduleMaxClosureCells_{RuntimeLimits{}.moduleMaxClosureCells};

  // Stage 2 data-parallel hook: borrowed, not owned. Null => serial.
  VortexWorkerPool *workerPool_{nullptr};
  std::size_t parallelThreshold_{1024};

  struct RoutineBinding {
    std::vector<CellRef> inputParams;
    std::vector<CellRef> outputParams;
  };
  std::unordered_map<CellRef, RoutineBinding> routineBindings_;

  // std:epistemic, built by bootstrapEpistemic() (vortex_stdlib_epistemic_*).
  void buildEpistemicScoreModule();
  void buildEpistemicPoolModule();
  using EpistemicBodyBuilder = std::function<EpistemicSubgraph(
      EpistemicOpEmitter &, CellRef /*refuseInvalidOp*/,
      CellRef /*refuseNumericOp*/,
      std::vector<std::pair<CellRef, CellRef>> & /*defaults*/)>;
  void registerEpistemicRoutine(std::string_view name,
                                const EpistemicBodyBuilder &buildBody);
  struct EpistemicHarness {
    CellRef invokeOp{noCell};
    CellRef argsRecord{noCell};
    CellRef destRecord{noCell};
    CellRef destResetName{noCell};
    CellRef pinArgs{noCell};
    CellRef pinRoot{noCell};
    std::vector<CellRef> userArgCells;
    std::vector<std::string> userArgKinds;
    std::vector<std::string> resultFieldOrder;
  };
  bool epistemicBootstrapped_{false};
  /// Each routine's harness, by its invoke opcode.
  std::unordered_map<CellRef, EpistemicHarness> epistemicHarnesses_;
  /// Each routine's invoke opcode, by its full path ("std:epistemic/sum").
  /// The routines are not installer modules, so the d.stdlib rank does not
  /// list them.
  std::unordered_map<std::string, CellRef> epistemicRoutines_;
  /// Native routines by cell, filled by mintRoutine/mintAcknowledgement.
  std::unordered_map<CellRef, RoutineKind> routineKinds_;
  /// The lockstep pairing of this library's cells with a base generation's,
  /// held across one bootstrap's mirrorRoutine calls (mirrorRoutine).
  std::unordered_map<CellRef, CellRef> mirrored_;

  /// Mints the opcode cell of a native routine, labelled from the table, and
  /// registers it.
  CellRef mintRoutine(RoutineKind kind);
  /// The module cells the installer wrote on this core.
  std::unordered_set<CellRef> installerModules_;
  bool ranInPlace_{false};

  // Routine entries that are `#`-labelled Nops re-enter serviceHostOp() through
  // the VM host-op bridge when their spawnCursor'd run steps the entry opcode.
  // The stack names the entries currently mid-run so that re-entry returns
  // inert instead of recursing; the entry's own step is a marker, the bound
  // wings carry the call.
  struct HostOpSuppression {
    VortexStdLib &owner;
    CellRef op;
    HostOpSuppression(VortexStdLib &o, CellRef c) : owner(o), op(c) {
      owner.suppressedHostOps_.push_back(c);
    }
    ~HostOpSuppression() { owner.suppressedHostOps_.pop_back(); }
  };
  std::vector<CellRef> suppressedHostOps_;

  // std:goal's shared suspension plumbing, minted by buildGoalModule().
  CellRef goalHalt_{noCell};     ///< the produce-side Jump target
  CellRef goalFail_{noCell};     ///< the resume-side backtrack entry
  CellRef goalSentinel_{noCell}; ///< activation floor for host-driven drains

  CellRef predEqual_{noCell};
  CellRef predUnify_{noCell};
  CellRef predMember_{noCell};
  CellRef predAppend_{noCell};
  CellRef predLength_{noCell};
  std::size_t bootstrapCells_{0}; ///< cell count when the constructor ended
  bool bootstrapped_{false};      ///< bootstrap() has built the modules
  CellRef predEval_{noCell};      ///< '$eval'/2, internal; never exported
  CellRef predVortexFunction_{noCell};
  CellRef predVortexModule_{noCell};
  CellRef predVortexInstruction_{noCell};
  CellRef predVortexContract_{noCell};
  CellRef predVortexParam_{noCell};
  CellRef predSetting_{noCell};
  CellRef predSettingShape_{noCell};
  CellRef predSettingDefault_{noCell};
  CellRef predCellValue_{noCell};
  CellRef predCellLink_{noCell};
  CellRef predTransclude_{noCell};
  CellRef predXanalink_{noCell};
  CellRef predCellSpan_{noCell};
  CellRef predBridgeEdge_{noCell};
};

} // namespace zigzag::vortex

#endif // COMMON_XANADU_VORTEX_STDLIB_HPP
