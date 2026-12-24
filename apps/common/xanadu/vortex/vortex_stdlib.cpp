/**
 * @file vortex_stdlib.cpp
 * @brief Implementation of Vortex Standard Library in Vortex.
 */
#include "common/xanadu/vortex/vortex_stdlib.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cctype>
#include <cmath>
#include <limits>
#include <numeric>
#include <ranges>
#include <sstream>
#include <stdexcept>
#include <tuple>
#include <unordered_set>

#include <gleditor/logging.hpp>

#include "common/xanadu/store.hpp"
#include "common/xanadu/system_docs.hpp"
#include "common/xanadu/vortex/module_builder.hpp"
#include "common/xanadu/vortex/module_descriptor.hpp"
#include "common/xanadu/vortex/module_loader.hpp"
#include "common/xanadu/vortex/numeric_coercion.hpp"
#include "common/xanadu/vortex/result_text.hpp"
#include "common/xanadu/vortex/vortex_worker_pool.hpp"
#include "common/xanadu/zigzag/cell_views.hpp"
#include "common/xanadu/zigzag/vlog.hpp"

namespace zigzag::vortex {

namespace {

/// Link @p cells into one rank along @p dim and answer its optional head.
/// An empty vector is a valid empty collection, not an allocation failure.
std::optional<CellRef> chainCells(ArenaManifold &arena,
                                  const std::vector<CellRef> &cells,
                                  const DimRef dim) {
  for (const auto [from, to] : cells | std::views::adjacent<2>) {
    zigzag::expectWritten(arena.link(from, dim, DimVector::POS, to));
  }
  return cells.empty() ? std::nullopt : std::optional<CellRef>{cells.front()};
}

} // namespace

VortexStdLib::VortexStdLib(VortexCore &core, VortexVM &vm)
    : core_(core), vm_(vm),
      scanDim_(core.findOrMintDimension(scanDimensionName)) {
  bootstrap();
  bootstrapCells_ = core_.arena().cellCount();
}

CellRef VortexStdLib::mintRoutine(const RoutineKind kind) {
  const CellRef cell = vm_.mintOpcode(OpcodeKind::Nop, routineLabel(kind));
  routineKinds_.emplace(cell, kind);
  return cell;
}

CellRef VortexStdLib::mintAcknowledgement(const std::string_view label) {
  const CellRef cell = vm_.mintOpcode(OpcodeKind::Nop, label);
  routineKinds_.emplace(cell, RoutineKind::Acknowledge);
  return cell;
}

std::vector<std::string> VortexStdLib::namesAfter(const CellRef from,
                                                  const DimRef dim) const {
  return rankAfter(core_.arena(), from, dim) |
         std::views::transform([this](const CellRef cell) {
           return core_.arena().textOf(cell);
         }) |
         std::ranges::to<std::vector>();
}

bool VortexStdLib::mirrorRoutine(const CellRef own, const CellRef mirror) {
  const auto &arena = core_.arena();
  const auto kind =
      core_.findDimension(abi::kModuleDimensionNames[static_cast<std::size_t>(
          abi::ModuleDim::Kind)]);
  // The edges a cell carries, but for the module's own records: they reach
  // an entry by reference, except the exporting symbol's +d.values link,
  // which only a published copy has.
  const auto edgesOf = [&](const CellRef cell) {
    std::vector<std::tuple<DimRef, bool, CellRef>> out;
    for (const auto &edge : arena.dimensionsOf(cell)) {
      const auto name = arena.textOf(edge.dim);
      if (name == "d.dims" || name == "d.stdlib" || name == "d.symbols")
        continue;
      if (edge.pos != noCell) out.emplace_back(edge.dim, true, edge.pos);
      if (edge.neg != noCell &&
          !(edge.dim == core_.dims().values && kind &&
            arena.linked(edge.neg, *kind, DimVector::POS)))
        out.emplace_back(edge.dim, false, edge.neg);
    }
    std::ranges::sort(out, [](const auto &a, const auto &b) {
      return std::tie(std::get<0>(a), std::get<1>(a)) <
             std::tie(std::get<0>(b), std::get<1>(b));
    });
    return out;
  };
  // One lockstep walk over both copies, shared by every routine of the
  // bootstrap, so each cell is paired once. It follows an edge only where
  // both copies have it: a rank the library shares with later writers
  // (d.vars) runs on past its last library cell in the base alone.
  std::vector<std::pair<CellRef, CellRef>> stack{{own, mirror}};
  while (!stack.empty()) {
    const auto [a, b] = stack.back();
    stack.pop_back();
    if (const auto seen = mirrored_.find(a); seen != mirrored_.end()) {
      if (seen->second != b) return false;
      continue;
    }
    mirrored_.emplace(a, b);
    // A cell both copies share (a dimension, a base cell) ends the walk.
    if (a == b) continue;
    if (mirrored_.size() > moduleMaxClosureCells_) return false;
    const auto ea = edgesOf(a);
    const auto eb = edgesOf(b);
    for (std::size_t i = 0, k = 0; i < ea.size() && k < eb.size();) {
      const auto ka = std::tie(std::get<0>(ea[i]), std::get<1>(ea[i]));
      const auto kb = std::tie(std::get<0>(eb[k]), std::get<1>(eb[k]));
      if (ka < kb) {
        ++i;
      } else if (kb < ka) {
        ++k;
      } else {
        stack.emplace_back(std::get<2>(ea[i++]), std::get<2>(eb[k++]));
      }
    }
    const auto ta = arena.handleTarget(a);
    const auto tb = arena.handleTarget(b);
    if (ta.has_value() != tb.has_value()) return false;
    if (ta) stack.emplace_back(*ta, *tb);
  }
  if (const auto native = routineKinds_.find(own);
      native != routineKinds_.end())
    routineKinds_.emplace(mirror, native->second);
  if (const auto wing = routineBindings_.find(own);
      wing != routineBindings_.end()) {
    RoutineBinding mapped;
    for (const CellRef in : wing->second.inputParams) {
      const auto to = mirrored_.find(in);
      if (to == mirrored_.end()) return false;
      mapped.inputParams.push_back(to->second);
    }
    for (const CellRef out : wing->second.outputParams) {
      const auto to = mirrored_.find(out);
      if (to == mirrored_.end()) return false;
      mapped.outputParams.push_back(to->second);
    }
    routineBindings_.emplace(mirror, std::move(mapped));
  }
  return true;
}

void VortexStdLib::exportFrame(abi::ModuleInstaller &mod,
                               const std::string_view name,
                               const CellRef descriptor) {
  if (auto added = mod.addFrameExport(std::string{name}, descriptor); !added)
    throw std::logic_error("installing " + mod.path() + ": " +
                           added.error().message);
}

void VortexStdLib::exportTo(abi::ModuleInstaller &mod,
                            const std::string_view name, const CellRef entry) {
  if (auto added = mod.addExport(std::string{name}, entry); !added)
    throw std::logic_error("installing " + mod.path() + ": " +
                           added.error().message);
}

namespace {

// The installer generation of the core modules, in rank order. One table:
// bootstrap installs them and its idempotence check looks for them by path
// and id. The UI, bridge and application catalogs are their hosts'
// (common/ui/vortex_stdlib_ui, xuzz/xuzz_stdlib).
constexpr std::array<InstallerModuleRow, 15> kInstallerModules{{
    {"std:contract",
     "e9b987bee0722a82bbbe67d5c83d4373e08e90d5a1865d7ad8620944bf9fe874"},
    {"std:pipeline",
     "8cc94ec8e3bd7253b993b7d85e512837c7a6fa1f509387489ed385c8c6504189"},
    {"std:memoize",
     "423f86d7405e1e9ed26a9522f6f3be36090baf71a8df4e338d8e3fa97efc9957"},
    {"std:functional",
     "d57fe493331bc737d53ce452181dc6cfacd6af676b798fb7c1561bb8779147b5"},
    {"std:math",
     "d3a24e2f71264925b222f4e2f0b74770067746f2a312a92799e1eafb7aab353a"},
    {"std:string",
     "07d9c61ebb80485938ec10beaab5e380118d91e0a77eed69e3c11dd45f94d542"},
    {"std:logic",
     "f9d6c1a001de8492fd83759b23fcac8ac1ef241fa05536c954360aa076ec6499"},
    // std:goal weaves in after std:logic because its generators call
    // std:logic's #Choice/#Fail plumbing (vicon spec section 7.1).
    {"std:goal",
     "3a4b46909a0a1540250ff0bc5edaca01aa9b315b311ba666d83d4266d19fdecd"},
    {"sys:array",
     "dcb315ab08692afe4ef6bee34e4471a48d2b5115a09dcb8dd57c46a56f9fd122"},
    {"std:list",
     "f060edc0c82663eb969c735e5515c96e057f6e88a427eea17725cb016135b306"},
    {"std:vql",
     "931faa1fb16c9f8909817159c10939557d9a8bb67200e1d00bdf194b1ed2fbbb"},
    {"std:zigzag",
     "5c4d5cfab9f7b5c1ab6833ba1bfad58751559ae5c0d68b8a34787bd28b0a3984"},
    {"std:gc",
     "7aa624fef1cb1ade0933f06177a780562220805049bee9563cd6ab0ef22b56ee"},
    {"std:nav",
     "7f3a7797d30f51c03be5fad054e7453d814c56c35d28c73c43f37bbb5d5eb04a"},
    {"std:shape",
     "d64b40cbdcc6f24e06842949b1a903e54e55748f46085b25784d46845ea42613"},
}};

} // namespace

std::span<const InstallerModuleRow> VortexStdLib::installerCatalog() {
  return kInstallerModules;
}

void VortexStdLib::bootstrap() {
  const auto dims = abi::ensureModuleDimensions(core_);
  if (!dims)
    throw std::logic_error("installing the core modules: " +
                           dims.error().message);
  std::vector<abi::ModuleInstaller> installers;
  installers.reserve(kInstallerModules.size());
  for (const auto &row : kInstallerModules) {
    const auto id = abi::ModuleId::fromHex(row.id);
    if (!id)
      throw std::logic_error("installer id of " + std::string{row.path} +
                             " is not 64 hex characters");
    installers.push_back(
        abi::ModuleInstaller::create(*this, *dims, std::string{row.path},
                                     std::string{kInstallerVersion}, *id));
  }
  // A second call is a no-op (module ABI PR-11): every module is already on
  // this core's rank under its path and id. The routine tables are this
  // object's, so only modules it built itself count.
  if (bootstrapped_ &&
      std::ranges::all_of(installers, [](const abi::ModuleInstaller &mod) {
        return mod.installed().has_value();
      }))
    return;
  bootstrapped_     = true;
  const auto module = [&](const std::string_view path) -> auto & {
    return *std::ranges::find(installers, path, &abi::ModuleInstaller::path);
  };

  buildMathModule(module("std:math"));
  buildStringModule(module("std:string"));
  buildContractModule(module("std:contract"));
  buildPipelineModule(module("std:pipeline"));
  buildContractFunctions(module("std:contract"));
  buildPipelineFunctions(module("std:pipeline"));
  buildMemoizeModule(module("std:memoize"));
  buildFunctionalModule(module("std:functional"));
  buildLogicModule(module("std:logic"));
  buildTermOrder(module("std:logic"));
  buildGoalModule(module("std:goal"));
  buildArrayModule(module("sys:array"));
  buildListModule(module("std:list"));
  buildOrderRoutines(module("std:list"));
  buildQueryModule(module("std:vql"));
  buildZigzagModule(module("std:zigzag"));
  buildGCModule(module("std:gc"));
  buildNavModule(module("std:nav"));
  buildShapeModule(module("std:shape"));
  // Each module is written after its code and published in table order, so
  // the rank order is the table's. A base that already holds a module's
  // generation (a lineage whose image promote reached the rank) keeps it:
  // one id is one module (§6.7), and this library's routines are still its
  // own cells.
  for (auto &installer : installers) {
    if (const auto existing = installer.installed()) {
      noteInstallerModule(*existing);
      // Its routines are the base's cells, which this library did not
      // mint: register them as this library's, or a call through the base
      // module finds no routine at its entry.
      if (auto adopted = installer.adopt(*existing); !adopted)
        throw std::logic_error("installing " + installer.path() + ": " +
                               adopted.error().message);
      continue;
    }
    if (auto done = installer.install(); !done)
      throw std::logic_error("installing " + installer.path() + ": " +
                             done.error().message);
  }
  mirrored_.clear();
}

void VortexStdLib::buildMathModule(abi::ModuleInstaller &mod) {
  // abs: #MATH_ABS in out (postcondition: out >= 0)
  {
    CellRef in  = core_.arena().makeCell();
    CellRef out = core_.arena().makeCell();
    CellRef op  = vm_.mintOpcode(OpcodeKind::Abs, "#MATH_ABS");
    core_.bindInput(op, in);
    core_.bindOutput(op, out);

    CellRef zero = core_.arena().makeScalarCell(static_cast<std::int64_t>(0));
    CellRef reqNonNeg =
        vm_.mintOpcode(OpcodeKind::Gte, "#REQUIRE_NON_NEGATIVE");
    core_.bindInput(reqNonNeg, out);
    core_.bindInput(reqNonNeg, zero);
    core_.attachPostcondition(op, reqNonNeg);

    routineBindings_[op] = {.inputParams = {in}, .outputParams = {out}};
    exportTo(mod, "abs", op);
  }

  // min: #MATH_MIN in0 in1 out
  {
    CellRef in0 = core_.arena().makeCell();
    CellRef in1 = core_.arena().makeCell();
    CellRef out = core_.arena().makeCell();
    CellRef op  = vm_.mintOpcode(OpcodeKind::Min, "#MATH_MIN");
    core_.bindInput(op, in0);
    core_.bindInput(op, in1);
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams = {in0, in1}, .outputParams = {out}};
    exportTo(mod, "min", op);
  }

