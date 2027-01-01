/**
 * @file vortex_core.hpp
 * @brief Core runtime engine and zzstructure manifold primitives for Vortex.
 *
 * Implements the single-primitive invariant (link and value), deterministic
 * system genesis, the dual-wing parameter calling convention, parameter
 * preprocessing and postprocessing pipelines along +d.spin, Design by
 * Contract assertions along d.contract, and ephemeral island pinning
 * along d.pinning-cursors.
 */
#ifndef COMMON_XANADU_VORTEX_CORE_HPP
#define COMMON_XANADU_VORTEX_CORE_HPP

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <expected>
#include <functional>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>

#include "common/xanadu/vortex/fault_kind.hpp"
#include "common/xanadu/vortex/lazy_value.hpp"
#include "common/xanadu/vortex/origin.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"
#include "common/xanadu/zigzag/budget_exhausted.hpp"
#include "common/xanadu/zigzag/cell_views.hpp"
#include "common/xanadu/zigzag/vlog.hpp"

namespace zigzag::vortex {

/// A cell as a value. It crosses the host/VM boundary and sits in a bound
/// variable as a reference cell (an OpHandle), never as the Int64 that
/// happens to be its number: a number can be mistaken for data and survives
/// promotion and export unrelocated, a reference cannot and does not.
struct CellReference {
  CellRef cell{};
  friend bool operator==(const CellReference &,
                         const CellReference &) = default;
};

/// No cell, no number, no text: what a read that found nothing answers. A
/// type of its own rather than std::monostate, because monostate is what a
/// default-constructed variant holds, so an uninitialised CellValue would read
/// as a deliberate answer. It is a value, so it survives a memo hit, a copy and
/// every path that moves only the value.
struct Absent {
  friend bool operator==(const Absent &, const Absent &) = default;
};

using CellValue = std::variant<std::string, double, std::int64_t, bool,
                               CellReference, Absent>;

/// How an absent value reads where a value is shown. Never "false": a person
/// reading a result must be able to tell a cell that holds false from no cell.
inline constexpr std::string_view absentText{"absent"};

/// What an opcode or stdlib routine answers when it has no cell to give. It is
/// false to the truth test (Not and BranchFalseCell read it so, which keeps
/// compiled code working) and nothing else: IsAbsent alone tells it from a cell
/// that holds false, 0 or "". No Int64 (0 included) means "no cell".
[[nodiscard]] inline CellValue absentAnswer() { return CellValue{Absent{}}; }

/// A fresh reference cell naming @p reference's cell. A reference to a cell
/// the arena does not hold is a caller's error, told by name, not a number
/// stored in its place.
inline CellRef makeReferenceCell(ArenaManifold &arena,
                                 const CellReference &reference) {
  const auto made = arena.makeReference(reference.cell);
  if (!made)
    throw std::invalid_argument("a reference names cell " +
                                std::to_string(reference.cell) +
                                ", which the arena does not hold");
  return *made;
}

/// A fresh cell holding @p value: text as content, a number or boolean as a
/// scalar cell, a reference as a reference cell. Absent is refused: it is the
/// lack of a cell, so a cell minted to hold it would be the sentinel it
/// replaces. A slot that already exists records it through writeValue.
inline CellRef makeValueCell(ArenaManifold &arena, const CellValue &value) {
  return std::visit(
      [&arena](const auto &held) -> CellRef {
        using T = std::decay_t<decltype(held)>;
        if constexpr (std::is_same_v<T, Absent>)
          throw std::invalid_argument(
              "absent names no cell, so no cell is minted to hold it");
        else if constexpr (std::is_same_v<T, std::string>)
          return arena.makeCell(held);
        else if constexpr (std::is_same_v<T, CellReference>)
          return makeReferenceCell(arena, held);
        else
          return arena.makeScalarCell(held);
      },
      value);
}

/// The rank on a fragment's descriptor of the registers that its body reads
/// after code it calls. RunCall keeps what they hold on the frame it pushes and
/// Return gives it back, so a body may call itself. A d.vortex name: the links
/// are the engine's, and a value kept or copied goes without them.
inline constexpr std::string_view bodyLocalsDimensionName =
    "d.vortex.body-locals";

/**
 * @brief System dimension coordinates minted deterministically off home.
 */
struct SystemDimensions {
  /// Every system coordinate is required. `runtimeObjectClaim` is optional
  /// because a caller may deliberately have no runtime-object claim, not
  /// because its absence is a noCell sentinel.
  SystemDimensions(DimRef grabDim, DimRef stepDim, DimRef spinDim,
                   DimRef stackDim, DimRef contractDim, DimRef cloneDim,
                   DimRef cursorsDim, DimRef cacheDim, DimRef varsDim,
                   DimRef symbolsDim, DimRef valuesDim,
                   DimRef pinningCursorsDim, DimRef nameDim, DimRef roleDim,
                   DimRef dimsDim, DimRef stdlibDim, DimRef clauseDim,
                   DimRef storesDim, DimRef absentDim, DimRef openDim,
                   DimRef varNameDim, DimRef fragmentResultDim,
                   DimRef fragmentProducedDim,
                   std::optional<DimRef> runtimeObjectClaimDim)
      : grab(grabDim), step(stepDim), spin(spinDim), stack(stackDim),
        contract(contractDim), clone(cloneDim), cursors(cursorsDim),
        cache(cacheDim), vars(varsDim), symbols(symbolsDim), values(valuesDim),
        pinningCursors(pinningCursorsDim), name(nameDim), role(roleDim),
        dims(dimsDim), stdlib(stdlibDim), clause(clauseDim), stores(storesDim),
        absent(absentDim), open(openDim), varName(varNameDim),
        fragmentResult(fragmentResultDim),
        fragmentProduced(fragmentProducedDim),
        runtimeObjectClaim(runtimeObjectClaimDim) {
    const auto require = [](const DimRef dim, const char *name) {
      if (!present(dim))
        throw std::invalid_argument(std::string("SystemDimensions requires ") +
                                    name);
    };
    require(grab, "d.grab");
    require(step, "d.step");
    require(spin, "d.spin");
    require(stack, "d.stack");
    require(contract, "d.contract");
    require(clone, "d.clone");
    require(cursors, "d.cursors");
    require(cache, "d.cache");
    require(vars, "d.vars");
    require(symbols, "d.symbols");
    require(values, "d.values");
    require(pinningCursors, "d.pinning-cursors");
    require(name, "d.name");
    require(role, "d.role");
    require(dims, "d.dims");
    require(stdlib, "d.stdlib");
    require(clause, "d.clause");
    require(stores, "d.stores");
    require(absent, "d.absent");
    require(open, "d.open");
    require(varName, "d.var-name");
    require(fragmentResult, "d.fragment-result");
    require(fragmentProduced, "d.fragment-produced");
    if (runtimeObjectClaim && !present(*runtimeObjectClaim))
      throw std::invalid_argument(
          "SystemDimensions runtimeObjectClaim must be present or absent");
  }

