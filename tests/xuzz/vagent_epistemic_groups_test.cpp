/**
 * @file vagent_epistemic_groups_test.cpp
 * @brief P19 I4-4: `DependenceGroup` admission, F14 self-certification checks,
 *        disjoint non-empty partition validation, `ML-2` unassigned-source
 *        `rho = 1.0` collapse, `countOwnedCells` / `admitCells` charging, and
 *        bit-equal resume/upgrade parity within the 32 KiB scratch cap.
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

#include "common/xanadu/vagent/runtime/epistemic_abi_groups.hpp"
#include "common/xanadu/vagent/runtime/epistemic_abi_policy.hpp"
#include "common/xanadu/vagent/runtime/epistemic_limits.hpp"
#include "common/xanadu/vagent/runtime/epistemic_shape.hpp"
#include "common/xanadu/vagent/runtime/epistemic_translate.hpp"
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

constexpr std::string_view kProgram = R"vagent(
predicate at(key who: Str, x: Float)
  arbitrated by truest(model: "beta_reputation", min_confidence: 0.5,
    prior_alpha: 1.0, prior_beta: 1.0, clock: "wall", max_age: 10s,
    cluster_tolerance: 0.5, frame: "enu", units: "m",
    min_variance: 0.0001, max_variance: 100.0)
predicate other(key who: Str, x: Float)
  arbitrated by truest(model: "beta_reputation", min_confidence: 0.5,
    prior_alpha: 1.0, prior_beta: 1.0, clock: "wall", max_age: 10s,
    cluster_tolerance: 0.5, frame: "enu", units: "m",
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
const std::string kP3     = principalHex(3);
const std::string kP4     = principalHex(4);
const std::string kIssuer = std::string(64, 'e');

double wallSeconds() {
  return std::chrono::duration<double>(
             std::chrono::system_clock::now().time_since_epoch())
      .count();
}

struct GroupHost {
  std::optional<LocalHost> host;
  ActorPid pid;
  std::uint64_t seq{0};

  void start(std::string_view src = kProgram, AgentSettings settings = {},
             std::uint64_t maxInstructions = 10'000'000) {
    auto prog = CompiledProgram::fromSource(src);
    ASSERT_TRUE(prog) << prog.error();
    LocalHost::Options opts;
    opts.settings        = std::move(settings);
    opts.maxInstructions = maxInstructions;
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

  void bind(const std::string &principal, std::string_view predicate = "at",
            std::uint64_t inc = 1) {
    ASSERT_TRUE(
        ex().bindSource(pid, {"sensor:" + principal, principal, inc,
                              std::string(predicate), std::chrono::hours(1)}));
    host->pump();
  }

  void observe(const std::string &principal, std::string key, double x) {
    CheckedObservation o;
    o.principal   = principal;
    o.incarnation = 1;
    o.sequence    = ++seq;
    o.eventId =
        principal.substr(60) + "-" + key + "-" + std::to_string(o.sequence);
    o.predicate = "at";
    o.tuple     = {WireValue::text(std::move(key)), WireValue::real(x)};
    setTimes(o, wallSeconds() - 0.5, 0.01);
    o.clockBasis    = "wall";
    o.frame         = "enu";
    o.units         = "m";
    o.variance      = 0.25;
    const auto rcpt = ex().observe(pid, o);
    ASSERT_TRUE(rcpt);
    host->pump();
    const auto out = ex().ingestOutcome(pid, principal, 1, o.eventId);
    ASSERT_TRUE(out);
    ASSERT_EQ(out->kind, IngestOutcome::Kind::Committed);
  }

  std::optional<CellRef> policyMaster(std::string_view predName = "at") {
    for (const auto pred : zigzag::rankAfter(arena(), agent(), dims().belief)) {
      if (arena().textOf(pred) == predName)
        return arena().linked(pred, dims().epistemic);
    }
    return std::nullopt;
  }

  std::int64_t stateVersion() {
    const auto hdr = arena().linked(agent(), dims().epistemic);
    if (!hdr) return -1;
    const auto sv = arena().linked(*hdr, dims().epistemic);
    if (!sv || arena().textOf(*sv) != kStateVersionHeaderName) return -1;
    const auto vc = fieldValue(arena(), vd(), *sv, kStateVersionField);
    return vc ? arena().asInt64(*vc).value_or(-1) : -1;
  }

  std::int64_t groupEpoch(std::string_view predName = "at") {
    const auto m = policyMaster(predName);
    if (!m) return -1;
    const auto vc = fieldValue(arena(), vd(), *m, kPolicyGroupEpoch);
    return vc ? arena().asInt64(*vc).value_or(-1) : -1;
  }

  std::vector<CellRef> groupCells(std::string_view predName = "at") {
    std::vector<CellRef> out;
    const auto m = policyMaster(predName);
    if (!m) return out;
    const auto list = fieldValue(arena(), vd(), *m, kPolicyGroups);
    if (!list) return out;
    if (const auto first = arena().linked(*list, vd().grab)) {
      out.push_back(*first);
      for (const auto g : zigzag::rankAfter(arena(), *first, vd().step))
        out.push_back(g);
    }
    return out;
  }

  std::optional<CellRef> profile(const std::string &principal) {
    for (const auto p : zigzag::rankAfter(arena(), agent(), dims().trust))
      if (arena().textOf(p) == principal) return p;
    return std::nullopt;
  }

  std::size_t cloneCount(const std::string &principal) {
    const auto p = profile(principal);
    if (!p) return 0;
    std::size_t n = 0;
    for (auto v = arena().linked(*p, ctx().core.dims().clone); v;
         v      = arena().linked(*v, ctx().core.dims().clone))
      ++n;
    return n;
  }

  HealthGrantToken grantAll(std::string id                 = "dep-grant-1",
                            std::vector<std::string> preds = {"at"},
                            std::uint32_t maxActions       = 16) {
    EpistemicDependenceGrant g{
        std::move(id), *HealthIssuer::fromPrincipal(kIssuer), std::move(preds),
        std::chrono::hours(1), maxActions};
    auto tok = ex().grantDependence(pid, g);
    EXPECT_TRUE(tok);
    return *tok;
  }

  IngestOutcome admit(const HealthGrantToken &tok,
                      std::vector<DependenceGroupSpec> groups,
                      std::optional<std::uint64_t> expectEpoch = std::nullopt,
                      std::string pred = "at", std::string dom = "") {
    const auto rcpt =
        ex().admitDependenceGroups(pid, {tok, std::move(pred), std::move(dom),
                                         std::move(groups), expectEpoch});
    EXPECT_TRUE(rcpt);
    host->pump();
    return ex().dependenceOutcome(pid, *rcpt).value_or(IngestOutcome{});
  }

  DependenceResolution resolve(std::vector<std::string> sources,
                               std::string_view pred = "at") {
    const auto req = ex().requestGroupResolve(pid, pred, std::move(sources));
    EXPECT_TRUE(req);
    host->pump();
    const auto res = ex().groupResolveResult(*req);
    EXPECT_TRUE(res);
    EXPECT_TRUE(*res) << (res && !*res ? res->error() : "");
    return **res;
  }
};

TEST(VagentEpistemicGroups, AdmitsDisjointPartitionAndSplicesCloneMembers) {
  GroupHost h;
  h.start();
  h.bind(kP1);
  h.bind(kP2);
  h.bind(kP3);
  h.observe(kP1, "k", 1.0);
  h.observe(kP2, "k", 2.0);
  // kP3 has no observations yet; admission mints its profile and clone link.

  const auto svBefore     = h.stateVersion();
  const auto p1ClonesPrev = h.cloneCount(kP1);
  const auto p2ClonesPrev = h.cloneCount(kP2);

  const auto tok = h.grantAll();
  const auto out =
      h.admit(tok, {{"g-b", 0.35, {kP2}}, {"g-a", 0.15, {kP1, kP3}}});
  ASSERT_EQ(out.kind, IngestOutcome::Kind::Committed);

  EXPECT_EQ(h.groupEpoch(), 1);
  EXPECT_EQ(h.stateVersion(), svBefore + 1);

  // Revoking the grant does not disturb arena audit provenance.
  ASSERT_TRUE(h.ex().revokeDependenceGrant(h.pid, "dep-grant-1"));

  const auto groups = h.groupCells();
  ASSERT_EQ(groups.size(), 2U);
  const auto textOf = [&](CellRef c, std::string_view f) {
    const auto v = fieldValue(h.arena(), h.vd(), c, f);
    return v ? h.arena().textOf(*v) : std::string{};
  };
  const auto intOf = [&](CellRef c, std::string_view f) {
    const auto v = fieldValue(h.arena(), h.vd(), c, f);
    return v ? h.arena().asInt64(*v).value_or(-1) : -1;
  };
  const auto realOf = [&](CellRef c, std::string_view f) {
    const auto v = fieldValue(h.arena(), h.vd(), c, f);
    return v ? h.arena().asDouble(*v).value_or(-1.0) : -1.0;
  };

  // Canonical ascending group_id order: "g-a" then "g-b".
  EXPECT_EQ(textOf(groups[0], kGroupId), "g-a");
  EXPECT_EQ(textOf(groups[0], kGroupDomain), "at");
  EXPECT_EQ(intOf(groups[0], kGroupEpoch), 1);
  EXPECT_DOUBLE_EQ(realOf(groups[0], kGroupRho), 0.15);
  EXPECT_EQ(textOf(groups[0], kGroupAuditIssuer), kIssuer);
  EXPECT_FALSE(textOf(groups[0], kGroupAuditGrant).empty());
  EXPECT_EQ(intOf(groups[0], kGroupAuditSeq), 1);
  EXPECT_TRUE(fieldValue(h.arena(), h.vd(), groups[0], kGroupAuditWall));

  EXPECT_EQ(textOf(groups[1], kGroupId), "g-b");
  EXPECT_DOUBLE_EQ(realOf(groups[1], kGroupRho), 0.35);

  EXPECT_EQ(h.cloneCount(kP1), p1ClonesPrev + 1);
  EXPECT_EQ(h.cloneCount(kP2), p2ClonesPrev + 1);
  EXPECT_EQ(h.cloneCount(kP3), 1U);
}

TEST(VagentEpistemicGroups, ReplacesPartitionAndUnlinksOldCloneMembers) {
  GroupHost h;
  h.start();
  h.bind(kP1);
  h.bind(kP2);
  h.bind(kP3);
  const auto tok = h.grantAll();
  ASSERT_EQ(h.admit(tok, {{"g1", 0.2, {kP1, kP2}}, {"g2", 0.4, {kP3}}}).kind,
            IngestOutcome::Kind::Committed);
  EXPECT_EQ(h.cloneCount(kP3), 1U);

  ASSERT_EQ(h.admit(tok, {{"g3", 0.5, {kP1, kP2}}}, 1).kind,
            IngestOutcome::Kind::Committed);
  EXPECT_EQ(h.groupEpoch(), 2);
  EXPECT_EQ(h.cloneCount(kP1), 1U);
  EXPECT_EQ(h.cloneCount(kP2), 1U);
  EXPECT_EQ(h.cloneCount(kP3), 0U);

  // Retiring a grouped source cleanly skips the DependenceGroup clone link.
  ASSERT_TRUE(h.ex().retireSource(h.pid, kP1));
  h.host->pump();
  const auto retired = h.ex().sourceHealth(h.pid, kP1);
  ASSERT_TRUE(retired);
  EXPECT_TRUE(retired->tombstone);
}

TEST(VagentEpistemicGroups, InvalidPartitionsRefuseWithNothingWritten) {
  GroupHost h;
  h.start();
  h.bind(kP1);
  h.bind(kP2);
  const auto tok = h.grantAll();

  const auto expectInvalid = [&](DependenceAdmissionRequest req) {
    const auto r = h.ex().admitDependenceGroups(h.pid, req);
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error(), EpistemicRefusal::InvalidDependencePartition);
  };

  expectInvalid({tok, "at", "", {}, std::nullopt});
  expectInvalid({tok, "at", "", {{"", 0.5, {kP1}}}, std::nullopt});
  expectInvalid(
      {tok, "at", "", {{"g1", 0.5, {kP1}}, {"g1", 0.5, {kP2}}}, std::nullopt});
  expectInvalid({tok, "at", "", {{"g1", 0.5, {}}}, std::nullopt});
  expectInvalid({tok, "at", "", {{"g1", 0.5, {kP1, kP1}}}, std::nullopt});
  expectInvalid(
      {tok, "at", "", {{"g1", 0.5, {kP1}}, {"g2", 0.5, {kP1}}}, std::nullopt});
  expectInvalid({tok, "at", "", {{"g1", 0.5, {kP3}}}, std::nullopt});
  expectInvalid(
      {tok, "at", "wrong-domain", {{"g1", 0.5, {kP1}}}, std::nullopt});
  for (const double badRho :
       {-0.001, 1.001, std::numeric_limits<double>::quiet_NaN(),
        std::numeric_limits<double>::infinity(),
        -std::numeric_limits<double>::infinity()}) {
    expectInvalid({tok, "at", "", {{"g1", badRho, {kP1}}}, std::nullopt});
  }
  EXPECT_EQ(h.groupEpoch(), 0);

  // Stale expect_epoch refuses in-arena with nothing written.
  const auto stale = h.admit(tok, {{"g1", 0.5, {kP1}}}, 99);
  EXPECT_EQ(stale.kind, IngestOutcome::Kind::Refused);
  EXPECT_EQ(stale.code, kTurnResultInvalidDependencePartition);
  EXPECT_EQ(h.groupEpoch(), 0);
}

TEST(VagentEpistemicGroups, GrantAuthorizationAndF14SelfCertification) {
  GroupHost h;
  h.start();
  h.bind(kP1);

  // F14: bound principal cannot be grant issuer.
  const auto selfBound =
      h.ex().grantDependence(h.pid, {"bad-1",
                                     *HealthIssuer::fromPrincipal(kP1),
                                     {"at"},
                                     std::chrono::hours(1),
                                     4});
  ASSERT_FALSE(selfBound);
  EXPECT_EQ(selfBound.error(), EpistemicRefusal::SelfCertification);

  // F14: existing profile cannot be grant issuer even if unbound later.
  h.observe(kP1, "k", 1.0);
  ASSERT_TRUE(h.ex().retireSource(h.pid, kP1));
  h.host->pump();
  const auto selfProfile =
      h.ex().grantDependence(h.pid, {"bad-2",
                                     *HealthIssuer::fromPrincipal(kP1),
                                     {"at"},
                                     std::chrono::hours(1),
                                     4});
  ASSERT_FALSE(selfProfile);
  EXPECT_EQ(selfProfile.error(), EpistemicRefusal::SelfCertification);

  h.bind(kP2);
  const auto tok = h.grantAll("g-auth", {"at"}, 1);

  // Wrong predicate refuses.
  const auto wrongPred = h.ex().admitDependenceGroups(
      h.pid, {tok, "other", "", {{"g1", 0.5, {kP2}}}, std::nullopt});
  ASSERT_FALSE(wrongPred);
  EXPECT_EQ(wrongPred.error(),
            EpistemicRefusal::UnauthorizedDependenceAdmission);

  // Forged token refuses.
  std::array<std::byte, 16> raw{};
  raw[0]            = std::byte{0x42};
  const auto bad    = *HealthGrantToken::fromBytes(raw);
  const auto forged = h.ex().admitDependenceGroups(
      h.pid, {bad, "at", "", {{"g1", 0.5, {kP2}}}, std::nullopt});
  ASSERT_FALSE(forged);
  EXPECT_EQ(forged.error(), EpistemicRefusal::UnauthorizedDependenceAdmission);

  // Exhaust maxActions = 1 -> second admission refuses.
  ASSERT_EQ(h.admit(tok, {{"g1", 0.5, {kP2}}}).kind,
            IngestOutcome::Kind::Committed);
  const auto exhausted = h.ex().admitDependenceGroups(
      h.pid, {tok, "at", "", {{"g1", 0.5, {kP2}}}, std::nullopt});
  ASSERT_FALSE(exhausted);
  EXPECT_EQ(exhausted.error(),
            EpistemicRefusal::UnauthorizedDependenceAdmission);

  // Revoked grant refuses.
  const auto tok2 = h.grantAll("g-revoke", {"at"}, 4);
  ASSERT_TRUE(h.ex().revokeDependenceGrant(h.pid, "g-revoke"));
  const auto revoked = h.ex().admitDependenceGroups(
      h.pid, {tok2, "at", "", {{"g1", 0.5, {kP2}}}, std::nullopt});
  ASSERT_FALSE(revoked);
  EXPECT_EQ(revoked.error(), EpistemicRefusal::UnauthorizedDependenceAdmission);

  // M3-EPI-1: grantDependence by X followed by bindSource for X refuses
  // SelfCertification.
  const auto tok3     = h.grantAll("g-post", {"at"}, 4);
  const auto selfBind = h.ex().bindSource(
      h.pid, {"sensor:" + kIssuer, kIssuer, 1, "at", std::chrono::hours(1)});
  ASSERT_FALSE(selfBind);
  EXPECT_EQ(selfBind.error(), EpistemicRefusal::SelfCertification);

  // Post-grant resumption of an actor carrying X's profile triggers F14 at
  // admission.
  GroupHost srcHost;
  srcHost.start();
  srcHost.bind(kIssuer);
  srcHost.observe(kIssuer, "k", 1.0);
  const auto ckpt = srcHost.ex().checkpoint(srcHost.pid);
  ASSERT_TRUE(ckpt);
  const auto resumedA = h.ex().resume(*ckpt);
  ASSERT_TRUE(resumedA);
  h.host->pump();
  const auto postSelf = h.ex().admitDependenceGroups(
      h.pid, {tok3, "at", "", {{"g1", 0.5, {kP2}}}, std::nullopt});
  ASSERT_FALSE(postSelf);
  EXPECT_EQ(postSelf.error(),
            EpistemicRefusal::UnauthorizedDependenceAdmission);
}

TEST(VagentEpistemicGroups,
     F14RefusesDeliverGroupsAcrossActorsWithTombstoneProfile) {
  // M3-EPI-2: principal X bound and retired to tombstone on Actor A refuses
  // deliverGroups on Actor B.
  GroupHost a;
  a.start();
  a.bind(kIssuer);
  a.observe(kIssuer, "k", 1.0);
  ASSERT_TRUE(a.ex().retireSource(a.pid, kIssuer));
  a.host->pump();
  const auto retired = a.ex().sourceHealth(a.pid, kIssuer);
  ASSERT_TRUE(retired);
  EXPECT_TRUE(retired->tombstone);
  const auto savedA = a.ex().checkpoint(a.pid);
  ASSERT_TRUE(savedA);

  GroupHost b;
  b.start();
  b.bind(kP1);
  const auto tok  = b.grantAll("g-xactor", {"at"}, 1);
  const auto rcpt = b.ex().admitDependenceGroups(
      b.pid, {tok, "at", "", {{"g1", 0.5, {kP1}}}, std::nullopt});
  ASSERT_TRUE(rcpt);
  // Resume Actor A onto host B before pumping Actor B's queued control turn.
  const auto resumedA = b.ex().resume(*savedA);
  ASSERT_TRUE(resumedA);
  b.host->pump();

  const auto out = b.ex().dependenceOutcome(b.pid, *rcpt);
  ASSERT_TRUE(out);
  EXPECT_EQ(out->kind, IngestOutcome::Kind::Refused);
  EXPECT_EQ(out->code, kTurnResultUnauthorizedDependenceAdmission);
  EXPECT_EQ(b.groupEpoch(), 0);

  // Subsequent grantDependence on Actor B also refuses SelfCertification.
  const auto gRefused =
      b.ex().grantDependence(b.pid, {"g-xactor-2",
                                     *HealthIssuer::fromPrincipal(kIssuer),
                                     {"at"},
                                     std::chrono::hours(1),
                                     4});
  ASSERT_FALSE(gRefused);
  EXPECT_EQ(gRefused.error(), EpistemicRefusal::SelfCertification);
}

TEST(VagentEpistemicGroups, ML2UnassignedSourceCollapsesPoolToRhoOne) {
  GroupHost h;
  h.start();
  h.bind(kP1);
  h.bind(kP2);
  h.bind(kP3);

  // Empty groups -> collapses to 1 implicit group with rho = 1.0.
  const auto emptyRes = h.resolve({kP1, kP2});
  EXPECT_TRUE(emptyRes.collapsed);
  ASSERT_EQ(emptyRes.groups.size(), 1U);
  EXPECT_EQ(emptyRes.groups[0].groupId, "");
  EXPECT_DOUBLE_EQ(emptyRes.groups[0].rho, 1.0);
  EXPECT_EQ(emptyRes.groups[0].members, (std::vector<std::string>{kP1, kP2}));

  // Admit groups covering kP1 and kP2 (leaving kP3 unassigned).
  const auto tok = h.grantAll();
  ASSERT_EQ(h.admit(tok, {{"g-b", 0.4, {kP2}}, {"g-a", 0.2, {kP1}}}).kind,
            IngestOutcome::Kind::Committed);

  // All supporting sources assigned -> resolved in canonical group_id order.
  const auto assigned = h.resolve({kP2, kP1});
  EXPECT_FALSE(assigned.collapsed);
  ASSERT_EQ(assigned.groups.size(), 2U);
  EXPECT_EQ(assigned.groups[0].groupId, "g-a");
  EXPECT_DOUBLE_EQ(assigned.groups[0].rho, 0.2);
  EXPECT_EQ(assigned.groups[0].members, (std::vector<std::string>{kP1}));
  EXPECT_EQ(assigned.groups[1].groupId, "g-b");
  EXPECT_DOUBLE_EQ(assigned.groups[1].rho, 0.4);
  EXPECT_EQ(assigned.groups[1].members, (std::vector<std::string>{kP2}));

  // Including unassigned kP3 collapses the ENTIRE candidate pool to rho = 1.0.
  const auto collapsed = h.resolve({kP1, kP2, kP3});
  EXPECT_TRUE(collapsed.collapsed);
  ASSERT_EQ(collapsed.groups.size(), 1U);
  EXPECT_EQ(collapsed.groups[0].groupId, "");
  EXPECT_DOUBLE_EQ(collapsed.groups[0].rho, 1.0);
  EXPECT_EQ(collapsed.groups[0].members,
            (std::vector<std::string>{kP1, kP2, kP3}));
}

TEST(VagentEpistemicGroups, CountOwnedCellsAndBudgetEnforcement) {
  GroupHost h;
  h.start();
  h.bind(kP1);
  h.bind(kP2);
  h.observe(kP1, "k", 1.0);
  h.observe(kP2, "k", 2.0);
  const auto cellsBefore = *h.ex().epistemicCells(h.pid);

  const auto tok = h.grantAll();
  ASSERT_EQ(h.admit(tok, {{"g1", 0.2, {kP1}}, {"g2", 0.6, {kP2}}}).kind,
            IngestOutcome::Kind::Committed);
  const auto cellsAfter = *h.ex().epistemicCells(h.pid);
  // 2 DependenceGroup records * (17 + 2 audit_wall) + 2 member cells = 40.
  EXPECT_EQ(cellsAfter - cellsBefore, 40U);

  // Tight cell budget refuses EpistemicBudget with nothing written.
  AgentSettings tight;
  const auto &ep     = tight.epistemic;
  const auto reserve = static_cast<std::size_t>(
      healthBound(ep.healthReasons, ep.healthDeviceReasons,
                  ep.healthEvidenceReasons, ep.healthActions));
  // Allow 1 profile + 1 observation (376 cells with reserve), deny adding a
  // 20-cell DependenceGroup.
  tight.epistemic.cells = 390;
  GroupHost b;
  b.start(kProgram, tight);
  b.bind(kP1);
  b.observe(kP1, "k", 1.0);
  const auto used = *b.ex().epistemicCells(b.pid);
  const auto tokB = b.grantAll();
  ASSERT_GT(used + reserve + 20,
            static_cast<std::size_t>(tight.epistemic.cells));
  const auto denied = b.admit(tokB, {{"g1", 0.2, {kP1}}});
  EXPECT_EQ(denied.kind, IngestOutcome::Kind::Refused);
  EXPECT_EQ(denied.code, kTurnResultEpistemicBudget);
  EXPECT_EQ(b.groupEpoch(), 0);
}

TEST(VagentEpistemicGroups, WalkCostConsumesTurnFuel) {
  // Tight instruction limit refuses walk-heavy group admission with
  // TurnExhausted while leaving group_epoch unchanged.
  GroupHost h;
  h.start(kProgram, {}, 250);
  h.bind(kP1);
  h.bind(kP2);
  const auto tok = h.grantAll();
  const auto out = h.admit(tok, {{"g1", 0.2, {kP1}}, {"g2", 0.4, {kP2}}});
  EXPECT_EQ(out.kind, IngestOutcome::Kind::Refused);
  EXPECT_EQ(out.code, kTurnResultTurnExhausted);
  EXPECT_EQ(h.groupEpoch(), 0);
}

TEST(VagentEpistemicGroups, ResumeAndUpgradeParityWithin32KiBScratchCap) {
  GroupHost a, b;
  a.start();
  a.bind(kP1);
  a.bind(kP2);
  a.bind(kP3);
  a.observe(kP1, "k", 1.0);
  a.observe(kP2, "k", 2.0);
  a.observe(kP3, "k", 3.0);

  const auto tok = a.grantAll();
  ASSERT_EQ(a.admit(tok, {{"g-a", 0.3, {kP1, kP3}}, {"g-b", 0.7, {kP2}}}).kind,
            IngestOutcome::Kind::Committed);

  const auto srcDigest = epistemicStateDigest(a.arena(), a.agent(), a.owned(),
                                              DigestMode::ModuloClock);
  const auto srcCells  = *a.ex().epistemicCells(a.pid);
  const auto savedCkpt = a.ex().checkpoint(a.pid);
  ASSERT_TRUE(savedCkpt);

  // Resume on B.
  auto progB = CompiledProgram::fromSource(kProgram);
  ASSERT_TRUE(progB) << progB.error();
  b.host.emplace(std::move(*progB));
  const auto resumedPid = b.ex().resume(*savedCkpt);
  ASSERT_TRUE(resumedPid) << toString(resumedPid.error());
  b.pid = *resumedPid;
  b.host->pump();

  EXPECT_EQ(b.groupEpoch(), 1);
  EXPECT_EQ(*b.ex().epistemicCells(b.pid), srcCells);
  EXPECT_EQ(epistemicStateDigest(b.arena(), b.agent(), b.owned(),
                                 DigestMode::ModuloClock),
            srcDigest);

  const auto checkGroups = [&](GroupHost &side) {
    const auto gs = side.groupCells();
    ASSERT_EQ(gs.size(), 2U);
    const auto rho0 = side.arena().asDouble(
        *fieldValue(side.arena(), side.vd(), gs[0], kGroupRho));
    const auto rho1 = side.arena().asDouble(
        *fieldValue(side.arena(), side.vd(), gs[1], kGroupRho));
    ASSERT_TRUE(rho0 && rho1);
    EXPECT_EQ(std::bit_cast<std::uint64_t>(*rho0),
              std::bit_cast<std::uint64_t>(0.3));
    EXPECT_EQ(std::bit_cast<std::uint64_t>(*rho1),
              std::bit_cast<std::uint64_t>(0.7));
    const auto res = side.resolve({kP1, kP2, kP3});
    EXPECT_FALSE(res.collapsed);
    ASSERT_EQ(res.groups.size(), 2U);
    EXPECT_EQ(res.groups[0].members, (std::vector<std::string>{kP1, kP3}));
    EXPECT_EQ(res.groups[1].members, (std::vector<std::string>{kP2}));
  };
  checkGroups(b);

  // In-place Schema upgrade on A within the 32 KiB scratch cap, which counts
  // from what a new worker's library already holds.
  const auto cap = zigzag::vortex::WorkerContext{}.arena.scratchBytes() +
                   std::size_t{32} * 1024;
  auto progUp = CompiledProgram::fromSource(std::string(kProgram) + "\n");
  ASSERT_TRUE(progUp) << progUp.error();
  auto held = a.host->retainProgram(std::move(*progUp));
  ASSERT_TRUE(held);

  std::optional<TranslationReport> report;
  a.ex().setOwnedStateTranslator(
      [&report](const TranslationPlan &plan, const ApplyRequest &request) {
        auto done = applyTranslation(plan, request);
        if (done) report = *done;
        return done;
      });
  const auto upgraded = a.host->upgrade(a.pid, held);
  ASSERT_TRUE(upgraded) << toString(upgraded.error());
  ASSERT_TRUE(report);
  EXPECT_LE(a.arena().scratchBytes(), cap);
  EXPECT_EQ(*a.ex().epistemicCells(a.pid), srcCells);
  EXPECT_EQ(epistemicStateDigest(a.arena(), a.agent(), a.owned(),
                                 DigestMode::ModuloClock),
            srcDigest);
  checkGroups(a);

  // In-place Schema upgrade on B after resume as well.
  auto progUpB = CompiledProgram::fromSource(std::string(kProgram) + "\n\n");
  ASSERT_TRUE(progUpB) << progUpB.error();
  auto heldB = b.host->retainProgram(std::move(*progUpB));
  ASSERT_TRUE(heldB);
  const auto upgradedB = b.host->upgrade(b.pid, heldB);
  ASSERT_TRUE(upgradedB) << toString(upgradedB.error());
  EXPECT_LE(b.arena().scratchBytes(), cap);
  EXPECT_EQ(*b.ex().epistemicCells(b.pid), srcCells);
  EXPECT_EQ(epistemicStateDigest(b.arena(), b.agent(), b.owned(),
                                 DigestMode::ModuloClock),
            srcDigest);
  checkGroups(b);
}

TEST(VagentEpistemicGroups,
     GrantRefusalsAndExpectEpochMismatchLeaveZeroArenaWrites) {
  GroupHost h;
  h.start();
  h.bind(kP1);
  h.bind(kP2);
  h.bind(kP1, "other");
  h.observe(kP1, "k", 1.0);

  const auto expectNoEpistemicWrites = [&](bool checkTotalSlots, auto &&fn) {
    const auto cellsBefore  = *h.ex().epistemicCells(h.pid);
    const auto slotsBefore  = h.arena().cellCount();
    const auto svBefore     = h.stateVersion();
    const auto epochBefore  = h.groupEpoch();
    const auto groupsBefore = h.groupCells().size();
    const auto digestBefore = epistemicStateDigest(
        h.arena(), h.agent(), h.owned(), DigestMode::ModuloClock);
    fn();
    EXPECT_EQ(*h.ex().epistemicCells(h.pid), cellsBefore);
    if (checkTotalSlots) EXPECT_EQ(h.arena().cellCount(), slotsBefore);
    EXPECT_EQ(h.stateVersion(), svBefore);
    EXPECT_EQ(h.groupEpoch(), epochBefore);
    EXPECT_EQ(h.groupCells().size(), groupsBefore);
    EXPECT_EQ(epistemicStateDigest(h.arena(), h.agent(), h.owned(),
                                   DigestMode::ModuloClock),
              digestBefore);
  };

  // Revoked grant leaves 0 arena writes.
  const auto revokedTok = h.grantAll("g-revoked", {"at"}, 4);
  ASSERT_TRUE(h.ex().revokeDependenceGrant(h.pid, "g-revoked"));
  expectNoEpistemicWrites(true, [&] {
    const auto r = h.ex().admitDependenceGroups(
        h.pid, {revokedTok, "at", "", {{"g1", 0.3, {kP1}}}, std::nullopt});
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error(), EpistemicRefusal::UnauthorizedDependenceAdmission);
  });

  // Predicate-scoped grant mismatch leaves 0 arena writes.
  const auto atTok    = h.grantAll("g-at-only", {"at"}, 4);
  const auto otherTok = h.grantAll("g-other-only", {"other"}, 4);
  expectNoEpistemicWrites(true, [&] {
    const auto r1 = h.ex().admitDependenceGroups(
        h.pid, {atTok, "other", "", {{"g1", 0.3, {kP1}}}, std::nullopt});
    ASSERT_FALSE(r1);
    EXPECT_EQ(r1.error(), EpistemicRefusal::UnauthorizedDependenceAdmission);
    const auto r2 = h.ex().admitDependenceGroups(
        h.pid, {otherTok, "at", "", {{"g1", 0.3, {kP1}}}, std::nullopt});
    ASSERT_FALSE(r2);
    EXPECT_EQ(r2.error(), EpistemicRefusal::UnauthorizedDependenceAdmission);
  });

  // expect_epoch mismatch at epoch 0 leaves 0 epistemic arena writes.
  expectNoEpistemicWrites(false, [&] {
    const auto out = h.admit(atTok, {{"g1", 0.3, {kP1}}}, 1);
    EXPECT_EQ(out.kind, IngestOutcome::Kind::Refused);
    EXPECT_EQ(out.code, kTurnResultInvalidDependencePartition);
  });

  // Admit epoch 1, then stale (0) and ahead (2) expect_epoch leave 0 writes
  // (and 0 additional stat cells once `refused.InvalidDependencePartition`
  // already exists).
  ASSERT_EQ(h.admit(atTok, {{"g1", 0.3, {kP1}}}, 0).kind,
            IngestOutcome::Kind::Committed);
  ASSERT_EQ(h.groupEpoch(), 1);
  expectNoEpistemicWrites(true, [&] {
    const auto stale = h.admit(atTok, {{"g2", 0.5, {kP2}}}, 0);
    EXPECT_EQ(stale.kind, IngestOutcome::Kind::Refused);
    EXPECT_EQ(stale.code, kTurnResultInvalidDependencePartition);
    const auto ahead = h.admit(atTok, {{"g2", 0.5, {kP2}}}, 2);
    EXPECT_EQ(ahead.kind, IngestOutcome::Kind::Refused);
    EXPECT_EQ(ahead.code, kTurnResultInvalidDependencePartition);
  });

  // Expired grant leaves 0 arena writes.
  const auto expTok =
      h.ex().grantDependence(h.pid, {"g-expired",
                                     *HealthIssuer::fromPrincipal(kIssuer),
                                     {"at"},
                                     std::chrono::seconds(10),
                                     4});
  ASSERT_TRUE(expTok);
  h.ex().advanceSimulatedTime(std::chrono::seconds(11));
  expectNoEpistemicWrites(true, [&] {
    const auto r = h.ex().admitDependenceGroups(
        h.pid, {*expTok, "at", "", {{"g1", 0.3, {kP1}}}, std::nullopt});
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error(), EpistemicRefusal::UnauthorizedDependenceAdmission);
  });
}

TEST(VagentEpistemicGroups, TranslatorRejectsCorruptedDependenceGroups) {
  auto intoProg = CompiledProgram::fromSource(kProgram);
  ASSERT_TRUE(intoProg);
  const auto schema = intoProg->upgradeSchema();

  const auto checkRejected = [&](auto &&corrupt,
                                 std::string_view expectedSubject) {
    GroupHost h;
    h.start();
    h.bind(kP1);
    h.bind(kP2);
    const auto tok = h.grantAll();
    ASSERT_EQ(h.admit(tok, {{"g-a", 0.2, {kP1}}, {"g-b", 0.4, {kP2}}}).kind,
              IngestOutcome::Kind::Committed);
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

  // rho out of [0, 1] and NaN.
  for (const double badRho :
       {-0.01, 1.01, std::numeric_limits<double>::quiet_NaN(),
        std::numeric_limits<double>::infinity()}) {
    checkRejected(
        [badRho](GroupHost &h) {
          const auto gs = h.groupCells();
          ASSERT_EQ(gs.size(), 2U);
          const auto rhoCell = fieldValue(h.arena(), h.vd(), gs[0], kGroupRho);
          ASSERT_TRUE(rhoCell);
          zigzag::expectWritten(
              h.arena().setValueBits(*rhoCell, xanadu::ValueKind::Double,
                                     std::bit_cast<std::uint64_t>(badRho)));
        },
        kGroupRho);
  }

  // Mismatched group.epoch vs master.group_epoch.
  for (const std::int64_t badEpoch : {std::int64_t{0}, std::int64_t{2}}) {
    checkRejected(
        [badEpoch](GroupHost &h) {
          const auto gs = h.groupCells();
          ASSERT_EQ(gs.size(), 2U);
          const auto epCell = fieldValue(h.arena(), h.vd(), gs[1], kGroupEpoch);
          ASSERT_TRUE(epCell);
          zigzag::expectWritten(
              h.arena().setValueBits(*epCell, xanadu::ValueKind::Int64,
                                     std::bit_cast<std::uint64_t>(badEpoch)));
        },
        kGroupEpoch);
  }

  // Mismatched group.domain vs master.domain.
  checkRejected(
      [](GroupHost &h) {
        const auto gs = h.groupCells();
        ASSERT_EQ(gs.size(), 2U);
        const auto domCell = fieldValue(h.arena(), h.vd(), gs[0], kGroupDomain);
        ASSERT_TRUE(domCell);
        zigzag::expectWritten(h.arena().setContent(
            *domCell, std::array{h.arena().intern("other")}));
        zigzag::expectWritten(
            h.arena().setValueBits(*domCell, xanadu::ValueKind::None, 0));
      },
      kGroupDomain);

  // Duplicate member across groups (clone occurrence of kP1 in g-b's members).
  checkRejected(
      [](GroupHost &h) {
        const auto gs = h.groupCells();
        ASSERT_EQ(gs.size(), 2U);
        const auto dup = h.arena().makeCell(kP1);
        auto cloneTail = *h.profile(kP1);
        while (const auto next =
                   h.arena().linked(cloneTail, h.ctx().core.dims().clone))
          cloneTail = *next;
        zigzag::expectWritten(h.arena().link(
            cloneTail, h.ctx().core.dims().clone, DimVector::POS, dup));
        const auto memHead =
            fieldValue(h.arena(), h.vd(), gs[1], kGroupMembers);
        ASSERT_TRUE(memHead);
        const auto m0 = h.arena().linked(*memHead, h.vd().grab);
        ASSERT_TRUE(m0);
        zigzag::expectWritten(
            h.arena().link(*m0, h.vd().step, DimVector::POS, dup));
      },
      kGroupMembers);

  // Unsorted group_id order across DependenceGroup records (`M3-ML-4`).
  checkRejected(
      [](GroupHost &h) {
        const auto gs = h.groupCells();
        ASSERT_EQ(gs.size(), 2U);
        const auto id0 = fieldValue(h.arena(), h.vd(), gs[0], kGroupId);
        const auto id1 = fieldValue(h.arena(), h.vd(), gs[1], kGroupId);
        ASSERT_TRUE(id0 && id1);
        zigzag::expectWritten(
            h.arena().setContent(*id0, std::array{h.arena().intern("g-b")}));
        zigzag::expectWritten(
            h.arena().setValueBits(*id0, xanadu::ValueKind::None, 0));
        zigzag::expectWritten(
            h.arena().setContent(*id1, std::array{h.arena().intern("g-a")}));
        zigzag::expectWritten(
            h.arena().setValueBits(*id1, xanadu::ValueKind::None, 0));
      },
      kGroupId);
}

} // namespace