  // max: #MATH_MAX in0 in1 out
  {
    CellRef in0 = core_.arena().makeCell();
    CellRef in1 = core_.arena().makeCell();
    CellRef out = core_.arena().makeCell();
    CellRef op  = vm_.mintOpcode(OpcodeKind::Max, "#MATH_MAX");
    core_.bindInput(op, in0);
    core_.bindInput(op, in1);
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams = {in0, in1}, .outputParams = {out}};
    exportTo(mod, "max", op);
  }

  // clamp: #CLAMP_MAX in lo -> temp; #CLAMP_MIN temp hi -> out (contract: lo <=
  // hi)
  {
    CellRef in   = core_.arena().makeCell();
    CellRef lo   = core_.arena().makeCell();
    CellRef hi   = core_.arena().makeCell();
    CellRef temp = core_.arena().makeCell();
    CellRef out  = core_.arena().makeCell();

    CellRef opMax = vm_.mintOpcode(OpcodeKind::Max, "#CLAMP_MAX");
    core_.bindInput(opMax, in);
    core_.bindInput(opMax, lo);
    core_.bindOutput(opMax, temp);

    CellRef reqRange = vm_.mintOpcode(OpcodeKind::Lte, "#REQUIRE_RANGE_VALID");
    core_.bindInput(reqRange, lo);
    core_.bindInput(reqRange, hi);
    core_.attachPrecondition(opMax, reqRange);

    CellRef opMin = vm_.mintOpcode(OpcodeKind::Min, "#CLAMP_MIN");
    core_.bindInput(opMin, temp);
    core_.bindInput(opMin, hi);
    core_.bindOutput(opMin, out);

    zigzag::expectWritten(
        core_.arena().link(opMax, core_.dims().spin, false, opMin));

    routineBindings_[opMax] = {.inputParams  = {in, lo, hi},
                               .outputParams = {out}};
    exportTo(mod, "clamp", opMax);
  }

  // add: #MATH_ADD in0 in1 out
  {
    CellRef in0 = core_.arena().makeCell();
    CellRef in1 = core_.arena().makeCell();
    CellRef out = core_.arena().makeCell();
    CellRef op  = vm_.mintOpcode(OpcodeKind::Add, "#MATH_ADD");
    core_.bindInput(op, in0);
    core_.bindInput(op, in1);
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams = {in0, in1}, .outputParams = {out}};
    exportTo(mod, "add", op);
  }

  // sub: #MATH_SUB in0 in1 out
  {
    CellRef in0 = core_.arena().makeCell();
    CellRef in1 = core_.arena().makeCell();
    CellRef out = core_.arena().makeCell();
    CellRef op  = vm_.mintOpcode(OpcodeKind::Sub, "#MATH_SUB");
    core_.bindInput(op, in0);
    core_.bindInput(op, in1);
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams = {in0, in1}, .outputParams = {out}};
    exportTo(mod, "sub", op);
  }

  // mul: #MATH_MUL in0 in1 out
  {
    CellRef in0 = core_.arena().makeCell();
    CellRef in1 = core_.arena().makeCell();
    CellRef out = core_.arena().makeCell();
    CellRef op  = vm_.mintOpcode(OpcodeKind::Mul, "#MATH_MUL");
    core_.bindInput(op, in0);
    core_.bindInput(op, in1);
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams = {in0, in1}, .outputParams = {out}};
    exportTo(mod, "mul", op);
  }

  // div: #MATH_DIV in0 in1 out (precondition: in1 != 0)
  {
    CellRef in0 = core_.arena().makeCell();
    CellRef in1 = core_.arena().makeCell();
    CellRef out = core_.arena().makeCell();
    CellRef op  = vm_.mintOpcode(OpcodeKind::Div, "#MATH_DIV");
    core_.bindInput(op, in0);
    core_.bindInput(op, in1);
    core_.bindOutput(op, out);

    CellRef zero = core_.arena().makeScalarCell(static_cast<std::int64_t>(0));
    CellRef reqDiff = vm_.mintOpcode(OpcodeKind::Neq, "#REQUIRE_NON_ZERO");
    core_.bindInput(reqDiff, in1);
    core_.bindInput(reqDiff, zero);
    core_.attachPrecondition(op, reqDiff);

    routineBindings_[op] = {.inputParams = {in0, in1}, .outputParams = {out}};
    exportTo(mod, "div", op);
  }

  // mod: #MATH_MOD in0 in1 out (precondition: in1 != 0)
  {
    CellRef in0 = core_.arena().makeCell();
    CellRef in1 = core_.arena().makeCell();
    CellRef out = core_.arena().makeCell();
    CellRef op  = vm_.mintOpcode(OpcodeKind::Mod, "#MATH_MOD");
    core_.bindInput(op, in0);
    core_.bindInput(op, in1);
    core_.bindOutput(op, out);

    CellRef zero = core_.arena().makeScalarCell(static_cast<std::int64_t>(0));
    CellRef reqDiff = vm_.mintOpcode(OpcodeKind::Neq, "#REQUIRE_NON_ZERO");
    core_.bindInput(reqDiff, in1);
    core_.bindInput(reqDiff, zero);
    core_.attachPrecondition(op, reqDiff);

    routineBindings_[op] = {.inputParams = {in0, in1}, .outputParams = {out}};
    exportTo(mod, "mod", op);
  }

  // neg: #MATH_NEG in out
  {
    CellRef in  = core_.arena().makeCell();
    CellRef out = core_.arena().makeCell();
    CellRef op  = vm_.mintOpcode(OpcodeKind::Neg, "#MATH_NEG");
    core_.bindInput(op, in);
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams = {in}, .outputParams = {out}};
    exportTo(mod, "neg", op);
  }
}

void VortexStdLib::buildStringModule(abi::ModuleInstaller &mod) {
  // to_lower: #STR_TO_LOWER in out
  {
    CellRef in  = core_.arena().makeCell();
    CellRef out = core_.arena().makeCell();
    CellRef op  = vm_.mintOpcode(OpcodeKind::ToLower, "#STR_TO_LOWER");
    core_.bindInput(op, in);
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams = {in}, .outputParams = {out}};
    exportTo(mod, "to_lower", op);
  }

  // to_upper: #STR_TO_UPPER in out
  {
    CellRef in  = core_.arena().makeCell();
    CellRef out = core_.arena().makeCell();
    CellRef op  = vm_.mintOpcode(OpcodeKind::ToUpper, "#STR_TO_UPPER");
    core_.bindInput(op, in);
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams = {in}, .outputParams = {out}};
    exportTo(mod, "to_upper", op);
  }

  // trim: #STR_TRIM in out
  {
    CellRef in  = core_.arena().makeCell();
    CellRef out = core_.arena().makeCell();
    CellRef op  = vm_.mintOpcode(OpcodeKind::Trim, "#STR_TRIM");
    core_.bindInput(op, in);
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams = {in}, .outputParams = {out}};
    exportTo(mod, "trim", op);
  }

  // clean: #STR_TRIM in -> temp; #STR_TO_LOWER temp -> out
  {
    CellRef in   = core_.arena().makeCell();
    CellRef temp = core_.arena().makeCell();
    CellRef out  = core_.arena().makeCell();

    CellRef opTrim = vm_.mintOpcode(OpcodeKind::Trim, "#STR_TRIM");
    core_.bindInput(opTrim, in);
    core_.bindOutput(opTrim, temp);

    CellRef opLower = vm_.mintOpcode(OpcodeKind::ToLower, "#STR_TO_LOWER");
    core_.bindInput(opLower, temp);
    core_.bindOutput(opLower, out);

    zigzag::expectWritten(
        core_.arena().link(opTrim, core_.dims().spin, false, opLower));

    routineBindings_[opTrim] = {.inputParams = {in}, .outputParams = {out}};
    exportTo(mod, "clean", opTrim);
  }
}

void VortexStdLib::buildContractModule(abi::ModuleInstaller &mod) {
  // Export templates as named symbols for lookup
  CellRef dummyIn = core_.arena().makeCell();
  exportTo(mod, "require_positive", createRequirePositive(dummyIn));
  exportTo(mod, "require_non_negative", createRequireNonNegative(dummyIn));
  exportTo(mod, "require_non_empty", createRequireNonEmpty(dummyIn));
}

void VortexStdLib::buildPipelineModule(abi::ModuleInstaller &mod) {
  exportTo(mod, "trim", createTrimPipeline());
  exportTo(mod, "to_lower", createToLowerPipeline());
  exportTo(mod, "to_upper", createToUpperPipeline());
}

std::vector<std::string> VortexStdLib::modules() const {
  return namesAfter(core_.home(), core_.dims().stdlib);
}

std::vector<std::string>
VortexStdLib::symbolsInModule(std::string_view modulePath) const {
  return abi::findModuleByPath(core_, modulePath)
      .transform([this](const CellRef mod) {
        return namesAfter(mod, core_.dims().symbols);
      })
      .value_or(std::vector<std::string>{});
}

std::expected<std::vector<CellValue>, HostRoutineRefusal>
VortexStdLib::runHostRoutine(const CellRef entry) {
  // A service a step called (a contract executor, say) would otherwise run
  // a routine inside that step.
  if (vm_.executing())
    throw ReentrancyRefused(
        "host routines cannot run while the VM is executing a step");
  if (vm_.hasActiveGuards())
    throw std::invalid_argument(
        "host routines cannot run while runtime contract guards are active");
  if (vm_.hasActiveFrames())
    throw std::invalid_argument(
        "host routines cannot run during activation-frame execution");
  const auto routine = routineOf(entry);
  if (!routine) return std::unexpected(HostRoutineRefusal::NotAHostRoutine);
  // A run in place writes cells the installer ids hash.
  noteRanInPlace();
  auto results = dispatchRoutine(*routine);
  if (results.empty()) return std::unexpected(HostRoutineRefusal::NoResult);
  return results;
}

