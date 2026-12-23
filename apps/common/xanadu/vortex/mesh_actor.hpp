#pragma once

#include "common/xanadu/identity/identity_layout.hpp"
#include "common/xanadu/vortex/actor_scheduler.hpp"
#include "common/xanadu/vortex/mesh_limits.hpp"
#include "common/xanadu/vortex/mesh_value.hpp"
#include "common/xanadu/vortex/module_builder.hpp"
#include "common/xanadu/vortex/worker_context.hpp"

#include <chrono>
#include <cstdint>
#include <deque>
#include <expected>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace xanadu {
class ContentSource;
class SpanReader;
class Store;
} // namespace xanadu

namespace zigzag::vortex {
class CheckpointCeremony;
// Opaque-enum declaration: the fixed underlying type makes CheckpointFlag a
// complete type for members and by-value signatures; the enumerators stay
// in vortex/checkpoint_ceremony.hpp, which the adapter includes.
enum class CheckpointFlag : std::uint8_t;
} // namespace zigzag::vortex

namespace zigzag::vortex::mesh {

struct ReceivedValue;

using ActorPid     = xanadu::identity::ActorPid;
using ActorMessage = xanadu::identity::ActorMessage;
using ActorTime    = std::chrono::steady_clock::time_point;

enum class ActorError {
  NotAuthorized,
  InvalidMessage,
  UnknownProcess,
  WrongEpoch,
  MailboxFull,
  ResourceLimit,
  DuplicateMismatch,
  NotImmutable,
  ExecutionFailed,
  TransportUnavailable,
  NotQuiescent,
  /// A remote verdict the wire carries as free text — the spawn
  /// ack's `reason` — surfaced through SpawnResultHook. The
  /// requester learns only that the host declined, not which of
  /// its own refuse paths did.
  Refused,
  /// The id lies below a floor the sender has already advanced past.
  StaleRequest,
  /// Admission deferred while programRef is fetched across the cluster.
  ProgramPending,
};

/// An actor-layer refusal: the `ActorError` and, when a limit row stopped the
/// work, the key of that row as data (never matched out of text). Converts to
/// its `ActorError`, so code that reads only the code is unchanged.
struct ActorFault {
  ActorError code;
  /// The `system://settings` key of the row that refused, or empty.
  std::string_view limit{};