  DimRef grab;     ///< Parameter wings (-d.grab = outputs, +d.grab = inputs)
  DimRef step;     ///< Parameter chaining along rank
  DimRef spin;     ///< Process instruction stream
  DimRef stack;    ///< Call frame stack
  DimRef contract; ///< Design by Contract (-d.contract = require,
                   ///< +d.contract = ensure)
  DimRef clone;    ///< Clone rank (shared identity)
  DimRef cursors;  ///< Process scheduler manifold
  DimRef cache;    ///< Memoization cache rank on pinned islands
  DimRef vars;     ///< Scope variable names (Vlog variables)
  DimRef symbols;  ///< Module symbol rank: a module's exported
                   ///< symbols hang here, never on the variable rank
  DimRef values;   ///< Scope bound values
  DimRef pinningCursors; ///< Pinned subgraph root set rank
  DimRef name;           ///< Thread, pin, and store naming rank
  DimRef role;           ///< Store and cell role classification rank
  DimRef dims;           ///< Dimension directory rank off home
  DimRef stdlib;         ///< Standard library module directory rank off home
  DimRef clause;         ///< Clause database rank off predicate cells (Vlog)
  DimRef stores;         ///< Multi-store connection rank off home
  DimRef absent;         ///< A stored cell that links to itself along it holds
                         ///< Absent: no value, no new on-disk ValueKind
  DimRef open;           ///< Rank of open terms: they match a subset of fields
  DimRef varName;        ///< A logic variable's display name (Vlog), apart
                         ///< from d.name which labels a term's fields
  // The dynamic-fragment result protocol RunResume reads: a fragment head's
  // descriptor names its result and produced records along these. Each role
  // is a dimension, not a text key on d.vars, so a record is found by cell
  // identity. The other fields a frontend writes on its fragments are its own
  // dimensions (VAgent's FragmentRecordDims), not the core's.
  DimRef fragmentResult;   ///< descriptor → result record (RunResume)
  DimRef fragmentProduced; ///< descriptor → produced record (RunResume)
  std::optional<DimRef> runtimeObjectClaim;
};

/// The roles a relation answers in place of a word. A role is told apart by
/// its cell (VortexCore::roleCell), minted once at genesis, so two queries'
/// answers compare equal; its spelling exists only as that cell's text.
enum class SystemRole : std::uint8_t {
  Precondition,
  Postcondition,
  Input,
  Output,
};

inline constexpr std::array<SystemRole, 4> kSystemRoles{
    SystemRole::Precondition, SystemRole::Postcondition, SystemRole::Input,
    SystemRole::Output};

/// The one place a role's name is written.
[[nodiscard]] constexpr std::string_view
roleName(const SystemRole role) noexcept {
  switch (role) {
  case SystemRole::Precondition:
    return "precondition";
  case SystemRole::Postcondition:
    return "postcondition";
  case SystemRole::Input:
    return "input";
  case SystemRole::Output:
    return "output";
  }
  return {};
}

/// The fault a refusal carries: its kind and, for a Budget fault, the counter
/// that ran out where the site said (nullopt: it did not).
struct FaultCause {
  FaultKind kind;
  std::optional<BudgetDimension> dimension;

