// VPL carries no cell as a number (card F2). A grid is a rank of cells linked
// along a dimension cell, each element its own cell, and every operand that
// names a cell or a dimension is a slot bound by structure. These tests pin
// that: a compiled grid program names its dimensions and targets by cell, and
// a program exported to a store and run over the loaded manifold, where every
// cell has a different number, produces the same elements.
#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <memory>
#include <string>
#include <unordered_set>
#include <vector>

#include "../support/scratch_dir.hpp"
#include "../support/vortex_result_probe.hpp"
#include "common/xanadu/store.hpp"
#include "common/xanadu/user_permascroll.hpp"
#include "common/xanadu/vortex/opcode_table.hpp"
#include "common/xanadu/vortex/vortex_core.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"
#include "common/xanadu/vpl/compiler.hpp"
#include "common/xanadu/vpl/execution.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"

namespace xanadu::vpl {
namespace {

using zigzag::vortex::opcodeInfo;

// Grid programs whose result is a rank along d.step.
const std::vector<std::pair<std::string, std::vector<std::int64_t>>> kGrids{
    {"1 2 3 4 5", {1, 2, 3, 4, 5}},
    {"2 × 1 2 3 4", {2, 4, 6, 8}},
    {"⍳4", {1, 2, 3, 4}},
    {"2 × ⍳3", {2, 4, 6}},
    {"2 ↓ 7 8 9 10 11", {9, 10, 11}},
    {"(1 2 3) , 4 5", {1, 2, 3, 4, 5}},
    {"⌽ 1 2 3", {3, 2, 1}},
};

std::vector<std::int64_t> valuesOf(const zigzag::ArenaManifold &arena,
                                   const std::vector<zigzag::CellRef> &cells) {
  std::vector<std::int64_t> out;
  for (const auto cell : cells) {
    const auto value = arena.asInt64(cell);
    out.push_back(value ? *value : -9999);
  }
  return out;
}

class VPLCellReferenceTest : public ::testing::Test {
protected:
  void SetUp() override {
    root = test_support::scratchRoot() /
           ("vpl_cell_reference_" +
            std::to_string(
                std::chrono::steady_clock::now().time_since_epoch().count()));
    std::filesystem::create_directories(root);
  }
  void TearDown() override {
    std::error_code error;
    std::filesystem::remove_all(root, error);
  }
  std::filesystem::path root;
};

// Every operand the opcode table says names a dimension, a handle or a control
// target is bound to a cell, never to an Int64 constant: a number there would
// name a different cell once the program is loaded.
TEST_F(VPLCellReferenceTest, NamingOperandsAreCellsNotNumbers) {
  std::size_t total = 0;
  for (const auto &[source, expected] : kGrids) {
    zigzag::ArenaManifold arena;
    zigzag::vortex::VortexCore core(arena);
    zigzag::vortex::VortexVM vm(core);
    VPLCompiler compiler(core, vm);
    const auto compiled = compiler.compile(source);
    ASSERT_TRUE(compiled.success) << source << ": " << compiled.errorMessage;
    std::size_t audited = 0;
    for (const auto op : compiled.generatedOpcodes) {
      const auto kind = vm.getOpcodeKind(op);
      ASSERT_TRUE(kind) << source;
      const auto slots = core.inputsOf(op);
      const auto &info = opcodeInfo(*kind);
      const auto check = [&](std::size_t operand) {
        if (operand >= slots.size()) return;
        ++audited;
        EXPECT_FALSE(arena.asInt64(slots[operand]))
            << source << ": " << info.identifier << " operand " << operand
            << " is a number";
      };
      for (const auto operand : info.dimensionOperands) check(operand);
      if (info.handleOperand) check(*info.handleOperand);
      // A target is the instruction cell itself (an opcode cell carries its
      // kind, so its value is not the evidence), never a number naming one.
      if (info.controlTarget && !info.controlTarget->viaReference &&
          info.controlTarget->operand < slots.size()) {
        ++audited;
        EXPECT_TRUE(vm.getOpcodeKind(slots[info.controlTarget->operand]))
            << source << ": " << info.identifier << " target is no opcode";
      }
    }
    total += audited;
  }
  EXPECT_GT(total, 0u) << "no naming operand was audited";
}

// A grid is a rank of one cell per element, and running it faults on no cell
// used as a number (the VM refuses that with ReferenceIsNotANumber).
TEST_F(VPLCellReferenceTest, GridElementsAreCellsAlongTheRankDimension) {
  for (const auto &[source, expected] : kGrids) {
    zigzag::ArenaManifold arena;
    zigzag::vortex::VortexCore core(arena);
    zigzag::vortex::VortexVM vm(core);
    Executor executor(core, vm);
    const auto result = executor.execute(source);
    ASSERT_TRUE(result) << source << ": " << result.error().message;
    const auto cells = result->view.collectCells(arena);
    EXPECT_EQ(valuesOf(arena, cells), expected) << source;
    const std::unordered_set<zigzag::CellRef> distinct(cells.begin(),
                                                       cells.end());
    EXPECT_EQ(distinct.size(), cells.size()) << source << ": one cell each";
  }
}

// Promote: export each grid program with filler cells ahead of it, so every
// cell's number in the store differs from its number in the arena, then run
// the loaded program in a fresh VM and read the elements back.
TEST_F(VPLCellReferenceTest, GridProgramRelocatesThroughExport) {
  auto scroll = std::make_shared<xanadu::UserPermascroll>(
      xanadu::UserPermascroll::Config{.storageDir = root / "scroll"});
  std::size_t index = 0;
  for (const auto &[source, expected] : kGrids) {
    const auto path = (root / ("program" + std::to_string(index))).string();
    std::size_t exportedFrom = 0;
    std::vector<std::string> axisNames;
    std::vector<zigzag::DimVector> axisDirections;
    AxisReversed reversed;
    {
      zigzag::ArenaManifold arena;
      zigzag::vortex::VortexCore core(arena);
      zigzag::vortex::VortexVM vm(core);
      for (std::size_t filler = 0; filler < 7 + index; ++filler)
        arena.makeCell();
      VPLCompiler compiler(core, vm);
      const auto compiled = compiler.compile(source);
      ASSERT_TRUE(compiled.success) << source << ": " << compiled.errorMessage;
      ASSERT_TRUE(compiled.terminalOpcode);
      test_support::attachResultProbe(core, vm, *compiled.terminalOpcode,
                                      compiled.resultSlots);
      exportedFrom = *compiled.entryOpcode;
      // The axes are dimension cells; carry each across by its name.
      for (const auto &axis : compiled.resultAxes) {
        axisNames.push_back(arena.textOf(axis.dim));
        axisDirections.push_back(axis.dir);
      }
      reversed = compiled.resultReversed;
      xanadu::Store store(scroll);
      compiler.exportToStore(store, store.latest());
      store.save(path);
    }
    xanadu::Store store(scroll);
    ASSERT_NO_THROW(store.load(path)) << source;
    ASSERT_TRUE(store.structureHead()) << source;
    const auto manifold = store.rebuildManifold(*store.structureHead());
    zigzag::ArenaManifold arena(&manifold, store);
    zigzag::vortex::VortexCore core(arena);
    zigzag::vortex::VortexVM vm(core);
    const auto entry =
        arena.linked(core.home(), core.dims().spin, zigzag::DimVector::POS);
    ASSERT_TRUE(entry) << source;
    EXPECT_NE(*entry, exportedFrom) << source << ": the cells did not move";
    auto terminal = *entry;
    while (const auto next =
               arena.linked(terminal, core.dims().spin, zigzag::DimVector::POS))
      terminal = *next;
    ASSERT_EQ(vm.getOpcodeKind(terminal), zigzag::vortex::OpcodeKind::Nop);
    const auto run = vm.run(vm.spawnCursor(*entry), 100000);
    ASSERT_TRUE(run.success) << source << ": " << run.errorMessage;
    const auto probe = test_support::resultProbeAtEnd(core, vm, *entry);
    ASSERT_TRUE(probe);
    const auto slots = core.inputsOf(*probe);
    ASSERT_EQ(slots.size(), 1u) << source;
    const auto head = vm.resultCell(slots.front());
    ASSERT_TRUE(head) << source;
    std::vector<zigzag::DirectedDim> axes;
    for (std::size_t axis = 0; axis < axisNames.size(); ++axis) {
      ASSERT_FALSE(axisNames[axis].empty()) << source;
      axes.emplace_back(core.findOrMintDimension(axisNames[axis]),
                        axisDirections[axis]);
    }
    VplView view{head, axes};
    view.setReversed(reversed);
    EXPECT_EQ(valuesOf(arena, view.collectCells(arena)), expected) << source;
    ++index;
  }
}

} // namespace
} // namespace xanadu::vpl
