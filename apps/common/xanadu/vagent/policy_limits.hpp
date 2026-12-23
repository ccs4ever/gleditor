/**
 * @file policy_limits.hpp
 * @brief The twelve vagent actor-executor bounds
 *        (design/vagent-actor-executor.md §4.1/§4.2) as one struct and the
 *        rows that seed and read them.
 *
 * The defaults here are the numbers the seeded `system://settings` rows
 * carry. `VagentExecutor` still reads its own literals through its
 * `settingReader` until card L3 replaces that channel with this struct, so a
 * change to a default here has to be made there too until then.
 */
#ifndef COMMON_XANADU_VAGENT_POLICY_LIMITS_HPP
#define COMMON_XANADU_VAGENT_POLICY_LIMITS_HPP

#include <array>
#include <cstdint>

#include "common/xanadu/limit_row.hpp"
#include "common/xanadu/vortex/actor_scheduler.hpp"

namespace xanadu::vagent {

struct PolicyLimits {
  std::uint64_t readyPerMessage{zigzag::vortex::mesh::kDefaultReadyPerMessage};
  std::uint64_t journalSize{64};
  std::uint64_t conditionTurnFuel{256};
  std::uint64_t maxIntentions{32};
  std::uint64_t maxTimers{16};
  std::uint64_t maxPending{64};
  std::uint64_t maxHostDeliveries{64};
  std::uint64_t maxClausesPerPredicate{64};
  std::uint64_t maxClausesPerGoal{64};
  std::uint64_t reclaimDeadline{64};
  std::uint64_t maxLiveCells{0};
  std::uint64_t compactEvery{0};
  bool operator==(const PolicyLimits &) const = default;
};

/// In the order they are seeded. The two that read 0 as "off" take 0.
inline constexpr std::array kPolicyLimitRows{
    limitRow<&PolicyLimits::readyPerMessage>(
        "vagent.ready_per_message", "mailbox services",
        "consecutive mailbox services before one local wake is forced",
        "bounds P4 wake starvation (actor-executor §4.1)"),
    limitRow<&PolicyLimits::journalSize>("vagent.journal_size", "entries",
                                         "the d.seen percept-journal ringrank"),
    limitRow<&PolicyLimits::conditionTurnFuel>(
        "vagent.condition_turn_fuel", "fuel",
        "aggregate condition fuel budget per executor turn"),
    limitRow<&PolicyLimits::maxIntentions>(
        "vagent.max_intentions", "records",
        "suspended-intention records per agent"),
    limitRow<&PolicyLimits::maxTimers>(
        "vagent.max_timers", "timers",
        "outstanding wait/await timers per agent"),
    limitRow<&PolicyLimits::maxPending>("vagent.max_pending", "events",
                                        "pending internal events per agent"),
    limitRow<&PolicyLimits::maxHostDeliveries>(
        "vagent.max_host_deliveries", "deliveries",
        "queued host-step deliveries per agent"),
    limitRow<&PolicyLimits::maxClausesPerPredicate>(
        "vagent.max_clauses_per_predicate", "clauses",
        "the clause bank per event or predicate symbol"),
    limitRow<&PolicyLimits::maxClausesPerGoal>(
        "vagent.max_clauses_per_goal", "clauses",
        "the clause bank per goal symbol"),
    limitRow<&PolicyLimits::reclaimDeadline>(
        "vagent.reclaim_deadline", "pump ticks",
        "pump ticks before a stopped actor's grant is reclaimed"),
    limitRow<&PolicyLimits::maxLiveCells>(
        "vagent.max_live_cells", "cells",
        "the default grant live-cell ceiling when the spawn request carries "
        "none",
        "0 leaves the grant unbounded", LimitBounds{.min = 0}),
    limitRow<&PolicyLimits::compactEvery>(
        "vagent.compact_every", "turns",
        "turns between post-commit arena compactions", "0 turns compaction off",
        LimitBounds{.min = 0}),
};

} // namespace xanadu::vagent

#endif // COMMON_XANADU_VAGENT_POLICY_LIMITS_HPP
