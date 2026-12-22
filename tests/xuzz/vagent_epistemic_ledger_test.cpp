/**
 * @file vagent_epistemic_ledger_test.cpp
 * @brief P19 I5-1a: LabelLedgerEntry, VerificationVersion, `ledgerApply`
 *        (`ML-3` in-place replacement splicing, `ML-4`/`m8` epoch/rebase/
 *        horizon gates, `ML-5` `frozen` gate, `P2-5` caps), Neumaier
 *        `rtLedgerRecompute_`, host `admitCells` (`ARCH-4`), `P2-4` `O(1)`
 *        reset, and bit-equal resume/upgrade parity.
 */
#include <gtest/gtest.h>

#include <bit>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "common/xanadu/vagent/runtime/epistemic_abi_calibration.hpp"
#include "common/xanadu/vagent/runtime/epistemic_abi_health.hpp"
#include "common/xanadu/vagent/runtime/epistemic_abi_ledger.hpp"
#include "common/xanadu/vagent/runtime/epistemic_abi_policy.hpp"
#include "common/xanadu/vagent/runtime/epistemic_health.hpp"
#include "common/xanadu/vagent/runtime/epistemic_limits.hpp"
#include "common/xanadu/vagent/runtime/epistemic_shape.hpp"
#include "common/xanadu/vagent/runtime/epistemic_translate.hpp"
#include "common/xanadu/vagent/runtime/epistemic_translate_registry.hpp"
#include "common/xanadu/vagent/runtime/health_grants.hpp"
#include "common/xanadu/vagent/runtime/program.hpp"
#include "common/xanadu/vagent/runtime/runtime_abi.hpp"
#include "common/xanadu/zigzag/cell_views.hpp"
#include "epistemic_time.hpp"

namespace {

using namespace xanadu::vagent::runtime;
using xanadu::identity::ActorPid;
using zigzag::CellRef;
using zigzag::DimVector;

constexpr std::string_view kWallProgram = R"vagent(
predicate at(key who: Str, x: Float)
  arbitrated by truest(model: "beta_reputation", min_confidence: 0.5,
    prior_alpha: 1.5, prior_beta: 2.5, clock: "wall", max_age: 10s,
    feedback_horizon: 10s, cluster_tolerance: 0.5, frame: "enu", units: "m",
    min_variance: 0.0001, max_variance: 100.0)
agent A {
  var adds: Int := 0
  on +at(?w, ?x) { adds := adds + 1 }
}
)vagent";

constexpr std::string_view kMappedProgram = R"vagent(
predicate at(key who: Str, x: Float)
  arbitrated by truest(model: "beta_reputation", min_confidence: 0.5,
    prior_alpha: 1.0, prior_beta: 2.0, clock: "actor_mapped", max_age: 10s,
    feedback_horizon: 5s, cluster_tolerance: 0.5, frame: "enu", units: "m",
    min_variance: 0.0001, max_variance: 100.0)
agent A {
  var adds: Int := 0
  on +at(?w, ?x) { adds := adds + 1 }
}
)vagent";

std::string principalHex(int id) {
  char buf[3];
  std::snprintf(buf, sizeof buf, "%02x", id & 0xFF);
  return std::string(62, '1') + buf;
}

const std::string kP1     = principalHex(1);
const std::string kP2     = principalHex(2);
const std::string kIssuer = std::string(64, 'e');

double wallSeconds() {
  return std::chrono::duration<double>(
             std::chrono::system_clock::now().time_since_epoch())
      .count();
}

struct LedgerHost {
  std::optional<LocalHost> host;
  ActorPid pid;
  std::uint64_t seq{0};
  double simOffsetSeconds{0.0};

  void advanceTime(std::chrono::seconds delta) {
    ex().advanceSimulatedTime(delta);
    simOffsetSeconds += static_cast<double>(delta.count());
  }

  void start(std::string_view src = kWallProgram, AgentSettings settings = {},
             std::optional<AgentClock> clock = std::nullopt) {
    auto prog = CompiledProgram::fromSource(src);
    ASSERT_TRUE(prog) << prog.error();
    LocalHost::Options opts;
    opts.settings = std::move(settings);
    if (clock) opts.clock = std::move(*clock);
    host.emplace(std::move(*prog), std::move(opts));
    const auto launched = host->launch("A", "a");
    ASSERT_TRUE(launched);
    pid = *launched;
    host->pump();
    ex().setWallClockSynchronised(true);
  }

  AgentExecutor &ex() { return host->executor(); }
  const zigzag::vortex::WorkerContext &ctx() { return *ex().context(pid); }
  zigzag::ArenaManifold &arena() {
    return const_cast<zigzag::ArenaManifold &>(ctx().arena);
  }
  AgentDims dims() { return registerDimensions(arena()); }
  ValueDims vd() { return valueDims(ctx().core); }
  CellRef agent() { return *ex().agentCell(pid); }

  OwnedGraphDims owned() {
    const auto &core = ctx().core.dims();
    const auto d     = dims();
    return {.vars      = core.vars,
            .values    = core.values,
            .grab      = core.grab,
            .step      = core.step,
            .clone     = core.clone,
            .clause    = core.clause,
            .source    = d.source,
            .belief    = d.belief,
            .trust     = d.trust,
            .epistemic = d.epistemic};
  }

  void bind(const std::string &principal, std::uint64_t inc = 1) {
    ASSERT_TRUE(ex().bindSource(pid, {"sensor:" + principal, principal, inc,
                                      "at", std::chrono::hours(1)}));
    host->pump();
  }

  CheckedObservation reading(const std::string &principal, std::string key,
                             double x, std::string basis = "wall",
                             std::uint64_t inc = 1) {
    CheckedObservation o;
    o.principal   = principal;
    o.incarnation = inc;
    o.sequence    = ++seq;
    o.eventId =
        principal.substr(60) + "-" + key + "-" + std::to_string(o.sequence);
    o.predicate = "at";
    o.tuple     = {WireValue::text(std::move(key)), WireValue::real(x)};
    const double steady =
        std::chrono::duration<double>(ex().hostTime().steady.time_since_epoch())
            .count();
    const double t = (basis == "actor_mapped")
                         ? (steady - 0.5)
                         : (wallSeconds() + simOffsetSeconds - 0.5);
    setTimes(o, t, 0.01);
    o.clockBasis = std::move(basis);
    o.frame      = "enu";
    o.units      = "m";
    o.variance   = 0.25;
    return o;
  }

