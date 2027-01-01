/**
 * @file shape_limits.hpp
 * @brief The ceilings a shape and a rootless path are held to, as data a host
 * can set.
 *
 * A shape is expanded, validated and written to cells under a rule-count and
 * a nesting-depth ceiling, and a functor-tier path (path_cells.hpp) under a
 * step-count one. The numbers are not the compiler's to hard-code: they are
 * the defaults of three `system://settings` entries
 * (vortex.shape.max_rules, vortex.shape.max_depth and vortex.path.max_steps;
 * vql.expression.max_depth rides in the same struct),
 * and a host that has read those hands them to the VM
 * (VortexVM::setShapeLimits) and to each engine that writes shapes, so every
 * maker and every later reader of a shape's or path's cells hold the same
 * ones.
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

/// Longest chain of terms one VQL expression may hold (`a + 1 + 1 ...`). A
/// chain of N terms nests N expressions in the tree, and each pass over the
/// tree recurses once per level, so the ceiling bounds native stack use as
/// well. The frame eligibility walk (vql/frame_eligibility.hpp) allows five
/// of its own levels for each term. Measured: 60 terms passed and 80 failed
/// under the earlier ceiling of 256 levels.
inline constexpr std::size_t defaultExpressionMaxDepth = 256;

/// Opcodes one compiled VQL contract graph may emit across all the defs a
/// module exports. A def costs about 65 of them, so the earlier ceiling of
/// 65,536 refused a module of 1,000 exported defs ("compiled contract graph
/// emission budget exhausted"). The ceiling keeps room for 1,000 defs of
/// about 250 emissions each.
inline constexpr std::size_t defaultContractMaxEmissions = 262'144;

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
  std::size_t maxExprDepth{defaultExpressionMaxDepth};
  std::size_t maxContractEmissions{defaultContractMaxEmissions};
  bool operator==(const ShapeLimits &) const = default;
};

/// The six settings, in the order they are seeded. Native recursion
/// bounds the depth rows (limits-as-settings.md §3.5); their `max` is the
/// member type's until card L4 measures the stack.
inline constexpr std::array kShapeLimitRows{
    xanadu::limitRow<&ShapeLimits::maxRules>(
        "vortex.shape.max_rules", "rules",
        "the most rules one expanded shape may hold, counting the rules "
        "of shapes it names",
        "a larger shape is refused"),
    xanadu::limitRow<&ShapeLimits::maxDepth>(
        "vortex.shape.max_depth", "shapes",
        "the deepest nest of shapes inside shapes",
        "a deeper one is refused; the compiler recurses once per level"),
    xanadu::limitRow<&ShapeLimits::maxPathSteps>(
        "vortex.path.max_steps", "steps",
        "the most steps one rootless path (a functor such as "
        "/+d.fwd[1]) may hold",
        "a longer one is refused when it is made and when it is walked"),
    xanadu::limitRow<&ShapeLimits::reclaimTriggerCells>(
        "vql.reclaim.trigger_cells", "cells",
        "cells a VQL session's arena may grow by, above what the last "
        "collection left, before it is collected again",
        "the cells that no variable, result or held handle reaches are "
        "dropped and the rest close the gap. Held cell numbers from earlier "
        "queries are not roots"),
    xanadu::limitRow<&ShapeLimits::maxExprDepth>(
        "vql.expression.max_depth", "terms",
        "the longest chain of terms one VQL expression may hold, as in "
        "a + 1 + 1 + ...",
        "a longer expression is refused with a budget error; each term "
        "costs about five levels of the frame eligibility walk, which "
        "recurses once per level",
        xanadu::LimitBounds{.min = 1, .max = 1024}),
    xanadu::limitRow<&ShapeLimits::maxContractEmissions>(
        "vql.contract.max_emissions", "opcodes",
        "the most opcodes one compiled VQL contract graph may emit, across "
        "every def a module exports",
        "a module past it is refused with a budget error. Each def costs "
        "about 65, and each opcode is cells the module closure counts"),
};

} // namespace zigzag::vortex

#endif // COMMON_XANADU_VORTEX_SHAPE_LIMITS_HPP
