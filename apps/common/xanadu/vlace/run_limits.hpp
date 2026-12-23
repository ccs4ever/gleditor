/**
 * @file run_limits.hpp
 * @brief The bounds of one vlace evaluation, as `system://settings` rows: the
 *        VM steps it may take and the frames it may nest
 *        (design/projects/limits-as-settings.md §1.5).
 *
 * Standard library only, so the run loop, the driver and the limits registry
 * share one definition. The defaults are the member initialisers; the seeded
 * rows read them back from there.
 */
#ifndef COMMON_XANADU_VLACE_RUN_LIMITS_HPP
#define COMMON_XANADU_VLACE_RUN_LIMITS_HPP

#include <array>
#include <cstddef>
#include <string_view>

#include "common/xanadu/limit_row.hpp"

namespace xanadu::vlace {

/// The keys, named once: each row and the VM stop that carries it use these.
inline constexpr std::string_view kVlaceRunMaxCyclesKey =
    "vlace.run.max_cycles";
inline constexpr std::string_view kVlaceEvalMaxDepthKey =
    "vlace.eval.max_depth";

struct VlaceLimits {
  /// VM steps one run of a block may take. A run is capped even when the arena
  /// has its own work fuel: the arena is a second governor, not a
  /// replacement. Large because a lazy recursion needs far more than the
  /// VM's own default of 100000, and a Compiler-level limit may still lower it
  /// for one run.
  std::size_t maxCycles{100'000'000};
  /// Activation frames one run may nest. The VM's own default is 128, which a
  /// plain non-tail recursion such as `loop x = loop x` reaches quickly; the
  /// evaluator vlace replaced allowed 512 and programs rely on that headroom.
  std::size_t maxDepth{512};
  bool operator==(const VlaceLimits &) const = default;
};

/// The vlace settings, in the order they are seeded. The depth is vlace's own:
/// a run takes it in place of `vortex.frame.max_depth`, and it may be lower
/// than that row as well as higher.
inline constexpr std::array kVlaceLimitRows{
    limitRow<&VlaceLimits::maxCycles>(
        kVlaceRunMaxCyclesKey, "VM steps",
        "VM steps one vlace run may take before it stops with a budget "
        "error",
        "the backing-cell ceiling a run raises follows it (this times the "
        "locals a frame may hold). Siblings are vql.run.max_cycles, "
        "vpl.run.max_cycles, vortex.logic.max_cycles and "
        "vortex.call.max_cycles"),
    limitRow<&VlaceLimits::maxDepth>(
        kVlaceEvalMaxDepthKey, "frames",
        "activation frames one vlace run may nest before it stops with a "
        "depth budget error; it replaces vortex.frame.max_depth for a vlace "
        "run",
        "a recursion that is not a tail call needs one per level"),
};

} // namespace xanadu::vlace

#endif // COMMON_XANADU_VLACE_RUN_LIMITS_HPP
