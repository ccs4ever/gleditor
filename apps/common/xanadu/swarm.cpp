#include "swarm.hpp"

#include "lt_compat.hpp"
#include <gleditor/logging.hpp>

#include <algorithm>
#include <stdexcept>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <functional>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <tuple>
#include <vector>

#include "author_catalog.hpp"
#include "identity/identity_network_controller.hpp"
#include "limit_stop.hpp"
#include "link_package.hpp"
#include <libtorrent/alert_types.hpp>
#include <libtorrent/bdecode.hpp>
#include <libtorrent/bencode.hpp>
#include <libtorrent/create_torrent.hpp>
#include <libtorrent/entry.hpp>
#include <libtorrent/extensions.hpp>
#include <libtorrent/kademlia/ed25519.hpp>
#include <libtorrent/kademlia/types.hpp>
#include <libtorrent/magnet_uri.hpp>
#include <libtorrent/peer_connection_handle.hpp>
#include <libtorrent/session.hpp>
#include <libtorrent/settings_pack.hpp>
#include <libtorrent/span.hpp>
#include <libtorrent/torrent_flags.hpp>
#include <libtorrent/torrent_handle.hpp>
#include <libtorrent/torrent_info.hpp>

namespace lt = libtorrent;

namespace xanadu {

namespace {

// Resource and retry budgets bound work per swarm pump/session. They are the
// rows `swarm.*` (swarm_limits.hpp), read where they are used; the pump and
// alert-wait granularity below is tuning, not a bound a user meets.
constexpr auto kRendezvousPumpInterval = std::chrono::seconds{1};
constexpr auto kAlertWaitInterval      = std::chrono::milliseconds{50};

/// A millisecond row as a duration.
std::chrono::milliseconds millisecondsOf(const std::uint32_t row) {
  return std::chrono::milliseconds{row};
}

/// One of ours for libtorrent's v1 hash.
InfoHash fromLt(const lt::sha1_hash &hash) {
  InfoHash out;
  std::copy(hash.data(), hash.data() + out.bytes.size(), out.bytes.begin());
  return out;
}
lt::sha1_hash toLt(const InfoHash &hash) {
  return lt::sha1_hash(reinterpret_cast<const char *>(hash.bytes.data()));
}

/// libtorrent keeps its keys as arrays of char; these carry no meaning beyond
/// the reinterpretation, and exist so the conversion is written once.
///
/// lt::dht::public_key/secret_key/signature are libtorrent system-header
/// types this project can't add a default member initializer to; each is
/// fully overwritten below by a same-size std::ranges::copy of its own
/// source array (32/64/64 bytes, matching PublicKey/SecretKey/Signature's
/// own bytes exactly), so the default-constructed `out` is never read.
lt::dht::public_key toLt(const PublicKey &key) {
  // NOLINTNEXTLINE(cppcoreguidelines-pro-type-member-init)
  lt::dht::public_key out;
  std::ranges::copy(key.bytes, out.bytes.begin());
  return out;
}

lt::dht::secret_key toLt(const SecretKey &key) {
  // NOLINTNEXTLINE(cppcoreguidelines-pro-type-member-init)
  lt::dht::secret_key out;
  std::ranges::copy(key.bytes, out.bytes.begin());
  return out;
}

lt::dht::signature toLt(const Signature &signature) {
  // NOLINTNEXTLINE(cppcoreguidelines-pro-type-member-init)
  lt::dht::signature out;
  std::ranges::copy(signature.bytes, out.bytes.begin());
  return out;
}

lt::span<const char> spanOf(const std::string_view text) {
  return {text.data(), static_cast<std::ptrdiff_t>(text.size())};
}

/// Bencode an entry the way libtorrent will when it sends it, which is the
/// encoding the signature has to cover.
std::string encodedValueOf(const lt::entry &value) {
  std::string out;
  lt::bencode(std::back_inserter(out), value);
  return out;
}

} // namespace

MutableKeys createMutableKeys() {
  const auto [publicKey, secretKey] =
      lt::dht::ed25519_create_keypair(lt::dht::ed25519_create_seed());
  MutableKeys keys;
  std::ranges::copy(publicKey.bytes, keys.publicKey.bytes.begin());
  std::ranges::copy(secretKey.bytes, keys.secretKey.bytes.begin());
  return keys;
}

Signature signMutableItem(const std::string_view buffer,
                          const MutableKeys &keys) {
  const auto signed_ = lt::dht::ed25519_sign(
      spanOf(buffer), toLt(keys.publicKey), toLt(keys.secretKey));
  Signature out;
  std::ranges::copy(signed_.bytes, out.bytes.begin());
  return out;
}

bool verifyMutableItem(const std::string_view buffer,
                       const Signature &signature, const PublicKey &key) {
  return lt::dht::ed25519_verify(toLt(signature), spanOf(buffer), toLt(key));
}

/// One swarm this source takes part in.
struct Swarm {
  lt::torrent_handle handle;
  /// Parsed from the torrent libtorrent ended up with, so that verification
  /// runs against this codebase's own reading of the metadata rather than
  /// against libtorrent's. A disagreement between the two is exactly the kind
  /// of thing that must not pass unnoticed.
  std::unique_ptr<Metainfo> meta;
  std::string encodedMetadata;
  /// Pieces read back so far, kept because a read of one byte fetches a whole
  /// piece and the next read very likely wants the same one.
  std::map<int, std::string> pieces;
  /**
   * @brief Peers this swarm has been told to connect to.
   *
   * Remembered rather than connected once and forgotten. libtorrent refuses a
   * connection while a torrent is still checking its files -- "if the torrent
   * is uninitialized or in queued or checking mode, this will throw" -- and a
   * torrent added a moment ago is usually exactly that. Retrying while the
   * session is pumped is both simpler and closer to what a real client does
   * than trying to find the one right moment to ask.
   */
  std::vector<lt::tcp::endpoint> wantedPeers;
  /**
   * @brief Pieces that have been asked for but have not arrived.
   *
   * Re-requested on every pump, for the same reason peers are: a torrent added
   * a moment ago is still checking its files, and a deadline set during that
   * window is thrown away. Asking once and waiting produced a read that timed
   * out while the session sat there having forgotten it was wanted.
   *
   * Setting a deadline that is already set is cheap and has no other effect,
   * so re-asking costs nothing once the request has taken.
   */
  std::set<int> pendingPieces;
  std::chrono::steady_clock::time_point created{
      std::chrono::steady_clock::now()};
  std::chrono::steady_clock::time_point lastDhtQuery{};
  std::chrono::steady_clock::time_point lastPeerConnect{};
  bool flushing{};
  bool filesFlushed{};
};

/// A name that has been asked about and not yet answered.
struct PendingName {
  MutableLink link;
  /// The best answer so far, which is the one with the highest sequence
  /// number. Only ever set from an answer whose signature checked out.
  std::optional<MutablePointer> best;
};

class XanaduPeerPlugin;
class XanaduTorrentPlugin;

struct SwarmContentSource::Impl {
  SwarmContentSource::Options options;
  /// Mutable because reading is logically const -- it answers a question about
  /// content -- while unavoidably driving a session and filling a cache.
  mutable std::map<InfoHash, Swarm> swarms;
  /// Names being resolved right now, by where in the DHT their pointer lives.
  std::map<DhtTarget, PendingName> names;
  struct MutablePut {
    PublicKey key;
    std::string salt;
    InfoHash hash;
    std::int64_t sequence{};
    bool acknowledged{};
  };
  std::map<DhtTarget, MutablePut> puts;
  /// When the outstanding names were last asked about, so that re-asking is
  /// periodic rather than as fast as the session can be pumped.
  std::chrono::steady_clock::time_point lastNameQuery;
  /// Handlers registered for incoming live operations from collaborative peers.
  std::vector<LiveOpHandler> liveOpHandlers;
  /// Live operations queued across active swarms.
  std::vector<LiveOpBroadcast> pendingLiveOps;
  /// Mutex protecting liveOpHandlers and pendingLiveOps.
  std::mutex liveOpsMutex;
  /// Handlers registered for incoming scroll sealed notifications.
  std::vector<ScrollSealedHandler> scrollSealedHandlers;
  /// Scroll sealed notifications queued across active swarms.
  std::vector<ScrollSealedBroadcast> pendingScrollSealed;
  /// Mutex protecting scrollSealedHandlers and pendingScrollSealed.
  std::mutex scrollSealedMutex;
  /// Active torrent plugins keyed by info hash.
  std::map<InfoHash, std::shared_ptr<XanaduTorrentPlugin>> torrentPlugins;
  /// Mutex protecting torrentPlugins.
  std::mutex pluginsMutex;
  std::set<InfoHash> publicationTopics;
  InfoHash lastRendezvousHash;
  std::chrono::steady_clock::time_point lastRendezvous{};
  std::mutex catalogMutex;
  std::map<InfoHash, std::shared_ptr<const std::string>> topicCatalogs;
  std::vector<std::pair<InfoHash, std::string>> incomingCatalogs;
  // The session owns callback threads capturing this Impl. Join it before
  // destroying their queues, plugin registry and mutexes.
  lt::session session;

