/**
 * @file vagent_epistemic_report_test.cpp
 * @brief P19 I3-3d: authenticated sensor health reports end to end
 *        (`i3-3-design.md` sections 6, 6.1, 6.2, 8, 12, 13.7): vocabulary,
 *        actions (`raise`, `clear`, `fail`), withheld `fail`/`raise` (S-2),
 *        three per-origin bounds (A21, ML M2), report rate limiting (S-11),
 *        device-only audit eviction & F28 merge, latched/relay/security
 *        boundaries, telemetry `freeze` end-to-end, and operator `Clear` by
 *        origin (A20).
 */
#include <gtest/gtest.h>

#include <bit>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "common/xanadu/identity/standard_crypto_engine.hpp"
#include "common/xanadu/merkle_ledger.hpp"
#include "common/xanadu/vagent/runtime/epistemic_abi_health.hpp"
#include "common/xanadu/vagent/runtime/epistemic_adapter.hpp"
#include "common/xanadu/vagent/runtime/epistemic_adapter_wire.hpp"
#include "common/xanadu/vagent/runtime/epistemic_health.hpp"
#include "common/xanadu/vagent/runtime/health_grants.hpp"
#include "common/xanadu/vagent/runtime/program.hpp"
#include "common/xanadu/vagent/runtime/runtime_abi.hpp"
#include "common/xanadu/zigzag/cell_views.hpp"

namespace {

using namespace xanadu::vagent::runtime;
namespace id = xanadu::identity;
using std::chrono::milliseconds;
using xanadu::identity::ActorPid;
using zigzag::CellRef;

constexpr auto kProgram = R"vagent(
predicate at(key who: Str, x: Float)
  arbitrated by truest(model: "beta_reputation", min_confidence: 0.5,
    prior_alpha: 1, prior_beta: 1, clock: "wall", max_age: 10s,
    cluster_tolerance: 0.5, frame: "enu", units: "m",
    min_variance: 0.0001, max_variance: 100.0)
event Quit { }
agent A {
  var adds: Int := 0
  var drops: Int := 0
  on +at(?w, ?x) { adds := adds + 1 }
  on -at(?w, ?x) { drops := drops + 1 }
  on Quit { terminate }
}
)vagent";

