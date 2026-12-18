/**
 * @file vortex_stdlib_test.cpp
 * @brief Unit tests for the Vortex Standard Library in Vortex (Stage 2).
 */
#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <optional>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

#include "../support/vortex_abi_fixture.hpp"
#include "common/ui/vortex_stdlib_ui.hpp"
#include "common/xanadu/store.hpp"
#include "common/xanadu/vortex/vortex_core.hpp"
#include "common/xanadu/vortex/vortex_stdlib.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"
#include "common/xanadu/vortex/vortex_worker_pool.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"
#include "common/xanadu/zigzag/zzstructure.hpp"
#include "xuzz/xuzz_stdlib.hpp"

namespace {

using zigzag::ArenaManifold;
using zigzag::CellRef;
using zigzag::DimRef;
using zigzag::noCell;
using namespace zigzag::vortex;

struct TestHarness {
  test_support::AbiFixture abi;
  ArenaManifold &arena = abi.arena;
  VortexCore &core     = abi.core;
  VortexVM &vm         = abi.vm;
  VortexStdLib &stdlib = abi.stdlib;
};

TEST(VortexStdLibTest, BootstrapAndModuleDiscovery) {
  TestHarness h;
  std::vector<std::string> mods = h.stdlib.modules();
  EXPECT_GE(mods.size(), 7u);

  EXPECT_TRUE(h.abi.has("std:memoize"));
  EXPECT_TRUE(h.abi.has("std:contract"));
  EXPECT_TRUE(h.abi.has("std:pipeline"));
  EXPECT_TRUE(h.abi.has("std:functional"));
  EXPECT_TRUE(h.abi.has("std:collections"));
  EXPECT_TRUE(h.abi.has("std:math"));
  EXPECT_TRUE(h.abi.has("std:string"));

  EXPECT_FALSE(h.abi.has("std:nonexistent"));
}

TEST(VortexStdLibTest, GoalOutputAbsenceIsUnitAndValuesStayPresent) {
  TestHarness h;
  const auto makeProducer = [&h](const CellValue &value) {
    const auto makeValueCell = [&h](const CellValue &v) {
      return std::visit(
          [&h](const auto &scalar) -> CellRef {
            using T = std::decay_t<decltype(scalar)>;
            if constexpr (std::is_same_v<T, std::string>) {
              return h.arena.makeCell(scalar);
            } else if constexpr (std::is_same_v<
                                     T, zigzag::vortex::CellReference>) {
              return *h.core.makeReference(scalar.cell);
            } else if constexpr (std::is_same_v<T, zigzag::vortex::Absent>) {
              throw std::invalid_argument("absent is held by no fresh cell");
            } else {
              return h.arena.makeScalarCell(scalar);
            }
          },
          v);
    };
    OpcodeKind kind;
    std::vector<CellRef> inputs;
    if (const auto *boolean = std::get_if<bool>(&value)) {
      kind = OpcodeKind::Not;
      inputs.push_back(makeValueCell(CellValue{!*boolean}));
    } else if (const auto *integer = std::get_if<std::int64_t>(&value)) {
      kind = OpcodeKind::Sub;
      inputs.push_back(makeValueCell(CellValue{*integer}));
      inputs.push_back(makeValueCell(CellValue{std::int64_t{0}}));
    } else {
      kind = OpcodeKind::Add;
      inputs.push_back(makeValueCell(value));
      inputs.push_back(makeValueCell(CellValue{std::string{}}));
    }
    const CellRef output  = h.arena.makeCell();
    const CellRef produce = h.vm.mintOpcode(kind, "#TEST_PRODUCE");
    const CellRef suspend =
        h.vm.mintOpcode(OpcodeKind::JumpIndirect, "#TEST_SUSPEND");
    const CellRef target = h.core.makeReference(h.stdlib.goalHaltOp()).value();
    for (const auto input : inputs) h.core.bindInput(produce, input);
    h.core.bindOutput(produce, output);
    h.core.bindInput(suspend, target);
    EXPECT_TRUE(h.arena.link(produce, h.core.dims().spin,
                             zigzag::DimVector::POS, suspend));
    return std::pair{produce, output};
  };

  for (const CellValue &value : {CellValue{false}, CellValue{std::int64_t{0}},
                                 CellValue{std::string{}}}) {
    const auto [entry, out] = makeProducer(value);
    EXPECT_EQ(h.stdlib.goalBoundedFirst(entry, out, h.stdlib.goalHaltOp()),
              std::optional<CellValue>{value});
    EXPECT_EQ(h.stdlib.goalResults(entry, out, h.stdlib.goalHaltOp()),
              (std::vector<CellValue>{value}));
  }

  const CellValue unit{true};
  const auto [entry, ignored] = makeProducer(CellValue{std::int64_t{42}});
  (void)ignored;
  EXPECT_EQ(
      h.stdlib.goalBoundedFirst(entry, std::nullopt, h.stdlib.goalHaltOp()),
      std::optional<CellValue>{unit});
  EXPECT_EQ(h.stdlib.goalResults(entry, std::nullopt, h.stdlib.goalHaltOp()),
            (std::vector<CellValue>{unit}));
}

TEST(VortexStdLibTest, GoalHelpersReleasePrivateResumeStateOnClose) {
  TestHarness h;
  const auto one    = h.arena.makeScalarCell(std::int64_t{1});
  const auto zero   = h.arena.makeScalarCell(std::int64_t{0});
  const auto token  = h.arena.makeCell();
  const auto out    = h.arena.makeCell();
  const auto init   = h.vm.mintOpcode(OpcodeKind::ResumeInit);
  const auto read   = h.vm.mintOpcode(OpcodeKind::Add);
  const auto jump   = h.vm.mintOpcode(OpcodeKind::JumpIndirect);
  const auto target = h.core.makeReference(h.stdlib.goalHaltOp()).value();
  ASSERT_TRUE(
      h.arena.link(init, h.core.dims().spin, zigzag::DimVector::POS, read));
  ASSERT_TRUE(
      h.arena.link(read, h.core.dims().spin, zigzag::DimVector::POS, jump));
  h.core.bindInput(init, one);
  h.core.bindOutput(init, token);
  h.core.bindInput(read, token);
  h.core.bindInput(read, zero);
  h.core.bindOutput(read, out);
  h.core.bindInput(jump, target);

  const auto outerAlternative = h.vm.mintOpcode(OpcodeKind::Halt);
  h.vm.pushChoicePoint(std::nullopt, outerAlternative);

  EXPECT_EQ(h.stdlib.goalBoundedFirst(init, out, h.stdlib.goalHaltOp()),
            std::optional<CellValue>{std::int64_t{1}});
  EXPECT_FALSE(h.vm.hasResumeState());
  EXPECT_EQ(h.vm.choiceDepth(), 1U);

  EXPECT_EQ(h.stdlib.goalResults(init, out, h.stdlib.goalHaltOp()),
            (std::vector<CellValue>{std::int64_t{1}}));
  EXPECT_FALSE(h.vm.hasResumeState());
  EXPECT_EQ(h.vm.choiceDepth(), 1U);

  const auto cursor =
      h.stdlib.goalProduce(init, h.stdlib.goalHaltOp(), "goal-close-test");
  ASSERT_TRUE(cursor);
  EXPECT_TRUE(h.vm.hasResumeState(*cursor));
  EXPECT_FALSE(h.stdlib.goalResume(*cursor, h.stdlib.goalFailOp(),
                                   h.stdlib.goalHaltOp()));
  EXPECT_FALSE(h.vm.hasResumeState(*cursor));
  EXPECT_EQ(h.vm.choiceDepth(), 1U);

  h.vm.clearChoicePoints();
}

TEST(VortexStdLibTest, SpatialSymbolResolutionAndInvocation) {
  TestHarness h;
  EXPECT_TRUE(h.abi.has("std:math", "abs"));
  EXPECT_TRUE(h.abi.has("std:math", "min"));
  EXPECT_TRUE(h.abi.has("std:math", "max"));
  EXPECT_TRUE(h.abi.has("std:math", "clamp"));
  EXPECT_TRUE(h.abi.has("std:math", "add"));
  EXPECT_TRUE(h.abi.has("std:math", "mul"));

  // Call std:math/abs
  auto absRes = h.abi.call("std:math", "abs", {static_cast<std::int64_t>(-99)});
  ASSERT_EQ(absRes.size(), 1u);
  EXPECT_EQ(absRes[0], CellValue(static_cast<std::int64_t>(99)));

  // Call std:math/min
  auto minRes = h.abi.call(
      "std:math", "min",
      {static_cast<std::int64_t>(15), static_cast<std::int64_t>(42)});
  ASSERT_EQ(minRes.size(), 1u);
  EXPECT_EQ(minRes[0], CellValue(static_cast<std::int64_t>(15)));

  // Call std:math/max
  auto maxRes = h.abi.call(
      "std:math", "max",
      {static_cast<std::int64_t>(15), static_cast<std::int64_t>(42)});
  ASSERT_EQ(maxRes.size(), 1u);
  EXPECT_EQ(maxRes[0], CellValue(static_cast<std::int64_t>(42)));

  // Call std:math/clamp
  auto clampRes =
      h.abi.call("std:math", "clamp",
                 {static_cast<std::int64_t>(150), static_cast<std::int64_t>(0),
                  static_cast<std::int64_t>(100)});
  ASSERT_EQ(clampRes.size(), 1u);
  EXPECT_EQ(clampRes[0], CellValue(static_cast<std::int64_t>(100)));

  // Call std:math/add
  auto addRes = h.abi.call(
      "std:math", "add",
      {static_cast<std::int64_t>(25), static_cast<std::int64_t>(17)});
  ASSERT_EQ(addRes.size(), 1u);
  EXPECT_EQ(addRes[0], CellValue(static_cast<std::int64_t>(42)));

  // Call std:math/sub
  auto subRes =
      h.abi.call("std:math", "sub",
                 {static_cast<std::int64_t>(50), static_cast<std::int64_t>(8)});
  ASSERT_EQ(subRes.size(), 1u);
  EXPECT_EQ(subRes[0], CellValue(static_cast<std::int64_t>(42)));

  // Call std:math/div
  auto divRes =
      h.abi.call("std:math", "div",
                 {static_cast<std::int64_t>(84), static_cast<std::int64_t>(2)});
  ASSERT_EQ(divRes.size(), 1u);
  EXPECT_EQ(divRes[0], CellValue(static_cast<std::int64_t>(42)));

  // Call std:math/div by zero fails precondition contract -> empty result
  auto divZero =
      h.abi.call("std:math", "div",
                 {static_cast<std::int64_t>(42), static_cast<std::int64_t>(0)});
  EXPECT_TRUE(divZero.empty());

  // Call std:math/mod
  auto modRes =
      h.abi.call("std:math", "mod",
                 {static_cast<std::int64_t>(47), static_cast<std::int64_t>(5)});
  ASSERT_EQ(modRes.size(), 1u);
  EXPECT_EQ(modRes[0], CellValue(static_cast<std::int64_t>(2)));

  // Call std:math/neg
  auto negRes = h.abi.call("std:math", "neg", {static_cast<std::int64_t>(42)});
  ASSERT_EQ(negRes.size(), 1u);
  EXPECT_EQ(negRes[0], CellValue(static_cast<std::int64_t>(-42)));
}

TEST(VortexStdLibTest, StringModuleOperations) {
  TestHarness h;
  EXPECT_TRUE(h.abi.has("std:string", "to_lower"));
  EXPECT_TRUE(h.abi.has("std:string", "to_upper"));
  EXPECT_TRUE(h.abi.has("std:string", "trim"));

  auto upperRes =
      h.abi.call("std:string", "to_upper", {std::string("hello vortex")});
  ASSERT_EQ(upperRes.size(), 1u);
  EXPECT_EQ(upperRes[0], CellValue(std::string("HELLO VORTEX")));

  auto lowerRes =
      h.abi.call("std:string", "to_lower", {std::string("XANADU ZZSTRUCTURE")});
  ASSERT_EQ(lowerRes.size(), 1u);
  EXPECT_EQ(lowerRes[0], CellValue(std::string("xanadu zzstructure")));

  auto trimRes =
      h.abi.call("std:string", "trim", {std::string("   padded text   ")});
  ASSERT_EQ(trimRes.size(), 1u);
  EXPECT_EQ(trimRes[0], CellValue(std::string("padded text")));

  auto cleanRes =
      h.abi.call("std:string", "clean", {std::string("   HeLLo WoRLd   ")});
  ASSERT_EQ(cleanRes.size(), 1u);
  EXPECT_EQ(cleanRes[0], CellValue(std::string("hello world")));

  // Static string helpers
  EXPECT_TRUE(VortexStdLib::strStartsWith("hyperstructure", "hyper"));
  EXPECT_FALSE(VortexStdLib::strStartsWith("hyperstructure", "structure"));
  EXPECT_TRUE(VortexStdLib::strEndsWith("hyperstructure", "structure"));
  EXPECT_FALSE(VortexStdLib::strEndsWith("hyperstructure", "hyper"));

  auto parts = VortexStdLib::strSplit("alpha,beta,gamma", ",");
  ASSERT_EQ(parts.size(), 3u);
  EXPECT_EQ(parts[0], "alpha");
  EXPECT_EQ(parts[1], "beta");
  EXPECT_EQ(parts[2], "gamma");

  EXPECT_EQ(VortexStdLib::strJoin(parts, "::"), "alpha::beta::gamma");
}

TEST(VortexStdLibTest, MathModuleStaticHelpers) {
  EXPECT_EQ(VortexStdLib::mathGcd(48, 18), 6);
  EXPECT_EQ(VortexStdLib::mathLcm(4, 6), 12);
  EXPECT_DOUBLE_EQ(VortexStdLib::mathPow(2.0, 8.0), 256.0);
  EXPECT_DOUBLE_EQ(VortexStdLib::mathSqrt(144.0), 12.0);
}

TEST(VortexStdLibTest, ContractModulePreconditionsAndPostconditions) {
  TestHarness h;
  CellRef inParam   = h.arena.makeScalarCell(static_cast<std::int64_t>(-10));
  CellRef outTarget = h.arena.makeCell();

  // #ADD inParam 5 -> outTarget
  CellRef op   = h.vm.mintOpcode(OpcodeKind::Add, "#ADD");
  CellRef five = h.arena.makeScalarCell(static_cast<std::int64_t>(5));
  h.core.bindInput(op, inParam);
  h.core.bindInput(op, five);
  h.core.bindOutput(op, outTarget);

  // Attach require_positive contract
  CellRef req = h.stdlib.createRequirePositive(inParam);
  h.core.attachPrecondition(op, req);

  CellRef cursor = h.vm.spawnCursor(op, "contract_test");
  auto res       = h.vm.step(cursor);
  EXPECT_FALSE(res.success);
  EXPECT_EQ(res.contractViolation, ContractViolationKind::Precondition);

  // Now satisfy precondition with positive input
  h.core.writeValue(inParam, 0, std::nullopt, static_cast<std::int64_t>(20));
  CellRef cursor2 = h.vm.spawnCursor(op, "contract_pass");
  auto res2       = h.vm.step(cursor2);
  EXPECT_TRUE(res2.success);
  EXPECT_EQ(h.core.render(outTarget), CellValue(static_cast<std::int64_t>(25)));
}

TEST(VortexStdLibTest, PipelineModulePreAndPostprocessing) {
  TestHarness h;
  // inParam with surrounding whitespace
  CellRef inParam   = h.arena.makeCell("   test message   ");
  CellRef outTarget = h.arena.makeCell();

  // Attach #TRIM preprocessor to inParam
  CellRef trimPipe = h.stdlib.createTrimPipeline();
  h.core.attachPipeline(inParam, trimPipe);

  // Attach #TO_UPPER postprocessor to outTarget
  CellRef upperPipe = h.stdlib.createToUpperPipeline();
  h.core.attachPipeline(outTarget, upperPipe);

  // Main opcode: pass-through #ADD inParam ""
  CellRef op    = h.vm.mintOpcode(OpcodeKind::Add, "#MAIN");
  CellRef empty = h.arena.makeCell("");
  h.core.bindInput(op, inParam);
  h.core.bindInput(op, empty);
  h.core.bindOutput(op, outTarget);

  CellRef cursor = h.vm.spawnCursor(op, "pipe_test");
  auto res       = h.vm.step(cursor);
  EXPECT_TRUE(res.success);

  // inParam was trimmed to "test message"
  // outTarget was postprocessed to "TEST MESSAGE"
  EXPECT_EQ(h.core.render(outTarget), CellValue(std::string("TEST MESSAGE")));
}

TEST(VortexStdLibTest, MemoizeModuleTopologicalLifecycle) {
  TestHarness h;
  CellRef op = h.vm.mintOpcode(OpcodeKind::Mul, "#SQUARE");
  CellRef in = h.arena.makeScalarCell(static_cast<std::int64_t>(9));
  h.core.bindInput(op, in);
  h.core.bindInput(op, in);
  CellRef out = h.arena.makeCell();
  h.core.bindOutput(op, out);

  // Setup memoization via stdlib
  std::string_view cacheKey = "std:memo/square";
  const auto pin            = h.stdlib.memoize(op, cacheKey);
  ASSERT_TRUE(pin);
  EXPECT_NE(*pin, noCell);

  // Execute 1: Miss
  CellRef c1 = h.vm.spawnCursor(op, "c1");
  h.vm.step(c1);
  EXPECT_EQ(h.core.render(out), CellValue(static_cast<std::int64_t>(81)));
  EXPECT_EQ(h.stdlib.memoEntryCount(cacheKey), 1u);

  // Execute 2: Hit
  CellRef c2 = h.vm.spawnCursor(op, "c2");
  h.vm.step(c2);
  EXPECT_EQ(h.core.render(out), CellValue(static_cast<std::int64_t>(81)));
  EXPECT_EQ(h.stdlib.memoEntryCount(cacheKey), 1u);

  // Atomic flush
  EXPECT_TRUE(h.stdlib.flushMemo(cacheKey));
  EXPECT_EQ(h.stdlib.memoEntryCount(cacheKey), 0u);

  // Pin remains alive after flush
  EXPECT_TRUE(h.core.findPin(cacheKey).has_value());

  // Retirement
  EXPECT_TRUE(h.stdlib.retireMemo(cacheKey));
  EXPECT_FALSE(h.core.findPin(cacheKey).has_value());
}

TEST(VortexStdLibTest, CollectionsModuleListsAndSequences) {
  TestHarness h;
  std::vector<CellValue> items = {
      static_cast<std::int64_t>(10),
      static_cast<std::int64_t>(20),
      static_cast<std::int64_t>(30),
  };

  CellRef listHead = h.stdlib.createList(items).value();
  EXPECT_EQ(h.stdlib.listLength(listHead), 3u);

  // Push back 40
  h.stdlib.pushBack(listHead, static_cast<std::int64_t>(40));
  EXPECT_EQ(h.stdlib.listLength(listHead), 4u);

  // Push front 5
  CellRef newHead = h.stdlib.pushFront(listHead, static_cast<std::int64_t>(5));
  EXPECT_EQ(h.stdlib.listLength(newHead), 5u);

  // Pop back -> 40
  auto backVal = h.stdlib.popBack(newHead);
  ASSERT_TRUE(backVal.has_value());
  EXPECT_EQ(*backVal, CellValue(static_cast<std::int64_t>(40)));
  EXPECT_EQ(h.stdlib.listLength(newHead), 4u);

  // Pop front -> 5
  const auto restoredHead = h.stdlib.popFront(newHead);
  ASSERT_TRUE(restoredHead);
  EXPECT_EQ(h.stdlib.listLength(*restoredHead), 3u);

  // Convert to vector
  auto vec = h.stdlib.listToVector(*restoredHead);
  ASSERT_EQ(vec.size(), 3u);
  EXPECT_EQ(vec[0], CellValue(static_cast<std::int64_t>(10)));
  EXPECT_EQ(vec[1], CellValue(static_cast<std::int64_t>(20)));
  EXPECT_EQ(vec[2], CellValue(static_cast<std::int64_t>(30)));
}

TEST(VortexStdLibTest, EmptyCollectionsAndInvalidReferencesStayDistinct) {
  TestHarness h;
  const DimRef dim = h.core.dims().step;
  const DimRef out = h.arena.makeCell("d.empty.out");

  // An empty list is the one canonical empty-list cell, which `[]` names too:
  // a cell, and so still distinct from an invalid reference.
  EXPECT_EQ(h.stdlib.createList({}), h.core.emptyListCell());
  EXPECT_EQ(h.stdlib.arrayIota(0), std::nullopt);
  EXPECT_THROW(h.stdlib.arrayIota(0, dim, noCell), std::invalid_argument);
  const auto emptyGrid = h.stdlib.createGrid(0, 3, dim, out);
  EXPECT_FALSE(emptyGrid.head);
  EXPECT_EQ(emptyGrid.rows, 0U);
  EXPECT_EQ(emptyGrid.cols, 3U);

  const CellRef singleton =
      h.stdlib.createList({CellValue{std::int64_t{1}}}).value();
  EXPECT_EQ(h.stdlib.arrayTake(singleton, dim, 0), std::nullopt);
  EXPECT_EQ(h.stdlib.filter(singleton, dim, out,
                            [](const CellValue &) { return false; }),
            std::nullopt);
  EXPECT_THROW(h.stdlib.arrayTake(noCell, dim, 1), std::invalid_argument);
  EXPECT_THROW(h.stdlib.arrayDrop(noCell, dim, 0), std::invalid_argument);

  EXPECT_EQ(h.stdlib.scanPush(noCell), std::nullopt);
  EXPECT_EQ(h.stdlib.zzDuplicate(noCell), std::nullopt);
  EXPECT_EQ(h.stdlib.zzCloneToChain(singleton, noCell), std::nullopt);
  EXPECT_EQ(h.stdlib.hopHead(noCell, dim), std::nullopt);
  const auto empty = h.stdlib.importModuleFromStore(xanadu::Store{});
  ASSERT_FALSE(empty);
  EXPECT_EQ(empty.error().reason, LibraryImportRefusal::Reason::NoModule);

  EXPECT_EQ(h.vm.assembleSequence(std::span<const OpcodeKind>{}), std::nullopt);
}

TEST(VortexStdLibTest, CollectionsModuleAssociativeMaps) {
  TestHarness h;
  CellRef map = h.stdlib.createMap();
  EXPECT_NE(map, noCell);

  h.stdlib.mapSet(map, "name", std::string("Ted Nelson"));
  h.stdlib.mapSet(map, "year", static_cast<std::int64_t>(1960));
  h.stdlib.mapSet(map, "vision", std::string("Xanadu"));

  EXPECT_TRUE(h.stdlib.mapHas(map, "name"));
  EXPECT_TRUE(h.stdlib.mapHas(map, "year"));
  EXPECT_TRUE(h.stdlib.mapHas(map, "vision"));
  EXPECT_FALSE(h.stdlib.mapHas(map, "nonexistent"));

  auto nameVal = h.stdlib.mapGet(map, "name");
  ASSERT_TRUE(nameVal.has_value());
  EXPECT_EQ(*nameVal, CellValue(std::string("Ted Nelson")));

  auto yearVal = h.stdlib.mapGet(map, "year");
  ASSERT_TRUE(yearVal.has_value());
  EXPECT_EQ(*yearVal, CellValue(static_cast<std::int64_t>(1960)));

  auto keys = h.stdlib.mapKeys(map);
  EXPECT_EQ(keys.size(), 3u);

  // Update existing key
  h.stdlib.mapSet(map, "year", static_cast<std::int64_t>(1965));
  auto updatedYear = h.stdlib.mapGet(map, "year");
  ASSERT_TRUE(updatedYear.has_value());
  EXPECT_EQ(*updatedYear, CellValue(static_cast<std::int64_t>(1965)));
}

TEST(VortexStdLibTest, CollectionsModule2DGridsAndSpatialTransposition) {
  TestHarness h;
  DimRef dRow = h.arena.makeCell("d.row");
  DimRef dCol = h.arena.makeCell("d.col");

  // Create 3 rows x 4 cols grid
  const auto gridResult =
      h.stdlib.createGrid(3, 4, dRow, dCol, static_cast<std::int64_t>(0));
  ASSERT_TRUE(gridResult.head);
  EXPECT_EQ(gridResult.rows, 3U);
  EXPECT_EQ(gridResult.cols, 4U);
  CellRef grid = *gridResult.head;

  // Set cell at (1, 2) to 42
  h.stdlib.setGrid(grid, 1, 2, dRow, dCol, static_cast<std::int64_t>(42));
  EXPECT_EQ(h.stdlib.getGrid(grid, 1, 2, dRow, dCol),
            CellValue(static_cast<std::int64_t>(42)));

  // Spatial Transposition: simply swap dRow and dCol dimensions!
  // Cell at (1, 2) in original grid is at (2, 1) in transposed view!
  EXPECT_EQ(h.stdlib.getGrid(grid, 2, 1, dCol, dRow),
            CellValue(static_cast<std::int64_t>(42)));

  h.stdlib.setGrid(grid, 0, 0, dRow, dCol, false);
  EXPECT_EQ(h.stdlib.getGrid(grid, 0, 0, dRow, dCol), CellValue(false));
  EXPECT_EQ(h.stdlib.getGrid(grid, 3, 0, dRow, dCol), std::nullopt);
}

TEST(VortexStdLibTest, FunctionalModuleMapFilterFoldZip) {
  TestHarness h;
  DimRef inDim  = h.core.dims().step;
  DimRef outDim = h.arena.makeCell("d.out");

  std::vector<CellValue> nums = {
      static_cast<std::int64_t>(1), static_cast<std::int64_t>(2),
      static_cast<std::int64_t>(3), static_cast<std::int64_t>(4),
      static_cast<std::int64_t>(5),
  };
  CellRef listHead = h.stdlib.createList(nums, inDim).value();

  // Map: square (x * x)
  CellRef squaredHead = h.stdlib
                            .map(listHead, inDim, outDim,
                                 [](const CellValue &v) -> CellValue {
                                   std::int64_t x = std::get<std::int64_t>(v);
                                   return x * x;
                                 })
                            .value();
  auto squaredVec = h.stdlib.listToVector(squaredHead, outDim);
  ASSERT_EQ(squaredVec.size(), 5u);
  EXPECT_EQ(squaredVec[0], CellValue(static_cast<std::int64_t>(1)));
  EXPECT_EQ(squaredVec[1], CellValue(static_cast<std::int64_t>(4)));
  EXPECT_EQ(squaredVec[2], CellValue(static_cast<std::int64_t>(9)));
  EXPECT_EQ(squaredVec[3], CellValue(static_cast<std::int64_t>(16)));
  EXPECT_EQ(squaredVec[4], CellValue(static_cast<std::int64_t>(25)));

  // Filter: evens only
  DimRef filterDim  = h.arena.makeCell("d.filter");
  CellRef evensHead = h.stdlib
                          .filter(squaredHead, outDim, filterDim,
                                  [](const CellValue &v) -> bool {
                                    return std::get<std::int64_t>(v) % 2 == 0;
                                  })
                          .value();
  auto evensVec = h.stdlib.listToVector(evensHead, filterDim);
  ASSERT_EQ(evensVec.size(), 2u);
  EXPECT_EQ(evensVec[0], CellValue(static_cast<std::int64_t>(4)));
  EXPECT_EQ(evensVec[1], CellValue(static_cast<std::int64_t>(16)));

  // Fold: sum
  CellValue sumVal = h.stdlib.fold(
      evensHead, filterDim, static_cast<std::int64_t>(0),
      [](const CellValue &acc, const CellValue &cur) -> CellValue {
        return std::get<std::int64_t>(acc) + std::get<std::int64_t>(cur);
      });
  EXPECT_EQ(sumVal, CellValue(static_cast<std::int64_t>(20)));

  // Zip
  DimRef zipDim = h.arena.makeCell("d.zip");
  const auto zipped =
      h.stdlib.zip(squaredHead, evensHead, outDim, filterDim, zipDim);
  EXPECT_TRUE(zipped.has_value());
}

TEST(VortexStdLibTest, ArrayModuleOperations) {
  TestHarness h;
  EXPECT_TRUE(h.abi.has("sys:array"));
  EXPECT_TRUE(h.abi.has("sys:array", "iota"));
  EXPECT_TRUE(h.abi.has("sys:array", "shape"));
  EXPECT_TRUE(h.abi.has("sys:array", "take"));
  EXPECT_TRUE(h.abi.has("sys:array", "drop"));
  EXPECT_TRUE(h.abi.has("sys:array", "reverse"));
  EXPECT_TRUE(h.abi.has("sys:array", "tally"));

  DimRef d1 = h.arena.makeCell("d.1");

  // arrayIota: mint 5 cells on d1
  CellRef head5 = h.stdlib.arrayIota(5, d1).value();
  EXPECT_EQ(h.stdlib.arrayTally(head5, d1), 5u);

  auto shape5 = h.stdlib.arrayShape(head5, std::span<const DimRef>{&d1, 1});
  ASSERT_TRUE(shape5);
  ASSERT_EQ(shape5->size(), 1u);
  EXPECT_EQ((*shape5)[0], 5u);

  // arrayTake: first 3 cells
  CellRef take3 = h.stdlib.arrayTake(head5, d1, 3).value();
  EXPECT_EQ(h.stdlib.arrayTally(take3, d1), 3u);

  // arrayDrop: drop 2 cells -> 3 left
  const auto drop2 = h.stdlib.arrayDrop(head5, d1, 2);
  ASSERT_TRUE(drop2);
  EXPECT_EQ(h.stdlib.arrayTally(*drop2, d1), 3u);

  // arrayReverse: reverse 5 cells
  CellRef rev5 = h.stdlib.arrayReverse(head5, d1).value();
  EXPECT_EQ(h.stdlib.arrayTally(rev5, d1), 5u);

  // Check invocation via call()
  auto callIotaRes = h.abi.call(
      "sys:array", "iota",
      {static_cast<std::int64_t>(4), CellValue{CellReference{.cell = d1}}});
  ASSERT_EQ(callIotaRes.size(), 1u);
  ASSERT_TRUE(std::holds_alternative<CellReference>(callIotaRes[0]));
  CellRef callHead = std::get<CellReference>(callIotaRes[0]).cell;
  EXPECT_EQ(h.stdlib.arrayTally(callHead, d1), 4u);

  auto callTallyRes = h.abi.call("sys:array", "tally",
                                 {CellValue{CellReference{.cell = callHead}},
                                  CellValue{CellReference{.cell = d1}}});
  ASSERT_EQ(callTallyRes.size(), 1u);
  EXPECT_EQ(callTallyRes[0], CellValue(static_cast<std::int64_t>(4)));
}

TEST(VortexStdLibTest, ArrayShapeAndTallyDistinguishInvalidOrigins) {
  TestHarness h;
  const DimRef dim = h.arena.makeCell("d.test-array");

  EXPECT_EQ(h.stdlib.arrayShape(noCell, std::span<const DimRef>{&dim, 1}),
            std::nullopt);
  EXPECT_EQ(h.stdlib.arrayTally(noCell, dim), std::nullopt);
  const auto noCellTally =
      h.abi.call("sys:array", "tally",
                 {CellValue{false}, CellValue{CellReference{.cell = dim}}});
  ASSERT_EQ(noCellTally.size(), 1U);
  EXPECT_EQ(noCellTally.front(), CellValue(std::int64_t{0}));
  EXPECT_FALSE(h.abi.invoke(
      "sys:array", "tally",
      {CellValue{CellReference{.cell = static_cast<CellRef>(999999)}},
       CellValue{CellReference{.cell = dim}}}));
  EXPECT_FALSE(h.abi.invoke("sys:array", "tally", {}));

  const CellRef head = h.stdlib.arrayIota(1, dim).value();
  const auto shape =
      h.stdlib.arrayShape(head, std::span<const DimRef>{&dim, 1});
  ASSERT_TRUE(shape);
  ASSERT_EQ(shape->size(), 1u);
  EXPECT_EQ((*shape)[0], 1u);
  EXPECT_EQ(h.stdlib.arrayTally(head, dim), 1u);
}

TEST(VortexStdLibTest, UiModuleActions) {
  TestHarness h;
  // std:ui is the host's module (module ABI §13.4), installed as VortexHost
  // installs it.
  installUiModules(h.stdlib);
  EXPECT_TRUE(h.abi.has("std:ui"));
  EXPECT_TRUE(h.abi.has("std:ui", "view"));
  EXPECT_TRUE(h.abi.has("std:ui", "swap_axes"));
  EXPECT_TRUE(h.abi.has("std:ui", "cycle_dims_forward"));
  EXPECT_TRUE(h.abi.has("std:ui", "cycle_dims_backward"));
  EXPECT_TRUE(h.abi.has("std:ui", "bundle_execution"));

  zigzag::ViewAxisBinding axes{
      .x_dimension = "d.1", .y_dimension = "d.2", .z_dimension = "d.3"};
  h.stdlib.swapAxes(axes);
  EXPECT_EQ(axes.x_dimension, "d.2");
  EXPECT_EQ(axes.y_dimension, "d.1");

  h.stdlib.cycleDims(axes, true);
  EXPECT_EQ(axes.x_dimension, "d.1");
  EXPECT_EQ(axes.y_dimension, "d.3");
  EXPECT_EQ(axes.z_dimension, "d.2");

  h.stdlib.cycleDims(axes, false);
  EXPECT_EQ(axes.x_dimension, "d.2");
  EXPECT_EQ(axes.y_dimension, "d.1");
  EXPECT_EQ(axes.z_dimension, "d.3");

  h.stdlib.setView(axes, "d.spin", "d.step", "d.branch");
  EXPECT_EQ(axes.x_dimension, "d.spin");
  EXPECT_EQ(axes.y_dimension, "d.step");
  EXPECT_EQ(axes.z_dimension, "d.branch");

  h.stdlib.applyBundle(axes, zigzag::DimensionBundle::Execution);
  EXPECT_EQ(axes.x_dimension, "d.spin");
  EXPECT_EQ(axes.y_dimension, "d.step");
  EXPECT_EQ(axes.z_dimension, "d.branch");

  auto viewRes = h.abi.call("std:ui", "view", {"d.x", "d.y", "d.z"});
  EXPECT_FALSE(viewRes.empty());
}

TEST(VortexStdLibTest, NavModuleActions) {
  TestHarness h;
  EXPECT_TRUE(h.abi.has("std:nav"));
  EXPECT_TRUE(h.abi.has("std:nav", "hop_head"));
  EXPECT_TRUE(h.abi.has("std:nav", "hop_tail"));
  EXPECT_TRUE(h.abi.has("std:nav", "jump_home"));

  DimRef d1  = h.arena.makeCell("d.1");
  CellRef c1 = h.arena.makeCell("Node 1");
  CellRef c2 = h.arena.makeCell("Node 2");
  CellRef c3 = h.arena.makeCell("Node 3");
  EXPECT_TRUE(h.arena.link(c1, d1, zigzag::DimVector::POS, c2));
  EXPECT_TRUE(h.arena.link(c2, d1, zigzag::DimVector::POS, c3));

  EXPECT_EQ(h.stdlib.hopHead(c2, d1), std::optional<CellRef>{c1});
  EXPECT_EQ(h.stdlib.hopHead(c3, d1), std::optional<CellRef>{c1});
  EXPECT_EQ(h.stdlib.hopTail(c1, d1), std::optional<CellRef>{c3});
  EXPECT_EQ(h.stdlib.hopTail(c2, d1), std::optional<CellRef>{c3});
  EXPECT_EQ(h.stdlib.jumpHome(), h.core.home());
}

TEST(VortexStdLibTest, ZzDuplicate) {
  TestHarness h;
  CellRef original = h.arena.makeCell("Original Content");
  EXPECT_TRUE(h.arena.setValueBits(original, xanadu::ValueKind::Int64, 42));

  CellRef dup = h.stdlib.zzDuplicate(original).value();
  EXPECT_NE(dup, original);
  EXPECT_EQ(h.arena.textOf(dup), "Original Content");
  EXPECT_EQ(h.arena.asInt64(dup), 42);
  EXPECT_EQ(
      h.arena.linked(original, h.core.dims().clone, zigzag::DimVector::POS),
      dup);
}

TEST(VortexStdLibTest, SovereignStoreLibraryRoundtrip) {
  // Over a store, so std:goal's reference to home maps onto the library's
  // home (module ABI §6.9 step 4).
  xanadu::Store sourceStore;
  const auto sourceBase =
      sourceStore.rebuildManifold(sourceStore.sliceGenesis({}));
  ArenaManifold source(&sourceBase, sourceStore);
  VortexCore sourceCore(source);
  VortexVM sourceVm(sourceCore);
  VortexStdLib sourceLib(sourceCore, sourceVm);
  xanadu::Store store;
  const auto exported = sourceLib.exportStandardLibraryToStore(store);
  ASSERT_TRUE(exported) << exported.error().message;
  EXPECT_GT(store.opCount(), 0u);

  TestHarness h2;
  const auto imported = h2.stdlib.importModuleFromStore(store);
  ASSERT_TRUE(imported.has_value()) << imported.error().message;
  EXPECT_FALSE(imported->empty());
}

// A module's operand slot may name the home of the store its arena stands over.
// That cell is not the destination's, so promote files the destination's own
// home for it (minting one when the destination has none), and an importer
// reads the reference as its own home; any other stored cell the destination
// lacks stays refused.
TEST(VortexStdLibTest, AReferenceToHomeResolvesToTheImportersHome) {
  xanadu::Store sourceStore;
  const auto genesis = sourceStore.sliceGenesis({});
  const auto sourceGenesis =
      sourceStore.makeCell(genesis, std::string_view{"stored"});
  const auto storedOther = sourceStore.cellRefOf(sourceGenesis).value();
  const auto sourceBase  = sourceStore.rebuildManifold(sourceGenesis);
  ArenaManifold source(&sourceBase, sourceStore);
  VortexCore sourceCore(source);
  VortexVM sourceVm(sourceCore);
  ASSERT_TRUE(source.homeCell());
  ASSERT_EQ(sourceCore.home(), *source.homeCell());

  const CellRef module = source.makeCell("std:homeref");
  const CellRef opcode = sourceVm.mintOpcode(OpcodeKind::Link, "#HOMEREF");
  sourceCore.bindInput(opcode, sourceCore.home());
  ASSERT_TRUE(source.link(module, sourceCore.dims().step,
                          zigzag::DimVector::POS, opcode));
  // A module is recognised by the symbols that hang from it.
  const CellRef symbol = source.makeCell("homeref");
  ASSERT_TRUE(source.link(module, sourceCore.dims().symbols,
                          zigzag::DimVector::POS, symbol));

  // A library is written beside a genesis of its own, which files the
  // dimensions its links run along on the library's d.dims rank.
  xanadu::Store library;
  const auto libraryGenesis = library.sliceGenesis({});
  const auto handles        = referenceHandles(source);
  const auto promoted       = zigzag::promote(
      library, libraryGenesis, source, module,
      zigzag::PromotionBudget{.maxOps = 1000, .relocatedHandles = handles});
  ASSERT_TRUE(promoted);
  library.repointCurrentVersion(promoted->version);
  ASSERT_TRUE(library.homeCell()) << "the library files a home of its own";

  xanadu::Store importerStore;
  // Text typed first moves this store's home to a different cell number.
  const auto typed           = importerStore.insert({}, 0, "padding");
  const auto importerGenesis = importerStore.sliceGenesis(typed);
  const auto importerBase    = importerStore.rebuildManifold(importerGenesis);
  ArenaManifold importer(&importerBase, importerStore);
  VortexCore importerCore(importer);
  VortexVM importerVm(importerCore);
  VortexStdLib importerLib(importerCore, importerVm);
  ASSERT_NE(importerCore.home(), sourceCore.home())
      << "the two stores must not share a home by accident";
  const auto imported = importerLib.importModuleFromStore(library);
  ASSERT_TRUE(imported);
  ASSERT_EQ(imported->size(), 1U);

  std::vector<CellRef> named;
  for (const auto &edge : importer.dimensionsOf(imported->front()))
    if (edge.pos != noCell) {
      for (const auto &inner : importer.dimensionsOf(edge.pos))
        for (const CellRef slot : {inner.pos, inner.neg})
          if (slot != noCell && importer.handleTarget(slot))
            named.push_back(*importer.handleTarget(slot));
    }
  EXPECT_THAT(named, testing::Contains(importerCore.home()));
  EXPECT_THAT(named, testing::Not(testing::Contains(sourceCore.home())));

  // Any other stored cell the destination lacks is still refused.
  const CellRef lonelyModule = source.makeCell("std:lonely");
  const CellRef lonely       = sourceVm.mintOpcode(OpcodeKind::Link, "#OTHER");
  sourceCore.bindInput(lonely, storedOther);
  ASSERT_TRUE(source.link(lonelyModule, sourceCore.dims().step,
                          zigzag::DimVector::POS, lonely));
  xanadu::Store elsewhere;
  const auto slots   = referenceHandles(source);
  const auto refused = zigzag::promote(
      elsewhere, {}, source, lonelyModule,
      zigzag::PromotionBudget{.maxOps = 1000, .relocatedHandles = slots});
  ASSERT_FALSE(refused);
  EXPECT_EQ(refused.error().reason,
            zigzag::PromoteReason::TargetNotInDestination);
  EXPECT_EQ(refused.error().target, storedOther);
}

// A reference in a library that names an operation which is not a cell of the
// module -- here the store's own last SetLink -- has no counterpart to aim at,
// so the import refuses it by name and mints nothing, rather than keeping the
// number it was written with.
TEST(VortexStdLibTest, AReferenceOutsideTheModuleIsRefusedByName) {
  xanadu::Store library;
  auto version       = library.sliceGenesis({});
  version            = library.makeCell(version, std::string_view{"std:stray"});
  const auto module  = library.cellRefOf(version).value();
  const auto minted  = library.makeDimension(version, "d.stray");
  version            = library.setLink(minted.version, module, minted.dim,
                                       zigzag::DimVector::POS, module);
  const auto strayOp = static_cast<std::uint32_t>(library.opCount() - 1);
  version            = library.makeOpHandle(version, strayOp);
  const auto handle  = library.cellRefOf(version).value();
  version = library.setLink(version, module, minted.dim, zigzag::DimVector::NEG,
                            handle);
  library.repointCurrentVersion(version);

  TestHarness importer;
  const auto before  = importer.arena.cellCount();
  const auto refused = importer.stdlib.importModuleFromStore(library);
  ASSERT_FALSE(refused);
  EXPECT_EQ(refused.error().reason,
            LibraryImportRefusal::Reason::UnmappedReference);
  EXPECT_EQ(refused.error().target, std::optional<CellRef>{strayOp});
  EXPECT_THAT(refused.error().message,
              testing::HasSubstr(std::to_string(strayOp)));
  EXPECT_EQ(importer.arena.cellCount(), before) << "a refusal mints nothing";
}

TEST(VortexStdLibTest, XuzzModuleRegistrationAndActions) {
  TestHarness h;
  // std:xuzz is the application's module, installed as xuzz_app installs it
  // on its host (module ABI §13.4).
  installUiModules(h.stdlib);
  xuzz::installXuzzModules(h.stdlib);
  EXPECT_TRUE(h.abi.has("std:xuzz"));
  EXPECT_TRUE(h.abi.has("std:xuzz", "quit"));
  EXPECT_TRUE(h.abi.has("std:xuzz", "save"));
  EXPECT_TRUE(h.abi.has("std:xuzz", "close"));
  EXPECT_TRUE(h.abi.has("std:xuzz", "next_doc"));
  EXPECT_TRUE(h.abi.has("std:xuzz", "prev_doc"));
  EXPECT_TRUE(h.abi.has("std:xuzz", "open_doc"));
  EXPECT_TRUE(h.abi.has("std:xuzz", "close_doc"));
  EXPECT_TRUE(h.abi.has("std:xuzz", "transclude"));
  EXPECT_TRUE(h.abi.has("std:xuzz", "xanalink"));
  EXPECT_TRUE(h.abi.has("std:xuzz", "cancel_link"));
  EXPECT_TRUE(h.abi.has("std:xuzz", "beams"));
  EXPECT_TRUE(h.abi.has("std:xuzz", "sworph"));
  EXPECT_TRUE(h.abi.has("std:xuzz", "publish"));
  EXPECT_TRUE(h.abi.has("std:xuzz", "history"));
  EXPECT_TRUE(h.abi.has("std:xuzz", "delete"));
  EXPECT_TRUE(h.abi.has("std:xuzz", "page_break"));
  EXPECT_TRUE(h.abi.has("std:xuzz", "hypertime_map"));
  EXPECT_TRUE(h.abi.has("std:xuzz", "radial_menu"));
  EXPECT_TRUE(h.abi.has("std:zigzag", "duplicate"));
  EXPECT_TRUE(h.abi.has("std:ui", "bundle_execution"));

  // Invoking std:xuzz/quit executes opcode successfully
  auto quitRes = h.abi.call("std:xuzz", "quit", {});
  ASSERT_EQ(quitRes.size(), 1u);
  EXPECT_FALSE(quitRes.empty());

  // Invoking std:xuzz/save executes opcode successfully
  auto saveRes = h.abi.call("std:xuzz", "save", {});
  ASSERT_EQ(saveRes.size(), 1u);
  EXPECT_FALSE(saveRes.empty());
}

// Stage 2 of design/vortex-multithreading-study.md §6.2: data-parallel
// map/filter/fold must be bit-identical to the serial result across any worker
// count, and fold must fix a left-to-right chunk-index combine order so a
// non-commutative combiner matches the serial left fold. We attach pools of
// 1, 2, 4, 8 with a threshold of 1 (so parallelism actually engages on a small
// list) and assert every result equals the serial baseline.
TEST(VortexStdLibTest, DataParallelMapFilterFoldIsDeterministic) {
  // Build the serial baseline with no pool attached.
  auto buildList = [](TestHarness &h, DimRef dim) {
    std::vector<CellValue> nums;
    for (int i = 1; i <= 50; ++i) {
      nums.push_back(static_cast<std::int64_t>(i));
    }
    return h.stdlib.createList(nums, dim).value();
  };

  auto squareFn = [](const CellValue &v) -> CellValue {
    const std::int64_t x = std::get<std::int64_t>(v);
    return x * x;
  };
  auto evenPred = [](const CellValue &v) -> bool {
    return std::get<std::int64_t>(v) % 2 == 0;
  };
  // A deliberately NON-COMMUTATIVE combiner: ordered string concatenation.
  // "a"+"b" != "b"+"a", so a wrong combine order would be caught.
  auto concatFn = [](const CellValue &acc, const CellValue &cur) -> CellValue {
    return std::get<std::string>(acc) +
           std::to_string(std::get<std::int64_t>(cur)) + ",";
  };

  // Serial baseline.
  std::vector<CellValue> baselineMap;
  std::vector<CellValue> baselineFilter;
  CellValue baselineFold;
  {
    TestHarness h;
    const DimRef inDim  = h.arena.makeCell("d.in");
    const DimRef outDim = h.arena.makeCell("d.out");
    const DimRef fltDim = h.arena.makeCell("d.flt");
    CellRef list        = buildList(h, inDim);
    CellRef mapped      = h.stdlib.map(list, inDim, outDim, squareFn).value();
    baselineMap         = h.stdlib.listToVector(mapped, outDim);
    CellRef filtered =
        h.stdlib.filter(mapped, outDim, fltDim, evenPred).value();
    baselineFilter = h.stdlib.listToVector(filtered, fltDim);
    baselineFold =
        h.stdlib.fold(list, inDim, CellValue(std::string("start:")), concatFn);
  }
  ASSERT_EQ(baselineMap.size(), 50u);
  ASSERT_FALSE(baselineFilter.empty());

  for (std::uint32_t threads : {1u, 2u, 4u, 8u}) {
    TestHarness h;
    VortexWorkerPool pool{threads};
    h.stdlib.setWorkerPool(&pool, /*threshold=*/1);

    const DimRef inDim  = h.arena.makeCell("d.in");
    const DimRef outDim = h.arena.makeCell("d.out");
    const DimRef fltDim = h.arena.makeCell("d.flt");
    CellRef list        = buildList(h, inDim);

    CellRef mapped = h.stdlib.map(list, inDim, outDim, squareFn).value();
    auto gotMap    = h.stdlib.listToVector(mapped, outDim);
    EXPECT_EQ(gotMap, baselineMap) << "map differs at threads=" << threads;

    CellRef filtered =
        h.stdlib.filter(mapped, outDim, fltDim, evenPred).value();
    auto gotFilter = h.stdlib.listToVector(filtered, fltDim);
    EXPECT_EQ(gotFilter, baselineFilter)
        << "filter differs at threads=" << threads;

    CellValue gotFold =
        h.stdlib.fold(list, inDim, CellValue(std::string("start:")), concatFn);
    EXPECT_EQ(gotFold, baselineFold)
        << "non-commutative fold differs at threads=" << threads;
  }
}

} // namespace

