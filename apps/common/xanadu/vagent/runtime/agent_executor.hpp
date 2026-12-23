/**
 * @file agent_executor.hpp
 * @brief The mesh executor adapter: the `MeshActorRuntime::Executor` that turns
 *        a compiled vagent agent into one actor (design §4.1, §4.2, §4.5,
 *        §5.4, §5.5, §7.2, §7.3, §11.1).
 *
 * The adapter is C++ because it reaches what Vortex code cannot: the mesh
 * runtime's tables, the clock, the capability issuer and the VM's marks. It
 * writes cells in the shapes of `runtime_abi.hpp` and runs the compiled
 * routines of a `CompiledAgent`; it knows nothing of the language those
 * routines came from, so a program is anything that implements `AgentProgram`.
 *
 * A turn (message or wake) is one `execute` call's worth of steps 1-10 of
 * §4.2. An agent's first turn of any kind first runs `initEntry` as a turn of
 * its own, committed before anything is dispatched, so a failing message can
 * never undo a successful initialisation and re-run it.
 *
 * Iteration 2 covers `event` and `spawn` outbox entries. The relay of an
 * emission into a space the emitter does not host is done here in C++, where
 * the design puts it in `std:agent`; see `relay` in agent_executor.cpp.
 */
#ifndef COMMON_XANADU_VAGENT_RUNTIME_AGENT_EXECUTOR_HPP
#define COMMON_XANADU_VAGENT_RUNTIME_AGENT_EXECUTOR_HPP

#include <chrono>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "common/xanadu/resolver.hpp"
#include "common/xanadu/vagent/runtime/agent_executor_health.hpp"
#include "common/xanadu/vagent/runtime/agent_executor_liveness.hpp"
#include "common/xanadu/vagent/runtime/epistemic_health.hpp"
#include "common/xanadu/vagent/runtime/epistemic_ingress.hpp"
#include "common/xanadu/vagent/runtime/epistemic_limits.hpp"
#include "common/xanadu/vagent/runtime/epistemic_policy.hpp"
#include "common/xanadu/vagent/runtime/epistemic_preflight.hpp"
#include "common/xanadu/vagent/runtime/epistemic_refusal.hpp"
#include "common/xanadu/vagent/runtime/epistemic_translate.hpp"
#include "common/xanadu/vagent/runtime/health_grants.hpp"
#include "common/xanadu/vagent/runtime/host_bindings.hpp"
#include "common/xanadu/vagent/runtime/runtime_abi.hpp"
#include "common/xanadu/vagent/runtime/wire.hpp"
#include "common/xanadu/vagent/vagent_limits.hpp"
#include "common/xanadu/vortex/mesh_actor.hpp"
#include "common/xanadu/vortex/mesh_value.hpp"
#include "common/xanadu/vortex/worker_context.hpp"

namespace xanadu {
class Store;
class SystemStoreModel;
class SpanReader;
} // namespace xanadu

namespace zigzag {
class Manifold;
using CellRef = std::uint32_t;
} // namespace zigzag

namespace xanadu::vagent::runtime {

/// The §10 settings the adapter reads, with their defaults. Loaded from
/// `system://settings` via SystemStoreModel or constructed by the host.
struct AgentSettings {
  std::size_t beliefEventDepth{
      static_cast<std::size_t>(vagentLimits()->runtime.beliefEventDepth)};
  std::size_t conditionFuel{
      static_cast<std::size_t>(vagentLimits()->runtime.conditionFuel)};
  std::chrono::milliseconds maintainBackoff{
      vagentLimits()->runtime.maintainBackoffMs};
  std::size_t sendRetries{
      static_cast<std::size_t>(vagentLimits()->executor.sendRetries)};
  std::chrono::milliseconds sendRetryInterval{
      vagentLimits()->runtime.sendRetryIntervalMs};
  /// `vagent.runtime.admission_pause_ms`: how long `pauseAdmission` closes a
  /// door when it is not given a ttl, 1,000 to 600,000.
  std::chrono::milliseconds admissionPause{
      vagentLimits()->runtime.admissionPauseMs};
  double renewFraction{vagentLimits()->runtime.renewFraction};
  std::size_t readyPerMessage{
      static_cast<std::size_t>(vagentLimits()->executor.readyPerMessage)};
  std::size_t compactEvery{
      static_cast<std::size_t>(vagentLimits()->executor.compactEvery)};
  /// The validator wants a hashcash stamp on a spawn and the runtime does not
  /// check one, so a spawn the host itself issues carries this fixed text.
  std::string spawnStamp{"vagent-local-spawn"};
  EpistemicLimits epistemic{};

  bool operator==(const AgentSettings &) const = default;

  [[nodiscard]] static AgentSettings fromStore(const xanadu::Store &store);
  [[nodiscard]] static AgentSettings
  fromManifold(const zigzag::Manifold &manifold,
               std::optional<zigzag::CellRef> homeCell = std::nullopt,
               const xanadu::SpanReader *reader        = nullptr);
  [[nodiscard]] static AgentSettings
  fromModel(const xanadu::SystemStoreModel &model);
};

/// What the issuer signs for one child. `parameters` is the bencoded
/// dictionary of `kWireSpawn*` (name, parent, args); the issuer embeds it in
/// the capability it returns and debits the parent's budget (§4.1).
struct SpawnTicket {
  std::string programRef;
  std::string agentType;
  std::string childName;
  /// Empty for a top-level agent.
  std::string parentName;
  std::optional<identity::ActorPid> parent;
  std::string parameters;
};

struct IssuedCapability {
  std::string capability;
  std::string hashcashStamp;
};

/// The host's delegated device key, as the adapter sees it. A running agent
/// cannot sign anything itself.
class CapabilityIssuer {
public:
  virtual ~CapabilityIssuer() = default;
  [[nodiscard]] virtual std::expected<IssuedCapability,
                                      zigzag::vortex::mesh::ActorError>
  issue(const SpawnTicket &ticket) = 0;
  /// The `SpawnTicket::parameters` dictionary inside a capability this issuer
  /// (or a peer's) signed; nullopt if the capability is not one it can read.
  /// The adapter cannot parse a signed capability itself.
  [[nodiscard]] virtual std::optional<std::string>
  parametersOf(std::string_view capability) const = 0;
};

/// A compiled program, or a stand-in for one. The adapter calls `instantiate`
/// when it sets up an agent's arena on that agent's first turn, and again for
/// an arena rebuilt by `resume`; an implementation that finds its agent cell
/// already present returns the same one.
class AgentProgram {
public:
  virtual ~AgentProgram() = default;
  /// What a spawn's `programRef` names; checked by the authorizer.
  [[nodiscard]] virtual std::string_view programRef() const = 0;
  [[nodiscard]] virtual std::expected<CompiledAgent, std::string>
  instantiate(zigzag::vortex::WorkerContext &context,
              std::string_view agentType) = 0;
};

/// The two clocks the adapter reads. Injected so tests control delivery
/// upkeep and the turn time (`$turn.time`). `system()` uses `CLOCK_BOOTTIME`
/// on Linux (I3-3D Q10) so grant lifetimes, deadlines, and steady-basis
/// mappings include suspended time, falling back to `std::chrono::steady_clock`
/// where `CLOCK_BOOTTIME` is unavailable.
struct AgentClock {
  std::function<std::chrono::system_clock::time_point()> wall;
  std::function<zigzag::vortex::mesh::ActorTime()> steady;
  [[nodiscard]] static AgentClock system();
};

/// Names of the counters the adapter keeps in an agent's `$stats` record.
inline constexpr std::string_view kStatDropped        = "dropped";
inline constexpr std::string_view kStatFailedPrefix   = "failed.";
inline constexpr std::string_view kStatMalformed      = "malformed";
inline constexpr std::string_view kStatStale          = "stale";
inline constexpr std::string_view kStatUnsupported    = "unsupported";
inline constexpr std::string_view kStatSpawnFailed    = "spawn_failed";
inline constexpr std::string_view kStatSendFailed     = "send_failed";
inline constexpr std::string_view kStatUnroutable     = "unroutable";
inline constexpr std::string_view kStatDeliveryFailed = "delivery_failed";
inline constexpr std::string_view kStatChildDown      = "child_down";
/// A `tell` or `untell` for a predicate the receiver did not declare, or a
/// stray internal-event envelope, is counted here and dropped.
inline constexpr std::string_view kStatBadTell = "bad_tell";
/// A `stop` from anyone but the parent, refused.
inline constexpr std::string_view kStatStopRefused = "stop_refused";
/// A `Moved` that did not carry the link's continuity secret for the peer it
/// names (§4.5), refused: `$peers` and the parent are left as they were.
inline constexpr std::string_view kStatMovedRefused = "moved_refused";
/// An effect's result that no intention or flight was waiting for: it was
/// cancelled, timed out, or the intention ended (§6.6).
inline constexpr std::string_view kStatEffectStale = "effect_stale";
/// An intention's turn failed hard and the recovery turn could not record it.
inline constexpr std::string_view kStatIntentionFailed = "intention_failed";

/// Why a delivery was abandoned (the `cause` of `DeliveryFailed`).
inline constexpr std::string_view kCauseRetries  = "retries";
inline constexpr std::string_view kCauseDeadline = "deadline";

/// Why `AgentExecutor::checkpoint` declined (§4.2, "quiescent"). Each names
/// one condition, in the order the adapter tests them.
enum class CheckpointRefusal : std::uint8_t {
  UnknownAgent,        ///< no such pid, or it has not had its first turn
  Stopped,             ///< stopped, or on its way out
  HostDeliveryPending, ///< the adapter holds an event it has yet to run
  SettlePending,       ///< belief events are queued on `d.pending` unsettled
  TurnInProgress,      ///< called from inside a wake, as from a host sink
  MailboxNotEmpty,
  SendsIncomplete, ///< a message this agent sent has no reply yet
  EffectInFlight,  ///< a native skill is still running an effect it started
  NotQuiescent,    ///< the runtime refused: a choice point, mark or run
  NoIdentity,      ///< `setCheckpointIdentity` was never called
  PublishFailed,
};

[[nodiscard]] std::string_view toString(CheckpointRefusal refusal) noexcept;

/// The scoped-evaluation grant one turn may use. It never exceeds the actor's
/// grant: work and instructions are the turn's fuel, bytes its output bytes,
/// value nodes its cells; nesting comes from the validated settings. The VM
/// additionally clamps every entry to what the turn has left. A grant with a
/// zero budget yields none, so ScopedEvaluate refuses rather than runs free.
[[nodiscard]] std::optional<zigzag::vortex::ScopedEvaluationLimits>
scopedEvaluationGrant(const zigzag::vortex::mesh::ActorGrant &grant,
                      const EpistemicLimits &limits) noexcept;

/// What signs and names a checkpoint. `origin.str()` must equal the node name
/// the executor was built with, because `resume` compares them.
struct CheckpointIdentity {
  xanadu::MutableKeys keys;
  zigzag::vortex::mesh::NodeId origin;
  /// Where sealed checkpoint payloads are written; the host owns the
  /// directory and keeps it for as long as a checkpoint may be resumed.
  std::filesystem::path seedRoot;
  /// A running agent holds no signing key (§4.1), so the host supplies the
  /// provenance a checkpoint carries, as it supplies the issuer.
  xanadu::SignedProvenance provenance;
};

/// A published checkpoint and what `resume` needs to name the agent again.
/// The sealed state is in `seed` and `source`; the rest is what the adapter
/// keeps outside the arena.
struct AgentCheckpoint {
  identity::ActorPid pid;
  std::string agentType;
  std::string name;
  std::string parentName;
  std::string programRef;
  bool adopted{false};
  /// The continuity secret of each parent and child link, by peer name
  /// (§4.5). Like `adopted` it is kept outside the arena; the resumed agent's
  /// `Moved` carries it, and peers refuse one that does not.
  std::map<std::string, std::string> links;
  /// The hash a fresh grant must name as its base (`ActorGrant::baseRef`).
  std::string contentHash;
  std::shared_ptr<xanadu::DirectoryContentSource> source;
  zigzag::vortex::mesh::ValueSeed seed;
};

class CompiledProgram;

/// Whether the host admits new posts for an actor (P19 T1b2).
enum class AdmissionState : std::uint8_t { Open, Paused, Swapping };

// Ingress records, private to the executor (agent_executor.cpp).
struct IngestKey;
struct TimeVerdict;
struct SourceChange;
struct ClockReading;
struct ClockTurn;
struct QueuedLedger;
struct QueuedGroups;
struct QueuedGroupResolve;

class AgentExecutor {
public:
  struct TurnSpec;
  struct TurnOutcome;
  struct OutboxItem;
  struct HostEvent;
  struct PostBox;
  struct Flight;
  struct PendingRequest;
  struct State;
  struct Ingress;
  class SwapGate;

