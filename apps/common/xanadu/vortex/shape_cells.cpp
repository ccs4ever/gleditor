#include "common/xanadu/vortex/shape_cells.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <format>
#include <stdexcept>
#include <vector>

#include "common/xanadu/zigzag/cell_views.hpp"

namespace zigzag::vortex {
using zigzag::CellRef;
using zigzag::DimVector;

std::optional<ShapeDimensions>
findShapeDimensions(const zigzag::vortex::VortexCore &core) {
  ShapeDimensions dims;
  const std::array<std::pair<zigzag::DimRef *, std::string_view>, 15> names{{
      {&dims.marker, shapeMarkerDimension},
      {&dims.rule, viewRuleDimension},
      {&dims.kind, viewKindDimension},
      {&dims.to, viewToDimension},
      {&dims.neg, viewNegDimension},
      {&dims.bidir, viewBidirDimension},
      {&dims.dir, viewDirDimension},
      {&dims.target, shapeTargetDimension},
      {&dims.voided, shapeVoidDimension},
      {&dims.nested, shapeNestedDimension},
      {&dims.late, shapeLateDimension},
      {&dims.via, shapeViaDimension},
      {&dims.fn, shapeFunctionDimension},
      {&dims.dim, dimensionEdgeDimension},
      {&dims.epoch, viewEpochDimension},
  }};
  for (const auto &[slot, name] : names) {
    const auto found = core.findDimension(name);
    if (!found) return std::nullopt;
    *slot = *found;
  }
  return dims;
}

ShapeDimensions ensureShapeDimensions(zigzag::vortex::VortexCore &core) {
  return ShapeDimensions{
      .marker = core.findOrMintDimension(shapeMarkerDimension),
      .rule   = core.findOrMintDimension(viewRuleDimension),
      .kind   = core.findOrMintDimension(viewKindDimension),
      .to     = core.findOrMintDimension(viewToDimension),
      .neg    = core.findOrMintDimension(viewNegDimension),
      .bidir  = core.findOrMintDimension(viewBidirDimension),
      .dir    = core.findOrMintDimension(viewDirDimension),
      .target = core.findOrMintDimension(shapeTargetDimension),
      .voided = core.findOrMintDimension(shapeVoidDimension),
      .nested = core.findOrMintDimension(shapeNestedDimension),
      .late   = core.findOrMintDimension(shapeLateDimension),
      .via    = core.findOrMintDimension(shapeViaDimension),
      .fn     = core.findOrMintDimension(shapeFunctionDimension),
      .dim    = core.findOrMintDimension(dimensionEdgeDimension),
      .epoch  = core.findOrMintDimension(viewEpochDimension),
  };
}

void markHandleWhole(zigzag::vortex::VortexCore &core, const CellRef handle) {
  if (const auto self = core.makeReference(handle))
    zigzag::expectWritten(
        core.arena().link(handle, core.dims().grab, DimVector::POS, *self));
}

void recordShapeWitness(zigzag::ArenaManifold &arena,
                        const ShapeDimensions &dims, const CellRef shape) {
  if (const auto box = arena.mintWitness(shape))
    zigzag::expectWritten(arena.link(shape, dims.epoch, false, *box));
}

std::optional<NestedShape> nestedShapeOf(const zigzag::ArenaManifold &arena,
                                         const ShapeDimensions &dims,
                                         const CellRef rule) {
  const auto edge = arena.linked(rule, dims.nested, DimVector::POS);
  if (!edge) return std::nullopt;
  // A copy is a shape cell and carries no value; a shared handle is a
  // reference cell naming it.
  if (const auto named = arena.handleTarget(*edge))
    return NestedShape{.shape = *named, .box = *edge};
  return NestedShape{.shape = *edge, .box = std::nullopt};
}

void linkSharedShape(zigzag::ArenaManifold &arena, const ShapeDimensions &dims,
                     const CellRef rule, const CellRef handle) {
  const auto box = arena.makeReference(handle);
  if (!box)
    throw std::logic_error("a shared shape handle is no cell of this arena");
  zigzag::expectWritten(arena.link(rule, dims.nested, false, *box));
}

namespace {

/// How a walk of a shape and the shapes nested under it ended.
enum class Walk : std::uint8_t { Finished, Stopped, TooDeep, Dangling };

std::string depthReason(const std::size_t maxDepth) {
  // The wording the compiler uses when it refuses to write such a nest.
  return std::format("shape value exceeds maximum nesting depth {}", maxDepth);
}

/// The refusal a walk that did not finish or stop says, by name.
std::optional<std::string> walkRefusal(const Walk ended,
                                       const std::size_t maxDepth) {
  if (ended == Walk::TooDeep) return depthReason(maxDepth);
  if (ended == Walk::Dangling)
    return std::string{
        "a shape nested in a handle names a cell that is no longer there: "
        "the handle it shares was released"};
  return std::nullopt;
}

/// Calls @p visit on @p shape and on every shape nested under it, walking the
/// rule rank and each rule's nested edge. A nested edge to a shared handle
/// (d.vortex.nested through a box) is followed only when @p followShared: a
/// caller that rewrites or refreshes per handle visits the shared handle on
/// its own, so following would do it twice. @p visit answers true to stop. A
/// rank is walked with zigzag::rank, which ends at a dead end, a self-link, a
/// ring closing on its start or the traversal bound, so a rank of rules that
/// loops back ends where it began. A nested edge is not a rank and has no
/// start to come back to, so a shape that nests itself, however far round, is
/// bounded by @p maxDepth (vortex.shape.max_depth) and refused by name there
/// instead of being remembered in a set: the bound is a number the owner can
/// read, and the walk allocates nothing.
template <class Visit>
Walk walkShapes(const zigzag::ArenaManifold &arena, const ShapeDimensions &dims,
                const CellRef shape, Visit &&visit, const std::size_t maxDepth,
                const bool followShared, const std::size_t depth = 0) {
  if (depth > maxDepth) return Walk::TooDeep;
  if (visit(shape)) return Walk::Stopped;
  // The head is the shape itself; its rule rank starts at its first rule.
  const auto first = arena.linked(shape, dims.rule, DimVector::POS);
  if (!first) return Walk::Finished;
  for (const CellRef rule : zigzag::rank(arena, *first, dims.rule)) {
    const auto inner = nestedShapeOf(arena, dims, rule);
    if (!inner) continue;
    if (inner->box && !followShared) continue;
    if (!arena.contains(inner->shape)) {
      // A copy's cell is reached by a link, so it is there; a shared handle is
      // named by number, and a number can outlive what it named.
      if (inner->box) return Walk::Dangling;
      continue;
    }
    if (const auto ended = walkShapes(arena, dims, inner->shape, visit,
                                      maxDepth, followShared, depth + 1);
        ended != Walk::Finished)
      return ended;
  }
  return Walk::Finished;
}

} // namespace

std::optional<std::string>
refreshShapeWitnesses(zigzag::ArenaManifold &arena, const ShapeDimensions &dims,
                      const std::span<const CellRef> handles,
                      const std::size_t maxDepth) {
  for (const CellRef handle : handles) {
    if (!arena.contains(handle) || !carriesShapeMarker(arena, handle)) continue;
    std::vector<CellRef> shapes;
    const auto ended = walkShapes(
        arena, dims, handle,
        [&](const CellRef shape) {
          shapes.push_back(shape);
          return false;
        },
        maxDepth, false);
    if (const auto refused = walkRefusal(ended, maxDepth)) return refused;
    for (const CellRef shape : shapes) {
      if (const auto witness = arena.linked(shape, dims.epoch, DimVector::POS))
        arena.refreshWitness(*witness, shape);
    }
  }
  return std::nullopt;
}

std::expected<bool, std::string> hasLateRule(const zigzag::ArenaManifold &arena,
                                             const ShapeDimensions &dims,
                                             const CellRef shape,
                                             const std::size_t maxDepth) {
  const auto ended = walkShapes(
      arena, dims, shape,
      [&](const CellRef level) {
        const auto first = arena.linked(level, dims.rule, DimVector::POS);
        if (!first) return false;
        for (const CellRef rule : zigzag::rank(arena, *first, dims.rule))
          if (arena.linked(rule, dims.late, DimVector::POS) == rule)
            return true;
        return false;
      },
      maxDepth, true);
  if (const auto refused = walkRefusal(ended, maxDepth))
    return std::unexpected(*refused);
  return ended == Walk::Stopped;
}

std::expected<std::vector<CellRef>, std::string>
viaTargets(const zigzag::ArenaManifold &arena, const ShapeDimensions &dims,
           const CellRef shape, const std::size_t maxDepth) {
  std::vector<CellRef> paths;
  const auto ended = walkShapes(
      arena, dims, shape,
      [&](const CellRef level) {
        const auto first = arena.linked(level, dims.rule, DimVector::POS);
        if (!first) return false;
        for (const CellRef rule : zigzag::rank(arena, *first, dims.rule))
          if (const auto path = arena.linked(rule, dims.via, DimVector::POS))
            paths.push_back(*path);
        return false;
      },
      maxDepth, true);
  if (const auto refused = walkRefusal(ended, maxDepth))
    return std::unexpected(*refused);
  return paths;
}

std::expected<std::vector<CellRef>, std::string>
sharedShapeBoxes(const zigzag::ArenaManifold &arena,
                 const ShapeDimensions &dims, const CellRef shape,
                 const std::size_t maxDepth) {
  std::vector<CellRef> boxes;
  const auto ended = walkShapes(
      arena, dims, shape,
      [&](const CellRef level) {
        const auto first = arena.linked(level, dims.rule, DimVector::POS);
        if (!first) return false;
        for (const CellRef rule : zigzag::rank(arena, *first, dims.rule))
          if (const auto inner = nestedShapeOf(arena, dims, rule);
              inner && inner->box)
            boxes.push_back(*inner->box);
        return false;
      },
      maxDepth, false);
  if (const auto refused = walkRefusal(ended, maxDepth))
    return std::unexpected(*refused);
  return boxes;
}

std::string shapeWitnessMissingReason(const bool outermost) {
  return std::string{outermost ? "a shape handle"
                               : "a shape nested in a handle"} +
         " has no epoch witness: it was not made in this session, "
         "so whether its number still names the cell it was made with cannot "
         "be told";
}

std::optional<std::string> staleShapeReason(const zigzag::ArenaManifold &arena,
                                            const ShapeDimensions &dims,
                                            const CellRef shape,
                                            const std::size_t maxDepth) {
  std::optional<std::string> reason;
  const auto ended = walkShapes(
      arena, dims, shape,
      [&](const CellRef level) {
        const auto witness = arena.linked(level, dims.epoch, DimVector::POS);
        const std::string what =
            level == shape ? "a shape handle" : "a shape nested in a handle";
        // Absent means refuse, at every level, for a cell this arena made: a
        // witness-less inner shape under a valid outer one, or a handle copied
        // without the rank, says nothing about which cell its number named
        // when it was made (W2). A base cell is fresh without one.
        switch (arena.freshness(level, witness)) {
        case zigzag::ArenaManifold::Freshness::Fresh:
          return false;
        case zigzag::ArenaManifold::Freshness::Unrecorded:
          reason = shapeWitnessMissingReason(level == shape);
          return true;
        case zigzag::ArenaManifold::Freshness::NoCell:
        case zigzag::ArenaManifold::Freshness::NotANumber:
          reason = "a shape handle's epoch witness is not a number: it was not "
                   "made in this session";
          return true;
        case zigzag::ArenaManifold::Freshness::Released:
          reason = what + " was released and its number reused: it no longer "
                          "names the cell it was made with";
          return true;
        }
        return false;
      },
      maxDepth, true);
  if (const auto refused = walkRefusal(ended, maxDepth)) reason = refused;
  return reason;
}

} // namespace zigzag::vortex
