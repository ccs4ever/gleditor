/**
 * @file screen_buffer.cpp
 * @brief Virtual screen buffer implementation with flat vector and UTF-8
 * decoding.
 */
#include "common/ui/tui/screen_buffer.hpp"

#include <algorithm>
#include <stdexcept>

namespace xanadu::ui::tui {

namespace {

int codepointWidth(char32_t cp) noexcept {
  if (cp == 0 || (cp >= 0x0001 && cp <= 0x001F) ||
      (cp >= 0x007F && cp <= 0x009F)) {
    return 0; // Control characters
  }
  // Explicitly single-width box-drawing, block elements, and standard symbols
  if (cp >= 0x2500 && cp <= 0x259F) {
    return 1;
  }
  // East Asian Wide ranges and Emoji ranges
  if ((cp >= 0x1100 && cp <= 0x115F) || (cp >= 0x2329 && cp <= 0x232A) ||
      (cp >= 0x2E80 && cp <= 0x303E) || (cp >= 0x3040 && cp <= 0xA4CF) ||
      (cp >= 0xAC00 && cp <= 0xD7A3) || (cp >= 0xF900 && cp <= 0xFAFF) ||
      (cp >= 0xFE10 && cp <= 0xFE19) || (cp >= 0xFE30 && cp <= 0xFE6F) ||
      (cp >= 0xFF00 && cp <= 0xFF60) || (cp >= 0xFFE0 && cp <= 0xFFE6) ||
      (cp >= 0x1F300 && cp <= 0x1F64F) || (cp >= 0x1F900 && cp <= 0x1F9FF)) {
    return 2;
  }
  return 1;
}

struct Utf8Decoded {
  char32_t codepoint;
  std::size_t length;
};

/// Decodes one UTF-8 scalar value starting at @p i (which must be in range).
/// Ill-formed input (stray continuation bytes, invalid lead bytes, overlong
/// forms, surrogates, values above U+10FFFF, or truncated sequences) decodes
/// to '?' and consumes only the maximal well-formed prefix (at least the lead
/// byte), so the offending byte that follows is re-examined on its own.
Utf8Decoded decodeUtf8(std::string_view text, std::size_t i) noexcept {
  const auto c0 = static_cast<unsigned char>(text[i]);
  if (c0 < 0x80) return {c0, 1};

  std::size_t seqLen = 0;
  char32_t cp        = 0;
  char32_t secondLo  = 0x80;
  char32_t secondHi  = 0xBF;
  if (c0 >= 0xC2 && c0 <= 0xDF) {
    seqLen = 2;
    cp     = static_cast<char32_t>(c0 & 0x1F);
  } else if (c0 >= 0xE0 && c0 <= 0xEF) {
    seqLen = 3;
    cp     = static_cast<char32_t>(c0 & 0x0F);
    if (c0 == 0xE0) secondLo = 0xA0; // reject overlong forms
    if (c0 == 0xED) secondHi = 0x9F; // reject UTF-16 surrogates
  } else if (c0 >= 0xF0 && c0 <= 0xF4) {
    seqLen = 4;
    cp     = static_cast<char32_t>(c0 & 0x07);
    if (c0 == 0xF0) secondLo = 0x90; // reject overlong forms
    if (c0 == 0xF4) secondHi = 0x8F; // reject values above U+10FFFF
  } else {
    // Stray continuation byte (0x80-0xBF), overlong lead (0xC0/0xC1), or a
    // lead byte beyond U+10FFFF (0xF5-0xFF).
    return {U'?', 1};
  }

  for (std::size_t j = 1; j < seqLen; ++j) {
    if (i + j >= text.size()) return {U'?', j};
    const auto b      = static_cast<char32_t>(
        static_cast<unsigned char>(text[i + j]));
    const char32_t lo = j == 1 ? secondLo : char32_t{0x80};
    const char32_t hi = j == 1 ? secondHi : char32_t{0xBF};
    if (b < lo || b > hi) return {U'?', j};
    cp = (cp << 6) | (b & 0x3F);
  }
  return {cp, seqLen};
}

std::string encodeUtf8(char32_t cp) {
  std::string out;
  if (cp <= 0x7F) {
    out.push_back(static_cast<char>(cp));
  } else if (cp <= 0x7FF) {
    out.push_back(static_cast<char>(0xC0 | ((cp >> 6) & 0x1F)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  } else if (cp <= 0xFFFF) {
    out.push_back(static_cast<char>(0xE0 | ((cp >> 12) & 0x0F)));
    out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  } else if (cp <= 0x10FFFF) {
    out.push_back(static_cast<char>(0xF0 | ((cp >> 18) & 0x07)));
    out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
    out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  } else {
    out.push_back('?');
  }
  return out;
}

struct ClippedText {
  std::string_view text;
  int cells;
};

/// Returns the longest prefix of @p text that putString would render in at
/// most @p maxCells cells, cut only at decoded character boundaries, together
/// with the number of cells it occupies. Stops at the first line break, as
/// putString does.
ClippedText clipToCells(std::string_view text, int maxCells) noexcept {
  int cells     = 0;
  std::size_t i = 0;
  while (i < text.size()) {
    const Utf8Decoded decoded = decodeUtf8(text, i);
    if (decoded.codepoint == U'\n' || decoded.codepoint == U'\r') break;
    const int advance = std::max(1, codepointWidth(decoded.codepoint));
    if (cells + advance > maxCells) break;
    cells += advance;
    i += decoded.length;
  }
  return {text.substr(0, i), cells};
}

struct BoxGlyphs {
  char32_t topLeft;
  char32_t topRight;
  char32_t bottomLeft;
  char32_t bottomRight;
  char32_t horiz;
  char32_t vert;
};

BoxGlyphs getBoxGlyphs(BorderStyle style) noexcept {
  switch (style) {
  case BorderStyle::Ascii:
    return {'+', '+', '+', '+', '-', '|'};
  case BorderStyle::UnicodeSingle:
    return {U'┌', U'┐', U'└', U'┘', U'─', U'│'};
  case BorderStyle::UnicodeRounded:
  default:
    return {U'╭', U'╮', U'╰', U'╯', U'─', U'│'};
  }
}

} // namespace

VirtualScreenBuffer::VirtualScreenBuffer(int width, int height)
    : width_(std::max(1, width)), height_(std::max(1, height)),
      grid_(static_cast<std::size_t>(width_) *
                static_cast<std::size_t>(height_),
            ScreenCell{}) {}

void VirtualScreenBuffer::resize(int width, int height) {
  const int newW = std::max(1, width);
  const int newH = std::max(1, height);
  if (newW == width_ && newH == height_) return;

  std::vector<ScreenCell> newGrid(static_cast<std::size_t>(newW) *
                                      static_cast<std::size_t>(newH),
                                  ScreenCell{});
  const int copyW = std::min(width_, newW);
  const int copyH = std::min(height_, newH);
  for (int y = 0; y < copyH; ++y) {
    for (int x = 0; x < copyW; ++x) {
      const auto newIdx = static_cast<std::size_t>(y * newW + x);
      newGrid[newIdx]   = grid_[static_cast<std::size_t>(y * width_ + x)];
      // A wide glyph whose continuation cell was cut off by a narrower width
      // cannot fit in the final column; blank it, keeping its style.
      if (x == newW - 1 && newGrid[newIdx].width == 2) {
        newGrid[newIdx] = ScreenCell{U' ', ' ', 1, newGrid[newIdx].style};
      }
    }
  }

  width_  = newW;
  height_ = newH;
  grid_   = std::move(newGrid);
  dirty_  = true;
}

void VirtualScreenBuffer::clear(Style style) {
  ScreenCell cell{U' ', ' ', 1, style};
  std::fill(grid_.begin(), grid_.end(), cell);
  dirty_ = true;
}

void VirtualScreenBuffer::put(int x, int y, char32_t cp, Style style) {
  if (x < 0 || x >= width_ || y < 0 || y >= height_) return;

  const int w        = codepointWidth(cp);
  const auto idx     = static_cast<std::size_t>(y * width_ + x);
  const char asciiCh = static_cast<char>(cp <= 127 ? cp : '?');

  // If replacing continuation cell of a preceding double-width glyph, reset
  // preceding cell
  if (grid_[idx].width == 0 && x > 0) {
    grid_[idx - 1] = ScreenCell{U' ', ' ', 1, style};
  }
  // If replacing primary cell of a double-width glyph, reset following
  // continuation cell
  if (grid_[idx].width == 2 && x + 1 < width_) {
    grid_[idx + 1] = ScreenCell{U' ', ' ', 1, style};
  }

  if (w == 2) {
    if (x + 1 < width_) {
      grid_[idx] = ScreenCell{cp, asciiCh, 2, style};
      // If the new continuation cell overwrites the primary cell of another
      // double-width glyph, reset that glyph's now-orphaned continuation cell
      if (grid_[idx + 1].width == 2 && x + 2 < width_) {
        grid_[idx + 2] = ScreenCell{U' ', ' ', 1, style};
      }
      grid_[idx + 1] = ScreenCell{U' ', ' ', 0, style};
    } else {
      grid_[idx] = ScreenCell{U' ', ' ', 1, style};
    }
  } else {
    grid_[idx] = ScreenCell{cp, asciiCh,
                            static_cast<std::uint8_t>(w == 0 ? 0 : 1), style};
  }
  dirty_ = true;
}

void VirtualScreenBuffer::putString(int x, int y, std::string_view text,
                                    Style style) {
  if (y < 0 || y >= height_ || x >= width_) return;

  int curX      = x;
  std::size_t i = 0;
  while (i < text.size() && curX < width_) {
    const Utf8Decoded decoded = decodeUtf8(text, i);
    const char32_t cp         = decoded.codepoint;
    i += decoded.length;

    if (cp == U'\n' || cp == U'\r') break;

    const int w = codepointWidth(cp);
    if (curX >= 0) {
      put(curX, y, cp, style);
    }
    curX += std::max(1, w);
  }
}

void VirtualScreenBuffer::drawBox(int x, int y, int w, int h,
                                  BorderStyle border, Style style,
                                  std::string_view title) {
  if (w <= 0 || h <= 0) return;
  const BoxGlyphs glyphs = getBoxGlyphs(border);

  // Corners
  put(x, y, glyphs.topLeft, style);
  put(x + w - 1, y, glyphs.topRight, style);
  put(x, y + h - 1, glyphs.bottomLeft, style);
  put(x + w - 1, y + h - 1, glyphs.bottomRight, style);

  // Horizontal borders
  for (int col = x + 1; col < x + w - 1; ++col) {
    put(col, y, glyphs.horiz, style);
    put(col, y + h - 1, glyphs.horiz, style);
  }

  // Vertical borders
  for (int row = y + 1; row < y + h - 1; ++row) {
    put(x, row, glyphs.vert, style);
    put(x + w - 1, row, glyphs.vert, style);
  }

  // Title centered or left with 1 space offset
  if (!title.empty() && w > 4) {
    const ClippedText displayTitle = clipToCells(title, w - 4);
    put(x + 1, y, U' ', style);
    putString(x + 2, y, displayTitle.text, style);
    put(x + 2 + displayTitle.cells, y, U' ', style);
  }
}

void VirtualScreenBuffer::drawHLine(int x, int y, int w, BorderStyle border,
                                    Style style) {
  const BoxGlyphs glyphs = getBoxGlyphs(border);
  for (int col = x; col < x + w; ++col) {
    put(col, y, glyphs.horiz, style);
  }
}

void VirtualScreenBuffer::drawVLine(int x, int y, int h, BorderStyle border,
                                    Style style) {
  const BoxGlyphs glyphs = getBoxGlyphs(border);
  for (int row = y; row < y + h; ++row) {
    put(x, row, glyphs.vert, style);
  }
}

void VirtualScreenBuffer::fillRect(int x, int y, int w, int h,
                                   char32_t fillChar, Style style) {
  if (w <= 0 || h <= 0) return;
  // Clip to the screen so tiling starts on a visible cell and no visible
  // part of the rectangle is left unfilled.
  const int left   = std::max(x, 0);
  const int right  = std::min(x + w, width_);
  const int top    = std::max(y, 0);
  const int bottom = std::min(y + h, height_);
  // A double-width glyph occupies its cell and the continuation cell after
  // it, so step past both rather than overwriting the continuation (which
  // would erase the glyph just written).
  const int advance = std::max(1, codepointWidth(fillChar));
  for (int row = top; row < bottom; ++row) {
    int col = left;
    for (; col + advance <= right; col += advance) {
      put(col, row, fillChar, style);
    }
    // A trailing cell too narrow for a wide glyph is padded with a space
    // rather than spilling the glyph past the rectangle.
    for (; col < right; ++col) {
      put(col, row, U' ', style);
    }
  }
}

const ScreenCell &VirtualScreenBuffer::at(int x, int y) const {
  if (x < 0 || x >= width_ || y < 0 || y >= height_) {
    static const ScreenCell kEmpty{U' ', 1, {}};
    return kEmpty;
  }
  return grid_[static_cast<std::size_t>(y * width_ + x)];
}

ScreenCell &VirtualScreenBuffer::at(int x, int y) {
  if (x < 0 || x >= width_ || y < 0 || y >= height_) {
    throw std::out_of_range("VirtualScreenBuffer::at out of bounds");
  }
  dirty_ = true;
  return grid_[static_cast<std::size_t>(y * width_ + x)];
}

std::optional<ScreenCell> VirtualScreenBuffer::cellAt(int x, int y) const {
  if (x < 0 || x >= width_ || y < 0 || y >= height_) return std::nullopt;
  return grid_[static_cast<std::size_t>(y * width_ + x)];
}

std::span<const ScreenCell> VirtualScreenBuffer::row(int y) const {
  if (y < 0 || y >= height_) return {};
  const auto offset = static_cast<std::size_t>(y * width_);
  return std::span<const ScreenCell>(&grid_[offset],
                                     static_cast<std::size_t>(width_));
}

std::string VirtualScreenBuffer::line(int y) const {
  if (y < 0 || y >= height_) return "";
  std::string out;
  const auto r = row(y);
  for (const auto &cell : r) {
    if (cell.width == 0) continue; // Skip continuation cell
    out += encodeUtf8(cell.codepoint);
  }
  // Trim trailing whitespace for clean test assertions
  while (!out.empty() && out.back() == ' ') {
    out.pop_back();
  }
  return out;
}

std::string VirtualScreenBuffer::dump() const {
  std::string out;
  for (int y = 0; y < height_; ++y) {
    out += line(y);
    out.push_back('\n');
  }
  return out;
}

bool VirtualScreenBuffer::contains(std::string_view text) const {
  if (text.empty()) return true;
  for (int y = 0; y < height_; ++y) {
    if (line(y).find(text) != std::string::npos) {
      return true;
    }
  }
  return false;
}

} // namespace xanadu::ui::tui
