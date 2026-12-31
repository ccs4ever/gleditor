#include "adapter.hpp"

#include "../scalar.hpp"
#include "../vortex/worker_context.hpp"
#include "genesis.hpp"
#include "image_spawn.hpp"
#include "meta.hpp"
#include "module.hpp"
#include "percept_codec.hpp"
#include "records.hpp"
#include "term_args.hpp"

#include <bit>
#include <format>
#include <vector>

namespace xanadu::vagent {

namespace {

namespace mesh = zigzag::vortex::mesh;
using xanadu::identity::MessageType;
using zigzag::CellRef;
using zigzag::DimVector;

/// The text a wire requestId carries for its target, so one broadcast cannot
/// collide with itself across members. It is encoded here at the boundary,
/// written once and never read back: the target travels as the pid itself.
[[nodiscard]] std::string wireRequestSuffix(const mesh::ActorPid &pid) {
  return std::format("{}:{}{}:{}:{}:{}", pid.node.size(), pid.node,
                     pid.cursor.size(), pid.cursor, pid.epoch,
                     pid.spawnSequence);
}

/// `home +d.dirs → directory +d.agents → member` — the walk
/// agentCellOf encodes in the executor, repeated here so the adapter
/// resolves through the same durable shape.
[[nodiscard]] std::vector<CellRef>
directoryMembers(zigzag::ArenaManifold &arena,
                 zigzag::vortex::VortexCore &core) {
  const auto dirs   = core.findOrMintDimension("d.dirs");
  const auto agents = core.findOrMintDimension("d.agents");
  std::vector<CellRef> members;
  for (const CellRef dir : zigzag::rankAfter(arena, core.home(), dirs))
    for (const CellRef member : zigzag::rankAfter(arena, dir, agents))
      members.push_back(member);
  return members;
}

/// The member's durable `pid` record: a pid cell whose parts are cells,
/// overwritten per incarnation.
[[nodiscard]] std::optional<mesh::ActorPid>
memberPidOf(zigzag::ArenaManifold &arena, zigzag::vortex::VortexCore &core,
            CellRef member) {
  const auto rec = varsRecord(arena, core, member, "$pid", false);
  return rec ? readPid(arena, core, *rec) : std::nullopt;
}

/// The member cell @p member's `$parent` record names — the scalar-ref
/// convention every vars-bound member rides. Absent for a top-level
/// member.
[[nodiscard]] std::optional<CellRef>
parentMember(zigzag::ArenaManifold &arena, zigzag::vortex::VortexCore &core,
             CellRef member) {
  const auto rec = varsRecord(arena, core, member, "$parent", false);
  if (!rec) return std::nullopt;
  const auto v = arena.linked(*rec, core.dims().values, DimVector::POS);
  if (!v) return std::nullopt;
  return referentOf(arena, *v);
}

} // namespace

VagentAdapter::VagentAdapter(VagentExecutor executor)
    : executor_(std::move(executor)) {}

void VagentAdapter::bindNative(std::string_view capacity,
                               std::string_view method, NativeBody body) {
  natives_.emplace(std::pair{std::string{capacity}, std::string{method}},
                   BoundNative{std::move(body)});
}

VagentAdapter *VagentAdapter::setSpawnSender(SpawnSender sender) {
  spawnSender_ = std::move(sender);
  return this;
}

VagentAdapter *VagentAdapter::setSendSender(SendSender sender) {
  sendSender_ = std::move(sender);
  return this;
}

VagentAdapter *VagentAdapter::setImageSender(ImageSender sender) {
  imageSender_ = std::move(sender);
  return this;
}

std::string VagentAdapter::stageSend(
    zigzag::vortex::WorkerContext &ctx, CellRef sender, CellRef targetMember,
    std::string_view percept,
    const std::vector<std::pair<std::string, zigzag::vortex::CellValue>>
        &fields,
    std::string_view id) const {
  auto &arena       = ctx.arena;
  auto &core        = ctx.core;
  const auto outbox = core.findOrMintDimension("d.outbox");
  const auto position =
      std::ranges::to<std::vector>(zigzag::rankAfter(arena, sender, outbox))
          .size();
  const auto entry = arena.makeCell();
  zigzag::expectWritten(arena.link(zigzag::rankTail(arena, sender, outbox),
                                   outbox, DimVector::POS, entry));
  const auto outField = [&](std::string_view name, CellRef value) {
    if (const auto rec = varsRecord(arena, core, entry, name, true))
      zigzag::expectWritten(
          arena.link(*rec, core.dims().values, DimVector::POS, value));
  };
  outField("kind", arena.makeCell("send"));
  outField("percept", arena.makeCell(std::string{percept}));
  outField("targetMember", refCell(arena, core, targetMember));
  if (!fields.empty()) {
    const auto payload = marshalFields(core, percept, fields);
    outField("payload", refCell(arena, core, payload));
  }
  const auto requestId = std::string{id};
  outField("id", arena.makeCell(
                     requestId.empty()
                         ? std::format("send:{}:{}", targetMember, position)
                         : requestId));
  return requestId.empty() ? std::format("send:{}:{}", targetMember, position)
                           : requestId;
}

std::expected<std::string, mesh::ActorError>
VagentAdapter::operator()(const mesh::ActorExecution &exec,
                          zigzag::vortex::WorkerContext &ctx) {
  auto &arena = ctx.arena;
  auto &core  = ctx.core;

  // Mesh → language pid translation: a noted member's exec pid is
  // rewritten to its directory index — agentCellOf's namespace — so
  // the inner turn picks the same member the pid record names. The
  // language-pid fallback applies only while *no* member carries a
  // pid record (harness turns and pre-genesis contexts fabricate
  // pids in that namespace); once genesis notes any member, an
  // unresolvable exec pid must resolve to nobody — guessing a member
  // by index under the runtime's global spawnSequence would run a
  // turn on the wrong agent.
  mesh::ActorExecution turn = exec;
  std::optional<CellRef> self;
  if (const auto member = memberForPid(ctx, exec.pid)) {
    self = member;
    if (const auto index = memberIndex(ctx, *member))
      turn.pid.spawnSequence = *index + 1;
  } else {
    const auto members  = directoryMembers(arena, core);
    const auto anyNoted = std::ranges::any_of(members, [&](CellRef m) {
      return memberPidOf(arena, core, m).has_value();
    });
    if (!anyNoted) {
      const auto index =
          exec.pid.spawnSequence < 2
              ? std::size_t{0}
              : static_cast<std::size_t>(exec.pid.spawnSequence - 1);
      if (index < members.size()) self = members[index];
    }
  }

  if (exec.message && exec.message->type == MessageType::ActorDown) {
    // A monitored member's down arrives as a mailbox message; the
    // percept the language dispatches is ChildDown, so the raw
    // message is consumed here — journaling it as a generic
    // "ActorDown" event would double-report the same loss.
    if (self && exec.message->source)
      if (const auto dead = memberForPid(ctx, *exec.message->source)) {
        // §4.5's lease-vs-loss classification: the monitor's
        // "unreachable" (phi + lease + discovery evidence) and any
        // unknown reason are the loss path — ChildDown. An orderly
        // cause announces a stopping member, which reports
        // ChildStopping; the shared dedupe collapses whichever report
        // arrives second.
        const auto &reason = exec.message->reason;
        const auto cause   = reason == "stopped" ? std::string_view{"stop"}
                             : reason == "stop" || reason == "terminate" ||
                                   reason == "lease" || reason == "init"
                                 ? std::string_view{reason}
                                 : std::string_view{};
        if (!cause.empty())
          executor_.childStopping(arena, core, *self, *dead, cause);
        else
          executor_.childDown(arena, core, *self, *dead);
      }
    turn.message.reset();
  }

  if (exec.message && self && exec.message->type == MessageType::ActorSend &&
      exec.message->source) {
    // The wire's fielded-percept arm: `value` parses as
    // `Name{f: v, …}` — the codec the remote drain arm renders and
    // the runner's --send shares. Three control names get adapter
    // handling (Moved, stop, ChildStopping) because their semantics
    // live above a plain inject; a bare name stays on the executor's
    // message path, which dispatches it verbatim.
    if (const auto spec = parsePercept(exec.message->value)) {
      if (spec->name == "Moved") {
        // §5.4's "receivers update $peers": the envelope's source is
        // the peer's new incarnation — the fresh reference cell the
        // holder's same-name records rebind to. The peer's durable
        // name rides the payload's `name` field.
        std::string movedName;
        for (const auto &[field, value] : spec->fields)
          if (field == "name")
            if (const auto *text = std::get_if<std::string>(&value))
              movedName = *text;
        if (!movedName.empty()) {
          const auto dirs   = core.findOrMintDimension("d.dirs");
          const auto agents = core.findOrMintDimension("d.agents");
          const auto fresh  = arena.makeCell();
          // The fresh incarnation files on the moved member's own
          // directory — its type resolves through the same-name head
          // there, and a sibling module's same-named agent is a
          // different type. The receiver's vars records still name
          // the previous incarnation (the rebind moved() performs), so
          // its directory answers; the first directory is the fallback
          // for a peer this receiver never recorded.
          std::optional<CellRef> movedDir;
          for (const CellRef rec :
               zigzag::rankAfter(arena, *self, recordKeyDim(core))) {
            const auto v =
                arena.linked(rec, core.dims().values, DimVector::POS);
            if (!v) continue;
            const auto ref = arena.handleTarget(*v);
            if (!ref) continue;
            const auto held = *ref;
            const auto hn =
                arena.linked(held, core.dims().name, DimVector::POS);
            if (!hn || arena.textOf(*hn) != movedName) continue;
            if (const auto d =
                    memberDirectoryOf(arena, core, dirs, agents, held))
              movedDir = *d;
            break;
          }
          if (!movedDir)
            for (const CellRef dir :
                 zigzag::rankAfter(arena, core.home(), dirs)) {
              movedDir = dir;
              break;
            }
          if (movedDir)
            zigzag::expectWritten(
                arena.link(zigzag::rankTail(arena, *movedDir, agents), agents,
                           DimVector::POS, fresh));
          zigzag::expectWritten(arena.link(fresh, core.dims().name,
                                           DimVector::POS,
                                           arena.makeCell(movedName)));
          noteMemberPid(ctx, fresh, *exec.message->source);
          executor_.moved(arena, core, *self, fresh);
          // A moved parent arrives as the same cursor under a new
          // node/epoch — the pid's content identity is what survives
          // an incarnation, and a name-less $parent member gives the
          // name rebind nothing to find. Rename $parentPid to the new
          // incarnation so the next genesis rebinds through it, and
          // swing the $parent scalar now.
          if (const auto pp =
                  varsRecord(arena, core, *self, "$parentPid", false))
            if (arena.linked(*pp, core.dims().values, DimVector::POS))
              if (const auto old = readPid(arena, core, *pp);
                  old && old->cursor == exec.message->source->cursor) {
                writePid(arena, core, *pp, *exec.message->source);
                if (const auto prec =
                        varsRecord(arena, core, *self, "$parent", true)) {
                  if (arena.linked(*prec, core.dims().values, DimVector::POS))
                    zigzag::expectWritten(arena.unlink(
                        *prec, core.dims().values, DimVector::POS));
                  zigzag::expectWritten(
                      arena.link(*prec, core.dims().values, DimVector::POS,
                                 refCell(arena, core, fresh)));
                }
              }
        }
        turn.message.reset();
      } else if (spec->name == "stop") {
        // §7.1's "accepted from the parent only": the wire source's
        // pid must be the member $parent records. Anyone else's stop
        // is consumed and dropped — no refuse kind is defined for it.
        const auto parent = parentMember(arena, core, *self);
        if (parent &&
            memberPidOf(arena, core, *parent) == exec.message->source) {
          executor_.stoppedByParent(arena, core, *self);
          // §4.5's announcement returns over the same arm — the
          // parent hears ChildStopping{cause:"stop"} from the
          // member's own drain, not the mesh.
          stageSend(ctx, *self, *parent, "ChildStopping",
                    {{"cause", std::string{"stop"}}}, {});
        }
        turn.message.reset();
      } else if (spec->name == "ChildStopping") {
        // The child's orderly-stop report: `child` is the wire's
        // source (the member cell its pid records), `cause` the
        // payload field — executor-side dedupe keeps the trailing
        // ActorDown from doubling the raise.
        std::string cause;
        for (const auto &[field, value] : spec->fields)
          if (field == "cause")
            if (const auto *text = std::get_if<std::string>(&value))
              cause = *text;
        if (const auto child = memberForPid(ctx, *exec.message->source))
          executor_.childStopping(arena, core, *self, *child,
                                  cause.empty() ? "stop" : cause);
        turn.message.reset();
      } else if (!spec->fields.empty()) {
        // A fielded wire percept injects through the same deliver
        // path --send uses — the request id rides +d.delivered's
        // dedupe, the pending entry dispatches in this turn's settle.
        // `__`-prefixed fields are the sender's transport metadata:
        // __kind/__correlation restore the staged record's semantics,
        // and the wire source maps to the member delivery records as
        // the belief's +d.source.
        // __ordinal is an emitted event's.
        std::string kind, correlation;
        std::optional<std::int64_t> ordinal;
        std::vector<std::pair<std::string, zigzag::vortex::CellValue>> fields;
        for (const auto &f : spec->fields) {
          const auto text = std::get_if<std::string>(&f.second);
          if (f.first == "__kind") {
            if (text) kind = *text;
            continue;
          }
          if (f.first == "__correlation") {
            if (text) correlation = *text;
            continue;
          }
          if (f.first == "__ordinal") {
            if (const auto *count = std::get_if<std::int64_t>(&f.second))
              ordinal = *count;
            continue;
          }
          fields.push_back(f);
        }
        const auto sender = memberForPid(ctx, *exec.message->source);
        executor_.injectPercept(arena, core, *self, spec->name, fields,
                                exec.message->requestId, kind, correlation,
                                sender, ordinal);
        turn.message.reset();
      }
    }
  }

  auto result = executor_(turn, ctx);
  if (result && self) drain(ctx, *self, &exec.grant);
  return result;
}

std::expected<void, mesh::ActorError>
VagentAdapter::genesis(const mesh::ActorGenesis &genesis,
                       zigzag::vortex::WorkerContext &ctx) {
  auto &arena = ctx.arena;
  auto &core  = ctx.core;
  // The actor is its own context's declared member — index 0 in the
  // home directory, the same cell an exec pid of sequence 1 picks.
  const auto members = directoryMembers(arena, core);
  if (members.empty()) return {};
  const CellRef self = members.front();

  // Phase-6's wiring: when the arena overlays a lineage fold —
  // spawn's pinned fold or resume's rebuild — genesis is the (a)–(e)
  // ceremony, not just pid bookkeeping. The lineage is the retained
  // store under the arena; the received band is the transported
  // comparand on resume and the same-store cycle on spawn. A fold
  // whose program never filed the image records binds no lineage —
  // the ceremony has no band to compare, so it stays skipped rather
  // than refused, matching the learn gate's closed-by-absence rule.
  if (const auto *base = arena.base(); base != nullptr) {
    if (const auto *lineage = base->store(); lineage != nullptr) {
      CellRef programRoot = core.home();
      // Track 4D: an image-spawned incarnation's programRef names the
      // sealed image — "vagent-image:@<version>" for a MicroVersion root,
      // plus ":<rootRef>" for a Cell root — so the ceremony verifies and
      // registers the image's own band and records rather than the
      // store-home program's. Member resolution stays home-rooted: the
      // spawned actor is a new incarnation of the same society.
      if (genesis.request != nullptr &&
          genesis.request->programRef.starts_with(kImageProgramRefPrefix)) {
        const auto rest =
            genesis.request->programRef.substr(kImageProgramRefPrefix.size());
        if (const auto colon = rest.rfind(':');
            colon != std::string_view::npos) {
          const auto digits = rest.substr(colon + 1);
          if (!digits.empty() && std::ranges::all_of(digits, [](const char c) {
                return c >= '0' && c <= '9';
              })) {
            try {
              const auto ref =
                  static_cast<CellRef>(std::stoull(std::string{digits}));
              if (arena.contains(ref)) programRoot = ref;
            } catch (...) {
            }
          }
        }
      }
      GenesisRoots roots{.programRoot = programRoot, .agentCell = self};
      // The agent's own declaration table, through the ownModule record
      // the runner filed — the table the turn's bind mint resolves bare
      // names in.
      if (const auto table = agentDeclarations(arena, core, self))
        roots.ownModule = *table;
      if (const auto rec =
              varsRecord(arena, core, programRoot, "imageRecord", false))
        if (const auto v =
                arena.linked(*rec, core.dims().values, DimVector::POS))
          roots.imageRecord = *v;
      if (const auto rec =
              varsRecord(arena, core, programRoot, "imageExtent", false))
        if (const auto v =
                arena.linked(*rec, core.dims().values, DimVector::POS))
          if (const auto extent = arena.asInt64(*v); extent && *extent > 0)
            roots.imageExtent = static_cast<std::uint32_t>(*extent);
      if (zigzag::present(roots.imageRecord) && roots.imageExtent.has_value()) {
        const auto &received =
            genesis.transported != nullptr ? *genesis.transported : *lineage;
        // A refusal here is the pairwise comparand failing closed —
        // the incarnation never notes a pid it cannot stand behind.
        if (const auto outcome =
                runGenesis(*lineage, received, arena, core, ctx.vm, roots);
            !outcome)
          return std::unexpected(mesh::ActorError::ExecutionFailed);
      }
    }
  }

  noteMemberPid(ctx, self, genesis.pid);

  // The spawn request's source is the pid that asked — the member
  // $parent records. Only a first spawn reads it: a resume's request
  // source is the migrator, not the parent, so the durable
  // $parentPid text is the persistent name — minted here, then every
  // genesis rebinds the $parent scalar through it. The scalar itself
  // does not survive promote; the text and the member's directory
  // edges do.
  if (genesis.transported == nullptr && genesis.request != nullptr &&
      genesis.request->source && *genesis.request->source != genesis.pid) {
    std::optional<CellRef> parent = memberForPid(ctx, *genesis.request->source);
    if (!parent) {
      parent            = arena.makeCell();
      const auto dirs   = core.findOrMintDimension("d.dirs");
      const auto agents = core.findOrMintDimension("d.agents");
      // The parent stands in the spawning member's society — its
      // directory is the member's own module's, so a same-named agent
      // in a sibling module stays a different type.
      std::optional<CellRef> parentDir;
      if (const auto own = memberDirectoryOf(arena, core, dirs, agents, self))
        parentDir = *own;
      else
        for (const CellRef dir : zigzag::rankAfter(arena, core.home(), dirs)) {
          parentDir = dir;
          break;
        }
      if (parentDir)
        zigzag::expectWritten(
            arena.link(zigzag::rankTail(arena, *parentDir, agents), agents,
                       DimVector::POS, *parent));
      noteMemberPid(ctx, *parent, *genesis.request->source);
    }
    if (const auto rec = varsRecord(arena, core, self, "$parentPid", true))
      writePid(arena, core, *rec, *genesis.request->source);
  }
  // Rebind the scalar through the durable pid text — first-spawn and
  // resume both land here, so a publish-stale position renames the
  // member the text survived. A moved parent keeps this pointing at
  // the old incarnation until Moved{name}'s peer rebind reaches it —
  // member naming on the wire is the deferred half.
  if (const auto rec = varsRecord(arena, core, self, "$parentPid", false))
    if (const auto parentPid = readPid(arena, core, *rec))
      if (const auto parent = memberForPid(ctx, *parentPid))
        if (const auto prec = varsRecord(arena, core, self, "$parent", true)) {
          if (arena.linked(*prec, core.dims().values, DimVector::POS))
            zigzag::expectWritten(
                arena.unlink(*prec, core.dims().values, DimVector::POS));
          zigzag::expectWritten(arena.link(*prec, core.dims().values,
                                           DimVector::POS,
                                           refCell(arena, core, *parent)));
        }

  if (genesis.transported != nullptr) {
    executor_.resumed(arena, core, self);
    // §5.4's outbound half: the migrated agent announces Moved{name}
    // to its parent and its children — member-addressed sends the
    // next committed turn's drain wires to each member's recorded
    // pid. Space hosts are not materialized as members yet; they join
    // the set when the space registry exists.
    const auto selfKey = memberPidOf(arena, core, self);
    std::string selfName;
    if (const auto n = arena.linked(self, core.dims().name))
      selfName = std::string{arena.textOf(*n)};
    std::vector<CellRef> targets;
    if (const auto parent = parentMember(arena, core, self))
      targets.push_back(*parent);
    for (const CellRef peer : directoryMembers(arena, core))
      if (parentMember(arena, core, peer) == std::optional{self})
        targets.push_back(peer);
    for (const CellRef target : targets)
      if (const auto key = memberPidOf(arena, core, target);
          key && key != selfKey)
        stageSend(ctx, self, target, "Moved", {{"name", selfName}},
                  std::format("moved:{}", target));
  }
  return {};
}

void VagentAdapter::drain(zigzag::vortex::WorkerContext &ctx, CellRef member,
                          const mesh::ActorGrant *parentGrant) const {
  auto &arena        = ctx.arena;
  auto &core         = ctx.core;
  const auto selfKey = memberPidOf(arena, core, member);
  // §3.7's remote arm: a member whose `pid` record names another
  // incarnation is wire-reachable — the send rides the same
  // `dispatched` mark the spawn arm uses (at-least-once by ordering,
  // the wire's own requestId dedupe keeps retries honest), and the
  // requestId carries the target's key so one broadcast can't
  // collide with itself across members.
  const auto remoteSend = [&](const OutboxEntry &entry,
                              const mesh::ActorPid &target) {
    if (!entry.cell ||
        varsRecord(arena, core, *entry.cell, "dispatched", false))
      return;
    if (!sendSender_) {
      executor_.deliveryFailed(arena, core, entry, DeliveryCause::Transport);
      return;
    }
    const auto &source = selfKey;
    if (!source) {
      executor_.deliveryFailed(arena, core, entry, DeliveryCause::Transport);
      return;
    }
    // The wire `value` is the percept's own term syntax — bare name
    // for field-less sends, `Name{f: v}` when the payload marshaled
    // fields the receiver's adapter parses back through
    // injectPercept. `__`-prefixed fields are transport metadata the
    // receiver strips before the percept lands: `__kind` keeps
    // tell/untell's belief effect and `__correlation` keeps an ask's
    // request id so the reply wakes the parked wait.
    const auto percept = entry.percept.empty() ? entry.payload : entry.percept;
    PerceptSpec spec{.name = percept};
    if (entry.payloadCell) {
      // The flat Name{f: v} codec admits only named scalar fields.
      // An unnamed argument would silently drop off the field list, a
      // nested term has no scalar spelling, and a reference cell is a
      // live arena position that means nothing off-node. Any of them
      // renders a corrupt percept — refuse the send honestly instead,
      // the same deliveryFailed arm transport faults take.
      const auto args = termArgs(core, *entry.payloadCell);
      for (const auto &arg : args) {
        if (!arg.name || isCompound(core, arg.value) ||
            arena.handleTarget(arg.value).has_value()) {
          executor_.deliveryFailed(arena, core, entry,
                                   DeliveryCause::Unmarshalable);
          return;
        }
      }
      for (const auto &arg : args) {
        zigzag::vortex::CellValue v;
        if (const auto i = arena.asInt64(arg.value))
          v = *i;
        else if (const auto d = arena.asDouble(arg.value))
          v = *d;
        else if (const auto b = arena.asBool(arg.value))
          v = *b;
        else
          v = std::string{arena.textOf(arg.value)};
        spec.fields.emplace_back(*arg.name, v);
      }
    }
    // Only the kinds `deliver` routes into +d.inbox change what the
    // receiver does — send/emit/stop all arrive as percepts either
    // way, so `__kind` there would be wire noise.
    if (entry.kind == "tell" || entry.kind == "untell" || entry.kind == "ask" ||
        entry.kind == "achieve" || entry.kind == "refuse" ||
        entry.kind == "outcome" || entry.kind == "cancel")
      spec.fields.emplace_back("__kind", entry.kind);
    if (!entry.correlation.empty())
      spec.fields.emplace_back("__correlation", entry.correlation);
    if (entry.ordinal) spec.fields.emplace_back("__ordinal", *entry.ordinal);
    mesh::ActorMessage message;
    message.type      = MessageType::ActorSend;
    message.requestId = entry.id + ":" + wireRequestSuffix(target);
    message.source    = *source;
    message.target    = target;
    message.value     = renderPercept(spec.name, spec.fields);
    const auto sent   = sendSender_(ctx, message);
    if (!sent) {
      executor_.deliveryFailed(arena, core, entry, DeliveryCause::Transport);
      return;
    }
    if (const auto rec =
            varsRecord(arena, core, *entry.cell, "dispatched", true))
      zigzag::expectWritten(arena.link(*rec, core.dims().values, DimVector::POS,
                                       arena.makeCell("1")));
  };
  for (const auto &entry : VagentExecutor::drainOutbox(arena, core, member)) {
    if (entry.targetMember) {
      // Member-addressed entries bypass name routing entirely — the
      // target's pid record decides wire-vs-local.
      if (const auto targetKey = memberPidOf(arena, core, *entry.targetMember);
          targetKey && targetKey != selfKey) {
        remoteSend(entry, *targetKey);
      } else {
        const auto percept =
            entry.percept.empty() ? entry.payload : entry.percept;
        executor_.deliver(arena, core,
                          Delivery{.agent       = entry.targetMember,
                                   .percept     = percept,
                                   .id          = entry.id,
                                   .kind        = entry.kind,
                                   .payloadCell = entry.payloadCell,
                                   .correlation = entry.correlation,
                                   .sender      = entry.sender,
                                   .delegator   = entry.delegator,
                                   .fault       = entry.fault});
      }
      continue;
    }
    if (entry.kind == "effect" || entry.kind == "cancel") {
      // Host work, not routing: an effect invokes its binding and
      // replies on the request's correlation; a cancel only notifies
      // — the parked wait already faulted on its own deadline. The
      // `dispatched` mark is what makes "performed once" durable: the
      // outbox rank persists, so without it every drain would re-run
      // the body and a checkpoint would replay it.
      if (!entry.cell ||
          varsRecord(arena, core, *entry.cell, "dispatched", false))
        continue;
      if (const auto rec =
              varsRecord(arena, core, *entry.cell, "dispatched", true))
        zigzag::expectWritten(arena.link(*rec, core.dims().values,
                                         DimVector::POS, arena.makeCell("1")));
      if (entry.kind != "effect") continue;

      std::optional<zigzag::CellRef> result;
      std::string fault;
      if (const auto fn =
              natives_.find(std::pair{entry.capacity, entry.payload});
          fn != natives_.end()) {
        if (auto out = fn->second.body(ctx, *entry.sender, entry.payloadCell))
          result = *out;
        else
          fault = std::move(out.error());
      } else {
        fault = "unbound";
      }
      Delivery reply{.agent   = entry.sender,
                     .percept = fault.empty() ? "EffectDone" : "EffectFailed",
                     .id      = entry.id + ":effect",
                     .kind    = "effect",
                     .payloadCell = std::nullopt,
                     .correlation = entry.id,
                     .sender      = entry.sender,
                     .delegator   = std::nullopt,
                     .fault       = fault};
      if (fault.empty()) {
        reply.payloadCell = result;
      } else {
        // Handlers read occurrence.capacity/method/cause — the
        // fielded record — while the parked wait takes the same
        // cause off the journal's fault record into its else ladder.
        TermBuilder payload{core, "EffectFailed"};
        payload.field("capacity", arena.makeCell(entry.capacity))
            ->field("method", arena.makeCell(entry.payload))
            ->field("cause", arena.makeCell(fault));
        reply.payloadCell = payload.build();
      }
      executor_.deliver(arena, core, reply);
      continue;
    }
    if (entry.kind == "spawn") {
      // A member the verb minted but the wire never asked for —
      // payloadCell is the member cell, entry.id the durable
      // requestId. At-least-once by ordering: the correlation is
      // durable before the send runs and `dispatched` marks only
      // after the attempt, so a crashed drain retries and send's
      // own requestId dedupe keeps the wire honest. No sender
      // installed leaves the entry pending — a member is a live
      // language-side child either way; the mesh spawn is the
      // integration layer's choice.
      if (!entry.cell || !entry.payloadCell ||
          varsRecord(arena, core, *entry.cell, "dispatched", false) ||
          !spawnSender_)
        continue;
      noteSpawnRequest(ctx, *entry.payloadCell, entry.id);
      const auto sent = spawnSender_(ctx, *entry.payloadCell, entry.id);
      if (const auto rec =
              varsRecord(arena, core, *entry.cell, "dispatched", true))
        zigzag::expectWritten(arena.link(*rec, core.dims().values,
                                         DimVector::POS, arena.makeCell("1")));
      // A send that can't even leave is the refusal's synchronous
      // half — the asynchronous one arrives through spawnOutcome.
      if (!sent)
        executor_.spawnFailed(arena, core, *entry.sender, *entry.payloadCell);
      continue;
    }
    if (entry.kind == "image") {
      // Track 4D: a staged image spawn — payloadCell is the Cell-arm
      // image root, payload the MicroVersion text, entry.id the durable
      // requestId. mayPromote is the parent's capability: absent it the
      // entry is consumed undispatched rather than retried forever —
      // the grant cannot grow mid-life. The sender itself re-checks
      // before promote runs; the runtime attenuates the child grant to
      // this parent's remaining budget.
      if (!entry.cell ||
          varsRecord(arena, core, *entry.cell, "dispatched", false) ||
          !imageSender_)
        continue;
      const bool promotable = parentGrant != nullptr && parentGrant->mayPromote;
      if (promotable) {
        // The spawn is consumed either way — a refused image leaves no
        // pending entry to retry, matching the dispatched mark below.
        const auto spawned = imageSender_(ctx, entry, *parentGrant);
        (void)spawned;
      }
      if (const auto rec =
              varsRecord(arena, core, *entry.cell, "dispatched", true))
        zigzag::expectWritten(arena.link(*rec, core.dims().values,
                                         DimVector::POS, arena.makeCell("1")));
      continue;
    }
    const auto deliveries =
        VagentExecutor::route(arena, core, core.home(), entry);
    if (deliveries.empty()) {
      // "0"/empty is broadcast — silence there means an empty
      // directory, never a fault. A concrete target the name scan
      // cannot find is the unroutable case §"delivery failure"
      // raises on the sender.
      if (!entry.target.empty() && entry.target != "0" &&
          !memberNamed(ctx, entry.target))
        executor_.deliveryFailed(arena, core, entry, DeliveryCause::Unroutable);
      continue;
    }
    for (const auto &delivery : deliveries) {
      // A name can resolve to a remote peer — the member's `pid`
      // record naming another incarnation turns the delivery into a
      // wire send; the requestId's target key keeps a broadcast to
      // two remote members from colliding on the wire's dedupe.
      if (const auto targetKey = memberPidOf(arena, core, *delivery.agent);
          targetKey && targetKey != selfKey) {
        remoteSend(entry, *targetKey);
      } else {
        executor_.deliver(arena, core, delivery);
      }
    }
  }
}

void VagentAdapter::noteMemberPid(zigzag::vortex::WorkerContext &ctx,
                                  CellRef member,
                                  const mesh::ActorPid &pid) const {
  if (const auto rec = varsRecord(ctx.arena, ctx.core, member, "$pid", true))
    writePid(ctx.arena, ctx.core, *rec, pid);
}

std::optional<CellRef>
VagentAdapter::memberForPid(zigzag::vortex::WorkerContext &ctx,
                            const mesh::ActorPid &pid) const {
  for (const CellRef member : directoryMembers(ctx.arena, ctx.core))
    if (memberPidOf(ctx.arena, ctx.core, member) == pid) return member;
  return std::nullopt;
}

std::optional<CellRef>
VagentAdapter::memberNamed(zigzag::vortex::WorkerContext &ctx,
                           std::string_view name) const {
  for (const CellRef member : directoryMembers(ctx.arena, ctx.core))
    if (const auto n =
            ctx.arena.linked(member, ctx.core.dims().name, DimVector::POS))
      if (ctx.arena.textOf(*n) == name) return member;
  return std::nullopt;
}

std::vector<CellRef>
VagentAdapter::members(zigzag::vortex::WorkerContext &ctx) const {
  return directoryMembers(ctx.arena, ctx.core);
}

std::optional<mesh::ActorPid>
VagentAdapter::memberPid(zigzag::vortex::WorkerContext &ctx,
                         CellRef member) const {
  return memberPidOf(ctx.arena, ctx.core, member);
}

std::optional<std::size_t>
VagentAdapter::memberIndex(zigzag::vortex::WorkerContext &ctx,
                           CellRef member) const {
  const auto members = directoryMembers(ctx.arena, ctx.core);
  for (std::size_t i = 0; i < members.size(); ++i)
    if (members[i] == member) return i;
  return std::nullopt;
}

void VagentAdapter::memberRebound(zigzag::vortex::WorkerContext &ctx,
                                  CellRef holder, CellRef member) const {
  executor_.moved(ctx.arena, ctx.core, holder, member);
}

void VagentAdapter::spawnRefused(zigzag::vortex::WorkerContext &ctx,
                                 CellRef parent, CellRef child) const {
  executor_.spawnFailed(ctx.arena, ctx.core, parent, child);
}

void VagentAdapter::memberStopping(zigzag::vortex::WorkerContext &ctx,
                                   CellRef parent, CellRef member,
                                   std::string_view cause) const {
  executor_.childStopping(ctx.arena, ctx.core, parent, member, cause);
}

std::optional<std::int64_t>
VagentAdapter::nextDeadline(zigzag::vortex::WorkerContext &ctx,
                            CellRef member) const {
  auto &arena = ctx.arena;
  auto &core  = ctx.core;
  std::optional<std::int64_t> earliest;
  // Only a parked intention is a live wait — a fired one leaves its
  // awaitDeadline behind until the intention unlinks, and a running
  // intention's stale field is not a wake the host owes.
  for (const CellRef intention : zigzag::rankAfter(
           arena, member, core.findOrMintDimension("d.intention"))) {
    const auto parked = [&](std::string_view flag) {
      const auto rec = varsRecord(arena, core, intention, flag, false);
      if (!rec) return false;
      const auto v = arena.linked(*rec, core.dims().values, DimVector::POS);
      return v && arena.asInt64(*v).value_or(0) != 0;
    };
    if (!parked("waiting") && !parked("delegated")) continue;
    const auto rec = varsRecord(arena, core, intention, "awaitDeadline", false);
    if (!rec) continue;
    const auto v = arena.linked(*rec, core.dims().values, DimVector::POS);
    if (!v) continue;
    const auto deadline = arena.asInt64(*v);
    if (!deadline) continue;
    if (!earliest || *deadline < *earliest) earliest = deadline;
  }
  return earliest;
}

void VagentAdapter::sendPercept(
    zigzag::vortex::WorkerContext &ctx, CellRef member, std::string_view name,
    const std::vector<std::pair<std::string, zigzag::vortex::CellValue>>
        &fields,
    std::string_view id) const {
  executor_.injectPercept(ctx.arena, ctx.core, member, name, fields, id);
}

bool VagentAdapter::pendingWork(zigzag::vortex::WorkerContext &ctx,
                                CellRef member) const {
  auto &arena = ctx.arena;
  auto &core  = ctx.core;
  for (const char *name : {"d.pending", "d.inbox"})
    if (!zigzag::rankAfter(arena, member, core.findOrMintDimension(name))
             .empty())
      return true;
  const auto valueOf = [&](const CellRef cell, std::string_view name) {
    const auto rec = varsRecord(arena, core, cell, name, false);
    return rec ? arena.linked(*rec, core.dims().values, DimVector::POS)
               : std::nullopt;
  };
  const auto flag = [&](const CellRef cell, std::string_view name) {
    const auto v = valueOf(cell, name);
    return v ? arena.asInt64(*v).value_or(0) : std::int64_t{0};
  };
  const auto refers = [&](const CellRef cell, std::string_view name) {
    const auto v = valueOf(cell, name);
    return v ? referentOf(arena, *v) : std::nullopt;
  };
  if (flag(member, "$stopped") != 0) return false;
  // A plan goes on by a step a turn. What waits for something, monitors a
  // maintain goal, has failed for good or has a condition that cannot be
  // tested goes on when something else wakes it.
  const auto monitors = [&](const CellRef intention) {
    const auto goal = refers(intention, "goal");
    return goal && flag(*goal, "goalKind") == 2 &&
           !refers(intention, "delegator");
  };
  for (const CellRef intention : zigzag::rankAfter(
           arena, member, core.findOrMintDimension("d.intention")))
    if (flag(intention, "ready") != 0 && flag(intention, "waiting") == 0 &&
        flag(intention, "delegated") == 0 &&
        flag(intention, "goalFailed") == 0 &&
        flag(intention, "conditionFaulted") == 0 && !monitors(intention))
      return true;
  return false;
}

void VagentAdapter::noteSpawnRequest(zigzag::vortex::WorkerContext &ctx,
                                     CellRef member,
                                     std::string_view requestId) const {
  const auto rec =
      varsRecord(ctx.arena, ctx.core, member, "spawnRequest", true);
  if (!rec) return;
  zigzag::expectWritten(ctx.arena.link(*rec, ctx.core.dims().values,
                                       DimVector::POS,
                                       ctx.arena.makeCell(requestId)));
}

void VagentAdapter::spawnOutcome(
    zigzag::vortex::WorkerContext &ctx, const mesh::ActorMessage &request,
    const std::expected<mesh::ActorPid, mesh::ActorError> &result) const {
  auto &arena        = ctx.arena;
  auto &core         = ctx.core;
  const auto members = directoryMembers(arena, core);
  for (const CellRef member : members) {
    const auto rec = varsRecord(arena, core, member, "spawnRequest", false);
    if (!rec) continue;
    const auto v = arena.linked(*rec, core.dims().values, DimVector::POS);
    if (!v || arena.textOf(*v) != request.requestId) continue;
    if (result) {
      // The grant's target is the child's real mesh identity —
      // the spawnRequest record's whole job is done once it lands.
      noteMemberPid(ctx, member, *result);
      zigzag::expectWritten(
          arena.unlink(*rec, core.dims().values, DimVector::POS));
    } else if (!members.empty()) {
      // §8.6: the requesting member is the child's $parent — the
      // member whose spawn minted it; the directory head is the
      // fallback for a child whose lineage record never landed.
      const auto requester = parentMember(arena, core, member);
      executor_.spawnFailed(arena, core, requester.value_or(members.front()),
                            member);
    }
    return;
  }
}

} // namespace xanadu::vagent
