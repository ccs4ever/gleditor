/**
 * @file shape_cells.hpp
 * @brief A shape value is data: cells and dimensions, as a dynamic view is.
 *
 * A shape handle H is told by the d.vortex.shape edge to itself, and has one
 * field on d.grab, a reference to itself, so that every language takes it for
 * the whole value it is (markHandleWhole). It heads its rules in source order
 * on d.vortex.rule, the rank a view's rules are on (view_cells.hpp). A rule
 * cell's text is the dimension it names and its kind, negation, direction and
 * bidirectionality are cells of their own on d.vortex.kind, d.vortex.neg,
 * d.vortex.dir and d.vortex.bidir. What a rule may carry beyond that is exactly
 * one of:
 *
 *  - nothing: a presence-only rule;
 *  - one scalar on d.vortex.target: the value its expression had when the shape
 *    was made, a fresh copy captured by value;
 *  - a d.vortex.void edge to the rule itself: the expression yielded no value,
 *    so nothing matches it;
 *  - one d.vortex.nested edge, for a nested shape target. It reaches either a
 *    shape cell the rule owns (a literal nest, copied by value), or an Int64
 *    box naming a held shape handle by number (a composed nest: the target was
 *    a variable holding that handle). The box is the d.vortex.dim pattern: a
 *    cell has one neighbour a side, so a link straight to the handle would take
 *    it from every other rule that shares it. Every reader follows the box and
 *    checks the handle's own witness, so what a composed nest matches is what
 *    copying its rules would have matched, at seven cells a level instead of a
 *    copy of everything beneath it;
 *  - a d.vortex.late edge to the rule itself: the shape was made where its
 *    consumers re-evaluate the target (a loop body, a function body), so no
 *    value was captured and the cells hold none. The consumer in the same
 *    query reads the expression where it is consumed; a reader with only the
 *    cells must refuse the rule by name rather than treat it as presence-only;
 *  - one d.vortex.via edge to a path cell (path_cells.hpp): the target is the
 *    one cell that rootless path reaches from the candidate. The path is shared
 *    by reference, never copied, and read by ShapeHolds under its own epoch
 *    witness; a path with a free variable is a closure and is refused at mint;
 *
 * Every dimension, nested or not, rule (kind dim or nested) also carries one
 * d.vortex.dim edge to a box naming its dimension cell (view_cells.hpp),
 * written when the shape is made, so a reader follows one link and never
 * searches for the dimension by the rule's text. A rule without one is refused
 * by name.
 *
 * What a rule carries beyond that is exactly one of the above, or:
 *
 *  - a d.vortex.to cell holding a `$name` that was not bound where the shape
 *    was made, which is a binder and not a read.
 *
 * Two kinds of rule say how a view of a cell is stepped through
 * (view_cells.hpp) and are read by nothing that tests or copies a cell:
 *
 *  - a pivot, whose d.vortex.to cell holds the name of the dimension a step
 *    goes along instead, with a d.vortex.dim edge of its own to it;
 *  - a computed rule, which carries one d.vortex.fn edge to a reference to the
 *    function that answers it, or, where its answer is the same for every cell,
 *    that value on d.vortex.target.
 *
 * Nothing says whether a target is a test value or an assignment value: the
 * literal is the same in both uses and the consumer chooses the reading. A
 * handle and each nested shape cell carry the release epoch they were minted
 * in on d.vortex.epoch, so a number reused by a later cell is told from the
 * cell the shape was made as.
 */
#ifndef COMMON_XANADU_VORTEX_SHAPE_CELLS_HPP
#define COMMON_XANADU_VORTEX_SHAPE_CELLS_HPP

#include <expected>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "common/xanadu/vortex/shape_limits.hpp"
#include "common/xanadu/vortex/view_cells.hpp"

