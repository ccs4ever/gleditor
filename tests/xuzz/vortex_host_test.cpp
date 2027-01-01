/**
 * @file vortex_host_test.cpp
 * @brief Unit tests for VortexHost runtime integration and stdlib modules.
 */
#include <algorithm>
#include <filesystem>
#include <gmock/gmock.h>

#include <gtest/gtest.h>

#include "../support/scratch_dir.hpp"
#include "common/ui/vortex_host.hpp"
#include "common/xanadu/store.hpp"
#include "common/xanadu/system_docs.hpp"
#include "common/xanadu/vortex/result_text.hpp"
#include "common/xanadu/vortex/vortex_worker_pool.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"
#include "common/xanadu/zigzag/manifold.hpp"
#include "common/xanadu/zigzag/zzstructure.hpp"
#include "xuzz/xuzz_stdlib.hpp"

using namespace zigzag;
using namespace zigzag::vortex;
using namespace xanadu;

TEST(VortexHostTest, InitializationAndStdLibRegistration) {
  VortexHost host;

  EXPECT_NE(host.core().home(), noCell);
  EXPECT_TRUE(host.gcCursor());

  const auto modules = host.availableModules();
  EXPECT_THAT(modules, testing::Contains("std:zigzag"));
  EXPECT_THAT(modules, testing::Contains("std:gc"));

  const auto zzSymbols = host.symbolsInModule("std:zigzag");
  EXPECT_THAT(zzSymbols, testing::Contains("step"));
  EXPECT_THAT(zzSymbols, testing::Contains("insert"));
  EXPECT_THAT(zzSymbols, testing::Contains("unlink"));
  EXPECT_THAT(zzSymbols, testing::Contains("link"));
  EXPECT_THAT(zzSymbols, testing::Contains("delete"));
  EXPECT_THAT(zzSymbols, testing::Contains("clone_to_chain"));

  const auto gcSymbols = host.symbolsInModule("std:gc");
  EXPECT_THAT(gcSymbols, testing::Contains("sweep"));
}

// A Prolog goal compiles and runs on the host's own VM. A VM the compiler made
// for itself took the core's one write guard and cleared it when it went, so
// after one goal a stray write could change a compiled opcode.
TEST(VortexHostTest, ALogicGoalLeavesTheHostsOpcodesProtected) {
  using zigzag::vortex::CellValue;
  VortexHost host;
  const CellRef op  = host.vm().mintOpcode(zigzag::vortex::OpcodeKind::Nop);
  const auto refuse = [&] {
    auto fault = zigzag::vortex::WriteFault::None;
    EXPECT_FALSE(host.core().writeValue(op, 0, std::nullopt,
                                        CellValue{std::int64_t{9}}, &fault));
    EXPECT_EQ(fault, zigzag::vortex::WriteFault::OpcodeKind);
  };
  refuse();
  const auto solved = host.solveLogic("member(X, [a, b]).", 5);
  ASSERT_TRUE(solved.has_value());
  EXPECT_EQ(solved->size(), 2U);
  refuse();
  const auto batch = host.solveLogicBatchParallel({"member(X, [a])."}, 5);
  ASSERT_EQ(batch.size(), 1U);
  EXPECT_TRUE(batch[0].has_value());
  refuse();
}

// The keymap's cell actions are the host's module; std:zigzag holds only the
// cell routines.
TEST(VortexHostTest, TheCellActionsAreTheHostsModule) {
  VortexHost host;
  const auto actions = host.symbolsInModule("std:zigzag-actions");
  EXPECT_EQ(actions.size(), 13U);
  EXPECT_THAT(actions, testing::Contains("save_store"));
  EXPECT_THAT(host.symbolsInModule("std:zigzag"),
              testing::UnorderedElementsAre(
                  "step", "insert", "unlink", "link", "delete",
                  "clone_to_chain", "duplicate", "make_cell", "text_of",
                  "set_text", "set_value", "resolve_dim", "promote"));
}

TEST(VortexHostTest, CallRunsALibraryRoutineAndAnswersItsCells) {
  VortexHost host;
  const auto values = [&](const std::string_view action,
                          const std::vector<zigzag::vortex::CellValue> &args) {
    std::vector<std::string> out;
    const auto answer = host.callRoutine(action, args);
    if (!answer) return std::vector{answer.error()};
    for (const zigzag::vortex::CellValue &value : *answer)
      if (const auto *ref = std::get_if<CellReference>(&value))
        out.push_back(
            zigzag::vortex::resultText(host.core().render(ref->cell).value_or(
                zigzag::vortex::CellValue{})));
    return out;
  };
  EXPECT_THAT(
      values("std:list/range", {zigzag::vortex::CellValue{std::int64_t{3}}}),
      testing::ElementsAre("1", "2", "3"));
  // One with an optional argument, given and left out.
  EXPECT_THAT(
      values("sys:array/iota", {zigzag::vortex::CellValue{std::int64_t{3}}}),
      testing::ElementsAre("1"));
  EXPECT_THAT(
      values("sys:array/iota", {zigzag::vortex::CellValue{std::int64_t{-1}}}),
      testing::ElementsAre(testing::HasSubstr("negative")));
  // A failed call leaves nothing behind that a later one trips on.
  EXPECT_THAT(
      values("std:list/range", {zigzag::vortex::CellValue{std::int64_t{2}}}),
      testing::ElementsAre("1", "2"));
  EXPECT_THAT(values("std:math/add", {}),
              testing::ElementsAre(testing::HasSubstr("module context")));
}

