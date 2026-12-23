/**
 * @file stdlib_limits.hpp
 * @brief The standard library's own bounds, as data a host sets: how much
 *        input `std:io` reads, how many cells a promotion may reach, and the
 *        scope a scored epistemic call is granted
 *        (design/projects/limits-as-settings.md §1.1).
 *
 * The struct, its `system://settings` rows and nothing else; the defaults are
 * the member initialisers and the seeded rows read them back from there.
 */
#ifndef COMMON_XANADU_VORTEX_STDLIB_LIMITS_HPP
#define COMMON_XANADU_VORTEX_STDLIB_LIMITS_HPP

#include <array>
#include <cstddef>
#include <cstdint>

#include "common/xanadu/limit_row.hpp"
#include "common/xanadu/vortex/limit_keys.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"

namespace zigzag::vortex {

struct StdLibLimits {
  /// Bytes `std:io` reads from a file or from standard input in one call.
  std::size_t maxInputBytes{64 * 1024 * 1024};
  /// Cells one `std:zz` promote may reach when its caller names no bound. It
  /// is the arena's own promotion default, so the two are one number.
  std::uint32_t promoteMaxCells{PromotionBudget{}.maxOps};
  /// The floor of the traversal work a scored epistemic call is granted, and
  /// the work it is granted per VM step above that floor.
  std::size_t epistemicMinTraversalWork{65'536};
  std::size_t epistemicWorkPerCycle{64};
  /// The floor of the bytes the same call is granted.
  std::size_t epistemicMinBytes{1'048'576};
  /// Depth, fields and nested scopes the same call is granted.
  std::size_t epistemicMaxScopeDepth{32};
  std::size_t epistemicMaxFields{4'096};
  std::size_t epistemicMaxNestedScopes{32};
  bool operator==(const StdLibLimits &) const = default;
};

/// The `StdLibLimits` settings, in the order they are seeded.
inline constexpr std::array kStdLibLimitRows{
    xanadu::limitRow<&StdLibLimits::maxInputBytes>(
        limit_key::kIoMaxInputBytes, "bytes",
        "the most bytes one std:io read of a file or of standard input may "
        "return; a larger input is refused",
        "the whole input is held in memory"),
    xanadu::limitRow<&StdLibLimits::promoteMaxCells>(
        limit_key::kPromoteMaxCells, "cells",
        "the most arena cells one std:zz promote may reach when its caller "
        "names no bound; a larger reachable subgraph is refused",
        "the walk and the copy are linear in cells"),
    xanadu::limitRow<&StdLibLimits::epistemicMinTraversalWork>(
        limit_key::kEpistemicMinTraversalWork, "work units",
        "the least traversal work a scored epistemic call is granted, "
        "whatever its VM step ceiling"),
    xanadu::limitRow<&StdLibLimits::epistemicWorkPerCycle>(
        limit_key::kEpistemicWorkPerCycle, "work units per step",
        "the traversal work, and the bytes, a scored epistemic call is "
        "granted for each VM step it may take, above their floors"),
    xanadu::limitRow<&StdLibLimits::epistemicMinBytes>(
        limit_key::kEpistemicMinBytes, "bytes",
        "the least bytes of scoped data a scored epistemic call is granted, "
        "whatever its VM step ceiling"),
    xanadu::limitRow<&StdLibLimits::epistemicMaxScopeDepth>(
        limit_key::kEpistemicMaxDepth, "levels",
        "the deepest nesting of scoped data a scored epistemic call may "
        "read or write"),
    xanadu::limitRow<&StdLibLimits::epistemicMaxFields>(
        limit_key::kEpistemicMaxFields, "fields",
        "the most fields a scored epistemic call may read or write"),
    xanadu::limitRow<&StdLibLimits::epistemicMaxNestedScopes>(
        limit_key::kEpistemicMaxScopes, "scopes",
        "the most scopes a scored epistemic call may nest"),
};

} // namespace zigzag::vortex

#endif // COMMON_XANADU_VORTEX_STDLIB_LIMITS_HPP
