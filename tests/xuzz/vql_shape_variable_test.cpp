// Q-SHAPEVAR: shape-valued variables, arguments and function results. A shape
// is syntax, so every one of these resolves while the query is compiled and
// lands on the static projection paths; nothing here asks the VM to hold one.
#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <stdexcept>
#include <string>

#include "common/xanadu/vql/contracts.hpp"
#include "common/xanadu/vql/vql_engine.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"

namespace {

using xanadu::vql::TypeContractError;
using xanadu::vql::VQLEngine;
using zigzag::DimVector;

/// Home carries one neighbour on each of three dimensions, so a projection's
/// effect is read off which of them are still linked.
struct VQLShapeVariableTest : testing::Test {
  zigzag::ArenaManifold arena;
  zigzag::vortex::VortexCore core{arena};
  VQLEngine engine{core};
  zigzag::DimRef keepDim = engine.resolveDimension("d.keep");
  zigzag::DimRef dropDim = engine.resolveDimension("d.drop");
  zigzag::DimRef tagDim  = engine.resolveDimension("d.tag");

  void SetUp() override {
    for (const auto dimension : {keepDim, dropDim, tagDim})
      ASSERT_TRUE(arena.link(core.home(), dimension, DimVector::POS,
                             arena.makeCell("neighbour")));
  }

  [[nodiscard]] bool linked(const zigzag::DimRef dimension) const {
    return arena.linked(core.home(), dimension, DimVector::POS).has_value();
  }