  std::optional<IngestOutcome> observe(const CheckedObservation &o) {
    const auto rcpt = ex().observe(pid, o);
    host->pump();
    if (!rcpt) {
      ADD_FAILURE() << "observe refused: "
                    << epistemicRefusalName(rcpt.error());
      return std::nullopt;
    }
    return ex().ingestOutcome(pid, o.principal, o.incarnation, o.eventId);
  }

  IngestOutcome apply(LedgerApplyRequest req) {
    const auto rcpt = ex().applyLedger(pid, req);
    EXPECT_TRUE(rcpt);
    host->pump();
    return ex().ledgerOutcome(pid, *rcpt).value_or(IngestOutcome{});
  }

  std::string applyCode(LedgerApplyRequest req) {
    const auto out = apply(std::move(req));
    if (out.kind == IngestOutcome::Kind::Committed) return "Committed";
    return out.code.value_or("Refused");
  }

  std::optional<CellRef> profile(const std::string &principal) {
    for (const auto p : zigzag::rankAfter(arena(), agent(), dims().trust))
      if (arena().textOf(p) == principal) return p;
    return std::nullopt;
  }

  std::optional<CellRef> firstCalib(const std::string &principal) {
    const auto p = profile(principal);
    if (!p) return std::nullopt;
    for (const auto c : zigzag::rankAfter(arena(), *p, dims().epistemic))
      if (arena().textOf(c) == kCalibRecordName) return c;
    return std::nullopt;
  }

  std::vector<CellRef> ledgerEntries(CellRef calib) {
    std::vector<CellRef> out;
    const auto head = fieldValue(arena(), vd(), calib, kCalibLedger);
    if (!head) return out;
    const auto first = arena().linked(*head, ctx().core.dims().grab);
    if (!first) return out;
    for (const auto e : zigzag::rank(arena(), *first, ctx().core.dims().step))
      out.push_back(e);
    return out;
  }

  std::optional<std::int64_t> ledgerGlobalEntries() {
    for (const auto c : zigzag::rankAfter(arena(), agent(), dims().epistemic)) {
      if (arena().textOf(c) == kLedgerCounterRecordName) {
        const auto v = fieldValue(arena(), vd(), c, kLedgerCounterField);
        return v ? arena().asInt64(*v) : std::nullopt;
      }
    }
    return std::nullopt;
  }

  std::size_t verificationVersionCount() {
    std::size_t n = 0;
    for (const auto c : zigzag::rankAfter(arena(), agent(), dims().epistemic))
      if (arena().textOf(c) == kVerVerRecordName) ++n;
    return n;
  }

  std::optional<std::int64_t> stateVersion() {
    for (const auto c : zigzag::rankAfter(arena(), agent(), dims().epistemic)) {
      if (arena().textOf(c) == kStateVersionHeaderName) {
        const auto v = fieldValue(arena(), vd(), c, kStateVersionField);
        return v ? arena().asInt64(*v) : std::nullopt;
      }
    }
    return std::nullopt;
  }

  std::optional<CellRef> findObs(const std::string &principal,
                                 std::string_view eventId) {
    const auto p = profile(principal);
    if (!p) return std::nullopt;
    for (auto v = arena().linked(*p, ctx().core.dims().clone); v;
         v      = arena().linked(*v, ctx().core.dims().clone)) {
      const auto nm =
          arena().linked(*v, ctx().core.dims().values, DimVector::NEG);
      if (!nm) continue;
      CellRef rec = *nm;
      while (const auto prev =
                 arena().linked(rec, ctx().core.dims().vars, DimVector::NEG))
        rec = *prev;
      const auto id = fieldValue(arena(), vd(), rec, kObsEventId);
      if (id && arena().textOf(*id) == eventId) return rec;
    }
    return std::nullopt;
  }

  std::string reset(const std::string &principal) {
    static int gseq = 0;
    EpistemicHealthGrant g{"rst-" + std::to_string(++gseq),
                           *HealthIssuer::fromPrincipal(kIssuer),
                           {principal},
                           {HealthActionKind::Reset},
                           std::chrono::hours(1),
                           32};
    const auto tok = ex().grantHealth(pid, g);
    EXPECT_TRUE(tok);
    const auto rcpt = ex().healthAction(pid, {*tok, principal, Reset{0}});
    EXPECT_TRUE(rcpt);
    host->pump();
    const auto view = ex().healthOutcome(pid, *rcpt);
    if (view.state != HealthOutcomeView::State::Known || view.items.empty())
      return "NoChange";
    return view.items.front().outcome.code.value_or("Committed");
  }
};

LedgerApplyRequest
makeLabel(const std::string &source, const std::string &targetObsId,
          const std::string &effectiveId, std::int64_t y, double q,
          std::optional<std::string> predecessor      = std::nullopt,
          std::optional<std::vector<double>> features = std::nullopt) {
  LedgerApplyRequest r;
  r.source      = source;
  r.predicate   = "at";
  r.targetObsId = targetObsId;
  r.effectiveId = effectiveId;
  r.predecessor = std::move(predecessor);
  r.y           = y;
  r.q           = q;
  r.evidenceRef = "ev-" + effectiveId;
  r.issuer      = kIssuer;
  r.incarnation = 1;
  r.sequence    = 1;
  r.action      = y == 1 ? "confirm" : "refute";
  r.wall        = 123.5;
  r.grantId     = "verify-grant-1";
  r.features    = std::move(features);
  return r;
}

