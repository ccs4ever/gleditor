/**
 * @file vagent_language_model.cpp
 * @brief What the design says a VAgent program does, for the part of the
 *        language that the fuzzer generates.
 */
#include <algorithm>
#include <cstdlib>
#include <deque>
#include <iterator>
#include <stdexcept>
#include <utility>

#include "vagent_language.hpp"

namespace xanadu::vagent::fuzz {
namespace {

/// A statement or a call failed (§6.6), which is not an error.
struct Failed {};
/// A `return` on its way out of its def.
struct Returned {
  Value value;
};
/// The program has no answer to hold a run against.
struct Unanswered {
  std::string why;
};

constexpr std::int64_t kLargest = 1'000'000'000'000;
constexpr std::size_t kMaxSteps = 20'000;

/// The agent, an installed skill or a mounted behavior, with its fields.
struct Owner {
  const Node *decl{nullptr};
  std::map<std::string, Value> fields;
};

struct Fact {
  std::string predicate;
  std::vector<Value> arguments;
  bool operator==(const Fact &) const = default;
};

struct Trigger {
  std::string name;
  std::map<std::string, Value> fields;
  /// '+' or '-' for a belief.
  char sign{0};
  std::vector<Value> arguments;
};

struct Intention {
  std::string goal;
  std::vector<Value> arguments;
};

struct World {
  Owner agent;
  std::vector<Owner> skills;
  std::vector<Owner> behaviors;
  std::vector<Fact> facts;
  std::deque<Trigger> pending;
  std::vector<Trigger> sent;
  std::vector<Intention> intentions;
};

/// Whose code runs, by place, since a failure puts a copy of the world back.
struct Self {
  enum class Is : std::uint8_t { Agent, Skill, Behavior } is{Is::Agent};
  std::size_t at{0};
};

struct Frame {
  Self self;
  std::vector<std::map<std::string, Value>> scopes{{}};
  const Trigger *event{nullptr};
};

class Model {
public:
  explicit Model(const Node &program) : program_(program) {}

  Expected run() {
    const Node *agent = nullptr;
    for (const auto &decl : program_.kids)
      if (decl.kind == Kind::Agent) agent = &decl;
    if (agent == nullptr) throw Unanswered{"no agent"};
    world_.agent = started(*agent);
    for (const auto &member : agent->kids)
      if (member.kind == Kind::Creation) {
        const auto &made = named(member.name);
        if (made.kind == Kind::Skill)
          install(made);
        else
          world_.behaviors.push_back(started(made));
      }
    for (const auto &decl : program_.kids)
      if (decl.kind == Kind::Send) world_.pending.push_back(triggerOf(decl));

    while (!world_.pending.empty() || !world_.sent.empty() ||
           !world_.intentions.empty()) {
      while (!world_.pending.empty()) {
        const auto next = std::move(world_.pending.front());
        world_.pending.pop_front();
        handle(next);
      }
      for (auto adopted = std::exchange(world_.intentions, {});
           const auto &intention : adopted)
        pursue(intention);
      for (auto sent = std::exchange(world_.sent, {}); auto &trigger : sent)
        world_.pending.push_back(std::move(trigger));
    }
    out_.outcome.fields = world_.agent.fields;
    return std::move(out_);
  }

private:
  void step() {
    if (++steps_ > kMaxSteps) throw Unanswered{"it runs for too long"};
  }

  const Node &named(const std::string &name) const {
    for (const auto &decl : program_.kids)
      if (decl.name == name && decl.kind != Kind::Send) return decl;
    throw Unanswered{"no declaration " + name};
  }

  Owner &ownerOf(const Self self) {
    switch (self.is) {
    case Self::Is::Agent:
      return world_.agent;
    case Self::Is::Skill:
      return world_.skills.at(self.at);
    case Self::Is::Behavior:
      return world_.behaviors.at(self.at);
    }
    std::abort();
  }

  Owner started(const Node &decl) {
    Owner out{.decl = &decl, .fields = {}};
    for (const auto &member : decl.kids)
      if (member.kind == Kind::Field) {
        Frame frame;
        const auto values = results(member.kids.at(0), frame);
        if (values.empty()) throw Unanswered{"a field has no starting value"};
        out.fields[member.name] = values.front();
      }
    return out;
  }

  // -- Types that extend others -----------------------------------------------

  /// @p name, then what it extends, then what that extends.
  std::vector<std::string> lineage(std::string name) const {
    std::vector<std::string> out;
    for (;;) {
      if (std::ranges::contains(out, name)) throw Unanswered{"a cycle"};
      out.push_back(name);
      const Node *base = nullptr;
      for (const auto &decl : program_.kids)
        if (decl.name == name && decl.kind != Kind::Send)
          for (const auto &kid : decl.kids)
            if (kid.kind == Kind::Extends) base = &kid;
      if (base == nullptr) return out;
      name = base->name;
    }
  }