TEST(VortexHostTest, GarbageCollectorSweepAndDaemon) {
  VortexHost host;
  auto &arena = host.arena();

  // Create isolated garbage cells
  CellRef junk1 = arena.makeCell("junk1");
  CellRef junk2 = arena.makeCell("junk2");
  static_cast<void>(junk1);
  static_cast<void>(junk2);

  // Immediate sweep
  std::size_t swept = host.triggerGarbageCollection();
  EXPECT_GE(swept, 2U);

  // Daemon scheduler tick
  std::size_t executed = host.stepScheduler(50);
  EXPECT_GT(executed, 0U);
}

TEST(VortexHostTest, ActionDispatching) {
  VortexHost host;
  auto &arena = host.arena();

  ViewAxisBinding axes{
      .x_dimension = "d.1",
      .y_dimension = "d.2",
      .z_dimension = "d.3",
  };

  CellRef focus = arena.makeCell("Focus Node");
  std::optional<CellRef> newFocus;

  // Insert posward along X
  bool handled =
      host.dispatchAction("insert-cell-x-pos", focus, axes, newFocus);
  EXPECT_TRUE(handled);
  ASSERT_TRUE(newFocus);
  EXPECT_NE(*newFocus, focus);

  // Step negative along X back to focus
  std::optional<CellRef> backFocus;
  handled = host.dispatchAction("step-x-neg", *newFocus, axes, backFocus);
  EXPECT_TRUE(handled);
  EXPECT_EQ(backFocus, focus);

  // Delete cell
  handled =
      host.dispatchAction("delete-focus-cell", *newFocus, axes, backFocus);
  EXPECT_TRUE(handled);
}

TEST(VortexHostTest, OpcodeAndSymbolCloning) {
  VortexHost host;
  auto &arena = host.arena();

  CellRef root = arena.makeCell("Root");

  // Clone opcode
  const auto opCell = host.cloneSymbolToChain("#LINK", root);
  ASSERT_TRUE(opCell);
  EXPECT_EQ(arena.textOf(*opCell), "#LINK");
  EXPECT_EQ(host.vm().getOpcodeKind(*opCell), zigzag::vortex::OpcodeKind::Link);
  EXPECT_FALSE(host.cloneSymbolToChain("#NOT_AN_OPCODE", root));

  // Clone stdlib symbol
  const auto symClone = host.cloneSymbolToChain("std:zigzag/step", root);
  ASSERT_TRUE(symClone);
  EXPECT_NE(*symClone, *opCell);
  EXPECT_FALSE(host.cloneSymbolToChain("std:missing/symbol", root));
}

TEST(VortexHostTest, ConfigurationFromStore) {
  Store store;
  store.setSystem(true);
  auto head = initializeSystemStoreGenesis(store, SystemDocKind::Settings);

  SettingSpec budgetSpec;
  budgetSpec.name  = "vortex.scheduler.cycle_budget";
  budgetSpec.notes = "Scheduler cycle budget";
  budgetSpec.schemas.push_back({{"integer"}, {std::int64_t{500}}});
  head = ensureSetting(store, head, budgetSpec);

  SettingSpec gcSpec;
  gcSpec.name  = "vortex.scheduler.gc_interval_frames";
  gcSpec.notes = "GC frame interval";
  gcSpec.schemas.push_back({{"integer"}, {std::int64_t{20}}});
  head = ensureSetting(store, head, gcSpec);

  SettingSpec bundleSpec;
  bundleSpec.name  = "vortex.default_bundle";
  bundleSpec.notes = "Default dimension bundle";
  bundleSpec.schemas.push_back({{"string"}, {std::string{"Scope"}}});
  head = ensureSetting(store, head, bundleSpec);

  store.repointCurrentVersion(head);

  VortexHost host;
  host.loadConfigFromStore(store);

  EXPECT_EQ(host.config().limits.scheduler.cycleBudget, 500U);
  EXPECT_EQ(host.config().limits.scheduler.gcIntervalFrames, 20U);
  EXPECT_EQ(host.config().defaultBundle, "Scope");
}

