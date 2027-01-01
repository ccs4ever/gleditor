/**
 * @file vortex_vm.hpp
 * @brief Spin-Head Virtual Machine for the Vortex Hyperstructural Runtime.
 *
 * Implements the 10-step opcode execution lifecycle with dual-wing parameter
 * binding, snapshot-before-write invariants, parameter pipelines along +d.spin,
 * Design by Contract verification along d.contract, and opt-in memoization
 * along d.cache.
 */
#ifndef COMMON_XANADU_VORTEX_VM_HPP
#define COMMON_XANADU_VORTEX_VM_HPP

#include <array>
#include <atomic>
#include <cstdint>
#include <expected>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <stop_token>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <variant>
#include <vector>

#include <gleditor/cpp26.hpp>

#include "common/xanadu/limit_row.hpp"
#include "common/xanadu/vortex/lazy_value.hpp"
#include "common/xanadu/vortex/opcode_kind.hpp"
#include "common/xanadu/vortex/opcode_table.hpp"
#include "common/xanadu/vortex/runtime_limits.hpp"
#include "common/xanadu/vortex/shape_limits.hpp"
#include "common/xanadu/vortex/table_undo.hpp"

#include "common/xanadu/vortex/scoped_evaluation.hpp"
#include "common/xanadu/vortex/vortex_core.hpp"

namespace xanadu {
class MultiStoreCoordinator;
}

namespace zigzag {
struct EdgeSelection;
}

namespace zigzag::vortex {

class ContractContext;
class ContractExecutor;

inline constexpr std::size_t closureStreamCapacity           = 64;
inline constexpr std::size_t closureMetadataRelationCapacity = 64;

/// A cell as the VM's Int64 registers hold it: nullopt is the absent
/// reference, the one place the register wire keeps its sentinel.
[[nodiscard]] constexpr std::int64_t
registerOf(const std::optional<CellRef> cell) noexcept {
  return static_cast<std::int64_t>(zigzag::toWire(cell));
}

/// What run() ends in when its cycles are spent. An opcode that charges beyond
/// its own step ends in the same words, which callers classify as a budget.
inline constexpr std::string_view maxCyclesMessage = "Exceeded max cycles";

// OpcodeKind is declared in opcode_kind.hpp; its descriptor table is in
// opcode_table.hpp.

/// One RelationNext lookup, as handed to a relation provider.
///
/// `position` is where the scan resumes; its meaning is the provider's (an
/// index, a cell number, a clause ordinal). `limit` is opaque to the VM too: a
/// provider that must not chase answers it mints itself returns the bound it
/// fixed on the first call, and the graph feeds it back unchanged. The graph
/// starts a scan with position 0 and limit 0.
///
/// `arguments` are the goal's argument cells as the graph named them (an
/// unbound variable is a wildcard, a bound one filters or looks up a point);
/// the provider dereferences them. `arena` is where answer cells are minted.
struct RelationQuery {
  std::string_view relation;
  std::int64_t position{};
  std::int64_t limit{};
  std::span<const CellRef> arguments;
  ArenaManifold &arena;
};

/// A matching tuple. `answers` holds exactly one cell per argument, in
/// argument order; the VM publishes each as a cell reference. `nextPosition`
/// and `limit` are what the graph passes to the next RelationNext to continue
/// after this tuple.
struct RelationAnswer {
  std::int64_t nextPosition{};
  std::int64_t limit{};
  std::vector<CellRef> answers;
};

/// A provider must not re-enter the VM (`step`/`run` fail explicitly while one
/// runs) and may mint arena cells only for its answers; the VM undoes them if
/// the step fails. It may replace or remove providers, itself included.
///
/// An empty optional means the relation is exhausted at that position; the
/// string is an explicit failure (unknown arity, ill-formed argument) that
/// fails the step.
using RelationResult =
    std::expected<std::optional<RelationAnswer>, std::string>;
using RelationProvider = std::function<RelationResult(const RelationQuery &)>;

/// What a program asks its host to do (HostRequest): a service by name, and
/// the cells the program passes to it.
struct HostRequest {
  std::string_view service;
  std::span<const CellRef> arguments;
  VortexCore &core; ///< to read the arguments, and to mint an answer
};
/// The host has no answer yet: the run stops, and answerRequest continues it.
struct AnswerLater {};
/// The cell the host answers with, or none; or AnswerLater. The string is a
/// failure, which stops the run with it.
using HostAnswer =
    std::expected<std::variant<std::optional<CellRef>, AnswerLater>,
                  std::string>;
/// One service of a host. It must not re-enter the VM, and may mint cells only
/// for its answer.
using HostService = std::function<HostAnswer(const HostRequest &)>;
/// Prints its arguments' texts in order, with nothing added.
inline constexpr std::string_view kOutputService{"output"};
/// Answers the next line of input without its end, or no cell at its end.
inline constexpr std::string_view kInputService{"input"};
/// Answers whether input has ended, reading none of it.
inline constexpr std::string_view kInputEndService{"input-ended"};
/// A host service in a sandbox's list of services (ext.sandbox): this prefix
/// and the service's name.
inline constexpr std::string_view kHostServicePrefix{"host."};

struct ProjectionLimits {
  std::size_t maxRules{4096};
  std::size_t maxLinksPerOwner{65536};
  std::size_t maxSnapshotCandidates{65536};
  // Caps effective-link scans and index-axis preflight comparisons.
  std::size_t maxSnapshotWork{4'000'000};
};

struct FrameDescriptorError {
  std::string message;
};

enum class FramePortKind : std::uint8_t { Cell, Stream, Groups };

struct FramePort {
  CellRef slot;
  FramePortKind kind{FramePortKind::Cell};

  FramePort(CellRef cell, FramePortKind portKind = FramePortKind::Cell)
      : slot(cell), kind(portKind) {}
};

/// Names the dimensions a frame descriptor is made of, minting those not yet
/// there. A front end that compiles frames calls it when its engine is made, so
/// the first descriptor does not mint a dimension under a program's mark (which
/// release() would un-name) or in a query that is then refused.
void ensureFrameDimensions(VortexCore &core);

struct FrameDescriptorSpec {
  std::optional<CellRef> entry;
  std::vector<CellRef> locals;
  std::vector<FramePort> argumentPorts;
  std::vector<FramePort> resultPorts;
};

struct FrameDescriptor {
  std::optional<CellRef> entry;
  std::vector<CellRef> locals;
  std::vector<FramePort> argumentPorts;
  std::vector<FramePort> resultPorts;
};

struct FrameLimits {
  std::size_t maxDepth{defaultFrameMaxDepth};
  std::size_t maxLocalsPerFrame{4096};
  std::size_t maxDescriptorRecords{8192};
  std::size_t maxBackingCells{1'048'576};
  std::size_t maxRetainedGroupsReferences{1'048'576};
  bool operator==(const FrameLimits &) const = default;
};

/// The `FrameLimits` settings that have a row so far (the rest are card L2's).
inline constexpr std::array kFrameLimitRows{
    xanadu::limitRow<&FrameLimits::maxDepth>(
        "vortex.frame.max_depth", "frames",
        "activation frames a VM may nest before a call stops with a depth "
        "budget stop",
        "a recursion that is not a tail call needs one per level. A module "
        "ABI call stops at the smaller of this and vortex.call.max_depth"),
};

/// Bounds on evaluating a lazy value fully (design "Lazy values across the
/// Vortex frontends", ext.lazy). ForceDeep enforces them where it runs.
struct LazyLimits {
  /// How many parts (constructor values, list cells, scalars) of one value may
  /// come out of lazy values when it is evaluated fully, as a VLACE answer
  /// handed to another language is. A part that was already there is not
  /// counted.
  std::size_t maxDeepNodes{10'000};
  bool operator==(const LazyLimits &) const = default;
};

inline constexpr std::array kLazyLimitRows{
    xanadu::limitRow<&LazyLimits::maxDeepNodes>(
        "vortex.lazy.max_deep_nodes", "parts",
        "parts one value may have when it is evaluated fully, as a VLACE "
        "answer handed to another language is, before the call stops and "
        "says the value may be infinite",
        "each list element costs about 130 cells against "
        "vortex.call.max_cells"),
};

/// How ApplyClosure obtains positional actuals independently of context.
enum class ClosureCallMode : std::uint8_t { Explicit, Contextual };

/// What a call's mode operand may say beside its ClosureCallMode (ext.lazy):
/// the form of answer the caller can take. A callee reads it through
/// ClosureInputSource::AnswerMode; one that does not answers as it always has,
/// fully evaluated. The answer is evaluated to its outermost layer, and its
/// parts may be lazy values.
inline constexpr std::int64_t callAnswerLazy = 2;
/// With callAnswerLazy: an answer that is a list gives its elements one at a
/// time, the next when the caller backtracks into the call, instead of itself.
inline constexpr std::int64_t callAnswerEach = 4;

/// The ClosureCallMode in a call's mode operand, or nullopt when it is not
/// one.
[[nodiscard]] constexpr std::optional<ClosureCallMode>
callModeOf(const std::int64_t raw) noexcept {
  constexpr std::int64_t answers = callAnswerLazy | callAnswerEach;
  if ((raw & answers) == callAnswerEach) return std::nullopt;
  switch (raw & ~answers) {
  case static_cast<std::int64_t>(ClosureCallMode::Explicit):
    return ClosureCallMode::Explicit;
  case static_cast<std::int64_t>(ClosureCallMode::Contextual):
    return ClosureCallMode::Contextual;
  default:
    return std::nullopt;
  }
}

/// Descriptor mapping from the invocation inputs to native frame ports.
/// Capture and Applied keep their original wire ordinals.
enum class ClosureInputSource : std::uint8_t {
  Capture,
  Applied,
  Context,
  AppliedPresence,
  AppliedRest,
  AppliedRestGroups,
  /// The closure being applied, as one cell: lets a body apply the closure it
  /// is the body of without any cell naming itself (a closure that stored its
  /// own root would be a cycle; this one is supplied by the call).
  Self,
  /// The mode operand of the call, as one cell, for a body whose answer
  /// depends on what the caller can take (callAnswerLazy).
  AnswerMode
};

struct ClosureFrameInput {
  ClosureInputSource source{ClosureInputSource::Capture};
  std::size_t index{};
};

struct ClosureDescriptorSpec {
  std::optional<CellRef> frameDescriptor;
  std::size_t captureStreamCount{};
  /// Generic descriptors default to exact arity; VQL may set zero so its
  /// ordinary empty-stream parameter filters handle omitted formals.
  std::optional<std::size_t> minFormalCount;
  std::size_t maxFormalCount{};
  std::vector<ClosureFrameInput> frameInputs;
  std::optional<std::size_t> variadicFormalIndex;
  std::optional<std::vector<std::optional<std::string>>> formalNames;
};

struct ClosureDescriptorError {
  std::string message;
  /// Set where the refusal is a budget stop (the two lifetime creation caps,
  /// or a fuel or cell stop while minting); CreateClosure forwards it.
  std::optional<FaultCause> fault;
};

struct ParsedClosureDescriptor {
  std::optional<CellRef> frameDescriptor;
  std::size_t captureStreamCount{};
  std::size_t minFormalCount{};
  std::size_t maxFormalCount{};
  std::optional<CellRef> presenceTrue;
  std::optional<CellRef> presenceFalse;
  std::vector<ClosureFrameInput> frameInputs;
  std::optional<std::size_t> variadicFormalIndex;
  std::optional<std::vector<std::optional<std::string>>> formalNames;
};

/// Owned, typed argument data prepared before an activation frame is entered.
/// `cells` carries Cell or Stream values; `groups` carries ordered Groups.
struct PreparedFrameArgument {
  FramePortKind kind{FramePortKind::Cell};
  std::vector<CellRef> cells;
  std::vector<std::span<const CellRef>> groups;
};

struct ClosureValue {
  std::optional<CellRef> descriptor;
  std::vector<std::vector<CellRef>> captures;
};

struct LogicalClosureLimits {
  std::size_t maxDescriptorRecords{8192};
  std::size_t maxCaptureStreams{64};
  std::size_t maxAppliedStreams{64};
  std::size_t maxCapturedRefs{1'000'000};
  std::size_t maxValueRecords{1'000'000};
  std::size_t maxEnvironmentRecords{1'000'000};
  std::size_t maxValuesCreated{65'536};
  std::size_t maxEnvironmentCellsCreated{1'000'000};
  std::size_t maxInvocationRefs{1'000'000};
  std::size_t maxMetadataBytes{1024};
  std::size_t maxMetadataRelations{64};
};

// Per cursor. Capture accounting includes active and pending references,
// conservatively counting duplicates; these are logical limits, not byte
// bounds.
struct GuardLimits {
  std::size_t maxGuards{128};
  std::size_t maxCapturedCells{1'048'576};
  std::size_t maxDiagnosticBytes{1024};
  std::size_t maxGuardScopes{128};
  std::size_t maxMutationGroupDepth{64};
  std::size_t maxGroupParticipants{1024};
  // Logical VM cycles; ArenaManifold fuel still bounds lower-level work.
  std::uint64_t maxMutationGroupCycles{1'000'000};
};

struct RuntimeGuard {
  CellRef token;
  CellRef descriptor;
  std::string diagnostic;
  std::vector<std::vector<CellRef>> arguments;
  std::optional<std::uint64_t> ownerActivation;
  std::optional<CellRef> ownerScope;

