/**
 * @file opcode_table.hpp
 * @brief The one descriptor table for every Vortex opcode.
 *
 * Each opcode is described once, here, and every consumer derives from the row:
 * the VM's decode ceiling and operand-count checks, the mesh decode and its
 * purity allowlist, the export and stdlib raw-call refusals, the operand
 * shapes vagent's arity table reads, the stream-register and host-state
 * predicates, memoization eligibility, and the mnemonic VQL and VPL print when
 * they disassemble. Before this file each of those kept its own list, and a new
 * opcode that one list missed was decoded by one layer and called unknown by
 * the next.
 *
 * Adding an opcode is the enumerator in opcode_kind.hpp (appended: ordinals are
 * serialized and never move) plus one case in describe() below plus its VM
 * body. Forgetting the case does not compile: describe() switches over the
 * enum with -Wswitch raised to an error and has no default.
 *
 * Why a switch and not an array: an array indexed by the enum cannot know how
 * many enumerators the enum has, so a missing row would be a silently short
 * table. A switch with no default is the one construct the compiler already
 * checks for completeness.
 *
 * The mnemonic is the enumerator's name in UPPER_SNAKE_CASE, with no
 * exception; the choice and the evidence are in
 * design/projects/vql-shape-dispatch-design.md section 11.11.
 */
#ifndef COMMON_XANADU_VORTEX_OPCODE_TABLE_HPP
#define COMMON_XANADU_VORTEX_OPCODE_TABLE_HPP

#include <array>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <optional>
#include <span>
#include <string_view>

#include <gleditor/cpp26.hpp>
#include <gleditor/cpp26_inplace_vector.hpp>

#include "common/xanadu/vortex/opcode_kind.hpp"

namespace zigzag::vortex {

/// How many operand slots an opcode takes on one side.
///
/// `stride == 0` means exactly `fixed`. A positive stride means `fixed` slots
/// of head followed by any whole number of `stride`-sized groups, so
/// `atLeast(n)` is a head of n and groups of one, and `pairsAfter(n)` is a head
/// of n and (dimension, value) pairs. `atLeast(0)` on a family such as the
/// frame opcodes says only that the opcode's own executor reads the list.
struct OperandCount {
  std::uint8_t fixed{};
  std::uint8_t stride{};
  /// The largest number of stride groups after `fixed`, when bounded.
  /// Unset means any number. A bounded stride is how the table says
  /// "4 or 6" instead of admitting 8, and "two or three" without a
  /// second executor check.
  std::optional<std::uint8_t> maxGroups{};

  [[nodiscard]] constexpr bool variadic() const noexcept { return stride != 0; }
  [[nodiscard]] constexpr bool accepts(const std::size_t count) const noexcept {
    if (stride == 0) return count == fixed;
    if (count < fixed || (count - fixed) % stride != 0) return false;
    const auto groups = (count - fixed) / stride;
    return !maxGroups || groups <= *maxGroups;
  }
};

[[nodiscard]] constexpr OperandCount
exactly(const std::uint8_t count) noexcept {
  return {.fixed = count, .stride = 0};
}
[[nodiscard]] constexpr OperandCount atLeast(const std::uint8_t head) noexcept {
  return {.fixed = head, .stride = 1};
}
[[nodiscard]] constexpr OperandCount
pairsAfter(const std::uint8_t head) noexcept {
  return {.fixed = head, .stride = 2};
}
[[nodiscard]] constexpr OperandCount
boundedPairsAfter(const std::uint8_t head, const std::uint8_t groups) noexcept {
  return {.fixed = head, .stride = 2, .maxGroups = groups};
}
[[nodiscard]] constexpr OperandCount between(const std::uint8_t first,
                                             const std::uint8_t last) noexcept {
  return {.fixed     = first,
          .stride    = 1,
          .maxGroups = static_cast<std::uint8_t>(last - first)};
}
[[nodiscard]] constexpr OperandCount atMost(const std::uint8_t last) noexcept {
  return between(0, last);
}

/// One VM execution shape. The VM, export and the mesh use these; a front
/// end's canonical shape may be narrower. `in`/`out` are counts after the
/// executor's legacy leniency: a form exists only when executing it selects
/// an operation the executor implements.
struct OperandForm {
  OperandCount in;
  OperandCount out;
  /// A form whose operands do not all mean what the canonical row's layout
  /// says. Linked's legacy 3- and 5-input forms carry no filter dimension,
  /// for example. Empty means "use the row's dimensionOperands".
  bool hasDimensionOperands{false};
  std::array<std::uint8_t, 2> dimensionOperands{};
  std::uint8_t dimensionOperandCount{};
};

[[nodiscard]] constexpr OperandForm form(const OperandCount in,
                                         const OperandCount out) noexcept {
  return {.in = in, .out = out};
}
[[nodiscard]] constexpr OperandForm
form(const OperandCount in, const OperandCount out,
     const std::initializer_list<std::uint8_t> dimensions) {
  OperandForm result{.in = in, .out = out, .hasDimensionOperands = true};
  for (const auto dimension : dimensions) {
    if (result.dimensionOperandCount >= result.dimensionOperands.size()) break;
    result.dimensionOperands[result.dimensionOperandCount++] = dimension;
  }
  return result;
}

/// The finite accepted-form list for one row. Four entries cover the widest
/// current row (Linked's 3, 4, 5, and 6+ forms); the bound is a fact of the
/// table, not a sentinel.
struct AcceptedForms {
  std::array<OperandForm, 4> entries{};
  std::uint8_t count{};

  constexpr AcceptedForms() = default;
  constexpr AcceptedForms(
      const std::initializer_list<OperandForm> forms) noexcept {
    *this = forms;
  }
  constexpr AcceptedForms &
  operator=(const std::initializer_list<OperandForm> forms) noexcept {
    count = 0;
    for (const auto &form : forms) {
      if (count >= entries.size()) break;
      entries[count++] = form;
    }
    return *this;
  }

  [[nodiscard]] constexpr bool empty() const noexcept { return count == 0; }
  [[nodiscard]] constexpr auto begin() const noexcept {
    return entries.begin();
  }
  [[nodiscard]] constexpr auto end() const noexcept {
    return entries.begin() + count;
  }
};

template <typename... Forms>
[[nodiscard]] constexpr AcceptedForms accepted(Forms... forms) noexcept {
  static_assert(sizeof...(Forms) <= 4, "accepted form list exceeds its bound");
  AcceptedForms result;
  for (const auto &form : {forms...}) result.entries[result.count++] = form;
  return result;
}

/// Opcodes the VM dispatches and refuses as a group (as a condition, in a
/// parameter pipeline). A row is Plain unless a group
/// below names it.
enum class Family : std::uint8_t {
  Plain,
  Frame,      // InvokeFrame, ReturnFrame: activation frames
  Closure,    // closure create/apply/check/restore
  Guard,      // PushGuard, PopGuard, CheckGuards: runtime contract guards
  Scope,      // guard scopes and mutation groups
  ScalarLeaf, // scalar leaves on raw slots: text, add, box, and the clock
  Probe,      // link probes and the mask opcodes
  Contract,   // MatchContract, RequireContract
  Resume,     // ResumeInit, ResumeSet
};

/// How a VM step finishes the opcode's outputs after its body runs.
///
/// The distinction is about the publication route, not about whether a value
/// happens to be a cell: an executor can write a reference itself, and a
/// structural opcode can leave its bound output as the object it created.
enum class OutputPublication : std::uint8_t {
  Value,           // ordinary writeOutput, which also handles CellReference
  Reference,       // writeCellReferences from the body's result values
  AtomicReference, // mint and publish under one arena mark, rolling back on
                   // error
  Executor,        // the body already published every output and reference
  Structural,      // New/Clone/Linked's bound output is their structure
};

/// The one operand of an opcode that names the instruction it may go to, which
/// is the opcode cell itself rather than a number naming it. A reference this
/// way is what lets export relocate the target with the rest of the graph, and
/// what lets the mesh seal, the VPL and vagent validators and a held closure's
/// capture find the target without each keeping its own list of which operand
/// it is (design/projects/vortex-export-relocation.md, option B).
struct ControlTarget {
  /// Index into the opcode's inputs.
  std::uint8_t operand{};
  /// True when the opcode goes to the target now (Jump, Branch, Call,
  /// BranchFalseCell); false when it only records the target as the place a
  /// later Fail resumes (Choice, ScopedChoice).
  bool transfers{true};
  /// True when the operand is a reference cell (an OpHandle) naming the
  /// instruction, not the instruction cell itself: the target is read at run
  /// time, so a program can overwrite it. Export relocates such a holder's
  /// reference instead of the operand slot, and a validator that wants the
  /// operand to be an opcode cell skips it.
  bool viaReference{false};
};

/// Everything the system keeps per opcode.
struct OpcodeInfo {
  OpcodeKind kind{};
  /// The enumerator's own spelling, for diagnostics that name the C++ opcode.
  std::string_view identifier;
  /// The canonical mnemonic every front end prints.
  std::string_view name;
  /// The canonical operand shape the compilers emit and VAgent validates.
  /// It is also the layout reference for dimension operands: a slot at or
  /// past `in.fixed` is optional. `acceptedForms`, when non-empty, is the VM's
  /// complete accepted execution contract; it may be wider or narrower than
  /// this canonical shape. Where the VM refuses another count it asks
  /// acceptsOperands().
  OperandCount in;
  OperandCount out;
  /// Every execution form the VM accepts, when the opcode has legacy forms
  /// beyond its canonical shape. Empty means exactly the canonical `in`/`out`.
  /// One row can list distinct read/write/mint forms and bounded tails, so
  /// the VM, export and mesh no longer have to infer acceptance from a single
  /// fixed+stride pair.
  AcceptedForms acceptedForms;
  /// The executor already validates its own operand counts with a specific
  /// diagnostic (conversionShapeRefusal, Pow, SameCell, ...). The generic VM
  /// check leaves those rows alone; acceptedForms still describes them.
  bool executorChecksOperands{false};
  Family family{Family::Plain};
  /// Whether a sealed mesh artifact may contain it: its effects stay in the
  /// private arena and it is a function of the artifact alone.
  bool meshRunnable{false};
  /// Whether memoization may bypass the opcode body. False by default: a row
  /// opts in only when its outputs and effects are fully determined by the
  /// recorded input values. Control transfer, mutation, identity, host state
  /// and cursor/choice/frame/stream state stay false even when their current
  /// executor also refuses a memo hit.
  bool memoizable{false};
  /// Stream, iterator and group-iterator register opcodes: they carry state in
  /// registers, so they cannot run in a parameter pipeline or be memoized.
  bool stream{false};
  /// Reads host or arena state that the operands do not determine, so it is
  /// neither memoized nor run as a condition or pipeline stage.
  bool readsHostState{false};
  /// How the generic step publishes this opcode's outputs. `Executor` is for
  /// handlers that already wrote their own result/reference slots;
  /// `Structural` is for opcodes whose bound output is itself the created
  /// structure. Both are different from a result the generic path must write.
  OutputPublication outputPublication{OutputPublication::Value};
  /// True exactly when outputPublication is Reference or AtomicReference:
  /// the generic output path must treat a result cell number as a cell
  /// identity and publish it through cellReferences_, not as an Int64 value.
  /// A handler that publishes its own references does not set this flag.
  bool publishesReference{false};
  /// writeCellReferences keeps typed stream/iterator registers already in the
  /// output slot (CopyCellRefs/ClearCellRefs) instead of clearing them.
  bool preservesTypedRegisters{false};
  /// The opcode is refused as another opcode's pre/postcondition under the
  /// activation-frame rule. This covers private variadic Groups as well as
  /// InvokeFrame/ReturnFrame even though Groups have their own execution
  /// family and dispatch.
  bool frameCondition{false};
  /// A probe that owns one atomic/minting evaluation context. The VM refuses
  /// pre/postconditions and parameter pipelines on the opcode's own slots.
  /// MaskLinks/MaskProbe are probe-family opcodes but enforce their
  /// different slot rules in their own executors.
  bool transactionalProbe{false};
  /// Accepts typed stream/iterator registers as operands or outputs and does
  /// not snapshot those operands through the ordinary value path.
  bool typedRegisterCarrier{false};
  /// The old-input snapshot is a placeholder because the executor reads raw
  /// slots/references (or a host/state token) rather than ordinary values.
  bool rawOperandSnapshot{false};
  /// When set, the opcode mutates its source cell once it has at least this
  /// many inputs.
  std::optional<std::uint8_t> sourceMutatingFrom;
  /// Why a mesh artifact may not hold it, when a reason beyond the generic one
  /// is worth naming.
  std::optional<std::string_view> meshRefusal;
  /// The operand that is a control target, for the opcodes that have one.
  std::optional<ControlTarget> controlTarget;
  /// The operand that is a shape or path handle: the handle's own cell, or a
  /// reference cell a CellOfInt resolved, never a number. Being a wing slot
  /// that names a cell, it relocates through the one reference map (export and
  /// promote) like any operand, and the VM reads it through one resolver.
  std::optional<std::uint8_t> handleOperand;
  /// The operand that names the head a run goes to (RunCall, RunResume), as a
  /// cell and never as a number. Fixed at mint it is the module symbol, or the
  /// head itself, that the compiler bound; a head chosen at run time is the
  /// reference CellOfInt publishes from the Code value that names it, which the
  /// VM reads through its cell-reference channel. Export follows it to the
  /// callee's entry instruction so the body relocates with the caller.
  std::optional<std::uint8_t> headOperand;
  /// The operands that name a dimension, each read by the VM as a cell: the
  /// dimension cell itself bound as the operand, or a reference an instruction
  /// of the program computed into it (DimByName feeding RankBegin). A dimension
  /// is never an Int64, so export and promote relocate it as they relocate any
  /// operand, by what the slot names, and the table says only where the VM
  /// reads one. A slot at or past `in.fixed` is an optional operand (Linked's
  /// filter dimension) and is skipped when the instruction does not carry it; a
  /// slot inside it is required. Export refuses a constant operand that is not
  /// a dimension.
  gleditor::cpp26::inplace_vector<std::uint8_t, 2> dimensionOperands;
  /// The dimension's place within each group of a variadic tail (past
  /// `in.fixed`, every `in.stride` operands): ProjectTopology's edges and the
  /// mask rows' rules are (dimension, ...) groups, so the dimension is place 0.
  /// Each is a dimension operand exactly as `dimensionOperands` describes, the
  /// number of groups being the instruction's own.
  std::optional<std::uint8_t> groupDimensionOperand;
  /// The operand that must be computed by an instruction of the same program,
  /// never a constant: a constant Int64 there is a cell number, which names a
  /// different cell (or none) once loaded and would let a vagent graph read any
  /// cell by number. The number made where it runs is sound. Export refuses the
  /// constant with `exportRefusal`, and vagent's validate refuses it too.
  std::optional<std::uint8_t> computedOperand;
  /// The refusal text export gives for the opcode. Unset exactly when export
  /// never refuses the row; with `computedOperand` set it is the refusal for a
  /// constant there only, and the row is otherwise exportable.
  std::optional<std::string_view> exportRefusal;
  /// The extension id a module holding this row must list as required (PR-25),
  /// "ext.tail-call" for example. Empty for a core row. Only a row appended
  /// after kFirstExtensionOrdinal may set it, so an extension never changes
  /// what a core ordinal means.
  std::string_view extension;
  /// The service a module holding this row must list as required, because the
  /// row reaches it when it runs ("vql.contract-executor"). Empty when the row
  /// reaches none.
  std::string_view requiresService;

