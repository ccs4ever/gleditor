// Q-VIEW-A: dynamic views (pivot and mask rules) lower to Vortex. A view
// handle is a cell the compiler keeps in its handle table; a step through it
// is compiled with the view's rules applied, so reads and creations reach the
// physical dimension and the source is never given a virtual link.
#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <stdexcept>
#include <string>

#include "common/xanadu/vql/execution.hpp"
#include "common/xanadu/vql/vql_engine.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"

namespace {

using xanadu::vql::VQLEngine;

struct VQLDynamicViewLoweringTest : testing::Test {
  zigzag::ArenaManifold arena;
  VQLEngine engine{arena};
  zigzag::CellRef source{};
  zigzag::CellRef high{};
  zigzag::CellRef urgent{};

  void SetUp() override {
    source              = arena.makeCell("task");
    high                = arena.makeCell("high");
    urgent              = arena.makeCell("urgent");
    const auto priority = engine.resolveDimension("d.priority");
    const auto assignee = engine.resolveDimension("d.assignee");
    // A dimension a query names for the first time keeps that query's program
    // (the core files it as a cell the release would take), so every step
    // dimension is named here and the programs below differ only in what is
    // under test.
    (void)engine.resolveDimension("d.1");
    zigzag::expectWritten(arena.link(source, priority, false, high));
    zigzag::expectWritten(arena.link(high, priority, false, urgent));
    zigzag::expectWritten(
        arena.link(source, assignee, false, arena.makeCell("Alice")));
    engine.setVariable("task", source);
  }

  void bindView(const std::string &name, const std::string &shape) {
    const auto view = engine.execute("$task" + shape);
    ASSERT_EQ(view.size(), 1u);
    engine.setVariable(name, view);
  }

  std::string textOf(const std::string &query) {
    const auto cells = engine.execute(query);
    EXPECT_EQ(cells.size(), 1u) << query;
    return cells.empty() ? std::string{} : arena.textOf(cells.front());
  }

  std::string textsOf(const std::string &query) {
    std::string joined;
    for (const auto cell : engine.execute(query))
      joined += (joined.empty() ? "" : ",") + arena.textOf(cell);
    return joined;
  }

  std::size_t countOf(const std::string &query) {
    return engine.execute(query).size();
  }

  std::string refusalOf(const std::string &query) {
    try {
      (void)engine.execute(query);
    } catch (const std::exception &error) {
      return error.what();
    }
    ADD_FAILURE() << "expected a refusal: " << query;
    return {};
  }

  struct Footprint {
    std::size_t cells;
    std::size_t links;
    std::size_t trail;
    std::uint32_t marks;
    std::size_t handles;
    bool operator==(const Footprint &) const = default;
  };
  [[nodiscard]] Footprint footprint() const {
    return {arena.cellCount(), arena.deadLinks(), arena.trailSize(),
            arena.outstandingMarks(), engine.shapeCount()};
  }

