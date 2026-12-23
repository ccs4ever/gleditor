/**
 * @file reclaim_roots.cpp
 * @brief The shared collection with the VM's table rekeying
 *        (vortex-module-abi.md §7.14).
 */
#include "common/xanadu/vortex/reclaim_roots.hpp"

#include <stdexcept>

#include "common/xanadu/vortex/closure_witness.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"
#include "common/xanadu/zigzag/arena_copy_out.hpp"

namespace zigzag::vortex {

std::expected<ReclaimRootsResult, ReclaimRefused>
reclaimRoots(VortexCore &core, VortexVM *const tableVm,
             const ReclaimRootsRequest &request) {
  // Checked before anything moves: a rekey that refused after the swap would
  // leave the arena collected and the tables naming the old numbers.
  if (tableVm != nullptr && !tableVm->isQuiescent())
    throw std::logic_error(
        "a collection that rekeys the VM's tables needs a quiescent VM");
  ArenaManifold &arena = core.arena();

  // A closure's own cells move like any: its records are references the
  // arena renumbers. What the arena cannot see is the instruction kind a VM
  // may key by a body's cell number, which only a rekey carries, so a closure
  // moves unless such a VM cannot be rekeyed. An integer that names a closure
  // never moves: a number is not a reference.
  const auto claim   = core.dims().runtimeObjectClaim;
  const auto mayMove = [&](const CellRef cell) {
    const auto object = runtimeObjectOf(arena, cell, claim);
    return !object || (*object == cell && !request.tablesNotRenamed);
  };
  auto done = arena.reclaim(request.pinned, request.roots, request.namedBy,
                            mayMove, request.options);
  if (!done) return std::unexpected(done.error());
  ReclaimRootsResult result{.reclaimed = std::move(*done)};
  if (tableVm != nullptr) tableVm->rekeyAfterReclaim(result.reclaimed);
  // After the rekey: a write guard reads the VM's tables, which until then
  // still name the old numbers a witness box's new one may equal.
  // Every renumbered cell is a later epoch, so a closure root the move
  // carried holds the epoch of the cell it replaced until it is taken again.
  std::vector<CellRef> remade;
  remade.reserve(result.reclaimed.moved.size());
  for (const auto &[from, to] : result.reclaimed.moved) remade.push_back(to);
  refreshClosureWitnesses(core, remade);
  return result;
}

} // namespace zigzag::vortex
