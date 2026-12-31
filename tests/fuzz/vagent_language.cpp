/**
 * @file vagent_language.cpp
 * @brief The fuzzer's programs: how one is made up, and how it is written.
 */
#include "vagent_language.hpp"

#include <algorithm>
#include <array>
#include <format>
#include <iterator>
#include <set>
#include <utility>

namespace xanadu::vagent::fuzz {

std::size_t Choices::below(const std::size_t count) {
  if (count < 2) return 0;
  // SplitMix64: one seed is one program on every platform.
  state_ += 0x9E3779B97F4A7C15U;
  auto z = state_;
  z      = (z ^ (z >> 30U)) * 0xBF58476D1CE4E5B9U;
  z      = (z ^ (z >> 27U)) * 0x94D049BB133111EBU;
  return static_cast<std::size_t>((z ^ (z >> 31U)) % count);
}

namespace {

/// The parts of the language a program may use beyond fields, handlers,
/// arithmetic and `if`. Each program uses a few: with all of them in every
/// program, one that cannot be compiled would hide the rest.
enum class Feature : std::uint8_t {
  Contracts,
  Extends,
  Priority,
  Consume,
  Beliefs,
  BeliefHandlers,
  Keys,
  Skills,
  SkillState,
  Behaviors,
  BehaviorCalls,
  Goals,
  MixedPlans,
  Loops,
  Lists,
  Alternatives,
  Texts,
  Division,
  Failure,
  Staged,
  MidBodyInstalls,
  EventLocals,
  BareSkillCalls,
  OwnDefsInSkills,
  Recursion,
  Empties,
  ComputedFields,
  NestedVerbs,
  VerbDefs,
  // The compiler refuses these today. They are rare, so that what refuses
  // them does not refuse most programs, and there, so that they are checked on
  // the day that it takes them.
  Returns,
  LoopVerbs,
};
constexpr auto kFirstRare = Feature::Returns;
constexpr auto kFeatures  = static_cast<std::size_t>(Feature::LoopVerbs) + 1;
Node literal(Value value, std::string label = {}) {
  const auto type = std::holds_alternative<std::int64_t>(value)  ? Type::Int
                    : std::holds_alternative<std::string>(value) ? Type::Str
                                                                 : Type::Unit;
  return {.kind  = Kind::Literal,
          .type  = type,
          .value = std::move(value),
          .label = std::move(label)};
}

Node integer(const std::int64_t value, std::string label = {}) {
  return literal(Value{value}, std::move(label));
}

struct Variable {
  std::string name;
  Type type{Type::Int};
  bool writable{true};
};

struct Callable {
  std::string name;
  /// The capacity, for a skill's method.
  std::string capacity;
  std::size_t arguments{0};
  Type result{Type::Int};
  /// Whether it calls itself as often as its first argument says.
  bool counts{false};
  /// Whether it has verbs, so that a call of it stands as a statement or as the
  /// whole of a value.
  bool acts{false};
};

/// What the code being made up can name.
struct Scope {
  std::vector<Variable> variables;
  std::vector<Callable> calls;
  /// The Int fields of the event `it`.
  std::vector<std::string> eventFields;
  /// Where a verb has a compiled form: a statement of a handler or a plan.
  bool verbs{false};
  bool def{false};
  bool answers{false}; ///< a def that has a result
};

class Generator {
public:
  explicit Generator(Choices &choices) : choices_(choices) {
    for (std::size_t i = 0; i < kFeatures; ++i)
      if (choices_.chance(i < static_cast<std::size_t>(kFirstRare) ? 25 : 3))
        features_.insert(static_cast<Feature>(i));
  }

  Node program() {
    events();
    if (uses(Feature::Beliefs)) predicates();
    if (uses(Feature::Skills)) skills();
    if (uses(Feature::Goals)) goals();
    if (uses(Feature::Behaviors)) behavior();
    agent();
    sends();
    ask();
    return std::move(program_);
  }

private:
  bool uses(const Feature feature) const { return features_.contains(feature); }
  template <class T> const T &pick(const std::vector<T> &from) {
    return from[choices_.below(from.size())];
  }

  // -- Values
  // -------------------------------------------------------------------

  Node constant(const Type type) {
    static constexpr std::array kTexts{"a", "b", "ab", "ba", ""};
    switch (type) {
    case Type::Str:
      return literal(Value{std::string{kTexts[choices_.below(kTexts.size())]}});
    default:
      return integer(static_cast<std::int64_t>(choices_.below(10)));
    }
  }

  std::vector<const Variable *> variablesOf(const Scope &scope, const Type type,
                                            const bool writable) const {
    std::vector<const Variable *> out;
    for (const auto &variable : scope.variables)
      if (variable.type == type && (variable.writable || !writable))
        out.push_back(&variable);
    return out;
  }

  Node leaf(const Scope &scope, const Type type) {
    const auto known = variablesOf(scope, type, false);
    if (type == Type::Int && !scope.eventFields.empty() && choices_.chance(25))
      return {.kind = Kind::EventField,
              .name = pick(scope.eventFields),
              .type = Type::Int};
    if (!known.empty() && choices_.chance(60))
      return {.kind = Kind::Name, .name = pick(known)->name, .type = type};
    return constant(type);
  }

