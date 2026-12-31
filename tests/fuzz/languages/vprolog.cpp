/**
 * @file vprolog.cpp
 * @brief The Vprolog fuzzer: generated programs, and a model of Prolog's
 *        resolution with cut, the control goals and the library predicates.
 *
 * design/vlog-logic-extension.md leaves the meaning of a goal to Prolog, so
 * the model is ISO Prolog's, with SWI-Prolog's library. Where the two show a
 * term differently, `text` below follows Vprolog: operators stand before their
 * arguments, and a whole float shows as its integer.
 */
#include "frame.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <compare>
#include <exception>
#include <format>
#include <functional>
#include <map>
#include <memory>

#include "common/xanadu/vortex/logic_compile.hpp"
#include "common/xanadu/vortex/mesh_evaluator.hpp"
#include "common/xanadu/vortex/result_text.hpp"
#include "common/xanadu/vortex/vortex_core.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"
#include "common/xanadu/vprolog/compiler.hpp"
#include "common/xanadu/vprolog/parser.hpp"
#include "found.hpp"

namespace xanadu::fuzz {
namespace {

// -- The kinds, and their kids
// ----------------------------------------------------
//
// program        clause*, query
// clause         the head, a goal?
// query          a goal
// var, atom      `name`
// int            `number`
// half           `number` halves, a float
// list           elements; with a `name`, the last kid is its tail
// term-op        a compound: `name`, its arguments
// goal-op        the same as a goal; its arguments may be goals
// both, either   two goals
// then           condition, goal
// if             condition, goal, goal
// not            a goal
// cut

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
Node var(std::string name) { return leaf("var", std::move(name)); }
Node atom(std::string name) { return leaf("atom", std::move(name)); }
Node goal(std::string name, Kids kids) {
  return with("goal-op", std::move(kids), std::move(name));
}

// -- Making a program
// -------------------------------------------------------------

class Maker {
public:
  explicit Maker(Choices &choices) : c_(choices) {}

  Node program() {
    Kids kids;
    facts("d", 2 + c_.below(3), kids);
    facts("e", 2 + c_.below(2), kids);
    if (c_.uses("recursion", 40)) recursion(kids);
    if (c_.uses("rule", 60)) {
      const auto count = 1 + c_.below(3);
      for (std::size_t i = 0; i < count; ++i) {
        Kids clause{with("term-op", {argument(), var("Y")}, "r")};
        begin({"X", "Y"});
        numbers_ = {};
        clause.push_back(body(2 + c_.below(2), "Y"));
        kids.push_back(with("clause", std::move(clause)));
      }
      rules_ = true;
    }
    begin({});
    asking_ = true;
    kids.push_back(with("query", {body(2 + c_.below(3), {})}));
    return with("program", std::move(kids));
  }

private:
  Node argument() { return c_.chance(70) ? var("X") : constant(); }

  void begin(std::vector<std::string> names) {
    names_   = std::move(names);
    numbers_ = {};
    lists_   = {};
    next_    = 0;
  }

  Node constant() {
    switch (c_.below(5)) {
    case 0:
      return atom("a");
    case 1:
      return atom("b");
    case 2:
    case 3:
      return leaf("int", {}, static_cast<std::int64_t>(c_.below(4)));
    default:
      return c_.uses("compound") ? with("term-op", {leaf("int", {}, 1)}, "f")
                                 : atom("c");
    }
  }

  void facts(const std::string &name, const std::size_t count, Kids &into) {
    for (std::size_t i = 0; i < count; ++i)
      into.push_back(
          with("clause",
               {with("term-op",
                     {constant(),
                      leaf("int", {}, static_cast<std::int64_t>(c_.below(5)))},
                     name)}));
  }

  void recursion(Kids &into) {
    // Counts down, with or without a cut in the end case.
    Kids end{with("term-op", {leaf("int"), with("list", {})}, "n")};
    if (c_.uses("cut", 40)) end.push_back(leaf("cut"));
    into.push_back(with("clause", std::move(end)));
    into.push_back(with(
        "clause",
        {with("term-op", {var("N"), with("list", {var("N"), var("T")}, "|")},
              "n"),
         with("both",
              {goal(">", {var("N"), leaf("int")}),
               with("both",
                    {goal("is", {var("M"),
                                 with("term-op", {var("N"), leaf("int", {}, 1)},
                                      "-")}),
                     goal("n", {var("M"), var("T")})})})}));
    counts_ = true;
  }

  std::string fresh(const std::string &prefix) {
    return std::format("{}{}", prefix, next_++);
  }

  Node pick(const std::vector<std::string> &names) { return var(c_.of(names)); }

  Node arithmetic(const int depth) {
    if (depth <= 0 || c_.chance(30)) {
      if (!numbers_.empty() && c_.chance(70)) return pick(numbers_);
      if (c_.uses("float") && c_.chance(40))
        return leaf("half", {}, static_cast<std::int64_t>(c_.below(9)) - 2);
      return leaf("int", {}, static_cast<std::int64_t>(c_.below(9)) - 2);
    }
    if (c_.uses("minus sign") && c_.chance(30))
      return with("term-op", {arithmetic(depth - 1)}, "-");
    static constexpr std::array<std::string_view, 7> kOps{
        "+", "-", "*", "//", "mod", "rem", "/"};
    const auto op =
        std::string{kOps[c_.below(c_.uses("division") ? kOps.size() : 3)]};
    const bool whole = op == "//" || op == "mod" || op == "rem";
    Node left        = whole ? wholeNumber(depth - 1) : arithmetic(depth - 1);
    Node right = whole || op == "/" ? leaf("int", {}, c_.chance(50) ? 2 : -3)
                                    : arithmetic(depth - 1);
    return with("term-op", {std::move(left), std::move(right)}, op);
  }
  Node wholeNumber(int) {
    return leaf("int", {}, static_cast<std::int64_t>(c_.below(15)) - 7);
  }

  Node listTerm() {
    if (!lists_.empty() && c_.chance(60)) return pick(lists_);
    Kids kids;
    const auto count = c_.below(4);
    for (std::size_t i = 0; i < count; ++i)
      kids.push_back(
          c_.uses("list of terms")
              ? constant()
              : leaf("int", {}, static_cast<std::int64_t>(c_.below(4))));
    return with("list", std::move(kids));
  }

  Node anyBound() {
    if (!names_.empty() && c_.chance(50)) return pick(names_);
    return constant();
  }

