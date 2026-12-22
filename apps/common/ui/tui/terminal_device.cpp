/**
 * @file terminal_device.cpp
 * @brief Terminal device implementation with ncursesw driver and headless
 * virtual buffer.
 */
#include "common/ui/tui/terminal_device.hpp"

#include <algorithm>
#include <clocale>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <unistd.h>

// TerminalDevice::drawBox syncs cells through the wide-character API
// (cchar_t, setcchar, mvwadd_wch) that ncursesw provides.
#ifndef NCURSES_WIDECHAR
#define NCURSES_WIDECHAR 1
#endif
#include <curses.h>

// Undefine conflicting ncurses macros
#undef erase
#undef move
#undef refresh
#undef clear
#undef timeout

namespace xanadu::ui::tui {

namespace {

bool probeHeadless(bool forceHeadless) {
  if (forceHeadless) return true;
  if (!isatty(STDIN_FILENO) || !isatty(STDOUT_FILENO)) return true;
  const char *term = std::getenv("TERM");
  if (!term || std::string_view(term) == "dumb" ||
      std::string_view(term) == "offscreen") {
    return true;
  }
  return false;
}

/// The colours a pair can name, Color::Default through Color::White.
constexpr int kPaletteSize = static_cast<int>(Color::White) + 1;
static_assert(kPaletteSize * kPaletteSize == kColorPairCount,
              "one colour pair per foreground/background combination");

/// @p color's place in the palette; an out-of-range value is Default.
int paletteIndex(Color color) noexcept {
  const int index = static_cast<int>(color);
  return index < kPaletteSize ? index : 0;
}

/// The curses colour of @p color; -1 is the terminal's own colour
/// (use_default_colors).
short cursesColor(Color color) noexcept {
  switch (color) {
  case Color::Black:
    return COLOR_BLACK;
  case Color::Red:
    return COLOR_RED;
  case Color::Green:
    return COLOR_GREEN;
  case Color::Yellow:
    return COLOR_YELLOW;
  case Color::Blue:
    return COLOR_BLUE;
  case Color::Magenta:
    return COLOR_MAGENTA;
  case Color::Cyan:
    return COLOR_CYAN;
  case Color::White:
    return COLOR_WHITE;
  default:
    return -1;
  }
}

/// The colour pair @p style is drawn with, out of those curses has.
int cursesPair(Style style) noexcept {
  return colorPairFor(style.fg, style.bg, COLOR_PAIRS);
}

int toCursesAttrs(Style style) {
  int attrs = 0;
  if (style.bold) attrs |= A_BOLD;
  if (style.dim) attrs |= A_DIM;
  if (style.underline) attrs |= A_UNDERLINE;
  if (style.reverse) attrs |= A_REVERSE;
  int pair = cursesPair(style);
  if (pair > 0) {
    attrs |= COLOR_PAIR(pair);
  }
  return attrs;
}

/// The wchar_t curses is given for @p cp. A 16-bit wchar_t (Windows) cannot
/// hold a supplementary-plane codepoint, which degrades to '?'.
wchar_t toCursesWchar(char32_t cp) noexcept {
  if (cp > static_cast<char32_t>(std::numeric_limits<wchar_t>::max())) {
    return L'?';
  }
  return static_cast<wchar_t>(cp);
}

/// Writes @p cell to stdscr at (@p x, @p y) with its own character and style.
void putCursesCell(int x, int y, const ScreenCell &cell) {
  const wchar_t text[2] = {toCursesWchar(cell.codepoint), L'\0'};
  // setcchar takes the colour pair separately from the video attributes.
  const attr_t attrs = static_cast<attr_t>(toCursesAttrs(cell.style)) &
                       ~static_cast<attr_t>(A_COLOR);
  const auto pair    = static_cast<short>(cursesPair(cell.style));
  cchar_t wcval{};
  if (setcchar(&wcval, text, attrs, pair, nullptr) == OK) {
    mvwadd_wch(stdscr, y, x, &wcval);
  }
}

} // namespace

std::optional<CellSpan> clipRowCells(const VirtualScreenBuffer &screen, int y,
                                     int x, int w) noexcept {
  const std::span<const ScreenCell> cells = screen.row(y);
  const long long start = std::max<long long>(x, 0);
  const long long end   = std::min<long long>(static_cast<long long>(x) + w,
                                            static_cast<long long>(cells.size()));
  if (start >= end) return std::nullopt;
  return CellSpan{static_cast<int>(start),
                  cells.subspan(static_cast<std::size_t>(start),
                                static_cast<std::size_t>(end - start))};
}

int colorPairFor(Color fg, Color bg, int availablePairs) noexcept {
  const int fgIndex = paletteIndex(fg);
  const int pair    = paletteIndex(bg) * kPaletteSize + fgIndex;
  if (pair < availablePairs) return pair;
  // Too few pairs for this background: keep the foreground on the
  // terminal's own background, whose pairs come first.
  return fgIndex < availablePairs ? fgIndex : 0;
}

ColorPairColors colorPairColors(int pair) noexcept {
  if (pair < 0 || pair >= kColorPairCount) return {};
  return {static_cast<Color>(pair % kPaletteSize),
          static_cast<Color>(pair / kPaletteSize)};
}

struct TerminalDevice::CursesState {
  WINDOW *win{nullptr};
  bool initialized{false};
};

TerminalDevice::TerminalDevice() : TerminalDevice(Options{}) {}

TerminalDevice::TerminalDevice(Options options)
    : options_(options), headless_(probeHeadless(options.forceHeadless)),
      screen_(options.defaultWidth, options.defaultHeight) {
  if (!headless_) {
    std::setlocale(LC_ALL, "");
    cursesState_      = std::make_unique<CursesState>();
    cursesState_->win = initscr();
    if (cursesState_->win) {
      cursesState_->initialized = true;
      cbreak();
      noecho();
      keypad(stdscr, TRUE);
      nodelay(stdscr, TRUE);
      curs_set(0);

      if (std::getenv("ESCDELAY") == nullptr) {
        set_escdelay(25);
      }

      if (has_colors()) {
        start_color();
        use_default_colors();
        // One pair per foreground/background combination, as many as the
        // terminal has; colorPairFor falls back for the pairs it lacks.
        const int pairs = std::min(kColorPairCount, COLOR_PAIRS);
        for (int pair = 1; pair < pairs; ++pair) {
          const ColorPairColors colors = colorPairColors(pair);
          init_pair(static_cast<short>(pair), cursesColor(colors.fg),
                    cursesColor(colors.bg));
        }
      }

      int rows = 0;
      int cols = 0;
      getmaxyx(stdscr, rows, cols);
      if (rows > 0 && cols > 0) {
        screen_.resize(cols, rows);
      }
    } else {
      headless_ = true;
    }
  }
}

TerminalDevice::~TerminalDevice() { shutdown(); }

TerminalDevice::TerminalDevice(TerminalDevice &&) noexcept            = default;
TerminalDevice &TerminalDevice::operator=(TerminalDevice &&) noexcept = default;

TerminalDimensions TerminalDevice::dimensions() const {
  return {screen_.width(), screen_.height()};
}

void TerminalDevice::resize(int width, int height) {
  screen_.resize(width, height);
}

void TerminalDevice::clear(Style style) {
  screen_.clear(style);
  if (!headless_ && cursesState_ && cursesState_->initialized) {
    wclear(stdscr);
  }
}

void TerminalDevice::print(int x, int y, std::string_view text, Style style) {
  screen_.putString(x, y, text, style);
  if (!headless_ && cursesState_ && cursesState_->initialized) {
    int attrs = toCursesAttrs(style);
    wattron(stdscr, attrs);
    mvwaddnstr(stdscr, y, x, text.data(), static_cast<int>(text.size()));
    wattroff(stdscr, attrs);
  }
}

void TerminalDevice::drawBox(int x, int y, int w, int h, BorderStyle border,
                             Style style, std::string_view title) {
  screen_.drawBox(x, y, w, h, border, style, title);
  if (!headless_ && cursesState_ && cursesState_->initialized) {
    // Sync the rendered box region to curses cell by cell, so every cell
    // keeps its own character and style from the virtual screen, including
    // cells inside the box that were styled before it was drawn.
    for (int row = y; row < y + h; ++row) {
      const auto span = clipRowCells(screen_, row, x, w);
      if (!span) continue;
      for (std::size_t i = 0; i < span->cells.size(); ++i) {
        const ScreenCell &cell = span->cells[i];
        // A width-0 cell is the continuation of a wide glyph, which curses
        // draws along with the glyph, or a control character that has no
        // rendering (VirtualScreenBuffer::line skips both).
        if (cell.width == 0) continue;
        putCursesCell(span->column + static_cast<int>(i), row, cell);
      }
    }
  }
}

void TerminalDevice::drawHLine(int x, int y, int w, BorderStyle border,
                               Style style) {
  screen_.drawHLine(x, y, w, border, style);
  if (!headless_ && cursesState_ && cursesState_->initialized) {
    int attrs = toCursesAttrs(style);
    wattron(stdscr, attrs);
    for (int col = x; col < x + w; ++col) {
      mvwaddch(stdscr, y, col, border == BorderStyle::Ascii ? '-' : ACS_HLINE);
    }
    wattroff(stdscr, attrs);
  }
}

void TerminalDevice::drawVLine(int x, int y, int h, BorderStyle border,
                               Style style) {
  screen_.drawVLine(x, y, h, border, style);
  if (!headless_ && cursesState_ && cursesState_->initialized) {
    int attrs = toCursesAttrs(style);
    wattron(stdscr, attrs);
    for (int row = y; row < y + h; ++row) {
      mvwaddch(stdscr, row, x, border == BorderStyle::Ascii ? '|' : ACS_VLINE);
    }
    wattroff(stdscr, attrs);
  }
}

void TerminalDevice::refresh() {
  screen_.markFrame();
  if (!headless_ && cursesState_ && cursesState_->initialized) {
    wrefresh(stdscr);
  }
}

std::optional<KeyEvent> TerminalDevice::pollInput() {
  if (!inputQueue_.empty()) {
    auto ev = inputQueue_.front();
    inputQueue_.pop_front();
    return ev;
  }

  if (headless_ || !cursesState_ || !cursesState_->initialized) {
    return std::nullopt;
  }

  int ch = wgetch(stdscr);
  if (ch == ERR) {
    return std::nullopt;
  }

  switch (ch) {
  case KEY_UP:
    return KeyEvent{KeyCode::Up, 0};
  case KEY_DOWN:
    return KeyEvent{KeyCode::Down, 0};
  case KEY_LEFT:
    return KeyEvent{KeyCode::Left, 0};
  case KEY_RIGHT:
    return KeyEvent{KeyCode::Right, 0};
  case KEY_PPAGE:
    return KeyEvent{KeyCode::PageUp, 0};
  case KEY_NPAGE:
    return KeyEvent{KeyCode::PageDown, 0};
  case KEY_HOME:
    return KeyEvent{KeyCode::Home, 0};
  case KEY_END:
    return KeyEvent{KeyCode::End, 0};
  case KEY_DC:
    return KeyEvent{KeyCode::Delete, 0};
  case KEY_BACKSPACE:
  case 127:
  case 8:
    return KeyEvent{KeyCode::Backspace, 0};
  case 10:
  case 13:
    return KeyEvent{KeyCode::Enter, U'\n'};
  case 27: {
    int next = wgetch(stdscr);
    if (next == ERR) {
      return KeyEvent{KeyCode::Escape, 0};
    }
    if (next == '1') return KeyEvent{KeyCode::F1, U'1', false, false, true};
    if (next == '2') return KeyEvent{KeyCode::F2, U'2', false, false, true};
    if (next == '3') return KeyEvent{KeyCode::F3, U'3', false, false, true};
    if (next == 9) return KeyEvent{KeyCode::Tab, U'\t', false, false, true};
    if (next == '[' || next == 'O') {
      int seq = wgetch(stdscr);
      if (seq == 'Z') {
        KeyEvent ev{KeyCode::Tab, U'\t'};
        ev.shift = true;
        return ev;
      }
      if (seq == '9') {
        while (seq != ERR && seq != 'u' && seq != '~') {
          seq = wgetch(stdscr);
        }
        return KeyEvent{KeyCode::Tab, U'\t'};
      }
      if (seq == '1' || seq == '2' || seq == '3') {
        int seq2 = wgetch(stdscr);
        if (seq == '1' && (seq2 == '~' || seq2 == 'P'))
          return KeyEvent{KeyCode::F1, 0};
        if (seq == '2' && (seq2 == '~' || seq2 == 'Q'))
          return KeyEvent{KeyCode::F2, 0};
        if (seq == '3' && (seq2 == '~' || seq2 == 'R'))
          return KeyEvent{KeyCode::F3, 0};
        while (seq2 != ERR && seq2 != '~' && seq2 != 'u' && seq2 != 'z') {
          seq2 = wgetch(stdscr);
        }
      }
      if (seq == 'A') return KeyEvent{KeyCode::Up, 0};
      if (seq == 'B') return KeyEvent{KeyCode::Down, 0};
      if (seq == 'C') return KeyEvent{KeyCode::Right, 0};
      if (seq == 'D') return KeyEvent{KeyCode::Left, 0};
      while (seq != ERR && seq >= 0x20 && seq <= 0x3f) {
        seq = wgetch(stdscr);
      }
    }
    return KeyEvent{KeyCode::Escape, 0};
  }
  case 9:
  case KEY_STAB:
  case KEY_CTAB:
  case KEY_CATAB:
    return KeyEvent{KeyCode::Tab, U'\t'};
  case KEY_BTAB: {
    KeyEvent ev{KeyCode::Tab, U'\t'};
    ev.shift = true;
    return ev;
  }
  case 14: // Ctrl+N
    return KeyEvent{KeyCode::Tab, U'\t'};
  case 16: { // Ctrl+P
    KeyEvent ev{KeyCode::Tab, U'\t'};
    ev.shift = true;
    return ev;
  }
  case KEY_RESIZE: {
    int rows = 0;
    int cols = 0;
    getmaxyx(stdscr, rows, cols);
    if (rows > 0 && cols > 0) {
      screen_.resize(cols, rows);
    }
    return KeyEvent{KeyCode::Resize, 0};
  }
  case KEY_F(1):
    return KeyEvent{KeyCode::F1, 0};
  case KEY_F(2):
    return KeyEvent{KeyCode::F2, 0};
  case KEY_F(3):
    return KeyEvent{KeyCode::F3, 0};
  case KEY_F(4):
    return KeyEvent{KeyCode::F4, 0};
  case KEY_F(5):
    return KeyEvent{KeyCode::F5, 0};
  case KEY_F(6):
    return KeyEvent{KeyCode::F6, 0};
  case KEY_F(7):
    return KeyEvent{KeyCode::F7, 0};
  case KEY_F(8):
    return KeyEvent{KeyCode::F8, 0};
  case KEY_F(9):
    return KeyEvent{KeyCode::F9, 0};
  case KEY_F(10):
    return KeyEvent{KeyCode::F10, 0};
  case KEY_F(11):
    return KeyEvent{KeyCode::F11, 0};
  case KEY_F(12):
    return KeyEvent{KeyCode::F12, 0};
  default:
    if (ch >= 32 && ch <= 126) {
      return KeyEvent{KeyCode::Char, static_cast<char32_t>(ch)};
    }
    return std::nullopt;
  }
}

void TerminalDevice::injectInput(const KeyEvent &event) {
  inputQueue_.push_back(event);
}

void TerminalDevice::injectInput(std::string_view text) {
  for (char c : text) {
    inputQueue_.push_back(KeyEvent::fromChar(c));
  }
}

bool TerminalDevice::hasPendingInput() const noexcept {
  return !inputQueue_.empty();
}

void TerminalDevice::shutdown() {
  if (!headless_ && cursesState_ && cursesState_->initialized) {
    endwin();
    cursesState_->initialized = false;
  }
}

} // namespace xanadu::ui::tui
