/**
 * @file vql.cpp
 * @brief The VQL fuzzer: queries that build a few ranks and read them, and a
 *        model of design/vql-query-language.md over plain linked cells.
 */
#include "frame.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <exception>
#include <format>
#include <map>
#include <memory>
#include <set>
#include <variant>

#include "common/xanadu/vortex/mesh_evaluator.hpp"
#include "common/xanadu/vortex/result_text.hpp"
#include "common/xanadu/vortex/vortex_core.hpp"
#include "common/xanadu/vql/vql_engine.hpp"
#include "found.hpp"

namespace xanadu::fuzz {
namespace {

// -- The kinds, and their kids
// ----------------------------------------------------
//
// program      def*, statements
// def          a param, a value, and maybe a param with its default; `name`
// recurs       a param, a number: the sum from the argument down to it
// param        `name`, its type in `number`: 0 none, 1 Int, 2 String, 3 Cell
// query        clauses, then return or choose
// for, let     a path or a value; `name`
// let-lambda   a value of the name `x`; `name`
// sort         a value of the name `x`: puts a rank in its order; `name`
// filter       a condition
// return       values
// choose       a condition, return, return
// weave        a path that makes something
// path         home, var, context or relative, then steps
// home, var, context, relative
// walk         places, conditions, a clamp; `name` is the signed dimension
// head, tail, rank, from   where on the rank a walk acts
// make         words; `name`
// make-last, make-both, make-keep   the same, by what it hands on
// link         a value; `name`: a new cell on that rank, the path stays
// invoke       values after the first; `name`: a function of each cell
// where        a condition, on a step
// clamp        one or two `int`
// int, text, plus, count, first-of
// call         values; `name`
// apply        a value; `name`: a call of a name that holds a function
// lazy         a value
// any-of, all-of, none-of   a path, a condition on the context
// compare-op   left, right
// exists       a path
// and, or, not
// shape        has, lacks, holds, linked
// has, lacks   `name`
// holds        a literal or a shape; `name`
// linked       `{*}`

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

// -- Making a program
// -------------------------------------------------------------

/// What a name holds: cells with a word or a number, or a number.
enum class Holds : std::uint8_t { Words, Numbers, Single };

class Maker {
public:
  explicit Maker(Choices &choices) : c_(choices) {}

  Node program() {
    Kids kids;
    if (c_.uses("definition", 40)) {
      const auto count = 1 + c_.below(2);
      for (std::size_t i = 0; i < count; ++i) kids.push_back(definition(i));
    }
    // A rank of words from home, some with a tag, a number or both.
    kids.push_back(
        with("weave", {with("path", {leaf("home"), words("+d.i")})}));
    if (c_.uses("second rank", 40))
      kids.push_back(
          with("weave", {with("path", {leaf("home"), words("+d.j")})}));
    for (auto left = 1 + c_.below(3); left > 0; --left) {
      Node walk = with("walk", {}, "+d.i");
      if (c_.chance(70)) walk.kids.push_back(with("where", {condition(1)}));
      Node to =
          c_.chance(50) ? with("link", {number()}, "+d.n") : words("+d.t");
      kids.push_back(with("weave", {with("path", {leaf("home"), std::move(walk),
                                                  std::move(to)})}));
    }
    if (c_.uses("sort")) {
      Node key = leaf("var", "x");
      if (c_.chance(50))
        key =
            with("count",
                 {with("path", {leaf("var", "x"), with("walk", {}, "+d.t")})});
      kids.push_back(with("sort", {std::move(key)}, "+d.i"));
    }
    for (auto left = 1 + c_.below(2); left > 0; --left) kids.push_back(query());
    return with("program", std::move(kids));
  }

private:
  Node word() {
    static constexpr std::array<std::string_view, 5> kWords{"a", "b", "c", "ab",
                                                            "x y"};
    return leaf("text", std::string{c_.of(kWords)});
  }
  Node number() {
    return leaf("int", {},
                static_cast<std::int64_t>(c_.below(7)) -
                    (c_.uses("negative number") ? 3 : 0));
  }
  Node words(const std::string &dim) {
    Kids kids;
    for (auto left = 1 + c_.below(3); left > 0; --left) kids.push_back(word());
    std::string_view kind = "make";
    if (c_.uses("yield") && c_.chance(60)) {
      static constexpr std::array<std::string_view, 3> kKinds{
          "make-last", "make-both", "make-keep"};
      kind = c_.of(kKinds);
    }
    return with(kind, std::move(kids), dim);
  }

  Node definition(const std::size_t which) {
    const auto name = std::format("f{}", which);
    Node param      = leaf("param", "x", 0);
    Node body       = leaf("var", "x");
    if (c_.uses("recursion", 40) && c_.chance(30)) {
      functions_.push_back(name);
      param.number = 1;
      return with("recurs", {std::move(param), number()}, name);
    }
    switch (c_.below(4)) {
    case 0:
      param.number = c_.uses("types") ? 1 : 0;
      body         = with("plus", {leaf("var", "x"), number()});
      break;
    case 1:
      param.number = c_.uses("types") ? 2 : 0;
      body         = with("plus", {leaf("var", "x"), word()});
      break;
    case 2:
      param.number = c_.uses("types") ? 3 : 0;
      body         = with("path", {leaf("var", "x"), with("walk", {}, "+d.t")});
      break;
    default:
      body = with("count",
                  {with("path", {leaf("var", "x"), with("walk", {}, "+d.i")})});
      break;
    }
    functions_.push_back(name);
    Kids kids{std::move(param), std::move(body)};
    if (kids[1].kind == "plus" && c_.uses("default argument") &&
        c_.chance(60)) {
      kids.push_back(with("param", {std::move(kids[1].kids[1])}, "y"));
      kids[1].kids[1] = leaf("var", "y");
    }
    return with("def", std::move(kids), name);
  }