  explicit Impl(SwarmContentSource::Options aOptions);

  void receiveIncomingLiveOp(const LiveOpBroadcast &broadcast);
  void broadcastLiveOpToPeers(const InfoHash &hash, const std::string &payload);

  void receiveIncomingScrollSealed(const ScrollSealedBroadcast &broadcast);
  void broadcastScrollSealedToPeers(const InfoHash &hash,
                                    const std::string &payload);

  static lt::settings_pack
  settings(const SwarmContentSource::Options &options) {
    lt::settings_pack pack;
    pack.set_str(lt::settings_pack::listen_interfaces,
                 options.listenInterfaces);
    pack.set_bool(lt::settings_pack::enable_dht, options.enableDht);
    pack.set_bool(lt::settings_pack::enable_lsd, options.enableLocalDiscovery);
    // Trackers are not disabled by a setting; the flag below is applied per
    // torrent instead. What is disabled here is everything that would find a
    // peer without being asked.
    pack.set_bool(lt::settings_pack::enable_upnp, false);
    pack.set_bool(lt::settings_pack::enable_natpmp, false);
    // No public bootstrap routers. A DHT node is reached by being named, the
    // same way a peer is, so that a closed network stays closed.
    pack.set_str(lt::settings_pack::dht_bootstrap_nodes, "");
    pack.set_bool(lt::settings_pack::dht_restrict_routing_ips,
                  options.restrictDhtToDistinctNetworks);
    pack.set_bool(lt::settings_pack::dht_restrict_search_ips,
                  options.restrictDhtToDistinctNetworks);
    pack.set_bool(lt::settings_pack::allow_multiple_connections_per_ip,
                  options.allowManyConnectionsPerAddress);
    // Identity and actor frames remain useful after payload/metadata demand
    // ends, including on payload-free topic rendezvous connections.
    if (options.identityController)
      pack.set_bool(lt::settings_pack::close_redundant_connections, false);
    // Simultaneous open ("duplicate peer-id") or a peer restarting on the same
    // port must retry within a second rather than waiting libtorrent's 60s
    // default backoff or exhausting its 3-attempt failcount cap.
    pack.set_int(lt::settings_pack::min_reconnect_time,
                 static_cast<int>(swarmLimits().peer.reconnectMinSeconds));
    pack.set_int(lt::settings_pack::max_failcount,
                 static_cast<int>(swarmLimits().peer.maxReconnectFailures));
    // Only the alerts that are acted on. The default set is chatty enough that
    // pumping it would be most of the cost of a read.
    pack.set_int(lt::settings_pack::alert_mask,
                 lt::alert_category::status | lt::alert_category::storage |
                     lt::alert_category::error | lt::alert_category::connect |
                     lt::alert_category::dht |
                     lt::alert_category::dht_operation);
    if (options.dhtPacketsPerSecond < 1)
      throw std::invalid_argument("DHT packet allowance must be positive");
    pack.set_int(lt::settings_pack::dht_block_ratelimit,
                 options.dhtPacketsPerSecond);
    pack.set_int(lt::settings_pack::connections_limit,
                 static_cast<int>(swarmLimits().session.maxConnections));
    pack.set_str(lt::settings_pack::user_agent, "xanadu/0.1");
    return pack;
  }

  /**
   * @brief Ask again for any peer that has not been reached yet.
   *
   * A no-op once a swarm has a peer. The check for the checking states is what
   * makes this worth doing at all: that is the window in which the request
   * would otherwise be thrown away.
   */
  /// Ask again for any piece that has been requested and not yet arrived.
  void requestPendingPieces() {
    for (auto &[hash, swarm] : swarms) {
      if (swarm.pendingPieces.empty()) {
        continue;
      }
      const auto status = swarm.handle.status();
      if (lt::torrent_status::checking_files == status.state ||
          lt::torrent_status::checking_resume_data == status.state) {
        continue;
      }
      for (auto piece = swarm.pendingPieces.begin();
           piece != swarm.pendingPieces.end();) {
        if (swarm.pieces.contains(*piece)) {
          // Arrived; stop asking for it.
          piece = swarm.pendingPieces.erase(piece);
          continue;
        }
        const lt::piece_index_t index{*piece};
        swarm.handle.piece_priority(index, lt::top_priority);
        swarm.handle.set_piece_deadline(
            index, 0, lt::torrent_handle::alert_when_available);
        ++piece;
      }
    }
  }

  void tryConnectPeers() {
    const auto now = std::chrono::steady_clock::now();
    for (auto &[hash, swarm] : swarms) {
      if (swarm.wantedPeers.empty()) {
        continue;
      }
      const auto status = swarm.handle.status();
      if (lt::torrent_status::checking_files == status.state ||
          lt::torrent_status::checking_resume_data == status.state) {
        continue;
      }
      if (status.num_peers > 0 ||
          now - swarm.lastPeerConnect <
              millisecondsOf(swarmLimits().peer.connectRetryMs)) {
        continue;
      }
      swarm.lastPeerConnect = now;
      for (const auto &peer : swarm.wantedPeers) {
        try {
          swarm.handle.connect_peer(peer);
        } catch (const std::exception &) { // NOLINT(bugprone-empty-catch)
          // Still not ready, or the peer is not there yet. Either way this is
          // tried again on the next pump rather than being fatal.
        }
      }
    }
  }

  /**
   * @brief Ask again about any name that has not been answered.
   *
   * Re-asked rather than asked once, for a reason particular to a small DHT: a
   * node only learns of another when it hears from it, so the first get is
   * often what introduces the two, and the answer can only come to the second.
   * On a large DHT the repetition is harmless -- the routing table is already
   * populated and the first query finds the value.
   */
  void askAgainForNames() {
    if (names.empty()) {
      return;
    }
    const auto now = std::chrono::steady_clock::now();
    if (now - lastNameQuery <
        millisecondsOf(swarmLimits().rendezvous.mutableNameRetryMs)) {
      return;
    }
    lastNameQuery = now;
    for (const auto &[target, pending] : names) {
      if (pending.best.has_value()) {
        continue;
      }
      session.dht_get_item(toLt(pending.link.key).bytes, pending.link.salt);
    }
  }

