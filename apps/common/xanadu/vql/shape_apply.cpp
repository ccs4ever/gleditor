#include "common/xanadu/vql/shape_apply.hpp"

#include <algorithm>
#include <format>
#include <map>
#include <unordered_map>

#include "common/xanadu/vortex/vortex_core.hpp"
#include "common/xanadu/zigzag/cell_views.hpp"

namespace xanadu::vql {
using zigzag::CellRef;
using zigzag::DimRef;
using zigzag::DimVector;

namespace {

constexpr std::string_view applyConsumer = "applied by ApplyShape";
constexpr std::string_view outOfCycles   = "VQL ApplyShape ran out of cycles";

std::unexpected<std::string> refuse(std::string message) {
  return std::unexpected{std::move(message)};
}

/// What a rule carries beyond its dimension, read from its own edges.
struct RuleTarget {
  std::optional<CellRef> scalar;
  std::optional<CellRef> path;
  bool voided{false};
  bool binder{false};
  bool nested{false};
  [[nodiscard]] bool any() const {
    return scalar || path || voided || binder || nested;
  }
};

RuleTarget targetOf(const zigzag::ArenaManifold &arena,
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

} // namespace

std::expected<ShapeApplyPlan, std::string>
planShapeApply(zigzag::vortex::VortexCore &core, const ShapeDimensions &shape,
               const PathDimensions &path, const CellRef handle,
               const ShapeLimits &limits, const ShapeCycleCharge charge) {
  auto &arena = core.arena();
  if (!carriesShapeMarker(arena, handle))
    return refuse(std::format(
        "VQL cell {} is not a shape handle: it names no shape, for it carries "
        "no shape marker (a number is never read as a plain value here)",
        handle));
  // The handle and everything nested in it, then every path target, before any
  // rule is read: a number reused by a later cell, or a path that went stale
  // under a rule an earlier refusal would never reach, must not be applied.
  if (const auto stale =
          staleShapeReason(arena, shape, handle, limits.maxDepth))
    return refuse(*stale);
  const auto vias = viaTargets(arena, shape, handle, limits.maxDepth);
  if (!vias) return refuse(vias.error());
  for (const CellRef via : *vias)
    if (isPathCell(arena, path, via))
      if (const auto stale = stalePathReason(arena, path, via))
        return refuse(*stale);

  std::vector<ShapeRuleCell> rules;
  if (const auto first = arena.linked(handle, shape.rule, DimVector::POS))
    for (const CellRef cell : zigzag::rank(arena, *first, shape.rule)) {
      if (rules.size() >= limits.maxRules)
        return refuse(std::format(
            "VQL shape value exceeds maximum size {} rules", limits.maxRules));
      if (!charge()) return refuse(std::string{outOfCycles});
      arena.consumeWork();
      auto rule = readShapeRule(arena, shape, cell, applyConsumer);
      if (!rule) return refuse(std::move(rule.error()));
      rules.push_back(std::move(*rule));
    }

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
    const auto target = targetOf(arena, shape, rule.cell);
    if (target.any() && (rule.negated || rule.bidirectional))
      return refuse(std::format(
          "VQL apply_shape cannot assign shape rule '{}': shape assignments "
          "require one signed dimension rule, and this one is negated or "
          "bidirectional",
          rule.dimension));
    const DimRef dimension = *rule.dimensionCell;
    // A later rule on the same signed edge replaces an earlier assignment,
    // whether or not it assigns, as the static fold does.
    std::erase_if(plan.assignments, [&](const ShapeAssignment &held) {
      return held.dimension == dimension && held.direction == rule.direction;
    });
    if (rule.negated || (!target.scalar && !target.path)) continue;
    plan.assignments.push_back(
        {.dimension = dimension,
         .direction = rule.direction,
         .kind      = target.path ? ShapeAssignment::Kind::Path
                                  : ShapeAssignment::Kind::Scalar,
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

} // namespace xanadu::vql