  /// What a function makes of its argument, the name `x`.
  Node made() {
    switch (c_.below(3)) {
    case 0:
      return with("plus", {leaf("var", "x"), number()});
    case 1:
      return with("path", {leaf("var", "x"), with("walk", {}, dimension())});
    default:
      return with("count", {with("path", {leaf("var", "x"),
                                          with("walk", {}, dimension())})});
    }
  }

  std::string dimension() {
    static constexpr std::array<std::string_view, 4> kDims{"d.i", "d.t", "d.n",
                                                           "d.j"};
    const auto dim =
        std::string{kDims[c_.below(c_.uses("second rank", 40) ? 4 : 3)]};
    if (c_.uses("backward") && c_.chance(25)) return "-" + dim;
    if (c_.uses("both ways") && c_.chance(25)) return "~" + dim;
    return "+" + dim;
  }

  Node walk(const int depth) {
    Node made = with("walk", {}, dimension());
    if (c_.uses("placement") && c_.chance(40)) {
      static constexpr std::array<std::string_view, 4> kPlaces{"head", "tail",
                                                               "rank", "from"};
      made.kids.push_back(leaf(c_.of(kPlaces)));
    }
    if (c_.chance(35)) made.kids.push_back(with("where", {condition(depth)}));
    if (c_.uses("shape") && c_.chance(35))
      made.kids.push_back(with("where", {shape()}));
    if (c_.uses("clamp", 40) && c_.chance(40)) {
      const auto at = [&] {
        const auto n = 1 + static_cast<std::int64_t>(c_.below(3));
        return leaf("int", {}, c_.chance(30) ? -n : n);
      };
      made.kids.push_back(c_.chance(60) ? with("clamp", {at()})
                                        : with("clamp", {at(), at()}));
    }
    return made;
  }

  Node shape() {
    Kids kids;
    if (c_.chance(15)) return with("shape", {leaf("linked")});
    for (auto left = 1 + c_.below(2); left > 0; --left) {
      auto dim = dimension();
      if (dim[0] == '~') dim[0] = '+';
      switch (c_.below(3)) {
      case 0:
        kids.push_back(leaf("has", dim));
        break;
      case 1:
        kids.push_back(leaf("lacks", dim));
        break;
      default:
        if (c_.uses("nested shape") && c_.chance(50)) {
          kids.push_back(
              with("holds",
                   {with("shape", {leaf(c_.chance(60) ? "has" : "lacks",
                                        c_.chance(50) ? "+d.t" : "+d.n")})},
                   dim));
          break;
        }
        kids.push_back(
            with("holds", {dim.ends_with("n") ? number() : word()}, dim));
        break;
      }
    }
    return with("shape", std::move(kids));
  }

  Node path(const int depth, const std::string_view from = "home") {
    Kids kids;
    if (from == "home" && !names_.empty() && c_.chance(40))
      kids.push_back(leaf("var", c_.of(names_)));
    else
      kids.push_back(leaf(from));
    if (kids[0].kind == "home") {
      Node first = walk(depth);
      first.name =
          c_.uses("second rank", 40) && c_.chance(40) ? "+d.j" : "+d.i";
      kids.push_back(std::move(first));
    } else if (from == "relative" || from == "context" || c_.chance(70)) {
      kids.push_back(walk(depth));
    }
    if (from == "home" && depth > 0 && c_.uses("link in a path") &&
        c_.chance(30))
      kids.push_back(
          with("link", {literal()}, c_.chance(50) ? "+d.n" : "+d.t"));
    if (c_.chance(30)) kids.push_back(walk(depth));
    if (!functions_.empty() && c_.uses("mapped function") && c_.chance(30))
      kids.push_back(leaf("invoke", c_.of(functions_)));
    return with("path", std::move(kids));
  }

  Node literal() { return c_.chance(60) ? word() : number(); }

  Node condition(const int depth) {
    if (depth > 0 && c_.uses("logic", 40) && c_.chance(40)) {
      if (c_.chance(30)) return with("not", {condition(depth - 1)});
      return with(c_.chance(50) ? "and" : "or",
                  {condition(depth - 1), condition(depth - 1)});
    }
    static constexpr std::array<std::string_view, 6> kOps{"=", "!=", "<",
                                                          ">", "<=", ">="};
    if (c_.uses("existence", 40) && c_.chance(35))
      return with("exists", {path(0, "relative")});
    Node left = leaf("context");
    if (c_.chance(40)) left = path(0, "relative");
    return with("compare-op",
                {std::move(left), c_.uses("stream compared") && c_.chance(40)
                                      ? path(0)
                                      : literal()},
                std::string{c_.of(kOps)});
  }

  /// A condition on a name, where there is no context.
  Node test(const std::string &name) {
    static constexpr std::array<std::string_view, 6> kOps{"=", "!=", "<",
                                                          ">", "<=", ">="};
    Node left = leaf("var", name);
    if (c_.chance(40))
      left = with("path", {leaf("var", name),
                           with("walk", {}, c_.chance(50) ? "+d.t" : "+d.n")});
    if (c_.uses("existence", 40) && c_.chance(30))
      return with("exists", {std::move(left)});
    Node made = with("compare-op", {std::move(left), literal()},
                     std::string{c_.of(kOps)});
    if (c_.uses("logic", 40) && c_.chance(30))
      return with(c_.chance(50) ? "and" : "or", {std::move(made), test(name)});
    return made;
  }

