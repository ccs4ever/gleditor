#include "common/xanadu/vortex/shape_holds.hpp"

#include <format>
#include <map>
#include <vector>

#include "common/xanadu/zigzag/cell_views.hpp"

namespace zigzag::vortex {
using zigzag::CellRef;
using zigzag::DimRef;
using zigzag::DimVector;

namespace {

using Rule = ShapeRuleCell;

class Reader {
public:
  Reader(zigzag::vortex::VortexCore &core, const ShapeDimensions &shape,
         const PathDimensions &path, const ShapeLimits &limits,
         const ShapeMaskProbe probe, const ShapeCycleCharge charge)
      : core_(core), arena_(core.arena()), dims_(shape), pathDims_(path),
        limits_(limits), probe_(probe), charge_(charge) {}

  std::expected<bool, std::string>
  holds(const CellRef candidate, const CellRef shape, const std::size_t depth) {
    if (depth > limits_.maxDepth)
      return refuse(
          std::format("VQL shape value exceeds maximum nesting depth {}",
                      limits_.maxDepth));
    std::vector<Rule> rules;
    if (const auto first = arena_.linked(shape, dims_.rule, DimVector::POS))
      for (const CellRef cell : zigzag::rank(arena_, *first, dims_.rule)) {
        if (rulesRead_ >= limits_.maxRules)
          return refuse(
              std::format("VQL shape value exceeds maximum size {} rules",
                          limits_.maxRules));
        ++rulesRead_;
        if (!charge_()) return refuse(std::string{outOfCycles});
        arena_.consumeWork();
        auto rule = read(cell);
        if (!rule) return std::unexpected{std::move(rule.error())};
        rules.push_back(std::move(*rule));
      }

    // The mask state in source order, as the compiled predicate builds it.
    const auto fold              = foldShapeMask(rules);
    const bool includeEverything = fold.includeEverything;
    const bool exact             = fold.exact;
    const auto removes =
        [&](const bool defaultKeep,
            const bool withPairs) -> std::expected<bool, std::string> {
      std::vector<ShapeMaskRule> pairs;
      if (withPairs) pairs = fold.pairs(defaultKeep);
      return probe_(candidate, defaultKeep, pairs);
    };

    if (includeEverything) {
      // `{*, ...}` needs a link: a mask keeping nothing removes one exactly
      // when the cell has one.
      const auto any = removes(false, false);
      if (!any) return any;
      if (!*any) return false;
    }
    for (const Rule &rule : rules) {
      if (rule.kind == shapeKindWildcard) continue;
      const auto matched = ruleHolds(rule, candidate, depth);
      if (!matched || !*matched) return matched;
    }
    if (exact) {
      const auto removed = removes(false, true);
      if (!removed) return removed;
      if (*removed) return false;
    }
    return true;
  }

private:
  static constexpr std::string_view outOfCycles =
      "VQL ShapeHolds ran out of cycles";

  static std::unexpected<std::string> refuse(std::string message) {
    return std::unexpected{std::move(message)};
  }

  std::expected<Rule, std::string> read(const CellRef cell) {
    auto rule = readShapeRule(arena_, dims_, cell, "tested by ShapeHolds");
    // A predicate is a read-only test, and a default is a write rule: it has
    // no reading as a test that is not another rule's spelling.
    if (rule && rule->kind == shapeKindDefault)
      return refuse(std::format(
          "VQL a default rule '{}' cannot be tested by ShapeHolds: a predicate "
          "is read-only (spec 4.8.2); use {{ +d.x: v }} to compare",
          rule->dimension));
    return rule;
  }