  // Implicit, so a site that has only a kind (a contract refusal, an untyped
  // budget) still writes `.fault = FaultKind::Budget`.
  constexpr FaultCause(
      const FaultKind faultKind,
      const std::optional<BudgetDimension> budget = std::nullopt) noexcept
      : kind(faultKind), dimension(budget) {}

  friend constexpr bool operator==(const FaultCause &,
                                   const FaultCause &) noexcept = default;
  friend constexpr bool operator==(const FaultCause &cause,
                                   const FaultKind faultKind) noexcept {
    return cause.kind == faultKind;
  }
};

/// A refusal on its way to becoming an ExecutionResult: the words for display
/// and, separately, the kind a consumer may dispatch on.
struct Refusal {
  std::string message;
  std::optional<FaultCause> fault;
};

/// VortexStdLib::runHostRoutine (and every module ABI entry) refused because
/// the VM is executing a step: a service that calls back into the VM is
/// stoppable only where the VM holds the depth (module ABI §7.9, PR-14).
class ReentrancyRefused : public std::runtime_error {
public:
  using std::runtime_error::runtime_error;
};

/// The fault a caught exception stands for: Budget, with the dimension the
/// throw site named, for a BudgetExhausted; Reentrancy for a
/// ReentrancyRefused; none for anything else.
[[nodiscard]] inline std::optional<FaultCause>
faultOf(const std::exception &cause) noexcept {
  if (const auto *budget =
          dynamic_cast<const zigzag::BudgetExhausted *>(&cause))
    return FaultCause{FaultKind::Budget, budget->dimension()};
  if (dynamic_cast<const ReentrancyRefused *>(&cause) != nullptr)
    return FaultCause{FaultKind::Reentrancy};
  if (dynamic_cast<const LazyBodyFailed *>(&cause) != nullptr)
    return FaultCause{FaultKind::LazyFailed};
  return std::nullopt;
}

enum class ScopedRefusal : std::uint8_t {
  InvalidOperands,
  InvalidSchema,
  InvalidGraph,
  InvalidScopedCompletion,
  CutBelowFloor,
  ResourceLimit,
  TypeMismatch,
  PublicationFailed,
  CallbackFault,
  Cancelled,
  CursorOwnership
};

struct ExecutionResult {
  bool success{true};
  ContractViolationKind contractViolation{ContractViolationKind::None};
  std::optional<CellRef> failingClause;
  /// For display only; no consumer may classify a failure by its text.
  std::string errorMessage;
  /// Set by the site that refused, because a message cannot be dispatched on:
  /// wording changes, and a front end that sniffs it breaks silently. A Budget
  /// fault carries the dimension where its site named one.
  std::optional<FaultCause> fault;
  /// run() stopped because its stop token was requested. Cancellation is not a
  /// fault kind: the module ABI turns this into its Cancelled outcome.
  bool stopped{false};
  /// run() stopped at a HostRequest whose host answers later: the run goes on
  /// after VortexVM::answerRequest. To a caller that cannot wait it is the
  /// failure the message says.
  bool waiting{false};
  /// VM steps run() charged before it returned, surcharges included. Zero for
  /// a result that did not come from run().
  std::uint64_t steps{0};
  /// Set when strict opcode decoding (VortexVM::setStrictOpcodes) stopped the
  /// step: the cursor's cell, which is not a registered opcode. The fault is
  /// Refused; the module ABI reports it as OpcodeForbidden.
  std::optional<CellRef> unregisteredOpcode;
  /// Set when a scoped evaluation (OpcodeKind::ScopedEvaluate) refused.
  std::optional<ScopedRefusal> scopedRefusal;