TEST(VagentEpistemicLedger, FullRecomputeMatchesClosedFormsAndNeumaierSumC) {
  AgentSettings s;
  s.epistemic.keysPerSource = 64;
  LedgerHost h;
  h.start(kWallProgram, s);
  h.bind(kP1);

  std::vector<std::string> obsIds;
  for (int i = 0; i < 5; ++i) {
    auto o = h.reading(kP1, "k" + std::to_string(i), 1.0 + i);
    obsIds.push_back(o.eventId);
    ASSERT_EQ(h.observe(o)->kind, IngestOutcome::Kind::Committed);
  }
  const auto verBefore = *h.stateVersion();

  ASSERT_EQ(h.applyCode(makeLabel(kP1, obsIds[0], "eff-0", 1, 0.75)),
            "Committed");
  ASSERT_EQ(h.applyCode(makeLabel(kP1, obsIds[1], "eff-1", 1, 0.25)),
            "Committed");
  ASSERT_EQ(h.applyCode(makeLabel(kP1, obsIds[2], "eff-2", 0, 0.40)),
            "Committed");
  ASSERT_EQ(h.applyCode(makeLabel(kP1, obsIds[3], "eff-3", 1, 0.80)),
            "Committed");
  ASSERT_EQ(h.applyCode(makeLabel(kP1, obsIds[4], "eff-4", 0, 0.60)),
            "Committed");

  EXPECT_EQ(*h.stateVersion(), verBefore + 5);
  EXPECT_EQ(h.ledgerGlobalEntries(), 5);
  EXPECT_EQ(h.verificationVersionCount(), 5U);

  const auto cal = *h.firstCalib(kP1);
  auto fInt      = [&](std::string_view n) {
    return h.arena().asInt64(*fieldValue(h.arena(), h.vd(), cal, n));
  };
  auto fReal = [&](std::string_view n) {
    return h.arena().asDouble(*fieldValue(h.arena(), h.vd(), cal, n));
  };
  EXPECT_DOUBLE_EQ(*fReal(kCalibAlpha), 1.5 + (0.75 + 0.25 + 0.80));
  EXPECT_DOUBLE_EQ(*fReal(kCalibBeta), 2.5 + (0.40 + 0.60));
  EXPECT_EQ(fInt(kCalibLabelCount), 5);
  EXPECT_EQ(fInt(kCalibNextOrdinal), 5);
  EXPECT_EQ(fInt(kCalibLedgerCells), 5 * kLedgerBaseCells);

  const auto obs0 = *h.findObs(kP1, obsIds[0]);
  EXPECT_EQ(h.arena().textOf(*fieldValue(h.arena(), h.vd(), obs0, kObsVerdict)),
            kObsVerdictAccepted);
  const auto obs2 = *h.findObs(kP1, obsIds[2]);
  EXPECT_EQ(h.arena().textOf(*fieldValue(h.arena(), h.vd(), obs2, kObsVerdict)),
            kObsVerdictRejected);

  // Neumaier compensated summation (`sumC`) preserves tiny terms added after
  // 1.0 where naive left-to-right summation loses every ulp.
  LedgerHost nh;
  nh.start(kWallProgram, s);
  nh.bind(kP1);
  std::vector<std::string> nIds;
  for (int i = 0; i < 33; ++i) {
    auto o = nh.reading(kP1, "n" + std::to_string(i), 1.0 + i);
    nIds.push_back(o.eventId);
    ASSERT_EQ(nh.observe(o)->kind, IngestOutcome::Kind::Committed);
  }
  ASSERT_EQ(nh.applyCode(makeLabel(kP1, nIds[0], "ne-0", 1, 1.0)), "Committed");
  for (int i = 1; i < 33; ++i) {
    ASSERT_EQ(nh.applyCode(makeLabel(kP1, nIds[i], "ne-" + std::to_string(i), 1,
                                     1.0e-16)),
              "Committed");
  }
  const auto nCal = *nh.firstCalib(kP1);
  const double alpha =
      *nh.arena().asDouble(*fieldValue(nh.arena(), nh.vd(), nCal, kCalibAlpha));
  EXPECT_GT(alpha - (1.5 + 1.0), 3.0e-15);
}

TEST(VagentEpistemicLedger,
     ReplacementSplicesInPlacePreservingOrdinalAndSucceedsAtCap) {
  AgentSettings settings;
  settings.epistemic.ledgerCap       = 4;
  settings.epistemic.ledgerGlobalCap = 16;
  settings.epistemic.keysPerSource   = 8;

  LedgerHost h;
  h.start(kWallProgram, settings);
  h.bind(kP1);

  std::vector<std::string> obsIds;
  for (int i = 0; i < 5; ++i) {
    auto o = h.reading(kP1, "k" + std::to_string(i), 1.0 + i);
    obsIds.push_back(o.eventId);
    ASSERT_EQ(h.observe(o)->kind, IngestOutcome::Kind::Committed);
  }
  for (int i = 0; i < 3; ++i) {
    ASSERT_EQ(h.applyCode(
                  makeLabel(kP1, obsIds[i], "e-" + std::to_string(i), 1, 0.5)),
              "Committed");
  }

  // Duplicate adjudication on obsIds[0] without predecessor (below cap)
  // refuses VerificationConflict.
  const auto dup = h.apply(makeLabel(kP1, obsIds[0], "e-dup", 1, 0.5));
  EXPECT_EQ(dup.code, std::optional<std::string>{"VerificationConflict"});

  ASSERT_EQ(h.applyCode(makeLabel(kP1, obsIds[3], "e-3", 1, 0.5)), "Committed");

  // 5th append at ledger_cap=4 refuses EpistemicBudget with nothing written.
  const auto atCap = h.apply(makeLabel(kP1, obsIds[4], "e-4", 1, 0.5));
  EXPECT_EQ(atCap.kind, IngestOutcome::Kind::Refused);
  EXPECT_EQ(atCap.code, std::optional<std::string>{"EpistemicBudget"});
  EXPECT_EQ(atCap.outcomeClass, OutcomeClass::NeedsHostAction);

  // Bad predecessor or mismatched target_obs_id refuses VerificationConflict.
  EXPECT_EQ(h.applyCode(makeLabel(kP1, obsIds[0], "e-bad1", 1, 0.5, "missing")),
            "VerificationConflict");
  EXPECT_EQ(h.applyCode(makeLabel(kP1, obsIds[1], "e-bad2", 1, 0.5, "e-0")),
            "VerificationConflict");

  // Replacements at head (0), interior (1), and tail (3) all succeed at cap!
  ASSERT_EQ(h.applyCode(makeLabel(kP1, obsIds[0], "e-0b", 0, 0.25, "e-0",
                                  std::vector<double>{0.1, 0.2, 0.3, 0.4})),
            "Committed");
  ASSERT_EQ(h.applyCode(makeLabel(kP1, obsIds[1], "e-1b", 1, 0.9, "e-1")),
            "Committed");
  ASSERT_EQ(h.applyCode(makeLabel(kP1, obsIds[3], "e-3b", 0, 0.6, "e-3")),
            "Committed");

  const auto cal     = *h.firstCalib(kP1);
  const auto entries = h.ledgerEntries(cal);
  ASSERT_EQ(entries.size(), 4U);
  for (std::size_t i = 0; i < entries.size(); ++i) {
    EXPECT_EQ(h.arena().asInt64(
                  *fieldValue(h.arena(), h.vd(), entries[i], kLedgerOrdinal)),
              static_cast<std::int64_t>(i));
  }
  EXPECT_EQ(h.arena().textOf(
                *fieldValue(h.arena(), h.vd(), entries[0], kLedgerEffectiveId)),
            "e-0b");
  EXPECT_EQ(h.arena().textOf(
                *fieldValue(h.arena(), h.vd(), entries[1], kLedgerEffectiveId)),
            "e-1b");
  EXPECT_EQ(h.arena().textOf(
                *fieldValue(h.arena(), h.vd(), entries[2], kLedgerEffectiveId)),
            "e-2");
  EXPECT_EQ(h.arena().textOf(
                *fieldValue(h.arena(), h.vd(), entries[3], kLedgerEffectiveId)),
            "e-3b");

  EXPECT_EQ(
      h.arena().asInt64(*fieldValue(h.arena(), h.vd(), cal, kCalibLabelCount)),
      4);
  EXPECT_EQ(
      h.arena().asInt64(*fieldValue(h.arena(), h.vd(), cal, kCalibNextOrdinal)),
      4);
  EXPECT_EQ(h.ledgerGlobalEntries(), 4);
  // 29 (e-0b w/ pred+4feat) + 23 (e-1b w/ pred) + 21 (e-2) + 23 (e-3b w/ pred)
  EXPECT_EQ(
      h.arena().asInt64(*fieldValue(h.arena(), h.vd(), cal, kCalibLedgerCells)),
      29 + 23 + 21 + 23);

  // alpha = 1.5 + 0.9 (e-1b) + 0.5 (e-2) = 2.9; beta = 2.5 + 0.25 + 0.6 = 3.35
  EXPECT_DOUBLE_EQ(
      *h.arena().asDouble(*fieldValue(h.arena(), h.vd(), cal, kCalibAlpha)),
      1.5 + 0.9 + 0.5);
  EXPECT_DOUBLE_EQ(
      *h.arena().asDouble(*fieldValue(h.arena(), h.vd(), cal, kCalibBeta)),
      2.5 + 0.25 + 0.6);

  const auto obs0 = *h.findObs(kP1, obsIds[0]);
  EXPECT_EQ(h.arena().textOf(*fieldValue(h.arena(), h.vd(), obs0, kObsVerdict)),
            kObsVerdictRejected);
  const auto revsCell =
      fieldValue(h.arena(), h.vd(), obs0, kObsVerdictRevisions);
  ASSERT_TRUE(revsCell);
  const auto firstRev = h.arena().linked(*revsCell, h.ctx().core.dims().grab);
  ASSERT_TRUE(firstRev);
  EXPECT_EQ(h.arena().textOf(*firstRev), "e-0");
  const auto secondRev = h.arena().linked(*firstRev, h.ctx().core.dims().step);
  ASSERT_TRUE(secondRev);
  EXPECT_EQ(h.arena().textOf(*secondRev), "e-0b");
}