TEST(VortexHostTest, LogicBudgetFromStoreTripsASolve) {
  Store store;
  store.setSystem(true);
  auto head = initializeSystemStoreGenesis(store, SystemDocKind::Settings);
  SettingSpec spec;
  spec.name  = "vortex.logic.max_cycles";
  spec.notes = "Logic solve cycle budget";
  spec.schemas.push_back({{"integer"}, {std::int64_t{10}}});
  head = ensureSetting(store, head, spec);
  store.repointCurrentVersion(head);

  EXPECT_EQ(VortexHostConfig::fromStore(store).limits.logic.maxCycles, 10U);

  const std::string query =
      "X is 1+2+3+4+5+6+7+8+9+10+11+12+13+14+15+16+17+18.";
  VortexHost roomy;
  ASSERT_TRUE(roomy.solveLogic(query, 1));
  EXPECT_EQ(roomy.solveLogic(query, 1)->size(), 1U);

  VortexHost tight;
  tight.loadConfigFromStore(store);
  EXPECT_EQ(tight.config().limits.logic.maxCycles, 10U);
  // A spent budget is an error that names the budget, not an empty answer.
  const auto sols = tight.solveLogic(query, 1);
  ASSERT_FALSE(sols.has_value());
  EXPECT_NE(sols.error().message.find("cycle budget"), std::string::npos)
      << sols.error().message;

  // A refused goal names itself; a query with no solutions is still a
  // success with an empty answer.
  const auto refused = roomy.solveLogic("writeq(a).", 1);
  ASSERT_FALSE(refused.has_value());
  EXPECT_NE(refused.error().message.find("writeq/1"), std::string::npos)
      << refused.error().message;
  const auto none = roomy.solveLogic("member(x, [a, b]).", 1);
  ASSERT_TRUE(none.has_value());
  EXPECT_TRUE(none->empty());

  // The command bar's :logic path reports the failure instead of "0
  // solutions".
  const auto script = roomy.executeScript(":logic writeq(a).");
  EXPECT_FALSE(script.success);
  EXPECT_NE(script.message.find("writeq/1"), std::string::npos)
      << script.message;

  // The batch keeps the failure of one query beside the answers of the rest.
  const auto batch =
      roomy.solveLogicBatchParallel({"member(E, [a, b]).", "writeq(a)."}, 5);
  ASSERT_EQ(batch.size(), 2U);
  ASSERT_TRUE(batch[0].has_value());
  EXPECT_EQ(batch[0]->size(), 2U);
  ASSERT_FALSE(batch[1].has_value());
  EXPECT_NE(batch[1].error().message.find("writeq/1"), std::string::npos);
}

TEST(VortexHostTest, VQLCompilationAndAttachmentToArena) {
  VortexHost host;
  auto &arena = host.arena();

  CellRef root = arena.makeCell("Target Node");
  auto result  = host.compileAndAttachVQL("##/+d.created%\"Compiled\"", root,
                                          "d.spin", DimVector::POS, false);
  ASSERT_TRUE(result.success) << result.errorMessage;
  ASSERT_TRUE(result.entryOpcode);

  DimRef spinDim      = host.core().dims().spin;
  const auto attached = arena.linked(root, spinDim, DimVector::POS);
  ASSERT_TRUE(attached);
  EXPECT_EQ(*attached, result.entryOpcode);
}

TEST(VortexHostTest, VQLCompilationPromotionToStore) {
  Store store;
  auto parent        = store.sliceGenesis({});
  parent             = store.makeCell(parent, "Persistent Target");
  CellRef targetCell = store.cellRefOf(parent).value();

  auto manifold = store.rebuildManifold(parent);
  VortexHost host(&manifold);

  auto result =
      host.compileAndAttachVQL("##/+d.created%\"Compiled\"", targetCell,
                               "d.spin", DimVector::POS, false);
  ASSERT_TRUE(result.success) << result.errorMessage;
  ASSERT_NE(result.entryOpcode, noCell);

  const auto beforeOps = store.opCount();
  auto promoted        = host.promoteAndAttachToStore(
      *result.entryOpcode, targetCell, "d.spin", DimVector::POS, store, parent);
  ASSERT_TRUE(promoted.has_value());
  EXPECT_FALSE(promoted->cells.empty());
  EXPECT_GT(store.opCount(), beforeOps);

  auto updatedManifold = store.rebuildManifold(promoted->version);
  const auto spinName  = updatedManifold.dimensionNamed("d.spin", store);
  ASSERT_TRUE(spinName.has_value());
  const DimRef spinDim = *spinName;
  const auto linkedToTarget =
      updatedManifold.linked(targetCell, spinDim, DimVector::POS);
  ASSERT_TRUE(linkedToTarget);
  EXPECT_EQ(*linkedToTarget, promoted->cells.front());
}

