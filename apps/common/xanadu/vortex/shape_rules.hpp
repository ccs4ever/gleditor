/**
 * @file shape_rules.hpp
 * @brief One rule cell of a shape handle, read once, and the mask the rules
 * fold to (design/projects/vql-shape-dispatch-design.md §9 and §11.6).
 *
 * The two run-time readers of a shape's rule rank, ShapeHolds (a test) and
 * ApplyShape (a mutation), must disagree about nothing, so what a rule says
 * and what mask a rank of them asks for are read here, once. The fold is the
 * compiled predicate's and the compiled apply_shape's (compile_shape_predicate
 * and compile_projection): a wildcard resets every earlier mask and sets
 * whether links are required or the test is exact; a negated rule is absence
 * on both signs; a bidirectional one keeps both; a plain one keeps its sign.
 * Reading is pure.
 */
#ifndef COMMON_XANADU_VORTEX_SHAPE_RULES_HPP
#define COMMON_XANADU_VORTEX_SHAPE_RULES_HPP

#include <array>
#include <cstdint>
#include <expected>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <gleditor/cpp26.hpp>

#include "common/xanadu/vortex/path_cells.hpp"
#include "common/xanadu/vortex/shape_cells.hpp"

namespace zigzag::vortex {

/// Charges one VM cycle for one rule read (a shape's rule, at any nesting
/// depth, or a step of a path target); false when the run's cycles are spent.
/// The host owns the budget, so the fold neither knows the limit nor invents a
/// refusal of its own: the host replaces the answer's message with its usual
/// exhaustion.
using ShapeCycleCharge = gleditor::cpp26::function_ref<bool()>;

/// What one rule cell says.
struct ShapeRuleCell {
  zigzag::CellRef cell{};
  std::string kind;
  std::string dimension;
  /// The rule's dimension, from its d.vql.dim edge; absent for a wildcard.
  std::optional<zigzag::DimRef> dimensionCell;
  bool negated{false};
  bool bidirectional{false};
  zigzag::DimVector direction{zigzag::DimVector::POS};
};

/// One dimension's entry of a link mask: bit 0 keeps the positive link, bit 1
/// the negative one, as VqlMaskProbe's operand pairs do.
struct ShapeMaskRule {
  zigzag::DimRef dimension{};
  std::uint8_t keep{0};
};

/// Reads @p cell. A pivot or computed rule, a late rule, a rule with no kind,
/// sign or dimension edge, and an unknown kind are refused by name;
/// @p consumer says what the caller does with the shape ("tested by
/// ShapeHolds") so the refusal names it.
[[nodiscard]] std::expected<ShapeRuleCell, std::string>
readShapeRule(const zigzag::ArenaManifold &arena, const ShapeDimensions &dims,
              zigzag::CellRef cell, std::string_view consumer);

/// What a rule carries beyond its dimension, read from its own edges. A
/// reader that takes masks only (project) refuses any of them.
struct ShapeRuleTarget {
  std::optional<zigzag::CellRef> scalar;
  std::optional<zigzag::CellRef> path;
  bool voided{false};
  bool binder{false};
  bool nested{false};
  [[nodiscard]] bool any() const {
    return scalar || path || voided || binder || nested;
  }
};

[[nodiscard]] ShapeRuleTarget ruleTargetOf(const zigzag::ArenaManifold &arena,
                                           const ShapeDimensions &dims,
                                           zigzag::CellRef rule);

/// The rules of @p handle in source order, read the way every run-time reader
/// of a handle reads them: the handle must carry a shape marker, and its own
/// witness, each nested shape's and each path target's are checked before the
/// first rule is read, so a number a later cell reused or a path that went
/// stale under a rule an earlier refusal would never reach is not read. One
/// cycle is charged per rule read, and the rule ceiling of @p limits is
/// enforced. @p consumer says what the caller does with the shape, for the
/// refusal a pivot, computed or late rule raises. Every refusal is by name.
[[nodiscard]] std::expected<std::vector<ShapeRuleCell>, std::string>
readHandleRules(zigzag::vortex::VortexCore &core, const ShapeDimensions &shape,
                const PathDimensions &path, zigzag::CellRef handle,
                const ShapeLimits &limits, ShapeCycleCharge charge,
                std::string_view consumer);

/// The mask state of a rank of rules in source order.
struct ShapeMaskFold {
  static constexpr std::size_t positive = 0;
  static constexpr std::size_t negative = 1;
  /// `{*, ...}`: links are required, and kept by default.
  bool includeEverything{false};
  /// `{}` and `{!*}`, or no rules: no link beyond the named ones may exist.
  bool exact{true};
  std::map<zigzag::DimRef, std::array<std::optional<bool>, 2>> masks;

  /// The (dimension, keep bits) pairs a mask planner takes, a side not named
  /// keeping what @p defaultKeep says.
  [[nodiscard]] std::vector<ShapeMaskRule> pairs(bool defaultKeep) const;
};

[[nodiscard]] ShapeMaskFold foldShapeMask(std::span<const ShapeRuleCell> rules);

} // namespace zigzag::vortex

#endif // COMMON_XANADU_VORTEX_SHAPE_RULES_HPP
