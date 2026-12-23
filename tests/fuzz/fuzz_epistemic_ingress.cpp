/**
 * @file fuzz_epistemic_ingress.cpp
 * @brief Fuzz checked ingestion end to end (P19 I3-1b, I3-1c).
 *
 * The bytes decode into a script over a fixed program with one continuous
 * and one discrete arbitrated predicate and four principals: bind, unbind,
 * retire, rebind at another incarnation, set the wall clock synchronised or
 * not, observe, resend and pump. Observation fields are drawn adversarially.
 * After every observation the harness aborts unless:
 *
 * - its outcome is typed, and never left pending after a pump;
 * - a refusal or duplicate left every belief, support and record as it was;
 * - each (principal, key) has one support and at most one current record,
 *   of the profile's incarnation (`EpistemicView::violation`);
 * - the epistemic cells stay within the ceiling;
 * - resending committed bytes under an unchanged binding is `Duplicate`;
 * - a refused relayed copy changed neither health counters nor contact;
 * - every profile keeps `0 <= R <= N <= cap` under the largest half-life in
 *   force, and a restart under a shorter half-life (a checkpoint resumed on
 *   a second host) leaves the refusal fraction where it was (R3-9).
 *
 * One host and one compiled program serve the whole process, so an input
 * costs its own steps rather than a compilation; each input runs in a fresh
 * actor, which terminates at the end and takes its ingress state with it.
 * The limits are fixed and small, so eviction and budget paths are reached.
 *
 * Health actions (P19 I3-2c1) are steps too: each of isolate, degrade, clear,
 * reset and the isolate batch is issued under a valid grant, a revoked one
 * and one of the wrong kind. A request the grant does not allow is refused at
 * the call and queues nothing; one it allows finishes with a typed outcome,
 * or is a `NoChange` that never ran. Only a committed action may change a
 * belief (an isolate or a reset withdraws supports), and a refused one
 * changes nothing.
 *
 * A decode step (P19 I3-3a1) feeds the signed-ingress codec either raw bytes
 * or a well-formed signed message with one byte changed. Decoding refuses
 * with a shape code, or yields a message whose body is the canonical
 * encoding of what was decoded and whose re-encoded envelope decodes to the
 * same message: two byte strings never mean one message.
 *
 * A live-adapter step (P19 I3-3a2..I3-3d) drives `EpistemicAdapter::ingest`
 * against the input's live actor with signed observations, heartbeats,
 * health reports, clock-pair replies, raw bytes, and exact-byte replays
 * (which trigger `settle()` and step-4 floors/rings), checking that verifier,
 * peer budget, clock mapping, and executor invariants hold throughout.
 *
 * Set FUZZ_EPISTEMIC_REPORT to print each outcome code, for checking that a
 * corpus reaches every refusal.
 */
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <fuzzer/FuzzedDataProvider.h>

#include "../xuzz/epistemic_invariants.hpp"
#include "../xuzz/epistemic_time.hpp"
#include "common/xanadu/identity/standard_crypto_engine.hpp"
#include "common/xanadu/merkle_ledger.hpp"
#include "common/xanadu/vagent/runtime/epistemic_adapter.hpp"
#include "common/xanadu/vagent/runtime/epistemic_adapter_verify.hpp"
#include "common/xanadu/vagent/runtime/epistemic_adapter_wire.hpp"
#include "common/xanadu/vagent/runtime/epistemic_health.hpp"
#include "common/xanadu/vagent/runtime/epistemic_policy.hpp"
#include "common/xanadu/vagent/runtime/program.hpp"

namespace {

using namespace xanadu::vagent::runtime;
using namespace xanadu::vagent::runtime::epistemic_test;

// Bounds one iteration's work; not a source-language limit.
constexpr std::size_t maxHarnessInputBytes = 4 * 1024;
constexpr int maxHarnessSteps              = 48;

constexpr auto kProgram = R"vagent(
predicate at(key who: Str, x: Float)
  arbitrated by truest(model: "beta_reputation", min_confidence: 0.5,
    prior_alpha: 1, prior_beta: 1, clock: "wall", max_age: 10s,
    cluster_tolerance: 0.5, frame: "enu", units: "m",
    min_variance: 0.0001, max_variance: 100.0)
predicate level(v: Float)
  arbitrated by truest(model: "beta_reputation", min_confidence: 0.5,
    prior_alpha: 1, prior_beta: 1, clock: "wall", max_age: 10s,
    cluster_tolerance: 0.5, frame: "enu", units: "m",
    min_variance: 0.0001, max_variance: 100.0)
predicate door(key id: Str, state: Int)
  arbitrated by ranked(model: "beta_reputation", min_confidence: 0.5,
    prior_alpha: 2, prior_beta: 2, clock: "wall", max_age: 10s)
event Quit { }
agent A {
  on Quit { terminate }
  var adds: Int := 0
  on +at(?w, ?x) { adds := adds + 1 }
  on -door(?d, ?o) { adds := adds - 1 }
}
)vagent";

constexpr std::string_view kPredicates[] = {"at", "door", "level"};
constexpr std::string_view kKeyless[]    = {"level"};
const std::array<std::string, 4> kPrincipals{
    std::string(64, '1'), std::string(64, '2'), std::string(64, '3'),
    std::string(64, '4')};
// Never a bound source, or the grants would be refused as self-certifying.
const std::string kOperator(64, '9');
// A grant names at most `maxSources` sources, which the harness sets to 2.
constexpr std::size_t kGrantedSources = 2;
const std::array<std::string, 5> kAliases{"gps", "odo", "door", "relay",
                                          "spare"};

void require(bool ok, const char *what) {
  if (ok) return;
  std::fprintf(stderr, "epistemic invariant broken: %s\n", what);
  std::abort();
}