TEST(VortexHostTest, APromotionThatWritesNothingNamesItsTypedReason) {
  Store store;
  auto parent          = store.sliceGenesis({});
  auto manifold        = store.rebuildManifold(parent);
  const auto opsBefore = store.opCount();
  VortexHost host(&manifold);

  const auto none = host.promoteAndAttachToStore(noCell, noCell, "d.spin",
                                                 DimVector::POS, store, parent);
  ASSERT_FALSE(none.has_value());
  const auto *missing = std::get_if<MissingEntryOpcode>(&none.error());
  ASSERT_NE(missing, nullptr) << toString(none.error());
  EXPECT_FALSE(missing->entry.has_value());

  // A cell the host's arena does not hold is a missing entry too, and says
  // which cell it was given.
  const CellRef elsewhere = zigzag::ephemeralBit | 0x7fffU;
  const auto absent       = host.promoteAndAttachToStore(
      elsewhere, noCell, "d.spin", DimVector::POS, store, parent);
  ASSERT_FALSE(absent.has_value());
  const auto *named = std::get_if<MissingEntryOpcode>(&absent.error());
  ASSERT_NE(named, nullptr);
  EXPECT_EQ(named->entry, std::optional<CellRef>{elsewhere});
  EXPECT_EQ(store.opCount(), opsBefore);
}

TEST(VortexHostTest, VQLQuickNavigationEvaluation) {
  VortexHost host;
  auto &arena = host.arena();

  CellRef root  = arena.makeCell("Start");
  CellRef child = arena.makeCell("Child");
  DimRef d1     = host.core().mintDimension("d.1");
  EXPECT_TRUE(arena.link(root, d1, DimVector::POS, child));

  // Navigate relative to root: "/d.1"
  auto target = host.navigatePath("/d.1", root);
  ASSERT_TRUE(target.has_value());
  EXPECT_EQ(*target, child);

  // Navigation with non-existent path
  auto missing = host.navigatePath("/d.missing", root);
  EXPECT_FALSE(missing.has_value());
}

TEST(VortexHostTest, VQLOneTimeScriptExecution) {
  VortexHost host;
  auto &arena = host.arena();

  CellRef root = arena.makeCell("Origin");
  auto res     = host.executeScript("weave { /d.step%Child }", root);
  EXPECT_TRUE(res.success) << res.message;
  EXPECT_FALSE(res.affectedCells.empty());

  DimRef stepDim   = host.core().dims().step;
  const auto child = arena.linked(root, stepDim, DimVector::POS);
  ASSERT_TRUE(child);
}

TEST(VortexHostTest, VQLMacroRegistrationAndSystemStorePersistence) {
  Store store;
  initializeSystemStore(store, SystemDocKind::Keymap);
  auto parent = store.primaryCurrentVersion();

  VortexHost host;
  // Save a macro to the store
  parent = host.saveMacroToStore("hop-child", "/d.1[0]", "Ctrl+J", store);
  EXPECT_EQ(host.getMacro("hop-child"), "/d.1[0]");

  // A second host can load macros from the store
  VortexHost host2;
  EXPECT_EQ(host2.getMacro("hop-child"), std::nullopt);
  host2.loadMacrosFromStore(store);
  EXPECT_EQ(host2.getMacro("hop-child"), "/d.1[0]");

  // Set up a cell to test macro dispatch
  auto &arena   = host2.arena();
  CellRef root  = arena.makeCell("Root");
  CellRef child = arena.makeCell("Dest");
  DimRef d1     = host2.core().mintDimension("d.1");
  EXPECT_TRUE(arena.link(root, d1, DimVector::POS, child));

  ViewAxisBinding axes{};
  std::optional<CellRef> newFocus;
  bool handled = host2.dispatchAction("hop-child", root, axes, newFocus);
  EXPECT_TRUE(handled);
  EXPECT_EQ(newFocus, child);
}

TEST(VortexHostTest, KeymapActionDispatching) {
  VortexHost host;
  auto &arena  = host.arena();
  CellRef home = host.core().home();
  DimRef d1    = host.core().mintDimension("d.1");
  CellRef c1   = arena.makeCell("C1");
  CellRef c2   = arena.makeCell("C2");
  EXPECT_TRUE(arena.link(c1, d1, DimVector::POS, c2));

  ViewAxisBinding axes{
      .x_dimension = "d.1", .y_dimension = "d.2", .z_dimension = "d.3"};
  std::optional<CellRef> newFocus;

  // UI action: swap-xy
  EXPECT_TRUE(host.dispatchAction("swap-xy", c1, axes, newFocus));
  EXPECT_EQ(axes.x_dimension, "d.2");
  EXPECT_EQ(axes.y_dimension, "d.1");

  // UI action: cycle-dims-forward
  EXPECT_TRUE(host.dispatchAction("cycle-dims-forward", c1, axes, newFocus));
  EXPECT_EQ(axes.x_dimension, "d.1");
  EXPECT_EQ(axes.y_dimension, "d.3");
  EXPECT_EQ(axes.z_dimension, "d.2");

  // UI action: bundle-execution
  EXPECT_TRUE(host.dispatchAction("bundle-execution", c1, axes, newFocus));
  EXPECT_EQ(axes.x_dimension, "d.spin");
  EXPECT_EQ(axes.y_dimension, "d.step");
  EXPECT_EQ(axes.z_dimension, "d.branch");

  // UI action: view
  const std::array<std::string, 3> viewArgs{"d.foo", "d.bar", "d.baz"};
  EXPECT_TRUE(host.dispatchCall("view", viewArgs, axes));
  EXPECT_EQ(axes.x_dimension, "d.foo");
  EXPECT_EQ(axes.y_dimension, "d.bar");
  EXPECT_EQ(axes.z_dimension, "d.baz");

  // Navigation: jump-home
  EXPECT_TRUE(host.dispatchAction("jump-home", c1, axes, newFocus));
  EXPECT_EQ(newFocus, home);

  // Navigation: hop-tail & hop-head
  axes.x_dimension = "d.1";
  EXPECT_TRUE(host.dispatchAction("hop-tail", c1, axes, newFocus));
  EXPECT_EQ(newFocus, c2);
  EXPECT_TRUE(host.dispatchAction("hop-head", c2, axes, newFocus));
  EXPECT_EQ(newFocus, c1);

  // Duplication: duplicate-focus-cell
  EXPECT_TRUE(host.dispatchAction("duplicate-focus-cell", c1, axes, newFocus));
  ASSERT_TRUE(newFocus);
  EXPECT_NE(*newFocus, c1);
  EXPECT_EQ(arena.textOf(*newFocus), "C1");
}

