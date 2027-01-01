/**
 * @file strictness.cpp
 * @brief A strictness analysis over the syntax tree: what an expression is
 *        sure to read before it has a value, found by assuming that every
 *        function reads all its arguments and taking back what does not hold
 *        until nothing more changes.
 */
#include "common/xanadu/vlace/strictness.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <deque>
#include <iterator>
#include <optional>
#include <set>
#include <span>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>

#include "common/xanadu/vlace/names.hpp"

namespace xanadu::vlace {

namespace {

/// How many expressions the analysis may look at in all, and how often it may
/// go over the program, before it leaves every argument as it is.
constexpr std::size_t kMostVisits = 500'000;
constexpr int kMostRounds         = 24;

/// A name where it is bound, by a number of its own: two of one name differ.
using Binder = std::size_t;
/// What an expression is sure to read.
using Reads = std::set<Binder>;

/// Whether matching @p pattern looks at the value.
bool looksAt(const PatternNode &pattern) {
  return !std::holds_alternative<PWildcard>(pattern.node) &&
         !std::holds_alternative<PVar>(pattern.node);
}

/// The names in scope, the closest first.
struct Scope {
  std::string_view name;
  Binder binder;
  const Scope *outer;
};

class Analysis {
public:
  /// Goes over the program with @p walk until what is known of each function
  /// holds, and then once more to mark the calls.
  template <class Walk> void run(const Walk &walk) {
    for (int round = 0; round < kMostRounds; ++round) {
      changed_ = false;
      over(walk);
      if (tooMuch_) return;
      if (!changed_) {
        marking_ = true;
        over(walk);
        return;
      }
    }
  }

  void program(Program &program) {
    const Scope *scope = nullptr;
    std::vector<std::pair<std::span<const Pattern>, ExprNode *>> bodies;
    for (auto &decl : program.decls) {
      auto *value = std::get_if<ValueDecl>(&decl);
      if (value == nullptr) continue;
      auto [params, body] = taken(value->params, *value->body);
      scope = named(scope, value->name, params.empty() ? nullptr : body,
                    params.size());
      bodies.emplace_back(params, body);
    }
    for (const auto &[params, body] : bodies) function(params, *body, scope);
    if (program.result) reads(**program.result, scope);
  }

  Reads reads(ExprNode &e, const Scope *scope);

private:
  using Params = std::span<const Pattern>;

  template <class Walk> void over(const Walk &walk) {
    scopes_.clear();
    called_.clear();
    binders_ = 0;
    walk(*this);
  }

  const Scope *bound(const Scope *outer, const std::string_view name) {
    return &scopes_.emplace_back(name, binders_++, outer);
  }
  const Scope *bound(const Scope *outer, const PatternNode &pattern) {
    for (const auto name : boundNames(pattern)) outer = bound(outer, name);
    return outer;
  }
  /// @p name bound to the function with @p body, of @p arity arguments, or to
  /// some other value.
  const Scope *named(const Scope *outer, const std::string_view name,
                     const ExprNode *body, const std::size_t arity) {
    const auto *scope = bound(outer, name);
    if (body != nullptr) {
      readsAll_.try_emplace(body, std::vector<bool>(arity, true));
      called_.emplace(scope->binder, body);
    }
    return scope;
  }
  static const Scope *find(const Scope *at, const std::string_view name) {
    while (at != nullptr && at->name != name) at = at->outer;
    return at;
  }

  /// The parameters and the body of `name params... = body`, where a
  /// definition without parameters may be a `fn`.
  static std::pair<Params, ExprNode *> taken(const std::vector<Pattern> &params,
                                             ExprNode &body) {
    if (params.empty())
      if (auto *lambda = std::get_if<ELambda>(&body.node))
        return {lambda->params, lambda->body.get()};
    return {params, &body};
  }

