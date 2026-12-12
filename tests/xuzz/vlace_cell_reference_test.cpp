/**
 * @file vlace_cell_reference_test.cpp
 * @brief Card F5 of design/projects/vortex-operand-references-frontends.md: a
 *        vlace value of cell type is a cell, not a number, from the type
 *        checker to the VM and across export.
 *
 * Three things are held here. `Cell` is a type of its own, so arithmetic on a
 * cell is refused before anything runs. A cell the host hands a program (the
 * roots `openLens` projects) arrives as a reference cell, reads back as a
 * reference, and the lens verbs resolve it, with no `ReferenceIsNotANumber`
 * fault anywhere on the way. And a reference constant that vlace emits
 * relocates on export: an integer would keep the arena's number.
 */
#include <gtest/gtest.h>

#include <fstream>
#include <memory>
#include <regex>
#include <sstream>
#include <string>

#include "../support/scratch_dir.hpp"
#include "../support/vortex_result_probe.hpp"
#include "common/xanadu/store.hpp"
#include "common/xanadu/user_permascroll.hpp"
#include "common/xanadu/vlace/compiler.hpp"
#include "common/xanadu/vlace/driver.hpp"
#include "common/xanadu/vlace/lower_context.hpp"
#include "common/xanadu/vortex/program_export.hpp"
#include "common/xanadu/vortex/vortex_core.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"

