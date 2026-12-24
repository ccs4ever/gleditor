// A slice with no saved view opens along its most structured dimensions, and a
// card is called by the first line of its text (card SLICEVIEW).

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <array>
#include <string>
#include <vector>

#include "common/ui/slice/hud_layout.hpp"
#include "common/ui/slice/zigzag_visualizer.hpp"
#include "common/xanadu/store.hpp"
#include "common/xanadu/system_docs.hpp"
#include "common/xanadu/zigzag/card_label.hpp"
#include "common/xanadu/zigzag/view_axes.hpp"

namespace {

using zigzag::AxisCandidate;
using zigzag::cardLabel;
using zigzag::chooseViewAxes;
using zigzag::ViewAxisBinding;

// -- which axes -----------------------------------------------------------

TEST(ChooseViewAxesTest, TheMostStructuredIsDownAndTheNextAcross) {
  const std::vector<AxisCandidate> found{
      {"d.vars", 400}, {"d.groups", 20}, {"d.more", 5}, {"d.notes", 1}};
  const auto axes = chooseViewAxes(found, ViewAxisBinding{});
  EXPECT_EQ(axes.y_dimension, "d.vars");
  EXPECT_EQ(axes.x_dimension, "d.groups");
  EXPECT_EQ(axes.z_dimension, "d.more");
  // A lone cell is not worth an axis: it would be drawn over home.
  const std::vector<AxisCandidate> lone{
      {"d.vars", 400}, {"d.groups", 20}, {"d.notes", 1}};
  EXPECT_EQ(chooseViewAxes(lone, ViewAxisBinding{}).z_dimension, "d.3");
}

TEST(ChooseViewAxesTest, TheConventionalPairKeepsItsAxesWhicheverIsLonger) {
  const std::vector<AxisCandidate> found{{"d.1", 50}, {"d.2", 3}};
  EXPECT_EQ(chooseViewAxes(found, ViewAxisBinding{}), ViewAxisBinding{});
  const std::vector<AxisCandidate> swapped{{"d.2", 50}, {"d.1", 3}};
  EXPECT_EQ(chooseViewAxes(swapped, ViewAxisBinding{}), ViewAxisBinding{});
}

TEST(ChooseViewAxesTest, AConventionalDimensionStaysOnItsOwnAxis) {
  const ViewAxisBinding base{};
  const auto withX = chooseViewAxes(
      std::vector<AxisCandidate>{{"d.result", 90}, {"d.1", 4}}, base);
  EXPECT_EQ(withX.x_dimension, "d.1");
  EXPECT_EQ(withX.y_dimension, "d.result");
  const auto withY = chooseViewAxes(
      std::vector<AxisCandidate>{{"d.result", 90}, {"d.2", 4}}, base);
  EXPECT_EQ(withY.y_dimension, "d.2");
  EXPECT_EQ(withY.x_dimension, "d.result");
}

TEST(ChooseViewAxesTest, OneDimensionGoesAcrossAndNoneLeavesTheConvention) {
  EXPECT_EQ(chooseViewAxes({}, ViewAxisBinding{}), ViewAxisBinding{});
  const auto one = chooseViewAxes(std::vector<AxisCandidate>{{"d.result", 9}},
                                  ViewAxisBinding{});
  EXPECT_EQ(one.x_dimension, "d.result");
  EXPECT_EQ(one.y_dimension, "d.2");
  // Only dimensions the conventional view shows: nothing moves.
  EXPECT_EQ(chooseViewAxes(std::vector<AxisCandidate>{{"d.2", 9}, {"d.3", 4}},
                           ViewAxisBinding{}),
            ViewAxisBinding{});
}

TEST(ChooseViewAxesTest, TiesAreBrokenByNameNotByCreationOrder) {
  // homeAxisCandidates sorts equal reach by name; the choice follows it.
  const std::vector<AxisCandidate> found{{"d.a", 5}, {"d.b", 5}, {"d.c", 5}};
  const auto axes = chooseViewAxes(found, ViewAxisBinding{});
  EXPECT_EQ(axes.y_dimension, "d.a");
  EXPECT_EQ(axes.x_dimension, "d.b");
  EXPECT_EQ(axes.z_dimension, "d.c");
}

// -- on a real store ------------------------------------------------------

zigzag::ZigzagVisualizer &opened(zigzag::ZigzagVisualizer &viz,
                                 xanadu::Store &store,
                                 const xanadu::SystemDocKind kind) {
  store.setSystem(true);
  xanadu::initializeSystemStore(store, kind);
  viz.bindXanaduStore(store, store.primaryCurrentVersion());
  return viz;
}

TEST(SliceAxesTest, SettingsOpenWithGroupsAcrossAndSettingsDown) {
  xanadu::Store store;
  zigzag::ZigzagVisualizer viz("Sans 12");
  opened(viz, store, xanadu::SystemDocKind::Settings);
  EXPECT_EQ(viz.currentView().x_dimension, "d.groups");
  EXPECT_EQ(viz.currentView().y_dimension, "d.vars");
}

TEST(SliceAxesTest, TheProbeIsBoundedByTheBudgetAndCountsWhatItFinds) {
  xanadu::Store store;
  store.setSystem(true);
  xanadu::initializeSystemStore(store, xanadu::SystemDocKind::Settings);
  const auto manifold = store.rebuildManifold(store.primaryCurrentVersion());
  const auto home     = manifold.home();
  ASSERT_TRUE(home.has_value());
  const auto all = zigzag::homeAxisCandidates(manifold, store, *home, 1U << 20);
  ASSERT_GE(all.size(), 2U);
  EXPECT_EQ(all[0].name, "d.vars");
  EXPECT_EQ(all[1].name, "d.groups");
  EXPECT_GT(all[0].reach, all[1].reach);
  EXPECT_GT(all[0].reach, 100U) << "a long rank is counted whole";
  for (const auto &entry : all) {
    EXPECT_NE(entry.name, "d.dims");
  }
  // The work is the budget per dimension, however long the rank is.
  const auto bounded = zigzag::homeAxisCandidates(manifold, store, *home, 5);
  ASSERT_FALSE(bounded.empty());
  for (const auto &entry : bounded) {
    EXPECT_LE(entry.reach, 5U) << entry.name;
  }
  // Candidates come back in the order chooseViewAxes relies on.
  for (std::size_t i = 1; i < all.size(); ++i) {
    EXPECT_TRUE(
        all[i - 1].reach > all[i].reach ||
        (all[i - 1].reach == all[i].reach && all[i - 1].name < all[i].name));
  }
}

TEST(SliceAxesTest, TheChoiceIsTheSameEveryTimeAStoreIsBound) {
  xanadu::Store store;
  zigzag::ZigzagVisualizer first("Sans 12");
  opened(first, store, xanadu::SystemDocKind::Settings);
  const auto once = first.currentView();
  first.bindXanaduStore(store, store.primaryCurrentVersion());
  EXPECT_EQ(first.currentView(), once);
  zigzag::ZigzagVisualizer second("Sans 12");
  second.bindXanaduStore(store, store.primaryCurrentVersion());
  EXPECT_EQ(second.currentView(), once);
}

TEST(SliceAxesTest, AViewAPersonChoseIsNeverReplaced) {
  xanadu::Store store;
  zigzag::ZigzagVisualizer viz("Sans 12");
  opened(viz, store, xanadu::SystemDocKind::Settings);
  const std::array<std::string, 3> picked{"d.notes", "d.values", "d.groups"};
  ASSERT_TRUE(viz.dispatchCall("view", picked));
  const auto chosen = viz.currentView();
  viz.bindXanaduStore(store, store.primaryCurrentVersion());
  EXPECT_EQ(viz.currentView(), chosen);
  // Choosing the conventional axes is a choice too.
  const std::array<std::string, 3> conventional{"d.1", "d.2", "d.3"};
  ASSERT_TRUE(viz.dispatchCall("view", conventional));
  viz.bindXanaduStore(store, store.primaryCurrentVersion());
  EXPECT_EQ(viz.currentView(), ViewAxisBinding{});
}

TEST(SliceAxesTest, TheDimensionsTheFocusedCellLinksAlongAreListedAxesFirst) {
  xanadu::Store store;
  zigzag::ZigzagVisualizer viz("Sans 12");
  opened(viz, store, xanadu::SystemDocKind::Settings);
  const auto names = viz.focusDimensionNames();
  ASSERT_FALSE(names.empty());
  EXPECT_THAT(names, testing::Contains("d.vars"));
  EXPECT_THAT(names, testing::Contains("d.groups"));
  EXPECT_THAT(names, testing::Not(testing::Contains("d.dims")));
  // On-axis dimensions come first, in X, Y, Z order.
  EXPECT_EQ(names[0], "d.groups");
  EXPECT_EQ(names[1], "d.vars");
}

// -- the card label -------------------------------------------------------

TEST(CardLabelTest, TheFirstLineIsTheLabel) {
  EXPECT_EQ(cardLabel("alpha\nbeta\ngamma", 7).text, "alpha");
  EXPECT_EQ(cardLabel("alpha\r\nbeta", 7).text, "alpha");
  EXPECT_EQ(cardLabel("alpha\xE2\x80\xA8"
                      "beta",
                      7)
                .text,
            "alpha");
  EXPECT_FALSE(cardLabel("alpha\nbeta", 7).isId);
}

TEST(CardLabelTest, BlankLinesAndEdgeSpaceAreSkipped) {
  const auto label = cardLabel("\n  \n\t  real words \t\nmore", 3);
  EXPECT_EQ(label.text, "real words");
  EXPECT_EQ(std::string{"\n  \n\t  real words \t\nmore"}.substr(
                label.begin, label.end - label.begin),
            "real words");
}

TEST(CardLabelTest, ACellWithNoTextIsCalledByItsId) {
  for (const char *blank : {"", "\n", "  \n \t\n", "\r\n\r\n"}) {
    const auto label = cardLabel(blank, 42);
    EXPECT_EQ(label.text, "#42") << blank;
    EXPECT_TRUE(label.isId);
  }
}

TEST(CardLabelTest, WideAndRightToLeftTextIsNotSplit) {
  const std::string cjk = "漢字かな交じり文\n二行目";
  EXPECT_EQ(cardLabel(cjk, 1).text, "漢字かな交じり文");
  const std::string rtl = "مرحبا بالعالم\nالسطر الثاني";
  EXPECT_EQ(cardLabel(rtl, 1).text, "مرحبا بالعالم");
  const std::string emoji = "👩‍👩‍👧 family\nnext";
  EXPECT_EQ(cardLabel(emoji, 1).text, "👩‍👩‍👧 family");
  // A long line is the label whole; clipping it is the layout's work.
  const std::string longLine(5000, 'x');
  EXPECT_EQ(cardLabel(longLine + "\nmore", 1).text, longLine);
}

// -- the focus bar's dimension list ---------------------------------------

TEST(AlongLabelTest, ShrinksFromEverythingToNothingAsTheRoomDoes) {
  const std::vector<std::string> names{"d.groups", "d.vars", "d.notes"};
  const auto measure = [](const std::string &text) {
    return static_cast<float>(text.size()) * 8.0F;
  };
  const auto wide = zz_hud::alongLabel(names, "Tab", 2000.0F, measure);
  EXPECT_EQ(wide, "Links along d.groups, d.vars, d.notes  [Tab cycles axes]");
  const auto noKey = zz_hud::alongLabel(names, "Tab", 330.0F, measure);
  EXPECT_EQ(noKey, "Links along d.groups, d.vars, d.notes");
  const auto some = zz_hud::alongLabel(names, "Tab", 250.0F, measure);
  EXPECT_EQ(some, "Links along d.groups, d.vars +1");
  for (const float room : {0.0F, 30.0F, 90.0F}) {
    const auto text = zz_hud::alongLabel(names, "Tab", room, measure);
    EXPECT_LE(measure(text), room);
  }
  EXPECT_TRUE(zz_hud::alongLabel({}, "Tab", 2000.0F, measure).empty());
}

} // namespace