  /// The kind of refusal, whether it was stored in @c fault or implied by a
  /// contract violation.
  [[nodiscard]] std::optional<FaultKind> faultKind() const noexcept {
    if (fault) return fault->kind;
    if (contractViolation != ContractViolationKind::None)
      return FaultKind::Contract;
    return std::nullopt;
  }

  [[nodiscard]] bool budgetExhausted() const noexcept {
    return faultKind() == FaultKind::Budget;
  }

  /// The counter a Budget fault ran out of, when its site said.
  [[nodiscard]] std::optional<BudgetDimension>
  budgetDimension() const noexcept {
    return fault && fault->kind == FaultKind::Budget ? fault->dimension
                                                     : std::nullopt;
  }

  /// A failed result whose cause is a spent budget. @p dimension is required
  /// so every stop says whether it knows its counter.
  [[nodiscard]] static ExecutionResult
  budgetFailure(std::string message, std::optional<BudgetDimension> dimension,
                std::optional<CellRef> clause = std::nullopt) {
    return {.success       = false,
            .failingClause = clause,
            .errorMessage  = std::move(message),
            .fault         = FaultCause{FaultKind::Budget, dimension}};
  }

  /// A failed result carrying @p refusal's words and kind.
  [[nodiscard]] static ExecutionResult
  refused(Refusal refusal, std::optional<CellRef> clause = std::nullopt) {
    return {.success       = false,
            .failingClause = clause,
            .errorMessage  = std::move(refusal.message),
            .fault         = refusal.fault};
  }

  /// Marks this failure as a spent budget. Chains, so a failing site reads
  /// `return fail("... limit exceeded").spentBudget();`.
  ExecutionResult &&spentBudget(const std::optional<BudgetDimension> dimension =
                                    std::nullopt) && noexcept {
    fault = FaultCause{FaultKind::Budget, dimension};
    return std::move(*this);
  }

  /// Types a failure built from a caught exception: a BudgetExhausted becomes
  /// a Budget fault; anything else stays untyped.
  ExecutionResult &&causedBy(const std::exception &cause) && noexcept {
    if (const auto kind = faultOf(cause)) fault = *kind;
    return std::move(*this);
  }
};

/**
 * @brief The typed arm of a writeValue/splice refusal (P15).
 *
 * The funnel's other nullopt — "the arena cannot reach the target" —
 * carries no fault; a write *refused* by the installed kind predicate
 * names why through this channel so each call site can surface a typed
 * `success=false` ExecutionResult.
 */
enum class WriteFault : std::uint8_t {
  /// No refusal — either the write landed or the target is simply not
  /// an arena cell (the legacy nullopt arm).
  None,
  /// The VM-installed kind predicate claimed the target's resolved
  /// clone master: the cell is opcodeMap_-registered, so restating its
  /// content would desync the registered kind (spec §6.5/M10). Fresh
  /// cells are never claimed — an unregistered cell's content is its
  /// kind and cannot desync.
  OpcodeKind,
};

/**
 * @brief Resolves [offset, length] ranges with negative index support.
 * Negative offsets and lengths count from the end of the content.
 */
inline std::pair<std::size_t, std::size_t>
resolve_range(std::size_t size, std::int64_t offset,
              std::optional<std::int64_t> length) {
  const auto signed_size = static_cast<std::int64_t>(size);
  std::int64_t from      = (offset < 0) ? signed_size + offset : offset;
  from                   = std::clamp<std::int64_t>(from, 0, signed_size);

  // Clamp positive lengths before adding to avoid overflowing the endpoint.
  std::int64_t to = signed_size;
  if (length) {
    if (*length < 0)
      to = signed_size + *length + 1;
    else if (*length < signed_size - from)
      to = from + *length;
  }
  to = std::clamp<std::int64_t>(to, from, signed_size);

  return {static_cast<std::size_t>(from), static_cast<std::size_t>(to - from)};
}

/**
 * The operand a wing slot names. A slot is a reference cell (an OpHandle) whose
 * target is the operand, so a shared operand is named by as many slots as read
 * it and export and promote follow the slot to it like any other reference.
 * This is the one decode of a slot: every reader goes through it.
 *
 * Anything that is not a reference cell, including an Int64 holding a number,
 * is nullopt, and the caller refuses it by name. It says what the cell names,
 * not whether that cell is live; a caller that needs the target to exist adds
 * `arena.contains(*target)`.
 */
[[nodiscard]] std::optional<CellRef> slotTarget(const ArenaManifold &arena,
                                                CellRef slot) noexcept;

/// A new slot cell naming @p target: the one writer of a slot, so the reader
/// above and this stay a pair. Throws std::invalid_argument when the arena
/// holds no such cell, because a slot that names nothing is a program that
/// cannot run or be persisted.
[[nodiscard]] CellRef makeSlot(ArenaManifold &arena, CellRef target);

/// Every reference cell (OpHandle) the arena holds that names a cell of the
/// arena: the operand slots of its programs and every other handle a layer made
/// without a marker. A handle naming something outside the arena (an operation
/// of a store) is not one of them. A caller that
/// promotes a program passes these as PromotionBudget::relocatedHandles, the
/// promote-side twin of export's rule that a reference cell is relocated by
/// what it names, so the two roads agree on what a reference is.
[[nodiscard]] std::vector<CellRef> referenceHandles(const ArenaManifold &arena);

/// What an Int64 cell that carries a cell number as data names. Not a wing
/// slot or a record field, which are reference cells: only the convention
/// cells the VM reads as numbers remain (stage 4 of
/// design/projects/vortex-operand-references.md converts them). No writer: the
/// numbers are minted by the compiler's emitter and the var-slot stores.
[[nodiscard]] std::optional<CellRef> cellNumber(const ArenaManifold &arena,
                                                CellRef cell) noexcept;

/**
 * @class VortexCore
 * @brief High-performance spatial runtime engine operating over an
 * ArenaManifold.
 */
class VortexCore {
public:
  explicit VortexCore(ArenaManifold &arena);

