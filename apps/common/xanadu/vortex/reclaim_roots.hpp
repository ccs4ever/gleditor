/**
 * @file reclaim_roots.hpp
 * @brief The one collection of an arena from a caller's roots that keeps held
 *        closures and the VM's cell-keyed tables right (vortex-module-abi.md
 *        §7.14).
 *
 * A held closure names its cells by number, so it cannot move cell by cell;
 * its image is by value, so it moves as a whole: captured before the
 * collection, left out of the roots, and assembled again after it. The VM's
 * tables are keyed by cell number, so after the move they are rekeyed before
 * the closures are assembled, and the assembly registers their ops at their
 * final numbers. The module ABI's context and VQLEngine::reclaim both call
 * this; each keeps its own roots, witnesses and decline policy.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <unordered_map>

#include "common/xanadu/zigzag/arena_manifold.hpp"
#include <gleditor/cpp26.hpp>

namespace zigzag::vortex {

class VortexVM;

struct ReclaimRootsRequest {
  /// Cells below max(pinned, identityFloor()) keep their numbers.
  std::uint32_t pinned{0};
  std::span<const CellRef> roots;
  /// Reports the cells a reached cell names by integer, which the arena
  /// cannot see (a view handle's boxes, say).
  gleditor::cpp26::function_ref<void(
      CellRef, gleditor::cpp26::function_ref<void(CellRef)>)>
      namedBy;
  /// The node limit of each held closure's capture.
  std::size_t heldClosureNodes{0};
  ReclaimOptions options;
};

struct ReclaimRootsResult {
  Reclaimed reclaimed;
  /// Each held-closure root that moved as an image: old root to new root.
  std::unordered_map<CellRef, CellRef> heldMoved;

  /// Where @p cell is after the collection: a held root's new root, a moved
  /// cell's new number, or @p cell itself.
  [[nodiscard]] CellRef to(const CellRef cell) const {
    if (const auto held = heldMoved.find(cell); held != heldMoved.end())
      return held->second;
    const auto found = reclaimed.moved.find(cell);
    return found == reclaimed.moved.end() ? cell : found->second;
  }
  [[nodiscard]] bool renamed(const CellRef cell) const {
    return heldMoved.contains(cell) || reclaimed.moved.contains(cell);
  }
};

/// Collects @p captureVm's arena. Held-closure roots at or above the movable
/// floor are captured by value through @p captureVm and assembled again after
/// the move; a root whose capture refuses stays a root, and the collection
/// declines on it as Unmovable. A cell that carries the runtime-object claim
/// never moves. On success @p tableVm, when given, is rekeyed from the moves
/// before the closures are assembled; it must be quiescent, which is checked
/// (throwing std::logic_error) before anything moves. A refusal changes
/// nothing. Throws when a captured
/// closure cannot be assembled again, which leaves the arena collected and the
/// closure lost: an invariant violation, not a decline.
[[nodiscard]] std::expected<ReclaimRootsResult, ReclaimRefused>
reclaimRoots(VortexVM &captureVm, VortexVM *tableVm,
             const ReclaimRootsRequest &request);

} // namespace zigzag::vortex
