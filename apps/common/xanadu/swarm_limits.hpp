/**
 * @file swarm_limits.hpp
 * @brief The bounds of the BitTorrent session, its peers and rendezvous, its
 *        waits and the bencode decoder as `system://settings` rows, and the
 *        snapshot their readers consult
 *        (design/projects/limits-as-settings.md §1.9, card L7).
 *
 * Standard library only, so `swarm.cpp`, `swarm.hpp` and `bencode.cpp` can
 * include it and `limits.hpp` can compose its tables.
 *
 * **Not here, on purpose.** Nothing a peer must agree with another peer on is a
 * row: BEP 3, 10 and 46 sizes, the extension message ids and the 64 KiB Merkle
 * piece are protocol. These rows are local resource and retry policy only: how
 * many connections this session opens, how long it waits, how deep a decoder
 * will recurse. Two machines with different values still interoperate.
 *
 * **When an edit applies.** `swarm.session.max_connections`,
 * `max_remembered_peers`... each row's notes say. In short: the rows that
 * reach libtorrent through its session settings (`max_connections`,
 * `dht_packets_per_second`, `max_reconnect_failures`, `reconnect_min_seconds`)
 * apply to a session started after the edit; the rendezvous intervals, the
 * peer-connect retry, the remembered-peer and topic-connection counts are read
 * at each pump and apply at once; `swarm.wait.*` and
 * `max_publication_topics` are the defaults of `SwarmContentSource::Options`,
 * read when the options are made; `swarm.bencode.max_depth` is read at each
 * decode.
 *
 * **Hostile input.** The connection, remembered-peer, topic, DHT-rate and
 * bencode rows bound what an untrusted peer can make this machine hold, so
 * each has a finite `max` (sixteen times the default; four times for the
 * recursion depth, which costs stack and not memory).
 */
#ifndef COMMON_XANADU_SWARM_LIMITS_HPP
#define COMMON_XANADU_SWARM_LIMITS_HPP

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <utility>

#include "common/xanadu/limit_row.hpp"
#include "common/xanadu/live_limits.hpp"

