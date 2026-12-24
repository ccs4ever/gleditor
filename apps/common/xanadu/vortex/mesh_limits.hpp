/**
 * @file mesh_limits.hpp
 * @brief Every bound of the mesh and actor layer as a `system://settings` row,
 *        the live snapshot the mesh code reads at each check, and the typed
 *        error a refusing bound returns
 *        (design/projects/limits-as-settings.md §1.7, card L5).
 *
 * Standard library only (limit_row.hpp and runtime_limits.hpp are too), so the
 * mesh headers can include it and `limits.hpp` can compose its tables.
 *
 * A mesh object does not copy a value out of its options: it asks
 * `meshLimits()` where it checks, so an object created before a settings edit
 * sees the edited value at its next check. `EngineLimits::applyMesh` is the one
 * writer (`setMeshLimits`); the VortexHost's live reload and every standalone
 * program's start call it. The value is process-wide because the settings
 * store it mirrors is the user's, not an object's.
 *
 * A refusal carries the key of the row as data (`MeshRefusal::limit`,
 * `ActorFault::limit`); nothing matches the key out of the message text.
 */
#ifndef COMMON_XANADU_VORTEX_MESH_LIMITS_HPP
#define COMMON_XANADU_VORTEX_MESH_LIMITS_HPP

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "common/xanadu/limit_row.hpp"
#include "common/xanadu/limit_stop.hpp"
#include "common/xanadu/vortex/runtime_limits.hpp"

