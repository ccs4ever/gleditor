/**
 * @file provenance.cpp
 * @brief The authorship record, its signature, and what it is sealed into.
 *
 * The ed25519 key a publication is signed with is minted by this program and
 * bound to no person; it answers "the same publisher as last time" and nothing
 * about who that is. The record tested here is the other half: a person's name
 * and email, signed with their Ed25519 author key, written before the content
 * is sealed and sealed into the same torrent -- so the info hash covers the
 * content and the claim about who wrote it together, and neither can be
 * swapped for another afterwards.
 *
 * The signing tests need gpg and a keyring to sign with. They make their own
 * in a temporary directory rather than touching anybody's, and say so and skip
 * when the environment will not let them: a machine without gpg cannot publish
 * either, and that is a fact about the machine rather than a failure here.
 */
#include <gtest/gtest.h>

#include <array>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

#include "../support/scratch_dir.hpp"
#include "common/xanadu/binary_ops.hpp"
#include "common/xanadu/provenance.hpp"
#include "common/xanadu/publication.hpp"
#include "common/xanadu/store.hpp"
#include "common/xanadu/torrent.hpp"

namespace {

using xanadu::Author;
using xanadu::MicroversionId;
using xanadu::Provenance;
using xanadu::Scroll;
using xanadu::SignedProvenance;
using xanadu::Store;

/// A record with every field filled in, including the awkward ones.
Provenance sample() {
  Provenance record;
  record.author.name       = "Ada Lovelace";
  record.author.email      = "ada@example.org";
  record.author.signingKey = "0xDEADBEEF";
  record.title             = "Notes: on the Analytical Engine";
  record.salt              = "notes";
  record.publisher         = std::string(64, 'a');
  record.permascroll       = "btpk:" + std::string(64, 'a') + ":permascroll";
  record.version           = "2a4";
  record.published         = 1700000000;
  record.contentLength     = 4096;
  record.contentDigest     = std::string(64, 'b');
  record.quotes            = {"btpk:" + std::string(64, 'c') + ":permascroll"};
  return record;
}

/// The same record, asking to be signed by the key the Keyring below makes.
Provenance signable() {
  auto record              = sample();
  record.author.signingKey = "ada@example.org";
  return record;
}

/**
 * @brief A keyring of its own, with one key in it.
 *
 * The home directory is short and outside the store because gpg-agent's socket
 * lives in it and a long path exceeds what a unix socket name can hold -- an
 * error that reads as "no agent running" and is nothing of the kind.
 */
class Keyring {
public:
  Keyring() {
    path =
        test_support::scratchRoot() / ("xudu-gpg-" + std::to_string(getpid()));
    std::error_code ignored;
    std::filesystem::remove_all(path, ignored);
    std::filesystem::create_directories(path);
    std::filesystem::permissions(path, std::filesystem::perms::owner_all,
                                 std::filesystem::perm_options::replace,
                                 ignored);
    setenv("GNUPGHOME", path.c_str(), 1);

    // Loopback, because there is no terminal here to type a passphrase into
    // and the key is made without one.
    {
      std::ofstream agent(path / "gpg-agent.conf");
      agent << "allow-loopback-pinentry\n";
      std::ofstream options(path / "gpg.conf");
      options << "pinentry-mode loopback\n";
    }
    made = 0 == std::system(("gpg --batch --passphrase '' --quick-generate-key "
                             "'Ada Lovelace <ada@example.org>' ed25519 sign "
                             "never >/dev/null 2>&1"));
  }
  ~Keyring() {
    std::system("gpgconf --kill gpg-agent >/dev/null 2>&1");
    std::error_code ignored;
    std::filesystem::remove_all(path, ignored);
    unsetenv("GNUPGHOME");
  }

  Keyring(const Keyring &)            = delete;
  Keyring &operator=(const Keyring &) = delete;
  Keyring(Keyring &&)                 = delete;
  Keyring &operator=(Keyring &&)      = delete;

  /// Whether there is a key here to sign with.
  [[nodiscard]] bool usable() const { return made; }

private:
  std::filesystem::path path;
  bool made{};
};

} // namespace

