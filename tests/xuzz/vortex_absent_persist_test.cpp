/**
 * @file vortex_absent_persist_test.cpp
 * @brief G9 part 2: an Absent slot persists as a valueless cell plus a
 *        self-link along d.absent and reads back as Absent; a false slot still
 *        reads back as false; an Absent result row is skipped.
 */
#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "../support/scratch_dir.hpp"
#include "common/xanadu/multi_store.hpp"
#include "common/xanadu/result_slice.hpp"
#include "common/xanadu/store.hpp"
#include "common/xanadu/user_permascroll.hpp"
#include "common/xanadu/vortex/program_export.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"
#include "common/xanadu/vpl/persisted_text.hpp"
#include "common/xanadu/vql/result_rows.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"

namespace {
using zigzag::CellRef;
using zigzag::DimVector;
using zigzag::vortex::Absent;
using zigzag::vortex::CellValue;
using zigzag::vortex::OpcodeKind;

void putAbsent(zigzag::vortex::VortexCore &core, const CellRef cell) {
  ASSERT_TRUE(core.writeValue(cell, 0, std::nullopt, CellValue{Absent{}}));
}

// The marks of persisted absence on a loaded cell: no value, no content, a
// link to itself along d.absent.
void expectMarkedAbsent(const zigzag::ArenaManifold &arena,
                        const zigzag::vortex::VortexCore &core,
                        const CellRef cell) {
  EXPECT_EQ(arena.valueKindOf(cell), xanadu::ValueKind::None);
  EXPECT_TRUE(arena.contentOf(cell).empty());
  EXPECT_EQ(arena.linked(cell, core.dims().absent, DimVector::POS), cell);
  EXPECT_TRUE(arena.holdsAbsent(cell));
  const auto value = core.render(cell);
  ASSERT_TRUE(value);
  EXPECT_TRUE(std::holds_alternative<Absent>(*value));
}

std::vector<CellRef> cellsRendering(const zigzag::ArenaManifold &arena,
                                    const zigzag::vortex::VortexCore &core,
                                    const zigzag::Manifold &manifold,
                                    const bool wantAbsent) {
  std::vector<CellRef> found;
  for (const auto &slot : manifold.cells()) {
    const auto value = core.render(slot.birthOp);
    if (!value) continue;
    const bool absent = std::holds_alternative<Absent>(*value);
    const auto *flag  = std::get_if<bool>(&*value);
    if (wantAbsent ? absent : (flag != nullptr && !*flag))
      found.push_back(slot.birthOp);
  }
  (void)arena;
  return found;
}

TEST(VortexAbsentPersistTest, ABindingRecordKeepsAnAbsentSlotAndAFalseSlot) {
  const auto dir = test_support::scratchDir("absent_binding");
  auto scroll    = std::make_shared<xanadu::UserPermascroll>(
      xanadu::UserPermascroll::Config{.storageDir = dir / "scroll"});
  {
    zigzag::ArenaManifold arena;
    zigzag::vortex::VortexCore core(arena);
    zigzag::vortex::VortexVM vm(core);
    const auto absentSlot = arena.makeCell("absent slot");
    const auto falseSlot  = arena.makeScalarCell(false);
    putAbsent(core, absentSlot);
    const auto first = vm.mintOpcode(OpcodeKind::Nop);
    const auto halt  = vm.mintOpcode(OpcodeKind::Halt);
    ASSERT_TRUE(
        arena.link(core.home(), core.dims().spin, DimVector::POS, first));
    ASSERT_TRUE(arena.link(first, core.dims().spin, DimVector::POS, halt));
    zigzag::vortex::RuntimeBindingSnapshot bindings;
    bindings.cellReferences.emplace(absentSlot, std::nullopt);
    bindings.cellReferences.emplace(falseSlot, falseSlot);
    vm.restoreBindings(bindings);
    xanadu::Store store(scroll);
    const auto exported =
        zigzag::vortex::exportProgram(core, vm, std::array{first, halt}, store);
    EXPECT_FALSE(exported.isZero());
    store.save((dir / "program").string());
  }
  xanadu::Store loaded(scroll);
  loaded.load((dir / "program").string());
  ASSERT_TRUE(loaded.structureHead());
  const auto manifold = loaded.rebuildManifold(*loaded.structureHead());
  zigzag::ArenaManifold arena(&manifold, loaded);
  zigzag::vortex::VortexCore core(arena);
  zigzag::vortex::VortexVM vm(core);
  const auto first =
      arena.linked(core.home(), core.dims().spin, DimVector::POS);
  ASSERT_TRUE(first);
  const auto run = vm.run(vm.spawnCursor(*first, "resume"), 100);
  ASSERT_TRUE(run.success) << run.errorMessage;

  const auto absentCells = cellsRendering(arena, core, manifold, true);
  ASSERT_EQ(absentCells.size(), 1u);
  expectMarkedAbsent(arena, core, absentCells.front());
  const auto falseCells = cellsRendering(arena, core, manifold, false);
  ASSERT_EQ(falseCells.size(), 1u) << "a false slot is still false";
  EXPECT_FALSE(arena.holdsAbsent(falseCells.front()));
  EXPECT_EQ(arena.asBool(falseCells.front()), std::optional{false});
  EXPECT_EQ(arena.linked(falseCells.front(), core.dims().absent), std::nullopt);

  const auto restored = vm.snapshotBindings();
  ASSERT_TRUE(restored.cellReferences.contains(absentCells.front()));
  EXPECT_EQ(restored.cellReferences.at(absentCells.front()), std::nullopt);
}

TEST(VortexAbsentPersistTest, AFrameLocalHoldingAbsentSurvivesExportLib) {
  const auto dir = test_support::scratchDir("absent_frame");
  auto scroll    = std::make_shared<xanadu::UserPermascroll>(
      xanadu::UserPermascroll::Config{.storageDir = dir / "scroll"});
  {
    zigzag::ArenaManifold arena;
    zigzag::vortex::VortexCore core(arena);
    zigzag::vortex::VortexVM vm(core);
    const auto local = arena.makeCell("local");
    putAbsent(core, local);
    const auto entry = vm.mintOpcode(OpcodeKind::Nop);
    const auto ret   = vm.mintOpcode(OpcodeKind::ReturnFrame);
    ASSERT_TRUE(arena.link(entry, core.dims().spin, DimVector::POS, ret));
    const auto descriptor = vm.makeFrameDescriptor(
        zigzag::vortex::FrameDescriptorSpec{.entry = entry, .locals = {local}});
    ASSERT_TRUE(descriptor);
    core.bindInput(ret, *descriptor);
    const auto first = vm.mintOpcode(OpcodeKind::Halt);
    ASSERT_TRUE(
        arena.link(core.home(), core.dims().spin, DimVector::POS, first));
    xanadu::Store store(scroll);
    (void)zigzag::vortex::exportProgram(core, vm, std::array{first, entry, ret},
                                        store);
    store.save((dir / "program").string());
  }
  xanadu::Store loaded(scroll);
  loaded.load((dir / "program").string());
  const auto manifold = loaded.rebuildManifold(*loaded.structureHead());
  zigzag::ArenaManifold arena(&manifold, loaded);
  zigzag::vortex::VortexCore core(arena);
  zigzag::vortex::VortexVM vm(core);
  std::size_t descriptors = 0;
  for (const auto &slot : manifold.cells()) {
    const auto frame = vm.frameDescriptor(slot.birthOp);
    if (!frame) continue;
    ++descriptors;
    ASSERT_EQ(frame->locals.size(), 1u);
    expectMarkedAbsent(arena, core, frame->locals.front());
  }
  EXPECT_EQ(descriptors, 1u);
}

TEST(VortexAbsentPersistTest, PromoteWritesAbsentAsStructureAndFalseAsFalse) {
  auto scroll = std::make_shared<xanadu::UserPermascroll>();
  xanadu::Store store(scroll);
  const auto genesis = store.sliceGenesis(xanadu::MicroversionId{});
  const auto base    = store.rebuildManifold(genesis);
  zigzag::ArenaManifold arena(&base, store);
  zigzag::vortex::VortexCore core(arena);
  const auto root       = arena.makeCell("root");
  const auto absentCell = arena.makeCell("slot");
  const auto falseCell  = arena.makeScalarCell(false);
  const auto dim        = arena.ensureDimension("d.chain");
  ASSERT_TRUE(arena.link(root, dim, DimVector::POS, absentCell));
  ASSERT_TRUE(arena.link(absentCell, dim, DimVector::POS, falseCell));
  putAbsent(core, absentCell);

  const auto promoted = zigzag::promote(store, genesis, arena, root);
  ASSERT_TRUE(promoted) << zigzag::toString(promoted.error());
  const auto after = store.rebuildManifold(promoted->version);
  zigzag::ArenaManifold reloaded(&after, store);
  zigzag::vortex::VortexCore reloadedCore(reloaded);
  const auto absentCells = cellsRendering(reloaded, reloadedCore, after, true);
  ASSERT_EQ(absentCells.size(), 1u);
  expectMarkedAbsent(reloaded, reloadedCore, absentCells.front());
  const auto falseCells = cellsRendering(reloaded, reloadedCore, after, false);
  ASSERT_EQ(falseCells.size(), 1u);
  EXPECT_EQ(reloaded.asBool(falseCells.front()), std::optional{false});

  // A second promotion of the reloaded cell mints no second marker.
  const auto again = zigzag::promote(store, promoted->version, reloaded,
                                     promoted->cells.front());
  ASSERT_TRUE(again) << zigzag::toString(again.error());
  const auto twice = store.rebuildManifold(again->version);
  zigzag::ArenaManifold second(&twice, store);
  zigzag::vortex::VortexCore secondCore(second);
  EXPECT_EQ(cellsRendering(second, secondCore, twice, true).size(), 1u);
}

namespace {

void expectFiledAbsent(xanadu::Store &store, const zigzag::Promoted &promoted) {
  ASSERT_TRUE(store.homeCell());
  ASSERT_TRUE(store.dimsDimension());
  const auto after     = store.rebuildManifold(promoted.version);
  const auto absentDim = after.dimensionNamed("d.absent", store);
  ASSERT_TRUE(absentDim) << "d.absent is a dimension of the store";
  bool onRank = false;
  for (const auto dim :
       zigzag::rank(after, *store.homeCell(), *store.dimsDimension()))
    if (dim == *absentDim) onRank = true;
  EXPECT_TRUE(onRank) << "d.absent is filed on the d.dims rank";

  zigzag::ArenaManifold loaded(&after, store);
  zigzag::vortex::VortexCore loadedCore(loaded);
  const auto absentCells = cellsRendering(loaded, loadedCore, after, true);
  ASSERT_EQ(absentCells.size(), 1u);
  expectMarkedAbsent(loaded, loadedCore, absentCells.front());
}

} // namespace

TEST(VortexAbsentPersistTest, PromoteIntoAStoreWithNoDimensionRankFilesAbsent) {
  // A store that has never had a structure map has no d.dims rank to file
  // d.absent on. Promote must give it one, not leave an unregistered cell.
  auto perma = std::make_shared<xanadu::UserPermascroll>();
  xanadu::Store store(perma);
  zigzag::ArenaManifold arena;
  zigzag::vortex::VortexCore core(arena);
  const auto root = arena.makeCell("root");
  putAbsent(core, root);
  const auto promoted = zigzag::promote(store, {}, arena, root);
  ASSERT_TRUE(promoted) << zigzag::toString(promoted.error());
  expectFiledAbsent(store, *promoted);
}

TEST(VortexAbsentPersistTest, AStoreWithOnlyAHomeGainsTheDimensionRank) {
  // One cell is a home by R5 and no d.dims at all. The promoted cell must not
  // become the fake second cell before the rank is established.
  auto perma = std::make_shared<xanadu::UserPermascroll>();
  xanadu::Store store(perma);
  const auto existing = store.makeCell({}, "existing");
  ASSERT_TRUE(store.homeCell());
  ASSERT_FALSE(store.dimsDimension());

  zigzag::ArenaManifold arena;
  zigzag::vortex::VortexCore core(arena);
  const auto root = arena.makeCell("root");
  putAbsent(core, root);
  const auto promoted = zigzag::promote(store, existing, arena, root);
  ASSERT_TRUE(promoted) << zigzag::toString(promoted.error());
  expectFiledAbsent(store, *promoted);
}

TEST(VortexAbsentPersistTest, AnAbsentCellReadThroughAProxyIsAbsent) {
  // The owning manifold holds the absent structure. A proxy must ask it,
  // not look for the local d.absent on a foreign cell and read empty text.
  auto perma           = std::make_shared<xanadu::UserPermascroll>();
  auto owner           = std::make_shared<xanadu::Store>(perma);
  auto version         = owner->sliceGenesis({});
  const auto absentDim = owner->makeDimension(version, "d.absent");
  version              = absentDim.version;
  const auto absent    = owner->makeCell(version, xanadu::PrimediaSpan{});
  version              = absent;
  const auto absentRef = owner->cellRefOf(version).value();
  version = owner->setLink(version, absentRef, absentDim.dim, DimVector::POS,
                           absentRef);
  const auto manifold =
      std::make_shared<zigzag::Manifold>(owner->rebuildManifold(version));

  zigzag::ArenaManifold arena;
  zigzag::vortex::VortexCore core(arena);
  const auto space = arena.attach(zigzag::Space{.manifold      = manifold.get(),
                                                .ownedManifold = manifold,
                                                .store         = owner.get(),
                                                .reader        = owner.get(),
                                                .label = "absent-owner"});
  const auto proxy = arena.proxyFor(space, absentRef);
  ASSERT_TRUE(arena.isProxy(proxy));
  EXPECT_TRUE(arena.holdsAbsent(proxy));
  const auto value = core.render(proxy);
  ASSERT_TRUE(value);
  EXPECT_TRUE(std::holds_alternative<Absent>(*value));
}

TEST(VortexAbsentPersistTest, AnAbsentVqlResultRowIsSkipped) {
  const auto dir = test_support::scratchDir("absent_vql_rows");
  auto perma     = std::make_shared<xanadu::UserPermascroll>();
  xanadu::MultiStoreCoordinator coordinator;
  auto &arena       = coordinator.arena();
  const auto absent = arena.makeCell("absent answer");
  putAbsent(coordinator.core(), absent);
  const auto falsy = arena.makeScalarCell(false);
  const auto rows  = xanadu::vqlResultRows(coordinator, {absent, falsy});
  ASSERT_EQ(rows.size(), 1u);
  EXPECT_EQ(rows[0].text, "false");

  xanadu::Store output(perma);
  const auto written = xanadu::writeResultSlice(output, rows, arena);
  const auto read    = xanadu::readResultSlice(output, written, arena);
  ASSERT_EQ(read.size(), 1u);
  EXPECT_EQ(read[0].text, "false");
  const auto onlyAbsent = xanadu::vqlResultRows(coordinator, {absent});
  EXPECT_TRUE(onlyAbsent.empty());
}

TEST(VortexAbsentPersistTest, AnAbsentVplCellHasNoPersistedText) {
  zigzag::ArenaManifold arena;
  zigzag::vortex::VortexCore core(arena);
  const auto absent = arena.makeCell("x");
  putAbsent(core, absent);
  EXPECT_EQ(xanadu::vpl::persistedCellText(arena, absent), std::nullopt);
  EXPECT_EQ(xanadu::vpl::persistedCellText(arena, arena.makeScalarCell(false)),
            std::optional<std::string>{"false"});
  EXPECT_EQ(xanadu::vpl::persistedCellText(
                arena, arena.makeScalarCell(std::int64_t{7})),
            std::optional<std::string>{"7"});
}

} // namespace
