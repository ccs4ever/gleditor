/**
 * @file parse_limits.hpp
 * @brief The vprolog parser's nesting bound as a `system://settings` row
 *        (design/projects/limits-as-settings.md §3.5, card L4).
 *
 * Standard library only. The parser recurses once per level of a term, and an
 * operator chain such as a clause body `a, b, c` is one level per goal, so the
 * bound is on the term's depth, not on its brackets.
 */
#ifndef COMMON_XANADU_VPROLOG_PARSE_LIMITS_HPP
#define COMMON_XANADU_VPROLOG_PARSE_LIMITS_HPP

#include <array>
#include <cstddef>
#include <string_view>

#include "common/xanadu/limit_row.hpp"
#include "common/xanadu/limit_snapshot.hpp"

namespace xanadu::vprolog {

/// The `system://settings` key of the nesting bound, named once: the row and
/// the parser's refusal that carries it use this.
inline constexpr std::string_view kParseMaxNestingKey =
    "vprolog.parse.max_nesting";

struct VprologParseLimits {
  /// How deeply one term may nest before the parser refuses it. The deepest
  /// term in this repository's sources and tests nests 2 brackets deep and a
  /// clause body of a dozen goals; the compiler and the tree's destructor
  /// recurse as deep as the parser let the term go.
  std::size_t maxNesting{1024};
  bool operator==(const VprologParseLimits &) const = default;
};

inline constexpr std::array kVprologParseLimitRows{
    xanadu::limitRow<&VprologParseLimits::maxNesting>(
        kParseMaxNestingKey, "levels",
        "how deeply one Prolog term may nest, one level per bracket, prefix "
        "operator and right operand of a chain such as a clause body, before "
        "the parser refuses it",
        "the parser, the compiler and the tree's destructor each recurse once "
        "per level",
        nativeDepthBounds(2560)),
};

/// The vprolog parse limits in force, read by the parser where it checks.
/// `EngineLimits::applyLanguages` is the writer.
[[nodiscard]] inline xanadu::LimitSnapshot<VprologParseLimits> &
parseSnapshot() {
  static xanadu::LimitSnapshot<VprologParseLimits> snapshot;
  return snapshot;
}
using ScopedVprologParseLimits =
    xanadu::ScopedLimitSnapshot<VprologParseLimits>;

} // namespace xanadu::vprolog

#endif // COMMON_XANADU_VPROLOG_PARSE_LIMITS_HPP