std::vector<CellValue>
VortexStdLib::dispatchRoutine(const RoutineKind routine) {
  switch (routine) {
  case RoutineKind::Acknowledge:
    return {static_cast<std::int64_t>(1)};
  case RoutineKind::GcSweep:
    return {static_cast<std::int64_t>(gcSweep())};
  }
  return {};
}

// -- Module 2: std:contract ---------------------------------------------------
CellRef VortexStdLib::createRequirePositive(CellRef inParam) {
  CellRef zero = core_.arena().makeScalarCell(static_cast<std::int64_t>(0));
  CellRef req  = vm_.mintOpcode(OpcodeKind::Gt, "#REQUIRE_POSITIVE");
  core_.bindInput(req, inParam);
  core_.bindInput(req, zero);
  return req;
}

CellRef VortexStdLib::createRequireNonNegative(CellRef inParam) {
  CellRef zero = core_.arena().makeScalarCell(static_cast<std::int64_t>(0));
  CellRef req  = vm_.mintOpcode(OpcodeKind::Gte, "#REQUIRE_NON_NEGATIVE");
  core_.bindInput(req, inParam);
  core_.bindInput(req, zero);
  return req;
}

CellRef VortexStdLib::createRequireNonEmpty(CellRef inParam) {
  CellRef emptyStr = core_.arena().makeCell("");
  CellRef req      = vm_.mintOpcode(OpcodeKind::Neq, "#REQUIRE_NON_EMPTY");
  core_.bindInput(req, inParam);
  core_.bindInput(req, emptyStr);
  return req;
}

// -- Module 3: std:pipeline ---------------------------------------------------
CellRef VortexStdLib::createTrimPipeline() {
  return vm_.mintOpcode(OpcodeKind::Trim, "#PIPE_TRIM");
}

CellRef VortexStdLib::createToLowerPipeline() {
  return vm_.mintOpcode(OpcodeKind::ToLower, "#PIPE_TO_LOWER");
}

CellRef VortexStdLib::createToUpperPipeline() {
  return vm_.mintOpcode(OpcodeKind::ToUpper, "#PIPE_TO_UPPER");
}

void VortexStdLib::buildLogicModule(abi::ModuleInstaller &mod) {
  // unify: #UNIFY in0 in1 out
  {
    CellRef in0 = core_.arena().makeCell();
    CellRef in1 = core_.arena().makeCell();
    CellRef out = core_.arena().makeCell();
    CellRef op  = vm_.mintOpcode(OpcodeKind::Unify, "#LOGIC_UNIFY");
    core_.bindInput(op, in0);
    core_.bindInput(op, in1);
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams = {in0, in1}, .outputParams = {out}};
    exportTo(mod, "unify", op);
  }

  // var: #MAKE_VAR out
  {
    CellRef out = core_.arena().makeCell();
    CellRef op  = vm_.mintOpcode(OpcodeKind::MakeVar, "#LOGIC_MAKE_VAR");
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams = {}, .outputParams = {out}};
    exportTo(mod, "var", op);
  }

  // is_var: #IS_VAR in out
  {
    CellRef in  = core_.arena().makeCell();
    CellRef out = core_.arena().makeCell();
    CellRef op  = vm_.mintOpcode(OpcodeKind::IsVar, "#LOGIC_IS_VAR");
    core_.bindInput(op, in);
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams = {in}, .outputParams = {out}};
    exportTo(mod, "is_var", op);
  }

  // term: #MAKE_TERM in out
  {
    CellRef in  = core_.arena().makeCell();
    CellRef out = core_.arena().makeCell();
    CellRef op  = vm_.mintOpcode(OpcodeKind::MakeTerm, "#LOGIC_MAKE_TERM");
    core_.bindInput(op, in);
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams = {in}, .outputParams = {out}};
    exportTo(mod, "term", op);
  }

  // deref: #DEREF in out
  {
    CellRef in  = core_.arena().makeCell();
    CellRef out = core_.arena().makeCell();
    CellRef op  = vm_.mintOpcode(OpcodeKind::Deref, "#LOGIC_DEREF");
    core_.bindInput(op, in);
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams = {in}, .outputParams = {out}};
    exportTo(mod, "deref", op);
  }

  // choice: #CHOICE in out
  {
    CellRef in  = core_.arena().makeCell();
    CellRef out = core_.arena().makeCell();
    CellRef op  = vm_.mintOpcode(OpcodeKind::Choice, "#LOGIC_CHOICE");
    core_.bindInput(op, in);
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams = {in}, .outputParams = {out}};
    exportTo(mod, "choice", op);
  }

  // fail: #FAIL
  {
    CellRef op           = vm_.mintOpcode(OpcodeKind::Fail, "#LOGIC_FAIL");
    routineBindings_[op] = {.inputParams = {}, .outputParams = {}};
    exportTo(mod, "fail", op);
  }

  // cut: #CUT barrier. Cut produces nothing, so the routine has no output.
  {
    CellRef in = core_.arena().makeCell();
    CellRef op = vm_.mintOpcode(OpcodeKind::Cut, "#LOGIC_CUT");
    core_.bindInput(op, in);
    routineBindings_[op] = {.inputParams = {in}, .outputParams = {}};
    exportTo(mod, "cut", op);
  }

  // Predicate: equal/2
  // equal(X, X).
  {
    predEqual_   = createPredicate("equal");
    CellRef x    = makeVar();
    CellRef head = makeTerm("equal", {x, x});
    addClause(predEqual_, head);
    exportTo(mod, "equal", predEqual_);
  }

  // Predicate: =/2
  // =(X, X).
  {
    predUnify_   = createPredicate("=");
    CellRef x    = makeVar();
    CellRef head = makeTerm("=", {x, x});
    addClause(predUnify_, head);
    exportTo(mod, "=", predUnify_);
  }

  // Predicate: member/2
  // member(X, [X | _]).
  // member(X, [_ | T]) :- member(X, T).
  {
    predMember_   = createPredicate("member");
    CellRef x1    = makeVar();
    CellRef wild1 = makeVar();
    CellRef head1 = makeTerm("member", {x1, makeCons(x1, wild1)});
    addClause(predMember_, head1);

    CellRef x2    = makeVar();
    CellRef wild2 = makeVar();
    CellRef t2    = makeVar();
    CellRef head2 = makeTerm("member", {x2, makeCons(wild2, t2)});
    CellRef body2 = makeTerm("member", {x2, t2});
    addClause(predMember_, head2, std::span<const CellRef>{&body2, 1});

    exportTo(mod, "member", predMember_);
  }

  // Predicate: append/3
  // append([], L, L).
  // append([H | T], L, [H | R]) :- append(T, L, R).
  {
    predAppend_       = createPredicate("append");
    CellRef emptyList = core_.arena().makeCell("[]");
    CellRef l1        = makeVar();
    CellRef head1     = makeTerm("append", {emptyList, l1, l1});
    addClause(predAppend_, head1);

    CellRef h     = makeVar();
    CellRef t     = makeVar();
    CellRef l2    = makeVar();
    CellRef r     = makeVar();
    CellRef head2 = makeTerm("append", {makeCons(h, t), l2, makeCons(h, r)});
    CellRef body2 = makeTerm("append", {t, l2, r});
    addClause(predAppend_, head2, std::span<const CellRef>{&body2, 1});

    exportTo(mod, "append", predAppend_);
  }

  // Predicate: length/2
  // length([], 0).
  // length([_ | T], N) :- length(T, M), N is M + 1.
  {
    predLength_       = createPredicate("length");
    CellRef emptyList = core_.arena().makeCell("[]");
    CellRef zero  = core_.arena().makeScalarCell(static_cast<std::int64_t>(0));
    CellRef head1 = makeTerm("length", {emptyList, zero});
    addClause(predLength_, head1);

    // length([_ | T], N) :- length(T, M), N is M + 1.
    // Replaces the old host fast path: a proper list counts, an unbound list
    // enumerates (the one behaviour change from the pre-lowering solver).
    CellRef wild   = makeVar();
    CellRef tail   = makeVar();
    CellRef count  = makeVar();
    CellRef parent = makeVar();
    CellRef one    = core_.arena().makeScalarCell(static_cast<std::int64_t>(1));
    CellRef head2  = makeTerm("length", {makeCons(wild, tail), parent});
    const CellRef body2[] = {
        makeTerm("length", {tail, count}),
        makeTerm("is", {parent, makeTerm("+", {count, one})})};
    addClause(predLength_, head2, body2);

    exportTo(mod, "length", predLength_);
  }

  // Predicate: '$eval'/2, the run-time half of `is` and the comparisons.
  // Arithmetic is lowered statically, so a variable bound at run time to a
  // compound (`E = 1+2, X is E`) reaches here instead. The first clause keeps
  // an unbound argument from being bound by a head pattern below; after each
  // operand is evaluated it is a number, so the inner `is` takes its static
  // fast path and cannot recurse. Not exported: it is not user-facing.
  {
    predEval_      = createPredicate("$eval");
    const auto cut = [&] { return core_.arena().makeCell("!"); };

    CellRef unbound             = makeVar();
    CellRef ignored             = makeVar();
    const CellRef unboundBody[] = {
        makeTerm("$var", {unbound}), cut(),
        makeTerm("$raise", {core_.arena().makeCell("instantiation")})};
    addClause(predEval_, makeTerm("$eval", {unbound, ignored}), unboundBody);

    CellRef number             = makeVar();
    CellRef numberOut          = makeVar();
    const CellRef numberBody[] = {makeTerm("$number", {number}), cut(),
                                  makeTerm("=", {numberOut, number})};
    addClause(predEval_, makeTerm("$eval", {number, numberOut}), numberBody);

    for (const std::string_view op : {"+", "-", "*", "/", "//", "mod", "rem"}) {
      CellRef a            = makeVar();
      CellRef b            = makeVar();
      CellRef out          = makeVar("Result");
      CellRef left         = makeVar("Left");
      CellRef right        = makeVar("Right");
      const CellRef body[] = {
          cut(), makeTerm("$eval", {a, left}), makeTerm("$eval", {b, right}),
          makeTerm("is", {out, makeTerm(op, {left, right})})};
      addClause(predEval_, makeTerm("$eval", {makeTerm(op, {a, b}), out}),
                body);
    }
    for (const std::string_view op : {"-", "+"}) {
      CellRef a            = makeVar();
      CellRef out          = makeVar("Result");
      CellRef x            = makeVar("Operand");
      const CellRef body[] = {cut(), makeTerm("$eval", {a, x}),
                              makeTerm("is", {out, makeTerm(op, {x})})};
      addClause(predEval_, makeTerm("$eval", {makeTerm(op, {a}), out}), body);
    }
    // Nothing above matched: an atom, a Bool or an unknown functor.
    const CellRef rest[] = {
        makeTerm("$raise", {core_.arena().makeCell("type")})};
    addClause(predEval_, makeTerm("$eval", {makeVar(), makeVar()}), rest);
  }

  // Predicate: vortex_function/2 and vortex_module/1 introspection
  {
    predVortexFunction_ = createPredicate("vortex_function");
    exportTo(mod, "vortex_function", predVortexFunction_);

    predVortexModule_ = createPredicate("vortex_module");
    exportTo(mod, "vortex_module", predVortexModule_);

    predVortexInstruction_ = createPredicate("vortex_instruction");
    exportTo(mod, "vortex_instruction", predVortexInstruction_);

    predVortexContract_ = createPredicate("vortex_contract");
    exportTo(mod, "vortex_contract", predVortexContract_);

    predVortexParam_ = createPredicate("vortex_param");
    exportTo(mod, "vortex_param", predVortexParam_);

    predSetting_ = createPredicate("setting");
    exportTo(mod, "setting", predSetting_);

    predSettingShape_ = createPredicate("setting_shape");
    exportTo(mod, "setting_shape", predSettingShape_);

    predSettingDefault_ = createPredicate("setting_default");
    exportTo(mod, "setting_default", predSettingDefault_);

    predCellValue_ = createPredicate("cell_value");
    exportTo(mod, "cell_value", predCellValue_);

    predCellLink_ = createPredicate("cell_link");
    exportTo(mod, "cell_link", predCellLink_);

    predTransclude_ = createPredicate("transclude");
    exportTo(mod, "transclude", predTransclude_);

    predXanalink_ = createPredicate("xanalink");
    exportTo(mod, "xanalink", predXanalink_);

    predCellSpan_ = createPredicate("cell_span");
    exportTo(mod, "cell_span", predCellSpan_);

    predBridgeEdge_ = createPredicate("bridge_edge");
    exportTo(mod, "bridge_edge", predBridgeEdge_);
  }
}

