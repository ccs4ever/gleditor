/**
 * @file shape_literals.cpp
 * @brief Implementation of the literals' goals.
 */
#include "common/xanadu/vprolog/shape_literals.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <iterator>
#include <optional>
#include <ranges>
#include <string_view>
#include <utility>

#include "common/xanadu/shape_literal.hpp"
#include "common/xanadu/vortex/logic_compile.hpp"

namespace xanadu::vprolog {

namespace {

/// A goal that takes goals: from argument @p first on, @p count of them. The
/// argument before one is a template, copied for each solution, when
/// @p templated.
struct TakesGoals {
  std::string_view name;
  std::size_t arity;
  std::size_t first{0};
  std::size_t count{1};
  bool templated{false};
  /// Whether the goal's free variables, bar those under a `^`, tell its
  /// solutions apart.
  bool grouping{false};
};
constexpr std::array<TakesGoals, 15> kTakesGoals{{
    {.name = ",", .arity = 2, .count = 2},
    {.name = ";", .arity = 2, .count = 2},
    {.name = "->", .arity = 2, .count = 2},
    {.name = "*->", .arity = 2, .count = 2},
    {.name = "\\+", .arity = 1},
    {.name = "call", .arity = 1},
    {.name = "once", .arity = 1},
    {.name = "ignore", .arity = 1},
    {.name = "forall", .arity = 2, .count = 2},
    {.name = "lazy", .arity = 2, .first = 1},
    {.name = "findall", .arity = 3, .first = 1, .templated = true},
    {.name = "findall", .arity = 4, .first = 1, .templated = true},
    {.name = "aggregate_all", .arity = 3, .first = 1, .templated = true},
    {.name      = "bagof",
     .arity     = 3,
     .first     = 1,
     .templated = true,
     .grouping  = true},
    {.name      = "setof",
     .arity     = 3,
     .first     = 1,
     .templated = true,
     .grouping  = true},
}};

[[noreturn]] void refuse(const std::string &why) {
  throw zigzag::vortex::logic::LogicRefusal(why);
}

bool holdsLiteral(const Term &term) {
  if (const auto *compound = term.asCompound())
    return compound->literal ||
           std::ranges::any_of(compound->args, holdsLiteral);
  if (const auto *list = term.asList())
    return std::ranges::any_of(list->elements, holdsLiteral) ||
           (list->tail && holdsLiteral(*list->tail));
  return false;
}

/// `goals[0], goals[1], …`
Term conjunction(std::vector<Term> goals) {
  Term out = std::move(goals.back());
  goals.pop_back();
  for (auto &goal : std::views::reverse(goals))
    out = Compound{.functor = ",", .args = {std::move(goal), std::move(out)}};
  return out;
}

class Expansion {
public:
  /// @p term with a variable for each literal, whose goals go on @p goals.
  Term term(const Term &given, std::vector<Term> &goals) {
    if (!holdsLiteral(given)) return given;
    if (const auto *list = given.asList()) {
      List out;
      for (const auto &element : list->elements)
        out.elements.push_back(term(element, goals));
      if (list->tail)
        out.tail = std::make_shared<Term>(term(*list->tail, goals));
      return out;
    }
    const auto &compound = *given.asCompound();
    Compound out{.functor = compound.functor, .args = {}};
    for (const auto &arg : compound.args) out.args.push_back(term(arg, goals));
    if (!compound.literal) return out;
    // No program can write the variable's name, so it is none of its own.
    const Term made = Var{.name = variable(++made_)};
    routines_.insert(compound.functor);
    out.functor = ShapeRoutines::local(compound.functor);
    out.args.push_back(made);
    goals.emplace_back(std::move(out));
    return made;
  }

  /// Adds @p given to @p goals, after the goals of the literals it holds.
  void goal(const Term &given, std::vector<Term> &goals) {
    if (!holdsLiteral(given)) {
      goals.push_back(given);
      return;
    }
    const auto *compound = given.asCompound();
    if (compound == nullptr || compound->literal)
      refuse("a shape or a dimension is a value, not a goal");
    const auto *takes =
        std::ranges::find_if(kTakesGoals, [&](const auto &each) {
          return each.name == compound->functor &&
                 each.arity == compound->args.size();
        });
    if (takes == kTakesGoals.end()) {
      goals.push_back(term(given, goals));
      return;
    }
    Compound out{.functor = compound->functor, .args = compound->args};
    for (std::size_t i = 0; i < out.args.size(); ++i) {
      if (i >= takes->first && i < takes->first + takes->count) {
        out.args[i] = held(compound->args[i],
                           takes->templated ? &out.args[i - 1] : nullptr,
                           takes->grouping);
      } else if (!takes->templated || i + 1 != takes->first) {
        out.args[i] = term(compound->args[i], goals);
      }
    }
    goals.emplace_back(std::move(out));
  }

  [[nodiscard]] std::set<std::string> routines() && {
    return std::move(routines_);
  }

private:
  /// The goal @p given another one takes, with its literals' goals inside it
  /// and those of @p shown, its template, after it.
  Term held(const Term &given, Term *const shown, const bool grouping) {
    if (const auto *open = given.asCompound(); grouping && open != nullptr &&
                                               open->functor == "^" &&
                                               open->args.size() == 2)
      return Compound{
          .functor = "^",
          .args    = {open->args[0], held(open->args[1], shown, grouping)}};
    // What tells no solutions apart: the variables of the literals, and the
    // ones the template had before a literal's variable took their place.
    std::set<std::string> bound;
    if (grouping && shown != nullptr) addVariables(*shown, bound);
    const auto before = made_;
    std::vector<Term> goals;
    goal(given, goals);
    if (shown != nullptr) *shown = term(*shown, goals);
    Term out = conjunction(std::move(goals));
    if (!grouping) return out;
    for (auto each = made_; each > before; --each) bound.insert(variable(each));
    for (const auto &name : bound)
      out =
          Compound{.functor = "^", .args = {Var{.name = name}, std::move(out)}};
    return out;
  }

  static std::string variable(const std::size_t number) {
    return "{" + std::to_string(number) + "}";
  }
  /// The variables in the literals of @p term.
  static void addVariables(const Term &term, std::set<std::string> &names,
                           const bool inLiteral = false) {
    if (const auto *var = term.asVar(); var != nullptr && inLiteral)
      names.insert(var->name);
    if (const auto *compound = term.asCompound())
      for (const auto &arg : compound->args)
        addVariables(arg, names, inLiteral || compound->literal);
    if (const auto *list = term.asList()) {
      for (const auto &element : list->elements)
        addVariables(element, names, inLiteral);
      if (list->tail) addVariables(*list->tail, names, inLiteral);
    }
  }

  std::size_t made_{0};
  std::set<std::string> routines_;
};

} // namespace

ExpandedClause expandLiterals(const Term &head, const std::vector<Term> &body) {
  if (const auto *compound = head.asCompound();
      compound != nullptr && compound->literal)
    refuse("a shape or a dimension is a value, not a predicate");
  ExpandedClause out;
  Expansion expansion;
  out.head = expansion.term(head, out.body);
  for (const auto &goal : body) expansion.goal(goal, out.body);
  out.routines = std::move(expansion).routines();
  return out;
}

} // namespace xanadu::vprolog