// The record is deterministic TSV so it can be signed and compared bytewise.
TEST(ProvenanceTest, theRecordExplainsItselfAndNamesTheAuthor) {
  const auto tsv = sample().toTsv();
  EXPECT_TRUE(tsv.contains("author\tAda Lovelace\n"));
  EXPECT_TRUE(tsv.contains("email\tada@example.org\n"));
  // And what it covers, so a reader with the bytes can tell whether the record
  // is about what arrived with it.
  EXPECT_TRUE(tsv.contains("content_length\t4096\n"));
  EXPECT_TRUE(tsv.contains("content_sha256\t"));
}

TEST(ProvenanceTest, everyFieldComesBackOutAgain) {
  const auto record = sample();
  const auto read   = xanadu::parseProvenance(record.toTsv());
  ASSERT_TRUE(read.has_value());
  EXPECT_EQ(read->author, record.author);
  // A title with a colon in it is ordinary and has no structural meaning in
  // TSV.
  EXPECT_EQ(read->title, record.title);
  EXPECT_EQ(read->salt, record.salt);
  EXPECT_EQ(read->publisher, record.publisher);
  EXPECT_EQ(read->permascroll, record.permascroll);
  EXPECT_EQ(read->version, record.version);
  EXPECT_EQ(read->published, record.published);
  EXPECT_EQ(read->contentLength, record.contentLength);
  EXPECT_EQ(read->contentDigest, record.contentDigest);
  EXPECT_EQ(read->quotes, record.quotes);
}

TEST(ProvenanceTest, aNameWithQuotesAndNewlinesInItSurvives) {
  Provenance record   = sample();
  record.author.name  = "A \"quoted\" name\nwith a line break";
  record.author.email = "odd@example.org";
  const auto read     = xanadu::parseProvenance(record.toTsv());
  ASSERT_TRUE(read.has_value());
  EXPECT_EQ(read->author.name, record.author.name);
}

TEST(ProvenanceTest, textThatIsNotARecordIsNotReadAsOne) {
  EXPECT_FALSE(xanadu::parseProvenance("").has_value());
  EXPECT_FALSE(xanadu::parseProvenance("# not TSV\n").has_value());
  // A record with no author names nobody, whatever else it says.
  EXPECT_FALSE(xanadu::parseProvenance("title\tSomething\n").has_value());
}

TEST(ProvenanceTest, signingRefusesForAnAuthorWithNoNameOrEmail) {
  Provenance record;
  record.title = "Anonymous";
  EXPECT_THROW(std::ignore = xanadu::signProvenance(record),
               std::runtime_error);

  record.author.name = "Only a name";
  EXPECT_THROW(std::ignore = xanadu::signProvenance(record),
               std::runtime_error);
}

// What the whole thing rests on: signing makes the signature, and accepts it.
// Not this program's own verifier agreeing with this program's own signer,
// which would prove nothing about whether anybody else can check it.
TEST(ProvenanceTest, signsTheRecordAndAcceptsItAgain) {
  const Keyring keys;
  if (!keys.usable()) {
    GTEST_SKIP() << "no gpg keyring could be made here";
  }

  const auto record  = signable();
  const auto signed_ = xanadu::signProvenance(record);
  EXPECT_EQ(signed_.tsv, record.toTsv());
  EXPECT_TRUE(signed_.signature.starts_with("-----BEGIN PGP SIGNATURE-----"));

  const auto check = xanadu::verifyProvenance(signed_);
  EXPECT_TRUE(check.signatureValid) << check.detail;
  EXPECT_TRUE(check.keyTrusted) << "the key was made here, so it is ours";
  EXPECT_TRUE(check.signer.contains("Ada Lovelace")) << check.signer;
  EXPECT_FALSE(check.fingerprint.empty());
}

// The point of signing the record rather than trusting it: a record altered
// after the fact does not verify, so the name on it cannot be changed to
// somebody else's.
TEST(ProvenanceTest, anAlteredRecordDoesNotVerify) {
  const Keyring keys;
  if (!keys.usable()) {
    GTEST_SKIP() << "no gpg keyring could be made here";
  }

  auto signed_ = xanadu::signProvenance(signable());
  ASSERT_TRUE(xanadu::verifyProvenance(signed_).signatureValid);

  auto forged = signed_;
  forged.tsv  = std::string{forged.tsv}.replace(
      forged.tsv.find("Ada Lovelace"), std::string("Ada Lovelace").size(),
      "Someone Else");
  const auto check = xanadu::verifyProvenance(forged);
  EXPECT_FALSE(check.signatureValid);

  // And a record with the signature stripped is not a weaker record, it is an
  // unsigned claim.
  auto unsigned_      = signed_;
  unsigned_.signature = "";
  EXPECT_FALSE(xanadu::verifyProvenance(unsigned_).signatureValid);
}

