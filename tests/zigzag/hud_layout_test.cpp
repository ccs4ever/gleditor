// The top-right HUD labels are measured once and placed from the right; these
// tests pin that no two labels overlap, whatever the window width or font
// scale, and that a label is drawn where it is placed.

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

#include <gleditor/text/fit.hpp>
#include <gleditor/text/font.hpp>
#include <gtest/gtest.h>

#include "common/ui/slice/hud_layout.hpp"

namespace {

using namespace gleditor::text;

struct Row {
  std::vector<std::string> texts;
  std::vector<float> widths;
};

Row measured(const FontFacePtr &font, const std::vector<std::string> &texts) {
  Row row{.texts = texts, .widths = {}};
  for (const auto &text : texts) {
    row.widths.push_back(fit(text, font, {.overflow = Overflow::Clip}).widthPx);
  }
  return row;
}

// The three labels of the HUD, with the emoji ones in both modes.
const std::vector<std::vector<std::string>> kRows{
    {"[X: d.notes] [Y: d.groups] [Z: Reference]", "[ View: 📄 Content ]",
     "[ Bundle: Custom ]"},
    {"[X: Groups] [Y: Settings] [Z: Reference]", "[ View: 🌐 Topology ]",
     "[ Bundle: Execution ]"},
};

TEST(HudLayoutTest, LabelsNeverOverlapAcrossWindowWidthsAndFontScales) {
  for (const char *fontName :
       {"Sans 9", "Sans 12", "Sans 16", "Sans 24", "Monospace 16"}) {
    const auto font = FontManager::instance().getFont(fontName);
    ASSERT_NE(font, nullptr) << fontName;
    for (const auto &texts : kRows) {
      const auto row = measured(font, texts);
      for (float window = 200.0F; window <= 2400.0F; window += 37.0F) {
        constexpr float pad = 16.0F;
        constexpr float gap = 8.0F;
        const float limit   = pad + 180.0F + gap; // the structure name
        const auto placed =
            zz_hud::placeRightAligned(row.widths, window - pad, gap, limit);
        SCOPED_TRACE(std::string{fontName} + " window " +
                     std::to_string(window));
        for (std::size_t i = 0; i < placed.size(); ++i) {
          EXPECT_GE(placed[i].left, limit);
          EXPECT_LE(placed[i].right(), window - pad + 0.001F);
          EXPECT_GE(placed[i].width, row.widths[placed[i].index]);
          if (i > 0) {
            EXPECT_LE(placed[i].right() + gap, placed[i - 1].left + 0.001F);
          }
        }
        // Dropped from the lowest priority up, never from the middle.
        for (std::size_t i = 0; i < placed.size(); ++i) {
          EXPECT_EQ(placed[i].index, i);
        }
      }
    }
  }
}

TEST(HudLayoutTest, TheWidthALabelIsPlacedAtIsTheWidthItIsDrawnFrom) {
  // addText(box, fitted) centres the fitted text in the box, so the box a
  // label is drawn into must be the width it was measured at. The drawn fit is
  // the measured one whenever the room is there.
  for (const char *fontName : {"Sans 9", "Sans 16", "Sans 24"}) {
    const auto font = FontManager::instance().getFont(fontName);
    ASSERT_NE(font, nullptr);
    const float line = std::ceil(font->metrics().lineHeight) + 2.0F;
    for (const auto &texts : kRows) {
      for (const auto &text : texts) {
        const auto natural = fit(text, font, {.overflow = Overflow::Clip});
        const auto drawn =
            fit(text, font, zz_hud::labelFit(natural.widthPx + 500.0F, line));
        EXPECT_FALSE(drawn.truncated) << text;
        EXPECT_EQ(drawn.widthPx, natural.widthPx) << fontName << ' ' << text;
        EXPECT_EQ(drawn.lines, 1U);
      }
    }
  }
}

TEST(HudLayoutTest, ALabelTooWideForTheRoomStopsTheRow) {
  const std::vector<float> widths{100.0F, 100.0F, 100.0F};
  const auto placed = zz_hud::placeRightAligned(widths, 400.0F, 10.0F, 150.0F);
  ASSERT_EQ(placed.size(), 2U);
  EXPECT_FLOAT_EQ(placed[0].left, 300.0F);
  EXPECT_FLOAT_EQ(placed[1].left, 190.0F);
  EXPECT_TRUE(zz_hud::placeRightAligned(widths, 90.0F, 10.0F, 0.0F).empty());
}

} // namespace