  AgentExecutor(zigzag::vortex::mesh::MeshActorRuntime &runtime,
                CapabilityIssuer &issuer, AgentProgram &program,
                identity::Fingerprint owner, std::string localNode,
                std::uint64_t epoch, AgentSettings settings = {},
                AgentClock clock = AgentClock::system());
  ~AgentExecutor();
  AgentExecutor(const AgentExecutor &)            = delete;
  AgentExecutor &operator=(const AgentExecutor &) = delete;

  /// `options` with `floorOf` set to this layer's id grammar (P3). The runtime
  /// reads options at construction, so call this before building it.
  [[nodiscard]] static zigzag::vortex::mesh::ActorOptions
  withFloors(zigzag::vortex::mesh::ActorOptions options = {});

  /// The runtime's executor. The adapter must outlive every turn.
  [[nodiscard]] zigzag::vortex::mesh::MeshActorRuntime::Executor executor();
  /// A `Sender` that delivers to this node by `receive` with the owner's
  /// identity, and everything else to `remote` (false when there is none).
  [[nodiscard]] zigzag::vortex::mesh::MeshActorRuntime::Sender
  loopbackSender(zigzag::vortex::mesh::MeshActorRuntime::Sender remote = {});
  /// Sets the executor and loopback sender and trusts the local node.
  AgentExecutor *
  install(zigzag::vortex::mesh::MeshActorRuntime::Sender remote = {});

  /// Spawn a top-level agent with a host-minted source pid and schedule its
  /// first turn.
  [[nodiscard]] std::expected<identity::ActorPid,
                              zigzag::vortex::mesh::ActorError>
  launch(std::string_view agentType, std::string_view name,
         WireRecord args = {}, std::string_view programRef = {});

  /// Retain an immutable compiled version for actors, children and resumes.
  /// A retained ref is never rebound to a different program object.
  [[nodiscard]] bool retainProgram(std::shared_ptr<AgentProgram> program);
  [[nodiscard]] std::shared_ptr<AgentProgram>
  resolveProgram(std::string_view ref) const;

  /// Upgrade one prepared live actor under a replacement grant. The host must
  /// retain and authorize the new program before calling this owner-thread API.
  ///
  /// The swap gate (section 5.2 of the T1 design) closes admission for the
  /// pid from the quiescence check to the end of the post-commit tail. With
  /// @p requirePaused the call also refuses `NotQuiescent{admission}` when
  /// admission is not paused, which is how `upgradeQuiescing` notices that its
  /// pause lapsed during the drain.
  [[nodiscard]] std::expected<void, TransferRefusal>
  upgrade(const identity::ActorPid &pid,
          std::shared_ptr<CompiledProgram> program,
          const zigzag::vortex::mesh::ActorGrant &grant,
          bool requirePaused = false);
  [[nodiscard]] std::expected<void, TransferRefusal>
  upgrade(const identity::ActorPid &pid, CompiledProgram &newProgram);

  /// Refuse new posts for @p pid (`AdmissionClosed`) until the pause lapses or
  /// `resumeAdmission`. An absent @p ttl is `AgentSettings::admissionPause`;
  /// any ttl is clamped to that setting's range, 1 s to 10 min, because a
  /// pause also refuses health actions and bindings. A pause only ever
  /// extends: it never shortens one already in force.
  /// Readings already queued still run.
  [[nodiscard]] std::expected<AgentExecutor *, TransferRefusal>
  pauseAdmission(const identity::ActorPid &pid,
                 std::optional<std::chrono::milliseconds> ttl = std::nullopt);
  /// Idempotent; an unknown pid is a no-op. A swap in progress is not ended.
  AgentExecutor *resumeAdmission(const identity::ActorPid &pid);
  /// The deadline of the pause in force for @p pid, if any; one that has
  /// lapsed is still reported, so a caller can restore exactly what it found.
  [[nodiscard]] std::optional<zigzag::vortex::mesh::ActorTime>
  admissionPausedUntil(const identity::ActorPid &pid) const;
  /// Put back a deadline `admissionPausedUntil` returned, unclamped and
  /// possibly shorter than the one in force: the inverse of a pause, for
  /// `upgradeQuiescing`, which must not cancel an operator's longer pause.
  AgentExecutor *
  restoreAdmissionPause(const identity::ActorPid &pid,
                        std::optional<zigzag::vortex::mesh::ActorTime> until);

  /// Where a test can run code at a named point of a racing call, so the
  /// interleaving is chosen rather than hoped for. Empty in production.
  enum class SwapPoint : std::uint8_t {
    AfterGrantMatch,
    BetweenObserveSections,
    AfterCommit,
    DuringDrain
  };
  using SwapObserver =
      std::function<void(SwapPoint, const identity::ActorPid &)>;
  AgentExecutor *setSwapObserver(SwapObserver observer) {
    swapObserver_ = std::move(observer);
    return this;
  }

