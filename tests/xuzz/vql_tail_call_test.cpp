/**
 * @file vql_tail_call_test.cpp
 * @brief DEPTHTAIL-b and TAILGEN-b of
 * design/projects/vortex-closure-recursion.md section 8: a call in tail
 * position of a VQL frame body (`$self(...)`, or a call of a frame-eligible
 * def, itself or another) is lowered to TailApplyClosure or TailInvokeFrame, so
 * a loop written as a self-call stays one frame deep. A call that is an
 * operand, and a frame that owes a guard or a postcondition, keep the plain
 * call and stop at the configured depth.
 */
#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <expected>
#include <format>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "common/xanadu/multi_store.hpp"
#include "common/xanadu/vortex/opcode_table.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"
#include "common/xanadu/vql/compiler.hpp"
#include "common/xanadu/vql/execution.hpp"
#include "common/xanadu/vql/parser.hpp"
#include "common/xanadu/vql/vql_engine.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"

namespace xanadu::vql {
namespace {

using testing::HasSubstr;
using zigzag::CellRef;
using zigzag::vortex::FrameLimits;
using zigzag::vortex::OpcodeKind;

struct Session {
  zigzag::ArenaManifold arena;
  zigzag::vortex::VortexCore core{arena};
  MultiStoreCoordinator coordinator{core};
  VQLEngine engine{coordinator};
  std::size_t depth{zigzag::vortex::defaultFrameMaxDepth};
  /// A loop of tens of thousands of iterations spends more than the default
  /// cycles, and its frames' backing cells more than the lifetime ceiling a
  /// bare VM keeps (the module runtime lifts it); a test of such a loop says
  /// so.
  std::size_t cycles{QueryExecutionOptions{}.maxCycles};
  std::size_t backingCells{FrameLimits{}.maxBackingCells};

  [[nodiscard]] FrameLimits limits() const {
    return FrameLimits{.maxDepth = depth, .maxBackingCells = backingCells};
  }

  std::optional<std::int64_t> number(const std::string_view query,
                                     std::string *message = nullptr) {
    zigzag::vortex::VortexVM vm{core};
    vm.setFrameLimits(limits());
    QueryExecutor executor(engine, vm, {.maxCycles = cycles});
    const auto result = executor.execute(query);
    if (!result) {
      if (message) *message = result.error().message;
      return std::nullopt;
    }
    return result->size() == 1 ? arena.asInt64(result->front()) : std::nullopt;
  }

  /// The number of results a query produces, or nullopt when it is refused.
  std::optional<std::size_t> rows(const std::string_view query) {
    zigzag::vortex::VortexVM vm{core};
    vm.setFrameLimits(limits());
    QueryExecutor executor(engine, vm, {.maxCycles = cycles});
    const auto result = executor.execute(query);
    return result ? std::optional{result->size()} : std::nullopt;
  }