  RuntimeGuard(CellRef tokenCell, CellRef frameDescriptor,
               std::string diagnosticText,
               std::vector<std::vector<CellRef>> actuals,
               std::optional<std::uint64_t> owner,
               std::optional<CellRef> scope = std::nullopt)
      : token(tokenCell), descriptor(frameDescriptor),
        diagnostic(std::move(diagnosticText)), arguments(std::move(actuals)),
        ownerActivation(owner), ownerScope(scope) {}
};
using RuntimeGuardRef   = std::shared_ptr<const RuntimeGuard>;
using RuntimeGuardStack = std::shared_ptr<const std::vector<RuntimeGuardRef>>;
using GuardStackMap     = std::unordered_map<CellRef, RuntimeGuardStack>;

struct GuardScope {
  CellRef token;
  std::size_t guardBaseline{};
  std::optional<std::uint64_t> ownerActivation;

  GuardScope(CellRef marker, std::size_t baseline,
             std::optional<std::uint64_t> owner)
      : token(marker), guardBaseline(baseline), ownerActivation(owner) {}
};
using GuardScopeStack = std::shared_ptr<const std::vector<GuardScope>>;
using GuardScopeMap   = std::unordered_map<CellRef, GuardScopeStack>;

struct MutationGroup {
  MutationGroup(std::uint64_t identity, std::uint64_t checkpointIdentity,
                CellRef marker, std::size_t checkpoint,
                std::optional<std::uint64_t> ownerId,
                std::optional<CellRef> scope, std::uint64_t cycleBaseline)
      : id(identity), choiceId(checkpointIdentity), token(marker),
        checkpointIndex(checkpoint), ownerActivation(ownerId),
        ownerScope(scope), startTotalCycles(cycleBaseline) {}

  std::uint64_t id;
  std::uint64_t choiceId;
  CellRef token;
  std::size_t checkpointIndex{};
  std::optional<std::uint64_t> ownerActivation;
  std::optional<CellRef> ownerScope;
  // totalCycles_ is monotonic across choice restore and resumable run calls.
  std::uint64_t startTotalCycles;
  std::vector<RuntimeGuardRef> participants;
};
using MutationGroupStack = std::shared_ptr<const std::vector<MutationGroup>>;
using MutationGroupMap   = std::unordered_map<CellRef, MutationGroupStack>;

struct PendingGuardCheck {
  CellRef checkOpcode;
  CellRef resultSlot;
  RuntimeGuardStack guards;
  std::size_t nextIndex{};
  std::optional<std::uint64_t> ownerActivation;

  PendingGuardCheck(CellRef opcode, CellRef result, RuntimeGuardStack snapshot,
                    std::size_t next, std::optional<std::uint64_t> owner)
      : checkOpcode(opcode), resultSlot(result), guards(std::move(snapshot)),
        nextIndex(next), ownerActivation(owner) {}
};
using PendingGuardMap =
    std::unordered_map<CellRef, std::shared_ptr<const PendingGuardCheck>>;

// Both bounds include the caller prefix while any scope is open. Depth caps
// all outstanding choices, including ordinary choices nested inside a scope.
// Entries conservatively count shared payloads; this is not a byte budget.
struct ScopedChoiceLimits {
  std::size_t maxDepth{128};
  std::size_t maxSnapshotEntries{1'048'576};
};

enum class VqlComparisonKind : std::int64_t {
  Equal        = 0,
  NotEqual     = 1,
  LessThan     = 2,
  LessEqual    = 3,
  GreaterThan  = 4,
  GreaterEqual = 5,
};

using CellReferenceMap = std::unordered_map<CellRef, std::optional<CellRef>>;

struct RankIteratorState {
  std::optional<CellRef> current;
  std::optional<CellRef> start;
  std::optional<DimRef> dimension;
  DimVector direction{DimVector::POS};
  std::unordered_set<CellRef> seen;
  bool done{false};
};

struct SequenceIteratorState {
  std::vector<std::shared_ptr<const std::vector<CellRef>>> chunks;
  std::size_t chunkIndex{0};
  std::size_t index{0};
  bool reverse{false};
};

struct ActivationFrame;

struct RetainedGroupsAccounting {
  explicit RetainedGroupsAccounting(std::size_t limit) : maximum(limit) {}
  std::atomic<std::size_t> maximum;
  std::atomic<std::size_t> retained{};
};

struct RetainedGroupsLease {
  RetainedGroupsLease(std::shared_ptr<RetainedGroupsAccounting> accounting,
                      std::size_t units)
      : owner(std::move(accounting)), amount(units) {
    if (!owner) throw std::invalid_argument("Groups lease requires accounting");
    auto current = owner->retained.load(std::memory_order_relaxed);
    while (true) {
      const auto limit = owner->maximum.load(std::memory_order_relaxed);
      if (current > limit ||
          amount > std::numeric_limits<std::size_t>::max() - current ||
          amount > limit - current)
        throw zigzag::BudgetExhausted(
            "retained Groups reference budget exceeded");
      if (owner->retained.compare_exchange_weak(current, current + amount,
                                                std::memory_order_acq_rel,
                                                std::memory_order_relaxed))
        break;
    }
  }
  ~RetainedGroupsLease() {
    if (owner) owner->retained.fetch_sub(amount, std::memory_order_acq_rel);
  }
  RetainedGroupsLease(const RetainedGroupsLease &)            = delete;
  RetainedGroupsLease &operator=(const RetainedGroupsLease &) = delete;
  std::shared_ptr<RetainedGroupsAccounting> owner;
  std::size_t amount;
};

struct RetainedGroupsPayload {
  std::vector<std::vector<CellRef>> groups;
  std::shared_ptr<const RetainedGroupsLease> lease;
};

struct GroupIteratorState {
  GroupIteratorState(std::shared_ptr<const ActivationFrame> activationOwner,
                     std::shared_ptr<const RetainedGroupsPayload> groups,
                     std::uint64_t activationIdentity, CellRef cursorIdentity,
                     CellRef backing)
      : owner(activationOwner), payload(groups),
        activationId(activationIdentity), cursor(cursorIdentity),
        backingSlot(backing) {}

