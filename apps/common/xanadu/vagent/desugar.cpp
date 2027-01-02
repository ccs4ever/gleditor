#include "common/xanadu/vagent/desugar.hpp"

#include "common/xanadu/vagent/ast_clone.hpp"
#include "common/xanadu/vagent/marshal.hpp"

#include <algorithm>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <utility>

namespace xanadu::vagent {
namespace {

ExprPtr make(const ExprKind kind, std::string text, const SourceLocation loc,
             std::vector<ExprPtr> children = {}) {
  auto out      = std::make_unique<Expr>();
  out->kind     = kind;
  out->text     = std::move(text);
  out->loc      = loc;
  out->children = std::move(children);
  return out;
}

ExprPtr nameOf(std::string name, const SourceLocation loc) {
  return make(ExprKind::Identifier, std::move(name), loc);
}

ExprPtr let(std::string name, ExprPtr value) {
  const auto loc = value->loc;
  std::vector<ExprPtr> children;
  children.push_back(std::move(value));
  return make(ExprKind::Let, std::move(name), loc, std::move(children));
}

/// Calls @p visit with the pointer to each expression directly inside @p expr.
void forEachPart(Expr &expr, const auto &visit) {
  for (auto &child : expr.children) visit(child);
  for (auto *part : {&expr.scope, &expr.recipients, &expr.deadline, &expr.guard,
                     &expr.recovery})
    visit(*part);
}

/// Gives each name in @p expr that @p names has the name it has there.
void rename(ExprPtr &expr, const std::map<std::string, std::string> &names) {
  if (!expr) return;
  if (expr->kind == ExprKind::Identifier)
    if (const auto found = names.find(expr->text); found != names.end())
      expr->text = found->second;
  forEachPart(*expr, [&](ExprPtr &part) { rename(part, names); });
}

/// A condition of a def, in the def's own names.
struct Condition {
  bool postcondition{false};
  ExprPtr test;
};

/// @p body between its conditions: { requires; body; ensures; value }.
ExprPtr guarded(ExprPtr body, std::vector<Condition> conditions,
                const bool givesValue) {
  if (conditions.empty()) return body;
  const auto loc = body->loc;
  auto out       = make(ExprKind::Block, "", loc);
  const auto add = [&](const bool post) {
    for (auto &condition : conditions)
      if (condition.postcondition == post)
        out->children.push_back(std::move(condition.test));
  };
  const bool tested =
      std::ranges::any_of(conditions, &Condition::postcondition);
  add(false);
  if (tested && givesValue) {
    out->children.push_back(let(std::string{kContractResult}, std::move(body)));
    add(true);
    out->children.push_back(nameOf(std::string{kContractResult}, loc));
  } else {
    out->children.push_back(std::move(body));
    if (tested) {
      add(true);
      out->children.push_back(make(ExprKind::Unit, "", loc));
    }
  }
  return out;
}

/// The program's rewriter. One per program.
class Desugar {
public:
  explicit Desugar(Program &program) : program_(program) {}

  void run() {
    placeDefs();
    for (auto &decl : program_.declarations)
      if (decl.kind == DeclKind::Agent) startFields(decl);
    for (auto &decl : program_.declarations) {
      if (decl.kind == DeclKind::Skill) capacityConditions(decl);
      declaration(decl);
      if (decl.kind == DeclKind::Agent || decl.kind == DeclKind::Skill ||
          decl.kind == DeclKind::Behavior)
        effectConditions(decl);
    }
  }

private:
  Program &program_;

  // -- defs outside an agent

  /// Adds the names @p expr uses to @p out.
  static void names(const Expr &expr, std::set<std::string> &out) {
    if (expr.kind == ExprKind::Identifier) out.insert(expr.text);
    for (const auto &child : expr.children)
      if (child) names(*child, out);
    for (const auto *part : {&expr.scope, &expr.recipients, &expr.deadline,
                             &expr.guard, &expr.recovery})
      if (*part) names(**part, out);
  }

  /// Adds the names @p decl uses to @p out.
  static void namesIn(const Decl &decl, std::set<std::string> &out) {
    for (const auto *part : {&decl.body, &decl.guard, &decl.initializer,
                             &decl.trigger, &decl.deadline})
      if (*part) names(**part, out);
    for (const auto &contract : decl.contracts)
      if (contract.condition) names(*contract.condition, out);
    for (const auto &clause : decl.goalClauses)
      if (clause.condition) names(*clause.condition, out);
    for (const auto &member : decl.members) namesIn(member, out);
  }

