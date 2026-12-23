/**
 * @file vagent_limits_test.cpp
 * @brief Card L3 of design/projects/limits-as-settings.md, the vagent half:
 * the executor, parser, checker, compiler and image bounds are
 * `system://settings` rows; each is seeded with the value it had as a
 * constant, bites when edited, reaches the front ends through the live
 * snapshot, and a limit stop carries its row's key as data.
 */
#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <sstream>
#include <string>
#include <string_view>

#include "common/xanadu/limits.hpp"
#include "common/xanadu/program_limits.hpp"
#include "common/xanadu/store.hpp"
#include "common/xanadu/system_docs.hpp"
#include "common/xanadu/vagent/frontend.hpp"
#include "common/xanadu/vagent/parser.hpp"
#include "common/xanadu/vagent/runtime/agent_executor.hpp"
#include "common/xanadu/vagent/runtime/parser.hpp"
#include "common/xanadu/vagent/runtime/program.hpp"
#include "common/xanadu/vagent/vagent_limits.hpp"

namespace {

using testing::HasSubstr;

struct Seeded {
  std::string_view key;
  std::int64_t value;
};

/// The values the bounds had as constants, written out here so a changed
/// default or a lost row fails.
constexpr Seeded kSeeded[]{
    {"vagent.parse.max_tokens", 1'000'000},
    {"vagent.parse.max_depth", 256},
    {"vagent.check.max_inheritance_work", 1'000'000},
    {"vagent.check.max_purity_work", 1'000'000},
    {"vagent.check.max_resolution_work", 1'000'000},
    {"vagent.check.max_expression_depth", 256},
    {"vagent.check.max_expression_nodes", 1'000'000},
    {"vagent.check.max_declaration_depth", 256},
    {"vagent.check.max_type_depth", 256},
    {"vagent.check.max_ast_nodes", 1'000'000},
    {"vagent.check.max_expansion_depth", 64},
    {"vagent.check.max_splices", 10'000},
    {"vagent.compile.max_nodes", 65'536},
    {"vagent.compile.max_depth", 256},
    {"vagent.compile.static_fuel", 100'000},
    {"vagent.meta.max_entry_chain", 16},
    {"vagent.inlang.check_cycles", 10'000'000},
    {"vagent.inlang.emit_cycles", 10'000'000},
    {"vagent.image.cache_limit", 8},
    {"vagent.runtime.parse_max_nesting", 200},
    {"vagent.runtime.max_host_event_rounds", 8},
    {"vagent.runtime.max_timer_catch_up", 64},
    {"vagent.runtime.max_tracked_floors", 4096},
    {"vagent.runtime.max_message_value_bytes", 32768},
    {"vagent.runtime.max_cancelled", 1024},
    {"vagent.runtime.max_rebase_answers", 64},
    {"vagent.runtime.max_pending_device_reports", 16},
    {"vagent.runtime.max_pending_settles", 4096},
    {"vagent.runtime.max_peer_budgets", 4096},
    {"vagent.runtime.max_health_grants", 16},
    {"vagent.runtime.max_health_grant_actions", 4096},
    {"vagent.runtime.max_health_grant_lifetime_hours", 24},
    {"vagent.runtime.local_max_cells", 1 << 22},
    {"vagent.runtime.local_max_solutions", 1 << 12},
    {"vagent.runtime.local_max_mailbox_bytes", 1 << 20},
    {"vagent.runtime.belief_event_depth", 16},
    {"vagent.runtime.condition_fuel", 1000},
    {"vagent.runtime.max_instructions", 10'000'000},
    {"vagent.runtime.admission_pause_ms", 30'000},
    {"vagent.maintain_backoff_ms", 30'000},
    {"vagent.send_retry_interval_ms", 1'000},
    {"vagent.cluster.max_message_bytes", 64LL * 1024 * 1024},
    {"vagent.cluster.egress_buffer_bytes", 16LL * 1024 * 1024},
    {"vagent.cluster.turns_per_poll", 16},
    {"vagent.cluster.cas_max_bytes", 10LL * 1024 * 1024 * 1024},
    {"vagent.cluster.max_package_bytes", 64LL * 1024 * 1024},
    {"vagent.cluster.max_pending_fetches", 32},
    {"vagent.cluster.max_pending_fetches_per_peer", 4},
    {"vagent.cluster.fetch_timeout_ms", 30'000},
    {"vagent.epistemic.max_sources", 128},
    {"vagent.epistemic.max_candidates", 1024},
    {"vagent.epistemic.scope_depth", 32},
    {"vagent.epistemic.nested_scopes", 8},
    {"vagent.epistemic.history", 4},
    {"vagent.epistemic.dedup", 16},
    {"vagent.epistemic.keys_per_source", 4},
    {"vagent.epistemic.ingress_queue", 64},
    {"vagent.epistemic.ingress_queue_per_source", 8},
    {"vagent.epistemic.outcome_log", 64},
    {"vagent.epistemic.cells", 24576},
    {"vagent.epistemic.ingest_per_wake", 4},
    {"vagent.epistemic.arena_slots", std::int64_t{1} << 30},
    {"vagent.epistemic.health_half_life", 32},
    {"vagent.epistemic.suspect_min_events", 8},
    {"vagent.epistemic.health_replay_ring", 8},
    {"vagent.epistemic.health_sequence_gap", 1024},
    {"vagent.epistemic.health_pending", 16},
    {"vagent.epistemic.health_pending_per_grant", 2},
    {"vagent.epistemic.control_per_wake", 32},
    {"vagent.epistemic.health_reasons", 3},
    {"vagent.epistemic.health_actions", 4},
    {"vagent.epistemic.time_class_half_life", 32},
    {"vagent.epistemic.common_cause_sources", 3},
    {"vagent.epistemic.common_cause_window_ms", 10000},
    {"vagent.epistemic.clock_lineage", 8},
    {"vagent.epistemic.steady_drift_ppm", 200},
    {"vagent.epistemic.wall_sync_uncertainty_ms", 100},
    {"vagent.epistemic.heartbeat_floor_ms", 100},
    {"vagent.epistemic.freeze_min_readings", 4},
    {"vagent.epistemic.health_device_reasons", 1},
    {"vagent.epistemic.health_evidence_reasons", 3},
    {"vagent.epistemic.report_interval_ms", 1000},
    {"vagent.epistemic.gate_half_life", 64},
    {"vagent.epistemic.gate_suspect_min_events", 16},
    {"vagent.epistemic.gate_fault_min_events", 48},
    {"vagent.epistemic.gate_slow_half_life", 4096},
    {"vagent.epistemic.gate_slow_min_events", 2048},
    {"vagent.epistemic.ledger_cap", 64},
    {"vagent.epistemic.ledger_global_cap", 256},
    {"vagent.epistemic.token_cap", 32},
    {"vagent.epistemic.token_retention_turns", 256},
    {"vagent.epistemic.verify_pending_life_turns", 128},
    {"vagent.epistemic.verify_retransmit_bound_turns", 64},
    {"vagent.epistemic.signed_message_bytes", 4096},
    {"vagent.epistemic.delegation_cache", 256},
    {"vagent.epistemic.verify_per_peer", 500},
    {"vagent.epistemic.wall_rollback_ms", 1000},
    {"vagent.epistemic.incarnation_step", 1024},
    {"vagent.epistemic.clock_drift_ppm", 100},
    {"vagent.epistemic.clock_pair_interval_ms", 1000},
    {"vagent.epistemic.clock_pair_timeout_ms", 2000},
    {"vagent.epistemic.max_path_lateness_ms", 5000},
    {"vagent.epistemic.sequence_gap_note", 64},
};

TEST(VagentLimitsTest, EveryRowIsSeededWithItsOldDefaultAndNamesItsRole) {
  for (const auto &[key, value] : kSeeded) {
    const auto row = xanadu::findLimit(key);
    ASSERT_TRUE(row) << key << " is not a registry row";
    EXPECT_EQ(row->get().fallback, value) << key;
    EXPECT_THAT(row->get().notes, HasSubstr("Role: ")) << key;
    EXPECT_THAT(row->get().notes, HasSubstr("(unit: ")) << key;
    EXPECT_EQ(xanadu::EngineLimits{}.value(key), value) << key;
  }
}

TEST(VagentLimitsTest, AnEditedRowReachesAFreshParserThroughTheLiveSnapshot) {
  const xanadu::vagent::ScopedVagentLimits restore{
      xanadu::vagent::vagentSnapshot(), *xanadu::vagent::vagentLimits()};
  auto limits = xanadu::EngineLimits{};
  ASSERT_TRUE(limits.set("vagent.parse.max_depth", 12));
  limits.applyLanguages();
  EXPECT_EQ(xanadu::vagent::ParseLimits{}.maxDepth, 12U);
  std::string nested(30, '(');
  nested += '1';
  nested += std::string(30, ')');
  const auto stopped = xanadu::vagent::Parser(nested).parseExpression();
  ASSERT_FALSE(stopped);
  EXPECT_EQ(stopped.error().limitKey, "vagent.parse.max_depth");
}

TEST(VagentLimitsTest, TheTokenRowBitesAndTheStopNamesIt) {
  const xanadu::vagent::ScopedVagentLimits restore{
      xanadu::vagent::vagentSnapshot(), *xanadu::vagent::vagentLimits()};
  auto limits = xanadu::EngineLimits{};
  ASSERT_TRUE(limits.set("vagent.parse.max_tokens", 2));
  limits.applyLanguages();
  const auto stopped = xanadu::vagent::Parser("event E").parseProgram();
  ASSERT_FALSE(stopped);
  EXPECT_EQ(stopped.error().limitKey, "vagent.parse.max_tokens");
}

TEST(VagentLimitsTest, TheCheckerRowBitesThroughThePipelineAndNamesItsRow) {
  const xanadu::vagent::ScopedVagentLimits restore{
      xanadu::vagent::vagentSnapshot(), *xanadu::vagent::vagentLimits()};
  constexpr std::string_view kSource =
      "module demo\nevent Tick\nagent A { on Tick { } }";
  ASSERT_TRUE(xanadu::vagent::compile(kSource));
  auto limits = xanadu::EngineLimits{};
  ASSERT_TRUE(limits.set("vagent.check.max_ast_nodes", 2));
  limits.applyLanguages();
  const auto stopped = xanadu::vagent::compile(kSource);
  ASSERT_FALSE(stopped);
  ASSERT_FALSE(stopped.error().empty());
  EXPECT_EQ(stopped.error().front().limitKey, "vagent.check.max_ast_nodes");
  // The program tells the author which row to raise, from the key alone.
  EXPECT_THAT(xanadu::namingTheRow(
                  xanadu::vagent::formatDiagnostic(stopped.error().front()),
                  stopped.error().front().limitKey, limits),
              HasSubstr("vagent.check.max_ast_nodes = 2"));
}

TEST(VagentLimitsTest, TheResolverSharesTheCheckerRowsRatherThanKeepingItsOwn) {
  const xanadu::vagent::ScopedVagentLimits restore{
      xanadu::vagent::vagentSnapshot(), *xanadu::vagent::vagentLimits()};
  auto limits = xanadu::EngineLimits{};
  ASSERT_TRUE(limits.set("vagent.check.max_resolution_work", 7));
  ASSERT_TRUE(limits.set("vagent.check.max_expression_depth", 9));
  limits.applyLanguages();
  const xanadu::vagent::ResolveLimits resolve;
  const xanadu::vagent::CheckLimits check;
  EXPECT_EQ(resolve.maxResolutionWork, 7U);
  EXPECT_EQ(check.maxResolutionWork, 7U);
  EXPECT_EQ(resolve.maxExpressionDepth, 9U);
  EXPECT_EQ(check.maxExpressionDepth, 9U);
}

TEST(VagentLimitsTest, TheRuntimeParserReadsItsNestingRowAndNamesIt) {
  const xanadu::vagent::ScopedVagentLimits restore{
      xanadu::vagent::vagentSnapshot(), *xanadu::vagent::vagentLimits()};
  const std::string deep = std::string(50, '(') + "1" + std::string(50, ')');
  // 200 levels by default: 50 parses.
  EXPECT_TRUE(
      xanadu::vagent::runtime::Parser(deep).parseExpression().has_value());
  auto limits = xanadu::EngineLimits{};
  ASSERT_TRUE(limits.set("vagent.runtime.parse_max_nesting", 10));
  limits.applyLanguages();
  const auto stopped = xanadu::vagent::runtime::Parser(deep).parseExpression();
  ASSERT_FALSE(stopped.has_value());
  EXPECT_EQ(stopped.error().code,
            xanadu::vagent::runtime::ParseErrorCode::NestingTooDeep);
  EXPECT_EQ(stopped.error().limitKey, "vagent.runtime.parse_max_nesting");
}

TEST(VagentLimitsTest, TheLocalHostAsksForTheMeshRowItIsBoundedBy) {
  EXPECT_FALSE(xanadu::findLimit("vagent.runtime.local_max_output_bytes"));
  EXPECT_TRUE(xanadu::findLimit("mesh.actor.max_grant_output_bytes"));
}

TEST(VagentLimitsTest, TheExecutorRowsAreOneSharedSetForBothFrontEnds) {
  // The runtime front end reads ready_per_message, compact_every and
  // send_retries by these keys; the original executor reads the snapshot.
  EXPECT_EQ(xanadu::settings::kVagentReadyPerMessage,
            xanadu::vagent::limit::kExecutorReadyPerMessage);
  EXPECT_EQ(xanadu::settings::kVagentCompactEvery,
            xanadu::vagent::limit::kExecutorCompactEvery);
  EXPECT_EQ(xanadu::settings::kVagentSendRetries,
            "vagent.executor.send_retries");
  EXPECT_FALSE(xanadu::findLimit("vagent.compact_every"));
  EXPECT_FALSE(xanadu::findLimit("vagent.journal_size"));
}

// -- the epistemic rows -------------------------------------------------------

TEST(VagentLimitsTest,
     AnEpistemicRowIsOverriddenByLimitAndReachesTheTypedView) {
  xanadu::LimitOptions options;
  options.noSettings = true;
  options.overrides  = {"vagent.epistemic.ingress_queue=128"};
  std::ostringstream diagnostics;
  const auto opened = xanadu::ProgramLimits::open(options, diagnostics);
  ASSERT_TRUE(opened) << opened.error();
  EXPECT_EQ(opened->get().vagent.epistemic.ingressQueue, 128U);
  EXPECT_TRUE(opened->get().vagent.epistemic.validate());
  // `--show-limits` lists it with its source.
  EXPECT_THAT(opened->table(), HasSubstr("vagent.epistemic.ingress_queue"));
}

TEST(VagentLimitsTest, AnEpistemicRowOutsideItsRangeIsRefusedByName) {
  xanadu::LimitOptions options;
  options.noSettings = true;
  options.overrides  = {"vagent.epistemic.health_half_life=0"};
  std::ostringstream diagnostics;
  const auto opened = xanadu::ProgramLimits::open(options, diagnostics);
  ASSERT_FALSE(opened);
  EXPECT_THAT(opened.error(), HasSubstr("vagent.epistemic.health_half_life"));
}

TEST(VagentLimitsTest, AnInvalidEpistemicCombinationIsStillRefusedNamingARow) {
  xanadu::LimitOptions options;
  options.noSettings = true;
  // Each is in range alone; a queue per source above the queue is not.
  options.overrides = {"vagent.epistemic.ingress_queue_per_source=100",
                       "vagent.epistemic.ingress_queue=64"};
  std::ostringstream diagnostics;
  const auto opened = xanadu::ProgramLimits::open(options, diagnostics);
  ASSERT_FALSE(opened);
  EXPECT_THAT(opened.error(),
              HasSubstr("vagent.epistemic.ingress_queue_per_source"));
  EXPECT_THAT(opened.error(), HasSubstr("do not fit together"));
}

TEST(VagentLimitsTest, TheAdapterAndTheExecutorShareTheEpistemicRows) {
  auto limits = xanadu::EngineLimits{};
  ASSERT_TRUE(limits.set("vagent.epistemic.heartbeat_floor_ms", 250));
  EXPECT_EQ(limits.vagent.epistemic.heartbeatFloorMs, 250);
  // The adapter has no row of its own for it.
  EXPECT_FALSE(xanadu::findLimit("vagent.adapter.heartbeat_floor_ms"));
  EXPECT_TRUE(xanadu::findLimit("vagent.epistemic.signed_message_bytes"));
}

} // namespace

TEST(VagentLimitsTest, TheFourMovedRuntimeSettingsAreRowsTheLoaderReads) {
  xanadu::Store store;
  store.setSystem(true);
  xanadu::initializeSystemStore(store, xanadu::SystemDocKind::Settings);
  auto v = store.primaryCurrentVersion();
  v      = xanadu::setSetting(store, v, "vagent.runtime.belief_event_depth",
                              std::int64_t{32});
  v      = xanadu::setSetting(store, v, "vagent.runtime.condition_fuel",
                              std::int64_t{5000});
  v      = xanadu::setSetting(store, v, "vagent.runtime.max_instructions",
                              std::int64_t{25'000'000});
  v      = xanadu::setSetting(store, v, "vagent.runtime.admission_pause_ms",
                              std::int64_t{5000});
  store.repointCurrentVersion(v);
  const auto settings =
      xanadu::vagent::runtime::AgentSettings::fromStore(store);
  EXPECT_EQ(settings.beliefEventDepth, 32U);
  EXPECT_EQ(settings.conditionFuel, 5000U);
  EXPECT_EQ(settings.admissionPause, std::chrono::milliseconds(5000));
  EXPECT_EQ(xanadu::vagent::runtime::LocalHost::Options::fromStore(store)
                .maxInstructions,
            25'000'000U);
  // The three that duplicated mesh rows are gone, not renamed.
  const auto specs =
      xanadu::defaultSettingSpecs(xanadu::SystemDocKind::Settings);
  for (const auto *gone :
       {"vagent.max_actors", "vagent.max_mailbox", "vagent.max_deliveries"})
    EXPECT_EQ(std::ranges::count(specs, std::string{gone},
                                 &xanadu::SettingSpec::name),
              0)
        << gone;
}
