/**
 * @file vagent_epistemic_calibration_test.cpp
 * @brief P19 I4-1b: CalibrationRecord envelope, A22 incarnation independence,
 *        forced hash-collision lookup, P2-4 O(1) reset, EpistemicStateVersion
 *        writer table, A24 pruning guard, ML-5 frozen stamp, m7/ML-7 epoch
 *        upgrade, and bit-equal translation.
 */
#include <gtest/gtest.h>

#include <algorithm>
#include <bit>
#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

#include "common/xanadu/vagent/runtime/epistemic_abi_calibration.hpp"
#include "common/xanadu/vagent/runtime/epistemic_abi_health.hpp"
#include "common/xanadu/vagent/runtime/epistemic_abi_liveness.hpp"
#include "common/xanadu/vagent/runtime/epistemic_abi_policy.hpp"
#include "common/xanadu/vagent/runtime/epistemic_health.hpp"
#include "common/xanadu/vagent/runtime/epistemic_shape.hpp"
#include "common/xanadu/vagent/runtime/epistemic_translate.hpp"
#include "common/xanadu/vagent/runtime/health_grants.hpp"
#include "common/xanadu/vagent/runtime/program.hpp"
#include "common/xanadu/vagent/runtime/runtime_abi.hpp"
#include "common/xanadu/zigzag/cell_views.hpp"
#include "epistemic_invariants.hpp"
#include "epistemic_time.hpp"

namespace {

using namespace xanadu::vagent::runtime;
using xanadu::identity::ActorPid;
using zigzag::CellRef;
using zigzag::DimVector;

constexpr std::string_view kProgram = R"vagent(
predicate at(key who: Str, x: Float)
  arbitrated by truest(model: "beta_reputation", min_confidence: 0.5,
    prior_alpha: 1.5, prior_beta: 2.5, clock: "wall", max_age: 10s,
    cluster_tolerance: 0.5, frame: "enu", units: "m",
    min_variance: 0.0001, max_variance: 100.0)
agent A {
  var adds: Int := 0
  on +at(?w, ?x) { adds := adds + 1 }
}
)vagent";

const std::string kP1(64, '1');
const std::string kP2(64, '2');
const std::string kP3(64, '3');
const std::string kIssuer(64, 'e');

double wallSeconds() {
  return std::chrono::duration<double>(
             std::chrono::system_clock::now().time_since_epoch())
      .count();
}

struct CalibHost {
  std::optional<LocalHost> host;
  ActorPid pid;