  /**
   * @brief Take an answer about a name, if it can be believed.
   *
   * Everything here is a reason to drop the answer rather than to complain
   * about it. A name may legitimately hold nothing, or hold something that is
   * not a pointer to a torrent, and a wrongly signed answer is what an
   * attacker's answer looks like -- none of which is an error on this side.
   */
  void recordMutableItem(const lt::dht_mutable_item_alert &alert) {
    MutableLink answered;
    std::ranges::copy(alert.key, answered.key.bytes.begin());
    answered.salt = alert.salt;

    const auto found = names.find(answered.target());
    GLEDITOR_LOG_DEBUG(
        "xudu.swarm", "DHT name reply: tracked {}, sequence {}, value type {}",
        found != names.end(), alert.seq, static_cast<int>(alert.item.type()));
    if (found == names.end()) {
      return;
    }
    if (lt::entry::dictionary_t != alert.item.type()) {
      // A get that found nothing still answers, with an uninitialised value.
      return;
    }

    // Verified against this program's own reading of what BEP 44 signs, over
    // libtorrent's encoding of the value -- which is the encoding it sends and
    // therefore the one the publisher signed.
    const auto encoded = encodedValueOf(alert.item);
    Signature signature;
    std::ranges::copy(alert.signature, signature.bytes.begin());
    if (!verifyMutableItem(mutableSigningBuffer(alert.salt, alert.seq, encoded),
                           signature, answered.key)) {
      return;
    }

    const auto hash = decodeMutablePointer(encoded);
    if (!hash.has_value()) {
      return;
    }
    if (!found->second.best.has_value() ||
        alert.seq > found->second.best->sequence) {
      found->second.best = MutablePointer{.hash = *hash, .sequence = alert.seq};
      GLEDITOR_LOG_DEBUG("xudu.swarm", "Accepted signed DHT name sequence {}",
                         alert.seq);
    }
  }

  void recordMutablePut(const lt::dht_put_alert &alert) {
    MutableLink link;
    std::ranges::copy(alert.public_key, link.key.bytes.begin());
    link.salt        = alert.salt;
    const auto found = puts.find(link.target());
    GLEDITOR_LOG_DEBUG("xudu.publication",
                       "DHT put sequence {}, accepted by {} nodes, tracked {}",
                       alert.seq, alert.num_success, found != puts.end());
    if (found == puts.end() || found->second.sequence != alert.seq ||
        alert.num_success <= 0)
      return;
    Signature signature;
    std::ranges::copy(alert.signature, signature.bytes.begin());
    const auto &put = found->second;
    const auto verified =
        verifyMutableItem(mutableSigningBuffer(put.salt, put.sequence,
                                               encodeMutablePointer(put.hash)),
                          signature, put.key);
    GLEDITOR_LOG_DEBUG("xudu.publication",
                       "DHT put acknowledgement signature verified {}",
                       verified);
    if (verified) found->second.acknowledged = true;
  }

  /// Drain the session's alerts, updating whatever they are about.
  void pump() {
    tryConnectPeers();
    requestPendingPieces();
    askAgainForNames();
    const auto now = std::chrono::steady_clock::now();
    // A torrent can be added before DHT startup completes. Retry its early
    // rendezvous instead of waiting for libtorrent's long announce interval.
    if (options.enableDht && !swarms.empty() &&
        now - lastRendezvous >= kRendezvousPumpInterval) {
      auto current = swarms.upper_bound(lastRendezvousHash);
      for (std::size_t remaining = swarms.size(); remaining; --remaining) {
        if (current == swarms.end()) current = swarms.begin();
        auto &[hash, swarm] = *current++;
        const auto &timing  = swarmLimits().rendezvous;
        const auto interval = now - swarm.created <
                                      millisecondsOf(timing.earlyWindowMs)
                                  ? millisecondsOf(timing.earlyIntervalMs)
                                  : millisecondsOf(timing.steadyIntervalMs);
        if (now - swarm.lastDhtQuery < interval) continue;
        session.dht_announce(toLt(hash), session.listen_port());
        session.dht_get_peers(toLt(hash));
        swarm.lastDhtQuery = now;
        lastRendezvousHash = hash;
        break;
      }
      lastRendezvous = now;
    }
    std::vector<lt::alert *> alerts;
    session.pop_alerts(&alerts);
    for (const auto *alert : alerts) {
      if (const auto *got = lt::alert_cast<lt::read_piece_alert>(alert);
          nullptr != got) {
        if (got->error) {
          continue;
        }
        const auto hash = fromLt(got->handle.info_hashes().v1);
        if (const auto found = swarms.find(hash);
            found != swarms.end() && found->second.pendingPieces.contains(
                                         static_cast<int>(got->piece))) {
          found->second.pieces.emplace(
              static_cast<int>(got->piece),
              std::string(got->buffer.get(),
                          static_cast<std::size_t>(got->size)));
        }
      } else if (const auto *flushed =
                     lt::alert_cast<lt::cache_flushed_alert>(alert)) {
        const auto found =
            swarms.find(fromLt(flushed->handle.info_hashes().v1));
        if (found != swarms.end() && found->second.flushing)
          found->second.filesFlushed = true;
      } else if (const auto *listening =
                     lt::alert_cast<lt::listen_succeeded_alert>(alert)) {
        GLEDITOR_LOG_DEBUG("xudu.swarm", "Listen socket type {} on port {}",
                           static_cast<int>(listening->socket_type),
                           listening->port);
      } else if (lt::alert_cast<lt::dht_bootstrap_alert>(alert)) {
        GLEDITOR_LOG_DEBUG("xudu.swarm", "DHT bootstrap completed");
      } else if (const auto *peers =
                     lt::alert_cast<lt::dht_get_peers_reply_alert>(alert);
                 peers) {
        GLEDITOR_LOG_DEBUG("xudu.swarm", "DHT peer lookup returned {} peers",
                           peers->peers().size());
        const auto found = swarms.find(fromLt(peers->info_hash));
        if (found != swarms.end())
          for (const auto &peer : peers->peers())
            if (found->second.wantedPeers.size() <
                    swarmLimits().session.maxRememberedPeers &&
                std::ranges::find(found->second.wantedPeers, peer) ==
                    found->second.wantedPeers.end())
              found->second.wantedPeers.push_back(peer);
      } else if (const auto *disconnected =
                     lt::alert_cast<lt::peer_disconnected_alert>(alert)) {
        GLEDITOR_LOG_DEBUG("xanadu.swarm", "Peer disconnected: {}",
                           disconnected->error.message());
      } else if (const auto *error =
                     lt::alert_cast<lt::peer_error_alert>(alert)) {
        GLEDITOR_LOG_DEBUG("xudu.swarm", "Peer protocol error: {}",
                           error->error.message());
      } else if (const auto *meta =
                     lt::alert_cast<lt::metadata_received_alert>(alert);
                 nullptr != meta) {
        adoptMetadata(meta->handle);
      } else if (const auto *item =
                     lt::alert_cast<lt::dht_mutable_item_alert>(alert);
                 nullptr != item) {
        recordMutableItem(*item);
      } else if (const auto *stats = lt::alert_cast<lt::dht_stats_alert>(alert);
                 stats) {
        GLEDITOR_LOG_DEBUG(
            "xudu.publication", "DHT routing buckets {}, active lookups {}",
            stats->routing_table.size(), stats->active_requests.size());
        for (const auto &bucket : stats->routing_table)
          GLEDITOR_LOG_DEBUG("xudu.publication", "DHT bucket: {} nodes",
                             bucket.num_nodes);
        for (const auto &lookup : stats->active_requests)
          GLEDITOR_LOG_DEBUG(
              "xudu.publication",
              "DHT {}: responses {}, outstanding {}, timeouts {}", lookup.type,
              lookup.responses, lookup.outstanding_requests, lookup.timeouts);
      } else if (const auto *put = lt::alert_cast<lt::dht_put_alert>(alert);
                 put) {
        recordMutablePut(*put);
      }
    }
  }

