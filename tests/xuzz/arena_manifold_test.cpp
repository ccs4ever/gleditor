/**
 * @file arena_manifold_test.cpp
 * @brief The ephemeral half of R8: cells with no operations behind them.
 *
 * These are the tests for design/store-slice-convergence.md's step 21, and
 * they are the driver that step was waiting for -- it used to be gated on "a
 * VQL interpreter to drive it", which was withdrawn once three design notes
 * had landed requirements here.
 *
 * The claims being checked are mostly claims about *cost*, which is why an
 * arena exists at all: taking a choice point writes nothing, undoing one is a
 * truncation, and the trail stays empty through a call that only touches cells
 * it minted itself. Each of those is a line in
 * design/vlog-logic-extension.md §5.2-§5.5, and each is cheap to assert and
 * would be easy to lose silently.
 */
#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

#include "common/xanadu/compact_op.hpp"
#include "common/xanadu/microversion.hpp"
#include "common/xanadu/ops.hpp"
#include "common/xanadu/scalar.hpp"
#include "common/xanadu/store.hpp"
#include "common/xanadu/vortex/vortex_core.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"
#include "common/xanadu/zigzag/arena_prefix_wire.hpp"
#include "common/xanadu/zigzag/cell_views.hpp"
#include "common/xanadu/zigzag/manifold.hpp"

namespace {

using xanadu::MicroversionId;
using xanadu::PrimediaSpan;
using xanadu::Store;
using xanadu::ValueKind;
using zigzag::ArenaManifold;
using zigzag::CellRef;
using zigzag::DimRef;
using zigzag::DimVector;
using zigzag::DirectedDim;
using zigzag::isEphemeral;
using zigzag::Manifold;
using zigzag::noCell;
using zigzag::Space;
using zigzag::vortex::VortexCore;

static_assert(std::is_copy_constructible_v<ArenaManifold>);
static_assert(std::is_copy_assignable_v<ArenaManifold>);

/// An arena with two dimensions minted, since every link needs one and a
/// dimension here is just a cell (R12).
struct Arena {
  ArenaManifold m;
  DimRef clone{noCell};
  DimRef step{noCell};

