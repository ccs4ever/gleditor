/**
 * @file vpl.cpp
 * @brief The VPL fuzzer: generated programs over numbers, vectors and tables,
 *        and a model of design/vpl-array-language.md on plain arrays.
 *
 * The design gives the glyphs that moved, and leaves the rest to APL. Where
 * the design's own words leave a choice, the model has what the tests in
 * tests/xuzz pin: indices count from 0, and `⍳` from 1.
 */
#include "frame.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <exception>
#include <format>
#include <map>
#include <numeric>
#include <variant>

#include "common/xanadu/frontend_runner.hpp"
#include "common/xanadu/vortex/mesh_result.hpp"
#include "common/xanadu/vpl/execution.hpp"
#include "common/xanadu/vpl/vpl_engine.hpp"
#include "found.hpp"

namespace xanadu::fuzz {
namespace {

// -- The kinds, and their kids
// ----------------------------------------------------
//
// program      set*, the expression
// set          a value; `name`
// int          `number`; half: `number` halves
// strand       numbers, or parts in brackets
// var          `name`, `⍵` and `⍺` too
// iota         a count
// iota-on      `number` cells on a dimension of its own
// monad-op     an array; `name`
// dyad-op      left, right
// fold-op, scan-op, each-op    an array
// outer-op     left, right
// index        an array, the places
// function     its expression
// apply        a function, an array
// apply-two    a function, left, right
// fold, scan, each   a function, an array
// outer        a function, left, right

using Kids = std::vector<Node>;

Node leaf(const std::string_view kind, std::string name = {},
          const std::int64_t number = 0) {
  return {.kind = kind, .name = std::move(name), .number = number, .kids = {}};
}
Node with(const std::string_view kind, Kids kids, std::string name = {}) {
  return {.kind   = kind,
          .name   = std::move(name),
          .number = 0,
          .kids   = std::move(kids)};
}
Node number(const std::int64_t n) { return leaf("int", {}, n); }

// -- Making a program
// -------------------------------------------------------------

/// How many cells an array has along each axis; none for a single number.
using Shape = std::vector<std::size_t>;

class Maker {
public:
  explicit Maker(Choices &choices) : c_(choices) {}

  Node program() {
    Kids kids;
    if (c_.uses("names", 60))
      for (auto left = 1 + c_.below(2); left > 0; --left) {
        const auto shape = anyShape();
        const auto name  = std::format("v{}", names_.size());
        kids.push_back(with("set", {value(shape, 2)}, name));
        names_.emplace_back(name, shape);
      }
    kids.push_back(value(anyShape(), 4));
    return with("program", std::move(kids));
  }

private:
  Shape anyShape() {
    const auto pick = c_.below(10);
    if (pick < 3) return {};
    if (pick < 8 || !c_.uses("table", 40)) return {length()};
    return {1 + c_.below(3), 1 + c_.below(3)};
  }
  std::size_t length() {
    if (c_.uses("empty array") && c_.chance(30)) return 0;
    return 1 + c_.below(4);
  }

  Node literal() {
    if (c_.uses("fraction") && c_.chance(30))
      return leaf("half", {}, static_cast<std::int64_t>(c_.below(12)) - 4);
    const auto most = c_.uses("negative number") ? 4 : 0;
    return number(static_cast<std::int64_t>(c_.below(10)) - most);
  }

  Node plain(const Shape &shape) {
    if (shape.empty()) return literal();
    if (shape.size() == 1) {
      if (shape[0] == 0) return with("iota", {number(0)});
      if (c_.uses("rank", 40) && c_.chance(40)) {
        Node made = leaf("iota-on", {}, static_cast<std::int64_t>(shape[0]));
        made.name = std::format("d.r{}", ranks_++);
        return made;
      }
      if (c_.chance(30) || shape[0] == 1)
        return with("iota", {number(static_cast<std::int64_t>(shape[0]))});
      Kids kids;
      for (std::size_t i = 0; i < shape[0]; ++i)
        kids.push_back(c_.uses("parts in brackets") && c_.chance(30)
                           ? value({}, 1)
                           : literal());
      return with("strand", std::move(kids));
    }
    return with("outer-op", {plain({shape[0]}), plain({shape[1]})},
                c_.chance(50) ? "+" : "×");
  }

  std::optional<Node> named(const Shape &shape) {
    std::vector<std::string> fit;
    for (const auto &[name, its] : names_)
      if (its == shape) fit.push_back(name);
    if (fit.empty()) return std::nullopt;
    return leaf("var", c_.of(fit));
  }

  std::string dyad() {
    static constexpr std::array<std::string_view, 5> kSums{"+", "-", "×", "⌈",
                                                           "⌊"};
    static constexpr std::array<std::string_view, 6> kTests{"=", "≠", "<",
                                                            "≤", ">", "≥"};
    if (c_.uses("comparison", 40) && c_.chance(30))
      return std::string{c_.of(kTests)};
    return std::string{c_.of(kSums)};
  }