  /// Take the metadata a handle now has and parse it with this codebase's own
  /// reader, so that the piece hashes verification runs against are the ones
  /// this program understands.
  void adoptMetadata(const lt::torrent_handle &handle) {
    const auto hash  = fromLt(handle.info_hashes().v1);
    const auto found = swarms.find(hash);
    if (found == swarms.end() || nullptr != found->second.meta) {
      return;
    }
    const auto info = handle.torrent_file();
    if (!info) {
      return;
    }
    // Re-encoded from what libtorrent holds. The info dictionary it kept is
    // the one whose hash it checked against the magnet, so this round trip
    // preserves the identity -- and Metainfo::parse recomputes the hash from
    // the bytes anyway, which is what would catch it if it did not.
    lt::create_torrent rebuilt(*info);
    std::string encoded;
    lt::bencode(std::back_inserter(encoded), rebuilt.generate());
    auto parsed = std::make_unique<Metainfo>(Metainfo::parse(encoded));
    if (parsed->hash() != hash) {
      // Refusing beats guessing: content whose name does not match what was
      // asked for is not the content that was asked for.
      return;
    }
    found->second.encodedMetadata = std::move(encoded);
    found->second.meta            = std::move(parsed);
  }

  /// Wait until @p ready holds, pumping alerts, or the deadline passes.
  template <typename Ready>
  bool waitUntil(Ready ready, const std::chrono::milliseconds timeout) {
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (true) {
      pump();
      if (ready()) {
        return true;
      }
      if (std::chrono::steady_clock::now() >= deadline) {
        return false;
      }
      // Woken by the session when something happens, rather than spun on, but
      // with a bound so the deadline is honoured even in silence.
      session.wait_for_alert(kAlertWaitInterval);
    }
  }
};

// -- BEP 10 BitTorrent Extension Protocol Plugins ----------------------------
//
// Extensible framework for libtorrent peer plugins supporting custom extension
// protocols (e.g. "xanadu_live_op", and upcoming merkle ledger sync /
// decentralized oracle consensus).

static constexpr const char *kExtLiveOpName = "xanadu_live_op";
// Keep local IDs clear of libtorrent's built-in extensions; outgoing packets
// always use the IDs negotiated by the receiving peer.
static constexpr int kExtLiveOpMsgId              = 21;
static constexpr const char *kExtScrollSealedName = "xanadu_scroll_sealed";
static constexpr int kExtScrollSealedMsgId        = 22;
static constexpr const char *kExtPublicationName  = "xanadu_publications";
static constexpr int kExtPublicationMsgId         = 23;

class XanaduPeerPlugin : public lt::peer_plugin,
                         public std::enable_shared_from_this<XanaduPeerPlugin> {
public:
  XanaduPeerPlugin(lt::peer_connection_handle pc, const InfoHash &swarmHash,
                   SwarmContentSource::Impl *impl)
      : pc_(std::move(pc)), swarmHash_(swarmHash), impl_(impl) {}

  [[nodiscard]] lt::string_view type() const override {
    return "xanadu_peer_plugin";
  }

  void add_handshake(lt::entry &h) override {
    if (h.type() != lt::entry::dictionary_t) {
      h = lt::entry(lt::entry::dictionary_t);
    }
    auto &m = h["m"];
    if (m.type() != lt::entry::dictionary_t) {
      m = lt::entry(lt::entry::dictionary_t);
    }
    m[kExtLiveOpName]       = kExtLiveOpMsgId;
    m[kExtScrollSealedName] = kExtScrollSealedMsgId;
    m[kExtPublicationName]  = kExtPublicationMsgId;
  }

  bool on_extension_handshake(lt::bdecode_node const &node) override {
    if (node.type() != lt::bdecode_node::dict_t) {
      return true;
    }
    const auto m = node.dict_find_dict("m");
    if (m) {
      const auto opNode = m.dict_find_int("xanadu_live_op");
      if (opNode) {
        remoteLiveOpId_ = static_cast<int>(opNode.int_value());
      }
      const auto sealedNode = m.dict_find_int("xanadu_scroll_sealed");
      if (sealedNode) {
        remoteScrollSealedId_ = static_cast<int>(sealedNode.int_value());
      }
      const auto publicationNode = m.dict_find_int(kExtPublicationName);
      if (publicationNode && publicationNode.int_value() > 0 &&
          publicationNode.int_value() <= 255)
        remotePublicationId_ = static_cast<int>(publicationNode.int_value());
    }
    sendCatalog();
    return true;
  }

  void tick() override { sendCatalog(); }

  void sendCatalog() {
    if (!impl_ || remotePublicationId_ == 0) return;
    std::shared_ptr<const std::string> catalog;
    {
      const std::scoped_lock lock(impl_->catalogMutex);
      const auto found = impl_->topicCatalogs.find(swarmHash_);
      if (found == impl_->topicCatalogs.end()) return;
      catalog = found->second;
    }
    if (!catalog || catalog == lastCatalog_) return;
    const auto size = static_cast<std::uint32_t>(catalog->size() + 2);
    std::string packet(4 + size, '\0');
    packet[0] = static_cast<char>(size >> 24);
    packet[1] = static_cast<char>(size >> 16);
    packet[2] = static_cast<char>(size >> 8);
    packet[3] = static_cast<char>(size);
    packet[4] = static_cast<char>(kBtMsgExtended);
    packet[5] = static_cast<char>(remotePublicationId_);
    std::copy(catalog->begin(), catalog->end(), packet.begin() + 6);
    pc_.send_buffer(packet.data(), static_cast<int>(packet.size()));
    lastCatalog_ = std::move(catalog);
  }

  bool on_extended(int length, int msg, lt::span<char const> body) override {
    const bool owned = msg == kExtPublicationMsgId || msg == kExtLiveOpMsgId ||
                       msg == kExtScrollSealedMsgId;
    if (!owned) return false;
    if (length < 0 ||
        static_cast<std::size_t>(length) > maximumAuthorCatalogBytes ||
        body.size() > length)
      return true;
    // Libtorrent supplies cumulative fragments. Claim our extension while
    // waiting, or it treats the first fragment as an unsupported message.
    if (body.size() < length) return true;
    if (msg == kExtPublicationMsgId) {
      if (length < 0 ||
          static_cast<std::size_t>(length) > maximumAuthorCatalogBytes)
        return true;
      if (static_cast<int>(body.size()) != length) return false;
      if (impl_) {
        const std::scoped_lock lock(impl_->catalogMutex);
        if (impl_->topicCatalogs.contains(swarmHash_) &&
            impl_->incomingCatalogs.size() < 8)
          impl_->incomingCatalogs.emplace_back(
              swarmHash_, std::string(body.data(), body.size()));
      }
      return true;
    }
    if (msg == kExtLiveOpMsgId && static_cast<int>(body.size()) == length) {
      const std::string_view payload(body.data(), body.size());
      if (auto broadcast = SwarmContentSource::decodeLiveOp(payload)) {
        if (impl_) {
          impl_->receiveIncomingLiveOp(*broadcast);
        }
      }
      return true;
    }
    if (msg == kExtScrollSealedMsgId &&
        static_cast<int>(body.size()) == length) {
      const std::string_view payload(body.data(), body.size());
      if (auto broadcast = SwarmContentSource::decodeScrollSealed(payload)) {
        if (impl_) {
          impl_->receiveIncomingScrollSealed(*broadcast);
        }
      }
      return true;
    }
    return false;
  }

  bool sendLiveOp(const std::string &bencodedPayload) {
    if (remoteLiveOpId_ <= 0) {
      return false;
    }
    const std::uint32_t payloadLen =
        1 + 1 + static_cast<std::uint32_t>(bencodedPayload.size());
    std::string packet;
    packet.resize(4 + payloadLen);
    packet[0] = static_cast<char>((payloadLen >> 24) & 0xFF);
    packet[1] = static_cast<char>((payloadLen >> 16) & 0xFF);
    packet[2] = static_cast<char>((payloadLen >> 8) & 0xFF);
    packet[3] = static_cast<char>(payloadLen & 0xFF);
    packet[4] = static_cast<char>(kBtMsgExtended);
    packet[5] = static_cast<char>(remoteLiveOpId_);
    std::memcpy(&packet[6], bencodedPayload.data(), bencodedPayload.size());

    try {
      pc_.send_buffer(packet.data(), static_cast<int>(packet.size()));
      return true;
    } catch (...) {
      return false;
    }
  }

  bool sendScrollSealed(const std::string &bencodedPayload) {
    if (remoteScrollSealedId_ <= 0) {
      return false;
    }
    const std::uint32_t payloadLen =
        1 + 1 + static_cast<std::uint32_t>(bencodedPayload.size());
    std::string packet;
    packet.resize(4 + payloadLen);
    packet[0] = static_cast<char>((payloadLen >> 24) & 0xFF);
    packet[1] = static_cast<char>((payloadLen >> 16) & 0xFF);
    packet[2] = static_cast<char>((payloadLen >> 8) & 0xFF);
    packet[3] = static_cast<char>(payloadLen & 0xFF);
    packet[4] = static_cast<char>(kBtMsgExtended);
    packet[5] = static_cast<char>(remoteScrollSealedId_);
    std::memcpy(&packet[6], bencodedPayload.data(), bencodedPayload.size());

    try {
      pc_.send_buffer(packet.data(), static_cast<int>(packet.size()));
      return true;
    } catch (...) {
      return false;
    }
  }

  [[nodiscard]] bool supportsLiveOp() const { return remoteLiveOpId_ > 0; }
  [[nodiscard]] bool supportsScrollSealed() const {
    return remoteScrollSealedId_ > 0;
  }
  [[nodiscard]] const InfoHash &swarmHash() const { return swarmHash_; }

private:
  lt::peer_connection_handle pc_;
  InfoHash swarmHash_;
  SwarmContentSource::Impl *impl_{nullptr};
  int remoteLiveOpId_{0};
  int remoteScrollSealedId_{0};
  int remotePublicationId_{};
  std::shared_ptr<const std::string> lastCatalog_;
};

class XanaduTorrentPlugin : public lt::torrent_plugin {
public:
  XanaduTorrentPlugin(lt::torrent_handle handle, const InfoHash &swarmHash,
                      SwarmContentSource::Impl *impl)
      : handle_(std::move(handle)), swarmHash_(swarmHash), impl_(impl) {}

