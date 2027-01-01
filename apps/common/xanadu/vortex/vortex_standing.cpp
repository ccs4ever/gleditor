/**
 * @file vortex_standing.cpp
 * @brief Writes that backtracking does not take back (copyStands, origin.hpp).
 *
 * Backtracking releases what the arena holds since a choice point, and with it
 * every write to an older cell. An assignment that a language means to last, as
 * Icon's `:=`, is therefore done again: the VM keeps a list of such writes, and
 * once backtracking has released a choice point it repeats those made after it.
 * They are then younger than every choice point left, so they stay on the list
 * for those.
 *
 * A term that was made since the choice point goes with it. What the write
 * names is copied before that and made again after it, only when backtracking
 * is about to take it, so an assignment costs the same whatever it assigns.
 */
#include "common/xanadu/vortex/kept_term.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"

#include <algorithm>
#include <ranges>
#include <stdexcept>
#include <unordered_set>
#include <utility>

namespace zigzag::vortex {

namespace {

/// The cell of the scalar that the lazy value @p cell came to, if it did.
std::optional<CellRef> settledScalar(const VortexVM &vm, VortexCore &core,
                                     const CellRef cell) {
  const auto lazy = vm.lazyCell(cell);
  if (!lazy || !lazy->done()) return std::nullopt;
  const auto memo = vm.lazyMemo(*lazy);
  if (memo.size() != 1) return std::nullopt;
  const CellRef value = vm.heldValue(memo.front());
  if (vm.lazyCell(value)) return settledScalar(vm, core, value);
  const auto &arena = core.arena();
  const CellRef master =
      arena.cloneMaster(value, core.dims().clone).value_or(value);
  if (core.vlog().isNil(master) || master == core.emptyListCell() ||
      arena.linked(master, core.dims().grab, DimVector::POS))
    return std::nullopt;
  const auto held = core.render(master);
  return held && !std::holds_alternative<CellReference>(*held)
             ? std::optional{master}
             : std::nullopt;
}

} // namespace

void VortexVM::noteStanding(const CellRef cell) {
  if (choiceStack_.empty()) {
    standing_.clear();
    return;
  }
  auto &arena       = core_.arena();
  const auto origin = core_.originOf(cell);
  StandingWrite write{.cell  = cell,
                      .epoch = arena.epochOfCell(cell),
                      .value = core_.render(cell).value_or(CellValue{Absent{}}),
                      .origin = origin,
                      .originEpoch =
                          origin ? arena.epochOfCell(*origin) : std::nullopt,
                      .floor = std::max(cutFloor_, calleeCutFloor())};
  const auto since = standing_.begin() +
                     static_cast<std::ptrdiff_t>(std::min(
                         choiceStack_.back().standingTail, standing_.size()));
  const auto known =
      std::ranges::find(since, standing_.end(), cell, &StandingWrite::cell);
  if (known != standing_.end())
    *known = std::move(write);
  else
    standing_.push_back(std::move(write));
}

void VortexVM::keepStanding(const ChoicePoint &choice,
                            const std::size_t depth) {
  const auto madeSince = [&choice](const CellRef cell) {
    return zigzag::isEphemeral(cell) &&
           (cell & ~zigzag::ephemeralBit) >= choice.mark.cellCount;
  };
  for (auto &write : standing_ | std::views::drop(choice.standingTail)) {
    const auto *named = std::get_if<CellReference>(&write.value);
    if (named == nullptr || write.floor > depth || madeSince(write.cell) ||
        !madeSince(named->cell))
      continue;
    // A variable holds a scalar as its own content. One that a lazy value came
    // to is made that here, as what reads a variable would take the cell of a
    // plain scalar for a cell the program means.
    if (const auto scalar = settledScalar(*this, core_, named->cell)) {
      write.origin      = core_.originOf(*scalar).value_or(*scalar);
      write.originEpoch = core_.arena().epochOfCell(*write.origin);
      write.value       = core_.render(*scalar).value_or(CellValue{Absent{}});
      continue;
    }
    write.cells = std::make_shared<KeptCells>();
    auto kept = keepHeld(*this, core_, named->cell, choice.mark, *write.cells);
    if (kept.empty()) {
      standing_.resize(choice.standingTail);
      throw std::runtime_error(
          "a variable holds a value that contains itself, which cannot be "
          "kept through backtracking");
    }
    write.kept = std::make_shared<const KeptAnswer>(std::move(kept));
  }
}

void VortexVM::redoStanding(const std::size_t tail, const std::size_t depth) {
  auto &arena      = core_.arena();
  const auto there = [&arena](const CellRef cell,
                              const std::optional<std::uint64_t> epoch) {
    return arena.contains(cell) && arena.epochOfCell(cell) == epoch;
  };
  const auto since = standing_.begin() + static_cast<std::ptrdiff_t>(tail);
  // A variable of a call that backtracking left is gone with it.
  const auto gone =
      std::remove_if(since, standing_.end(), [&](const StandingWrite &write) {
        return write.floor > depth || !there(write.cell, write.epoch);
      });
  standing_.erase(gone, standing_.end());
  for (auto &write : standing_ | std::views::drop(tail)) {
    arena.consumeWork();
    if (write.kept) {
      const auto linked = mintCells(*this, core_, *write.cells);
      write.value =
          CellReference{mintAnswer(*this, core_, *write.kept, linked)};
      write.kept.reset();
      write.cells.reset();
    }
    if (const auto *named = std::get_if<CellReference>(&write.value))
      core_.setReference(write.cell, named->cell);
    else
      core_.writeValue(write.cell, 0, std::nullopt, write.value);
    if (write.origin && there(*write.origin, write.originEpoch))
      core_.setOrigin(write.cell, *write.origin);
  }
  // The choice point below holds them too, where it may have some of the same
  // cells from before: each is to be there once.
  mergeStanding();
}

void VortexVM::mergeStanding() {
  if (choiceStack_.empty()) {
    standing_.clear();
    return;
  }
  const std::size_t tail = choiceStack_.back().standingTail;
  if (standing_.size() <= tail + 1) return;
  std::unordered_set<CellRef> later;
  const auto since = standing_.begin() + static_cast<std::ptrdiff_t>(tail);
  // From the newest on, so that each cell keeps its latest.
  auto kept = standing_.end();
  for (auto at = standing_.end(); at != since;)
    if (later.insert((--at)->cell).second && --kept != at)
      *kept = std::move(*at);
  standing_.erase(since, kept);
}

bool VortexVM::hasStandingWrites() const noexcept { return !standing_.empty(); }

VortexVM *VortexVM::dropStandingWrites() noexcept {
  standing_.clear();
  // Open choice points must not skip writes still to come.
  for (auto &choice : choiceStack_) choice.standingTail = 0;
  return this;
}

} // namespace zigzag::vortex