  /// A single number or word.
  Node scalar(const int depth) {
    if (!lambdas_.empty() && c_.chance(40))
      return with("apply", {c_.chance(50) ? number() : path(0)},
                  c_.of(lambdas_));
    switch (c_.below(6)) {
    case 0:
      if (c_.uses("first") && c_.chance(40)) return with("first-of", {path(1)});
      if (c_.uses("count", 40)) return with("count", {path(1)});
      break;
    case 1:
      if (c_.uses("quantifier", 40)) {
        static constexpr std::array<std::string_view, 3> kWays{
            "any-of", "all-of", "none-of"};
        return with(c_.of(kWays), {path(1), condition(0)});
      }
      break;
    case 2:
      if (depth > 0 && c_.uses("sum", 50))
        return with("plus", {scalar(depth - 1), number()});
      break;
    case 3:
      if (!functions_.empty() && c_.chance(60))
        return with("call", {c_.chance(50) ? number() : word()},
                    c_.of(functions_));
      break;
    case 4:
      if (c_.uses("lazy")) return with("lazy", {number()});
      break;
    default:
      break;
    }
    return literal();
  }

  Node returned() {
    Kids kids;
    for (auto left = 1 + c_.below(c_.uses("several results") ? 2 : 1); left > 0;
         --left)
      kids.push_back(c_.chance(60) ? path(1) : scalar(2));
    return with("return", std::move(kids));
  }

  Node query() {
    const auto before = names_;
    lambdas_.clear();
    if (c_.chance(35)) {
      Node made = path(1);
      if (made.kids.size() > 1 || made.kids[0].kind == "home") return made;
    }
    Kids kids;
    std::string last;
    if (c_.uses("lambda")) {
      const auto name = std::format("g{}", next_++);
      kids.push_back(with("let-lambda", {made()}, name));
      lambdas_.push_back(name);
    }
    for (auto left = c_.below(3); left > 0; --left) {
      const auto name = std::format("v{}", next_++);
      if (c_.chance(65)) {
        kids.push_back(with("for", {path(1)}, name));
      } else {
        kids.push_back(
            with("let",
                 {c_.chance(60) ? path(1) : with("plus", {number(), number()})},
                 name));
      }
      names_.push_back(name);
      last = name;
    }
    if (!last.empty() && c_.uses("filter", 40))
      kids.push_back(with("filter", {test(last)}));
    if (!last.empty() && c_.uses("choose", 40) && c_.chance(50))
      kids.push_back(with("choose", {test(last), returned(), returned()}));
    else
      kids.push_back(returned());
    names_ = before;
    return with("query", std::move(kids));
  }

