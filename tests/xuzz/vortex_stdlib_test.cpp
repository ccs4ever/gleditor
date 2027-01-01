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

#include "../support/goal_results.hpp"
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

  EXPECT_TRUE(h.abi.has("std:contract"));
  EXPECT_TRUE(h.abi.has("std:pipeline"));
  EXPECT_TRUE(h.abi.has("std:functional"));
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
    const CellRef target = h.core.makeReference(*h.stdlib.goalHaltOp()).value();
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
    EXPECT_EQ(test_support::goalResults(h.core, h.stdlib, entry, out),
              (std::vector<CellValue>{value}));
  }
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
  const auto target = h.core.makeReference(*h.stdlib.goalHaltOp()).value();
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

  EXPECT_EQ(test_support::goalResults(h.core, h.stdlib, init, out),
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

TEST(VortexStdLibTest, AnEmptyStoreIsNoLibrary) {
  TestHarness h;
  const auto empty = h.stdlib.importModuleFromStore(xanadu::Store{});
  ASSERT_FALSE(empty);
  EXPECT_EQ(empty.error().reason, LibraryImportRefusal::Reason::NoModule);

  EXPECT_EQ(h.vm.assembleSequence(std::span<const OpcodeKind>{}), std::nullopt);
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

} // namespace

// The std:zigzag routines take a cell, and a dimension, as a CellReference and
// answer one. A number names the cell that holds it, never the cell whose
// number it equals, and "no cell" is the empty reference's false.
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
  const CellRef c3 = answerRef(inserted)->cell;
  EXPECT_EQ(h.arena.textOf(c3), "new");
  EXPECT_EQ(h.arena.linked(c2, d1, zigzag::DimVector::POS), c3);
  std::ignore = h.abi.call("std:zigzag", "insert",
                           {numberOf(c2), refTo(d1), pos, std::string("x")});
  EXPECT_EQ(h.arena.linked(c2, d1, zigzag::DimVector::POS), c3);
  std::ignore = h.abi.call("std:zigzag", "delete", {numberOf(c1)});
  std::ignore =
      h.abi.call("std:zigzag", "unlink", {numberOf(c1), refTo(d1), pos});
  EXPECT_EQ(h.arena.linked(c1, d1, zigzag::DimVector::POS), c2);

  // The negward side, and back.
  const CellValue neg{static_cast<std::int64_t>(-1)};
  const auto unlinked =
      h.abi.call("std:zigzag", "unlink", {refTo(c2), refTo(d1), neg});
  ASSERT_NE(answerRef(unlinked), nullptr);
  EXPECT_EQ(answerRef(unlinked)->cell, c1);
  EXPECT_FALSE(h.arena.linked(c1, d1, zigzag::DimVector::POS));
  const auto linked =
      h.abi.call("std:zigzag", "link", {refTo(c1), refTo(c2), refTo(d1), pos});
  ASSERT_NE(answerRef(linked), nullptr);
  EXPECT_EQ(answerRef(linked)->cell, c2);
  EXPECT_EQ(h.arena.linked(c2, d1, zigzag::DimVector::NEG), c1);

  // delete takes the cell off every dimension; its neighbours keep theirs.
  const DimRef d2 = h.arena.makeCell("d.other");
  ASSERT_TRUE(h.arena.link(c2, d2, zigzag::DimVector::POS, c1));
  const auto removed = h.abi.call("std:zigzag", "delete", {refTo(c2)});
  ASSERT_NE(answerRef(removed), nullptr);
  EXPECT_EQ(answerRef(removed)->cell, c2);
  for (const DimRef dim : {d1, d2}) {
    EXPECT_FALSE(h.arena.linked(c2, dim, zigzag::DimVector::POS));
    EXPECT_FALSE(h.arena.linked(c2, dim, zigzag::DimVector::NEG));
  }
  EXPECT_FALSE(h.arena.linked(c1, d2, zigzag::DimVector::NEG));
  EXPECT_FALSE(h.arena.linked(c1, d1, zigzag::DimVector::POS));
}

TEST(VortexStdLibTest, DuplicateAndCloneToChainStandOnTheCloneRank) {
  TestHarness h;
  const CellRef original = h.arena.makeCell("Original Content");
  ASSERT_TRUE(h.arena.setValueBits(original, xanadu::ValueKind::Int64, 42));
  const auto clones = h.core.dims().clone;

  const auto made = h.abi.call("std:zigzag", "duplicate", {refTo(original)});
  ASSERT_NE(answerRef(made), nullptr);
  const CellRef copy = answerRef(made)->cell;
  EXPECT_NE(copy, original);
  EXPECT_EQ(h.arena.textOf(copy), "Original Content");
  EXPECT_EQ(h.arena.asInt64(copy), 42);
  EXPECT_EQ(h.arena.linked(original, clones, zigzag::DimVector::POS), copy);

  const CellRef symbol = h.arena.makeCell("symbol");
  const CellRef target = h.arena.makeCell("target");
  const auto clone     = h.abi.call("std:zigzag", "clone_to_chain",
                                    {refTo(symbol), refTo(target)});
  ASSERT_NE(answerRef(clone), nullptr);
  const CellRef cloned = answerRef(clone)->cell;
  EXPECT_EQ(h.arena.linked(symbol, clones, zigzag::DimVector::POS), cloned);
  EXPECT_EQ(h.arena.linked(target, h.core.dims().spin, zigzag::DimVector::POS),
            cloned);
}