  /// How many opcodes of `kind` the compiler generated for `query`.
  std::size_t opcodes(const std::string_view query, const OpcodeKind kind,
                      const ContractBindings &bindings = {}) {
    zigzag::vortex::VortexVM vm{core};
    CompilationOptions options;
    options.initialBindings = bindings;
    VQLCompiler compiler(coordinator, vm);
    const auto compiled = compiler.compile(query, options);
    EXPECT_TRUE(compiled.success) << compiled.errorMessage;
    return static_cast<std::size_t>(
        std::ranges::count_if(compiled.generatedOpcodes, [&](const CellRef op) {
          return vm.getOpcodeKind(op) == kind;
        }));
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
  // The typed def is a tail loop too (read-only, one return type); it answers
  // as the untyped one does.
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

TEST(VqlTailCallTest, ASelfCallOfAReturnTypedDefRunsFlat) {
  Session s;
  s.depth = 20;
  std::string message;
  // The callee declares the same return type object, so its own check
  // discharges the postcondition the replaced frame owed.
  EXPECT_EQ(s.number(R"(
      def pure count($n: Int, $acc: Int): Int := {
        if $n > 0 return count($n + -1, $acc + $n) else return ($acc)
      };
      return count(500, 0))",
                     &message),
            std::optional<std::int64_t>{sum(500)})
      << message;
}

TEST(VqlTailCallTest, ADifferentReturnTypedCalleeKeepsTheCallPlain) {
  Session s;
  s.depth = 20;
  std::string message;
  // Two defs that each declare their own type: the callee's check is not known
  // to be this frame's, so the call stays plain and stops at the depth.
  const std::string_view query = R"(
      def isEven($n: Int): Int := {
        if $n > 0 return isOdd($n + -1) else return (1)
      };
      def isOdd($n: Int): Int := {
        if $n > 0 return isEven($n + -1) else return (0)
      };
      return isEven(100))";
  EXPECT_FALSE(s.number(query, &message));
  EXPECT_THAT(message, HasSubstr("activation frame depth limit exceeded"));
  EXPECT_EQ(s.opcodes(query, OpcodeKind::TailInvokeFrame), 0U);
}

TEST(VqlTailCallTest, AReturnTypedFrameCallingAnUntypedDefKeepsTheCallPlain) {
  Session s;
  const std::string_view query = R"(
      def id($n) := $n;
      def typed($n: Int): Int := id($n);
      return typed(1))";
  EXPECT_EQ(s.opcodes(query, OpcodeKind::TailInvokeFrame), 0U);
}

// TAILGEN-a: a typed formal pushes a participating guard, which covers the
// writes the body and its callees make to the formal's cells. A def whose whole
// call graph is read-only has no write to cover, so the entry match stays and
// the push is omitted; the def's last call is then a tail call.
constexpr std::string_view typedCount   = R"(
    def count($n: Int, $acc: Int) := {
      if $n > 0 return count($n + -1, $acc + $n) else return ($acc)
    };)";
constexpr std::string_view untypedCount = R"(
    def count($n, $acc) := {
      if $n > 0 return count($n + -1, $acc + $n) else return ($acc)
    };)";

TEST(VqlTailCallTest, AReadOnlyTypedDefRunsFlatAndPushesNoGuard) {
  Session s;
  s.depth                 = 16;
  const std::string query = std::string{typedCount} + " return count(500, 0)";
  std::string message;
  EXPECT_EQ(s.number(query, &message), std::optional<std::int64_t>{sum(500)})
      << message;
  EXPECT_EQ(s.opcodes(query, OpcodeKind::PushGuard), 0U);
  EXPECT_GT(s.opcodes(query, OpcodeKind::TailInvokeFrame), 0U);
}

TEST(VqlTailCallTest, ATypedAndAnUntypedLoweringAnswerAlike) {
  Session s;
  const auto typed = s.number(std::string{typedCount} + " return count(60, 0)");
  const auto untyped =
      s.number(std::string{untypedCount} + " return count(60, 0)");
  ASSERT_TRUE(typed);
  EXPECT_EQ(typed, untyped);
  EXPECT_EQ(typed, std::optional<std::int64_t>{sum(60)});
}

TEST(VqlTailCallTest, ATypedTailLoopStillRefusesAMismatchingActual) {
  Session s;
  s.depth = 16;
  // The entry match runs on every iteration's actuals, as the prologue of the
  // def: a mismatch yields no result, in the tail and the plain lowering alike.
  const std::string typed = std::string{typedCount} + " return count(\"x\", 0)";
  const std::string plain =
      R"(def count($n: Int, $acc: Int): Int := {
        if $n > 0 return count($n + -1, $acc + $n) else return ($acc)
      }; return count("x", 0))";
  EXPECT_EQ(s.rows(typed), std::optional<std::size_t>{0});
  EXPECT_EQ(s.rows(plain), std::optional<std::size_t>{0});
}

TEST(VqlTailCallTest, ATypedDefThatWritesKeepsItsGuardAndItsPlainCalls) {
  Session s;
  const CellRef first = s.arena.makeScalarCell(std::int64_t{1});
  const ContractBindings bindings{{"first", {first}}};
  const std::string_view query =
      "def last($node: Int) := { "
      "if $node/+d.next return last($node/value(7)/+d.next[1]) "
      "else return $node/value(7); }; last($first)";
  EXPECT_GT(s.opcodes(query, OpcodeKind::PushGuard, bindings), 0U);
  EXPECT_EQ(s.opcodes(query, OpcodeKind::TailInvokeFrame, bindings), 0U);
  EXPECT_GT(s.opcodes(query, OpcodeKind::InvokeFrame, bindings), 0U);
}