// -- Module 15: std:goal ------------------------------------------------------
//
// Icon's goal-directed evaluation over Vlog's choice-point frame
// (design/vicon-goal-directed-language.md section 7), assembled per the
// emission idioms pinned in design/vicon-implementation.md. Every export is
// an entry opcode whose operand cells take the cell-arg convention: the
// caller (call(), a test, or a compiled program's prologue) writes argument
// values -- and refs where an operand names an op -- spawns a cursor at the
// entry, and the graph obeys the shared suspension protocol:
//
//   produce: write the result into the `out` operand, Jump to the op the
//            `cont` operand names (prefilled with goalHalt_)
//   resume:  land the cursor on a #Fail op (goalFail_) -- backtrack pops the
//            generator's top ChoicePoint, releases its Mark, and continues
//            at the recorded altOp
//   exhaust: a #Fail finding no choice point -- the driver reads nullopt
//
// The vicon compiler emits the same graphs inline; these routines are the
// canonical forms the symbols resolve to for import()/reflection.
void VortexStdLib::buildGoalModule(abi::ModuleInstaller &mod) {
  goalHalt_     = vm_.mintOpcode(OpcodeKind::Halt, "#GOAL_HALT");
  goalFail_     = vm_.mintOpcode(OpcodeKind::Fail, "#GOAL_FAIL");
  goalSentinel_ = vm_.mintOpcode(OpcodeKind::Halt, "#GOAL_SENTINEL");

  const auto lit = [this](const std::int64_t v) {
    return core_.arena().makeScalarCell(v);
  };
  // A static Jump/Branch/Choice target is the opcode cell itself, so export
  // relocates it with the rest of the graph. Only the `cont` operands below
  // are written at run time, so each is a reference cell that a JumpIndirect
  // reads: a caller points it at its own continuation with setReference.
  const auto opref = [](const CellRef target) { return target; };
  const auto spin  = [this](const CellRef a, const CellRef b) {
    zigzag::expectWritten(
        core_.arena().link(a, core_.dims().spin, DimVector::POS, b));
  };
  const auto operand = [this] { return core_.arena().makeCell(); };
  // A `cont` operand prefilled with the module's shared halt op keeps every
  // graph self-contained: produce suspends on it until a caller points the
  // reference at its own continuation.
  const auto contCell = [this] {
    return core_.makeReference(goalHalt_).value();
  };

  const CellRef zero   = lit(0);
  const CellRef one    = lit(1);
  const CellRef negOne = lit(-1);

  // to: `i to j by k` -- the bounded retry-idiom generator.
  // in: lo, hi, step, out, cont.
  {
    CellRef lo     = operand();
    CellRef hi     = operand();
    CellRef stepIn = operand();
    CellRef out    = operand();
    CellRef cont   = contCell();

    CellRef cur = operand(); // the live scalar, stepped per resume
    CellRef dir = operand(); // step >= 0
    CellRef t   = operand(); // exhausted flag
    CellRef ok  = operand(); // in-range flag

    CellRef entry = vm_.mintOpcode(OpcodeKind::Choice, "#GOAL_TO");
    CellRef init  = vm_.mintOpcode(OpcodeKind::Add, "#GOAL_TO_INIT");
    CellRef prod  = vm_.mintOpcode(OpcodeKind::Value, "#GOAL_TO_PRODUCE");
    CellRef susp = vm_.mintOpcode(OpcodeKind::JumpIndirect, "#GOAL_TO_SUSPEND");
    CellRef next = vm_.mintOpcode(OpcodeKind::Add, "#GOAL_TO_STEP");
    CellRef dirTest = vm_.mintOpcode(OpcodeKind::Gte, "#GOAL_TO_DIR");
    CellRef dirBr   = vm_.mintOpcode(OpcodeKind::Branch, "#GOAL_TO_DIRBR");
    CellRef negTest = vm_.mintOpcode(OpcodeKind::Lt, "#GOAL_TO_NEG");
    CellRef joinJ   = vm_.mintOpcode(OpcodeKind::Jump, "#GOAL_TO_JOIN");
    CellRef posTest = vm_.mintOpcode(OpcodeKind::Lt, "#GOAL_TO_POS");
    CellRef test    = vm_.mintOpcode(OpcodeKind::Not, "#GOAL_TO_TEST");
    CellRef againBr = vm_.mintOpcode(OpcodeKind::Branch, "#GOAL_TO_AGAIN");
    CellRef fail    = vm_.mintOpcode(OpcodeKind::Fail, "#GOAL_TO_FAIL");
    CellRef again   = vm_.mintOpcode(OpcodeKind::Choice, "#GOAL_TO_RECHOICE");
    CellRef prod2   = vm_.mintOpcode(OpcodeKind::Value, "#GOAL_TO_PRODUCE2");
    CellRef susp2 =
        vm_.mintOpcode(OpcodeKind::JumpIndirect, "#GOAL_TO_SUSPEND2");

    spin(entry, init);
    spin(init, prod);
    spin(prod, susp);
    spin(susp, next);
    spin(next, dirTest);
    spin(dirTest, dirBr);
    spin(dirBr, negTest);
    spin(negTest, joinJ);
    spin(joinJ, posTest);
    spin(posTest, test);
    spin(test, againBr);
    spin(againBr, fail);
    spin(fail, again);
    spin(again, prod2);
    spin(prod2, susp2);

    // entry: Choice NEXT -- the resume path steps and tests before produce.
    core_.bindInput(entry, opref(next));
    // cur := lo
    core_.bindInput(init, lo);
    core_.bindInput(init, zero);
    core_.bindOutput(init, cur);
    // produce: out := cur, then suspend on `cont`.
    core_.bindInput(prod, out);
    core_.bindInput(prod, zero);
    core_.bindInput(prod, negOne);
    core_.bindInput(prod, cur);
    core_.bindInput(susp, cont);
    // next: cur += step.
    core_.bindInput(next, cur);
    core_.bindInput(next, stepIn);
    core_.bindOutput(next, cur);
    // dir := (step >= 0): the bound check differs per walking direction.
    core_.bindInput(dirTest, stepIn);
    core_.bindInput(dirTest, zero);
    core_.bindOutput(dirTest, dir);
    core_.bindInput(dirBr, dir);
    core_.bindInput(dirBr, opref(posTest));
    // Descending: exhausted once cur < hi.
    core_.bindInput(negTest, cur);
    core_.bindInput(negTest, hi);
    core_.bindOutput(negTest, t);
    core_.bindInput(joinJ, opref(test));
    // Ascending: exhausted once hi < cur.
    core_.bindInput(posTest, hi);
    core_.bindInput(posTest, cur);
    core_.bindOutput(posTest, t);
    core_.bindInput(test, t);
    core_.bindOutput(test, ok);
    core_.bindInput(againBr, ok);
    core_.bindInput(againBr, opref(again));
    // Re-push the identical frame, produce, suspend (the contract's retry
    // idiom: a resume consumes the frame and immediately replaces it).
    core_.bindInput(again, opref(next));
    core_.bindInput(prod2, out);
    core_.bindInput(prod2, zero);
    core_.bindInput(prod2, negOne);
    core_.bindInput(prod2, cur);
    core_.bindInput(susp2, cont);

    routineBindings_[entry] = {.inputParams  = {lo, hi, stepIn, out, cont},
                               .outputParams = {out}};
    exportTo(mod, "to", entry);
  }

  // from: `i by k` forever -- the unbounded integer sequence; `seq` is the
  // same generator under the contract's other name for it.
  // in: lo, step, out, cont.
  {
    CellRef lo     = operand();
    CellRef stepIn = operand();
    CellRef out    = operand();
    CellRef cont   = contCell();
    CellRef cur    = operand();

    CellRef entry = vm_.mintOpcode(OpcodeKind::Choice, "#GOAL_FROM");
    CellRef init  = vm_.mintOpcode(OpcodeKind::Add, "#GOAL_FROM_INIT");
    CellRef prod  = vm_.mintOpcode(OpcodeKind::Value, "#GOAL_FROM_PRODUCE");
    CellRef susp =
        vm_.mintOpcode(OpcodeKind::JumpIndirect, "#GOAL_FROM_SUSPEND");
    CellRef next  = vm_.mintOpcode(OpcodeKind::Add, "#GOAL_FROM_STEP");
    CellRef again = vm_.mintOpcode(OpcodeKind::Choice, "#GOAL_FROM_RECHOICE");
    CellRef prod2 = vm_.mintOpcode(OpcodeKind::Value, "#GOAL_FROM_PRODUCE2");
    CellRef susp2 =
        vm_.mintOpcode(OpcodeKind::JumpIndirect, "#GOAL_FROM_SUSPEND2");

    spin(entry, init);
    spin(init, prod);
    spin(prod, susp);
    spin(susp, next);
    spin(next, again);
    spin(again, prod2);
    spin(prod2, susp2);

    core_.bindInput(entry, opref(next));
    core_.bindInput(init, lo);
    core_.bindInput(init, zero);
    core_.bindOutput(init, cur);
    core_.bindInput(prod, out);
    core_.bindInput(prod, zero);
    core_.bindInput(prod, negOne);
    core_.bindInput(prod, cur);
    core_.bindInput(susp, cont);
    core_.bindInput(next, cur);
    core_.bindInput(next, stepIn);
    core_.bindOutput(next, cur);
    core_.bindInput(again, opref(next));
    core_.bindInput(prod2, out);
    core_.bindInput(prod2, zero);
    core_.bindInput(prod2, negOne);
    core_.bindInput(prod2, cur);
    core_.bindInput(susp2, cont);

    routineBindings_[entry] = {.inputParams  = {lo, stepIn, out, cont},
                               .outputParams = {out}};
    exportTo(mod, "from", entry);
    exportTo(mod, "seq", entry);
  }

  // repeat: produce `in` forever -- the frame re-pushes itself as its own
  // altOp, so every resume republishes the same value.
  // in: in, out, cont.
  {
    CellRef in   = operand();
    CellRef out  = operand();
    CellRef cont = contCell();

    CellRef entry = vm_.mintOpcode(OpcodeKind::Choice, "#GOAL_REPEAT");
    CellRef prod  = vm_.mintOpcode(OpcodeKind::Value, "#GOAL_REPEAT_PRODUCE");
    CellRef susp =
        vm_.mintOpcode(OpcodeKind::JumpIndirect, "#GOAL_REPEAT_SUSPEND");
    CellRef again = vm_.mintOpcode(OpcodeKind::Choice, "#GOAL_REPEAT_RECHOICE");
    CellRef prod2 = vm_.mintOpcode(OpcodeKind::Value, "#GOAL_REPEAT_PRODUCE2");
    CellRef susp2 =
        vm_.mintOpcode(OpcodeKind::JumpIndirect, "#GOAL_REPEAT_SUSPEND2");

    spin(entry, prod);
    spin(prod, susp);
    spin(susp, again);
    spin(again, prod2);
    spin(prod2, susp2);

    core_.bindInput(entry, opref(again));
    core_.bindInput(prod, out);
    core_.bindInput(prod, zero);
    core_.bindInput(prod, negOne);
    core_.bindInput(prod, in);
    core_.bindInput(susp, cont);
    core_.bindInput(again, opref(again));
    core_.bindInput(prod2, out);
    core_.bindInput(prod2, zero);
    core_.bindInput(prod2, negOne);
    core_.bindInput(prod2, in);
    core_.bindInput(susp2, cont);

    routineBindings_[entry] = {.inputParams  = {in, out, cont},
                               .outputParams = {out}};
    exportTo(mod, "repeat", entry);
  }

  // write: produce `in` once, then the sequence is dry -- Icon's write
  // returns its argument; printing happens at the driver's render boundary.
  // in: in, out, cont.
  {
    CellRef in   = operand();
    CellRef out  = operand();
    CellRef cont = contCell();

    CellRef entry = vm_.mintOpcode(OpcodeKind::Choice, "#GOAL_WRITE");
    CellRef prod  = vm_.mintOpcode(OpcodeKind::Value, "#GOAL_WRITE_PRODUCE");
    CellRef susp =
        vm_.mintOpcode(OpcodeKind::JumpIndirect, "#GOAL_WRITE_SUSPEND");
    CellRef dead = vm_.mintOpcode(OpcodeKind::Fail, "#GOAL_WRITE_DEAD");

    spin(entry, prod);
    spin(prod, susp);
    spin(susp, dead);

    core_.bindInput(entry, opref(dead));
    core_.bindInput(prod, out);
    core_.bindInput(prod, zero);
    core_.bindInput(prod, negOne);
    core_.bindInput(prod, in);
    core_.bindInput(susp, cont);

    routineBindings_[entry] = {.inputParams  = {in, out, cont},
                               .outputParams = {out}};
    exportTo(mod, "write", entry);
  }

  // writeSeq: `!s` for a string subject -- every one-character quoting cell
  // value(subject, i, 1) for i in [1, len], each produce an ephemeral cell
  // ref (spec section 5.2). in: subject, len, out, cont.
  {
    CellRef subj = operand();
    CellRef len  = operand();
    CellRef out  = operand();
    CellRef cont = contCell();

    CellRef idx = operand();
    CellRef t   = operand();

    CellRef entry = vm_.mintOpcode(OpcodeKind::Choice, "#GOAL_WRITESEQ");
    CellRef init  = vm_.mintOpcode(OpcodeKind::Add, "#GOAL_WRITESEQ_INIT");
    CellRef prod  = vm_.mintOpcode(OpcodeKind::Value, "#GOAL_WRITESEQ_PRODUCE");
    CellRef susp =
        vm_.mintOpcode(OpcodeKind::JumpIndirect, "#GOAL_WRITESEQ_SUSPEND");
    CellRef next = vm_.mintOpcode(OpcodeKind::Add, "#GOAL_WRITESEQ_STEP");
    CellRef test = vm_.mintOpcode(OpcodeKind::Lte, "#GOAL_WRITESEQ_TEST");
    CellRef br   = vm_.mintOpcode(OpcodeKind::Branch, "#GOAL_WRITESEQ_BR");
    CellRef fail = vm_.mintOpcode(OpcodeKind::Fail, "#GOAL_WRITESEQ_FAIL");
    CellRef again =
        vm_.mintOpcode(OpcodeKind::Choice, "#GOAL_WRITESEQ_RECHOICE");
    CellRef prod2 =
        vm_.mintOpcode(OpcodeKind::Value, "#GOAL_WRITESEQ_PRODUCE2");
    CellRef susp2 =
        vm_.mintOpcode(OpcodeKind::JumpIndirect, "#GOAL_WRITESEQ_SUSPEND2");

    spin(entry, init);
    spin(init, prod);
    spin(prod, susp);
    spin(susp, next);
    spin(next, test);
    spin(test, br);
    spin(br, fail);
    spin(fail, again);
    spin(again, prod2);
    spin(prod2, susp2);

    core_.bindInput(entry, opref(next));
    // &pos convention: positions are 1-based.
    core_.bindInput(init, one);
    core_.bindInput(init, zero);
    core_.bindOutput(init, idx);
    // #Value read form: out := the quoting cell for subject[idx:1].
    core_.bindInput(prod, subj);
    core_.bindInput(prod, idx);
    core_.bindInput(prod, one);
    core_.bindOutput(prod, out);
    core_.bindInput(susp, cont);
    core_.bindInput(next, idx);
    core_.bindInput(next, one);
    core_.bindOutput(next, idx);
    core_.bindInput(test, idx);
    core_.bindInput(test, len);
    core_.bindOutput(test, t);
    core_.bindInput(br, t);
    core_.bindInput(br, opref(again));
    core_.bindInput(again, opref(next));
    core_.bindInput(prod2, subj);
    core_.bindInput(prod2, idx);
    core_.bindInput(prod2, one);
    core_.bindOutput(prod2, out);
    core_.bindInput(susp2, cont);

    routineBindings_[entry] = {.inputParams  = {subj, len, out, cont},
                               .outputParams = {out}};
    exportTo(mod, "writeSeq", entry);
  }

  // limit: `e \ n` -- the kill-flag counter. A resume cannot be intercepted
  // once a choice point sits on the stack, so the inner generator's stale
  // frames are poisoned instead (vicon-implementation.md): `limit_gate` is
  // the produce continuation a compiled `e` jumps to after writing its
  // result into `limit_result`, and every resume path inside `e` branches
  // on `limit_killflag` toward `limit_killop`. When the counter hits zero
  // the flag stands and each live `e` frame pops exactly once, sees it, and
  // fails through -- O(live frames) cheap pops, so `\` on an infinite
  // generator still terminates. Those wiring cells ride along as extra
  // symbols because an opcode graph can only write cells bound at assembly
  // time: callers discover them with resolve(), not guesses.
  // in: eEntry, n, out, cont.
  {
    CellRef eEntry = operand();
    CellRef n      = operand();
    CellRef out    = operand();
    CellRef cont   = contCell();

    CellRef cnt  = operand();
    CellRef kill = operand();
    CellRef eRes = operand(); // the shared result cell `e` produces into
    CellRef t    = operand();
    CellRef t0   = operand();

    CellRef entry   = vm_.mintOpcode(OpcodeKind::Choice, "#GOAL_LIMIT");
    CellRef preTest = vm_.mintOpcode(OpcodeKind::Lte, "#GOAL_LIMIT_PRE");
    CellRef preBr   = vm_.mintOpcode(OpcodeKind::Branch, "#GOAL_LIMIT_PREBR");
    CellRef init    = vm_.mintOpcode(OpcodeKind::Add, "#GOAL_LIMIT_INIT");
    CellRef initK   = vm_.mintOpcode(OpcodeKind::Value, "#GOAL_LIMIT_KILLCLR");
    CellRef goE     = vm_.mintOpcode(OpcodeKind::Jump, "#GOAL_LIMIT_GO");
    CellRef gate    = vm_.mintOpcode(OpcodeKind::Sub, "#GOAL_LIMIT_GATE");
    CellRef cntTest = vm_.mintOpcode(OpcodeKind::Lte, "#GOAL_LIMIT_CNT");
    CellRef killBr  = vm_.mintOpcode(OpcodeKind::Branch, "#GOAL_LIMIT_KILLBR");
    CellRef delivJ  = vm_.mintOpcode(OpcodeKind::Jump, "#GOAL_LIMIT_DELIVJ");
    CellRef setKill = vm_.mintOpcode(OpcodeKind::Value, "#GOAL_LIMIT_KILLSET");
    CellRef deliv   = vm_.mintOpcode(OpcodeKind::Value, "#GOAL_LIMIT_DELIVER");
    CellRef susp =
        vm_.mintOpcode(OpcodeKind::JumpIndirect, "#GOAL_LIMIT_SUSPEND");
    CellRef killOp = vm_.mintOpcode(OpcodeKind::Fail, "#GOAL_LIMIT_KILL");
    CellRef exit   = vm_.mintOpcode(OpcodeKind::Fail, "#GOAL_LIMIT_EXIT");

    spin(entry, preTest);
    spin(preTest, preBr);
    spin(preBr, init);
    spin(init, initK);
    spin(initK, goE);
    spin(goE, gate);
    spin(gate, cntTest);
    spin(cntTest, killBr);
    spin(killBr, delivJ);
    spin(delivJ, setKill);
    spin(setKill, deliv);
    spin(deliv, susp);
    spin(susp, killOp);
    spin(killOp, exit);

    // The entry frame's altOp is the failure propagator: when `e` exhausts
    // naturally its #Fail lands here and the failure walks outward.
    core_.bindInput(entry, opref(exit));
    // e \ 0 fails before e is entered.
    core_.bindInput(preTest, n);
    core_.bindInput(preTest, zero);
    core_.bindOutput(preTest, t0);
    core_.bindInput(preBr, t0);
    core_.bindInput(preBr, opref(exit));
    // cnt := n; kill := 0.
    core_.bindInput(init, n);
    core_.bindInput(init, zero);
    core_.bindOutput(init, cnt);
    core_.bindInput(initK, kill);
    core_.bindInput(initK, zero);
    core_.bindInput(initK, negOne);
    core_.bindInput(initK, zero);
    core_.bindInput(goE, eEntry);
    // gate: one produce survived; cnt -= 1 and arm the poison when it is
    // spent.
    core_.bindInput(gate, cnt);
    core_.bindInput(gate, one);
    core_.bindOutput(gate, cnt);
    core_.bindInput(cntTest, cnt);
    core_.bindInput(cntTest, zero);
    core_.bindOutput(cntTest, t);
    core_.bindInput(killBr, t);
    core_.bindInput(killBr, opref(setKill));
    core_.bindInput(delivJ, opref(deliv));
    core_.bindInput(setKill, kill);
    core_.bindInput(setKill, zero);
    core_.bindInput(setKill, negOne);
    core_.bindInput(setKill, one);
    // deliver: out := eResult, then the produce suspends on `cont`.
    core_.bindInput(deliv, out);
    core_.bindInput(deliv, zero);
    core_.bindInput(deliv, negOne);
    core_.bindInput(deliv, eRes);
    core_.bindInput(susp, cont);

    routineBindings_[entry] = {.inputParams  = {eEntry, n, out, cont},
                               .outputParams = {out}};
    exportTo(mod, "limit", entry);
    exportTo(mod, "limit_gate", gate);
    exportTo(mod, "limit_killflag", kill);
    exportTo(mod, "limit_killop", killOp);
    exportTo(mod, "limit_result", eRes);
  }

  // cmp: the goal-directed comparison -- produces `right` when `left op
  // right` holds, else fails (spec section 2: a comparison is a generator
  // of its right operand). in: op, left, right, out, cont; `op` is the
  // selector string "<", "<=", "=", "~=", ">", ">=".
  {
    CellRef opSel = operand();
    CellRef left  = operand();
    CellRef right = operand();
    CellRef out   = operand();
    CellRef cont  = contCell();

    CellRef sel = operand(); // selector match flag
    CellRef t   = operand(); // comparison result

    CellRef entry = vm_.mintOpcode(OpcodeKind::Choice, "#GOAL_CMP");
    CellRef unkJ  = vm_.mintOpcode(OpcodeKind::Jump, "#GOAL_CMP_UNKNOWN");
    CellRef test  = vm_.mintOpcode(OpcodeKind::Branch, "#GOAL_CMP_TEST");
    CellRef fail  = vm_.mintOpcode(OpcodeKind::Fail, "#GOAL_CMP_FAIL");
    CellRef prod  = vm_.mintOpcode(OpcodeKind::Value, "#GOAL_CMP_PRODUCE");
    CellRef susp =
        vm_.mintOpcode(OpcodeKind::JumpIndirect, "#GOAL_CMP_SUSPEND");
    CellRef dead = vm_.mintOpcode(OpcodeKind::Fail, "#GOAL_CMP_DEAD");
    core_.bindInput(entry, opref(dead));

    // One Eq/Branch pair per selector; a non-match falls through to the next
    // pair, and the cascade's tail Jump fails on an unknown selector. Each
    // comparison arm lives behind the cascade on the spin chain and lands on
    // `test` through its own Jump, so no arm is reachable by fall-through.
    constexpr std::string_view kSelectors[] = {"<", "<=", "=", "~=", ">", ">="};
    constexpr OpcodeKind kOps[]             = {OpcodeKind::Lt, OpcodeKind::Lte,
                                               OpcodeKind::Eq, OpcodeKind::Neq,
                                               OpcodeKind::Gt, OpcodeKind::Gte};
    std::vector<CellRef> arms;
    CellRef prev = entry;
    for (std::size_t i = 0; i < std::size(kSelectors); ++i) {
      CellRef selCell = core_.arena().makeCell(kSelectors[i]);
      CellRef eqOp    = vm_.mintOpcode(OpcodeKind::Eq, "#GOAL_CMP_SEL");
      CellRef brOp    = vm_.mintOpcode(OpcodeKind::Branch, "#GOAL_CMP_SELBR");
      CellRef doOp    = vm_.mintOpcode(kOps[i], "#GOAL_CMP_DO");
      CellRef join    = vm_.mintOpcode(OpcodeKind::Jump, "#GOAL_CMP_JOIN");
      spin(prev, eqOp);
      spin(eqOp, brOp);
      prev = brOp;
      core_.bindInput(eqOp, opSel);
      core_.bindInput(eqOp, selCell);
      core_.bindOutput(eqOp, sel);
      core_.bindInput(brOp, sel);
      core_.bindInput(brOp, opref(doOp));
      core_.bindInput(doOp, left);
      core_.bindInput(doOp, right);
      core_.bindOutput(doOp, t);
      core_.bindInput(join, opref(test));
      // Arm region: doOp -> join -> test. Chained only for introspection;
      // execution reaches doOp solely through its selector's Branch.
      arms.push_back(doOp);
      arms.push_back(join);
    }
    spin(prev, unkJ);
    for (const CellRef arm : arms) {
      spin(prev, arm);
      prev = arm;
    }
    spin(prev, test);
    spin(test, fail);
    spin(fail, prod);
    spin(prod, susp);
    spin(susp, dead);

    core_.bindInput(unkJ, opref(dead));
    core_.bindInput(test, t);
    core_.bindInput(test, opref(prod));
    core_.bindInput(prod, out);
    core_.bindInput(prod, zero);
    core_.bindInput(prod, negOne);
    core_.bindInput(prod, right);
    core_.bindInput(susp, cont);

    routineBindings_[entry] = {.inputParams  = {opSel, left, right, out, cont},
                               .outputParams = {out}};
    exportTo(mod, "cmp", entry);
  }

  // alt: `e1 | e2` -- the two-arm choice. Fall-through runs e1; when e1's
  // own frames are exhausted the #Fail pops this frame and lands on e2.
  // in: e1Entry, e2Entry.
  {
    CellRef e1Entry = operand();
    CellRef e2Entry = operand();

    CellRef entry  = vm_.mintOpcode(OpcodeKind::Choice, "#GOAL_ALT");
    CellRef goE1   = vm_.mintOpcode(OpcodeKind::Jump, "#GOAL_ALT_FIRST");
    CellRef altArm = vm_.mintOpcode(OpcodeKind::Jump, "#GOAL_ALT_SECOND");

    spin(entry, goE1);
    spin(goE1, altArm);

    core_.bindInput(entry, opref(altArm));
    core_.bindInput(goE1, e1Entry);
    core_.bindInput(altArm, e2Entry);

    routineBindings_[entry] = {.inputParams  = {e1Entry, e2Entry},
                               .outputParams = {}};
    exportTo(mod, "alt", entry);
  }

  // fail: #Fail alone -- the exhausted generator as a symbol.
  routineBindings_[goalFail_] = {.inputParams = {}, .outputParams = {}};
  exportTo(mod, "fail", goalFail_);

  // succeed: produce &null once -- the bare cell, an empty result.
  // in: out, cont.
  {
    CellRef out  = operand();
    CellRef cont = contCell();

    CellRef entry = vm_.mintOpcode(OpcodeKind::Choice, "#GOAL_SUCCEED");
    CellRef prod  = vm_.mintOpcode(OpcodeKind::Value, "#GOAL_SUCCEED_PROD");
    CellRef susp =
        vm_.mintOpcode(OpcodeKind::JumpIndirect, "#GOAL_SUCCEED_SUSP");
    CellRef dead  = vm_.mintOpcode(OpcodeKind::Fail, "#GOAL_SUCCEED_DEAD");
    CellRef nullV = core_.arena().makeCell("");

    spin(entry, prod);
    spin(prod, susp);
    spin(susp, dead);

    core_.bindInput(entry, opref(dead));
    core_.bindInput(prod, out);
    core_.bindInput(prod, zero);
    core_.bindInput(prod, negOne);
    core_.bindInput(prod, nullV);
    core_.bindInput(susp, cont);

    routineBindings_[entry] = {.inputParams  = {out, cont},
                               .outputParams = {out}};
    exportTo(mod, "succeed", entry);
  }

  // -- d.scan: the scanning environment ---------------------------------------
  // A scanning cursor is a cell on home's +d.scan rank whose content is &pos
  // (1-based) and whose +d.grab is the subject cell; the posward-most cursor
  // is current. The routine below keeps one fixed cursor cell because an
  // opcode stream cannot write through a runtime ref -- every produce target
  // must be a cell bound at assembly time. That cell predates any mark a
  // generator inside `e` takes, so its &pos writes are trailed and an inner
  // failure restores them for free (spec section 6.2); when `e` drains, the
  // #Fail that pops the scan frame releases its Mark and the whole push --
  // rank link, &pos, subject grab -- unwinds with it.
  CellRef scanCursorCell = operand();
  CellRef scanSubjCell   = operand();
  {
    CellRef subj   = operand();
    CellRef eEntry = operand();

    CellRef entry   = vm_.mintOpcode(OpcodeKind::Choice, "#GOAL_SCAN");
    CellRef push    = vm_.mintOpcode(OpcodeKind::New, "#GOAL_SCAN_PUSH");
    CellRef posSet  = vm_.mintOpcode(OpcodeKind::Value, "#GOAL_SCAN_POS");
    CellRef recSub  = vm_.mintOpcode(OpcodeKind::Value, "#GOAL_SCAN_SUBJ");
    CellRef linkSub = vm_.mintOpcode(OpcodeKind::Link, "#GOAL_SCAN_GRAB");
    CellRef goE     = vm_.mintOpcode(OpcodeKind::Jump, "#GOAL_SCAN_GO");
    CellRef exit    = vm_.mintOpcode(OpcodeKind::Fail, "#GOAL_SCAN_EXIT");

    spin(entry, push);
    spin(push, posSet);
    spin(posSet, recSub);
    spin(recSub, linkSub);
    spin(linkSub, goE);
    spin(goE, exit);

    core_.bindInput(entry, opref(exit));
    // Push the cursor onto home's +d.scan rank (New links the bound output
    // cell posward of its anchor).
    core_.bindInput(push, core_.home());
    core_.bindInput(push, scanDim_);
    core_.bindInput(push, one);
    core_.bindOutput(push, scanCursorCell);
    // &pos := 1 (Icon positions are 1-based).
    core_.bindInput(posSet, scanCursorCell);
    core_.bindInput(posSet, zero);
    core_.bindInput(posSet, negOne);
    core_.bindInput(posSet, one);
    // &subject bookkeeping for the subject routine: the cursor's +d.grab is
    // the subject operand cell; a content copy tracks it for producers.
    core_.bindInput(recSub, scanSubjCell);
    core_.bindInput(recSub, zero);
    core_.bindInput(recSub, negOne);
    core_.bindInput(recSub, subj);
    core_.bindInput(linkSub, scanCursorCell);
    core_.bindInput(linkSub, core_.dims().grab);
    core_.bindInput(linkSub, one);
    core_.bindInput(linkSub, subj);
    core_.bindInput(goE, eEntry);

    routineBindings_[entry] = {.inputParams  = {subj, eEntry},
                               .outputParams = {}};
    exportTo(mod, "scan", entry);
  }

  // subject: produce &subject once -- the subject content the open `scan`
  // recorded. in: out, cont.
  {
    CellRef out  = operand();
    CellRef cont = contCell();

    CellRef entry = vm_.mintOpcode(OpcodeKind::Choice, "#GOAL_SUBJECT");
    CellRef prod  = vm_.mintOpcode(OpcodeKind::Value, "#GOAL_SUBJECT_PROD");
    CellRef susp =
        vm_.mintOpcode(OpcodeKind::JumpIndirect, "#GOAL_SUBJECT_SUSP");
    CellRef dead = vm_.mintOpcode(OpcodeKind::Fail, "#GOAL_SUBJECT_DEAD");

    spin(entry, prod);
    spin(prod, susp);
    spin(susp, dead);

    core_.bindInput(entry, opref(dead));
    core_.bindInput(prod, out);
    core_.bindInput(prod, zero);
    core_.bindInput(prod, negOne);
    core_.bindInput(prod, scanSubjCell);
    core_.bindInput(susp, cont);

    routineBindings_[entry] = {.inputParams  = {out, cont},
                               .outputParams = {out}};
    exportTo(mod, "subject", entry);
  }

  // pos: produce &pos once -- the open scan cursor's content.
  // in: out, cont.
  {
    CellRef out  = operand();
    CellRef cont = contCell();

    CellRef entry = vm_.mintOpcode(OpcodeKind::Choice, "#GOAL_POS");
    CellRef prod  = vm_.mintOpcode(OpcodeKind::Value, "#GOAL_POS_PROD");
    CellRef susp  = vm_.mintOpcode(OpcodeKind::JumpIndirect, "#GOAL_POS_SUSP");
    CellRef dead  = vm_.mintOpcode(OpcodeKind::Fail, "#GOAL_POS_DEAD");

    spin(entry, prod);
    spin(prod, susp);
    spin(susp, dead);

    core_.bindInput(entry, opref(dead));
    core_.bindInput(prod, out);
    core_.bindInput(prod, zero);
    core_.bindInput(prod, negOne);
    core_.bindInput(prod, scanCursorCell);
    core_.bindInput(susp, cont);

    routineBindings_[entry] = {.inputParams  = {out, cont},
                               .outputParams = {out}};
    exportTo(mod, "pos", entry);
  }

  buildGoalLoops(mod);

  GLEDITOR_LOG_DEBUG("vortex.stdlib",
                     "std:goal woven: generators, limit, cmp, scan plumbing");
}

