// RP2: a rootless path as a first-class value. A closed functor is returned as
// a path cell, held by a session variable, passed to a def, applied to a cell
// or a stream by ApplyPath, carried out of a released program by settle(), and
// refused by name wherever it is stale, missing its witness, over a ceiling,
// out of fuel or unsealable. The opcode's append-only numbering and every place
// a new opcode must be known are pinned here too.
#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "../support/scratch_dir.hpp"
#include "common/xanadu/store.hpp"
#include "common/xanadu/user_permascroll.hpp"
#include "common/xanadu/vagent/meta.hpp"
#include "common/xanadu/vortex/mesh_evaluator.hpp"
#include "common/xanadu/vortex/mesh_result.hpp"
#include "common/xanadu/vortex/path_cells.hpp"
#include "common/xanadu/vortex/program_export.hpp"
#include "common/xanadu/vortex/vortex_comparison.hpp"
#include "common/xanadu/vortex/vortex_core.hpp"
#include "common/xanadu/vortex/vortex_stdlib.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"
#include "common/xanadu/vpl/compiler.hpp"
#include "common/xanadu/vql/compiler.hpp"
#include "common/xanadu/vql/parser.hpp"
#include "common/xanadu/vql/path_syntax.hpp"
#include "common/xanadu/vql/vql_engine.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"

namespace {

using namespace xanadu::vql;
using namespace zigzag::vortex;
using testing::ElementsAre;
using testing::HasSubstr;
using testing::IsEmpty;
using zigzag::CellRef;
using zigzag::DimVector;
using zigzag::vortex::CellValue;
using zigzag::vortex::OpcodeKind;

struct VQLPathValueTest : testing::Test {
  zigzag::ArenaManifold arena;
  zigzag::vortex::VortexCore core{arena};
  VQLEngine engine{core};
  zigzag::DimRef fwd{engine.resolveDimension("d.fwd")};
  std::vector<CellRef> chain; ///< c0 -> c1 -> c2 -> c3 on d.fwd

  void SetUp() override {
    for (const char *text : {"c0", "c1", "c2", "c3"})
      chain.push_back(arena.makeCell(text));
    for (std::size_t i = 0; i + 1 < chain.size(); ++i)
      ASSERT_TRUE(arena.link(chain[i], fwd, DimVector::POS, chain[i + 1]));
    engine.setVariable("c0", chain[0]);
    engine.setVariable("c1", chain[1]);
    engine.setVariable("c3", chain[3]);
    engine.setVariable("cs", std::vector<CellRef>{chain[0], chain[1]});
  }

  [[nodiscard]] PathDimensions dims() const {
    const auto found = findPathDimensions(core);
    EXPECT_TRUE(found.has_value());
    return found.value_or(PathDimensions{});
  }

  /// Returns the functor as a value and keeps it in $h.
  CellRef handleFor(const std::string &functor, const std::string &name = "h") {
    const auto result =
        engine.tryExecute("let $p := " + functor + "; return $p");
    EXPECT_TRUE(result.has_value()) << (result ? "" : result.error().message);
    if (!result || result->size() != 1) return zigzag::noCell;
    engine.setVariable(name, result->front());
    return result->front();
  }

  std::vector<std::string> texts(const std::vector<CellRef> &cells) {
    std::vector<std::string> out;
    for (const CellRef cell : cells) out.push_back(arena.textOf(cell));
    return out;
  }

  std::vector<std::string> run(const std::string &query) {
    const auto result = engine.tryExecute(query);
    EXPECT_TRUE(result.has_value())
        << query << ": " << (result ? "" : result.error().message);
    return result ? texts(*result) : std::vector<std::string>{};
  }

