#include "common/xanadu/vortex/view_cells.hpp"

#include <algorithm>
#include <format>
#include <limits>
#include <stdexcept>

namespace zigzag::vortex {
using zigzag::CellRef;
using zigzag::DimVector;

std::optional<ViewDimensions>
findViewDimensions(const zigzag::vortex::VortexCore &core) {
  ViewDimensions dims;
  const std::array<std::pair<zigzag::DimRef *, std::string_view>, 10> names{{
      {&dims.marker, viewMarkerDimension},
      {&dims.of, viewOfDimension},
      {&dims.rule, viewRuleDimension},
      {&dims.kind, viewKindDimension},
      {&dims.to, viewToDimension},
      {&dims.neg, viewNegDimension},
      {&dims.bidir, viewBidirDimension},
      {&dims.dir, viewDirDimension},
      {&dims.base, viewBaseDimension},
      {&dims.epoch, viewEpochDimension},
  }};
  for (const auto &[slot, name] : names) {
    const auto found = core.findDimension(name);
    if (!found) return std::nullopt;
    *slot = *found;
  }
  return dims;
}

ViewDimensions ensureViewDimensions(zigzag::vortex::VortexCore &core) {
  return ViewDimensions{
      .marker = core.findOrMintDimension(viewMarkerDimension),
      .of     = core.findOrMintDimension(viewOfDimension),
      .rule   = core.findOrMintDimension(viewRuleDimension),
      .kind   = core.findOrMintDimension(viewKindDimension),
      .to     = core.findOrMintDimension(viewToDimension),
      .neg    = core.findOrMintDimension(viewNegDimension),
      .bidir  = core.findOrMintDimension(viewBidirDimension),
      .dir    = core.findOrMintDimension(viewDirDimension),
      .base   = core.findOrMintDimension(viewBaseDimension),
      .epoch  = core.findOrMintDimension(viewEpochDimension),
  };
}

bool carriesViewMarker(const zigzag::ArenaManifold &arena, const CellRef cell) {
  if (!arena.contains(cell)) return false;
  return std::ranges::any_of(
      arena.dimensionsOf(cell), [&](const zigzag::DimLink &link) {
        return (link.pos != zigzag::noCell || link.neg != zigzag::noCell) &&
               arena.textOf(link.dim) == viewMarkerDimension;
      });
}

bool carriesShapeMarker(const zigzag::ArenaManifold &arena,
                        const CellRef cell) {
  if (!arena.contains(cell)) return false;
  return std::ranges::any_of(
      arena.dimensionsOf(cell), [&](const zigzag::DimLink &link) {
        return (link.pos != zigzag::noCell || link.neg != zigzag::noCell) &&
               arena.textOf(link.dim) == shapeMarkerDimension;
      });
}

bool carriesForeignViewMarker(const zigzag::ArenaManifold &arena,
                              const std::optional<ViewDimensions> &dims,
                              const CellRef cell) {
  if (!carriesViewMarker(arena, cell)) return false;
  return !dims || !arena.linked(cell, dims->marker, DimVector::POS);
}

std::optional<ViewEnds> viewEndsOf(const zigzag::ArenaManifold &arena,
                                   const ViewDimensions &dims,
                                   const CellRef cell) {
  if (!arena.contains(cell)) return std::nullopt;
  const auto sourceBox = arena.linked(cell, dims.marker, DimVector::POS);
  const auto viewBox   = arena.linked(cell, dims.of, DimVector::POS);
  if (!sourceBox || !viewBox) return std::nullopt;
  const auto source = arena.handleTarget(*sourceBox);
  const auto view   = arena.handleTarget(*viewBox);
  if (!source || !view || !arena.contains(*source) || !arena.contains(*view))
    return std::nullopt;
  return ViewEnds{.source = *source, .view = *view};
}

} // namespace zigzag::vortex