TEST(VortexHostTest, SovereignLibraryPackaging) {
  // std:goal names home. A host over a store maps that reference onto the
  // library's own home; a base-less arena's home has no such mapping and is
  // refused unvouched (module ABI §6.9 step 4).
  xanadu::Store hostStore;
  const auto hostBase = hostStore.rebuildManifold(hostStore.sliceGenesis({}));
  VortexHost host(&hostBase);
  namespace fs = std::filesystem;
  auto tmpDir  = test_support::scratchRoot() / "vortex_host_lib_test";
  fs::create_directories(tmpDir);
  auto stdlibPath = (tmpDir / "stdlib.store").string();
  auto uiPath     = (tmpDir / "ui.store").string();

  EXPECT_TRUE(host.exportStandardLibrary(stdlibPath));
  EXPECT_TRUE(fs::exists(stdlibPath));

  EXPECT_TRUE(host.exportLibrary("std:ui", uiPath));
  EXPECT_TRUE(fs::exists(uiPath));

  // A library file names its dimensions with text in its author's
  // permascroll. Read without it the names are gone, and the importer refuses
  // rather than mapping dimensions it cannot name.
  VortexHost refusing;
  EXPECT_FALSE(refusing.importLibrary(stdlibPath));

  // Saving seals the store's own "current" edition, a handle naming a version
  // of that store. The library is a module and what it reaches, so the
  // importer must not carry that record, and no reference may keep a number it
  // was written with.
  const auto authoredPath = (tmpDir / "authored.store").string();
  xanadu::Store authored;
  const auto exported =
      host.primaryContext().stdlib.exportStandardLibraryToStore(authored);
  ASSERT_TRUE(exported) << exported.error().message;
  authored.save(authoredPath);
  xanadu::Store saved(authored.userPermascrollPtr());
  saved.load(authoredPath);
  // The record is the last thing save wrote, after the version it names.
  const auto savedFold   = saved.rebuildManifold(saved.allVersions().back());
  const auto namesNoCell = [&](const zigzag::CellSlot &cell) {
    const auto named = savedFold.slot(static_cast<CellRef>(cell.valueBits));
    return xanadu::ValueKind::OpHandle ==
               static_cast<xanadu::ValueKind>(cell.valueKind) &&
           !(named && named->birthOp == cell.valueBits);
  };
  ASSERT_TRUE(std::ranges::any_of(savedFold.cells(), namesNoCell))
      << "the saved library must hold the edition record this test is about";

  VortexHost host2;
  EXPECT_TRUE(host2.importLibrary(saved));
  const auto &imported = host2.arena();
  for (const auto &cell : imported.cells()) {
    if (const auto target = imported.handleTarget(cell.birthOp))
      EXPECT_TRUE(imported.contains(*target))
          << "reference " << cell.birthOp << " keeps raw number " << *target;
  }

  fs::remove_all(tmpDir);
}

TEST(VortexHostTest, VPLEngineExecution) {
  VortexHost host;
  auto res = host.executeVPL("1 + 2");
  EXPECT_TRUE(res.success) << res.message;
  EXPECT_THAT(res.message, testing::HasSubstr("3"));

  auto resScriptParen = host.executeScript(") 10 + 20");
  EXPECT_TRUE(resScriptParen.success) << resScriptParen.message;
  EXPECT_THAT(resScriptParen.message, testing::HasSubstr("30"));

  auto resScriptVpl = host.executeScript(":vpl 7 * 6");
  EXPECT_TRUE(resScriptVpl.success) << resScriptVpl.message;
  EXPECT_THAT(resScriptVpl.message, testing::HasSubstr("42"));
}

