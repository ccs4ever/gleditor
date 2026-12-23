/**
 * @file agent_executor_liveness.cpp
 * @brief The host side of liveness (P19 I3-3c1, `i3-3-design.md` 5.1 to 5.4):
 *        the deadline heap's arming, the timer wake that posts one liveness
 *        item per agent, what a fresh heartbeat writes, and the deadlines a
 *        resume re-derives from the rebased stamps.
 *
 * Why C++ and not Vortex (design 11): a deadline is a comparison of the host's
 * steady clock with a wake the embedder drives, and a heartbeat arrives
 * through the adapter's authorization boundary. What the flags mean in the
 * arena is IR (`epistemic_emit_liveness.cpp`); this only decides when to ask
 * for it.
 *
 * Nothing here moves `R` or `N`, adds a reason or changes the displayed
 * state: a flag is read beside the state (design 7).
 */
#include <gleditor/logging.hpp>

#include <algorithm>
#include <cmath>

#include "common/xanadu/vagent/runtime/agent_executor_internal.hpp"
#include "common/xanadu/vagent/runtime/epistemic_abi_liveness.hpp"
#include "common/xanadu/vagent/runtime/program.hpp"
#include "common/xanadu/zigzag/cell_views.hpp"

namespace xanadu::vagent::runtime {

namespace {

constexpr const char *kLog = "vagent.ingress";

LivenessTime timeOf(const double seconds) {
  return LivenessTime(std::chrono::duration_cast<LivenessTime::duration>(
      std::chrono::duration<double>(seconds)));
}

double secondsOf(const LivenessTime t) {
  return std::chrono::duration<double>(t.time_since_epoch()).count();
}

std::string_view kindName(const LivenessDue::Kind kind) {
  switch (kind) {
  case LivenessDue::Kind::Silent:
    return kLivenessKindSilent;
  case LivenessDue::Kind::Stale:
    return kLivenessKindStale;
  case LivenessDue::Kind::Clear:
    return kLivenessKindClear;
  case LivenessDue::Kind::Unfreeze:
    return kLivenessKindUnfreeze;
  }
  return kLivenessKindSilent;
}

/// The arena's liveness view of one profile, read the way `audienceOf` reads
/// the audience: through the cells, with no turn.
struct ArenaLiveness {
  std::optional<double> receive;
  std::optional<std::string> instance;
  bool silent{false};
  bool latched{false};
  bool retired{false};
  std::map<std::string, double> streams;
  std::map<std::string, double> frozenStreams;
};

ArenaLiveness readArena(const zigzag::ArenaManifold &arena, const ValueDims &vd,
                        const zigzag::CellRef profile) {
  ArenaLiveness out;
  const auto real = [&](zigzag::CellRef owner, std::string_view name) {
    const auto cell = fieldValue(arena, vd, owner, name);
    return cell ? arena.asDouble(*cell) : std::nullopt;
  };
  const auto flag = [&](zigzag::CellRef owner, std::string_view name) {
    const auto cell = fieldValue(arena, vd, owner, name);
    return cell && arena.asBool(*cell).value_or(false);
  };
  out.receive = real(profile, kProfileLastReceive);
  if (const auto cell =
          fieldValue(arena, vd, profile, kProfileLivenessInstance))
    out.instance = arena.textOf(*cell);
  out.silent  = flag(profile, kProfileSilent);
  out.latched = flag(profile, kProfileFaulted);
  out.retired = flag(profile, kProfileRetired);
  if (const auto streams = fieldValue(arena, vd, profile, kProfileStreams))
    for (const auto &[name, value] : fieldsOf(arena, vd, *streams))
      if (value) {
        const auto pred = arena.textOf(name);
        if (const auto at = real(*value, kStreamReceived))
          out.streams.emplace(pred, *at);
        if (flag(*value, kStreamFrozen))
          if (const auto until = real(*value, kStreamFrozenUntil))
            out.frozenStreams.emplace(pred, *until);
      }
  return out;
}

std::optional<zigzag::CellRef> profileIn(const zigzag::ArenaManifold &arena,
                                         const zigzag::CellRef agent,
                                         const zigzag::DimRef trust,
                                         std::string_view principal) {
  for (const auto profile : zigzag::rankAfter(arena, agent, trust))
    if (arena.textOf(profile) == principal) return profile;
  return std::nullopt;
}

} // namespace

// -- Arming (ingress mutex held) ---------------------------------------------

std::optional<std::chrono::milliseconds>
AgentExecutor::heartbeatOfLocked(const std::string &pid,
                                 const std::string &principal) const {
  std::optional<std::chrono::milliseconds> least;
  const auto now = steadyNow();
  for (auto it =
           ingress_->bindings.lower_bound({pid, principal, std::string{}});
       it != ingress_->bindings.end() && std::get<0>(it->first) == pid &&
       std::get<1>(it->first) == principal;
       ++it) {
    if (now > it->second.expiresAt || !it->second.heartbeat) continue;
    least =
        least ? std::min(*least, *it->second.heartbeat) : *it->second.heartbeat;
  }
  return least;
}

void AgentExecutor::armProfileLocked(const std::string &pid,
                                     const std::string &principal,
                                     const LivenessTime from, bool keepLater) {
  const Ingress::SourceKey source{pid, principal};
  const LivenessKey key{pid, principal, LivenessKey::Kind::Heartbeat,
                        std::nullopt, 0};
  const auto beat = heartbeatOfLocked(pid, principal);
  // A latched source arms nothing (design 5.3): its flags stay as they were.
  if (!beat || ingress_->latched.contains(source) ||
      ingress_->live[source].latched) {
    ingress_->liveHeap.remove(key);
    return;
  }
  const auto &src = ingress_->live[source];
  ingress_->liveHeap.arm(
      key, from + std::chrono::duration_cast<LivenessTime::duration>(*beat),
      src.arenaStamp, keepLater);
}

void AgentExecutor::armStreamLocked(const std::string &pid,
                                    const std::string &principal,
                                    const std::string &predicate,
                                    const LivenessTime from,
                                    const double stamp) {
  const LivenessKey key{pid, principal, LivenessKey::Kind::Data, predicate, 0};
  const auto binding = ingress_->bindings.find({pid, principal, predicate});
  if (binding == ingress_->bindings.end() || !binding->second.data ||
      steadyNow() > binding->second.expiresAt ||
      ingress_->latched.contains({pid, principal}) ||
      ingress_->live[{pid, principal}].latched) {
    ingress_->liveHeap.remove(key);
    return;
  }
  ingress_->liveHeap.arm(key,
                         from +
                             std::chrono::duration_cast<LivenessTime::duration>(
                                 *binding->second.data),
                         stamp, false);
}

void AgentExecutor::armUnfreezeLocked(const std::string &pid,
                                      const std::string &principal,
                                      const std::string &predicate,
                                      double frozenUntil) {
  const Ingress::SourceKey source{pid, principal};
  const LivenessKey key{pid, principal, LivenessKey::Kind::Unfreeze, predicate,
                        0};
  if (ingress_->latched.contains(source) || ingress_->live[source].latched) {
    ingress_->liveHeap.remove(key);
    return;
  }
  if (const auto *existing = ingress_->liveHeap.find(key);
      existing && existing->stamp && *existing->stamp > frozenUntil)
    frozenUntil = *existing->stamp;
  ingress_->liveHeap.arm(key, timeOf(frozenUntil), frozenUntil, true);
}

void AgentExecutor::livenessCommittedLocked(const State &state,
                                            const std::string &pid,
                                            const IngestKey &ingest) {
  const Ingress::SourceKey source{pid, ingest.principal};
  auto &src        = ingress_->live[source];
  const auto from  = timeOf(ingest.receivedSteady);
  src.arenaStamp   = ingest.receivedSteady;
  src.lastFresh    = std::max(src.lastFresh.value_or(from), from);
  src.silent       = false;
  src.clockPending = std::nullopt;
  armProfileLocked(pid, ingest.principal, from, true);
  armStreamLocked(pid, ingest.principal, ingest.predicate, from,
                  ingest.receivedSteady);
  const LivenessKey unfreezeKey{
      pid, ingest.principal, LivenessKey::Kind::Unfreeze, ingest.predicate, 0};
  if (ingress_->liveHeap.find(unfreezeKey) != nullptr && state.context) {
    if (const auto profile =
            profileIn(state.context->arena, state.agent.agentCell,
                      state.dims.trust, ingest.principal)) {
      const auto held = readArena(state.context->arena, state.vd, *profile);
      if (!held.frozenStreams.contains(ingest.predicate))
        ingress_->liveHeap.remove(unfreezeKey);
    }
  }
}

void AgentExecutor::livenessLatchedLocked(const std::string &pid,
                                          const std::string &principal) {
  ingress_->liveHeap.removeSource(pid, principal);
}

void AgentExecutor::livenessBoundLocked(const identity::ActorPid &target,
                                        const std::string &principal) {
  const auto pid = pidKey(target);
  const Ingress::SourceKey source{pid, principal};
  auto &src = ingress_->live[source];
  if (const auto found = states_.find(pid);
      found != states_.end() && found->second->prepared &&
      found->second->context && !found->second->inTurn &&
      live(*found->second)) {
    const State &state = *found->second;
    if (const auto profile =
            profileIn(state.context->arena, state.agent.agentCell,
                      state.dims.trust, principal)) {
      const auto held = readArena(state.context->arena, state.vd, *profile);
      src.silent      = held.silent;
      // A stamp of another instance cannot be placed until the rebase turn
      // has run; its deadline is armed then (`rearmFromArena`).
      if (held.instance == ingress_->clockInstance)
        src.arenaStamp = held.receive;
      src.latched = held.latched;
      if (held.instance == ingress_->clockInstance && !held.latched &&
          !held.retired) {
        for (const auto &[predicate, at] : held.streams)
          armStreamLocked(pid, principal, predicate, timeOf(at), at);
        for (const auto &[predicate, until] : held.frozenStreams)
          armUnfreezeLocked(pid, principal, predicate, until);
      }
    }
  }
  if (src.silent) return;
  // The first deadline is anchored on the arena stamp when present (matching
  // `rearmFromArena`), else the bind time; a source already being timed keeps
  // its own.
  if (ingress_->liveHeap.find({pid, principal, LivenessKey::Kind::Heartbeat,
                               std::nullopt, 0}) == nullptr)
    armProfileLocked(pid, principal,
                     src.arenaStamp ? timeOf(*src.arenaStamp) : steadyNow(),
                     false);
}

void AgentExecutor::livenessResetLocked(const identity::ActorPid &target,
                                        const std::string &principal) {
  const auto pid = pidKey(target);
  const Ingress::SourceKey source{pid, principal};
  auto &src        = ingress_->live[source];
  src.silent       = false;
  src.lastFresh    = std::nullopt;
  src.arenaStamp   = std::nullopt;
  src.clockPending = std::nullopt;
  src.latched      = false;
  ingress_->liveHeap.removeSource(pid, principal);
  // UNHEARD again: the heartbeat deadline restarts from the reset, and each
  // stream's data deadline from the reset too, anchored on the `received`
  // the reset kept.
  const auto now = steadyNow();
  armProfileLocked(pid, principal, now, false);
  const auto found = states_.find(pid);
  if (found == states_.end() || !found->second->context ||
      !live(*found->second))
    return;
  const State &state = *found->second;
  if (const auto profile =
          profileIn(state.context->arena, state.agent.agentCell,
                    state.dims.trust, principal))
    for (const auto &[predicate, at] :
         readArena(state.context->arena, state.vd, *profile).streams)
      armStreamLocked(pid, principal, predicate, now, at);
}

void AgentExecutor::rearmFromArena(State &state) {
  const auto pid = pidKey(state.pid);
  const std::lock_guard lock(ingress_->mutex);
  const auto now    = steadyNow();
  const auto &arena = state.context->arena;
  for (const auto profile :
       zigzag::rankAfter(arena, state.agent.agentCell, state.dims.trust)) {
    const auto held = readArena(arena, state.vd, profile);
    if (held.retired) continue;
    const auto principal = arena.textOf(profile);
    const Ingress::SourceKey source{pid, principal};
    const bool isBound = ingress_->bound(pid, principal);
    if (isBound) {
      auto &src      = ingress_->live[source];
      src.silent     = held.silent;
      src.arenaStamp = held.instance == ingress_->clockInstance ? held.receive
                                                                : std::nullopt;
      src.latched    = held.latched;
      ingress_->liveHeap.removeSource(pid, principal);
    }
    if (held.latched) continue;
    if (isBound && !held.silent) {
      const auto &src = ingress_->live[source];
      // Never from the bind time when the arena holds a stamp: a stamp that is
      // old enough puts the deadline in the past, and the source goes silent at
      // the next wake, as it would have had the host not restarted.
      armProfileLocked(pid, principal,
                       src.arenaStamp ? timeOf(*src.arenaStamp) : now, false);
      if (held.instance == ingress_->clockInstance)
        for (const auto &[predicate, at] : held.streams)
          armStreamLocked(pid, principal, predicate, timeOf(at), at);
    }
    // Carried `frozen` streams expire at their rebased `frozen_until` without
    // needing a new declaration (design 5.5, 8).
    if (held.instance == ingress_->clockInstance)
      for (const auto &[predicate, until] : held.frozenStreams)
        armUnfreezeLocked(pid, principal, predicate, until);
  }
}

// -- The timer wake -----------------------------------------------------------

void AgentExecutor::postLivenessLocked(const identity::ActorPid &target,
                                       std::vector<LivenessDue> due) {
  if (due.empty()) return;
  WireRecord items;
  std::vector<std::string> silentPrincipals;
  std::size_t position = 0;
  for (const auto &d : due) {
    WireRecord item;
    item.set(std::string(kLivenessKind),
             WireValue::text(std::string(kindName(d.kind))));
    item.set(std::string(kLivenessSource), WireValue::text(d.principal));
    if (d.predicate)
      item.set(std::string(kLivenessPredicate), WireValue::text(*d.predicate));
    if (d.stamp)
      item.set(std::string(kLivenessStamp), WireValue::real(*d.stamp));
    if (d.kind == LivenessDue::Kind::Silent) {
      silentPrincipals.push_back(d.principal);
      item.set(std::string(kLivenessCause), WireValue::text(d.cause));
      // The binding's incarnation, for a source with no profile yet.
      std::optional<std::uint64_t> bound;
      const auto pidText = pidKey(target);
      for (auto it = ingress_->bindings.lower_bound(
               {pidText, d.principal, std::string{}});
           it != ingress_->bindings.end() &&
           std::get<0>(it->first) == pidText &&
           std::get<1>(it->first) == d.principal;
           ++it)
        bound = std::max(bound.value_or(0), it->second.incarnation);
      if (bound)
        item.set(std::string(kLivenessIncarnation),
                 WireValue::integer(static_cast<std::int64_t>(*bound)));
    }
    items.set(std::to_string(position++), WireValue::record(std::move(item)));
  }
  WireRecord record;
  record.set(std::string(kLivenessNow),
             WireValue::real(secondsOf(steadyNow())));
  record.set(std::string(kLivenessItems), WireValue::record(std::move(items)));
  record.set(std::string(kLivenessMaxSources),
             WireValue::integer(
                 static_cast<std::int64_t>(settings_.epistemic.maxSources)));
  WireRecord fields;
  fields.set(std::string(kTurnLiveness), WireValue::record(std::move(record)));
  PostBox::Item item;
  item.pid       = target;
  item.clockTurn = ClockTurn{std::move(fields), std::nullopt, false,
                             std::nullopt, std::move(silentPrincipals)};
  posts_->pushControl(std::move(item));
  ++ingress_->livenessItems;
}

void AgentExecutor::collectLiveness() {
  const std::lock_guard lock(ingress_->mutex);
  const auto now = steadyNow();
  auto due       = ingress_->liveHeap.popDue(now);
  if (due.empty()) return;
  const auto retry =
      std::chrono::milliseconds(settings_.epistemic.heartbeatFloorMs);
  std::map<std::string, std::vector<LivenessDue>> byPid;
  for (const auto &[key, entry] : due) {
    if (key.kind == LivenessKey::Kind::FreezeCheck) {
      const auto pidIt = ingress_->excitations.find(key.pid);
      if (pidIt == ingress_->excitations.end()) continue;
      const auto exIt = pidIt->second.find(key.declarationId);
      if (exIt == pidIt->second.end()) continue;
      auto &ex          = exIt->second;
      const auto target = pidFromText(key.pid);
      if (!target || admissionClosedLocked(*target)) {
        ingress_->liveHeap.arm(key, now + retry, std::nullopt, false);
        continue;
      }
      const auto windowEnd = ex.nextCheck;
      const auto windowDur =
          std::chrono::duration_cast<LivenessTime::duration>(ex.window);
      const auto windowStart = windowEnd - windowDur;
      const auto following   = windowEnd + windowDur;
      if (following <= ex.status.until) {
        ex.nextCheck = following;
        ex.armed     = true;
        ingress_->liveHeap.arm(key, following, std::nullopt, false);
      } else {
        ex.armed = false;
      }
      struct Excited {
        std::string principal;
        double minChange;
        double frozenUntil;
      };
      std::vector<Excited> streams;
      for (auto it = ingress_->bindings.lower_bound(
               {key.pid, std::string{}, std::string{}});
           it != ingress_->bindings.end() && std::get<0>(it->first) == key.pid;
           ++it) {
        if (std::get<2>(it->first) != ex.status.predicate) continue;
        if (now > it->second.expiresAt) continue;
        if (!it->second.freezeWindow || !it->second.freezeMinChange) continue;
        const auto &principal = std::get<1>(it->first);
        const Ingress::SourceKey srcKey{key.pid, principal};
        if (ingress_->latched.contains(srcKey) ||
            ingress_->live[srcKey].latched)
          continue;
        const auto frozenUntil =
            ex.status.until +
            std::chrono::duration_cast<LivenessTime::duration>(
                *it->second.freezeWindow);
        streams.push_back(
            {principal, *it->second.freezeMinChange, secondsOf(frozenUntil)});
      }
      if (streams.empty()) continue;
      // Majority is decided over the whole declaration at once; never split.
      if (kFreezeGroupBytes + streams.size() * kFreezeEntryBytes >
          kLivenessItemBudgetBytes) {
        ex.status.oversized = true;
        GLEDITOR_LOG_WARN(kLog,
                          "freeze_check for predicate {} has {} excited "
                          "streams, exceeding liveness item budget; skipping",
                          ex.status.predicate, streams.size());
        continue;
      }
      WireRecord streamRec;
      for (std::size_t i = 0; i < streams.size(); ++i) {
        WireRecord s;
        s.set(std::string(kFreezeSource),
              WireValue::text(streams[i].principal));
        s.set(std::string(kFreezeMinChange),
              WireValue::real(streams[i].minChange));
        s.set(std::string(kFreezeUntil),
              WireValue::real(streams[i].frozenUntil));
        streamRec.set(std::to_string(i), WireValue::record(std::move(s)));
      }
      WireRecord fc;
      fc.set(std::string(kFreezePredicate),
             WireValue::text(ex.status.predicate));
      fc.set(std::string(kFreezeWindowStart),
             WireValue::real(secondsOf(windowStart)));
      fc.set(std::string(kFreezeWindowEnd),
             WireValue::real(secondsOf(windowEnd)));
      fc.set(std::string(kFreezeMinReadings),
             WireValue::integer(settings_.epistemic.freezeMinReadings));
      fc.set(std::string(kFreezeMajority),
             WireValue::real(settings_.epistemic.freezeMajority));
      fc.set(std::string(kFreezeInstance),
             WireValue::text(ingress_->clockInstance));
      fc.set(std::string(kFreezeStreams),
             WireValue::record(std::move(streamRec)));
      WireRecord fields;
      fields.set(std::string(kTurnFreezeCheck),
                 WireValue::record(std::move(fc)));
      PostBox::Item item;
      item.pid = *target;
      item.clockTurn =
          ClockTurn{std::move(fields), std::nullopt, false, key.declarationId};
      posts_->pushControl(std::move(item));
      ++ingress_->livenessItems;
      continue;
    }
    const Ingress::SourceKey source{key.pid, key.principal};
    auto &src = ingress_->live[source];
    if (ingress_->latched.contains(source) || src.latched) continue;
    LivenessDue d;
    d.principal = key.principal;
    d.stamp     = entry.stamp;
    if (key.kind == LivenessKey::Kind::Data) {
      if (!key.predicate) continue;
      const auto binding =
          ingress_->bindings.find({key.pid, key.principal, *key.predicate});
      if (binding == ingress_->bindings.end() || !binding->second.data)
        continue;
      d.kind      = LivenessDue::Kind::Stale;
      d.predicate = key.predicate;
    } else if (key.kind == LivenessKey::Kind::Unfreeze) {
      if (!key.predicate) continue;
      d.kind      = LivenessDue::Kind::Unfreeze;
      d.predicate = key.predicate;
    } else {
      if (src.silent || !heartbeatOfLocked(key.pid, key.principal)) continue;
      d.kind  = LivenessDue::Kind::Silent;
      d.cause = std::string(src.clockPending ? kSilentCauseClock
                                             : kSilentCauseHeartbeat);
    }
    byPid[key.pid].push_back(std::move(d));
  }
  for (auto &[pidText, items] : byPid) {
    const auto target = pidFromText(pidText);
    // The door is closed for an upgrade's swap: the items would land between
    // its count of the post box and the swap. Try again when it can open.
    if (!target || admissionClosedLocked(*target)) {
      for (const auto &d : items) {
        if (d.kind == LivenessDue::Kind::Stale)
          ingress_->liveHeap.arm(
              {pidText, d.principal, LivenessKey::Kind::Data, d.predicate, 0},
              now + retry, d.stamp, false);
        else if (d.kind == LivenessDue::Kind::Unfreeze)
          ingress_->liveHeap.arm({pidText, d.principal,
                                  LivenessKey::Kind::Unfreeze, d.predicate, 0},
                                 now + retry, d.stamp, false);
        else
          ingress_->liveHeap.arm({pidText, d.principal,
                                  LivenessKey::Kind::Heartbeat, std::nullopt,
                                  0},
                                 now + retry, d.stamp, false);
      }
      continue;
    }
    GLEDITOR_LOG_DEBUG(kLog, "liveness: {} deadline(s) due for one agent",
                       items.size());
    // One item per agent (S-13c), or more only when a turn's scratch could not
    // hold the entries: a source never heard makes a profile in the turn.
    std::vector<LivenessDue> chunk;
    std::size_t bytes = 0;
    for (auto &d : items) {
      const auto &src = ingress_->live[{pidText, d.principal}];
      const auto cost = d.kind == LivenessDue::Kind::Silent && !src.arenaStamp
                            ? kLivenessCreateBytes
                            : kLivenessEntryBytes;
      if (!chunk.empty() && bytes + cost > kLivenessItemBudgetBytes) {
        postLivenessLocked(*target, std::exchange(chunk, {}));
        bytes = 0;
      }
      bytes += cost;
      if (d.kind == LivenessDue::Kind::Silent)
        ingress_->live[{pidText, d.principal}].silent = true;
      chunk.push_back(std::move(d));
    }
    postLivenessLocked(*target, std::move(chunk));
  }
}

AgentExecutor *AgentExecutor::postLivenessItem(const identity::ActorPid &target,
                                               std::vector<LivenessDue> due) {
  const std::lock_guard lock(ingress_->mutex);
  postLivenessLocked(target, std::move(due));
  return this;
}

// -- What a message tells the host
// ---------------------------------------------

AgentExecutor *AgentExecutor::noteFresh(const identity::ActorPid &target,
                                        std::string_view principal,
                                        zigzag::vortex::mesh::ActorTime at) {
  const auto pid = pidKey(target);
  const std::string who(principal);
  const Ingress::SourceKey source{pid, who};
  const std::lock_guard lock(ingress_->mutex);
  if (!ingress_->bound(pid, who) || ingress_->latched.contains(source) ||
      ingress_->live[source].latched)
    return this;
  auto &src        = ingress_->live[source];
  src.lastFresh    = std::max(src.lastFresh.value_or(at), at);
  src.clockPending = std::nullopt;
  armProfileLocked(pid, who, at, true);
  // Heartbeats write the arena only on the transition from SILENT to LIVE. A
  // closed door keeps the mirror silent, so the next heartbeat tries again.
  if (!src.silent || admissionClosedLocked(target)) return this;
  src.silent = false;
  LivenessDue clear;
  clear.kind      = LivenessDue::Kind::Clear;
  clear.principal = who;
  postLivenessLocked(target, {std::move(clear)});
  return this;
}

AgentExecutor *AgentExecutor::noteClockPending(
    const identity::ActorPid &target, std::string_view principal,
    std::optional<zigzag::vortex::mesh::ActorTime> since) {
  const std::lock_guard lock(ingress_->mutex);
  ingress_->live[{pidKey(target), std::string(principal)}].clockPending = since;
  return this;
}

std::optional<std::chrono::milliseconds>
AgentExecutor::heartbeatExpectation(const identity::ActorPid &target,
                                    std::string_view principal) const {
  const std::lock_guard lock(ingress_->mutex);
  return heartbeatOfLocked(pidKey(target), std::string(principal));
}

std::size_t AgentExecutor::livenessEntries() const {
  const std::lock_guard lock(ingress_->mutex);
  return ingress_->liveHeap.size();
}

std::uint64_t AgentExecutor::livenessItemsPosted() const {
  const std::lock_guard lock(ingress_->mutex);
  return ingress_->livenessItems;
}

// -- What SourceHealth shows
// ---------------------------------------------------

void AgentExecutor::readLivenessHealth(const State &state,
                                       const zigzag::CellRef profile,
                                       SourceHealth &out) const {
  const auto &arena = state.context->arena;
  const auto &vd    = state.vd;
  if (const auto cell = fieldValue(arena, vd, profile, kProfileSilent))
    out.silent = arena.asBool(*cell).value_or(false);
  if (out.silent)
    if (const auto cell = fieldValue(arena, vd, profile, kProfileSilentCause))
      out.silentCause = arena.textOf(*cell);
  if (const auto streams = fieldValue(arena, vd, profile, kProfileStreams))
    for (const auto &[name, value] : fieldsOf(arena, vd, *streams))
      if (value) {
        if (const auto stale = fieldValue(arena, vd, *value, kStreamStale);
            stale && arena.asBool(*stale).value_or(false))
          ++out.staleStreams;
        if (const auto frozen = fieldValue(arena, vd, *value, kStreamFrozen);
            frozen && arena.asBool(*frozen).value_or(false))
          ++out.frozenStreams;
      }
  out.frozen = out.frozenStreams > 0;
}

// -- Freeze by declaration & pruning host hooks (I3-3c2, design 5.5, 5.6) ----

std::expected<std::uint64_t, EpistemicRefusal>
AgentExecutor::declareExcitation(const identity::ActorPid &target,
                                 std::string_view predicate,
                                 const zigzag::vortex::mesh::ActorTime from,
                                 const zigzag::vortex::mesh::ActorTime until) {
  if (until <= from)
    return std::unexpected(EpistemicRefusal::InvalidHealthRequest);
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
  const auto pred = compiled->checked().predicates.find(std::string(predicate));
  if (pred == compiled->checked().predicates.end() || !pred->second.policy)
    return std::unexpected(EpistemicRefusal::NotArbitrated);
  if (settings_.epistemic.freezeMinReadings >
      static_cast<std::int64_t>(settings_.epistemic.history)) {
    GLEDITOR_LOG_WARN(
        kLog,
        "epistemic freeze_min_readings ({}) exceeds epistemic_history ({}): "
        "single-key streams on {} cannot accumulate enough retained readings "
        "to be evaluated",
        settings_.epistemic.freezeMinReadings, settings_.epistemic.history,
        predicate);
  }

  const std::lock_guard lock(ingress_->mutex);
  if (admissionClosedLocked(target))
    return std::unexpected(EpistemicRefusal::AdmissionClosed);
  const auto now           = steadyNow();
  std::size_t excitedCount = 0;
  std::optional<std::chrono::milliseconds> maxWindow;
  for (auto it =
           ingress_->bindings.lower_bound({pid, std::string{}, std::string{}});
       it != ingress_->bindings.end() && std::get<0>(it->first) == pid; ++it) {
    if (std::get<2>(it->first) != predicate) continue;
    if (now > it->second.expiresAt) continue;
    if (!it->second.freezeWindow || !it->second.freezeMinChange) continue;
    const Ingress::SourceKey srcKey{pid, std::get<1>(it->first)};
    if (ingress_->latched.contains(srcKey) || ingress_->live[srcKey].latched)
      continue;
    ++excitedCount;
    maxWindow = maxWindow ? std::max(*maxWindow, *it->second.freezeWindow)
                          : *it->second.freezeWindow;
  }
  // Never split a declaration across items: refuse cleanly if it cannot fit.
  if (excitedCount > 0 && kFreezeGroupBytes + excitedCount * kFreezeEntryBytes >
                              kLivenessItemBudgetBytes)
    return std::unexpected(EpistemicRefusal::IngressBackpressure);

  auto &table    = ingress_->excitations[pid];
  const auto cap = static_cast<std::size_t>(
      std::max<std::int64_t>(settings_.epistemic.outcomeLog, 1));
  while (table.size() >= cap) {
    const auto finished = std::ranges::find_if(
        table, [](const auto &entry) { return !entry.second.armed; });
    if (finished == table.end()) break;
    table.erase(finished);
  }
  const auto id = ingress_->nextExcitation++;
  Ingress::Excitation ex;
  ex.status.id        = id;
  ex.status.predicate = std::string(predicate);
  ex.status.from      = from;
  ex.status.until     = until;
  if (maxWindow) {
    ex.window = *maxWindow;
    const auto firstEnd =
        from + std::chrono::duration_cast<LivenessTime::duration>(*maxWindow);
    if (firstEnd <= until) {
      ex.nextCheck = firstEnd;
      ex.armed     = true;
      ingress_->liveHeap.arm({pid, std::string{},
                              LivenessKey::Kind::FreezeCheck, std::nullopt, id},
                             firstEnd, std::nullopt, false);
    }
  }
  table.emplace(id, std::move(ex));
  return id;
}

std::optional<ExcitationStatus>
AgentExecutor::excitationStatus(const identity::ActorPid &target,
                                const std::uint64_t id) const {
  const std::lock_guard lock(ingress_->mutex);
  const auto pidIt = ingress_->excitations.find(pidKey(target));
  if (pidIt == ingress_->excitations.end()) return std::nullopt;
  const auto exIt = pidIt->second.find(id);
  return exIt == pidIt->second.end() ? std::nullopt
                                     : std::optional{exIt->second.status};
}

void AgentExecutor::armFreezeCheck(TurnSpec &spec,
                                   std::optional<WireValue> &inspected) {
  spec.inspect = [&inspected](const WireValue &turn) { inspected = turn; };
}

void AgentExecutor::finishFreezeCheck(const identity::ActorPid &target,
                                      const std::uint64_t declarationId,
                                      const WireValue &inspected) {
  const auto *record = std::get_if<WireRecord>(&inspected.data);
  const auto *fcVal  = record ? record->find(kTurnFreezeCheck) : nullptr;
  const auto *fc     = fcVal ? std::get_if<WireRecord>(&fcVal->data) : nullptr;
  if (!fc) return;
  const auto integer = [&](const WireRecord &r, std::string_view name) {
    const auto *v = r.find(name);
    if (!v) return std::int64_t{0};
    if (const auto *i = std::get_if<std::int64_t>(&v->data)) return *i;
    if (const auto *d = std::get_if<double>(&v->data))
      return static_cast<std::int64_t>(*d);
    return std::int64_t{0};
  };
  const auto number = [&](const WireRecord &r,
                          std::string_view name) -> std::optional<double> {
    const auto *v = r.find(name);
    if (!v) return std::nullopt;
    if (const auto *d = std::get_if<double>(&v->data)) return *d;
    if (const auto *i = std::get_if<std::int64_t>(&v->data))
      return static_cast<double>(*i);
    return std::nullopt;
  };
  const auto flag = [&](const WireRecord &r, std::string_view name) {
    const auto *v = r.find(name);
    if (!v) return false;
    if (const auto *b = std::get_if<bool>(&v->data)) return *b;
    return false;
  };
  const auto text = [&](const WireRecord &r, std::string_view name) {
    const auto *v = r.find(name);
    if (!v) return std::string{};
    if (const auto *s = std::get_if<std::string>(&v->data)) return *s;
    return std::string{};
  };

  const auto evaluated   = integer(*fc, kFreezeEvaluated);
  const auto candidates  = integer(*fc, kFreezeCandidates);
  const bool unconfirmed = flag(*fc, kFreezeUnconfirmed);
  const auto predicate   = text(*fc, kFreezePredicate);
  const auto pid         = pidKey(target);
  {
    const std::lock_guard lock(ingress_->mutex);
    Ingress::Excitation *ex = nullptr;
    if (const auto pidIt = ingress_->excitations.find(pid);
        pidIt != ingress_->excitations.end())
      if (const auto exIt = pidIt->second.find(declarationId);
          exIt != pidIt->second.end())
        ex = &exIt->second;
    if (ex) {
      ++ex->status.checks;
      ex->status.lastEvaluated =
          static_cast<std::uint64_t>(std::max<std::int64_t>(0, evaluated));
      ex->status.lastCandidates =
          static_cast<std::uint64_t>(std::max<std::int64_t>(0, candidates));
      if (unconfirmed) ex->status.unconfirmed = true;
    }
    if (!unconfirmed) {
      const auto *sVal = fc->find(kFreezeStreams);
      const auto *streams =
          sVal ? std::get_if<WireRecord>(&sVal->data) : nullptr;
      if (streams) {
        for (const auto &entryVal : streams->values) {
          const auto *entry = std::get_if<WireRecord>(&entryVal.data);
          if (!entry || !flag(*entry, kFreezeFlagged)) continue;
          const auto source = text(*entry, kFreezeSource);
          const auto until  = number(*entry, kFreezeUntil);
          if (source.empty() || !until) continue;
          armUnfreezeLocked(pid, source, predicate, *until);
          if (ex) ++ex->status.flagged;
        }
      }
    }
  }
  if (unconfirmed)
    GLEDITOR_LOG_WARN(kLog,
                      "excitation {} on {} unconfirmed: {}/{} streams unmoved "
                      "(majority {:.2f}); flagging none",
                      declarationId, predicate, candidates, evaluated,
                      settings_.epistemic.freezeMajority);
}

bool AgentExecutor::prepareIngestTurn(const State &state,
                                      const IngestKey &ingest, TurnSpec &spec,
                                      std::optional<WireValue> &inspected) {
  WireRecord *limits = nullptr;
  for (std::size_t i = 0; i < spec.turnFields.names.size(); ++i) {
    if (spec.turnFields.names[i] == kTurnIngest) {
      limits = std::get_if<WireRecord>(&spec.turnFields.values[i].data);
      break;
    }
  }
  if (!limits) return false;

  const auto pid          = pidKey(state.pid);
  bool attachedBound      = false;
  std::size_t liveCnt     = 0;
  bool hasOwnProfile      = false;
  std::int64_t resetEpoch = 0;
  if (state.context) {
    const auto &arena = state.context->arena;
    for (const auto profile :
         zigzag::rankAfter(arena, state.agent.agentCell, state.dims.trust)) {
      if (arena.textOf(profile) == ingest.principal) {
        hasOwnProfile = true;
        if (const auto ep =
                fieldValue(arena, state.vd, profile, kProfileResetEpoch))
          resetEpoch = arena.asInt64(*ep).value_or(0);
      }
      const auto ret = fieldValue(arena, state.vd, profile, kProfileRetired);
      if (ret && arena.asBool(*ret).value_or(false)) continue;
      ++liveCnt;
    }
  }
  for (std::size_t i = 0; i < spec.turnFields.names.size(); ++i) {
    if (spec.turnFields.names[i] != kTurnObservation) continue;
    if (const auto *obs =
            std::get_if<WireRecord>(&spec.turnFields.values[i].data)) {
      if (const auto *domVal = obs->find(kObsDomain)) {
        if (const auto *dom = std::get_if<std::string>(&domVal->data)) {
          limits->set(std::string(kIngestCalibKeyHash),
                      WireValue::text(calibrationKeyHash(ingest.principal,
                                                         ingest.predicate, *dom,
                                                         resetEpoch, 0, 0)));
        }
      }
    }
    break;
  }
  {
    const std::lock_guard lock(ingress_->mutex);
    const auto now = steadyNow();
    if (const auto b =
            ingress_->bindings.find({pid, ingest.principal, ingest.predicate});
        b != ingress_->bindings.end() && b->second.freezeMinChange)
      limits->set(std::string(kIngestFreezeMinChange),
                  WireValue::real(*b->second.freezeMinChange));
    if (!hasOwnProfile && liveCnt >= settings_.epistemic.maxSources) {
      WireRecord boundRec;
      for (auto it = ingress_->bindings.lower_bound(
               {pid, std::string{}, std::string{}});
           it != ingress_->bindings.end() && std::get<0>(it->first) == pid;
           ++it) {
        if (now > it->second.expiresAt) continue;
        boundRec.set(std::get<1>(it->first), WireValue::boolean(true));
      }
      limits->set(std::string(kIngestBound),
                  WireValue::record(std::move(boundRec)));
      attachedBound = true;
    }
  }
  if (attachedBound)
    spec.inspect = [&inspected](const WireValue &turn) { inspected = turn; };
  return attachedBound;
}

void AgentExecutor::finishIngestPrune(const State &state,
                                      const WireValue &inspected) {
  const auto *record = std::get_if<WireRecord>(&inspected.data);
  const auto *ingVal = record ? record->find(kTurnIngest) : nullptr;
  const auto *ing = ingVal ? std::get_if<WireRecord>(&ingVal->data) : nullptr;
  if (!ing) return;
  const auto *prunedVal = ing->find(kIngestPruned);
  const auto *pruned =
      prunedVal ? std::get_if<std::string>(&prunedVal->data) : nullptr;
  if (!pruned || pruned->empty()) return;
  std::uint64_t inc = 0;
  if (const auto *incVal = ing->find(kIngestPrunedIncarnation)) {
    if (const auto *i = std::get_if<std::int64_t>(&incVal->data); i && *i > 0)
      inc = static_cast<std::uint64_t>(*i);
  }
  const auto pid = pidKey(state.pid);
  const Ingress::SourceKey victim{pid, *pruned};
  const std::lock_guard lock(ingress_->mutex);
  if (inc > 0) {
    auto &held = ingress_->floors[victim];
    held       = {std::max(held.incarnation, inc), true};
  }
  ingress_->live.erase(victim);
  ingress_->liveHeap.removeSource(pid, *pruned);
}

} // namespace xanadu::vagent::runtime
