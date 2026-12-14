/**
 * @file module_runtime.cpp
 * @brief The module ABI's Runtime and Context: handles, LIFO scopes, calls,
 *        values, budgets and retention (vortex-module-abi.md §7.2-§7.10,
 *        §7.14).
 *
 * A context owns one WorkerContext. Its open scopes are one LIFO stack of
 * choice points, one per entry, each on its own pooled cursor; a call pushes
 * its own sentinel on the cursor of the next depth, so a failure lands on the
 * call's sentinel and never on the scope's. Every cell the registry names is
 * a (cell, epoch) pair, so a handle never survives a truncation or a
 * collection by accident.
 */
#include "common/xanadu/vortex/module_runtime.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <exception>
#include <limits>
#include <new>
#include <ranges>
#include <unordered_set>
#include <utility>

#include "common/xanadu/provenance.hpp"
#include "common/xanadu/scalar.hpp"
#include "common/xanadu/vortex/logic_compile.hpp"
#include "common/xanadu/vortex/module_descriptor.hpp"
#include "common/xanadu/vortex/module_identity.hpp"
#include "common/xanadu/vortex/module_loader.hpp"
#include "common/xanadu/vortex/reclaim_roots.hpp"
#include "common/xanadu/vortex/shape_limits.hpp"
#include "common/xanadu/zigzag/cell_views.hpp"

namespace zigzag::vortex::abi {

namespace {

// Handle bits: the context's tag (12 bits), the slot's generation (20 bits),
// the slot index (32 bits). The tag comes from one process-wide counter, so a
// handle of another context, of any runtime, is told apart until 4096 more
// contexts have been made; the generation tells a reused slot apart.
constexpr std::uint64_t kGenerationMask = 0xF'FFFFULL;
constexpr std::uint64_t kContextMask    = 0xFFFULL;

std::atomic<std::uint32_t> nextContextTag{0};

[[nodiscard]] constexpr std::uint64_t
packHandle(const std::uint16_t context, const std::uint32_t generation,
           const std::uint32_t slot) noexcept {
  return ((std::uint64_t{context} & kContextMask) << 52U) |
         ((std::uint64_t{generation} & kGenerationMask) << 32U) | slot;
}

struct UnpackedHandle {
  std::uint16_t context;
  std::uint32_t generation;
  std::uint32_t slot;
};
[[nodiscard]] constexpr UnpackedHandle
unpackHandle(const std::uint64_t bits) noexcept {
  return {.context = static_cast<std::uint16_t>((bits >> 52U) & kContextMask),
          .generation =
              static_cast<std::uint32_t>((bits >> 32U) & kGenerationMask),
          .slot = static_cast<std::uint32_t>(bits)};
}

/// One snapshot of the d.stdlib rank (§6.7): immutable once built, so a later
/// publish or retire never rewrites it. The path and id indexes are caches
/// derived from the rank order.
struct SetEntry {
  CellRef module{noCell};
  ModuleId id;
  ModulePath path;
  /// A module the context's stdlib built in place, which has no id row.
  bool installer{false};
};
struct SetSnapshot {
  std::vector<SetEntry> modules;
  std::unordered_map<ModuleId, std::size_t> byId;
  std::unordered_map<std::string, std::size_t> byPath;
};
using SetRef = std::shared_ptr<const SetSnapshot>;

struct SymbolRecord {
  SetRef set;
  std::size_t module{};
  CellRef symbol{noCell};
  CellRef entry{noCell};
  ExportKey key;
};

enum class InstanceState : std::uint8_t { Ready, Draining };
struct InstanceRecord {
  SetRef set;
  std::size_t module{};
  InstanceState state{InstanceState::Ready};
};

enum class Convention : std::uint8_t { Host, Wing };
struct CallableRecord {
  std::uint64_t instance{}; ///< the instance handle's bits
  CellRef module{noCell};
  CellRef entry{noCell};
  Convention convention{Convention::Wing};
  std::vector<CellRef> inputs;
  std::vector<CellRef> outputs;
  SymbolRef blame;
};

struct CellRecord {
  CellRef cell{noCell};
  ArenaManifold::ReleaseEpoch epoch{};
  /// The entry the handle ends with; absent for a context-level handle
  /// (adopt, makeScalar), which is a root of every collection.
  std::optional<std::uint64_t> scope;
};

using Payload = std::variant<std::monostate, SetRef, SymbolRecord,
                             InstanceRecord, CallableRecord, CellRecord>;

/// How a slot's previous generation ended, so a second release reads as a
/// double release and an ended scope's handle as stale.
enum class SlotEnd : std::uint8_t { Never, Released, Expired };

struct Slot {
  std::uint32_t generation{1};
  HandleKind kind{HandleKind::Cell};
  bool live{false};
  SlotEnd lastEnd{SlotEnd::Never};
  Payload payload;
};

/// One LIFO entry (§7.5): its choice point's depth below it, its cursor, its
/// budget remainder, and the handles that end with it.
struct Entry {
  std::uint64_t serial{};
  std::size_t base{};
  CellRef cursor{noCell};
  BudgetLimit remainder;
  std::vector<std::uint32_t> handles;
};

struct Region {
  std::uint32_t lo{};
  std::uint32_t hi{};
};

template <class T>
[[nodiscard]] std::optional<T> smaller(const std::optional<T> a,
                                       const std::optional<T> b) {
  if (!a) return b;
  if (!b) return a;
  return std::min(*a, *b);
}

[[nodiscard]] Fault internalFault(const std::exception &error) {
  if (dynamic_cast<const std::bad_alloc *>(&error) != nullptr)
    return fault(FaultKind::OutOfMemory, error.what());
  if (const auto cause = faultOf(error)) {
    Fault out = fault(cause->kind, error.what());
    if (cause->kind == FaultKind::Budget)
      out.detail = BudgetDetail{cause->dimension};
    return out;
  }
  return fault(FaultKind::Internal, error.what());
}

/// The fault an ExecutionResult failure stands for: its typed kind with the
/// detail its site gave, or Internal with the text only (§7.7).
[[nodiscard]] Fault faultOfResult(const ExecutionResult &result) {
  const auto kind = result.faultKind().value_or(FaultKind::Internal);
  Fault out       = fault(kind, result.errorMessage);
  if (kind == FaultKind::Budget)
    out.detail = BudgetDetail{result.budgetDimension()};
  else if (kind == FaultKind::Contract)
    out.detail = ContractDetail{.kind = result.contractViolation, .clause = {}};
  return out;
}

} // namespace

ModuleId installerModuleId(const std::string_view path) {
  const auto id = ModuleId::fromHex(xanadu::sha256Hex(
      std::string{"vortex.installer/1:"} + std::string{path}));
  return id.value_or(ModuleId{});
}

// -- OwnedValue ---------------------------------------------------------------

struct OwnedValue::Storage {
  Value value{Absent{}};
  std::string text;
  std::weak_ptr<Context::Impl> owner;
};

OwnedValue::OwnedValue(std::unique_ptr<Storage> storage) noexcept
    : storage_(std::move(storage)) {}
OwnedValue::OwnedValue(OwnedValue &&) noexcept            = default;
OwnedValue &OwnedValue::operator=(OwnedValue &&) noexcept = default;

const Value &OwnedValue::view() const noexcept {
  static const Value absent{Absent{}};
  return storage_ ? storage_->value : absent;
}

// -- Context::Impl ------------------------------------------------------------

struct Context::Impl : std::enable_shared_from_this<Context::Impl> {
  Impl(const RuntimeLimits &limitsIn, const std::uint16_t tagIn,
       const ContextBase *baseIn)
      : limits(limitsIn), tag(tagIn), base(baseIn),
        worker(std::make_unique<WorkerContext>(
            baseIn != nullptr ? baseIn->manifold : nullptr,
            baseIn != nullptr ? baseIn->reader : nullptr)) {}