  Node function(const bool two, const int depth) {
    const auto before = names_;
    names_.emplace_back("⍵", Shape{});
    if (two) names_.emplace_back("⍺", Shape{});
    Node body = value({}, depth);
    names_    = before;
    // What it takes is by what it reads, so it is to read all that it gets.
    if (!reads(body, "⍵"))
      body = with("dyad-op", {leaf("var", "⍵"), std::move(body)}, "+");
    if (two && !reads(body, "⍺"))
      body = with("dyad-op", {leaf("var", "⍺"), std::move(body)}, "-");
    return with("function", {std::move(body)});
  }
  static bool reads(const Node &node, const std::string_view name) {
    return node.name == name ||
           std::ranges::any_of(
               node.kids, [&](const Node &kid) { return reads(kid, name); });
  }

  Node value(const Shape &shape, const int depth) {
    if (depth <= 0 || c_.chance(15)) {
      if (auto known = named(shape); known && c_.chance(75)) return *known;
      return plain(shape);
    }
    const auto deeper = depth - 1;
    switch (c_.below(10)) {
    case 0:
    case 1:
    case 2: {
      if (c_.uses("residue") && c_.chance(25))
        return with("dyad-op",
                    {number(1 + static_cast<std::int64_t>(c_.below(4))),
                     value(shape, deeper)},
                    "|");
      if (c_.uses("quotient") && c_.chance(25))
        return with("dyad-op",
                    {value(shape, deeper),
                     number(1 + static_cast<std::int64_t>(c_.below(4)))},
                    "÷");
      const auto side = c_.below(3);
      const Shape one = side == 1 ? Shape{} : shape;
      const Shape two = side == 2 ? Shape{} : shape;
      return with("dyad-op", {value(one, deeper), value(two, deeper)}, dyad());
    }
    case 3: {
      static constexpr std::array<std::string_view, 6> kOnes{"-", "|", "+",
                                                             "×", "⌈", "⌊"};
      return with("monad-op", {value(shape, deeper)},
                  std::string{kOnes[c_.below(c_.uses("sign") ? 6 : 2)]});
    }
    case 4:
      if (c_.uses("function in braces")) {
        if (c_.chance(40) && !shape.empty())
          return with("each", {function(false, 1), value(shape, deeper)});
        if (shape.empty()) {
          if (c_.chance(50))
            return with("apply", {function(false, 2), value({}, deeper)});
          return with("apply-two", {function(true, 2), value({}, deeper),
                                    value({}, deeper)});
        }
      }
      break;
    case 5:
      if (c_.uses("each") && !shape.empty())
        return with("each-op", {value(shape, deeper)},
                    c_.chance(50) ? "-" : "|");
      break;
    default:
      break;
    }
    if (shape.empty()) return single(deeper);
    if (shape.size() == 1) return vector(shape[0], deeper);
    return table(shape, deeper);
  }

  /// A number out of an array.
  Node single(const int depth) {
    switch (c_.below(6)) {
    case 0:
    case 1:
      if (c_.uses("fold", 60)) {
        static constexpr std::array<std::string_view, 5> kFolds{"+", "×", "⌈",
                                                                "⌊", "-"};
        const auto op =
            std::string{kFolds[c_.below(c_.uses("fold with minus") ? 5 : 4)]};
        const auto many = op == "+" || op == "×" ? length() : 1 + c_.below(4);
        if (c_.uses("function in braces") && many > 0 && c_.chance(30))
          return with("fold", {function(true, 1), value({many}, depth)});
        return with("fold-op", {value({many}, depth)}, op);
      }
      break;
    case 2:
      if (c_.uses("tally", 40))
        return with(
            "monad-op",
            {value(c_.chance(70) ? Shape{length()} : anyShape(), depth)}, "≢");
      break;
    case 3:
      if (c_.uses("index", 40)) {
        const auto many = 1 + c_.below(4);
        return with("index",
                    {value({many}, depth),
                     number(static_cast<std::int64_t>(c_.below(many)))});
      }
      break;
    case 4:
      if (c_.uses("depth"))
        return with("monad-op", {value(anyShape(), depth)}, "≡");
      break;
    default:
      break;
    }
    return with("dyad-op", {value({}, depth), value({}, depth)}, dyad());
  }