  // -- Skills -----------------------------------------------------------------

  /// The skill that provides @p capacity, if one is installed.
  std::optional<std::size_t> providerOf(const std::string &capacity) const {
    for (std::size_t i = 0; i < world_.skills.size(); ++i)
      if (std::ranges::contains(lineage(world_.skills[i].decl->other),
                                capacity))
        return i;
    return std::nullopt;
  }

  void install(const Node &skill) {
    const auto provides = lineage(skill.other);
    std::erase_if(world_.skills, [&](const Owner &other) {
      return std::ranges::any_of(
          lineage(other.decl->other), [&](const std::string &capacity) {
            return std::ranges::contains(provides, capacity);
          });
    });
    world_.skills.push_back(started(skill));
    for (const auto &member : skill.kids)
      if (member.kind == Kind::OnInstall) {
        Frame frame{.self = {Self::Is::Skill, world_.skills.size() - 1}};
        (void)block(member.kids.at(0), frame);
      }
  }

  // -- Calls ------------------------------------------------------------------

  Value call(const Node &def, const Self self, std::vector<Value> arguments,
             const Node *signature) {
    step();
    struct Deeper {
      std::size_t &depth;
      explicit Deeper(std::size_t &depth_) : depth(depth_) { ++depth; }
      Deeper(const Deeper &)            = delete;
      Deeper &operator=(const Deeper &) = delete;
      ~Deeper() { --depth; }
    } const deeper{depth_};
    if (depth_ > 40) throw Unanswered{"it calls too deep"};
    Frame frame{.self = self};
    std::size_t next = 0;
    for (const auto &kid : def.kids)
      if (kid.kind == Kind::Param)
        frame.scopes.back()[kid.name] = arguments.at(next++);
    // The names of a capacity's signature are its own.
    if (signature != nullptr) {
      Frame outside{.self = self};
      next = 0;
      for (const auto &kid : signature->kids)
        if (kid.kind == Kind::Param)
          outside.scopes.back()[kid.name] = arguments.at(next++);
      require(*signature, Kind::Requires, outside);
    }
    require(def, Kind::Requires, frame);
    Value value;
    try {
      value = block(def.kids.back(), frame);
    } catch (Returned &returned) {
      value = std::move(returned.value);
    }
    frame.scopes.resize(1);
    require(def, Kind::Ensures, frame);
    return value;
  }

  void require(const Node &def, const Kind which, Frame &frame) {
    for (const auto &kid : def.kids)
      if (kid.kind == which && results(kid.kids.at(0), frame).empty())
        throw Failed{};
  }

  /// Name resolution of a bare call (§8.5): the owner's own defs, then the
  /// methods of the capacities it uses.
  Value called(const Node &expression, Frame &frame) {
    std::vector<Value> arguments;
    for (const auto &kid : expression.kids) {
      const auto values = results(kid, frame);
      if (values.empty()) throw Failed{};
      arguments.push_back(values.front());
    }
    const auto &owner = *ownerOf(frame.self).decl;
    if (expression.kind == Kind::Call)
      for (const auto &member : owner.kids)
        if (member.kind == Kind::Def && member.name == expression.name)
          return call(member, frame.self, std::move(arguments), nullptr);
    for (const auto &uses : owner.kids) {
      if (uses.kind != Kind::Uses) continue;
      if (expression.kind == Kind::SkillCall && uses.name != expression.other)
        continue;
      for (const auto &capacity : lineage(uses.name))
        for (const auto &signature : named(capacity).kids) {
          if (signature.kind != Kind::Signature ||
              signature.name != expression.name)
            continue;
          const auto at = providerOf(uses.name);
          if (!at) throw Failed{};
          for (const auto &member : world_.skills[*at].decl->kids)
            if (member.kind == Kind::Def && member.name == expression.name)
              return call(member, {Self::Is::Skill, *at}, std::move(arguments),
                          &signature);
        }
    }
    throw Unanswered{"nothing to call"};
  }

  // -- Values and conditions: every result, in the order search finds them ----

