/**
 * @file run_limits.hpp
 * @brief The VM steps one VQL query may take, as a `system://settings` row
 *        (design/projects/limits-as-settings.md §1.4).
 *
 * Standard library only, so `QueryExecutionOptions` and the limits registry
 * share one definition. The default is the member initialiser; the seeded row
 * reads it back from there.
 */
#ifndef COMMON_XANADU_VQL_RUN_LIMITS_HPP
#define COMMON_XANADU_VQL_RUN_LIMITS_HPP

#include <array>
#include <cstddef>
#include <string_view>

#include "common/xanadu/limit_row.hpp"

namespace xanadu::vql {

/// The `system://settings` key of the VQL run ceiling, named once: the row and
/// the VM stop that carries it use this.
inline constexpr std::string_view kVqlRunMaxCyclesKey = "vql.run.max_cycles";

struct VqlRunLimits {
  /// VM steps one query may take.
  std::size_t maxCycles{100'000};
  bool operator==(const VqlRunLimits &) const = default;
};

/// The VQL run setting, in the order it is seeded. Its siblings are
/// `vpl.run.max_cycles`, `vlace.run.max_cycles`, `vortex.logic.max_cycles`
/// (vprolog) and `vortex.call.max_cycles` (module ABI calls); each language
/// keeps its own because their programs need very different amounts.
inline constexpr std::array kVqlRunLimitRows{
    limitRow<&VqlRunLimits::maxCycles>(
        kVqlRunMaxCyclesKey, "VM steps",
        "VM steps one VQL query may take before it stops with a budget "
        "error",
        "a query that spends it returns nothing; siblings are "
        "vpl.run.max_cycles, vlace.run.max_cycles, vortex.logic.max_cycles "
        "and vortex.call.max_cycles"),
};

} // namespace xanadu::vql

#endif // COMMON_XANADU_VQL_RUN_LIMITS_HPP