  /// A value, which may have several results or none only where the program
  /// uses such things. The calls in it are those that @p scope has.
  Node value(const Scope &scope, const Type type, const int depth) {
    if (depth <= 0) return leaf(scope, type);
    if (type == Type::Str) {
      if (choices_.chance(50)) return leaf(scope, type);
      return binary(Kind::Arithmetic, "++", value(scope, type, depth - 1),
                    leaf(scope, type), type);
    }
    if (choices_.chance(10))
      if (auto made = call(scope, type)) return *std::move(made);
    switch (choices_.below(7)) {
    case 1:
    case 2:
    case 3: {
      static constexpr std::array kSigns{"+", "-", "*", "/", "%"};
      const auto sign = kSigns[choices_.below(uses(Feature::Division) ? 5 : 3)];
      return binary(Kind::Arithmetic, sign, value(scope, type, depth - 1),
                    value(scope, type, depth - 1), type);
    }
    case 4: {
      Node out{.kind = Kind::Conditional, .type = type};
      out.kids.push_back(condition(scope, depth - 1));
      out.kids.push_back(value(scope, type, depth - 1));
      out.kids.push_back(value(scope, type, depth - 1));
      return out;
    }
    case 5: {
      if (!uses(Feature::Lists)) return leaf(scope, type);
      auto items      = list();
      const auto size = items.kids.size();
      return binary(
          Kind::Index, "", std::move(items),
          integer(static_cast<std::int64_t>(
              1 + choices_.below(size + (uses(Feature::Failure) ? 1 : 0)))),
          type);
    }
    case 6: {
      Node out{.kind = Kind::Static, .type = type};
      out.kids.push_back(
          binary(Kind::Arithmetic, "+", constant(type), constant(type), type));
      return out;
    }
    default:
      return leaf(scope, type);
    }
  }

  static Node binary(const Kind kind, std::string sign, Node left, Node right,
                     const Type type = Type::Unit) {
    Node out{.kind = kind, .name = std::move(sign), .type = type};
    out.kids.push_back(std::move(left));
    out.kids.push_back(std::move(right));
    return out;
  }

  Node list() {
    Node out{.kind = Kind::List};
    const auto size = 1 + choices_.below(3);
    for (std::size_t i = 0; i < size; ++i)
      out.kids.push_back(constant(Type::Int));
    return out;
  }

  /// A condition calls nothing, since what its calls do is undone.
  Node condition(Scope scope, const int depth) {
    scope.calls.clear();
    if (uses(Feature::Empties) && has(scope, "e0") && choices_.chance(30))
      return {.kind = Kind::Name, .name = "e0", .type = Type::Int};
    if (depth > 0 && choices_.chance(25)) {
      const auto kind =
          std::array{Kind::And, Kind::Or, Kind::Not}[choices_.below(3)];
      if (kind == Kind::Not) {
        Node out{.kind = kind};
        out.kids.push_back(condition(scope, depth - 1));
        return out;
      }
      // Both sides of `|` have one type.
      auto left  = comparison(scope, Type::Int);
      auto right = comparison(scope, Type::Int);
      return binary(kind, "", std::move(left), std::move(right));
    }
    std::vector<Type> types{Type::Int};
    if (uses(Feature::Texts)) types.push_back(Type::Str);
    return comparison(scope, pick(types));
  }

  Node comparison(const Scope &scope, const Type type) {
    static constexpr std::array kSigns{"==", "!=", "<", "<=", ">", ">="};
    const auto sign = kSigns[choices_.below(kSigns.size())];
    auto right      = value(scope, type, 1);
    if (uses(Feature::Alternatives) && choices_.chance(40))
      right = binary(Kind::Either, "", std::move(right), constant(type), type);
    return binary(Kind::Compare, sign, leaf(scope, type), std::move(right));
  }

  // -- Statements
  // ---------------------------------------------------------------

  static bool has(const Scope &scope, const std::string_view name) {
    return std::ranges::contains(scope.variables, name, &Variable::name);
  }

  /// A call; @p whole if it is a statement or the whole of what one gives.
  std::optional<Node> call(const Scope &scope, const Type result,
                           const bool whole = false) {
    std::vector<const Callable *> known;
    for (const auto &callable : scope.calls)
      if (callable.result == result &&
          (!callable.acts || (whole && scope.verbs)))
        known.push_back(&callable);
    if (known.empty()) return std::nullopt;
    const auto &callee = *pick(known);
    const bool skill   = !callee.capacity.empty();
    const bool bare =
        skill && uses(Feature::BareSkillCalls) && choices_.chance(60);
    Node out{.kind  = skill && !bare ? Kind::SkillCall : Kind::Call,
             .name  = callee.name,
             .other = callee.capacity,
             .type  = result};
    auto within = scope;
    if (choices_.chance(70)) within.calls.clear();
    for (std::size_t i = 0; i < callee.arguments; ++i)
      out.kids.push_back(
          i == 0 && callee.counts
              ? integer(static_cast<std::int64_t>(choices_.below(4)))
              : value(within, Type::Int, 1));
    return out;
  }

  Node block(Scope scope, const int depth, const std::size_t most) {
    Node out{.kind = Kind::Block};
    const auto count = 1 + choices_.below(most);
    for (std::size_t i = 0; i < count; ++i) {
      out.kids.push_back(statement(scope, depth));
    }
    if (scope.verbs && uses(Feature::Failure) && choices_.chance(15))
      out.kids.push_back({.kind = Kind::Fail});
    return out;
  }

  /// An arm of an `if` gives nothing, where an `adopt` at its end would give
  /// the intention.
  static Node unit(Node block) {
    if (block.kids.back().kind == Kind::Adopt) {
      Node nothing{.kind = Kind::Statement};
      nothing.kids.push_back({.kind = Kind::Literal});
      block.kids.push_back(std::move(nothing));
    }
    return block;
  }

  Scope inner(Scope scope, const bool loop) const {
    scope.verbs =
        scope.verbs && uses(loop ? Feature::LoopVerbs : Feature::NestedVerbs);
    return scope;
  }