TEST(VortexHostTest, LogicSolvingAndOmnibarQueries) {
  Store store;
  initializeSystemStore(store, SystemDocKind::Settings);
  auto parent = store.primaryCurrentVersion();
  SettingSpec spec{
      .name    = "fontSize",
      .notes   = "Font size in px",
      .schemas = {{{"integer"}, {std::int64_t{14}}}},
  };
  parent = ensureSetting(store, parent, spec);
  store.repointCurrentVersion(parent);

  VortexHost host;
  host.bindStore(&store);

  auto solutions = host.solveLogic("setting('fontSize', Val)");
  ASSERT_TRUE(solutions.has_value());
  EXPECT_FALSE(solutions->empty());

  auto res = host.executeScript(":logic setting('fontSize', Val)");
  EXPECT_TRUE(res.success) << res.message;
  EXPECT_FALSE(res.affectedCells.empty());

  auto resQ = host.executeScript("?- setting('fontSize', Val)");
  EXPECT_TRUE(resQ.success) << resQ.message;
}

TEST(VortexHostTest, AppActionDelegateAndCanonicalDispatch) {
  VortexHost host;
  auto &arena  = host.arena();
  CellRef root = arena.makeCell("Root");

  ViewAxisBinding axes{
      .x_dimension = "d.1", .y_dimension = "d.2", .z_dimension = "d.3"};
  std::optional<CellRef> newFocus;

  std::string lastInterceptedAction;
  host.setAppActionDelegate(
      [&](std::string_view action, std::optional<CellRef> /*focus*/,
          ViewAxisBinding & /*axes*/, std::optional<CellRef> &focusOut) {
        lastInterceptedAction = std::string(action);
        if (action == "std:xuzz/custom_save") {
          focusOut = root;
          return true;
        }
        return false;
      });

  // Custom action handled by delegate
  EXPECT_TRUE(host.dispatchAction("std:xuzz/custom_save", std::nullopt, axes,
                                  newFocus));
  EXPECT_EQ(newFocus, root);
  EXPECT_EQ(lastInterceptedAction, "std:xuzz/custom_save");

  // Canonical mapping invoked for legacy action to delegate
  host.dispatchAction("save", std::nullopt, axes, newFocus);
  EXPECT_EQ(lastInterceptedAction, "std:xuzz/save");

  // Canonical navigation dispatch
  DimRef d1  = host.core().mintDimension("d.1");
  CellRef c2 = arena.makeCell("C2");
  EXPECT_TRUE(arena.link(root, d1, DimVector::POS, c2));

  EXPECT_FALSE(host.dispatchAction("step-x-pos", std::nullopt, axes, newFocus));
  EXPECT_FALSE(newFocus.has_value());
  EXPECT_TRUE(host.dispatchAction("jump-home", std::nullopt, axes, newFocus));
  EXPECT_TRUE(newFocus.has_value());

  EXPECT_TRUE(host.dispatchAction("std:nav/step_x_pos", root, axes, newFocus));
  EXPECT_EQ(newFocus, c2);

  // Canonical UI bundle cycle
  EXPECT_TRUE(host.dispatchAction("std:ui/bundle_cycle", root, axes, newFocus));
  EXPECT_EQ(axes.x_dimension, "d.spin");
  EXPECT_EQ(axes.y_dimension, "d.step");
  EXPECT_TRUE(host.dispatchAction("std:ui/bundle_cycle", root, axes, newFocus));
  EXPECT_EQ(axes.x_dimension, "d.lexical");
  EXPECT_EQ(axes.y_dimension, "d.dynamic");

  // Fallback to resolution for an installed module's action: std:xuzz is the
  // application's catalog, which xuzz_app installs on its host.
  EXPECT_FALSE(host.dispatchAction("std:xuzz/quit", root, axes, newFocus));
  xuzz::installXuzzModules(host.stdlib());
  EXPECT_TRUE(host.dispatchAction("std:xuzz/quit", root, axes, newFocus));
}