constexpr std::int64_t kNanosPerMilli = 1'000'000;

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
  void advance(std::int64_t ns) {
    steady += ns;
    wall += ns;
  }
  [[nodiscard]] std::chrono::steady_clock::time_point steadyPoint() const {
    return std::chrono::steady_clock::time_point(
        std::chrono::steady_clock::duration(steady));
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

struct AuditRow {
  std::int64_t seq{};
  std::string kind;
  std::string code;
  std::string issuer;
  std::optional<std::string> grant;
  std::int64_t count{};
};

struct Side {
  SimClock sim;
  std::unique_ptr<LocalHost> host;
  ActorPid pid;

  explicit Side(std::int64_t steadyBias = 0) : sim(steadyBias) {}

  void launch(AgentSettings settings = {}, bool synchronised = true) {
    auto program = CompiledProgram::fromSource(kProgram);
    ASSERT_TRUE(program) << program.error();
    LocalHost::Options options;
    options.clock    = sim.agentClock();
    options.settings = std::move(settings);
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

  std::expected<void, TransferRefusal> upgrade() {
    auto next = CompiledProgram::fromSource(std::string(kProgram) + "\n");
    EXPECT_TRUE(next) << next.error();
    auto held = host->retainProgram(std::move(*next));
    EXPECT_TRUE(held);
    host->pump();
    executor().drainNotifications();
    return host->upgrade(pid, held);
  }

  AgentExecutor &executor() { return host->executor(); }
  zigzag::ArenaManifold &arena() {
    return const_cast<zigzag::ArenaManifold &>(executor().context(pid)->arena);
  }
  ValueDims vd() { return valueDims(executor().context(pid)->core); }

  void advanceMs(std::int64_t ms) { sim.advance(ms * kNanosPerMilli); }
  void passMs(std::int64_t ms) {
    advanceMs(ms);
    executor().tick();
    host->pump();
  }

  std::optional<CellRef> profile(const std::string &principal) {
    const auto dims  = registerDimensions(arena());
    const auto agent = *executor().agentCell(pid);
    for (const auto p : zigzag::rankAfter(arena(), agent, dims.trust))
      if (arena().textOf(p) == principal) return p;
    return std::nullopt;
  }
  std::optional<CellRef> field(CellRef owner, std::string_view name) {
    return fieldValue(arena(), vd(), owner, name);
  }
  std::optional<SourceHealth> health(const std::string &principal) {
    return executor().sourceHealth(pid, principal);
  }
  std::int64_t adds() {
    const auto c = field(*executor().agentCell(pid), "adds");
    return c ? arena().asInt64(*c).value_or(-1) : -1;
  }
  std::int64_t drops() {
    const auto c = field(*executor().agentCell(pid), "drops");
    return c ? arena().asInt64(*c).value_or(-1) : -1;
  }

  std::vector<AuditRow> auditEntries(const std::string &principal) {
    std::vector<AuditRow> out;
    const auto p = profile(principal);
    if (!p) return out;
    const auto list = field(*p, kProfileActions);
    if (!list) return out;
    const auto dims = vd();
    for (auto e = zigzag::step(arena(), *list, dims.grab); e;
         e      = zigzag::step(arena(), *e, dims.step)) {
      AuditRow row;
      if (const auto c = field(*e, kActionSeq))
        row.seq = arena().asInt64(*c).value_or(0);
      if (const auto c = field(*e, kReasonKind)) row.kind = arena().textOf(*c);
      if (const auto c = field(*e, kReasonCode)) row.code = arena().textOf(*c);
      if (const auto c = field(*e, kReasonIssuer))
        row.issuer = arena().textOf(*c);
      if (const auto c = field(*e, kReasonGrant))
        row.grant = arena().textOf(*c);
      if (const auto c = field(*e, kActionCount))
        row.count = arena().asInt64(*c).value_or(0);
      out.push_back(std::move(row));
    }
    return out;
  }

  std::size_t healthStructureCells(const std::string &principal) {
    const auto p = profile(principal);
    EXPECT_TRUE(p);
    if (!p) return 0;
    std::size_t used = 0;
    std::set<CellRef> seen;
    const auto dims = vd();
    const std::array walk{dims.vars, dims.values, dims.grab, dims.step};
    std::vector<CellRef> stack;
    for (const auto *name :
         {"reset_epoch", "action_seq", "fault_seq", "health_cells", "reasons",
          "actions", "report_floor"}) {
      const auto value = field(*p, name);
      if (!value) continue;
      ++used; // field name cell
      stack.push_back(*value);
    }
    while (!stack.empty()) {
      const auto cell = stack.back();
      stack.pop_back();
      if (!seen.insert(cell).second) continue;
      ++used;
      for (const auto dim : walk)
        if (const auto next = arena().linked(cell, dim)) stack.push_back(*next);
    }
    return used;
  }

  void plantEvidenceReason(const std::string &principal,
                           const std::string &code,
                           std::string_view kind = kReasonKindDegraded) {
    const auto p = profile(principal);
    ASSERT_TRUE(p);
    auto &a      = arena();
    const auto d = vd();
    auto reasons = field(*p, kProfileReasons);
    if (!reasons) {
      const auto list = a.makeCell(std::string_view(kListContent));
      setField(a, d, *p, kProfileReasons, list);
      reasons = list;
    }
    WireRecord rec;
    rec.set(std::string(kReasonKind), WireValue::text(std::string(kind)));
    rec.set(std::string(kReasonCode), WireValue::text(code));
    rec.set(std::string(kReasonOrigin),
            WireValue::text(std::string(kReasonOriginEvidence)));
    const auto cell = writeValue(a, d, WireValue::record(std::move(rec)));
    if (const auto head = a.linked(*reasons, d.grab)) {
      auto tail = *head;
      while (const auto next = a.linked(tail, d.step)) tail = *next;
      zigzag::expectWritten(a.link(tail, d.step, zigzag::DimVector::POS, cell));
    } else {
      zigzag::expectWritten(
          a.link(*reasons, d.grab, zigzag::DimVector::POS, cell));
    }
    // Recompute `health_cells` to match the invariant checked by translation.
    std::int64_t nr = 0;
    for (auto e = zigzag::step(a, *reasons, d.grab); e;
         e      = zigzag::step(a, *e, d.step))
      ++nr;
    std::int64_t na = 0;
    if (const auto actions = field(*p, kProfileActions)) {
      for (auto e = zigzag::step(a, *actions, d.grab); e;
           e      = zigzag::step(a, *e, d.step))
        ++na;
    }
    setField(a, d, *p, kProfileHealthCells,
             writeValue(a, d, WireValue::integer(healthCellsOf(nr, na))));
  }
};

class VagentEpistemicReport : public ::testing::Test {
protected:
  Side a;
  xanadu::MerkleLedger ledger;
  DurableRevocationRegistry registry{ledger};
  LedgerMasterKeys masters{ledger};
  std::unique_ptr<EpistemicAdapter> adapter;
  id::StandardCryptoEngine device = newKey();
  std::string principal           = issuerOf(device.publicKey());
  id::StandardCryptoEngine other  = newKey();
  std::string otherPrincipal      = issuerOf(other.publicKey());
  const std::string opIssuer      = std::string(64, 'b');
  const std::string relayPeer     = std::string(64, 'c');
  std::vector<HealthAudit> healthAudits;

  void SetUp() override {
    registry.load();
    restart({});
  }

  void restart(AgentSettings settings, AdapterLimits adapterLimits = {}) {
    healthAudits.clear();
    a.launch(std::move(settings));
    a.executor().setHealthAuditSink(
        [this](const HealthAudit &ev) { healthAudits.push_back(ev); });
    adapter = std::make_unique<EpistemicAdapter>(a.executor(), adapterLimits,
                                                 registry, masters);
    ASSERT_TRUE(a.executor().setReportVocabulary(a.pid, defaultVocabulary()));
  }

  static ReportVocabulary defaultVocabulary() {
    return ReportVocabulary{{
        {"temp_high", ReportReasonKind::Degraded, false, false},
        {"cal_drift", ReportReasonKind::Suspect, false, false},
        {"stuck_adc", ReportReasonKind::Degraded, true, false},
        {"hw_fault", ReportReasonKind::Suspect, false, true},
        {"soft_fail", ReportReasonKind::Degraded, false, false},
    }};
  }

  void bindDevice(Side &side, EpistemicAdapter &ad, const std::string &who,
                  std::optional<std::int64_t> heartbeatMs = std::nullopt,
                  std::optional<FreezeExpectation> freeze = std::nullopt,
                  std::uint64_t incarnation               = 1,
                  std::string alias                       = "sensor:dev") {
    SourceBinding b;
    b.alias             = std::move(alias);
    b.principal         = who;
    b.incarnationPolicy = IncarnationPolicy::Fixed;
    b.incarnation       = incarnation;
    b.lifetime          = std::chrono::hours(24);
    b.predicates        = {"at"};
    if (heartbeatMs) b.heartbeat = milliseconds(*heartbeatMs);
    if (freeze) b.freeze["at"] = *freeze;
    const auto bound = ad.bind(side.pid, std::move(b));
    ASSERT_TRUE(bound) << epistemicRefusalName(bound.error());
    side.host->pump();
  }

  std::string audienceOf(Side &side) {
    const auto aud = side.executor().audience(side.pid);
    EXPECT_TRUE(aud);
    return aud.value_or("");
  }

  std::string policyOf(Side &side, const std::string &who) {
    const auto bp = side.executor().boundPredicate(side.pid, who, "at");
    EXPECT_TRUE(bp);
    return bp ? policyHash(bp->policy) : std::string(64, '0');
  }

  static std::string seal(const SignedHeader &h, const SignedPayload &p,
                          const id::StandardCryptoEngine &signer) {
    auto env = signEnvelope(signer, encodeSignedBody(h, p));
    EXPECT_TRUE(env.has_value());
    return encodeSignedEnvelope(*env);
  }

  std::string signReport(Side &side, const id::StandardCryptoEngine &signer,
                         std::int64_t sequence, ReportAction action,
                         std::string code,
                         std::optional<std::int64_t> expires = std::nullopt,
                         std::int64_t incarnation            = 1) {
    SignedHeader h;
    h.kind             = SignedKind::HealthReport;
    h.issuer           = issuerOf(signer.publicKey());
    h.incarnation      = incarnation;
    h.sequence         = sequence;
    h.audience         = audienceOf(side);
    h.sent             = side.sim.wall;
    h.epoch            = 0;
    h.basis            = SignedClockBasis::Synchronised;
    h.clockUncertainty = 1'000'000;
    h.expires = expires.value_or(side.sim.wall + 30'000 * kNanosPerMilli);
    return seal(h, HealthReportPayload{action, std::move(code)}, signer);
  }

  std::string signObservation(Side &side,
                              const id::StandardCryptoEngine &signer,
                              std::int64_t sequence, double x,
                              std::int64_t incarnation = 1) {
    const auto who = issuerOf(signer.publicKey());
    SignedHeader h;
    h.kind             = SignedKind::Observation;
    h.issuer           = who;
    h.incarnation      = incarnation;
    h.sequence         = sequence;
    h.audience         = audienceOf(side);
    h.sent             = side.sim.wall;
    h.epoch            = 0;
    h.basis            = SignedClockBasis::Synchronised;
    h.clockUncertainty = 1'000'000;
    ObservationPayload o;
    o.eventId             = "obs-" + std::to_string(sequence);
    o.predicate           = "at";
    o.policy              = policyOf(side, who);
    o.tuple               = {std::string("self"), encodeSignedFloat(x)};
    o.acquired            = side.sim.wall - 50 * kNanosPerMilli;
    o.acquiredUncertainty = 10 * kNanosPerMilli;
    o.frame               = "enu";
    o.units               = "m";
    o.variance            = 0.25;
    return seal(h, o, signer);
  }

  std::string signHeartbeat(Side &side, const id::StandardCryptoEngine &signer,
                            std::int64_t sequence,
                            std::int64_t incarnation = 1) {
    SignedHeader h;
    h.kind             = SignedKind::Heartbeat;
    h.issuer           = issuerOf(signer.publicKey());
    h.incarnation      = incarnation;
    h.sequence         = sequence;
    h.audience         = audienceOf(side);
    h.sent             = side.sim.wall;
    h.epoch            = 0;
    h.basis            = SignedClockBasis::Synchronised;
    h.clockUncertainty = 1'000'000;
    h.expires          = side.sim.wall + 30'000 * kNanosPerMilli;
    return seal(h, HeartbeatPayload{}, signer);
  }

  std::expected<TransportReceipt, EpistemicRefusal>
  ingest(Side &side, EpistemicAdapter &ad, const std::string &bytes,
         std::optional<std::string> peer = std::nullopt, bool pump = true) {
    auto res = ad.ingest(bytes, TransportPeer{peer.value_or(principal)});
    if (pump) side.host->pump();
    return res;
  }

  HealthGrantToken grantAll(Side &side, const std::string &who,
                            std::string idLabel = "op-grant") {
    EpistemicHealthGrant g{std::move(idLabel),
                           *HealthIssuer::fromPrincipal(opIssuer),
                           {who},
                           {HealthActionKind::Isolate,
                            HealthActionKind::Degrade, HealthActionKind::Clear,
                            HealthActionKind::Reset},
                           std::chrono::hours(12),
                           128};
    auto tok = side.executor().grantHealth(side.pid, std::move(g));
    EXPECT_TRUE(tok) << epistemicRefusalName(tok.error());
    return std::move(*tok);
  }

  std::expected<IngestOutcome, EpistemicRefusal>
  runOpAction(Side &side, const HealthGrantToken &tok, const std::string &who,
              HealthAction action) {
    auto receipt = side.executor().healthAction(
        side.pid, HealthActionRequest{tok, who, std::move(action)});
    if (!receipt) return std::unexpected(receipt.error());
    side.host->pump();
    const auto view = side.executor().healthOutcome(side.pid, *receipt);
    if (view.state == HealthOutcomeView::State::Unknown)
      return IngestOutcome{IngestOutcome::Kind::NoChange};
    EXPECT_EQ(view.state, HealthOutcomeView::State::Known);
    if (view.items.size() != 1U) {
      ADD_FAILURE() << "expected 1 health outcome item, got "
                    << view.items.size();
      return IngestOutcome{};
    }
    return view.items.front().outcome;
  }
};

// --- 1. Vocabulary & actions (`raise`, `clear`, `fail`) ---------------------

TEST_F(VagentEpistemicReport, VocabularyValidationAndActionsRaiseClearFail) {
  // Invalid vocabularies refuse cleanly.
  EXPECT_EQ(a.executor()
                .setReportVocabulary(
                    a.pid, ReportVocabulary{{{"bad code!",
                                              ReportReasonKind::Degraded}}})
                .error(),
            EpistemicRefusal::InvalidHealthCode);
  EXPECT_EQ(
      a.executor()
          .setReportVocabulary(
              a.pid, ReportVocabulary{{{"dup", ReportReasonKind::Degraded},
                                       {"dup", ReportReasonKind::Suspect}}})
          .error(),
      EpistemicRefusal::InvalidHealthCode);
  EXPECT_EQ(
      a.executor().setReportVocabulary(ActorPid{}, defaultVocabulary()).error(),
      EpistemicRefusal::UnknownActor);

  bindDevice(a, *adapter, principal, /*heartbeatMs=*/500);

  // Commit an observation so a support is live and liveness is active.
  ASSERT_TRUE(ingest(a, *adapter, signObservation(a, device, 1, 10.0)));
  EXPECT_EQ(a.adds(), 1);
  EXPECT_EQ(a.drops(), 0);
  const auto beforeHealth = a.health(principal);
  ASSERT_TRUE(beforeHealth);
  EXPECT_EQ(beforeHealth->state, HealthState::Nominal);
  const double initialR = beforeHealth->refusalFraction * beforeHealth->weight;
  const double initialN = beforeHealth->weight;

  // Unknown code -> InvalidHealthCode, logged, never counted.
  {
    const auto res =
        ingest(a, *adapter,
               signReport(a, device, 2, ReportAction::Raise, "no_such_code"));
    ASSERT_FALSE(res);
    EXPECT_EQ(res.error(), EpistemicRefusal::InvalidHealthCode);
    const auto out = a.executor().reportOutcome(a.pid, principal, 1, 2);
    ASSERT_TRUE(out);
    EXPECT_EQ(out->kind, IngestOutcome::Kind::Refused);
    EXPECT_EQ(out->code, "InvalidHealthCode");
    const auto h = a.health(principal);
    ASSERT_TRUE(h);
    EXPECT_EQ(h->state, HealthState::Nominal);
    EXPECT_DOUBLE_EQ(h->weight, initialN);
    EXPECT_DOUBLE_EQ(h->refusalFraction * h->weight, initialR);
  }

  // `raise` degraded -> DEGRADED, origin=device, report_floor=3.
  ASSERT_TRUE(ingest(
      a, *adapter, signReport(a, device, 3, ReportAction::Raise, "temp_high")));
  {
    const auto out = a.executor().reportOutcome(a.pid, principal, 1, 3);
    ASSERT_TRUE(out);
    EXPECT_EQ(out->kind, IngestOutcome::Kind::Committed);
    const auto h = a.health(principal);
    ASSERT_TRUE(h);
    EXPECT_EQ(h->state, HealthState::Degraded);
    EXPECT_EQ(h->reportFloor, 3U);
    ASSERT_EQ(h->reasons.size(), 1U);
    EXPECT_EQ(h->reasons[0],
              (HealthReason{"degraded", "temp_high", "device", false}));
  }

  // Idempotent `raise` after interval -> NoChange, report_floor unchanged.
  a.advanceMs(1100);
  ASSERT_TRUE(ingest(
      a, *adapter, signReport(a, device, 4, ReportAction::Raise, "temp_high")));
  {
    const auto out = a.executor().reportOutcome(a.pid, principal, 1, 4);
    ASSERT_TRUE(out);
    EXPECT_EQ(out->kind, IngestOutcome::Kind::NoChange);
    EXPECT_EQ(a.health(principal)->reportFloor, 3U);
  }

  // `clear` removes device reason -> NOMINAL, report_floor=5.
  a.advanceMs(1100);
  ASSERT_TRUE(ingest(
      a, *adapter, signReport(a, device, 5, ReportAction::Clear, "temp_high")));
  {
    const auto out = a.executor().reportOutcome(a.pid, principal, 1, 5);
    ASSERT_TRUE(out);
    EXPECT_EQ(out->kind, IngestOutcome::Kind::Committed);
    const auto h = a.health(principal);
    ASSERT_TRUE(h);
    EXPECT_EQ(h->state, HealthState::Nominal);
    EXPECT_TRUE(h->reasons.empty());
    EXPECT_EQ(h->reportFloor, 5U);
  }

  // `clear` when absent -> NoChange.
  a.advanceMs(1100);
  ASSERT_TRUE(ingest(
      a, *adapter, signReport(a, device, 6, ReportAction::Clear, "temp_high")));
  EXPECT_EQ(a.executor().reportOutcome(a.pid, principal, 1, 6)->kind,
            IngestOutcome::Kind::NoChange);

  // `raise` suspect code -> SUSPECT.
  a.advanceMs(1100);
  ASSERT_TRUE(ingest(
      a, *adapter, signReport(a, device, 7, ReportAction::Raise, "cal_drift")));
  {
    const auto h = a.health(principal);
    ASSERT_TRUE(h);
    EXPECT_EQ(h->state, HealthState::Suspect);
    ASSERT_EQ(h->reasons.size(), 1U);
    EXPECT_EQ(h->reasons[0],
              (HealthReason{"suspect", "cal_drift", "device", false}));
  }
  a.advanceMs(1100);
  ASSERT_TRUE(ingest(
      a, *adapter, signReport(a, device, 8, ReportAction::Clear, "cal_drift")));
  EXPECT_EQ(a.health(principal)->state, HealthState::Nominal);

  // `fail` with `isolates = false` -> adds `suspect` reason without latching.
  a.advanceMs(1100);
  ASSERT_TRUE(ingest(
      a, *adapter, signReport(a, device, 9, ReportAction::Fail, "soft_fail")));
  {
    const auto out = a.executor().reportOutcome(a.pid, principal, 1, 9);
    ASSERT_TRUE(out);
    EXPECT_EQ(out->kind, IngestOutcome::Kind::Committed);
    const auto h = a.health(principal);
    ASSERT_TRUE(h);
    EXPECT_FALSE(h->faulted);
    EXPECT_EQ(h->state, HealthState::Suspect);
    ASSERT_EQ(h->reasons.size(), 1U);
    EXPECT_EQ(h->reasons[0],
              (HealthReason{"suspect", "soft_fail", "device", false}));
    EXPECT_EQ(a.drops(), 0);
  }

  // `fail` with `isolates = true` -> latches FAULTED via shared isolate body,
  // withdraws supports + settles `-at`, updates latch cache & removes liveness
  // timers.
  a.advanceMs(1100);
  ASSERT_TRUE(ingest(
      a, *adapter, signReport(a, device, 10, ReportAction::Fail, "hw_fault")));
  {
    const auto out = a.executor().reportOutcome(a.pid, principal, 1, 10);
    ASSERT_TRUE(out);
    EXPECT_EQ(out->kind, IngestOutcome::Kind::Committed);
    const auto h = a.health(principal);
    ASSERT_TRUE(h);
    EXPECT_TRUE(h->faulted);
    EXPECT_EQ(h->state, HealthState::Faulted);
    EXPECT_EQ(h->faultCode, "hw_fault");
    EXPECT_EQ(h->faultIssuer, principal);
    EXPECT_TRUE(h->faultGrant.empty());
    EXPECT_EQ(a.drops(), 1);
  }

  // Latch cache immediately refuses subsequent observations with SourceFaulted.
  {
    const auto obs = ingest(a, *adapter, signObservation(a, device, 11, 12.0));
    ASSERT_FALSE(obs);
    EXPECT_EQ(obs.error(), EpistemicRefusal::SourceFaulted);
  }

  // Liveness timers removed on latch: advancing past heartbeat_ms never marks
  // silent.
  a.passMs(2000);
  EXPECT_FALSE(a.health(principal)->silent);

  // Repeat isolating `fail` on an already latched source -> NoChange.
  a.advanceMs(1100);
  ASSERT_TRUE(ingest(
      a, *adapter, signReport(a, device, 12, ReportAction::Fail, "hw_fault")));
  EXPECT_EQ(a.executor().reportOutcome(a.pid, principal, 1, 12)->kind,
            IngestOutcome::Kind::NoChange);
}

// --- 2. Withheld `fail` after `expires` / `max_path_lateness_ms` (S-2) ------

TEST_F(VagentEpistemicReport,
       WithheldFailAfterExpiresOrPathBoundDoesNotIsolate) {
  bindDevice(a, *adapter, principal);
  ASSERT_TRUE(ingest(a, *adapter, signObservation(a, device, 1, 5.0)));
  ASSERT_EQ(a.adds(), 1);
  ASSERT_EQ(a.drops(), 0);

  // (a) Withheld past `expires` (still within `max_path_lateness_ms`).
  const auto expiredFail =
      signReport(a, device, 2, ReportAction::Fail, "hw_fault",
                 a.sim.wall + 100 * kNanosPerMilli);
  a.advanceMs(500);
  {
    const auto res = ingest(a, *adapter, expiredFail);
    ASSERT_FALSE(res);
    EXPECT_EQ(res.error(), EpistemicRefusal::MessageExpired);
    const auto out = a.executor().reportOutcome(a.pid, principal, 1, 2);
    ASSERT_TRUE(out);
    EXPECT_EQ(out->kind, IngestOutcome::Kind::Refused);
    EXPECT_EQ(out->code, "MessageExpired");
    const auto h = a.health(principal);
    ASSERT_TRUE(h);
    EXPECT_EQ(h->state, HealthState::Nominal);
    EXPECT_FALSE(h->faulted);
    EXPECT_EQ(a.drops(), 0);
  }

  // (b) Withheld past `max_path_lateness_ms` (default 5000 ms).
  const auto lateFail =
      signReport(a, device, 3, ReportAction::Fail, "hw_fault");
  a.advanceMs(6000);
  {
    const auto res = ingest(a, *adapter, lateFail);
    ASSERT_FALSE(res);
    EXPECT_EQ(res.error(), EpistemicRefusal::LateDelivery);
    const auto out = a.executor().reportOutcome(a.pid, principal, 1, 3);
    ASSERT_TRUE(out);
    EXPECT_EQ(out->kind, IngestOutcome::Kind::Refused);
    EXPECT_EQ(out->code, "LateDelivery");
    const auto h = a.health(principal);
    ASSERT_TRUE(h);
    EXPECT_EQ(h->state, HealthState::Nominal);
    EXPECT_FALSE(h->faulted);
    EXPECT_EQ(a.drops(), 0);
  }
}

// --- 3. Withheld `raise` does NOT renew a cleared warning (S-2) -------------

TEST_F(VagentEpistemicReport, WithheldRaiseDoesNotRenewClearedWarningReplay) {
  bindDevice(a, *adapter, principal);

  const auto raise10 =
      signReport(a, device, 10, ReportAction::Raise, "temp_high");
  ASSERT_TRUE(ingest(a, *adapter, raise10));
  ASSERT_EQ(a.executor().reportOutcome(a.pid, principal, 1, 10)->kind,
            IngestOutcome::Kind::Committed);
  ASSERT_EQ(a.health(principal)->state, HealthState::Degraded);

  a.advanceMs(1100);
  ASSERT_TRUE(
      ingest(a, *adapter,
             signReport(a, device, 11, ReportAction::Clear, "temp_high")));
  ASSERT_EQ(a.executor().reportOutcome(a.pid, principal, 1, 11)->kind,
            IngestOutcome::Kind::Committed);
  ASSERT_EQ(a.health(principal)->state, HealthState::Nominal);

  // Replay exact seq=10 bytes (still within path bound): refused StaleSequence
  // at step 4 without even checking the signature.
  const auto checksBefore = adapter->stats().signatureChecks;
  const auto replay       = ingest(a, *adapter, raise10);
  ASSERT_FALSE(replay);
  EXPECT_EQ(replay.error(), EpistemicRefusal::StaleSequence);
  EXPECT_EQ(adapter->stats().signatureChecks, checksBefore);
  EXPECT_EQ(a.health(principal)->state, HealthState::Nominal);
  EXPECT_TRUE(a.health(principal)->reasons.empty());
}

TEST_F(VagentEpistemicReport,
       WithheldRaiseAcrossOperatorClearRefusedByArenaFloorAndSurvivesTransfer) {
  bindDevice(a, *adapter, principal);
  const auto tok = grantAll(a, principal);

  // Device raises at seq=5 -> commits (`report_floor = 5`).
  ASSERT_TRUE(ingest(
      a, *adapter, signReport(a, device, 5, ReportAction::Raise, "temp_high")));
  ASSERT_EQ(a.health(principal)->state, HealthState::Degraded);
  ASSERT_EQ(a.health(principal)->reportFloor, 5U);

  // Device signs another `raise` at seq=10 (held in transit, within path
  // bound), then sends a verified heartbeat at seq=12 (`highestVerified = 12`).
  a.advanceMs(1100);
  const auto delayedRaise10 =
      signReport(a, device, 10, ReportAction::Raise, "temp_high");
  ASSERT_TRUE(ingest(a, *adapter, signHeartbeat(a, device, 12)));

  // Operator clears the device reason -> removes reason and raises arena
  // `report_floor` to `highestVerified` (12).
  const auto cleared =
      runOpAction(a, tok, principal, Clear{"temp_high", ClearOrigin::Device});
  ASSERT_TRUE(cleared);
  EXPECT_EQ(cleared->kind, IngestOutcome::Kind::Committed);
  {
    const auto h = a.health(principal);
    ASSERT_TRUE(h);
    EXPECT_EQ(h->state, HealthState::Nominal);
    EXPECT_TRUE(h->reasons.empty());
    EXPECT_EQ(h->reportFloor, 12U);
  }

  // Delayed seq=10 arrives (still within path bound and above step-4 floor 5):
  // reaches arena `deviceReportEntry`, refused StaleSequence by arena
  // `report_floor == 12`; warning stays cleared.
  ASSERT_TRUE(ingest(a, *adapter, delayedRaise10));
  {
    const auto out = a.executor().reportOutcome(a.pid, principal, 1, 10);
    ASSERT_TRUE(out);
    EXPECT_EQ(out->kind, IngestOutcome::Kind::Refused);
    EXPECT_EQ(out->code, "StaleSequence");
    const auto h = a.health(principal);
    ASSERT_TRUE(h);
    EXPECT_EQ(h->state, HealthState::Nominal);
    EXPECT_TRUE(h->reasons.empty());
    EXPECT_EQ(h->reportFloor, 12U);
  }

  // Checkpoint + resume on a fresh host: `report_floor == 12` survives and
  // continues refusing seq <= 12 even with a brand-new verifier.
  const auto saved = a.executor().checkpoint(a.pid);
  ASSERT_TRUE(saved);
  Side b;
  ASSERT_TRUE(b.resume(*saved));
  ASSERT_TRUE(b.executor().setReportVocabulary(b.pid, defaultVocabulary()));
  auto adapterB = std::make_unique<EpistemicAdapter>(
      b.executor(), AdapterLimits{}, registry, masters);
  bindDevice(b, *adapterB, principal);
  ASSERT_EQ(b.health(principal)->reportFloor, 12U);
  ASSERT_TRUE(
      ingest(b, *adapterB,
             signReport(b, device, 12, ReportAction::Raise, "temp_high")));
  EXPECT_EQ(b.executor().reportOutcome(b.pid, principal, 1, 12)->code,
            "StaleSequence");
  EXPECT_EQ(b.health(principal)->state, HealthState::Nominal);

  // Schema upgrade on original host: `report_floor == 12` survives, seq=11
  // still refuses StaleSequence, and seq=13 commits.
  ASSERT_TRUE(a.upgrade());
  ASSERT_EQ(a.health(principal)->reportFloor, 12U);
  a.advanceMs(1100);
  ASSERT_TRUE(
      ingest(a, *adapter,
             signReport(a, device, 11, ReportAction::Raise, "temp_high")));
  EXPECT_EQ(a.executor().reportOutcome(a.pid, principal, 1, 11)->code,
            "StaleSequence");
  ASSERT_TRUE(
      ingest(a, *adapter,
             signReport(a, device, 13, ReportAction::Raise, "temp_high")));
  EXPECT_EQ(a.executor().reportOutcome(a.pid, principal, 1, 13)->kind,
            IngestOutcome::Kind::Committed);
  EXPECT_EQ(a.health(principal)->reportFloor, 13U);
}

// --- 4. Three per-origin bounds (R-1, Rd, Re; ML M2, A21) -------------------

TEST_F(VagentEpistemicReport, ThreePerOriginBoundsSeparateAndEvidenceCoexists) {
  // Defaults: R = 3 (op cap 2), Rd = 1, Re = 3 (Q8), A = 4 -> healthBound =
  // 190.
  EXPECT_EQ(healthBound(3, 1, 3, 4), 190);
  bindDevice(a, *adapter, principal);
  const auto tok = grantAll(a, principal);

  // Device fills Rd = 1.
  ASSERT_TRUE(ingest(
      a, *adapter, signReport(a, device, 1, ReportAction::Raise, "temp_high")));
  ASSERT_EQ(a.executor().reportOutcome(a.pid, principal, 1, 1)->kind,
            IngestOutcome::Kind::Committed);

  // 2nd distinct device code refuses HealthReasonsFull without evicting the
  // existing unrecovered device warning.
  a.advanceMs(1100);
  ASSERT_TRUE(ingest(
      a, *adapter, signReport(a, device, 2, ReportAction::Raise, "cal_drift")));
  {
    const auto out = a.executor().reportOutcome(a.pid, principal, 1, 2);
    ASSERT_TRUE(out);
    EXPECT_EQ(out->kind, IngestOutcome::Kind::Refused);
    EXPECT_EQ(out->code, "HealthReasonsFull");
  }

  // Operator fills R - 1 = 2 without touching Rd or Re.
  ASSERT_EQ(runOpAction(a, tok, principal, Degrade{"op_one"})->kind,
            IngestOutcome::Kind::Committed);
  ASSERT_EQ(runOpAction(a, tok, principal, Degrade{"op_two"})->kind,
            IngestOutcome::Kind::Committed);
  // 3rd operator code refuses HealthReasonsFull (cannot take Re).
  {
    const auto third = runOpAction(a, tok, principal, Degrade{"op_three"});
    ASSERT_TRUE(third);
    EXPECT_EQ(third->kind, IngestOutcome::Kind::Refused);
    EXPECT_EQ(third->code, "HealthReasonsFull");
  }

  // Plant an `origin: "evidence"` reason when both operator and device bounds
  // are full; all 4 reasons (1 device + 2 operator + 1 evidence) coexist.
  a.plantEvidenceReason(principal, "gate_fraction", kReasonKindSuspect);
  {
    const auto h = a.health(principal);
    ASSERT_TRUE(h);
    ASSERT_EQ(h->reasons.size(), 4U);
    EXPECT_EQ(h->reasons[0],
              (HealthReason{"degraded", "temp_high", "device", false}));
    EXPECT_EQ(h->reasons[1],
              (HealthReason{"degraded", "op_one", "operator", false}));
    EXPECT_EQ(h->reasons[2],
              (HealthReason{"degraded", "op_two", "operator", false}));
    EXPECT_EQ(h->reasons[3],
              (HealthReason{"suspect", "gate_fraction", "evidence", false}));
  }

  // Full-population census stays within `healthBound(3, 1, 3, 4) = 190`.
  const auto used = a.healthStructureCells(principal);
  std::fprintf(
      stderr,
      "MEASURE I3-3d health structure (2 op + 1 dev + 1 ev, report_floor): %zu "
      "of %lld\n",
      used, static_cast<long long>(healthBound(3, 1, 3, 4)));
  EXPECT_LE(static_cast<std::int64_t>(used), healthBound(3, 1, 3, 4));

  // Coexisting 3-origin reasons survive both checkpoint/resume AND upgrade.
  const auto saved = a.executor().checkpoint(a.pid);
  ASSERT_TRUE(saved);
  Side b;
  ASSERT_TRUE(b.resume(*saved));
  EXPECT_EQ(b.health(principal)->reasons.size(), 4U);
  EXPECT_EQ(b.health(principal)->reasons[3].origin, kReasonOriginEvidence);
  EXPECT_EQ(b.health(principal)->reasons[3].code, "gate_fraction");

  ASSERT_TRUE(a.upgrade());
  EXPECT_EQ(a.health(principal)->reasons.size(), 4U);
  EXPECT_EQ(a.health(principal)->reasons[3].origin, kReasonOriginEvidence);
}

// --- 5. Rate limit `report_interval_ms` (S-11) ------------------------------

TEST_F(VagentEpistemicReport, ReportRateLimitRetryableBurstAndZeroDisables) {
  bindDevice(a, *adapter, principal);

  // 1st valid report commits.
  ASSERT_TRUE(ingest(
      a, *adapter, signReport(a, device, 1, ReportAction::Raise, "temp_high")));
  ASSERT_EQ(a.executor().reportOutcome(a.pid, principal, 1, 1)->kind,
            IngestOutcome::Kind::Committed);

  // 2nd valid report inside default 1000 ms -> ReportRateLimited (Retryable,
  // logged, R/N unchanged, NOT settled at step 4).
  a.advanceMs(200);
  const auto clear2 =
      signReport(a, device, 2, ReportAction::Clear, "temp_high");
  {
    const auto limited = ingest(a, *adapter, clear2);
    ASSERT_FALSE(limited);
    EXPECT_EQ(limited.error(), EpistemicRefusal::ReportRateLimited);
    const auto out = a.executor().reportOutcome(a.pid, principal, 1, 2);
    ASSERT_TRUE(out);
    EXPECT_EQ(out->kind, IngestOutcome::Kind::Refused);
    EXPECT_EQ(out->code, "ReportRateLimited");
    EXPECT_EQ(out->outcomeClass, OutcomeClass::Retryable);
    EXPECT_DOUBLE_EQ(a.health(principal)->weight, 0.0);
    EXPECT_DOUBLE_EQ(a.health(principal)->refusalFraction, 0.0);
  }

  // Advance past `report_interval_ms` and resend the EXACT SAME signed bytes ->
  // passes step 4 and commits!
  a.advanceMs(900); // 1100 ms since seq=1 commit, 900 ms old (< 5000 ms)
  ASSERT_TRUE(ingest(a, *adapter, clear2));
  EXPECT_EQ(a.executor().reportOutcome(a.pid, principal, 1, 2)->kind,
            IngestOutcome::Kind::Committed);
  EXPECT_EQ(a.health(principal)->state, HealthState::Nominal);

  // Burst-queued 2nd report: SEC-3 caps per-source in-flight reports at 1, so
  // the 2nd is refused immediately at submission with ReportRateLimited
  // (Retryable) and NOT settled at step 4.
  a.advanceMs(1100);
  const auto raise3 =
      signReport(a, device, 3, ReportAction::Raise, "temp_high");
  const auto clear4 =
      signReport(a, device, 4, ReportAction::Clear, "temp_high");
  ASSERT_TRUE(ingest(a, *adapter, raise3, std::nullopt, /*pump=*/false));
  {
    const auto burst =
        ingest(a, *adapter, clear4, std::nullopt, /*pump=*/false);
    ASSERT_FALSE(burst);
    EXPECT_EQ(burst.error(), EpistemicRefusal::ReportRateLimited);
  }
  a.host->pump();
  EXPECT_EQ(a.executor().reportOutcome(a.pid, principal, 1, 3)->kind,
            IngestOutcome::Kind::Committed);
  {
    const auto out4 = a.executor().reportOutcome(a.pid, principal, 1, 4);
    ASSERT_TRUE(out4);
    EXPECT_EQ(out4->kind, IngestOutcome::Kind::Refused);
    EXPECT_EQ(out4->code, "ReportRateLimited");
    EXPECT_EQ(out4->outcomeClass, OutcomeClass::Retryable);
  }
  // Resending exact bytes of seq=4 after interval commits.
  a.advanceMs(1100);
  ASSERT_TRUE(ingest(a, *adapter, clear4));
  EXPECT_EQ(a.executor().reportOutcome(a.pid, principal, 1, 4)->kind,
            IngestOutcome::Kind::Committed);
  EXPECT_EQ(a.health(principal)->state, HealthState::Nominal);

  // `report_interval_ms = 0` disables rate limiting.
  AgentSettings zeroRate;
  zeroRate.epistemic.reportIntervalMs = 0;
  restart(zeroRate);
  bindDevice(a, *adapter, principal);
  ASSERT_TRUE(ingest(
      a, *adapter, signReport(a, device, 1, ReportAction::Raise, "temp_high")));
  ASSERT_TRUE(ingest(
      a, *adapter, signReport(a, device, 2, ReportAction::Clear, "temp_high")));
  EXPECT_EQ(a.executor().reportOutcome(a.pid, principal, 1, 1)->kind,
            IngestOutcome::Kind::Committed);
  EXPECT_EQ(a.executor().reportOutcome(a.pid, principal, 1, 2)->kind,
            IngestOutcome::Kind::Committed);
}

// --- 6. Audit rules, F28 merge & device-only eviction (§6.1) ----------------

TEST_F(VagentEpistemicReport, AuditRulesRepeatMergeAndDeviceOnlyEviction) {
  AgentSettings settings;
  settings.epistemic.reportIntervalMs    = 0;
  settings.epistemic.healthDeviceReasons = 2;
  restart(settings);
  bindDevice(a, *adapter, principal);
  const auto tok = grantAll(a, principal);

  // 1. Committed reports emit `device_raise`, `device_clear`, `device_isolate`
  // with `issuer == principal`, NO `grant`, and invoke `healthAuditSink_`.
  ASSERT_TRUE(ingest(
      a, *adapter, signReport(a, device, 1, ReportAction::Raise, "temp_high")));
  ASSERT_TRUE(ingest(
      a, *adapter, signReport(a, device, 2, ReportAction::Clear, "temp_high")));
  ASSERT_EQ(healthAudits.size(), 2U);
  EXPECT_EQ(healthAudits[0].deviceKind, "device_raise");
  EXPECT_EQ(healthAudits[0].issuer, principal);
  EXPECT_TRUE(healthAudits[0].grantId.empty());
  EXPECT_EQ(healthAudits[0].code, "temp_high");
  EXPECT_EQ(healthAudits[1].deviceKind, "device_clear");
  EXPECT_EQ(healthAudits[1].issuer, principal);
  EXPECT_TRUE(healthAudits[1].grantId.empty());

  // 2. F28 repeat merge in place on `device_raise` and `device_clear`.
  ASSERT_TRUE(ingest(
      a, *adapter, signReport(a, device, 3, ReportAction::Raise, "temp_high")));
  ASSERT_TRUE(ingest(
      a, *adapter, signReport(a, device, 4, ReportAction::Clear, "temp_high")));
  {
    const auto rows = a.auditEntries(principal);
    ASSERT_EQ(rows.size(), 2U);
    EXPECT_EQ(rows[0].kind, "device_raise");
    EXPECT_EQ(rows[0].issuer, principal);
    EXPECT_FALSE(rows[0].grant.has_value());
    EXPECT_EQ(rows[0].count, 2);
    EXPECT_EQ(rows[1].kind, "device_clear");
    EXPECT_EQ(rows[1].issuer, principal);
    EXPECT_FALSE(rows[1].grant.has_value());
    EXPECT_EQ(rows[1].count, 2);
  }

  // 3. `device_isolate` NEVER merges (two isolations separated by reset keep
  // two separate entries).
  ASSERT_TRUE(ingest(a, *adapter,
                     signReport(a, device, 5, ReportAction::Fail, "hw_fault")));
  ASSERT_EQ(healthAudits.back().deviceKind, "device_isolate");
  ASSERT_EQ(healthAudits.back().issuer, principal);
  ASSERT_TRUE(healthAudits.back().grantId.empty());
  ASSERT_EQ(runOpAction(a, tok, principal, Reset{0})->kind,
            IngestOutcome::Kind::Committed);
  ASSERT_TRUE(ingest(a, *adapter,
                     signReport(a, device, 6, ReportAction::Fail, "hw_fault")));
  {
    const auto rows = a.auditEntries(principal);
    int isoCount    = 0;
    for (const auto &row : rows) {
      if (row.kind == "device_isolate") {
        ++isoCount;
        EXPECT_EQ(row.count, 1);
        EXPECT_FALSE(row.grant.has_value());
      }
    }
    EXPECT_EQ(isoCount, 2);
  }

  // 4. When `A = 4` is full of operator entries, a committed device report
  // NEVER evicts operator entries: state change commits and device audit entry
  // is dropped.
  restart(settings);
  bindDevice(a, *adapter, principal);
  const auto tok2 = grantAll(a, principal);
  ASSERT_EQ(runOpAction(a, tok2, principal, Degrade{"op_a"})->kind,
            IngestOutcome::Kind::Committed);
  ASSERT_EQ(runOpAction(a, tok2, principal, Degrade{"op_b"})->kind,
            IngestOutcome::Kind::Committed);
  ASSERT_EQ(runOpAction(a, tok2, principal, Clear{std::string("op_a")})->kind,
            IngestOutcome::Kind::Committed);
  ASSERT_EQ(runOpAction(a, tok2, principal, Clear{std::string("op_b")})->kind,
            IngestOutcome::Kind::Committed);
  ASSERT_EQ(a.auditEntries(principal).size(), 4U);

  ASSERT_TRUE(ingest(
      a, *adapter, signReport(a, device, 1, ReportAction::Raise, "temp_high")));
  EXPECT_EQ(a.executor().reportOutcome(a.pid, principal, 1, 1)->kind,
            IngestOutcome::Kind::Committed);
  ASSERT_EQ(a.health(principal)->reasons.size(), 1U);
  EXPECT_EQ(a.health(principal)->reasons[0].code, "temp_high");
  {
    const auto rows = a.auditEntries(principal);
    ASSERT_EQ(rows.size(), 4U);
    for (const auto &row : rows) {
      EXPECT_FALSE(row.kind.starts_with("device_")) << row.kind;
      EXPECT_EQ(row.issuer, opIssuer);
    }
  }

  // 5. Mixed list (`A = 4` with 2 operator + 2 device entries): a new device
  // entry evicts the oldest device entry first and never touches operator
  // entries.
  restart(settings);
  bindDevice(a, *adapter, principal);
  const auto tok3 = grantAll(a, principal);
  ASSERT_EQ(runOpAction(a, tok3, principal, Degrade{"op_a"})->kind,
            IngestOutcome::Kind::Committed);
  ASSERT_EQ(runOpAction(a, tok3, principal, Clear{std::string("op_a")})->kind,
            IngestOutcome::Kind::Committed);
  ASSERT_TRUE(ingest(
      a, *adapter, signReport(a, device, 1, ReportAction::Raise, "temp_high")));
  ASSERT_TRUE(ingest(
      a, *adapter, signReport(a, device, 2, ReportAction::Clear, "temp_high")));
  ASSERT_EQ(a.auditEntries(principal).size(), 4U);

  ASSERT_TRUE(ingest(
      a, *adapter, signReport(a, device, 3, ReportAction::Raise, "cal_drift")));
  {
    const auto rows = a.auditEntries(principal);
    ASSERT_EQ(rows.size(), 4U);
    EXPECT_EQ(rows[0].kind, "degrade");
    EXPECT_EQ(rows[0].issuer, opIssuer);
    EXPECT_EQ(rows[1].kind, "clear");
    EXPECT_EQ(rows[1].issuer, opIssuer);
    EXPECT_EQ(rows[2].kind, "device_clear");
    EXPECT_EQ(rows[2].code, "temp_high");
    EXPECT_EQ(rows[3].kind, "device_raise");
    EXPECT_EQ(rows[3].code, "cal_drift");
  }
}

// --- 7. Latched source & security boundaries (§6.2) -------------------------

TEST_F(VagentEpistemicReport, LatchedSourceRelayAndSecurityBoundaries) {
  AgentSettings settings;
  settings.epistemic.reportIntervalMs = 0;
  restart(settings);
  bindDevice(a, *adapter, principal, /*heartbeatMs=*/500);
  bindDevice(a, *adapter, otherPrincipal, std::nullopt, std::nullopt, 1,
             "sensor:other");
  const auto tok = grantAll(a, principal);

  // Establish baseline R/N with one good observation, then verify silence and
  // relayed report recovery.
  ASSERT_TRUE(ingest(a, *adapter, signObservation(a, device, 1, 2.0)));
  const double weightBefore = a.health(principal)->weight;
  const double fracBefore   = a.health(principal)->refusalFraction;
  ASSERT_GT(weightBefore, 0.0);

  // Source goes silent after heartbeat_ms.
  a.passMs(700);
  ASSERT_TRUE(a.health(principal)->silent);

  // Relayed report (delivered by `relayPeer`) commits and refreshes liveness
  // (clears `silent`).
  ASSERT_TRUE(ingest(a, *adapter,
                     signReport(a, device, 2, ReportAction::Raise, "temp_high"),
                     relayPeer));
  {
    const auto h = a.health(principal);
    ASSERT_TRUE(h);
    EXPECT_FALSE(h->silent);
    EXPECT_EQ(h->state, HealthState::Degraded);
  }
  // Relay without an operator grant cannot invoke `healthAction`.
  {
    const auto badTok = HealthGrantToken::generate();
    ASSERT_TRUE(badTok);
    const auto denied = a.executor().healthAction(
        a.pid, HealthActionRequest{*badTok, principal, Isolate{"relay_try"}});
    ASSERT_FALSE(denied);
    EXPECT_EQ(denied.error(), EpistemicRefusal::UnauthorizedHealthAction);
  }

  // Device cannot act for another principal: header claims `otherPrincipal`
  // signed by `device` -> IssuerKeyMismatch.
  {
    SignedHeader forged;
    forged.kind             = SignedKind::HealthReport;
    forged.issuer           = otherPrincipal;
    forged.incarnation      = 1;
    forged.sequence         = 1;
    forged.audience         = audienceOf(a);
    forged.sent             = a.sim.wall;
    forged.epoch            = 0;
    forged.basis            = SignedClockBasis::Synchronised;
    forged.clockUncertainty = 1'000'000;
    forged.expires          = a.sim.wall + 30'000 * kNanosPerMilli;
    const auto res =
        ingest(a, *adapter,
               seal(forged, HealthReportPayload{ReportAction::Fail, "hw_fault"},
                    device));
    ASSERT_FALSE(res);
    EXPECT_EQ(res.error(), EpistemicRefusal::IssuerKeyMismatch);
    EXPECT_FALSE(a.health(otherPrincipal).has_value());
  }

  // Device cannot touch operator or evidence reasons even under the same code.
  ASSERT_EQ(runOpAction(a, tok, principal, Degrade{"cal_drift"})->kind,
            IngestOutcome::Kind::Committed);
  a.plantEvidenceReason(principal, "soft_fail", kReasonKindSuspect);
  ASSERT_TRUE(ingest(
      a, *adapter, signReport(a, device, 3, ReportAction::Clear, "cal_drift")));
  EXPECT_EQ(a.executor().reportOutcome(a.pid, principal, 1, 3)->kind,
            IngestOutcome::Kind::NoChange);
  ASSERT_TRUE(ingest(
      a, *adapter, signReport(a, device, 4, ReportAction::Clear, "soft_fail")));
  EXPECT_EQ(a.executor().reportOutcome(a.pid, principal, 1, 4)->kind,
            IngestOutcome::Kind::NoChange);
  ASSERT_EQ(a.health(principal)->reasons.size(), 3U);

  // Latch the source: latched source can still `raise` and `clear` device
  // reasons and NEVER unlatches.
  ASSERT_EQ(runOpAction(a, tok, principal, Isolate{"op_iso"})->kind,
            IngestOutcome::Kind::Committed);
  ASSERT_TRUE(a.health(principal)->faulted);
  ASSERT_TRUE(ingest(
      a, *adapter, signReport(a, device, 5, ReportAction::Clear, "temp_high")));
  EXPECT_EQ(a.executor().reportOutcome(a.pid, principal, 1, 5)->kind,
            IngestOutcome::Kind::Committed);
  EXPECT_TRUE(a.health(principal)->faulted);
  EXPECT_EQ(a.health(principal)->state, HealthState::Faulted);

  ASSERT_TRUE(ingest(
      a, *adapter, signReport(a, device, 6, ReportAction::Raise, "cal_drift")));
  EXPECT_EQ(a.executor().reportOutcome(a.pid, principal, 1, 6)->kind,
            IngestOutcome::Kind::Committed);
  EXPECT_TRUE(a.health(principal)->faulted);
  EXPECT_EQ(a.health(principal)->state, HealthState::Faulted);

  ASSERT_TRUE(ingest(
      a, *adapter, signReport(a, device, 7, ReportAction::Clear, "cal_drift")));
  EXPECT_EQ(a.executor().reportOutcome(a.pid, principal, 1, 7)->kind,
            IngestOutcome::Kind::Committed);
  EXPECT_TRUE(a.health(principal)->faulted);
  EXPECT_EQ(a.health(principal)->state, HealthState::Faulted);

  // None of the device reports moved R, N, or health_fraction.
  EXPECT_EQ(std::bit_cast<std::uint64_t>(a.health(principal)->weight),
            std::bit_cast<std::uint64_t>(weightBefore));
  EXPECT_EQ(std::bit_cast<std::uint64_t>(a.health(principal)->refusalFraction),
            std::bit_cast<std::uint64_t>(fracBefore));
}

// --- 8. Telemetry `freeze` end-to-end (§5.5 / §13.6) ------------------------

TEST_F(VagentEpistemicReport,
       TelemetryFreezeClearedOnlyByDeviceClearOpClearOrReset) {
  AgentSettings settings;
  settings.epistemic.reportIntervalMs = 0;
  restart(settings);
  bindDevice(a, *adapter, principal, std::nullopt,
             FreezeExpectation{milliseconds(1000), 0.5});
  const auto tok = grantAll(a, principal);

  // Raise telemetry freeze code -> `frozen == true`, `frozenStreams == 0`.
  ASSERT_TRUE(ingest(
      a, *adapter, signReport(a, device, 1, ReportAction::Raise, "stuck_adc")));
  {
    const auto h = a.health(principal);
    ASSERT_TRUE(h);
    EXPECT_TRUE(h->frozen);
    EXPECT_EQ(h->frozenStreams, 0U);
    ASSERT_EQ(h->reasons.size(), 1U);
    EXPECT_TRUE(h->reasons[0].freeze);
  }

  // Large moving readings do NOT clear telemetry freeze.
  ASSERT_TRUE(ingest(a, *adapter, signObservation(a, device, 2, 1.0)));
  a.advanceMs(100);
  ASSERT_TRUE(ingest(a, *adapter, signObservation(a, device, 3, 25.0)));
  EXPECT_TRUE(a.health(principal)->frozen);

  // (a) Device `clear` clears it.
  ASSERT_TRUE(ingest(
      a, *adapter, signReport(a, device, 4, ReportAction::Clear, "stuck_adc")));
  EXPECT_FALSE(a.health(principal)->frozen);

  // (b) Re-raise -> operator `Clear {code, origin: device}` clears it.
  ASSERT_TRUE(ingest(
      a, *adapter, signReport(a, device, 5, ReportAction::Raise, "stuck_adc")));
  ASSERT_TRUE(a.health(principal)->frozen);
  ASSERT_EQ(
      runOpAction(a, tok, principal, Clear{"stuck_adc", ClearOrigin::Device})
          ->kind,
      IngestOutcome::Kind::Committed);
  EXPECT_FALSE(a.health(principal)->frozen);

  // (c) Re-raise -> operator `Reset` clears it.
  ASSERT_TRUE(ingest(
      a, *adapter, signReport(a, device, 6, ReportAction::Raise, "stuck_adc")));
  ASSERT_TRUE(a.health(principal)->frozen);
  ASSERT_EQ(runOpAction(a, tok, principal, Reset{0})->kind,
            IngestOutcome::Kind::Committed);
  EXPECT_FALSE(a.health(principal)->frozen);
}

// --- 9. Operator `Clear` by origin (A20) ------------------------------------

TEST_F(VagentEpistemicReport, OperatorClearByOriginRules) {
  AgentSettings settings;
  settings.epistemic.reportIntervalMs    = 0;
  settings.epistemic.healthDeviceReasons = 2;
  restart(settings);
  bindDevice(a, *adapter, principal);
  const auto tok = grantAll(a, principal);

  // Populate one `degraded` device reason, one `suspect` device reason, one
  // operator reason, and one evidence reason.
  ASSERT_TRUE(ingest(
      a, *adapter, signReport(a, device, 1, ReportAction::Raise, "temp_high")));
  ASSERT_TRUE(ingest(
      a, *adapter, signReport(a, device, 2, ReportAction::Raise, "cal_drift")));
  ASSERT_EQ(runOpAction(a, tok, principal, Degrade{"op_warn"})->kind,
            IngestOutcome::Kind::Committed);
  a.plantEvidenceReason(principal, "ev_code", kReasonKindSuspect);
  // Advance highest verified sequence with a heartbeat at seq=20.
  ASSERT_TRUE(ingest(a, *adapter, signHeartbeat(a, device, 20)));

  // `Clear {std::nullopt, origin: device}` refuses InvalidHealthRequest.
  {
    const auto bad = runOpAction(a, tok, principal,
                                 Clear{std::nullopt, ClearOrigin::Device});
    ASSERT_FALSE(bad);
    EXPECT_EQ(bad.error(), EpistemicRefusal::InvalidHealthRequest);
  }

  // `Clear {code}` (operator origin) on device or evidence reason refuses
  // NotOperatorReason.
  {
    const auto onDev = runOpAction(a, tok, principal,
                                   Clear{"temp_high", ClearOrigin::Operator});
    ASSERT_TRUE(onDev);
    EXPECT_EQ(onDev->kind, IngestOutcome::Kind::Refused);
    EXPECT_EQ(onDev->code, "NotOperatorReason");
  }
  {
    const auto onEv =
        runOpAction(a, tok, principal, Clear{"ev_code", ClearOrigin::Operator});
    ASSERT_TRUE(onEv);
    EXPECT_EQ(onEv->kind, IngestOutcome::Kind::Refused);
    EXPECT_EQ(onEv->code, "NotOperatorReason");
  }

  // `Clear {}` (operator origin) clears operator reasons only.
  ASSERT_EQ(runOpAction(a, tok, principal, Clear{})->kind,
            IngestOutcome::Kind::Committed);
  EXPECT_EQ(a.health(principal)->reasons.size(), 3U);

  // Re-add operator reason and remove with `Clear {code}` (operator origin).
  ASSERT_EQ(runOpAction(a, tok, principal, Degrade{"op_warn"})->kind,
            IngestOutcome::Kind::Committed);
  ASSERT_EQ(runOpAction(a, tok, principal, Clear{std::string("op_warn")})->kind,
            IngestOutcome::Kind::Committed);
  EXPECT_EQ(a.health(principal)->reasons.size(), 3U);

  // `Clear {code, origin: device}` clears matching device reason of `degraded`
  // kind and raises `report_floor` to `highestVerified` (20).
  ASSERT_EQ(
      runOpAction(a, tok, principal, Clear{"temp_high", ClearOrigin::Device})
          ->kind,
      IngestOutcome::Kind::Committed);
  EXPECT_EQ(a.health(principal)->reportFloor, 20U);
  EXPECT_EQ(a.health(principal)->reasons.size(), 2U);

  // Also clears `suspect` device reason and keeps `report_floor` monotonic.
  ASSERT_TRUE(ingest(a, *adapter, signHeartbeat(a, device, 25)));
  ASSERT_EQ(
      runOpAction(a, tok, principal, Clear{"cal_drift", ClearOrigin::Device})
          ->kind,
      IngestOutcome::Kind::Committed);
  EXPECT_EQ(a.health(principal)->reportFloor, 25U);

  // `Clear {ev_code, origin: device}` does NOT touch evidence reasons ->
  // NoChange.
  EXPECT_EQ(
      runOpAction(a, tok, principal, Clear{"ev_code", ClearOrigin::Device})
          ->kind,
      IngestOutcome::Kind::NoChange);
  ASSERT_EQ(a.health(principal)->reasons.size(), 1U);
  EXPECT_EQ(a.health(principal)->reasons[0].origin, kReasonOriginEvidence);
}

// --- M2 Review Regressions: SEC-1/SENS-2/ML-6, SEC-2, SEC-3 ----------------

TEST_F(VagentEpistemicReport,
       SpoofedUnboundHighIncarnationDoesNotPoisonSeenReportFloorOrSilence) {
  bindDevice(a, *adapter, principal, /*heartbeatMs=*/1000);

  // Establish inc 1 baseline (seq 10 obs, seq 11 raise).
  ASSERT_TRUE(ingest(a, *adapter, signObservation(a, device, 10, 1.0, 1)));
  ASSERT_TRUE(ingest(a, *adapter,
                     signReport(a, device, 11, ReportAction::Raise, "temp_high",
                                std::nullopt, 1)));
  ASSERT_EQ(a.health(principal)->state, HealthState::Degraded);

  // Let the source go SILENT.
  a.passMs(3500);
  ASSERT_TRUE(a.health(principal)->silent);

  // Spoofed unbound high-incarnation heartbeat, report, and observation.
  const std::int64_t hugeInc = (std::int64_t{1} << 62) - 1;
  {
    const auto r = ingest(a, *adapter, signHeartbeat(a, device, 999, hugeInc));
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error(), EpistemicRefusal::UnboundIncarnation);
  }
  {
    const auto r = ingest(a, *adapter,
                          signReport(a, device, 888, ReportAction::Raise,
                                     "temp_high", std::nullopt, 2));
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error(), EpistemicRefusal::UnboundIncarnation);
  }
  {
    const auto r = ingest(a, *adapter, signObservation(a, device, 777, 2.0, 2));
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error(), EpistemicRefusal::UnboundIncarnation);
  }

  // SILENT was NOT revived by any spoofed unbound-incarnation message.
  EXPECT_TRUE(a.health(principal)->silent);

  // Step-4 `seen` was NOT poisoned: legitimate inc 1 seq 12 still commits and
  // revives SILENT.
  ASSERT_TRUE(ingest(a, *adapter, signObservation(a, device, 12, 3.0, 1)));
  EXPECT_FALSE(a.health(principal)->silent);

  // `highestVerified` was NOT poisoned by 777/888/999: operator Clear sets
  // `report_floor` to 12.
  const auto tok = grantAll(a, principal);
  ASSERT_EQ(
      runOpAction(a, tok, principal, Clear{"temp_high", ClearOrigin::Device})
          ->kind,
      IngestOutcome::Kind::Committed);
  EXPECT_EQ(a.health(principal)->reportFloor, 12U);

  // ML-6: Incarnation advance does NOT carry inc 1's highestVerified (12) into
  // inc 2's report_floor.
  bindDevice(a, *adapter, principal, /*heartbeatMs=*/1000, std::nullopt,
             /*incarnation=*/2);
  a.advanceMs(1100);
  ASSERT_TRUE(ingest(a, *adapter,
                     signReport(a, device, 1, ReportAction::Raise, "temp_high",
                                std::nullopt, 2)));
  ASSERT_EQ(
      runOpAction(a, tok, principal, Clear{"temp_high", ClearOrigin::Device})
          ->kind,
      IngestOutcome::Kind::Committed);
  EXPECT_EQ(a.health(principal)->reportFloor, 1U);
}