  /// A refused query must leave cells, links, marks and the handle table as
  /// they were, and name what it refused.
  void expectRefusal(const std::string &query, const std::string &fragment) {
    const auto before = footprint();
    EXPECT_THAT(refusalOf(query), testing::HasSubstr(fragment)) << query;
    EXPECT_EQ(footprint(), before) << query;
  }
};

TEST_F(VQLDynamicViewLoweringTest, ProjectionAnswersAHandleCarryingTheValue) {
  const auto view = engine.execute("$task{ d.1 <=> d.priority }");
  ASSERT_EQ(view.size(), 1u);
  EXPECT_NE(view.front(), source);
  EXPECT_EQ(arena.textOf(view.front()), "task");
  // A view is cells now: the compile-time table holds shapes and lenses.
  EXPECT_EQ(engine.shapeCount(), 0u);
  EXPECT_FALSE(arena.linkedMinting(source, engine.resolveDimension("d.1"),
                                   zigzag::DimVector::POS));
}

TEST_F(VQLDynamicViewLoweringTest, StepsOnTheHandleReadThePivotedDimension) {
  bindView("v", "{ d.1 <=> d.priority }");
  // A dimension walk answers the whole rank: high, then urgent behind it.
  EXPECT_EQ(textsOf("$v/+d.1/value()"), "high,urgent");
  EXPECT_EQ(textsOf("$v/+d.1/+d.1/value()"), "urgent");
  EXPECT_EQ(textsOf("$v/+d.assignee/value()"), "Alice");
}

TEST_F(VQLDynamicViewLoweringTest, MaskRulesHideAndShowInSourceOrder) {
  bindView("only", "{ !*, d.1 <=> d.priority }");
  EXPECT_EQ(textsOf("$only/+d.1/value()"), "high,urgent");
  EXPECT_EQ(countOf("$only/+d.assignee"), 0u);
  bindView("hidden", "{ *, d.1 <=> d.priority, !+d.assignee }");
  EXPECT_EQ(textsOf("$hidden/+d.1/value()"), "high,urgent");
  EXPECT_EQ(countOf("$hidden/+d.assignee"), 0u);
  EXPECT_EQ(textsOf("$hidden/+d.priority/value()"), "high,urgent");
  // A positive mask rule hides every dimension it does not name.
  bindView("named", "{ +d.assignee, d.1 <=> d.priority }");
  EXPECT_EQ(textOf("$named/+d.assignee/value()"), "Alice");
  EXPECT_EQ(countOf("$named/+d.priority"), 0u);
}

TEST_F(VQLDynamicViewLoweringTest,
       CreationThroughPivotWritesPhysicalDimension) {
  const auto plain = engine.execute("$task/+d.fresh/value()");
  EXPECT_TRUE(plain.empty());
  bindView("v", "{ d.1 <=> d.fresh }");
  engine.execute("$v/+d.1%\"made\"");
  EXPECT_EQ(textOf("$task/+d.fresh/value()"), "made");
  EXPECT_FALSE(arena.linkedMinting(source, engine.resolveDimension("d.1"),
                                   zigzag::DimVector::POS));
}

TEST_F(VQLDynamicViewLoweringTest, CreationOnAMaskedDimensionCreatesNothing) {
  bindView("v", "{ !*, d.1 <=> d.fresh }");
  const auto before = footprint();
  EXPECT_EQ(countOf("$v/+d.assignee%\"x\""), 0u);
  EXPECT_EQ(arena.cellCount(), before.cells);
  EXPECT_EQ(countOf("$task/+d.assignee"), 1u);
}

TEST_F(VQLDynamicViewLoweringTest, TwoProjectionsOfOneSourceAreTwoViews) {
  bindView("a", "{ d.1 <=> d.priority }");
  bindView("b", "{ d.1 <=> d.assignee }");
  EXPECT_EQ(textsOf("$a/+d.1/value()"), "high,urgent");
  EXPECT_EQ(textsOf("$b/+d.1/value()"), "Alice");
}

TEST_F(VQLDynamicViewLoweringTest, ComputedDimensionLowersToAHandle) {
  // Q-VIEW-B retired the refusal: a computed rule is a view like a pivot.
  for (const auto *shape : {"{ +d.label := ./value() }",
                            "{ d.1 <=> d.priority, +d.label := ./value() }"}) {
    const auto view = engine.execute(std::string("$task") + shape);
    ASSERT_EQ(view.size(), 1u) << shape;
    EXPECT_NE(view.front(), source) << shape;
  }
}

TEST_F(VQLDynamicViewLoweringTest, EagerAssignmentCannotMixWithAPivot) {
  expectRefusal("$task{ d.1 <=> d.priority, +d.note: \"x\" }",
                "cannot be mixed with a pivot");
}

TEST_F(VQLDynamicViewLoweringTest, ASourceComputedAtRunTimeNowWorks) {
  // V12 replaces this refusal: the handle names its source at run time.
  const auto home = engine.core().home();
  zigzag::expectWritten(arena.link(home, engine.resolveDimension("d.priority"),
                                   false, arena.makeCell("homed")));
  EXPECT_EQ(textsOf("##{ d.1 <=> d.priority }/+d.1/value()"), "homed");
  EXPECT_EQ(textsOf("let $t := $task/+d.priority return "
                    "$t{ d.1 <=> d.priority }/+d.1/value()"),
            "urgent");
  // A computed rule's function is kept with the view, so it needs no more.
  EXPECT_EQ(textsOf("let $t := $task/+d.priority return "
                    "$t{ +d.label := ./value() }/+d.label/value()"),
            "high,urgent");
}

TEST_F(VQLDynamicViewLoweringTest, AViewOfAHandleStacks) {
  bindView("v", "{ d.1 <=> d.priority }");
  EXPECT_EQ(textsOf("$v{ d.2 <=> d.1 }/+d.2/value()"), "high,urgent");
  // A projection is a copy, and a view has no links of its own to copy.
  expectRefusal("$v{*}", "dynamic view handle");
}

TEST_F(VQLDynamicViewLoweringTest, UnfollowableStepsRefuseByName) {
  bindView("v", "{ d.1 <=> d.priority }");
  expectRefusal("$v/+d.1[./value() = \"high\"]", "predicate");
  // first() is not compiled to Vortex at all, so its own refusal would come
  // before the view's; a user function is compiled for plain cells and is
  // what refuses here.
  expectRefusal("def f($x) := 1; $v/+d.1/f()", "function f()");
  expectRefusal("$v/+d.1/+d.1{*}", "projection");
  expectRefusal("$v/+d.1!keep", "yield mode");
}

TEST_F(VQLDynamicViewLoweringTest, CellsReachedThroughAViewAreItsHandles) {
  // They used to be plain cells, so a path ending in a step refused: a later
  // step from one would have walked it without the view's rules. Each is a
  // handle of the same view now, so they may be returned, bound and looped.
  bindView("v", "{ d.1 <=> d.priority }");
  EXPECT_EQ(textsOf("$v/+d.1"), "high,urgent");
  EXPECT_EQ(textsOf("let $x := $v/+d.1 return $x"), "high,urgent");
  EXPECT_EQ(textsOf("for $c in $v/+d.1 return $c/+d.1/value()"), "urgent");
}

TEST_F(VQLDynamicViewLoweringTest, HandlesAreLoopedAndPassedButNotAdded) {
  bindView("v", "{ d.1 <=> d.priority }");
  EXPECT_EQ(textsOf("for $c in $v return $c/+d.1/value()"), "high,urgent");
  EXPECT_EQ(textsOf("def f($c) := $c/+d.1/value(); f($v)"), "high,urgent");
  expectRefusal("let $s := $v + 1 return $s", "dynamic view");
}

TEST_F(VQLDynamicViewLoweringTest, AHandleIsResolvableWithoutATableEntry) {
  bindView("v", "{ d.1 <=> d.priority }");
  const auto handle = engine.getVariable("v");
  EXPECT_EQ(engine.shapeCount(), 0u);
  // A handle is a cell the caller keeps, so it stays resolvable after a later
  // query rebinds the variable: its source and view are in its own cells.
  (void)engine.execute("let $v := 1 return $v");
  EXPECT_EQ(engine.shapeCount(), 0u);
  engine.setVariable("v", handle);
  EXPECT_EQ(textsOf("$v/+d.1/value()"), "high,urgent");
}

TEST_F(VQLDynamicViewLoweringTest, ProgramIsReleasedAfterReadsAndProjections) {
  zigzag::vortex::VortexVM vm(engine.core());
  xanadu::vql::QueryExecutor executor{engine, vm};
  // The first projection names the marker dimension, which the session
  // keeps, so only that run retains its program.
  const auto warm = executor.execute("$task{ d.1 <=> d.priority }");
  ASSERT_TRUE(warm) << warm.error().message;
  EXPECT_TRUE(executor.programRetainedBecause());
  const auto cells = arena.cellCount();
  const auto view  = executor.execute("$task{ d.1 <=> d.priority }");
  ASSERT_TRUE(view) << view.error().message;
  EXPECT_FALSE(executor.programRetainedBecause())
      << executor.programRetainedBecause().value_or("");
  // The view, its reference to itself, those to its source and its shape and
  // the two epoch witnesses; then the shape with its own reference to itself
  // and witness, and eight cells for its one rule.
  EXPECT_EQ(arena.cellCount(), cells + 17);
  engine.setVariable("v", *view);
  const auto read = executor.execute("$v/+d.1/value()");
  ASSERT_TRUE(read) << read.error().message;
  EXPECT_FALSE(executor.programRetainedBecause())
      << executor.programRetainedBecause().value_or("");
  const auto created = executor.execute("$v/+d.1%\"x\"");
  ASSERT_TRUE(created) << created.error().message;
  ASSERT_TRUE(executor.programRetainedBecause());
  EXPECT_THAT(*executor.programRetainedBecause(),
              testing::HasSubstr("existed before"));
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

TEST_F(VQLDynamicViewLoweringTest, APredicateOnTheHandleAnchorRefuses) {
  bindView("v", "{ d.1 <=> d.priority }");
  // Without the refusal both answered [] and could not be told apart.
  expectRefusal("$v[./value() = \"task\"]/+d.1/value()", "dynamic view handle");
  expectRefusal("$v[./value() = \"nope\"]/+d.1/value()", "dynamic view handle");
}

TEST_F(VQLDynamicViewLoweringTest, ACellCreatedThroughAViewIsItsHandle) {
  bindView("v", "{ d.1 <=> d.fresh }");
  const auto made = engine.execute("$v/+d.1%\"made\"");
  ASSERT_EQ(made.size(), 1u);
  engine.setVariable("n", made);
  EXPECT_EQ(arena.textOf(made.front()), "made");
  // It was a plain cell that a later step refused; it is a handle of the same
  // view now, so the step goes on through the view (nothing is behind it).
  EXPECT_TRUE(engine.execute("$n/+d.1/value()").empty());
  EXPECT_EQ(textOf("$task/+d.fresh/value()"), "made");
}

TEST_F(VQLDynamicViewLoweringTest, AHandleOfAnotherEngineStepsAndLoops) {
  // The handle holds its own view, so another engine over the same core reads
  // it without a table.
  VQLEngine other{engine.core()};
  other.setVariable("task", source);
  const auto view = other.execute("$task{ d.1 <=> d.priority }");
  ASSERT_EQ(view.size(), 1u);
  engine.setVariable("v", view);
  EXPECT_EQ(textsOf("$v/+d.1/value()"), "high,urgent");
  EXPECT_EQ(textsOf("for $c in $v return $c/+d.1/value()"), "high,urgent");
}

TEST_F(VQLDynamicViewLoweringTest, AHandleHeldAfterClearVariablesStillSteps) {
  const auto view = engine.execute("$task{ d.1 <=> d.priority }");
  ASSERT_EQ(view.size(), 1u);
  engine.clearVariables();
  engine.setVariable("task", source);
  engine.setVariable("v", view);
  EXPECT_EQ(textsOf("$v/+d.1/value()"), "high,urgent");
}

TEST_F(VQLDynamicViewLoweringTest, ValueThroughAHandleReadsTheLiveSource) {
  bindView("v", "{ d.1 <=> d.priority }");
  EXPECT_EQ(textOf("$v/value()"), "task");
  engine.execute("$task/value(\"renamed\")");
  EXPECT_EQ(textOf("$v/value()"), "renamed");
  // The handle's own text is the snapshot taken at projection time.
  EXPECT_EQ(arena.textOf(engine.getVariable("v").front()), "task");
}

TEST_F(VQLDynamicViewLoweringTest, AShapeVariableCarriesAPivotIntoAView) {
  const auto view =
      engine.execute("let $s := { d.1 <=> d.priority } return $task{ $s }");
  ASSERT_EQ(view.size(), 1u);
  EXPECT_NE(view.front(), source);
  engine.setVariable("v", view);
  EXPECT_EQ(textsOf("$v/+d.1/value()"), "high,urgent");
}

TEST_F(VQLDynamicViewLoweringTest, PivotRefusesInApplyShapeNamingTheForm) {
  expectRefusal("weave { apply_shape($task, { d.1 <=> d.priority }) }",
                "pivot, computed-dimension");
}

} // namespace