  /// Looks through a function, and takes back what it does not read.
  void function(const Params params, ExprNode &body, const Scope *scope) {
    std::vector<std::optional<Binder>> own;
    for (const auto &param : params) {
      scope = bound(scope, *param);
      own.push_back(std::holds_alternative<PVar>(param->node)
                        ? std::optional{scope->binder}
                        : std::nullopt);
    }
    const auto read  = reads(body, scope);
    const auto known = readsAll_.find(&body);
    if (known == readsAll_.end()) return;
    for (std::size_t i = 0; i < params.size(); ++i) {
      const bool stays = own[i] ? read.contains(*own[i]) : looksAt(*params[i]);
      if (stays || !known->second[i]) continue;
      known->second[i] = false;
      changed_         = true;
    }
  }

  Reads ofCall(ExprNode &e, const Scope *scope);
  Reads ofOperator(ExprNode &e, EBinOp &node, const Scope *scope);
  Reads ofCase(ECase &node, const Scope *scope);
  Reads ofLet(ELet &node, const Scope *scope);

  /// By a function's body: whether it is sure to read each argument.
  std::unordered_map<const ExprNode *, std::vector<bool>> readsAll_;
  /// The body of the function that a name is bound to.
  std::unordered_map<Binder, const ExprNode *> called_;
  std::deque<Scope> scopes_; ///< a deque, so that a Scope stays where it is
  Binder binders_{0};
  std::size_t visits_{0};
  std::size_t depth_{0};
  bool changed_{false};
  bool marking_{false};
  bool tooMuch_{false};
};

Reads both(Reads one, const Reads &other) {
  one.insert(other.begin(), other.end());
  return one;
}

Reads either(const Reads &one, const Reads &other) {
  Reads out;
  std::ranges::set_intersection(one, other, std::inserter(out, out.end()));
  return out;
}

Reads Analysis::reads(ExprNode &e, const Scope *scope) {
  if (++visits_ > kMostVisits || depth_ >= maxExprNesting) tooMuch_ = true;
  if (tooMuch_) return {};
  ++depth_;
  auto out = std::visit(
      [&](auto &node) -> Reads {
        using T = std::remove_cvref_t<decltype(node)>;
        if constexpr (std::is_same_v<T, EVar>) {
          const auto *found = find(scope, node.name);
          return found == nullptr ? Reads{} : Reads{found->binder};
        } else if constexpr (std::is_same_v<T, EIf>) {
          auto cond      = reads(*node.cond, scope);
          const auto yes = reads(*node.then, scope);
          return both(std::move(cond), either(yes, reads(*node.elze, scope)));
        } else if constexpr (std::is_same_v<T, EApp>) {
          return ofCall(e, scope);
        } else if constexpr (std::is_same_v<T, EBinOp>) {
          return ofOperator(e, node, scope);
        } else if constexpr (std::is_same_v<T, ECase>) {
          return ofCase(node, scope);
        } else if constexpr (std::is_same_v<T, ELet>) {
          return ofLet(node, scope);
        } else if constexpr (std::is_same_v<T, ELambda>) {
          function(node.params, *node.body, scope);
          return {};
        } else if constexpr (std::is_same_v<T, EList> ||
                             std::is_same_v<T, ETuple>) {
          for (const auto &element : node.elems) reads(*element, scope);
          return {};
        } else if constexpr (std::is_same_v<T, ERecordUpdate>) {
          reads(*node.record, scope);
          for (const auto &field : node.fields) reads(*field.second, scope);
          return {};
        } else {
          return {}; // a literal, a constructor
        }
      },
      e.node);
  --depth_;
  return out;
}

Reads Analysis::ofCall(ExprNode &e, const Scope *scope) {
  // `f a b $ c` is f of three arguments.
  std::vector<ExprNode *> args;
  ExprNode *head = &e;
  for (;;) {
    if (auto *app = std::get_if<EApp>(&head->node)) {
      args.push_back(app->arg.get());
      head = app->fn.get();
    } else if (auto *low = std::get_if<EBinOp>(&head->node);
               low != nullptr && low->op == "$") {
      args.push_back(low->rhs.get());
      head = low->lhs.get();
    } else {
      break;
    }
  }
  std::ranges::reverse(args);
  auto out = reads(*head, scope);

  const std::vector<bool> *read = nullptr;
  if (const auto *name = std::get_if<EVar>(&head->node))
    if (const auto *found = find(scope, name->name))
      if (const auto body = called_.find(found->binder); body != called_.end())
        read = &readsAll_.at(body->second);
  // One that waits for more arguments reads none yet.
  if (read != nullptr && args.size() < read->size()) read = nullptr;
  for (std::size_t i = 0; i < args.size(); ++i) {
    const bool needed = read != nullptr && i < read->size() && (*read)[i];
    auto ofArgument   = reads(*args[i], scope);
    if (!needed) continue;
    out.merge(ofArgument);
    if (marking_) args[i]->needed = true;
  }
  return out;
}

Reads Analysis::ofOperator(ExprNode &e, EBinOp &node, const Scope *scope) {
  if (node.op == "$") return ofCall(e, scope);
  if (node.op == ":") {
    // A list is as deep as it is long, and reads none of its elements.
    for (auto *link = &node;;) {
      reads(*link->lhs, scope);
      auto *next = std::get_if<EBinOp>(&link->rhs->node);
      if (next == nullptr || next->op != ":") {
        reads(*link->rhs, scope);
        return {};
      }
      link = next;
    }
  }
  auto left        = reads(*node.lhs, scope);
  const auto right = reads(*node.rhs, scope);
  if (node.op == "&&" || node.op == "||") return left;
  static constexpr std::array<std::string_view, 12> kReadBoth{
      "+", "-", "*", "/", "%", "++", "==", "/=", "<", "<=", ">", ">="};
  return std::ranges::contains(kReadBoth, node.op)
             ? both(std::move(left), right)
             : Reads{};
}

Reads Analysis::ofCase(ECase &node, const Scope *scope) {
  auto value = reads(*node.scrutinee, scope);
  std::optional<Reads> out;
  for (auto &alt : node.alts) {
    const auto *inner = bound(scope, *alt.pattern);
    Reads here;
    if (alt.guard) here = reads(**alt.guard, inner);
    here = both(std::move(here), reads(*alt.body, inner));
    // A name for the whole value: to read it is to read the value.
    if (std::holds_alternative<PVar>(alt.pattern->node) &&
        here.contains(inner->binder))
      here = both(std::move(here), value);
    out = out ? either(*out, here) : std::move(here);
  }
  if (!out) return value;
  return !node.alts.empty() && looksAt(*node.alts.front().pattern)
             ? both(*std::move(out), value)
             : *std::move(out);
}

Reads Analysis::ofLet(ELet &node, const Scope *scope) {
  struct Bound {
    Binder binder;
    Reads value;
  };
  const auto with = [&](const Scope *outer, Binding &binding) {
    const auto *name = std::get_if<PVar>(&binding.pattern->node);
    if (name == nullptr) return bound(outer, *binding.pattern);
    auto *lambda = std::get_if<ELambda>(&binding.value->node);
    return lambda == nullptr ? named(outer, name->name, nullptr, 0)
                             : named(outer, name->name, lambda->body.get(),
                                     lambda->params.size());
  };
  std::vector<Bound> values;
  const auto *inner = scope;
  if (node.recursive) {
    std::vector<const Scope *> scopes{inner};
    for (auto &binding : node.bindings)
      scopes.push_back(with(scopes.back(), binding));
    inner = scopes.back();
    for (std::size_t i = 0; i < node.bindings.size(); ++i) {
      auto value = reads(*node.bindings[i].value, inner);
      if (scopes[i + 1] != scopes[i])
        values.push_back({scopes[i + 1]->binder, std::move(value)});
    }
  } else {
    for (auto &binding : node.bindings) {
      auto value         = reads(*binding.value, inner);
      const auto *before = std::exchange(inner, with(inner, binding));
      if (inner != before) values.push_back({inner->binder, std::move(value)});
    }
  }
  auto out = reads(*node.body, inner);
  // What is read of a name's value is read where the name is.
  for (auto at = values.rbegin(); at != values.rend(); ++at)
    if (out.contains(at->binder)) out.merge(at->value);
  return out;
}

} // namespace

void markNeededArguments(Program &program) {
  Analysis{}.run([&](Analysis &analysis) { analysis.program(program); });
}

void markNeededArguments(const Expr &expression) {
  Analysis{}.run(
      [&](Analysis &analysis) { analysis.reads(*expression, nullptr); });
}

} // namespace xanadu::vlace
