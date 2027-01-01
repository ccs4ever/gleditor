// RECLAIM R-C (design/projects/vql-shape-dispatch-design.md, §7.4): the
// session's arena is collected from its roots. A handle a session drops leaves
// its cells mid-arena, where no mark spans them; these tests hold the arena to
// a footprint the live set decides (not the number of queries run), and hold
// every handle the session still names to resolving after the swap and every
// one it does not to failing by name.
#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <optional>
#include <string>
#include <vector>

#include "common/ui/vortex_host.hpp"
#include "common/xanadu/store.hpp"
#include "common/xanadu/system_docs.hpp"
#include "common/xanadu/vortex/path_cells.hpp"
#include "common/xanadu/vortex/shape_cells.hpp"
#include "common/xanadu/vortex/view_cells.hpp"
#include "common/xanadu/vql/execution.hpp"
#include "common/xanadu/vql/parser.hpp"
#include "common/xanadu/vql/vql_engine.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"

namespace {

using namespace xanadu::vql;
using namespace zigzag::vortex;
using testing::HasSubstr;
using zigzag::CellRef;
using zigzag::DimVector;

constexpr std::size_t trigger = 64;

/// Home carries one neighbour on each of three dimensions, as the shape
/// variable tests do, so a projection's effect is read off what stays linked.
struct VQLReclaimTest : testing::Test {
  zigzag::ArenaManifold arena;
  zigzag::vortex::VortexCore core{arena};
  VQLEngine engine{core};
  zigzag::DimRef keepDim = engine.resolveDimension("d.keep");
  zigzag::DimRef dropDim = engine.resolveDimension("d.drop");

  void SetUp() override {
    engine.setShapeLimits({.reclaimTriggerCells = trigger});
    for (const auto dimension : {keepDim, dropDim})
      ASSERT_TRUE(arena.link(core.home(), dimension, DimVector::POS,
                             arena.makeCell("neighbour")));
    // Names the shape dimensions and settles the arena the first run pins.
    (void)engine.execute("let $s := { +d.n: 0 } return $s");
    (void)engine.execute("let $s := 1 return $s");
  }

  [[nodiscard]] bool linked(const zigzag::DimRef dimension) const {
    return arena.linked(core.home(), dimension, DimVector::POS).has_value();
  }

  [[nodiscard]] ShapeDimensions shapeDims() const {
    const auto found = findShapeDimensions(core);
    EXPECT_TRUE(found.has_value());
    return found.value_or(ShapeDimensions{});
  }