// G3: the #ARRAY_, #ZZ_ and #NAV_ routines read a cell, and a dimension, as a
// CellReference and answer one. An integer equal to a cell's number names
// nothing, and "no cell" is the empty reference's false, never a number.
namespace {
CellValue refTo(const CellRef cell) {
  return CellValue{CellReference{.cell = cell}};
}
CellValue numberOf(const CellRef cell) {
  return CellValue{static_cast<std::int64_t>(cell)};
}
const CellReference *answerRef(const std::vector<CellValue> &answer) {
  return answer.size() == 1 ? std::get_if<CellReference>(&answer.front())
                            : nullptr;
}
bool isAbsentAnswer(const std::vector<CellValue> &answer) {
  return answer.size() == 1 && answer.front() == absentAnswer();
}
} // namespace

TEST(VortexStdLibTest, NavRoutinesTakeAndAnswerReferences) {
  TestHarness h;
  const DimRef d1  = h.arena.makeCell("d.nav");
  const CellRef c1 = h.arena.makeCell("1");
  const CellRef c2 = h.arena.makeCell("2");
  const CellRef c3 = h.arena.makeCell("3");
  ASSERT_TRUE(h.arena.link(c1, d1, zigzag::DimVector::POS, c2));
  ASSERT_TRUE(h.arena.link(c2, d1, zigzag::DimVector::POS, c3));

  const auto head = h.abi.call("std:nav", "hop_head", {refTo(c3), refTo(d1)});
  ASSERT_NE(answerRef(head), nullptr);
  EXPECT_EQ(answerRef(head)->cell, c1);
  const auto tail = h.abi.call("std:nav", "hop_tail", {refTo(c1), refTo(d1)});
  ASSERT_NE(answerRef(tail), nullptr);
  EXPECT_EQ(answerRef(tail)->cell, c3);
  const auto home = h.abi.call("std:nav", "jump_home", {});
  ASSERT_NE(answerRef(home), nullptr);
  EXPECT_EQ(answerRef(home)->cell, h.core.home());

  // Integers equal to real cell numbers name no cell.
  EXPECT_TRUE(isAbsentAnswer(
      h.abi.call("std:nav", "hop_head", {numberOf(c3), refTo(d1)})));
  EXPECT_TRUE(isAbsentAnswer(
      h.abi.call("std:nav", "hop_head", {refTo(c3), numberOf(d1)})));
  EXPECT_TRUE(isAbsentAnswer(
      h.abi.call("std:nav", "hop_tail", {numberOf(c1), numberOf(d1)})));
}