  std::string refusalOf(const std::string &query) {
    try {
      (void)engine.execute(query);
    } catch (const std::runtime_error &error) {
      return error.what();
    }
    ADD_FAILURE() << "expected a refusal: " << query;
    return {};
  }
};

TEST_F(VQLShapeVariableTest, VariableBoundAndUsedInOneQuery) {
  ASSERT_EQ(engine.execute("let $s := { +d.keep } return ##{ $s }").front(),
            core.home());
  EXPECT_TRUE(linked(keepDim));
  EXPECT_FALSE(linked(dropDim));
  EXPECT_FALSE(linked(tagDim));
}

TEST_F(VQLShapeVariableTest, VariableBoundThenUsedInALaterExecute) {
  const auto handle = engine.execute("let $s := { +d.keep } return $s");
  ASSERT_EQ(handle.size(), 1u);
  EXPECT_EQ(engine.getVariable("s"), handle);
  EXPECT_EQ(engine.shapeCount(), 1u);

  ASSERT_EQ(engine.execute("##{ $s }").front(), core.home());
  EXPECT_TRUE(linked(keepDim));
  EXPECT_FALSE(linked(dropDim));
}

TEST_F(VQLShapeVariableTest, FunctionResultNamedInsideAShape) {
  ASSERT_EQ(
      engine.execute("def keep_shape() := { +d.keep }; ##{ keep_shape() }")
          .front(),
      core.home());
  EXPECT_TRUE(linked(keepDim));
  EXPECT_FALSE(linked(dropDim));
}

TEST_F(VQLShapeVariableTest, ShapePassedAsAFunctionArgument) {
  ASSERT_EQ(
      engine.execute("def mask($m) := ##{ $m }; mask({ +d.keep })").front(),
      core.home());
  EXPECT_TRUE(linked(keepDim));
  EXPECT_FALSE(linked(dropDim));
}

TEST_F(VQLShapeVariableTest, ShapeVariablePassedAsAFunctionArgument) {
  ASSERT_EQ(engine
                .execute("def mask($m) := ##{ $m }; "
                         "let $s := { +d.tag } return mask($s)")
                .front(),
            core.home());
  EXPECT_TRUE(linked(tagDim));
  EXPECT_FALSE(linked(keepDim));
}

TEST_F(VQLShapeVariableTest, ShapeFunctionTakingAShapeArgument) {
  ASSERT_EQ(engine
                .execute("def wider($s) := { $s, +d.tag }; "
                         "let $k := { +d.keep } return ##{ wider($k) }")
                .front(),
            core.home());
  EXPECT_TRUE(linked(keepDim));
  EXPECT_TRUE(linked(tagDim));
  EXPECT_FALSE(linked(dropDim));
}

TEST_F(VQLShapeVariableTest, NestedShapeLiteralInsideAShape) {
  ASSERT_EQ(engine.execute("let $a := { +d.keep } return ##{ $a, { +d.tag } }")
                .front(),
            core.home());
  EXPECT_TRUE(linked(keepDim));
  EXPECT_TRUE(linked(tagDim));
  EXPECT_FALSE(linked(dropDim));
}

TEST_F(VQLShapeVariableTest, TwoVariablesConcatenateRightMostRuleWins) {
  ASSERT_EQ(engine
                .execute("let $a := { +d.keep, +d.tag }; "
                         "let $b := { !d.tag }; return ##{ $a, $b }")
                .front(),
            core.home());
  EXPECT_TRUE(linked(keepDim));
  EXPECT_FALSE(linked(tagDim));
  EXPECT_FALSE(linked(dropDim));
}

TEST_F(VQLShapeVariableTest, ShapeVariableInProjectAndApplyShape) {
  const auto kept =
      engine.execute("let $s := { +d.keep } return project(##, $s)");
  ASSERT_EQ(kept.size(), 1u);
  // project() answers a copy and leaves home untouched.
  EXPECT_TRUE(linked(dropDim));
  EXPECT_TRUE(linked(keepDim));

  ASSERT_EQ(engine
                .execute("def pick() := { +d.keep }; "
                         "apply_shape(##, pick())")
                .front(),
            core.home());
  EXPECT_FALSE(linked(dropDim));
  EXPECT_TRUE(linked(keepDim));
}

TEST_F(VQLShapeVariableTest, ShapeInAVariableKeepsItsOwnWildcardOrder) {
  ASSERT_EQ(engine.execute("let $s := { !*, +d.keep } return ##{ +d.tag, $s }")
                .front(),
            core.home());
  EXPECT_TRUE(linked(keepDim));
  EXPECT_FALSE(linked(tagDim));
}

TEST_F(VQLShapeVariableTest, SelfReferenceIsRefusedByName) {
  EXPECT_THROW(engine.execute("let $a := { $a } return ##{ $a }"),
               TypeContractError);
}

TEST_F(VQLShapeVariableTest, MutuallyRecursiveShapeFunctionsAreRefusedByName) {
  EXPECT_THAT(refusalOf("def a() := { b() }; def b() := { a() }; "
                        "##{ a() }"),
              testing::HasSubstr("shape"));
  EXPECT_THAT(
      refusalOf("def a() := { b() }; def b() := { a() }; "
                "##{ a() }"),
      testing::AnyOf(testing::HasSubstr("'a'"), testing::HasSubstr("'b'")));
}

TEST_F(VQLShapeVariableTest, UnboundVariableKeepsTheTypeContractError) {
  EXPECT_THROW(engine.execute("##{ $missing }"), TypeContractError);
  EXPECT_THROW(engine.execute("##{ $a, +d.keep }"), TypeContractError);
}

TEST_F(VQLShapeVariableTest, ShapeVariableWhereAValueIsExpectedIsRefused) {
  // Written inline the compiler still knows the operand is a shape handle.
  EXPECT_THAT(refusalOf("let $s := { +d.keep }; let $x := $s + 1; return $x"),
              testing::AllOf(testing::HasSubstr("shape value"),
                             testing::HasSubstr("'+'")));
  // A call handed a shape is compiled inline (Q-SHAPEPRED), so the same
  // refusal is reached at compile time rather than from the VM.
  EXPECT_THAT(refusalOf("def pure add($l: Any, $r: Any): Any := $l + $r; "
                        "let $s := { +d.keep } return add($s, 1)"),
              testing::AllOf(testing::HasSubstr("shape value"),
                             testing::HasSubstr("'+'")));
}

TEST_F(VQLShapeVariableTest, VariableHoldingAScalarIsNotAShape) {
  const auto message = refusalOf("let $n := 3 return ##{ $n }");
  EXPECT_THAT(message, testing::HasSubstr("not statically known"));
  EXPECT_THAT(message, testing::HasSubstr("$n"));
}

TEST_F(VQLShapeVariableTest,
       PivotAndComputedRulesInAVariableKeepTheirRefusals) {
  // A pivot is a dynamic view (Q-VIEW-A): a variable's shape expands into it.
  // V12: ## is a source known at run time, which a pivot view now takes.
  EXPECT_EQ(
      engine.execute("let $s := { d.1 <=> d.priority } return ##{ $s }").size(),
      1u);
  // Q-VIEW-B: a computed rule is a view too, so ## refuses the same way.
  EXPECT_THAT(refusalOf("let $s := { +d.label := ./value() } return ##{ $s }"),
              testing::HasSubstr("dynamic view over a source computed at run "
                                 "time"));
  // A computed rule whose expression is not static still refuses by name.
  EXPECT_THAT(refusalOf("let $s := { +d.label := $x/value() } return ##{ $s }"),
              testing::HasSubstr("computed dimension 'd.label'"));
  EXPECT_EQ(
      engine.execute("def p() := { d.1 <=> d.priority }; ##{ p() }").size(),
      1u);
}

TEST_F(VQLShapeVariableTest, ShapeOfAnotherEngineIsNotStaticallyKnown) {
  const auto handle = engine.execute("let $s := { +d.keep } return $s");
  ASSERT_EQ(handle.size(), 1u);

  VQLEngine other{core};
  other.setVariable("s", handle);
  EXPECT_EQ(other.shapeCount(), 0u);
  EXPECT_THAT([&] { (void)other.execute("##{ $s }"); },
              testing::ThrowsMessage<std::runtime_error>(
                  testing::HasSubstr("not statically known")));
  EXPECT_TRUE(linked(dropDim));
}

TEST_F(VQLShapeVariableTest, FailedQueryLeavesNoHalfRegisteredShape) {
  EXPECT_ANY_THROW(engine.execute(
      "let $s := { +d.keep }; let $t := $nosuch + 1; return $t"));
  EXPECT_EQ(engine.shapeCount(), 0u);
  EXPECT_TRUE(engine.getVariable("s").empty());
  EXPECT_THROW(engine.execute("##{ $s }"), TypeContractError);
}

TEST_F(VQLShapeVariableTest, ClearVariablesDropsTheTable) {
  (void)engine.execute("let $s := { +d.keep } return $s");
  ASSERT_EQ(engine.shapeCount(), 1u);
  engine.clearVariables();
  EXPECT_EQ(engine.shapeCount(), 0u);
  EXPECT_THROW(engine.execute("##{ $s }"), TypeContractError);
}

TEST_F(VQLShapeVariableTest, RepeatedQueriesOverHeldShapesHaveAFixedFootprint) {
  constexpr int rounds = 25;
  // A rebound variable leaves the cell it held behind, whatever it held, and
  // that is the baseline a shape must not add to: a shape written again that
  // the session already holds is the handle it holds (RECLAIM R-E), so
  // repeating the query leaves no cells of its own however many rounds run.
  (void)engine.execute("let $n := 1 return $n");
  const auto scalarBefore = arena.cellCount();
  for (int round = 0; round < rounds; ++round)
    (void)engine.execute("let $n := 1 return $n");
  const auto scalarGrowth = arena.cellCount() - scalarBefore;

  const std::string holdsBoth =
      "let $s := { +d.keep }; let $t := { +d.tag: { +d.n: 7 } } return $s";
  (void)engine.execute(holdsBoth);
  ASSERT_EQ(engine.shapeCount(), 2u);
  const auto shapeBefore = arena.cellCount();
  for (int round = 0; round < rounds; ++round) (void)engine.execute(holdsBoth);
  const auto shapeGrowth = arena.cellCount() - shapeBefore;
  EXPECT_LE(shapeGrowth, scalarGrowth);
  // The footprint does not depend on the number of rounds.
  for (int round = 0; round < 4 * rounds; ++round)
    (void)engine.execute(holdsBoth);
  EXPECT_LE(arena.cellCount() - shapeBefore, 5 * scalarGrowth);
  // The table is bounded by the shapes a variable or a result still names,
  // not by the queries run.
  EXPECT_EQ(engine.shapeCount(), 2u);

  (void)engine.execute("let $s := 1; let $t := 2 return $s");
  EXPECT_EQ(engine.shapeCount(), 0u);
}

TEST_F(VQLShapeVariableTest,
       DistinctShapesPerQueryGrowByTheirCellsBelowTheTrigger) {
  // The per-query regression check (RECLAIM R0): each query here writes a shape
  // the session has not held, so nothing is interned, and the one it rebinds
  // away from leaves its cells in the middle of the arena where no mark spans
  // them. Until the arena has grown by the collection trigger that is a rate:
  // a handle, its field and its witness, five cells for its one rule and one
  // for its literal target. The bound above the trigger is the footprint test
  // below.
  constexpr int rounds                              = 25;
  constexpr std::size_t cellsOfOneTargetedRuleShape = 1 + 2 + 5 + 1;
  (void)engine.execute("let $n := 1 return $n");
  const auto scalarBefore = arena.cellCount();
  for (int round = 0; round < rounds; ++round)
    (void)engine.execute("let $n := 1 return $n");
  const auto scalarGrowth = arena.cellCount() - scalarBefore;

  (void)engine.execute("let $s := { +d.n: 0 } return $s");
  const auto shapeBefore = arena.cellCount();
  for (int round = 1; round <= rounds; ++round)
    (void)engine.execute("let $s := { +d.n: " + std::to_string(round) +
                         " } return $s");
  EXPECT_LE(arena.cellCount() - shapeBefore,
            scalarGrowth + rounds * cellsOfOneTargetedRuleShape);
  EXPECT_EQ(engine.shapeCount(), 1u);
}

TEST_F(VQLShapeVariableTest, DistinctShapesPerQueryHaveABoundedFootprint) {
  // RECLAIM R-C turns the rate above into a bound: the arena is held to the
  // live set plus the trigger, however many queries ran.
  constexpr std::size_t trigger                     = 40;
  constexpr std::size_t cellsOfOneTargetedRuleShape = 1 + 2 + 5 + 1;
  engine.setShapeLimits({.reclaimTriggerCells = trigger});
  (void)engine.execute("let $s := { +d.n: 0 } return $s");
  (void)engine.execute("let $s := { +d.n: 1 } return $s");
  const auto baseline = arena.cellCount();
  std::size_t peak    = 0;
  for (int round = 2; round < 2002; ++round) {
    (void)engine.execute("let $s := { +d.n: " + std::to_string(round) +
                         " } return $s");
    peak = std::max(peak, arena.cellCount());
  }
  EXPECT_LE(peak, baseline + trigger + 2 * cellsOfOneTargetedRuleShape);
  EXPECT_EQ(engine.shapeCount(), 1u);
}

TEST_F(VQLShapeVariableTest, ShapeTableStillTracksTheShapesNamed) {
  (void)engine.execute("let $s := { +d.keep } return $s");
  EXPECT_EQ(engine.shapeCount(), 1u);
  (void)engine.execute("let $t := { +d.tag } return $t");
  EXPECT_EQ(engine.shapeCount(), 2u);
  (void)engine.execute("let $s := 1 return $s");
  EXPECT_EQ(engine.shapeCount(), 1u);
}

TEST_F(VQLShapeVariableTest,
       ProgramReleaseAfterAShapeVariableQueryKeepsTheHandle) {
  const auto handle = engine.execute("let $s := { +d.keep } return $s");
  ASSERT_EQ(handle.size(), 1u);
  // Returned handles are carried out of the released program: later queries
  // may mint cells without reusing the handle's slot for something else.
  for (int round = 0; round < 5; ++round)
    (void)engine.execute("let $x := 1 return $x");
  EXPECT_EQ(engine.shapeCount(), 1u);
  ASSERT_EQ(engine.execute("##{ $s }").front(), core.home());
  EXPECT_TRUE(linked(keepDim));
  EXPECT_FALSE(linked(dropDim));
}

} // namespace
