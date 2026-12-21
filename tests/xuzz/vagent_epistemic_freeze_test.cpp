/**
 * @file vagent_epistemic_freeze_test.cpp
 * @brief P19 I3-3c2: freeze by declaration, telemetry freeze reasons,
 *        inactive-profile pruning, resume/rebase of `frozen_until`, and the
 *        128-stream `freeze_check` benchmark (`i3-3-design.md` 5.5, 5.6, 8, 12,
 *        13.6).
 */
#include <gtest/gtest.h>

#include <bit>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "common/xanadu/identity/standard_crypto_engine.hpp"
#include "common/xanadu/merkle_ledger.hpp"
#include "common/xanadu/vagent/runtime/epistemic_abi_health.hpp"
#include "common/xanadu/vagent/runtime/epistemic_abi_liveness.hpp"
#include "common/xanadu/vagent/runtime/epistemic_adapter.hpp"
#include "common/xanadu/vagent/runtime/epistemic_adapter_wire.hpp"
#include "common/xanadu/vagent/runtime/epistemic_health.hpp"
#include "common/xanadu/vagent/runtime/health_grants.hpp"
#include "common/xanadu/vagent/runtime/program.hpp"
#include "common/xanadu/vagent/runtime/runtime_abi.hpp"
#include "common/xanadu/zigzag/cell_views.hpp"
#include "epistemic_invariants.hpp"
#include "epistemic_time.hpp"

namespace {

using namespace xanadu::vagent::runtime;
using namespace xanadu::vagent::runtime::epistemic_test;
namespace id = xanadu::identity;
using std::chrono::milliseconds;
using xanadu::identity::ActorPid;

constexpr auto kProgram = R"vagent(
predicate at(key who: Str, x: Float)
  arbitrated by truest(model: "beta_reputation", min_confidence: 0.5,
    prior_alpha: 1, prior_beta: 1, clock: "wall", max_age: 10s,
    cluster_tolerance: 0.5, frame: "enu", units: "m",
    min_variance: 0.0001, max_variance: 100.0)
predicate seen(key id: Str, n: Int)
  arbitrated by ranked(model: "beta_reputation", min_confidence: 0.5,
    prior_alpha: 2, prior_beta: 2, clock: "actor_mapped", max_age: 10s,
    max_uncertainty: 1s)
event Quit { }
agent A {
  var drops: Int := 0
  on -at(?w, ?x) { drops := drops + 1 }
  on Quit { terminate }
}
)vagent";

constexpr std::int64_t kNanosPerMilli  = 1'000'000;
constexpr std::int64_t kNanosPerSecond = 1'000'000'000;
constexpr std::int64_t kFloorMs        = kDefaultHeartbeatFloorMs;

struct SimClock {
  std::int64_t steady{};
  std::int64_t wall{};
  explicit SimClock(std::int64_t steadyBias = 0)
      : steady(std::chrono::duration_cast<std::chrono::nanoseconds>(
                   std::chrono::steady_clock::now().time_since_epoch())
                   .count() +
               steadyBias),
        wall(std::chrono::duration_cast<std::chrono::nanoseconds>(
                 std::chrono::system_clock::now().time_since_epoch())
                 .count()) {}
  void advance(std::int64_t nanoseconds) {
    steady += nanoseconds;
    wall += nanoseconds;
  }
  void suspend(std::int64_t nanoseconds) { wall += nanoseconds; }
  [[nodiscard]] std::chrono::steady_clock::time_point steadyPoint() const {
    return std::chrono::steady_clock::time_point(
        std::chrono::steady_clock::duration(steady));
  }
  [[nodiscard]] double steadySeconds() const {
    return static_cast<double>(steady) / 1e9;
  }
  AgentClock agentClock() {
    return AgentClock{.wall =
                          [this] {
                            return std::chrono::system_clock::time_point(
                                std::chrono::system_clock::duration(wall));
                          },
                      .steady = [this] { return steadyPoint(); }};
  }
};

id::StandardCryptoEngine newKey() {
  auto engine = id::StandardCryptoEngine::generate();
  EXPECT_TRUE(engine.has_value());
  return std::move(*engine);
}

struct Side {
  SimClock sim;
  std::unique_ptr<LocalHost> host;
  ActorPid pid;

  explicit Side(std::int64_t steadyBias = 0) : sim(steadyBias) {}

  void launch(AgentSettings settings = {}, bool synchronised = true,
              std::uint64_t maxInstructions = 10'000'000,
              const char *source            = kProgram) {
    auto program = CompiledProgram::fromSource(source);
    ASSERT_TRUE(program) << program.error();
    LocalHost::Options options;
    options.clock           = sim.agentClock();
    options.settings        = std::move(settings);
    options.maxInstructions = maxInstructions;
    host = std::make_unique<LocalHost>(std::move(*program), options);
    const auto launched = host->launch("A", "a");
    ASSERT_TRUE(launched);
    pid = *launched;
    host->pump();
    executor().setWallClockSynchronised(synchronised);
  }
  bool resume(const AgentCheckpoint &saved, AgentSettings settings = {},
              bool synchronised = true) {
    auto program = CompiledProgram::fromSource(kProgram);
    EXPECT_TRUE(program) << program.error();
    LocalHost::Options options;
    options.clock    = sim.agentClock();
    options.settings = std::move(settings);
    host = std::make_unique<LocalHost>(std::move(*program), options);
    const auto resumed = executor().resume(saved);
    EXPECT_TRUE(resumed) << (resumed ? "" : toString(resumed.error()));
    if (!resumed) return false;
    pid = *resumed;
    host->pump();
    executor().setWallClockSynchronised(synchronised);
    return true;
  }
  AgentExecutor &executor() { return host->executor(); }
  zigzag::ArenaManifold &arena() {
    return const_cast<zigzag::ArenaManifold &>(executor().context(pid)->arena);
  }
  ValueDims vd() { return valueDims(executor().context(pid)->core); }

  void wake() {
    executor().tick();
    host->pump();
  }
  void advance(std::int64_t ms) { sim.advance(ms * kNanosPerMilli); }
  void pass(std::int64_t ms) {
    advance(ms);
    wake();
  }

  std::optional<zigzag::CellRef> profile(const std::string &principal) {
    const auto dims  = registerDimensions(arena());
    const auto agent = *executor().agentCell(pid);
    for (const auto p : zigzag::rankAfter(arena(), agent, dims.trust))
      if (arena().textOf(p) == principal) return p;
    return std::nullopt;
  }
  std::optional<zigzag::CellRef> field(zigzag::CellRef owner,
                                       std::string_view name) {
    return fieldValue(arena(), vd(), owner, name);
  }
  std::optional<zigzag::CellRef> stream(const std::string &principal,
                                        std::string_view predicate) {
    const auto p = profile(principal);
    const auto s = p ? field(*p, kProfileStreams) : std::nullopt;
    return s ? field(*s, predicate) : std::nullopt;
  }
  bool streamFrozen(const std::string &principal, std::string_view predicate) {
    const auto s = stream(principal, predicate);
    const auto c = s ? field(*s, kStreamFrozen) : std::nullopt;
    return c && arena().asBool(*c).value_or(false);
  }
  std::optional<double> streamFrozenUntil(const std::string &principal,
                                          std::string_view predicate) {
    const auto s = stream(principal, predicate);
    const auto c = s ? field(*s, kStreamFrozenUntil) : std::nullopt;
    return c ? arena().asDouble(*c) : std::nullopt;
  }
  std::optional<SourceHealth> health(const std::string &principal) {
    return executor().sourceHealth(pid, principal);
  }
  std::int64_t drops() {
    const auto c = field(*executor().agentCell(pid), "drops");
    return c ? arena().asInt64(*c).value_or(-1) : -1;
  }
  bool profileRetired(const std::string &principal) {
    const auto p = profile(principal);
    const auto c = p ? field(*p, kProfileRetired) : std::nullopt;
    return c && arena().asBool(*c).value_or(false);
  }
  [[nodiscard]] std::size_t slots() { return arena().cellCount(); }
  [[nodiscard]] std::uint64_t cycles() {
    return executor().context(pid)->vm.totalCycles();
  }
};

struct Resumed {
  Side side;
  Resumed() : side(-1000 * kNanosPerSecond) {}
};

class VagentEpistemicFreeze : public ::testing::Test {
protected:
  Side a;
  xanadu::MerkleLedger ledger;
  DurableRevocationRegistry registry{ledger};
  LedgerMasterKeys masters{ledger};
  std::unique_ptr<EpistemicAdapter> adapter;
  std::uint64_t sequence = 0;

  void SetUp() override {
    registry.load();
    AgentSettings settings;
    settings.epistemic.history           = 16;
    settings.epistemic.freezeMinReadings = 8;
    settings.epistemic.freezeMajority    = 0.5;
    a.launch(settings);
    adapter = makeAdapter(a);
  }

  std::unique_ptr<EpistemicAdapter> makeAdapter(Side &side,
                                                AdapterLimits limits = {}) {
    return std::make_unique<EpistemicAdapter>(side.executor(), limits, registry,
                                              masters);
  }

  static std::string principalOf(int index, int group = 'a') {
    char buf[65];
    std::snprintf(buf, sizeof buf, "%02x%062x", group & 0xff, index);
    return std::string(buf);
  }

  void bindDirect(Side &side, const std::string &principal,
                  std::uint64_t incarnation               = 1,
                  std::optional<std::int64_t> heartbeatMs = std::nullopt,
                  std::optional<std::int64_t> freezeWinMs = 1000,
                  std::optional<double> freezeMinChange   = 0.5,
                  const std::string &predicate = "at", std::string alias = {}) {
    EpistemicSourceGrant g{
        alias.empty() ? "src:" + principal : std::move(alias), principal,
        incarnation, predicate, std::chrono::hours(24)};
    if (heartbeatMs) g.heartbeat = milliseconds(*heartbeatMs);
    if (freezeWinMs) g.freezeWindow = milliseconds(*freezeWinMs);
    if (freezeMinChange) g.freezeMinChange = *freezeMinChange;
    const auto bound = side.executor().bindSource(side.pid, g);
    ASSERT_TRUE(bound) << epistemicRefusalName(bound.error());
    side.host->pump();
  }