TEST(VagentEpistemicLedger,
     EligibilityGatesDomainEpochM8RebaseHorizonAndFrozen) {
  LedgerHost h;
  h.start(kWallProgram);
  h.bind(kP1);

  auto o1 = h.reading(kP1, "k1", 1.0);
  ASSERT_EQ(h.observe(o1)->kind, IngestOutcome::Kind::Committed);

  // Domain gates: bad y and bad q refuse InvalidEpistemicState.
  EXPECT_EQ(h.applyCode(makeLabel(kP1, o1.eventId, "bad-y", 2, 0.5)),
            "InvalidEpistemicState");
  EXPECT_EQ(h.applyCode(makeLabel(kP1, o1.eventId, "bad-y2", -1, 0.5)),
            "InvalidEpistemicState");
  for (const double badQ :
       {0.0, -0.5, 1.0001, std::numeric_limits<double>::quiet_NaN(),
        std::numeric_limits<double>::infinity(),
        -std::numeric_limits<double>::infinity()}) {
    EXPECT_EQ(h.applyCode(makeLabel(kP1, o1.eventId, "bad-q", 1, badQ)),
              "InvalidEpistemicState");
  }

  // ML-5: frozen observation refuses FrozenObservation.
  ASSERT_TRUE(h.ex().setReportVocabulary(
      h.pid, ReportVocabulary{{ReportVocabularyEntry{
                 "sensor_freeze", ReportReasonKind::Degraded, true, false}}}));
  ASSERT_TRUE(h.ex().submitDeviceReport(
      h.pid,
      DeviceHealthReport{kP1, 1, 1, ReportAction::Raise, "sensor_freeze"}));
  h.host->pump();
  auto oFrozen = h.reading(kP1, "k2", 2.0);
  ASSERT_EQ(h.observe(oFrozen)->kind, IngestOutcome::Kind::Committed);
  EXPECT_EQ(h.applyCode(makeLabel(kP1, oFrozen.eventId, "frz-1", 1, 0.5)),
            "FrozenObservation");

  // ML-4: feedback_horizon on wall clock.
  h.advanceTime(std::chrono::seconds(15));
  EXPECT_EQ(h.applyCode(makeLabel(kP1, o1.eventId, "exp-wall", 1, 0.5)),
            "ExpiredLabel");

  // ML-4: stale model_epoch / feature_schema refuses ExpiredLabel.
  auto oEpoch = h.reading(kP1, "k3", 3.0);
  ASSERT_EQ(h.observe(oEpoch)->kind, IngestOutcome::Kind::Committed);
  const auto obs3 = *h.findObs(kP1, oEpoch.eventId);
  const auto modC = fieldValue(h.arena(), h.vd(), obs3, kObsModelEpoch);
  ASSERT_TRUE(modC);
  zigzag::expectWritten(
      h.arena().setValueBits(*modC, xanadu::ValueKind::Int64,
                             std::bit_cast<std::uint64_t>(std::int64_t{1})));
  EXPECT_EQ(h.applyCode(makeLabel(kP1, oEpoch.eventId, "exp-mod", 1, 0.5)),
            "ExpiredLabel");

  auto oSchema = h.reading(kP1, "k4", 4.0);
  ASSERT_EQ(h.observe(oSchema)->kind, IngestOutcome::Kind::Committed);
  const auto obs4 = *h.findObs(kP1, oSchema.eventId);
  const auto schC = fieldValue(h.arena(), h.vd(), obs4, kObsFeatureSchema);
  ASSERT_TRUE(schC);
  zigzag::expectWritten(
      h.arena().setValueBits(*schC, xanadu::ValueKind::Int64,
                             std::bit_cast<std::uint64_t>(std::int64_t{1})));
  EXPECT_EQ(h.applyCode(makeLabel(kP1, oSchema.eventId, "exp-sch", 1, 0.5)),
            "ExpiredLabel");

  // m8: actor_mapped rtClockRebase & feedback_horizon + gone segment.
  AgentSettings ms;
  ms.epistemic.clockLineage = 2;
  LedgerHost mh;
  mh.start(kMappedProgram, ms);
  mh.bind(kP1);
  auto mo1 = mh.reading(kP1, "m1", 1.0, "actor_mapped");
  ASSERT_EQ(mh.observe(mo1)->kind, IngestOutcome::Kind::Committed);
  // Step wall clock by 2s (within 5s feedback_horizon) -> rebase succeeds!
  mh.ex().setWallClockSynchronised(true);
  mh.advanceTime(std::chrono::seconds(2));
  ASSERT_EQ(mh.applyCode(makeLabel(kP1, mo1.eventId, "m-ok", 1, 0.8)),
            "Committed");

  // Step past 5s feedback_horizon -> ExpiredLabel.
  auto mo2 = mh.reading(kP1, "m2", 2.0, "actor_mapped");
  ASSERT_EQ(mh.observe(mo2)->kind, IngestOutcome::Kind::Committed);
  mh.advanceTime(std::chrono::seconds(6));
  EXPECT_EQ(mh.applyCode(makeLabel(kP1, mo2.eventId, "m-hor", 1, 0.8)),
            "ExpiredLabel");
}

