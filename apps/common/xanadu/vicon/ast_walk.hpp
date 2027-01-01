/**
 * @file ast_walk.hpp
 * @brief The expressions directly inside a Vicon expression.
 */
#ifndef COMMON_XANADU_VICON_AST_WALK_HPP
#define COMMON_XANADU_VICON_AST_WALK_HPP

#include <type_traits>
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

} // namespace xanadu::vicon

#endif // COMMON_XANADU_VICON_AST_WALK_HPP