  /// The two live-upgrade routes: the schema-checked swap, which is the one
  /// that can carry a registered typed translator's state across, and the
  /// reconciler's, which carries asks and staged effects but no epistemic
  /// state.
  enum class UpgradeRoute : std::uint8_t { Schema, Reconciler };

  /// Whether `upgrade` would refuse, and why, without changing anything. Both
  /// `upgrade` overloads call this first, so the two entry points agree. The
  /// schema road also checks a @p grant it is given. The host must serialise
  /// `upgrade` with the mesh runtime's `receive`, since a message arriving
  /// mid-swap is not covered by any lock here.
  [[nodiscard]] std::optional<TransferRefusal> preflightUpgrade(
      const identity::ActorPid &pid, const CompiledProgram &program,
      UpgradeRoute route,
      const std::optional<zigzag::vortex::mesh::ActorGrant> &grant =
          std::nullopt) const;

  /// What keeps an actor from being swapped, field by field. Counts, not
  /// flags, so a controller can tell a queue that is draining from one that
  /// is not.
  struct QuiescenceReport {
    bool turnInFlight{};
    std::uint64_t hostEvents{}, posts{}, pendingHealth{}, inFlight{}, queued{},
        choiceDepth{}, marks{};
    /// The mesh mailbox. The executor cannot close it, so the count is the
    /// refusal: only an arbitrating agent is refused for it (I3-4's
    /// verification messages arrive there); others upgrade as before.
    std::uint64_t mailbox{};
    bool arbitrating{false};
    /// Only the schema road refuses these: the reconciler carries them.
    std::uint64_t flights{}, requests{}, deliveries{}, stagedOutbox{},
        pendingSettle{};
    /// Informational: whether the door is open, paused or being swapped.
    AdmissionState admission{AdmissionState::Open};

    [[nodiscard]] bool quiet() const noexcept {
      return !turnInFlight && hostEvents == 0 && posts == 0 &&
             pendingHealth == 0 && inFlight == 0 && queued == 0 &&
             choiceDepth == 0 && marks == 0 && (!arbitrating || mailbox == 0) &&
             flights == 0 && requests == 0 && deliveries == 0 &&
             stagedOutbox == 0 && pendingSettle == 0;
    }
    /// The first field that blocks @p route, in the order above.
    [[nodiscard]] std::optional<std::pair<std::string_view, std::uint64_t>>
    firstBusy(UpgradeRoute route) const noexcept;
  };
  [[nodiscard]] std::expected<QuiescenceReport, TransferRefusal>
  quiescence(const identity::ActorPid &pid) const;

  /// Whether `resume` would refuse @p checkpoint, and why, without changing
  /// anything. It reads the received image through a bare arena view.
  [[nodiscard]] std::optional<TransferRefusal>
  preflightResume(const AgentCheckpoint &checkpoint) const;

  /// What the grant a resume will be issued allows, asked of the host that
  /// owns the authorizer, so the budgets can be decided before a pid exists.
  /// A host without one leaves those budgets to the apply-time backstop.
  using ResumeGrantProbe = std::function<
      std::expected<ResumeLimits, zigzag::vortex::mesh::ActorError>(
          std::string_view programRef)>;
  AgentExecutor *setResumeGrantProbe(ResumeGrantProbe probe) {
    resumeGrantProbe_ = std::move(probe);
    return this;
  }

  /// The refusal that ended a resumed actor's first turn, for a host that
  /// reached the apply-time backstop and holds the pid.
  [[nodiscard]] std::optional<TransferRefusal>
  lastRefusal(const identity::ActorPid &pid) const;
  [[nodiscard]] const AgentSettings &settings() const noexcept {
    return settings_;
  }

  /// The translator that carries P19 state across resume and the schema
  /// road. The default is registered at construction; a test injects another,
  /// and an empty one leaves populated state with `NoTranslator`.
  using OwnedStateTranslator = EpistemicTranslator;
  AgentExecutor *setOwnedStateTranslator(OwnedStateTranslator translator) {
    ownedStateTranslator_ = std::move(translator);
    return this;
  }

  /// Where a launched agent's `emit ... in outer` goes: the launcher hosts
  /// that space, so there is no parent actor to relay it. Without a sink such
  /// an emission is counted unroutable.
  using HostSink = std::function<void(const Envelope &)>;
  AgentExecutor *setHostSink(HostSink sink) {
    hostSink_ = std::move(sink);
    return this;
  }
  /// The installed sink, so a second observer can chain onto it instead of
  /// replacing what the launcher already collects.
  [[nodiscard]] const HostSink &hostSink() const noexcept { return hostSink_; }

  /// A descriptor that becomes readable when another thread posts a percept,
  /// an observation or an effect result, so a reactor can `poll(2)` instead of
  /// spinning. Absent where the platform offers no such descriptor; the caller
  /// then bounds its wait. The executor owns it.
  [[nodiscard]] std::optional<int> notificationDescriptor() const;
  /// Clear the readable state after `poll(2)` reported it. Posted work is run
  /// by the next `tick` or `pumpUntilIdle`.
  void drainNotifications();
  /// The soonest wall-clock moment this executor has something to do on its
  /// own: a timer or waiting-intention deadline, a delivery's retry or
  /// deadline, or a lease's renewal. Nullopt when it is waiting on input only.
  [[nodiscard]] std::optional<std::chrono::system_clock::time_point>
  earliestDeadline() const;
  /// Move the executor's clock forward by @p delta without waiting for it, in
  /// steps that stop at every deadline so each timer fires in order and every
  /// lease is renewed before it lapses. Runs what falls due at each step and
  /// returns the turns run. Stops early, leaving the clock where it had
  /// reached, once @p maxTurns are spent.
  std::size_t advanceSimulatedTime(std::chrono::milliseconds delta,
                                   std::size_t maxTurns = 100);
  /// Deliver an event to a launched agent as the host: an `ActorSend` from
  /// the host pid, received like any peer's. Run `pumpUntilIdle` to process it.
  [[nodiscard]] std::expected<void, zigzag::vortex::mesh::ActorError>
  deliver(const identity::ActorPid &target, Envelope envelope);