  Node vector(const std::size_t many, const int depth) {
    switch (c_.below(11)) {
    case 0:
      if (c_.uses("scan", 40)) {
        static constexpr std::array<std::string_view, 5> kScans{"+", "×", "⌈",
                                                                "⌊", "-"};
        return with(
            "scan-op", {value({many}, depth)},
            std::string{kScans[c_.below(c_.uses("fold with minus") ? 5 : 4)]});
      }
      break;
    case 1:
      if (c_.uses("reverse", 50))
        return with("monad-op", {value({many}, depth)},
                    c_.chance(70) ? "⌽" : "⊖");
      break;
    case 2:
      if (c_.uses("take", 50)) {
        const auto more = many + c_.below(3);
        return with(
            "dyad-op",
            {number(static_cast<std::int64_t>(many)), value({more}, depth)},
            "↑");
      }
      break;
    case 3:
      if (c_.uses("drop", 50)) {
        const auto less = c_.below(3);
        const auto n    = static_cast<std::int64_t>(less);
        return with(
            "dyad-op",
            {number(c_.chance(40) ? -n : n), value({many + less}, depth)}, "↓");
      }
      break;
    case 4:
      if (c_.uses("catenate", 50) && many > 0) {
        const auto left = c_.below(many + 1);
        return with(
            "dyad-op",
            {value(left == 1 && c_.chance(50) ? Shape{} : Shape{left}, depth),
             value({many - left}, depth)},
            ",");
      }
      break;
    case 5:
      if (c_.uses("index", 40) && many > 0) {
        const auto from = 1 + c_.below(4);
        Kids places;
        for (std::size_t i = 0; i < many; ++i)
          places.push_back(number(static_cast<std::int64_t>(c_.below(from))));
        if (many == 1) break;
        return with("index",
                    {value({from}, depth), with("strand", std::move(places))});
      }
      break;
    case 6:
      if (c_.uses("grade"))
        return with("monad-op", {value({many}, depth)},
                    c_.chance(60) ? "⍋" : "⍒");
      break;
    case 7:
      if (c_.uses("shape", 40) && many <= 2 && many > 0)
        return with("monad-op",
                    {value(many == 1 ? Shape{length()}
                                     : Shape{1 + c_.below(3), 1 + c_.below(3)},
                           depth)},
                    "⍴");
      break;
    case 8:
      if (c_.uses("box"))
        return with("monad-op", {with("monad-op", {value({many}, depth)}, "⊂")},
                    "⊃");
      break;
    case 9:
      if (c_.uses("table", 40) && c_.uses("ravel") && many > 0 && many % 2 == 0)
        return with("monad-op", {value({2, many / 2}, depth)}, ",");
      break;
    default:
      break;
    }
    return with("dyad-op", {value({many}, depth), value({}, depth)}, dyad());
  }

  Node table(const Shape &shape, const int depth) {
    switch (c_.below(5)) {
    case 0:
      if (c_.uses("transpose", 40))
        return with("monad-op", {value({shape[1], shape[0]}, depth)}, "⍉");
      break;
    case 1:
      if (c_.uses("reverse", 50))
        return with("monad-op", {value(shape, depth)},
                    c_.chance(50) ? "⌽" : "⊖");
      break;
    case 2:
      if (c_.uses("function in braces"))
        return with("outer", {function(true, 1), value({shape[0]}, depth),
                              value({shape[1]}, depth)});
      break;
    default:
      break;
    }
    return with("outer-op",
                {value({shape[0]}, depth), value({shape[1]}, depth)}, dyad());
  }