  /// A goal that binds a new variable or tests old ones.
  Node simple() {
    const auto number = [&](std::string name) {
      names_.push_back(name);
      numbers_.push_back(std::move(name));
    };
    switch (c_.below(16)) {
    case 0:
    case 1:
    case 2: {
      const auto key = fresh("K");
      const auto to  = fresh("V");
      Node first     = c_.chance(60) ? var(key) : anyBound();
      if (first.name == key) names_.push_back(key);
      number(to);
      return goal(c_.chance(50) ? "d" : "e", {std::move(first), var(to)});
    }
    case 3:
    case 4: {
      const auto to = fresh("A");
      Node made     = goal("is", {var(to), arithmetic(2)});
      number(to);
      return made;
    }
    case 5: {
      static constexpr std::array<std::string_view, 6> kOps{
          "<", ">", "=<", ">=", "=:=", "=\\="};
      return goal(std::string{c_.of(kOps)}, {arithmetic(1), arithmetic(1)});
    }
    case 6: {
      const auto to = fresh("M");
      Node made     = goal("member", {var(to), listTerm()});
      names_.push_back(to);
      return made;
    }
    case 7:
      if (c_.uses("list predicate", 50)) {
        static constexpr std::array<std::string_view, 9> kOf{
            "reverse", "msort",       "sort",     "sum_list",   "length",
            "last",    "list_to_set", "max_list", "permutation"};
        const auto to   = fresh("L");
        const auto name = std::string{c_.of(kOf)};
        Node list =
            name == "sum_list" || name == "max_list" || name == "permutation"
                ? shortNumbers()
                : listTerm();
        Node made = goal(name, {std::move(list), var(to)});
        names_.push_back(to);
        if (name == "reverse" || name == "msort" || name == "sort" ||
            name == "list_to_set" || name == "permutation")
          lists_.push_back(to);
        return made;
      }
      break;
    case 8:
      if (c_.uses("append", 40)) {
        const auto one = fresh("L");
        const auto two = fresh("L");
        Node made      = c_.chance(50)
                             ? goal("append", {listTerm(), listTerm(), var(one)})
                             : goal("append", {var(one), var(two), listTerm()});
        names_.push_back(one);
        lists_.push_back(one);
        return made;
      }
      break;
    case 9:
      if (c_.uses("term inspection", 40)) {
        const auto to = fresh("T");
        names_.push_back(to);
        Node made = with("term-op", {anyBound(), constant()}, "g");
        switch (c_.below(4)) {
        case 0:
          return goal("=..", {std::move(made), var(to)});
        case 1:
          return goal("arg", {leaf("int", {},
                                   1 + static_cast<std::int64_t>(c_.below(3))),
                              std::move(made), var(to)});
        case 2:
          return goal("functor", {std::move(made), atom("g"), var(to)});
        default:
          return goal("copy_term", {std::move(made), var(to)});
        }
      }
      break;
    case 10: {
      static constexpr std::array<std::string_view, 9> kOps{
          "==", "\\==", "\\=", "=", "@<", "@>", "@=<", "@>=", "="};
      return goal(std::string{c_.of(kOps)}, {anyBound(), anyBound()});
    }
    case 11: {
      const auto to = fresh("B");
      number(to);
      return goal("between",
                  {leaf("int", {}, static_cast<std::int64_t>(c_.below(3))),
                   leaf("int", {}, static_cast<std::int64_t>(c_.below(5))),
                   var(to)});
    }
    case 12:
      if (counts_) {
        const auto to = fresh("L");
        names_.push_back(to);
        lists_.push_back(to);
        return goal(
            "n",
            {leaf("int", {}, static_cast<std::int64_t>(c_.below(4))), var(to)});
      }
      break;
    case 13:
      if (rules_) {
        const auto to = fresh("R");
        Node made     = goal("r", {anyBound(), var(to)});
        names_.push_back(to);
        return made;
      }
      break;
    case 14:
      if (c_.uses("type test")) {
        static constexpr std::array<std::string_view, 7> kTests{
            "atom",     "number",  "integer", "compound",
            "callable", "is_list", "atomic"};
        return goal(std::string{c_.of(kTests)}, {anyBound()});
      }
      break;
    default:
      break;
    }
    const auto to = fresh("U");
    Node made =
        goal("=", {var(to), c_.uses("compound")
                                ? with("term-op", {anyBound(), constant()}, "g")
                                : anyBound()});
    names_.push_back(to);
    return made;
  }

  Node shortNumbers() {
    Kids kids;
    for (std::size_t i = 0; i < 1 + c_.below(3); ++i)
      kids.push_back(leaf("int", {}, static_cast<std::int64_t>(c_.below(4))));
    return with("list", std::move(kids));
  }

  /// A goal over other goals. What is bound inside one of them alone is not
  /// used after it.
  Node compoundGoal(const int depth) {
    const auto names   = names_;
    const auto numbers = numbers_;
    const auto lists   = lists_;
    const auto back    = [&] {
      names_   = names;
      numbers_ = numbers;
      lists_   = lists;
    };
    const auto inner = [&](const std::size_t count) {
      Node made = body(count, {}, depth - 1);
      back();
      return made;
    };
    switch (c_.below(8)) {
    case 0:
      if (c_.uses("disjunction", 40)) {
        const auto to = fresh("O");
        Node made =
            with("either",
                 {goal("=", {var(to), constant()}),
                  with("both", {inner(1), goal("=", {var(to), constant()})})});
        names_.push_back(to);
        return made;
      }
      break;
    case 1:
      if (c_.uses("if", 40)) {
        const auto to        = fresh("I");
        const auto condition = inner(1);
        Node made = with("if", {condition, goal("=", {var(to), constant()}),
                                goal("=", {var(to), constant()})});
        names_.push_back(to);
        return made;
      }
      break;
    case 2:
      if (c_.uses("if without else")) return with("then", {inner(1), inner(1)});
      break;
    case 3:
      if (c_.uses("not", 40)) return with("not", {inner(1)});
      break;
    case 4:
      if (c_.uses("findall", 40)) {
        const auto to   = fresh("S");
        const auto each = fresh("E");
        Node of         = goal("member", {var(each), listTerm()});
        if (c_.chance(50))
          of = goal(c_.chance(50) ? "d" : "e", {atom("_"), var(each)});
        Node made = goal("findall", {var(each), std::move(of), var(to)});
        names_.push_back(to);
        lists_.push_back(to);
        return made;
      }
      break;
    case 5:
      if (c_.uses("bagof")) {
        const auto to   = fresh("S");
        const auto each = fresh("E");
        const auto key  = fresh("K");
        Node of         = goal("d", {var(key), var(each)});
        if (c_.chance(50)) of = with("term-op", {var(key), std::move(of)}, "^");
        Node made = goal(c_.chance(50) ? "bagof" : "setof",
                         {var(each), std::move(of), var(to)});
        names_.push_back(to);
        lists_.push_back(to);
        return made;
      }
      break;
    case 6:
      if (c_.uses("once")) {
        static constexpr std::array<std::string_view, 3> kOnes{"once", "ignore",
                                                               "call"};
        return goal(std::string{c_.of(kOnes)}, {inner(1 + c_.below(2))});
      }
      break;
    default:
      if (c_.uses("forall")) return goal("forall", {inner(1), inner(1)});
      if (c_.uses("aggregate")) {
        static constexpr std::array<std::string_view, 3> kWays{"sum", "max",
                                                               "bag"};
        const auto to   = fresh("S");
        const auto each = fresh("E");
        Node made       = goal("aggregate_all",
                               {c_.chance(30) ? atom("count")
                                              : with("term-op", {var(each)},
                                                     std::string{c_.of(kWays)}),
                                goal("d", {atom("_"), var(each)}), var(to)});
        names_.push_back(to);
        return made;
      }
      break;
    }
    return simple();
  }

