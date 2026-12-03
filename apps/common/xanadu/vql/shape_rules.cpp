#include "common/xanadu/vql/shape_rules.hpp"

#include <format>

namespace xanadu::vql {
using zigzag::CellRef;
using zigzag::DimRef;
using zigzag::DimVector;

std::expected<ShapeRuleCell, std::string>
readShapeRule(const zigzag::ArenaManifold &arena, const ShapeDimensions &dims,
              const CellRef cell, const std::string_view consumer) {
  const auto damaged = [&](const std::string_view what) {
    return std::unexpected{std::format(
        "VQL a shape rule is damaged: {} (rule cell {})", what, cell)};
  };
  ShapeRuleCell rule{.cell = cell};
  const auto kindCell = arena.linked(cell, dims.kind, DimVector::POS);
  if (!kindCell) return damaged("it has no kind");
  rule.kind      = arena.textOf(*kindCell);
  rule.dimension = arena.textOf(cell);
  if (rule.kind == viewKindPivot || rule.kind == viewKindComputed)
    return std::unexpected{std::format(
        "VQL a shape with a {} rule cannot be {}: the rule is read where the "
        "shape is used, as compiled shape predicates do not support pivot or "
        "virtual rules",
        rule.kind, consumer)};
  if (rule.kind != shapeKindDim && rule.kind != shapeKindWildcard &&
      rule.kind != shapeKindNested)
    return damaged("it has an unknown kind");
  if (arena.linked(cell, dims.late, DimVector::POS) == cell)
    return std::unexpected{std::format(
        "VQL shape rule '{}' was made where its target is read at each use "
        "(d.vql.late): the cells hold no value for it, so a reader with only "
        "the cells refuses it",
        rule.dimension)};
  const auto flag = [&](const DimRef dimension) {
    return arena.linked(cell, dimension, DimVector::POS)
        .and_then([&](const CellRef value) { return arena.asBool(value); });
  };
  const auto negated       = flag(dims.neg);
  const auto bidirectional = flag(dims.bidir);
  const auto sign =
      arena.linked(cell, dims.dir, DimVector::POS)
          .and_then([&](const CellRef value) { return arena.asInt64(value); });
  if (!negated || !bidirectional || !sign || (*sign != 1 && *sign != -1))
    return damaged("negation, direction or bidirectionality is missing");
  rule.negated       = *negated;
  rule.bidirectional = *bidirectional;
  rule.direction     = zigzag::fromSign(*sign);
  if (rule.kind != shapeKindWildcard) {
    // One link and one text compare, not a search of every dimension. A rule
    // without the edge is a malformed or older shape and is refused, as a
    // shape without a witness is (W2).
    const auto found = readDimensionEdge(
        arena, dims.dim, cell, "a shape rule '" + rule.dimension + "'");
    if (!found) return std::unexpected{found.error()};
    rule.dimensionCell = *found;
  }
  return rule;
}

ShapeMaskFold foldShapeMask(const std::span<const ShapeRuleCell> rules) {
  ShapeMaskFold fold;
  fold.exact = rules.empty();
  for (const ShapeRuleCell &rule : rules) {
    if (rule.kind == shapeKindWildcard) {
      fold.includeEverything = !rule.negated;
      fold.exact             = rule.negated;
      fold.masks.clear();
      continue;
    }
    auto &mask = fold.masks[*rule.dimensionCell];
    if (rule.negated)
      mask = {false, false};
    else if (rule.bidirectional)
      mask = {true, true};
    else
      mask[rule.direction == DimVector::POS ? ShapeMaskFold::positive
                                            : ShapeMaskFold::negative] = true;
  }
  return fold;
}

std::vector<ShapeMaskRule> ShapeMaskFold::pairs(const bool defaultKeep) const {
  std::vector<ShapeMaskRule> result;
  result.reserve(masks.size());
  for (const auto &[dimension, sides] : masks)
    result.push_back(
        {dimension, static_cast<std::uint8_t>(
                        (sides[positive].value_or(defaultKeep) ? 1 : 0) |
                        (sides[negative].value_or(defaultKeep) ? 2 : 0))});
  return result;
}

} // namespace xanadu::vql
