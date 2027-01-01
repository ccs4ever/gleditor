/**
 * @file strictness.hpp
 * @brief Finds the arguments that a call is sure to read, so that they are
 *        worked out before it (§6.7).
 *
 * A tail call reuses its frame, but an argument that waits for the last one
 * (`loop (n - 1) (acc + n)`) grows a chain as long as the loop, and reading the
 * end of it takes a frame for each link. Where the function reads the argument
 * on every way through it, working it out at the call gives the same answer.
 */
#ifndef COMMON_XANADU_VLACE_STRICTNESS_HPP
#define COMMON_XANADU_VLACE_STRICTNESS_HPP

#include "common/xanadu/vlace/ast.hpp"

namespace xanadu::vlace {

/// Sets ExprNode::needed on the arguments in @p program of calls of its own
/// functions, each called by its name with all it takes, that the function is
/// sure to read. Nothing else changes, and a program too big or too deep to
/// look through keeps every argument waiting.
void markNeededArguments(Program &program);
void markNeededArguments(const Expr &expression);

} // namespace xanadu::vlace

#endif // COMMON_XANADU_VLACE_STRICTNESS_HPP
