/**
 * @file vagent_limits.hpp
 * @brief Every vagent bound that is a setting (card L3 of
 *        design/projects/limits-as-settings.md): one struct per subsystem, one
 *        row table per struct, and the process-wide snapshot the executor and
 *        the front ends read where they check.
 *
 * The defaults are the numbers the bounds had as constants. A row's key is
 * `vagent.<subsystem>.<what>`; a bound shared by the two front ends (the
 * original `vagent/` and `vagent/runtime/`) is one row, read by both.
 */
#ifndef COMMON_XANADU_VAGENT_VAGENT_LIMITS_HPP
#define COMMON_XANADU_VAGENT_VAGENT_LIMITS_HPP

#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <memory>
#include <string_view>

#include "common/xanadu/limit_row.hpp"
#include "common/xanadu/limit_snapshot.hpp"
#include "common/xanadu/vagent/runtime/epistemic_limits.hpp"
#include "common/xanadu/vortex/actor_scheduler.hpp"

namespace xanadu::vagent {

namespace limit {
inline constexpr std::string_view kExecutorCompactEvery =
    "vagent.executor.compact_every";
inline constexpr std::string_view kExecutorReadyPerMessage =
    "vagent.executor.ready_per_message";
inline constexpr std::string_view kParseMaxTokens = "vagent.parse.max_tokens";
inline constexpr std::string_view kParseMaxDepth  = "vagent.parse.max_depth";
inline constexpr std::string_view kCheckMaxInheritanceWork =
    "vagent.check.max_inheritance_work";
inline constexpr std::string_view kCheckMaxPurityWork =
    "vagent.check.max_purity_work";
inline constexpr std::string_view kCheckMaxResolutionWork =
    "vagent.check.max_resolution_work";
inline constexpr std::string_view kCheckMaxExpressionDepth =
    "vagent.check.max_expression_depth";
inline constexpr std::string_view kCheckMaxExpressionNodes =
    "vagent.check.max_expression_nodes";
inline constexpr std::string_view kCheckMaxDeclarationDepth =
    "vagent.check.max_declaration_depth";
inline constexpr std::string_view kCheckMaxTypeDepth =
    "vagent.check.max_type_depth";
inline constexpr std::string_view kCheckMaxAstNodes =
    "vagent.check.max_ast_nodes";
inline constexpr std::string_view kCheckMaxExpansionDepth =
    "vagent.check.max_expansion_depth";
inline constexpr std::string_view kCheckMaxSplices = "vagent.check.max_splices";
inline constexpr std::string_view kCompileMaxNodes = "vagent.compile.max_nodes";
inline constexpr std::string_view kCompileMaxDepth = "vagent.compile.max_depth";
inline constexpr std::string_view kCompileStaticFuel =
    "vagent.compile.static_fuel";
inline constexpr std::string_view kRuntimeParseMaxNesting =
    "vagent.runtime.parse_max_nesting";
} // namespace limit

/// The actor-executor bounds (design/vagent-actor-executor.md §4.1/§4.2) and
/// the per-turn bounds the executor used to read as string literals.
struct ExecutorLimits {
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
  std::int64_t compactEvery{0};
  std::int64_t intentionBackoffTurns{2};
  std::int64_t maxIntentionFaults{3};
  std::int64_t sendRetries{5};
  std::int64_t sendRetryIntervalTurns{1};
  std::int64_t maintainBackoffTurns{1};
  std::uint64_t maxRegisterOps{512};
  std::uint64_t maxPendingRegisters{64};
  std::uint64_t maxRegisteredHeads{256};
  std::uint64_t maxRegisterReplayFailures{1};
  std::uint64_t defaultTurnCycles{100'000};
  std::uint64_t maxTurnCycles{1'000'000};
  bool operator==(const ExecutorLimits &) const = default;
};

/// In the order they are seeded. The rows that read 0 as "off" take 0.
inline constexpr std::array kExecutorLimitRows{
    limitRow<&ExecutorLimits::readyPerMessage>(
        limit::kExecutorReadyPerMessage, "mailbox services",
        "consecutive mailbox services before one local wake is forced",
        "bounds P4 wake starvation (actor-executor §4.1)"),
    limitRow<&ExecutorLimits::journalSize>(
        "vagent.executor.journal_size", "entries",
        "the d.seen percept-journal ringrank"),
    limitRow<&ExecutorLimits::conditionTurnFuel>(
        "vagent.executor.condition_turn_fuel", "fuel",
        "aggregate condition fuel budget per executor turn"),
    limitRow<&ExecutorLimits::maxIntentions>(
        "vagent.executor.max_intentions", "records",
        "suspended-intention records per agent"),
    limitRow<&ExecutorLimits::maxTimers>(
        "vagent.executor.max_timers", "timers",
        "outstanding wait/await timers per agent (no reader yet)"),
    limitRow<&ExecutorLimits::maxPending>("vagent.executor.max_pending",
                                          "events",
                                          "pending internal events per agent"),
    limitRow<&ExecutorLimits::maxHostDeliveries>(
        "vagent.executor.max_host_deliveries", "deliveries",
        "queued host-step deliveries per agent (no reader yet)"),
    limitRow<&ExecutorLimits::maxClausesPerPredicate>(
        "vagent.executor.max_clauses_per_predicate", "clauses",
        "the clause bank per event or predicate symbol (no reader yet)"),
    limitRow<&ExecutorLimits::maxClausesPerGoal>(
        "vagent.executor.max_clauses_per_goal", "clauses",
        "the clause bank per goal symbol (no reader yet)"),
    limitRow<&ExecutorLimits::reclaimDeadline>(
        "vagent.executor.reclaim_deadline", "pump ticks",
        "pump ticks before a stopped actor's grant is reclaimed (no reader "
        "yet)"),
    limitRow<&ExecutorLimits::maxLiveCells>(
        "vagent.executor.max_live_cells", "cells",
        "the default grant live-cell ceiling when the spawn request carries "
        "none",
        "0 leaves the grant unbounded", LimitBounds{.min = 0}),
    limitRow<&ExecutorLimits::compactEvery>(
        limit::kExecutorCompactEvery, "turns",
        "turns between post-commit arena compactions",
        "0 means off, the default; set a positive number to compact that often",
        LimitBounds{.min = 0}),
    limitRow<&ExecutorLimits::intentionBackoffTurns>(
        "vagent.executor.intention_backoff_turns", "turns",
        "turns a faulted intention waits before it is reconsidered", {},
        LimitBounds{.min = 0}),
    limitRow<&ExecutorLimits::maxIntentionFaults>(
        "vagent.executor.max_intention_faults", "faults",
        "faults an intention may take before its drop test runs"),
    limitRow<&ExecutorLimits::sendRetries>(
        "vagent.executor.send_retries", "redeliveries",
        "redeliveries before an unanswered send is abandoned", {},
        LimitBounds{.min = 0}),
    limitRow<&ExecutorLimits::sendRetryIntervalTurns>(
        "vagent.executor.send_retry_interval_turns", "turns",
        "turns between redeliveries of an unanswered send", {},
        LimitBounds{.min = 0}),
    limitRow<&ExecutorLimits::maintainBackoffTurns>(
        "vagent.executor.maintain_backoff_turns", "turns",
        "turns before a maintain intention is re-adopted", {},
        LimitBounds{.min = 0}),
    limitRow<&ExecutorLimits::maxRegisterOps>(
        "vagent.executor.max_register_ops", "operations",
        "meta-register operations in one turn"),
    limitRow<&ExecutorLimits::maxPendingRegisters>(
        "vagent.executor.max_pending_registers", "registrations",
        "meta-register registrations waiting for a turn"),
    limitRow<&ExecutorLimits::maxRegisteredHeads>(
        "vagent.executor.max_registered_heads", "heads",
        "registered handler heads per agent"),
    limitRow<&ExecutorLimits::maxRegisterReplayFailures>(
        "vagent.executor.max_register_replay_failures", "failures",
        "meta-register replay failures tolerated before the turn faults", {},
        LimitBounds{.min = 0}),
    limitRow<&ExecutorLimits::defaultTurnCycles>(
        "vagent.executor.default_turn_cycles", "VM steps",
        "VM steps one turn may spend when the grant states none"),
    limitRow<&ExecutorLimits::maxTurnCycles>(
        "vagent.executor.max_turn_cycles", "VM steps",
        "the most VM steps one turn may spend whatever the grant states"),
};

/// The parser's bounds (`ParseLimits`).
struct ParseBounds {
  std::uint64_t maxTokens{1'000'000};
  std::uint64_t maxDepth{256};
  bool operator==(const ParseBounds &) const = default;
};

inline constexpr std::array kParseLimitRows{
    limitRow<&ParseBounds::maxTokens>(limit::kParseMaxTokens, "tokens",
                                      "tokens in one source the parser reads"),
    limitRow<&ParseBounds::maxDepth>(limit::kParseMaxDepth, "levels",
                                     "syntax nesting the parser accepts", "",
                                     nativeDepthBounds(5120)),
};

/// The checker's bounds (`CheckLimits`) and the resolver's, which are the same
/// three rows (`ResolveLimits` reads `resolution_work`, `expression_depth` and
/// `declaration_depth` from here: one row each, not two).
struct CheckBounds {
  std::uint64_t maxInheritanceWork{1'000'000};
  std::uint64_t maxPurityWork{1'000'000};
  std::uint64_t maxResolutionWork{1'000'000};
  std::uint64_t maxExpressionDepth{256};
  std::uint64_t maxExpressionNodes{1'000'000};
  std::uint64_t maxDeclarationDepth{256};
  std::uint64_t maxTypeDepth{256};
  std::uint64_t maxAstNodes{1'000'000};
  std::uint64_t maxExpansionDepth{64};
  std::uint64_t maxSplices{10'000};
  bool operator==(const CheckBounds &) const = default;
};

inline constexpr std::array kCheckLimitRows{
    limitRow<&CheckBounds::maxInheritanceWork>(
        limit::kCheckMaxInheritanceWork, "visits",
        "inheritance-graph visits and copied interface entries"),
    limitRow<&CheckBounds::maxPurityWork>(
        limit::kCheckMaxPurityWork, "visits",
        "purity-propagation visits across passes"),
    limitRow<&CheckBounds::maxResolutionWork>(
        limit::kCheckMaxResolutionWork, "lookups",
        "symbol lookups, uncached scans and copied scope entries (checker and "
        "resolver)"),
    limitRow<&CheckBounds::maxExpressionDepth>(
        limit::kCheckMaxExpressionDepth, "levels",
        "expression nesting the checker and resolver accept", "",
        nativeDepthBounds(22528, CheckBounds{}.maxExpressionDepth)),
    limitRow<&CheckBounds::maxExpressionNodes>(
        limit::kCheckMaxExpressionNodes, "nodes",
        "expression nodes in one program"),
    limitRow<&CheckBounds::maxDeclarationDepth>(
        limit::kCheckMaxDeclarationDepth, "levels",
        "declaration nesting the checker and resolver accept", "",
        nativeDepthBounds(6144)),
    limitRow<&CheckBounds::maxTypeDepth>(limit::kCheckMaxTypeDepth, "levels",
                                         "type nesting the checker accepts", "",
                                         nativeDepthBounds(2048)),
    limitRow<&CheckBounds::maxAstNodes>(
        limit::kCheckMaxAstNodes, "nodes",
        "declaration, expression and type nodes in one program"),
    limitRow<&CheckBounds::maxExpansionDepth>(
        limit::kCheckMaxExpansionDepth, "levels",
        "nested code literals and splice levels in one compile", "",
        nativeDepthBounds(24576)),
    limitRow<&CheckBounds::maxSplices>(limit::kCheckMaxSplices, "splices",
                                       "substitutions in one compile"),
};

/// The scalar compiler's bounds (`ScalarCompilerLimits`).
struct CompileBounds {
  std::uint64_t maxNodes{65'536};
  std::uint64_t maxDepth{256};
  std::uint64_t staticFuel{100'000};
  bool operator==(const CompileBounds &) const = default;
};

inline constexpr std::array kCompileLimitRows{
    limitRow<&CompileBounds::maxNodes>(
        limit::kCompileMaxNodes, "nodes",
        "syntax nodes the scalar compiler lowers"),
    limitRow<&CompileBounds::maxDepth>(
        limit::kCompileMaxDepth, "levels",
        "syntax nesting the scalar compiler lowers", "",
        nativeDepthBounds(5120)),
    limitRow<&CompileBounds::staticFuel>(
        limit::kCompileStaticFuel, "VM steps",
        "VM steps one `static` operand may spend at compile time"),
};

/// Metaprogram entry hops, the in-language front end's two cycle budgets and
/// the image cache.
struct MetaBounds {
  std::uint64_t maxEntryChain{16};
  bool operator==(const MetaBounds &) const = default;
};
inline constexpr std::array kMetaLimitRows{
    limitRow<&MetaBounds::maxEntryChain>(
        "vagent.meta.max_entry_chain", "hops",
        "`+d.entry` hops resolving a metaprogram head (a miss, not a refusal, "
        "past it)"),
};

struct InlangBounds {
  std::uint64_t checkCycles{10'000'000};
  std::uint64_t emitCycles{10'000'000};
  bool operator==(const InlangBounds &) const = default;
};
inline constexpr std::array kInlangLimitRows{
    limitRow<&InlangBounds::checkCycles>(
        "vagent.inlang.check_cycles", "VM steps",
        "VM steps the in-language checker may spend per fragment"),
    limitRow<&InlangBounds::emitCycles>(
        "vagent.inlang.emit_cycles", "VM steps",
        "VM steps the in-language emitter may spend per fragment"),
};

struct ImageBounds {
  std::uint64_t cacheLimit{8};
  bool operator==(const ImageBounds &) const = default;
};
inline constexpr std::array kImageLimitRows{
    limitRow<&ImageBounds::cacheLimit>(
        "vagent.image.cache_limit", "folds",
        "image folds the spawner caches (a fold is a whole-store rebuild, so "
        "the cache counts entries, not bytes)"),
};

/// The smallest real above zero, and the largest below one: the inclusive ends
/// of a range that is open at 0 or at 1 (`validate()` states the open end).
inline constexpr double kAboveZero = std::numeric_limits<double>::denorm_min();
inline constexpr double kBelowOne =
    1.0 - std::numeric_limits<double>::epsilon() / 2.0;
/// The most a backoff or retry spacing may be set to, in milliseconds: the
/// 32-bit ceiling every millisecond row of the registry shares
/// (`mesh_limits.hpp`), about 49 days, so no spacing a user needs is refused.
inline constexpr std::int64_t kBackoffCeilingMs = 0xFFFF'FFFF;

/// The runtime front end's bounds (`vagent/runtime/`), the ones that were
/// constants in `agent_executor*.cpp`, `health_grants.hpp`, `parser.cpp` and
/// `program.cpp`. The local host's output-byte grant is not here: it is
/// `mesh.actor.max_grant_output_bytes`, which means the same thing.
struct RuntimeBounds {
  std::uint64_t parseMaxNesting{200};
  std::uint64_t maxHostEventRounds{8};
  std::int64_t maxTimerCatchUp{64};
  std::uint64_t maxTrackedFloors{4096};
  std::uint64_t maxMessageValueBytes{32'768};
  std::uint64_t maxCancelled{1024};
  std::uint64_t maxRebaseAnswers{64};
  std::uint64_t maxPendingDeviceReports{16};
  std::uint64_t maxPendingSettles{4096};
  std::uint64_t maxPeerBudgets{4096};
  std::uint64_t maxHealthGrants{16};
  std::uint64_t maxHealthGrantActions{4096};
  std::uint64_t maxHealthGrantLifetimeHours{24};
  std::uint64_t localMaxCells{std::uint64_t{1} << 22};
  std::uint64_t localMaxSolutions{std::uint64_t{1} << 12};
  std::uint64_t localMaxMailboxBytes{std::uint64_t{1} << 20};
  /// Settle rounds one turn may run (was `vagent.belief_event_depth`).
  std::uint64_t beliefEventDepth{16};
  /// VM steps granted to one `where` or await-guard condition (was
  /// `vagent.condition_fuel`).
  std::uint64_t conditionFuel{1000};
  /// Per-turn instruction budget the local host grants each agent (was
  /// `vagent.max_instructions`).
  std::uint64_t maxInstructions{10'000'000};
  /// How long `pauseAdmission` closes a door when given no ttl (was
  /// `vagent.admission_pause_ms`).
  std::int64_t admissionPauseMs{runtime::kDefaultAdmissionPauseMs};
  /// Milliseconds before a maintain intention is re-adopted after its
  /// restorer failed or was dropped. `maintainBackoffSeconds` says the same in
  /// seconds; the milliseconds win when they differ from the default.
  std::int64_t maintainBackoffMs{30'000};
  double maintainBackoffSeconds{30.0};
  /// Milliseconds between redeliveries of an unanswered send, and the same in
  /// seconds.
  std::int64_t sendRetryIntervalMs{1'000};
  double sendRetryIntervalSeconds{1.0};
  /// Fraction of a lease that elapses before renewal starts.
  double renewFraction{0.8};
  bool operator==(const RuntimeBounds &) const = default;
};

inline constexpr std::array kRuntimeLimitRows{
    limitRow<&RuntimeBounds::parseMaxNesting>(
        limit::kRuntimeParseMaxNesting, "levels",
        "syntax nesting the runtime parser accepts (bounds the native stack "
        "on hostile input)",
        "", nativeDepthBounds(2304)),
    limitRow<&RuntimeBounds::maxHostEventRounds>(
        "vagent.runtime.max_host_event_rounds", "rounds",
        "host-event rounds one turn drains before it yields"),
    limitRow<&RuntimeBounds::maxTimerCatchUp>(
        "vagent.runtime.max_timer_catch_up", "firings",
        "missed periodic firings one turn replays after a stall"),
    limitRow<&RuntimeBounds::maxTrackedFloors>(
        "vagent.runtime.max_tracked_floors", "floors",
        "per-source sequence floors an agent tracks"),
    limitRow<&RuntimeBounds::maxMessageValueBytes>(
        "vagent.runtime.max_message_value_bytes", "bytes",
        "one message value, encoded, a turn will send or accept"),
    limitRow<&RuntimeBounds::maxCancelled>(
        "vagent.runtime.max_cancelled", "correlations",
        "cancelled-send correlations remembered per agent"),
    limitRow<&RuntimeBounds::maxRebaseAnswers>(
        "vagent.runtime.max_rebase_answers", "answers",
        "clock-rebase answers kept per ingress"),
    limitRow<&RuntimeBounds::maxPendingDeviceReports>(
        "vagent.runtime.max_pending_device_reports", "reports",
        "device health reports in flight per agent"),
    limitRow<&RuntimeBounds::maxPendingSettles>(
        "vagent.runtime.max_pending_settles", "reports",
        "health reports waiting to settle per adapter"),
    limitRow<&RuntimeBounds::maxPeerBudgets>(
        "vagent.runtime.max_peer_budgets", "peers",
        "per-peer verify budgets the table holds before it refuses a new "
        "peer"),
    limitRow<&RuntimeBounds::maxHealthGrants>(
        "vagent.runtime.max_health_grants", "grants",
        "health grants one agent may hold"),
    limitRow<&RuntimeBounds::maxHealthGrantActions>(
        "vagent.runtime.max_health_grant_actions", "turns",
        "turns one health grant may cause"),
    limitRow<&RuntimeBounds::maxHealthGrantLifetimeHours>(
        "vagent.runtime.max_health_grant_lifetime_hours", "hours",
        "the longest life a health grant may ask for"),
    limitRow<&RuntimeBounds::localMaxCells>(
        "vagent.runtime.local_max_cells", "cells",
        "live-cell ceiling the local host grants an agent"),
    limitRow<&RuntimeBounds::localMaxSolutions>(
        "vagent.runtime.local_max_solutions", "solutions",
        "solutions one query may return to a locally hosted agent"),
    limitRow<&RuntimeBounds::localMaxMailboxBytes>(
        "vagent.runtime.local_max_mailbox_bytes", "bytes",
        "mailbox bytes the local host grants an agent"),
    limitRow<&RuntimeBounds::beliefEventDepth>(
        "vagent.runtime.belief_event_depth", "rounds",
        "settle rounds one turn may run before the turn fails; compiled into "
        "an agent when it is instantiated"),
    limitRow<&RuntimeBounds::conditionFuel>(
        "vagent.runtime.condition_fuel", "steps",
        "VM steps granted to each where or await-guard condition; compiled "
        "into an agent when it is instantiated"),
    limitRow<&RuntimeBounds::maxInstructions>(
        "vagent.runtime.max_instructions", "instructions",
        "per-turn instruction budget the local host grants each agent"),
    limitRow<&RuntimeBounds::admissionPauseMs>(
        "vagent.runtime.admission_pause_ms", "milliseconds",
        "how long pauseAdmission closes an actor's door when it is not given "
        "a ttl; the pause lapses by itself, so a forgotten one cannot close a "
        "source for ever",
        "",
        LimitBounds{.min = runtime::kMinAdmissionPauseMs,
                    .max = runtime::kMaxAdmissionPauseMs}),
    limitRow<&RuntimeBounds::maintainBackoffMs>(
        "vagent.maintain_backoff_ms", "milliseconds",
        "time before a maintain intention is re-adopted after its restorer "
        "failed or was dropped",
        "", LimitBounds{.min = 0, .max = kBackoffCeilingMs}),
    realRow<&RuntimeBounds::maintainBackoffSeconds>(
        "vagent.maintain_backoff", "seconds",
        "the same bound in seconds; the milliseconds row wins when it is not "
        "at its default",
        "", RealLimitBounds{.min = 0.0, .max = kBackoffCeilingMs / 1000.0}),
    limitRow<&RuntimeBounds::sendRetryIntervalMs>(
        "vagent.send_retry_interval_ms", "milliseconds",
        "time between redeliveries of an unanswered send", "",
        LimitBounds{.min = 0, .max = kBackoffCeilingMs}),
    realRow<&RuntimeBounds::sendRetryIntervalSeconds>(
        "vagent.send_retry_interval", "seconds",
        "the same bound in seconds; the milliseconds row wins when it is not "
        "at its default",
        "", RealLimitBounds{.min = 0.0, .max = kBackoffCeilingMs / 1000.0}),
    realRow<&RuntimeBounds::renewFraction>(
        "vagent.renew_fraction", "fraction",
        "share of a lease that elapses before renewal starts", "",
        RealLimitBounds{.min = kAboveZero, .max = kBelowOne}),
};

/// The cluster node's bounds (`vagent/cluster/`).
struct ClusterBounds {
  std::uint64_t maxMessageBytes{64ULL * 1024 * 1024};
  std::uint64_t egressBufferBytes{16ULL * 1024 * 1024};
  std::uint64_t turnsPerPoll{16};
  std::uint64_t casMaxBytes{10ULL * 1024 * 1024 * 1024};
  std::uint64_t maxPackageBytes{64ULL * 1024 * 1024};
  std::uint64_t maxPendingFetches{32};
  std::uint64_t maxPendingFetchesPerPeer{4};
  std::uint64_t fetchTimeoutMs{30'000};
  bool operator==(const ClusterBounds &) const = default;
};

inline constexpr std::array kClusterLimitRows{
    limitRow<&ClusterBounds::maxMessageBytes>(
        "vagent.cluster.max_message_bytes", "bytes",
        "one framed cluster message a peer may send"),
    limitRow<&ClusterBounds::egressBufferBytes>(
        "vagent.cluster.egress_buffer_bytes", "bytes",
        "bytes queued for one slow peer before the connection is dropped"),
    limitRow<&ClusterBounds::turnsPerPoll>(
        "vagent.cluster.turns_per_poll", "turns",
        "actor turns one cluster poll runs before it returns to the network"),
    limitRow<&ClusterBounds::casMaxBytes>(
        "vagent.cluster.cas_max_bytes", "bytes",
        "the package store's size before it evicts"),
    limitRow<&ClusterBounds::maxPackageBytes>(
        "vagent.cluster.max_package_bytes", "bytes",
        "one package a peer may serve"),
    limitRow<&ClusterBounds::maxPendingFetches>(
        "vagent.cluster.max_pending_fetches", "fetches",
        "package fetches in flight"),
    limitRow<&ClusterBounds::maxPendingFetchesPerPeer>(
        "vagent.cluster.max_pending_fetches_per_peer", "fetches",
        "package fetches in flight from one peer"),
    limitRow<&ClusterBounds::fetchTimeoutMs>(
        "vagent.cluster.fetch_timeout_ms", "milliseconds",
        "how long a package fetch waits for its peer"),
};

/// The epistemic admission, health, clock and ledger bounds: the integer
/// members of `runtime::EpistemicLimits`, which stays the typed view the
/// executor reads. Each row keeps the key it was documented under; the range
/// is the one `validate()` states, from the same constants, and `validate()`
/// keeps the relations between rows.
inline constexpr std::array kEpistemicLimitRows{
    limitRow<&runtime::EpistemicLimits::maxSources>(
        "vagent.epistemic.max_sources", "sources",
        "epistemic sources one agent admits"),
    limitRow<&runtime::EpistemicLimits::maxCandidates>(
        "vagent.epistemic.max_candidates", "candidates",
        "candidate values one epistemic key holds"),
    limitRow<&runtime::EpistemicLimits::maxScopeDepth>(
        "vagent.epistemic.scope_depth", "levels",
        "schema and value nesting a scoped query may admit"),
    limitRow<&runtime::EpistemicLimits::maxNestedScopes>(
        "vagent.epistemic.nested_scopes", "scopes",
        "scoped evaluations one actor may have open at once, nesting included"),
    limitRow<&runtime::EpistemicLimits::history>(
        "vagent.epistemic.history", "records",
        "records retained per (principal, key) support"),
    limitRow<&runtime::EpistemicLimits::dedup>(
        "vagent.epistemic.dedup", "entries",
        "(incarnation, event ID, digest) entries per source profile: the "
        "replay horizon for exact retries"),
    limitRow<&runtime::EpistemicLimits::keysPerSource>(
        "vagent.epistemic.keys_per_source", "keys",
        "keys one source principal may support on one predicate"),
    limitRow<&runtime::EpistemicLimits::ingressQueue>(
        "vagent.epistemic.ingress_queue", "observations",
        "checked observations queued for one actor"),
    limitRow<&runtime::EpistemicLimits::ingressQueuePerSource>(
        "vagent.epistemic.ingress_queue_per_source", "observations",
        "queued observations one source principal may hold (at most the "
        "queue)"),
    limitRow<&runtime::EpistemicLimits::outcomeLog>(
        "vagent.epistemic.outcome_log", "outcomes",
        "ingestion outcomes the host log keeps per source of an actor"),
    limitRow<&runtime::EpistemicLimits::cells>(
        "vagent.epistemic.cells", "cells",
        "maintained epistemic cell ceiling, kept below "
        "mesh.value.max_operations so a full budget still checkpoints"),
    limitRow<&runtime::EpistemicLimits::ingestPerWake>(
        "vagent.epistemic.ingest_per_wake", "turns",
        "ingestion turns one wake runs before the pump moves on to other "
        "actors"),
    limitRow<&runtime::EpistemicLimits::arenaSlots>(
        "vagent.epistemic.arena_slots", "slots",
        "the actor's arena slot allowance"),
    limitRow<&runtime::EpistemicLimits::healthHalfLife>(
        "vagent.epistemic.health_half_life", "events",
        "counted events over which a source's refusal fraction halves its "
        "memory",
        {},
        LimitBounds{.max = static_cast<std::int64_t>(
                        runtime::kMaxEpistemicHealthHalfLife)}),
    limitRow<&runtime::EpistemicLimits::suspectMinEvents>(
        "vagent.epistemic.suspect_min_events", "events",
        "estimator weight below which the suspect fraction does not decide"),
    limitRow<&runtime::EpistemicLimits::healthReplayRing>(
        "vagent.epistemic.health_replay_ring", "sequences",
        "counted refusal sequences kept per stream above its high-water mark "
        "(also the signed-ingress replay ring)",
        {},
        LimitBounds{.max = static_cast<std::int64_t>(
                        runtime::kMaxEpistemicHealthReplayRing)}),
    limitRow<&runtime::EpistemicLimits::healthSequenceGap>(
        "vagent.epistemic.health_sequence_gap", "sequences",
        "how far above its mark a dropped reading's sequence may sit and still "
        "be credited",
        {},
        LimitBounds{.max = static_cast<std::int64_t>(
                        runtime::kMaxEpistemicHealthSequenceGap)}),
    limitRow<&runtime::EpistemicLimits::healthPending>(
        "vagent.epistemic.health_pending", "actions",
        "health actions queued per actor", {},
        LimitBounds{.max = static_cast<std::int64_t>(
                        runtime::kMaxEpistemicHealthPending)}),
    limitRow<&runtime::EpistemicLimits::healthPendingPerGrant>(
        "vagent.epistemic.health_pending_per_grant", "actions",
        "health actions queued per grant on one actor (at most the actor cap)"),
    limitRow<&runtime::EpistemicLimits::controlPerWake>(
        "vagent.epistemic.control_per_wake", "turns",
        "control turns one wake may run before yielding to other actors", {},
        LimitBounds{.max = static_cast<std::int64_t>(
                        runtime::kMaxEpistemicControlPerWake)}),
    limitRow<&runtime::EpistemicLimits::healthReasons>(
        "vagent.epistemic.health_reasons", "reasons",
        "live reasons a profile keeps", {},
        LimitBounds{.min = static_cast<std::int64_t>(
                        runtime::kMinEpistemicHealthReasons),
                    .max = static_cast<std::int64_t>(
                        runtime::kMaxEpistemicHealthReasons)}),
    limitRow<&runtime::EpistemicLimits::healthActions>(
        "vagent.epistemic.health_actions", "entries",
        "audit entries a profile keeps", {},
        LimitBounds{.min = static_cast<std::int64_t>(
                        runtime::kMinEpistemicHealthActions),
                    .max = static_cast<std::int64_t>(
                        runtime::kMaxEpistemicHealthActions)}),
    limitRow<&runtime::EpistemicLimits::timeClassHalfLife>(
        "vagent.epistemic.time_class_half_life", "readings",
        "readings over which a source's time-class fraction halves its memory",
        {},
        LimitBounds{
            .min = static_cast<std::int64_t>(runtime::kMinTimeClassHalfLife),
            .max = static_cast<std::int64_t>(runtime::kMaxTimeClassHalfLife)}),
    limitRow<&runtime::EpistemicLimits::commonCauseSources>(
        "vagent.epistemic.common_cause_sources", "sources",
        "sources whose agreement means a shared cause", {},
        LimitBounds{
            .min = static_cast<std::int64_t>(runtime::kMinCommonCauseSources),
            .max = static_cast<std::int64_t>(runtime::kMaxCommonCauseSources)}),
    limitRow<&runtime::EpistemicLimits::commonCauseWindowMs>(
        "vagent.epistemic.common_cause_window_ms", "milliseconds",
        "the window the common-cause sources must fall in", {},
        LimitBounds{
            .min = static_cast<std::int64_t>(runtime::kMinCommonCauseWindowMs),
            .max =
                static_cast<std::int64_t>(runtime::kMaxCommonCauseWindowMs)}),
    limitRow<&runtime::EpistemicLimits::clockLineage>(
        "vagent.epistemic.clock_lineage", "segments",
        "segments the clock lineage keeps", {},
        LimitBounds{.min = static_cast<std::int64_t>(runtime::kMinClockLineage),
                    .max =
                        static_cast<std::int64_t>(runtime::kMaxClockLineage)}),
    limitRow<&runtime::EpistemicLimits::steadyDriftPpm>(
        "vagent.epistemic.steady_drift_ppm", "ppm",
        "the steady clock's drift bound, the allowance of the segment rule and "
        "of jump detection",
        {},
        LimitBounds{
            .min = static_cast<std::int64_t>(runtime::kMinSteadyDriftPpm),
            .max = static_cast<std::int64_t>(runtime::kMaxSteadyDriftPpm)}),
    limitRow<&runtime::EpistemicLimits::wallSyncUncertaintyMs>(
        "vagent.epistemic.wall_sync_uncertainty_ms", "milliseconds",
        "sigma of a wall anchor (the executor and the adapter read this one "
        "row)",
        {},
        LimitBounds{.min = static_cast<std::int64_t>(
                        runtime::kMinWallSyncUncertaintyMs),
                    .max = static_cast<std::int64_t>(
                        runtime::kMaxWallSyncUncertaintyMs)}),
    limitRow<&runtime::EpistemicLimits::heartbeatFloorMs>(
        "vagent.epistemic.heartbeat_floor_ms", "milliseconds",
        "the shortest heartbeat or lifetime a grant may state (the executor "
        "and the adapter read this one row)",
        {},
        LimitBounds{
            .min = static_cast<std::int64_t>(runtime::kMinHeartbeatFloorMs),
            .max = static_cast<std::int64_t>(runtime::kMaxHeartbeatFloorMs)}),
    limitRow<&runtime::EpistemicLimits::freezeMinReadings>(
        "vagent.epistemic.freeze_min_readings", "readings",
        "what a freeze check needs of a stream to evaluate it", {},
        LimitBounds{
            .min = static_cast<std::int64_t>(runtime::kMinFreezeMinReadings),
            .max = static_cast<std::int64_t>(runtime::kMaxFreezeMinReadings)}),
    limitRow<&runtime::EpistemicLimits::healthDeviceReasons>(
        "vagent.epistemic.health_device_reasons", "reasons",
        "per-origin reason cap for device reports", {},
        LimitBounds{.min = static_cast<std::int64_t>(
                        runtime::kMinEpistemicHealthDeviceReasons),
                    .max = static_cast<std::int64_t>(
                        runtime::kMaxEpistemicHealthDeviceReasons)}),
    limitRow<&runtime::EpistemicLimits::healthEvidenceReasons>(
        "vagent.epistemic.health_evidence_reasons", "reasons",
        "per-origin reason cap for evidence reports", {},
        LimitBounds{.min = static_cast<std::int64_t>(
                        runtime::kMinEpistemicHealthEvidenceReasons),
                    .max = static_cast<std::int64_t>(
                        runtime::kMaxEpistemicHealthEvidenceReasons)}),
    limitRow<&runtime::EpistemicLimits::reportIntervalMs>(
        "vagent.epistemic.report_interval_ms", "milliseconds",
        "minimum interval between committed sensor health reports per source "
        "(0 disables)",
        {},
        LimitBounds{.min = static_cast<std::int64_t>(
                        runtime::kMinEpistemicReportIntervalMs),
                    .max = static_cast<std::int64_t>(
                        runtime::kMaxEpistemicReportIntervalMs)}),
    limitRow<&runtime::EpistemicLimits::gateHalfLife>(
        "vagent.epistemic.gate_half_life", "events",
        "residual-gate fast estimator half-life", {},
        LimitBounds{.min = static_cast<std::int64_t>(
                        runtime::kMinEpistemicGateHalfLife),
                    .max = static_cast<std::int64_t>(
                        runtime::kMaxEpistemicGateHalfLife)}),
    limitRow<&runtime::EpistemicLimits::gateSuspectMinEvents>(
        "vagent.epistemic.gate_suspect_min_events", "events",
        "estimator weight below which the gate suspect fraction does not "
        "decide"),
    limitRow<&runtime::EpistemicLimits::gateFaultMinEvents>(
        "vagent.epistemic.gate_fault_min_events", "events",
        "estimator weight below which the gate fault fraction does not decide "
        "(at least the suspect weight)"),
    limitRow<&runtime::EpistemicLimits::gateSlowHalfLife>(
        "vagent.epistemic.gate_slow_half_life", "events",
        "residual-gate slow estimator half-life (at least 8 times the fast "
        "one)",
        {},
        LimitBounds{.max = static_cast<std::int64_t>(
                        runtime::kMaxEpistemicGateSlowHalfLife)}),
    limitRow<&runtime::EpistemicLimits::gateSlowMinEvents>(
        "vagent.epistemic.gate_slow_min_events", "events",
        "estimator weight below which the gate slow fraction does not decide"),
    limitRow<&runtime::EpistemicLimits::ledgerCap>(
        "vagent.epistemic.ledger_cap", "entries",
        "calibration ledger entries per source", {},
        LimitBounds{
            .min = static_cast<std::int64_t>(runtime::kMinEpistemicLedgerCap),
            .max = static_cast<std::int64_t>(runtime::kMaxEpistemicLedgerCap)}),
    limitRow<&runtime::EpistemicLimits::ledgerGlobalCap>(
        "vagent.epistemic.ledger_global_cap", "entries",
        "calibration ledger entries per actor (at least the per-source cap)",
        {},
        LimitBounds{.max = static_cast<std::int64_t>(
                        runtime::kMaxEpistemicLedgerGlobalCap)}),
    limitRow<&runtime::EpistemicLimits::tokenCap>(
        "vagent.epistemic.token_cap", "tokens",
        "verification tokens held per actor", {},
        LimitBounds{
            .min = static_cast<std::int64_t>(runtime::kMinEpistemicTokenCap),
            .max = static_cast<std::int64_t>(runtime::kMaxEpistemicTokenCap)}),
    limitRow<&runtime::EpistemicLimits::tokenRetentionTurns>(
        "vagent.epistemic.token_retention_turns", "turns",
        "turns a verification token is kept (at least the pending life plus "
        "the retransmit bound)",
        {},
        LimitBounds{.min = static_cast<std::int64_t>(
                        runtime::kMinEpistemicTokenRetentionTurns),
                    .max = static_cast<std::int64_t>(
                        runtime::kMaxEpistemicTokenRetentionTurns)}),
    limitRow<&runtime::EpistemicLimits::verifyPendingLifeTurns>(
        "vagent.epistemic.verify_pending_life_turns", "turns",
        "turns a pending verification lives", {},
        LimitBounds{.min = static_cast<std::int64_t>(
                        runtime::kMinEpistemicVerifyPendingLifeTurns),
                    .max = static_cast<std::int64_t>(
                        runtime::kMaxEpistemicVerifyPendingLifeTurns)}),
    limitRow<&runtime::EpistemicLimits::verifyRetransmitBoundTurns>(
        "vagent.epistemic.verify_retransmit_bound_turns", "turns",
        "turns a verification request may be retransmitted over", {},
        LimitBounds{.min = static_cast<std::int64_t>(
                        runtime::kMinEpistemicVerifyRetransmitBoundTurns),
                    .max = static_cast<std::int64_t>(
                        runtime::kMaxEpistemicVerifyRetransmitBoundTurns)}),
    realRow<&runtime::EpistemicLimits::suspectFraction>(
        "vagent.epistemic.suspect_fraction", "fraction",
        "share of recent events that must fail before a source is suspect", "",
        RealLimitBounds{.min = kAboveZero, .max = 1.0}),
    realRow<&runtime::EpistemicLimits::timeSuspectFraction>(
        "vagent.epistemic.time_suspect_fraction", "fraction",
        "share of recent clock readings that must fail before a time class is "
        "suspect",
        "",
        RealLimitBounds{.min = runtime::kMinTimeSuspectFraction,
                        .max = runtime::kMaxTimeSuspectFraction}),
    realRow<&runtime::EpistemicLimits::freezeMajority>(
        "vagent.epistemic.freeze_majority", "fraction",
        "share of sources that must agree before a freeze is declared", "",
        RealLimitBounds{.min = runtime::kMinFreezeMajority,
                        .max = runtime::kMaxFreezeMajority}),
    realRow<&runtime::EpistemicLimits::gateSuspectFraction>(
        "vagent.epistemic.gate_suspect_fraction", "fraction",
        "residual-gate failure share that makes a source suspect", "",
        RealLimitBounds{.min = kAboveZero, .max = 1.0}),
    realRow<&runtime::EpistemicLimits::gateFaultFraction>(
        "vagent.epistemic.gate_fault_fraction", "fraction",
        "residual-gate failure share that latches a source faulted; above the "
        "suspect fraction",
        "", RealLimitBounds{.min = kAboveZero, .max = 1.0}),
    realRow<&runtime::EpistemicLimits::gateSlowFraction>(
        "vagent.epistemic.gate_slow_fraction", "fraction",
        "slow residual-gate failure share that latches a source faulted; above "
        "the suspect fraction",
        "", RealLimitBounds{.min = kAboveZero, .max = 1.0}),
};

/// The signed-ingress and clock-mapping bounds the adapter reads
/// (`AdapterLimits`, `SignedIngressLimits`). `wallSyncUncertaintyMs`,
/// `heartbeatFloorMs` and the replay ring are `EpistemicLimits` rows the
/// adapter shares, not copies.
struct AdapterBounds {
  std::size_t signedMessageBytes{runtime::kDefaultSignedMessageBytes};
  std::size_t delegationCache{runtime::kDefaultDelegationCache};
  std::int64_t verifyPerPeer{runtime::kDefaultVerifyPerPeer};
  std::int64_t wallRollbackMs{runtime::kDefaultWallRollbackMs};
  std::int64_t incarnationStep{runtime::kDefaultIncarnationStep};
  std::int64_t clockDriftPpm{runtime::kDefaultClockDriftPpm};
  std::int64_t clockPairIntervalMs{runtime::kDefaultClockPairIntervalMs};
  std::int64_t clockPairTimeoutMs{runtime::kDefaultClockPairTimeoutMs};
  std::int64_t maxPathLatenessMs{runtime::kDefaultMaxPathLatenessMs};
  std::int64_t sequenceGapNote{runtime::kDefaultSequenceGapNote};
  double clockRepairFraction{runtime::kDefaultClockRepairFraction};
  bool operator==(const AdapterBounds &) const = default;
};

inline constexpr std::array kAdapterLimitRows{
    limitRow<&AdapterBounds::signedMessageBytes>(
        "vagent.epistemic.signed_message_bytes", "bytes",
        "signed observation bytes the verifier accepts", {},
        LimitBounds{
            .min = static_cast<std::int64_t>(runtime::kMinSignedMessageBytes),
            .max = static_cast<std::int64_t>(runtime::kMaxSignedMessageBytes)}),
    limitRow<&AdapterBounds::delegationCache>(
        "vagent.epistemic.delegation_cache", "chains",
        "validated delegation chains kept", {},
        LimitBounds{
            .min = static_cast<std::int64_t>(runtime::kMinDelegationCache),
            .max = static_cast<std::int64_t>(runtime::kMaxDelegationCache)}),
    limitRow<&AdapterBounds::verifyPerPeer>(
        "vagent.epistemic.verify_per_peer", "verifications",
        "verifications one peer may spend per window", {},
        LimitBounds{
            .min = static_cast<std::int64_t>(runtime::kMinVerifyPerPeer),
            .max = static_cast<std::int64_t>(runtime::kMaxVerifyPerPeer)}),
    limitRow<&AdapterBounds::wallRollbackMs>(
        "vagent.epistemic.wall_rollback_ms", "milliseconds",
        "wall-clock rollback tolerated before a mapping is refused", {},
        LimitBounds{
            .min = static_cast<std::int64_t>(runtime::kMinWallRollbackMs),
            .max = static_cast<std::int64_t>(runtime::kMaxWallRollbackMs)}),
    limitRow<&AdapterBounds::incarnationStep>(
        "vagent.epistemic.incarnation_step", "incarnations",
        "the step by which an unbound incarnation may advance", {},
        LimitBounds{
            .min = static_cast<std::int64_t>(runtime::kMinIncarnationStep),
            .max = static_cast<std::int64_t>(runtime::kMaxIncarnationStep)}),
    limitRow<&AdapterBounds::clockDriftPpm>(
        "vagent.epistemic.clock_drift_ppm", "ppm",
        "drift bound of a source clock mapping", {},
        LimitBounds{
            .min = static_cast<std::int64_t>(runtime::kMinClockDriftPpm),
            .max = static_cast<std::int64_t>(runtime::kMaxClockDriftPpm)}),
    limitRow<&AdapterBounds::clockPairIntervalMs>(
        "vagent.epistemic.clock_pair_interval_ms", "milliseconds",
        "interval between clock-pairing challenges", {},
        LimitBounds{
            .min = static_cast<std::int64_t>(runtime::kMinClockPairIntervalMs),
            .max =
                static_cast<std::int64_t>(runtime::kMaxClockPairIntervalMs)}),
    limitRow<&AdapterBounds::clockPairTimeoutMs>(
        "vagent.epistemic.clock_pair_timeout_ms", "milliseconds",
        "how long a clock-pairing challenge waits for its answer", {},
        LimitBounds{
            .min = static_cast<std::int64_t>(runtime::kMinClockPairTimeoutMs),
            .max = static_cast<std::int64_t>(runtime::kMaxClockPairTimeoutMs)}),
    limitRow<&AdapterBounds::maxPathLatenessMs>(
        "vagent.epistemic.max_path_lateness_ms", "milliseconds",
        "the latest an observation may arrive after its stamped time", {},
        LimitBounds{
            .min = static_cast<std::int64_t>(runtime::kMinMaxPathLatenessMs),
            .max = static_cast<std::int64_t>(runtime::kMaxMaxPathLatenessMs)}),
    limitRow<&AdapterBounds::sequenceGapNote>(
        "vagent.epistemic.sequence_gap_note", "sequences",
        "sequence gap above which the adapter notes a skip", {},
        LimitBounds{
            .min = static_cast<std::int64_t>(runtime::kMinSequenceGapNote),
            .max = static_cast<std::int64_t>(runtime::kMaxSequenceGapNote)}),
    realRow<&AdapterBounds::clockRepairFraction>(
        "vagent.epistemic.clock_repair_fraction", "fraction",
        "share of a clock's drift a repair step corrects", "",
        RealLimitBounds{.min = runtime::kMinClockRepairFraction,
                        .max = runtime::kMaxClockRepairFraction}),
};

/// Every vagent bound, grouped by subsystem. A later subsystem adds a member
/// here and one `add(...)` line in `limits.cpp`.
struct VagentLimits {
  ExecutorLimits executor{};
  ParseBounds parse{};
  CheckBounds check{};
  CompileBounds compile{};
  MetaBounds meta{};
  InlangBounds inlang{};
  ImageBounds image{};
  RuntimeBounds runtime{};
  ClusterBounds cluster{};
  runtime::EpistemicLimits epistemic{};
  AdapterBounds adapter{};
  bool operator==(const VagentLimits &) const = default;
};

/// The limits in force for the process: written by
/// `EngineLimits::applyLanguages` when a store or an override changes them,
/// read where a bound is checked.
[[nodiscard]] inline LimitSnapshot<VagentLimits> &vagentSnapshot() {
  static LimitSnapshot<VagentLimits> snapshot;
  return snapshot;
}
[[nodiscard]] inline std::shared_ptr<const VagentLimits> vagentLimits() {
  return vagentSnapshot().get();
}
using ScopedVagentLimits = ScopedLimitSnapshot<VagentLimits>;

} // namespace xanadu::vagent

#endif // COMMON_XANADU_VAGENT_VAGENT_LIMITS_HPP
