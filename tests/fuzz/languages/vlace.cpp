/**
 * @file vlace.cpp
 * @brief The VLACE fuzzer: generated programs, each of one type, and a
 *        call-by-need model of design/vlace-functional-language.md.
 */
#include "frame.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <exception>
#include <format>
#include <functional>
#include <memory>
#include <variant>

#include "common/xanadu/module_host.hpp"
#include "common/xanadu/vlace/driver.hpp"
#include "common/xanadu/vortex/mesh_evaluator.hpp"
#include "found.hpp"

namespace xanadu::fuzz {
namespace {

// -- The kinds, and their kids
// ----------------------------------------------------
//
// program      import?, data*, def*, the expression
// import, data written as `name` says
// def          patterns, the body; `name`
// int, text, letter, half, var, operator (as a function)
// construct    arguments; `name`, True and False too
// list, tuple  elements
// infix-op     left, right; `name`
// backtick     left, right; the function is `name`
// apply        a function, arguments
// if           condition, then, else
// let          a pattern, its value, body
// letrec       its value, body; `name`
// case         a value, alternatives
// alternative  a pattern, a guard?, body
// fn           patterns, body
// record       the two fields of a Point
// update       a record, a value; the field is `name`
// any-pattern, name-pattern, int-pattern, text-pattern,
// construct-pattern, cons-pattern, list-pattern, tuple-pattern,
// record-pattern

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
Node var(std::string name) { return leaf("var", std::move(name)); }
Node infix(std::string op, Node left, Node right) {
  return with("infix-op", {std::move(left), std::move(right)}, std::move(op));
}

constexpr std::string_view kTree{"data Tree = Leaf | Branch Tree Int Tree"};
constexpr std::string_view kPoint{
    "data Point = Point { px :: Int, py :: Int }"};

// -- Making a program
// -------------------------------------------------------------

enum class Type : std::uint8_t {
  Int,
  Bool,
  Text,
  List,
  Tree,
  Pair,
  Point,
  Maybe,
  Float
};

struct Known {
  std::string name;
  Type type;
};
struct Function {
  std::string name;
  std::vector<Type> params;
  Type result;
};

class Maker {
public:
  explicit Maker(Choices &choices) : c_(choices) {}

  Node program() {
    Kids kids;
    if (c_.uses("library", 40)) {
      kids.push_back(leaf("import", "import \"std:fun\""));
      library_ = true;
    }
    if (c_.uses("tree", 40)) {
      kids.push_back(leaf("data", std::string{kTree}));
      tree_ = true;
    }
    if (c_.uses("record")) {
      kids.push_back(leaf("data", std::string{kPoint}));
      point_ = true;
    }
    if (c_.uses("definition", 60)) {
      const auto count = 1 + c_.below(3);
      for (std::size_t i = 0; i < count; ++i) kids.push_back(definition(i));
    }
    if (c_.uses("recursion", 40)) kids.push_back(recursive());
    kids.push_back(value(anyType(), 4));
    return with("program", std::move(kids));
  }

private:
  Type anyType() {
    for (;;) {
      switch (c_.below(10)) {
      case 0:
      case 1:
      case 2:
        return Type::Int;
      case 3:
        return Type::Bool;
      case 4:
      case 5:
        return Type::List;
      case 6:
        if (c_.uses("text", 40)) return Type::Text;
        break;
      case 7:
        if (tree_) return Type::Tree;
        break;
      case 8:
        if (c_.uses("pair", 40)) return Type::Pair;
        break;
      default:
        if (point_ && c_.chance(50)) return Type::Point;
        if (c_.uses("option")) return Type::Maybe;
        if (c_.uses("float")) return Type::Float;
        break;
      }
    }
  }

  Node definition(const std::size_t which) {
    Function made{
        .name = std::format("f{}", which), .params = {}, .result = anyType()};
    const auto count = 1 + c_.below(3);
    Kids kids;
    const auto before = names_;
    for (std::size_t i = 0; i < count; ++i) {
      const auto type = anyType();
      const auto name = std::format("a{}", i);
      made.params.push_back(type);
      if (type == Type::Pair && c_.uses("pattern argument")) {
        kids.push_back(
            with("tuple-pattern", {leaf("name-pattern", name + "l"),
                                   leaf("name-pattern", name + "r")}));
        names_.push_back({name + "l", Type::Int});
        names_.push_back({name + "r", Type::Int});
      } else {
        kids.push_back(leaf("name-pattern", name));
        names_.push_back({name, type});
      }
    }
    kids.push_back(value(made.result, 3));
    names_ = before;
    functions_.push_back(made);
    return with("def", std::move(kids), made.name);
  }

  Node recursive() {
    // Over a list, over a tree, or down to nothing.
    const auto before = names_;
    Function made{.name = "go", .params = {}, .result = Type::Int};
    Node body = number(0);
    if (tree_ && c_.chance(40)) {
      made.params = {Type::Tree};
      names_.push_back({"n", Type::Int});
      Node here = value(Type::Int, 1);
      names_.pop_back();
      body = with(
          "case",
          {var("t"),
           with("alternative",
                {with("construct-pattern", {}, "Leaf"),
                 number(static_cast<std::int64_t>(c_.below(3)))}),
           with("alternative",
                {with("construct-pattern",
                      {leaf("name-pattern", "l"), leaf("name-pattern", "n"),
                       leaf("name-pattern", "r")},
                      "Branch"),
                 infix("+",
                       infix("+", with("apply", {var("go"), var("l")}),
                             std::move(here)),
                       with("apply", {var("go"), var("r")}))})});
      functions_.push_back(made);
      return with("def", {leaf("name-pattern", "t"), std::move(body)}, "go");
    }
    if (c_.chance(50)) {
      made.params = {Type::List};
      made.result = c_.chance(50) ? Type::List : Type::Int;
      names_.push_back({"h", Type::Int});
      Node here = value(Type::Int, 1);
      names_.pop_back();
      Node rest = with("apply", {var("go"), var("t")});
      body =
          with("case",
               {var("xs"),
                with("alternative",
                     {with("list-pattern", {}),
                      made.result == Type::Int ? number(0) : with("list", {})}),
                with("alternative",
                     {with("cons-pattern", {leaf("name-pattern", "h"),
                                            leaf("name-pattern", "t")}),
                      infix(made.result == Type::Int ? "+" : ":",
                            std::move(here), std::move(rest))})});
      functions_.push_back(made);
      return with("def", {leaf("name-pattern", "xs"), std::move(body)}, "go");
    }
    made.params = {Type::Int};
    names_.push_back({"n", Type::Int});
    Node here = value(Type::Int, 1);
    names_    = before;
    body      = with(
        "if",
        {infix("<=", var("n"), number(0)), number(1),
              infix("+", std::move(here),
                    with("apply", {var("go"), infix("-", var("n"), number(1))}))});
    counting_ = true;
    return with("def", {leaf("name-pattern", "n"), std::move(body)}, "go");
  }

  Node literal(const Type type) {
    switch (type) {
    case Type::Int: {
      const auto size = static_cast<std::int64_t>(c_.below(10));
      return number(c_.uses("negative") && c_.chance(15) ? -size : size);
    }
    case Type::Bool:
      return with("construct", {}, c_.chance(50) ? "True" : "False");
    case Type::Text: {
      static constexpr std::array<std::string_view, 4> kTexts{"a", "b", "ab",
                                                              ""};
      return leaf("text", std::string{c_.of(kTexts)});
    }
    case Type::List: {
      Kids kids;
      for (auto left = c_.below(4); left > 0; --left)
        kids.push_back(number(static_cast<std::int64_t>(c_.below(10))));
      return with("list", std::move(kids));
    }
    case Type::Tree:
      return with("construct", {}, "Leaf");
    case Type::Pair:
      return with("tuple", {literal(Type::Int), literal(Type::Int)});
    case Type::Point:
      return with("record", {literal(Type::Int), literal(Type::Int)});
    case Type::Maybe:
      return with("construct", {}, "None");
    case Type::Float:
      return leaf("half", {}, static_cast<std::int64_t>(c_.below(9)));
    }
    return number(0);
  }

  std::optional<Node> name(const Type type) {
    std::vector<std::string> fit;
    for (const auto &known : names_)
      if (known.type == type) fit.push_back(known.name);
    if (fit.empty()) return std::nullopt;
    return var(c_.of(fit));
  }

