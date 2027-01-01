/**
 * @file vicon.cpp
 * @brief The Vicon fuzzer: generated programs, and a model of
 *        design/vicon-goal-directed-language.md, where an expression gives
 *        its results one at a time to whoever asks for the next.
 */
#include "frame.hpp"

#include <algorithm>
#include <array>
#include <exception>
#include <format>
#include <map>
#include <memory>
#include <variant>

#include "common/xanadu/vicon/driver.hpp"
#include "common/xanadu/vortex/mesh_evaluator.hpp"
#include "found.hpp"

namespace xanadu::fuzz {
namespace {

// -- The kinds, and their kids
// ----------------------------------------------------
//
// program   global*, proc*, statements
// global    the starting value, or none; `name`
// proc      param*, block; `name`
// param     its default, or none; `name`
// block     statements; braces where it is an expression
// int, str, null, fail, var
// neg, elements                 e
// arith-op, compare-op, text-op left, right; `name` is the operator
// concat, alt, limit, and       left, right
// to                            from, to, by?
// if                            condition, then, else?
// while, until, every           e, body?
// set, set back                 a value; `name`
// call                          arguments; `name`
// write, delay, return          e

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

struct Procedure {
  std::string name;
  std::size_t params{0};
  std::size_t defaults{0};
};

class Maker {
public:
  explicit Maker(Choices &choices) : c_(choices) {}

  Node program() {
    Kids kids;
    if (c_.uses("global"))
      for (std::size_t i = 0; i < 1 + c_.below(2); ++i) {
        const auto name = std::format("g{}", i);
        kids.push_back(with("global", {number()}, name));
        globals_.push_back(name);
      }
    if (c_.uses("procedure", 40)) {
      const auto count = 1 + c_.below(2);
      for (std::size_t i = 0; i < count; ++i) kids.push_back(procedure(i));
    }
    ints_.clear();
    for (std::size_t i = 0; i < 2; ++i) {
      const auto name = std::format("v{}", i);
      kids.push_back(with("set", {number()}, name));
      ints_.push_back(name);
    }
    if (c_.uses("text")) {
      kids.push_back(with("set", {text()}, "s0"));
      texts_.emplace_back("s0");
    }
    const auto count = 1 + c_.below(3);
    for (std::size_t i = 0; i < count; ++i) kids.push_back(statement(2));
    // What the program itself gives: its last statement's results.
    kids.push_back(c_.chance(30) && !texts_.empty() ? textValue(2) : value(3));
    return with("program", std::move(kids));
  }

private:
  Node number() {
    return leaf("int", {}, static_cast<std::int64_t>(c_.below(8)));
  }
  Node text() {
    static constexpr std::array<std::string_view, 6> kTexts{"a",  "b", "ab",
                                                            "ba", "",  "abc"};
    return leaf("str", std::string{c_.of(kTexts)});
  }

  Node procedure(const std::size_t which) {
    Procedure made{.name = std::format("p{}", which), .params = c_.below(3)};
    Kids kids;
    ints_.clear();
    texts_.clear();
    for (std::size_t i = 0; i < made.params; ++i) {
      const auto name = std::format("a{}", i);
      Kids fallback;
      // A default may read the parameters before it.
      if (i + 1 == made.params && c_.uses("default")) {
        fallback.push_back(value(1));
        ++made.defaults;
      }
      kids.push_back(with("param", std::move(fallback), name));
      ints_.push_back(name);
    }
    Kids body;
    if (c_.chance(50)) {
      body.push_back(with("set", {value(1)}, "t"));
      ints_.emplace_back("t");
    }
    if (c_.chance(40)) body.push_back(statement(1));
    if (c_.uses("return"))
      body.push_back(with("return", {value(2)}));
    else
      body.push_back(value(2));
    kids.push_back(with("block", std::move(body)));
    procedures_.push_back(made);
    return with("proc", std::move(kids), made.name);
  }

  std::string intName() {
    if (!globals_.empty() && (ints_.empty() || c_.chance(25)))
      return c_.of(globals_);
    return ints_.empty() ? std::string{} : c_.of(ints_);
  }