  Choices &c_;
  std::vector<std::pair<std::string, Shape>> names_;
  int ranks_{0};
};

// -- Writing it
// -------------------------------------------------------------------

std::string written(const Node &node);

std::string digits(const Node &node) {
  // APL's high minus: the sign is a part of the number.
  const auto size = std::abs(node.number);
  const auto text = node.kind == "int"
                        ? std::to_string(size)
                        : std::format("{}.{}", size / 2, size % 2 == 0 ? 0 : 5);
  return (node.number < 0 ? "¯" : "") + text;
}

/// @p node where something stands right of it: an expression takes all that is
/// on its right, so it is put in brackets.
std::string closed(const Node &node) {
  static const std::set<std::string_view> kClosed{"int", "half", "var",
                                                  "function"};
  if (kClosed.contains(node.kind)) return written(node);
  return "(" + written(node) + ")";
}

std::string written(const Node &node) {
  const auto &k  = node.kind;
  const auto kid = [&](const std::size_t i) {
    return i < node.kids.size() ? written(node.kids[i]) : std::string{"0"};
  };
  const auto part = [&](const std::size_t i) {
    return i < node.kids.size() ? closed(node.kids[i]) : std::string{"0"};
  };
  if (k == "program") {
    std::string out;
    for (std::size_t i = 0; i < node.kids.size(); ++i) out += kid(i) + "\n";
    return out;
  }
  if (k == "set") return node.name + " ← " + kid(0);
  if (k == "int" || k == "half") return digits(node);
  if (k == "var") return node.name;
  if (k == "strand") {
    std::string out;
    for (const auto &each : node.kids)
      out += (out.empty() ? "" : " ") + closed(each);
    return out;
  }
  if (k == "iota") return "⍳ " + kid(0);
  if (k == "iota-on") return std::format("{} ⍳ {}", node.number, node.name);
  if (k == "monad-op") return node.name + " " + kid(0);
  if (k == "dyad-op") return part(0) + " " + node.name + " " + kid(1);
  if (k == "fold-op") return node.name + "/ " + kid(0);
  if (k == "scan-op") return node.name + "\\ " + kid(0);
  if (k == "each-op") return node.name + "¨ " + kid(0);
  if (k == "outer-op") return part(0) + " ∘." + node.name + " " + kid(1);
  if (k == "index") return part(0) + "[" + kid(1) + "]";
  if (k == "function") return "{" + kid(0) + "}";
  if (k == "apply") return kid(0) + " " + kid(1);
  if (k == "apply-two") return part(1) + " " + kid(0) + " " + kid(2);
  if (k == "fold") return kid(0) + "/ " + kid(1);
  if (k == "scan") return kid(0) + "\\ " + kid(1);
  if (k == "each") return kid(0) + "¨ " + kid(1);
  if (k == "outer") return part(1) + " ∘." + kid(0) + " " + kid(2);
  return "?";
}

// -- What it is to do
// -------------------------------------------------------------

struct NoAnswer {
  std::string why;
};

using Number = std::variant<std::int64_t, double>;
struct Array {
  Shape shape;
  std::vector<Number> cells;
  bool boxed{false};
};

double real(const Number &n) {
  return std::visit([](const auto x) { return static_cast<double>(x); }, n);
}
std::string text(const Number &n) {
  if (const auto *whole = std::get_if<std::int64_t>(&n))
    return std::to_string(*whole);
  // As APL shows them: a whole number has no point.
  return std::format("{:.12g}", std::get<double>(n) + 0.0);
}
std::string text(const Shape &shape, const std::vector<std::string> &cells) {
  std::string out = "[";
  for (const auto extent : shape)
    out += (out.size() == 1 ? "" : " ") + std::to_string(extent);
  out += "]";
  for (const auto &cell : cells) out += " " + cell;
  return out;
}

class Model {
public:
  explicit Model(const Node &program) : program_(program) {}

  std::string run() {
    if (program_.kids.empty()) throw NoAnswer{"nothing to do"};
    for (std::size_t i = 0; i + 1 < program_.kids.size(); ++i) {
      const auto &line = program_.kids[i];
      if (line.kind == "set")
        names_[line.name] = eval(kid(line, 0));
      else
        static_cast<void>(eval(line));
    }
    const auto &last = program_.kids.back();
    const auto value = eval(last.kind == "set" ? kid(last, 0) : last);
    if (value.boxed) throw NoAnswer{"a box is shown"};
    std::vector<std::string> cells;
    for (const auto &cell : value.cells) cells.push_back(text(cell));
    return text(value.shape, cells);
  }

private:
  static const Node &kid(const Node &node, const std::size_t i) {
    if (i >= node.kids.size()) throw NoAnswer{"a part is missing"};
    return node.kids[i];
  }

  static Number whole(const double x) {
    if (std::abs(x) > 1e15) throw NoAnswer{"a number too big"};
    return static_cast<std::int64_t>(x);
  }

  static Number one(const std::string &op, const Number &a) {
    const auto x      = real(a);
    const bool isReal = std::holds_alternative<double>(a);
    if (op == "+") return a;
    if (op == "-") return isReal ? Number{-x} : whole(-x);
    if (op == "|") return isReal ? Number{std::abs(x)} : whole(std::abs(x));
    if (op == "×") return whole(x > 0 ? 1 : x < 0 ? -1 : 0);
    if (op == "⌈") return whole(std::ceil(x));
    if (op == "⌊") return whole(std::floor(x));
    if (op == "÷") {
      if (x == 0) throw NoAnswer{"division by zero"};
      return 1 / x;
    }
    throw NoAnswer{"no such verb"};
  }

  static Number two(const std::string &op, const Number &a, const Number &b) {
    const auto x = real(a);
    const auto y = real(b);
    const bool isReal =
        std::holds_alternative<double>(a) || std::holds_alternative<double>(b);
    const auto made = [&](const double z) {
      return isReal ? Number{z} : whole(z);
    };
    const auto truth = [](const bool b) { return Number{std::int64_t{b}}; };
    if (op == "+") return made(x + y);
    if (op == "-") return made(x - y);
    if (op == "×") return made(x * y);
    if (op == "⌈") return made(std::max(x, y));
    if (op == "⌊") return made(std::min(x, y));
    if (op == "÷") {
      if (y == 0) throw NoAnswer{"division by zero"};
      return x / y;
    }
    if (op == "|") {
      // APL's residue: what the left leaves of the right.
      const auto of = asBuilt("residue") ? x : y;
      const auto by = asBuilt("residue") ? y : x;
      if (by == 0) throw NoAnswer{"a residue of nothing"};
      if (asBuilt("residue sign")) return made(std::fmod(of, by));
      return made(of - by * std::floor(of / by));
    }
    if (op == "=") return truth(x == y);
    if (op == "≠") return truth(x != y);
    if (op == "<") return truth(x < y);
    if (op == "≤") return truth(x <= y);
    if (op == ">") return truth(x > y);
    if (op == "≥") return truth(x >= y);
    throw NoAnswer{"no such verb"};
  }

