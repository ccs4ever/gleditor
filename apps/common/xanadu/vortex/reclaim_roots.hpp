/**
 * @file reclaim_roots.hpp
 * @brief The one collection of an arena from a caller's roots that keeps the
 *        VM's cell-keyed tables right (vortex-module-abi.md §7.14).
 *
 * A closure is cells and reference cells, so the arena moves it like any
 * other cell (design/projects/vortex-arena-moves-closures.md). The VM's
 * tables are keyed by cell number, so after the move they are rekeyed from it.
 * The module ABI's context and VQLEngine::reclaim both call this; each keeps
 * its own roots, witnesses and decline policy.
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

class VortexCore;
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
  ReclaimOptions options;
  /// A VM keyed by cell number exists and this collection cannot rename its
  /// tables (it has live control state), so a closure's cells, whose
  /// instruction kinds those tables may hold, are not moved.
  bool tablesNotRenamed{false};
};

struct ReclaimRootsResult {
  Reclaimed reclaimed;

  /// Where @p cell is after the collection: a moved cell's new number, or
  /// @p cell itself.
  [[nodiscard]] CellRef to(const CellRef cell) const {
    const auto found = reclaimed.moved.find(cell);
    return found == reclaimed.moved.end() ? cell : found->second;
  }
  [[nodiscard]] bool renamed(const CellRef cell) const {
    return reclaimed.moved.contains(cell);
  }
};

/// Collects @p core's arena. A closure moves with the rest unless
/// ReclaimRootsRequest::tablesNotRenamed says a VM holds tables this
/// collection cannot rename. @p tableVm, when given, is rekeyed from the
/// moves; it must be quiescent, which is checked (throwing std::logic_error)
/// before anything moves. An integer that names a closure never moves. A
/// refusal changes nothing.
[[nodiscard]] std::expected<ReclaimRootsResult, ReclaimRefused>
reclaimRoots(VortexCore &core, VortexVM *tableVm,
             const ReclaimRootsRequest &request);

} // namespace zigzag::vortex