  Choices &c_;
  std::vector<std::string> names_;
  std::vector<std::string> functions_;
  std::vector<std::string> lambdas_;
  int next_{0};
};

// -- Writing it
// -------------------------------------------------------------------

std::string written(const Node &node);

std::string joined(const Kids &kids, const std::string_view between,
                   const std::size_t from = 0) {
  std::string out;
  for (std::size_t i = from; i < kids.size(); ++i)
    out += (i == from ? "" : std::string{between}) + written(kids[i]);
  return out;
}

/// @p node as a value of `return`, which is in brackets if it is no path.
std::string item(const Node &node) {
  return node.kind == "path" || node.kind == "var" || node.kind == "context"
             ? written(node)
             : "(" + written(node) + ")";
}

std::string written(const Node &node) {
  const auto &k  = node.kind;
  const auto kid = [&](const std::size_t i) {
    return i < node.kids.size() ? written(node.kids[i]) : std::string{"##"};
  };
  if (k == "program") return joined(node.kids, ";\n") + "\n";
  if (k == "def")
    return "def " + node.name + "(" + kid(0) +
           (node.kids.size() > 2 ? ", " + kid(2) : "") + ") := " + kid(1);
  if (k == "let-lambda") return "let $" + node.name + " := \\($x) " + kid(0);
  if (k == "apply") return "$" + node.name + "(" + kid(0) + ")";
  if (k == "sort")
    return "sort_into(##/" + node.name + ", by: \\($x) " + kid(0) + ")";
  if (k == "recurs")
    return "def " + node.name + "(" + kid(0) + ") := { if $x <= " + kid(1) +
           " return ($x) else return ($x + " + node.name + "($x + -1)) }";
  if (k == "param") {
    static constexpr std::array<std::string_view, 4> kTypes{
        "", ": Int", ": String", ": Cell"};
    return "$" + node.name +
           std::string{kTypes[static_cast<std::size_t>(node.number) % 4]} +
           (node.kids.empty() ? "" : " := " + kid(0));
  }
  if (k == "query") return joined(node.kids, " ");
  if (k == "for") return "for $" + node.name + " in " + kid(0);
  if (k == "let") return "let $" + node.name + " := " + kid(0);
  if (k == "filter") return "where " + kid(0);
  if (k == "return") {
    std::string out;
    for (const auto &each : node.kids)
      out += (out.empty() ? "" : ", ") + item(each);
    return "return " + out;
  }
  if (k == "choose") return "if " + kid(0) + " " + kid(1) + " else " + kid(2);
  if (k == "weave") return kid(0);
  if (k == "path") {
    std::string out;
    for (const auto &part : node.kids) {
      const auto step = written(part);
      out += out.empty() ? step : "/" + step;
    }
    return out;
  }
  if (k == "home") return "##";
  if (k == "var") return "$" + node.name;
  if (k == "context" || k == "relative") return ".";
  if (k == "walk") {
    std::string out = node.name;
    for (const auto &part : node.kids) out += written(part);
    return out;
  }
  if (k == "head" || k == "tail" || k == "rank" || k == "from")
    return "::" + std::string{k};
  if (k.starts_with("make")) {
    std::string out = node.name;
    for (const auto &word : node.kids) out += "%" + written(word);
    return out + (k == "make-last"   ? "!last"
                  : k == "make-both" ? "!both"
                  : k == "make-keep" ? "!keep"
                                     : "");
  }
  if (k == "link") return node.name + " => " + kid(0);
  if (k == "invoke") return node.name + "()";
  if (k == "where") return "[" + kid(0) + "]";
  if (k == "clamp") return "[" + joined(node.kids, ", ") + "]";
  if (k == "int") return std::to_string(node.number);
  if (k == "text") return '"' + node.name + '"';
  if (k == "plus") return kid(0) + " + " + kid(1);
  if (k == "count") return "count(" + kid(0) + ")";
  if (k == "first-of") return "first(" + kid(0) + ")";
  if (k == "call") return node.name + "(" + joined(node.kids, ", ") + ")";
  if (k == "lazy") return "lazy(" + kid(0) + ")";
  if (k == "any-of") return "any(" + kid(0) + ", " + kid(1) + ")";
  if (k == "all-of") return "all(" + kid(0) + ", " + kid(1) + ")";
  if (k == "none-of") return "none(" + kid(0) + ", " + kid(1) + ")";
  if (k == "compare-op") {
    // `## >` would be read as `##>`, the master of the origin.
    const auto left = kid(0);
    auto right      = kid(1);
    // Nor can what follows a lone `>` begin with one: see found.cpp.
    if (node.name == ">" && right.starts_with("##")) right = "(" + right + ")";
    return (left == "##" ? "(##)" : left) + " " + node.name + " " + right;
  }
  if (k == "exists") return kid(0);
  if (k == "and" || k == "or") {
    // `and` binds tighter than `or`, and `not` than both.
    const auto side = [&](const std::size_t i) {
      const bool bracket =
          i < node.kids.size() &&
          (node.kids[i].kind == "or" ||
           (node.kids[i].kind == "and" && k == "and" && i == 1));
      return bracket ? "(" + kid(i) + ")" : kid(i);
    };
    return side(0) + " " + std::string{k} + " " + side(1);
  }
  if (k == "not")
    return !node.kids.empty() &&
                   (node.kids[0].kind == "and" || node.kids[0].kind == "or" ||
                    node.kids[0].kind == "not")
               ? "not (" + kid(0) + ")"
               : "not " + kid(0);
  if (k == "shape") return "{ " + joined(node.kids, ", ") + " }";
  if (k == "has") return node.name;
  if (k == "lacks") return "!" + node.name;
  if (k == "holds") return node.name + ": " + kid(0);
  if (k == "linked") return "*";
  return "?";
}

// -- What it is to do
// -------------------------------------------------------------

struct NoAnswer {
  std::string why;
};
struct Failure {
  std::string what;
};

using Scalar = std::variant<std::int64_t, std::string, bool>;

struct Cell {
  Scalar value;
  /// By the dimension's name: the cell before it and the cell after it.
  std::map<std::string, std::array<Cell *, 2>> links;
};
using Cells = std::vector<Cell *>;

class Model {
public:
  explicit Model(const Node &program) : program_(program) {}

  /// Whether every part of a walk is one a walk may have, also in a condition
  /// that is never tried.
  static void check(const Node &node) {
    static const std::set<std::string_view> kWalk{"where", "clamp", "head",
                                                  "tail",  "rank",  "from"};
    static const std::set<std::string_view> kSteps{
        "walk",      "make", "make-last", "make-both",
        "make-keep", "link", "invoke"};
    static const std::set<std::string_view> kStarts{"home", "var", "context",
                                                    "relative"};
    for (std::size_t i = 0; i < node.kids.size(); ++i) {
      const auto &part = node.kids[i];
      if ((node.kind == "walk" && !kWalk.contains(part.kind)) ||
          (node.kind == "path" &&
           !(i == 0 ? kStarts : kSteps).contains(part.kind)) ||
          (node.kind != "path" && part.kind == "relative") ||
          (node.kind == "invoke"))
        throw NoAnswer{"a part is out of place"};
      check(part);
    }
  }