// The ordering the whole design turns on: the record is signed first, and the
// seal covers the content and the record together.
TEST(ProvenanceTest, theSealCarriesTheContentAndTheRecordUnderOneHash) {
  const Keyring keys;
  if (!keys.usable()) {
    GTEST_SKIP() << "no gpg keyring could be made here";
  }

  Store store;
  std::ignore       = store.insert(MicroversionId{}, 0, "Written here first.");
  const auto &bytes = store.primedia().bytes();

  auto record          = signable();
  record.contentLength = bytes.size();
  record.contentDigest = xanadu::sha256Hex(bytes);
  const auto signed_   = xanadu::signProvenance(record);

  const auto mine = xanadu::createMutableKeys();
  const auto sealed =
      xanadu::sealLocalSpool(store, mine, "primedia", "", signed_);

  const auto meta = xanadu::Metainfo::parse(sealed.torrentFile);
  EXPECT_EQ(meta.hash(), sealed.hash);
  ASSERT_EQ(meta.files().size(), 4U);

  // The content is file zero at offset zero, which is what keeps every address
  // already handed out pointing where it did.
  EXPECT_EQ(meta.files()[0].path, "primedia");
  EXPECT_EQ(meta.files()[0].offset, 0U);
  EXPECT_EQ(meta.files()[0].length, bytes.size());
  EXPECT_EQ(sealed.scroll.segments.at(0).fileIndex, 0U);
  EXPECT_EQ(sealed.scroll.segments.at(0).streamOffset, 0U);
  EXPECT_EQ(sealed.scroll.segments.at(0).at, 0U);

  // The operations follow it: a xanadoc is its history, so what is sealed is
  // the whole tree and not the state it reached. In the compact encoding,
  // which is what crosses machines -- the array of nodes a store keeps is
  // native-endian and means nothing on the other end.
  const auto ops = xanadu::sealableOps(store);
  EXPECT_EQ(meta.files()[1].path, xanadu::sealedOpsName);
  EXPECT_EQ(meta.files()[1].length, ops.size());
  EXPECT_EQ(meta.files()[1].offset, bytes.size());

  // And the record travels with it, under the same hash.
  EXPECT_EQ(meta.files()[2].path, xanadu::provenanceFileName);
  EXPECT_EQ(meta.files()[2].length, signed_.tsv.size());
  EXPECT_EQ(meta.files()[3].path, xanadu::provenanceSigName);
  EXPECT_EQ(meta.files()[3].length, signed_.signature.size());
  EXPECT_EQ(meta.totalLength(), bytes.size() + ops.size() + signed_.tsv.size() +
                                    signed_.signature.size());

  // Sealing the same content with a different record is a different address:
  // the two cannot be substituted for one another.
  auto other          = record;
  other.author.name   = "Someone Else";
  other.author.email  = "else@example.org";
  const auto elsewise = xanadu::sealLocalSpool(store, mine, "primedia", "",
                                               xanadu::signProvenance(other));
  EXPECT_NE(elsewise.hash, sealed.hash);
}