TEST(VagentEpistemicLedger, GlobalCapAndHostAdmitCellsEnforcement) {
  AgentSettings s;
  s.epistemic.ledgerCap       = 4;
  s.epistemic.ledgerGlobalCap = 6;

  LedgerHost h;
  h.start(kWallProgram, s);
  h.bind(kP1);
  h.bind(kP2);

  std::vector<std::string> p1Ids, p2Ids;
  for (int i = 0; i < 4; ++i) {
    auto o1 = h.reading(kP1, "a" + std::to_string(i), 1.0 + i);
    p1Ids.push_back(o1.eventId);
    ASSERT_EQ(h.observe(o1)->kind, IngestOutcome::Kind::Committed);
    ASSERT_EQ(h.applyCode(makeLabel(kP1, o1.eventId, "g1-" + std::to_string(i),
                                    1, 0.5)),
              "Committed");
  }
  for (int i = 0; i < 3; ++i) {
    auto o2 = h.reading(kP2, "b" + std::to_string(i), 2.0 + i);
    p2Ids.push_back(o2.eventId);
    ASSERT_EQ(h.observe(o2)->kind, IngestOutcome::Kind::Committed);
  }
  ASSERT_EQ(h.applyCode(makeLabel(kP2, p2Ids[0], "g2-0", 1, 0.5)), "Committed");
  ASSERT_EQ(h.applyCode(makeLabel(kP2, p2Ids[1], "g2-1", 1, 0.5)), "Committed");
  EXPECT_EQ(h.ledgerGlobalEntries(), 6);

  // 7th append hits ledger_global_cap = 6 -> EpistemicBudget.
  EXPECT_EQ(h.applyCode(makeLabel(kP2, p2Ids[2], "g2-2", 1, 0.5)),
            "EpistemicBudget");
  // Replacement at global cap still succeeds!
  EXPECT_EQ(h.applyCode(makeLabel(kP1, p1Ids[0], "g1-0b", 0, 0.5, "g1-0")),
            "Committed");
  EXPECT_EQ(h.ledgerGlobalEntries(), 6);

  // Host admitCells (`ARCH-4`) ceiling enforcement before turn dispatch.
  LedgerHost bh;
  AgentSettings tight;
  // Minimum valid cells is 512; launch + 1 source + 1 obs leaves ~350 cells,
  // reserve is ~190. Compute exact ceiling to admit 1 obs, then block append
  // before dispatch via netDelta = kLedgerMaxCellsPerEntry + kVerVerCells + 1.
  bh.start(kWallProgram, tight);
  bh.bind(kP1);
  auto bo = bh.reading(kP1, "k1", 1.0);
  ASSERT_EQ(bh.observe(bo)->kind, IngestOutcome::Kind::Committed);
  const auto used    = *bh.ex().epistemicCells(bh.pid);
  const auto reserve = static_cast<std::size_t>(healthBound(
      tight.epistemic.healthReasons, tight.epistemic.healthDeviceReasons,
      tight.epistemic.healthEvidenceReasons, tight.epistemic.healthActions));
  // Re-launch with epistemic.cells tight so used + reserve + 20 >= cells,
  // blocking append (netDelta = 45) at host admitCells before dispatch!
  AgentSettings exact;
  exact.epistemic.cells = used + reserve + 20;
  {
    LedgerHost ch;
    ch.start(kWallProgram, exact);
    ch.bind(kP1);
    auto co = ch.reading(kP1, "k1", 1.0);
    ASSERT_EQ(ch.observe(co)->kind, IngestOutcome::Kind::Committed);
    const auto slotsBefore = ch.arena().cellCount();
    EXPECT_EQ(ch.applyCode(makeLabel(kP1, co.eventId, "c-0", 1, 0.5)),
              "EpistemicBudget");
    EXPECT_EQ(ch.arena().cellCount(), slotsBefore);
  }
}