  /// Gives a def outside every agent to the agent, whose module exports it,
  /// and to each skill and behavior that calls it: a call goes to a def of
  /// its own declaration. It names nothing of the declaration it goes to, so
  /// each copy does the same. A program of defs alone gets an agent to hold
  /// them.
  void placeDefs() {
    std::vector<Decl> defs;
    std::erase_if(program_.declarations, [&](Decl &decl) {
      if (decl.kind != DeclKind::Method) return false;
      defs.push_back(std::move(decl));
      return true;
    });
    if (defs.empty()) return;
    bool held = false;
    for (auto &decl : program_.declarations) {
      if (decl.kind != DeclKind::Agent && decl.kind != DeclKind::Skill &&
          decl.kind != DeclKind::Behavior)
        continue;
      if (decl.kind == DeclKind::Agent) held = true;
      std::set<std::string> used;
      namesIn(decl, used);
      if (decl.kind != DeclKind::Agent)
        for (std::size_t before = 0; before != used.size();) {
          before = used.size();
          for (const auto &def : defs)
            if (used.contains(def.name)) namesIn(def, used);
        }
      for (const auto &def : defs)
        if (decl.kind == DeclKind::Agent || used.contains(def.name))
          decl.members.push_back(cloneDecl(def));
    }
    if (held) return;
    Decl holder;
    holder.kind    = DeclKind::Agent;
    holder.name    = kDefsHolder;
    holder.loc     = defs.front().loc;
    holder.members = std::move(defs);
    program_.declarations.push_back(std::move(holder));
  }

  // -- fields that start with a computed value

  /// Whether a field can hold @p value from the start, with nothing run.
  static bool startsWhole(const Expr &value) {
    switch (value.kind) {
    case ExprKind::String:
    case ExprKind::None:
    case ExprKind::Static:
      return true;
    case ExprKind::Call:
      // The agent's own cell is there before anything runs.
      return value.children.size() == 1 &&
             value.children.front()->kind == ExprKind::Identifier &&
             value.children.front()->text == "agent_cell";
    default:
      return literalNumber(value).has_value();
    }
  }

  /// The computed starting values of @p agent's fields go to the def
  /// kStartFields, which the agent's creation runs. A program that imports a
  /// def runs no creation, so a def that reads such a field asks for the
  /// values first.
  void startFields(Decl &agent) {
    std::set<std::string> computed;
    std::vector<ExprPtr> steps;
    const auto assign = [](std::string name, ExprPtr value) {
      const auto loc = value->loc;
      std::vector<ExprPtr> sides;
      sides.push_back(nameOf(std::move(name), loc));
      sides.push_back(std::move(value));
      return make(ExprKind::Binary, ":=", loc, std::move(sides));
    };
    for (auto &member : agent.members)
      if (member.kind == DeclKind::Field && member.initializer &&
          !startsWhole(*member.initializer)) {
        computed.insert(member.name);
        steps.push_back(assign(member.name, std::move(member.initializer)));
      }
    if (computed.empty()) return;
    const auto loc    = agent.loc;
    const auto number = [&](const char *text) {
      return make(ExprKind::Integer, text, loc);
    };
    // First, so that a def one of the values calls does not ask again.
    steps.insert(steps.begin(),
                 assign(std::string{kFieldsStarted}, number("1")));
    const auto start = [&] {
      std::vector<ExprPtr> callee;
      callee.push_back(nameOf(std::string{kStartFields}, loc));
      return make(ExprKind::Call, "", loc, std::move(callee));
    };
    for (bool more = true; more;) {
      more = false;
      for (const auto &member : agent.members) {
        if (member.kind != DeclKind::Method || computed.contains(member.name))
          continue;
        std::set<std::string> used;
        namesIn(member, used);
        if (std::ranges::none_of(used, [&](const std::string &name) {
              return computed.contains(name);
            }))
          continue;
        computed.insert(member.name);
        more = true;
      }
    }
    for (auto &member : agent.members) {
      if (member.kind != DeclKind::Method || !member.body ||
          !computed.contains(member.name))
        continue;
      std::vector<ExprPtr> sides;
      sides.push_back(nameOf(std::string{kFieldsStarted}, loc));
      sides.push_back(number("0"));
      std::vector<ExprPtr> parts;
      parts.push_back(make(ExprKind::Binary, "==", loc, std::move(sides)));
      parts.push_back(start());
      std::vector<ExprPtr> body;
      body.push_back(make(ExprKind::If, "", loc, std::move(parts)));
      body.push_back(std::move(member.body));
      member.body = make(ExprKind::Block, "", loc, std::move(body));
    }
    Decl started;
    started.kind        = DeclKind::Field;
    started.name        = kFieldsStarted;
    started.loc         = loc;
    started.result      = Type{"Int", {}};
    started.initializer = number("0");
    agent.members.push_back(std::move(started));
    Decl values;
    values.kind = DeclKind::Method;
    values.name = kStartFields;
    values.loc  = loc;
    values.body = make(ExprKind::Block, "", loc, std::move(steps));
    agent.members.push_back(std::move(values));
    agent.initializer = start();
  }

