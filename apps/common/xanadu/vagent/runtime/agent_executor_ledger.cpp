/**
 * @file agent_executor_ledger.cpp
 * @brief Host-side label ledger dispatch, `admitCells` pre-check (`ARCH-4`),
 *        and outcome tracking for `AgentExecutor::applyLedger` (`P19 I5-1a`).
 */
#include "common/xanadu/vagent/runtime/agent_executor_internal.hpp"
#include "common/xanadu/vagent/runtime/epistemic_abi_ledger.hpp"
#include "common/xanadu/vagent/runtime/epistemic_shape.hpp"
#include "common/xanadu/vagent/runtime/program.hpp"
#include "common/xanadu/zigzag/cell_views.hpp"

#include <algorithm>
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

} // namespace

std::expected<std::uint64_t, EpistemicRefusal>
AgentExecutor::applyLedger(const identity::ActorPid &target,
                           const LedgerApplyRequest &request) {
  if (!isPrincipalToken(request.source))
    return std::unexpected(EpistemicRefusal::InvalidPrincipal);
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

  const std::lock_guard lock(ingress_->mutex);
  if (admissionClosedLocked(target))
    return std::unexpected(EpistemicRefusal::AdmissionClosed);

  const std::uint64_t id = ingress_->nextLedgerId++;
  ingress_->ledgerOutcomes.emplace(id, IngestOutcome{});
  while (ingress_->ledgerOutcomes.size() > 1024)
    ingress_->ledgerOutcomes.erase(ingress_->ledgerOutcomes.begin());

  PostBox::Item item;
  item.pid    = target;
  item.ledger = QueuedLedger{id, request};
  posts_->push(std::move(item));
  return id;
}

std::optional<IngestOutcome>
AgentExecutor::ledgerOutcome(const identity::ActorPid &target,
                             std::uint64_t receipt) const {
  (void)target;
  const std::lock_guard lock(ingress_->mutex);
  const auto it = ingress_->ledgerOutcomes.find(receipt);
  return it == ingress_->ledgerOutcomes.end() ? std::nullopt
                                              : std::optional{it->second};
}

void AgentExecutor::finishLedger(const identity::ActorPid &target,
                                 std::uint64_t id, std::string_view code) {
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
  ingress_->ledgerOutcomes.insert_or_assign(id, std::move(outcome));
}