namespace zigzag::vortex {

inline constexpr std::string_view shapeTargetDimension = "d.vortex.target";
inline constexpr std::string_view shapeVoidDimension   = "d.vortex.void";
inline constexpr std::string_view shapeNestedDimension = "d.vortex.nested";
inline constexpr std::string_view shapeLateDimension   = "d.vortex.late";
/// A rule's path target: rule -> the path cell it shares (path_cells.hpp).
inline constexpr std::string_view shapeViaDimension = "d.vortex.via";
/// A computed rule's function: rule -> one reference to the function, a
/// closure any language made, which is given a cell and answers its value.
inline constexpr std::string_view shapeFunctionDimension = "d.vortex.fn";

/// A shape rule's kind, in the text of its kind cell. The two kinds only a
/// view reads (viewKindPivot, viewKindComputed) are in view_cells.hpp.
inline constexpr std::string_view shapeKindDim      = "dim";
inline constexpr std::string_view shapeKindWildcard = "wildcard";
inline constexpr std::string_view shapeKindNested   = "nested";
/// A dimension rule that links only where the subject has no edge on its signed
/// dimension (`+d.x ?: v`). A kind of its own, not a marker on a "dim" rule, so
/// a reader that has not learned it refuses by name and never reads it as a
/// set and writes.
inline constexpr std::string_view shapeKindDefault = "default";

struct ShapeDimensions {
  zigzag::DimRef marker{};
  zigzag::DimRef rule{};
  zigzag::DimRef kind{};
  zigzag::DimRef to{};
  zigzag::DimRef neg{};
  zigzag::DimRef bidir{};
  zigzag::DimRef dir{};
  zigzag::DimRef target{};
  zigzag::DimRef voided{};
  zigzag::DimRef nested{};
  zigzag::DimRef late{};
  zigzag::DimRef via{};
  zigzag::DimRef fn{};
  zigzag::DimRef dim{};
  zigzag::DimRef epoch{};
};

/// The shape dimensions when the core names them all, minting nothing.
[[nodiscard]] std::optional<ShapeDimensions>
findShapeDimensions(const zigzag::vortex::VortexCore &core);

/// Names every shape dimension, minting those not yet there.
ShapeDimensions ensureShapeDimensions(zigzag::vortex::VortexCore &core);

/// What a rule's d.vortex.nested edge reaches.
struct NestedShape {
  /// The shape cell: the rule's own copy, or the handle a box names.
  zigzag::CellRef shape{};
  /// The reference cell, when the nest is a shared handle and not a copy.
  std::optional<zigzag::CellRef> box;
};

/// The nested shape of @p rule, or nothing when it has none. What a reference
/// names is not checked here: it may name a cell since released, and a reader
/// refuses that by name.
[[nodiscard]] std::optional<NestedShape>
nestedShapeOf(const zigzag::ArenaManifold &arena, const ShapeDimensions &dims,
              zigzag::CellRef rule);

/// Makes @p rule's nested edge a fresh reference cell naming the held handle
/// @p handle.
void linkSharedShape(zigzag::ArenaManifold &arena, const ShapeDimensions &dims,
                     zigzag::CellRef rule, zigzag::CellRef handle);

/// The reference cells by which @p shape and the shapes it owns share another
/// handle (not those that handle shares in turn): whether any exists is what
/// tells a compiler the static table cannot expand the shape. A nest deeper
/// than @p maxDepth answers the refusal instead.
[[nodiscard]] std::expected<std::vector<zigzag::CellRef>, std::string>
sharedShapeBoxes(const zigzag::ArenaManifold &arena,
                 const ShapeDimensions &dims, zigzag::CellRef shape,
                 std::size_t maxDepth = defaultShapeMaxDepth);

/// Gives the shape or path @p handle a field, as a term and a function have:
/// a reference to itself. A language that holds a value as the content of a
/// cell holds whatever has a field as a reference to it, so a handle crosses to
/// and through every one as the cell it is, and is equal to no other.
void markHandleWhole(zigzag::vortex::VortexCore &core, zigzag::CellRef handle);

/// Records, on @p shape, the release epoch it was minted in.
void recordShapeWitness(zigzag::ArenaManifold &arena,
                        const ShapeDimensions &dims, zigzag::CellRef shape);

/// Records the witness of each shape of @p handles, and of every shape it owns,
/// afresh; a shared handle keeps its own, as it is not a cell this run made.
/// For handles a program's release re-minted: the copies were born in a later
/// epoch than the one the compiler recorded. Only for cells this run made, as
/// refreshViewWitnesses is. A nest deeper than @p maxDepth is refused by name
/// (the reason is returned), as the compiler refuses to write one.
[[nodiscard]] std::optional<std::string>
refreshShapeWitnesses(zigzag::ArenaManifold &arena, const ShapeDimensions &dims,
                      std::span<const zigzag::CellRef> handles,
                      std::size_t maxDepth = defaultShapeMaxDepth);

/// Why @p shape, or a shape nested under it, can no longer be trusted: its
/// witness is not a number, or names an epoch other than the one the cell is
/// in now (the number was released and reused), or it nests deeper than
/// @p maxDepth, which only cells written by hand can. A shape with no witness
/// at all is refused too, at every level (card W2): absent is not "unchecked".
[[nodiscard]] std::string shapeWitnessMissingReason(bool outermost);

[[nodiscard]] std::optional<std::string>
staleShapeReason(const zigzag::ArenaManifold &arena,
                 const ShapeDimensions &dims, zigzag::CellRef shape,
                 std::size_t maxDepth = defaultShapeMaxDepth);

/// True when @p shape, or a shape nested under it, has a rule marked
/// d.vortex.late: made where its consumers re-evaluate the target, so the cells
/// alone do not say what it matches. A nest deeper than @p maxDepth answers
/// the refusal instead.
[[nodiscard]] std::expected<bool, std::string>
hasLateRule(const zigzag::ArenaManifold &arena, const ShapeDimensions &dims,
            zigzag::CellRef shape, std::size_t maxDepth = defaultShapeMaxDepth);

/// The path cells the rules of @p shape, and of every shape nested under it,
/// take as their targets (d.vortex.via), in walk order. A shape with any is
/// tested by ShapeHolds, which walks each path from the candidate; the static
/// lowerings read the compile-time table, which holds a path only as a
/// variable's name. A nest deeper than @p maxDepth answers the refusal instead.
[[nodiscard]] std::expected<std::vector<zigzag::CellRef>, std::string>
viaTargets(const zigzag::ArenaManifold &arena, const ShapeDimensions &dims,
           zigzag::CellRef shape, std::size_t maxDepth = defaultShapeMaxDepth);

} // namespace zigzag::vortex

#endif // COMMON_XANADU_VORTEX_SHAPE_CELLS_HPP
