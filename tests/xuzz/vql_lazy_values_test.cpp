/**
 * @file vql_lazy_values_test.cpp
 * @brief VQL's own lazy values (ext.lazy), with no linked call: `lazy`
 * parameters, `lazy(...)`, `force(...)`, and what the compiler refuses.
 */
#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <cstdint>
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

using testing::ElementsAre;
using testing::HasSubstr;
using testing::IsEmpty;
using zigzag::CellRef;

/// Runs for ever when it is evaluated.
constexpr std::string_view kSpin = "def spin($n) := spin($n + 1); ";

struct Session {
  zigzag::ArenaManifold arena;
  zigzag::vortex::VortexCore core{arena};
  MultiStoreCoordinator coordinator{core};
  VQLEngine engine{coordinator};
  std::int64_t bodies{0};
  std::string error;

  /// The integers a query answers; the error is in `error`.
  std::vector<std::int64_t> numbers(const std::string_view query) {
    zigzag::vortex::VortexVM vm{core};
    vm.countLazyRepeats(true);
    QueryExecutor executor(engine, vm);
    const auto result = executor.execute(query);
    bodies            = static_cast<std::int64_t>(vm.lazyCounts().bodies);
    error             = result ? std::string{} : result.error().message;
    std::vector<std::int64_t> numbers;
    if (result)
      for (const CellRef cell : *result)
        numbers.push_back(arena.asInt64(cell).value_or(-1));
    return numbers;
  }
};

TEST(VqlLazyValuesTest, AnUnusedArgumentIsNeverComputed) {
  Session s;
  EXPECT_THAT(
      s.numbers(std::string{kSpin} +
                "def first($a, $x: lazy Int) := $a + 7; first(0, spin(1))"),
      ElementsAre(7))
      << s.error;
  EXPECT_EQ(s.bodies, 0);
}

TEST(VqlLazyValuesTest, AnArgumentIsComputedOnceHoweverOftenItIsRead) {
  Session s;
  EXPECT_THAT(s.numbers("def three($x: lazy Int) := $x + $x + $x; "
                        "three(2 + 3)"),
              ElementsAre(15))
      << s.error;
  EXPECT_EQ(s.bodies, 1);
  // Passed on, it is still the one value.
  EXPECT_THAT(s.numbers("def two($x: lazy) := $x + $x; "
                        "def four($x: lazy) := two($x) + two($x); four(1 + 2)"),
              ElementsAre(12))
      << s.error;
  EXPECT_EQ(s.bodies, 1);
}

TEST(VqlLazyValuesTest, ALetHoldsALazyValue) {
  Session s;
  EXPECT_THAT(s.numbers(std::string{kSpin} +
                        "let $y := lazy(spin(1)) let $z := lazy(20 + 1) "
                        "return ($z + $z)"),
              ElementsAre(42))
      << s.error;
  EXPECT_EQ(s.bodies, 1);
  // It names the variables where it was written.
  EXPECT_THAT(s.numbers("let $a := 5 let $y := lazy($a + 1) let $a := 100 "
                        "return ($y + 0)"),
              ElementsAre(6))
      << s.error;
}

TEST(VqlLazyValuesTest, AValueReplacedByALazyOneIsNotReadAgain) {
  Session s;
  EXPECT_THAT(s.numbers("let $k := 1; return $k"), ElementsAre(1)) << s.error;
  EXPECT_THAT(s.numbers("let $k := lazy(1 + 1); return $k"), ElementsAre(2))
      << s.error;
  EXPECT_THAT(s.numbers("return ($k + 0)"), ElementsAre(2)) << s.error;
}

TEST(VqlLazyValuesTest, ForceEvaluatesAtOnce) {
  Session s;
  EXPECT_THAT(s.numbers("let $y := lazy(3 + 4) let $w := force($y) "
                        "return ($w + $w)"),
              ElementsAre(14))
      << s.error;
  EXPECT_EQ(s.bodies, 1);
  // Force of a plain value, and lazy where the value is needed at once.
  EXPECT_THAT(s.numbers("return (force(3) + lazy(4))"), ElementsAre(7))
      << s.error;
  EXPECT_EQ(s.bodies, 0);
}

