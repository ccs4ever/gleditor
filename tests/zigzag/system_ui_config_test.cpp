#include <gtest/gtest.h>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>

#include "../support/scratch_dir.hpp"
#include "common/ui/xanadoc/session.hpp"
#include "common/xanadu/system_docs.hpp"

namespace {
class TemporaryConfig {
public:
  std::filesystem::path root =
      test_support::scratchRoot() /
      ("xuzz_ui_upgrade_" +
       std::to_string(
           std::chrono::steady_clock::now().time_since_epoch().count()));
  TemporaryConfig() {
    if (const auto *value = std::getenv("XDG_CONFIG_HOME")) previous = value;
    std::filesystem::create_directories(root);
    setenv("XDG_CONFIG_HOME", root.c_str(), 1);
  }
  ~TemporaryConfig() {
    if (previous)
      setenv("XDG_CONFIG_HOME", previous->c_str(), 1);
    else
      unsetenv("XDG_CONFIG_HOME");
    std::error_code error;
    std::filesystem::remove_all(root, error);
  }

private:
  std::optional<std::string> previous;
};

TEST(SystemUiConfigTest,
     ExistingNativeStoreAddsTypographyWithoutChangingNotesOrValues) {
  TemporaryConfig config;
  const auto scroll = std::make_shared<xanadu::UserPermascroll>();
  xanadu::Store existing(scroll);
  existing.setSystem(true);
  xanadu::initializeSystemStoreGenesis(existing, xanadu::SystemDocKind::UI);
  const std::string notes = "My custom UI notes must survive an upgrade.\n";
  existing.repointCurrentVersion(
      existing.insert(existing.primaryCurrentVersion(), 0, notes));
  const auto specs = xanadu::defaultSettingSpecs(xanadu::SystemDocKind::UI);
  for (const auto &spec : specs) {
    if (spec.name == xanadu::settings::kLinkPanelFont) {
      existing.repointCurrentVersion(xanadu::ensureSetting(
          existing, existing.primaryCurrentVersion(), spec));
      break;
    }
  }
  existing.repointCurrentVersion(xanadu::setSetting(
      existing, existing.primaryCurrentVersion(),
      xanadu::settings::kLinkPanelFont, std::string{"Serif 17"}));
  const auto directory = xanadu::systemDocDirectory(xanadu::SystemDocKind::UI);
  std::filesystem::create_directories(directory);
  existing.save(directory.string());
  const auto originalCount = existing.opCount();
  std::size_t upgradedCount{};
  {
    xanadu::Session session{"", scroll};
    auto &store = session.systemStore(xanadu::SystemDocKind::UI);
    EXPECT_EQ(store.textOf(store.primaryCurrentVersion()), notes);
    EXPECT_EQ(xanadu::UIConfig::fromStore(store).linkPanel.font, "Serif 17");
    const auto model = xanadu::SystemStoreModel::fromStore(store);
    EXPECT_TRUE(model.find(xanadu::settings::kUiScale).has_value());
    EXPECT_TRUE(model
                    .find(xanadu::settings::uiFontPointsKey(
                        gleditor::ui::FontRole::Caption))
                    .has_value());
    upgradedCount = store.opCount();
    EXPECT_GT(upgradedCount, originalCount);
    EXPECT_EQ(session.systemStore(xanadu::SystemDocKind::UI).opCount(),
              upgradedCount);
  }
  {
    xanadu::Session reopened{"", scroll};
    auto &store = reopened.systemStore(xanadu::SystemDocKind::UI);
    EXPECT_EQ(store.opCount(), upgradedCount);
    EXPECT_EQ(store.textOf(store.primaryCurrentVersion()), notes);
    EXPECT_EQ(xanadu::UIConfig::fromStore(store).linkPanel.font, "Serif 17");
  }
}
TEST(SystemUiConfigTest, UnresolvedPermascrollLeavesExistingStoreUntouched) {
  TemporaryConfig config;
  const auto original = std::make_shared<xanadu::UserPermascroll>();
  xanadu::Store existing(original);
  xanadu::initializeSystemStore(existing, xanadu::SystemDocKind::UI);
  const auto directory = xanadu::systemDocDirectory(xanadu::SystemDocKind::UI);
  std::filesystem::create_directories(directory);
  existing.save(directory.string());
  const auto count = existing.opCount();
  const auto head  = existing.primaryCurrentVersion();
  const auto other = std::make_shared<xanadu::UserPermascroll>();
  {
    xanadu::Session session{"", other};
    auto &loaded = session.systemStore(xanadu::SystemDocKind::UI);
    EXPECT_EQ(loaded.opCount(), count);
    EXPECT_EQ(other->bytes().size(), 0U);
    EXPECT_EQ(xanadu::UIConfig::fromStore(loaded).uiTheme,
              xanadu::UIConfig{}.uiTheme);
  }
  xanadu::Store preserved(original);
  preserved.load(directory.string());
  EXPECT_EQ(preserved.opCount(), count);
  EXPECT_EQ(preserved.textOf(head), existing.textOf(head));
}

// A system store written before schemas carried integer bounds has no d.min
// or d.max. Refused by name for every kind, moved aside whole (the user's
// edits are kept, not deleted), and a default one is written in its place.
TEST(SystemSchemaRangeShapeTest,
     AnOldSettingsStoreIsMovedAsideAndDefaultsBack) {
  TemporaryConfig config;
  const auto scroll = std::make_shared<xanadu::UserPermascroll>();
  const auto directory =
      xanadu::systemDocDirectory(xanadu::SystemDocKind::Settings);
  {
    xanadu::Store old(scroll);
    old.setSystem(true);
    auto version = old.sliceGenesis({});
    for (const auto name :
         {xanadu::kDimVars, xanadu::kDimValues, xanadu::kDimGroups,
          xanadu::kDimSubgroups, xanadu::kDimClone, xanadu::kDimNotes,
          xanadu::kDimSchemas, xanadu::kDimAlternates, xanadu::kDimDefault,
          xanadu::kDimArgs}) {
      version = old.makeDimension(version, name).version;
    }
    old.repointCurrentVersion(version);
    std::filesystem::create_directories(directory);
    old.save(directory.string());
  }
  xanadu::Session session{"", scroll};
  auto &store = session.systemStore(xanadu::SystemDocKind::Settings);
  EXPECT_NO_THROW(xanadu::requireSchemaRangeShape(store));
  auto aside = directory;
  aside += ".unreadable";
  EXPECT_TRUE(std::filesystem::exists(aside / "ops.nodes"));
  const auto model = xanadu::SystemStoreModel::fromStore(store);
  const auto entry = model.find("vortex.frame.max_depth");
  ASSERT_TRUE(entry) << "the default settings are back";
  EXPECT_TRUE(entry->schema.alternatives.front().bounds.front().min);
}

// A keymap written before call arguments were cells has no d.args. It is
// refused by name, moved aside whole (the user's bindings are kept, not
// deleted), and a default one is written in its place.
TEST(SystemKeymapShapeTest, AnOldKeymapIsMovedAsideAndADefaultIsWritten) {
  TemporaryConfig config;
  const auto scroll = std::make_shared<xanadu::UserPermascroll>();
  const auto directory =
      xanadu::systemDocDirectory(xanadu::SystemDocKind::Keymap);
  {
    xanadu::Store old(scroll);
    old.setSystem(true);
    auto version = old.sliceGenesis({});
    for (const auto name :
         {xanadu::kDimVars, xanadu::kDimValues, xanadu::kDimGroups,
          xanadu::kDimSubgroups, xanadu::kDimClone}) {
      version = old.makeDimension(version, name).version;
    }
    old.repointCurrentVersion(version);
    std::filesystem::create_directories(directory);
    old.save(directory.string());
  }
  xanadu::Session session{"", scroll};
  auto &store = session.systemStore(xanadu::SystemDocKind::Keymap);
  EXPECT_NO_THROW(xanadu::requireKeymapShape(store));
  auto aside = directory;
  aside += ".unreadable";
  EXPECT_TRUE(std::filesystem::exists(aside / "ops.nodes"));
  const auto keymap = xanadu::KeymapConfig::fromStore(store);
  EXPECT_FALSE(keymap.bindings.empty()) << "the default keymap is back";
}

// Every shipped binding is still a binding after the shape change: the
// defaults carry no arguments and no macros, so reading them back through the
// group-aware loader yields the same action-to-chord pairs they were written
// from.
TEST(SystemKeymapShapeTest, EveryDefaultBindingStillReadsBack) {
  xanadu::Store store;
  xanadu::initializeSystemStore(store, xanadu::SystemDocKind::Keymap);
  store.repointCurrentVersion(xanadu::ensureAllSettings(
      store, store.primaryCurrentVersion(), xanadu::SystemDocKind::Keymap));
  const auto keymap = xanadu::KeymapConfig::fromStore(store);
  for (const auto &spec :
       xanadu::defaultSettingSpecs(xanadu::SystemDocKind::Keymap)) {
    if (spec.name == xanadu::settings::kModalGlobalCommands) continue;
    const auto bound = keymap.bindingFor(spec.name);
    ASSERT_TRUE(bound.has_value()) << spec.name;
    EXPECT_EQ(*bound,
              std::get<std::string>(spec.schemas.front().defaultValues.front()))
        << spec.name;
  }
  EXPECT_TRUE(keymap.arguments.empty());
}
} // namespace
