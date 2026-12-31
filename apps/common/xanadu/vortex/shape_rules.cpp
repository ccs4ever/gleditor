#include "common/xanadu/vortex/shape_rules.hpp"

#include <format>

#include "common/xanadu/vortex/vortex_core.hpp"
#include "common/xanadu/zigzag/cell_views.hpp"

namespace zigzag::vortex {
using zigzag::CellRef;
using zigzag::DimRef;
using zigzag::DimVector;

std::expected<ShapeRuleCell, std::string>
readShapeRule(const zigzag::ArenaManifold &arena, const ShapeDimensions &dims,
              const CellRef cell, const std::string_view consumer) {
  const auto damaged = [&](const std::string_view what) {
    return std::unexpected{
        std::format("a shape rule is damaged: {} (rule cell {})", what, cell)};
  };
  ShapeRuleCell rule{.cell = cell};
  const auto kindCell = arena.linked(cell, dims.kind, DimVector::POS);
  if (!kindCell) return damaged("it has no kind");
  rule.kind      = arena.textOf(*kindCell);
  rule.dimension = arena.textOf(cell);
  if (rule.kind == viewKindComputed) {
    // Its answer is the same for every cell where it holds a value, so it is
    // the rule with that value.
    if (!arena.linked(cell, dims.target, DimVector::POS))
      return std::unexpected{std::format(
          "a shape with a computed rule '{}' cannot be {} here: a function "
          "answers the rule for each cell. std:shape's holds and apply run it, "
          "and a view steps through it",
          rule.dimension, consumer)};
    rule.kind = shapeKindDim;
  }
  if (rule.kind == viewKindPivot)
    return std::unexpected{std::format(
        "a shape with a {} rule '{}' cannot be {}: it says how a view is "
        "stepped through, not what a cell has",
        rule.kind, rule.dimension, consumer)};
  if (rule.kind != shapeKindDim && rule.kind != shapeKindWildcard &&
      rule.kind != shapeKindNested && rule.kind != shapeKindDefault)
    return damaged("it has an unknown kind");
  if (arena.linked(cell, dims.late, DimVector::POS) == cell)
    return std::unexpected{std::format(
        "shape rule '{}' was made where its target is read at each use "
        "(d.vortex.late): the cells hold no value for it, so a reader with "
        "only "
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

ShapeRuleTarget ruleTargetOf(const zigzag::ArenaManifold &arena,
                             const ShapeDimensions &dims, const CellRef rule) {
  const auto edge = [&](const DimRef from) {
    return arena.linked(rule, from, DimVector::POS);
  };
  return {.scalar = edge(dims.target),
          .path   = edge(dims.via),
          .voided = edge(dims.voided) == rule,
          .binder = edge(dims.to).has_value(),
          .nested = nestedShapeOf(arena, dims, rule).has_value()};
}

std::expected<std::vector<ShapeRuleCell>, std::string>
readHandleRules(zigzag::vortex::VortexCore &core, const ShapeDimensions &shape,
                const PathDimensions &path, const CellRef handle,
                const ShapeLimits &limits, const ShapeCycleCharge charge,
                const std::string_view consumer) {
  auto &arena = core.arena();
  if (!carriesShapeMarker(arena, handle))
    return std::unexpected{std::format(
        "cell {} is not a shape handle: it names no shape, for it carries "
        "no shape marker (a number is never read as a plain value here)",
        handle)};
  if (const auto stale =
          staleShapeReason(arena, shape, handle, limits.maxDepth))
    return std::unexpected{*stale};
  const auto vias = viaTargets(arena, shape, handle, limits.maxDepth);
  if (!vias) return std::unexpected{vias.error()};
  for (const CellRef via : *vias)
    if (isPathCell(arena, path, via))
      if (const auto stale = stalePathReason(arena, path, via))
        return std::unexpected{*stale};

  std::vector<ShapeRuleCell> rules;
  if (const auto first = arena.linked(handle, shape.rule, DimVector::POS))
    for (const CellRef cell : zigzag::rank(arena, *first, shape.rule)) {
      if (rules.size() >= limits.maxRules)
        return std::unexpected{std::format(
            "shape value exceeds maximum size {} rules", limits.maxRules)};
      // The host replaces this message with its usual exhaustion, as it does
      // for every charge the readers make.
      if (!charge()) return std::unexpected{std::string{"out of cycles"}};
      arena.consumeWork();
      auto rule = readShapeRule(arena, shape, cell, consumer);
      if (!rule) return std::unexpected{std::move(rule.error())};
      rules.push_back(std::move(*rule));
    }
  return rules;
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

} // namespace zigzag::vortex
