/**
 * @file vql_lambda_step_test.cpp
 * @brief Unit tests for VQL Iteration 2: Anonymous Lambdas, Destructuring,
 * Block Bodies, and Defs.
 */
#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include "common/xanadu/multi_store.hpp"
#include "common/xanadu/vql/vql_engine.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"
#include "common/xanadu/zigzag/query_scalar.hpp"

namespace {

using namespace xanadu::vql;
using zigzag::DimVector;

TEST(VQLLambdaStepTest, AnonymousLambdaStepDirectMapping) {
  zigzag::ArenaManifold arena;
  zigzag::vortex::VortexCore core(arena);
  VQLEngine engine(core);

  zigzag::DimRef dItems = engine.resolveDimension("d.items");
  zigzag::DimRef dTag   = engine.resolveDimension("d.tag");

  zigzag::CellRef item1 = arena.makeCell("Item1");
  zigzag::CellRef tag1  = arena.makeCell("Alpha");
  EXPECT_TRUE(arena.link(core.home(), dItems, DimVector::POS, item1));
  EXPECT_TRUE(arena.link(item1, dTag, DimVector::POS, tag1));

  zigzag::CellRef item2 = arena.makeCell("Item2");
  zigzag::CellRef tag2  = arena.makeCell("Beta");
  EXPECT_TRUE(arena.link(item1, dItems, DimVector::POS, item2));
  EXPECT_TRUE(arena.link(item2, dTag, DimVector::POS, tag2));

  // Direct anonymous lambda step using context dot:
  auto res = engine.execute("##/+d.items / \\(.) ./+d.tag");
  ASSERT_EQ(res.size(), 2u);
  EXPECT_EQ(res[0], tag1);
  EXPECT_EQ(res[1], tag2);
}

TEST(VQLLambdaStepTest, DestructuringParameterMatchingAndFiltering) {
  zigzag::ArenaManifold arena;
  zigzag::vortex::VortexCore core(arena);
  VQLEngine engine(core);

  zigzag::DimRef dItems = engine.resolveDimension("d.items");
  zigzag::DimRef dScore = engine.resolveDimension("d.score");

  // Item 1 has score 95
  zigzag::CellRef item1  = arena.makeCell("Item1");
  zigzag::CellRef score1 = arena.makeCell("95");
  EXPECT_TRUE(arena.link(core.home(), dItems, DimVector::POS, item1));
  EXPECT_TRUE(arena.link(item1, dScore, DimVector::POS, score1));

  // Item 2 has NO score linked
  zigzag::CellRef item2 = arena.makeCell("Item2");
  EXPECT_TRUE(arena.link(item1, dItems, DimVector::POS, item2));

  // Item 3 has score 42
  zigzag::CellRef item3  = arena.makeCell("Item3");
  zigzag::CellRef score3 = arena.makeCell("42");
  EXPECT_TRUE(arena.link(item2, dItems, DimVector::POS, item3));
  EXPECT_TRUE(arena.link(item3, dScore, DimVector::POS, score3));

  // Destructuring pattern: \({ ., +d.score: $s }) $s
  // Item 2 must be filtered out because it does not match +d.score!
  auto res = engine.execute("##/+d.items / \\({ ., +d.score: $s }) $s");
  ASSERT_EQ(res.size(), 2u);
  EXPECT_EQ(res[0], score1);
  EXPECT_EQ(res[1], score3);
}

TEST(VQLLambdaStepTest, LambdaBlockBodyExecution) {
  zigzag::ArenaManifold arena;
  zigzag::vortex::VortexCore core(arena);
  VQLEngine engine(core);

  zigzag::DimRef dItems = engine.resolveDimension("d.items");
  zigzag::DimRef dPrice = engine.resolveDimension("d.price");

  zigzag::CellRef item1  = arena.makeCell("Book");
  zigzag::CellRef price1 = arena.makeCell("100");
  EXPECT_TRUE(arena.link(core.home(), dItems, DimVector::POS, item1));
  EXPECT_TRUE(arena.link(item1, dPrice, DimVector::POS, price1));

  // Lambda with statement block body:
  auto res = engine.execute(
      "##/+d.items / \\($item) { let $p := $item/+d.price; return $p; }");
  ASSERT_EQ(res.size(), 1u);
  EXPECT_EQ(res[0], price1);
}

TEST(VQLLambdaStepTest, UserDefinedFunctionWithDefaultsAndUFCS) {
  zigzag::ArenaManifold arena;
  zigzag::vortex::VortexCore core(arena);
  VQLEngine engine(core);

  zigzag::DimRef dItems = engine.resolveDimension("d.items");
  zigzag::DimRef dTag   = engine.resolveDimension("d.tag");

  zigzag::CellRef item1 = arena.makeCell("Book");
  zigzag::CellRef tag1  = arena.makeCell("SciFi");
  EXPECT_TRUE(arena.link(core.home(), dItems, DimVector::POS, item1));
  EXPECT_TRUE(arena.link(item1, dTag, DimVector::POS, tag1));

  // UDF with UFCS:
  const std::string script = R"(
    def pure get_tag($c) := $c/+d.tag;
    ##/+d.items/get_tag()
  )";
  auto res                 = engine.execute(script);
  ASSERT_EQ(res.size(), 1u);
  EXPECT_EQ(res[0], tag1);
}