  Node statement(Scope &scope, const int depth) {
    if (scope.verbs && choices_.chance(45))
      if (auto made = verb(scope)) return *std::move(made);
    const auto roll = choices_.below(depth > 0 ? 9 : 6);
    if (roll >= 6 && depth > 0) {
      if (uses(Feature::Loops) && choices_.chance(60))
        return loop(scope, depth);
      Node out{.kind = Kind::If};
      out.kids.push_back(condition(scope, 1));
      out.kids.push_back(unit(block(inner(scope, false), depth - 1, 2)));
      if (choices_.chance(50))
        out.kids.push_back(unit(block(inner(scope, false), depth - 1, 2)));
      return out;
    }
    if (roll == 5 && scope.answers && uses(Feature::Returns)) {
      Node out{.kind = Kind::Return};
      out.kids.push_back(value(scope, Type::Int, 1));
      return out;
    }
    if (roll == 4)
      if (auto made = call(scope, Type::Unit, true);
          made && made->other.empty()) {
        Node out{.kind = Kind::Statement};
        out.kids.push_back(*std::move(made));
        return out;
      }
    if (roll == 3) {
      const auto type =
          uses(Feature::Texts) && choices_.chance(30) ? Type::Str : Type::Int;
      Node out{.kind = Kind::Let,
               .name = std::format("v{}", locals_++),
               .type = type};
      auto made = value(scope, type, 2);
      if (auto called =
              choices_.chance(30) ? call(scope, type, true) : std::nullopt)
        made = *std::move(called);
      else if (uses(Feature::Alternatives) && type == Type::Int &&
               choices_.chance(20))
        made = binary(Kind::Either, "", std::move(made), constant(type), type);
      out.kids.push_back(std::move(made));
      scope.variables.push_back({.name = out.name, .type = type});
      return out;
    }
    std::vector<Type> types{Type::Int, Type::Int};
    if (!variablesOf(scope, Type::Str, true).empty())
      types.push_back(Type::Str);
    const auto type   = pick(types);
    const auto places = variablesOf(scope, type, true);
    if (places.empty()) {
      Node out{.kind = Kind::Let, .name = std::format("v{}", locals_++)};
      out.kids.push_back(constant(Type::Int));
      return out;
    }
    Node out{.kind = Kind::Assign, .name = pick(places)->name, .type = type};
    if (out.name == "e0" && choices_.chance(35)) {
      out.kids.push_back(nothing());
      return out;
    }
    if (type == Type::Int && choices_.chance(35))
      if (auto made = call(scope, type, true)) {
        out.kids.push_back(*std::move(made));
        return out;
      }
    out.kids.push_back(value(scope, type, 2));
    return out;
  }

  Node loop(Scope &scope, const int depth) {
    auto within     = inner(scope, true);
    const auto name = std::format("v{}", locals_++);
    within.variables.push_back({.name = name, .writable = false});
    if (choices_.chance(35)) {
      Node out{.kind  = Kind::While,
               .name  = name,
               .value = static_cast<std::int64_t>(1 + choices_.below(3))};
      out.kids.push_back(block(std::move(within), depth - 1, 2));
      return out;
    }
    Node out{.kind = Kind::For, .name = name};
    if (uses(Feature::Lists) && choices_.chance(50)) {
      out.kids.push_back(list());
    } else {
      auto to = integer(static_cast<std::int64_t>(choices_.below(5)));
      out.kids.push_back(
          binary(Kind::Range, "", constant(Type::Int), std::move(to)));
    }
    out.kids.push_back(block(std::move(within), depth - 1, 2));
    return out;
  }

  std::optional<Node> verb(const Scope &scope) {
    std::vector<Feature> kinds;
    for (const auto kind : {Feature::Staged, Feature::Beliefs, Feature::Goals,
                            Feature::MidBodyInstalls})
      if (uses(kind)) kinds.push_back(kind);
    if (scope.def)
      std::erase_if(
          kinds, [](const Feature kind) { return kind != Feature::Beliefs; });
    // An event that nothing handles can be sent from anywhere.
    if (uses(Feature::VerbDefs) && (kinds.empty() || choices_.chance(50)))
      return emission(scope, note());
    if (kinds.empty()) return std::nullopt;
    switch (pick(kinds)) {
    case Feature::Staged: {
      // An event is sent only by handlers of the ones before it, so a program
      // comes to rest.
      std::vector<const Node *> later;
      for (std::size_t i = sending_ + 1; i < events_.size(); ++i)
        later.push_back(&events_[i]);
      if (later.empty()) return std::nullopt;
      return emission(scope, *pick(later));
    }
    case Feature::Beliefs: {
      const auto &predicate = pick(predicates_);
      Node out{.kind = std::array{Kind::Believe, Kind::Revise,
                                  Kind::Forget}[choices_.below(3)],
               .name = predicate.name};
      for (std::size_t i = 0; i < predicate.kids.size(); ++i)
        if (out.kind == Kind::Forget && choices_.chance(40))
          out.kids.push_back({.kind = Kind::Hole});
        else
          out.kids.push_back(
              uses(Feature::ComputedFields) && choices_.chance(50)
                  ? value(scope, Type::Int, 1)
                  : integer(static_cast<std::int64_t>(choices_.below(3))));
      return out;
    }
    case Feature::Goals: {
      if (planning_ + 1 >= static_cast<int>(goals_.size())) return std::nullopt;
      const auto first = static_cast<std::size_t>(planning_ + 1);
      const auto &goal = goals_[first + choices_.below(goals_.size() - first)];
      Node out{.kind = Kind::Adopt, .name = goal.name};
      for (std::size_t i = 0; i < goal.kids.size(); ++i)
        out.kids.push_back(uses(Feature::ComputedFields)
                               ? value(scope, Type::Int, 1)
                               : constant(Type::Int));
      return out;
    }
    default:
      if (skills_.empty() || planning_ >= 0) return std::nullopt;
      return Node{.kind = Kind::Install, .name = pick(skills_).name};
    }
  }

  /// The fields of @p event and of what it extends.
  std::vector<std::string> fieldsOf(const Node &event) const {
    std::vector<std::string> out;
    for (const auto &kid : event.kids) {
      if (kid.kind == Kind::Param) out.push_back(kid.name);
      if (kid.kind == Kind::Extends)
        for (const auto &base : program_.kids)
          if (base.kind == Kind::Event && base.name == kid.name)
            std::ranges::copy(fieldsOf(base), std::back_inserter(out));
    }
    return out;
  }

  static Node note() {
    Node event{.kind = Kind::Event, .name = "Note"};
    event.kids.push_back({.kind = Kind::Param, .name = "n", .type = Type::Int});
    return event;
  }