  RuntimeLimits limits;
  std::uint16_t tag;
  const ContextBase *base;
  std::unique_ptr<WorkerContext> worker;
  std::optional<ModuleDimensions> dims;
  std::vector<ProvidedService> services;
  std::vector<CellRef> pool;

  std::vector<Slot> slots;
  std::vector<std::uint32_t> freeSlots;
  std::size_t liveSlots{0};

  std::vector<Entry> stack;
  std::uint64_t nextSerial{1};
  bool poisoned{false};

  std::vector<Region> regions;
  std::uint32_t kept{0};
  std::uint64_t collections{0};
  std::uint64_t declines{0};
  std::optional<CollectionDecline> lastDecline;

  [[nodiscard]] ArenaManifold &arena() noexcept { return worker->arena; }
  [[nodiscard]] VortexCore &core() noexcept { return worker->core; }
  [[nodiscard]] VortexVM &vm() noexcept { return worker->vm; }
  [[nodiscard]] VortexStdLib &stdlib() noexcept { return worker->stdlib; }

  // -- entry checks ---------------------------------------------------------

  /// What every ABI entry refuses first: a poisoned context, and a call made
  /// while the VM is executing a step (§7.9, PR-14).
  [[nodiscard]] std::optional<Fault> entryRefusal() const {
    if (poisoned)
      return fault(FaultKind::InvalidState,
                   "the context is poisoned: an unwind left the VM and the "
                   "arena disagreeing");
    if (worker->vm.executing())
      return fault(FaultKind::Reentrancy,
                   "an ABI entry cannot run while the VM is executing a step");
    return std::nullopt;
  }

  [[nodiscard]] std::optional<Fault> openScopeRefusal(const char *what) const {
    if (stack.empty()) return std::nullopt;
    return fault(FaultKind::OpenScope,
                 std::string{what} +
                     " mints cells, which an open scope or stream would "
                     "truncate");
  }

  // -- registry -------------------------------------------------------------

  [[nodiscard]] Result<std::uint64_t>
  issue(const HandleKind kind, Payload payload,
        const std::optional<std::uint64_t> owner = std::nullopt) {
    if (liveSlots >= limits.abiMaxHandles)
      return std::unexpected(Fault{.kind   = FaultKind::Budget,
                                   .detail = BudgetDetail{},
                                   .message =
                                       "the context's handle table is full "
                                       "(vortex.abi.max_handles)"});
    std::uint32_t index{};
    if (!freeSlots.empty()) {
      index = freeSlots.back();
      freeSlots.pop_back();
    } else {
      index = static_cast<std::uint32_t>(slots.size());
      slots.emplace_back();
    }
    Slot &slot   = slots[index];
    slot.kind    = kind;
    slot.live    = true;
    slot.payload = std::move(payload);
    ++liveSlots;
    if (owner)
      for (auto &entry : stack)
        if (entry.serial == *owner) entry.handles.push_back(index);
    return packHandle(tag, slot.generation, index);
  }

  void retire(const std::uint32_t index, const SlotEnd how) {
    Slot &slot = slots[index];
    if (!slot.live) return;
    slot.live    = false;
    slot.lastEnd = how;
    slot.payload = std::monostate{};
    slot.generation =
        static_cast<std::uint32_t>((slot.generation + 1) & kGenerationMask);
    if (slot.generation == 0) slot.generation = 1;
    --liveSlots;
    freeSlots.push_back(index);
  }

  [[nodiscard]] Result<Slot *> find(const std::uint64_t bits,
                                    const HandleKind kind) {
    const auto handle = unpackHandle(bits);
    if (handle.context != tag || handle.slot >= slots.size())
      return std::unexpected(
          fault(FaultKind::InvalidHandle, "the handle is not this context's"));
    Slot &slot = slots[handle.slot];
    if (slot.kind != kind && slot.live && slot.generation == handle.generation)
      return std::unexpected(
          fault(FaultKind::InvalidHandle, "the handle is of another kind"));
    if (!slot.live || slot.generation != handle.generation) {
      const auto previous =
          static_cast<std::uint32_t>((handle.generation + 1) & kGenerationMask);
      if (!slot.live && slot.lastEnd == SlotEnd::Released &&
          previous == slot.generation)
        return std::unexpected(
            fault(FaultKind::InvalidHandle, "the handle was already released"));
      return std::unexpected(fault(FaultKind::Stale, "the handle is stale"));
    }
    if (slot.kind != kind)
      return std::unexpected(
          fault(FaultKind::InvalidHandle, "the handle is of another kind"));
    return &slot;
  }

  template <class Record>
  [[nodiscard]] Result<Record *> record(const std::uint64_t bits,
                                        const HandleKind kind) {
    auto slot = find(bits, kind);
    if (!slot) return std::unexpected(std::move(slot.error()));
    return &std::get<Record>((*slot)->payload);
  }

  [[nodiscard]] Result<CellRecord *> cellRecord(const std::uint64_t bits) {
    auto found = record<CellRecord>(bits, HandleKind::Cell);
    if (!found) return found;
    if (!arena().witnessHolds((*found)->cell, (*found)->epoch))
      return std::unexpected(
          fault(FaultKind::Stale, "the cell the handle named was released"));
    return found;
  }

  [[nodiscard]] Result<CellHandle>
  issueCell(const CellRef cell, const std::optional<std::uint64_t> scope) {
    const auto epoch = arena().epochOfCell(cell);
    if (!epoch)
      return std::unexpected(
          fault(FaultKind::InvalidHandle,
                "the arena holds no cell " + std::to_string(cell)));
    auto bits =
        issue(HandleKind::Cell,
              CellRecord{.cell = cell, .epoch = *epoch, .scope = scope}, scope);
    if (!bits) return std::unexpected(std::move(bits.error()));
    return Context::handleOf<CellHandle>(*bits);
  }

  // -- values ---------------------------------------------------------------

  [[nodiscard]] OwnedValue own(Value value, std::string text = {}) {
    auto storage   = std::make_unique<OwnedValue::Storage>();
    storage->text  = std::move(text);
    storage->value = std::move(value);
    if (std::holds_alternative<TextRef>(storage->value))
      storage->value = TextRef{storage->text};
    storage->owner = weak_from_this();
    return OwnedValue{std::move(storage)};
  }

  /// A CellValue as an OwnedValue, a cell as a handle that ends with
  /// @p scope (§7.3: a Reference outlives nothing).
  [[nodiscard]] Result<OwnedValue>
  fromCellValue(const CellValue &value,
                const std::optional<std::uint64_t> scope) {
    return std::visit(
        [&](const auto &alternative) -> Result<OwnedValue> {
          using T = std::decay_t<decltype(alternative)>;
          if constexpr (std::is_same_v<T, std::string>)
            return own(TextRef{}, alternative);
          else if constexpr (std::is_same_v<T, CellReference>) {
            if (!arena().contains(alternative.cell)) return own(Absent{});
            auto handle = issueCell(alternative.cell, scope);
            if (!handle) return std::unexpected(std::move(handle.error()));
            return own(Reference{*handle});
          } else if constexpr (std::is_same_v<T, zigzag::vortex::Absent>)
            return own(Absent{});
          else
            return own(alternative);
        },
        value);
  }