TEST(VagentEpistemicLedger, P2_4ResetO1AndWithinTurnGrantBudget) {
  LedgerHost h;
  h.start(kWallProgram);
  h.bind(kP1);

  // Keep 4 retained observations on key "k0" (history=4) while growing the
  // ledger to full 64 entries on kP1, vs 4 retained observations and 1 ledger
  // entry on kP2, so Reset compares identical observation-drop work against
  // 64x ledger length.
  std::vector<std::string> obsIds;
  for (int i = 0; i < 64; ++i) {
    auto o = h.reading(kP1, "k0", 1.0 + i);
    obsIds.push_back(o.eventId);
    ASSERT_EQ(h.observe(o)->kind, IngestOutcome::Kind::Committed);
    ASSERT_EQ(h.applyCode(
                  makeLabel(kP1, o.eventId, "r-" + std::to_string(i), 1, 0.5)),
              "Committed");
  }
  const auto cal = *h.firstCalib(kP1);
  ASSERT_EQ(
      h.arena().asInt64(*fieldValue(h.arena(), h.vd(), cal, kCalibLabelCount)),
      64);
  ASSERT_EQ(h.ledgerGlobalEntries(), 64);

  const auto cycBefore64 = h.ctx().vm.totalCycles();
  ASSERT_EQ(h.reset(kP1), "Committed");
  const auto cyc64 = h.ctx().vm.totalCycles() - cycBefore64;

  h.bind(kP2);
  std::string lastO2;
  for (int i = 0; i < 4; ++i) {
    auto o2 = h.reading(kP2, "k0", 1.0 + i);
    lastO2  = o2.eventId;
    ASSERT_EQ(h.observe(o2)->kind, IngestOutcome::Kind::Committed);
  }
  ASSERT_EQ(h.applyCode(makeLabel(kP2, lastO2, "r2-0", 1, 0.5)), "Committed");
  const auto cycBefore1 = h.ctx().vm.totalCycles();
  ASSERT_EQ(h.reset(kP2), "Committed");
  const auto cyc1 = h.ctx().vm.totalCycles() - cycBefore1;
  // Reset is O(1) on ledger length and well under 5% of 10M turn grant.
  EXPECT_LT(cyc64, 100000U);
  EXPECT_LE(cyc64, cyc1 + 2000U);

  EXPECT_EQ(h.arena().asInt64(
                *fieldValue(h.arena(), h.vd(), cal, kCalibCalibrationEpoch)),
            1);
  EXPECT_EQ(
      h.arena().asInt64(*fieldValue(h.arena(), h.vd(), cal, kCalibLabelCount)),
      0);
  EXPECT_EQ(
      h.arena().asInt64(*fieldValue(h.arena(), h.vd(), cal, kCalibNextOrdinal)),
      0);
  EXPECT_EQ(
      h.arena().asInt64(*fieldValue(h.arena(), h.vd(), cal, kCalibLedgerCells)),
      0);
  EXPECT_TRUE(h.ledgerEntries(cal).empty());
  EXPECT_EQ(h.ledgerGlobalEntries(), 0);
  EXPECT_DOUBLE_EQ(
      *h.arena().asDouble(*fieldValue(h.arena(), h.vd(), cal, kCalibAlpha)),
      1.5);
  EXPECT_DOUBLE_EQ(
      *h.arena().asDouble(*fieldValue(h.arena(), h.vd(), cal, kCalibBeta)),
      2.5);

  // Pre-reset observation refuses ExpiredLabel.
  EXPECT_EQ(h.applyCode(makeLabel(kP1, obsIds[0], "post-old", 1, 0.5)),
            "ExpiredLabel");

  // Post-reset observation + new label yields prior + new label only, and the
  // 64 old-epoch entries no longer count against ledger_cap.
  auto oPost = h.reading(kP1, "post", 9.0);
  ASSERT_EQ(h.observe(oPost)->kind, IngestOutcome::Kind::Committed);
  ASSERT_EQ(h.applyCode(makeLabel(kP1, oPost.eventId, "post-0", 1, 0.75)),
            "Committed");
  EXPECT_DOUBLE_EQ(
      *h.arena().asDouble(*fieldValue(h.arena(), h.vd(), cal, kCalibAlpha)),
      1.5 + 0.75);
  EXPECT_DOUBLE_EQ(
      *h.arena().asDouble(*fieldValue(h.arena(), h.vd(), cal, kCalibBeta)),
      2.5);
  EXPECT_EQ(h.ledgerGlobalEntries(), 1);
}

TEST(VagentEpistemicLedger,
     ResumeUpgradeBitEqualParityAndFull256LedgerCheckpoint) {
  LedgerHost a;
  a.start();
  // Populate 4 sources × 64 entries = 256 entries (full P2-5 global cap!)
  // under default epistemic_cells (24,576) and value_operations (65,536).
  // Reusing 1 key ("k0") with history=4 trims older retired records while
  // keeping all 64 labels on CalibrationRecord.ledger (`i4-d2-design.md` §5.4).
  for (int s = 1; s <= 4; ++s) {
    const auto p = principalHex(s);
    a.bind(p);
    for (int i = 0; i < 64; ++i) {
      auto o = a.reading(p, "k0", 1.0 + i);
      ASSERT_EQ(a.observe(o)->kind, IngestOutcome::Kind::Committed);
      const double q =
          (i % 3 == 0) ? 0.3 : (i % 3 == 1 ? 0.7 : 0.1234567890123456);
      ASSERT_EQ(
          a.applyCode(makeLabel(
              p, o.eventId, "e-" + std::to_string(s) + "-" + std::to_string(i),
              i % 2, q, std::nullopt,
              (s == 1 && i == 0)
                  ? std::optional<std::vector<double>>{{0.1, 0.2, 0.3, 0.4}}
                  : std::nullopt)),
          "Committed");
    }
  }
  EXPECT_EQ(a.ledgerGlobalEntries(), kDefaultEpistemicLedgerGlobalCap);
  EXPECT_LE(*a.ex().epistemicCells(a.pid), kDefaultEpistemicCells);

  const auto calA       = *a.firstCalib(principalHex(1));
  const auto alphaBitsA = std::bit_cast<std::uint64_t>(
      *a.arena().asDouble(*fieldValue(a.arena(), a.vd(), calA, kCalibAlpha)));
  const auto betaBitsA = std::bit_cast<std::uint64_t>(
      *a.arena().asDouble(*fieldValue(a.arena(), a.vd(), calA, kCalibBeta)));
  const auto digestA = epistemicStateDigest(a.arena(), a.agent(), a.owned(),
                                            DigestMode::ModuloClock);

  // Checkpoint + resume onto fresh host B at full 256-entry global cap.
  const auto saved = a.ex().checkpoint(a.pid);
  ASSERT_TRUE(saved) << toString(saved.error());

  auto progB = CompiledProgram::fromSource(kWallProgram);
  ASSERT_TRUE(progB) << progB.error();
  LocalHost hostB(std::move(*progB));
  const auto resumed = hostB.executor().resume(*saved);
  ASSERT_TRUE(resumed) << toString(resumed.error());
  hostB.pump();
  const auto &ctxB  = *hostB.executor().context(*resumed);
  auto &arenaB      = const_cast<zigzag::ArenaManifold &>(ctxB.arena);
  const auto dimsB  = registerDimensions(arenaB);
  const auto vdB    = valueDims(ctxB.core);
  const auto &coreB = ctxB.core.dims();
  const OwnedGraphDims ownedB{.vars      = coreB.vars,
                              .values    = coreB.values,
                              .grab      = coreB.grab,
                              .step      = coreB.step,
                              .clone     = coreB.clone,
                              .clause    = coreB.clause,
                              .source    = dimsB.source,
                              .belief    = dimsB.belief,
                              .trust     = dimsB.trust,
                              .epistemic = dimsB.epistemic};
  const auto digestB =
      epistemicStateDigest(arenaB, *hostB.executor().agentCell(*resumed),
                           ownedB, DigestMode::ModuloClock);
  EXPECT_EQ(digestB, digestA);

  CellRef calB = zigzag::noCell;
  for (const auto p : zigzag::rankAfter(
           arenaB, *hostB.executor().agentCell(*resumed), dimsB.trust)) {
    if (arenaB.textOf(p) != principalHex(1)) continue;
    for (const auto c : zigzag::rankAfter(arenaB, p, dimsB.epistemic)) {
      if (arenaB.textOf(c) == kCalibRecordName) {
        calB = c;
        break;
      }
    }
  }
  ASSERT_NE(calB, zigzag::noCell);
  EXPECT_EQ(std::bit_cast<std::uint64_t>(
                *arenaB.asDouble(*fieldValue(arenaB, vdB, calB, kCalibAlpha))),
            alphaBitsA);
  EXPECT_EQ(std::bit_cast<std::uint64_t>(
                *arenaB.asDouble(*fieldValue(arenaB, vdB, calB, kCalibBeta))),
            betaBitsA);

  // Live schema upgrade on host A within 32 KiB upgrade scratch cap.
  auto nextProg = CompiledProgram::fromSource(std::string(kWallProgram) + "\n");
  ASSERT_TRUE(nextProg) << nextProg.error();
  auto held = a.host->retainProgram(std::move(*nextProg));
  ASSERT_TRUE(held);
  a.host->pump();
  a.ex().drainNotifications();
  const auto upgraded = a.host->upgrade(a.pid, held);
  ASSERT_TRUE(upgraded) << toString(upgraded.error());
  a.host->pump();
  EXPECT_EQ(epistemicStateDigest(a.arena(), a.agent(), a.owned(),
                                 DigestMode::ModuloClock),
            digestA);
}

