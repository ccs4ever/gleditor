/**
 * @file mesh_limits_test.cpp
 * @brief The mesh rows of the limits registry (card L5): each seeded with the
 * constant it replaced, an edit applied through EngineLimits reaching code that
 * already runs, and a refusal that names its row as data.
 */
#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>

#include "common/xanadu/frontend_runner.hpp"
#include "common/xanadu/limits.hpp"
#include "common/xanadu/program_limits.hpp"
#include "common/xanadu/vortex/mesh_evaluator.hpp"
#include "common/xanadu/vortex/mesh_limits.hpp"

namespace zigzag::vortex::mesh {
namespace {

/// A mesh row as it stood before the registry: its key and the constant it
/// replaced. Written out here, not read from the registry, so a changed
/// default or a lost row fails.
struct Seeded {
  std::string_view key;
  std::int64_t fallback;
};

constexpr Seeded kMeshRows[]{
    {"mesh.actor.max_actors", 128},
    {"mesh.actor.max_mailbox_messages", 128},
    {"mesh.actor.max_remembered_messages", 4096},
    {"mesh.actor.max_outstanding_deliveries", 4096},
    {"mesh.actor.max_monitors", 4096},
    {"mesh.actor.max_grant_output_bytes", 32768},
    {"mesh.actor.heartbeat_interval_ms", 1000},
    {"mesh.actor.lease_ms", 60000},
    {"mesh.actor.max_heartbeat_samples", 64},
    {"mesh.host.max_requests", 128},
    {"mesh.host.max_commands", 128},
    {"mesh.host.max_workers_per_job", 16},
    {"mesh.host.max_inbound_jobs", 128},
    {"mesh.host.tick_ms", 10},
    {"mesh.host.retry_ms", 1000},
    {"mesh.host.lease_timeout_ms", 5000},
    {"mesh.host.heartbeat_interval_ms", 250},
    {"mesh.host.max_attempts", 3},
    {"mesh.host.worker_credits", 4},
    {"mesh.job.max_queued", 64},
    {"mesh.job.max_retained", 1024},
    {"mesh.job.max_program_bytes", 1'048'576},
    {"mesh.job.max_envelope_bytes", 16384},
    {"mesh.transport.metadata_timeout_ms", 60000},
    {"mesh.transport.max_actor_events", 256},
    {"mesh.transport.max_actor_bytes", 4'194'304},
    {"mesh.transport.max_peer_hints", 64},
    {"mesh.transport.max_dedupe_keys", 4096},
    {"mesh.transport.socket_hwm", 1024},
    {"mesh.transport.max_lane_queue", 256},
    {"mesh.transport.max_frames_per_poll", 64},
    {"mesh.syntax.max_bytes", 1'048'576},
    {"mesh.syntax.max_tokens", 512},
    {"mesh.syntax.max_nesting", 64},
    {"mesh.syntax.max_artifact_nesting", 16},
    {"mesh.result.max_vpl_enclosure", 64},
    {"mesh.result.max_prolog_nesting", 512},
    {"mesh.result.max_vlace_nesting", 512},
    {"mesh.syntax.max_dimension_name_bytes", 256},
    {"mesh.value.max_manifest_bytes", 4'194'304},
    {"mesh.value.max_payload_bytes", 67'108'864},
    {"mesh.value.max_operations", 65536},
    {"mesh.result.max_items", 100000},
    {"mesh.result.max_metadata_relations", 1'000'000},
    {"mesh.result.max_metadata_text_bytes", 16'777'216},
    {"mesh.checkpoint.max_continuation_bytes", 4'194'304},
    {"mesh.checkpoint.max_records", 4096},
    {"mesh.lens.request_timeout_ms", 500},
    {"mesh.lens.frontier_depth", 2},
    {"mesh.cli.max_config_bytes", 65536},
    {"mesh.cli.max_credential_bytes", 1'048'576},
    {"mesh.cli.max_run_seconds", 86400},
};

TEST(MeshLimitsTest, EveryMeshRowIsSeededWithTheConstantItReplaced) {
  EXPECT_EQ(std::size(kMeshRows), 52U);
  const xanadu::EngineLimits defaults;
  for (const auto &[key, fallback] : kMeshRows) {
    const auto found = xanadu::findLimit(key);
    ASSERT_TRUE(found) << key;
    const auto &row = found->get();
    EXPECT_EQ(row.fallback, fallback) << key;
    EXPECT_EQ(defaults.value(key), std::optional{fallback}) << key;
    EXPECT_GE(row.fallback, row.min) << key;
    EXPECT_LE(row.fallback, row.max) << key;
    EXPECT_TRUE(row.notes.starts_with("Role: ")) << key;
    EXPECT_NE(row.notes.find("(unit: "), std::string::npos) << key;
    EXPECT_FALSE(row.unit.empty()) << key;
  }
  const auto meshRows =
      std::ranges::count_if(xanadu::limitRegistry(), [](const auto &entry) {
        return entry.key.starts_with("mesh.");
      });
  EXPECT_EQ(meshRows, static_cast<std::ptrdiff_t>(std::size(kMeshRows)));
}

TEST(MeshLimitsTest, TheCompiledDefaultsAreTheSeededDefaults) {
  EXPECT_EQ(meshDefaults(), MeshLimits{});
  EXPECT_EQ(meshDefaults().syntax.artifactNodes,
            RuntimeLimits{}.meshMaxArtifactNodes);
}

TEST(MeshLimitsTest, AnEditedValueIsRefusedOutOfRange) {
  xanadu::EngineLimits limits;
  EXPECT_FALSE(limits.set("mesh.actor.max_actors", 0));
  EXPECT_FALSE(limits.set("mesh.syntax.max_artifact_nesting", 2049));
  EXPECT_TRUE(limits.set("mesh.actor.max_actors", 3));
  EXPECT_EQ(limits.value("mesh.actor.max_actors"),
            std::optional<std::int64_t>{3});
}

TEST(MeshLimitsTest, ApplyingAnEditReplacesTheLiveSnapshot) {
  const ScopedMeshLimits restore{meshDefaults()};
  const auto before = meshLimits();
  xanadu::EngineLimits limits;
  ASSERT_TRUE(limits.set("mesh.value.max_manifest_bytes", 777));
  limits.applyMesh();
  EXPECT_EQ(meshLimits()->value.manifestBytes, 777U);
  EXPECT_EQ(before->value.manifestBytes, 4'194'304U)
      << "a snapshot already taken is not changed under its reader";
}

TEST(MeshLimitsTest, TheSourceByteLimitBitesAtTheEditedValueAndNamesItsRow) {
  constexpr EvaluationBudget budget{1'000'000, 100'000, 100, 1'000'000};
  EXPECT_TRUE(
      xanadu::frontend_runner::evaluate(Frontend::Vpl, "1 + 2", budget));
  auto edited         = meshDefaults();
  edited.syntax.bytes = 3;
  const ScopedMeshLimits scope{edited};
  const auto refused =
      xanadu::frontend_runner::evaluate(Frontend::Vpl, "1 + 2", budget);
  ASSERT_FALSE(refused);
  EXPECT_EQ(refused.error().limit, limit::syntaxMaxBytes);
  // The one printing path every limit stop shares names the row and its value.
  xanadu::EngineLimits inForce;
  inForce.mesh       = *meshLimits();
  const auto printed = xanadu::namingTheRow(
      refused.error(), std::optional<std::string_view>{refused.error().limit},
      inForce);
  EXPECT_NE(printed.find("(mesh.syntax.max_bytes = 3; raise it with --limit"),
            std::string::npos)
      << printed;
}

TEST(MeshLimitsTest, AGrantsBudgetIsNotASettingAndIsNeverNamedAsOne) {
  // The cycle budget here comes from the signed grant, not from a row: the
  // stop must carry no key, and printing it must not tell the user to raise
  // `vortex.run.max_cycles` or any other setting.
  constexpr EvaluationBudget grant{50'000, 100'000, 100, 1'000'000};
  const auto stopped = xanadu::frontend_runner::evaluate(
      Frontend::Vlace, "loop x = loop x ; loop 0", grant);
  ASSERT_FALSE(stopped);
  EXPECT_TRUE(stopped.error().limit.empty()) << stopped.error().limit;
  const xanadu::EngineLimits inForce;
  const auto printed = xanadu::namingTheRow(
      stopped.error(),
      stopped.error().limit.empty()
          ? std::nullopt
          : std::optional<std::string_view>{stopped.error().limit},
      inForce);
  EXPECT_EQ(printed, std::string{stopped.error()});
  EXPECT_EQ(printed.find("raise it with"), std::string::npos) << printed;
  EXPECT_EQ(printed.find("vortex.run.max_cycles"), std::string::npos)
      << printed;
}

TEST(MeshLimitsTest, TheTokenLimitNamesItsRow) {
  constexpr EvaluationBudget budget{1'000'000, 100'000, 100, 1'000'000};
  auto edited          = meshDefaults();
  edited.syntax.tokens = 2;
  const ScopedMeshLimits scope{edited};
  const auto refused =
      xanadu::frontend_runner::evaluate(Frontend::Vpl, "1 + 2 + 3 + 4", budget);
  ASSERT_FALSE(refused);
  EXPECT_EQ(refused.error().limit, limit::syntaxMaxTokens);
}

} // namespace
} // namespace zigzag::vortex::mesh