  /// @p count goals; the last binds @p result where one is asked for.
  Node body(std::size_t count, const std::string &result, const int depth = 2) {
    std::vector<Node> goals;
    for (; count > 0; --count) {
      goals.push_back(depth > 0 && c_.chance(35) ? compoundGoal(depth)
                                                 : simple());
      if (c_.uses("cut", 40) && !asking_ && c_.chance(25))
        goals.push_back(leaf("cut"));
    }
    if (!result.empty()) goals.push_back(goal("=", {var(result), anyBound()}));
    Node out = std::move(goals.back());
    goals.pop_back();
    for (; !goals.empty(); goals.pop_back())
      out = with("both", {std::move(goals.back()), std::move(out)});
    return out;
  }

  Choices &c_;
  std::vector<std::string> names_;
  std::vector<std::string> numbers_;
  std::vector<std::string> lists_;
  int next_{0};
  bool counts_{false};
  bool rules_{false};
  bool asking_{false};
};

// -- Writing it
// -------------------------------------------------------------------

struct Operator {
  int priority;
  int left;
  int right;
};
/// ISO's table, for the operators that programs here have.
const std::map<std::string, Operator, std::less<>> kInfix{
    {"=", {700, 699, 699}},   {"\\=", {700, 699, 699}},
    {"==", {700, 699, 699}},  {"\\==", {700, 699, 699}},
    {"@<", {700, 699, 699}},  {"@>", {700, 699, 699}},
    {"@=<", {700, 699, 699}}, {"@>=", {700, 699, 699}},
    {"=..", {700, 699, 699}}, {"is", {700, 699, 699}},
    {"=:=", {700, 699, 699}}, {"=\\=", {700, 699, 699}},
    {"<", {700, 699, 699}},   {">", {700, 699, 699}},
    {"=<", {700, 699, 699}},  {">=", {700, 699, 699}},
    {"+", {500, 500, 499}},   {"-", {500, 500, 499}},
    {"*", {400, 400, 399}},   {"/", {400, 400, 399}},
    {"//", {400, 400, 399}},  {"mod", {400, 400, 399}},
    {"rem", {400, 400, 399}}, {"^", {200, 199, 200}},
};

std::string written(const Node &node, int most = 1200);

std::string joined(const Kids &kids, const std::size_t count) {
  std::string out;
  for (std::size_t i = 0; i < count && i < kids.size(); ++i)
    out += (i == 0 ? "" : ", ") + written(kids[i], 999);
  return out;
}

std::string written(const Node &node, const int most) {
  const auto &k  = node.kind;
  const auto kid = [&](const std::size_t i, const int priority) {
    return i < node.kids.size() ? written(node.kids[i], priority)
                                : std::string{"true"};
  };
  const auto at = [&](const int priority, std::string text) {
    return priority > most ? "(" + text + ")" : text;
  };
  if (k == "program") {
    std::string out;
    for (const auto &part : node.kids) out += written(part) + "\n";
    return out;
  }
  if (k == "clause")
    return kid(0, 1199) + (node.kids.size() > 1 ? " :- " + kid(1, 1199) : "") +
           ".";
  if (k == "query") return "?- " + kid(0, 1199) + ".";
  if (k == "int" || k == "half") {
    const auto text = k == "int"
                          ? std::to_string(node.number)
                          : std::format("{}{}.{}", node.number < 0 ? "-" : "",
                                        std::abs(node.number) / 2,
                                        node.number % 2 == 0 ? 0 : 5);
    // `2 - -1` is right as it is; `- -1` and `-1 ^ X` are not needed here.
    return node.number < 0 && most < 200 ? "(" + text + ")" : text;
  }
  if (k == "list") {
    if (node.kids.empty()) return "[]";
    if (node.name.empty())
      return "[" + joined(node.kids, node.kids.size()) + "]";
    return "[" + joined(node.kids, node.kids.size() - 1) + "|" +
           written(node.kids.back(), 999) + "]";
  }
  if (k == "both") return at(1000, kid(0, 999) + ", " + kid(1, 1000));
  if (k == "either") return "( " + kid(0, 1099) + " ; " + kid(1, 1100) + " )";
  if (k == "then") return "( " + kid(0, 1049) + " -> " + kid(1, 1050) + " )";
  if (k == "if")
    return "( " + kid(0, 1049) + " -> " + kid(1, 1050) + " ; " + kid(2, 1100) +
           " )";
  if (k == "not") return at(900, "\\+ " + kid(0, 900));
  if (k == "cut") return "!";
  if (k == "term-op" || k == "goal-op") {
    if (const auto op = kInfix.find(node.name);
        op != kInfix.end() && node.kids.size() == 2)
      return at(op->second.priority, kid(0, op->second.left) + " " + node.name +
                                         " " + kid(1, op->second.right));
    if (node.name == "-" && node.kids.size() == 1)
      // `-1` is a number and `- 1` may be read as one.
      return "-(" + kid(0, 999) + ")";
    if (node.kids.empty()) return node.name;
    return node.name + "(" + joined(node.kids, node.kids.size()) + ")";
  }
  return node.name;
}

// -- What it is to do
// -------------------------------------------------------------

struct NoAnswer {
  std::string why;
};
/// What the program does is to stop with an error.
struct Error {
  std::string what;
};

struct Term;
using T = std::shared_ptr<Term>;
struct Term {
  enum class Is : std::uint8_t { Var, Int, Float, Atom, Compound };
  Is is{Is::Atom};
  std::int64_t number{0};
  double real{0};
  std::string name{};
  std::vector<T> args{};
  T bound{};
};
using Is = Term::Is;

T makeInt(const std::int64_t n) {
  return std::make_shared<Term>(Term{.is = Is::Int, .number = n});
}
T makeFloat(const double x) {
  return std::make_shared<Term>(Term{.is = Is::Float, .real = x});
}
T makeAtom(std::string name) {
  return std::make_shared<Term>(Term{.is = Is::Atom, .name = std::move(name)});
}
T makeVar(const std::int64_t id) {
  return std::make_shared<Term>(Term{.is = Is::Var, .number = id});
}
T makeTerm(std::string name, std::vector<T> args) {
  if (args.empty()) return makeAtom(std::move(name));
  return std::make_shared<Term>(Term{
      .is = Is::Compound, .name = std::move(name), .args = std::move(args)});
}
T deref(T term) {
  while (term->is == Is::Var && term->bound) term = term->bound;
  return term;
}
bool isNil(const T &term) { return term->is == Is::Atom && term->name == "[]"; }
bool isCons(const T &term) {
  return term->is == Is::Compound && term->name == "." &&
         term->args.size() == 2;
}
T listOf(const std::vector<T> &items, T tail = makeAtom("[]")) {
  for (auto i = items.size(); i-- > 0;) tail = makeTerm(".", {items[i], tail});
  return tail;
}
/// The elements of a list that is closed, or none.
std::optional<std::vector<T>> itemsOf(T term) {
  std::vector<T> out;
  for (term = deref(term); isCons(term); term = deref(term->args[1]))
    out.push_back(term->args[0]);
  if (!isNil(term)) return std::nullopt;
  return out;
}

std::string text(const T &given) {
  const auto term = deref(given);
  switch (term->is) {
  case Is::Var:
    throw NoAnswer{"a variable in what is shown"};
  case Is::Int:
    return std::to_string(term->number);
  case Is::Float:
    // The sign of nothing is lost in the machine's arithmetic.
    return std::format("{}", term->real + 0.0);
  case Is::Atom:
    return term->name;
  case Is::Compound:
    break;
  }
  if (isCons(term)) {
    const auto items = itemsOf(term);
    if (!items) throw NoAnswer{"a list with an open end is shown"};
    std::string out;
    for (const auto &item : *items)
      out += (out.empty() ? "" : ", ") + text(item);
    return "[" + out + "]";
  }
  std::string out;
  for (const auto &arg : term->args)
    out += (out.empty() ? "" : ", ") + text(arg);
  return term->name + "(" + out + ")";
}

std::strong_ordering order(const T &one, const T &two) {
  const auto a    = deref(one);
  const auto b    = deref(two);
  const auto rank = [](const T &t) {
    switch (t->is) {
    case Is::Var:
      return 0;
    case Is::Int:
    case Is::Float:
      return 1;
    case Is::Atom:
      return 2;
    default:
      return 3;
    }
  };
  if (rank(a) != rank(b)) return rank(a) <=> rank(b);
  switch (rank(a)) {
  case 0:
    if (a == b) return std::strong_ordering::equal;
    throw NoAnswer{"the order of two variables"};
  case 1: {
    const auto value = [](const T &t) {
      return t->is == Is::Int ? static_cast<double>(t->number) : t->real;
    };
    if (a->is == Is::Int && b->is == Is::Int) return a->number <=> b->number;
    if (value(a) < value(b)) return std::strong_ordering::less;
    if (value(a) > value(b)) return std::strong_ordering::greater;
    // Of equals, the float is first.
    return (a->is == Is::Int) <=> (b->is == Is::Int);
  }
  case 2:
    return a->name <=> b->name;
  default:
    break;
  }
  if (a->args.size() != b->args.size())
    return a->args.size() <=> b->args.size();
  // A list cell's functor has another name in each Prolog.
  if (a->name != b->name) {
    if (isCons(a) || isCons(b)) throw NoAnswer{"the order of a list's functor"};
    return a->name <=> b->name;
  }
  for (std::size_t i = 0; i < a->args.size(); ++i)
    if (const auto part = order(a->args[i], b->args[i]); part != 0) return part;
  return std::strong_ordering::equal;
}

/// How a goal ended: by failing, or by going back to the place with a number.
using Back             = std::int64_t;
constexpr Back kFailed = 0;
using Then             = std::function<Back()>;

class Model {
public:
  explicit Model(const Node &program) : program_(program) {}

