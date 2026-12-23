/**
 * @file identity_network_controller.hpp
 * @brief BEP 10 peer/torrent plugins, piece validation, and peer isolation.
 */
#ifndef XUDU_IDENTITY_NETWORK_CONTROLLER_HPP
#define XUDU_IDENTITY_NETWORK_CONTROLLER_HPP

#include <deque>
#include <expected>
#include <functional>
#include <libtorrent/alert_types.hpp>
#include <libtorrent/bdecode.hpp>
#include <libtorrent/entry.hpp>
#include <libtorrent/extensions.hpp>
#include <libtorrent/peer_connection_handle.hpp>
#include <libtorrent/session.hpp>
#include <libtorrent/span.hpp>
#include <libtorrent/torrent_handle.hpp>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

#include "../torrent.hpp"
#include "../transcopyright_crypto.hpp"
#include "../user_permascroll.hpp"
#include "identity_layout.hpp"
#include "identity_serialization.hpp"
#include "identity_validation.hpp"
#include "payment_verifier.hpp"

namespace xanadu::identity {

/**
 * @struct TranscopyrightOffer
 * @brief A span this node sells, and the key that opens it.
 *
 * The CEK is the whole of what a reader is paying for, so this never leaves
 * the author's machine except wrapped under a paying reader's public key.
 */
struct TranscopyrightOffer {
  Hash32 keyId;
  xanadu::TranscopyrightDescriptor descriptor{};
  crypto::Key32 cek{};
};

inline constexpr const char *kExtIdentityLookupName = "xanadu_identity_lookup";
inline constexpr const char *kExtOracleVoteName     = "xanadu_oracle_vote";
inline constexpr const char *kExtOracleVerifyName   = "xanadu_oracle_verify";
inline constexpr const char *kExtTranscopyrightName = "xanadu_transcopyright";

// Keep local IDs clear of libtorrent built-ins; outgoing IDs are negotiated.
inline constexpr int kExtIdentityLookupMsgId     = 24;
inline constexpr int kExtOracleVoteMsgId         = 25;
inline constexpr int kExtOracleVerifyMsgId       = 26;
inline constexpr int kExtTranscopyrightMsgId     = 27;
inline constexpr const char *kExtVortexActorName = "xanadu_vortex_actor";
inline constexpr int kExtVortexActorMsgId        = 6;

/// How long an invoice stands. Short, because the challenge inside it is
/// single-use and held in memory until spent: a long window is an author
/// holding open state for readers who wandered off.
inline constexpr std::uint64_t kInvoiceLifetimeSeconds = 300ULL;

class IdentityNetworkController;

/**
 * @class IdentityPeerPlugin
 * @brief BEP 10 extension plugin per peer connection.
 */
class IdentityPeerPlugin
    : public libtorrent::peer_plugin,
      public std::enable_shared_from_this<IdentityPeerPlugin> {
public:
  IdentityPeerPlugin(libtorrent::peer_connection_handle pc,
                     const InfoHash &swarmHash,
                     IdentityNetworkController *controller);
  ~IdentityPeerPlugin() override;

  [[nodiscard]] libtorrent::string_view type() const override {
    return "xanadu_identity_peer_plugin";
  }

  void add_handshake(libtorrent::entry &h) override;
  bool on_extension_handshake(const libtorrent::bdecode_node &node) override;
  bool on_extended(int length, int msg,
                   libtorrent::span<char const> body) override;
  void tick() override;

  // Connection gate & Challenge-Response
  bool sendAuthChallenge(const Hash32 &nonce);
  bool sendAuthResponse(const Hash32 &nonce, const Fingerprint &claimed,
                        const std::array<std::uint8_t, 32> &devicePublicKey,
                        const Signature64 &sig);
  bool sendIdentityQuery(const Fingerprint &fp);
  bool sendIdentityResponse(const IdentityEntry &entry,
                            const LedgerMerkleProof &proof);
  bool sendVoteBroadcast(const VoteEntry &vote);
  bool sendEmailVerifyRequest(const EmailVerifyRequestMsg &req);
  bool sendTcInvoiceQuery(const TcInvoiceQueryMsg &query);
  bool sendTcInvoiceResponse(const TcInvoiceResponseMsg &resp);
  bool sendTcSettleRequest(const TcSettleRequestMsg &req);
  bool sendTcKeyDelivery(const TcKeyDeliveryMsg &delivery);
  bool sendDeviceRevocationBroadcast(const DeviceRevocationRecord &rec);
  bool sendActorMessage(const ActorMessage &message);

  /// The owner must authorize signed capability and budgets before execution.
  /// With no owner installed every actor request is refused.
  using ActorHandler =
      std::function<bool(const Fingerprint &, const ActorMessage &)>;
  IdentityPeerPlugin *setActorHandler(ActorHandler handler) {
    actorHandler_ = std::move(handler);
    return this;
  }

  void isolateAndDisconnect(std::string_view reason);

  [[nodiscard]] bool isAuthenticated() const noexcept {
    return isAuthenticated_;
  }
  [[nodiscard]] bool isIsolated() const noexcept { return isIsolated_; }
  [[nodiscard]] const std::optional<Fingerprint> &
  authenticatedIdentity() const noexcept {
    return authenticatedIdentity_;
  }
  [[nodiscard]] const InfoHash &swarmHash() const noexcept {
    return swarmHash_;
  }

  /// The challenge this connection is waiting on an answer to. Public because
  /// it is sent to the peer the moment it is generated -- it is unpredictable,
  /// not secret -- and because a test cannot otherwise answer a random one.
  [[nodiscard]] const std::optional<Hash32> &
  pendingChallengeNonce() const noexcept {
    return pendingChallengeNonce_;
  }

  /**
   * @brief Begin buying the span @p keyId opens, over this connection.
   *
   * Mints the ephemeral X25519 keypair the CEK will come back wrapped under
   * and asks for an invoice. Recording the purchase before asking is what
   * lets the reader tell an answer to its own question from an invoice a peer
   * sent unprompted.
   *
   * @param ticket Whatever the configured settlement system calls proof of
   *        payment. Opaque here; only the seeder's PaymentVerifier reads it.
   */
  bool beginTranscopyrightPurchase(const Hash32 &keyId,
                                   std::uint64_t requestedBytes,
                                   const Fingerprint &payerWallet,
                                   std::string ticket);

  /// Whether this connection is part-way through buying @p keyId.
  [[nodiscard]] bool isPurchasing(const Hash32 &keyId) const {
    return pendingPurchases_.contains(keyId);
  }

  /// The last identity this peer sent that proved to be in the ledger we
  /// follow. Empty until one does: an entry whose proof did not check is not
  /// a weaker answer to be kept with a caveat, it is an answer to discard.
  [[nodiscard]] const std::optional<IdentityEntry> &
  lastVerifiedIdentity() const noexcept {
    return lastVerifiedIdentity_;
  }

  /**
   * @brief Divert outgoing frames instead of writing them to the connection.
   *
   * The peer wire is otherwise only reachable through a live libtorrent
   * connection, which meant none of these handlers could be exercised without
   * two real peers -- and that is how four of them came to be
   * decode-and-discard stubs that nothing noticed. With a sink, two plugins
   * can be wired to each other in a test and the whole exchange driven
   * through the real encoders and decoders.
   */
  using FrameSink = std::function<bool(int remoteExtId, std::string_view)>;
  void setFrameSink(FrameSink sink) { frameSink_ = std::move(sink); }

private:
  /// A purchase this connection has started but not finished. The private
  /// half of kemKeys never leaves the process: it is what makes the delivered
  /// CEK readable here and nowhere else.
  struct PendingPurchase {
    crypto::X25519KeyPair kemKeys{};
    Fingerprint payerWallet;
    std::string ticket;
    TcInvoiceResponseMsg invoice{};
  };

  bool sendExtendedRaw(int remoteExtId, std::string_view payload);

  libtorrent::peer_connection_handle pc_;
  InfoHash swarmHash_;
  IdentityNetworkController *controller_{nullptr};

  int remoteIdentityLookupId_{0};
  int remoteOracleVoteId_{0};
  int remoteOracleVerifyId_{0};
  int remoteTranscopyrightId_{0};
  int remoteVortexActorId_{0};
  std::uint16_t remoteDirectPort_{0};
  ActorHandler actorHandler_;

  bool isAuthenticated_{false};
  bool isIsolated_{false};
  std::optional<Fingerprint> authenticatedIdentity_;
  std::optional<Hash32> pendingChallengeNonce_;
  std::map<Hash32, PendingPurchase> pendingPurchases_;
  std::optional<IdentityEntry> lastVerifiedIdentity_;
  FrameSink frameSink_;
};

/**
 * @class IdentityTorrentPlugin
 * @brief Torrent plugin managing peer plugins and broadcast distribution.
 */
class IdentityTorrentPlugin : public libtorrent::torrent_plugin {
public:
  IdentityTorrentPlugin(libtorrent::torrent_handle handle,
                        const InfoHash &swarmHash,
                        IdentityNetworkController *controller);
  ~IdentityTorrentPlugin() override;