  std::shared_ptr<lt::peer_plugin>
  new_connection(lt::peer_connection_handle const &pc) override {
    auto plugin = std::make_shared<XanaduPeerPlugin>(pc, swarmHash_, impl_);
    std::scoped_lock lock(mutex_);
    peers_.push_back(plugin);
    return plugin;
  }

  void broadcastLiveOp(const std::string &bencodedPayload) {
    std::scoped_lock lock(mutex_);
    for (auto it = peers_.begin(); it != peers_.end();) {
      if (auto peer = it->lock()) {
        peer->sendLiveOp(bencodedPayload);
        ++it;
      } else {
        it = peers_.erase(it);
      }
    }
  }

  void broadcastScrollSealed(const std::string &bencodedPayload) {
    std::scoped_lock lock(mutex_);
    for (auto it = peers_.begin(); it != peers_.end();) {
      if (auto peer = it->lock()) {
        peer->sendScrollSealed(bencodedPayload);
        ++it;
      } else {
        it = peers_.erase(it);
      }
    }
  }

  [[nodiscard]] const InfoHash &swarmHash() const { return swarmHash_; }

private:
  lt::torrent_handle handle_;
  InfoHash swarmHash_;
  SwarmContentSource::Impl *impl_{nullptr};
  std::mutex mutex_;
  std::vector<std::weak_ptr<XanaduPeerPlugin>> peers_;
};

SwarmContentSource::Impl::Impl(SwarmContentSource::Options aOptions)
    : options(std::move(aOptions)), session(settings(options)) {
  if (options.identityController) {
    session.add_extension(
        [controller = options.identityController](
            lt::torrent_handle const &h,
            lt::client_data_t) -> std::shared_ptr<lt::torrent_plugin> {
          const auto hash = fromLt(h.info_hashes().v1);
          auto plugin     = std::make_shared<identity::IdentityTorrentPlugin>(
              h, hash, controller.get());
          controller->registerTorrentPlugin(plugin);
          return plugin;
        });
  }
  session.add_extension(
      [this](lt::torrent_handle const &h,
             lt::client_data_t) -> std::shared_ptr<lt::torrent_plugin> {
        const auto hash = fromLt(h.info_hashes().v1);
        auto plugin     = std::make_shared<XanaduTorrentPlugin>(h, hash, this);
        std::scoped_lock lock(pluginsMutex);
        torrentPlugins[hash] = plugin;
        return plugin;
      });
}

void SwarmContentSource::Impl::receiveIncomingLiveOp(
    const LiveOpBroadcast &broadcast) {
  std::scoped_lock lock(liveOpsMutex);
  pendingLiveOps.push_back(broadcast);
  for (const auto &handler : liveOpHandlers) {
    if (handler) {
      handler(broadcast);
    }
  }
}

void SwarmContentSource::Impl::broadcastLiveOpToPeers(
    const InfoHash &hash, const std::string &payload) {
  std::scoped_lock lock(pluginsMutex);
  if (hash.isZero()) {
    for (const auto &[_, plugin] : torrentPlugins) {
      if (plugin) {
        plugin->broadcastLiveOp(payload);
      }
    }
  } else {
    const auto it = torrentPlugins.find(hash);
    if (it != torrentPlugins.end() && it->second) {
      it->second->broadcastLiveOp(payload);
    }
  }
}

void SwarmContentSource::Impl::receiveIncomingScrollSealed(
    const ScrollSealedBroadcast &broadcast) {
  std::scoped_lock lock(scrollSealedMutex);
  pendingScrollSealed.push_back(broadcast);
  for (const auto &handler : scrollSealedHandlers) {
    if (handler) {
      handler(broadcast);
    }
  }
}

void SwarmContentSource::Impl::broadcastScrollSealedToPeers(
    const InfoHash &hash, const std::string &payload) {
  std::scoped_lock lock(pluginsMutex);
  if (hash.isZero()) {
    for (const auto &[_, plugin] : torrentPlugins) {
      if (plugin) {
        plugin->broadcastScrollSealed(payload);
      }
    }
  } else {
    const auto it = torrentPlugins.find(hash);
    if (it != torrentPlugins.end() && it->second) {
      it->second->broadcastScrollSealed(payload);
    }
  }
}

SwarmContentSource::SwarmContentSource() : SwarmContentSource(Options{}) {}

SwarmContentSource::SwarmContentSource(Options options)
    : impl(std::make_unique<Impl>(std::move(options))) {}

SwarmContentSource::~SwarmContentSource() = default;

InfoHash SwarmContentSource::addTorrent(const std::string_view torrentFile,
                                        const std::string &dataRoot,
                                        const bool seeding) {
  // Parsed here as well as by libtorrent. The one this program verifies
  // against must be the one this program read.
  auto meta       = std::make_unique<Metainfo>(Metainfo::parse(torrentFile));
  const auto hash = meta->hash();

  lt::add_torrent_params params;
  params.ti = std::make_shared<lt::torrent_info>(
      lt::span<const char>{torrentFile.data(),
                           static_cast<std::ptrdiff_t>(torrentFile.size())},
      lt::from_span);
  params.save_path = dataRoot;
  if (seeding) {
    // The files are already complete, so there is nothing to fetch; this skips
    // re-hashing them on the way in.
    params.flags |= lt::torrent_flags::seed_mode;
    // Publications seed several carriers at once. The automatic seed limit
    // must not queue a required carrier or its author catalog indefinitely.
    params.flags &=
        ~(lt::torrent_flags::auto_managed | lt::torrent_flags::paused);
  }
  if (!impl->options.enableTrackers) {
    params.trackers.clear();
  }

  auto handle = impl->session.add_torrent(params);
  impl->swarms.insert_or_assign(hash, Swarm{.handle        = handle,
                                            .meta          = std::move(meta),
                                            .pieces        = {},
                                            .wantedPeers   = {},
                                            .pendingPieces = {}});
  impl->swarms.at(hash).encodedMetadata = std::string(torrentFile);
  return hash;
}

InfoHash SwarmContentSource::addMagnet(const std::string &uri,
                                       const std::string &dataRoot,
                                       const bool metadataOnly) {
  // Parsed by this codebase first, so that an unusable link is refused with
  // this program's own complaint rather than libtorrent's.
  const auto link = MagnetLink::parse(uri);

  lt::error_code error;
  auto params = lt::parse_magnet_uri(uri, error);
  if (error) {
    throw std::runtime_error("magnet link: " + error.message());
  }
  params.save_path = dataRoot;
  if (!impl->options.enableTrackers) {
    params.trackers.clear();
  }

  if (metadataOnly) {
    params.flags |= lt::torrent_flags::upload_mode;
    // Automatic management may leave upload mode and download immediately;
    // metadata review must be the only road to requesting payload pieces.
    params.flags &=
        ~(lt::torrent_flags::auto_managed | lt::torrent_flags::paused);
  }
  auto handle = impl->session.add_torrent(params);
  // No metadata yet: that is what a magnet lacks, and it arrives from a peer.
  impl->swarms.insert_or_assign(link.hash, Swarm{.handle        = handle,
                                                 .meta          = nullptr,
                                                 .pieces        = {},
                                                 .wantedPeers   = {},
                                                 .pendingPieces = {}});
  return link.hash;
}

void SwarmContentSource::startDownload(const InfoHash &hash) {
  const auto found = impl->swarms.find(hash);
  if (found == impl->swarms.end() || !found->second.meta)
    throw std::runtime_error("Cannot download a torrent without metadata");
  found->second.handle.unset_flags(lt::torrent_flags::upload_mode);
}

void SwarmContentSource::discardCachedPieces(const InfoHash &hash) {
  if (const auto found = impl->swarms.find(hash); found != impl->swarms.end()) {
    found->second.pieces.clear();
    found->second.pendingPieces.clear();
  }
}

bool SwarmContentSource::flushDownload(const InfoHash &hash,
                                       std::chrono::milliseconds timeout) {
  auto found = impl->swarms.find(hash);
  if (found == impl->swarms.end() || !found->second.meta)
    throw std::invalid_argument("Cannot flush a torrent without metadata");
  if (!found->second.flushing) {
    found->second.flushing = true;
    found->second.handle.flush_cache();
  }
  return impl->waitUntil([&] { return found->second.filesFlushed; }, timeout);
}

void SwarmContentSource::joinPublicationTopic(std::string_view topic,
                                              const std::string &dataRoot,
                                              const std::string &catalog) {
  joinCatalogRendezvous(publicationTopicTarget(topic), dataRoot, catalog);
}
void SwarmContentSource::joinLinkPackageScroll(const std::string &key,
                                               const std::string &dataRoot,
                                               const std::string &catalog) {
  if (key.empty() || key.size() > 256)
    throw std::invalid_argument("Invalid scroll rendezvous key");
  joinCatalogRendezvous(InfoHash{linkPackageRendezvousTarget(key).bytes},
                        dataRoot, catalog);
}
void SwarmContentSource::joinCatalogRendezvous(const InfoHash &hash,
                                               const std::string &dataRoot,
                                               const std::string &catalog) {
  if (catalog.size() > maximumAuthorCatalogBytes)
    throw std::invalid_argument("Publication catalog exceeds wire byte limit");
  if (!impl->publicationTopics.contains(hash) &&
      impl->publicationTopics.size() >= impl->options.maximumPublicationTopics)
    throw LimitStop("Publication topic connection limit reached",
                    swarm_key::maxPublicationTopics,
                    static_cast<std::int64_t>(
                        impl->options.maximumPublicationTopics));
  {
    const std::scoped_lock lock(impl->catalogMutex);
    auto &payload = impl->topicCatalogs[hash];
    if (!catalog.empty() && (!payload || *payload != catalog))
      payload = std::make_shared<const std::string>(catalog);
  }
  if (impl->publicationTopics.insert(hash).second) {
    (void)addMagnet("magnet:?xt=urn:btih:" + hash.hex(), dataRoot, true);
    impl->swarms.at(hash).handle.set_max_connections(
        static_cast<int>(swarmLimits().session.publicationTopicConnections));
  }
}
std::vector<std::pair<InfoHash, std::string>>
SwarmContentSource::takePublicationCatalogs() {
  const std::scoped_lock lock(impl->catalogMutex);
  std::vector<std::pair<InfoHash, std::string>> result;
  result.swap(impl->incomingCatalogs);
  return result;
}

void SwarmContentSource::connectPeer(const InfoHash &hash,
                                     const std::string &host,
                                     const std::uint16_t port) {
  const auto found = impl->swarms.find(hash);
  if (found == impl->swarms.end()) {
    return;
  }
  lt::error_code error;
  const auto address = lt::make_address(host, error);
  if (error) {
    throw std::runtime_error("peer address " + host + ": " + error.message());
  }
  const lt::tcp::endpoint endpoint(address, port);
  if (std::ranges::find(found->second.wantedPeers, endpoint) ==
      found->second.wantedPeers.end()) {
    found->second.wantedPeers.push_back(endpoint);
  }
  found->second.lastPeerConnect = {};
  // Attempted now in case the torrent is already running, and again on every
  // pump until it takes.
  impl->tryConnectPeers();
}

bool SwarmContentSource::waitForMetadata(
    const InfoHash &hash, const std::chrono::milliseconds timeout) {
  return impl->waitUntil(
      [this, &hash] {
        const auto found = impl->swarms.find(hash);
        return found != impl->swarms.end() && nullptr != found->second.meta;
      },
      timeout);
}

void SwarmContentSource::addDhtNode(const std::string &host,
                                    const std::uint16_t port) {
  impl->session.add_dht_node({host, port});
}

std::optional<MutablePointer>
SwarmContentSource::resolveMutable(const MutableLink &link,
                                   const std::chrono::milliseconds timeout) {
  const auto target              = link.target();
  const auto [pending, inserted] = impl->names.try_emplace(
      target, PendingName{.link = link, .best = std::nullopt});
  (void)pending;
  // Asked immediately as well as on every pump, so a name that the DHT can
  // already answer costs one round trip rather than one polling interval.
  if (inserted) impl->lastNameQuery = {};

  const auto answered = [this, &target] {
    const auto found = impl->names.find(target);
    return found != impl->names.end() && found->second.best.has_value();
  };
  std::ignore = impl->waitUntil(answered, timeout);

  std::optional<MutablePointer> result;
  if (const auto found = impl->names.find(target); found != impl->names.end()) {
    result = found->second.best;
    // Stop asking. A caller wanting a fresher answer asks again, which is what
    // the specification says freshness means for a mutable item.
    if (result) impl->names.erase(found);
  }
  return result;
}

void SwarmContentSource::publishMutable(const MutableKeys &keys,
                                        const std::string &salt,
                                        const InfoHash &hash,
                                        const std::int64_t sequence) {
  const auto payload = encodeMutablePointer(hash);
  if (gleditor::logging::category("xudu.publication")
          ->should_log(spdlog::level::debug))
    impl->session.post_dht_stats();
  MutableLink link;
  link.key  = keys.publicKey;
  link.salt = salt;
  impl->puts.insert_or_assign(link.target(),
                              Impl::MutablePut{.key      = keys.publicKey,
                                               .salt     = salt,
                                               .hash     = hash,
                                               .sequence = sequence});
  // Everything the callback touches is copied into it: libtorrent runs it on
  // its own thread, at a time of its choosing, and a reference to a caller's
  // argument would be a reference to something long gone.
  impl->session.dht_put_item(
      toLt(keys.publicKey).bytes,
      [keys, payload,
       sequence](lt::entry &value, std::array<char, 64> &signature,
                 std::int64_t &seq, const std::string &itemSalt) {
        // The two-iterator overload this used to call is gone as of
        // libtorrent 2.1: only the span-based form remains across every
        // version this project builds against (1.2 through 2.1), so that is
        // the one used here. entry's own assignment operator does the
        // bdecode_node -> entry conversion.
        value = lt::bdecode(lt::span<char const>{
            payload.data(), static_cast<std::ptrdiff_t>(payload.size())});
        seq   = sequence;
        // Signed over libtorrent's encoding of the value rather than over the
        // payload as written, because that encoding is what goes on the wire
        // and a signature over anything else is a signature over nothing.
        const auto signed_ = signMutableItem(
            mutableSigningBuffer(itemSalt, seq, encodedValueOf(value)), keys);
        std::ranges::copy(signed_.bytes, signature.begin());
      },
      salt);
  impl->pump();
}

bool SwarmContentSource::publicationAcknowledged(const PublicKey &key,
                                                 const std::string &salt,
                                                 const InfoHash &hash,
                                                 const std::int64_t sequence) {
  impl->pump();
  MutableLink link;
  link.key         = key;
  link.salt        = salt;
  const auto found = impl->puts.find(link.target());
  return found != impl->puts.end() && found->second.hash == hash &&
         found->second.sequence == sequence && found->second.acknowledged;
}

void SwarmContentSource::poll() { impl->pump(); }

std::optional<std::uint16_t> SwarmContentSource::listenPort() const {
  const auto port = impl->session.listen_port();
  if (port <= 0) {
    return std::nullopt;
  }
  return static_cast<std::uint16_t>(port);
}

int SwarmContentSource::peerCount(const InfoHash &hash) const {
  const auto found = impl->swarms.find(hash);
  if (found == impl->swarms.end()) {
    return 0;
  }
  return found->second.handle.status().num_peers;
}

std::int64_t SwarmContentSource::bytesFromPeers(const InfoHash &hash) const {
  const auto found = impl->swarms.find(hash);
  if (found == impl->swarms.end()) {
    return 0;
  }
  return found->second.handle.status().all_time_download;
}

bool SwarmContentSource::isComplete(const InfoHash &hash) const {
  impl->pump();
  const auto found = impl->swarms.find(hash);
  if (found == impl->swarms.end() || !found->second.meta) {
    return false;
  }
  const auto &swarm = found->second;
  if (swarm.handle.is_valid()) {
    const auto st = swarm.handle.status();
    if (st.is_seeding || st.state == lt::torrent_status::seeding) {
      return true;
    }
  }
  const auto &meta = *swarm.meta;
  if (meta.pieceCount() == 0) {
    return true;
  }
  for (std::size_t i = 0; i < meta.pieceCount(); ++i) {
    if (!swarm.pieces.contains(static_cast<int>(i))) {
      return false;
    }
  }
  return true;
}

std::optional<std::string>
SwarmContentSource::torrentMetadata(const InfoHash &hash) const {
  impl->pump();
  const auto found = impl->swarms.find(hash);
  if (found == impl->swarms.end() || !found->second.meta) return std::nullopt;
  return found->second.encodedMetadata;
}

gleditor::cpp26::optional<const Metainfo &>
SwarmContentSource::metainfo(const InfoHash &hash) const {
  impl->pump();
  const auto found = impl->swarms.find(hash);
  // A swarm is registered before its metadata arrives, so a found entry can
  // still have none.
  if (found == impl->swarms.end() || !found->second.meta) {
    return gleditor::cpp26::nullopt;
  }
  return *found->second.meta;
}

std::string SwarmContentSource::readStream(const InfoHash &hash,
                                           const std::uint64_t offset,
                                           const std::uint64_t length) const {
  impl->pump();
  const auto found = impl->swarms.find(hash);
  if (found == impl->swarms.end() || nullptr == found->second.meta) {
    return {};
  }
  auto &swarm      = found->second;
  const auto &meta = *swarm.meta;
  if (0 == length) {
    return {};
  }

  const auto [firstPiece, endPiece] = meta.piecesForRange(offset, length);
  if (endPiece <= firstPiece) {
    return {};
  }

  // Ask for exactly the pieces this range needs, rather than the whole file.
  // A quotation is usually a sentence out of something long, and fetching the
  // rest would make a reference cost what a copy costs.
  std::vector<int> wanted;
  for (auto piece = firstPiece; piece < endPiece; piece++) {
    const auto index = static_cast<int>(piece);
    if (!swarm.pieces.contains(index)) {
      wanted.push_back(index);
    }
  }

  if (!wanted.empty()) {
    // Recorded rather than requested outright. A deadline set while the
    // torrent is still checking its files is discarded, and a torrent added a
    // moment ago is usually exactly that; pump() re-asks until the piece
    // arrives. A deadline with alert_when_available is how libtorrent is told
    // to hand the bytes back once it has them, whether it just downloaded them
    // or already had them on disk.
    swarm.pendingPieces.insert(wanted.begin(), wanted.end());
    const auto haveAll = [&swarm, &wanted] {
      return std::ranges::all_of(wanted, [&swarm](const int index) {
        return swarm.pieces.contains(index);
      });
    };
    if (!impl->waitUntil(haveAll, impl->options.readTimeout)) {
      // Timed out. Reporting nothing is what the contract asks for: the
      // resolver reads that as "not available" and the quotation renders
      // blank, which beats blocking a frame for as long as nobody is seeding.
      return {};
    }
  }

  // Stitch the pieces together and cut out the range asked for. The bytes are
  // not trusted here and are not checked here either: Resolver hashes each
  // piece against the torrent, which is the one place that decision belongs.
  const auto readFrom =
      static_cast<std::uint64_t>(firstPiece) * meta.pieceLength();
  std::string joined;
  for (auto piece = firstPiece; piece < endPiece; piece++) {
    const auto held = swarm.pieces.find(static_cast<int>(piece));
    if (held == swarm.pieces.end()) {
      return {};
    }
    joined += held->second;
  }

  const auto into = static_cast<std::size_t>(offset - readFrom);
  if (into >= joined.size()) {
    return {};
  }
  return joined.substr(into, static_cast<std::size_t>(length));
}

std::string SwarmContentSource::encodeLiveOp(const LiveOpBroadcast &broadcast) {
  lt::entry e(lt::entry::dictionary_t);
  e["h"]    = broadcast.swarmHash.hex();
  e["v"]    = broadcast.version.str();
  e["k"]    = static_cast<std::int64_t>(broadcast.op.kind);
  e["p"]    = broadcast.op.parent.str();
  e["at"]   = static_cast<std::int64_t>(broadcast.op.at);
  e["len"]  = static_cast<std::int64_t>(broadcast.op.length);
  e["to"]   = static_cast<std::int64_t>(broadcast.op.to);
  e["ss"]   = static_cast<std::int64_t>(broadcast.op.span.scroll);
  e["so"]   = static_cast<std::int64_t>(broadcast.op.span.start);
  e["sl"]   = static_cast<std::int64_t>(broadcast.op.span.length);
  e["src"]  = broadcast.op.source.str();
  e["sa"]   = static_cast<std::int64_t>(broadcast.op.sourceAt);
  e["slen"] = static_cast<std::int64_t>(broadcast.op.sourceLength);
  e["link"] = static_cast<std::int64_t>(broadcast.op.link);
  e["txt"]  = broadcast.primediaText;
  e["sk"]   = broadcast.authorScrollKey;
  e["name"] = broadcast.authorName;
  e["fp"]   = broadcast.authorFingerprint;
  e["co"]   = static_cast<std::int64_t>(broadcast.caretOffset);
  e["sel"]  = static_cast<std::int64_t>(broadcast.selectionLength);
  e["ts"]   = broadcast.timestamp;

  std::string out;
  lt::bencode(std::back_inserter(out), e);
  return out;
}

std::optional<SwarmContentSource::LiveOpBroadcast>
SwarmContentSource::decodeLiveOp(const std::string_view body) {
  lt::bdecode_node node;
  lt::error_code ec;
  if (lt::bdecode(body.data(), body.data() + body.size(), node, ec) != 0 ||
      node.type() != lt::bdecode_node::dict_t) {
    return std::nullopt;
  }

  LiveOpBroadcast b;
  // A peer's bytes: a hash that is not hex makes the message malformed, which
  // this decoder answers with nullopt rather than an exception it never
  // promised to throw. Every one of bdecode's strings goes through
  // lt_compat::sv() because before libtorrent 2.1 they are boost's
  // string_view, which this tree's own parsers do not take.
  const auto hStr = lt_compat::sv(node.dict_find_string_value("h"));
  if (!hStr.empty()) {
    const auto hash = InfoHash::parseHex(hStr);
    if (!hash) {
      return std::nullopt;
    }
    b.swarmHash = *hash;
  }
  const auto vStr = lt_compat::sv(node.dict_find_string_value("v"));
  if (!vStr.empty()) {
    b.version = MicroversionId::parse(vStr);
  }
  b.op.kind       = static_cast<OpKind>(node.dict_find_int_value("k", 0));
  const auto pStr = lt_compat::sv(node.dict_find_string_value("p"));
  if (!pStr.empty()) {
    b.op.parent = MicroversionId::parse(pStr);
  }
  b.op.at     = static_cast<std::uint32_t>(node.dict_find_int_value("at", 0));
  b.op.length = static_cast<std::uint32_t>(node.dict_find_int_value("len", 0));
  b.op.to     = static_cast<std::uint32_t>(node.dict_find_int_value("to", 0));
  b.op.span.scroll = static_cast<ScrollId>(node.dict_find_int_value("ss", 0));
  b.op.span.start =
      static_cast<std::uint64_t>(node.dict_find_int_value("so", 0));
  b.op.span.length =
      static_cast<std::uint64_t>(node.dict_find_int_value("sl", 0));
  const auto srcStr = lt_compat::sv(node.dict_find_string_value("src"));
  if (!srcStr.empty()) {
    b.op.source = MicroversionId::parse(srcStr);
  }
  b.op.sourceAt = static_cast<std::uint32_t>(node.dict_find_int_value("sa", 0));
  b.op.sourceLength =
      static_cast<std::uint32_t>(node.dict_find_int_value("slen", 0));
  b.op.link = static_cast<std::uint64_t>(node.dict_find_int_value("link", 0));
  b.primediaText      = std::string(node.dict_find_string_value("txt"));
  b.authorScrollKey   = std::string(node.dict_find_string_value("sk"));
  b.authorName        = std::string(node.dict_find_string_value("name"));
  b.authorFingerprint = std::string(node.dict_find_string_value("fp"));
  b.caretOffset = static_cast<std::uint32_t>(node.dict_find_int_value("co", 0));
  b.selectionLength =
      static_cast<std::uint32_t>(node.dict_find_int_value("sel", 0));
  b.timestamp = node.dict_find_int_value("ts", 0);

  return b;
}

void SwarmContentSource::broadcastLiveOp(const LiveOpBroadcast &broadcast) {
  auto populated = broadcast;
  if (populated.timestamp == 0) {
    populated.timestamp =
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::system_clock::now().time_since_epoch())
            .count();
  }