  /// `none`, which empties the place it is given to.
  static Node nothing() {
    return {.kind = Kind::Literal, .type = Type::Int, .value = Value{}};
  }

  Node emission(const Scope &scope, const Node &event) {
    Node out{.kind  = uses(Feature::EventLocals) && choices_.chance(50)
                          ? Kind::EmitVar
                          : Kind::Emit,
             .name  = event.name,
             .other = std::format("w{}", locals_++)};
    for (const auto &field : fieldsOf(event)) {
      out.kids.push_back(uses(Feature::ComputedFields)
                             ? value(scope, Type::Int, 1)
                             : constant(Type::Int));
      out.kids.back().label = field;
    }
    return out;
  }

  // -- Declarations
  // -------------------------------------------------------------

  void events() {
    if (uses(Feature::VerbDefs)) program_.kids.push_back(note());
    if (uses(Feature::Extends)) {
      Node base{.kind = Kind::Event, .name = "Base"};
      base.kids.push_back(
          {.kind = Kind::Param, .name = "z", .type = Type::Int});
      program_.kids.push_back(std::move(base));
    }
    const auto count = 1 + choices_.below(3);
    for (std::size_t i = 0; i < count; ++i) {
      Node event{.kind = Kind::Event, .name = std::format("E{}", i)};
      if (uses(Feature::Extends) && choices_.chance(60))
        event.kids.push_back({.kind = Kind::Extends, .name = "Base"});
      if (choices_.chance(70))
        event.kids.push_back(
            {.kind = Kind::Param, .name = "n", .type = Type::Int});
      program_.kids.push_back(event);
      events_.push_back(std::move(event));
    }
  }

  void predicates() {
    Node predicate{.kind = Kind::Predicate, .name = "q0"};
    if (uses(Feature::Keys))
      predicate.kids.push_back(
          {.kind = Kind::Key, .name = "a", .type = Type::Int});
    predicate.kids.push_back(
        {.kind = Kind::Param, .name = "b", .type = Type::Int});
    program_.kids.push_back(predicate);
    predicates_.push_back(std::move(predicate));
  }

  /// A call of the def @p name in its own body, once less often than it was
  /// called: `if p0 > 0 then name(p0 - 1, ...)`.
  Node again(const std::string &name, const Scope &scope,
             const std::size_t parameters, const Type result) {
    const Node left{.kind = Kind::Name, .name = "p0", .type = Type::Int};
    Node out{.kind = Kind::Call, .name = name, .type = result};
    out.kids.push_back(
        binary(Kind::Arithmetic, "-", left, integer(1), Type::Int));
    for (std::size_t i = 1; i < parameters; ++i)
      out.kids.push_back(value(scope, Type::Int, 1));
    auto more = binary(Kind::Compare, ">", left, integer(0));
    if (result == Type::Int) {
      Node either{.kind = Kind::Conditional, .type = result};
      either.kids.push_back(std::move(more));
      either.kids.push_back(std::move(out));
      either.kids.push_back(leaf(scope, result));
      return either;
    }
    Node statement{.kind = Kind::Statement};
    statement.kids.push_back(std::move(out));
    Node then{.kind = Kind::Block};
    then.kids.push_back(std::move(statement));
    Node test{.kind = Kind::If};
    test.kids.push_back(std::move(more));
    test.kids.push_back(std::move(then));
    return test;
  }

  Node def(const std::string &name, Scope scope, const std::size_t parameters,
           const Type result, const bool contracts, const bool counts = false,
           const bool acts = false) {
    Node out{.kind = Kind::Def, .name = name, .type = result};
    scope.verbs   = acts;
    scope.def     = true;
    scope.answers = result == Type::Int; // `return` takes a value
    Scope outside{.variables = scope.variables, .calls = {}, .eventFields = {}};
    for (std::size_t i = 0; i < parameters; ++i) {
      const auto parameter = std::format("p{}", i);
      out.kids.push_back(
          {.kind = Kind::Param, .name = parameter, .type = Type::Int});
      scope.variables.push_back({.name = parameter, .writable = false});
      outside.variables.push_back({.name = parameter, .writable = false});
    }
    if (contracts)
      for (const auto kind : {Kind::Requires, Kind::Ensures})
        if (choices_.chance(50)) {
          Node clause{.kind = kind};
          clause.kids.push_back(comparison(outside, Type::Int));
          out.kids.push_back(std::move(clause));
        }
    auto body = block(scope, 1, 3);
    if (counts) {
      auto calls = again(name, outside, parameters, result);
      if (result == Type::Int && acts) {
        // let v := 0; if p0 > 0 then v := name(...)
        Node held{.kind = Kind::Let,
                  .name = std::format("v{}", locals_++),
                  .type = result};
        held.kids.push_back(integer(0));
        Node given{.kind = Kind::Assign, .name = held.name, .type = result};
        given.kids.push_back(calls.kids.at(1));
        Node then{.kind = Kind::Block};
        then.kids.push_back(std::move(given));
        Node test{.kind = Kind::If};
        test.kids.push_back(calls.kids.at(0));
        test.kids.push_back(std::move(then));
        scope.variables.push_back({.name = held.name, .writable = false});
        outside.variables.push_back({.name = held.name, .writable = false});
        body.kids.push_back(std::move(held));
        calls = std::move(test);
      } else if (result == Type::Int) {
        Node held{.kind = Kind::Let,
                  .name = std::format("v{}", locals_++),
                  .type = result};
        held.kids.push_back(std::move(calls));
        scope.variables.push_back({.name = held.name, .writable = false});
        outside.variables.push_back({.name = held.name, .writable = false});
        calls = std::move(held);
      }
      body.kids.push_back(std::move(calls));
      if (choices_.chance(60))
        std::ranges::move(block(scope, 1, 2).kids,
                          std::back_inserter(body.kids));
      else if (result != Type::Int)
        body.kids.push_back(
            {.kind = Kind::Statement, .kids = {{.kind = Kind::Literal}}});
    }
    if (result == Type::Int) {
      Node last{.kind = Kind::Statement};
      last.kids.push_back(value(outside, Type::Int, 2));
      body.kids.push_back(std::move(last));
    } else if (body.kids.back().kind == Kind::Let) {
      // The value of a def is that of its last statement.
      body.kids.push_back(body.kids.back());
      body.kids.back().name = std::format("v{}", locals_++);
    }
    out.kids.push_back(std::move(body));
    return out;
  }