  std::shared_ptr<libtorrent::peer_plugin>
  new_connection(const libtorrent::peer_connection_handle &pc) override;

  void broadcastVote(const VoteEntry &vote);
  void broadcastIdentity(const IdentityEntry &entry,
                         const LedgerMerkleProof &proof);
  void broadcastDeviceRevocation(const DeviceRevocationRecord &rec);

  [[nodiscard]] const InfoHash &swarmHash() const noexcept {
    return swarmHash_;
  }

private:
  libtorrent::torrent_handle handle_;
  InfoHash swarmHash_;
  IdentityNetworkController *controller_{nullptr};
  std::mutex mutex_;
  std::vector<std::weak_ptr<IdentityPeerPlugin>> peers_;
};

/**
 * @class IdentityNetworkController
 * @brief High-level controller managing ledger validation, BEP 10 events,
 *        and peer quarantine.
 */
class IdentityNetworkController {
public:
  struct Options {
    std::optional<Fingerprint> localFingerprint;
    /// The Ed25519 keypair this node signs challenges with. Was an
    /// std::optional<Signature64> -- a signature type holding a key -- which
    /// could not sign anything, so the code that "signed" a challenge sent
    /// the field verbatim and the same bytes answered every challenge.
    std::optional<MutableKeys> localDeviceKeys;
    bool isOracleNode{false};
  };