  constexpr ActorFault(const ActorError c,
                       const std::string_view key = {}) noexcept
      : code(c), limit(key) {}
  constexpr operator ActorError() const noexcept { return code; }
  [[nodiscard]] friend constexpr bool operator==(const ActorFault &fault,
                                                 const ActorError error) {
    return fault.code == error;
  }
};

/// The verifier checks these against the signed capability, authenticated
/// identity and immutable program/base references before returning the grant.
struct ActorGrant {
  std::string programRef;
  std::string baseRef;
  std::uint64_t maxInstructions{};
  std::uint32_t maxCells{};
  /// Live-cell ceiling measured at a turn boundary. Zero means unbounded.
  /// No runtime path reads it yet.
  std::uint32_t maxLiveCells{};
  std::size_t maxOutputBytes{};
  std::size_t maxSolutions{};
  std::size_t maxMailboxBytes{};
  std::chrono::system_clock::time_point expiresAt;
  bool immutable{false};
  /// Track 4D: the promotion capability, deliberately distinct from
  /// `immutable` — redispatch/migration still requires `immutable`,
  /// while sealing a fresh image version for a spawned child consumes
  /// `mayPromote`. The authorizer sets it per request; an image spawn
  /// without it is refused before promote runs.
  bool mayPromote{false};
};

/// A sender's promise that it will never again use an id in
/// [prefix, floorId); the receiver may forget those ids and must refuse them.
struct FloorMark {
  std::string prefix;
  std::string floorId;
};

/// What an actor runtime is made with. Its bounds (actors, mailbox, remembered
/// messages, deliveries, monitors, heartbeat interval, lease) are the
/// `mesh.actor.*` rows (`ActorLimits`), read from `meshLimits()` where each is
/// checked, so an edit reaches a runtime that already exists.
struct ActorOptions {
  /// Interprets a message that carries a floor; the runtime knows no wire
  /// grammar for it, so the layer that defines request ids supplies this.
  std::function<std::optional<FloorMark>(const ActorMessage &)> floorOf;
  /// Replaces `mesh.value.max_operations` when rehydrating a checkpoint in
  /// resume() (still clamped to the grant); the VAgent composition root maps
  /// its own setting here, so the mesh row stays the default for every other
  /// language.
  std::optional<std::uint32_t> valueOperations;
  double suspectPhi{8.0};
  /// Consecutive mailbox services before one queued local wake is forced,
  /// so wakes cannot starve behind a busy mailbox. Positive. A language's
  /// composition root maps its own setting here (VAgent's is
  /// `vagent.ready_per_message`).
  std::size_t readyPerMessage{kDefaultReadyPerMessage};
  /// Runs on every actor VM, spawned or resumed, before its first cursor;
  /// its services are ignored. The composition root passes what the
  /// programs it admits need (a VQL program's contract executor, §7.9).
  abi::VmSetup vmSetup;
};

enum class ActorLiveness { Alive, Suspect, Gone };

/// Evidence must come from a fresh topic re-query AND an authenticated ledger
/// lookup. Missing evidence is never interpreted as absence.
struct ActorDiscoveryEvidence {
  ActorTime observedAt;
  bool noSeeders{false};
  bool ledgerChecked{false};
  bool noNewerEpoch{false};
};

struct ActorExecution {
  ActorPid pid;
  ActorGrant grant;
  /// The `ActorSpawn` this actor was created or resumed from, so an executor
  /// recovers spawn parameters without a side table. Points into the actor
  /// record, which the runtime keeps alive until the executor returns; null
  /// for an execution a caller assembles by hand.
  const ActorMessage *spawnRequest{nullptr};
  /// Absent on a local wake turn: the executor runs with no mailbox message
  /// and sends no reply.
  std::optional<ActorMessage> message;
  CellRef cursor;
  std::optional<CellRef> stateRoot;
  /// The arbitration counters as this turn was picked (runtime state, not
  /// config): consecutive same-source services before this one. A replay
  /// record can read them verbatim.
  std::size_t wakeStreak{0};
  std::size_t msgStreak{0};
};

/// Phase-6 (i): the spawn-lineage pin. `base` is the Manifold folded over
/// the seeded AND filed lineage Store — `rebuildManifold`'s product, whose
/// `store()` attachment is what lets the fresh context's first-resolution
/// resolve filed dimension names instead of minting orphan twins. `reader`
/// is the lineage Store itself (`Store` is a `SpanReader`), bound as the
/// arena's default span reader so artifact-local span names resolve.
struct ActorLineage {
  const Manifold *base{nullptr};
  const xanadu::SpanReader *reader{nullptr};
  /// Shared ownership of @p base when the lineage is a cached image fold:
  /// the image LRU may evict its entry while a live actor still reads
  /// through the pointer, so the actor holds this for its whole life.
  /// Null for caller-owned bases (the runner's fold), which outlive the
  /// runtime by contract.
  std::shared_ptr<const Manifold> ownedBase{nullptr};
};

/// What the genesis hook sees on each lineage: the actor's fresh pid and,
/// on resume only, the caller-transported Store the checkpoint arrived
/// with — the take-or-verify comparand the (a)-arm verifies against the
/// rebuilt fold's `arena.base()->store()` (phase-6 (ii)). Null on spawn.
struct ActorGenesis {
  ActorPid pid;
  const xanadu::Store *transported{nullptr};
  /// The spawn request this incarnation answers — its `source` is the
  /// pid that asked, which the adapter binds as the member's `$parent`
  /// (a top-level spawn's launcher carries the same shape). Null
  /// means the caller supplied none.
  const ActorMessage *request{nullptr};
};

struct ActorCheckpointRecord {
  std::string requestId;
  std::string contentHash;
  std::optional<ActorMessage> response;
};

/// Only a message-boundary continuation is portable. Application state lives
/// in the signed PublishedValue root; VM PCs and native callbacks stay local.
struct ActorContinuation {
  ActorPid pid;
  std::string programRef;
  std::string baseRef;
  ActorMessage spawnRequest;
  std::vector<ActorCheckpointRecord> completed;
};

struct ActorCheckpointView {
  ActorContinuation continuation;
  const ArenaManifold &arena;
  CellRef root;
};

/// An owner-thread runtime. Actors share no mutable contexts; the executor
/// loads verified immutable programs and runs the VM with grant limits. No
/// native callback is received from the wire.
class MeshActorRuntime {
public:
  using Authorizer = std::function<std::expected<ActorGrant, ActorError>(
      const xanadu::identity::Fingerprint &, const ActorMessage &)>;
  using Executor   = std::function<std::expected<std::string, ActorError>(
      const ActorExecution &, WorkerContext &)>;
  using Sender = std::function<bool(std::string_view, const ActorMessage &)>;
  /// The adapter-installed (a)-(e) driver — invoked once per actor on the
  /// spawn and resume paths, after the fresh context is minted and before
  /// any turn runs. `context` is that actor's own WorkerContext: the hook
  /// binds dimensions, registers the program image on the fresh VM, and
  /// verifies (or adopts) `genesis.transported`. A refusal aborts the
  /// spawn/resume with the hook's error.
  using GenesisHook = std::function<std::expected<void, ActorError>(
      const ActorGenesis &, WorkerContext &)>;