  /// An expression that gives one number.
  Node single(const int depth) {
    const auto pick = c_.below(depth <= 0 ? 3 : 7);
    const auto name = pick < 2 ? intName() : std::string{};
    if (!name.empty()) return leaf("var", name);
    if (pick < 3) return number();
    if (pick == 3) return with("neg", {single(depth - 1)});
    if (pick == 4 && !procedures_.empty()) return call(depth - 1);
    if (pick == 5 && c_.uses("if value"))
      return with("if",
                  {condition(depth - 1), single(depth - 1), single(depth - 1)});
    static constexpr std::array<std::string_view, 5> kOps{"+", "-", "*", "/",
                                                          "%"};
    const auto op = std::string{c_.of(kOps)};
    Node right =
        op == "/" || op == "%"
            ? leaf("int", {}, 1 + static_cast<std::int64_t>(c_.below(4)))
            : single(depth - 1);
    return with("arith-op", {single(depth - 1), std::move(right)}, op);
  }

  Node call(const int depth) {
    const auto &made = c_.of(procedures_);
    Kids kids;
    const auto given =
        made.params - (made.defaults != 0 && c_.chance(60) ? 1 : 0);
    for (std::size_t i = 0; i < given; ++i)
      kids.push_back(c_.uses("delay") && c_.chance(50)
                         ? with("delay", {single(depth - 1)})
                         : single(depth - 1));
    return with("call", std::move(kids), made.name);
  }

  /// An expression that may give any number of numbers.
  Node value(const int depth) {
    if (depth <= 0) return single(0);
    switch (c_.below(9)) {
    case 0:
      if (c_.uses("alternation", 40))
        return with("alt", {value(depth - 1), value(depth - 1)});
      break;
    case 1:
      if (c_.uses("to", 40)) {
        Kids kids{single(depth - 1), single(depth - 1)};
        if (c_.uses("by"))
          kids.push_back(leaf("int", {}, c_.chance(50) ? -1 : 2));
        return with("to", std::move(kids));
      }
      break;
    case 2:
      if (c_.uses("limit", 40))
        return with("limit", {value(depth - 1), number()});
      break;
    case 3:
      if (c_.uses("conjunction"))
        return with("and",
                    {c_.chance(50) ? value(depth - 1) : condition(depth - 1),
                     value(depth - 1)});
      break;
    case 4:
      return condition(depth - 1);
    case 5:
      if (c_.uses("block value"))
        return with("block", {statement(depth - 1), value(depth - 1)});
      break;
    case 6: {
      // An operator over whatever its operands give.
      return with("arith-op", {value(depth - 1), value(depth - 1)},
                  c_.chance(50) ? "+" : "*");
    }
    case 7:
      if (c_.uses("if value"))
        return with("if",
                    {condition(depth - 1), value(depth - 1), value(depth - 1)});
      break;
    default:
      break;
    }
    return single(depth);
  }

  Node textValue(const int depth) {
    if (depth <= 0 || c_.chance(30))
      return texts_.empty() || c_.chance(40) ? text()
                                             : leaf("var", c_.of(texts_));
    switch (c_.below(4)) {
    case 0:
      if (c_.uses("elements")) return with("elements", {textValue(depth - 1)});
      break;
    case 1:
      if (c_.uses("alternation", 40))
        return with("alt", {textValue(depth - 1), textValue(depth - 1)});
      break;
    case 2: {
      static constexpr std::array<std::string_view, 6> kOps{
          "<<", "<<=", "==", "~==", ">>", ">>="};
      return with("text-op", {textValue(depth - 1), textValue(depth - 1)},
                  std::string{c_.of(kOps)});
    }
    default:
      break;
    }
    return with("concat", {textValue(depth - 1),
                           c_.uses("number as text") && c_.chance(30)
                               ? single(0)
                               : textValue(depth - 1)});
  }

  Node condition(const int depth) {
    static constexpr std::array<std::string_view, 6> kOps{"<",  "<=", "=",
                                                          "~=", ">",  ">="};
    Node left = single(depth - 1);
    if (c_.uses("chained comparison"))
      left = with("compare-op", {std::move(left), single(depth - 1)},
                  std::string{c_.of(kOps)});
    return with("compare-op",
                {std::move(left), c_.uses("goal in condition")
                                      ? value(depth - 1)
                                      : single(depth - 1)},
                std::string{c_.of(kOps)});
  }