TEST(VqlTailCallTest, AWhereBeforeASingleReturnedCallIsATailCall) {
  Session s;
  s.depth = 16;
  // The filter always passes, so the where is followed by the loop's `if`; a
  // tail arm ends the path and the skip label after it is the filter's failure.
  const auto program = [](const std::string_view call) {
    return std::string{"def count($n, $acc) := { let $m := $n where $m >= 0 "
                       "if $n > 0 return "} +
           std::string{call} + " else return ($acc) }; return count(500, 0)";
  };
  const std::string tail  = program("count($n + -1, $acc + $n)");
  const std::string plain = program("(0 + count($n + -1, $acc + $n))");
  std::string message;
  EXPECT_EQ(s.number(tail, &message), std::optional<std::int64_t>{sum(500)})
      << message;
  EXPECT_GT(s.opcodes(tail, OpcodeKind::TailInvokeFrame), 0U);
  // The same loop with the call as an operand is the non-tail lowering: it
  // answers alike while it fits, and stops at the depth where the tail does
  // not.
  s.depth = 1000;
  EXPECT_EQ(s.number(plain), std::optional<std::int64_t>{sum(500)});
  s.depth = 16;
  EXPECT_FALSE(s.number(plain));
}

TEST(VqlTailCallTest, AForLoopCallIsNotATailCall) {
  Session s;
  const std::string_view query = R"(
      def id($n) := $n;
      def each($n) := { for $x in ##/d.items return id($x) };
      return each(1))";
  EXPECT_EQ(s.opcodes(query, OpcodeKind::TailInvokeFrame), 0U);
}

// The one observable difference of omitting the guard (TAILGEN-a, section 9.9
// question 1): a guard is counted against `GuardLimits::maxGuards` (128), so a
// typed non-tail recursion deeper than that was refused by the guard budget
// even with a higher depth setting. A read-only def pushes none, so it runs to
// the depth; a def that may write keeps its guard and its refusal.
TEST(VqlTailCallTest, AReadOnlyTypedDefCostsNoGuardBudget) {
  Session s;
  s.depth                         = 1000;
  const std::string_view readOnly = R"(
      def total($n: Int) := {
        if $n > 0 return ($n + total($n + -1)) else return (0)
      }; return total(200))";
  // Applying a closure formal makes the def one that may write: it keeps its
  // guard, and with it the guard count.
  const std::string_view guarded = R"(
      def total($n: Int, $g) := {
        if $n > 0 return ($n + total($n + -1, $g) + $g(0)) else return (0)
      }; let $g := \($x) { return ($x) }; return total(200, $g))";
  std::string message;
  EXPECT_EQ(s.number(readOnly, &message), std::optional<std::int64_t>{sum(200)})
      << message;
  EXPECT_EQ(s.opcodes(readOnly, OpcodeKind::PushGuard), 0U);
  EXPECT_GT(s.opcodes(guarded, OpcodeKind::PushGuard), 0U);
  EXPECT_FALSE(s.number(guarded, &message));
  EXPECT_THAT(message, HasSubstr("guard"));
}

TEST(VqlTailCallTest, AFailingWhereBeforeATailCallEndsTheBlockWithNoResult) {
  Session s;
  EXPECT_EQ(s.rows("def f($n) := { let $m := $n where $m > 5 return f($n) }; "
                   "return f(1)"),
            std::optional<std::size_t>{0});
}

// TAILGEN-b: a call of any closure value in tail position replaces the frame,
// whatever expression names the callee. The callee may be a vlace closure with
// a Cell result, which the VM returns as a stream.

// n + (n-1) + .. + 1, the continuation passed in as a formal and applied in
// tail position; the callee is a variable, not `$self`.
std::string formalLoop(const int n) {
  return "let $g := \\($g, $n, $acc) { if $n > 0 return $g($g, $n + -1, $acc + "
         "$n) else return ($acc) }; return $g($g, " +
         std::to_string(n) + ", 0)";
}

TEST(VqlTailCallTest, ALoopThroughAClosureFormalRunsTenTimesTheDepthFlat) {
  Session s;
  s.depth  = 128;
  s.cycles = 10'000'000;
  std::string message;
  EXPECT_EQ(s.number(formalLoop(1280), &message),
            std::optional<std::int64_t>{sum(1280)})
      << message;
  EXPECT_GT(s.opcodes(formalLoop(5), OpcodeKind::TailApplyClosure), 0U);
}

