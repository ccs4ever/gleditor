/**
 * @file shape_view_test.cpp
 * @brief Views of a cell as std:shape makes them, held to the views VQL's
 *        braces make: what each step shows, what each routine that follows a
 *        cell sees, and what is refused by name.
 */
#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <format>
#include <string>
#include <string_view>
#include <vector>

#include "../support/vortex_abi_fixture.hpp"
#include "common/xanadu/vagent/compiler.hpp"
#include "common/xanadu/vagent/parser.hpp"
#include "common/xanadu/vortex/result_text.hpp"
#include "common/xanadu/vql/vql_engine.hpp"

namespace {

using testing::ElementsAre;
using testing::HasSubstr;
using testing::IsEmpty;
using zigzag::CellRef;
using zigzag::DimVector;

constexpr std::string_view kImports =
    "import \"std:shape\" (view, source, pivot, computed, has, lacks, "
    "fallback, wildcard, combine, has_value, reach, first, select, holds, "
    "apply, project, step, step_at, join, along, place, like); ";

/// A task, home's cell on d.task: its next task on d.next, what each spent on
/// d.spent, its priorities on d.priority, its owner on d.owner.
struct ShapeViewTest : testing::Test {
  test_support::AbiFixture abi;
  zigzag::vortex::VortexCore &core = abi.core;
  zigzag::ArenaManifold &arena     = abi.arena;
  xanadu::vql::VQLEngine engine{core};
  CellRef task{arena.makeCell("write")};

  CellRef put(const CellRef from, const std::string_view along,
              const CellRef to) {
    EXPECT_TRUE(
        arena.link(from, engine.resolveDimension(along), DimVector::POS, to));
    return to;
  }

  void SetUp() override {
    put(core.home(), "d.task", task);
    const auto next = put(task, "d.next", arena.makeCell("review"));
    put(next, "d.next", arena.makeCell("ship"));
    put(task, "d.spent", arena.makeScalarCell(std::int64_t{5}));
    put(next, "d.spent", arena.makeScalarCell(std::int64_t{2}));
    put(put(task, "d.priority", arena.makeCell("high")), "d.priority",
        arena.makeCell("urgent"));
    put(next, "d.priority", arena.makeCell("low"));
    put(task, "d.owner", arena.makeCell("ada"));
  }