// Republishing must not reseal what a previous seal already carried: only the
// bytes and operations written since that seal become the new torrent, which
// is what makes republishing cheap on a document that has grown large.
TEST(ProvenanceTest, republishingSealsOnlyWhatIsNewSinceTheLastSeal) {
  const Keyring keys;
  if (!keys.usable()) {
    GTEST_SKIP() << "no gpg keyring could be made here";
  }

  Store store;
  const auto one = store.insert(MicroversionId{}, 0, "First.");
  static_cast<void>(one);

  const auto signed1 = xanadu::signProvenance(signable());
  const auto mine    = xanadu::createMutableKeys();
  const auto first =
      xanadu::sealLocalSpool(store, mine, "primedia", "", signed1);

  const auto firstPrimediaLength = store.primedia().bytes().size();
  const auto firstOpCount        = store.opCount();
  ASSERT_EQ(first.scroll.segments.size(), 1U);
  EXPECT_EQ(first.scroll.segments.at(0).at, 0U);
  EXPECT_EQ(first.scroll.segments.at(0).length, firstPrimediaLength);
  ASSERT_TRUE(first.opsSegment.has_value());
  EXPECT_EQ(first.opsSegment->at, 0U);
  EXPECT_EQ(first.opsSegment->length, firstOpCount);

  // Write more after the first seal, then seal again knowing what that seal
  // already covered.
  std::ignore        = store.insert(one, 6, " And more.");
  const auto signed2 = xanadu::signProvenance(signable());
  const auto second =
      xanadu::sealLocalSpool(store, mine, "primedia", "", signed2, first.scroll,
                             static_cast<std::uint32_t>(firstOpCount));

  // The first segment is carried forward untouched -- its bytes are not read
  // or rehashed again -- and exactly one new segment is added for what was
  // written since.
  ASSERT_EQ(second.scroll.segments.size(), 2U);
  EXPECT_EQ(second.scroll.segments.at(0), first.scroll.segments.at(0));
  EXPECT_EQ(second.scroll.segments.at(1).at, firstPrimediaLength);
  EXPECT_EQ(second.scroll.segments.at(1).length,
            store.primedia().bytes().size() - firstPrimediaLength);
  EXPECT_EQ(second.scroll.segments.at(1).torrent, second.hash);

  // Likewise for the operations: the new segment starts exactly where the
  // last seal's left off.
  ASSERT_TRUE(second.opsSegment.has_value());
  EXPECT_EQ(second.opsSegment->at, firstOpCount);
  EXPECT_EQ(second.opsSegment->length, store.opCount() - firstOpCount);

  // And the second torrent itself is small: only the new content, the new
  // operations, and the (re-signed) authorship record -- not the whole
  // spool sealed over again.
  const auto meta = xanadu::Metainfo::parse(second.torrentFile);
  EXPECT_EQ(meta.files()[0].length,
            store.primedia().bytes().size() - firstPrimediaLength);
}

// Republishing with nothing written since the last seal has nothing new to
// carry: no new primedia segment, no operations segment, and no ops file in
// the torrent at all.
TEST(ProvenanceTest, resealingWithNothingNewAddsNoNewSegments) {
  const Keyring keys;
  if (!keys.usable()) {
    GTEST_SKIP() << "no gpg keyring could be made here";
  }

  Store store;
  std::ignore = store.insert(MicroversionId{}, 0, "Unchanging.");

  const auto signed1 = xanadu::signProvenance(signable());
  const auto mine    = xanadu::createMutableKeys();
  const auto first =
      xanadu::sealLocalSpool(store, mine, "primedia", "", signed1);

  const auto signed2 = xanadu::signProvenance(signable());
  const auto second =
      xanadu::sealLocalSpool(store, mine, "primedia", "", signed2, first.scroll,
                             static_cast<std::uint32_t>(store.opCount()));

  EXPECT_EQ(second.scroll.segments, first.scroll.segments);
  EXPECT_FALSE(second.opsSegment.has_value());

  const auto meta = xanadu::Metainfo::parse(second.torrentFile);
  for (const auto &file : meta.files()) {
    EXPECT_NE(file.path, xanadu::sealedContentName);
    EXPECT_NE(file.path, xanadu::sealedOpsName);
  }
}

TEST(ProvenanceTest, theSealedOperationsAreTheWholeTreeAndDecodeBack) {
  // What is sealed has to be a history somebody else can actually replay --
  // every branch of it, not the ancestry of whichever state was published.
  Store store;
  const auto one   = store.insert(MicroversionId{}, 0, "hello");
  const auto two   = store.insert(one, 5, " world");
  const auto three = store.erase(two, 0, 1);
  // Two branches off an early state, one of them with a future of its own.
  const auto branched = store.insert(one, 5, " there");
  store.insert(branched, 0, "X");
  store.insert(one, 5, " again");

  const auto encoded = store.exportBinaryOps();
  ASSERT_FALSE(encoded.empty());

  std::istringstream in(encoded, std::ios::binary);
  std::vector<xanadu::OpRecord> records;
  xanadu::readOpsSpool(in, records);
  EXPECT_EQ(records.size(), store.opCount())
      << "the seal carried a version rather than a history";

  // Replayed into an empty store, every state comes back -- including the
  // branches, which a reader given only the published version's pieces could
  // not have reached at all. Compared as pieces rather than as text: the
  // spans are what the operations produce, and the bytes they name travel in
  // the torrent's other file.
  Store reader;
  for (const auto &record : records) {
    reader.putOp(record.produces, record.op);
  }
  EXPECT_EQ(reader.opCount(), store.opCount());
  EXPECT_EQ(reader.allVersions().size(), store.allVersions().size());
  for (const auto &id : store.allVersions()) {
    EXPECT_TRUE(reader.getOp(id).has_value()) << id.str() << " did not travel";
    EXPECT_EQ(reader.rebuild(id).pieces(), store.rebuild(id).pieces())
        << id.str() << " rebuilt differently";
  }
  EXPECT_EQ(reader.rebuild(three).pieces(), store.rebuild(three).pieces());
  EXPECT_EQ(reader.rebuild(branched).pieces(),
            store.rebuild(branched).pieces());
}