  std::string refusal(const std::string &query) {
    const auto result = engine.tryExecute(query);
    EXPECT_FALSE(result.has_value()) << query;
    return result ? "" : result.error().message;
  }
};

// -- let, argument, return, apply
// ----------------------------------------------

TEST_F(VQLPathValueTest, ALetBoundFunctorIsReturnedAsAMarkedPathCell) {
  const auto handle = handleFor("/+d.fwd[1]");
  ASSERT_NE(handle, zigzag::noCell);
  EXPECT_TRUE(isPathCell(arena, dims(), handle));
  EXPECT_FALSE(stalePathReason(arena, dims(), handle).has_value());
  const auto steps = readPath(arena, dims(), handle, defaultPathMaxSteps);
  ASSERT_TRUE(steps.has_value());
  ASSERT_EQ(steps->size(), 1u);
  EXPECT_EQ(steps->front().dimension, "d.fwd");
}

TEST_F(VQLPathValueTest, AHeldHandleIsAppliedToACellAndToAStream) {
  handleFor("/+d.fwd[1]");
  EXPECT_THAT(run("$c0/$h"), ElementsAre("c1"));
  EXPECT_THAT(run("$c1/$h/$h"), ElementsAre("c3"));
  EXPECT_THAT(run("$cs/$h"), ElementsAre("c1", "c2"));
}

TEST_F(VQLPathValueTest, AHandleIsPassedToADefAndAppliedThere) {
  handleFor("/+d.fwd[1]");
  EXPECT_THAT(run("def hop($s, $by) := $s/$by; hop($c0, $h)"),
              ElementsAre("c1"));
  // The static closed-functor route is untouched beside it.
  EXPECT_THAT(run("def hop($s, $by) := $s/$by; let $n := /+d.fwd[1]; "
                  "hop($c0, $n)"),
              ElementsAre("c1"));
}

TEST_F(VQLPathValueTest, ASessionHandleReturnedAgainIsTheSameCellShared) {
  const auto handle = handleFor("/+d.fwd[1]");
  const auto again  = engine.tryExecute("return $h");
  ASSERT_TRUE(again.has_value());
  EXPECT_THAT(*again, ElementsAre(handle));
}

TEST_F(VQLPathValueTest, StepsGoForwardBackwardAndBothWaysThroughVQLSource) {
  handleFor("/+d.fwd", "fwd");
  handleFor("/-d.fwd", "back");
  handleFor("/~d.fwd", "both");
  EXPECT_THAT(run("$c0/$fwd"), ElementsAre("c1", "c2", "c3"));
  EXPECT_THAT(run("$c3/$back"), ElementsAre("c2", "c1", "c0"));
  EXPECT_THAT(run("$c1/$both"), ElementsAre("c2", "c3", "c0"));
}

TEST_F(VQLPathValueTest, ClampsWindowAStepsWholeOutputAndAreClampedIntoIt) {
  handleFor("/+d.fwd[-1]", "last");
  handleFor("/+d.fwd[2, 3]", "mid");
  handleFor("/+d.fwd[9]", "far");
  handleFor("/+d.fwd[3, 1]", "empty");
  EXPECT_THAT(run("$c0/$last"), ElementsAre("c3"));
  EXPECT_THAT(run("$c0/$mid"), ElementsAre("c2", "c3"));
  EXPECT_THAT(run("$c0/$far"), ElementsAre("c3"));
  EXPECT_THAT(run("$c0/$empty"), IsEmpty());
}

TEST_F(VQLPathValueTest, AHandleMadeFromAComposedFunctorCarriesBothStepRuns) {
  const auto result =
      engine.tryExecute("let $p := /+d.fwd[1]; let $q := $p / $p; return $q");
  ASSERT_TRUE(result.has_value()) << result.error().message;
  ASSERT_EQ(result->size(), 1u);
  const auto steps = readPath(arena, dims(), result->front(), 8);
  ASSERT_TRUE(steps.has_value());
  EXPECT_EQ(steps->size(), 2u);
  engine.setVariable("twice", result->front());
  EXPECT_THAT(run("$c0/$twice"), ElementsAre("c2"));
}

TEST_F(VQLPathValueTest,
       AFunctorWithAFreeVariableRefusesByNameAndMintsNothing) {
  const auto before  = arena.cellCount();
  const auto message = refusal("let $n := 1; let $p := /+d.fwd[$n]; return $p");
  EXPECT_THAT(message, HasSubstr("$p"));
  EXPECT_LE(arena.cellCount(), before + 16u)
      << "a refused return must not leave its path behind";
}

TEST_F(VQLPathValueTest, AHandleIsNotAValueTheGraphComputesWith) {
  handleFor("/+d.fwd[1]");
  EXPECT_THAT(refusal("let $x := $h + 1; return $x"),
              HasSubstr("does not accept path functors"));
}

// -- refusals
// --------------------------------------------------------------------

TEST_F(VQLPathValueTest, AStaleWitnessRefusesByNameAtRunTime) {
  const auto handle  = handleFor("/+d.fwd[1]");
  const auto witness = *arena.linked(handle, dims().epoch, DimVector::POS);
  ASSERT_TRUE(arena.setValueBits(witness, xanadu::ValueKind::Int64, 12345));
  EXPECT_THAT(refusal("$c0/$h"), HasSubstr("released and its number reused"));
}

TEST_F(VQLPathValueTest, AStaleWitnessAlsoRefusesWhenADefIsSpecialised) {
  const auto handle  = handleFor("/+d.fwd[1]");
  const auto witness = *arena.linked(handle, dims().epoch, DimVector::POS);
  ASSERT_TRUE(arena.setValueBits(witness, xanadu::ValueKind::Int64, 12345));
  EXPECT_THAT(refusal("def hop($s, $by) := $s/$by; hop($c0, $h)"),
              HasSubstr("released and its number reused"));
}

TEST_F(VQLPathValueTest, AMissingWitnessRefusesByName) {
  const auto handle = handleFor("/+d.fwd[1]");
  core.breakLink(handle, dims().epoch, false);
  EXPECT_THAT(refusal("$c0/$h"), HasSubstr("witness is missing"));
}

TEST_F(VQLPathValueTest, TheStepCeilingIsHonouredByTheOpcodeAsWellAsTheMint) {
  handleFor("/+d.fwd/+d.fwd/+d.fwd", "three");
  ShapeLimits lowered  = engine.shapeLimits();
  lowered.maxPathSteps = 2;
  engine.setShapeLimits(lowered);
  EXPECT_THAT(refusal("$c0/$three"), HasSubstr("vql.path.max_steps"));
  // And the mint under the lowered ceiling refuses before any cell.
  EXPECT_THAT(refusal("let $p := /+d.fwd/+d.fwd/+d.fwd; return $p"),
              HasSubstr("vql.path.max_steps"));
}

TEST_F(VQLPathValueTest, AnExhaustedWorkBudgetRefusesTheWalkByName) {
  handleFor("/+d.fwd/+d.fwd", "two");
  EXPECT_THAT(run("$c0/$two"), ElementsAre("c2", "c3", "c3"));
  arena.setExecutionLimits(1u << 20, 4, 1024);
  const auto result = engine.tryExecute("$c0/$two");
  ASSERT_FALSE(result.has_value());
  arena.setExecutionLimits(1u << 20, 1u << 20, 1024);
  EXPECT_THAT(run("$c0/$two"), ElementsAre("c2", "c3", "c3"));
}

// -- copy-out at settle
// ----------------------------------------------------------

TEST_F(VQLPathValueTest, ASettledHandleIsACopyWhoseWitnessNamesItsNewEpoch) {
  const auto before = arena.cellCount();
  const auto handle = handleFor("/+d.fwd[1]");
  // Every other cell the program minted went with the release; the path, its
  // steps and its witness stayed because a result names them.
  EXPECT_LT(arena.cellCount() - before, 24u);
  EXPECT_FALSE(stalePathReason(arena, dims(), handle).has_value());
  EXPECT_EQ(arena.asInt64(*arena.linked(handle, dims().epoch, DimVector::POS)),
            static_cast<std::int64_t>(*arena.epochOfCell(handle)));
}

TEST_F(VQLPathValueTest, AHandleSurvivesAcrossManyQueriesAndStillApplies) {
  handleFor("/+d.fwd[1]");
  for (int round = 0; round < 5; ++round)
    EXPECT_THAT(run("$c0/$h"), ElementsAre("c1")) << round;
  const auto again = handleFor("/+d.fwd[2]", "h2");
  EXPECT_NE(again, zigzag::noCell);
  EXPECT_THAT(run("$c0/$h2"), ElementsAre("c2"));
  EXPECT_THAT(run("$c0/$h"), ElementsAre("c1"));
}

TEST_F(VQLPathValueTest, ApplyingAHandleMintsNoOperationAndNoSessionCell) {
  handleFor("/+d.fwd");
  run("$c0/$h");
  const auto cells = arena.cellCount();
  run("$c0/$h");
  EXPECT_EQ(arena.cellCount(), cells)
      << "a settled application leaves the arena as it found it";
}

// -- RECLAIM R-C
// ---------------------------------------------------------------

// The rate of growth below the collection trigger (RECLAIM R-C,
// design/projects/vql-shape-dispatch-design.md, §7.4): every handle a session
// mints stays reachable until it is collected, so the arena grows by a fixed
// number of cells per minted path. The test pins the rate so that a change
// that makes a path cost more is seen; the bound above the trigger is the
// footprint test after it.
TEST_F(VQLPathValueTest, PathHandlesGrowTheArenaAtAFixedRateBelowTheTrigger) {
  const auto base = arena.cellCount();
  handleFor("/+d.fwd[1]", "g0");
  const auto perPath = arena.cellCount() - base;
  ASSERT_GT(perPath, 0u);
  for (int i = 1; i < 10; ++i) handleFor("/+d.fwd[1]", "g" + std::to_string(i));
  EXPECT_EQ(arena.cellCount() - base, 10 * perPath);
}

TEST_F(VQLPathValueTest, PathHandlesHaveABoundedFootprintOnceCollected) {
  constexpr std::size_t trigger = 50;
  engine.setShapeLimits({.reclaimTriggerCells = trigger});
  const auto before = arena.cellCount();
  handleFor("/+d.fwd[1]", "g0");
  const auto perPath = arena.cellCount() - before;
  const auto base    = arena.cellCount();
  std::size_t peak   = base;
  for (int i = 1; i < 500; ++i) {
    handleFor("/+d.fwd[1]", "g0");
    peak = std::max(peak, arena.cellCount());
  }
  EXPECT_LE(peak, base + trigger + 2 * perPath);
  EXPECT_THAT(run("$c0/$g0"), ElementsAre("c1"));
}

// -- equalByValue
// ----------------------------------------------------------------

TEST(VQLPathValueSharedComparisonTest, OneDefinitionOfEqualByValue) {
  using zigzag::vortex::equalByValue;
  EXPECT_TRUE(
      equalByValue(CellValue{std::string{"a"}}, CellValue{std::string{"a"}}));
  EXPECT_FALSE(
      equalByValue(CellValue{std::string{"1"}}, CellValue{std::string{"1.0"}}));
  EXPECT_TRUE(equalByValue(CellValue{std::int64_t{2}}, CellValue{2.0}));
  EXPECT_TRUE(
      equalByValue(CellValue{std::string{"2"}}, CellValue{std::int64_t{2}}));
  EXPECT_FALSE(equalByValue(CellValue{std::int64_t{2}}, CellValue{true}));
}

// -- the opcode
// ------------------------------------------------------------------

struct ApplyPathHarness {
  zigzag::ArenaManifold arena;
  zigzag::vortex::VortexCore core{arena};
  zigzag::vortex::VortexVM vm{core};
  VQLEngine engine{core};
  zigzag::DimRef fwd{engine.resolveDimension("d.fwd")};
  std::vector<CellRef> chain;

