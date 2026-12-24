// RECLAIM R-C with P1 ShapeHolds: a shape whose rule targets a path
// (d.vortex.via) is held across collections, then applied. The rule-owned path
// cell must move with it and keep a witness the opcode accepts, and the number
// the shape had before the move must be refused by name rather than read as
// another cell.
#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "common/xanadu/vortex/path_cells.hpp"
#include "common/xanadu/vortex/shape_cells.hpp"
#include "common/xanadu/vql/vql_engine.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"

namespace {

using namespace xanadu::vql;
using namespace zigzag::vortex;
using zigzag::CellRef;
using zigzag::DimVector;

constexpr std::size_t lowTrigger = 64;

/// Items a and b hang off home on d.items; a's ref equals its tag, b's does
/// not, so the shape { +d.tag: /+d.ref[1] } holds of a only.
struct VQLReclaimShapeHoldsTest : testing::Test {
  zigzag::ArenaManifold arena;
  zigzag::vortex::VortexCore core{arena};
  VQLEngine engine{core};
  CellRef a{arena.makeCell("a")};
  CellRef b{arena.makeCell("b")};

  void SetUp() override {
    const auto items = engine.resolveDimension("d.items");
    const auto tag   = engine.resolveDimension("d.tag");
    const auto ref   = engine.resolveDimension("d.ref");
    ASSERT_TRUE(arena.link(core.home(), items, DimVector::POS, a));
    ASSERT_TRUE(arena.link(a, items, DimVector::POS, b));
    for (const auto &[owner, text, target] :
         {std::tuple{a, "red", "red"}, std::tuple{b, "blue", "red"}}) {
      ASSERT_TRUE(arena.link(owner, tag, DimVector::POS, arena.makeCell(text)));
      ASSERT_TRUE(
          arena.link(owner, ref, DimVector::POS, arena.makeCell(target)));
    }
    engine.setShapeLimits({.reclaimTriggerCells = 1u << 20});
    (void)engine.execute("let $s := { +d.n: 0 } return $s");
    (void)engine.execute("let $s := 1 return $s");
  }

  void churn(const int from, const int to) {
    for (int round = from; round <= to; ++round)
      (void)engine.execute("let $t := { +d.n: " + std::to_string(round) +
                           " } return $t");
  }
};

TEST_F(VQLReclaimShapeHoldsTest, AHeldViaShapeStillAnswersAfterCollections) {
  churn(1, 15);
  const auto made =
      engine.tryExecute("let $s := { +d.tag: /+d.ref[1] } return $s");
  ASSERT_TRUE(made.has_value()) << made.error().message;
  engine.setVariable("held", made->front());
  const auto before = engine.getVariable("held").front();
  ASSERT_EQ(engine.execute("##/d.items[$held]"), (std::vector<CellRef>{a}));

  const auto epoch = arena.releaseEpoch();
  engine.setShapeLimits({.reclaimTriggerCells = lowTrigger});
  churn(100, 400);
  ASSERT_GT(arena.releaseEpoch(), epoch) << "no collection ran";
  const auto held = engine.getVariable("held").front();
  EXPECT_NE(held, before) << "the garbage under it should have been dropped";

  const auto dims = findShapeDimensions(core);
  const auto path = findPathDimensions(core);
  ASSERT_TRUE(dims && path);
  EXPECT_FALSE(staleShapeReason(arena, *dims, held).has_value());
  const auto rule = arena.linked(held, dims->rule, DimVector::POS);
  ASSERT_TRUE(rule.has_value());
  const auto via = arena.linked(*rule, dims->via, DimVector::POS);
  ASSERT_TRUE(via.has_value());
  EXPECT_FALSE(stalePathReason(arena, *path, *via).has_value());
  // ShapeHolds reads it, at a cell the shape holds and at one it does not.
  for (int round = 0; round < 3; ++round)
    EXPECT_EQ(engine.execute("##/d.items[$held]"), (std::vector<CellRef>{a}));
}

// What a stale shape number does after a swap. Past the end of the arena the
// VM refuses it. At a number some other cell now holds, `[$stale]` is a
// variable bound to an ordinary cell, and the grammar lets a bare variable in
// a predicate be a value (its truthiness) as well as a handle, so the compiler
// cannot tell it from a deliberate plain value and both items pass. That
// position is ambiguous and is reported to the owner, not refused here; the
// run-time ShapeHolds and ApplyPath opcodes, which only ever expect a handle,
// refuse such a number by name (vql_shape_holds_test.cpp).
TEST_F(VQLReclaimShapeHoldsTest, AStaleViaShapeNumberIsRefusedPastTheArena) {
  churn(1, 15);
  const auto made =
      engine.tryExecute("let $s := { +d.tag: /+d.ref[1] } return $s");
  ASSERT_TRUE(made.has_value()) << made.error().message;
  engine.setVariable("held", made->front());
  const auto old = engine.getVariable("held").front();
  std::vector<CellRef> none;
  ASSERT_TRUE(engine.reclaim(none).has_value());
  ASSERT_NE(engine.getVariable("held").front(), old);
  ASSERT_GE(old & ~zigzag::ephemeralBit, arena.cellCount());

  engine.setVariable("stale", old);
  const auto refused = engine.tryExecute("##/d.items[$stale]");
  ASSERT_FALSE(refused.has_value());
  EXPECT_EQ(refused.error().message, "invalid cell branch operands");
  EXPECT_EQ(engine.execute("##/d.items[$held]"), (std::vector<CellRef>{a}));
}

TEST_F(VQLReclaimShapeHoldsTest,
       AStaleViaShapeNumberAtAReusedNumberIsNotTheShape) {
  churn(1, 15);
  const auto made =
      engine.tryExecute("let $s := { +d.tag: /+d.ref[1] } return $s");
  ASSERT_TRUE(made.has_value()) << made.error().message;
  engine.setVariable("held", made->front());
  const auto old = engine.getVariable("held").front();
  std::vector<CellRef> none;
  ASSERT_TRUE(engine.reclaim(none).has_value());
  while ((old & ~zigzag::ephemeralBit) >= arena.cellCount())
    (void)arena.makeCell("filler");

  engine.setVariable("stale", old);
  const auto reused = engine.tryExecute("##/d.items[$stale]");
  ASSERT_TRUE(reused.has_value()) << reused.error().message;
  // Not a refusal: the number names a plain cell, and the predicate passes
  // every item. Pinned here so a change to that is seen.
  EXPECT_EQ(*reused, (std::vector<CellRef>{a, b}));
  EXPECT_NE(*reused, (std::vector<CellRef>{a}));
}

} // namespace