TEST(VortexStdLibTest, ZzRoutinesTakeAndAnswerReferences) {
  TestHarness h;
  const DimRef d1  = h.arena.makeCell("d.zz");
  const CellRef c1 = h.arena.makeCell("1");
  const CellRef c2 = h.arena.makeCell("2");
  ASSERT_TRUE(h.arena.link(c1, d1, zigzag::DimVector::POS, c2));
  const CellValue pos{static_cast<std::int64_t>(1)};

  const auto step =
      h.abi.call("std:zigzag", "step", {refTo(c1), refTo(d1), pos});
  ASSERT_NE(answerRef(step), nullptr);
  EXPECT_EQ(answerRef(step)->cell, c2);
  // The end of the rank: nothing to step to is the absent answer.
  EXPECT_TRUE(isAbsentAnswer(
      h.abi.call("std:zigzag", "step", {refTo(c2), refTo(d1), pos})));
  // Integers equal to real cell numbers.
  EXPECT_TRUE(isAbsentAnswer(
      h.abi.call("std:zigzag", "step", {numberOf(c1), refTo(d1), pos})));
  EXPECT_TRUE(isAbsentAnswer(
      h.abi.call("std:zigzag", "step", {refTo(c1), numberOf(d1), pos})));

  const auto inserted = h.abi.call(
      "std:zigzag", "insert", {refTo(c2), refTo(d1), pos, std::string("new")});
  ASSERT_NE(answerRef(inserted), nullptr);
  EXPECT_EQ(h.arena.textOf(answerRef(inserted)->cell), "new");
  EXPECT_TRUE(isAbsentAnswer(
      h.abi.call("std:zigzag", "insert",
                 {numberOf(c2), refTo(d1), pos, std::string("x")})));

  const auto dup = h.abi.call("std:zigzag", "duplicate", {refTo(c1)});
  ASSERT_NE(answerRef(dup), nullptr);
  EXPECT_NE(answerRef(dup)->cell, c1);
  EXPECT_TRUE(
      isAbsentAnswer(h.abi.call("std:zigzag", "duplicate", {numberOf(c1)})));
  EXPECT_TRUE(
      isAbsentAnswer(h.abi.call("std:zigzag", "delete", {numberOf(c1)})));
  EXPECT_TRUE(isAbsentAnswer(h.abi.call(
      "std:zigzag", "link", {numberOf(c1), refTo(c2), refTo(d1), pos})));
  EXPECT_TRUE(isAbsentAnswer(
      h.abi.call("std:zigzag", "unlink", {numberOf(c1), refTo(d1), pos})));
  EXPECT_TRUE(isAbsentAnswer(
      h.abi.call("std:zigzag", "clone_to_chain", {numberOf(c1), refTo(c2)})));
}

