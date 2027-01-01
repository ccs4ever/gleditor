/**
 * @file vicon_lazy_test.cpp
 * @brief Lazy values in Vicon with no other language involved (ext.lazy):
 *        `delay e`, defaults for parameters, and where a value is evaluated.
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

TEST(ViconLazyTest, ADelayedExpressionIsAValueLikeAnyOther) {
  EXPECT_EQ(run("x := delay 3 + 4\nx * 2"), Results{"14"});
  EXPECT_EQ(run("delay (3 + 4)"), Results{"7"});
  EXPECT_EQ(run("x := delay \"a\" || \"b\"\ny := x\ny || x"), Results{"abab"});
  EXPECT_EQ(run("-(delay 5)"), Results{"-5"});
  EXPECT_EQ(run("1 to (delay 3)"), (Results{"1", "2", "3"}));
  EXPECT_EQ(run("(1 to 9) \\ (delay 2)"), (Results{"1", "2"}));
  EXPECT_EQ(run("3 < (delay 5)"), Results{"5"});
}

TEST(ViconLazyTest, DelayIsStillANameWhereNothingFollowsIt) {
  EXPECT_EQ(run("delay := 4\ndelay - 1"), Results{"3"});
  EXPECT_EQ(run("procedure delay(x) x + 1 end\ndelay(1)"), Results{"2"});
}

TEST(ViconLazyTest, AnUnusedArgumentIsNeverComputed) {
  // Division by zero is a fault, so computing it could not go unnoticed.
  EXPECT_EQ(run("procedure first(a, b) a end\nfirst(1, delay 1 / 0)"),
            Results{"1"});
  EXPECT_EQ(run("procedure pick(c, a, b) if c > 0 then a else b end\n"
                "pick(1, delay 10, delay 1 / 0)"),
            Results{"10"});
}

TEST(ViconLazyTest, OnlyTheFirstResultIsKept) {
  EXPECT_EQ(run("x := delay (1 to 3)\nx"), Results{"1"});
  EXPECT_EQ(run("x := delay (1 to 3)\nx + (10 | 20)"), (Results{"11", "21"}));
}

TEST(ViconLazyTest, AFailureInsideFailsWhateverLooks) {
  EXPECT_EQ(run("x := delay (1 > 2)\nx"), Results{});
  EXPECT_EQ(run("x := delay (1 > 2)\nx | 5"), Results{"5"});
  EXPECT_EQ(run("x := delay (1 > 2)\nif x + 1 then 1 else 2"), Results{"2"});
}

TEST(ViconLazyTest, TheNamesInItAreTheOnesItWasMadeWith) {
  EXPECT_EQ(run("a := 1\nx := delay a + 1\na := 100\nx"), Results{"2"});
  // What it assigns is its own, and gone when it is done.
  EXPECT_EQ(run("a := 1\nx := delay {a := a + 5; a * 2}\nx + a"),
            Results{"13"});
  EXPECT_EQ(run("a := 1\nx := delay delay a + 1\na := 7\nx"), Results{"2"});
}

TEST(ViconLazyTest, ItRunsInTheMiddleOfTheProcedureItCalls) {
  // p looks at its argument, whose expression calls p again: the cells of the
  // outer call come back when the inner one is done.
  EXPECT_EQ(run("procedure p(x, y) y * 100 + x end\n"
                "p(delay p(2, 3), 7)"),
            Results{"1002"});
  EXPECT_EQ(run("procedure p(x) (1 to 2) * 10 + x end\n"
                "p(delay p(3))"),
            (Results{"23", "33"}));
}

TEST(ViconLazyTest, AParameterDefaultIsComputedWhenItIsUsed) {
  EXPECT_EQ(run("procedure p(x, y := x * 2) x + y end\np(1) + p(1, 1)"),
            Results{"5"});
  EXPECT_EQ(run("procedure p(x, y := 1 / 0) x end\np(8)"), Results{"8"});
  EXPECT_EQ(run("procedure p(x, y := 5) x + y end\np(8)"), Results{"13"});
}

TEST(ViconLazyTest, ItIsEvaluatedAnewOnEachTurnAndInEachCall) {
  // The cell that an operator looks at its value in held a number before.
  EXPECT_EQ(run("i := 0\nwhile i < 3 do { i := i + 1; write(delay 7) }"),
            (Results{"7", "7", "7", ""}));
  EXPECT_EQ(run("procedure p(a) a + 0 end\np(1)\np(delay 7)"), Results{"7"});
  EXPECT_EQ(run("procedure p(a := 3 + 4) a + 0 end\np()\np() | p()"),
            (Results{"7", "7"}));
}

TEST(ViconLazyTest, AVariableKeepsAValueWhoseEvaluationFailed) {
  EXPECT_EQ(run("every x := delay (0 > 1) do x\nx | 5"), Results{"5"});
  EXPECT_EQ(run("every x := delay (3 + 4)\nx"), Results{"7"});
}

TEST(ViconLazyTest, ItMayNotWrite) {
  EXPECT_NE(run("x := delay write(1)\nx").front().find("may not write"),
            std::string::npos);
  EXPECT_NE(run("procedure p() write(1) end\nx := delay p()\nx")
                .front()
                .find("it calls p"),
            std::string::npos);
}

TEST(ViconLazyTest, ElementsOfWhatIsNoListAreRefused) {
  EXPECT_TRUE(run("!5").front().contains("vicon: run: "));
}

} // namespace
} // namespace xanadu::vicon