TEST(VqlLazyValuesTest, ALazyParametersTypeIsCheckedWhenItIsRead) {
  Session s;
  EXPECT_THAT(s.numbers("def f($x: lazy Int) := $x; f(\"word\")"), IsEmpty())
      << s.error;
  EXPECT_EQ(s.error, "");
  EXPECT_THAT(s.numbers("def f($x: lazy Int) := 1; f(\"word\")"),
              ElementsAre(1))
      << s.error;
}

TEST(VqlLazyValuesTest, ADefaultIsLazyToo) {
  Session s;
  EXPECT_THAT(s.numbers(std::string{kSpin} +
                        "def f($a, $x: lazy Int := spin($a)) := $a; f(9)"),
              ElementsAre(9))
      << s.error;
  EXPECT_THAT(s.numbers("def f($a, $x: lazy Int := $a + 1) := $x + $x; f(9)"),
              ElementsAre(20))
      << s.error;
  EXPECT_EQ(s.bodies, 1);
}

TEST(VqlLazyValuesTest, AClosureTakesALazyArgument) {
  Session s;
  EXPECT_THAT(s.numbers(std::string{kSpin} +
                        "let $f := \\($x) 3 return $f(lazy(spin(1)))"),
              ElementsAre(3))
      << s.error;
  EXPECT_THAT(s.numbers("let $f := \\($x) $x + $x return $f(lazy(1 + 2))"),
              ElementsAre(6))
      << s.error;
  EXPECT_EQ(s.bodies, 1);
}

TEST(VqlLazyValuesTest, AnArmsOwnBindingDoesNotReachTheNext) {
  Session s;
  const std::string pick = "def weave pick($c, $x: lazy Int) := { "
                           "if ($c = 1) weave { let $x := 5 } "
                           "else return ($x + 1) }; ";
  EXPECT_THAT(s.numbers(pick + "pick(2, 3 + 4)"), ElementsAre(8)) << s.error;
}

TEST(VqlLazyValuesTest, AClosureHasTheVariablesOfALazyParametersType) {
  Session s;
  // The type is checked where $x is read, which is inside the closure.
  EXPECT_THAT(
      s.numbers("def g($y: Int, $x: lazy Cell { +d.none: Int := $y }) := { "
                "let $h := \\($z: Int) { return ($x + $z) }; "
                "return $h(1) }; g(5, 3 + 4)"),
      ElementsAre(8))
      << s.error;
}

TEST(VqlLazyValuesTest, ADefaultsEffectIsRefusedWhereTheCallLeavesItOut) {
  Session s;
  const std::string make = "def make($a, $b := %\"made\") := $a; ";
  EXPECT_THAT(s.numbers(make + "let $y := lazy(make(1)) return $y"), IsEmpty());
  EXPECT_THAT(s.error, HasSubstr("cannot have an effect"));
  EXPECT_THAT(s.numbers(make + "let $y := lazy(make(1, 2)) return $y"),
              ElementsAre(1))
      << s.error;
}

TEST(VqlLazyValuesTest, AnEffectIsRefusedInALazyExpression) {
  Session s;
  EXPECT_THAT(s.numbers("let $y := lazy(%\"new\") return 1"), IsEmpty());
  EXPECT_THAT(s.error, HasSubstr("cannot have an effect"));
  EXPECT_THAT(s.numbers("def make($n) := %\"new\"; "
                        "let $y := lazy(make(1)) return 1"),
              IsEmpty());
  EXPECT_THAT(s.error, HasSubstr("cannot have an effect"));
}

TEST(VqlLazyValuesTest, ADefNamedLazyIsStillADef) {
  Session s;
  EXPECT_THAT(s.numbers("def lazy($x) := $x + 1; lazy(1)"), ElementsAre(2))
      << s.error;
}

} // namespace
} // namespace xanadu::vql
