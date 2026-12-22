/**
 * @file checker_internal.hpp
 * @brief Internal bridge between `checker.cpp` and `checker_epistemic.cpp`.
 */
#ifndef COMMON_XANADU_VAGENT_RUNTIME_CHECKER_INTERNAL_HPP
#define COMMON_XANADU_VAGENT_RUNTIME_CHECKER_INTERNAL_HPP

#include <string>

#include "common/xanadu/vagent/runtime/ast.hpp"
#include "common/xanadu/vagent/runtime/checker.hpp"
#include "common/xanadu/vagent/runtime/token.hpp"

namespace xanadu::vagent::runtime::detail {

struct EpistemicCheckContext {
  virtual ~EpistemicCheckContext() = default;

  virtual void err(CheckErrorCode code, SourceLocation loc,
                   std::string message) = 0;
  [[nodiscard]] virtual const PredicateInfo *
  findPredicate(const std::string &name) const                              = 0;
  virtual void checkTerm(const Term &term)                                  = 0;
  virtual void checkFrom(const ExprPtr &from)                               = 0;
  virtual void bindLogicVarOrFlounder(const std::string &name, const Type &type,
                                      SourceLocation loc)                   = 0;
  virtual void noteEpistemicQuery()                                         = 0;
  [[nodiscard]] virtual bool inReadOnly() const                             = 0;
  virtual void checkForBelievesHeader(const EFor &n)                        = 0;
  virtual void checkRankedBody(const Expr &body, bool bounded, bool ranked) = 0;
};

[[nodiscard]] Type checkBelievesExpr(EpistemicCheckContext &ctx,
                                     const EBelieves &n, const Expr &e);

[[nodiscard]] Type checkForBelievesExpr(EpistemicCheckContext &ctx,
                                        const EFor &n, const Expr &e,
                                        bool bounded);

} // namespace xanadu::vagent::runtime::detail

#endif // COMMON_XANADU_VAGENT_RUNTIME_CHECKER_INTERNAL_HPP