  /// The spawn-request outcome a requesting adapter cannot see —
  /// ActorSpawnAck is acknowledged at the runtime layer and never
  /// enqueues to the requester's mailbox, so a refusal would leave
  /// its staged deliveries waiting forever. Fired from receive()'s
  /// ActorSpawnAck arm — the requesting node's side — with the
  /// original request and the ack's verdict: the granted pid the
  /// member's `pid` record notes, or Refused when the ack names
  /// none (the wire's free-text reason is not a typed error).
  using SpawnResultHook =
      std::function<void(const ActorMessage &request,
                         const std::expected<ActorPid, ActorError> &result)>;
  using ProgramManifoldResolver =
      std::function<const zigzag::Manifold *(std::string_view programRef)>;
  using StateReconciler = std::function<std::expected<CellRef, ActorError>(
      const ActorPid &pid, const ArenaManifold &oldArena,
      std::optional<CellRef> oldStateRoot, WorkerContext &newContext)>;
  using PreparedStateReconciler =
      std::function<std::expected<CellRef, ActorError>(
          const ActorPid &, const ArenaManifold &, std::optional<CellRef>,
          WorkerContext &, CellRef newCursor)>;

  MeshActorRuntime(std::string node, std::uint64_t epoch,
                   ActorOptions options = {});
  ~MeshActorRuntime();
  MeshActorRuntime(const MeshActorRuntime &)            = delete;
  MeshActorRuntime &operator=(const MeshActorRuntime &) = delete;

  MeshActorRuntime *setAuthorizer(Authorizer authorizer);
  MeshActorRuntime *setExecutor(Executor executor);
  MeshActorRuntime *setSender(Sender sender);
  MeshActorRuntime *setGenesisHook(GenesisHook hook);
  MeshActorRuntime *setSpawnResultHook(SpawnResultHook hook);
  MeshActorRuntime *setProgramResolver(ProgramManifoldResolver resolver);
  /// Install only after verifying the node's device delegation to this master.
  MeshActorRuntime *trustNode(std::string node,
                              xanadu::identity::Fingerprint identity);

