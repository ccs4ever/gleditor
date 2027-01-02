#include "executor.hpp"

#include "../scalar.hpp"
#include "../vortex/vortex_vm.hpp"
#include "../zigzag/arena_manifold.hpp"
#include "bootstrap.hpp"
#include "desugar.hpp"
#include "host_compile.hpp"
#include "kept_values.hpp"
#include "meta.hpp"
#include "module.hpp"
#include "records.hpp"
#include "step_marks.hpp"
#include "term_args.hpp"

#include <charconv>
#include <cmath>
#include <functional>
#include <limits>
#include <unordered_set>

namespace xanadu::vagent {
namespace {

/// A meta verb's target spelled `module:name`, or a bare `name`.
[[nodiscard]] SymbolTarget symbolTargetOf(const std::string_view text) {
  if (const auto colon = text.rfind(':'); colon != std::string_view::npos)
    return {text.substr(0, colon), text.substr(colon + 1)};
  return {std::nullopt, text};
}

using zigzag::CellRef;
using zigzag::DimVector;
using zigzag::vortex::OpcodeKind;
using zigzag::vortex::WorkerContext;
using zigzag::vortex::mesh::ActorError;
using zigzag::vortex::mesh::ActorExecution;

/// What became of a body: it ran through, it failed and its changes go, or the
/// turn cannot go on.
enum class Ran : std::uint8_t { Through, Failed, Fault };

/// The dims the turn walks — every one resolved *before* the base CP:
/// a mint under a live mark is the P17 desync the pre-mark block exists
/// to prevent (§3.2; `findOrMintDimension` files the `d.dims` rank, and
/// even a trailed mint rolls back on `release(m0)`, leaving a DimRef
/// the next turn resolves to a fresh cell).
struct ExecutorDims {
  DimRef dirs;
  DimRef agents;
  DimRef seen;
  DimRef belief;
  DimRef source;
  DimRef evidence;
  DimRef pending;
  DimRef verb;
  DimRef intention;
  DimRef subgoal;
  DimRef outbox;
  DimRef skill;
  DimRef capacity;
  DimRef behavior;
  DimRef extends;
  DimRef fragmentParam;
};

/// `home +d.dirs → directory +d.agents → agent` — walked, never cached,
/// so the read survives re-genesis. `spawnSequence` selects the member:
/// the declared agent is sequence 1, spawned members append in order —
/// the directory rank is the spawn ledger. 0/1 both mean the head.
[[nodiscard]] std::optional<CellRef>
agentCellOf(zigzag::ArenaManifold &arena, zigzag::vortex::VortexCore &core,
            const ExecutorDims &dims, std::uint64_t spawnSequence) {
  const auto wanted = spawnSequence < 2 ? std::size_t{0} : spawnSequence - 1;
  // Flatten every directory's members in directoryMembers' order — the
  // adapter's memberIndex encodes spawnSequence as this same global flat
  // index, so a per-directory read would resolve the wrong member (or
  // none) once a second module's directory joins home +d.dirs.
  std::size_t index = 0;
  for (const CellRef dir : zigzag::rankAfter(arena, core.home(), dims.dirs))
    for (const CellRef member : zigzag::rankAfter(arena, dir, dims.agents)) {
      if (index == wanted) return member;
      ++index;
    }
  return std::nullopt;
}

/// The event symbol carrying @p name as its cell content, in the agent's
/// own declaration table: the module the `ownModule` record names. Never a
/// first match across every module on the rank.
[[nodiscard]] std::optional<CellRef>
eventSymbolNamed(zigzag::ArenaManifold &arena, zigzag::vortex::VortexCore &core,
                 CellRef programRoot, std::string_view name) {
  const auto table = ownDeclarations(arena, core, programRoot);
  if (!table) return std::nullopt;
  return declarationNamed(arena, core, *table, name);
}

/// Every event symbol carrying @p name — one per module that declares
/// it. Same-named events are module-local symbols, so dispatch collects
/// across all of them and lets each clause's +d.holder owner decide
/// which agent it runs for; first-match would silently steal a later
/// module's handlers.
[[nodiscard]] std::vector<CellRef>
eventSymbolsNamed(zigzag::ArenaManifold &arena,
                  zigzag::vortex::VortexCore &core, CellRef programRoot,
                  CellRef agent, std::string_view name) {
  // Symbols live on each module's declaration table, the agent's own table
  // first: the instance image's, which the published module at the same path
  // only templates.
  std::vector<CellRef> out;
  const auto add = [&](CellRef table) {
    if (const auto sym = declarationNamed(arena, core, table, name))
      if (std::ranges::find(out, *sym) == out.end()) out.push_back(*sym);
  };
  const auto own       = agentDeclarations(arena, core, agent);
  const auto ownModule = agentModuleOf(arena, core, agent);
  if (own) add(*own);
  // Every other module whose agent shares this context: each directory's
  // module stamp names its instance table.
  const auto dirs   = core.findOrMintDimension("d.dirs");
  const auto agents = core.findOrMintDimension("d.agents");
  std::vector<std::string> instancePaths;
  if (ownModule) instancePaths.emplace_back(arena.textOf(*ownModule));
  for (const CellRef dir : zigzag::rankAfter(arena, core.home(), dirs))
    if (const auto head = arena.linked(dir, agents, DimVector::POS))
      if (const auto module = agentModuleOf(arena, core, *head)) {
        instancePaths.emplace_back(arena.textOf(*module));
        if (const auto table = declarationTable(arena, core, *module))
          add(*table);
      }
  for (const CellRef module :
       zigzag::rankAfter(arena, programRoot, core.dims().stdlib)) {
    // The published generation of a module whose agent runs in this
    // context is a template: its clauses are the instance table's, so it
    // contributes none.
    if ((ownModule && module == *ownModule) ||
        std::ranges::contains(instancePaths, std::string(arena.textOf(module))))
      continue;
    if (const auto table = declarationTable(arena, core, module);
        table && (!own || *table != *own))
      add(*table);
  }
  return out;
}

/// A bare-name symbol lookup with own-module priority: the agent's own
/// module's `+d.vars` answers first — lowered code names the declaring
/// module's symbols — then eventSymbolNamed's all-modules first-match
/// walk stays the fallback for images whose directories carry no
/// module stamp. Goal adoption, awaited predicates, skill records and
/// answer heads all resolve this way: same-named symbols in sibling
/// modules are distinct decls the checker scoped per program.
[[nodiscard]] std::optional<CellRef>
moduleSymbolNamed(zigzag::ArenaManifold &arena,
                  zigzag::vortex::VortexCore &core, CellRef programRoot,
                  std::optional<CellRef> ownModule, std::string_view name) {
  if (ownModule)
    if (const auto sym = declarationNamed(arena, core, *ownModule, name))
      return sym;
  return eventSymbolNamed(arena, core, programRoot, name);
}

/// The member's durable `pid` record, read back as the mesh identity the
/// adapter's noteMemberPid wrote. Empty when the member never took a wire
/// identity (a shared-image child or an unnamed reference), which is exactly
/// what makes it a local-delivery target.
[[nodiscard]] std::optional<xanadu::identity::ActorPid>
memberPidKey(zigzag::ArenaManifold &arena, zigzag::vortex::VortexCore &core,
             CellRef member) {
  const auto rec = varsRecord(arena, core, member, "$pid", false);
  return rec ? readPid(arena, core, *rec) : std::nullopt;
}

/// Append @p entry to the agent's +d.seen journal and drop the oldest
/// heads while the rank exceeds @p bound — the ringrank's bounded form
/// (§3.1's percept journal; provenance +d.evidence edges are M2).
void journalAppend(zigzag::ArenaManifold &arena, CellRef agent, CellRef entry,
                   DimRef seen, std::size_t bound) {
  zigzag::expectWritten(arena.link(zigzag::rankTail(arena, agent, seen), seen,
                                   DimVector::POS, entry));
  const auto members =
      zigzag::rankAfter(arena, agent, seen) | std::ranges::to<std::vector>();
  const std::size_t excess = members.size() - std::min(bound, members.size());
  for (std::size_t i = 0; i < excess; ++i) unlinkRank(arena, members[i], seen);
}

/// The journal+pending tail every adapter-side raise shares: the seen
/// cell is the dispatchable percept (its `grab` points at the payload
/// whose fields handlers read), the pending record is what the next
/// settle's drain turns into a dispatch.
void queueAdapterPercept(zigzag::ArenaManifold &arena,
                         zigzag::vortex::VortexCore &core, CellRef agent,
                         std::string_view name, CellRef payload,
                         std::size_t journalSize) {
  const auto seen = arena.makeCell(name);
  journalAppend(arena, agent, seen, core.findOrMintDimension("d.seen"),
                journalSize);
  if (const auto rec = varsRecord(arena, core, seen, "grab", true))
    zigzag::expectWritten(arena.link(*rec, core.dims().values, DimVector::POS,
                                     refCell(arena, core, payload)));
  const auto pending = core.findOrMintDimension("d.pending");
  const auto pend    = arena.makeCell(name);
  if (const auto rec = varsRecord(arena, core, pend, "grab", true))
    zigzag::expectWritten(arena.link(*rec, core.dims().values, DimVector::POS,
                                     refCell(arena, core, seen)));
  zigzag::expectWritten(arena.link(zigzag::rankTail(arena, agent, pending),
                                   pending, DimVector::POS, pend));
}

/// One-shot key on the agent's +d.delivered rank — the dedupe the
/// adapter's fault raises need so a redelivery (or the ActorDown
/// trailing an orderly stop) cannot re-raise.
[[nodiscard]] bool adapterOnce(zigzag::ArenaManifold &arena,
                               zigzag::vortex::VortexCore &core, CellRef agent,
                               std::string_view key) {
  const auto delivered = core.findOrMintDimension("d.delivered");
  for (const CellRef idCell : zigzag::rankAfter(arena, agent, delivered))
    if (arena.textOf(idCell) == key) return false;
  zigzag::expectWritten(arena.link(zigzag::rankTail(arena, agent, delivered),
                                   delivered, DimVector::POS,
                                   arena.makeCell(key)));
  return true;
}

/// The int field the turn's `intentionField` reads — duplicated at
/// file scope because the adapter-side raises run outside a turn and
/// have no MetaRuntime bound.
[[nodiscard]] std::int64_t intentionFlag(zigzag::ArenaManifold &arena,
                                         zigzag::vortex::VortexCore &core,
                                         CellRef intention,
                                         std::string_view field) {
  const auto rec = varsRecord(arena, core, intention, field, false);
  if (!rec) return 0;
  const auto v = arena.linked(*rec, core.dims().values, DimVector::POS);
  return v ? arena.asInt64(*v).value_or(0) : 0;
}

/// §"child loss": an intention waiting on a member fails when that
/// member goes away — the settle's awaitFault rung turns the mark
/// into the same else/fault ladder a deadline runs. Every raise that
/// announces a member's end (ChildDown, ChildStopping) walks the
/// parked intentions naming it. awaitPeer compares member `+d.name`
/// text, so the mark survives a Moved's identity swap; only a parked
/// intention (waiting or delegated) is a wait on the member — a
/// stale awaitPeer on a running intention must not fire.
void markPeerWaits(zigzag::ArenaManifold &arena,
                   zigzag::vortex::VortexCore &core, CellRef agent,
                   CellRef member, std::string_view cause) {
  std::string memberName;
  if (const auto n = arena.linked(member, core.dims().name, DimVector::POS))
    memberName = std::string{arena.textOf(*n)};
  if (memberName.empty()) return;
  for (const CellRef intention : zigzag::rankAfter(
           arena, agent, core.findOrMintDimension("d.intention"))) {
    if (intentionFlag(arena, core, intention, "waiting") == 0 &&
        intentionFlag(arena, core, intention, "delegated") == 0)
      continue;
    const auto peer = varsRecord(arena, core, intention, "awaitPeer", false);
    if (!peer) continue;
    const auto v = arena.linked(*peer, core.dims().values, DimVector::POS);
    if (!v || arena.textOf(*v) != memberName) continue;
    if (const auto rec = varsRecord(arena, core, intention, "awaitFault", true))
      zigzag::expectWritten(arena.link(*rec, core.dims().values, DimVector::POS,
                                       arena.makeCell(cause)));
  }
}

} // namespace

VagentExecutor::VagentExecutor(
    std::function<std::optional<std::int64_t>(std::string_view)> settingReader)
    : settingReader_(std::move(settingReader)) {}

std::int64_t VagentExecutor::setting(std::string_view key,
                                     std::int64_t fallback) const {
  if (!settingReader_) return fallback;
  const auto value = settingReader_(key);
  return (value && *value >= 0) ? *value : fallback;
}

std::expected<std::string, ActorError>
VagentExecutor::operator()(const ActorExecution &exec, WorkerContext &ctx) {
  auto &arena = ctx.arena;
  auto &core  = ctx.core;
  auto &vm    = ctx.vm;
  const KeptValues kept(vm);

  fault_.clear();
  notes_.clear();

  // Everything that mints dims or resolves the bind set happens before
  // any mark: arenaDims_ is untrailed (meta.hpp's P17 hazard), and
  // mintMetaBindSet refuses while marks are outstanding.
  // The whole vocabulary the actor language walks resolves here —
  // the M2+ dims come pre-filed so no verb ever mints one under m0.
  ExecutorDims dims;
  dims.dirs          = core.findOrMintDimension("d.dirs");
  dims.agents        = core.findOrMintDimension("d.agents");
  dims.seen          = core.findOrMintDimension("d.seen");
  dims.belief        = core.findOrMintDimension("d.belief");
  dims.source        = core.findOrMintDimension("d.source");
  dims.evidence      = core.findOrMintDimension("d.evidence");
  dims.pending       = core.findOrMintDimension("d.pending");
  dims.verb          = core.findOrMintDimension("d.verb");
  const auto marks   = StepMarks::resolve(core);
  dims.intention     = core.findOrMintDimension("d.intention");
  dims.subgoal       = core.findOrMintDimension("d.subgoal");
  dims.outbox        = core.findOrMintDimension("d.outbox");
  dims.skill         = core.findOrMintDimension("d.skill");
  dims.capacity      = core.findOrMintDimension("d.capacity");
  dims.behavior      = core.findOrMintDimension("d.behavior");
  dims.extends       = core.findOrMintDimension("d.extends");
  dims.fragmentParam = core.findOrMintDimension(fragmentParamDimensionName);

  MetaBindSet binds;
  const CellRef programRoot = core.home();
  if (const auto agent = agentCellOf(arena, core, dims, exec.pid.spawnSequence);
      agent) {
    if (auto minted = mintMetaBindSet(arena, core, programRoot, *agent)) {
      binds = std::move(*minted);
      // The agent's own declaration table: its directory's module stamp,
      // else the home ownModule record the runner filed. The table
      // graft/learn and bare names resolve in.
      if (const auto table = agentDeclarations(arena, core, *agent))
        binds.ownModule = *table;
    }
  }

  const CellRef failOp = vm.mintOpcode(OpcodeKind::Fail, "fail_step");
  // Plan-arm bodies spawn a fresh cursor per attempt (Track 4B); the
  // spawn entry is overwritten by runFragment before the first step,
  // so a Halt placeholder is enough.
  const CellRef armHalt = vm.mintOpcode(OpcodeKind::Halt, "plan_arm");
  // §3.2 order (review r3): the base CP is pushed *before* m0, so its
  // mark sits below m0 and release(m0) is unconditionally well-nested —
  // no zero-write gap to rely on.
  vm.pushChoicePoint(exec.cursor, failOp);
  const auto m0 = arena.mark();
  vm.setCurrentDeweyPath({});

  auto failTurn = [&]() -> std::expected<std::string, ActorError> {
    // Failure: per-statement CPs drop above the base barrier, release(m0)
    // rolls the turn back, backtrack lands on the base CP's fail op.
    vm.cut(1);
    zigzag::expectMarkOrder(arena.release(m0));
    vm.backtrack(exec.cursor);
    return std::unexpected(ActorError::ExecutionFailed);
  };

  const auto boundAgent = zigzag::present(binds.agentCell);
  if (!boundAgent) return failTurn();
  const CellRef agent  = *boundAgent;
  const auto ownModule = zigzag::present(binds.ownModule);

  // $turn++ — mint-and-repoint the seeded record's +d.values scalar:
  // content restates only under ShadowCommit::Values, which nothing opts
  // into (meta.cpp's serial idiom), so an in-place write would rewind at
  // the next genesis.
  std::int64_t turn = 0;
  if (const auto rec = varsRecord(arena, core, agent, "$turn", false)) {
    if (const auto value =
            arena.linked(*rec, core.dims().values, DimVector::POS)) {
      if (const auto current = arena.asInt64(*value)) {
        turn = *current + 1;
        zigzag::expectWritten(
            arena.unlink(*rec, core.dims().values, DimVector::POS));
      }
    }
    zigzag::expectWritten(arena.link(*rec, core.dims().values, DimVector::POS,
                                     arena.makeScalarCell(turn)));
  }

  // §4.1's picked arbitration counters, journaled verbatim on $stats:
  // the replay record (§4.7) reads them from agent state, not the
  // transport. wakes/msgs accumulate the service mix across turns.
  if (const auto rec = varsRecord(arena, core, agent, "$stats", false)) {
    // The seeded value is a scalar placeholder; the first turn swaps
    // it for a stats record cell that per-field vars hang off.
    std::optional<CellRef> existingStats;
    if (const auto v = arena.linked(*rec, core.dims().values, DimVector::POS))
      if (!arena.asInt64(*v)) existingStats = *v;
    CellRef stats;
    if (existingStats) {
      stats = *existingStats;
    } else {
      stats = arena.makeCell();
      if (arena.linked(*rec, core.dims().values, DimVector::POS))
        zigzag::expectWritten(
            arena.unlink(*rec, core.dims().values, DimVector::POS));
      zigzag::expectWritten(
          arena.link(*rec, core.dims().values, DimVector::POS, stats));
    }
    const auto bump = [&](std::string_view name, std::int64_t value) {
      if (const auto r = varsRecord(arena, core, stats, name, true)) {
        if (arena.linked(*r, core.dims().values, DimVector::POS))
          zigzag::expectWritten(
              arena.unlink(*r, core.dims().values, DimVector::POS));
        zigzag::expectWritten(arena.link(*r, core.dims().values, DimVector::POS,
                                         arena.makeScalarCell(value)));
      }
    };
    const auto read = [&](std::string_view name) -> std::int64_t {
      if (const auto r = varsRecord(arena, core, stats, name, false))
        if (const auto v = arena.linked(*r, core.dims().values, DimVector::POS))
          if (const auto n = arena.asInt64(*v)) return *n;
      return 0;
    };
    bump("wakeStreak", static_cast<std::int64_t>(exec.wakeStreak));
    bump("msgStreak", static_cast<std::int64_t>(exec.msgStreak));
    bump("msgs", read("msgs") + (exec.message ? 1 : 0));
    bump("wakes", read("wakes") + (exec.message ? 0 : 1));
  }

  // Journal + dispatch. A wake turn (message absent) carries no percept:
  // it journals nothing and dispatches no `on` handler.
  MetaRuntime meta(core, vm, binds);
  meta.setLimits(MetaRuntimeLimits{
      .maxRegisterOps =
          static_cast<std::size_t>(setting("vagent.max_register_ops", 512)),
      .maxPendingRegisters =
          static_cast<std::size_t>(setting("vagent.max_pending_registers", 64)),
      .maxRegisteredHeads =
          static_cast<std::size_t>(setting("vagent.max_registered_heads", 256)),
      .maxReplayFailures = static_cast<std::size_t>(
          setting("vagent.max_register_replay_failures", 1)),
  });
  const auto maxCycles = static_cast<std::size_t>(std::min<std::uint64_t>(
      exec.grant.maxInstructions == 0 ? 100'000 : exec.grant.maxInstructions,
      std::uint64_t{1'000'000}));

  // One dispatch for both turn kinds: every clause on the named event
  // symbol's +d.clause bank runs — M0 clauses through their +d.spin
  // head directly, learn-clause graphs lacking the descriptor through
  // body_of's session wrapper. False means a refusal — the turn faults.

  // §3.7's staging point — the {kind,target,payload,id} record minted
  // inside m0; the adapter's post-commit drain delivers it. id is the
  // deterministic idempotence triple so a duplicate drain is
  // detectable by key rather than by cell identity.
  const auto stageOutbox =
      [&](std::string_view kind, std::optional<CellRef> payload,
          std::string_view target, std::string_view scope = {},
          std::optional<CellRef> delegator = std::nullopt,
          std::string_view correlation = {}, std::string_view percept = {},
          std::string_view fault = {}, bool preempts = false,
          std::string_view capacity           = {},
          std::optional<CellRef> targetMember = std::nullopt) -> std::string {
    const auto position = std::ranges::to<std::vector>(
                              zigzag::rankAfter(arena, agent, dims.outbox))
                              .size();
    const auto entry = arena.makeCell();
    zigzag::expectWritten(
        arena.link(zigzag::rankTail(arena, agent, dims.outbox), dims.outbox,
                   DimVector::POS, entry));
    const auto outField = [&](std::string_view name, CellRef value) {
      if (const auto rec = varsRecord(arena, core, entry, name, true))
        zigzag::expectWritten(
            arena.link(*rec, core.dims().values, DimVector::POS, value));
    };
    std::string sender;
    if (const auto name = arena.linked(agent, core.dims().name, DimVector::POS))
      sender = std::string{arena.textOf(*name)};
    outField("kind", arena.makeCell(std::string{kind}));
    // The payload is a program-image term cell: its -d.values slot
    // already names it on the marshaled step, and -d.* admits one
    // inbound edge per dim — an edge here would evict the step's own
    // binding (and N entries naming one payload would evict each
    // other). Cross-record references are scalars, like delegator;
    // drainOutbox resolves the ref back to the cell.
    if (payload) outField("payload", refCell(arena, core, *payload));
    outField("target", arena.makeCell(std::string{target}));
    if (!scope.empty()) outField("scope", arena.makeCell(std::string{scope}));
    // The ask-reply fields route reads: `percept` overrides the
    // payload cell's own text because the reply's payload is a bare
    // answer value whose text is the value, not the question name;
    // `correlation` echoes the request id the asker parked on.
    if (!correlation.empty())
      outField("correlation", arena.makeCell(std::string{correlation}));
    if (!percept.empty())
      outField("percept", arena.makeCell(std::string{percept}));
    if (!fault.empty()) outField("fault", arena.makeCell(std::string{fault}));
    // V6's `effect preempts` — the entry carries the signature's
    // modifier so the binding's start-at-once rule survives the drain.
    if (preempts) outField("preempts", arena.makeScalarCell(std::int64_t{1}));
    // An effect's provider name — the host binding's dispatch key;
    // the payload term names only the method.
    if (!capacity.empty())
      outField("capacity", arena.makeCell(std::string{capacity}));
    if (delegator) outField("delegator", refCell(arena, core, *delegator));
    // Member-addressed entries bypass the drain's name resolution —
    // a remote peer's name is not reliably known, its pid is.
    if (targetMember)
      outField("targetMember", refCell(arena, core, *targetMember));
    const auto id = std::format("{}:{}:{}", std::hash<std::string>{}(sender),
                                turn, position);
    outField("id", arena.makeCell(id));
    // §5.5: an event says how many its emitter had sent before it.
    if (kind == "emit") {
      const auto rec   = varsRecord(arena, core, agent, "$emitted", true);
      const auto held  = arena.linked(*rec, core.dims().values, DimVector::POS);
      const auto count = held ? arena.asInt64(*held).value_or(0) : 0;
      zigzag::expectWritten(arena.link(*rec, core.dims().values, DimVector::POS,
                                       arena.makeScalarCell(count + 1)));
      outField("ordinal", arena.makeScalarCell(count));
    }
    // An achieve's own id is its durable correlation token — the
    // remote delegate's refuse/outcome replies echo it through
    // `__correlation`, and the parked intention's `correlation`
    // record matches them back. The wire requestId gets a transport
    // leg suffix the token deliberately doesn't carry.
    if (kind == "achieve" && correlation.empty())
      outField("correlation", arena.makeCell(id));
    return id;
  };

  // How many of a predicate's arguments, from the first, are its key.
  const auto keysOf = [&](std::string_view predicate) -> std::size_t {
    const auto symbol = eventSymbolNamed(arena, core, programRoot, predicate);
    const auto rec =
        symbol ? varsRecord(arena, core, *symbol, "keys", false) : std::nullopt;
    const auto count =
        rec ? arena.linked(*rec, core.dims().values, DimVector::POS)
            : std::nullopt;
    return count ? static_cast<std::size_t>(arena.asInt64(*count).value_or(0))
                 : 0;
  };

  // A record field's text — the string channel delegatorCorrelation,
  // correlation and awaitPeer ride on.
  const auto recordText = [&](CellRef holder,
                              std::string_view name) -> std::string {
    const auto rec = varsRecord(arena, core, holder, name, false);
    if (!rec) return {};
    const auto v = arena.linked(*rec, core.dims().values, DimVector::POS);
    return v ? std::string{arena.textOf(*v)} : std::string{};
  };
  // A remote member is the delegator target a wire reply reaches —
  // distinguished from a local intention by its `pid` record
  // (genesis notes remote members; intentions never carry one).
  const auto remoteMemberRef = [&](std::optional<CellRef> cell) {
    return cell.has_value() &&
           varsRecord(arena, core, *cell, "$pid", false).has_value();
  };
  // A payload term's labelled argument — the wire payload's
  // `status`/`cause` fields.
  const auto fieldText = [&](std::optional<CellRef> holder,
                             std::string_view name) -> std::string {
    if (!holder) return {};
    if (const auto field = termField(core, *holder, name))
      return std::string{arena.textOf(*field)};
    return {};
  };
  // The parked wait a remote reply answers: a `by peer` achieve
  // records its entry id as `correlation` and the adopted child
  // records it as `delegatorCorrelation`; refuse/outcome/cancel echo
  // the same token through `__correlation`.
  const auto intentionByCorrelation =
      [&](std::string_view field,
          std::string_view correlation) -> std::optional<CellRef> {
    if (correlation.empty()) return std::nullopt;
    for (const CellRef i : zigzag::rankAfter(arena, agent, dims.intention))
      if (recordText(i, field) == correlation) return i;
    return std::nullopt;
  };
  // A directory member by name — the cancel/outcome target for a
  // `by peer` delegation whose awaitPeer holds the peer's name.
  const auto memberNamedIn =
      [&](std::string_view name) -> std::optional<CellRef> {
    if (name.empty()) return std::nullopt;
    for (const CellRef dir : zigzag::rankAfter(
             arena, core.home(), core.findOrMintDimension("d.dirs")))
      for (const CellRef m :
           zigzag::rankAfter(arena, dir, core.findOrMintDimension("d.agents")))
        if (const auto n = arena.linked(m, core.dims().name, DimVector::POS))
          if (arena.textOf(*n) == name) return m;
    return std::nullopt;
  };
  // §955's {correlation,status,cause}: an adopted child's end stages
  // the reply the remote delegating achieve waits on. Local
  // delegators keep the intention-field write-back.
  const auto stageOutcome = [&](CellRef intention, std::string_view status,
                                std::string_view cause = {}) {
    const auto delegator = zigzag::present(static_cast<CellRef>(
        meta.intentionField(intention, "delegator").value_or(0)));
    if (!remoteMemberRef(delegator)) return;
    TermBuilder outcome{core, "outcome"};
    outcome.field("status", arena.makeCell(std::string{status}));
    if (!cause.empty())
      outcome.field("cause", arena.makeCell(std::string{cause}));
    const auto payload = outcome.build();
    std::string targetName;
    if (const auto n =
            arena.linked(*delegator, core.dims().name, DimVector::POS))
      targetName = std::string{arena.textOf(*n)};
    stageOutbox("outcome", payload, targetName, {}, std::nullopt,
                recordText(intention, "delegatorCorrelation"), "outcome", {},
                false, {}, delegator);
  };
  // §954: a remote delegated wait that ends early owes the delegate a
  // cancel — best-effort and idempotent, keyed by the achieve's
  // correlation token. awaitPeer's name resolves to the member; an
  // unresolvable peer means there is nothing live to cancel.
  const auto stageCancel = [&](CellRef intention) {
    const auto correlation = recordText(intention, "correlation");
    const auto peer        = memberNamedIn(recordText(intention, "awaitPeer"));
    if (correlation.empty() || !peer) return;
    stageOutbox("cancel", arena.makeCell("cancel"),
                recordText(intention, "awaitPeer"), {}, std::nullopt,
                correlation, "cancel", {}, false, {}, peer);
  };

  // The behavior or skill frame whose body runs, none for the agent's own.
  std::optional<CellRef> bodyOwner;
  // The cells of the `let`s of the spine whose step runs now (§5.2).
  std::vector<CellRef> spineLets;
  // The record of the variable @p name where that body stands: its owner's
  // field, or else the agent's.
  const auto variable = [&](std::string_view name,
                            const bool mint) -> std::optional<CellRef> {
    if (bodyOwner)
      if (const auto own = varsRecord(arena, core, *bodyOwner, name, false))
        return own;
    return varsRecord(arena, core, agent, name, mint);
  };

  // A marshaled peer/target name cell → the directory member name the
  // outbox should carry: `self` resolves to the running agent's
  // member, a bound vars name resolves through the handle the hoist
  // wrote, anything else stays literal. Text only — the record never
  // edge-links a name cell it didn't mint.
  const auto resolvePeer = [&](std::optional<CellRef> nameCell) -> std::string {
    if (!nameCell) return {};
    const auto want = arena.textOf(*nameCell);
    std::optional<CellRef> holder;
    if (want == "self") {
      holder = agent;
    } else if (const auto rec = variable(want, false)) {
      if (const auto v = arena.linked(*rec, core.dims().values, DimVector::POS))
        if (const auto ref = referentOf(arena, *v)) holder = *ref;
    }
    if (!holder) return std::string{want};
    const auto n = arena.linked(*holder, core.dims().name, DimVector::POS);
    return n ? std::string{arena.textOf(*n)} : std::string{want};
  };

  // The member's $parent record → the member cell that spawned it —
  // §7.1's accepts default and §4.5's parent-only stop both ask the
  // lineage question; the top-level agent's record is absent.
  const auto parentOf = [&](CellRef member) -> std::optional<CellRef> {
    if (const auto rec = varsRecord(arena, core, member, "$parent", false))
      if (const auto v = arena.linked(*rec, core.dims().values, DimVector::POS))
        return referentOf(arena, *v);
    return std::nullopt;
  };

  // `parent` resolves to the $parent member — the durable handle the
  // reply idiom needs: the genesis-minted record carries a pid but no
  // name, so a name-routed entry could never reach it. `self` and
  // bound vars keep the name route — `for <var>` fanning out to every
  // same-named member is the semantic the MissingTransport test pins.
  const auto resolvePeerMember =
      [&](std::optional<CellRef> nameCell) -> std::optional<CellRef> {
    if (!nameCell || !StepMarks::has(arena, *nameCell, marks.parentPeer))
      return std::nullopt;
    return parentOf(agent);
  };

  // A marshaled term's arguments → positional CellValues for runFragment:
  // scalar cells keep their literal type, a structured argument (one that is
  // a term with arguments of its own) passes as its ref — the
  // CellRef-as-int64 convention a fragment reads off the param's declared
  // type. Bare text arguments are strings. "Compound" is the argument's own
  // arguments, never its following siblings: those exist for every argument
  // but the last, which made a text argument in any non-final position pass
  // as a ref.
  const auto argValuesOf = [&](CellRef term,
                               std::vector<CellRef> *refs =
                                   nullptr) -> std::vector<CellValue> {
    std::vector<CellValue> out;
    if (refs) refs->clear();
    // MetaRuntime's argRefs align with the values, the null cell standing for
    // an argument that is not a reference.
    const auto noteRef = [&](std::optional<CellRef> ref) {
      if (refs) refs->push_back(zigzag::toWire(ref));
    };
    for (const auto &[position, arg, label] : termArgs(core, term)) {
      if (const auto target = arena.handleTarget(arg)) {
        // A reference cell passes as its referent's number — the stored
        // args chain re-describes its refs this way.
        out.emplace_back(CellReference{*target});
        noteRef(*target);
        continue;
      }
      if (const auto n = arena.asInt64(arg)) {
        out.emplace_back(*n);
        noteRef(std::nullopt);
        continue;
      }
      if (const auto d = arena.asDouble(arg)) {
        out.emplace_back(*d);
        noteRef(std::nullopt);
        continue;
      }
      if (const auto b = arena.asBool(arg)) {
        out.emplace_back(*b);
        noteRef(std::nullopt);
        continue;
      }
      if (isCompound(core, arg)) {
        out.emplace_back(static_cast<std::int64_t>(arg));
        noteRef(arg);
        continue;
      }
      out.emplace_back(std::string{arena.textOf(arg)});
      noteRef(std::nullopt);
    }
    return out;
  };
  // The intention's stored `args` chain back to CellValues — the same
  // positional contract adoptGoal wrote.
  const auto intentionArgs = [&](CellRef i,
                                 std::vector<CellRef> *refs =
                                     nullptr) -> std::vector<CellValue> {
    const auto rec = varsRecord(arena, core, i, "args", false);
    if (!rec) return {};
    const auto chain = arena.linked(*rec, core.dims().values, DimVector::POS);
    return chain ? argValuesOf(*chain, refs) : std::vector<CellValue>{};
  };
  // §5.8's trailing `$owner` slot: only *member* heads (the adopted
  // clause's guard/body/spine fragments, its `else` recovery) declare
  // it — the goal's own condition heads do not — so the owner rides
  // the intention's `owner` field and call sites append it where a
  // member head runs, never blanket into intentionArgs.
  const auto withOwner = [&](std::vector<CellValue> args,
                             CellRef i) -> std::vector<CellValue> {
    if (const auto owner = meta.intentionRef(i, "owner"))
      args.push_back(CellValue{CellReference{*owner}});
    return args;
  };

  // What a head's `$owner` parameter binds for the intention @p i. One with no
  // owner binds nothing, and the callee's #RESOLVE falls back to the agent.
  const auto ownerValue = [&](CellRef i) -> CellValue {
    if (const auto owner = meta.intentionRef(i, "owner"))
      return CellReference{*owner};
    return zigzag::vortex::Absent{};
  };

  // Store a var record's value: a declared `var`'s +d.values names one
  // stable "var.slot" holder — write through it so the cell fragment
  // bindings resolved stays the store (a repoint would orphan it).
  // Unmarked records keep the mint-and-repoint idiom — content writes
  // don't restate under the serial promote, fresh scalars do.
  const auto storeVar = [&](CellRef rec, const CellValue &val) {
    if (const auto holder =
            arena.linked(rec, core.dims().values, DimVector::POS)) {
      if (StepMarks::has(arena, *holder, marks.varSlot)) {
        core.writeValue(*holder, 0, std::nullopt, val);
        return;
      }
    }
    const auto value = zigzag::vortex::makeValueCell(arena, val);
    zigzag::expectWritten(
        arena.link(rec, core.dims().values, DimVector::POS, value));
  };

  // The ref-valued storeVar: `child := spawn A()` / `task := adopt G()`
  // bind a live cell. A var.slot's holder becomes a reference cell naming
  // it (promote relocates a reference by what it names, so no manifest
  // mark is needed); a plain record takes a fresh refCell, the shape
  // outbox refs mint.
  const auto storeVarRef = [&](CellRef rec, CellRef referent) {
    // A bare `none` arrives as position 0 — the null cell is never a live
    // referent. Route it through the scalar store, which also settles
    // the slot as a plain value.
    const auto live = zigzag::present(referent);
    if (!live) {
      storeVar(rec, CellValue{std::int64_t{0}});
      return;
    }
    if (const auto holder =
            arena.linked(rec, core.dims().values, DimVector::POS)) {
      if (StepMarks::has(arena, *holder, marks.varSlot) &&
          core.writeValue(*holder, 0, std::nullopt,
                          CellValue{CellReference{*live}}))
        return;
    }
    zigzag::expectWritten(arena.link(rec, core.dims().values, DimVector::POS,
                                     refCell(arena, core, *live)));
  };

  // A produced reference: every handle the lowering writes is already a
  // reference cell, so runFragment hands it over unconverted.
  const auto producedReference =
      [](const CellValue &val) -> std::optional<CellRef> {
    if (const auto *reference = std::get_if<CellReference>(&val))
      return reference->cell;
    return std::nullopt;
  };

  // §9.2's lifecycle events: a raise journals the percept — it is
  // real §3.1 journal traffic — and enqueues a +d.pending internal
  // event, so `on GoalFailed` dispatches through the ordinary drain
  // rather than inside the settle walk that ended the intention. A
  // settle-phase raise waits for the next turn's drain; one raised
  // during percept dispatch drains right after the dispatch, still
  // clear of the intention walk.
  // Fields marshal as labelled arguments — the event-payload shape
  // emit and `term.field` already read.
  const auto raiseOn =
      [&](CellRef target, std::string_view name,
          std::initializer_list<std::pair<std::string_view, CellRef>> fields) {
        TermBuilder payloadTerm{core, name};
        for (const auto &[key, value] : fields) payloadTerm.field(key, value);
        const auto payload = payloadTerm.build();
        const auto seen    = arena.makeCell(name);
        journalAppend(
            arena, target, seen, dims.seen,
            static_cast<std::size_t>(setting("vagent.journal_size", 64)));
        if (const auto rec = varsRecord(arena, core, seen, "grab", true))
          zigzag::expectWritten(arena.link(*rec, core.dims().values,
                                           DimVector::POS,
                                           refCell(arena, core, payload)));
        const auto pend = arena.makeCell(name);
        if (const auto rec = varsRecord(arena, core, pend, "grab", true))
          zigzag::expectWritten(arena.link(*rec, core.dims().values,
                                           DimVector::POS,
                                           refCell(arena, core, seen)));
        zigzag::expectWritten(
            arena.link(zigzag::rankTail(arena, target, dims.pending),
                       dims.pending, DimVector::POS, pend));
      };
  const auto raise =
      [&](std::string_view name,
          std::initializer_list<std::pair<std::string_view, CellRef>> fields) {
        raiseOn(agent, name, fields);
      };

  const auto goalNameOf = [&](CellRef i) {
    const auto goal = meta.intentionRef(i, "goal");
    return goal ? std::string{arena.textOf(*goal)} : std::string{};
  };

  // The fault arm of §3.5's ladder: count the fault and park for the
  // backoff window; the walker's faulted block owns retry and the
  // drop-when reconsideration at the cap. ready=1 because the ladder
  // only examines ready intentions — a suspension-point fault
  // (await/delegation deadline) would otherwise park forever. Every
  // fault is the running plan's failure, so PlanFailed raises here.
  const auto faultIntention = [&](CellRef i, std::string_view cause) {
    const auto planCell = meta.intentionRef(i, "plan");
    raise("PlanFailed",
          {{"intention", refCell(arena, core, i)},
           {"plan", arena.makeCell(planCell ? arena.textOf(*planCell)
                                            : std::string_view{})},
           {"cause", arena.makeCell(cause)}});
    const auto faults = meta.intentionField(i, "faults").value_or(0);
    meta.setIntentionField(i, "faults", faults + 1);
    meta.setIntentionField(i, "faulted", 1);
    meta.setIntentionField(i, "ready", 1);
    meta.setIntentionField(i, "blocked_until",
                           turn + setting("vagent.intention_backoff", 2));
  };

  // `consume`'s scratch flag: a handler-side host step sets it and
  // dispatchEvent's clause loop breaks after the current handler —
  // the event is spent for *later* handlers only. Turn-scoped, never
  // written to the record; dispatch resets it on entry so a consume
  // inside a plan body can't leak into the next event.
  bool eventConsumed = false;
  // runBody sits behind std::function so a host step (install runs
  // `on install`, which is itself a clause spine) can reach it —
  // lambdas can't forward-reference, and the indirection also lets a
  // lifecycle body's own host verbs recurse through runHostStep.
  // It is given the behavior or skill frame that the body belongs to, if any.
  // `tailOut`, when it is given, receives the value of the last scalar
  // segment, which is what a member call that gives a value binds. It stays
  // empty when no segment gave one. Each call passes its own.
  std::function<Ran(CellRef, const std::vector<CellValue> &,
                    std::optional<CellRef>, std::optional<CellValue> *)>
      runBody;
  // A statement that waited has failed with a cause: its `else` runs, or the
  // plan has failed.
  std::function<void(CellRef, std::string_view)> waitFailed;
  // §3.8 host step: +d.verb names the MetaRuntime entry, +d.vars holds
  // the marshaled args. Peer and turn are implicit — a belief an agent
  // asserts is asserted by that agent on that turn.
  const auto runHostStep =
      [&](CellRef step, std::optional<CellRef> intentionOpt,
          const std::vector<CellValue> &spineArgs = {}) -> bool {
    const auto hostVerb = marks.verbOf(arena, step);
    if (!hostVerb) return false;
    const auto verb  = *hostVerb;
    const auto field = [&](std::string_view name) -> std::optional<CellRef> {
      if (const auto rec = varsRecord(arena, core, step, name, false))
        return arena.linked(*rec, core.dims().values, DimVector::POS);
      return std::nullopt;
    };
    // What the step's own fragments are given: what its body was.
    const auto stepArgs = [&] {
      return intentionOpt
                 ? withOwner(intentionArgs(*intentionOpt), *intentionOpt)
                 : spineArgs;
    };
    // The text a step field holds; empty when the field is absent.
    const auto fieldCellText = [&](std::string_view name) -> std::string {
      const auto cell = field(name);
      return cell ? arena.textOf(*cell) : std::string{};
    };
    // Behavior-member steps carry the stateOwner() descriptor on
    // d.stateagent — memberAgent() is the null cell at behavior lowering, so
    // result holders minted there; agent-member steps lack the edge
    // and keep binding on the executing agent.
    const CellRef bindAgent =
        arena
            .linked(step, core.findOrMintDimension("d.stateagent"),
                    DimVector::POS)
            .value_or(agent);
    // The record that a step's result goes to: a field of the behavior or the
    // skill whose body runs, a `let` of a behavior's, or the agent's own.
    const auto boundRecord =
        [&](std::string_view name) -> std::optional<CellRef> {
      if (bodyOwner)
        if (const auto own = varsRecord(arena, core, *bodyOwner, name, false))
          return own;
      if (bindAgent != agent)
        if (const auto held = varsRecord(arena, core, bindAgent, name, false))
          return held;
      return varsRecord(arena, core, agent, name, true);
    };
    // A step may keep its result in a cell of its own, a `let`'s.
    const auto storeSlot = [&](const CellValue &value) {
      const auto slot = field("slot");
      const auto cell = slot ? referentOf(arena, *slot) : std::nullopt;
      if (cell) core.writeValue(*cell, 0, std::nullopt, value);
      return cell.has_value();
    };
    // The step's `else` head marshals as a reference cell; the park
    // re-mints it — an edge to the marshaled cell is the same
    // single-inbound-slot hazard awaitEvent's payload dodge covers.
    const auto parkElse = [&] {
      if (const auto e = field("else"))
        if (const auto n = referentOf(arena, *e))
          if (const auto rec =
                  varsRecord(arena, core, *intentionOpt, "awaitElse", true))
            zigzag::expectWritten(arena.link(*rec, core.dims().values,
                                             DimVector::POS,
                                             refCell(arena, core, *n)));
    };
    // The peer a remote park is bound to — `ask`/`achieve for` write
    // it so a Down on that member can mark the wait; a peer-less park
    // clears it or a stale name outlives the wait it belonged to.
    const auto awaitPeer = [&](std::string_view peerName) {
      const auto rec =
          varsRecord(arena, core, *intentionOpt, "awaitPeer", true);
      if (!rec) return;
      if (const auto v = arena.linked(*rec, core.dims().values, DimVector::POS))
        zigzag::expectWritten(
            arena.unlink(*rec, core.dims().values, DimVector::POS));
      if (peerName.empty()) return;
      zigzag::expectWritten(arena.link(*rec, core.dims().values, DimVector::POS,
                                       arena.makeCell(peerName)));
    };
    if (verb == HostVerb::Meta) {
      const std::string metaVerb{fieldCellText("verb")};
      // An argument whose expression fails, and with it the call.
      bool argumentFailed = false;
      const std::function<CellValue(std::optional<CellRef>)> evalMetaArg =
          [&](std::optional<CellRef> argOpt) -> CellValue {
        if (!argOpt) return CellValue{std::int64_t{0}};
        const CellRef argCell = *argOpt;
        if (const auto rec = varsRecord(arena, core, argCell, "kind", false)) {
          if (const auto v =
                  arena.linked(*rec, core.dims().values, DimVector::POS)) {
            const auto kindStr = arena.textOf(*v);
            if (kindStr == "subfrag") {
              if (const auto headRef = referentOf(arena, argCell)) {
                const auto outcome = meta.runFragment(*headRef, stepArgs(),
                                                      exec.cursor, maxCycles);
                if (outcome.refusal == MetaRunOutcome::Refusal::None &&
                    outcome.produced && outcome.result) {
                  return *outcome.result;
                }
                argumentFailed = true;
              }
            } else if (kindStr == "ident") {
              const auto varName = arena.textOf(argCell);
              if (intentionOpt) {
                const CellRef intention = *intentionOpt;
                if (const auto r =
                        varsRecord(arena, core, intention, "frame", false)) {
                  if (const auto fv = arena.linked(*r, core.dims().values,
                                                   DimVector::POS)) {
                    if (const auto fn = arena.asInt64(*fv)) {
                      if (*fn != 0 &&
                          arena.contains(static_cast<CellRef>(*fn))) {
                        if (const auto fr = varsRecord(
                                arena, core, static_cast<CellRef>(*fn), varName,
                                false)) {
                          if (const auto val = arena.linked(
                                  *fr, core.dims().values, DimVector::POS)) {
                            if (const auto n = arena.asInt64(*val))
                              return CellValue{*n};
                            if (const auto d = arena.asDouble(*val))
                              return CellValue{*d};
                            if (const auto b = arena.asBool(*val))
                              return CellValue{*b};
                            return CellValue{std::string{arena.textOf(*val)}};
                          }
                        }
                      }
                    }
                  }
                }
                if (const auto r =
                        varsRecord(arena, core, intention, varName, false)) {
                  if (const auto val = arena.linked(*r, core.dims().values,
                                                    DimVector::POS)) {
                    if (const auto ref = arena.handleTarget(*val))
                      return CellValue{CellReference{*ref}};
                    if (const auto n = arena.asInt64(*val))
                      return CellValue{*n};
                    if (const auto d = arena.asDouble(*val))
                      return CellValue{*d};
                    if (const auto b = arena.asBool(*val)) return CellValue{*b};
                    return CellValue{std::string{arena.textOf(*val)}};
                  }
                }
              }
              if (const auto r =
                      varsRecord(arena, core, agent, varName, false)) {
                if (const auto val =
                        arena.linked(*r, core.dims().values, DimVector::POS)) {
                  if (const auto ref = arena.handleTarget(*val))
                    return CellValue{CellReference{*ref}};
                  if (const auto n = arena.asInt64(*val)) return CellValue{*n};
                  if (const auto d = arena.asDouble(*val)) return CellValue{*d};
                  if (const auto b = arena.asBool(*val)) return CellValue{*b};
                  return CellValue{std::string{arena.textOf(*val)}};
                }
              }
              return CellValue{std::string{varName}};
            } else if (kindStr == "list") {
              return CellValue{CellReference{argCell}};
            } else if (kindStr == "cellref") {
              // mintHostStep wraps every payload arg so shared arg
              // cells can't merge the payload's +d.step rank; the
              // wrapper's Int64 content names the real arg cell (an
              // edge would lose its negward slot to the next wrapper
              // naming the same shared arg).
              if (const auto target = arena.handleTarget(argCell))
                return evalMetaArg(*target);
              if (const auto target = arena.asInt64(argCell))
                return evalMetaArg(
                    zigzag::present(static_cast<CellRef>(*target)));
            }
          }
        }
        if (const auto ref = arena.handleTarget(argCell))
          return CellValue{CellReference{*ref}};
        if (const auto n = arena.asInt64(argCell)) return CellValue{*n};
        if (const auto d = arena.asDouble(argCell)) return CellValue{*d};
        if (const auto b = arena.asBool(argCell)) return CellValue{*b};
        return CellValue{std::string{arena.textOf(argCell)}};
      };

      // A cell argument is a reference value; an integer is never a cell.
      const auto asCellOpt =
          [&](const CellValue &cv) -> std::optional<CellRef> {
        if (const auto ref = std::get_if<CellReference>(&cv))
          return zigzag::present(ref->cell);
        return std::nullopt;
      };
      // The MetaRuntime verbs take a cell argument as a bare CellRef, with
      // the null cell for a non-reference value.
      const auto asCell = [&](const CellValue &cv) -> CellRef {
        return zigzag::toWire(asCellOpt(cv));
      };
      const auto asStr = [&](const CellValue &cv) -> std::string {
        if (std::holds_alternative<std::string>(cv))
          return std::get<std::string>(cv);
        if (std::holds_alternative<std::int64_t>(cv))
          return std::to_string(std::get<std::int64_t>(cv));
        return {};
      };
      const auto asFloat = [&](const CellValue &cv) -> double {
        if (std::holds_alternative<double>(cv)) return std::get<double>(cv);
        if (std::holds_alternative<std::int64_t>(cv))
          return static_cast<double>(std::get<std::int64_t>(cv));
        return 0.0;
      };
      const auto asInt = [&](const CellValue &cv) -> std::int64_t {
        if (std::holds_alternative<std::int64_t>(cv))
          return std::get<std::int64_t>(cv);
        if (std::holds_alternative<double>(cv))
          return static_cast<std::int64_t>(std::get<double>(cv));
        return 0;
      };
      // A lookup with no answer reports it as the canonical empty
      // marker, which the step below turns into failure.
      const auto noneRef = CellReference{core.noneCell()};
      const auto optCell = [&](std::optional<CellRef> v) -> CellValue {
        return v ? CellValue{CellReference{*v}} : CellValue{noneRef};
      };
      const auto optStr = [&](std::optional<std::string> v) -> CellValue {
        return v ? CellValue{*v} : CellValue{noneRef};
      };
      const auto optDouble = [&](std::optional<double> v) -> CellValue {
        return v ? CellValue{*v} : CellValue{noneRef};
      };

      std::vector<CellValue> metaArgs;
      if (const auto payload = field("payload")) {
        for (const CellRef argCell :
             zigzag::rankAfter(arena, *payload, core.dims().step)) {
          metaArgs.push_back(evalMetaArg(argCell));
        }
      }
      if (argumentFailed) return false;

      std::optional<CellValue> resVal;
      if (metaVerb == "reify") {
        if (metaArgs.empty()) return false;
        auto res = meta.reify(asCell(metaArgs[0]));
        if (!res) return false;
        resVal = CellValue{CellReference{*res}};
      } else if (metaVerb == "register") {
        if (metaArgs.empty()) return false;
        auto res = meta.registerCode(asCell(metaArgs[0]));
        if (!res) return false;
        resVal = CellValue{CellReference{*res}};
      } else if (metaVerb == "register_all") {
        std::vector<CellRef> heads;
        if (!metaArgs.empty()) {
          if (const auto listOpt = asCellOpt(metaArgs[0])) {
            const CellRef listCell  = *listOpt;
            const bool isInlineList = [&]() {
              if (const auto rec =
                      varsRecord(arena, core, listCell, "kind", false))
                if (const auto v =
                        arena.linked(*rec, core.dims().values, DimVector::POS))
                  return arena.textOf(*v) == "list";
              return arena.textOf(listCell) == "List";
            }();
            const auto range =
                isInlineList
                    ? (zigzag::rankAfter(arena, listCell, core.dims().step) |
                       std::ranges::to<std::vector>())
                    : (zigzag::rank(arena, listCell, core.dims().step) |
                       std::ranges::to<std::vector>());
            for (const CellRef h : range) {
              const auto resolved = evalMetaArg(h);
              if (const auto ref = std::get_if<CellReference>(&resolved))
                heads.push_back(ref->cell);
              else if (const auto target = arena.handleTarget(h))
                heads.push_back(*target);
              else
                heads.push_back(h);
            }
          }
        }
        auto res = meta.registerAll(heads);
        if (!res) return false;
        CellRef outHead = arena.makeCell("List");
        for (CellRef r : *res) {
          zigzag::expectWritten(arena.link(
              zigzag::rankTail(arena, outHead, core.dims().step),
              core.dims().step, DimVector::POS,
              zigzag::vortex::makeReferenceCell(arena, CellReference{r})));
        }
        resVal = CellValue{CellReference{outHead}};
      } else if (metaVerb == "registration") {
        if (metaArgs.empty()) return false;
        auto reg = meta.registration(asCell(metaArgs[0]));
        resVal   = CellValue{std::string(reg)};
      } else if (metaVerb == "validate") {
        if (metaArgs.empty()) return false;
        auto rep = meta.validate(asCell(metaArgs[0]));
        resVal   = CellValue{rep.ok};
      } else if (metaVerb == "dim_named") {
        if (metaArgs.empty()) return false;
        auto d = meta.dimNamed(asStr(metaArgs[0]));
        resVal = optCell(d);
      } else if (metaVerb == "as_body") {
        if (metaArgs.empty()) return false;
        auto b = meta.asBody(asCell(metaArgs[0]));
        resVal = optCell(b);
      } else if (metaVerb == "head_of") {
        if (metaArgs.empty()) return false;
        resVal = metaArgs[0];
      } else if (metaVerb == "var_of") {
        if (metaArgs.size() < 2) return false;
        auto v = meta.varOf(asCell(metaArgs[0]), asStr(metaArgs[1]));
        resVal = optCell(v);
      } else if (metaVerb == "module_named") {
        if (metaArgs.empty()) return false;
        auto m = meta.moduleNamed(asStr(metaArgs[0]));
        resVal = optCell(m);
      } else if (metaVerb == "symbol_named") {
        if (metaArgs.size() < 2) return false;
        auto s = meta.symbolNamed(asStr(metaArgs[0]), asStr(metaArgs[1]));
        resVal = optCell(s);
      } else if (metaVerb == "clauses_of") {
        if (metaArgs.empty()) return false;
        auto cls        = meta.clausesOf(asCell(metaArgs[0]));
        CellRef outHead = arena.makeCell("List");
        for (CellRef c : cls) {
          zigzag::expectWritten(arena.link(
              zigzag::rankTail(arena, outHead, core.dims().step),
              core.dims().step, DimVector::POS,
              zigzag::vortex::makeReferenceCell(arena, CellReference{c})));
        }
        resVal = CellValue{CellReference{outHead}};
      } else if (metaVerb == "test_of") {
        if (metaArgs.empty()) return false;
        auto t = meta.testOf(asCell(metaArgs[0]));
        resVal = optCell(t);
      } else if (metaVerb == "body_of") {
        if (metaArgs.empty()) return false;
        auto b = meta.bodyOf(asCell(metaArgs[0]));
        resVal = optCell(b);
      } else if (metaVerb == "plan_named") {
        if (metaArgs.empty()) return false;
        auto p = meta.planNamed(asStr(metaArgs[0]));
        resVal = optCell(p);
      } else if (metaVerb == "code_named") {
        if (metaArgs.empty()) return false;
        auto c = meta.codeNamed(asStr(metaArgs[0]));
        resVal = optCell(c);
      } else if (metaVerb == "label_of") {
        if (metaArgs.empty()) return false;
        auto lb = meta.labelOf(asCell(metaArgs[0]));
        resVal  = optStr(lb);
      } else if (metaVerb == "weight_of") {
        if (metaArgs.empty()) return false;
        auto w = meta.weightOf(asCell(metaArgs[0]));
        resVal = optDouble(w);
      } else if (metaVerb == "value_of") {
        if (metaArgs.empty()) return false;
        auto v = meta.valueOf(asCell(metaArgs[0]));
        resVal = v.value_or(CellValue{noneRef});
      } else if (metaVerb == "next_rand") {
        if (metaArgs.empty()) return false;
        auto r = meta.nextRand(asCell(metaArgs[0]));
        resVal = CellValue{r};
      } else if (metaVerb == "make_cell") {
        if (metaArgs.empty()) return false;
        CellRef freshCell;
        const auto &val = metaArgs[0];
        if (std::holds_alternative<std::int64_t>(val))
          freshCell = arena.makeScalarCell(std::get<std::int64_t>(val));
        else if (std::holds_alternative<double>(val))
          freshCell = arena.makeScalarCell(std::get<double>(val));
        else if (std::holds_alternative<bool>(val))
          freshCell = arena.makeScalarCell(std::get<bool>(val));
        else if (std::holds_alternative<std::string>(val))
          freshCell = arena.makeCell(std::get<std::string>(val));
        else if (const auto *ref = std::get_if<CellReference>(&val))
          // A cell made from a cell is a reference cell: value_of hands
          // the referent back, as a scalar cell's value comes back.
          freshCell = zigzag::vortex::makeReferenceCell(arena, *ref);
        else
          freshCell = arena.makeCell();
        resVal = CellValue{CellReference{freshCell}};
      } else if (metaVerb == "program") {
        resVal = CellValue{CellReference{meta.program()}};
      } else if (metaVerb == "agent_cell") {
        resVal = CellValue{CellReference{meta.agentCell()}};
      } else if (metaVerb == "none_cell") {
        // The canonical Opt-none payload — the same noneCell reference
        // #OPT_* host ops and optCell() compare
        // args[0] against, so a `none` literal can mint it through
        // make_cell rather than needing an Opt-typed binding.
        resVal = CellValue{CellReference{core.noneCell()}};
      } else if (metaVerb == "str_to_double") {
        // Total Float parse for emit_lit's lit.float arm: the R1
        // payload is the source spelling (underscores included), so
        // mirror the C++ literal path — strip '_', from_chars the
        // whole string, require a finite double. lit.float payloads
        // are pre-validated, so an unparseable arg folds to 0.0 rather
        // than needing an Opt<Float> the emitter cannot yet unwrap.
        if (metaArgs.empty()) return false;
        auto spelling = asStr(metaArgs[0]);
        std::erase(spelling, '_');
        double value{};
        const auto parsed = std::from_chars(
            spelling.data(), spelling.data() + spelling.size(), value);
        resVal = CellValue{(parsed.ec == std::errc{} &&
                            parsed.ptr == spelling.data() + spelling.size() &&
                            std::isfinite(value))
                               ? value
                               : 0.0};
      } else if (metaVerb == "graft_where") {
        if (metaArgs.size() < 2) return false;
        auto m = meta.graftWhere(asCell(metaArgs[0]), asCell(metaArgs[1]));
        if (!m) return false;
      } else if (metaVerb == "graft_body") {
        if (metaArgs.size() < 2) return false;
        auto m = meta.graftBody(asCell(metaArgs[0]), asCell(metaArgs[1]));
        if (!m) return false;
      } else if (metaVerb == "graft_plan") {
        if (metaArgs.size() < 4) return false;
        auto r = meta.graftPlan(symbolTargetOf(asStr(metaArgs[0])),
                                asStr(metaArgs[1]), asCell(metaArgs[2]),
                                asCell(metaArgs[3]));
        if (!r) return false;
        resVal = CellValue{CellReference{*r}};
      } else if (metaVerb == "graft_handler") {
        if (metaArgs.size() < 5) return false;
        auto r = meta.graftHandler(symbolTargetOf(asStr(metaArgs[0])),
                                   asStr(metaArgs[1]), asCell(metaArgs[2]),
                                   asCell(metaArgs[3]), asInt(metaArgs[4]));
        if (!r) return false;
        resVal = CellValue{CellReference{*r}};
      } else if (metaVerb == "graft_method") {
        if (metaArgs.size() < 3) return false;
        auto r = meta.graftMethod(symbolTargetOf(asStr(metaArgs[0])),
                                  asStr(metaArgs[1]), asCell(metaArgs[2]));
        if (!r) return false;
        resVal = CellValue{CellReference{*r}};
      } else if (metaVerb == "prune") {
        if (metaArgs.empty()) return false;
        auto m = meta.prune(asCell(metaArgs[0]));
        if (!m) return false;
      } else if (metaVerb == "learn_where") {
        if (metaArgs.size() < 2) return false;
        auto m = meta.learnWhere(asCell(metaArgs[0]), asCell(metaArgs[1]));
        if (!m) return false;
      } else if (metaVerb == "learn_body") {
        if (metaArgs.size() < 2) return false;
        auto m = meta.learnBody(asCell(metaArgs[0]), asCell(metaArgs[1]));
        if (!m) return false;
      } else if (metaVerb == "learn_plan") {
        if (metaArgs.size() < 4) return false;
        auto r = meta.learnPlan(symbolTargetOf(asStr(metaArgs[0])),
                                asStr(metaArgs[1]), asCell(metaArgs[2]),
                                asCell(metaArgs[3]));
        if (!r) return false;
        resVal = CellValue{CellReference{*r}};
      } else if (metaVerb == "learn_handler") {
        if (metaArgs.size() < 5) return false;
        auto r = meta.learnHandler(symbolTargetOf(asStr(metaArgs[0])),
                                   asStr(metaArgs[1]), asCell(metaArgs[2]),
                                   asCell(metaArgs[3]), asInt(metaArgs[4]));
        if (!r) return false;
        resVal = CellValue{CellReference{*r}};
      } else if (metaVerb == "learn_method") {
        if (metaArgs.size() < 3) return false;
        auto r = meta.learnMethod(symbolTargetOf(asStr(metaArgs[0])),
                                  asStr(metaArgs[1]), asCell(metaArgs[2]));
        if (!r) return false;
        resVal = CellValue{CellReference{*r}};
      } else if (metaVerb == "unlearn") {
        if (metaArgs.empty()) return false;
        auto m = meta.unlearn(asCell(metaArgs[0]));
        if (!m) return false;
      } else if (metaVerb == "set_weight") {
        if (metaArgs.size() < 2) return false;
        auto m = meta.setWeight(asCell(metaArgs[0]), asFloat(metaArgs[1]));
        if (!m) return false;
      } else if (metaVerb == "sprout_synapse") {
        if (metaArgs.size() < 3) return false;
        auto r = meta.sproutSynapse(asStr(metaArgs[0]), asStr(metaArgs[1]),
                                    asFloat(metaArgs[2]));
        if (!r) return false;
        resVal = CellValue{CellReference{*r}};
      } else if (metaVerb == "join_batch") {
        if (metaArgs.empty()) return false;
        bool ok = meta.joinBatch(asCell(metaArgs[0]));
        resVal  = CellValue{ok};
      } else if (metaVerb == "build_fragment") {
        if (metaArgs.empty()) return false;
        auto bf = meta.buildFragmentFromSpec(asCell(metaArgs[0]));
        resVal  = optCell(bf);
      } else if (metaVerb == "compile_fragment") {
        if (metaArgs.size() < 4) return false;
        auto cf = hostCompileFragment(meta, core, vm, asStr(metaArgs[0]),
                                      asCell(metaArgs[1]), asStr(metaArgs[2]),
                                      asCell(metaArgs[3]));
        resVal  = optCell(cf);
      } else if (metaVerb == "boot_writer") {
        auto boot = ensureBootstrapPair(core, vm, programRoot);
        if (!boot) return false;
        resVal = CellValue{CellReference{boot->writer}};
      } else if (metaVerb == "boot_linker") {
        auto boot = ensureBootstrapPair(core, vm, programRoot);
        if (!boot) return false;
        resVal = CellValue{CellReference{boot->linker}};
      } else if (metaVerb == "grab_of") {
        if (metaArgs.empty()) return false;
        auto g = meta.grabOf(asCell(metaArgs[0]));
        resVal = optCell(g);
      } else if (metaVerb == "step_of") {
        if (metaArgs.empty()) return false;
        auto s = meta.stepOf(asCell(metaArgs[0]));
        resVal = optCell(s);
      } else if (metaVerb == "values_of") {
        if (metaArgs.empty()) return false;
        auto v = meta.valuesOf(asCell(metaArgs[0]));
        resVal = optCell(v);
      } else if (metaVerb == "set_values") {
        if (metaArgs.size() < 2) return false;
        bool ok = meta.setValues(asCell(metaArgs[0]), asCell(metaArgs[1]));
        resVal  = CellValue{ok};
      } else if (metaVerb == "set_var") {
        if (metaArgs.size() < 3) return false;
        bool ok = meta.setVar(asCell(metaArgs[0]), asStr(metaArgs[1]),
                              asCell(metaArgs[2]));
        resVal  = CellValue{ok};
      } else if (metaVerb == "link_of") {
        if (metaArgs.size() < 2) return false;
        auto l = meta.linkOf(asCell(metaArgs[0]), asStr(metaArgs[1]));
        resVal = optCell(l);
      } else if (metaVerb == "link_or") {
        if (metaArgs.size() < 3) return false;
        resVal = CellValue{CellReference{meta.linkOr(
            asCell(metaArgs[0]), asStr(metaArgs[1]), asCell(metaArgs[2]))}};
      } else if (metaVerb == "links_of") {
        if (metaArgs.size() < 2) return false;
        CellRef outHead = arena.makeCell("List");
        for (CellRef c :
             meta.linksOf(asCell(metaArgs[0]), asStr(metaArgs[1]))) {
          zigzag::expectWritten(arena.link(
              zigzag::rankTail(arena, outHead, core.dims().step),
              core.dims().step, DimVector::POS,
              zigzag::vortex::makeReferenceCell(arena, CellReference{c})));
        }
        resVal = CellValue{CellReference{outHead}};
      } else if (metaVerb == "set_link") {
        if (metaArgs.size() < 3) return false;
        bool ok = meta.setLink(asCell(metaArgs[0]), asStr(metaArgs[1]),
                               asCell(metaArgs[2]));
        resVal  = CellValue{ok};
      } else if (metaVerb == "append_link") {
        if (metaArgs.size() < 3) return false;
        bool ok = meta.appendLink(asCell(metaArgs[0]), asStr(metaArgs[1]),
                                  asCell(metaArgs[2]));
        resVal  = CellValue{ok};
      } else if (metaVerb == "mint_op") {
        if (metaArgs.empty()) return false;
        // The kind arrives as an ABI label ("Add", "ScanPush") or the
        // persisted kind int — the same dual the arity table's cells
        // carry. An optional second Str arg is the Nop `#`-dispatch
        // label; every other kind ignores it.
        std::optional<CellRef> minted;
        std::string label;
        if (metaArgs.size() > 1)
          if (const auto *s = std::get_if<std::string>(&metaArgs[1]))
            label = *s;
        if (const auto *i = std::get_if<std::int64_t>(&metaArgs[0])) {
          minted = meta.mintOpKind(*i, label);
        } else if (const auto *s = std::get_if<std::string>(&metaArgs[0])) {
          minted = meta.mintOpNamed(*s, label);
        }
        resVal = optCell(minted);
      } else if (metaVerb == "op_bind_in" || metaVerb == "op_bind_out") {
        if (metaArgs.size() < 2) return false;
        const auto op   = asCell(metaArgs[0]);
        const auto cell = asCell(metaArgs[1]);
        const bool ok   = metaVerb == "op_bind_in" ? meta.bindOpInput(op, cell)
                                                   : meta.bindOpOutput(op, cell);
        resVal          = CellValue{ok};
      } else {
        return false;
      }

      // A verb with no answer fails its step, so the spine fails and the
      // place it would bind keeps what it held. A verb that only acts
      // succeeds with () and binds nothing. none_cell alone answers the
      // empty marker itself: it is how an empty place is written.
      if (resVal && metaVerb != "none_cell") {
        if (const auto *done = std::get_if<bool>(&*resVal)) {
          if (!*done) {
            return false;
          }
          resVal.reset();
        } else if (*resVal == CellValue{noneRef}) {
          return false;
        }
      }

      auto boundVarCell = field("out");
      if (!boundVarCell) boundVarCell = field("result");
      if (resVal && storeSlot(*resVal)) return true;
      if (boundVarCell && resVal) {
        const auto varName = arena.textOf(*boundVarCell);
        const auto bindVal = [&](CellRef target, const CellValue &val) {
          if (const auto rec = varsRecord(arena, core, target, varName, true)) {
            // Meta-verb results bind like a scalar `:=` assign. A cell
            // result is a reference value, which makeValueCell writes as
            // a reference cell the fragment's operands read through.
            storeVar(*rec, val);
          }
        };
        if (intentionOpt) {
          bindVal(*intentionOpt, *resVal);
          if (const auto rec =
                  varsRecord(arena, core, *intentionOpt, "frame", false)) {
            if (const auto v =
                    arena.linked(*rec, core.dims().values, DimVector::POS)) {
              if (const auto f = arena.asInt64(*v)) {
                if (*f != 0 && arena.contains(static_cast<CellRef>(*f))) {
                  bindVal(static_cast<CellRef>(*f), *resVal);
                }
              }
            }
          }
        }
        if (const auto rec = boundRecord(varName)) storeVar(*rec, *resVal);
      }
      return true;
    }
    // §5.2: a member `def`/`answer` whose body holds a host verb lowers
    // as a +d.step spine — `sym +d.values` names the spine root instead
    // of a +d.entry fragment head. member:call resolves the symbol to
    // that root and runs its body with the marshalled argument values:
    // the executor-owned invocation channel RunCall can't provide,
    // since host steps need runHostStep's context. `target` carries the
    // symbol cell ref so forward references resolve at run.
    if (verb == HostVerb::MemberCall) {
      // `target` is a reference to the callee symbol's cell, as the
      // argument heads below are references, so two
      // member:call steps can name the same method without contending for
      // the symbol's single -d.values reciprocal slot.
      std::optional<CellRef> methodCell;
      auto owner = bodyOwner;
      if (const auto slot = field("method")) {
        // A capacity's method and the frame it belongs to are what `install`
        // left in the agent's cells.
        const auto left = [&](const std::optional<CellRef> at) {
          const auto cell = at ? referentOf(arena, *at) : std::nullopt;
          return cell ? arena.handleTarget(*cell) : std::nullopt;
        };
        methodCell = left(slot);
        owner      = left(field("frame"));
        if (!methodCell || !owner) return false;
      } else {
        const auto targetCell = field("target");
        const auto symbol =
            targetCell ? referentOf(arena, *targetCell) : std::nullopt;
        if (!symbol) return false;
        methodCell = arena.linked(*symbol, core.dims().values, DimVector::POS);
      }
      if (!methodCell || !arena.contains(*methodCell)) return false;
      // None if the argument's own expression fails, and with it the call.
      const auto evalMemberArg =
          [&](CellRef argCell) -> std::optional<CellValue> {
        if (const auto rec = varsRecord(arena, core, argCell, "kind", false)) {
          if (const auto v =
                  arena.linked(*rec, core.dims().values, DimVector::POS)) {
            const auto kind = arena.textOf(*v);
            const auto of   = referentOf(arena, argCell);
            if (kind == "slot" && of) {
              // A state-side/spine-frame name marshaled as its stable
              // slot cell — factValue reads the name's current value,
              // the same live-value channel event fields use.
              return meta.factValue(*of);
            }
            if (kind == "subfrag" && of) {
              const auto outcome =
                  meta.runFragment(*of, stepArgs(), exec.cursor, maxCycles);
              return outcome.refusal == MetaRunOutcome::Refusal::None &&
                             outcome.produced
                         ? outcome.result
                         : std::nullopt;
            }
          }
        }
        return meta.factValue(argCell);
      };
      std::vector<CellValue> callArgs;
      if (const auto payload = field("payload"))
        for (const CellRef argCell :
             zigzag::rankAfter(arena, *payload, core.dims().step)) {
          auto value = evalMemberArg(argCell);
          if (!value) return false;
          callArgs.push_back(*std::move(value));
        }
      // A skill/behavior member's spine declares a trailing `$owner` Cell
      // param — the spine root's needsOwner record marks it. Its caller is a
      // member of the same one, whose frame or instance it takes.
      // Another skill of the capacity may have a method that is a fragment,
      // with the same param.
      const bool fragment =
          arena
              .linked(*methodCell, core.findOrMintDimension("d.entry"), Posward)
              .has_value();
      if (fragment || varsRecord(arena, core, *methodCell, "needsOwner", false))
        callArgs.emplace_back(CellReference{owner.value_or(agent)});
      // Value-position member call: `x := helper()` mints this step with
      // the place that takes the value, the spine's scalar tail.
      std::optional<CellValue> tail;
      if (fragment) {
        const auto outcome =
            meta.runFragment(*methodCell, callArgs, exec.cursor, maxCycles);
        if (outcome.refusal != MetaRunOutcome::Refusal::None ||
            !outcome.produced)
          return false;
        tail = outcome.result;
      } else {
        // The callee may be the caller again, on the same cells.
        std::vector<std::pair<CellRef, CellValue>> saved;
        for (const CellRef cell : spineLets)
          if (const auto value = core.render(cell))
            saved.emplace_back(cell, *value);
        const auto lets = std::exchange(spineLets, {});
        const auto ran  = runBody(*methodCell, callArgs, owner, &tail);
        spineLets       = lets;
        for (const auto &[cell, value] : saved)
          core.writeValue(cell, 0, std::nullopt, value);
        if (ran != Ran::Through) return false;
      }
      if (tail && storeSlot(*tail)) return true;
      auto boundVarCell = field("out");
      if (!boundVarCell) boundVarCell = field("result");
      // A reference result arrives as a CellReference value (an integer is
      // never a cell), so the tail stores as it is.
      if (boundVarCell && tail)
        if (const auto rec = boundRecord(arena.textOf(*boundVarCell)))
          storeVar(*rec, *tail);
      return true;
    }
    if (verb == HostVerb::Consume) {
      eventConsumed = true;
      return true;
    }
    if (verb == HostVerb::Adopt) {
      const auto goalName = field("goal");
      if (!goalName) return false;
      const auto goal = moduleSymbolNamed(arena, core, programRoot, ownModule,
                                          arena.textOf(*goalName));
      if (!goal) return false;
      // Concurrent-intention bound — the verb sees no settings, so the
      // caller enforces the rank-size cap here.
      const auto live = zigzag::rankAfter(arena, agent, dims.intention) |
                        std::ranges::to<std::vector>();
      if (live.size() >=
          static_cast<std::size_t>(setting("vagent.max_intentions", 32)))
        return false;
      std::vector<CellRef> argRefs;
      auto child = meta.adoptGoal(
          *goal, turn,
          static_cast<std::size_t>(setting("vagent.condition_turn_fuel", 256)),
          argValuesOf(*goalName, &argRefs), argRefs);
      if (!child) return false;
      // The hoist's result binding: `task := adopt G()` lands the
      // child's record ref on the agent's vars under the bound name —
      // the Intention-typed handle drop reads back.
      if (const auto bound = field("result"))
        if (const auto rec = variable(arena.textOf(*bound), true))
          storeVarRef(*rec, *child);
      return true;
    }
    if (verb == HostVerb::Emit) {
      auto payload = field("payload");
      if (const auto value = field("value")) {
        const auto head = referentOf(arena, *value);
        if (!head) return false;
        const auto held =
            meta.runFragment(*head, stepArgs(), exec.cursor, maxCycles);
        if (held.refusal != MetaRunOutcome::Refusal::None || !held.produced ||
            !held.result)
          return false;
        payload = producedReference(*held.result);
      } else if (payload) {
        payload = settledTerm(core, *payload);
      }
      if (!payload) return false;
      // in names the scope, for the recipients; an untargeted emit
      // keeps the schema's 0 — the adapter reads a text target as a
      // delivery address, 0 as broadcast/self. resolvePeer turns
      // `for <bound var>`/`self` into the member name the record
      // must carry — a sender-local binding has no meaning off-agent.
      const auto target = field("target");
      const auto scope  = field("scope");
      // A resolved member rides targetMember — the drain's
      // member-addressed arm reaches a remote peer by pid whether or
      // not the record carries a name ($parent never does) — while a
      // plain name keeps the directory's name route.
      const auto member = resolvePeerMember(target);
      stageOutbox("emit", payload,
                  target ? resolvePeer(target) : std::string{"0"},
                  scope ? arena.textOf(*scope) : std::string_view{},
                  std::nullopt, {}, {}, {}, false, {}, member);
      return true;
    }
    if (verb == HostVerb::Tell || verb == HostVerb::Untell) {
      // Same staging as emit: the peer name rides target, the fact
      // rides payload — the receiver-side assert is the adapter's
      // delivery work, not the turn's.
      const auto peer = field("peer");
      const auto fact = field("payload");
      if (!peer || !fact) return false;
      const auto payload = settledTerm(core, *fact);
      if (!payload) return false;
      stageOutbox(hostVerbName(verb), payload, resolvePeer(peer),
                  std::string_view{}, std::nullopt, {}, {}, {}, false, {},
                  resolvePeerMember(peer));
      return true;
    }
    if (verb == HostVerb::Stop) {
      // §4.5's orderly stop runs `on Destroy` before the stop lands:
      // `destroying` parks every later phase but the pending drain,
      // where the Destroy dispatch flips the record to `stopped`.
      // `self` resolves to the running agent — the current spine
      // still finishes (statement-boundary semantics).
      const auto peer = field("peer");
      if (!peer) return false;
      const auto want = arena.textOf(*peer);
      std::optional<CellRef> targetOpt;
      if (want == "self") {
        targetOpt = agent;
      } else {
        // A bound member var names its cell directly — resolvePeer
        // runs the same var-then-name order for delivery targets.
        if (const auto rec = variable(want, false))
          if (const auto v =
                  arena.linked(*rec, core.dims().values, DimVector::POS))
            if (const auto ref = referentOf(arena, *v)) targetOpt = *ref;
        if (!targetOpt)
          for (const CellRef dir :
               zigzag::rankAfter(arena, programRoot, dims.dirs))
            for (const CellRef peer_ :
                 zigzag::rankAfter(arena, dir, dims.agents))
              if (const auto name =
                      arena.linked(peer_, core.dims().name, DimVector::POS);
                  name && arena.textOf(*name) == want)
                targetOpt = peer_;
      }
      if (!targetOpt) return false;
      const CellRef target = *targetOpt;
      const auto flagged   = [&](std::string_view which) {
        if (const auto rec = varsRecord(arena, core, target, which, false))
          if (const auto v =
                  arena.linked(*rec, core.dims().values, DimVector::POS))
            if (const auto flag = arena.asInt64(*v)) return *flag != 0;
        return false;
      };
      // §7.1's stop performative is "accepted from the parent only" —
      // self, and the members this agent spawned. A stop aimed
      // anywhere else is refused, not silently dropped.
      if (target != agent && parentOf(target) != agent) return false;
      // A member with a wire identity is a remote peer: its
      // destroying flag and Destroy queue belong to its own agent,
      // which the member-addressed send asks to run §4.5 — the
      // child's ChildStopping reports back over the same arm rather
      // than being raised here.
      if (target != agent)
        if (const auto peerKey = memberPidKey(arena, core, target);
            peerKey && peerKey != memberPidKey(arena, core, agent)) {
          stageOutbox("stop", std::nullopt, {}, {}, std::nullopt, {}, "stop",
                      {}, false, {}, target);
          return true;
        }
      if (flagged("$stopped") || flagged("$destroying")) return true;
      if (const auto rec = varsRecord(arena, core, target, "$destroying", true))
        zigzag::expectWritten(
            arena.link(*rec, core.dims().values, DimVector::POS,
                       arena.makeScalarCell(std::int64_t{1})));
      raiseOn(target, "Destroy", {});
      // §4.5's announcement is at once — the parent learns the child
      // is stopping when the stop lands, not when the child's own
      // pump finishes `on Destroy`. The dedupe key is shared with
      // the adapter-side report so a terminate/lease/init already
      // observed suppresses this raise instead of doubling it.
      // `stop` is the only orderly path the executor has —
      // terminate, lease and init failures stage theirs adapter-side.
      if (const auto parentOpt = parentOf(target)) {
        const CellRef parent = *parentOpt;
        if (adapterOnce(arena, core, parent,
                        std::format("childstopping:{}", target)))
          raiseOn(parent, "ChildStopping",
                  {{"child", refCell(arena, core, target)},
                   {"cause", arena.makeCell("stop")}});
        // "The parent reports one ChildStopping even when the
        // runtime's ActorDown follows it" — pre-marking the member's
        // down key makes that a fact of the delivered journal rather
        // than a race the adapter has to lose.
        (void)adapterOnce(arena, core, parent,
                          std::format("childdown:{}", target));
        // A self-stop fails the parent's waits on this member by
        // name; a child-stop fails this agent's own waits on it.
        markPeerWaits(arena, core, parent, target, "stop");
      }
      markPeerWaits(arena, core, agent, target, "stop");
      return true;
    }
    if (verb == HostVerb::Drop) {
      // `drop task`: the handle names the agent vars record an
      // expression-position adopt wrote its result into. The value is
      // the intention's record ref — unlink it off the rank and fault
      // any delegator, the same notification a dropped subgoal sends.
      const auto handle = field("handle");
      if (!handle) return false;
      const auto rec    = variable(arena.textOf(*handle), false);
      const auto refOpt = [&]() -> std::optional<CellRef> {
        if (!rec) return std::nullopt;
        if (const auto v =
                arena.linked(*rec, core.dims().values, DimVector::POS))
          return referentOf(arena, *v);
        return std::nullopt;
      }();
      if (!refOpt) return true; // none-bound handle: vacuous drop
      const CellRef ref    = *refOpt;
      const auto delegator = meta.intentionField(ref, "delegator").value_or(0);
      if (remoteMemberRef(zigzag::present(static_cast<CellRef>(delegator)))) {
        stageOutcome(ref, "dropped");
      } else if (delegator != 0) {
        waitFailed(static_cast<CellRef>(delegator), "dropped");
      }
      stageCancel(ref);
      raise("GoalDropped", {{"intention", refCell(arena, core, ref)},
                            {"goal", arena.makeCell(goalNameOf(ref))}});
      unlinkRank(arena, ref, dims.intention);
      return true;
    }
    if (verb == HostVerb::Spawn) {
      // The child's durable half of the society: a directory member
      // with its own $-seeded records. The program image it binds is
      // the adapter's spawn-completion work — the cell and name exist
      // now, which is what `child`'s binding needs.
      const auto nameField = field("name");
      if (!nameField) return false;
      const auto child = arena.makeCell();
      zigzag::expectWritten(
          arena.link(child, core.dims().name, DimVector::POS,
                     arena.makeCell(arena.textOf(*nameField))));
      // `in <space>` rides +d.space on the member — the flat
      // directory's only space relation; route filters scoped emits
      // by it. The declared agent carries none, so `in inner` never
      // delivers back to the program's own agent.
      if (const auto scopeField = field("scope"))
        zigzag::expectWritten(arena.link(
            child, core.findOrMintDimension("d.space"), DimVector::POS,
            arena.makeCell(arena.textOf(*scopeField))));
      // The child is a new incarnation of the *spawner's* agent type —
      // it must file on the spawner's own directory or agentTypeCellOf
      // resolves a same-named declaration in another module and the
      // child's clauses never match their +d.holder owner. The first
      // directory stays the fallback for members on no stamped dir.
      std::optional<CellRef> dir;
      if (const auto own =
              memberDirectoryOf(arena, core, dims.dirs, dims.agents, agent))
        dir = *own;
      else
        for (const CellRef d :
             zigzag::rankAfter(arena, programRoot, dims.dirs)) {
          dir = d;
          break;
        }
      if (!dir) return false;
      zigzag::expectWritten(
          arena.link(zigzag::rankTail(arena, *dir, dims.agents), dims.agents,
                     DimVector::POS, child));
      for (const auto seed : {"$turn", "$step", "$stats"})
        if (const auto rec = varsRecord(arena, core, child, seed, true))
          zigzag::expectWritten(
              arena.link(*rec, core.dims().values, DimVector::POS,
                         arena.makeScalarCell(std::int64_t{0})));
      // The lineage record §7.1's accepts default and §4.5's
      // parent-only stop read — a scalar ref like every cross-record
      // handle, since -d.* pairs one inbound edge per dim.
      if (const auto rec = varsRecord(arena, core, child, "$parent", true))
        zigzag::expectWritten(arena.link(*rec, core.dims().values,
                                         DimVector::POS,
                                         refCell(arena, core, agent)));
      // The wire half the adapter owes: the member exists, so the
      // entry's payload is the member cell itself — the drain turns
      // it into noteSpawnRequest + a spawn send, with the entry id
      // as the request's durable correlation.
      stageOutbox("spawn", child, {});
      if (const auto bound = field("result"))
        if (const auto rec = variable(arena.textOf(*bound), true))
          storeVarRef(*rec, child);
      return true;
    }
    if (verb == HostVerb::Ask) {
      // Question staging + suspension in one step: the request rides
      // the outbox for the adapter, and the intention parks waiting
      // on a journal percept under the question's name — the same
      // functor-text match await uses. The within bound rides
      // awaitDeadline; expiry takes the fault ladder.
      if (!intentionOpt) return false;
      const CellRef intention = *intentionOpt;
      const auto peer         = field("peer");
      const auto question     = field("payload");
      const auto deadline     = field("deadline");
      if (!peer || !question || !deadline) return false;
      const auto payload = settledTerm(core, *question);
      if (!payload) return false;
      const auto turns = arena.asInt64(*deadline);
      if (!turns) return false;
      // The staged entry's id is the request's correlation token: the
      // adapter echoes it on the answer's journal cell, and the wake
      // match requires it — two outstanding `stock` asks can no
      // longer cross-resolve.
      const auto peerName = resolvePeer(peer);
      const auto requestId =
          stageOutbox("ask", payload, peerName, {}, std::nullopt, {}, {}, {},
                      false, {}, resolvePeerMember(peer));
      awaitPeer(peerName);
      if (const auto rec =
              varsRecord(arena, core, intention, "awaitCorr", true))
        zigzag::expectWritten(arena.link(*rec, core.dims().values,
                                         DimVector::POS,
                                         arena.makeCell(requestId)));
      // awaitEvent must not reuse the payload cell: -d.values pairs
      // one inbound neighbor per cell, so a second link here would
      // evict the outbox entry's payload edge (the +d.holder finding,
      // again). The wake matcher only needs the functor's text.
      if (const auto rec =
              varsRecord(arena, core, intention, "awaitEvent", true))
        zigzag::expectWritten(
            arena.link(*rec, core.dims().values, DimVector::POS,
                       arena.makeCell(arena.textOf(*payload))));
      // `r := ask ...`: the hoist's result name survives the park on
      // the intention — the wake match writes the answer percept's
      // handle under it.
      if (const auto bound = field("result"))
        if (const auto rec =
                varsRecord(arena, core, intention, "awaitBind", true))
          zigzag::expectWritten(
              arena.link(*rec, core.dims().values, DimVector::POS,
                         arena.makeCell(arena.textOf(*bound))));
      parkElse();
      meta.setIntentionField(intention, "awaitDeadline", turn + *turns);
      meta.setIntentionField(intention, "waiting", 1);
      meta.setIntentionField(intention, "ready", 0);
      return true;
    }
    if (verb == HostVerb::Await) {
      // Suspension needs a record to park — await in an `on` handler's
      // dispatch spine has nothing to suspend, so it refuses there.
      if (!intentionOpt) return false;
      const CellRef intention = *intentionOpt;
      const auto eventField   = field("event");
      const auto deadline     = field("deadline");
      if (!eventField || !deadline) return false;
      const CellRef event = *eventField;
      const auto turns    = arena.asInt64(*deadline);
      if (!turns) return false;
      // §3.5's park: the spine index advances past the await member
      // (the settle walker's step++ below), waiting/ready gate the
      // resume, and the absolute deadline rides on the intention.
      // The marshaled event cell is shared step state — a second run
      // of this spine would find its binding evicted if the record
      // edge-linked it. The name goes as a text copy; a term with
      // +d.step children (AwaitTerm) also parks its ref so the wake
      // match can compare fields structurally.
      const auto structured = isCompound(core, event);
      // `await ready(x)` on a predicate is the belief form — it tests
      // what the bank already holds, and a satisfied fact means no
      // suspension at all (the guide's "tests what is already
      // present"). The d.predicate-symbol mark on the symbol is the only
      // predicate-vs-event marker the grammar leaves behind.
      bool beliefForm = false;
      if (const auto sym = moduleSymbolNamed(arena, core, programRoot,
                                             ownModule, arena.textOf(event)))
        beliefForm = StepMarks::has(arena, *sym, marks.predicate);
      // With a guard, the wake below tests the facts there are.
      if (beliefForm && !field("guard") &&
          meta.believes(arena.textOf(event), event))
        return true;
      if (const auto rec =
              varsRecord(arena, core, intention, "awaitEvent", true))
        zigzag::expectWritten(arena.link(*rec, core.dims().values,
                                         DimVector::POS,
                                         arena.makeCell(arena.textOf(event))));
      if (structured || beliefForm)
        if (const auto rec =
                varsRecord(arena, core, intention, "awaitTerm", true))
          zigzag::expectWritten(arena.link(*rec, core.dims().values,
                                           DimVector::POS,
                                           refCell(arena, core, event)));
      if (beliefForm)
        if (const auto rec =
                varsRecord(arena, core, intention, "awaitForm", true))
          zigzag::expectWritten(arena.link(*rec, core.dims().values,
                                           DimVector::POS,
                                           arena.makeCell("belief")));
      // `await X as g`: the bound name survives the park the same way
      // ask's result does — the wake match writes the fired event's
      // handle under it.
      if (const auto bound = field("binding"))
        if (const auto rec =
                varsRecord(arena, core, intention, "awaitBind", true))
          zigzag::expectWritten(
              arena.link(*rec, core.dims().values, DimVector::POS,
                         arena.makeCell(arena.textOf(*bound))));
      // The `[guard]` head survives the park as a reference cell — the
      // wake rung evaluates it per candidate percept before the
      // evidence link commits the match.
      if (const auto guard = field("guard"))
        if (const auto g = referentOf(arena, *guard))
          if (const auto rec =
                  varsRecord(arena, core, intention, "awaitGuard", true))
            zigzag::expectWritten(arena.link(*rec, core.dims().values,
                                             DimVector::POS,
                                             refCell(arena, core, *g)));
      parkElse();
      awaitPeer({});
      meta.setIntentionField(intention, "awaitDeadline", turn + *turns);
      meta.setIntentionField(intention, "waiting", 1);
      meta.setIntentionField(intention, "ready", 0);
      return true;
    }
    if (verb == HostVerb::Achieve) {
      // §3.5's synchronous delegation: the parent adopts the child
      // goal and parks — the child rides +d.subgoal, and its retire
      // (or drop) writes the parent's ready flag back. The `by` form
      // is remote: the goal stages onto the outbox for the named
      // peer (delivery is adapter work) and the parent parks on the
      // grammar-required within bound — its expiry is the
      // delegated-deadline rung in the settle.
      if (!intentionOpt) return false;
      const CellRef intention = *intentionOpt;
      const auto goalField    = field("goal");
      const auto goalNameOpt =
          goalField ? settledTerm(core, *goalField) : std::nullopt;
      if (!goalNameOpt) return false;
      const CellRef goalName = *goalNameOpt;
      if (const auto peer = field("peer")) {
        // The parent intention's ref rides the record so the
        // receiver-side adoption can point the child's delegator
        // back — cross-agent delegation is the same cell-link
        // mechanism the local +d.subgoal path uses.
        const auto peerName = resolvePeer(peer);
        const auto requestId =
            stageOutbox("achieve", goalName, peerName, {}, intention, {}, {},
                        {}, false, {}, resolvePeerMember(peer));
        // The durable correlation a remote refuse/outcome/cancel
        // echoes — the settle's delegated rung matches it back to
        // this park. The entry id self-correlates (stageOutbox), so
        // the same token lives on both sides of the wire.
        if (const auto rec =
                varsRecord(arena, core, intention, "correlation", true))
          zigzag::expectWritten(arena.link(*rec, core.dims().values,
                                           DimVector::POS,
                                           arena.makeCell(requestId)));
        meta.setIntentionField(intention, "delegated", 1);
        meta.setIntentionField(intention, "ready", 0);
        const auto dl      = field("deadline");
        const auto dlTurns = dl ? arena.asInt64(*dl) : std::nullopt;
        if (!dlTurns) return false; // `by` without `within` doesn't parse
        parkElse();
        awaitPeer(peerName);
        meta.setIntentionField(intention, "awaitDeadline", turn + *dlTurns);
        return true;
      }
      const auto goal = moduleSymbolNamed(arena, core, programRoot, ownModule,
                                          arena.textOf(goalName));
      if (!goal) return false;
      const auto live = zigzag::rankAfter(arena, agent, dims.intention) |
                        std::ranges::to<std::vector>();
      if (live.size() >=
          static_cast<std::size_t>(setting("vagent.max_intentions", 32)))
        return false;
      std::vector<CellRef> argRefs;
      auto child = meta.adoptGoal(
          *goal, turn,
          static_cast<std::size_t>(setting("vagent.condition_turn_fuel", 256)),
          argValuesOf(goalName, &argRefs), argRefs);
      if (!child) return false;
      zigzag::expectWritten(
          arena.link(intention, dims.subgoal, DimVector::POS, *child));
      meta.setIntentionRef(*child, "delegator", intention);
      meta.setIntentionField(intention, "delegated", 1);
      meta.setIntentionField(intention, "ready", 0);
      // within bounds the delegation in turns — the same scalar clock
      // await's deadline rides on; the settle's delegated-deadline
      // rung faults the parent and drops the unfinished child. A
      // deadline-free re-delegation clears the field so the previous
      // bound can't fire early on the new child.
      parkElse();
      // The local delegation's child is an intention, not a member —
      // a stale awaitPeer from an earlier remote park must not point
      // a Down at this wait.
      awaitPeer({});
      if (const auto dl = field("deadline"))
        if (const auto turns = arena.asInt64(*dl)) {
          meta.setIntentionField(intention, "awaitDeadline", turn + *turns);
          return true;
        }
      meta.setIntentionField(intention, "awaitDeadline", 0);
      return true;
    }
    if (verb == HostVerb::Believe || verb == HostVerb::Forget ||
        verb == HostVerb::Revise) {
      // The belief family shares the `term` field — gating here, not
      // before the verb ladder, keeps a term-free verb (install,
      // adopt, …) from being refused on a field it never claimed.
      const auto termField_ = field("term");
      if (!termField_) return false;
      const CellRef term = *termField_;
      const auto pred    = arena.textOf(term);
      if (verb == HostVerb::Forget) {
        // forget is infallible — zero matches is a legal no-op.
        meta.retractFact(pred, term, agent, turn);
        return true;
      }
      const auto fact = settledTerm(core, term);
      if (!fact) return false;
      return meta
          .assertFact(pred, *fact, agent, turn, keysOf(pred),
                      verb == HostVerb::Revise)
          .has_value();
    }
    if (verb == HostVerb::EffectCall) {
      // V6: an effect never runs inside the turn — the staged entry is
      // what the host binding performs after commit. The plan form
      // parks the intention on the request's correlation the way ask
      // does; the handler form stages and returns, any failure
      // arriving later as an EffectFailed percept.
      const auto cap      = field("capacity");
      const auto method   = field("method");
      const auto call     = field("payload");
      const auto deadline = field("deadline");
      if (!cap || !method || !call || !deadline) return false;
      const auto payload = settledTerm(core, *call);
      if (!payload) return false;
      const auto turns = arena.asInt64(*deadline);
      if (!turns) return false;
      // The honest provider gate: the capacity names an installed
      // skill's instance — the checker keeps effect methods
      // native-only, so a match is the binding's skill.
      bool provided = false;
      for (const CellRef inst : zigzag::rankAfter(arena, agent, dims.skill))
        if (const auto cn = arena.linked(inst, dims.capacity, DimVector::POS);
            cn && arena.textOf(*cn) == arena.textOf(*cap)) {
          provided = true;
          break;
        }
      if (!provided) return false;
      const auto requestId =
          stageOutbox("effect", payload, {}, {}, std::nullopt, {}, {}, {},
                      field("preempts").has_value(), arena.textOf(*cap));
      if (!intentionOpt) return true;
      const CellRef intention = *intentionOpt;
      // §6.6's suspension: EffectDone and EffectFailed share the
      // request's correlation — the awaitEffect marker lets the wake
      // rung complete on either name and route a failure's cause into
      // the else ladder. awaitCall keeps the marshaled call so an
      // elapsed deadline can stage cancel naming what to stop.
      if (const auto rec =
              varsRecord(arena, core, intention, "awaitCorr", true))
        zigzag::expectWritten(arena.link(*rec, core.dims().values,
                                         DimVector::POS,
                                         arena.makeCell(requestId)));
      if (const auto rec =
              varsRecord(arena, core, intention, "awaitEvent", true))
        zigzag::expectWritten(arena.link(*rec, core.dims().values,
                                         DimVector::POS,
                                         arena.makeCell("EffectDone")));
      if (const auto rec =
              varsRecord(arena, core, intention, "awaitCall", true))
        zigzag::expectWritten(arena.link(*rec, core.dims().values,
                                         DimVector::POS,
                                         refCell(arena, core, *payload)));
      if (const auto bound = field("result"))
        if (const auto rec =
                varsRecord(arena, core, intention, "awaitBind", true))
          zigzag::expectWritten(
              arena.link(*rec, core.dims().values, DimVector::POS,
                         arena.makeCell(arena.textOf(*bound))));
      parkElse();
      // The wait binds a capacity instance, not a member — a stale
      // awaitPeer would point a Down at a wait the child never owned.
      awaitPeer({});
      meta.setIntentionField(intention, "awaitEffect", 1);
      meta.setIntentionField(intention, "awaitDeadline", turn + *turns);
      meta.setIntentionField(intention, "waiting", 1);
      meta.setIntentionField(intention, "ready", 0);
      return true;
    }
    if (verb == HostVerb::Install || verb == HostVerb::Uninstall ||
        verb == HostVerb::Mount || verb == HostVerb::Unmount) {
      // §5.3's frame+instance structure: `install` mints a clone
      // master and one instance per capacity the skill implements —
      // inherited ones count, so the descriptor's +d.capacity rank is
      // already closed — and a skill sharing any capacity goes whole
      // first. `uninstall` runs `on uninstall`, splices the instances
      // off both ranks, and orphans the frame. Both write the cells the
      // calls of a capacity's methods read (kInstallSlots). `mount`
      // mints a behavior instance onto +d.behavior and seeds its
      // fields the same way; `unmount` splices it off the rank —
      // §5.7's merge then skips its clauses for later triggers.
      const auto frameOf = [&](CellRef instance) -> std::optional<CellRef> {
        return arena.cloneMaster(instance, core.dims().clone);
      };
      const auto skillRecord = [&](CellRef nameCell) -> std::optional<CellRef> {
        if (const auto sym = moduleSymbolNamed(
                arena, core, programRoot, ownModule, arena.textOf(nameCell)))
          if (const auto v =
                  arena.linked(*sym, core.dims().values, DimVector::POS))
            return *v;
        return std::nullopt;
      };
      // Fills the cells that calls of what @p capacities names read: with
      // @p frame and the heads of its skill's methods, or with nothing.
      const auto fillSlots = [&](const std::set<std::string> &capacities,
                                 const std::optional<CellRef> frame) {
        const auto table = ownDeclarations(arena, core, programRoot);
        const auto rec =
            table ? varsRecord(arena, core, *table, kInstallSlots, false)
                  : std::nullopt;
        const auto list =
            rec ? arena.linked(*rec, core.dims().values, DimVector::POS)
                : std::nullopt;
        if (!list) return;
        for (const CellRef slot :
             zigzag::rankAfter(arena, *list, core.dims().step)) {
          const auto name = std::string{arena.textOf(slot)};
          const auto dot  = name.find('.');
          const auto holder =
              arena.linked(slot, core.dims().values, DimVector::POS);
          if (!holder || !capacities.contains(name.substr(0, dot))) continue;
          std::optional<CellRef> held;
          if (frame && dot == std::string::npos) {
            held = frame;
          } else if (frame) {
            const auto symbol = moduleSymbolNamed(
                arena, core, programRoot, ownModule,
                std::format("{}{}", arena.textOf(*frame), name.substr(dot)));
            if (symbol)
              held = arena.linked(*symbol, core.dims().values, DimVector::POS);
          }
          core.writeValue(*holder, 0, std::nullopt,
                          held ? CellValue{CellReference{*held}}
                               : CellValue{zigzag::vortex::Absent{}});
        }
      };
      // A lifecycle clause runs like a handler body: the +d.step
      // spine when the body carried host verbs, the +d.spin head
      // otherwise. The owner ref rides the trailing `$owner` slot —
      // `on install { speed := … }` writes the frame's own field.
      // Whether it ran through; the step that runs it fails otherwise.
      const auto runLifecycle = [&](CellRef clause, std::vector<CellValue> args,
                                    CellRef owner) {
        // Built in place: gcc's -Wmaybe-uninitialized misreads moving a
        // temporary CellValue as reading its string alternative.
        args.emplace_back(CellReference{owner});
        return runBody(clause, args, owner, nullptr) == Ran::Through;
      };
      const auto uninstallFrame = [&](CellRef frame) {
        std::set<std::string> provided;
        for (const CellRef inst :
             zigzag::rankAfter(arena, frame, core.dims().clone))
          if (const auto cn = arena.linked(inst, dims.capacity, DimVector::POS))
            provided.emplace(arena.textOf(*cn));
        // `on uninstall` replays the marshaled install args the frame
        // kept — lifecycle bodies take the skill's parameters.
        if (const auto rec = varsRecord(arena, core, frame, "skill", false))
          if (const auto v =
                  arena.linked(*rec, core.dims().values, DimVector::POS))
            if (const auto ref = referentOf(arena, *v)) {
              const auto skillRec = *ref;
              if (const auto h =
                      varsRecord(arena, core, skillRec, "uninstall", false))
                if (const auto clause =
                        arena.linked(*h, core.dims().values, DimVector::POS)) {
                  std::optional<CellRef> argCell;
                  if (const auto p =
                          varsRecord(arena, core, frame, "$params", false))
                    if (const auto pv = arena.linked(*p, core.dims().values,
                                                     DimVector::POS))
                      argCell = referentOf(arena, *pv);
                  if (!runLifecycle(*clause,
                                    argCell ? argValuesOf(*argCell)
                                            : std::vector<CellValue>{},
                                    frame))
                    return false;
                }
            }
        for (const CellRef inst :
             zigzag::rankAfter(arena, frame, core.dims().clone) |
                 std::ranges::to<std::vector>()) {
          unlinkRank(arena, inst, dims.skill);
          if (arena.linked(inst, dims.capacity, DimVector::POS))
            zigzag::expectWritten(
                arena.unlink(inst, dims.capacity, DimVector::POS));
          unlinkRank(arena, inst, core.dims().clone);
        }
        fillSlots(provided, std::nullopt);
        return true;
      };
      if (verb == HostVerb::Uninstall) {
        const auto name = field("name");
        if (!name) return false;
        for (const CellRef inst : zigzag::rankAfter(arena, agent, dims.skill) |
                                      std::ranges::to<std::vector>()) {
          const auto frame = frameOf(inst);
          if (frame && arena.textOf(*frame) == arena.textOf(*name)) {
            return uninstallFrame(*frame);
          }
        }
        // Removing a skill that isn't installed is an honest no.
        return false;
      }
      // A descriptor's "fields" term: each slot's init head runs
      // against the mount/install arguments and lands on the owner's
      // vars — frames and behavior instances seed the same way.
      // The holder is the §5.8 shape: rec +d.values → holder, owner
      // holds it as a labelled Vlog field (holder +d.name → field name) — so a
      // member body's #FIND/#FIELD_SET hop reaches it through the owner ref,
      // while the vars record keeps the spec's inspectable layout. Init heads
      // take the trailing $owner too (a later field may read an earlier one),
      // so the args gain the owner ref.
      // Whether each field got its value; the step fails otherwise.
      const auto seedFields = [&](CellRef owner, CellRef descriptor,
                                  std::vector<CellValue> args) {
        args.emplace_back(CellReference{owner});
        if (const auto rec =
                varsRecord(arena, core, descriptor, "fields", false))
          if (const auto list =
                  arena.linked(*rec, core.dims().values, DimVector::POS))
            for (const CellRef slot :
                 zigzag::rankAfter(arena, *list, core.dims().step)) {
              const std::string fieldName{arena.textOf(slot)};
              const auto frec = varsRecord(arena, core, owner, fieldName, true);
              if (!frec) continue;
              const auto holder = arena.makeCell();
              zigzag::expectWritten(arena.link(*frec, core.dims().values,
                                               DimVector::POS, holder));
              appendField(core, owner, holder, fieldName);
              marks.markVarSlot(arena, holder);
              const auto head =
                  arena.linked(slot, core.dims().values, DimVector::POS);
              if (!head) continue;
              const auto outcome =
                  meta.runFragment(*head, args, exec.cursor, maxCycles);
              if (outcome.refusal != MetaRunOutcome::Refusal::None ||
                  !outcome.produced || !outcome.result)
                return false;
              core.writeValue(holder, 0, std::nullopt, *outcome.result);
            }
        return true;
      };
      if (verb == HostVerb::Unmount) {
        const auto name = field("name");
        if (!name) return false;
        for (const CellRef inst :
             zigzag::rankAfter(arena, agent, dims.behavior) |
                 std::ranges::to<std::vector>())
          if (arena.textOf(inst) == arena.textOf(*name)) {
            unlinkRank(arena, inst, dims.behavior);
            return true;
          }
        // Removing a behavior that isn't mounted is an honest no.
        return false;
      }
      const auto payloadField = field("payload");
      if (!payloadField) return false;
      const auto call = settledTerm(core, *payloadField);
      if (!call) return false;
      const CellRef payload = *call;
      if (verb == HostVerb::Mount) {
        const auto descOpt = skillRecord(payload);
        if (!descOpt) return false;
        const CellRef desc = *descOpt;
        const auto inst    = arena.makeCell(arena.textOf(payload));
        // The instance's "behavior" record points at its descriptor
        // — dispatch and unmount resolve it through that.
        if (const auto rec = varsRecord(arena, core, inst, "behavior", true))
          zigzag::expectWritten(arena.link(*rec, core.dims().values,
                                           DimVector::POS,
                                           refCell(arena, core, desc)));
        if (!seedFields(inst, desc, argValuesOf(payload))) return false;
        zigzag::expectWritten(
            arena.link(zigzag::rankTail(arena, agent, dims.behavior),
                       dims.behavior, DimVector::POS, inst));
        return true;
      }
      const auto skillRecOpt = skillRecord(payload);
      if (!skillRecOpt) return false;
      const CellRef skillRec = *skillRecOpt;
      const auto capNames = zigzag::rankAfter(arena, skillRec, dims.capacity) |
                            std::ranges::to<std::vector>();
      std::set<std::string> caps;
      for (const CellRef c : capNames) caps.emplace(arena.textOf(c));
      std::set<CellRef> evict;
      for (const CellRef inst : zigzag::rankAfter(arena, agent, dims.skill) |
                                    std::ranges::to<std::vector>()) {
        const auto frameOfInst = frameOf(inst);
        if (!frameOfInst) continue;
        const CellRef frame = *frameOfInst;
        for (const CellRef peer :
             zigzag::rankAfter(arena, frame, core.dims().clone)) {
          const auto cn = arena.linked(peer, dims.capacity, DimVector::POS);
          if (cn && caps.contains(std::string{arena.textOf(*cn)})) {
            evict.insert(frame);
            break;
          }
        }
      }
      for (const CellRef f : evict)
        if (!uninstallFrame(f)) return false;
      const auto frame = arena.makeCell(arena.textOf(payload));
      if (const auto rec = varsRecord(arena, core, frame, "skill", true))
        zigzag::expectWritten(arena.link(*rec, core.dims().values,
                                         DimVector::POS,
                                         refCell(arena, core, skillRec)));
      // The marshaled call term stays on the frame — `on uninstall`
      // replays it for its own parameter binding. By reference: the step holds
      // the term itself, for the next time it runs.
      if (const auto rec = varsRecord(arena, core, frame, "$params", true))
        zigzag::expectWritten(arena.link(*rec, core.dims().values,
                                         DimVector::POS,
                                         refCell(arena, core, payload)));
      const auto args = argValuesOf(payload);
      if (!seedFields(frame, skillRec, args)) return false;
      for (const CellRef cn : capNames) {
        const auto inst = arena.makeCell(arena.textOf(cn));
        zigzag::expectWritten(
            arena.link(zigzag::rankTail(arena, agent, dims.skill), dims.skill,
                       DimVector::POS, inst));
        zigzag::expectWritten(
            arena.link(zigzag::rankTail(arena, frame, core.dims().clone),
                       core.dims().clone, DimVector::POS, inst));
        zigzag::expectWritten(arena.link(inst, dims.capacity, DimVector::POS,
                                         arena.makeCell(arena.textOf(cn))));
      }
      fillSlots(caps, frame);
      if (const auto rec = varsRecord(arena, core, skillRec, "install", false))
        if (const auto clause =
                arena.linked(*rec, core.dims().values, DimVector::POS))
          return runLifecycle(*clause, args, frame);
      return true;
    }
    return false;
  };

  const auto clauseName = [&](const CellRef clause) {
    const auto name = arena.linked(clause, core.dims().name, DimVector::POS);
    return name ? std::string{arena.textOf(*name)}
                : std::string{"the agent's creation"};
  };
  const auto ranFragment = [&](const CellRef clause,
                               const MetaRunOutcome &outcome) {
    if (outcome.refusal != MetaRunOutcome::Refusal::None) {
      fault_ = std::format("{}: {}", clauseName(clause), outcome.detail);
      return Ran::Fault;
    }
    return outcome.produced ? Ran::Through : Ran::Failed;
  };
  // §5.2: the cells of the `let`s that later segments of a spine read.
  const auto letsOf = [&](const CellRef clause) {
    std::vector<CellRef> cells;
    if (const auto rec = varsRecord(arena, core, clause, "lets", false))
      if (const auto chain =
              arena.linked(*rec, core.dims().values, DimVector::POS))
        for (const CellRef each :
             zigzag::rankAfter(arena, *chain, core.dims().step))
          if (const auto cell = referentOf(arena, each)) cells.push_back(*cell);
    return cells;
  };
  // §5.2 conditional steps: a member under `if cond then` carries a `guard`
  // record, whose chain of heads must each succeed. The heads lower `not not
  // cond`, or `not cond` for an else branch, so success alone is the verdict.
  // Failed skips the member, a host step or a scalar segment alike.
  const auto ranGuards = [&](const CellRef clause, const CellRef member,
                             const std::vector<CellValue> &args) {
    const auto rec = varsRecord(arena, core, member, "guard", false);
    const auto chain =
        rec ? arena.linked(*rec, core.dims().values, DimVector::POS)
            : std::nullopt;
    if (!chain) return Ran::Through;
    for (const CellRef each :
         zigzag::rankAfter(arena, *chain, core.dims().step)) {
      const auto head = referentOf(arena, each);
      if (!head) continue;
      if (const auto ran = ranFragment(
              clause, meta.runFragment(*head, args, exec.cursor, maxCycles));
          ran != Ran::Through)
        return ran;
    }
    return Ran::Through;
  };
  // The body of a clause, whole or not at all (§6.6): the segment spine of a
  // clause with +d.step members (§3.5), fragments and host steps in order, or
  // its +d.spin head. `args` are the host call's bound values. What makes it
  // fail is said; the caller goes on after a body that failed.
  runBody = [&](CellRef clause, const std::vector<CellValue> &args,
                const std::optional<CellRef> owner,
                std::optional<CellValue> *tailOut) {
    const auto before = arena.mark();
    const auto outer  = std::exchange(bodyOwner, owner);
    std::optional<CellValue> tail;
    std::string why;
    const auto ran = [&] {
      const auto spine = zigzag::rankAfter(arena, clause, core.dims().step) |
                         std::ranges::to<std::vector>();
      if (spine.empty()) {
        const auto spin =
            arena.linked(clause, core.dims().spin, DimVector::POS);
        if (!spin) return Ran::Through;
        auto outcome = meta.runFragment(*spin, args, exec.cursor, maxCycles);
        if (outcome.refusal == MetaRunOutcome::Refusal::NotAHead ||
            outcome.refusal == MetaRunOutcome::Refusal::NoDescriptor) {
          if (const auto head = meta.bodyOf(clause))
            outcome = meta.runFragment(*head, args, exec.cursor, maxCycles);
        }
        if (outcome.produced && outcome.result) tail = *outcome.result;
        return ranFragment(clause, outcome);
      }
      spineLets = letsOf(clause);
      for (const CellRef member : spine) {
        if (const auto held = ranGuards(clause, member, args);
            held == Ran::Fault)
          return held;
        else if (held == Ran::Failed)
          continue;
        if (const auto verb = marks.verbOf(arena, member)) {
          const bool taken = runHostStep(member, std::nullopt, args);
          if (taken) continue;
          // A body that it ran could not go on, so neither can this one.
          if (!fault_.empty()) return Ran::Fault;
          why = std::format(": its '{}' was refused", hostVerbName(*verb));
          return Ran::Failed;
        }
        const auto outcome =
            meta.runFragment(member, args, exec.cursor, maxCycles);
        if (const auto part = ranFragment(clause, outcome);
            part != Ran::Through)
          return part;
        if (member == spine.back()) tail = outcome.result;
      }
      return Ran::Through;
    }();
    bodyOwner = outer;
    if (ran == Ran::Through) {
      zigzag::expectMarkOrder(arena.discard(before));
      if (tailOut) *tailOut = std::move(tail);
      return ran;
    }
    zigzag::expectMarkOrder(arena.release(before));
    if (ran == Ran::Failed)
      notes_.push_back(std::format("{} failed, and what it did is undone{}",
                                   clauseName(clause), why));
    return ran;
  };

  // `seen` is the percept's journal record — its `grab` scalar ref
  // resolves to the delivered payload term. A name-only percept
  // supplies no payload; a param'd handler can't bind its declared
  // fields then, and its guard arity-refuses — which reads as a
  // failed `where`, not a turn fault.
  // The names that a handler or an `await` of the event @p name is written for:
  // its own, those it extends, and Event, which every event is.
  const auto eventNames = [&](std::string_view name) {
    std::vector<std::string> out{std::string{name}};
    for (const CellRef symbol :
         eventSymbolsNamed(arena, core, programRoot, agent, name))
      for (const CellRef base : zigzag::rankAfter(arena, symbol, dims.extends))
        if (const auto text = arena.textOf(base);
            !std::ranges::contains(out, text))
          out.emplace_back(text);
    if (!std::ranges::contains(out, "Event")) out.emplace_back("Event");
    return out;
  };
  // §5.5: what an event says that its declaration does not, off its journal
  // record. Its source is left out where there is none.
  const auto eventDetails = [&](const std::optional<CellRef> seen) {
    TermBuilder details{core, "details"};
    const auto held = [&](std::string_view name) -> std::optional<CellRef> {
      const auto rec =
          seen ? varsRecord(arena, core, *seen, name, false) : std::nullopt;
      return rec ? arena.linked(*rec, core.dims().values, DimVector::POS)
                 : std::nullopt;
    };
    if (const auto source = held("source"))
      if (const auto cell = referentOf(arena, *source))
        details.field("source", refCell(arena, core, *cell));
    const auto ordinal = held("ordinal");
    details.field("ordinal", arena.makeScalarCell(
                                 ordinal ? arena.asInt64(*ordinal).value_or(0)
                                         : std::int64_t{0}));
    return details.build();
  };

  auto dispatchEvent = [&](std::string_view name,
                           std::optional<CellRef> seen) -> bool {
    const auto names = eventNames(name);
    eventConsumed    = false;
    std::optional<CellRef> payload;
    if (seen)
      if (const auto rec = varsRecord(arena, core, *seen, "grab", false))
        if (const auto v =
                arena.linked(*rec, core.dims().values, DimVector::POS))
          if (const auto r = referentOf(arena, *v)) payload = *r;
    // A name-only percept is its own term: the seen cell's text is the
    // functor and its +d.step rank is empty — occurrence binds it,
    // field params still arity-refuse for want of children.
    if (!payload) payload = seen;
    // A payload field's bound value is factValue's: typed bits first,
    // then the text-channel coercion marshalTerm's convention needs.
    const auto boundValue = [&](CellRef c) { return meta.factValue(c); };
    // Name-keyed binding: emit labels each payload field +d.name, and
    // the clause descriptor's param chain carries the declared order —
    // `emit P{b: 1, a: 2}` binds b to `a`'s slot positionally no
    // longer. A param no field matches leaves the vector short →
    // arity refusal → failed guard. `$owner` is the member-head
    // convention's trailing slot: it binds the mounted instance,
    // never a payload field.
    const auto eventArgs =
        [&](CellRef head,
            std::optional<CellRef> owner) -> std::vector<CellValue> {
      std::vector<CellValue> args;
      if (!payload) return args;
      const auto descriptor =
          arena.linked(head, core.dims().values, DimVector::POS);
      if (!descriptor) return args;
      for (const auto p :
           fragmentParameters(arena, dims.fragmentParam, *descriptor)) {
        const auto pname = arena.linked(p, core.dims().name, DimVector::POS);
        if (!pname) break;
        if (arena.textOf(*pname) == "$owner") {
          if (!owner) return args;
          args.emplace_back(CellReference{*owner});
          continue;
        }
        if (arena.textOf(*pname) == kEventDetails) {
          args.emplace_back(CellReference{eventDetails(seen)});
          continue;
        }
        if (const auto field =
                termField(core, *payload, arena.textOf(*pname))) {
          args.push_back(boundValue(*field));
          continue;
        }
        // No payload field by that name: a Cell-typed param is the
        // occurrence/`as` binding — the whole term, not a field.
        const auto ptype = arena.linked(p, core.dims().values, DimVector::POS);
        if (ptype && arena.textOf(*ptype) == "Cell") {
          args.push_back(CellValue{CellReference{*payload}});
          continue;
        }
        return args;
      }
      return args;
    };
    // §3.5's merged order: priority first — a higher number runs
    // earlier — then source/declaration order, which the stable sort
    // leaves as clausesOf's rank walk for equal priorities.
    // §5.7's behavior merge: each mounted instance's descriptor
    // contributes its per-event clauses after the agent's own, in
    // +d.behavior mount order — the stable sort keeps this append
    // order for equal priorities. The instance rides each entry:
    // two mounts of one behavior contribute the same clause cell,
    // so a clause-keyed owner map would bind one instance's fields
    // to every copy's run.
    // +d.holder names a clause's owning agent — the mark mintClause
    // stamps per clause, the same reference cell mintHolder writes
    // (records.hpp's clauseOwnerCell). The host
    // symbol's first-writer-wins mark is the fallback for clauses
    // minted before the per-clause stamp existed; a clause with
    // neither mark keeps the legacy broadcast (learned/grafted/
    // replayed clauses) and runs for every receiver.
    const auto holderDim = core.findDimension("d.holder");
    std::vector<std::pair<CellRef, std::optional<CellRef>>> clauses;
    // The receiver's agent *type*: a spawned incarnation shares its
    // declaration's +d.name, so owner matching goes through the type
    // cell — the declared member itself resolves to itself.
    const auto receiverType =
        agentTypeCellOf(arena, core, dims.dirs, dims.agents, agent);
    for (const auto &each : names)
      for (const CellRef sym :
           eventSymbolsNamed(arena, core, programRoot, agent, each))
        for (const CellRef clause : meta.clausesOf(sym)) {
          // Isolate each declarer: a clause owned by a different agent
          // type never runs on this receiver's turn — same-module
          // multi-agent and cross-module same-named events both depend
          // on it, while a spawned member still runs its own type's
          // clauses.
          if (holderDim)
            if (const auto owner =
                    clauseOwnerCell(arena, *holderDim, clause, sym);
                owner && *owner != agent &&
                (!receiverType || *owner != *receiverType))
              continue;
          clauses.emplace_back(clause, std::nullopt);
        }
    for (const CellRef inst : zigzag::rankAfter(arena, agent, dims.behavior)) {
      const auto rec = varsRecord(arena, core, inst, "behavior", false);
      if (!rec) continue;
      const auto ref  = arena.linked(*rec, core.dims().values, DimVector::POS);
      const auto desc = ref ? referentOf(arena, *ref) : std::nullopt;
      if (!desc) continue;
      const auto table = varsRecord(arena, core, *desc, "handlers", false);
      if (!table) continue;
      const auto term =
          arena.linked(*table, core.dims().values, DimVector::POS);
      if (!term) continue;
      for (const auto &each : names)
        for (const CellRef child :
             zigzag::rankAfter(arena, *term, core.dims().step))
          if (arena.textOf(child) == each)
            for (const CellRef clause : meta.clausesOf(child))
              clauses.emplace_back(clause, inst);
    }
    const auto priorityOf = [&](CellRef clause) -> std::int64_t {
      if (const auto rec = varsRecord(arena, core, clause, "priority", false))
        if (const auto v =
                arena.linked(*rec, core.dims().values, DimVector::POS))
          if (const auto n = arena.asInt64(*v)) return *n;
      return 0;
    };
    // The clauses of one source stand together, each event's in its order;
    // a clause that was learned comes after those that were declared.
    const auto positionOf = [&](CellRef clause) -> std::int64_t {
      if (const auto rec =
              varsRecord(arena, core, clause, kClausePosition, false))
        if (const auto v =
                arena.linked(*rec, core.dims().values, DimVector::POS))
          if (const auto n = arena.asInt64(*v)) return *n;
      return std::numeric_limits<std::int64_t>::max();
    };
    if (names.size() > 1)
      for (auto from = clauses.begin(); from != clauses.end();) {
        const auto to = std::ranges::find_if(
            from, clauses.end(), [owner = from->second](const auto &each) {
              return each.second != owner;
            });
        std::ranges::stable_sort(
            from, to, std::ranges::less{},
            [&](const auto &each) { return positionOf(each.first); });
        from = to;
      }
    std::stable_sort(clauses.begin(), clauses.end(),
                     [&](const auto &a, const auto &b) {
                       return priorityOf(a.first) > priorityOf(b.first);
                     });
    for (const auto &[clause, owner] : clauses) {
      // The clause's +d.grab guard evaluates before the body — an
      // `on` handler's `[guard]` is a real filter, not decoration.
      // Refusals read as failures, same as selectClause.
      const auto guard = arena.linked(clause, core.dims().grab, DimVector::POS);
      const auto args  = [&]() -> std::vector<CellValue> {
        if (guard) return eventArgs(*guard, owner);
        // No guard: bind off the body head's own param chain — the
        // spine's first member or the spin head — so a param'd
        // unguarded handler still fields the payload and `$owner`
        // always lands on member heads.
        for (const CellRef m :
             zigzag::rankAfter(arena, clause, core.dims().step))
          if (arena.linked(m, core.dims().values, DimVector::POS))
            return eventArgs(m, owner);
        if (const auto spin =
                arena.linked(clause, core.dims().spin, DimVector::POS))
          return eventArgs(*spin, owner);
        return {};
      }();
      if (guard) {
        const auto outcome =
            meta.runFragment(*guard, args, exec.cursor, maxCycles);
        // §8.2: production is the pass — `occurrence.goal == "Work"`
        // produces `"Work"`, and a produced `0`/`false` still counts.
        const bool pass = outcome.refusal == MetaRunOutcome::Refusal::None &&
                          outcome.produced;
        if (!pass) continue;
      }
      // consumeWork exhaustion and VM faults surface as refusals — a
      // turn fault (§3.2's fail path). A body that fails is no fault.
      const auto ran = runBody(clause, args, owner, nullptr);
      if (ran == Ran::Fault) return false;
      // `consume` inside the just-run handler spends the event for
      // later clauses — the running handler's own body is unaffected.
      if (std::exchange(eventConsumed, false) && ran == Ran::Through) break;
    }
    return true;
  };

  // A stopped agent's turn is a clean no-op — no journal, dispatch,
  // drain or settle; the record state persists untouched. A
  // destroying agent only keeps the pending drain: `on Destroy` is
  // the last work it ever dispatches.
  const auto flagOn = [&](std::string_view which) {
    if (const auto rec = varsRecord(arena, core, agent, which, false))
      if (const auto v = arena.linked(*rec, core.dims().values, DimVector::POS))
        if (const auto flag = arena.asInt64(*v)) return *flag != 0;
    return false;
  };
  const auto agentStopped    = flagOn("$stopped");
  const auto agentDestroying = flagOn("$destroying");

  // §8.5's creation order lands the member asserts at image time, so
  // the first exec turn is where `on Initialize` runs — once, ahead
  // of the turn's own percept. The $-namespaced flag record is
  // durable, so a checkpoint/resume or a later stop does not re-fire
  // initialization.
  if (!agentStopped && !agentDestroying)
    if (const auto rec = varsRecord(arena, core, agent, "$initialized", true);
        rec.has_value() &&
        !arena.linked(*rec, core.dims().values, DimVector::POS).has_value()) {
      zigzag::expectWritten(arena.link(*rec, core.dims().values, DimVector::POS,
                                       arena.makeScalarCell(std::int64_t{1})));
      // §8.5's creation order: `install`/`behavior` members run before
      // `on Initialize` — their steps sit on the $create clause the
      // lowerer collected in declaration order.
      if (const auto create = varsRecord(arena, core, agent, "$create", false))
        if (const auto clause =
                arena.linked(*create, core.dims().values, DimVector::POS))
          // An agent that cannot be made as it is declared does not run.
          if (runBody(*clause, {}, std::nullopt, nullptr) != Ran::Through) {
            if (fault_.empty() && !notes_.empty()) fault_ = notes_.back();
            return failTurn();
          }
      const auto init = arena.makeCell("Initialize");
      journalAppend(
          arena, agent, init, dims.seen,
          static_cast<std::size_t>(setting("vagent.journal_size", 64)));
      if (!dispatchEvent("Initialize", init)) return failTurn();
    }

  if (!agentStopped && !agentDestroying && exec.message) {
    const std::string &eventName = exec.message->value;
    const auto seen              = arena.makeCell(eventName);
    journalAppend(arena, agent, seen, dims.seen,
                  static_cast<std::size_t>(setting("vagent.journal_size", 64)));
    if (!dispatchEvent(eventName, seen)) return failTurn();
  }

  // §3.2 settle: drain +d.pending internal events — each enqueued cell
  // names an event, pops off the rank head and dispatches. The per-turn
  // bound (vagent.max_pending) keeps a self-requeueing loop from
  // starving the actor; the remainder carries to the next turn.
  const auto drainBound =
      static_cast<std::size_t>(setting("vagent.max_pending", 64));
  for (std::size_t drained = 0; !agentStopped && drained < drainBound;
       ++drained) {
    std::optional<CellRef> head;
    for (const CellRef cell : zigzag::rankAfter(arena, agent, dims.pending)) {
      head = cell;
      break;
    }
    if (!head) break;
    const auto name = std::string{arena.textOf(*head)};
    // The pending cell's `grab` record names its journal entry — read
    // it before the unlink drops the records with the cell.
    std::optional<CellRef> seen;
    if (const auto rec = varsRecord(arena, core, *head, "grab", false))
      if (const auto v = arena.linked(*rec, core.dims().values, DimVector::POS))
        seen = referentOf(arena, *v);
    unlinkRank(arena, *head, dims.pending);
    // A belief trigger stages its own shape — `beliefClause` names the
    // handler clause and +d.step the bound values, so it dispatches
    // through its own path rather than the event table.
    std::optional<CellRef> beliefClauseOpt;
    if (const auto rec = varsRecord(arena, core, *head, "beliefClause", false))
      if (const auto v = arena.linked(*rec, core.dims().values, DimVector::POS))
        beliefClauseOpt = referentOf(arena, *v);
    if (beliefClauseOpt) {
      const CellRef beliefClause = *beliefClauseOpt;
      std::vector<CellValue> args;
      std::optional<CellRef> owner;
      for (const auto &arg : termArgs(core, *head))
        args.push_back(meta.factValue(arg.value));
      if (const auto rec = varsRecord(arena, core, *head, "owner", false))
        if (const auto v =
                arena.linked(*rec, core.dims().values, DimVector::POS))
          if (const auto r = referentOf(arena, *v))
            args.push_back(CellValue{CellReference{*(owner = r)}});
      if (const auto guard =
              arena.linked(beliefClause, core.dims().grab, DimVector::POS)) {
        auto outcome = meta.runFragment(*guard, args, exec.cursor, maxCycles);
        if (outcome.refusal != MetaRunOutcome::Refusal::None ||
            !outcome.produced)
          continue;
      }
      if (runBody(beliefClause, args, owner, nullptr) == Ran::Fault)
        return failTurn();
      continue;
    }
    if (!dispatchEvent(name, seen)) return failTurn();
    // §4.5: `on Destroy` is the orderly stop's last act — nothing
    // behind it on the rank dispatches.
    if (name == "Destroy") break;
  }
  // Whether the drain just ran `on Destroy` or nothing was queued, a
  // destroying agent is done at this boundary.
  if (agentDestroying)
    if (const auto rec = varsRecord(arena, core, agent, "$stopped", true))
      zigzag::expectWritten(arena.link(*rec, core.dims().values, DimVector::POS,
                                       arena.makeScalarCell(std::int64_t{1})));

  // The receiver half of tell/untell: each +d.inbox record is a
  // cross-agent assertion the adapter staged — the belief mutation
  // happens here, in the receiver's own turn, with the sender's
  // member cell as the +d.source peer. Same bounded drain shape as
  // pending.
  {
    const auto inboxDim = core.findOrMintDimension("d.inbox");
    for (std::size_t drained = 0;
         !agentStopped && !agentDestroying && drained < drainBound; ++drained) {
      std::optional<CellRef> head;
      for (const CellRef cell : zigzag::rankAfter(arena, agent, inboxDim)) {
        head = cell;
        break;
      }
      if (!head) break;
      const auto kind = arena.linked(*head, dims.verb, DimVector::POS);
      const auto ref  = [&](std::string_view name) -> std::optional<CellRef> {
        const auto rec = varsRecord(arena, core, *head, name, false);
        if (!rec) return std::nullopt;
        const auto v = arena.linked(*rec, core.dims().values, DimVector::POS);
        if (!v) return std::nullopt;
        return referentOf(arena, *v);
      };
      const auto termOpt = ref("grab");
      unlinkRank(arena, *head, inboxDim);
      if (!kind || !termOpt) continue;
      const CellRef term   = *termOpt;
      const CellRef sender = ref("sender").value_or(agent);
      const auto pred      = arena.textOf(term);
      const auto k         = arena.textOf(*kind);
      if (k == "achieve") {
        // Remote delegation: the named goal must exist in the
        // receiver's own program; a miss is an honest no-adopt and
        // the delegator's deadline faults it rather than a success
        // nobody earned. The child points back at the sender's
        // parked intention — retire and drop write it the same as
        // local delegation, and +d.subgoal on the parent lets the
        // deadline rung drop the remote child.
        const auto delegator = ref("delegator");
        const auto goal =
            moduleSymbolNamed(arena, core, programRoot, ownModule, pred);
        const auto requestId = recordText(*head, "correlation");
        // §954: an achieve arriving inside the sender's retry
        // window after its cancel is consumed silently; past the
        // window (send_retries × send_retry_interval turns) the id
        // is forgotten and the achieve adopts fresh — the marker's
        // expired value link is what the window measures.
        if (!requestId.empty())
          if (const auto rec =
                  varsRecord(arena, core, agent,
                             std::string{"$cancelled:"} + requestId, false)) {
            const auto v =
                arena.linked(*rec, core.dims().values, DimVector::POS);
            const auto expiry = v ? arena.asInt64(*v) : std::nullopt;
            if (expiry && turn <= *expiry) continue;
            if (v)
              zigzag::expectWritten(
                  arena.unlink(*rec, core.dims().values, DimVector::POS));
          }
        // §7.1's receiver default: accepts(sender, goal_name) admits
        // delegation from the parent and from children (and the
        // degenerate `by self`), refusing everything else — the
        // reply is a staged `refuse` the delegator hears through its
        // own inbox, carrying the parked intention's ref back.
        const auto accepted = sender == agent || parentOf(agent) == sender ||
                              parentOf(sender) == agent;
        if (!accepted) {
          std::string senderName;
          if (const auto n =
                  arena.linked(sender, core.dims().name, DimVector::POS))
            senderName = std::string{arena.textOf(*n)};
          // A member delegator can't ride the delegator field — the
          // ref means nothing across the wire, and a same-node drain
          // would write `refused` onto the member itself. The
          // correlation token is the coherent handle on both legs,
          // and the wire needs nothing of the goal but its name —
          // refusing a positional-arg goal must not bounce off the
          // marshal gate.
          stageOutbox("refuse", arena.makeCell(std::string{arena.textOf(term)}),
                      senderName, {},
                      remoteMemberRef(delegator) ? std::nullopt : delegator,
                      requestId, {}, {}, false, {},
                      remoteMemberRef(sender) ? std::optional{sender}
                                              : std::nullopt);
          continue;
        }
        if (!goal || !delegator) continue;
        std::vector<CellRef> argRefs;
        auto child = meta.adoptGoal(*goal, turn,
                                    static_cast<std::size_t>(setting(
                                        "vagent.condition_turn_fuel", 256)),
                                    argValuesOf(term, &argRefs), argRefs);
        if (!child) continue;
        meta.setIntentionRef(*child, "delegator", *delegator);
        if (remoteMemberRef(delegator)) {
          // A remote delegator's replies stage member-addressed and
          // correlation-keyed — +d.subgoal is intention machinery the
          // sender's own settle never walks here.
          if (!requestId.empty())
            if (const auto rec = varsRecord(arena, core, *child,
                                            "delegatorCorrelation", true))
              zigzag::expectWritten(arena.link(*rec, core.dims().values,
                                               DimVector::POS,
                                               arena.makeCell(requestId)));
        } else {
          zigzag::expectWritten(
              arena.link(zigzag::rankTail(arena, *delegator, dims.subgoal),
                         dims.subgoal, DimVector::POS, *child));
        }
        continue;
      }
      if (k == "refuse") {
        // §7.1: the receiver's accepts said no. The parked delegator
        // hears it through the settle's delegated rung, which runs
        // the `else` ladder with cause `refused` — writing a flag
        // here keeps fragment runs out of the drain. A wire refuse
        // carries no intention ref; the achieve's correlation token
        // names the park instead.
        auto delegator = ref("delegator");
        if (!delegator)
          delegator = intentionByCorrelation("correlation",
                                             recordText(*head, "correlation"));
        if (delegator)
          if (const auto rec =
                  varsRecord(arena, core, *delegator, "refused", true))
            zigzag::expectWritten(arena.link(*rec, core.dims().values,
                                             DimVector::POS,
                                             arena.makeCell("refused")));
        continue;
      }
      if (k == "outcome") {
        // §955's {correlation, status, cause}: a remote delegate's
        // reply resumes the delegating achieve — "achieved" unblocks
        // it, anything else runs the else ladder with the cause.
        if (const auto parkedOpt = intentionByCorrelation(
                "correlation", recordText(*head, "correlation"))) {
          const CellRef parked = *parkedOpt;
          const auto status    = fieldText(term, "status");
          if (status == "achieved") {
            meta.setIntentionField(parked, "delegated", 0);
            meta.setIntentionField(parked, "ready", 1);
          } else {
            const auto cause = fieldText(term, "cause");
            if (const auto rec =
                    varsRecord(arena, core, parked, "refused", true))
              zigzag::expectWritten(arena.link(
                  *rec, core.dims().values, DimVector::POS,
                  arena.makeCell(cause.empty() ? std::string{status} : cause)));
          }
        }
        continue;
      }
      if (k == "cancel") {
        // §954: drop the intention adopted for that correlation id —
        // the adopted child recorded it as delegatorCorrelation. No
        // adoption yet means the achieve is still in flight:
        // $cancelled remembers the id for the retry window.
        const auto correlation = recordText(*head, "correlation");
        if (const auto childOpt =
                intentionByCorrelation("delegatorCorrelation", correlation)) {
          const CellRef child = *childOpt;
          raise("GoalDropped", {{"intention", refCell(arena, core, child)},
                                {"goal", arena.makeCell(goalNameOf(child))}});
          unlinkRank(arena, child, dims.intention);
        } else if (!correlation.empty()) {
          // The marker is the id's expiry turn — §954's retry
          // window, send_retries × send_retry_interval, in the
          // same scalar clock awaits and deadlines ride.
          if (const auto rec = varsRecord(
                  arena, core, agent,
                  std::string{"$cancelled:"} + std::string{correlation}, true))
            zigzag::expectWritten(arena.link(
                *rec, core.dims().values, DimVector::POS,
                arena.makeScalarCell(
                    turn + setting("vagent.send_retries", 5) *
                               setting("vagent.send_retry_interval", 1))));
        }
        continue;
      }
      if (k == "ask") {
        // §7.1's receiver half: run this agent's `answer q` head and
        // reply through the outbox. The reply's percept is the
        // question name (the asker's awaitEvent text), its
        // correlation the request id `deliver` journaled — and a
        // fault instead of a payload when there is no answer or the
        // head refuses, which the spec names `unanswered` and
        // `remote_fault`.
        std::string requestId;
        if (const auto rec =
                varsRecord(arena, core, *head, "correlation", false))
          if (const auto v =
                  arena.linked(*rec, core.dims().values, DimVector::POS))
            requestId = std::string{arena.textOf(*v)};
        std::string senderName;
        if (const auto n =
                arena.linked(sender, core.dims().name, DimVector::POS))
          senderName = std::string{arena.textOf(*n)};
        std::optional<CellRef> answerHeadOpt;
        if (const auto sym =
                moduleSymbolNamed(arena, core, programRoot, ownModule, pred))
          answerHeadOpt =
              arena.linked(*sym, core.dims().values, DimVector::POS);
        if (!answerHeadOpt || senderName.empty()) {
          stageOutbox("answer", term, senderName, {}, std::nullopt, requestId,
                      pred, "unanswered");
          continue;
        }
        const CellRef answerHead = *answerHeadOpt;
        // §5.2: an answer whose body needed a host-step spine lowers
        // `sym +d.values` to a +d.step root — no +d.entry — where a
        // fragment-bodied answer's is a +d.entry head. The +d.entry edge
        // is the head discriminator: present → runFragment, absent →
        // runBody, whose tail is the answer's return value.
        std::optional<CellValue> answerValue;
        bool answerRan = false;
        if (arena
                .linked(answerHead, core.findOrMintDimension("d.entry"),
                        DimVector::POS)
                .has_value()) {
          const auto outcome = meta.runFragment(answerHead, argValuesOf(term),
                                                exec.cursor, maxCycles);
          answerRan = outcome.refusal == MetaRunOutcome::Refusal::None &&
                      outcome.produced && outcome.result;
          if (answerRan) {
            answerValue = *outcome.result;
          }
        } else {
          answerRan = runBody(answerHead, argValuesOf(term), std::nullopt,
                              &answerValue) == Ran::Through &&
                      answerValue.has_value();
          // Why it could not go on is said; the asker hears `remote_fault`.
          if (!fault_.empty()) notes_.push_back(std::exchange(fault_, {}));
        }
        if (!answerRan) {
          stageOutbox("answer", term, senderName, {}, std::nullopt, requestId,
                      pred, "remote_fault");
          continue;
        }
        // §7.1: the answer must fit 32 KiB — the ActorSend value cap.
        // A structured answer already crosses as a ref handle, so the
        // bound only bites on an inline string body; over it the
        // reply is the same `remote_fault` a refusal earns.
        if (const auto *text = std::get_if<std::string>(&*answerValue);
            text && text->size() > 32 * 1024) {
          stageOutbox("answer", term, senderName, {}, std::nullopt, requestId,
                      pred, "remote_fault");
          continue;
        }
        // The produced value is marshaled as a bare cell — scalar or
        // text answers copy, a structured answer (a record term)
        // rides as the cell itself so the asker's `r.field` reads
        // through #FIND. A ref-typed Int64 answer mints refCell —
        // unmarked it dead-reads through the next fold.
        const auto value = zigzag::vortex::makeValueCell(arena, *answerValue);
        stageOutbox("answer", value, senderName, {}, std::nullopt, requestId,
                    pred);
        continue;
      }
      if (k == "untell") {
        meta.retractFact(pred, term, sender, turn);
      } else if (!meta.assertFact(pred, term, sender, turn, keysOf(pred),
                                  false)) {
        return failTurn();
      }
    }
  }

  // The intention's goal symbol, when the record has one.
  const auto goalOf = [&](CellRef i) -> std::optional<CellRef> {
    if (const auto rec = varsRecord(arena, core, i, "goal", false))
      if (const auto v = arena.linked(*rec, core.dims().values, DimVector::POS))
        return referentOf(arena, *v);
    return std::nullopt;
  };

  const auto goalKindOf = [&](std::optional<CellRef> goal) -> std::int64_t {
    if (!goal) return 0;
    if (const auto rec = varsRecord(arena, core, *goal, "goalKind", false))
      if (const auto v = arena.linked(*rec, core.dims().values, DimVector::POS))
        if (const auto n = arena.asInt64(*v)) return *n;
    return 0;
  };

  // A fragment head's declared param names, descriptor order, `$owner`
  // included — the full signature meta.cpp's parameterCells reads.
  const auto paramNamesOf = [&](CellRef head) -> std::vector<std::string> {
    std::vector<std::string> names;
    if (const auto descriptor =
            arena.linked(head, core.dims().values, DimVector::POS))
      for (const auto p :
           fragmentParameters(arena, dims.fragmentParam, *descriptor))
        if (const auto n = arena.linked(p, core.dims().name, DimVector::POS))
          names.emplace_back(arena.textOf(*n));
    return names;
  };
  // §8.2's production test: a condition succeeds by producing, whatever
  // the produced value — `a == b` yields `b` even when `b` is `0`.
  // Refusal and non-production are the only failures.
  const auto runCondition = [&](CellRef head, CellRef i,
                                std::optional<std::vector<CellValue>> args =
                                    std::nullopt) -> MetaRunOutcome {
    return meta.runFragment(head, args.value_or(intentionArgs(i)), exec.cursor,
                            maxCycles);
  };
  const auto produces = [](const MetaRunOutcome &outcome) {
    return outcome.refusal == MetaRunOutcome::Refusal::None && outcome.produced;
  };
  // §6.4's isolation rule: a refused condition is "unchanged", never a
  // drop, success or restorer — and raises ConditionFault exactly once,
  // flagged on the intention until the condition next evaluates
  // cleanly (production or clean failure both clear it).
  const auto condFault = [&](CellRef i, const MetaRunOutcome &outcome) {
    const auto field = "conditionFaulted";
    if (outcome.refusal == MetaRunOutcome::Refusal::None) {
      if (meta.intentionField(i, field).value_or(0) != 0)
        meta.setIntentionField(i, field, 0);
      return;
    }
    if (meta.intentionField(i, field).value_or(0) != 0) return;
    const auto cause = [&] {
      switch (outcome.refusal) {
      case MetaRunOutcome::Refusal::VmFault:
        return outcome.detail.empty() ? std::string{"fuel"} : outcome.detail;
      case MetaRunOutcome::Refusal::ArityMismatch:
        return std::string{"arity"};
      case MetaRunOutcome::Refusal::NotAHead:
      case MetaRunOutcome::Refusal::NoDescriptor:
        return std::string{"no_condition"};
      case MetaRunOutcome::Refusal::None:
        break;
      }
      return std::string{};
    }();
    raise("ConditionFault", {{"intention", refCell(arena, core, i)},
                             {"cause", arena.makeCell(cause)}});
    meta.setIntentionField(i, field, 1);
  };

  // §3.5's deadline recovery: a parked `else` head evaluates with
  // `cause` bound — production binds the value to the suspension's
  // `as r`/`r :=` destination and completes the wait rather than
  // faulting; refusal or non-production reports false so the caller
  // takes the ordinary fault ladder.
  const auto runElse = [&](CellRef intention,
                           std::string_view cause = "deadline") -> bool {
    std::optional<CellRef> headOpt;
    if (const auto rec = varsRecord(arena, core, intention, "awaitElse", false))
      if (const auto v = arena.linked(*rec, core.dims().values, DimVector::POS))
        headOpt = referentOf(arena, *v);
    if (!headOpt) return false;
    const CellRef head = *headOpt;
    // Params bind positionally like every clause head — `cause` is
    // the one named exception the recovery's env declares; `$owner`
    // binds the intention's adopted-clause owner when a member body's
    // recovery runs.
    const auto paramNames = paramNamesOf(head);
    const auto stored     = intentionArgs(intention);
    std::vector<CellValue> args;
    std::size_t position = 0;
    for (const auto &pname : paramNames) {
      if (pname == "cause") {
        args.emplace_back(std::string{cause});
        continue;
      }
      if (pname == "$owner") {
        args.push_back(ownerValue(intention));
        continue;
      }
      if (position >= stored.size()) return false;
      args.push_back(stored[position++]);
    }
    const auto before  = arena.mark();
    const auto outcome = meta.runFragment(head, args, std::nullopt, maxCycles);
    const bool gave    = outcome.refusal == MetaRunOutcome::Refusal::None &&
                      outcome.produced && outcome.result;
    zigzag::expectMarkOrder(gave ? arena.discard(before)
                                 : arena.release(before));
    if (!gave) return false;
    // The recovery's produced value lands on the bound var, a ref-typed one as
    // a reference, and a var.slot keeps its holder.
    bodyOwner = meta.intentionRef(intention, "owner");
    if (const auto rec = varsRecord(arena, core, intention, "awaitBind", false))
      if (const auto v = arena.linked(*rec, core.dims().values, DimVector::POS))
        if (const auto dst = variable(arena.textOf(*v), true)) {
          if (const auto produced = producedReference(*outcome.result))
            storeVarRef(*dst, *produced);
          else
            storeVar(*dst, *outcome.result);
        }
    meta.setIntentionField(intention, "waiting", 0);
    meta.setIntentionField(intention, "delegated", 0);
    meta.setIntentionField(intention, "ready", 1);
    return true;
  };

  // §6.5: a plan that failed is not tried again for this goal, and another
  // one starts in a later turn. With none left the goal has failed, and so has
  // the statement that waits for it.
  const auto planOf = [&](CellRef intention) {
    const auto plan = meta.intentionRef(intention, "plan");
    return plan ? clauseName(*plan) : std::string{};
  };
  const auto raisePlanFailed = [&](CellRef intention, std::string_view plan,
                                   std::string_view cause) {
    raise("PlanFailed", {{"intention", refCell(arena, core, intention)},
                         {"plan", arena.makeCell(plan)},
                         {"cause", arena.makeCell(cause)}});
  };
  // Whether the goal has a plan that this intention has not tried, which it
  // then has. The arms of one plan are the clauses `Name`, `Name$2`, …, and
  // going from one to another of them is no failure of the plan.
  const auto nextPlan = [&](CellRef intention, std::string_view cause) {
    const auto failed = planOf(intention);
    const auto next   = meta.tryNextPlan(
        intention,
        static_cast<std::size_t>(setting("vagent.condition_turn_fuel", 256)),
        intentionArgs(intention));
    if (!next || !*next) return false;
    const auto declared = [](std::string_view name) {
      return name.substr(0, name.find('$'));
    };
    if (declared(planOf(intention)) != declared(failed))
      raisePlanFailed(intention, failed, cause);
    return true;
  };
  const auto planFailed = [&](CellRef intention, std::string_view cause) {
    if (nextPlan(intention, cause)) return;
    raisePlanFailed(intention, planOf(intention), cause);
    const auto delegator = zigzag::present(static_cast<CellRef>(
        meta.intentionField(intention, "delegator").value_or(0)));
    raise("GoalFailed", {{"intention", refCell(arena, core, intention)},
                         {"goal", arena.makeCell(goalNameOf(intention))},
                         {"cause", arena.makeCell("no_untried_plans")}});
    if (remoteMemberRef(delegator))
      stageOutcome(intention, "failed", "no_untried_plans");
    unlinkRank(arena, intention, dims.intention);
    if (!delegator || remoteMemberRef(delegator)) return;
    zigzag::expectWritten(
        arena.unlink(*delegator, dims.subgoal, DimVector::POS));
    if (goalKindOf(goalOf(*delegator)) == 2 &&
        meta.intentionField(*delegator, "delegator").value_or(0) == 0) {
      // A maintain goal waits before it is restored again.
      meta.setIntentionField(*delegator, "delegated", 0);
      meta.setIntentionField(*delegator, "ready", 1);
      meta.setIntentionField(*delegator, "blocked_until",
                             turn + setting("vagent.maintain_backoff", 1));
      return;
    }
    waitFailed(*delegator, "failed");
  };
  waitFailed = [&](CellRef intention, std::string_view cause) {
    meta.setIntentionField(intention, "waiting", 0);
    meta.setIntentionField(intention, "delegated", 0);
    if (!runElse(intention, cause)) planFailed(intention, cause);
  };

  // The values that an intention's plan gave its `let`s so far, on its record.
  const auto keptLets = [&](CellRef intention) {
    std::vector<CellRef> cells;
    if (const auto rec = varsRecord(arena, core, intention, "$lets", false))
      if (const auto chain =
              arena.linked(*rec, core.dims().values, DimVector::POS))
        std::ranges::copy(zigzag::rankAfter(arena, *chain, core.dims().step),
                          std::back_inserter(cells));
    return cells;
  };
  const auto giveLets = [&](CellRef intention, const std::vector<CellRef> &to) {
    const auto kept = keptLets(intention);
    for (std::size_t i = 0; i < std::min(kept.size(), to.size()); ++i)
      if (const auto value = core.render(kept[i]))
        core.writeValue(to[i], 0, std::nullopt, *value);
  };
  const auto keepLets = [&](CellRef intention,
                            const std::vector<CellRef> &from) {
    if (from.empty()) return;
    const auto rec = varsRecord(arena, core, intention, "$lets", true);
    if (!rec) return;
    if (arena.linked(*rec, core.dims().values, DimVector::POS))
      zigzag::expectWritten(
          arena.unlink(*rec, core.dims().values, DimVector::POS));
    CellRef last = arena.makeCell();
    zigzag::expectWritten(
        arena.link(*rec, core.dims().values, DimVector::POS, last));
    for (const CellRef cell : from) {
      const auto kept = arena.makeCell();
      core.writeValue(
          kept, 0, std::nullopt,
          core.render(cell).value_or(CellValue{zigzag::vortex::Absent{}}));
      zigzag::expectWritten(
          arena.link(last, core.dims().step, DimVector::POS, kept));
      last = kept;
    }
  };

  // §3.5: ready intentions advance one spine step per settle — record
  // stepping, never cursor state. body_replaced is checked against the
  // adoption-time +d.spin name before any member runs.
  for (const CellRef intention :
       agentStopped || agentDestroying
           ? std::vector<CellRef>{}
           : zigzag::rankAfter(arena, agent, dims.intention) |
                 std::ranges::to<std::vector>()) {
    const auto waiting = meta.intentionField(intention, "waiting").value_or(0);
    if (waiting != 0) {
      // §3.5/§3.6 resume: the journal holds the percept the awaited
      // event journaled as; a match links +d.evidence — the provenance
      // edge that owns the cell through promote — and readies the
      // intention (the spine index already points past the await
      // member). Missed + deadline → faulted, the failure ladder's rung
      // before drop when.
      const auto awaitEvent = [&]() -> std::optional<CellRef> {
        if (const auto rec =
                varsRecord(arena, core, intention, "awaitEvent", false))
          return arena.linked(*rec, core.dims().values, DimVector::POS);
        return std::nullopt;
      }();
      const auto deadline =
          meta.intentionField(intention, "awaitDeadline").value_or(0);
      // V6's parked effect completes on either result name sharing the
      // request's correlation — done binds the payload, failed faults
      // into the else ladder through the percept's `fault` record.
      const auto awaitEffect =
          meta.intentionField(intention, "awaitEffect").value_or(0) != 0;
      // A mark the adapter wrote between turns — childDown's "down" or
      // resumed's "migrated" — is the freshest fact the intention can
      // hold: it postdates everything already journaled, so it wins
      // over a delivered reply that the dead member or the previous
      // incarnation sent before the mark was laid. One-shot like
      // `refused`: unlink before the else runs so a re-park can't
      // inherit the death.
      {
        std::string awaitFault;
        if (const auto rec =
                varsRecord(arena, core, intention, "awaitFault", false))
          if (const auto v =
                  arena.linked(*rec, core.dims().values, DimVector::POS))
            awaitFault = std::string{arena.textOf(*v)};
        if (!awaitFault.empty()) {
          if (const auto rec =
                  varsRecord(arena, core, intention, "awaitFault", false))
            zigzag::expectWritten(
                arena.unlink(*rec, core.dims().values, DimVector::POS));
          waitFailed(intention, awaitFault);
          continue;
        }
      }
      bool matched = false;
      std::optional<CellRef> matchCellOpt;
      // The occurrence `as g` binds is the delivered payload term when
      // the percept carries an envelope — `r.field` reads it through
      // #FIND in the resumed body exactly as the guard saw it.
      std::optional<CellRef> matchDelivered;
      // awaitCorr's request id survives the block — an `r := ask`
      // bind tells answers from `as g` envelopes by its presence.
      std::string corr;
      if (awaitEvent) {
        const auto wanted = arena.textOf(*awaitEvent);
        // awaitCorr narrows the match to the answer carrying this
        // request's id — the adapter echoes the outbox entry's id on
        // the journal cell's `correlation` record.
        if (const auto rec =
                varsRecord(arena, core, intention, "awaitCorr", false))
          if (const auto v =
                  arena.linked(*rec, core.dims().values, DimVector::POS))
            corr = std::string{arena.textOf(*v)};
        // A structural AwaitTerm parks its marshaled term as a scalar
        // ref; the percept's `grab` ref carries the delivered
        // envelope. A percept with no envelope compares as its own
        // 0-child term, so `await Foo()` still matches name-only.
        const auto awaitTerm = [&]() -> std::optional<CellRef> {
          if (const auto rec =
                  varsRecord(arena, core, intention, "awaitTerm", false))
            if (const auto v =
                    arena.linked(*rec, core.dims().values, DimVector::POS))
              return referentOf(arena, *v);
          return std::nullopt;
        }();
        // The belief form's satisfaction set is the bank, not the
        // journal: a matching fact clause is the wake's evidence.
        bool beliefForm = false;
        if (const auto rec =
                varsRecord(arena, core, intention, "awaitForm", false))
          if (const auto v =
                  arena.linked(*rec, core.dims().values, DimVector::POS))
            beliefForm = arena.textOf(*v) == "belief";
        // A parked guard head is a per-candidate wake filter — the
        // `as` binding's arg is the delivered payload term, and a
        // refusal or a failed verdict leaves the intention parked for
        // the next match rather than faulting the turn.
        const auto awaitGuard = [&]() -> std::optional<CellRef> {
          if (const auto rec =
                  varsRecord(arena, core, intention, "awaitGuard", false))
            if (const auto v =
                    arena.linked(*rec, core.dims().values, DimVector::POS))
              return referentOf(arena, *v);
          return std::nullopt;
        }();
        const auto guardPasses = [&](CellRef delivered,
                                     std::optional<CellRef> seen) {
          if (!awaitGuard) return true;
          const auto stored = intentionArgs(intention);
          std::size_t bound = 0;
          std::vector<CellValue> gArgs;
          for (const auto &name : paramNamesOf(*awaitGuard)) {
            if (name == "$owner")
              gArgs.push_back(ownerValue(intention));
            else if (name == kEventDetails)
              gArgs.emplace_back(CellReference{eventDetails(seen)});
            else if (bound < stored.size())
              gArgs.push_back(stored[bound++]);
            else
              gArgs.emplace_back(CellReference{delivered});
          }
          const auto go =
              meta.runFragment(*awaitGuard, gArgs, exec.cursor, maxCycles);
          condFault(intention, go);
          return produces(go);
        };
        if (beliefForm && awaitTerm) {
          for (const CellRef clause : meta.beliefsOf(arena.textOf(*awaitTerm)))
            if (const auto head =
                    arena.linked(clause, core.dims().grab, DimVector::POS);
                head && meta.termMatches(*awaitTerm, *head)) {
              if (!guardPasses(clause, std::nullopt)) continue;
              zigzag::expectWritten(
                  arena.link(intention, dims.evidence, DimVector::POS, clause));
              matched      = true;
              matchCellOpt = clause;
              break;
            }
        }
        if (!beliefForm)
          for (const CellRef percept :
               zigzag::rankAfter(arena, agent, dims.seen)) {
            const auto pname = arena.textOf(percept);
            if (!std::ranges::contains(eventNames(pname), wanted) &&
                !(awaitEffect && pname == "EffectFailed"))
              continue;
            // The delivered envelope: grab→payload when the percept
            // carries one, the percept itself otherwise — the term
            // an `as` binding's `r.field` reads through #FIND.
            CellRef delivered = percept;
            if (const auto rec =
                    varsRecord(arena, core, percept, "grab", false))
              if (const auto v =
                      arena.linked(*rec, core.dims().values, DimVector::POS))
                if (const auto r = referentOf(arena, *v)) delivered = *r;
            if (awaitTerm && !meta.termMatches(*awaitTerm, delivered)) continue;
            if (!corr.empty()) {
              bool same = false;
              if (const auto prec =
                      varsRecord(arena, core, percept, "correlation", false))
                if (const auto v =
                        arena.linked(*prec, core.dims().values, DimVector::POS))
                  same = arena.textOf(*v) == corr;
              if (!same) continue;
            }
            if (!guardPasses(delivered, percept)) continue;
            zigzag::expectWritten(
                arena.link(intention, dims.evidence, DimVector::POS, percept));
            matched        = true;
            matchCellOpt   = percept;
            matchDelivered = delivered;
            break;
          }
      }
      if (matched) {
        const CellRef matchCell = *matchCellOpt;
        // An "answer" delivery's typed fault runs the `else` ladder
        // with the reply's cause instead of binding — `unanswered`
        // and `remote_fault` are the receiver-side names for it.
        std::string replyFault;
        if (const auto rec = varsRecord(arena, core, matchCell, "fault", false))
          if (const auto v =
                  arena.linked(*rec, core.dims().values, DimVector::POS))
            replyFault = std::string{arena.textOf(*v)};
        if (!replyFault.empty()) {
          waitFailed(intention, replyFault);
          continue;
        }
        // awaitBind carries the `as g`/`r := ask` destination across
        // the park — the occurrence lands agent-side, the same
        // Intention/Agent-ref shape adopt/spawn bind. The journal
        // cell stays reachable through +d.evidence; what `as` names
        // is the event term so `r.field` reads the payload's data.
        bodyOwner = meta.intentionRef(intention, "owner");
        if (const auto rec =
                varsRecord(arena, core, intention, "awaitBind", false))
          if (const auto v =
                  arena.linked(*rec, core.dims().values, DimVector::POS))
            if (const auto dst = variable(arena.textOf(*v), true)) {
              const auto bound = matchDelivered.value_or(matchCell);
              // An ask reply (`corr` set) delivers the bare answer
              // cell: a leaf answer binds its value so `r` reads 42,
              // not a handle — a structured answer stays a ref for
              // `r.field`/#FIND. An `as g` binding always takes the
              // ref: its value is the term to Find on. The store goes
              // through the classified helpers — a reference answer
              // stays a reference, and a var.slot keeps
              // its holder.
              bool stored = false;
              if (!corr.empty()) {
                const auto n = arena.asInt64(bound);
                if (const auto target = arena.handleTarget(bound)) {
                  storeVarRef(*dst, *target);
                  stored = true;
                } else if (n) {
                  storeVar(*dst, CellValue{*n});
                  stored = true;
                } else if (const auto d = arena.asDouble(bound)) {
                  storeVar(*dst, CellValue{*d});
                  stored = true;
                } else if (const auto b = arena.asBool(bound)) {
                  storeVar(*dst, CellValue{*b});
                  stored = true;
                } else if (!isCompound(core, bound)) {
                  storeVar(*dst, CellValue{std::string{arena.textOf(bound)}});
                  stored = true;
                }
              }
              if (!stored) storeVarRef(*dst, bound);
            }
        meta.setIntentionField(intention, "waiting", 0);
        meta.setIntentionField(intention, "ready", 1);
      } else if (turn >= deadline) {
        // V6's elapsed deadline stages cancel to the binding — best
        // effort by the host contract — before the statement's own
        // ladder; the correlation names the in-flight request.
        if (awaitEffect) {
          std::optional<CellRef> call;
          if (const auto rec =
                  varsRecord(arena, core, intention, "awaitCall", false))
            if (const auto v =
                    arena.linked(*rec, core.dims().values, DimVector::POS))
              call = referentOf(arena, *v);
          stageOutbox("cancel", call, {}, {}, std::nullopt, corr);
        }
        waitFailed(intention, "deadline");
      }
      if (!matched) continue;
    }
    const auto delegated =
        meta.intentionField(intention, "delegated").value_or(0);
    if (delegated != 0) {
      // A staged `refuse` reply marks the wait — the receiver's
      // accepts admitted no adoption, so there is no child to drop.
      // The refusal is one-shot: clearing it before the else runs
      // keeps a later re-delegation from inheriting the flag.
      std::string refused;
      if (const auto rec = varsRecord(arena, core, intention, "refused", false))
        if (const auto v =
                arena.linked(*rec, core.dims().values, DimVector::POS))
          refused = std::string{arena.textOf(*v)};
      if (!refused.empty()) {
        if (const auto rec =
                varsRecord(arena, core, intention, "refused", false))
          zigzag::expectWritten(
              arena.unlink(*rec, core.dims().values, DimVector::POS));
        waitFailed(intention, refused);
        continue;
      }
      // A remote delegation's Down mark — the member died between
      // turns, so the park faults now with the death cause instead of
      // riding its within bound out. A local delegation carries no
      // awaitPeer, so the mark can only be remote.
      std::string awaitFault;
      if (const auto rec =
              varsRecord(arena, core, intention, "awaitFault", false))
        if (const auto v =
                arena.linked(*rec, core.dims().values, DimVector::POS))
          awaitFault = std::string{arena.textOf(*v)};
      if (!awaitFault.empty()) {
        if (const auto rec =
                varsRecord(arena, core, intention, "awaitFault", false))
          zigzag::expectWritten(
              arena.unlink(*rec, core.dims().values, DimVector::POS));
        waitFailed(intention, awaitFault);
        continue;
      }
      // achieve within: the delegation's own deadline. Expiry drops
      // the unfinished +d.subgoal children — the delegator's
      // notification path must not fire on them afterwards — then
      // the parent rides the ordinary fault ladder. A remote wait
      // ending owes the delegate §954's cancel first.
      const auto deadline =
          meta.intentionField(intention, "awaitDeadline").value_or(0);
      if (deadline != 0 && turn >= deadline) {
        stageCancel(intention);
        for (const CellRef child :
             zigzag::rankAfter(arena, intention, dims.subgoal) |
                 std::ranges::to<std::vector>()) {
          stageCancel(child);
          unlinkRank(arena, child, dims.intention);
        }
        zigzag::expectWritten(
            arena.unlink(intention, dims.subgoal, DimVector::POS));
        waitFailed(intention, "deadline");
      }
      continue;
    }
    const auto ready   = meta.intentionField(intention, "ready").value_or(0);
    const auto faulted = meta.intentionField(intention, "faulted").value_or(0);
    const auto blockedTill =
        meta.intentionField(intention, "blocked_until").value_or(0);
    if (ready == 0) continue;
    if (faulted != 0) {
      // §3.5's ladder: a fault parks for vagent.intention_backoff
      // turns, then retries; at the vagent.max_intention_faults cap
      // the goal's dropTest is the reconsideration boundary —
      // producing drops the record off the rank, failing (or
      // absent) leaves it
      // faulted for inspection.
      if (blockedTill > turn) continue;
      const auto faults = meta.intentionField(intention, "faults").value_or(0);
      if (faults >= setting("vagent.max_intention_faults", 3)) {
        const auto goal = goalOf(intention);
        bool dropped    = false;
        if (goal)
          if (const auto rec =
                  varsRecord(arena, core, *goal, "dropTest", false))
            if (const auto head =
                    arena.linked(*rec, core.dims().values, DimVector::POS)) {
              const auto outcome = runCondition(*head, intention);
              condFault(intention, outcome);
              dropped = produces(outcome);
            }
        if (dropped) {
          // A dropped subgoal fails the parent's achieve — the fault
          // ladder decides retry vs. drop there too. A remote
          // delegator hears it as outcome{dropped,subgoal_dropped}.
          const auto delegator =
              meta.intentionField(intention, "delegator").value_or(0);
          if (remoteMemberRef(
                  zigzag::present(static_cast<CellRef>(delegator)))) {
            stageOutcome(intention, "dropped", "subgoal_dropped");
          } else if (delegator != 0) {
            waitFailed(static_cast<CellRef>(delegator), "subgoal_dropped");
          }
          raise("GoalDropped",
                {{"intention", refCell(arena, core, intention)},
                 {"goal", arena.makeCell(goalNameOf(intention))}});
          unlinkRank(arena, intention, dims.intention);
        } else if (meta.intentionField(intention, "goalFailed").value_or(0) ==
                   0) {
          // The ladder's cap is §6.3's "no applicable untried plan
          // remains": the goal has failed. V1 parks the record for
          // inspection rather than unlinking — a GoalFailed handler is
          // where re-adoption or an explicit drop happens — so the
          // raise runs once via the flag.
          stageOutcome(intention, "failed", "no_untried_plans");
          raise("GoalFailed", {{"intention", refCell(arena, core, intention)},
                               {"goal", arena.makeCell(goalNameOf(intention))},
                               {"cause", arena.makeCell("no_untried_plans")}});
          meta.setIntentionField(intention, "goalFailed", 1);
        }
        continue;
      }
      // Backoff expired below the cap — retry the same member.
      meta.setIntentionField(intention, "faulted", 0);
    }
    if (blockedTill > turn) continue;

    // A maintain intention is a monitor, never a spine-runner:
    // delegator==0 marks it — each settle re-evals holds and a lapse
    // fires a restorer child through the ordinary delegation
    // machinery (+d.subgoal, delegated park, retire write-back). The
    // child is an ordinary intention and runs the plan; its retire
    // readies the monitor for the re-check. maintain_backoff bounds
    // the refire rate after an unsuccessful pass.
    const auto goalCell = goalOf(intention);
    const auto goalKind = goalKindOf(goalCell);
    if (goalKind == 2 &&
        meta.intentionField(intention, "delegator").value_or(0) == 0) {
      bool holds = true;
      if (goalCell) {
        std::optional<CellRef> holdsHead;
        if (const auto rec =
                varsRecord(arena, core, *goalCell, "holdsTest", false))
          holdsHead = arena.linked(*rec, core.dims().values, DimVector::POS);
        const auto stored = intentionArgs(intention);
        const auto pnames =
            holdsHead ? paramNamesOf(*holdsHead) : std::vector<std::string>{};
        // `?v` naming a goal param constrains the fact to the adopted
        // value; a fresh `?name` captures the fact child's. Seeding the
        // env with the bound args is what tells them apart.
        std::map<std::string, CellValue, std::less<>> seededEnv;
        for (std::size_t i = 0; i < stored.size() && i < pnames.size(); ++i)
          seededEnv.emplace(pnames[i], stored[i]);
        // holdsBelief is a container whose +d.step rank carries one
        // unification pattern per `believes` conjunct (+d.step
        // membership, not +d.grab: a pattern's own arguments start on
        // its +d.grab, which would join this rank). `holds` is existential over
        // bindings: the scalar half may reject a captured env, so the walk
        // backtracks each pattern through the bank until the whole
        // conjunction — every belief matched AND the peeled
        // remainder true — succeeds on one env. A captured `?name`
        // that never bound (reachable only if the head's tail out-
        // runs what the patterns captured) fails the leaf.
        std::vector<CellRef> patterns;
        if (const auto rec =
                varsRecord(arena, core, *goalCell, "holdsBelief", false))
          if (const auto container =
                  arena.linked(*rec, core.dims().values, DimVector::POS))
            patterns = std::ranges::to<std::vector>(
                zigzag::rankAfter(arena, *container, core.dims().step));
        const auto scalarHolds = [&](const auto &env) {
          if (!holdsHead) return true;
          auto args = stored;
          for (std::size_t i = stored.size(); i < pnames.size(); ++i) {
            const auto it = env.find(pnames[i]);
            if (it == env.end()) return false;
            args.push_back(it->second);
          }
          const auto outcome = runCondition(*holdsHead, intention, args);
          condFault(intention, outcome);
          // §6.4: a refused condition is "unchanged" — no restorer
          // fires on a lapse the runtime never actually proved.
          return outcome.refusal != MetaRunOutcome::Refusal::None ||
                 outcome.produced;
        };
        const std::function<bool(std::size_t, decltype(seededEnv))> solve =
            [&](std::size_t i, const decltype(seededEnv) &env) -> bool {
          if (i == patterns.size()) return scalarHolds(env);
          const auto &pattern = patterns[i];
          const auto pred     = arena.textOf(pattern);
          for (const auto clause : meta.beliefsOf(pred)) {
            if (const auto fact =
                    arena.linked(clause, core.dims().grab, DimVector::POS)) {
              auto attempt = env;
              if (meta.matchInto(pattern, *fact, attempt) &&
                  solve(i + 1, attempt))
                return true;
            }
          }
          return false;
        };
        if (!patterns.empty() || holdsHead) holds = solve(0, seededEnv);
      }
      if (!holds) {
        // The restorer inherits the monitor's bound args — a
        // parameterized maintain's restorer works on the same values.
        // The refs re-describe off the stored chain so a marked arg
        // survives this re-adoption's own fold.
        std::vector<CellRef> argRefs;
        auto child =
            meta.adoptGoal(*goalCell, turn,
                           static_cast<std::size_t>(
                               setting("vagent.condition_turn_fuel", 256)),
                           intentionArgs(intention, &argRefs), argRefs);
        if (!child) {
          faultIntention(intention, "restorer");
          continue;
        }
        meta.setIntentionRef(*child, "delegator", intention);
        zigzag::expectWritten(
            arena.link(zigzag::rankTail(arena, intention, dims.subgoal),
                       dims.subgoal, DimVector::POS, *child));
        meta.setIntentionField(intention, "delegated", 1);
        meta.setIntentionField(intention, "ready", 0);
        meta.setIntentionField(intention, "blocked_until",
                               turn + setting("vagent.maintain_backoff", 1));
      }
      continue;
    }

    const auto planOpt = [&]() -> std::optional<CellRef> {
      if (const auto rec = varsRecord(arena, core, intention, "plan", false))
        if (const auto v =
                arena.linked(*rec, core.dims().values, DimVector::POS))
          return referentOf(arena, *v);
      return std::nullopt;
    }();
    const auto bodyName = [&]() -> std::string {
      if (const auto rec =
              varsRecord(arena, core, intention, "bodyName", false))
        if (const auto v =
                arena.linked(*rec, core.dims().values, DimVector::POS))
          return std::string{arena.textOf(*v)};
      return {};
    }();
    if (!planOpt) {
      faultIntention(intention, "no_plan");
      continue;
    }
    const CellRef planCell = *planOpt;
    // body_replaced: the clause's +d.spin target re-pointed since
    // adoption — graft/prune — so resume refuses silently running the
    // wrong segment.
    std::string liveName;
    if (const auto head =
            arena.linked(planCell, core.dims().spin, DimVector::POS))
      if (const auto name =
              arena.linked(*head, core.dims().name, DimVector::POS))
        liveName = std::string{arena.textOf(*name)};
    if (liveName != bodyName) {
      faultIntention(intention, "body_replaced");
      continue;
    }

    const auto spine = zigzag::rankAfter(arena, planCell, core.dims().step) |
                       std::ranges::to<std::vector>();
    const auto stepIdx = static_cast<std::size_t>(
        meta.intentionField(intention, "step").value_or(0));
    // The cells of a plan's `let`s are the clause's, and other intentions may
    // have the same plan, so each keeps its own from one step to the next.
    const auto lets = letsOf(planCell);
    giveLets(intention, lets);
    // A plan keeps what its statements did before the one that failed (V13).
    // A step that the runtime refuses may be taken later, so it waits its turn
    // on the ladder; a plan whose body failed is over.
    // Each part runs on a cursor of its own, and leaves no choice point behind
    // on any way out, so the tick scheduler never steps a dead one.
    const auto runPart = [&](const CellRef head) {
      const auto args    = withOwner(intentionArgs(intention), intention);
      const auto before  = arena.mark();
      const auto choices = vm.choiceStack().size();
      const auto cursor  = vm.spawnCursor(armHalt, "plan_arm");
      const auto close   = [&](const bool keep) {
        vm.cut(choices);
        zigzag::expectMarkOrder(keep ? arena.discard(before)
                                       : arena.release(before));
        vm.disposeCursor(cursor);
      };
      try {
        const auto ran = ranFragment(
            planCell, meta.runFragment(head, args, cursor, maxCycles));
        close(ran != Ran::Fault);
        if (ran == Ran::Fault) notes_.push_back(std::exchange(fault_, {}));
        if (ran == Ran::Failed)
          notes_.push_back(std::format("{} failed", clauseName(planCell)));
        return ran;
      } catch (...) {
        close(false);
        throw;
      }
    };
    auto ran = Ran::Through;
    if (spine.empty()) {
      // A single-fragment clause: step 0 runs the spin head, then
      // the intention retires.
      if (stepIdx == 0) {
        const auto head =
            arena.linked(planCell, core.dims().spin, DimVector::POS);
        if (!head) {
          faultIntention(intention, "no_body");
          continue;
        }
        ran = runPart(*head);
      }
    } else if (stepIdx < spine.size()) {
      const auto member = spine[stepIdx];
      const auto args   = withOwner(intentionArgs(intention), intention);
      ran               = ranGuards(planCell, member, args);
      if (ran == Ran::Failed) {
        // It stands in a branch that is not taken.
        ran = Ran::Through;
      } else if (ran == Ran::Fault) {
        notes_.push_back(std::exchange(fault_, {}));
      } else if (const auto verb = marks.verbOf(arena, member)) {
        const auto before = arena.mark();
        bodyOwner         = meta.intentionRef(intention, "owner");
        if (runHostStep(member, intention)) {
          zigzag::expectMarkOrder(arena.discard(before));
        } else {
          zigzag::expectMarkOrder(arena.release(before));
          // A def of the plan's, or a verb of std:meta, failed as any
          // statement does; another step may be taken later.
          ran = (*verb == HostVerb::MemberCall || *verb == HostVerb::Meta) &&
                        fault_.empty()
                    ? Ran::Failed
                    : Ran::Fault;
          if (!fault_.empty()) notes_.push_back(std::exchange(fault_, {}));
        }
      } else {
        ran = runPart(member);
      }
    }
    keepLets(intention, lets);
    if (ran == Ran::Failed) {
      planFailed(intention, "failed");
      continue;
    }
    if (ran == Ran::Fault) {
      // Track 4B: a plan that cannot go on gives way to another one, if the
      // goal has one that this intention has not tried.
      if (nextPlan(intention, "body")) continue;
      faultIntention(intention, "body");
      continue;
    }
    const auto next = stepIdx + 1;
    if (next >= std::max<std::size_t>(spine.size(), 1)) {
      // The body's last member ran. For an achieve goal that is not
      // success yet — the guide's contract is that a plan's end
      // without `succeed when` counts as a failed plan: eval the
      // goal's succeedTest, failure goes back down the ladder.
      const auto goal = goalOf(intention);
      if (goal) {
        if (goalKindOf(goal) == 1) {
          bool refused   = false;
          bool succeeded = true;
          if (const auto rec =
                  varsRecord(arena, core, *goal, "succeedTest", false))
            if (const auto head =
                    arena.linked(*rec, core.dims().values, DimVector::POS)) {
              const auto outcome = runCondition(*head, intention);
              condFault(intention, outcome);
              refused   = outcome.refusal != MetaRunOutcome::Refusal::None;
              succeeded = produces(outcome);
            }
          // §6.4: a refused succeedTest is "unchanged" — the intention
          // parks past the spine end so the next settle re-tests the
          // condition rather than re-running the last member, and
          // never faults on a verdict it never got.
          if (refused) {
            meta.setIntentionField(intention, "step",
                                   static_cast<std::int64_t>(next));
            continue;
          }
          if (!succeeded) {
            planFailed(intention, "succeed_unmet");
            continue;
          }
        }
      }
      // A spine ending on a suspended verb can't retire — the record
      // stays parked until the await match (or the deadline rung)
      // resolves the suspension; the wake re-enters here with step
      // already past the end and retires then. delegated and waiting
      // are the two suspension flags the host arms set.
      if (meta.intentionField(intention, "delegated").value_or(0) != 0 ||
          meta.intentionField(intention, "waiting").value_or(0) != 0) {
        meta.setIntentionField(intention, "step",
                               static_cast<std::int64_t>(next));
        continue;
      }
      // The intention retires; a delegating parent's achieve resumes
      // on this completion. A remote delegator hears it as
      // outcome{achieved} — the same resume, over the wire.
      const auto delegator =
          meta.intentionField(intention, "delegator").value_or(0);
      if (remoteMemberRef(zigzag::present(static_cast<CellRef>(delegator)))) {
        stageOutcome(intention, "achieved");
      } else if (delegator != 0) {
        meta.setIntentionField(static_cast<CellRef>(delegator), "delegated", 0);
        meta.setIntentionField(static_cast<CellRef>(delegator), "ready", 1);
      }
      raise("GoalAchieved", {{"intention", refCell(arena, core, intention)},
                             {"goal", arena.makeCell(goalNameOf(intention))}});
      unlinkRank(arena, intention, dims.intention);
    } else {
      meta.setIntentionField(intention, "step",
                             static_cast<std::int64_t>(next));
    }
  }

  // Success: discard(m0) keeps the turn, then cut(0) drops the base CP too.
  zigzag::expectMarkOrder(arena.discard(m0));
  vm.cut(0);
  // The §3.2 residual assertion — marks and choice points must both be
  // empty before the post-commit section can run consumeWork-free.
  if (arena.outstandingMarks() != 0)
    return std::unexpected(ActorError::ExecutionFailed);

  (void)meta.drainPendingRegisters();

  // Post-commit work is consumeWork-free: reads and the bounded
  // compaction only — the §3.2 invariant costs nothing.
  const auto compactEvery = setting("vagent.compact_every", 0);
  if (compactEvery > 0 && (turn + 1) % compactEvery == 0) {
    (void)arena.compact();
  }
  return std::string{"ok"};
}

std::vector<OutboxEntry>
VagentExecutor::drainOutbox(zigzag::ArenaManifold &arena,
                            zigzag::vortex::VortexCore &core,
                            zigzag::CellRef agent) {
  // Reads only — no marks, no consumeWork. The §3.7 contract makes
  // this safe to call post-commit: entries stay on the rank and the
  // host binding deduplicates by `id`. d.outbox is in the pre-mark
  // turn vocabulary, so findOrMint resolves here, never mints.
  const auto outboxDim = core.findOrMintDimension("d.outbox");
  std::vector<OutboxEntry> entries;
  for (const CellRef entry : zigzag::rankAfter(arena, agent, outboxDim)) {
    auto read = [&](std::string_view field) -> std::string {
      const auto rec = varsRecord(arena, core, entry, field, false);
      if (!rec) return {};
      const auto value = arena.linked(*rec, core.dims().values, DimVector::POS);
      return value ? std::string{arena.textOf(*value)} : std::string{};
    };
    const auto cellField =
        [&](std::string_view name) -> std::optional<CellRef> {
      const auto rec = varsRecord(arena, core, entry, name, false);
      if (!rec) return std::nullopt;
      return arena.linked(*rec, core.dims().values, DimVector::POS);
    };
    const auto refField = [&](std::string_view name) -> std::optional<CellRef> {
      const auto value = cellField(name);
      if (!value) return std::nullopt;
      return referentOf(arena, *value);
    };
    const auto payloadCell = refField("payload");
    entries.push_back(OutboxEntry{
        .kind        = read("kind"),
        .target      = read("target"),
        .payload     = payloadCell ? std::string{arena.textOf(*payloadCell)}
                                   : std::string{},
        .id          = read("id"),
        .scope       = read("scope"),
        .payloadCell = payloadCell,
        .sender      = agent,
        .delegator   = refField("delegator"),
        .percept     = read("percept"),
        .correlation = read("correlation"),
        .fault       = read("fault"),
        .ordinal     = cellField("ordinal").and_then(
            [&](CellRef cell) { return arena.asInt64(cell); }),
        .cell         = entry,
        .targetMember = refField("targetMember"),
        .capacity     = read("capacity"),
        .preempts =
            varsRecord(arena, core, entry, "preempts", false).has_value()});
  }
  return entries;
}

std::vector<Delivery> VagentExecutor::route(zigzag::ArenaManifold &arena,
                                            zigzag::vortex::VortexCore &core,
                                            zigzag::CellRef programRoot,
                                            const OutboxEntry &entry) {
  // Kinds the drain handles without routing — effect/cancel are host
  // work answered on the request's correlation, spawn a wire request
  // — are never percepts; an empty target would broadcast them.
  if (entry.kind == "effect" || entry.kind == "cancel" || entry.kind == "spawn")
    return {};
  // Name resolution only — the receiver's own turn owns everything
  // after the percept name. "0"/empty is the broadcast fan-out the
  // emit schema reserves; `self`/`parent` and other implicit handles
  // resolve as directory names only, which is why spawn binds a cell.
  const auto dirs   = core.findOrMintDimension("d.dirs");
  const auto agents = core.findOrMintDimension("d.agents");
  const auto space  = core.findOrMintDimension("d.space");
  std::vector<Delivery> deliveries;
  for (const CellRef dir : zigzag::rankAfter(arena, programRoot, dirs))
    for (const CellRef member : zigzag::rankAfter(arena, dir, agents)) {
      // `in <scope>` narrows the member set: only members spawned
      // into that space match. A member with no +d.space edge (the
      // declared agent) is outside every scope.
      if (!entry.scope.empty()) {
        const auto s = arena.linked(member, space, DimVector::POS);
        if (!s || arena.textOf(*s) != entry.scope) continue;
      }
      std::string name;
      if (const auto n = arena.linked(member, core.dims().name, DimVector::POS))
        name = std::string{arena.textOf(*n)};
      if (entry.target == "0" || entry.target.empty() || name == entry.target)
        deliveries.push_back(Delivery{
            .agent = member,
            // An ask reply overrides the percept name — its payload
            // is the bare answer value, so the question name rides
            // the entry's own `percept` field instead.
            .percept = entry.percept.empty() ? entry.payload : entry.percept,
            .id      = entry.id,
            .kind    = entry.kind,
            .payloadCell = entry.payloadCell,
            .correlation = entry.correlation,
            .sender      = entry.sender,
            .delegator   = entry.delegator,
            .fault       = entry.fault,
            .ordinal     = entry.ordinal});
    }
  return deliveries;
}

void VagentExecutor::deliver(zigzag::ArenaManifold &arena,
                             zigzag::vortex::VortexCore &core,
                             const Delivery &delivery) const {
  if (!delivery.agent) return;
  const CellRef agent = *delivery.agent;

  // §3.7's idempotence key, receiver-side: the entry's stable id
  // journals onto +d.delivered, so a re-drained record or a double
  // drain stages no second inbox/percept. The rank is deliberately
  // unbounded — evicting an id is how a duplicate becomes a fresh
  // delivery. An empty id isn't tracked.
  if (!delivery.id.empty()) {
    const auto delivered = core.findOrMintDimension("d.delivered");
    for (const CellRef idCell : zigzag::rankAfter(arena, agent, delivered))
      if (arena.textOf(idCell) == delivery.id) return;
    zigzag::expectWritten(arena.link(zigzag::rankTail(arena, agent, delivered),
                                     delivered, DimVector::POS,
                                     arena.makeCell(delivery.id)));
  }

  if (delivery.kind == "tell" || delivery.kind == "untell" ||
      delivery.kind == "achieve" || delivery.kind == "ask" ||
      delivery.kind == "refuse" || delivery.kind == "outcome" ||
      delivery.kind == "cancel") {
    // A cross-agent effect isn't a percept — it lands as an inbox
    // record the receiver's own settle processes (assert/retract for
    // tell/untell, subgoal adoption for achieve). Every cell
    // reference rides a scalar — sender-side fanout means N records
    // can name one program-image term, and -d.* holds a single
    // inbound edge per dim.
    const auto inbox  = core.findOrMintDimension("d.inbox");
    const auto record = arena.makeCell();
    zigzag::expectWritten(arena.link(zigzag::rankTail(arena, agent, inbox),
                                     inbox, DimVector::POS, record));
    zigzag::expectWritten(arena.link(record, core.findOrMintDimension("d.verb"),
                                     DimVector::POS,
                                     arena.makeCell(delivery.kind)));
    const auto refField = [&](std::string_view name,
                              std::optional<CellRef> ref) {
      if (!ref) return;
      if (const auto rec = varsRecord(arena, core, record, name, true))
        zigzag::expectWritten(arena.link(*rec, core.dims().values,
                                         DimVector::POS,
                                         refCell(arena, core, *ref)));
    };
    refField("grab", delivery.payloadCell);
    refField("sender", delivery.sender);
    refField("delegator", delivery.delegator);
    // The delivery's semantic correlation is the request's durable
    // token — a wire requestId carries a transport leg suffix the
    // remote side cannot reconstruct. "ask" echoes it on the reply's
    // percept and "achieve" on the refuse/outcome replies, so either
    // sender-side wait resolves exactly one request.
    const auto token =
        delivery.correlation.empty() ? delivery.id : delivery.correlation;
    if (!token.empty())
      if (const auto rec = varsRecord(arena, core, record, "correlation", true))
        zigzag::expectWritten(arena.link(
            *rec, core.dims().values, DimVector::POS, arena.makeCell(token)));
    return;
  }

  if (delivery.percept.empty()) return;
  // The message path's two effects, split for adapter staging: the
  // journal entry is what a parked await/ask matches against, the
  // pending entry is what the receiver's settle dispatches. Pending
  // stays journal-free for internal events — delivery journals
  // explicitly instead.
  const auto seen = arena.makeCell(delivery.percept);
  if (!delivery.correlation.empty())
    if (const auto rec = varsRecord(arena, core, seen, "correlation", true))
      zigzag::expectWritten(arena.link(*rec, core.dims().values, DimVector::POS,
                                       arena.makeCell(delivery.correlation)));
  // An ask reply's typed fault: the wake match reads it before the
  // payload and takes the sender's `else` cause instead of binding.
  if (!delivery.fault.empty())
    if (const auto rec = varsRecord(arena, core, seen, "fault", true))
      zigzag::expectWritten(arena.link(*rec, core.dims().values, DimVector::POS,
                                       arena.makeCell(delivery.fault)));
  if (delivery.ordinal) {
    if (delivery.sender)
      if (const auto rec = varsRecord(arena, core, seen, "source", true))
        zigzag::expectWritten(
            arena.link(*rec, core.dims().values, DimVector::POS,
                       refCell(arena, core, *delivery.sender)));
    if (const auto rec = varsRecord(arena, core, seen, "ordinal", true))
      zigzag::expectWritten(
          arena.link(*rec, core.dims().values, DimVector::POS,
                     arena.makeScalarCell(*delivery.ordinal)));
  }
  // The term envelope rides as a scalar ref — the durable record of
  // what the percept carried, so it must survive a fold as a marked
  // ref rather than a dead position. AwaitTerm is belief-form (the
  // checker's term() requires a predicate), so nothing consumes it
  // today; the schema is what a future field-matching event await reads.
  if (delivery.payloadCell)
    if (const auto rec = varsRecord(arena, core, seen, "grab", true))
      zigzag::expectWritten(
          arena.link(*rec, core.dims().values, DimVector::POS,
                     refCell(arena, core, *delivery.payloadCell)));
  journalAppend(arena, agent, seen, core.findOrMintDimension("d.seen"),
                static_cast<std::size_t>(setting("vagent.journal_size", 64)));
  const auto pending = core.findOrMintDimension("d.pending");
  const auto pend    = arena.makeCell(delivery.percept);
  // The pending trigger points back at its own seen record — the
  // drain hands the guard eval the delivered payload's ref, not just
  // the name, so `where` on the handler sees the event's args.
  if (const auto rec = varsRecord(arena, core, pend, "grab", true))
    zigzag::expectWritten(arena.link(*rec, core.dims().values, DimVector::POS,
                                     refCell(arena, core, seen)));
  zigzag::expectWritten(arena.link(zigzag::rankTail(arena, agent, pending),
                                   pending, DimVector::POS, pend));
}

void VagentExecutor::deliveryFailed(zigzag::ArenaManifold &arena,
                                    zigzag::vortex::VortexCore &core,
                                    const OutboxEntry &entry,
                                    DeliveryCause cause) const {
  if (!entry.sender) return;
  // The sender-side half of §7.3's honest bound: the request's own id
  // keys the dedupe, so the outbox rank's persistence cannot turn one
  // unroutable entry into a stream of identical failures. The key is
  // namespaced because +d.delivered is shared with `deliver`'s
  // arrival marks — an entry whose broadcast leg already delivered
  // back to its own sender must not swallow a remote leg's failure.
  // An id-less entry raises once per call — the caller's job to avoid.
  if (!entry.id.empty() &&
      !adapterOnce(arena, core, *entry.sender,
                   std::format("deliveryfailed:{}", entry.id)))
    return;
  // The event payload rides the +d.step/+d.name envelope the raise
  // path mints — `occurrence.to` resolves no member for an unknown
  // name, so the target text is the honest Agent-typed value.
  TermBuilder failed{core, "DeliveryFailed"};
  failed.field("to", arena.makeCell(entry.target))
      ->field("kind", arena.makeCell(entry.kind))
      ->field("cause", arena.makeCell(deliveryCauseName(cause)));
  const auto payload = failed.build();
  queueAdapterPercept(
      arena, core, *entry.sender, "DeliveryFailed", payload,
      static_cast<std::size_t>(setting("vagent.journal_size", 64)));
}

void VagentExecutor::childDown(zigzag::ArenaManifold &arena,
                               zigzag::vortex::VortexCore &core,
                               zigzag::CellRef agent,
                               zigzag::CellRef child) const {
  // One down per member: the key rides the member's ref so the
  // ActorDown trailing an orderly `stop` (which pre-marks the same
  // key beside ChildStopping) and a redelivered mesh report both
  // collapse to the first raise.
  if (!adapterOnce(arena, core, agent, std::format("childdown:{}", child)))
    return;
  // The settle's `Down(child)` rung is markPeerWaits with the death
  // cause — "down" is what the else ladder reports for a member the
  // mesh reported lost.
  markPeerWaits(arena, core, agent, child, "down");
  const auto payload = TermBuilder{core, "ChildDown"}
                           .field("child", refCell(arena, core, child))
                           ->build();
  queueAdapterPercept(
      arena, core, agent, "ChildDown", payload,
      static_cast<std::size_t>(setting("vagent.journal_size", 64)));
}

void VagentExecutor::childStopping(zigzag::ArenaManifold &arena,
                                   zigzag::vortex::VortexCore &core,
                                   zigzag::CellRef agent,
                                   zigzag::CellRef member,
                                   std::string_view cause) const {
  // §5.x's closed cause set — "stop" is the executor's own verb;
  // "terminate", "lease" and "init" arrive adapter-side. The dedupe
  // key is shared with `stop` so the parent reports one
  // ChildStopping regardless of which side observed the death.
  if (!adapterOnce(arena, core, agent, std::format("childstopping:{}", member)))
    return;
  // The trailing ActorDown reports the same death — pre-marking its
  // key keeps "one ChildStopping even when ActorDown follows" a
  // journal fact rather than a race.
  (void)adapterOnce(arena, core, agent, std::format("childdown:{}", member));
  // The member's own `on Destroy` runs the same handler a `stop`
  // would trigger — queued, not raised, so it dispatches inside the
  // member's own settle.
  if (const auto rec = varsRecord(arena, core, member, "$destroying", true))
    zigzag::expectWritten(arena.link(*rec, core.dims().values, DimVector::POS,
                                     arena.makeScalarCell(std::int64_t{1})));
  queueAdapterPercept(
      arena, core, member, "Destroy", arena.makeCell("Destroy"),
      static_cast<std::size_t>(setting("vagent.journal_size", 64)));
  markPeerWaits(arena, core, agent, member, cause);
  TermBuilder stopping{core, "ChildStopping"};
  stopping.field("child", refCell(arena, core, member))
      ->field("cause", arena.makeCell(cause));
  const auto payload = stopping.build();
  queueAdapterPercept(
      arena, core, agent, "ChildStopping", payload,
      static_cast<std::size_t>(setting("vagent.journal_size", 64)));
}

void VagentExecutor::spawnFailed(zigzag::ArenaManifold &arena,
                                 zigzag::vortex::VortexCore &core,
                                 zigzag::CellRef agent,
                                 zigzag::CellRef child) const {
  if (!adapterOnce(arena, core, agent, std::format("spawnfailed:{}", child)))
    return;
  // §8.6: the refused name's staged deliveries fail too — the outbox
  // rank persists, so each rides DeliveryFailed's own per-id dedupe
  // rather than unlinking what the adapter might still inspect.
  std::string refusedName;
  if (const auto n = arena.linked(child, core.dims().name, DimVector::POS))
    refusedName = std::string{arena.textOf(*n)};
  if (!refusedName.empty())
    for (const auto &entry : drainOutbox(arena, core, agent))
      if (entry.target == refusedName)
        deliveryFailed(arena, core, entry, DeliveryCause::SpawnRefused);
  const auto payload = TermBuilder{core, "SpawnFailed"}
                           .field("child", refCell(arena, core, child))
                           ->build();
  queueAdapterPercept(
      arena, core, agent, "SpawnFailed", payload,
      static_cast<std::size_t>(setting("vagent.journal_size", 64)));
}

void VagentExecutor::stoppedByParent(zigzag::ArenaManifold &arena,
                                     zigzag::vortex::VortexCore &core,
                                     zigzag::CellRef agent) const {
  // §4.5's orderly stop as the wire asks for it: the `stop`
  // performative landed after the adapter's parent check, so the
  // sequence the in-turn verb runs locally runs here on the real
  // agent — `destroying` parks every phase but the pending drain,
  // where the queued Destroy dispatches under the member's own settle.
  if (const auto rec = varsRecord(arena, core, agent, "$destroying", true))
    zigzag::expectWritten(arena.link(*rec, core.dims().values, DimVector::POS,
                                     arena.makeScalarCell(std::int64_t{1})));
  queueAdapterPercept(
      arena, core, agent, "Destroy", arena.makeCell("Destroy"),
      static_cast<std::size_t>(setting("vagent.journal_size", 64)));
  markPeerWaits(arena, core, agent, agent, "stop");
}

void VagentExecutor::moved(zigzag::ArenaManifold &arena,
                           zigzag::vortex::VortexCore &core,
                           zigzag::CellRef agent,
                           zigzag::CellRef member) const {
  // The dedupe keys the new reference: one Moved per pid, a second
  // migration arrives on a different member cell and reports again.
  if (!adapterOnce(arena, core, agent, std::format("moved:{}", member))) return;
  // §5.4's "receivers update $peers": every vars record still holding
  // a same-name member that isn't this reference rebinds to it — a
  // member ref is the honest stale-marker because names, not cells,
  // are the durable peer identity.
  std::string name;
  if (const auto n = arena.linked(member, core.dims().name, DimVector::POS))
    name = std::string{arena.textOf(*n)};
  if (!name.empty())
    for (const CellRef rec :
         zigzag::rankAfter(arena, agent, recordKeyDim(core))) {
      const auto v = arena.linked(rec, core.dims().values, DimVector::POS);
      if (!v) continue;
      const auto ref = referentOf(arena, *v);
      if (!ref) continue;
      const auto held = *ref;
      if (held == member) continue;
      const auto heldName =
          arena.linked(held, core.dims().name, DimVector::POS);
      if (!heldName || arena.textOf(*heldName) != name) continue;
      // A number-carried ref (a var slot's holder) is rewritten in place: the
      // holder is the cell fragment bindings resolved, and unlinking it would
      // orphan them. A reference cell is replaced.
      if (arena.handleTarget(*v)) {
        zigzag::expectWritten(
            arena.unlink(rec, core.dims().values, DimVector::POS));
        zigzag::expectWritten(arena.link(rec, core.dims().values,
                                         DimVector::POS,
                                         refCell(arena, core, member)));
      } else {
        writeInt(arena, *v, static_cast<std::int64_t>(member));
      }
    }
  const auto payload = TermBuilder{core, "Moved"}
                           .field("name", refCell(arena, core, member))
                           ->build();
  queueAdapterPercept(
      arena, core, agent, "Moved", payload,
      static_cast<std::size_t>(setting("vagent.journal_size", 64)));
}

void VagentExecutor::injectPercept(
    zigzag::ArenaManifold &arena, zigzag::vortex::VortexCore &core,
    zigzag::CellRef agent, std::string_view name,
    const std::vector<std::pair<std::string, zigzag::vortex::CellValue>>
        &fields,
    std::string_view id, std::string_view kind, std::string_view correlation,
    std::optional<zigzag::CellRef> sender,
    const std::optional<std::int64_t> ordinal) const {
  if (name.empty()) return;
  // The same two channels marshalTermExpr gives a literal (valueCell).
  const auto payload = marshalFields(core, name, fields);
  deliver(arena, core,
          Delivery{.agent       = agent,
                   .percept     = std::string{name},
                   .id          = std::string{id},
                   .kind        = std::string{kind},
                   .payloadCell = payload,
                   .correlation = std::string{correlation},
                   .sender      = sender,
                   // A wire achieve's delegator can't name the remote
                   // intention — the sender member carries it, and the
                   // adoption's replies stage back member-addressed.
                   .delegator = kind == "achieve" ? sender : std::nullopt,
                   .ordinal   = ordinal});
}

void VagentExecutor::resumed(zigzag::ArenaManifold &arena,
                             zigzag::vortex::VortexCore &core,
                             zigzag::CellRef agent) const {
  // §5.4: an effect wait cannot follow the device — the in-flight
  // binding belonged to the old pid's host. The mark goes through
  // the same awaitFault rung a Down writes, so the else ladder's
  // cause is "migrated", not "down".
  for (const CellRef intention : zigzag::rankAfter(
           arena, agent, core.findOrMintDimension("d.intention"))) {
    if (intentionFlag(arena, core, intention, "waiting") == 0) continue;
    if (!varsRecord(arena, core, intention, "awaitEffect", false)) continue;
    if (const auto rec = varsRecord(arena, core, intention, "awaitFault", true))
      zigzag::expectWritten(arena.link(*rec, core.dims().values, DimVector::POS,
                                       arena.makeCell("migrated")));
  }
}

} // namespace xanadu::vagent