namespace zigzag::vortex::mesh {

/// The ceiling of a byte-count row: keeps sums and doubled budgets of byte
/// limits inside 64 bits (a terabyte is no bound any run meets).
inline constexpr std::int64_t kByteCeiling = std::int64_t{1} << 40;
/// The ceiling of a duration row in milliseconds: 49 days, so a deadline added
/// to a monotonic clock cannot overflow it.
inline constexpr std::int64_t kMillisecondCeiling = 0xFFFF'FFFF;

/// The keys of the mesh rows, each written once and used by both the row and
/// the refusal that names it.
namespace limit {
inline constexpr std::string_view actorMaxActors = "mesh.actor.max_actors";
inline constexpr std::string_view actorMaxMailbox =
    "mesh.actor.max_mailbox_messages";
inline constexpr std::string_view actorMaxRemembered =
    "mesh.actor.max_remembered_messages";
inline constexpr std::string_view actorMaxDeliveries =
    "mesh.actor.max_outstanding_deliveries";
inline constexpr std::string_view actorMaxMonitors = "mesh.actor.max_monitors";
inline constexpr std::string_view actorMaxGrantOutput =
    "mesh.actor.max_grant_output_bytes";
inline constexpr std::string_view actorHeartbeat =
    "mesh.actor.heartbeat_interval_ms";
inline constexpr std::string_view actorLease = "mesh.actor.lease_ms";
inline constexpr std::string_view actorHeartbeatSamples =
    "mesh.actor.max_heartbeat_samples";

inline constexpr std::string_view hostMaxRequests = "mesh.host.max_requests";
inline constexpr std::string_view hostMaxCommands = "mesh.host.max_commands";
inline constexpr std::string_view hostMaxWorkers =
    "mesh.host.max_workers_per_job";
inline constexpr std::string_view hostMaxInbound = "mesh.host.max_inbound_jobs";
inline constexpr std::string_view hostTick       = "mesh.host.tick_ms";
inline constexpr std::string_view hostRetry      = "mesh.host.retry_ms";
inline constexpr std::string_view hostLease      = "mesh.host.lease_timeout_ms";
inline constexpr std::string_view hostHeartbeat =
    "mesh.host.heartbeat_interval_ms";
inline constexpr std::string_view hostMaxAttempts = "mesh.host.max_attempts";
inline constexpr std::string_view hostCredits     = "mesh.host.worker_credits";

inline constexpr std::string_view jobMaxQueued   = "mesh.job.max_queued";
inline constexpr std::string_view jobMaxRetained = "mesh.job.max_retained";
inline constexpr std::string_view jobMaxProgram  = "mesh.job.max_program_bytes";
inline constexpr std::string_view jobMaxEnvelope =
    "mesh.job.max_envelope_bytes";

inline constexpr std::string_view transportMetadataTimeout =
    "mesh.transport.metadata_timeout_ms";
inline constexpr std::string_view transportMaxEvents =
    "mesh.transport.max_actor_events";
inline constexpr std::string_view transportMaxBytes =
    "mesh.transport.max_actor_bytes";
inline constexpr std::string_view transportMaxPeers =
    "mesh.transport.max_peer_hints";
inline constexpr std::string_view transportMaxDedupe =
    "mesh.transport.max_dedupe_keys";
inline constexpr std::string_view transportHighWater =
    "mesh.transport.socket_hwm";
inline constexpr std::string_view transportMaxLaneQueue =
    "mesh.transport.max_lane_queue";
inline constexpr std::string_view transportMaxFrames =
    "mesh.transport.max_frames_per_poll";

inline constexpr std::string_view syntaxMaxBytes   = "mesh.syntax.max_bytes";
inline constexpr std::string_view syntaxMaxTokens  = "mesh.syntax.max_tokens";
inline constexpr std::string_view syntaxMaxNesting = "mesh.syntax.max_nesting";
inline constexpr std::string_view syntaxMaxArtifactNesting =
    "mesh.syntax.max_artifact_nesting";
inline constexpr std::string_view syntaxMaxDimensionName =
    "mesh.syntax.max_dimension_name_bytes";

inline constexpr std::string_view valueMaxManifest =
    "mesh.value.max_manifest_bytes";
inline constexpr std::string_view valueMaxPayload =
    "mesh.value.max_payload_bytes";
inline constexpr std::string_view valueMaxOperations =
    "mesh.value.max_operations";

inline constexpr std::string_view resultMaxItems = "mesh.result.max_items";
inline constexpr std::string_view resultMaxRelations =
    "mesh.result.max_metadata_relations";
inline constexpr std::string_view resultMaxText =
    "mesh.result.max_metadata_text_bytes";

inline constexpr std::string_view checkpointMaxBytes =
    "mesh.checkpoint.max_continuation_bytes";
inline constexpr std::string_view checkpointMaxRecords =
    "mesh.checkpoint.max_records";

inline constexpr std::string_view lensTimeout = "mesh.lens.request_timeout_ms";
inline constexpr std::string_view lensDepth   = "mesh.lens.frontier_depth";

inline constexpr std::string_view cliMaxConfig = "mesh.cli.max_config_bytes";
inline constexpr std::string_view cliMaxCredential =
    "mesh.cli.max_credential_bytes";
inline constexpr std::string_view cliMaxRun = "mesh.cli.max_run_seconds";
} // namespace limit

/// A mesh refusal in the mesh layer's own error type: the message every
/// string error here always had, plus, when a limit row stopped the work, that
/// row's key as data. It is-a `std::string` so every reader of the message
/// is unchanged; the key is `limit`, never matched out of the text.
struct MeshRefusal : std::string {
  /// The `system://settings` key of the row that stopped the work, or empty
  /// when the refusal is not a limit.
  std::string_view limit;

