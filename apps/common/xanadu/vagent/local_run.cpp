/**
 * @file local_run.cpp
 * @brief The single-node run behind `vagent run` and the VAgent mesh route.
 */
#include "common/xanadu/vagent/local_run.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <format>
#include <limits>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <tuple>
#include <utility>

#include "common/xanadu/store.hpp"
#include "common/xanadu/vagent/adapter.hpp"
#include "common/xanadu/vagent/decls.hpp"
#include "common/xanadu/vagent/frontend.hpp"
#include "common/xanadu/vagent/lineage.hpp"
#include "common/xanadu/vagent/module.hpp"
#include "common/xanadu/vagent/records.hpp"
#include "common/xanadu/vagent/self_compiler.hpp"
#include "common/xanadu/vagent/step_marks.hpp"
#include "common/xanadu/vortex/mesh_actor.hpp"
#include "common/xanadu/vortex/module_loader.hpp"
#include "common/xanadu/vortex/module_runtime.hpp"
#include "common/xanadu/vortex/result_text.hpp"
#include "common/xanadu/zigzag/cell_views.hpp"
#include "common/xanadu/zigzag/query_scalar.hpp"

namespace xanadu::vagent {
namespace {

using xanadu::identity::Fingerprint;
using xanadu::identity::MessageType;
using zigzag::vortex::WorkerContext;
using zigzag::vortex::mesh::ActorError;
using zigzag::vortex::mesh::ActorExecution;
using zigzag::vortex::mesh::ActorGenesis;
using zigzag::vortex::mesh::ActorGrant;
using zigzag::vortex::mesh::ActorLineage;
using zigzag::vortex::mesh::ActorMessage;
using zigzag::vortex::mesh::ActorPid;
using zigzag::vortex::mesh::MeshActorRuntime;

// MeshActorRuntime::spawn's output ceiling for a grant.
constexpr std::uint64_t kMaxGrantOutputBytes = 32'768;

// The deadline sweep keys contexts by pid; MeshActorRuntime::pidKey is
// private, so the runner renders its own (the four fields are the
// identity, never a member index).
std::string pidKey(const ActorPid &pid) {
  return pid.node + ':' + pid.cursor + ':' + std::to_string(pid.epoch) + ':' +
         std::to_string(pid.spawnSequence);
}

// Why the runtime declined, in words a run's caller can act on.
std::string_view actorErrorText(ActorError error) {
  switch (error) {
  case ActorError::NotAuthorized:
    return "not authorized";
  case ActorError::InvalidMessage:
    return "invalid message";
  case ActorError::UnknownProcess:
    return "unknown process";
  case ActorError::WrongEpoch:
    return "wrong epoch";
  case ActorError::MailboxFull:
    return "mailbox full";
  case ActorError::ResourceLimit:
    return "over the cell or instruction budget";
  case ActorError::DuplicateMismatch:
    return "duplicate mismatch";
  case ActorError::NotImmutable:
    return "program is not immutable";
  case ActorError::ExecutionFailed:
    return "execution failed";
  case ActorError::TransportUnavailable:
    return "transport unavailable";
  case ActorError::NotQuiescent:
    return "not quiescent";
  case ActorError::Refused:
    return "refused";
  case ActorError::StaleRequest:
    return "stale request";
  case ActorError::ProgramPending:
    return "program pending";
  }
  return "unknown error";
}

std::vector<LocalRunError> diagnostics(const std::vector<Diagnostic> &found) {
  std::vector<LocalRunError> errors;
  for (const auto &diagnostic : found)
    errors.push_back(
        {.detail = formatDiagnostic(diagnostic), .diagnostic = true});
  return errors;
}

std::unexpected<std::vector<LocalRunError>> refused(std::string detail) {
  return std::unexpected(std::vector<LocalRunError>{
      {.detail = std::move(detail), .diagnostic = false}});
}

/// A module context over an actor's lineage, alive as long as the actor's
/// worker is: what lets the actor's code call into the modules it imports.
struct ActorModuleContext {
  zigzag::vortex::abi::ContextBase base;
  std::unique_ptr<zigzag::vortex::abi::Context> context;
};

std::shared_ptr<WorkerContext>
moduleContext(zigzag::vortex::abi::Runtime &runtime,
              const LocalRunOptions &options, const zigzag::Manifold *base,
              const xanadu::SpanReader *reader) {
  auto held  = std::make_shared<ActorModuleContext>();
  held->base = {.manifold = base, .reader = reader, .setup = options.vmSetup};
  auto made  = runtime.createContext({.base            = &held->base,
                                      .grantToPlainRun = options.imports.grant,
                                      .hostUsesArena   = true});
  if (!made) return nullptr;
  held->context = std::move(*made);
  auto &worker  = zigzag::vortex::abi::workerOf(*held->context);
  if (!options.imports.provide(worker.vm)) return nullptr;
  return {held, &worker};
}

/// What the modules a turn calls ask of the host (HostRequest): the text they
/// write is held until the turn finishes, and there is no input to read, since
/// an agent waits for a percept, not for a line. The console outlives its turn
/// in no VM: the services go with it.
struct TurnConsole {
  std::string written;
  std::string refused;

