/**
 * @file view_handle_refs_test.cpp
 * @brief Card "view-handle" of design/projects/vortex-export-relocation.md
 *        (section 23): a dynamic view handle's source and view boxes are
 *        reference cells made and read by MakeReference and CellOfReference,
 *        and the handle's in-graph epoch check is the arena's freshness rule
 *        asked by FreshnessOfCell.
 *
 * Three things are held here: the security rule (no constant number becomes a
 * reference through MakeReference), the freshness outcomes by name, and a
 * dynamic view handle's program, which steps a view at run time, exported or
 * promoted, saved, loaded and run, equal to the run where it was built.
 */
#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include "../support/scratch_dir.hpp"
#include "../support/vortex_result_probe.hpp"
#include "common/xanadu/multi_store.hpp"
#include "common/xanadu/store.hpp"
#include "common/xanadu/user_permascroll.hpp"
#include "common/xanadu/vortex/opcode_table.hpp"
#include "common/xanadu/vortex/program_export.hpp"
#include "common/xanadu/vortex/view_cells.hpp"
#include "common/xanadu/vortex/vortex_host.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"
#include "common/xanadu/vql/compiler.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"

namespace {

using namespace zigzag::vortex;
using testing::HasSubstr;
using zigzag::ArenaManifold;
using zigzag::CellRef;
using zigzag::DimVector;
namespace fs = std::filesystem;

struct TempDir {
  fs::path path =
      test_support::scratchRoot() /
      ("view_handle_refs_" +
       std::to_string(
           std::chrono::steady_clock::now().time_since_epoch().count()));
  TempDir() { fs::create_directories(path); }
  ~TempDir() {
    std::error_code ignored;
    fs::remove_all(path, ignored);
  }
};

struct Machine {
  ArenaManifold arena;
  VortexCore core{arena};
  VortexVM vm{core};

