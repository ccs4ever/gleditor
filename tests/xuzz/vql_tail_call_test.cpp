/**
 * @file vql_tail_call_test.cpp
 * @brief DEPTHTAIL-b of design/projects/vortex-closure-recursion.md section 8:
 * a call in tail position of a VQL frame body (`$self(...)`, or a call of a
 * frame-eligible def, itself or another) is lowered to TailApplyClosure or
 * TailInvokeFrame, so a loop written as a self-call stays one frame deep. A
 * call that is an operand, and a frame that owes a guard or a postcondition,
 * keep the plain call and stop at the configured depth.
 */
#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "common/xanadu/multi_store.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"
#include "common/xanadu/vql/execution.hpp"
#include "common/xanadu/vql/vql_engine.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"

namespace xanadu::vql {
namespace {

using testing::HasSubstr;
using zigzag::CellRef;
using zigzag::vortex::FrameLimits;

struct Session {
  zigzag::ArenaManifold arena;
  zigzag::vortex::VortexCore core{arena};
  MultiStoreCoordinator coordinator{core};
  VQLEngine engine{coordinator};
  std::size_t depth{zigzag::vortex::defaultFrameMaxDepth};

  std::optional<std::int64_t> number(const std::string_view query,
                                     std::string *message = nullptr) {
    zigzag::vortex::VortexVM vm{core};
    vm.setFrameLimits(FrameLimits{.maxDepth = depth});
    QueryExecutor executor(engine, vm);
    const auto result = executor.execute(query);
    if (!result) {
      if (message) *message = result.error().message;
      return std::nullopt;
    }
    return result->size() == 1 ? arena.asInt64(result->front()) : std::nullopt;
  }
};

// n + (n-1) + .. + 1 accumulated by a self-call that is the whole return.
constexpr std::string_view tailLambda = R"(let $f := \($n, $acc) {
    if $n > 0 return $self($n + -1, $acc + $n) else return ($acc)
  }; return $f({}, 0))";

std::string tailLoop(const int n) {
  std::string query{tailLambda};
  query.replace(query.find("{}"), 2, std::to_string(n));
  return query;
}

constexpr std::int64_t sum(const std::int64_t n) { return n * (n + 1) / 2; }

TEST(VqlTailCallTest, ASelfTailLoopRunsTenTimesThePastTheDepthLimit) {
  Session s;
  s.depth = 128;
  std::string message;
  EXPECT_EQ(s.number(tailLoop(1280), &message),
            std::optional<std::int64_t>{sum(1280)})
      << message;
}

TEST(VqlTailCallTest, ATailLoopRunsUnderADepthOfFour) {
  Session s;
  s.depth = 4;
  std::string message;
  EXPECT_EQ(s.number(tailLoop(300), &message),
            std::optional<std::int64_t>{sum(300)})
      << message;
}

TEST(VqlTailCallTest, ANonTailRecursionStillStopsAtTheConfiguredDepth) {
  Session s;
  s.depth        = 50;
  const auto non = [](const int n) {
    return "let $f := \\($n) { if $n > 0 return ($n + $self($n + -1)) else "
           "return (0) }; return $f(" +
           std::to_string(n) + ")";
  };
  EXPECT_EQ(s.number(non(40)), std::optional<std::int64_t>{sum(40)});
  std::string message;
  EXPECT_FALSE(s.number(non(60), &message));
  EXPECT_THAT(message, HasSubstr("activation frame depth limit exceeded"));
}

TEST(VqlTailCallTest, ADefCallingItselfInTailPositionRunsFlat) {
  Session s;
  s.depth = 16;
  std::string message;
  EXPECT_EQ(s.number(R"(
      def count($n, $acc) := {
        if $n > 0 return count($n + -1, $acc + $n) else return ($acc)
      };
      return count(500, 0))",
                     &message),
            std::optional<std::int64_t>{sum(500)})
      << message;
}

TEST(VqlTailCallTest, MutualTailCallsBetweenDefsRunFlat) {
  Session s;
  s.depth = 16;
  std::string message;
  EXPECT_EQ(s.number(R"(
      def isEven($n) := {
        if $n > 0 return isOdd($n + -1) else return (1)
      };
      def isOdd($n) := {
        if $n > 0 return isEven($n + -1) else return (0)
      };
      return isEven(401))",
                     &message),
            std::optional<std::int64_t>{0})
      << message;
}

TEST(VqlTailCallTest, AValueBodyThatIsACallForwardsItsResult) {
  Session s;
  s.depth = 4;
  std::string message;
  EXPECT_EQ(s.number(R"(
      def inc($n) := $n + 1;
      def viaInc($n) := inc($n);
      def twice($n) := viaInc($n);
      return twice(41))",
                     &message),
            std::optional<std::int64_t>{42})
      << message;
}

TEST(VqlTailCallTest, TheTailAndTheTypedLoweringsAnswerAlike) {
  Session s;
  // The typed formals and return type keep the call plain (the frame owes a
  // guard and a postcondition), so this is the non-tail lowering of the same
  // program.
  const auto typed = s.number(R"(
      def pure count($n: Int, $acc: Int): Int := {
        if $n > 0 return count($n + -1, $acc + $n) else return ($acc)
      };
      return count(60, 0))");
  const auto tail  = s.number(R"(
      def count($n, $acc) := {
        if $n > 0 return count($n + -1, $acc + $n) else return ($acc)
      };
      return count(60, 0))");
  ASSERT_TRUE(typed);
  EXPECT_EQ(typed, tail);
  EXPECT_EQ(tail, std::optional<std::int64_t>{sum(60)});
}

TEST(VqlTailCallTest, ATypedFrameKeepsItsCallsPlainAndStopsAtTheDepth) {
  Session s;
  s.depth = 20;
  std::string message;
  EXPECT_FALSE(s.number(R"(
      def pure count($n: Int, $acc: Int): Int := {
        if $n > 0 return count($n + -1, $acc + $n) else return ($acc)
      };
      return count(100, 0))",
                        &message));
  EXPECT_THAT(message, HasSubstr("activation frame depth limit exceeded"));
}

TEST(VqlTailCallTest, ACallThroughAnotherClosureValueIsNotATailCall) {
  Session s;
  s.depth = 20;
  std::string message;
  // `$g` is known only as a value, so the call stays a plain ApplyClosure.
  EXPECT_FALSE(s.number(R"(let $g := \($n, $self2) {
        if $n > 0 return ($self2($n + -1, $self2)) else return (0)
      }; return $g(100, $g))",
                        &message));
  EXPECT_THAT(message, HasSubstr("activation frame depth limit exceeded"));
}

} // namespace
} // namespace xanadu::vql
