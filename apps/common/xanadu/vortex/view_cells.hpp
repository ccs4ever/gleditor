/**
 * @file view_cells.hpp
 * @brief A view of a cell is data: a cell over it and over a shape.
 *
 * A view H is a cell of its own whose text is a copy of the value the cell had
 * when H was made, and which names, by two references, that cell (on
 * d.vortex.view) and the shape it is seen through (on d.vortex.of). The shape
 * is an ordinary shape value (shape_cells.hpp), so any language can write one
 * and any language can step through the view: what a step reaches is decided by
 * the shape's rules, read as the run goes (shape_frames.hpp). Nothing is ever
 * written on the cell or on the shape from a view, so stepping a stored view
 * writes no older cell and a released program takes only what it made.
 *
 * H has one field on d.grab, a reference to itself, as a shape has, so every
 * language holds it and passes it on as the whole value it is.
 *
 * The dimension numbers are fixed once per core; see ViewDimensions.
 */
#ifndef COMMON_XANADU_VORTEX_VIEW_CELLS_HPP
#define COMMON_XANADU_VORTEX_VIEW_CELLS_HPP

#include <array>
#include <expected>
#include <optional>
#include <span>
#include <string>
#include <string_view>

#include "common/xanadu/vortex/vortex_core.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"

namespace zigzag::vortex {

/// The two references of a view. The first is its marker: a cell with a link
/// there is a view and one with none is a plain cell, which is what lets a step
/// tell the two apart with one read.
inline constexpr std::string_view viewMarkerDimension = "d.vortex.view";
/// Named in a core by the first view made there (ShapeFrames), so a core
/// without it holds no view and a step in it needs no such read.
inline constexpr std::string_view viewOfDimension = "d.vortex.of";
/// A shape handle carries one link on this dimension to a box cell of its own,
/// so a handle is told from a plain cell by the cell itself, wherever it came
/// from (the table that records the shape is the compiler's and the session's).
inline constexpr std::string_view shapeMarkerDimension = "d.vortex.shape";
inline constexpr std::string_view viewRuleDimension    = "d.vortex.rule";
inline constexpr std::string_view viewKindDimension    = "d.vortex.kind";
inline constexpr std::string_view viewToDimension      = "d.vortex.to";
inline constexpr std::string_view viewNegDimension     = "d.vortex.neg";
inline constexpr std::string_view viewBidirDimension   = "d.vortex.bidir";
inline constexpr std::string_view viewDirDimension     = "d.vortex.dir";
/// The witness rank of a handle: the release epoch its source was minted in,
/// then the one its shape was. A number held as an Int64 names the same cell
/// only while the cell's epoch is the one recorded beside it.
inline constexpr std::string_view viewEpochDimension = "d.vortex.epoch";
/// A shape rule's or path step's dimension edge: owner -> one reference cell
/// naming the dimension cell the owner's text names. A reference cell and not a
/// link to the dimension itself, because a link evicts: a cell has one
/// neighbour a side, so the second of many rules over one dimension would
/// steal it from the first. Readers follow it instead of finding the dimension
/// by its text, which walks the whole d.dims rank.
inline constexpr std::string_view dimensionEdgeDimension = "d.vortex.dim";

/// The kinds of the two rules only a view reads, as the text a rule's kind cell
/// holds. The others are a shape's (shape_cells.hpp).
inline constexpr std::string_view viewKindPivot    = "pivot";
inline constexpr std::string_view viewKindComputed = "computed";

/// Stands in for a rule's dimension name when it names none (a wildcard):
/// DimByName refuses an empty name, so the rule cell's text is never empty.
inline constexpr std::string_view viewNoDimensionName = "*";

struct ViewDimensions {
  zigzag::DimRef marker{};
  zigzag::DimRef of{};
  zigzag::DimRef epoch{};
};

/// The view dimensions when the core already names them all, minting nothing:
/// absent means no view was ever made in it, so no step there can meet one.
[[nodiscard]] std::optional<ViewDimensions>
findViewDimensions(const zigzag::vortex::VortexCore &core);

/// Names every view dimension, minting those not yet there.
ViewDimensions ensureViewDimensions(zigzag::vortex::VortexCore &core);

/// The two cells a handle names, read from its two reference cells (the boxes
/// on d.vortex.view and d.vortex.of): no number is parsed, and a box that names
/// no cell is no handle.
struct ViewEnds {
  zigzag::CellRef source{};
  zigzag::CellRef shape{};
};

/// What @p cell names when it is a handle whose boxes name cells the arena
/// holds; nullopt for a plain cell and for a marker without its boxes.
[[nodiscard]] std::optional<ViewEnds>
viewEndsOf(const zigzag::ArenaManifold &arena, const ViewDimensions &dims,
           zigzag::CellRef cell);

/// Whether every cell @p ends names is still the cell @p handle's witness was
/// taken for, by the arena's one rule (ArenaManifold::freshness). For a holder
/// that has to decide before it moves cells; the graph asks the same rule with
/// FreshnessOfCell.
[[nodiscard]] bool viewHandleIsFresh(const zigzag::ArenaManifold &arena,
                                     const ViewDimensions &dims,
                                     zigzag::CellRef handle,
                                     const ViewEnds &ends);

/// The cell @p cell shows: for a view, the one under every view of it, as far
/// as each still names the cell it was made over; else @p cell.
[[nodiscard]] zigzag::CellRef viewedCell(const VortexCore &core,
                                         zigzag::CellRef cell);

/// Records, on each handle of @p cells that has none, the epochs of the cells
/// its boxes name. The graph writes a handle's witness itself when it wraps one
/// (EpochOfCell of the source and of the shape, on cells linked from the new
/// handle only); this is for a handle C++ makes, a copy that outlives a run.
void recordViewWitnesses(zigzag::ArenaManifold &arena,
                         const ViewDimensions &dims,
                         std::span<const zigzag::CellRef> cells);

/// Records the witness of each handle of @p cells afresh, replacing the one it
/// has. For handles a program's release re-minted: the copy's view may be a new
/// cell, born in a later epoch than the one the graph recorded. Only for cells
/// this run made; refreshing a handle the session already held would hide
/// exactly what its witness is there to show.
void refreshViewWitnesses(zigzag::ArenaManifold &arena,
                          const ViewDimensions &dims,
                          std::span<const zigzag::CellRef> cells);

/// Why a handle with no usable witness is refused, by the graph's resolution of
/// a handle.
[[nodiscard]] std::string viewWitnessMissingReason();

/// What a handle refuses with when the cell its @p what box ("source" or
/// "shape") names is now a cell of a later release epoch than the one recorded
/// beside it: the number was released and reused. The graph's resolution of a
/// handle refuses with it.
[[nodiscard]] std::string viewNumberReusedReason(std::string_view what);

/// True when @p cell carries a link on a dimension named like the marker.
/// Looked up by the name on the cell's own links, not through a core's
/// dimension directory, so a handle made through another core over the same
/// arena is still recognised as a handle.
[[nodiscard]] bool carriesViewMarker(const zigzag::ArenaManifold &arena,
                                     zigzag::CellRef cell);

/// True when @p cell carries the shape marker, by the dimension's name, so it
/// holds for a handle minted by another compile, session or engine.
bool carriesShapeMarker(const zigzag::ArenaManifold &arena,
                        zigzag::CellRef cell);

/// True when @p cell carries the marker, but not on @p marker: a
/// handle another core made. Its rules and boxes sit on dimensions this core
/// has no number for, so it cannot be stepped here.
[[nodiscard]] bool
carriesForeignViewMarker(const zigzag::ArenaManifold &arena,
                         std::optional<zigzag::DimRef> marker,
                         zigzag::CellRef cell);

/// Writes @p owner's dimension edge: a fresh reference cell naming @p
/// dimension.
void writeDimensionEdge(zigzag::ArenaManifold &arena, zigzag::DimRef edge,
                        zigzag::CellRef owner, zigzag::DimRef dimension);

/// The dimension cell @p owner's edge names, or why it cannot be trusted: no
/// edge (a shape or path made before the edge existed, or by hand), a box that
/// is not a reference, a reference that names no cell, or a cell whose text is
/// not the owner's. @p what names the owner in the message ("a shape rule", "a
/// path step"). Never searches by text: a missing edge is a refusal, not a
/// slower read.
[[nodiscard]] std::expected<zigzag::DimRef, std::string>
readDimensionEdge(const zigzag::ArenaManifold &arena, zigzag::DimRef edge,
                  zigzag::CellRef owner, std::string_view what);

} // namespace zigzag::vortex

#endif // COMMON_XANADU_VORTEX_VIEW_CELLS_HPP
