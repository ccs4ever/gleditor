#ifndef COMMON_XANADU_VAGENT_SUBSET_HPP
#define COMMON_XANADU_VAGENT_SUBSET_HPP

#include <vector>

#include "common/xanadu/vagent/ast.hpp"
#include "common/xanadu/vagent/token.hpp"

namespace xanadu::vagent {

/// Every place where @p program, as the parser gives it, uses something outside
/// the bootstrap subset: the part of the language the compiler written in
/// VAgent is itself written in, and the only part the C++ compiler has to keep.
/// The subset is a closed list, so a construct that nobody thought of is
/// refused too:
///
/// - imports of std:goal, std:zigzag and std:opcode, and one agent of defs with
///   a body, without `effect` or contracts;
/// - the types Int, Float, Str, Cell, () and tuples of these;
/// - Int and Str literals, (), names, tuples, blocks, `let` of a name or of a
///   tuple of names, `if`, `match` on Int and Str literals and `_`, and `fail`;
/// - the operators + - == != < <= > >= ++ | & ? and the prefixes - and `not`;
/// - calls of the agent's own defs and of the built-ins subset.cpp lists.
///
/// Names and types are the checker's to check.
[[nodiscard]] std::vector<Diagnostic> outsideSubset(const Program &program);

} // namespace xanadu::vagent

#endif // COMMON_XANADU_VAGENT_SUBSET_HPP