  /// Where native-skill effects go (§5.3). Without a registry every effect
  /// fails at once with cause "unbound". Not owned; it must outlive the
  /// executor.
  AgentExecutor *setBindings(HostBindings *bindings) {
    bindings_ = bindings;
    return this;
  }
  /// Queue one checked observation for @p target's arbitrated predicate
  /// (P19 I3-1b). Callable from any thread, like `percept`; the observation
  /// runs in its own ingestion turn at the next pump. The receipt means
  /// queued, never committed.
  [[nodiscard]] std::expected<TransportReceipt, EpistemicRefusal>
  observe(const identity::ActorPid &target,
          const CheckedObservation &observation);
  /// Authorize one origin principal to report one arbitrated predicate to
  /// @p target. Call it from the thread that pumps: it reads the program the
  /// agent runs to snapshot the predicate's policy and parameter types.
  [[nodiscard]] std::expected<AgentExecutor *, EpistemicRefusal>
  bindSource(const identity::ActorPid &target,
             const EpistemicSourceGrant &grant);
  /// Revoke authorization only; an observation still queued under it refuses
  /// UnknownSource when its turn comes.
  AgentExecutor *unbindSource(const identity::ActorPid &target,
                              std::string_view principal,
                              std::string_view predicate);
  /// The operator's decommission path: revoke every binding of @p principal
  /// and queue a retire turn that drops its supports, excises its unpinned
  /// history and keeps a tombstone with its highest incarnation, so a later
  /// binding must present a strictly higher one.
  [[nodiscard]] std::expected<AgentExecutor *, EpistemicRefusal>
  retireSource(const identity::ActorPid &target, std::string_view principal);
  /// The host's time service reports whether the wall clock is synchronised;
  /// until it is, observations on a wall-basis predicate refuse retryably.
  AgentExecutor *setWallClockSynchronised(bool synchronised);
  /// The agent's audience identifier once its record has committed (P19
  /// I3-3a2): 64 lowercase hex, compared as text, minted at the agent's first
  /// bind and carried by resume and upgrade. An identifier, never a secret or
  /// a capability. Callable from any thread.
  [[nodiscard]] std::optional<std::string>
  audience(const identity::ActorPid &target) const;
  /// Where `bindSource` draws a new agent's audience; the default reads the
  /// CSPRNG. Nothing means the entropy failed, and the bind refuses
  /// `EntropyUnavailable` rather than fall back to a weaker source.
  using AudienceMint = std::function<std::optional<std::string>()>;
  AgentExecutor *setAudienceMint(AudienceMint mint);
  /// What the signed adapter checks a bound source's messages against.
  struct BoundPredicate {
    std::uint64_t incarnation{};
    ArbitrationPolicy policy;
    std::vector<Type::Kind> params;
  };
  /// The live binding of @p principal on @p predicate, if any; callable from
  /// any thread.
  [[nodiscard]] std::optional<BoundPredicate>
  boundPredicate(const identity::ActorPid &target, std::string_view principal,
                 std::string_view predicate) const;
  /// The executor's clocks and the time service's report, read together, so
  /// the adapter judges a message against the clocks `observe` uses.
  struct HostTime {
    zigzag::vortex::mesh::ActorTime steady;
    std::chrono::system_clock::time_point wall;
    bool wallSynchronised{false};
  };
  [[nodiscard]] HostTime hostTime() const;
  /// Read the host's clocks and test whether the wall-minus-steady offset
  /// jumped since the current anchor: a suspend stops the steady clock, a wall
  /// step moves the wall clock (design 4.5). On a jump it records the new
  /// anchor, raises the generation, queues a control turn that appends the
  /// arena segment for every actor that has bound a source, and logs INFO.
  /// Nothing is detected while the wall clock is unsynchronised (Q10).
  /// `observe` and every pump call it first, and so does the adapter, which
  /// returns the generation to compare. Callable from any thread.
  std::uint64_t checkClock();
  /// This executor's steady-clock instance, as the lineage names it.
  [[nodiscard]] std::string clockInstance() const;
  /// TEST AND DIAGNOSTIC SURFACE (I3-3b2). Nothing calls `rtClockRebase` in
  /// production until I4-6; this runs it in a turn that is rolled back and
  /// keeps the answer. The answer for @p instance and steady time @p t, in
  /// seconds, is read by `clockRebaseResult` once the actor has been pumped.
  struct ClockRebase {
    enum class Status : std::uint8_t {
      Rebased,
      /// The segment left the lineage, or the instance was never in it.
      SegmentGone,
      /// The segment or the current one has no wall anchor.
      Unanchored,
    };
    Status status{Status::Rebased};
    /// Added to t, carries it into the current segment's steady basis.
    double delta{};
    double uncertainty{};
  };
  [[nodiscard]] std::optional<std::uint64_t>
  requestClockRebase(const identity::ActorPid &target,
                     std::string_view instance, double t);
  [[nodiscard]] std::optional<ClockRebase>
  clockRebaseResult(std::uint64_t request) const;
  // -- Liveness (I3-3c1, agent_executor_liveness.cpp, design 5.1 to 5.3)
  /// A message of @p principal verified, passed the seen-before check and the
  /// freshness bound, at steady time @p at. Re-arms its heartbeat deadline,
  /// and writes the arena only when the source was silent: one control item
  /// that clears `silent`. A message that was not fresh never calls this, so
  /// a withheld heartbeat cannot revive a silent source (S-2). Nothing for a
  /// latched source, whose flags stay as they were. Callable from any thread.
  AgentExecutor *noteFresh(const identity::ActorPid &target,
                           std::string_view principal,
                           zigzag::vortex::mesh::ActorTime at);
  /// The adapter's report that @p principal's paired mapping was dropped at
  /// @p since, or (nullopt) that its pairing completed or it was unbound. A
  /// deadline that passes while it is set silences the source with cause
  /// `clock` and not `heartbeat` (design 4.5).
  AgentExecutor *
  noteClockPending(const identity::ActorPid &target, std::string_view principal,
                   std::optional<zigzag::vortex::mesh::ActorTime> since);
  /// The grants' smallest heartbeat for @p principal among its live bindings
  /// on @p target: the expectation its deadline is armed with.
  [[nodiscard]] std::optional<std::chrono::milliseconds>
  heartbeatExpectation(const identity::ActorPid &target,
                       std::string_view principal) const;
  /// TEST AND DIAGNOSTIC SURFACE. Entries in the deadline heap, and the
  /// control items the timer and fresh heartbeats have posted so far.
  [[nodiscard]] std::size_t livenessEntries() const;
  [[nodiscard]] std::uint64_t livenessItemsPosted() const;
  /// TEST SURFACE. Queue @p due as one liveness item, bypassing the heap, so a
  /// test can deliver a stale entry after the commit that outdated it.
  AgentExecutor *postLivenessItem(const identity::ActorPid &target,
                                  std::vector<LivenessDue> due);
  // -- Freeze by declaration (I3-3c2, agent_executor_liveness.cpp, design 5.5)
  /// Declare that @p predicate on @p target is being driven from @p from until
  /// @p until. Excited streams (bindings with `freezeWindow` and
  /// `freezeMinChange`) are evaluated once per window; a majority of at least
  /// two evaluated streams remaining unmoved marks the declaration
  /// `unconfirmed` and flags none. Never splits a declaration across items.
  [[nodiscard]] std::expected<std::uint64_t, EpistemicRefusal>
  declareExcitation(const identity::ActorPid &target,
                    std::string_view predicate,
                    zigzag::vortex::mesh::ActorTime from,
                    zigzag::vortex::mesh::ActorTime until);
  /// Host-memory status of declaration @p id on @p target, or nullopt if
  /// unknown or evicted.
  [[nodiscard]] std::optional<ExcitationStatus>
  excitationStatus(const identity::ActorPid &target, std::uint64_t id) const;
  /// The newest advance or retire turn's outcome for @p principal: how a
  /// host learns that the arena refused a binding it had accepted.
  [[nodiscard]] std::optional<IngestOutcome>
  sourceChangeOutcome(const identity::ActorPid &target,
                      std::string_view principal) const;
  /// The newest outcome the bounded log holds for one event, if any.
  [[nodiscard]] std::optional<IngestOutcome>
  ingestOutcome(const identity::ActorPid &target, std::string_view principal,
                std::uint64_t incarnation, std::string_view eventId) const;
  /// The live epistemic cells of a prepared agent: profiles with their
  /// streams, dedup windows and clone views, and every arbitrated support's
  /// history. What the ingestion budget admits against.
  [[nodiscard]] std::optional<std::size_t>
  epistemicCells(const identity::ActorPid &pid) const;
  /// A source's health as the arena holds it, derived by the rule the emitted
  /// `rtHealth_` applies. Read-only, and like `bindSource` only on the thread
  /// that pumps; nullopt for an unknown actor, an actor in a turn, or a
  /// principal with no profile. C++ and not a turn because a read-only turn
  /// would spend arena slots, which are never reused, on every poll.
  [[nodiscard]] std::optional<SourceHealth>
  sourceHealth(const identity::ActorPid &pid, std::string_view principal) const;
  /// Whether the host's latch cache refuses this source's readings before
  /// they reach the queue. A negative cache that the arena's latch outranks,
  /// exposed so a test or an operator can tell a refusal that spent no turn.
  [[nodiscard]] bool sourceLatchCached(const identity::ActorPid &pid,
                                       std::string_view principal) const;
  /// Every live and retired profile of the actor, in the arena's order.
  [[nodiscard]] std::vector<SourceHealth>
  sourceHealths(const identity::ActorPid &pid) const;

  /// Grant an operator authority to perform health actions on an actor's
  /// sources (P19 I3-2c1). Returns the 16-byte secret token.
  [[nodiscard]] std::expected<HealthGrantToken, EpistemicRefusal>
  grantHealth(const identity::ActorPid &target,
              const EpistemicHealthGrant &grant);

  /// Revoke a health grant by its audit id. Returns the lower bound on
  /// queued requests cancelled (not yet started), or UnknownGrant.
  [[nodiscard]] std::expected<std::size_t, EpistemicRefusal>
  revokeHealthGrant(const identity::ActorPid &target, std::string_view id);

  /// Queue one operator health action under a grant token.
  [[nodiscard]] std::expected<HealthReceipt, EpistemicRefusal>
  healthAction(const identity::ActorPid &target,
               const HealthActionRequest &request);

  /// Queue an atomic batch of Isolate actions across multiple sources.
  [[nodiscard]] std::expected<HealthReceipt, EpistemicRefusal>
  healthActionBatch(const identity::ActorPid &target,
                    const HealthBatchRequest &request);

  /// Query the outcome of a health action by its receipt.
  [[nodiscard]] HealthOutcomeView
  healthOutcome(const identity::ActorPid &target,
                const HealthReceipt &receipt) const;

  /// Install a host callback for committed health actions and turn-time
  /// refusals (R3-10). Chaining.
  AgentExecutor *setHealthAuditSink(HealthAuditSink sink);

  // -- Sensor health reports (P19 I3-3d, design 6.1,
  // agent_executor_reports.cpp)
  /// Configure the actor-wide vocabulary of codes a sensor's `health_report`
  /// may name (A19). Kept across upgrade; lost on stop or resume.
  [[nodiscard]] std::expected<AgentExecutor *, EpistemicRefusal>
  setReportVocabulary(const identity::ActorPid &target,
                      ReportVocabulary vocabulary);