  using Two = std::function<Number(const Number &, const Number &)>;
  using One = std::function<Number(const Number &)>;

  Array paired(const Array &a, const Array &b, const Two &f) {
    if (a.boxed || b.boxed) throw NoAnswer{"a box in arithmetic"};
    Array out{.shape = a.shape.empty() ? b.shape : a.shape, .cells = {}};
    if (!a.shape.empty() && !b.shape.empty() && a.shape != b.shape)
      throw NoAnswer{"two shapes"};
    const auto many = a.shape.empty() ? b.cells.size() : a.cells.size();
    for (std::size_t i = 0; i < many; ++i)
      out.cells.push_back(f(a.cells[a.shape.empty() ? 0 : i],
                            b.cells[b.shape.empty() ? 0 : i]));
    return out;
  }
  static Array each(Array a, const One &f) {
    if (a.boxed) throw NoAnswer{"a box in arithmetic"};
    for (auto &cell : a.cells) cell = f(cell);
    return a;
  }

  static const std::vector<Number> &vector(const Array &a) {
    if (a.shape.size() != 1 || a.boxed) throw NoAnswer{"a vector is wanted"};
    return a.cells;
  }
  static Array made(std::vector<Number> cells) {
    Array out{.shape = {cells.size()}, .cells = {}};
    out.cells = std::move(cells);
    return out;
  }
  static std::int64_t count(const Array &a) {
    if (!a.shape.empty() || a.boxed ||
        !std::holds_alternative<std::int64_t>(a.cells[0]))
      throw NoAnswer{"a whole number is wanted"};
    return std::get<std::int64_t>(a.cells[0]);
  }

  /// `a f b f c` is `a f (b f c)`, as everything else is read.
  static Number folded(const std::vector<Number> &cells, const std::size_t many,
                       const Two &f) {
    if (asBuilt("folds from the left")) {
      auto out = cells[0];
      for (std::size_t i = 1; i < many; ++i) out = f(out, cells[i]);
      return out;
    }
    auto out = cells[many - 1];
    for (auto i = many - 1; i-- > 0;) out = f(cells[i], out);
    return out;
  }

  Array fold(const Array &a, const Two &f, const std::optional<Number> &none) {
    const auto &cells = vector(a);
    if (cells.empty()) {
      if (!none) throw NoAnswer{"a fold of nothing"};
      return {.shape = {}, .cells = {*none}};
    }
    return {.shape = {}, .cells = {folded(cells, cells.size(), f)}};
  }
  Array scan(const Array &a, const Two &f) {
    const auto &cells = vector(a);
    std::vector<Number> out;
    for (std::size_t i = 0; i < cells.size(); ++i)
      out.push_back(folded(cells, i + 1, f));
    return made(std::move(out));
  }
  Array outer(const Array &a, const Array &b, const Two &f) {
    const auto &left  = vector(a);
    const auto &right = vector(b);
    if (left.empty() || right.empty()) throw NoAnswer{"a table of nothing"};
    Array out{.shape = {left.size(), right.size()}, .cells = {}};
    for (const auto &x : left)
      for (const auto &y : right) out.cells.push_back(f(x, y));
    return out;
  }

  Array called(const Node &function, const std::optional<Array> &left,
               const Array &right) {
    if (function.kind != "function") throw NoAnswer{"a function is wanted"};
    const auto &body = kid(function, 0);
    const bool two   = reads(body, "⍺");
    if (!reads(body, "⍵") || two != left.has_value())
      throw NoAnswer{"a function of something else"};
    if (++depth_ > 20) throw NoAnswer{"calls too deep"};
    const auto before = names_;
    names_["⍵"]       = right;
    if (left) names_["⍺"] = *left;
    auto out = eval(body);
    names_   = before;
    --depth_;
    return out;
  }
  static bool reads(const Node &node, const std::string_view name) {
    return (node.kind == "var" && node.name == name) ||
           (node.kind != "function" &&
            std::ranges::any_of(
                node.kids, [&](const Node &kid) { return reads(kid, name); }));
  }
  static Array single(const Number &n) { return {.shape = {}, .cells = {n}}; }
  static Number only(const Array &a) {
    if (!a.shape.empty() || a.boxed) throw NoAnswer{"a number is wanted"};
    return a.cells[0];
  }
  Two twoOf(const Node &function) {
    return [this, &function](const Number &a, const Number &b) {
      return only(called(function, single(a), single(b)));
    };
  }

