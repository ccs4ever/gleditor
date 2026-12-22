#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

#include "common/xanadu/vagent/runtime/agent_executor.hpp"
#include "common/xanadu/vagent/runtime/epistemic_abi_policy.hpp"
#include "common/xanadu/vagent/runtime/epistemic_limits.hpp"
#include "common/xanadu/vagent/runtime/epistemic_policy.hpp"
#include "common/xanadu/vagent/runtime/program.hpp"
#include "common/xanadu/vagent/runtime/runtime_abi.hpp"

namespace {
using namespace xanadu::vagent::runtime;

TEST(VagentEpistemicAbi, DimensionsAreIdempotentAndDistinct) {
  zigzag::ArenaManifold arena;
  const auto first  = registerDimensions(arena);
  const auto size   = arena.cellCount();
  const auto second = registerDimensions(arena);
  EXPECT_EQ(first.trust, second.trust);
  EXPECT_EQ(first.epistemic, second.epistemic);
  EXPECT_NE(first.trust, first.epistemic);
  EXPECT_EQ(arena.cellCount(), size);
  EXPECT_EQ(arena.textOf(first.trust), "d.trust");
  EXPECT_EQ(arena.textOf(first.epistemic), "d.epistemic");
  EXPECT_EQ(
      std::ranges::count(kAgentDimensionNames, std::string_view{"d.trust"}), 1);
  EXPECT_EQ(
      std::ranges::count(kAgentDimensionNames, std::string_view{"d.epistemic"}),
      1);
  EXPECT_FALSE(arena.linked(first.trust, first.epistemic, false));
}

TEST(VagentEpistemicAbi, InvalidHostLimitsAreRefusedBeforeActorCreation) {
  AgentSettings settings;
  settings.epistemic.maxSources = 0;
  EXPECT_THROW((void)AgentExecutor::runtimeOptions(settings),
               std::invalid_argument);
  settings.epistemic.maxSources    = 1;
  settings.epistemic.maxCandidates = 0;
  EXPECT_THROW((void)AgentExecutor::runtimeOptions(settings),
               std::invalid_argument);
  settings.epistemic.maxCandidates = 1;
  EXPECT_NO_THROW((void)AgentExecutor::runtimeOptions(settings));
}

TEST(VagentEpistemicAbi, ResourceSettingsRejectInvalidSignedValues) {
  const auto defaults = checkedEpistemicLimits(kDefaultEpistemicMaxSources,
                                               kDefaultEpistemicMaxCandidates);
  ASSERT_TRUE(defaults);
  EXPECT_TRUE(defaults->validate());
  EXPECT_EQ(defaults->maxSources, 128U);
  EXPECT_EQ(defaults->maxCandidates, 1024U);
  for (const auto value : {std::int64_t{0}, std::int64_t{-1},
                           std::numeric_limits<std::int64_t>::min()}) {
    EXPECT_EQ(checkedEpistemicLimits(value, 1).error(),
              EpistemicLimitError::InvalidSources);
    EXPECT_EQ(checkedEpistemicLimits(1, value).error(),
              EpistemicLimitError::InvalidCandidates);
  }
  EXPECT_TRUE(checkedEpistemicLimits(1, 1));
  EXPECT_TRUE(checkedEpistemicLimits(10000, 100000));
  EXPECT_EQ((EpistemicLimits{0, 1}.validate().error()),
            EpistemicLimitError::InvalidSources);
  EXPECT_EQ((EpistemicLimits{1, 0}.validate().error()),
            EpistemicLimitError::InvalidCandidates);
}
TEST(VagentEpistemicAbi, HealthSettingsAreValidatedByName) {
  const EpistemicLimits defaults;
  EXPECT_EQ(defaults.healthHalfLife, 32);
  EXPECT_DOUBLE_EQ(defaults.suspectFraction, 0.25);
  EXPECT_EQ(defaults.suspectMinEvents, 8);
  EXPECT_EQ(defaults.healthReplayRing, 8);
  EXPECT_EQ(defaults.healthSequenceGap, 1024);
  const auto refused = [](auto change) {
    EpistemicLimits limits;
    change(limits);
    return limits.validate();
  };
  EXPECT_EQ(refused([](auto &l) { l.healthHalfLife = 0; }).error(),
            EpistemicLimitError::InvalidHealthHalfLife);
  EXPECT_EQ(refused([](auto &l) { l.healthHalfLife = 1'000'001; }).error(),
            EpistemicLimitError::InvalidHealthHalfLife);
  EXPECT_TRUE(refused([](auto &l) { l.healthHalfLife = 1'000'000; }));
  for (const double bad : {0.0, -0.1, 1.0001, std::nan(""),
                           std::numeric_limits<double>::infinity()})
    EXPECT_EQ(refused([&](auto &l) { l.suspectFraction = bad; }).error(),
              EpistemicLimitError::InvalidSuspectFraction)
        << bad;
  EXPECT_TRUE(refused([](auto &l) { l.suspectFraction = 1.0; }));
  // floor(0.9 / (1 - b)) is 42 at H = 32.
  EXPECT_TRUE(refused([](auto &l) { l.suspectMinEvents = 42; }));
  EXPECT_EQ(refused([](auto &l) { l.suspectMinEvents = 43; }).error(),
            EpistemicLimitError::InvalidSuspectMinEvents);
  EXPECT_EQ(refused([](auto &l) { l.suspectMinEvents = 0; }).error(),
            EpistemicLimitError::InvalidSuspectMinEvents);
  EXPECT_EQ(refused([](auto &l) { l.healthReplayRing = 0; }).error(),
            EpistemicLimitError::InvalidHealthReplayRing);
  EXPECT_EQ(refused([](auto &l) { l.healthReplayRing = 4097; }).error(),
            EpistemicLimitError::InvalidHealthReplayRing);
  EXPECT_EQ(refused([](auto &l) { l.healthSequenceGap = 0; }).error(),
            EpistemicLimitError::InvalidHealthSequenceGap);
  EXPECT_EQ(refused([](auto &l) {
              l.healthSequenceGap = std::int64_t{1} << 31;
            }).error(),
            EpistemicLimitError::InvalidHealthSequenceGap);
  // No capacity relation: a half-life below the queue share is legitimate.
  EXPECT_TRUE(refused([](auto &l) {
    l.healthHalfLife        = 8; // the documented floor with min_events 8
    l.ingressQueue          = 64;
    l.ingressQueuePerSource = 40;
  }));
  // A half-life too small for the default min_events is refused by name.
  EXPECT_EQ(refused([](auto &l) { l.healthHalfLife = 4; }).error(),
            EpistemicLimitError::InvalidSuspectMinEvents);
  EXPECT_EQ(
      epistemicLimitErrorName(EpistemicLimitError::InvalidSuspectFraction),
      "InvalidSuspectFraction");
}

TEST(VagentEpistemicAbi, HealthNamesAndOrdersArePinned) {
  EXPECT_EQ(kProfileHealthRefusedWeight, "health_refused_weight");
  EXPECT_EQ(kProfileHealthWeight, "health_weight");
  EXPECT_EQ(kObsHealthSuspect, "SUSPECT");
  EXPECT_EQ(kObsHealthDegraded, "DEGRADED");
  EXPECT_EQ(kObsHealthFraction, "health_fraction");
  EXPECT_EQ(kRefusalHealth, "health");
  EXPECT_EQ(kRefusalPassed, "passed");
  EXPECT_EQ(kRefusalHalfLife, "half_life");
  EXPECT_EQ(kIngestHalfLife, "half_life");
  EXPECT_EQ(kIngestSuspectFraction, "suspect_fraction");
  EXPECT_EQ(kIngestMinEvents, "min_events");
  EXPECT_EQ(kIngestCounts, "counts");
  EXPECT_EQ(kTurnResultClockEpochRegression, "ClockEpochRegression");
  EXPECT_EQ(kTurnResultClockMappingRegression, "ClockMappingRegression");
  // The health turn (2c2): profile scalars, lists, entry fields, markers.
  EXPECT_EQ(kProfileResetEpoch, "reset_epoch");
  EXPECT_EQ(kProfileHealthCells, "health_cells");
  EXPECT_EQ(kHealthFixedCells, 14);
  EXPECT_EQ(kReasonCells, 16);
  EXPECT_EQ(kActionCells, 20);
  EXPECT_EQ(healthCellsOf(3, 4), 142);
  EXPECT_EQ(healthBound(3, 1, 1, 4), 158);
  EXPECT_EQ(healthBound(3, 1, 3, 4), 190);
  EXPECT_EQ(kObsCountedCodesVersion, "counted_codes_version");
  EXPECT_EQ(kObsFrozen, "frozen");
  EXPECT_EQ(kCalibRecordName, "CalibrationRecord");
  EXPECT_EQ(kCalibBaseCells, 31);
  EXPECT_EQ(kHeadroomDivisor, 16U);
  EXPECT_EQ(kProfileActionSeq, "action_seq");
  EXPECT_EQ(kProfileFaultSeq, "fault_seq");
  EXPECT_EQ(kProfileReasons, "reasons");
  EXPECT_EQ(kProfileActions, "actions");
  EXPECT_EQ(kReasonKind, "kind");
  EXPECT_EQ(kReasonCode, "code");
  EXPECT_EQ(kReasonOrigin, "origin");
  EXPECT_EQ(kReasonGrant, "grant");
  EXPECT_EQ(kReasonIssuer, "issuer");
  EXPECT_EQ(kReasonIncarnation, "incarnation");
  EXPECT_EQ(kReasonWall, "wall");
  EXPECT_EQ(kActionSeq, "seq");
  EXPECT_EQ(kActionCount, "count");
  EXPECT_EQ(kActionRemoved, "removed");
  EXPECT_EQ(kReasonKindDegraded, "degraded");
  EXPECT_EQ(kReasonKindSuspect, "suspect");
  EXPECT_EQ(kReasonOriginOperator, "operator");
  EXPECT_EQ(kReasonOriginDevice, "device");
  EXPECT_EQ(kReasonOriginEvidence, "evidence");
  EXPECT_EQ(kReasonFreeze, "freeze");
  EXPECT_EQ(kProfileReportFloor, "report_floor");
  EXPECT_EQ(kHealthKindDeviceRaise, "device_raise");
  EXPECT_EQ(kHealthKindDeviceClear, "device_clear");
  EXPECT_EQ(kHealthKindDeviceIsolate, "device_isolate");
  EXPECT_EQ(kHealthTurnClearOrigin, "clear_origin");
  EXPECT_EQ(kHealthTurnReportFloor, "report_floor");
  EXPECT_EQ(kTurnReport, "report");
  EXPECT_EQ(kReportActionRaise, "raise");
  EXPECT_EQ(kReportActionClear, "clear");
  EXPECT_EQ(kReportActionFail, "fail");
  EXPECT_EQ(kObsRetiredBy, "retired_by");
  EXPECT_EQ(kRetiredByAdvance, "advance");
  EXPECT_EQ(kRetiredByRetire, "retire");
  EXPECT_EQ(kRetiredByIsolate, "isolate");
  EXPECT_EQ(kRetiredByReset, "reset");
  EXPECT_EQ(kTurnResultSourceFaulted, "SourceFaulted");
  EXPECT_EQ(kTurnResultStaleHealthState, "StaleHealthState");
  EXPECT_EQ(kTurnResultNotOperatorReason, "NotOperatorReason");
  EXPECT_EQ(kTurnResultHealthReasonsFull, "HealthReasonsFull");
  EXPECT_EQ(kTurnResultNoChange, "NoChange");
  // The named field follows the positional ones, so the order is unchanged.
  EXPECT_EQ(std::ranges::count(kObservationOrder, kObsRetiredBy), 0);
  // The record grows by one field, right after the health stamp.
  EXPECT_EQ(kObservationOrder.size(), 24U);
  EXPECT_EQ(kObservationOrder[observationPosition(kObsHealth) + 1],
            kObsHealthFraction);
  EXPECT_EQ(epistemicRefusalName(EpistemicRefusal::InvalidValue),
            "InvalidValue");
  EXPECT_EQ(epistemicRefusalName(EpistemicRefusal::InvalidAcquisition),
            "InvalidAcquisition");
  EXPECT_EQ(epistemicRefusalName(EpistemicRefusal::ReportRateLimited),
            "ReportRateLimited");
  EXPECT_EQ(outcomeClassOf("InvalidValue"), OutcomeClass::Terminal);
  EXPECT_EQ(outcomeClassOf("InvalidAcquisition"), OutcomeClass::Terminal);
  EXPECT_EQ(outcomeClassOf("ClockEpochRegression"), OutcomeClass::Terminal);
  EXPECT_EQ(outcomeClassOf("ClockMappingRegression"), OutcomeClass::Terminal);
  EXPECT_EQ(outcomeClassOf("ReportRateLimited"), OutcomeClass::Retryable);
}

TEST(VagentEpistemicAbi, ScopeNestingSettingsRejectInvalidSignedValues) {
  const auto defaults = checkedEpistemicLimits(
      kDefaultEpistemicMaxSources, kDefaultEpistemicMaxCandidates,
      kDefaultEpistemicScopeDepth, kDefaultEpistemicNestedScopes);
  ASSERT_TRUE(defaults);
  EXPECT_EQ(defaults->maxScopeDepth, 32U);
  EXPECT_EQ(defaults->maxNestedScopes, 8U);
  EXPECT_EQ(EpistemicLimits{}.maxScopeDepth, defaults->maxScopeDepth);
  EXPECT_EQ(EpistemicLimits{}.maxNestedScopes, defaults->maxNestedScopes);
  for (const auto value : {std::int64_t{0}, std::int64_t{-1},
                           std::numeric_limits<std::int64_t>::min()}) {
    EXPECT_EQ(checkedEpistemicLimits(1, 1, value, 1).error(),
              EpistemicLimitError::InvalidScopeDepth);
    EXPECT_EQ(checkedEpistemicLimits(1, 1, 1, value).error(),
              EpistemicLimitError::InvalidNestedScopes);
  }
  // Source/candidate refusals keep precedence over the scope fields.
  EXPECT_EQ(checkedEpistemicLimits(0, 1, 0, 0).error(),
            EpistemicLimitError::InvalidSources);
  AgentSettings settings;
  settings.epistemic.maxScopeDepth = 0;
  EXPECT_THROW((void)AgentExecutor::runtimeOptions(settings),
               std::invalid_argument);
  settings.epistemic.maxScopeDepth   = 1;
  settings.epistemic.maxNestedScopes = 0;
  EXPECT_THROW((void)AgentExecutor::runtimeOptions(settings),
               std::invalid_argument);
}

TEST(VagentEpistemicAbi, ScopeGrantNeverExceedsTheActorGrant) {
  zigzag::vortex::mesh::ActorGrant grant;
  grant.maxInstructions = 5000;
  grant.maxCells        = 300;
  grant.maxOutputBytes  = 4096;
  EpistemicLimits limits;
  limits.maxScopeDepth   = 6;
  limits.maxNestedScopes = 2;
  const auto scoped      = scopedEvaluationGrant(grant, limits);
  ASSERT_TRUE(scoped);
  EXPECT_EQ(scoped->traversalWork, 5000U);
  EXPECT_EQ(scoped->instructions, 5000U);
  EXPECT_EQ(scoped->fields, 300U);
  EXPECT_EQ(scoped->bytes, 4096U);
  EXPECT_EQ(scoped->depth, 6U);
  EXPECT_EQ(scoped->scopes, 2U);
  grant.maxInstructions = std::numeric_limits<std::uint64_t>::max();
  EXPECT_LE(scopedEvaluationGrant(grant, limits)->instructions,
            std::numeric_limits<std::size_t>::max());
  // An exhausted dimension of the actor grant disables scopes outright.
  for (auto exhaust :
       {+[](zigzag::vortex::mesh::ActorGrant &g) { g.maxInstructions = 0; },
        +[](zigzag::vortex::mesh::ActorGrant &g) { g.maxCells = 0; },
        +[](zigzag::vortex::mesh::ActorGrant &g) { g.maxOutputBytes = 0; }}) {
    auto empty = grant;
    exhaust(empty);
    EXPECT_FALSE(scopedEvaluationGrant(empty, limits));
  }
}

TEST(VagentEpistemicAbi, ScopeGrantDoesNotOutliveTheTurn) {
  auto program = CompiledProgram::fromSource(R"(
event Ping {}
agent A {
  var count: Int := 0
  on Ping { count := count + 1 }
}
)");
  ASSERT_TRUE(program) << program.error();
  LocalHost host(std::move(*program));
  const auto pid = host.launch("A", "a");
  ASSERT_TRUE(pid);
  host.pump();
  Envelope ping;
  ping.kind = std::string(kKindEvent);
  ping.type = "Ping";
  ASSERT_TRUE(host.send(*pid, ping));
  host.pump();
  const auto *context = host.executor().context(*pid);
  ASSERT_NE(context, nullptr);
  EXPECT_FALSE(context->vm.scopedEvaluationLimits());
}

TEST(VagentEpistemicAbi, PolicyRecordAndEncodingArePinned) {
  EXPECT_EQ(kPolicyEncoding, "vagent-policy-3");
  EXPECT_EQ(kEpistemicPolicyRecordName, "EpistemicPolicy");
  EXPECT_EQ(kPolicyEncodingField, "encoding");
  EXPECT_EQ(kPolicySignature, "signature");
  EXPECT_EQ(kPolicyHash, "hash");
  EXPECT_EQ(kPolicyDomain, "domain");
  EXPECT_EQ(kPolicyGroupEpoch, "group_epoch");
  EXPECT_EQ(kPolicyGroups, "groups");
  EXPECT_DOUBLE_EQ(kDefaultScoreTolerance, 1e-9);
  EXPECT_DOUBLE_EQ(kDefaultEpsilonW, 1e-6);
  EXPECT_DOUBLE_EQ(kDefaultEpsilonFloor, 1e-3);
  EXPECT_DOUBLE_EQ(kDefaultRiskC, 1.0);
  EXPECT_DOUBLE_EQ(kDefaultSgdFeatureClip, 10.0);
}
} // namespace
