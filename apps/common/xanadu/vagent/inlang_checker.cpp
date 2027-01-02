#include "common/xanadu/vagent/inlang_checker.hpp"

#include <algorithm>
#include <array>
#include <string>
#include <string_view>
#include <vector>

#include "common/xanadu/vagent/inlang_stage.hpp"
#include "common/xanadu/vagent/r1_ast.hpp"
#include "common/xanadu/zigzag/dim_vector.hpp"

namespace xanadu::vagent {

namespace {

using zigzag::CellRef;
using zigzag::Posward;
using zigzag::vortex::CellValue;

/// What stays callable in the module's table between runs.
constexpr std::array<std::string_view, 2> kProbes{"r1_probe_host",
                                                  "r1_id_cell"};
constexpr InlangStage kChecker{.module    = "std:compiler:checker",
                               .file      = "checker",
                               .entry     = "check_r1",
                               .kept      = kProbes,
                               .maxCycles = 10'000'000};

} // namespace

InlangCheckResult runInlangChecker(zigzag::ArenaManifold &arena,
                                   zigzag::vortex::VortexCore &core,
                                   zigzag::vortex::VortexVM &vm,
                                   MetaRuntime &meta, zigzag::CellRef r1Root,
                                   std::optional<zigzag::CellRef> params,
                                   bool importStdMeta) {
  InlangCheckResult result;
  if (!arena.contains(r1Root)) {
    result.error = "invalid R1 AST root cell";
    return result;
  }

  const bool hasParams =
      params.has_value() && zigzag::present(*params) && arena.contains(*params);
  const CellRef paramsArg = hasParams ? *params : r1Root;

  // Built as a named vector, not a braced list in the call: GCC 15 at -O3
  // reports the list's string alternatives as maybe used uninitialized.
  std::vector<CellValue> checkArgs;
  checkArgs.reserve(4);
  checkArgs.emplace_back(zigzag::vortex::CellReference{r1Root});
  checkArgs.emplace_back(zigzag::vortex::CellReference{paramsArg});
  checkArgs.emplace_back(static_cast<std::int64_t>(hasParams ? 1 : 0));
  checkArgs.emplace_back(static_cast<std::int64_t>(importStdMeta ? 1 : 0));
  const auto report =
      runInlangStage(arena, core, vm, meta, kChecker, checkArgs);
  if (!report) {
    result.error = report.error();
    return result;
  }
  const auto reportCell = *report;

  const auto &dims = core.dims();
  if (arena.textOf(reportCell) != "ok") {
    const auto errCell = arena.linked(reportCell, dims.name, Posward);
    result.error =
        errCell ? std::string(arena.textOf(*errCell))
                : "type checking or condition-position validation failed";
    result.place = placeOf(arena, core, reportCell);
    return result;
  }

  const auto resCell    = arena.linked(reportCell, dims.name, Posward);
  const auto pureCell   = arena.linked(reportCell, dims.values, Posward);
  const auto closedCell = arena.linked(reportCell, dims.grab, Posward);
  const auto arityCell  = arena.linked(reportCell, dims.step, Posward);

  result.ok = true;
  result.resultType =
      resCell ? std::string(arena.textOf(*resCell)) : std::string("()");
  result.pure = pureCell ? (arena.asInt64(*pureCell).value_or(1) != 0) : true;
  result.closed =
      closedCell ? (arena.asInt64(*closedCell).value_or(1) != 0) : true;
  result.arity = arityCell ? static_cast<std::size_t>(std::max<std::int64_t>(
                                 0, arena.asInt64(*arityCell).value_or(0)))
                           : 0;
  return result;
}

} // namespace xanadu::vagent
