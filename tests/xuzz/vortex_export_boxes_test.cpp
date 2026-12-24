/**
 * @file vortex_export_boxes_test.cpp
 * @brief Export carries the reference cells of shapes and paths through the one
 *        reference map, and refuses untrusted shapes arena-wide
 *        (design/projects/vortex-export-relocation.md section 13, cards C0 and
 *        C6).
 */
#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <system_error>
#include <vector>

#include "../support/scratch_dir.hpp"
#include "common/xanadu/microversion.hpp"
#include "common/xanadu/store.hpp"
#include "common/xanadu/user_permascroll.hpp"
#include "common/xanadu/vortex/path_cells.hpp"
#include "common/xanadu/vortex/program_export.hpp"
#include "common/xanadu/vortex/shape_cells.hpp"
#include "common/xanadu/vortex/view_cells.hpp"
#include "common/xanadu/vql/parser.hpp"
#include "common/xanadu/vql/path_syntax.hpp"
#include "common/xanadu/vql/vql_engine.hpp"

namespace {

using namespace xanadu::vql;
using namespace zigzag::vortex;
using testing::HasSubstr;
using zigzag::CellRef;
using zigzag::DimRef;
using zigzag::DimVector;
namespace fs = std::filesystem;

struct TempDir {
  fs::path path =
      test_support::scratchRoot() /
      ("vortex_export_boxes_" +
       std::to_string(
           std::chrono::steady_clock::now().time_since_epoch().count()));
  TempDir() { fs::create_directories(path); }
  ~TempDir() {
    std::error_code ignored;
    fs::remove_all(path, ignored);
  }
};

struct VortexExportBoxesTest : testing::Test {
  TempDir temporary;
  zigzag::ArenaManifold arena;
  zigzag::vortex::VortexCore core{arena};
  zigzag::vortex::VortexVM vm{core};
  VQLEngine engine{core};
  std::shared_ptr<xanadu::UserPermascroll> scroll =
      std::make_shared<xanadu::UserPermascroll>(xanadu::UserPermascroll::Config{
          .storageDir = temporary.path / "scroll"});

  void SetUp() override {
    (void)engine.resolveDimension("d.n");
    (void)engine.resolveDimension("d.leaf");
    (void)engine.execute("let $warm := { +d.warm } return $warm");
    engine.clearVariables();
  }

  /// Runs @p script, which returns one handle.
  CellRef run(const std::string &script) {
    const auto made = engine.tryExecute(script);
    EXPECT_TRUE(made.has_value())
        << script << ": " << (made ? "" : made.error().message);
    return made && made->size() == 1 ? made->front() : zigzag::noCell;
  }

  /// A one-instruction program: the arena around it is what is exported.
  std::vector<CellRef> program() {
    const CellRef halt = vm.mintOpcode(zigzag::vortex::OpcodeKind::Halt);
    zigzag::expectWritten(
        arena.link(core.home(), core.dims().spin, DimVector::POS, halt));
    return {halt};
  }

