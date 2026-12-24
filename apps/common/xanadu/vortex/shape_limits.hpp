/**
 * @file shape_limits.hpp
 * @brief The ceilings a shape and a rootless path are held to, as data a host
 * can set.
 *
 * A shape is expanded, validated and written to cells under a rule-count and
 * a nesting-depth ceiling, and a functor-tier path (path_cells.hpp) under a
 * step-count one. The numbers are not the compiler's to hard-code: they are
 * the defaults of three `system://settings` entries
 * (settings::kVqlShapeMaxRules, kVqlShapeMaxDepth, kVqlPathMaxSteps), and a
 * host that has read those hands them to the engine
 * (VQLEngine::setShapeLimits), so the compiler and every later reader of a
 * shape's or path's cells hold the same ones.
 */
#ifndef COMMON_XANADU_VORTEX_SHAPE_LIMITS_HPP
#define COMMON_XANADU_VORTEX_SHAPE_LIMITS_HPP

#include <array>
#include <cstddef>

#include "common/xanadu/limit_row.hpp"

namespace zigzag::vortex {

/// Largest expanded shape, in rules. Chosen as the size the compiled
/// predicate and projection paths were already bounded to: a shape of this
/// size lowers to a program the generated-opcode ceiling still admits.
inline constexpr std::size_t defaultShapeMaxRules = 4096;
/// Deepest nest of shapes inside shapes. The nested walk recurses once per
/// level in the compiler, so the ceiling bounds native stack use as well.
inline constexpr std::size_t defaultShapeMaxDepth = 128;

/// Longest functor-tier path, in steps. A path is written by hand
/// (`/+d.a/+d.b`) and each step can fan out over a whole rank, so the ceiling
/// bounds the walker's worst case as well as the cells a mint writes; the
/// walker's fuel bounds the rest.
inline constexpr std::size_t defaultPathMaxSteps = 64;

/// Cells the session's arena may grow by above what a collection last left
/// before the next one runs (RECLAIM R-C, vql-shape-dispatch-design.md §7.4).
/// A one-rule shape leaves about seven cells, so this is a few thousand
/// distinct shapes: collecting rarely amortises its O(cells) walk to a small
/// constant per query, and the arena is still bounded by the live set plus
/// this slack. A host raises it to collect less and lowers it to hold less; it
/// is at least one, as the other ceilings are (zero is not taken from the
/// setting), and one collects after every query.
inline constexpr std::size_t defaultReclaimTriggerCells = 16384;

struct ShapeLimits {
  std::size_t maxRules{defaultShapeMaxRules};
  std::size_t maxDepth{defaultShapeMaxDepth};
  std::size_t maxPathSteps{defaultPathMaxSteps};
  std::size_t reclaimTriggerCells{defaultReclaimTriggerCells};
  bool operator==(const ShapeLimits &) const = default;
};

/// The four VQL settings, in the order they are seeded. Native recursion
/// bounds the depth rows (limits-as-settings.md §3.5); their `max` is the
/// member type's until card L4 measures the stack.
inline constexpr std::array kShapeLimitRows{
    xanadu::limitRow<&ShapeLimits::maxRules>(
        "vql.shape.max_rules", "rules",
        "the most rules one expanded VQL shape may hold, counting the rules "
        "of shapes it names",
        "a larger shape is refused"),
    xanadu::limitRow<&ShapeLimits::maxDepth>(
        "vql.shape.max_depth", "shapes",
        "the deepest nest of VQL shapes inside shapes",
        "a deeper one is refused; the compiler recurses once per level",
        xanadu::nativeDepthBounds(4096)),
    xanadu::limitRow<&ShapeLimits::maxPathSteps>(
        "vql.path.max_steps", "steps",
        "the most steps one rootless VQL path (a functor such as "
        "/+d.fwd[1]) may hold",
        "a longer one is refused when it is made and when it is walked"),
    xanadu::limitRow<&ShapeLimits::reclaimTriggerCells>(
        "vql.reclaim.trigger_cells", "cells",
        "cells a VQL session's arena may grow by, above what the last "
        "collection left, before it is collected again",
        "the cells that no variable, result or held handle reaches are "
        "dropped and the rest close the gap. Held cell numbers from earlier "
        "queries are not roots"),
};

} // namespace zigzag::vortex

#endif // COMMON_XANADU_VORTEX_SHAPE_LIMITS_HPP