  IngestOutcome observeAt(Side &side, const std::string &principal,
                          const double value, const std::string &key = "self",
                          std::uint64_t incarnation = 1) {
    CheckedObservation obs;
    obs.principal      = principal;
    obs.incarnation    = incarnation;
    obs.sequence       = ++sequence;
    obs.eventId        = "ev-" + std::to_string(obs.sequence);
    obs.predicate      = "at";
    obs.tuple          = {WireValue::text(key), WireValue::real(value)};
    obs.frame          = "enu";
    obs.units          = "m";
    obs.variance       = 0.25;
    const auto wallSec = static_cast<double>(side.sim.wall) /
                         static_cast<double>(kNanosPerSecond);
    setTimes(obs, wallSec - 0.05, 0.01);
    obs.clockBasis     = "wall";
    const auto receipt = side.executor().observe(side.pid, obs);
    if (!receipt)
      return {IngestOutcome::Kind::Refused,
              std::string(epistemicRefusalName(receipt.error())),
              outcomeClassOf(epistemicRefusalName(receipt.error()))};
    side.host->pump();
    const auto out = side.executor().ingestOutcome(side.pid, principal,
                                                   incarnation, obs.eventId);
    if (out) return *out;
    return {IngestOutcome::Kind::Refused, "UnknownOutcome",
            OutcomeClass::Terminal};
  }

  std::string act(Side &side, HealthAction action, const std::string &who) {
    static int grants = 0;
    EpistemicHealthGrant g{"frz-" + std::to_string(++grants),
                           *HealthIssuer::fromPrincipal(std::string(64, 'b')),
                           {who},
                           {},
                           std::chrono::hours(1),
                           16};
    for (const auto kind :
         {HealthActionKind::Isolate, HealthActionKind::Degrade,
          HealthActionKind::Clear, HealthActionKind::Reset})
      g.actions.push_back(kind);
    const auto token = side.executor().grantHealth(side.pid, g);
    if (!token) return "no grant";
    const auto receipt = side.executor().healthAction(
        side.pid, {*token, who, std::move(action)});
    if (!receipt) return std::string(epistemicRefusalName(receipt.error()));
    side.host->pump();
    const auto view = side.executor().healthOutcome(side.pid, *receipt);
    if (view.state != HealthOutcomeView::State::Known || view.items.empty())
      return "NoChange";
    const auto &outcome = view.items.front().outcome;
    return outcome.kind == IngestOutcome::Kind::Committed
               ? "Committed"
               : outcome.code.value_or("?");
  }

  /// Emit @p count readings spaced @p stepMs apart for each source in @p vals.
  void emitSeries(
      Side &side,
      const std::vector<std::pair<std::string, std::vector<double>>> &series,
      std::int64_t stepMs = 100) {
    ASSERT_FALSE(series.empty());
    const std::size_t n = series.front().second.size();
    for (std::size_t i = 0; i < n; ++i) {
      side.advance(stepMs);
      for (const auto &[who, vals] : series) {
        const auto out = observeAt(side, who, vals[i]);
        ASSERT_EQ(out.kind, IngestOutcome::Kind::Committed)
            << who << " reading " << i << ": " << out.code.value_or("?");
      }
    }
  }
};

// --- 1. Failed-actuator majority (ML M3) ------------------------------------

TEST_F(VagentEpistemicFreeze,
       FailedActuatorMajorityLeavesAllUnfrozenAndMarksUnconfirmed) {
  std::vector<std::string> sources;
  for (int i = 0; i < 4; ++i) {
    sources.push_back(principalOf(i));
    bindDirect(a, sources.back(), 1, std::nullopt, 1000, 0.5);
  }
  const auto from  = a.sim.steadyPoint();
  const auto until = from + milliseconds(3000);
  const auto decl  = a.executor().declareExcitation(a.pid, "at", from, until);
  ASSERT_TRUE(decl) << epistemicRefusalName(decl.error());

  std::vector<std::pair<std::string, std::vector<double>>> series;
  for (const auto &s : sources)
    series.emplace_back(s, std::vector<double>(8, 10.0));
  emitSeries(a, series, 100); // 800 ms elapsed

  struct Snap {
    double weight;
    double fraction;
    HealthState state;
  };
  std::vector<Snap> before;
  for (const auto &s : sources) {
    const auto h = a.health(s);
    ASSERT_TRUE(h);
    before.push_back({h->weight, h->refusalFraction, h->state});
  }

  // Advance to first window end (from + 1000ms).
  a.pass(200);
  const auto st = a.executor().excitationStatus(a.pid, *decl);
  ASSERT_TRUE(st);
  EXPECT_TRUE(st->unconfirmed);
  EXPECT_EQ(st->checks, 1U);
  EXPECT_EQ(st->lastEvaluated, 4U);
  EXPECT_EQ(st->lastCandidates, 4U);
  EXPECT_EQ(st->flagged, 0U);

  for (std::size_t i = 0; i < sources.size(); ++i) {
    const auto h = a.health(sources[i]);
    ASSERT_TRUE(h);
    EXPECT_FALSE(h->frozen);
    EXPECT_EQ(h->frozenStreams, 0U);
    EXPECT_FALSE(a.streamFrozen(sources[i], "at"));
    EXPECT_EQ(h->weight, before[i].weight);
    EXPECT_EQ(h->refusalFraction, before[i].fraction);
    EXPECT_EQ(h->state, before[i].state);
    EXPECT_EQ(h->state, HealthState::Nominal);
  }
}

TEST_F(VagentEpistemicFreeze,
       MajorityBoundaryTwoOfFourUnconfirmedAndOneOfFourFlags) {
  std::vector<std::string> sources;
  for (int i = 0; i < 4; ++i) {
    sources.push_back(principalOf(i, 'b'));
    bindDirect(a, sources.back(), 1, std::nullopt, 1000, 0.5);
  }
  // 2/4 constant = 0.5 >= 0.5 -> unconfirmed, 0 frozen.
  {
    const auto from  = a.sim.steadyPoint();
    const auto until = from + milliseconds(1000);
    const auto decl  = a.executor().declareExcitation(a.pid, "at", from, until);
    ASSERT_TRUE(decl);
    std::vector<double> flat(8, 5.0);
    std::vector<double> moving{5.0, 5.1, 5.2, 5.3, 5.4, 5.5, 5.6, 5.7};
    emitSeries(a,
               {{sources[0], flat},
                {sources[1], flat},
                {sources[2], moving},
                {sources[3], moving}},
               100);
    a.pass(200);
    const auto st = a.executor().excitationStatus(a.pid, *decl);
    ASSERT_TRUE(st);
    EXPECT_TRUE(st->unconfirmed);
    EXPECT_EQ(st->lastEvaluated, 4U);
    EXPECT_EQ(st->lastCandidates, 2U);
    EXPECT_EQ(st->flagged, 0U);
    for (const auto &s : sources) EXPECT_FALSE(a.health(s)->frozen);
  }

  // 1/4 constant = 0.25 < 0.5 -> confirmed, 1 frozen.
  a.advance(100);
  {
    const auto from  = a.sim.steadyPoint();
    const auto until = from + milliseconds(1000);
    const auto decl  = a.executor().declareExcitation(a.pid, "at", from, until);
    ASSERT_TRUE(decl);
    std::vector<double> flat(8, 5.0);
    std::vector<double> moving{5.0, 5.1, 5.2, 5.3, 5.4, 5.5, 5.6, 5.7};
    emitSeries(a,
               {{sources[0], flat},
                {sources[1], moving},
                {sources[2], moving},
                {sources[3], moving}},
               100);
    a.pass(200);
    const auto st = a.executor().excitationStatus(a.pid, *decl);
    ASSERT_TRUE(st);
    EXPECT_FALSE(st->unconfirmed);
    EXPECT_EQ(st->lastEvaluated, 4U);
    EXPECT_EQ(st->lastCandidates, 1U);
    EXPECT_EQ(st->flagged, 1U);
    EXPECT_TRUE(a.health(sources[0])->frozen);
    EXPECT_EQ(a.health(sources[0])->frozenStreams, 1U);
    for (int i = 1; i < 4; ++i) {
      EXPECT_FALSE(a.health(sources[i])->frozen);
      EXPECT_EQ(a.health(sources[i])->frozenStreams, 0U);
    }
  }
}

// --- 2. One stuck among four moving -----------------------------------------

TEST_F(VagentEpistemicFreeze, OneStuckAmongFourMovingFlagsOnlyTheStuckStream) {
  std::vector<std::string> sources;
  for (int i = 0; i < 4; ++i) {
    sources.push_back(principalOf(i, 'c'));
    bindDirect(a, sources.back(), 1, std::nullopt, 1000, 0.5);
  }
  const auto from  = a.sim.steadyPoint();
  const auto until = from + milliseconds(3000);
  const auto decl  = a.executor().declareExcitation(a.pid, "at", from, until);
  ASSERT_TRUE(decl);

  std::vector<double> flat(8, 20.0);
  std::vector<double> moving{20.0, 20.1, 20.2, 20.3, 20.4, 20.5, 20.6, 20.7};
  emitSeries(a,
             {{sources[0], moving},
              {sources[1], flat},
              {sources[2], moving},
              {sources[3], moving}},
             100);

  std::vector<std::pair<double, double>> rnBefore;
  for (const auto &s : sources) {
    const auto h = a.health(s);
    ASSERT_TRUE(h);
    rnBefore.emplace_back(h->weight, h->refusalFraction);
  }

  a.pass(200);
  const auto st = a.executor().excitationStatus(a.pid, *decl);
  ASSERT_TRUE(st);
  EXPECT_FALSE(st->unconfirmed);
  EXPECT_EQ(st->lastEvaluated, 4U);
  EXPECT_EQ(st->lastCandidates, 1U);
  EXPECT_EQ(st->flagged, 1U);

  const double expectedUntil =
      std::chrono::duration<double>(
          (until + milliseconds(1000)).time_since_epoch())
          .count();
  EXPECT_TRUE(a.streamFrozen(sources[1], "at"));
  ASSERT_TRUE(a.streamFrozenUntil(sources[1], "at"));
  EXPECT_NEAR(*a.streamFrozenUntil(sources[1], "at"), expectedUntil, 1e-6);

  for (std::size_t i = 0; i < sources.size(); ++i) {
    const auto h = a.health(sources[i]);
    ASSERT_TRUE(h);
    EXPECT_EQ(h->frozen, i == 1);
    EXPECT_EQ(h->frozenStreams, i == 1 ? 1U : 0U);
    EXPECT_EQ(h->weight, rnBefore[i].first);
    EXPECT_EQ(h->refusalFraction, rnBefore[i].second);
    EXPECT_EQ(h->state, HealthState::Nominal);
  }
}