AgentExecutor::TurnOutcome
AgentExecutor::deliverLedger(State &state, zigzag::CellRef cursor,
                             const zigzag::vortex::mesh::ActorGrant &grant,
                             zigzag::vortex::WorkerContext &context,
                             const QueuedLedger &ledger) {
  if (context.arena.cellCount() >= settings_.epistemic.arenaSlots) {
    finishLedger(state.pid, ledger.id, kTurnResultArenaExhausted);
    TurnOutcome exhausted;
    exhausted.result = std::string(kTurnResultArenaExhausted);
    return exhausted;
  }

  const auto &req = ledger.req;
  // Host cell-ceiling admission (`ARCH-4`, `i4-d2-design.md` §5.2): enforce
  // `epistemicCells + epistemicReserve(state) + netDelta <= epistemic_cells`
  // before dispatching the turn.
  const bool hasCounter = std::ranges::any_of(
      zigzag::rankAfter(context.arena, state.agent.agentCell,
                        state.dims.epistemic),
      [&](const zigzag::CellRef c) {
        return context.arena.textOf(c) == kLedgerCounterRecordName;
      });
  const std::size_t featCount = req.features ? req.features->size() : 0;
  const std::size_t entryDelta =
      req.predecessor
          ? (req.features ? std::size_t{4} + featCount : std::size_t{2})
          : std::max<std::size_t>(
                static_cast<std::size_t>(kLedgerMaxCellsPerEntry),
                static_cast<std::size_t>(kLedgerBaseCells) +
                    (req.features ? std::size_t{2} + featCount : 0));
  const std::size_t counterDelta =
      (!req.predecessor && !hasCounter) ? std::size_t{3} : std::size_t{0};
  const std::size_t netDelta = static_cast<std::size_t>(kVerVerCells) +
                               entryDelta + std::size_t{1} + counterDelta;
  if (auto denied = admitCells(state, false, netDelta)) {
    finishLedger(state.pid, ledger.id, *denied);
    TurnOutcome refused;
    refused.result = std::move(*denied);
    return refused;
  }

  ClockReading clockReading;
  {
    const std::lock_guard lock(ingress_->mutex);
    clockReading = readClockLocked();
    checkClockLocked(clockReading);
  }

  std::string domain = req.domain;
  if (domain.empty()) {
    if (const auto *compiled =
            dynamic_cast<const CompiledProgram *>(state.program.get())) {
      if (const auto it = compiled->checked().predicates.find(req.predicate);
          it != compiled->checked().predicates.end() && it->second.policy) {
        domain = req.predicate + "/" +
                 std::to_string(it->second.params.size()) + "@" +
                 policyHash(*it->second.policy);
      }
    }
    if (domain.empty()) domain = req.predicate;
  }

  WireRecord rec;
  rec.set(std::string(kLedgerTurnSource), WireValue::text(req.source));
  rec.set(std::string(kLedgerTurnPredicate), WireValue::text(req.predicate));
  rec.set(std::string(kLedgerTurnDomain), WireValue::text(domain));
  rec.set(std::string(kLedgerTurnTargetObsId),
          WireValue::text(req.targetObsId));
  rec.set(std::string(kLedgerTurnEffectiveId),
          WireValue::text(req.effectiveId));
  if (req.predecessor) {
    rec.set(std::string(kLedgerTurnPredecessor),
            WireValue::text(*req.predecessor));
  }
  rec.set(std::string(kLedgerTurnY), WireValue::integer(req.y));
  rec.set(std::string(kLedgerTurnQ), WireValue::real(req.q));
  rec.set(std::string(kLedgerTurnEvidenceRef),
          WireValue::text(req.evidenceRef));
  rec.set(
      std::string(kLedgerTurnIssuer),
      WireValue::text(req.issuer.empty() ? std::string(64, 'f') : req.issuer));
  rec.set(std::string(kLedgerTurnIncarnation),
          WireValue::integer(static_cast<std::int64_t>(req.incarnation)));
  rec.set(std::string(kLedgerTurnSequence),
          WireValue::integer(static_cast<std::int64_t>(req.sequence)));
  rec.set(std::string(kLedgerTurnAction), WireValue::text(req.action));
  rec.set(std::string(kLedgerTurnWall), WireValue::real(req.wall));
  rec.set(std::string(kLedgerTurnGrantId), WireValue::text(req.grantId));
  if (req.features) {
    WireList feats;
    feats.reserve(req.features->size());
    for (const double v : *req.features) feats.push_back(WireValue::real(v));
    rec.set(std::string(kLedgerTurnFeatures),
            WireValue::list(std::move(feats)));
  }
  rec.set(std::string(kLedgerTurnCap),
          WireValue::integer(settings_.epistemic.ledgerCap));
  rec.set(std::string(kLedgerTurnGlobalCap),
          WireValue::integer(settings_.epistemic.ledgerGlobalCap));
  rec.set(std::string(kLedgerTurnNowSteady),
          WireValue::real(clockReading.steady));
  if (clockReading.wall) {
    rec.set(std::string(kLedgerTurnNowWall),
            WireValue::real(*clockReading.wall));
  }
  rec.set(
      std::string(kLedgerTurnDriftPpm),
      WireValue::real(static_cast<double>(settings_.epistemic.steadyDriftPpm)));

  TurnSpec spec;
  spec.entry = state.agent.ledgerEntry;
  spec.turnFields.set(std::string(kTurnLedger),
                      WireValue::record(std::move(rec)));
  spec.admit = [this, &state]() { return admitCells(state, false); };

  auto outcome    = runTurn(state, cursor, grant, context, spec);
  const auto code = outcome.result.value_or(
      outcome.cause == kFailCyc || outcome.cause == kFailFuel
          ? std::string(kTurnResultTurnExhausted)
          : std::string(kTurnResultIngestionFault));
  finishLedger(state.pid, ledger.id, code);
  return outcome;
}

} // namespace xanadu::vagent::runtime
