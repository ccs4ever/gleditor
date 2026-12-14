/**
 * @file reclaim_roots.cpp
 * @brief The shared collection with held-closure capture and table rekeying
 *        (vortex-module-abi.md §7.14).
 */
#include "common/xanadu/vortex/reclaim_roots.hpp"

#include <algorithm>
#include <format>
#include <optional>
#include <stdexcept>
#include <unordered_set>
#include <vector>

#include "common/xanadu/vortex/held_closure.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"
#include "common/xanadu/zigzag/arena_copy_out.hpp"

namespace zigzag::vortex {

std::expected<ReclaimRootsResult, ReclaimRefused>
reclaimRoots(VortexVM &captureVm, VortexVM *const tableVm,
             const ReclaimRootsRequest &request) {
  // Checked before anything moves: a rekey that refused after the swap would
  // leave the arena collected and the tables naming the old numbers.
  if (tableVm != nullptr && !tableVm->isQuiescent())
    throw std::logic_error(
        "a collection that rekeys the VM's tables needs a quiescent VM");
  VortexCore &core     = captureVm.core();
  ArenaManifold &arena = core.arena();
  std::vector<CellRef> roots(request.roots.begin(), request.roots.end());

  // One image for every held root (joint capture): a closure two roots share
  // moves as one, so it is still one closure afterwards.
  std::vector<CellRef> heldMoves;
  HeldClosureImage heldImage;
  if (const auto heldDim = heldClosureDimension(core)) {
    // Below the arena's own floor a cell keeps its number, so a copy of it
    // would only be a second closure.
    const auto movableFrom = std::max(request.pinned, arena.identityFloor());
    std::unordered_set<CellRef> offered;
    std::vector<CellRef> offeredRoots;
    for (const auto root : roots) {
      const auto dense = arena.denseOf(root);
      if (!dense || *dense < movableFrom || !offered.insert(root).second ||
          !heldClosureEpoch(arena, *heldDim, root))
        continue;
      offeredRoots.push_back(root);
    }
    // A held closure below movableFrom keeps its number and epoch, so a
    // closure that captured it keeps naming it; one at or above it moves, and
    // is copied into the image beside its capturers.
    if (!offeredRoots.empty()) {
      auto joint =
          captureClosures(captureVm, offeredRoots, request.heldClosureNodes,
                          WorkCharge::Uncharged, movableFrom);
      for (std::size_t at = 0; at < offeredRoots.size(); ++at)
        if (joint.perRoot[at]) heldMoves.push_back(offeredRoots[at]);
      heldImage = std::move(joint.image);
    }
    std::erase_if(roots, [&](const CellRef root) {
      return std::ranges::find(heldMoves, root) != heldMoves.end();
    });
  }

  const auto claim   = core.dims().runtimeObjectClaim;
  const auto mayMove = [&](const CellRef cell) {
    return !carriesRuntimeObjectClaim(arena, cell, claim);
  };
  auto done = arena.reclaim(request.pinned, roots, request.namedBy, mayMove,
                            request.options);
  if (!done) return std::unexpected(done.error());

  ReclaimRootsResult result{.reclaimed = std::move(*done), .heldMoved = {}};
  // Rekeyed before the closures are assembled, so their op registrations are
  // made at their final numbers and nothing renames them again.
  if (tableVm != nullptr) tableVm->rekeyAfterReclaim(result.reclaimed);
  if (!heldMoves.empty()) {
    // The old closures' entries named cells the collection freed.
    captureVm.pruneAssemblyState();
    const auto made =
        assembleClosures(captureVm, heldImage, WorkCharge::Uncharged);
    if (!made)
      throw std::runtime_error(
          std::format("a held closure could not be assembled again after "
                      "the collection: {}",
                      made.error().message));
    for (std::size_t at = 0; at < heldMoves.size(); ++at)
      result.heldMoved.emplace(heldMoves[at], (*made)[at]);
  }
  return result;
}

} // namespace zigzag::vortex