  /// Record a verified sequence number for @p principal on @p target at
  /// @p incarnation (monotonically per incarnation). Operator
  /// `Clear {code, origin: device}` snapshots this to raise `report_floor`
  /// (A20, S-2). Callable from any thread.
  AgentExecutor *noteVerifiedSequence(const identity::ActorPid &target,
                                      std::string_view principal,
                                      std::uint64_t incarnation,
                                      std::uint64_t sequence);

  /// Log a step-6 refusal of a verified sensor health report into the outcome
  /// log without charging or counting it. Callable from any thread.
  void logReportRefusal(const identity::ActorPid &target,
                        std::string_view principal, std::uint64_t incarnation,
                        std::uint64_t sequence, EpistemicRefusal refusal);

  /// Queue one verified, timely sensor health report as a control item.
  /// Never charges or moves `R`/`N`. Callable from any thread.
  [[nodiscard]] std::expected<TransportReceipt, EpistemicRefusal>
  submitDeviceReport(const identity::ActorPid &target,
                     const DeviceHealthReport &report);

  /// The newest outcome the bounded log holds for one sensor health report.
  [[nodiscard]] std::optional<IngestOutcome>
  reportOutcome(const identity::ActorPid &target, std::string_view principal,
                std::uint64_t incarnation, std::uint64_t sequence) const;

  /// Queue one label adjudication turn (`P19 I5-1a`, `ledgerApply`).
  /// Enforces `admitCells` (`ARCH-4`) before dispatching the turn.
  [[nodiscard]] std::expected<std::uint64_t, EpistemicRefusal>
  applyLedger(const identity::ActorPid &target,
              const LedgerApplyRequest &request);

  /// Outcome of a queued `applyLedger` request by its receipt.
  [[nodiscard]] std::optional<IngestOutcome>
  ledgerOutcome(const identity::ActorPid &target, std::uint64_t receipt) const;

  /// Grant authority to admit dependence-group partitions on @p target
  /// (`I4-4`).
  [[nodiscard]] std::expected<HealthGrantToken, EpistemicRefusal>
  grantDependence(const identity::ActorPid &target,
                  const EpistemicDependenceGrant &grant);

  /// Revoke a dependence grant by its audit id.
  [[nodiscard]] std::expected<std::size_t, EpistemicRefusal>
  revokeDependenceGrant(const identity::ActorPid &target, std::string_view id);

  /// Queue one audited dependence-group partition admission (`I4-4`).
  [[nodiscard]] std::expected<HealthReceipt, EpistemicRefusal>
  admitDependenceGroups(const identity::ActorPid &target,
                        const DependenceAdmissionRequest &request);

  /// Outcome of a queued `admitDependenceGroups` request by its receipt.
  [[nodiscard]] std::optional<IngestOutcome>
  dependenceOutcome(const identity::ActorPid &target,
                    const HealthReceipt &receipt) const;

  /// TEST AND DIAGNOSTIC SURFACE (`I4-4`). Queue a read-only turn running
  /// `rtResolveCandidateGroups_` on @p predicate for @p sources (`ML-2`).
  [[nodiscard]] std::optional<std::uint64_t>
  requestGroupResolve(const identity::ActorPid &target,
                      std::string_view predicate,
                      std::vector<std::string> sources);

  /// Result of a diagnostic `requestGroupResolve`, or nullopt while pending.
  [[nodiscard]] std::optional<std::expected<DependenceResolution, std::string>>
  groupResolveResult(std::uint64_t request) const;

  /// Post an event of type @p type to @p target as a percept (§7.5): a host
  /// delivery with no source, run in a wake turn of its own, in arrival order
  /// with the other host deliveries. It takes no mailbox slot. Callable from
  /// any thread; it is queued and the agent hears it at the next
  /// `pumpUntilIdle` or `tick`, and always before a checkpoint is accepted.
  /// An event type the program does not declare is counted unhandled by the
  /// dispatcher, as any event is.
  void percept(const identity::ActorPid &target, std::string type,
               WireRecord fields = {});

  /// Called at the start of every wake turn that continues an intention,
  /// after `$turn` (with `intention`) is written, so a host or test can watch
  /// which intention the adapter chose.
  using IntentionObserver = std::function<void(
      const identity::ActorPid &, const zigzag::vortex::WorkerContext &,
      std::int64_t intention)>;
  AgentExecutor *setIntentionObserver(IntentionObserver observer) {
    intentionObserver_ = std::move(observer);
    return this;
  }
  /// The ids of the agent's ready intentions in the order the adapter will
  /// run them (§5.6): derived from cells now, not remembered.
  [[nodiscard]] std::vector<std::int64_t>
  readyIntentions(const identity::ActorPid &pid) const;
  /// The earliest absolute time, in milliseconds, at which a waiting
  /// intention's deadline or a timer falls due; nullopt when none is pending.
  [[nodiscard]] std::optional<std::int64_t>
  nextDeadline(const identity::ActorPid &pid) const;
  /// Effects the agent started that the host has not yet reported.
  [[nodiscard]] std::size_t
  effectsInFlight(const identity::ActorPid &pid) const;

  /// Delivery upkeep (§7.3): redeliver what is overdue, abandon what has
  /// exhausted `sendRetries`, forget what completed.
  void tick();
  void tick(std::chrono::system_clock::time_point now);

  /// Abandon the delivery `requestId` at `deadline` even if its retries are not
  /// spent (§7.3); false if it is not outstanding.
  bool setDeliveryDeadline(std::string_view requestId,
                           std::chrono::system_clock::time_point deadline);

  /// Runtime options with `floorOf` set. The checkpoint bound is the mesh row
  /// `mesh.value.max_operations` (P5), read live where a checkpoint is made
  /// and where `resume` rebuilds one: an agent that grows past it cannot be
  /// moved or have its dead cells reclaimed.
  [[nodiscard]] static zigzag::vortex::mesh::ActorOptions
  runtimeOptions(const AgentSettings &settings);

  /// Required before `checkpoint`.
  AgentExecutor *setCheckpointIdentity(CheckpointIdentity identity);

  /// Publish the agent's state at a message boundary (§4.2, §4.4). Refuses
  /// unless the agent is quiescent: not stopped, nothing in the mailbox, no
  /// message it sent still unanswered, no event or result the adapter has yet
  /// to run, no effect still running, and nothing the runtime objects to.
  /// Timers, beliefs, ready intentions and pending deadlines travel in the
  /// state and do not prevent it.
  [[nodiscard]] std::expected<AgentCheckpoint, CheckpointRefusal>
  checkpoint(const identity::ActorPid &pid);

  /// Re-admit a checkpoint under a new pid on this executor's runtime
  /// (§4.4, §4.5). The program is instantiated afresh in the rebuilt arena and
  /// the saved state is copied onto it, so `Initialize` does not run again;
  /// the agent tells its peers where it went (`Moved`) on its first turn. The
  /// old actor is not stopped: `retire` it once the peers have been told.
  [[nodiscard]] std::expected<identity::ActorPid, TransferRefusal>
  resume(const AgentCheckpoint &checkpoint);

  /// Stop an actor that has been resumed elsewhere, without the orderly
  /// shutdown (`Destroy`, `ChildStopping`). False if it is not a live actor
  /// of this executor.
  bool retire(const identity::ActorPid &pid);

  /// Called at the start of every turn that dispatches an event, with the
  /// event cell already minted, so a host can watch what agents are told
  /// (the cell is undone with the turn if the turn fails).
  using TurnObserver = std::function<void(const identity::ActorPid &,
                                          const zigzag::vortex::WorkerContext &,
                                          zigzag::CellRef event)>;
  AgentExecutor *setTurnObserver(TurnObserver observer) {
    observer_ = std::move(observer);
    return this;
  }

  /// Wake agents that have not had their first turn, then pump messages until
  /// nothing is left to do or `maxTurns` is reached; returns the turns run.
  std::size_t pumpUntilIdle(std::size_t maxTurns = 100000);

  /// The agent's arena bundle, once it has had a turn and while it lives.
  [[nodiscard]] zigzag::vortex::WorkerContext *
  context(const identity::ActorPid &pid) const;
  /// The agent cell of a prepared agent.
  [[nodiscard]] std::optional<zigzag::CellRef>
  agentCell(const identity::ActorPid &pid) const;
  /// One `$stats` counter, including those queued for the next turn.
  [[nodiscard]] std::uint64_t stat(const identity::ActorPid &pid,
                                   std::string_view name) const;
  /// Ids sent and not yet completed or abandoned.
  [[nodiscard]] std::size_t outstanding() const noexcept {
    return outstanding_.size();
  }