  /// The one place a Value becomes a CellValue (§7.3). A handle other than a
  /// cell reference refuses: a nested stream would be a second LIFO entry.
  [[nodiscard]] Result<CellValue> toCellValue(const Value &value) {
    return std::visit(
        [&](const auto &alternative) -> Result<CellValue> {
          using T = std::decay_t<decltype(alternative)>;
          if constexpr (std::is_same_v<T, Absent>)
            return CellValue{zigzag::vortex::Absent{}};
          else if constexpr (std::is_same_v<T, TextRef>)
            return CellValue{std::string{alternative.utf8}};
          else if constexpr (std::is_same_v<T, double>) {
            if (xanadu::isSignallingNaN(alternative))
              return std::unexpected(refused(RefusalReason::WrongValueClass,
                                             "a signalling NaN is refused"));
            return CellValue{alternative};
          } else if constexpr (std::is_same_v<T, Reference>) {
            auto cell = cellRecord(Context::bitsOf(alternative.target));
            if (!cell) return std::unexpected(std::move(cell.error()));
            return CellValue{CellReference{.cell = (*cell)->cell}};
          } else if constexpr (std::is_same_v<T, std::int64_t> ||
                               std::is_same_v<T, bool>)
            return CellValue{alternative};
          else
            return std::unexpected(
                refused(RefusalReason::WrongValueClass,
                        "a stream, callable or view handle is not a cell "
                        "value"));
        },
        value);
  }

  /// Mints one cell holding @p value.
  [[nodiscard]] Result<CellRef> mintValue(const Value &value) {
    auto cellValue = toCellValue(value);
    if (!cellValue) return std::unexpected(std::move(cellValue.error()));
    return std::visit(
        [&](const auto &alternative) -> Result<CellRef> {
          using T = std::decay_t<decltype(alternative)>;
          if constexpr (std::is_same_v<T, std::string>)
            return arena().makeCell(std::string_view{alternative});
          else if constexpr (std::is_same_v<T, CellReference>)
            return makeReferenceCell(arena(), alternative);
          else if constexpr (std::is_same_v<T, zigzag::vortex::Absent>) {
            const CellRef cell = arena().makeCell();
            core().writeValue(cell, 0, std::nullopt, CellValue{alternative});
            return cell;
          } else
            return arena().makeScalarCell(alternative);
        },
        *cellValue);
  }

  // -- budgets (§7.8) ---------------------------------------------------------

  /// What a call saved and armed: the owner's limits, restored at exit, and
  /// the entry values usage is sampled against.
  struct Armed {
    std::uint32_t ceiling{};
    std::optional<std::size_t> scratchLimit;
    std::optional<std::size_t> fuel;
    FrameLimits frames;
    VortexVM::ClosureSpend spend;
    LogicalClosureLimits closureLimits;
    std::optional<std::size_t> fuelArmed;
    std::uint64_t cycles{};
    std::size_t cellsAtEntry{};
    std::size_t scratchAtEntry{};
  };

  [[nodiscard]] Armed arm(const BudgetLimit &request, const Entry *scope) {
    Armed armed{.ceiling        = arena().allocationLimit(),
                .scratchLimit   = arena().scratchLimit(),
                .fuel           = arena().workRemaining(),
                .frames         = vm().frameLimits(),
                .spend          = vm().closureSpend(),
                .closureLimits  = vm().closureLimits(),
                .fuelArmed      = {},
                .cycles         = {},
                .cellsAtEntry   = arena().cellCount(),
                .scratchAtEntry = arena().scratchBytes()};
    const BudgetLimit inherited =
        scope != nullptr ? scope->remainder : BudgetLimit{};
    std::optional<std::uint64_t> fuel =
        smaller(smaller(request.fuel, inherited.fuel),
                std::optional<std::uint64_t>{limits.callMaxFuel});
    if (armed.fuel) fuel = std::min<std::uint64_t>(*fuel, *armed.fuel);
    armed.fuelArmed = static_cast<std::size_t>(*fuel);
    arena().restoreWorkRemaining(armed.fuelArmed);

    const auto cells =
        *smaller(smaller(request.cells, inherited.cells),
                 std::optional<std::uint32_t>{limits.callMaxCells});
    const std::uint64_t ceiling =
        std::min<std::uint64_t>(std::uint64_t{armed.ceiling},
                                armed.cellsAtEntry + std::uint64_t{cells});
    arena().setCellCeiling(static_cast<std::uint32_t>(ceiling));

    const auto scratch =
        *smaller(smaller(request.scratchBytes, inherited.scratchBytes),
                 std::optional<std::uint64_t>{limits.callMaxScratchBytes});
    std::size_t scratchCeiling =
        armed.scratchAtEntry + static_cast<std::size_t>(scratch);
    if (armed.scratchLimit)
      scratchCeiling = std::min(scratchCeiling, *armed.scratchLimit);
    arena().setScratchLimit(scratchCeiling);

    FrameLimits frames = armed.frames;
    frames.maxDepth =
        *smaller(smaller(request.activationDepth, inherited.activationDepth),
                 std::optional<std::uint32_t>{limits.callMaxDepth});
    // A lifetime total the VM never decrements: the cell ceiling bounds the
    // backing cells, which are arena cells, so as a cap it would only make a
    // long-lived context fail for good (§7.8).
    frames.maxBackingCells = std::numeric_limits<std::size_t>::max();
    vm().setFrameLimits(frames);
    vm().beginProgram();

    armed.cycles = *smaller(smaller(request.cycles, inherited.cycles),
                            std::optional<std::uint64_t>{limits.callMaxCycles});
    return armed;
  }

  [[nodiscard]] Usage sample(const Armed &armed,
                             const std::uint64_t steps) const {
    Usage usage;
    const auto left = worker->arena.workRemaining();
    if (armed.fuelArmed && left)
      usage.fuel = *armed.fuelArmed - std::min(*armed.fuelArmed, *left);
    usage.cycles     = steps;
    const auto cells = worker->arena.cellCount();
    usage.cells      = static_cast<std::uint32_t>(
        cells > armed.cellsAtEntry ? cells - armed.cellsAtEntry : 0);
    const auto scratch = worker->arena.scratchBytes();
    usage.scratchBytes =
        scratch > armed.scratchAtEntry ? scratch - armed.scratchAtEntry : 0;
    return usage;
  }

  void restore(const Armed &armed, const Usage &usage, Entry *scope) {
    arena().setCellCeiling(armed.ceiling);
    arena().setScratchLimit(armed.scratchLimit);
    // Spent fuel is not refunded by rollback: the owner pays what was spent.
    if (armed.fuel)
      arena().restoreWorkRemaining(
          *armed.fuel - std::min<std::size_t>(*armed.fuel, usage.fuel));
    else
      arena().restoreWorkRemaining(std::nullopt);
    vm().setFrameLimits(armed.frames);
    vm().setClosureLimits(armed.closureLimits);
    vm().restoreClosureSpend(armed.spend);
    if (scope == nullptr) return;
    const auto spend = [](std::optional<std::uint64_t> &left,
                          const std::uint64_t used) {
      if (left) *left -= std::min(*left, used);
    };
    spend(scope->remainder.fuel, usage.fuel);
    spend(scope->remainder.cycles, usage.cycles);
    spend(scope->remainder.scratchBytes, usage.scratchBytes);
    if (scope->remainder.cells)
      *scope->remainder.cells -= std::min(*scope->remainder.cells, usage.cells);
  }

  // -- LIFO entries (§7.5)
  // ------------------------------------------------------

  [[nodiscard]] Entry *entryOf(const std::uint64_t serial) {
    for (auto &entry : stack)
      if (entry.serial == serial) return &entry;
    return nullptr;
  }

  void poison() noexcept { poisoned = true; }

  /// Pops choice points down to @p base. A step that stops short leaves the
  /// VM and the arena disagreeing, which poisons the context.
  void unwindTo(const std::size_t base) {
    const auto floor = vm().cutFloor();
    vm().setCutFloor(0);
    while (vm().choiceDepth() > base)
      if (!vm().backtrack(std::nullopt)) break;
    vm().setCutFloor(floor);
    if (vm().choiceDepth() != base) poison();
  }