TEST_F(VagentEpistemicReport,
       StaleIncarnationHeartbeatAndStaleOrInvalidCodeReportDoNotReviveSilent) {
  bindDevice(a, *adapter, principal, /*heartbeatMs=*/1000, std::nullopt,
             /*incarnation=*/2);
  ASSERT_TRUE(ingest(a, *adapter, signObservation(a, device, 1, 1.0, 2)));
  ASSERT_FALSE(a.health(principal)->silent);

  a.passMs(3500);
  ASSERT_TRUE(a.health(principal)->silent);

  // Stale-incarnation heartbeat -> StaleIncarnation, stays SILENT.
  {
    const auto r = ingest(a, *adapter, signHeartbeat(a, device, 2, 1));
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error(), EpistemicRefusal::StaleIncarnation);
    EXPECT_TRUE(a.health(principal)->silent);
  }
  // Stale-incarnation health report -> StaleIncarnation, stays SILENT.
  {
    const auto r = ingest(a, *adapter,
                          signReport(a, device, 3, ReportAction::Raise,
                                     "temp_high", std::nullopt, 1));
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error(), EpistemicRefusal::StaleIncarnation);
    EXPECT_TRUE(a.health(principal)->silent);
  }
  // Current-incarnation health report with unknown code -> InvalidHealthCode,
  // stays SILENT.
  {
    const auto r = ingest(a, *adapter,
                          signReport(a, device, 4, ReportAction::Raise,
                                     "bogus_code", std::nullopt, 2));
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error(), EpistemicRefusal::InvalidHealthCode);
    EXPECT_TRUE(a.health(principal)->silent);
  }

  // Valid current-incarnation heartbeat revives SILENT.
  ASSERT_TRUE(ingest(a, *adapter, signHeartbeat(a, device, 5, 2)));
  EXPECT_FALSE(a.health(principal)->silent);
}

