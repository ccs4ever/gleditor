/**
 * @file lower_enclose.cpp
 * @brief Card V10: enclose and disclose.
 *
 * Enclose (⊂) boxes a view into a fresh cell whose content is linked along
 * d.enclosure (+1), marking it statically as enclosed. Disclose (⊃) unboxes
 * an enclosed cell by reading back the link along d.enclosure, or returns
 * a non-enclosed operand as is.
 */
#include <array>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string_view>

#include "common/xanadu/vpl/execution.hpp"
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

constexpr std::string_view kEncloseDimension =
    "VPL enclose of a dimension value is unsupported by the VM";
constexpr std::string_view kEncloseBounded =
    "VPL enclose of a bounded view (a take or a negative drop) is unsupported "
    "by the VM: the box would lose the bound";
constexpr std::string_view kEncloseNested =
    "VPL nested enclose is unsupported by the VM: the box records one level "
    "of enclosure, so enclosing an enclosed value would lose the depth";
constexpr std::string_view kDiscloseDimension =
    "VPL disclose of a dimension value is unsupported by the VM";

std::int64_t asValue(DimVector direction) {
  return static_cast<std::int64_t>(zigzag::toSign(direction));
}

} // namespace

Maybe lowerEncloseMonadic(LowerContext &ctx, const MonadicExpr &expr) {
  if (!expr.right()) {
    throw std::invalid_argument("VPL enclose requires an operand");
  }
  const auto rCell = ctx.compileNode(*expr.right());
  if (!rCell) {
    throw std::invalid_argument("VPL enclose operand has no VM result");
  }
  if (ctx.dimensionValuesOf(*rCell) != nullptr) {
    refuse(kEncloseDimension);
  }

  // The box holds the rank's origin only, so a far-end bound would be lost
  // and the enclosed value would be the whole rank.
  if (ctx.isBounded(*rCell)) refuse(kEncloseBounded);

  // Enclosure is a static flag, not a depth: a second box would read back as
  // a raw cell reference rather than as the first box.
  if (ctx.isEnclosed(*rCell)) refuse(kEncloseNested);

  const auto dimEnclosure =
      ctx.core().findOrMintDimension(enclosureDimensionName);
  const auto box = ctx.core().arena().makeCell();

  // An empty row has no cell to link to, and its box holds nothing. The code
  // may run again on the same box, so what it held goes first.
  const auto empty = ctx.emitOp(OpcodeKind::Break, "#ENCLOSE_EMPTY");
  ctx.emitInput(empty, box);
  ctx.emitInput(empty, dimEnclosure);
  ctx.emitInputConstant(empty, asValue(DimVector::POS));
  const auto done = emit::mintLabel(ctx, "#ENCLOSE_DONE");
  emit::branchIfFalse(ctx, emit::namesCell(ctx, *rCell), done,
                      "#ENCLOSE_IF_ANY");
  const auto linkOp = ctx.emitOp(OpcodeKind::Link, "#ENCLOSE_LINK");
  ctx.emitInput(linkOp, box);
  ctx.emitInput(linkOp, dimEnclosure);
  ctx.emitInputConstant(linkOp, asValue(DimVector::POS));
  ctx.emitInput(linkOp, *rCell);
  emit::placeLabel(ctx, done);

  if (const auto *axes = ctx.axesOf(*rCell)) {
    ctx.rankAxes()[box] = *axes;
  }
  // The box links to the operand's origin, so the direction the operand reads
  // in must travel with it or a reversed operand would come back forward.
  if (const auto *reversed = ctx.reversedOf(*rCell)) {
    ctx.rankReversed()[box] = *reversed;
  }
  ctx.markEnclosed(box);
  emit::mergeRankInputDependencies(ctx, box, std::array{*rCell});
  return box;
}

Maybe lowerDiscloseMonadic(LowerContext &ctx, const MonadicExpr &expr) {
  if (!expr.right()) {
    throw std::invalid_argument("VPL disclose requires an operand");
  }
  const auto rCell = ctx.compileNode(*expr.right());
  if (!rCell) {
    throw std::invalid_argument("VPL disclose operand has no VM result");
  }
  if (ctx.dimensionValuesOf(*rCell) != nullptr) {
    refuse(kDiscloseDimension);
  }

  if (!ctx.isEnclosed(*rCell)) {
    return *rCell;
  }

  const auto dimEnclosure =
      ctx.core().findOrMintDimension(enclosureDimensionName);
  const auto readOp = ctx.emitOp(OpcodeKind::Link, "#DISCLOSE_READ");
  ctx.emitInput(readOp, *rCell);
  ctx.emitInput(readOp, dimEnclosure);
  ctx.emitInputConstant(readOp, asValue(DimVector::POS));
  const auto innerCell = ctx.core().arena().makeCell();
  ctx.emitOutput(readOp, innerCell);

  if (const auto *axes = ctx.axesOf(*rCell)) {
    ctx.rankAxes()[innerCell] = *axes;
  }
  if (const auto *reversed = ctx.reversedOf(*rCell)) {
    ctx.rankReversed()[innerCell] = *reversed;
  }
  emit::mergeRankInputDependencies(ctx, innerCell, std::array{*rCell});
  return innerCell;
}

} // namespace xanadu::vpl::lower
