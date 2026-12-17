/**
 * @file closure_recursion_baseline_test.cpp
 * @brief REC0 of design/projects/vortex-closure-recursion.md: what recursion
 * through a closure value costs and does today, with no `Self` source. These
 * pin the baseline the later cards are measured against: the self-passing
 * fixpoint (option C), what a lambda that names itself by its binding does,
 * the cells and closure creations per level of a Z-style fixpoint, and the
 * frame depth at which a recursion through ApplyClosure stops.
 */
#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <cstdint>
#include <format>
#include <iostream>
#include <optional>
#include <string>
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

struct Session {
  zigzag::ArenaManifold arena;
  zigzag::vortex::VortexCore core{arena};
  MultiStoreCoordinator coordinator{core};
  VQLEngine engine{coordinator};
  std::optional<std::string> retained;

  /// Closure values and environment cells the last run created (the VM's own
  /// per-program counters), which a released program's cell count cannot show.
  zigzag::vortex::VortexVM::ClosureSpend spent{};

  std::expected<std::vector<CellRef>, QueryExecutionError>
  run(const std::string_view query, std::size_t *cycles = nullptr) {
    zigzag::vortex::VortexVM vm{core};
    QueryExecutor executor(engine, vm);
    const auto before = vm.totalCycles();
    auto result       = executor.execute(query);
    retained          = executor.programRetainedBecause();
    spent             = vm.closureSpend();
    if (cycles) *cycles = vm.totalCycles() - before;
    return result;
  }

  std::optional<std::int64_t> intAt(const std::vector<CellRef> &cells) const {
    return cells.size() == 1 ? arena.asInt64(cells.front()) : std::nullopt;
  }
};

/// The sum 1 + .. + n written as a self-passing lambda: the closure is its own
/// first actual, so no cell refers to itself. `+ -1` is subtraction (VQL has no
/// binary minus in a value expression).
constexpr std::string_view selfPassingSum = R"(
  let $sum := \($self, $n) {
    if $n > 0 return ($n + $self($self, $n + -1)) else return (0)
  };
  return $sum
)";

TEST(ClosureRecursionBaselineTest,
     ASelfPassingClosureRunsIsHeldAndOutlivesItsProgram) {
  Session s;
  const auto made = s.run(selfPassingSum);
  ASSERT_TRUE(made) << made.error().message;
  EXPECT_FALSE(s.retained) << s.retained.value_or("");
  s.engine.setVariable("g", made->front());
  const auto direct = s.run("return $g($g, 5)");
  ASSERT_TRUE(direct) << direct.error().message;
  EXPECT_EQ(s.intAt(*direct), std::optional<std::int64_t>{15});
  std::vector<CellRef> none;
  ASSERT_TRUE(s.engine.reclaim(none));
  const auto after = s.run("return $g($g, 5)");
  ASSERT_TRUE(after) << after.error().message;
  EXPECT_EQ(s.intAt(*after), std::optional<std::int64_t>{15});
}

TEST(ClosureRecursionBaselineTest, ALambdaThatNamesItsOwnBindingDoesNotRun) {
  Session s;
  // $f is not bound while its own right-hand side is being built, so the
  // call inside the body has no closure to apply: the recursion VQL has is by
  // the name of a `def`, not of a closure value.
  const auto made = s.run(R"(let $f := \($n) $f($n); return $f(1))");
  ASSERT_FALSE(made);
  // The name resolves to nothing at run time, so the apply has no closure:
  // an empty handle, refused by the apply's own words.
  EXPECT_THAT(made.error().message,
              HasSubstr("requires exactly one closure handle"));
}

/// The Z-style fixpoint: recursion borrowed from a recursive `def`, one
/// closure created per level. `$f` receives the "recur" closure.
constexpr std::string_view zFixpoint = R"(
  def fix($f) := {
    return (\($x) $f(\($v) { let $g := fix($f); return ($g($v)) }, $x))
  };
  let $sum := fix(\($rec, $n) {
    if $n > 0 return ($n + $rec($n + -1)) else return (0)
  });
  return $sum
)";