// Stage 1 of design/vortex-multithreading-study.md §3.3: the host can hold
// more than one worker context, each a self-contained
// {ArenaManifold, VortexCore, VortexVM, VortexStdLib} over the same base.
// Still single-threaded here -- we only prove the contexts exist, are
// independent, and that the primary accessors delegate to the primary one.
TEST(VortexHostTest, HoldsMultipleIndependentWorkerContexts) {
  VortexHost host;

  // One context to start: the primary.
  EXPECT_EQ(host.workerContextCount(), 1u);
  EXPECT_EQ(&host.primaryContext().arena, &host.arena());
  EXPECT_EQ(&host.primaryContext().core, &host.core());
  EXPECT_EQ(&host.primaryContext().vm, &host.vm());

  // Make two more. Each overlays the same base and is a distinct object.
  WorkerContext &w1 = host.makeWorkerContext();
  WorkerContext &w2 = host.makeWorkerContext();
  EXPECT_EQ(host.workerContextCount(), 3u);
  EXPECT_NE(&w1.arena, &w2.arena);
  EXPECT_NE(&w1.arena, &host.primaryContext().arena);
  EXPECT_NE(&w1.vm, &w2.vm);

  // Each worker's arena is independent: a cell minted in w1 is not visible as
  // the same ref content in w2's arena. We assert isolation by minting in one
  // and checking the other's cursor set is unaffected.
  const std::size_t primaryCursorsBefore =
      host.primaryContext().vm.activeCursors().size();

  // Build a trivial runnable op in w1 and spawn a cursor there.
  CellRef addOp = w1.vm.mintOpcode(OpcodeKind::Add, "#W1_ADD");
  w1.core.bindInput(addOp,
                    w1.arena.makeScalarCell(static_cast<std::int64_t>(2)));
  w1.core.bindInput(addOp,
                    w1.arena.makeScalarCell(static_cast<std::int64_t>(3)));
  w1.core.bindOutput(addOp, w1.arena.makeCell());
  w1.vm.spawnCursor(addOp, "w1_cursor");

  // w1 gained a cursor; the primary and w2 did not -- the +d.cursors ranks are
  // per-arena, so cursor populations are isolated per worker context.
  EXPECT_GT(w1.vm.activeCursors().size(), 0u);
  EXPECT_EQ(host.primaryContext().vm.activeCursors().size(),
            primaryCursorsBefore);
  EXPECT_EQ(w2.vm.activeCursors().size(), 0u);

  // Stepping w1's scheduler executes its cursor without touching the others.
  const std::size_t executed = w1.vm.stepScheduler();
  EXPECT_GT(executed, 0u);
  EXPECT_EQ(w2.vm.activeCursors().size(), 0u);
}

// Stage 3 of design/vortex-multithreading-study.md §3.3/§3.4: place
// independent cursors on different worker contexts and step them
// CONCURRENTLY on different OS workers. Each context owns its own arena, VM,
// cursorPC_ and choiceStack_, so the runs share no mutable state -- the
// share-nothing property that makes this race-free without a lock. We verify
// (a) each parallel run equals its serial expectation (determinism) and
// (b) running under the engine ThreadSanitizer target
// (`make sanitize/engine-thread/run`) is clean. This test is the stress
// workload that target drives.
TEST(VortexHostTest, ParallelIndependentCursorsAreDeterministic) {
  constexpr std::uint32_t kContexts     = 8;
  constexpr std::int64_t kAddsPerCursor = 200;

  VortexHost host;

  // Build kContexts independent worker contexts, each with one accumulator
  // cursor that adds 1 to its own accumulator kAddsPerCursor times. Each lives
  // entirely in its own context's arena.
  struct Job {
    WorkerContext *ctx{nullptr};
    CellRef cursor{noCell};
    CellRef acc{noCell};
  };
  std::vector<Job> jobs(kContexts);
  for (std::uint32_t i = 0; i < kContexts; ++i) {
    WorkerContext &w = host.makeWorkerContext();
    // #ADD acc 1 -> acc, looped by re-stepping the scheduler.
    CellRef acc   = w.arena.makeScalarCell(static_cast<std::int64_t>(0));
    CellRef one   = w.arena.makeScalarCell(static_cast<std::int64_t>(1));
    CellRef addOp = w.vm.mintOpcode(OpcodeKind::Add, "#ACC_ADD");
    w.core.bindInput(addOp, acc);
    w.core.bindInput(addOp, one);
    w.core.bindOutput(addOp, acc);
    w.vm.spawnCursor(addOp, "acc_cursor");
    jobs[i] = Job{.ctx = &w, .cursor = noCell, .acc = acc};
  }

  // Run all contexts concurrently: each pool index drives one context's
  // scheduler kAddsPerCursor times. No shared mutable state across indices.
  VortexWorkerPool pool{kContexts};
  pool.run(kContexts, [&](std::uint32_t i) {
    for (std::int64_t s = 0; s < kAddsPerCursor; ++s) {
      jobs[i].ctx->vm.stepScheduler();
    }
  });

  // Each accumulator must equal 1: the single #ADD op applies once (0+1) and
  // the cursor then sits at the end of its one-op stream, so the further
  // scheduler steps are no-ops. The point is that every context reaches the
  // SAME value independently of how the 8 concurrent runs interleaved --
  // determinism and isolation, not the magnitude. (The 200 concurrent steps
  // per context are the thread-stress the TSan target checks.)
  for (std::uint32_t i = 0; i < kContexts; ++i) {
    const zigzag::vortex::CellValue got =
        jobs[i].ctx->core.render(jobs[i].acc).value();
    EXPECT_EQ(got, zigzag::vortex::CellValue(static_cast<std::int64_t>(1)))
        << "context " << i << " accumulator wrong";
  }

  // Cross-isolation: every context still has exactly its own one cursor.
  for (std::uint32_t i = 0; i < kContexts; ++i) {
    EXPECT_EQ(jobs[i].ctx->vm.activeCursors().size(), 1u);
  }
}