  MeshRefusal(std::string message) : std::string(std::move(message)) {}
  MeshRefusal(const char *message) : std::string(message) {}
  MeshRefusal(std::string message, const std::string_view key)
      : std::string(std::move(message)), limit(key) {}
};

/// A byte bound handed to a helper that does not know which row it is: the
/// number, and the key of the row it came from (empty for a bound that is not
/// a row), so the helper's refusal names the row.
struct ByteBudget {
  /// Bytes the helper may still take.
  std::uint64_t bytes;
  std::string_view limit{};
  /// The row's whole value, which `bytes` is the unspent part of.
  std::uint64_t row;
  constexpr ByteBudget(const std::uint64_t count,
                       const std::string_view key = {}) noexcept
      : bytes(count), limit(key), row(count) {}
  constexpr ByteBudget(const std::uint64_t count, const std::string_view key,
                       const std::uint64_t whole) noexcept
      : bytes(count), limit(key), row(whole) {}
};

/// The refusal of a helper that was given @p budget and found the work over
/// it: names the row when the budget came from one, else just @p what.
[[nodiscard]] MeshRefusal overBudget(ByteBudget budget, std::string_view what);

/// A refusal by the row @p key (@p value is the row in force): @p what plain,
/// with the key as data. Where a program prints it, `xanadu::namingTheRow`
/// adds the row, its value and how to raise it, as for a VM stop.
[[nodiscard]] MeshRefusal limitStop(std::string_view key, std::int64_t value,
                                    std::string_view what);

/// A limit stop thrown from inside a decoder or validator that reports by
/// exception, carrying the row's key so the catch that turns it into a
/// `MeshRefusal` keeps it as data.
struct LimitStopError : std::runtime_error {
  std::string_view limit;
  explicit LimitStopError(const MeshRefusal &stop)
      : std::runtime_error(stop), limit(stop.limit) {}
};

/// The `MeshRefusal` of a caught exception: a `LimitStopError` keeps its key.
[[nodiscard]] inline MeshRefusal meshErrorOf(const std::exception &error) {
  if (const auto *stop = dynamic_cast<const LimitStopError *>(&error)) {
    return {stop->what(), stop->limit};
  }
  // Any other bound that is a settings row (a parser's nesting) names its row
  // by the type it was thrown as, never by its message.
  if (const auto key = xanadu::limitKeyOf(error))
    return MeshRefusal{std::string{error.what()}, *key};
  return MeshRefusal{std::string{error.what()}};
}

/// How many times a row refused something that had no error to return (a
/// frame dropped from a full inbox, a send onto a full lane queue).
struct LimitStopCount {
  std::string_view limit;
  std::uint64_t count;
  bool operator==(const LimitStopCount &) const = default;
};

/// A thread-safe tally of silent refusals, per row key, for a component whose
/// callers get a `bool` or nothing back.
class LimitStopLog {
public:
  /// Counts one refusal by the row @p key.
  void record(std::string_view key);
  /// What has been refused so far, in key order.
  [[nodiscard]] std::vector<LimitStopCount> snapshot() const;

private:
  mutable std::mutex mutex_;
  std::map<std::string_view, std::uint64_t> counts_;
};

// ---------------------------------------------------------------------------
// Actors: `MeshActorRuntime` (mesh_actor.hpp)
// ---------------------------------------------------------------------------

/// What one actor runtime may hold, queue and wait for.
struct ActorLimits {
  std::size_t maxActors{128};
  std::size_t maxMailboxMessages{128};
  std::size_t maxRememberedMessages{4096};
  std::size_t maxOutstandingDeliveries{4096};
  std::size_t maxMonitors{4096};
  /// What a grant may ask for as one actor's output bytes.
  std::size_t maxGrantOutputBytes{32'768};
  std::uint32_t heartbeatIntervalMs{1000};
  std::uint32_t leaseMs{60'000};
  /// Heartbeat intervals kept per monitor for the failure detector.
  std::size_t maxHeartbeatSamples{64};
  bool operator==(const ActorLimits &) const = default;
};

inline constexpr std::array kActorLimitRows{
    xanadu::limitRow<&ActorLimits::maxActors>(
        limit::actorMaxActors, "actors",
        "actors one mesh runtime may host at once; a spawn past it is refused "
        "with a resource limit"),
    xanadu::limitRow<&ActorLimits::maxMailboxMessages>(
        limit::actorMaxMailbox, "messages",
        "messages one actor's mailbox may queue; a delivery past it is "
        "refused as mailbox full"),
    xanadu::limitRow<&ActorLimits::maxRememberedMessages>(
        limit::actorMaxRemembered, "messages",
        "delivered request ids one actor remembers for duplicate detection; "
        "past it a delivery is refused as mailbox full",
        "memory is linear in the count per actor"),
    xanadu::limitRow<&ActorLimits::maxOutstandingDeliveries>(
        limit::actorMaxDeliveries, "deliveries",
        "sent messages the runtime tracks until they are acknowledged"),
    xanadu::limitRow<&ActorLimits::maxMonitors>(
        limit::actorMaxMonitors, "monitors",
        "monitored actors, and watchers per monitored actor, the runtime "
        "tracks"),
    xanadu::limitRow<&ActorLimits::maxGrantOutputBytes>(
        limit::actorMaxGrantOutput, "bytes",
        "output bytes one actor grant may ask for; a larger grant is not "
        "authorised",
        "", {.max = kByteCeiling}),
    xanadu::limitRow<&ActorLimits::heartbeatIntervalMs>(
        limit::actorHeartbeat, "milliseconds",
        "the heartbeat interval a monitor assumes before it has seen two", "",
        {.max = kMillisecondCeiling}),
    xanadu::limitRow<&ActorLimits::leaseMs>(
        limit::actorLease, "milliseconds",
        "how long after its last heartbeat a monitored actor is presumed "
        "gone",
        "", {.max = kMillisecondCeiling}),
    xanadu::limitRow<&ActorLimits::maxHeartbeatSamples>(
        limit::actorHeartbeatSamples, "intervals",
        "heartbeat intervals one monitor keeps for its failure detector"),
};

// ---------------------------------------------------------------------------
// Host: `MeshHost` (mesh_host.hpp)
// ---------------------------------------------------------------------------

/// What one mesh host admits and how long it waits.
struct HostLimits {
  std::size_t maxRequests{128};
  std::size_t maxCommands{128};
  std::size_t maxWorkersPerJob{16};
  std::size_t maxInboundJobs{128};
  std::uint32_t tickMs{10};
  std::uint32_t retryMs{1000};
  std::uint32_t leaseTimeoutMs{5000};
  std::uint32_t heartbeatIntervalMs{250};
  std::size_t maxAttempts{3};
  std::uint64_t workerCredits{4};
  bool operator==(const HostLimits &) const = default;
};

inline constexpr std::array kHostLimitRows{
    xanadu::limitRow<&HostLimits::maxRequests>(
        limit::hostMaxRequests, "jobs",
        "futures a host holds snapshots of; a dispatch past it is refused"),
    xanadu::limitRow<&HostLimits::maxCommands>(
        limit::hostMaxCommands, "commands",
        "queued dispatches, and queued owner requests, a host holds"),
    xanadu::limitRow<&HostLimits::maxWorkersPerJob>(
        limit::hostMaxWorkers, "workers",
        "worker grants one dispatched job may name"),
    xanadu::limitRow<&HostLimits::maxInboundJobs>(
        limit::hostMaxInbound, "jobs",
        "announced jobs a host accepts to work on at once"),
    xanadu::limitRow<&HostLimits::tickMs>(
        limit::hostTick, "milliseconds",
        "the longest the host's owner thread sleeps between polls",
        "a smaller tick polls the transport more often",
        {.max = kMillisecondCeiling}),
    xanadu::limitRow<&HostLimits::retryMs>(
        limit::hostRetry, "milliseconds",
        "the wait before a spawn request is sent to a worker again", "",
        {.max = kMillisecondCeiling}),
    xanadu::limitRow<&HostLimits::leaseTimeoutMs>(
        limit::hostLease, "milliseconds",
        "how long a worker's lease on a frontier task lasts without a "
        "heartbeat before the task is re-sent",
        "", {.max = kMillisecondCeiling}),
    xanadu::limitRow<&HostLimits::heartbeatIntervalMs>(
        limit::hostHeartbeat, "milliseconds",
        "the interval at which a worker reports that a job is alive", "",
        {.max = kMillisecondCeiling}),
    xanadu::limitRow<&HostLimits::maxAttempts>(
        limit::hostMaxAttempts, "attempts",
        "times one frontier task is sent to a worker before it is "
        "dead-lettered"),
    xanadu::limitRow<&HostLimits::workerCredits>(
        limit::hostCredits, "credits",
        "tasks a worker may hold at once before it must return one"),
};

// ---------------------------------------------------------------------------
// Jobs: `FutureScheduler` (mesh_jobs.hpp)
// ---------------------------------------------------------------------------

/// What one job worker queues, retains and reads.
struct JobLimits {
  std::size_t maxQueued{64};
  std::size_t maxRetained{1024};
  std::size_t maxProgramBytes{1024 * 1024};
  std::size_t maxEnvelopeBytes{16 * 1024};
  bool operator==(const JobLimits &) const = default;
};

inline constexpr std::array kJobLimitRows{
    xanadu::limitRow<&JobLimits::maxQueued>(
        limit::jobMaxQueued, "jobs",
        "admitted jobs a worker queues; a submit past it is refused"),
    xanadu::limitRow<&JobLimits::maxRetained>(
        limit::jobMaxRetained, "jobs",
        "finished and queued jobs a worker retains for polling"),
    xanadu::limitRow<&JobLimits::maxProgramBytes>(
        limit::jobMaxProgram, "bytes",
        "the size of a job's program; a larger program is not run", "",
        {.max = kByteCeiling}),
    xanadu::limitRow<&JobLimits::maxEnvelopeBytes>(
        limit::jobMaxEnvelope, "bytes",
        "the size of an encoded job or grant envelope", "",
        {.max = kByteCeiling}),
};

// ---------------------------------------------------------------------------
// Transport: `MeshSwarmTransport` (mesh_swarm.hpp)
// ---------------------------------------------------------------------------

/// What the swarm transport buffers, remembers and waits for.
struct TransportLimits {
  std::uint32_t metadataTimeoutMs{60'000};
  std::size_t maxActorEvents{256};
  std::size_t maxActorBytes{4 * 1024 * 1024};
  std::size_t maxPeerHints{64};
  std::size_t maxDedupeKeys{4096};
  /// ZeroMQ high-water mark of each direct socket, in messages. A socket that
  /// exists keeps the mark it was made with; a peer first met after an edit
  /// gets the edited one.
  std::uint32_t socketHighWaterMark{1024};
  std::size_t maxLaneQueue{256};
  std::size_t maxFramesPerPoll{64};
  bool operator==(const TransportLimits &) const = default;
};

inline constexpr std::array kTransportLimitRows{
    xanadu::limitRow<&TransportLimits::metadataTimeoutMs>(
        limit::transportMetadataTimeout, "milliseconds",
        "how long a transport waits for a torrent's metadata before "
        "giving up on it",
        "", {.max = kMillisecondCeiling}),
    xanadu::limitRow<&TransportLimits::maxActorEvents>(
        limit::transportMaxEvents, "messages",
        "received actor messages the inbox holds before it drops one"),
    xanadu::limitRow<&TransportLimits::maxActorBytes>(
        limit::transportMaxBytes, "bytes",
        "received actor message bytes the inbox holds before it drops one", "",
        {.max = kByteCeiling}),
    xanadu::limitRow<&TransportLimits::maxPeerHints>(
        limit::transportMaxPeers, "peers",
        "peer address hints a transport accepts"),
    xanadu::limitRow<&TransportLimits::maxDedupeKeys>(
        limit::transportMaxDedupe, "frames",
        "direct frames remembered to drop a duplicate; the oldest is "
        "forgotten past it"),
    xanadu::limitRow<&TransportLimits::socketHighWaterMark>(
        limit::transportHighWater, "messages",
        "queued messages a direct socket holds per peer; applies to a "
        "socket made after the edit",
        "", {.max = 1 << 30}),
    xanadu::limitRow<&TransportLimits::maxLaneQueue>(
        limit::transportMaxLaneQueue, "frames",
        "frames queued for one peer's lane before a send is refused"),
    xanadu::limitRow<&TransportLimits::maxFramesPerPoll>(
        limit::transportMaxFrames, "frames",
        "direct frames one poll reads before it returns"),
};

// ---------------------------------------------------------------------------
// Source and artifact syntax: `evaluate` (mesh_evaluator.hpp)
// ---------------------------------------------------------------------------

/// Parsing has its own structural ceilings before recursive AST consumers run.
/// `artifactNodes` (cells, and instructions, one sealed artifact may hold;
/// decode memory is linear in it) is the module ABI's
/// `vortex.mesh.max_artifact_nodes` row (RuntimeLimits): it follows that row
/// when the limits are applied and has no row of its own.
struct SyntaxLimits {
  std::size_t bytes{1024 * 1024};
  std::size_t tokens{512};
  std::size_t nesting{64};
  std::size_t artifactNodes{
      zigzag::vortex::RuntimeLimits{}.meshMaxArtifactNodes};
  std::size_t artifactNesting{16};
  std::size_t dimensionNameBytes{256};
  bool operator==(const SyntaxLimits &) const = default;
};

inline constexpr std::array kSyntaxLimitRows{
    xanadu::limitRow<&SyntaxLimits::bytes>(
        limit::syntaxMaxBytes, "bytes",
        "the size of a mesh program source or sealed artifact", "",
        {.max = kByteCeiling}),
    xanadu::limitRow<&SyntaxLimits::tokens>(
        limit::syntaxMaxTokens, "tokens",
        "tokens a source frontend may count in one mesh program"),
    xanadu::limitRow<&SyntaxLimits::nesting>(
        limit::syntaxMaxNesting, "levels",
        "nesting depth a source frontend may accept in one mesh program"),
    xanadu::limitRow<&SyntaxLimits::artifactNesting>(
        limit::syntaxMaxArtifactNesting, "levels",
        "container nesting one sealed artifact may have; the decoder "
        "recurses, so it is bounded by the bencode decoder's own depth",
        "native stack grows with the depth",
        xanadu::nativeDepthBounds(2048, 0, 128)),
    xanadu::limitRow<&SyntaxLimits::dimensionNameBytes>(
        limit::syntaxMaxDimensionName, "bytes",
        "the length of a dimension name in a sealed artifact"),
};

// ---------------------------------------------------------------------------
// Published values: `publishValue`, `receiveValue`, ... (mesh_value.hpp)
// ---------------------------------------------------------------------------

/// What one published value may weigh.
struct ValueLimits {
  std::size_t manifestBytes{4 * 1024 * 1024};
  std::uint64_t payloadBytes{64 * 1024 * 1024};
  std::uint32_t operations{65536};
  bool operator==(const ValueLimits &) const = default;
};

inline constexpr std::array kValueLimitRows{
    xanadu::limitRow<&ValueLimits::manifestBytes>(
        limit::valueMaxManifest, "bytes",
        "the size of a published value's manifest", "", {.max = kByteCeiling}),
    xanadu::limitRow<&ValueLimits::payloadBytes>(
        limit::valueMaxPayload, "bytes",
        "the size of a published value's history and payloads together", "",
        {.max = kByteCeiling}),
    xanadu::limitRow<&ValueLimits::operations>(
        limit::valueMaxOperations, "operations",
        "operations (and labelled cells) one published value may carry"),
};

// ---------------------------------------------------------------------------
// Result reading: `readResultCells` (mesh_result.hpp)
// ---------------------------------------------------------------------------

/// What reading one result graph may touch.
struct ResultReadLimits {
  std::size_t maxItems{100'000};
  std::size_t maxMetadataRelations{1'000'000};
  std::size_t maxMetadataTextBytes{16 * 1024 * 1024};
  bool operator==(const ResultReadLimits &) const = default;
};

inline constexpr std::array kResultLimitRows{
    xanadu::limitRow<&ResultReadLimits::maxItems>(
        limit::resultMaxItems, "items",
        "items one mesh result may list; a longer list is refused"),
    xanadu::limitRow<&ResultReadLimits::maxMetadataRelations>(
        limit::resultMaxRelations, "relations",
        "relations the metadata of one result may be read through"),
    xanadu::limitRow<&ResultReadLimits::maxMetadataTextBytes>(
        limit::resultMaxText, "bytes",
        "text bytes the metadata of one result may be read through", "",
        {.max = kByteCeiling}),
};

// ---------------------------------------------------------------------------
// Checkpoints: `encodeContinuation`, `decodeContinuation`
// ---------------------------------------------------------------------------

/// What one actor continuation may weigh.
struct CheckpointLimits {
  std::size_t maxContinuationBytes{4 * 1024 * 1024};
  std::size_t maxRecords{4096};
  bool operator==(const CheckpointLimits &) const = default;
};

inline constexpr std::array kCheckpointLimitRows{
    xanadu::limitRow<&CheckpointLimits::maxContinuationBytes>(
        limit::checkpointMaxBytes, "bytes",
        "the encoded size of one actor continuation", "",
        {.max = kByteCeiling}),
    xanadu::limitRow<&CheckpointLimits::maxRecords>(
        limit::checkpointMaxRecords, "records",
        "completed-delivery records one continuation decodes by default"),
};

// ---------------------------------------------------------------------------
// Lens channel: `MeshLensChannel` (mesh_lens_channel.hpp)
// ---------------------------------------------------------------------------

/// How long a proxy cell waits and how far it looks ahead.
struct LensLimits {
  std::uint32_t requestTimeoutMs{500};
  std::uint32_t frontierDepth{2};
  bool operator==(const LensLimits &) const = default;
};

inline constexpr std::array kLensLimitRows{
    xanadu::limitRow<&LensLimits::requestTimeoutMs>(
        limit::lensTimeout, "milliseconds",
        "how long a resolving proxy waits for its peer before it is "
        "disconnected",
        "", {.max = kMillisecondCeiling}),
    xanadu::limitRow<&LensLimits::frontierDepth>(
        limit::lensDepth, "levels",
        "how many levels a frontier expansion requests ahead of the cursor"),
};

// ---------------------------------------------------------------------------
// Command line: `runMeshCommand` (mesh_cli.hpp)
// ---------------------------------------------------------------------------

/// What the mesh command reads and how long it runs.
struct CliLimits {
  std::size_t maxConfigBytes{65536};
  std::size_t maxCredentialBytes{1024 * 1024};
  std::uint32_t maxRunSeconds{86'400};
  bool operator==(const CliLimits &) const = default;
};

inline constexpr std::array kCliLimitRows{
    xanadu::limitRow<&CliLimits::maxConfigBytes>(
        limit::cliMaxConfig, "bytes",
        "the size of a mesh deployment configuration file", "",
        {.max = kByteCeiling}),
    xanadu::limitRow<&CliLimits::maxCredentialBytes>(
        limit::cliMaxCredential, "bytes",
        "the size of a delegation certificate or master file", "",
        {.max = kByteCeiling}),
    xanadu::limitRow<&CliLimits::maxRunSeconds>(
        limit::cliMaxRun, "seconds",
        "the longest a mesh command may be told to run"),
};

// ---------------------------------------------------------------------------
// The live snapshot
// ---------------------------------------------------------------------------

/// Every mesh limit in force. One member per group above.
struct MeshLimits {
  ActorLimits actor{};
  HostLimits host{};
  JobLimits job{};
  TransportLimits transport{};
  SyntaxLimits syntax{};
  ValueLimits value{};
  ResultReadLimits result{};
  CheckpointLimits checkpoint{};
  LensLimits lens{};
  CliLimits cli{};
  bool operator==(const MeshLimits &) const = default;
};

/// The limits in force now, a snapshot that stays valid while a later edit
/// replaces it. Read where a bound is checked, never cached in an object.
/// Thread-safe.
[[nodiscard]] std::shared_ptr<const MeshLimits> meshLimits();
/// Replaces the limits in force. Thread-safe; a check already under way
/// finishes on the snapshot it took.
void setMeshLimits(MeshLimits limits);

/// The compiled defaults of every group, for a test to compare against.
[[nodiscard]] inline const MeshLimits &meshDefaults() {
  static const MeshLimits defaults{};
  return defaults;
}

/// Puts @p limits in force and restores what was in force when it goes. For a
/// test that edits a limit, so the next test starts from where this one found
/// the process.
class ScopedMeshLimits {
public:
  explicit ScopedMeshLimits(MeshLimits limits);
  ScopedMeshLimits(const ScopedMeshLimits &)            = delete;
  ScopedMeshLimits &operator=(const ScopedMeshLimits &) = delete;
  ~ScopedMeshLimits();

private:
  std::shared_ptr<const MeshLimits> previous_;
};

} // namespace zigzag::vortex::mesh

#endif // COMMON_XANADU_VORTEX_MESH_LIMITS_HPP