  /// @param lineage the spawn-lineage pin (phase-6 (i)): when present, the
  ///        actor's WorkerContext is constructed over `lineage->base` with
  ///        `lineage->reader` as its default span reader — the ordering is
  ///        mint/file → fold → pin/inject → first-resolution, so the fold
  ///        must already carry the filed vocabulary. A `lineage->base`
  ///        with no `store()` attached is refused: first-resolution would
  ///        mint dimension twins the next filing can never file.
  [[nodiscard]] std::expected<ActorPid, ActorFault>
  spawn(const xanadu::identity::Fingerprint &identity,
        const ActorMessage &request,
        std::chrono::system_clock::time_point wallNow,
        std::optional<ActorLineage> lineage = std::nullopt);

  /// Track 4D `spawn image`: admit an actor whose base is a sealed image
  /// fold carried by `lineage->ownedBase` (the image cache's shared
  /// ownership — required, since the cache may evict while the actor
  /// lives) with `lineage->reader` bound as the child's span reader.
  /// `request.programRef` must carry the `"vagent-image:@"` marker the
  /// genesis hook parses. When @p parent names a live actor, the issued
  /// grant's quotas attenuate to the parent's remaining budget — cells,
  /// instructions, live cells — so recursive image spawns cannot
  /// multiply resources; the other grant fields cap at the parent's own
  /// grant values.
  [[nodiscard]] std::expected<ActorPid, ActorFault>
  spawnImage(const xanadu::identity::Fingerprint &identity,
             const ActorMessage &request,
             std::chrono::system_clock::time_point wallNow,
             ActorLineage lineage, const ActorPid *parent = nullptr);

  /// Re-admit a signed message-boundary checkpoint under a fresh capability.
  /// The new grant must name the exact checkpoint content hash as its base.
  /// The owned source lease pins lazy verified span reads for the actor's life.
  [[nodiscard]] std::expected<ActorPid, ActorFault>
  resume(const xanadu::identity::Fingerprint &identity,
         const ActorMessage &request, ReceivedValue checkpoint,
         std::shared_ptr<const xanadu::ContentSource> sourceLease,
         std::chrono::system_clock::time_point wallNow);

  [[nodiscard]] std::expected<MeshActorRuntime *, ActorError>
  setStateRoot(const ActorPid &pid, CellRef root);
  [[nodiscard]] std::optional<CellRef> stateRoot(const ActorPid &pid) const;

  /// Identity is supplied only by an authenticated transport. This boundary
  /// rechecks the peer owning each PID, independent of wire shape validation.
  [[nodiscard]] std::expected<void, ActorFault>
  receive(const xanadu::identity::Fingerprint &identity,
          const ActorMessage &message, ActorTime now,
          std::chrono::system_clock::time_point wallNow);

  /// Executes at most one turn (a mailbox message or a queued local wake)
  /// and emits a value or DOWN (message turns only). Limits on VM
  /// instructions/solutions must be applied by the configured program
  /// adapter; allocation, mailbox, output and retention limits are applied
  /// here.
  [[nodiscard]] std::expected<bool, ActorError>
  pumpOne(std::chrono::system_clock::time_point wallNow);

  /// A local wake: queues the executor to run once with
  /// `ActorExecution::message` absent. No mailbox slot,
  /// no remembered entry, no reply. The lease check in pumpOne still
  /// applies to the wake turn. Local-only — wakes are never wire messages
  /// and never survive a checkpoint.
  [[nodiscard]] std::expected<void, ActorError> wake(const ActorPid &pid);
  [[nodiscard]] std::size_t pendingWakes(const ActorPid &pid) const;

