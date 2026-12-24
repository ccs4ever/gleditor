#pragma once

#include <cmath>
#include <cstddef>
#include <optional>
#include <span>
#include <vector>

#include <gleditor/text/fit.hpp>

namespace zz_hud {

/// Where one right-aligned HUD label is drawn. @c width is the width the text
/// is fitted to and measured at, so the box a caller draws into is exactly this
/// wide and `Canvas::addText(box, FittedText)` has no spare room to centre the
/// text in.
struct Placement {
  std::size_t index{};
  float left{};
  float width{};

  [[nodiscard]] float right() const noexcept { return left + width; }
};

/// Fits @p value on one line no wider than @p available, once: the one fitted
/// text a label is both measured and drawn from.
inline gleditor::text::TextFit labelFit(const float available,
                                        const float lineHeight) {
  return {.maxWidthPx =
              available > 0.0F ? std::optional<float>{available} : std::nullopt,
          .maxHeightPx = lineHeight > 0.0F ? std::optional<float>{lineHeight}
                                           : std::nullopt,
          .maxLines    = 1};
}

/**
 * Lays labels out from the right edge leftwards, in the order given, each
 * only while it still clears @p leftLimit; the first that does not fit ends the
 * row, so a narrow window drops the later (lower priority) labels rather than
 * drawing them over the structure name or each other.
 *
 * @param widths Measured width of each label, highest priority first.
 */
inline std::vector<Placement> placeRightAligned(std::span<const float> widths,
                                                const float rightEdge,
                                                const float gap,
                                                const float leftLimit) {
  std::vector<Placement> placed;
  float edge = rightEdge;
  for (std::size_t i = 0; i < widths.size(); ++i) {
    const float width = std::ceil(widths[i]);
    if (edge - width < leftLimit) {
      break;
    }
    placed.push_back({.index = i, .left = edge - width, .width = width});
    edge -= width + gap;
  }
  return placed;
}

} // namespace zz_hud
