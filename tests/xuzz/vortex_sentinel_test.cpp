#include "common/xanadu/vortex/vortex_core.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"
#include <gtest/gtest.h>

namespace {

using zigzag::ArenaManifold;
using zigzag::vortex::VortexCore;

// A sentinel first asked for inside a mark is minted inside it. Releasing the
// mark hands its number back, and the next cell minted takes that number: the
// sentinel must not then name that unrelated cell.
TEST(VortexSentinelTest, ASentinelMintedInAReleasedMarkIsMintedAgain) {
  ArenaManifold arena;
  VortexCore core(arena);

  const auto m = arena.mark();
  static_cast<void>(core.emptyListCell());
  static_cast<void>(core.noneCell());
  ASSERT_TRUE(arena.release(m));

  const auto reused = arena.makeCell("unrelated");
  EXPECT_NE(core.emptyListCell(), reused);
  EXPECT_NE(core.noneCell(), reused);
  EXPECT_EQ(arena.textOf(core.emptyListCell()), "[]");
  EXPECT_EQ(arena.textOf(core.noneCell()), "none");
  // Asked for again, each answers the same cell.
  EXPECT_EQ(core.emptyListCell(), core.emptyListCell());
  EXPECT_EQ(core.noneCell(), core.noneCell());
}

TEST(VortexSentinelTest, ASentinelOutsideAnyMarkKeepsItsCell) {
  ArenaManifold arena;
  VortexCore core(arena);
  const auto empty = core.emptyListCell();
  const auto m     = arena.mark();
  static_cast<void>(arena.makeCell("scratch"));
  ASSERT_TRUE(arena.release(m));
  EXPECT_EQ(core.emptyListCell(), empty);
}

} // namespace
