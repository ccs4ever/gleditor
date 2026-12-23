/**
 * @file tui_foundation_test.cpp
 * @brief Generic terminal UI foundation tests
 * (design/terminal-ui-architecture.md): flat VirtualScreenBuffer (P22.2),
 * Viewport virtualization (P22.4), and the headless TerminalDevice driver
 * (P22.1). All run under Invariant T1 with no tty, X11, or display server.
 */
#include <gtest/gtest.h>

#include <limits>
#include <set>
#include <string>

#include "common/ui/tui/screen_buffer.hpp"
#include "common/ui/tui/terminal_device.hpp"
#include "common/ui/tui/tui_types.hpp"
#include "common/ui/tui/viewport.hpp"

namespace {

using namespace xanadu::ui::tui;

// -- VirtualScreenBuffer (P22.2) ---------------------------------------------

TEST(TuiFoundationScreenBuffer, PutAndReadAsciiCells) {
  VirtualScreenBuffer buf(20, 5);
  EXPECT_EQ(buf.width(), 20);
  EXPECT_EQ(buf.height(), 5);

  buf.put(2, 1, U'H', Style{.fg = Color::Cyan, .bold = true});
  const ScreenCell &cell = buf.at(2, 1);
  EXPECT_EQ(cell.codepoint, U'H');
  EXPECT_EQ(cell.width, 1);
  EXPECT_EQ(cell.style.fg, Color::Cyan);
  EXPECT_TRUE(cell.style.bold);
}

TEST(TuiFoundationScreenBuffer, PutStringDecodesUtf8AndLineRoundTrips) {
  VirtualScreenBuffer buf(40, 3);
  buf.putString(0, 0, "Hello Vortex");
  EXPECT_EQ(buf.line(0), "Hello Vortex");
  EXPECT_TRUE(buf.contains("Hello Vortex"));
  EXPECT_FALSE(buf.contains("absent text"));

  // A block element decodes to a single-width cell (Invariant T6 / §4.1).
  buf.putString(1, 1, "\xe2\x96\x88"); // █ U+2588
  EXPECT_EQ(buf.at(1, 1).codepoint, U'\x2588');
  EXPECT_EQ(buf.at(1, 1).width, 1);
}

TEST(TuiFoundationScreenBuffer, PutStringBadContinuationKeepsAscii) {
  VirtualScreenBuffer buf(20, 2);
  // A 2-byte lead followed by ASCII must not swallow the ASCII byte.
  buf.putString(0, 0,
                "\xC3"
                "A");
  EXPECT_EQ(buf.line(0), "?A");
  // A 3-byte sequence cut short by ASCII yields a single replacement.
  buf.putString(0, 1,
                "\xE2\x96"
                "B");
  EXPECT_EQ(buf.line(1), "?B");
}

TEST(TuiFoundationScreenBuffer, PutStringStrayContinuationAndInvalidLeads) {
  VirtualScreenBuffer buf(20, 3);
  buf.putString(0, 0,
                "\x80"
                "z");
  EXPECT_EQ(buf.line(0), "?z");
  // 0xF5..0xFF can never start a scalar value.
  buf.putString(0, 1,
                "\xF5"
                "x"
                "\xFF"
                "y");
  EXPECT_EQ(buf.line(1), "?x?y");
  // Truncated at end of input.
  buf.putString(0, 2, "ab\xF0\x9F\x98");
  EXPECT_EQ(buf.line(2), "ab?");
}

TEST(TuiFoundationScreenBuffer, PutStringRejectsNonScalarEncodings) {
  VirtualScreenBuffer buf(20, 4);
  // Overlong encodings of '/' (U+002F).
  buf.putString(0, 0,
                "\xC0\xAF"
                "a");
  EXPECT_EQ(buf.line(0), "??a");
  buf.putString(0, 1,
                "\xE0\x80\xAF"
                "b");
  EXPECT_EQ(buf.line(1), "???b");
  // UTF-16 surrogate U+D800.
  buf.putString(0, 2,
                "\xED\xA0\x80"
                "c");
  EXPECT_EQ(buf.line(2), "???c");
  // Above U+10FFFF.
  buf.putString(0, 3,
                "\xF4\x90\x80\x80"
                "d");
  EXPECT_EQ(buf.line(3), "????d");
}

TEST(TuiFoundationScreenBuffer, PutStringDecodesBoundaryScalarValues) {
  VirtualScreenBuffer buf(20, 1);
  // U+00A9, U+D7FF, U+E000 and U+10FFFF sit at the edges of the lead-byte
  // ranges that need restricted second bytes.
  buf.putString(0, 0, "\xC2\xA9\xED\x9F\xBF\xEE\x80\x80\xF4\x8F\xBF\xBF");
  EXPECT_EQ(buf.at(0, 0).codepoint, U'\xA9');
  EXPECT_EQ(buf.at(1, 0).codepoint, U'\xD7FF');
  EXPECT_EQ(buf.at(2, 0).codepoint, U'\xE000');
  EXPECT_EQ(buf.at(3, 0).codepoint, U'\x10FFFF');
}

TEST(TuiFoundationScreenBuffer, WideCodepointReservesContinuationCell) {
  VirtualScreenBuffer buf(10, 2);
  // U+4E00 (CJK) is East Asian Wide: width 2 with a width-0 continuation.
  buf.put(0, 0, U'\x4E00');
  EXPECT_EQ(buf.at(0, 0).width, 2);
  EXPECT_EQ(buf.at(1, 0).width, 0);
}

TEST(TuiFoundationScreenBuffer, WideGlyphOverlappingWideGlyphClearsOrphan) {
  VirtualScreenBuffer buf(10, 1);
  // U+4E00 occupies cells 1-2; U+4E8C at cell 0 claims cell 1 as its
  // continuation, so cell 2 must no longer be a width-0 continuation.
  buf.put(1, 0, U'\x4E00');
  buf.put(0, 0, U'\x4E8C');
  EXPECT_EQ(buf.at(0, 0).codepoint, U'\x4E8C');
  EXPECT_EQ(buf.at(0, 0).width, 2);
  EXPECT_EQ(buf.at(1, 0).width, 0);
  EXPECT_EQ(buf.at(2, 0).codepoint, U' ');
  EXPECT_EQ(buf.at(2, 0).width, 1);
  EXPECT_EQ(buf.line(0), "\xe4\xba\x8c"); // 二 U+4E8C
}

TEST(TuiFoundationScreenBuffer, FillRectWideGlyphKeepsContinuationCells) {
  VirtualScreenBuffer buf(10, 2);
  // U+4E00 fills a six-cell-wide rectangle as three glyphs, each followed by
  // its width-0 continuation rather than being overwritten by the next one.
  buf.fillRect(0, 0, 6, 2, U'\x4E00');
  for (int row = 0; row < 2; ++row) {
    for (int col = 0; col < 6; col += 2) {
      EXPECT_EQ(buf.at(col, row).codepoint, U'\x4E00');
      EXPECT_EQ(buf.at(col, row).width, 2);
      EXPECT_EQ(buf.at(col + 1, row).width, 0);
    }
    EXPECT_EQ(buf.at(6, row).codepoint, U' ');
    EXPECT_EQ(buf.at(6, row).width, 1);
    EXPECT_EQ(buf.line(row), "\xE4\xB8\x80\xE4\xB8\x80\xE4\xB8\x80");
  }
}

TEST(TuiFoundationScreenBuffer, FillRectWideGlyphPadsOddTrailingCell) {
  VirtualScreenBuffer buf(10, 1);
  buf.putString(0, 0, "abcdefg");
  // Five cells hold two U+4E00 glyphs; the fifth cell is padded with a space
  // so the fill never spills into the 'g' just past the rectangle.
  buf.fillRect(1, 0, 5, 1, U'\x4E00');
  EXPECT_EQ(buf.at(0, 0).codepoint, U'a');
  EXPECT_EQ(buf.at(1, 0).codepoint, U'\x4E00');
  EXPECT_EQ(buf.at(2, 0).width, 0);
  EXPECT_EQ(buf.at(3, 0).codepoint, U'\x4E00');
  EXPECT_EQ(buf.at(4, 0).width, 0);
  EXPECT_EQ(buf.at(5, 0).codepoint, U' ');
  EXPECT_EQ(buf.at(5, 0).width, 1);
  EXPECT_EQ(buf.at(6, 0).codepoint, U'g');
  EXPECT_EQ(buf.line(0), "a\xE4\xB8\x80\xE4\xB8\x80 g");
}

TEST(TuiFoundationScreenBuffer, FillRectWideGlyphClipsToScreen) {
  VirtualScreenBuffer buf(5, 1);
  // A rectangle hanging off both edges tiles from column 0 and pads the last
  // visible cell, which cannot hold a wide glyph's continuation.
  buf.fillRect(-1, 0, 10, 1, U'\x4E00');
  EXPECT_EQ(buf.at(0, 0).codepoint, U'\x4E00');
  EXPECT_EQ(buf.at(1, 0).width, 0);
  EXPECT_EQ(buf.at(2, 0).codepoint, U'\x4E00');
  EXPECT_EQ(buf.at(3, 0).width, 0);
  EXPECT_EQ(buf.at(4, 0).codepoint, U' ');
  EXPECT_EQ(buf.at(4, 0).width, 1);
  EXPECT_EQ(buf.line(0), "\xE4\xB8\x80\xE4\xB8\x80");
}

TEST(TuiFoundationScreenBuffer, FillRectNarrowGlyphFillsEveryCell) {
  VirtualScreenBuffer buf(6, 2);
  buf.fillRect(1, 0, 4, 2, U'#');
  EXPECT_EQ(buf.line(0), " ####");
  EXPECT_EQ(buf.line(1), " ####");
  EXPECT_EQ(buf.at(5, 0).codepoint, U' ');
}

TEST(TuiFoundationScreenBuffer, DirtyFlagTransitionsAndFrameCount) {
  VirtualScreenBuffer buf(10, 2);
  buf.clearDirty();
  EXPECT_FALSE(buf.isDirty());
  buf.put(0, 0, U'x');
  EXPECT_TRUE(buf.isDirty());

  const auto before = buf.frameCount();
  buf.markFrame();
  EXPECT_EQ(buf.frameCount(), before + 1);
  EXPECT_FALSE(buf.isDirty()); // markFrame clears the dirty flag
}

TEST(TuiFoundationScreenBuffer, ResizePreservesOverlappingCells) {
  VirtualScreenBuffer buf(10, 3);
  buf.putString(0, 0, "abc");
  buf.resize(20, 6);
  EXPECT_EQ(buf.width(), 20);
  EXPECT_EQ(buf.height(), 6);
  EXPECT_EQ(buf.at(0, 0).codepoint, U'a');
  EXPECT_EQ(buf.at(2, 0).codepoint, U'c');
}

TEST(TuiFoundationScreenBuffer, ResizeBlanksWideGlyphCutAtFinalColumn) {
  VirtualScreenBuffer buf(6, 2);
  const Style style{.fg = Color::Green, .bold = true};
  // U+4E00 occupies cells 2-3; shrinking to three columns keeps its primary
  // cell in the final column but drops its continuation, so the glyph can no
  // longer fit and becomes a single-width blank that keeps its style.
  buf.putString(0, 0, "ab");
  buf.put(2, 0, U'\x4E00', style);
  buf.putString(0, 1, "xyz");
  buf.resize(3, 2);
  EXPECT_EQ(buf.at(2, 0).codepoint, U' ');
  EXPECT_EQ(buf.at(2, 0).ch, ' ');
  EXPECT_EQ(buf.at(2, 0).width, 1);
  EXPECT_EQ(buf.at(2, 0).style, style);
  EXPECT_EQ(buf.line(0), "ab");
  // Narrow cells in the final column are copied unchanged.
  EXPECT_EQ(buf.at(2, 1).codepoint, U'z');
  EXPECT_EQ(buf.line(1), "xyz");
}

TEST(TuiFoundationScreenBuffer, ResizeKeepsWideGlyphThatStillFits) {
  VirtualScreenBuffer buf(6, 1);
  // U+4E00 occupies cells 1-2, so a three-column buffer still holds both its
  // primary and continuation cells.
  buf.putString(0, 0, "a");
  buf.put(1, 0, U'\x4E00');
  buf.resize(3, 1);
  EXPECT_EQ(buf.at(1, 0).codepoint, U'\x4E00');
  EXPECT_EQ(buf.at(1, 0).width, 2);
  EXPECT_EQ(buf.at(2, 0).width, 0);
  EXPECT_EQ(buf.line(0), "a\xE4\xB8\x80");
}

TEST(TuiFoundationScreenBuffer, DrawBoxRendersBordersAndTitle) {
  VirtualScreenBuffer buf(20, 5);
  buf.drawBox(0, 0, 20, 5, BorderStyle::Ascii, {}, "Frame");
  EXPECT_TRUE(buf.contains("Frame"));
  // ASCII corners.
  EXPECT_EQ(buf.at(0, 0).codepoint, U'+');
  EXPECT_EQ(buf.at(19, 4).codepoint, U'+');
}

TEST(TuiFoundationScreenBuffer, DrawBoxClipsAsciiTitleToInterior) {
  VirtualScreenBuffer buf(10, 3);
  // A width-10 box leaves 6 title cells between the padding spaces.
  buf.drawBox(0, 0, 10, 3, BorderStyle::Ascii, {}, "ABCDEFGHIJ");
  EXPECT_EQ(buf.line(0), "+ ABCDEF +");
}

TEST(TuiFoundationScreenBuffer, DrawBoxClipsMultibyteTitleAtCharBoundary) {
  VirtualScreenBuffer buf(9, 3);
  // Seven U+00E9 (two bytes, one cell each) clip to five cells, not five
  // bytes, and never split a sequence into a '?' replacement.
  buf.drawBox(0, 0, 9, 3, BorderStyle::Ascii, {},
              "\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9");
  EXPECT_EQ(buf.line(0), "+ \xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9 +");
}

TEST(TuiFoundationScreenBuffer, DrawBoxClipsWideTitleByRenderedWidth) {
  VirtualScreenBuffer buf(9, 3);
  // U+4E00 U+4E8C U+4E09 U+56DB are two cells each; five title cells fit
  // only the first two, and the trailing space follows the fourth cell.
  buf.drawBox(0, 0, 9, 3, BorderStyle::Ascii, {},
              "\xE4\xB8\x80\xE4\xBA\x8C\xE4\xB8\x89\xE5\x9B\x9B");
  EXPECT_EQ(buf.line(0), "+ \xE4\xB8\x80\xE4\xBA\x8C -+");
  EXPECT_EQ(buf.at(2, 0).codepoint, U'\x4E00');
  EXPECT_EQ(buf.at(4, 0).codepoint, U'\x4E8C');
  EXPECT_EQ(buf.at(5, 0).width, 0);
  EXPECT_EQ(buf.at(6, 0).codepoint, U' ');
  EXPECT_EQ(buf.at(7, 0).codepoint, U'-');
}

TEST(TuiFoundationScreenBuffer, DrawBoxTrailingSpaceFollowsRenderedTitle) {
  VirtualScreenBuffer buf(10, 3);
  // U+4E00 is three bytes but two cells: the trailing space sits right
  // after it rather than three cells (one per byte) past the title start.
  buf.drawBox(0, 0, 10, 3, BorderStyle::Ascii, {}, "\xE4\xB8\x80");
  EXPECT_EQ(buf.line(0), "+ \xE4\xB8\x80 ----+");
  EXPECT_EQ(buf.at(4, 0).codepoint, U' ');
  EXPECT_EQ(buf.at(5, 0).codepoint, U'-');
}

// -- Viewport (P22.4) --------------------------------------------------------

TEST(TuiFoundationViewport, ScrollToPastWindowAdvancesTop) {
  Viewport vp;
  vp.visibleRows = 5;
  vp.totalRows   = 25;
  vp.scrollTo(20);
  EXPECT_GT(vp.topIndex, 0);
  EXPECT_LE(vp.topIndex, 20);
  EXPECT_LE(vp.topIndex + vp.visibleRows, vp.totalRows + vp.visibleRows);
}

TEST(TuiFoundationViewport, PageUpDownClampToBounds) {
  Viewport vp;
  vp.visibleRows = 5;
  vp.totalRows   = 25;
  vp.scrollTo(24);
  const int atBottom = vp.topIndex;
  EXPECT_GT(atBottom, 0);

  vp.pageUp();
  EXPECT_LT(vp.topIndex, atBottom);

  // Repeated pageUp cannot go negative; drive to the top.
  for (int i = 0; i < 10; ++i) vp.pageUp();
  EXPECT_EQ(vp.topIndex, 0);

  // Repeated pageDown cannot exceed totalRows - visibleRows.
  for (int i = 0; i < 10; ++i) vp.pageDown();
  EXPECT_LE(vp.topIndex, vp.totalRows - vp.visibleRows);
}

TEST(TuiFoundationViewport, SmallListPinsTopToZero) {
  Viewport vp;
  vp.visibleRows = 10;
  vp.totalRows   = 4; // totalRows <= visibleRows
  vp.scrollTo(3);
  vp.clamp();
  EXPECT_EQ(vp.topIndex, 0);
  EXPECT_FALSE(vp.canScrollDown());
  EXPECT_FALSE(vp.canScrollUp());
}

// -- TerminalDevice (P22.1) --------------------------------------------------

TEST(TuiFoundationTerminalDevice, HeadlessDimensionsAndRendering) {
  TerminalDevice::Options opts;
  opts.forceHeadless = true;
  opts.defaultWidth  = 80;
  opts.defaultHeight = 24;
  TerminalDevice device(opts);

  EXPECT_TRUE(device.isHeadless());
  EXPECT_EQ(device.dimensions().width, 80);
  EXPECT_EQ(device.dimensions().height, 24);

  device.clear();
  device.print(2, 1, "Device Print", Style{.fg = Color::Green});
  device.drawBox(0, 0, 80, 24, BorderStyle::UnicodeRounded, {}, "Dash");
  EXPECT_TRUE(device.screen().contains("Device Print"));
  EXPECT_TRUE(device.screen().contains("Dash"));
}

TEST(TuiFoundationTerminalDevice, RefreshIncrementsFrameCount) {
  TerminalDevice::Options opts;
  opts.forceHeadless = true;
  TerminalDevice device(opts);
  const auto before = device.screen().frameCount();
  device.refresh();
  EXPECT_EQ(device.screen().frameCount(), before + 1);
}

TEST(TuiFoundationTerminalDevice, InjectedInputDrainsInOrder) {
  TerminalDevice::Options opts;
  opts.forceHeadless = true;
  TerminalDevice device(opts);

  EXPECT_FALSE(device.hasPendingInput());
  device.injectInput(KeyEvent{KeyCode::Up, 0});
  device.injectInput(KeyEvent{KeyCode::Enter, U'\n'});
  device.injectInput("hi");
  EXPECT_TRUE(device.hasPendingInput());

  auto e1 = device.pollInput();
  ASSERT_TRUE(e1.has_value());
  EXPECT_EQ(e1->code, KeyCode::Up);

  auto e2 = device.pollInput();
  ASSERT_TRUE(e2.has_value());
  EXPECT_EQ(e2->code, KeyCode::Enter);

  auto e3 = device.pollInput();
  ASSERT_TRUE(e3.has_value());
  EXPECT_EQ(e3->code, KeyCode::Char);
  EXPECT_EQ(e3->charValue(), 'h');

  auto e4 = device.pollInput();
  ASSERT_TRUE(e4.has_value());
  EXPECT_EQ(e4->charValue(), 'i');

  EXPECT_FALSE(device.hasPendingInput());
  EXPECT_EQ(device.pollInput(), std::nullopt);
}

TEST(TuiFoundationTerminalDevice, ResizeChangesBufferDimensions) {
  TerminalDevice::Options opts;
  opts.forceHeadless = true;
  opts.defaultWidth  = 80;
  opts.defaultHeight = 24;
  TerminalDevice device(opts);
  device.resize(120, 40);
  EXPECT_EQ(device.dimensions().width, 120);
  EXPECT_EQ(device.dimensions().height, 40);
}

TEST(TuiFoundationTerminalDevice, ClipRowCellsKeepsInRangeSpans) {
  VirtualScreenBuffer buf(10, 3);
  buf.drawBox(0, 0, 10, 3, BorderStyle::Ascii);
  const auto interior = clipRowCells(buf, 0, 2, 4);
  ASSERT_TRUE(interior.has_value());
  EXPECT_EQ(interior->column, 2);
  ASSERT_EQ(interior->cells.size(), 4U);
  for (const ScreenCell &cell : interior->cells) {
    EXPECT_EQ(cell.codepoint, U'-');
  }

  // A span running past the end of the row stops at the row's last cell.
  const auto overhang = clipRowCells(buf, 0, 7, 10);
  ASSERT_TRUE(overhang.has_value());
  EXPECT_EQ(overhang->column, 7);
  ASSERT_EQ(overhang->cells.size(), 3U);
  EXPECT_EQ(overhang->cells[2].codepoint, U'+');
}

TEST(TuiFoundationTerminalDevice, ClipRowCellsNegativeXStartsAtColumnZero) {
  // A box starting left of the screen syncs only its visible part, written
  // at column 0, instead of indexing the row at a negative offset.
  VirtualScreenBuffer buf(10, 1);
  buf.putString(0, 0, "+--------+");
  const auto span = clipRowCells(buf, 0, -3, 6);
  ASSERT_TRUE(span.has_value());
  EXPECT_EQ(span->column, 0);
  ASSERT_EQ(span->cells.size(), 3U);
  EXPECT_EQ(span->cells[0].codepoint, U'+');
  EXPECT_EQ(span->cells[1].codepoint, U'-');
  EXPECT_EQ(span->cells[2].codepoint, U'-');
}

TEST(TuiFoundationTerminalDevice, ClipRowCellsRejectsEmptySpans) {
  VirtualScreenBuffer buf(10, 2);
  EXPECT_FALSE(clipRowCells(buf, 0, -10, 5).has_value()); // wholly left
  EXPECT_FALSE(clipRowCells(buf, 0, -3, 3).has_value());  // ends at column 0
  EXPECT_FALSE(clipRowCells(buf, 0, 10, 3).has_value());  // wholly right
  EXPECT_FALSE(clipRowCells(buf, 0, 0, 0).has_value());   // zero width
  EXPECT_FALSE(clipRowCells(buf, 0, 2, -1).has_value());  // negative width
  EXPECT_FALSE(clipRowCells(buf, -1, 0, 5).has_value());  // row above
  EXPECT_FALSE(clipRowCells(buf, 2, 0, 5).has_value());   // row below
  EXPECT_FALSE(clipRowCells(buf, 0, std::numeric_limits<int>::max(),
                            std::numeric_limits<int>::max())
                   .has_value());
}

TEST(TuiFoundationTerminalDevice, ClipRowCellsIndexesColumnsNotBytes) {
  // Each rounded border glyph is three UTF-8 bytes but one cell: the span
  // lines up with screen columns, so the cell at column 9 is the corner.
  VirtualScreenBuffer buf(12, 3);
  buf.drawBox(0, 0, 10, 3, BorderStyle::UnicodeRounded);
  const auto span = clipRowCells(buf, 0, 0, 10);
  ASSERT_TRUE(span.has_value());
  EXPECT_EQ(span->column, 0);
  ASSERT_EQ(span->cells.size(), 10U);
  EXPECT_EQ(span->cells[0].codepoint, U'\x256D'); // ╭
  for (std::size_t i = 1; i < 9; ++i) {
    EXPECT_EQ(span->cells[i].codepoint, U'\x2500'); // ─
  }
  EXPECT_EQ(span->cells[9].codepoint, U'\x256E'); // ╮
}

TEST(TuiFoundationTerminalDevice, ClipRowCellsKeepsEachCellsStyle) {
  VirtualScreenBuffer buf(20, 5);
  const Style highlight{.fg = Color::Yellow, .bold = true, .reverse = true};
  const Style border{.fg = Color::Cyan};
  // A styled cell drawn before the box stays inside its interior.
  buf.putString(3, 2, "Hi", highlight);
  buf.drawBox(1, 1, 8, 3, BorderStyle::UnicodeSingle, border, {});

  const auto middle = clipRowCells(buf, 2, 1, 8);
  ASSERT_TRUE(middle.has_value());
  EXPECT_EQ(middle->column, 1);
  ASSERT_EQ(middle->cells.size(), 8U);
  EXPECT_EQ(middle->cells[0].codepoint, U'\x2502'); // │ at column 1
  EXPECT_EQ(middle->cells[0].style, border);
  EXPECT_EQ(middle->cells[1].codepoint, U' '); // untouched interior
  EXPECT_EQ(middle->cells[1].style, Style{});
  EXPECT_EQ(middle->cells[2].codepoint, U'H'); // column 3
  EXPECT_EQ(middle->cells[2].style, highlight);
  EXPECT_EQ(middle->cells[3].codepoint, U'i'); // column 4
  EXPECT_EQ(middle->cells[3].style, highlight);
  EXPECT_EQ(middle->cells[7].codepoint, U'\x2502'); // │ at column 8
  EXPECT_EQ(middle->cells[7].style, border);

  const auto top = clipRowCells(buf, 1, 1, 8);
  ASSERT_TRUE(top.has_value());
  for (const ScreenCell &cell : top->cells) {
    EXPECT_EQ(cell.style, border);
  }
}

TEST(TuiFoundationTerminalDevice, ClipRowCellsCarriesWideGlyphContinuation) {
  // A wide glyph inside a box is one width-2 cell and a width-0 continuation;
  // the sync writes the glyph once and skips its continuation.
  VirtualScreenBuffer buf(10, 3);
  buf.drawBox(0, 0, 8, 3, BorderStyle::Ascii);
  buf.put(2, 1, U'\x4E00');
  const auto span = clipRowCells(buf, 1, 0, 8);
  ASSERT_TRUE(span.has_value());
  ASSERT_EQ(span->cells.size(), 8U);
  EXPECT_EQ(span->cells[2].codepoint, U'\x4E00');
  EXPECT_EQ(span->cells[2].width, 2);
  EXPECT_EQ(span->cells[3].width, 0);
  EXPECT_EQ(span->cells[7].codepoint, U'|');
}

TEST(TuiFoundationTerminalDevice, DrawBoxWithNegativeXSyncsVisiblePart) {
  TerminalDevice::Options opts;
  opts.forceHeadless = true;
  opts.defaultWidth  = 20;
  opts.defaultHeight = 5;
  TerminalDevice device(opts);

  // The box spans columns -3..6; only columns 0..6 are on screen.
  device.drawBox(-3, 0, 10, 3, BorderStyle::Ascii);
  EXPECT_EQ(device.screen().line(0), "------+");
  EXPECT_EQ(device.screen().line(1), "      |");
  EXPECT_EQ(device.screen().line(2), "------+");

  // The span the curses sync copies for that row is the visible part.
  const auto span = clipRowCells(device.screen(), 0, -3, 10);
  ASSERT_TRUE(span.has_value());
  EXPECT_EQ(span->column, 0);
  ASSERT_EQ(span->cells.size(), 7U);
  EXPECT_EQ(span->cells[0].codepoint, U'-');
  EXPECT_EQ(span->cells[6].codepoint, U'+');
}

TEST(TuiFoundationTerminalDevice, DrawBoxKeepsStyledCellsInSyncedRegion) {
  TerminalDevice::Options opts;
  opts.forceHeadless = true;
  opts.defaultWidth  = 20;
  opts.defaultHeight = 5;
  TerminalDevice device(opts);

  const Style label{.fg = Color::Green, .underline = true};
  const Style border{.fg = Color::Magenta, .dim = true};
  device.print(2, 1, "ok", label);
  device.drawBox(0, 0, 6, 3, BorderStyle::UnicodeRounded, border, {});

  const auto span = clipRowCells(device.screen(), 1, 0, 6);
  ASSERT_TRUE(span.has_value());
  ASSERT_EQ(span->cells.size(), 6U);
  EXPECT_EQ(span->cells[0].codepoint, U'\x2502');
  EXPECT_EQ(span->cells[0].style, border);
  EXPECT_EQ(span->cells[2].codepoint, U'o');
  EXPECT_EQ(span->cells[2].style, label);
  EXPECT_EQ(span->cells[3].codepoint, U'k');
  EXPECT_EQ(span->cells[3].style, label);
  EXPECT_EQ(span->cells[5].codepoint, U'\x2502');
  EXPECT_EQ(span->cells[5].style, border);
}

constexpr Color kAllColors[] = {Color::Default, Color::Black,  Color::Red,
                                Color::Green,   Color::Yellow, Color::Blue,
                                Color::Magenta, Color::Cyan,   Color::White};

TEST(TuiFoundationTerminalDevice, ColorPairZeroIsTerminalDefaults) {
  EXPECT_EQ(colorPairFor(Color::Default, Color::Default), 0);
  EXPECT_EQ(colorPairColors(0), ColorPairColors{});
}

TEST(TuiFoundationTerminalDevice, ColorPairSelectsBackground) {
  // The background picks the pair, not just the foreground.
  const int onDefault = colorPairFor(Color::Red, Color::Default);
  const int onBlue    = colorPairFor(Color::Red, Color::Blue);
  EXPECT_NE(onDefault, onBlue);
  EXPECT_EQ(colorPairColors(onBlue),
            (ColorPairColors{.fg = Color::Red, .bg = Color::Blue}));
  // A background on the terminal's own foreground has its own pair too.
  const int bgOnly = colorPairFor(Color::Default, Color::Yellow);
  EXPECT_NE(bgOnly, 0);
  EXPECT_EQ(colorPairColors(bgOnly),
            (ColorPairColors{.fg = Color::Default, .bg = Color::Yellow}));
}

TEST(TuiFoundationTerminalDevice, ColorPairsAreDistinctAndRoundTrip) {
  std::set<int> seen;
  for (Color fg : kAllColors) {
    for (Color bg : kAllColors) {
      const int pair = colorPairFor(fg, bg);
      EXPECT_GE(pair, 0);
      EXPECT_LT(pair, kColorPairCount);
      EXPECT_TRUE(seen.insert(pair).second);
      EXPECT_EQ(colorPairColors(pair), (ColorPairColors{.fg = fg, .bg = bg}));
    }
  }
  EXPECT_EQ(seen.size(), static_cast<std::size_t>(kColorPairCount));
}

TEST(TuiFoundationTerminalDevice, ColorPairsOnDefaultBackgroundComeFirst) {
  // Every foreground on the terminal's own background fits in the pairs of
  // an eight-colour terminal.
  for (Color fg : kAllColors) {
    EXPECT_LT(colorPairFor(fg, Color::Default), 9);
  }
}

TEST(TuiFoundationTerminalDevice, ColorPairDropsBackgroundWhenPairsRunOut) {
  // An eight-colour terminal commonly has 64 pairs, too few for all 81.
  constexpr int kEightColorPairs = 64;
  const int fits = colorPairFor(Color::Red, Color::Blue, kEightColorPairs);
  EXPECT_EQ(fits, colorPairFor(Color::Red, Color::Blue));
  const int overflow = colorPairFor(Color::Red, Color::White);
  ASSERT_GE(overflow, kEightColorPairs);
  EXPECT_EQ(colorPairFor(Color::Red, Color::White, kEightColorPairs),
            colorPairFor(Color::Red, Color::Default));
  // A terminal without colours draws everything in its own colours.
  EXPECT_EQ(colorPairFor(Color::Red, Color::Blue, 0), 0);
  EXPECT_EQ(colorPairFor(Color::Red, Color::Default, 0), 0);
}

TEST(TuiFoundationTerminalDevice, ColorPairColorsOutOfRangeIsDefault) {
  EXPECT_EQ(colorPairColors(-1), ColorPairColors{});
  EXPECT_EQ(colorPairColors(kColorPairCount), ColorPairColors{});
}

} // namespace