std::optional<CellRef> VortexStdLib::goalProduce(const CellRef entryOp,
                                                 const CellRef haltOp,
                                                 const std::string_view name) {
  if (entryOp == noCell || haltOp == noCell ||
      !core_.arena().contains(entryOp)) {
    return std::nullopt;
  }
  const std::size_t base = vm_.choiceDepth();
  const CellRef cursor   = vm_.spawnCursor(entryOp, name);
  // The sentinel frame sits beneath the generator's own: when the sequence
  // runs dry the drain lands on it -- a Halt -- instead of consuming choice
  // points that are not this activation's.
  vm_.pushChoicePoint(cursor, goalSentinel_);
  const auto res = vm_.run(cursor);
  if (res.success && vm_.getCursorOpcode(cursor) == haltOp) {
    return cursor;
  }
  // Failed activation: unwind what it left so the write trail replays and
  // the stack is back where the caller found it.
  while (vm_.choiceDepth() > base && vm_.backtrack(cursor)) {
  }
  vm_.setCursorOpcode(cursor, std::nullopt);
  return std::nullopt;
}

std::optional<CellRef> VortexStdLib::goalResume(const CellRef cursor,
                                                const CellRef failOp,
                                                const CellRef haltOp) {
  if (cursor == noCell || failOp == noCell) {
    return std::nullopt;
  }
  // Landing on a #Fail is Icon's resumption: backtrack pops the top choice
  // point, releases its Mark, and continues at the recorded altOp.
  vm_.setCursorOpcode(cursor, failOp);
  const auto res = vm_.run(cursor);
  if (res.success && vm_.getCursorOpcode(cursor) == haltOp) {
    return cursor;
  }
  const auto choices = vm_.choiceStack();
  for (std::size_t base = 0; base < choices.size(); ++base) {
    if (choices[base].cursor == cursor &&
        choices[base].altOp == goalSentinel_) {
      while (vm_.choiceDepth() > base && vm_.backtrack(cursor)) {
      }
      break;
    }
  }
  vm_.setCursorOpcode(cursor, std::nullopt);
  return std::nullopt;
}