  /// A shape no earlier query wrote, so nothing is interned.
  void distinctShape(const int round, const std::string &name = "s") {
    (void)engine.execute("let $" + name + " := { +d.n: " +
                         std::to_string(round) + " } return $" + name);
  }
};

TEST_F(VQLReclaimTest, DistinctShapesHaveAFootprintTheLiveSetDecides) {
  const auto baseline = arena.cellCount();
  const auto epoch    = arena.releaseEpoch();
  std::size_t peak    = 0;
  for (int round = 1; round <= 1500; ++round) {
    distinctShape(round);
    peak = std::max(peak, arena.cellCount());
  }
  // One rule with a literal target is a handle, its witness, six cells for
  // the rule (its text, three flags, its kind and its d.vortex.dim box) and one
  // for the target; the live set is one of those, and a collection runs once
  // the arena has grown by the trigger.
  constexpr std::size_t cellsOfOneShape = 1 + 1 + 6 + 1;
  EXPECT_LE(peak, baseline + cellsOfOneShape + trigger + 2 * cellsOfOneShape);
  EXPECT_LE(arena.cellCount(), baseline + cellsOfOneShape + trigger);
  EXPECT_GT(arena.releaseEpoch(), epoch) << "no collection ran";
  EXPECT_EQ(engine.shapeCount(), 1u);
  // The footprint is no larger after ten times the rounds.
  const auto first = peak;
  for (int round = 1501; round <= 3000; ++round) {
    distinctShape(round);
    peak = std::max(peak, arena.cellCount());
  }
  EXPECT_EQ(peak, first);
}

// The measurement the design asks for: the same stream of distinct shapes with
// and without collection. The numbers are printed so a reader sees them; the
// asserts hold the shape of the result, not the machine's speed.
TEST_F(VQLReclaimTest, CollectionShrinksTheFootprintAgainstNoCollection) {
  constexpr int rounds = 3000;
  const auto run       = [&](const std::size_t limit) {
    zigzag::ArenaManifold other;
    zigzag::vortex::VortexCore otherCore{other};
    VQLEngine session{otherCore};
    session.setShapeLimits({.reclaimTriggerCells = limit});
    (void)session.execute("let $s := { +d.n: 0 } return $s");
    (void)session.execute("let $s := 1 return $s");
    const auto begin = std::chrono::steady_clock::now();
    for (int round = 1; round <= rounds; ++round)
      (void)session.execute("let $s := { +d.n: " + std::to_string(round) +
                                  " } return $s");
    const auto elapsed = std::chrono::steady_clock::now() - begin;
    return std::pair{
        other.cellCount(),
        std::chrono::duration<double, std::milli>(elapsed).count()};
  };
  const auto [kept, keptMs]       = run(1u << 30);
  const auto [bounded, boundedMs] = run(trigger);
  const auto [roomy, roomyMs]     = run(defaultReclaimTriggerCells);
  std::printf("[reclaim] %d distinct one-rule shapes: no collection %zu cells "
              "(%.1f ms), trigger %zu %zu cells (%.1f ms), default trigger "
              "%zu %zu cells (%.1f ms)\n",
              rounds, kept, keptMs, trigger, bounded, boundedMs,
              defaultReclaimTriggerCells, roomy, roomyMs);
  EXPECT_GT(kept, 20 * bounded);
  EXPECT_LT(bounded, roomy);
}

TEST_F(VQLReclaimTest, ALowTriggerCollectsAfterEveryQueryAndResultsFollow) {
  engine.setShapeLimits({.reclaimTriggerCells = 1});
  const auto baseline = arena.cellCount();
  for (int round = 1; round <= 40; ++round) {
    const auto result = engine.execute(
        "let $s := { +d.n: " + std::to_string(round) + " } return $s");
    ASSERT_EQ(result.size(), 1u);
    // The result is the number the shape has now, not the one it was made at.
    EXPECT_TRUE(engine.compilerShapes().contains(result.front()));
    EXPECT_EQ(engine.getVariable("s"), result);
    EXPECT_FALSE(
        staleShapeReason(arena, shapeDims(), result.front()).has_value());
  }
  // The one shape held: its handle, field and witness, and its rule's cells.
  EXPECT_LE(arena.cellCount(), baseline + 9);
}

TEST_F(VQLReclaimTest, AHeldHandleResolvesAfterTheCellsUnderItAreCollected) {
  (void)engine.execute("let $keep := { +d.keep } return $keep");
  // What was minted under it, and what drops it, is dead before the swap.
  const auto before = engine.getVariable("keep");
  ASSERT_EQ(before.size(), 1u);
  const auto oldEpoch = arena.epochOfCell(before.front());
  for (int round = 1; round <= 20; ++round) distinctShape(round, "t");
  (void)engine.execute("let $t := 1 return $t");
  engine.setShapeLimits({.reclaimTriggerCells = 1u << 20});

  std::vector<CellRef> none;
  const auto cells = arena.cellCount();
  const auto done  = engine.reclaim(none);
  ASSERT_TRUE(done.has_value());
  EXPECT_LT(done->cellsAfter, cells);

  const auto after = engine.getVariable("keep");
  ASSERT_EQ(after.size(), 1u);
  EXPECT_TRUE(engine.compilerShapes().contains(after.front()));
  EXPECT_FALSE(staleShapeReason(arena, shapeDims(), after.front()));
  EXPECT_EQ(engine.shapeCount(), 1u);
  // It still applies as the shape it was made as.
  ASSERT_EQ(engine.execute("##{ $keep }").front(), core.home());
  EXPECT_TRUE(linked(keepDim));
  EXPECT_FALSE(linked(dropDim));
  // The number it had before the swap is a cell of another epoch, or none:
  // anything that recorded it fails by name rather than reading a stranger.
  if (after.front() != before.front())
    EXPECT_NE(arena.epochOfCell(before.front()), oldEpoch);
}

TEST_F(VQLReclaimTest, ADroppedHandleNumberFailsItsWitnessAfterTheSwap) {
  distinctShape(1, "gone");
  const auto handle = engine.getVariable("gone").front();
  const auto epoch  = arena.epochOfCell(handle);
  ASSERT_TRUE(epoch.has_value());
  (void)engine.execute("let $gone := 1 return $gone");
  engine.setShapeLimits({.reclaimTriggerCells = 1u << 20});
  std::vector<CellRef> none;
  ASSERT_TRUE(engine.reclaim(none).has_value());
  EXPECT_NE(arena.epochOfCell(handle), epoch);
  EXPECT_FALSE(engine.compilerShapes().contains(handle));
}

TEST_F(VQLReclaimTest, AnInternedShapeStaysOneHandleAcrossASwap) {
  (void)engine.execute(
      "let $a := { +d.keep }; let $b := { +d.keep } return $a");
  ASSERT_EQ(engine.getVariable("a"), engine.getVariable("b"));
  ASSERT_EQ(engine.shapeCount(), 1u);
  for (int round = 1; round <= 20; ++round) distinctShape(round, "t");
  (void)engine.execute("let $t := 1 return $t");
  engine.setShapeLimits({.reclaimTriggerCells = 1u << 20});
  std::vector<CellRef> none;
  ASSERT_TRUE(engine.reclaim(none).has_value());
  const auto handle = engine.getVariable("a");
  EXPECT_EQ(handle, engine.getVariable("b"));
  EXPECT_EQ(engine.shapeCount(), 1u);

  // Written again, it is the handle the session holds: the swap kept its
  // witness current, and mints nothing new.
  (void)engine.execute("let $c := { +d.keep } return $c");
  EXPECT_EQ(engine.getVariable("c"), handle);
  EXPECT_EQ(engine.shapeCount(), 1u);
}

// The interning table is the session's handle table (the compiler seeds its
// own from it), so a handle that a swap moves must be found again under its
// new number, and must not be found under the old one.
TEST_F(VQLReclaimTest, AnInternedShapeThatMovedIsFoundUnderItsNewNumber) {
  engine.setShapeLimits({.reclaimTriggerCells = 1u << 20});
  for (int round = 1; round <= 20; ++round) distinctShape(round, "t");
  (void)engine.execute("let $a := { +d.keep } return $a");
  const auto before = engine.getVariable("a").front();
  engine.setVariable("t", core.home());
  std::vector<CellRef> none;
  ASSERT_TRUE(engine.reclaim(none).has_value());
  const auto handle = engine.getVariable("a").front();
  ASSERT_NE(handle, before) << "the garbage under it should have been dropped";
  (void)engine.execute("let $c := { +d.keep } return $c");
  EXPECT_EQ(engine.getVariable("c").front(), handle);
  EXPECT_EQ(engine.shapeCount(), 1u) << "a second copy was minted";
  EXPECT_FALSE(staleShapeReason(arena, shapeDims(), handle).has_value());
}

TEST_F(VQLReclaimTest, ANestedShapeKeepsItsWitnessesAfterASwap) {
  (void)engine.execute("let $n := { +d.keep: { +d.n: 7 } } return $n");
  for (int round = 1; round <= 20; ++round) distinctShape(round, "t");
  (void)engine.execute("let $t := 1 return $t");
  engine.setShapeLimits({.reclaimTriggerCells = 1u << 20});
  std::vector<CellRef> none;
  ASSERT_TRUE(engine.reclaim(none).has_value());
  const auto handle = engine.getVariable("n").front();
  EXPECT_FALSE(staleShapeReason(arena, shapeDims(), handle).has_value());
  EXPECT_THAT(hasLateRule(arena, shapeDims(), handle),
              testing::Eq(std::expected<bool, std::string>{false}));
}

// P1 (ShapeHolds) gives a rule a copy of its path steps, linked on
// d.vortex.via. The collection reaches it by following links like any cell, and
// the path's witness is refreshed because the walk names every reached path
// cell; nothing shape-specific is needed. Written here by hand so it holds
// before P1 lands and after.
TEST_F(VQLReclaimTest, ARulesOwnPathCellIsReachedAndItsWitnessRefreshed) {
  // Named first: a dimension minted after the garbage would pin it.
  const auto via = engine.resolveDimension("d.vortex.via");
  engine.setShapeLimits({.reclaimTriggerCells = 1u << 20});
  for (int round = 1; round <= 15; ++round) distinctShape(round, "t");
  const auto made = engine.tryExecute("let $p := /+d.keep[1]; return $p");
  ASSERT_TRUE(made.has_value());
  engine.setVariable("p", made->front());
  (void)engine.execute("let $h := { +d.keep: 1 } return $h");
  const auto handle   = engine.getVariable("h").front();
  const auto pathDims = findPathDimensions(core);
  ASSERT_TRUE(pathDims.has_value());
  const auto steps =
      readPath(arena, *pathDims, engine.getVariable("p").front(), 64);
  ASSERT_TRUE(steps.has_value());
  const auto owned = mintPath(core, *pathDims, *steps, 64);
  ASSERT_TRUE(owned.has_value());
  const auto first = arena.linked(handle, shapeDims().rule, DimVector::POS);
  ASSERT_TRUE(first.has_value());
  zigzag::expectWritten(arena.link(*first, via, false, *owned));

  std::vector<CellRef> none;
  const auto done = engine.reclaim(none);
  ASSERT_TRUE(done.has_value()) << VQLEngine::toString(done.error().reason)
                                << " at cell " << done.error().cell.value_or(0);
  const auto movedHandle = engine.getVariable("h").front();
  EXPECT_NE(movedHandle, handle) << "the garbage under it should be dropped";
  const auto rule = arena.linked(movedHandle, shapeDims().rule, DimVector::POS);
  ASSERT_TRUE(rule.has_value());
  const auto path = arena.linked(*rule, via, DimVector::POS);
  ASSERT_TRUE(path.has_value());
  EXPECT_TRUE(isPathCell(arena, *pathDims, *path));
  EXPECT_FALSE(stalePathReason(arena, *pathDims, *path).has_value());
  const auto again = readPath(arena, *pathDims, *path, 64);
  ASSERT_TRUE(again.has_value());
  EXPECT_EQ(*again, *steps);
  // The number the rule's path held before the swap fails by name.
  if (*owned != *path)
    EXPECT_TRUE(stalePathReason(arena, *pathDims, *owned).has_value());
}

TEST_F(VQLReclaimTest, AMarkOutstandingDeclinesAndChangesNothing) {
  for (int round = 1; round <= 5; ++round) distinctShape(round);
  const auto mark   = arena.mark();
  const auto before = arena.cellCount();
  std::vector<CellRef> none;
  const auto done = engine.reclaim(none);
  ASSERT_FALSE(done.has_value());
  EXPECT_EQ(done.error().reason,
            VQLEngine::ReclaimDeclined::Reason::MarksOutstanding);
  EXPECT_EQ(arena.cellCount(), before);
  ASSERT_TRUE(arena.release(mark).has_value());
  EXPECT_TRUE(engine.reclaim(none).has_value())
      << "a mark is a passing reason, not a pin";
}

TEST_F(VQLReclaimTest, ACellTheHostMintedIsNotRenumbered) {
  for (int round = 1; round <= 30; ++round) distinctShape(round);
  const auto loose = arena.makeCell("held by the host");
  for (int round = 31; round <= 400; ++round) distinctShape(round);
  EXPECT_EQ(arena.textOf(loose), "held by the host");
  // Everything under the host's cell is pinned, and what came after it is
  // collected as before.
  EXPECT_LE(arena.cellCount() - (loose & ~zigzag::ephemeralBit), 10 + trigger);
}

TEST_F(VQLReclaimTest, ASessionWatchingCellsByNumberDeclines) {
  Parser parser("##/d.keep");
  const auto query = parser.parseQuery();
  (void)engine.subscribeWatch(std::get<PathExpression>(query.expr));
  std::vector<CellRef> none;
  const auto done = engine.reclaim(none);
  ASSERT_FALSE(done.has_value());
  EXPECT_EQ(done.error().reason,
            VQLEngine::ReclaimDeclined::Reason::WatchesActive);
}

TEST_F(VQLReclaimTest, TwoSessionsOnOneArenaKeepTheirOwnHandles) {
  VQLEngine other{core};
  other.setShapeLimits({.reclaimTriggerCells = trigger});
  (void)other.execute("let $o := { +d.keep } return $o");
  (void)engine.execute("let $mine := { +d.drop } return $mine");
  for (int round = 1; round <= 300; ++round) {
    distinctShape(round, "t");
    (void)other.execute("let $u := { +d.n: " + std::to_string(round) +
                        " } return $u");
  }
  EXPECT_FALSE(
      staleShapeReason(arena, shapeDims(), engine.getVariable("mine").front()));
  EXPECT_TRUE(
      engine.compilerShapes().contains(engine.getVariable("mine").front()));
  EXPECT_FALSE(
      staleShapeReason(arena, shapeDims(), other.getVariable("o").front()));
  EXPECT_TRUE(other.compilerShapes().contains(other.getVariable("o").front()));
  ASSERT_EQ(engine.execute("##{ $mine }").front(), core.home());
  EXPECT_FALSE(linked(keepDim));
  EXPECT_TRUE(linked(dropDim));
}

// -- path handles ---------------------------------------------------------

struct VQLReclaimPathTest : testing::Test {
  zigzag::ArenaManifold arena;
  zigzag::vortex::VortexCore core{arena};
  VQLEngine engine{core};
  zigzag::DimRef fwd{engine.resolveDimension("d.fwd")};
  std::vector<CellRef> chain;

