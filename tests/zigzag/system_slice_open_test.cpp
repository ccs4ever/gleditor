/**
 * @file system_slice_open_test.cpp
 * @brief Opening a system store through the session puts its slice in view and
 * never a page (card SYSTEMSLICE).
 */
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

using xanadu::SystemDocKind;
using xanadu::SystemStoreModel;

constexpr SystemDocKind kAll[] = {
    SystemDocKind::Keymap, SystemDocKind::Settings, SystemDocKind::Layout,
    SystemDocKind::UI, SystemDocKind::Pouches};

// -- opening ----------------------------------------------------------------

class TemporaryConfig {
public:
  std::filesystem::path root =
      test_support::scratchRoot() /
      ("xuzz_system_slice_" +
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

/// A system store as an earlier build wrote it: a two-page xanadoc, then the
/// slice.
void writeStoreWithRetiredPage(
    const SystemDocKind kind,
    const std::shared_ptr<xanadu::UserPermascroll> &scroll,
    const bool typedIn) {
  xanadu::Store old(scroll);
  old.setSystem(true);
  auto cur =
      old.makeXanadoc(xanadu::MicroversionId{}, xanadu::systemDocName(kind));
  const std::string page = "Schema and Purpose\n\nSchema:\nx: y\n";
  cur                    = old.insert(cur, 0, page);
  cur = old.insertBreak(cur, static_cast<std::uint32_t>(page.size()));
  cur = old.insert(cur, static_cast<std::uint32_t>(page.size()),
                   "Notes\n\nreserved\n");
  if (typedIn) cur = old.insert(cur, 3, "typed by a user");
  cur = xanadu::initializeSystemStoreGenesis(old, kind, cur);
  cur = xanadu::ensureAllSettings(old, cur, kind);
  old.repointCurrentVersion(cur);
  const auto directory = xanadu::systemDocDirectory(kind);
  std::filesystem::create_directories(directory);
  old.save(directory.string());
}

TEST(SystemSliceTest, AnOldStoreOpensOnItsSliceAndNeverShowsItsRetiredPage) {
  TemporaryConfig config;
  const auto scroll = std::make_shared<xanadu::UserPermascroll>();
  for (const auto kind : kAll) {
    writeStoreWithRetiredPage(kind, scroll, false);
  }
  xanadu::Session session{"", scroll};
  for (const auto kind : kAll) {
    const auto index  = session.systemStoreIndex(kind);
    const auto head   = session.openSystemDoc(kind);
    const auto &store = session.store(index);
    ASSERT_TRUE(store.homeCell().has_value());
    const xanadu::OpenView *view = nullptr;
    for (const auto &candidate : session.views()) {
      if (candidate.storeIndex == index) view = &candidate;
    }
    ASSERT_NE(view, nullptr) << xanadu::systemDocName(kind);
    EXPECT_EQ(view->version, head);
    EXPECT_TRUE(view->selection.birthSelection() != nullptr)
        << "a view of a system store is its slice, never its page";
    EXPECT_EQ(*view->selection.birthSelection(),
              xanadu::XanadocBirthSelection{*store.sliceBirth()});
    EXPECT_EQ(view->pieces.length(), 0U) << xanadu::systemDocName(kind);
  }
}

// The renderer builds a tab for each view the session lists, in order; a view
// registered ahead of its document made every tab index one off, so the tab
// of the store lit while another's slice was shown.
TEST(SystemSliceTest, FindingASystemStoresHeadRegistersNoView) {
  TemporaryConfig config;
  xanadu::Session session{"", std::make_shared<xanadu::UserPermascroll>()};
  const auto before = session.views().size();
  const auto head   = session.systemDocHead(SystemDocKind::Settings);
  EXPECT_EQ(session.views().size(), before);
  EXPECT_EQ(session.openSystemDoc(SystemDocKind::Settings), head);
  EXPECT_EQ(session.views().size(), before + 1);
}

// A new store's home card names the store on its first line; a store that
// already has home text keeps it.
TEST(SystemSliceTest, ANewStoresHomeNamesItAndAnOldOneKeepsItsText) {
  TemporaryConfig config;
  xanadu::Session session{"", std::make_shared<xanadu::UserPermascroll>()};
  auto &store     = session.systemStore(SystemDocKind::Settings);
  const auto text = [&] {
    const auto head     = store.primaryCurrentVersion();
    const auto manifold = store.rebuildManifold(head);
    return manifold.textOf(*manifold.home(), store);
  };
  EXPECT_TRUE(text().starts_with("system://settings\n")) << text();
  const auto kept = text();
  auto head       = store.primaryCurrentVersion();
  head            = store.setCellText(head, *store.rebuildManifold(head).home(),
                                      "Dimensions in use:\nold text");
  xanadu::initializeSystemStoreGenesis(store, SystemDocKind::Settings, head);
  EXPECT_EQ(
      store.rebuildManifold(store.primaryCurrentVersion())
          .textOf(*store.rebuildManifold(store.primaryCurrentVersion()).home(),
                  store),
      "Dimensions in use:\nold text");
  EXPECT_NE(kept, "Dimensions in use:\nold text");
}

TEST(SystemSliceTest, ANewSystemStoreOpensOnItsSliceWithNoPage) {
  TemporaryConfig config;
  xanadu::Session session{"", std::make_shared<xanadu::UserPermascroll>()};
  const auto index  = session.systemStoreIndex(SystemDocKind::Keymap);
  const auto head   = session.openSystemDoc(SystemDocKind::Keymap);
  const auto &store = session.store(index);
  EXPECT_FALSE(store.activeXanadocOnBranch(head).has_value());
  EXPECT_TRUE(store.textOf(head).empty());
  EXPECT_TRUE(
      SystemStoreModel::fromStore(store).find(xanadu::settings::kKeymapQuit));
}

TEST(SystemSliceTest, EditedRetiredPagesAreCountedByTheirStoreKind) {
  TemporaryConfig config;
  const auto scroll = std::make_shared<xanadu::UserPermascroll>();
  writeStoreWithRetiredPage(SystemDocKind::Keymap, scroll, true);
  writeStoreWithRetiredPage(SystemDocKind::UI, scroll, false);
  xanadu::Session session{"", scroll};
  EXPECT_TRUE(xanadu::retiredSystemPageEdited(
      session.systemStore(SystemDocKind::Keymap)));
  EXPECT_FALSE(
      xanadu::retiredSystemPageEdited(session.systemStore(SystemDocKind::UI)));
}

} // namespace