/// The decode step: see the file comment.
void signedDecodeStep(FuzzedDataProvider &in) {
  static const auto device = [] {
    auto made = xanadu::identity::StandardCryptoEngine::generate();
    require(made.has_value(), "a device key is generated");
    return std::move(*made);
  }();
  std::string bytes;
  if (in.ConsumeBool()) {
    bytes = in.ConsumeRandomLengthString(1024);
  } else {
    SignedHeader h;
    h.kind =
        static_cast<SignedKind>(in.ConsumeIntegralInRange<std::uint8_t>(0, 4));
    h.issuer           = issuerOf(device.publicKey());
    h.incarnation      = in.ConsumeIntegralInRange<std::int64_t>(-1, 3);
    h.sequence         = in.ConsumeIntegral<std::int64_t>();
    h.audience         = std::string(64, 'a');
    h.sent             = in.ConsumeIntegral<std::int64_t>();
    h.epoch            = in.ConsumeIntegralInRange<std::int64_t>(-1, 2);
    h.basis            = in.ConsumeBool() ? SignedClockBasis::Free
                                          : SignedClockBasis::Synchronised;
    h.clockUncertainty = in.ConsumeIntegral<std::int64_t>();
    if (in.ConsumeBool()) h.expires = in.ConsumeIntegral<std::int64_t>();
    if (in.ConsumeBool())
      h.lowWatermark = in.ConsumeIntegralInRange<std::int64_t>(-1, 9);
    SignedPayload p;
    switch (in.ConsumeIntegralInRange(0, 3)) {
    case 0: {
      ObservationPayload o;
      o.eventId   = in.ConsumeRandomLengthString(8);
      o.predicate = "at";
      o.policy    = std::string(64, 'c');
      for (int i = in.ConsumeIntegralInRange(0, 3); i > 0; --i) {
        if (in.ConsumeBool())
          o.tuple.emplace_back(in.ConsumeIntegral<std::int64_t>());
        else
          o.tuple.emplace_back(in.ConsumeRandomLengthString(9));
      }
      o.acquired            = in.ConsumeIntegral<std::int64_t>();
      o.acquiredUncertainty = in.ConsumeIntegral<std::int64_t>();
      o.frame               = in.ConsumeBool() ? "enu" : "";
      o.units               = in.ConsumeRandomLengthString(4);
      if (in.ConsumeBool()) o.variance = in.ConsumeFloatingPoint<double>();
      p = std::move(o);
      break;
    }
    case 1:
      p = HeartbeatPayload{};
      break;
    case 2:
      p = HealthReportPayload{
          static_cast<ReportAction>(in.ConsumeIntegralInRange(0, 2)),
          in.ConsumeRandomLengthString(70)};
      break;
    default:
      p = ClockPairPayload{};
      break;
    }
    auto body = encodeSignedBody(h, p);
    if (!body.empty() && in.ConsumeBool())
      body[in.ConsumeIntegralInRange<std::size_t>(0, body.size() - 1)] =
          static_cast<char>(in.ConsumeIntegral<std::uint8_t>());
    auto envelope = signEnvelope(device, std::move(body));
    require(envelope.has_value(), "the device signs");
    bytes = encodeSignedEnvelope(*envelope);
  }
  const auto m = decodeSignedMessage(bytes, kMaxSignedMessageBytes);
  if (!m) {
    const auto code = m.error();
    require(code == EpistemicRefusal::MalformedMessage ||
                code == EpistemicRefusal::NonCanonicalMessage ||
                code == EpistemicRefusal::UnsupportedKind ||
                code == EpistemicRefusal::OversizeMessage,
            "decode refuses only with a shape code");
    return;
  }
  require(encodeSignedBody(m->header, m->payload) == m->envelope.body,
          "a decoded body is the canonical encoding of its value");
  const auto again = decodeSignedMessage(encodeSignedEnvelope(m->envelope),
                                         kMaxSignedMessageBytes);
  require(again && again->envelope == m->envelope &&
              again->header == m->header && again->payload == m->payload,
          "a re-encoded envelope decodes to the same message");
}

double wallSeconds() {
  return std::chrono::duration<double>(
             std::chrono::system_clock::now().time_since_epoch())
      .count();
}

double pickDouble(FuzzedDataProvider &in) {
  constexpr std::array table{
      0.0,
      -0.0,
      0.25,
      1.0,
      100.0,
      100.00000001,
      0.0001,
      0.00009999,
      -1.0,
      1e-300,
      1e300,
      std::numeric_limits<double>::denorm_min(),
      std::numeric_limits<double>::infinity(),
      -std::numeric_limits<double>::infinity(),
      std::numeric_limits<double>::quiet_NaN(),
  };
  if (in.ConsumeBool())
    return table[in.ConsumeIntegralInRange<std::size_t>(0, table.size() - 1)];
  return in.ConsumeFloatingPoint<double>();
}

WireValue pickValue(FuzzedDataProvider &in) {
  switch (in.ConsumeIntegralInRange(0, 3)) {
  case 0:
    return WireValue::text(in.ConsumeBool() ? "self" : "other");
  case 1:
    return WireValue::real(pickDouble(in));
  case 2:
    return WireValue::integer(in.ConsumeIntegral<std::int64_t>());
  default:
    return WireValue::boolean(in.ConsumeBool());
  }
}

/// What the harness last told the executor about one principal, so most
/// observations are plausible and reach the ingestion turn's later steps.
struct SourceState {
  std::uint64_t incarnation{1};
  std::uint64_t sequence{0};
  std::uint64_t events{0};
};

CheckedObservation pickObservation(FuzzedDataProvider &in, double now,
                                   std::array<SourceState, 4> &sources) {
  CheckedObservation o;
  const auto which = in.ConsumeIntegralInRange<std::size_t>(0, 3);
  auto &source     = sources[which];
  o.principal      = in.ConsumeIntegralInRange(0, 15) == 0
                         ? std::string("not-a-token")
                         : kPrincipals[which];
  o.incarnation    = in.ConsumeIntegralInRange(0, 7) == 0
                         ? in.ConsumeIntegralInRange<std::uint64_t>(0, 3)
                         : source.incarnation;
  if (in.ConsumeIntegralInRange(0, 3) == 0)
    o.relayedBy = kPrincipals[in.ConsumeIntegralInRange<std::size_t>(0, 3)];
  // Mostly fresh, sometimes a reuse that is a retry or a conflict.
  o.eventId =
      in.ConsumeIntegralInRange(0, 15) == 0
          ? std::string{}
          : "e" + std::to_string(in.ConsumeIntegralInRange(0, 3) == 0
                                     ? in.ConsumeIntegralInRange<std::uint64_t>(
                                           0, source.events)
                                     : ++source.events);
  switch (in.ConsumeIntegralInRange(0, 7)) {
  case 0:
    o.sequence = in.ConsumeIntegral<std::uint64_t>();
    break;
  case 1:
    o.sequence = in.ConsumeIntegralInRange<std::uint64_t>(0, source.sequence);
    break;
  default:
    o.sequence = ++source.sequence;
  }
  const int predicate = in.ConsumeIntegralInRange(0, 5);
  o.predicate         = predicate < 2   ? "at"
                        : predicate < 4 ? "door"
                        : predicate < 5 ? "level"
                                        : "elsewhere";
  // Mostly the right shape, so ingestion's later steps are reached.
  if (o.predicate == "level" && in.ConsumeIntegralInRange(0, 3) != 0) {
    o.tuple = {WireValue::real(pickDouble(in))};
  } else if (in.ConsumeIntegralInRange(0, 3) != 0) {
    // Three keys, past the per-source key limit of two.
    constexpr std::array keys{"self", "other", "third"};
    o.tuple = {WireValue::text(
        keys[in.ConsumeIntegralInRange<std::size_t>(0, keys.size() - 1)])};
    if (o.predicate == "door")
      o.tuple.push_back(WireValue::integer(in.ConsumeBool() ? 1 : 0));
    else
      o.tuple.push_back(WireValue::real(pickDouble(in)));
  } else {
    const auto arity = in.ConsumeIntegralInRange(0, 3);
    for (int i = 0; i < arity; ++i) o.tuple.push_back(pickValue(in));
  }
  constexpr std::array offsets{-5.0, -1.0,  -0.5, -0.01, 0.0,
                               -9.9, -11.0, 0.5,  30.0,  -1000.0};
  setTimes(o,
           in.ConsumeIntegralInRange(0, 7) == 0
               ? pickDouble(in)
               : now + offsets[in.ConsumeIntegralInRange<std::size_t>(
                           0, offsets.size() - 1)],
           in.ConsumeIntegralInRange(0, 7) == 0
               ? pickDouble(in)
               : 0.01 * in.ConsumeIntegralInRange(0, 3));
  o.clockBasis = in.ConsumeIntegralInRange(0, 7) == 0 ? "actor_mapped" : "wall";
  o.clockEpoch = in.ConsumeIntegralInRange<std::uint64_t>(0, 1);
  setMappingVersion(o, in.ConsumeIntegralInRange<std::uint64_t>(0, 1));
  // The mapping is the host's: sometimes missing, shifted or broken, so the
  // time split's host-decided rows meet the same bytes as the signed ones.
  switch (in.ConsumeIntegralInRange(0, 15)) {
  case 0:
    o.mapping.reset();
    break;
  case 1:
    o.mapping->offset = pickDouble(in);
    break;
  case 2:
    o.mapping->uncertainty = pickDouble(in);
    break;
  case 3:
    o.mapping->driftPpm = pickDouble(in);
    break;
  case 4:
    o.device.sent    = o.device.acquired + in.ConsumeIntegral<std::int64_t>();
    o.device.expires = in.ConsumeIntegral<std::int64_t>();
    break;
  default:
    break;
  }
  o.frame = in.ConsumeIntegralInRange(0, 7) == 0 ? "ecef" : "enu";
  o.units = in.ConsumeIntegralInRange(0, 7) == 0 ? "ft" : "m";
  if (o.predicate != "door" ? in.ConsumeIntegralInRange(0, 7) != 0
                            : in.ConsumeIntegralInRange(0, 7) == 0)
    o.variance = in.ConsumeBool() ? 0.25 : pickDouble(in);
  return o;
}