  void SetUp() override {
    engine.setShapeLimits({.reclaimTriggerCells = trigger});
    for (const char *text : {"c0", "c1", "c2", "c3"})
      chain.push_back(arena.makeCell(text));
    for (std::size_t i = 0; i + 1 < chain.size(); ++i)
      ASSERT_TRUE(arena.link(chain[i], fwd, DimVector::POS, chain[i + 1]));
    engine.setVariable("c0", chain[0]);
    (void)engine.execute("let $p := /+d.fwd[1] return $p");
    (void)engine.execute("let $p := 1 return $p");
  }

  /// Returns the functor as a path value and keeps it in $name, as a host that
  /// holds a handle between queries does.
  void hold(const std::string &functor, const std::string &name) {
    const auto result =
        engine.tryExecute("let $p := " + functor + "; return $p");
    ASSERT_TRUE(result.has_value()) << (result ? "" : result.error().message);
    ASSERT_EQ(result->size(), 1u);
    engine.setVariable(name, result->front());
  }

  std::string textOf(const std::string &query) {
    const auto result = engine.tryExecute(query);
    EXPECT_TRUE(result.has_value())
        << query << ": " << (result ? "" : result.error().message);
    std::string joined;
    if (result)
      for (const auto cell : *result)
        joined += (joined.empty() ? "" : ",") + arena.textOf(cell);
    return joined;
  }
};

TEST_F(VQLReclaimPathTest, PathHandlesHaveAFootprintTheLiveSetDecides) {
  const auto epoch = arena.releaseEpoch();
  hold("/+d.fwd[1]", "h");
  const auto baseline = arena.cellCount();
  std::size_t peak    = 0;
  for (int round = 1; round <= 600; ++round) {
    hold("/+d.fwd[1]", "h");
    peak = std::max(peak, arena.cellCount());
  }
  EXPECT_LE(peak, baseline + trigger + 40);
  EXPECT_GT(arena.releaseEpoch(), epoch) << "no collection ran";
  // The handle it holds now is a live path of this arena, applied as made.
  const auto held = engine.getVariable("h");
  ASSERT_EQ(held.size(), 1u);
  EXPECT_FALSE(stalePathReason(arena, *findPathDimensions(core), held.front()));
  EXPECT_EQ(textOf("$c0/$h"), "c1");
}

TEST_F(VQLReclaimPathTest, AHeldPathStillAppliesAfterASwapMovedIt) {
  for (int round = 1; round <= 15; ++round)
    hold("/+d.fwd[" + std::to_string(round % 3 + 1) + "]", "t");
  hold("/+d.fwd[2]", "h");
  const auto before = engine.getVariable("h").front();
  const auto epoch  = arena.epochOfCell(before);
  engine.setVariable("t", chain[0]);
  engine.setShapeLimits({.reclaimTriggerCells = 1u << 20});
  std::vector<CellRef> none;
  ASSERT_TRUE(engine.reclaim(none).has_value());
  const auto after = engine.getVariable("h").front();
  EXPECT_NE(after, before) << "the garbage under it should have been dropped";
  EXPECT_NE(arena.epochOfCell(before), epoch);
  EXPECT_FALSE(stalePathReason(arena, *findPathDimensions(core), after));
  EXPECT_EQ(textOf("$c0/$h"), "c2");
}

// -- dynamic view handles -------------------------------------------------

struct VQLReclaimViewTest : testing::Test {
  zigzag::ArenaManifold arena;
  VQLEngine engine{arena};
  zigzag::CellRef source{};

