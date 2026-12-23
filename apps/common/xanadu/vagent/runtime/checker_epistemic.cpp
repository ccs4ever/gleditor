/**
 * @file checker_epistemic.cpp
 * @brief P19.4 static checks for epistemic queries (`believes [Modifier] ...
 *        [with uncertainty: ?v]` and `for believes [Modifier] ...`).
 */
#include "common/xanadu/vagent/runtime/checker_internal.hpp"

#include <format>

namespace xanadu::vagent::runtime::detail {

namespace {

ArbitrationStrategy toStrategy(QueryModifier mod) noexcept {
  switch (mod) {
  case QueryModifier::Truest:
    return ArbitrationStrategy::Truest;
  case QueryModifier::Ranked:
    return ArbitrationStrategy::Ranked;
  case QueryModifier::Consensus:
    return ArbitrationStrategy::Consensus;
  }
  return ArbitrationStrategy::Truest;
}

void validateEffectiveStrategy(EpistemicCheckContext &ctx,
                               ArbitrationStrategy eff,
                               const ArbitrationPolicy &policy,
                               SourceLocation loc) {
  if (eff == ArbitrationStrategy::Consensus) {
    if (!policy.continuous) {
      ctx.err(CheckErrorCode::InvalidEpistemicPolicy, loc,
              "`consensus` requires a continuous predicate (a non-key Float "
              "parameter)");
    } else if (!policy.clusterTolerance) {
      ctx.err(CheckErrorCode::MissingClusterTolerance, loc,
              "`consensus` requires `cluster_tolerance`");
    }
    if (policy.allowUntested) {
      ctx.err(CheckErrorCode::InvalidEpistemicPolicy, loc,
              "`consensus` cannot be used when `allow_untested` is true");
    }
  }
}

} // namespace

Type checkBelievesExpr(EpistemicCheckContext &ctx, const EBelieves &n,
                       const Expr &e) {
  ctx.checkTerm(n.term);
  if (n.from) {
    ctx.checkFrom(n.from);
  }
  const PredicateInfo *pred = ctx.findPredicate(n.term.name);
  const bool isArb          = pred != nullptr && pred->policy.has_value();
  if (!isArb) {
    if (n.modifier) {
      ctx.err(CheckErrorCode::InvalidEpistemicPolicy, e.loc,
              std::format("query modifier requires an arbitrated predicate; "
                          "`{}` is not arbitrated",
                          n.term.name));
    }
    if (n.uncertaintyVar) {
      ctx.err(CheckErrorCode::InvalidEpistemicPolicy, e.loc,
              std::format("`with uncertainty` requires an arbitrated "
                          "predicate; `{}` is not arbitrated",
                          n.term.name));
      ctx.bindLogicVarOrFlounder(*n.uncertaintyVar,
                                 Type{Type::Kind::Any, {}, {}}, e.loc);
    }
    return Type{Type::Kind::Unit, {}, {}};
  }

  if (ctx.inReadOnly()) {
    ctx.err(CheckErrorCode::EpistemicInReadOnly, e.loc,
            std::format("arbitrated query on `{}` is not allowed in a "
                        "read-only answer",
                        n.term.name));
  }
  ctx.noteEpistemicQuery();

  const ArbitrationStrategy eff =
      n.modifier ? toStrategy(*n.modifier) : pred->policy->strategy;
  validateEffectiveStrategy(ctx, eff, *pred->policy, e.loc);

  if (n.uncertaintyVar) {
    if (eff != ArbitrationStrategy::Consensus) {
      ctx.err(CheckErrorCode::TypeMismatch, e.loc,
              "`with uncertainty` is valid only on a `consensus` query");
      ctx.bindLogicVarOrFlounder(*n.uncertaintyVar,
                                 Type{Type::Kind::Any, {}, {}}, e.loc);
    } else {
      ctx.bindLogicVarOrFlounder(*n.uncertaintyVar,
                                 Type{Type::Kind::Variance, {}, {}}, e.loc);
    }
  }
  return Type{Type::Kind::Unit, {}, {}};
}

Type checkForBelievesExpr(EpistemicCheckContext &ctx, const EFor &n,
                          const Expr &e, bool bounded) {
  ctx.checkForBelievesHeader(n);
  const PredicateInfo *pred =
      n.believesTerm ? ctx.findPredicate(n.believesTerm->name) : nullptr;
  const bool isArb = pred != nullptr && pred->policy.has_value();
  bool ranked      = false;
  if (!isArb) {
    if (n.believesModifier && n.believesTerm) {
      ctx.err(CheckErrorCode::InvalidEpistemicPolicy, e.loc,
              std::format("query modifier requires an arbitrated predicate; "
                          "`{}` is not arbitrated",
                          n.believesTerm->name));
    }
  } else {
    if (ctx.inReadOnly()) {
      ctx.err(CheckErrorCode::EpistemicInReadOnly, e.loc,
              std::format("arbitrated query on `{}` is not allowed in a "
                          "read-only answer",
                          n.believesTerm->name));
    }
    ctx.noteEpistemicQuery();
    const ArbitrationStrategy eff = n.believesModifier
                                        ? toStrategy(*n.believesModifier)
                                        : pred->policy->strategy;
    validateEffectiveStrategy(ctx, eff, *pred->policy, e.loc);
    ranked = eff == ArbitrationStrategy::Ranked;
  }
  ctx.checkRankedBody(*n.body, bounded, ranked);
  return Type{Type::Kind::Unit, {}, {}};
}

} // namespace xanadu::vagent::runtime::detail
