/**
 * @file logic_solve.cpp
 * @brief VortexStdLib's logic entry points (solve, solveOnce, solveQuery).
 *
 * Every entry compiles the goals to a Vortex graph and runs it on the stdlib's
 * VM through logic::compileAndRunQuery (logic_compile_core.cpp). The callback
 * sees each solution's bindings while they are live; after the call returns
 * the cells minted during the search are gone, as they always were, and only
 * LogicSolution::formatted outlives it.
 */
#include "common/xanadu/vortex/logic_compile.hpp"
#include "common/xanadu/vortex/module_loader.hpp"
#include "common/xanadu/vortex/vortex_stdlib.hpp"

namespace zigzag::vortex {

std::vector<CellRef> VortexStdLib::stdlibPredicates() const {
  const std::optional<CellRef> seeded[] = {
      predEqual_,          predUnify_,          predMember_,
      predAppend_,         predLength_,         predEval_,
      predVortexFunction_, predVortexModule_,   predVortexInstruction_,
      predVortexContract_, predVortexParam_,    predSetting_,
      predSettingShape_,   predSettingDefault_, predCellValue_,
      predCellLink_,       predTransclude_,     predXanalink_,
      predCellSpan_,       predBridgeEdge_};
  std::vector<CellRef> cells;
  for (const auto &cell : seeded) {
    if (cell && core_.arena().contains(*cell)) cells.push_back(*cell);
  }
  return cells;
}

logic::CompileContext
VortexStdLib::makeLogicContext(std::span<const CellRef> customPredicates) {
  auto context = logic::makeCompileContext(core_, vm_, *this, customPredicates,
                                           logicMaxCycles_);
  // Prolog's library, once a compiler of this core has published it. A module's
  // query reads it from the module's own dependencies instead.
  if (const auto library = abi::findModuleByPath(core_, "std:prolog"))
    context.addLibraryModule(*library);
  return context;
}

bool VortexStdLib::solveOnce(CellRef goal,
                             std::span<const CellRef> customPredicates) {
  return solveOnce(std::span<const CellRef>{&goal, 1}, customPredicates);
}

bool VortexStdLib::solveOnce(std::span<const CellRef> goals,
                             std::span<const CellRef> customPredicates) {
  bool found = false;
  solve(
      goals,
      [&](const LogicSolution &) {
        found = true;
        return false;
      },
      customPredicates, 1);
  return found;
}

std::vector<LogicSolution>
VortexStdLib::solveQuery(CellRef goal,
                         std::span<const CellRef> customPredicates,
                         std::size_t maxSolutions) {
  return solveQuery(std::span<const CellRef>{&goal, 1}, customPredicates,
                    maxSolutions);
}

std::vector<LogicSolution>
VortexStdLib::solveQuery(std::span<const CellRef> goals,
                         std::span<const CellRef> customPredicates,
                         std::size_t maxSolutions) {
  std::vector<LogicSolution> solutions;
  solve(
      goals,
      [&](const LogicSolution &sol) {
        solutions.push_back(sol);
        return true;
      },
      customPredicates, maxSolutions);
  return solutions;
}

bool VortexStdLib::solve(CellRef goal,
                         std::function<bool(const LogicSolution &)> onSolution,
                         std::span<const CellRef> customPredicates,
                         std::size_t maxSolutions) {
  return solve(std::span<const CellRef>{&goal, 1}, std::move(onSolution),
               customPredicates, maxSolutions);
}

bool VortexStdLib::solve(std::span<const CellRef> goals,
                         std::function<bool(const LogicSolution &)> onSolution,
                         std::span<const CellRef> customPredicates,
                         std::size_t maxSolutions) {
  auto context = makeLogicContext(customPredicates);
  return logic::compileAndRunQuery(context, goals, onSolution, maxSolutions);
}

} // namespace zigzag::vortex