  /// A function of one number, as a value.
  Node function(const Type result, const int depth) {
    if (result == Type::Int && c_.uses("operator as function") && c_.chance(40))
      return with("apply", {leaf("operator", c_.chance(50) ? "+" : "*"),
                            number(static_cast<std::int64_t>(c_.below(5)))});
    const auto own    = fresh();
    const auto before = names_;
    names_.push_back({own, Type::Int});
    Node made = with("fn", {leaf("name-pattern", own), value(result, depth)});
    names_    = before;
    if (result == Type::Int && c_.uses("composition") && c_.chance(40))
      made = infix(".", std::move(made),
                   with("fn", {leaf("name-pattern", "z"),
                               infix("+", var("z"), number(1))}));
    return made;
  }

  std::string fresh() { return std::format("v{}", next_++); }

  Node comparison(const int depth) {
    static constexpr std::array<std::string_view, 6> kOps{"==", "/=", "<",
                                                          "<=", ">",  ">="};
    Type type = Type::Int;
    if (c_.uses("text", 40) && c_.chance(25)) type = Type::Text;
    if (c_.uses("compare structures") && c_.chance(30))
      type = c_.chance(50) ? Type::List : Type::Pair;
    const auto op = std::string{kOps[c_.below(
        type == Type::Int || c_.uses("order of texts") ? kOps.size() : 2)]};
    return infix(op, value(type, depth - 1), value(type, depth - 1));
  }

  Node value(const Type type, const int depth) {
    if (depth <= 0 || c_.chance(15)) {
      if (auto known = name(type); known && c_.chance(75)) return *known;
      return literal(type);
    }
    if (c_.chance(55)) return general(type, depth);
    switch (type) {
    case Type::Int: {
      if (counting_ && c_.chance(20))
        return with("apply", {var("go"),
                              number(static_cast<std::int64_t>(c_.below(6)))});
      if (library_ && c_.chance(35)) {
        switch (c_.below(4)) {
        case 1:
          if (c_.uses("operator as function"))
            return with("apply", {var(c_.chance(50) ? "foldl" : "foldr"),
                                  leaf("operator", "+"), number(0),
                                  value(Type::List, depth - 1)});
          [[fallthrough]];
        case 0:
          return with("apply", {var("length"), value(Type::List, depth - 1)});
        case 2:
          return with("apply", {var(c_.chance(50) ? "foldl" : "foldr"),
                                with("fn", {leaf("name-pattern", "p"),
                                            leaf("name-pattern", "q"),
                                            infix("-", var("p"), var("q"))}),
                                number(1), value(Type::List, depth - 1)});
        default:
          return with("apply", {var(c_.chance(50) ? "fst" : "snd"),
                                value(Type::Pair, depth - 1)});
        }
      }
      if (point_ && c_.chance(30))
        return with("apply", {var(c_.chance(50) ? "px" : "py"),
                              value(Type::Point, depth - 1)});
      static constexpr std::array<std::string_view, 5> kOps{"+", "-", "*", "/",
                                                            "%"};
      const auto op = std::string{kOps[c_.below(c_.uses("division") ? 5 : 3)]};
      if (op == "/" || op == "%")
        return infix(op, value(Type::Int, depth - 1),
                     number(1 + static_cast<std::int64_t>(c_.below(4))));
      return infix(op, value(Type::Int, depth - 1),
                   value(Type::Int, depth - 1));
    }
    case Type::Bool:
      if (c_.uses("and or") && c_.chance(60))
        return infix(c_.chance(50) ? "&&" : "||", value(Type::Bool, depth - 1),
                     value(Type::Bool, depth - 1));
      if (library_ && c_.chance(30))
        return with("apply", {var("any"), function(Type::Bool, depth - 2),
                              value(Type::List, depth - 1)});
      return comparison(depth);
    case Type::Text:
      if (c_.uses("joined texts"))
        return infix("++", value(Type::Text, depth - 1),
                     value(Type::Text, depth - 1));
      return literal(type);
    case Type::List:
      if (library_ && c_.chance(50)) {
        switch (c_.below(6)) {
        case 0:
          return with("apply", {var("map"), function(Type::Int, depth - 2),
                                value(Type::List, depth - 1)});
        case 1:
          return with("apply", {var("filter"), function(Type::Bool, depth - 2),
                                value(Type::List, depth - 1)});
        case 2:
          return with("apply",
                      {var("take"),
                       number(static_cast<std::int64_t>(c_.below(4))),
                       with("apply", {var("iterate"), function(Type::Int, 1),
                                      value(Type::Int, 1)})});
        case 3:
          return with("apply", {var("reverse"), value(Type::List, depth - 1)});
        case 4:
          return with("apply", {var("append"), value(Type::List, depth - 1),
                                value(Type::List, depth - 1)});
        default:
          return with("apply", {var(c_.chance(50) ? "take" : "drop"),
                                number(static_cast<std::int64_t>(c_.below(4))),
                                value(Type::List, depth - 1)});
        }
      }
      if (c_.uses("appended") && c_.chance(40))
        return infix("++", value(Type::List, depth - 1),
                     value(Type::List, depth - 1));
      if (c_.chance(60))
        return infix(":", value(Type::Int, depth - 1),
                     value(Type::List, depth - 1));
      return with("list",
                  {value(Type::Int, depth - 1), value(Type::Int, depth - 1)});
    case Type::Tree:
      return with("construct",
                  {value(Type::Tree, depth - 1), value(Type::Int, depth - 2),
                   value(Type::Tree, depth - 2)},
                  "Branch");
    case Type::Pair:
      return with("tuple",
                  {value(Type::Int, depth - 1), value(Type::Int, depth - 1)});
    case Type::Point:
      if (c_.chance(60))
        return with(
            "update",
            {value(Type::Point, depth - 1), value(Type::Int, depth - 1)},
            c_.chance(50) ? "px" : "py");
      return with("record",
                  {value(Type::Int, depth - 1), value(Type::Int, depth - 1)});
    case Type::Maybe:
      return with("construct", {value(Type::Int, depth - 1)}, "Some");
    case Type::Float: {
      static constexpr std::array<std::string_view, 3> kOps{"+", "-", "*"};
      return infix(std::string{c_.of(kOps)}, value(type, depth - 1),
                   value(type, depth - 1));
    }
    }
    return literal(type);
  }

  /// A way to make a value that any type has.
  Node general(const Type type, const int depth) {
    const auto before = names_;
    switch (c_.below(9)) {
    case 0:
      return with("if", {value(Type::Bool, depth - 1), value(type, depth - 1),
                         value(type, depth - 1)});
    case 1: {
      const auto held = anyType();
      const auto own  = c_.uses("shadowing") && !names_.empty()
                            ? c_.of(names_).name
                            : fresh();
      Node given      = value(held, depth - 1);
      std::erase_if(names_, [&](const Known &k) { return k.name == own; });
      names_.push_back({own, held});
      Node made = with("let", {leaf("name-pattern", own), std::move(given),
                               value(type, depth - 1)});
      names_    = before;
      return made;
    }
    case 2:
    case 3: {
      std::vector<const Function *> fit;
      for (const auto &function : functions_)
        if (function.result == type) fit.push_back(&function);
      if (fit.empty()) break;
      const auto &called = *c_.of(fit);
      if (called.params.size() == 2 && c_.uses("backtick"))
        return with("backtick",
                    {value(called.params[0], depth - 1),
                     value(called.params[1], depth - 1)},
                    called.name);
      Kids kids{var(called.name)};
      for (const auto param : called.params)
        kids.push_back(value(param, depth - 1));
      return with("apply", std::move(kids));
    }
    case 4:
      if (c_.uses("case", 60)) return choice(type, depth);
      break;
    case 5:
      if (c_.uses("function value"))
        return with("apply",
                    {function(type, depth - 1), value(Type::Int, depth - 1)});
      break;
    case 6:
      if (c_.uses("dollar"))
        return infix("$", function(type, depth - 1),
                     value(Type::Int, depth - 1));
      break;
    case 7:
      if (c_.uses("letrec")) {
        // Never read where the condition is false.
        const auto own = fresh();
        names_.push_back({own, Type::Int});
        Node body = value(type, depth - 1);
        names_    = before;
        return with(
            "letrec",
            {c_.chance(50) ? value(Type::Int, 1) : number(2), std::move(body)},
            own);
      }
      break;
    default:
      if (c_.uses("unread value")) {
        // What nothing reads is never worked out, though it would never end.
        const auto own = fresh();
        return with("letrec", {var(own), value(type, depth - 1)}, own);
      }
      break;
    }
    return literal(type);
  }

