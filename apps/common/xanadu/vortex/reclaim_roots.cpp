/**
 * @file reclaim_roots.cpp
 * @brief The shared collection with the VM's table rekeying
 *        (vortex-module-abi.md §7.14).
 */
#include "common/xanadu/vortex/reclaim_roots.hpp"

#include <stdexcept>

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
  return result;
}

} // namespace zigzag::vortex