  Answer run() {
    const Node *query = nullptr;
    for (const auto &part : program_.kids) {
      if (part.kind == "query") {
        query = &part;
        continue;
      }
      if (part.kind != "clause" || part.kids.empty() ||
          part.kids[0].kind != "term-op")
        throw NoAnswer{"a part is out of place"};
      if (query != nullptr) throw NoAnswer{"a clause after the query"};
      clauses_[keyOf(part.kids[0].name, part.kids[0].kids.size())].push_back(
          &part);
    }
    if (query == nullptr || query->kids.empty())
      throw NoAnswer{"nothing is asked"};
    std::map<std::string, T> names;
    const auto goal = termOf(query->kids[0], names);
    std::string out;
    int solutions = 0;
    try {
      const auto level = ++levels_;
      solve(goal, level, [&]() -> Back {
        if (++solutions > 60) throw NoAnswer{"too many solutions"};
        std::string row;
        for (const auto &[name, term] : names) {
          if (name.starts_with('_')) continue;
          row += (row.empty() ? "" : ", ") + name + " = " + shown(term);
        }
        out += (out.empty() ? "" : "\n") + (row.empty() ? "true" : row);
        return kFailed;
      });
    } catch (const Error &) {
      return {.text = {}, .fails = true};
    }
    return {.text = out.empty() ? "false" : out};
  }

private:
  /// A variable that a solution leaves open shows as `_`, whatever it holds.
  static std::string shown(const T &term) {
    if (deref(term)->is == Is::Var) return "_";
    return text(term);
  }

  static std::string keyOf(const std::string &name, const std::size_t arity) {
    return std::format("{}/{}", name, arity);
  }