  // -- System Genesis ---------------------------------------------------------
  [[nodiscard]] CellRef home() const noexcept { return home_; }
  [[nodiscard]] const SystemDimensions &dims() const noexcept {
    if (!dims_) std::abort();
    // The explicit check above is the construction invariant.
    return *dims_; // NOLINT(bugprone-unchecked-optional-access)
  }

  /// The canonical cell of @p role: a rank along d.role off home, minted with
  /// the system dimensions so it is the same cell for every query on a core.
  [[nodiscard]] CellRef roleCell(const SystemRole role) const noexcept {
    return roles_[static_cast<std::size_t>(role)];
  }
  /// The role @p cell is, when it is one of the canonical role cells.
  [[nodiscard]] std::optional<SystemRole>
  roleOf(const CellRef cell) const noexcept {
    for (const SystemRole role : kSystemRoles)
      if (roleCell(role) == cell) return role;
    return std::nullopt;
  }

  /// A Vlog over this core's arena with every dimension genesis minted, so the
  /// VM, the stdlib and the front ends all construct terms of one shape: named
  /// and open terms included. Built here so no caller can leave one out.
  [[nodiscard]] zigzag::Vlog vlog() {
    const auto &d = dims();
    zigzag::Vlog made{
        arena_, d.clone,   d.grab,
        d.step, d.vars,    d.name,
        d.open, d.varName, findOrMintDimension(zigzag::kNilDimension)};
    if (const auto thunk = thunkDimension())
      made.lazy = zigzag::Vlog::Lazy{.dim = *thunk, .done = lazyDone};
    return made;
  }
  [[nodiscard]] ArenaManifold &arena() noexcept { return arena_; }
  [[nodiscard]] const ArenaManifold &arena() const noexcept { return arena_; }

  /// The dimension a lazy value names its code or its memo on (d.thunk,
  /// lazy_value.hpp), when this arena has one. It is looked for once and
  /// remembered, since every Force and every lazy-aware reader asks; one that
  /// a release took away is not answered for.
  [[nodiscard]] std::optional<DimRef> thunkDimension() const;
  /// The same, minting it when there is none.
  DimRef mintThunkDimension();

  // -- Copies of another language's values (origin.hpp) ----------------------
  /// The cell @p copy was made from, when it is a copy that names one and that
  /// cell still holds what was copied: a cell given another value since, as
  /// the one a generator answers in is, is no longer what the copy stands for.
  [[nodiscard]] std::optional<CellRef> originOf(CellRef copy) const;
  /// The dimension that names it, when this arena has one.
  [[nodiscard]] std::optional<DimRef> originDimension() const;
  /// Has @p copy name @p original, or the cell that one was made from.
  void setOrigin(CellRef copy, CellRef original);