TEST(VagentEpistemicLedger, M8SegmentEvictionRefusesExpiredLabel) {
  struct SimClock {
    std::int64_t steady{std::chrono::duration_cast<std::chrono::nanoseconds>(
                            std::chrono::steady_clock::now().time_since_epoch())
                            .count()};
    std::int64_t wall{std::chrono::duration_cast<std::chrono::nanoseconds>(
                          std::chrono::system_clock::now().time_since_epoch())
                          .count()};
    void advance(std::chrono::nanoseconds dt) {
      steady += dt.count();
      wall += dt.count();
    }
    void suspend(std::chrono::nanoseconds dt) { wall += dt.count(); }
    AgentClock agentClock() {
      return {.wall =
                  [this] {
                    return std::chrono::system_clock::time_point(
                        std::chrono::system_clock::duration(wall));
                  },
              .steady =
                  [this] {
                    return std::chrono::steady_clock::time_point(
                        std::chrono::steady_clock::duration(steady));
                  }};
    }
  } sim;

  AgentSettings ms;
  ms.epistemic.clockLineage = 2;
  LedgerHost mh;
  mh.start(kMappedProgram, ms, sim.agentClock());
  mh.bind(kP1);

  // Observe mo1 inside segment 0 (start_steady == 0.0).
  auto mo1 = mh.reading(kP1, "m-seg0", 1.0, "actor_mapped");
  ASSERT_EQ(mh.observe(mo1)->kind, IngestOutcome::Kind::Committed);
  const double mo1Acq = *mh.arena().asDouble(*fieldValue(
      mh.arena(), mh.vd(), *mh.findObs(kP1, mo1.eventId), kObsAcquiredAt));

  // First suspend creates segment 1 starting at T0 (while mo1Acq < T0).
  sim.suspend(std::chrono::seconds(1));
  mh.host->pump();
  sim.advance(std::chrono::milliseconds(500));

  // Observe mo2 inside segment 1 (after T0, before segment 2's start).
  auto mo2 = mh.reading(kP1, "m-seg1", 2.0, "actor_mapped");
  setAcquiredAt(mo2, static_cast<double>(sim.steady) / 1e9 - 0.1);
  ASSERT_EQ(mh.observe(mo2)->kind, IngestOutcome::Kind::Committed);
  const double mo2Acq = *mh.arena().asDouble(*fieldValue(
      mh.arena(), mh.vd(), *mh.findObs(kP1, mo2.eventId), kObsAcquiredAt));

  // Second suspend creates segment 2 and evicts segment 0 (clockLineage = 2).
  sim.suspend(std::chrono::seconds(1));
  mh.host->pump();

  const auto rb1 =
      mh.ex().requestClockRebase(mh.pid, mh.ex().clockInstance(), mo1Acq);
  ASSERT_TRUE(rb1);
  const auto rb2 =
      mh.ex().requestClockRebase(mh.pid, mh.ex().clockInstance(), mo2Acq);
  ASSERT_TRUE(rb2);
  mh.host->pump();
  ASSERT_TRUE(mh.ex().clockRebaseResult(*rb1));
  EXPECT_EQ(mh.ex().clockRebaseResult(*rb1)->status,
            AgentExecutor::ClockRebase::Status::SegmentGone);
  ASSERT_TRUE(mh.ex().clockRebaseResult(*rb2));
  EXPECT_EQ(mh.ex().clockRebaseResult(*rb2)->status,
            AgentExecutor::ClockRebase::Status::Rebased);

  // Evicted segment -> ExpiredLabel, while retained segment within horizon
  // still commits!
  EXPECT_EQ(mh.applyCode(makeLabel(kP1, mo1.eventId, "lbl-gone", 1, 0.8)),
            "ExpiredLabel");
  EXPECT_EQ(mh.applyCode(makeLabel(kP1, mo2.eventId, "lbl-kept", 1, 0.8)),
            "Committed");
}