  /// Cuts to @p base: writes stand, every mark above it is discarded.
  void commitTo(const std::size_t base) {
    const auto floor = vm().cutFloor();
    vm().setCutFloor(0);
    vm().cut(base);
    vm().setCutFloor(floor);
    if (vm().choiceDepth() != base) poison();
  }

  /// Clears a pooled cursor's program counter and every link on it but its
  /// d.cursors rank links: `Call` and the run leave a +d.stack link and an
  /// OpHandle value naming cells of the call (§7.14 call ends, step 2).
  void idleCursor(const CellRef cursor) {
    if (!arena().contains(cursor)) return;
    vm().setCursorOpcode(cursor, std::nullopt);
    const DimRef cursors = core().dims().cursors;
    std::vector<std::pair<DimRef, DimVector>> drop;
    for (const auto &link : arena().dimensionsOf(cursor)) {
      if (link.dim == cursors) continue;
      if (link.pos != noCell) drop.emplace_back(link.dim, DimVector::POS);
      if (link.neg != noCell) drop.emplace_back(link.dim, DimVector::NEG);
    }
    for (const auto &[dim, dir] : drop)
      zigzag::expectWritten(arena().unlink(cursor, dim, dir));
  }

  /// Unlinks every cursor spawned onto home +d.cursors after @p tail: the
  /// goal drivers' named cursors, which become garbage (§7.14, step 3).
  void dropForeignCursors(const CellRef tail) {
    if (!arena().contains(tail)) return;
    const DimRef cursors = core().dims().cursors;
    if (arena().linked(tail, cursors, DimVector::POS))
      zigzag::expectWritten(arena().unlink(tail, cursors, DimVector::POS));
  }

  [[nodiscard]] CellRef cursorTail() {
    return zigzag::rankTail(arena(), core().home(), core().dims().cursors);
  }

  void expireHandles(Entry &entry) {
    for (const auto index : entry.handles) retire(index, SlotEnd::Expired);
    entry.handles.clear();
  }

  /// Ends the top entry with @p how. Commit cuts to its base; Rollback
  /// backtracks to it, truncating every cell it minted.
  void endTop(const ScopeEnd how) {
    Entry &entry = stack.back();
    try {
      if (how == ScopeEnd::Commit) {
        commitTo(entry.base);
      } else {
        unwindTo(entry.base);
        vm().pruneAssemblyState();
      }
      idleCursor(entry.cursor);
    } catch (const std::exception &) {
      poison();
    }
    expireHandles(entry);
    stack.pop_back();
  }

  [[nodiscard]] Result<void> endScope(const std::uint64_t serial,
                                      const ScopeEnd how) {
    std::size_t at = 0;
    for (; at < stack.size(); ++at)
      if (stack[at].serial == serial) break;
    if (at == stack.size()) return {}; // already ended, perhaps by an outer end
    if (poisoned)
      return std::unexpected(
          fault(FaultKind::InvalidState, "the context is poisoned"));
    // A nested scope above the target is rolled back whatever this end's mode,
    // because its owner never committed it.
    while (stack.size() > at + 1) endTop(ScopeEnd::Rollback);
    endTop(how);
    if (stack.empty()) maybeCollect(false);
    return {};
  }

  // -- retention (§7.14)
  // --------------------------------------------------------

  [[nodiscard]] std::uint32_t pinned() const noexcept {
    return regions.empty() ? 0 : regions.back().hi;
  }

  [[nodiscard]] std::uint32_t trigger() const {
    const auto floor = std::max(pinned(), worker->arena.identityFloor());
    return floor + kept + limits.abiReclaimCells;
  }

  /// Collects when no entry is open and the arena has grown past the
  /// trigger, or always when @p force. A declined collection is counted and
  /// never an error to the caller.
  void maybeCollect(const bool force) {
    if (!stack.empty() || poisoned) return;
    if (!force && arena().cellCount() < trigger()) return;
    std::vector<CellRef> roots;
    std::vector<std::uint32_t> rooted;
    for (std::uint32_t index = 0; index < slots.size(); ++index) {
      const Slot &slot = slots[index];
      if (!slot.live) continue;
      if (const auto *cell = std::get_if<CellRecord>(&slot.payload)) {
        if (cell->scope) continue;
        if (!arena().witnessHolds(cell->cell, cell->epoch)) continue;
        roots.push_back(cell->cell);
        rooted.push_back(index);
      }
    }
    const auto noNames = [](CellRef,
                            gleditor::cpp26::function_ref<void(CellRef)>) {};
    try {
      auto done = reclaimRoots(vm(), &vm(),
                               {.pinned           = pinned(),
                                .roots            = roots,
                                .namedBy          = noNames,
                                .heldClosureNodes = defaultHeldClosureNodes,
                                .options          = {.olderLinksOwned = true}});
      if (!done) {
        if (done.error().reason == ReclaimRefusal::MarksOutstanding) return;
        ++declines;
        lastDecline = done.error().reason == ReclaimRefusal::Unmovable
                          ? CollectionDecline::Unmovable
                          : CollectionDecline::LinkedFromOlderCell;
        // The next try comes after another vortex.abi.reclaim_cells cells.
        const auto floor = std::max(pinned(), arena().identityFloor());
        kept             = static_cast<std::uint32_t>(arena().cellCount()) -
               std::min<std::uint32_t>(
                   floor, static_cast<std::uint32_t>(arena().cellCount()));
        return;
      }
      ++collections;
      for (const auto index : rooted) {
        auto &cell = std::get<CellRecord>(slots[index].payload);
        if (!done->renamed(cell.cell)) continue;
        cell.cell  = done->to(cell.cell);
        cell.epoch = arena().epochOfCell(cell.cell).value_or(cell.epoch);
      }
      kept = static_cast<std::uint32_t>(arena().cellCount()) -
             done->reclaimed.floor;
    } catch (const std::exception &) {
      poison();
    }
  }

  // -- module sets (§6.7) -----------------------------------------------------

  [[nodiscard]] SetRef snapshot() {
    auto set = std::make_shared<SetSnapshot>();
    for (const CellRef module :
         rankAfter(arena(), core().home(), core().dims().stdlib)) {
      SetEntry entry{.module    = module,
                     .id        = {},
                     .path      = arena().textOf(module),
                     .installer = false};
      if (const auto id = recordedModuleId(core(), *dims, module)) {
        entry.id = *id;
      } else {
        entry.id        = installerModuleId(entry.path);
        entry.installer = true;
      }
      const auto index = set->modules.size();
      set->byId.try_emplace(entry.id, index);
      set->byPath.insert_or_assign(entry.path, index);
      set->modules.push_back(std::move(entry));
    }
    return set;
  }

  [[nodiscard]] Result<SetRef> setOf(const std::uint64_t bits) {
    auto found = record<SetRef>(bits, HandleKind::ModuleSet);
    if (!found) return std::unexpected(std::move(found.error()));
    return **found;
  }

  // -- calls (§7.6)
  // -------------------------------------------------------------

