/**
 * @file vortex_cell_tables.cpp
 * @brief The sites that treat every cell-keyed VM table alike, walked through
 *        VORTEX_VM_CELL_TABLES (design/vortex-module-abi.md §7.14, PR-20):
 *        pruning after a truncation, forgetting a call's cells, renaming after
 *        a collection, the control-state tests, and the stream-cursor tables.
 */
#include "common/xanadu/vortex/vortex_vm.hpp"

#include <algorithm>
#include <memory>
#include <span>
#include <stdexcept>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <variant>
#include <vector>

namespace zigzag::vortex {
namespace {

/// Whether @p Table is a set of cells, a map keyed by cell, or the optional
/// stream cursor; the resume values (keyed by token id) are none of these.
template <class Table>
inline constexpr bool isCellSet = std::is_same_v<Table, CellSet>;
template <class Table>
inline constexpr bool isStreamCursor = std::is_same_v<Table, StreamCursor>;
template <class Table>
concept CellKeyedMap = requires {
  typename Table::key_type;
  typename Table::mapped_type;
} && std::is_same_v<typename Table::key_type, CellRef>;

/// The new name of every cell after a collection: a moved cell's new number,
/// the same number for a survivor that did not move, nothing for a dead cell.
/// A number a survivor moved into belonged to a cell that died, unless that
/// number also moved on.
class Renamer {
public:
  Renamer(const ArenaManifold &arena, const Reclaimed &reclaimed)
      : arena_(arena), moved_(reclaimed.moved) {
    targets_.reserve(moved_.size());
    for (const auto &[from, to] : moved_) {
      (void)from;
      targets_.insert(to);
    }
  }

  [[nodiscard]] std::optional<CellRef> operator()(const CellRef cell) const {
    if (const auto found = moved_.find(cell); found != moved_.end())
      return found->second;
    if (targets_.contains(cell) || !arena_.contains(cell)) return std::nullopt;
    return cell;
  }

  /// @p cell renamed, or nullopt kept as nullopt; false when it named a dead
  /// cell.
  [[nodiscard]] bool rename(std::optional<CellRef> &cell) const {
    if (!cell) return true;
    cell = (*this)(*cell);
    return cell.has_value();
  }

private:
  const ArenaManifold &arena_;
  const std::unordered_map<CellRef, CellRef> &moved_;
  std::unordered_set<CellRef> targets_;
};

/// One rewrite per distinct payload, across every table of the pass, so two
/// holders of one payload still share it afterwards and `moved` is applied to
/// it once. A null result is a payload that names a dead cell.
class PayloadMemo {
public:
  explicit PayloadMemo(const Renamer &rename) : rename_(rename) {}

  std::shared_ptr<std::vector<CellRef>>
  cells(const std::shared_ptr<const std::vector<CellRef>> &payload) {
    if (!payload) return nullptr;
    if (const auto found = cells_.find(payload.get()); found != cells_.end())
      return found->second;
    auto renamed = std::make_shared<std::vector<CellRef>>();
    renamed->reserve(payload->size());
    for (const auto cell : *payload) {
      const auto to = rename_(cell);
      if (!to) {
        renamed.reset();
        break;
      }
      renamed->push_back(*to);
    }
    cells_.emplace(payload.get(), renamed);
    return renamed;
  }

  std::shared_ptr<IteratorState>
  iterator(const std::shared_ptr<const IteratorState> &payload) {
    if (!payload) return nullptr;
    if (const auto found = iterators_.find(payload.get());
        found != iterators_.end())
      return found->second;
    auto renamed = std::visit(
        [this](const auto &state) -> std::shared_ptr<IteratorState> {
          return rewrite(state);
        },
        *payload);
    iterators_.emplace(payload.get(), renamed);
    return renamed;
  }

private:
  std::shared_ptr<IteratorState> rewrite(const RankIteratorState &state) {
    RankIteratorState next           = state;
    std::optional<CellRef> dimension = state.dimension;
    if (!rename_.rename(next.current) || !rename_.rename(next.start) ||
        !rename_.rename(dimension))
      return nullptr;
    next.dimension = dimension;
    // A cell the walk has seen and that is gone cannot be met again.
    next.seen.clear();
    for (const auto cell : state.seen)
      if (const auto to = rename_(cell)) next.seen.insert(*to);
    return std::make_shared<IteratorState>(std::move(next));
  }
  std::shared_ptr<IteratorState> rewrite(const SequenceIteratorState &state) {
    SequenceIteratorState next = state;
    next.chunks.clear();
    for (const auto &chunk : state.chunks) {
      auto renamed = cells(chunk);
      if (chunk && !renamed) return nullptr;
      next.chunks.push_back(std::move(renamed));
    }
    return std::make_shared<IteratorState>(std::move(next));
  }