  /// The checkpoint-turn ceremony seam (vortex/checkpoint_ceremony.hpp): a
  /// language's ceremony object installs itself per actor, typically bound to
  /// that actor's arena from inside the Executor callback. The runtime calls
  /// its hooks at the contract windows around the flagged turn; it never
  /// constructs one.
  [[nodiscard]] std::expected<MeshActorRuntime *, ActorError>
  setCheckpointCeremony(const ActorPid &pid, CheckpointCeremony *ceremony);
  [[nodiscard]] CheckpointCeremony *
  checkpointCeremony(const ActorPid &pid) const;
  /// Arms the relocate-before-checkpoint flag — the adapter's half of the
  /// request step: set when the next turn is the one whose end publishes.
  /// Re-arming while Checkpoint is pending is allowed; the pending
  /// restore still drains first at the next turn's head.
  [[nodiscard]] std::expected<void, ActorError>
  raiseCheckpointFlag(const ActorPid &pid);
  [[nodiscard]] CheckpointFlag checkpointFlag(const ActorPid &pid) const;
  /// Runs the executor for one actor with no message: no dedup entry, no
  /// reply. Same lease check as pumpOne; an executor error stops the actor.
  [[nodiscard]] std::expected<void, ActorError>
  wake(const ActorPid &pid, std::chrono::system_clock::time_point wallNow);

  /// Replaces the grant of a live (or lease-expired) actor under a fresh
  /// capability for the same program; pid, arena and mailbox are kept.
  [[nodiscard]] std::expected<void, ActorError>
  renew(const ActorPid &pid, const xanadu::identity::Fingerprint &identity,
        const ActorMessage &request,
        std::chrono::system_clock::time_point wallNow);

  /// Live upgrade: atomically validates newGrant and transitions an actor
  /// in-place at a quiescent turn boundary to the new program manifold,
  /// executing reconciler to migrate state into newContext.
  [[nodiscard]] std::expected<void, ActorError>
  upgrade(const ActorPid &pid, const ActorGrant &newGrant,
          std::chrono::system_clock::time_point wallNow,
          const StateReconciler &reconciler);
  [[nodiscard]] std::expected<void, ActorError>
  upgrade(const ActorPid &pid, const ActorGrant &newGrant,
          std::chrono::system_clock::time_point wallNow,
          const PreparedStateReconciler &reconciler);

  /// Marks the actor stopped, tells its monitors, and erases it once its
  /// outstanding deliveries have drained. Safe from inside its own executor.
  [[nodiscard]] std::expected<void, ActorError> stop(const ActorPid &pid);

  /// Erases the actor's remembered ids that start with prefix; returns how
  /// many went immediately (the id being executed is erased afterwards).
  [[nodiscard]] std::expected<std::size_t, ActorError>
  forgetSender(const ActorPid &pid, std::string_view prefix);

  [[nodiscard]] std::expected<void, ActorFault>
  send(std::string destinationNode, ActorMessage message);
  [[nodiscard]] std::expected<void, ActorError>
  retry(std::string_view requestId);
  /// Emits the stored message again even if it was acknowledged.
  [[nodiscard]] std::expected<void, ActorError>
  redeliver(std::string_view requestId);
  /// Forgets an incomplete delivery; a late reply to it is then ignored.
  [[nodiscard]] std::expected<void, ActorError>
  abandon(std::string_view requestId);
  [[nodiscard]] bool deliveryAcknowledged(std::string_view requestId) const;
  [[nodiscard]] std::size_t deliveryCount() const noexcept;

  [[nodiscard]] std::expected<void, ActorFault>
  monitor(const ActorPid &watcher, const ActorPid &target, ActorTime now);
  /// Link semantics deliberately reduce to a monitor; no kill propagation.
  [[nodiscard]] std::expected<void, ActorFault>
  link(const ActorPid &watcher, const ActorPid &target, ActorTime now);
  void heartbeat(const ActorPid &target, ActorTime now);
  void observe(const ActorPid &target, ActorDiscoveryEvidence evidence);
  void tick(ActorTime now);
  [[nodiscard]] std::optional<ActorLiveness>
  liveness(const ActorPid &target) const;