  [[nodiscard]] std::vector<identity::ActorPid> activeActors() const;
  [[nodiscard]] std::optional<std::string>
  agentType(const identity::ActorPid &pid) const;
  [[nodiscard]] std::optional<std::string>
  agentName(const identity::ActorPid &pid) const;
  [[nodiscard]] std::optional<std::string>
  programRef(const identity::ActorPid &pid) const;
  [[nodiscard]] std::optional<zigzag::vortex::mesh::ActorGrant>
  grant(const identity::ActorPid &pid) const;
  [[nodiscard]] bool isPrepared(const identity::ActorPid &pid) const;

private:
  struct Outstanding {
    std::string ownerKey;
    std::string node;
    std::chrono::system_clock::time_point lastSent;
    std::size_t redeliveries{0};
    std::string kind;
    identity::ActorPid to;
    std::optional<std::chrono::system_clock::time_point> deadline;
  };
  /// What a spawn request's capability carries (§4.1).
  struct SpawnInfo {
    std::string agentType;
    std::string name;
    std::string parentName;
    std::optional<identity::ActorPid> parent;
    /// The parent's continuity secret for the link (§4.5); empty without one.
    std::string link;
    WireRecord args;
  };

  [[nodiscard]] std::optional<SpawnInfo>
  readSpawn(const zigzag::vortex::mesh::ActorMessage &request) const;
  [[nodiscard]] static std::string pidKey(const identity::ActorPid &pid);

