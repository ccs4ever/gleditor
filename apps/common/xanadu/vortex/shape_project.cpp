#include "common/xanadu/vortex/shape_project.hpp"

#include <algorithm>
#include <format>

namespace zigzag::vortex {
using zigzag::CellRef;
using zigzag::DimVector;

namespace {

constexpr std::string_view projectConsumer = "projected by ShapeProject";

using Edge = zigzag::DirectedDim;

} // namespace

std::expected<zigzag::EdgeSelection, std::string>
planShapeProject(zigzag::vortex::VortexCore &core, const ShapeDimensions &shape,
                 const PathDimensions &path, const CellRef handle,
                 const ShapeLimits &limits, const ShapeCycleCharge charge) {
  const auto rules = readHandleRules(core, shape, path, handle, limits, charge,
                                     projectConsumer);
  if (!rules) return std::unexpected{rules.error()};

  zigzag::EdgeSelection selection;
  const auto forget = [](std::vector<Edge> &edges, const Edge edge) {
    std::erase(edges, edge);
  };
  for (const ShapeRuleCell &rule : *rules) {
    if (rule.kind == shapeKindWildcard) {
      selection.everything = !rule.negated;
      selection.add.clear();
      selection.remove.clear();
      continue;
    }
    if (rule.kind == shapeKindDefault)
      return std::unexpected{std::format(
          "VQL project accepts dimension masks; a default rule '{}' assigns a "
          "value only where the edge is absent, so use apply_shape",
          rule.dimension)};
    if (ruleTargetOf(core.arena(), shape, rule.cell).any())
      return std::unexpected{std::format(
          "VQL project accepts dimension masks; use apply_shape for target "
          "assignments (shape rule '{}')",
          rule.dimension)};
    const auto fold = [&](const DimVector direction) {
      const Edge edge{*rule.dimensionCell, direction};
      forget(selection.add, edge);
      forget(selection.remove, edge);
      (rule.negated ? selection.remove : selection.add).push_back(edge);
    };
    fold(rule.direction);
    if (rule.bidirectional)
      fold(rule.direction == DimVector::POS ? DimVector::NEG : DimVector::POS);
  }
  return selection;
}

} // namespace zigzag::vortex