  std::expected<bool, std::string> ruleHolds(const Rule &rule,
                                             const CellRef candidate,
                                             const std::size_t depth) {
    // The neighbour along the rule's dimension and one sign, read as
    // ProbeLink reads it: one unit of work, minting a proxy for a foreign cell.
    // Set by read() for every rule that is not a wildcard, and a wildcard
    // never reaches here.
    const DimRef dimension = *rule.dimensionCell;
    const auto neighbour =
        [&](const DimVector direction) -> std::optional<CellRef> {
      arena_.consumeWork();
      return arena_.linkedMinting(candidate, dimension, direction);
    };
    if (rule.negated) {
      // Absence on both signs, whatever the target says: the legacy `!d.x`.
      return !neighbour(DimVector::POS) && !neighbour(DimVector::NEG);
    }

    const auto edge = [&](const DimRef from) {
      return arena_.linked(rule.cell, from, DimVector::POS);
    };
    const auto target = edge(dims_.target);
    const bool voided = edge(dims_.voided) == rule.cell;
    // A copy or a shared handle alike: the handle's own rules are charged and
    // read below as a copy's would be, and its witness was checked, with every
    // level's, before the first rule was read.
    const auto nested = nestedShapeOf(arena_, dims_, rule.cell);
    const auto via    = edge(dims_.via);

    // One walk per candidate for a path target, whichever sign is tried.
    std::optional<PathWalk> walked;
    if (via) {
      if (!isPathCell(arena_, pathDims_, *via))
        return refuse(std::format(
            "VQL shape rule '{}' names a path target that is not a rootless "
            "path (cell {})",
            rule.dimension, *via));
      if (const auto stale = stalePathReason(arena_, pathDims_, *via))
        return refuse(*stale + std::format(" (target of shape rule '{}')",
                                           rule.dimension));
      auto walk =
          walkPath(core_, pathDims_, candidate, *via,
                   {.maxSteps = limits_.maxPathSteps, .chargeStep = charge_});
      if (!walk) return refuse(walk.error().message);
      walked = std::move(*walk);
    }

    const auto holdsAlong =
        [&](const DimVector direction) -> std::expected<bool, std::string> {
      const auto found = neighbour(direction);
      if (!found) return false;
      if (voided) return false;
      if (target) {
        const std::array<CellRef, 1> expected{*target};
        const auto equal = pathTargetMatches(core_, expected, *found);
        if (!equal) return refuse(equal.error().message);
        return *equal;
      }
      if (nested) return holds(*found, nested->shape, depth + 1);
      if (walked) {
        const auto equal = pathTargetMatches(core_, walked->cells, *found);
        if (!equal) return refuse(equal.error().message);
        return *equal;
      }
      // No target, or a `$name` binder: the link is the whole test.
      return true;
    };
    if (!rule.bidirectional) return holdsAlong(rule.direction);
    const auto positive = holdsAlong(DimVector::POS);
    if (!positive || *positive) return positive;
    return holdsAlong(DimVector::NEG);
  }

  zigzag::vortex::VortexCore &core_;
  zigzag::ArenaManifold &arena_;
  const ShapeDimensions &dims_;
  const PathDimensions &pathDims_;
  const ShapeLimits &limits_;
  ShapeMaskProbe probe_;
  ShapeCycleCharge charge_;
  std::size_t rulesRead_{0};
};

} // namespace

std::expected<bool, std::string>
shapeHolds(zigzag::vortex::VortexCore &core, const ShapeDimensions &shape,
           const PathDimensions &path, const CellRef candidate,
           const CellRef handle, const ShapeLimits &limits,
           const ShapeMaskProbe probe, const ShapeCycleCharge charge) {
  auto &arena = core.arena();
  if (!arena.contains(candidate))
    return std::unexpected{
        std::string{"VQL ShapeHolds was given a candidate that is not a cell"}};
  if (!carriesShapeMarker(arena, handle))
    return std::unexpected{std::format(
        "VQL cell {} is not a shape handle: it names no shape, for it carries "
        "no shape marker (a number is never read as a plain value here)",
        handle)};
  // One walk of the handle and everything nested in it, so a nested shape
  // whose number was reused is refused before any rule is read.
  if (const auto stale =
          staleShapeReason(arena, shape, handle, limits.maxDepth))
    return std::unexpected{*stale};
  // Every path target's witness before any rule is read: a rule an earlier
  // rule's failure would never reach must not hide a path that went stale.
  const auto vias = viaTargets(arena, shape, handle, limits.maxDepth);
  if (!vias) return std::unexpected{vias.error()};
  for (const CellRef via : *vias)
    if (isPathCell(arena, path, via))
      if (const auto stale = stalePathReason(arena, path, via))
        return std::unexpected{*stale};
  return Reader{core, shape, path, limits, probe, charge}.holds(candidate,
                                                                handle, 0);
}

} // namespace zigzag::vortex
