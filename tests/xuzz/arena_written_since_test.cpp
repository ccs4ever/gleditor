/**
 * @file arena_written_since_test.cpp
 * @brief ArenaManifold::wroteOlderCellSince says whether release() of a mark
 * would undo a write to a cell that existed when the mark was taken, which is
 * what lets a caller keep a run's effects and drop only its scratch cells.
 */
#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <string_view>
#include <vector>

#include "common/xanadu/zigzag/arena_manifold.hpp"
#include "common/xanadu/zigzag/cell_views.hpp"

namespace {

using zigzag::ArenaManifold;
using zigzag::DimVector;

struct Fixture {
  ArenaManifold arena;
  zigzag::CellRef older{arena.makeScalarCell(std::int64_t{1})};
  zigzag::CellRef other{arena.makeScalarCell(std::int64_t{2})};
  zigzag::DimRef dim{arena.makeCell()};
};

TEST(ArenaWrittenSinceTest, NothingWrittenIsFalse) {
  Fixture f;
  const auto m = f.arena.mark();
  EXPECT_FALSE(f.arena.wroteOlderCellSince(m));
  ASSERT_TRUE(f.arena.release(m));
}

TEST(ArenaWrittenSinceTest, CellsMintedUnderTheMarkDoNotCount) {
  Fixture f;
  const auto m = f.arena.mark();
  const auto a = f.arena.makeCell(std::string_view{"a"});
  const auto b = f.arena.makeScalarCell(std::int64_t{3});
  zigzag::expectWritten(f.arena.link(a, f.dim, DimVector::POS, b));
  zigzag::expectWritten(f.arena.setContent(a, f.arena.contentOf(a)));
  EXPECT_FALSE(f.arena.wroteOlderCellSince(m));
  ASSERT_TRUE(f.arena.release(m));
}

TEST(ArenaWrittenSinceTest, ALinkOrValueOrContentWriteToAnOlderCellCounts) {
  {
    Fixture f;
    const auto m = f.arena.mark();
    zigzag::expectWritten(
        f.arena.link(f.older, f.dim, DimVector::POS, f.other));
    EXPECT_TRUE(f.arena.wroteOlderCellSince(m));
    ASSERT_TRUE(f.arena.release(m));
  }
  {
    Fixture f;
    const auto m = f.arena.mark();
    zigzag::expectWritten(f.arena.setValueBits(
        f.older, xanadu::ValueKind::Int64, std::uint64_t{9}));
    EXPECT_TRUE(f.arena.wroteOlderCellSince(m));
    ASSERT_TRUE(f.arena.release(m));
  }
  {
    Fixture f;
    const auto m    = f.arena.mark();
    const auto text = f.arena.intern("x");
    const std::array spans{text};
    zigzag::expectWritten(f.arena.setContent(f.older, spans));
    EXPECT_TRUE(f.arena.wroteOlderCellSince(m));
    ASSERT_TRUE(f.arena.release(m));
  }
}

TEST(ArenaWrittenSinceTest, AWriteBeforeTheMarkDoesNotCount) {
  Fixture f;
  zigzag::expectWritten(f.arena.link(f.older, f.dim, DimVector::POS, f.other));
  const auto m = f.arena.mark();
  EXPECT_FALSE(f.arena.wroteOlderCellSince(m));
  ASSERT_TRUE(f.arena.release(m));
}

TEST(ArenaWrittenSinceTest, ARereadAfterReleaseIsFalseAgain) {
  Fixture f;
  const auto m = f.arena.mark();
  zigzag::expectWritten(f.arena.link(f.older, f.dim, DimVector::POS, f.other));
  ASSERT_TRUE(f.arena.release(m));
  const auto again = f.arena.mark();
  EXPECT_FALSE(f.arena.wroteOlderCellSince(again));
  ASSERT_TRUE(f.arena.release(again));
}

TEST(ArenaWrittenSinceTest, NestedMarksSeeWritesTheInnerOneKept) {
  Fixture f;
  const auto outer = f.arena.mark();
  const auto inner = f.arena.mark();
  zigzag::expectWritten(f.arena.link(f.older, f.dim, DimVector::POS, f.other));
  ASSERT_TRUE(f.arena.discard(inner));
  EXPECT_TRUE(f.arena.wroteOlderCellSince(outer));
  ASSERT_TRUE(f.arena.release(outer));
}

TEST(ArenaWrittenSinceTest, AWriteToACellBetweenTheMarksCountsForTheInnerOnly) {
  Fixture f;
  const auto outer  = f.arena.mark();
  const auto middle = f.arena.makeCell();
  const auto inner  = f.arena.mark();
  const auto fresh  = f.arena.makeCell();
  zigzag::expectWritten(f.arena.link(middle, f.dim, DimVector::POS, fresh));
  EXPECT_TRUE(f.arena.wroteOlderCellSince(inner));
  EXPECT_FALSE(f.arena.wroteOlderCellSince(outer));
  ASSERT_TRUE(f.arena.release(inner));
  ASSERT_TRUE(f.arena.release(outer));
}

TEST(ArenaWrittenSinceTest, SetUpWritesBeforeTheSecondMarkAreNotTheRuns) {
  Fixture f;
  const auto outer = f.arena.mark();
  // The set-up writes an older cell on purpose, as attaching a program does.
  zigzag::expectWritten(f.arena.link(f.older, f.dim, DimVector::POS, f.other));
  const auto run = f.arena.mark();
  EXPECT_TRUE(f.arena.wroteOlderCellSince(outer));
  EXPECT_FALSE(f.arena.wroteOlderCellSince(outer, run));
  // The same cell written again after the second mark is the run's write,
  // although the first mark had already copied it out.
  zigzag::expectWritten(
      f.arena.link(f.older, f.dim, DimVector::POS, std::nullopt));
  EXPECT_TRUE(f.arena.wroteOlderCellSince(outer, run));
  ASSERT_TRUE(f.arena.discard(run));
  ASSERT_TRUE(f.arena.release(outer));
}

TEST(ArenaWrittenSinceTest, CellsMintedInTheSetUpDoNotCountForTheRun) {
  Fixture f;
  const auto outer  = f.arena.mark();
  const auto minted = f.arena.makeCell("set-up");
  const auto run    = f.arena.mark();
  zigzag::expectWritten(
      f.arena.link(minted, f.dim, DimVector::POS, f.arena.makeCell()));
  EXPECT_FALSE(f.arena.wroteOlderCellSince(outer, run));
  ASSERT_TRUE(f.arena.discard(run));
  ASSERT_TRUE(f.arena.release(outer));
}

// PR-22: the trail entries written since a position name the older cells a
// call wrote, by the birth operation of each saved slot.
TEST(ArenaTrailSinceTest, NamesEachOlderCellWrittenSinceThePosition) {
  Fixture f;
  const auto m        = f.arena.mark();
  const auto position = static_cast<std::uint32_t>(f.arena.trailSize());
  EXPECT_TRUE(f.arena.trailSince(position).empty());
  zigzag::expectWritten(f.arena.setValueBits(f.older, xanadu::ValueKind::Int64,
                                             std::uint64_t{9}));
  const auto fresh = f.arena.makeCell(std::string_view{"fresh"});
  zigzag::expectWritten(f.arena.link(fresh, f.dim, DimVector::POS, f.other));
  const auto entries = f.arena.trailSince(position);
  ASSERT_EQ(entries.size(), 2U);
  EXPECT_EQ(entries[0].saved.birthOp, f.older);
  EXPECT_EQ(entries[1].saved.birthOp, f.other);
  // A later position sees only what came after it.
  EXPECT_EQ(f.arena.trailSince(position + 1).size(), 1U);
  EXPECT_TRUE(
      f.arena.trailSince(static_cast<std::uint32_t>(f.arena.trailSize()))
          .empty());
  ASSERT_TRUE(f.arena.release(m));
  EXPECT_TRUE(f.arena.trailSince(position).empty());
}

TEST(ArenaTrailSinceTest, APositionPastTheEndIsEmpty) {
  Fixture f;
  EXPECT_TRUE(f.arena.trailSince(1000).empty());
}

/// The journal has every write, the undo of one, and a second one to a cell it
/// ends on, which its reader may have read to.
TEST(ArenaWriteJournalTest, HasEveryWriteAndEveryUndo) {
  Fixture f;
  const auto m      = f.arena.mark();
  const auto made   = f.arena.makeScalarCell(std::int64_t{3});
  const auto writes = f.arena.watchWrites();
  auto since        = [&, read = writes->end()]() mutable {
    const std::vector<zigzag::CellRef> cells{
        writes->cells.begin() +
            static_cast<std::ptrdiff_t>(read - writes->dropped),
        writes->cells.end()};
    read = writes->end();
    return cells;
  };
  const auto write = [&](const zigzag::CellRef cell, const std::uint64_t bits) {
    zigzag::expectWritten(
        f.arena.setValueBits(cell, xanadu::ValueKind::Int64, bits));
  };
  EXPECT_TRUE(since().empty());
  // A cell made under the mark is not on the trail.
  write(made, 4);
  EXPECT_EQ(since(), std::vector{made});
  write(made, 5);
  EXPECT_EQ(since(), std::vector{made});
  zigzag::expectWritten(f.arena.link(f.older, f.dim, DimVector::POS, made));
  EXPECT_TRUE(std::ranges::contains(since(), f.older));
  ASSERT_TRUE(f.arena.release(m));
  EXPECT_TRUE(std::ranges::contains(since(), f.older));
}

TEST(ArenaWriteJournalTest, StartsOverPastItsBound) {
  zigzag::WriteJournal journal;
  for (std::size_t at = 0; at <= zigzag::WriteJournal::kMaxEntries; ++at)
    journal.add(zigzag::CellRef{1});
  EXPECT_EQ(journal.dropped, zigzag::WriteJournal::kMaxEntries);
  EXPECT_EQ(journal.cells.size(), 1U);
  EXPECT_EQ(journal.end(), zigzag::WriteJournal::kMaxEntries + 1);
}

} // namespace
