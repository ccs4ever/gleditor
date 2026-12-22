/**
 * @file tail_position.hpp
 * @brief Tail-position lowering (`ext.tail-call`, OAF-25 step 2,
 *        design/vortex-module-abi-extensions.md §8.8): shared across L0's
 *        dispatch, L1's `if`, L2's `let` and application, and L3's `case`, so
 *        it lives in a header of its own rather than lower_cards.hpp (L0's,
 *        not edited again).
 */
#ifndef COMMON_XANADU_VLACE_TAIL_POSITION_HPP
#define COMMON_XANADU_VLACE_TAIL_POSITION_HPP

#include "common/xanadu/vlace/lower_cards.hpp"

namespace xanadu::vlace::lower {

/// Lower @p e in tail position: a function body, the arms of a tail `if` and
/// `case`, and the body of a `let` (design §8.8). When @p e is an application
/// that can replace the active frame, this emits a TailApplyClosure ending
/// the current control-flow path and returns std::nullopt: the path has
/// ended, and nothing may be emitted after it on `d.spin` (LowerContext's
/// abandonTail). Otherwise this behaves exactly like lowerExpr followed by
/// toWhnf, wrapped in an Operand.
[[nodiscard]] Lowered<std::optional<Operand>> lowerExprTail(LowerContext &ctx,
                                                            const ExprNode &e);

/// The per-card tail variants lowerExprTail dispatches to. Each behaves like
/// its non-tail counterpart (lowerIf, lowerCase, lowerLet, lowerApp,
/// lowerDollar) except that its own tail position is lowered by
/// lowerExprTail instead of lowerExpr, and it reports std::nullopt rather
/// than an Operand when that tail position ended the frame.
[[nodiscard]] Lowered<std::optional<Operand>>
lowerIfTail(LowerContext &ctx, const EIf &e, SourceLocation loc);
[[nodiscard]] Lowered<std::optional<Operand>>
lowerCaseTail(LowerContext &ctx, const ECase &e, SourceLocation loc);
[[nodiscard]] Lowered<std::optional<Operand>>
lowerLetTail(LowerContext &ctx, const ELet &e, SourceLocation loc);
/// `f x`, in tail position; a saturated constructor application still builds
/// a term (never a tail call: constructing a value is not a call).
[[nodiscard]] Lowered<std::optional<Operand>>
lowerAppTail(LowerContext &ctx, const EApp &e, SourceLocation loc);
/// `f $ x`, in tail position; the same lowering as lowerAppTail.
[[nodiscard]] Lowered<std::optional<Operand>>
lowerDollarTail(LowerContext &ctx, const EBinOp &e, SourceLocation loc);

} // namespace xanadu::vlace::lower

#endif // COMMON_XANADU_VLACE_TAIL_POSITION_HPP