  /// Whether the next def has verbs.
  bool acting() {
    sending_ = events_.size();
    return uses(Feature::VerbDefs);
  }

  void skills() {
    Node capacity{.kind = Kind::Capacity, .name = "C0"};
    Node signature{.kind = Kind::Signature, .name = "m0", .type = Type::Int};
    signature.kids.push_back(
        {.kind = Kind::Param, .name = "p0", .type = Type::Int});
    if (uses(Feature::Contracts) && choices_.chance(40)) {
      Node clause{.kind = Kind::Requires};
      clause.kids.push_back(comparison(
          {.variables = {{.name = "p0"}}, .calls = {}, .eventFields = {}},
          Type::Int));
      signature.kids.push_back(std::move(clause));
    }
    capacity.kids.push_back(std::move(signature));
    program_.kids.push_back(std::move(capacity));
    const auto count = 1 + choices_.below(2);
    for (std::size_t i = 0; i < count; ++i) {
      Node skill{
          .kind = Kind::Skill, .name = std::format("S{}", i), .other = "C0"};
      Scope scope;
      if (uses(Feature::SkillState)) {
        Node field{.kind = Kind::Field, .name = "k", .type = Type::Int};
        field.kids.push_back(value({}, Type::Int, 1));
        skill.kids.push_back(std::move(field));
        scope.variables.push_back({.name = "k"});
        if (choices_.chance(40)) {
          Node start{.kind = Kind::OnInstall};
          start.kids.push_back(block(scope, 0, 1));
          skill.kids.push_back(std::move(start));
        }
      }
      if (uses(Feature::OwnDefsInSkills)) {
        const bool counts = uses(Feature::Recursion);
        skill.kids.push_back(def("h0", scope, 1, Type::Int,
                                 uses(Feature::Contracts), counts, acting()));
        scope.calls.push_back({.name      = "h0",
                               .capacity  = {},
                               .arguments = 1,
                               .counts    = counts,
                               .acts      = uses(Feature::VerbDefs)});
      }
      skill.kids.push_back(def("m0", scope, 1, Type::Int,
                               uses(Feature::Contracts), false, acting()));
      program_.kids.push_back(skill);
      skills_.push_back(std::move(skill));
    }
  }

  void goals() {
    const auto count = 1 + choices_.below(2);
    for (std::size_t i = 0; i < count; ++i) {
      Node goal{.kind = Kind::Goal, .name = std::format("G{}", i)};
      if (choices_.chance(60))
        goal.kids.push_back(
            {.kind = Kind::Param, .name = "p0", .type = Type::Int});
      program_.kids.push_back(goal);
      goals_.push_back(std::move(goal));
    }
  }

  Node handler(const std::string &event, Scope scope, const bool guarded) {
    Node out{.kind = Kind::Handler, .name = event};
    for (const auto &declared : events_)
      if (declared.name == event) scope.eventFields = fieldsOf(declared);
    if (guarded) {
      Node guard{.kind = Kind::Guard};
      guard.kids.push_back(condition(scope, 1));
      out.kids.push_back(std::move(guard));
    }
    if (uses(Feature::Priority) && choices_.chance(50))
      out.kids.push_back(
          {.kind  = Kind::Priority,
           .value = static_cast<std::int64_t>(1 + choices_.below(3))});
    scope.verbs = true;
    auto body   = block(scope, choices_.chance(30) ? 2 : 1, 2);
    if (uses(Feature::Consume) && choices_.chance(30)) {
      if (body.kids.back().kind == Kind::Fail) body.kids.pop_back();
      body.kids.push_back({.kind = Kind::Consume});
    }
    out.kids.push_back(std::move(body));
    return out;
  }

  /// `name := name + ...`. Where several such run in an order that the design
  /// leaves open, they come to one sum.
  static Node tally(const std::string &name, Node more) {
    Node out{.kind = Kind::Assign, .name = name, .type = Type::Int};
    out.kids.push_back(
        binary(Kind::Arithmetic, "+",
               {.kind = Kind::Name, .name = name, .type = Type::Int},
               std::move(more), Type::Int));
    return out;
  }

  static Node field(const std::string &name, Node value) {
    Node out{.kind = Kind::Field, .name = name, .type = value.type};
    out.kids.push_back(std::move(value));
    return out;
  }

  static Node counting(Node decl, const std::string &name, Node more) {
    Node body{.kind = Kind::Block};
    body.kids.push_back(tally(name, std::move(more)));
    decl.kids.push_back(std::move(body));
    return decl;
  }

  void beliefHandlers(Node &owner, const std::string &prefix) {
    for (const auto &predicate : predicates_)
      for (const auto sign : {"+", "-"}) {
        if (choices_.chance(20)) continue;
        const auto count = prefix + (sign[0] == '+' ? "a" : "r");
        owner.kids.insert(owner.kids.begin(), field(count, integer(0)));
        Node decl{
            .kind = Kind::BeliefHandler, .name = predicate.name, .other = sign};
        Node more = integer(1);
        for (std::size_t i = 0; i < predicate.kids.size(); ++i) {
          const auto name = std::format("x{}", i);
          decl.kids.push_back(
              {.kind = Kind::Param, .name = name, .type = Type::Int});
          more = binary(Kind::Arithmetic, "+",
                        binary(Kind::Arithmetic, "*", std::move(more),
                               integer(10), Type::Int),
                        {.kind = Kind::Name, .name = name, .type = Type::Int},
                        Type::Int);
        }
        owner.kids.push_back(counting(std::move(decl), count, std::move(more)));
      }
  }