  Answer run() {
    check(program_);
    home_ = make(std::string{"home"});
    Cells last;
    bool any = false;
    try {
      for (const auto &part : program_.kids) {
        if (part.kind == "recurs") {
          if (part.kids.size() != 2 || part.kids[0].kind != "param" ||
              part.kids[0].name != "x" || part.kids[0].number != 1 ||
              part.kids[1].kind != "int")
            throw NoAnswer{"a part is missing"};
          functions_[part.name] = &part;
          continue;
        }
        if (part.kind == "def") {
          if (part.kids.size() < 2 || part.kids[0].kind != "param" ||
              !part.kids[0].kids.empty() ||
              (part.kids.size() > 2 && part.kids[2].kind != "param"))
            throw NoAnswer{"a part is missing"};
          functions_[part.name] = &part;
          continue;
        }
        any = true;
        // The last statement's cells are the answer.
        last.clear();
        if (part.kind == "weave")
          last = path(kid(part, 0), {});
        else if (part.kind == "path")
          last = path(part, {});
        else if (part.kind == "sort")
          last = sorted(part);
        else if (part.kind == "query")
          query(part, 0, last);
        else
          throw NoAnswer{"a part is out of place"};
      }
    } catch (const Failure &) {
      return {.text = {}, .fails = true};
    }
    if (!any) throw NoAnswer{"nothing to do"};
    std::string out;
    for (const auto *cell : last)
      out += (out.empty() ? "" : "\n") + text(cell->value);
    return {.text = last.empty() ? "(nothing)" : out};
  }

private:
  static const Node &kid(const Node &node, const std::size_t i) {
    if (i >= node.kids.size()) throw NoAnswer{"a part is missing"};
    return node.kids[i];
  }
  static std::string text(const Scalar &value) {
    if (const auto *n = std::get_if<std::int64_t>(&value))
      return std::to_string(*n);
    if (const auto *b = std::get_if<bool>(&value)) return *b ? "true" : "false";
    return std::get<std::string>(value);
  }
  Cell *make(Scalar value) {
    if (all_.size() > 2'000) throw NoAnswer{"too many cells"};
    all_.push_back(std::make_unique<Cell>(Cell{std::move(value), {}}));
    return all_.back().get();
  }
  static Cell *next(const Cell *cell, const std::string &dim,
                    const bool after) {
    const auto found = cell->links.find(dim);
    return found == cell->links.end() ? nullptr : found->second[after ? 1 : 0];
  }

  // -- Steps

  struct Way {
    std::string dim;
    bool after;
  };
  static Way wayOf(const std::string &name) {
    if (name.size() < 4 || (name[0] != '+' && name[0] != '-' && name[0] != '~'))
      throw NoAnswer{"no dimension"};
    return {.dim = name.substr(1), .after = name[0] == '+'};
  }

  static Cell *end(Cell *cell, const std::string &dim, const bool after) {
    auto *at = cell;
    while (auto *more = next(at, dim, after)) {
      if (more == cell) throw NoAnswer{"a rank that goes round"};
      at = more;
    }
    return at;
  }

  Cells walked(const Node &step, const Cells &from) {
    const auto [dim, after] = wayOf(step.name);
    const bool both         = step.name[0] == '~';
    Cells out;
    std::string_view place = "from";
    for (const auto &part : step.kids) {
      if (part.kind == "where" || part.kind == "clamp") continue;
      if (part.kind != "head" && part.kind != "tail" && part.kind != "rank" &&
          part.kind != "from")
        throw NoAnswer{"a part is out of place"};
      place = part.kind;
    }
    for (auto *cell : from) {
      if (both && place != "from") throw NoAnswer{"a place on both sides"};
      if (both) {
        // The cells after the context, and then those before it.
        for (const bool way : {true, false})
          for (auto *at = next(cell, dim, way); at != nullptr && at != cell;
               at       = next(at, dim, way))
            out.push_back(at);
        continue;
      }
      if (place == "from") {
        for (auto *at = next(cell, dim, after); at != nullptr && at != cell;
             at       = next(at, dim, after))
          out.push_back(at);
        continue;
      }
      // Of a cell that is on no such rank the design does not speak.
      if (!cell->links.contains(dim)) throw NoAnswer{"a place on no rank"};
      if (place == "head") {
        out.push_back(end(cell, dim, false));
      } else if (place == "tail") {
        out.push_back(end(cell, dim, true));
      } else {
        for (auto *at = end(cell, dim, !after); at != nullptr;
             at       = next(at, dim, after))
          out.push_back(at);
      }
    }
    // Each condition in turn, and then the clamp on what is left.
    for (const auto &part : step.kids) {
      if (part.kind != "where") continue;
      Cells kept;
      for (auto *cell : out)
        if (holds(kid(part, 0), cell)) kept.push_back(cell);
      out = std::move(kept);
    }
    for (const auto &part : step.kids) {
      if (part.kind != "clamp") continue;
      // A number beyond either end stands for that end, as the repository's
      // own tests have it (vql_stream_parity_test.cpp reads `[99]`).
      const auto size = static_cast<std::int64_t>(out.size());
      const auto at   = [&](const Node &n) {
        if (n.kind != "int" || n.number == 0) throw NoAnswer{"no such place"};
        return std::clamp<std::int64_t>(n.number < 0 ? size + n.number + 1
                                                       : n.number,
                                        1, std::max<std::int64_t>(size, 1));
      };
      const auto first = at(kid(part, 0));
      const auto last  = part.kids.size() > 1 ? at(part.kids[1]) : first;
      Cells kept;
      for (auto i = first; i <= last && i <= size; ++i)
        kept.push_back(out[static_cast<std::size_t>(i - 1)]);
      out = std::move(kept);
    }
    return out;
  }

  Cells made(const Node &step, const Cells &from) {
    const auto [dim, after] = wayOf(step.name);
    if (!after || step.kids.empty()) throw NoAnswer{"nothing is made"};
    Cells fresh;
    for (auto *cell : from) {
      auto *tail = end(cell, dim, true);
      for (const auto &word : step.kids) {
        // What stands after `%` is the text of the new cell.
        if (word.kind != "text") throw NoAnswer{"a word is wanted"};
        auto *added          = make(word.name);
        tail->links[dim][1]  = added;
        added->links[dim][0] = tail;
        tail                 = added;
        fresh.push_back(added);
      }
    }
    if (step.kind == "make-keep") return from;
    if (step.kind == "make-last")
      return fresh.empty() ? Cells{} : Cells{fresh.back()};
    if (step.kind == "make-both") {
      auto out = from;
      out.insert(out.end(), fresh.begin(), fresh.end());
      return out;
    }
    return fresh;
  }

  Cells path(const Node &node, const std::optional<Cell *> &context) {
    if (node.kind != "path") throw NoAnswer{"a path is wanted"};
    if (++steps_ > 5'000) throw NoAnswer{"it runs too long"};
    const auto &start = kid(node, 0);
    Cells at;
    if (start.kind == "home") {
      at = {home_};
    } else if (start.kind == "var") {
      at = named(start.name);
    } else if ((start.kind == "context" || start.kind == "relative") &&
               context) {
      if (node.kids.size() < 2 && start.kind == "relative")
        throw NoAnswer{"a path of nothing"};
      at = {*context};
    } else {
      throw NoAnswer{"a path from nowhere"};
    }
    for (std::size_t i = 1; i < node.kids.size(); ++i) {
      const auto &step = node.kids[i];
      if (step.kind == "walk") {
        at = walked(step, at);
      } else if (step.kind.starts_with("make")) {
        at = made(step, at);
      } else if (step.kind == "link") {
        const auto [dim, after] = wayOf(step.name);
        if (!after) throw NoAnswer{"a link before"};
        Cells fresh;
        for (auto *cell : at) {
          const auto &value = kid(step, 0);
          if (value.kind != "int" && value.kind != "text")
            throw NoAnswer{"a literal is wanted"};
          auto *tail           = end(cell, dim, true);
          auto *added          = make(literal(value));
          tail->links[dim][1]  = added;
          added->links[dim][0] = tail;
          fresh.push_back(added);
        }
        // "Keeping the evaluation context anchored to the left-hand subject."
        if (asBuilt("arrow moves on")) at = std::move(fresh);
      } else if (step.kind == "invoke") {
        if (!step.kids.empty()) throw NoAnswer{"a part too many"};
        Cells out;
        for (auto *cell : at) {
          const auto one = called(step.name, {{cell}}, true);
          out.insert(out.end(), one.begin(), one.end());
        }
        at = std::move(out);
      } else {
        throw NoAnswer{"a part is out of place"};
      }
    }
    return at;
  }

  /// The cells of a rank from home in the order of their keys; those of one
  /// key keep theirs.
  Cells sorted(const Node &node) {
    const auto [dim, after] = wayOf(node.name);
    Cells cells;
    for (auto *at = next(home_, dim, true); at != nullptr;
         at       = next(at, dim, true))
      cells.push_back(at);
    std::vector<std::pair<Scalar, Cell *>> keyed;
    for (auto *cell : cells) {
      const auto key = applied(kid(node, 0), {cell});
      if (key.size() != 1) throw Failure{"a key that is no single value"};
      if (!keyed.empty() && keyed[0].first.index() != key[0]->value.index())
        throw NoAnswer{"keys of two types"};
      keyed.emplace_back(key[0]->value, cell);
    }
    std::ranges::stable_sort(keyed, {},
                             [](const auto &each) { return each.first; });
    auto *tail = home_;
    cells.clear();
    for (const auto &each : keyed) {
      tail->links[dim][1]        = each.second;
      each.second->links[dim][0] = tail;
      each.second->links[dim][1] = nullptr;
      tail                       = each.second;
      cells.push_back(tail);
    }
    return cells;
  }

  /// @p body with the name `x` for @p actual, and no other.
  Cells applied(const Node &body, const Cells &actual) {
    const auto before = names_;
    names_["x"]       = actual;
    auto out          = value(body, std::nullopt);
    names_            = before;
    return out;
  }

  // -- Values

  static Scalar literal(const Node &node) {
    if (node.kind == "int") return node.number;
    if (node.kind == "text") return node.name;
    throw NoAnswer{"a literal is wanted"};
  }
  Cells named(const std::string &name) {
    const auto found = names_.find(name);
    if (found == names_.end()) throw NoAnswer{"an unknown name"};
    return found->second;
  }

  static std::optional<std::int64_t> numberOf(const Scalar &value) {
    if (const auto *n = std::get_if<std::int64_t>(&value)) return *n;
    const auto *word = std::get_if<std::string>(&value);
    if (word == nullptr || word->empty()) return std::nullopt;
    std::int64_t n = 0;
    const auto done =
        std::from_chars(word->data(), word->data() + word->size(), n);
    return done.ec == std::errc{} && done.ptr == word->data() + word->size()
               ? std::optional{n}
               : std::nullopt;
  }

  Cells value(const Node &node, const std::optional<Cell *> &context) {
    if (++steps_ > 5'000) throw NoAnswer{"it runs too long"};
    const auto &k = node.kind;
    if (k == "int" || k == "text") return {make(literal(node))};
    if (k == "path") return path(node, context);
    if (k == "var") return named(node.name);
    if (k == "context") {
      if (!context) throw NoAnswer{"no context"};
      return {*context};
    }
    if (k == "lazy") return value(kid(node, 0), context);
    if (k == "count")
      return {
          make(static_cast<std::int64_t>(path(kid(node, 0), context).size()))};
    if (k == "first-of") {
      const auto some = path(kid(node, 0), context);
      return some.empty() ? Cells{} : Cells{some.front()};
    }
    if (k == "plus") {
      const auto left  = value(kid(node, 0), context);
      const auto right = value(kid(node, 1), context);
      if (left.size() != 1 || right.size() != 1) throw Failure{"cardinality"};
      const auto &a = left[0]->value;
      const auto &b = right[0]->value;
      if (std::holds_alternative<std::int64_t>(a) &&
          std::holds_alternative<std::int64_t>(b))
        return {make(std::get<std::int64_t>(a) + std::get<std::int64_t>(b))};
      if (std::holds_alternative<std::string>(a) &&
          std::holds_alternative<std::string>(b))
        return {make(std::get<std::string>(a) + std::get<std::string>(b))};
      throw Failure{"a sum of a text and a number"};
    }
    if (k == "any-of" || k == "all-of" || k == "none-of") {
      bool any = false;
      bool all = true;
      for (auto *cell : path(kid(node, 0), context)) {
        const bool one = holds(kid(node, 1), cell);
        any            = any || one;
        all            = all && one;
        // The first that decides is the last to be tried.
        if (k == "all-of" ? !all : any) break;
      }
      const bool found = k == "any-of" ? any : k == "all-of" ? all : !any;
      // As built, every turn of a loop writes the same cell.
      if (asBuilt("quantifier cell")) {
        auto *&cell = shared_[&node];
        if (cell == nullptr) cell = make(found);
        cell->value = found;
        return {cell};
      }
      return {make(found)};
    }
    if (k == "apply") {
      const auto found = lambdas_.find(node.name);
      if (found == lambdas_.end()) throw NoAnswer{"an unknown name"};
      return applied(kid(*found->second, 0), value(kid(node, 0), context));
    }
    if (k == "call") {
      std::vector<Cells> given;
      for (const auto &each : node.kids) given.push_back(value(each, context));
      return called(node.name, given, false);
    }
    throw NoAnswer{"a part is out of place"};
  }

  Cells called(const std::string &name, const std::vector<Cells> &given,
               const bool) {
    const auto found = functions_.find(name);
    if (found == functions_.end()) throw NoAnswer{"an unknown function"};
    const auto &param = found->second->kids[0];
    if (given.empty() || ++depth_ > 20 ||
        given.size() > (found->second->kids.size() > 2 ? 2 : 1))
      throw NoAnswer{"a call of that"};
    const auto &actual = given[0];
    // A cell that is not of the parameter's type makes the call match nothing.
    if (param.number != 0) {
      const bool fits =
          actual.size() == 1 &&
          (param.number == 3 ||
           (param.number == 1
                ? numberOf(actual[0]->value).has_value()
                : std::holds_alternative<std::string>(actual[0]->value)));
      if (!fits) {
        --depth_;
        return {};
      }
    }
    if (found->second->kind == "recurs") {
      --depth_;
      const auto *number = std::get_if<std::int64_t>(&actual[0]->value);
      if (number == nullptr) throw NoAnswer{"a text that is a number"};
      const auto from = found->second->kids[1].number;
      auto sum        = *number;
      for (auto n = *number - 1; *number > from && n >= from; --n) sum += n;
      return {make(sum)};
    }
    const auto before  = names_;
    names_             = {};
    names_[param.name] = actual;
    if (found->second->kids.size() > 2) {
      const auto &other = found->second->kids[2];
      names_[other.name] =
          given.size() > 1 ? given[1] : value(kid(other, 0), std::nullopt);
    }
    const auto &body = found->second->kids[1];
    auto out         = value(body, std::nullopt);
    names_           = before;
    --depth_;
    return out;
  }

  // -- Conditions

  static bool compared(const std::string &op, const Scalar &a,
                       const Scalar &b) {
    const auto x     = numberOf(a);
    const auto y     = numberOf(b);
    const bool texts = std::holds_alternative<std::string>(a) &&
                       std::holds_alternative<std::string>(b);
    if (x && y && texts) throw NoAnswer{"two texts that are numbers"};
    const auto by = [&](const auto &l, const auto &r) {
      if (op == "=") return l == r;
      if (op == "!=") return l != r;
      if (op == "<") return l < r;
      if (op == ">") return l > r;
      if (op == "<=") return l <= r;
      if (op == ">=") return l >= r;
      throw NoAnswer{"no such comparison"};
    };
    return x && y ? by(*x, *y) : by(text(a), text(b));
  }

  bool holds(const Node &node, const std::optional<Cell *> &context) {
    if (++steps_ > 5'000) throw NoAnswer{"it runs too long"};
    const auto &k = node.kind;
    if (k == "and")
      return holds(kid(node, 0), context) && holds(kid(node, 1), context);
    if (k == "or")
      return holds(kid(node, 0), context) || holds(kid(node, 1), context);
    if (k == "not") return !holds(kid(node, 0), context);
    // "A path in boolean position is true when it selects any cell."
    if (k == "exists") {
      const auto &what = kid(node, 0);
      const auto some  = value(what, context);
      // A name alone is read as a value, whose truth is its own.
      if (what.kind == "var" && some.size() == 1 &&
          (text(some[0]->value) == "0" || text(some[0]->value).empty()))
        return false;
      return !some.empty();
    }
    if (k == "compare-op") {
      const auto left  = value(kid(node, 0), context);
      const auto right = value(kid(node, 1), context);
      return std::ranges::any_of(left, [&](const Cell *a) {
        return std::ranges::any_of(right, [&](const Cell *b) {
          return compared(node.name, a->value, b->value);
        });
      });
    }
    if (k == "shape") {
      if (!context || node.kids.empty()) throw NoAnswer{"a shape of nothing"};
      const auto *cell = *context;
      for (const auto &rule : node.kids) {
        if (rule.kind == "linked") {
          if (node.kids.size() > 1) throw NoAnswer{"a wild card in company"};
          bool any = false;
          for (const auto &[dim, ends] : cell->links)
            any = any || ends[0] != nullptr || ends[1] != nullptr;
          if (!any) return false;
          continue;
        }
        const auto [dim, after] = wayOf(rule.name);
        const auto *other       = next(cell, dim, after);
        if (rule.kind == "has" && other == nullptr) return false;
        // What is denied is the dimension, whichever sign it is written with.
        if (rule.kind == "lacks" &&
            (other != nullptr || next(cell, dim, !after) != nullptr))
          return false;
        if (rule.kind == "holds" &&
            (other == nullptr ||
             !(kid(rule, 0).kind == "shape"
                   ? holds(kid(rule, 0), const_cast<Cell *>(other))
                   : compared("=", other->value, literal(kid(rule, 0))))))
          return false;
      }
      return true;
    }
    throw NoAnswer{"a part is out of place"};
  }

  // -- Queries

  void query(const Node &node, const std::size_t at, Cells &out) {
    const auto &clause = kid(node, at);
    if (clause.kind == "for") {
      const auto before = names_;
      for (auto *cell : path(kid(clause, 0), {})) {
        names_[clause.name] = {cell};
        query(node, at + 1, out);
      }
      names_ = before;
      return;
    }
    if (clause.kind == "let") {
      const auto before   = names_;
      names_[clause.name] = value(kid(clause, 0), {});
      query(node, at + 1, out);
      names_ = before;
      return;
    }
    if (clause.kind == "let-lambda") {
      lambdas_[clause.name] = &clause;
      query(node, at + 1, out);
      lambdas_.erase(clause.name);
      return;
    }
    if (clause.kind == "filter") {
      if (at == 0) throw NoAnswer{"a filter of nothing"};
      if (holds(kid(clause, 0), {})) query(node, at + 1, out);
      return;
    }
    if (at + 1 != node.kids.size()) throw NoAnswer{"a part after the end"};
    act(clause, out);
  }
  void act(const Node &node, Cells &out) {
    if (node.kind == "choose") {
      act(kid(node, holds(kid(node, 0), {}) ? 1 : 2), out);
      return;
    }
    if (node.kind != "return" || node.kids.empty())
      throw NoAnswer{"a part is out of place"};
    for (const auto &each : node.kids) {
      const auto some = value(each, {});
      out.insert(out.end(), some.begin(), some.end());
    }
  }

  const Node &program_;
  std::vector<std::unique_ptr<Cell>> all_;
  Cell *home_{nullptr};
  std::map<std::string, Cells> names_;
  std::map<std::string, const Node *> functions_;
  std::map<std::string, const Node *> lambdas_;
  std::map<const Node *, Cell *> shared_;
  std::size_t steps_{0};
  int depth_{0};
};

// -- Running it
// -------------------------------------------------------------------

Ran runEngine(const std::string_view source) {
  using How = Ran::How;
  try {
    zigzag::ArenaManifold arena;
    zigzag::vortex::VortexCore core{arena};
    vql::VQLEngine engine{core};
    const auto cells = engine.tryExecute(source);
    if (!cells) {
      const auto &error = cells.error();
      const auto text   = error.message;
      using Category    = vql::QueryErrorCategory;
      return {.how  = error.category == Category::Unsupported ? How::Refused
                      : error.category == Category::Parse     ? How::Rejected
                                                              : How::Failed,
              .text = text};
    }
    std::string out;
    for (const auto cell : *cells)
      out += (out.empty() ? "" : "\n") + zigzag::vortex::heldText(core, cell);
    return {.how = How::Answered, .text = cells->empty() ? "(nothing)" : out};
  } catch (const std::exception &error) {
    return {.how = How::Broken, .text = error.what()};
  }
}

std::optional<Node> plainer(const Node &node) {
  static const std::set<std::string_view> kConditions{
      "and", "or", "not", "compare-op", "exists", "shape"};
  static const std::set<std::string_view> kValues{
      "plus",   "count",   "call", "lazy",     "any-of",
      "all-of", "none-of", "path", "first-of", "apply"};
  if (kConditions.contains(node.kind))
    return with("compare-op", {leaf("int", {}, 1), leaf("int", {}, 1)}, "=");
  if (node.kind == "path" && node.kids.size() > 2) {
    auto out = node;
    out.kids.resize(2);
    return out;
  }
  if (kValues.contains(node.kind)) return leaf("int", {}, 1);
  if (node.kind == "text" && node.name != "a") return leaf("text", "a");
  return std::nullopt;
}

} // namespace

const Language &vql() {
  static const Language kVql{
      .name     = "vql",
      .generate = [](Choices &choices) { return Maker{choices}.program(); },
      .sourceOf = [](const Node &node) { return written(node); },
      .expectedOf =
          [](const Node &program) -> std::expected<Answer, std::string> {
        try {
          return Model{program}.run();
        } catch (const NoAnswer &none) {
          return std::unexpected(none.why);
        }
      },
      .routes  = {{"engine", runEngine},
                  {"mesh",
                   [](const std::string_view source) {
                    auto ran =
                        runOnMesh(static_cast<int>(
                                      zigzag::vortex::mesh::Frontend::Vquery),
                                   source);
                    if (ran.how == Ran::How::Answered && ran.text.empty())
                      ran.text = "(nothing)";
                    return ran;
                  }}},
      .plain   = {"program", "query", "weave", "path", "home", "walk", "make",
                  "text", "int", "where", "return", "context", "relative", "var",
                  "param", "="},
      .plainer = plainer,
      .found   = vqlFound(),
      .missing = vqlMissing(),
      .copied  = {"arrow moves on", "quantifier cell"},
      .aside   = {},
      .comment = "//",
  };
  return kVql;
}

} // namespace xanadu::fuzz