  /// One instruction on its own chain, operands bound, outputs a fresh cell.
  CellRef instruction(const OpcodeKind kind,
                      const std::vector<CellRef> &inputs) {
    const auto opcode = vm.mintOpcode(kind);
    for (const auto cell : inputs) core.bindInput(opcode, cell);
    core.bindOutput(opcode, arena.makeCell());
    return opcode;
  }
  ExecutionResult run(const CellRef opcode) {
    return vm.run(vm.spawnCursor(opcode, "view-handle-refs"), 1000);
  }
  std::string textOfResult(const CellRef opcode) {
    const auto cells = vm.resultCells(core.outputsOf(opcode).front());
    return cells.empty() ? std::string{"<none>"} : arena.textOf(cells.front());
  }
};

// -- the security rule -------------------------------------------------------

// MakeReference reads its operand as a cell and never as a number. A scalar
// holding a live cell's number therefore names the scalar's own cell, not the
// cell the number names: the one road by which CellOfInt turns a number into a
// cell is still the only one, and it carries the constant rule
// (computedOperand).
TEST(ViewHandleRefsTest, AConstantNumberIsNotTurnedIntoAReferenceToItsCell) {
  Machine m;
  const auto named  = m.arena.makeCell("the cell the number names");
  const auto number = m.arena.makeScalarCell(static_cast<std::int64_t>(named));
  const auto make   = m.instruction(OpcodeKind::MakeReference, {number});
  const auto result = m.run(make);
  ASSERT_TRUE(result.success) << result.errorMessage;
  const auto made = m.vm.resultCells(m.core.outputsOf(make).front());
  ASSERT_EQ(made.size(), 1U);
  EXPECT_EQ(m.arena.handleTarget(made.front()), number)
      << "the reference names the scalar cell, never the cell its number names";
  EXPECT_NE(m.arena.handleTarget(made.front()), named);
}

TEST(ViewHandleRefsTest, ANumberIsNotAReferenceCellToRead) {
  Machine m;
  const auto named  = m.arena.makeCell("named");
  const auto number = m.arena.makeScalarCell(static_cast<std::int64_t>(named));
  const auto read   = m.instruction(OpcodeKind::CellOfReference, {number});
  const auto result = m.run(read);
  EXPECT_FALSE(result.success);
  EXPECT_THAT(result.errorMessage, HasSubstr("not a reference cell"));
}

TEST(ViewHandleRefsTest, AnAbsentOperandIsRefusedByName) {
  Machine m;
  // A reference slot with no cell: the VM's absent reference, which a Link that
  // finds no neighbour answers.
  const auto holder = m.arena.makeCell("holder");
  const auto link   = m.vm.mintOpcode(OpcodeKind::Link);
  m.core.bindInput(link, holder);
  m.core.bindInput(link, m.arena.makeScalarCell(std::int64_t{12345}));
  m.core.bindInput(link, m.arena.makeScalarCell(std::int64_t{1}));
  const auto absent = m.arena.makeCell();
  m.core.bindOutput(link, absent);
  const auto make = m.vm.mintOpcode(OpcodeKind::MakeReference);
  m.core.bindInput(make, absent);
  m.core.bindOutput(make, m.arena.makeCell());
  zigzag::expectWritten(
      m.arena.link(link, m.core.dims().spin, DimVector::POS, make));
  const auto result = m.run(link);
  EXPECT_FALSE(result.success);
  EXPECT_THAT(result.errorMessage, HasSubstr("not a cell in the arena"));
}

// -- the freshness outcomes, by name ----------------------------------------

TEST(ViewHandleRefsTest, FreshnessIsAnsweredByTheNameOfTheArenasOutcome) {
  Machine m;
  const auto named   = m.arena.makeCell("a cell");
  const auto epoch   = static_cast<std::int64_t>(*m.arena.epochOfCell(named));
  const auto outcome = [&](const CellRef cell, const CellRef witness) {
    const auto ask =
        m.instruction(OpcodeKind::FreshnessOfCell, {cell, witness});
    const auto result = m.run(ask);
    EXPECT_TRUE(result.success) << result.errorMessage;
    return m.textOfResult(ask);
  };
  EXPECT_EQ(outcome(named, m.arena.makeScalarCell(epoch)), "Fresh");
  EXPECT_EQ(outcome(named, m.arena.makeScalarCell(epoch + 1)), "Released");
  EXPECT_EQ(outcome(named, m.arena.makeCell("not a number")), "NotANumber");
  // No witness at all: a bare cell holding no value is not the absent
  // reference, so the box is the unrecorded one through a Link that finds none.
  const auto holder = m.arena.makeCell("holder");
  const auto probe  = m.vm.mintOpcode(OpcodeKind::Link);
  m.core.bindInput(probe, holder);
  m.core.bindInput(probe, m.arena.makeScalarCell(std::int64_t{12345}));
  m.core.bindInput(probe, m.arena.makeScalarCell(std::int64_t{1}));
  const auto none = m.arena.makeCell();
  m.core.bindOutput(probe, none);
  const auto ask = m.vm.mintOpcode(OpcodeKind::FreshnessOfCell);
  m.core.bindInput(ask, named);
  m.core.bindInput(ask, none);
  m.core.bindOutput(ask, m.arena.makeCell());
  zigzag::expectWritten(
      m.arena.link(probe, m.core.dims().spin, DimVector::POS, ask));
  ASSERT_TRUE(m.run(probe).success);
  EXPECT_EQ(m.textOfResult(ask), "Unrecorded");
}

TEST(ViewHandleRefsTest,
     AReusedNumberSaysReleasedWhereTheRecordedEpochDiffers) {
  Machine m;
  (void)m.arena.makeCell("below");
  const auto mark  = m.arena.mark();
  const auto gone  = m.arena.makeCell("minted after the mark");
  const auto epoch = static_cast<std::int64_t>(*m.arena.epochOfCell(gone));
  ASSERT_TRUE(m.arena.release(mark).has_value());
  const auto reused = m.arena.makeCell("reused");
  ASSERT_EQ(reused, gone);
  const auto witness = m.arena.makeScalarCell(epoch);
  const auto ask =
      m.instruction(OpcodeKind::FreshnessOfCell, {reused, witness});
  ASSERT_TRUE(m.run(ask).success);
  EXPECT_EQ(m.textOfResult(ask), "Released");
}

// -- a dynamic view handle's program, exported and promoted -----------------

// A view made by the program and stepped through value(): the handle's boxes
// are made by the compiler, read back by the resolve routine and judged by the
// arena's rule, all in the graph.
constexpr const char *viewQuery = "##{ d.1 <=> d.priority }/value()";

// A dimension step through the view also walks a dimension the fold chose at
// run time (DimByName feeding RankBegin): a computed dimension operand, which
// export accepts as the producer's own output (section 25).
constexpr const char *walkQuery = "##{ d.1 <=> d.priority }/+d.1/value()";

/// The world a view is stepped in: the home cell, a chain of two cells on
/// d.priority. The query names d.1 and d.priority itself.
void populate(Machine &m) {
  const auto priority = m.core.findOrMintDimension("d.priority");
  (void)m.core.findOrMintDimension("d.1");
  const auto high   = m.arena.makeCell("high");
  const auto urgent = m.arena.makeCell("urgent");
  zigzag::expectWritten(m.arena.link(m.core.home(), priority, false, high));
  zigzag::expectWritten(m.arena.link(high, priority, false, urgent));
  zigzag::expectWritten(m.arena.link(m.core.home(),
                                     m.core.findOrMintDimension("d.owner"),
                                     false, m.arena.makeCell("Alice")));
}

/// `$t` is the home cell, a source the session already holds, which a computed
/// rule needs (a view over a run-time source cannot compile its rule).
xanadu::vql::CompilationOptions optionsFor(const std::string_view query,
                                           const VortexCore &core) {
  xanadu::vql::CompilationOptions options;
  if (query.starts_with("$t")) options.initialBindings["t"] = {core.home()};
  return options;
}

/// Every text a run left in a result port, in order.
std::vector<std::string> textsAt(const ArenaManifold &arena, VortexVM &vm,
                                 const std::vector<CellRef> &ports) {
  std::vector<std::string> texts;
  for (const auto port : ports)
    for (const auto cell : vm.resultCells(port))
      texts.push_back(arena.textOf(cell));
  return texts;
}

std::vector<std::string> runLive(const char *query = viewQuery) {
  Machine m;
  populate(m);
  xanadu::vql::MultiStoreCoordinator coordinator{m.core};
  xanadu::vql::VQLCompiler compiler(coordinator, m.vm);
  const auto compiled = compiler.compile(query, optionsFor(query, m.core));
  EXPECT_TRUE(compiled.success) << compiled.errorMessage;
  if (!compiled.success || !compiled.cursor) return {"compile refused"};
  const auto run = m.vm.run(*compiled.cursor, 20000);
  if (!run.success) return {"refused: " + run.errorMessage};
  return textsAt(m.arena, m.vm, compiled.resultSlots);
}

std::vector<std::string> runReloaded(xanadu::Store &reloaded) {
  const auto manifold =
      reloaded.rebuildManifold(reloaded.primaryCurrentVersion());
  ArenaManifold arena(&manifold, reloaded);
  VortexCore core(arena);
  VortexVM vm(core);
  const auto entry =
      arena.linked(core.home(), core.dims().spin, DimVector::POS);
  if (!entry) return {"no entry"};
  const auto run = vm.run(vm.spawnCursor(*entry, "view-reload"), 20000);
  if (!run.success) return {"refused: " + run.errorMessage};
  auto current = *entry;
  auto next    = arena.linked(current, core.dims().spin, DimVector::POS);
  while (next && vm.getOpcodeKind(*next) != OpcodeKind::Halt) {
    current = *next;
    next    = arena.linked(current, core.dims().spin, DimVector::POS);
  }
  if (!next) return {"no halt"};
  const auto probe = test_support::resultProbeAtEnd(core, vm, *entry);
  if (!probe) return {"no result probe"};
  return textsAt(arena, vm, core.inputsOf(*probe));
}

std::vector<std::string> exportAndRun(const char *query,
                                      const std::vector<std::string> &live) {
  TempDir temporary;
  auto scroll = std::make_shared<xanadu::UserPermascroll>(
      xanadu::UserPermascroll::Config{.storageDir = temporary.path / "scroll"});
  {
    Machine m;
    populate(m);
    xanadu::vql::MultiStoreCoordinator coordinator{m.core};
    xanadu::vql::VQLCompiler compiler(coordinator, m.vm);
    const auto compiled = compiler.compile(query, optionsFor(query, m.core));
    EXPECT_TRUE(compiled.success) << compiled.errorMessage;
    if (!compiled.success || !compiled.terminalOpcode)
      return {"compile refused"};
    test_support::attachResultProbe(m.core, m.vm, *compiled.terminalOpcode,
                                    compiled.resultSlots);
    const auto count = [&](const OpcodeKind kind) {
      return std::ranges::count_if(
          compiled.generatedOpcodes,
          [&](const CellRef op) { return m.vm.getOpcodeKind(op) == kind; });
    };
    EXPECT_GT(count(OpcodeKind::FreshnessOfCell), 0);
    EXPECT_GT(count(OpcodeKind::CellOfReference), 0);
    EXPECT_GT(count(OpcodeKind::MakeReference), 0);
    xanadu::Store store(scroll);
    compiler.exportToStore(store);
    store.save((temporary.path / "program").string());
  }
  xanadu::Store reloaded(scroll);
  reloaded.load((temporary.path / "program").string());
  (void)live;
  return runReloaded(reloaded);
}

std::vector<std::string> promoteAndRun(const char *query) {
  TempDir temporary;
  auto scroll = std::make_shared<xanadu::UserPermascroll>(
      xanadu::UserPermascroll::Config{.storageDir = temporary.path / "scroll"});
  CellRef entry{};
  {
    xanadu::Store store(scroll);
    const auto genesis = store.sliceGenesis({});
    const auto base    = store.rebuildManifold(genesis);
    VortexHost host(&base);
    auto &ctx           = host.primaryContext();
    const auto priority = ctx.core.findOrMintDimension("d.priority");
    (void)ctx.core.findOrMintDimension("d.1");
    const auto high   = ctx.arena.makeCell("high");
    const auto urgent = ctx.arena.makeCell("urgent");
    zigzag::expectWritten(
        ctx.arena.link(ctx.core.home(), priority, false, high));
    zigzag::expectWritten(ctx.arena.link(high, priority, false, urgent));
    const auto owner = ctx.core.findOrMintDimension("d.owner");
    zigzag::expectWritten(ctx.arena.link(ctx.core.home(), owner, false,
                                         ctx.arena.makeCell("Alice")));
    xanadu::vql::MultiStoreCoordinator coordinator{ctx.core};
    xanadu::vql::VQLCompiler compiler(coordinator, ctx.vm);
    const auto compiled = compiler.compile(query, optionsFor(query, ctx.core));
    EXPECT_TRUE(compiled.success) << compiled.errorMessage;
    if (!compiled.success || !compiled.entryOpcode || !compiled.terminalOpcode)
      return {"compile refused"};
    test_support::attachResultProbe(ctx.core, ctx.vm, *compiled.terminalOpcode,
                                    compiled.resultSlots);
    const auto promoted =
        host.promoteAndAttachToStore(*compiled.entryOpcode, zigzag::noCell,
                                     "d.spin", DimVector::POS, store, genesis);
    if (!promoted) return {"promote refused"};
    entry = promoted->cells.front();
    store.save((temporary.path / "program").string());
  }
  xanadu::Store reloaded(scroll);
  reloaded.load((temporary.path / "program").string());
  const auto manifold =
      reloaded.rebuildManifold(reloaded.primaryCurrentVersion());
  ArenaManifold arena(&manifold, reloaded);
  VortexCore core(arena);
  VortexVM vm(core);
  const auto run = vm.run(vm.spawnCursor(entry, "view-promote"), 20000);
  if (!run.success) return {"refused: " + run.errorMessage};
  auto current = entry;
  auto next    = arena.linked(current, core.dims().spin, DimVector::POS);
  while (next && vm.getOpcodeKind(*next) != OpcodeKind::Halt) {
    current = *next;
    next    = arena.linked(current, core.dims().spin, DimVector::POS);
  }
  if (!next) return {"no halt"};
  const auto probe = test_support::resultProbeAtEnd(core, vm, entry);
  if (!probe) return {"no result probe"};
  return textsAt(arena, vm, core.inputsOf(*probe));
}

void expectSurvives(const char *query) {
  const auto live = runLive(query);
  ASSERT_FALSE(live.empty());
  ASSERT_NE(live.front().rfind("refused", 0), 0U) << live.front();
  ASSERT_NE(live.front().rfind("compile refused", 0), 0U);
  EXPECT_FALSE(live.front().empty());
  EXPECT_EQ(exportAndRun(query, live), live) << "export";
  EXPECT_EQ(promoteAndRun(query), live) << "promote";
}

TEST(ViewHandleProgramTest, AViewSteppedAtRunTimeRunsAsBuiltAfterAnExport) {
  expectSurvives(viewQuery);
}

TEST(ViewHandleProgramTest,
     AViewWalkedAtRunTimeRunsAsBuiltAfterExportAndPromote) {
  expectSurvives(walkQuery);
}

// A computed rule of the view: the step compares the view it walks with the
// rule's view, which must be a comparison of cells, not of a number the
// compiling session wrote into the program.
TEST(ViewHandleProgramTest, AComputedRuleFindsItsViewAfterAReload) {
  expectSurvives("$t{ +d.top := ./+d.owner/value() }/+d.top/value()");
}

TEST(ViewHandleProgramTest,
     ADimensionOperandThatIsConstantStillNeedsADimension) {
  // The computed-operand rule does not loosen a constant: a number that names
  // no dimension is refused by name, as before.
  Machine m;
  const auto opcode = m.vm.mintOpcode(OpcodeKind::RankBegin);
  m.core.bindInput(opcode, m.arena.makeCell("source"));
  m.core.bindInput(opcode, m.arena.makeScalarCell(std::int64_t{999999}));
  m.core.bindInput(opcode, m.arena.makeScalarCell(std::int64_t{1}));
  m.core.bindOutput(opcode, m.arena.makeCell());
  const std::array<CellRef, 1> entry{opcode};
  EXPECT_THROW((void)collectProgramRelocations(m.core, m.vm, entry),
               std::runtime_error);
}

} // namespace