  Node bound(const std::string &own, const Type type) {
    names_.push_back({own, type});
    return leaf("name-pattern", own);
  }

  Node choice(const Type type, const int depth) {
    const auto before      = names_;
    const auto alternative = [&](Node pattern) {
      Kids kids{std::move(pattern)};
      if (c_.uses("guard") && c_.chance(40))
        kids.push_back(value(Type::Bool, depth - 2));
      kids.push_back(value(type, depth - 1));
      names_ = before;
      return with("alternative", std::move(kids));
    };
    const auto last = [&](Node pattern) {
      Node made =
          with("alternative", {std::move(pattern), value(type, depth - 1)});
      names_ = before;
      return made;
    };
    const auto a = fresh();
    const auto b = fresh();
    const auto c = fresh();
    switch (c_.below(5)) {
    case 0: {
      Kids kids{value(Type::List, depth - 1)};
      if (c_.uses("nested pattern")) {
        Node pattern = with(
            "cons-pattern",
            {leaf("int-pattern", {}, static_cast<std::int64_t>(c_.below(4))),
             with("cons-pattern",
                  {bound(a, Type::Int), bound(b, Type::List)})});
        kids.push_back(alternative(std::move(pattern)));
      }
      if (c_.uses("list pattern")) {
        Node pattern =
            with("list-pattern", {bound(a, Type::Int), bound(b, Type::Int)});
        kids.push_back(alternative(std::move(pattern)));
      }
      kids.push_back(last(with("list-pattern", {})));
      Node pattern =
          with("cons-pattern", {bound(a, Type::Int), bound(b, Type::List)});
      kids.push_back(last(std::move(pattern)));
      return with("case", std::move(kids));
    }
    case 1: {
      Kids kids{value(Type::Int, depth - 1)};
      for (auto left = 1 + c_.below(2); left > 0; --left)
        kids.push_back(alternative(
            leaf("int-pattern", {}, static_cast<std::int64_t>(c_.below(5)))));
      kids.push_back(
          last(c_.chance(50) ? bound(a, Type::Int) : leaf("any-pattern")));
      return with("case", std::move(kids));
    }
    case 2:
      if (tree_) {
        Kids kids{value(Type::Tree, depth - 1)};
        Node pattern = with(
            "construct-pattern",
            {bound(a, Type::Tree), bound(b, Type::Int), bound(c, Type::Tree)},
            "Branch");
        kids.push_back(last(std::move(pattern)));
        kids.push_back(last(c_.chance(50)
                                ? with("construct-pattern", {}, "Leaf")
                                : leaf("any-pattern")));
        return with("case", std::move(kids));
      }
      break;
    case 3:
      if (point_ && c_.uses("record pattern")) {
        Kids kids{value(Type::Point, depth - 1)};
        Node pattern =
            with("record-pattern", {bound(a, Type::Int), bound(b, Type::Int)});
        kids.push_back(last(std::move(pattern)));
        return with("case", std::move(kids));
      }
      if (c_.uses("option")) {
        Kids kids{value(Type::Maybe, depth - 1)};
        Node pattern = with("construct-pattern", {bound(a, Type::Int)}, "Some");
        kids.push_back(last(std::move(pattern)));
        kids.push_back(last(with("construct-pattern", {}, "None")));
        return with("case", std::move(kids));
      }
      break;
    default:
      if (c_.uses("pair", 40)) {
        Kids kids{value(Type::Pair, depth - 1)};
        Node pattern =
            with("tuple-pattern", {bound(a, Type::Int), bound(b, Type::Int)});
        kids.push_back(last(std::move(pattern)));
        return with("case", std::move(kids));
      }
      break;
    }
    Kids kids{value(Type::Bool, depth - 1)};
    kids.push_back(last(with("construct-pattern", {}, "True")));
    kids.push_back(last(with("construct-pattern", {}, "False")));
    return with("case", std::move(kids));
  }

  Choices &c_;
  std::vector<Known> names_;
  std::vector<Function> functions_;
  int next_{0};
  bool library_{false};
  bool tree_{false};
  bool point_{false};
  bool counting_{false};
};

// -- Writing it
// -------------------------------------------------------------------

struct Level {
  int level;
  char side; ///< 'l', 'r' or 'n'
};
const std::map<std::string, Level, std::less<>> kLevels{
    {".", {9, 'r'}},  {"*", {7, 'l'}},  {"/", {7, 'l'}},  {"%", {7, 'l'}},
    {"+", {6, 'l'}},  {"-", {6, 'l'}},  {":", {5, 'r'}},  {"++", {5, 'r'}},
    {"==", {4, 'n'}}, {"/=", {4, 'n'}}, {"<", {4, 'n'}},  {"<=", {4, 'n'}},
    {">", {4, 'n'}},  {">=", {4, 'n'}}, {"&&", {3, 'r'}}, {"||", {2, 'r'}},
    {"$", {0, 'r'}},
};

/// @p at is the level that the place needs: 11 for a part of an application,
/// 10 for an operand of any operator, -1 where anything goes.
std::string written(const Node &node, int at = -1);

std::string joined(const Kids &kids, const std::string_view between,
                   const int at, const std::size_t from = 0) {
  std::string out;
  for (std::size_t i = from; i < kids.size(); ++i)
    out += (i == from ? "" : std::string{between}) + written(kids[i], at);
  return out;
}

std::string written(const Node &node, const int at) {
  const auto &k  = node.kind;
  const auto kid = [&](const std::size_t i, const int level) {
    return i < node.kids.size() ? written(node.kids[i], level)
                                : std::string{"0"};
  };
  const auto within = [&](const int level, std::string text) {
    return at > level ? "(" + text + ")" : text;
  };
  if (k == "program") {
    std::string out;
    for (const auto &part : node.kids)
      out += (out.empty() ? "" : " ;\n") + written(part);
    return out + "\n";
  }
  if (k == "import" || k == "data") return node.name;
  if (k == "def") {
    std::string out = node.name;
    for (std::size_t i = 0; i + 1 < node.kids.size(); ++i)
      out += " " + written(node.kids[i], 11);
    // A `case` takes each `;` after it for its own.
    return out + " = " +
           (node.kids.empty() ? "0" : written(node.kids.back(), 0));
  }
  if (k == "int" || k == "int-pattern")
    // As an argument it would be subtracted from what is before it.
    return within(node.number < 0 ? 10 : 11, std::to_string(node.number));
  if (k == "half")
    return std::format("{}.{}", node.number / 2, node.number % 2 == 0 ? 0 : 5);
  if (k == "text") return '"' + node.name + '"';
  if (k == "var" || k == "name-pattern") return node.name;
  if (k == "operator") return "(" + node.name + ")";
  if (k == "construct" || k == "construct-pattern")
    return node.kids.empty()
               ? node.name
               : within(10, node.name + " " + joined(node.kids, " ", 11));
  if (k == "list" || k == "list-pattern")
    return "[" + joined(node.kids, ", ", 0) + "]";
  if (k == "tuple" || k == "tuple-pattern")
    return "(" + joined(node.kids, ", ", 0) + ")";
  if (k == "infix-op") {
    const auto found = kLevels.find(node.name);
    const auto [level, side] =
        found == kLevels.end() ? Level{0, 'n'} : found->second;
    return within(level, kid(0, side == 'l' ? level : level + 1) + " " +
                             node.name + " " +
                             kid(1, side == 'r' ? level : level + 1));
  }
  if (k == "backtick")
    // Its level is in no table, so it always has its own brackets.
    return within(-1, kid(0, 11) + " `" + node.name + "` " + kid(1, 11));
  if (k == "apply")
    return within(10, kid(0, 11) + " " + joined(node.kids, " ", 11, 1));
  if (k == "if")
    return within(-1, "if " + kid(0, 0) + " then " + kid(1, 0) + " else " +
                          kid(2, 0));
  if (k == "let")
    return within(-1,
                  "let " + kid(0, 11) + " = " + kid(1, 0) + " in " + kid(2, 0));
  if (k == "letrec")
    return within(-1, "letrec " + node.name + " = " + kid(0, 0) + " in " +
                          kid(1, 0));
  if (k == "fn") {
    std::string out = "fn";
    for (std::size_t i = 0; i + 1 < node.kids.size(); ++i)
      out += " " + written(node.kids[i], 11);
    return within(-1,
                  out + " => " +
                      (node.kids.empty() ? "0" : written(node.kids.back(), 0)));
  }
  if (k == "case") {
    std::string out = "case " + kid(0, 0) + " of ";
    for (std::size_t i = 1; i < node.kids.size(); ++i)
      out += (i == 1 ? "" : " ; ") + written(node.kids[i]);
    return within(-1, out);
  }
  if (k == "alternative")
    return kid(0, 0) + (node.kids.size() > 2
                            ? " if " + kid(1, 0) + " => " + kid(2, 0)
                            : " => " + kid(1, 0));
  if (k == "record")
    return "Point { px = " + kid(0, 0) + ", py = " + kid(1, 0) + " }";
  if (k == "record-pattern")
    return "Point { px = " + kid(0, 0) + ", py = " + kid(1, 0) + " }";
  if (k == "update")
    return kid(0, 11) + " { " + node.name + " = " + kid(1, 0) + " }";
  if (k == "cons-pattern") return "(" + kid(0, 0) + " : " + kid(1, 0) + ")";
  if (k == "any-pattern") return "_";
  return "?";
}

// -- What it is to do
// -------------------------------------------------------------

struct NoAnswer {
  std::string why;
};

struct Value;
using V = std::shared_ptr<Value>;

/// A value that is worked out when something first looks at it.
struct Later {
  std::function<V()> work;
  V done{};
  bool working{false};
};
using L = std::shared_ptr<Later>;

struct Value {
  /// A construct has a name and parts: `:` and `[]`, `(,)`, and the program's.
  enum class Is : std::uint8_t { Int, Float, Text, Construct, Function };
  Is is{Is::Int};
  std::int64_t number{0};
  double real{0};
  std::string text{};
  std::vector<L> parts{};
  /// What a function wants, and what it does with them.
  std::size_t wants{0};
  std::function<V(const std::vector<L> &)> body{};
};
using Is = Value::Is;

L now(V value) {
  return std::make_shared<Later>(Later{.work = {}, .done = std::move(value)});
}
L later(std::function<V()> work) {
  return std::make_shared<Later>(Later{.work = std::move(work)});
}
V makeInt(const std::int64_t n) {
  return std::make_shared<Value>(Value{.is = Is::Int, .number = n});
}
V make(std::string name, std::vector<L> parts = {}) {
  return std::make_shared<Value>(Value{
      .is = Is::Construct, .text = std::move(name), .parts = std::move(parts)});
}
V makeFunction(const std::size_t wants,
               std::function<V(const std::vector<L> &)> body) {
  return std::make_shared<Value>(
      Value{.is = Is::Function, .wants = wants, .body = std::move(body)});
}

struct Scope;
using S = std::shared_ptr<const Scope>;
struct Scope {
  std::string name;
  L value;
  S outer;
};

class Model {
public:
  explicit Model(const Node &program) : program_(program) {}