CellRef VortexStdLib::makeVar(std::string_view name) {
  auto v      = core_.vlog();
  CellRef var = v.makeVar();
  if (!name.empty()) {
    v.nameVar(var, name);
  }
  return var;
}

CellRef VortexStdLib::makeTerm(std::string_view functor,
                               std::initializer_list<CellRef> args) {
  auto v = core_.vlog();
  return v.makeTerm(functor, args);
}

CellRef VortexStdLib::makeTerm(std::string_view functor,
                               std::span<const CellRef> args) {
  auto v = core_.vlog();
  return v.makeTerm(functor, args);
}

CellRef VortexStdLib::makeCons(CellRef head, CellRef tail) {
  return makeTerm(".", {head, tail});
}

CellRef VortexStdLib::makeList(std::initializer_list<CellRef> elements) {
  return makeList(std::span<const CellRef>{elements.begin(), elements.end()});
}

CellRef VortexStdLib::makeList(std::span<const CellRef> elements) {
  CellRef tail = core_.arena().makeCell("[]");
  for (unsigned int element : std::views::reverse(elements)) {
    tail = makeCons(element, tail);
  }
  return tail;
}

bool VortexStdLib::isVar(CellRef cell) const {
  auto v = core_.vlog();
  return v.isUnbound(cell);
}