// --- 3. Single excited constant stream --------------------------------------

TEST_F(VagentEpistemicFreeze, SingleExcitedConstantStreamIsFlaggedAndExpires) {
  const auto s = principalOf(1, 'd');
  bindDirect(a, s, 1, std::nullopt, 1000, 0.5);
  const auto from  = a.sim.steadyPoint();
  const auto until = from + milliseconds(1000);
  const auto decl  = a.executor().declareExcitation(a.pid, "at", from, until);
  ASSERT_TRUE(decl);

  emitSeries(a, {{s, std::vector<double>(8, 3.0)}}, 100);
  a.pass(200); // at from + 1000ms (= until)
  const auto st = a.executor().excitationStatus(a.pid, *decl);
  ASSERT_TRUE(st);
  EXPECT_FALSE(st->unconfirmed);
  EXPECT_EQ(st->lastEvaluated, 1U);
  EXPECT_EQ(st->lastCandidates, 1U);
  EXPECT_EQ(st->flagged, 1U);
  EXPECT_TRUE(a.health(s)->frozen);

  // Expires at until + window (= from + 2000ms).
  a.pass(999);
  EXPECT_TRUE(a.health(s)->frozen);
  a.pass(1);
  EXPECT_FALSE(a.health(s)->frozen);
  EXPECT_EQ(a.health(s)->frozenStreams, 0U);
  EXPECT_FALSE(a.streamFrozenUntil(s, "at"));
}

// --- 4. Below freeze_min_readings -------------------------------------------

TEST_F(VagentEpistemicFreeze, BelowFreezeMinReadingsIsNotEvaluatedOrFlagged) {
  const auto s = principalOf(1, 'e');
  bindDirect(a, s, 1, std::nullopt, 1000, 0.5);
  const auto from  = a.sim.steadyPoint();
  const auto until = from + milliseconds(1000);
  const auto decl  = a.executor().declareExcitation(a.pid, "at", from, until);
  ASSERT_TRUE(decl);

  // freeze_min_readings - 1 = 7 constant readings.
  emitSeries(a, {{s, std::vector<double>(7, 4.0)}}, 100);
  a.pass(300);
  const auto st = a.executor().excitationStatus(a.pid, *decl);
  ASSERT_TRUE(st);
  EXPECT_EQ(st->checks, 1U);
  EXPECT_EQ(st->lastEvaluated, 0U);
  EXPECT_EQ(st->lastCandidates, 0U);
  EXPECT_EQ(st->flagged, 0U);
  EXPECT_FALSE(a.health(s)->frozen);
  EXPECT_EQ(a.health(s)->frozenStreams, 0U);
}

// --- 5. Clear-on-expiry and overlapping excitation extension ----------------

TEST_F(VagentEpistemicFreeze,
       ExcitationFreezeExpiresAtUntilPlusWindowAndOverlappingExtends) {
  const auto s = principalOf(1, 'f');
  bindDirect(a, s, 1, std::nullopt, 1000, 0.5);

  const auto from1  = a.sim.steadyPoint();
  const auto until1 = from1 + milliseconds(1000);
  const auto decl1 = a.executor().declareExcitation(a.pid, "at", from1, until1);
  ASSERT_TRUE(decl1);

  emitSeries(a, {{s, std::vector<double>(8, 12.0)}}, 100);
  a.pass(200); // t = from1 + 1000ms
  ASSERT_TRUE(a.health(s)->frozen);
  const auto firstUntil = a.streamFrozenUntil(s, "at");
  ASSERT_TRUE(firstUntil);
  EXPECT_NEAR(*firstUntil,
              std::chrono::duration<double>(
                  (until1 + milliseconds(1000)).time_since_epoch())
                  .count(),
              1e-6);

  // Overlapping later excitation extends `frozen_until` to until2 + window.
  const auto from2  = a.sim.steadyPoint();        // from1 + 1000ms
  const auto until2 = from2 + milliseconds(2000); // from1 + 3000ms
  const auto decl2 = a.executor().declareExcitation(a.pid, "at", from2, until2);
  ASSERT_TRUE(decl2);

  emitSeries(a, {{s, std::vector<double>(8, 12.0)}}, 100); // from1 + 1800ms
  a.pass(199); // from1 + 1999ms = until1 + window - 1ms
  EXPECT_TRUE(a.health(s)->frozen);

  a.pass(1); // from1 + 2000ms = until1 + window AND first check of decl2
  const auto extendedUntil = a.streamFrozenUntil(s, "at");
  ASSERT_TRUE(extendedUntil);
  EXPECT_GT(*extendedUntil, *firstUntil);
  EXPECT_NEAR(*extendedUntil,
              std::chrono::duration<double>(
                  (until2 + milliseconds(1000)).time_since_epoch())
                  .count(),
              1e-6);
  EXPECT_TRUE(a.health(s)->frozen);

  // Even a stale Unfreeze item carrying the earlier stamp cannot clear early.
  LivenessDue staleUnfreeze;
  staleUnfreeze.kind      = LivenessDue::Kind::Unfreeze;
  staleUnfreeze.principal = s;
  staleUnfreeze.predicate = "at";
  staleUnfreeze.stamp     = *firstUntil;
  a.executor().postLivenessItem(a.pid, {staleUnfreeze});
  a.host->pump();
  EXPECT_TRUE(a.health(s)->frozen);

  // Still frozen at until2 + window - 1ms (from1 + 3999ms).
  a.pass(1999);
  EXPECT_TRUE(a.health(s)->frozen);
  // Clears at until2 + window (from1 + 4000ms) without reset or new reading.
  a.pass(1);
  EXPECT_FALSE(a.health(s)->frozen);
  EXPECT_EQ(a.health(s)->frozenStreams, 0U);
  EXPECT_FALSE(a.streamFrozenUntil(s, "at"));
}

// --- 6. Clear-on-movement ---------------------------------------------------

TEST_F(VagentEpistemicFreeze,
       ReadingMovementClearsFreezeOnlyAtOrAboveFreezeMinChange) {
  const auto s = principalOf(1, 'g');
  bindDirect(a, s, 1, std::nullopt, 1000, 0.5);
  const auto from  = a.sim.steadyPoint();
  const auto until = from + milliseconds(1000);
  ASSERT_TRUE(a.executor().declareExcitation(a.pid, "at", from, until));

  emitSeries(a, {{s, std::vector<double>(8, 10.0)}}, 100);
  a.pass(200);
  ASSERT_TRUE(a.health(s)->frozen);
  ASSERT_GT(a.executor().livenessEntries(), 0U);

  // Movement strictly below freeze_min_change (0.49 < 0.5) keeps frozen.
  a.advance(100);
  ASSERT_EQ(observeAt(a, s, 10.49).kind, IngestOutcome::Kind::Committed);
  EXPECT_TRUE(a.health(s)->frozen);
  EXPECT_EQ(a.health(s)->frozenStreams, 1U);
  EXPECT_TRUE(a.streamFrozenUntil(s, "at"));
  EXPECT_EQ(a.executor().livenessEntries(), 1U);

  // Movement >= freeze_min_change from previous current reading (0.5 >= 0.5)
  // clears frozen, frozen_until, and removes the Unfreeze timer.
  a.advance(100);
  ASSERT_EQ(observeAt(a, s, 10.99).kind, IngestOutcome::Kind::Committed);
  EXPECT_FALSE(a.health(s)->frozen);
  EXPECT_EQ(a.health(s)->frozenStreams, 0U);
  EXPECT_FALSE(a.streamFrozen(s, "at"));
  EXPECT_FALSE(a.streamFrozenUntil(s, "at"));
  EXPECT_EQ(a.executor().livenessEntries(), 0U);
}

// --- 7. Clear-on-reset ------------------------------------------------------

TEST_F(VagentEpistemicFreeze, OperatorResetClearsFrozenOnlyNominalSource) {
  const auto s = principalOf(1, 'h');
  bindDirect(a, s, 1, std::nullopt, 1000, 0.5);
  const auto from  = a.sim.steadyPoint();
  const auto until = from + milliseconds(1000);
  ASSERT_TRUE(a.executor().declareExcitation(a.pid, "at", from, until));

  emitSeries(a, {{s, std::vector<double>(8, 7.0)}}, 100);
  a.pass(200);
  const auto before = a.health(s);
  ASSERT_TRUE(before);
  ASSERT_EQ(before->state, HealthState::Nominal);
  ASSERT_FALSE(before->silent);
  ASSERT_EQ(before->staleStreams, 0U);
  ASSERT_TRUE(before->reasons.empty());
  ASSERT_TRUE(before->frozen);
  ASSERT_EQ(before->frozenStreams, 1U);
  ASSERT_EQ(a.executor().livenessEntries(), 1U);

  // Strip liveness stamps so the ONLY dirty state is `frozen` (tests
  // `wouldChangeHealth` specifically for frozen-only NOMINAL sources).
  const auto prof = *a.profile(s);
  setField(a.arena(), a.vd(), prof, kProfileLastReceive, std::nullopt);
  setField(a.arena(), a.vd(), prof, kProfileLastContact, std::nullopt);
  ASSERT_FALSE(a.health(s)->livenessPresent);

  EXPECT_EQ(act(a, Reset{0}, s), "Committed");
  const auto after = a.health(s);
  ASSERT_TRUE(after);
  EXPECT_FALSE(after->frozen);
  EXPECT_EQ(after->frozenStreams, 0U);
  EXPECT_FALSE(a.streamFrozen(s, "at"));
  EXPECT_FALSE(a.streamFrozenUntil(s, "at"));
  EXPECT_EQ(a.executor().livenessEntries(), 0U);
}