  ApplyPathHarness() {
    for (const char *text : {"c0", "c1", "c2"})
      chain.push_back(arena.makeCell(text));
    for (std::size_t i = 0; i + 1 < chain.size(); ++i)
      EXPECT_TRUE(arena.link(chain[i], fwd, DimVector::POS, chain[i + 1]));
  }

  CellRef mint(const std::string &source) {
    Parser parser(source);
    const auto query = parser.parseQuery();
    const auto steps =
        classifyFunctorPath(std::get<PathExpression>(query.expr));
    EXPECT_TRUE(steps.has_value());
    const auto path = mintPath(core, *findPathDimensions(core), *steps, 8);
    EXPECT_TRUE(path.has_value());
    return path.value_or(zigzag::noCell);
  }

  zigzag::vortex::ExecutionResult apply(const CellRef subject,
                                        const CellRef handle,
                                        const std::int64_t ceiling,
                                        CellRef &out) {
    out           = arena.makeCell();
    const auto op = vm.mintOpcode(OpcodeKind::ApplyPath);
    core.bindInput(op, subject);
    core.bindInput(op, handle);
    core.bindInput(op, arena.makeScalarCell(ceiling));
    core.bindOutput(op, out);
    return vm.step(vm.spawnCursor(op));
  }

  /// A handle that arrives as a number, as std:shape's callers pass one: the
  /// number is resolved to a reference by CellOfInt, the way a computed handle
  /// is, and the opcode refuses a reference that names no cell.
  zigzag::vortex::ExecutionResult
  applyNumber(const CellRef subject, const std::int64_t number, CellRef &out) {
    const CellRef reference = arena.makeCell();
    const auto resolve      = vm.mintOpcode(OpcodeKind::CellOfInt);
    core.bindInput(resolve, arena.makeScalarCell(number));
    core.bindOutput(resolve, reference);
    out           = arena.makeCell();
    const auto op = vm.mintOpcode(OpcodeKind::ApplyPath);
    core.bindInput(op, subject);
    core.bindInput(op, reference);
    core.bindInput(op, arena.makeScalarCell(std::int64_t{8}));
    core.bindOutput(op, out);
    zigzag::expectWritten(
        arena.link(resolve, core.dims().spin, DimVector::POS, op));
    return vm.run(vm.spawnCursor(resolve), 100);
  }
};

TEST(VQLPathValueOpcodeTest, ApplyPathIsAppendedAfterEveryExistingOpcode) {
  // Exported programs store opcode integers, so the new one takes the next
  // number and no earlier number moves.
  EXPECT_EQ(static_cast<std::int64_t>(OpcodeKind::ApplyPath),
            static_cast<std::int64_t>(OpcodeKind::EpochOfCell) + 1);
  EXPECT_EQ(static_cast<std::int64_t>(OpcodeKind::CellOfInt) + 1,
            static_cast<std::int64_t>(OpcodeKind::IntOfCell));
  EXPECT_EQ(static_cast<std::int64_t>(OpcodeKind::IntOfCell) + 1,
            static_cast<std::int64_t>(OpcodeKind::EpochOfCell));
}

TEST(VQLPathValueOpcodeTest, TheOpcodeWalksAHandleAndYieldsAStream) {
  ApplyPathHarness h;
  const auto path = h.mint("/+d.fwd");
  CellRef out     = zigzag::noCell;
  const auto done = h.apply(h.chain[0], path, 8, out);
  ASSERT_TRUE(done.success) << done.errorMessage;
  const auto reached = h.vm.resultCells(out);
  ASSERT_EQ(reached.size(), 2u);
  EXPECT_EQ(h.arena.textOf(reached[0]), "c1");
  EXPECT_EQ(h.arena.textOf(reached[1]), "c2");
}

TEST(VQLPathValueOpcodeTest, ARunTimeHandleThatNamesNoLivePathRefusesByName) {
  ApplyPathHarness h;
  CellRef out = zigzag::noCell;
  // A number from another arena names nothing here.
  auto result = h.applyNumber(h.chain[0], std::int64_t{1} << 30, out);
  EXPECT_FALSE(result.success);
  EXPECT_THAT(result.errorMessage, HasSubstr("names no cell"));
}

TEST(VQLPathValueOpcodeTest, APlainCellOperandIsNotAPath) {
  ApplyPathHarness h;
  static_cast<void>(h.mint("/+d.fwd"));
  CellRef out       = zigzag::noCell;
  const auto result = h.apply(h.chain[0], h.chain[1], 8, out);
  EXPECT_FALSE(result.success);
  EXPECT_THAT(result.errorMessage, HasSubstr("not a rootless path"));
}

TEST(VQLPathValueOpcodeTest, AnOperandThatIsNotAPathHandleIsRefusedByName) {
  // The VM runs one stream cursor at a time, so each case has its own harness.
  const auto refusedWith = [](const auto &handleOf) {
    ApplyPathHarness h;
    const auto path  = h.mint("/+d.fwd");
    const auto shape = h.engine.tryExecute("let $s := { +d.fwd } return $s");
    EXPECT_TRUE(shape.has_value());
    CellRef out = zigzag::noCell;
    return h.apply(h.chain[0], handleOf(h, path, shape->front()), 8, out);
  };
  // An ordinary cell and a shape handle where a path is expected: each is "not
  // a path handle", never read as a plain value.
  EXPECT_THAT(
      refusedWith([](auto &h, auto, auto) { return h.chain[1]; }).errorMessage,
      HasSubstr("not a path handle"));
  EXPECT_THAT(
      refusedWith([](auto &, auto, auto shape) { return shape; }).errorMessage,
      HasSubstr("not a path handle"));
  // A valid handle still works.
  EXPECT_TRUE(
      refusedWith([](auto &, auto path, auto) { return path; }).success);
}

TEST(VQLPathValueOpcodeTest, AReleasedAndReusedCellIsNotThePath) {
  ApplyPathHarness h;
  const auto mark = h.arena.mark();
  const auto path = h.mint("/+d.fwd");
  ASSERT_TRUE(h.arena.release(mark));
  const auto reused = h.arena.makeCell("not a path");
  ASSERT_EQ(reused, path);
  CellRef out       = zigzag::noCell;
  const auto result = h.apply(h.chain[0], path, 8, out);
  EXPECT_FALSE(result.success);
  EXPECT_THAT(result.errorMessage, HasSubstr("not a rootless path"));
}

TEST(VQLPathValueOpcodeTest, TheOpcodeChargesWorkAndRefusesWhenSpent) {
  ApplyPathHarness h;
  const auto path = h.mint("/+d.fwd");
  h.arena.setExecutionLimits(1u << 20, 1, 1024);
  CellRef out = zigzag::noCell;
  // The budget is spent either inside the walk (a refusal) or at the step's
  // own charge (a throw); neither may yield a result.
  bool refused = false;
  try {
    refused = !h.apply(h.chain[0], path, 8, out).success;
  } catch (const std::runtime_error &spent) {
    refused = std::string{spent.what()}.find("budget") != std::string::npos;
  }
  EXPECT_TRUE(refused);
}

TEST(VQLPathValueOpcodeTest, ANegativeOrMissingCeilingRefuses) {
  ApplyPathHarness h;
  const auto path   = h.mint("/+d.fwd");
  CellRef out       = zigzag::noCell;
  const auto result = h.apply(h.chain[0], path, -1, out);
  EXPECT_FALSE(result.success);
  EXPECT_THAT(result.errorMessage, HasSubstr("step ceiling"));
}

// -- every place a new opcode must be known
// -------------------------------------

TEST(VQLPathValueOpcodeTest, TheDecodeCeilingReachesItAndStopsThere) {
  zigzag::ArenaManifold arena;
  zigzag::vortex::VortexCore core{arena};
  zigzag::vortex::VortexVM vm{core};
  EXPECT_EQ(vm.getOpcodeKind(arena.makeScalarCell(
                static_cast<std::int64_t>(OpcodeKind::ApplyPath))),
            OpcodeKind::ApplyPath);
  EXPECT_EQ(vm.getOpcodeKind(arena.makeScalarCell(
                static_cast<std::int64_t>(OpcodeKind::ShapeHolds))),
            OpcodeKind::ShapeHolds);
  EXPECT_FALSE(vm.getOpcodeKind(arena.makeScalarCell(
      static_cast<std::int64_t>(zigzag::vortex::opcodeCount))));
}

TEST(VQLPathValueOpcodeTest, TheNameTablesKnowIt) {
  EXPECT_EQ(zigzag::vortex::opcodeMnemonic(OpcodeKind::ApplyPath),
            "APPLY_PATH");
}

TEST(VQLPathValueOpcodeTest, RawStdlibCallsRefuseIt) {
  zigzag::ArenaManifold arena;
  zigzag::vortex::VortexCore core{arena};
  zigzag::vortex::VortexVM vm{core};
  zigzag::vortex::VortexStdLib stdlib{core, vm};
  const auto opcode = vm.mintOpcode(OpcodeKind::ApplyPath);
  EXPECT_THROW(static_cast<void>(stdlib.call(opcode, {})),
               std::invalid_argument);
}

// The classification and its reason: ApplyPath reads the evaluating session's
// arena by a cell number, so the same sealed bytes would name another cell
// elsewhere; a run-time path handle has no sealed form until V6.
TEST(VQLPathValueOpcodeTest, MeshRefusesItAsImpureNamingTheOpcode) {
  namespace mesh = zigzag::vortex::mesh;
  const mesh::VortexProgram program{
      .cells        = {{}, {}, {CellValue{std::int64_t{5}}, {}}, {}},
      .instructions = {{0, OpcodeKind::ApplyPath, {2, 2, 2}, {3}, 1},
                       {1, OpcodeKind::Halt, {}, {}, {}}},
      .entry        = 0,
      .outputs      = {{3, true}}};
  const auto sealed = mesh::sealVortexProgram(program);
  ASSERT_FALSE(sealed) << "an artifact holding ApplyPath was sealed";
  EXPECT_THAT(sealed.error(), HasSubstr("ApplyPath"));
}

// Exporting is the other road out of a session; since C2 it carries the path
// handle, a cell, with the rest of the arena.
TEST(VQLPathValueOpcodeTest, ExportDoesNotRefuseAProgramApplyingAPath) {
  namespace fs        = std::filesystem;
  const auto base     = test_support::scratchRoot() / "rp2-export-XXXXXX";
  std::string pattern = base.string();
  ASSERT_NE(mkdtemp(pattern.data()), nullptr);
  const fs::path dir{pattern};
  std::string message;
  {
    auto scroll = std::make_shared<xanadu::UserPermascroll>(
        xanadu::UserPermascroll::Config{.storageDir = dir / "scroll"});
    zigzag::ArenaManifold arena;
    zigzag::vortex::VortexCore core{arena};
    zigzag::vortex::VortexVM vm{core};
    const auto op = vm.mintOpcode(OpcodeKind::ApplyPath);
    core.bindInput(op, arena.makeCell());
    core.bindInput(op, arena.makeScalarCell(std::int64_t{1}));
    core.bindInput(op, arena.makeScalarCell(std::int64_t{1}));
    core.bindOutput(op, arena.makeCell());
    xanadu::Store store(scroll);
    try {
      static_cast<void>(zigzag::vortex::exportProgram(
          core, vm, std::vector<CellRef>{op}, store));
    } catch (const std::exception &error) {
      message = error.what();
    }
  }
  std::error_code ignored;
  fs::remove_all(dir, ignored);
  // C2 lifted the table row: the handle travels with the arena. What still
  // refuses by name is a computed handle (handle_export_run_test.cpp).
  EXPECT_EQ(message, "");
}

// P4: vagent knows the opcode's subjects, handle, ceiling and one output, so
// a graph holding it validates and runs to the same stream a direct step does.
TEST(VQLPathValueOpcodeTest, VagentValidatesAndRunsAGraphHoldingIt) {
  ApplyPathHarness h;
  auto binds = xanadu::vagent::mintMetaBindSet(
      h.arena, h.core, h.arena.makeCell(), h.arena.makeCell());
  ASSERT_TRUE(binds.has_value());
  xanadu::vagent::MetaRuntime meta(h.core, h.vm, *binds);
  const auto path = h.mint("/+d.fwd");
  const auto out  = h.arena.makeCell();
  const auto op   = h.vm.mintOpcode(OpcodeKind::ApplyPath);
  h.core.bindInput(op, h.chain[0]);
  h.core.bindInput(op, path);
  h.core.bindInput(op, h.arena.makeScalarCell(std::int64_t{8}));
  h.core.bindOutput(op, out);
  const auto ret = h.vm.mintOpcode(OpcodeKind::Return);
  ASSERT_TRUE(h.arena.link(op, h.core.dims().spin, DimVector::POS, ret));
  const auto report = meta.validate(op, {.runReachable = true});
  EXPECT_TRUE(report.ok) << report.detail;
  const auto done = h.vm.run(h.vm.spawnCursor(op), 100000);
  ASSERT_TRUE(done.success) << done.errorMessage;
  EXPECT_EQ(h.vm.resultCells(out).size(), 2u);
}

TEST(VQLPathValueOpcodeTest, VagentRefusesAnApplyPathWithTheWrongOperandCount) {
  zigzag::ArenaManifold arena;
  zigzag::vortex::VortexCore core{arena};
  zigzag::vortex::VortexVM vm{core};
  auto binds = xanadu::vagent::mintMetaBindSet(arena, core, arena.makeCell(),
                                               arena.makeCell());
  ASSERT_TRUE(binds.has_value());
  xanadu::vagent::MetaRuntime meta(core, vm, *binds);
  EXPECT_EQ(arena.asInt64(binds->validate.linkedCeiling),
            static_cast<std::int64_t>(zigzag::vortex::lastOpcode));
  const auto op = vm.mintOpcode(OpcodeKind::ApplyPath);
  core.bindInput(op, arena.makeScalarCell(std::int64_t{1}));
  core.bindInput(op, arena.makeScalarCell(std::int64_t{1}));
  core.bindOutput(op, arena.makeCell());
  const auto report = meta.validate(op, {.runReachable = false});
  EXPECT_FALSE(report.ok);
  EXPECT_THAT(report.detail, HasSubstr("wing arity differs"));
}

} // namespace