std::optional<CellRef> VortexStdLib::deref(CellRef cell) const {
  if (!core_.arena().contains(cell)) return std::nullopt;
  auto v                 = core_.vlog();
  const CellRef resolved = v.deref(cell);
  if (!core_.arena().contains(resolved)) return std::nullopt;
  return resolved;
}

zigzag::UnifyResult VortexStdLib::unify(CellRef a, CellRef b) {
  auto v = core_.vlog();
  return v.unify(a, b);
}

std::vector<CellRef> VortexStdLib::argumentsOf(CellRef term) const {
  auto v = core_.vlog();
  return v.argumentsOf(term);
}

std::optional<std::string> VortexStdLib::functorOf(CellRef term) const {
  const auto actual = deref(term);
  if (!actual) return std::nullopt;
  return core_.arena().textOf(*actual);
}

std::optional<std::string> VortexStdLib::renderTerm(CellRef term) const {
  // An explicit work stack, not recursion, so a deep term (a long nest, a
  // list of compound elements) cannot exhaust the C++ stack (PR-18). Each
  // item is a term still to render or text to emit, popped in output order.
  using Piece = std::variant<CellRef, std::string>;
  std::vector<Piece> work{Piece{term}};
  std::vector<Piece> pieces;
  const auto schedule = [&work, &pieces] {
    for (auto piece = pieces.rbegin(); piece != pieces.rend(); ++piece)
      work.push_back(std::move(*piece));
    pieces.clear();
  };
  std::string out;
  while (!work.empty()) {
    Piece item = std::move(work.back());
    work.pop_back();
    if (auto *const text = std::get_if<std::string>(&item)) {
      out += *text;
      continue;
    }
    const auto actual = deref(std::get<CellRef>(item));
    if (!actual) return std::nullopt;
    if (isVar(*actual)) {
      // d.var-name, not d.name: a variable standing as a named argument
      // carries its field label on d.name.
      if (const auto display = core_.vlog().nameOfVar(*actual);
          display && !display->empty()) {
        out += *display;
      } else {
        out += "_G" + std::to_string(*actual);
      }
      continue;
    }

    // A term that names a cell prints as the cell, never as the number it
    // happens to have: the integer 42 and a reference to cell 42 are
    // different answers.
    if (const auto named = core_.arena().handleTarget(*actual)) {
      out += zigzag::vortex::referenceText(CellReference{.cell = *named});
      continue;
    }

    const auto kind = core_.arena().valueKindOf(*actual);
    if (kind == xanadu::ValueKind::Int64) {
      if (const auto val = core_.arena().asInt64(*actual)) {
        out += std::to_string(*val);
        continue;
      }
    } else if (kind == xanadu::ValueKind::Double) {
      if (const auto val = core_.arena().asDouble(*actual)) {
        out += std::to_string(*val);
        continue;
      }
    } else if (kind == xanadu::ValueKind::Bool) {
      if (const auto val = core_.arena().asBool(*actual)) {
        out += *val ? "true" : "false";
        continue;
      }
    }

    std::string fn  = core_.arena().textOf(*actual);
    const auto args = argumentsOf(*actual);
    if (args.empty()) {
      out += fn;
      continue;
    }

    if (fn == "." && args.size() >= 2) {
      pieces.emplace_back(std::string{"["});
      std::optional<CellRef> cur = actual;
      bool first                 = true;
      std::size_t limit          = core_.arena().cellCount() + 1;
      while (cur && limit-- > 0) {
        cur = deref(*cur);
        if (!cur) return std::nullopt;
        if (isVar(*cur)) {
          pieces.emplace_back(std::string{"|"});
          pieces.emplace_back(*cur);
          break;
        }
        const auto cfn = functorOf(*cur);
        if (!cfn) return std::nullopt;
        if (*cfn == "[]") break;
        if (*cfn == ".") {
          const auto cArgs = argumentsOf(*cur);
          if (!first) pieces.emplace_back(std::string{", "});
          first = false;
          if (!cArgs.empty()) pieces.emplace_back(cArgs[0]);
          if (cArgs.size() < 2) return std::nullopt;
          cur = cArgs[1];
        } else {
          pieces.emplace_back(std::string{"|"});
          pieces.emplace_back(*cur);
          break;
        }
      }
      pieces.emplace_back(std::string{"]"});
      schedule();
      continue;
    }

    pieces.emplace_back(fn + "(");
    for (std::size_t i = 0; i < args.size(); ++i) {
      if (i > 0) pieces.emplace_back(std::string{", "});
      pieces.emplace_back(args[i]);
    }
    pieces.emplace_back(std::string{")"});
    schedule();
  }
  return out;
}

CellRef VortexStdLib::createPredicate(std::string_view name) {
  return core_.arena().makeCell(name);
}

CellRef VortexStdLib::addClause(CellRef predCell, CellRef headTerm,
                                std::span<const CellRef> bodyGoals) {
  auto &arena              = core_.arena();
  const CellRef clauseCell = arena.makeCell();
  zigzag::expectWritten(
      arena.link(clauseCell, core_.dims().grab, false, headTerm));

  // The body hangs off the clause cell as one d.spin rank.
  std::vector<CellRef> spine{clauseCell};
  spine.insert(spine.end(), bodyGoals.begin(), bodyGoals.end());
  chainCells(arena, spine, core_.dims().spin);

  zigzag::expectWritten(
      arena.link(rankTail(arena, predCell, core_.dims().clause),
                 core_.dims().clause, false, clauseCell));
  return clauseCell;
}

void VortexStdLib::buildGCModule(abi::ModuleInstaller &mod) {
  // sweep: -> reclaimedCount
  {
    CellRef out = core_.arena().makeCell();
    CellRef op  = mintRoutine(RoutineKind::GcSweep);
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams = {}, .outputParams = {out}};
    exportTo(mod, "sweep", op);
  }
}

std::size_t VortexStdLib::gcSweep() { return core_.collectGarbage(); }

void VortexStdLib::swapAxes(ViewAxisBinding &axes) {
  std::swap(axes.x_dimension, axes.y_dimension);
}

void VortexStdLib::cycleDims(ViewAxisBinding &axes, const bool forward) {
  if (forward) {
    const auto tmp   = axes.x_dimension;
    axes.x_dimension = axes.y_dimension;
    axes.y_dimension = axes.z_dimension;
    axes.z_dimension = tmp;
  } else {
    const auto tmp   = axes.z_dimension;
    axes.z_dimension = axes.y_dimension;
    axes.y_dimension = axes.x_dimension;
    axes.x_dimension = tmp;
  }
}

void VortexStdLib::applyBundle(ViewAxisBinding &axes, DimensionBundle bundle) {
  if (bundle != DimensionBundle::Custom) {
    axes = dimensionBundleAxes(bundle);
  }
}

void VortexStdLib::setView(ViewAxisBinding &axes, std::string_view dimX,
                           std::string_view dimY, std::string_view dimZ) {
  if (!dimX.empty()) {
    axes.x_dimension = std::string(dimX);
  }
  if (!dimY.empty()) {
    axes.y_dimension = std::string(dimY);
  }
  if (!dimZ.empty()) {
    axes.z_dimension = std::string(dimZ);
  }
}

abi::Result<abi::ExportedModule>
VortexStdLib::exportModuleToStore(const std::string_view modulePath,
                                  xanadu::Store &destStore,
                                  const xanadu::Scroll *sealedAs) {
  // The module by its whole path, the last live one: no string is split.
  const auto resolved = abi::findModuleByPath(core_, modulePath);
  if (!resolved)
    return std::unexpected(abi::fault(FaultKind::MissingModule,
                                      "no module " + std::string{modulePath}));
  const CellRef mod = *resolved;
  // An installer module's tables are built at its first export (§7.10).
  if (isInstallerModule(mod))
    if (auto tables = abi::materializeInstallerTables(*this, mod); !tables)
      return std::unexpected(std::move(tables.error()));
  return abi::exportModule(
      core_, mod, destStore,
      {.maxClosureCells = moduleMaxClosureCells_, .sealedAs = sealedAs});
}

abi::Result<std::vector<abi::ExportedModule>>
VortexStdLib::exportStandardLibraryToStore(xanadu::Store &destStore) {
  std::vector<CellRef> modules;
  for (const CellRef mod :
       rankAfter(core_.arena(), core_.home(), core_.dims().stdlib))
    modules.push_back(mod);
  if (modules.empty())
    return std::unexpected(
        abi::fault(FaultKind::MissingModule, "no module is published"));
  std::vector<abi::ExportedModule> out;
  // One module at a time: each promote copies one closure and no sibling,
  // and each module is visible in the store from its own publication link.
  for (const CellRef mod : modules) {
    if (isInstallerModule(mod))
      if (auto tables = abi::materializeInstallerTables(*this, mod); !tables)
        return std::unexpected(std::move(tables.error()));
    auto exported = abi::exportModule(
        core_, mod, destStore, {.maxClosureCells = moduleMaxClosureCells_});
    if (!exported) return std::unexpected(std::move(exported.error()));
    out.push_back(std::move(*exported));
  }
  return out;
}

