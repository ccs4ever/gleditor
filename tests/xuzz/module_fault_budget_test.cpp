/**
 * @file module_fault_budget_test.cpp
 * @brief The module ABI's outcome mapping and per-call budgets
 *        (vortex-module-abi.md §7.7, §7.8, §16.1 "Outcomes", "Budgets").
 */
#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <cstdint>
#include <stop_token>
#include <string>
#include <vector>

#include "../support/vortex_abi_fixture.hpp"
#include "common/xanadu/vortex/module_abi.hpp"
#include "common/xanadu/vortex/module_runtime.hpp"

namespace zigzag::vortex::abi {
namespace {

using test_support::AbiFixture;
using ::testing::HasSubstr;

struct Call {
  Invocation done;
  [[nodiscard]] const Fault *fault() const {
    const auto *failed = std::get_if<Failed>(&done.outcome);
    return failed == nullptr ? nullptr : &failed->fault;
  }
};

[[nodiscard]] Call callIn(AbiFixture &f, CallScope &scope,
                          const std::string &path, const std::string &symbol,
                          const std::vector<Value> &args,
                          const BudgetLimit &budget   = {},
                          const std::stop_token token = {}) {
  // The fixture's callables are bound before any scope opens.
  const auto callee = f.callable(path, symbol);
  EXPECT_TRUE(callee) << (callee ? "" : callee.error().message);
  return Call{f.context->invoke(scope, CallRequest{.callee       = *callee,
                                                   .positional   = args,
                                                   .named        = {},
                                                   .budget       = budget,
                                                   .cancellation = token})};
}

[[nodiscard]] Call callOnce(AbiFixture &f, const std::string &path,
                            const std::string &symbol,
                            const std::vector<Value> &args,
                            const BudgetLimit &budget   = {},
                            const ScopeOptions &options = {}) {
  auto scope = f.context->beginScope(options);
  EXPECT_TRUE(scope);
  return callIn(f, *scope, path, symbol, args, budget);
}

TEST(ModuleFaultBudgetTest, AContractFaultCarriesItsKindAndBlame) {
  AbiFixture f;
  const auto call = callOnce(f, "std:math", "div",
                             {Value{std::int64_t{1}}, Value{std::int64_t{0}}});
  ASSERT_NE(call.fault(), nullptr);
  EXPECT_EQ(call.fault()->kind, FaultKind::Contract);
  const auto *contract = std::get_if<ContractDetail>(&call.fault()->detail);
  ASSERT_NE(contract, nullptr);
  EXPECT_EQ(contract->kind, ContractViolationKind::Precondition);
  ASSERT_TRUE(call.fault()->blame.has_value());
  EXPECT_EQ(std::get<std::string>(call.fault()->blame->key), "div");
}

TEST(ModuleFaultBudgetTest, AFailingRoutineIsNoSolutionNotAnEmptySuccess) {
  AbiFixture f;
  const auto call = callOnce(f, "std:logic", "fail", {});
  ASSERT_NE(call.fault(), nullptr);
  EXPECT_EQ(call.fault()->kind, FaultKind::NoSolution);
}

TEST(ModuleFaultBudgetTest, CancellationIsCancelledAndRollsBack) {
  AbiFixture f;
  auto scope = f.context->beginScope({});
  ASSERT_TRUE(scope);
  std::stop_source stop;
  stop.request_stop();
  const auto cells = f.arena.cellCount();
  const auto call  = callIn(f, *scope, "std:math", "abs",
                            {Value{std::int64_t{-3}}}, {}, stop.get_token());
  EXPECT_TRUE(std::holds_alternative<Cancelled>(call.done.outcome));
  EXPECT_EQ(f.arena.cellCount(), cells);
  // The scope is still usable.
  const auto again =
      callIn(f, *scope, "std:math", "abs", {Value{std::int64_t{-3}}});
  EXPECT_TRUE(std::holds_alternative<Returned>(again.done.outcome));
}

TEST(ModuleFaultBudgetTest, CellsExhaustWithTheirDimensionAndTheCeilingText) {
  AbiFixture f;
  const auto call = callOnce(f, "sys:array", "iota", {Value{std::int64_t{50}}},
                             BudgetLimit{.cells = 3});
  ASSERT_NE(call.fault(), nullptr);
  EXPECT_EQ(call.fault()->kind, FaultKind::Budget);
  EXPECT_EQ(budgetDimensionOf(*call.fault()), BudgetDimension::Cells);
  EXPECT_THAT(call.fault()->message, HasSubstr("cannot allocate beyond"));
  // Usage is sampled before the rollback, so it shows the cells reached.
  EXPECT_EQ(call.done.usage.cells, 3U);
}

TEST(ModuleFaultBudgetTest, CyclesExhaustWithTheirDimension) {
  AbiFixture f;
  const auto call = callOnce(f, "std:math", "div",
                             {Value{std::int64_t{8}}, Value{std::int64_t{2}}},
                             BudgetLimit{.cycles = 1});
  ASSERT_NE(call.fault(), nullptr);
  EXPECT_EQ(call.fault()->kind, FaultKind::Budget);
  EXPECT_EQ(budgetDimensionOf(*call.fault()), BudgetDimension::Cycles);
}

TEST(ModuleFaultBudgetTest, FuelExhaustsAndSpentFuelIsNotRefunded) {
  AbiFixture f;
  const auto call = callOnce(f, "sys:array", "iota", {Value{std::int64_t{50}}},
                             BudgetLimit{.fuel = 2});
  ASSERT_NE(call.fault(), nullptr);
  EXPECT_EQ(call.fault()->kind, FaultKind::Budget);
  EXPECT_EQ(budgetDimensionOf(*call.fault()), BudgetDimension::Fuel);
  EXPECT_EQ(call.done.usage.fuel, 2U);
}

TEST(ModuleFaultBudgetTest, ScratchExhaustsWithItsDimension) {
  AbiFixture f;
  const auto call =
      callOnce(f, "std:string", "to_upper",
               {Value{TextRef{"a string longer than the scratch budget"}}},
               BudgetLimit{.scratchBytes = 4});
  ASSERT_NE(call.fault(), nullptr);
  EXPECT_EQ(call.fault()->kind, FaultKind::Budget);
  EXPECT_EQ(budgetDimensionOf(*call.fault()), BudgetDimension::ScratchBytes);
}

TEST(ModuleFaultBudgetTest, ADefaultBudgetExhaustsAtTheRootSettings) {
  RuntimeLimits limits;
  limits.callMaxCells = 2;
  AbiFixture f{limits};
  const auto call = callOnce(f, "sys:array", "iota", {Value{std::int64_t{50}}});
  ASSERT_NE(call.fault(), nullptr);
  EXPECT_EQ(call.fault()->kind, FaultKind::Budget);
  EXPECT_EQ(budgetDimensionOf(*call.fault()), BudgetDimension::Cells);
}

TEST(ModuleFaultBudgetTest, AChildCannotExceedItsParent) {
  AbiFixture f;
  const auto call = callOnce(f, "sys:array", "iota", {Value{std::int64_t{50}}},
                             BudgetLimit{.cells = 1'000},
                             ScopeOptions{.budget = {.cells = 3}});
  ASSERT_NE(call.fault(), nullptr);
  EXPECT_EQ(budgetDimensionOf(*call.fault()), BudgetDimension::Cells);
  // The scope's remainder is spent by its calls.
  auto scope = f.context->beginScope(ScopeOptions{.budget = {.cells = 12}});
  ASSERT_TRUE(scope);
  const auto first =
      callIn(f, *scope, "sys:array", "iota", {Value{std::int64_t{4}}});
  ASSERT_TRUE(std::holds_alternative<Returned>(first.done.outcome));
  const auto spent = first.done.usage.cells;
  ASSERT_GT(spent, 0U);
  const auto second =
      callIn(f, *scope, "sys:array", "iota",
             {Value{std::int64_t{static_cast<std::int64_t>(12 - spent + 1)}}});
  ASSERT_NE(second.fault(), nullptr);
  EXPECT_EQ(budgetDimensionOf(*second.fault()), BudgetDimension::Cells);
}

TEST(ModuleFaultBudgetTest, TheOwnersLimitsAreRestoredAfterEachCall) {
  AbiFixture f;
  const auto ceiling = f.arena.allocationLimit();
  const auto scratch = f.arena.scratchLimit();
  const auto fuel    = f.arena.workRemaining();
  const auto frames  = f.vm.frameLimits();
  const auto failed =
      callOnce(f, "sys:array", "iota", {Value{std::int64_t{50}}}, {.cells = 1});
  ASSERT_NE(failed.fault(), nullptr);
  EXPECT_EQ(f.arena.allocationLimit(), ceiling);
  EXPECT_EQ(f.arena.scratchLimit(), scratch);
  EXPECT_EQ(f.arena.workRemaining(), fuel);
  EXPECT_EQ(f.vm.frameLimits().maxDepth, frames.maxDepth);
  EXPECT_EQ(f.vm.frameLimits().maxBackingCells, frames.maxBackingCells);
}

TEST(ModuleFaultBudgetTest, TenThousandDefaultCallsEachSucceed) {
  RuntimeLimits limits;
  limits.callMaxFuel = 10'000;
  AbiFixture f{limits};
  auto scope = f.context->beginScope({});
  ASSERT_TRUE(scope);
  for (int i = 0; i < 10'000; ++i) {
    const auto call =
        callIn(f, *scope, "std:math", "abs", {Value{std::int64_t{-i}}});
    ASSERT_TRUE(std::holds_alternative<Returned>(call.done.outcome))
        << "call " << i << ": "
        << (call.fault() != nullptr ? call.fault()->message : "");
  }
  // One call that spends more than the root fuel fails.
  const auto big =
      callIn(f, *scope, "sys:array", "iota", {Value{std::int64_t{20'000}}});
  ASSERT_NE(big.fault(), nullptr);
  EXPECT_EQ(big.fault()->kind, FaultKind::Budget);
}

TEST(ModuleFaultBudgetTest, RuntimeCreateRefusesAZeroLimit) {
  RuntimeLimits limits;
  limits.callMaxCells = 0;
  const auto made     = Runtime::create({.limits = limits});
  ASSERT_FALSE(made);
  EXPECT_EQ(made.error().kind, FaultKind::Malformed);
  EXPECT_THAT(made.error().message, HasSubstr("vortex.call.max_cells"));
}

TEST(ModuleFaultBudgetTest, TheContextsStdlibRunsUnderTheCallSettings) {
  RuntimeLimits limits;
  limits.callMaxCycles     = 1234;
  limits.goalMaxIterations = 77;
  AbiFixture f{limits};
  EXPECT_EQ(f.stdlib.callCycleBudget(), 1234U);
  EXPECT_EQ(f.stdlib.goalIterationBound(), 77U);
}

} // namespace
} // namespace zigzag::vortex::abi
