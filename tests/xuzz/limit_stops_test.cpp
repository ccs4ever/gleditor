/**
 * @file limit_stops_test.cpp
 * @brief Card L2 of design/projects/limits-as-settings.md: the VM, logic,
 * solver, OR-parallel, stdlib and run-cycle bounds are `system://settings`
 * rows; each is seeded with the value it had as a constant, bites when edited,
 * reaches a running context live, and a limit stop carries its row's key as
 * data, so rewording a message cannot change the row a program names.
 */
#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <cstdint>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include "common/ui/vortex_host.hpp"
#include "common/xanadu/limits.hpp"
#include "common/xanadu/program_limits.hpp"
#include "common/xanadu/store.hpp"
#include "common/xanadu/system_docs.hpp"
#include "common/xanadu/vlace/driver.hpp"
#include "common/xanadu/vortex/or_parallel.hpp"
#include "common/xanadu/vortex/vortex_core.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"
#include "common/xanadu/vpl/execution.hpp"
#include "common/xanadu/vprolog/compiler.hpp"
#include "common/xanadu/vprolog/parser.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"
#include "common/xanadu/zigzag/budget_exhausted.hpp"

namespace {

using testing::HasSubstr;
using testing::Not;

/// A row, as it was a constant before it was a setting: its key and the value
/// it had. Written out here, not read from the registry, so a changed default
/// or a lost row fails.
struct Seeded {
  std::string_view key;
  std::int64_t value;
};

constexpr Seeded kSeeded[]{
    // frame
    {"vortex.frame.max_depth", 128},
    {"vortex.frame.max_locals_per_frame", 4096},
    {"vortex.frame.max_descriptor_records", 8192},
    // run cycles
    {"vortex.run.max_cycles", 100'000},
    {"vql.run.max_cycles", 100'000},
    {"vpl.run.max_cycles", 100'000},
    {"vlace.run.max_cycles", 100'000'000},
    {"vortex.logic.max_cycles", 10'000'000},
    // vlace's depth, once a floor of 512
    {"vlace.eval.max_depth", 512},
    // logic and solver
    {"vortex.logic.max_frame_depth", 1'000'000},
    {"vortex.logic.max_locals_per_frame", 65'536},
    {"vprolog.solve.max_solutions", 100},
    {"vortex.logic.max_provider_arity", 5},
    {"vortex.logic.max_relation_arity", 8},
    // OR-parallel
    {"vortex.or_parallel.max_cycles", 100'000},
    {"vortex.or_parallel.max_path_steps", 65'535},
    // the bounds the inventory missed
    {"vortex.io.max_input_bytes", 67'108'864},
    {"vortex.promote.max_cells", 65'536},
};

/// A settings store holding the one row @p name with @p value.
std::unique_ptr<xanadu::Store> storeWith(const std::string_view name,
                                         const std::int64_t value) {
  auto owned  = std::make_unique<xanadu::Store>();
  auto &store = *owned;
  store.setSystem(true);
  auto head = xanadu::initializeSystemStoreGenesis(
      store, xanadu::SystemDocKind::Settings);
  xanadu::SettingSpec spec;
  spec.name  = std::string{name};
  spec.notes = "test";
  spec.schemas.push_back(
      {{std::string{"integer"}}, {xanadu::CellValue{value}}});
  head = xanadu::ensureSetting(store, head, spec);
  store.repointCurrentVersion(head);
  return owned;
}

TEST(LimitStopsTest, EveryNewRowIsSeededWithItsOldDefaultAndNamesItsRole) {
  for (const auto &[key, value] : kSeeded) {
    const auto row = xanadu::findLimit(key);
    ASSERT_TRUE(row) << key << " is not a registry row";
    EXPECT_EQ(row->get().fallback, value) << key;
    EXPECT_THAT(row->get().notes, HasSubstr("Role: ")) << key;
    EXPECT_THAT(row->get().notes, HasSubstr("(unit: ")) << key;
    EXPECT_EQ(xanadu::EngineLimits{}.value(key), value) << key;
  }
}

TEST(LimitStopsTest, ARowTiedToAFixedLayoutHasThatLayoutsMaximum) {
  const auto closure =
      xanadu::findLimit("vortex.closure.max_metadata_relations");
  ASSERT_TRUE(closure);
  EXPECT_LE(closure->get().max, 64);
  const auto path = xanadu::findLimit("vortex.or_parallel.max_path_steps");
  ASSERT_TRUE(path);
  EXPECT_EQ(path->get().max, 65'535);
  const auto arity = xanadu::findLimit("vortex.logic.max_relation_arity");
  ASSERT_TRUE(arity);
  EXPECT_EQ(arity->get().max, 255);
}

// -- frame depth, through a host, live ----------------------------------------

std::string sumTo(const int n) {
  return "let $f := \\($n) { if $n > 0 return ($n + $self($n + -1)) else "
         "return (0) }; return $f(" +
         std::to_string(n) + ")";
}

TEST(LimitStopsTest,
     AFrameDepthStopCarriesItsRowAsDataAndAnEditReachesALiveHost) {
  zigzag::vortex::VortexHost host;
  const auto before = host.executeVQLChecked(sumTo(200));
  ASSERT_FALSE(before);
  EXPECT_EQ(before.error().limitKey, "vortex.frame.max_depth");

  // The same running host, a settings edit: the row is read again and applied.
  const auto store = storeWith("vortex.frame.max_depth", 600);
  host.loadConfigFromStore(*store);
  const auto after = host.executeVQLChecked(sumTo(200));
  EXPECT_TRUE(after) << (after ? "" : after.error().message);
}

TEST(LimitStopsTest, TheVqlRunCeilingBitesAtAnEditedValueAndIsLive) {
  zigzag::vortex::VortexHost host;
  EXPECT_TRUE(host.executeVQLChecked(sumTo(20)));
  const auto store = storeWith("vql.run.max_cycles", 5);
  host.loadConfigFromStore(*store);
  const auto starved = host.executeVQLChecked(sumTo(20));
  ASSERT_FALSE(starved);
  EXPECT_EQ(starved.error().category,
            xanadu::vql::QueryExecutionError::Category::Budget);
  EXPECT_EQ(starved.error().limitKey, "vql.run.max_cycles");
}

// -- logic and solver ---------------------------------------------------------

struct Prolog {
  zigzag::ArenaManifold arena;
  zigzag::vortex::VortexCore core{arena};
  xanadu::vprolog::Compiler compiler{core};

  void consult(const std::string &source) {
    xanadu::vprolog::Parser parser(source);
    compiler.compileProgram(parser.parseProgram());
  }
};

TEST(LimitStopsTest, TheLogicCycleRowBitesAndTheStopCarriesItAsData) {
  Prolog p;
  p.consult("loop :- loop.");
  const auto query = p.compiler.compileQuery("loop.");
  auto limits      = xanadu::EngineLimits{};
  ASSERT_TRUE(limits.set("vortex.logic.max_cycles", 500));
  limits.apply(p.compiler.stdlib());
  try {
    (void)p.compiler.solveOnce(query);
    FAIL() << "the cycle budget did not stop the loop";
  } catch (const std::exception &error) {
    EXPECT_EQ(zigzag::limitKeyOf(error), "vortex.logic.max_cycles");
  }
}

TEST(LimitStopsTest, TheSolutionCapIsARowAndAMoreSpecificCallerStillWins) {
  Prolog p;
  p.consult("n(1). n(2). n(3). n(4). n(5).");
  const auto query = p.compiler.compileQuery("n(X).");
  EXPECT_EQ(p.compiler.solve(query).size(), 5U);
  auto limits = xanadu::EngineLimits{};
  ASSERT_TRUE(limits.set("vprolog.solve.max_solutions", 2));
  limits.apply(p.compiler.stdlib());
  EXPECT_EQ(p.compiler.solve(query).size(), 2U);
  EXPECT_EQ(p.compiler.solve(query, 4).size(), 4U);
}

TEST(LimitStopsTest, ALogicFrameDepthStopNamesTheLogicRowNotTheVmOne) {
  Prolog p;
  p.consult("deep(0). deep(N) :- N > 0, M is N - 1, deep(M), true.");
  auto limits = xanadu::EngineLimits{};
  ASSERT_TRUE(limits.set("vortex.logic.max_frame_depth", 20));
  limits.apply(p.compiler.vm());
  limits.apply(p.compiler.stdlib());
  const auto query = p.compiler.compileQuery("deep(500).");
  try {
    (void)p.compiler.solveOnce(query);
    FAIL() << "the depth did not stop the recursion";
  } catch (const std::exception &error) {
    EXPECT_EQ(zigzag::limitKeyOf(error), "vortex.logic.max_frame_depth");
  }
}

// -- OR-parallel --------------------------------------------------------------

TEST(LimitStopsTest, TheSparkPathRowBoundsADecodedPath) {
  zigzag::vortex::OrParallelSpark spark;
  spark.deweyPath = {0, 1, 2, 3};
  const auto wire = zigzag::vortex::encodeOrParallelSpark(spark);
  EXPECT_TRUE(zigzag::vortex::decodeOrParallelSpark(wire));
  const zigzag::vortex::OrParallelLimits tight{.maxPathSteps = 2};
  EXPECT_FALSE(zigzag::vortex::decodeOrParallelSpark(wire, tight));
}

// -- vlace: its own depth row, lower or higher --------------------------------

constexpr std::string_view kRecursion =
    "letrec count = fn n => if n == 0 then 0 else 1 + count (n - 1) in "
    "count 100";

xanadu::EngineLimits vlaceDepth(const std::int64_t depth) {
  auto limits = xanadu::EngineLimits{};
  EXPECT_TRUE(limits.set("vlace.eval.max_depth", depth));
  return limits;
}

TEST(LimitStopsTest, VlaceDepthCanGoBelowItsOldFloorOfFiveHundredAndTwelve) {
  xanadu::vlace::Driver driver;
  driver.withTypeChecking(false)->withLimits(vlaceDepth(20));
  const auto stopped = driver.run(kRecursion);
  ASSERT_FALSE(stopped);
  EXPECT_EQ(stopped.error().limitKey, "vlace.eval.max_depth");
  EXPECT_EQ(xanadu::EngineLimits{}.value("vlace.eval.max_depth"), 512);
}

TEST(LimitStopsTest, VlaceDepthCanGoAboveItsDefaultToo) {
  xanadu::vlace::Driver driver;
  driver.withTypeChecking(false)->withLimits(vlaceDepth(2000));
  const auto deep = driver.run(
      "letrec count = fn n => if n == 0 then 0 else 1 + count (n - 1) in "
      "count 1500");
  ASSERT_TRUE(deep) << deep.error().detail;
  EXPECT_EQ(deep->value, "1500");
  xanadu::vlace::Driver stock;
  stock.withTypeChecking(false);
  EXPECT_FALSE(stock.run("letrec count = fn n => if n == 0 then 0 else 1 + "
                         "count (n - 1) in count 1500"));
}

TEST(LimitStopsTest, TheVlaceCycleRowBitesAndTheStopNamesIt) {
  auto limits = xanadu::EngineLimits{};
  ASSERT_TRUE(limits.set("vlace.run.max_cycles", 50));
  xanadu::vlace::Driver driver;
  driver.withTypeChecking(false)->withLimits(limits);
  const auto stopped = driver.run(kRecursion);
  ASSERT_FALSE(stopped);
  EXPECT_EQ(stopped.error().limitKey, "vlace.run.max_cycles");
}

// -- vpl ----------------------------------------------------------------------

TEST(LimitStopsTest, TheVplCycleRowBitesAndTheStopNamesIt) {
  zigzag::ArenaManifold arena;
  zigzag::vortex::VortexCore core(arena);
  zigzag::vortex::VortexVM vm(core);
  xanadu::vpl::Executor executor(core, vm);
  const auto stopped = executor.execute("1 + 2 + 3 + 4", 1);
  ASSERT_FALSE(stopped);
  EXPECT_EQ(stopped.error().stage, xanadu::vpl::ExecutionError::Stage::Budget);
  EXPECT_EQ(stopped.error().limitKey, "vpl.run.max_cycles");
}

// -- the stop names the row from data, never from words -----------------------

TEST(LimitStopsTest, NamingTheRowReadsTheKeyAndNeverTheMessage) {
  const xanadu::EngineLimits limits;
  const std::string words = "activation frame depth limit exceeded";
  // The old words with no key name nothing: the text is not the identity.
  EXPECT_EQ(xanadu::namingTheRow(words, std::nullopt, limits), words);
  // Any words with a key name that row, with its value and how to raise it.
  const auto named = xanadu::namingTheRow("something else entirely",
                                          "vortex.frame.max_depth", limits);
  EXPECT_THAT(named, HasSubstr("(vortex.frame.max_depth = 128;"));
  EXPECT_THAT(named, HasSubstr("--limit"));
  EXPECT_THAT(named, HasSubstr("system://settings"));
  // A key that is not a row is not named.
  EXPECT_THAT(xanadu::namingTheRow("x", "no.such.row", limits),
              Not(HasSubstr("no.such.row")));
}

// A consumer that must tell a cycle stop from a fuel stop (the agent executor
// and reconciler) reads the counter the result carries, never its message.
TEST(LimitStopsTest, ACycleStopAndAFuelStopAreToldApartByDataNotWords) {
  using zigzag::BudgetDimension;
  auto cycles = zigzag::vortex::ExecutionResult::budgetFailure(
      "some other wording", BudgetDimension::Cycles);
  auto fuel = zigzag::vortex::ExecutionResult::budgetFailure(
      "Exceeded max cycles", BudgetDimension::Fuel);
  EXPECT_EQ(cycles.budgetDimension(), BudgetDimension::Cycles);
  EXPECT_EQ(fuel.budgetDimension(), BudgetDimension::Fuel);

  zigzag::ArenaManifold arena;
  arena.setExecutionLimits(1, 0, 0);
  try {
    for (int i = 0; i < 5; ++i) (void)arena.makeCell("x");
    FAIL() << "the arena fuel did not run out";
  } catch (const std::exception &error) {
    const auto fault = zigzag::vortex::faultOf(error);
    ASSERT_TRUE(fault);
    EXPECT_EQ(fault->dimension, BudgetDimension::Fuel);
  }
}

TEST(LimitStopsTest, RewordingAThrownStopLeavesItsKeyUnchanged) {
  const zigzag::BudgetExhausted first("one wording", "vortex.logic.max_cycles");
  const zigzag::BudgetExhausted second("a different wording",
                                       "vortex.logic.max_cycles");
  EXPECT_EQ(zigzag::limitKeyOf(first), zigzag::limitKeyOf(second));
  const zigzag::LimitExceeded other("one wording", "vortex.io.max_input_bytes");
  EXPECT_EQ(zigzag::limitKeyOf(other), "vortex.io.max_input_bytes");
  EXPECT_FALSE(zigzag::limitKeyOf(std::runtime_error("activation frame depth "
                                                     "limit exceeded")));
}

} // namespace