  static Array reversed(const Array &a, const std::size_t axis) {
    if (a.shape.empty()) throw NoAnswer{"a number is reversed"};
    if (a.shape.size() == 1) {
      auto cells = a.cells;
      std::ranges::reverse(cells);
      return made(std::move(cells));
    }
    Array out       = a;
    const auto rows = a.shape[0];
    const auto wide = a.shape[1];
    for (std::size_t r = 0; r < rows; ++r)
      for (std::size_t c = 0; c < wide; ++c)
        out.cells[r * wide + c] = axis == 0
                                      ? a.cells[(rows - 1 - r) * wide + c]
                                      : a.cells[r * wide + (wide - 1 - c)];
    return out;
  }

  Array monad(const std::string &op, const Array &a) {
    if (op == "⊂") {
      if (a.boxed || a.shape.empty()) throw NoAnswer{"a box of that"};
      auto out  = a;
      out.boxed = true;
      return out;
    }
    if (op == "⊃") {
      if (!a.boxed) throw NoAnswer{"what is not a box is opened"};
      auto out  = a;
      out.boxed = false;
      return out;
    }
    if (a.boxed) throw NoAnswer{"a box in an array verb"};
    if (op == "≢") {
      if (a.shape.empty()) throw NoAnswer{"the tally of a number"};
      return single(static_cast<std::int64_t>(a.shape[0]));
    }
    // "valence when monadic" (§3).
    if (op == "≡") return single(static_cast<std::int64_t>(a.shape.size()));
    if (op == "⍴") {
      std::vector<Number> out;
      for (const auto extent : a.shape)
        out.emplace_back(static_cast<std::int64_t>(extent));
      return made(std::move(out));
    }
    if (op == ",") return made(a.cells);
    // The design's table: `⌽` turns the first axis round and `⊖` the last.
    if (op == "⌽") return reversed(a, 0);
    if (op == "⊖") return reversed(a, a.shape.size() - 1);
    if (op == "⍉") {
      if (a.shape.size() != 2) return a;
      Array out{.shape = {a.shape[1], a.shape[0]}, .cells = {}};
      for (std::size_t c = 0; c < a.shape[1]; ++c)
        for (std::size_t r = 0; r < a.shape[0]; ++r)
          out.cells.push_back(a.cells[r * a.shape[1] + c]);
      return out;
    }
    if (op == "⍋" || op == "⍒") {
      const auto &cells = vector(a);
      std::vector<std::int64_t> places(cells.size());
      std::iota(places.begin(), places.end(), 0);
      const auto at = [&](const std::int64_t i) {
        return real(cells[static_cast<std::size_t>(i)]);
      };
      std::ranges::stable_sort(places, [&](const auto i, const auto j) {
        return op == "⍋" ? at(i) < at(j) : at(i) > at(j);
      });
      return made({places.begin(), places.end()});
    }
    return each(a, [&](const Number &n) { return one(op, n); });
  }

  Array dyad(const std::string &op, const Array &a, const Array &b) {
    if (op == ",") {
      if (a.shape.size() > 1 || b.shape.size() > 1 || a.boxed || b.boxed)
        throw NoAnswer{"tables joined"};
      auto cells = a.cells;
      cells.insert(cells.end(), b.cells.begin(), b.cells.end());
      return made(std::move(cells));
    }
    if (op == "↑" || op == "↓") {
      const auto n      = count(a);
      const auto &cells = vector(b);
      const auto size   = static_cast<std::int64_t>(cells.size());
      if (op == "↑") {
        if (n < 0 || n > size) throw NoAnswer{"a take that is refused"};
        return made({cells.begin(), cells.begin() + n});
      }
      const auto gone = std::min(std::abs(n), size);
      if (n >= 0) return made({cells.begin() + gone, cells.end()});
      return made({cells.begin(), cells.end() - gone});
    }
    return paired(
        a, b, [&](const Number &x, const Number &y) { return two(op, x, y); });
  }

  static std::optional<Number> identity(const std::string &op) {
    if (op == "+") return Number{std::int64_t{0}};
    if (op == "×") return Number{std::int64_t{1}};
    return std::nullopt;
  }

