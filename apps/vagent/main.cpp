#include <cctype>
#include <chrono>
#include <expected>
#include <format>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "common/xanadu/program_limits.hpp"
#include "common/xanadu/store.hpp"
#include "common/xanadu/vagent/adapter.hpp"
#include "common/xanadu/vagent/decls.hpp"
#include "common/xanadu/vagent/frontend.hpp"
#include "common/xanadu/vagent/lineage.hpp"
#include "common/xanadu/vagent/module.hpp"
#include "common/xanadu/vagent/percept_codec.hpp"
#include "common/xanadu/vagent/token.hpp"
#include "common/xanadu/vortex/mesh_actor.hpp"
#include "common/xanadu/vortex/module_abi.hpp"
#include "common/xanadu/vql/contract_executor.hpp"
#include "common/xanadu/zigzag/cell_views.hpp"

namespace {

using xanadu::identity::Fingerprint;
using xanadu::identity::MessageType;
using xanadu::vagent::VagentAdapter;
using zigzag::vortex::WorkerContext;
using zigzag::vortex::mesh::ActorError;
using zigzag::vortex::mesh::ActorExecution;
using zigzag::vortex::mesh::ActorGenesis;
using zigzag::vortex::mesh::ActorGrant;
using zigzag::vortex::mesh::ActorLineage;
using zigzag::vortex::mesh::ActorMessage;
using zigzag::vortex::mesh::ActorPid;
using zigzag::vortex::mesh::MeshActorRuntime;

void usage(std::ostream &out) {
  out << "Usage: vagent [LIMIT-OPTIONS] check FILE...\n"
         "       vagent [LIMIT-OPTIONS] run FILE [--send 'EVENT{f: v, "
         "...}']...\n"
         "       vagent [LIMIT-OPTIONS] --show-limits\n"
         "       vagent --help\n"
         "       vagent --version\n\n"
         "LIMIT-OPTIONS: --settings DIR reads the limits from that settings\n"
         "store instead of the author's system://settings; --no-settings runs\n"
         "on the compiled-in limits; --limit KEY=VALUE (repeatable) overrides\n"
         "one row; --show-limits prints every limit with its source.\n\n"
         "check validates each source unit without running it. run seeds a\n"
         "local lineage, spawns the program's agent on a single-node\n"
         "MeshActorRuntime, wakes it once so the Initialize handler runs,\n"
         "and pumps turns until the actor goes quiescent. Remote sends\n"
         "and spawn/stop requests dispatch through the runtime, so a\n"
         "spawned child runs on the same node as a real second\n"
         "incarnation. Each --send delivers one fielded percept (ints,\n"
         "floats, bools, \"strings\") after genesis; a --send attaches to\n"
         "the FILE it follows.\n";
}

bool readSource(std::string_view path, std::string &source) {
  if (path == "-") {
    source.assign(std::istreambuf_iterator<char>(std::cin), {});
    if (std::cin.bad()) {
      std::cerr << "vagent: cannot read standard input\n";
      return false;
    }
    return true;
  }
  std::ifstream input{std::string(path)};
  if (!input) {
    std::cerr << path << ": cannot open source file\n";
    return false;
  }
  source.assign(std::istreambuf_iterator<char>(input), {});
  if (input.bad()) {
    std::cerr << path << ": cannot read source file\n";
    return false;
  }
  return true;
}

bool checkFile(std::string_view path) {
  std::string source;
  if (!readSource(path, source)) return false;

  // The staged frontend pipeline — parse → resolve → expand → check — owns
  // invocation order; expand is the seam later phases fill.
  auto program = xanadu::vagent::compile(source);
  if (!program) {
    for (const auto &diagnostic : program.error()) {
      std::cerr << path << ':' << xanadu::vagent::formatDiagnostic(diagnostic)
                << '\n';
    }
    return false;
  }
  std::cout << path << ": checked\n";
  return true;
}

// One `Name{f: v, ...}` percept the host stages after genesis — the
// fielded send the bare ActorSend `value` string cannot carry.
using SendSpec = xanadu::vagent::PerceptSpec;
using xanadu::vagent::parsePercept;

// The deadline sweep keys contexts by pid; MeshActorRuntime::pidKey is
// private, so the runner renders its own (the four fields are the
// identity, never a member index).
std::string pidKey(const ActorPid &pid) {
  return pid.node + ':' + pid.cursor + ':' + std::to_string(pid.epoch) + ':' +
         std::to_string(pid.spawnSequence);
}

/// The VM setup of every context the runner builds: the effective limits,
/// then the VQL contract executor a program may need.
std::vector<zigzag::vortex::abi::ProvidedService>
setUpVm(const xanadu::EngineLimits &limits, zigzag::vortex::VortexVM &vm) {
  limits.apply(vm);
  return xanadu::vql::installContractExecutor(vm);
}

bool runFile(std::string_view path, const std::vector<SendSpec> &sends,
             const xanadu::EngineLimits &limits,
             const std::vector<std::string> &scriptArgs) {
  std::string source;
  if (!readSource(path, source)) return false;

  // compileArtifacts — not plain compile — because a code"…" literal
  // inside a body emits through the expansion's fragment table, and
  // runFile lowers what check only reads.
  auto artifacts = xanadu::vagent::compileArtifacts(source);
  if (!artifacts) {
    for (const auto &diagnostic : artifacts.error()) {
      std::cerr << path << ':' << xanadu::vagent::formatDiagnostic(diagnostic)
                << '\n';
    }
    return false;
  }

  // mint/file → fold → pin/inject → first-resolution: the program lowers
  // into a scratch context over the filed vocabulary so dimension names
  // resolve to filed cells. The module it builds is finished, published and
  // instantiated in an ABI context over the same fold (module ABI §11.3);
  // the image's agent is registered there and the context's image promotes
  // into the lineage.
  xanadu::Store lineage;
  zigzag::ArenaManifold stage;
  auto filed = xanadu::vagent::fileDimensionVocabulary(lineage, stage, {});
  if (!filed) {
    std::cerr << path << ": " << filed.error() << '\n';
    return false;
  }
  WorkerContext compile{&filed->fold, &lineage};
  compile.stdlib.setArgs(scriptArgs);
  limits.apply(compile);
  const auto vmSetup = [&limits](zigzag::vortex::VortexVM &vm) {
    return setUpVm(limits, vm);
  };
  auto image = xanadu::vagent::lowerProgram(
      artifacts->program, compile.core, compile.vm, {}, &artifacts->expansion,
      &artifacts->fragmentInfo);
  if (!image) {
    for (const auto &diagnostic : image.error()) {
      std::cerr << path << ':' << xanadu::vagent::formatDiagnostic(diagnostic)
                << '\n';
    }
    return false;
  }
  // A checked program can still lower with defs or vars stubbed — their
  // types or forms are outside the lowering subset — and a stub runs as a
  // silent no-op, so say so before the program starts.
  for (const auto &name : image->stubbed)
    std::cerr << path << ": warning: '" << name
              << "' lowered as a stub and will not run as written\n";
  auto loaded = xanadu::vagent::loadAgentImage(
      &filed->fold, &lineage, compile.core, *image, vmSetup);
  if (!loaded) {
    std::cerr << path << ": " << loaded.error() << '\n';
    return false;
  }
  auto &host     = *loaded;
  auto &arena    = host.vm->core().arena();
  auto &hostCore = host.vm->core();
  auto seeded =
      xanadu::vagent::seedProgramImage(lineage, arena, hostCore.home());
  if (!seeded) {
    std::cerr << path << ": " << seeded.error() << '\n';
    return false;
  }
  auto fold = std::make_unique<zigzag::Manifold>(
      lineage.rebuildManifold(seeded->version));

  // A single-node runtime with a deterministic all-zero owner: everything
  // the runner signs (spawn, loopback deliveries) carries the same
  // fingerprint, which is what receive()'s owner check demands.
  const std::string node{"vagent-local"};
  // An actor may be handed any sealed program, VQL contracts included; the
  // runtime itself names no frontend (module ABI §7.9).
  MeshActorRuntime runtime{node, 1, {.vmSetup = vmSetup}};
  // The adapter reads its `vagent.*` rows through the executor's setting
  // channel; the runner's channel is the effective limits.
  VagentAdapter adapter{xanadu::vagent::VagentExecutor{
      [&limits](const std::string_view key) { return limits.value(key); }}};
  const Fingerprint identity{};
  const ActorPid client{node, "runner", 1, 1};

  // The runner is the bridge between the runtime's hooks and the adapter:
  // contexts seen in executor turns feed the deadline sweep, spawn-request
  // outcomes queue until the requester's next turn can drain them.
  std::map<std::string, std::pair<ActorPid, WorkerContext *>> actors;
  std::map<
      std::string,
      std::vector<std::pair<ActorMessage, std::expected<ActorPid, ActorError>>>>
      outcomes;

  runtime.setAuthorizer([](const Fingerprint &, const ActorMessage &request)
                            -> std::expected<ActorGrant, ActorError> {
    ActorGrant grant;
    grant.programRef      = request.programRef;
    grant.baseRef         = "local-lineage";
    grant.maxInstructions = 1'000'000;
    grant.maxCells        = 1'000'000;
    grant.maxOutputBytes  = 32'768;
    grant.maxSolutions    = 64;
    grant.maxMailboxBytes = 1u << 20;
    grant.expiresAt = std::chrono::system_clock::now() + std::chrono::hours{1};
    grant.immutable = true;
    return grant;
  });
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
        auto result = adapter(exec, ctx);
        if (!result) std::cerr << path << ": turn failed (actor down)\n";
        return result;
      });
  runtime.setGenesisHook(
      [&](const ActorGenesis &genesis,
          WorkerContext &ctx) -> std::expected<void, ActorError> {
        ctx.stdlib.setArgs(scriptArgs);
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
          for (std::size_t i = 0; i < sends.size(); ++i)
            adapter.sendPercept(ctx, *member, sends[i].name, sends[i].fields,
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
          outcomes[pidKey(*request.source)].emplace_back(request, result);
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
  if (!pid) {
    std::cerr << path << ": spawn failed\n";
    return false;
  }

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
  if (!runtime.wake(*pid)) {
    std::cerr << path << ": could not queue the actor's first turn\n";
    return false;
  }

  // Quiescence is a mailbox scan that finds nothing — except the two
  // backlogs only the adapter can see: parked deadlines, whose clock
  // advances through P4 wakes, and drained percepts waiting in the
  // member's own +d.pending/+d.inbox ranks.
  constexpr std::size_t maxTurns = 100'000;
  std::size_t turns              = 0;
  for (;;) {
    auto pumped = runtime.pumpOne(wallNow);
    if (!pumped) {
      std::cerr << path << ": turn failed\n";
      return false;
    }
    if (*pumped) {
      if (++turns >= maxTurns) {
        std::cerr << path << ": did not quiesce within " << maxTurns
                  << " turns\n";
        return false;
      }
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
        std::cout << path << ": saw " << arena.textOf(event) << '\n';
      // The member's +d.vars is a shared rank — a record belongs to
      // this agent only while its +d.owner reference names it. `$` keys
      // are executor internals ($turn/$stats), not program state.
      const auto of = core.findOrMintDimension("d.owner");
      for (const auto rec :
           zigzag::rankAfter(arena, *member, core.dims().vars)) {
        const auto key = arena.textOf(rec);
        if (key.empty() || key[0] == '$') continue;
        if (const auto scope = arena.linked(rec, of))
          if (arena.handleTarget(*scope) != std::optional{*member}) continue;
        const auto value = arena.linked(rec, core.dims().values);
        std::cout << path << ": var " << key << " = ";
        if (!value) {
          std::cout << "(unset)\n";
        } else if (const auto b = arena.asBool(*value)) {
          std::cout << (*b ? "true" : "false") << '\n';
        } else if (const auto n = arena.asInt64(*value)) {
          std::cout << *n << '\n';
        } else if (const auto d = arena.asDouble(*value)) {
          std::cout << *d << '\n';
        } else {
          std::cout << '"' << arena.textOf(*value) << "\"\n";
        }
      }
    }
  std::cout << path << ": ran " << turns << " turns\n";
  if (auto unloaded = xanadu::vagent::unloadAgentImage(host); !unloaded) {
    std::cerr << path << ": " << unloaded.error() << '\n';
    return false;
  }
  return true;
}

} // namespace

// NOLINTNEXTLINE(bugprone-exception-escape)
int main(int argc, char *argv[]) {
  if (argc == 2 && std::string_view(argv[1]) == "--help") {
    usage(std::cout);
    return 0;
  }
  if (argc == 2 && std::string_view(argv[1]) == "--version") {
    std::cout << "vagent 0.2.0 (local runner)\n";
    return 0;
  }
  std::vector<std::string> args(argv + 1, argv + argc);
  const auto taken = xanadu::takeLimitOptions(args);
  if (!taken) {
    std::cerr << "vagent: " << taken.error() << '\n';
    return xanadu::kLimitsRefusedExit;
  }
  // `--show-limits` stands alone; every other run names a command.
  if (!taken->showLimits && args.size() < 2) {
    usage(std::cerr);
    return 2;
  }
  auto started = xanadu::startLimits("vagent", *taken, std::cout, std::cerr);
  if (started.exitCode) return *started.exitCode;
  const auto &limits = started.limits->get();
  if (args.empty() || (args.front() != "check" && args.front() != "run")) {
    usage(std::cerr);
    return 2;
  }
  const bool run = args.front() == "run";
  // A --send binds to the FILE before it: the arg walk groups each
  // file with the sends that trail it, then runs the pairs in order.
  std::vector<std::pair<std::string, std::vector<SendSpec>>> units;
  std::vector<std::string> scriptArgs;
  try {
    for (std::size_t index = 1; index < args.size(); ++index) {
      const std::string_view arg{args[index]};
      if (arg == "--") {
        scriptArgs.insert(scriptArgs.end(), args.begin() + index + 1,
                          args.end());
        break;
      }
      if (arg == "--send") {
        if (!run || units.empty() || index + 1 >= args.size()) {
          usage(std::cerr);
          return 2;
        }
        const auto spec = parsePercept(args[++index]);
        if (!spec) {
          std::cerr << "vagent: malformed --send '" << args[index]
                    << "' — expected EVENT{f: v, ...}\n";
          return 2;
        }
        units.back().second.push_back(*spec);
        continue;
      }
      if (run && !units.empty() && !arg.starts_with("--")) {
        scriptArgs.emplace_back(arg);
        continue;
      }
      units.emplace_back(std::string{arg}, std::vector<SendSpec>{});
    }
    bool valid = true;
    for (const auto &[file, sends] : units)
      valid =
          (run ? runFile(file, sends, limits, scriptArgs) : checkFile(file)) &&
          valid;
    return valid ? 0 : 1;
  } catch (const std::exception &error) {
    std::cerr << "vagent: " << error.what() << '\n';
    return 1;
  }
}
