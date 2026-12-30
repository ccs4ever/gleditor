/**
 * @file vortex_cell_tables_test.cpp
 * @brief PR-20 of the module ABI (design/vortex-module-abi.md §7.14): the VM's
 *        cell-keyed tables are declared once, and the sites that treat them
 *        alike (restore, prune, forget, rename after a collection) reach every
 *        one of them.
 */
#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <set>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <variant>
#include <vector>

#include "common/xanadu/vortex/vortex_vm.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"
#include "vortex_frame_test_access.hpp"

namespace zigzag::vortex {
namespace {

using Names = std::vector<std::string>;

struct Rig {
  zigzag::ArenaManifold arena;
  VortexCore core{arena};
  VortexVM vm{core};
};

Names sorted(Names names) {
  std::ranges::sort(names);
  return names;
}

const Names kPersistent =
    sorted({"opcodeMap_", "cellReferences_", "valueReferenceSlots_", "streams_",
            "iterators_", "streamSlots_", "iteratorSlots_",
            "groupIteratorSlots_", "memoizedOps_", "cursorPC_"});

const auto namedByNothing = [](CellRef,
                               gleditor::cpp26::function_ref<void(CellRef)>) {};
const auto anyMayMove     = [](CellRef) { return true; };

TEST(VortexCellTablesTest, TheMacroDeclaresTwentyOneRowsInTwentyTwoMembers) {
  Rig rig;
  Names all, persistent, transient, restored, streamGroup, backingKeyed;
  rig.vm.forEachCellKeyedTable([&](const CellTableRow &row, const auto &) {
    all.emplace_back(row.name);
    (row.persistence == CellTableClass::Persistent ? persistent : transient)
        .emplace_back(row.name);
    if (row.restored) restored.emplace_back(row.name);
    if (row.streamGroup) streamGroup.emplace_back(row.name);
    if (row.backingKeyed) backingKeyed.emplace_back(row.name);
  });
  EXPECT_EQ(all.size(), 22U);
  EXPECT_EQ(std::set<std::string>(all.begin(), all.end()).size(), 22U);
  EXPECT_EQ(sorted(persistent), kPersistent);
  // Eleven transient rows; the resume pair is one row in two members.
  EXPECT_EQ(transient.size(), 12U);
  EXPECT_EQ(restored.size(), 17U);
  EXPECT_EQ(sorted(streamGroup),
            sorted({"streams_", "iterators_", "groupIterators_",
                    "groupIteratorSlots_"}));
  EXPECT_EQ(backingKeyed.size(), 9U);
}

TEST(VortexCellTablesTest, AReleasedOpsNumberIsNoInstructionAgain) {
  // A run mints the trampolines its calls enter through. Backtracking past one
  // gives its number back, and what is minted there next is a plain cell.
  Rig rig;
  const auto kept   = rig.vm.mintOpcode(OpcodeKind::Halt);
  const auto cursor = rig.vm.spawnCursor(kept, "released op");
  rig.vm.pushChoicePoint(cursor, kept);
  const auto released = rig.vm.mintOpcode(OpcodeKind::Halt);
  ASSERT_TRUE(rig.vm.hasOpcodeKind(released));
  ASSERT_TRUE(rig.vm.backtrack(cursor));
  EXPECT_TRUE(rig.vm.hasOpcodeKind(kept));
  EXPECT_FALSE(rig.vm.hasOpcodeKind(released));
  ASSERT_EQ(rig.arena.makeScalarCell(std::int64_t{7}), released);
  EXPECT_FALSE(rig.vm.hasOpcodeKind(released));
}

TEST(VortexCellTablesTest, ForgetCellsErasesAKeyFromEveryTable) {
  Rig rig;
  const auto key   = rig.arena.makeCell("trampoline cell");
  const auto named = rig.arena.makeCell("named");
  const auto pc    = rig.vm.mintOpcode(OpcodeKind::Halt);
  FrameTestAccess::seedEveryTable(rig.vm, key, named, pc);
  ASSERT_EQ(FrameTestAccess::tablesHolding(rig.vm, key).size(), 21U);

  const std::vector<CellRef> cells{key};
  rig.vm.forgetCells(cells);
  EXPECT_EQ(FrameTestAccess::tablesHolding(rig.vm, key), Names{});
  // Other keys stay.
  EXPECT_TRUE(FrameTestAccess::opcodeMap(rig.vm).contains(pc));
}

TEST(VortexCellTablesTest, PruneDropsEveryKeyATruncationRemoved) {
  Rig rig;
  const auto named = rig.arena.makeCell("named");
  const auto pc    = rig.vm.mintOpcode(OpcodeKind::Halt);
  const auto mark  = rig.arena.mark();
  const auto key   = rig.arena.makeCell("minted under the mark");
  FrameTestAccess::seedEveryTable(rig.vm, key, named, pc);
  ASSERT_TRUE(rig.arena.release(mark).has_value());

  rig.vm.pruneAssemblyState();
  EXPECT_EQ(FrameTestAccess::tablesHolding(rig.vm, key), Names{});
  EXPECT_TRUE(FrameTestAccess::opcodeMap(rig.vm).contains(pc));
}

TEST(VortexCellTablesTest, BacktrackRestoresEveryRestoredTable) {
  Rig rig;
  const auto alt    = rig.vm.mintOpcode(OpcodeKind::Halt);
  const auto cursor = rig.vm.spawnCursor(alt, "restore");
  const auto key    = rig.arena.makeCell("key");
  rig.vm.pushChoicePoint(cursor, alt);
  FrameTestAccess::seedEveryTable(rig.vm, key, rig.arena.makeCell(), alt);
  ASSERT_TRUE(rig.vm.backtrack(cursor));
  // The ChoicePoint does not hold these three; the resume pair is pruned
  // because the key holds no resume token.
  EXPECT_EQ(FrameTestAccess::tablesHolding(rig.vm, key),
            sorted({"opcodeMap_", "memoizedOps_", "cursorPC_"}));
}

TEST(VortexCellTablesTest, QuiescenceNeedsNoControlStateAndHaltedCursors) {
  Rig rig;
  EXPECT_TRUE(rig.vm.hasNoControlState());
  EXPECT_TRUE(rig.vm.isQuiescent());
  const auto halt = rig.vm.mintOpcode(OpcodeKind::Halt);
  const auto nop  = rig.vm.mintOpcode(OpcodeKind::Nop);
  ASSERT_TRUE(rig.arena.link(nop, rig.core.dims().spin, DimVector::POS, halt));

  const auto halted = rig.vm.spawnCursor(halt, "halted");
  EXPECT_TRUE(rig.vm.isQuiescent());
  const auto live = rig.vm.spawnCursor(nop, "live");
  EXPECT_TRUE(rig.vm.hasNoControlState());
  EXPECT_FALSE(rig.vm.isQuiescent());
  ASSERT_TRUE(rig.vm.run(live, 10).success);
  EXPECT_TRUE(rig.vm.isQuiescent());

  rig.vm.pushChoicePoint(halted, halt);
  EXPECT_FALSE(rig.vm.hasNoControlState());
  EXPECT_FALSE(rig.vm.isQuiescent());
}

TEST(VortexCellTablesTest, RekeyRenamesPersistentTablesAndClearsTransient) {
  Rig rig;
  const auto floor = static_cast<std::uint32_t>(rig.arena.cellCount());
  (void)rig.arena.makeCell("dead");
  const auto key    = rig.arena.makeCell("key");
  const auto named  = rig.arena.makeCell("named");
  const auto pc     = rig.vm.mintOpcode(OpcodeKind::Halt);
  const auto twin   = rig.arena.makeCell("twin");
  const auto stale  = rig.arena.makeCell("stale holder");
  const auto gone   = rig.arena.makeCell("unrooted");
  const auto stream = FrameTestAccess::seedQuiescent(rig.vm, key, named, pc);
  // A second holder of the same stream vector, as CopyCellRefs leaves one.
  FrameTestAccess::streams(rig.vm)[twin] = stream;
  // An entry that names a cell the collection frees.
  FrameTestAccess::cellReferences(rig.vm)[stale] = gone;
  ASSERT_TRUE(rig.vm.isQuiescent());

  const std::vector<CellRef> roots{key, named, pc, twin, stale};
  const auto done = rig.arena.reclaim(floor, roots, namedByNothing, anyMayMove);
  ASSERT_TRUE(done.has_value());
  ASSERT_TRUE(done->moved.contains(key));
  rig.vm.rekeyAfterReclaim(*done);

  const auto to = [&](const CellRef cell) { return done->moved.at(cell); };
  EXPECT_EQ(FrameTestAccess::tablesHolding(rig.vm, to(key)), kPersistent);
  EXPECT_EQ(FrameTestAccess::cellReferences(rig.vm).at(to(key)), to(named));
  EXPECT_EQ(FrameTestAccess::cursorPC(rig.vm).at(to(key)), to(pc));
  EXPECT_EQ(FrameTestAccess::opcodeMap(rig.vm).at(to(pc)), OpcodeKind::Halt);
  EXPECT_FALSE(FrameTestAccess::cellReferences(rig.vm).contains(to(stale)));

  // One shared payload, rewritten once: both holders and the iterator chunk
  // that aliased it still share it.
  const auto &streams = FrameTestAccess::streams(rig.vm);
  ASSERT_TRUE(streams.contains(to(key)) && streams.contains(to(twin)));
  EXPECT_EQ(streams.at(to(key)).get(), streams.at(to(twin)).get());
  EXPECT_EQ(*streams.at(to(key)), std::vector<CellRef>{to(named)});
  const auto *sequence = std::get_if<SequenceIteratorState>(
      FrameTestAccess::iterators(rig.vm).at(to(key)).get());
  ASSERT_NE(sequence, nullptr);
  ASSERT_EQ(sequence->chunks.size(), 1U);
  EXPECT_EQ(sequence->chunks.front().get(), streams.at(to(key)).get());

  // The transient rows, the stream cursor among them, are empty.
  Names transientLeft;
  rig.vm.forEachCellKeyedTable([&](const CellTableRow &row, const auto &t) {
    using Table = std::remove_cvref_t<decltype(t)>;
    if (row.persistence != CellTableClass::Transient) return;
    if constexpr (std::is_same_v<Table, StreamCursor>) {
      if (t) transientLeft.emplace_back(row.name);
    } else if (!t.empty()) {
      transientLeft.emplace_back(row.name);
    }
  });
  EXPECT_EQ(transientLeft, Names{});
}

TEST(VortexCellTablesTest, RekeyKeepsARenamedEntryOverAStaleOneAtItsNumber) {
  Rig rig;
  const auto floor = static_cast<std::uint32_t>(rig.arena.cellCount());
  const auto stale = rig.arena.makeCell("dies; its number is reused");
  const auto kept  = rig.arena.makeCell("moves into the stale number");
  FrameTestAccess::opcodeMap(rig.vm)[stale] = OpcodeKind::Nop;
  FrameTestAccess::opcodeMap(rig.vm)[kept]  = OpcodeKind::Add;
  const std::vector<CellRef> roots{kept};
  const auto done = rig.arena.reclaim(floor, roots, namedByNothing, anyMayMove);
  ASSERT_TRUE(done.has_value());
  ASSERT_EQ(done->moved.at(kept), stale);
  rig.vm.rekeyAfterReclaim(*done);
  EXPECT_EQ(FrameTestAccess::opcodeMap(rig.vm).at(stale), OpcodeKind::Add);
  EXPECT_FALSE(FrameTestAccess::opcodeMap(rig.vm).contains(kept));
}

TEST(VortexCellTablesTest, RekeyRefusesALiveVmAndChangesNothing) {
  Rig rig;
  const auto halt   = rig.vm.mintOpcode(OpcodeKind::Halt);
  const auto cursor = rig.vm.spawnCursor(halt, "live");
  rig.vm.pushChoicePoint(cursor, halt);
  const auto before = FrameTestAccess::digest(rig.vm);
  EXPECT_THROW(rig.vm.rekeyAfterReclaim(zigzag::Reclaimed{}),
               std::runtime_error);
  EXPECT_EQ(FrameTestAccess::digest(rig.vm), before);
}

} // namespace
} // namespace zigzag::vortex