  Array eval(const Node &node) {
    if (++steps_ > 20'000) throw NoAnswer{"it runs too long"};
    const auto &k = node.kind;
    if (k == "int") return single(node.number);
    if (k == "half") return single(static_cast<double>(node.number) / 2);
    if (k == "var") {
      const auto found = names_.find(node.name);
      if (found == names_.end()) throw NoAnswer{"an unknown name"};
      return found->second;
    }
    if (k == "strand") {
      if (node.kids.size() < 2) throw NoAnswer{"a vector of one"};
      std::vector<Number> cells;
      for (const auto &part : node.kids) {
        if (part.kind == "var") throw NoAnswer{"a name in a vector"};
        cells.push_back(only(eval(part)));
      }
      return made(std::move(cells));
    }
    if (k == "iota" || k == "iota-on") {
      const auto n = k == "iota" ? count(eval(kid(node, 0))) : node.number;
      if (n < 0 || n > 1'000) throw NoAnswer{"a rank of that size"};
      std::vector<Number> cells;
      for (std::int64_t i = 1; i <= n; ++i) cells.emplace_back(i);
      return made(std::move(cells));
    }
    // The right side is worked out first.
    if (k == "dyad-op" || k == "outer-op") {
      const auto right = eval(kid(node, 1));
      const auto left  = eval(kid(node, 0));
      if (k == "dyad-op") return dyad(node.name, left, right);
      return outer(left, right, [&](const Number &x, const Number &y) {
        return two(node.name, x, y);
      });
    }
    if (k == "monad-op") return monad(node.name, eval(kid(node, 0)));
    const auto verb = [&](const Number &x, const Number &y) {
      return two(node.name, x, y);
    };
    if (k == "fold-op")
      return fold(eval(kid(node, 0)), verb, identity(node.name));
    if (k == "scan-op") return scan(eval(kid(node, 0)), verb);
    if (k == "each-op") {
      const auto a = eval(kid(node, 0));
      if (a.shape.empty()) throw NoAnswer{"each of one number"};
      return each(a, [&](const Number &n) { return one(node.name, n); });
    }
    if (k == "index") {
      const auto places = eval(kid(node, 1));
      const auto of     = eval(kid(node, 0));
      const auto &cells = vector(of);
      if (places.shape.size() > 1 || places.boxed)
        throw NoAnswer{"a table of places"};
      Array out{.shape = places.shape, .cells = {}};
      for (const auto &place : places.cells) {
        const auto *at = std::get_if<std::int64_t>(&place);
        if (at == nullptr || *at < 0 ||
            *at >= static_cast<std::int64_t>(cells.size()))
          throw NoAnswer{"no such place"};
        out.cells.push_back(cells[static_cast<std::size_t>(*at)]);
      }
      return out;
    }
    if (k == "apply")
      return called(kid(node, 0), std::nullopt, eval(kid(node, 1)));
    if (k == "apply-two") {
      const auto right = eval(kid(node, 2));
      return called(kid(node, 0), eval(kid(node, 1)), right);
    }
    if (k == "fold")
      return fold(eval(kid(node, 1)), twoOf(kid(node, 0)), std::nullopt);
    if (k == "scan") return scan(eval(kid(node, 1)), twoOf(kid(node, 0)));
    if (k == "each") {
      const auto a = eval(kid(node, 1));
      if (a.shape.empty()) throw NoAnswer{"each of one number"};
      return each(a, [&](const Number &n) {
        return only(called(kid(node, 0), std::nullopt, single(n)));
      });
    }
    if (k == "outer") {
      const auto right = eval(kid(node, 2));
      return outer(eval(kid(node, 1)), right, twoOf(kid(node, 0)));
    }
    throw NoAnswer{"a part is out of place"};
  }

  const Node &program_;
  std::map<std::string, Array> names_;
  std::size_t steps_{0};
  int depth_{0};
};

// -- Running it
// -------------------------------------------------------------------

std::string cellText(const zigzag::ArenaManifold &arena,
                     const zigzag::CellRef cell) {
  if (const auto n = arena.asInt64(cell)) return std::to_string(*n);
  if (const auto x = arena.asDouble(cell)) return text(Number{*x});
  if (const auto b = arena.asBool(cell)) return *b ? "1" : "0";
  return '"' + arena.textOf(cell) + '"';
}

Ran runEngine(const std::string_view source) {
  using How = Ran::How;
  try {
    vpl::VPLEngine engine;
    engine.setCycleBudget(5'000'000);
    const auto view = engine.evaluate(source);
    auto &arena     = engine.arena();
    if (view.isScalar()) {
      if (view.origin())
        return {.how  = How::Answered,
                .text = "[] " + cellText(arena, *view.origin())};
      return {.how  = How::Answered,
              .text = "[] " + (view.isString() ? '"' + view.scalarString() + '"'
                               : view.isFloat()
                                   ? text(Number{view.scalarFloat()})
                                   : std::to_string(view.scalarInt()))};
    }
    if (view.isEnclosed()) return {.how = How::Answered, .text = "a box"};
    std::vector<std::string> cells;
    for (const auto cell : view.collectCells(arena))
      cells.push_back(cellText(arena, cell));
    return {.how = How::Answered, .text = text(view.shape(arena), cells)};
  } catch (const vpl::VPLExecutionError &error) {
    const std::string why{error.what()};
    if (saysUnsupported(why)) return {.how = How::Refused, .text = why};
    return {.how  = error.stage() == vpl::ExecutionError::Stage::Runtime ||
                           error.stage() == vpl::ExecutionError::Stage::Budget
                        ? How::Failed
                        : How::Rejected,
            .text = why};
  } catch (const std::exception &error) {
    return {.how = How::Broken, .text = error.what()};
  }
}

/// The mesh answers with the first cell of a view and its axes.
Ran runMesh(const std::string_view source) {
  using How      = Ran::How;
  namespace mesh = zigzag::vortex::mesh;
  try {
    const auto value = frontend_runner::evaluate(
        mesh::Frontend::Vpl, source,
        {.maxCycles      = 5'000'000,
         .maxCells       = 200'000,
         .maxSolutions   = 2'000,
         .maxOutputBytes = 1U << 20U},
        nullptr, nullptr, {.tokens = 4'096, .nesting = 256});
    if (!value)
      return {.how =
                  saysUnsupported(value.error()) ? How::Refused : How::Failed,
              .text = value.error()};
    const auto roots = mesh::readResultCells(*value);
    if (!roots) return {.how = How::Broken, .text = roots.error()};
    const auto &arena = value->context->arena;
    const auto along =
        [&](const zigzag::CellRef cell,
            const std::string_view name) -> std::optional<zigzag::CellRef> {
      for (const auto &edge : arena.dimensionsOf(cell))
        if (arena.textOf(edge.dim) == name)
          return arena.linked(cell, edge.dim, zigzag::DimVector::POS);
      return std::nullopt;
    };
    struct Axis {
      zigzag::DimRef dim;
      zigzag::DimVector way;
      std::size_t extent;
    };
    std::vector<Axis> axes;
    for (auto at = along(value->root, "d.mesh.axes"); at;
         at      = along(*at, "d.mesh.axes")) {
      const auto dim    = along(*at, "d.mesh.axis");
      const auto way    = along(*at, "d.mesh.direction");
      const auto extent = along(*at, "d.mesh.extent");
      if (!dim) return {.how = How::Broken, .text = "an axis is missing"};
      axes.push_back({.dim    = *dim,
                      .way    = way && !arena.asBool(*way).value_or(true)
                                    ? zigzag::DimVector::NEG
                                    : zigzag::DimVector::POS,
                      .extent = extent ? static_cast<std::size_t>(
                                             arena.asInt64(*extent).value_or(0))
                                       : 0});
    }
    Shape shape;
    for (const auto &axis : axes) shape.push_back(axis.extent);
    std::vector<std::string> cells;
    if (roots->empty())
      return {.how = How::Answered, .text = text(shape, cells)};
    // An extent that the wire leaves out runs to the end of its rank.
    for (std::size_t i = 0; i < axes.size(); ++i) {
      if (axes[i].extent != 0) continue;
      auto at = std::optional{roots->front()};
      for (; at && axes[i].extent < 10'000; ++axes[i].extent)
        at = arena.linked(*at, axes[i].dim, axes[i].way);
      shape[i] = axes[i].extent;
    }
    const std::function<void(std::optional<zigzag::CellRef>, std::size_t)>
        walk = [&](std::optional<zigzag::CellRef> at, const std::size_t axis) {
          if (!at) {
            cells.emplace_back("?");
            return;
          }
          if (axis == axes.size()) {
            cells.push_back(cellText(arena, *at));
            return;
          }
          for (std::size_t i = 0; i < axes[axis].extent; ++i) {
            walk(at, axis + 1);
            if (at) at = arena.linked(*at, axes[axis].dim, axes[axis].way);
          }
        };
    walk(roots->front(), 0);
    return {.how = How::Answered, .text = text(shape, cells)};
  } catch (const std::exception &error) {
    return {.how = How::Broken, .text = error.what()};
  }
}

std::optional<Node> plainer(const Node &node) {
  static const std::set<std::string_view> kKeep{"program", "set", "int",
                                                "function"};
  if (kKeep.contains(node.kind)) return std::nullopt;
  if (node.kind == "strand" && node.kids.size() > 2)
    return with("strand", {number(1), number(2)});
  return number(1);
}

} // namespace

const Language &vpl() {
  static const Language kVpl{
      .name     = "vpl",
      .generate = [](Choices &choices) { return Maker{choices}.program(); },
      .sourceOf = [](const Node &node) { return written(node); },
      .expectedOf =
          [](const Node &program) -> std::expected<Answer, std::string> {
        try {
          return Answer{.text = Model{program}.run()};
        } catch (const NoAnswer &none) {
          return std::unexpected(none.why);
        }
      },
      .routes  = {{"engine", runEngine}, {"mesh", runMesh}},
      .plain   = {"program", "int", "strand", "var", "set"},
      .plainer = plainer,
      .found   = vplFound(),
      .missing = vplMissing(),
      .comment = "⍝",
  };
  return kVpl;
}

} // namespace xanadu::fuzz