  T termOf(const Node &node, std::map<std::string, T> &names) {
    const auto &k   = node.kind;
    const auto each = [&](const std::size_t count) {
      std::vector<T> out;
      for (std::size_t i = 0; i < count; ++i)
        out.push_back(termOf(node.kids[i], names));
      return out;
    };
    const auto exactly = [&](const std::size_t count) {
      if (node.kids.size() != count) throw NoAnswer{"a part is missing"};
      return each(count);
    };
    if (k == "var") {
      auto &found = names[node.name];
      if (!found) found = makeVar(++variables_);
      return found;
    }
    // Written as an atom, but each `_` is a variable of its own.
    if (k == "atom")
      return node.name == "_" ? makeVar(++variables_) : makeAtom(node.name);
    if (k == "int") return makeInt(node.number);
    if (k == "half") return makeFloat(static_cast<double>(node.number) / 2);
    if (k == "list") {
      if (node.name.empty() || node.kids.empty())
        return listOf(each(node.kids.size()));
      if (node.kids.size() < 2) throw NoAnswer{"a tail alone"};
      return listOf(each(node.kids.size() - 1),
                    termOf(node.kids.back(), names));
    }
    if (k == "both") return makeTerm(",", exactly(2));
    if (k == "either") return makeTerm(";", exactly(2));
    if (k == "then") return makeTerm("->", exactly(2));
    if (k == "if") {
      const auto parts = exactly(3);
      return makeTerm(";", {makeTerm("->", {parts[0], parts[1]}), parts[2]});
    }
    if (k == "not") return makeTerm("\\+", exactly(1));
    if (k == "cut") return makeAtom("!");
    if (k == "term-op" || k == "goal-op") {
      if (kInfix.contains(node.name) && node.kids.size() != 2 &&
          !(node.name == "-" && node.kids.size() == 1))
        throw NoAnswer{"an operator without its sides"};
      if (node.kids.empty()) throw NoAnswer{"a term without arguments"};
      return makeTerm(node.name, each(node.kids.size()));
    }
    throw NoAnswer{"a part is out of place"};
  }

  // -- Binding

  void bind(const T &variable, const T &to) {
    variable->bound = to;
    trail_.push_back(variable);
  }
  void undo(const std::size_t mark) {
    while (trail_.size() > mark) {
      trail_.back()->bound.reset();
      trail_.pop_back();
    }
  }
  bool unify(const T &one, const T &two) {
    const auto a = deref(one);
    const auto b = deref(two);
    if (a == b) return true;
    if (a->is == Is::Var || b->is == Is::Var) {
      const auto &variable = a->is == Is::Var ? a : b;
      const auto &other    = a->is == Is::Var ? b : a;
      // A term that holds itself: ISO leaves it open.
      if (occurs(variable, other)) throw NoAnswer{"a cyclic term"};
      bind(variable, other);
      return true;
    }
    if (a->is != b->is) return false;
    switch (a->is) {
    case Is::Int:
      return a->number == b->number;
    case Is::Float:
      return a->real == b->real;
    case Is::Atom:
      return a->name == b->name;
    default:
      break;
    }
    if (a->name != b->name || a->args.size() != b->args.size()) return false;
    for (std::size_t i = 0; i < a->args.size(); ++i)
      if (!unify(a->args[i], b->args[i])) return false;
    return true;
  }
  static bool occurs(const T &variable, const T &in) {
    const auto term = deref(in);
    if (term == variable) return true;
    return std::ranges::any_of(
        term->args, [&](const T &arg) { return occurs(variable, arg); });
  }
  T copy(const T &given, std::map<const Term *, T> &made) {
    const auto term = deref(given);
    if (term->is == Is::Var) {
      auto &out = made[term.get()];
      if (!out) out = makeVar(++variables_);
      return out;
    }
    if (term->is != Is::Compound) return term;
    std::vector<T> args;
    for (const auto &arg : term->args) args.push_back(copy(arg, made));
    return makeTerm(term->name, std::move(args));
  }
  T copy(const T &term) {
    std::map<const Term *, T> made;
    return copy(term, made);
  }
  static void variablesOf(const T &given, std::vector<T> &out) {
    const auto term = deref(given);
    if (term->is == Is::Var && std::ranges::find(out, term) == out.end())
      out.push_back(term);
    for (const auto &arg : term->args) variablesOf(arg, out);
  }

  // -- Arithmetic

  T evaluate(const T &given) {
    const auto term = deref(given);
    if (term->is == Is::Int || term->is == Is::Float) return term;
    if (term->is == Is::Var) throw Error{"instantiation"};
    if (term->is == Is::Atom) throw Error{"type"};
    if (term->args.size() == 1 && term->name == "-") {
      const auto x = evaluate(term->args[0]);
      return x->is == Is::Int ? makeInt(whole(0, x->number, '-'))
                              : makeFloat(-x->real);
    }
    if (term->args.size() != 2) throw NoAnswer{"an unknown function"};
    const auto a     = evaluate(term->args[0]);
    const auto b     = evaluate(term->args[1]);
    const bool whole = a->is == Is::Int && b->is == Is::Int;
    const auto real  = [](const T &t) {
      return t->is == Is::Int ? static_cast<double>(t->number) : t->real;
    };
    const auto &op = term->name;
    if (op == "+" || op == "-" || op == "*") {
      if (whole) return makeInt(Model::whole(a->number, b->number, op[0]));
      return makeFloat(op == "+"   ? real(a) + real(b)
                       : op == "-" ? real(a) - real(b)
                                   : real(a) * real(b));
    }
    if (op == "/") {
      // The compiler's comment has it: `/` is always a float quotient.
      if (real(b) == 0) throw Error{"evaluation"};
      return makeFloat(real(a) / real(b));
    }
    if (op == "//" || op == "mod" || op == "rem") {
      if (!whole) throw Error{"type"};
      if (b->number == 0) throw Error{"evaluation"};
      if (b->number == -1 && a->number == INT64_MIN)
        throw NoAnswer{"a number too big"};
      if (op == "//") return makeInt(a->number / b->number);
      auto left = a->number % b->number;
      if (op == "mod" && left != 0 && (left < 0) != (b->number < 0))
        left += b->number;
      return makeInt(left);
    }
    throw NoAnswer{"an unknown function"};
  }
  static std::int64_t whole(const std::int64_t a, const std::int64_t b,
                            const char op) {
    std::int64_t out = 0;
    if (op == '+'   ? __builtin_add_overflow(a, b, &out)
        : op == '-' ? __builtin_sub_overflow(a, b, &out)
                    : __builtin_mul_overflow(a, b, &out))
      throw NoAnswer{"a number too big"};
    return out;
  }
  static std::partial_ordering numeric(const T &a, const T &b) {
    if (a->is == Is::Int && b->is == Is::Int) return a->number <=> b->number;
    const auto real = [](const T &t) {
      return t->is == Is::Int ? static_cast<double>(t->number) : t->real;
    };
    return real(a) <=> real(b);
  }

  // -- Resolution