TEST(VqlTailCallTest, TheSameLoopWithoutTheTailPositionStopsAtTheSetting) {
  Session s;
  s.depth          = 50;
  const auto plain = [](const int n) {
    return "let $g := \\($g, $n) { if $n > 0 return ($n + $g($g, $n + -1)) "
           "else return (0) }; return $g($g, " +
           std::to_string(n) + ")";
  };
  EXPECT_EQ(s.number(plain(40)), std::optional<std::int64_t>{sum(40)});
  std::string message;
  EXPECT_FALSE(s.number(plain(60), &message));
  EXPECT_THAT(message, HasSubstr("activation frame depth limit exceeded"));
}

// 12,000 deep, 750 times the depth of 16 it runs under: a VQL iteration costs
// about a quarter of a millisecond, so the design's 100,000 would take 25
// seconds.
TEST(VqlTailCallTest, TwoLambdasPassedToEachOtherRunFlat) {
  Session s;
  s.depth        = 16;
  s.cycles       = 50'000'000;
  s.backingCells = std::numeric_limits<std::size_t>::max();
  std::string message;
  const auto mutual = [](const int n) {
    return "let $even := \\($even, $odd, $n) { if $n > 0 return $odd($even, "
           "$odd, $n + -1) else return (1) }; "
           "let $odd := \\($even, $odd, $n) { if $n > 0 return $even($even, "
           "$odd, $n + -1) else return (0) }; "
           "return $even($even, $odd, " +
           std::to_string(n) + ")";
  };
  EXPECT_EQ(s.number(mutual(12'000), &message), std::optional<std::int64_t>{1})
      << message;
  EXPECT_EQ(s.number(mutual(12'001), &message), std::optional<std::int64_t>{0})
      << message;
}

TEST(VqlTailCallTest, ATailApplyAndAPlainApplyAnswerAlike) {
  Session s;
  // The same program with the call made an operand, so it stacks.
  const auto asTail = s.number(formalLoop(60));
  const auto plain  = s.number(
      "let $g := \\($g, $n, $acc) { if $n > 0 return ($g($g, $n + -1, $acc + "
       "$n)) else return ($acc) }; return $g($g, 60, 0)");
  ASSERT_TRUE(asTail);
  EXPECT_EQ(asTail, std::optional<std::int64_t>{sum(60)});
  EXPECT_EQ(plain, asTail);
}

TEST(VqlTailCallTest, AnAnonymousCalleeIsATailCallToo) {
  Session s;
  s.depth                           = 8;
  constexpr std::string_view source = R"(
      def id($h) := $h;
      def spin($g, $n) := id($g)($g, $n);
      let $g := \($g, $n) {
        if $n > 0 return spin($g, $n + -1) else return (0)
      };
      return spin($g, 80))";
  std::string message;
  EXPECT_EQ(s.number(source, &message), std::optional<std::int64_t>{0})
      << message;
  EXPECT_GT(s.opcodes(source, OpcodeKind::TailApplyClosure), 0U);
}

TEST(VqlTailCallTest, PostfixApplicationsUsePlainCallsAsOperands) {
  for (const std::string_view source : {
           R"(let $f := \($x) $x + 1; return (($f)(5) + 1))",
           R"(let $f := \($x) $x + 1; return ($f[0](5) + 1))",
           R"(return ((\($x) $x + 1)(5) + 1))",
           R"(return (\($x) { return ($x + 1) }(5) + 1))",
           R"(let $maker := \($n) \($x) $x + $n; return ($maker(1)(5) + 1))",
       }) {
    SCOPED_TRACE(source);
    Session s;
    std::string message;
    EXPECT_EQ(s.number(source, &message), std::optional<std::int64_t>{7})
        << message;
    EXPECT_GT(s.opcodes(source, OpcodeKind::ApplyClosure), 0U);
    EXPECT_EQ(s.opcodes(source, OpcodeKind::TailApplyClosure), 0U);
  }
}

TEST(VqlTailCallTest, ParenthesisedAndIndexedCalleesRunFlat) {
  for (const std::string_view call : {"($self)", "$self[0]"}) {
    SCOPED_TRACE(call);
    Session s;
    s.depth           = 8;
    const auto source = std::format(
        R"(let $f := \($n, $acc) {{
             if $n > 0 return {}($n + -1, $acc + $n) else return ($acc)
           }}; return $f(80, 0))",
        call);
    std::string message;
    EXPECT_EQ(s.number(source, &message), std::optional<std::int64_t>{sum(80)})
        << message;
    EXPECT_GT(s.opcodes(source, OpcodeKind::TailApplyClosure), 0U);
  }
}

TEST(VqlTailCallTest, DimensionSelectedCalleesRunFlatAndWorkAsOperands) {
  for (const std::string_view callee : {"($box/d.callee)", "$box[d.callee]"}) {
    SCOPED_TRACE(callee);
    Session s;
    s.depth                = 8;
    s.cycles               = 1'000'000;
    const auto dimension   = s.coordinator.resolveDimension("d.callee");
    const auto box         = s.arena.makeCell();
    const auto declaration = std::format(
        R"(let $f := \($box, $n) {{
             if $n > 0 return {}($box, $n + -1) else return (7)
           }}; return $f)",
        callee);
    zigzag::vortex::VortexVM vm{s.core};
    vm.setFrameLimits(s.limits());
    QueryExecutor executor(s.engine, vm);
    const auto closure = executor.execute(declaration);
    ASSERT_TRUE(closure) << closure.error().message;
    ASSERT_EQ(closure->size(), 1U);
    ASSERT_TRUE(
        s.arena.link(box, dimension, zigzag::DimVector::POS, closure->front()));
    s.engine.setVariable("box", box);
    const auto tail  = std::format("return {}($box, 80)", callee);
    const auto plain = std::format("return ({}($box, 80) + 1)", callee);
    std::string message;
    EXPECT_EQ(s.number(tail, &message), std::optional<std::int64_t>{7})
        << message;
    EXPECT_EQ(s.number(plain, &message), std::optional<std::int64_t>{8})
        << message;
    EXPECT_GT(s.opcodes(declaration, OpcodeKind::TailApplyClosure), 0U);
    EXPECT_GT(s.opcodes(plain, OpcodeKind::ApplyClosure, {{"box", {box}}}), 0U);
  }
}