  [[nodiscard]] Invocation invoke(Entry &scope, const CallableRecord &callee,
                                  const std::vector<CellValue> &args,
                                  const CallRequest &request) {
    const CellRef cursor     = pool[stack.size()];
    Armed armed              = arm(request.budget, &scope);
    const std::size_t base   = vm().choiceDepth();
    const CellRef tail       = cursorTail();
    const auto outerFloor    = vm().cutFloor();
    const auto cyclesAtEntry = vm().totalCycles();
    std::uint64_t steps      = 0;
    bool kept                = false;
    bool entered             = false;
    CallOutcome outcome{Cancelled{}};
    std::vector<CellValue> results;
    try {
      vm().pushChoicePoint(cursor, stdlib().goalSentinelOp());
      entered = true;
      // A barrier-0 Cut in the callee cannot pop below the call's sentinel.
      vm().setCutFloor(vm().choiceDepth());
      if (callee.convention == Convention::Host) {
        results = stdlib().call(callee.entry, args);
        steps   = vm().totalCycles() - cyclesAtEntry;
        if (results.empty())
          outcome = Failed{
              fault(FaultKind::NoSolution, "the routine produced no result")};
        else
          kept = true;
      } else {
        for (std::size_t i = 0; i < args.size(); ++i)
          core().writeValue(callee.inputs[i], 0, std::nullopt, args[i]);
        vm().setCursorOpcode(cursor, callee.entry);
        const auto run =
            vm().run(cursor, static_cast<std::size_t>(armed.cycles),
                     request.cancellation);
        steps = run.steps;
        if (run.stopped) {
          outcome = Cancelled{};
        } else if (!run.success) {
          outcome = Failed{faultOfResult(run)};
        } else if (vm().getCursorOpcode(cursor) == stdlib().goalSentinelOp()) {
          outcome = Failed{
              fault(FaultKind::NoSolution, "the call ended on its sentinel")};
        } else {
          for (const CellRef out : callee.outputs)
            results.push_back(core().render(out).value_or(
                CellValue{zigzag::vortex::Absent{}}));
          kept = true;
        }
      }
    } catch (const std::exception &error) {
      outcome = Failed{internalFault(error)};
      kept    = false;
    }
    const Usage usage = sample(armed, steps);
    if (kept) {
      Returned returned;
      for (const auto &value : results) {
        auto owned = fromCellValue(value, scope.serial);
        if (!owned) {
          outcome = Failed{std::move(owned.error())};
          kept    = false;
          break;
        }
        returned.values.push_back(std::move(*owned));
      }
      if (kept) outcome = std::move(returned);
    }
    if (auto *failed = std::get_if<Failed>(&outcome); failed != nullptr)
      if (!failed->fault.blame) failed->fault.blame = callee.blame;
    try {
      vm().setCutFloor(0);
      if (entered) {
        if (kept) {
          commitTo(base);
        } else {
          unwindTo(base);
          vm().pruneAssemblyState();
        }
      }
      idleCursor(cursor);
      dropForeignCursors(tail);
      vm().setCutFloor(outerFloor);
    } catch (const std::exception &) {
      poison();
    }
    restore(armed, usage, &scope);
    // Handles that a failed or rolled-back call issued name truncated cells.
    return Invocation{.outcome = std::move(outcome), .usage = usage};
  }
};

// -- Context ------------------------------------------------------------------

Context::Context(std::shared_ptr<Impl> impl) noexcept
    : impl_(std::move(impl)) {}

Context::~Context() {
  if (!impl_) return;
  // Unwind whatever the host left open, innermost first, so the arena's
  // marks are released in order before the worker goes.
  while (!impl_->stack.empty()) impl_->endTop(ScopeEnd::Rollback);
}

namespace {
template <class Body>
[[nodiscard]] auto guarded(Body &&body) noexcept -> decltype(body()) {
  try {
    return body();
  } catch (const std::exception &error) {
    return std::unexpected(internalFault(error));
  }
}
} // namespace

Result<ModuleSetHandle> Context::moduleSet() const noexcept {
  return guarded([&]() -> Result<ModuleSetHandle> {
    if (auto refusal = impl_->entryRefusal())
      return std::unexpected(std::move(*refusal));
    auto bits = impl_->issue(HandleKind::ModuleSet, impl_->snapshot());
    if (!bits) return std::unexpected(std::move(bits.error()));
    return handleOf<ModuleSetHandle>(*bits);
  });
}

Result<ModuleId> Context::lookup(const ModuleSetHandle set,
                                 const ModulePath &path) const noexcept {
  return guarded([&]() -> Result<ModuleId> {
    if (auto refusal = impl_->entryRefusal())
      return std::unexpected(std::move(*refusal));
    auto snapshot = impl_->setOf(bitsOf(set));
    if (!snapshot) return std::unexpected(std::move(snapshot.error()));
    const auto found = (*snapshot)->byPath.find(path);
    if (found == (*snapshot)->byPath.end())
      return std::unexpected(
          fault(FaultKind::MissingModule, "no module at path " + path));
    return (*snapshot)->modules[found->second].id;
  });
}

namespace {
[[nodiscard]] Result<SymbolHandle>
resolveIn(Context::Impl &impl, const SetRef &set, const std::size_t module,
          const ExportKey &key,
          const std::function<SymbolHandle(std::uint64_t)> &wrap) {
  const SetEntry &entry = set->modules[module];
  auto symbol = resolveExport(impl.core(), *impl.dims, entry.module, key);
  if (!symbol) return std::unexpected(std::move(symbol.error()));
  const auto target = exportEntry(impl.core(), *symbol);
  if (!target)
    return std::unexpected(
        fault(FaultKind::MissingSymbol, "export " + keyName(key) + " of " +
                                            entry.path + " names no entry"));
  auto bits = impl.issue(HandleKind::Symbol, SymbolRecord{.set    = set,
                                                          .module = module,
                                                          .symbol = *symbol,
                                                          .entry  = *target,
                                                          .key    = key});
  if (!bits) return std::unexpected(std::move(bits.error()));
  return wrap(*bits);
}
} // namespace

Result<SymbolHandle> Context::resolve(const ModuleSetHandle set,
                                      const SymbolRef &symbol) noexcept {
  return guarded([&]() -> Result<SymbolHandle> {
    if (auto refusal = impl_->entryRefusal())
      return std::unexpected(std::move(*refusal));
    auto snapshot = impl_->setOf(bitsOf(set));
    if (!snapshot) return std::unexpected(std::move(snapshot.error()));
    const auto found = (*snapshot)->byId.find(symbol.module);
    if (found == (*snapshot)->byId.end())
      return std::unexpected(
          fault(FaultKind::MissingModule,
                "no module " + symbol.module.hex() + " in the set"));
    return resolveIn(*impl_, *snapshot, found->second, symbol.key,
                     handleOf<SymbolHandle>);
  });
}

Result<SymbolHandle> Context::resolve(const ModuleSetHandle set,
                                      const ModulePath &path,
                                      const ExportKey &key) noexcept {
  return guarded([&]() -> Result<SymbolHandle> {
    if (auto refusal = impl_->entryRefusal())
      return std::unexpected(std::move(*refusal));
    auto snapshot = impl_->setOf(bitsOf(set));
    if (!snapshot) return std::unexpected(std::move(snapshot.error()));
    const auto found = (*snapshot)->byPath.find(path);
    if (found == (*snapshot)->byPath.end())
      return std::unexpected(
          fault(FaultKind::MissingModule, "no module at path " + path));
    return resolveIn(*impl_, *snapshot, found->second, key,
                     handleOf<SymbolHandle>);
  });
}

RetentionInfo Context::retention() const noexcept {
  const auto &impl = *impl_;
  return RetentionInfo{
      .cells       = static_cast<std::uint32_t>(impl.worker->arena.cellCount()),
      .pinned      = impl.pinned(),
      .regions     = static_cast<std::uint32_t>(impl.regions.size()),
      .trigger     = impl.trigger(),
      .collections = impl.collections,
      .declines    = impl.declines,
      .lastDecline = impl.lastDecline};
}

Result<InstanceHandle> Context::instantiate(const ModuleSetHandle set,
                                            const ModuleId &module,
                                            const InstanceOptions &) noexcept {
  return guarded([&]() -> Result<InstanceHandle> {
    if (auto refusal = impl_->entryRefusal())
      return std::unexpected(std::move(*refusal));
    if (auto refusal = impl_->openScopeRefusal("instantiate"))
      return std::unexpected(std::move(*refusal));
    auto snapshot = impl_->setOf(bitsOf(set));
    if (!snapshot) return std::unexpected(std::move(snapshot.error()));
    const auto found = (*snapshot)->byId.find(module);
    if (found == (*snapshot)->byId.end())
      return std::unexpected(
          fault(FaultKind::MissingModule,
                "no module " + module.hex() + " in the set"));
    if (!(*snapshot)->modules[found->second].installer)
      return std::unexpected(fault(
          FaultKind::Unsupported,
          "instantiating a published generation needs the instance image of "
          "OAF-11c's lifecycle half; only installer modules instantiate here"));
    // An installer module is built per context and runs in place, so its
    // instance is a registry record with no image (§6.4, §7.10).
    auto bits = impl_->issue(HandleKind::Instance,
                             InstanceRecord{.set    = *snapshot,
                                            .module = found->second,
                                            .state  = InstanceState::Ready});
    if (!bits) return std::unexpected(std::move(bits.error()));
    return handleOf<InstanceHandle>(*bits);
  });
}

Result<void> Context::drain(const InstanceHandle instance) noexcept {
  return guarded([&]() -> Result<void> {
    if (auto refusal = impl_->entryRefusal())
      return std::unexpected(std::move(*refusal));
    auto record =
        impl_->record<InstanceRecord>(bitsOf(instance), HandleKind::Instance);
    if (!record) return std::unexpected(std::move(record.error()));
    (*record)->state = InstanceState::Draining;
    return {};
  });
}

Result<void> Context::unload(const InstanceHandle instance) noexcept {
  return guarded([&]() -> Result<void> {
    if (auto refusal = impl_->entryRefusal())
      return std::unexpected(std::move(*refusal));
    if (!impl_->stack.empty())
      return std::unexpected(fault(FaultKind::OpenScope,
                                   "unload waits until no scope or stream is "
                                   "open"));
    auto slot = impl_->find(bitsOf(instance), HandleKind::Instance);
    if (!slot) return std::unexpected(std::move(slot.error()));
    impl_->retire(unpackHandle(bitsOf(instance)).slot, SlotEnd::Expired);
    return {};
  });
}

Result<CallScope> Context::beginScope(const ScopeOptions &options) noexcept {
  return guarded([&]() -> Result<CallScope> {
    if (auto refusal = impl_->entryRefusal())
      return std::unexpected(std::move(*refusal));
    auto &impl = *impl_;
    // Each entry holds one pooled cursor, and a call in the innermost entry
    // takes the next, so the pool bounds the depth (§7.14).
    if (impl.stack.size() + 1 >= impl.pool.size())
      return std::unexpected(
          Fault{.kind    = FaultKind::Budget,
                .detail  = BudgetDetail{BudgetDimension::Depth},
                .message = "the context's scopes and streams are at "
                           "vortex.abi.max_scope_depth"});
    BudgetLimit remainder = options.budget;
    if (!impl.stack.empty()) {
      const auto &outer = impl.stack.back().remainder;
      remainder.fuel    = smaller(remainder.fuel, outer.fuel);
      remainder.cycles  = smaller(remainder.cycles, outer.cycles);
      remainder.cells   = smaller(remainder.cells, outer.cells);
      remainder.scratchBytes =
          smaller(remainder.scratchBytes, outer.scratchBytes);
      remainder.activationDepth =
          smaller(remainder.activationDepth, outer.activationDepth);
    }
    const CellRef cursor   = impl.pool[impl.stack.size()];
    const std::size_t base = impl.vm().choiceDepth();
    impl.vm().pushChoicePoint(cursor, impl.stdlib().goalSentinelOp());
    const auto serial = impl.nextSerial++;
    impl.stack.push_back(Entry{.serial    = serial,
                               .base      = base,
                               .cursor    = cursor,
                               .remainder = remainder,
                               .handles   = {}});
    return CallScope{*this, serial};
  });
}

Result<CallableHandle> Context::bind(const SymbolHandle symbol,
                                     const InstanceHandle instance) noexcept {
  return guarded([&]() -> Result<CallableHandle> {
    if (auto refusal = impl_->entryRefusal())
      return std::unexpected(std::move(*refusal));
    auto &impl = *impl_;
    auto sym   = impl.record<SymbolRecord>(bitsOf(symbol), HandleKind::Symbol);
    if (!sym) return std::unexpected(std::move(sym.error()));
    auto inst =
        impl.record<InstanceRecord>(bitsOf(instance), HandleKind::Instance);
    if (!inst) return std::unexpected(std::move(inst.error()));
    const SetEntry &symModule  = (*sym)->set->modules[(*sym)->module];
    const SetEntry &instModule = (*inst)->set->modules[(*inst)->module];
    if (symModule.module != instModule.module)
      return std::unexpected(
          fault(FaultKind::InvalidHandle,
                "the instance was not instantiated from the symbol's module"));
    CallableRecord callable{
        .instance   = bitsOf(instance),
        .module     = symModule.module,
        .entry      = (*sym)->entry,
        .convention = Convention::Wing,
        .inputs     = {},
        .outputs    = {},
        .blame      = SymbolRef{.module = symModule.id, .key = (*sym)->key}};
    if (impl.stdlib().routineOf((*sym)->entry)) {
      callable.convention = Convention::Host;
    } else if (const auto params =
                   impl.stdlib().wingParameters((*sym)->entry)) {
      callable.inputs.assign(params->inputs.begin(), params->inputs.end());
      callable.outputs.assign(params->outputs.begin(), params->outputs.end());
    } else {
      // No fallback to an opcode's compiler-internal operand slots (§13.1).
      return std::unexpected(
          fault(FaultKind::Unsupported, "export " + keyName((*sym)->key) +
                                            " of " + symModule.path +
                                            " declares no routine parameters"));
    }
    auto bits = impl.issue(HandleKind::Callable, std::move(callable));
    if (!bits) return std::unexpected(std::move(bits.error()));
    return handleOf<CallableHandle>(*bits);
  });
}

Invocation Context::invoke(CallScope &scope,
                           const CallRequest &request) noexcept {
  const auto failed = [](Fault error) {
    return Invocation{.outcome = Failed{std::move(error)}, .usage = {}};
  };
  try {
    auto &impl = *impl_;
    if (auto refusal = impl.entryRefusal()) return failed(std::move(*refusal));
    if (scope.context_ != this || impl.entryOf(scope.serial_) == nullptr)
      return failed(fault(FaultKind::InvalidState,
                          "the scope is not open in this "
                          "context"));
    if (impl.stack.back().serial != scope.serial_)
      return failed(
          fault(FaultKind::NotInnermost, "an entry sits above the scope"));
    if (impl.stack.size() >= impl.pool.size())
      return failed(Fault{.kind    = FaultKind::Budget,
                          .detail  = BudgetDetail{BudgetDimension::Depth},
                          .message = "no pooled cursor is left for the call"});
    auto callee = impl.record<CallableRecord>(bitsOf(request.callee),
                                              HandleKind::Callable);
    if (!callee) return failed(std::move(callee.error()));
    auto instance =
        impl.record<InstanceRecord>((*callee)->instance, HandleKind::Instance);
    if (!instance) return failed(std::move(instance.error()));
    if ((*instance)->state == InstanceState::Draining)
      return failed(fault(FaultKind::InvalidState,
                          "the instance is draining and takes no new call"));
    if (!request.named.empty())
      return failed(refused(RefusalReason::NamedActualRefused,
                            "the routine accepts positional actuals only"));
    if ((*callee)->convention == Convention::Wing &&
        request.positional.size() > (*callee)->inputs.size())
      return failed(refused(
          RefusalReason::ArityMismatch,
          "the routine takes " + std::to_string((*callee)->inputs.size()) +
              " actuals, not " + std::to_string(request.positional.size())));
    // Every actual is checked before any cell is written.
    std::vector<CellValue> args;
    args.reserve(request.positional.size());
    for (const auto &value : request.positional) {
      auto converted = impl.toCellValue(value);
      if (!converted) return failed(std::move(converted.error()));
      args.push_back(std::move(*converted));
    }
    const CallableRecord callable = **callee;
    return impl.invoke(impl.stack.back(), callable, args, request);
  } catch (const std::exception &error) {
    return failed(internalFault(error));
  }
}

Result<CellHandle> Context::makeScalar(CallScope &scope,
                                       const Value &value) noexcept {
  return guarded([&]() -> Result<CellHandle> {
    auto &impl = *impl_;
    if (auto refusal = impl.entryRefusal())
      return std::unexpected(std::move(*refusal));
    if (scope.context_ != this || impl.entryOf(scope.serial_) == nullptr)
      return std::unexpected(fault(FaultKind::InvalidState,
                                   "the scope is not open in this context"));
    if (impl.stack.back().serial != scope.serial_)
      return std::unexpected(
          fault(FaultKind::NotInnermost, "an entry sits above the scope"));
    auto armed      = impl.arm(BudgetLimit{}, &impl.stack.back());
    auto cell       = impl.mintValue(value);
    const auto used = impl.sample(armed, 0);
    impl.restore(armed, used, &impl.stack.back());
    if (!cell) return std::unexpected(std::move(cell.error()));
    return impl.issueCell(*cell, scope.serial_);
  });
}

Result<CellHandle> Context::makeScalar(const Value &value) noexcept {
  return guarded([&]() -> Result<CellHandle> {
    auto &impl = *impl_;
    if (auto refusal = impl.entryRefusal())
      return std::unexpected(std::move(*refusal));
    if (auto refusal = impl.openScopeRefusal("makeScalar"))
      return std::unexpected(std::move(*refusal));
    auto armed      = impl.arm(BudgetLimit{}, nullptr);
    auto cell       = impl.mintValue(value);
    const auto used = impl.sample(armed, 0);
    impl.restore(armed, used, nullptr);
    if (!cell) return std::unexpected(std::move(cell.error()));
    return impl.issueCell(*cell, std::nullopt);
  });
}

Result<OwnedValue> Context::read(const CellHandle cell) noexcept {
  return guarded([&]() -> Result<OwnedValue> {
    auto &impl = *impl_;
    if (auto refusal = impl.entryRefusal())
      return std::unexpected(std::move(*refusal));
    auto record = impl.cellRecord(bitsOf(cell));
    if (!record) return std::unexpected(std::move(record.error()));
    const CellRef target = (*record)->cell;
    const auto scope     = (*record)->scope;
    if (impl.stdlib().isVar(target))
      return std::unexpected(refused(RefusalReason::UnboundVariable,
                                     "the cell is an unbound variable; "
                                     "renderTerm names it"));
    // A term's arguments hang off d.grab, so a cell that has them is a
    // compound whose functor text alone would misread as an atom (§7.3).
    if (impl.arena().linked(target, impl.core().dims().grab, DimVector::POS))
      return std::unexpected(refused(RefusalReason::WrongValueClass,
                                     "the cell is a compound term; "
                                     "renderTerm renders it"));
    const auto value = impl.core().render(target);
    if (!value) return impl.own(Absent{});
    return impl.fromCellValue(*value, scope);
  });
}

Result<std::string> Context::renderTerm(const CellHandle cell) const noexcept {
  return guarded([&]() -> Result<std::string> {
    auto &impl = *impl_;
    if (auto refusal = impl.entryRefusal())
      return std::unexpected(std::move(*refusal));
    auto record = impl.cellRecord(bitsOf(cell));
    if (!record) return std::unexpected(std::move(record.error()));
    std::unordered_set<CellRef> path;
    std::unordered_set<CellRef> cleared;
    if (logic::isCyclic(impl.stdlib(), (*record)->cell, path, cleared))
      return std::unexpected(
          refused(RefusalReason::CyclicTerm, "the term reaches itself"));
    auto text = impl.stdlib().renderTerm((*record)->cell);
    if (!text)
      return std::unexpected(
          fault(FaultKind::Internal, "the term could not be rendered"));
    return std::move(*text);
  });
}

Result<OwnedValue> Context::copyValue(const Value &value) noexcept {
  return guarded([&]() -> Result<OwnedValue> {
    auto &impl = *impl_;
    if (auto refusal = impl.entryRefusal())
      return std::unexpected(std::move(*refusal));
    return std::visit(
        [&](const auto &alternative) -> Result<OwnedValue> {
          using T = std::decay_t<decltype(alternative)>;
          if constexpr (std::is_same_v<T, TextRef>)
            return impl.own(TextRef{}, std::string{alternative.utf8});
          else if constexpr (std::is_same_v<T, Reference>) {
            auto record = impl.cellRecord(bitsOf(alternative.target));
            if (!record) return std::unexpected(std::move(record.error()));
            auto handle = impl.issueCell((*record)->cell, (*record)->scope);
            if (!handle) return std::unexpected(std::move(handle.error()));
            return impl.own(Reference{*handle});
          } else if constexpr (std::is_same_v<T, StreamHandle> ||
                               std::is_same_v<T, CallableHandle> ||
                               std::is_same_v<T, ViewHandle>)
            return std::unexpected(refused(
                RefusalReason::WrongValueClass,
                "a stream, callable or view handle is not copied as a value"));
          else
            return impl.own(alternative);
        },
        value);
  });
}

Result<void> Context::releaseBits(const std::uint64_t bits,
                                  const std::uint8_t kind) noexcept {
  return guarded([&]() -> Result<void> {
    auto &impl = *impl_;
    auto slot  = impl.find(bits, static_cast<HandleKind>(kind));
    if (!slot) return std::unexpected(std::move(slot.error()));
    impl.retire(unpackHandle(bits).slot, SlotEnd::Released);
    return {};
  });
}

// -- OwnedValue (needs the Impl) ----------------------------------------------

OwnedValue::~OwnedValue() {
  if (!storage_) return;
  const auto owner = storage_->owner.lock();
  if (!owner) return; // a value of a destroyed context is inert
  if (const auto *reference = std::get_if<Reference>(&storage_->value)) {
    const auto bits   = Context::bitsOf(reference->target);
    const auto handle = unpackHandle(bits);
    if (handle.slot < owner->slots.size() && owner->slots[handle.slot].live &&
        owner->slots[handle.slot].generation == handle.generation)
      owner->retire(handle.slot, SlotEnd::Released);
  }
}

Result<OwnedValue> OwnedValue::copyFor(Context &target) const noexcept {
  return guarded([&]() -> Result<OwnedValue> {
    auto &to          = *target.impl_;
    const Value &mine = view();
    return std::visit(
        [&](const auto &alternative) -> Result<OwnedValue> {
          using T = std::decay_t<decltype(alternative)>;
          if constexpr (std::is_same_v<T, TextRef>)
            return to.own(TextRef{}, std::string{alternative.utf8});
          else if constexpr (std::is_same_v<T, Reference>) {
            const auto from = storage_->owner.lock();
            if (!from)
              return std::unexpected(
                  fault(FaultKind::Stale, "the value's context is gone"));
            auto record = from->cellRecord(Context::bitsOf(alternative.target));
            if (!record) return std::unexpected(std::move(record.error()));
            const CellRef cell = (*record)->cell;
            // A shadowed base cell keeps the base's ref and has different
            // content in each arena that holds its own copy, so a reference
            // to it would silently change meaning (§7.3).
            if (from->arena().holdsOwn(cell) || to.arena().holdsOwn(cell))
              return std::unexpected(
                  fault(FaultKind::NonPortable,
                        "the cell has its own copy in one of the arenas"));
            if (from->base == nullptr || from->base != to.base)
              return std::unexpected(
                  fault(FaultKind::NonPortable,
                        "the contexts do not share one ContextBase"));
            auto handle = to.issueCell(cell, std::nullopt);
            if (!handle) return std::unexpected(std::move(handle.error()));
            return to.own(Reference{*handle});
          } else if constexpr (std::is_same_v<T, StreamHandle> ||
                               std::is_same_v<T, CallableHandle>)
            return std::unexpected(fault(FaultKind::InvalidHandle,
                                         "a handle never crosses contexts"));
          else if constexpr (std::is_same_v<T, ViewHandle>)
            return std::unexpected(fault(FaultKind::NonPortable,
                                         "a view does not cross contexts"));
          else
            return to.own(alternative);
        },
        mine);
  });
}

// -- CallScope
// ------------------------------------------------------------------

CallScope::CallScope(CallScope &&other) noexcept
    : context_(std::exchange(other.context_, nullptr)), serial_(other.serial_) {
}

CallScope &CallScope::operator=(CallScope &&other) noexcept {
  if (this != &other) {
    std::ignore = end();
    context_    = std::exchange(other.context_, nullptr);
    serial_     = other.serial_;
  }
  return *this;
}

CallScope::~CallScope() {
  if (context_ == nullptr) return;
  if (const auto done = end(ScopeEnd::Commit);
      !done && refusalOf(done.error()) == RefusalReason::CommitAboveStream)
    std::ignore = end(ScopeEnd::Rollback);
}

Result<void> CallScope::end(const ScopeEnd how) noexcept {
  if (context_ == nullptr) return {};
  return guarded([&]() -> Result<void> {
    auto &impl = *context_->impl_;
    if (impl.worker->vm.executing())
      return std::unexpected(
          fault(FaultKind::Reentrancy,
                "a scope cannot end while the VM is executing a step"));
    return impl.endScope(serial_, how);
  });
}

// -- Runtime
// --------------------------------------------------------------------

Runtime::~Runtime() = default;

Result<std::unique_ptr<Runtime>>
Runtime::create(const RuntimeOptions &options) noexcept {
  return guarded([&]() -> Result<std::unique_ptr<Runtime>> {
    const RuntimeLimits &l                                = options.limits;
    const std::pair<const char *, std::uint64_t> fields[] = {
        {"vortex.module.max_closure_cells", l.moduleMaxClosureCells},
        {"vortex.module.max_manifest_bytes", l.moduleMaxManifestBytes},
        {"vortex.module.max_descriptor_records", l.moduleMaxDescriptorRecords},
        {"vortex.module.max_dependencies", l.moduleMaxDependencies},
        {"vortex.abi.max_handles", l.abiMaxHandles},
        {"vortex.abi.max_scope_depth", l.abiMaxScopeDepth},
        {"vortex.abi.reclaim_cells", l.abiReclaimCells},
        {"vortex.call.max_fuel", l.callMaxFuel},
        {"vortex.call.max_cells", l.callMaxCells},
        {"vortex.call.max_scratch_bytes", l.callMaxScratchBytes},
        {"vortex.call.max_depth", l.callMaxDepth},
        {"vortex.call.max_cycles", l.callMaxCycles},
        {"vortex.goal.max_iterations", l.goalMaxIterations},
        {"vortex.mesh.max_artifact_nodes", l.meshMaxArtifactNodes},
    };
    for (const auto &[key, value] : fields)
      if (value == 0)
        return std::unexpected(
            malformed(RefusalReason::MalformedDescriptor,
                      std::string{key} + " must be positive"));
    // One cursor for the scope and one for its call is the least a context
    // can run.
    if (l.abiMaxScopeDepth < 2)
      return std::unexpected(malformed(
          RefusalReason::MalformedDescriptor,
          "vortex.abi.max_scope_depth must allow a scope and its call"));
    return std::unique_ptr<Runtime>(new Runtime(l));
  });
}

Result<std::unique_ptr<Context>>
Runtime::createContext(const ContextOptions &options) noexcept {
  return guarded([&]() -> Result<std::unique_ptr<Context>> {
    const auto tag = static_cast<std::uint16_t>(
        (nextContextTag.fetch_add(1, std::memory_order_relaxed) + 1) &
        kContextMask);
    auto impl = std::make_shared<Context::Impl>(limits_, tag, options.base);
    WorkerContext &w = *impl->worker;
    w.stdlib.setCallCycleBudget(limits_.callMaxCycles)
        ->setGoalIterationBound(limits_.goalMaxIterations);
    if (options.base != nullptr && options.base->setup)
      impl->services = options.base->setup(w.vm);
    auto dims = ensureModuleDimensions(w.core);
    if (!dims) return std::unexpected(std::move(dims.error()));
    impl->dims = *dims;
    // One idle cursor per depth, spawned before any mark exists so the pool
    // lies inside the base region and no collection ever moves it.
    impl->pool.reserve(limits_.abiMaxScopeDepth);
    for (std::uint32_t i = 0; i < limits_.abiMaxScopeDepth; ++i) {
      const CellRef cursor = w.vm.spawnCursor(w.stdlib.goalSentinelOp());
      w.vm.setCursorOpcode(cursor, std::nullopt);
      impl->pool.push_back(cursor);
    }
    impl->regions.push_back(
        Region{.lo = 0, .hi = static_cast<std::uint32_t>(w.arena.cellCount())});
    return std::unique_ptr<Context>(new Context(std::move(impl)));
  });
}

// -- engine-side access
// ---------------------------------------------------------

struct ContextAccess {
  [[nodiscard]] static Context::Impl &impl(const Context &context) noexcept {
    return *context.impl_;
  }
  template <class H>
  [[nodiscard]] static std::uint64_t bits(const H handle) noexcept {
    return handle.bits_;
  }
};

WorkerContext &workerOf(Context &context) noexcept {
  return *ContextAccess::impl(context).worker;
}
const WorkerContext &workerOf(const Context &context) noexcept {
  return *ContextAccess::impl(context).worker;
}

Result<CellRef> cellOf(const Context &context,
                       const CellHandle handle) noexcept {
  return guarded([&]() -> Result<CellRef> {
    auto record =
        ContextAccess::impl(context).cellRecord(ContextAccess::bits(handle));
    if (!record) return std::unexpected(std::move(record.error()));
    return (*record)->cell;
  });
}

Result<CellRef> symbolEntry(const Context &context,
                            const SymbolHandle symbol) noexcept {
  return guarded([&]() -> Result<CellRef> {
    auto record = ContextAccess::impl(context).record<SymbolRecord>(
        ContextAccess::bits(symbol), HandleKind::Symbol);
    if (!record) return std::unexpected(std::move(record.error()));
    return (*record)->entry;
  });
}

Result<CellHandle> adopt(Context &context, const CellRef cell) noexcept {
  return guarded([&]() -> Result<CellHandle> {
    auto &impl = ContextAccess::impl(context);
    if (auto refusal = impl.entryRefusal())
      return std::unexpected(std::move(*refusal));
    if (!impl.arena().contains(cell))
      return std::unexpected(
          fault(FaultKind::InvalidHandle,
                "the arena holds no cell " + std::to_string(cell)));
    return impl.issueCell(cell, std::nullopt);
  });
}

} // namespace zigzag::vortex::abi
