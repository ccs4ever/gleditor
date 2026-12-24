/**
 * @file logic_dispatch.cpp
 * @brief Card P0 (final): the goal dispatch and the logic compile context.
 *
 * Nothing here is filled in by a later card. It only decides who owns a goal.
 */
#include <functional>
#include <string>

#include "common/xanadu/vortex/logic_compile.hpp"

namespace zigzag::vortex::logic {

void refuseUnlowered(std::string_view ownerCard, std::string_view what) {
  std::string message(kLogicUnavailable);
  message += " (";
  message += ownerCard;
  message += ": ";
  message += what;
  message += ")";
  throw LogicRefusal(message);
}

CompileContext makeCompileContext(VortexCore &core, VortexVM &vm,
                                  VortexStdLib &stdlib,
                                  std::span<const CellRef> customPredicates,
                                  std::size_t maxCycles) {
  CompileContext ctx{core, vm, stdlib};
  ctx.store               = stdlib.boundStore();
  ctx.maxCycles           = maxCycles;
  ctx.candidatePredicates = stdlib.stdlibPredicates();
  ctx.candidatePredicates.insert(ctx.candidatePredicates.end(),
                                 customPredicates.begin(),
                                 customPredicates.end());
  ctx.lazy = core.thunkDimension().has_value();
  registerStdlibRelations(ctx.relations, stdlib);
  registerArenaRelations(ctx.relations, stdlib);
  return ctx;
}

void emitGoal(CompileContext &ctx, FrameScope &scope, Chain &chain,
              CellRef goal) {
  const auto functor = ctx.stdlib.functorOf(goal);
  if (!functor) {
    emitNonTermGoal(ctx, scope, chain, goal);
    return;
  }
  const PredicateKey key{*functor, ctx.stdlib.argumentsOf(goal).size()};

  if (hasUserClauses(ctx, key)) {
    emitUserCall(ctx, scope, chain, key, goal);
  } else if (isLazyGoal(key)) {
    emitLazyGoal(ctx, scope, chain, key, goal);
  } else if (ctx.foreign.contains(key)) {
    emitForeignGoal(ctx, scope, chain, key, goal);
  } else if (isControlBuiltin(key)) {
    emitControlBuiltin(ctx, scope, chain, key, goal);
  } else if (ctx.relations.find(key) != nullptr) {
    emitRelationGoal(ctx, scope, chain, key, goal);
  } else {
    emitUnknownPredicate(ctx, scope, chain, key);
  }
}

} // namespace zigzag::vortex::logic
