#include "common/xanadu/vql/path_syntax.hpp"

#include <format>
#include <variant>

namespace xanadu::vql {
namespace {

using zigzag::vortex::PathRefusal;
using zigzag::vortex::PathRefusalKind;
using zigzag::vortex::PathStepSpec;

std::unexpected<PathRefusal> refuse(const PathRefusalKind kind,
                                    std::string message) {
  return std::unexpected{
      PathRefusal{.kind = kind, .message = std::move(message)}};
}

std::unexpected<PathRefusal> beyondTier(const std::string_view what) {
  return refuse(PathRefusalKind::BeyondFunctorTier,
                std::format("VQL a rootless path value holds only signed "
                            "dimension steps and literal clamps: {} is beyond "
                            "that",
                            what));
}

std::unexpected<PathRefusal> freeVariable(const std::string_view name) {
  return refuse(PathRefusalKind::FreeVariable,
                std::format("VQL a rootless path value cannot name {}: a path "
                            "with a free variable is a closure, which is not "
                            "a path value",
                            name));
}

std::optional<PathRefusal> refusalForStep(const PathStep &step) {
  const auto beyond = [](const std::string_view what) {
    return beyondTier(what).error();
  };
  if (step.capturedFunctor) return beyond("a captured functor");
  const auto *dimension = std::get_if<SignedDimensionStep>(&step.selector);
  if (!dimension) return beyond("a step that is not a signed dimension");
  if (dimension->dimName.starts_with('$'))
    return freeVariable(dimension->dimName).error();
  if (dimension->placement != Placement::Default)
    return beyond("a placement (::head, ::tail, ::rank)");
  if (!dimension->creates.empty()) return beyond("a creating step");
  if (step.derefMaster) return beyond("a master dereference");
  if (!step.predicates.empty() || !step.shapePredicates.empty())
    return beyond("a predicate (which may name a variable)");
  if (step.projectionAfter) return beyond("a projection");
  if (step.versionPin) return beyond("a version pin");
  if (step.yieldMode != YieldMode::Default) return beyond("a yield mode");
  return std::nullopt;
}

} // namespace

std::expected<std::vector<PathStepSpec>, PathRefusal>
classifyFunctorSteps(const std::span<const PathStep> steps) {
  std::vector<PathStepSpec> out;
  out.reserve(steps.size());
  for (const PathStep &step : steps) {
    if (auto refusal = refusalForStep(step))
      return std::unexpected{std::move(*refusal)};
    const auto &dimension = std::get<SignedDimensionStep>(step.selector);
    out.push_back({.dimension     = dimension.dimName,
                   .direction     = dimension.direction,
                   .bidirectional = dimension.isBidir,
                   .clamp         = step.rangeClamp
                                        ? std::optional{toCellClamp(*step.rangeClamp)}
                                        : std::nullopt});
  }
  return out;
}

std::expected<std::vector<PathStepSpec>, PathRefusal>
classifyFunctorPath(const PathExpression &expression) {
  if (!expression.isFunctor)
    return beyondTier("a path with an anchor (a rootless path is written "
                      "/+d.x, with nothing before the slash)");
  if (!expression.anchorPredicates.empty() || expression.anchorProjection ||
      expression.shapeProjection || expression.cloneTail)
    return beyondTier("an anchor predicate, projection or clone tail");
  return classifyFunctorSteps(expression.steps);
}

} // namespace xanadu::vql