// --- 8. Dead-time < freeze_window_ms documented test ------------------------

TEST_F(VagentEpistemicFreeze,
       WindowShorterThanProcessDeadTimeDocumentsAllLaggingAndSingleLagging) {
  // Configuration the guide forbids: freezeWindow (500ms) < process dead time
  // (800ms). Document both outcomes: shared lag is absorbed by the majority
  // guard; single-sensor lag flags transiently and expires at until + window.
  std::vector<std::string> sources;
  for (int i = 0; i < 4; ++i) {
    sources.push_back(principalOf(i, 'i'));
    bindDirect(a, sources.back(), 1, std::nullopt, 500, 0.5);
  }
  // Case A: all 4 sensors share the 800ms dead time -> flat in first 500ms
  // window -> unconfirmed, 0 flagged.
  {
    const auto from  = a.sim.steadyPoint();
    const auto until = from + milliseconds(1500);
    const auto decl  = a.executor().declareExcitation(a.pid, "at", from, until);
    ASSERT_TRUE(decl);
    std::vector<std::pair<std::string, std::vector<double>>> flat;
    for (const auto &s : sources)
      flat.emplace_back(s, std::vector<double>(8, 1.0));
    emitSeries(a, flat, 50); // 400ms elapsed (< 800ms dead time)
    a.pass(100);             // 500ms window check
    const auto st = a.executor().excitationStatus(a.pid, *decl);
    ASSERT_TRUE(st);
    EXPECT_TRUE(st->unconfirmed);
    EXPECT_EQ(st->flagged, 0U);
    for (const auto &s : sources) EXPECT_FALSE(a.health(s)->frozen);
    a.pass(1500);
  }

  // Case B: 3 sensors react within 500ms, 1 sensor lags past 500ms -> that 1
  // stream is flagged frozen, then clears automatically at until + window.
  {
    const auto from  = a.sim.steadyPoint();
    const auto until = from + milliseconds(500);
    const auto decl  = a.executor().declareExcitation(a.pid, "at", from, until);
    ASSERT_TRUE(decl);
    std::vector<double> moved{1.0, 1.1, 1.2, 1.3, 1.4, 1.5, 1.6, 1.7};
    std::vector<double> lagging(8, 1.0);
    emitSeries(a,
               {{sources[0], moved},
                {sources[1], moved},
                {sources[2], moved},
                {sources[3], lagging}},
               50); // 400ms
    a.pass(100);    // 500ms (= until)
    const auto st = a.executor().excitationStatus(a.pid, *decl);
    ASSERT_TRUE(st);
    EXPECT_FALSE(st->unconfirmed);
    EXPECT_EQ(st->flagged, 1U);
    EXPECT_TRUE(a.health(sources[3])->frozen);
    a.pass(500); // until + window (= 1000ms)
    EXPECT_FALSE(a.health(sources[3])->frozen);
  }
}

// --- 9. Binding & declaration validation (S-13b & budget) -------------------

TEST_F(VagentEpistemicFreeze,
       BindingAndDeclarationValidationRefusesInvalidParametersAndOversized) {
  const auto key = newKey();
  const auto id  = issuerOf(key.publicKey());

  auto baseBinding = [&] {
    SourceBinding b;
    b.alias      = "sensor:val";
    b.principal  = id;
    b.lifetime   = std::chrono::hours(1);
    b.predicates = {"at"};
    return b;
  };
  auto expectAdapterBad = [&](SourceBinding b) {
    const auto res = adapter->bind(a.pid, std::move(b));
    ASSERT_FALSE(res);
    EXPECT_EQ(res.error(), EpistemicRefusal::InvalidBinding);
  };

  // freezeWindow < heartbeat_floor_ms
  {
    auto b         = baseBinding();
    b.freeze["at"] = {milliseconds(kFloorMs - 1), 0.5};
    expectAdapterBad(b);
  }
  // non-positive / NaN / inf freezeMinChange
  for (const double bad : {0.0, -0.5, std::numeric_limits<double>::quiet_NaN(),
                           std::numeric_limits<double>::infinity()}) {
    auto b         = baseBinding();
    b.freeze["at"] = {milliseconds(kFloorMs), bad};
    expectAdapterBad(b);
  }
  // unknown predicate in freeze map (not in b.predicates)
  {
    auto b              = baseBinding();
    b.freeze["unknown"] = {milliseconds(kFloorMs), 0.5};
    expectAdapterBad(b);
  }

  // Direct AgentExecutor::bindSource checks (including unpaired window/change).
  auto baseGrant = [&] {
    return EpistemicSourceGrant{"sensor:direct", id, 1, "at",
                                std::chrono::hours(1)};
  };
  auto expectDirectBad = [&](EpistemicSourceGrant g) {
    const auto res = a.executor().bindSource(a.pid, g);
    ASSERT_FALSE(res);
    EXPECT_EQ(res.error(), EpistemicRefusal::InvalidBinding);
  };
  {
    auto g            = baseGrant();
    g.freezeWindow    = milliseconds(kFloorMs - 1);
    g.freezeMinChange = 0.5;
    expectDirectBad(g);
  }
  for (const double bad : {0.0, -1.0, std::numeric_limits<double>::quiet_NaN(),
                           std::numeric_limits<double>::infinity()}) {
    auto g            = baseGrant();
    g.freezeWindow    = milliseconds(kFloorMs);
    g.freezeMinChange = bad;
    expectDirectBad(g);
  }
  // Unpaired freezeWindow or freezeMinChange
  {
    auto g         = baseGrant();
    g.freezeWindow = milliseconds(kFloorMs);
    expectDirectBad(g);
  }
  {
    auto g            = baseGrant();
    g.freezeMinChange = 0.5;
    expectDirectBad(g);
  }
  // Unknown predicate at bindSource (NotArbitrated / InvalidBinding)
  {
    auto g            = baseGrant();
    g.predicate       = "no_such_pred";
    g.freezeWindow    = milliseconds(kFloorMs);
    g.freezeMinChange = 0.5;
    const auto res    = a.executor().bindSource(a.pid, g);
    ASSERT_FALSE(res);
    EXPECT_EQ(res.error(), EpistemicRefusal::NotArbitrated);
  }

  // declareExcitation validation: inverted interval & unknown predicate.
  const auto now = a.sim.steadyPoint();
  EXPECT_EQ(a.executor().declareExcitation(a.pid, "at", now, now).error(),
            EpistemicRefusal::InvalidHealthRequest);
  EXPECT_EQ(a.executor()
                .declareExcitation(a.pid, "at", now + milliseconds(100), now)
                .error(),
            EpistemicRefusal::InvalidHealthRequest);
  EXPECT_EQ(a.executor()
                .declareExcitation(a.pid, "no_such_pred", now,
                                   now + milliseconds(1000))
                .error(),
            EpistemicRefusal::NotArbitrated);

  // Oversized declaration (> kLivenessItemBudgetBytes) refused cleanly without
  // splitting, both at declareExcitation time and if streams grow after
  // declaration before the check runs.
  Side big;
  AgentSettings settings;
  settings.epistemic.maxSources = 200;
  big.launch(settings);
  const std::size_t overBudget =
      (kLivenessItemBudgetBytes - kFreezeGroupBytes) / kFreezeEntryBytes + 1;
  ASSERT_GT(kFreezeGroupBytes + overBudget * kFreezeEntryBytes,
            kLivenessItemBudgetBytes);
  for (std::size_t i = 0; i < overBudget - 1; ++i)
    bindDirect(big, principalOf(static_cast<int>(i), '9'), 1, std::nullopt,
               1000, 0.5);

  // Fits before the last binding: declaration succeeds.
  const auto from  = big.sim.steadyPoint();
  const auto until = from + milliseconds(1000);
  const auto lateDecl =
      big.executor().declareExcitation(big.pid, "at", from, until);
  ASSERT_TRUE(lateDecl);

  // Adding one more stream pushes it past budget: a new declaration refuses
  // IngressBackpressure without splitting, and the earlier declaration marks
  // `oversized` and posts nothing when its window arrives.
  bindDirect(big, principalOf(static_cast<int>(overBudget), '9'), 1,
             std::nullopt, 1000, 0.5);
  const auto refusedDecl =
      big.executor().declareExcitation(big.pid, "at", from, until);
  ASSERT_FALSE(refusedDecl);
  EXPECT_EQ(refusedDecl.error(), EpistemicRefusal::IngressBackpressure);

  const auto itemsBefore = big.executor().livenessItemsPosted();
  big.pass(1000);
  EXPECT_EQ(big.executor().livenessItemsPosted(), itemsBefore);
  const auto st = big.executor().excitationStatus(big.pid, *lateDecl);
  ASSERT_TRUE(st);
  EXPECT_TRUE(st->oversized);
  EXPECT_EQ(st->checks, 0U);
}

// --- 10. Telemetry freeze reason clearing -----------------------------------