  /// A statement, whose results nobody asks for.
  Node statement(const int depth) {
    const auto name = intName();
    switch (c_.below(8)) {
    case 0:
      if (c_.uses("every", 50)) {
        // The loop's own variable: what it holds after the loop is asked for
        // only with "sum in every".
        const auto own = std::format("x{}", loops_++);
        ints_.push_back(own);
        Node body = with("write", {single(depth - 1)});
        if (c_.uses("sum in every") && !name.empty())
          body = with(
              "set",
              {with("arith-op", {leaf("var", name), leaf("var", own)}, "+")},
              name);
        ints_.pop_back();
        return with("every",
                    {with("set", {value(depth)}, own), std::move(body)});
      }
      break;
    case 1:
    case 2:
      if (c_.uses(depth % 2 == 0 ? "while" : "until", 50)) {
        const auto own = std::format("i{}", loops_++);
        ints_.push_back(own);
        const Node limit =
            leaf("int", {}, 1 + static_cast<std::int64_t>(c_.below(3)));
        Kids body{with(
            "set",
            {with("arith-op", {leaf("var", own), leaf("int", {}, 1)}, "+")},
            own)};
        body.push_back(c_.uses("generator in loop")
                           ? with("write", {value(1)})
                           : with("write", {single(1)}));
        if (c_.uses("sum in while") && !name.empty())
          body.push_back(with(
              "set",
              {with("arith-op", {leaf("var", name), leaf("var", own)}, "+")},
              name));
        ints_.pop_back();
        const bool loop = depth % 2 == 0;
        return with("block",
                    {with("set", {leaf("int")}, own),
                     with(loop ? "while" : "until",
                          {with("compare-op", {leaf("var", own), limit},
                                loop ? "<" : ">="),
                           with("block", std::move(body))})});
      }
      break;
    case 3:
      return with("if", {condition(depth), with("write", {single(depth)}),
                         with("write", {number()})});
    case 4:
      if (c_.uses("if without else"))
        return with("if", {condition(depth), with("write", {single(depth)})});
      break;
    case 5:
      if (c_.uses("set back") && !name.empty())
        return with("if", {with("and", {with("set back", {single(1)}, name),
                                        condition(1)}),
                           with("write", {leaf("var", name)}),
                           with("write", {leaf("var", name)})});
      break;
    case 6:
      if (c_.uses("failing statement")) return condition(depth);
      break;
    default:
      break;
    }
    if (c_.chance(50) && !name.empty())
      return with("set", {c_.uses("generator set") ? value(1) : single(depth)},
                  name);
    if (!texts_.empty() && c_.chance(40))
      return with("write", {textValue(depth)});
    return with("write",
                {c_.uses("generator written") ? value(1) : single(depth)});
  }