std::expected<std::vector<CellRef>, LibraryImportRefusal>
VortexStdLib::importModuleFromStore(const xanadu::Store &srcStore) {
  auto ver          = srcStore.allVersions().empty() ? xanadu::MicroversionId{}
                                                     : srcStore.primaryCurrentVersion();
  auto srcManifold  = srcStore.rebuildManifold(ver);
  const auto refuse = [](const LibraryImportRefusal::Reason reason,
                         std::string message,
                         const std::optional<CellRef> holder = std::nullopt,
                         const std::optional<CellRef> target = std::nullopt) {
    return std::unexpected(LibraryImportRefusal{.reason  = reason,
                                                .message = std::move(message),
                                                .holder  = holder,
                                                .target  = target});
  };
  if (srcManifold.cellCount() == 0) {
    return refuse(LibraryImportRefusal::Reason::NoModule,
                  "library import: the store holds no cells");
  }
  // A library carries its dimensions on its own d.dims rank, and importCells
  // maps each by name; a store without one predates library genesis and is
  // refused, with no reader kept for it (module ABI §6.9).
  const auto dimsCell = srcManifold.dimsDimension();
  if (!dimsCell) {
    return refuse(LibraryImportRefusal::Reason::Malformed,
                  "library import: the store has no d.dims rank");
  }
  // dimensions() walks the rank after its own cell, which home links to
  // along itself; the list is every dimension, so it holds that cell too.
  std::vector<CellRef> dimensionList{*dimsCell};
  for (const CellRef dim : srcManifold.dimensions())
    if (dim != *dimsCell) dimensionList.push_back(dim);
  const std::unordered_set<CellRef> isDimension(dimensionList.begin(),
                                                dimensionList.end());
  const auto home = srcManifold.home();

  // contains() also answers for a later operation on a cell, since a chain
  // index resolves to its cell; a reference to such an operation names a link
  // or a value, not the cell, so only a cell's own birth operation is a cell.
  const auto isCell = [&](const CellRef srcRef) {
    const auto slot = srcManifold.slot(srcRef);
    return slot && slot->birthOp == srcRef;
  };
  const auto namesNoCell = [&](const CellRef holder) {
    const auto target = srcManifold.handleTarget(holder);
    return target && home != *target && !isCell(*target);
  };

  // A saved store keeps its own bookkeeping beside the library: the "current"
  // edition, a cell on the d.editions rank whose d.edition-of partner is a
  // handle naming a version of that store. That describes the exporting store,
  // not the module, so it stays behind. It is found by its shape -- a cell off
  // home whose partner is a handle that names no cell -- and not by name,
  // because a library file read without the author's permascroll has no
  // names to read. The shape is also what keeps a stray reference inside a
  // module refused below instead of silently dropped: only a cell hung
  // directly from home qualifies.
  std::unordered_set<CellRef> bookkeeping;
  if (home) {
    for (const auto &rank : srcManifold.dimensionsOf(*home)) {
      for (const CellRef record :
           zigzag::rankAfter(srcManifold, *home, rank.dim)) {
        const auto edges = srcManifold.dimensionsOf(record);
        // Exactly its place on the rank and its partner: a module cell has
        // more, and a stray reference in one must stay a refusal.
        if (edges.size() != 2) continue;
        for (const auto &edge : edges) {
          for (const CellRef partner : {edge.pos, edge.neg}) {
            if (partner == noCell || !namesNoCell(partner)) continue;
            bookkeeping.insert({record, partner, rank.dim, edge.dim});
          }
        }
      }
    }
  }

  std::vector<CellRef> order;
  for (const auto &slot : srcManifold.cells()) {
    const CellRef srcRef = slot.birthOp;
    if (srcRef != noCell && home != srcRef && !isDimension.contains(srcRef) &&
        !bookkeeping.contains(srcRef))
      order.push_back(srcRef);
  }
  if (order.empty()) {
    return refuse(LibraryImportRefusal::Reason::NoModule,
                  "library import: the store holds no cells of a module");
  }
  auto imported = abi::importCells(
      core_, srcManifold, srcStore,
      {.order = order, .dimensions = dimensionList, .sourceHome = home});
  if (!imported) {
    const auto &failure = imported.error();
    return refuse(failure.fault.kind == FaultKind::Unresolved
                      ? LibraryImportRefusal::Reason::UnmappedReference
                  : failure.fault.kind == FaultKind::MissingModule
                      ? LibraryImportRefusal::Reason::NoModule
                      : LibraryImportRefusal::Reason::Malformed,
                  "library import: " + failure.fault.message, failure.holder,
                  failure.target);
  }
  if (imported->modules.empty()) {
    return refuse(LibraryImportRefusal::Reason::NoModule,
                  "library import: no imported cell is a module");
  }
  return std::move(imported->modules);
}

// -- std:shape ----------------------------------------------------------------
// Thin wrappers over ShapeHolds (VM opcode 101), the only run-time shape
// predicate. A wrapper writes no rule logic: it only turns the two numbers a
// caller passes (the candidate and the handle) into the cell references
// ShapeHolds wants and hands every other operand through untouched, so the
// handle is still checked there (marker, epoch witness, nesting boxes) and each
// rule it reads still costs the run one cycle.
void VortexStdLib::buildShapeModule(abi::ModuleInstaller &mod) {
  // holds: candidate number, handle, maxRules, maxDepth, maxPathSteps -> bool
  {
    auto &arena       = core_.arena();
    CellRef cand      = arena.makeCell();
    CellRef handle    = arena.makeCell();
    CellRef maxRules  = arena.makeCell();
    CellRef maxDepth  = arena.makeCell();
    CellRef maxSteps  = arena.makeCell();
    CellRef ref       = arena.makeCell();
    CellRef handleRef = arena.makeCell();
    CellRef out       = arena.makeCell();

    // call() refuses a cell-number opcode as an entry, so the routine opens on
    // a Nop as the other std modules' dispatch entries do.
    CellRef enter = vm_.mintOpcode(OpcodeKind::Nop, "#SHAPE_HOLDS_ENTER");
    CellRef toRef = vm_.mintOpcode(OpcodeKind::CellOfInt, "#SHAPE_CELL_OF_INT");
    core_.bindInput(toRef, cand);
    core_.bindOutput(toRef, ref);
    // The handle number a caller passes becomes the reference ShapeHolds
    // reads; a number naming no cell leaves a reference to none, which
    // ShapeHolds refuses by name.
    CellRef toHandle =
        vm_.mintOpcode(OpcodeKind::CellOfInt, "#SHAPE_HANDLE_CELL_OF_INT");
    core_.bindInput(toHandle, handle);
    core_.bindOutput(toHandle, handleRef);
    CellRef holds = vm_.mintOpcode(OpcodeKind::ShapeHolds, "#SHAPE_HOLDS");
    for (const CellRef operand : {ref, handleRef, maxRules, maxDepth, maxSteps})
      core_.bindInput(holds, operand);
    core_.bindOutput(holds, out);

    zigzag::expectWritten(arena.link(enter, core_.dims().spin, false, toRef));
    zigzag::expectWritten(
        arena.link(toRef, core_.dims().spin, false, toHandle));
    zigzag::expectWritten(
        arena.link(toHandle, core_.dims().spin, false, holds));

    routineBindings_[enter] = {
        .inputParams  = {cand, handle, maxRules, maxDepth, maxSteps},
        .outputParams = {out}};
    exportTo(mod, "holds", enter);
  }

  // first: anchor number, dimension, direction, handle, maxRules, maxDepth,
  // maxPathSteps -> found, cell. Walks the rank after the anchor along the
  // dimension and stops at the first cell ShapeHolds accepts. `found` is the
  // iterator's own presence flag, so an exhausted rank reads as false and
  // `cell` is never a stale answer: it is the iterator's item slot, which
  // names no cell exactly when `found` is false.
  {
    auto &arena       = core_.arena();
    CellRef anchor    = arena.makeCell();
    CellRef dim       = arena.makeCell();
    CellRef dir       = arena.makeCell();
    CellRef handle    = arena.makeCell();
    CellRef maxRules  = arena.makeCell();
    CellRef maxDepth  = arena.makeCell();
    CellRef maxSteps  = arena.makeCell();
    CellRef from      = arena.makeCell();
    CellRef handleRef = arena.makeCell();
    CellRef dimRef    = arena.makeCell();
    CellRef iterator  = arena.makeCell();
    CellRef item      = arena.makeCell();
    CellRef found     = arena.makeCell();
    CellRef hit       = arena.makeCell();

    CellRef enter = vm_.mintOpcode(OpcodeKind::Nop, "#SHAPE_FIRST_ENTER");
    CellRef toRef = vm_.mintOpcode(OpcodeKind::CellOfInt, "#SHAPE_CELL_OF_INT");
    core_.bindInput(toRef, anchor);
    core_.bindOutput(toRef, from);
    CellRef toHandle =
        vm_.mintOpcode(OpcodeKind::CellOfInt, "#SHAPE_HANDLE_CELL_OF_INT");
    core_.bindInput(toHandle, handle);
    core_.bindOutput(toHandle, handleRef);
    // The caller passes the dimension as a number; the walk reads a cell.
    CellRef toDim =
        vm_.mintOpcode(OpcodeKind::CellOfInt, "#SHAPE_DIM_CELL_OF_INT");
    core_.bindInput(toDim, dim);
    core_.bindOutput(toDim, dimRef);
    CellRef begin = vm_.mintOpcode(OpcodeKind::RankBegin, "#SHAPE_RANK_BEGIN");
    for (const CellRef operand : {from, dimRef, dir})
      core_.bindInput(begin, operand);
    core_.bindOutput(begin, iterator);
    CellRef next = vm_.mintOpcode(OpcodeKind::IteratorNext, "#SHAPE_NEXT");
    core_.bindInput(next, iterator);
    core_.bindOutput(next, item);
    core_.bindOutput(next, found);
    CellRef end   = vm_.mintOpcode(OpcodeKind::Nop, "#SHAPE_FIRST_END");
    CellRef spent = vm_.mintOpcode(OpcodeKind::BranchFalseCell, "#SHAPE_SPENT");
    core_.bindInput(spent, found);
    core_.bindInput(spent, end);
    CellRef holds = vm_.mintOpcode(OpcodeKind::ShapeHolds, "#SHAPE_HOLDS");
    for (const CellRef operand :
         {item, handleRef, maxRules, maxDepth, maxSteps})
      core_.bindInput(holds, operand);
    core_.bindOutput(holds, hit);
    CellRef miss = vm_.mintOpcode(OpcodeKind::BranchFalseCell, "#SHAPE_MISS");
    core_.bindInput(miss, hit);
    core_.bindInput(miss, next);

    const std::array chain{enter, toRef, toHandle, toDim, begin,
                           next,  spent, holds,    miss,  end};
    for (const auto [from_, to] : chain | std::views::adjacent<2>)
      zigzag::expectWritten(arena.link(from_, core_.dims().spin, false, to));

    routineBindings_[enter] = {
        .inputParams = {anchor, dim, dir, handle, maxRules, maxDepth, maxSteps},
        .outputParams = {found, item}};
    exportTo(mod, "first", enter);
  }
}

} // namespace zigzag::vortex