TEST_F(VagentEpistemicFreeze,
       TelemetryFreezeReasonClearsOnlyOnResetNotMovementOrExpiry) {
  const auto s = principalOf(1, 'j');
  bindDirect(a, s, 1, std::nullopt, 1000, 0.5);
  ASSERT_EQ(observeAt(a, s, 5.0).kind, IngestOutcome::Kind::Committed);

  // Plant a device-origin reason with `kReasonFreeze = true` in the profile.
  const auto prof = *a.profile(s);
  WireRecord reason;
  reason.set(std::string(kReasonKind),
             WireValue::text(std::string(kReasonKindDegraded)));
  reason.set(std::string(kReasonCode), WireValue::text("sensor_stuck"));
  reason.set(std::string(kReasonOrigin),
             WireValue::text(std::string(kReasonOriginDevice)));
  reason.set(std::string(kReasonFreeze), WireValue::boolean(true));
  setField(a.arena(), a.vd(), prof, kProfileReasons,
           writeValue(a.arena(), a.vd(),
                      WireValue::list({WireValue::record(std::move(reason))})));

  const auto planted = a.health(s);
  ASSERT_TRUE(planted);
  EXPECT_TRUE(planted->frozen);
  EXPECT_EQ(planted->frozenStreams, 0U);
  ASSERT_EQ(planted->reasons.size(), 1U);
  EXPECT_TRUE(planted->reasons.front().freeze);

  // Reading movement >= freezeMinChange does NOT clear telemetry freeze.
  a.advance(100);
  ASSERT_EQ(observeAt(a, s, 25.0).kind, IngestOutcome::Kind::Committed);
  EXPECT_TRUE(a.health(s)->frozen);

  // Excitation freeze + expiry does NOT clear telemetry freeze.
  const auto from  = a.sim.steadyPoint();
  const auto until = from + milliseconds(1000);
  ASSERT_TRUE(a.executor().declareExcitation(a.pid, "at", from, until));
  emitSeries(a, {{s, std::vector<double>(8, 25.0)}}, 100);
  a.pass(200);
  EXPECT_EQ(a.health(s)->frozenStreams, 1U);
  EXPECT_TRUE(a.health(s)->frozen);
  a.pass(1000); // excitation freeze expires
  EXPECT_EQ(a.health(s)->frozenStreams, 0U);
  EXPECT_TRUE(a.health(s)->frozen);

  // Operator Reset clears it.
  EXPECT_EQ(act(a, Reset{0}, s), "Committed");
  const auto cleared = a.health(s);
  ASSERT_TRUE(cleared);
  EXPECT_FALSE(cleared->frozen);
  EXPECT_TRUE(cleared->reasons.empty());
}

// --- 11. Inactive profile pruning (§5.6) ------------------------------------

TEST_F(VagentEpistemicFreeze,
       PruningSkipsBoundDegradedSuspectFaultedPinnedAndLiveAndRefusesWhenNone) {
  auto launchCap2 = [&](Side &side) {
    AgentSettings settings;
    settings.epistemic.maxSources       = 2;
    settings.epistemic.suspectMinEvents = 1;
    settings.epistemic.suspectFraction  = 0.25;
    side.launch(settings);
  };
  const auto p1 = principalOf(1, 'k');
  const auto p2 = principalOf(2, 'k');
  const auto p3 = principalOf(3, 'k');

  // Helper: seed p1 & p2 with 1 reading each, optionally make p1 silent,
  // unbind p1 if requested, apply setup, then try p3 and expect
  // EpistemicBudget.
  auto expectNoPrune = [&](const char *label, bool unbindP1, bool silentP1,
                           const std::function<void(Side &)> &mutateP1) {
    SCOPED_TRACE(label);
    Side s;
    launchCap2(s);
    bindDirect(s, p1, 1, 500, std::nullopt, std::nullopt);
    bindDirect(s, p2, 1, 500, std::nullopt, std::nullopt);
    ASSERT_EQ(observeAt(s, p1, 1.0).kind, IngestOutcome::Kind::Committed);
    ASSERT_EQ(observeAt(s, p2, 2.0).kind, IngestOutcome::Kind::Committed);
    if (silentP1) {
      s.pass(600);
      ASSERT_TRUE(s.health(p1)->silent);
      // Keep p2 live so only p1 is under test.
      ASSERT_EQ(observeAt(s, p2, 2.1).kind, IngestOutcome::Kind::Committed);
      ASSERT_FALSE(s.health(p2)->silent);
    }
    if (mutateP1) mutateP1(s);
    if (unbindP1) {
      ASSERT_TRUE(s.executor().unbindSource(s.pid, p1, "at"));
      s.host->pump();
    }
    bindDirect(s, p3, 1, 500, std::nullopt, std::nullopt);
    const auto out = observeAt(s, p3, 3.0);
    EXPECT_EQ(out.kind, IngestOutcome::Kind::Refused);
    EXPECT_EQ(out.code, std::string(kTurnResultEpistemicBudget));
    EXPECT_FALSE(s.profileRetired(p1));
    EXPECT_FALSE(s.profile(p3));
  };

  // 1. Bound NOMINAL silent -> NOT pruned.
  expectNoPrune("bound NOMINAL silent", false, true, nullptr);

  // 2. Unbound DEGRADED silent -> NOT pruned.
  expectNoPrune("unbound DEGRADED silent", true, true, [&](Side &s) {
    ASSERT_EQ(act(s, Degrade{"warn"}, p1), "Committed");
    ASSERT_EQ(s.health(p1)->state, HealthState::Degraded);
  });

  // 3. Unbound SUSPECT silent -> NOT pruned.
  expectNoPrune("unbound SUSPECT silent", true, true, [&](Side &s) {
    // Plant a suspect reason (or raise refusal fraction above suspectFraction).
    const auto prof = *s.profile(p1);
    setField(s.arena(), s.vd(), prof, kProfileHealthRefusedWeight,
             writeValue(s.arena(), s.vd(), WireValue::real(10.0)));
    setField(s.arena(), s.vd(), prof, kProfileHealthWeight,
             writeValue(s.arena(), s.vd(), WireValue::real(10.0)));
    ASSERT_EQ(s.health(p1)->state, HealthState::Suspect);
  });

  // 4. Unbound FAULTED silent -> NOT pruned.
  expectNoPrune("unbound FAULTED silent", true, true, [&](Side &s) {
    ASSERT_EQ(act(s, Isolate{"bad"}, p1), "Committed");
    ASSERT_EQ(s.health(p1)->state, HealthState::Faulted);
  });

  // 5. Unbound NOMINAL silent with `pinned == true` record -> NOT pruned.
  expectNoPrune("unbound NOMINAL silent pinned", true, true, [&](Side &s) {
    const auto prof     = *s.profile(p1);
    const auto cloneDim = s.executor().context(s.pid)->core.dims().clone;
    const auto v        = s.arena().linked(prof, cloneDim);
    ASSERT_TRUE(v);
    const auto rName = s.arena().linked(*v, s.vd().values, true);
    ASSERT_TRUE(rName);
    auto head = *rName;
    while (const auto prev = s.arena().linked(head, s.vd().vars, true))
      head = *prev;
    setField(s.arena(), s.vd(), head, kObsPinned,
             writeValue(s.arena(), s.vd(), WireValue::boolean(true)));
  });

  // 6. Unbound NOMINAL live (heard, not silent) -> NOT pruned.
  expectNoPrune("unbound NOMINAL live", true, false, nullptr);
}

TEST_F(VagentEpistemicFreeze,
       PruningPicksOldestLastReceiveAndNeverHeardBeatsHeard) {
  const auto p1 = principalOf(1, 'm');
  const auto p2 = principalOf(2, 'm');
  const auto p3 = principalOf(3, 'm');

  // Case A: oldest `last_receive` wins among two unbound NOMINAL silent
  // profiles.
  {
    Side s;
    AgentSettings settings;
    settings.epistemic.maxSources = 2;
    s.launch(settings);
    bindDirect(s, p1, 1, 500, std::nullopt, std::nullopt);
    bindDirect(s, p2, 1, 500, std::nullopt, std::nullopt);
    ASSERT_EQ(observeAt(s, p2, 2.0).kind, IngestOutcome::Kind::Committed);
    s.advance(100);
    ASSERT_EQ(observeAt(s, p1, 1.0).kind, IngestOutcome::Kind::Committed);
    s.pass(600);
    ASSERT_TRUE(s.health(p1)->silent);
    ASSERT_TRUE(s.health(p2)->silent);
    ASSERT_TRUE(s.executor().unbindSource(s.pid, p1, "at"));
    ASSERT_TRUE(s.executor().unbindSource(s.pid, p2, "at"));
    s.host->pump();

    bindDirect(s, p3, 1, 500, std::nullopt, std::nullopt);
    ASSERT_EQ(observeAt(s, p3, 3.0).kind, IngestOutcome::Kind::Committed);
    // p2 had older `last_receive` than p1 -> p2 pruned, p1 stays live.
    EXPECT_TRUE(s.profileRetired(p2));
    EXPECT_FALSE(s.profileRetired(p1));
    EXPECT_TRUE(s.profile(p3));
  }

  // Case B: never-heard silent profile beats a heard silent profile.
  {
    Side s;
    AgentSettings settings;
    settings.epistemic.maxSources = 2;
    s.launch(settings);
    bindDirect(s, p1, 1, 500, std::nullopt, std::nullopt);
    bindDirect(s, p2, 1, 500, std::nullopt, std::nullopt);
    // Only p1 commits a reading; p2 is never heard and gets a profile on
    // heartbeat timeout with no `last_receive`.
    ASSERT_EQ(observeAt(s, p1, 1.0).kind, IngestOutcome::Kind::Committed);
    s.pass(600);
    ASSERT_TRUE(s.health(p1)->silent);
    ASSERT_TRUE(s.health(p2)->silent);
    ASSERT_FALSE(s.field(*s.profile(p2), kProfileLastReceive));
    ASSERT_TRUE(s.field(*s.profile(p1), kProfileLastReceive));
    ASSERT_TRUE(s.executor().unbindSource(s.pid, p1, "at"));
    ASSERT_TRUE(s.executor().unbindSource(s.pid, p2, "at"));
    s.host->pump();

    bindDirect(s, p3, 1, 500, std::nullopt, std::nullopt);
    ASSERT_EQ(observeAt(s, p3, 3.0).kind, IngestOutcome::Kind::Committed);
    EXPECT_TRUE(s.profileRetired(p2));
    EXPECT_FALSE(s.profileRetired(p1));
    EXPECT_TRUE(s.profile(p3));
  }
}