  IdentityNetworkController();
  explicit IdentityNetworkController(Options options);
  ~IdentityNetworkController();

  /// Reference to underlying cryptographic validation pipeline.
  [[nodiscard]] EnginePipeline &pipeline() noexcept { return pipeline_; }
  [[nodiscard]] const EnginePipeline &pipeline() const noexcept {
    return pipeline_;
  }

  /// Reference to Hashcash proof-of-work engine.
  [[nodiscard]] HashcashEngine &hashcashEngine() noexcept {
    return hashcashEngine_;
  }
  [[nodiscard]] const HashcashEngine &hashcashEngine() const noexcept {
    return hashcashEngine_;
  }

  /// Options getter.
  [[nodiscard]] const Options &options() const noexcept { return options_; }

  /**
   * @brief Record that @p masterFingerprint has delegated signing authority
   *        to a device key, having checked that it really did.
   *
   * @param delegation The attestation, as published by the master.
   * @param masterPublicKeyArmored The master's Ed25519 public key.
   * @return false, changing nothing, when the delegation does not verify.
   *
   * This is the only way a device key becomes acceptable for peer
   * authentication. Everything the peer wire trusts descends from a call to
   * this that returned true.
   */
  bool trustDelegation(const DeviceDelegation &delegation,
                       std::string_view masterPublicKeyArmored);
  bool trustDelegation(const DeviceDelegation &delegation,
                       const PubKey32 &masterPubKey);

