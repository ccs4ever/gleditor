/**
 * @file execution_fault_kind_test.cpp
 * @brief H1: a failed VM run says what kind of refusal it was through
 *        ExecutionResult::fault, and every consumer dispatches on that kind.
 *        The messages here are chosen to prove no consumer reads them.
 */
#include <gtest/gtest.h>

#include <stdexcept>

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

} // namespace
