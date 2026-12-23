#include "common/xanadu/vql/projection_syntax.hpp"

#include <algorithm>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace xanadu::vql {
namespace {

bool isCanonicalDimensionName(const std::string &name) noexcept {
  return name.starts_with("d.") && name.size() > 2;
}

bool isValidDirection(const zigzag::DimVector direction) noexcept {
  return direction == zigzag::DimVector::POS ||
         direction == zigzag::DimVector::NEG;
}

} // namespace

bool isSimpleProjectionPath(const PathExpression &path) noexcept {
  if (path.isFunctor || !path.anchorPredicates.empty() ||
      path.anchorProjection || path.shapeProjection || path.cloneTail ||
      path.anchor.versionPin || path.anchor.createValue ||
      path.anchor.generator || path.anchor.storeAnchor ||
      !path.anchor.microversionId.empty())
    return false;

  switch (path.anchor.kind) {
  case AnchorKind::Context:
  case AnchorKind::Home:
  case AnchorKind::Root:
  case AnchorKind::LiteralCellId:
  case AnchorKind::Variable:
    break;
  default:
    return false;
  }

  for (const PathStep &step : path.steps) {
    const auto *dimension = std::get_if<SignedDimensionStep>(&step.selector);
    if (!dimension || !isCanonicalDimensionName(dimension->dimName) ||
        !isValidDirection(dimension->direction) ||
        !dimension->creates.empty() || !step.predicates.empty() ||
        !step.shapePredicates.empty() || step.projectionAfter ||
        step.versionPin || step.yieldMode != YieldMode::Default ||
        step.capturedFunctor)
      return false;
  }
  return true;
}

bool isStaticShapeProjectionSyntax(const ShapeLiteral &shape) noexcept {
  for (const ShapeRule &entry : shape.rules) {
    if (const auto *wildcard = std::get_if<ShapeWildcard>(&entry.rule)) {
      if (*wildcard != ShapeWildcard::Everything &&
          *wildcard != ShapeWildcard::Nothing)
        return false;
      continue;
    }
    const auto *rule = std::get_if<DimensionShapeRule>(&entry.rule);
    if (!rule || !isCanonicalDimensionName(rule->dimName) ||
        !isValidDirection(rule->direction))
      return false;
    if (!rule->targetValue) continue;
    if (rule->negated || rule->isBidir) return false;
    const ValueExpr &target = *rule->targetValue;
    if (std::holds_alternative<ScalarLiteral>(target.kind) ||
        std::holds_alternative<std::string>(target.kind))
      continue;
    const auto *path =
        std::get_if<std::shared_ptr<PathExpression>>(&target.kind);
    if (!path || !*path || !isSimpleProjectionPath(**path)) return false;
  }
  return true;
}

std::vector<bool> survivingDefaults(const ShapeLiteral &shape) {
  using Edge = std::pair<std::string, zigzag::DimVector>;
  // Each live claim on a signed edge: the rule index, and whether it is a
  // default. A set claims its edge too, so a default after it has nothing to
  // fill in.
  std::vector<std::pair<Edge, std::size_t>> claims;
  std::vector<bool> alive(shape.rules.size(), false);
  const auto drop = [&](const auto &matches) {
    std::erase_if(claims, [&](const auto &claim) {
      if (!matches(claim.first, claim.second)) return false;
      alive[claim.second] = false;
      return true;
    });
  };
  for (std::size_t index = 0; index < shape.rules.size(); ++index) {
    const auto &entry = shape.rules[index].rule;
    if (std::holds_alternative<ShapeWildcard>(entry)) {
      drop([](const Edge &, std::size_t) { return true; });
    } else if (const auto *rule = std::get_if<DimensionShapeRule>(&entry)) {
      const Edge edge{rule->dimName, rule->direction};
      // A negation also takes back a default on the other sign (it would
      // restore an edge the shape says must be absent), but a set there keeps
      // assigning, as the assignment fold has always had it.
      drop([&](const Edge &held, const std::size_t at) {
        return held == edge || (rule->negated && held.first == rule->dimName &&
                                std::holds_alternative<DimensionDefaultRule>(
                                    shape.rules[at].rule));
      });
      if (rule->targetValue && !rule->negated) claims.emplace_back(edge, index);
    } else if (const auto *def = std::get_if<DimensionDefaultRule>(&entry)) {
      const Edge edge{def->dimName, def->direction};
      if (std::ranges::any_of(
              claims, [&](const auto &claim) { return claim.first == edge; }))
        continue;
      alive[index] = true;
      claims.emplace_back(edge, index);
    }
  }
  return alive;
}

} // namespace xanadu::vql