  // -- The Single-Primitive Core ----------------------------------------------
  /// Read the neighbour along a dimension, or nullopt when there is none.
  [[nodiscard]] std::optional<CellRef> readLink(CellRef cell, DimRef dim,
                                                DimVector dir) const;
  [[nodiscard]] std::optional<CellRef> readLink(CellRef cell,
                                                DirectedDim target) const {
    return readLink(cell, target.dim, target.dir);
  }
  [[nodiscard]] std::optional<CellRef> readLink(CellRef cell, DimRef dim,
                                                bool negward) const {
    return readLink(cell, dim, fromNegward(negward));
  }
  /// Establish a link to an existing cell.
  std::optional<CellRef> setLink(CellRef cell, DimRef dim, DimVector dir,
                                 CellRef target);
  std::optional<CellRef> setLink(CellRef cell, DirectedDim target,
                                 CellRef linkTarget) {
    return setLink(cell, target.dim, target.dir, linkTarget);
  }
  std::optional<CellRef> setLink(CellRef cell, DimRef dim, bool negward,
                                 CellRef target) {
    return setLink(cell, dim, fromNegward(negward), target);
  }
  /// Mint a fresh cell and link it to this position.
  std::optional<CellRef> allocateLink(CellRef cell, DimRef dim, DimVector dir);
  std::optional<CellRef> allocateLink(CellRef cell, DirectedDim target) {
    return allocateLink(cell, target.dim, target.dir);
  }
  std::optional<CellRef> allocateLink(CellRef cell, DimRef dim, bool negward) {
    return allocateLink(cell, dim, fromNegward(negward));
  }
  /// Sever a link and return the former neighbour, if one existed.
  std::optional<CellRef> isolateLink(CellRef cell, DimRef dim, DimVector dir);
  std::optional<CellRef> isolateLink(CellRef cell, DirectedDim target) {
    return isolateLink(cell, target.dim, target.dir);
  }
  std::optional<CellRef> isolateLink(CellRef cell, DimRef dim, bool negward) {
    return isolateLink(cell, dim, fromNegward(negward));
  }

  /**
   * @brief Reads, slices, or splices cell content in the universal currency of
   * CellRef.
   *
   * An absent length means the whole remaining value; a supplied negative
   * length retains the language's count-from-end meaning.
   * Read slice (offset/len specified)      -> returns ephemeral cell quoting
   * range. Write (replacement specified)         -> splices on clone master,
   * returns cell.
   */
  std::optional<CellRef>
  readValue(CellRef cell, std::int64_t offset = 0,
            std::optional<std::int64_t> length = std::nullopt);
  /// The write funnel P15 guards (spec §6.5/M10): every program-value
  /// write resolves through this arm. When @p fault is non-null it is
  /// always written — WriteFault::None for a landed write or the
  /// legacy "not an arena cell" nullopt, WriteFault::OpcodeKind when
  /// the installed kind predicate refuses — so the VM can map the
  /// refusal to a typed `success=false` ExecutionResult per site.
  std::optional<CellRef> writeValue(CellRef cell, std::int64_t offset,
                                    std::optional<std::int64_t> length,
                                    const CellValue &replacement,
                                    WriteFault *fault = nullptr);
  /// Install or replace one owner's kind predicate. A write is refused if
  /// any owner's predicate claims the resolved clone master.
  VortexCore *setWriteGuard(const void *owner,
                            std::function<bool(CellRef master)> guard) {
    if (guard) {
      writeGuards_.insert_or_assign(owner, std::move(guard));
    } else {
      writeGuards_.erase(owner);
    }
    return this;
  }
  /// Remove only the predicate registered under @p owner.
  VortexCore *clearWriteGuard(const void *owner) {
    writeGuards_.erase(owner);
    return this;
  }

  // -- Named Vocabulary Helpers -----------------------------------------------
  std::optional<CellRef> newCell(CellRef cell, DimRef dim,
                                 DimVector dir = DimVector::POS);
  std::optional<CellRef> newCell(CellRef cell, DirectedDim target) {
    return newCell(cell, target.dim, target.dir);
  }
  std::optional<CellRef> newCell(CellRef cell, DimRef dim, bool negward) {
    return newCell(cell, dim, fromNegward(negward));
  }

  std::optional<CellRef> newCell(CellRef cell, DimRef dim, DimVector dir,
                                 const CellValue &val);
  std::optional<CellRef> newCell(CellRef cell, DirectedDim target,
                                 const CellValue &val) {
    return newCell(cell, target.dim, target.dir, val);
  }
  std::optional<CellRef> newCell(CellRef cell, DimRef dim, bool negward,
                                 const CellValue &val) {
    return newCell(cell, dim, fromNegward(negward), val);
  }

  std::optional<CellRef> breakLink(CellRef cell, DimRef dim,
                                   DimVector dir = DimVector::POS);
  std::optional<CellRef> breakLink(CellRef cell, DirectedDim target) {
    return breakLink(cell, target.dim, target.dir);
  }
  std::optional<CellRef> breakLink(CellRef cell, DimRef dim, bool negward) {
    return breakLink(cell, dim, fromNegward(negward));
  }