  Choices &c_;
  std::vector<std::string> ints_;
  std::vector<std::string> texts_;
  std::vector<std::string> globals_;
  std::vector<Procedure> procedures_;
  int loops_{0};
};

// -- Writing it
// -------------------------------------------------------------------

/// How tightly each kind binds, by the table in vicon/parser.hpp.
int tightness(const Node &node) {
  if (node.kind == "and") return 1;
  if (node.kind == "set" || node.kind == "set back") return 3;
  if (node.kind == "to") return 4;
  if (node.kind == "alt") return 5;
  if (node.kind == "compare-op" || node.kind == "text-op") return 6;
  if (node.kind == "concat") return 7;
  if (node.kind == "arith-op")
    return node.name == "+" || node.name == "-" ? 8 : 9;
  if (node.kind == "limit") return 10;
  if (node.kind == "neg" || node.kind == "elements") return 11;
  if (node.kind == "int" && node.number < 0) return 11;
  if (node.kind == "if" || node.kind == "while" || node.kind == "until" ||
      node.kind == "every" || node.kind == "return")
    return 0;
  return 12;
}

std::string written(const Node &node);

std::string inside(const Node &node, const int atLeast) {
  auto text = written(node);
  return tightness(node) < atLeast ? "(" + text + ")" : text;
}

std::string joined(const Kids &kids, const std::string_view between) {
  std::string out;
  for (const auto &kid : kids)
    out += (out.empty() ? "" : std::string{between}) + written(kid);
  return out;
}

std::string written(const Node &node) {
  const auto kid = [&](const std::size_t i, const int atLeast) {
    return i < node.kids.size() ? inside(node.kids[i], atLeast)
                                : std::string{"&null"};
  };
  const auto infix = [&](const std::string_view op, const int left,
                         const int right) {
    return kid(0, left) + ' ' + std::string{op} + ' ' + kid(1, right);
  };
  const auto &k = node.kind;
  const int own = tightness(node);
  if (k == "program") return joined(node.kids, "\n") + "\n";
  if (k == "global")
    return "global " + node.name +
           (node.kids.empty() ? "" : " := " + kid(0, 0));
  if (k == "proc") {
    std::string params;
    for (const auto &part : node.kids) {
      if (part.kind != "param") continue;
      params += (params.empty() ? "" : ", ") + part.name;
      if (!part.kids.empty()) params += " := " + written(part.kids[0]);
    }
    std::string body;
    if (!node.kids.empty() && node.kids.back().kind == "block")
      for (const auto &line : node.kids.back().kids)
        body += "  " + written(line) + "\n";
    return std::format("procedure {}({})\n{}end", node.name, params, body);
  }
  if (k == "block") return "{ " + joined(node.kids, "; ") + " }";
  if (k == "int") return std::to_string(node.number);
  if (k == "str") return '"' + node.name + '"';
  if (k == "null") return "&null";
  if (k == "fail") return "&fail";
  if (k == "var") return node.name;
  // `--1` would be another word.
  if (k == "neg") return "-" + kid(0, 12);
  if (k == "elements") return "!" + kid(0, 12);
  if (k == "arith-op" || k == "compare-op" || k == "text-op")
    return infix(node.name, own, own + 1);
  if (k == "concat") return infix("||", own, own + 1);
  if (k == "and") return infix("&", own, own + 1);
  if (k == "alt") return infix("|", own + 1, own);
  if (k == "limit") return infix("\\", own, own + 1);
  if (k == "to")
    return infix("to", own + 1, own + 1) +
           (node.kids.size() > 2 ? " by " + kid(2, own + 1) : "");
  if (k == "if")
    return "if " + kid(0, 1) + " then " + kid(1, 1) +
           (node.kids.size() > 2 ? " else " + kid(2, 1) : "");
  if (k == "while" || k == "until" || k == "every")
    return std::string{k} + " " + kid(0, 1) +
           (node.kids.size() > 1 ? " do " + kid(1, 1) : "");
  if (k == "set") return node.name + " := " + kid(0, own);
  if (k == "set back") return node.name + " <- " + kid(0, own);
  if (k == "call") return node.name + "(" + joined(node.kids, ", ") + ")";
  if (k == "return") return "return " + kid(0, 1);
  return std::string{k} + "(" + joined(node.kids, ", ") + ")";
}

// -- What it is to do
// -------------------------------------------------------------

struct NoAnswer {
  std::string why;
};

struct Later;
using Value = std::variant<std::monostate, std::int64_t, std::string,
                           std::shared_ptr<Later>>;
using Names = std::map<std::string, Value>;

/// A delayed expression with the names it sees.
struct Later {
  const Node *expression;
  std::shared_ptr<Names> names;
  bool inProcedure{false};
};

/// What an asker does with a result: takes it and wants the next, wants no
/// more, or (from inside a procedure) the procedure has returned.
enum class Then : std::uint8_t { More, Stop, Returned };
using Take = std::function<Then(const Value &)>;

class Model {
public:
  explicit Model(const Node &program) : program_(program) {}