  std::vector<Value> results(const Node &node, Frame &frame) {
    step();
    const auto kid = [&](const std::size_t i) -> const Node & {
      if (i >= node.kids.size()) throw Unanswered{"a part is missing"};
      return node.kids[i];
    };
    const auto each = [&](const auto &made) {
      std::vector<Value> out;
      for (const auto &left : results(kid(0), frame))
        for (const auto &right : results(kid(1), frame))
          if (auto value = made(left, right)) out.push_back(*std::move(value));
      return out;
    };
    switch (node.kind) {
    case Kind::Literal:
      return {node.value};
    case Kind::Name: {
      // Reading an empty place fails (§8.3).
      auto &held = read(node.name, frame);
      if (std::holds_alternative<std::monostate>(held)) return {};
      return {held};
    }
    case Kind::EventField: {
      if (frame.event == nullptr) throw Unanswered{"no event"};
      const auto found = frame.event->fields.find(node.name);
      if (found == frame.event->fields.end()) throw Unanswered{"no field"};
      return {found->second};
    }
    case Kind::Arithmetic:
      return each([&](const Value &left, const Value &right) {
        return arithmetic(node.name, left, right);
      });
    case Kind::Call:
    case Kind::SkillCall:
      try {
        return {called(node, frame)};
      } catch (const Failed &) {
        return {};
      }
    case Kind::Conditional:
      return results(kid(results(kid(0), frame).empty() ? 2 : 1), frame);
    case Kind::Index: {
      std::vector<Value> out;
      for (const auto &index : results(kid(1), frame)) {
        const auto at = number(index);
        if (at < 1) throw Unanswered{"an index under 1"};
        if (static_cast<std::size_t>(at) <= kid(0).kids.size())
          out.push_back(kid(0).kids[static_cast<std::size_t>(at - 1)].value);
      }
      return out;
    }
    case Kind::Static:
      return results(kid(0), frame);
    case Kind::Compare:
      return each(
          [&](const Value &left, const Value &right) -> std::optional<Value> {
            return compares(node.name, left, right) ? std::optional{right}
                                                    : std::nullopt;
          });
    case Kind::Either:
    case Kind::Or: {
      auto out = results(kid(0), frame);
      std::ranges::copy(results(kid(1), frame), std::back_inserter(out));
      return out;
    }
    case Kind::And: {
      std::vector<Value> out;
      for (std::size_t i = results(kid(0), frame).size(); i-- > 0;)
        std::ranges::copy(results(kid(1), frame), std::back_inserter(out));
      return out;
    }
    case Kind::Not:
      if (results(kid(0), frame).empty()) return {Value{}};
      return {};
    default:
      throw Unanswered{"not a value"};
    }
  }

  static std::int64_t number(const Value &value) {
    if (const auto *n = std::get_if<std::int64_t>(&value)) return *n;
    throw Unanswered{"not a number"};
  }

  static std::optional<Value>
  arithmetic(const std::string &sign, const Value &left, const Value &right) {
    if (sign == "++") {
      const auto *a = std::get_if<std::string>(&left);
      const auto *b = std::get_if<std::string>(&right);
      if (a == nullptr || b == nullptr) throw Unanswered{"not a text"};
      if (a->size() + b->size() > 4096) throw Unanswered{"a long text"};
      return Value{*a + *b};
    }
    const auto a = number(left);
    const auto b = number(right);
    if ((sign == "/" || sign == "%") && b == 0) return std::nullopt;
    const std::int64_t made = sign == "+"   ? a + b
                              : sign == "-" ? a - b
                              : sign == "*" ? a * b
                              : sign == "/" ? a / b
                                            : a % b;
    if (made > kLargest || made < -kLargest) throw Unanswered{"a big number"};
    return Value{made};
  }

  static bool compares(const std::string &sign, const Value &left,
                       const Value &right) {
    if (left.index() != right.index()) throw Unanswered{"two types"};
    if (sign == "==") return left == right;
    if (sign == "!=") return left != right;
    if (sign == "<") return left < right;
    if (sign == "<=") return left <= right;
    if (sign == ">") return left > right;
    return left >= right;
  }

  Value &read(const std::string &name, Frame &frame) {
    for (auto scope = frame.scopes.rbegin(); scope != frame.scopes.rend();
         ++scope)
      if (const auto found = scope->find(name); found != scope->end())
        return found->second;
    auto &fields = ownerOf(frame.self).fields;
    if (const auto found = fields.find(name); found != fields.end())
      return found->second;
    throw Unanswered{"no name " + name};
  }

  // -- Statements
  // ---------------------------------------------------------------

  Value one(const Node &node, Frame &frame) {
    const auto values = results(node, frame);
    if (values.empty()) throw Failed{};
    return values.front();
  }

  /// The value of the last statement.
  Value block(const Node &node, Frame &frame) {
    frame.scopes.emplace_back();
    Value value;
    for (const auto &statement : node.kids) value = perform(statement, frame);
    frame.scopes.pop_back();
    return value;
  }