  std::optional<CellRef> splice(CellRef cell, std::int64_t offset,
                                std::int64_t length, const CellValue &val,
                                WriteFault *fault = nullptr);
  std::optional<CellRef> insert(CellRef cell, std::int64_t offset,
                                const CellValue &val,
                                WriteFault *fault = nullptr);
  std::optional<CellRef> append(CellRef cell, const CellValue &val,
                                WriteFault *fault = nullptr);
  std::optional<CellRef> erase(CellRef cell, std::int64_t offset,
                               std::int64_t length,
                               WriteFault *fault = nullptr);

  /// The canonical dimension lookup used by every front end: the fixed system
  /// coordinates when @p name is one of theirs, otherwise the d.dims rank,
  /// minting on demand. Front ends must not keep their own name tables.
  DimRef resolveDimension(std::string_view name);

  /// Mints a new named dimension and links it to the d.dims rank tail.
  CellRef mintDimension(std::string_view name);

  /// The dimension named @p name on the d.dims rank, minting it onto the
  /// rank's tail when there is none. What each front end (VQL, VPL, the
  /// multi-store coordinator) does for a dimension it has no fixed slot for.
  DimRef findOrMintDimension(std::string_view name);

  /// The dimension called @p name on the d.dims rank, minting nothing.
  [[nodiscard]] std::optional<DimRef>
  findDimension(std::string_view name) const;

  [[nodiscard]] std::optional<CellValue>
  get(CellRef cell, std::int64_t offset = 0,
      std::optional<std::int64_t> length = std::nullopt);
  [[nodiscard]] std::optional<CellValue> render(CellRef cell) const;
  [[nodiscard]] std::optional<bool> isTruthy(CellRef cell) const;
  [[nodiscard]] static bool evaluateTruthiness(const CellValue &val);

  /// Track 4C's `Opt` empty arm: a single lazily-minted cell whose ref is
  /// the `none` payload every `#`-host op returning "no value" and every
  /// `none` literal share. `?`/`??`/`is_some` compare the rendered int64
  /// against this ref, so the identity must be stable for the context —
  /// it is per-arena, matching the in-process compile/run lifetime.
  [[nodiscard]] CellRef noneCell();

  /// The canonical empty-list cell (plan Track 3A): the one `[]` literal,
  /// `createList({})` and empty rank tails all name. Rank consumers check
  /// the identity before shape normalization so it reads as length 0 —
  /// never as a lone unlinked head masquerading as one element.
  [[nodiscard]] CellRef emptyListCell();

  [[nodiscard]] std::function<CellRef()> cloneGenerator(CellRef source);

  // -- Dual-Wing Calling Convention -------------------------------------------
  /// The slot cells on @p opcode's input (POS) or output (NEG) wing, in rank
  /// order and lazily: the cells themselves, not what they name. Read a slot
  /// through slotTarget(); inputsOf()/outputsOf() resolve them to operands.
  [[nodiscard]] zigzag::RankView<ArenaManifold>
  wingSlots(CellRef opcode, DimVector side) const noexcept;
  [[nodiscard]] std::vector<CellRef> inputsOf(CellRef opcode) const;
  [[nodiscard]] std::vector<CellRef> outputsOf(CellRef opcode) const;
  [[nodiscard]] std::vector<CellRef>
  rawWingSlotsOf(CellRef opcode, bool rightWing = false) const;
  /// Enumerate structural slots without coercing integers or following handles.
  [[nodiscard]] std::expected<std::vector<CellRef>, ScopedRefusal>
  rawWingSlotsOf(CellRef opcode, DimVector side, std::size_t maxSlots) const;
  void bindInput(CellRef opcode, CellRef operand);
  void bindOutput(CellRef opcode, CellRef target);

  // -- Reference cells --------------------------------------------------------
  // A reference cell holds no number: its value is an OpHandle naming another
  // cell, the arena's own typed reference, which promotion and export relocate
  // and which reads as no Int64. JumpIndirect and a Call's return frame hold
  // their targets this way.
  /// A fresh reference cell naming @p target, which must be in the arena.
  [[nodiscard]] std::optional<CellRef> makeReference(CellRef target);
  /// Point the reference cell @p holder (any cell, whatever it held) at
  /// @p target; false when either is not in the arena.
  bool setReference(CellRef holder, CellRef target);
  /// The cell @p holder names, when it is a reference cell.
  [[nodiscard]] std::optional<CellRef> referenceTarget(CellRef holder) const;

  // -- Parameter Pre/Postprocessing Pipelines ---------------------------------
  [[nodiscard]] bool hasPipeline(CellRef paramCell) const;
  [[nodiscard]] std::optional<CellRef> getPipelineHead(CellRef paramCell) const;
  void attachPipeline(CellRef paramCell, CellRef firstOp);

