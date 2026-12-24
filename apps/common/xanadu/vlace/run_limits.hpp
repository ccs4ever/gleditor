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
#include "common/xanadu/limit_snapshot.hpp"

namespace xanadu::vlace {

/// The keys, named once: each row and the VM stop that carries it use these.
inline constexpr std::string_view kVlaceRunMaxCyclesKey =
    "vlace.run.max_cycles";
inline constexpr std::string_view kVlaceEvalMaxDepthKey =
    "vlace.eval.max_depth";
inline constexpr std::string_view kVlaceExprMaxNestingKey =
    "vlace.expr.max_nesting";
inline constexpr std::string_view kVlaceClosureValuesKey =
    "vlace.run.max_closure_values";
inline constexpr std::string_view kVlaceClosureEnvironmentKey =
    "vlace.run.max_closure_environment_cells";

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
  /// How deeply one expression may nest before the type checker and lowering
  /// refuse it: both recurse on the host stack, one frame set per level. The
  /// parser's own bound is twice this, because a parse level costs far less
  /// stack (about 1.7 KiB, after card L4 took the arms that do not nest out of
  /// `parseAtom`); bare brackets 1001 to 2000 deep make no AST depth, so such a
  /// program parses, checks and lowers. A long flat list literal is not
  /// limited by it.
  std::size_t maxExprNesting{1000};
  /// Closure values a run may create: the ceiling a run raises the VM's own
  /// (65'536) to, because a lazy program makes two per thunk.
  std::size_t maxClosureValues{std::size_t{1} << 24};
  /// Closure environment cells a run may create, raised likewise.
  std::size_t maxClosureEnvironmentCells{std::size_t{1} << 28};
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
    limitRow<&VlaceLimits::maxExprNesting>(
        kVlaceExprMaxNestingKey, "levels",
        "how deeply one vlace expression may nest before the checker and "
        "lowering refuse it",
        "both recurse on the host stack; parsing allows twice this",
        nativeDepthBounds(4096)),
    limitRow<&VlaceLimits::maxClosureValues>(
        kVlaceClosureValuesKey, "values",
        "closure values one vlace run may create"),
    limitRow<&VlaceLimits::maxClosureEnvironmentCells>(
        kVlaceClosureEnvironmentKey, "cells",
        "closure environment cells one vlace run may create"),
};

/// The vlace limits in force, read by the parser, checker and lowering where
/// they check, which have no run to ask. `EngineLimits::applyLanguages` is the
/// writer.
[[nodiscard]] inline LimitSnapshot<VlaceLimits> &vlaceSnapshot() {
  static LimitSnapshot<VlaceLimits> snapshot;
  return snapshot;
}
[[nodiscard]] inline std::size_t exprNestingLimit() {
  return vlaceSnapshot().get()->maxExprNesting;
}
/// The parser's own bound, larger because a parse level costs far less stack.
[[nodiscard]] inline std::size_t parseNestingLimit() {
  return 2 * exprNestingLimit();
}
using ScopedVlaceLimits = ScopedLimitSnapshot<VlaceLimits>;

} // namespace xanadu::vlace

#endif // COMMON_XANADU_VLACE_RUN_LIMITS_HPP