TEST(ProvenanceTest, aSealedHistoryComesBackWithThePublishersOwnNames) {
  // The seal has to be readable on a machine that did not write it. What makes
  // that awkward is that an operation names content by a ScrollId, and zero
  // means "my own primedia spool" -- so operations sealed as they stand would
  // point a reader at the reader's spool.
  Store publisher;
  const auto one   = publisher.insert(MicroversionId{}, 0, "hello");
  const auto two   = publisher.insert(one, 5, " world");
  const auto three = publisher.erase(two, 0, 1);
  const auto other = publisher.insert(one, 5, " there");
  std::ignore      = publisher.insert(other, 0, "X");

  const auto sealed = xanadu::sealableOps(publisher);
  ASSERT_FALSE(sealed.empty());

  // The scroll the publisher's local spool became, which is what their
  // ScrollId zero meant.
  Scroll became;
  became.publisher = xanadu::createMutableKeys().publicKey;
  became.salt      = "essay";

  const auto history = xanadu::historyFromSeal(sealed, became, {});
  ASSERT_NE(history, nullptr);

  // Their names, not renamed into this store's numbering: "2a4" is a name
  // among the versions of one document, and a reader who can say it and mean
  // what the publisher means is why the history travels at all.
  EXPECT_EQ(history->opCount(), publisher.opCount());
  for (const auto &id : publisher.allVersions()) {
    EXPECT_TRUE(history->getOp(id).has_value())
        << id.str() << " did not survive the seal";
  }
  EXPECT_EQ(history->latest().str(), publisher.latest().str());
  EXPECT_EQ(history->rebuild(three).pieces().size(),
            publisher.rebuild(three).pieces().size());

  // And every piece now names the scroll the content was sealed as, rather
  // than scroll zero, which on this machine would have been this machine's.
  for (const auto &id : history->allVersions()) {
    for (const auto &piece : history->rebuild(id).pieces()) {
      EXPECT_FALSE(piece.isLocal())
          << id.str() << " still points at a local spool after travelling";
    }
  }
}

TEST(ProvenanceTest, anOperationsGlobalNameOutlivesItsLocalIndex) {
  // Why GlobalOpRef exists, demonstrated rather than asserted. The branch here
  // is recorded fourth but sorts second by name, and historyFromSeal() files
  // the operations back in name order -- so the reader's index for it is not
  // the writer's, and any structure that had referred to operations by index
  // would come back pointing at the wrong ones.
  Store publisher;
  const auto one      = publisher.insert(MicroversionId{}, 0, "hello");
  const auto two      = publisher.insert(one, 5, " world");
  std::ignore         = publisher.erase(two, 0, 1);
  const auto branched = publisher.insert(one, 5, " there");
  std::ignore         = publisher.insert(branched, 0, "X");

  Scroll became;
  became.publisher = xanadu::createMutableKeys().publicKey;
  became.salt      = "essay";

  const auto history =
      xanadu::historyFromSeal(xanadu::sealableOps(publisher), became, {});
  ASSERT_NE(history, nullptr);

  const auto here  = publisher.segmentedOps().indexOf(branched).value();
  const auto there = history->segmentedOps().indexOf(branched).value();
  ASSERT_NE(here, 0U);
  ASSERT_NE(there, 0U);
  EXPECT_NE(here, there) << "this test proves nothing unless the index moved";

  // The name did not move, so both stores say the same thing about the same
  // operation -- which is the whole of what a GlobalOpRef is for.
  const auto said = xanadu::opRefOf(publisher, here, became);
  ASSERT_TRUE(said);
  const auto &saidValue = *said;
  EXPECT_EQ(saidValue.produces, branched);
  const auto historyRef = xanadu::opRefOf(*history, there, became);
  ASSERT_TRUE(historyRef);
  EXPECT_EQ(saidValue, *historyRef);

  // And each store reads it back as its own index, not as the other's.
  EXPECT_EQ(xanadu::localiseOpRef(publisher, saidValue, became), here);
  EXPECT_EQ(xanadu::localiseOpRef(*history, saidValue, became), there);
}