  std::weak_ptr<const ActivationFrame> owner;
  std::weak_ptr<const RetainedGroupsPayload> payload;
  const std::uint64_t activationId;
  const CellRef cursor;
  const CellRef backingSlot;
  std::size_t index{};
};

using IteratorState = std::variant<RankIteratorState, SequenceIteratorState>;
using StreamMap =
    std::unordered_map<CellRef, std::shared_ptr<std::vector<CellRef>>>;
using IteratorMap = std::unordered_map<CellRef, std::shared_ptr<IteratorState>>;
using GroupIteratorMap =
    std::unordered_map<CellRef, std::shared_ptr<GroupIteratorState>>;
using GroupOwnerMap =
    std::unordered_map<CellRef, std::weak_ptr<const ActivationFrame>>;

enum class ClosedIteratorState : std::uint8_t { Unavailable, Exhausted };

struct RuntimeBindingSnapshot {
  CellReferenceMap cellReferences;
  std::unordered_map<CellRef, std::vector<CellRef>> streams;
  std::unordered_map<CellRef, ClosedIteratorState> iterators;
};

struct ParsedBindingsDescriptor {
  RuntimeBindingSnapshot snapshot;
};

struct BindingsDescriptorError {
  std::string message;
};

struct LogicalBindingsLimits {
  std::size_t maxSlots{65'536};
  std::size_t maxReferences{1'000'000};
  std::size_t maxDescriptorRecords{1'000'001};
  std::size_t maxMetadataBytes{1024};
  std::size_t maxMetadataRelations{64};
  std::size_t maxInspectionWork{1'000'000};
  std::size_t maxRestores{65'536};
  std::size_t maxRestoredSlots{1'000'000};
  std::size_t maxRestoredReferences{1'000'000};
};

struct ActivationFrame {
  ActivationFrame(const CellRef frameDescriptor, const std::uint64_t identity,
                  const std::size_t callerGuards)
      : descriptor(frameDescriptor), activationId(identity),
        guardBaseline(callerGuards) {}

  CellRef descriptor;
  std::uint64_t activationId;
  std::size_t guardBaseline;
  std::optional<CellRef> returnOpcode;
  std::vector<CellRef> parentResultSlots;
  std::unordered_map<CellRef, CellRef> localBacking;
  std::vector<FramePort> resultPorts;
  /// What the frame's caller reads each result port as, when that differs from
  /// the descriptor's own kind: a tail call (ext.tail-call.cell-result) that
  /// replaces a Stream-result frame with a Cell-result callee records Stream
  /// here, and ReturnFrame writes the callee's result as the caller expects.
  /// Empty means the descriptor's kinds. A chain of tail calls forwards it.
  std::vector<FramePortKind> expectedKinds;
  std::unordered_map<CellRef, std::shared_ptr<const RetainedGroupsPayload>>
      groupsByBacking;

  /// The kind the caller reads result port @p index as.
  [[nodiscard]] FramePortKind resultKind(const std::size_t index) const {
    return expectedKinds.empty() ? resultPorts[index].kind
                                 : expectedKinds[index];
  }
};

using ActivationStack    = std::vector<std::shared_ptr<const ActivationFrame>>;
using OpcodeKindMap      = std::unordered_map<CellRef, OpcodeKind>;
using CellSet            = std::unordered_set<CellRef>;
using StreamCursor       = std::optional<CellRef>;
using MemoKeyMap         = std::unordered_map<CellRef, std::string>;
using CursorPCMap        = std::unordered_map<CellRef, std::optional<CellRef>>;
using ActivationFrameMap = std::unordered_map<CellRef, ActivationStack>;
using ResumeTokenMap     = std::unordered_map<CellRef, std::uint64_t>;

/// Where an image callee's run hands its answer back to a LinkedCallEach
/// (ext.linked-calls): at a generator's yield point, each time it reaches
/// it; at a fragment trampoline's halt, once; or, for a routine with no
/// yield point, wherever its run ends, once.
enum class ImageCallStop : std::uint8_t { Yield, Halt, Return };

/// One call into image code (ext.linked-calls) whose callee's code is
/// running on the calling cursor: what ends the callee's turn and where its
/// answer goes. Only a call whose callee is running is live; a handed-back
/// generator's choice points keep their snapshot of the live calls, so
/// backtracking into one makes its call live again.
struct ImageCall {
  ImageCallStop stop{ImageCallStop::Yield};
  /// A LinkedCall's: each answer is kept aside and the callee is resumed
  /// for the next, until it is exhausted. A LinkedCallEach's answer goes
  /// straight to the caller.
  bool collect{false};
  /// The op the callee's turn ends on (Yield, Halt); unused for Return.
  std::optional<CellRef> stopOp;
  /// The cell whose value is the answer (Yield, Halt), when there is one; a
  /// yield point without an item answers true.
  std::optional<CellRef> item;
  /// The cells a Return answers, in order.
  std::vector<CellRef> outputs;
  /// The caller's result slot, and the op the caller continues at.
  std::optional<CellRef> slot;
  std::optional<CellRef> continuation;
  /// The choice depth when the call began: the callee's own choice points
  /// sit above it, and its cuts stop there.
  std::size_t base{0};
  /// The calling cursor's +d.stack link and frame depth when the call began,
  /// which an answer returns to.
  std::optional<CellRef> callerStack;
  std::size_t frameDepth{0};
  /// The image the callee runs from (its instance), which a call that would
  /// re-enter it while it runs is refused against.
  CellRef image;
  /// The LinkedCallEach op, and the callee's name for messages.
  CellRef op;
  std::string what;
  /// A predicate's: at each solution (its stop is a Yield without an item)
  /// the call answers from these, the arguments that held an unbound
  /// variable, in order.
  bool solution{false};
  std::vector<CellRef> open{};
};
using ImageCallStack = std::vector<ImageCall>;
/// The functor of the term that answers several open arguments together,
/// which is also VLACE's tuple.
inline constexpr std::string_view kTupleTermFunctor{"Tuple"};
/// A value copied out of the arena, so that it can be made again after
/// backtracking has released it (kept_term.hpp).
struct KeptAnswer;
struct KeptCells;
/// Collect's modes: the kept cells, how many were kept, or a copy of each
/// kept cell as the term it was when it was kept, its unbound variables fresh.
inline constexpr std::int64_t kCollectCells = 0;
inline constexpr std::int64_t kCollectCount = 1;
inline constexpr std::int64_t kCollectTerms = 2;
/// What a collection keeps: a LinkedCall's image callee's answers, or the
/// cells a Collect's Keep ops add, only how many they add, or their terms.
enum class CollectionKind : std::uint8_t { Image, Cells, Count, Terms };
/// Answers that outlive the backtracking that finds the next one, kept here,
/// outside the choice snapshots: a LinkedCall into image code collecting
/// its callee's answers until the callee is exhausted, or a Collect whose
/// Keep ops add to it until backtracking reaches its sentinel
/// (ext.linked-calls).
struct Collection {
  CollectionKind kind{CollectionKind::Image};
  /// The choice depth below the sentinel; back at it, with the cursor at
  /// @p endOp, the collection is finished.
  std::size_t base{0};
  CellRef endOp;
  /// The sentinel's choice identity: only backtracking into that choice
  /// point ends this collection, never a stale entry's depth and op.
  std::uint64_t sentinel{0};
  /// Where the result goes: a stream slot (Image, Cells, Terms) or a cell that
  /// is given the count (Count).
  std::optional<CellRef> slot;
  std::optional<CellRef> continuation;
  /// Each answer, and for a cell it names, the epoch that cell was born in.
  std::vector<CellValue> values;
  std::vector<std::optional<std::uint64_t>> epochs;
  /// The value a kept cell held, or the one an answer is a copy of, minted
  /// again if backtracking released the cell, when it held a value that is not
  /// a reference.
  std::vector<std::optional<CellValue>> fallbacks;
  /// The compound term or the linked cell an answer or a kept cell named,
  /// copied, by its position; made again when backtracking released the cell.
  /// For Terms, every kept cell's, whatever it held.
  std::unordered_map<std::size_t, std::shared_ptr<const KeptAnswer>> kept{};
  /// The cells with links among them.
  std::shared_ptr<KeptCells> cells{};
  /// How many were kept (Count), and how many end the collection early
  /// (0: no limit).
  std::uint64_t count{0};
  std::uint64_t limit{0};
  CellRef op;
  std::string what;
};
/// A whole-value write that backtracking does not take back (copyStands).
struct StandingWrite {
  CellRef cell;
  std::optional<ArenaManifold::ReleaseEpoch> epoch;
  CellValue value;
  /// The cell the value is a copy of (origin.hpp).
  std::optional<CellRef> origin;
  std::optional<ArenaManifold::ReleaseEpoch> originEpoch;
  /// A copy of the term @p value names, when backtracking is about to release
  /// it, and the cells with links in it.
  std::shared_ptr<const KeptAnswer> kept{};
  std::shared_ptr<KeptCells> cells{};
  /// The choice depth the call or the lazy value that wrote it began at: a
  /// caller that backtracks past that takes back what its callee did.
  std::size_t floor{0};
};
/// One Force, ForceDeep or UnifyLazy that is waiting for the body of a lazy
/// value to return (ext.lazy). The op runs again when it does, finds this,
/// and goes on from here. A choice point keeps its own hold on it, as it does
/// on the frames, so backtracking into or past a body restores it; a run that
/// is held by a choice point is copied before it is changed.
struct LazyRun {
  LazyRun()                           = default;
  LazyRun(const LazyRun &)            = default;
  LazyRun &operator=(const LazyRun &) = delete;
  /// Unlinks the outer runs one at a time: they nest as deep as frames do.
  ~LazyRun() {
    auto next = std::move(outer);
    while (next && next.use_count() == 1) next = std::move(next->outer);
  }

  CellRef op;
  /// The activation the op runs in, or none outside every frame.
  std::optional<std::uint64_t> activation;
  /// The choice depth when the op began: a finished body is cut back to it.
  std::size_t base{0};
  /// LazyMode::Trap: a body that fails is a fault, not a failure of the op.
  bool trap{false};
  /// lazyHeldOperand, lazyHeldResult and lazyNamesOrigin, as the mode operand
  /// gave them.
  bool heldOperand{false};
  bool heldResult{false};
  bool namesOrigin{false};
  /// Whether the answer is a stream, because the operand was one.
  bool stream{false};
  /// The cursor's innermost name binding when the running body began. A body's
  /// bindings are its own: the names of whoever forced it come back after it.
  std::optional<CellRef> bindings;
  /// The lazy cells whose one value the running body is to give, outermost
  /// first: a body that answers another lazy value extends the chain.
  std::vector<CellRef> chain;
  /// Force and ForceDeep: the operand's cells, how many are evaluated, and
  /// their values.
  std::vector<CellRef> items;
  std::size_t next{0};
  std::vector<CellRef> values;
  /// ForceDeep: the cells still to look at, the last one first, the values
  /// already looked at, and how many parts there were.
  /// @p lazy marks a part that a lazy value gave, which is what the limit
  /// counts: only evaluation can go on for ever.
  struct Part {
    CellRef cell;
    bool lazy{false};
  };
  std::vector<Part> parts;
  std::unordered_set<CellRef> seen;
  std::size_t partCount{0};
  /// UnifyLazy: the pairs still to unify, the last one first.
  std::vector<std::pair<CellRef, CellRef>> pairs;
  /// The run this one's body is inside, if any.
  std::shared_ptr<LazyRun> outer;
};
using LazyRunMap = std::unordered_map<CellRef, std::shared_ptr<LazyRun>>;

using ImageCallMap =
    std::unordered_map<CellRef, std::shared_ptr<const ImageCallStack>>;
/// An argument of a call into image code: the value the callee takes, and the
/// cell it was in, which a copy in a cell of the callee names (origin.hpp).
struct ImageArgument {
  CellValue value;
  std::optional<CellRef> from;
};
/// The combinations of a call into image code still to run when an argument
/// held several values: they wait on a choice point whose alternative is the
/// call's op, which the callee's exhaustion lands on.
struct ImageCallResume {
  CellRef cursor;
  CellRef op;
  /// The next combination, of @p total, over each argument's values.
  std::size_t index{0};
  std::size_t total{0};
  std::vector<std::vector<ImageArgument>> lists;
  /// Where the choice point stands on the choice stack.
  std::size_t depth{0};
};

/**
 * @brief The VM's cell-keyed tables, declared once (module ABI §7.14, PR-20).
 *
 * One entry per member: X(member, field, type, class, restore, group, backing).
 *
 * - `field` is the member's name in a ChoicePoint and a snapshot view.
 * - `class` is Persistent (a quiescent VM still uses what it names, so a
 *   collection renames it) or Transient (nothing live without an active frame,
 *   guard, cursor or resume token, so a collection clears it).
 * - `restore` is Restored when a ChoicePoint snapshots the table.
 * - `group` is StreamGroup for the four tables that change hands with the
 *   stream cursor.
 * - `backing` is BackingKeyed when closing a cursor erases a frame's backing
 *   cells from the table.
 *
 * The resume pair is one row in two entries (resumeTokenIds_, keyed by cell,
 * and resumeValues_, keyed by token id and naming cells in its value), so the
 * macro has 22 entries for 21 rows. Adding a table here adds it to every site
 * the macro generates: the members, the ChoicePoint fields, the snapshot view,
 * the restore, the stream handover, forEachCellKeyedTable, pruneAssemblyState,
 * forgetCells and rekeyAfterReclaim.
 */
#define VORTEX_VM_CELL_TABLES(X)                                               \
  X(opcodeMap_, opcodeMap, OpcodeKindMap, Persistent, Unrestored,              \
    NoStreamGroup, NotBackingKeyed)                                            \
  X(cellReferences_, cellReferences, CellReferenceMap, Persistent, Restored,   \
    NoStreamGroup, BackingKeyed)                                               \
  X(valueReferenceSlots_, valueReferenceSlots, CellSet, Persistent, Restored,  \
    NoStreamGroup, BackingKeyed)                                               \
  X(streams_, streams, StreamMap, Persistent, Restored, StreamGroup,           \
    BackingKeyed)                                                              \
  X(iterators_, iterators, IteratorMap, Persistent, Restored, StreamGroup,     \
    BackingKeyed)                                                              \
  X(groupIterators_, groupIterators, GroupIteratorMap, Transient, Restored,    \
    StreamGroup, BackingKeyed)                                                 \
  X(groupOwners_, groupOwners, GroupOwnerMap, Transient, Restored,             \
    NoStreamGroup, BackingKeyed)                                               \
  X(streamSlots_, streamSlots, CellSet, Persistent, Restored, NoStreamGroup,   \
    BackingKeyed)                                                              \
  X(iteratorSlots_, iteratorSlots, CellSet, Persistent, Restored,              \
    NoStreamGroup, BackingKeyed)                                               \
  X(groupIteratorSlots_, groupIteratorSlots, CellSet, Persistent, Restored,    \
    StreamGroup, BackingKeyed)                                                 \
  X(streamCursor_, streamCursor, StreamCursor, Transient, Restored,            \
    NoStreamGroup, NotBackingKeyed)                                            \
  X(memoizedOps_, memoizedOps, MemoKeyMap, Persistent, Unrestored,             \
    NoStreamGroup, NotBackingKeyed)                                            \
  X(cursorPC_, cursorPC, CursorPCMap, Persistent, Unrestored, NoStreamGroup,   \
    NotBackingKeyed)                                                           \
  X(activationFrames_, activationFrames, ActivationFrameMap, Transient,        \
    Restored, NoStreamGroup, NotBackingKeyed)                                  \
  X(guardStacks_, guardStacks, GuardStackMap, Transient, Restored,             \
    NoStreamGroup, NotBackingKeyed)                                            \
  X(pendingGuardChecks_, pendingGuardChecks, PendingGuardMap, Transient,       \
    Restored, NoStreamGroup, NotBackingKeyed)                                  \
  X(guardScopes_, guardScopes, GuardScopeMap, Transient, Restored,             \
    NoStreamGroup, NotBackingKeyed)                                            \
  X(mutationGroups_, mutationGroups, MutationGroupMap, Transient, Restored,    \
    NoStreamGroup, NotBackingKeyed)                                            \
  X(resumeTokenIds_, resumeTokenIds, ResumeTokenMap, Transient, Unrestored,    \
    NoStreamGroup, NotBackingKeyed)                                            \
  X(resumeValues_, resumeValues, ResumeValueMap, Transient, Unrestored,        \
    NoStreamGroup, NotBackingKeyed)                                            \
  X(imageCalls_, imageCalls, ImageCallMap, Transient, Restored, NoStreamGroup, \
    NotBackingKeyed)                                                           \
  X(lazyRuns_, lazyRuns, LazyRunMap, Transient, Restored, NoStreamGroup,       \
    NotBackingKeyed)

// Selectors the generated sites paste a flag onto: VORTEX_CELL_TABLE_<flag>(x)
// keeps x for the flag a site wants and drops it otherwise.
#define VORTEX_CELL_TABLE_Restored(...) __VA_ARGS__
#define VORTEX_CELL_TABLE_Unrestored(...)
#define VORTEX_CELL_TABLE_StreamGroup(...) __VA_ARGS__
#define VORTEX_CELL_TABLE_NoStreamGroup(...)
#define VORTEX_CELL_TABLE_BackingKeyed(...) __VA_ARGS__
#define VORTEX_CELL_TABLE_NotBackingKeyed(...)

/// One visit of forEachCellKeyedTable: the row's description, then the table.
#define VORTEX_VISIT_CELL_TABLE(member, field, type, cls, restore, group,       \
                                backing)                                        \
  visit(CellTableRow{.name        = #member,                                    \
                     .persistence = CellTableClass::cls,                        \
                     .restored    = false VORTEX_CELL_TABLE_##restore(|| true), \
                     .streamGroup = false VORTEX_CELL_TABLE_##group(|| true),   \
                     .backingKeyed =                                            \
                         false VORTEX_CELL_TABLE_##backing(|| true)},           \
        member);

/// What forEachCellKeyedTable says about the table it hands over.
enum class CellTableClass : std::uint8_t { Persistent, Transient };
struct CellTableRow {
  std::string_view name;
  CellTableClass persistence;
  bool restored;
  bool streamGroup;
  bool backingKeyed;
};

struct ChoicePoint {
  std::optional<CellRef> cursor;
  CellRef altOp;
  zigzag::Mark mark{};
  std::optional<CellRef> stackFrame;
  std::size_t cutBarrier{0};
  std::vector<std::uint16_t> deweyPath;
  std::uint16_t nextAltIndex{1};
  std::uint64_t cyclesSinceRoot{0};
#define VORTEX_CHOICE_FIELD(member, field, type, cls, restore, group, backing) \
  VORTEX_CELL_TABLE_##restore(type field;)
  VORTEX_VM_CELL_TABLES(VORTEX_CHOICE_FIELD)
#undef VORTEX_CHOICE_FIELD
  std::optional<std::uint64_t> mutationCheckpointId;
  std::uint64_t choiceId{};
  bool scoped{false};
  std::optional<std::size_t> scopedAssignmentTail;
  /// How many standing writes there were: backtracking here does the later ones
  /// again (vortex_standing.cpp).
  std::size_t standingTail{0};
};

namespace detail {
/// Converts to any member type, so `T{AnyField...}` counts T's fields.
struct AnyField {
  template <class T> operator T() const noexcept; // NOLINT: never defined
};
template <class T, class... Fields>
consteval std::size_t aggregateFieldCount() {
  if constexpr (requires { T{Fields{}..., AnyField{}}; })
    return aggregateFieldCount<T, Fields..., AnyField>();
  else
    return sizeof...(Fields);
}
#define VORTEX_COUNT_RESTORED(member, field, type, cls, restore, group,        \
                              backing)                                         \
  VORTEX_CELL_TABLE_##restore(+1)
inline constexpr std::size_t restoredCellTables =
    0 VORTEX_VM_CELL_TABLES(VORTEX_COUNT_RESTORED);
#undef VORTEX_COUNT_RESTORED
} // namespace detail

// ChoicePoint holds thirteen fields of its own plus one per Restored table, so
// a table field written into ChoicePoint by hand, outside the macro, fails
// here.
static_assert(detail::restoredCellTables == 17);
static_assert(detail::aggregateFieldCount<ChoicePoint>() ==
              13 + detail::restoredCellTables);

enum class GuardDriveState : std::uint8_t { Complete, Suspended };

struct GuardDriveResult {
  ExecutionResult execution;
  GuardDriveState state{GuardDriveState::Complete};
};

[[nodiscard]] std::string formatDeweyPath(std::span<const std::uint16_t> path);

class VortexVM {
  friend struct FrameTestAccess; ///< tests/xuzz: seeds and digests tables

public:
  explicit VortexVM(VortexCore &core);
  /// The funnel predicate this VM installs captures `this`; the core removes
  /// this VM's owner-keyed entry at destruction.
  ~VortexVM();