LocalHost::Options harnessOptions() {
  LocalHost::Options options;
  auto &limits                 = options.settings.epistemic;
  limits.maxSources            = 2;
  limits.dedup                 = 2;
  limits.history               = 2;
  limits.keysPerSource         = 2;
  limits.ingressQueuePerSource = 2;
  limits.cells                 = 4096;
  return options;
}

LocalHost &sharedHost() {
  static LocalHost host = [] {
    auto program = CompiledProgram::fromSource(kProgram);
    require(program.has_value(), "the fixed program compiles");
    return LocalHost(std::move(*program), harnessOptions());
  }();
  return host;
}

/// The half-life the restart step resumes under: the shortest there is, so
/// its cap is 2 and a resumed `N` of two events' weight or more is rescaled.
constexpr std::int64_t kShortHalfLife = 1;

/// A second host for the restart step, which resumes a checkpoint there.
LocalHost &shortHalfLifeHost() {
  static LocalHost host = [] {
    auto program = CompiledProgram::fromSource(kProgram);
    require(program.has_value(), "the fixed program compiles");
    auto options                              = harnessOptions();
    options.settings.epistemic.healthHalfLife = kShortHalfLife;
    // The setting must stay below a share of the shorter cap to validate.
    options.settings.epistemic.suspectMinEvents = 1;
    return LocalHost(std::move(*program), options);
  }();
  return host;
}

/// Refusals the executor answers by return value only, without logging.
bool unlogged(EpistemicRefusal refusal) {
  return refusal == EpistemicRefusal::UnknownSource ||
         refusal == EpistemicRefusal::InvalidObservation ||
         refusal == EpistemicRefusal::InvalidValue ||
         refusal == EpistemicRefusal::InvalidAcquisition;
}

std::string codeOf(const IngestOutcome &o) {
  switch (o.kind) {
  case IngestOutcome::Kind::Pending:
    return "Pending";
  case IngestOutcome::Kind::Committed:
    return "Committed";
  case IngestOutcome::Kind::Duplicate:
    return "Duplicate";
  case IngestOutcome::Kind::Refused:
    return o.code.value_or("Refused");
  case IngestOutcome::Kind::NoChange:
    return "NoChange";
  }
  return "?";
}

/// The three tokens each health step is issued under.
struct HealthTokens {
  std::optional<HealthGrantToken> valid;
  std::optional<HealthGrantToken> revoked;
  /// Allows only `Degrade`, so every other kind is the wrong kind.
  std::optional<HealthGrantToken> wrongKind;
};

HealthTokens makeHealthTokens(AgentExecutor &executor,
                              const xanadu::identity::ActorPid &pid) {
  const auto make = [&](std::string id,
                        std::initializer_list<HealthActionKind> kinds) {
    EpistemicHealthGrant g{
        std::move(id),
        *HealthIssuer::fromPrincipal(kOperator),
        {kPrincipals.begin(), kPrincipals.begin() + kGrantedSources},
        {},
        std::chrono::hours(1),
        maxHealthGrantActions()};
    for (const auto kind : kinds) g.actions.push_back(kind);
    return executor.grantHealth(pid, g);
  };
  HealthTokens tokens;
  if (auto t =
          make("valid", {HealthActionKind::Isolate, HealthActionKind::Degrade,
                         HealthActionKind::Clear, HealthActionKind::Reset}))
    tokens.valid = std::move(*t);
  if (auto t =
          make("revoked", {HealthActionKind::Isolate, HealthActionKind::Degrade,
                           HealthActionKind::Clear, HealthActionKind::Reset})) {
    tokens.revoked = std::move(*t);
    require(executor.revokeHealthGrant(pid, "revoked").has_value(),
            "a fresh grant revokes");
  }
  if (auto t = make("wrong", {HealthActionKind::Degrade}))
    tokens.wrongKind = std::move(*t);
  require(tokens.valid && tokens.revoked && tokens.wrongKind,
          "the harness's own grants are accepted");
  return tokens;
}

HealthAction pickHealthAction(FuzzedDataProvider &in) {
  // The last code is malformed on purpose.
  constexpr std::array codes{"operator", "x", "bad code!"};
  const std::string code =
      codes[in.ConsumeIntegralInRange<std::size_t>(0, codes.size() - 1)];
  switch (in.ConsumeIntegralInRange(0, 4)) {
  case 0:
    return Isolate{code};
  case 1:
    return Degrade{code};
  case 2:
    return Clear{};
  case 3:
    return Clear{code};
  default:
    return Reset{in.ConsumeIntegralInRange<std::uint64_t>(0, 2)};
  }
}

/// Process-wide Ed25519 keys and revocation registry shared across inputs so
/// the live-adapter step avoids per-input key generation.
struct SignedFixtures {
  std::array<xanadu::identity::StandardCryptoEngine, 2> devices;
  xanadu::identity::StandardCryptoEngine unbound;
  std::array<std::string, 2> issuers;
  std::string unboundIssuer;
  std::string relayPeer{std::string(64, 'e')};
  xanadu::MerkleLedger ledger;
  DurableRevocationRegistry revocations;
  LedgerMasterKeys masters;

  SignedFixtures(xanadu::identity::StandardCryptoEngine d0,
                 xanadu::identity::StandardCryptoEngine d1,
                 xanadu::identity::StandardCryptoEngine unb)
      : devices{std::move(d0), std::move(d1)}, unbound(std::move(unb)),
        issuers{issuerOf(devices[0].publicKey()),
                issuerOf(devices[1].publicKey())},
        unboundIssuer(issuerOf(unbound.publicKey())), revocations(ledger),
        masters(ledger) {
    revocations.load();
  }
};

