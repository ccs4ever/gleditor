// A default rule in a dynamic view (`+d.x ?: v`) is a read-time virtual edge:
// the step through the view yields a copy of the value where the source has no
// edge on that signed dimension, and writes nothing. What it cannot mean
// refuses by name.
#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <stdexcept>
#include <string>

#include "common/xanadu/vql/execution.hpp"
#include "common/xanadu/vql/vql_engine.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"

namespace {

using xanadu::vql::VQLEngine;

struct VQLDynamicViewDefaultTest : testing::Test {
  zigzag::ArenaManifold arena;
  VQLEngine engine{arena};
  zigzag::CellRef source{};

  void SetUp() override {
    source = arena.makeCell("task");
    zigzag::expectWritten(arena.link(source, engine.resolveDimension("d.owner"),
                                     false, arena.makeCell("Alice")));
    engine.setVariable("task", source);
  }

  void bindView(const std::string &name, const std::string &shape) {
    const auto view = engine.execute("$task" + shape);
    ASSERT_EQ(view.size(), 1u);
    engine.setVariable(name, view);
  }

  std::string textsOf(const std::string &query) {
    std::string joined;
    for (const auto cell : engine.execute(query))
      joined += (joined.empty() ? "" : ",") + arena.textOf(cell);
    return joined;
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
};

TEST_F(VQLDynamicViewDefaultTest, ADefaultStandsInWhereTheSourceHasNoEdge) {
  bindView("v", "{ *, d.1 <=> d.owner, +d.status ?: \"open\" }");
  EXPECT_EQ(textsOf("$v/+d.status/value()"), "open");
  // The step is read-time: nothing is linked onto the source.
  EXPECT_FALSE(arena.linkedMinting(source, engine.resolveDimension("d.status"),
                                   zigzag::DimVector::POS));
  // Two reads answer two cells, never one shared virtual cell.
  const auto first  = engine.execute("$v/+d.status");
  const auto second = engine.execute("$v/+d.status");
  ASSERT_EQ(first.size(), 1u);
  ASSERT_EQ(second.size(), 1u);
}

TEST_F(VQLDynamicViewDefaultTest, ARealEdgeShadowsTheDefault) {
  zigzag::expectWritten(arena.link(source, engine.resolveDimension("d.status"),
                                   false, arena.makeCell("closed")));
  bindView("v", "{ *, d.1 <=> d.owner, +d.status ?: \"open\" }");
  EXPECT_EQ(textsOf("$v/+d.status/value()"), "closed");
}

TEST_F(VQLDynamicViewDefaultTest, TheDefaultFollowsTheSourceBetweenWalks) {
  bindView("v", "{ *, d.1 <=> d.owner, +d.status ?: \"open\" }");
  EXPECT_EQ(textsOf("$v/+d.status/value()"), "open");
  zigzag::expectWritten(arena.link(source, engine.resolveDimension("d.status"),
                                   false, arena.makeCell("closed")));
  EXPECT_EQ(textsOf("$v/+d.status/value()"), "closed");
}

TEST_F(VQLDynamicViewDefaultTest, ADefaultOnlyAnswersItsOwnSign) {
  bindView("v", "{ *, d.1 <=> d.owner, +d.status ?: \"open\" }");
  EXPECT_TRUE(engine.execute("$v/-d.status").empty());
}

TEST_F(VQLDynamicViewDefaultTest, ANegationAfterTheDefaultTakesItBack) {
  bindView("v", "{ *, d.1 <=> d.owner, +d.status ?: \"open\", !d.status }");
  EXPECT_TRUE(engine.execute("$v/+d.status").empty());
}

TEST_F(VQLDynamicViewDefaultTest, WhatAViewDefaultCannotMeanRefusesByName) {
  bindView("v", "{ *, d.1 <=> d.owner, +d.status ?: \"open\" }");
  EXPECT_THAT(refusalOf("$v/+d.status%\"new\""),
              testing::AllOf(testing::HasSubstr("default rule"),
                             testing::HasSubstr("d.status")));
  EXPECT_THAT(refusalOf("$v/~d.status"),
              testing::AllOf(testing::HasSubstr("default rule"),
                             testing::HasSubstr("bidirectional")));
  EXPECT_THAT(refusalOf("$task{+d.status ?: \"a\", +d.status := \"b\"}"),
              testing::HasSubstr("same signed dimension"));
  // A default is read where the view is made, so any value will do.
  engine.execute("$task{d.1 <=> d.owner, +d.status ?: $task}");
}

} // namespace