namespace zigzag::vortex {

void recordViewWitnesses(zigzag::ArenaManifold &arena,
                         const ViewDimensions &dims,
                         const std::span<const CellRef> cells) {
  for (const CellRef cell : cells) {
    if (!arena.contains(cell)) continue;
    if (arena.linked(cell, dims.epoch, DimVector::POS)) continue;
    const auto ends = viewEndsOf(arena, dims, cell);
    if (!ends) continue;
    CellRef previous = cell;
    for (const CellRef named : {ends->source, ends->view}) {
      const auto witness = arena.mintWitness(named);
      if (!witness) break;
      zigzag::expectWritten(arena.link(previous, dims.epoch, false, *witness));
      previous = *witness;
    }
  }
}

void refreshViewWitnesses(zigzag::ArenaManifold &arena,
                          const ViewDimensions &dims,
                          const std::span<const CellRef> cells) {
  for (const CellRef cell : cells) {
    const auto ends = viewEndsOf(arena, dims, cell);
    if (!ends) continue;
    const auto first = arena.linked(cell, dims.epoch, DimVector::POS);
    const auto second =
        first ? arena.linked(*first, dims.epoch, DimVector::POS) : std::nullopt;
    if (!first || !second) continue;
    for (const auto &[witness, named] :
         {std::pair{*first, ends->source}, std::pair{*second, ends->view}}) {
      arena.refreshWitness(witness, named);
    }
  }
}

bool viewHandleIsFresh(const zigzag::ArenaManifold &arena,
                       const ViewDimensions &dims, const CellRef handle,
                       const ViewEnds &ends) {
  const auto first = arena.linked(handle, dims.epoch, DimVector::POS);
  const auto second =
      first ? arena.linked(*first, dims.epoch, DimVector::POS) : std::nullopt;
  using Freshness = zigzag::ArenaManifold::Freshness;
  return arena.freshness(ends.source, first) == Freshness::Fresh &&
         arena.freshness(ends.view, second) == Freshness::Fresh;
}

std::string viewWitnessMissingReason() {
  return "a dynamic view handle has no valid epoch witness: it was not "
         "made in this session, so whether its source and view "
         "numbers still name their cells cannot be told";
}

std::string viewNumberReusedReason(const std::string_view what) {
  return "a dynamic view handle's " + std::string{what} +
         " cell was released and its number reused: the handle no longer "
         "names the cell it was made with";
}

void writeDimensionEdge(zigzag::ArenaManifold &arena, const zigzag::DimRef edge,
                        const CellRef owner, const zigzag::DimRef dimension) {
  // A reference cell and not a link to the dimension, which would evict: a
  // cell has one neighbour a side, so the second of many rules over one
  // dimension would steal it from the first.
  const auto box = arena.makeReference(dimension);
  if (!box)
    throw std::logic_error(
        "a dimension edge was written for a dimension that is no cell");
  zigzag::expectWritten(arena.link(owner, edge, false, *box));
}

std::expected<zigzag::DimRef, std::string>
readDimensionEdge(const zigzag::ArenaManifold &arena, const zigzag::DimRef edge,
                  const CellRef owner, const std::string_view what) {
  const auto damaged = [&](const std::string_view why) {
    return std::unexpected{std::format(
        "{} is damaged: {} (cell {}); it has no usable dimension edge "
        "(d.vortex.dim) and is never read by searching for its dimension by "
        "text",
        what, why, owner)};
  };
  const auto box = arena.linked(owner, edge, DimVector::POS);
  if (!box) return damaged("it has no d.vortex.dim edge");
  const auto dimension = arena.handleTarget(*box);
  if (!dimension) return damaged("its d.vortex.dim edge is not a reference");
  if (!arena.contains(*dimension))
    return damaged("its d.vortex.dim edge names no cell");
  if (arena.textOf(*dimension) != arena.textOf(owner))
    return damaged("its d.vortex.dim edge names a cell of another name");
  return *dimension;
}

} // namespace zigzag::vortex