TEST(ProvenanceTest, anOpRefIsRefusedByADocumentItDoesNotName) {
  // Every history numbers its first state "1", so a name on its own is
  // ambiguous the moment there is a second document. The scroll is what tells
  // them apart, and dropping it would let a ref into one document silently
  // resolve against another.
  Store mine;
  const auto first = mine.insert(MicroversionId{}, 0, "mine");

  Scroll became;
  became.publisher = xanadu::createMutableKeys().publicKey;
  became.salt      = "essay";
  Scroll somebodyElse;
  somebodyElse.publisher = xanadu::createMutableKeys().publicKey;
  somebodyElse.salt      = "essay";

  const auto said =
      xanadu::opRefOf(mine, mine.segmentedOps().indexOf(first).value(), became);
  ASSERT_TRUE(said);
  const auto &saidValue = *said;
  EXPECT_EQ(saidValue.produces.str(), "1");

  EXPECT_FALSE(xanadu::localiseOpRef(mine, saidValue, somebodyElse).has_value())
      << "a ref into another document must not match on the name alone";

  // A name this history does not hold, under the right scroll, is equally not
  // an answer.
  const xanadu::GlobalOpRef unheardOf{saidValue.scroll,
                                      xanadu::MicroversionId::parse("9")};
  EXPECT_FALSE(xanadu::localiseOpRef(mine, unheardOf, became).has_value());

  // State zero is not produced by an operation, so no index names it.
  EXPECT_FALSE(xanadu::opRefOf(mine, 0, became).has_value());
  EXPECT_FALSE(xanadu::opRefOf(mine, 9999, became).has_value());
  EXPECT_FALSE(
      xanadu::localiseOpRef(mine, xanadu::GlobalOpRef{}, became).has_value());
}

// The read side of incremental sealing: a segment sealed after an earlier
// publish may name parents the earlier segment produced, and applying both in
// seal order has to resolve exactly as if everything had been sealed at once.
TEST(ProvenanceTest, historyFromSealAssemblesSegmentsSealedAcrossTwoPublishes) {
  Store publisher;
  const auto one = publisher.insert(MicroversionId{}, 0, "hello");
  const auto two = publisher.insert(one, 5, " world");

  const auto firstOpCount = publisher.opCount();
  const auto firstSegment = xanadu::sealableOps(publisher);

  const auto three = publisher.erase(two, 0, 1);
  std::ignore      = publisher.insert(one, 5, " again");
  const auto secondSegment =
      xanadu::sealableOps(publisher, static_cast<std::uint32_t>(firstOpCount));

  Scroll became;
  became.publisher = xanadu::createMutableKeys().publicKey;
  became.salt      = "essay";

  const std::array<std::string_view, 2> segments{firstSegment, secondSegment};
  const auto history = xanadu::historyFromSeal(segments, became, {});
  ASSERT_NE(history, nullptr);

  EXPECT_EQ(history->opCount(), publisher.opCount());
  for (const auto &id : publisher.allVersions()) {
    EXPECT_TRUE(history->getOp(id).has_value())
        << id.str() << " did not survive the two-part seal";
  }

  // Compared by offset rather than by raw scroll id: the publisher's local
  // spool is scroll zero in their own store, but became scroll one (the
  // first non-local slot) once it was sealed and taken into this history --
  // the same renumbering aSealedHistoryComesBackWithThePublishersOwnNames
  // checks for a single-segment seal.
  const auto byOffset = [](const std::vector<xanadu::PrimediaSpan> &pieces) {
    std::vector<std::pair<std::uint64_t, std::uint64_t>> out;
    out.reserve(pieces.size());
    for (const auto &piece : pieces) {
      out.emplace_back(piece.start, piece.length);
    }
    return out;
  };
  EXPECT_EQ(byOffset(history->rebuild(three).pieces()),
            byOffset(publisher.rebuild(three).pieces()));
  for (const auto &piece : history->rebuild(three).pieces()) {
    EXPECT_FALSE(piece.isLocal())
        << "a piece still points at a local spool after travelling";
  }

  // The first segment alone gives only the history it actually carried: the
  // second is genuinely additional operations, not a re-seal of everything.
  const auto partial = xanadu::historyFromSeal(firstSegment, became, {});
  ASSERT_NE(partial, nullptr);
  EXPECT_EQ(partial->opCount(), firstOpCount);
}