  // 1. Broadcast over libtorrent peer connections via BEP 10 extension plugin
  const auto payload = encodeLiveOp(populated);
  impl->broadcastLiveOpToPeers(populated.swarmHash, payload);

  // 2. Deliver to local session handlers
  std::scoped_lock lock(impl->liveOpsMutex);
  impl->pendingLiveOps.push_back(populated);
  for (const auto &handler : impl->liveOpHandlers) {
    if (handler) {
      handler(populated);
    }
  }
}

void SwarmContentSource::broadcastLiveOp(const InfoHash &swarmHash,
                                         const MicroversionId &version,
                                         const Op &op,
                                         const std::string_view primediaText) {
  LiveOpBroadcast b;
  b.swarmHash    = swarmHash;
  b.version      = version;
  b.op           = op;
  b.primediaText = std::string(primediaText);
  if (b.op.span.length == 0 && !primediaText.empty()) {
    b.op.span.length = static_cast<std::uint64_t>(primediaText.size());
  }
  broadcastLiveOp(b);
}

InfoHash
SwarmContentSource::collabRoomTarget(const std::string_view hostFingerprint,
                                     const std::string_view roomName) {
  InfoHash h;
  const std::string key = "xanadu:collab:" + std::string(hostFingerprint) +
                          ":" + std::string(roomName);
  h.bytes = sha1(key);
  return h;
}

