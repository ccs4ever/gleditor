/**
 * @file vortex_routine_registry_test.cpp
 * @brief H3: a stdlib routine is its cell, and a number is never read out of
 *        text (design/projects/cell-text-parsing.md, H3).
 */
#include <gtest/gtest.h>

#include <set>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

#include "../support/vortex_abi_fixture.hpp"
#include "common/ui/vortex_stdlib_ui.hpp"
#include "common/xanadu/vortex/numeric_coercion.hpp"
#include "common/xanadu/vortex/vortex_core.hpp"
#include "common/xanadu/vortex/vortex_stdlib.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"

namespace {

using zigzag::ArenaManifold;
using zigzag::CellRef;
using namespace zigzag::vortex;

struct Harness {
  test_support::AbiFixture abi;
  ArenaManifold &arena = abi.arena;
  VortexCore &core     = abi.core;
  VortexVM &vm         = abi.vm;
  VortexStdLib &stdlib = abi.stdlib;
};

TEST(RoutineRegistryTest, ExportedRoutinesAreFoundByTheirCell) {
  Harness h;
  // The host's acknowledging routines register with the stdlib through the
  // installer seam (module ABI §13.4).
  installUiModules(h.stdlib);
  const struct {
    std::string_view module;
    std::string_view symbol;
    RoutineKind kind;
  } expected[] = {
      {"sys:array", "iota", RoutineKind::ArrayIota},
      {"sys:array", "tally", RoutineKind::ArrayTally},
      {"std:zigzag", "step", RoutineKind::ZzStep},
      {"std:zigzag", "duplicate", RoutineKind::ZzDuplicate},
      {"std:nav", "hop_head", RoutineKind::NavHopHead},
      {"std:nav", "jump_home", RoutineKind::NavJumpHome},
      {"std:gc", "sweep", RoutineKind::GcSweep},
      {"std:goal", "while", RoutineKind::GoalWhile},
      {"std:ui", "view", RoutineKind::Acknowledge},
      {"std:bridge", "doc_text", RoutineKind::Acknowledge},
  };
  for (const auto &row : expected) {
    const auto cell = h.abi.entry(row.module, row.symbol);
    ASSERT_TRUE(cell) << row.module << ' ' << row.symbol;
    EXPECT_EQ(h.stdlib.routineOf(*cell), row.kind)
        << row.module << ' ' << row.symbol;
  }
}

TEST(RoutineRegistryTest, TableLabelsAreDistinctAndNamedByTheirKind) {
  std::set<std::string_view> seen;
  for (const auto &row : kRoutineTable) {
    EXPECT_FALSE(row.label.empty());
    EXPECT_TRUE(seen.insert(row.label).second) << row.label;
    EXPECT_EQ(routineLabel(row.kind), row.label);
  }
  EXPECT_TRUE(routineLabel(RoutineKind::Acknowledge).empty());
}

TEST(RoutineRegistryTest, ACellWhoseTextSpellsARoutineIsNotOne) {
  Harness h;
  for (const char *spelling :
       {"#ARRAY_IOTA", "#ARRAY_ANYTHING", "#ZZ_STEP", "#UI_VIEW",
        "#BRIDGE_DOC_TEXT", "#GC_SWEEP", "#GOAL_WHILE"}) {
    const CellRef impostor = h.arena.makeCell(spelling);
    EXPECT_FALSE(h.stdlib.routineOf(impostor)) << spelling;
  }
  // Running it does not run iota: the cell is no routine's entry.
  const CellRef impostor = h.arena.makeCell("#ARRAY_IOTA");
  const std::vector<CellValue> args{
      CellValue{static_cast<std::int64_t>(3)},
      CellValue{CellReference{.cell = h.core.dims().step}}};
  const auto answer = h.stdlib.runHostRoutine(impostor, args);
  ASSERT_FALSE(answer);
  EXPECT_EQ(answer.error(), HostRoutineRefusal::NotAHostRoutine);
}

TEST(RoutineRegistryTest, RegisteredRoutineStillRuns) {
  Harness h;
  const auto answer =
      h.abi.call("sys:array", "iota",
                 {CellValue{static_cast<std::int64_t>(3)},
                  CellValue{CellReference{.cell = h.core.dims().step}}});
  ASSERT_EQ(answer.size(), 1u);
  EXPECT_TRUE(std::holds_alternative<CellReference>(answer.front()));
  const auto swept = h.abi.call("std:gc", "sweep", {});
  ASSERT_EQ(swept.size(), 1u);
  EXPECT_TRUE(std::holds_alternative<std::int64_t>(swept.front()));
}

TEST(NumericCoercionTest, TypedValuesConvertAndTextAndReferencesSayWhy) {
  EXPECT_EQ(integerOf(CellValue{std::int64_t{7}}), 7);
  EXPECT_EQ(integerOf(CellValue{2.9}), 2);
  EXPECT_EQ(integerOf(CellValue{true}), 1);
  EXPECT_EQ(realOf(CellValue{std::int64_t{3}}), 3.0);
  EXPECT_EQ(realOf(CellValue{false}), 0.0);
  EXPECT_EQ(integerOf(CellValue{std::string{"12"}}).error(), NotNumber::Text);
  EXPECT_EQ(realOf(CellValue{std::string{"abc"}}).error(), NotNumber::Text);
  EXPECT_EQ(integerOf(CellValue{CellReference{}}).error(),
            NotNumber::Reference);
  EXPECT_THROW(std::ignore = requireInteger(CellValue{std::string{"x"}}),
               OperandIsNotANumber);
}

TEST(NumericCoercionTest, StdlibMathRefusesTextInsteadOfReadingZero) {
  Harness h;
  EXPECT_THROW(std::ignore = h.stdlib.mathAbs(CellValue{std::string{"abc"}}),
               OperandIsNotANumber);
  EXPECT_EQ(h.stdlib.mathAbs(CellValue{std::int64_t{-4}}),
            CellValue{std::int64_t{4}});
  EXPECT_EQ(h.stdlib.mathMax(CellValue{std::int64_t{2}}, CellValue{1.5}),
            CellValue{2.0});
}

TEST(NumericCoercionTest, VmArithmeticOnTextIsATypedPreconditionFault) {
  Harness h;
  const CellRef text = h.arena.makeCell("not a number");
  const CellRef one  = h.arena.makeScalarCell(std::int64_t{1});
  const CellRef out  = h.arena.makeScalarCell(std::int64_t{0});
  const CellRef add  = h.vm.mintOpcode(OpcodeKind::Add, "#ADD");
  h.core.bindInput(add, text);
  h.core.bindInput(add, one);
  h.core.bindOutput(add, out);
  const CellRef cursor = h.vm.spawnCursor(add, "calc");
  const auto result    = h.vm.step(cursor);
  EXPECT_FALSE(result.success);
  EXPECT_EQ(result.contractViolation, ContractViolationKind::Precondition);
  EXPECT_EQ(result.faultKind(), FaultKind::Contract);
  EXPECT_EQ(h.core.render(out), CellValue{std::int64_t{0}})
      << "a refused add writes nothing";
}

TEST(NumericCoercionTest, VmArithmeticOnTypedCellsIsUnchanged) {
  Harness h;
  const CellRef two   = h.arena.makeScalarCell(std::int64_t{2});
  const CellRef three = h.arena.makeScalarCell(std::int64_t{3});
  const CellRef out   = h.arena.makeScalarCell(std::int64_t{0});
  const CellRef add   = h.vm.mintOpcode(OpcodeKind::Add, "#ADD");
  h.core.bindInput(add, two);
  h.core.bindInput(add, three);
  h.core.bindOutput(add, out);
  const auto result = h.vm.step(h.vm.spawnCursor(add, "calc"));
  EXPECT_TRUE(result.success);
  EXPECT_EQ(h.core.render(out), CellValue{std::int64_t{5}});
}

} // namespace