  /// False only when export refuses every use of the row. A row refused only
  /// for a constant `computedOperand` is exportable in the form its computed
  /// operand takes, so it is not the same as `!exportRefusal`.
  [[nodiscard]] constexpr bool exportable() const noexcept {
    return !exportRefusal.has_value() || computedOperand.has_value();
  }
};

/// The extension a module holding TailInvokeFrame or TailApplyClosure must
/// require (PR-25, PR-27). A host enables it with Runtime::enableExtension.
inline constexpr std::string_view kTailCallExtension = "ext.tail-call";

/// The extension a module holding LinkedCall must require (PR-28). A host
/// enables it with Runtime::enableExtension.
inline constexpr std::string_view kLinkedCallsExtension = "ext.linked-calls";

/// LinkedValue's flags (operand 0). Linked: operand 1 names a binding row of
/// a dependency record, whose export's value is answered; otherwise it names
/// a cell of the running module. Instance: the answer is the running
/// instance's own copy of that cell, so a value with state (a lazy thunk that
/// its first force writes) is never written where it is published.
inline constexpr std::int64_t kLinkedValueLinked   = 1;
inline constexpr std::int64_t kLinkedValueInstance = 2;

/// The extension a module holding Delay, Force, ForceDeep or UnifyLazy must
/// require. A host enables it with Runtime::enableExtension.
inline constexpr std::string_view kLazyExtension = "ext.lazy";

/// The extension a module must require when a tail row of it may replace a
/// Stream-result frame with a Cell-result callee (TAILGEN-b): the VM then
/// returns the callee's result as a stream. It adds no row, so no opcode names
/// it; a module that relies on it lists it, and a runtime that has not enabled
/// it refuses the module by name at link, not at run time. A host enables it
/// with Runtime::enableExtension, beside kTailCallExtension.
inline constexpr std::string_view kTailCallCellResultExtension =
    "ext.tail-call.cell-result";

namespace opcode_table_detail {

// Refusal texts live here, once, because several rows share one reason.
inline constexpr std::string_view kMeshGuards =
    "Vortex mesh does not support runtime contract guards/groups";
inline constexpr std::string_view kMeshFrames =
    "Vortex mesh does not support activation-frame descriptors";
inline constexpr std::string_view kMeshClosures =
    "Vortex mesh does not support runtime closures";
inline constexpr std::string_view kMeshMaskLinks =
    "Vortex mesh does not support shape projection mutations";
inline constexpr std::string_view kMeshMaskProbe =
    "Vortex mesh does not support MaskProbe: it reads the links of the "
    "evaluating arena";
inline constexpr std::string_view kMeshCellOfInt =
    "Vortex mesh does not support CellOfInt: a cell number depends on the "
    "evaluating arena's snapshot";
inline constexpr std::string_view kMeshIntOfCell =
    "Vortex mesh does not support IntOfCell: a cell number depends on the "
    "evaluating arena's snapshot";
inline constexpr std::string_view kMeshEpochOfCell =
    "Vortex mesh does not support EpochOfCell: a release epoch depends on how "
    "the evaluating arena was built and released";
inline constexpr std::string_view kExportCellOfInt =
    "CellOfInt operand is a constant Int64 cell number that export cannot "
    "relocate";
inline constexpr std::string_view kExportEpochOfCell =
    "EpochOfCell operand is a constant Int64 cell number that export cannot "
    "relocate";
inline constexpr std::string_view kMeshApplyPath =
    "Vortex mesh does not support ApplyPath: a path handle is a cell of the "
    "evaluating session's arena and has no sealed form";
inline constexpr std::string_view kMeshShapeHolds =
    "Vortex mesh does not support ShapeHolds: a shape handle is a cell of the "
    "evaluating session's arena and has no sealed form";
inline constexpr std::string_view kMeshApplyShape =
    "Vortex mesh does not support ApplyShape: a shape handle is a cell of the "
    "evaluating session's arena and has no sealed form";
inline constexpr std::string_view kMeshShapeProject =
    "Vortex mesh does not support ShapeProject: a shape handle is a cell of "
    "the evaluating session's arena and has no sealed form";
inline constexpr std::string_view kMeshApplyLens =
    "Vortex mesh does not support ApplyLens: a held lens is a cell of the "
    "evaluating session's arena and has no sealed form";
inline constexpr std::string_view kMeshScan =
    "the scan opcodes read the cursor's open scan, which a sealed form does "
    "not "
    "carry";
inline constexpr std::string_view kMeshProjectTopology =
    "Vortex mesh does not support ProjectTopology: it mints cells on every "
    "run";

inline constexpr std::string_view kMeshLazy =
    "Vortex mesh does not support lazy values: one is a closure of the "
    "evaluating arena and has no sealed form";

inline constexpr std::string_view kMeshJumpIndirect =
    "Vortex mesh does not support JumpIndirect: a reference cell is a cell of "
    "the evaluating arena and has no sealed form";
inline constexpr std::string_view kMeshCellReference =
    "Vortex mesh does not support reference cells: a reference is a cell of "
    "the evaluating arena and has no sealed form";

// Raised to an error here so the completeness check holds whatever the
// project's warning flags are: a missing case is a compile error, not a
// warning someone can mute.
#pragma GCC diagnostic push
#pragma GCC diagnostic error "-Wswitch"

/// The row for @p kind, or nullopt for an ordinal the enum does not have.
[[nodiscard]] constexpr std::optional<OpcodeInfo>
describe(const OpcodeKind kind) noexcept {
  switch (kind) {
  case OpcodeKind::Add: // 0
    return OpcodeInfo{.kind       = OpcodeKind::Add,
                      .identifier = "Add",
                      .name       = "ADD",
                      .in         = exactly(2),
                      .out        = exactly(1),
                      // One input is VQL's scalar copy; >=2 is arithmetic.
                      .acceptedForms = {form(exactly(1), exactly(1)),
                                        form(atLeast(2), exactly(1))},
                      .meshRunnable  = true,
                      .memoizable    = true};
  case OpcodeKind::Sub: // 1
    return OpcodeInfo{.kind       = OpcodeKind::Sub,
                      .identifier = "Sub",
                      .name       = "SUB",
                      .in         = exactly(2),
                      .out        = exactly(1),
                      // One input is legacy negation; Neg is canonical.
                      .acceptedForms = {form(exactly(1), exactly(1)),
                                        form(atLeast(2), exactly(1))},
                      .meshRunnable  = true,
                      .memoizable    = true};
  case OpcodeKind::Mul: // 2
    return OpcodeInfo{.kind          = OpcodeKind::Mul,
                      .identifier    = "Mul",
                      .name          = "MUL",
                      .in            = exactly(2),
                      .out           = exactly(1),
                      .acceptedForms = {form(atLeast(2), exactly(1))},
                      .meshRunnable  = true,
                      .memoizable    = true};
  case OpcodeKind::Div: // 3
    return OpcodeInfo{.kind          = OpcodeKind::Div,
                      .identifier    = "Div",
                      .name          = "DIV",
                      .in            = exactly(2),
                      .out           = exactly(1),
                      .acceptedForms = {form(atLeast(2), exactly(1))},
                      .meshRunnable  = true,
                      .memoizable    = true};
  case OpcodeKind::DivMod: // 4
    return OpcodeInfo{.kind          = OpcodeKind::DivMod,
                      .identifier    = "DivMod",
                      .name          = "DIV_MOD",
                      .in            = exactly(2),
                      .out           = exactly(2),
                      .acceptedForms = {form(atLeast(2), exactly(2))},
                      .meshRunnable  = true,
                      .memoizable    = true};
  case OpcodeKind::Mod: // 5
    return OpcodeInfo{.kind          = OpcodeKind::Mod,
                      .identifier    = "Mod",
                      .name          = "MOD",
                      .in            = exactly(2),
                      .out           = exactly(1),
                      .acceptedForms = {form(atLeast(2), exactly(1))},
                      .meshRunnable  = true,
                      .memoizable    = true};
  case OpcodeKind::Neg: // 6
    return OpcodeInfo{.kind          = OpcodeKind::Neg,
                      .identifier    = "Neg",
                      .name          = "NEG",
                      .in            = exactly(1),
                      .out           = exactly(1),
                      .acceptedForms = {form(atLeast(1), exactly(1))},
                      .meshRunnable  = true,
                      .memoizable    = true};
  case OpcodeKind::Eq: // 7
    return OpcodeInfo{.kind          = OpcodeKind::Eq,
                      .identifier    = "Eq",
                      .name          = "EQ",
                      .in            = exactly(2),
                      .out           = exactly(1),
                      .acceptedForms = {form(atLeast(2), exactly(1))},
                      .meshRunnable  = true,
                      .memoizable    = true};
  case OpcodeKind::Neq: // 8
    return OpcodeInfo{.kind          = OpcodeKind::Neq,
                      .identifier    = "Neq",
                      .name          = "NEQ",
                      .in            = exactly(2),
                      .out           = exactly(1),
                      .acceptedForms = {form(atLeast(2), exactly(1))},
                      .meshRunnable  = true,
                      .memoizable    = true};
  case OpcodeKind::Lt: // 9
    return OpcodeInfo{.kind          = OpcodeKind::Lt,
                      .identifier    = "Lt",
                      .name          = "LT",
                      .in            = exactly(2),
                      .out           = exactly(1),
                      .acceptedForms = {form(atLeast(2), exactly(1))},
                      .meshRunnable  = true,
                      .memoizable    = true};
  case OpcodeKind::Lte: // 10
    return OpcodeInfo{.kind          = OpcodeKind::Lte,
                      .identifier    = "Lte",
                      .name          = "LTE",
                      .in            = exactly(2),
                      .out           = exactly(1),
                      .acceptedForms = {form(atLeast(2), exactly(1))},
                      .meshRunnable  = true,
                      .memoizable    = true};
  case OpcodeKind::Gt: // 11
    return OpcodeInfo{.kind          = OpcodeKind::Gt,
                      .identifier    = "Gt",
                      .name          = "GT",
                      .in            = exactly(2),
                      .out           = exactly(1),
                      .acceptedForms = {form(atLeast(2), exactly(1))},
                      .meshRunnable  = true,
                      .memoizable    = true};
  case OpcodeKind::Gte: // 12
    return OpcodeInfo{.kind          = OpcodeKind::Gte,
                      .identifier    = "Gte",
                      .name          = "GTE",
                      .in            = exactly(2),
                      .out           = exactly(1),
                      .acceptedForms = {form(atLeast(2), exactly(1))},
                      .meshRunnable  = true,
                      .memoizable    = true};
  case OpcodeKind::And: // 13
    return OpcodeInfo{.kind          = OpcodeKind::And,
                      .identifier    = "And",
                      .name          = "AND",
                      .in            = exactly(2),
                      .out           = exactly(1),
                      .acceptedForms = {form(atLeast(2), exactly(1))},
                      .meshRunnable  = true,
                      .memoizable    = true};
  case OpcodeKind::Or: // 14
    return OpcodeInfo{.kind          = OpcodeKind::Or,
                      .identifier    = "Or",
                      .name          = "OR",
                      .in            = exactly(2),
                      .out           = exactly(1),
                      .acceptedForms = {form(atLeast(2), exactly(1))},
                      .meshRunnable  = true,
                      .memoizable    = true};
  case OpcodeKind::Not: // 15
    return OpcodeInfo{.kind          = OpcodeKind::Not,
                      .identifier    = "Not",
                      .name          = "NOT",
                      .in            = exactly(1),
                      .out           = exactly(1),
                      .acceptedForms = {form(atLeast(1), exactly(1))},
                      .meshRunnable  = true,
                      .memoizable    = true};
  case OpcodeKind::Link: // 16
    return OpcodeInfo{.kind       = OpcodeKind::Link,
                      .identifier = "Link",
                      .name       = "LINK",
                      .in         = exactly(4),
                      .out        = exactly(1),
                      // 3 reads; >=4 writes. VQL emits both and can discard
                      // a write's result, so a write accepts zero outputs.
                      .acceptedForms      = {form(exactly(3), exactly(1)),
                                             form(atLeast(4), atMost(1))},
                      .meshRunnable       = true,
                      .outputPublication  = OutputPublication::Reference,
                      .publishesReference = true,
                      .sourceMutatingFrom = 4,
                      .dimensionOperands  = {1}};
  case OpcodeKind::Break: // 17
    return OpcodeInfo{.kind               = OpcodeKind::Break,
                      .identifier         = "Break",
                      .name               = "BREAK",
                      .in                 = exactly(3),
                      .out                = exactly(1),
                      .acceptedForms      = {form(atLeast(3), atLeast(0))},
                      .meshRunnable       = true,
                      .outputPublication  = OutputPublication::Reference,
                      .publishesReference = true,
                      .sourceMutatingFrom = 3,
                      .dimensionOperands  = {1}};
  case OpcodeKind::New: // 18
    return OpcodeInfo{.kind       = OpcodeKind::New,
                      .identifier = "New",
                      .name       = "NEW",
                      .in         = exactly(4),
                      .out        = exactly(1),
                      // Three inputs with no output mint a fresh cell. With an
                      // output, that cell is pre-bound: New links it at the
                      // subject instead of minting. Four inputs additionally
                      // select append when operand 3 is true.
                      .acceptedForms      = {form(atLeast(3), atMost(1))},
                      .meshRunnable       = true,
                      .outputPublication  = OutputPublication::Structural,
                      .sourceMutatingFrom = 3,
                      .dimensionOperands  = {1}};
  case OpcodeKind::Value: // 19
    return OpcodeInfo{.kind       = OpcodeKind::Value,
                      .identifier = "Value",
                      .name       = "VALUE",
                      .in         = exactly(4),
                      .out        = exactly(1),
                      // Whole read, offset read, slice read, replacement.
                      // VQL's replacement write can discard its result.
                      .acceptedForms      = {form(exactly(1), exactly(1)),
                                             form(exactly(2), exactly(1)),
                                             form(exactly(3), exactly(1)),
                                             form(atLeast(4), atMost(1))},
                      .meshRunnable       = true,
                      .outputPublication  = OutputPublication::Reference,
                      .publishesReference = true,
                      .sourceMutatingFrom = 4};
  case OpcodeKind::Splice: // 20
    return OpcodeInfo{.kind       = OpcodeKind::Splice,
                      .identifier = "Splice",
                      .name       = "SPLICE",
                      .in         = exactly(4),
                      .out        = exactly(1),
                      // Mutation groups and P15 splice tests discard the
                      // write's result.
                      .acceptedForms      = {form(atLeast(4), atLeast(0))},
                      .meshRunnable       = true,
                      .sourceMutatingFrom = 4};
  case OpcodeKind::Clone: // 21
    return OpcodeInfo{.kind               = OpcodeKind::Clone,
                      .identifier         = "Clone",
                      .name               = "CLONE",
                      .in                 = exactly(1),
                      .out                = exactly(1),
                      .acceptedForms      = {form(atLeast(1), atMost(1))},
                      .meshRunnable       = true,
                      .outputPublication  = OutputPublication::Structural,
                      .sourceMutatingFrom = 1};
  case OpcodeKind::Jump: // 22
    return OpcodeInfo{.kind          = OpcodeKind::Jump,
                      .identifier    = "Jump",
                      .name          = "JUMP",
                      .in            = exactly(1),
                      .out           = exactly(0),
                      .acceptedForms = {form(atLeast(1), exactly(0))},
                      .meshRunnable  = true,
                      .controlTarget =
                          ControlTarget{.operand = 0, .transfers = true}};
  case OpcodeKind::Branch: // 23
    return OpcodeInfo{.kind          = OpcodeKind::Branch,
                      .identifier    = "Branch",
                      .name          = "BRANCH",
                      .in            = exactly(2),
                      .out           = exactly(0),
                      .acceptedForms = {form(atLeast(2), exactly(0))},
                      .meshRunnable  = true,
                      .controlTarget =
                          ControlTarget{.operand = 1, .transfers = true}};
  case OpcodeKind::Call: // 24
    return OpcodeInfo{.kind          = OpcodeKind::Call,
                      .identifier    = "Call",
                      .name          = "CALL",
                      .in            = exactly(1),
                      .out           = exactly(0),
                      .acceptedForms = {form(atLeast(1), exactly(0))},
                      .meshRunnable  = true,
                      .controlTarget =
                          ControlTarget{.operand = 0, .transfers = true}};
  case OpcodeKind::Return: // 25
    return OpcodeInfo{.kind          = OpcodeKind::Return,
                      .identifier    = "Return",
                      .name          = "RETURN",
                      .in            = exactly(0),
                      .out           = exactly(0),
                      .acceptedForms = {form(atLeast(0), exactly(0))},
                      .meshRunnable  = true};
  case OpcodeKind::Halt: // 26
    // A terminal marker, not a result port: compilers report their results
    // through CompilationResult::resultSlots. There is no operand wing.
    return OpcodeInfo{.kind         = OpcodeKind::Halt,
                      .identifier   = "Halt",
                      .name         = "HALT",
                      .in           = exactly(0),
                      .out          = exactly(0),
                      .meshRunnable = true};
  case OpcodeKind::Nop: // 27
    return OpcodeInfo{.kind       = OpcodeKind::Nop,
                      .identifier = "Nop",
                      .name       = "NOP",
                      .in         = exactly(0),
                      .out        = exactly(0),
                      // The stdlib mints routine and acknowledgement shells as
                      // Nops with arbitrary operand and result wings; the
                      // executor ignores both. Keep those execution forms.
                      .acceptedForms = {form(atLeast(0), atLeast(0))},
                      .meshRunnable  = true};
  case OpcodeKind::Bind: // 28
    return OpcodeInfo{
        .kind       = OpcodeKind::Bind,
        .identifier = "Bind",
        .name       = "BIND",
        .in         = exactly(2),
        .out        = exactly(1),
        // VQL's `let` emits a one-input declaration when the source is absent.
        // A third input that is true binds a variable of the whole program: it
        // outlives the calls it is bound inside, where another is the call's.
        .acceptedForms = {form(exactly(1), atLeast(0)),
                          form(atLeast(2), atMost(1))},
        .meshRunnable  = true};
  case OpcodeKind::Resolve: // 29
    return OpcodeInfo{.kind          = OpcodeKind::Resolve,
                      .identifier    = "Resolve",
                      .name          = "RESOLVE",
                      .in            = exactly(1),
                      .out           = exactly(1),
                      .acceptedForms = {form(atLeast(1), exactly(1))},
                      .meshRunnable  = true};
  case OpcodeKind::Assert: // 30
    return OpcodeInfo{.kind          = OpcodeKind::Assert,
                      .identifier    = "Assert",
                      .name          = "ASSERT",
                      .in            = exactly(1),
                      .out           = exactly(0),
                      .acceptedForms = {form(between(1, 2), exactly(0))},
                      .executorChecksOperands = true,
                      .meshRunnable           = true};
  case OpcodeKind::Abs: // 31
    return OpcodeInfo{.kind          = OpcodeKind::Abs,
                      .identifier    = "Abs",
                      .name          = "ABS",
                      .in            = exactly(1),
                      .out           = exactly(1),
                      .acceptedForms = {form(atLeast(1), exactly(1))},
                      .meshRunnable  = true,
                      .memoizable    = true};
  case OpcodeKind::Min: // 32
    return OpcodeInfo{.kind          = OpcodeKind::Min,
                      .identifier    = "Min",
                      .name          = "MIN",
                      .in            = exactly(2),
                      .out           = exactly(1),
                      .acceptedForms = {form(atLeast(2), exactly(1))},
                      .meshRunnable  = true,
                      .memoizable    = true};
  case OpcodeKind::Max: // 33
    return OpcodeInfo{.kind          = OpcodeKind::Max,
                      .identifier    = "Max",
                      .name          = "MAX",
                      .in            = exactly(2),
                      .out           = exactly(1),
                      .acceptedForms = {form(atLeast(2), exactly(1))},
                      .meshRunnable  = true,
                      .memoizable    = true};
  case OpcodeKind::Clamp: // 34
    return OpcodeInfo{.kind          = OpcodeKind::Clamp,
                      .identifier    = "Clamp",
                      .name          = "CLAMP",
                      .in            = exactly(3),
                      .out           = exactly(1),
                      .acceptedForms = {form(atLeast(3), exactly(1))},
                      .meshRunnable  = true,
                      .memoizable    = true};
  case OpcodeKind::Trim: // 35
    return OpcodeInfo{.kind          = OpcodeKind::Trim,
                      .identifier    = "Trim",
                      .name          = "TRIM",
                      .in            = exactly(1),
                      .out           = exactly(1),
                      .acceptedForms = {form(atLeast(1), exactly(1))},
                      .meshRunnable  = true,
                      .memoizable    = true};
  case OpcodeKind::ToLower: // 36
    return OpcodeInfo{.kind          = OpcodeKind::ToLower,
                      .identifier    = "ToLower",
                      .name          = "TO_LOWER",
                      .in            = exactly(1),
                      .out           = exactly(1),
                      .acceptedForms = {form(atLeast(1), exactly(1))},
                      .meshRunnable  = true,
                      .memoizable    = true};
  case OpcodeKind::ToUpper: // 37
    return OpcodeInfo{.kind          = OpcodeKind::ToUpper,
                      .identifier    = "ToUpper",
                      .name          = "TO_UPPER",
                      .in            = exactly(1),
                      .out           = exactly(1),
                      .acceptedForms = {form(atLeast(1), exactly(1))},
                      .meshRunnable  = true,
                      .memoizable    = true};
  case OpcodeKind::Unify: // 38
    return OpcodeInfo{.kind          = OpcodeKind::Unify,
                      .identifier    = "Unify",
                      .name          = "UNIFY",
                      .in            = exactly(2),
                      .out           = exactly(1),
                      .acceptedForms = {form(atLeast(2), atLeast(0))},
                      .meshRunnable  = true};
  case OpcodeKind::IsVar: // 39
    return OpcodeInfo{.kind          = OpcodeKind::IsVar,
                      .identifier    = "IsVar",
                      .name          = "IS_VAR",
                      .in            = exactly(1),
                      .out           = exactly(1),
                      .acceptedForms = {form(atLeast(1), exactly(1))},
                      .meshRunnable  = true};
  case OpcodeKind::MakeVar: // 40
    return OpcodeInfo{.kind               = OpcodeKind::MakeVar,
                      .identifier         = "MakeVar",
                      .name               = "MAKE_VAR",
                      .in                 = exactly(0),
                      .out                = exactly(1),
                      .acceptedForms      = {form(atLeast(0), exactly(1))},
                      .meshRunnable       = true,
                      .outputPublication  = OutputPublication::Reference,
                      .publishesReference = true};
  case OpcodeKind::MakeTerm: // 41
    return OpcodeInfo{.kind       = OpcodeKind::MakeTerm,
                      .identifier = "MakeTerm",
                      .name       = "MAKE_TERM",
                      .in         = exactly(2),
                      .out        = exactly(1),
                      // A functor alone is the atom form VLACE and the logic
                      // compiler emit. VAgent's canonical term is functor+arg.
                      .acceptedForms      = {form(atLeast(1), exactly(1))},
                      .meshRunnable       = true,
                      .outputPublication  = OutputPublication::Reference,
                      .publishesReference = true};
  case OpcodeKind::Deref: // 42
    return OpcodeInfo{.kind               = OpcodeKind::Deref,
                      .identifier         = "Deref",
                      .name               = "DEREF",
                      .in                 = exactly(1),
                      .out                = exactly(1),
                      .acceptedForms      = {form(atLeast(1), exactly(1))},
                      .meshRunnable       = true,
                      .outputPublication  = OutputPublication::Reference,
                      .publishesReference = true};
  case OpcodeKind::Choice: // 43
    return OpcodeInfo{.kind         = OpcodeKind::Choice,
                      .identifier   = "Choice",
                      .name         = "CHOICE",
                      .in           = exactly(1),
                      .out          = exactly(0),
                      .meshRunnable = true,
                      .controlTarget =
                          ControlTarget{.operand = 0, .transfers = false}};
  case OpcodeKind::Fail: // 44
    return OpcodeInfo{.kind          = OpcodeKind::Fail,
                      .identifier    = "Fail",
                      .name          = "FAIL",
                      .in            = exactly(0),
                      .out           = exactly(0),
                      .acceptedForms = {form(atLeast(0), exactly(0))},
                      .meshRunnable  = true};
  case OpcodeKind::Cut: // 45
    return OpcodeInfo{.kind       = OpcodeKind::Cut,
                      .identifier = "Cut",
                      .name       = "CUT",
                      .in         = exactly(1),
                      .out        = exactly(0),
                      // The barrier is required: a defaulted 0 would pop an
                      // enclosing scope's choice points (module ABI §7.5).
                      // Listed so the VM's central check refuses other forms.
                      .acceptedForms = {form(exactly(1), exactly(0))},
                      .meshRunnable  = true};
  case OpcodeKind::ChoiceDepth: // 46
    return OpcodeInfo{.kind          = OpcodeKind::ChoiceDepth,
                      .identifier    = "ChoiceDepth",
                      .name          = "CHOICE_DEPTH",
                      .in            = exactly(0),
                      .out           = exactly(1),
                      .acceptedForms = {form(atLeast(0), exactly(1))}};
  case OpcodeKind::MatchContract: // 47
    return OpcodeInfo{.kind                 = OpcodeKind::MatchContract,
                      .identifier           = "MatchContract",
                      .name                 = "MATCH_CONTRACT",
                      .in                   = atLeast(2),
                      .out                  = atLeast(1),
                      .family               = Family::Contract,
                      .meshRunnable         = true,
                      .outputPublication    = OutputPublication::Executor,
                      .typedRegisterCarrier = true,
                      // The executor VQL installs: a sandbox lists it or
                      // refuses the row (ext.sandbox, PR-26).
                      .requiresService = "vql.contract-executor"};
  case OpcodeKind::RequireContract: // 48
    return OpcodeInfo{.kind                 = OpcodeKind::RequireContract,
                      .identifier           = "RequireContract",
                      .name                 = "REQUIRE_CONTRACT",
                      .in                   = atLeast(3),
                      .out                  = exactly(0),
                      .family               = Family::Contract,
                      .meshRunnable         = true,
                      .outputPublication    = OutputPublication::Executor,
                      .typedRegisterCarrier = true,
                      .requiresService      = "vql.contract-executor"};
  case OpcodeKind::CopyCellRefs: // 49
    return OpcodeInfo{.kind                    = OpcodeKind::CopyCellRefs,
                      .identifier              = "CopyCellRefs",
                      .name                    = "COPY_CELL_REFS",
                      .in                      = atLeast(0),
                      .out                     = atLeast(0),
                      .meshRunnable            = true,
                      .outputPublication       = OutputPublication::Reference,
                      .publishesReference      = true,
                      .preservesTypedRegisters = true,
                      .typedRegisterCarrier    = true};
  case OpcodeKind::ClearCellRefs: // 50
    return OpcodeInfo{.kind                    = OpcodeKind::ClearCellRefs,
                      .identifier              = "ClearCellRefs",
                      .name                    = "CLEAR_CELL_REFS",
                      .in                      = atLeast(0),
                      .out                     = atLeast(0),
                      .meshRunnable            = true,
                      .outputPublication       = OutputPublication::Reference,
                      .publishesReference      = true,
                      .preservesTypedRegisters = true,
                      .typedRegisterCarrier    = true};
  case OpcodeKind::BranchFalseCell: // 51
    return OpcodeInfo{.kind         = OpcodeKind::BranchFalseCell,
                      .identifier   = "BranchFalseCell",
                      .name         = "BRANCH_FALSE_CELL",
                      .in           = exactly(2),
                      .out          = exactly(0),
                      .meshRunnable = true,
                      .controlTarget =
                          ControlTarget{.operand = 1, .transfers = true}};
  case OpcodeKind::StreamClear: // 52
    return OpcodeInfo{.kind       = OpcodeKind::StreamClear,
                      .identifier = "StreamClear",
                      .name       = "STREAM_CLEAR",
                      .in         = exactly(0),
                      .out        = exactly(1),
                      .stream     = true};
  case OpcodeKind::StreamAppend: // 53
    return OpcodeInfo{.kind       = OpcodeKind::StreamAppend,
                      .identifier = "StreamAppend",
                      .name       = "STREAM_APPEND",
                      .in         = atLeast(0),
                      .out        = exactly(1),
                      .stream     = true};
  case OpcodeKind::StreamBegin: // 54
    return OpcodeInfo{.kind       = OpcodeKind::StreamBegin,
                      .identifier = "StreamBegin",
                      .name       = "STREAM_BEGIN",
                      .in         = atLeast(0),
                      .out        = exactly(1),
                      .stream     = true};
  case OpcodeKind::RankBegin: // 55
    return OpcodeInfo{.kind              = OpcodeKind::RankBegin,
                      .identifier        = "RankBegin",
                      .name              = "RANK_BEGIN",
                      .in                = exactly(3),
                      .out               = exactly(1),
                      .stream            = true,
                      .dimensionOperands = {1}};
  case OpcodeKind::IteratorNext: // 56
    return OpcodeInfo{.kind       = OpcodeKind::IteratorNext,
                      .identifier = "IteratorNext",
                      .name       = "ITERATOR_NEXT",
                      .in         = exactly(1),
                      .out        = exactly(2),
                      .stream     = true};
  case OpcodeKind::StreamReverseBegin: // 57
    return OpcodeInfo{.kind       = OpcodeKind::StreamReverseBegin,
                      .identifier = "StreamReverseBegin",
                      .name       = "STREAM_REVERSE_BEGIN",
                      .in         = atLeast(0),
                      .out        = exactly(1),
                      .stream     = true};
  case OpcodeKind::VqlCompare: // 58
    return OpcodeInfo{.kind               = OpcodeKind::VqlCompare,
                      .identifier         = "VqlCompare",
                      .name               = "VQL_COMPARE",
                      .in                 = exactly(3),
                      .out                = exactly(1),
                      .meshRunnable       = true,
                      .rawOperandSnapshot = true};
  case OpcodeKind::ResumeInit: // 59
    return OpcodeInfo{.kind              = OpcodeKind::ResumeInit,
                      .identifier        = "ResumeInit",
                      .name              = "RESUME_INIT",
                      .in                = exactly(1),
                      .out               = exactly(1),
                      .family            = Family::Resume,
                      .outputPublication = OutputPublication::Executor};
  case OpcodeKind::ResumeSet: // 60
    return OpcodeInfo{.kind              = OpcodeKind::ResumeSet,
                      .identifier        = "ResumeSet",
                      .name              = "RESUME_SET",
                      .in                = exactly(2),
                      .out               = exactly(0),
                      .family            = Family::Resume,
                      .outputPublication = OutputPublication::Executor};
  case OpcodeKind::ProbeLink: // 61
    return OpcodeInfo{.kind               = OpcodeKind::ProbeLink,
                      .identifier         = "ProbeLink",
                      .name               = "PROBE_LINK",
                      .in                 = exactly(3),
                      .out                = exactly(1),
                      .family             = Family::Probe,
                      .meshRunnable       = true,
                      .outputPublication  = OutputPublication::Reference,
                      .publishesReference = true,
                      .transactionalProbe = true,
                      .dimensionOperands  = {1}};
  case OpcodeKind::InvokeFrame: // 62
    return OpcodeInfo{.kind           = OpcodeKind::InvokeFrame,
                      .identifier     = "InvokeFrame",
                      .name           = "INVOKE_FRAME",
                      .in             = atLeast(1),
                      .out            = atLeast(0),
                      .family         = Family::Frame,
                      .frameCondition = true,
                      .meshRefusal    = kMeshFrames};
  case OpcodeKind::ReturnFrame: // 63
    return OpcodeInfo{.kind           = OpcodeKind::ReturnFrame,
                      .identifier     = "ReturnFrame",
                      .name           = "RETURN_FRAME",
                      .in             = atLeast(1),
                      .out            = atLeast(0),
                      .family         = Family::Frame,
                      .frameCondition = true,
                      .meshRefusal    = kMeshFrames};
  case OpcodeKind::ScalarToText: // 64
    return OpcodeInfo{.kind         = OpcodeKind::ScalarToText,
                      .identifier   = "ScalarToText",
                      .name         = "SCALAR_TO_TEXT",
                      .in           = exactly(1),
                      .out          = exactly(1),
                      .family       = Family::ScalarLeaf,
                      .meshRunnable = true};
  case OpcodeKind::VqlAdd: // 65
    return OpcodeInfo{.kind         = OpcodeKind::VqlAdd,
                      .identifier   = "VqlAdd",
                      .name         = "VQL_ADD",
                      .in           = exactly(2),
                      .out          = exactly(1),
                      .family       = Family::ScalarLeaf,
                      .meshRunnable = true};
  case OpcodeKind::BoxScalar: // 66
    return OpcodeInfo{.kind               = OpcodeKind::BoxScalar,
                      .identifier         = "BoxScalar",
                      .name               = "BOX_SCALAR",
                      .in                 = exactly(1),
                      .out                = exactly(1),
                      .family             = Family::ScalarLeaf,
                      .meshRunnable       = true,
                      .outputPublication  = OutputPublication::AtomicReference,
                      .publishesReference = true};
  case OpcodeKind::ScopedChoice: // 67
    return OpcodeInfo{.kind               = OpcodeKind::ScopedChoice,
                      .identifier         = "ScopedChoice",
                      .name               = "SCOPED_CHOICE",
                      .in                 = exactly(1),
                      .out                = exactly(0),
                      .rawOperandSnapshot = true,
                      .controlTarget =
                          ControlTarget{.operand = 0, .transfers = false}};
  case OpcodeKind::ProbeNamedLink: // 68
    return OpcodeInfo{.kind               = OpcodeKind::ProbeNamedLink,
                      .identifier         = "ProbeNamedLink",
                      .name               = "PROBE_NAMED_LINK",
                      .in                 = exactly(3),
                      .out                = exactly(1),
                      .family             = Family::Probe,
                      .outputPublication  = OutputPublication::Executor,
                      .transactionalProbe = true};
  case OpcodeKind::PushGuard: // 69
    return OpcodeInfo{.kind        = OpcodeKind::PushGuard,
                      .identifier  = "PushGuard",
                      .name        = "PUSH_GUARD",
                      .in          = atLeast(2),
                      .out         = exactly(1),
                      .family      = Family::Guard,
                      .meshRefusal = kMeshGuards};
  case OpcodeKind::PopGuard: // 70
    return OpcodeInfo{.kind        = OpcodeKind::PopGuard,
                      .identifier  = "PopGuard",
                      .name        = "POP_GUARD",
                      .in          = exactly(1),
                      .out         = exactly(0),
                      .family      = Family::Guard,
                      .meshRefusal = kMeshGuards};
  case OpcodeKind::CheckGuards: // 71
    return OpcodeInfo{.kind        = OpcodeKind::CheckGuards,
                      .identifier  = "CheckGuards",
                      .name        = "CHECK_GUARDS",
                      .in          = exactly(0),
                      .out         = exactly(0),
                      .family      = Family::Guard,
                      .meshRefusal = kMeshGuards};
  case OpcodeKind::OpenGuardScope: // 72
    return OpcodeInfo{.kind        = OpcodeKind::OpenGuardScope,
                      .identifier  = "OpenGuardScope",
                      .name        = "OPEN_GUARD_SCOPE",
                      .in          = exactly(0),
                      .out         = exactly(1),
                      .family      = Family::Scope,
                      .meshRefusal = kMeshGuards};
  case OpcodeKind::CloseGuardScope: // 73
    return OpcodeInfo{.kind        = OpcodeKind::CloseGuardScope,
                      .identifier  = "CloseGuardScope",
                      .name        = "CLOSE_GUARD_SCOPE",
                      .in          = exactly(1),
                      .out         = exactly(0),
                      .family      = Family::Scope,
                      .meshRefusal = kMeshGuards};
  case OpcodeKind::BeginMutationGroup: // 74
    return OpcodeInfo{.kind        = OpcodeKind::BeginMutationGroup,
                      .identifier  = "BeginMutationGroup",
                      .name        = "BEGIN_MUTATION_GROUP",
                      .in          = exactly(0),
                      .out         = exactly(1),
                      .family      = Family::Scope,
                      .meshRefusal = kMeshGuards};
  case OpcodeKind::EndMutationGroup: // 75
    return OpcodeInfo{.kind        = OpcodeKind::EndMutationGroup,
                      .identifier  = "EndMutationGroup",
                      .name        = "END_MUTATION_GROUP",
                      .in          = exactly(1),
                      .out         = exactly(0),
                      .family      = Family::Scope,
                      .meshRefusal = kMeshGuards};
  case OpcodeKind::MaskLinks: // 76
    return OpcodeInfo{.kind                  = OpcodeKind::MaskLinks,
                      .identifier            = "MaskLinks",
                      .name                  = "MASK_LINKS",
                      .in                    = pairsAfter(2),
                      .out                   = exactly(0),
                      .family                = Family::Probe,
                      .outputPublication     = OutputPublication::Executor,
                      .sourceMutatingFrom    = 0,
                      .meshRefusal           = kMeshMaskLinks,
                      .groupDimensionOperand = 0};
  case OpcodeKind::CreateClosure: // 77
    return OpcodeInfo{.kind        = OpcodeKind::CreateClosure,
                      .identifier  = "CreateClosure",
                      .name        = "CREATE_CLOSURE",
                      .in          = atLeast(1),
                      .out         = exactly(1),
                      .family      = Family::Closure,
                      .meshRefusal = kMeshClosures};
  case OpcodeKind::ApplyClosure: // 78
    return OpcodeInfo{.kind        = OpcodeKind::ApplyClosure,
                      .identifier  = "ApplyClosure",
                      .name        = "APPLY_CLOSURE",
                      .in          = atLeast(0),
                      .out         = atLeast(0),
                      .family      = Family::Closure,
                      .meshRefusal = kMeshClosures};
  case OpcodeKind::RestoreBindings: // 79
    return OpcodeInfo{.kind        = OpcodeKind::RestoreBindings,
                      .identifier  = "RestoreBindings",
                      .name        = "RESTORE_BINDINGS",
                      .in          = atLeast(0),
                      .out         = atLeast(0),
                      .family      = Family::Closure,
                      .meshRefusal = kMeshClosures};
  case OpcodeKind::CurrentTimestamp: // 80
    return OpcodeInfo{.kind       = OpcodeKind::CurrentTimestamp,
                      .identifier = "CurrentTimestamp",
                      .name       = "CURRENT_TIMESTAMP",
                      .in         = exactly(0),
                      .out        = exactly(1),
                      // The clock is a scalar leaf, so its family
                      // keeps it out of conditions and pipelines; unlike the
                      // other leaves it also reads the wall clock.
                      .family             = Family::ScalarLeaf,
                      .readsHostState     = true,
                      .outputPublication  = OutputPublication::AtomicReference,
                      .publishesReference = true};
  case OpcodeKind::Linked: // 81
    return OpcodeInfo{.kind       = OpcodeKind::Linked,
                      .identifier = "Linked",
                      .name       = "LINKED",
                      // Canonical: subject, dimension, direction, follow,
                      // optionally followed by one (dimension, direction)
                      // filter pair. Bounded so 8 is not admitted.
                      .in  = boundedPairsAfter(4, 1),
                      .out = exactly(1),
                      // The VM also executes the legacy 3-input form and
                      // tolerates a tail. The tail's meaning depends on the
                      // form: 5 has no filter, 6+ use the first filter pair.
                      .acceptedForms =
                          accepted(form(exactly(3), exactly(1), {1}),
                                   form(exactly(4), exactly(1), {1}),
                                   form(exactly(5), exactly(1), {1}),
                                   form(atLeast(6), exactly(1), {1, 4})),
                      .meshRunnable      = true,
                      .outputPublication = OutputPublication::Structural,
                      .dimensionOperands = {1, 4}};
  case OpcodeKind::Find: // 82
    return OpcodeInfo{.kind          = OpcodeKind::Find,
                      .identifier    = "Find",
                      .name          = "FIND",
                      .in            = exactly(2),
                      .out           = exactly(1),
                      .acceptedForms = {form(atLeast(2), exactly(1))},
                      .meshRunnable  = true};
  case OpcodeKind::FieldSet: // 83
    return OpcodeInfo{.kind               = OpcodeKind::FieldSet,
                      .identifier         = "FieldSet",
                      .name               = "FIELD_SET",
                      .in                 = exactly(3),
                      .out                = exactly(1),
                      .acceptedForms      = {form(atLeast(3), exactly(1))},
                      .meshRunnable       = true,
                      .sourceMutatingFrom = 3};
  case OpcodeKind::RunCall: // 84
    return OpcodeInfo{.kind          = OpcodeKind::RunCall,
                      .identifier    = "RunCall",
                      .name          = "RUN_CALL",
                      .in            = exactly(4),
                      .out           = exactly(0),
                      .acceptedForms = {form(atLeast(4), exactly(0))},
                      .meshRunnable  = true,
                      .controlTarget =
                          ControlTarget{.operand = 2, .transfers = true},
                      .headOperand       = 0,
                      .dimensionOperands = {1}};
  case OpcodeKind::RunResume: // 85
    return OpcodeInfo{.kind          = OpcodeKind::RunResume,
                      .identifier    = "RunResume",
                      .name          = "RUN_RESUME",
                      .in            = exactly(2),
                      .out           = exactly(1),
                      .acceptedForms = {form(atLeast(2), exactly(1))},
                      .meshRunnable  = true,
                      .controlTarget =
                          ControlTarget{.operand = 1, .transfers = true},
                      .headOperand = 0};
  case OpcodeKind::RelationNext: // 86
    return OpcodeInfo{.kind               = OpcodeKind::RelationNext,
                      .identifier         = "RelationNext",
                      .name               = "RELATION_NEXT",
                      .in                 = atLeast(3),
                      .out                = atLeast(3),
                      .readsHostState     = true,
                      .outputPublication  = OutputPublication::Executor,
                      .rawOperandSnapshot = true};
  case OpcodeKind::DimByName: // 87
    return OpcodeInfo{.kind               = OpcodeKind::DimByName,
                      .identifier         = "DimByName",
                      .name               = "DIM_BY_NAME",
                      .in                 = exactly(2),
                      .out                = exactly(1),
                      .readsHostState     = true,
                      .outputPublication  = OutputPublication::Reference,
                      .publishesReference = true};
  case OpcodeKind::Hypertime: // 88
    return OpcodeInfo{.kind           = OpcodeKind::Hypertime,
                      .identifier     = "Hypertime",
                      .name           = "HYPERTIME",
                      .in             = exactly(0),
                      .out            = exactly(1),
                      .readsHostState = true};
  case OpcodeKind::Pow: // 89
    return OpcodeInfo{.kind         = OpcodeKind::Pow,
                      .identifier   = "Pow",
                      .name         = "POW",
                      .in           = exactly(2),
                      .out          = exactly(1),
                      .meshRunnable = true,
                      .memoizable   = true};
  case OpcodeKind::SameCell: // 90
    return OpcodeInfo{.kind         = OpcodeKind::SameCell,
                      .identifier   = "SameCell",
                      .name         = "SAME_CELL",
                      .in           = exactly(2),
                      .out          = exactly(1),
                      .meshRunnable = true};
  case OpcodeKind::PinHistorical: // 91
    return OpcodeInfo{.kind       = OpcodeKind::PinHistorical,
                      .identifier = "PinHistorical",
                      .name       = "PIN_HISTORICAL",
                      .in         = atLeast(2),
                      .out        = exactly(1),
                      .stream     = true};
  case OpcodeKind::CheckClosureCall: // 92
    return OpcodeInfo{.kind        = OpcodeKind::CheckClosureCall,
                      .identifier  = "CheckClosureCall",
                      .name        = "CHECK_CLOSURE_CALL",
                      .in          = atLeast(3),
                      .out         = exactly(1),
                      .family      = Family::Closure,
                      .meshRefusal = kMeshClosures};
  case OpcodeKind::GroupBegin: // 93
    return OpcodeInfo{.kind           = OpcodeKind::GroupBegin,
                      .identifier     = "GroupBegin",
                      .name           = "GROUP_BEGIN",
                      .in             = exactly(1),
                      .out            = exactly(1),
                      .stream         = true,
                      .frameCondition = true,
                      .meshRefusal    = kMeshFrames};
  case OpcodeKind::GroupNext: // 94
    return OpcodeInfo{.kind           = OpcodeKind::GroupNext,
                      .identifier     = "GroupNext",
                      .name           = "GROUP_NEXT",
                      .in             = exactly(1),
                      .out            = exactly(2),
                      .stream         = true,
                      .frameCondition = true,
                      .meshRefusal    = kMeshFrames};
  case OpcodeKind::ProjectTopology: // 95
    return OpcodeInfo{.kind                  = OpcodeKind::ProjectTopology,
                      .identifier            = "ProjectTopology",
                      .name                  = "PROJECT_TOPOLOGY",
                      .in                    = pairsAfter(3),
                      .out                   = exactly(1),
                      .stream                = true,
                      .meshRefusal           = kMeshProjectTopology,
                      .groupDimensionOperand = 0};
  case OpcodeKind::MaskProbe: // 96
    return OpcodeInfo{.kind                  = OpcodeKind::MaskProbe,
                      .identifier            = "MaskProbe",
                      .name                  = "MASK_PROBE",
                      .in                    = pairsAfter(2),
                      .out                   = exactly(1),
                      .family                = Family::Probe,
                      .meshRefusal           = kMeshMaskProbe,
                      .groupDimensionOperand = 0};
  case OpcodeKind::CellOfInt: // 97
    return OpcodeInfo{.kind               = OpcodeKind::CellOfInt,
                      .identifier         = "CellOfInt",
                      .name               = "CELL_OF_INT",
                      .in                 = exactly(1),
                      .out                = exactly(1),
                      .readsHostState     = true,
                      .outputPublication  = OutputPublication::Reference,
                      .publishesReference = true,
                      .rawOperandSnapshot = true,
                      .meshRefusal        = kMeshCellOfInt,
                      .computedOperand    = 0,
                      .exportRefusal      = kExportCellOfInt};
  case OpcodeKind::IntOfCell: // 98
    return OpcodeInfo{.kind               = OpcodeKind::IntOfCell,
                      .identifier         = "IntOfCell",
                      .name               = "INT_OF_CELL",
                      .in                 = exactly(1),
                      .out                = exactly(1),
                      .readsHostState     = true,
                      .rawOperandSnapshot = true,
                      .meshRefusal        = kMeshIntOfCell};
  case OpcodeKind::EpochOfCell: // 99
    return OpcodeInfo{.kind               = OpcodeKind::EpochOfCell,
                      .identifier         = "EpochOfCell",
                      .name               = "EPOCH_OF_CELL",
                      .in                 = exactly(1),
                      .out                = exactly(1),
                      .readsHostState     = true,
                      .rawOperandSnapshot = true,
                      .meshRefusal        = kMeshEpochOfCell,
                      .computedOperand    = 0,
                      .exportRefusal      = kExportEpochOfCell};
  case OpcodeKind::ApplyPath: // 100
    return OpcodeInfo{.kind       = OpcodeKind::ApplyPath,
                      .identifier = "ApplyPath",
                      .name       = "APPLY_PATH",
                      .in         = exactly(3),
                      .out        = exactly(1),
                      // Without its ceilings it is held to the VM's own.
                      .acceptedForms  = {form(exactly(2), exactly(1)),
                                         form(exactly(3), exactly(1))},
                      .stream         = true,
                      .readsHostState = true,
                      .meshRefusal    = kMeshApplyPath,
                      .handleOperand  = 1};
  case OpcodeKind::ShapeHolds: // 101
    return OpcodeInfo{.kind       = OpcodeKind::ShapeHolds,
                      .identifier = "ShapeHolds",
                      .name       = "SHAPE_HOLDS",
                      .in         = exactly(5),
                      .out        = exactly(1),
                      // Without its ceilings it is held to the VM's own.
                      .acceptedForms      = {form(exactly(2), exactly(1)),
                                             form(exactly(5), exactly(1))},
                      .readsHostState     = true,
                      .rawOperandSnapshot = true,
                      .meshRefusal        = kMeshShapeHolds,
                      .handleOperand      = 1};
  case OpcodeKind::ApplyShape: // 102
    return OpcodeInfo{.kind       = OpcodeKind::ApplyShape,
                      .identifier = "ApplyShape",
                      .name       = "APPLY_SHAPE",
                      .in         = exactly(5),
                      .out        = exactly(1),
                      // Without its ceilings it is held to the VM's own.
                      .acceptedForms      = {form(exactly(2), exactly(1)),
                                             form(exactly(5), exactly(1))},
                      .stream             = true,
                      .readsHostState     = true,
                      .sourceMutatingFrom = 0,
                      .meshRefusal        = kMeshApplyShape,
                      .handleOperand      = 1};
  case OpcodeKind::ShapeProject: // 103
    return OpcodeInfo{.kind       = OpcodeKind::ShapeProject,
                      .identifier = "ShapeProject",
                      .name       = "SHAPE_PROJECT",
                      .in         = exactly(5),
                      .out        = exactly(1),
                      // Without its ceilings it is held to the VM's own.
                      .acceptedForms  = {form(exactly(2), exactly(1)),
                                         form(exactly(5), exactly(1))},
                      .stream         = true,
                      .readsHostState = true,
                      .meshRefusal    = kMeshShapeProject,
                      .handleOperand  = 1};
  case OpcodeKind::ApplyLens: // 104
    // Closure family: it applies a held closure, so the VM runs it where it
    // runs ApplyClosure and refuses it wherever closure opcodes are refused
    // (a condition, a parameter pipeline). Two inputs read,
    // three write; OperandCount states the bounded form directly.
    return OpcodeInfo{.kind                   = OpcodeKind::ApplyLens,
                      .identifier             = "ApplyLens",
                      .name                   = "APPLY_LENS",
                      .in                     = between(2, 3),
                      .out                    = exactly(1),
                      .executorChecksOperands = true,
                      .family                 = Family::Closure,
                      .meshRefusal            = kMeshApplyLens};
  case OpcodeKind::JumpIndirect: // 105
    return OpcodeInfo{.kind          = OpcodeKind::JumpIndirect,
                      .identifier    = "JumpIndirect",
                      .name          = "JUMP_INDIRECT",
                      .in            = exactly(1),
                      .out           = exactly(0),
                      .acceptedForms = {form(atLeast(1), exactly(0))},
                      .meshRefusal   = kMeshJumpIndirect,
                      .controlTarget = ControlTarget{.operand      = 0,
                                                     .transfers    = true,
                                                     .viaReference = true}};
  case OpcodeKind::MakeReference: // 106
    // No `computedOperand`: the operand is a cell, never a number, so no
    // constant can name a cell by number through it. A constant operand is the
    // program's own cell, which export relocates like any operand.
    return OpcodeInfo{.kind               = OpcodeKind::MakeReference,
                      .identifier         = "MakeReference",
                      .name               = "MAKE_REFERENCE",
                      .in                 = exactly(1),
                      .out                = exactly(1),
                      .readsHostState     = true,
                      .outputPublication  = OutputPublication::Reference,
                      .publishesReference = true,
                      .rawOperandSnapshot = true,
                      .meshRefusal        = kMeshCellReference};
  case OpcodeKind::CellOfReference: // 107
    return OpcodeInfo{.kind               = OpcodeKind::CellOfReference,
                      .identifier         = "CellOfReference",
                      .name               = "CELL_OF_REFERENCE",
                      .in                 = exactly(1),
                      .out                = exactly(1),
                      .readsHostState     = true,
                      .outputPublication  = OutputPublication::Reference,
                      .publishesReference = true,
                      .rawOperandSnapshot = true,
                      .meshRefusal        = kMeshCellReference};
  case OpcodeKind::FreshnessOfCell: // 108
    return OpcodeInfo{.kind               = OpcodeKind::FreshnessOfCell,
                      .identifier         = "FreshnessOfCell",
                      .name               = "FRESHNESS_OF_CELL",
                      .in                 = exactly(2),
                      .out                = exactly(1),
                      .readsHostState     = true,
                      .rawOperandSnapshot = true,
                      .meshRefusal        = kMeshCellReference};
  case OpcodeKind::IsAbsent: // 109
    // Reads the VM's reference table, which no sealed form has, and answers by
    // identity like SameCell, so a memo entry keyed on content would be wrong.
    return OpcodeInfo{.kind           = OpcodeKind::IsAbsent,
                      .identifier     = "IsAbsent",
                      .name           = "IS_ABSENT",
                      .in             = exactly(1),
                      .out            = exactly(1),
                      .acceptedForms  = {form(atLeast(0), exactly(1))},
                      .readsHostState = true,
                      .meshRefusal    = kMeshCellReference};
  case OpcodeKind::IsNumber: // 110
    return OpcodeInfo{.kind          = OpcodeKind::IsNumber,
                      .identifier    = "IsNumber",
                      .name          = "IS_NUMBER",
                      .in            = exactly(1),
                      .out           = exactly(1),
                      .acceptedForms = {form(atLeast(0), exactly(1))},
                      .meshRunnable  = true,
                      .memoizable    = true};
  case OpcodeKind::TailInvokeFrame: // 111
    // No outputs and no successor: the callee fills the replaced frame's
    // result slots and returns to its continuation.
    return OpcodeInfo{.kind           = OpcodeKind::TailInvokeFrame,
                      .identifier     = "TailInvokeFrame",
                      .name           = "TAIL_INVOKE_FRAME",
                      .in             = atLeast(1),
                      .out            = exactly(0),
                      .family         = Family::Frame,
                      .frameCondition = true,
                      .meshRefusal    = kMeshFrames,
                      .extension      = kTailCallExtension};
  case OpcodeKind::TailApplyClosure: // 112
    return OpcodeInfo{.kind        = OpcodeKind::TailApplyClosure,
                      .identifier  = "TailApplyClosure",
                      .name        = "TAIL_APPLY_CLOSURE",
                      .in          = atLeast(0),
                      .out         = exactly(0),
                      .family      = Family::Closure,
                      .meshRefusal = kMeshClosures,
                      .extension   = kTailCallExtension};
  case OpcodeKind::StrLen: // 113
    return OpcodeInfo{.kind         = OpcodeKind::StrLen,
                      .identifier   = "StrLen",
                      .name         = "STR_LEN",
                      .in           = exactly(1),
                      .out          = exactly(1),
                      .meshRunnable = true,
                      .memoizable   = true};
  case OpcodeKind::ByteAt: // 114
    return OpcodeInfo{.kind         = OpcodeKind::ByteAt,
                      .identifier   = "ByteAt",
                      .name         = "BYTE_AT",
                      .in           = exactly(2),
                      .out          = exactly(1),
                      .meshRunnable = true,
                      .memoizable   = true};
  case OpcodeKind::StrSlice: // 115
    return OpcodeInfo{.kind         = OpcodeKind::StrSlice,
                      .identifier   = "StrSlice",
                      .name         = "STR_SLICE",
                      .in           = exactly(3),
                      .out          = exactly(1),
                      .meshRunnable = true,
                      .memoizable   = true};
  case OpcodeKind::IntToStr: // 116
    return OpcodeInfo{.kind         = OpcodeKind::IntToStr,
                      .identifier   = "IntToStr",
                      .name         = "INT_TO_STR",
                      .in           = exactly(1),
                      .out          = exactly(1),
                      .meshRunnable = true,
                      .memoizable   = true};
  case OpcodeKind::StrToInt: // 117
    return OpcodeInfo{.kind         = OpcodeKind::StrToInt,
                      .identifier   = "StrToInt",
                      .name         = "STR_TO_INT",
                      .in           = exactly(1),
                      .out          = exactly(1),
                      .meshRunnable = true,
                      .memoizable   = true};
  case OpcodeKind::ScanPush: // 118
    return OpcodeInfo{.kind               = OpcodeKind::ScanPush,
                      .identifier         = "ScanPush",
                      .name               = "SCAN_PUSH",
                      .in                 = exactly(1),
                      .out                = exactly(1),
                      .readsHostState     = true,
                      .outputPublication  = OutputPublication::Reference,
                      .publishesReference = true,
                      .meshRefusal        = kMeshScan};
  case OpcodeKind::ScanPop: // 119
    return OpcodeInfo{.kind           = OpcodeKind::ScanPop,
                      .identifier     = "ScanPop",
                      .name           = "SCAN_POP",
                      .in             = exactly(1),
                      .out            = exactly(0),
                      .readsHostState = true,
                      .meshRefusal    = kMeshScan};
  case OpcodeKind::ScanTab: // 120
    return OpcodeInfo{.kind           = OpcodeKind::ScanTab,
                      .identifier     = "ScanTab",
                      .name           = "SCAN_TAB",
                      .in             = exactly(2),
                      .out            = exactly(1),
                      .readsHostState = true,
                      .meshRefusal    = kMeshScan,
                      .controlTarget =
                          ControlTarget{.operand = 1, .transfers = true}};
  case OpcodeKind::ScanMove: // 121
    return OpcodeInfo{.kind           = OpcodeKind::ScanMove,
                      .identifier     = "ScanMove",
                      .name           = "SCAN_MOVE",
                      .in             = exactly(2),
                      .out            = exactly(1),
                      .readsHostState = true,
                      .meshRefusal    = kMeshScan,
                      .controlTarget =
                          ControlTarget{.operand = 1, .transfers = true}};
  case OpcodeKind::ScanMatch: // 122
    return OpcodeInfo{.kind           = OpcodeKind::ScanMatch,
                      .identifier     = "ScanMatch",
                      .name           = "SCAN_MATCH",
                      .in             = exactly(2),
                      .out            = exactly(1),
                      .readsHostState = true,
                      .meshRefusal    = kMeshScan,
                      .controlTarget =
                          ControlTarget{.operand = 1, .transfers = true}};
  case OpcodeKind::ScanMany: // 123
    return OpcodeInfo{.kind           = OpcodeKind::ScanMany,
                      .identifier     = "ScanMany",
                      .name           = "SCAN_MANY",
                      .in             = exactly(2),
                      .out            = exactly(1),
                      .readsHostState = true,
                      .meshRefusal    = kMeshScan,
                      .controlTarget =
                          ControlTarget{.operand = 1, .transfers = true}};
  case OpcodeKind::ScanUpto: // 124
    return OpcodeInfo{.kind           = OpcodeKind::ScanUpto,
                      .identifier     = "ScanUpto",
                      .name           = "SCAN_UPTO",
                      .in             = exactly(2),
                      .out            = exactly(1),
                      .readsHostState = true,
                      .meshRefusal    = kMeshScan,
                      .controlTarget =
                          ControlTarget{.operand = 1, .transfers = true}};
  case OpcodeKind::ScanAny: // 125
    return OpcodeInfo{.kind           = OpcodeKind::ScanAny,
                      .identifier     = "ScanAny",
                      .name           = "SCAN_ANY",
                      .in             = exactly(2),
                      .out            = exactly(1),
                      .readsHostState = true,
                      .meshRefusal    = kMeshScan,
                      .controlTarget =
                          ControlTarget{.operand = 1, .transfers = true}};
  case OpcodeKind::ScanFind: // 126
    return OpcodeInfo{.kind           = OpcodeKind::ScanFind,
                      .identifier     = "ScanFind",
                      .name           = "SCAN_FIND",
                      .in             = exactly(2),
                      .out            = exactly(1),
                      .readsHostState = true,
                      .meshRefusal    = kMeshScan,
                      .controlTarget =
                          ControlTarget{.operand = 1, .transfers = true}};
  case OpcodeKind::ScanPos: // 127
    return OpcodeInfo{.kind                   = OpcodeKind::ScanPos,
                      .identifier             = "ScanPos",
                      .name                   = "SCAN_POS",
                      .in                     = between(1, 2),
                      .out                    = exactly(1),
                      .executorChecksOperands = true,
                      .readsHostState         = true,
                      .meshRefusal            = kMeshScan};
  case OpcodeKind::ScanSubject: // 128
    return OpcodeInfo{.kind           = OpcodeKind::ScanSubject,
                      .identifier     = "ScanSubject",
                      .name           = "SCAN_SUBJECT",
                      .in             = exactly(1),
                      .out            = exactly(1),
                      .readsHostState = true,
                      .meshRefusal    = kMeshScan,
                      .controlTarget =
                          ControlTarget{.operand = 0, .transfers = true}};
  case OpcodeKind::Point: // 129
    return OpcodeInfo{.kind              = OpcodeKind::Point,
                      .identifier        = "Point",
                      .name              = "POINT",
                      .in                = exactly(1),
                      .out               = exactly(1),
                      .outputPublication = OutputPublication::Executor};
  // The elementary math rows stay outside the persisted pure-job range,
  // which ends at Cut, so no mesh artifact may carry them yet.
  case OpcodeKind::Exp: // 130
    return OpcodeInfo{.kind       = OpcodeKind::Exp,
                      .identifier = "Exp",
                      .name       = "EXP",
                      .in         = exactly(1),
                      .out        = exactly(1),
                      .memoizable = true};
  case OpcodeKind::Ln: // 131
    return OpcodeInfo{.kind       = OpcodeKind::Ln,
                      .identifier = "Ln",
                      .name       = "LN",
                      .in         = exactly(1),
                      .out        = exactly(1),
                      .memoizable = true};
  case OpcodeKind::Sqrt: // 132
    return OpcodeInfo{.kind       = OpcodeKind::Sqrt,
                      .identifier = "Sqrt",
                      .name       = "SQRT",
                      .in         = exactly(1),
                      .out        = exactly(1),
                      .memoizable = true};
  case OpcodeKind::ScopedEvaluate: // 133
    return OpcodeInfo{.kind              = OpcodeKind::ScopedEvaluate,
                      .identifier        = "ScopedEvaluate",
                      .name              = "SCOPED_EVALUATE",
                      .in                = exactly(5),
                      .out               = exactly(1),
                      .outputPublication = OutputPublication::Executor,
                      .frameCondition    = true};
  case OpcodeKind::LinkedCall: // 134
    // Input 0 is a reference cell to a binding record; the operands after it
    // are the callee kind's, so the row counts only that one.
    return OpcodeInfo{.kind           = OpcodeKind::LinkedCall,
                      .identifier     = "LinkedCall",
                      .name           = "LINKED_CALL",
                      .in             = atLeast(1),
                      .out            = atLeast(0),
                      .family         = Family::Frame,
                      .frameCondition = true,
                      .meshRefusal    = "a linked call needs a module registry",
                      .extension      = kLinkedCallsExtension};
  case OpcodeKind::LinkedCallEach: // 135
    // LinkedCall's operands; it succeeds once for each answer the callee
    // hands back, so its row is LinkedCall's.
    return OpcodeInfo{.kind           = OpcodeKind::LinkedCallEach,
                      .identifier     = "LinkedCallEach",
                      .name           = "LINKED_CALL_EACH",
                      .in             = atLeast(1),
                      .out            = atLeast(0),
                      .family         = Family::Frame,
                      .frameCondition = true,
                      .meshRefusal    = "a linked call needs a module registry",
                      .extension      = kLinkedCallsExtension};
  case OpcodeKind::Collect: // 136
    // Its result is written when backtracking reaches its sentinel, by the
    // VM, never by the generic output path.
    return OpcodeInfo{
        .kind              = OpcodeKind::Collect,
        .identifier        = "Collect",
        .name              = "COLLECT",
        .in                = exactly(3),
        .out               = exactly(1),
        .outputPublication = OutputPublication::Executor,
        .meshRefusal   = "a collection that outlives backtracking needs the VM",
        .controlTarget = ControlTarget{.operand = 0, .transfers = false},
        .extension     = kLinkedCallsExtension};
  case OpcodeKind::Keep: // 137
    // Reads its operands as StreamAppend does, streams included.
    return OpcodeInfo{
        .kind                 = OpcodeKind::Keep,
        .identifier           = "Keep",
        .name                 = "KEEP",
        .in                   = atLeast(0),
        .out                  = exactly(0),
        .acceptedForms        = {form(atLeast(0), exactly(0))},
        .outputPublication    = OutputPublication::Executor,
        .typedRegisterCarrier = true,
        .rawOperandSnapshot   = true,
        .meshRefusal = "a collection that outlives backtracking needs the VM",
        .extension   = kLinkedCallsExtension};
  case OpcodeKind::LinkedValue: // 138
    // Input 1 is a reference cell; the flags and the payload namespace are
    // values. Its output is a reference to the value the linker answers.
    return OpcodeInfo{.kind               = OpcodeKind::LinkedValue,
                      .identifier         = "LinkedValue",
                      .name               = "LINKED_VALUE",
                      .in                 = exactly(3),
                      .out                = exactly(1),
                      .outputPublication  = OutputPublication::Reference,
                      .publishesReference = true,
                      .meshRefusal = "a linked value needs a module registry",
                      .extension   = kLinkedCallsExtension};
  case OpcodeKind::HostRequest: // 139
    // Its operands are read as cells, never as values: what a cell means to
    // the service is the host's to say.
    return OpcodeInfo{.kind               = OpcodeKind::HostRequest,
                      .identifier         = "HostRequest",
                      .name               = "HOST_REQUEST",
                      .in                 = atLeast(1),
                      .out                = atLeast(0),
                      .acceptedForms      = {form(atLeast(1), between(0, 1))},
                      .readsHostState     = true,
                      .outputPublication  = OutputPublication::Reference,
                      .publishesReference = true,
                      .rawOperandSnapshot = true,
                      .meshRefusal = "a sealed program has no host to ask"};
  case OpcodeKind::Delay: // 140
    return OpcodeInfo{.kind               = OpcodeKind::Delay,
                      .identifier         = "Delay",
                      .name               = "DELAY",
                      .in                 = exactly(1),
                      .out                = exactly(1),
                      .outputPublication  = OutputPublication::Reference,
                      .publishesReference = true,
                      .rawOperandSnapshot = true,
                      .meshRefusal        = kMeshLazy,
                      .extension          = kLazyExtension};
  case OpcodeKind::Force: // 141
    // The lazy rows below run a closure in an activation frame and finish
    // when it returns, so they are the frame dispatcher's.
    return OpcodeInfo{.kind           = OpcodeKind::Force,
                      .identifier     = "Force",
                      .name           = "FORCE",
                      .in             = exactly(2),
                      .out            = atLeast(1),
                      .family         = Family::Frame,
                      .frameCondition = true,
                      .meshRefusal    = kMeshLazy,
                      .extension      = kLazyExtension};
  case OpcodeKind::ForceDeep: // 142
    return OpcodeInfo{.kind           = OpcodeKind::ForceDeep,
                      .identifier     = "ForceDeep",
                      .name           = "FORCE_DEEP",
                      .in             = exactly(2),
                      .out            = exactly(1),
                      .family         = Family::Frame,
                      .frameCondition = true,
                      .meshRefusal    = kMeshLazy,
                      .extension      = kLazyExtension};
  case OpcodeKind::UnifyLazy: // 143
    return OpcodeInfo{.kind           = OpcodeKind::UnifyLazy,
                      .identifier     = "UnifyLazy",
                      .name           = "UNIFY_LAZY",
                      .in             = exactly(2),
                      .out            = exactly(1),
                      .family         = Family::Frame,
                      .frameCondition = true,
                      .meshRefusal    = kMeshLazy,
                      .extension      = kLazyExtension};
  }
  return std::nullopt;
}

#pragma GCC diagnostic pop

inline constexpr std::size_t kOrdinalSpace = 256; // OpcodeKind is a uint8_t

[[nodiscard]] constexpr std::size_t countRows() noexcept {
  std::size_t rows = 0;
  while (rows < kOrdinalSpace &&
         describe(static_cast<OpcodeKind>(rows)).has_value())
    ++rows;
  return rows;
}

} // namespace opcode_table_detail

/// How many opcodes there are: the ordinals 0 .. opcodeCount - 1.
inline constexpr std::size_t opcodeCount = opcode_table_detail::countRows();

static_assert(
    [] {
      // Ordinals are contiguous: nothing is described past the first gap.
      for (std::size_t ordinal = opcodeCount;
           ordinal < opcode_table_detail::kOrdinalSpace; ++ordinal)
        if (opcode_table_detail::describe(static_cast<OpcodeKind>(ordinal)))
          return false;
      return true;
    }(),
    "opcode ordinals must be contiguous from zero");

/// Every row, indexed by ordinal.
inline constexpr std::array<OpcodeInfo, opcodeCount> opcodeTable = [] {
  std::array<OpcodeInfo, opcodeCount> rows{};
  for (std::size_t ordinal = 0; ordinal < opcodeCount; ++ordinal)
    rows[ordinal] =
        *opcode_table_detail::describe(static_cast<OpcodeKind>(ordinal));
  return rows;
}();

static_assert(
    [] {
      // A row copied from its neighbour and not edited names the wrong kind.
      for (std::size_t ordinal = 0; ordinal < opcodeCount; ++ordinal)
        if (static_cast<std::size_t>(opcodeTable[ordinal].kind) != ordinal)
          return false;
      return true;
    }(),
    "an opcode row names a kind other than its ordinal");

static_assert(
    [] {
      // The generic-reference flag and the route that implements it must not
      // drift: self-publishing handlers and structural outputs stay out of
      // both, while atomic minting publication is still a reference route.
      for (const auto &row : opcodeTable)
        if (row.publishesReference !=
            (row.outputPublication == OutputPublication::Reference ||
             row.outputPublication == OutputPublication::AtomicReference))
          return false;
      return true;
    }(),
    "an opcode's publication flag disagrees with its publication route");

static_assert(!OpcodeInfo{}.publishesReference &&
                  OpcodeInfo{}.outputPublication == OutputPublication::Value,
              "publication defaults must be scalar and non-reference");

/// The ordinal of the first row an extension may add (PR-25): the count when
/// OAF-34 landed. Rows below it are the core's, and none of them names an
/// extension.
inline constexpr std::size_t kFirstExtensionOrdinal = 111;

static_assert(opcodeCount >= kFirstExtensionOrdinal,
              "the table is append-only: a core row was removed");

/// Whether no row of @p rows below @p first names an extension. A function so a
/// test can run it over a table that breaks the rule.
[[nodiscard]] constexpr bool
extensionRowsAreAppended(const std::span<const OpcodeInfo> rows,
                         const std::size_t first) noexcept {
  for (std::size_t ordinal = 0; ordinal < rows.size() && ordinal < first;
       ++ordinal)
    if (!rows[ordinal].extension.empty()) return false;
  return true;
}

static_assert(extensionRowsAreAppended(opcodeTable, kFirstExtensionOrdinal),
              "an opcode row below kFirstExtensionOrdinal names an extension: "
              "extension rows are appended, never inserted");

/// The highest ordinal: the decode ceiling every layer shares.
inline constexpr OpcodeKind lastOpcode =
    static_cast<OpcodeKind>(opcodeCount - 1);

/// The row of a kind. Every enumerator has one (a missing row does not
/// compile); a value cast from an integer must come from opcodeKindAt first.
[[nodiscard]] constexpr const OpcodeInfo &opcodeInfo(const OpcodeKind kind) {
  return opcodeTable.at(static_cast<std::size_t>(kind));
}

/// The kind an ordinal names, when it names one. The VM decode, the mesh decode
/// and vagent's ceiling all answer through this.
[[nodiscard]] constexpr std::optional<OpcodeKind>
opcodeKindAt(const std::int64_t ordinal) noexcept {
  if (ordinal < 0 || static_cast<std::uint64_t>(ordinal) >= opcodeCount)
    return std::nullopt;
  return static_cast<OpcodeKind>(ordinal);
}

/// The row an ordinal names, when it names one.
[[nodiscard]] constexpr gleditor::cpp26::optional<const OpcodeInfo &>
opcodeInfoAt(const std::int64_t ordinal) noexcept {
  if (const auto kind = opcodeKindAt(ordinal))
    return opcodeTable[static_cast<std::size_t>(*kind)];
  return {};
}

/// The row of a mnemonic, when a row has it.
[[nodiscard]] constexpr gleditor::cpp26::optional<const OpcodeInfo &>
opcodeInfoNamed(const std::string_view name) noexcept {
  for (const auto &row : opcodeTable)
    if (row.name == name) return row;
  return {};
}

/// The row an opcode palette entry names. A palette lists opcodes as text, and
/// the display spelling of a mnemonic is '#' before it; this is the one place
/// that spelling is read back, so a consumer asks here and parses nothing.
[[nodiscard]] constexpr gleditor::cpp26::optional<const OpcodeInfo &>
opcodeInfoLabelled(const std::string_view label) noexcept {
  if (label.empty() || label.front() != '#') return {};
  return opcodeInfoNamed(label.substr(1));
}

[[nodiscard]] constexpr bool acceptsInputs(const OpcodeKind kind,
                                           const std::size_t count) {
  return opcodeInfo(kind).in.accepts(count);
}
[[nodiscard]] constexpr bool acceptsOutputs(const OpcodeKind kind,
                                            const std::size_t count) {
  return opcodeInfo(kind).out.accepts(count);
}

/// The accepted execution form for these counts, if one exists. A row with no
/// explicit `acceptedForms` accepts exactly its canonical `in`/`out`.
[[nodiscard]] constexpr std::optional<OperandForm>
acceptedFormFor(const OpcodeKind kind, const std::size_t inputs,
                const std::size_t outputs) {
  const auto &row = opcodeInfo(kind);
  if (row.acceptedForms.empty()) {
    if (row.in.accepts(inputs) && row.out.accepts(outputs))
      return form(row.in, row.out);
    return std::nullopt;
  }
  for (const auto &candidate : row.acceptedForms)
    if (candidate.in.accepts(inputs) && candidate.out.accepts(outputs))
      return candidate;
  return std::nullopt;
}

[[nodiscard]] constexpr bool acceptsOperands(const OpcodeKind kind,
                                             const std::size_t inputs,
                                             const std::size_t outputs) {
  return acceptedFormFor(kind, inputs, outputs).has_value();
}

[[nodiscard]] constexpr bool acceptsAnyInputCount(const OpcodeKind kind,
                                                  const std::size_t inputs) {
  const auto &row = opcodeInfo(kind);
  if (row.acceptedForms.empty()) return row.in.accepts(inputs);
  for (const auto &candidate : row.acceptedForms)
    if (candidate.in.accepts(inputs)) return true;
  return false;
}

/// The largest input count a shape can carry in the uint8_t operand domain.
/// Unbounded variadic shapes stop at the domain ceiling; this is a bound, not
/// a sentinel meaning "unlimited".
inline constexpr std::size_t kOperandCountCeiling = 255;
[[nodiscard]] constexpr std::size_t
maximumInputCount(const OperandCount shape) {
  if (shape.stride == 0) return shape.fixed;
  if (shape.maxGroups)
    return shape.fixed +
           shape.stride * static_cast<std::size_t>(*shape.maxGroups);
  return kOperandCountCeiling;
}

/// Whether operand @p slot of this exact execution form is a dimension. A
/// legacy form can omit a canonical operand or give that position another
/// meaning; the form says which layout it has.
[[nodiscard]] constexpr bool operandNamesDimension(const OpcodeKind kind,
                                                   const std::size_t inputs,
                                                   const std::size_t outputs,
                                                   const std::size_t slot) {
  const auto &row = opcodeInfo(kind);
  const auto form = acceptedFormFor(kind, inputs, outputs);
  if (!form) return false;
  if (form->hasDimensionOperands) {
    for (std::size_t index = 0; index < form->dimensionOperandCount; ++index)
      if (form->dimensionOperands[index] == slot) return true;
    return false;
  }
  for (const auto dimension : row.dimensionOperands)
    if (dimension == slot) return true;
  return false;
}

/// Whether operand @p slot is a dimension in a variadic group of this exact
/// execution form (ProjectTopology's edges, the mask rows' rules).
[[nodiscard]] constexpr bool groupDimensionOperandAt(const OpcodeKind kind,
                                                     const std::size_t inputs,
                                                     const std::size_t outputs,
                                                     const std::size_t slot) {
  const auto &row = opcodeInfo(kind);
  if (!row.groupDimensionOperand) return false;
  const auto accepted = acceptedFormFor(kind, inputs, outputs);
  if (!accepted) return false;
  const auto &shape = accepted->in;
  return shape.stride > 0 && slot >= shape.fixed &&
         (slot - shape.fixed) % shape.stride == *row.groupDimensionOperand;
}

/// The control target of a kind, when it has one.
[[nodiscard]] constexpr std::optional<ControlTarget>
controlTargetOf(const OpcodeKind kind) {
  return opcodeInfo(kind).controlTarget;
}

/// The handle operand of a shape or path opcode, when @p kind has one.
[[nodiscard]] constexpr std::optional<std::uint8_t>
handleOperandOf(const OpcodeKind kind) {
  return opcodeInfo(kind).handleOperand;
}

/// The control-target operand of @p kind when it goes there now: the opcodes
/// that leave the instruction they stand on. Choice and ScopedChoice have a
/// target but only record it, so a body that must end in a transfer asks this
/// and not controlTargetOf.
[[nodiscard]] constexpr std::optional<std::uint8_t>
transferTargetOperand(const OpcodeKind kind) {
  const auto target = opcodeInfo(kind).controlTarget;
  if (!target || !target->transfers) return std::nullopt;
  return target->operand;
}

/// Guard opcodes and guard-scope/mutation-group opcodes, which the VM treats
/// as one "guard" group wherever it refuses or dispatches them together.
[[nodiscard]] constexpr bool isGuardOrScope(const OpcodeKind kind) {
  const auto family = opcodeInfo(kind).family;
  return family == Family::Guard || family == Family::Scope;
}

/// Frame and closure opcodes, which the VM refuses together in a parameter
/// pipeline.
[[nodiscard]] constexpr bool isFrameOrClosure(const OpcodeKind kind) {
  const auto family = opcodeInfo(kind).family;
  return family == Family::Frame || family == Family::Closure;
}

/// The two ext.tail-call rows: each replaces the active frame and so has no
/// successor, as ReturnFrame has none.
[[nodiscard]] constexpr bool isTailCall(const OpcodeKind kind) {
  return kind == OpcodeKind::TailInvokeFrame ||
         kind == OpcodeKind::TailApplyClosure;
}

/// Contract opcodes, which evaluate a condition to false rather than running
/// their matching body.
[[nodiscard]] constexpr bool isContract(const OpcodeKind kind) {
  return opcodeInfo(kind).family == Family::Contract;
}

/// Resume-state opcodes, whose handlers own per-cursor token state.
[[nodiscard]] constexpr bool isResumeState(const OpcodeKind kind) {
  return opcodeInfo(kind).family == Family::Resume;
}

/// Frame activation and private variadic Groups: refused as conditions under
/// the activation-frame rule even though their execution families differ.
[[nodiscard]] constexpr bool isFrameCondition(const OpcodeKind kind) {
  return opcodeInfo(kind).frameCondition;
}

/// A probe that owns one atomic/minting evaluation context.
[[nodiscard]] constexpr bool isTransactionalProbe(const OpcodeKind kind) {
  return opcodeInfo(kind).transactionalProbe;
}

/// What a disassembler prints for a cell that is no opcode.
inline constexpr std::string_view unnamedOpcodeText = "UNKNOWN";

/// The mnemonic of a kind, as VQL and VPL both print it in a disassembly. A
/// value cast from an integer past the table prints unnamedOpcodeText.
[[nodiscard]] constexpr std::string_view
opcodeMnemonic(const OpcodeKind kind) noexcept {
  if (const auto row = opcodeInfoAt(static_cast<std::int64_t>(kind)))
    return row->name;
  return unnamedOpcodeText;
}

// -- Inline-template legality (ext.inline-templates, PR-16) -------------------

/// Why a row may not appear in an inline template, in the order the predicate
/// asks. The first one that fails is the one named.
enum class TemplateRefusal : std::uint8_t {
  Excluded,        // shares the caller's cursor, return chain or choice stack
  NotMeshRunnable, // its effects leave the private arena, or it is not a
                   // function of the artifact alone
  NotPlain,        // a frame, closure, guard, scope, probe, contract, ...
  Stream,          // carries state in registers
  ReadsHostState,
  SourceMutating, // writes structure of a cell it reads
  Extension,      // reachable only through an extension
  RequiresService,
  ControlTarget, // has a control target and is neither Jump nor Branch
};

[[nodiscard]] constexpr std::string_view
templateRefusalName(const TemplateRefusal why) noexcept {
  switch (why) {
  case TemplateRefusal::Excluded:
    return "excluded";
  case TemplateRefusal::NotMeshRunnable:
    return "not-mesh-runnable";
  case TemplateRefusal::NotPlain:
    return "not-plain";
  case TemplateRefusal::Stream:
    return "stream";
  case TemplateRefusal::ReadsHostState:
    return "reads-host-state";
  case TemplateRefusal::SourceMutating:
    return "source-mutating";
  case TemplateRefusal::Extension:
    return "extension";
  case TemplateRefusal::RequiresService:
    return "requires-service";
  case TemplateRefusal::ControlTarget:
    return "control-target";
  }
  return {};
}

/// The rows a template may never hold although a predicate over the flags
/// would admit some of them: they use the caller's cursor, return chain or
/// choice stack (`Return` would pop the caller's frame, `Halt` end its cursor,
/// `Fail` backtrack into its choice points, `Cut` discard the choice points
/// above a barrier that is the caller's). Kept beside the table so that a new
/// row must opt in to being legal and not opt out of being refused.
inline constexpr std::array<OpcodeKind, 9> kTemplateExcluded{
    OpcodeKind::Call,         OpcodeKind::Return,
    OpcodeKind::Halt,         OpcodeKind::Fail,
    OpcodeKind::Cut,          OpcodeKind::Choice,
    OpcodeKind::ScopedChoice, OpcodeKind::ChoiceDepth,
    OpcodeKind::JumpIndirect};

/// The first reason @p row may not appear in an inline template, or nullopt
/// when it may: it is mesh-runnable, Plain, none of stream, reads-host-state
/// or source-mutating, names no extension and needs no service, and its
/// control target if any is a Jump or a Branch (whose target the expander
/// then requires to lie inside the template). A function of the row alone, so
/// a test can run it over a synthetic row.
[[nodiscard]] constexpr std::optional<TemplateRefusal>
templateRefusal(const OpcodeInfo &row) noexcept {
  for (const OpcodeKind excluded : kTemplateExcluded)
    if (row.kind == excluded) return TemplateRefusal::Excluded;
  if (!row.meshRunnable) return TemplateRefusal::NotMeshRunnable;
  if (row.family != Family::Plain) return TemplateRefusal::NotPlain;
  if (row.stream) return TemplateRefusal::Stream;
  if (row.readsHostState) return TemplateRefusal::ReadsHostState;
  if (row.sourceMutatingFrom) return TemplateRefusal::SourceMutating;
  if (!row.extension.empty()) return TemplateRefusal::Extension;
  if (!row.requiresService.empty()) return TemplateRefusal::RequiresService;
  if (row.controlTarget && row.kind != OpcodeKind::Jump &&
      row.kind != OpcodeKind::Branch)
    return TemplateRefusal::ControlTarget;
  return std::nullopt;
}

[[nodiscard]] constexpr bool templateLegal(const OpcodeInfo &row) noexcept {
  return !templateRefusal(row).has_value();
}

} // namespace zigzag::vortex

#endif // COMMON_XANADU_VORTEX_OPCODE_TABLE_HPP