void SwarmContentSource::onLiveOp(LiveOpHandler handler) {
  std::scoped_lock lock(impl->liveOpsMutex);
  impl->liveOpHandlers.push_back(std::move(handler));
}

std::vector<SwarmContentSource::LiveOpBroadcast>
SwarmContentSource::takePendingLiveOps() {
  std::scoped_lock lock(impl->liveOpsMutex);
  std::vector<LiveOpBroadcast> out;
  out.swap(impl->pendingLiveOps);
  return out;
}

std::string
SwarmContentSource::encodeScrollSealed(const ScrollSealedBroadcast &broadcast) {
  lt::entry e(lt::entry::dictionary_t);
  e["h"]  = broadcast.swarmHash.hex();
  e["sk"] = broadcast.authorScrollKey;
  e["up"] = static_cast<std::int64_t>(broadcast.sealedUpTo);
  e["ph"] = broadcast.pieceInfoHash.hex();
  e["ts"] = broadcast.timestamp;

  std::string out;
  lt::bencode(std::back_inserter(out), e);
  return out;
}

std::optional<SwarmContentSource::ScrollSealedBroadcast>
SwarmContentSource::decodeScrollSealed(const std::string_view body) {
  lt::bdecode_node node;
  lt::error_code ec;
  if (lt::bdecode(body.data(), body.data() + body.size(), node, ec) != 0 ||
      node.type() != lt::bdecode_node::dict_t) {
    return std::nullopt;
  }

  ScrollSealedBroadcast b;
  // A peer's bytes: see decodeLiveOp().
  const auto hStr = lt_compat::sv(node.dict_find_string_value("h"));
  if (!hStr.empty()) {
    const auto hash = InfoHash::parseHex(hStr);
    if (!hash) {
      return std::nullopt;
    }
    b.swarmHash = *hash;
  }
  b.authorScrollKey = std::string(node.dict_find_string_value("sk"));
  b.sealedUpTo = static_cast<std::uint64_t>(node.dict_find_int_value("up", 0));
  const auto phStr = lt_compat::sv(node.dict_find_string_value("ph"));
  if (!phStr.empty()) {
    const auto pieceHash = InfoHash::parseHex(phStr);
    if (!pieceHash) {
      return std::nullopt;
    }
    b.pieceInfoHash = *pieceHash;
  }
  b.timestamp = node.dict_find_int_value("ts", 0);
  return b;
}

void SwarmContentSource::broadcastScrollSealed(
    const ScrollSealedBroadcast &broadcast) {
  auto populated = broadcast;
  if (populated.timestamp == 0) {
    populated.timestamp =
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::system_clock::now().time_since_epoch())
            .count();
  }

  const auto payload = encodeScrollSealed(populated);
  impl->broadcastScrollSealedToPeers(populated.swarmHash, payload);

  std::scoped_lock lock(impl->scrollSealedMutex);
  impl->pendingScrollSealed.push_back(populated);
  for (const auto &handler : impl->scrollSealedHandlers) {
    if (handler) {
      handler(populated);
    }
  }
}

void SwarmContentSource::onScrollSealed(ScrollSealedHandler handler) {
  std::scoped_lock lock(impl->scrollSealedMutex);
  impl->scrollSealedHandlers.push_back(std::move(handler));
}

std::vector<SwarmContentSource::ScrollSealedBroadcast>
SwarmContentSource::takePendingScrollSealed() {
  std::scoped_lock lock(impl->scrollSealedMutex);
  std::vector<ScrollSealedBroadcast> out;
  out.swap(impl->pendingScrollSealed);
  return out;
}

} // namespace xanadu
