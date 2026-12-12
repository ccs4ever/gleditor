/**
 * @file handle_refs_test.cpp
 * @brief Shape and path handles, and the boxes that name a cell, are cells the
 *        arena carries by reference, never integers (cards C1 and C6 of
 *        design/projects/vortex-export-relocation.md, section 13).
 *
 * What is pinned here is the carriage: a reference cell is renumbered by the
 * arena's collection, re-pointed by a copy-out, relocated by export and by
 * promote through the one map, and the four handle opcodes read their handle
 * through the opcode table and refuse a number standing in for it.
 */
#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <system_error>
#include <vector>

#include "../support/scratch_dir.hpp"
#include "common/xanadu/store.hpp"
#include "common/xanadu/user_permascroll.hpp"
#include "common/xanadu/vortex/opcode_table.hpp"
#include "common/xanadu/vortex/path_cells.hpp"
#include "common/xanadu/vortex/program_export.hpp"
#include "common/xanadu/vortex/shape_cells.hpp"
#include "common/xanadu/vortex/view_cells.hpp"
#include "common/xanadu/vortex/vortex_host.hpp"
#include "common/xanadu/vql/vql_engine.hpp"
#include "common/xanadu/zigzag/arena_copy_out.hpp"

namespace {

using namespace zigzag::vortex;
using testing::HasSubstr;
using zigzag::ArenaManifold;
using zigzag::CellRef;
using zigzag::DimVector;
namespace fs = std::filesystem;

const auto namedByNothing = [](CellRef,
                               gleditor::cpp26::function_ref<void(CellRef)>) {};
const auto anyMayMove     = [](CellRef) { return true; };

struct TempDir {
  fs::path path =
      test_support::scratchRoot() /
      ("handle_refs_" +
       std::to_string(
           std::chrono::steady_clock::now().time_since_epoch().count()));
  TempDir() { fs::create_directories(path); }
  ~TempDir() {
    std::error_code ignored;
    fs::remove_all(path, ignored);
  }
};

// -- the table ---------------------------------------------------------------

TEST(HandleRefsTableTest, ExactlyTheFourShapeAndPathOpcodesNameAHandleOperand) {
  std::vector<OpcodeKind> named;
  for (const auto &row : opcodeTable)
    if (row.handleOperand) {
      named.push_back(row.kind);
      // The operand is among the fixed inputs, so a count the row accepts
      // always has it.
      EXPECT_LT(*row.handleOperand, row.in.fixed) << row.identifier;
    }
  EXPECT_THAT(named, testing::UnorderedElementsAre(
                         OpcodeKind::ApplyPath, OpcodeKind::ShapeHolds,
                         OpcodeKind::ApplyShape, OpcodeKind::ShapeProject));
  for (const auto kind : named) {
    EXPECT_EQ(handleOperandOf(kind), std::uint8_t{1});
    EXPECT_TRUE(opcodeInfo(kind).exportable())
        << "C2 lifted these rows: export carries the handle with its arena";
    EXPECT_FALSE(opcodeInfo(kind).captureRefusal)
        << "a held closure image carries the shape or path (section 24)";
  }
}

// -- the arena carries a reference cell --------------------------------------

TEST(HandleRefsArenaTest, ACollectionKeepsAndRenumbersWhatAReferenceNames) {
  ArenaManifold arena;
  const auto root = arena.makeCell("root");
  static_cast<void>(arena.makeCell("garbage"));
  const auto named = arena.makeCell("named only by a reference");
  const auto box   = arena.makeReference(named);
  ASSERT_TRUE(box);
  const auto rank = arena.ensureDimension("d.rank");
  ASSERT_TRUE(arena.link(root, rank, DimVector::POS, *box));

  const auto done =
      arena.reclaim(0, std::vector{root}, namedByNothing, anyMayMove);
  ASSERT_TRUE(done.has_value());
  const auto movedBox = arena.linked(root, rank, DimVector::POS);
  ASSERT_TRUE(movedBox);
  const auto target = arena.handleTarget(*movedBox);
  ASSERT_TRUE(target) << "the reference survived the collection";
  EXPECT_EQ(arena.textOf(*target), "named only by a reference")
      << "and names the cell where it now stands";
}

TEST(HandleRefsArenaTest, ACellBelowTheFloorMayNotNameTheCellsThatWouldMove) {
  ArenaManifold arena;
  const auto older = arena.makeCell("older");
  const auto floor = static_cast<std::uint32_t>(arena.cellCount());
  const auto newer = arena.makeCell("newer");
  const auto box   = arena.makeReference(newer);
  ASSERT_TRUE(box);
  ASSERT_TRUE(
      arena.link(older, arena.ensureDimension("d.rank"), DimVector::POS, *box))
      << "the box is older than the floor only if "
         "made before it, so link from below";
  const auto done =
      arena.reclaim(floor, std::vector{older}, namedByNothing, anyMayMove);
  ASSERT_TRUE(done.has_value());
  EXPECT_EQ(arena.textOf(*arena.handleTarget(*arena.linked(
                older, arena.ensureDimension("d.rank"), DimVector::POS))),
            "newer");
}

TEST(HandleRefsArenaTest, ACopyOutCarriesAReferenceAndPointsItAtTheCopy) {
  ArenaManifold arena;
  const auto older = arena.makeCell("older");
  const auto mark  = arena.mark();
  const auto fresh = arena.makeCell("fresh");
  const auto box   = arena.makeReference(fresh);
  const auto stays = arena.makeReference(older);
  ASSERT_TRUE(box);
  ASSERT_TRUE(stays);

  std::vector<CellRef> cells{*box, *stays};
  auto captured = zigzag::CopyOut::capture(arena, mark, cells, std::nullopt,
                                           [](CellRef) { return false; });
  ASSERT_TRUE(captured.has_value());
  ASSERT_TRUE(arena.release(mark));
  const auto replaced = captured->materialize(arena);
  zigzag::applyCopyOut(replaced, cells);

  EXPECT_EQ(arena.textOf(*arena.handleTarget(cells[0])), "fresh")
      << "a reference to a cell the program minted names the copy";
  EXPECT_EQ(arena.handleTarget(cells[1]), older)
      << "a reference to an older cell keeps naming it";
}

TEST(HandleRefsArenaTest, ACopyOutRefusesAReferenceToNothing) {
  ArenaManifold arena;
  const auto mark = arena.mark();
  const auto box  = arena.makeCell("dangling");
  ASSERT_TRUE(arena.setValueBits(box, xanadu::ValueKind::OpHandle,
                                 std::uint64_t{1} << 20));
  const std::vector<CellRef> cells{box};
  const auto refused = zigzag::CopyOut::capture(
      arena, mark, cells, std::nullopt, [](CellRef) { return false; });
  ASSERT_FALSE(refused.has_value());
  EXPECT_EQ(refused.error().reason, zigzag::CopyOutRefusal::HandleValue);
}

// -- the four opcodes read the handle through the table ----------------------

struct HandleOpcodeTest : testing::Test {
  ArenaManifold arena;
  VortexCore core{arena};
  VortexVM vm{core};
  xanadu::vql::VQLEngine engine{core};

