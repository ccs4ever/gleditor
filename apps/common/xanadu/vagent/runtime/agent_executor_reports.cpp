/**
 * @file agent_executor_reports.cpp
 * @brief Host-side vocabulary, rate limiting, dispatch and outcome tracking
 *        for authenticated sensor health reports (P19 I3-3d, design 6.1).
 */
#include "common/xanadu/vagent/runtime/agent_executor_internal.hpp"

#include <algorithm>
#include <gleditor/logging.hpp>
#include <utility>

namespace xanadu::vagent::runtime {

namespace {

constexpr const char *kLog           = "vortex.agent";
constexpr std::string_view kFailCyc  = "cycles";
constexpr std::string_view kFailFuel = "fuel";

bool isPrincipalToken(std::string_view principal) {
  return principal.size() == 64 && std::ranges::all_of(principal, [](char c) {
           return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
         });
}

void recordVerifiedLocked(
    std::map<std::tuple<std::string, std::string, std::uint64_t>, std::uint64_t>
        &highestVerified,
    const std::string &pid, const std::string &principal,
    std::uint64_t incarnation, std::uint64_t sequence) {
  auto [it, fresh] =
      highestVerified.try_emplace({pid, principal, incarnation}, sequence);
  if (!fresh) it->second = std::max(it->second, sequence);
}

} // namespace

std::expected<AgentExecutor *, EpistemicRefusal>
AgentExecutor::setReportVocabulary(const identity::ActorPid &target,
                                   ReportVocabulary vocabulary) {
  if (!vocabulary.valid())
    return std::unexpected(EpistemicRefusal::InvalidHealthCode);
  const auto pid = pidKey(target);
  if (!states_.contains(pid) && !runtime_.localCursor(target))
    return std::unexpected(EpistemicRefusal::UnknownActor);
  const std::lock_guard lock(ingress_->mutex);
  ingress_->reportVocabularies[pid] = std::move(vocabulary);
  return this;
}

AgentExecutor *AgentExecutor::noteVerifiedSequence(
    const identity::ActorPid &target, std::string_view principal,
    std::uint64_t incarnation, std::uint64_t sequence) {
  const std::lock_guard lock(ingress_->mutex);
  recordVerifiedLocked(ingress_->highestVerified, pidKey(target),
                       std::string(principal), incarnation, sequence);
  return this;
}

void AgentExecutor::logReportRefusal(const identity::ActorPid &target,
                                     std::string_view principal,
                                     std::uint64_t incarnation,
                                     std::uint64_t sequence,
                                     EpistemicRefusal refusal) {
  const auto name = std::string(epistemicRefusalName(refusal));
  const std::lock_guard lock(ingress_->mutex);
  ingress_->log({pidKey(target), std::string(principal)},
                settings_.epistemic.outcomeLog, incarnation,
                reportOutcomeKey(sequence),
                {IngestOutcome::Kind::Refused, name, outcomeClassOf(name)});
}

std::expected<TransportReceipt, EpistemicRefusal>
AgentExecutor::submitDeviceReport(const identity::ActorPid &target,
                                  const DeviceHealthReport &report) {
  if (!isPrincipalToken(report.principal))
    return std::unexpected(EpistemicRefusal::InvalidPrincipal);
  if (report.incarnation == 0 ||
      !std::in_range<std::int64_t>(report.incarnation))
    return std::unexpected(EpistemicRefusal::InvalidIncarnation);
  if (!std::in_range<std::int64_t>(report.sequence))
    return std::unexpected(EpistemicRefusal::MalformedMessage);

  const auto pid = pidKey(target);
  if (!states_.contains(pid) && !runtime_.localCursor(target))
    return std::unexpected(EpistemicRefusal::UnknownActor);

  const Ingress::SourceKey source{pid, report.principal};
  const auto key = reportOutcomeKey(report.sequence);

  const std::lock_guard lock(ingress_->mutex);
  if (admissionClosedLocked(target))
    return std::unexpected(EpistemicRefusal::AdmissionClosed);

  const auto now = steadyNow();
  std::optional<std::uint64_t> boundIncarnation;
  for (auto it = ingress_->bindings.lower_bound({pid, report.principal, ""});
       it != ingress_->bindings.end() && std::get<0>(it->first) == pid &&
       std::get<1>(it->first) == report.principal;
       ++it) {
    if (now <= it->second.expiresAt) {
      boundIncarnation =
          std::max(boundIncarnation.value_or(0), it->second.incarnation);
    }
  }
  if (!boundIncarnation)
    return std::unexpected(EpistemicRefusal::UnknownSource);

  const auto failReport = [&](EpistemicRefusal code)
      -> std::expected<TransportReceipt, EpistemicRefusal> {
    const auto name = std::string(epistemicRefusalName(code));
    // Logged in the outcome log, never charged or counted (design 6.1, 6.2).
    ingress_->log(source, settings_.epistemic.outcomeLog, report.incarnation,
                  key,
                  {IngestOutcome::Kind::Refused, name, outcomeClassOf(name)});
    return std::unexpected(code);
  };

  if (report.incarnation < *boundIncarnation)
    return failReport(EpistemicRefusal::StaleIncarnation);
  if (report.incarnation > *boundIncarnation)
    return failReport(EpistemicRefusal::UnboundIncarnation);

  recordVerifiedLocked(ingress_->highestVerified, pid, report.principal,
                       report.incarnation, report.sequence);

  const auto vocabIt = ingress_->reportVocabularies.find(pid);
  const ReportVocabularyEntry *entry =
      vocabIt != ingress_->reportVocabularies.end()
          ? vocabIt->second.find(report.code)
          : nullptr;
  if (!entry) return failReport(EpistemicRefusal::InvalidHealthCode);

  if (settings_.epistemic.reportIntervalMs > 0) {
    if (const auto last = ingress_->lastReportCommit.find(source);
        last != ingress_->lastReportCommit.end() &&
        now - last->second <
            std::chrono::milliseconds(settings_.epistemic.reportIntervalMs)) {
      return failReport(EpistemicRefusal::ReportRateLimited);
    }
  }

  // SEC-3: enforce strict pending caps — at most 1 in-flight report per
  // (pid, principal) and at most `vagent.runtime.max_pending_device_reports`
  // per actor, separate from operator `healthPending`.
  if (const auto byIt = ingress_->pendingReportsBy.find(source);
      byIt != ingress_->pendingReportsBy.end() && byIt->second >= 1) {
    return failReport(EpistemicRefusal::ReportRateLimited);
  }
  if (const auto actIt = ingress_->pendingReports.find(pid);
      actIt != ingress_->pendingReports.end() &&
      actIt->second >= Ingress::maxPendingDeviceReports()) {
    return failReport(EpistemicRefusal::IngressBackpressure);
  }

  ingress_->log(source, settings_.epistemic.outcomeLog, report.incarnation, key,
                {IngestOutcome::Kind::Pending});
  ++ingress_->pendingReports[pid];
  ++ingress_->pendingReportsBy[source];

  QueuedDeviceReport queued;
  queued.principal   = report.principal;
  queued.incarnation = report.incarnation;
  queued.sequence    = report.sequence;
  queued.action      = report.action;
  queued.code        = report.code;
  queued.reasonKind  = entry->kind;
  queued.freeze      = entry->freeze;
  queued.isolates    = entry->isolates;

  PostBox::Item item;
  item.pid          = target;
  item.deviceReport = std::move(queued);
  posts_->pushControl(std::move(item));
  return TransportReceipt{key};
}

std::optional<IngestOutcome> AgentExecutor::reportOutcome(
    const identity::ActorPid &target, std::string_view principal,
    std::uint64_t incarnation, std::uint64_t sequence) const {
  const std::lock_guard lock(ingress_->mutex);
  const auto *entry = ingress_->find({pidKey(target), std::string(principal)},
                                     incarnation, reportOutcomeKey(sequence));
  return entry != nullptr ? std::optional{entry->outcome} : std::nullopt;
}

AgentExecutor::TurnOutcome AgentExecutor::deliverDeviceReport(
    State &state, zigzag::CellRef cursor,
    const zigzag::vortex::mesh::ActorGrant &grant,
    zigzag::vortex::WorkerContext &context, const QueuedDeviceReport &report) {
  // Re-check rate limit right before running `deviceReportEntry` to catch
  // burst-queued reports that passed submission before the first committed.
  bool wallSync    = false;
  bool rateLimited = false;
  {
    const std::lock_guard lock(ingress_->mutex);
    wallSync = ingress_->wallSynchronised;
    if (settings_.epistemic.reportIntervalMs > 0) {
      const auto last = ingress_->lastReportCommit.find(
          {pidKey(state.pid), report.principal});
      if (last != ingress_->lastReportCommit.end() &&
          steadyNow() - last->second <
              std::chrono::milliseconds(settings_.epistemic.reportIntervalMs)) {
        rateLimited = true;
      }
    }
  }
  if (rateLimited) {
    const auto code = epistemicRefusalName(EpistemicRefusal::ReportRateLimited);
    finishDeviceReport(state.pid, report, code);
    TurnOutcome limited;
    limited.result = std::string(code);
    return limited;
  }

  const bool isolatingFail =
      report.action == ReportAction::Fail && report.isolates;
  // Isolating `fail` and `clear` use headroom; non-isolating `raise`/`fail`
  // use ordinary admission (design 6.1).
  const bool exempt = isolatingFail || report.action == ReportAction::Clear;
  const std::size_t slotLimit = exempt ? settings_.epistemic.arenaSlots +
                                             settings_.epistemic.slotReserve()
                                       : settings_.epistemic.arenaSlots;
  if (context.arena.cellCount() >= slotLimit) {
    finishDeviceReport(state.pid, report, kTurnResultArenaExhausted);
    TurnOutcome exhausted;
    exhausted.result = std::string(kTurnResultArenaExhausted);
    return exhausted;
  }

  WireRecord rec;
  rec.set(std::string(kReportSource), WireValue::text(report.principal));
  rec.set(std::string(kReportIncarnation),
          WireValue::integer(static_cast<std::int64_t>(report.incarnation)));
  rec.set(std::string(kReportSequence),
          WireValue::integer(static_cast<std::int64_t>(report.sequence)));
  rec.set(std::string(kReportAction),
          WireValue::text(std::string(reportActionAbiName(report.action))));
  rec.set(std::string(kReportCode), WireValue::text(report.code));
  rec.set(
      std::string(kReportReasonKind),
      WireValue::text(std::string(reportReasonKindAbiName(report.reasonKind))));
  rec.set(std::string(kReportFreeze), WireValue::boolean(report.freeze));
  rec.set(std::string(kReportIsolates), WireValue::boolean(report.isolates));
  rec.set(std::string(kReportMaxSources),
          WireValue::integer(
              static_cast<std::int64_t>(settings_.epistemic.maxSources)));
  rec.set(
      std::string(kReportRetained),
      WireValue::integer(static_cast<std::int64_t>(
          settings_.epistemic.history * settings_.epistemic.keysPerSource)));
  rec.set(std::string(kReportDeviceReasons),
          WireValue::integer(settings_.epistemic.healthDeviceReasons));
  rec.set(std::string(kReportActions),
          WireValue::integer(settings_.epistemic.healthActions));
  if (wallSync) {
    rec.set(std::string(kReportWall),
            WireValue::real(toSeconds(wallNow().time_since_epoch())));
  }

  TurnSpec spec;
  spec.entry = state.agent.deviceReportEntry;
  spec.turnFields.set(std::string(kTurnReport),
                      WireValue::record(std::move(rec)));
  spec.admit = [this, &state, exempt]() { return admitCells(state, exempt); };

  auto outcome    = runTurn(state, cursor, grant, context, spec);
  const auto code = outcome.result.value_or(
      outcome.cause == kFailCyc || outcome.cause == kFailFuel
          ? std::string(kTurnResultTurnExhausted)
          : std::string(kTurnResultIngestionFault));
  if (code == kTurnResultCommitted && isolatingFail &&
      state.agent.settleEntry && state.context) {
    SettleReport settleReport;
    try {
      settleQueued(state, cursor, grant, context, settleReport);
    } catch (...) {
      finishDeviceReport(state.pid, report, code);
      throw;
    }
  }
  finishDeviceReport(state.pid, report, code);
  return outcome;
}

void AgentExecutor::finishDeviceReport(const identity::ActorPid &target,
                                       const QueuedDeviceReport &report,
                                       std::string_view code) {
  IngestOutcome outcome;
  if (code == kTurnResultCommitted) {
    outcome.kind = IngestOutcome::Kind::Committed;
  } else if (code == kTurnResultNoChange) {
    outcome.kind = IngestOutcome::Kind::NoChange;
  } else {
    outcome.kind         = IngestOutcome::Kind::Refused;
    outcome.code         = std::string(code);
    outcome.outcomeClass = outcomeClassOf(code);
  }

  const auto pid = pidKey(target);
  const Ingress::SourceKey source{pid, report.principal};
  const bool isolatingFail =
      report.action == ReportAction::Fail && report.isolates;
  bool wallSync = false;
  {
    const std::lock_guard lock(ingress_->mutex);
    wallSync = ingress_->wallSynchronised;
    ingress_->releaseReport(pid, report.principal);
    // Logged, never charged or counted (design 6.1, 6.2).
    ingress_->log(source, settings_.epistemic.outcomeLog, report.incarnation,
                  reportOutcomeKey(report.sequence), outcome);
    // SEC-3: update S-11 rate-limit stamp on NoChange as well as Committed so
    // NoChange floods cannot bypass the interval.
    if (outcome.kind == IngestOutcome::Kind::Committed ||
        outcome.kind == IngestOutcome::Kind::NoChange) {
      ingress_->lastReportCommit[source] = steadyNow();
    }
    if (outcome.kind == IngestOutcome::Kind::Committed && isolatingFail) {
      ingress_->latched.insert(source);
      livenessLatchedLocked(pid, report.principal);
    }
  }

  if (outcome.kind != IngestOutcome::Kind::Committed) return;

  HealthAudit audit;
  audit.instance = ingress_->clockInstance;
  {
    const std::lock_guard lock(healthMutex_);
    audit.actionSeq = ++healthActionSeq_[pid];
  }
  audit.principal = report.principal;
  if (isolatingFail) {
    audit.kind       = HealthActionKind::Isolate;
    audit.deviceKind = std::string(kHealthKindDeviceIsolate);
  } else if (report.action == ReportAction::Clear) {
    audit.kind       = HealthActionKind::Clear;
    audit.deviceKind = std::string(kHealthKindDeviceClear);
  } else {
    audit.kind       = HealthActionKind::Degrade;
    audit.deviceKind = std::string(kHealthKindDeviceRaise);
  }
  audit.code       = report.code;
  audit.issuer     = report.principal;
  audit.grantId    = "";
  audit.steadyTime = steadyNow();
  if (wallSync) audit.wallTime = wallNow();
  audit.outcome = outcome;

  HealthAuditSink sink;
  {
    const std::lock_guard lock(auditSinkMutex_);
    sink = healthAuditSink_;
  }
  if (!sink) return;
  if (const auto found = states_.find(pid); found != states_.end()) {
    found->second->auditCalls++;
    bumpStat(*found->second, kStatAuditCalls, 1);
  }
  try {
    sink(audit);
  } catch (const std::exception &e) {
    if (const auto found = states_.find(pid); found != states_.end()) {
      found->second->auditThrows++;
      bumpStat(*found->second, kStatAuditThrows, 1);
    }
    GLEDITOR_LOG_WARN(kLog, "health audit sink threw: {}", e.what());
  } catch (...) {
    if (const auto found = states_.find(pid); found != states_.end()) {
      found->second->auditThrows++;
      bumpStat(*found->second, kStatAuditThrows, 1);
    }
    GLEDITOR_LOG_WARN(kLog, "health audit sink threw unknown exception");
  }
}

} // namespace xanadu::vagent::runtime