// Stage 4 of design/vortex-multithreading-study.md §6.3: parallel VQL. A batch
// of independent queries runs one-per-worker-context over the shared frozen
// base; results must be identical and identically ordered to the serial
// baseline for any worker count, and no persistent cross-store link is created
// (each worker owns an ephemeral arena; nothing is promoted). We populate each
// worker context with the same people list and run "##/d.people" per query.
TEST(VortexHostTest, ParallelVQLBatchIsDeterministic) {
  constexpr std::size_t kQueries = 6;

  // prepare(): build an identical d.people list in each worker context's arena
  // so every query sees the same data. The list length varies with the query
  // index so the per-query result is distinct and order-sensitive.
  auto prepare = [](WorkerContext &ctx, std::size_t i) {
    const DimRef dPeople = ctx.core.findOrMintDimension("d.people");
    CellRef prev         = ctx.core.home();
    for (std::size_t k = 0; k <= i; ++k) {
      CellRef person =
          ctx.arena.makeCell("P" + std::to_string(i) + "_" + std::to_string(k));
      zigzag::expectWritten(
          ctx.arena.link(prev, dPeople, zigzag::DimVector::POS, person));
      prev = person;
    }
  };

  const std::vector<std::string> queries(kQueries, "##/d.people");

  // Serial baseline: a single worker (pool of 1 => caller-only).
  std::vector<std::vector<std::string>> baseline;
  {
    VortexHost host;
    // Force serial by configuring a 1-thread pool.
    VortexHostConfig cfg = host.config();
    cfg.workerThreads    = 1;
    host.setConfig(cfg);
    baseline = host.executeVQLBatchParallel(queries, prepare);
  }
  ASSERT_EQ(baseline.size(), kQueries);
  for (std::size_t i = 0; i < kQueries; ++i) {
    EXPECT_EQ(baseline[i].size(), i + 1) << "baseline query " << i;
  }

  for (std::uint32_t threads : {1u, 2u, 4u, 8u}) {
    VortexHost host;
    VortexHostConfig cfg = host.config();
    cfg.workerThreads    = threads;
    host.setConfig(cfg);
    auto got = host.executeVQLBatchParallel(queries, prepare);
    EXPECT_EQ(got, baseline)
        << "parallel VQL batch differs at threads=" << threads;
  }
}

// Stage 5 of design/vortex-multithreading-study.md §6.4 (and
// design/vicon-andor-parallelism.md): opt-in OR-parallel logic search. A batch
// of independent logic queries must yield the SAME solution set and the same
// submission ordering whether the search runs serially (flag off, the default)
// or OR-parallel across worker contexts (flag on), for any worker count. The
// queries exercise OR-backtracking (append splits), unification, and negation.
TEST(VortexHostTest, OrParallelLogicSearchIsDeterministic) {
  const std::vector<std::string> queries = {
      "append(X, Y, [1, 2]).",    // 3 solutions via OR-backtracking
      "member(E, [a, b, c]).",    // 3 solutions
      "append([1], [2], Z).",     // 1 solution
      "member(x, [a, b]).",       // 0 solutions (fails)
      "append(X, Y, [p, q, r]).", // 4 solutions
  };

  // Baseline: flag OFF (default) runs serially on the primary context.
  std::vector<std::expected<std::vector<std::string>, LogicQueryError>>
      baseline;
  {
    VortexHost host;
    ASSERT_FALSE(host.config().orParallelSearch) << "default must be off";
    baseline = host.solveLogicBatchParallel(queries);
  }
  ASSERT_EQ(baseline.size(), queries.size());
  // Sanity: the OR-backtracking queries produced multiple solutions and the
  // failing query produced none -- so the comparison below is meaningful.
  EXPECT_EQ(baseline[0]->size(), 3u) << "append(X,Y,[1,2]) solutions";
  EXPECT_EQ(baseline[1]->size(), 3u) << "member(E,[a,b,c]) solutions";
  EXPECT_EQ(baseline[3]->size(), 0u) << "member(x,[a,b]) must fail";
  EXPECT_EQ(baseline[4]->size(), 4u) << "append(X,Y,[p,q,r]) solutions";

  // Flag ON, across worker counts: must equal the serial baseline exactly,
  // including per-query solution ordering.
  for (std::uint32_t threads : {1u, 2u, 4u, 8u}) {
    VortexHost host;
    VortexHostConfig cfg = host.config();
    cfg.orParallelSearch = true;
    cfg.workerThreads    = threads;
    host.setConfig(cfg);
    auto got = host.solveLogicBatchParallel(queries);
    EXPECT_EQ(got, baseline)
        << "OR-parallel logic search differs at threads=" << threads;
  }
}