TEST_F(VagentEpistemicReport,
       ReportInFlightPerSourceAndActorCapsAndNoChangeThrottledAndSettled) {
  AgentSettings settings;
  settings.epistemic.maxSources = 128;
  settings.epistemic.cells      = 256 * 1024;
  restart(settings);
  bindDevice(a, *adapter, principal);

  // 1) Per-source max 1 in-flight report -> ReportRateLimited.
  ASSERT_TRUE(ingest(a, *adapter,
                     signReport(a, device, 1, ReportAction::Raise, "temp_high"),
                     std::nullopt, /*pump=*/false));
  {
    const auto second = ingest(
        a, *adapter, signReport(a, device, 2, ReportAction::Clear, "temp_high"),
        std::nullopt, /*pump=*/false);
    ASSERT_FALSE(second);
    EXPECT_EQ(second.error(), EpistemicRefusal::ReportRateLimited);
  }
  a.host->pump();
  ASSERT_EQ(a.executor().reportOutcome(a.pid, principal, 1, 1)->kind,
            IngestOutcome::Kind::Committed);
  // Clear so principal returns to nominal.
  a.advanceMs(1100);
  ASSERT_TRUE(ingest(
      a, *adapter, signReport(a, device, 3, ReportAction::Clear, "temp_high")));

  // 2) Actor-wide pending cap (16) -> 17th distinct device gets
  // IngressBackpressure.
  std::vector<id::StandardCryptoEngine> swarm;
  swarm.reserve(17);
  for (int i = 0; i < 17; ++i) {
    swarm.push_back(newKey());
    bindDevice(a, *adapter, issuerOf(swarm.back().publicKey()), std::nullopt,
               std::nullopt, 1, "swarm:" + std::to_string(i));
  }
  for (int i = 0; i < 16; ++i) {
    const auto r =
        ingest(a, *adapter,
               signReport(a, swarm[i], 1, ReportAction::Raise, "temp_high"),
               std::nullopt, /*pump=*/false);
    ASSERT_TRUE(r) << "device " << i << ": " << epistemicRefusalName(r.error());
  }
  {
    const auto overflow =
        ingest(a, *adapter,
               signReport(a, swarm[16], 1, ReportAction::Raise, "temp_high"),
               std::nullopt, /*pump=*/false);
    ASSERT_FALSE(overflow);
    EXPECT_EQ(overflow.error(), EpistemicRefusal::IngressBackpressure);
  }
  a.host->pump();

  // 3) NoChange report is settled at step 4 (exact replay refused) AND updates
  // S-11 rate-limit stamp (immediate next NoChange refused ReportRateLimited).
  a.advanceMs(1100);
  const auto noop50 =
      signReport(a, device, 50, ReportAction::Clear, "temp_high");
  ASSERT_TRUE(ingest(a, *adapter, noop50));
  EXPECT_EQ(a.executor().reportOutcome(a.pid, principal, 1, 50)->kind,
            IngestOutcome::Kind::NoChange);
  {
    const auto replay = ingest(a, *adapter, noop50);
    ASSERT_FALSE(replay);
    EXPECT_EQ(replay.error(), EpistemicRefusal::StaleSequence);
  }
  a.advanceMs(100);
  const auto noop51 =
      signReport(a, device, 51, ReportAction::Clear, "temp_high");
  {
    const auto throttled = ingest(a, *adapter, noop51);
    ASSERT_FALSE(throttled);
    EXPECT_EQ(throttled.error(), EpistemicRefusal::ReportRateLimited);
  }
  a.advanceMs(1100);
  ASSERT_TRUE(ingest(a, *adapter, noop51));
  EXPECT_EQ(a.executor().reportOutcome(a.pid, principal, 1, 51)->kind,
            IngestOutcome::Kind::NoChange);
}

} // namespace