  // -- Design by Contract -----------------------------------------------------
  [[nodiscard]] std::vector<CellRef> preconditionsOf(CellRef opcode) const;
  [[nodiscard]] std::vector<CellRef> postconditionsOf(CellRef opcode) const;
  void attachPrecondition(CellRef opcode, CellRef conditionOp);
  void attachPostcondition(CellRef opcode, CellRef conditionOp);

  // -- Pinning & Memory Lifecycle ---------------------------------------------
  CellRef pin(std::string_view name, std::optional<CellRef> targetNode);
  [[nodiscard]] std::optional<CellRef> findPin(std::string_view name) const;
  bool flushPin(std::string_view name);
  bool retirePin(std::string_view name);
  std::size_t collectGarbage();

  // -- Vortex-Native Memoization Library Helpers ------------------------------
  CellRef getOrCreateMemoPin(std::string_view opName);
  [[nodiscard]] std::optional<std::vector<CellValue>>
  lookupMemo(CellRef memoPin, const std::vector<CellValue> &inputs);
  void recordMemo(CellRef memoPin, const std::vector<CellValue> &inputs,
                  const std::vector<CellValue> &outputs);
  bool flushMemo(std::string_view opName);
  bool retireMemo(std::string_view opName);

private:
  /// A dimension asked for so often that where it was found is remembered,
  /// with the epoch its cell was born in: one a release took away, or a
  /// collection moved, is not answered for.
  struct KnownDimension {
    std::string_view name;
    std::optional<DimRef> cell{std::nullopt};
    std::optional<ArenaManifold::ReleaseEpoch> epoch{std::nullopt};
  };
  /// @p known when this arena has it, looked for again once it has moved.
  [[nodiscard]] std::optional<DimRef> whereIs(KnownDimension &known) const;
  void remember(KnownDimension &known, DimRef dim) const;
  /// cloneMaster(), total: a cell the arena cannot reach is its own master.
  [[nodiscard]] CellRef masterOf(CellRef cell) const noexcept;
  /// The base manifold's dimension named @p name, when there is a base.
  [[nodiscard]] std::optional<DimRef>
  baseDimensionNamed(std::string_view name) const;
  /// The operands on @p opcode's input (POS) or output (NEG) wing.
  [[nodiscard]] std::vector<CellRef> wingOf(CellRef opcode,
                                            DimVector side) const;
  /// The conditions on @p opcode's pre (NEG) or post (POS) contract rank.
  [[nodiscard]] std::vector<CellRef> contractOf(CellRef opcode,
                                                DimVector side) const;
  void attachContract(CellRef opcode, DimVector side, CellRef conditionOp);

  void initGenesis();
  CellRef mintRole(SystemRole role, DimRef roleDim);
  [[nodiscard]] CellRef mintNamedDimension(std::string_view name,
                                           CellRef &rankTail, DimRef dimsDim);

  ArenaManifold &arena_;

  /// Where findDimension() last found each name. The VM looks its own names up
  /// on every call of a routine, and the d.dims rank is long; an entry is
  /// trusted only while its cell is the one recorded, still has the name and
  /// still stands on the rank.
  struct FoundDimension {
    DimRef cell;
    ArenaManifold::ReleaseEpoch epoch;
  };
  struct NameHash {
    using is_transparent = void;
    std::size_t operator()(const std::string_view name) const noexcept {
      return std::hash<std::string_view>{}(name);
    }
  };
  mutable std::unordered_map<std::string, FoundDimension, NameHash,
                             std::equal_to<>>
      foundDimensions_;
  CellRef home_;
  std::optional<SystemDimensions> dims_;
  /// A lazily minted sentinel and the release epoch it was minted in: a
  /// release that truncates it lets its number be minted again for an
  /// unrelated cell, and the epoch is how the next use notices.
  struct Sentinel {
    CellRef cell;
    ArenaManifold::ReleaseEpoch epoch{0};
  };
  [[nodiscard]] CellRef sentinel(std::optional<Sentinel> &slot,
                                 std::string_view content);
  std::optional<Sentinel> noneCell_;
  std::optional<Sentinel> emptyListCell_;
  std::array<CellRef, kSystemRoles.size()> roles_{};
  mutable KnownDimension thunk_{.name = thunkDimensionName};
  mutable KnownDimension origin_{.name = originDimensionName};
  /// P15's installed predicate (spec §6.5/M10): consulted on the
  /// resolved clone master inside writeValue — empty while no VortexVM
  /// over this core has installed one.
  std::unordered_map<const void *, std::function<bool(CellRef)>> writeGuards_;
};

} // namespace zigzag::vortex

#endif // COMMON_XANADU_VORTEX_CORE_HPP