SignedFixtures &signedFixtures() {
  static SignedFixtures fixtures = [] {
    auto d0  = xanadu::identity::StandardCryptoEngine::generate();
    auto d1  = xanadu::identity::StandardCryptoEngine::generate();
    auto unb = xanadu::identity::StandardCryptoEngine::generate();
    require(d0 && d1 && unb, "adapter device keys are generated");
    return SignedFixtures(std::move(*d0), std::move(*d1), std::move(*unb));
  }();
  return fixtures;
}

bool sameWeights(const std::map<std::string, EpistemicView::Weights> &a,
                 const std::map<std::string, EpistemicView::Weights> &b) {
  const auto get = [](const auto &m, const std::string &k) {
    const auto it = m.find(k);
    return it == m.end() ? EpistemicView::Weights{} : it->second;
  };
  for (const auto &[k, w] : a) {
    const auto o = get(b, k);
    if (w.r != o.r || w.n != o.n) return false;
  }
  for (const auto &[k, w] : b) {
    const auto o = get(a, k);
    if (w.r != o.r || w.n != o.n) return false;
  }
  return true;
}

/// Per-input live `EpistemicAdapter` bound lazily to the input's existing
/// actor, so inputs that never take an adapter step pay nothing and inputs
/// that do share one actor and keep full per-input isolation.
struct LiveAdapter {
  LocalHost &host;
  xanadu::identity::ActorPid pid;
  std::unique_ptr<EpistemicAdapter> adapter;
  std::string audience;
  std::map<std::string, std::string> policyHashes;
  std::array<SourceState, 2> states{};
  std::optional<ClockChallenge> lastChallenge;
  std::uint64_t auditCount{};
  struct LastEnvelope {
    std::string bytes;
    TransportPeer peer;
    SignedKind kind{SignedKind::Observation};
    std::string issuer;
    std::uint64_t incarnation{1};
    std::uint64_t sequence{};
    std::string eventId;
  };
  std::optional<LastEnvelope> lastEnvelope;

  LiveAdapter(LocalHost &h, const xanadu::identity::ActorPid &actor)
      : host(h), pid(actor) {
    auto &fx   = signedFixtures();
    auto &exec = host.executor();
    AdapterLimits lim;
    // Small peer budget, replay ring, and incarnation step so backpressure,
    // step-4 eviction, and incarnation-step refusals are reachable in one run.
    lim.verify.verifyPerPeer = kMinVerifyPerPeer;
    lim.verify.replayRing    = 4;
    lim.incarnationStep      = 2;
    lim.clockPairIntervalMs  = kMinClockPairIntervalMs;
    lim.clockPairTimeoutMs   = 2000;
    lim.maxPathLatenessMs    = 5000;
    require(lim.validate().has_value(), "adapter harness limits validate");

    adapter = std::make_unique<EpistemicAdapter>(exec, lim, fx.revocations,
                                                 fx.masters);
    adapter->setChallengeSink(
        [this](const ClockChallenge &c) { lastChallenge = c; });
    adapter->setAuditSink([this](const IngressAudit &) { ++auditCount; });

    ReportVocabulary vocab{{
        {"temp_high", ReportReasonKind::Degraded, false, false},
        {"cal_drift", ReportReasonKind::Suspect, false, false},
        {"stuck_adc", ReportReasonKind::Degraded, true, false},
        {"hw_fault", ReportReasonKind::Suspect, false, true},
    }};
    require(exec.setReportVocabulary(pid, std::move(vocab)).has_value(),
            "adapter report vocabulary installs");

    SourceBinding b0;
    b0.alias             = "signed0";
    b0.principal         = fx.issuers[0];
    b0.incarnationPolicy = IncarnationPolicy::Signed;
    b0.incarnation       = 1;
    b0.lifetime          = std::chrono::hours(1);
    b0.predicates        = {"at", "door"};
    b0.heartbeat         = std::chrono::seconds(10);
    b0.data["at"]        = std::chrono::seconds(10);
    require(adapter->bind(pid, std::move(b0)).has_value(),
            "signed device 0 binds");

    SourceBinding b1;
    b1.alias             = "signed1";
    b1.principal         = fx.issuers[1];
    b1.incarnationPolicy = IncarnationPolicy::Fixed;
    b1.incarnation       = 1;
    b1.lifetime          = std::chrono::hours(1);
    b1.predicates        = {"at", "level"};
    b1.heartbeat         = std::chrono::seconds(10);
    require(adapter->bind(pid, std::move(b1)).has_value(),
            "signed device 1 binds");

    host.pump();
    const auto committedAudience = exec.audience(pid);
    require(committedAudience.has_value(), "agent audience is committed");
    audience = *committedAudience;
    for (const auto *pred : {"at", "door"}) {
      if (const auto bp = exec.boundPredicate(pid, fx.issuers[0], pred))
        policyHashes[pred] = policyHash(bp->policy);
    }
    if (const auto bp = exec.boundPredicate(pid, fx.issuers[1], "level"))
      policyHashes["level"] = policyHash(bp->policy);
  }