  void behavior() {
    Node out{.kind = Kind::Behavior, .name = "B0"};
    Scope scope;
    if (!skills_.empty() && uses(Feature::BehaviorCalls)) {
      out.kids.push_back({.kind = Kind::Uses, .name = "C0"});
      scope.calls.push_back({.name      = "m0",
                             .capacity  = "C0",
                             .arguments = 1,
                             .acts      = uses(Feature::VerbDefs)});
    }
    out.kids.push_back(field("u", value({}, Type::Int, 1)));
    scope.variables.push_back({.name = "u"});
    if (uses(Feature::VerbDefs)) {
      out.kids.push_back(def("d0", scope, 1, Type::Int,
                             uses(Feature::Contracts), false, acting()));
      scope.calls.push_back(
          {.name = "d0", .capacity = {}, .arguments = 1, .acts = true});
    }
    sending_ = 0;
    out.kids.push_back(handler("E0", scope, choices_.chance(30)));
    if (uses(Feature::BeliefHandlers) && choices_.chance(50))
      beliefHandlers(out, "y");
    program_.kids.push_back(std::move(out));
  }

  void agent() {
    Node out{.kind = Kind::Agent, .name = "A"};
    Scope scope;
    if (!skills_.empty()) {
      out.kids.push_back({.kind = Kind::Uses, .name = "C0"});
      out.kids.push_back(
          {.kind = Kind::Creation, .name = skills_.front().name});
      scope.calls.push_back({.name      = "m0",
                             .capacity  = "C0",
                             .arguments = 1,
                             .acts      = uses(Feature::VerbDefs)});
    }
    if (uses(Feature::Behaviors))
      out.kids.push_back({.kind = Kind::Creation, .name = "B0"});
    out.kids.push_back(field("i0", constant(Type::Int)));
    out.kids.push_back(field("i1", constant(Type::Int)));
    scope.variables = {{.name = "i0"}, {.name = "i1"}};
    if (uses(Feature::Empties)) {
      out.kids.push_back(field("e0", nothing()));
      scope.variables.push_back({.name = "e0"});
    }
    if (uses(Feature::Texts)) {
      out.kids.push_back(field("s0", constant(Type::Str)));
      scope.variables.push_back({.name = "s0", .type = Type::Str});
    }
    const auto defs = choices_.below(2);
    for (std::size_t i = 0; i < defs; ++i) {
      const auto name       = std::format("f{}", i);
      const auto parameters = choices_.below(3);
      const auto result     = choices_.chance(70) ? Type::Int : Type::Unit;
      const bool counts     = parameters > 0 && uses(Feature::Recursion);
      out.kids.push_back(def(name, scope, parameters, result,
                             uses(Feature::Contracts), counts, acting()));
      scope.calls.push_back({.name      = name,
                             .capacity  = {},
                             .arguments = parameters,
                             .result    = result,
                             .counts    = counts,
                             .acts      = uses(Feature::VerbDefs)});
    }
    if (uses(Feature::Extends)) {
      out.kids.push_back(field("base", integer(0)));
      Node counts{.kind = Kind::Handler, .name = "Base"};
      out.kids.push_back(
          counting(std::move(counts), "base",
                   {.kind = Kind::EventField, .name = "z", .type = Type::Int}));
    }
    for (std::size_t i = 0; i < events_.size(); ++i) {
      sending_         = i;
      const auto count = choices_.chance(25) ? 2 : 1;
      for (int j = 0; j < count; ++j)
        out.kids.push_back(
            handler(events_[i].name, scope, choices_.chance(35)));
    }
    if (uses(Feature::BeliefHandlers)) beliefHandlers(out, "t");
    if (uses(Feature::Goals)) plans(out, scope.calls);
    program_.kids.push_back(std::move(out));
  }

  void plans(Node &agent, const std::vector<Callable> &calls) {
    agent.kids.push_back(field("g", integer(0)));
    for (const auto &[event, name] :
         {std::pair{"GoalAchieved", "done"}, std::pair{"GoalFailed", "lost"}}) {
      agent.kids.push_back(field(name, integer(0)));
      agent.kids.push_back(
          counting({.kind = Kind::Handler, .name = event}, name, integer(1)));
    }
    for (std::size_t i = 0; i < goals_.size(); ++i) {
      planning_        = static_cast<int>(i);
      sending_         = events_.size();
      const auto count = 1 + choices_.below(2);
      for (std::size_t j = 0; j < count; ++j) {
        Node plan{.kind = Kind::Plan, .name = goals_[i].name};
        Node body{.kind = Kind::Block};
        Scope scope;
        scope.verbs = true;
        if (uses(Feature::MixedPlans)) scope.calls = calls;
        for (const auto &parameter : goals_[i].kids)
          scope.variables.push_back(
              {.name = parameter.name, .writable = false});
        const auto statements = 1 + choices_.below(3);
        for (std::size_t k = 0; k < statements; ++k) {
          if (uses(Feature::MixedPlans) && choices_.chance(35))
            if (auto made = verb(scope)) {
              body.kids.push_back(*std::move(made));
              continue;
            }
          if (auto made = choices_.chance(30) ? call(scope, Type::Unit, true)
                                              : std::nullopt) {
            body.kids.push_back({.kind = Kind::Statement, .kids = {*made}});
            continue;
          }
          auto more = tally("g", value(scope, Type::Int, 1));
          if (choices_.chance(30)) {
            Node test{.kind = Kind::If};
            test.kids.push_back(condition(scope, 0));
            Node then{.kind = Kind::Block};
            then.kids.push_back(std::move(more));
            test.kids.push_back(std::move(then));
            more = std::move(test);
          }
          body.kids.push_back(std::move(more));
        }
        if (uses(Feature::Failure) && choices_.chance(30))
          body.kids.push_back({.kind = Kind::Fail});
        plan.kids.push_back(std::move(body));
        agent.kids.push_back(std::move(plan));
      }
    }
    planning_ = -1;
  }

