/**
 * @file cell_text_h5_test.cpp
 * @brief Card H5: host action arguments, macro membership, module cells and
 *        mount keys are cells and keys, not strings that are split.
 */
#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <array>
#include <string>
#include <vector>

#include "common/xanadu/store.hpp"
#include "common/xanadu/system_docs.hpp"
#include "common/xanadu/vortex/module_loader.hpp"
#include "common/xanadu/vortex/vortex_host.hpp"
#include "common/xanadu/vortex/vortex_stdlib.hpp"
#include "common/xanadu/vql/compiler.hpp"
#include "common/xanadu/vql/vql_engine.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"

using namespace zigzag;
using namespace zigzag::vortex;

namespace {

// -- host action arguments ---------------------------------------------------

TEST(CellTextH5Test, AViewActionTakesItsAxesAsSeparateArguments) {
  VortexHost host;
  ViewAxisBinding axes{};
  const std::array<std::string, 3> args{"d.a b", "d.y", "d.z"};
  EXPECT_TRUE(host.dispatchCall("std:ui/view", args, axes));
  // A name with a space in it is one name: nothing is split out of a string.
  EXPECT_EQ(axes.x_dimension, "d.a b");
  EXPECT_EQ(axes.y_dimension, "d.y");
  EXPECT_EQ(axes.z_dimension, "d.z");
}

TEST(CellTextH5Test, TheSpacedViewStringIsNoLongerAnAction) {
  VortexHost host;
  const auto home = host.core().home();
  ViewAxisBinding axes{.x_dimension = "d.keep"};
  std::optional<CellRef> focus;
  EXPECT_FALSE(
      host.dispatchAction("view d.foo d.bar d.baz", home, axes, focus));
  EXPECT_FALSE(
      host.dispatchAction("std:ui/view d.foo d.bar d.baz", home, axes, focus));
  EXPECT_EQ(axes.x_dimension, "d.keep");
}

TEST(CellTextH5Test, ACallWithTheWrongArgumentsIsRefusedNotTrimmed) {
  VortexHost host;
  ViewAxisBinding axes{.x_dimension = "d.keep"};
  const std::array<std::string, 2> two{"d.a", "d.b"};
  EXPECT_FALSE(host.dispatchCall("view", two, axes));
  EXPECT_FALSE(host.dispatchCall("swap-xy", two, axes));
  EXPECT_EQ(axes.x_dimension, "d.keep");
}

// -- keymap shape: arguments as cells, macros as a group ----------------------

void initKeymap(xanadu::Store &store) {
  store.setSystem(true);
  xanadu::initializeSystemStore(store, xanadu::SystemDocKind::Keymap);
}

TEST(CellTextH5Test, BindingArgumentsRoundTripAsCells) {
  xanadu::Store store;
  initKeymap(store);
  xanadu::SettingSpec spec{
      .name      = "std:ui/view",
      .schemas   = {{.expectedTypes = {"string"},
                     .defaultValues = {std::string{"Ctrl+Alt+V"}}}},
      .groupPath = std::vector<std::string>{},
      .args      = {"d.x one", "d.y", "d.z"}};
  store.repointCurrentVersion(
      xanadu::ensureSetting(store, store.primaryCurrentVersion(), spec));

  const auto keymap = xanadu::KeymapConfig::fromStore(store);
  ASSERT_TRUE(keymap.arguments.contains("std:ui/view"));
  EXPECT_THAT(keymap.arguments.at("std:ui/view"),
              testing::ElementsAre("d.x one", "d.y", "d.z"));
  EXPECT_EQ(keymap.bindingFor("std:ui/view"), "Ctrl+Alt+V");
}

TEST(CellTextH5Test, AMacroIsAMemberOfTheMacroGroupNotAPrefix) {
  xanadu::Store store;
  initKeymap(store);
  VortexHost host;
  // A macro whose name holds the old separator, and a binding whose name
  // spells the old prefix: only the first is a macro.
  host.saveMacroToStore("a.b", "/d.1[0]", "Ctrl+J", store);
  xanadu::SettingSpec decoy{
      .name      = "macro.decoy",
      .schemas   = {{.expectedTypes = {"string"},
                     .defaultValues = {std::string{"Ctrl+K"}}}},
      .groupPath = std::vector<std::string>{}};
  store.repointCurrentVersion(
      xanadu::ensureSetting(store, store.primaryCurrentVersion(), decoy));

  VortexHost loaded;
  loaded.loadMacrosFromStore(store);
  EXPECT_EQ(loaded.getMacro("a.b"), "/d.1[0]");
  EXPECT_EQ(loaded.getMacro("decoy"), std::nullopt);
  EXPECT_EQ(loaded.getMacro("macro.decoy"), std::nullopt);
  EXPECT_THAT(loaded.listMacros(), testing::ElementsAre("a.b"));

  const auto keymap = xanadu::KeymapConfig::fromStore(store);
  const auto bound  = [&](const std::string &name) {
    return std::ranges::any_of(keymap.bindings, [&](const auto &binding) {
      return binding.first == name;
    });
  };
  EXPECT_TRUE(bound("a.b")) << "the macro's own key binding";
  EXPECT_TRUE(bound("macro.decoy"));
  EXPECT_FALSE(std::ranges::any_of(keymap.bindings, [](const auto &binding) {
    return binding.second == "/d.1[0]";
  })) << "a macro's query is not a key combination";
}

TEST(CellTextH5Test, AKeymapWithoutArgumentsDimensionIsRefusedByName) {
  xanadu::Store old;
  old.setSystem(true);
  // Genesis writes d.args; an old store is one that never had it, so build the
  // dimensions it did have by hand.
  auto version = old.sliceGenesis({});
  for (const auto name :
       {xanadu::kDimVars, xanadu::kDimValues, xanadu::kDimGroups,
        xanadu::kDimSubgroups, xanadu::kDimClone}) {
    version = old.makeDimension(version, name).version;
  }
  old.repointCurrentVersion(version);
  EXPECT_THROW(xanadu::requireKeymapShape(old), xanadu::KeymapShapeUnreadable);

  xanadu::Store current;
  initKeymap(current);
  EXPECT_NO_THROW(xanadu::requireKeymapShape(current));
}

// -- module cells by shape ----------------------------------------------------

TEST(CellTextH5Test, ALibraryModuleIsRecognisedByItsSymbolsNotItsSpelling) {
  ArenaManifold source;
  VortexCore sourceCore(source);
  const CellRef real   = source.makeCell("mylib");
  const CellRef symbol = source.makeCell("f");
  const CellRef decoy  = source.makeCell("std:decoy");
  ASSERT_TRUE(
      source.link(real, sourceCore.dims().symbols, DimVector::POS, symbol));
  ASSERT_TRUE(source.link(real, sourceCore.dims().step, DimVector::POS, decoy));

  // A library written beside a home of its own, as the program writes one: a
  // store with none would file the first promoted cell as its home.
  xanadu::Store library;
  const auto genesis = library.sliceGenesis({});
  const auto promoted =
      promote(library, genesis, source, real, PromotionBudget{.maxOps = 1000});
  ASSERT_TRUE(promoted);

  ArenaManifold target;
  VortexCore targetCore(target);
  VortexVM vm(targetCore);
  VortexStdLib stdlib(targetCore, vm);
  library.repointCurrentVersion(promoted->version);
  const auto imported = stdlib.importModuleFromStore(library);
  ASSERT_TRUE(imported);
  // The importer publishes nothing; the caller links each module it returns.
  EXPECT_THAT(stdlib.modules(), testing::Not(testing::Contains("mylib")));
  for (const CellRef module : *imported)
    ASSERT_TRUE(zigzag::vortex::abi::publishModule(targetCore, module));
  EXPECT_THAT(stdlib.modules(), testing::Contains("mylib"));
  EXPECT_THAT(stdlib.modules(), testing::Not(testing::Contains("std:decoy")));
}

// -- mounts keyed once --------------------------------------------------------

TEST(CellTextH5Test, AMountIsFiledUnderOneKeyWhicheverWayItIsSpelled) {
  ArenaManifold arena;
  VortexCore core(arena);
  xanadu::vql::VQLEngine engine(core);
  const auto root = arena.makeCell("root");
  engine.publishMount("friends",
                      {.direction = DimVector::POS, .roots = {root}});
  ASSERT_EQ(engine.compilerMounts().size(), 1U);
  EXPECT_TRUE(
      engine.compilerMounts().contains(xanadu::vql::mountKey("friends")));
  EXPECT_EQ(xanadu::vql::mountKey("friends"),
            xanadu::vql::mountKey("d.friends"));

  engine.publishMount("d.friends",
                      {.direction = DimVector::NEG, .roots = {root}});
  ASSERT_EQ(engine.compilerMounts().size(), 1U) << "the same dimension";
  EXPECT_EQ(engine.compilerMounts().begin()->second.direction, DimVector::NEG);

  engine.publishUnmount("friends");
  EXPECT_TRUE(engine.compilerMounts().empty());
}

} // namespace
