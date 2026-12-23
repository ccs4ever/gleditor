/**
 * @file settings_outline_test.cpp
 * @brief Approval 9 of design/projects/limits-as-settings.md: the settings
 * store reads as headed groups. Every group of the registry is in the
 * outline, each with a heading that names it and counts its settings, and
 * every top-level group says what it is for.
 */
#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <memory>
#include <set>
#include <string>
#include <string_view>

#include "common/xanadu/limits.hpp"
#include "common/xanadu/settings_outline.hpp"
#include "common/xanadu/store.hpp"
#include "common/xanadu/system_docs.hpp"

namespace {

using testing::HasSubstr;
using testing::StartsWith;

std::unique_ptr<xanadu::Store> seededSettings() {
  auto owned = std::make_unique<xanadu::Store>();
  owned->setSystem(true);
  xanadu::initializeSystemStore(*owned, xanadu::SystemDocKind::Settings);
  return owned;
}

void collect(const xanadu::SettingsOutlineGroup &group,
             std::set<std::string> &names, std::set<std::string> &paths) {
  paths.insert(group.path);
  for (const auto *entry : group.settings) names.insert(entry->name);
  for (const auto &child : group.children) collect(child, names, paths);
}

TEST(SettingsOutlineTest, EveryRegistryRowIsInsideAHeadedGroupWithItsNotes) {
  const auto store = seededSettings();
  const auto model = xanadu::SystemStoreModel::fromStore(*store);
  ASSERT_TRUE(model.isValid());
  const auto outline = xanadu::settingsOutline(model);
  std::set<std::string> names, paths;
  for (const auto &group : outline) collect(group, names, paths);
  for (const auto &entry : xanadu::limitRegistry()) {
    EXPECT_TRUE(names.contains(std::string{entry.key})) << entry.key;
    const auto dot = entry.key.rfind('.');
    EXPECT_TRUE(paths.contains(std::string{entry.key.substr(0, dot)}))
        << "no group for " << entry.key;
    const auto found = model.find(entry.key);
    ASSERT_TRUE(found) << entry.key;
    EXPECT_THAT(found->notes, StartsWith("Role: ")) << entry.key;
  }
}

TEST(SettingsOutlineTest, AHeadingNamesItsGroupAndCountsWhatItHolds) {
  const auto store   = seededSettings();
  const auto model   = xanadu::SystemStoreModel::fromStore(*store);
  const auto outline = xanadu::settingsOutline(model);
  const auto swarm   = std::ranges::find(outline, "swarm",
                                         &xanadu::SettingsOutlineGroup::path);
  ASSERT_NE(swarm, outline.end());
  EXPECT_THAT(swarm->heading, StartsWith("Group swarm: 15 settings, 5 subgroups"));
  EXPECT_THAT(swarm->heading, HasSubstr("BitTorrent"));
  for (const auto &child : swarm->children) {
    EXPECT_THAT(child.heading, StartsWith("Group " + child.path + ": "));
  }
}

TEST(SettingsOutlineTest, EveryTopLevelGroupOfTheRegistryHasAWrittenPurpose) {
  std::set<std::string_view> tops;
  for (const auto &entry : xanadu::limitRegistry())
    tops.insert(entry.key.substr(0, entry.key.find('.')));
  for (const auto top : tops)
    EXPECT_FALSE(xanadu::purposeOfGroup(top).empty()) << top;
}

} // namespace
