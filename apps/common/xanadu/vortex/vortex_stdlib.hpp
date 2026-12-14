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

#include "common/xanadu/vortex/module_promotion.hpp"
#include "common/xanadu/vortex/runtime_limits.hpp"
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

/// VM cycles one logic solve may spend when no session supplies the
/// `vortex.logic_max_cycles` setting. system_docs seeds the setting with the
/// same number (ui/vortex_host.cpp asserts they agree); the 100000 the VM runs
/// with by default is too small for a recursive search over a few thousand
/// facts.
inline constexpr std::size_t kDefaultLogicCycleBudget = 10'000'000;

/// std:goal's string-scanning cursor rank off home: a cursor's content is
/// &pos and its +d.grab &subject. The stdlib mints it, not core genesis,
/// because no VM opcode reads it.
inline constexpr std::string_view scanDimensionName = "d.scan";

class VortexWorkerPool;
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

/// The routines call() runs natively instead of through their bindings. The
/// routine's identity is its cell, registered when the cell is minted (the
/// shape of VortexVM::opcodeMap_); the name below is the label written on the
/// cell for display and for people who read the arena, never read back.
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
  /// A host's routines (std:ui, std:bridge, installed by VortexHost): the
  /// host owns the effect, so a raw call only acknowledges. Each carries its
  /// own label.
  Acknowledge,
};