  CellRef shape(const std::string &script) {
    const auto made = engine.tryExecute(script);
    EXPECT_TRUE(made.has_value());
    return made && made->size() == 1 ? made->front() : zigzag::noCell;
  }

  /// A ShapeHolds whose handle operand is @p handle.
  ExecutionResult holds(const CellRef candidate, const CellRef handle) {
    const auto op = vm.mintOpcode(OpcodeKind::ShapeHolds);
    core.bindInput(op, candidate);
    core.bindInput(op, handle);
    for (const std::int64_t ceiling : {16, 4, 8})
      core.bindInput(op, arena.makeScalarCell(ceiling));
    core.bindOutput(op, arena.makeCell());
    return vm.step(vm.spawnCursor(op));
  }
};

TEST_F(HandleOpcodeTest, TheShapesOwnCellIsTheHandle) {
  const auto handle = shape("let $s := { +d.tag } return $s");
  ASSERT_NE(handle, zigzag::noCell);
  const auto result = holds(arena.makeCell("candidate"), handle);
  EXPECT_TRUE(result.success) << result.errorMessage;
}

TEST_F(HandleOpcodeTest, ANumberHoldingARealHandlesCellNumberIsNotAHandle) {
  const auto handle = shape("let $s := { +d.tag } return $s");
  ASSERT_NE(handle, zigzag::noCell);
  // The form this card deleted: a scalar cell carrying the handle's number.
  const auto result =
      holds(arena.makeCell("candidate"),
            arena.makeScalarCell(static_cast<std::int64_t>(handle)));
  EXPECT_FALSE(result.success);
  EXPECT_THAT(result.errorMessage, HasSubstr("not a shape handle"));
}

// -- export ------------------------------------------------------------------

TEST_F(HandleOpcodeTest, ExportRefusesAHandleOnlyARunWouldResolveByName) {
  // A handle computed by the program names a cell only in the session that ran
  // it. It is refused by its own name, so lifting the row exposes no path that
  // silently writes a number.
  const auto number = arena.makeScalarCell(std::int64_t{3});
  const auto summed = arena.makeCell();
  const auto add    = vm.mintOpcode(OpcodeKind::Add);
  core.bindInput(add, number);
  core.bindInput(add, number);
  core.bindOutput(add, summed);
  const auto handle = arena.makeCell();
  const auto toCell = vm.mintOpcode(OpcodeKind::CellOfInt);
  core.bindInput(toCell, summed);
  core.bindOutput(toCell, handle);
  const auto holds = vm.mintOpcode(OpcodeKind::ShapeHolds);
  core.bindInput(holds, arena.makeCell("candidate"));
  core.bindInput(holds, handle);
  for (const std::int64_t ceiling : {16, 4, 8})
    core.bindInput(holds, arena.makeScalarCell(ceiling));
  core.bindOutput(holds, arena.makeCell());
  zigzag::expectWritten(arena.link(add, core.dims().spin, false, toCell));
  zigzag::expectWritten(arena.link(toCell, core.dims().spin, false, holds));

  TempDir temporary;
  auto scroll = std::make_shared<xanadu::UserPermascroll>(
      xanadu::UserPermascroll::Config{.storageDir = temporary.path / "scroll"});
  xanadu::Store store(scroll);
  EXPECT_THAT(
      [&] {
        static_cast<void>(
            exportProgram(core, vm, std::vector<CellRef>{add}, store));
      },
      testing::ThrowsMessage<std::runtime_error>(
          HasSubstr("its handle is computed")));
}

TEST_F(HandleOpcodeTest, EveryReferenceCellIsOneEntryOfTheRelocationMap) {
  const auto handle = shape("let $a := { +d.leaf } let $b := { +d.n: $a } "
                            "return $b");
  ASSERT_NE(handle, zigzag::noCell);
  const auto halt = vm.mintOpcode(OpcodeKind::Halt);
  zigzag::expectWritten(
      arena.link(core.home(), core.dims().spin, DimVector::POS, halt));
  const auto relocations =
      collectProgramRelocations(core, vm, std::vector<CellRef>{halt});
  std::size_t references = 0;
  for (const auto &cell : arena.cells())
    if (cell.valueKind ==
        static_cast<std::uint8_t>(xanadu::ValueKind::OpHandle))
      ++references;
  EXPECT_GT(references, 0U);
  EXPECT_EQ(relocations.referenceHolders.size(), references);
  EXPECT_FALSE(relocations.dimensionHolders.empty())
      << "a rule's dimension is named by a reference and joins the axes";
  for (const auto &[holder, dimension] : relocations.dimensionHolders)
    EXPECT_EQ(relocations.referenceHolders.at(holder), dimension);
}

// -- promote -----------------------------------------------------------------

TEST(HandleRefsPromoteTest, AShapeCarriesItsReferencesThroughPromoteAndReload) {
  TempDir temporary;
  auto scroll = std::make_shared<xanadu::UserPermascroll>(
      xanadu::UserPermascroll::Config{.storageDir = temporary.path / "scroll"});
  zigzag::CellRef target{};
  zigzag::CellRef entry{};
  std::size_t promotedReferences = 0;
  {
    xanadu::Store store(scroll);
    auto version  = store.sliceGenesis({});
    version       = store.makeCell(version, "attach here");
    target        = *store.cellRefOf(version);
    auto manifold = store.rebuildManifold(version);
    VortexHost host(&manifold);
    auto &ctx = host.primaryContext();
    // A shape with a rule and a shape it shares, then a program that links the
    // outer shape: promote reaches the shape by that link, and the reference
    // cells its rules hold by what they name.
    xanadu::vql::VQLEngine engine(ctx.core);
    const auto made = engine.tryExecute(
        "let $a := { +d.leaf } let $b := { +d.n: $a } return $b");
    ASSERT_TRUE(made.has_value());
    ASSERT_EQ(made->size(), 1U);
    const auto compiled = host.compileAndAttachVQL(
        "return %\"x\"", target, "d.spin", DimVector::POS, false);
    ASSERT_TRUE(compiled.success) << compiled.errorMessage;
    const auto link = ctx.core.findOrMintDimension("d.holds");
    zigzag::expectWritten(ctx.arena.link(*compiled.entryOpcode, link,
                                         DimVector::POS, made->front()));
    const auto promoted =
        host.promoteAndAttachToStore(*compiled.entryOpcode, target, "d.spin",
                                     DimVector::POS, store, version);
    ASSERT_TRUE(promoted.has_value());
    entry = promoted->cells.front();
    store.save((temporary.path / "slice").string());
  }
  xanadu::Store reloaded(scroll);
  reloaded.load((temporary.path / "slice").string());
  const auto manifold =
      reloaded.rebuildManifold(reloaded.primaryCurrentVersion());
  zigzag::ArenaManifold loaded(&manifold, reloaded);
  std::size_t dimBoxes = 0, nested = 0;
  for (const auto &cell : manifold.cells())
    for (const auto &link : loaded.dimensionsOf(cell.birthOp)) {
      const auto box = link.neighbor(DimVector::POS);
      if (!box) continue;
      const auto edge = loaded.textOf(link.dim);
      if (edge == zigzag::vortex::dimensionEdgeDimension) {
        ++dimBoxes;
        const auto read = zigzag::vortex::readDimensionEdge(
            loaded, link.dim, cell.birthOp, "promote test");
        EXPECT_TRUE(read.has_value()) << (read ? "" : read.error());
      } else if (edge == zigzag::vortex::shapeNestedDimension &&
                 loaded.handleTarget(*box)) {
        ++nested;
        EXPECT_TRUE(zigzag::vortex::carriesShapeMarker(
            loaded, *loaded.handleTarget(*box)));
      }
    }
  (void)entry;
  (void)promotedReferences;
  EXPECT_GE(dimBoxes, 2U) << "each rule's dimension reference was carried";
  EXPECT_EQ(nested, 1U) << "and so was the shared handle";
}

} // namespace