  /// What @p query answers, as text; the refusal alone when there is one.
  std::vector<std::string> ask(const std::string_view query) {
    const auto found =
        engine.tryExecute(std::string{kImports} + std::string{query});
    if (!found) return {"error: " + found.error().message};
    std::vector<std::string> out;
    for (const CellRef cell : *found)
      out.push_back(zigzag::vortex::heldText(core, cell));
    return out;
  }
  std::string refusal(const std::string_view query) {
    const auto found = ask(query);
    return found.size() == 1 && found.front().starts_with("error: ")
               ? found.front()
               : "no refusal";
  }
};

/// A shape in VQL's braces, and as the library's routines make it.
struct Pair {
  std::string_view braces;
  std::string_view routines;
};
constexpr Pair kShapes[]{
    {"{ d.1 <=> d.priority }", "pivot(\"d.1\", \"d.priority\")"},
    {"{ d.next <=> d.priority, *}",
     "combine(pivot(\"d.next\", \"d.priority\"), wildcard(\"*\"))"},
    {"{ +d.next, d.1 <=> d.next }",
     "combine(has(\"d.next\"), pivot(\"d.1\", \"d.next\"))"},
    {"{ !d.next, d.1 <=> d.next, * }",
     "combine(combine(lacks(\"d.next\"), pivot(\"d.1\", \"d.next\")), "
     "wildcard(\"*\"))"},
    {"{ *, !d.next, d.1 <=> d.owner }",
     "combine(combine(wildcard(\"*\"), lacks(\"d.next\")), pivot(\"d.1\", "
     "\"d.owner\"))"},
    {"{ !*, d.1 <=> d.spent }",
     "combine(wildcard(\"!*\"), pivot(\"d.1\", \"d.spent\"))"},
    {"{ +d.1 := ./+d.spent/value() }",
     "computed(\"d.1\", \\(.) ./+d.spent/value())"},
    {"{ +d.1 := ./+d.spent/value() + 1, +d.next }",
     "combine(computed(\"d.1\", \\(.) ./+d.spent/value() + 1), "
     "has(\"d.next\"))"},
    {"{ -d.1 := \"same\", * }",
     "combine(computed(\"-d.1\", \"same\"), wildcard(\"*\"))"},
    {"{ +d.1 ?: 9, d.owner <=> d.priority }",
     "combine(fallback(\"d.1\", 9), pivot(\"d.owner\", \"d.priority\"))"},
    {"{ +d.owner ?: \"none\", +d.next, d.1 <=> d.next }",
     "combine(combine(fallback(\"d.owner\", \"none\"), has(\"d.next\")), "
     "pivot(\"d.1\", \"d.next\"))"},
};

constexpr std::string_view kWalks[]{
    "+d.1",
    "-d.1",
    "+d.next",
    "-d.next",
    "+d.priority",
    "+d.owner",
    "+d.next/+d.1",
    "+d.next/-d.next",
    "+d.next[1]/+d.owner",
    "+d.1[1]/+d.next",
    "+d.1[-1]",
    "+d.next/+d.next[1]",
};

/// The walk @p walk as the call that makes it a path.
std::string pathOf(std::string_view walk) {
  std::string out;
  while (!walk.empty()) {
    const auto end = std::min(walk.find('/'), walk.size());
    auto step      = walk.substr(0, end);
    walk.remove_prefix(std::min(end + 1, walk.size()));
    std::string made;
    if (const auto at = step.find('['); at != step.npos) {
      // VQL counts places from 1 and from -1 at the end; the library counts
      // from 0 and from -1 at the end.
      const auto place =
          std::stoll(std::string{step.substr(at + 1, step.size() - at - 2)});
      made = std::format("step_at(\"{}\", {})", step.substr(0, at),
                         place > 0 ? place - 1 : place);
    } else
      made = std::format("step(\"{}\")", step);
    out = out.empty() ? made : "join(" + out + ", " + made + ")";
  }
  return out;
}

TEST_F(ShapeViewTest, AViewShowsWhatVqlsBracesShow) {
  for (const auto &[braces, routines] : kShapes)
    for (const auto walk : kWalks) {
      SCOPED_TRACE(std::format("{} /{}", braces, walk));
      const auto want =
          ask(std::format("##/+d.task{}/{}/value()", braces, walk));
      EXPECT_THAT(want, testing::Each(testing::AnyOf(
                            testing::Not(HasSubstr("error")),
                            // One of the cells has nothing to add to.
                            HasSubstr("VqlAdd expects exactly one"))));
      EXPECT_EQ(ask(std::format("let $v := view(##/+d.task, {}) return "
                                "$v/{}/value()",
                                routines, walk)),
                want);
      // The same walk as a value, by the library.
      EXPECT_EQ(ask(std::format("let $v := view(##/+d.task, {}); return "
                                "reach($v, {})",
                                routines, pathOf(walk))),
                want);
    }
}

TEST_F(ShapeViewTest, TheLastRuleAboutADimensionDecides) {
  const std::string_view owned = "has(\"d.next\")";
  const auto next              = [&](const std::string_view first,
                        const std::string_view then) {
    return ask(std::format("let $v := view(##/+d.task, combine({}, {})) "
                                                     "return $v/+d.next/value()",
                                        first, then));
  };
  constexpr std::string_view pivot  = "pivot(\"d.next\", \"d.priority\")";
  constexpr std::string_view answer = "computed(\"d.next\", 9)";
  EXPECT_THAT(next(pivot, owned), ElementsAre("review", "ship"));
  EXPECT_THAT(next(answer, owned), ElementsAre("review", "ship"));
  EXPECT_THAT(next(owned, pivot), ElementsAre("high", "urgent"));
  EXPECT_THAT(next(answer, pivot), ElementsAre("high", "urgent"));
  EXPECT_THAT(next(pivot, answer), ElementsAre("9"));
  EXPECT_THAT(next(pivot, "combine(lacks(\"d.next\"), has(\"d.next\"))"),
              ElementsAre("review", "ship"));
  EXPECT_THAT(next(pivot, "combine(wildcard(\"!*\"), has(\"d.next\"))"),
              ElementsAre("review", "ship"));
  // One that shows every link says nothing about this one, and a value for a
  // missing link goes with either.
  EXPECT_THAT(next(pivot, "wildcard(\"*\")"), ElementsAre("high", "urgent"));
  EXPECT_THAT(next(pivot, "fallback(\"d.next\", 1)"),
              ElementsAre("high", "urgent"));
}

TEST_F(ShapeViewTest, TheShapesOfOneMakerAreTheOthers) {
  // VQL's braces give a shape any routine takes, and the other way.
  EXPECT_THAT(ask("let $s := { +d.1 := ./+d.spent/value() + 1, d.2 <=> "
                  "d.priority }; return view(##/+d.task, $s)/+d.1/value()"),
              ElementsAre("6"));
  EXPECT_THAT(ask("let $s := combine(pivot(\"d.2\", \"d.priority\"), "
                  "computed(\"d.1\", \\(.) ./+d.owner/value())) return "
                  "view(##/+d.task, $s)/+d.2[1]/value()"),
              ElementsAre("high"));
}

TEST_F(ShapeViewTest, AComputedDimensionTakesItsVariablesWithIt) {
  EXPECT_THAT(ask("let $n := 10; let $s := { +d.1 := ./+d.spent/value() + $n "
                  "}; let $n := 20 return ##/+d.task{ $s }/+d.1/value()"),
              ElementsAre("15"));
  EXPECT_THAT(ask("for $n in ##/+d.task/+d.next return "
                  "##/+d.task{ +d.1 := $n/value() + \"!\" }/+d.1/value()"),
              ElementsAre("review!", "ship!"));
  EXPECT_THAT(ask("def total($c) := $c/+d.spent/value() + 1; "
                  "##/+d.task{ +d.1 := total }/+d.1/value()"),
              ElementsAre("6"));
}

TEST_F(ShapeViewTest, AVariableKeepsAConstantRule) {
  // Of a shape made earlier, alone and beside other rules.
  constexpr std::string_view made = "let $s := { +d.1 := 3, d.2 <=> d.next }; ";
  for (const auto *const view :
       {"##/+d.task{ $s }", "##/+d.task{ $s, +d.3 := 4 }",
        "view(##/+d.task, $s)", "view(##/+d.task, { $s, +d.3 := 4 })"}) {
    EXPECT_THAT(ask(std::format("{}return {}/+d.1/value()", made, view)),
                ElementsAre("3"))
        << view;
    EXPECT_THAT(ask(std::format("{}return {}/+d.2/value()", made, view)),
                ElementsAre("review", "ship"))
        << view;
  }
  EXPECT_THAT(ask(std::format("{}let $t := {{ $s, +d.3 := ./value() }}; return "
                              "##/+d.task{{ $t }}/+d.1/value()",
                              made)),
              ElementsAre("3"));
}

TEST_F(ShapeViewTest, AStepAfterAnAnswerLeavesTheView) {
  EXPECT_THAT(ask("##/+d.task{ +d.1 := ./+d.next[1] }/+d.1/+d.spent/value()"),
              ElementsAre("2"));
}

TEST_F(ShapeViewTest, AViewOfAView) {
  EXPECT_THAT(ask("let $v := ##/+d.task{ d.1 <=> d.priority }; "
                  "let $w := $v{ d.2 <=> d.1, +d.3 := ./+d.1[1]/value() } "
                  "return $w/+d.2/value()"),
              ElementsAre("high", "urgent"));
  EXPECT_THAT(ask("let $v := ##/+d.task{ d.1 <=> d.priority }; "
                  "let $w := $v{ d.2 <=> d.1, +d.3 := ./+d.1[1]/value() } "
                  "return $w/+d.3/value()"),
              ElementsAre("high"));
  EXPECT_THAT(ask("let $v := view(view(##/+d.task, { d.1 <=> d.priority }), "
                  "{ d.2 <=> d.1 }) return source($v)"),
              ElementsAre("write"));
}

TEST_F(ShapeViewTest, AViewIsAnArgument) {
  EXPECT_THAT(ask("def ones($c) := $c/+d.1/value(); "
                  "ones(##/+d.task{ d.1 <=> d.priority })"),
              ElementsAre("high", "urgent"));
  EXPECT_THAT(ask("for $c in ##/+d.task{ d.1 <=> d.priority } return "
                  "$c/+d.1[1]/value()"),
              ElementsAre("high"));
}

TEST_F(ShapeViewTest, RoutinesSeeTheView) {
  const std::string made =
      "let $v := view(##/+d.task, { d.1 <=> d.priority, +d.total := "
      "./+d.spent/value() + 1, +d.none ?: 4, +d.next }); ";
  const auto holds = [&](const std::string_view shape) {
    return ask(made + "return holds($v, " + std::string{shape} + ")");
  };
  for (const auto shape :
       {"{ +d.1 }", "{ +d.1: \"high\" }", "{ +d.total: 6 }", "{ +d.none: 4 }",
        "{ !d.owner }", "{ ~d.next }", "{ +d.next: { +d.spent } }",
        "{ +d.next: { +d.1: \"low\", +d.total: 3 } }"})
    EXPECT_THAT(holds(shape),
                ElementsAre(std::string_view{shape}.contains("d.spent")
                                ? "false"
                                : "true"))
        << shape;
  for (const auto shape :
       {"{ +d.1: \"low\" }", "{ -d.1 }", "{ !d.1 }", "{ +d.total: 7 }",
        "{ +d.owner }", "{ +d.priority }", "{ +d.next: { +d.total: 6 } }"})
    EXPECT_THAT(holds(shape), ElementsAre("false")) << shape;
  EXPECT_THAT(ask(made + "return first($v, { +d.total: 3 }, "
                         "\"d.next\")"),
              ElementsAre("review"));
  EXPECT_THAT(ask(made + "return select(reach($v, step(\"d.next\")), "
                         "{ +d.1: \"low\" })"),
              ElementsAre("review"));
}

TEST_F(ShapeViewTest, AComputedShapeIsTestedAndApplied) {
  // Of a plain cell, the function answers for each.
  EXPECT_THAT(ask("return holds(##/+d.task, { +d.spent := "
                  "./+d.spent/value() })"),
              ElementsAre("true"));
  EXPECT_THAT(ask("return holds(##/+d.task, { +d.spent := "
                  "./+d.spent/value() + 1 })"),
              ElementsAre("false"));
  EXPECT_THAT(ask("return apply(##/+d.task/+d.next, { *, +d.again := "
                  "./+d.spent/value() })"),
              ElementsAre("review", "ship"));
  // Nothing is linked where the function answers nothing.
  EXPECT_THAT(ask("##/+d.task/+d.next/+d.again/value()"), ElementsAre("2"));
}

TEST_F(ShapeViewTest, AComputedRuleIsTestedInTheShapeOfANeighbour) {
  const auto holds = [&](const std::string_view cell,
                         const std::string_view shape) {
    return ask(std::format("let $s := {}; return holds({}, $s)", shape, cell));
  };
  constexpr std::string_view task = "##/+d.task";
  // The function is asked of the neighbour, whose d.spent is 2.
  EXPECT_THAT(
      holds(task, "{ *, +d.next: { *, +d.spent := ./+d.spent/value() } }"),
      ElementsAre("true"));
  EXPECT_THAT(
      holds(task, "{ *, +d.next: { *, +d.spent := ./+d.spent/value() + 1 } }"),
      ElementsAre("false"));
  EXPECT_THAT(holds(task, "{ *, +d.next: { *, +d.next: { *, +d.none := "
                          "./value() } } }"),
              ElementsAre("false"));
  EXPECT_THAT(
      holds(task, "{ *, +d.none: { *, +d.spent := ./+d.spent/value() } }"),
      ElementsAre("false"));
  constexpr std::string_view view =
      "view(##/+d.task, { +d.next, +d.spent, d.1 <=> d.spent })";
  EXPECT_THAT(holds(view, "{ +d.next: { +d.1 := ./+d.spent/value() } }"),
              ElementsAre("true"));
  EXPECT_THAT(holds(view, "{ +d.next: { +d.1 := ./+d.spent/value() + 1 } }"),
              ElementsAre("false"));
  EXPECT_THAT(ask("let $s := { *, -d.next: { *, +d.spent := "
                  "./+d.spent/value() } }; "
                  "return select(##/+d.task/+d.next, $s)"),
              ElementsAre("review", "ship"));
  const auto refused = [&](const std::string_view cell,
                           const std::string_view shape) {
    const auto found = holds(cell, shape);
    return found.empty() ? "no refusal" : found.front();
  };
  EXPECT_THAT(refused("##/+d.task/+d.next[1]", "{ *, ~d.next: { *, +d.spent := "
                                               "./+d.spent/value() } }"),
              HasSubstr("ask it of each way"));
  // Written in the call, the inner shape is not given its function.
  for (const auto cell : {task, view})
    EXPECT_THAT(refusal(std::format("return holds({}, {{ +d.next: {{ +d.spent "
                                    ":= ./+d.spent/value() }} }})",
                                    cell)),
                HasSubstr("Give that shape a name first"));
}

TEST_F(ShapeViewTest, AWriteGoesThroughAPivot) {
  EXPECT_THAT(ask("let $v := ##/+d.task{ d.1 <=> d.priority }; "
                  "let $made := $v/+d.1%\"last\" return $made/-d.1[1]/value()"),
              ElementsAre("urgent"));
  EXPECT_THAT(ask("##/+d.task/+d.priority/value()"),
              ElementsAre("high", "urgent", "last"));
}

TEST_F(ShapeViewTest, WhatAViewCannotDoIsNamed) {
  EXPECT_THAT(refusal("view(##/+d.task, { +d.next: 3 })"),
              HasSubstr("a view writes nothing"));
  EXPECT_THAT(refusal("view(##/+d.task, { +d.next: { +d.x } })"),
              HasSubstr("a view writes nothing"));
  EXPECT_THAT(refusal("view(##/+d.task, 3)"), HasSubstr("a shape"));
  EXPECT_THAT(refusal("pivot(\"-d.1\", \"d.next\")"),
              HasSubstr("not a way along"));
  EXPECT_THAT(refusal("computed(\"~d.1\", 3)"), HasSubstr("one way"));
  EXPECT_THAT(refusal("computed(\"d.1\", { +d.x })"), HasSubstr("a function"));
  EXPECT_THAT(refusal("##/+d.task{ +d.1 := ./+d.priority }/+d.1"),
              HasSubstr("'d.1' answers more than one cell"));
  EXPECT_THAT(refusal("##/+d.task{ +d.1 := 1 }/~d.1"),
              HasSubstr("'d.1' does not take a bidirectional step"));
  const std::string made = "let $v := ##/+d.task{ d.1 <=> d.priority } return ";
  EXPECT_THAT(refusal(made + "holds($v, { * })"),
              HasSubstr("which others the cell has"));
  EXPECT_THAT(refusal(made + "holds($v, { !*, +d.1 })"),
              HasSubstr("which others the cell has"));
  EXPECT_THAT(refusal(made + "apply($v, { *, +d.x: 1 })"),
              HasSubstr("apply works on the links of a cell"));
  EXPECT_THAT(refusal(made + "project($v, { +d.1 })"),
              HasSubstr("project works on the links of a cell"));
}

/// The cells"..." of an agent, whose step is of its own language and goes along
/// the whole rank.
TEST_F(ShapeViewTest, AnAgentsCellsFollowAView) {
  using xanadu::vagent::Type;
  xanadu::vagent::Compiler agent{core, abi.vm};
  const auto found = engine.tryExecute(
      std::string{kImports} + "##/+d.task{ d.1 <=> d.priority, +d.next, "
                              "+d.2 := ./+d.spent/value() + 1, +d.3 ?: 4 }");
  ASSERT_TRUE(found) << found.error().message;
  ASSERT_EQ(found->size(), 1U);
  const auto box = arena.makeReference(found->front());
  ASSERT_TRUE(box);
  const xanadu::vagent::CompilerBindings bindings{
      {"task", {*box, Type{"Cell", {}}}}};
  const auto cells = [&](const std::string_view steps) {
    std::vector<std::string> out;
    const auto source    = std::format("cells\"$task/{}\"", steps);
    const auto parsed    = xanadu::vagent::Parser(source).parseExpression();
    const auto statement = agent.compileStatement(**parsed, bindings);
    if (!statement) return std::vector{formatDiagnostic(statement.error())};
    const auto cursor = abi.vm.spawnCursor(statement->entry);
    abi.vm.setCursorOpcode(cursor, statement->entry);
    // As a turn does for the body it runs.
    abi.vm.setStreamOwner(cursor);
    const auto run = abi.vm.run(cursor);
    if (!run.success) return std::vector{run.errorMessage};
    for (auto at =
             arena.linked(statement->result, core.dims().grab, DimVector::POS);
         at; at = arena.linked(*at, core.dims().step, DimVector::POS))
      out.push_back(zigzag::vortex::heldText(core, *core.referenceTarget(*at)));
    return out;
  };
  EXPECT_THAT(cells("+d.1"), ElementsAre("high", "urgent"));
  EXPECT_THAT(cells("+d.2"), ElementsAre("6"));
  EXPECT_THAT(cells("+d.3"), ElementsAre("4"));
  EXPECT_THAT(cells("+d.next"), ElementsAre("review", "ship"));
  EXPECT_THAT(cells("+d.priority"), IsEmpty());
}

} // namespace