TEST(ProvenanceTest, aSealWhoseScrollsAreMissingIsRefused) {
  Store publisher;
  const auto typed = publisher.insert(MicroversionId{}, 0, "mine");
  // Quote somebody else's scroll, so the seal has a table entry to resolve.
  Scroll theirs;
  theirs.publisher = xanadu::createMutableKeys().publicKey;
  theirs.salt      = "theirs";
  std::ignore      = publisher.transcludeExternal(typed, 0, theirs, 0, 4);

  const auto sealed = xanadu::sealableOps(publisher);
  Scroll became;
  became.publisher = xanadu::createMutableKeys().publicKey;

  // Handed no scrolls, the entry cannot be resolved and the whole thing is
  // refused rather than read with a hole in it.
  EXPECT_THROW(std::ignore = xanadu::historyFromSeal(sealed, became, {}),
               std::runtime_error);

  // Handed the scroll it names, it reads.
  std::map<std::string, Scroll> carried;
  ASSERT_TRUE(xanadu::scrollKey(theirs));
  carried.emplace(xanadu::scrollKey(theirs).value(), theirs);
  const auto history = xanadu::historyFromSeal(sealed, became, carried);
  ASSERT_NE(history, nullptr);
  EXPECT_EQ(history->opCount(), publisher.opCount());

  // Bytes that are not a seal's operations are not read as one.
  EXPECT_THROW(std::ignore =
                   xanadu::historyFromSeal("not a seal", became, carried),
               std::runtime_error);
}

TEST(ProvenanceTest, sealingWithoutASignedRecordIsRefused) {
  Store store;
  std::ignore     = store.insert(MicroversionId{}, 0, "Written here first.");
  const auto mine = xanadu::createMutableKeys();

  EXPECT_THROW(std::ignore =
                   xanadu::sealLocalSpool(store, mine, "primedia", "", {}),
               std::runtime_error);
  // Half of one is no better: a record with no signature over it is a claim
  // anybody could have written.
  SignedProvenance halfway;
  halfway.tsv = sample().toTsv();
  EXPECT_THROW(std::ignore =
                   xanadu::sealLocalSpool(store, mine, "primedia", "", halfway),
               std::runtime_error);
}

