/**
 * @file shape_apply.hpp
 * @brief What apply_shape does with a shape handle read at run time, decided
 * from the shape's cells (card ApplyShape,
 * design/projects/vql-shape-dispatch-design.md §11.6).
 *
 * The static lowering (compileSemanticShapeCall) reads the rules from syntax;
 * this reads them from the rule rank, in source order, with the same folds:
 *
 *  - the mask is the one the rules fold to with their targets stripped
 *    (shape_rules.hpp), so it is the mask the shape's own test would use;
 *  - a wildcard drops every pending assignment, and a later rule on the same
 *    signed edge replaces an earlier one, whatever that later rule carries;
 *  - an assignment is a signed, non-negated, single-direction dimension rule
 *    carrying a scalar (d.vortex.target) or a path (d.vortex.via); a void or
 *    binder rule assigns nothing and only takes part in the mask;
 *  - a negated or bidirectional rule that carries a target is refused, as
 *    "shape assignments require one signed dimension rule" is;
 *  - a nested, pivot, computed or late rule is refused by name, and so is an
 *    assignment to the clone dimension.
 *
 * Nothing here touches a subject: the plan is data, and the opcode that
 * consumes it (vortex_apply_shape.cpp) resolves the targets, checks the
 * reciprocal claims and writes.
 */
#ifndef COMMON_XANADU_VORTEX_SHAPE_APPLY_HPP
#define COMMON_XANADU_VORTEX_SHAPE_APPLY_HPP

#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "common/xanadu/vortex/shape_holds.hpp"

namespace zigzag::vortex {

/// One link the shape assigns to every subject.
struct ShapeAssignment {
  /// What the target cell holds.
  enum class Kind {
    /// A scalar, boxed fresh for each subject.
    Scalar,
    /// A path (path_cells.hpp), applied to the subject; it must reach one cell.
    Path
  };
  /// A set overwrites whatever the subject holds on the signed edge; a default
  /// links only where it holds none. Both take part in the reciprocal check as
  /// if they applied, so a refusal never depends on which subject has an edge.
  enum class Mode { Set, Default };
  zigzag::DimRef dimension{};
  zigzag::DimVector direction{zigzag::DimVector::POS};
  Kind kind{Kind::Scalar};
  Mode mode{Mode::Set};
  /// The scalar cell or the path cell, a child of the handle's shape.
  zigzag::CellRef source{};
  /// The rule's dimension as written, for refusals.
  std::string name;
};

/// What applying the handle asks of a subject.
struct ShapeApplyPlan {
  /// What a dimension the mask does not name keeps.
  bool defaultKeep{false};
  /// The mask's named dimensions, as a mask planner takes them.
  std::vector<ShapeMaskRule> mask;
  /// In source order, after the wildcard and replacement folds.
  std::vector<ShapeAssignment> assignments;
};

/// Reads @p handle's rules into a plan. Every witness (the handle's, each
/// nested shape's, each path's) is checked before the first rule is read, one
/// cycle is charged per rule read, and every refusal is by name. @p clone is
/// the clone dimension, which no shape may assign.
[[nodiscard]] std::expected<ShapeApplyPlan, std::string>
planShapeApply(zigzag::vortex::VortexCore &core, const ShapeDimensions &shape,
               const PathDimensions &path, zigzag::CellRef handle,
               const ShapeLimits &limits, ShapeCycleCharge charge);

/// The identity a cell has for the reciprocal check: the engine's SameCell
/// reading, a source cell and its proxies one identity, a cell with no source
/// itself alone. Opaque to this module.
using ShapeCellIdentity = std::uint64_t;

/// Two reciprocal claims that name one slot and different partners, or the
/// reverse, across every pair of subjects and rules: the check the static
/// lowering emits as run-time asserts. @p targets is parallel to
/// plan.assignments, each entry parallel to @p subjects. The answer is the
/// refusal, or nothing when no two claims clash.
[[nodiscard]] std::optional<std::string>
reciprocalCollision(const ShapeApplyPlan &plan,
                    std::span<const ShapeCellIdentity> subjects,
                    std::span<const std::vector<ShapeCellIdentity>> targets);

} // namespace zigzag::vortex

#endif // COMMON_XANADU_VORTEX_SHAPE_APPLY_HPP