  // Registered guard callbacks and choice-point ownership require a stable VM
  // identity. A default copy would retain opcode state without owning a guard.
  VortexVM(const VortexVM &)            = delete;
  VortexVM &operator=(const VortexVM &) = delete;
  VortexVM(VortexVM &&)                 = delete;
  VortexVM &operator=(VortexVM &&)      = delete;

  [[nodiscard]] VortexCore &core() noexcept { return core_; }
  [[nodiscard]] const VortexCore &core() const noexcept { return core_; }

  // -- What an importer is told
  // ------------------------------------------------
  /// Notes why the module at @p path has no export @p name, which its source
  /// defines, for the compiler that links against it here.
  VortexVM *noteLeftOut(std::string path, std::string name, std::string why) {
    leftOut_.insert_or_assign({std::move(path), std::move(name)},
                              std::move(why));
    return this;
  }
  [[nodiscard]] std::optional<std::string>
  whyLeftOut(const std::string &path, const std::string &name) const {
    const auto found = leftOut_.find({path, name});
    if (found == leftOut_.end()) return std::nullopt;
    return found->second;
  }

  // -- Program Assembly Helpers -----------------------------------------------
  CellRef mintOpcode(OpcodeKind op, std::string_view label = {});
  std::optional<CellRef> assembleSequence(std::span<const OpcodeKind> ops);
  void setOpcodeKind(CellRef opCell, OpcodeKind op);
  /// Remove, from every cell-keyed table, the entries keyed by a cell the
  /// arena no longer holds: what a failed compilation or a truncating end
  /// (rollback, failure, abandon) leaves. Exact after a truncation, because
  /// nothing was minted since, so a key names a cell still there or one gone.
  VortexVM *pruneAssemblyState();
  /// Erase @p cells as keys from every cell-keyed table, and the resume values
  /// whose token cell is one of them: the module ABI's call end, with the
  /// trampoline's ops and result slots, including the result-slot keys
  /// ReturnFrame leaves (§7.14). A few lookups per table.
  VortexVM *forgetCells(std::span<const CellRef> cells);
  /// After ArenaManifold::reclaim succeeded on a quiescent VM: clears the nine
  /// transient tables and rebuilds the nine persistent ones with every key and
  /// every cell an entry names renamed through @p reclaimed.moved, dropping an
  /// entry that names a dead cell. A payload two entries share (a stream
  /// vector, an iterator) is rewritten once and stays shared. Throws, changing
  /// nothing, unless isQuiescent().
  VortexVM *rekeyAfterReclaim(const Reclaimed &reclaimed);
  /// What the VM's persistent tables say about one cell the program minted: its
  /// instruction kind and its memo key. A release re-mints a cell the program's
  /// result keeps, so a table keyed by the old number would name nothing.
  struct CellRegistration {
    CellRef cell{};
    OpcodeKind kind{};
    std::optional<std::string> memoKey;
  };
  /// The registrations of @p cells that have one, read before the release that
  /// re-mints them (a cell with no instruction kind has none).
  [[nodiscard]] std::vector<CellRegistration>
  registrationsOf(std::span<const CellRef> cells) const;
  /// After a release and the re-mint that followed: registers each of
  /// @p registrations at the cell @p replacements gives its cell. The copy-out
  /// counterpart of rekeyAfterReclaim, over the two persistent tables a body
  /// is made of (opcodeMap_, memoizedOps_); a registration whose cell was not
  /// replaced (it kept its number) is left as it is.
  VortexVM *
  adoptRegistrations(std::span<const CellRegistration> registrations,
                     const std::unordered_map<CellRef, CellRef> &replacements);
  /// No choice point, active frame, guard, pending guard check or resume state,
  /// and no non-empty guard-scope or mutation-group stack: the control-state
  /// test the three binding sites share.
  [[nodiscard]] bool hasNoControlState() const noexcept {
    return !liveControlState().has_value();
  }
  /// hasNoControlState(), no cursor executing, no program counter at anything
  /// but a Halt or null, and no stream cursor that has not halted: what a
  /// collection needs before rekeyAfterReclaim, as snapshotBindings defines it
  /// with no allowed pending entry.
  [[nodiscard]] bool isQuiescent() const;
  /// Hands each cell-keyed table, with what VORTEX_VM_CELL_TABLES says about
  /// it, to @p visit(const CellTableRow &, const Table &), in macro order.
  template <class Visitor> void forEachCellKeyedTable(Visitor &&visit) const {
    VORTEX_VM_CELL_TABLES(VORTEX_VISIT_CELL_TABLE)
  }
  [[nodiscard]] std::optional<OpcodeKind> getOpcodeKind(CellRef opCell) const;
  [[nodiscard]] RuntimeBindingSnapshot snapshotBindings(
      std::optional<CellRef> allowedPendingEntry = std::nullopt) const;
  void restoreBindings(const RuntimeBindingSnapshot &snapshot);
  VortexVM *setBindingsLimits(LogicalBindingsLimits limits);
  [[nodiscard]] LogicalBindingsLimits bindingsLimits() const noexcept {
    return bindingsLimits_;
  }
  [[nodiscard]] std::expected<CellRef, BindingsDescriptorError>
  makeBindingsDescriptor(const RuntimeBindingSnapshot &snapshot);
  [[nodiscard]] std::expected<ParsedBindingsDescriptor, BindingsDescriptorError>
  bindingsDescriptor(CellRef root) const;
  /// P15's membership test (spec §6.5/M10): true only when @p opCell is
  /// *registered* in this context's opcodeMap_. getOpcodeKind decodes
  /// int64 content as a kind too — but only a map entry means a content
  /// write would desync the recorded kind, so the funnel's kind
  /// predicate tests membership, never decodability.
  [[nodiscard]] bool hasOpcodeKind(CellRef opCell) const {
    return opcodeMap_.contains(opCell);
  }
  /// Install or update this VM's kind predicate on the core's write funnel —
  /// P15's `opcodeMap_.contains(masterOf(cell))`. Repeated calls are
  /// idempotent and do not affect guards registered by other VMs.
  VortexVM *installWriteGuard();

  // -- P15 Image Re-Registration ----------------------------------------------
  /// §6.5/P15's registration pass — genesis step (b) (spec :2335-2343).
  /// opcodeMap_ is per-context and holds none of a folded image's op
  /// cells at any fresh-context bind — at the spawn-time injection as
  /// after resume — so the recorded instruction enumeration
  /// re-registers here. @p enumeration is the image record's ops rank:
  /// recorded cell positions, never a value scan (a scan of the band
  /// would claim dimConstant operand cells and put honest data inside
  /// the P15 refusal). The kind reads off each recorded cell's own
  /// asInt64 — safe for a recorded cell. Returns the count registered,
  /// or a named refusal when a member names no arena cell or carries
  /// no decodable kind.
  [[nodiscard]] std::expected<std::size_t, std::string>
  registerProgramOps(std::span<const CellRef> enumeration);

  // -- Cursor Creation & Process Scheduler ------------------------------------
  CellRef spawnCursor(CellRef entryOpcode, std::string_view name = {});
  [[nodiscard]] std::vector<CellRef> activeCursors() const;
  /// Unlink one cursor minted for speculative work: removes its
  /// home+d.cursors rank member and its cursorPC_ entry so the tick
  /// scheduler never steps it again. The cell itself stays — arena
  /// reclamation owns dead cells, as with any discarded mint.
  void disposeCursor(CellRef cursor);
  /// §5.2: unlink every home+d.cursors rank member other than @p keep — the
  /// dead twins earlier incarnations leave behind on a resumed image. Called
  /// at cursor spawn sites before further work can accrete another twin.
  void pruneCursors(CellRef keep);

  // -- Opt-In Memoization -----------------------------------------------------
  /// Opt @p opcode into memoization under @p memoKey. Only an opcode whose
  /// table row is memoizable may be opted in; the refusal names the opcode.
  /// The return is this VM, so the setter chains like the other VM mutators.
  [[nodiscard]] std::expected<VortexVM *, std::string>
  enableMemoization(CellRef opcode, std::string_view memoKey);
  [[nodiscard]] bool isMemoized(CellRef opcode) const;
  [[nodiscard]] std::optional<std::string> getMemoKey(CellRef opcode) const;

  // -- Vlog Logic Programming & Choice Points ---------------------------------
  void pushChoicePoint(std::optional<CellRef> cursor, CellRef altOp);
  bool backtrack(std::optional<CellRef> cursor);
  /// Pops choice points down to max(cutBarrier, cutFloor()).
  void cut(std::size_t cutBarrier = 0);
  /// The depth no cut pops below. A context entering a call or a stream pull
  /// raises it to just above its own choice point and restores it on exit, so
  /// a barrier-0 Cut in the callee cannot destroy the caller's choices and
  /// marks (module ABI §7.5); the context lowers it around its own unwinds.
  VortexVM *setCutFloor(std::size_t floor) noexcept;
  [[nodiscard]] std::size_t cutFloor() const noexcept { return cutFloor_; }
  /// Strict opcode decoding (ext.sandbox, PR-26). Off, a step decodes any
  /// Int64 cell in the opcode range as an opcode when the cell is not
  /// registered (getOpcodeKind), and a cell no decode names runs as Nop. On,
  /// a step whose cursor cell is not registered (mintOpcode, setOpcodeKind or
  /// registerProgramOps) fails with ExecutionResult::unregisteredOpcode, so
  /// a program cannot forge an opcode by writing a number into a cell it
  /// owns. The module ABI turns it on for the duration of a sandboxed call.
  VortexVM *setStrictOpcodes(bool strict) noexcept;
  [[nodiscard]] bool strictOpcodes() const noexcept { return strictOpcodes_; }
  /// Names @p owner the stream owner, or none, without touching the stream
  /// tables. The module ABI's LIFO entries (§7.5) each own the streams of
  /// their pooled cursor while they are innermost, so an inner entry's table
  /// rows are added to the outer entry's and never swap or wipe them, and the
  /// owner may change under choice points. Refused (std::runtime_error) while
  /// another cursor owns the streams and sits mid-graph, the rule step()
  /// applies to every cursor. requireStreamCursor keeps the stricter rule for
  /// a caller that does not declare its entries.
  VortexVM *setStreamOwner(std::optional<CellRef> owner);
  [[nodiscard]] std::optional<CellRef> streamOwner() const noexcept {
    return streamCursor_;
  }
  /// Restore and discard choice points owned by a failed, nonresumable request.
  /// The caller must immediately close the cursor before executing again.
  VortexVM *abortScopedChoices(CellRef cursor) noexcept;
  [[nodiscard]] std::size_t choiceDepth() const noexcept;
  [[nodiscard]] std::size_t scopedDepth() const noexcept { return 0; }
  void clearChoicePoints();
  VortexVM *setScopedChoiceLimits(ScopedChoiceLimits limits);
  [[nodiscard]] ScopedChoiceLimits scopedChoiceLimits() const noexcept {
    return scopedChoiceLimits_;
  }

  // -- Distributed / Intra-Node OR-Parallelism Extensions ---------------------
  // Tracking is opt-in; an oracle or cut observer also requires branch paths.
  VortexVM *setOraclePath(std::span<const std::uint16_t> path);
  VortexVM *setCurrentDeweyPath(std::span<const std::uint16_t> path);
  VortexVM *setDeweyTracking(bool enabled) noexcept {
    deweyTracking_ = enabled;
    return this;
  }
  [[nodiscard]] bool deweyTracking() const noexcept {
    return deweyTracking_ || !oraclePath_.empty() || bool(cutCallback_);
  }
  [[nodiscard]] std::span<const std::uint16_t>
  currentDeweyPath() const noexcept {
    return currentDeweyPath_;
  }
  [[nodiscard]] std::string currentDeweyKey() const {
    return formatDeweyPath(currentDeweyPath_);
  }
  [[nodiscard]] std::uint64_t totalCycles() const noexcept {
    return totalCycles_;
  }
  [[nodiscard]] std::span<const ChoicePoint> choiceStack() const noexcept {
    return choiceStack_;
  }
  [[nodiscard]] std::optional<ChoicePoint> stealNearRootChoicePoint();
  VortexVM *
  setCutCallback(std::function<void(std::string_view deweyPrefix)> cb);

  /// Track 4C/4E host-op interception: a `#`-labelled Nop is a stdlib
  /// host function descriptor, not an inert marker. When a handler is
  /// registered the step loop forwards the op cell and its rendered
  /// inputs to it and writes the returned values onto the output wing —
  /// the same contract `VortexStdLib::serviceHostOp(CellRef, args)` already
  /// honours for module-resident ops. Without a handler the cell stays
  /// a Nop (pre-interception behaviour).
  using HostOpHandler = std::function<std::vector<CellValue>(
      CellRef opcode, const std::vector<CellValue> &inputs)>;
  VortexVM *setHostOpHandler(HostOpHandler handler);
  // Whether a host-op handler (a WorkerContext's, say) is installed, so a
  // scoped caller can leave it in place rather than replace and clear it.
  [[nodiscard]] bool hasHostOpHandler() const noexcept {
    return static_cast<bool>(hostOp_);
  }
  [[nodiscard]] std::expected<VortexVM *, ScopedRefusal>
  setScopedEvaluationLimits(ScopedEvaluationLimits limits) {
    if (!limits.valid() || !scopedFrames_.empty())
      return std::unexpected(ScopedRefusal::ResourceLimit);
    scopeLimits_ = limits;
    return this;
  }
  /// Withdraw the host grant; ScopedEvaluate refuses until one is installed.
  [[nodiscard]] std::expected<VortexVM *, ScopedRefusal>
  revokeScopedEvaluationLimits() {
    if (!scopedFrames_.empty())
      return std::unexpected(ScopedRefusal::ResourceLimit);
    scopeLimits_.reset();
    return this;
  }
  [[nodiscard]] std::optional<ScopedEvaluationLimits>
  scopedEvaluationLimits() const noexcept {
    return scopeLimits_;
  }