  const Renamer &rename_;
  std::unordered_map<const void *, std::shared_ptr<std::vector<CellRef>>>
      cells_;
  std::unordered_map<const void *, std::shared_ptr<IteratorState>> iterators_;
};

/// @p table rebuilt with every key renamed and its entry rewritten by
/// @p entry (which returns false to drop it). Fresh, so renaming a to b
/// never erases the b it has just written.
template <class Map, class Entry>
Map renamedMap(const Map &table, const Renamer &rename, Entry &&entry) {
  Map next;
  next.reserve(table.size());
  for (const auto &[key, value] : table) {
    const auto to = rename(key);
    if (!to) continue;
    auto copy = value;
    if (!entry(copy)) continue;
    next.insert_or_assign(*to, std::move(copy));
  }
  return next;
}

CellSet renamedSet(const CellSet &table, const Renamer &rename) {
  CellSet next;
  next.reserve(table.size());
  for (const auto cell : table)
    if (const auto to = rename(cell)) next.insert(*to);
  return next;
}

} // namespace

std::optional<VortexVM::LiveControl>
VortexVM::liveControlState() const noexcept {
  if (!choiceStack_.empty() || hasActiveFrames() || hasActiveGuards() ||
      !pendingGuardChecks_.empty() || !resumeValues_.empty() ||
      !resumeTokenIds_.empty() ||
      std::ranges::any_of(imageCalls_,
                          [](const auto &entry) {
                            return entry.second && !entry.second->empty();
                          }) ||
      !lazyRuns_.empty())
    return LiveControl::Control;
  const auto live = [](const auto &entry) {
    return entry.second && !entry.second->empty();
  };
  if (std::ranges::any_of(guardScopes_, live)) return LiveControl::GuardScope;
  if (std::ranges::any_of(mutationGroups_, live))
    return LiveControl::MutationGroup;
  return std::nullopt;
}

bool VortexVM::isQuiescent() const {
  if (!hasNoControlState() || activeCursor_) return false;
  const auto halted = [this](const std::optional<CellRef> pc) {
    return !pc || getOpcodeKind(*pc) == OpcodeKind::Halt;
  };
  if (!std::ranges::all_of(
          cursorPC_, [&](const auto &entry) { return halted(entry.second); }))
    return false;
  return !streamCursor_ || halted(getCursorOpcode(*streamCursor_));
}

VortexVM *VortexVM::pruneAssemblyState() {
  // Whatever is keyed by a cell the arena no longer holds is stale, and once
  // the arena mints cells again the same key would name a different cell: a
  // finished stream cursor that stays "owner" blocks every later run.
  const auto gone = [this](const CellRef cell) {
    return !core_.arena().contains(cell);
  };
  forEachCellKeyedTableMut([&](const CellTableRow &, auto &table) {
    using Table = std::remove_cvref_t<decltype(table)>;
    if constexpr (isStreamCursor<Table>) {
      if (table && gone(*table)) table.reset();
    } else if constexpr (isCellSet<Table>) {
      std::erase_if(table, gone);
    } else if constexpr (CellKeyedMap<Table>) {
      const auto stale = [&](const auto &entry) { return gone(entry.first); };
      if constexpr (requires { table.eraseIf(stale); })
        table.eraseIf(stale);
      else
        std::erase_if(table, stale);
    }
    // The resume values are keyed by token id; pruneResumeState drops those
    // whose token cell is gone.
  });
  pruneResumeState();
  return this;
}

VortexVM *VortexVM::forgetCells(const std::span<const CellRef> cells) {
  if (cells.empty()) return this;
  const std::unordered_set<CellRef> forgotten(cells.begin(), cells.end());
  forEachCellKeyedTableMut([&](const CellTableRow &, auto &table) {
    using Table = std::remove_cvref_t<decltype(table)>;
    if constexpr (isStreamCursor<Table>) {
      if (table && forgotten.contains(*table)) table.reset();
    } else if constexpr (isCellSet<Table> || CellKeyedMap<Table>) {
      for (const auto cell : cells) table.erase(cell);
    } else {
      static_assert(std::is_same_v<Table, ResumeValueMap>);
      std::erase_if(table, [&](const auto &entry) {
        return forgotten.contains(entry.second.tokenCell);
      });
    }
  });
  return this;
}

VortexVM *VortexVM::rekeyAfterReclaim(const Reclaimed &reclaimed) {
  if (!isQuiescent())
    throw std::runtime_error(
        "cannot rekey the VM's cell tables with live VM control state");
  const Renamer rename(core_.arena(), reclaimed);
  PayloadMemo memo(rename);
  const auto keep = [](const auto &) { return true; };
  const auto cell = [&rename](std::optional<CellRef> &value) {
    return rename.rename(value);
  };

  // Built aside and swapped in, so an allocation failure leaves every table as
  // it was.
  auto opcodeMap           = renamedMap(opcodeMap_, rename, keep);
  auto memoizedOps         = renamedMap(memoizedOps_, rename, keep);
  auto cursorPC            = renamedMap(cursorPC_, rename, cell);
  auto cellReferences      = renamedMap(cellReferences_, rename, cell);
  auto valueReferenceSlots = renamedMap(valueReferenceSlots_, rename, keep);
  auto streams             = renamedMap(
      streams_, rename, [&](std::shared_ptr<std::vector<CellRef>> &payload) {
        if (!payload) return true;
        payload = memo.cells(payload);
        return payload != nullptr;
      });
  auto iterators          = renamedMap(iterators_, rename,
                                       [&](std::shared_ptr<IteratorState> &payload) {
                                if (!payload) return true;
                                payload = memo.iterator(payload);
                                return payload != nullptr;
                              });
  auto streamSlots        = renamedSet(streamSlots_, rename);
  auto iteratorSlots      = renamedSet(iteratorSlots_, rename);
  auto groupIteratorSlots = renamedSet(groupIteratorSlots_, rename);

  // A quiescent VM has no choice point whose release these would answer.
  opsUnderChoice_.clear();
  opcodeMap_.swap(opcodeMap);
  memoizedOps_.swap(memoizedOps);
  cursorPC_.swap(cursorPC);
  cellReferences_.swap(cellReferences);
  valueReferenceSlots_.swap(valueReferenceSlots);
  streams_.swap(streams);
  iterators_.swap(iterators);
  streamSlots_.swap(streamSlots);
  iteratorSlots_.swap(iteratorSlots);
  groupIteratorSlots_.swap(groupIteratorSlots);

  // A transient entry names nothing a quiescent VM still uses, and clearing it
  // means no rename rebuilds a frame or a group iterator, whose weak owners
  // could not be copied.
  forEachCellKeyedTableMut([](const CellTableRow &row, auto &table) {
    if (row.persistence == CellTableClass::Transient) {
      using Table = std::remove_cvref_t<decltype(table)>;
      if constexpr (isStreamCursor<Table>)
        table.reset();
      else
        table.clear();
    }
  });
  return this;
}

std::vector<VortexVM::CellRegistration>
VortexVM::registrationsOf(const std::span<const CellRef> cells) const {
  std::vector<CellRegistration> found;
  for (const auto cell : cells)
    // Only a registered cell has a registration to carry: an unregistered one
    // is decoded from its own content, which its copy has too. Registering a
    // scalar that merely decodes as a kind (a witness box holding epoch 31)
    // would make a later write to it desync the table (P15).
    if (const auto kind =
            hasOpcodeKind(cell) ? getOpcodeKind(cell) : std::nullopt)
      found.push_back(
          {.cell = cell, .kind = *kind, .memoKey = getMemoKey(cell)});
  return found;
}

VortexVM *VortexVM::adoptRegistrations(
    const std::span<const CellRegistration> registrations,
    const std::unordered_map<CellRef, CellRef> &replacements) {
  for (const auto &registration : registrations) {
    const auto moved = replacements.find(registration.cell);
    if (moved == replacements.end()) continue;
    setOpcodeKind(moved->second, registration.kind);
    if (!registration.memoKey) continue;
    // The kind was memoizable where it was registered, so a refusal here is a
    // table that disagrees with itself, not a user's mistake.
    if (const auto enabled =
            enableMemoization(moved->second, *registration.memoKey);
        !enabled)
      throw std::logic_error(enabled.error());
  }
  return this;
}

VortexVM::StreamOwnership VortexVM::copyStreamOwnership() {
#define VORTEX_STREAM_COPY(member, field, type, cls, restore, group, backing)  \
  VORTEX_CELL_TABLE_##group(.field = member, )
  StreamOwnership copy{VORTEX_VM_CELL_TABLES(VORTEX_STREAM_COPY)};
#undef VORTEX_STREAM_COPY
  // Copied only on a handover, which is the one cost that grows with the
  // tables; the frame tests read this to see it.
#define VORTEX_STREAM_COUNT(member, field, type, cls, restore, group, backing) \
  VORTEX_CELL_TABLE_##group(frameProbe_.entries += member.size();)
  VORTEX_VM_CELL_TABLES(VORTEX_STREAM_COUNT)
#undef VORTEX_STREAM_COUNT
  return copy;
}

void VortexVM::swapStreamOwnership(StreamOwnership &other) noexcept {
#define VORTEX_STREAM_SWAP(member, field, type, cls, restore, group, backing)  \
  VORTEX_CELL_TABLE_##group(member.swap(other.field);)
  VORTEX_VM_CELL_TABLES(VORTEX_STREAM_SWAP)
#undef VORTEX_STREAM_SWAP
}

void VortexVM::clearStreamOwnership() noexcept {
#define VORTEX_STREAM_CLEAR(member, field, type, cls, restore, group, backing) \
  VORTEX_CELL_TABLE_##group(member.clear();)
  VORTEX_VM_CELL_TABLES(VORTEX_STREAM_CLEAR)
#undef VORTEX_STREAM_CLEAR
}

void VortexVM::eraseBackingKey(const CellRef backing) {
#define VORTEX_BACKING_ERASE(member, field, type, cls, restore, group,         \
                             backing_)                                         \
  VORTEX_CELL_TABLE_##backing_(member.erase(backing);)
  VORTEX_VM_CELL_TABLES(VORTEX_BACKING_ERASE)
#undef VORTEX_BACKING_ERASE
}

} // namespace zigzag::vortex