TEST_F(VagentEpistemicFreeze,
       PruningTieBreaksLexicographicallyIncludingNumericTokensAcrossResume) {
  // Check 64-hex numeric-looking pairs where lexicographical order and numeric
  // order disagree (`0...1e99` vs `0...2000` and `0...1000` vs `0...1e02`),
  // plus leading-zero `0...0009` vs `0...0010`, across checkpoint & resume
  // (which retypes numeric-looking cells).
  const auto pad = [](std::string_view suffix) {
    return std::string(64 - suffix.size(), '0') + std::string(suffix);
  };
  const std::vector<std::pair<std::string, std::string>> pairs = {
      {pad("1e99"), pad("2000")},
      {pad("1000"), pad("1e02")},
      {pad("0009"), pad("0010")},
  };
  for (const auto &[lexFirst, lexSecond] : pairs) {
    SCOPED_TRACE(lexFirst + " vs " + lexSecond);
    Side s;
    AgentSettings settings;
    settings.epistemic.maxSources = 2;
    s.launch(settings);
    // Bind lexSecond FIRST so trust-rank order puts lexSecond before lexFirst,
    // ensuring tie-break actually compares text instead of picking first seen.
    bindDirect(s, lexSecond, 1, 500, std::nullopt, std::nullopt);
    bindDirect(s, lexFirst, 1, 500, std::nullopt, std::nullopt);
    // Both go silent never-heard -> equal (absent) `last_receive`.
    s.pass(600);
    ASSERT_TRUE(s.health(lexFirst)->silent);
    ASSERT_TRUE(s.health(lexSecond)->silent);

    // Checkpoint and resume on a fresh host so numeric-looking principal cells
    // go through checkpoint serialization and retyping.
    const auto saved = s.executor().checkpoint(s.pid);
    ASSERT_TRUE(saved) << toString(saved.error());
    Resumed r;
    Side &b    = r.side;
    b.sim.wall = s.sim.wall;
    ASSERT_TRUE(b.resume(*saved, settings));
    // Neither lexFirst nor lexSecond is bound on b; bind a third source and
    // commit -> must prune `lexFirst` (lexicographically smaller).
    const auto p3 = principalOf(99, 'n');
    bindDirect(b, p3, 1, 500, std::nullopt, std::nullopt);
    ASSERT_EQ(observeAt(b, p3, 7.0).kind, IngestOutcome::Kind::Committed);
    EXPECT_TRUE(b.profileRetired(lexFirst));
    EXPECT_FALSE(b.profileRetired(lexSecond));
  }
}

TEST_F(VagentEpistemicFreeze,
       PrunedProfileBecomesTombstoneWithdrawsSupportsAndPreservesFloor) {
  Side s;
  AgentSettings settings;
  settings.epistemic.maxSources = 2;
  s.launch(settings);

  const auto p1 = principalOf(1, 'p');
  const auto p2 = principalOf(2, 'p');
  const auto p3 = principalOf(3, 'p');
  bindDirect(s, p1, 3, 500, std::nullopt, std::nullopt);
  bindDirect(s, p2, 1, 500, std::nullopt, std::nullopt);
  ASSERT_EQ(observeAt(s, p1, 4.0, "k1", 3).kind,
            IngestOutcome::Kind::Committed);
  ASSERT_EQ(observeAt(s, p2, 5.0, "k2", 1).kind,
            IngestOutcome::Kind::Committed);
  ASSERT_EQ(s.drops(), 0);

  s.pass(600);
  ASSERT_TRUE(s.health(p1)->silent);
  ASSERT_EQ(observeAt(s, p2, 5.1, "k2", 1).kind,
            IngestOutcome::Kind::Committed);
  ASSERT_TRUE(s.executor().unbindSource(s.pid, p1, "at"));
  s.host->pump();
  const auto dropsBeforePrune = s.drops();

  bindDirect(s, p3, 1, 500, std::nullopt, std::nullopt);
  ASSERT_EQ(observeAt(s, p3, 6.0, "k3", 1).kind,
            IngestOutcome::Kind::Committed);

  // Tombstone invariants: retired == true, dedup & streams cleared, supports
  // withdrawn and `-at` settled.
  const auto prof = s.profile(p1);
  ASSERT_TRUE(prof);
  EXPECT_TRUE(s.profileRetired(p1));
  EXPECT_FALSE(s.field(*prof, kProfileDedup));
  EXPECT_FALSE(s.field(*prof, kProfileStreams));
  EXPECT_EQ(s.drops(), dropsBeforePrune + 1);

  // Incarnation floor preserved: rebinding at <= 3 refuses StaleIncarnation.
  for (const std::uint64_t staleInc : {1ULL, 3ULL}) {
    EpistemicSourceGrant g{"rebind-stale", p1, staleInc, "at",
                           std::chrono::hours(1)};
    const auto res = s.executor().bindSource(s.pid, g);
    ASSERT_FALSE(res);
    EXPECT_EQ(res.error(), EpistemicRefusal::StaleIncarnation);
  }
  // Unbind p2 & let it go silent so p1 can revive at incarnation 4, or bump
  // maxSources on a fresh check: here p2 is live & p3 is live, so unbind p2
  // and retire it first so slot opens for p1 at incarnation 4.
  ASSERT_TRUE(s.executor().unbindSource(s.pid, p2, "at"));
  ASSERT_TRUE(s.executor().retireSource(s.pid, p2));
  s.host->pump();
  bindDirect(s, p1, 4, 500, std::nullopt, std::nullopt);
  ASSERT_EQ(observeAt(s, p1, 4.5, "k1", 4).kind,
            IngestOutcome::Kind::Committed);
  EXPECT_FALSE(s.profileRetired(p1));
}

TEST_F(VagentEpistemicFreeze,
       PruningRollsBackAtomicallyIfNewObservationRefuses) {
  Side s;
  AgentSettings settings;
  settings.epistemic.maxSources = 2;
  // Measure cells with 2 profiles and set ceiling tight enough that a 3rd
  // observation fails `admitCells` AFTER `rtPruneProfile_` ran in the turn.
  s.launch(settings);
  const auto p1 = principalOf(1, 'q');
  const auto p2 = principalOf(2, 'q');
  const auto p3 = principalOf(3, 'q');
  bindDirect(s, p1, 2, 500, std::nullopt, std::nullopt);
  bindDirect(s, p2, 1, 500, std::nullopt, std::nullopt);
  ASSERT_EQ(observeAt(s, p1, 1.0, "k1", 2).kind,
            IngestOutcome::Kind::Committed);
  ASSERT_EQ(observeAt(s, p2, 2.0, "k2", 1).kind,
            IngestOutcome::Kind::Committed);
  const auto usedTwo = *s.executor().epistemicCells(s.pid);

  // Re-run with a ceiling right at `usedTwo + 2 * healthBound`: p1 + p2 commit,
  // p1 goes silent (+6 cells, exempt), and p3's turn prunes p1 then exceeds the
  // ceiling and rolls back atomically.
  Side tight;
  AgentSettings tightSettings;
  tightSettings.epistemic.maxSources = 2;
  const auto reserveTwo              = static_cast<std::size_t>(
      2 * healthBound(tightSettings.epistemic.healthReasons,
                                   tightSettings.epistemic.healthDeviceReasons,
                                   tightSettings.epistemic.healthEvidenceReasons,
                                   tightSettings.epistemic.healthActions));
  tightSettings.epistemic.cells = usedTwo + reserveTwo;
  tight.launch(tightSettings);
  bindDirect(tight, p1, 2, 500, std::nullopt, std::nullopt);
  bindDirect(tight, p2, 1, 5000, std::nullopt, std::nullopt);
  ASSERT_EQ(observeAt(tight, p1, 1.0, "k1", 2).kind,
            IngestOutcome::Kind::Committed);
  ASSERT_EQ(observeAt(tight, p2, 2.0, "k2", 1).kind,
            IngestOutcome::Kind::Committed);
  tight.pass(600);
  ASSERT_TRUE(tight.health(p1)->silent);
  ASSERT_FALSE(tight.health(p2)->silent);
  ASSERT_TRUE(tight.executor().unbindSource(tight.pid, p1, "at"));
  tight.host->pump();
  ASSERT_EQ(tight.drops(), 0);

  bindDirect(tight, p3, 1, 500, std::nullopt, std::nullopt);
  const auto out = observeAt(tight, p3, 3.0, "k3", 1);
  ASSERT_EQ(out.kind, IngestOutcome::Kind::Refused);
  EXPECT_EQ(out.code, std::string(kTurnResultEpistemicBudget));

  // Atomic rollback: p1 was NOT retired, its streams/dedup/supports survived,
  // no `-at` settled, and p3 has no profile.
  EXPECT_FALSE(tight.profileRetired(p1));
  const auto prof1 = tight.profile(p1);
  ASSERT_TRUE(prof1);
  EXPECT_TRUE(tight.field(*prof1, kProfileDedup));
  EXPECT_TRUE(tight.field(*prof1, kProfileStreams));
  EXPECT_EQ(tight.drops(), 0);
  EXPECT_FALSE(tight.profile(p3));
}

// --- 12. Live resume & rebase of `frozen_until` (§8) ------------------------

