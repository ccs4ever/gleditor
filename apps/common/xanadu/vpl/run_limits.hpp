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

} // namespace xanadu::vpl

#endif // COMMON_XANADU_VPL_RUN_LIMITS_HPP
