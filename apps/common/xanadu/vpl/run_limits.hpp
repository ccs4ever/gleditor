/**
 * @file run_limits.hpp
 * @brief The VM steps one VPL evaluation may take, as a `system://settings`
 *        row (design/projects/limits-as-settings.md §1.5).
 *
 * Standard library only, so the executor, the engine and the limits registry
 * share one definition. The default is the member initialiser; the seeded row
 * reads it back from there.
 */
#ifndef COMMON_XANADU_VPL_RUN_LIMITS_HPP
#define COMMON_XANADU_VPL_RUN_LIMITS_HPP

#include <array>
#include <cstddef>
#include <string_view>

#include "common/xanadu/limit_row.hpp"
#include "common/xanadu/limit_snapshot.hpp"

namespace xanadu::vpl {

/// The `system://settings` key of the VPL run ceiling, named once: the row and
/// the VM stop that carries it use this.
inline constexpr std::string_view kVplRunMaxCyclesKey = "vpl.run.max_cycles";

struct VplRunLimits {
  /// VM steps one evaluation may take.
  std::size_t maxCycles{100'000};
  bool operator==(const VplRunLimits &) const = default;
};

/// The VPL run setting, in the order it is seeded. Its siblings are
/// `vql.run.max_cycles`, `vlace.run.max_cycles`, `vortex.logic.max_cycles`
/// (vprolog) and `vortex.call.max_cycles` (module ABI calls).
inline constexpr std::array kVplRunLimitRows{
    limitRow<&VplRunLimits::maxCycles>(
        kVplRunMaxCyclesKey, "VM steps",
        "VM steps one VPL evaluation may take before it stops with a budget "
        "error",
        "an evaluation that spends it returns nothing; siblings are "
        "vql.run.max_cycles, vlace.run.max_cycles, vortex.logic.max_cycles "
        "and vortex.call.max_cycles"),
};

/// The `system://settings` key of the VPL nesting bound, named once: the row
/// and the parser's refusal that carries it use this.
inline constexpr std::string_view kVplParseMaxNestingKey =
    "vpl.parse.max_nesting";

struct VplParseLimits {
  /// How deeply the parser may nest one expression: parentheses, and the
  /// right-to-left chain of verbs, which is one level per verb. The deepest
  /// nest in this repository's sources and tests is 2; a longer chain of
  /// verbs than this is written as several statements.
  std::size_t maxNesting{256};
  bool operator==(const VplParseLimits &) const = default;
};

/// The VPL parse setting. The parser recurses once per level, so `max` is
/// the native-stack bound (design/projects/limits-as-settings.md §3.5).
inline constexpr std::array kVplParseLimitRows{
    limitRow<&VplParseLimits::maxNesting>(
        kVplParseMaxNestingKey, "levels",
        "how deeply one VPL expression may nest before the parser refuses it",
        "the parser, the compiler and the tree's destructor each recurse once "
        "per level",
        nativeDepthBounds(768)),
};

/// The VPL parse limits in force, read by the parser where it checks.
/// `EngineLimits::applyLanguages` is the writer.
[[nodiscard]] inline LimitSnapshot<VplParseLimits> &vplParseSnapshot() {
  static LimitSnapshot<VplParseLimits> snapshot;
  return snapshot;
}
using ScopedVplParseLimits = ScopedLimitSnapshot<VplParseLimits>;

} // namespace xanadu::vpl

#endif // COMMON_XANADU_VPL_RUN_LIMITS_HPP