TEST(ProvenanceTest, documentHelperEmitsSeedableHistoryAndKeepsEarlierSeals) {
  const Keyring keyring;
  ASSERT_TRUE(keyring.usable()) << "cannot create temporary GPG signing key";
  const auto mine = xanadu::createMutableKeys();
  const auto dir  = test_support::scratchRoot() /
                   ("xudu-publication-" + mine.publicKey.hex());
  Store store;
  const auto text   = store.insert({}, 0, "Story Ideas");
  const auto branch = store.insert(text, 11, " alternate");
  const std::vector<xanadu::TorrentContent> researchFiles{
      {"research", "Research ideas"}};
  const auto researchTorrent = xanadu::makeTorrent(researchFiles, "research");
  const auto researchScroll =
      Scroll::ofTorrentFile(researchTorrent.hash, 0, "research", 0, 14);
  const auto quotation =
      store.transcludeExternal(text, 11, researchScroll, 0, 14);
  const auto pageBreak = store.insertBreak(text, 5);
  auto head            = store.sliceGenesis(text);
  const auto dimension = store.makeDimension(head, "d.next");
  head                 = store.makeCell(dimension.version, "idea one");
  const auto left      = store.cellRefOf(head).value();
  head                 = store.makeCell(head, "idea two");
  const auto right     = store.cellRefOf(head).value();
  head =
      store.setLink(head, left, dimension.dim, zigzag::DimVector::POS, right);
  auto record             = signable();
  record.publisher        = mine.publicKey.hex();
  record.permascroll      = store.userPermascroll().globalScrollKey();
  record.salt             = "doc:ideas";
  record.title            = "Story Ideas";
  record.version          = text.str();
  record.contentLength    = store.primedia().bytes().size();
  record.contentDigest    = xanadu::sha256Hex(store.primedia().bytes());
  record.opsLength        = xanadu::sealableOps(store).size();
  record.opsDigest        = xanadu::sha256Hex(xanadu::sealableOps(store));
  const auto signedRecord = xanadu::signProvenance(record);
  {
    std::ofstream bad(dir);
    bad << "a file cannot be a seed directory";
  }
  EXPECT_THROW((void)xanadu::publishDocument(
                   store, text, mine, "doc:ideas", "Story Ideas", 1, 1700000000,
                   signedRecord, signedRecord, dir.string()),
               std::filesystem::filesystem_error);
  EXPECT_EQ(store.userPermascroll().currentScroll().length(), 0U);
  std::filesystem::remove(dir);
  const auto researchRoot =
      xanadu::writeTorrentSeed(dir, researchTorrent, researchFiles);
  const auto first = xanadu::publishDocument(
      store, text, mine, "doc:ideas", "Story Ideas", 1, 1700000000,
      signedRecord, signedRecord, dir.string());
  ASSERT_EQ(first.opsSegments.size(), 1U);
  const auto historyPath = dir / first.opsSegments.front().torrent.hex() /
                           "history" / xanadu::sealedOpsName;
  const auto read        = [](const std::filesystem::path &path) {
    std::ifstream in(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in),
                       std::istreambuf_iterator<char>());
  };
  const auto firstOps = read(historyPath);
  ASSERT_FALSE(firstOps.empty());
  const auto &scroll = store.userPermascroll().currentScroll();
  ASSERT_TRUE(first.scrolls.contains(xanadu::scrollKey(scroll).value()));
  xanadu::DirectoryContentSource source;
  EXPECT_EQ(source.add(researchTorrent.file, researchRoot.string()),
            researchTorrent.hash);
  for (const auto &segment : scroll.segments) {
    const auto root = dir / segment.torrent.hex();
    EXPECT_EQ(source.add(read(root / "metainfo.torrent"), root.string()),
              segment.torrent);
  }
  auto history = xanadu::historyFromSeal(firstOps, scroll, first.scrolls);
  ASSERT_NE(history, nullptr);
  history->setContentSource(&source);
  EXPECT_EQ(history->textOf(text), "Story Ideas");
  EXPECT_EQ(history->textOf(branch), "Story Ideas alternate");
  EXPECT_EQ(history->textOf(quotation), "Story IdeasResearch ideas");
  EXPECT_EQ(history->rebuild(pageBreak).forcedBreaks(),
            std::vector<std::uint32_t>{5});
  const auto manifold = history->rebuildManifold(head);
  EXPECT_EQ(manifold.refusedOps(), 0U);
  const auto readerLeft =
      history->cellRefOf(store.segmentedOps().idOf(left).value()).value();
  const auto readerRight =
      history->cellRefOf(store.segmentedOps().idOf(right).value()).value();
  const auto readerDim =
      history->cellRefOf(store.segmentedOps().idOf(dimension.dim).value())
          .value();
  EXPECT_EQ(manifold.textOf(readerLeft, *history), "idea one");
  EXPECT_EQ(manifold.linked(readerLeft, readerDim, zigzag::DimVector::POS),
            readerRight);
  const auto changed      = store.insert(text, 11, " revised");
  record.version          = changed.str();
  record.contentLength    = store.primedia().bytes().size();
  record.contentDigest    = xanadu::sha256Hex(store.primedia().bytes());
  record.opsLength        = xanadu::sealableOps(store).size();
  record.opsDigest        = xanadu::sha256Hex(xanadu::sealableOps(store));
  const auto secondRecord = xanadu::signProvenance(record);
  const auto second       = xanadu::publishDocument(
      store, changed, mine, "doc:ideas", "Story Ideas", 2, 1700000000,
      secondRecord, secondRecord, dir.string());
  ASSERT_EQ(second.opsSegments.size(), 1U);
  EXPECT_NE(second.opsSegments.front().torrent,
            first.opsSegments.front().torrent);
  EXPECT_EQ(read(historyPath), firstOps);
  EXPECT_EQ(read(dir / scroll.segments.front().torrent.hex() / "permascroll" /
                 xanadu::sealedContentName)
                .substr(0, 11),
            "Story Ideas");
  std::filesystem::remove_all(dir);
}
