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
#include <cstdint>
#include <memory>
#include <string_view>

#include "common/xanadu/limit_row.hpp"
#include "common/xanadu/limit_snapshot.hpp"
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
  std::int64_t compactEvery{64};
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
        "turns between post-commit arena compactions", "0 turns compaction off",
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
                                     "syntax nesting the parser accepts"),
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
        "expression nesting the checker and resolver accept"),
    limitRow<&CheckBounds::maxExpressionNodes>(
        limit::kCheckMaxExpressionNodes, "nodes",
        "expression nodes in one program"),
    limitRow<&CheckBounds::maxDeclarationDepth>(
        limit::kCheckMaxDeclarationDepth, "levels",
        "declaration nesting the checker and resolver accept"),
    limitRow<&CheckBounds::maxTypeDepth>(limit::kCheckMaxTypeDepth, "levels",
                                         "type nesting the checker accepts"),
    limitRow<&CheckBounds::maxAstNodes>(
        limit::kCheckMaxAstNodes, "nodes",
        "declaration, expression and type nodes in one program"),
    limitRow<&CheckBounds::maxExpansionDepth>(
        limit::kCheckMaxExpansionDepth, "levels",
        "nested code literals and splice levels in one compile"),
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
        "syntax nesting the scalar compiler lowers"),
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
