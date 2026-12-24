/**
 * @file parse_limits.hpp
 * @brief The vicon parser's nesting bound as a `system://settings` row
 *        (design/projects/limits-as-settings.md §3.5, card L4).
 *
 * Standard library only. The parser climbs precedence by recursion, so a
 * right operand, a bracket, a prefix operator and a control structure each
 * cost one level.
 */
#ifndef COMMON_XANADU_VICON_PARSE_LIMITS_HPP
#define COMMON_XANADU_VICON_PARSE_LIMITS_HPP

#include <array>
#include <cstddef>
#include <string_view>

#include "common/xanadu/limit_row.hpp"
#include "common/xanadu/limit_snapshot.hpp"

namespace xanadu::vicon {

/// The `system://settings` key of the nesting bound, named once: the row and
/// the parser's refusal that carries it use this.
inline constexpr std::string_view kParseMaxNestingKey =
    "vicon.parse.max_nesting";

struct ViconParseLimits {
  /// How deeply one expression may nest before the parser refuses it. The
  /// deepest nest in this repository's sources and tests is 3 brackets; the
  /// compiler and the tree's destructor recurse as deep as the parser let
  /// the expression go.
  std::size_t maxNesting{256};
  bool operator==(const ViconParseLimits &) const = default;
};

inline constexpr std::array kViconParseLimitRows{
    xanadu::limitRow<&ViconParseLimits::maxNesting>(
        kParseMaxNestingKey, "levels",
        "how deeply one vicon expression may nest before the parser refuses "
        "it",
        "the parser, the compiler and the tree's destructor each recurse once "
        "per level",
        nativeDepthBounds(2304)),
};

/// The vicon parse limits in force, read by the parser where it checks.
/// `EngineLimits::applyLanguages` is the writer.
[[nodiscard]] inline xanadu::LimitSnapshot<ViconParseLimits> &parseSnapshot() {
  static xanadu::LimitSnapshot<ViconParseLimits> snapshot;
  return snapshot;
}
using ScopedViconParseLimits = xanadu::ScopedLimitSnapshot<ViconParseLimits>;

} // namespace xanadu::vicon

#endif // COMMON_XANADU_VICON_PARSE_LIMITS_HPP
