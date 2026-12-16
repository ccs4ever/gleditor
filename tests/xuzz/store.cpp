/**
 * @file store.cpp
 * @brief The two spools, versioning on demand, and a time that branches.
 */
#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

#include "../support/scratch_dir.hpp"
#include "common/xanadu/binary_ops.hpp"
#include "common/xanadu/compact_op.hpp"
#include "common/xanadu/microversion.hpp"
#include "common/xanadu/ops.hpp"
#include "common/xanadu/spool_write.hpp"
#include "common/xanadu/store.hpp"
#include "common/xanadu/store_tables.hpp"
#include "common/xanadu/user_permascroll.hpp"

namespace {

using xanadu::Link;
using xanadu::LinkType;
using xanadu::localScroll;
using xanadu::MicroversionId;
using xanadu::Op;
using xanadu::OpKind;
using xanadu::PrimediaSpan;
using xanadu::Scroll;
using xanadu::Store;

std::vector<std::string> names(const std::vector<MicroversionId> &ids) {
  std::vector<std::string> out;
  for (const auto &id : ids) {
    out.push_back(id.str());
  }
  return out;
}

TEST(StoreTest, typingIntoTheNullDocument) {
  Store store;
  const auto one = store.insert(MicroversionId{}, 0, "hello");
  EXPECT_EQ(one.str(), "1");
  EXPECT_EQ(store.textOf(one), "hello");
  EXPECT_EQ(store.textOf(MicroversionId{}), "");
}

TEST(StoreTest, anonymousLiveScrollsRemainDistinctBySalt) {
  Store store;
  Scroll first;
  first.salt = "first-live-author";
  Scroll second;
  second.salt = "second-live-author";

  const auto firstId  = store.addScroll(first);
  const auto secondId = store.addScroll(second);
  EXPECT_NE(firstId, secondId);
  EXPECT_EQ(store.addScroll(first), firstId);
  EXPECT_EQ(store.scroll(firstId)->salt, first.salt);
  EXPECT_EQ(store.scroll(secondId)->salt, second.salt);
}

TEST(StoreTest, bundledFixedScrollBytesUseTheirFileIdentity) {
  Store store;
  xanadu::InfoHash firstHash, secondHash;
  firstHash.bytes.fill(0x31);
  secondHash.bytes.fill(0x32);
  const auto first   = Scroll::ofTorrentFile(firstHash, 0, "first.txt", 0, 5);
  const auto second  = Scroll::ofTorrentFile(secondHash, 0, "second.txt", 0, 6);
  const auto firstId = store.addScroll(first);
  const auto secondId = store.addScroll(second);

  store.setExternalLiveBytes(xanadu::liveScrollBufferKey(first), 0, "first");
  store.setExternalLiveBytes(xanadu::liveScrollBufferKey(second), 0, "second");
  EXPECT_EQ(store.read({.scroll = firstId, .start = 0, .length = 5}), "first");
  EXPECT_EQ(store.read({.scroll = secondId, .start = 0, .length = 6}),
            "second");
}

TEST(StoreTest, editsContinueTheChain) {
  Store store;
  const auto one   = store.insert(MicroversionId{}, 0, "world");
  const auto two   = store.insert(one, 0, "hello ");
  const auto three = store.insert(two, 11, "!");

  EXPECT_EQ(names({one, two, three}),
            (std::vector<std::string>{"1", "2", "3"}));
  EXPECT_EQ(store.textOf(three), "hello world!");
}

TEST(StoreTest, everyEarlierStateIsStillThere) {
  Store store;
  const auto one = store.insert(MicroversionId{}, 0, "a");
  const auto two = store.insert(one, 1, "b");
  store.insert(two, 2, "c");

  EXPECT_EQ(store.textOf(one), "a");
  EXPECT_EQ(store.textOf(two), "ab");
}

TEST(StoreTest, editingAnEarlierStateBranchesRatherThanOverwriting) {
  // The whole of OSMIC's objection to ordinary undo: going back and typing
  // must not destroy what already followed.
  Store store;
  const auto one = store.insert(MicroversionId{}, 0, "hello");
  const auto two = store.insert(one, 5, " world");

  const auto branched = store.insert(one, 5, " there");

  EXPECT_EQ(branched.str(), "1a1");
  EXPECT_EQ(store.textOf(two), "hello world");
  EXPECT_EQ(store.textOf(branched), "hello there");
}

TEST(StoreTest, aThirdFutureGetsAThirdBranch) {
  Store store;
  const auto one = store.insert(MicroversionId{}, 0, "x");
  store.insert(one, 1, "a");
  EXPECT_EQ(store.insert(one, 1, "b").str(), "1a1");
  EXPECT_EQ(store.insert(one, 1, "c").str(), "1b1");
}

TEST(StoreTest, deletingKeepsTheContentInTheSpool) {
  Store store;
  const auto one = store.insert(MicroversionId{}, 0, "hello, world");
  const auto two = store.erase(one, 5, 2);

  EXPECT_EQ(store.textOf(two), "helloworld");
  // Not one byte less than before: deletion is "rearrange to limbo", and the
  // earlier state has to keep resolving.
  EXPECT_EQ(store.primedia().size(), 12U);
  EXPECT_EQ(store.textOf(one), "hello, world");
}

TEST(StoreTest, rearrangingMovesText) {
  Store store;
  const auto one = store.insert(MicroversionId{}, 0, "abcdef");
  EXPECT_EQ(store.textOf(store.rearrange(one, 4, 2, 0)), "efabcd");
}

TEST(StoreTest, insertBreakRecordsAPageBreakOp) {
  Store store;
  const auto one = store.insert(MicroversionId{}, 0, "abcdef");
  const auto two = store.insertBreak(one, 3);

  EXPECT_EQ(two.str(), "2");
  // A break op changes no text, same as a link op.
  EXPECT_EQ(store.textOf(two), "abcdef");
  // rebuild() replays from the null document every time -- nothing here
  // stores a version -- so this is proof the break comes back from the op
  // itself, not from some Version object it happened to be created on.
  EXPECT_THAT(store.rebuild(two).forcedBreaks(), testing::ElementsAre(3U));
}

TEST(StoreTest, aBreakSurvivesFurtherEditsInTheSameChain) {
  Store store;
  const auto one   = store.insert(MicroversionId{}, 0, "abcdef");
  const auto two   = store.insertBreak(one, 3);
  const auto three = store.insert(two, 0, "XY");

  EXPECT_EQ(store.textOf(three), "XYabcdef");
  EXPECT_THAT(store.rebuild(three).forcedBreaks(), testing::ElementsAre(5U));
}

TEST(StoreTest, aBreakDoesNotSurviveTranscludingThePassageItSitsIn) {
  // The property the whole feature exists for: content quoted elsewhere
  // carries its links (see aLinkIsPresentOnEveryDocumentQuotingTheContent
  // below) but must not carry a break that only meant something about how
  // the source happened to be laid out.
  Store store;
  const auto typed  = store.insert(MicroversionId{}, 0, "abcdef");
  const auto source = store.insertBreak(typed, 3);

  const auto quoting = store.insert(MicroversionId{}, 0, "prefix-");
  const auto quoted  = store.transclude(quoting, 7, source, 0, 6);

  EXPECT_EQ(store.textOf(quoted), "prefix-abcdef");
  EXPECT_THAT(store.rebuild(quoted).forcedBreaks(), testing::IsEmpty());
}

TEST(StoreTest, nothingStoresAVersion) {
  // Versioning on demand: what is kept is content and operations, and the
  // number of operations is the number of edits -- no version among them.
  Store store;
  auto at = MicroversionId{};
  for (int i = 0; i < 5; i++) {
    at = store.insert(at, 0, "x");
  }
  EXPECT_EQ(store.opCount(), 5U);
  EXPECT_EQ(store.textOf(at), "xxxxx");
}

TEST(StoreTest, aLinkIdTooLargeForTheNodeIsRefusedRatherThanTruncated) {
  // R2 makes the node's 32-bit link field load-bearing: a Structure op keeps
  // the dimension's cell reference there, and a cell reference is an
  // ops-spool index. CompactOpNode::fromOp() used to narrow Op::link with a
  // static_cast, so a link id past four billion would have quietly become a
  // different link -- and "quietly a different link" is the shape of failure
  // this whole migration exists to stop.
  Store store;
  const auto one = store.insert(MicroversionId{}, 0, "hello");
  Op op;
  op.kind   = OpKind::Link;
  op.parent = one;
  op.link   = 0x1'0000'0000ULL; // one past what the field holds
  EXPECT_THROW(store.putOp(one.next(), op), std::invalid_argument);

  // The largest that does fit still goes through untouched.
  op.link = 0xFFFF'FFFFULL;
  store.putOp(one.next(), op);
  const auto back = store.getOp(one.next());
  ASSERT_TRUE(back.has_value());
  EXPECT_EQ(back->link, 0xFFFF'FFFFULL);
}

TEST(StoreTest, aStructureOpChangesNoText) {
  // Nothing emits one yet, but replay() has to treat it as a text no-op from
  // the moment the kind exists: a slice's structure is a *second* replay
  // product of this same spool, so folding it here would be building the
  // wrong one of the two. Recorded as an operation all the same, so that
  // structural editing is a point in hypertime like any other edit.
  Store store;
  const auto one = store.insert(MicroversionId{}, 0, "hello");

  Op made;
  made.kind   = OpKind::Structure;
  made.parent = one;
  made.flags  = xanadu::structureFlags(xanadu::StructureVerb::MakeCell, false,
                                       xanadu::ValueKind::Double);
  made.span   = PrimediaSpan{localScroll, 0, 2};
  made.value  = 0x4045000000000000ULL;
  const auto two = one.next();
  store.putOp(two, made);

  EXPECT_EQ(store.textOf(two), "hello") << "a structure op is not an edit";
  EXPECT_EQ(store.opCount(), 2U) << "but it is still an operation";
  EXPECT_THAT(store.opsFor(two), testing::SizeIs(2));

  // And it comes back saying what it said, through the node and out again.
  const auto back = store.getOp(two);
  ASSERT_TRUE(back.has_value());
  EXPECT_EQ(back->kind, OpKind::Structure);
  EXPECT_EQ(xanadu::structureVerbOf(back->flags),
            xanadu::StructureVerb::MakeCell);
  EXPECT_EQ(xanadu::valueKindOf(back->flags), xanadu::ValueKind::Double);
  EXPECT_EQ(back->value, 0x4045000000000000ULL);
  EXPECT_EQ(back->span, made.span);
}

TEST(StoreTest, theOperationsSpoolIsAppendOnly) {
  Store store;
  const auto one = store.insert(MicroversionId{}, 0, "a");
  Op op;
  op.kind   = OpKind::Insert;
  op.parent = MicroversionId{};
  // Overwriting a recorded state would silently rewrite every version
  // downstream of it.
  EXPECT_THROW(store.putOp(one, op), std::invalid_argument);
}

TEST(StoreTest, anOperationMustAgreeWithWhereItIsFiled) {
  Store store;
  Op op;
  op.kind   = OpKind::Insert;
  op.parent = MicroversionId::parse("7");
  EXPECT_THROW(store.putOp(MicroversionId::parse("1"), op),
               std::invalid_argument);
}

TEST(StoreTest, stateZeroIsNotProducedByAnything) {
  Store store;
  Op op;
  EXPECT_THROW(store.putOp(MicroversionId{}, op), std::invalid_argument);
}

TEST(StoreTest, theOpSequenceForAVersionIsWhatRebuildsIt) {
  // OSMIC's third server function: given a version, the ops needed for it.
  Store store;
  const auto one = store.insert(MicroversionId{}, 0, "a");
  const auto two = store.insert(one, 1, "b");
  store.insert(one, 1, "z"); // a branch, which must not appear below

  EXPECT_EQ(names(store.opsFor(two)), (std::vector<std::string>{"1", "2"}));
}

// advance() is what keeps a keystroke from costing the whole document: the
// view already holds the pieces for the state being edited, so only the one
// operation between them has to be replayed. What it must never do is give a
// different answer than replaying from the null document would.

TEST(StoreTest, advancingOneStepAgreesWithRebuildingFromNothing) {
  Store store;
  const auto one   = store.insert(MicroversionId{}, 0, "hello");
  const auto two   = store.insert(one, 5, " world");
  const auto three = store.erase(two, 0, 1);

  auto carried = store.rebuild(one);
  EXPECT_TRUE(store.advance(carried, one, two));
  EXPECT_EQ(carried.pieces(), store.rebuild(two).pieces());
  EXPECT_TRUE(store.advance(carried, two, three));
  EXPECT_EQ(carried.pieces(), store.rebuild(three).pieces());
  EXPECT_EQ(carried.materialize(store), store.textOf(three));
}

TEST(StoreTest, advancingCountsABranchAsOneStep) {
  // Going back and typing is one operation past the state forked from, so it
  // gets the cheap path too -- not just typing on the end.
  Store store;
  const auto one = store.insert(MicroversionId{}, 0, "hello");
  store.insert(one, 5, " world");
  const auto branched = store.insert(one, 5, " there");
  ASSERT_EQ(branched.str(), "1a1");

  auto carried = store.rebuild(one);
  EXPECT_TRUE(store.advance(carried, one, branched));
  EXPECT_EQ(carried.materialize(store), "hello there");
}

TEST(StoreTest, advancingRefusesAnythingFurtherThanOneStep) {
  Store store;
  const auto one   = store.insert(MicroversionId{}, 0, "a");
  const auto two   = store.insert(one, 1, "b");
  const auto three = store.insert(two, 2, "c");

  auto carried      = store.rebuild(one);
  const auto before = carried.pieces();
  // Two steps on, so the caller has to rebuild -- and the document it handed
  // in must come back exactly as it went, not half-advanced.
  EXPECT_FALSE(store.advance(carried, one, three));
  EXPECT_EQ(carried.pieces(), before);
  // Backwards is not one step on either.
  EXPECT_FALSE(store.advance(carried, two, one));
  EXPECT_EQ(carried.pieces(), before);
  // Nor is a state nothing has recorded yet.
  EXPECT_FALSE(store.advance(carried, three, MicroversionId::parse("4")));
  EXPECT_EQ(carried.pieces(), before);
}

TEST(StoreTest, advancingCarriesForcedBreaksAndLinksLikeAReplayDoes) {
  // The op kinds that change no text still have to travel: a break op moves
  // the page, a link op moves nothing, and both must land the same way.
  Store store;
  const auto one = store.insert(MicroversionId{}, 0, "abcdef");
  const auto two = store.insertBreak(one, 3);
  Link link;
  link.left.push_back(PrimediaSpan{localScroll, 0, 3});
  const auto three = store.addLink(two, link);

  auto carried = store.rebuild(one);
  ASSERT_TRUE(store.advance(carried, one, two));
  EXPECT_THAT(carried.forcedBreaks(), testing::ElementsAre(3U));
  ASSERT_TRUE(store.advanceTo(carried, two, three));
  EXPECT_EQ(carried.pieces(), store.rebuild(three).pieces());
  EXPECT_THAT(carried.forcedBreaks(), testing::ElementsAre(3U));
}

TEST(StoreTest, rebuildingTerminatesWhenATransclusionNamesAnUnrecordedSource) {
  // A transclusion whose source was never recorded used to be unbounded
  // recursion rather than an error: replaying it rebuilt the source by name,
  // and the name's own path ran back through the transclusion that asked for
  // it. Replaying off the spool cannot loop that way -- the source is a spool
  // index, which stayed zero because there was nothing to point at -- so the
  // quotation comes out empty and the rest of the document still opens.
  Store store;
  const auto one = store.insert(MicroversionId{}, 0, "abcdef");
  const auto two = store.transclude(one, 0, MicroversionId::parse("9"), 0, 3);

  EXPECT_EQ(store.textOf(two), "abcdef");
  EXPECT_EQ(store.rebuild(two).pieces(), store.rebuild(one).pieces());
}

TEST(StoreTest, transclusionSharesOneCopyOfTheContent) {
  Store store;
  const auto source = store.insert(MicroversionId{}, 0, "the quick brown fox");
  const auto before = store.primedia().size();

  const auto quoting = store.insert(MicroversionId{}, 0, "see: ");
  const auto quoted  = store.transclude(quoting, 5, source, 4, 5);

  EXPECT_EQ(store.textOf(quoted), "see: quick");
  // Only "see: " was added to the spool. Quoting cost pointers, not bytes.
  EXPECT_EQ(store.primedia().size(), before + 5);
}

TEST(StoreTest, transcludedContentIsRecognisedInBothDocuments) {
  Store store;
  const auto source = store.insert(MicroversionId{}, 0, "the quick brown fox");
  const auto quoted = store.transclude(MicroversionId{}, 0, source, 4, 5);

  const auto sourceVersion = store.rebuild(source);
  const auto quotedVersion = store.rebuild(quoted);
  const auto shared        = quotedVersion.pieces().front();

  // The same content, found by address in the document it was taken from.
  EXPECT_THAT(sourceVersion.occurrencesOf(shared),
              testing::ElementsAre(xanadu::Extent{4, 9}));
  EXPECT_EQ(store.primedia().read(shared), "quick");
}

TEST(StoreTest, aTransclusionSurvivesEditingAroundIt) {
  Store store;
  const auto source = store.insert(MicroversionId{}, 0, "the quick brown fox");
  const auto quoted = store.transclude(MicroversionId{}, 0, source, 4, 5);
  const auto shared = store.rebuild(quoted).pieces().front();

  // Edit the original before the quoted passage. Its address does not move,
  // so the connection holds -- which a link naming an offset could not do.
  const auto edited = store.insert(source, 0, "I saw ");
  EXPECT_EQ(store.textOf(edited), "I saw the quick brown fox");
  EXPECT_THAT(store.rebuild(edited).occurrencesOf(shared),
              testing::ElementsAre(xanadu::Extent{10, 15}));
}

TEST(StoreTest, linksAttachToContentRatherThanToPositions) {
  Store store;
  const auto source = store.insert(MicroversionId{}, 0, "the quick brown fox");
  const auto span   = store.rebuild(source).spansFor(4, 5).front();

  Link link;
  link.type  = LinkType::Comment;
  link.owner = "a reader";
  link.left.push_back(span);
  store.addLink(source, link);

  auto found = store.linksTouching(span);
  ASSERT_EQ(std::ranges::distance(found), 1);
  EXPECT_EQ(found.front().owner, "a reader");
  EXPECT_EQ(found.front().type, LinkType::Comment);
}

TEST(StoreTest, aLinkIsPresentOnEveryDocumentQuotingTheContent) {
  // Nelson's criterion: "Link to any portion is present on all
  // manifestations."
  Store store;
  const auto source = store.insert(MicroversionId{}, 0, "the quick brown fox");
  const auto span   = store.rebuild(source).spansFor(4, 5).front();

  Link link;
  link.left.push_back(span);
  store.addLink(source, link);

  const auto quoted      = store.transclude(MicroversionId{}, 0, source, 4, 5);
  const auto quotedPiece = store.rebuild(quoted).pieces().front();

  EXPECT_EQ(std::ranges::distance(store.linksTouching(quotedPiece)), 1);
}

TEST(StoreTest, aLinkChangesNoText) {
  Store store;
  const auto one = store.insert(MicroversionId{}, 0, "text");
  Link link;
  link.left.push_back(PrimediaSpan{localScroll, 0, 4});
  const auto two = store.addLink(one, link);

  EXPECT_EQ(store.textOf(two), "text");
  // Recorded as an operation all the same, so that a reader can go back to
  // before it was made.
  EXPECT_NE(two, one);
  EXPECT_FALSE(two.isZero());
}

TEST(StoreTest, theHypertimeMapReportsEveryFuture) {
  Store store;
  const auto one = store.insert(MicroversionId{}, 0, "x");
  store.insert(one, 1, "a");
  store.insert(one, 1, "b");
  store.insert(one, 1, "c");

  EXPECT_EQ(names(store.children(one)),
            (std::vector<std::string>{"2", "1a1", "1b1"}));
  EXPECT_THAT(store.children(MicroversionId::parse("2")), testing::IsEmpty());
}

struct StoreRoundTripTest : testing::Test {
  std::filesystem::path dir;
  /// The one permascroll every store in a test shares.
  ///
  /// A store is an edit decision list: its local spans are addresses in the
  /// author's permascroll, and it keeps no copy of the bytes. So reopening a
  /// document means opening it against the same permascroll it was written
  /// against -- against a different one, every address would resolve to
  /// whatever happened to be at that offset, which is the failure mode
  /// Store::load() refuses a `primedia.spool` to avoid. In the program this is
  /// the author's single permascroll; here it is one per test, so that tests
  /// cannot see each other's text.
  std::shared_ptr<xanadu::UserPermascroll> perma;

  void SetUp() override {
    perma = std::make_shared<xanadu::UserPermascroll>();
    dir =
        test_support::scratchRoot() /
        ("xudu-test-" +
         std::to_string(::testing::UnitTest::GetInstance()->random_seed()) +
         "-" + ::testing::UnitTest::GetInstance()->current_test_info()->name());
    std::filesystem::remove_all(dir);
  }
  void TearDown() override { std::filesystem::remove_all(dir); }
};

TEST_F(StoreRoundTripTest, aStoreSurvivesBeingWrittenAndReadBack) {
  MicroversionId branched;
  MicroversionId quoted;
  {
    Store store(perma);
    const auto one = store.insert(MicroversionId{}, 0, "hello");
    const auto two = store.insert(one, 5, " world");
    branched       = store.insert(one, 5, " there");
    quoted         = store.transclude(two, 0, one, 0, 5);
    store.erase(quoted, 0, 1);

    Link link;
    link.type  = LinkType::Quotation;
    link.owner = "someone";
    link.left.push_back(PrimediaSpan{localScroll, 0, 5});
    link.right.push_back(PrimediaSpan{localScroll, 5, 6});
    store.addLink(two, link);
    store.save(dir.string());
  }

  Store reloaded(perma);
  reloaded.load(dir.string());

  EXPECT_EQ(reloaded.textOf(MicroversionId::parse("1")), "hello");
  EXPECT_EQ(reloaded.textOf(MicroversionId::parse("2")), "hello world");
  EXPECT_EQ(reloaded.textOf(branched), "hello there");
  EXPECT_EQ(reloaded.textOf(quoted), "hellohello world");

  ASSERT_EQ(reloaded.links().size(), 1U);
  const auto &link = reloaded.links().begin()->second;
  EXPECT_EQ(link.type, LinkType::Quotation);
  EXPECT_EQ(link.owner, "someone");
  EXPECT_EQ(link.left.front(), (PrimediaSpan{localScroll, 0, 5}));
  EXPECT_EQ(link.right.front(), (PrimediaSpan{localScroll, 5, 6}));
}

TEST_F(StoreRoundTripTest, aForcedBreakSurvivesTheCompactBinaryFormat) {
  MicroversionId broken;
  {
    Store store(perma);
    const auto one = store.insert(MicroversionId{}, 0, "abcdef");
    broken         = store.insertBreak(one, 3);
    store.save(dir.string());
  }

  Store reloaded(perma);
  reloaded.load(dir.string());

  EXPECT_EQ(reloaded.textOf(broken), "abcdef");
  EXPECT_THAT(reloaded.rebuild(broken).forcedBreaks(),
              testing::ElementsAre(3U));
}

TEST_F(StoreRoundTripTest, aStoreThatIsNotThereOpensEmpty) {
  Store store;
  store.load((dir / "never-written").string());
  EXPECT_EQ(store.opCount(), 0U);
  EXPECT_TRUE(store.latest().isZero());
}

TEST_F(StoreRoundTripTest, editingContinuesAfterAReload) {
  {
    Store store(perma);
    store.insert(MicroversionId{}, 0, "one");
    store.save(dir.string());
  }
  Store store(perma);
  store.load(dir.string());
  const auto next = store.insert(store.latest(), 3, " two");
  EXPECT_EQ(next.str(), "2");
  EXPECT_EQ(store.textOf(next), "one two");
}

TEST_F(StoreRoundTripTest, savingWritesNoPrimediaBesideTheDocument) {
  // What a store directory holds is the document -- its operations and its
  // side tables -- and nothing else. This used to also write the whole of the
  // author's permascroll into every directory a document was saved to, so
  // opening two documents put two copies of everything ever typed on disk and
  // saving either rewrote its copy.
  Store store(perma);
  const auto one = store.insert(MicroversionId{}, 0, "one");
  store.save(dir.string());

  EXPECT_FALSE(std::filesystem::exists(dir / "primedia.spool"));
  EXPECT_TRUE(std::filesystem::exists(dir / "ops.nodes"));
  EXPECT_TRUE(std::filesystem::exists(dir / "store.tables"));

  Store reloaded(perma);
  reloaded.load(dir.string());
  EXPECT_EQ(reloaded.documentId(), store.documentId());
  EXPECT_EQ(reloaded.textOf(one), "one");

  // A second document, saved elsewhere, quoting the first by the address the
  // content already has. One copy of the content between them, and neither
  // directory holds it -- which is the whole reason a store stopped carrying
  // primedia: two open documents used to mean two copies of everything typed.
  const auto elsewhere = dir / "elsewhere";
  const auto span      = store.rebuild(one).spansFor(0, 3).front();
  Store second(perma);
  const auto quoting = second.insertSpan(MicroversionId{}, 0, span);
  second.save(elsewhere.string());
  EXPECT_FALSE(std::filesystem::exists(elsewhere / "primedia.spool"));

  Store secondBack(perma);
  secondBack.load(elsewhere.string());
  EXPECT_EQ(secondBack.textOf(quoting), "one");
}

TEST_F(StoreRoundTripTest, aStoreCarryingItsOwnPrimediaIsRefusedByName) {
  // Opening one against the caller's permascroll would resolve every local
  // span at an offset into the wrong scroll and render whatever was there --
  // a document that looks like it opened and is not the document. The refusal
  // names the file, because the bytes are not lost: that file *is* the
  // permascroll those addresses were written against.
  Store store(perma);
  store.insert(MicroversionId{}, 0, "hello");
  store.save(dir.string());
  {
    std::ofstream out(dir / "primedia.spool", std::ios::binary);
    out << "hello";
  }

  Store reopened(perma);
  EXPECT_THROW(reopened.load(dir.string()), xanadu::StoreTablesUnreadable);
}

TEST_F(StoreRoundTripTest, aQuotationIntoASecondDocumentSurvivesSaving) {
  // What ctrl-t does: quote the selection into a second document. That second
  // document starts from the null document, so the state it produces is a
  // branch off the root -- a1 -- and writing a store containing one used to
  // produce an ops spool that could not be read back:
  //
  //   microversion "a1": expected a number at offset 0
  //
  // The quotation is the point of the program, so this is the whole store
  // becoming unreadable, not a corner of it.
  std::filesystem::create_directories(dir);

  MicroversionId quoted;
  {
    Store store(perma);
    const auto one = store.insert(MicroversionId{}, 0, "Hello there");
    quoted         = store.transclude(MicroversionId{}, 0, one, 0, 5);
    ASSERT_EQ(quoted.str(), "a1");
    ASSERT_EQ(store.textOf(quoted), "Hello");
    store.save(dir.string());
  }

  Store reloaded(perma);
  reloaded.load(dir.string());
  EXPECT_EQ(reloaded.opCount(), 2U);
  // The quotation still points at the same content, which is what a virtual
  // copy has to mean after a round trip.
  EXPECT_EQ(reloaded.textOf(quoted), "Hello");
  EXPECT_EQ(reloaded.textOf(MicroversionId::parse("1")), "Hello there");
}

TEST_F(StoreRoundTripTest, readOnlyLoadRejectsMutationAndBothSaveFormats) {
  MicroversionId one;
  {
    Store writer(perma);
    one = writer.insert(MicroversionId{}, 0, "immutable");
    writer.save(dir.string());
  }
  const auto opsBefore = [&] {
    std::ifstream input(dir / "ops.nodes", std::ios::binary);
    return std::string{std::istreambuf_iterator<char>{input},
                       std::istreambuf_iterator<char>{}};
  }();
  const auto tablesBefore = [&] {
    std::ifstream input(dir / "store.tables", std::ios::binary);
    return std::string{std::istreambuf_iterator<char>{input},
                       std::istreambuf_iterator<char>{}};
  }();
  const auto bytesBefore = perma->size();

  Store reader(perma);
  reader.load(dir.string(), true);
  ASSERT_TRUE(reader.isReadOnly());
  EXPECT_EQ(reader.opCount(), 1U);
  EXPECT_EQ(reader.textOf(one), "immutable");

  EXPECT_THROW(reader.insert(one, 9, " refused"),
               xanadu::SpoolWriteRefused);
  EXPECT_THROW(reader.erase(one, 0, 1), xanadu::SpoolWriteRefused);
  EXPECT_EQ(reader.opCount(), 1U);
  EXPECT_EQ(perma->size(), bytesBefore);

  reader.setCurrentVersions({one});
  reader.setVersionAnnotation(one, {.alias = "deferred"});
  ASSERT_TRUE(reader.hasPendingMetadata());
  const auto binaryTarget = dir / "binary-save";
  const auto textTarget   = dir / "text-save";
  EXPECT_THROW(reader.save(binaryTarget.string()),
               xanadu::SpoolWriteRefused);
  EXPECT_THROW(reader.saveOsmicText(textTarget.string()),
               xanadu::SpoolWriteRefused);
  EXPECT_FALSE(std::filesystem::exists(binaryTarget));
  EXPECT_FALSE(std::filesystem::exists(textTarget));
  EXPECT_EQ(reader.opCount(), 1U);
  EXPECT_EQ(perma->size(), bytesBefore);
  EXPECT_TRUE(reader.hasPendingMetadata());

  std::ifstream opsInput(dir / "ops.nodes", std::ios::binary);
  std::ifstream tablesInput(dir / "store.tables", std::ios::binary);
  EXPECT_EQ((std::string{std::istreambuf_iterator<char>{opsInput},
                         std::istreambuf_iterator<char>{}}),
            opsBefore);
  EXPECT_EQ((std::string{std::istreambuf_iterator<char>{tablesInput},
                         std::istreambuf_iterator<char>{}}),
            tablesBefore);
  EXPECT_THROW(reader.sealMetadata(), xanadu::SpoolWriteRefused);
  EXPECT_TRUE(reader.hasPendingMetadata());
}

TEST_F(StoreRoundTripTest, readOnlyLoadRejectsMissingAndTextOnlyOps) {
  Store reader(perma);
  const auto missing = dir / "missing";
  EXPECT_THROW(reader.load(missing.string(), true),
               xanadu::OpsSegmentUnreadable);
  EXPECT_FALSE(std::filesystem::exists(missing));

  const auto textOnly = dir / "text-only";
  std::filesystem::create_directories(textOnly);
  {
    std::ofstream out(textOnly / "ops.export", std::ios::binary);
    out << "unsupported for read-only loading";
  }
  EXPECT_THROW(reader.load(textOnly.string(), true),
               xanadu::OpsSegmentUnreadable);
  EXPECT_FALSE(std::filesystem::exists(textOnly / "ops.nodes"));
}

} // namespace

TEST_F(StoreRoundTripTest, operationsAreWrittenAsTheTreeTheyAreHeldAs) {
  Store store(perma);
  auto at = MicroversionId{};
  for (int i = 0; i < 4; i++) {
    at = store.insert(at, static_cast<std::uint32_t>(i), "x");
  }
  const auto branched = store.insert(MicroversionId::parse("1"), 1, "y");
  store.save(dir.string());

  // A header, then one node per operation and nothing else: no names and no
  // state-zero slot. What follows the header is what the arena holds.
  ASSERT_TRUE(std::filesystem::exists(dir / "ops.nodes"));
  EXPECT_EQ(std::filesystem::file_size(dir / "ops.nodes"),
            xanadu::opsSegmentHeaderBytes +
                store.opCount() * sizeof(xanadu::CompactOpNode));
  // And it says what it is, which is what stops a store written in some other
  // shape being read as this one. See design R14.
  {
    // Unsigned, because a plain char is signed here and 0x89 would compare as
    // -119 against the signature's 137.
    std::ifstream in(dir / "ops.nodes", std::ios::binary);
    std::vector<std::uint8_t> opening(xanadu::opsSegmentSignature.size());
    in.read(reinterpret_cast<char *>(opening.data()),
            static_cast<std::streamsize>(opening.size()));
    EXPECT_TRUE(std::equal(opening.begin(), opening.end(),
                           xanadu::opsSegmentSignature.begin()))
        << "ops.nodes does not open with the operations segment signature";
  }
  EXPECT_FALSE(std::filesystem::exists(dir / "ops.spool"));

  Store reloaded(perma);
  reloaded.load(dir.string());
  EXPECT_EQ(reloaded.opCount(), store.opCount());
  EXPECT_EQ(reloaded.textOf(at), store.textOf(at));
  EXPECT_EQ(reloaded.textOf(branched), store.textOf(branched));
  EXPECT_EQ(reloaded.latest().str(), store.latest().str());
  // The names were not written down, so this is the derivation working.
  EXPECT_EQ(names(reloaded.allVersions()), names(store.allVersions()));
}

TEST_F(StoreRoundTripTest, aStoreWrittenBeforeTheNodeArrayIsRefusedByName) {
  // `ops.spool` was the binary operations spool, superseded by `ops.nodes`.
  // R11 says a reader kept only so an old file still parses is a permanent tax
  // paid to protect data nobody has, so the reader is gone -- and what replaces
  // it is a refusal that says which file and why, not an empty document.
  std::filesystem::create_directories(dir);
  {
    Store original(perma);
    original.insert(MicroversionId{}, 0, "zzz");
    original.save(dir.string());
    std::vector<xanadu::OpRecord> records;
    for (const auto &id : original.allVersions()) {
      records.push_back(xanadu::OpRecord{id, *original.getOp(id)});
    }
    std::ofstream out(dir / "ops.spool", std::ios::binary | std::ios::trunc);
    xanadu::writeBinaryOpsSpool(out, records);
  }
  std::filesystem::remove(dir / "ops.nodes");

  Store opened(perma);
  EXPECT_THROW(opened.load(dir.string()), xanadu::OpsSegmentUnreadable);
}

TEST_F(StoreRoundTripTest, osmicTextFormatCanBeGeneratedOnDemand) {
  Store store;
  const auto one = store.insert(MicroversionId{}, 0, "Hello");
  const auto two = store.insert(one, 5, " World");
  const auto del = store.erase(two, 5, 6);

  const std::string text = store.exportOsmicText();
  EXPECT_FALSE(text.empty());
  EXPECT_NE(text.find("1 insert 0 0 0 0 5 0 0 0 0 0"), std::string::npos);
  EXPECT_NE(text.find("2 insert 5 0 0 5 6 0 0 0 0 0"), std::string::npos);
  EXPECT_NE(text.find("3 delete 5 6 0 0 0 0 0 0 0 0"), std::string::npos);
}

TEST_F(StoreRoundTripTest, saveOsmicTextSurvivesBeingLoadedBack) {
  std::filesystem::create_directories(dir);
  {
    Store store(perma);
    const auto one = store.insert(MicroversionId{}, 0, "legacy osmic");
    store.insert(one, 12, " test");
    store.saveOsmicText(dir.string());
  }
  // Under its own name. `ops.spool` meant the binary spool, and using it for
  // the text form left one name meaning two formats.
  EXPECT_TRUE(std::filesystem::exists(dir / "ops.export"));
  EXPECT_FALSE(std::filesystem::exists(dir / "ops.spool"));

  Store reloaded(perma);
  reloaded.load(dir.string());
  EXPECT_EQ(reloaded.opCount(), 2U);
  EXPECT_EQ(reloaded.textOf(MicroversionId::parse("2")), "legacy osmic test");
}

TEST_F(StoreRoundTripTest, storeResolveHandlesLocalAndExternalHoles) {
  Store store(perma);
  const auto v1 = store.insert(MicroversionId{}, 0, "Local author text");
  EXPECT_EQ(v1.str(), "1");

  // Local span resolution
  const auto resLocal = store.resolve(PrimediaSpan{localScroll, 0, 5});
  EXPECT_EQ(resLocal.status, xanadu::ResolutionStatus::VerifiedBytes);
  EXPECT_EQ(resLocal.text, "Local");

  // External scroll with withheld redaction segment
  xanadu::Scroll external;
  xanadu::ScrollSegment seg;
  seg.at     = 0;
  seg.length = 50;
  seg.kind   = xanadu::SegmentKind::Withheld;
  xanadu::PublishedHoleRecord hole;
  hole.at        = 0;
  hole.length    = 50;
  hole.reason    = xanadu::HoleReason::Withheld;
  seg.holeRecord = hole;
  external.segments.push_back(seg);

  const auto scrollId    = store.addScroll(external);
  const auto resWithheld = store.resolve(PrimediaSpan{scrollId, 0, 50});
  EXPECT_EQ(resWithheld.status, xanadu::ResolutionStatus::WithheldRedacted);
  EXPECT_TRUE(resWithheld.isWithheld());
}

TEST(StoreTest, currentVersionsAndRepointing) {
  Store store;
  EXPECT_TRUE(store.currentVersions().empty());
  EXPECT_FALSE(store.isSystem());

  store.setSystem(true);
  EXPECT_TRUE(store.isSystem());

  const auto v1 = store.insert(MicroversionId{}, 0, "alpha");
  EXPECT_EQ(store.currentVersions(), std::vector<MicroversionId>{v1});
  EXPECT_EQ(store.primaryCurrentVersion(), v1);

  const auto v2 = store.insert(v1, 5, " beta");
  const auto v3 = store.insert(v2, 10, " gamma");

  store.setCurrentVersions({v1, v2});
  EXPECT_EQ(store.currentVersions(), (std::vector<MicroversionId>{v1, v2}));
  EXPECT_EQ(store.primaryCurrentVersion(), v1);

  store.repointCurrentVersion(v3);
  EXPECT_EQ(store.currentVersions(), std::vector<MicroversionId>{v3});
  EXPECT_EQ(store.primaryCurrentVersion(), v3);

  store.addCurrentVersion(v1);
  EXPECT_EQ(store.currentVersions(), (std::vector<MicroversionId>{v3, v1}));

  store.removeCurrentVersion(v3);
  EXPECT_EQ(store.currentVersions(), std::vector<MicroversionId>{v1});
}

TEST(StoreTest, versionAnnotationsAndAliases) {
  Store store;
  const auto v1 = store.insert(MicroversionId{}, 0, "first");
  const auto v2 = store.insert(v1, 5, " second");

  EXPECT_EQ(store.displayName(v1), v1.str());
  EXPECT_FALSE(store.resolveAlias("v1.0").has_value());

  store.setVersionAnnotation(v1, {.alias       = "v1.0",
                                  .description = "First stable release",
                                  .tag         = "release",
                                  .timestamp   = "2026-09-05T20:00:00Z"});

  EXPECT_EQ(store.displayName(v1), "v1.0");
  EXPECT_EQ(store.displayName(v2), v2.str());
  EXPECT_EQ(store.resolveAlias("v1.0"), v1);

  const auto ann = store.versionAnnotation(v1);
  ASSERT_TRUE(ann.has_value());
  EXPECT_EQ(ann->alias, "v1.0");
  EXPECT_EQ(ann->description, "First stable release");
  EXPECT_EQ(ann->tag, "release");
  EXPECT_EQ(ann->timestamp, "2026-09-05T20:00:00.000000000Z");
}

TEST_F(StoreRoundTripTest,
       currentVersionsAndAnnotationsPersistAcrossSaveAndLoad) {
  std::filesystem::create_directories(dir);
  MicroversionId v1;
  MicroversionId v2;
  {
    Store store(perma);
    v1 = store.insert(MicroversionId{}, 0, "hello");
    v2 = store.insert(v1, 5, " world");

    store.setCurrentVersions({v1, v2});
    store.setVersionAnnotation(v1, {.alias       = "genesis",
                                    .description = "The beginning",
                                    .tag         = "milestone",
                                    .timestamp   = "2026-01-01T00:00:00Z"});

    store.save(dir.string());
  }

  // In the side-table container with the scrolls and the links, not in two
  // YAML files of their own. They are side tables like the others: replayed at
  // load, meaningless without the operations they name.
  EXPECT_FALSE(std::filesystem::exists(dir / "current.yaml"));
  EXPECT_FALSE(std::filesystem::exists(dir / "versions.yaml"));

  Store reloaded(perma);
  reloaded.load(dir.string());

  EXPECT_EQ(reloaded.currentVersions(), (std::vector<MicroversionId>{v1, v2}));
  EXPECT_EQ(reloaded.primaryCurrentVersion(), v1);
  EXPECT_EQ(reloaded.resolveAlias("genesis"), v1);
  EXPECT_EQ(reloaded.displayName(v1), "genesis");
  EXPECT_EQ(reloaded.displayName(v2), v2.str());

  const auto ann = reloaded.versionAnnotation(v1);
  ASSERT_TRUE(ann.has_value());
  EXPECT_EQ(ann->alias, "genesis");
  EXPECT_EQ(ann->description, "The beginning");
  EXPECT_EQ(ann->tag, "milestone");
  EXPECT_EQ(ann->timestamp, "2026-01-01T00:00:00.000000000Z");
}
