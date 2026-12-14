/**
 * @file execution_fault_kind_test.cpp
 * @brief H1: a failed VM run says what kind of refusal it was through
 *        ExecutionResult::fault, and every consumer dispatches on that kind.
 *        The messages here are chosen to prove no consumer reads them.
 */
#include <gtest/gtest.h>

#include <stdexcept>
#include <stop_token>

// First, so it is shown to stand alone: the module ABI's consumer header names
// fault kinds through it without the engine header.
#include "common/xanadu/vortex/fault_kind.hpp"

#include "common/xanadu/vortex/vortex_core.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"
#include "common/xanadu/zigzag/budget_exhausted.hpp"

namespace {

using zigzag::vortex::CellValue;
using zigzag::vortex::ExecutionResult;
using zigzag::vortex::FaultKind;
using zigzag::vortex::OpcodeKind;

struct Rig {
  zigzag::ArenaManifold arena;
  zigzag::vortex::VortexCore core{arena};
  zigzag::vortex::VortexVM vm{core};

  /// An Assert(false, message) program: the VM's own failure, whose text the
  /// test chooses.
  ExecutionResult assertFalse(const std::string &message,
                              const std::size_t maxCycles = 100) {
    const auto op   = vm.mintOpcode(OpcodeKind::Assert, "#assert");
    const auto cond = arena.makeCell();
    const auto text = arena.makeCell();
    core.writeValue(cond, 0, std::nullopt, CellValue{false});
    core.writeValue(text, 0, std::nullopt, CellValue{message});
    core.bindInput(op, cond);
    core.bindInput(op, text);
    return vm.run(vm.spawnCursor(op, "fault_test"), maxCycles);
  }
};

TEST(ExecutionFaultKindTest, SpentCycleBudgetIsATypedBudgetFault) {
  Rig rig;
  const auto op   = rig.vm.mintOpcode(OpcodeKind::Nop, "#a");
  const auto next = rig.vm.mintOpcode(OpcodeKind::Nop, "#b");
  zigzag::expectWritten(rig.arena.link(op, rig.core.dims().spin, false, next));
  const auto result = rig.vm.run(rig.vm.spawnCursor(op, "fault_test"), 1);
  ASSERT_FALSE(result.success);
  EXPECT_EQ(result.fault, FaultKind::Budget);
  EXPECT_TRUE(result.budgetExhausted());
  EXPECT_EQ(result.budgetDimension(), zigzag::BudgetDimension::Cycles);
  EXPECT_EQ(result.steps, 1U);
  EXPECT_FALSE(result.stopped);
}

TEST(ExecutionFaultKindTest, BudgetWordsInAnOrdinaryFailureAreNotABudget) {
  Rig rig;
  for (const auto *words : {"Exceeded max cycles", "work budget exhausted",
                            "activation frame depth limit exceeded"}) {
    const auto result = rig.assertFalse(words);
    ASSERT_FALSE(result.success);
    EXPECT_EQ(result.errorMessage, words);
    EXPECT_FALSE(result.fault.has_value()) << words;
    EXPECT_FALSE(result.budgetExhausted()) << words;
  }
}

TEST(ExecutionFaultKindTest, ContractViolationReadsAsAContractFault) {
  ExecutionResult r;
  r.success           = false;
  r.contractViolation = zigzag::vortex::ContractViolationKind::Precondition;
  EXPECT_EQ(r.faultKind(), FaultKind::Contract);
  EXPECT_FALSE(r.budgetExhausted());
}

TEST(ExecutionFaultKindTest, ThrownBudgetExhaustedKeepsItsKindThroughTheVm) {
  EXPECT_EQ(zigzag::vortex::faultOf(zigzag::BudgetExhausted("x")),
            FaultKind::Budget);
  EXPECT_FALSE(
      zigzag::vortex::faultOf(std::runtime_error("work budget exhausted"))
          .has_value());
  ExecutionResult r{.success = false};
  std::move(r).causedBy(zigzag::BudgetExhausted("opaque"));
  EXPECT_EQ(r.fault, FaultKind::Budget);
}

TEST(ExecutionFaultKindTest, ArenaFuelRefusalIsTheTypedException) {
  zigzag::ArenaManifold arena;
  arena.setExecutionLimits(1000, 0, 1000);
  EXPECT_THROW(arena.consumeWork(), zigzag::BudgetExhausted);
}

TEST(ExecutionFaultKindTest, RunCountsTheStepsOfEachReturn) {
  Rig rig;
  const auto first  = rig.vm.mintOpcode(OpcodeKind::Nop, "#1");
  const auto second = rig.vm.mintOpcode(OpcodeKind::Nop, "#2");
  const auto third  = rig.vm.mintOpcode(OpcodeKind::Nop, "#3");
  const auto halt   = rig.vm.mintOpcode(OpcodeKind::Halt, "#halt");
  zigzag::expectWritten(
      rig.arena.link(first, rig.core.dims().spin, false, second));
  zigzag::expectWritten(
      rig.arena.link(second, rig.core.dims().spin, false, third));
  zigzag::expectWritten(
      rig.arena.link(third, rig.core.dims().spin, false, halt));
  const auto halted = rig.vm.run(rig.vm.spawnCursor(first, "steps"), 100);
  ASSERT_TRUE(halted.success) << halted.errorMessage;
  EXPECT_EQ(halted.steps, 3U);
  EXPECT_FALSE(halted.stopped);

  // A failing step is counted: the Assert program fails on its first step.
  const auto failed = rig.assertFalse("stop here");
  ASSERT_FALSE(failed.success);
  EXPECT_EQ(failed.steps, 1U);

  // A result that did not come from run() counts nothing.
  EXPECT_EQ(ExecutionResult{}.steps, 0U);
}

TEST(ExecutionFaultKindTest, AStopTokenSetsStoppedAndNoFault) {
  Rig rig;
  const auto op = rig.vm.mintOpcode(OpcodeKind::Nop, "#a");
  zigzag::expectWritten(rig.arena.link(op, rig.core.dims().spin, false, op));
  std::stop_source source;
  source.request_stop();
  const auto result =
      rig.vm.run(rig.vm.spawnCursor(op, "stopped"), 100, source.get_token());
  ASSERT_FALSE(result.success);
  EXPECT_TRUE(result.stopped);
  EXPECT_FALSE(result.fault.has_value());
  EXPECT_EQ(result.steps, 0U);
}

TEST(ExecutionFaultKindTest, ABudgetFailureCarriesTheDimensionItWasGiven) {
  const auto typed =
      ExecutionResult::budgetFailure("deep", zigzag::BudgetDimension::Depth);
  EXPECT_TRUE(typed.budgetExhausted());
  EXPECT_EQ(typed.budgetDimension(), zigzag::BudgetDimension::Depth);
  const auto untyped = ExecutionResult::budgetFailure("count", std::nullopt);
  EXPECT_TRUE(untyped.budgetExhausted());
  EXPECT_FALSE(untyped.budgetDimension().has_value());
  ExecutionResult caught{.success = false};
  std::move(caught).causedBy(
      zigzag::BudgetExhausted("cells", zigzag::BudgetDimension::Cells));
  EXPECT_EQ(caught.budgetDimension(), zigzag::BudgetDimension::Cells);
  // A contract fault has no budget dimension even if one were stored.
  ExecutionResult contract{
      .success = false,
      .fault   = zigzag::vortex::FaultCause{FaultKind::Contract,
                                          zigzag::BudgetDimension::Cells}};
  EXPECT_FALSE(contract.budgetDimension().has_value());
}

TEST(ExecutionFaultKindTest, ACellCeilingStopInARunIsATypedCellsBudget) {
  Rig rig;
  // BoxScalar mints the box its output names, so it meets the ceiling.
  const auto op = rig.vm.mintOpcode(OpcodeKind::BoxScalar, "#box");
  rig.core.bindInput(op, rig.arena.makeScalarCell(std::int64_t{42}));
  rig.core.bindOutput(op, rig.arena.makeCell("out"));
  const auto cursor = rig.vm.spawnCursor(op, "ceiling");
  rig.arena.setCellCeiling(static_cast<std::uint32_t>(rig.arena.cellCount()));
  const auto result = rig.vm.run(cursor, 10);
  ASSERT_FALSE(result.success);
  EXPECT_EQ(result.fault, FaultKind::Budget) << result.errorMessage;
  EXPECT_EQ(result.budgetDimension(), zigzag::BudgetDimension::Cells);
  EXPECT_NE(result.errorMessage.find("cannot allocate beyond"),
            std::string::npos);
}

} // namespace