  // -- Execution Lifecycle ----------------------------------------------------
  ExecutionResult step(CellRef cursor);
  /// How many steps are executing now: nonzero while an opcode body runs,
  /// above one inside a nested run. An entry that would run the VM from a
  /// service called by a step (a host routine, the module ABI entries)
  /// refuses with FaultKind::Reentrancy while it is nonzero (§7.9, PR-14).
  [[nodiscard]] std::size_t executingDepth() const noexcept {
    return executing_;
  }
  [[nodiscard]] bool executing() const noexcept { return executing_ != 0; }
  ExecutionResult run(CellRef cursor, std::size_t maxCycles = 100000,
                      std::stop_token stopToken = {});
  std::size_t stepScheduler(std::stop_token stopToken = {});

  // -- Cursor PC Tracking ----------------------------------------------------
  [[nodiscard]] std::optional<CellRef> getCursorOpcode(CellRef cursor) const;
  void setCursorOpcode(CellRef cursor, std::optional<CellRef> op);
  [[nodiscard]] std::expected<CellRef, FrameDescriptorError>
  makeFrameDescriptor(const FrameDescriptorSpec &spec);
  [[nodiscard]] std::expected<CellRef, FrameDescriptorError>
  reserveFrameDescriptor();
  [[nodiscard]] std::expected<VortexVM *, FrameDescriptorError>
  finalizeFrameDescriptor(CellRef reserved, const FrameDescriptorSpec &spec);
  [[nodiscard]] std::expected<FrameDescriptor, FrameDescriptorError>
  frameDescriptor(CellRef descriptor) const;
  VortexVM *setFrameLimits(FrameLimits limits);
  [[nodiscard]] std::size_t retainedGroupsReferences() const noexcept;

  /// Registers the provider RelationNext asks for `relation`; an empty
  /// function removes it. Providers are per relation name so the stdlib
  /// registry, a store and an arena can each register theirs without knowing
  /// of the others; the arity is the provider's to check. See RelationProvider
  /// for what a provider may not do. Host registration,
  /// not VM state: it is not trailed by backtracking.
  VortexVM *setRelationProvider(std::string relation,
                                RelationProvider provider);
  /// Offers the service @p name to programs that ask for it (HostRequest), or
  /// with an empty function no longer does; the one it replaces. A program
  /// that asks for a service no host offers fails, naming it. Host
  /// registration, not VM state: backtracking does not undo it.
  HostService setHostService(std::string name, HostService service);
  [[nodiscard]] bool offersHostService(const std::string &name) const {
    return hostServices_.contains(name);
  }
  /// The services a program may ask for now, each as a sandbox lists it
  /// (kHostServicePrefix and the name), or nothing for every one; the caller
  /// keeps the list while it is set. The module ABI sets it for the duration
  /// of a sandboxed call, beside the check it makes of the code: a program
  /// could write another name over its own text.
  std::optional<std::span<const std::string>> setAllowedHostServices(
      std::optional<std::span<const std::string>> services) noexcept {
    return std::exchange(allowedHostServices_, services);
  }
  /// The request the run of @p cursor waits for (ExecutionResult::waiting):
  /// the service, and the cells it was passed.
  struct PendingRequest {
    std::string service;
    std::vector<CellRef> arguments;
  };
  [[nodiscard]] std::optional<PendingRequest>
  pendingRequest(CellRef cursor) const;
  /// Answers that request with @p answer, a cell or none, so that the next
  /// run() of @p cursor goes on after it. An error when nothing waits there.
  std::expected<void, std::string> answerRequest(CellRef cursor,
                                                 std::optional<CellRef> answer);
  [[nodiscard]] FrameLimits frameLimits() const noexcept {
    return frameLimits_;
  }
  /// Host configuration, not VM state: it is not trailed by backtracking.
  VortexVM *setLazyLimits(const LazyLimits limits) noexcept {
    lazyLimits_ = limits;
    return this;
  }
  [[nodiscard]] LazyLimits lazyLimits() const noexcept { return lazyLimits_; }
  /// The ceilings a shape or path opcode holds to when it names none of its
  /// own, as std:shape's do. Host configuration, as the lazy limits are.
  VortexVM *setShapeLimits(const ShapeLimits &limits) noexcept {
    shapeLimits_ = limits;
    return this;
  }
  [[nodiscard]] const ShapeLimits &shapeLimits() const noexcept {
    return shapeLimits_;
  }
  /// Cumulative number of table entries InvokeFrame and ReturnFrame have
  /// copied or journalled so far. A frame's rollback cost must depend on what
  /// the frame changes, never on how many runs the VM has already finished;
  /// the frame tests read this to hold it to that.
  [[nodiscard]] std::size_t frameTableEntriesCopied() const noexcept {
    return frameProbe_.entries;
  }
  [[nodiscard]] std::expected<CellRef, ClosureDescriptorError>
  makeClosureDescriptor(const ClosureDescriptorSpec &spec);
  [[nodiscard]] std::expected<ParsedClosureDescriptor, ClosureDescriptorError>
  closureDescriptor(CellRef root) const;
  [[nodiscard]] std::expected<CellRef, ClosureDescriptorError>
  makeClosureValue(CellRef descriptor,
                   std::span<const std::vector<CellRef>> resolvedActuals);
  [[nodiscard]] std::expected<ClosureValue, ClosureDescriptorError>
  closureValue(CellRef root) const;
  /// What the current program has spent of the closure-creation caps
  /// (LogicalClosureLimits::maxValuesCreated and
  /// maxEnvironmentCellsCreated). The caps bound one program, not a VM:
  /// beginProgram() starts a program's count at nothing, so a host that keeps
  /// one VM across programs never accumulates, and the engine's own bookkeeping
  /// after a program (settle and reclaim move closures without running them)
  /// spends no program's budget.
  struct ClosureSpend {
    std::size_t values{};
    std::size_t environmentCells{};
  };
  [[nodiscard]] ClosureSpend closureSpend() const noexcept {
    return {.values           = closureValuesCreated_,
            .environmentCells = closureEnvironmentCellsCreated_};
  }
  VortexVM *restoreClosureSpend(const ClosureSpend spend) noexcept {
    closureValuesCreated_           = spend.values;
    closureEnvironmentCellsCreated_ = spend.environmentCells;
    return this;
  }
  VortexVM *beginProgram() noexcept { return restoreClosureSpend({}); }
  /// The cells a closure value names by integer reference: its descriptor, the
  /// descriptor's frame and presence cells, and every captured cell, each once,
  /// in record order. The value's own root and record cells are not listed.
  ///
  /// Read-only and charges no work: it never calls ArenaManifold::consumeWork()
  /// (closureValue() does, per record), so asking it from inside or around a
  /// run leaves the run's fuel, the arena's cells, links and trail untouched.
  /// Its own walk is bounded by closureLimits() record and byte caps instead.
  /// It refuses, naming the form, for a cell that is not a closure value or
  /// whose records are malformed; a caller must then treat the value as
  /// unknown.
  [[nodiscard]] std::expected<std::vector<CellRef>, ClosureDescriptorError>
  closureReferences(CellRef root) const;
  VortexVM *setClosureLimits(LogicalClosureLimits limits);
  [[nodiscard]] LogicalClosureLimits closureLimits() const noexcept {
    return closureLimits_;
  }
  VortexVM *setGuardLimits(GuardLimits limits);
  [[nodiscard]] GuardLimits guardLimits() const noexcept {
    return guardLimits_;
  }
  VortexVM *setProjectionLimits(ProjectionLimits limits);
  [[nodiscard]] ProjectionLimits projectionLimits() const noexcept {
    return projectionLimits_;
  }
  /// Includes runtime state retained by choice snapshots.
  [[nodiscard]] bool hasActiveGuards() const noexcept;
  [[nodiscard]] std::vector<RuntimeGuardRef>
  ownedParticipatingGuards(CellRef cursor, std::uint64_t activationId) const;
  [[nodiscard]] bool hasOwnedMutationGroup(CellRef cursor,
                                           std::uint64_t activationId) const;
  [[nodiscard]] std::size_t activationDepth(CellRef cursor) const noexcept;
  [[nodiscard]] bool hasActiveFrames() const noexcept;
  [[nodiscard]] bool hasLiveGroupsState() const noexcept;
  [[nodiscard]] std::optional<CellRef> resultCell(CellRef cursor,
                                                  CellRef slot) const;
  [[nodiscard]] std::vector<CellRef> resultCells(CellRef cursor,
                                                 CellRef slot) const;
  /// The cell handle produced in an opcode output slot, when that output is a
  /// structural reference such as the result of a Link read.
  [[nodiscard]] std::optional<CellRef>
  cellReferenceOf(CellRef outputSlot) const;
  /// Resolve a result slot while retaining ordinary scalar cells and omitting
  /// explicit missing structural results.
  [[nodiscard]] std::optional<CellRef> resultCell(CellRef slot) const;
  /// Resolve a scalar or stream register as zero or more cell identities.
  [[nodiscard]] std::vector<CellRef> resultCells(CellRef slot) const;
  /// Visit a register's current cell identities without retaining them.
  /// The callback must not mutate VM register maps.
  void
  forEachResultCell(CellRef slot,
                    gleditor::cpp26::function_ref<void(CellRef)> visitor) const;
  using ContractCoordinator =
      std::optional<std::reference_wrapper<xanadu::MultiStoreCoordinator>>;
  VortexVM *setContractCoordinator(xanadu::MultiStoreCoordinator &coordinator);
  VortexVM *setContractCoordinator(ContractCoordinator coordinator);
  [[nodiscard]] ContractCoordinator contractCoordinator() const noexcept;
  /// The executor MatchContract and RequireContract run through
  /// (contract_executor.hpp). It must outlive the VM; none installed makes
  /// both opcodes refuse with MissingService.
  VortexVM *setContractExecutor(const ContractExecutor &executor);
  [[nodiscard]] bool hasContractExecutor() const noexcept {
    return contractExecutor_ != nullptr;
  }
  /// ext.linked-calls (OAF-23): answers a LinkedCall's binding record (the
  /// cell its operand 0 references) with the callee's frame or closure
  /// descriptor, or nullopt when the link does not resolve. The context that
  /// holds the module rank installs it; the VM learns no ABI type, so a
  /// refusal is the context's to type. None installed makes LinkedCall refuse
  /// by name.
  using LinkResolver = std::function<std::optional<CellRef>(CellRef binding)>;
  VortexVM *setLinkResolver(const LinkResolver &resolver);
  [[nodiscard]] bool hasLinkResolver() const noexcept {
    return static_cast<bool>(linkResolver_);
  }
  /// ext.linked-calls, LinkedValue: answers the op's flags, the cell its
  /// operand 1 references and its payload namespace with the value cell, or
  /// nullopt when the link does not resolve or the running instance holds no
  /// copy of the value. Installed by the context, as the link resolver is;
  /// none installed makes LinkedValue refuse by name.
  using ValueLinker = std::function<std::optional<CellRef>(
      std::int64_t flags, CellRef target, std::string_view payload)>;
  VortexVM *setValueLinker(const ValueLinker &linker);
  /// Why an image call refused, and the steps it took before it did.
  struct ImageLinkFailure {
    std::string message;
    std::optional<FaultKind> kind;
    std::uint64_t steps{0};
  };
  /// ext.linked-calls, image callees: a LinkedCall or LinkedCallEach whose
  /// resolved descriptor is neither a frame nor a closure descriptor names
  /// code that runs from an instance's image (a wing-bound routine or
  /// generator, or a fragment). The VM runs it on the calling cursor, from
  /// the op this plan names, with its arguments already written to its
  /// inputs; the plan says where its turn ends and what it answers there.
  /// @p endOp is the alternative of a collecting call's sentinel.
  struct ImageCallPlan {
    CellRef entry;
    CellRef endOp;
    ImageCallStop stop{ImageCallStop::Yield};
    /// Where a Halt or Yield stop ends the turn; absent, any Halt does.
    std::optional<CellRef> stopOp;
    std::optional<CellRef> item;
    std::vector<CellRef> outputs;
    CellRef image;
    std::string what;
    /// A predicate call: see ImageCall::solution and ImageCall::open.
    bool solution{false};
    std::vector<CellRef> open{};
    /// The cells of the callee that the VM writes the arguments to, once the
    /// call has begun.
    std::vector<CellRef> inputs{};
  };
  /// The context checks a call into image code (the link, the calling
  /// instance's image, its sandbox), makes ready what @p arguments need, and
  /// answers the plan. None installed makes such a call refuse by name.
  /// @p lazyAnswer: the call takes an answer that is lazy, or holds lazy
  /// parts, as it is (callAnswerLazy).
  using ImageLinkPlanner =
      std::function<std::expected<ImageCallPlan, ImageLinkFailure>(
          CellRef binding, const std::vector<ImageArgument> &arguments,
          bool lazyAnswer)>;
  VortexVM *setImageLinkPlanner(const ImageLinkPlanner &planner);
  /// A plain run has no instance whose image an image callee could run in:
  /// the context makes a scratch instance of @p module (and its closure)
  /// for it, before the run, and throws it away when the run that used it
  /// ends. Answers why it cannot, or nothing. None installed refuses.
  using PlainImagePreparer =
      std::function<std::optional<std::string>(CellRef module)>;
  VortexVM *setPlainImagePreparer(const PlainImagePreparer &preparer);
  [[nodiscard]] std::optional<std::string> preparePlainImage(CellRef module);
  /// A plain run's LinkedValue of a value with state (kLinkedValueInstance):
  /// the context makes, before the run, the scratch instance of the module
  /// @p binding links and its own cell for the value @p payload names there.
  /// Answers why it cannot, or nothing. None installed refuses.
  using PlainValuePreparer = std::function<std::optional<std::string>(
      CellRef binding, std::string_view payload)>;
  VortexVM *setPlainValuePreparer(const PlainValuePreparer &preparer);
  [[nodiscard]] std::optional<std::string>
  preparePlainValue(CellRef binding, std::string_view payload);
  /// ext.lazy: whether the code of a lazy value whose closure is made from
  /// @p descriptor may run now. The context answers for code that belongs to a
  /// module: one that was revoked or superseded since it handed the value over,
  /// or that the running instance's sandbox does not cover, refuses. Asked each
  /// time a body is about to run, and never for a value already evaluated. None
  /// installed allows every body.
  using LazyOwnerCheck =
      std::function<std::optional<ImageLinkFailure>(CellRef descriptor)>;
  VortexVM *setLazyOwnerCheck(const LazyOwnerCheck &check);
  /// Called when an outermost run() returns (one not nested in a step).
  using RunEndHook = std::function<void()>;
  VortexVM *setRunEndHook(const RunEndHook &hook);
  /// While one stands, the runs made under it end together, when it goes: for
  /// a caller that reads a run's answer by running more code, as VLACE's lazy
  /// values need.
  class RunGroup {
  public:
    explicit RunGroup(VortexVM &vm);
    RunGroup(const RunGroup &)            = delete;
    RunGroup &operator=(const RunGroup &) = delete;
    ~RunGroup();

