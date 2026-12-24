#include "common/xanadu/vortex/closure_witness.hpp"

#include <format>
#include <stdexcept>

#include "common/xanadu/vortex/view_cells.hpp"

namespace zigzag::vortex {
namespace {

/// Whether @p cell is a closure value root: its claim link names a cell whose
/// text is the closure value claim. Bounded by the tag's own length, so a long
/// text is no tag.
[[nodiscard]] bool isClosureValueRoot(const VortexCore &core,
                                      const CellRef cell) {
  const auto claim = core.dims().runtimeObjectClaim;
  if (!claim) return false;
  const auto &arena = core.arena();
  const auto kind   = arena.linked(cell, *claim, DimVector::POS);
  if (!kind) return false;
  std::uint64_t bytes = 0;
  for (const auto &span : arena.contentOf(*kind)) bytes += span.length;
  return bytes == closureValueClaimText.size() &&
         arena.textOf(*kind) == closureValueClaimText;
}

} // namespace

void witnessClosureRoot(VortexCore &core, const CellRef root) {
  auto &arena     = core.arena();
  const auto box  = arena.mintWitness(root);
  const auto edge = core.findOrMintDimension(viewEpochDimension);
  if (!box) throw std::logic_error("a closure root has no epoch to record");
  expectWritten(arena.link(root, edge, DimVector::POS, *box));
}

void refreshClosureWitnesses(VortexCore &core,
                             const std::span<const CellRef> cells) {
  const auto edge = core.findDimension(viewEpochDimension);
  if (!edge) return;
  auto &arena = core.arena();
  for (const auto cell : cells) {
    if (!arena.contains(cell)) continue;
    const auto box = arena.linked(cell, *edge, DimVector::POS);
    if (box && arena.asInt64(*box) != kModuleWitness &&
        isClosureValueRoot(core, cell))
      arena.refreshWitness(*box, cell);
  }
}

bool settleModuleWitnesses(VortexCore &core,
                           const std::span<const CellRef> cells) {
  const auto edge = core.findDimension(viewEpochDimension);
  if (!edge) return false;
  auto &arena  = core.arena();
  bool changed = false;
  for (const auto cell : cells) {
    if (!arena.contains(cell)) continue;
    const auto box = arena.linked(cell, *edge, DimVector::POS);
    if (!box || arena.asInt64(*box) == kModuleWitness ||
        !isClosureValueRoot(core, cell))
      continue;
    expectWritten(
        arena.setValueBits(*box, xanadu::ValueKind::Int64,
                           static_cast<std::uint64_t>(kModuleWitness)));
    changed = true;
  }
  return changed;
}

std::optional<std::string> closureStaleReason(const VortexCore &core,
                                              const CellRef cell) {
  const auto &arena = core.arena();
  if (!arena.contains(cell))
    return std::format(
        "closure {} is stale: {} (its number was released and "
        "may name another cell now)",
        cell, ArenaManifold::toString(ArenaManifold::Freshness::NoCell));
  const auto edge = core.findDimension(viewEpochDimension);
  const auto box =
      edge ? arena.linked(cell, *edge, DimVector::POS) : std::nullopt;
  if (box && arena.asInt64(*box) == kModuleWitness) return std::nullopt;
  const auto outcome = arena.freshness(cell, box);
  if (outcome == ArenaManifold::Freshness::Fresh) return std::nullopt;
  if (!isClosureValueRoot(core, cell)) return std::nullopt;
  return std::format("closure {} is stale: {} (its number was released and may "
                     "name another cell now)",
                     cell, ArenaManifold::toString(outcome));
}

} // namespace zigzag::vortex
