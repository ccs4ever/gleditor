/**
 * @file shape_literals.hpp
 * @brief Calls the routines of a clause's shape and dimension literals.
 *
 * Prolog calls goals, not terms, so a literal in a goal is a variable that
 * goals before it bind: `holds(C, {+d.step: X}, Y)` is
 * `has_value("+d.step", X, S), holds(C, S, Y)`. They stand right before the
 * innermost goal that holds the literal, so `\+`, a branch and findall/3 see
 * the bindings of their own goals; a literal in the head is made first thing
 * in the body, and one in the template of findall/3 once per solution.
 */
#ifndef COMMON_XANADU_VPROLOG_SHAPE_LITERALS_HPP
#define COMMON_XANADU_VPROLOG_SHAPE_LITERALS_HPP

#include <set>
#include <string>
#include <vector>

#include "common/xanadu/vprolog/ast.hpp"

namespace xanadu::vprolog {

/// A clause's head and body with the goals of its literals in place.
struct ExpandedClause {
  Term head;
  std::vector<Term> body;
  /// The routines of std:shape those goals call, by their own names; a goal's
  /// functor is ShapeRoutines::local of one.
  std::set<std::string> routines;
};

/// Throws LogicRefusal where a literal stands for a goal or a clause's head.
[[nodiscard]] ExpandedClause expandLiterals(const Term &head,
                                            const std::vector<Term> &body);

} // namespace xanadu::vprolog

#endif // COMMON_XANADU_VPROLOG_SHAPE_LITERALS_HPP
