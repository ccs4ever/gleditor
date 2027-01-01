/**
 * @file lower_outer_reshape.cpp
 * @brief Card V9: outer product and reshape.
 *
 * Outer product (∘.f or o.f) weaves a 2-valence grid between two valence-1
 * ranks or scalars on two dimensions (d.1 for rows, d.2 for columns).
 * The primary axis connects row heads; within each row, cells are linked
 * along the secondary axis.
 *
 * Reshape by shape vector remains an explicit refusal until implemented.
 */
#include <array>
#include <cstdint>
#include <optional>
#include <string_view>

#include "common/xanadu/vpl/graph_emit.hpp"
#include "common/xanadu/vpl/lower_decls.hpp"
#include "common/xanadu/vpl/lower_support.hpp"

namespace xanadu::vpl::lower {
namespace {

using zigzag::CellRef;
using zigzag::DimRef;
using zigzag::DimVector;
using zigzag::DirectedDim;
using zigzag::vortex::OpcodeKind;

constexpr std::string_view kValence =
    "VPL outer product on a rank with more than one axis is unsupported by the "
    "VM";
constexpr std::string_view kEnclosed =
    "VPL outer product on an enclosed value is unsupported by the VM";
constexpr std::string_view kDimension =
    "VPL outer product on a dimension value is unsupported by the VM";
constexpr std::string_view kVerbUnsupported =
    "VPL outer product requires a supported scalar dyadic verb";
constexpr std::string_view kEmptyOperand =
    "VPL outer product with an empty operand is unsupported by the VM: the "
    "empty matrix would lose the extent of its other axis";
constexpr std::string_view kVerbNamed = "VPL outer product of ";
constexpr std::string_view kMonadicUnsupported =
    "VPL outer product is dyadic only: it requires left and right operands";
constexpr std::string_view kReshapeUnsupported =
    "VPL dyadic reshape is unsupported by the VM";

struct Side {
  CellRef origin;
  DirectedDim axis;
  bool reversed;
};

void refuseOperandKind(LowerContext &ctx, CellRef cell) {
  if (ctx.dimensionValuesOf(cell) != nullptr) refuse(kDimension);
  if (ctx.isEnclosed(cell)) refuse(kEnclosed);
}

Side sideOf(LowerContext &ctx, CellRef cell) {
  refuseOperandKind(ctx, cell);
  const auto *axes = ctx.axesOf(cell);
  if (axes && !axes->empty()) {
    if (axes->size() > 1) refuse(kValence);
    return Side{cell, axes->front(), ctx.isReversed(cell, 0)};
  }
  const auto dim = ctx.core().dims().step;
  return Side{cell, DirectedDim{dim, DimVector::POS}, false};
}

/// An empty operand would make an empty matrix, and a view with no cells has
/// no origin to carry the extent of its other axis: `⍴` of it would answer 0 0
/// where APL answers 0 n or m 0. So it is refused when the program runs.
void assertNotEmpty(LowerContext &ctx, const Side &side) {
  const auto count = ctx.core().arena().makeCell();
  zero(ctx, count, "#OUTER_COUNT_ZERO");
  walkView(ctx, side.origin, side.axis,
           [&](CellRef) { increment(ctx, count, "#OUTER_COUNT_STEP"); });
  assertCell(
      ctx,
      emitBinaryOp(ctx, OpcodeKind::Gt, "#OUTER_NOT_EMPTY", count, kNoneYet),
      "#OUTER_NONEMPTY", kEmptyOperand);
}

} // namespace

CellRef lowerRhoDyadic(LowerContext &, const DyadicExpr &) {
  refuse(kReshapeUnsupported);
}

Maybe lowerOuterProductMonadic(LowerContext &, const MonadicExpr &,
                               const ConjunctionExpr &) {
  refuse(kMonadicUnsupported);
}

CellRef lowerOuterProductDyadic(LowerContext &ctx, const DyadicExpr &,
                                const ConjunctionExpr &conjunction,
                                CellRef lCell, CellRef rCell) {
  refuseOperandKind(ctx, lCell);
  refuseOperandKind(ctx, rCell);

  // The verb of a pair: a scalar verb, or one an import bound.
  const auto *imported =
      dynamic_cast<const IdentifierExpr *>(conjunction.left().get());
  const auto *verbExpr =
      dynamic_cast<const VerbExpr *>(conjunction.left().get());
  if (!verbExpr && !imported) refuse(kVerbUnsupported);
  const auto scalarVerb =
      verbExpr ? scalarDyadicVerb(verbExpr->verb()) : std::nullopt;
  if (verbExpr && !scalarVerb) {
    refuse(std::string(kVerbNamed) +
           std::string(tokenKindToString(verbExpr->verb())) +
           " is unsupported: it requires a supported scalar dyadic verb");
  }

  const auto lSide = sideOf(ctx, lCell);
  const auto rSide = sideOf(ctx, rCell);

  assertNotEmpty(ctx, lSide);
  assertNotEmpty(ctx, rSide);

  auto lattice = beginLattice(ctx);
  walkView(ctx, lSide.origin, lSide.axis, [&](CellRef lItem) {
    beginRow(ctx, lattice);
    walkView(ctx, rSide.origin, rSide.axis, [&](CellRef rItem) {
      mintInRow(ctx, lattice,
                imported
                    ? importedPairAnswer(ctx, imported->name(), lItem, rItem)
                    : emitScalarDyadic(ctx, verbExpr->verb(), *scalarVerb,
                                       lItem, rItem),
                imported ? zigzag::vortex::CopyOrigin::Name
                         : zigzag::vortex::CopyOrigin::Keep);
    });
    endRow(ctx, lattice);
  });

  const auto root = endLattice(ctx, lattice);
  const std::array inputs{lCell, rCell};
  emit::mergeRankInputDependencies(ctx, root, inputs);
  return root;
}

} // namespace xanadu::vpl::lower