TEST_F(VagentEpistemicFreeze,
       ResumeRebasesFrozenUntilAndFiresUnfreezeOnNewHost) {
  const auto s = principalOf(1, 'r');
  bindDirect(a, s, 1, std::nullopt, 1000, 0.5);
  const auto from  = a.sim.steadyPoint();
  const auto until = from + milliseconds(3000);
  ASSERT_TRUE(a.executor().declareExcitation(a.pid, "at", from, until));

  emitSeries(a, {{s, std::vector<double>(8, 8.0)}}, 100);
  a.pass(200); // at from + 1000ms; frozen_until = from + 4000ms
  ASSERT_TRUE(a.health(s)->frozen);
  const auto oldInstance = a.executor().clockInstance();
  const double oldUntil  = *a.streamFrozenUntil(s, "at");
  const auto saved       = a.executor().checkpoint(a.pid);
  ASSERT_TRUE(saved) << toString(saved.error());

  // Resume on host B with different steady epoch (-1000s) and wall +1s later.
  Resumed r;
  Side &b    = r.side;
  b.sim.wall = a.sim.wall + 1 * kNanosPerSecond;
  AgentSettings settings;
  settings.epistemic.history           = 16;
  settings.epistemic.freezeMinReadings = 8;
  ASSERT_TRUE(b.resume(*saved, settings));
  ASSERT_NE(b.executor().clockInstance(), oldInstance);
  // Before rebind, carried value is bit-identical.
  EXPECT_EQ(std::bit_cast<std::uint64_t>(*b.streamFrozenUntil(s, "at")),
            std::bit_cast<std::uint64_t>(oldUntil));

  // Rebind triggers the first clock turn which rebases `frozen_until` and
  // re-arms the `Unfreeze` timer from the rebased stamp.
  bindDirect(b, s, 1, std::nullopt, 1000, 0.5);
  const auto req =
      b.executor().requestClockRebase(b.pid, oldInstance, oldUntil);
  ASSERT_TRUE(req);
  b.host->pump();
  const auto ans = b.executor().clockRebaseResult(*req);
  ASSERT_TRUE(ans);
  ASSERT_EQ(ans->status, AgentExecutor::ClockRebase::Status::Rebased);
  const double expectedUntil = oldUntil + ans->delta - ans->uncertainty;

  ASSERT_TRUE(b.health(s)->frozen);
  ASSERT_TRUE(b.streamFrozenUntil(s, "at"));
  EXPECT_NEAR(*b.streamFrozenUntil(s, "at"), expectedUntil, 1e-6);
  EXPECT_GT(b.executor().livenessEntries(), 0U);

  // Advance host B's steady clock to just before and then past rebased expiry.
  const double remainingSec = expectedUntil - b.sim.steadySeconds();
  ASSERT_GT(remainingSec, 0.5);
  const auto almostMs =
      static_cast<std::int64_t>(std::floor(remainingSec * 1000.0)) - 5;
  b.pass(almostMs);
  EXPECT_TRUE(b.health(s)->frozen);
  b.pass(20);
  EXPECT_FALSE(b.health(s)->frozen);
  EXPECT_EQ(b.health(s)->frozenStreams, 0U);
  EXPECT_FALSE(b.streamFrozenUntil(s, "at"));
}

TEST_F(VagentEpistemicFreeze, FailedRebaseClearsUnrebasableFrozenFlagAndUntil) {
  const auto s = principalOf(1, 's');
  bindDirect(a, s, 1, std::nullopt, 1000, 0.5);
  const auto from  = a.sim.steadyPoint();
  const auto until = from + milliseconds(3000);
  ASSERT_TRUE(a.executor().declareExcitation(a.pid, "at", from, until));
  emitSeries(a, {{s, std::vector<double>(8, 8.0)}}, 100);
  a.pass(200);
  ASSERT_TRUE(a.health(s)->frozen);
  ASSERT_TRUE(a.streamFrozenUntil(s, "at"));

  // Strip `liveness_instance` so the resume rebase fails.
  setField(a.arena(), a.vd(), *a.profile(s), kProfileLivenessInstance,
           std::nullopt);
  const auto saved = a.executor().checkpoint(a.pid);
  ASSERT_TRUE(saved) << toString(saved.error());

  Resumed r;
  Side &b    = r.side;
  b.sim.wall = a.sim.wall;
  ASSERT_TRUE(b.resume(*saved));
  bindDirect(b, s, 1, std::nullopt, 1000, 0.5);
  const auto health = b.health(s);
  ASSERT_TRUE(health);
  EXPECT_TRUE(health->silent);
  EXPECT_EQ(health->silentCause, std::string(kSilentCauseRebase));
  EXPECT_FALSE(health->frozen);
  EXPECT_EQ(health->frozenStreams, 0U);
  EXPECT_FALSE(b.streamFrozen(s, "at"));
  EXPECT_FALSE(b.streamFrozenUntil(s, "at"));
  EXPECT_EQ(b.executor().livenessEntries(), 0U);
}

// --- 13. Per-stream cell delta & 128-stream freeze_check benchmark (§12) ----

TEST_F(VagentEpistemicFreeze, FreezeCellDeltaPerStream) {
  const auto s = principalOf(1, 't');
  bindDirect(a, s, 1, std::nullopt, 1000, 0.5);
  const auto from  = a.sim.steadyPoint();
  const auto until = from + milliseconds(1000);
  ASSERT_TRUE(a.executor().declareExcitation(a.pid, "at", from, until));

  emitSeries(a, {{s, std::vector<double>(8, 9.0)}}, 100);
  const auto beforeFreeze = *a.executor().epistemicCells(a.pid);
  a.pass(200);
  ASSERT_TRUE(a.health(s)->frozen);
  const auto afterFreeze = *a.executor().epistemicCells(a.pid);
  a.pass(1000);
  ASSERT_FALSE(a.health(s)->frozen);
  const auto afterUnfreeze = *a.executor().epistemicCells(a.pid);

  std::printf("MEASURE freeze cells: before=%zu after=%zu (+%zu) "
              "unfrozen=%zu (delta=%+zd)\n",
              beforeFreeze, afterFreeze, afterFreeze - beforeFreeze,
              afterUnfreeze,
              static_cast<std::ptrdiff_t>(afterUnfreeze) -
                  static_cast<std::ptrdiff_t>(beforeFreeze));
  // `ML-5` retroactively stamps `obs.frozen = true` (+2 cells) on all 8
  // retained observations in the freeze window, and keeps that stamp across
  // unfreeze so frozen readings never train.
  EXPECT_EQ(afterFreeze - beforeFreeze, 4U + 2U * 8U);
  // `callClearField` detaches `frozen_until`'s value cell while keeping its
  // field-name cell (1 cell) and `frozen = false` stays (2 cells).
  EXPECT_EQ(afterUnfreeze - beforeFreeze, 3U + 2U * 8U);
}

TEST_F(VagentEpistemicFreeze,
       Benchmark128StreamsFreezeCheckCommitsWithinGrant) {
  Side bench;
  AgentSettings settings;
  settings.epistemic.maxSources        = 128;
  settings.epistemic.history           = 8;
  settings.epistemic.freezeMinReadings = 8;
  settings.epistemic.freezeMajority    = 0.5;
  settings.epistemic.cells             = 256 * 1024;
  settings.epistemic.ingressQueue      = 256;
  bench.launch(settings);

  constexpr int kStreams = 128;
  std::vector<std::string> sources;
  sources.reserve(kStreams);
  for (int i = 0; i < kStreams; ++i) {
    sources.push_back(principalOf(i, 'z'));
    bindDirect(bench, sources.back(), 1, std::nullopt, 1000, 0.5);
  }

  const auto from  = bench.sim.steadyPoint();
  const auto until = from + milliseconds(2000);
  const auto decl =
      bench.executor().declareExcitation(bench.pid, "at", from, until);
  ASSERT_TRUE(decl) << epistemicRefusalName(decl.error());

  // 127 streams move, 1 stream (index 0) is stuck across 8 readings.
  for (int r = 0; r < 8; ++r) {
    bench.advance(100);
    for (int i = 0; i < kStreams; ++i) {
      const double v = i == 0 ? 10.0 : 10.0 + 0.1 * static_cast<double>(r);
      const auto out = observeAt(bench, sources[i], v);
      ASSERT_EQ(out.kind, IngestOutcome::Kind::Committed)
          << "stream " << i << " reading " << r << ": "
          << out.code.value_or("?");
    }
  }

  bench.advance(200); // window end = from + 1000ms
  const auto cyclesBefore = bench.cycles();
  const auto slotsBefore  = bench.slots();
  const auto wallStart    = std::chrono::steady_clock::now();
  bench.wake();
  const auto wallEnd     = std::chrono::steady_clock::now();
  const auto cyclesSpent = bench.cycles() - cyclesBefore;
  const auto slotsSpent  = bench.slots() - slotsBefore;
  const auto elapsedUs =
      std::chrono::duration_cast<std::chrono::microseconds>(wallEnd - wallStart)
          .count();

  const auto st = bench.executor().excitationStatus(bench.pid, *decl);
  ASSERT_TRUE(st);
  EXPECT_FALSE(st->oversized);
  EXPECT_FALSE(st->unconfirmed);
  EXPECT_EQ(st->checks, 1U);
  EXPECT_EQ(st->lastEvaluated, static_cast<std::uint64_t>(kStreams));
  EXPECT_EQ(st->lastCandidates, 1U);
  EXPECT_EQ(st->flagged, 1U);
  EXPECT_TRUE(bench.health(sources[0])->frozen);
  EXPECT_FALSE(bench.health(sources[1])->frozen);

  std::printf("MEASURE freeze_check 128x8: cycles=%llu slots=%zu "
              "latency=%lld us\n",
              static_cast<unsigned long long>(cyclesSpent), slotsSpent,
              static_cast<long long>(elapsedUs));
  RecordProperty("freeze_check_128x8_cycles", static_cast<int>(cyclesSpent));
  RecordProperty("freeze_check_128x8_slots", static_cast<int>(slotsSpent));
  RecordProperty("freeze_check_128x8_us", static_cast<int>(elapsedUs));
}

// --- M2 Review Regressions: SENS-1/ML-1, ML-2, ML-3, ML-5 ------------------

