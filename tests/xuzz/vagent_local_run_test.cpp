/**
 * @file vagent_local_run_test.cpp
 * @brief What a VAgent program that runs answers (`vagent run` and a mesh job):
 *        lists and loops over them, and a reason wherever a body does not do
 *        what the source says.
 */
#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "../support/module_jobs.hpp"
#include "common/xanadu/vagent/local_run.hpp"

namespace xanadu::vagent {
namespace {

using testing::Contains;
using testing::ElementsAre;
using testing::HasSubstr;
using testing::IsEmpty;
using testing::Not;
using zigzag::vortex::CellValue;

/// What one run said.
struct Ran {
  std::vector<LocalVar> vars;
  std::vector<std::string> events;
  std::vector<std::string> errors;
  std::vector<std::string> failedTurns;
  std::vector<std::string> failedBodies;

  [[nodiscard]] std::optional<CellValue> var(const std::string_view key) const {
    for (const auto &each : vars)
      if (each.key == key) return each.value;
    return std::nullopt;
  }
};

Ran run(const std::string_view source,
        const std::vector<PerceptSpec> &sends = {}) {
  Ran out;
  LocalRunOptions options;
  options.sends      = sends;
  options.turnFailed = [&](const std::string_view why) {
    out.failedTurns.emplace_back(why);
  };
  options.bodyFailed = [&](const std::string_view what) {
    out.failedBodies.emplace_back(what);
  };
  auto ran = runLocally(source, options);
  if (ran) {
    out.vars   = std::move(ran->vars);
    out.events = std::move(ran->seen);
  } else {
    for (const auto &error : ran.error()) out.errors.push_back(error.detail);
  }
  return out;
}

/// An agent whose Initialize handler is @p body, over `got`, an Int, and
/// `text`, a Str.
std::string agent(const std::string_view body,
                  const std::string_view members = "") {
  return std::format("agent A {{\n  var got: Int := 0\n"
                     "  var text: Str := \"\"\n{}\n"
                     "  on Initialize {{\n    {}\n  }}\n}}\n",
                     members, body);
}

void expectGot(const std::string &source, const CellValue &want,
               const std::string_view key = "got") {
  SCOPED_TRACE(source);
  const auto ran = run(source);
  EXPECT_THAT(ran.errors, IsEmpty());
  EXPECT_THAT(ran.failedTurns, IsEmpty());
  EXPECT_THAT(ran.failedBodies, IsEmpty());
  EXPECT_EQ(ran.var(key), std::optional{want});
}

TEST(VagentLocalRunTest, AHandlerLoopsOverAList) {
  expectGot(agent("for n in [1, 2, 3] do got := got + n"), std::int64_t{6});
  expectGot(agent("for n in 1 to 3 do got := got + n"), std::int64_t{6});
  expectGot(agent("let xs := [4, 5]\n    for n in xs do got := got * 10 + n"),
            std::int64_t{45});
  expectGot(agent("for s in [\"a\", \"b\"] do text := text ++ s"),
            std::string{"ab"}, "text");
  expectGot(agent("got := 7\n    for n in [] do got := 1"), std::int64_t{7});
  expectGot(agent("for b in [1, 0, 1] do "
                  "if b == 1 then got := got + 1"),
            std::int64_t{2});
  std::string long_ = "0";
  for (int i = 1; i <= 500; ++i) long_ += std::format(", {}", i);
  expectGot(agent(std::format("for n in [{}] do got := got + n", long_)),
            std::int64_t{125'250});
}

TEST(VagentLocalRunTest, AHandlerIndexesAList) {
  expectGot(agent("got := [5, 6][1]"), std::int64_t{5});
  expectGot(agent("let xs := [5, 6]\n    got := xs[1] + xs[2]"),
            std::int64_t{11});
  expectGot(agent("text := [\"a\", \"b\"][1]"), std::string{"a"}, "text");
  expectGot(agent("got := [[1, 2], [], [3]][3][1]"), std::int64_t{3});
}

// Every turn of the loop makes a list of its own, over the same code.
TEST(VagentLocalRunTest, AListKeepsTheValuesItWasMadeOf) {
  expectGot(agent("var_free()", "  def var_free() {\n"
                                "    for i in 1 to 3 do {\n"
                                "      let xs := [i, i * 10]\n"
                                "      for n in xs do got := got + n\n"
                                "    }\n  }"),
            std::int64_t{66});
  expectGot(agent("for row in [[1, 2], [3]] do for n in row do "
                  "got := got * 10 + n"),
            std::int64_t{123});
}

TEST(VagentLocalRunTest, ADefTakesAndGivesLists) {
  expectGot(agent("got := total([1, 2, 3])",
                  "  def total(xs: List<Int>): Int {\n"
                  "    if 1 < 2 then xs[1] + xs[3] else 0\n  }"),
            std::int64_t{4});
  expectGot(agent("for n in pair(4) do got := got * 10 + n",
                  "  def pair(n: Int): List<Int> { [n, n + 1] }"),
            std::int64_t{45});
  expectGot(agent("let xs := if got == 0 then [8] else []\n"
                  "    for n in xs do got := n"),
            std::int64_t{8});
  // A list is made where it stands, of what its elements are worth there.
  expectGot(agent("got := 2\n    let xs := [got, got + 1, -got]\n"
                  "    got := xs[1] * 100 + xs[2] * 10 + xs[3]"),
            std::int64_t{228});
}

TEST(VagentLocalRunTest, APlanLoopsOverAList) {
  expectGot("goal Sum() perform\nagent A {\n  var got: Int := 0\n"
            "  plan sum for Sum { for n in [1, 2, 3] do got := got + n }\n"
            "  on Initialize { adopt Sum() }\n}\n",
            std::int64_t{6});
}

TEST(VagentLocalRunTest, ACellListIsLoopedOverAndIndexed) {
  const std::string made = "cells\"##/+d.trial%\\\"a\\\"\"\n"
                           "    cells\"##/+d.trial%\\\"b\\\"\"\n    ";
  expectGot(agent(made + "for c in cells\"##/+d.trial\" do got := got + 1"),
            std::int64_t{2});
  expectGot(agent(made + "let found := cells\"##/+d.trial\"\n"
                         "    for c in found do got := got + 1\n"
                         "    if found[1] == found[1] then got := got + 10\n"
                         "    if found[1] == found[2] then got := 0"),
            std::int64_t{12});
}

// A slice of a [Cell] keeps VAgent's 1-based inclusive bounds and from-end
// wrap, and its elements are the same cells.
TEST(VagentLocalRunTest, ACellListIsSliced) {
  const std::string made  = "cells\"##/+d.trial%\\\"a\\\"\"\n"
                            "    cells\"##/+d.trial%\\\"b\\\"\"\n"
                            "    cells\"##/+d.trial%\\\"c\\\"\"\n    ";
  const std::string found = "let found := cells\"##/+d.trial\"\n    ";
  expectGot(agent(made + found +
                  "let s := found[2..3]\n"
                  "    for c in s do got := got + 1\n"
                  "    if s[1] == found[2] then got := got + 10\n"
                  "    if s[2] == found[3] then got := got + 100"),
            std::int64_t{112});
  // Negative bounds count from the end: [-2..-1] is the last two.
  expectGot(agent(made + found +
                  "let s := found[-2..-1]\n"
                  "    for c in s do got := got + 1\n"
                  "    if s[1] == found[2] then got := got + 10"),
            std::int64_t{12});
  // hi == lo-1 is empty; a bound outside the list fails the turn.
  expectGot(agent(made + found +
                  "let s := found[2..1]\n"
                  "    for c in s do got := got + 1"),
            std::int64_t{0});
  const auto outside = run(agent(made + found +
                                 "got := 5\n"
                                 "    let s := found[1..4]"));
  EXPECT_THAT(outside.failedBodies, testing::Not(IsEmpty()));
}

TEST(VagentLocalRunTest, AHandlerLoopsWhileAConditionHolds) {
  expectGot(agent("for n in [1, 2, 3] do got := got + n\n"
                  "    while got < 8 do got := got + 1"),
            std::int64_t{8});
  expectGot(agent("while got > 0 do got := got + 1"), std::int64_t{0});
}

/// An agent that uses a skill's `adjust`, which gives 2 for each 1, with
/// @p members and what its Initialize handler does.
std::string scaling(const std::string_view body,
                    const std::string_view members = "") {
  return "capacity Scale { def adjust(value: Int): Int requires value >= 1 }\n"
         "skill Double implements Scale {\n"
         "  var factor: Int := 2\n"
         "  def times(value: Int): Int { value * factor }\n"
         "  def adjust(value: Int): Int { times(value) }\n"
         "}\n" +
         agent(body,
               std::format("  uses Scale\n  install Double()\n{}", members));
}

TEST(VagentLocalRunTest, ASkillsMethodIsCalledByItsOwnName) {
  expectGot(scaling("got := adjust(3)"), std::int64_t{6});
  expectGot(scaling("got := Scale.adjust(3)"), std::int64_t{6});
  expectGot(scaling("got := adjust(adjust(1) + 1) * 10 + adjust(1)"),
            std::int64_t{62});
  expectGot(scaling("if adjust(3) == 6 then got := 1"), std::int64_t{1});
  expectGot(scaling("for n in [1, 2] do got := got + adjust(n)"),
            std::int64_t{6});
  expectGot(scaling("while adjust(got + 1) < 10 do got := got + 1"),
            std::int64_t{4});
  expectGot(
      scaling("got := more(2)", "  def more(n: Int): Int { adjust(n) + 1 }\n"),
      std::int64_t{5});
}

TEST(VagentLocalRunTest, AMethodOfNoInstalledSkillFailsTheHandler) {
  const auto ran = run("capacity Scale { def adjust(value: Int): Int }\n" +
                       agent("got := 1\n    got := adjust(3)", "  uses Scale"));
  EXPECT_THAT(ran.errors, IsEmpty());
  EXPECT_THAT(ran.failedTurns, IsEmpty());
  EXPECT_THAT(ran.failedBodies, ElementsAre(HasSubstr("on:Initialize failed")));
  EXPECT_EQ(ran.var("got"), std::optional<CellValue>{std::int64_t{0}});
}

TEST(VagentLocalRunTest, ADefCallsItself) {
  expectGot(agent("got := fib(10)",
                  "  def fib(n: Int): Int {\n"
                  "    if n < 2 then n else fib(n - 1) + fib(n - 2)\n  }"),
            std::int64_t{55});
  expectGot(
      agent("text := bar(3)",
            "  def bar(n: Int): Str {\n"
            "    if n == 0 then \"|\" else bar(n - 1) ++ \"-\" ++ bar(n - 1)"
            "\n  }"),
      std::string{"|-|-|-|-|-|-|-|"}, "text");
  // With a list, and in the middle of a loop.
  expectGot(agent("got := down(3)[1] * 10 + down(3)[2]",
                  "  def down(n: Int): List<Int> {\n"
                  "    let rest := if n == 0 then [0] else down(n - 1)\n"
                  "    [n, rest[1]]\n  }"),
            std::int64_t{32});
  expectGot(agent("each(2)", "  def each(n: Int): Int {\n"
                             "    for x in [1, 2] do {\n"
                             "      got := got + n + x\n"
                             "      if n > 0 then each(n - 1) else 0\n"
                             "      got := got + x\n    }\n    n\n  }"),
            std::int64_t{50});
  expectGot(agent("got := deep(400)",
                  "  def deep(n: Int): Int {\n"
                  "    if n == 0 then 0 else 1 + deep(n - 1)\n  }"),
            std::int64_t{400});
}

TEST(VagentLocalRunTest, AnEventSaysWhichOfItsSendersItIs) {
  const std::string_view source =
      "event Go\nevent Out\nagent A {\n"
      "  var got: Int := 0\n  var host: Int := 0\n"
      "  on Go {\n    emit Out{}\n    emit Out{}\n    emit Out{}\n  }\n"
      "  on Out as it { got := got * 10 + it.ordinal }\n"
      "  on Out { host := host + occurrence.ordinal }\n"
      "}\n";
  const auto ran = run(source, {{.name = "Go", .fields = {}}});
  EXPECT_THAT(ran.errors, IsEmpty());
  EXPECT_THAT(ran.failedBodies, IsEmpty());
  EXPECT_EQ(ran.var("got"), std::optional<CellValue>{std::int64_t{12}});
  EXPECT_EQ(ran.var("host"), std::optional<CellValue>{std::int64_t{3}});
}

TEST(VagentLocalRunTest, AHandlerOfEventHearsEveryEvent) {
  const auto ran = run("event Go\nevent Out\nagent A {\n"
                       "  var got: Int := 0\n"
                       "  on Go { emit Out{} }\n"
                       "  on Event { got := got + 1 }\n}\n",
                       {{.name = "Go", .fields = {}}});
  EXPECT_THAT(ran.errors, IsEmpty());
  EXPECT_THAT(ran.events, testing::IsSupersetOf({"Initialize", "Go", "Out"}));
  EXPECT_EQ(ran.var("got"), std::optional<CellValue>{
                                static_cast<std::int64_t>(ran.events.size())});
}

// Each was once taken, and the program then did something else.
TEST(VagentLocalRunTest, WhatHasNoMeaningHereIsRefused) {
  const auto refused = [](const std::string_view source,
                          const std::string_view place,
                          const std::string_view why) {
    SCOPED_TRACE(source);
    EXPECT_THAT(run(source).errors,
                Contains(testing::AllOf(testing::StartsWith(std::string{place}),
                                        HasSubstr(std::string{why}))));
  };
  refused("record P { x: Int }\n" +
              agent("if P{x: 1} == P{x: 1} then got := 1"),
          "7:", "records do not support comparison");
  refused("event Go\nagent A {\n  var got: Int := 0\n"
          "  on Go as g { if g.space == g.space then got := 1 }\n}\n",
          "4:", "'space'");
  refused("behavior B {\n  var done: Int := 0\n"
          "  goal Rest() achieve { succeed when done == 1 }\n}\n"
          "behavior C {\n  var done: Int := 0\n"
          "  goal Rest() achieve { succeed when done == 2 }\n}\n"
          "agent A {\n  behavior B()\n  behavior C()\n}\n",
          "7:", "the goal 'Rest' is declared twice");
}

TEST(VagentLocalRunTest, AFieldStartsAtTheNumberItIsWrittenAs) {
  expectGot("agent A {\n  var got: Int := -4\n}\n", std::int64_t{-4});
  expectGot("agent A {\n  var got: Int := 1_000\n}\n", std::int64_t{1000});
  expectGot("agent A {\n  var got: Int := 0x10\n}\n", std::int64_t{16});
  expectGot("agent A {\n  var got: Float := -2.5\n}\n", -2.5);
}

// A body that cannot be compiled was once replaced by one that does nothing.
TEST(VagentLocalRunTest, ABodyThatCannotRunIsRefusedWithItsPlace) {
  const auto ran = run("event Go { at: Int }\nagent A {\n"
                       "  var got: Int := 0\n"
                       "  on Go as g { if g.time > g.time then got := 1 }\n"
                       "}\n");
  EXPECT_THAT(ran.errors,
              ElementsAre(testing::AllOf(HasSubstr("4:"), HasSubstr("'time'"),
                                         HasSubstr("cannot be run yet"))));
  EXPECT_THAT(run("agent A { var at: Duration := 2s }").errors,
              ElementsAre(HasSubstr("the field 'at'")));
}

TEST(VagentLocalRunTest, AFieldMayStartWithAListOrTheAgentsOwnCell) {
  expectGot("agent A {\n  var xs: List<Int> := [1, 5]\n"
            "  var got: Int := 0\n"
            "  on Initialize { got := xs[2] }\n}\n",
            5);
  expectGot("import std:meta\nimport std:zigzag as zz\nagent A {\n"
            "  var at: Cell := agent_cell()\n  var got: Int := 0\n"
            "  def fresh(): () { at := make_cell(\"mine\") }\n"
            "  on Initialize {\n    fresh()\n"
            "    if zz.text_of(at) == \"mine\" then got := 5\n  }\n}\n",
            5);
}

TEST(VagentLocalRunTest, AStepUnderAnIfRunsInALaterTurnToo) {
  // The `if` is a guard of the step, and the second turn runs over the image
  // the first one left.
  expectGot("event Go {}\nevent Seen { n: Int }\nagent A {\n"
            "  var got: Int := 1\n"
            "  on Initialize { emit Go {} }\n"
            "  on Go { if got > 0 then { emit Seen { n: got + 4 } } }\n"
            "  on Seen as seen { got := seen.n }\n}\n",
            5);
}

TEST(VagentLocalRunTest, AStepThatCannotRunIsRefusedWithItsPlace) {
  // What `forget` is given is not computed yet.
  const auto ran = run("predicate at(n: Int)\nagent A {\n"
                       "  var got: Int := 3\n"
                       "  on Initialize { forget at(got + 1) }\n}\n");
  EXPECT_THAT(ran.errors, testing::Not(IsEmpty()));
  EXPECT_THAT(ran.errors,
              testing::Each(testing::AllOf(HasSubstr("4:"),
                                           HasSubstr("cannot be run yet"))));
}

TEST(VagentLocalRunTest, AFieldOfAnEmittedEventIsWhatACapacitysDefGives) {
  expectGot("capacity Scale { def adjust(value: Int): Int }\n"
            "skill Double implements Scale {\n"
            "  def adjust(value: Int): Int { value * 2 }\n}\n"
            "event Done { n: Int }\nagent A {\n"
            "  uses Scale\n  install Double()\n  var got: Int := 0\n"
            "  on Initialize { emit Done{n: adjust(3)} }\n"
            "  on Done as done { got := done.n }\n}\n",
            std::int64_t{6});
}

// An image once held what a store holds unless told otherwise.
TEST(VagentLocalRunTest, ALongProgramRuns) {
  std::string body = "got := 1";
  for (int i = 0; i < 60; ++i)
    body +=
        std::format("\n    let v{0} := got + {0}\n    got := v{0} - {0}", i);
  expectGot(agent(body), std::int64_t{1});
}

TEST(VagentLocalRunTest, AHandlerThatFailsIsToldOf) {
  const auto ran = run(agent("got := 4\n    got := [5, 6][9]"));
  EXPECT_THAT(ran.errors, IsEmpty());
  EXPECT_THAT(ran.failedTurns, IsEmpty());
  EXPECT_THAT(ran.failedBodies,
              ElementsAre("on:Initialize failed, and what it did is undone"));
  EXPECT_EQ(ran.var("got"), std::optional{CellValue{std::int64_t{0}}});
}

TEST(VagentLocalRunTest, AStepThatFailsIsToldOf) {
  const auto ran = run("event Done\nagent A {\n  var got: Int := 0\n"
                       "  on Initialize {\n    got := 4\n    emit Done{}\n"
                       "    got := [5, 6][9]\n  }\n}\n");
  EXPECT_THAT(ran.errors, IsEmpty());
  EXPECT_THAT(ran.failedBodies,
              ElementsAre("on:Initialize failed, and what it did is undone"));
  EXPECT_EQ(ran.var("got"), std::optional{CellValue{std::int64_t{0}}});
  EXPECT_THAT(ran.events, Not(Contains("Done")));
}

TEST(VagentLocalRunTest, ATurnThatFailsSaysWhy) {
  LocalRunOptions options;
  std::vector<std::string> why;
  options.maxInstructions = 2'000;
  options.turnFailed      = [&](const std::string_view said) {
    why.emplace_back(said);
  };
  const auto ran =
      runLocally(agent("while got < 1000000 do got := got + 1"), options);
  ASSERT_TRUE(ran);
  ASSERT_EQ(why.size(), 1U);
  EXPECT_THAT(why.front(), HasSubstr("on:Initialize: "));
  EXPECT_GT(why.front().size(), std::string_view{"on:Initialize: "}.size());
}

} // namespace
} // namespace xanadu::vagent

namespace zigzag::vortex::mesh {
namespace {

using testing::HasSubstr;

class VagentJobTest : public ModuleJobs {};

TEST_F(VagentJobTest, AJobLoopsOverAList) {
  EXPECT_EQ(plain(ask(Frontend::Vagent,
                      "agent A {\n  var got: Int := 0\n  on Initialize {\n"
                      "    for n in [1, 2, 3] do got := got + n\n  }\n}\n")),
            "6");
}

TEST_F(VagentJobTest, AnAgentLoopsOverAnotherLanguagesList) {
  add("flags.vlace", "flags n = [n, 1, n];\n");
  add("words.vlace", "words n = [\"a\", \"b\"];\n");
  add("ints.vlace",
      "sum xs = case xs of\n  [] => 0;\n  (h : t) => h + sum t;\n");
  file("lib:flags");
  file("lib:words");
  file("lib:ints");
  // With and without the type the import says.
  for (const std::string_view type : {" \"Int -> [Int]\"", ""})
    EXPECT_EQ(plain(ask(Frontend::Vagent,
                        std::format("import lib:flags (flags{})\n"
                                    "agent A {{\n  var got: Int := 0\n"
                                    "  on Initialize {{\n    for b in flags(3) "
                                    "do if b == 3 then got := got + 1\n"
                                    "  }}\n}}\n",
                                    type))),
              "2")
        << type;
  // A list of strings crosses the same boundary: foreign lists are not all
  // Int, and VAgent sees their element type.
  for (const std::string_view type : {" \"Int -> [Str]\"", ""})
    EXPECT_EQ(
        plain(ask(Frontend::Vagent,
                  std::format("import lib:words (words{})\n"
                              "agent A {{\n  var text: Str := \"\"\n"
                              "  on Initialize {{\n"
                              "    for b in words(0) do text := text ++ b\n"
                              "  }}\n}}\n",
                              type))),
        "text=ab")
        << type;
  // And gives it one written there.
  EXPECT_EQ(plain(ask(Frontend::Vagent,
                      "import lib:ints (sum \"[Int] -> Int\")\n"
                      "agent A {\n  var got: Int := 0\n  on Initialize {\n"
                      "    got := sum([4, 5]) * 100 + sum([got + 6, 7])\n"
                      "  }\n}\n")),
            "913");
}

TEST_F(VagentJobTest, AnAgentsDefGivesAnotherLanguageAList) {
  add("pairs.vagent",
      "module lib:pairs\nagent A {\n"
      "  def pair(n: Int): List<Int> { [n, n + 1] }\n"
      "  def fixed(n: Int): List<Int> { let xs := lazy [1, 2, 3]\n    xs }\n"
      "  def total(xs: List<Int>): Int {\n    [0, xs[1] + xs[2]][2]\n  }\n}\n");
  file("lib:pairs");
  EXPECT_EQ(
      plain(ask(Frontend::Vlace,
                "import \"lib:pairs\" (pair \"Int -> [Int]\", fixed \"Int -> "
                "[Int]\", total \"[Int] -> Int\");\n"
                "(pair 4, fixed 0, total [5, 6])\n")),
      "Tuple(.(4, .(5, [])), .(1, .(2, .(3, []))), 11)");
}

// A list and a loop in a `def` that another language calls, and in a condition.
TEST_F(VagentJobTest, APassedDefLoopsAndALoopTestsACallOut) {
  add("tw.vlace", "twice f x = f (f x);\n");
  file("lib:tw");
  const auto fields = [&](const std::string_view body) {
    return plain(
        ask(Frontend::Vagent,
            std::format("import lib:tw (twice \"(Int -> Int) Int -> Int\")\n"
                        "agent A {{\n  var got: Int := 0\n  var sum: Int := 0\n"
                        "  def grow(x: Int): Int {{\n"
                        "    for n in [1, x] do sum := sum + n\n"
                        "    while sum < 10 do sum := sum + 1\n"
                        "    [sum, 0][1]\n  }}\n"
                        "  def next(x: Int): Int {{ x + 1 }}\n"
                        "  def limit(): Int {{ [1, 4][2] }}\n"
                        "  on Initialize {{\n    {}\n  }}\n}}\n",
                        body)));
  };
  EXPECT_EQ(fields("got := twice(grow, 2)"), "21 sum=21");
  EXPECT_EQ(fields("while limit() > got do got := got + 1"), "4 sum=0");
  EXPECT_EQ(fields("while twice(next, got) < 7 do got := got + 1"), "5 sum=0");
}

// A path from a view of a shape gives a list of cells like any other.
TEST_F(VagentJobTest, AnAgentLoopsOverTheCellsOfAView) {
  EXPECT_THAT(
      plain(ask(Frontend::Vagent,
                "import std:shape (apply \"_ _ -> _\", view)\n"
                "import sys:array (iota \"Int -> _\")\n"
                "agent A {\n  var got: Int := 0\n"
                "  var seen: Cell := { +d.tag: 1 }\n"
                "  on Initialize {\n"
                "    seen := view(apply(iota(1), { +d.due: 5 }), "
                "{ d.next <=> d.due })\n"
                "    for c in cells\"$seen/+d.next\" do got := got + 1\n"
                "    let all := cells\"$seen/+d.next\"\n"
                "    for c in all do got := got + 10\n"
                "    if all[1] == all[1] then got := got + 100\n"
                "  }\n}\n")),
      testing::StartsWith("111"));
}

// The field is made by the agent as it starts, which an import does not do.
TEST_F(VagentJobTest, ADefThatReadsAnAgentsOwnStartIsNotExported) {
  add("late.vagent", "module lib:late\n"
                     "capacity Scale { def adjust(value: Int): Int }\n"
                     "skill Double implements Scale {\n"
                     "  def adjust(value: Int): Int { value * 2 }\n}\n"
                     "agent A {\n  uses Scale\n  install Double()\n"
                     "  var start: Int := adjust(3)\n"
                     "  def begun(n: Int): Int { start + n }\n}\n");
  auto host = xanadu::ModuleHost::open(
      {.files = {}, .libraries = {library_.string()}, .grants = {}}, {});
  ASSERT_TRUE(host) << host.error();
  const auto provided = (*host)->provide(
      xanadu::ModuleLanguage::Vicon, "import \"lib:late\" (begun)\nbegun(1)\n");
  // The module has no such export, and its importer says why.
  ASSERT_TRUE(provided) << provided.error();
}

TEST_F(VagentJobTest, AnotherLanguageCallsADefThatCallsItself) {
  add("fact.vagent", "module lib:fact\nagent A {\n"
                     "  def factorial(n: Int): Int {\n"
                     "    if n < 2 then 1 else n * factorial(n - 1)\n  }\n}\n");
  file("lib:fact");
  EXPECT_THAT(plain(ask(Frontend::Vicon, "import \"lib:fact\" (factorial)\n"
                                         "factorial(5)\n")),
              testing::StartsWith("120"));
}

TEST_F(VagentJobTest, ADefThatCannotRunIsNotImported) {
  add("odd.vagent", "module lib:odd\nagent A {\n"
                    "  def odd(n: Int): Opt<Int> { none }\n}\n");
  auto host = xanadu::ModuleHost::open(
      {.files = {}, .libraries = {library_.string()}, .grants = {}}, {});
  ASSERT_TRUE(host) << host.error();
  const auto provided = (*host)->provide(xanadu::ModuleLanguage::Vicon,
                                         "import \"lib:odd\" (odd)\nodd(1)\n");
  ASSERT_FALSE(provided);
  EXPECT_THAT(provided.error(), HasSubstr("3:"));
}

// It was once answered from what the agent held before.
TEST_F(VagentJobTest, AJobThatCannotRunIsRefusedNotAnswered) {
  const auto said = plain(ask(
      Frontend::Vagent, "agent A {\n  var got: Int := 0\n  on Initialize {\n"
                        "    let xs := [none]\n    got := 5\n  }\n}\n"));
  EXPECT_THAT(said, HasSubstr("error"));
  EXPECT_THAT(said, HasSubstr("4:"));
}

} // namespace
} // namespace zigzag::vortex::mesh