  private:
    VortexVM &vm_;
  };
  /// How many LinkedCallEach calls into image code are running on @p cursor.
  [[nodiscard]] std::size_t imageCallDepth(CellRef cursor) const noexcept;
  /// The lazy value @p cell is, seen through the variables bound to it, or
  /// nullopt when it is an ordinary value (lazy_value.hpp).
  [[nodiscard]] std::optional<LazyCell> lazyCell(CellRef cell) const;
  /// The cells a finished lazy value remembers: the memo its +d.thunk names.
  [[nodiscard]] std::vector<CellRef> lazyMemo(const LazyCell &lazy) const;
  /// The one value @p cell stands for when nothing has to run to read it: the
  /// cell itself, or a finished lazy value's memo. nullopt for a lazy value
  /// that has not been evaluated, and for one that holds no or many values.
  [[nodiscard]] std::optional<CellRef> settledValue(CellRef cell) const;
  /// What @p cell stands for in a language that holds a term, a function or a
  /// lazy value as a reference in a cell of its own (lazyHeldOperand): the one
  /// it names, or @p cell itself.
  [[nodiscard]] CellRef heldValue(CellRef cell) const;
  /// A fresh suspended lazy value whose body is the closure @p code, which
  /// takes no argument: what Delay makes.
  [[nodiscard]] CellRef makeLazy(CellRef code);
  /// Gives @p lazy, a cell with no body yet, the body @p code, which other lazy
  /// values may have too.
  void linkLazyCode(CellRef lazy, CellRef code);
  /// How many times a Force ran a body whose value it had already remembered
  /// once, and backtracking had taken back; and how many bodies ran at all.
  /// The measure of what undoing memos costs (design, rule 6).
  struct LazyCounts {
    std::uint64_t bodies{0};
    std::uint64_t repeated{0};
  };
  [[nodiscard]] LazyCounts lazyCounts() const noexcept { return lazyCounts_; }
  /// Counts repeats from here on, which keeps the cells it has seen
  /// evaluated; off by default, when only bodies are counted.
  VortexVM *countLazyRepeats(bool on);
  [[nodiscard]] bool hasResumeState(CellRef cursor) const noexcept;
  [[nodiscard]] bool hasResumeState() const noexcept;
  /// Whether a write stands that backtracking to an open choice point would do
  /// again (copyStands).
  [[nodiscard]] bool hasStandingWrites() const noexcept;
  /// Forgets those, for a host that gives a run up and only wants its cells
  /// back.
  VortexVM *dropStandingWrites() noexcept;