  std::expected<std::string, zigzag::vortex::mesh::ActorError>
  execute(const zigzag::vortex::mesh::ActorExecution &execution,
          zigzag::vortex::WorkerContext &context);
  State &stateFor(const identity::ActorPid &pid);
  [[nodiscard]] bool prepare(State &state,
                             zigzag::vortex::WorkerContext &context,
                             const zigzag::vortex::mesh::ActorMessage &spawn,
                             const zigzag::vortex::mesh::ActorGrant &grant,
                             std::optional<zigzag::CellRef> savedAgent);
  /// Copy the saved agent cell's state onto the freshly instantiated one:
  /// fields, beliefs, hosted spaces and children. Compiled routines address
  /// their own cells by ref, so the restored cells cannot be used in place.
  void translateEpistemic(
      State &state, zigzag::CellRef saved, const DimTable &savedDim,
      const zigzag::vortex::mesh::ActorGrant &grant,
      std::unordered_map<zigzag::CellRef, zigzag::CellRef> &copies);
  void restoreState(State &state, zigzag::CellRef saved,
                    const zigzag::vortex::mesh::ActorGrant &grant);
  void announceMoved(State &state);
  /// Rebinds the peer a `Moved` names to the message's source. False, and
  /// nothing changed, unless the envelope carries the secret of this agent's
  /// link to that peer (§4.5).
  bool applyMoved(State &state,
                  const zigzag::vortex::mesh::ActorMessage &message,
                  const Envelope &envelope);
  std::expected<std::string, zigzag::vortex::mesh::ActorError>
  handleMessage(State &state,
                const zigzag::vortex::mesh::ActorExecution &execution,
                zigzag::vortex::WorkerContext &context);
  std::expected<std::string, zigzag::vortex::mesh::ActorError>
  handleSend(State &state,
             const zigzag::vortex::mesh::ActorExecution &execution,
             zigzag::vortex::WorkerContext &context);
  /// One turn, and for a turn that continued an intention and failed hard,
  /// the `fail_step` recovery turn after it (§4.2).
  TurnOutcome runTurn(State &state, zigzag::CellRef cursor,
                      const zigzag::vortex::mesh::ActorGrant &grant,
                      zigzag::vortex::WorkerContext &context,
                      const TurnSpec &spec);
  TurnOutcome runTurnOnce(State &state, zigzag::CellRef cursor,
                          const zigzag::vortex::mesh::ActorGrant &grant,
                          zigzag::vortex::WorkerContext &context,
                          const TurnSpec &spec);
  /// The wake turn that continues intention @p id (§6.5).
  void continueIntention(State &state, std::int64_t id,
                         const zigzag::vortex::mesh::ActorGrant &grant,
                         zigzag::vortex::WorkerContext &context);
  /// Runs the ready intentions of @p state that the interleaving allows,
  /// `ready_per_message` at most while its mailbox has messages waiting.
  bool wakeReady(State &state, std::size_t &turns, std::size_t maxTurns);
  /// Rebuild the ready list and the deadline heap from cells (§5.6).
  void deriveSchedule(State &state) const;
  /// Move percepts and effect results the host posted onto their agents.
  void drainPosted();
  /// An ingestion's end, run or not: release its queue slots, log its
  /// outcome and charge a refusal to its source.
  void finishIngest(State &state, const IngestKey &ingest,
                    std::string_view code);
  /// An advance or retire turn's end: record it, move the host's floor, and
  /// revoke a binding the arena refused.
  void finishSourceChange(State &state, const SourceChange &change,
                          std::string_view code,
                          std::optional<SettleReport> settle = std::nullopt);
  /// Settle the belief events a committed change queued on `d.pending`, one
  /// top-level event per turn, discarding any whose turn fails (P19 I3-2b).
  /// @p report fills in as the loop runs, so a caller that unwinds from it
  /// still publishes what was done.
  void settleQueued(State &state, zigzag::CellRef cursor,
                    const zigzag::vortex::mesh::ActorGrant &grant,
                    zigzag::vortex::WorkerContext &context,
                    SettleReport &report);
  /// Discard host events that cannot run, accounting for every ingestion.
  void dropHostEvents(State &state);
  /// Drop a stopped actor's bindings, queue counts, outcome log and charges.
  void forgetIngress(const identity::ActorPid &pid);
  // -- Liveness (agent_executor_liveness.cpp). The `Locked` ones hold the
  //    ingress mutex.
  void collectLiveness();
  void postLivenessLocked(const identity::ActorPid &target,
                          std::vector<LivenessDue> due);
  void armProfileLocked(const std::string &pid, const std::string &principal,
                        LivenessTime from, bool keepLater);
  void armStreamLocked(const std::string &pid, const std::string &principal,
                       const std::string &predicate, LivenessTime from,
                       double stamp);
  void armUnfreezeLocked(const std::string &pid, const std::string &principal,
                         const std::string &predicate, double frozenUntil);
  [[nodiscard]] std::optional<std::chrono::milliseconds>
  heartbeatOfLocked(const std::string &pid, const std::string &principal) const;
  /// A commit is fresh: re-arm its source and stream from its receipt and drop
  /// any unfreeze timer if movement cleared the stream's freeze flag.
  void livenessCommittedLocked(const State &state, const std::string &pid,
                               const IngestKey &ingest);
  /// A latch takes the source's deadlines away; a reset restarts them.
  void livenessLatchedLocked(const std::string &pid,
                             const std::string &principal);
  void livenessResetLocked(const identity::ActorPid &target,
                           const std::string &principal);
  /// Arm a new binding's first deadlines (from the arena when it already holds
  /// the profile) and read the flags the arena holds.
  void livenessBoundLocked(const identity::ActorPid &target,
                           const std::string &principal);
  /// Re-derive every deadline of @p state from the arena's rebased stamps.
  void rearmFromArena(State &state);
  void readLivenessHealth(const State &state, zigzag::CellRef profile,
                          SourceHealth &out) const;
  /// Attach optional trailing `$turn.ingest` fields (`freeze_min_change`, and
  /// `bound` only when live profiles >= `maxSources`) and inspect for pruning.
  [[nodiscard]] bool prepareIngestTurn(const State &state,
                                       const IngestKey &ingest, TurnSpec &spec,
                                       std::optional<WireValue> &inspected);
  /// Apply host bookkeeping (incarnation floor + live mirror cleanup) when a
  /// committed ingestion turn pruned an inactive profile.
  void finishIngestPrune(const State &state, const WireValue &inspected);
  /// Capture `$turn` from a `freeze_check` turn; `finishFreezeCheck` acts only
  /// after the turn commits.
  void armFreezeCheck(TurnSpec &spec, std::optional<WireValue> &inspected);
  void finishFreezeCheck(const identity::ActorPid &target,
                         std::uint64_t declarationId,
                         const WireValue &inspected);
  // -- The clock lineage (agent_executor_clock.cpp)
  [[nodiscard]] ClockReading readClockLocked() const;
  /// The `$turn.clock` record of @p reading.
  [[nodiscard]] WireRecord clockRecord(const ClockReading &reading) const;
  /// Test @p reading against the anchor; ingress mutex held.
  std::uint64_t checkClockLocked(const ClockReading &reading);
  void queueClockNoteLocked(const identity::ActorPid &target, WireRecord fields,
                            bool first = false);
  void flushLineageOwedLocked();
  /// The first note of this instance for an actor that has just bound.
  void startLineageLocked(const identity::ActorPid &target);
  void armRebase(TurnSpec &spec, std::uint64_t request);
  /// Empty the actor's latch cache and its refusal count: an upgrade keeps the
  /// pid, and the arena's latch is the authority the cache re-learns from.
  void clearLatchCache(const identity::ActorPid &pid);
  /// Ask for a bookkeeping turn charging @p principal's waiting refusals.
  void postRefusals(const identity::ActorPid &target, std::string principal);
  /// Feed one reading's time class to the host diagnostics (design 4.3): the
  /// per-source time-class fraction and the shared-time-source watch.
  void noteTime(const identity::ActorPid &target, const CheckedObservation &o,
                const TimeVerdict &verdict, double steadyNow);
  /// The `$turn.refusal` record of one bookkeeping note.
  [[nodiscard]] WireRecord refusalNote(const identity::ActorPid &pid,
                                       const std::string &principal,
                                       const IngressCharge &charge) const;
  void startEffect(State &state, const OutboxItem &item);
  void cancelEffect(State &state, std::int64_t id);
  void cancelFlights(State &state);
  /// An effect ended (or was found past its deadline): wake its intention, or
  /// raise `EffectFailed` for a handler's call.
  void finishEffect(State &state, std::int64_t id, EffectResult result,
                    bool timedOut);
  /// Mark intentions whose `waiting.deadline` and effects whose deadline have
  /// elapsed. True if anything changed.
  bool expireDeadlines(State &state, std::int64_t nowMillis);
  /// §4.5: an intention waiting on an effect cannot follow the device.
  void failMigrated(State &state);
  /// A host delivery: an event with no source, dispatched in a turn of its
  /// own (§5.5).
  TurnOutcome deliverHost(State &state, zigzag::CellRef cursor,
                          const zigzag::vortex::mesh::ActorGrant &grant,
                          zigzag::vortex::WorkerContext &context,
                          const HostEvent &event);
  void raise(State &state, std::string_view type, WireRecord fields);
  /// Runs the host events raised so far, then an orderly stop if user code set
  /// `$terminating`.
  void settle(State &state, zigzag::CellRef cursor,
              const zigzag::vortex::mesh::ActorGrant &grant,
              zigzag::vortex::WorkerContext &context);
  /// `on Destroy`, `ChildStopping{cause}` to the parent, then the runtime's
  /// stop (§4.5). The state's context is gone afterwards.
  void orderlyStop(State &state, zigzag::CellRef cursor,
                   const zigzag::vortex::mesh::ActorGrant &grant,
                   zigzag::vortex::WorkerContext &context,
                   std::string_view cause, bool keepChildren = false,
                   bool announce = true);
  /// After `on Destroy`: stage `stop` to every child on `d.holon` (reap), or
  /// `Orphaned{former_parent}` (keep). Shares `position` with the
  /// `ChildStopping` that follows so request ids stay distinct.
  void releaseChildren(State &state, std::uint64_t &position,
                       bool keepChildren);
  /// A child told it was orphaned becomes the launcher's: no parent actor, the
  /// launcher's space as `$outer` (§4.5).
  void adoptByLauncher(State &state);
  void routeTell(State &state, std::uint64_t turn, std::uint64_t &position,
                 const OutboxItem &item);
  /// `ask`, `achieve`, `cancel`, `outcome` and `refuse` (design §7.1): see the
  /// questions block of `runtime_abi.hpp`.
  void sendRequest(State &state, std::uint64_t turn, std::uint64_t &position,
                   const OutboxItem &item);
  void sendResponse(State &state, std::uint64_t turn, std::uint64_t &position,
                    const OutboxItem &item);
  /// The receiving sides. Each returns the turn result.
  std::expected<std::string, zigzag::vortex::mesh::ActorError>
  answerAsk(State &state, const zigzag::vortex::mesh::ActorExecution &execution,
            zigzag::vortex::WorkerContext &context, const Envelope &envelope);
  std::expected<std::string, zigzag::vortex::mesh::ActorError> receiveAchieve(
      State &state, const zigzag::vortex::mesh::ActorExecution &execution,
      zigzag::vortex::WorkerContext &context, const Envelope &envelope);
  void receiveCancel(State &state, const Envelope &envelope);
  void receiveResponse(State &state, const Envelope &envelope);
  /// A reply to an `ask` arrived as a turn result.
  void receiveReply(State &state,
                    const zigzag::vortex::mesh::ActorMessage &message);
  /// End the `ask` or delegate wait of intention @p intention that is waiting
  /// on @p key with a failed match; false if it is no longer waiting there.
  bool failWait(State &state, std::int64_t intention, std::int64_t key,
                std::string_view cause, bool timedOut = false);
  /// Settle a pending request with @p outcome; false (and a stale count) when
  /// nothing waits on it.
  bool settleRequest(State &state, const std::string &requestId,
                     const EffectResult &outcome);
  /// Forget the requests of one wait (it ended some other way).
  void dropRequests(State &state, std::int64_t intention, std::int64_t key);
  /// Stage an outbox entry the adapter itself needs sent and drain it in a
  /// turn that runs no routine.
  void stageResponse(State &state,
                     const zigzag::vortex::mesh::ActorGrant &grant,
                     zigzag::vortex::WorkerContext &context,
                     std::string_view kind, std::string_view to,
                     std::string_view correlation, std::string_view status,
                     std::string_view cause);
  [[nodiscard]] WireList readCancelled(const State &state) const;
  void writeCancelled(State &state, WireList list);
  std::expected<std::string, zigzag::vortex::mesh::ActorError>
  handleStop(State &state,
             const zigzag::vortex::mesh::ActorExecution &execution,
             zigzag::vortex::WorkerContext &context);
  void sendStop(State &state, std::uint64_t turn, std::uint64_t &position,
                const OutboxItem &item);
  /// Drops a child from `d.holon`, the inner space and `$peers`; false if it
  /// was not there.
  bool removeChild(State &state, std::string_view name);
  void acknowledgeChildStop(State &state,
                            const zigzag::vortex::mesh::ActorMessage &message,
                            const Envelope &envelope);
  /// `$timers` as a list of `Timer` records (`kTimerRecord`).
  [[nodiscard]] WireList readTimers(const State &state) const;
  void writeTimers(State &state, WireList timers);
  void applyTimerChange(State &state, const OutboxItem &item);
  /// Raises the copied event of every timer due at `nowMillis` as a host
  /// event, then removes a one-shot or advances a periodic one. True if any
  /// event was raised.
  bool fireDueTimers(State &state, std::int64_t nowMillis);
  void upkeepDeliveries(std::chrono::system_clock::time_point now);
  void upkeepLeases(std::chrono::system_clock::time_point now);
  [[nodiscard]] bool renewLease(State &state,
                                std::chrono::system_clock::time_point now);
  [[nodiscard]] bool live(const State &state) const;
  [[nodiscard]] std::expected<zigzag::vortex::mesh::ReceivedValue,
                              TransferRefusal>
  fetchImage(const AgentCheckpoint &checkpoint) const;
  [[nodiscard]] std::optional<TransferRefusal>
  resumeRefusal(const zigzag::vortex::mesh::ReceivedValue &received,
                const AgentCheckpoint &checkpoint) const;
  [[nodiscard]] static OwnedGraphDims ownedDimsOf(const State &state);
  /// Proof that the ingress and then the health mutex are held, in the order
  /// the lock-order comment above `healthMutex_` states.
  struct HostLocks {
    const std::unique_lock<std::mutex> &ingress;
    const std::unique_lock<std::mutex> &health;
  };
  /// The one computation of the report; every caller states how it got the
  /// locks, so the rules cannot drift between the advisory call and the gate.
  [[nodiscard]] QuiescenceReport quiescenceLocked(const identity::ActorPid &pid,
                                                  const State &state,
                                                  bool arbitrating,
                                                  const HostLocks &locks) const;
  [[nodiscard]] QuiescenceReport quiescenceOf(const identity::ActorPid &pid,
                                              const State &state,
                                              bool arbitrating) const;
  /// Takes both host mutexes, runs the quiescence report and the bound
  /// predicate comparison, and only when all is quiet sets `swapping`, in one
  /// scope: a post is either counted by the report or refused by the flag.
  [[nodiscard]] std::expected<SwapGate, TransferRefusal>
  acquireSwap(const identity::ActorPid &pid, const CompiledProgram &program,
              UpgradeRoute route, bool requirePaused);
  [[nodiscard]] std::set<std::string, std::less<>>
  boundPredicatesLocked(const identity::ActorPid &pid) const;
  void swapPoint(SwapPoint point, const identity::ActorPid &pid) const {
    if (swapObserver_) swapObserver_(point, pid);
  }
  /// Whether the door is closed for @p pid now. Callers hold the ingress
  /// mutex, in the scope that would push.
  [[nodiscard]] bool admissionClosedLocked(const identity::ActorPid &pid) const;
  /// The version an actor runs, when it was compiled in this process.
  [[nodiscard]] const CompiledProgram *
  previousProgram(const State &state) const;
  /// The predicates with a live source binding for @p pid.
  [[nodiscard]] std::set<std::string, std::less<>>
  boundPredicates(const identity::ActorPid &pid) const;
  void drain(State &state, zigzag::vortex::WorkerContext &context,
             std::uint64_t turn, const TurnSpec &spec);
  [[nodiscard]] std::vector<OutboxItem>
  collectOutbox(State &state, zigzag::vortex::WorkerContext &context);
  void spawnChild(State &state, zigzag::vortex::WorkerContext &context,
                  std::uint64_t turn, std::uint64_t &position,
                  const OutboxItem &item);
  void routeEvent(State &state, zigzag::vortex::WorkerContext &context,
                  std::uint64_t turn, std::uint64_t &position,
                  const OutboxItem &item);
  void relay(State &state, zigzag::vortex::WorkerContext &context,
             std::uint64_t turn, std::uint64_t &position,
             const Envelope &received);
  /// Stage one `ActorSend` to a peer; false when it was refused for good.
  bool sendEnvelope(State &state, std::uint64_t turn, std::uint64_t &position,
                    const identity::ActorPid &to, Envelope envelope);
  void onDown(State &state, zigzag::vortex::WorkerContext &context,
              const zigzag::vortex::mesh::ActorMessage &message);
  void stageChildStopping(State &state, std::string_view cause,
                          std::uint64_t position = 0);
  std::expected<std::string, zigzag::vortex::mesh::ActorError>
  fatal(State &state, std::string_view cause);

