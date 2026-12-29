/**
 * @file vortex_stdlib.hpp
 * @brief Vortex Standard Library Architecture & Living Manifold Module System.
 *
 * Implements Section 7 of the Vortex Hyperstructural Runtime specification.
 * The standard library lives as zzstructures in the manifold off `d.stdlib`
 * with spatial symbol resolution ("std:<module>/<symbol>"). Its modules:
 * - std:contract   (reusable precondition templates)
 * - std:pipeline   (parameter pre/postprocessing pipelines along +d.spin)
 * - std:functional (map, filter, fold, zip combinators)
 * - std:math       (abs, min, max, clamp, add, sub, mul, div, mod, neg)
 * - std:string     (to_upper, to_lower, trim, clean)
 * - std:logic      (unification, terms, variables, choice points, resolution)
 * - std:term       (making and taking apart a term, as Vortex code)
 * - std:goal       (vicon's goal-directed evaluation: generators, outcomes,
 *   alternation, limitation, and the d.scan string-scanning environment)
 * - sys:array, std:nav (ranks and the cursor, as Vortex code; see
 *   vortex_stdlib_routines.cpp, which holds std:functional too)
 * - std:zigzag, std:gc (host routines over cells and the arena)
 * - std:shape      (shapes and paths: made, combined, tested and applied)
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
#include "common/xanadu/zigzag/vlog.hpp"
#include "common/xanadu/zigzag/zzstructure.hpp"
#include <gleditor/cpp26.hpp>

namespace xanadu {
class Store;
}

namespace zigzag::vortex {

/// VM cycles one logic solve may spend when no session supplies the
/// `vortex.logic.max_cycles` setting. The setting's row (limits.hpp,
/// `LogicLimits`) reads this as its default, so the seed and this fallback are
/// one number; the 100000 the VM runs with by default is too small for a
/// recursive search over a few thousand facts.
inline constexpr std::size_t kDefaultLogicCycleBudget = 10'000'000;

/// std:goal's string-scanning cursor rank off home: a cursor's content is
/// &pos and its +d.grab &subject. The stdlib mints it, not core genesis,
/// because no VM opcode reads it.
inline constexpr std::string_view scanDimensionName = "d.scan";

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
  GcSweep,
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
inline constexpr std::array<RoutineRow, 9> kRoutineTable{{
    {RoutineKind::GcSweep, "#GC_SWEEP"},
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
  /// no native routine, NoResult when it produced nothing (a failed scan, an
  /// absent operand). Only std:goal's scanning routines read an argument.
  /// Context::invoke is the caller: a host or a test calls
  /// a routine through a module Context, which owns budgets and faults.
  /// Throws ReentrancyRefused (FaultKind::Reentrancy through faultOf) while
  /// the VM is executing a step.
  [[nodiscard]] std::expected<std::vector<CellValue>, HostRoutineRefusal>
  runHostRoutine(CellRef entry, std::span<const CellValue> args = {});

  /// Services a `#`-labelled host operation the vagent compiler emits inline
  /// (maps, ranks, ranges, hypertime, zigzag cell access, env, io), a native
  /// routine, or a wing routine, over @p args: its results, empty when it
  /// produced none. The VM's host-op handler is the caller (host_ops.cpp).
  std::vector<CellValue> serviceHostOp(CellRef fnOp,
                                       const std::vector<CellValue> &args);

  // -- Module 2: std:contract -------------------------------------------------
  CellRef createRequirePositive(CellRef inParam);
  CellRef createRequireNonNegative(CellRef inParam);
  CellRef createRequireNonEmpty(CellRef inParam);

  // -- Module 3: std:pipeline -------------------------------------------------
  CellRef createTrimPipeline();
  CellRef createToLowerPipeline();
  CellRef createToUpperPipeline();

  // -- Module 5: std:collections ----------------------------------------------
  /// The head of a non-empty list; empty input names the structural nil.
  std::optional<CellRef> createList(const std::vector<CellValue> &items,
                                    std::optional<DimRef> dim = std::nullopt);
  /// A list as VAgent holds one: a Vlog cons term (`.`(head, tail), ending in
  /// structural nil) of a cell for each of @p items; empty input is structural
  /// nil. The `#` host ops a VAgent program calls give this shape.
  CellRef createTermList(const std::vector<CellValue> &items);
  /// Whether @p cell is the structural empty list: the VM's canonical empty
  /// cell or a `[]` term carrying the nil role marker. A bare string "[]"
  /// is not empty.
  [[nodiscard]] bool isEmptyList(CellRef cell) const;
  /// Whether @p cell is a two-argument `.` cons, proper or not.
  [[nodiscard]] bool isConsCell(CellRef cell) const;
  /// The elements of a proper cons list ending in structural nil; nullopt for
  /// an open or cyclic tail, or a value that is not a list. A nested list is a
  /// reference to its term.
  [[nodiscard]] std::optional<std::vector<CellValue>>
  termElements(CellRef head) const;
  /// The element sequence of any list shape: a cons term (VAgent's own, the
  /// structural `[]` included), the compiler's container head (-grab→ e0
  /// -step→ e1…) and the stdlib's own element-headed chain, normalized to
  /// rendered values. An open or cyclic cons tail yields no elements.
  [[nodiscard]] std::vector<CellValue>
  rankElements(CellRef head, std::optional<DimRef> dim = std::nullopt) const;
  /// The values of a rank list. Structural nil has no rank; a user string
  /// "[]" remains a one-element value.
  [[nodiscard]] std::vector<CellValue>
  listToVector(CellRef head, std::optional<DimRef> dim = std::nullopt) const;
  void pushBack(CellRef head, const CellValue &val,
                std::optional<DimRef> dim = std::nullopt);
  [[nodiscard]] std::size_t
  listLength(CellRef head, std::optional<DimRef> dim = std::nullopt) const;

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
  /// Absent until bootstrap() weaves std:goal.
  [[nodiscard]] std::optional<CellRef> goalHaltOp() const noexcept {
    return goalHalt_;
  }
  /// The shared resume op: landing a suspended cursor on it backtracks into
  /// the generator's top choice point.
  [[nodiscard]] std::optional<CellRef> goalFailOp() const noexcept {
    return goalFail_;
  }
  /// The Halt a host-driven activation pushes beneath its generator's frames
  /// so a drained sequence lands on it instead of consuming choice points
  /// that are not its own.
  [[nodiscard]] std::optional<CellRef> goalSentinelOp() const noexcept {
    return goalSentinel_;
  }

  /// Spawn a cursor at @p entryOp, guard it with goalSentinelOp(), and run
  /// to the first produce -- PC == @p haltOp -- or to exhaustion. The live
  /// cursor on produce (its `out` operand holds the result, and the cursor
  /// may be resumed); nullopt is Icon failure, not an error.
  [[nodiscard]] std::optional<CellRef>
  goalProduce(CellRef entryOp, std::optional<CellRef> haltOp,
              std::string_view name = {});
  /// Resume @p cursor's generator once: land it on @p failOp and run to the
  /// next produce (PC == @p haltOp). nullopt when the #Fail found nothing --
  /// the sequence ran dry.
  [[nodiscard]] std::optional<CellRef>
  goalResume(CellRef cursor, std::optional<CellRef> failOp,
             std::optional<CellRef> haltOp);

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
  /// The body of runHostRoutine: what @p routine answers.
  [[nodiscard]] std::vector<CellValue>
  dispatchRoutine(RoutineKind routine, std::span<const CellValue> args = {});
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

  /// Adds @p entry as export @p name of @p mod; a refusal is a defect of
  /// the installer's own tables, so it throws.
  static void exportTo(abi::ModuleInstaller &mod, std::string_view name,
                       CellRef entry);

  /// The same for @p descriptor, the frame or closure descriptor of a routine
  /// written as Vortex code (vortex_stdlib_routines.cpp), with the
  /// @p signature it publishes (module_signature.hpp), if any.
  static void exportFrame(abi::ModuleInstaller &mod, std::string_view name,
                          CellRef descriptor, std::string_view signature = {});

  void buildMathModule(abi::ModuleInstaller &mod);
  void buildStringModule(abi::ModuleInstaller &mod);
  void buildContractModule(abi::ModuleInstaller &mod);
  void buildPipelineModule(abi::ModuleInstaller &mod);
  void buildContractFunctions(abi::ModuleInstaller &mod);
  void buildPipelineFunctions(abi::ModuleInstaller &mod);
  void buildMemoizeModule(abi::ModuleInstaller &mod);
  /// A frame that applies a function to the values of a list; each module of
  /// wrappers holds its own, named for @p path.
  CellRef applyToList(const std::string &path);
  /// Exports as @p name a function of @p count values that answers the
  /// closure @p descriptor over them.
  void exportWrapper(abi::ModuleInstaller &mod, std::string_view name,
                     CellRef descriptor, std::size_t count);
  void buildFunctionalModule(abi::ModuleInstaller &mod);
  void buildLogicModule(abi::ModuleInstaller &mod);
  void buildGoalModule(abi::ModuleInstaller &mod);
  void buildGoalLoops(abi::ModuleInstaller &mod);
  void buildArrayModule(abi::ModuleInstaller &mod);
  void buildListModule(abi::ModuleInstaller &mod);
  void buildOrderRoutines(abi::ModuleInstaller &mod);
  void buildTermOrder(abi::ModuleInstaller &mod);
  /// A frame that answers the standard order of two terms, as std:logic's
  /// compare; each module that calls it holds its own.
  CellRef termOrder();
  void buildKeyOrder(abi::ModuleInstaller &mod, CellRef compare);
  void buildTermModule(abi::ModuleInstaller &mod);
  void buildQueryModule(abi::ModuleInstaller &mod);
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
  CellRef mapRotateLeft(CellRef mapRoot, CellRef x,
                        std::optional<CellRef> parent, DimRef parentDim);
  CellRef mapRotateRight(CellRef mapRoot, CellRef x,
                         std::optional<CellRef> parent, DimRef parentDim);
  xanadu::Store *boundStore_{nullptr};
  std::vector<std::string> cliArgs_;
  /// Matches VortexVM::run's default so behaviour is unchanged until a caller
  /// (the mesh evaluator's budget.maxCycles) sets it.
  std::size_t logicMaxCycles_{kDefaultLogicCycleBudget};
  std::uint32_t moduleMaxClosureCells_{RuntimeLimits{}.moduleMaxClosureCells};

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
    CellRef invokeOp;
    CellRef argsRecord;
    CellRef destRecord;
    CellRef destResetName;
    CellRef pinArgs;
    CellRef pinRoot;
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
  std::optional<CellRef> goalHalt_;     ///< the produce-side Jump target
  std::optional<CellRef> goalFail_;     ///< the resume-side backtrack entry
  std::optional<CellRef> goalSentinel_; ///< activation floor for host-driven drains

  std::optional<CellRef> predEqual_;
  std::optional<CellRef> predUnify_;
  std::optional<CellRef> predMember_;
  std::optional<CellRef> predAppend_;
  std::optional<CellRef> predLength_;
  std::size_t bootstrapCells_{0}; ///< cell count when the constructor ended
  bool bootstrapped_{false};      ///< bootstrap() has built the modules
  std::optional<CellRef> predEval_;      ///< '$eval'/2, internal; never exported
  std::optional<CellRef> predVortexFunction_;
  std::optional<CellRef> predVortexModule_;
  std::optional<CellRef> predVortexInstruction_;
  std::optional<CellRef> predVortexContract_;
  std::optional<CellRef> predVortexParam_;
  std::optional<CellRef> predSetting_;
  std::optional<CellRef> predSettingShape_;
  std::optional<CellRef> predSettingDefault_;
  std::optional<CellRef> predCellValue_;
  std::optional<CellRef> predCellLink_;
  std::optional<CellRef> predTransclude_;
  std::optional<CellRef> predXanalink_;
  std::optional<CellRef> predCellSpan_;
  std::optional<CellRef> predBridgeEdge_;
};

} // namespace zigzag::vortex

#endif // COMMON_XANADU_VORTEX_STDLIB_HPP