  /**
   * @brief Register a span this node sells, and the key that opens it.
   *
   * Only the author holds this. A seeder that has not been given an offer for
   * a keyId cannot invoice for it and cannot deliver it, which is what stops
   * a relay from selling somebody else's work.
   */
  void offerTranscopyright(const TranscopyrightOffer &offer);

  /// The offer for @p keyId, if this node has one.
  [[nodiscard]] std::optional<TranscopyrightOffer>
  transcopyrightOffer(const Hash32 &keyId) const;

  /**
   * @brief Mint a single-use payment challenge for @p keyId.
   *
   * Binds a settlement request to the invoice that prompted it: a request
   * quoting a challenge this node never issued, or one already spent, is a
   * replay.
   */
  [[nodiscard]] Hash32 issuePaymentChallenge(const Hash32 &keyId);

  /// Spend a challenge. False if it was never issued for @p keyId, or has
  /// already been used -- both of which mean the request cannot be honoured.
  [[nodiscard]] bool consumePaymentChallenge(const Hash32 &keyId,
                                             const Hash32 &challenge);

  /// How this node decides it has been paid. Defaults to RefusingVerifier:
  /// a node not told how it gets paid is not one that gives things away.
  void setPaymentVerifier(std::shared_ptr<PaymentVerifier> verifier);
  [[nodiscard]] PaymentVerifier &paymentVerifier() const noexcept {
    return *paymentVerifier_;
  }

  /// Where a reader's unlocked keys go. Set by whatever owns the Resolver,
  /// since the wire layer has no business knowing about content caches.
  using CekSink =
      std::function<void(const Hash32 &keyId, const crypto::Key32 &cek,
                         std::uint64_t pricePaid, std::string_view currency)>;
  void setCekSink(CekSink sink);
  void deliverUnlockedCek(const Hash32 &keyId, const crypto::Key32 &cek,
                          std::uint64_t pricePaid,
                          std::string_view currency) const;

  /**
   * @brief The device key @p fingerprint is known to have delegated to, if
   *        any.
   *
   * std::nullopt means no verified delegation has been seen, which is a
   * refusal rather than a gap: a peer claiming an identity we have no
   * delegation for cannot be distinguished from one impersonating it.
   */
  [[nodiscard]] std::optional<std::array<std::uint8_t, 32>>
  deviceKeyFor(const Fingerprint &fingerprint) const;

  /**
   * @brief Intercepts piece_finished_alert for identities.torrent and
   * validates.
   *
   * @param alert The piece_finished_alert from libtorrent.
   * @param pieceData Raw buffer of the passed piece.
   * @return Success, or ValidationError if the block violated ledger rules.
   */
  [[nodiscard]] std::expected<void, ValidationError>
  onPiecePassed(const libtorrent::piece_finished_alert &alert,
                std::span<const std::uint8_t> pieceData);

  /// Handles incoming vote from a peer.
  void handleIncomingVote(const VoteEntry &vote);

  /// Handles incoming fast-path device revocation broadcast.
  void handleIncomingDeviceRevocation(const DeviceRevocationRecord &rec);

  /// Peer quarantine tracking.
  void quarantinePeer(std::string_view peerAddress);
  [[nodiscard]] bool isPeerQuarantined(std::string_view peerAddress) const;

  // --- Tier 1 Fast-Path Transient Quarantine Cache (TQC) ---
  void quarantineDevice(const DeviceRevocationRecord &rec);
  void quarantineDevice(const PubKey32 &deviceKey, std::uint64_t serial = 0);
  [[nodiscard]] bool isDeviceQuarantined(const PubKey32 &deviceKey) const;
  [[nodiscard]] bool isSerialQuarantined(std::uint64_t serial) const;