  [[nodiscard]] std::string floorFor(const State &state,
                                     std::uint64_t turn) const;
  [[nodiscard]] std::optional<zigzag::CellRef>
  innerSpace(const State &state) const;
  [[nodiscard]] bool hasInnerSpace(const State &state) const;
  zigzag::CellRef mintEvent(State &state, const Envelope &envelope,
                            std::string_view space, std::int64_t millis);
  [[nodiscard]] std::optional<identity::ActorPid>
  peerPid(const State &state, std::string_view name) const;
  [[nodiscard]] std::vector<std::string> innerMembers(const State &state) const;
  [[nodiscard]] std::uint64_t counter(const State &state,
                                      std::string_view field) const;
  void setCounter(State &state, std::string_view field, std::uint64_t value);
  void bumpStat(State &state, std::string_view name, std::uint64_t by = 1);
  void flushStats(State &state);
  [[nodiscard]] bool initialized(const State &state) const;
  void liftLimits(zigzag::vortex::WorkerContext &context) const;
  /// Counts at most `ceiling + 1` cells, so admission stays bounded.
  [[nodiscard]] std::size_t epistemicCellsWithin(const State &state,
                                                 std::size_t ceiling) const;
  /// Cells the live profiles may still grow by before their health bound
  /// (design 6.6): `healthBound - health_cells` summed over every profile
  /// that is not a tombstone.
  [[nodiscard]] std::size_t epistemicReserve(const State &state) const;
  /// The admission test run between a turn's halt and its commit (and before
  /// dispatching ledger/verification turns with `netDelta`, `ARCH-4`). Ordinary
  /// entries (ingestion, bookkeeping, a degrade) must fit the ceiling with the
  /// live profiles' reserve; exempt entries (isolate, clear, reset, settle,
  /// any action on a tombstone) only the headroom above it (design 6.6).
  [[nodiscard]] std::optional<std::string>
  admitCells(const State &state, bool exempt, std::size_t netDelta = 0) const;
  [[nodiscard]] SourceHealth readSourceHealth(const State &state,
                                              zigzag::CellRef profile) const;
  /// The state the actor can be read in, or null (`sourceHealth`).
  [[nodiscard]] const State *readableState(const identity::ActorPid &pid) const;
  [[nodiscard]] std::chrono::system_clock::time_point wallNow() const {
    return clock_.wall() + simulatedOffset_;
  }
  /// The steady clock with what `advanceSimulatedTime` has added, so simulated
  /// time moves both clocks and no step is read as a jump of their offset.
  [[nodiscard]] zigzag::vortex::mesh::ActorTime steadyNow() const {
    return clock_.steady() +
           std::chrono::duration_cast<std::chrono::steady_clock::duration>(
               simulatedOffset_);
  }
  [[nodiscard]] std::chrono::system_clock::time_point
  leaseRenewAt(const State &state) const;

  zigzag::vortex::mesh::MeshActorRuntime &runtime_;
  CapabilityIssuer &issuer_;
  AgentProgram &program_;
  std::map<std::string, std::shared_ptr<AgentProgram>, std::less<>> programs_;
  identity::Fingerprint owner_;
  std::string localNode_;
  std::uint64_t epoch_;
  AgentSettings settings_;
  AgentClock clock_;
  TurnObserver observer_;
  IntentionObserver intentionObserver_;
  HostBindings *bindings_{};
  OwnedStateTranslator ownedStateTranslator_{defaultEpistemicTranslator()};
  std::shared_ptr<PostBox> posts_;
  /// Ingress authorization and execution outcomes; never learned state.
  std::shared_ptr<Ingress> ingress_;
  identity::ActorPid hostPid_;
  std::uint64_t launches_{0};
  std::uint64_t hostSends_{0};
  HostSink hostSink_;
  /// What `advanceSimulatedTime` has added to the injected wall clock.
  std::chrono::milliseconds simulatedOffset_{0};
  std::map<std::string, std::unique_ptr<State>> states_;
  std::map<std::string, Outstanding> outstanding_;
  std::vector<identity::ActorPid> needsFirstTurn_;
  std::optional<CheckpointIdentity> checkpointIdentity_;
  std::uint64_t resumes_{0};
  /// Per resumed pid, what the arena does not hold: whether the launcher had
  /// adopted it. Consumed by `prepare`.
  std::map<std::string, bool> resumeAdopted_;
  /// Per resumed pid, the link secrets its checkpoint carried. Consumed by
  /// `prepare`.
  std::map<std::string, std::map<std::string, std::string>> resumeLinks_;
  ResumeGrantProbe resumeGrantProbe_;
  /// Per pid, the refusal that ended its first turn (see `lastRefusal`).
  std::map<std::string, TransferRefusal> lastRefusals_;

  void finishHealthItem(const identity::ActorPid &target,
                        const QueuedHealth &qh, std::string_view code);
  TurnOutcome deliverDeviceReport(State &state, zigzag::CellRef cursor,
                                  const zigzag::vortex::mesh::ActorGrant &grant,
                                  zigzag::vortex::WorkerContext &context,
                                  const QueuedDeviceReport &report);
  void finishDeviceReport(const identity::ActorPid &target,
                          const QueuedDeviceReport &report,
                          std::string_view code);
  TurnOutcome deliverLedger(State &state, zigzag::CellRef cursor,
                            const zigzag::vortex::mesh::ActorGrant &grant,
                            zigzag::vortex::WorkerContext &context,
                            const QueuedLedger &ledger);
  void finishLedger(const identity::ActorPid &target, std::uint64_t id,
                    std::string_view code);
  TurnOutcome deliverGroups(State &state, zigzag::CellRef cursor,
                            const zigzag::vortex::mesh::ActorGrant &grant,
                            zigzag::vortex::WorkerContext &context,
                            const QueuedGroups &groups);
  void finishGroups(const identity::ActorPid &target,
                    const QueuedGroups &groups, std::string_view code);
  TurnOutcome deliverGroupResolve(State &state, zigzag::CellRef cursor,
                                  const zigzag::vortex::mesh::ActorGrant &grant,
                                  zigzag::vortex::WorkerContext &context,
                                  const QueuedGroupResolve &resolve);
  void
  finishGroupResolve(const identity::ActorPid &target, std::uint64_t id,
                     std::expected<DependenceResolution, std::string> result);
  [[nodiscard]] bool wouldChangeHealth(const HealthAction &action,
                                       const SourceHealth &snapshot,
                                       const identity::ActorPid &target,
                                       std::string_view principal) const;

  SwapObserver swapObserver_;
  std::atomic<std::uint64_t> nextHealthCounter_{1};
  /// Lock order: the ingress mutex, then `healthMutex_`, then the post box's.
  /// `revokeHealthGrant`, `acquireSwap` and the health commit scope take the
  /// first two in that order; `observe`, `bindSource` and `retireSource` push
  /// under the ingress mutex; nothing in `agent_executor*.cpp` takes the
  /// ingress mutex while holding either of the others.
  mutable std::mutex healthMutex_;
  std::map<std::uint64_t, std::shared_ptr<PendingHealthRecord>> pendingHealth_;
  std::map<std::string, std::deque<HealthOutcomeRecord>> healthOutcomeRing_;
  /// Per actor, the last `HealthAudit::actionSeq` handed out. Host memory:
  /// it restarts from 1 on a resume, and the instance names the epoch.
  std::map<std::string, std::uint64_t> healthActionSeq_;
  mutable std::mutex auditSinkMutex_;
  HealthAuditSink healthAuditSink_;
  AudienceMint audienceMint_;
  bool warnedHealthBound_{false};
};

} // namespace xanadu::vagent::runtime

#endif // COMMON_XANADU_VAGENT_RUNTIME_AGENT_EXECUTOR_HPP
