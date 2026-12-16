#include "common/xanadu/vortex/shape_apply.hpp"

#include <algorithm>
#include <format>
#include <map>
#include <unordered_map>

#include "common/xanadu/vortex/vortex_core.hpp"
#include "common/xanadu/zigzag/cell_views.hpp"

namespace zigzag::vortex {
using zigzag::CellRef;
using zigzag::DimRef;
using zigzag::DimVector;

namespace {

constexpr std::string_view applyConsumer = "applied by ApplyShape";

std::unexpected<std::string> refuse(std::string message) {
  return std::unexpected{std::move(message)};
}

} // namespace

std::expected<ShapeApplyPlan, std::string>
planShapeApply(zigzag::vortex::VortexCore &core, const ShapeDimensions &shape,
               const PathDimensions &path, const CellRef handle,
               const ShapeLimits &limits, const ShapeCycleCharge charge) {
  auto &arena = core.arena();
  const auto read =
      readHandleRules(core, shape, path, handle, limits, charge, applyConsumer);
  if (!read) return refuse(read.error());
  const std::vector<ShapeRuleCell> &rules = *read;

  ShapeApplyPlan plan;
  const auto fold  = foldShapeMask(rules);
  plan.defaultKeep = fold.includeEverything;
  plan.mask        = fold.pairs(fold.includeEverything);

  for (const ShapeRuleCell &rule : rules) {
    if (rule.kind == shapeKindWildcard) {
      plan.assignments.clear();
      continue;
    }
    if (rule.kind == shapeKindNested)
      return refuse(std::format(
          "VQL apply_shape cannot assign shape rule '{}': a nested shape "
          "target is not an assignment (nested shape assignment is "
          "unsupported)",
          rule.dimension));
    const auto target = ruleTargetOf(arena, shape, rule.cell);
    if (target.any() && (rule.negated || rule.bidirectional))
      return refuse(std::format(
          "VQL apply_shape cannot assign shape rule '{}': shape assignments "
          "require one signed dimension rule, and this one is negated or "
          "bidirectional",
          rule.dimension));
    const DimRef dimension = *rule.dimensionCell;
    const bool isDefault   = rule.kind == shapeKindDefault;
    if (isDefault && target.path)
      return refuse(std::format(
          "VQL apply_shape cannot assign shape rule '{}': a default is a "
          "value; a path is read per subject",
          rule.dimension));
    if (isDefault && !target.scalar)
      return refuse(std::format(
          "VQL apply_shape cannot assign shape rule '{}': a default needs one "
          "value",
          rule.dimension));
    if (isDefault) {
      // The edge a set or an earlier default names will exist, so the default
      // has nothing left to fill in.
      if (std::ranges::any_of(plan.assignments,
                              [&](const ShapeAssignment &held) {
                                return held.dimension == dimension &&
                                       held.direction == rule.direction;
                              }))
        continue;
    } else {
      // A later rule on the same signed edge replaces an earlier assignment,
      // whether or not it assigns, as the static fold does.
      std::erase_if(plan.assignments, [&](const ShapeAssignment &held) {
        return held.dimension == dimension && held.direction == rule.direction;
      });
      // A negation hides the dimension on both signs, so it also takes back a
      // default of either sign: that default would have restored an edge the
      // shape just said must be absent.
      if (rule.negated)
        std::erase_if(plan.assignments, [&](const ShapeAssignment &held) {
          return held.mode == ShapeAssignment::Mode::Default &&
                 held.dimension == dimension;
        });
    }
    if (rule.negated || (!target.scalar && !target.path)) continue;
    plan.assignments.push_back(
        {.dimension = dimension,
         .direction = rule.direction,
         .kind      = target.path ? ShapeAssignment::Kind::Path
                                  : ShapeAssignment::Kind::Scalar,
         .mode      = isDefault ? ShapeAssignment::Mode::Default
                                : ShapeAssignment::Mode::Set,
         .source    = target.path ? *target.path : *target.scalar,
         .name      = rule.dimension});
  }
  for (const ShapeAssignment &assignment : plan.assignments)
    if (assignment.dimension == core.dims().clone)
      return refuse("shape assignment cannot assign the clone dimension");
  return plan;
}

std::optional<std::string> reciprocalCollision(
    const ShapeApplyPlan &plan,
    const std::span<const ShapeCellIdentity> subjects,
    const std::span<const std::vector<ShapeCellIdentity>> targets) {
  static constexpr std::string_view message =
      "shape assignment collision: incompatible reciprocal targets";
  const auto &assignments = plan.assignments;
  for (std::size_t i = 0; i < assignments.size(); ++i) {
    // A rule against itself: the same subject takes the same partner, and one
    // partner serves one subject. Both implications are the equivalence the
    // static lowering asserts for every pair of subjects.
    std::unordered_map<ShapeCellIdentity, ShapeCellIdentity> partnerOf;
    std::unordered_map<ShapeCellIdentity, ShapeCellIdentity> subjectOf;
    for (std::size_t at = 0; at < subjects.size(); ++at) {
      const auto subject       = subjects[at];
      const auto partner       = targets[i][at];
      const auto [byS, freshS] = partnerOf.emplace(subject, partner);
      if (!freshS && byS->second != partner) return std::string{message};
      const auto [byT, freshT] = subjectOf.emplace(partner, subject);
      if (!freshT && byT->second != subject) return std::string{message};
    }
    // A forward rule against a reverse rule of the same dimension: the slot
    // one subject's forward link would take is the slot another subject's
    // reverse link is written from, so subject a naming b's target must
    // coincide with a's target naming b.
    if (assignments[i].direction != DimVector::POS) continue;
    for (std::size_t j = 0; j < assignments.size(); ++j) {
      if (assignments[j].dimension != assignments[i].dimension ||
          assignments[j].direction != DimVector::NEG)
        continue;
      std::unordered_map<ShapeCellIdentity, std::vector<std::size_t>> bySubject;
      std::unordered_map<ShapeCellIdentity, std::vector<std::size_t>> byReverse;
      for (std::size_t at = 0; at < subjects.size(); ++at) {
        bySubject[subjects[at]].push_back(at);
        byReverse[targets[j][at]].push_back(at);
      }
      const auto indices = [](const auto &index, const ShapeCellIdentity key) {
        const auto found = index.find(key);
        return found == index.end() ? std::vector<std::size_t>{}
                                    : found->second;
      };
      for (std::size_t a = 0; a < subjects.size(); ++a)
        if (indices(byReverse, subjects[a]) !=
            indices(bySubject, targets[i][a]))
          return std::string{message};
    }
  }
  return std::nullopt;
}

} // namespace zigzag::vortex