  // -- requires, ensures

  /// Moves the conditions of the capacity methods that @p skill implements to
  /// its defs.
  void capacityConditions(Decl &skill) {
    for (const auto *capacity : capacitiesOf(program_, skill.names))
      for (const auto &signature : capacity->members) {
        if (signature.kind != DeclKind::Method) continue;
        const auto def =
            std::ranges::find_if(skill.members, [&](const Decl &member) {
              return member.kind == DeclKind::Method && member.body &&
                     member.name == signature.name &&
                     member.parameters.size() == signature.parameters.size();
            });
        if (def == skill.members.end()) continue;
        std::map<std::string, std::string> names;
        for (std::size_t i = 0; i < signature.parameters.size(); ++i)
          names.emplace(signature.parameters[i].name, def->parameters[i].name);
        for (const auto &contract : signature.contracts) {
          if (!contract.condition) continue;
          Contract own{.postcondition = contract.postcondition,
                       .condition     = cloneExpr(contract.condition),
                       .loc           = contract.loc};
          rename(own.condition, names);
          def->contracts.push_back(std::move(own));
        }
      }
  }

  void declaration(Decl &decl) {
    if ((decl.kind == DeclKind::Method || decl.kind == DeclKind::Answer) &&
        decl.body) {
      std::vector<Condition> conditions;
      for (auto &contract : decl.contracts)
        if (contract.condition)
          conditions.push_back(
              {contract.postcondition, std::move(contract.condition)});
      decl.contracts.clear();
      decl.body = guarded(std::move(decl.body), std::move(conditions),
                          decl.result && decl.result->name != "()");
    }
    if (decl.kind == DeclKind::Handler &&
        (!decl.trigger || decl.trigger->kind == ExprKind::Identifier)) {
      std::set<std::string> names{"occurrence"};
      if (decl.binding) names.insert(*decl.binding);
      details(decl.guard, names);
      details(decl.body, names);
    }
    for (auto *part : {&decl.body, &decl.guard, &decl.initializer})
      if (*part) emitted(*part);
    for (auto &member : decl.members) declaration(member);
  }

  /// Puts the conditions of each effect that @p owner calls in a statement
  /// before the call.
  void effectConditions(Decl &owner) {
    std::map<std::string, const Decl *> effects;
    for (const auto &member : owner.members)
      if (member.kind == DeclKind::Uses)
        for (const auto &used : member.names)
          for (const auto *capacity : capacitiesOf(program_, {used}))
            for (const auto &method : capacity->members)
              if (method.kind == DeclKind::Method && method.effect &&
                  !method.contracts.empty())
                for (const auto &name : {method.name, used + "." + method.name})
                  effects.emplace(name, &method);
    if (effects.empty()) return;
    for (auto &member : owner.members)
      if (member.body) beforeEffects(member.body, effects);
  }

  static const Expr *
  effectCall(const Expr &statement,
             const std::map<std::string, const Decl *> &effects) {
    const auto *call = &statement;
    if ((statement.kind == ExprKind::Let ||
         (statement.kind == ExprKind::Binary && statement.text == ":=")) &&
        !statement.children.empty())
      call = statement.children.back().get();
    return call->kind == ExprKind::Call && effects.contains(calleeName(*call))
               ? call
               : nullptr;
  }

  static void
  beforeEffects(ExprPtr &body,
                const std::map<std::string, const Decl *> &effects) {
    if (body->kind != ExprKind::Block) {
      if (!effectCall(*body, effects)) return;
      const auto loc = body->loc;
      std::vector<ExprPtr> only;
      only.push_back(std::move(body));
      body = make(ExprKind::Block, "", loc, std::move(only));
    }
    std::vector<ExprPtr> out;
    for (auto &statement : body->children) {
      if (const auto *call = effectCall(*statement, effects)) {
        const auto &method = *effects.at(calleeName(*call));
        auto test          = make(ExprKind::Block, "", statement->loc);
        for (std::size_t i = 0;
             i < method.parameters.size() && i + 1 < call->children.size(); ++i)
          test->children.push_back(
              let(method.parameters[i].name, cloneExpr(call->children[i + 1])));
        for (const auto &contract : method.contracts)
          if (contract.condition)
            test->children.push_back(cloneExpr(contract.condition));
        out.push_back(std::move(test));
      }
      out.push_back(std::move(statement));
    }
    body->children = std::move(out);
  }