  void step(FuzzedDataProvider &in, std::size_t cellCeiling, bool report) {
    auto &fx          = signedFixtures();
    auto &exec        = host.executor();
    const auto ht     = exec.hostTime();
    const auto wallNs = std::chrono::duration_cast<std::chrono::nanoseconds>(
                            ht.wall.time_since_epoch())
                            .count();
    const auto steadyNs = std::chrono::duration_cast<std::chrono::nanoseconds>(
                              ht.steady.time_since_epoch())
                              .count();

    if (in.ConsumeIntegralInRange(0, 15) == 0) adapter->clearAudiences();

    const auto mode = in.ConsumeIntegralInRange(0, 5);
    std::string bytes;
    TransportPeer peer;
    SignedKind kind           = SignedKind::Observation;
    std::string issuer        = fx.issuers[0];
    std::uint64_t incarnation = 1;
    std::uint64_t sequence    = 0;
    std::string eventId;
    bool isRaw = false;

    const auto pickPeer = [&](const std::string &signerIssuer) {
      switch (in.ConsumeIntegralInRange(0, 3)) {
      case 0:
      case 1:
        return TransportPeer{signerIssuer};
      case 2:
        return TransportPeer{fx.relayPeer};
      default:
        return TransportPeer{in.ConsumeBool() ? fx.issuers[1] : "bad-peer"};
      }
    };

    if (mode == 0) {
      isRaw = true;
      bytes = in.ConsumeRandomLengthString(512);
      peer  = pickPeer(fx.issuers[0]);
    } else if (mode == 1 && lastEnvelope) {
      // Exact-byte replay triggers `settle()` and exercises step-4 floors/ring.
      bytes       = lastEnvelope->bytes;
      peer        = lastEnvelope->peer;
      kind        = lastEnvelope->kind;
      issuer      = lastEnvelope->issuer;
      incarnation = lastEnvelope->incarnation;
      sequence    = lastEnvelope->sequence;
      eventId     = lastEnvelope->eventId;
    } else {
      const auto devChoice  = in.ConsumeIntegralInRange(0, 7);
      const bool useUnbound = devChoice == 7;
      const std::size_t idx = devChoice < 4 ? 0 : 1;
      const auto &signer    = useUnbound ? fx.unbound : fx.devices[idx];
      issuer                = useUnbound ? fx.unboundIssuer : fx.issuers[idx];
      auto &st              = states[idx];

      SignedHeader h;
      h.issuer   = issuer;
      h.audience = in.ConsumeIntegralInRange(0, 9) == 0 ? std::string(64, 'a')
                                                        : audience;
      const bool freeBasis = in.ConsumeIntegralInRange(0, 3) == 0;
      h.basis =
          freeBasis ? SignedClockBasis::Free : SignedClockBasis::Synchronised;
      h.epoch = in.ConsumeIntegralInRange<std::int64_t>(0, 1);
      // Small bias for free-running device clock so pairing computes a real
      // offset.
      constexpr std::int64_t kFreeBiasNs = 3'000'000'000LL;
      const std::int64_t baseNs = freeBasis ? (steadyNs + kFreeBiasNs) : wallNs;
      constexpr std::array<std::int64_t, 7> sentOffsetsMs{
          0, -10, -50, -200, -1000, -6000, 3000};
      const auto offsetNs =
          sentOffsetsMs[in.ConsumeIntegralInRange<std::size_t>(
              0, sentOffsetsMs.size() - 1)] *
          1'000'000LL;
      h.sent = in.ConsumeIntegralInRange(0, 15) == 0
                   ? in.ConsumeIntegralInRange<std::int64_t>(-1000, 1000)
                   : baseNs + offsetNs;
      h.clockUncertainty =
          freeBasis
              ? 0
              : in.ConsumeIntegralInRange<std::int64_t>(0, 50) * 1'000'000LL;

      switch (in.ConsumeIntegralInRange(0, 7)) {
      case 0:
        h.incarnation = static_cast<std::int64_t>(st.incarnation) + 1;
        break;
      case 1:
        h.incarnation = static_cast<std::int64_t>(st.incarnation) + 5;
        break;
      case 2:
        h.incarnation = in.ConsumeIntegralInRange<std::int64_t>(1, 3);
        break;
      default:
        h.incarnation = static_cast<std::int64_t>(st.incarnation);
        break;
      }
      if (in.ConsumeIntegralInRange(0, 5) == 0 && st.sequence > 0)
        h.sequence = static_cast<std::int64_t>(
            in.ConsumeIntegralInRange<std::uint64_t>(0, st.sequence));
      else
        h.sequence = static_cast<std::int64_t>(++st.sequence);

      incarnation = static_cast<std::uint64_t>(h.incarnation);
      sequence    = static_cast<std::uint64_t>(h.sequence);
      peer        = pickPeer(issuer);

      SignedPayload payload;
      const auto msgKind = mode == 2   ? 0
                           : mode == 3 ? 1
                           : mode == 4 ? 2
                           : mode == 5 ? 3
                                       : 0;
      if (msgKind == 0) {
        kind   = SignedKind::Observation;
        h.kind = SignedKind::Observation;
        if (in.ConsumeIntegralInRange(0, 3) == 0) {
          const auto ttlMs =
              in.ConsumeIntegralInRange(0, 4) == 0 ? -500LL : 5000LL;
          h.expires = h.sent + ttlMs * 1'000'000LL;
        }
        ObservationPayload o;
        o.eventId           = "sa" + std::to_string(++st.events);
        eventId             = o.eventId;
        const auto predPick = in.ConsumeIntegralInRange(0, 4);
        o.predicate         = predPick < 2    ? "at"
                              : predPick == 2 ? (idx == 0 ? "door" : "level")
                              : predPick == 3 ? "door"
                                              : "elsewhere";
        const auto ph       = policyHashes.find(o.predicate);
        o.policy =
            (ph != policyHashes.end() && in.ConsumeIntegralInRange(0, 9) != 0)
                ? ph->second
                : std::string(64, 'f');
        if (o.predicate == "at") {
          const std::string key = in.ConsumeBool() ? "self" : "other";
          const double v =
              in.ConsumeIntegralInRange(0, 7) == 0 ? pickDouble(in) : 1.5;
          o.tuple = {key, encodeSignedFloat(v)};
          o.frame = in.ConsumeIntegralInRange(0, 9) == 0 ? "ecef" : "enu";
          o.units = in.ConsumeIntegralInRange(0, 9) == 0 ? "ft" : "m";
          o.variance =
              in.ConsumeIntegralInRange(0, 9) == 0 ? pickDouble(in) : 0.25;
        } else if (o.predicate == "door") {
          const std::string key = in.ConsumeBool() ? "self" : "other";
          o.tuple = {key, in.ConsumeIntegralInRange<std::int64_t>(0, 2)};
        } else {
          const double v =
              in.ConsumeIntegralInRange(0, 7) == 0 ? pickDouble(in) : 2.5;
          o.tuple    = {encodeSignedFloat(v)};
          o.frame    = "enu";
          o.units    = "m";
          o.variance = 0.25;
        }
        const auto holdMs = in.ConsumeIntegralInRange<std::int64_t>(0, 500);
        o.acquired        = in.ConsumeIntegralInRange(0, 9) == 0
                                ? h.sent + 100'000'000LL
                                : h.sent - holdMs * 1'000'000LL;
        o.acquiredUncertainty =
            in.ConsumeIntegralInRange<std::int64_t>(0, 20) * 1'000'000LL;
        payload = std::move(o);
      } else if (msgKind == 1) {
        kind   = SignedKind::Heartbeat;
        h.kind = SignedKind::Heartbeat;
        const auto ttlMs =
            in.ConsumeIntegralInRange(0, 4) == 0 ? -500LL : 5000LL;
        h.expires = h.sent + ttlMs * 1'000'000LL;
        payload   = HeartbeatPayload{};
      } else if (msgKind == 2) {
        kind   = SignedKind::HealthReport;
        h.kind = SignedKind::HealthReport;
        const auto ttlMs =
            in.ConsumeIntegralInRange(0, 4) == 0 ? -500LL : 5000LL;
        h.expires = h.sent + ttlMs * 1'000'000LL;
        constexpr std::array<const char *, 5> codes{
            "temp_high", "cal_drift", "stuck_adc", "hw_fault", "unknown_code"};
        HealthReportPayload r;
        r.action = static_cast<ReportAction>(in.ConsumeIntegralInRange(0, 2));
        r.code =
            codes[in.ConsumeIntegralInRange<std::size_t>(0, codes.size() - 1)];
        payload = std::move(r);
      } else {
        kind   = SignedKind::ClockPair;
        h.kind = SignedKind::ClockPair;
        ClockPairPayload cp;
        if (lastChallenge && in.ConsumeIntegralInRange(0, 4) != 0) {
          // Reply as the challenged issuer so pairing actually completes.
          const std::size_t cIdx =
              lastChallenge->issuer == fx.issuers[1] ? 1 : 0;
          h.issuer      = fx.issuers[cIdx];
          h.audience    = audience;
          issuer        = h.issuer;
          h.incarnation = static_cast<std::int64_t>(lastChallenge->incarnation);
          incarnation   = lastChallenge->incarnation;
          h.basis       = SignedClockBasis::Free;
          h.clockUncertainty = 0;
          h.sent             = steadyNs + kFreeBiasNs;
          cp.nonce           = lastChallenge->nonce;
          peer               = TransportPeer{issuer};
          auto body          = encodeSignedBody(h, SignedPayload{cp});
          auto env           = signEnvelope(fx.devices[cIdx], std::move(body));
          require(env.has_value(), "clock_pair reply signs");
          bytes = encodeSignedEnvelope(*env);
        } else {
          for (auto &b : cp.nonce) b = in.ConsumeIntegral<std::uint8_t>();
          payload = cp;
        }
      }

      if (bytes.empty()) {
        auto body = encodeSignedBody(h, payload);
        auto env  = signEnvelope(signer, std::move(body));
        require(env.has_value(), "adapter message signs");
        if (in.ConsumeIntegralInRange(0, 7) == 0)
          env->signature.bytes[0] ^= 0x01U;
        bytes = encodeSignedEnvelope(*env);
      }
    }

    const EpistemicView before(exec, pid, kPredicates, kKeyless);
    const auto beforeSnap    = before.snapshot();
    const auto beforeWeights = before.weights();
    const auto auditsBefore  = auditCount;

    const auto receipt = adapter->ingest(bytes, peer);
    host.pump();

    if (report) {
      if (receipt)
        std::fprintf(stderr, "adapter %s queued\n", toString(kind).data());
      else
        std::fprintf(stderr, "adapter %s refused %s\n",
                     isRaw ? "raw" : toString(kind).data(),
                     epistemicRefusalName(receipt.error()).data());
    }

    const EpistemicView after(exec, pid, kPredicates, kKeyless);
    const auto broken = after.violation();
    if (broken) std::fprintf(stderr, "%s\n", broken->c_str());
    require(!broken, "epistemic invariants after adapter ingest");
    require(*exec.epistemicCells(pid) <= cellCeiling,
            "cell ceiling after adapter ingest");

    const auto afterSnap    = after.snapshot();
    const auto afterWeights = after.weights();
    const bool advanced     = auditCount != auditsBefore;

    if (advanced) {
      // Keep local incarnation tracker aligned after a signed advance.
      for (std::size_t i = 0; i < fx.issuers.size(); ++i)
        if (issuer == fx.issuers[i] && incarnation > states[i].incarnation)
          states[i].incarnation = incarnation;
    }

    if (isRaw || !receipt) {
      if (!advanced)
        require(afterSnap.beliefs == beforeSnap.beliefs,
                "a refused adapter ingest changes no belief");
      if (isRaw || kind != SignedKind::Observation)
        require(sameWeights(beforeWeights, afterWeights),
                "non-observation adapter refusal moves no R or N");
      return;
    }

    if (kind == SignedKind::Heartbeat || kind == SignedKind::ClockPair) {
      require(afterSnap.beliefs == beforeSnap.beliefs,
              "heartbeat or clock_pair changes no belief");
      require(sameWeights(beforeWeights, afterWeights),
              "heartbeat or clock_pair moves no R or N");
    } else if (kind == SignedKind::HealthReport) {
      require(sameWeights(beforeWeights, afterWeights),
              "health_report moves no R or N");
      const auto outcome =
          exec.reportOutcome(pid, issuer, incarnation, sequence);
      require(outcome.has_value(), "queued health_report has an outcome");
      require(outcome->kind != IngestOutcome::Kind::Pending,
              "health_report is not left pending after a pump");
      if (outcome->kind != IngestOutcome::Kind::Committed)
        require(afterSnap.beliefs == beforeSnap.beliefs,
                "non-committed health_report changes no belief");
    } else if (kind == SignedKind::Observation && !eventId.empty()) {
      const auto outcome =
          exec.ingestOutcome(pid, issuer, incarnation, eventId);
      require(outcome.has_value(), "queued signed observation has an outcome");
      require(outcome->kind != IngestOutcome::Kind::Pending,
              "signed observation is not left pending after a pump");
      if (outcome->kind != IngestOutcome::Kind::Committed && !advanced)
        require(afterSnap.beliefs == beforeSnap.beliefs,
                "non-committed signed observation changes no belief");
    }

    lastEnvelope = LastEnvelope{
        std::move(bytes),  peer, kind, issuer, incarnation, sequence,
        std::move(eventId)};
  }
};

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t *data,
                                      std::size_t size) {
  if (size > maxHarnessInputBytes) return 0;
  FuzzedDataProvider in(data, size);
  static const bool report = std::getenv("FUZZ_EPISTEMIC_REPORT") != nullptr;

  auto &host                  = sharedHost();
  static std::uint64_t inputs = 0;
  const auto limits           = harnessOptions().settings.epistemic;
  const auto pid = host.launch("A", "a" + std::to_string(++inputs));
  require(pid.has_value(), "the agent launches");
  host.pump();
  auto &executor   = host.executor();
  const double now = wallSeconds();

  // Changes to authorization since a commit excuse a resend that is not
  // `Duplicate`.
  std::uint64_t generation = 0;
  struct Committed {
    CheckedObservation observation;
    std::uint64_t generation;
  };
  std::optional<Committed> last;
  std::optional<LiveAdapter> liveAdapter;
  std::array<SourceState, 4> sources{};
  const auto tokens = makeHealthTokens(executor, *pid);
  // Executor-wide, so it must not carry over from the previous input.
  executor.setWallClockSynchronised(true);
  for (std::size_t i = 0; i < kPrincipals.size(); ++i)
    for (const auto *predicate : {"at", "door", "level"})
      require(executor
                  .bindSource(*pid, {std::string(predicate) + std::to_string(i),
                                     kPrincipals[i], 1, predicate,
                                     std::chrono::hours(1)})
                  .has_value(),
              "the harness's own bindings are accepted");
  host.pump();

  const auto deliver = [&](const CheckedObservation &o) {
    const EpistemicView before(executor, *pid, kPredicates, kKeyless);
    const auto snapshot = before.snapshot();
    const auto duplicateStat =
        std::string(kStatRefusedPrefix) + std::string(kTurnResultDuplicate);
    const auto duplicates = executor.stat(*pid, duplicateStat);
    // Like a duplicate, a conflicting resend leaves the committed entry, so
    // report mode reads it from its stat.
    const auto conflictStat = std::string(kStatRefusedPrefix) +
                              std::string(kTurnResultConflictingEvent);
    const auto conflicts = executor.stat(*pid, conflictStat);
    const auto receipt   = executor.observe(*pid, o);
    host.pump();
    if (report && !receipt)
      std::fprintf(stderr, "receipt %s\n",
                   epistemicRefusalName(receipt.error()).data());
    if (report && executor.stat(*pid, duplicateStat) > duplicates)
      std::fprintf(stderr, "outcome Duplicate\n");
    if (report && executor.stat(*pid, conflictStat) > conflicts)
      std::fprintf(stderr, "outcome ConflictingEvent\n");
    const EpistemicView after(executor, *pid, kPredicates, kKeyless);
    const auto broken = after.violation();
    if (broken) std::fprintf(stderr, "%s\n", broken->c_str());
    require(!broken, "ingestion invariants");
    require(*executor.epistemicCells(*pid) <= limits.cells, "cell ceiling");
    // Unbound and malformed input is answered by the return value alone, and
    // writes nothing anywhere.
    if (!receipt && unlogged(receipt.error())) {
      if (report)
        std::fprintf(stderr, "outcome %s\n",
                     epistemicRefusalName(receipt.error()).data());
      // Beliefs only for InvalidObservation, InvalidValue and
      // InvalidAcquisition, which are also the logged refusals of a bound
      // source's bad request, tuple or acquisition, charged and able to earn
      // a profile; an unbound source changes nothing at all.
      require(after.snapshot().beliefs == snapshot.beliefs,
              "a refusal before queueing changes no belief");
      if (receipt.error() == EpistemicRefusal::UnknownSource)
        require(after.snapshot() == snapshot,
                "an unbound source changes nothing");
      return std::optional<IngestOutcome>{};
    }
    const auto outcome =
        executor.ingestOutcome(*pid, o.principal, o.incarnation, o.eventId);
    if (!outcome)
      std::fprintf(stderr, "no outcome: %.8s inc %llu event '%s' %s%s\n",
                   o.principal.c_str(),
                   static_cast<unsigned long long>(o.incarnation),
                   o.eventId.c_str(), receipt ? "queued" : "refused ",
                   receipt ? "" : epistemicRefusalName(receipt.error()).data());
    require(outcome.has_value(), "every observation has an outcome");
    require(outcome->kind != IngestOutcome::Kind::Pending,
            "no outcome is left pending after a pump");
    // A refused resend of an event the store holds keeps its entry.
    require(receipt || outcome->kind != IngestOutcome::Kind::Pending,
            "an ingress refusal leaves no pending entry");
    if (report) std::fprintf(stderr, "outcome %s\n", codeOf(*outcome).c_str());
    const auto later = after.snapshot();
    if (outcome->kind != IngestOutcome::Kind::Committed)
      require(later.beliefs == snapshot.beliefs, "a refusal writes nothing");
    if (o.relayedBy && outcome->kind == IngestOutcome::Kind::Refused) {
      const auto was = snapshot.health.find(o.principal);
      const auto is  = later.health.find(o.principal);
      if (was != snapshot.health.end() && is != later.health.end())
        require(was->second == is->second,
                "a refused relayed copy leaves health and contact alone");
    }
    // A refusal before queueing committed nothing, whatever an earlier
    // event under the same ID left in the log.
    return receipt ? outcome : std::optional<IngestOutcome>{};
  };

  // R3-9: the largest half-life a run uses bounds `N` everywhere.
  const auto cap =
      healthWeightCap(std::max(limits.healthHalfLife, kShortHalfLife));
  for (int step = 0; step < maxHarnessSteps && in.remaining_bytes() > 0;
       ++step) {
    const auto which       = in.ConsumeIntegralInRange<std::size_t>(0, 3);
    const auto principal   = kPrincipals[which];
    const auto weightsHold = [&](AgentExecutor &ex,
                                 const xanadu::identity::ActorPid &actor) {
      const auto broken =
          EpistemicView(ex, actor, kPredicates, kKeyless).weightViolation(cap);
      if (broken) std::fprintf(stderr, "%s\n", broken->c_str());
      require(!broken, "0 <= R <= N <= cap after every step");
    };
    switch (in.ConsumeIntegralInRange(0, 19)) {
    case 18:
    case 19:
      if (!liveAdapter) liveAdapter.emplace(host, *pid);
      // Bounded small burst per adapter step so settle(), step-4 replay,
      // clock_pair challenge-reply, report rate-limiting, and peer budget
      // backpressure are reached within one actor without extra launches.
      for (int burst = in.ConsumeIntegralInRange(1, 4);
           burst > 0 && in.remaining_bytes() > 0; --burst)
        liveAdapter->step(in, limits.cells, report);
      break;
    case 17:
      signedDecodeStep(in);
      break;
    case 16: {
      // ML-2: a restart under a shorter half-life rescales R and N together
      // before the first update (R3-9), so the fraction they make is the one
      // the checkpoint held. One good reading after the resume is a counted
      // accept, `R' = b R_s` and `N' = b N_s + 1`, which recovers the
      // rescaled pair and its fraction.
      const auto saved = executor.checkpoint(*pid);
      if (!saved) break;
      auto &other         = shortHalfLifeHost();
      const auto restored = other.executor().resume(*saved);
      if (!restored) break;
      other.pump();
      auto &ex = other.executor();
      if (ex.context(*restored) == nullptr) break;
      ex.setWallClockSynchronised(true);
      weightsHold(ex, *restored);
      const EpistemicView view(ex, *restored, kPredicates, kKeyless);
      const auto inc  = view.incarnationOf(principal);
      const auto all  = view.weights();
      const auto seen = all.find(principal);
      if (inc && seen != all.end() && seen->second.n >= 1.0 &&
          ex.bindSource(*restored,
                        {"restart", principal, static_cast<std::uint64_t>(*inc),
                         "at", std::chrono::hours(1)})) {
        other.pump();
        auto &state = sources[which];
        CheckedObservation o;
        o.principal   = principal;
        o.incarnation = static_cast<std::uint64_t>(*inc);
        o.eventId     = "restart" + std::to_string(++state.events);
        o.sequence    = ++state.sequence;
        o.predicate   = "at";
        o.tuple       = {WireValue::text("self"), WireValue::real(1.0)};
        setTimes(o, now - 1.0, 0.01);
        o.clockBasis = "wall";
        o.frame      = "enu";
        o.units      = "m";
        o.variance   = 0.25;
        if (ex.observe(*restored, o)) {
          other.pump();
          const auto outcome = ex.ingestOutcome(*restored, o.principal,
                                                o.incarnation, o.eventId);
          const auto after =
              EpistemicView(ex, *restored, kPredicates, kKeyless).weights();
          if (outcome && outcome->kind == IngestOutcome::Kind::Committed &&
              after.contains(principal)) {
            const auto b     = healthDecay(kShortHalfLife);
            const auto &w    = after.at(principal);
            const auto rS    = w.r / b;
            const auto nS    = (w.n - 1.0) / b;
            const auto fWas  = seen->second.r / seen->second.n;
            const auto fKept = nS > 0.0 ? rS / nS : 0.0;
            if (std::abs(fKept - fWas) > 1e-12)
              std::fprintf(stderr, "f %.17g became %.17g\n", fWas, fKept);
            require(std::abs(fKept - fWas) <= 1e-12,
                    "a rescale leaves the refusal fraction unchanged");
          }
        }
      }
      weightsHold(ex, *restored);
      other.percept(*restored, "Quit");
      other.pump();
      break;
    }
    case 14:
    case 15: {
      const auto which3 = in.ConsumeIntegralInRange(0, 2);
      const auto &token = which3 == 0   ? *tokens.valid
                          : which3 == 1 ? *tokens.revoked
                                        : *tokens.wrongKind;
      const EpistemicView before(executor, *pid, kPredicates, kKeyless);
      const auto snapshot = before.snapshot();
      std::optional<HealthReceipt> receipt;
      bool allowed = false;
      if (in.ConsumeIntegralInRange(0, 5) == 0) {
        HealthBatchRequest batch{token, {}, Isolate{"operator"}};
        bool named = true;
        for (int i = in.ConsumeIntegralInRange(1, 3); i > 0; --i) {
          const auto k = in.ConsumeIntegralInRange<std::size_t>(0, 3);
          named        = named && k < kGrantedSources;
          batch.principals.push_back(kPrincipals[k]);
        }
        allowed = which3 == 0 && named;
        if (const auto r = executor.healthActionBatch(*pid, batch))
          receipt = *r;
      } else {
        auto action     = pickHealthAction(in);
        const auto kind = actionKindOf(action);
        allowed =
            which < kGrantedSources &&
            (which3 == 0 || (which3 == 2 && kind == HealthActionKind::Degrade));
        if (const auto r = executor.healthAction(
                *pid, HealthActionRequest{token, principal, action}))
          receipt = *r;
      }
      host.pump();
      // A revoked or wrong-kind token never gets a receipt.
      if (!allowed)
        require(!receipt.has_value(), "a grant refuses what it does not allow");
      bool committed = false;
      if (receipt) {
        const auto view = executor.healthOutcome(*pid, *receipt);
        // An action that would change nothing finishes without a turn and
        // leaves no logged outcome.
        require(view.state != HealthOutcomeView::State::Pending,
                "no health outcome is left pending");
        for (const auto &item : view.items) {
          require(item.outcome.kind != IngestOutcome::Kind::Pending,
                  "no health outcome is left pending");
          committed =
              committed || item.outcome.kind == IngestOutcome::Kind::Committed;
          if (report)
            std::fprintf(stderr, "health %s\n", codeOf(item.outcome).c_str());
        }
      }
      const EpistemicView after(executor, *pid, kPredicates, kKeyless);
      require(!after.violation(), "ingestion invariants after a health action");
      require(committed || after.snapshot().beliefs == snapshot.beliefs,
              "only a committed health action changes a belief");
      require(*executor.epistemicCells(*pid) <= limits.cells, "cell ceiling");
      break;
    }
    case 12:
    case 13: {
      // Scripted steps into states random bytes rarely reach: a principal
      // past its key limit, and an event ID reused with other bytes.
      auto good = [&](std::string_view key, double x) {
        auto &state = sources[which];
        CheckedObservation o;
        o.principal   = principal;
        o.incarnation = state.incarnation;
        o.eventId     = "e" + std::to_string(++state.events);
        o.sequence    = ++state.sequence;
        o.predicate   = "at";
        o.tuple       = {WireValue::text(std::string(key)), WireValue::real(x)};
        setTimes(o, now - 1.0, 0.01);
        o.clockBasis = "wall";
        o.frame      = "enu";
        o.units      = "m";
        o.variance   = 0.25;
        return o;
      };
      if (in.ConsumeBool()) {
        for (const auto *key : {"self", "other", "third"})
          (void)deliver(good(key, 1.0));
      } else {
        const auto first = good("self", 1.0);
        (void)deliver(first);
        auto conflicting  = first;
        conflicting.tuple = {WireValue::text("self"), WireValue::real(2.0)};
        (void)deliver(conflicting);
      }
      last.reset();
      break;
    }
    case 0: {
      const bool at = in.ConsumeBool();
      // Usually the principal's own alias, so a rebind is a supersession.
      const auto alias =
          in.ConsumeIntegralInRange(0, 3) == 0
              ? kAliases[in.ConsumeIntegralInRange<std::size_t>(0, 4)]
              : std::string(at ? "at" : "door") + std::to_string(which);
      EpistemicSourceGrant grant{
          alias, principal, in.ConsumeIntegralInRange<std::uint64_t>(0, 4),
          at ? "at" : "door",
          in.ConsumeIntegralInRange(0, 7) == 0 ? -std::chrono::seconds(1)
                                               : std::chrono::hours(1)};
      if (executor.bindSource(*pid, grant) &&
          grant.incarnation > sources[which].incarnation)
        sources[which] = {grant.incarnation, 0, sources[which].events};
      host.pump();
      ++generation;
      break;
    }
    case 1:
      executor.unbindSource(*pid, principal, in.ConsumeBool() ? "at" : "door");
      ++generation;
      break;
    case 2:
      (void)executor.retireSource(*pid, principal);
      host.pump();
      ++generation;
      break;
    case 3:
      executor.setWallClockSynchronised(in.ConsumeIntegralInRange(0, 3) != 0);
      ++generation;
      break;
    case 4:
      if (last) {
        const auto statName =
            std::string(kStatRefusedPrefix) + std::string(kTurnResultDuplicate);
        const auto duplicates = executor.stat(*pid, statName);
        const auto beliefs =
            EpistemicView(executor, *pid, kPredicates, kKeyless).snapshot();
        const auto again = deliver(last->observation);
        // A resend never changes what is believed, and the committed entry
        // stays committed.
        require(EpistemicView(executor, *pid, kPredicates, kKeyless)
                        .snapshot()
                        .beliefs == beliefs.beliefs,
                "resending committed bytes writes nothing");
        // Bytes acquired near max_age may age out between the two sends.
        if (last->generation == generation &&
            testNanos(now - 9.0) < last->observation.device.acquired) {
          require(again && again->kind == IngestOutcome::Kind::Committed,
                  "a committed outcome stays committed");
          require(executor.stat(*pid, statName) == duplicates + 1,
                  "resending committed bytes is a duplicate");
        }
      }
      break;
    case 5: {
      // Several observations before one pump: the per-source queue share
      // of two pushes back, and the queue drains in one go.
      const EpistemicView before(executor, *pid, kPredicates, kKeyless);
      const auto snapshot = before.snapshot();
      std::vector<CheckedObservation> batch;
      for (int i = in.ConsumeIntegralInRange(2, 5); i > 0; --i) {
        auto o = pickObservation(in, now, sources);
        if (const auto receipt = executor.observe(*pid, o);
            receipt || !unlogged(receipt.error()))
          batch.push_back(std::move(o));
      }
      host.pump();
      const EpistemicView after(executor, *pid, kPredicates, kKeyless);
      require(!after.violation(), "ingestion invariants after a burst");
      bool changed = false;
      for (const auto &o : batch) {
        const auto outcome =
            executor.ingestOutcome(*pid, o.principal, o.incarnation, o.eventId);
        require(outcome && outcome->kind != IngestOutcome::Kind::Pending,
                "every observation of a burst has an outcome");
        if (report)
          std::fprintf(stderr, "outcome %s\n", codeOf(*outcome).c_str());
        changed |= outcome->kind != IngestOutcome::Kind::Refused;
      }
      if (!changed)
        require(after.snapshot().beliefs == snapshot.beliefs,
                "a refused burst writes nothing");
      last.reset();
      break;
    }
    default: {
      const auto o = pickObservation(in, now, sources);
      if (const auto done = deliver(o);
          done && done->kind == IngestOutcome::Kind::Committed)
        last = Committed{o, generation};
      break;
    }
    }
    weightsHold(executor, *pid);
  }
  host.percept(*pid, "Quit");
  host.pump();
  require(executor.context(*pid) == nullptr, "the input's actor stops");
  return 0;
}
