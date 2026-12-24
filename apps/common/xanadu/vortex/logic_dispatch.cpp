/**
 * @file logic_dispatch.cpp
 * @brief Card P0 (final): the goal dispatch and the logic compile context.
 *
 * Nothing here is filled in by a later card. It only decides who owns a goal.
 */
#include <functional>
#include <string>

#include "common/xanadu/vortex/logic_compile.hpp"
#include "common/xanadu/vortex/module_descriptor.hpp"
#include "common/xanadu/vortex/module_loader.hpp"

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
  ctx.candidatePredicates.assign(customPredicates.begin(),
                                 customPredicates.end());
  ctx.lazy              = core.thunkDimension().has_value();
  ctx.libraryPredicates = stdlib.stdlibPredicates();
  registerStdlibRelations(ctx.relations, stdlib);
  registerArenaRelations(ctx.relations, stdlib);
  return ctx;
}

void CompileContext::addLibraryModule(const CellRef module) {
  const auto dims = abi::findModuleDimensions(core);
  if (!dims) return;
  const auto info = abi::readModuleInfo(vm, *dims, module);
  if (!info) throw LogicRefusal("the Prolog library: " + info.error().message);
  std::vector<CellRef> found;
  for (const auto &exported : info->exports) {
    if (exported.kind != abi::SymbolKind::PredicateSet) continue;
    const auto symbol = abi::resolveExport(core, *dims, module, exported.key);
    if (!symbol) continue;
    if (const auto entry = abi::exportEntry(core, *symbol))
      found.push_back(*entry);
  }
  libraryPredicates.insert(libraryPredicates.begin(), found.begin(),
                           found.end());
}

void emitGoal(CompileContext &ctx, FrameScope &scope, Chain &chain,
              CellRef goal) {
  if (const auto held = ctx.stdlib.deref(goal);
      held && ctx.stdlib.isVar(*held)) {
    emitCall(ctx, scope, chain, goal, {}, /*partOfGoal=*/true);
    return;
  }
  const auto functor = ctx.stdlib.functorOf(goal);
  if (!functor) {
    emitNonTermGoal(ctx, scope, chain, goal);
    return;
  }
  const PredicateKey key{*functor, ctx.stdlib.argumentsOf(goal).size()};

  // The program's own clauses, then what it imports, then the library.
  const auto origin   = predicateOrigin(ctx, key, scope.library);
  const bool imported = ctx.foreign.contains(key) && !scope.library;
  if (origin && !(imported && origin == PredicateOrigin::Library)) {
    emitUserCall(ctx, scope, chain, key, goal);
  } else if (isLazyGoal(key) && !imported) {
    emitLazyGoal(ctx, scope, chain, key, goal);
  } else if (imported) {
    emitForeignGoal(ctx, scope, chain, key, goal);
  } else if (isControlBuiltin(key)) {
    emitControlBuiltin(ctx, scope, chain, key, goal);
  } else if (isLibraryGoal(key)) {
    emitLibraryGoal(ctx, scope, chain, key, goal);
  } else if (ctx.relations.find(key) != nullptr) {
    emitRelationGoal(ctx, scope, chain, key, goal);
  } else {
    emitUnknownPredicate(ctx, scope, chain, key);
  }
}

} // namespace zigzag::vortex::logic
