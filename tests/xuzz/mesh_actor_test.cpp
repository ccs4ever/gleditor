#include <gtest/gtest.h>

#include "common/xanadu/limits.hpp"
#include "common/xanadu/store.hpp"
#include "common/xanadu/vortex/checkpoint_ceremony.hpp"
#include "common/xanadu/vortex/mesh_actor.hpp"
#include "common/xanadu/vql/contract_executor.hpp"

#include <algorithm>
#include <set>

namespace zigzag::vortex::mesh {
namespace {
using xanadu::identity::Fingerprint;
using xanadu::identity::MessageType;
using namespace std::chrono_literals;

const auto wall = std::chrono::system_clock::time_point(1000s);

ActorMessage spawnRequest(std::string requestId = "spawn-1") {
  ActorMessage request;
  request.type          = MessageType::ActorSpawn;
  request.requestId     = std::move(requestId);
  request.source        = ActorPid{"requester", "client", 1, 1};
  request.programRef    = "sha256:immutable-program";
  request.hashcashStamp = "verified-by-authorizer";
  request.capability    = "signed-grant";
  return request;
}

ActorGrant grantFor(const ActorMessage &request) {
  return {.programRef      = request.programRef,
          .baseRef         = "sha256:immutable-base",
          .maxInstructions = 100000,
          .maxCells        = 10000,
          .maxLiveCells    = 0,
          .maxOutputBytes  = 32768,
          .maxSolutions    = 100,
          .maxMailboxBytes = 65536,
          .expiresAt       = wall + 100s,
          .immutable       = true};
}

void authorize(MeshActorRuntime &runtime, const Fingerprint &identity) {
  runtime.trustNode("requester", identity);
  runtime.setAuthorizer(
      [](const Fingerprint &,
         const ActorMessage &request) -> std::expected<ActorGrant, ActorError> {
        if (request.capability != "signed-grant") {
          return std::unexpected(ActorError::NotAuthorized);
        }
        return grantFor(request);
      });
  runtime.setExecutor(
      [](const ActorExecution &execution,
         WorkerContext &) -> std::expected<std::string, ActorError> {
        return "result:" + execution.message->value;
      });
}

ActorMessage sendTo(const ActorPid &pid, std::string request = "message-1") {
  ActorMessage message;
  message.type      = MessageType::ActorSend;
  message.requestId = std::move(request);
  message.source    = ActorPid{"requester", "client", 1, 1};
  message.target    = pid;
  message.value     = "input";
  return message;
}

TEST(MeshActorTest,
     SpawnIsDefaultRefuseAndRequiresVerifiedNodeCapabilityAndBudget) {
  MeshActorRuntime runtime("worker", 1);
  Fingerprint identity;
  const auto request = spawnRequest();
  EXPECT_EQ(runtime.spawn(identity, request, wall).error(),
            ActorError::NotAuthorized);
  authorize(runtime, identity);
  auto changed       = request;
  changed.capability = "forged-grant";
  EXPECT_EQ(runtime.spawn(identity, changed, wall).error(),
            ActorError::NotAuthorized);
  EXPECT_EQ(runtime.spawn(identity, request, wall + 100s).error(),
            ActorError::NotAuthorized);
  runtime.setAuthorizer([](const Fingerprint &, const ActorMessage &request) {
    auto grant            = grantFor(request);
    grant.maxInstructions = 0;
    return std::expected<ActorGrant, ActorError>(grant);
  });
  EXPECT_EQ(runtime.spawn(identity, request, wall).error(),
            ActorError::NotAuthorized);
  EXPECT_EQ(runtime.actorCount(), 0);
}

TEST(MeshActorTest, TheVmSetupRunsOnASpawnedActorBeforeItsGenesis) {
  std::size_t calls = 0;
  ActorOptions options;
  options.vmSetup = [&](VortexVM &vm) {
    ++calls;
    return xanadu::vql::installContractExecutor(vm);
  };
  MeshActorRuntime runtime("worker", 1, options);
  Fingerprint identity;
  authorize(runtime, identity);
  std::optional<bool> installedAtGenesis;
  runtime.setGenesisHook(
      [&](const ActorGenesis &,
          WorkerContext &context) -> std::expected<void, ActorError> {
        installedAtGenesis = context.vm.hasContractExecutor();
        return {};
      });
  ASSERT_TRUE(runtime.spawn(identity, spawnRequest(), wall));
  EXPECT_EQ(calls, 1U);
  EXPECT_EQ(installedAtGenesis, true);
}

TEST(MeshActorTest,
     EachPidOwnsPrivateContextAndRealCursorAndSpawnIsIdempotent) {
  MeshActorRuntime runtime("worker", 4);
  Fingerprint identity;
  authorize(runtime, identity);
  const auto first  = runtime.spawn(identity, spawnRequest(), wall);
  const auto second = runtime.spawn(identity, spawnRequest("spawn-2"), wall);
  ASSERT_TRUE(first);
  ASSERT_TRUE(second);
  EXPECT_NE(first->cursor, second->cursor);
  const auto again = runtime.spawn(identity, spawnRequest(), wall);
  ASSERT_TRUE(again);
  EXPECT_EQ(*again, *first);
  EXPECT_EQ(runtime.actorCount(), 2);
  EXPECT_TRUE(runtime.localCursor(*first));
  EXPECT_TRUE(runtime.localCursor(*second));
  std::set<const WorkerContext *> contexts;
  runtime.setExecutor(
      [&](const ActorExecution &execution,
          WorkerContext &context) -> std::expected<std::string, ActorError> {
        contexts.insert(&context);
        EXPECT_TRUE(context.arena.contains(execution.cursor));
        const auto cursorList = context.vm.activeCursors();
        EXPECT_NE(std::ranges::find(cursorList, execution.cursor),
                  cursorList.end());
        context.arena.makeCell(execution.message->value);
        return "ok";
      });
  ASSERT_TRUE(runtime.receive(identity, sendTo(*first), ActorTime{}, wall));
  ASSERT_TRUE(runtime.receive(identity, sendTo(*second), ActorTime{}, wall));
  ASSERT_EQ(runtime.pumpOne(wall), true);
  ASSERT_EQ(runtime.pumpOne(wall), true);
  EXPECT_EQ(contexts.size(), 2);
  EXPECT_EQ(runtime.pumpOne(wall), false);
}

TEST(MeshActorTest, AnEditedLimitReachesARuntimeThatAlreadyExists) {
  // The runtime is built under the defaults; the edit arrives afterwards the
  // way `VortexHost::loadConfigFromStore` delivers it, through EngineLimits.
  const ScopedMeshLimits restore{meshDefaults()};
  MeshActorRuntime runtime("worker", 1);
  Fingerprint identity;
  authorize(runtime, identity);
  const auto pid = runtime.spawn(identity, spawnRequest(), wall);
  ASSERT_TRUE(pid);
  ASSERT_TRUE(
      runtime.receive(identity, sendTo(*pid, "one"), ActorTime{}, wall));
  ASSERT_TRUE(
      runtime.receive(identity, sendTo(*pid, "two"), ActorTime{}, wall));

  xanadu::EngineLimits edited;
  ASSERT_TRUE(edited.set(limit::actorMaxMailbox, 2));
  edited.applyMesh();
  const auto refused =
      runtime.receive(identity, sendTo(*pid, "three"), ActorTime{}, wall);
  ASSERT_FALSE(refused);
  EXPECT_EQ(refused.error(), ActorError::MailboxFull);
  EXPECT_EQ(refused.error().limit, limit::actorMaxMailbox);

  ASSERT_TRUE(edited.set(limit::actorMaxMailbox, 3));
  edited.applyMesh();
  EXPECT_TRUE(
      runtime.receive(identity, sendTo(*pid, "three"), ActorTime{}, wall));
}

TEST(MeshActorTest, TheActorCeilingBitesAtTheEditedValueAndNamesItsRow) {
  auto limits            = meshDefaults();
  limits.actor.maxActors = 1;
  const ScopedMeshLimits scope{limits};
  MeshActorRuntime runtime("worker", 1);
  Fingerprint identity;
  authorize(runtime, identity);
  ASSERT_TRUE(runtime.spawn(identity, spawnRequest(), wall));
  const auto refused = runtime.spawn(identity, spawnRequest("spawn-2"), wall);
  ASSERT_FALSE(refused);
  EXPECT_EQ(refused.error(), ActorError::ResourceLimit);
  EXPECT_EQ(refused.error().limit, limit::actorMaxActors);
}

TEST(MeshActorTest, ARenewalAboveTheGrantOutputCeilingNamesItsRow) {
  MeshActorRuntime runtime("worker", 1);
  Fingerprint identity;
  authorize(runtime, identity);
  const auto pid = runtime.spawn(identity, spawnRequest(), wall);
  ASSERT_TRUE(pid);
  runtime.setAuthorizer(
      [](const Fingerprint &,
         const ActorMessage &request) -> std::expected<ActorGrant, ActorError> {
        auto grant           = grantFor(request);
        grant.maxOutputBytes = 32769;
        return grant;
      });
  const auto refused =
      runtime.renew(*pid, identity, spawnRequest("renew-1"), wall);
  ASSERT_FALSE(refused);
  EXPECT_EQ(refused.error(), ActorError::NotAuthorized);
  EXPECT_EQ(refused.error().limit, limit::actorMaxGrantOutput);
}

TEST(MeshActorTest, MailboxBackpressureDeduplicationAndCachedResultRedelivery) {
  auto limits                     = meshDefaults();
  limits.actor.maxMailboxMessages = 1;
  const ScopedMeshLimits scope{limits};
  MeshActorRuntime runtime("worker", 1);
  Fingerprint identity;
  authorize(runtime, identity);
  const auto pid = runtime.spawn(identity, spawnRequest(), wall);
  ASSERT_TRUE(pid);
  unsigned executions = 0;
  runtime.setExecutor(
      [&](const ActorExecution &,
          WorkerContext &) -> std::expected<std::string, ActorError> {
        ++executions;
        return "immutable-answer";
      });
  std::vector<ActorMessage> emitted;
  runtime.setSender([&](std::string_view, const ActorMessage &message) {
    emitted.push_back(message);
    return true;
  });
  const auto message = sendTo(*pid);
  ASSERT_TRUE(runtime.receive(identity, message, ActorTime{}, wall));
  ASSERT_TRUE(runtime.receive(identity, message, ActorTime{}, wall));
  EXPECT_EQ(runtime.pending(*pid), 1);
  EXPECT_EQ(runtime.receive(identity, sendTo(*pid, "other"), ActorTime{}, wall)
                .error(),
            ActorError::MailboxFull);
  auto conflict  = message;
  conflict.value = "different-content-same-id";
  EXPECT_EQ(runtime.receive(identity, conflict, ActorTime{}, wall).error(),
            ActorError::DuplicateMismatch);
  ASSERT_EQ(runtime.pumpOne(wall), true);
  ASSERT_TRUE(runtime.receive(identity, message, ActorTime{}, wall));
  EXPECT_EQ(runtime.pending(*pid), 0);
  EXPECT_EQ(executions, 1);
  const auto resultCount = std::ranges::count_if(emitted, [](const auto &sent) {
    return sent.type == MessageType::ActorDeliverValue;
  });
  EXPECT_EQ(resultCount, 2);
  auto wrongEpoch          = message;
  wrongEpoch.target->epoch = 2;
  EXPECT_EQ(runtime.receive(identity, wrongEpoch, ActorTime{}, wall).error(),
            ActorError::WrongEpoch);
}

TEST(MeshActorTest, DeliveryRetryRequiresMatchingAuthenticatedAck) {
  MeshActorRuntime runtime("worker", 1);
  Fingerprint identity;
  authorize(runtime, identity);
  runtime.trustNode("remote", identity);
  const auto pid = runtime.spawn(identity, spawnRequest(), wall);
  ASSERT_TRUE(pid);
  ActorMessage message;
  message.type      = MessageType::ActorSend;
  message.requestId = "remote-request";
  message.source    = *pid;
  message.target    = ActorPid{"remote", "remote-cursor", 1, 1};
  unsigned sent     = 0;
  runtime.setSender([&](std::string_view, const ActorMessage &) {
    ++sent;
    return true;
  });
  ASSERT_TRUE(runtime.send("remote", message));
  ASSERT_TRUE(runtime.retry("remote-request"));
  EXPECT_EQ(sent, 2);
  EXPECT_FALSE(runtime.deliveryAcknowledged("remote-request"));
  auto ack              = message;
  ack.type              = MessageType::ActorAck;
  ack.source            = message.target;
  ack.target            = message.source;
  auto forged           = ack;
  forged.source->cursor = "unrelated";
  EXPECT_EQ(runtime.receive(identity, forged, ActorTime{}, wall).error(),
            ActorError::InvalidMessage);
  ASSERT_TRUE(runtime.receive(identity, ack, ActorTime{}, wall));
  EXPECT_TRUE(runtime.deliveryAcknowledged("remote-request"));
  ASSERT_TRUE(runtime.retry("remote-request"));
  EXPECT_EQ(sent, 2);
}

TEST(MeshActorTest, GoneRequiresPhiLeaseAndFreshNoSeederAndLedgerEvidence) {
  ActorOptions options;
  options.suspectPhi   = 1;
  auto limits          = meshDefaults();
  limits.actor.leaseMs = 10'000;
  const ScopedMeshLimits scope{limits};
  MeshActorRuntime runtime("worker", 1, options);
  const ActorPid watcher{"worker", "watcher", 1, 1};
  const ActorPid target{"remote", "target", 1, 1};
  const ActorTime start{};
  std::vector<ActorMessage> emitted;
  runtime.setSender([&](std::string_view, const ActorMessage &message) {
    emitted.push_back(message);
    return true;
  });
  ASSERT_TRUE(runtime.link(watcher, target, start));
  EXPECT_EQ(runtime.liveness(target), ActorLiveness::Alive);
  runtime.tick(start + 3s);
  EXPECT_EQ(runtime.liveness(target), ActorLiveness::Suspect);
  runtime.observe(target, {start + 3s, true, true, true});
  runtime.tick(start + 11s);
  EXPECT_EQ(runtime.liveness(target), ActorLiveness::Suspect);
  runtime.observe(target, {start + 12s, true, false, true});
  runtime.tick(start + 12s);
  EXPECT_EQ(runtime.liveness(target), ActorLiveness::Suspect);
  runtime.observe(target, {start + 13s, true, true, false});
  runtime.tick(start + 13s);
  EXPECT_EQ(runtime.liveness(target), ActorLiveness::Suspect);
  runtime.observe(target, {start + 14s, false, true, true});
  runtime.tick(start + 14s);
  EXPECT_EQ(runtime.liveness(target), ActorLiveness::Suspect);
  runtime.observe(target, {start + 15s, true, true, true});
  runtime.tick(start + 15s);
  EXPECT_EQ(runtime.liveness(target), ActorLiveness::Gone);
  ASSERT_EQ(emitted.size(), 1);
  EXPECT_EQ(emitted.front().reason, "unreachable");
  EXPECT_EQ(emitted.front().type, MessageType::ActorDown);
  runtime.tick(start + 16s);
  EXPECT_EQ(emitted.size(), 1);
  runtime.heartbeat(target, start + 17s);
  EXPECT_EQ(runtime.liveness(target), ActorLiveness::Alive);
}

TEST(MeshActorTest, WakeRunsExecutorWithAbsentMessageAndSendsNoReply) {
  MeshActorRuntime runtime("worker", 1);
  Fingerprint identity;
  authorize(runtime, identity);
  const auto pid = runtime.spawn(identity, spawnRequest(), wall);
  ASSERT_TRUE(pid);
  EXPECT_EQ(runtime.wake(ActorPid{"worker", "nobody", 1, 1}).error(),
            ActorError::UnknownProcess);
  unsigned wakeTurns = 0, messageTurns = 0;
  std::vector<ActorMessage> emitted;
  runtime.setSender([&](std::string_view, const ActorMessage &message) {
    emitted.push_back(message);
    return true;
  });
  runtime.setExecutor(
      [&](const ActorExecution &execution,
          WorkerContext &) -> std::expected<std::string, ActorError> {
        if (execution.message) {
          ++messageTurns;
          return "replied";
        }
        ++wakeTurns;
        return "wake-turn";
      });
  ASSERT_TRUE(runtime.wake(*pid));
  EXPECT_EQ(runtime.pendingWakes(*pid), 1);
  EXPECT_EQ(runtime.pumpOne(wall), true);
  EXPECT_EQ(runtime.pendingWakes(*pid), 0);
  EXPECT_EQ(wakeTurns, 1);
  EXPECT_EQ(messageTurns, 0);
  EXPECT_TRUE(emitted.empty());
  // Wake turns never queue behind mailbox work: a message received after
  // the wake still runs first (mailbox drains before wakes).
  ASSERT_TRUE(runtime.wake(*pid));
  ASSERT_TRUE(runtime.receive(identity, sendTo(*pid), ActorTime{}, wall));
  EXPECT_EQ(runtime.pumpOne(wall), true);
  EXPECT_EQ(messageTurns, 1);
  const auto replies = std::ranges::count_if(emitted, [](const auto &sent) {
    return sent.type == MessageType::ActorDeliverValue;
  });
  EXPECT_EQ(replies, 1);
  EXPECT_EQ(runtime.pumpOne(wall), true);
  EXPECT_EQ(wakeTurns, 2);
  EXPECT_EQ(std::ranges::count_if(emitted,
                                  [](const auto &sent) {
                                    return sent.type ==
                                           MessageType::ActorDeliverValue;
                                  }),
            1);
  EXPECT_EQ(runtime.pumpOne(wall), false);
}

namespace {
class FakeCheckpointCeremony : public zigzag::vortex::CheckpointCeremony {
public:
  bool onFlagged() override {
    ++flagged;
    return flaggedOutcome;
  }
  std::expected<void, std::string> onFlaggedTurnEnd() override {
    ++turnEnds;
    if (!publishOutcome) return std::unexpected(std::string{"refused"});
    return {};
  }
  void restoreAll() override { ++restores; }
  unsigned flagged{};
  unsigned turnEnds{};
  unsigned restores{};
  bool flaggedOutcome{true};
  bool publishOutcome{true};
};
} // namespace

TEST(MeshActorTest, CheckpointCeremonyWindowsFireOnTheSoleQueuedFlaggedTurn) {
  MeshActorRuntime runtime("worker", 1);
  Fingerprint identity;
  authorize(runtime, identity);
  const auto pid = runtime.spawn(identity, spawnRequest(), wall);
  ASSERT_TRUE(pid);
  FakeCheckpointCeremony ceremony;
  ASSERT_TRUE(runtime.setCheckpointCeremony(*pid, &ceremony));
  EXPECT_EQ(runtime.checkpointCeremony(*pid), &ceremony);
  EXPECT_EQ(
      runtime
          .setCheckpointCeremony(ActorPid{"worker", "nobody", 1, 1}, &ceremony)
          .error(),
      ActorError::UnknownProcess);
  EXPECT_EQ(
      runtime.raiseCheckpointFlag(ActorPid{"worker", "nobody", 1, 1}).error(),
      ActorError::UnknownProcess);
  ASSERT_TRUE(runtime.raiseCheckpointFlag(*pid));
  EXPECT_EQ(runtime.checkpointFlag(*pid),
            zigzag::vortex::CheckpointFlag::Raised);
  ASSERT_TRUE(runtime.receive(identity, sendTo(*pid), ActorTime{}, wall));
  ASSERT_EQ(runtime.pumpOne(wall), true);
  EXPECT_EQ(ceremony.flagged, 1);
  EXPECT_EQ(ceremony.turnEnds, 1);
  EXPECT_EQ(ceremony.restores, 0);
  EXPECT_EQ(runtime.checkpointFlag(*pid),
            zigzag::vortex::CheckpointFlag::Clear);
}

TEST(MeshActorTest, CheckpointFlaggedWakeTurnRunsTheCeremonyOnAnEmptyMailbox) {
  MeshActorRuntime runtime("worker", 1);
  Fingerprint identity;
  authorize(runtime, identity);
  const auto pid = runtime.spawn(identity, spawnRequest(), wall);
  ASSERT_TRUE(pid);
  runtime.setExecutor(
      [](const ActorExecution &execution,
         WorkerContext &) -> std::expected<std::string, ActorError> {
        return execution.message ? "had-message" : "wake-turn";
      });
  FakeCheckpointCeremony ceremony;
  ASSERT_TRUE(runtime.setCheckpointCeremony(*pid, &ceremony));
  // The empty-mailbox checkpoint decision: arm the flag, mint the wake.
  ASSERT_TRUE(runtime.raiseCheckpointFlag(*pid));
  ASSERT_TRUE(runtime.wake(*pid));
  ASSERT_EQ(runtime.pumpOne(wall), true);
  EXPECT_EQ(ceremony.flagged, 1);
  EXPECT_EQ(ceremony.turnEnds, 1);
  EXPECT_EQ(runtime.checkpointFlag(*pid),
            zigzag::vortex::CheckpointFlag::Clear);
}

TEST(MeshActorTest, CheckpointVetoAndNonSoleQueuedTurnsLeaveTheFlagArmed) {
  MeshActorRuntime runtime("worker", 1);
  Fingerprint identity;
  authorize(runtime, identity);
  const auto pid = runtime.spawn(identity, spawnRequest(), wall);
  ASSERT_TRUE(pid);
  FakeCheckpointCeremony ceremony;
  ASSERT_TRUE(runtime.setCheckpointCeremony(*pid, &ceremony));
  // Two queued messages: neither turn is sole-queued, so the flag waits.
  ASSERT_TRUE(runtime.raiseCheckpointFlag(*pid));
  ASSERT_TRUE(runtime.receive(identity, sendTo(*pid), ActorTime{}, wall));
  ASSERT_TRUE(
      runtime.receive(identity, sendTo(*pid, "second"), ActorTime{}, wall));
  ASSERT_EQ(runtime.pumpOne(wall), true);
  EXPECT_EQ(ceremony.flagged, 0);
  EXPECT_EQ(runtime.checkpointFlag(*pid),
            zigzag::vortex::CheckpointFlag::Raised);
  // The second turn ends with an empty mailbox — sole-queued — and the
  // ceremony's veto keeps the flag armed for a later turn.
  ceremony.flaggedOutcome = false;
  ASSERT_EQ(runtime.pumpOne(wall), true);
  EXPECT_EQ(ceremony.flagged, 1);
  EXPECT_EQ(ceremony.turnEnds, 0);
  EXPECT_EQ(ceremony.restores, 1);
  EXPECT_EQ(runtime.checkpointFlag(*pid),
            zigzag::vortex::CheckpointFlag::Raised);
  // A publish refusal restores and re-arms rather than draining.
  ceremony.flaggedOutcome = true;
  ceremony.publishOutcome = false;
  ASSERT_TRUE(
      runtime.receive(identity, sendTo(*pid, "third"), ActorTime{}, wall));
  ASSERT_EQ(runtime.pumpOne(wall), true);
  EXPECT_EQ(ceremony.turnEnds, 1);
  EXPECT_EQ(ceremony.restores, 2);
  EXPECT_EQ(runtime.checkpointFlag(*pid),
            zigzag::vortex::CheckpointFlag::Raised);
  // Executor failure is ActorDown: the flag clears outright, no restore.
  runtime.setExecutor(
      [](const ActorExecution &,
         WorkerContext &) -> std::expected<std::string, ActorError> {
        return std::unexpected(ActorError::ExecutionFailed);
      });
  ASSERT_TRUE(
      runtime.receive(identity, sendTo(*pid, "fatal"), ActorTime{}, wall));
  ASSERT_EQ(runtime.pumpOne(wall), true);
  EXPECT_EQ(ceremony.restores, 2);
  EXPECT_EQ(runtime.checkpointFlag(*pid),
            zigzag::vortex::CheckpointFlag::Clear);
}

TEST(MeshActorTest, CheckpointSelfSendInsideTheFlaggedTurnVetoesTheWindow) {
  MeshActorRuntime runtime("worker", 1);
  Fingerprint identity;
  authorize(runtime, identity);
  const auto pid = runtime.spawn(identity, spawnRequest(), wall);
  ASSERT_TRUE(pid);
  FakeCheckpointCeremony ceremony;
  ASSERT_TRUE(runtime.setCheckpointCeremony(*pid, &ceremony));
  auto *runtimePointer = &runtime;
  runtime.setExecutor([&, runtimePointer](const ActorExecution &execution,
                                          WorkerContext &)
                          -> std::expected<std::string, ActorError> {
    // The flagged turn's self-send lands in its own mailbox — the
    // pending(pid)==0 re-check at turn end must veto the ceremony.
    EXPECT_TRUE(runtimePointer->receive(identity, sendTo(execution.pid, "self"),
                                        ActorTime{}, wall));
    return "ok";
  });
  ASSERT_TRUE(runtime.raiseCheckpointFlag(*pid));
  ASSERT_TRUE(runtime.receive(identity, sendTo(*pid), ActorTime{}, wall));
  ASSERT_EQ(runtime.pumpOne(wall), true);
  EXPECT_EQ(ceremony.flagged, 1);
  EXPECT_EQ(ceremony.turnEnds, 0);
  EXPECT_EQ(ceremony.restores, 1);
  EXPECT_EQ(runtime.checkpointFlag(*pid),
            zigzag::vortex::CheckpointFlag::Raised);
  EXPECT_EQ(runtime.pending(*pid), 1);
}

TEST(MeshActorTest, SpawnLineagePinInjectsFoldAndReaderThroughTheContext) {
  // Outlive the runtime: the actor's arena holds a raw base_ pointer into
  // `fold`, so the lineage store and fold are declared first.
  xanadu::Store lineage;
  auto fold =
      std::make_unique<Manifold>(lineage.rebuildManifold(lineage.latest()));
  MeshActorRuntime runtime("worker", 1);
  Fingerprint identity;
  authorize(runtime, identity);
  Manifold storeless;
  EXPECT_EQ(runtime
                .spawn(identity, spawnRequest(), wall,
                       ActorLineage{&storeless, &lineage})
                .error(),
            ActorError::InvalidMessage);
  const auto pid = runtime.spawn(identity, spawnRequest(), wall,
                                 ActorLineage{fold.get(), &lineage});
  ASSERT_TRUE(pid);
  runtime.setExecutor(
      [&](const ActorExecution &,
          WorkerContext &context) -> std::expected<std::string, ActorError> {
        EXPECT_EQ(context.arena.base(), fold.get());
        EXPECT_EQ(context.arena.base()->store(), &lineage);
        return "ok";
      });
  ASSERT_TRUE(runtime.receive(identity, sendTo(*pid), ActorTime{}, wall));
  ASSERT_EQ(runtime.pumpOne(wall), true);
}

TEST(MeshActorTest, GenesisHookRunsBeforeTurnsAndCanRefuseSpawn) {
  MeshActorRuntime runtime("worker", 1);
  Fingerprint identity;
  authorize(runtime, identity);
  unsigned wired = 0;
  runtime.setGenesisHook(
      [&](const ActorGenesis &genesis,
          WorkerContext &context) -> std::expected<void, ActorError> {
        ++wired;
        EXPECT_EQ(genesis.transported, nullptr);
        // The fresh context is already live — the await-message cursor is
        // minted before the hook runs.
        EXPECT_EQ(context.vm.activeCursors().size(), 1U);
        if (genesis.pid.spawnSequence == 2) {
          return std::unexpected(ActorError::ExecutionFailed);
        }
        return {};
      });
  const auto pid = runtime.spawn(identity, spawnRequest(), wall);
  ASSERT_TRUE(pid);
  EXPECT_EQ(wired, 1);
  EXPECT_EQ(runtime.spawn(identity, spawnRequest("spawn-2"), wall).error(),
            ActorError::ExecutionFailed);
  EXPECT_EQ(runtime.actorCount(), 1);
}

TEST(MeshActorTest,
     RedispatchPreservesImmutableInputAndRefusesStatefulRestart) {
  MeshActorRuntime runtime("worker", 1);
  Fingerprint identity;
  authorize(runtime, identity);
  const auto request = spawnRequest();
  const auto pid     = runtime.spawn(identity, request, wall);
  ASSERT_TRUE(pid);
  std::optional<ActorMessage> emitted;
  runtime.setSender([&](std::string_view node, const ActorMessage &message) {
    EXPECT_EQ(node, "replacement");
    emitted = message;
    return true;
  });
  ASSERT_TRUE(runtime.redispatch(*pid, "replacement"));
  ASSERT_TRUE(emitted);
  EXPECT_EQ(*emitted, request);
  runtime.setAuthorizer([](const Fingerprint &, const ActorMessage &request) {
    auto grant      = grantFor(request);
    grant.immutable = false;
    return std::expected<ActorGrant, ActorError>(grant);
  });
  const auto stateful = runtime.spawn(identity, spawnRequest("stateful"), wall);
  ASSERT_TRUE(stateful);
  EXPECT_EQ(runtime.redispatch(*stateful, "replacement").error(),
            ActorError::NotImmutable);
}

TEST(MeshActorTest, AZeroReadyPerMessageIsRefused) {
  // The bound is scheduler policy in ActorOptions, not a language setting
  // the runtime reads; zero would starve every message behind a wake.
  EXPECT_THROW(MeshActorRuntime("worker", 1, {.readyPerMessage = 0}),
               std::invalid_argument);
  EXPECT_EQ(ActorOptions{}.readyPerMessage, kDefaultReadyPerMessage);
}

TEST(MeshActorTest, WakeStarvationBoundedByReadyPerMessage) {
  // readyPerMessage consecutive mailbox services force one wake service
  // even while the mailbox stays full.
  MeshActorRuntime runtime("worker", 1, {.readyPerMessage = 2});
  Fingerprint identity;
  authorize(runtime, identity);
  const auto pid = runtime.spawn(identity, spawnRequest(), wall);
  ASSERT_TRUE(pid);
  std::vector<std::string> order;
  std::vector<std::size_t> wakeStreaks, msgStreaks;
  runtime.setExecutor(
      [&](const ActorExecution &ex,
          WorkerContext &) -> std::expected<std::string, ActorError> {
        order.push_back(ex.message ? "msg" : "wake");
        wakeStreaks.push_back(ex.wakeStreak);
        msgStreaks.push_back(ex.msgStreak);
        return "ok";
      });
  ASSERT_TRUE(runtime.wake(*pid));
  ASSERT_TRUE(runtime.receive(identity, sendTo(*pid, "m1"), ActorTime{}, wall));
  ASSERT_TRUE(runtime.receive(identity, sendTo(*pid, "m2"), ActorTime{}, wall));
  ASSERT_TRUE(runtime.receive(identity, sendTo(*pid, "m3"), ActorTime{}, wall));
  for (int i = 0; i < 4; ++i) {
    EXPECT_EQ(runtime.pumpOne(wall), true);
  }
  // Two message services push msgStreak to the bound; the third pick is the
  // forced wake, after which message service resumes.
  EXPECT_EQ(order, (std::vector<std::string>{"msg", "msg", "wake", "msg"}));
  // The replay record reads the streaks as each turn was picked.
  EXPECT_EQ(msgStreaks, (std::vector<std::size_t>{0, 1, 2, 0}));
  EXPECT_EQ(wakeStreaks, (std::vector<std::size_t>{0, 0, 0, 1}));
  EXPECT_EQ(runtime.pumpOne(wall), false);
}

TEST(MeshActorTest, PumpScanRotatesAcrossBusyActors) {
  // P8: the busy-actor scan resumes after the last-served key, so a busy
  // actor is reached within |actors| pump calls — no first-actor bias.
  MeshActorRuntime runtime("worker", 4);
  Fingerprint identity;
  authorize(runtime, identity);
  const auto first  = runtime.spawn(identity, spawnRequest(), wall);
  const auto second = runtime.spawn(identity, spawnRequest("spawn-2"), wall);
  ASSERT_TRUE(first);
  ASSERT_TRUE(second);
  std::vector<std::string> served;
  runtime.setExecutor(
      [&](const ActorExecution &ex,
          WorkerContext &) -> std::expected<std::string, ActorError> {
        served.push_back(ex.pid.cursor);
        return "ok";
      });
  for (int i = 0; i < 2; ++i) {
    ASSERT_TRUE(runtime.receive(
        identity, sendTo(*first, "a" + std::to_string(i)), ActorTime{}, wall));
    ASSERT_TRUE(runtime.receive(
        identity, sendTo(*second, "b" + std::to_string(i)), ActorTime{}, wall));
  }
  for (int i = 0; i < 4; ++i) {
    EXPECT_EQ(runtime.pumpOne(wall), true);
  }
  ASSERT_EQ(served.size(), 4u);
  // Alternation: no actor serves twice while the other waits.
  for (std::size_t i = 1; i < served.size(); ++i) {
    EXPECT_NE(served[i], served[i - 1]);
  }
  EXPECT_EQ(std::ranges::count(served, first->cursor), 2);
  EXPECT_EQ(std::ranges::count(served, second->cursor), 2);
  EXPECT_EQ(runtime.pumpOne(wall), false);
}

TEST(MeshActorRuntimeTest, SpawnResultHookReportsGrantAndRefusal) {
  // ActorSpawnAck is consumed at the runtime layer, so the adapter's
  // only window onto a spawn outcome is this hook on the requester's
  // runtime: it must fire on grant — with the child's real pid — and
  // on refusal alike.
  const Fingerprint host;
  MeshActorRuntime runtime("requester", 1);
  runtime.trustNode("host", host);
  runtime.setSender(
      [](std::string_view, const ActorMessage &) { return true; });
  int calls = 0;
  std::optional<ActorPid> granted;
  std::optional<ActorError> refused;
  std::string lastRequest;
  runtime.setSpawnResultHook(
      [&](const ActorMessage &request,
          const std::expected<ActorPid, ActorError> &result) {
        ++calls;
        lastRequest = request.requestId;
        if (result)
          granted = *result;
        else
          refused = result.error();
      });
  const auto request = spawnRequest();
  ASSERT_TRUE(runtime.send("host", request));
  ActorMessage ack;
  ack.type      = MessageType::ActorSpawnAck;
  ack.requestId = request.requestId;
  ack.target    = ActorPid{"host", "child", 1, 7};
  ASSERT_TRUE(runtime.receive(host, ack, ActorTime{}, wall));
  EXPECT_EQ(calls, 1);
  EXPECT_EQ(lastRequest, "spawn-1");
  ASSERT_TRUE(granted);
  EXPECT_EQ(*granted, *ack.target);
  // A refusal carries no pid — the free-text `reason` reaches the
  // hook as a typed Refused so the member's deliveries can fail.
  const auto request2 = spawnRequest("spawn-2");
  ASSERT_TRUE(runtime.send("host", request2));
  ack           = {};
  ack.type      = MessageType::ActorSpawnAck;
  ack.requestId = request2.requestId;
  ack.reason    = "spawn refused";
  ASSERT_TRUE(runtime.receive(host, ack, ActorTime{}, wall));
  EXPECT_EQ(calls, 2);
  EXPECT_EQ(lastRequest, "spawn-2");
  ASSERT_TRUE(refused);
  EXPECT_EQ(*refused, ActorError::Refused);
  // An ack naming no outstanding request is still refused before
  // the hook can see it.
  ack           = {};
  ack.type      = MessageType::ActorSpawnAck;
  ack.requestId = "never-sent";
  ack.reason    = "spawn refused";
  EXPECT_EQ(runtime.receive(host, ack, ActorTime{}, wall).error(),
            ActorError::InvalidMessage);
  EXPECT_EQ(calls, 2);
}
} // namespace
} // namespace zigzag::vortex::mesh