TEST_F(VagentEpistemicFreeze,
       TwoContinuousPredicatesEvaluateMovementAndStuckWithoutFalseFreeze) {
  constexpr auto kTwoContProgram = R"vagent(
predicate at(key who: Str, x: Float)
  arbitrated by truest(model: "beta_reputation", min_confidence: 0.5,
    prior_alpha: 1, prior_beta: 1, clock: "wall", max_age: 10s,
    cluster_tolerance: 0.5, frame: "enu", units: "m",
    min_variance: 0.0001, max_variance: 100.0)
predicate temp(t: Float)
  arbitrated by truest(model: "beta_reputation", min_confidence: 0.5,
    prior_alpha: 1, prior_beta: 1, clock: "wall", max_age: 10s,
    cluster_tolerance: 0.5, frame: "enu", units: "m",
    min_variance: 0.0001, max_variance: 100.0)
event Quit { }
agent A {
  on Quit { terminate }
}
)vagent";

  Side two;
  AgentSettings settings;
  settings.epistemic.history           = 8;
  settings.epistemic.freezeMinReadings = 4;
  settings.epistemic.freezeMajority    = 0.5;
  two.launch(settings, true, 10'000'000, kTwoContProgram);

  const auto observeTemp = [&](const std::string &principal, double value) {
    CheckedObservation obs;
    obs.principal      = principal;
    obs.incarnation    = 1;
    obs.sequence       = ++sequence;
    obs.eventId        = "tmp-" + std::to_string(obs.sequence);
    obs.predicate      = "temp";
    obs.tuple          = {WireValue::real(value)};
    obs.frame          = "enu";
    obs.units          = "m";
    obs.variance       = 0.25;
    const auto wallSec = static_cast<double>(two.sim.wall) /
                         static_cast<double>(kNanosPerSecond);
    setTimes(obs, wallSec - 0.05, 0.01);
    obs.clockBasis     = "wall";
    const auto receipt = two.executor().observe(two.pid, obs);
    EXPECT_TRUE(receipt.has_value());
    two.host->pump();
  };

  // Predicate 1 (keyed `at`): 3 moving + 1 stuck.
  const std::vector<std::string> atSrcs = {
      principalOf(1, 'm'), principalOf(2, 'm'), principalOf(3, 'm'),
      principalOf(4, 'm')};
  for (const auto &s : atSrcs) bindDirect(two, s, 1, std::nullopt, 1000, 0.5);

  // Predicate 2 (keyless `temp`): 3 moving + 1 stuck.
  const std::vector<std::string> tmpSrcs = {
      principalOf(1, 'n'), principalOf(2, 'n'), principalOf(3, 'n'),
      principalOf(4, 'n')};
  for (const auto &s : tmpSrcs)
    bindDirect(two, s, 1, std::nullopt, 1000, 0.5, "temp");

  const auto from  = two.sim.steadyPoint();
  const auto until = from + milliseconds(1000);
  const auto declAt =
      two.executor().declareExcitation(two.pid, "at", from, until);
  ASSERT_TRUE(declAt) << epistemicRefusalName(declAt.error());
  const auto declTmp =
      two.executor().declareExcitation(two.pid, "temp", from, until);
  ASSERT_TRUE(declTmp) << epistemicRefusalName(declTmp.error());

  for (int r = 0; r < 5; ++r) {
    two.advance(150);
    for (std::size_t i = 0; i < atSrcs.size(); ++i) {
      const double v = i == 0 ? 10.0 : 10.0 + 0.3 * static_cast<double>(r);
      ASSERT_EQ(observeAt(two, atSrcs[i], v).kind,
                IngestOutcome::Kind::Committed);
    }
    for (std::size_t i = 0; i < tmpSrcs.size(); ++i) {
      const double v = i == 0 ? 20.0 : 20.0 + 0.3 * static_cast<double>(r);
      observeTemp(tmpSrcs[i], v);
    }
  }

  two.advance(300);
  two.wake();

  const auto stAt = two.executor().excitationStatus(two.pid, *declAt);
  ASSERT_TRUE(stAt);
  EXPECT_EQ(stAt->lastEvaluated, 4U);
  EXPECT_EQ(stAt->lastCandidates, 1U);
  EXPECT_EQ(stAt->flagged, 1U);
  EXPECT_TRUE(two.health(atSrcs[0])->frozen);
  for (std::size_t i = 1; i < atSrcs.size(); ++i)
    EXPECT_FALSE(two.health(atSrcs[i])->frozen);

  const auto stTmp = two.executor().excitationStatus(two.pid, *declTmp);
  ASSERT_TRUE(stTmp);
  EXPECT_EQ(stTmp->lastEvaluated, 4U);
  EXPECT_EQ(stTmp->lastCandidates, 1U);
  EXPECT_EQ(stTmp->flagged, 1U);
  EXPECT_TRUE(two.health(tmpSrcs[0])->frozen);
  for (std::size_t i = 1; i < tmpSrcs.size(); ++i)
    EXPECT_FALSE(two.health(tmpSrcs[i])->frozen);
}

TEST_F(VagentEpistemicFreeze,
       KeyedStreamConstantPerKeyStillFlaggedAndSubThresholdKeysNotEvaluated) {
  // Subcase A: 1 source emits 2 constant keys differing by 10.0 (>= 0.5).
  // Per-key evaluation (ML-3) must NOT let cross-key delta mask stuck keys.
  const auto stuck = principalOf(1, 'k');
  bindDirect(a, stuck, 1, std::nullopt, 1000, 0.5);
  const auto from  = a.sim.steadyPoint();
  const auto until = from + milliseconds(1000);
  const auto decl  = a.executor().declareExcitation(a.pid, "at", from, until);
  ASSERT_TRUE(decl) << epistemicRefusalName(decl.error());

  for (int r = 0; r < 8; ++r) {
    a.advance(100);
    ASSERT_EQ(observeAt(a, stuck, 10.0, "k1").kind,
              IngestOutcome::Kind::Committed);
    ASSERT_EQ(observeAt(a, stuck, 20.0, "k2").kind,
              IngestOutcome::Kind::Committed);
  }
  a.advance(300);
  a.wake();
  const auto st = a.executor().excitationStatus(a.pid, *decl);
  ASSERT_TRUE(st);
  EXPECT_EQ(st->lastEvaluated, 1U);
  EXPECT_EQ(st->flagged, 1U);
  EXPECT_TRUE(a.health(stuck)->frozen);

  // Subcase B: 2 keys each having freezeMinReadings - 1 (7) readings ->
  // total is 14 >= 8, but neither key reaches 8, so NOT evaluated.
  Side sub;
  AgentSettings settings;
  settings.epistemic.history           = 16;
  settings.epistemic.freezeMinReadings = 8;
  settings.epistemic.freezeMajority    = 0.5;
  sub.launch(settings);

  const auto sparse = principalOf(2, 'k');
  bindDirect(sub, sparse, 1, std::nullopt, 1000, 0.5);
  const auto from2  = sub.sim.steadyPoint();
  const auto until2 = from2 + milliseconds(1000);
  const auto decl2 =
      sub.executor().declareExcitation(sub.pid, "at", from2, until2);
  ASSERT_TRUE(decl2) << epistemicRefusalName(decl2.error());

  for (int r = 0; r < 7; ++r) {
    sub.advance(100);
    ASSERT_EQ(observeAt(sub, sparse, 10.0, "k1").kind,
              IngestOutcome::Kind::Committed);
    ASSERT_EQ(observeAt(sub, sparse, 20.0, "k2").kind,
              IngestOutcome::Kind::Committed);
  }
  sub.advance(400);
  sub.wake();
  const auto st2 = sub.executor().excitationStatus(sub.pid, *decl2);
  ASSERT_TRUE(st2);
  EXPECT_EQ(st2->lastEvaluated, 0U);
  EXPECT_EQ(st2->flagged, 0U);
  EXPECT_FALSE(sub.health(sparse)->frozen);
}

TEST_F(VagentEpistemicFreeze,
       DefaultFreezeMinReadingsWorksOutOfTheBoxWithDefaultHistory) {
  Side def;
  const AgentSettings defaults;
  EXPECT_EQ(defaults.epistemic.history, 4U);
  EXPECT_EQ(defaults.epistemic.freezeMinReadings, 4);
  def.launch(defaults);

  const auto s = principalOf(1, 'd');
  bindDirect(def, s, 1, std::nullopt, 1000, 0.5);
  const auto from  = def.sim.steadyPoint();
  const auto until = from + milliseconds(1000);
  const auto decl =
      def.executor().declareExcitation(def.pid, "at", from, until);
  ASSERT_TRUE(decl) << epistemicRefusalName(decl.error());

  for (int r = 0; r < 4; ++r) {
    def.advance(200);
    ASSERT_EQ(observeAt(def, s, 10.0).kind, IngestOutcome::Kind::Committed);
  }
  def.advance(300);
  def.wake();
  const auto st = def.executor().excitationStatus(def.pid, *decl);
  ASSERT_TRUE(st);
  EXPECT_EQ(st->lastEvaluated, 1U);
  EXPECT_EQ(st->flagged, 1U);
  EXPECT_TRUE(def.health(s)->frozen);
}

TEST_F(VagentEpistemicFreeze,
       ExactThreeOfThirtyMajorityBoundaryTriggersUnconfirmed) {
  Side maj;
  AgentSettings settings;
  settings.epistemic.maxSources        = 64;
  settings.epistemic.history           = 4;
  settings.epistemic.freezeMinReadings = 4;
  settings.epistemic.freezeMajority    = 0.1;
  settings.epistemic.cells             = 128 * 1024;
  settings.epistemic.ingressQueue      = 128;
  maj.launch(settings);

  constexpr int kTotal = 30;
  std::vector<std::string> sources;
  sources.reserve(kTotal);
  for (int i = 0; i < kTotal; ++i) {
    sources.push_back(principalOf(i, 'q'));
    bindDirect(maj, sources.back(), 1, std::nullopt, 1000, 0.5);
  }

  const auto from  = maj.sim.steadyPoint();
  const auto until = from + milliseconds(1000);
  const auto decl =
      maj.executor().declareExcitation(maj.pid, "at", from, until);
  ASSERT_TRUE(decl) << epistemicRefusalName(decl.error());

  // 3 stuck + 27 moving: exact 3/30 == 0.1 boundary must be unconfirmed.
  for (int r = 0; r < 4; ++r) {
    maj.advance(200);
    for (int i = 0; i < kTotal; ++i) {
      const double v = i < 3 ? 10.0 : 10.0 + 0.3 * static_cast<double>(r);
      ASSERT_EQ(observeAt(maj, sources[i], v).kind,
                IngestOutcome::Kind::Committed);
    }
  }
  maj.advance(300);
  maj.wake();

  const auto st = maj.executor().excitationStatus(maj.pid, *decl);
  ASSERT_TRUE(st);
  EXPECT_EQ(st->lastEvaluated, 30U);
  EXPECT_EQ(st->lastCandidates, 3U);
  EXPECT_TRUE(st->unconfirmed);
  EXPECT_EQ(st->flagged, 0U);
  for (const auto &s : sources) EXPECT_FALSE(maj.health(s)->frozen);
}

} // namespace