namespace {

using xanadu::vlace::Driver;
using zigzag::vortex::CellReference;
using zigzag::vortex::CellValue;
using zigzag::vortex::OpcodeKind;

struct Outcome {
  std::string out;
  std::string value;
  bool ok{false};
};

Outcome runIo(const std::string &source) {
  Driver driver;
  driver.withTypeChecking(false);
  std::istringstream in;
  std::ostringstream out;
  auto result = driver.runIO(source, in, out);
  return {out.str(),
          result ? result->value : Driver::formatError(result.error()),
          result.has_value()};
}

// The one root of a directory lens, bound to `root` in @p body.
std::string withRoot(const std::filesystem::path &dir,
                     const std::string &body) {
  return "openLens \"" + dir.string() +
         "\" >>= (fn opened => case opened of Err m => putStr m ; Ok roots => "
         "(case roots of [] => putStr \"empty\" ; (root : _) => " +
         body + "))";
}

class VlaceCellReferenceTest : public ::testing::Test {
protected:
  void SetUp() override {
    dir = test_support::scratchDir("vlace_cell_ref");
    std::ofstream(dir / "alpha") << "x";
  }
  std::filesystem::path dir;
};

// -- The type system ---------------------------------------------------------

TEST_F(VlaceCellReferenceTest, ArithmeticOnACellIsATypeError) {
  for (const char *source :
       {"makeText \"a\" + 1", "1 + makeText \"a\"",
        "(fn c => c + 1) (makeText \"a\")",
        "promote (makeText \"a\") >>= (fn n => pure (makeText \"a\" * n))"}) {
    Driver driver;
    const auto result = driver.run(source);
    ASSERT_FALSE(result.has_value()) << source;
    EXPECT_EQ(result.error().phase, "type") << source;
    EXPECT_EQ(result.error().code, xanadu::vlace::CompileError::TypeMismatch)
        << source;
  }
}

TEST_F(VlaceCellReferenceTest, ACellIsNotAnIntOrAFloatOrABool) {
  Driver driver;
  EXPECT_EQ(*driver.typeOf("makeText \"a\""), "Cell");
  for (const char *source :
       {"if makeText \"a\" then 1 else 2", "makeText \"a\" == 1", "cellText 1",
        "setLink 1 (makeDim \"d.doc\") (makeText \"b\")"}) {
    const auto result = driver.typeOf(source);
    EXPECT_FALSE(result.has_value()) << source;
  }
}

// -- The host to program boundary ---------------------------------------------

TEST_F(VlaceCellReferenceTest, AProjectedRootReachesTheProgramAsAReference) {
  const auto run = runIo(withRoot(dir, "pure root"));
  ASSERT_TRUE(run.ok) << run.value;
  // A reference reads as `#<cell>`; a number would read as bare digits.
  EXPECT_TRUE(std::regex_match(run.value, std::regex(R"(Cell #\d+)")))
      << run.value;
}

TEST_F(VlaceCellReferenceTest, ACellAndADimensionTheProgramMakesAreReferences) {
  Driver driver;
  EXPECT_TRUE(std::regex_match(driver.run("makeText \"x\"")->value,
                               std::regex(R"(Cell #\d+)")));
  EXPECT_TRUE(std::regex_match(driver.run("makeDim \"d.doc\"")->value,
                               std::regex(R"(Dim #\d+)")));
}

TEST_F(VlaceCellReferenceTest, ALinkedCellSurvivesTheReferenceItIsHeldAs) {
  Driver driver;
  const auto result =
      driver.run("let a = makeText \"a\" in let b = makeText \"b\" in "
                 "let d = makeDim \"d.doc\" in "
                 "case setLink a d b of Unit => case linked a d of "
                 "None => \"none\" ; Some c => cellText c");
  ASSERT_TRUE(result.has_value()) << Driver::formatError(result.error());
  EXPECT_EQ(result->value, "b");
}

TEST_F(VlaceCellReferenceTest, ALensVerbResolvesTheReferenceItWasHanded) {
  const auto run =
      runIo(withRoot(dir, "lensDirty root >>= (fn r => case r of "
                          "Err m => putStr m ; Ok n => putStr \"clean\")"));
  ASSERT_TRUE(run.ok) << run.value;
  EXPECT_EQ(run.out, "clean");
}

TEST_F(VlaceCellReferenceTest, ACellWithNoSessionIsRefusedByName) {
  const auto run =
      runIo("lensDirty (makeText \"not projected\") >>= (fn r => case r of "
            "Err m => putStr m ; Ok n => putStr \"no refusal\")");
  ASSERT_TRUE(run.ok) << run.value;
  EXPECT_EQ(run.out, "lensDirty: cell is not session-owned");
}

// -- Export
// --------------------------------------------------------------------

// A reference constant of the kind vlace emits for a host cell, in a program
// that reads the cell it names. Exported with filler cells ahead of it, so
// every cell's number changes on export; the loaded program must still reach
// the cell the reference named.
TEST_F(VlaceCellReferenceTest, AReferenceConstantRelocatesThroughExport) {
  auto scroll = std::make_shared<xanadu::UserPermascroll>(
      xanadu::UserPermascroll::Config{.storageDir = dir / "scroll"});
  const std::string text = "the cell the reference names";
  const auto path        = (dir / "program").string();
  zigzag::CellRef entry  = 0;
  zigzag::CellRef named  = 0;
  {
    zigzag::ArenaManifold arena;
    zigzag::vortex::VortexCore core(arena);
    zigzag::vortex::VortexVM vm(core);
    for (int filler = 0; filler < 11; ++filler) arena.makeCell();
    xanadu::vlace::Compiler compiler(core, vm);
    xanadu::vlace::lower::LowerContext ctx(compiler);
    named                = arena.makeCell(text);
    const auto reference = ctx.emitConstant(CellValue{CellReference{named}});
    const auto read      = ctx.emitOp(OpcodeKind::CellOfReference, "#read");
    ctx.emitInput(read, reference.cell);
    const auto out = ctx.newRegister();
    ctx.emitOutput(read, out.cell);
    const auto halt  = ctx.emitOp(OpcodeKind::Halt, "#halt");
    const auto probe = ctx.emitOp(OpcodeKind::Nop, "#result_probe");
    ctx.emitInput(probe, out.cell);
    const auto block = ctx.swapBlock({});
    ASSERT_TRUE(block.entry);
    entry = *block.entry;
    ASSERT_TRUE(arena.link(core.home(), core.dims().spin,
                           zigzag::DimVector::POS, entry));
    const auto before = vm.run(vm.spawnCursor(entry), 1000);
    ASSERT_TRUE(before.success) << before.errorMessage;
    const std::vector<zigzag::CellRef> ops{read, halt, probe};
    xanadu::Store store(scroll);
    static_cast<void>(zigzag::vortex::exportProgram(core, vm, ops, store));
    store.save(path);
  }
  xanadu::Store store(scroll);
  ASSERT_NO_THROW(store.load(path));
  ASSERT_TRUE(store.structureHead());
  const auto manifold = store.rebuildManifold(*store.structureHead());
  zigzag::ArenaManifold arena(&manifold, store);
  zigzag::vortex::VortexCore core(arena);
  zigzag::vortex::VortexVM vm(core);
  const auto loaded =
      arena.linked(core.home(), core.dims().spin, zigzag::DimVector::POS);
  ASSERT_TRUE(loaded);
  EXPECT_NE(*loaded, entry) << "the cells did not move";
  auto terminal = *loaded;
  while (const auto next =
             arena.linked(terminal, core.dims().spin, zigzag::DimVector::POS))
    terminal = *next;
  ASSERT_EQ(vm.getOpcodeKind(terminal), OpcodeKind::Nop);
  const auto run = vm.run(vm.spawnCursor(*loaded), 1000);
  ASSERT_TRUE(run.success) << run.errorMessage;
  const auto slots = core.inputsOf(terminal);
  ASSERT_EQ(slots.size(), 1U);
  const auto result = vm.resultCell(slots.front());
  ASSERT_TRUE(result);
  EXPECT_EQ(arena.textOf(*result), text);
}

} // namespace
