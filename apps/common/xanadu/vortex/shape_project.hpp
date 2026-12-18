/**
 * @file shape_project.hpp
 * @brief What project does with a shape handle read at run time, decided from
 * the shape's cells (card P2,
 * design/projects/vql-shape-dispatch-design.md §3.2 and §11.9).
 *
 * The static lowering (compileProject) folds the rules from syntax to an
 * edge selection; this folds the rule rank to the same selection, so the
 * opcode that consumes it (ShapeProject, vortex_shape_project.cpp) hands the
 * unchanged copyTopology what ProjectTopology would have been handed:
 *
 *  - a wildcard resets every edge added or removed before it, and selects
 *    everything unless it is negated (`{!*}`);
 *  - a dimension rule adds its signed edge, or removes it when negated, and a
 *    bidirectional rule does both signs; a later rule on one signed edge
 *    replaces an earlier one;
 *  - a rule that carries any target (a scalar, a path, a void, a binder or a
 *    nested shape) is refused, as project accepts masks only; a pivot,
 *    computed or late rule is refused by name.
 */
#ifndef COMMON_XANADU_VORTEX_SHAPE_PROJECT_HPP
#define COMMON_XANADU_VORTEX_SHAPE_PROJECT_HPP

#include <expected>
#include <string>

#include "common/xanadu/vortex/shape_holds.hpp"
#include "common/xanadu/zigzag/arena_topology_copy.hpp"

namespace zigzag::vortex {

/// Reads @p handle's rules into the selection project copies along. Every
/// witness is checked before the first rule is read, one cycle is charged per
/// rule read, and every refusal is by name.
[[nodiscard]] std::expected<zigzag::EdgeSelection, std::string>
planShapeProject(zigzag::vortex::VortexCore &core, const ShapeDimensions &shape,
                 const PathDimensions &path, zigzag::CellRef handle,
                 const ShapeLimits &limits, ShapeCycleCharge charge);

} // namespace zigzag::vortex

#endif // COMMON_XANADU_VORTEX_SHAPE_PROJECT_HPP