  std::string run() {
    if (program_.kids.empty()) throw NoAnswer{"nothing to do"};
    globals_     = std::make_shared<std::map<std::string, L>>();
    bool library = false;
    for (const auto &part : program_.kids) {
      if (part.kind == "import") library = true;
      if (part.kind == "data") (part.name == kTree ? tree_ : point_) = true;
    }
    if (library) addLibrary();
    if (point_) {
      for (const std::size_t i : {0U, 1U})
        (*globals_)[i == 0 ? "px" : "py"] =
            now(makeFunction(1, [this, i](const std::vector<L> &given) {
              const auto record = force(given[0]);
              if (record->text != "Point") throw NoAnswer{"no Point"};
              return force(record->parts[i]);
            }));
    }
    for (const auto &part : program_.kids) {
      if (part.kind != "def") continue;
      if (part.kids.size() < 2) throw NoAnswer{"a part is missing"};
      (*globals_)[part.name] = now(function(part, nullptr));
    }
    const auto &last = program_.kids.back();
    for (const auto &part : program_.kids) walk(part);
    return shown(eval(last, nullptr));
  }

private:
  void step() {
    if (++steps_ > 60'000) throw NoAnswer{"it runs too long"};
  }

  V force(const L &value) {
    if (value->done) return value->done;
    if (value->working) throw NoAnswer{"a value that needs itself"};
    if (++depth_ > 1'000) throw NoAnswer{"it goes too deep"};
    value->working = true;
    value->done    = value->work();
    value->working = false;
    value->work    = {};
    --depth_;
    return value->done;
  }

  static const Node &kid(const Node &node, const std::size_t i) {
    if (i >= node.kids.size()) throw NoAnswer{"a part is missing"};
    return node.kids[i];
  }

  std::int64_t numberOf(const V &value) {
    if (value->is != Is::Int) throw NoAnswer{"a number is wanted"};
    return value->number;
  }
  bool truth(const V &value) {
    if (value->is == Is::Construct && value->parts.empty() &&
        (value->text == "True" || value->text == "False"))
      return value->text == "True";
    throw NoAnswer{"a truth is wanted"};
  }
  static V truthOf(const bool b) { return make(b ? "True" : "False"); }

  V apply(V function, const std::vector<L> &given) {
    step();
    std::size_t used = 0;
    while (used < given.size()) {
      if (function->is != Is::Function) throw NoAnswer{"no function"};
      const auto left = given.size() - used;
      if (left < function->wants) {
        // Some of its arguments: a function of the rest.
        const std::vector<L> held(
            given.begin() + static_cast<std::ptrdiff_t>(used), given.end());
        return makeFunction(function->wants - left,
                            [held, function](const std::vector<L> &rest) {
                              auto all = held;
                              all.insert(all.end(), rest.begin(), rest.end());
                              return function->body(all);
                            });
      }
      const auto from = given.begin() + static_cast<std::ptrdiff_t>(used);
      const std::vector<L> now(
          from, from + static_cast<std::ptrdiff_t>(function->wants));
      used += function->wants;
      function = function->body(now);
    }
    return function;
  }

  /// The last kid of @p node as a function of the patterns before it.
  V function(const Node &node, const S &scope) {
    if (node.kids.size() < 2) throw NoAnswer{"a function of nothing"};
    return makeFunction(node.kids.size() - 1,
                        [this, &node, scope](const std::vector<L> &given) {
                          auto inner = scope;
                          for (std::size_t i = 0; i < given.size(); ++i)
                            if (!match(node.kids[i], given[i], inner))
                              throw NoAnswer{"a pattern that does not fit"};
                          return eval(node.kids.back(), inner);
                        });
  }

  bool match(const Node &pattern, const L &value, S &scope) {
    const auto &k = pattern.kind;
    if (k == "any-pattern") return true;
    if (k == "name-pattern") {
      for (auto at = scope; at; at = at->outer)
        if (at->name == pattern.name && at->value == value)
          throw NoAnswer{"one name twice"};
      scope = std::make_shared<Scope>(Scope{pattern.name, value, scope});
      return true;
    }
    if (k == "int-pattern") return numberOf(force(value)) == pattern.number;
    const auto parts = [&](const V &made) {
      if (made->parts.size() != pattern.kids.size())
        throw NoAnswer{"a pattern of another size"};
      for (std::size_t i = 0; i < pattern.kids.size(); ++i)
        if (!match(pattern.kids[i], made->parts[i], scope)) return false;
      return true;
    };
    if (k == "list-pattern") {
      auto at = value;
      for (const auto &kid : pattern.kids) {
        const auto cell = force(at);
        if (cell->text == "[]") return false;
        if (cell->text != ":") throw NoAnswer{"a list is wanted"};
        if (!match(kid, cell->parts[0], scope)) return false;
        at = cell->parts[1];
      }
      return force(at)->text == "[]";
    }
    const auto made = force(value);
    if (made->is != Is::Construct) throw NoAnswer{"a construct is wanted"};
    if (k == "cons-pattern") return made->text == ":" && parts(made);
    if (k == "tuple-pattern") return parts(made);
    if (k == "record-pattern") return parts(made);
    if (k == "construct-pattern") {
      if (made->text != pattern.name) return false;
      return parts(made);
    }
    throw NoAnswer{"no pattern"};
  }

  static bool isPattern(const Node &node) {
    return node.kind.ends_with("-pattern");
  }

  /// Whether each `case` has an alternative for every value: the checker sees
  /// to that before anything runs, also in parts that nothing would look at.
  void walk(const Node &node) {
    if (node.kind == "case") {
      if (node.kids.size() < 2) throw NoAnswer{"a case of nothing"};
      std::set<std::string> covered;
      bool all = false;
      for (std::size_t i = 1; i < node.kids.size(); ++i) {
        const auto &alternative = node.kids[i];
        if (alternative.kind != "alternative" || alternative.kids.size() < 2 ||
            !isPattern(alternative.kids[0]))
          throw NoAnswer{"a part is out of place"};
        if (alternative.kids.size() > 2) continue;
        const auto &pattern = alternative.kids[0];
        const bool plain =
            std::ranges::all_of(pattern.kids, [](const Node &kid) {
              return kid.kind == "name-pattern" || kid.kind == "any-pattern";
            });
        if (pattern.kind == "any-pattern" || pattern.kind == "name-pattern" ||
            (plain && (pattern.kind == "tuple-pattern" ||
                       pattern.kind == "record-pattern")))
          all = true;
        if (pattern.kind == "list-pattern" && pattern.kids.empty())
          covered.insert("[]");
        if (pattern.kind == "cons-pattern" && plain) covered.insert(":");
        if (pattern.kind == "construct-pattern" && plain)
          covered.insert(pattern.name);
      }
      const auto both = [&](const char *a, const char *b) {
        return covered.contains(a) && covered.contains(b);
      };
      if (!all && !both("[]", ":") && !both("Leaf", "Branch") &&
          !both("Some", "None") && !both("True", "False"))
        throw NoAnswer{"a case that leaves some out"};
    }
    for (const auto &kid : node.kids) walk(kid);
  }

  static int compared(const auto &a, const auto &b) {
    return a < b ? -1 : b < a ? 1 : 0;
  }
  /// How two values compare, part by part, as Haskell's derived order.
  int order(const V &a, const V &b, const bool onlySame) {
    step();
    if (a->is != b->is) throw NoAnswer{"values of two types"};
    switch (a->is) {
    case Is::Int:
      return compared(a->number, b->number);
    case Is::Float:
      return compared(a->real, b->real);
    case Is::Text:
      return compared(a->text, b->text);
    case Is::Function:
      throw NoAnswer{"functions compared"};
    case Is::Construct:
      break;
    }
    if (a->text != b->text) {
      if (onlySame) return 1;
      if (a->text == "[]" || b->text == "[]") return a->text == "[]" ? -1 : 1;
      throw NoAnswer{"the order of two constructs"};
    }
    for (std::size_t i = 0; i < a->parts.size(); ++i)
      if (const auto part =
              order(force(a->parts[i]), force(b->parts[i]), onlySame);
          part != 0)
        return part;
    return 0;
  }

  V joinedLists(const L &left, const L &right) {
    const auto cell = force(left);
    if (cell->text == "[]") return force(right);
    if (cell->text != ":") throw NoAnswer{"a list is wanted"};
    const auto tail = cell->parts[1];
    return make(":", {cell->parts[0], later([this, tail, right] {
                        return joinedLists(tail, right);
                      })});
  }

  V infix(const std::string &op, const L &one, const L &two) {
    step();
    if (op == "&&") return truth(force(one)) ? force(two) : truthOf(false);
    if (op == "||") return truth(force(one)) ? truthOf(true) : force(two);
    if (op == ":") return make(":", {one, two});
    if (op == "$") return apply(force(one), {two});
    if (op == ".")
      return makeFunction(1, [this, one, two](const std::vector<L> &given) {
        return apply(force(one), {later([this, two, given] {
                       return apply(force(two), given);
                     })});
      });
    const auto a = force(one);
    if (op == "++") {
      if (a->is == Is::Text) {
        auto out     = std::make_shared<Value>(*a);
        const auto b = force(two);
        if (b->is != Is::Text) throw NoAnswer{"a text is wanted"};
        out->text += b->text;
        return out;
      }
      return joinedLists(one, two);
    }
    const auto b = force(two);
    if (op == "==" || op == "/=")
      return truthOf((order(a, b, true) == 0) == (op == "=="));
    if (op == "<") return truthOf(order(a, b, false) < 0);
    if (op == "<=") return truthOf(order(a, b, false) <= 0);
    if (op == ">") return truthOf(order(a, b, false) > 0);
    if (op == ">=") return truthOf(order(a, b, false) >= 0);
    if (a->is == Is::Float && b->is == Is::Float) {
      auto out = std::make_shared<Value>(Value{.is = Is::Float});
      if (op == "+") out->real = a->real + b->real;
      if (op == "-") out->real = a->real - b->real;
      if (op == "*") out->real = a->real * b->real;
      if (op == "/" || op == "%") throw NoAnswer{"a quotient of fractions"};
      return out;
    }
    const auto x = static_cast<std::uint64_t>(numberOf(a));
    const auto y = static_cast<std::uint64_t>(numberOf(b));
    // 64 bits, and what is over is lost (§4.6).
    if (op == "+") return makeInt(static_cast<std::int64_t>(x + y));
    if (op == "-") return makeInt(static_cast<std::int64_t>(x - y));
    if (op == "*") return makeInt(static_cast<std::int64_t>(x * y));
    if (b->number == 0) throw NoAnswer{"division by zero"};
    if (b->number == -1) throw NoAnswer{"a division that may be too big"};
    if (op == "/") return makeInt(a->number / b->number);
    if (op == "%") return makeInt(a->number % b->number);
    throw NoAnswer{"no such operator"};
  }

  L held(const Node &node, const S &scope) {
    return later([this, &node, scope] { return eval(node, scope); });
  }

  V eval(const Node &node, const S &scope) {
    step();
    struct Deeper {
      int &depth;
      explicit Deeper(int &d) : depth(d) {
        if (++depth > 1'000) throw NoAnswer{"it goes too deep"};
      }
      ~Deeper() { --depth; }
    } const deeper{depth_};
    const auto &k = node.kind;
    if (k == "int") return makeInt(node.number);
    if (k == "half")
      return std::make_shared<Value>(
          Value{.is = Is::Float, .real = static_cast<double>(node.number) / 2});
    if (k == "text")
      return std::make_shared<Value>(Value{.is = Is::Text, .text = node.name});
    if (k == "var") {
      for (auto at = scope; at; at = at->outer)
        if (at->name == node.name) return force(at->value);
      const auto found = globals_->find(node.name);
      if (found == globals_->end()) throw NoAnswer{"an unknown name"};
      return force(found->second);
    }
    if (k == "operator")
      return makeFunction(2, [this, op = node.name](const std::vector<L> &two) {
        return infix(op, two[0], two[1]);
      });
    if (k == "construct") {
      static const std::map<std::string, std::size_t, std::less<>> kSizes{
          {"True", 0}, {"False", 0}, {"Leaf", 0},
          {"None", 0}, {"Some", 1},  {"Branch", 3}};
      const auto size = kSizes.find(node.name);
      if (size == kSizes.end() || size->second != node.kids.size() ||
          (!tree_ && (node.name == "Leaf" || node.name == "Branch")))
        throw NoAnswer{"a construct of another size"};
      std::vector<L> parts;
      for (const auto &kid : node.kids) parts.push_back(held(kid, scope));
      return make(node.name, std::move(parts));
    }
    if (k == "list") {
      auto out = make("[]");
      for (auto i = node.kids.size(); i-- > 0;)
        out = make(":", {held(node.kids[i], scope), now(out)});
      return out;
    }
    if (k == "tuple") {
      if (node.kids.size() < 2) throw NoAnswer{"a tuple of one"};
      std::vector<L> parts;
      for (const auto &kid : node.kids) parts.push_back(held(kid, scope));
      return make("(,)", std::move(parts));
    }
    if (k == "infix-op")
      return infix(node.name, held(kid(node, 0), scope),
                   held(kid(node, 1), scope));
    if (k == "backtick") {
      if (!globals_->contains(node.name)) throw NoAnswer{"an unknown name"};
      return apply(force(globals_->at(node.name)),
                   {held(kid(node, 0), scope), held(kid(node, 1), scope)});
    }
    if (k == "apply") {
      std::vector<L> given;
      for (std::size_t i = 1; i < node.kids.size(); ++i)
        given.push_back(held(node.kids[i], scope));
      if (given.empty()) throw NoAnswer{"a call with nothing"};
      return apply(eval(node.kids[0], scope), given);
    }
    if (k == "if")
      return eval(kid(node, truth(eval(kid(node, 0), scope)) ? 1 : 2), scope);
    if (k == "let") {
      auto inner = scope;
      if (!match(kid(node, 0), held(kid(node, 1), scope), inner))
        throw NoAnswer{"a pattern that does not fit"};
      return eval(kid(node, 2), inner);
    }
    if (k == "letrec") {
      auto own     = std::make_shared<Later>();
      const S held = std::make_shared<Scope>(Scope{node.name, own, scope});
      const std::weak_ptr<const Scope> back = held;
      const auto &value                     = kid(node, 0);
      own->work = [this, &value, back] { return eval(value, back.lock()); };
      kept_.push_back(held);
      return eval(kid(node, 1), held);
    }
    if (k == "fn") return function(node, scope);
    if (k == "case") {
      const auto value = held(kid(node, 0), scope);
      for (std::size_t i = 1; i < node.kids.size(); ++i) {
        const auto &alternative = node.kids[i];
        auto inner              = scope;
        if (!match(kid(alternative, 0), value, inner)) continue;
        if (alternative.kids.size() > 2 &&
            !truth(eval(alternative.kids[1], inner)))
          continue;
        return eval(alternative.kids.back(), inner);
      }
      throw NoAnswer{"no alternative fits"};
    }
    if (k == "record") {
      if (!point_) throw NoAnswer{"no Point"};
      return make("Point",
                  {held(kid(node, 0), scope), held(kid(node, 1), scope)});
    }
    if (k == "update") {
      const auto old = eval(kid(node, 0), scope);
      if (old->text != "Point") throw NoAnswer{"no Point"};
      auto parts                       = old->parts;
      parts[node.name == "px" ? 0 : 1] = held(kid(node, 1), scope);
      return make("Point", std::move(parts));
    }
    throw NoAnswer{"a part is out of place"};
  }

  std::string shown(const V &value) {
    step();
    switch (value->is) {
    case Is::Int:
      return std::to_string(value->number);
    case Is::Float:
      // The VM keeps no sign on a zero.
      return std::format("{}", value->real == 0 ? 0.0 : value->real);
    case Is::Text:
      return value->text;
    case Is::Function:
      throw NoAnswer{"a function is shown"};
    case Is::Construct:
      break;
    }
    std::string out;
    if (value->text == "[]" || value->text == ":") {
      for (auto at = value; at->text == ":"; at = force(at->parts[1]))
        out += (out.empty() ? "" : ", ") + shown(force(at->parts[0]));
      return "[" + out + "]";
    }
    for (const auto &part : value->parts)
      out += (out.empty()            ? ""
              : value->text == "(,)" ? ", "
                                     : " ") +
             shown(force(part));
    if (value->text == "(,)") return "(" + out + ")";
    // The parts of a construct stand bare (vlace_e2e_test.cpp).
    return value->text + (out.empty() ? "" : " " + out);
  }

  // -- The library, by §7.4

  using Given = std::vector<L>;
  void add(const std::string &name, const std::size_t wants,
           std::function<V(const Given &)> body) {
    (*globals_)[name] = now(makeFunction(wants, std::move(body)));
  }
  V cellOf(const L &list) {
    auto cell = force(list);
    if (cell->text != ":" && cell->text != "[]")
      throw NoAnswer{"a list is wanted"};
    return cell;
  }
  void addLibrary() {
    const auto call = [this](const std::string &name, Given given) {
      return apply(force(globals_->at(name)), given);
    };
    add("map", 2, [=, this](const Given &g) {
      const auto cell = cellOf(g[1]);
      if (cell->parts.empty()) return cell;
      return make(
          ":",
          {later([=, this] { return apply(force(g[0]), {cell->parts[0]}); }),
           later([=] { return call("map", {g[0], cell->parts[1]}); })});
    });
    add("filter", 2, [=, this](const Given &g) {
      auto cell = cellOf(g[1]);
      while (!cell->parts.empty() &&
             !truth(apply(force(g[0]), {cell->parts[0]})))
        cell = cellOf(cell->parts[1]);
      if (cell->parts.empty()) return cell;
      return make(":", {cell->parts[0], later([=] {
                          return call("filter", {g[0], cell->parts[1]});
                        })});
    });
    add("foldr", 3, [=, this](const Given &g) {
      const auto cell = cellOf(g[2]);
      if (cell->parts.empty()) return force(g[1]);
      return apply(force(g[0]), {cell->parts[0], later([=] {
                                   return call("foldr",
                                               {g[0], g[1], cell->parts[1]});
                                 })});
    });
    add("foldl", 3, [=, this](const Given &g) {
      auto so = g[1];
      for (auto cell = cellOf(g[2]); !cell->parts.empty();
           cell      = cellOf(cell->parts[1]))
        so = now(apply(force(g[0]), {so, cell->parts[0]}));
      return force(so);
    });
    add("length", 1, [=, this](const Given &g) {
      std::int64_t n = 0;
      for (auto cell = cellOf(g[0]); !cell->parts.empty();
           cell      = cellOf(cell->parts[1])) {
        step();
        ++n;
      }
      return makeInt(n);
    });
    add("any", 2, [=, this](const Given &g) {
      for (auto cell = cellOf(g[1]); !cell->parts.empty();
           cell      = cellOf(cell->parts[1]))
        if (truth(apply(force(g[0]), {cell->parts[0]}))) return truthOf(true);
      return truthOf(false);
    });
    add("append", 2,
        [=, this](const Given &g) { return joinedLists(g[0], g[1]); });
    add("reverse", 1, [=, this](const Given &g) {
      auto out = make("[]");
      for (auto cell = cellOf(g[0]); !cell->parts.empty();
           cell      = cellOf(cell->parts[1]))
        out = make(":", {cell->parts[0], now(out)});
      return out;
    });
    add("take", 2, [=, this](const Given &g) {
      const auto n = numberOf(force(g[0]));
      if (n <= 0) return make("[]");
      const auto cell = cellOf(g[1]);
      if (cell->parts.empty()) return cell;
      return make(":", {cell->parts[0], later([=] {
                          return call("take",
                                      {now(makeInt(n - 1)), cell->parts[1]});
                        })});
    });
    add("drop", 2, [=, this](const Given &g) {
      auto cell = cellOf(g[1]);
      for (auto n = numberOf(force(g[0])); n > 0 && !cell->parts.empty(); --n)
        cell = cellOf(cell->parts[1]);
      return cell;
    });
    add("iterate", 2, [=, this](const Given &g) {
      return make(":", {g[1], later([=, this] {
                          return call("iterate", {g[0], later([=, this] {
                                                    return apply(force(g[0]),
                                                                 {g[1]});
                                                  })});
                        })});
    });
    for (const std::size_t i : {0U, 1U})
      add(i == 0 ? "fst" : "snd", 1, [=, this](const Given &g) {
        const auto pair = force(g[0]);
        if (pair->text != "(,)") throw NoAnswer{"a pair is wanted"};
        return force(pair->parts[i]);
      });
  }

  const Node &program_;
  std::shared_ptr<std::map<std::string, L>> globals_;
  std::vector<S> kept_;
  std::size_t steps_{0};
  int depth_{0};
  bool tree_{false};
  bool point_{false};
};

// -- What type it has
// ---------------------------------------------------------------

struct Kind;
using K = std::shared_ptr<Kind>;
/// A type: `List` of one, `->` of two, or a variable, which may be bound.
struct Kind {
  std::string name; ///< empty for a variable
  std::vector<K> of;
  K bound;
};
K kind(std::string name, std::vector<K> of = {}) {
  return std::make_shared<Kind>(Kind{std::move(name), std::move(of), {}});
}
K unknown() { return std::make_shared<Kind>(); }

/// Hindley and Milner's rules (§5.5). A generated program has a type; one that
/// the shrinker made may not, and the front end is then right to say so.
class Checker {
public:
  explicit Checker(const Node &program) : program_(program) {}

  void run() {
    const auto a      = unknown();
    const auto b      = unknown();
    const auto number = kind("Int");
    const auto truth  = kind("Bool");
    const auto list   = [](const K &of) { return kind("List", {of}); };
    const auto pair   = kind("(,)", {a, b});
    const auto from   = [](std::vector<K> given) {
      auto out = given.back();
      for (auto i = given.size() - 1; i-- > 0;)
        out = kind("->", {given[i], out});
      return out;
    };
    Env env;
    for (const auto &part : program_.kids) {
      if (&part == &program_.kids.back()) break;
      if (part.kind == "import") {
        env["map"]     = {from({from({a, b}), list(a), list(b)}), true};
        env["filter"]  = {from({from({a, truth}), list(a), list(a)}), true};
        env["foldr"]   = {from({from({a, b, b}), b, list(a), b}), true};
        env["foldl"]   = {from({from({b, a, b}), b, list(a), b}), true};
        env["length"]  = {from({list(a), number}), true};
        env["any"]     = {from({from({a, truth}), list(a), truth}), true};
        env["append"]  = {from({list(a), list(a), list(a)}), true};
        env["reverse"] = {from({list(a), list(a)}), true};
        env["take"]    = {from({number, list(a), list(a)}), true};
        env["drop"]    = env["take"];
        env["iterate"] = {from({from({a, a}), a, list(a)}), true};
        env["fst"]     = {from({pair, a}), true};
        env["snd"]     = {from({pair, b}), true};
      } else if (part.kind == "data") {
        (part.name == kTree ? tree_ : point_) = true;
        if (part.name == kPoint) {
          env["px"] = {from({kind("Point"), number}), true};
          env["py"] = env["px"];
        }
      } else if (part.kind == "def") {
        const auto own   = unknown();
        auto inner       = env;
        inner[part.name] = {own, false};
        same(own, function(part, inner));
        env[part.name] = {own, true};
      } else {
        throw NoAnswer{"a part is out of place"};
      }
    }
    const auto &last = program_.kids.back();
    if (last.kind == "def" || last.kind == "data" || last.kind == "import")
      throw NoAnswer{"nothing to do"};
    static_cast<void>(typeOf(last, env));
  }

private:
  struct Named {
    K type;
    bool general{false};
  };
  using Env = std::map<std::string, Named>;

  static K found(K at) {
    while (at->bound) at = at->bound;
    return at;
  }
  static bool holds(const K &in, const K &variable) {
    const auto at = found(in);
    if (at == variable) return true;
    return std::ranges::any_of(
        at->of, [&](const K &kid) { return holds(kid, variable); });
  }
  static void same(const K &one, const K &two) {
    const auto a = found(one);
    const auto b = found(two);
    if (a == b) return;
    if (a->name.empty() || b->name.empty()) {
      const auto &variable = a->name.empty() ? a : b;
      const auto &other    = a->name.empty() ? b : a;
      if (holds(other, variable)) throw NoAnswer{"a type that holds itself"};
      variable->bound = other;
      return;
    }
    if (a->name != b->name || a->of.size() != b->of.size())
      throw NoAnswer{"it has no type"};
    for (std::size_t i = 0; i < a->of.size(); ++i) same(a->of[i], b->of[i]);
  }
  static K copied(const K &given, const Env &env,
                  std::map<const Kind *, K> &to) {
    const auto at = found(given);
    if (!at->name.empty()) {
      std::vector<K> of;
      for (const auto &kid : at->of) of.push_back(copied(kid, env, to));
      return kind(at->name, std::move(of));
    }
    for (const auto &[name, named] : env)
      if (!named.general && holds(named.type, at)) return at;
    auto &out = to[at.get()];
    if (!out) out = unknown();
    return out;
  }
  static const Node &kid(const Node &node, const std::size_t i) {
    if (i >= node.kids.size()) throw NoAnswer{"a part is missing"};
    return node.kids[i];
  }

  K function(const Node &node, const Env &env) {
    if (node.kids.size() < 2) throw NoAnswer{"a function of nothing"};
    auto inner = env;
    std::vector<K> given;
    for (std::size_t i = 0; i + 1 < node.kids.size(); ++i)
      given.push_back(patternType(node.kids[i], inner));
    auto out = typeOf(node.kids.back(), inner);
    for (auto i = given.size(); i-- > 0;) out = kind("->", {given[i], out});
    return out;
  }

  /// The parts of a construct by its name, and the type that it is of.
  std::pair<std::vector<K>, K> construct(const std::string &name) const {
    const auto number = kind("Int");
    if (name == "True" || name == "False") return {{}, kind("Bool")};
    if (tree_ && name == "Leaf") return {{}, kind("Tree")};
    if (tree_ && name == "Branch")
      return {{kind("Tree"), number, kind("Tree")}, kind("Tree")};
    if (point_ && name == "Point") return {{number, number}, kind("Point")};
    const auto of = unknown();
    if (name == "None") return {{}, kind("Option", {of})};
    if (name == "Some") return {{of}, kind("Option", {of})};
    throw NoAnswer{"an unknown construct"};
  }

  K patternType(const Node &node, Env &env) {
    const auto &k = node.kind;
    if (k == "any-pattern") return unknown();
    if (k == "name-pattern") {
      const auto own = unknown();
      env[node.name] = {own, false};
      return own;
    }
    if (k == "int-pattern") return kind("Int");
    if (k == "list-pattern") {
      const auto of = unknown();
      for (const auto &part : node.kids) same(of, patternType(part, env));
      return kind("List", {of});
    }
    if (k == "cons-pattern") {
      const auto list = kind("List", {patternType(kid(node, 0), env)});
      same(list, patternType(kid(node, 1), env));
      return list;
    }
    if (k == "tuple-pattern") {
      if (node.kids.size() < 2) throw NoAnswer{"a tuple of one"};
      std::vector<K> of;
      for (const auto &part : node.kids) of.push_back(patternType(part, env));
      return kind("(,)", std::move(of));
    }
    if (k == "construct-pattern" || k == "record-pattern") {
      const auto [parts, type] =
          construct(k == "record-pattern" ? "Point" : node.name);
      if (parts.size() != node.kids.size())
        throw NoAnswer{"a construct of another size"};
      for (std::size_t i = 0; i < parts.size(); ++i)
        same(parts[i], patternType(node.kids[i], env));
      return type;
    }
    throw NoAnswer{"no pattern"};
  }

  std::array<K, 3> operatorType(const std::string &op) {
    const auto a     = unknown();
    const auto truth = kind("Bool");
    if (op == "&&" || op == "||") return {truth, truth, truth};
    if (op == ":") return {a, kind("List", {a}), kind("List", {a})};
    if (op == "==" || op == "/=" || op == "<" || op == "<=" || op == ">" ||
        op == ">=")
      return {a, a, truth};
    if (op == "$") {
      const auto b = unknown();
      return {kind("->", {a, b}), a, b};
    }
    if (op == ".") {
      const auto b = unknown();
      const auto c = unknown();
      return {kind("->", {b, c}), kind("->", {a, b}), kind("->", {a, c})};
    }
    // `+` on fractions and `++` on texts: looked at when the sides are known.
    return {a, a, a};
  }

  K typeOf(const Node &node, const Env &env) {
    if (++depth_ > 50'000) throw NoAnswer{"it runs too long"};
    const auto &k = node.kind;
    if (k == "int") return kind("Int");
    if (k == "half") return kind("Float");
    if (k == "text") return kind("Text");
    if (k == "var") {
      const auto named = env.find(node.name);
      if (named == env.end()) throw NoAnswer{"an unknown name"};
      if (!named->second.general) return named->second.type;
      std::map<const Kind *, K> made;
      return copied(named->second.type, env, made);
    }
    if (k == "operator") {
      if (node.name != "+" && node.name != "*") throw NoAnswer{"an operator"};
      const auto number = kind("Int");
      return kind("->", {number, kind("->", {number, number})});
    }
    if (k == "construct" || k == "record") {
      const auto [parts, type] = construct(k == "record" ? "Point" : node.name);
      if (parts.size() != node.kids.size())
        throw NoAnswer{"a construct of another size"};
      for (std::size_t i = 0; i < parts.size(); ++i)
        same(parts[i], typeOf(node.kids[i], env));
      return type;
    }
    if (k == "list") {
      const auto of = unknown();
      for (const auto &part : node.kids) same(of, typeOf(part, env));
      return kind("List", {of});
    }
    if (k == "tuple") {
      if (node.kids.size() < 2) throw NoAnswer{"a tuple of one"};
      std::vector<K> of;
      for (const auto &part : node.kids) of.push_back(typeOf(part, env));
      return kind("(,)", std::move(of));
    }
    if (k == "infix-op") {
      const auto [left, right, out] = operatorType(node.name);
      same(left, typeOf(kid(node, 0), env));
      same(right, typeOf(kid(node, 1), env));
      const auto side = found(left)->name;
      if (node.name == "++" ? side != "List" && side != "Text"
          : node.name == "+" || node.name == "-" || node.name == "*"
              ? side != "Int" && side != "Float"
          : node.name == "/" || node.name == "%" ? side != "Int"
                                                 : false)
        throw NoAnswer{"an operator on something else"};
      if (found(out)->name == "Bool" && side == "->")
        throw NoAnswer{"functions compared"};
      return out;
    }
    if (k == "backtick" || k == "apply") {
      K at;
      std::size_t i = 0;
      if (k == "backtick") {
        at = typeOf(leaf("var", node.name), env);
      } else {
        at = typeOf(kid(node, 0), env);
        i  = 1;
      }
      if (i == node.kids.size()) throw NoAnswer{"a call with nothing"};
      for (; i < node.kids.size(); ++i) {
        const auto out = unknown();
        same(at, kind("->", {typeOf(node.kids[i], env), out}));
        at = out;
      }
      return at;
    }
    if (k == "if") {
      same(kind("Bool"), typeOf(kid(node, 0), env));
      const auto out = typeOf(kid(node, 1), env);
      same(out, typeOf(kid(node, 2), env));
      return out;
    }
    if (k == "let") {
      auto inner       = env;
      const auto value = typeOf(kid(node, 1), env);
      same(patternType(kid(node, 0), inner), value);
      return typeOf(kid(node, 2), inner);
    }
    if (k == "letrec") {
      auto inner       = env;
      const auto own   = unknown();
      inner[node.name] = {own, false};
      same(own, typeOf(kid(node, 0), inner));
      return typeOf(kid(node, 1), inner);
    }
    if (k == "fn") return function(node, env);
    if (k == "case") {
      const auto value = typeOf(kid(node, 0), env);
      const auto out   = unknown();
      for (std::size_t i = 1; i < node.kids.size(); ++i) {
        const auto &alternative = node.kids[i];
        if (alternative.kind != "alternative" || alternative.kids.size() < 2)
          throw NoAnswer{"a part is out of place"};
        auto inner = env;
        same(value, patternType(alternative.kids[0], inner));
        if (alternative.kids.size() > 2)
          same(kind("Bool"), typeOf(alternative.kids[1], inner));
        same(out, typeOf(alternative.kids.back(), inner));
      }
      return out;
    }
    if (k == "update") {
      const auto point = kind("Point");
      if (!point_) throw NoAnswer{"no Point"};
      same(point, typeOf(kid(node, 0), env));
      same(kind("Int"), typeOf(kid(node, 1), env));
      return point;
    }
    throw NoAnswer{"a part is out of place"};
  }

  const Node &program_;
  int depth_{0};
  bool tree_{false};
  bool point_{false};
};

// -- Running it
// -------------------------------------------------------------------

Ran runDriver(const std::string_view source) {
  using How = Ran::How;
  try {
    // As the command line runs it: on a worker that holds the library. It
    // serves many programs, but not all: a VM makes only so many closures.
    static std::optional<ProgramModules> modules;
    static int served = 0;
    if (!modules || ++served > 5'000) {
      modules.reset();
      auto opened = ProgramModules::open(ModuleOptions{}, EngineLimits{});
      if (!opened) return {.how = How::Broken, .text = opened.error()};
      modules.emplace(std::move(*opened));
      served = 0;
    }
    vlace::Driver driver;
    driver.onWorker(modules->worker());
    const auto result = driver.run(source);
    if (result) return {.how = How::Answered, .text = result->value};
    const auto &error = result.error();
    const auto text   = std::format("{} {}:{}: {}", error.phase, error.loc.line,
                                    error.loc.column, error.detail);
    if (saysUnsupported(error.detail))
      return {.how = How::Refused, .text = text};
    return {.how  = error.phase == "parse" || error.phase == "type" ||
                           error.phase == "check" || error.phase == "typecheck"
                        ? How::Rejected
                        : How::Failed,
            .text = text};
  } catch (const std::exception &error) {
    return {.how = How::Broken, .text = error.what()};
  }
}

/// The mesh answers with the term itself, so its text is put as `show` has it.
class Shown {
public:
  explicit Shown(const std::string_view text) : text_(text) {}
  std::string value() {
    const auto from = at_;
    while (at_ < text_.size() && text_[at_] != '(' && text_[at_] != ')' &&
           text_[at_] != ',')
      ++at_;
    const auto name = std::string{text_.substr(from, at_ - from)};
    std::vector<std::string> parts;
    if (at_ < text_.size() && text_[at_] == '(' && !name.empty()) {
      do {
        at_ += parts.empty() ? 1 : 2; // `(` or `, `
        parts.push_back(value());
      } while (at_ < text_.size() && text_[at_] == ',');
      ++at_;
    }
    return shown(name, parts);
  }

private:
  static std::string shown(const std::string &name,
                           const std::vector<std::string> &parts) {
    if (name == "Nil" || name == "[]") return "[]";
    if ((name == "Cons" || name == ":") && parts.size() == 2)
      return parts[1] == "[]" ? "[" + parts[0] + "]"
                              : "[" + parts[0] + ", " + parts[1].substr(1);
    std::string out;
    const bool tuple = name.starts_with("(") || name.contains("Tuple");
    for (const auto &part : parts)
      out += (out.empty() ? "" : tuple ? ", " : " ") + part;
    if (tuple) return "(" + out + ")";
    if (name == "true") return "True";
    if (name == "false") return "False";
    return name + (out.empty() ? "" : " " + out);
  }
  std::string_view text_;
  std::size_t at_{0};
};

Ran runMesh(const std::string_view source) {
  auto ran = runOnMesh(static_cast<int>(zigzag::vortex::mesh::Frontend::Vlace),
                       source);
  if (ran.how == Ran::How::Answered) ran.text = Shown{ran.text}.value();
  return ran;
}

std::optional<Node> plainer(const Node &node) {
  static const std::set<std::string_view> kKeep{
      "program", "def", "import", "data", "int", "alternative", "operator"};
  if (kKeep.contains(node.kind)) return std::nullopt;
  if (node.kind.ends_with("-pattern")) return leaf("any-pattern");
  if (node.kind == "text") return leaf("text", "a");
  return number(1);
}

} // namespace

const Language &vlace() {
  static const Language kVlace{
      .name     = "vlace",
      .generate = [](Choices &choices) { return Maker{choices}.program(); },
      .sourceOf = [](const Node &node) { return written(node); },
      .expectedOf =
          [](const Node &program) -> std::expected<Answer, std::string> {
        try {
          if (program.kids.empty()) throw NoAnswer{"nothing to do"};
          Checker{program}.run();
          return Answer{.text = Model{program}.run()};
        } catch (const NoAnswer &none) {
          return std::unexpected(none.why);
        }
      },
      .routes  = {{"driver", runDriver}, {"mesh", runMesh}},
      .plain   = {"program", "int", "var", "data", "import", "name-pattern",
                  "alternative", "any-pattern"},
      .plainer = plainer,
      .found   = vlaceFound(),
      .missing = vlaceMissing(),
      .copied  = {},
      .aside = {"record", "record pattern", "operator as function",
                "composition", "compare structures", "order of texts",
                "appended", "shadowing"},
      .comment = "--",
  };
  return kVlace;
}

} // namespace xanadu::fuzz