  // -- Pipeline Execution Helper ----------------------------------------------
  /// Runs the preprocessing/postprocessing chain off a parameter cell.
  /// A P15 refusal inside a pipeline op's body or at either writeback
  /// surfaces as the same typed `success=false` the step loop returns
  /// (spec §6.5); pre-P15 failures inside the chain keep the legacy
  /// swallowed-failure shape.
  [[nodiscard]] ExecutionResult runPipeline(CellRef paramCell);

private:
  /// Hash for opcodeLabels_, so a string_view label finds its entry without
  /// building a std::string on every mint.
  struct OpcodeLabelHash {
    using is_transparent = void;
    std::size_t operator()(const std::string_view text) const noexcept {
      return std::hash<std::string_view>{}(text);
    }
  };
  /// One scratch copy of each opcode label, shared by every op cell that
  /// carries it: a compiled agent names thousands of ops with a few dozen
  /// labels, and a copy per op filled an upgrade's scratch cap. An entry is a
  /// hint only: mintOpcode reuses it when the arena still holds that text at
  /// that span, and interns afresh otherwise, so a rollback that truncates
  /// scratch or a compaction that moves it never yields a wrong label.
  std::unordered_map<std::string, xanadu::PrimediaSpan, OpcodeLabelHash,
                     std::equal_to<>>
      opcodeLabels_;
  ExecutionResult executeClosureOpcode(OpcodeKind kind, CellRef opcode,
                                       CellRef cursor);
  ExecutionResult executeFrameOpcode(OpcodeKind kind, CellRef opcode,
                                     CellRef cursor);
  /// LinkedCall (ext.linked-calls): resolves operand 0's binding record
  /// through the link resolver, then runs the callee's own path, an
  /// InvokeFrame for a frame descriptor or a capture-free CreateClosure and
  /// an ApplyClosure for a closure descriptor.
  ExecutionResult executeLinkedCall(CellRef opcode, CellRef cursor,
                                    bool each = false);
  /// Force, ForceDeep and UnifyLazy (ext.lazy); vortex_lazy.cpp.
  ExecutionResult executeLazyOpcode(OpcodeKind kind, CellRef opcode,
                                    CellRef cursor);
  /// What asking for a value came to: its cells, or none yet, because its
  /// body has been started and the op runs again when it returns.
  struct LazyAnswer {
    bool ready{false};
    std::vector<CellRef> cells;
  };
  /// The value of @p cell for the op @p run is, starting its body when it has
  /// one to run. @p slot is the op's result slot, which the body answers in.
  std::expected<LazyAnswer, ExecutionResult>
  demand(LazyRun &run, CellRef cell, CellRef slot, CellRef cursor);
  /// Every lazy cell in @p chain becomes finished, with @p cells as its value.
  void settleLazy(std::span<const CellRef> chain,
                  std::span<const CellRef> cells);
  /// ForceDeep's walk: whether it is finished, or a body has been started.
  std::expected<bool, ExecutionResult> forceParts(LazyRun &run, CellRef slot,
                                                  CellRef cursor);
  [[nodiscard]] static std::int64_t nextLazyEpoch() noexcept;
  /// The innermost lazy run on @p cursor, or nullptr.
  [[nodiscard]] const LazyRun *lazyRun(CellRef cursor) const noexcept;
  /// Throws LazyBodyFailed when backtracking on @p cursor would leave the
  /// body of a Force in Trap mode.
  void refuseTrappedFailure(CellRef cursor) const;
  ExecutionResult stepImpl(CellRef cursor);
  ExecutionResult invokeFramePrepared(
      CellRef descriptorCell, std::span<const PreparedFrameArgument> arguments,
      std::span<const CellRef> resultSlots, CellRef cursor,
      std::optional<CellRef> continuation, std::optional<CellRef> failureOp);
  ExecutionResult invokeFramePrepared(
      CellRef descriptorCell, std::span<const std::vector<CellRef>> arguments,
      std::span<const CellRef> resultSlots, CellRef cursor,
      std::optional<CellRef> continuation, std::optional<CellRef> failureOp);
  /// InvokeFrame once the descriptor at @p descriptorCell is parsed, so a
  /// caller that has already read it (every call reads it to check its
  /// actuals) does not read it again. @p expectedKinds is empty for an
  /// ordinary call; a tail call that adapts the result kind passes the kinds
  /// its caller reads (ActivationFrame::expectedKinds).
  ExecutionResult
  invokeFramePrepared(CellRef descriptorCell, const FrameDescriptor &descriptor,
                      std::span<const PreparedFrameArgument> arguments,
                      std::span<const CellRef> resultSlots, CellRef cursor,
                      std::optional<CellRef> continuation,
                      std::optional<CellRef> failureOp,
                      std::span<const FramePortKind> expectedKinds = {});
  /// The actuals of a call by cell lists, as typed frame arguments, or why
  /// they do not fit @p descriptor. @p who names the opcode in a refusal.
  [[nodiscard]] static std::expected<std::vector<PreparedFrameArgument>,
                                     std::string>
  prepareFrameArguments(const FrameDescriptor &descriptor,
                        std::span<const std::vector<CellRef>> arguments,
                        std::string_view who);
  /// The journalled pop of a cursor's top activation frame: the one routine
  /// ReturnFrame and the tail calls share, defined in
  /// vortex_frame_journal.hpp.
  struct FrameJournal;
  /// ext.tail-call (OAF-25): replaces @p cursor's active frame with a call of
  /// @p descriptorCell, handing it the replaced frame's result slots and
  /// continuation. The callee's result ports must match the replaced frame's
  /// in count and kind, except that a Cell-result callee may replace a
  /// Stream-result frame (ext.tail-call.cell-result): its result is then
  /// returned as a stream. A refusal or a failure leaves the VM as it was; the
  /// definition is vortex_tail_call.cpp. @p who names the opcode in a refusal.
  ExecutionResult
  tailInvokeFramePrepared(CellRef descriptorCell, const FrameDescriptor &callee,
                          std::span<const PreparedFrameArgument> arguments,
                          CellRef cursor, std::optional<CellRef> failureOp,
                          std::string_view who);
  /// The active frame a tail call would replace, or why it may not: a tail
  /// call never skips a frame's postconditions (design §8.2).
  [[nodiscard]] std::expected<std::shared_ptr<const ActivationFrame>,
                              std::string>
  tailTarget(CellRef cursor, std::string_view who) const;
  ExecutionResult executeGuardOpcode(OpcodeKind kind, CellRef opcode,
                                     CellRef cursor);
  ExecutionResult executeMutationScopeOpcode(OpcodeKind kind, CellRef opcode,
                                             CellRef cursor);
  GuardDriveResult driveGuardValidation(CellRef cursor, CellRef resumeOpcode,
                                        RuntimeGuardStack guards);
  void trimGuardScopes(CellRef cursor, std::uint64_t ownerActivation);
  void abortOwnedMutationGroups(CellRef cursor,
                                std::optional<std::uint64_t> owner) noexcept;
  void removeValidatedGuardObligations(CellRef cursor,
                                       std::span<const RuntimeGuardRef> guards);
  [[nodiscard]] bool mutationGroupActive(CellRef cursor) const noexcept;
  [[nodiscard]] bool hasPendingGuardValidation(CellRef cursor) const noexcept;
  [[nodiscard]] std::vector<RuntimeGuardRef> activeGuards(CellRef cursor) const;
  [[nodiscard]] std::optional<std::uint64_t>
  currentActivationId(CellRef cursor) const;
  [[nodiscard]] CellRef runtimeSlot(CellRef slot) const;
  /// The value of @p cell, a program cell an op reaches along a rank and not
  /// as an operand: the running frame's own copy when it is one of its locals.
  [[nodiscard]] std::optional<CellValue> renderFrameCell(CellRef cell) const;
  [[nodiscard]] bool isGroupsPort(CellRef slot) const;
  [[nodiscard]] std::vector<CellRef> inputsOf(CellRef opcode) const;
  [[nodiscard]] std::vector<CellRef> outputsOf(CellRef opcode) const;
  ExecutionResult prepareTypeContract(OpcodeKind kind, CellRef opcode);
  [[nodiscard]] std::optional<ExecutionResult>
  haltOperandRefusal(CellRef halt) const;
  ExecutionResult executeResumeInit(CellRef opcode,
                                    const std::vector<CellValue> &inputs,
                                    std::optional<CellRef> cursor);
  ExecutionResult executeResumeSet(CellRef opcode,
                                   const std::vector<CellValue> &inputs,
                                   std::optional<CellRef> cursor);
  [[nodiscard]] std::optional<CellValue>
  resumeValueForInput(CellRef input) const;
  [[nodiscard]] std::optional<CellValue>
  resumeValueForToken(CellRef tokenCell, std::uint64_t tokenId) const;
  void clearResumeState(CellRef cursor) noexcept;
  void pruneResumeState() noexcept;
  ExecutionResult executeVqlCompare(CellRef opcode,
                                    std::vector<CellValue> &outputs);
  ExecutionResult executeScalarToText(CellRef opcode,
                                      std::vector<CellValue> &outputs);
  ExecutionResult executeVqlAdd(CellRef opcode,
                                std::vector<CellValue> &outputs);
  ExecutionResult executeBoxScalar(CellRef opcode,
                                   std::vector<CellValue> &outputs);
  ExecutionResult executeCurrentTimestamp(CellRef opcode,
                                          std::vector<CellValue> &outputs);
  ExecutionResult executeProbeLink(CellRef opcode,
                                   std::vector<CellValue> &outputs);
  ExecutionResult executeRelationNext(CellRef opcode);
  ExecutionResult executeMaskLinks(CellRef opcode,
                                   std::vector<CellValue> &outputs);
  ExecutionResult executeMaskProbe(CellRef opcode,
                                   std::vector<CellValue> &outputs);
  ExecutionResult executeCellOfInt(CellRef opcode,
                                   std::vector<CellValue> &outputs);
  ExecutionResult executeEpochOfCell(CellRef opcode,
                                     std::vector<CellValue> &outputs);
  ExecutionResult executeMakeReference(CellRef opcode,
                                       std::vector<CellValue> &outputs);
  ExecutionResult executeCellOfReference(CellRef opcode,
                                         std::vector<CellValue> &outputs);
  ExecutionResult executeFreshnessOfCell(CellRef opcode,
                                         std::vector<CellValue> &outputs);
  /// One more VM cycle for the running step; false when run()'s budget cannot
  /// pay it, the same exhaustion run() ends in.
  [[nodiscard]] bool chargeCycle() noexcept;
  ExecutionResult executeShapeHolds(CellRef opcode,
                                    std::vector<CellValue> &outputs);
  /// The body of ApplyShape (vortex_apply_shape.cpp), given its operand and
  /// output registers by the stream dispatcher.
  ExecutionResult executeApplyShape(CellRef opcode,
                                    const std::vector<CellRef> &inputs,
                                    const std::vector<CellRef> &slots);
  /// The body of ShapeProject (vortex_shape_project.cpp), given its operand
  /// and output registers by the stream dispatcher.
  ExecutionResult executeShapeProject(CellRef opcode,
                                      const std::vector<CellRef> &inputs,
                                      const std::vector<CellRef> &slots);
  /// The cell a shape or path opcode's handle operand names, read through the
  /// table's handleOperand: the operand is the handle's own cell, or a
  /// reference slot a CellOfInt resolved. No number is read as a handle, so
  /// there is no birth-operation check to make: a cell the arena holds is a
  /// cell. nullopt when the operand is absent or names no cell of this arena.
  [[nodiscard]] std::optional<CellRef>
  handleCellOf(OpcodeKind kind, const std::vector<CellRef> &inputs) const;
  /// The dimension the @p nth dimension operand of @p kind (the table's
  /// `dimensionOperands`) names: the cell the operand is, or the one an
  /// instruction computed into it. A dimension is a cell, never a number, so
  /// nullopt means the operand is absent or names no cell of this arena.
  [[nodiscard]] std::optional<DimRef>
  dimensionOperand(OpcodeKind kind, const std::vector<CellRef> &inCells,
                   std::size_t nth = 0) const;
  /// The same for the dimension of the @p group'th (dimension, ...) group of a
  /// variadic tail (the table's `groupDimensionOperand`).
  [[nodiscard]] std::optional<DimRef>
  groupDimensionOperand(OpcodeKind kind, const std::vector<CellRef> &inCells,
                        std::size_t group) const;
  /// What the two shape-handle stream opcodes (ApplyShape, ShapeProject) take
  /// after their subjects: the handle's cell and the three ceilings.
  struct ShapeOperands {
    CellRef handle{};
    ShapeLimits limits;
  };
  /// The rule, depth and path-step ceilings a shape opcode with the operands
  /// @p inputs is held to: the three after the handle, or this VM's own when
  /// it has none. Nothing when one is not a count.
  [[nodiscard]] std::optional<ShapeLimits>
  shapeCeilings(const std::vector<CellRef> &inputs) const;
  /// Checks the operand and output registers of the stream opcode called
  /// @p name (two or five inputs, one output that aliases none, no memo,
  /// conditions or pipelines) and reads the handle and ceilings; the refusal,
  /// by name, when one is wrong or the handle operand names no cell of this
  /// arena.
  [[nodiscard]] std::expected<ShapeOperands, std::string>
  readShapeOperands(OpcodeKind kind, CellRef opcode,
                    const std::vector<CellRef> &inputs,
                    const std::vector<CellRef> &slots);
  /// Copies the topology @p selection picks from the subjects @p input names
  /// and answers the copies in @p slot, charging one cycle for each cell
  /// copied. The body ProjectTopology and ShapeProject share, so what they
  /// copy and what it costs cannot differ.
  ExecutionResult projectStream(CellRef input, const EdgeSelection &selection,
                                CellRef slot, std::string_view name);
  ExecutionResult executeIntOfCell(CellRef opcode,
                                   std::vector<CellValue> &outputs);
  /// One directed link a mask would remove from the owner.
  struct MaskRemoval {
    DimRef dimension;
    DimVector direction;
  };
  /// What a MaskLinks-shaped operand list asks of its owner, resolved and
  /// validated but not applied; `name` prefixes every refusal so each opcode
  /// reports under its own name. A probe skips the store-ref index dimension
  /// even with no rules; the mask keeps refusing that case.
  struct MaskPlan {
    CellRef owner;
    std::optional<std::uint32_t> foreignSpace;
    std::vector<MaskRemoval> removals;
  };
  [[nodiscard]] std::expected<MaskPlan, Refusal>
  planMaskRemovals(OpcodeKind kind, const std::vector<CellRef> &inputs,
                   bool alwaysSkipStoreRefIndex);
  /// The planner proper, over an already resolved owner and rule table, so a
  /// reader that holds its masks as data (ShapeHolds) asks the question the
  /// operand-list form asks without minting operand cells.
  /// Applies @p plan's removals to its owner all-or-nothing; the refusal, by
  /// @p name, when one cannot be written. The one writer MaskLinks and
  /// ApplyShape share, so the mask they apply cannot differ.
  [[nodiscard]] std::optional<Refusal> removeMaskedLinks(std::string_view name,
                                                         const MaskPlan &plan);
  [[nodiscard]] std::expected<MaskPlan, Refusal>
  planMaskRemovalsFor(std::string_view name, CellRef owner, bool defaultKeep,
                      const std::unordered_map<DimRef, std::uint8_t> &rules,
                      bool alwaysSkipStoreRefIndex);
  ExecutionResult executeClosureOpcodeBody(OpcodeKind kind, CellRef opcode,
                                           CellRef cursor);
  /// One application of a closure, resolved: the part of ApplyClosure that
  /// ApplyLens shares, so a lens's callback runs exactly as the same closure
  /// would run applied by hand (arity, capture and cycle charging included).
  struct ClosureApplication {
    /// The opcode's spelling in refusals.
    std::string_view who;
    CellRef handle{};
    ClosureCallMode mode{ClosureCallMode::Explicit};
    /// The cell the mode was read from, for an AnswerMode input; none for a
    /// call that takes a fully evaluated answer.
    std::optional<CellRef> modeCell{std::nullopt};
    /// The slot of the hidden context stream; none for a call with none.
    std::optional<CellRef> context;
    std::span<const CellRef> arguments;
    /// One slot per argument holding its label; null when every argument is
    /// positional.
    const std::vector<CellRef> *nameSlots{nullptr};
    /// TailApplyClosure: the closure's frame replaces the active frame, and
    /// the outputs passed are that frame's result slots.
    bool tail{false};
  };
  ExecutionResult applyClosureValue(const ClosureApplication &application,
                                    const std::vector<CellRef> &outputs,
                                    CellRef opcode, CellRef cursor,
                                    std::optional<CellRef> continuation);
  /// ApplyLens (opcode 104); vortex_apply_lens.cpp.
  ExecutionResult executeApplyLens(CellRef opcode, CellRef cursor,
                                   const std::vector<CellRef> &inputs,
                                   const std::vector<CellRef> &outputs,
                                   std::optional<CellRef> continuation);
  ExecutionResult executeRestoreBindings(CellRef opcode, CellRef cursor);
  ExecutionResult executeProbeNamedLink(CellRef opcode,
                                        std::vector<CellValue> &outputs);
  ExecutionResult executeTypeContract(OpcodeKind kind, CellRef opcode,
                                      std::vector<CellValue> &outputs);
  xanadu::MultiStoreCoordinator *contractCoordinator_{nullptr};
  const ContractExecutor *contractExecutor_{nullptr};
  LinkResolver linkResolver_;
  ValueLinker valueLinker_;
  ImageLinkPlanner imageLinkPlanner_;
  PlainImagePreparer plainImagePreparer_;
  PlainValuePreparer plainValuePreparer_;
  LazyOwnerCheck lazyOwnerCheck_;
  RunEndHook runEndHook_;
  /// The running state of a lazy value whose body this run started. A new
  /// one for each outermost run, and never one another VM used, so a value
  /// left running by a run that stopped reads as suspended.
  std::int64_t lazyEpoch_{nextLazyEpoch()};
  LazyCounts lazyCounts_;
  std::optional<
      std::unordered_map<CellRef, std::optional<ArenaManifold::ReleaseEpoch>>>
      lazySeen_;
  /// How many run() calls are on the C++ stack.
  std::size_t runDepth_{0};
  /// Open collections (collecting image calls and Collects), per cursor,
  /// innermost last.
  std::unordered_map<CellRef, std::vector<Collection>> collections_;
  /// The identity of the choice point backtracking last resumed at.
  std::uint64_t lastBacktrackedChoice_{0};
  /// The original of the value the running Resolve answers, when it is a copy
  /// (origin.hpp): its output becomes a copy too.
  std::optional<CellRef> resolvedOrigin_;
  /// Image calls' combinations still to run, by their choice point's
  /// identity; kept outside the choice snapshots, as collections are.
  std::unordered_map<std::uint64_t, ImageCallResume> imageCallResumes_;
  /// The writes that stand, since the oldest choice point, in order. Each
  /// choice point knows how many there were before it, and after those each
  /// cell has one.
  std::vector<StandingWrite> standing_;
  /// Notes that what @p cell holds now stands.
  void noteStanding(CellRef cell);
  /// Before backtracking to @p choice, at depth @p depth, releases its cells:
  /// copies what the writes that stand name and it would take.
  void keepStanding(const ChoicePoint &choice, std::size_t depth);
  /// After it: does those writes again.
  void redoStanding(std::size_t tail, std::size_t depth);
  /// After a cut or a redo: leaves each cell its latest write.
  void mergeStanding();
  /// The ops minted while a choice point was open, in mint order: a run mints
  /// the trampolines its calls enter through. Backtracking that releases one
  /// drops its registration (forgetReleasedOps), or the number would refuse
  /// writes as an instruction once something else is minted at it.
  std::vector<CellRef> opsUnderChoice_;
  void forgetReleasedOps();
  /// A call into image code: checks and plans it, makes it live on
  /// @p cursor and starts the callee there. A collecting call first pushes
  /// the sentinel its callee's exhaustion lands on.
  ExecutionResult enterImageLinkCall(CellRef opcode, CellRef cursor,
                                     CellRef binding,
                                     const std::vector<CellRef> &inputs,
                                     const std::vector<CellRef> &outputs,
                                     std::optional<CellRef> continuation,
                                     bool collect);
  /// What the step on @p cursor at @p op does for a call into image code:
  /// a collecting call's callee exhausted (its answers go to the caller), or
  /// the live call's callee at the end of its turn (its answer goes to the
  /// caller, or aside for a collecting call, which resumes the callee).
  /// Nothing when neither.
  std::optional<ExecutionResult> imageCallStep(CellRef cursor,
                                               std::optional<CellRef> op);
  /// ext.linked-calls, Collect: opens a collection on @p cursor behind a
  /// sentinel whose alternative is its end.
  ExecutionResult executeCollect(CellRef opcode, std::optional<CellRef> cursor,
                                 const std::vector<CellValue> &inputs);
  /// ext.linked-calls, Keep: adds the cells @p opcode's operands name to the
  /// innermost open collection on @p cursor; at its limit, backtracks to its
  /// sentinel. Sets @p jumped when it does.
  ExecutionResult executeKeep(CellRef opcode, std::optional<CellRef> cursor,
                              bool &jumped);
  /// ext.linked-calls, LinkedValue: asks the value linker for the value and
  /// answers a reference to it in @p outputs.
  ExecutionResult executeLinkedValue(CellRef opcode,
                                     const std::vector<CellValue> &inputs,
                                     std::vector<CellValue> &outputs);
  /// What the HostRequest @p opcode asks now; nothing when it is ill-formed.
  [[nodiscard]] std::optional<PendingRequest> requestOf(CellRef opcode) const;
  ExecutionResult executeHostRequest(CellRef opcode,
                                     std::vector<CellValue> &outputs);
  /// The live image calls on @p cursor, or nullptr.
  [[nodiscard]] const ImageCallStack *liveImageCalls(CellRef cursor) const;
  /// The choice depth below which the code running on the active cursor may
  /// not cut: the base of the image call or the lazy body it is inside, if
  /// any, whichever is innermost.
  [[nodiscard]] std::size_t calleeCutFloor() const noexcept;
  friend class ContractContext;
  struct ResumeValue {
    CellRef tokenCell;
    CellRef outputSlot;
    CellRef cursor;
    CellValue value{std::int64_t{0}};
  };
  // Resume values are VM control state, deliberately not part of a
  // ChoicePoint snapshot. Only token references in cellReferences_ backtrack.
  // The pair (resumeValues_, resumeTokenIds_) is a row of
  // VORTEX_VM_CELL_TABLES.
  using ResumeValueMap = std::unordered_map<std::uint64_t, ResumeValue>;
  std::uint64_t nextResumeTokenId_{1};
  std::optional<CellRef> activeCursor_;
  struct ScopedAssignment {
    CellRef cell;
    std::optional<std::size_t> parent;
    bool assigned;
    bool required;
  };
  struct ScopedFrame {
    CellRef cursor{};
    CellRef completion{};
    CellRef destination{};
    CellRef frame{};
    std::optional<CellRef> successor;
    std::optional<CellRef> stack;
    zigzag::Mark mark;
    std::size_t choiceFloor{};
    std::size_t steps{};
    bool completionArmed{false};
    std::vector<std::uint16_t> dewey;
    std::vector<std::uint16_t> oracle;
    std::size_t oracleCursor{};
    ScopedEvaluationLimits limits;
    std::shared_ptr<ScopedEvaluationBudget> budget;
    ScopeDescriptor descriptor;
    std::unordered_set<CellRef> graph;
    std::unordered_set<CellRef> readable;
    std::unordered_set<CellRef> writable;
    std::map<std::string, CellRef> pins;
    // Publication replaces this owned record graph; its old cells cannot
    // become escaped references, even when independently caller-pinned.
    std::unordered_set<CellRef> publicationProtected;
    // Pre-mark caller cells reached from a pin, with every root reaching
    // them. The scope can never relink caller cells, so a reached cell stays
    // reachable and the record may only grow; backtracking needs no trail.
    std::unordered_multimap<CellRef, std::string> reach;
    std::unordered_map<CellRef, CellRef> bindingTargets;
    std::unordered_map<CellRef, ScopeType> bindingTypes;
    std::vector<ScopedAssignment> assignments;
    std::unordered_map<CellRef, std::size_t> assignmentIndex;
    std::vector<std::size_t> assignmentTrail;
  };
  std::vector<ScopedFrame> scopedFrames_;
  std::optional<ScopedEvaluationLimits> scopeLimits_;
  bool scopedCut_{false};
  ExecutionResult enterScope(CellRef cursor, CellRef opcode);
  ExecutionResult stepScope(CellRef cursor);
  ExecutionResult
  finishScope(ScopedOutcome outcome,
              std::optional<ScopedRefusal> refusal = std::nullopt);
  ExecutionResult refuseScopes(ScopedRefusal refusal);
  void assignScopedValue(ScopedFrame &frame, CellRef cell, ScopeCodec &codec);
  void restoreScopedAssignments(std::size_t tail) noexcept;
  void requireScopedPublicationStable(CellRef target, ScopeCodec &codec) const;
  ExecutionResult stepScopedStructure(ScopedFrame &frame, ScopeCodec &codec,
                                      OpcodeKind kind, CellRef op,
                                      const std::vector<CellRef> &in,
                                      const std::vector<CellRef> &out,
                                      CellRef cursor);
  void verifyScope(ScopedFrame &frame, ScopeCodec &codec, CellRef entry,
                   CellRef frameRegister, CellRef args, CellRef descriptor);
  // Internal execution phases
  /// The clause's verdict, or the typed refusal of a scope that cannot run
  /// without an owning cursor.
  [[nodiscard]] std::expected<bool, ExecutionResult>
  evaluateCondition(CellRef clause, const std::vector<CellValue> &oldInputs,
                    const std::vector<CellValue> &outputs);