TEST(VQLLambdaStepTest, UserDefinedFunctionBlockBodyAndWeave) {
  zigzag::ArenaManifold arena;
  zigzag::vortex::VortexCore core(arena);
  VQLEngine engine(core);

  zigzag::DimRef dItems = engine.resolveDimension("d.items");
  zigzag::CellRef item1 = arena.makeCell("RawData");
  EXPECT_TRUE(arena.link(core.home(), dItems, DimVector::POS, item1));

  const std::string script = R"(
    def weave annotate($c, $tag) := {
      weave apply_shape($c, {*, +d.status => $tag});
      return $c;
    };
    annotate(##/+d.items[1], "processed")
  )";

  auto res = engine.execute(script);
  ASSERT_EQ(res.size(), 1u);
  EXPECT_EQ(res[0], item1);

  // Verify link was created along +d.status
  zigzag::DimRef dStatus = engine.resolveDimension("d.status");
  const auto statusCell  = arena.linkedMinting(item1, dStatus, DimVector::POS);
  ASSERT_TRUE(statusCell);
  EXPECT_EQ(arena.textOf(*statusCell), "processed");
}

TEST(VQLLambdaStepTest, UserDefinedFunctionWithDefaultParameters) {
  zigzag::ArenaManifold arena;
  zigzag::vortex::VortexCore core(arena);
  VQLEngine engine(core);

  const std::string scriptDef = R"(
    def pure get_prefix($c, $prefix := "tag:") := $prefix;
    get_prefix("alpha")
  )";
  auto res1                   = engine.execute(scriptDef);
  ASSERT_EQ(res1.size(), 1u);
  EXPECT_EQ(arena.textOf(res1[0]), "tag:");

  const std::string scriptOverride = R"(
    def pure get_prefix($c, $prefix := "tag:") := $prefix;
    get_prefix("alpha", "custom:")
  )";
  auto res2                        = engine.execute(scriptOverride);
  ASSERT_EQ(res2.size(), 1u);
  EXPECT_EQ(arena.textOf(res2[0]), "custom:");
}

TEST(VQLLambdaStepTest, UserDefinedFunctionDestructuringParameter) {
  zigzag::ArenaManifold arena;
  zigzag::vortex::VortexCore core(arena);
  VQLEngine engine(core);

  zigzag::DimRef dItems = engine.resolveDimension("d.items");
  zigzag::DimRef dTitle = engine.resolveDimension("d.title");

  zigzag::CellRef item1  = arena.makeCell("Item1");
  zigzag::CellRef title1 = arena.makeCell("Nelsonian Hypertext");
  EXPECT_TRUE(arena.link(core.home(), dItems, DimVector::POS, item1));
  EXPECT_TRUE(arena.link(item1, dTitle, DimVector::POS, title1));

  const std::string script = R"(
    def pure get_title({ ., +d.title: $t }) := $t;
    ##/+d.items/get_title()
  )";
  auto res                 = engine.execute(script);
  ASSERT_EQ(res.size(), 1u);
  EXPECT_EQ(res[0], title1);
}

