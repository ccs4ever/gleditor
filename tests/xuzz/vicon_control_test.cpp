/**
 * @file vicon_control_test.cpp
 * @brief What ends where in Vicon: statements, conditions, loops, limits and
 *        `return`, and which assignments backtracking takes back.
 */
#include <gtest/gtest.h>

#include <string>
#include <string_view>
#include <vector>

#include "common/xanadu/vicon/driver.hpp"

namespace xanadu::vicon {
namespace {

using Results = std::vector<std::string>;

/// The program's results, or its error as the one result.
Results run(const std::string_view source) {
  Driver driver;
  const auto results = driver.runAll(source);
  if (!results) return {Driver::formatError(results.error())};
  return *results;
}

/// Whether the program ends in an error that says @p what.
bool failsWith(const std::string_view source, const std::string_view what) {
  const auto got = run(source);
  return got.size() == 1 && got.front().contains(what);
}

TEST(ViconControlTest, AStatementGivesOneResultAndMayFail) {
  EXPECT_EQ(run("0 < 0\n5"), Results{"5"});
  EXPECT_EQ(run("x := 1\nx > 5\nx + 1"), Results{"2"});
  EXPECT_EQ(run("x := 1 to 3\nx"), Results{"1"});
  EXPECT_EQ(run("1 | 2\n(3 | 4)"), (Results{"3", "4"}));
  EXPECT_EQ(run("{ 1 to 3; 0 > 1; 7 }"), Results{"7"});
  EXPECT_EQ(run("procedure p() 1 to 2; 1 > 2; 8 | 9 end\np()"),
            (Results{"8", "9"}));
  // A part that fails takes back nothing of the parts before it.
  EXPECT_EQ(run("x := 0\n{ x := 5; x > 9 }\nx"), Results{"5"});
}

TEST(ViconControlTest, AnAssignmentStaysAndAReversibleOneDoesNot) {
  EXPECT_EQ(run("x := 1\n((x := 2) & (x > 5)) | x"), Results{"2"});
  EXPECT_EQ(run("x := 1\n((x <- 2) & (x > 5)) | x"), Results{"1"});
  EXPECT_EQ(run("x := 1\nif (x := 2) & (x > 5) then 0 else x"), Results{"2"});
  EXPECT_EQ(run("every v := 1 to 3\nv"), Results{"3"});
  EXPECT_EQ(run("s := 0\nevery s := s + (1 to 4)\ns"), Results{"4"});
  EXPECT_EQ(run("s := 0\nevery i := 1 to 4 do s := s + i\ns"), Results{"10"});
  EXPECT_EQ(run("x := 0\n(1 to 3) & { x := x + 1; x }"),
            (Results{"1", "2", "3"}));
}

TEST(ViconControlTest, TheLastOfSeveralAssignmentsStays) {
  EXPECT_EQ(run("every x := 0 | 0 | 1 do v := x\nv"), Results{"1"});
  EXPECT_EQ(run("every x := 3 | 2 | 1 | 0 do v := x\nv"), Results{"0"});
  EXPECT_EQ(run("n := 0\nevery x := (1 | 2 | 3) + (10 | 20) do n := n + x\nn"),
            Results{"102"});
}

TEST(ViconControlTest, AGlobalKeepsTheValueThatADelayedOneCameTo) {
  EXPECT_EQ(run("global g := 0\nprocedure p(a, b) g := b; 0 to b - 1 end\n"
                "p(0, delay 0)\ng"),
            Results{"0"});
}

TEST(ViconControlTest, AnAssignmentToAGlobalStaysToo) {
  EXPECT_EQ(run("global g := 1\nprocedure up() g := g + 1 end\n"
                "every 1 to 3 do up()\ng"),
            Results{"4"});
  EXPECT_EQ(run("global g := 1\n((g := 7) & (1 > 2)) | g"), Results{"7"});
  EXPECT_EQ(run("global g := 1\n((g <- 7) & (1 > 2)) | g"), Results{"1"});
}

TEST(ViconControlTest, AValueMadeInTheLoopOutlivesBacktracking) {
  // Each text is made after the choice point that the next turn releases.
  EXPECT_EQ(run("s := \"\"\nevery s := s || !\"abc\"\ns"), Results{"c"});
  EXPECT_EQ(run("s := \"\"\nevery c := !\"abc\" do s := s || c\ns"),
            Results{"abc"});
}

TEST(ViconControlTest, AVariableOfAProcedureIsItsOwn) {
  EXPECT_EQ(run("x := 1\nprocedure p() x := 5; x end\np() + x"), Results{"6"});
  EXPECT_EQ(run("procedure p(a) a := a + 1; a end\nx := 3\np(x) * 10 + x"),
            Results{"43"});
  EXPECT_EQ(run("procedure p(a) every i := 1 to a do t := i; t end\n"
                "p(2) * 10 + p(4)"),
            Results{"24"});
}

TEST(ViconControlTest, LoopsKeepWhatTheirTurnsDid) {
  EXPECT_EQ(run("i := 0\nwhile i < 3 do i := i + 1\ni"), Results{"3"});
  EXPECT_EQ(run("i := 0\nuntil i >= 3 do i := i + 1\ni"), Results{"3"});
  EXPECT_EQ(run("i := 0\nn := 0\nwhile i < 3 do "
                "{ i := i + 1; j := 0; while j < 2 do { j := j + 1; "
                "n := n + 1 } }\nn"),
            Results{"6"});
  // The body runs once a turn, whether it succeeds or not.
  EXPECT_EQ(run("i := 0\nwhile i < 3 do { i := i + 1; i > 9 }\ni"),
            Results{"3"});
  EXPECT_EQ(run("i := 0\nwhile i < 2 do { i := i + 1; write(5 | 6) }\ni"),
            (Results{"5", "5", "2"}));
}

TEST(ViconControlTest, ALimitCoversWhatAProcedureGives) {
  EXPECT_EQ(run("procedure p() 1 to 5 end\np() \\ 2"), (Results{"1", "2"}));
  EXPECT_EQ(run("((1 to 5) \\ 2) + (10 | 20)"),
            (Results{"11", "21", "12", "22"}));
  EXPECT_EQ(run("((1 to 5) \\ 3) \\ 2"), (Results{"1", "2"}));
}

TEST(ViconControlTest, OperatorsBindAsInIcon) {
  // `&` is the loosest: an assignment or an alternation is a side of it.
  EXPECT_EQ(run("1 | 2 & 3"), (Results{"3", "3"}));
  EXPECT_EQ(run("x := 1 & 2\nx"), Results{"1"});
  EXPECT_EQ(run("x := 4 & x > 9 | x"), Results{"4"});
  EXPECT_EQ(run("if x := 4 & y := 5 then x * 10 + y"), Results{"45"});
  // `to` is looser than `|`, and `:=` than both.
  EXPECT_EQ(run("1 | 2 to 2"), (Results{"1", "2", "2"}));
  EXPECT_EQ(run("every x := 1 | 5 to 6 do write(x)\nx"),
            (Results{"1", "2", "3", "4", "5", "6", "5", "6", "6"}));
  // `\\` is tighter than arithmetic, looser than `-` and `!`, and groups to the
  // left.
  EXPECT_EQ(run("1 to 9 \\ 2"),
            (Results{"1", "2", "3", "4", "5", "6", "7", "8", "9"}));
  EXPECT_EQ(run("10 + (1 to 9) \\ 2"), (Results{"11", "12"}));
  EXPECT_EQ(run("!\"abc\" \\ 2"), (Results{"a", "b"}));
  EXPECT_EQ(run("(1 to 9) \\ 3 \\ 2"), (Results{"1", "2"}));
  EXPECT_EQ(run("(5 | 6 | 7) \\ 1 | 9"), (Results{"5", "9"}));
}

TEST(ViconControlTest, AReturnIsTheLastThingAProcedureDoes) {
  EXPECT_EQ(run("procedure p() return 1 to 3 end\np()"), Results{"1"});
  EXPECT_EQ(run("procedure p() every i := 1 to 5 do return i; 9 end\np()"),
            Results{"1"});
  EXPECT_EQ(run("procedure p(a) if a > 1 then return 5; 6 end\n"
                "p(1) | p(2)"),
            (Results{"6", "5"}));
  EXPECT_EQ(run("procedure p() (1 to 3) & fail end\np() | 4"), Results{"4"});
  // What the caller left open is its own.
  EXPECT_EQ(run("procedure p() return 1 to 3 end\n(10 | 20) + p()"),
            (Results{"11", "21"}));
}

TEST(ViconControlTest, TextIsJoinedAndTakenApart) {
  EXPECT_EQ(run("1 || 2"), Results{"12"});
  EXPECT_EQ(run("\"ab\" || 12"), Results{"ab12"});
  EXPECT_EQ(run("!\"abc\""), (Results{"a", "b", "c"}));
  EXPECT_EQ(run("!\"\""), Results{});
  EXPECT_EQ(run("!\"h\u00e9\u20ac\""), (Results{"h", "\u00e9", "\u20ac"}));
  EXPECT_TRUE(failsWith("\"a\" + 4", "not a number"));
}

TEST(ViconControlTest, ARemainderKeepsItsFraction) {
  EXPECT_EQ(run("5.5 % 2"), Results{"1.5"});
  EXPECT_EQ(run("-5.5 % 2"), Results{"-1.5"});
  EXPECT_EQ(run("7 % 3"), Results{"1"});
  EXPECT_EQ(run("-7 % 3"), Results{"-1"});
}

TEST(ViconControlTest, ANameThatNothingSetsIsRefused) {
  EXPECT_TRUE(failsWith("total := 5\nwrite(totl)", "2:7: nothing sets totl"));
  // What another procedure sets is its own.
  EXPECT_TRUE(failsWith("procedure p() t := 1 end\nprocedure q() t end\nq()",
                        "nothing sets t"));
  EXPECT_EQ(run("procedure p() q + 1 end\nq := 4\np()"), Results{"5"});
  // One that is set somewhere is false until then, as a bare global is.
  EXPECT_EQ(run("if 1 > 2 then x := 5\nx"), Results{"false"});
  EXPECT_EQ(run("global n\nprocedure up() n := n + 1 end\nup()\nup()\nn"),
            Results{"2"});
}

TEST(ViconControlTest, WhatCannotBeWorkedOutSaysSo) {
  EXPECT_TRUE(failsWith("5 / 0", "division by zero"));
  EXPECT_TRUE(failsWith("5 % 0", "division by zero"));
  EXPECT_TRUE(failsWith("x := 0\n5 / x", "division by zero"));
  EXPECT_TRUE(failsWith("9223372036854775807 + 1", "overflow"));
  EXPECT_TRUE(failsWith("(1 to 3 by 0) \\ 2", "by 0"));
  EXPECT_TRUE(failsWith("16rFFFFFFFFFFFFFFFFFF", "out of range"));
  EXPECT_TRUE(failsWith("procedure p() 1 end\nprocedure p() 2 end\np()",
                        "defined twice"));
}

} // namespace
} // namespace xanadu::vicon