  TurnConsole(zigzag::vortex::VortexVM &vm, const bool writes) : vm_(vm) {
    using zigzag::vortex::HostAnswer;
    using zigzag::vortex::HostRequest;
    if (writes)
      std::ignore =
          vm.setHostService(std::string{zigzag::vortex::kOutputService},
                            [this](const HostRequest &request) -> HostAnswer {
                              written += zigzag::vortex::hostText(request);
                              return std::nullopt;
                            });
    for (const auto service : kReading)
      std::ignore = vm.setHostService(
          std::string{service}, [this](const HostRequest &) -> HostAnswer {
            refused = "a module it called reads input, which an agent's turn "
                      "does not have";
            return std::unexpected(refused);
          });
  }
  TurnConsole(const TurnConsole &)            = delete;
  TurnConsole &operator=(const TurnConsole &) = delete;
  ~TurnConsole() {
    std::ignore =
        vm_.setHostService(std::string{zigzag::vortex::kOutputService}, {});
    for (const auto service : kReading)
      std::ignore = vm_.setHostService(std::string{service}, {});
  }

private:
  static constexpr std::array kReading{zigzag::vortex::kInputService,
                                       zigzag::vortex::kInputEndService};
  zigzag::vortex::VortexVM &vm_;
};

/// Makes the modules at @p imports ready for a turn, which is a plain run that
/// may call into them, before it and outside its marks; why one may not be
/// called, if so.
std::optional<std::string>
prepareImports(zigzag::vortex::WorkerContext &context,
               const std::vector<std::string> &imports) {
  for (const auto &import : imports)
    if (const auto module =
            zigzag::vortex::abi::findModuleByPath(context.core, import))
      if (auto refused = context.vm.preparePlainImage(*module)) return refused;
  return std::nullopt;
}

/// A compiled program, and the context that holds its cells: the one of the
/// compiler written in VAgent, or one that C++ compiled it in.
struct Compiled {
  std::unique_ptr<SelfCompiler> self;
  std::unique_ptr<WorkerContext> scratch;
  LoweredImage image;