  std::string run() {
    top_ = std::make_shared<Names>();
    Kids statements;
    for (const auto &part : program_.kids) {
      if (part.kind == "global") {
        // A starting value is worked out when it is first read, which a
        // literal does not show.
        if (part.kids.size() != 1 || part.kids[0].kind != "int")
          throw NoAnswer{"a global's starting value"};
        (*globals_)[part.name] = Value{part.kids[0].number};
      } else if (part.kind == "proc") {
        if (part.kids.empty() || part.kids.back().kind != "block")
          throw NoAnswer{"a procedure without a body"};
        procedures_[part.name] = &part;
      } else {
        statements.push_back(part);
      }
    }
    if (statements.empty()) throw NoAnswer{"nothing to do"};
    // A result of the program that is a `write` shows once and not twice; no
    // rule in the design says which, so none is asked for.
    if (const auto &last = statements.back();
        last.kind != "every" && last.kind != "while" && last.kind != "until" &&
        writes(last))
      throw NoAnswer{"a write among the results"};
    const Frame frame{.names = top_};
    sequence(statements, frame, [&](const Value &value) {
      look(value, frame, [&](const Value &seen) {
        lines_.push_back(textOf(seen));
        return Then::More;
      });
      return Then::More;
    });
    // The mesh is given room for 2,000.
    if (lines_.size() > 1'900) throw NoAnswer{"too many results"};
    std::string out;
    for (std::size_t i = 0; i < lines_.size(); ++i)
      out += (i == 0 ? "" : "\n") + lines_[i];
    return out;
  }

private:
  struct Frame {
    std::shared_ptr<Names> names;
    bool inProcedure{false};
  };

  static bool writes(const Node &node) {
    return node.kind == "write" || std::ranges::any_of(node.kids, writes);
  }

  static std::string textOf(const Value &value) {
    if (const auto *n = std::get_if<std::int64_t>(&value))
      return std::to_string(*n);
    if (const auto *text = std::get_if<std::string>(&value)) return *text;
    return "";
  }
  static std::int64_t numberOf(const Value &value) {
    if (const auto *n = std::get_if<std::int64_t>(&value)) return *n;
    throw NoAnswer{"a number is wanted"};
  }
  static const Node &kid(const Node &node, const std::size_t i) {
    if (i >= node.kids.size()) throw NoAnswer{"a part is missing"};
    return node.kids[i];
  }

  Value *find(const std::string &name, const Frame &frame) {
    if (const auto found = frame.names->find(name); found != frame.names->end())
      return &found->second;
    if (const auto found = globals_->find(name); found != globals_->end())
      return &found->second;
    // A procedure sees what the file run as a program set.
    if (const auto found = top_->find(name); found != top_->end())
      return &found->second;
    return nullptr;
  }
  /// Every name as it is now, which a delayed expression sees from here on.
  std::shared_ptr<Names> seenFrom(const Frame &frame) const {
    auto seen = std::make_shared<Names>(*frame.names);
    seen->insert(globals_->begin(), globals_->end());
    seen->insert(top_->begin(), top_->end());
    return seen;
  }
  /// Where a name that is set is.
  const std::shared_ptr<Names> &holderOf(const std::string &name,
                                         const Frame &frame) const {
    return !frame.names->contains(name) && globals_->contains(name)
               ? globals_
               : frame.names;
  }

  /// What a delayed expression gives, now that something looks at it.
  Then look(const Value &value, const Frame &, const Take &take) {
    const auto *later = std::get_if<std::shared_ptr<Later>>(&value);
    if (later == nullptr) return take(value);
    std::optional<Value> first;
    eval(*(*later)->expression,
         Frame{.names       = std::make_shared<Names>(*(*later)->names),
               .inProcedure = (*later)->inProcedure},
         [&](const Value &found) {
           first = found;
           return Then::Stop;
         });
    return first ? look(*first, {}, take) : Then::More;
  }

  /// Each result of @p node, looked at.
  Then seen(const Node &node, const Frame &frame, const Take &take) {
    return eval(node, frame,
                [&](const Value &value) { return look(value, frame, take); });
  }

  /// Each pair of results of two operands, of which the operator looks at the
  /// left one first once it has both.
  Then both(const Node &left, const Node &right, const Frame &frame,
            const std::function<Then(const Value &, const Value &)> &take) {
    return eval(left, frame, [&](const Value &one) {
      return eval(right, frame, [&](const Value &two) {
        return look(one, frame, [&](const Value &a) {
          return look(two, frame, [&](const Value &b) { return take(a, b); });
        });
      });
    });
  }

  /// The first result of @p node, and no choice of it left.
  Then first(const Node &node, const Frame &frame,
             std::optional<Value> &found) {
    const auto then = eval(node, frame, [&](const Value &value) {
      found = value;
      return Then::Stop;
    });
    return then == Then::Returned ? then : Then::More;
  }

  /// All statements but the last give one result at most, and whether they
  /// give one makes no difference to the next.
  Then sequence(const Kids &kids, const Frame &frame, const Take &take) {
    if (kids.empty()) throw NoAnswer{"an empty block"};
    for (std::size_t i = 0; i + 1 < kids.size(); ++i) {
      std::optional<Value> found;
      if (first(kids[i], frame, found) == Then::Returned) return Then::Returned;
    }
    return eval(kids.back(), frame, take);
  }

  Then call(const Node &node, const Frame &frame, const Take &take) {
    const auto found = procedures_.find(node.name);
    if (found == procedures_.end()) throw NoAnswer{"no such procedure"};
    const Node &made = *found->second;
    if (node.kids.size() > made.kids.size() - 1)
      throw NoAnswer{"too many arguments"};
    if (++depth_ > 50) throw NoAnswer{"calls too deep"};
    std::vector<Value> given;
    const std::function<Then(std::size_t)> from = [&](const std::size_t i) {
      if (i < node.kids.size())
        return eval(node.kids[i], frame, [&](const Value &value) {
          given.push_back(value);
          const auto then = from(i + 1);
          given.pop_back();
          return then;
        });
      const Frame own{.names = std::make_shared<Names>(), .inProcedure = true};
      for (std::size_t j = 0; j + 1 < made.kids.size(); ++j) {
        const Node &param = made.kids[j];
        if (param.kind != "param") throw NoAnswer{"a part is out of place"};
        if (j < given.size())
          (*own.names)[param.name] = given[j];
        else if (!param.kids.empty())
          (*own.names)[param.name] = std::make_shared<Later>(
              Later{&param.kids[0], seenFrom(own), true});
        else
          throw NoAnswer{"an argument is missing"};
      }
      const auto then = sequence(made.kids.back().kids, own, take);
      return then == Then::Returned ? Then::More : then;
    };
    const auto then = from(0);
    --depth_;
    return then;
  }

  static std::optional<bool> holds(const std::string &op, const auto &left,
                                   const auto &right) {
    if (op == "<" || op == "<<") return left < right;
    if (op == "<=" || op == "<<=") return left <= right;
    if (op == "=" || op == "==") return left == right;
    if (op == "~=" || op == "~==") return left != right;
    if (op == ">" || op == ">>") return left > right;
    if (op == ">=" || op == ">>=") return left >= right;
    return std::nullopt;
  }

  static std::int64_t arithmetic(const std::string &op, const std::int64_t left,
                                 const std::int64_t right) {
    std::int64_t out = 0;
    bool over        = false;
    if (op == "+") over = __builtin_add_overflow(left, right, &out);
    if (op == "-") over = __builtin_sub_overflow(left, right, &out);
    if (op == "*") over = __builtin_mul_overflow(left, right, &out);
    if (op == "/" || op == "%") {
      if (right == 0) throw NoAnswer{"division by zero"};
      if (right == -1) over = left == INT64_MIN;
      if (!over) out = op == "/" ? left / right : left % right;
    }
    if (over) throw NoAnswer{"a number too big"};
    return out;
  }

  /// Each result of @p node. Once it has no more, control has gone back past
  /// it, and with it what `<-` set since, in a part that ended long ago too.
  Then eval(const Node &node, const Frame &frame, const Take &take) {
    const auto before = reversible_.size();
    const auto then   = results(node, frame, take);
    if (then != Then::More) return then;
    for (; reversible_.size() > before; reversible_.pop_back()) {
      const auto &[names, name, old, since] = reversible_.back();
      // A `:=` after it stays.
      if (written_[{names.get(), name}] != since) continue;
      if (old)
        (*names)[name] = *old;
      else
        names->erase(name);
    }
    return then;
  }

  Then results(const Node &node, const Frame &frame, const Take &take) {
    if (++steps_ > 20'000) throw NoAnswer{"it runs too long"};
    const auto &k = node.kind;
    if (k == "int") return take(node.number);
    if (k == "str") return take(node.name);
    if (k == "null") return take(std::monostate{});
    if (k == "fail") return Then::More;
    if (k == "var") {
      const auto *value = find(node.name, frame);
      if (value == nullptr) throw NoAnswer{"a name without a value"};
      return take(Value{*value});
    }
    if (k == "neg")
      return seen(kid(node, 0), frame, [&](const Value &value) {
        return take(arithmetic("-", 0, numberOf(value)));
      });
    if (k == "elements")
      return seen(kid(node, 0), frame, [&](const Value &value) {
        const auto *text = std::get_if<std::string>(&value);
        if (text == nullptr) throw NoAnswer{"a text is wanted"};
        for (const char c : std::string{*text})
          if (const auto then = take(std::string(1, c)); then != Then::More)
            return then;
        return Then::More;
      });
    if (k == "arith-op" || k == "compare-op" || k == "text-op" || k == "concat")
      return both(kid(node, 0), kid(node, 1), frame,
                  [&](const Value &left, const Value &right) {
                    if (k == "arith-op")
                      return take(arithmetic(node.name, numberOf(left),
                                             numberOf(right)));
                    if (k == "concat")
                      return take(textOf(left) + textOf(right));
                    const auto held =
                        k == "compare-op"
                            ? holds(node.name, numberOf(left), numberOf(right))
                            : holds(node.name, textOf(left), textOf(right));
                    if (!held) throw NoAnswer{"no such comparison"};
                    return *held ? take(right) : Then::More;
                  });
    if (k == "alt") {
      const auto then = eval(kid(node, 0), frame, take);
      return then == Then::More ? eval(kid(node, 1), frame, take) : then;
    }
    if (k == "and")
      // Mutual evaluation: when the right side fails, the left side is asked
      // for its next result.
      return eval(kid(node, 0), frame, [&](const Value &) {
        return eval(kid(node, 1), frame, take);
      });
    if (k == "to")
      return eval(kid(node, 0), frame, [&](const Value &first) {
        return eval(kid(node, 1), frame, [&](const Value &second) {
          const auto each = [&](const Value &from, const Value &to,
                                const Value &by) {
            const auto step = numberOf(by);
            if (step == 0) throw NoAnswer{"a step of nothing"};
            const auto last = numberOf(to);
            for (auto i = numberOf(from); step > 0 ? i <= last : i >= last;
                 i += step) {
              if (++steps_ > 20'000) throw NoAnswer{"it runs too long"};
              if (const auto then = take(i); then != Then::More) return then;
            }
            return Then::More;
          };
          const auto looked = [&](const Value &by) {
            return look(first, frame, [&](const Value &from) {
              return look(second, frame, [&](const Value &to) {
                return look(by, frame, [&](const Value &step) {
                  return each(from, to, step);
                });
              });
            });
          };
          return node.kids.size() > 2 ? eval(node.kids[2], frame, looked)
                                      : looked(std::int64_t{1});
        });
      });
    if (k == "limit")
      return seen(kid(node, 1), frame, [&](const Value &count) {
        auto left = numberOf(count);
        if (left <= 0) return Then::More;
        auto last       = Then::More;
        const auto then = eval(kid(node, 0), frame, [&](const Value &value) {
          last = take(value);
          return last != Then::More || --left == 0 ? Then::Stop : Then::More;
        });
        return then == Then::Returned ? then : last;
      });
    if (k == "if") {
      std::optional<Value> held;
      if (first(kid(node, 0), frame, held) == Then::Returned)
        return Then::Returned;
      if (held) return eval(kid(node, 1), frame, take);
      return node.kids.size() > 2 ? eval(node.kids[2], frame, take)
                                  : Then::More;
    }
    if (k == "while" || k == "until") {
      for (;;) {
        std::optional<Value> held;
        if (first(kid(node, 0), frame, held) == Then::Returned)
          return Then::Returned;
        if (held.has_value() != (k == "while")) break;
        // Its body is run once each time round, whether it succeeds or not.
        std::optional<Value> ignored;
        if (node.kids.size() > 1 &&
            first(node.kids[1], frame, ignored) == Then::Returned)
          return Then::Returned;
        if (++steps_ > 20'000) throw NoAnswer{"it runs too long"};
      }
      return take(std::monostate{});
    }
    if (k == "every") {
      const auto then = eval(kid(node, 0), frame, [&](const Value &) {
        if (node.kids.size() < 2) return Then::More;
        // Every result of the body too, by design/vicon-implementation.md.
        return eval(node.kids[1], frame,
                    [](const Value &) { return Then::More; });
      });
      return then == Then::Returned ? then : take(std::monostate{});
    }
    if (k == "set" || k == "set back")
      return eval(kid(node, 0), frame, [&](const Value &value) {
        const auto &names = holderOf(node.name, frame);
        if (k == "set back") {
          const auto old = names->find(node.name);
          reversible_.push_back({.names = names,
                                 .name  = node.name,
                                 .old   = old != names->end()
                                              ? std::optional{old->second}
                                              : std::nullopt,
                                 .since = written_[{names.get(), node.name}]});
        } else {
          ++written_[{names.get(), node.name}];
        }
        (*names)[node.name] = value;
        return take(value);
      });
    if (k == "call") return call(node, frame, take);
    if (k == "write")
      return seen(kid(node, 0), frame, [&](const Value &value) {
        lines_.push_back(textOf(value));
        return take(value);
      });
    if (k == "delay") {
      if (writes(node)) throw NoAnswer{"a delayed write"};
      return take(std::make_shared<Later>(
          Later{&kid(node, 0), seenFrom(frame), frame.inProcedure}));
    }
    if (k == "return") {
      if (!frame.inProcedure) throw NoAnswer{"a return outside a procedure"};
      std::optional<Value> value;
      if (first(kid(node, 0), frame, value) == Then::Returned)
        return Then::Returned;
      const auto then = value ? take(*value) : Then::More;
      return then == Then::More ? Then::Returned : then;
    }
    if (k == "block") return sequence(node.kids, frame, take);
    throw NoAnswer{"a part is out of place"};
  }

  const Node &program_;
  std::shared_ptr<Names> top_;
  std::shared_ptr<Names> globals_{std::make_shared<Names>()};
  /// What a `<-` set, for when control goes back past it.
  struct Reversible {
    std::shared_ptr<Names> names;
    std::string name;
    std::optional<Value> old;
    std::size_t since;
  };
  std::vector<Reversible> reversible_;
  /// How many times `:=` has set a name.
  std::map<std::pair<const Names *, std::string>, std::size_t> written_;
  std::map<std::string, const Node *> procedures_;
  std::vector<std::string> lines_;
  std::size_t steps_{0};
  int depth_{0};
};

// -- Running it
// -------------------------------------------------------------------

Ran runDriver(const std::string_view source) {
  try {
    vicon::Driver driver;
    const auto results = driver.runAll(source);
    if (!results) {
      const auto &error = results.error();
      const auto text   = vicon::Driver::formatError(error);
      if (error.phase == "run") return {.how = Ran::How::Failed, .text = text};
      return {.how  = error.code == vicon::CompileError::UnsupportedConstruct ||
                             saysUnsupported(error.detail)
                          ? Ran::How::Refused
                          : Ran::How::Rejected,
              .text = text};
    }
    std::string out;
    for (std::size_t i = 0; i < results->size(); ++i)
      out += (i == 0 ? "" : "\n") + (*results)[i];
    return {.how = Ran::How::Answered, .text = std::move(out)};
  } catch (const std::exception &error) {
    return {.how = Ran::How::Broken, .text = error.what()};
  }
}

std::optional<Node> plainer(const Node &node) {
  static const std::set<std::string_view> kKeep{
      "program", "proc", "param", "global", "block", "int", "str", "set"};
  if (kKeep.contains(node.kind)) return std::nullopt;
  if (node.kind == "concat" || node.kind == "text-op" ||
      node.kind == "elements")
    return leaf("str", "a");
  return leaf("int", {}, 1);
}

} // namespace

const Language &vicon() {
  static const Language kVicon{
      .name     = "vicon",
      .generate = [](Choices &choices) { return Maker{choices}.program(); },
      .sourceOf = written,
      .expectedOf =
          [](const Node &program) -> std::expected<Answer, std::string> {
        try {
          return Answer{.text = Model{program}.run()};
        } catch (const NoAnswer &none) {
          return std::unexpected(none.why);
        }
      },
      .routes  = {{"driver", runDriver},
                  {"mesh",
                   [](const std::string_view source) {
                    return runOnMesh(
                        static_cast<int>(zigzag::vortex::mesh::Frontend::Vicon),
                        source);
                  }}},
      .plain   = {"program", "int", "str", "var", "set", "write", "block",
                  "arith-op"},
      .plainer = plainer,
      .found   = viconFound(),
      .missing = viconMissing(),
      .copied  = {},
      .aside   = {},
      .comment = "#",
  };
  return kVicon;
}

} // namespace xanadu::fuzz