TEST(VagentEpistemicLedger,
     TranslatorRejectsCorruptedLedgerEntriesAndCounterMismatch) {
  auto intoProg = CompiledProgram::fromSource(kWallProgram);
  ASSERT_TRUE(intoProg);
  const auto schema = intoProg->upgradeSchema();

  const auto checkRejected = [&](auto &&corrupt,
                                 std::string_view expectedSubject) {
    LedgerHost h;
    h.start(kWallProgram);
    h.bind(kP1);
    for (int i = 0; i < 2; ++i) {
      auto o = h.reading(kP1, "k" + std::to_string(i), 1.0 + i);
      ASSERT_EQ(h.observe(o)->kind, IngestOutcome::Kind::Committed);
      ASSERT_EQ(h.applyCode(makeLabel(kP1, o.eventId, "e-" + std::to_string(i),
                                      1, 0.5)),
                "Committed");
    }
    corrupt(h);
    for (const auto disp : {Disposition::Resume, Disposition::Upgrade}) {
      const PlanRequest req{.disposition = disp,
                            .route       = disp == Disposition::Resume
                                               ? TransferRoute::Resume
                                               : TransferRoute::UpgradeSchema,
                            .from        = h.arena(),
                            .fromAgent   = h.agent(),
                            .fromDims    = h.owned(),
                            .intoSchema  = schema,
                            .registry    = TranslatorRegistry::of(true)};
      const auto plan = planTranslation(req);
      ASSERT_FALSE(plan) << "expected StateInconsistent for "
                         << expectedSubject;
      EXPECT_EQ(plan.error().code, TransferCode::StateInconsistent);
      EXPECT_EQ(plan.error().detail.subject, std::string(expectedSubject));
    }
  };

  // Non-ascending ordinal across consecutive LabelLedgerEntry records.
  checkRejected(
      [](LedgerHost &h) {
        const auto entries = h.ledgerEntries(*h.firstCalib(kP1));
        ASSERT_EQ(entries.size(), 2U);
        const auto ord1 =
            fieldValue(h.arena(), h.vd(), entries[1], kLedgerOrdinal);
        ASSERT_TRUE(ord1);
        zigzag::expectWritten(h.arena().setValueBits(
            *ord1, xanadu::ValueKind::Int64,
            std::bit_cast<std::uint64_t>(std::int64_t{0})));
      },
      kCalibLedger);

  // q <= 0 on a carried LabelLedgerEntry.
  checkRejected(
      [](LedgerHost &h) {
        const auto entries = h.ledgerEntries(*h.firstCalib(kP1));
        ASSERT_EQ(entries.size(), 2U);
        const auto q0 = fieldValue(h.arena(), h.vd(), entries[0], kLedgerQ);
        ASSERT_TRUE(q0);
        zigzag::expectWritten(h.arena().setValueBits(
            *q0, xanadu::ValueKind::Double, std::bit_cast<std::uint64_t>(0.0)));
      },
      kLedgerQ);

  // q == NaN on a carried LabelLedgerEntry.
  checkRejected(
      [](LedgerHost &h) {
        const auto entries = h.ledgerEntries(*h.firstCalib(kP1));
        ASSERT_EQ(entries.size(), 2U);
        const auto q0 = fieldValue(h.arena(), h.vd(), entries[0], kLedgerQ);
        ASSERT_TRUE(q0);
        zigzag::expectWritten(h.arena().setValueBits(
            *q0, xanadu::ValueKind::Double,
            std::bit_cast<std::uint64_t>(
                std::numeric_limits<double>::quiet_NaN())));
      },
      kLedgerQ);

  // EpistemicLedgerCounter.entries mismatch against sum of calibration counts.
  checkRejected(
      [](LedgerHost &h) {
        for (const auto rec :
             zigzag::rankAfter(h.arena(), h.agent(), h.dims().epistemic)) {
          if (h.arena().textOf(rec) != kLedgerCounterRecordName) continue;
          const auto ent =
              fieldValue(h.arena(), h.vd(), rec, kLedgerCounterField);
          ASSERT_TRUE(ent);
          zigzag::expectWritten(h.arena().setValueBits(
              *ent, xanadu::ValueKind::Int64,
              std::bit_cast<std::uint64_t>(std::int64_t{1})));
          return;
        }
        FAIL() << "missing EpistemicLedgerCounter";
      },
      kLedgerCounterRecordName);
}

TEST(VagentEpistemicLedger, RejectsEmptyIdentifiersAndDuplicateEffectiveIds) {
  LedgerHost h;
  h.start(kWallProgram);
  h.bind(kP1);

  std::vector<std::string> obsIds;
  for (int i = 0; i < 3; ++i) {
    auto o = h.reading(kP1, "k" + std::to_string(i), 1.0 + i);
    obsIds.push_back(o.eventId);
    ASSERT_EQ(h.observe(o)->kind, IngestOutcome::Kind::Committed);
  }

  // Empty target_obs_id, effective_id, or evidence_ref refuses
  // InvalidEpistemicState.
  EXPECT_EQ(h.applyCode(makeLabel(kP1, "", "e-empty-obs", 1, 0.5)),
            "InvalidEpistemicState");
  EXPECT_EQ(h.applyCode(makeLabel(kP1, obsIds[0], "", 1, 0.5)),
            "InvalidEpistemicState");
  {
    auto r        = makeLabel(kP1, obsIds[0], "e-empty-ev", 1, 0.5);
    r.evidenceRef = "";
    EXPECT_EQ(h.applyCode(std::move(r)), "InvalidEpistemicState");
  }

  ASSERT_EQ(h.applyCode(makeLabel(kP1, obsIds[0], "e-0", 1, 0.5)), "Committed");
  ASSERT_EQ(h.applyCode(makeLabel(kP1, obsIds[1], "e-1", 1, 0.5)), "Committed");

  // Append on a fresh observation with duplicate effective_id refuses
  // VerificationConflict.
  EXPECT_EQ(h.applyCode(makeLabel(kP1, obsIds[2], "e-0", 1, 0.5)),
            "VerificationConflict");

  // Replacement with effective_id == predecessor refuses VerificationConflict.
  EXPECT_EQ(h.applyCode(makeLabel(kP1, obsIds[0], "e-0", 0, 0.5, "e-0")),
            "VerificationConflict");

  // Replacement with effective_id colliding with another entry (after or before
  // the replaced entry in record.ledger) refuses VerificationConflict.
  EXPECT_EQ(h.applyCode(makeLabel(kP1, obsIds[0], "e-1", 0, 0.5, "e-0")),
            "VerificationConflict");
  EXPECT_EQ(h.applyCode(makeLabel(kP1, obsIds[1], "e-0", 0, 0.5, "e-1")),
            "VerificationConflict");

  const auto entries = h.ledgerEntries(*h.firstCalib(kP1));
  ASSERT_EQ(entries.size(), 2U);
  EXPECT_EQ(h.arena().textOf(
                *fieldValue(h.arena(), h.vd(), entries[0], kLedgerEffectiveId)),
            "e-0");
  EXPECT_EQ(h.arena().textOf(
                *fieldValue(h.arena(), h.vd(), entries[1], kLedgerEffectiveId)),
            "e-1");
}

} // namespace