  Value perform(const Node &node, Frame &frame) {
    step();
    switch (node.kind) {
    case Kind::Let:
      frame.scopes.back()[node.name] = one(node.kids.at(0), frame);
      return {};
    case Kind::Assign: {
      auto value             = one(node.kids.at(0), frame);
      read(node.name, frame) = std::move(value);
      return {};
    }
    case Kind::If:
      if (!results(node.kids.at(0), frame).empty())
        (void)block(node.kids.at(1), frame);
      else if (node.kids.size() > 2)
        (void)block(node.kids[2], frame);
      return {};
    case Kind::For: {
      std::vector<Value> over;
      const auto &source = node.kids.at(0);
      if (source.kind == Kind::Range) {
        const auto from = number(one(source.kids.at(0), frame));
        const auto to   = number(one(source.kids.at(1), frame));
        for (auto n = from; n <= to; ++n) {
          step();
          over.emplace_back(n);
        }
      } else {
        for (const auto &item : source.kids) over.push_back(item.value);
      }
      for (const auto &value : over) {
        frame.scopes.push_back({{node.name, value}});
        (void)block(node.kids.at(1), frame);
        frame.scopes.pop_back();
      }
      return {};
    }
    case Kind::While:
      frame.scopes.back()[node.name] = std::int64_t{0};
      while (number(read(node.name, frame)) < number(node.value)) {
        (void)block(node.kids.at(0), frame);
        read(node.name, frame) = number(read(node.name, frame)) + 1;
      }
      return {};
    case Kind::Statement:
      return one(node.kids.at(0), frame);
    case Kind::Return:
      throw Returned{one(node.kids.at(0), frame)};
    case Kind::Fail:
      throw Failed{};
    case Kind::Consume:
      consumed_ = true;
      return {};
    case Kind::Emit:
    case Kind::EmitVar: {
      Trigger out{.name = node.name};
      for (const auto &kid : node.kids) out.fields[kid.label] = one(kid, frame);
      world_.sent.push_back(std::move(out));
      return {};
    }
    case Kind::Believe:
    case Kind::Forget:
    case Kind::Revise:
      believes(node, frame);
      return {};
    case Kind::Install:
      install(named(node.name));
      return {};
    case Kind::Uninstall:
      if (std::erase_if(world_.skills, [&](const Owner &skill) {
            return skill.decl->name == node.name;
          }) == 0)
        throw Unanswered{"nothing to uninstall"};
      return {};
    case Kind::Mount:
      world_.behaviors.push_back(started(named(node.name)));
      return {};
    case Kind::Unmount: {
      const auto found =
          std::ranges::find_if(world_.behaviors, [&](const Owner &behavior) {
            return behavior.decl->name == node.name;
          });
      if (found == world_.behaviors.end())
        throw Unanswered{"nothing to unmount"};
      world_.behaviors.erase(found);
      return {};
    }
    case Kind::Adopt: {
      Intention made{.goal = node.name, .arguments = {}};
      for (const auto &kid : node.kids)
        made.arguments.push_back(one(kid, frame));
      world_.intentions.push_back(std::move(made));
      return {};
    }
    default:
      throw Unanswered{"not a statement"};
    }
  }

  // -- Beliefs (§6.1), all of them the agent's own ----------------------------

  void believes(const Node &node, Frame &frame) {
    std::vector<Value> given;
    for (const auto &kid : node.kids)
      given.push_back(kid.kind == Kind::Hole ? Value{} : one(kid, frame));
    std::size_t keys = 0;
    for (const auto &kid : named(node.name).kids)
      if (kid.kind == Kind::Key) ++keys;
    const auto same = [&](const Fact &fact, const std::size_t count) {
      for (std::size_t i = 0; i < count; ++i)
        if (node.kids[i].kind != Kind::Hole && given[i] != fact.arguments.at(i))
          return false;
      return true;
    };
    const auto raise = [&](const char sign, const Fact &fact) {
      world_.pending.push_back({.name      = fact.predicate,
                                .fields    = {},
                                .sign      = sign,
                                .arguments = fact.arguments});
    };
    Fact made{.predicate = node.name, .arguments = given};
    const bool asserts = node.kind != Kind::Forget;
    // Which facts go: those with this key, and without one all of them for a
    // `revise` and none for a `believe`.
    const auto goes = [&](const Fact &fact) {
      if (fact.predicate != node.name) return false;
      if (!asserts) return same(fact, node.kids.size());
      if (fact == made) return false;
      if (keys == 0) return node.kind == Kind::Revise;
      return same(fact, keys);
    };
    std::vector<Fact> kept;
    for (const auto &fact : world_.facts)
      if (goes(fact))
        raise('-', fact);
      else
        kept.push_back(fact);
    world_.facts = std::move(kept);
    if (asserts && !std::ranges::contains(world_.facts, made)) {
      raise('+', made);
      world_.facts.push_back(std::move(made));
    }
  }

