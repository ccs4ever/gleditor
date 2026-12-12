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

#include <cstddef>

#include "common/xanadu/vortex/held_closure_limits.hpp"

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

/// Most nodes one held closure's image may hold, nested closures and a lens's
/// put included (vortex/held_closure_limits.hpp holds the default and the
/// reasoning). Capture and assembly are iterative, so this is a bound on
/// memory and on the unmetered walk, not on how deep closures nest.
inline constexpr std::size_t defaultHeldClosureNodes =
    zigzag::vortex::defaultHeldClosureNodeLimit;

struct ShapeLimits {
  std::size_t maxRules{defaultShapeMaxRules};
  std::size_t maxDepth{defaultShapeMaxDepth};
  std::size_t maxPathSteps{defaultPathMaxSteps};
  std::size_t reclaimTriggerCells{defaultReclaimTriggerCells};
  std::size_t heldClosureNodes{defaultHeldClosureNodes};
  bool operator==(const ShapeLimits &) const = default;
};

} // namespace zigzag::vortex

#endif // COMMON_XANADU_VORTEX_SHAPE_LIMITS_HPP