TEST(VqlTailCallTest, ImmediateLambdaCalleesRunFlat) {
  for (const std::string_view callee : {
           R"((\($i) spin($i + -1)))",
           R"(\($i) { return spin($i + -1) })",
       }) {
    SCOPED_TRACE(callee);
    Session s;
    s.depth           = 8;
    s.cycles          = 1'000'000;
    const auto source = std::format(
        R"(def spin($n) := {{
             if $n > 0 return {}($n) else return (0)
           }}; return spin(80))",
        callee);
    std::string message;
    EXPECT_EQ(s.number(source, &message), std::optional<std::int64_t>{0})
        << message;
    EXPECT_GT(s.opcodes(source, OpcodeKind::TailApplyClosure), 0U);
  }
}

TEST(VqlTailCallTest, APostfixCallRefusesAValueThatIsNotAClosure) {
  Session s;
  std::string message;
  EXPECT_FALSE(s.number("return (42)(5)", &message));
  EXPECT_THAT(message, HasSubstr("closure"));
}

TEST(VqlTailCallTest, DoubledParenthesesPassARootlessFunctor) {
  Session s;
  constexpr std::string_view setup = R"(let $f := \($ignored, $x) $x;
                                      for $root in ## return )";
  std::string message;
  const auto ordinary = s.number(std::string{setup} + "$f(/+d.x, 5)", &message);
  ASSERT_EQ(ordinary, std::optional<std::int64_t>{5}) << message;
  EXPECT_EQ(s.number(std::string{setup} + "($f)((/+d.x), 5)", &message),
            ordinary)
      << message;
}

TEST(VqlTailCallTest, AClosureCallInAFrameWithAReturnTypeStaysPlain) {
  Session s;
  // The callee is unknown, so nothing would discharge the declared type.
  const std::string_view query = R"(
      def via($g, $n): Int := $g($n);
      let $g := \($x) { return ($x + 1) };
      return via($g, 41))";
  std::string message;
  EXPECT_EQ(s.number(query, &message), std::optional<std::int64_t>{42})
      << message;
  EXPECT_EQ(s.opcodes(query, OpcodeKind::TailApplyClosure), 0U);
  EXPECT_GT(s.opcodes(query, OpcodeKind::ApplyClosure), 0U);
}

} // namespace
} // namespace xanadu::vql