  void SetUp() override {
    engine.setShapeLimits({.reclaimTriggerCells = trigger});
    const auto priority = engine.resolveDimension("d.priority");
    const auto high     = arena.makeCell("high");
    const auto urgent   = arena.makeCell("urgent");
    const auto home     = engine.core().home();
    zigzag::expectWritten(arena.link(home, priority, false, high));
    zigzag::expectWritten(arena.link(high, priority, false, urgent));
    source = arena.makeCell("task");
    zigzag::expectWritten(
        arena.link(source, priority, false, arena.makeCell("low")));
    engine.setVariable("task", source);
    // Names the view dimensions once.
    (void)engine.execute("$task{ d.1 <=> d.priority }");
  }

  std::string textsOf(const std::string &query) {
    std::string joined;
    for (const auto cell : engine.execute(query))
      joined += (joined.empty() ? "" : ",") + arena.textOf(cell);
    return joined;
  }
};

TEST_F(VQLReclaimViewTest, ViewHandlesHaveAFootprintTheLiveSetDecides) {
  (void)engine.execute("let $v := $task{ d.1 <=> d.priority } return $v");
  (void)engine.execute("let $v := 1 return $v");
  const auto epoch = arena.releaseEpoch();
  (void)engine.execute("let $v := $task{ d.1 <=> d.priority } return $v");
  const auto baseline = arena.cellCount();
  std::size_t peak    = 0;
  for (int round = 1; round <= 400; ++round) {
    (void)engine.execute("let $v := $task{ d.1 <=> d.priority } return $v");
    peak = std::max(peak, arena.cellCount());
  }
  EXPECT_LE(peak, baseline + trigger + 40);
  EXPECT_GT(arena.releaseEpoch(), epoch) << "no collection ran";
  // The boxes it names follow the cells, and its witness is current.
  EXPECT_EQ(textsOf("$v/+d.1/value()"), "low");
  const auto held = engine.getVariable("v");
  ASSERT_EQ(held.size(), 1u);
  const auto dims = findViewDimensions(engine.core());
  ASSERT_TRUE(dims.has_value());
  const auto ends = viewEndsOf(arena, *dims, held.front());
  ASSERT_TRUE(ends.has_value());
  EXPECT_TRUE(viewHandleIsFresh(arena, *dims, held.front(), *ends));
}

TEST_F(VQLReclaimViewTest,
       AHeldViewFollowsItsCellsWhenTheOnesUnderItAreDropped) {
  for (int round = 0; round < 10; ++round)
    (void)engine.execute("let $w := $task{ d.1 <=> d.priority } return $w");
  (void)engine.execute("let $v := $task{ d.1 <=> d.priority } return $v");
  const auto dims = findViewDimensions(engine.core());
  ASSERT_TRUE(dims.has_value());
  const auto before = engine.getVariable("v").front();
  const auto parts  = viewEndsOf(arena, *dims, before);
  ASSERT_TRUE(parts.has_value());
  (void)engine.execute("let $w := 1 return $w");
  engine.setShapeLimits({.reclaimTriggerCells = 1u << 20});
  std::vector<CellRef> none;
  const auto cells = arena.cellCount();
  ASSERT_TRUE(engine.reclaim(none).has_value());
  EXPECT_LT(arena.cellCount(), cells);

  const auto held = engine.getVariable("v").front();
  const auto now  = viewEndsOf(arena, *dims, held);
  ASSERT_TRUE(now.has_value());
  // The shape the view names moved with it: the box was rewritten, and the
  // witness taken for the cell's new epoch rather than the old one.
  EXPECT_NE(now->shape, parts->shape);
  EXPECT_EQ(arena.textOf(now->source), "task");
  EXPECT_TRUE(viewHandleIsFresh(arena, *dims, held, *now));
  EXPECT_EQ(textsOf("$v/+d.1/value()"), "low");
}

// -- the host's side: context cells, roots, and the settle check -------------

/// The arena a failed or foreign step leaves is told apart from the session's
/// own by the size and the release epoch together.
TEST_F(VQLReclaimTest, AContextCellFromAnEarlierQueryKeepsItsNumberUnderChurn) {
  const auto made = engine.tryExecute("let $s := { +d.n: 424242 } return $s");
  ASSERT_TRUE(made.has_value()) << made.error().message;
  const auto context = made->front();
  const auto dims    = shapeDims();
  ASSERT_FALSE(staleShapeReason(arena, dims, context).has_value());
  const auto epoch = arena.releaseEpoch();

  zigzag::vortex::VortexVM vm(core);
  QueryExecutor executor(engine, vm);
  for (int round = 1; round <= 600; ++round) {
    const auto ran = executor.execute(
        "let $t := { +d.n: " + std::to_string(round) + " } return $t",
        std::vector<CellRef>{context});
    ASSERT_TRUE(ran.has_value()) << ran.error().message;
  }
  EXPECT_GT(arena.releaseEpoch(), epoch) << "no collection ran";
  EXPECT_FALSE(staleShapeReason(arena, dims, context).has_value())
      << "the context cell kept its number and still is the handle";
  EXPECT_GT(engine.reclaimFloor(), context & ~zigzag::ephemeralBit);
  // The context cell links to cells of its own past the floor, which stops the
  // first collection: the floor settles above what the trigger let grow, and
  // later ones hold the arena to the trigger over that.
  EXPECT_LE(arena.cellCount(), (context & ~zigzag::ephemeralBit) + 1 +
                                   (trigger + 10) + (trigger + 2 * 10));
}

TEST_F(VQLReclaimTest, WithoutTheContextRouteTheSameCellMoves) {
  const auto made = engine.tryExecute("let $s := { +d.n: 424242 } return $s");
  ASSERT_TRUE(made.has_value()) << made.error().message;
  const auto unbound = made->front();
  const auto epoch   = arena.epochOfCell(unbound);
  ASSERT_TRUE(epoch.has_value());
  for (int round = 1; round <= 600; ++round) distinctShape(round);
  EXPECT_NE(arena.epochOfCell(unbound), epoch)
      << "the rule: bind it, pass it in, register it, or raise the trigger";
}

/// k cells released and k minted by someone else between two queries: the size
/// is what the session left, the numbers are not the cells it left there.
TEST_F(VQLReclaimTest, AForeignReleaseAndRemintOfTheSameSizeIsPinned) {
  // The session settles a query whose result sits above a mark the host holds;
  // the host releases it and mints as many cells of its own.
  const auto base = arena.cellCount();
  const auto mark = arena.mark();
  distinctShape(1);
  const auto size = arena.cellCount();
  ASSERT_GT(size, base) << "the premise: the query left cells above the mark";
  ASSERT_TRUE(arena.release(mark).has_value());
  std::vector<CellRef> foreign;
  while (arena.cellCount() < size)
    foreign.push_back(
        arena.makeCell("foreign" + std::to_string(foreign.size())));
  ASSERT_EQ(arena.cellCount(), size) << "the premise: the same size";
  for (int round = 2; round <= 400; ++round) distinctShape(round);
  for (std::size_t i = 0; i < foreign.size(); ++i)
    EXPECT_EQ(arena.textOf(foreign[i]), "foreign" + std::to_string(i));
  EXPECT_GE(engine.reclaimFloor(), size);
}

TEST_F(VQLReclaimTest, AFailedQueryOfTheSessionsOwnIsNotAForeignWrite) {
  const auto floor = engine.reclaimFloor();
  for (int round = 1; round <= 5; ++round) distinctShape(round);
  bool failed = false;
  for (const auto *source :
       {"return nosuchfunction(1)", "##/d.keep[nosuchfunction()]",
        "let $s := 1 return $s/nosuchfunction()"})
    if (!engine.tryExecute(source).has_value()) {
      failed = true;
      break;
    }
  ASSERT_TRUE(failed) << "the premise: a query that fails after it began";
  for (int round = 6; round <= 600; ++round) distinctShape(round);
  EXPECT_EQ(engine.reclaimFloor(), floor);
  EXPECT_LE(arena.cellCount(), floor + 10 + trigger + 2 * 10);
}

TEST_F(VQLReclaimTest, AScriptStatementOfTheSessionsOwnIsNotAForeignWrite) {
  zigzag::Manifold base;
  zigzag::vortex::VortexHost host(&base);
  host.vqlEngine().setShapeLimits({.reclaimTriggerCells = trigger});
  (void)host.executeScript("let $s := { +d.n: 0 } return $s");
  (void)host.executeScript("let $s := 1 return $s");
  const auto floor = host.vqlEngine().reclaimFloor();
  const auto epoch = host.vqlEngine().arena().releaseEpoch();
  for (int round = 1; round <= 600; ++round)
    (void)host.executeScript("let $t := { +d.n: " + std::to_string(round) +
                             " } return $t");
  EXPECT_GT(host.vqlEngine().arena().releaseEpoch(), epoch);
  EXPECT_EQ(host.vqlEngine().reclaimFloor(), floor);
}

/// A host that mints a cell of its own between every pair of queries.
TEST_F(VQLReclaimTest, RegisteringTheCellsAHostMintsLetsTheSessionCollect) {
  const auto start = arena.cellCount();
  for (int round = 1; round <= 300; ++round) {
    const auto lens = arena.makeCell("lens " + std::to_string(round));
    ASSERT_TRUE(arena.link(lens, keepDim, DimVector::POS, arena.makeCell("p")));
    distinctShape(round);
  }
  const auto without = arena.cellCount() - start;
  EXPECT_GT(without, 300u * 9) << "every host mint pins what is below it";

  // A fresh arena for the registered run, the same stream.
  zigzag::ArenaManifold arena2;
  zigzag::vortex::VortexCore core2{arena2};
  VQLEngine engine2{core2};
  engine2.setShapeLimits({.reclaimTriggerCells = trigger});
  (void)engine2.execute("let $s := { +d.n: 0 } return $s");
  (void)engine2.execute("let $s := 1 return $s");
  const auto start2 = arena2.cellCount();
  const auto keep   = engine2.resolveDimension("d.keep");
  std::optional<VQLEngine::HostRootId> held;
  for (int round = 1; round <= 300; ++round) {
    const auto lens = arena2.makeCell("lens " + std::to_string(round));
    ASSERT_TRUE(arena2.link(lens, keep, DimVector::POS, arena2.makeCell("p")));
    const auto id = engine2.registerRoot(lens);
    ASSERT_TRUE(id.has_value());
    if (held) ASSERT_TRUE(engine2.unregisterRoot(*held).has_value());
    held = *id;
    (void)engine2.execute("let $t := { +d.n: " + std::to_string(round) +
                          " } return $t");
    // The host reads its cell where the session has put it.
    const auto where = engine2.rootCell(*held);
    ASSERT_TRUE(where.has_value());
    EXPECT_EQ(arena2.textOf(*where), "lens " + std::to_string(round));
    const auto part = arena2.linked(*where, keep, DimVector::POS);
    ASSERT_TRUE(part.has_value());
    EXPECT_EQ(arena2.textOf(*part), "p");
  }
  const auto with = arena2.cellCount() - start2;
  std::fprintf(stderr,
               "lens refresh, 300 rounds: %zu cells added without "
               "registration, %zu with\n",
               without, with);
  EXPECT_LT(with, 4u * (trigger + 20));
  EXPECT_LT(with * 10, without);
}

TEST_F(VQLReclaimTest, ARegisteredCellThatDiesIsToldSoByName) {
  const auto mark = arena.mark();
  const auto cell = arena.makeCell("short lived");
  const auto id   = engine.registerRoot(cell);
  ASSERT_TRUE(id.has_value());
  EXPECT_EQ(engine.rootCell(*id), cell);
  ASSERT_TRUE(arena.release(mark).has_value());
  const auto gone = engine.rootCell(*id);
  ASSERT_FALSE(gone.has_value());
  EXPECT_EQ(gone.error().reason, VQLEngine::HostRootRefused::Reason::Died);
  // The number reused by a later cell is not the host's.
  (void)arena.makeCell("someone else");
  EXPECT_EQ(engine.rootCell(*id).error().reason,
            VQLEngine::HostRootRefused::Reason::Died);
  for (int round = 1; round <= 200; ++round) distinctShape(round);
  EXPECT_EQ(engine.rootCell(*id).error().reason,
            VQLEngine::HostRootRefused::Reason::Died);
  ASSERT_TRUE(engine.unregisterRoot(*id).has_value());
  EXPECT_EQ(engine.rootCell(*id).error().reason,
            VQLEngine::HostRootRefused::Reason::Unknown);
  EXPECT_EQ(engine.unregisterRoot(*id).error().reason,
            VQLEngine::HostRootRefused::Reason::Unknown);
  EXPECT_EQ(
      engine.registerRoot(zigzag::ephemeralBit | 0x7fff'ffffU).error().reason,
      VQLEngine::HostRootRefused::Reason::NotACell);
}

TEST_F(VQLReclaimTest, AnUnregisteredCellIsGarbageAtTheNextCollection) {
  for (int round = 1; round <= 20; ++round) distinctShape(round);
  const auto cell = arena.makeCell("registered");
  const auto id   = engine.registerRoot(cell);
  ASSERT_TRUE(id.has_value());
  for (int round = 21; round <= 200; ++round) distinctShape(round);
  ASSERT_TRUE(engine.rootCell(*id).has_value());
  ASSERT_TRUE(engine.unregisterRoot(*id).has_value());
  const auto size = arena.cellCount();
  for (int round = 201; round <= 600; ++round) distinctShape(round);
  EXPECT_LE(arena.cellCount(), size + 10);
}

// -- the setting ------------------------------------------------------------

TEST(VQLReclaimSettingTest, TheTriggerIsASettingSeededWithItsDefault) {
  const auto specs =
      xanadu::defaultSettingSpecs(xanadu::SystemDocKind::Settings);
  std::optional<std::int64_t> seeded;
  for (const auto &spec : specs)
    if (spec.name == "vql.reclaim.trigger_cells" && !spec.schemas.empty() &&
        !spec.schemas.front().defaultValues.empty()) {
      EXPECT_FALSE(spec.notes.empty());
      EXPECT_EQ(spec.schemas.front().expectedTypes,
                std::vector<std::string>{"integer"});
      if (const auto *value = std::get_if<std::int64_t>(
              &spec.schemas.front().defaultValues.front()))
        seeded = *value;
    }
  EXPECT_EQ(seeded, static_cast<std::int64_t>(defaultReclaimTriggerCells));
}

TEST(VQLReclaimSettingTest, AHostReadsTheTriggerFromTheStore) {
  xanadu::Store store;
  xanadu::initializeSystemStore(store, xanadu::SystemDocKind::Settings);
  EXPECT_EQ(zigzag::vortex::VortexHostConfig::fromStore(store)
                .limits.shape.reclaimTriggerCells,
            defaultReclaimTriggerCells);
  auto head = store.primaryCurrentVersion();
  head      = xanadu::setSetting(store, head, "vql.reclaim.trigger_cells",
                                 std::int64_t{99});
  store.repointCurrentVersion(head);
  const auto config = zigzag::vortex::VortexHostConfig::fromStore(store);
  ASSERT_EQ(config.limits.shape.reclaimTriggerCells, 99u);

  zigzag::Manifold base;
  zigzag::vortex::VortexHost host(&base);
  host.setConfig(config);
  EXPECT_EQ(host.vqlEngine().shapeLimits().reclaimTriggerCells, 99u);

  // A trigger of zero is not a ceiling, so the editor refuses it (the
  // reader's refusal of a hand-edited zero is in limits_registry_test).
  EXPECT_THROW(xanadu::setSetting(store, head, "vql.reclaim.trigger_cells",
                                  std::int64_t{0}),
               std::invalid_argument);
  EXPECT_EQ(zigzag::vortex::VortexHostConfig::fromStore(store)
                .limits.shape.reclaimTriggerCells,
            99u);
}

} // namespace