TEST(ClosureRecursionBaselineTest, ZFixpointCostPerLevelIsMeasured) {
  struct Measured {
    std::size_t cells{};
    std::size_t values{};
    std::size_t environmentCells{};
    std::size_t cycles{};
    std::optional<std::int64_t> answer;
  };
  const auto at = [](const int n) {
    Session s;
    auto made = s.run(zFixpoint);
    EXPECT_TRUE(made) << (made ? "" : made.error().message);
    Measured m;
    if (!made) return m;
    s.engine.setVariable("g", made->front());
    const auto before = s.arena.cellCount();
    const auto run    = s.run(std::format("return $g({})", n), &m.cycles);
    EXPECT_TRUE(run) << (run ? "" : run.error().message);
    m.cells            = s.arena.cellCount() - before;
    m.values           = s.spent.values;
    m.environmentCells = s.spent.environmentCells;
    if (run) m.answer = s.intAt(*run);
    return m;
  };
  const auto four  = at(4);
  const auto eight = at(8);
  EXPECT_EQ(four.answer, std::optional<std::int64_t>{10});
  EXPECT_EQ(eight.answer, std::optional<std::int64_t>{36});
  EXPECT_GT(eight.values, four.values)
      << "the fixpoint creates closures at every level";
  std::cerr << std::format(
      "REC0 pin 3 (Z fixpoint): n=4 closures={} envcells={} cycles={}; n=8 "
      "closures={} envcells={} cycles={}; per level closures={:.1f} "
      "envcells={:.1f} cycles={:.1f}\n",
      four.values, four.environmentCells, four.cycles, eight.values,
      eight.environmentCells, eight.cycles,
      (double)(eight.values - four.values) / 4.0,
      (double)(eight.environmentCells - four.environmentCells) / 4.0,
      (double)(eight.cycles - four.cycles) / 4.0);
}

TEST(ClosureRecursionBaselineTest, SelfPassingCostPerLevelIsMeasured) {
  const auto at = [](const int n) {
    Session s;
    auto made = s.run(selfPassingSum);
    EXPECT_TRUE(made);
    s.engine.setVariable("g", made->front());
    std::size_t cycles = 0;
    const auto before  = s.arena.cellCount();
    const auto run     = s.run(std::format("return $g($g, {})", n), &cycles);
    EXPECT_TRUE(run) << (run ? "" : run.error().message);
    return std::tuple{s.arena.cellCount() - before, cycles, s.spent.values};
  };
  const auto four  = at(4);
  const auto eight = at(8);
  std::cerr << std::format(
      "REC0 pin 3 (self-passing): n=4 cycles={} closures={}; n=8 cycles={} "
      "closures={}; per level cycles={:.1f}\n",
      std::get<1>(four), std::get<2>(four), std::get<1>(eight),
      std::get<2>(eight),
      (double)(std::get<1>(eight) - std::get<1>(four)) / 4.0);
  EXPECT_EQ(std::get<2>(four), std::get<2>(eight))
      << "passing the closure creates none per level";
}

TEST(ClosureRecursionBaselineTest, TheFrameDepthAtWhichARecursionStops) {
  // FrameLimits::maxDepth is 128 and VQL emits no tail call, so a recursion
  // through ApplyClosure that is not a loop stops a little before 128 levels:
  // the first n here that is refused is the measurement REC0 reports.
  Session s;
  const auto made = s.run(selfPassingSum);
  ASSERT_TRUE(made);
  s.engine.setVariable("g", made->front());
  std::optional<int> firstRefused;
  std::string message;
  for (int n = 100; n <= 400; ++n) {
    const auto run = s.run(std::format("return $g($g, {})", n));
    if (!run) {
      firstRefused = n;
      message      = run.error().message;
      break;
    }
  }
  ASSERT_TRUE(firstRefused) << "a recursion of 400 levels must be refused";
  EXPECT_THAT(message, HasSubstr("activation frame depth limit exceeded"));
  // Each level is one frame, and the program's own frame is the first.
  EXPECT_EQ(*firstRefused, 128);
  std::cerr << "REC0 pin 4: first refused n="
            << (firstRefused ? std::to_string(*firstRefused) : "none <= 400")
            << " message=" << message << "\n";
}

} // namespace
} // namespace xanadu::vql