TEST(VortexStdLibTest, ArrayRoutinesTakeAndAnswerReferences) {
  TestHarness h;
  const DimRef d1 = h.arena.makeCell("d.arr");
  const auto iota = h.abi.call("sys:array", "iota",
                               {static_cast<std::int64_t>(5), refTo(d1)});
  ASSERT_NE(answerRef(iota), nullptr);
  const CellRef head = answerRef(iota)->cell;

  const auto taken =
      h.abi.call("sys:array", "take",
                 {refTo(head), refTo(d1), static_cast<std::int64_t>(2)});
  ASSERT_NE(answerRef(taken), nullptr);
  EXPECT_EQ(h.stdlib.arrayTally(answerRef(taken)->cell, d1), 2u);
  const auto dropped =
      h.abi.call("sys:array", "drop",
                 {refTo(head), refTo(d1), static_cast<std::int64_t>(2)});
  ASSERT_NE(answerRef(dropped), nullptr);
  EXPECT_EQ(h.stdlib.arrayTally(answerRef(dropped)->cell, d1), 3u);
  const auto reversed =
      h.abi.call("sys:array", "reverse", {refTo(head), refTo(d1)});
  ASSERT_NE(answerRef(reversed), nullptr);

  // An integer equal to the origin's cell number is not the origin.
  EXPECT_TRUE(isAbsentAnswer(
      h.abi.call("sys:array", "take",
                 {numberOf(head), refTo(d1), static_cast<std::int64_t>(2)})));
  EXPECT_TRUE(isAbsentAnswer(
      h.abi.call("sys:array", "reverse", {numberOf(head), refTo(d1)})));
  EXPECT_TRUE(isAbsentAnswer(
      h.abi.call("sys:array", "drop",
                 {refTo(head), numberOf(d1), static_cast<std::int64_t>(1)})));
  // The empty array is the absent answer, and its tally is zero.
  EXPECT_TRUE(isAbsentAnswer(h.abi.call(
      "sys:array", "iota", {static_cast<std::int64_t>(0), refTo(d1)})));
  EXPECT_FALSE(h.abi.invoke("sys:array", "tally", {numberOf(head), refTo(d1)}));
  EXPECT_FALSE(h.abi.invoke("sys:array", "tally", {refTo(head), numberOf(d1)}));
}