  void exportAndSave() {
    const auto opcodes = program();
    xanadu::Store store(scroll);
    (void)zigzag::vortex::exportProgram(core, vm, opcodes, store);
    store.save((temporary.path / "program").string());
  }
};

TEST_F(VortexExportBoxesTest, ShapeAndPathBoxesNameTheirCellsAfterReload) {
  const auto inner = run("let $a := { +d.leaf } return $a");
  const auto outer = run("let $a := { +d.leaf } let $b := { +d.n: $a } "
                         "return $b");
  ASSERT_NE(outer, zigzag::noCell);
  ASSERT_NE(inner, zigzag::noCell);
  Parser parser("/+d.n");
  const auto steps =
      classifyFunctorPath(std::get<PathExpression>(parser.parseQuery().expr));
  ASSERT_TRUE(steps.has_value());
  ASSERT_TRUE(
      mintPath(core, ensurePathDimensions(core), *steps, 8).has_value());
  exportAndSave();

  xanadu::Store reloaded(scroll);
  reloaded.load((temporary.path / "program").string());
  ASSERT_TRUE(reloaded.structureHead());
  const auto manifold = reloaded.rebuildManifold(*reloaded.structureHead());
  zigzag::ArenaManifold loaded(&manifold, reloaded);

  std::size_t dimBoxes = 0, nestedBoxes = 0;
  for (const auto &cell : manifold.cells()) {
    for (const auto &link : loaded.dimensionsOf(cell.birthOp)) {
      const auto target = link.neighbor(DimVector::POS);
      if (!target) continue;
      const auto edge = loaded.textOf(link.dim);
      if (edge == dimensionEdgeDimension) {
        ++dimBoxes;
        // The same check every reader makes: the reference names a cell whose
        // text is the rule's, so a box that was not relocated is refused here.
        const auto read =
            readDimensionEdge(loaded, link.dim, cell.birthOp, "export test");
        EXPECT_TRUE(read.has_value()) << (read ? "" : read.error());
      } else if (edge == shapeNestedDimension && loaded.handleTarget(*target)) {
        ++nestedBoxes;
        const auto named = *loaded.handleTarget(*target);
        EXPECT_TRUE(carriesShapeMarker(loaded, named))
            << "a nested reference names a cell that is not a shape handle";
      }
    }
  }
  EXPECT_GE(dimBoxes, 3u)
      << "rules and path steps each carry a d.vortex.dim box";
  EXPECT_EQ(nestedBoxes, 1u);
}

TEST_F(VortexExportBoxesTest, ExportRefusesAStaleShapeAnywhereInTheArena) {
  const auto handle  = run("let $a := { +d.leaf } return $a");
  const auto dims    = *findShapeDimensions(core);
  const auto witness = arena.linked(handle, dims.epoch, DimVector::POS);
  ASSERT_TRUE(witness);
  zigzag::expectWritten(arena.setValueBits(
      *witness, xanadu::ValueKind::Int64,
      static_cast<std::uint64_t>(*arena.asInt64(*witness) + 1)));
  const auto opcodes = program();
  xanadu::Store store(scroll);
  EXPECT_THAT(
      [&] { (void)zigzag::vortex::exportProgram(core, vm, opcodes, store); },
      testing::ThrowsMessage<std::runtime_error>(
          HasSubstr("export refuses a stale shape")));
}

TEST_F(VortexExportBoxesTest, ExportRefusesALateShape) {
  const auto handle = run("let $a := { +d.leaf } return $a");
  const auto dims   = *findShapeDimensions(core);
  const auto rule   = arena.linked(handle, dims.rule, DimVector::POS);
  ASSERT_TRUE(rule);
  zigzag::expectWritten(arena.link(*rule, dims.late, DimVector::POS, *rule));
  const auto opcodes = program();
  xanadu::Store store(scroll);
  EXPECT_THAT(
      [&] { (void)zigzag::vortex::exportProgram(core, vm, opcodes, store); },
      testing::ThrowsMessage<std::runtime_error>(
          HasSubstr("export refuses a late shape")));
}

TEST_F(VortexExportBoxesTest, ExportRefusesAStalePath) {
  Parser parser("/+d.n");
  const auto steps =
      classifyFunctorPath(std::get<PathExpression>(parser.parseQuery().expr));
  ASSERT_TRUE(steps.has_value());
  const auto dims = ensurePathDimensions(core);
  const auto path = mintPath(core, dims, *steps, 8);
  ASSERT_TRUE(path.has_value());
  const auto witness = arena.linked(*path, dims.epoch, DimVector::POS);
  ASSERT_TRUE(witness);
  zigzag::expectWritten(arena.setValueBits(
      *witness, xanadu::ValueKind::Int64,
      static_cast<std::uint64_t>(*arena.asInt64(*witness) + 1)));
  const auto opcodes = program();
  xanadu::Store store(scroll);
  EXPECT_THAT(
      [&] { (void)zigzag::vortex::exportProgram(core, vm, opcodes, store); },
      testing::ThrowsMessage<std::runtime_error>(
          HasSubstr("export refuses a stale path")));
}

} // namespace