  // -- Events
  // -------------------------------------------------------------------

  Trigger triggerOf(const Node &send) const {
    Trigger out{.name = send.name};
    for (const auto &kid : send.kids) out.fields[kid.label] = kid.value;
    return out;
  }

  struct Clause {
    const Node *decl;
    Self self;
  };

  void handle(const Trigger &trigger) {
    std::vector<Clause> clauses;
    std::vector<std::string> names{trigger.name};
    if (trigger.sign == 0) {
      for (const auto &decl : program_.kids)
        if (decl.kind == Kind::Event && decl.name == trigger.name) {
          names = lineage(trigger.name);
          ++out_.outcome.events[trigger.name];
        }
      if (trigger.name == "Check" && out_.hidden.empty())
        for (const auto &behavior : world_.behaviors)
          for (const auto &[name, value] : behavior.fields)
            out_.hidden.emplace(behavior.decl->name + "." + name, value);
    }
    const auto collect = [&](const Node &decl, const Self self) {
      for (const auto &member : decl.kids) {
        const bool belief = member.kind == Kind::BeliefHandler;
        if (trigger.sign != 0 ? belief && member.name == trigger.name &&
                                    member.other.front() == trigger.sign
                              : member.kind == Kind::Handler &&
                                    std::ranges::contains(names, member.name))
          clauses.push_back({&member, self});
      }
    };
    collect(*world_.agent.decl, {});
    for (std::size_t i = 0; i < world_.behaviors.size(); ++i)
      collect(*world_.behaviors[i].decl, {Self::Is::Behavior, i});
    std::ranges::stable_sort(clauses, std::ranges::greater{},
                             [](const Clause &clause) {
                               for (const auto &kid : clause.decl->kids)
                                 if (kid.kind == Kind::Priority)
                                   return number(kid.value);
                               return std::int64_t{0};
                             });
    consumed_ = false;
    for (const auto &clause : clauses) {
      Frame frame{.self = clause.self, .event = &trigger};
      std::size_t next = 0;
      for (const auto &kid : clause.decl->kids)
        if (kid.kind == Kind::Param)
          frame.scopes.back()[kid.name] = trigger.arguments.at(next++);
      const auto &guard = clause.decl->kids.front();
      if (guard.kind == Kind::Guard && results(guard.kids.at(0), frame).empty())
        continue;
      // A handler that fails leaves no trace.
      const auto before = world_;
      try {
        (void)block(clause.decl->kids.back(), frame);
      } catch (const Failed &) {
        world_       = before;
        consumed_    = false;
        out_.failure = true;
      }
      if (consumed_) break;
    }
  }

  // -- Goals: `perform` ones, a plan at a time
  // ----------------------------------

  void pursue(const Intention &intention) {
    const auto &goal = named(intention.goal);
    for (const auto &plan : world_.agent.decl->kids) {
      if (plan.kind != Kind::Plan || plan.name != intention.goal) continue;
      Frame frame;
      std::size_t next = 0;
      for (const auto &kid : goal.kids)
        if (kid.kind == Kind::Param)
          frame.scopes.back()[kid.name] = intention.arguments.at(next++);
      bool done = true;
      for (const auto &statement : plan.kids.at(0).kids) {
        // Each statement of a plan has a choice point of its own.
        const auto before = world_;
        try {
          (void)perform(statement, frame);
        } catch (const Failed &) {
          world_       = before;
          out_.failure = true;
          done         = false;
          break;
        }
      }
      world_.pending.push_back({.name = done ? "GoalAchieved" : "PlanFailed"});
      if (done) return;
    }
    world_.pending.push_back({.name = "GoalFailed"});
  }

  const Node &program_;
  World world_;
  Expected out_;
  std::size_t steps_{0};
  std::size_t depth_{0};
  bool consumed_{false};
};

} // namespace

std::expected<Expected, std::string> expectedOf(const Node &program) {
  try {
    return Model{program}.run();
  } catch (const Unanswered &unanswered) {
    return std::unexpected(unanswered.why);
  } catch (const Failed &) {
    return std::unexpected("it fails while the agent is made");
  } catch (const Returned &) {
    return std::unexpected("a return outside a def");
  } catch (const std::out_of_range &) {
    return std::unexpected("a part is missing");
  }
}

} // namespace xanadu::vagent::fuzz
