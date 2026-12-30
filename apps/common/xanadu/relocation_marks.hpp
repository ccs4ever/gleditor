#ifndef COMMON_XANADU_RELOCATION_MARKS_HPP
#define COMMON_XANADU_RELOCATION_MARKS_HPP

#include <array>
#include <cstdint>
#include <limits>
#include <optional>
#include <string_view>
#include <unordered_set>
#include <vector>

#include "common/xanadu/foreign_op_handle.hpp"
#include "common/xanadu/vortex/vortex_core.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"

namespace xanadu {

class MicroversionId;
class Store;

/// Resolve a dimension without creating it. The core's d.dims walk is
/// authoritative when available; link evidence also finds rank-only dims in
/// null-base scratch arenas, which are intentionally absent from arenaDims_.
[[nodiscard]] inline std::optional<zigzag::DimRef>
findDimensionByName(const zigzag::ArenaManifold &arena,
                    const std::string_view name,
                    const zigzag::vortex::VortexCore *core = nullptr) {
  if (core) {
    if (const auto found = core->findDimension(name)) return found;
  }

  for (const auto dim : arena.dimensions())
    if (arena.textOf(dim) == name) return dim;

  for (const auto &slot : arena.cells()) {
    for (const auto &edge : arena.dimensionsOf(slot.birthOp)) {
      if (arena.textOf(edge.dim) == name) return edge.dim;
      if (arena.textOf(edge.dim) != "d.dims") continue;
      for (const auto dir : std::array{zigzag::DimVector::POS,
                                       zigzag::DimVector::NEG})
        if (const auto neighbor = edge.neighbor(dir);
            neighbor && arena.textOf(*neighbor) == name)
          return *neighbor;
    }
  }
  return std::nullopt;
}

/// Decode a slot already declared a reference by a marker or wing position.
/// Integer shape alone does not declare a reference.
[[nodiscard]] inline std::optional<zigzag::CellRef>
relocationTarget(const zigzag::ArenaManifold &arena,
                 const zigzag::CellRef slot) {
  std::optional<zigzag::CellRef> target;
  switch (arena.valueKindOf(slot)) {
  case ValueKind::Int64:
    if (const auto value = arena.asInt64(slot);
        value && *value >= 0 &&
        static_cast<std::uint64_t>(*value) <=
            std::numeric_limits<zigzag::CellRef>::max())
      target = static_cast<zigzag::CellRef>(*value);
    break;
  case ValueKind::OpHandle:
    target = arena.handleTarget(slot);
    break;
  default:
    break;
  }
  return target && arena.contains(*target) ? target : std::nullopt;
}

/// Add a fresh relocation marker to a cell. Markers are unique because link()
/// gives each marker cell one owner under the dimension's two-degree topology.
inline zigzag::ArenaManifold *
markCellRelocation(zigzag::ArenaManifold &arena,
                   zigzag::vortex::VortexCore &core,
                   const zigzag::CellRef cell) {
  const auto marker = arena.makeCell(cellRelocationMarker);
  zigzag::expectWritten(
      arena.link(cell, core.findOrMintDimension(cellRelocationDimension),
                 zigzag::DimVector::POS, marker));
  return &arena;
}

/// A ref-valued Int64 cell with its relocation declaration.
[[nodiscard]] inline zigzag::CellRef refCell(zigzag::ArenaManifold &arena,
                                             zigzag::vortex::VortexCore &core,
                                             const zigzag::CellRef ref) {
  const auto cell = arena.makeScalarCell(static_cast<std::int64_t>(ref));
  markCellRelocation(arena, core, cell);
  return cell;
}

/// Cells carrying the exact d.mesh.relocation -> "cell" declaration.
[[nodiscard]] inline std::vector<zigzag::CellRef>
markedRelocationSlots(const zigzag::ArenaManifold &arena) {
  const auto markerDim = findDimensionByName(arena, cellRelocationDimension);
  std::vector<zigzag::CellRef> slots;
  if (!markerDim) return slots;

  for (const auto &slot : arena.cells()) {
    const auto cell = slot.birthOp;
    if (!arena.holdsOwn(cell)) continue;
    const auto marker = arena.linked(cell, *markerDim, zigzag::DimVector::POS);
    if (marker && arena.textOf(*marker) == cellRelocationMarker)
      slots.push_back(cell);
  }
  return slots;
}

/// Referents that must be included as extra promotion roots: the marked
/// Int64 payloads the edge walk cannot see. An OpHandle mark needs no
/// seed — promote's own isCellRelocationHandle arm follows a marked
/// handle's target during the walk — so harvesting handles would only
/// inflate the root set with operands already reachable (every native
/// bindInput/bindOutput slot is marked).
[[nodiscard]] inline std::vector<zigzag::CellRef>
harvestRelocationTargets(const zigzag::ArenaManifold &arena) {
  std::vector<zigzag::CellRef> targets;
  for (const auto slot : markedRelocationSlots(arena)) {
    if (arena.valueKindOf(slot) != ValueKind::Int64) continue;
    if (const auto target = relocationTarget(arena, slot);
        target && zigzag::isEphemeral(*target))
      targets.push_back(*target);
  }
  return targets;
}

/// The extraRoots a promote of @p root owes its marked Int64 payloads.
/// Walks the same discovery promote() itself runs — dimension edges
/// minus the d.lineage tail and (unless @p wholeSpace) d.dims, marked
/// OpHandle targets, proxies and unshadowed base cells left unexpanded —
/// plus the one arm promote lacks: a marked Int64 payload is an edge
/// whose ephemeral target must become a root, and that target joins the
/// walk so marks nested inside its subgraph surface too. Scoping to the
/// walk is load-bearing: an arena-wide sweep also reaches stdlib-internal
/// refCells (goal/dim spellings bootstrap mints) whose subgraphs pull
/// unrelated apparatus — the stdlib image record among them — into a
/// publish that never named them.
[[nodiscard]] inline std::vector<zigzag::CellRef>
harvestRelocationTargetsFor(const zigzag::ArenaManifold &arena,
                            const zigzag::CellRef root,
                            const bool wholeSpace = false) {
  std::vector<zigzag::CellRef> targets;
  if (!arena.contains(root) || arena.isProvenanceCell(root)) return targets;

  const auto markerDim = findDimensionByName(arena, cellRelocationDimension);
  std::unordered_set<zigzag::CellRef> seen, queued, targetSeen;
  std::vector<zigzag::CellRef> frontier;

  // An ephemeral referent of a marked Int64 slot becomes a promote root;
  // it joins the walk itself so marks nested in its subgraph are found.
  const auto noteTarget = [&](const zigzag::CellRef target) {
    if (!targetSeen.insert(target).second) return;
    targets.push_back(target);
    if (queued.insert(target).second) frontier.push_back(target);
  };
  // The same edge test markedRelocationSlots applies, per cell: the
  // manifest is d.mesh.relocation's POS wing holding "cell".
  const auto checkMark = [&](const zigzag::CellRef cell) {
    if (!markerDim || arena.valueKindOf(cell) != ValueKind::Int64) return;
    const auto marker = arena.linked(cell, *markerDim, zigzag::DimVector::POS);
    if (!marker || arena.textOf(*marker) != cellRelocationMarker) return;
    if (const auto target = relocationTarget(arena, cell);
        target && zigzag::isEphemeral(*target))
      noteTarget(*target);
  };
  const auto noteCell = [&](const zigzag::CellRef cell, const bool expand) {
    if (!arena.contains(cell) || arena.isProvenanceCell(cell))
      return;
    if (seen.insert(cell).second) checkMark(cell);
    if (expand && queued.insert(cell).second) frontier.push_back(cell);
  };

  noteCell(root, true);
  for (std::size_t i = 0; i < frontier.size(); ++i) {
    const auto current = frontier[i];
    if ((current != root && !zigzag::isEphemeral(current) &&
         !arena.holdsOwn(current)) ||
        arena.isProxy(current)) {
      continue;
    }
    // Mark-seeded targets enter the frontier without passing noteCell, so
    // their own marks are checked here; noteCell-seeded cells re-check
    // harmlessly (targetSeen dedupes).
    checkMark(current);
    if (xanadu::isCellRelocationHandle(arena, current)) {
      if (const auto target = arena.handleTarget(current);
          target && arena.contains(*target))
        noteCell(*target, true);
    }
    for (const auto &edge : arena.dimensionsOf(current)) {
      const auto dimName = arena.textOf(edge.dim);
      if (dimName == "d.lineage" || (dimName == "d.dims" && !wholeSpace)) {
        continue;
      }
      noteCell(edge.dim, false);
      noteCell(edge.pos, true);
      noteCell(edge.neg, true);
    }
  }
  return targets;
}

/// Restate every marked Int64 payload at its referent's persistent twin —
/// the dimension-agnostic tail of the promote path, run after promote()
/// with its Promoted mapping. promote() translates OpHandle referents at
/// mint time but copies Int64 payloads verbatim, so an Int64 mark's bits
/// still name the arena position — dead on the folded manifold. OpHandle
/// marks need no pass: the handle arm already wrote the twin. The sweep
/// reads no d.refs/d.ref vocabulary, so it serves arenas restateRefSlots
/// cannot reach (its early return when the vagent dims are absent).
/// @return the version the last restate wrote — the physical head a
///         repointCurrentVersion must name.
[[nodiscard]] MicroversionId
restateMarkedSlots(Store &store, MicroversionId version,
                   const zigzag::ArenaManifold &arena,
                   const zigzag::Promoted &promoted);

} // namespace xanadu

#endif // COMMON_XANADU_RELOCATION_MARKS_HPP
