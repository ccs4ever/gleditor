/**
 * @file ast_walk.hpp
 * @brief The expressions directly inside a Vicon expression.
 */
#ifndef COMMON_XANADU_VICON_AST_WALK_HPP
#define COMMON_XANADU_VICON_AST_WALK_HPP

#include <string>
#include <tuple>
#include <type_traits>
#include <unordered_set>
#include <variant>

#include "common/xanadu/vicon/ast.hpp"

namespace xanadu::vicon {

/// Calls @p visit with each expression directly inside @p expr, in source
/// order.
template <typename Visit>
void forEachChild(const Expr &expr, const Visit &visit) {
  const auto child = [&](const ExprPtr &inner) {
    if (inner) visit(*inner);
  };
  std::visit(
      [&](const auto &node) {
        using T = std::decay_t<decltype(node)>;
        if constexpr (std::is_same_v<T, EUnary>) {
          child(node.operand);
        } else if constexpr (std::is_same_v<T, EBinary>) {
          child(node.left);
          child(node.right);
        } else if constexpr (std::is_same_v<T, EAlternation>) {
          child(node.first);
          child(node.second);
        } else if constexpr (std::is_same_v<T, ETo>) {
          child(node.lo);
          child(node.hi);
          child(node.by);
        } else if constexpr (std::is_same_v<T, ELimit>) {
          child(node.expr);
          child(node.count);
        } else if constexpr (std::is_same_v<T, ECall>) {
          for (const auto &arg : node.args) child(arg);
        } else if constexpr (std::is_same_v<T, ESubscript>) {
          child(node.base);
          child(node.index);
        } else if constexpr (std::is_same_v<T, ESlice>) {
          child(node.base);
          child(node.from);
          child(node.to);
        } else if constexpr (std::is_same_v<T, ESequence>) {
          for (const auto &inner : node.exprs) child(inner);
        } else if constexpr (std::is_same_v<T, EIf>) {
          child(node.cond);
          child(node.thenBranch);
          child(node.elseBranch);
        } else if constexpr (std::is_same_v<T, EWhile> ||
                             std::is_same_v<T, EUntil>) {
          child(node.cond);
          child(node.body);
        } else if constexpr (std::is_same_v<T, EEvery>) {
          child(node.gen);
          child(node.body);
        } else if constexpr (std::is_same_v<T, EBreak>) {
          child(node.result);
        } else if constexpr (std::is_same_v<T, EReturn> ||
                             std::is_same_v<T, ESuspend> ||
                             std::is_same_v<T, ERepeat> ||
                             std::is_same_v<T, EDelay>) {
          child(node.expr);
        } else if constexpr (std::is_same_v<T, ECase>) {
          child(node.subject);
          for (const auto &arm : node.arms) {
            child(arm.match);
            child(arm.body);
          }
          child(node.otherwise);
        }
      },
      expr.node);
}

/// Calls @p visit with @p expr and with every expression in it.
template <typename Visit>
void eachExpression(const Expr &expr, const Visit &visit) {
  visit(expr);
  forEachChild(expr, [&](const Expr &child) { eachExpression(child, visit); });
}

/// @p expr if it assigns to a name, with `:=` or `<-`; null otherwise.
inline const EBinary *nameAssignment(const Expr &expr) {
  const auto *binary = std::get_if<EBinary>(&expr.node);
  return binary != nullptr &&
                 (binary->op == EBinary::Op::Assign ||
                  binary->op == EBinary::Op::RevAssign) &&
                 std::holds_alternative<EIdent>(binary->left->node)
             ? binary
             : nullptr;
}

/// Calls @p visit with each name @p expr assigns, but for those a delayed
/// expression in it does, which are its own.
template <typename Visit>
void eachAssignedName(const Expr &expr, const Visit &visit) {
  if (std::holds_alternative<EDelay>(expr.node)) return;
  if (const auto *set = nameAssignment(expr))
    visit(std::get<EIdent>(set->left->node).name);
  forEachChild(expr,
               [&](const Expr &child) { eachAssignedName(child, visit); });
}

/// Whether @p expr holds a `return` or a `fail`, which end the call they are
/// in; one in a delayed expression does not.
inline bool endsItsCall(const Expr &expr) {
  if (std::holds_alternative<EDelay>(expr.node)) return false;
  bool found = std::holds_alternative<EReturn>(expr.node) ||
               std::holds_alternative<EFail>(expr.node);
  forEachChild(expr,
               [&](const Expr &child) { found = found || endsItsCall(child); });
  return found;
}

/// Calls @p visit with the name of each variable and call in @p expr whose
/// value it asks for, which a name it only assigns is not.
template <typename Visit>
void eachReadName(const Expr &expr, const Visit &visit) {
  if (const auto *set = nameAssignment(expr)) {
    eachReadName(*set->right, visit);
    return;
  }
  if (const auto *name = std::get_if<EIdent>(&expr.node)) visit(name->name);
  if (const auto *call = std::get_if<ECall>(&expr.node)) visit(call->name);
  forEachChild(expr, [&](const Expr &child) { eachReadName(child, visit); });
}

/// Calls @p visit with each name @p expr reads, and where, that nothing in it
/// has surely assigned by then. @p assigned holds the names set before it, and
/// those it surely sets once it has given a result.
template <typename Visit>
void eachUnsetRead(const Expr &expr, std::unordered_set<std::string> &assigned,
                   const Visit &visit) {
  using Names     = std::unordered_set<std::string>;
  const auto walk = [&visit](const ExprPtr &inner, Names &names) {
    if (inner) eachUnsetRead(*inner, names, visit);
  };
  const auto read = [&](const std::string &name) {
    if (!assigned.contains(name)) visit(name, expr.loc);
  };
  const auto apart = [&](const ExprPtr &inner) {
    Names names = assigned;
    walk(inner, names);
    return names;
  };
  if (const auto *name = std::get_if<EIdent>(&expr.node)) {
    read(name->name);
  } else if (const auto *set = nameAssignment(expr)) {
    walk(set->right, assigned);
    assigned.insert(std::get<EIdent>(set->left->node).name);
  } else if (const auto *test = std::get_if<EIf>(&expr.node)) {
    // A condition that fails may have set none of what it sets.
    const auto otherwise = apart(test->elseBranch);
    walk(test->cond, assigned);
    walk(test->thenBranch, assigned);
    // Without an else the `if` gives nothing where its condition fails.
    if (test->elseBranch)
      std::erase_if(assigned, [&](const std::string &each) {
        return !otherwise.contains(each);
      });
  } else if (const auto *either = std::get_if<EAlternation>(&expr.node)) {
    const auto second = apart(either->second);
    walk(either->first, assigned);
    std::erase_if(assigned, [&](const std::string &each) {
      return !second.contains(each);
    });
  } else if (std::holds_alternative<EWhile>(expr.node) ||
             std::holds_alternative<EUntil>(expr.node) ||
             std::holds_alternative<EEvery>(expr.node) ||
             std::holds_alternative<EDelay>(expr.node)) {
    // Their insides run any number of times, or later.
    Names inside = assigned;
    forEachChild(
        expr, [&](const Expr &child) { eachUnsetRead(child, inside, visit); });
  } else if (const auto *choice = std::get_if<ECase>(&expr.node)) {
    walk(choice->subject, assigned);
    for (const auto &arm : choice->arms) {
      Names names = assigned;
      walk(arm.match, names);
      walk(arm.body, names);
    }
    std::ignore = apart(choice->otherwise);
  } else {
    // The name of a call may be a variable that holds a function.
    if (const auto *call = std::get_if<ECall>(&expr.node)) read(call->name);
    forEachChild(expr, [&](const Expr &child) {
      eachUnsetRead(child, assigned, visit);
    });
  }
}

} // namespace xanadu::vicon

#endif // COMMON_XANADU_VICON_AST_WALK_HPP
