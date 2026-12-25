#include "common/xanadu/vagent/desugar.hpp"

#include "common/xanadu/vagent/ast_clone.hpp"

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
        for (std::size_t i = 0; i < method.parameters.size() &&
                                i + 1 < call->children.size();
             ++i)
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
    std::erase_if(names, [&](const std::string &name) {
      return binds(*expr, {name});
    });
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