  ExecutionResult executeOpcodeBody(OpcodeKind kind, CellRef opcode,
                                    const std::vector<CellValue> &inputs,
                                    std::vector<CellValue> &outputs,
                                    std::optional<CellRef> cursor,
                                    bool &jumped);
  ExecutionResult runOpcodeBody(OpcodeKind kind, CellRef opcode,
                                const std::vector<CellValue> &inputs,
                                std::vector<CellValue> &outputs,
                                std::optional<CellRef> cursor, bool &jumped);
  ExecutionResult executeStreamOpcode(OpcodeKind kind, CellRef opcode,
                                      std::vector<CellValue> &outputs,
                                      std::optional<CellRef> cursor);
  ExecutionResult executeCellRefCopy(OpcodeKind kind, CellRef opcode,
                                     std::vector<CellValue> &outputs);
  void requireStreamCursor(CellRef cursor);
  /// forEachCellKeyedTable with the tables writable, for the sites that edit
  /// every table alike.
  template <class Visitor> void forEachCellKeyedTableMut(Visitor &&visit) {
    VORTEX_VM_CELL_TABLES(VORTEX_VISIT_CELL_TABLE)
  }
  /// Which clause of hasNoControlState() fails, so each binding site keeps
  /// its own refusal text.
  enum class LiveControl : std::uint8_t { Control, GuardScope, MutationGroup };
  [[nodiscard]] std::optional<LiveControl> liveControlState() const noexcept;
  /// Swaps every Restored table with @p saved's, which the caller is about to
  /// drop: the restore that backtrack, abortOwnedMutationGroups and
  /// abortScopedChoices share. Prunes resume state after, as each did.
  void restoreFrom(ChoicePoint &&saved) noexcept;
  /// The StreamGroup tables, which change hands with the stream cursor.
  struct StreamOwnership {
#define VORTEX_STREAM_FIELD(member, field, type, cls, restore, group, backing) \
  VORTEX_CELL_TABLE_##group(type field;)
    VORTEX_VM_CELL_TABLES(VORTEX_STREAM_FIELD)
#undef VORTEX_STREAM_FIELD
  };
  /// A copy of the StreamGroup tables, counting its entries in the frame probe.
  [[nodiscard]] StreamOwnership copyStreamOwnership();
  void swapStreamOwnership(StreamOwnership &other) noexcept;
  void clearStreamOwnership() noexcept;
  /// Erase @p backing from the BackingKeyed tables, as closing a cursor does
  /// for each of its frames' backing cells.
  void eraseBackingKey(CellRef backing);
  void pushChoicePointImpl(std::optional<CellRef> cursor, CellRef altOp,
                           bool scoped);
  [[nodiscard]] bool hasScopedChoices() const noexcept;
  [[nodiscard]] bool
  scopedChoicesOwnedBy(std::optional<CellRef> cursor) const noexcept;
  void enforceScopedChoiceBudget(bool addScoped);
  void clearTypedRegister(CellRef slot);
  /// Copies everything the register @p from holds into the register @p to.
  void copyRegister(CellRef from, CellRef to);
  /// Keeps on @p frame what the registers of the body of @p head hold
  /// (bodyLocalsDimensionName), so that a body that is running when it is
  /// called finds them again.
  void keepBodyLocals(CellRef frame, CellRef head);
  /// Gives the registers that @p frame kept what they held.
  void restoreBodyLocals(CellRef frame);
  void writeCellReferences(std::span<const CellRef> outputSlots,
                           const std::vector<CellValue> &values,
                           bool preserveTypedRegisters = false);
  /// Write one output the way its value says: a reference is published (the
  /// slot names the cell and holds a reference cell), anything else is a plain
  /// value and drops any reference the slot carried. Decided per value, not
  /// per opcode, so an opcode that yields a cell only sometimes (Resolve) needs
  /// no table flag.
  std::optional<CellRef> writeOutput(CellRef slot, const CellValue &value,
                                     WriteFault *fault);
  /// The cell operand @p index of an instruction names as a reference: the
  /// target a producer published for it, or the one a reference cell holds.
  /// nullopt for an operand that is any other value.
  [[nodiscard]] std::optional<CellRef>
  referenceOperand(const std::vector<CellRef> &operands,
                   std::size_t index) const;
  /// FieldSet's P39 payload-mark license: mark or clear the written slot.
  void syncFieldPayloadMark(CellRef member,
                            const std::vector<CellValue> &inputs);
  /// The value of the argument of @p term that fills field @p field, for Find
  /// and FieldSet. Names are read through Vlog::fieldNameOf, so there is one
  /// definition of a field, and a term is read as Vlog builds it: arguments off
  /// +d.grab.
  [[nodiscard]] std::optional<CellRef> fieldMemberOf(CellRef term,
                                                     std::string_view field);
  [[nodiscard]] CellValue inputValue(CellRef input) const;
  /// The instruction @p kind's control-target operand names: the operand
  /// itself, or the instruction a JumpIndirect's reference cell names. Nothing
  /// else is a target, so a number written there finds none.
  [[nodiscard]] std::optional<CellRef>
  controlTargetCell(OpcodeKind kind, std::span<const CellRef> inCells) const;
  /// The fail instruction a string-scanning opcode names at operand @p at:
  /// the operand itself, when it is an instruction. Nothing else is a target.
  [[nodiscard]] std::optional<CellRef> scanFailTarget(CellRef opcode,
                                                      std::size_t at) const;
  /// Home's string-scanning cursor rank (d.scan), minted on first use.
  DimRef scanDim();

  VortexCore &core_;
  std::optional<DimRef> scanDim_;
#define VORTEX_VM_MEMBER(member, field, type, cls, restore, group, backing)    \
  type member;
  VORTEX_VM_CELL_TABLES(VORTEX_VM_MEMBER)
#undef VORTEX_VM_MEMBER
  /// Restate a cursor's own cell as its program counter: a reference cell
  /// naming the instruction, or an empty cell when the cursor has halted.
  void writeCursorCell(CellRef cursor, std::optional<CellRef> pc);
  GuardLimits guardLimits_;
  ProjectionLimits projectionLimits_;
  std::uint64_t nextActivationId_{1};
  std::uint64_t nextMutationGroupId_{1};
  std::uint64_t nextChoiceId_{1};
  FrameLimits frameLimits_;
  LazyLimits lazyLimits_;
  ShapeLimits shapeLimits_;
  std::shared_ptr<RetainedGroupsAccounting> retainedGroupsAccounting_{
      std::make_shared<RetainedGroupsAccounting>(
          frameLimits_.maxRetainedGroupsReferences)};
  bool relationProviderActive_{false};
  /// Steps on the C++ stack; see executingDepth().
  std::size_t executing_{0};
  struct ExecutingScope {
    std::size_t &depth;
    explicit ExecutingScope(std::size_t &counter) noexcept : depth(counter) {
      ++depth;
    }
    ~ExecutingScope() { --depth; }
    ExecutingScope(const ExecutingScope &)            = delete;
    ExecutingScope &operator=(const ExecutingScope &) = delete;
  };
  /// A provider is held in a struct of this namespace, not as the bare
  /// std::function: libc++ looks for == on the map's iterators in the classes
  /// their template arguments name, and the function type's std::expected
  /// result then brings in an operator== whose constraint recurses through
  /// std::optional's and stops the build.
  struct HeldRelationProvider {
    RelationProvider call;
  };
  std::unordered_map<std::string, HeldRelationProvider> relationProviders_;
  /// Held the same way as a relation provider, for the same reason: a
  /// HostService's std::expected result would otherwise reach the map's
  /// iterator comparisons.
  struct HeldHostService {
    HostService call;
  };
  std::unordered_map<std::string, HeldHostService> hostServices_;
  std::optional<std::span<const std::string>> allowedHostServices_;
  LogicalClosureLimits closureLimits_;
  std::size_t closureValuesCreated_{};
  std::size_t closureEnvironmentCellsCreated_{};
  LogicalBindingsLimits bindingsLimits_;
  std::size_t bindingRestores_{};
  std::size_t bindingSlotsRestored_{};
  std::size_t bindingReferencesRestored_{};
  ScopedChoiceLimits scopedChoiceLimits_;
  std::size_t frameBackingCellsAllocated_{};
  /// Counts the entries frame opcodes copy or journal and carries the test
  /// failpoint; inert unless a test arms it through FrameTestAccess.
  FrameProbe frameProbe_;
  std::vector<ChoicePoint> choiceStack_;
  std::size_t cutFloor_{0};
  bool strictOpcodes_{false};
  std::vector<std::uint16_t> currentDeweyPath_;
  std::vector<std::uint16_t> oraclePath_;
  std::size_t oracleCursor_{0};
  bool deweyTracking_{false};
  std::uint64_t totalCycles_{0};
  /// Cycles an opcode charged beyond the step's own, and how many more the
  /// running step may charge before run()'s budget is spent. run() sets the
  /// room and folds the surcharge into its count, so work an opcode does in
  /// proportion to its input stays under the one budget; a step called
  /// directly has no room set and is unmetered, as it is without run().
  std::uint64_t cycleSurcharge_{0};
  std::optional<std::uint64_t> cycleRoom_;
  std::function<void(std::string_view deweyPrefix)> cutCallback_;
  HostOpHandler hostOp_;
  /// Module path and name to why the module does not export it (noteLeftOut).
  std::map<std::pair<std::string, std::string>, std::string> leftOut_;
};

} // namespace zigzag::vortex

#endif // COMMON_XANADU_VORTEX_VM_HPP