  [[nodiscard]] zigzag::vortex::VortexCore &core() const {
    return self ? self->context().core : scratch->core;
  }
};

/// Compiles @p source with the compiler written in VAgent; why it has no code,
/// if so.
std::expected<Compiled, std::string>
compileInVagent(const std::string_view source, const LocalRunOptions &options) {
  auto self = std::make_unique<SelfCompiler>();
  if (options.imports.provide)
    if (auto provided = options.imports.provide(self->context().vm); !provided)
      return std::unexpected(provided.error());
  auto image = self->compile(source);
  if (!image) return std::unexpected(image.error().front());
  if (image->agents.empty())
    return std::unexpected("the program declares no agent");
  return Compiled{
      .self = std::move(self), .scratch = nullptr, .image = *std::move(image)};
}

/// Compiles @p source with the compiler written in C++, over the dimensions
/// that @p lineage has filed.
std::expected<Compiled, std::vector<LocalRunError>>
compileOver(const xanadu::Store &lineage, const DimensionFiling &filed,
            const std::string_view source, const LocalRunOptions &options) {
  Compiled out;
  out.scratch   = std::make_unique<WorkerContext>(&filed.fold, &lineage);
  auto &context = *out.scratch;
  if (options.compileSetup) options.compileSetup(context);
  const bool importing = static_cast<bool>(options.imports.provide);
  if (importing)
    if (auto provided = options.imports.provide(context.vm); !provided)
      return refused(provided.error());
  // compileArtifacts, not plain compile, because a code"..." literal inside a
  // body emits through the expansion's fragment table, and runFile lowers what
  // check only reads.
  const auto resolver = moduleImports(context.vm);
  auto artifacts =
      compileArtifacts(source, {}, importing ? &resolver : nullptr);
  if (!artifacts) return std::unexpected(diagnostics(artifacts.error()));
  if (std::ranges::none_of(
          artifacts->program.declarations,
          [](const Decl &decl) { return decl.kind == DeclKind::Agent; }))
    return refused("the program declares no agent to run; another program can "
                   "import what it declares");
  auto image = lowerProgram(artifacts->program, context.core, context.vm, {},
                            &artifacts->expansion, &artifacts->fragmentInfo);
  if (!image) return std::unexpected(diagnostics(image.error()));
  // A body the compiler cannot lower does nothing when it runs, which would
  // read as an answer.
  if (!image->unlowered.empty()) {
    std::vector<Diagnostic> found;
    for (const auto &gap : image->unlowered) {
      found.push_back(gap.why);
      found.back().detail = "cannot be run yet: " + gap.why.detail;
    }
    return std::unexpected(diagnostics(found));
  }
  out.image = *std::move(image);
  return out;
}

/// The names of the dimensions @p core made itself, but for those the engine
/// keeps for its own cells, which no program can name.
std::vector<std::string>
unfiledDimensions(const zigzag::vortex::VortexCore &core) {
  std::vector<std::string> out;
  for (const auto dim : zigzag::vortex::abi::dimensionRank(core)) {
    if (!zigzag::isEphemeral(dim)) continue;
    auto name = core.arena().textOf(dim);
    if (!name.starts_with("d.vortex.") &&
        name != zigzag::runtimeObjectClaimDimensionName)
      out.push_back(std::move(name));
  }
  return out;
}

} // namespace

std::expected<LocalRun, std::vector<LocalRunError>>
runLocally(std::string_view source, const LocalRunOptions &options) {
  // mint/file → fold → pin/inject → first-resolution: the module that the
  // program is compiled to is finished, published and instantiated in an ABI
  // context over the filed vocabulary (module ABI §11.3), so that dimension
  // names resolve to filed cells; the image's agent is registered there and
  // the context's image promotes into the lineage.
  xanadu::Store lineage;
  zigzag::ArenaManifold stage;
  auto filed = fileDimensionVocabulary(lineage, stage, {});
  if (!filed) return refused(filed.error());
  // A dimension only the program or a module it imports names is no filed cell
  // yet, and the name would find another cell once the program runs: a step
  // written `d.b` would not see what a value called "d.b" linked. The names
  // are known once it is compiled, and are filed then.
  const auto fileNames = [&](const zigzag::vortex::VortexCore &core)
      -> std::expected<bool, std::string> {
    const auto names = unfiledDimensions(core);
    if (names.empty()) return false;
    const std::vector<std::string_view> views(names.begin(), names.end());
    auto more = fileDimensionNames(lineage, filed->head, views);
    if (!more) return std::unexpected(more.error());
    filed = std::move(more);
    return true;
  };
  Compiled compiled;
  if (auto made = compileInVagent(source, options)) {
    if (const auto names = fileNames(made->core()); !names)
      return refused(names.error());
    compiled = *std::move(made);
  } else {
    // What the stages do not take yet, and what is wrong with a program that
    // neither takes, comes from the compiler written in C++. It compiles over
    // the names that it is given, so once more when there are new ones.
    auto over = compileOver(lineage, *filed, source, options);
    if (!over) return std::unexpected(std::move(over.error()));
    const auto names = fileNames(over->core());
    if (!names) return refused(names.error());
    if (*names) {
      over = compileOver(lineage, *filed, source, options);
      if (!over) return std::unexpected(std::move(over.error()));
    }
    compiled = *std::move(over);
  }
  const auto &image    = compiled.image;
  const bool importing = static_cast<bool>(options.imports.provide);
  const auto &vmSetup  = options.vmSetup;
  auto loaded = loadAgentImage(&filed->fold, &lineage, compiled.core(), image,
                               vmSetup, options.imports);
  if (!loaded) return refused(loaded.error());
  auto &host     = *loaded;
  auto &arena    = host.vm->core().arena();
  auto &hostCore = host.vm->core();
  auto seeded    = seedProgramImage(lineage, arena, hostCore.home());
  if (!seeded) return refused(seeded.error());
  auto fold = std::make_unique<zigzag::Manifold>(
      lineage.rebuildManifold(seeded->version));

  // A single-node runtime with a deterministic all-zero owner: everything
  // the runner signs (spawn, loopback deliveries) carries the same
  // fingerprint, which is what receive()'s owner check demands.
  const std::string node{"vagent-local"};
  // An actor may be handed any sealed program, VQL contracts included; the
  // runtime itself names no frontend (module ABI §7.9).
  zigzag::vortex::mesh::ActorOptions actorOptions{.vmSetup = vmSetup};
  actorOptions.readyPerMessage = options.readyPerMessage;
  if (importing)
    actorOptions.makeContext = [&host,
                                &options](const zigzag::Manifold *base,
                                          const xanadu::SpanReader *reader) {
      return moduleContext(*host.runtime, options, base, reader);
    };
  MeshActorRuntime runtime{node, 1, actorOptions};
  // The adapter reads its `vagent.*` rows through the executor's setting
  // channel; the runner's channel is the effective limits.
  VagentAdapter adapter{VagentExecutor{
      [&options](const std::string_view key) -> std::optional<std::int64_t> {
        return options.setting ? options.setting(key) : std::nullopt;
      }}};
  const Fingerprint identity{};
  const ActorPid client{node, "runner", 1, 1};

  // The runner is the bridge between the runtime's hooks and the adapter:
  // contexts seen in executor turns feed the deadline sweep, spawn-request
  // outcomes queue until the requester's next turn can drain them.
  std::map<std::string, std::pair<ActorPid, WorkerContext *>> actors;
  // A struct rather than a std::pair: libc++ looks for == on the map's and
  // vector's iterators in the classes their template arguments name, and a
  // std::expected among them brings in an operator== whose constraint
  // recurses and stops the build.
  struct SpawnOutcome {
    ActorMessage request;
    std::expected<ActorPid, ActorError> result;
  };
  std::map<std::string, std::vector<SpawnOutcome>> outcomes;

  runtime.setAuthorizer([&options](const Fingerprint &,
                                   const ActorMessage &request)
                            -> std::expected<ActorGrant, ActorError> {
    ActorGrant grant;
    grant.programRef      = request.programRef;
    grant.baseRef         = "local-lineage";
    grant.maxInstructions = options.maxInstructions;
    // The runtime refuses a grant over its own ceilings — a 32 KiB output
    // bound and a 32-bit cell count — so a larger request is held to them.
    grant.maxCells = static_cast<std::uint32_t>(std::min<std::uint64_t>(
        options.maxCells, std::numeric_limits<std::uint32_t>::max()));
    grant.maxOutputBytes =
        std::min<std::uint64_t>(options.maxOutputBytes, kMaxGrantOutputBytes);
    grant.maxSolutions    = options.maxSolutions;
    grant.maxMailboxBytes = 1u << 20;
    grant.expiresAt = std::chrono::system_clock::now() + std::chrono::hours{1};
    grant.immutable = true;
    return grant;
  });
  std::set<std::string, std::less<>> told;
  runtime.setExecutor(
      [&](const ActorExecution &exec,
          WorkerContext &ctx) -> std::expected<std::string, ActorError> {
        actors[pidKey(exec.pid)] = {exec.pid, &ctx};
        if (auto pending = outcomes.find(pidKey(exec.pid));
            pending != outcomes.end()) {
          for (const auto &[request, result] : pending->second)
            adapter.spawnOutcome(ctx, request, result);
          outcomes.erase(pending);
        }
        if (importing)
          if (const auto refused = prepareImports(ctx, image.imports)) {
            if (options.turnFailed) options.turnFailed(*refused);
            return std::unexpected(ActorError::ExecutionFailed);
          }
        TurnConsole console(ctx.vm, static_cast<bool>(options.output));
        std::string thrown;
        auto result = [&]() -> std::expected<std::string, ActorError> {
          // The runtime would drop what the exception says.
          try {
            return adapter(exec, ctx);
          } catch (const std::exception &error) {
            thrown = error.what();
            return std::unexpected(ActorError::ExecutionFailed);
          }
        }();
        const auto &turn = adapter.executor();
        if (!result && options.turnFailed)
          options.turnFailed(!console.refused.empty() ? console.refused
                             : !thrown.empty()        ? thrown
                                                      : turn.fault());
        if (options.bodyFailed)
          for (const auto &note : turn.notes())
            if (told.insert(note).second) options.bodyFailed(note);
        if (result && !console.written.empty()) options.output(console.written);
        return result;
      });
  runtime.setGenesisHook(
      [&](const ActorGenesis &genesis,
          WorkerContext &ctx) -> std::expected<void, ActorError> {
        if (options.contextSetup) options.contextSetup(ctx);
        if (const auto outcome = adapter.genesis(genesis, ctx); !outcome)
          return outcome;
        // The host's sends land once the member exists: each stages a
        // fielded percept on +d.pending, which the pump's pendingWork
        // sweep turns into a dispatch on a later turn. Only the root
        // incarnation earns them — a spawned child's genesis carries the
        // asking member's source, not the synthetic client's.
        if (const auto member = adapter.memberForPid(ctx, genesis.pid);
            member && genesis.request && genesis.request->source &&
            *genesis.request->source == client)
          for (std::size_t i = 0; i < options.sends.size(); ++i)
            adapter.sendPercept(ctx, *member, options.sends[i].name,
                                options.sends[i].fields,
                                std::format("runner-send-{}", i));
        return {};
      });
  // Member-addressed sends ride the same runtime.send the spawn arm
  // uses — on a single node the sender loopback below turns them
  // into real mailbox deliveries, so Moved/stop/fielded percepts
  // exercise the full wire path.
  adapter.setSendSender([&runtime](WorkerContext &, const ActorMessage &message)
                            -> std::expected<void, ActorError> {
    if (!message.target) return std::unexpected(ActorError::InvalidMessage);
    return runtime.send(message.target->node, message);
  });
  runtime.setSpawnResultHook(
      [&outcomes](const ActorMessage &request,
                  const std::expected<ActorPid, ActorError> &result) {
        if (request.source)
          outcomes[pidKey(*request.source)].push_back({request, result});
      });
  runtime.setSender(
      [&](std::string_view destination, const ActorMessage &message) -> bool {
        if (destination != node) return false;
        return runtime
            .receive(identity, message, std::chrono::steady_clock::now(),
                     std::chrono::system_clock::now())
            .has_value();
      });
  runtime.trustNode(node, identity);

  const auto wallNow = std::chrono::system_clock::now();
  ActorMessage spawnRequest;
  spawnRequest.type      = MessageType::ActorSpawn;
  spawnRequest.requestId = "spawn-1";
  spawnRequest.source    = client;
  // The root ModuleId pins the closure (module ABI §6.10); the runtime only
  // compares it.
  spawnRequest.programRef    = zigzag::vortex::abi::moduleProgramRef(host.id);
  spawnRequest.hashcashStamp = "local";
  spawnRequest.capability    = "local";
  auto pid                   = runtime.spawn(identity, spawnRequest, wallNow,
                                             ActorLineage{fold.get(), &lineage});
  if (!pid)
    return refused(
        std::format("spawn failed ({})", actorErrorText(pid.error())));

  // §5.1's remote spawn: a staged `spawn` entry becomes a real
  // ActorSpawn — the requesting member's pid as source, the same
  // programRef/capability the runner itself was granted (one agent
  // declaration per program means every spawn lowers this image).
  // The direct spawn call, not a loopback send: the child gets the
  // lineage fold as its base — a real incarnation in the same
  // runtime, executor turns and all — where receive() could only
  // hand it an empty arena. The grant resolves synchronously into
  // the member's `pid` record through spawnOutcome, the same path
  // an ActorSpawnAck would take.
  adapter.setSpawnSender(
      [&](WorkerContext &ctx, zigzag::CellRef /*member*/,
          std::string_view requestId) -> std::expected<void, ActorError> {
        const auto directory = adapter.members(ctx);
        if (directory.empty())
          return std::unexpected(ActorError::InvalidMessage);
        const auto self = adapter.memberPid(ctx, directory.front());
        if (!self) return std::unexpected(ActorError::InvalidMessage);
        ActorMessage request;
        request.type          = MessageType::ActorSpawn;
        request.requestId     = std::string{requestId};
        request.source        = *self;
        request.programRef    = spawnRequest.programRef;
        request.hashcashStamp = "local";
        request.capability    = "local";
        auto result           = runtime.spawn(identity, request, wallNow,
                                              ActorLineage{fold.get(), &lineage});
        if (!result) return std::unexpected(result.error());
        adapter.spawnOutcome(ctx, request, result);
        return {};
      });

  // `on Initialize` runs on the first exec turn whatever it carries, so a
  // P4 wake is the honest boot — no percept needs to be fabricated.
  if (!runtime.wake(*pid))
    return refused("could not queue the actor's first turn");

  // Quiescence is a mailbox scan that finds nothing — except the two
  // backlogs only the adapter can see: parked deadlines, whose clock
  // advances through P4 wakes, and drained percepts waiting in the
  // member's own +d.pending/+d.inbox ranks.
  LocalRun run;
  for (;;) {
    auto pumped = runtime.pumpOne(wallNow);
    if (!pumped) return refused("turn failed");
    if (*pumped) {
      if (++run.turns >= options.maxTurns)
        return refused(
            std::format("did not quiesce within {} turns", options.maxTurns));
      continue;
    }
    bool woke = false;
    for (const auto &[key, actor] : actors) {
      auto member = adapter.memberForPid(*actor.second, actor.first);
      if (!member) continue;
      if (adapter.nextDeadline(*actor.second, *member) ||
          adapter.pendingWork(*actor.second, *member)) {
        if (auto woken = runtime.wake(actor.first); !woken) continue;
        woke = true;
      }
    }
    if (!woke) break;
  }

  if (auto it = actors.find(pidKey(*pid)); it != actors.end())
    if (const auto member = adapter.memberForPid(*it->second.second, *pid)) {
      auto &arena     = it->second.second->arena;
      auto &core      = it->second.second->core;
      const auto seen = core.findOrMintDimension("d.seen");
      for (const auto event : zigzag::rankAfter(arena, *member, seen))
        run.seen.emplace_back(arena.textOf(event));
      // A program `var` is a keyed record on the member whose +d.values
      // holder carries the d.var-slot mark; the key rank is shared with
      // the executor's own records (pid, lineage shape, counters), so the
      // mark is what says a record is program state. A record belongs to
      // this agent only while its +d.owner reference names it.
      const auto of   = core.findOrMintDimension("d.owner");
      const auto slot = core.findOrMintDimension(kVarSlotDimName);
      for (const auto rec :
           zigzag::rankAfter(arena, *member, recordKeyDim(core))) {
        const auto key = arena.textOf(rec);
        if (key.empty() || key[0] == '$') continue;
        if (const auto scope = arena.linked(rec, of))
          if (arena.handleTarget(*scope) != std::optional{*member}) continue;
        const auto holder = arena.linked(rec, core.dims().values);
        if (!holder || !arena.linked(*holder, slot)) continue;
        const auto value = core.render(*holder);
        LocalVar var{.key = std::string{key}, .value = std::nullopt};
        // An empty holder reads Absent: the key with no value.
        if (value && !std::holds_alternative<zigzag::vortex::Absent>(*value))
          var.value = *value;
        run.vars.push_back(std::move(var));
      }
    }
  if (auto unloaded = unloadAgentImage(host); !unloaded)
    return refused(unloaded.error());
  return run;
}

} // namespace xanadu::vagent