/// The one table of routine kinds and their labels. Acknowledge has none: its
/// label is the caller's.
struct RoutineRow {
  RoutineKind kind;
  std::string_view label;
};
inline constexpr std::array<RoutineRow, 21> kRoutineTable{{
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

  [[nodiscard]] VortexCore &core() const noexcept { return core_; }
  [[nodiscard]] VortexVM &vm() const noexcept { return vm_; }

  // -- The installer seam (module ABI §7.10) ----------------------------------
  /// Mints an Acknowledge routine's cell under @p label and registers it: a
  /// host routine whose effect the host owns, so a raw call only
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

  // -- Spatial Symbol Resolution (import) -------------------------------------
  /// Resolves "std:<module>/<symbol>" to its entry opcode or "std:<module>" to
  /// module cell.
  /// The cell @p path names -- a module ("std:list") or the entry op of one of
  /// its symbols ("std:list/map") -- or nullopt.
  [[nodiscard]] std::optional<CellRef> resolve(std::string_view path) const;

  /// Checks whether a module or symbol path exists in the manifold.
  [[nodiscard]] bool has(std::string_view path) const;

  /// Lists all registered module paths (e.g., "std:math", "std:string", ...).
  [[nodiscard]] std::vector<std::string> modules() const;

  /// Lists all exported symbol names within a module.
  [[nodiscard]] std::vector<std::string>
  symbolsInModule(std::string_view modulePath) const;

  // -- Function Invocation Helpers --------------------------------------------
  /// Calls a standard library routine by path with arguments.
  std::vector<CellValue> call(std::string_view path,
                              const std::vector<CellValue> &args);

  /// Calls an opcode or subroutine with arguments, under callCycleBudget().
  /// Throws ReentrancyRefused (FaultKind::Reentrancy through faultOf) while
  /// the VM is executing a step.
  std::vector<CellValue> call(CellRef fnOp, const std::vector<CellValue> &args);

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
  std::optional<CellRef> map(CellRef head, DimRef inDim, DimRef outDim,
                             CellRef fnOp);

  std::optional<CellRef>
  filter(CellRef head, DimRef inDim, DimRef outDim,
         gleditor::cpp26::function_ref<bool(const CellValue &)> pred);
  std::optional<CellRef> filter(CellRef head, DimRef inDim, DimRef outDim,
                                CellRef predOp);

  CellValue fold(CellRef head, DimRef inDim, CellValue initial,
                 gleditor::cpp26::function_ref<CellValue(const CellValue &,
                                                         const CellValue &)>
                     fn);
  CellValue fold(CellRef head, DimRef inDim, CellValue initial, CellRef fnOp);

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
  /// The head of a non-empty list; nullopt is a valid empty list.
  std::optional<CellRef> createList(const std::vector<CellValue> &items,
                                    std::optional<DimRef> dim = std::nullopt);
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

  CellRef createMap();
  void mapSet(CellRef mapRoot, std::string_view key, const CellValue &val);
  [[nodiscard]] std::optional<CellValue> mapGet(CellRef mapRoot,
                                                std::string_view key) const;
  [[nodiscard]] bool mapHas(CellRef mapRoot, std::string_view key) const;
  [[nodiscard]] std::vector<std::string> mapKeys(CellRef mapRoot) const;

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

  void setBoundStore(const xanadu::Store *store) noexcept {
    boundStore_ = store;
  }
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
  /// VM cycles one solve may spend; the real budget the logic driver passes to
  /// VortexVM::run, not its 100000 default.
  VortexStdLib *setLogicCycleBudget(std::size_t maxCycles) noexcept {
    logicMaxCycles_ = maxCycles;
    return this;
  }
  [[nodiscard]] std::size_t logicCycleBudget() const noexcept {
    return logicMaxCycles_;
  }
  /// VM cycles one call() of a routine may spend (`vortex.call.max_cycles`).
  VortexStdLib *setCallCycleBudget(std::uint64_t maxCycles) noexcept {
    callMaxCycles_ = maxCycles;
    return this;
  }
  [[nodiscard]] std::uint64_t callCycleBudget() const noexcept {
    return callMaxCycles_;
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
             std::size_t maxSolutions = 100);
  /// Compiles the goals to a Vortex graph and runs it on this VM; a spent cycle
  /// budget or any VM failure throws std::runtime_error, and a builtin or
  /// relation not yet lowered refuses by name (std::logic_error).
  std::vector<LogicSolution>
  solveQuery(std::span<const CellRef> goals,
             std::span<const CellRef> customPredicates = {},
             std::size_t maxSolutions                  = 100);

  /// Compiles the goals to a Vortex graph and runs it on this VM; a spent cycle
  /// budget or any VM failure throws std::runtime_error, and a builtin or
  /// relation not yet lowered refuses by name (std::logic_error).
  bool solve(CellRef goal,
             std::function<bool(const LogicSolution &)> onSolution,
             std::span<const CellRef> customPredicates = {},
             std::size_t maxSolutions                  = 100);
  /// Compiles the goals to a Vortex graph and runs it on this VM; a spent cycle
  /// budget or any VM failure throws std::runtime_error, and a builtin or
  /// relation not yet lowered refuses by name (std::logic_error).
  bool solve(std::span<const CellRef> goals,
             std::function<bool(const LogicSolution &)> onSolution,
             std::span<const CellRef> customPredicates = {},
             std::size_t maxSolutions                  = 100);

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
  /// call() writes, in contract order. Empty for an unregistered op.
  [[nodiscard]] std::span<const CellRef> routineInputs(CellRef entryOp) const;
  /// Its result cells (what call() and goal drivers read back).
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
  /// Set &pos on the current cursor. A write under a live mark is trailed,
  /// so an enclosing #Fail restores it (spec section 6.2). false when no
  /// scan is open.
  bool scanSetPos(std::int64_t pos);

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
  /// The key cell on @p mapRoot's d.vars rank reading @p key.
  [[nodiscard]] std::optional<CellRef> mapKeyCell(CellRef mapRoot,
                                                  std::string_view key) const;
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

  VortexCore &core_;
  VortexVM &vm_;
  DimRef scanDim_;
  const xanadu::Store *boundStore_{nullptr};
  /// Matches VortexVM::run's default so behaviour is unchanged until a caller
  /// (the mesh evaluator's budget.maxCycles) sets it.
  std::size_t logicMaxCycles_{kDefaultLogicCycleBudget};
  std::uint64_t callMaxCycles_{RuntimeLimits{}.callMaxCycles};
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
