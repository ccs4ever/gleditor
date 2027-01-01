/**
 * @file answer.hpp
 * @brief How the prompt shows an answer: as source text that reads back.
 *
 * LogicSolution::formatted gives every language and the result stores the
 * plain text of a value. At the prompt that leaves the atom `a b`, the string
 * "a b" and the term a(b) hard to tell apart, so an answer there is the
 * equation a program would write.
 */
#ifndef COMMON_XANADU_VPROLOG_ANSWER_HPP
#define COMMON_XANADU_VPROLOG_ANSWER_HPP

#include <cstddef>
#include <string>
#include <vector>

#include "common/xanadu/vprolog/compiler.hpp"

namespace xanadu::vprolog {

struct Answers {
  std::vector<zigzag::vortex::LogicSolution> solutions;
  /// Each solution as `X = 'a b', Y = "c"`; empty for a query with no
  /// variables.
  std::vector<std::string> shown;
};

/// Solves @p query as Compiler::solve() does, and writes each solution while
/// its bindings stand.
[[nodiscard]] Answers answersTo(Compiler &compiler, const CompiledQuery &query,
                                std::size_t maxSolutions);

} // namespace xanadu::vprolog

#endif // COMMON_XANADU_VPROLOG_ANSWER_HPP