  void start(std::string_view src = kProgram, LocalHost::Options opts = {}) {
    auto prog = CompiledProgram::fromSource(src);
    ASSERT_TRUE(prog) << prog.error();
    host.emplace(std::move(*prog), std::move(opts));
    const auto launched = host->launch("A", "a");
    ASSERT_TRUE(launched);
    pid = *launched;
    host->pump();
    host->executor().setWallClockSynchronised(true);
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

  void
  bind(const std::string &principal, std::uint64_t inc = 1,
       std::optional<std::chrono::milliseconds> freezeWindow = std::nullopt,
       std::optional<double> freezeMinChange                 = std::nullopt,
       std::optional<std::chrono::milliseconds> heartbeat    = std::nullopt) {
    EpistemicSourceGrant g{"sensor:" + principal, principal, inc, "at",
                           std::chrono::hours(1)};
    g.heartbeat       = heartbeat;
    g.freezeWindow    = freezeWindow;
    g.freezeMinChange = freezeMinChange;
    ASSERT_TRUE(ex().bindSource(pid, g));
    host->pump();
  }

  CheckedObservation reading(const std::string &principal, std::string key,
                             std::uint64_t seq, double x,
                             std::uint64_t inc = 1) {
    CheckedObservation o;
    o.principal   = principal;
    o.incarnation = inc;
    o.eventId     = key + "-" + std::to_string(seq);
    o.sequence    = seq;
    o.predicate   = "at";
    o.tuple       = {WireValue::text(std::move(key)), WireValue::real(x)};
    setTimes(o, wallSeconds() - 1.0 + 0.01 * static_cast<double>(seq), 0.01);
    o.clockBasis = "wall";
    o.frame      = "enu";
    o.units      = "m";
    o.variance   = 0.25;
    return o;
  }

  std::optional<IngestOutcome> observe(const CheckedObservation &o) {
    const auto rcpt = ex().observe(pid, o);
    host->pump();
    if (!rcpt) return std::nullopt;
    return ex().ingestOutcome(pid, o.principal, o.incarnation, o.eventId);
  }

  std::optional<CellRef> profile(const std::string &principal) {
    for (const auto p : zigzag::rankAfter(arena(), agent(), dims().trust))
      if (arena().textOf(p) == principal) return p;
    return std::nullopt;
  }

  std::vector<CellRef> calibrations(CellRef prof) {
    std::vector<CellRef> out;
    for (const auto c : zigzag::rankAfter(arena(), prof, dims().epistemic))
      if (arena().textOf(c) == kCalibRecordName) out.push_back(c);
    return out;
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

  std::optional<std::int64_t> turnCounter() {
    for (const auto c : zigzag::rankAfter(arena(), agent(), dims().epistemic)) {
      if (arena().textOf(c) == kTurnCounterRecordName) {
        const auto v = fieldValue(arena(), vd(), c, kTurnCounterField);
        return v ? arena().asInt64(*v) : std::nullopt;
      }
    }
    return std::nullopt;
  }

  std::size_t subgraphCells(CellRef root) {
    std::unordered_set<CellRef> seen{root};
    std::vector<CellRef> stack{root};
    const auto &core = ctx().core.dims();
    while (!stack.empty()) {
      const auto c = stack.back();
      stack.pop_back();
      for (const auto d : {core.vars, core.values, core.grab, core.step}) {
        if (const auto nxt = arena().linked(c, d)) {
          if (seen.insert(*nxt).second) stack.push_back(*nxt);
        }
      }
    }
    return seen.size();
  }

  std::string act(const std::string &principal, HealthAction action) {
    static int gseq = 0;
    EpistemicHealthGrant g{"calib-grant-" + std::to_string(++gseq),
                           *HealthIssuer::fromPrincipal(kIssuer),
                           {principal},
                           {HealthActionKind::Isolate,
                            HealthActionKind::Degrade, HealthActionKind::Clear,
                            HealthActionKind::Reset},
                           std::chrono::hours(1),
                           32};
    const auto tok = ex().grantHealth(pid, g);
    EXPECT_TRUE(tok);
    const auto rcpt = ex().healthAction(pid, {*tok, principal, action});
    EXPECT_TRUE(rcpt);
    host->pump();
    const auto view = ex().healthOutcome(pid, *rcpt);
    if (view.state != HealthOutcomeView::State::Known || view.items.empty())
      return "NoChange";
    switch (view.items.front().outcome.kind) {
    case IngestOutcome::Kind::Pending:
      return "Pending";
    case IngestOutcome::Kind::Committed:
      return "Committed";
    case IngestOutcome::Kind::Duplicate:
      return "Duplicate";
    case IngestOutcome::Kind::NoChange:
      return "NoChange";
    case IngestOutcome::Kind::Refused:
      return view.items.front().outcome.code.value_or("Refused");
    }
    return "Unknown";
  }
};

TEST(VagentEpistemicCalibration,
     CreationCosts31CellsAndIncarnationAutoAdvancePreservesCalibration) {
  CalibHost h;
  h.start();
  h.bind(kP1, 1);
  ASSERT_EQ(h.observe(h.reading(kP1, "k1", 1, 1.0, 1))->kind,
            IngestOutcome::Kind::Committed);

  const auto prof = *h.profile(kP1);
  const auto cals = h.calibrations(prof);
  ASSERT_EQ(cals.size(), 1U);
  const auto cal = cals.front();
  EXPECT_EQ(h.subgraphCells(cal), static_cast<std::size_t>(kCalibBaseCells));

  const auto fInt = [&](std::string_view name) {
    const auto v = fieldValue(h.arena(), h.vd(), cal, name);
    return v ? h.arena().asInt64(*v) : std::nullopt;
  };
  const auto fReal = [&](std::string_view name) {
    const auto v = fieldValue(h.arena(), h.vd(), cal, name);
    return v ? h.arena().asDouble(*v) : std::nullopt;
  };
  EXPECT_EQ(fReal(kCalibAlpha), 1.5);
  EXPECT_EQ(fReal(kCalibBeta), 2.5);
  EXPECT_EQ(fInt(kCalibCalibrationEpoch), 0);
  EXPECT_EQ(fInt(kCalibModelEpoch), 0);
  EXPECT_EQ(fInt(kCalibFeatureSchema), 0);
  EXPECT_EQ(fInt(kCalibLabelCount), 0);
  EXPECT_EQ(fInt(kCalibNextOrdinal), 0);
  EXPECT_EQ(fInt(kCalibLedgerCells), 0);
  EXPECT_EQ(fInt(kCalibCountedCodesVersion), kHealthRefusalCodesVersion);

  // Simulate learned state on the calibration record (`alpha`, `label_count`).
  setField(h.arena(), h.vd(), cal, kCalibAlpha, h.arena().makeScalarCell(7.25));
  setField(h.arena(), h.vd(), cal, kCalibLabelCount,
           h.arena().makeScalarCell(std::int64_t{3}));

  // A22: advancing incarnation must reuse the same CalibrationRecord and
  // re-home the retired observation chain under `cal + d.trust`.
  h.bind(kP1, 2);
  ASSERT_EQ(h.observe(h.reading(kP1, "k1", 2, 2.0, 2))->kind,
            IngestOutcome::Kind::Committed);

  const auto after = h.calibrations(prof);
  ASSERT_EQ(after.size(), 1U);
  EXPECT_EQ(after.front(), cal);
  EXPECT_EQ(fReal(kCalibAlpha), 7.25);
  EXPECT_EQ(fInt(kCalibLabelCount), 3);

  const auto retired = zigzag::rankAfter(h.arena(), cal, h.dims().trust) |
                       std::ranges::to<std::vector<CellRef>>();
  ASSERT_EQ(retired.size(), 1U);
  const auto st = fieldValue(h.arena(), h.vd(), retired.front(), kObsStatus);
  ASSERT_TRUE(st);
  EXPECT_EQ(h.arena().textOf(*st), kObsStatusRetired);
  const auto rb = fieldValue(h.arena(), h.vd(), retired.front(), kObsRetiredBy);
  ASSERT_TRUE(rb);
  EXPECT_EQ(h.arena().textOf(*rb), kRetiredByAdvance);
}

TEST(VagentEpistemicCalibration, ForcedHashCollisionChecksAllSixKeyFields) {
  CalibHost h;
  h.start();
  h.bind(kP1, 1);
  ASSERT_EQ(h.observe(h.reading(kP1, "k1", 1, 1.0, 1))->kind,
            IngestOutcome::Kind::Committed);

  const auto prof = *h.profile(kP1);
  const auto cal0 = h.calibrations(prof).front();
  const auto kh0  = fieldValue(h.arena(), h.vd(), cal0, kCalibKeyHash);
  ASSERT_TRUE(kh0);
  const auto expectedHash = h.arena().textOf(*kh0);

  // Move `cal0` to `model_epoch = 1` while leaving its `key_hash` equal to
  // epoch 0's hash (forced hash collision!). Ingestion for `model_epoch = 0`
  // must reject the colliding record and create a fresh epoch-0 record.
  setField(h.arena(), h.vd(), cal0, kCalibModelEpoch,
           h.arena().makeScalarCell(std::int64_t{1}));

  ASSERT_EQ(h.observe(h.reading(kP1, "k1", 2, 2.0, 1))->kind,
            IngestOutcome::Kind::Committed);

  const auto after = h.calibrations(prof);
  ASSERT_EQ(after.size(), 2U);
  const auto ep0 = fieldValue(h.arena(), h.vd(), after[0], kCalibModelEpoch);
  const auto ep1 = fieldValue(h.arena(), h.vd(), after[1], kCalibModelEpoch);
  ASSERT_TRUE(ep0 && ep1);
  EXPECT_EQ(h.arena().asInt64(*ep0), 1);
  EXPECT_EQ(h.arena().asInt64(*ep1), 0);
  const auto kh1 = fieldValue(h.arena(), h.vd(), after[1], kCalibKeyHash);
  ASSERT_TRUE(kh1);
  EXPECT_EQ(h.arena().textOf(*kh1), expectedHash);
}

TEST(VagentEpistemicCalibration, P2_4O1ResetMovesEpochAndResetsCalibration) {
  CalibHost h;
  h.start();
  h.bind(kP1, 1);
  ASSERT_EQ(h.observe(h.reading(kP1, "k1", 1, 1.0, 1))->kind,
            IngestOutcome::Kind::Committed);

  const auto prof = *h.profile(kP1);
  const auto cal  = h.calibrations(prof).front();
  setField(h.arena(), h.vd(), cal, kCalibAlpha, h.arena().makeScalarCell(9.0));
  setField(h.arena(), h.vd(), cal, kCalibBeta, h.arena().makeScalarCell(4.0));
  setField(h.arena(), h.vd(), cal, kCalibLabelCount,
           h.arena().makeScalarCell(std::int64_t{5}));
  setField(h.arena(), h.vd(), cal, kCalibNextOrdinal,
           h.arena().makeScalarCell(std::int64_t{7}));
  setField(h.arena(), h.vd(), cal, kCalibLedgerCells,
           h.arena().makeScalarCell(std::int64_t{145}));
  // Seed an `EpistemicLedgerCounter` on `agent + d.epistemic`.
  const auto lc = h.arena().makeCell(kLedgerCounterRecordName);
  appendToRank(h.arena(), h.agent(), h.dims().epistemic, lc);
  setField(h.arena(), h.vd(), lc, kLedgerCounterField,
           h.arena().makeScalarCell(std::int64_t{12}));

  ASSERT_EQ(h.act(kP1, Isolate{"op_iso"}), "Committed");
  ASSERT_EQ(h.act(kP1, Reset{0}), "Committed");

  const auto fInt = [&](std::string_view name) {
    const auto v = fieldValue(h.arena(), h.vd(), cal, name);
    return v ? h.arena().asInt64(*v) : std::nullopt;
  };
  const auto fReal = [&](std::string_view name) {
    const auto v = fieldValue(h.arena(), h.vd(), cal, name);
    return v ? h.arena().asDouble(*v) : std::nullopt;
  };
  EXPECT_EQ(fInt(kCalibCalibrationEpoch), 1);
  EXPECT_EQ(fInt(kCalibLabelCount), 0);
  EXPECT_EQ(fInt(kCalibNextOrdinal), 0);
  EXPECT_EQ(fInt(kCalibLedgerCells), 0);
  EXPECT_EQ(fReal(kCalibAlpha), 1.5);
  EXPECT_EQ(fReal(kCalibBeta), 2.5);
  const auto ledgerVal = fieldValue(h.arena(), h.vd(), lc, kLedgerCounterField);
  ASSERT_TRUE(ledgerVal);
  EXPECT_EQ(h.arena().asInt64(*ledgerVal), 7);
  const auto kh  = fieldValue(h.arena(), h.vd(), cal, kCalibKeyHash);
  const auto dom = fieldValue(h.arena(), h.vd(), cal, kCalibDomain);
  ASSERT_TRUE(kh && dom);
  EXPECT_EQ(h.arena().textOf(*kh),
            calibrationKeyHash(kP1, "at", h.arena().textOf(*dom), 1, 0, 0));
}

TEST(VagentEpistemicCalibration, StateVersionBumpsOnlyOnSemanticMutations) {
  CalibHost h;
  h.start();
  EXPECT_EQ(h.stateVersion(), 0);
  EXPECT_FALSE(h.turnCounter());
  EXPECT_FALSE(probeEpistemicState(h.arena(), h.agent(), h.owned()).populated);

  // Fresh bind with no prior profile leaves state version at 0; turn counter
  // starts counting committed turns.
  h.bind(kP1, 1);
  EXPECT_EQ(h.stateVersion(), 0);
  EXPECT_GE(*h.turnCounter(), 1);

  // 1. Ingestion commit (+1).
  auto v        = *h.stateVersion();
  const auto r1 = h.reading(kP1, "k1", 1, 1.0, 1);
  ASSERT_EQ(h.observe(r1)->kind, IngestOutcome::Kind::Committed);
  EXPECT_EQ(*h.stateVersion(), v + 1);

  // Duplicate observation (+0; outcome log retains Committed while stat
  // counts Duplicate).
  v = *h.stateVersion();
  ASSERT_EQ(h.observe(r1)->kind, IngestOutcome::Kind::Committed);
  EXPECT_EQ(h.ex().stat(h.pid, std::string(kStatRefusedPrefix) +
                                   std::string(kTurnResultDuplicate)),
            1U);
  EXPECT_EQ(*h.stateVersion(), v);

  // 2. Bare R/N drift via content refusal while staying NOMINAL (+0).
  for (std::uint64_t seq = 2; seq <= 4; ++seq) {
    auto bad  = h.reading(kP1, "k1", seq, 1.0, 1);
    bad.frame = "ned";
    ASSERT_FALSE(h.observe(bad));
  }
  EXPECT_EQ(*h.stateVersion(), v);

  // 3. Derived health state class change NOMINAL -> SUSPECT (+1) once
  // min_events (8) and suspect_fraction (0.25) are crossed.
  for (std::uint64_t seq = 5; seq <= 12; ++seq) {
    auto bad  = h.reading(kP1, "k1", seq, 1.0, 1);
    bad.frame = "ned";
    ASSERT_FALSE(h.observe(bad));
  }
  EXPECT_EQ(h.ex().sourceHealth(h.pid, kP1)->state, HealthState::Suspect);
  EXPECT_EQ(*h.stateVersion(), v + 1);

  // Further refusals while already SUSPECT (+0).
  v = *h.stateVersion();
  {
    auto bad  = h.reading(kP1, "k1", 13, 1.0, 1);
    bad.frame = "ned";
    ASSERT_FALSE(h.observe(bad));
  }
  EXPECT_EQ(*h.stateVersion(), v);

  // 4. Health actions: degrade (+1), clear (+1), NoChange (+0), isolate (+1),
  // reset (+1).
  EXPECT_EQ(h.act(kP1, Degrade{"op_deg"}), "Committed");
  EXPECT_EQ(*h.stateVersion(), v + 1);
  EXPECT_EQ(h.act(kP1, Clear{"op_deg"}), "Committed");
  EXPECT_EQ(*h.stateVersion(), v + 2);
  EXPECT_EQ(h.act(kP1, Clear{"op_deg"}), "NoChange");
  EXPECT_EQ(*h.stateVersion(), v + 2);
  EXPECT_EQ(h.act(kP1, Isolate{"iso"}), "Committed");
  EXPECT_EQ(*h.stateVersion(), v + 3);
  EXPECT_EQ(h.act(kP1, Reset{0}), "Committed");
  EXPECT_EQ(*h.stateVersion(), v + 4);

  // 5. Digest ignores EpistemicStateVersion, and resume resets it to 0.
  const auto dig   = epistemicStateDigest(h.arena(), h.agent(), h.owned(),
                                          DigestMode::ModuloClock);
  const auto saved = h.ex().checkpoint(h.pid);
  ASSERT_TRUE(saved);
  CalibHost resumed;
  auto prog = CompiledProgram::fromSource(kProgram);
  ASSERT_TRUE(prog);
  resumed.host.emplace(std::move(*prog));
  const auto rpid = resumed.ex().resume(*saved);
  ASSERT_TRUE(rpid);
  resumed.pid = *rpid;
  resumed.host->pump();
  EXPECT_EQ(resumed.stateVersion(), 0);
  EXPECT_EQ(epistemicStateDigest(resumed.arena(), resumed.agent(),
                                 resumed.owned(), DigestMode::ModuloClock),
            dig);
}

TEST(VagentEpistemicCalibration, A24PruningGuardRefusesLearnedProfiles) {
  auto setupTwoSources = [](auto mutateP1) {
    auto h = std::make_unique<CalibHost>();
    LocalHost::Options opts;
    opts.settings.epistemic.maxSources = 1;
    h->start(kProgram, opts);
    h->bind(kP1, 1);
    EXPECT_EQ(h->observe(h->reading(kP1, "k1", 1, 1.0, 1))->kind,
              IngestOutcome::Kind::Committed);
    const auto p1 = *h->profile(kP1);
    setField(h->arena(), h->vd(), p1, kProfileSilent,
             h->arena().makeScalarCell(true));
    mutateP1(*h, p1);
    h->ex().unbindSource(h->pid, kP1, "at");
    h->bind(kP2, 1);
    return h;
  };

  // Unmodified zero-evidence profile CAN be pruned when maxSources == 1.
  {
    auto h         = setupTwoSources([](CalibHost &, CellRef) {});
    const auto res = h->observe(h->reading(kP2, "k1", 1, 2.0, 1));
    ASSERT_TRUE(res);
    EXPECT_EQ(res->kind, IngestOutcome::Kind::Committed);
  }

  // Non-zero label_count refuses pruning (A24).
  {
    auto h         = setupTwoSources([](CalibHost &c, CellRef prof) {
      const auto cal = c.calibrations(prof).front();
      setField(c.arena(), c.vd(), cal, kCalibLabelCount,
                       c.arena().makeScalarCell(std::int64_t{1}));
    });
    const auto res = h->observe(h->reading(kP2, "k1", 1, 2.0, 1));
    ASSERT_TRUE(res);
    EXPECT_EQ(res->kind, IngestOutcome::Kind::Refused);
    EXPECT_EQ(res->code, kTurnResultEpistemicBudget);
  }

  // Non-prior alpha refuses pruning (A24).
  {
    auto h         = setupTwoSources([](CalibHost &c, CellRef prof) {
      const auto cal = c.calibrations(prof).front();
      setField(c.arena(), c.vd(), cal, kCalibAlpha,
                       c.arena().makeScalarCell(2.0));
    });
    const auto res = h->observe(h->reading(kP2, "k1", 1, 2.0, 1));
    ASSERT_TRUE(res);
    EXPECT_EQ(res->kind, IngestOutcome::Kind::Refused);
    EXPECT_EQ(res->code, kTurnResultEpistemicBudget);
  }

  // Non-prior beta refuses pruning (A24).
  {
    auto h         = setupTwoSources([](CalibHost &c, CellRef prof) {
      const auto cal = c.calibrations(prof).front();
      setField(c.arena(), c.vd(), cal, kCalibBeta,
                       c.arena().makeScalarCell(3.0));
    });
    const auto res = h->observe(h->reading(kP2, "k1", 1, 2.0, 1));
    ASSERT_TRUE(res);
    EXPECT_EQ(res->kind, IngestOutcome::Kind::Refused);
    EXPECT_EQ(res->code, kTurnResultEpistemicBudget);
  }

  // Non-zero calibration gate_events refuses pruning (A24).
  {
    auto h         = setupTwoSources([](CalibHost &c, CellRef prof) {
      const auto cal = c.calibrations(prof).front();
      setField(c.arena(), c.vd(), cal, kCalibGateEvents,
                       c.arena().makeScalarCell(1.0));
    });
    const auto res = h->observe(h->reading(kP2, "k1", 1, 2.0, 1));
    ASSERT_TRUE(res);
    EXPECT_EQ(res->kind, IngestOutcome::Kind::Refused);
    EXPECT_EQ(res->code, kTurnResultEpistemicBudget);
  }

  // Non-zero profile gate_events_fast refuses pruning (A24).
  {
    auto h         = setupTwoSources([](CalibHost &c, CellRef prof) {
      setField(c.arena(), c.vd(), prof, kProfileGateEventsFast,
                       c.arena().makeScalarCell(1.0));
    });
    const auto res = h->observe(h->reading(kP2, "k1", 1, 2.0, 1));
    ASSERT_TRUE(res);
    EXPECT_EQ(res->kind, IngestOutcome::Kind::Refused);
    EXPECT_EQ(res->code, kTurnResultEpistemicBudget);
  }

  // Non-zero profile gate_events_slow refuses pruning (A24).
  {
    auto h         = setupTwoSources([](CalibHost &c, CellRef prof) {
      setField(c.arena(), c.vd(), prof, kProfileGateEventsSlow,
                       c.arena().makeScalarCell(1.0));
    });
    const auto res = h->observe(h->reading(kP2, "k1", 1, 2.0, 1));
    ASSERT_TRUE(res);
    EXPECT_EQ(res->kind, IngestOutcome::Kind::Refused);
    EXPECT_EQ(res->code, kTurnResultEpistemicBudget);
  }
}

TEST(VagentEpistemicCalibration, LedgerCounterMarksAgentPopulated) {
  CalibHost h;
  h.start();
  EXPECT_FALSE(probeEpistemicState(h.arena(), h.agent(), h.owned()).populated);

  const auto lc = h.arena().makeCell(kLedgerCounterRecordName);
  appendToRank(h.arena(), h.agent(), h.dims().epistemic, lc);
  const auto val = h.arena().makeScalarCell(std::int64_t{0});
  setField(h.arena(), h.vd(), lc, kLedgerCounterField, val);
  EXPECT_FALSE(probeEpistemicState(h.arena(), h.agent(), h.owned()).populated);

  zigzag::expectWritten(h.arena().setContent(val, {}));
  zigzag::expectWritten(
      h.arena().setValueBits(val, xanadu::ValueKind::Int64, 1ULL));
  EXPECT_TRUE(probeEpistemicState(h.arena(), h.agent(), h.owned()).populated);
}

TEST(VagentEpistemicCalibration,
     StateVersionBumpsOnDeviceReportFreezeAndPrune) {
  struct SimClock {
    std::int64_t steady;
    std::int64_t wall;
    SimClock()
        : steady(std::chrono::duration_cast<std::chrono::nanoseconds>(
                     std::chrono::steady_clock::now().time_since_epoch())
                     .count()),
          wall(std::chrono::duration_cast<std::chrono::nanoseconds>(
                   std::chrono::system_clock::now().time_since_epoch())
                   .count()) {}
    void advanceMs(std::int64_t ms) {
      constexpr std::int64_t kNsPerMs = 1'000'000;
      steady += ms * kNsPerMs;
      wall += ms * kNsPerMs;
    }
    [[nodiscard]] std::chrono::steady_clock::time_point steadyPoint() const {
      return std::chrono::steady_clock::time_point(
          std::chrono::steady_clock::duration(steady));
    }
    [[nodiscard]] double wallSec() const {
      return static_cast<double>(wall) / 1e9;
    }
    AgentClock clock() {
      return {.wall =
                  [this] {
                    return std::chrono::system_clock::time_point(
                        std::chrono::system_clock::duration(wall));
                  },
              .steady = [this] { return steadyPoint(); }};
    }
  };

  // 1. Device report commits (`device_raise`, `device_clear`, `device_isolate`)
  //    bump EpistemicStateVersion, while non-semantic ops (`NoChange` clear and
  //    replay refusal) do not.
  {
    CalibHost h;
    LocalHost::Options opts;
    opts.settings.epistemic.reportIntervalMs = 0;
    h.start(kProgram, std::move(opts));
    ASSERT_TRUE(h.ex().setReportVocabulary(
        h.pid, ReportVocabulary{
                   {{"temp_high", ReportReasonKind::Degraded, false, false},
                    {"hw_fault", ReportReasonKind::Suspect, false, true}}}));
    h.bind(kP1, 1);

    auto submit = [&](std::uint64_t seq, ReportAction act, std::string code) {
      DeviceHealthReport rep{kP1, 1, seq, act, std::move(code)};
      const auto rcpt = h.ex().submitDeviceReport(h.pid, rep);
      h.host->pump();
      if (!rcpt) return std::optional<IngestOutcome>{};
      return h.ex().reportOutcome(h.pid, kP1, 1, seq);
    };

    auto v  = *h.stateVersion();
    auto r1 = submit(1, ReportAction::Raise, "temp_high");
    ASSERT_TRUE(r1 && r1->kind == IngestOutcome::Kind::Committed);
    EXPECT_EQ(*h.stateVersion(), v + 1);

    auto r2 = submit(2, ReportAction::Clear, "temp_high");
    ASSERT_TRUE(r2 && r2->kind == IngestOutcome::Kind::Committed);
    EXPECT_EQ(*h.stateVersion(), v + 2);

    // Clearing an already-absent code returns NoChange and must not bump.
    auto rNoChange = submit(3, ReportAction::Clear, "temp_high");
    ASSERT_TRUE(rNoChange && rNoChange->kind == IngestOutcome::Kind::NoChange);
    EXPECT_EQ(*h.stateVersion(), v + 2);

    // Replay below report_floor refuses without bumping (use unused seq 0).
    auto rReplay = submit(0, ReportAction::Raise, "temp_high");
    ASSERT_TRUE(rReplay && rReplay->kind == IngestOutcome::Kind::Refused);
    EXPECT_EQ(*h.stateVersion(), v + 2);

    // `device_isolate` (`Fail` + `isolates = true`) commits and bumps.
    auto r3 = submit(4, ReportAction::Fail, "hw_fault");
    ASSERT_TRUE(r3 && r3->kind == IngestOutcome::Kind::Committed);
    EXPECT_EQ(*h.stateVersion(), v + 3);
  }

  // 2. Freeze (`stream.frozen` false -> true), unconfirmed freeze (no-op),
  //    unfreeze on expiry, and inactive-profile prune transitions.
  {
    SimClock sim;
    CalibHost h;
    LocalHost::Options opts;
    opts.clock                         = sim.clock();
    opts.settings.epistemic.maxSources = 1;
    h.start(kProgram, std::move(opts));
    h.bind(kP1, 1, std::chrono::milliseconds(1000), 0.5,
           std::chrono::milliseconds(2000));

    const auto from  = sim.steadyPoint();
    const auto until = from + std::chrono::milliseconds(3000);
    ASSERT_TRUE(h.ex().declareExcitation(h.pid, "at", from, until));

    for (std::uint64_t seq = 1; seq <= 8; ++seq) {
      sim.advanceMs(100);
      auto o = h.reading(kP1, "k1", seq, 10.0, 1);
      setTimes(o, sim.wallSec() - 0.05, 0.01);
      ASSERT_EQ(h.observe(o)->kind, IngestOutcome::Kind::Committed);
    }

    // Window closes at +1000ms: `stream.frozen` transitions false -> true (+1).
    auto v = *h.stateVersion();
    sim.advanceMs(200);
    h.ex().tick();
    h.host->pump();
    ASSERT_TRUE(h.ex().sourceHealth(h.pid, kP1)->frozen);
    EXPECT_EQ(*h.stateVersion(), v + 1);

    // Redundant tick while frozen and before heartbeat/unfreeze expiry (+0).
    sim.advanceMs(100);
    h.ex().tick();
    h.host->pump();
    EXPECT_EQ(*h.stateVersion(), v + 1);

    // Advance past heartbeat (2000ms since last reading at 800ms -> 2800ms)
    // so `kP1` goes silent (+1).
    sim.advanceMs(1800);
    h.ex().tick();
    h.host->pump();
    ASSERT_TRUE(h.ex().sourceHealth(h.pid, kP1)->silent);
    EXPECT_EQ(*h.stateVersion(), v + 2);

    // Advance past `frozen_until` (until + freezeWindow = from + 4000ms; now
    // at +2900ms -> +1100ms = +4000ms) so `stream.frozen` clears (+1).
    sim.advanceMs(1100);
    h.ex().tick();
    h.host->pump();
    ASSERT_FALSE(h.ex().sourceHealth(h.pid, kP1)->frozen);
    EXPECT_EQ(*h.stateVersion(), v + 3);

    // Unbind `kP1`, bind `kP2` (`maxSources = 1`), and observe `kP2`:
    // `rtPruneProfile_` retires `kP1` and commits `kP2` (+1).
    ASSERT_TRUE(h.ex().unbindSource(h.pid, kP1, "at"));
    h.bind(kP2, 1);
    auto o2 = h.reading(kP2, "k2", 1, 2.0, 1);
    setTimes(o2, sim.wallSec() - 0.05, 0.01);
    ASSERT_EQ(h.observe(o2)->kind, IngestOutcome::Kind::Committed);
    EXPECT_EQ(*h.stateVersion(), v + 4);
    const auto p1  = *h.profile(kP1);
    const auto ret = fieldValue(h.arena(), h.vd(), p1, kProfileRetired);
    ASSERT_TRUE(ret);
    EXPECT_TRUE(h.arena().asBool(*ret).value_or(false));
  }
}

TEST(VagentEpistemicCalibration, Ml5IngestionStampsFrozenUnderDeviceReason) {
  CalibHost h;
  h.start();
  h.bind(kP1, 1);
  ASSERT_EQ(h.observe(h.reading(kP1, "k1", 1, 1.0, 1))->kind,
            IngestOutcome::Kind::Committed);

  const auto firstRec = [&]() -> CellRef {
    for (const auto pred :
         zigzag::rankAfter(h.arena(), h.agent(), h.dims().belief))
      for (const auto cl :
           zigzag::rankAfter(h.arena(), pred, h.ctx().core.dims().clause))
        for (const auto sp : zigzag::rankAfter(h.arena(), cl, h.dims().source))
          for (const auto rec :
               zigzag::rankAfter(h.arena(), sp, h.dims().epistemic))
            if (auto st = fieldValue(h.arena(), h.vd(), rec, kObsStatus);
                st && h.arena().textOf(*st) == kObsStatusCurrent)
              return rec;
    return 0;
  };

  // Normal ingestion has no `frozen` field.
  const auto r1 = firstRec();
  ASSERT_NE(r1, 0U);
  EXPECT_FALSE(fieldValue(h.arena(), h.vd(), r1, kObsFrozen));

  // Plant a device freeze reason on kP1's profile and ingest a second reading.
  const auto prof = *h.profile(kP1);
  WireRecord devReason;
  devReason.type = "Reason";
  devReason.set(std::string(kReasonKind),
                WireValue::text(std::string(kReasonKindSuspect)));
  devReason.set(std::string(kReasonCode), WireValue::text("stuck_sensor"));
  devReason.set(std::string(kReasonOrigin),
                WireValue::text(std::string(kReasonOriginDevice)));
  devReason.set(std::string(kReasonIssuer), WireValue::text(kP1));
  devReason.set(std::string(kReasonFreeze), WireValue::boolean(true));
  const auto reasonCell =
      writeValue(h.arena(), h.vd(), WireValue::record(std::move(devReason)));
  const auto reasons = fieldValue(h.arena(), h.vd(), prof, kProfileReasons);
  if (reasons) {
    zigzag::expectWritten(
        h.arena().link(*reasons, h.vd().grab, DimVector::POS, reasonCell));
  } else {
    const auto list = h.arena().makeCell(kListContent);
    zigzag::expectWritten(
        h.arena().link(list, h.vd().grab, DimVector::POS, reasonCell));
    setField(h.arena(), h.vd(), prof, kProfileReasons, list);
  }
  setField(h.arena(), h.vd(), prof, kProfileHealthCells,
           h.arena().makeScalarCell(healthCellsOf(1, 0)));

  ASSERT_EQ(h.observe(h.reading(kP1, "k1", 2, 1.0, 1))->kind,
            IngestOutcome::Kind::Committed);
  const auto r2 = firstRec();
  ASSERT_NE(r2, 0U);
  const auto frz = fieldValue(h.arena(), h.vd(), r2, kObsFrozen);
  ASSERT_TRUE(frz);
  EXPECT_TRUE(h.arena().asBool(*frz).value_or(false));
}

TEST(VagentEpistemicCalibration, Ml7TranslatorOpensNewModelEpochWhenNeeded) {
  CalibHost h;
  h.start();
  h.bind(kP1, 1);
  ASSERT_EQ(h.observe(h.reading(kP1, "k1", 1, 1.0, 1))->kind,
            IngestOutcome::Kind::Committed);

  const auto prof = *h.profile(kP1);
  const auto cal  = h.calibrations(prof).front();
  // Simulate a carried CalibrationRecord from an older counted_codes_version
  // with altered alpha/beta so we verify the prior record stays untouched.
  setField(h.arena(), h.vd(), cal, kCalibCountedCodesVersion,
           h.arena().makeScalarCell(std::int64_t{1}));
  setField(h.arena(), h.vd(), cal, kCalibAlpha, h.arena().makeScalarCell(9.5));

  auto intoProg = CompiledProgram::fromSource(kProgram);
  ASSERT_TRUE(intoProg);
  auto schema         = intoProg->upgradeSchema();
  auto &ep            = schema.predicates.at("at").epistemicPolicy;
  ep->policy.model    = std::string(kOnlineSgdModel);
  ep->policy.features = std::vector<std::string>{"health_fraction"};
  ep->hash            = policyHash(ep->policy);

  const auto &core = h.ctx().core.dims();
  const auto d     = h.dims();
  // Match the saved policy master to the `online_sgd` + `health_fraction`
  // policy so `checkPredicateKeys` sees identical policies and `ML-7` fires.
  const auto predOldMaster = *h.arena().linked(
      *zigzag::rankAfter(h.arena(), h.agent(), d.belief).begin(), d.epistemic);
  setField(h.arena(), h.vd(), predOldMaster, "model",
           h.arena().makeCell(kOnlineSgdModel));
  setField(h.arena(), h.vd(), predOldMaster, "features",
           writeValue(h.arena(), h.vd(),
                      WireValue::list({WireValue::text("health_fraction")})));
  setField(h.arena(), h.vd(), predOldMaster, kPolicyHash,
           h.arena().makeCell(ep->hash));

  for (const auto disp : {Disposition::Resume, Disposition::Upgrade}) {
    CalibHost dest;
    dest.start();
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
    ASSERT_TRUE(plan) << toString(plan.error());
    ASSERT_EQ(plan->ml7Epochs.size(), 1U);
    EXPECT_EQ(plan->ml7Epochs.front().modelEpoch, 1);

    // Clear destination's default clauses/supports isn't needed if we map them:
    std::unordered_map<CellRef, CellRef> map;
    // Map old clause & support to newly created ones on dest.
    const auto &destCore = dest.ctx().core.dims();
    const auto destD     = dest.dims();
    const auto predOld =
        *zigzag::rankAfter(h.arena(), h.agent(), d.belief).begin();
    const auto predNew =
        *zigzag::rankAfter(dest.arena(), dest.agent(), destD.belief).begin();
    for (const auto clOld :
         zigzag::rankAfter(h.arena(), predOld, core.clause)) {
      const auto clNew = dest.arena().makeCell(h.arena().textOf(clOld));
      appendToRank(dest.arena(), predNew, destCore.clause, clNew);
      map.emplace(clOld, clNew);
      for (const auto spOld : zigzag::rankAfter(h.arena(), clOld, d.source)) {
        const auto spNew = dest.arena().makeCell(h.arena().textOf(spOld));
        appendToRank(dest.arena(), clNew, destD.source, spNew);
        map.emplace(spOld, spNew);
      }
    }
    std::uint64_t work = 100'000;
    const auto rep =
        applyTranslation(*plan, {.plan      = req,
                                 .into      = dest.arena(),
                                 .intoAgent = dest.agent(),
                                 .intoDims  = {.vars      = destCore.vars,
                                               .values    = destCore.values,
                                               .grab      = destCore.grab,
                                               .step      = destCore.step,
                                               .clone     = destCore.clone,
                                               .clause    = destCore.clause,
                                               .source    = destD.source,
                                               .belief    = destD.belief,
                                               .trust     = destD.trust,
                                               .epistemic = destD.epistemic},
                                 .map       = map,
                                 .work      = work});
    ASSERT_TRUE(rep) << toString(rep.error());
    EXPECT_EQ(rep->cells, plan->cells);

    const auto destProf = *dest.profile(kP1);
    const auto destCals = dest.calibrations(destProf);
    ASSERT_EQ(destCals.size(), 2U);
    // Prior epoch record stays untouched (model_epoch 0, version 1, alpha 9.5).
    EXPECT_EQ(dest.arena().asInt64(*fieldValue(dest.arena(), dest.vd(),
                                               destCals[0], kCalibModelEpoch)),
              0);
    EXPECT_EQ(
        dest.arena().asInt64(*fieldValue(dest.arena(), dest.vd(), destCals[0],
                                         kCalibCountedCodesVersion)),
        1);
    EXPECT_EQ(dest.arena().asDouble(*fieldValue(dest.arena(), dest.vd(),
                                                destCals[0], kCalibAlpha)),
              9.5);
    // Fresh epoch record opens at model_epoch 1 with current version & prior.
    EXPECT_EQ(dest.arena().asInt64(*fieldValue(dest.arena(), dest.vd(),
                                               destCals[1], kCalibModelEpoch)),
              1);
    EXPECT_EQ(
        dest.arena().asInt64(*fieldValue(dest.arena(), dest.vd(), destCals[1],
                                         kCalibCountedCodesVersion)),
        kHealthRefusalCodesVersion);
    EXPECT_EQ(dest.arena().asDouble(*fieldValue(dest.arena(), dest.vd(),
                                                destCals[1], kCalibAlpha)),
              1.5);
    EXPECT_EQ(dest.arena().asDouble(*fieldValue(dest.arena(), dest.vd(),
                                                destCals[1], kCalibBeta)),
              2.5);
  }
}

} // namespace