  void sends() {
    const auto count = 1 + choices_.below(3);
    for (std::size_t i = 0; i < count; ++i) {
      const auto &event = pick(events_);
      Node send{.kind = Kind::Send, .name = event.name};
      for (const auto &name : fieldsOf(event)) {
        send.kids.push_back(constant(Type::Int));
        send.kids.back().label = name;
      }
      program_.kids.push_back(std::move(send));
    }
  }

  /// Has each behavior say that its fields are what the model says they are,
  /// since a run shows the agent's alone.
  void ask() {
    if (!uses(Feature::Behaviors)) return;
    program_.kids.insert(program_.kids.begin(),
                         {.kind = Kind::Event, .name = "Check"});
    program_.kids.push_back({.kind = Kind::Send, .name = "Check"});
    const auto expected = expectedOf(program_);
    if (!expected) return;
    std::vector<Node> said;
    for (auto &decl : program_.kids) {
      if (decl.kind != Kind::Behavior) continue;
      for (const auto &[key, value] : expected->hidden) {
        const auto name = key.substr(key.find('.') + 1);
        Node event{.kind = Kind::Event, .name = "Saw" + name};
        Node guard{.kind = Kind::Guard};
        guard.kids.push_back(
            binary(Kind::Compare,
                   "==", {.kind = Kind::Name, .name = name, .type = Type::Int},
                   literal(value)));
        Node body{.kind = Kind::Block};
        body.kids.push_back({.kind = Kind::Emit, .name = event.name});
        Node handler{.kind = Kind::Handler, .name = "Check"};
        handler.kids.push_back(std::move(guard));
        handler.kids.push_back(std::move(body));
        decl.kids.push_back(std::move(handler));
        said.push_back(std::move(event));
      }
    }
    program_.kids.insert(program_.kids.begin(),
                         std::make_move_iterator(said.begin()),
                         std::make_move_iterator(said.end()));
  }

  Choices &choices_;
  std::set<Feature> features_;
  Node program_{.kind = Kind::Program};
  std::vector<Node> events_;
  std::vector<Node> predicates_;
  std::vector<Node> skills_;
  std::vector<Node> goals_;
  std::size_t locals_{0};
  /// The event whose handler is being made up.
  std::size_t sending_{0};
  /// The goal whose plan is being made up, if one is.
  int planning_{-1};
};

// -- Source text
// ----------------------------------------------------------------

std::string_view typeText(const Type type) {
  switch (type) {
  case Type::Int:
    return "Int";
  case Type::Str:
    return "Str";
  case Type::Unit:
    return "()";
  }
  return "()";
}

class Writer {
public:
  std::string program(const Node &node) {
    for (const auto &decl : node.kids) declaration(decl);
    return std::move(out_);
  }

private:
  void line(const std::string &text) {
    out_.append(static_cast<std::size_t>(indent_) * 2, ' ');
    out_ += text;
    out_ += '\n';
  }

  /// @p kids of the kinds @p kinds, each as @p text, with commas.
  template <class Text>
  static std::string joined(const std::vector<Node> &kids, const Text &text) {
    std::string out;
    for (const auto &kid : kids)
      if (auto each = text(kid); each) out += (out.empty() ? "" : ", ") + *each;
    return out;
  }

  static std::optional<std::string> typed(const Node &node) {
    if (node.kind != Kind::Param && node.kind != Kind::Key) return std::nullopt;
    return std::format("{}{}: {}", node.kind == Kind::Key ? "key " : "",
                       node.name, typeText(node.type));
  }

  static std::string extends(const Node &node) {
    for (const auto &kid : node.kids)
      if (kid.kind == Kind::Extends) return " extends " + kid.name;
    return {};
  }

  std::string signature(const Node &node) {
    auto out = std::format("def {}({}){}", node.name, joined(node.kids, typed),
                           std::format(": {}", typeText(node.type)));
    for (const auto &kid : node.kids) {
      if (kid.kind == Kind::Requires)
        out += " requires " + value(kid.kids.at(0));
      if (kid.kind == Kind::Ensures) out += " ensures " + value(kid.kids.at(0));
    }
    return out;
  }

  void members(const std::string &head, const Node &node) {
    line(head + " {");
    ++indent_;
    // `uses` and what an agent is made with stand first.
    for (const auto &kid : node.kids)
      if (kid.kind == Kind::Uses) line("uses " + kid.name);
    for (const auto &kid : node.kids)
      if (kid.kind == Kind::Creation)
        line((kid.name.starts_with('S') ? "install " : "behavior ") + kid.name +
             "()");
    std::size_t plans = 0;
    for (const auto &kid : node.kids) {
      switch (kid.kind) {
      case Kind::Field:
        line(std::format("var {}: {} := {}", kid.name, typeText(kid.type),
                         value(kid.kids.at(0))));
        break;
      case Kind::Def:
        body(signature(kid), kid.kids.back());
        break;
      case Kind::Signature:
        line(signature(kid));
        break;
      case Kind::OnInstall:
        body("on install", kid.kids.back());
        break;
      case Kind::Handler: {
        // The events of the language itself carry nothing that is used here.
        auto head_ = std::format("on {} as it", kid.name);
        for (const auto &part : kid.kids) {
          if (part.kind == Kind::Guard)
            head_ += std::format(" [{}]", value(part.kids.at(0)));
          if (part.kind == Kind::Priority)
            head_ += std::format(" priority {}", written(part.value));
        }
        body(head_, kid.kids.back());
        break;
      }
      case Kind::BeliefHandler:
        body(std::format(
                 "on {}{}({})", kid.other, kid.name,
                 joined(kid.kids,
                        [](const Node &each) -> std::optional<std::string> {
                          if (each.kind != Kind::Param) return std::nullopt;
                          return "?" + each.name;
                        })),
             kid.kids.back());
        break;
      case Kind::Plan:
        body(std::format("plan pl{} for {}", plans++, kid.name),
             kid.kids.back());
        break;
      default:
        break;
      }
    }
    --indent_;
    line("}");
  }