  void step() {
    if (++steps_ > 30'000) throw NoAnswer{"it runs too long"};
  }

  /// The first solution of @p goal, its bindings kept.
  bool once(const T &goal) {
    const auto level = ++levels_;
    const auto place = ++levels_;
    const auto mark  = trail_.size();
    const auto back  = solve(goal, level, [&] { return place; });
    if (back == place) return true;
    undo(mark);
    if (back != kFailed && back != level) throw NoAnswer{"a lost cut"};
    return false;
  }

  /// Whether @p one and @p two unify, going on with @p then.
  Back unified(const T &one, const T &two, const Then &then) {
    const auto mark = trail_.size();
    if (unify(one, two)) {
      const auto back = then();
      if (back != kFailed) return back;
    }
    undo(mark);
    return kFailed;
  }

  std::vector<T> all(const T &shape, const T &goal) {
    std::vector<T> out;
    const auto mark = trail_.size();
    solve(goal, ++levels_, [&] {
      out.push_back(copy(shape));
      return kFailed;
    });
    undo(mark);
    return out;
  }

  Back solve(const T &given, const Back level, const Then &then) {
    step();
    if (++depth_ > 1'500) throw NoAnswer{"it goes too deep"};
    struct Out {
      int &depth;
      ~Out() { --depth; }
    } out{depth_};
    const auto goal = deref(given);
    if (goal->is == Is::Var) throw Error{"instantiation"};
    if (goal->is == Is::Int || goal->is == Is::Float) throw Error{"type"};
    const auto &name = goal->name;
    const auto &args = goal->args;
    const auto n     = args.size();
    const auto mark  = trail_.size();
    const auto when  = [&](const bool holds) {
      return holds ? then() : kFailed;
    };

    if (name == "true" && n == 0) return then();
    if ((name == "fail" || name == "false") && n == 0) return kFailed;
    if (name == "!" && n == 0) {
      const auto back = then();
      return back == kFailed ? level : back;
    }
    if (name == "," && n == 2)
      return solve(args[0], level, [&] { return solve(args[1], level, then); });
    if (name == ";" && n == 2) {
      const auto left = deref(args[0]);
      if (left->name == "->" && left->args.size() == 2) {
        if (once(left->args[0])) {
          const auto back = solve(left->args[1], level, then);
          if (back == kFailed) undo(mark);
          return back;
        }
        return solve(args[1], level, then);
      }
      const auto back = solve(left, level, then);
      return back == kFailed ? solve(args[1], level, then) : back;
    }
    if (name == "->" && n == 2) {
      if (!once(args[0])) return kFailed;
      const auto back = solve(args[1], level, then);
      if (back == kFailed) undo(mark);
      return back;
    }
    if (name == "\\+" && n == 1) {
      const bool held = once(args[0]);
      undo(mark);
      return when(!held);
    }

    // The program's own predicates come before the library's.
    if (const auto found = clauses_.find(keyOf(name, n));
        found != clauses_.end())
      return resolve(found->second, goal, then);
    return library(goal, then, mark);
  }

  Back resolve(const std::vector<const Node *> &clauses, const T &goal,
               const Then &then) {
    const auto level = ++levels_;
    for (const auto *clause : clauses) {
      const auto mark = trail_.size();
      std::map<std::string, T> names;
      const auto head = termOf(clause->kids[0], names);
      const auto body =
          clause->kids.size() > 1 ? termOf(clause->kids[1], names) : nullptr;
      if (unify(head, goal)) {
        const auto back = body ? solve(body, level, then) : then();
        if (back == level) {
          undo(mark);
          return kFailed;
        }
        if (back != kFailed) return back;
      }
      undo(mark);
    }
    return kFailed;
  }

  /// The elements of a list that a predicate must have closed to answer.
  static std::vector<T> closed(const T &list) {
    const auto items = itemsOf(list);
    if (!items) throw NoAnswer{"a list that is open or none"};
    return *items;
  }
  static std::vector<T> sorted(std::vector<T> items, const bool once) {
    std::ranges::stable_sort(
        items, [](const T &a, const T &b) { return order(a, b) < 0; });
    if (once)
      items.erase(
          std::ranges::unique(
              items, [](const T &a, const T &b) { return order(a, b) == 0; })
              .begin(),
          items.end());
    return items;
  }

  Back library(const T &goal, const Then &then, const std::size_t mark) {
    const auto &name = goal->name;
    const auto &args = goal->args;
    const auto n     = args.size();
    const auto when  = [&](const bool holds) {
      return holds ? then() : kFailed;
    };
    const auto is = [&](const std::string_view which, const std::size_t of) {
      return name == which && n == of;
    };
    /// Each of @p choices in turn as what @p place is.
    const auto anyOf = [&](const T &place, const std::vector<T> &choices) {
      for (const auto &choice : choices)
        if (const auto back = unified(place, choice, then); back != kFailed)
          return back;
      return kFailed;
    };

    if (is("=", 2)) return unified(args[0], args[1], then);
    if (is("\\=", 2)) {
      const bool same = unify(args[0], args[1]);
      undo(mark);
      return when(!same);
    }
    if (n == 2 && (name == "==" || name == "\\=="))
      return when(identical(args[0], args[1]) == (name == "=="));
    if (n == 2 && name.starts_with('@')) {
      const auto found = order(args[0], args[1]);
      return when(name == "@<"    ? found < 0
                  : name == "@>"  ? found > 0
                  : name == "@=<" ? found <= 0
                                  : found >= 0);
    }
    if (is("is", 2)) {
      const auto value = evaluate(args[1]);
      return unified(args[0], value, then);
    }
    if (n == 2 && (name == "<" || name == ">" || name == "=<" || name == ">=" ||
                   name == "=:=" || name == "=\\=")) {
      const auto left  = evaluate(args[0]);
      const auto found = numeric(left, evaluate(args[1]));
      return when(name == "<"     ? found < 0
                  : name == ">"   ? found > 0
                  : name == "=<"  ? found <= 0
                  : name == ">="  ? found >= 0
                  : name == "=:=" ? found == 0
                                  : found != 0);
    }
    if (n == 1) {
      const auto a      = deref(args[0]);
      const bool number = a->is == Is::Int || a->is == Is::Float;
      if (name == "atom") return when(a->is == Is::Atom);
      if (name == "number") return when(number);
      if (name == "integer") return when(a->is == Is::Int);
      if (name == "compound") return when(a->is == Is::Compound);
      if (name == "atomic") return when(number || a->is == Is::Atom);
      if (name == "callable")
        return when(a->is == Is::Atom || a->is == Is::Compound);
      if (name == "is_list") return when(itemsOf(a).has_value());
      if (name == "once" || name == "ignore") {
        const bool held = once(a);
        if (!held) return when(name == "ignore");
        const auto back = then();
        if (back == kFailed) undo(mark);
        return back;
      }
      if (name == "call") {
        const auto level = ++levels_;
        const auto back  = solve(a, level, then);
        if (back != level) return back;
        undo(mark);
        return kFailed;
      }
    }
    if (is("forall", 2)) {
      const bool broken =
          once(makeTerm(",", {args[0], makeTerm("\\+", {args[1]})}));
      undo(mark);
      return when(!broken);
    }
    if (is("findall", 3))
      return unified(args[2], listOf(all(args[0], args[1])), then);
    if (is("bagof", 3) || is("setof", 3))
      return gathered(args[0], args[1], args[2], name == "setof", then);
    if (is("aggregate_all", 3)) {
      const auto way = deref(args[0]);
      if (way->is == Is::Atom && way->name == "count")
        return unified(
            args[2],
            makeInt(static_cast<std::int64_t>(all(way, args[1]).size())), then);
      if (way->args.size() != 1) throw NoAnswer{"an unknown aggregate"};
      const auto items = all(way->args[0], args[1]);
      if (way->name == "bag") return unified(args[2], listOf(items), then);
      if (way->name == "sum") {
        T sum = makeInt(0);
        for (const auto &item : items)
          sum = evaluate(makeTerm("+", {sum, item}));
        return unified(args[2], sum, then);
      }
      if (way->name != "max") throw NoAnswer{"an unknown aggregate"};
      if (items.empty()) return kFailed;
      return unified(args[2], most(items), then);
    }
    if (is("copy_term", 2)) return unified(args[1], copy(args[0]), then);
    if (is("=..", 2)) {
      const auto a = deref(args[0]);
      if (a->is == Is::Var) throw NoAnswer{"a term made from a list"};
      auto parts = a->is == Is::Compound ? a->args : std::vector<T>{};
      if (isCons(a)) throw NoAnswer{"a list's functor"};
      parts.insert(parts.begin(),
                   a->is == Is::Compound ? makeAtom(a->name) : a);
      return unified(args[1], listOf(parts), then);
    }
    if (is("arg", 3)) {
      const auto a     = deref(args[1]);
      const auto which = deref(args[0]);
      if (which->is != Is::Int || a->is != Is::Compound)
        throw NoAnswer{"an argument by an open number"};
      if (which->number < 1 ||
          which->number > static_cast<std::int64_t>(a->args.size()))
        return kFailed;
      return unified(
          args[2], a->args[static_cast<std::size_t>(which->number) - 1], then);
    }
    if (is("functor", 3)) {
      const auto a = deref(args[0]);
      if (a->is == Is::Var || isCons(a))
        throw NoAnswer{"a term made of a name"};
      return unified(
          a->is == Is::Compound ? makeAtom(a->name) : a, args[1], [&] {
            return unified(makeInt(static_cast<std::int64_t>(a->args.size())),
                           args[2], then);
          });
    }
    if (is("between", 3)) {
      const auto low  = deref(args[0]);
      const auto high = deref(args[1]);
      if (low->is != Is::Int || high->is != Is::Int)
        throw NoAnswer{"an open range"};
      for (auto i = low->number; i <= high->number; ++i) {
        step();
        if (const auto back = unified(args[2], makeInt(i), then);
            back != kFailed)
          return back;
      }
      return kFailed;
    }
    if (is("member", 2)) return anyOf(args[0], closed(args[1]));
    if (is("append", 3)) {
      if (const auto left = itemsOf(args[0]))
        return unified(args[2], listOf(*left, args[1]), then);
      const auto whole = closed(args[2]);
      for (std::size_t i = 0; i <= whole.size(); ++i) {
        const auto cut  = whole.begin() + static_cast<std::ptrdiff_t>(i);
        const auto back = unified(args[0], listOf({whole.begin(), cut}), [&] {
          return unified(args[1], listOf({cut, whole.end()}), then);
        });
        if (back != kFailed) return back;
      }
      return kFailed;
    }
    if (n == 2) {
      if (name == "reverse") {
        auto items = closed(args[0]);
        std::ranges::reverse(items);
        return unified(args[1], listOf(items), then);
      }
      if (name == "msort" || name == "sort")
        return unified(args[1], listOf(sorted(closed(args[0]), name == "sort")),
                       then);
      if (name == "length")
        return unified(
            args[1], makeInt(static_cast<std::int64_t>(closed(args[0]).size())),
            then);
      if (name == "sum_list") {
        T sum = makeInt(0);
        for (const auto &item : closed(args[0]))
          sum = evaluate(makeTerm("+", {sum, item}));
        return unified(args[1], sum, then);
      }
      if (name == "max_list") {
        const auto items = closed(args[0]);
        return items.empty() ? kFailed : unified(args[1], most(items), then);
      }
      if (name == "last") {
        const auto items = closed(args[0]);
        return items.empty() ? kFailed : unified(args[1], items.back(), then);
      }
      if (name == "list_to_set") {
        std::vector<T> kept;
        for (const auto &item : closed(args[0]))
          if (std::ranges::none_of(
                  kept, [&](const T &old) { return identical(old, item); }))
            kept.push_back(item);
        return unified(args[1], listOf(kept), then);
      }
      if (name == "permutation") {
        const auto items = closed(args[0]);
        if (items.size() > 4) throw NoAnswer{"too many orders"};
        std::vector<std::size_t> at(items.size());
        for (std::size_t i = 0; i < at.size(); ++i) at[i] = i;
        do {
          std::vector<T> one;
          for (const auto i : at) one.push_back(items[i]);
          if (const auto back = unified(args[1], listOf(one), then);
              back != kFailed)
            return back;
        } while (std::ranges::next_permutation(at).found);
        return kFailed;
      }
    }
    throw NoAnswer{"a predicate that the model has not: " + name};
  }

  T most(const std::vector<T> &items) {
    T out = evaluate(items[0]);
    for (const auto &item : items)
      if (const auto value = evaluate(item); numeric(value, out) > 0)
        out = value;
    return out;
  }

  static bool identical(const T &one, const T &two) {
    const auto a = deref(one);
    const auto b = deref(two);
    if (a == b) return true;
    if (a->is != b->is || a->is == Is::Var) return false;
    if (a->number != b->number || a->real != b->real || a->name != b->name ||
        a->args.size() != b->args.size())
      return false;
    for (std::size_t i = 0; i < a->args.size(); ++i)
      if (!identical(a->args[i], b->args[i])) return false;
    return true;
  }

  Back gathered(const T &shape, const T &given, const T &list, const bool set,
                const Then &then) {
    // The variables that are free in the goal and neither in the shape nor
    // under a `^` tell the answers apart.
    auto goal = deref(given);
    std::vector<T> known;
    variablesOf(shape, known);
    while (goal->name == "^" && goal->args.size() == 2) {
      variablesOf(goal->args[0], known);
      goal = deref(goal->args[1]);
    }
    std::vector<T> inGoal;
    variablesOf(goal, inGoal);
    std::vector<T> free;
    for (const auto &variable : inGoal)
      if (std::ranges::find(known, variable) == known.end())
        free.push_back(variable);
    const auto witness = makeTerm("v", free);
    auto rows          = all(makeTerm("-", {witness, shape}), goal);
    if (rows.empty()) return kFailed;
    std::ranges::stable_sort(rows, [](const T &a, const T &b) {
      return order(a->args[0], b->args[0]) < 0;
    });
    for (std::size_t i = 0; i < rows.size();) {
      std::vector<T> group;
      const auto key = rows[i]->args[0];
      for (; i < rows.size() && order(rows[i]->args[0], key) == 0; ++i)
        group.push_back(rows[i]->args[1]);
      const auto back = unified(witness, key, [&] {
        return unified(list, listOf(set ? sorted(group, true) : group), then);
      });
      if (back != kFailed) return back;
    }
    return kFailed;
  }

  const Node &program_;
  std::map<std::string, std::vector<const Node *>> clauses_;
  std::vector<T> trail_;
  std::int64_t variables_{0};
  Back levels_{0};
  std::size_t steps_{0};
  int depth_{0};
};

// -- Running it
// -------------------------------------------------------------------

/// A variable's own name in place of a value, as `X`, `_G3` or `_`; the mesh
/// has nothing there. No program here has the atom without a letter.
bool open(const std::string &value) {
  return value.empty() || value[0] == '_' ||
         (value[0] >= 'A' && value[0] <= 'Z');
}

Ran runCompiler(const std::string_view source) {
  using How = Ran::How;
  std::string out;
  try {
    zigzag::ArenaManifold arena;
    zigzag::vortex::VortexCore core{arena};
    zigzag::vortex::VortexVM vm{core};
    vprolog::Compiler compiler{core, vm};
    std::ignore =
        vm.setHostService(std::string{zigzag::vortex::kOutputService},
                          [&](const zigzag::vortex::HostRequest &request)
                              -> zigzag::vortex::HostAnswer {
                            out += zigzag::vortex::hostText(request);
                            return std::nullopt;
                          });
    vprolog::Parser parser(source);
    const auto program = parser.parseProgram();
    compiler.compileProgram(program);
    for (const auto &clause : program.clauses) {
      if (!clause.isQuery) continue;
      std::size_t found = 0;
      const auto query  = compiler.compileQuery(clause);
      compiler.eachSolution(
          query,
          [&](const zigzag::vortex::LogicSolution &solution) {
            ++found;
            const std::map<std::string, std::string> sorted{
                solution.formatted.begin(), solution.formatted.end()};
            std::string row;
            for (const auto &[name, value] : sorted) {
              if (name.starts_with('_')) continue;
              row += (row.empty() ? "" : ", ") + name + " = " +
                     (open(value) ? "_" : value);
            }
            out += (out.empty() ? "" : "\n") + (row.empty() ? "true" : row);
            return true;
          },
          200);
      if (found == 0) out += (out.empty() ? "" : "\n") + std::string{"false"};
    }
    return {.how = How::Answered, .text = std::move(out)};
  } catch (const zigzag::vortex::logic::LogicRefusal &refusal) {
    const std::string_view why{refusal.what()};
    // A run that stops with an error says so by the same type.
    if (why.contains("error:") || why.contains("resolution failed"))
      return {.how = How::Failed, .text = std::string{why}};
    return {.how = How::Refused, .text = std::string{why}};
  } catch (const vprolog::ParseError &error) {
    return {.how = How::Rejected, .text = error.what()};
  } catch (const std::exception &error) {
    const std::string_view why{error.what()};
    if (why.contains("error:") || why.contains("resolution failed"))
      return {.how = How::Failed, .text = std::string{why}};
    return {.how = How::Broken, .text = std::string{why}};
  }
}

/// The mesh answers nothing where a goal has no solution, and names a
/// variable that is open.
Ran runMesh(const std::string_view source) {
  auto ran = runOnMesh(
      static_cast<int>(zigzag::vortex::mesh::Frontend::Vprolog), source);
  if (ran.how != Ran::How::Answered) return ran;
  if (ran.text.empty()) return {.how = ran.how, .text = "false"};
  std::string out;
  for (std::size_t from = 0; from < ran.text.size();) {
    const auto end = std::min(ran.text.find('\n', from), ran.text.size());
    std::map<std::string, std::string> row;
    // `A = 1, B = f(x, y)`: a name starts a part, so a part is where one is.
    const std::string_view line{ran.text.data() + from, end - from};
    std::size_t at = 0;
    while (at < line.size() && line.contains(" = ")) {
      const auto equals = line.find(" = ", at);
      auto next         = line.size();
      for (auto comma = line.find(", ", equals); comma != line.npos;
           comma      = line.find(", ", comma + 2)) {
        const auto after = line.find(" = ", comma);
        if (after != line.npos &&
            line.substr(comma + 2, after - comma - 2).find_first_of(" ,()[]") ==
                line.npos) {
          next = comma;
          break;
        }
      }
      row.emplace(line.substr(at, equals - at),
                  line.substr(equals + 3, next - equals - 3));
      at = std::min(next + 2, line.size());
    }
    std::string text;
    for (const auto &[name, value] : row)
      if (!name.starts_with('_'))
        text += (text.empty() ? "" : ", ") + name + " = " +
                (open(value) ? "_" : value);
    out += (out.empty() ? "" : "\n") + (text.empty() ? "true" : text);
    from = end + 1;
  }
  return {.how = ran.how, .text = std::move(out)};
}

std::optional<Node> plainer(const Node &node) {
  static const std::set<std::string_view> kGoals{
      "goal-op", "both", "either", "then", "if", "not", "cut"};
  static const std::set<std::string_view> kKeep{"program", "clause", "query",
                                                "int", "var"};
  if (kKeep.contains(node.kind)) return std::nullopt;
  if (kGoals.contains(node.kind))
    return goal("=", {leaf("int", {}, 1), leaf("int", {}, 1)});
  return leaf("int", {}, 1);
}

} // namespace

const Language &vprolog() {
  static const Language kVprolog{
      .name     = "vprolog",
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
      .routes  = {{"compiler", runCompiler}, {"mesh", runMesh}},
      .plain   = {"program", "clause", "query", "var", "atom", "int", "both"},
      .plainer = plainer,
      .found   = vprologFound(),
      .missing = vprologMissing(),
      .copied  = {},
      .aside   = {},
      .comment = "%",
  };
  return kVprolog;
}

} // namespace xanadu::fuzz
