/**
 * @file shape_holds.hpp
 * @brief Whether a cell holds a shape handle's rules, read from the shape's
 * cells (P1 ShapeHolds, design/projects/vql-shape-dispatch-design.md §3.2).
 *
 * The fold is the compiled predicate's (compile_shape_predicate.cpp) read from
 * cells instead of syntax: a wildcard sets whether links are required or the
 * test is exact and forgets every earlier mask; each dimension rule is a
 * presence test, or a match of the neighbour along its dimension and
 * direction. What a match compares with is the rule's one target form:
 *
 *  - d.vql.target: a scalar captured by value, compared by value;
 *  - d.vql.void: nothing was captured, so nothing matches;
 *  - d.vql.nested: a nested shape the neighbour must hold in turn, the rule's
 *    own copy or a shared handle named by a box (shape_cells.hpp);
 *  - d.vql.via: a path (path_cells.hpp) walked from the candidate, which must
 *    reach exactly one cell, equal by value to the neighbour (Q10, Q11);
 *  - a `$name` binder on d.vql.to, which only requires the neighbour.
 *
 * A negated rule is the absence of its dimension on both signs and ignores its
 * target, as the compiled form does. Reading is pure: nothing is minted or
 * written.
 *
 * This is C++ and not Vortex for the reason walkPath is: it is the body of an
 * opcode run once per candidate in a query's hot loop, over the arena's linked
 * read, its work budget and its mask planner.
 */
#ifndef COMMON_XANADU_VQL_SHAPE_HOLDS_HPP
#define COMMON_XANADU_VQL_SHAPE_HOLDS_HPP

#include <cstdint>
#include <expected>
#include <span>
#include <string>

#include <gleditor/cpp26.hpp>

#include "common/xanadu/vql/path_cells.hpp"
#include "common/xanadu/vql/shape_cells.hpp"

namespace xanadu::vql {

/// One dimension's entry of a link mask: bit 0 keeps the positive link, bit 1
/// the negative one, as VqlMaskProbe's operand pairs do.
struct ShapeMaskRule {
  zigzag::DimRef dimension{};
  std::uint8_t keep{0};
};

/// Asks the host whether keeping only @p rules (and, for a dimension not named,
/// @p defaultKeep) would remove a link from @p owner. true is "a link would be
/// removed", the polarity VqlMaskProbe answers; the host is the VM, whose
/// planner the probe opcode shares, so the two cannot disagree.
using ShapeMaskProbe =
    gleditor::cpp26::function_ref<std::expected<bool, std::string>(
        zigzag::CellRef owner, bool defaultKeep,
        std::span<const ShapeMaskRule> rules)>;

/// Charges one VM cycle for one rule read (a shape's rule, at any nesting
/// depth, or a step of a path target); false when the run's cycles are spent.
/// The host owns the budget, so the fold neither knows the limit nor invents a
/// refusal of its own: the host replaces the answer's message with its usual
/// exhaustion.
using ShapeCycleCharge = gleditor::cpp26::function_ref<bool()>;

/// Whether @p candidate holds the rules of @p shape. A refusal is by name and
/// ends the run: a handle that names no shape, a stale or missing witness (the
/// shape's, a nested shape's or a path target's), a late, pivot or computed
/// rule, a shape over the rule or depth ceiling of @p limits, a path over its
/// step ceiling, a path that reached several cells, and anything the work
/// budget or the cycle charge cut off.
[[nodiscard]] std::expected<bool, std::string>
shapeHolds(zigzag::vortex::VortexCore &core, const ShapeDimensions &shape,
           const PathDimensions &path, zigzag::CellRef candidate,
           zigzag::CellRef handle, const ShapeLimits &limits,
           ShapeMaskProbe probe, ShapeCycleCharge charge);

} // namespace xanadu::vql

#endif // COMMON_XANADU_VQL_SHAPE_HOLDS_HPP
