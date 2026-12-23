/**
 * @file agent_executor_groups.cpp
 * @brief Host-side dependence-group grant management, F14 self-certification
 *        enforcement, partition validation, `admitCells` admission, and
 *        diagnostic `rtResolveCandidateGroups_` dispatch (`P19 I4-4`).
 */
#include "common/xanadu/vagent/runtime/agent_executor_internal.hpp"
#include "common/xanadu/vagent/runtime/epistemic_abi_groups.hpp"
#include "common/xanadu/vagent/runtime/epistemic_abi_policy.hpp"
#include "common/xanadu/vagent/runtime/program.hpp"
#include "common/xanadu/zigzag/cell_views.hpp"

#include <algorithm>
#include <cmath>
#include <openssl/crypto.h>
#include <set>
#include <utility>

namespace xanadu::vagent::runtime {

namespace {

constexpr std::string_view kFailCyc  = "cycles";
constexpr std::string_view kFailFuel = "fuel";

bool isPrincipalToken(std::string_view principal) {
  return principal.size() == 64 && std::ranges::all_of(principal, [](char c) {
           return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
         });
}

template <class TimePoint>
TimePoint saturatingAdd(TimePoint at, typename TimePoint::duration by) {
  using Duration = typename TimePoint::duration;
  if (by > Duration::zero() && at > TimePoint::max() - by)
    return TimePoint::max();
  if (by < Duration::zero() && at < TimePoint::min() - by)
    return TimePoint::min();
  return at + by;
}

} // namespace

std::expected<HealthGrantToken, EpistemicRefusal>
AgentExecutor::grantDependence(const identity::ActorPid &target,
                               const EpistemicDependenceGrant &grant) {
  if (!isValidHealthGrantId(grant.id))
    return std::unexpected(EpistemicRefusal::InvalidHealthGrant);
  if (grant.predicates.empty() ||
      grant.predicates.size() >
          static_cast<std::size_t>(settings_.epistemic.maxSources))
    return std::unexpected(EpistemicRefusal::InvalidHealthGrant);
  std::set<std::string> uniquePreds;
  for (const auto &pred : grant.predicates) {
    if (pred.empty() || !uniquePreds.insert(pred).second)
      return std::unexpected(EpistemicRefusal::InvalidHealthGrant);
  }
  if (grant.lifetime <= std::chrono::steady_clock::duration::zero() ||
      grant.lifetime > maxHealthGrantLifetime())
    return std::unexpected(EpistemicRefusal::InvalidHealthGrant);
  if (grant.maxActions == 0 || grant.maxActions > maxHealthGrantActions())
    return std::unexpected(EpistemicRefusal::InvalidHealthGrant);

  const auto pid = pidKey(target);
  if (!states_.contains(pid) && !runtime_.localCursor(target))
    return std::unexpected(EpistemicRefusal::UnknownActor);

  const std::lock_guard lock(ingress_->mutex);
  auto &actorGrants = ingress_->dependenceGrants[pid];
  const auto now    = steadyNow();
  std::erase_if(actorGrants, [&](const StoredDependenceGrant &g) {
    return g.revoked || now > g.expiresAt;
  });
  for (const auto &g : actorGrants) {
    if (g.id == grant.id)
      return std::unexpected(EpistemicRefusal::InvalidHealthGrant);
  }
  if (actorGrants.size() >= maxHealthGrants())
    return std::unexpected(EpistemicRefusal::InvalidHealthGrant);

  // F14: Self-certification checks against bound principals and existing
  // `d.trust` profiles.
  for (const auto &[key, _] : ingress_->bindings) {
    if (std::get<1>(key) == grant.issuer.asString())
      return std::unexpected(EpistemicRefusal::SelfCertification);
  }
  for (const auto &[actorKey, statePtr] : states_) {
    (void)actorKey;
    if (statePtr && statePtr->context && statePtr->prepared) {
      const auto &arena = statePtr->context->arena;
      for (const auto prof : zigzag::rankAfter(arena, statePtr->agent.agentCell,
                                               statePtr->dims.trust)) {
        if (arena.textOf(prof) == grant.issuer.asString())
          return std::unexpected(EpistemicRefusal::SelfCertification);
      }
    }
  }

  auto token = HealthGrantToken::generate();
  if (!token) return std::unexpected(EpistemicRefusal::EntropyUnavailable);

  StoredDependenceGrant stored;
  stored.id               = grant.id;
  stored.issuer           = grant.issuer;
  stored.predicates       = grant.predicates;
  stored.expiresAt        = saturatingAdd(steadyNow(), grant.lifetime);
  stored.maxActions       = grant.maxActions;
  stored.remainingActions = grant.maxActions;
  stored.tokenDigest      = token->digest();
  stored.revoked          = false;
  actorGrants.push_back(std::move(stored));
  return *token;
}

std::expected<std::size_t, EpistemicRefusal>
AgentExecutor::revokeDependenceGrant(const identity::ActorPid &target,
                                     std::string_view id) {
  const auto pid = pidKey(target);
  if (!states_.contains(pid) && !runtime_.localCursor(target))
    return std::unexpected(EpistemicRefusal::UnknownActor);

  const std::lock_guard lock(ingress_->mutex);
  auto &actorGrants = ingress_->dependenceGrants[pid];
  auto it =
      std::ranges::find_if(actorGrants, [&](const StoredDependenceGrant &g) {
        return g.id == id && !g.revoked;
      });
  if (it == actorGrants.end())
    return std::unexpected(EpistemicRefusal::UnknownGrant);
  it->revoked = true;
  return 0;
}

std::expected<HealthReceipt, EpistemicRefusal>
AgentExecutor::admitDependenceGroups(
    const identity::ActorPid &target,
    const DependenceAdmissionRequest &request) {
  const auto pid = pidKey(target);
  if (!states_.contains(pid) && !runtime_.localCursor(target))
    return std::unexpected(EpistemicRefusal::UnknownActor);

  const AgentProgram *program = &program_;
  if (const auto found = states_.find(pid);
      found != states_.end() && found->second->program)
    program = found->second->program.get();
  const auto *compiled = dynamic_cast<const CompiledProgram *>(program);
  if (compiled == nullptr)
    return std::unexpected(EpistemicRefusal::NotArbitrated);
  const auto predIt = compiled->checked().predicates.find(request.predicate);
  if (predIt == compiled->checked().predicates.end() || !predIt->second.policy)
    return std::unexpected(EpistemicRefusal::NotArbitrated);

  const auto tokenDigest = request.token.digest();
  const auto now         = steadyNow();
  const std::string domain =
      request.domain.empty() ? request.predicate : request.domain;

  const std::lock_guard lock(ingress_->mutex);
  if (admissionClosedLocked(target))
    return std::unexpected(EpistemicRefusal::AdmissionClosed);

  const StoredDependenceGrant *matchedGrant = nullptr;
  if (const auto it = ingress_->dependenceGrants.find(pid);
      it != ingress_->dependenceGrants.end()) {
    for (const auto &g : it->second) {
      if (!g.revoked &&
          CRYPTO_memcmp(g.tokenDigest.data(), tokenDigest.data(), 32) == 0 &&
          now <= g.expiresAt && g.remainingActions > 0) {
        matchedGrant = &g;
        break;
      }
    }
  }
  if (!matchedGrant || !matchedGrant->issuer)
    return std::unexpected(EpistemicRefusal::UnauthorizedDependenceAdmission);
  if (std::ranges::find(matchedGrant->predicates, request.predicate) ==
      matchedGrant->predicates.end())
    return std::unexpected(EpistemicRefusal::UnauthorizedDependenceAdmission);

  // Re-check F14 in case the issuer was bound after grant creation.
  const auto &issuerStr = matchedGrant->issuer->asString();
  for (const auto &[key, _] : ingress_->bindings) {
    if (std::get<1>(key) == issuerStr)
      return std::unexpected(EpistemicRefusal::UnauthorizedDependenceAdmission);
  }
  for (const auto &[actorKey, statePtr] : states_) {
    (void)actorKey;
    if (statePtr && statePtr->context && statePtr->prepared) {
      const auto &arena = statePtr->context->arena;
      for (const auto prof : zigzag::rankAfter(arena, statePtr->agent.agentCell,
                                               statePtr->dims.trust)) {
        if (arena.textOf(prof) == issuerStr)
          return std::unexpected(
              EpistemicRefusal::UnauthorizedDependenceAdmission);
      }
    }
  }

  // Validate disjoint non-empty partition & domain.
  if (domain != request.predicate || request.groups.empty())
    return std::unexpected(EpistemicRefusal::InvalidDependencePartition);

  std::set<std::string> seenIds;
  std::set<std::string> seenMembers;
  for (const auto &g : request.groups) {
    if (g.groupId.empty() || !seenIds.insert(g.groupId).second)
      return std::unexpected(EpistemicRefusal::InvalidDependencePartition);
    if (!std::isfinite(g.rho) || g.rho < 0.0 || g.rho > 1.0)
      return std::unexpected(EpistemicRefusal::InvalidDependencePartition);
    if (g.members.empty())
      return std::unexpected(EpistemicRefusal::InvalidDependencePartition);
    for (const auto &m : g.members) {
      if (!isPrincipalToken(m) || !seenMembers.insert(m).second)
        return std::unexpected(EpistemicRefusal::InvalidDependencePartition);
      if (m == issuerStr)
        return std::unexpected(
            EpistemicRefusal::UnauthorizedDependenceAdmission);
      const auto bindIt = ingress_->bindings.find({pid, m, request.predicate});
      if (bindIt == ingress_->bindings.end() || now > bindIt->second.expiresAt)
        return std::unexpected(EpistemicRefusal::InvalidDependencePartition);
    }
  }

  HealthReceipt receipt{ingress_->clockInstance, nextHealthCounter_++};
  ingress_->dependenceOutcomes.emplace(receipt.counter, IngestOutcome{});
  while (ingress_->dependenceOutcomes.size() > 1024)
    ingress_->dependenceOutcomes.erase(ingress_->dependenceOutcomes.begin());

  QueuedGroups qg;
  qg.receipt     = receipt;
  qg.tokenDigest = tokenDigest;
  qg.grantId     = matchedGrant->id;
  qg.auditGrant = matchedGrant->id + "@" + ingress_->clockInstance.substr(0, 8);
  qg.issuer     = matchedGrant->issuer;
  qg.auditSeq   = ++ingress_->dependenceAuditSeq[pid];
  if (ingress_->wallSynchronised) {
    qg.auditWall = toSeconds(wallNow().time_since_epoch());
  }
  qg.predicate        = request.predicate;
  qg.domain           = domain;
  qg.groups           = request.groups;
  qg.expectGroupEpoch = request.expectGroupEpoch;
  std::ranges::sort(qg.groups, [](const auto &a, const auto &b) {
    return a.groupId < b.groupId;
  });

  PostBox::Item item;
  item.pid    = target;
  item.groups = std::move(qg);
  posts_->pushControl(std::move(item));
  return receipt;
}

std::optional<IngestOutcome>
AgentExecutor::dependenceOutcome(const identity::ActorPid &target,
                                 const HealthReceipt &receipt) const {
  (void)target;
  if (receipt.instance != ingress_->clockInstance) return std::nullopt;
  const std::lock_guard lock(ingress_->mutex);
  const auto it = ingress_->dependenceOutcomes.find(receipt.counter);
  if (it == ingress_->dependenceOutcomes.end() || it->second == IngestOutcome{})
    return std::nullopt;
  return it->second;
}

void AgentExecutor::finishGroups(const identity::ActorPid &target,
                                 const QueuedGroups &groups,
                                 std::string_view code) {
  (void)target;
  IngestOutcome outcome;
  if (code == kTurnResultCommitted) {
    outcome.kind = IngestOutcome::Kind::Committed;
  } else {
    outcome.kind         = IngestOutcome::Kind::Refused;
    outcome.code         = std::string(code);
    outcome.outcomeClass = outcomeClassOf(code);
  }
  const std::lock_guard lock(ingress_->mutex);
  ingress_->dependenceOutcomes.insert_or_assign(groups.receipt.counter,
                                                std::move(outcome));
}

AgentExecutor::TurnOutcome
AgentExecutor::deliverGroups(State &state, zigzag::CellRef cursor,
                             const zigzag::vortex::mesh::ActorGrant &grant,
                             zigzag::vortex::WorkerContext &context,
                             const QueuedGroups &groups) {
  const auto pid = pidKey(state.pid);
  const auto now = steadyNow();
  WireRecord boundIncs;
  bool selfCert = false;
  {
    const std::lock_guard lock(ingress_->mutex);
    StoredDependenceGrant *matched = nullptr;
    if (const auto it = ingress_->dependenceGrants.find(pid);
        it != ingress_->dependenceGrants.end()) {
      for (auto &g : it->second) {
        if (!g.revoked &&
            CRYPTO_memcmp(g.tokenDigest.data(), groups.tokenDigest.data(),
                          32) == 0 &&
            now <= g.expiresAt && g.remainingActions > 0 &&
            std::ranges::find(g.predicates, groups.predicate) !=
                g.predicates.end()) {
          matched = &g;
          break;
        }
      }
    }
    selfCert = !matched || !matched->issuer;
    if (!selfCert) {
      const auto &issuerStr = matched->issuer->asString();
      for (const auto &[key, _] : ingress_->bindings) {
        if (std::get<1>(key) == issuerStr) {
          selfCert = true;
          break;
        }
      }
      if (!selfCert) {
        for (const auto &[actorKey, statePtr] : states_) {
          (void)actorKey;
          if (statePtr && statePtr->context && statePtr->prepared) {
            const auto &arena = statePtr->context->arena;
            for (const auto prof : zigzag::rankAfter(
                     arena, statePtr->agent.agentCell, statePtr->dims.trust)) {
              if (arena.textOf(prof) == issuerStr) {
                selfCert = true;
                break;
              }
            }
            if (selfCert) break;
          }
        }
      }
    }
    if (!selfCert) {
      matched->remainingActions--;

      for (const auto &g : groups.groups) {
        for (const auto &m : g.members) {
          if (const auto bIt =
                  ingress_->bindings.find({pid, m, groups.predicate});
              bIt != ingress_->bindings.end() && now <= bIt->second.expiresAt) {
            boundIncs.set(m, WireValue::integer(static_cast<std::int64_t>(
                                 bIt->second.incarnation)));
          }
        }
      }
    }
  }
  if (selfCert) {
    finishGroups(state.pid, groups, kTurnResultUnauthorizedDependenceAdmission);
    TurnOutcome refused;
    refused.result = std::string(kTurnResultUnauthorizedDependenceAdmission);
    return refused;
  }

  if (context.arena.cellCount() >=
      settings_.epistemic.arenaSlots + settings_.epistemic.slotReserve()) {
    finishGroups(state.pid, groups, kTurnResultArenaExhausted);
    TurnOutcome exhausted;
    exhausted.result = std::string(kTurnResultArenaExhausted);
    return exhausted;
  }

  // Host cell-ceiling admission (`ARCH-4`): count delta of replacing groups.
  std::size_t oldGroupCells = 0;
  for (const auto pred : zigzag::rankAfter(context.arena, state.agent.agentCell,
                                           state.dims.belief)) {
    if (context.arena.textOf(pred) != groups.predicate) continue;
    if (const auto master = context.arena.linked(pred, state.dims.epistemic)) {
      if (const auto gHead =
              fieldValue(context.arena, state.vd, *master, kPolicyGroups)) {
        if (const auto first = context.arena.linked(*gHead, state.vd.grab)) {
          auto walkGroup = [&](zigzag::CellRef gCell) {
            const auto fields = fieldsOf(context.arena, state.vd, gCell);
            oldGroupCells += 1 + fields.size() * 2;
            if (const auto mem =
                    fieldValue(context.arena, state.vd, gCell, kGroupMembers)) {
              if (const auto m0 = context.arena.linked(*mem, state.vd.grab)) {
                ++oldGroupCells;
                for (const auto m :
                     zigzag::rankAfter(context.arena, *m0, state.vd.step)) {
                  (void)m;
                  ++oldGroupCells;
                }
              }
            }
          };
          walkGroup(*first);
          for (const auto gCell :
               zigzag::rankAfter(context.arena, *first, state.vd.step))
            walkGroup(gCell);
        }
      }
    }
    break;
  }

  std::set<std::string> existingProfiles;
  for (const auto prof : zigzag::rankAfter(context.arena, state.agent.agentCell,
                                           state.dims.trust))
    existingProfiles.insert(context.arena.textOf(prof));

  const auto &ep = settings_.epistemic;
  const std::size_t newProfileReserve =
      kProfileBaseCells + static_cast<std::size_t>(healthBound(
                              ep.healthReasons, ep.healthDeviceReasons,
                              ep.healthEvidenceReasons, ep.healthActions));

  std::size_t newGroupCells   = 0;
  std::size_t newProfileCells = 0;
  const std::size_t perGroup =
      static_cast<std::size_t>(kGroupBaseCells) + (groups.auditWall ? 2 : 0);
  for (const auto &g : groups.groups) {
    newGroupCells += perGroup + g.members.size();
    for (const auto &m : g.members) {
      if (!existingProfiles.contains(m)) newProfileCells += newProfileReserve;
    }
  }
  const std::size_t groupDelta =
      newGroupCells > oldGroupCells ? newGroupCells - oldGroupCells : 0;
  const std::size_t netDelta = groupDelta + newProfileCells;

  if (auto denied = admitCells(state, false, netDelta)) {
    finishGroups(state.pid, groups, *denied);
    TurnOutcome refused;
    refused.result = std::move(*denied);
    return refused;
  }

  WireList groupList;
  groupList.reserve(groups.groups.size());
  for (const auto &g : groups.groups) {
    WireRecord gr;
    gr.set(std::string(kGroupTurnGroupId), WireValue::text(g.groupId));
    gr.set(std::string(kGroupTurnRho), WireValue::real(g.rho));
    WireList mems;
    mems.reserve(g.members.size());
    for (const auto &m : g.members) mems.push_back(WireValue::text(m));
    gr.set(std::string(kGroupTurnMembers), WireValue::list(std::move(mems)));
    groupList.push_back(WireValue::record(std::move(gr)));
  }

  WireRecord rec;
  rec.set(std::string(kGroupTurnPredicate), WireValue::text(groups.predicate));
  rec.set(std::string(kGroupTurnDomain), WireValue::text(groups.domain));
  rec.set(std::string(kGroupTurnGroups), WireValue::list(std::move(groupList)));
  rec.set(std::string(kGroupTurnAuditIssuer),
          WireValue::text(groups.issuer ? groups.issuer->asString() : ""));
  rec.set(std::string(kGroupTurnAuditGrant),
          WireValue::text(groups.auditGrant));
  rec.set(std::string(kGroupTurnAuditSeq),
          WireValue::integer(static_cast<std::int64_t>(groups.auditSeq)));
  if (groups.auditWall) {
    rec.set(std::string(kGroupTurnAuditWall),
            WireValue::real(*groups.auditWall));
  }
  if (groups.expectGroupEpoch) {
    rec.set(std::string(kGroupTurnExpectEpoch),
            WireValue::integer(
                static_cast<std::int64_t>(*groups.expectGroupEpoch)));
  }
  rec.set(std::string(kGroupTurnMaxSources),
          WireValue::integer(
              static_cast<std::int64_t>(settings_.epistemic.maxSources)));
  rec.set(std::string(kGroupTurnBoundIncarnations),
          WireValue::record(std::move(boundIncs)));

  TurnSpec spec;
  spec.entry = state.agent.groupEntry;
  spec.turnFields.set(std::string(kTurnGroups),
                      WireValue::record(std::move(rec)));
  spec.admit = [this, &state]() { return admitCells(state, false); };

  auto outcome    = runTurn(state, cursor, grant, context, spec);
  const auto code = outcome.result.value_or(
      outcome.cause == kFailCyc || outcome.cause == kFailFuel
          ? std::string(kTurnResultTurnExhausted)
          : std::string(kTurnResultIngestionFault));
  finishGroups(state.pid, groups, code);
  return outcome;
}

std::optional<std::uint64_t>
AgentExecutor::requestGroupResolve(const identity::ActorPid &target,
                                   std::string_view predicate,
                                   std::vector<std::string> sources) {
  const auto pid = pidKey(target);
  if (!states_.contains(pid) && !runtime_.localCursor(target))
    return std::nullopt;
  const std::lock_guard lock(ingress_->mutex);
  if (admissionClosedLocked(target)) return std::nullopt;
  const auto id = ingress_->nextGroupResolveId++;
  ingress_->groupResolves.emplace(
      id, Ingress::GroupResolveSlot{std::unexpected(std::string("Pending"))});
  while (ingress_->groupResolves.size() > 256)
    ingress_->groupResolves.erase(ingress_->groupResolves.begin());

  PostBox::Item item;
  item.pid = target;
  item.groupResolve =
      QueuedGroupResolve{id, std::string(predicate), std::move(sources)};
  posts_->pushControl(std::move(item));
  return id;
}

std::optional<std::expected<DependenceResolution, std::string>>
AgentExecutor::groupResolveResult(std::uint64_t request) const {
  const std::lock_guard lock(ingress_->mutex);
  const auto found = ingress_->groupResolves.find(request);
  if (found == ingress_->groupResolves.end()) return std::nullopt;
  const auto &result = found->second.result;
  if (!result && result.error() == "Pending") return std::nullopt;
  return result;
}

void AgentExecutor::finishGroupResolve(
    const identity::ActorPid &target, std::uint64_t id,
    std::expected<DependenceResolution, std::string> result) {
  (void)target;
  const std::lock_guard lock(ingress_->mutex);
  ingress_->groupResolves.insert_or_assign(
      id, Ingress::GroupResolveSlot{std::move(result)});
}

AgentExecutor::TurnOutcome AgentExecutor::deliverGroupResolve(
    State &state, zigzag::CellRef cursor,
    const zigzag::vortex::mesh::ActorGrant &grant,
    zigzag::vortex::WorkerContext &context, const QueuedGroupResolve &resolve) {
  WireList srcList;
  srcList.reserve(resolve.sources.size());
  for (const auto &s : resolve.sources) srcList.push_back(WireValue::text(s));

  WireRecord rec;
  rec.set(std::string(kGroupResolvePredicate),
          WireValue::text(resolve.predicate));
  rec.set(std::string(kGroupResolveSources),
          WireValue::list(std::move(srcList)));

  std::optional<DependenceResolution> parsed;
  TurnSpec spec;
  spec.entry    = state.agent.groupEntry;
  spec.readOnly = true;
  spec.turnFields.set(std::string(kTurnGroupResolve),
                      WireValue::record(std::move(rec)));
  spec.inspect = [&parsed](const WireValue &turn) {
    const auto *root  = std::get_if<WireRecord>(&turn.data);
    const auto *asked = root ? root->find(kTurnGroupResolve) : nullptr;
    const auto *fields =
        asked ? std::get_if<WireRecord>(&asked->data) : nullptr;
    if (!fields) return;
    const auto *colV  = fields->find(kGroupResolveCollapsed);
    const auto *grpsV = fields->find(kGroupResolveGroups);
    const auto *colB  = colV ? std::get_if<bool>(&colV->data) : nullptr;
    const auto *grpsL = grpsV ? std::get_if<WireList>(&grpsV->data) : nullptr;
    if (!colB || !grpsL) return;
    DependenceResolution out;
    out.collapsed = *colB;
    for (const auto &elem : *grpsL) {
      const auto *gRec = std::get_if<WireRecord>(&elem.data);
      if (!gRec) return;
      const auto *idV  = gRec->find(kGroupId);
      const auto *rhoV = gRec->find(kGroupRho);
      const auto *memV = gRec->find(kGroupMembers);
      const auto *idS  = idV ? std::get_if<std::string>(&idV->data) : nullptr;
      const auto *rhoD = rhoV ? std::get_if<double>(&rhoV->data) : nullptr;
      const auto *memL = memV ? std::get_if<WireList>(&memV->data) : nullptr;
      if (!idS || !rhoD || !memL) return;
      DependenceResolvedGroup g;
      g.groupId = *idS;
      g.rho     = *rhoD;
      for (const auto &m : *memL) {
        if (const auto *ms = std::get_if<std::string>(&m.data))
          g.members.push_back(*ms);
      }
      out.groups.push_back(std::move(g));
    }
    parsed = std::move(out);
  };

  auto outcome = runTurn(state, cursor, grant, context, spec);
  if (parsed && outcome.result == std::optional<std::string>{"NoChange"}) {
    finishGroupResolve(state.pid, resolve.id, std::move(*parsed));
  } else {
    const auto code = outcome.result.value_or(
        outcome.cause == kFailCyc || outcome.cause == kFailFuel
            ? std::string(kTurnResultTurnExhausted)
            : std::string(kTurnResultIngestionFault));
    finishGroupResolve(state.pid, resolve.id, std::unexpected(code));
  }
  return outcome;
}

} // namespace xanadu::vagent::runtime