  Arena() {
    clone = m.makeCell("d.clone");
    step  = m.makeCell("d.step");
  }
};

ArenaManifold::PrefixSnapshot
prefixSnapshot(const std::string_view text = "hydrated") {
  ArenaManifold source;
  source.makeCell(text);
  const auto mark = source.mark();
  auto snapshot   = source.exportPrefix(mark);
  EXPECT_TRUE(snapshot);
  EXPECT_TRUE(source.discard(mark));
  return snapshot.value();
}

// -- identity ---------------------------------------------------------------

TEST(ArenaManifoldTest, everyRefCarriesTheEphemeralBit) {
  Arena arena;
  const auto cell = arena.m.makeCell();

  // Not a convention: it is what makes every R8 refusal written before this
  // class existed catch a leak from it.
  EXPECT_TRUE(isEphemeral(cell));
  EXPECT_TRUE(arena.m.contains(cell));
  EXPECT_EQ(arena.m.denseOf(cell), std::optional<std::uint32_t>{2U});

  // A real operation index is not a cell of this arena, and vice versa.
  EXPECT_FALSE(arena.m.contains(1U));
  EXPECT_FALSE(arena.m.contains(noCell));
}

TEST(ArenaManifoldTest, missingHomeDimensionAndProvenanceAreOptional) {
  ArenaManifold arena;
  Store reader;
  EXPECT_EQ(arena.home(), std::nullopt);
  EXPECT_EQ(arena.homeCell(), std::nullopt);
  EXPECT_EQ(arena.authorshipRoot(), std::nullopt);
  EXPECT_EQ(arena.dimensionNamed("d.missing"), std::nullopt);
  EXPECT_EQ(arena.dimensionNamed("d.missing", reader), std::nullopt);

  Store store;
  const auto genesis = store.sliceGenesis(MicroversionId{});
  const auto base    = store.rebuildManifold(genesis);
  ArenaManifold based(&base, &store);
  const auto named = based.dimensionNamed("d.dims");
  ASSERT_TRUE(named);
  EXPECT_EQ(based.dimensionNamed("d.dims", store), named);
  ASSERT_TRUE(base.home());
  ASSERT_TRUE(based.home());
  EXPECT_EQ(*based.home(), *base.home());
  EXPECT_EQ(*based.homeCell(), *base.home());
  EXPECT_EQ(based.authorshipRoot(), std::nullopt);
}

TEST(ArenaManifoldTest, proxyAndDimensionLookupsReturnOptionalReferences) {
  ArenaManifold arena;
  const auto space    = arena.attach(Space{.label = "lookup"});
  const auto arenaDim = arena.ensureDimension("d.lookup");
  arena.bindDimension(arenaDim, space, 101);

  const auto proxy = arena.proxyFor(space, 42);
  EXPECT_EQ(arena.findExistingProxy(space, 42), proxy);
  EXPECT_EQ(arena.findExistingProxy(space, 43), std::nullopt);

  EXPECT_EQ(arena.dimIn(space, arenaDim), std::optional<DimRef>{101});
  EXPECT_EQ(arena.dimIn(0, arenaDim), std::nullopt);
  EXPECT_EQ(arena.dimIn(space, 202), std::nullopt);
  EXPECT_EQ(arena.arenaDimFor(space, 101), std::optional<DimRef>{arenaDim});
  EXPECT_EQ(arena.arenaDimFor(space, 202), std::nullopt);

  // An absent space selects a wildcard lookup and accepts arena-local dims.
  EXPECT_EQ(arena.arenaDimFor(std::nullopt, 101),
            std::optional<DimRef>{arenaDim});
  EXPECT_EQ(arena.arenaDimFor(std::nullopt, arenaDim),
            std::optional<DimRef>{arenaDim});
  EXPECT_EQ(arena.arenaDimFor(0, 101), std::nullopt);

  EXPECT_THROW(arena.attach(Space{.storeCell = noCell}), std::invalid_argument);
  const auto cellsBeforeInvalidProxy = arena.cellCount();
  EXPECT_THROW(arena.proxyFor(space, noCell), std::invalid_argument);
  EXPECT_EQ(arena.cellCount(), cellsBeforeInvalidProxy);
}

TEST(ArenaManifoldTest, thePersistentSideRefusesAnArenaRefWithoutBeingTold) {
  Store store;
  const auto at = store.sliceGenesis(MicroversionId{});

  Arena arena;
  const auto ephemeral = arena.m.makeCell();
  ASSERT_TRUE(store.homeCell());
  ASSERT_TRUE(store.dimsDimension());

  // Nothing in Store knows this class exists. The refusal is R8's bit doing
  // the work, which is the whole argument for numbering arena cells this way.
  EXPECT_THROW(store.setLink(at, *store.homeCell(), *store.dimsDimension(),
                             false, ephemeral),
               std::invalid_argument);
}

// -- links ------------------------------------------------------------------

TEST(ArenaManifoldTest, aLinkIsOneEdgeWithTwoEnds) {
  Arena arena;
  const auto a = arena.m.makeCell("a");
  const auto b = arena.m.makeCell("b");

  ASSERT_TRUE(arena.m.link(a, arena.step, DimVector::POS, b));

  // One call, both ends -- which is what makes Vlog's "unification is one
  // link" literally true rather than three links and a repair.
  EXPECT_EQ(arena.m.linked(a, arena.step, DimVector::POS), b);
  EXPECT_EQ(arena.m.linked(b, arena.step, DimVector::NEG), a);
}

TEST(ArenaManifoldTest, aLinkEvictsWhateverEitherEndHeld) {
  Arena arena;
  const auto a = arena.m.makeCell("a");
  const auto b = arena.m.makeCell("b");
  const auto c = arena.m.makeCell("c");

  ASSERT_TRUE(arena.m.link(a, arena.step, DimVector::POS, b));
  ASSERT_TRUE(arena.m.link(a, arena.step, DimVector::POS, c));

  EXPECT_EQ(arena.m.linked(a, arena.step, DimVector::POS), c);
  EXPECT_EQ(arena.m.linked(c, arena.step, DimVector::NEG), a);
  // b kept nothing: the edge it shared with a is the edge that moved.
  EXPECT_EQ(arena.m.linked(b, arena.step, DimVector::NEG), std::nullopt);
}

TEST(ArenaManifoldTest,
     FullDimensionRunRefusesNewAxisWithoutWritingOnlyOneLinkEnd) {
  constexpr std::size_t maxDimensions =
      std::numeric_limits<std::uint16_t>::max();
  ArenaManifold source;
  std::vector<CellRef> refs;
  refs.reserve(maxDimensions + 2);
  for (std::size_t index = 0; index < maxDimensions + 2; ++index) {
    refs.push_back(source.makeCell());
  }

  const auto mark = source.mark();
  auto snapshot   = source.exportPrefix(mark);
  ASSERT_TRUE(snapshot);
  snapshot->links.reserve(maxDimensions);
  for (std::size_t index = 0; index < maxDimensions; ++index) {
    snapshot->links.push_back(zigzag::DimLink{.dim = refs[index + 1]});
  }
  auto &owner              = snapshot->slots.front();
  owner.linkOffset         = 0;
  owner.linkCount          = static_cast<std::uint16_t>(maxDimensions);
  snapshot->mark.linkSize  = static_cast<std::uint32_t>(maxDimensions);
  snapshot->mark.liveLinks = static_cast<std::uint32_t>(maxDimensions);

  ArenaManifold arena;
  ASSERT_TRUE(arena.hydratePrefix(*snapshot));
  const CellRef fullOwner = refs.front();
  const CellRef target    = refs.back();
  const DimRef newDim     = target;

  EXPECT_THROW((void)arena.link(fullOwner, newDim, DimVector::POS, target),
               std::length_error);
  EXPECT_FALSE(arena.linked(fullOwner, newDim, DimVector::POS));
  EXPECT_FALSE(arena.linked(target, newDim, DimVector::NEG));
  ASSERT_TRUE(arena.slot(fullOwner));
  EXPECT_EQ(arena.slot(fullOwner)->linkCount, maxDimensions);
  ASSERT_TRUE(arena.slot(target));
  EXPECT_EQ(arena.slot(target)->linkCount, 0U);

  const DimRef existingDim = refs[1];
  ASSERT_TRUE(arena.link(fullOwner, existingDim, DimVector::POS, target));
  EXPECT_EQ(arena.linked(fullOwner, existingDim, DimVector::POS), target);
  EXPECT_EQ(arena.linked(target, existingDim, DimVector::NEG), fullOwner);
}

TEST(ArenaManifoldTest, aLinkNeedsCellsThisArenaHolds) {
  Arena arena;
  const auto a = arena.m.makeCell("a");
  EXPECT_FALSE(
      arena.m.link(a, arena.step, DimVector::POS, ArenaManifold::refOf(99U)));
  EXPECT_FALSE(arena.m.link(a, 7U, DimVector::POS, a));
  EXPECT_EQ(arena.m.linked(a, arena.step, DimVector::POS), std::nullopt);
}

// -- deref, which is cloneMaster --------------------------------------------

TEST(ArenaManifoldTest, cloneMasterIsDerefAndWalksNegward) {
  Arena arena;
  const auto master = arena.m.makeCell("foo");
  const auto mid    = arena.m.makeCell();
  const auto tail   = arena.m.makeCell();

  ASSERT_TRUE(arena.m.link(master, arena.clone, DimVector::POS, mid));
  ASSERT_TRUE(arena.m.link(mid, arena.clone, DimVector::POS, tail));

  EXPECT_EQ(arena.m.cloneMaster(tail, arena.clone), master);
  EXPECT_EQ(arena.m.cloneMaster(mid, arena.clone), master);
  EXPECT_EQ(arena.m.cloneMaster(master, arena.clone), master);
}

TEST(ArenaManifoldTest, aRankThatLoopsAnswersTheCellItStartedFrom) {
  Arena arena;
  const auto one = arena.m.makeCell("f");
  const auto two = arena.m.makeCell();
  ASSERT_TRUE(arena.m.link(one, arena.clone, DimVector::POS, two));
  ASSERT_TRUE(arena.m.link(two, arena.clone, DimVector::POS, one));

  // X = f(X) builds a rational term rather than being refused, so the guard is
  // exercised in ordinary operation and not only by a pathological program.
  EXPECT_EQ(arena.m.cloneMaster(one, arena.clone), one);
  EXPECT_EQ(arena.m.cloneMaster(two, arena.clone), two);
}

TEST(ArenaManifoldTest, bindingAVariableToAVariableThenToATermPropagates) {
  // Vlog §4.2: the var-var case is what decides whether a binding mechanism is
  // correct, and it is the one a copying or pointer-based representation gets
  // wrong. X = Y with both unbound, then Y = foo, must leave X reading foo.
  Arena arena;
  const auto x = arena.m.makeCell(); // bare: unbound
  const auto y = arena.m.makeCell();

  // X = Y: splice X's rank onto the posward tail of Y's. One link.
  ASSERT_TRUE(arena.m.link(y, arena.clone, DimVector::POS, x));
  EXPECT_EQ(arena.m.cloneMaster(x, arena.clone), y);
  EXPECT_TRUE(arena.m.contentOf(y).empty()); // still unbound

  // Y = foo: the master gains content, and X reads it because X reads through
  // the master. No step of this overwrote a pointer.
  const auto foo = arena.m.makeCell("foo");
  ASSERT_TRUE(arena.m.link(foo, arena.clone, DimVector::POS, y));

  EXPECT_EQ(arena.m.cloneMaster(x, arena.clone), foo);
  EXPECT_EQ(arena.m.textOf(arena.m.cloneMaster(x, arena.clone).value()), "foo");
}

// -- choice points ----------------------------------------------------------

TEST(ArenaManifoldTest, hydrationFloorIsNotReportedAsALiveMark) {
  ArenaManifold arena;
  ASSERT_TRUE(arena.hydratePrefix(prefixSnapshot()));
  EXPECT_EQ(arena.outstandingMarks(), 1U);
  EXPECT_EQ(arena.liveMarks(), 0U);

  const auto outer = arena.mark();
  EXPECT_EQ(arena.outstandingMarks(), 2U);
  EXPECT_EQ(arena.liveMarks(), 1U);
  const auto inner = arena.mark();
  EXPECT_EQ(arena.outstandingMarks(), 3U);
  EXPECT_EQ(arena.liveMarks(), 2U);

  EXPECT_TRUE(arena.release(inner));
  EXPECT_EQ(arena.outstandingMarks(), 2U);
  EXPECT_EQ(arena.liveMarks(), 1U);

  const auto nested = arena.mark();
  EXPECT_TRUE(arena.discard(nested));
  EXPECT_EQ(arena.outstandingMarks(), 2U);
  EXPECT_EQ(arena.liveMarks(), 1U);
  EXPECT_TRUE(arena.discard(outer));
  EXPECT_EQ(arena.outstandingMarks(), 1U);
  EXPECT_EQ(arena.liveMarks(), 0U);

  arena.evictOldestMark();
  EXPECT_EQ(arena.outstandingMarks(), 0U);
  EXPECT_EQ(arena.liveMarks(), 0U);
}

TEST(ArenaManifoldTest, ordinaryNestedMarksAreAllLive) {
  ArenaManifold arena;
  const auto outer = arena.mark();
  const auto inner = arena.mark();
  EXPECT_EQ(arena.outstandingMarks(), 2U);
  EXPECT_EQ(arena.liveMarks(), 2U);

  EXPECT_TRUE(arena.release(inner));
  EXPECT_EQ(arena.liveMarks(), 1U);
  EXPECT_TRUE(arena.discard(outer));
  EXPECT_EQ(arena.liveMarks(), 0U);
}

TEST(ArenaManifoldTest, evictingTheOldestHydrationFloorKeepsRealMarksLive) {
  ArenaManifold arena;
  ASSERT_TRUE(arena.hydratePrefix(prefixSnapshot()));
  const auto outer = arena.mark();
  const auto inner = arena.mark();
  ASSERT_EQ(arena.outstandingMarks(), 3U);
  ASSERT_EQ(arena.liveMarks(), 2U);

  arena.evictOldestMark();
  EXPECT_EQ(arena.outstandingMarks(), 2U);
  EXPECT_EQ(arena.liveMarks(), 2U);
  EXPECT_TRUE(arena.release(inner));
  EXPECT_EQ(arena.outstandingMarks(), 1U);
  EXPECT_EQ(arena.liveMarks(), 1U);
  EXPECT_TRUE(arena.discard(outer));
  EXPECT_EQ(arena.outstandingMarks(), 0U);
  EXPECT_EQ(arena.liveMarks(), 0U);
}

TEST(ArenaManifoldTest, hydrationUnderARealMarkRefusesWithoutMutation) {
  ArenaManifold arena;
  const auto cell           = arena.makeCell("before");
  const auto dim            = arena.makeCell("d.test");
  const auto originalTarget = arena.makeCell("original target");
  ASSERT_TRUE(arena.link(cell, dim, DimVector::POS, originalTarget));
  const auto mark  = arena.mark();
  const auto fresh = arena.makeCell("under mark");
  ASSERT_TRUE(arena.link(cell, dim, DimVector::POS, fresh));
  const auto beforeCells = arena.cellCount();
  const auto beforeTrail = arena.trailSize();

  const auto refused = arena.hydratePrefix(prefixSnapshot("replacement"));
  ASSERT_FALSE(refused);
  EXPECT_EQ(refused.error(), zigzag::ArenaRefusal::MarksOutstanding);
  EXPECT_EQ(zigzag::toString(refused.error()), "marks outstanding");
  EXPECT_EQ(arena.cellCount(), beforeCells);
  EXPECT_EQ(arena.outstandingMarks(), 1U);
  EXPECT_EQ(arena.liveMarks(), 1U);
  EXPECT_EQ(arena.trailSize(), beforeTrail);
  EXPECT_EQ(arena.textOf(cell), "before");
  EXPECT_EQ(arena.textOf(fresh), "under mark");
  EXPECT_EQ(arena.linked(cell, dim, DimVector::POS), fresh);

  EXPECT_TRUE(arena.release(mark));
  EXPECT_EQ(arena.cellCount(), 3U);
  EXPECT_EQ(arena.textOf(cell), "before");
  EXPECT_EQ(arena.linked(cell, dim, DimVector::POS), originalTarget);
}

TEST(ArenaManifoldTest, evictedHydrationFloorCanBeRehydrated) {
  ArenaManifold arena;
  const auto snapshot = prefixSnapshot();
  ASSERT_TRUE(arena.hydratePrefix(snapshot));
  const auto hydratedCell = ArenaManifold::refOf(0);
  ASSERT_EQ(arena.textOf(hydratedCell), "hydrated");

  arena.evictOldestMark();
  EXPECT_EQ(arena.outstandingMarks(), 0U);
  EXPECT_EQ(arena.liveMarks(), 0U);
  EXPECT_EQ(arena.textOf(hydratedCell), "hydrated");

  ASSERT_TRUE(arena.hydratePrefix(snapshot));
  EXPECT_EQ(arena.outstandingMarks(), 1U);
  EXPECT_EQ(arena.liveMarks(), 0U);
  EXPECT_EQ(arena.textOf(hydratedCell), "hydrated");
}

TEST(ArenaManifoldTest, staleReleaseOrDiscardCannotConsumeSoleHydrationFloor) {
  ArenaManifold arena;
  ASSERT_TRUE(arena.hydratePrefix(prefixSnapshot()));
  EXPECT_FALSE(arena.release(zigzag::Mark{}));
  EXPECT_EQ(arena.outstandingMarks(), 1U);
  EXPECT_EQ(arena.liveMarks(), 0U);
  EXPECT_FALSE(arena.discard(zigzag::Mark{}));
  EXPECT_EQ(arena.outstandingMarks(), 1U);
  EXPECT_EQ(arena.liveMarks(), 0U);
}

TEST(ArenaManifoldTest, movesTransferHydrationAndRealMarksAndResetSources) {
  ArenaManifold source;
  ASSERT_TRUE(source.hydratePrefix(prefixSnapshot()));
  const auto realMark = source.mark();
  const auto realCell = source.makeCell("real");

  ArenaManifold moved(std::move(source));
  EXPECT_EQ(moved.outstandingMarks(), 2U);
  EXPECT_EQ(moved.liveMarks(), 1U);
  EXPECT_EQ(moved.textOf(ArenaManifold::refOf(0)), "hydrated");
  EXPECT_EQ(moved.textOf(realCell), "real");
  EXPECT_EQ(source.outstandingMarks(), 0U);
  EXPECT_EQ(source.liveMarks(), 0U);
  EXPECT_EQ(source.cellCount(), 0U);
  const auto sourceCell = source.makeCell("usable");
  EXPECT_EQ(source.textOf(sourceCell), "usable");
  const auto sourceMark = source.mark();
  EXPECT_TRUE(source.release(sourceMark));
  EXPECT_TRUE(moved.release(realMark));
  EXPECT_EQ(moved.outstandingMarks(), 1U);
  EXPECT_EQ(moved.liveMarks(), 0U);

  Store store;
  const auto genesis = store.sliceGenesis(MicroversionId{});
  const auto base    = store.rebuildManifold(genesis);
  ArenaManifold assigning(&base, &store);
  assigning.setDefaultSpanReader(&store);
  assigning.setExecutionLimits(100U, 17U, 1024U);
  ASSERT_TRUE(assigning.hydratePrefix(prefixSnapshot()));
  const auto outer         = assigning.mark();
  const auto inner         = assigning.mark();
  const auto assignedCell  = assigning.makeCell("assigned");
  const auto remainingWork = assigning.workRemaining();

  ArenaManifold destination;
  destination.makeCell("old destination");
  destination = std::move(assigning);
  EXPECT_EQ(destination.outstandingMarks(), 3U);
  EXPECT_EQ(destination.liveMarks(), 2U);
  EXPECT_EQ(destination.base(), &base);
  EXPECT_EQ(destination.store(), &store);
  EXPECT_EQ(destination.allocationLimit(), 100U);
  EXPECT_EQ(destination.workRemaining(), remainingWork);
  EXPECT_EQ(destination.textOf(assignedCell), "assigned");
  EXPECT_EQ(assigning.outstandingMarks(), 0U);
  EXPECT_EQ(assigning.liveMarks(), 0U);
  EXPECT_EQ(assigning.cellCount(), 0U);
  const auto fresh = assigning.makeCell("reused source");
  EXPECT_EQ(assigning.textOf(fresh), "reused source");

  EXPECT_TRUE(destination.release(inner));
  EXPECT_TRUE(destination.discard(outer));
  EXPECT_EQ(destination.outstandingMarks(), 1U);
  EXPECT_EQ(destination.liveMarks(), 0U);
  destination.evictOldestMark();
  EXPECT_EQ(destination.outstandingMarks(), 0U);
  EXPECT_EQ(destination.liveMarks(), 0U);
}

TEST(ArenaManifoldTest, releaseTruncatesCellsMintedUnderTheMark) {
  Arena arena;
  const auto before = arena.m.cellCount();
  const auto mark   = arena.m.mark();

  const auto a = arena.m.makeCell("a");
  const auto b = arena.m.makeCell("b");
  ASSERT_TRUE(arena.m.link(a, arena.step, DimVector::POS, b));
  EXPECT_EQ(arena.m.cellCount(), before + 2);

  EXPECT_TRUE(arena.m.release(mark));

  // Gone, not garbage: there is nothing to collect afterwards.
  EXPECT_EQ(arena.m.cellCount(), before);
  EXPECT_FALSE(arena.m.contains(a));
  EXPECT_EQ(arena.m.outstandingMarks(), 0U);
}

TEST(ArenaManifoldTest, theTrailStaysEmptyWhileOnlyYoungCellsAreWritten) {
  Arena arena;
  const auto mark = arena.m.mark();

  const auto a = arena.m.makeCell();
  const auto b = arena.m.makeCell();
  ASSERT_TRUE(arena.m.link(a, arena.step, DimVector::POS, b));
  ASSERT_TRUE(arena.m.link(b, arena.clone, DimVector::POS, a));

  // §5.3's claim, measured: binding a variable minted for this activation
  // writes no trail entry, because the truncation that removes the cell is
  // already the undo. This is the WAM's conditional-trailing rule.
  EXPECT_EQ(arena.m.trailSize(), 0U);
  EXPECT_TRUE(arena.m.release(mark));
}

TEST(ArenaManifoldTest, writingAnOlderCellTrailsItOnceAndReleaseRestoresIt) {
  Arena arena;
  const auto old   = arena.m.makeCell("old");
  const auto first = arena.m.makeCell("first");
  ASSERT_TRUE(arena.m.link(old, arena.step, DimVector::POS, first));

  const auto mark = arena.m.mark();
  const auto next = arena.m.makeCell("next");

  // Head unification binds a caller's variable on every call, so this is the
  // common case rather than an edge one.
  ASSERT_TRUE(arena.m.link(old, arena.step, DimVector::POS, next));
  EXPECT_EQ(arena.m.linked(old, arena.step, DimVector::POS), next);

  // *Two* entries, not one, and the second is the interesting one: setting a
  // link evicts whatever the far end held, and `first` is an older cell too.
  // So the trail cost of a binding is one entry per old cell the edit touches,
  // and an eviction touches one. A displaced occupant is easy to forget when
  // counting what an undo has to restore.
  EXPECT_EQ(arena.m.trailSize(), 2U);

  // Written twice under one mark, and still two entries: both cells' runs were
  // copied above the mark by the first write, so the second needs no undo of
  // its own.
  ASSERT_TRUE(arena.m.link(old, arena.clone, DimVector::POS, next));
  EXPECT_EQ(arena.m.trailSize(), 2U);

  EXPECT_TRUE(arena.m.release(mark));

  // The link *inside a run below the mark* is what a header-only trail entry
  // would have got wrong: truncating the arena cannot unwrite a DimLink that
  // was overwritten in place.
  EXPECT_EQ(arena.m.linked(old, arena.step, DimVector::POS), first);
  EXPECT_EQ(arena.m.linked(first, arena.step, DimVector::NEG), old);
  EXPECT_EQ(arena.m.linked(old, arena.clone, DimVector::POS), std::nullopt);
  EXPECT_EQ(arena.m.trailSize(), 0U);
  EXPECT_EQ(arena.m.trailSize(), 0U);
}

TEST(ArenaManifoldTest, releaseRestoresScalarBitsForEmptyRunsAtTheFloor) {
  ArenaManifold arena;
  const auto scalar = arena.makeScalarCell(std::int64_t{37});
  const auto before = arena.slot(scalar);
  ASSERT_TRUE(before);
  ASSERT_EQ(before->linkCount, 0U);
  ASSERT_EQ(before->spanCount, 0U);

  const auto mark = arena.mark();
  ASSERT_TRUE(arena.setValueBits(scalar, ValueKind::Bool, 1));
  EXPECT_EQ(arena.slot(scalar)->valueKind,
            static_cast<std::uint8_t>(ValueKind::Bool));
  EXPECT_TRUE(arena.release(mark));

  ASSERT_TRUE(arena.slot(scalar));
  EXPECT_EQ(arena.slot(scalar)->valueKind,
            static_cast<std::uint8_t>(ValueKind::Int64));
  EXPECT_EQ(arena.slot(scalar)->valueBits, 37U);
}

TEST(ArenaManifoldTest, repeatedScalarWritesRestoreAcrossNestedMarks) {
  ArenaManifold arena;
  const auto scalar = arena.makeScalarCell(std::int64_t{7});
  const auto outer  = arena.mark();
  ASSERT_TRUE(arena.setValueBits(scalar, ValueKind::Int64, 11));

  const auto inner = arena.mark();
  ASSERT_TRUE(arena.setValueBits(scalar, ValueKind::Bool, 1));
  ASSERT_TRUE(arena.setValueBits(scalar, ValueKind::Int64, 19));
  EXPECT_TRUE(arena.release(inner));
  EXPECT_EQ(arena.slot(scalar)->valueKind,
            static_cast<std::uint8_t>(ValueKind::Int64));
  EXPECT_EQ(arena.slot(scalar)->valueBits, 11U);

  EXPECT_TRUE(arena.release(outer));
  EXPECT_EQ(arena.slot(scalar)->valueKind,
            static_cast<std::uint8_t>(ValueKind::Int64));
  EXPECT_EQ(arena.slot(scalar)->valueBits, 7U);
}

TEST(ArenaManifoldTest, hydratedPrefixTrailsEmptyRunSlotHeaders) {
  ArenaManifold source;
  const auto scalar = source.makeScalarCell(std::int64_t{23});
  const auto outer  = source.mark();
  ASSERT_TRUE(source.setValueBits(scalar, ValueKind::Int64, 31));
  const auto mark = source.mark();
  ASSERT_GT(mark.trailSize, 0U);
  ASSERT_TRUE(source.setValueBits(scalar, ValueKind::Bool, 1));
  ASSERT_GT(source.trailSize(), 0U);

  const auto exported = source.exportPrefix(mark);
  ASSERT_TRUE(exported.has_value())
      << (exported ? "" : zigzag::toString(exported.error()));
  EXPECT_EQ(exported->mark.trailSize, 0U);
  const auto decoded =
      zigzag::decodeArenaPrefix(zigzag::encodeArenaPrefix(*exported));
  ASSERT_TRUE(decoded);
  EXPECT_EQ(decoded->mark.trailSize, 0U);

  ArenaManifold hydrated;
  hydrated.makeCell("replaced destination");
  hydrated.makeCell("also replaced");
  ASSERT_TRUE(hydrated.hydratePrefix(*decoded));
  EXPECT_EQ(hydrated.cellCount(), 1U);
  ASSERT_TRUE(hydrated.setValueBits(scalar, ValueKind::Bool, 1));
  EXPECT_TRUE(hydrated.release(decoded->mark));

  EXPECT_EQ(hydrated.slot(scalar)->valueKind,
            static_cast<std::uint8_t>(ValueKind::Int64));
  EXPECT_EQ(hydrated.slot(scalar)->valueBits, 31U);
  EXPECT_EQ(source.slot(scalar)->valueKind,
            static_cast<std::uint8_t>(ValueKind::Bool));
  EXPECT_TRUE(source.release(mark));
  EXPECT_EQ(source.slot(scalar)->valueKind,
            static_cast<std::uint8_t>(ValueKind::Int64));
  EXPECT_EQ(source.slot(scalar)->valueBits, 31U);
  EXPECT_TRUE(source.release(outer));
  EXPECT_EQ(source.slot(scalar)->valueKind,
            static_cast<std::uint8_t>(ValueKind::Int64));
  EXPECT_EQ(source.slot(scalar)->valueBits, 23U);
}

TEST(ArenaManifoldTest, releaseRestoresContentRestatedUnderTheMark) {
  Arena arena;
  const auto cell = arena.m.makeCell("before");
  const auto mark = arena.m.mark();

  const auto after = arena.m.intern("after");
  ASSERT_TRUE(arena.m.setContent(cell, std::span{&after, 1}));
  EXPECT_EQ(arena.m.textOf(cell), "after");

  EXPECT_TRUE(arena.m.release(mark));
  EXPECT_EQ(arena.m.textOf(cell), "before");
}

TEST(ArenaManifoldTest, contentRunAtTheUint16LimitIsPreserved) {
  Arena arena;
  const auto cell = arena.m.makeCell();
  std::vector<PrimediaSpan> spans(65'535);
  for (std::size_t i = 0; i < spans.size(); ++i) {
    spans[i] = PrimediaSpan{.start = i, .length = i + 1};
  }

  ASSERT_TRUE(arena.m.setContent(cell, spans));

  ASSERT_TRUE(arena.m.slot(cell));
  EXPECT_EQ(arena.m.slot(cell)->spanCount, 65'535U);
  EXPECT_THAT(arena.m.contentOf(cell), testing::ElementsAreArray(spans));
}

TEST(ArenaManifoldTest, oversizedContentRunRefusesBeforeChangingAnOwnCell) {
  Arena arena;
  const auto cell             = arena.m.makeCell("original");
  const auto originalSlotView = arena.m.slot(cell);
  ASSERT_TRUE(originalSlotView);
  const zigzag::CellSlot originalSlot = *originalSlotView;
  const std::vector<PrimediaSpan> originalContent{
      arena.m.contentOf(cell).begin(), arena.m.contentOf(cell).end()};
  const auto mark = arena.m.mark();
  std::vector<PrimediaSpan> oversized(65'536);

  const auto refused = arena.m.setContent(cell, oversized);

  ASSERT_FALSE(refused);
  EXPECT_EQ(refused.error(), zigzag::ArenaRefusal::ContentRunTooLong);
  EXPECT_EQ(arena.m.cellCount(), mark.cellCount);
  EXPECT_EQ(arena.m.cells()[*arena.m.denseOf(cell)], originalSlot);
  EXPECT_THAT(arena.m.contentOf(cell),
              testing::ElementsAreArray(originalContent));
  EXPECT_EQ(arena.m.trailSize(), mark.trailSize);
  EXPECT_EQ(arena.m.slot(cell)->spanOffset, originalSlot.spanOffset);
  EXPECT_EQ(arena.m.slot(cell)->spanCount, originalSlot.spanCount);
  const auto refusedState = arena.m.mark();
  EXPECT_EQ(refusedState.contentSize, mark.contentSize);
  EXPECT_EQ(refusedState.liveContent, mark.liveContent);
  EXPECT_EQ(refusedState.trailSize, mark.trailSize);
  EXPECT_TRUE(arena.m.discard(refusedState));

  // A later valid write under this same choice point still trails and rolls
  // back normally; the refusal did not partially consume the run or trail.
  const auto replacement = arena.m.intern("replacement");
  ASSERT_TRUE(arena.m.setContent(cell, std::span{&replacement, 1}));
  EXPECT_TRUE(arena.m.release(mark));
  EXPECT_THAT(arena.m.contentOf(cell),
              testing::ElementsAreArray(originalContent));
}

TEST(ArenaManifoldTest, oversizedQuoteRefusesBeforeMintingOrSpendingWork) {
  ArenaManifold arena;
  arena.setExecutionLimits(8, 1, 0);
  std::vector<PrimediaSpan> oversized(65'536);

  EXPECT_THROW(arena.makeQuote(0, oversized), std::length_error);
  EXPECT_EQ(arena.cellCount(), 0U);

  // The one unit of work remains available because the rejected quote did not
  // reach mintSlot()'s work consumption.
  EXPECT_TRUE(isEphemeral(arena.makeCell()));
  EXPECT_EQ(arena.cellCount(), 1U);
}

TEST(ArenaManifoldTest, marksNestAndReleaseInReverse) {
  Arena arena;
  const auto base = arena.m.makeCell("base");

  const auto outer = arena.m.mark();
  const auto one   = arena.m.makeCell("one");
  ASSERT_TRUE(arena.m.link(base, arena.step, DimVector::POS, one));

  const auto inner = arena.m.mark();
  const auto two   = arena.m.makeCell("two");
  ASSERT_TRUE(arena.m.link(base, arena.step, DimVector::POS, two));
  EXPECT_EQ(arena.m.outstandingMarks(), 2U);

  EXPECT_TRUE(arena.m.release(inner));
  EXPECT_EQ(arena.m.linked(base, arena.step, DimVector::POS), one);
  EXPECT_TRUE(arena.m.contains(one));

  EXPECT_TRUE(arena.m.release(outer));
  EXPECT_EQ(arena.m.linked(base, arena.step, DimVector::POS), std::nullopt);
  EXPECT_FALSE(arena.m.contains(one));
}

TEST(ArenaManifoldTest, releaseRemovesDimensionsMintedUnderTheMark) {
  ArenaManifold arena;
  const auto existing   = arena.ensureDimension("d.existing");
  const auto mark       = arena.mark();
  const auto rolledBack = arena.ensureDimension("d.temporary");

  EXPECT_EQ(arena.dimensionNamed("d.existing"), existing);
  EXPECT_EQ(arena.dimensionNamed("d.temporary"), rolledBack);
  EXPECT_TRUE(arena.release(mark));

  EXPECT_EQ(arena.dimensionNamed("d.existing"), existing);
  EXPECT_EQ(arena.dimensionNamed("d.temporary"), std::nullopt);
  const auto reminted = arena.ensureDimension("d.temporary");
  EXPECT_EQ(arena.dimensionNamed("d.temporary"), reminted);
  EXPECT_EQ(arena.textOf(reminted), "d.temporary");
}

TEST(ArenaManifoldTest, nestedDimensionJournalFollowsReleaseAndDiscard) {
  ArenaManifold arena;
  const auto outer     = arena.mark();
  const auto retained  = arena.ensureDimension("d.outer");
  const auto inner     = arena.mark();
  const auto discarded = arena.ensureDimension("d.inner");

  EXPECT_TRUE(arena.discard(inner));
  EXPECT_EQ(arena.dimensionNamed("d.inner"), discarded);
  EXPECT_TRUE(arena.release(outer));
  EXPECT_EQ(arena.dimensionNamed("d.outer"), std::nullopt);
  EXPECT_EQ(arena.dimensionNamed("d.inner"), std::nullopt);

  const auto nextOuter = arena.mark();
  const auto committed = arena.ensureDimension("d.committed");
  EXPECT_TRUE(arena.discard(nextOuter));
  EXPECT_EQ(arena.dimensionNamed("d.committed"), committed);

  const auto probe     = arena.mark();
  const auto temporary = arena.ensureDimension("d.probe");
  EXPECT_TRUE(arena.release(probe));
  EXPECT_EQ(arena.dimensionNamed("d.committed"), committed);
  EXPECT_EQ(arena.dimensionNamed("d.probe"), std::nullopt);
  EXPECT_NE(retained, discarded);
  EXPECT_FALSE(arena.contains(temporary));
}

TEST(ArenaManifoldTest, hydratedPrefixTreatsItsDimensionMapAsCommitted) {
  ArenaManifold source;
  const auto inherited = source.ensureDimension("d.inherited");
  const auto mark      = source.mark();
  source.ensureDimension("d.after-mark");

  const auto exported = source.exportPrefix(mark);
  ASSERT_TRUE(exported.has_value())
      << (exported ? "" : zigzag::toString(exported.error()));
  EXPECT_EQ(exported->mark.dimensionCount, 0U);
  const auto wire = zigzag::encodeArenaPrefix(*exported);
  EXPECT_EQ(wire.substr(0, 4), "APF2");
  EXPECT_FALSE(zigzag::decodeArenaPrefix("APFX"));
  const auto decoded = zigzag::decodeArenaPrefix(wire);
  ASSERT_TRUE(decoded);
  EXPECT_EQ(decoded->mark.dimensionCount, 0U);

  ArenaManifold hydrated;
  ASSERT_TRUE(hydrated.hydratePrefix(*decoded));
  EXPECT_EQ(hydrated.dimensionNamed("d.inherited"), inherited);
  EXPECT_EQ(hydrated.dimensionNamed("d.after-mark"), std::nullopt);
  const auto child = hydrated.mark();
  EXPECT_TRUE(hydrated.release(child));
  EXPECT_EQ(hydrated.dimensionNamed("d.inherited"), inherited);
}

TEST(ArenaManifoldTest, malformedPrefixRefusesWithoutChangingAPopulatedArena) {
  ArenaManifold source;
  const auto first  = source.makeCell("first");
  const auto second = source.makeCell("second");
  const auto dim    = source.makeCell("d.snapshot");
  ASSERT_TRUE(source.link(first, dim, DimVector::POS, second));
  const auto sourceMark = source.mark();
  const auto exported   = source.exportPrefix(sourceMark);
  ASSERT_TRUE(exported.has_value())
      << (exported ? "" : zigzag::toString(exported.error()));

  const auto assertRejectedPreservingDestination =
      [&](const ArenaManifold::PrefixSnapshot &malformed) {
        ArenaManifold destination;
        const auto keep    = destination.makeCell("keep");
        const auto other   = destination.makeCell("other");
        const auto linkDim = destination.makeCell("d.keep");
        ASSERT_TRUE(destination.link(keep, linkDim, DimVector::POS, other));
        const auto originalSlot = *destination.slot(keep);
        const std::vector<PrimediaSpan> originalContent{
            destination.contentOf(keep).begin(),
            destination.contentOf(keep).end()};
        const std::vector<zigzag::DimLink> originalLinks{
            destination.dimensionsOf(keep).begin(),
            destination.dimensionsOf(keep).end()};

        const auto refused = destination.hydratePrefix(malformed);

        ASSERT_FALSE(refused.has_value());
        EXPECT_EQ(refused.error(), zigzag::ArenaRefusal::MalformedPrefix);
        EXPECT_EQ(destination.cellCount(), 3U);
        ASSERT_TRUE(destination.slot(keep));
        EXPECT_EQ(*destination.slot(keep), originalSlot);
        EXPECT_THAT(destination.contentOf(keep),
                    testing::ElementsAreArray(originalContent));
        EXPECT_THAT(destination.dimensionsOf(keep),
                    testing::ElementsAreArray(originalLinks));
        EXPECT_EQ(destination.linked(keep, linkDim, DimVector::POS), other);
        EXPECT_EQ(destination.outstandingMarks(), 0U);
      };

  auto badFloor = *exported;
  badFloor.mark.cellCount++;
  assertRejectedPreservingDestination(badFloor);

  auto badContentRange = *exported;
  badContentRange.slots.front().spanOffset =
      static_cast<std::uint32_t>(badContentRange.content.size() + 1);
  assertRejectedPreservingDestination(badContentRange);

  auto badLinkRange = *exported;
  badLinkRange.slots.front().linkOffset =
      static_cast<std::uint32_t>(badLinkRange.links.size() + 1);
  assertRejectedPreservingDestination(badLinkRange);

  auto badLastOp                 = *exported;
  badLastOp.slots.front().lastOp = ArenaManifold::refOf(1);
  assertRejectedPreservingDestination(badLastOp);

  auto badLiveCount = *exported;
  badLiveCount.mark.liveContent++;
  assertRejectedPreservingDestination(badLiveCount);

  auto badScratchRange = *exported;
  ASSERT_FALSE(badScratchRange.content.empty());
  ASSERT_FALSE(badScratchRange.scratch.empty());
  badScratchRange.content.front().length = badScratchRange.scratch.size() + 1;
  assertRejectedPreservingDestination(badScratchRange);

  auto overlappingRuns                = *exported;
  overlappingRuns.slots[1].spanOffset = overlappingRuns.slots[0].spanOffset;
  assertRejectedPreservingDestination(overlappingRuns);
}

TEST(ArenaManifoldTest, prefixExportRefusesARealQuoteWithoutConsumingItsMark) {
  ArenaManifold arena;
  const PrimediaSpan quoteSpan{.start = 0, .length = 1};
  const auto quote =
      arena.makeQuote(0, std::span<const PrimediaSpan>{&quoteSpan, 1});
  const auto mark = arena.mark();

  const auto refused = arena.exportPrefix(mark);

  ASSERT_FALSE(refused.has_value());
  EXPECT_EQ(refused.error(), zigzag::ArenaRefusal::UnsupportedPrefixState);
  EXPECT_EQ(arena.outstandingMarks(), 1U);
  EXPECT_TRUE(arena.contains(quote));
  ASSERT_TRUE(arena.setValueBits(quote, ValueKind::Bool, 1));
  EXPECT_TRUE(arena.release(mark));
  EXPECT_EQ(arena.valueKindOf(quote), ValueKind::None);
  EXPECT_THAT(arena.contentOf(quote), testing::ElementsAre(quoteSpan));
}

TEST(ArenaManifoldTest, prefixExportExcludesQuoteStateCreatedAfterItsMark) {
  ArenaManifold arena;
  const auto mark = arena.mark();
  const PrimediaSpan quoteSpan{.start = 0, .length = 1};
  const auto quote =
      arena.makeQuote(0, std::span<const PrimediaSpan>{&quoteSpan, 1});

  const auto exported = arena.exportPrefix(mark);

  ASSERT_TRUE(exported.has_value())
      << (exported ? "" : zigzag::toString(exported.error()));
  EXPECT_EQ(exported->mark.cellCount, mark.cellCount);
  EXPECT_EQ(exported->mark.quoteSpaceCount, 0U);
  EXPECT_TRUE(exported->slots.empty());
  EXPECT_TRUE(arena.contains(quote));
  EXPECT_TRUE(arena.release(mark));
  EXPECT_FALSE(arena.contains(quote));
}

TEST(ArenaManifoldTest, arenaPrefixWireSizeChecksTheUint32FrameBoundary) {
  constexpr std::uint64_t maxWireSize =
      std::numeric_limits<std::uint32_t>::max();
  const zigzag::detail::ArenaPrefixWireCounts exact{
      .slots        = 1,
      .scratchBytes = maxWireSize - 80 - 32,
  };

  const auto exactSize = zigzag::detail::arenaPrefixWireSize(exact);
  ASSERT_TRUE(exactSize);
  EXPECT_EQ(*exactSize, maxWireSize);

  auto tooLarge = exact;
  tooLarge.scratchBytes++;
  EXPECT_FALSE(zigzag::detail::arenaPrefixWireSize(tooLarge));

  const zigzag::detail::ArenaPrefixWireCounts unrepresentable{
      .slots = std::numeric_limits<std::uint64_t>::max(),
  };
  EXPECT_FALSE(zigzag::detail::arenaPrefixWireSize(unrepresentable));
}

TEST(ArenaManifoldTest, arenaPrefixWireSizeMatchesAnEncodedSmallPrefix) {
  ArenaManifold source;
  const auto first  = source.makeCell("payload");
  const auto second = source.makeCell("neighbor");
  const auto dim    = source.ensureDimension("d.wire");
  ASSERT_TRUE(source.link(first, dim, DimVector::POS, second));
  const auto mark     = source.mark();
  const auto exported = source.exportPrefix(mark);
  ASSERT_TRUE(exported.has_value());

  std::uint64_t dimensionNameBytes = 0;
  for (const auto &entry : exported->arenaDims) {
    dimensionNameBytes += entry.first.size();
  }
  const zigzag::detail::ArenaPrefixWireCounts counts{
      .slots              = exported->slots.size(),
      .links              = exported->links.size(),
      .content            = exported->content.size(),
      .scratchBytes       = exported->scratch.size(),
      .shadows            = exported->shadowOrder.size(),
      .dimensions         = exported->arenaDims.size(),
      .dimensionNameBytes = dimensionNameBytes,
  };
  const auto predicted = zigzag::detail::arenaPrefixWireSize(counts);
  ASSERT_TRUE(predicted);

  const auto encoded = zigzag::encodeArenaPrefix(*exported);
  EXPECT_EQ(*predicted, encoded.size());
}

TEST(ArenaManifoldTest, discardKeepsTheBindingsMadeUnderTheChoicePoint) {
  Arena arena;
  const auto base = arena.m.makeCell("base");

  const auto mark  = arena.m.mark();
  const auto bound = arena.m.makeCell("bound");
  ASSERT_TRUE(arena.m.link(base, arena.step, DimVector::POS, bound));

  // Cut, and success: §5.4's distinction. What is thrown away is the ability
  // to retry, not the work.
  EXPECT_TRUE(arena.m.discard(mark));
  EXPECT_EQ(arena.m.outstandingMarks(), 0U);
  EXPECT_EQ(arena.m.linked(base, arena.step, DimVector::POS), bound);
  EXPECT_TRUE(arena.m.contains(bound));
}

TEST(ArenaManifoldTest,
     discardLastMarkClearsUndoRecordsButKeepsCommittedState) {
  Arena arena;
  const auto base  = arena.m.makeCell("base");
  const auto mark  = arena.m.mark();
  const auto bound = arena.m.makeCell("bound");
  ASSERT_TRUE(arena.m.link(base, arena.step, DimVector::POS, bound));
  ASSERT_GT(arena.m.trailSize(), 0U);

  EXPECT_TRUE(arena.m.discard(mark));
  EXPECT_EQ(arena.m.outstandingMarks(), 0U);
  EXPECT_EQ(arena.m.trailSize(), 0U);
  EXPECT_EQ(arena.m.linked(base, arena.step, DimVector::POS), bound);
  EXPECT_EQ(arena.m.linked(bound, arena.step, DimVector::NEG), base);

  const auto nextMark = arena.m.mark();
  EXPECT_EQ(nextMark.trailSize, 0U);
  const auto rejected = arena.m.makeCell("rejected");
  ASSERT_TRUE(arena.m.link(base, arena.step, DimVector::POS, rejected));
  EXPECT_TRUE(arena.m.release(nextMark));
  EXPECT_EQ(arena.m.linked(base, arena.step, DimVector::POS), bound);
  EXPECT_EQ(arena.m.linked(bound, arena.step, DimVector::NEG), base);
  EXPECT_FALSE(arena.m.contains(rejected));
}

TEST(ArenaManifoldTest, discardNestedMarkKeepsUndoForTheEnclosingMark) {
  Arena arena;
  const auto base     = arena.m.makeCell("base");
  const auto original = arena.m.makeCell("original");
  ASSERT_TRUE(arena.m.link(base, arena.step, DimVector::POS, original));

  const auto outer      = arena.m.mark();
  const auto outerValue = arena.m.makeCell("outer");
  ASSERT_TRUE(arena.m.link(base, arena.step, DimVector::POS, outerValue));
  const auto inner      = arena.m.mark();
  const auto innerValue = arena.m.makeCell("inner");
  ASSERT_TRUE(arena.m.link(base, arena.step, DimVector::POS, innerValue));
  ASSERT_GT(arena.m.trailSize(), inner.trailSize);

  EXPECT_TRUE(arena.m.discard(inner));
  EXPECT_EQ(arena.m.outstandingMarks(), 1U);
  EXPECT_GT(arena.m.trailSize(), inner.trailSize);
  EXPECT_EQ(arena.m.linked(base, arena.step, DimVector::POS), innerValue);
  const auto probe = arena.m.mark();
  EXPECT_GT(probe.trailSize, 0U);
  EXPECT_TRUE(arena.m.release(probe));

  EXPECT_TRUE(arena.m.release(outer));
  EXPECT_EQ(arena.m.linked(base, arena.step, DimVector::POS), original);
  EXPECT_EQ(arena.m.linked(original, arena.step, DimVector::NEG), base);
  EXPECT_FALSE(arena.m.contains(outerValue));
  EXPECT_FALSE(arena.m.contains(innerValue));
  EXPECT_EQ(arena.m.trailSize(), 0U);
  EXPECT_EQ(arena.m.outstandingMarks(), 0U);
}

TEST(ArenaManifoldTest, committedTurnsDoNotRetainUnusableUndoRecords) {
  Arena arena;
  const auto cell                 = arena.m.makeCell("initial");
  constexpr std::size_t turnCount = 128;
  for (std::size_t turn = 0; turn < turnCount; ++turn) {
    const auto mark = arena.m.mark();
    EXPECT_EQ(mark.trailSize, 0U);
    const auto text    = std::to_string(turn);
    const auto content = arena.m.intern(text);
    ASSERT_TRUE(arena.m.setContent(cell, std::span{&content, 1}));
    ASSERT_GT(arena.m.trailSize(), 0U);
    EXPECT_TRUE(arena.m.discard(mark));
    EXPECT_EQ(arena.m.trailSize(), 0U);
    EXPECT_EQ(arena.m.textOf(cell), text);
  }
  EXPECT_EQ(arena.m.textOf(cell), std::to_string(turnCount - 1));
  EXPECT_EQ(arena.m.outstandingMarks(), 0U);
}

TEST(ArenaManifoldTest, compactionIsRefusedWhileAChoicePointIsOutstanding) {
  Arena arena;
  const auto mark = arena.m.mark();

  // Load-bearing rather than cautious: a Mark is a set of arena offsets, and
  // compaction moves every run those offsets name.
  EXPECT_FALSE(arena.m.compact());

  EXPECT_TRUE(arena.m.release(mark));
  EXPECT_TRUE(arena.m.compact());
}

TEST(ArenaManifoldTest, releaseReclaimsTheDeadRunsAFailedBranchLeft) {
  Arena arena;
  const auto old = arena.m.makeCell("old");
  ASSERT_TRUE(arena.m.link(old, arena.step, DimVector::POS, old));
  ASSERT_TRUE(arena.m.compact());
  const auto tightBefore = arena.m.deadLinks();

  const auto mark = arena.m.mark();
  for (int i = 0; i < 8; i++) {
    const auto fresh = arena.m.makeCell();
    ASSERT_TRUE(arena.m.link(old, arena.clone, DimVector::POS, fresh));
  }
  EXPECT_GT(arena.m.deadLinks(), tightBefore);

  // Which is why refusing to compact costs nothing: the truncation is the
  // reclamation.
  EXPECT_TRUE(arena.m.release(mark));
  EXPECT_EQ(arena.m.deadLinks(), tightBefore);
}

// -- scalars and scratch, §5.5 ----------------------------------------------

TEST(ArenaManifoldTest, anArenaScalarCarriesBitsAndAllocatesNoBytes) {
  Arena arena;
  const auto cell = arena.m.makeScalarCell(42.0);

  EXPECT_EQ(arena.m.valueKindOf(cell), ValueKind::Double);
  EXPECT_EQ(arena.m.asDouble(cell), 42.0);
  // R6's other half is deliberately absent: unification and arithmetic read
  // the bits, so an evaluation that only computes allocates nothing.
  EXPECT_TRUE(arena.m.contentOf(cell).empty());
  EXPECT_EQ(arena.m.textOf(cell), "");

  EXPECT_EQ(arena.m.asBool(cell), std::nullopt);
  EXPECT_EQ(arena.m.asInt64(cell), std::nullopt);
}

TEST(ArenaManifoldTest, everyNaNComparesAsOneValue) {
  Arena arena;
  const auto quiet =
      arena.m.makeScalarCell(std::numeric_limits<double>::quiet_NaN());
  const auto negated =
      arena.m.makeScalarCell(-std::numeric_limits<double>::quiet_NaN());

  // §4.1 compares scalar bits, so canonicalisation is what makes numeric
  // unification a 64-bit comparison rather than a special case per pattern.
  EXPECT_EQ(arena.m.slot(quiet)->valueBits, arena.m.slot(negated)->valueBits);
}

TEST(ArenaManifoldTest, constructedTextLandsInTheScratchScroll) {
  Arena arena;
  const auto span = arena.m.intern("concatenated");

  EXPECT_EQ(span.scroll, xanadu::scratchScroll);
  EXPECT_EQ(arena.m.scratchTextOf(span), "concatenated");

  const auto cell = arena.m.makeCell("atom");
  ASSERT_EQ(arena.m.contentOf(cell).size(), 1U);
  EXPECT_EQ(arena.m.contentOf(cell).front().scroll, xanadu::scratchScroll);
  EXPECT_EQ(arena.m.textOf(cell), "atom");
}

TEST(ArenaManifoldTest, theApiRefusesToRecordAScratchSpan) {
  Store store;
  const auto at = store.sliceGenesis(MicroversionId{});
  const PrimediaSpan scratch{
      .scroll = xanadu::scratchScroll, .start = 0, .length = 4};
  ASSERT_TRUE(store.homeCell());

  // An address a failed branch throws away was never permanent, so it may not
  // reach an operation by any route.
  EXPECT_THROW(store.makeCell(at, scratch), std::invalid_argument);
  EXPECT_THROW(
      store.setValue(at, *store.homeCell(), scratch, ValueKind::None, 0),
      std::invalid_argument);
  EXPECT_THROW(store.spliceCellSpan(at, *store.homeCell(), 0, 0, scratch),
               std::invalid_argument);
}

TEST(ArenaManifoldTest, theFoldRefusesAScratchSpanByNumber) {
  Store store;
  const auto at     = store.sliceGenesis(MicroversionId{});
  auto manifold     = store.rebuildManifold(at);
  const auto before = manifold.cellCount();

  xanadu::CompactOpNode node;
  node.kind  = xanadu::OpKind::Structure;
  node.flags = xanadu::structureFlags(xanadu::StructureVerb::MakeCell);
  node.setSpan(
      PrimediaSpan{.scroll = xanadu::scratchScroll, .start = 0, .length = 4});

  // The fold cannot throw, so a refusal is a count and a named reason -- the
  // same mechanism an ephemeral link target gets.
  EXPECT_EQ(manifold.applyStructure(400U, node).error(),
            zigzag::FoldRefusal::ScratchAddress);
  EXPECT_EQ(manifold.refusedOps(), 1U);
  EXPECT_EQ(manifold.cellCount(), before);
}

// -- promotion --------------------------------------------------------------

TEST(ArenaManifoldTest, promoteWritesTheReachableAnswerAndNothingElse) {
  Store store;
  auto at = store.sliceGenesis(MicroversionId{});

  Arena arena;
  const auto answer = arena.m.makeCell("answer");
  const auto tail   = arena.m.makeCell("tail");
  ASSERT_TRUE(arena.m.link(answer, arena.step, DimVector::POS, tail));

  // A failed branch's cells: minted, linked to each other, and not reachable
  // from the answer. Reachability is what makes "promote the answer, not the
  // search" a graph walk rather than bookkeeping.
  const auto deadOne = arena.m.makeCell("dead");
  const auto deadTwo = arena.m.makeCell("also dead");
  ASSERT_TRUE(arena.m.link(deadOne, arena.step, DimVector::POS, deadTwo));

  const auto promoted = zigzag::promote(store, at, arena.m, answer);
  ASSERT_TRUE(promoted.has_value());
  at = promoted->version;

  // answer, tail, and d.step -- the dimension is a cell and comes along
  // because the link names it. The dead pair does not.
  EXPECT_EQ(promoted->cells.size(), 3U);

  const auto manifold   = store.rebuildManifold(at);
  const auto realAnswer = promoted->cells.front();
  EXPECT_EQ(manifold.textOf(realAnswer, store), "answer");
  EXPECT_EQ(manifold.refusedOps(), 0U);

  for (const auto cell : promoted->cells) {
    EXPECT_FALSE(isEphemeral(cell));
    EXPECT_TRUE(manifold.contains(cell));
    // The bytes have a real address now, which is the whole point of the road
    // going through here.
    for (const auto &span : manifold.contentOf(cell)) {
      EXPECT_NE(span.scroll, xanadu::scratchScroll);
    }
  }
}

TEST(ArenaManifoldTest, defaultPromotionDoesNotTraverseTheDimensionRegistry) {
  ArenaManifold arena;
  VortexCore core{arena};
  ASSERT_NE(core.findOrMintDimension("d.unused"), noCell);

  Store store;
  const auto promoted =
      zigzag::promote(store, MicroversionId{}, arena, core.home());
  ASSERT_TRUE(promoted);
  // Home brings its system roles along d.role, which a fold must keep, and
  // the d.role cell that names their links; the d.dims registry rank, with
  // every other dimension on it, stays behind.
  const auto roles = static_cast<std::size_t>(std::ranges::distance(
      zigzag::rankAfter(arena, core.home(), core.dims().role)));
  for (const auto cell : promoted->arena)
    EXPECT_TRUE(cell == core.home() || cell == core.dims().role ||
                arena.linked(cell, core.dims().role, DimVector::NEG))
        << arena.textOf(cell);
  ASSERT_EQ(promoted->cells.size(), 2U + roles);

  const auto folded = store.rebuildManifold(promoted->version);
  ASSERT_TRUE(folded.home());
  EXPECT_EQ(*folded.home(), promoted->cells.front());
  EXPECT_FALSE(folded.dimensionNamed("d.unused", store));
  EXPECT_FALSE(folded.dimensionNamed("d.grab", store));
}

TEST(ArenaManifoldTest,
     wholeSpacePromotionIncludesRegistryAndPreservesGenesisOrder) {
  ArenaManifold arena;
  VortexCore core{arena};
  ASSERT_NE(core.findOrMintDimension("d.unused"), noCell);

  std::vector<std::string> dimensionNames;
  CellRef dimension = core.home();
  while (const auto next =
             arena.linked(dimension, core.dims().dims, DimVector::POS)) {
    dimension = *next;
    dimensionNames.push_back(arena.textOf(dimension));
  }
  ASSERT_FALSE(dimensionNames.empty());

  Store store;
  const std::array roots{core.home(), core.dims().dims};
  zigzag::PromotionBudget budget{};
  budget.wholeSpace   = true;
  const auto promoted = zigzag::promote(store, MicroversionId{}, arena,
                                        core.home(), budget, roots);
  ASSERT_TRUE(promoted);
  ASSERT_GE(promoted->cells.size(), 2U);
  ASSERT_EQ(promoted->arena[0], core.home());
  ASSERT_EQ(promoted->arena[1], core.dims().dims);

  const auto folded = store.rebuildManifold(promoted->version);
  ASSERT_TRUE(folded.home());
  ASSERT_TRUE(folded.dimsDimension());
  EXPECT_EQ(*folded.home(), promoted->cells[0]);
  EXPECT_EQ(*folded.dimsDimension(), promoted->cells[1]);
  EXPECT_EQ(folded.dimensions().size(), dimensionNames.size());
  for (const auto &name : dimensionNames) {
    EXPECT_TRUE(folded.dimensionNamed(name, store)) << name;
  }
  EXPECT_TRUE(folded.dimensionNamed("d.unused", store));
  EXPECT_EQ(folded.refusedOps(), 0U);
}

TEST(ArenaManifoldTest, wholeSpacePromotionStillExcludesLineageContents) {
  ArenaManifold arena;
  VortexCore core{arena};
  const auto lineage     = core.findOrMintDimension("d.lineage");
  const auto lineageOnly = arena.makeCell("lineage-only payload");
  ASSERT_TRUE(arena.link(core.home(), lineage, DimVector::POS, lineageOnly));

  Store store;
  const std::array roots{core.home(), core.dims().dims};
  zigzag::PromotionBudget budget{};
  budget.wholeSpace   = true;
  const auto promoted = zigzag::promote(store, MicroversionId{}, arena,
                                        core.home(), budget, roots);
  ASSERT_TRUE(promoted);
  EXPECT_EQ(
      std::find(promoted->arena.begin(), promoted->arena.end(), lineageOnly),
      promoted->arena.end());

  const auto folded = store.rebuildManifold(promoted->version);
  EXPECT_TRUE(folded.dimensionNamed("d.lineage", store));
  EXPECT_EQ(folded.refusedOps(), 0U);
}

TEST(ArenaManifoldTest, promotionCarriesTheLinksWithBothEndsIntact) {
  Store store;
  auto at = store.sliceGenesis(MicroversionId{});

  Arena arena;
  const auto head = arena.m.makeCell("head");
  const auto next = arena.m.makeCell("next");
  ASSERT_TRUE(arena.m.link(head, arena.step, DimVector::POS, next));

  const auto promoted = zigzag::promote(store, at, arena.m, head);
  ASSERT_TRUE(promoted.has_value());
  const auto manifold = store.rebuildManifold(promoted->version);

  // Which real cell is which is promote()'s discovery order: root first.
  const auto realHead = promoted->cells[0];
  std::vector<CellRef> others(promoted->cells.begin() + 1,
                              promoted->cells.end());

  std::optional<CellRef> found;
  for (const auto dim : others) {
    if (const auto to = manifold.linked(realHead, dim, DimVector::POS);
        to.has_value()) {
      found = to;
    }
  }
  ASSERT_TRUE(found);
  EXPECT_EQ(manifold.textOf(*found, store), "next");
}

TEST(ArenaManifoldTest, aPromotedScalarRegainsTheRenderingTheArenaDeferred) {
  Store store;
  auto at = store.sliceGenesis(MicroversionId{});

  Arena arena;
  const auto number = arena.m.makeScalarCell(std::int64_t{42});
  ASSERT_TRUE(arena.m.contentOf(number).empty());

  const auto promoted = zigzag::promote(store, at, arena.m, number);
  ASSERT_TRUE(promoted.has_value());

  const auto manifold = store.rebuildManifold(promoted->version);
  const auto cell     = promoted->cells.front();

  // §5.5's deferral, paid off: both halves of R6 exist on the persistent side,
  // and neither was carried through the search.
  EXPECT_EQ(manifold.asInt64(cell), 42);
  EXPECT_EQ(manifold.textOf(cell, store), "42");
}

// -- a typed cell's own text (R6: the spelling is the user's) ---------------

/// The spellings a canonical rendering would rewrite. Each infers a kind, and
/// none of them is that kind's shortest round-trip text.
constexpr std::string_view kUserSpellings[] = {"1e3",  "007", "on",   "yes",
                                               "-0.0", "+5",  "1.50", "NaN"};

/// A typed scratch cell, the shape copyCell, VPL copy and mesh import leave:
/// the user's text, and the bits inference reads from it.
CellRef typedTextCell(ArenaManifold &arena, const std::string_view text) {
  const auto inferred = xanadu::inferTextValue(text);
  EXPECT_NE(inferred.kind, ValueKind::None) << text;
  const auto cell = arena.makeCell(text);
  EXPECT_TRUE(arena.setValueBits(cell, inferred.kind, inferred.bits));
  return cell;
}

/// @p cell, persisted, still spells @p text and is what @p text infers to.
void expectKeepsText(const Manifold &manifold, const Store &store,
                     const CellRef cell, const std::string_view text) {
  const auto inferred = xanadu::inferTextValue(text);
  EXPECT_EQ(manifold.textOf(cell, store), text);
  EXPECT_EQ(manifold.valueKindOf(cell), inferred.kind) << text;
  ASSERT_TRUE(manifold.slot(cell)) << text;
  EXPECT_EQ(manifold.slot(cell)->valueBits, inferred.bits) << text;
}

TEST(ArenaManifoldTest, promoteKeepsATypedCellsOwnSpelling) {
  for (const auto text : kUserSpellings) {
    Store store;
    const auto at = store.sliceGenesis(MicroversionId{});
    Arena arena;
    const auto cell = typedTextCell(arena.m, text);

    const auto promoted = zigzag::promote(store, at, arena.m, cell);
    ASSERT_TRUE(promoted.has_value()) << text;
    expectKeepsText(store.rebuildManifold(promoted->version), store,
                    promoted->cells.front(), text);
  }
}

TEST(ArenaManifoldTest, promoteOverlayKeepsATypedCellsOwnSpelling) {
  for (const auto text : kUserSpellings) {
    Store store;
    const auto at = store.sliceGenesis(MicroversionId{});
    ArenaManifold arena;
    const auto cell = typedTextCell(arena, text);

    const auto promoted = zigzag::promoteOverlay(arena, cell, store, at);
    ASSERT_TRUE(promoted.has_value()) << text;
    expectKeepsText(store.rebuildManifold(promoted->version), store,
                    promoted->mapping.at(cell), text);
  }
}

TEST(ArenaManifoldTest, aSecondPromotionStillKeepsTheSpelling) {
  // A checkpoint, a resume over it, and the next checkpoint: the hop that
  // used to render "007" as "7".
  Store store;
  const auto at = store.sliceGenesis(MicroversionId{});
  Arena first;
  const auto cell = typedTextCell(first.m, "007");
  const auto once = zigzag::promote(store, at, first.m, cell);
  ASSERT_TRUE(once.has_value());

  const auto fold = store.rebuildManifold(once->version);
  ArenaManifold resumed{&fold, store};
  const auto copy =
      resumed.makeCell(resumed.contentOf(once->cells.front()).front());
  ASSERT_TRUE(resumed.setValueBits(copy, ValueKind::Int64, 7U));
  const auto twice = zigzag::promote(store, once->version, resumed, copy);
  ASSERT_TRUE(twice.has_value());
  expectKeepsText(store.rebuildManifold(twice->version), store,
                  twice->cells.front(), "007");
}

TEST(ArenaManifoldTest, aTypedQuotationPromotesToTheSameAddress) {
  Store store;
  auto at              = store.sliceGenesis(MicroversionId{});
  at                   = store.makeCell(at, std::string_view{"1e3"});
  const auto source    = store.cellRefOf(at).value();
  const auto base      = store.rebuildManifold(at);
  const auto sourceRun = base.contentOf(source);
  ASSERT_EQ(sourceRun.size(), 1U);
  const auto address = sourceRun.front();

  // A typed copy quoting the store's bytes, as VPL copy and mesh import make.
  Arena arena;
  const auto quote = arena.m.makeCell(address);
  ASSERT_TRUE(arena.m.setValueBits(quote, ValueKind::Double,
                                   xanadu::canonicalDoubleBits(1000.0)));

  const auto promoted = zigzag::promote(store, at, arena.m, quote);
  ASSERT_TRUE(promoted.has_value());
  const auto after = store.rebuildManifold(promoted->version);
  const auto cell  = promoted->cells.front();
  const auto run   = after.contentOf(cell);
  ASSERT_EQ(run.size(), 1U);
  // The transclusion survives: the same bytes, not a fresh rendering of them.
  EXPECT_EQ(run.front(), address);
  EXPECT_EQ(after.asDouble(cell), 1000.0);
}

TEST(ArenaManifoldTest, textThatNoLongerReadsAsTheBitsIsRendered) {
  // Bits restated without the text, as an evaluator writing through a cell
  // does: the text says 1000, the cell holds 7, and only the bits are true.
  for (const bool overlay : {false, true}) {
    Store store;
    const auto at = store.sliceGenesis(MicroversionId{});
    ArenaManifold arena;
    const auto cell = arena.makeCell("1e3");
    ASSERT_TRUE(arena.setValueBits(cell, ValueKind::Int64, 7U));

    std::optional<zigzag::Promoted> promoted;
    if (overlay) {
      promoted = zigzag::promoteOverlay(arena, cell, store, at);
    } else if (auto direct = zigzag::promote(store, at, arena, cell)) {
      promoted = std::move(*direct);
    }
    ASSERT_TRUE(promoted.has_value());
    const auto after = store.rebuildManifold(promoted->version);
    const auto real  = promoted->mapping.at(cell);
    EXPECT_EQ(after.asInt64(real), 7);
    EXPECT_EQ(after.textOf(real, store), "7");
  }
}

TEST(ArenaManifoldTest, aComputedScalarStillRendersCanonicallyFromEitherRoad) {
  for (const bool overlay : {false, true}) {
    Store store;
    const auto at = store.sliceGenesis(MicroversionId{});
    ArenaManifold arena;
    const auto cell = arena.makeScalarCell(1000.0);

    std::optional<zigzag::Promoted> promoted;
    if (overlay) {
      promoted = zigzag::promoteOverlay(arena, cell, store, at);
    } else if (auto direct = zigzag::promote(store, at, arena, cell)) {
      promoted = std::move(*direct);
    }
    ASSERT_TRUE(promoted.has_value());
    const auto after = store.rebuildManifold(promoted->version);
    const auto real  = promoted->mapping.at(cell);
    EXPECT_EQ(after.asDouble(real), 1000.0);
    EXPECT_EQ(after.textOf(real, store), "1000");
  }
}

TEST(ArenaManifoldTest, promotionRefusesAboveItsBudgetAndWritesNothing) {
  Store store;
  const auto at = store.sliceGenesis(MicroversionId{});

  Arena arena;
  const auto root = arena.m.makeCell("root");
  auto previous   = root;
  for (int i = 0; i < 12; i++) {
    const auto fresh = arena.m.makeCell("link in a chain");
    ASSERT_TRUE(arena.m.link(previous, arena.step, DimVector::POS, fresh));
    previous = fresh;
  }

  const auto refused =
      zigzag::promote(store, at, arena.m, root, zigzag::PromotionBudget{4});
  EXPECT_FALSE(refused.has_value());

  // Nothing written: the walk finishes and the budget is checked before the
  // first operation, so a refusal leaves the store where it was.
  const auto manifold = store.rebuildManifold(at);
  EXPECT_EQ(manifold.cellCount(), 2U); // home and d.dims, and no more

  EXPECT_FALSE(zigzag::promote(store, at, arena.m, noCell).has_value());
}

TEST(ArenaManifoldTest,
     wholeSpacePromotionRefusesAboveItsBudgetWithoutWriting) {
  ArenaManifold arena;
  VortexCore core{arena};
  Store store;

  const std::array roots{core.home(), core.dims().dims};
  zigzag::PromotionBudget budget{};
  budget.maxOps     = 2;
  budget.wholeSpace = true;
  EXPECT_FALSE(zigzag::promote(store, MicroversionId{}, arena, core.home(),
                               budget, roots));
  EXPECT_EQ(store.opCount(), 0U);
}

// -- the overlay ------------------------------------------------------------

/// A document with two cells on a dimension, to read through.
struct Document {
  Store store;
  MicroversionId at;
  DimRef dim{noCell};
  CellRef first{noCell};
  CellRef second{noCell};

  Document() {
    at                = store.sliceGenesis(MicroversionId{});
    const auto minted = store.makeDimension(at, "d.step");
    at                = minted.version;
    dim               = minted.dim;
    at                = store.makeCell(at, "first");
    first             = store.cellRefOf(at).value();
    at                = store.makeCell(at, "second");
    second            = store.cellRefOf(at).value();
    at                = store.setLink(at, first, dim, DimVector::POS, second);
  }

  [[nodiscard]] Manifold manifold() const { return store.rebuildManifold(at); }
};

TEST(ArenaManifoldTest,
     baseBackedPrefixRoundTripRestoresShadowsAndRejectsDuplicates) {
  Document doc;
  const auto base = doc.manifold();
  const auto originalFirstLink =
      base.linked(doc.first, doc.dim, DimVector::POS);
  const auto originalSecondLink =
      base.linked(doc.second, doc.dim, DimVector::NEG);
  ArenaManifold source{&base};
  ASSERT_TRUE(source.setValueBits(doc.first, ValueKind::Int64, 41));
  ASSERT_TRUE(source.setValueBits(doc.second, ValueKind::Int64, 73));
  const auto mark     = source.mark();
  const auto exported = source.exportPrefix(mark);
  ASSERT_TRUE(exported.has_value())
      << (exported ? "" : zigzag::toString(exported.error()));
  ASSERT_THAT(exported->shadowOrder,
              testing::ElementsAre(doc.first, doc.second));

  const auto decoded =
      zigzag::decodeArenaPrefix(zigzag::encodeArenaPrefix(*exported));
  ASSERT_TRUE(decoded);

  ArenaManifold hydrated{&base};
  ASSERT_TRUE(hydrated.hydratePrefix(*decoded));
  EXPECT_TRUE(hydrated.holdsOwn(doc.first));
  EXPECT_TRUE(hydrated.holdsOwn(doc.second));
  ASSERT_TRUE(hydrated.slot(doc.first));
  EXPECT_EQ(hydrated.slot(doc.first)->valueKind,
            static_cast<std::uint8_t>(ValueKind::Int64));
  EXPECT_EQ(hydrated.slot(doc.first)->valueBits, 41U);
  ASSERT_TRUE(hydrated.slot(doc.second));
  EXPECT_EQ(hydrated.slot(doc.second)->valueKind,
            static_cast<std::uint8_t>(ValueKind::Int64));
  EXPECT_EQ(hydrated.slot(doc.second)->valueBits, 73U);
  EXPECT_EQ(hydrated.linked(doc.first, doc.dim, DimVector::POS),
            originalFirstLink);
  EXPECT_EQ(hydrated.linked(doc.second, doc.dim, DimVector::NEG),
            originalSecondLink);
  EXPECT_EQ(base.linked(doc.first, doc.dim, DimVector::POS), doc.second);
  EXPECT_EQ(base.linked(doc.second, doc.dim, DimVector::NEG), doc.first);

  ASSERT_TRUE(hydrated.setValueBits(doc.first, ValueKind::Bool, 1));
  ASSERT_TRUE(hydrated.setValueBits(doc.second, ValueKind::Bool, 1));
  EXPECT_TRUE(hydrated.release(decoded->mark));
  EXPECT_EQ(hydrated.slot(doc.first)->valueKind,
            static_cast<std::uint8_t>(ValueKind::Int64));
  EXPECT_EQ(hydrated.slot(doc.first)->valueBits, 41U);
  EXPECT_EQ(hydrated.slot(doc.second)->valueKind,
            static_cast<std::uint8_t>(ValueKind::Int64));
  EXPECT_EQ(hydrated.slot(doc.second)->valueBits, 73U);
  EXPECT_EQ(base.linked(doc.first, doc.dim, DimVector::POS), doc.second);
  EXPECT_EQ(base.linked(doc.second, doc.dim, DimVector::NEG), doc.first);

  auto malformed        = *decoded;
  malformed.shadowOrder = {doc.first, doc.first};
  ArenaManifold destination{&base};
  ASSERT_TRUE(destination.setValueBits(doc.first, ValueKind::Int64, 99));
  const auto originalSlot = *destination.slot(doc.first);
  const std::vector<PrimediaSpan> originalContent{
      destination.contentOf(doc.first).begin(),
      destination.contentOf(doc.first).end()};

  const auto refused = destination.hydratePrefix(malformed);

  ASSERT_FALSE(refused.has_value());
  EXPECT_EQ(refused.error(), zigzag::ArenaRefusal::MalformedPrefix);
  ASSERT_TRUE(destination.slot(doc.first));
  EXPECT_EQ(*destination.slot(doc.first), originalSlot);
  EXPECT_THAT(destination.contentOf(doc.first),
              testing::ElementsAreArray(originalContent));
  EXPECT_EQ(destination.slot(doc.first)->valueKind,
            static_cast<std::uint8_t>(ValueKind::Int64));
  EXPECT_EQ(destination.slot(doc.first)->valueBits, 99U);
  EXPECT_EQ(destination.linked(doc.first, doc.dim, DimVector::POS), doc.second);
  EXPECT_EQ(destination.outstandingMarks(), 0U);
}

TEST(ArenaManifoldTest, oversizedContentRunDoesNotShadowABaseCell) {
  Document doc;
  const auto base = doc.manifold();
  ArenaManifold arena{&base};
  const std::vector<PrimediaSpan> originalContent{
      base.contentOf(doc.first).begin(), base.contentOf(doc.first).end()};
  const auto originalLink = base.linked(doc.first, doc.dim, DimVector::POS);
  const auto mark         = arena.mark();
  std::vector<PrimediaSpan> oversized(65'536);

  const auto refused = arena.setContent(doc.first, oversized);

  ASSERT_FALSE(refused);
  EXPECT_EQ(refused.error(), zigzag::ArenaRefusal::ContentRunTooLong);
  EXPECT_EQ(arena.cellCount(), 0U);
  EXPECT_EQ(arena.shadowCount(), 0U);
  EXPECT_FALSE(arena.holdsOwn(doc.first));
  EXPECT_THAT(arena.contentOf(doc.first),
              testing::ElementsAreArray(originalContent));
  EXPECT_EQ(arena.linked(doc.first, doc.dim, DimVector::POS), originalLink);
  const auto refusedState = arena.mark();
  EXPECT_EQ(refusedState.contentSize, mark.contentSize);
  EXPECT_EQ(refusedState.liveContent, mark.liveContent);
  EXPECT_EQ(refusedState.shadowCount, mark.shadowCount);
  EXPECT_TRUE(arena.discard(refusedState));
  EXPECT_TRUE(arena.discard(mark));
}

TEST(ArenaManifoldTest, anOverlayReadsThroughToTheDocument) {
  Document doc;
  const auto base = doc.manifold();
  ArenaManifold arena{&base};

  // Nothing copied, and every question answered: an evaluation pays for the
  // cells it writes to, not for the ones it walks past.
  EXPECT_EQ(arena.cellCount(), 0U);
  EXPECT_TRUE(arena.contains(doc.first));
  EXPECT_FALSE(arena.holdsOwn(doc.first));
  EXPECT_EQ(arena.linked(doc.first, doc.dim, DimVector::POS), doc.second);
  EXPECT_EQ(arena.linked(doc.second, doc.dim, DimVector::NEG), doc.first);
  EXPECT_EQ(arena.textOf(doc.first, &doc.store), "first");
}

TEST(ArenaManifoldTest, writingAnOverlaidCellShadowsItAndLeavesTheBaseAlone) {
  Document doc;
  const auto base = doc.manifold();
  ArenaManifold arena{&base};

  const auto fresh = arena.makeCell("fresh");
  ASSERT_TRUE(arena.link(doc.first, doc.dim, DimVector::POS, fresh));

  // The arena's answer changed; the document's did not. That is the whole
  // point -- resolution against a clause database must not edit it.
  EXPECT_EQ(arena.linked(doc.first, doc.dim, DimVector::POS), fresh);
  EXPECT_EQ(base.linked(doc.first, doc.dim, DimVector::POS), doc.second);

  // A shadow keeps the base cell's ref as its name: it is the same cell.
  EXPECT_TRUE(arena.holdsOwn(doc.first));
  EXPECT_FALSE(zigzag::isEphemeral(doc.first));
  EXPECT_EQ(arena.textOf(doc.first, &doc.store), "first");

  // And the displaced occupant was shadowed too, since its end of the edge
  // changed -- a base cell nobody named directly.
  EXPECT_TRUE(arena.holdsOwn(doc.second));
  EXPECT_EQ(arena.linked(doc.second, doc.dim, DimVector::NEG), std::nullopt);
  EXPECT_EQ(base.linked(doc.second, doc.dim, DimVector::NEG), doc.first);
}

TEST(ArenaManifoldTest, releasingDropsTheShadowsAFailedBranchTook) {
  Document doc;
  const auto base = doc.manifold();
  ArenaManifold arena{&base};

  const auto mark  = arena.mark();
  const auto fresh = arena.makeCell("fresh");
  ASSERT_TRUE(arena.link(doc.first, doc.dim, DimVector::POS, fresh));
  EXPECT_TRUE(arena.holdsOwn(doc.first));

  EXPECT_TRUE(arena.release(mark));

  // Dropping the shadow *is* the undo for an overlaid cell: the unmodified
  // state was never moved out of the base, so nothing had to be saved to
  // restore it.
  EXPECT_FALSE(arena.holdsOwn(doc.first));
  EXPECT_EQ(arena.cellCount(), 0U);
  EXPECT_EQ(arena.linked(doc.first, doc.dim, DimVector::POS), doc.second);
}

TEST(ArenaManifoldTest, aShadowedCellIsStillTrailedWhenItIsOlderThanTheMark) {
  Document doc;
  const auto base = doc.manifold();
  ArenaManifold arena{&base};

  // Shadowed before the mark, so the truncation cannot undo the next write and
  // the conditional trail has to.
  const auto early = arena.makeCell("early");
  ASSERT_TRUE(arena.link(doc.first, doc.dim, DimVector::POS, early));

  const auto mark = arena.mark();
  const auto late = arena.makeCell("late");
  ASSERT_TRUE(arena.link(doc.first, doc.dim, DimVector::POS, late));
  EXPECT_GT(arena.trailSize(), 0U);

  EXPECT_TRUE(arena.release(mark));
  EXPECT_EQ(arena.linked(doc.first, doc.dim, DimVector::POS), early);
}

TEST(ArenaManifoldTest, promotingAnOverlayMintsOnlyWhatTheEvaluationInvented) {
  Document doc;
  const auto base = doc.manifold();
  ArenaManifold arena{&base};

  const auto answer = arena.makeCell("answer");
  ASSERT_TRUE(arena.link(doc.first, doc.dim, DimVector::POS, answer));

  const auto before   = base.cellCount();
  const auto promoted = zigzag::promote(doc.store, doc.at, arena, doc.first);
  ASSERT_TRUE(promoted.has_value());

  const auto after = doc.store.rebuildManifold(promoted->version);
  // One new cell -- the answer. d.step, first and second were already named.
  EXPECT_EQ(after.cellCount(), before + 1);
  EXPECT_EQ(after.linked(doc.first, doc.dim, DimVector::POS),
            promoted->cells.front());
  EXPECT_EQ(after.textOf(promoted->cells.front(), doc.store), "answer");
  EXPECT_EQ(after.refusedOps(), 0U);
}

// -- durable edge clears (delta-completeness §4.1) ----------------------------
//
// promote() commits only additive setLink deltas by default; a caller that opts
// a shadowed persistent cell into ShadowCommit::Clears also gets its dropped
// edges emitted as setLink(..., std::nullopt). These pin that boundary.

/// A document with two disjoint pos links on one dimension.
struct TwoLinkDocument {
  Store store;
  MicroversionId at;
  DimRef dim{noCell};
  CellRef a{noCell};
  CellRef b{noCell};
  CellRef c{noCell};
  CellRef d{noCell};

  TwoLinkDocument() {
    at                = store.sliceGenesis(MicroversionId{});
    const auto minted = store.makeDimension(at, "d.step");
    at                = minted.version;
    dim               = minted.dim;
    at                = store.makeCell(at, "a");
    a                 = store.cellRefOf(at).value();
    at                = store.makeCell(at, "b");
    b                 = store.cellRefOf(at).value();
    at                = store.makeCell(at, "c");
    c                 = store.cellRefOf(at).value();
    at                = store.makeCell(at, "d");
    d                 = store.cellRefOf(at).value();
    at                = store.setLink(at, a, dim, DimVector::POS, b);
    at                = store.setLink(at, c, dim, DimVector::POS, d);
  }

  [[nodiscard]] Manifold manifold() const { return store.rebuildManifold(at); }
};

TEST(ArenaManifoldTest, promotingAnOverlayCommitsADroppedEdge) {
  Document doc;
  const auto base = doc.manifold();
  ArenaManifold arena{&base};
  // Shadow first and clear its pos edge: first ->dim-> second is gone locally.
  ASSERT_TRUE(arena.unlink(doc.first, doc.dim, DimVector::POS));
  ASSERT_EQ(arena.linked(doc.first, doc.dim, DimVector::POS), std::nullopt);

  zigzag::PromotionBudget budget{};
  const auto predicate  = zigzag::commitStateSide(0); // every persistent shadow
  budget.commitShadowed = predicate;                  // reads "> 0" -> Clears

  const auto promoted =
      zigzag::promote(doc.store, doc.at, arena, doc.first, budget);
  ASSERT_TRUE(promoted.has_value());

  const auto after = doc.store.rebuildManifold(promoted->version);
  // The clear committed durably, and the fold repaired second's backlink.
  EXPECT_EQ(after.linked(doc.first, doc.dim, DimVector::POS), std::nullopt);
  EXPECT_EQ(after.linked(doc.second, doc.dim, DimVector::NEG), std::nullopt);
  EXPECT_EQ(after.refusedOps(), 0U);
}

TEST(ArenaManifoldTest, commitShadowedNulloptKeepsAdditiveOnly) {
  Document doc;
  const auto base = doc.manifold();
  ArenaManifold arena{&base};
  ASSERT_TRUE(arena.unlink(doc.first, doc.dim, DimVector::POS));

  // No commitShadowed: the legacy additive path leaves the base edge alone.
  const auto promoted = zigzag::promote(doc.store, doc.at, arena, doc.first);
  ASSERT_TRUE(promoted.has_value());

  const auto after = doc.store.rebuildManifold(promoted->version);
  EXPECT_EQ(after.linked(doc.first, doc.dim, DimVector::POS), doc.second);
  EXPECT_EQ(after.refusedOps(), 0U);
}

TEST(ArenaManifoldTest, predicateSelectivityCommitsOnlyTheAdmittedShadow) {
  TwoLinkDocument doc;
  const auto base = doc.manifold();
  ArenaManifold arena{&base};
  ASSERT_TRUE(arena.unlink(doc.a, doc.dim, DimVector::POS));
  ASSERT_TRUE(arena.unlink(doc.c, doc.dim, DimVector::POS));

  // Both a and c carry dropped edges; the predicate admits only a.
  zigzag::PromotionBudget budget{};
  const auto predicate = [admit = doc.a](const CellRef c) {
    return c == admit ? zigzag::ShadowCommit::Clears
                      : zigzag::ShadowCommit::Additive;
  };
  budget.commitShadowed = predicate;
  // Root at a; pull c in via extraRoots so both shadows are in scope.
  const std::array extras{doc.c};
  const auto promoted =
      zigzag::promote(doc.store, doc.at, arena, doc.a, budget, extras);
  ASSERT_TRUE(promoted.has_value());

  const auto after = doc.store.rebuildManifold(promoted->version);
  EXPECT_EQ(after.linked(doc.a, doc.dim, DimVector::POS), std::nullopt);
  EXPECT_EQ(after.linked(doc.c, doc.dim, DimVector::POS), doc.d);
  EXPECT_EQ(after.refusedOps(), 0U);
}

TEST(ArenaManifoldTest, suppressEmitsNothingNotEvenAdds) {
  Document doc;
  const auto base = doc.manifold();
  ArenaManifold arena{&base};
  // Re-point first onto a fresh cell -- an add/repoint, not a clear. Suppress
  // must suppress that too, not only clears.
  const auto fresh = arena.makeCell("fresh");
  ASSERT_TRUE(arena.link(doc.first, doc.dim, DimVector::POS, fresh));

  zigzag::PromotionBudget budget{};
  const auto predicate = [](const CellRef) {
    return zigzag::ShadowCommit::Suppress;
  };
  budget.commitShadowed = predicate;

  const auto promoted =
      zigzag::promote(doc.store, doc.at, arena, doc.first, budget);
  ASSERT_TRUE(promoted.has_value());

  const auto after = doc.store.rebuildManifold(promoted->version);
  // first's repoint never committed: the base edge is still to second.
  EXPECT_EQ(after.linked(doc.first, doc.dim, DimVector::POS), doc.second);
  EXPECT_EQ(after.refusedOps(), 0U);
}

TEST(ArenaManifoldTest, externRefQuoteOccurrencesKeepLocalLinksAndRollback) {
  Document doc;
  const auto base = doc.manifold();
  ArenaManifold arena{&base, &doc.store};
  const auto space = arena.attach(
      Space{.manifold = &base, .store = &doc.store, .label = "quoted"});
  const auto dim = arena.ensureDimension("d.step");
  arena.bindDimension(dim, space, doc.dim);
  const auto proxy       = arena.proxyFor(space, doc.first);
  const auto proxyTarget = arena.proxyFor(space, doc.second);
  ASSERT_EQ(arena.linked(proxy, dim, DimVector::POS), proxyTarget);

  const auto occurrence  = arena.quoteOccurrence(1, proxy);
  const auto foreignBits = (static_cast<std::uint64_t>(space) << 32) |
                           static_cast<std::uint32_t>(doc.first);
  ASSERT_EQ(arena.valueKindOf(occurrence), ValueKind::None);
  EXPECT_FALSE(arena.linked(occurrence, dim, DimVector::POS));
  EXPECT_FALSE(arena.linked(occurrence, dim, DimVector::NEG));

  const auto localPos = arena.makeCell("quote local POS");
  const auto localNeg = arena.makeCell("quote local NEG");
  ASSERT_TRUE(arena.link(occurrence, dim, DimVector::POS, localPos));
  ASSERT_TRUE(arena.link(localNeg, dim, DimVector::POS, occurrence));
  EXPECT_EQ(arena.linked(occurrence, dim, DimVector::POS), localPos);
  EXPECT_EQ(arena.linked(occurrence, dim, DimVector::NEG), localNeg);
  EXPECT_EQ(arena.linked(localPos, dim, DimVector::NEG), occurrence);
  EXPECT_EQ(arena.linked(localNeg, dim, DimVector::POS), occurrence);

  ASSERT_TRUE(
      arena.setValueBits(occurrence, ValueKind::ExternRef, foreignBits));
  EXPECT_EQ(arena.linked(occurrence, dim, DimVector::POS), localPos);
  EXPECT_EQ(arena.linked(occurrence, dim, DimVector::NEG), localNeg);

  const auto mark         = arena.mark();
  const auto temporaryPos = arena.makeCell("temporary quote POS");
  const auto temporaryNeg = arena.makeCell("temporary quote NEG");
  ASSERT_TRUE(arena.link(occurrence, dim, DimVector::POS, temporaryPos));
  ASSERT_TRUE(arena.link(temporaryNeg, dim, DimVector::POS, occurrence));
  ASSERT_TRUE(arena.setValueBits(occurrence, ValueKind::Int64, 9));
  EXPECT_EQ(arena.linked(occurrence, dim, DimVector::POS), temporaryPos);
  EXPECT_EQ(arena.linked(occurrence, dim, DimVector::NEG), temporaryNeg);
  ASSERT_TRUE(
      arena.setValueBits(occurrence, ValueKind::ExternRef, foreignBits));
  EXPECT_EQ(arena.linked(occurrence, dim, DimVector::POS), temporaryPos);
  EXPECT_EQ(arena.linked(occurrence, dim, DimVector::NEG), temporaryNeg);
  EXPECT_TRUE(arena.release(mark));
  // An occurrence reads its value through its canonical proxy, so its kind
  // is the quoted cell's whatever it holds locally; the edges are its own.
  EXPECT_EQ(arena.valueKindOf(occurrence), arena.valueKindOf(proxy));
  EXPECT_EQ(arena.linked(occurrence, dim, DimVector::POS), localPos);
  EXPECT_EQ(arena.linked(occurrence, dim, DimVector::NEG), localNeg);
  EXPECT_FALSE(arena.contains(temporaryPos));
  EXPECT_FALSE(arena.contains(temporaryNeg));

  // A canonical proxy's locally shadowed edge wins while present; releasing
  // the branch restores foreign delegation through its original POS edge.
  const auto proxyMark    = arena.mark();
  const auto shadowTarget = arena.makeCell("proxy local target");
  ASSERT_TRUE(arena.link(proxy, dim, DimVector::POS, shadowTarget));
  EXPECT_EQ(arena.linked(proxy, dim, DimVector::POS), shadowTarget);
  EXPECT_EQ(arena.linked(shadowTarget, dim, DimVector::NEG), proxy);
  EXPECT_TRUE(arena.release(proxyMark));
  EXPECT_FALSE(arena.contains(shadowTarget));
  EXPECT_EQ(arena.linked(proxy, dim, DimVector::POS), proxyTarget);

  // A persistent base cell can be shadowed with ExternRef too. It stays on
  // the local/base-cell edge path rather than proxy resolution.
  ASSERT_TRUE(arena.setValueBits(doc.first, ValueKind::ExternRef, foreignBits));
  EXPECT_EQ(arena.linked(doc.first, doc.dim, DimVector::POS), doc.second);
  EXPECT_FALSE(arena.linked(doc.first, doc.dim, DimVector::NEG));
}

TEST(ArenaManifoldTest, netIdenticalShadowEmitsNothing) {
  Document doc;
  const auto base = doc.manifold();
  ArenaManifold arena{&base};
  // Shadow first but leave it pointing at second -- a copied-but-identical
  // shadow must emit no ops at all.
  ASSERT_TRUE(arena.link(doc.first, doc.dim, DimVector::POS, doc.second));

  zigzag::PromotionBudget budget{};
  const auto predicate  = zigzag::commitStateSide(0);
  budget.commitShadowed = predicate;

  const auto promoted =
      zigzag::promote(doc.store, doc.at, arena, doc.first, budget);
  ASSERT_TRUE(promoted.has_value());
  // Nothing emitted: the version is the parent unchanged.
  EXPECT_EQ(promoted->version, doc.at);
}

TEST(ArenaManifoldTest, crossStoreBaseIsRefusedWhenCommitting) {
  Document doc; // doc.store owns the base manifold
  Store dest;   // a different destination store
  const auto base = doc.manifold();
  ArenaManifold arena{&base};
  ASSERT_TRUE(arena.unlink(doc.first, doc.dim, DimVector::POS));

  zigzag::PromotionBudget budget{};
  const auto predicate  = zigzag::commitStateSide(0);
  budget.commitShadowed = predicate;
  const auto destAt     = dest.sliceGenesis(MicroversionId{});
  // base()->store() == &doc.store != &dest: a planning-time refusal.
  EXPECT_FALSE(
      zigzag::promote(dest, destAt, arena, doc.first, budget).has_value());
}

TEST(ArenaManifoldTest, promotingAnOverlayDoesNotDoubleEmitARepoint) {
  Document doc;
  const auto base = doc.manifold();
  ArenaManifold arena{&base};
  // Re-point first onto an unoccupied fresh target. (An occupied one would
  // trigger the designed-for redundant displaced-occupant clear, M5.)
  const auto fresh = arena.makeCell("fresh");
  ASSERT_TRUE(arena.link(doc.first, doc.dim, DimVector::POS, fresh));

  zigzag::PromotionBudget budget{};
  const auto predicate  = zigzag::commitStateSide(0);
  budget.commitShadowed = predicate;

  const auto promoted =
      zigzag::promote(doc.store, doc.at, arena, doc.first, budget);
  ASSERT_TRUE(promoted.has_value());

  const auto after = doc.store.rebuildManifold(promoted->version);
  // The repoint committed cleanly: first ->dim-> fresh, second detached.
  EXPECT_EQ(after.linked(doc.first, doc.dim, DimVector::POS),
            promoted->cells.front());
  EXPECT_EQ(after.linked(doc.second, doc.dim, DimVector::NEG), std::nullopt);
  EXPECT_EQ(after.textOf(promoted->cells.front(), doc.store), "fresh");
  EXPECT_EQ(after.refusedOps(), 0U);
}

// -- space attaches under a mark ---------------------------------------------

TEST(ArenaManifoldTest, releaseDetachesSpacesAttachedAfterTheMark) {
  ArenaManifold arena;
  const auto mark  = arena.mark();
  const auto space = arena.attach(Space{.label = "pinned"});
  const auto proxy = arena.proxyFor(space, 42);
  ASSERT_EQ(arena.spaceCount(), 1U);
  ASSERT_TRUE(arena.foreignOf(proxy));

  EXPECT_TRUE(arena.release(mark));

  EXPECT_EQ(arena.spaceCount(), 0U);
  EXPECT_FALSE(arena.spaceAt(space));
  EXPECT_FALSE(arena.findExistingProxy(space, 42));
  EXPECT_FALSE(arena.foreignOf(proxy));
  EXPECT_FALSE(arena.contains(proxy));
  EXPECT_FALSE(arena.storeRefsDimension(space));
  // The id is free again and the arena attaches as if nothing had happened.
  EXPECT_EQ(arena.attach(Space{.label = "again"}), space);
  EXPECT_EQ(arena.spaceCount(), 1U);
}

TEST(ArenaManifoldTest, releaseKeepsSpacesAttachedBeforeTheMark) {
  ArenaManifold arena;
  const auto kept      = arena.attach(Space{.label = "kept"});
  const auto keptProxy = arena.proxyFor(kept, 7);
  const auto mark      = arena.mark();
  const auto dropped   = arena.attach(Space{.label = "dropped"});
  (void)arena.proxyFor(dropped, 9);
  (void)arena.proxyFor(kept, 8);

  EXPECT_TRUE(arena.release(mark));

  EXPECT_EQ(arena.spaceCount(), 1U);
  EXPECT_TRUE(arena.spaceAt(kept));
  EXPECT_EQ(arena.findExistingProxy(kept, 7), keptProxy);
  EXPECT_FALSE(arena.findExistingProxy(kept, 8));
  EXPECT_TRUE(arena.storeRefsDimension(kept));
}

TEST(ArenaManifoldTest, nestedMarksEachTruncateToTheirOwnSpaceCount) {
  ArenaManifold arena;
  (void)arena.attach(Space{.label = "a"});
  const auto outer = arena.mark();
  (void)arena.attach(Space{.label = "b"});
  const auto inner = arena.mark();
  (void)arena.attach(Space{.label = "c"});
  ASSERT_EQ(arena.spaceCount(), 3U);

  EXPECT_TRUE(arena.release(inner));
  EXPECT_EQ(arena.spaceCount(), 2U);
  EXPECT_TRUE(arena.release(outer));
  EXPECT_EQ(arena.spaceCount(), 1U);
  EXPECT_EQ(arena.spaceAt(1)->label, "a");
  EXPECT_EQ(arena.outstandingMarks(), 0U);
}

TEST(ArenaManifoldTest, discardKeepsTheAttachesLikeItKeepsTheCells) {
  ArenaManifold arena;
  const auto mark  = arena.mark();
  const auto space = arena.attach(Space{.label = "cut"});
  const auto proxy = arena.proxyFor(space, 5);

  EXPECT_TRUE(arena.discard(mark));

  EXPECT_EQ(arena.spaceCount(), 1U);
  EXPECT_EQ(arena.findExistingProxy(space, 5), proxy);
  EXPECT_TRUE(arena.contains(proxy));
}

TEST(ArenaManifoldTest, aDiscardedInnerMarkLeavesItsAttachesToTheOuterRelease) {
  ArenaManifold arena;
  const auto outer = arena.mark();
  const auto inner = arena.mark();
  (void)arena.attach(Space{.label = "inner"});
  EXPECT_TRUE(arena.discard(inner));
  ASSERT_EQ(arena.spaceCount(), 1U);
  EXPECT_TRUE(arena.release(outer));
  EXPECT_EQ(arena.spaceCount(), 0U);
}

TEST(ArenaManifoldTest, compactIsStillRefusedWhileAMarkIsOutstanding) {
  ArenaManifold arena;
  const auto mark = arena.mark();
  (void)arena.attach(Space{.label = "pinned"});
  const auto refused = arena.compact();
  ASSERT_FALSE(refused);
  EXPECT_EQ(refused.error(), zigzag::ArenaRefusal::MarksOutstanding);
  EXPECT_TRUE(arena.release(mark));
  EXPECT_TRUE(arena.compact());
}

TEST(ArenaManifoldTest, releaseUnbindsDimensionsOfADetachedSpace) {
  ArenaManifold arena;
  const auto kept     = arena.attach(Space{.label = "kept"});
  const auto sharedAs = arena.ensureDimension("d.shared");
  arena.bindDimension(sharedAs, kept, 11);
  const auto mark    = arena.mark();
  const auto dropped = arena.attach(Space{.label = "dropped"});
  arena.bindDimension(sharedAs, dropped, 12);
  const auto only = arena.ensureDimension("d.only-dropped");
  arena.bindDimension(only, dropped, 13);

  EXPECT_TRUE(arena.release(mark));

  EXPECT_EQ(arena.arenaDimFor(kept, 11), std::optional<DimRef>{sharedAs});
  EXPECT_FALSE(arena.arenaDimFor(std::nullopt, 12));
  EXPECT_FALSE(arena.arenaDimFor(std::nullopt, 13));
}

TEST(ArenaManifoldTest, releaseHandsBackTheBaseAndStoreAnAttachAdopted) {
  Document doc;
  const auto base = doc.manifold();
  ArenaManifold arena;
  ASSERT_EQ(arena.base(), nullptr);
  const auto mark = arena.mark();
  (void)arena.attach(Space{.manifold = &base, .store = &doc.store});
  ASSERT_EQ(arena.base(), &base);

  EXPECT_TRUE(arena.release(mark));

  EXPECT_EQ(arena.base(), nullptr);
  EXPECT_EQ(arena.store(), nullptr);
}

TEST(ArenaManifoldTest, releaseKeepsABaseTheArenaWasBuiltOver) {
  Document doc;
  const auto base = doc.manifold();
  ArenaManifold arena{&base, &doc.store};
  const auto mark = arena.mark();
  (void)arena.attach(Space{.manifold = &base, .store = &doc.store});

  EXPECT_TRUE(arena.release(mark));

  EXPECT_EQ(arena.spaceCount(), 0U);
  EXPECT_EQ(arena.base(), &base);
  EXPECT_EQ(arena.store(), &doc.store);
}

TEST(ArenaManifoldTest, releaseLeavesNothingDanglingToADetachedSpacesProxy) {
  ArenaManifold arena;
  const auto dim    = arena.ensureDimension("d.link");
  const auto anchor = arena.makeCell("older than the mark");
  const auto cells  = arena.cellCount();
  const auto mark   = arena.mark();
  const auto space  = arena.attach(Space{.label = "pinned"});
  const auto proxy  = arena.proxyFor(space, 11);
  const auto young  = arena.makeCell("younger");
  zigzag::expectWritten(arena.link(young, dim, DimVector::POS, proxy));
  zigzag::expectWritten(arena.link(anchor, dim, DimVector::POS, proxy));

  EXPECT_TRUE(arena.release(mark));

  EXPECT_EQ(arena.cellCount(), cells);
  EXPECT_FALSE(arena.contains(young));
  EXPECT_FALSE(arena.contains(proxy));
  EXPECT_FALSE(arena.linked(anchor, dim, DimVector::POS));
  EXPECT_EQ(arena.spaceCount(), 0U);
  // The arena is whole: the same work done again lands on the same ids.
  const auto again = arena.attach(Space{.label = "pinned"});
  EXPECT_EQ(again, space);
  EXPECT_EQ(arena.proxyFor(again, 11), proxy);
}

TEST(ArenaManifoldTest, marksReleasedOutOfOrderAreRefusedAndKeepTheSpaces) {
  ArenaManifold arena;
  const auto outer = arena.mark();
  (void)arena.attach(Space{.label = "a"});
  const auto inner = arena.mark();
  (void)arena.attach(Space{.label = "b"});
  // Releasing the outer mark under a live inner one is refused by name; it
  // used to detach every space and leave the inner mark naming a state that
  // was gone.
  EXPECT_FALSE(arena.release(outer));
  EXPECT_EQ(arena.spaceCount(), 2U);
  EXPECT_TRUE(arena.release(inner));
  EXPECT_EQ(arena.spaceCount(), 1U);
  EXPECT_TRUE(arena.release(outer));
  EXPECT_EQ(arena.spaceCount(), 0U);
  EXPECT_EQ(arena.outstandingMarks(), 0U);
}

TEST(ArenaManifoldTest, aPrefixRefusesAMarkNamingMoreSpacesThanAreAttached) {
  ArenaManifold arena;
  auto stale         = arena.mark();
  stale.spaceCount   = 3;
  const auto refused = arena.exportPrefix(stale);
  ASSERT_FALSE(refused);
  EXPECT_EQ(refused.error(), zigzag::ArenaRefusal::MalformedPrefix);
}

TEST(ArenaManifoldTest, aHydratedPrefixRefusesAMarkNamingSpaces) {
  ArenaManifold source;
  auto snapshot = source.exportPrefix(source.mark());
  ASSERT_TRUE(snapshot);
  snapshot->mark.spaceCount = 1;
  ArenaManifold target;
  const auto refused = target.hydratePrefix(*snapshot);
  ASSERT_FALSE(refused);
  EXPECT_EQ(refused.error(), zigzag::ArenaRefusal::UnsupportedPrefixState);
}

TEST(ArenaManifoldTest, promoteStillWorksAfterAReleaseDetachedASpace) {
  Document doc;
  const auto base = doc.manifold();
  ArenaManifold arena{&base};
  const auto mark  = arena.mark();
  const auto space = arena.attach(Space{.label = "pinned"});
  (void)arena.proxyFor(space, 3);
  EXPECT_TRUE(arena.release(mark));
  ASSERT_EQ(arena.spaceCount(), 0U);

  const auto fresh = arena.makeCell("fresh");
  ASSERT_TRUE(arena.link(doc.first, doc.dim, DimVector::POS, fresh));
  zigzag::PromotionBudget budget{};
  const auto predicate  = zigzag::commitStateSide(0);
  budget.commitShadowed = predicate;
  const auto promoted =
      zigzag::promote(doc.store, doc.at, arena, doc.first, budget);
  ASSERT_TRUE(promoted.has_value());
  const auto after = doc.store.rebuildManifold(promoted->version);
  EXPECT_EQ(after.textOf(promoted->cells.front(), doc.store), "fresh");
}

} // namespace