  /// Redispatches the exact immutable spawn input. Stateful restarts and
  /// one-for-all supervision are not supported by this mesh.
  [[nodiscard]] std::expected<void, ActorError>
  redispatch(const ActorPid &pid, std::string destinationNode);

  [[nodiscard]] std::size_t actorCount() const noexcept;
  [[nodiscard]] std::size_t pending(const ActorPid &pid) const;
  [[nodiscard]] std::optional<CellRef> localCursor(const ActorPid &pid) const;
  [[nodiscard]] WorkerContext *context(const ActorPid &pid);
  [[nodiscard]] const WorkerContext *context(const ActorPid &pid) const;
  /// Owner-thread borrow: publish before resuming execution. Refuses pending
  /// mailboxes, queued wakes, outstanding replies and choice stacks.
  [[nodiscard]] std::expected<ActorCheckpointView, ActorError>
  checkpointView(const ActorPid &pid, CellRef stateRoot) const;

  /// Registers a programRef as pending cluster fetch.
  void markProgramPending(std::string_view programRef);

  /// Checks whether programRef is pending cluster fetch.
  [[nodiscard]] bool isProgramPending(std::string_view programRef) const;

  /// Completes a pending program fetch across the cluster.
  /// If result is ok, unmarks programRef, credits elapsed fetch wait time, and
  /// unblocks actors. If result has an error, stops affected actors and
  /// notifies monitors.
  void completePendingProgram(std::string_view programRef,
                              std::expected<void, ActorError> result);

  [[nodiscard]] std::vector<ActorPid> actorPids() const;
  [[nodiscard]] bool isRunning(const ActorPid &pid) const;
  [[nodiscard]] bool isStopped(const ActorPid &pid) const;
  [[nodiscard]] std::optional<ActorGrant> grant(const ActorPid &pid) const;

private:
  struct Actor;
  struct Monitor;
  struct Delivery;
  static std::string pidKey(const ActorPid &pid);
  Actor *find(const ActorPid &pid);
  const Actor *find(const ActorPid &pid) const;
  std::expected<void, ActorFault> enqueue(Actor &actor,
                                          const ActorMessage &message);
  bool emit(std::string_view node, const ActorMessage &message);
  /// The shared admit path behind spawn()/spawnImage(): validation,
  /// authorization, dedup, context mint, limits, cursor, genesis. @p
  /// parentBudget, when non-null, attenuates the issued grant to that
  /// actor's remaining budget before the actor is stored.
  std::expected<ActorPid, ActorFault>
  spawnAdmitted(const xanadu::identity::Fingerprint &identity,
                const ActorMessage &request,
                std::chrono::system_clock::time_point wallNow,
                std::optional<ActorLineage> lineage, const Actor *parentBudget);
  std::expected<std::string, ActorError>
  execute(Actor &actor, const std::optional<ActorMessage> &message,
          std::size_t wakeStreak = 0, std::size_t msgStreak = 0);
  bool drained(const ActorPid &pid) const;
  void reapStopped();

  std::string node_;
  std::uint64_t epoch_;
  std::uint64_t nextSpawn_{1};
  ActorOptions options_;
  Authorizer authorizer_;
  Executor executor_;
  Sender sender_;
  GenesisHook genesisHook_;
  SpawnResultHook spawnResultHook_;
  /// Rotating pump-scan cursor — the pid key served last, so each
  /// pumpOne resumes the busy-actor scan where the previous call
  /// stopped instead of restarting at actors_.begin().
  std::string scanCursorKey_;
  ProgramManifoldResolver programResolver_;
  std::map<std::string, std::unique_ptr<Actor>> actors_;
  std::map<std::string, std::pair<std::string, ActorPid>> spawns_;
  std::map<std::string, Monitor> monitors_;
  std::map<std::string, Delivery> deliveries_;
  std::map<std::string, xanadu::identity::Fingerprint> trustedNodes_;
  std::set<std::string> pendingPrograms_;
};
} // namespace zigzag::vortex::mesh