  // -- An event's own details

  static bool binds(const Expr &expr, const std::set<std::string> &names) {
    if ((expr.kind == ExprKind::Let && names.contains(expr.text)) ||
        (expr.binding && names.contains(*expr.binding)))
      return true;
    return std::ranges::any_of(expr.children, [&](const ExprPtr &child) {
      return child && binds(*child, names);
    });
  }

  static void details(ExprPtr &expr, std::set<std::string> names) {
    if (!expr) return;
    // A name that a statement gives something else is no event there.
    std::erase_if(
        names, [&](const std::string &name) { return binds(*expr, {name}); });
    replaceDetails(*expr, names);
  }

  static void replaceDetails(Expr &expr, const std::set<std::string> &names) {
    if (expr.kind == ExprKind::Field && !expr.children.empty() &&
        expr.children.front() &&
        expr.children.front()->kind == ExprKind::Identifier &&
        names.contains(expr.children.front()->text) &&
        (expr.text == "source" || expr.text == "ordinal" ||
         expr.text == "space" || expr.text == "time"))
      expr.children.front()->text = kEventDetails;
    // The event an await waits for has details of its own.
    if (expr.kind == ExprKind::AwaitEvent && expr.guard && expr.binding) {
      auto inner = names;
      inner.insert(*expr.binding);
      replaceDetails(*expr.guard, inner);
    }
    forEachPart(expr, [&](ExprPtr &part) {
      if (part && (&part != &expr.guard || expr.kind != ExprKind::AwaitEvent))
        replaceDetails(*part, names);
    });
  }

  // -- emit of a local

  static bool assigns(const Expr &expr, const std::string &name) {
    if (expr.kind == ExprKind::Binary &&
        (expr.text == ":=" || expr.text == "<-") && !expr.children.empty() &&
        expr.children.front()->kind == ExprKind::Identifier &&
        expr.children.front()->text == name)
      return true;
    return std::ranges::any_of(expr.children, [&](const ExprPtr &child) {
      return child && assigns(*child, name);
    });
  }

  /// @p known has the event each local of the blocks around @p expr holds.
  static void emitted(ExprPtr &expr,
                      std::map<std::string, const Expr *> known = {}) {
    if (!expr) return;
    if (expr->kind == ExprKind::Emit && !expr->children.empty() &&
        expr->children.front()->kind == ExprKind::Identifier)
      if (const auto held = known.find(expr->children.front()->text);
          held != known.end())
        expr->children.front() = cloneExpr(*held->second);
    if (expr->kind == ExprKind::For && expr->binding)
      known.erase(*expr->binding);
    forEachPart(*expr, [&](ExprPtr &part) {
      emitted(part, known);
      if (!part) return;
      if (expr->kind != ExprKind::Block) return;
      if (part->kind == ExprKind::Let && !part->children.empty()) {
        if (part->children.front()->kind == ExprKind::Record &&
            !assigns(*expr, part->text))
          known.insert_or_assign(part->text, part->children.front().get());
        else
          known.erase(part->text);
      }
    });
  }
};

} // namespace

std::string calleeName(const Expr &call) {
  if (call.children.empty() || !call.children.front()) return {};
  const auto &callee = *call.children.front();
  if (callee.kind == ExprKind::Identifier) return callee.text;
  if (callee.kind == ExprKind::Field && !callee.children.empty() &&
      callee.children.front() &&
      callee.children.front()->kind == ExprKind::Identifier)
    return callee.children.front()->text + "." + callee.text;
  return {};
}

std::vector<const Decl *> capacitiesOf(const Program &program,
                                       const std::vector<std::string> &names) {
  std::vector<const Decl *> out;
  std::vector<std::string> open = names;
  while (!open.empty()) {
    const auto name = std::move(open.back());
    open.pop_back();
    for (const auto &decl : program.declarations)
      if (decl.kind == DeclKind::Capacity && decl.name == name &&
          !std::ranges::contains(out, &decl)) {
        out.push_back(&decl);
        open.insert(open.end(), decl.names.begin(), decl.names.end());
      }
  }
  return out;
}

Program desugar(const Program &program) {
  auto out = cloneProgram(program);
  Desugar{out}.run();
  return out;
}

} // namespace xanadu::vagent
