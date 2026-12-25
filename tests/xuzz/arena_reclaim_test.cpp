/**
 * @file arena_reclaim_test.cpp
 * @brief ArenaManifold::reclaim (RECLAIM R-C): the cells nothing reaches are
 *        dropped, the survivors close the gap, and what a witness recorded
 *        before the swap fails by name afterwards.
 */
#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "common/xanadu/store.hpp"
#include "common/xanadu/user_permascroll.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"

namespace {

using zigzag::ArenaManifold;
using zigzag::CellRef;
using zigzag::DimRef;
using zigzag::DimVector;

const auto namedByNothing = [](CellRef,
                               gleditor::cpp26::function_ref<void(CellRef)>) {};
const auto anyMayMove     = [](CellRef) { return true; };

/// What a reader sees from @p root, independent of any cell number: cells in
/// discovery order with their text, value kind and the discovery index each
/// link on @p dims reaches. A collection must leave it unchanged.
std::string signature(const ArenaManifold &arena, const CellRef root,
                      const std::vector<DimRef> &dims) {
  std::unordered_map<CellRef, std::size_t> id{{root, 0}};
  std::vector<CellRef> order{root};
  for (std::size_t i = 0; i < order.size(); ++i)
    for (const auto dim : dims)
      for (const auto dir : {DimVector::POS, DimVector::NEG})
        if (const auto next = arena.linked(order[i], dim, dir);
            next && id.emplace(*next, order.size()).second)
          order.push_back(*next);
  std::string out;
  for (const auto cell : order) {
    out += arena.textOf(cell) + '#' +
           std::to_string(static_cast<int>(arena.valueKindOf(cell)));
    // The scalar's canonical bits are not its text, and a swap that lost them
    // would still read the same.
    if (const auto slot = arena.cells()[cell & ~zigzag::ephemeralBit];
        slot.valueBits != 0)
      out += '=' + std::to_string(slot.valueBits);
    for (const auto dim : dims)
      for (const auto dir : {DimVector::POS, DimVector::NEG}) {
        const auto next = arena.linked(cell, dim, dir);
        out += '|' + (next ? std::to_string(id.at(*next)) : std::string{"-"});
      }
    out += '\n';
  }
  return out;
}

struct ArenaReclaimTest : testing::Test {
  ArenaManifold arena;
  DimRef rank{arena.ensureDimension("d.rank")};
  DimRef side{arena.ensureDimension("d.side")};
};

TEST_F(ArenaReclaimTest, DeadCellsAreDroppedAndSurvivorsCloseTheGap) {
  const auto root = arena.makeCell("root");
  const auto dead = arena.makeCell("dead");
  ASSERT_TRUE(arena.link(dead, rank, DimVector::POS, arena.makeCell("dead2")));
  const auto kept = arena.makeCell("kept");
  ASSERT_TRUE(arena.link(root, rank, DimVector::POS, kept));
  const auto before = arena.cellCount();
  const auto epoch  = arena.epochOfCell(kept);

  const auto done =
      arena.reclaim(0, std::vector{root}, namedByNothing, anyMayMove);
  ASSERT_TRUE(done.has_value());
  EXPECT_EQ(done->cellsBefore, before);
  EXPECT_EQ(done->cellsAfter, before - 2);
  EXPECT_EQ(arena.cellCount(), before - 2);
  EXPECT_EQ(arena.textOf(root), "root");
  const auto moved = done->moved.at(kept);
  EXPECT_EQ(arena.textOf(moved), "kept");
  EXPECT_EQ(arena.linked(root, rank, DimVector::POS), moved);
  EXPECT_EQ(arena.linked(moved, rank, DimVector::NEG), root);
  // The number the dead cell held is not a cell, or is a later one, and the
  // survivor is a cell of a later epoch than its old number recorded.
  EXPECT_NE(arena.epochOfCell(moved), epoch);
  EXPECT_EQ(arena.deadLinks(), 0u);
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST_F(ArenaReclaimTest, TextThatNoLimitCountsStaysSo) {
  const auto root  = arena.makeCell("root");
  const auto dead  = arena.makeCell("dead text");
  const auto start = arena.scratchEnd();
  const auto code  = arena.makeCell("code");
  (void)arena.makeCell("dead code");
  arena.exemptScratch(start);
  const auto last = arena.makeCell("last");
  ASSERT_TRUE(arena.link(root, rank, DimVector::POS, code));
  ASSERT_TRUE(arena.link(code, rank, DimVector::POS, last));
  const auto counted = arena.scratchBytes();
  const auto done =
      arena.reclaim(0, std::vector{root}, namedByNothing, anyMayMove);
  ASSERT_TRUE(done.has_value());
  EXPECT_FALSE(done->moved.contains(dead));
  EXPECT_EQ(arena.textOf(done->moved.at(code)), "code");
  EXPECT_EQ(arena.textOf(done->moved.at(last)), "last");
  EXPECT_EQ(arena.scratchEnd() - arena.scratchBytes(), 4u);
  EXPECT_EQ(arena.scratchBytes(), counted - 9);
}

TEST_F(ArenaReclaimTest, CellsBelowTheFirstChangeKeepTheirEpoch) {
  const auto early = arena.makeCell("early");
  const auto root  = arena.makeCell("root");
  const auto epoch = arena.epochOfCell(early);
  (void)arena.makeCell("dead");
  const auto done =
      arena.reclaim(0, std::vector{early, root}, namedByNothing, anyMayMove);
  ASSERT_TRUE(done.has_value());
  EXPECT_TRUE(done->moved.empty());
  EXPECT_EQ(arena.epochOfCell(early), epoch);
  EXPECT_EQ(arena.cellCount(), done->cellsAfter);
}

TEST_F(ArenaReclaimTest, TheReachableGraphReadsTheSameAfterTheSwap) {
  // A forest of ranks on two dimensions with most of it unreachable, so the
  // swap moves nearly everything that survives.
  const auto root = arena.makeCell("r");
  std::vector<CellRef> live{root};
  for (int i = 0; i < 300; ++i) {
    const auto cell = arena.makeCell("c" + std::to_string(i));
    if (i % 3 == 0) {
      ASSERT_TRUE(
          arena.link(live.back(), i % 2 ? rank : side, DimVector::POS, cell));
      live.push_back(cell);
    }
  }
  (void)arena.makeScalarCell(std::int64_t{42});
  const auto scalar = arena.makeScalarCell(std::int64_t{7});
  ASSERT_TRUE(arena.link(root, rank, DimVector::NEG, scalar));
  const std::vector<DimRef> dims{rank, side};
  const auto before = signature(arena, root, dims);
  const auto cells  = arena.cellCount();

  const auto done =
      arena.reclaim(0, std::vector{root}, namedByNothing, anyMayMove);
  ASSERT_TRUE(done.has_value());
  EXPECT_EQ(signature(arena, root, dims), before);
  EXPECT_LT(arena.cellCount(), cells);
  // Exactly the reachable cells survive, plus the dimension cells.
  EXPECT_EQ(arena.cellCount(), 2 + live.size() + 1);
}

TEST_F(ArenaReclaimTest, AReferenceTheCallerNamesKeepsItsCellAlive) {
  const auto root  = arena.makeCell("root");
  const auto boxed = arena.makeCell("boxed");
  (void)arena.makeCell("dead");
  const auto done = arena.reclaim(
      0, std::vector{root},
      [&](CellRef cell, gleditor::cpp26::function_ref<void(CellRef)> reach) {
        if (cell == root) reach(boxed);
      },
      anyMayMove);
  ASSERT_TRUE(done.has_value());
  EXPECT_EQ(arena.textOf(done->moved.empty() ? boxed : done->moved.at(boxed)),
            "boxed");
  EXPECT_EQ(done->cellsAfter, 4u);
}

TEST_F(ArenaReclaimTest, AMarkOutstandingRefusesAndChangesNothing) {
  const auto root = arena.makeCell("root");
  (void)arena.makeCell("dead");
  const auto mark   = arena.mark();
  const auto before = arena.cellCount();
  const auto done =
      arena.reclaim(0, std::vector{root}, namedByNothing, anyMayMove);
  ASSERT_FALSE(done.has_value());
  EXPECT_EQ(done.error().reason, zigzag::ReclaimRefusal::MarksOutstanding);
  EXPECT_EQ(arena.cellCount(), before);
  ASSERT_TRUE(arena.release(mark).has_value());
  EXPECT_TRUE(arena.reclaim(0, std::vector{root}, namedByNothing, anyMayMove)
                  .has_value());
}

TEST_F(ArenaReclaimTest, AnOlderCellLinkingIntoTheTailRefuses) {
  const auto older = arena.makeCell("older");
  const auto floor = static_cast<std::uint32_t>(arena.cellCount());
  const auto tail  = arena.makeCell("tail");
  (void)arena.makeCell("dead");
  ASSERT_TRUE(arena.link(older, rank, DimVector::POS, tail));
  const auto before = arena.cellCount();
  const auto done =
      arena.reclaim(floor, std::vector{tail}, namedByNothing, anyMayMove);
  ASSERT_FALSE(done.has_value());
  EXPECT_EQ(done.error().reason, zigzag::ReclaimRefusal::LinkedFromOlderCell);
  EXPECT_EQ(done.error().cell, tail);
  EXPECT_EQ(arena.cellCount(), before);
}

// PR-21: a caller that owns every holder below the floor takes the older
// cell's link as a root; the link survives and is renamed with its target.
TEST_F(ArenaReclaimTest, OwnedOlderLinksMakeTheirTargetsRoots) {
  const auto older = arena.makeCell("older");
  const auto floor = static_cast<std::uint32_t>(arena.cellCount());
  (void)arena.makeCell("dead");
  const auto tail = arena.makeCell("tail");
  const auto leaf = arena.makeCell("leaf");
  ASSERT_TRUE(arena.link(older, rank, DimVector::POS, tail));
  ASSERT_TRUE(arena.link(tail, side, DimVector::POS, leaf));
  const auto before = arena.cellCount();

  const auto done =
      arena.reclaim(floor, std::vector<CellRef>{}, namedByNothing, anyMayMove,
                    zigzag::ReclaimOptions{.olderLinksOwned = true});
  ASSERT_TRUE(done.has_value());
  EXPECT_EQ(done->cellsAfter, before - 1);
  ASSERT_TRUE(done->moved.contains(tail));
  const auto renamed = arena.linked(older, rank, DimVector::POS);
  ASSERT_TRUE(renamed);
  EXPECT_EQ(*renamed, done->moved.at(tail));
  EXPECT_EQ(arena.textOf(*renamed), "tail");
  // What the target reaches survives too, as from any root.
  const auto reached = arena.linked(*renamed, side, DimVector::POS);
  ASSERT_TRUE(reached);
  EXPECT_EQ(arena.textOf(*reached), "leaf");
}

TEST_F(ArenaReclaimTest, AnOwnedOlderReferenceValueFollowsItsTarget) {
  const auto holder = arena.makeCell("holder");
  const auto floor  = static_cast<std::uint32_t>(arena.cellCount());
  (void)arena.makeCell("dead");
  const auto tail = arena.makeCell("tail");
  ASSERT_TRUE(arena.setValueBits(holder, xanadu::ValueKind::OpHandle,
                                 static_cast<std::uint64_t>(tail)));
  ASSERT_FALSE(
      arena.reclaim(floor, std::vector<CellRef>{}, namedByNothing, anyMayMove));

  const auto done =
      arena.reclaim(floor, std::vector<CellRef>{}, namedByNothing, anyMayMove,
                    zigzag::ReclaimOptions{.olderLinksOwned = true});
  ASSERT_TRUE(done.has_value());
  ASSERT_TRUE(done->moved.contains(tail));
  const auto target = arena.handleTarget(holder);
  ASSERT_TRUE(target);
  EXPECT_EQ(*target, done->moved.at(tail));
  EXPECT_EQ(arena.textOf(*target), "tail");
}

TEST_F(ArenaReclaimTest, OwnedOlderLinksStillRespectAnUnmovableCell) {
  const auto older = arena.makeCell("older");
  const auto floor = static_cast<std::uint32_t>(arena.cellCount());
  const auto tail  = arena.makeCell("tail");
  ASSERT_TRUE(arena.link(older, rank, DimVector::POS, tail));
  const auto done = arena.reclaim(
      floor, std::vector<CellRef>{}, namedByNothing,
      [&](const CellRef cell) { return cell != tail; },
      zigzag::ReclaimOptions{.olderLinksOwned = true});
  ASSERT_FALSE(done.has_value());
  EXPECT_EQ(done.error().reason, zigzag::ReclaimRefusal::Unmovable);
  EXPECT_EQ(done.error().cell, tail);
}

TEST_F(ArenaReclaimTest, ACellThatMustKeepItsNumberRefuses) {
  const auto root = arena.makeCell("root");
  (void)arena.makeCell("dead");
  const auto before = arena.cellCount();
  const auto done   = arena.reclaim(0, std::vector{root}, namedByNothing,
                                    [&](CellRef cell) { return cell != root; });
  ASSERT_FALSE(done.has_value());
  EXPECT_EQ(done.error().reason, zigzag::ReclaimRefusal::Unmovable);
  EXPECT_EQ(done.error().cell, root);
  EXPECT_EQ(arena.cellCount(), before);
}

TEST_F(ArenaReclaimTest, TheCellsOfDimensionsAreNeverRenumbered) {
  (void)arena.makeCell("dead");
  const auto late = arena.ensureDimension("d.late");
  const auto root = arena.makeCell("root");
  ASSERT_TRUE(arena.link(root, late, DimVector::POS, arena.makeCell("x")));
  const auto done =
      arena.reclaim(0, std::vector{root}, namedByNothing, anyMayMove);
  ASSERT_TRUE(done.has_value());
  // The dead cell sits under the late dimension, so it cannot be collected.
  EXPECT_GE(done->floor, (late & ~zigzag::ephemeralBit) + 1);
  EXPECT_EQ(arena.dimensionNamed("d.late"), late);
  EXPECT_EQ(arena.linked(root, late, DimVector::POS).has_value(), true);
}

// A dimension is any cell a link names; only the ones the arena registered by
// name are pinned, so a plain cell used as a dimension must be reached and
// renumbered through the link that names it.
TEST_F(ArenaReclaimTest, ACellUsedAsADimensionFollowsTheLinksThatNameIt) {
  (void)arena.makeCell("dead");
  const auto root  = arena.makeCell("root");
  const auto axis  = arena.makeCell("axis");
  const auto other = arena.makeCell("other");
  ASSERT_TRUE(arena.link(root, axis, DimVector::POS, other));

  const auto done =
      arena.reclaim(0, std::vector{root}, namedByNothing, anyMayMove);
  ASSERT_TRUE(done.has_value());
  const auto newRoot = done->moved.contains(root) ? done->moved.at(root) : root;
  const auto newAxis = done->moved.contains(axis) ? done->moved.at(axis) : axis;
  const auto next    = arena.linked(newRoot, newAxis, DimVector::POS);
  ASSERT_TRUE(next.has_value());
  EXPECT_EQ(arena.textOf(*next), "other");
  EXPECT_EQ(arena.textOf(newAxis), "axis");
}

// promote() reads the swapped arena, so an answer promoted after a collection
// is the answer, with none of what was dropped.
TEST(ArenaReclaimPromoteTest, PromoteAfterASwapMapsTheSurvivors) {
  auto scroll = std::make_shared<xanadu::UserPermascroll>();
  xanadu::Store store{scroll};
  auto head       = store.sliceGenesis(xanadu::MicroversionId{});
  head            = store.latest();
  const auto base = store.rebuildManifold(head);
  ArenaManifold arena{&base};

  const auto dim = arena.ensureDimension("d.chain");
  (void)arena.makeCell("junk-a");
  const auto root = arena.makeCell("alpha");
  (void)arena.makeCell("junk-b");
  const auto beta = arena.makeCell("beta");
  (void)arena.makeCell("junk-c");
  const auto gamma = arena.makeCell("gamma");
  ASSERT_TRUE(arena.link(root, dim, DimVector::POS, beta));
  ASSERT_TRUE(arena.link(beta, dim, DimVector::POS, gamma));

  const auto done =
      arena.reclaim(0, std::vector{root}, namedByNothing, anyMayMove);
  ASSERT_TRUE(done.has_value());
  const auto promoted = zigzag::promote(store, head, arena, root);
  ASSERT_TRUE(promoted.has_value());
  const auto after = store.rebuildManifold(promoted->version);
  std::vector<std::string> texts;
  for (const auto cell : promoted->cells)
    texts.push_back(after.textOf(cell, store));
  EXPECT_THAT(texts, testing::UnorderedElementsAre("alpha", "beta", "gamma",
                                                   "d.chain"));
  // Every arena cell promoted is a survivor, and has its twin.
  EXPECT_EQ(promoted->arena.size(), promoted->cells.size());
  EXPECT_EQ(after.refusedOps(), 0u);
}

} // namespace