  /// Hook to attach IdentityTorrentPlugin to a libtorrent session.
  void attachToSession(libtorrent::session &session,
                       const InfoHash &ledgerHash);

  /// Access to active torrent plugin for broadcasting, if attached.
  void registerTorrentPlugin(std::shared_ptr<IdentityTorrentPlugin> plugin);
  void broadcastDeviceRevocation(const DeviceRevocationRecord &rec);

  /// Installed once on the controller; applies to existing and future peers.
  /// The handler runs on libtorrent's owner thread and should only enqueue.
  using ActorHandler = IdentityPeerPlugin::ActorHandler;
  IdentityNetworkController *setActorHandler(ActorHandler handler);
  [[nodiscard]] bool dispatchActorMessage(const Fingerprint &identity,
                                          const ActorMessage &message) const;
  /// Thread-safe bounded enqueue. Actual sends happen in authenticated peer
  /// tick callbacks, never from the application or render thread.
  [[nodiscard]] bool sendActorMessage(const Fingerprint &identity,
                                      const ActorMessage &message);
  void pumpActorMessages(IdentityPeerPlugin &peer);
  /// How many messages `sendActorMessage` has refused for want of room, per
  /// row (`identity.actor_queue.max_messages` or `max_per_peer`): a refusal
  /// that returns `false` has no error to carry its key, so the tally does.
  [[nodiscard]] std::vector<std::pair<std::string_view, std::uint64_t>>
  actorQueueRefusals() const;

  /// Direct side-channel endpoint advertisement and discovery via BEP 10.
  using DirectPeerHandler = std::function<void(
      const Fingerprint &, std::string_view address, std::uint16_t port)>;
  IdentityNetworkController *setDirectPort(std::uint16_t port) noexcept {
    directPort_ = port;
    return this;
  }
  [[nodiscard]] std::uint16_t directPort() const noexcept {
    return directPort_;
  }
  IdentityNetworkController *setDirectPeerHandler(DirectPeerHandler handler);
  void notifyDirectPeer(const Fingerprint &identity, std::string_view address,
                        std::uint16_t port) const;

private:
  /// In-memory Tier 1 Transient Quarantine Cache (TQC)
  struct TransientQuarantineCache {
    std::unordered_set<PubKey32, PubKeyHash> revokedDeviceKeys;
    std::unordered_set<std::uint64_t> revokedSerials;
    std::vector<DeviceRevocationRecord> records;
  };

  Options options_;
  EnginePipeline pipeline_;
  HashcashEngine hashcashEngine_;
  std::mutex quarantineMutex_;
  std::unordered_set<std::string> quarantinedPeers_;

  mutable std::mutex tqcMutex_;
  TransientQuarantineCache tqc_;
  std::vector<std::weak_ptr<IdentityTorrentPlugin>> torrentPlugins_;

  mutable std::mutex delegationMutex_;
  std::map<Fingerprint, std::array<std::uint8_t, 32>> delegatedDeviceKeys_;

  mutable std::mutex transcopyrightMutex_;
  std::map<Hash32, TranscopyrightOffer> offers_;
  /// Outstanding challenges per keyId. A set rather than a single value
  /// because several readers can be part-way through buying the same span.
  std::map<Hash32, std::set<Hash32>> openChallenges_;
  std::shared_ptr<PaymentVerifier> paymentVerifier_{
      std::make_shared<RefusingVerifier>()};
  CekSink cekSink_;
  mutable std::mutex actorMutex_;
  ActorHandler actorHandler_;
  std::map<Fingerprint, std::deque<ActorMessage>> actorOutgoing_;
  std::size_t actorOutgoingCount_{};
  std::map<std::string_view, std::uint64_t> actorQueueRefusals_;
  std::uint16_t directPort_{0};
  DirectPeerHandler directPeerHandler_;
};

} // namespace xanadu::identity

#endif // XUDU_IDENTITY_NETWORK_CONTROLLER_HPP
