/**
 * @file swarm.cpp
 * @brief Fetching quoted content from another machine.
 *
 * These run only when a peer has been set up for them to talk to, which
 * `tools/swarm-netns-test.sh` does: it puts the peer in its own network
 * namespace, this process in another, and joins them with a veth pair. So the
 * two have separate network stacks, separate addresses and separate loopbacks,
 * and the only way between them is a network device -- a transfer that
 * succeeds here really did go over the wire.
 *
 * Without that setup they skip rather than fail, because a machine with no
 * peer to talk to has nothing to say about whether talking to peers works.
 */
#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <tuple>

#include "../support/scratch_dir.hpp"
#include "common/xanadu/mutable_link.hpp"
#include "common/xanadu/resolver.hpp"
#include "common/xanadu/scroll.hpp"
#include "common/xanadu/store.hpp"
#include "common/xanadu/swarm.hpp"
#include "common/xanadu/torrent.hpp"

namespace {

using namespace std::chrono_literals;

using xanadu::InfoHash;
using xanadu::MicroversionId;
using xanadu::PrimediaSpan;
using xanadu::Resolver;
using xanadu::Scroll;
using xanadu::Store;
using xanadu::SwarmContentSource;

/// Where the other peer is, as the harness reports it.
struct PeerUnderTest {
  std::string host;
  std::uint16_t port{};
  std::string torrentPath;
  std::string text;
};

[[nodiscard]] const char *env(const char *name) {
  const auto *value = std::getenv(name);
  return nullptr == value ? "" : value;
}

std::string readWholeFile(const std::string &path) {
  std::ifstream in(path, std::ios::binary);
  return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

class SwarmTest : public testing::Test {
protected:
  PeerUnderTest peer;
  std::filesystem::path downloads;

  void SetUp() override {
    const std::string host = env("XUDU_PEER_HOST");
    const std::string port = env("XUDU_PEER_PORT");
    if (host.empty() || port.empty()) {
      GTEST_SKIP() << "no peer to talk to; run tools/swarm-netns-test.sh";
    }
    peer.host        = host;
    peer.port        = static_cast<std::uint16_t>(std::stoul(port));
    peer.torrentPath = env("XUDU_PEER_TORRENT");
    peer.text        = readWholeFile(env("XUDU_PEER_TEXT"));
    ASSERT_FALSE(peer.text.empty()) << "the harness did not say what to expect";

    downloads =
        test_support::scratchRoot() /
        ("xudu-swarm-" +
         std::string(
             testing::UnitTest::GetInstance()->current_test_info()->name()));
    std::filesystem::remove_all(downloads);
    std::filesystem::create_directories(downloads);
  }

  void TearDown() override {
    if (!downloads.empty()) {
      std::filesystem::remove_all(downloads);
    }
  }

  /// A source joined to the peer's swarm and nothing else.
  [[nodiscard]] SwarmContentSource::Options options() const {
    SwarmContentSource::Options opts;
    opts.enableDht            = false;
    opts.enableLocalDiscovery = false;
    opts.enableTrackers       = false;
    opts.listenInterfaces     = "0.0.0.0:0";
    opts.readTimeout          = 30s;
    opts.metadataTimeout      = 30s;
    return opts;
  }
};

TEST_F(SwarmTest, contentArrivesFromTheOtherMachine) {
  SwarmContentSource swarm(options());
  const auto hash = swarm.addTorrent(readWholeFile(peer.torrentPath),
                                     downloads.string(), false);
  swarm.connectPeer(hash, peer.host, peer.port);

  const auto meta = swarm.metainfo(hash);
  ASSERT_TRUE((meta).has_value());

  // A range in the middle, so this is not accidentally reading a file that
  // happened to already exist.
  const auto &file = meta->files().front();
  const auto scroll =
      Scroll::ofTorrentFile(hash, 0, file.path, file.offset, file.length);

  const Resolver resolver(&swarm);
  const auto got = resolver.read(scroll, PrimediaSpan{1, 4, 5});
  EXPECT_EQ(got, peer.text.substr(4, 5));
}

TEST_F(SwarmTest, aRangeSpanningPiecesArrives) {
  SwarmContentSource swarm(options());
  const auto hash = swarm.addTorrent(readWholeFile(peer.torrentPath),
                                     downloads.string(), false);
  swarm.connectPeer(hash, peer.host, peer.port);
  const auto meta = swarm.metainfo(hash);
  ASSERT_TRUE((meta).has_value());
  ASSERT_GT(meta->pieceCount(), 1U) << "the sample needs several pieces";

  const auto &file = meta->files().front();
  const auto scroll =
      Scroll::ofTorrentFile(hash, 0, file.path, file.offset, file.length);
  const Resolver resolver(&swarm);

  // Straddling the first piece boundary, so two pieces have to be fetched and
  // both verified before anything is returned.
  const auto at  = meta->pieceLength() - 3;
  const auto got = resolver.read(scroll, PrimediaSpan{1, at, 8});
  EXPECT_EQ(got, peer.text.substr(static_cast<std::size_t>(at), 8));
}

TEST_F(SwarmTest, theWholeFileArrives) {
  SwarmContentSource swarm(options());
  const auto hash = swarm.addTorrent(readWholeFile(peer.torrentPath),
                                     downloads.string(), false);
  swarm.connectPeer(hash, peer.host, peer.port);
  const auto meta = swarm.metainfo(hash);
  ASSERT_TRUE((meta).has_value());

  const auto &file = meta->files().front();
  const auto scroll =
      Scroll::ofTorrentFile(hash, 0, file.path, file.offset, file.length);
  const Resolver resolver(&swarm);
  EXPECT_EQ(resolver.read(scroll, PrimediaSpan{1, 0, file.length}), peer.text);
}

TEST_F(SwarmTest, aMagnetGetsItsMetadataFromAPeer) {
  // The thing a magnet cannot do alone. The link names the content; the piece
  // hashes come from the other machine, and libtorrent accepts them only if
  // they hash back to the name the link carried.
  const auto meta = xanadu::Metainfo::parse(readWholeFile(peer.torrentPath));

  SwarmContentSource swarm(options());
  const auto hash = swarm.addMagnet(meta.magnet(), downloads.string());
  EXPECT_EQ(hash, meta.hash());

  // Nothing can be described yet: that is what makes it a magnet.
  EXPECT_FALSE((swarm.metainfo(hash)).has_value());

  swarm.connectPeer(hash, peer.host, peer.port);
  ASSERT_TRUE(swarm.waitForMetadata(hash, 30s))
      << "no metadata arrived from the peer";

  const auto fetched = swarm.metainfo(hash);
  ASSERT_TRUE((fetched).has_value());
  // Read back through this codebase's own parser, and it agrees about the
  // identity -- so the content really is what the magnet named.
  EXPECT_EQ(fetched->hash(), meta.hash());
  EXPECT_EQ(fetched->pieceCount(), meta.pieceCount());
  EXPECT_EQ(fetched->totalLength(), meta.totalLength());
}

TEST_F(SwarmTest,
       MetadataOnlyMagnetWaitsForExplicitDownloadAndCanDiscardPieces) {
  const auto meta = xanadu::Metainfo::parse(readWholeFile(peer.torrentPath));
  auto configured = options();
  configured.readTimeout = 250ms;
  SwarmContentSource swarm(configured);
  const auto hash = swarm.addMagnet(meta.magnet(), downloads.string(), true);
  swarm.connectPeer(hash, peer.host, peer.port);
  ASSERT_TRUE(swarm.waitForMetadata(hash, 30s));
  EXPECT_TRUE(swarm.readStream(hash, 0, meta.totalLength()).empty());
  swarm.startDownload(hash);
  const auto deadline = std::chrono::steady_clock::now() + 30s;
  std::string received;
  do {
    received = swarm.readStream(hash, 0, meta.totalLength());
  } while (received.empty() && std::chrono::steady_clock::now() < deadline);
  ASSERT_EQ(received, peer.text);
  ASSERT_TRUE(swarm.flushDownload(hash, 30s));
  EXPECT_EQ(readWholeFile((downloads / meta.name()).string()), peer.text);
  swarm.discardCachedPieces(hash);
  // Discarding the copied read buffers leaves retained disk pieces available.
  EXPECT_EQ(swarm.readStream(hash, 0, meta.totalLength()), peer.text);
}

TEST_F(SwarmTest, aDocumentQuotesContentThisMachineNeverHad) {
  // The whole argument, end to end: a document holding no content of its own,
  // whose text comes from a machine it has never met, verified on arrival.
  SwarmContentSource swarm(options());
  const auto hash = swarm.addTorrent(readWholeFile(peer.torrentPath),
                                     downloads.string(), false);
  swarm.connectPeer(hash, peer.host, peer.port);
  const auto meta = swarm.metainfo(hash);
  ASSERT_TRUE((meta).has_value());

  Store store;
  store.setContentSource(&swarm);
  const auto &file = meta->files().front();
  const auto scroll =
      Scroll::ofTorrentFile(hash, 0, file.path, file.offset, file.length);

  const auto quoted =
      store.transcludeExternal(MicroversionId{}, 0, scroll, 4, 5);

  EXPECT_EQ(store.textOf(quoted), peer.text.substr(4, 5));
  // Not one byte of it was typed here.
  EXPECT_EQ(store.primedia().size(), 0U);
}

TEST_F(SwarmTest, contentNobodyIsSeedingReadsAsNothing) {
  // No peer is introduced, so there is nowhere for the bytes to come from. The
  // read has to give up rather than block forever, and report nothing rather
  // than something plausible.
  auto opts        = options();
  opts.readTimeout = 2s;
  SwarmContentSource swarm(opts);
  const auto hash = swarm.addTorrent(readWholeFile(peer.torrentPath),
                                     downloads.string(), false);

  const auto meta = swarm.metainfo(hash);
  ASSERT_TRUE((meta).has_value());
  const auto &file = meta->files().front();
  const auto scroll =
      Scroll::ofTorrentFile(hash, 0, file.path, file.offset, file.length);

  const Resolver resolver(&swarm);
  const auto started = std::chrono::steady_clock::now();
  EXPECT_EQ(resolver.read(scroll, PrimediaSpan{1, 0, 5}), "");
  EXPECT_LT(std::chrono::steady_clock::now() - started, 20s)
      << "the read did not give up";
}

TEST_F(SwarmTest, theContentReallyCameOverTheNetwork) {
  // Guards against the transfer tests passing because the bytes happened to be
  // on disk already.
  //
  // Counting connected peers does not work: a peer with nothing left to give
  // disconnects, so by the time a completed read can be asked about, the
  // connection it used is gone. Bytes received do not go back down -- but they
  // are accumulated on libtorrent's own tick rather than the moment a piece
  // lands, so this waits for the counter rather than reading it once.
  SwarmContentSource swarm(options());
  const auto hash = swarm.addTorrent(readWholeFile(peer.torrentPath),
                                     downloads.string(), false);
  EXPECT_EQ(swarm.bytesFromPeers(hash), 0) << "nothing has been fetched yet";
  ASSERT_TRUE(std::filesystem::is_empty(downloads))
      << "the download directory has to start empty for this to prove anything";

  swarm.connectPeer(hash, peer.host, peer.port);
  const auto meta = swarm.metainfo(hash);
  ASSERT_TRUE((meta).has_value());
  const auto &file = meta->files().front();
  const auto scroll =
      Scroll::ofTorrentFile(hash, 0, file.path, file.offset, file.length);

  const Resolver resolver(&swarm);
  ASSERT_EQ(resolver.read(scroll, PrimediaSpan{1, 0, file.length}), peer.text);

  const auto deadline = std::chrono::steady_clock::now() + 10s;
  while (swarm.bytesFromPeers(hash) <= 0 &&
         std::chrono::steady_clock::now() < deadline) {
    std::ignore = swarm.metainfo(hash); // pumps the session
    std::this_thread::sleep_for(100ms);
  }
  EXPECT_GE(swarm.bytesFromPeers(hash),
            static_cast<std::int64_t>(peer.text.size()))
      << "the content did not come from a peer";

  // And it landed on this machine, in a directory that had nothing in it.
  // Nothing but the network could have put it there.
  EXPECT_FALSE(std::filesystem::is_empty(downloads));
}

/**
 * @brief Resolving a name that outlives the content it points at.
 *
 * The seeder publishes a BEP 46 mutable item under a key it mints at startup,
 * and the harness passes on the public key. So what these have to work from is
 * a name and a wire -- not an info hash, which is the thing a permascroll
 * cannot hand out because it does not know yet what it will contain.
 */
class MutableNameTest : public SwarmTest {
protected:
  xanadu::MutableLink link;

  void SetUp() override {
    SwarmTest::SetUp();
    if (IsSkipped()) {
      return;
    }
    const std::string key = env("XUDU_PEER_PUBKEY");
    if (key.empty()) {
      GTEST_SKIP() << "the peer is not publishing a name";
    }
    link = xanadu::MutableLink::parse("magnet:?xs=urn:btpk:" + key);
  }

  /// The same closed swarm, with the one network a mutable item lives on.
  [[nodiscard]] SwarmContentSource::Options dhtOptions() const {
    auto opts                          = options();
    opts.enableDht                     = true;
    opts.restrictDhtToDistinctNetworks = false;
    return opts;
  }
};

TEST_F(MutableNameTest, aNameResolvesToWhatItPointsAt) {
  SwarmContentSource swarm(dhtOptions());
  swarm.addDhtNode(peer.host, peer.port);

  const auto pointer = swarm.resolveMutable(link, 60s);
  ASSERT_TRUE(pointer.has_value()) << "the name did not resolve";

  const auto expected =
      xanadu::Metainfo::parse(readWholeFile(peer.torrentPath));
  EXPECT_EQ(pointer->hash, expected.hash());
  EXPECT_GT(pointer->sequence, 0);
}

TEST_F(MutableNameTest, contentIsFetchedFromNothingButAName) {
  // The whole point, end to end. This process is given a public key and the
  // address of a machine; it is never told an info hash. It asks the DHT what
  // the name means now, checks the answer's signature against the name itself,
  // and fetches and verifies the content that answer pointed at.
  SwarmContentSource swarm(dhtOptions());
  swarm.addDhtNode(peer.host, peer.port);

  const auto pointer = swarm.resolveMutable(link, 60s);
  ASSERT_TRUE(pointer.has_value()) << "the name did not resolve";

  // A magnet built from the resolved hash, so nothing but the DHT's answer
  // decides which content is fetched.
  const auto hash = swarm.addMagnet(
      "magnet:?xt=urn:btih:" + pointer->hash.hex(), downloads.string());
  ASSERT_EQ(hash, pointer->hash);
  swarm.connectPeer(hash, peer.host, peer.port);
  ASSERT_TRUE(swarm.waitForMetadata(hash, 30s)) << "no metadata arrived";

  const auto meta = swarm.metainfo(hash);
  ASSERT_TRUE((meta).has_value());
  const auto &file = meta->files().front();
  const auto scroll =
      Scroll::ofTorrentFile(hash, 0, file.path, file.offset, file.length);

  const Resolver resolver(&swarm);
  EXPECT_EQ(resolver.read(scroll, PrimediaSpan{1, 0, file.length}), peer.text);
}

TEST_F(MutableNameTest, aNameNobodyHasPublishedResolvesToNothing) {
  // It has to give up rather than hang, for the same reason an unseeded
  // quotation does: a document is being rendered on the other side of this.
  SwarmContentSource swarm(dhtOptions());
  swarm.addDhtNode(peer.host, peer.port);

  xanadu::MutableLink unknown;
  unknown.key = xanadu::createMutableKeys().publicKey;

  const auto started = std::chrono::steady_clock::now();
  EXPECT_FALSE(swarm.resolveMutable(unknown, 3s).has_value());
  EXPECT_LT(std::chrono::steady_clock::now() - started, 20s)
      << "the lookup did not give up";
}

TEST_F(MutableNameTest, theSaltIsPartOfTheName) {
  // The same key with a different salt is a different name, and this one holds
  // nothing. Without that, one key could carry one scroll.
  SwarmContentSource swarm(dhtOptions());
  swarm.addDhtNode(peer.host, peer.port);

  auto salted = link;
  salted.salt = "some-other-scroll";
  ASSERT_NE(salted.target(), link.target());
  EXPECT_FALSE(swarm.resolveMutable(salted, 3s).has_value());
}

TEST(LiveCollaborativeSwarmTest, bep10LiveOpEncodingAndDecoding) {
  SwarmContentSource::LiveOpBroadcast broadcast{
      .swarmHash =
          InfoHash::fromHex("0123456789abcdef0123456789abcdef01234567"),
      .version         = MicroversionId::parse("2a1"),
      .op              = xanadu::Op{.kind         = xanadu::OpKind::Insert,
                                    .parent       = MicroversionId::parse("2"),
                                    .at           = 42,
                                    .length       = 10,
                                    .to           = 0,
                                    .span         = xanadu::PrimediaSpan{1, 100, 25},
                                    .source       = MicroversionId{},
                                    .sourceAt     = 0,
                                    .sourceLength = 0,
                                    .link         = 7},
      .primediaText    = "Collaborative Text Span",
      .authorScrollKey = "btpk:"
                         "0123456789abcdef0123456789abcdef0123456789abcdef01234"
                         "56789abcdef:main",
      .authorName      = "Alice",
      .authorFingerprint =
          "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef",
      .caretOffset     = 14,
      .selectionLength = 6,
      .timestamp       = 1700000000123LL,
  };

  const auto encoded = SwarmContentSource::encodeLiveOp(broadcast);
  EXPECT_FALSE(encoded.empty());

  const auto decoded = SwarmContentSource::decodeLiveOp(encoded);
  ASSERT_TRUE(decoded.has_value());
  EXPECT_EQ(decoded->swarmHash, broadcast.swarmHash);
  EXPECT_EQ(decoded->version, broadcast.version);
  EXPECT_EQ(decoded->op.kind, broadcast.op.kind);
  EXPECT_EQ(decoded->op.parent, broadcast.op.parent);
  EXPECT_EQ(decoded->op.at, broadcast.op.at);
  EXPECT_EQ(decoded->op.length, broadcast.op.length);
  EXPECT_EQ(decoded->op.span.scroll, broadcast.op.span.scroll);
  EXPECT_EQ(decoded->op.span.start, broadcast.op.span.start);
  EXPECT_EQ(decoded->op.span.length, broadcast.op.span.length);
  EXPECT_EQ(decoded->op.link, broadcast.op.link);
  EXPECT_EQ(decoded->primediaText, broadcast.primediaText);
  EXPECT_EQ(decoded->authorScrollKey, broadcast.authorScrollKey);
  EXPECT_EQ(decoded->authorName, broadcast.authorName);
  EXPECT_EQ(decoded->authorFingerprint, broadcast.authorFingerprint);
  EXPECT_EQ(decoded->caretOffset, broadcast.caretOffset);
  EXPECT_EQ(decoded->selectionLength, broadcast.selectionLength);
  EXPECT_EQ(decoded->timestamp, broadcast.timestamp);
}

TEST(LiveCollaborativeSwarmTest, collabRoomTargetDerivation) {
  const auto target1 =
      SwarmContentSource::collabRoomTarget("alice-fp", "room-alpha");
  const auto target2 =
      SwarmContentSource::collabRoomTarget("alice-fp", "room-alpha");
  const auto target3 =
      SwarmContentSource::collabRoomTarget("bob-fp", "room-alpha");

  EXPECT_FALSE(target1.isZero());
  EXPECT_EQ(target1, target2);
  EXPECT_NE(target1, target3);
}

TEST(LiveCollaborativeSwarmTest, remoteAuthorBufferZeroPermascrollPollution) {
  Store bobStore;
  const std::string aliceScrollKey =
      "btpk:0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef:"
      "main";

  xanadu::Op op;
  op.kind        = xanadu::OpKind::Insert;
  op.parent      = MicroversionId{};
  op.at          = 0;
  op.span.scroll = 1;
  op.span.start  = 0;
  op.span.length = 18;

  const std::string liveText = "Live Collaborative";
  const auto ver = bobStore.applyRemoteLiveOp(op, liveText, aliceScrollKey);

  // Text is successfully read from Bob's store via RemoteAuthorBuffer
  EXPECT_EQ(bobStore.textOf(ver), liveText);

  // Bob's slot 0 local author permascroll is untouched (zero spool pollution)
  EXPECT_EQ(bobStore.userPermascroll().size(), 0U);

  // Remote buffer reads correctly for subspan
  PrimediaSpan subSpan{.scroll = 1, .start = 5, .length = 13};
  EXPECT_EQ(bobStore.readRemoteAuthorBuffer(subSpan), "Collaborative");

  // Clearing the remote buffer removes the live text
  bobStore.clearRemoteAuthorBuffer(aliceScrollKey);
  EXPECT_TRUE(bobStore.readRemoteAuthorBuffer(subSpan).empty());
}

TEST(LiveCollaborativeSwarmTest, broadcastAndApplyLiveOpsAcrossPeerStores) {
  SwarmContentSource peerSource;
  Store aliceStore;
  Store bobStore;

  // Alice creates initial document
  const auto rootVer = aliceStore.insert(MicroversionId{}, 0, "Hello World");
  EXPECT_EQ(aliceStore.textOf(rootVer), "Hello World");

  // Hook live op receiver on Bob's side
  std::vector<SwarmContentSource::LiveOpBroadcast> received;
  peerSource.onLiveOp([&received, &bobStore](const auto &broadcast) {
    received.push_back(broadcast);
    bobStore.applyRemoteLiveOp(broadcast.op, broadcast.primediaText);
  });

  // Alice inserts text and broadcasts live op to swarm
  const InfoHash docSwarm{};
  xanadu::Op insertOp;
  insertOp.kind   = xanadu::OpKind::Insert;
  insertOp.parent = MicroversionId{};
  insertOp.at     = 0;

  peerSource.broadcastLiveOp(docSwarm, rootVer, insertOp, "Hello World");

  // Verify Bob received and applied the live op
  EXPECT_EQ(received.size(), 1U);
  EXPECT_EQ(bobStore.textOf(rootVer), "Hello World");

  // Alice performs an edit
  const auto editVer =
      aliceStore.insert(rootVer, 11, " from Collaborative Swarm!");
  EXPECT_EQ(aliceStore.textOf(editVer),
            "Hello World from Collaborative Swarm!");

  xanadu::Op editOp;
  editOp.kind   = xanadu::OpKind::Insert;
  editOp.parent = rootVer;
  editOp.at     = 11;

  peerSource.broadcastLiveOp(docSwarm, editVer, editOp,
                             " from Collaborative Swarm!");

  // Verify Bob's store synchronized Alice's edit in real time
  EXPECT_EQ(received.size(), 2U);
  EXPECT_EQ(bobStore.textOf(editVer), "Hello World from Collaborative Swarm!");
  EXPECT_EQ(bobStore.userPermascroll().size(), 0U);

  const auto pending = peerSource.takePendingLiveOps();
  EXPECT_EQ(pending.size(), 2U);
  EXPECT_TRUE(peerSource.takePendingLiveOps().empty());
}

TEST(LiveCollaborativeSwarmTest,
     anonymousRemoteAuthorUsesNoPublisherAndDoesNotAliasNamedAuthors) {
  Store receiver;
  const auto namedPublisher = xanadu::createMutableKeys().publicKey;
  const auto namedKey       = "btpk:" + namedPublisher.hex() + ":named-author";

  xanadu::Op namedOp;
  namedOp.kind        = xanadu::OpKind::Insert;
  namedOp.parent      = MicroversionId{};
  namedOp.at          = 0;
  namedOp.span.length = 5;
  const auto namedVersion =
      receiver.applyRemoteLiveOp(namedOp, "Named", namedKey);

  xanadu::Op anonymousOp;
  anonymousOp.kind        = xanadu::OpKind::Insert;
  anonymousOp.parent      = namedVersion;
  anonymousOp.at          = 5;
  anonymousOp.span.length = 5;
  const auto finalVersion = receiver.applyRemoteLiveOp(anonymousOp, "Other");

  EXPECT_EQ(receiver.textOf(finalVersion), "NamedOther");
  EXPECT_EQ(receiver.readRemoteAuthorBuffer({1, 0, 5}), "Named");
  EXPECT_EQ(receiver.readRemoteAuthorBuffer({2, 0, 5}), "Other");
  const auto namedScroll     = receiver.scroll(1);
  const auto anonymousScroll = receiver.scroll(2);
  ASSERT_TRUE(namedScroll);
  ASSERT_TRUE(anonymousScroll);
  ASSERT_TRUE(namedScroll->publisher);
  EXPECT_EQ(*namedScroll->publisher, namedPublisher);
  EXPECT_FALSE(anonymousScroll->publisher);
  EXPECT_EQ(anonymousScroll->salt, "remote_author");
  EXPECT_EQ(receiver.userPermascroll().size(), 0U);
}

TEST(LiveCollaborativeSwarmTest, unsealedRemoteSpanResolvesLiveTextAndHoles) {
  Store bobStore;
  const std::string aliceScrollKey =
      "btpk:abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789:"
      "main";

  xanadu::Op op;
  op.kind        = xanadu::OpKind::Insert;
  op.parent      = MicroversionId{};
  op.at          = 0;
  op.span.scroll = 1;
  op.span.start  = 100;
  op.span.length = 15;

  const std::string liveText = "Unsealed Text! ";
  const auto ver = bobStore.applyRemoteLiveOp(op, liveText, aliceScrollKey);

  // Bob's slot 0 permascroll is untouched (zero spool pollution)
  EXPECT_EQ(bobStore.userPermascroll().size(), 0U);

  // Resolving present unsealed remote span returns VerifiedBytes with live text
  PrimediaSpan liveSpan{.scroll = 1, .start = 100, .length = 15};
  const auto resLive = bobStore.resolve(liveSpan);
  EXPECT_EQ(resLive.status, xanadu::ResolutionStatus::VerifiedBytes);
  EXPECT_EQ(resLive.text, liveText);

  // Resolving absent unsealed span on external scroll returns Unsealed Hole
  PrimediaSpan absentSpan{.scroll = 1, .start = 200, .length = 10};
  const auto resAbsent = bobStore.resolve(absentSpan);
  EXPECT_EQ(resAbsent.status, xanadu::ResolutionStatus::WithheldRedacted);
  ASSERT_TRUE(resAbsent.holeRecord.has_value());
  EXPECT_EQ(resAbsent.holeRecord->reason, xanadu::HoleReason::Unsealed);
  EXPECT_EQ(resAbsent.holeRecord->at, 200U);
  EXPECT_EQ(resAbsent.holeRecord->length, 10U);
}

TEST(LiveCollaborativeSwarmTest, trimRemoteAuthorBufferOnSealedNotification) {
  Store bobStore;
  const std::string aliceScrollKey =
      "btpk:111122223333444455556666777788889999aaaabbbbccccddddeeeeffff0000:"
      "main";

  xanadu::Op op1;
  op1.kind        = xanadu::OpKind::Insert;
  op1.parent      = MicroversionId{};
  op1.at          = 0;
  op1.span.scroll = 1;
  op1.span.start  = 0;
  op1.span.length = 8;
  bobStore.applyRemoteLiveOp(op1, "ChunkOne", aliceScrollKey);

  xanadu::Op op2;
  op2.kind        = xanadu::OpKind::Insert;
  op2.parent      = MicroversionId::parse("1");
  op2.at          = 8;
  op2.span.scroll = 1;
  op2.span.start  = 8;
  op2.span.length = 8;
  bobStore.applyRemoteLiveOp(op2, "ChunkTwo", aliceScrollKey);

  PrimediaSpan span1{.scroll = 1, .start = 0, .length = 8};
  PrimediaSpan span2{.scroll = 1, .start = 8, .length = 8};

  EXPECT_EQ(bobStore.readRemoteAuthorBuffer(span1), "ChunkOne");
  EXPECT_EQ(bobStore.readRemoteAuthorBuffer(span2), "ChunkTwo");

  // Trim sealed bytes up to offset 8 (ChunkOne is now sealed in BitTorrent)
  bobStore.trimRemoteAuthorBuffer(aliceScrollKey, 8);

  // ChunkOne is flushed from ephemeral buffer
  EXPECT_TRUE(bobStore.readRemoteAuthorBuffer(span1).empty());
  // ChunkTwo is retained
  EXPECT_EQ(bobStore.readRemoteAuthorBuffer(span2), "ChunkTwo");

  // Fully trim remaining bytes
  bobStore.trimRemoteAuthorBuffer(aliceScrollKey, 16);
  EXPECT_TRUE(bobStore.readRemoteAuthorBuffer(span2).empty());
}

TEST(LiveCollaborativeSwarmTest,
     scrollSealedBroadcastSerializationAndDelivery) {
  SwarmContentSource peerSource;

  SwarmContentSource::ScrollSealedBroadcast original{
      .swarmHash =
          InfoHash::fromHex("0123456789abcdef0123456789abcdef01234567"),
      .authorScrollKey = "btpk:testkey:salt",
      .sealedUpTo      = 65536,
      .pieceInfoHash =
          InfoHash::fromHex("fedcba9876543210fedcba9876543210fedcba98"),
      .timestamp = 1725667200000LL,
  };

  // 1. Test Bencode encode / decode round-trip
  const auto encoded = SwarmContentSource::encodeScrollSealed(original);
  EXPECT_FALSE(encoded.empty());

  const auto decoded = SwarmContentSource::decodeScrollSealed(encoded);
  ASSERT_TRUE(decoded.has_value());
  EXPECT_EQ(decoded->swarmHash, original.swarmHash);
  EXPECT_EQ(decoded->authorScrollKey, original.authorScrollKey);
  EXPECT_EQ(decoded->sealedUpTo, original.sealedUpTo);
  EXPECT_EQ(decoded->pieceInfoHash, original.pieceInfoHash);
  EXPECT_EQ(decoded->timestamp, original.timestamp);

  // 2. Test Broadcast delivery
  std::vector<SwarmContentSource::ScrollSealedBroadcast> received;
  peerSource.onScrollSealed(
      [&received](const auto &broadcast) { received.push_back(broadcast); });

  peerSource.broadcastScrollSealed(original);

  EXPECT_EQ(received.size(), 1U);
  EXPECT_EQ(received.front().authorScrollKey, "btpk:testkey:salt");
  EXPECT_EQ(received.front().sealedUpTo, 65536U);

  const auto pending = peerSource.takePendingScrollSealed();
  EXPECT_EQ(pending.size(), 1U);
  EXPECT_TRUE(peerSource.takePendingScrollSealed().empty());
}

} // namespace

// A peer's malformed hash is a malformed message: nullopt, as the decoder
// promises, rather than an exception thrown out of the message handler.
TEST(SwarmContentSourceTest, aBroadcastWithANonHexHashIsRejectedNotThrown) {
  const std::string notHexHash =
      "d1:h40:zzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzze";
  EXPECT_FALSE(SwarmContentSource::decodeLiveOp(notHexHash).has_value());
  EXPECT_FALSE(SwarmContentSource::decodeScrollSealed(notHexHash).has_value());
}