namespace xanadu {

/// The ceiling of a duration row in seconds: a day.
inline constexpr std::int64_t kSwarmSecondsCeiling = 86'400;

/// The keys of the swarm rows, each written once and used by both the row and
/// the refusal that names it.
namespace swarm_key {
inline constexpr std::string_view maxConnections =
    "swarm.session.max_connections";
inline constexpr std::string_view maxRememberedPeers =
    "swarm.session.max_remembered_peers";
inline constexpr std::string_view maxPublicationTopics =
    "swarm.session.max_publication_topics";
inline constexpr std::string_view topicConnections =
    "swarm.session.publication_topic_connections";
inline constexpr std::string_view dhtPackets =
    "swarm.session.dht_packets_per_second";

inline constexpr std::string_view reconnectFailures =
    "swarm.peer.max_reconnect_failures";
inline constexpr std::string_view reconnectMinSeconds =
    "swarm.peer.reconnect_min_seconds";
inline constexpr std::string_view connectRetry = "swarm.peer.connect_retry_ms";

inline constexpr std::string_view earlyWindow =
    "swarm.rendezvous.early_window_ms";
inline constexpr std::string_view earlyInterval =
    "swarm.rendezvous.early_interval_ms";
inline constexpr std::string_view steadyInterval =
    "swarm.rendezvous.steady_interval_ms";
inline constexpr std::string_view nameRetry =
    "swarm.rendezvous.mutable_name_retry_ms";

inline constexpr std::string_view readTimeout = "swarm.wait.read_timeout_ms";
inline constexpr std::string_view metadataTimeout =
    "swarm.wait.metadata_timeout_ms";

inline constexpr std::string_view bencodeDepth = "swarm.bencode.max_depth";
} // namespace swarm_key

/// The session's size: connections, remembered peers, topics.
struct SwarmSessionLimits {
  std::uint32_t maxConnections{128};
  std::size_t maxRememberedPeers{128};
  std::size_t maxPublicationTopics{128};
  std::uint32_t publicationTopicConnections{16};
  std::uint32_t dhtPacketsPerSecond{5};
  bool operator==(const SwarmSessionLimits &) const = default;
};

/// How a peer that failed is retried.
struct SwarmPeerLimits {
  std::uint32_t maxReconnectFailures{31};
  std::uint32_t reconnectMinSeconds{1};
  std::uint32_t connectRetryMs{250};
  bool operator==(const SwarmPeerLimits &) const = default;
};

/// How often the swarm looks for peers of a topic, and for a mutable name.
struct SwarmRendezvousLimits {
  std::uint32_t earlyWindowMs{30'000};
  std::uint32_t earlyIntervalMs{2000};
  std::uint32_t steadyIntervalMs{60'000};
  std::uint32_t mutableNameRetryMs{2000};
  bool operator==(const SwarmRendezvousLimits &) const = default;
};

/// How long a read waits for pieces and a magnet for its metadata.
struct SwarmWaitLimits {
  std::uint32_t readTimeoutMs{30'000};
  std::uint32_t metadataTimeoutMs{60'000};
  bool operator==(const SwarmWaitLimits &) const = default;
};

/// How deep the bencode decoder recurses into bytes from a peer.
struct BencodeLimits {
  std::size_t maxDepth{128};
  bool operator==(const BencodeLimits &) const = default;
};

namespace detail {
inline constexpr LimitBounds kSwarmDurationMs{.max = kDurationCeilingMs};
inline constexpr LimitBounds kSwarmDurationSeconds{.max = kSwarmSecondsCeiling};
/// Recursion costs stack, not memory: four times the default, as for the
/// other native-recursion rows.
inline constexpr std::int64_t kRecursionFactor     = 4;
inline constexpr std::int64_t kBencodeDepthDefault = 128;
inline constexpr std::string_view kSessionRule =
    "read when a session starts; an edit reaches a session started after it";
inline constexpr std::string_view kLiveRule =
    "read at each pump; an edit applies at once";
inline constexpr std::string_view kOptionsRule =
    "the default of SwarmContentSource::Options, read when the options are "
    "made";
} // namespace detail

inline constexpr std::array kSwarmSessionLimitRows{
    limitRow<&SwarmSessionLimits::maxConnections>(
        swarm_key::maxConnections, "connections",
        "connections the BitTorrent session keeps open at once, to peers and "
        "to rendezvous nodes together; further peers wait",
        detail::kSessionRule, hostileBounds(128)),
    limitRow<&SwarmSessionLimits::maxRememberedPeers>(
        swarm_key::maxRememberedPeers, "peers",
        "peers one torrent's wanted list remembers to connect to; a peer "
        "heard of past it is forgotten until the list has room",
        detail::kLiveRule, hostileBounds(128)),
    limitRow<&SwarmSessionLimits::maxPublicationTopics>(
        swarm_key::maxPublicationTopics, "topics",
        "publication topics one session tracks for rendezvous; a topic past "
        "it is refused",
        detail::kOptionsRule, hostileBounds(128)),
    limitRow<&SwarmSessionLimits::publicationTopicConnections>(
        swarm_key::topicConnections, "connections",
        "peers one publication topic's rendezvous connects to when it looks "
        "for the publication",
        detail::kLiveRule, hostileBounds(16)),
    limitRow<&SwarmSessionLimits::dhtPacketsPerSecond>(
        swarm_key::dhtPackets, "packets per second",
        "DHT packets one remote address may send in a second before the "
        "session drops the rest; a lower row is safer against floods",
        detail::kOptionsRule, hostileBounds(5)),
};

inline constexpr std::array kSwarmPeerLimitRows{
    limitRow<&SwarmPeerLimits::maxReconnectFailures>(
        swarm_key::reconnectFailures, "failures",
        "failed connection attempts to one peer before the session stops "
        "trying it",
        detail::kSessionRule, hostileBounds(31)),
    limitRow<&SwarmPeerLimits::reconnectMinSeconds>(
        swarm_key::reconnectMinSeconds, "seconds",
        "the shortest wait before a failed peer is tried again; short, so a "
        "simultaneous open or a restarted peer is retried within a second",
        detail::kSessionRule, detail::kSwarmDurationSeconds),
    limitRow<&SwarmPeerLimits::connectRetryMs>(
        swarm_key::connectRetry, "milliseconds",
        "the shortest wait between two attempts to connect the same named "
        "peer",
        detail::kLiveRule, detail::kSwarmDurationMs),
};

inline constexpr std::array kSwarmRendezvousLimitRows{
    limitRow<&SwarmRendezvousLimits::earlyWindowMs>(
        swarm_key::earlyWindow, "milliseconds",
        "how long after a torrent starts the swarm looks for peers at the "
        "early interval",
        detail::kLiveRule, detail::kSwarmDurationMs),
    limitRow<&SwarmRendezvousLimits::earlyIntervalMs>(
        swarm_key::earlyInterval, "milliseconds",
        "time between rendezvous lookups while a torrent is new",
        detail::kLiveRule, detail::kSwarmDurationMs),
    limitRow<&SwarmRendezvousLimits::steadyIntervalMs>(
        swarm_key::steadyInterval, "milliseconds",
        "time between rendezvous lookups once a torrent is no longer new",
        detail::kLiveRule, detail::kSwarmDurationMs),
    limitRow<&SwarmRendezvousLimits::mutableNameRetryMs>(
        swarm_key::nameRetry, "milliseconds",
        "time between two lookups of a mutable name that has not resolved",
        detail::kLiveRule, detail::kSwarmDurationMs),
};

inline constexpr std::array kSwarmWaitLimitRows{
    limitRow<&SwarmWaitLimits::readTimeoutMs>(
        swarm_key::readTimeout, "milliseconds",
        "how long a content read waits for the pieces it needs before it "
        "gives up",
        detail::kOptionsRule, detail::kSwarmDurationMs),
    limitRow<&SwarmWaitLimits::metadataTimeoutMs>(
        swarm_key::metadataTimeout, "milliseconds",
        "how long a magnet link waits for its torrent's metadata before it "
        "gives up",
        detail::kOptionsRule, detail::kSwarmDurationMs),
};

inline constexpr std::array kBencodeLimitRows{
    limitRow<&BencodeLimits::maxDepth>(
        swarm_key::bencodeDepth, "levels",
        "nesting levels the bencode decoder follows in bytes from a peer; "
        "deeper input is refused",
        "read at each decode; a setting cannot exceed four times the default "
        "because each level is native recursion",
        {.min = 1,
         .max = detail::kBencodeDepthDefault * detail::kRecursionFactor}),
};

/// Every swarm limit in force for the process.
struct SwarmLimits {
  SwarmSessionLimits session{};
  SwarmPeerLimits peer{};
  SwarmRendezvousLimits rendezvous{};
  SwarmWaitLimits wait{};
  BencodeLimits bencode{};
  bool operator==(const SwarmLimits &) const = default;
};

/// The process-wide holder of the limits in force.
[[nodiscard]] inline LiveLimits<SwarmLimits> &liveSwarmLimits() {
  static LiveLimits<SwarmLimits> live;
  return live;
}
/// The limits in force now; read where a bound is checked.
[[nodiscard]] inline const SwarmLimits &swarmLimits() noexcept {
  return liveSwarmLimits().get();
}
/// Replaces the limits in force. Thread-safe.
inline void setSwarmLimits(SwarmLimits limits) {
  liveSwarmLimits().publish(std::move(limits));
}

/// Puts @p limits in force and restores what was in force when it goes.
class ScopedSwarmLimits {
public:
  explicit ScopedSwarmLimits(SwarmLimits limits)
      : scope_(liveSwarmLimits(), std::move(limits)) {}

private:
  ScopedLiveLimits<SwarmLimits> scope_;
};

} // namespace xanadu

#endif // COMMON_XANADU_SWARM_LIMITS_HPP