  void declaration(const Node &node) {
    switch (node.kind) {
    case Kind::Event: {
      const auto fields = joined(node.kids, typed);
      line(std::format("event {}{}{}", node.name, extends(node),
                       fields.empty() ? "" : " { " + fields + " }"));
      break;
    }
    case Kind::Predicate:
      line(
          std::format("predicate {}({})", node.name, joined(node.kids, typed)));
      break;
    case Kind::Goal:
      line(std::format("goal {}({}) perform", node.name,
                       joined(node.kids, typed)));
      break;
    case Kind::Capacity:
      members("capacity " + node.name + extends(node), node);
      break;
    case Kind::Skill:
      members(std::format("skill {} implements {}", node.name, node.other),
              node);
      break;
    case Kind::Behavior:
      members("behavior " + node.name, node);
      break;
    case Kind::Agent:
      members("agent " + node.name, node);
      break;
    default:
      break;
    }
  }

  void body(const std::string &head, const Node &block) {
    line(head + " {");
    ++indent_;
    for (const auto &statement : block.kids) perform(statement);
    --indent_;
    line("}");
  }

  static std::string fields(const Node &node) {
    return "{" +
           joined(node.kids,
                  [](const Node &kid) {
                    return std::optional{kid.label + ": " + value(kid)};
                  }) +
           "}";
  }

  static std::string arguments(const Node &node) {
    return "(" +
           joined(node.kids,
                  [](const Node &kid) { return std::optional{value(kid)}; }) +
           ")";
  }

  void perform(const Node &node) {
    switch (node.kind) {
    case Kind::Let:
      line(std::format("let {} := {}", node.name, value(node.kids.at(0))));
      break;
    case Kind::Assign:
      line(std::format("{} := {}", node.name, value(node.kids.at(0))));
      break;
    case Kind::If:
      body(std::format("if {} then", value(node.kids.at(0))), node.kids.at(1));
      if (node.kids.size() > 2) {
        out_.pop_back();
        out_ += " else {\n";
        ++indent_;
        for (const auto &statement : node.kids[2].kids) perform(statement);
        --indent_;
        line("}");
      }
      break;
    case Kind::For:
      body(std::format("for {} in {} do", node.name, value(node.kids.at(0))),
           node.kids.at(1));
      break;
    case Kind::While: {
      line(std::format("let {} := 0", node.name));
      line(std::format("while {} < {} do {{", node.name, written(node.value)));
      ++indent_;
      for (const auto &statement : node.kids.at(0).kids) perform(statement);
      line(std::format("{0} := {0} + 1", node.name));
      --indent_;
      line("}");
      break;
    }
    case Kind::Statement:
      line(value(node.kids.at(0)));
      break;
    case Kind::Return:
      line("return " + value(node.kids.at(0)));
      break;
    case Kind::Fail:
      line("fail");
      break;
    case Kind::Consume:
      line("consume");
      break;
    case Kind::Emit:
      line("emit " + node.name + fields(node));
      break;
    case Kind::EmitVar:
      line(std::format("let {} := {}{}", node.other, node.name, fields(node)));
      line("emit " + node.other);
      break;
    case Kind::Believe:
      line("believe " + node.name + arguments(node));
      break;
    case Kind::Forget:
      line("forget " + node.name + arguments(node));
      break;
    case Kind::Revise:
      line("revise " + node.name + arguments(node));
      break;
    case Kind::Install:
      line("install " + node.name + "()");
      break;
    case Kind::Uninstall:
      line("uninstall " + node.name);
      break;
    case Kind::Mount:
      line("mount " + node.name + "()");
      break;
    case Kind::Unmount:
      line("unmount " + node.name);
      break;
    case Kind::Adopt:
      line("adopt " + node.name + arguments(node));
      break;
    default:
      break;
    }
  }

  static std::string written(const Value &value) {
    if (const auto *n = std::get_if<std::int64_t>(&value))
      return std::to_string(*n);
    if (const auto *text = std::get_if<std::string>(&value))
      return '"' + *text + '"';
    return "()";
  }

  static std::string value(const Node &node) {
    const auto kid = [&](const std::size_t i) {
      return value(node.kids.at(i));
    };
    switch (node.kind) {
    case Kind::Literal:
      return node.type == Type::Int && node.value == Value{}
                 ? "none"
                 : written(node.value);
    case Kind::Name:
      return node.name;
    case Kind::EventField:
      return "it." + node.name;
    case Kind::Arithmetic:
      return std::format("({} {} {})", kid(0), node.name, kid(1));
    case Kind::Call:
      return node.name + arguments(node);
    case Kind::SkillCall:
      return node.other + "." + node.name + arguments(node);
    case Kind::Conditional:
      return std::format("(if {} then {} else {})", kid(0), kid(1), kid(2));
    case Kind::Index:
      return std::format("{}[{}]", kid(0), kid(1));
    case Kind::List:
      return "[" +
             joined(
                 node.kids,
                 [](const Node &each) { return std::optional{value(each)}; }) +
             "]";
    case Kind::Range:
      return std::format("{} to {}", kid(0), kid(1));
    case Kind::Static:
      return std::format("static ({})", kid(0));
    case Kind::Hole:
      return "?_";
    case Kind::Compare:
      return std::format("{} {} {}", kid(0), node.name, kid(1));
    case Kind::Either:
      return std::format("({} | {})", kid(0), kid(1));
    case Kind::And:
      return std::format("({} & {})", kid(0), kid(1));
    case Kind::Or:
      return std::format("({} | {})", kid(0), kid(1));
    case Kind::Not:
      return std::format("(not ({}))", kid(0));
    default:
      return {};
    }
  }

  std::string out_;
  int indent_{0};
};

} // namespace

Node generate(Choices &choices) { return Generator{choices}.program(); }

std::string sourceOf(const Node &program) { return Writer{}.program(program); }

} // namespace xanadu::vagent::fuzz