TEST(VQLLambdaStepTest, MissingCurrentCellDoesNotBecomeCellZero) {
  zigzag::ArenaManifold arena;
  zigzag::vortex::VortexCore core(arena);
  VQLEngine engine(core);

  const zigzag::CellRef outer = arena.makeCell("outer binding");
  engine.setVariable("x", outer);

  const auto lambdaResult = engine.execute(R"(
    let $f := \($x) $x;
    return $f
  )");
  // Returning a lambda now yields its graph value without applying it to an
  // absent current cell or rebinding the outer variable.
  ASSERT_EQ(lambdaResult.size(), 1u);
  EXPECT_NE(lambdaResult.front(), zigzag::noCell);
  EXPECT_EQ(
      zigzag::classifyRuntimeObjectRoot(arena, lambdaResult.front(),
                                        core.dims().runtimeObjectClaim.value()),
      zigzag::RuntimeObjectClaimResult::Claimed);
  EXPECT_EQ(engine.getVariable("x"), (std::vector<zigzag::CellRef>{outer}));

  engine.setVariable("value", outer);
  EXPECT_TRUE(
      engine.execute("let $value := ##/d.absent; return $value").empty());
  EXPECT_TRUE(engine.getVariable("value").empty());

  const auto emptyValue = engine.execute(R"(let $value := ""; return $value)");
  ASSERT_EQ(emptyValue.size(), 1u);
  EXPECT_EQ(arena.textOf(emptyValue.front()), "");

  const auto countResult = engine.execute("##/d.absent/count()");
  ASSERT_EQ(countResult.size(), 1u);
  EXPECT_EQ(arena.asInt64(countResult.front()), 0);

  const zigzag::DimRef dItems = engine.resolveDimension("d.items");
  const zigzag::CellRef item  = arena.makeCell("item");
  ASSERT_TRUE(arena.link(core.home(), dItems, DimVector::POS, item));
  EXPECT_TRUE(engine.execute("for $item in ##/d.items where false return $item")
                  .empty());
  EXPECT_EQ(engine.execute("for $item in ##/d.items where true return $item"),
            (std::vector<zigzag::CellRef>{item}));
  EXPECT_TRUE(
      engine
          .execute(
              R"(for $item in ##/d.items where $item/d.absent = "" return $item)")
          .empty());

  engine.setVariable("missing", std::vector<zigzag::CellRef>{});
  const auto missingContains =
      engine.execute(R"(##/d.items/contains("item", $missing))");
  ASSERT_EQ(missingContains.size(), 1u);
  EXPECT_EQ(arena.asBool(missingContains.front()), false);
  const auto emptyNeedle = engine.execute(R"(##/d.items/contains("item", ""))");
  ASSERT_EQ(emptyNeedle.size(), 1u);
  EXPECT_EQ(arena.asBool(emptyNeedle.front()), true);
}

TEST(VQLLambdaStepTest, ZeroFalseAndEmptyStringRemainValues) {
  zigzag::ArenaManifold arena;
  zigzag::vortex::VortexCore core(arena);
  VQLEngine engine(core);

  const auto zero = engine.execute("let $value := 0; return $value");
  ASSERT_EQ(zero.size(), 1u);
  EXPECT_EQ(arena.asInt64(zero.front()), 0);

  const auto boolean = engine.execute("let $value := false; return $value");
  ASSERT_EQ(boolean.size(), 1u);
  EXPECT_EQ(arena.asBool(boolean.front()), false);

  const auto empty = engine.execute(R"(let $value := ""; return $value)");
  ASSERT_EQ(empty.size(), 1u);
  EXPECT_EQ(arena.textOf(empty.front()), "");
}

} // namespace
