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
constexpr std::array<InstallerModuleRow, 14> kInstallerModules{{
    {"std:memoize",
     "ec03481da472ab1b9ef25644ba7f98013e50b9bd1ff78d2635f62cee093f3998"},
    {"std:contract",
     "5a42ae723f82d01e05b50872fe3c4103ce52f8d769934ba59f5d6a680a054105"},
    {"std:pipeline",
     "5e3c127397bc58b7c4e6d39ccb666beae461d970620ef0e56e59bbcdaeb5130f"},
    {"std:functional",
     "bc3fc9c69125c2f0706e58c56d5f5a342cd13c3480f4f865b6da9594504a4502"},
    {"std:collections",
     "6ca33fdc07119fa3c19ca89de8325e9a2fb6f358a95de90cbf6f98765041b732"},
    {"std:math",
     "d3a24e2f71264925b222f4e2f0b74770067746f2a312a92799e1eafb7aab353a"},
    {"std:string",
     "07d9c61ebb80485938ec10beaab5e380118d91e0a77eed69e3c11dd45f94d542"},
    {"std:logic",
     "dedfcdd06b4a64f2ab418ab916ad64fea35887ebef16d872151c3b3482fb8221"},
    // std:goal weaves in after std:logic because its generators call
    // std:logic's #Choice/#Fail plumbing (vicon spec section 7.1).
    {"std:goal",
     "aa4f0a4f00e76e035c2bb3e44077029e55745dd16f2306d74c0f8f5aa4e37e3c"},
    {"sys:array",
     "5073ee2f68dc2d8419def7cef779689ffaa1e1e9c0fd6188ac44c292b6819da8"},
    {"std:zigzag",
     "3c583e97f884cd05e2f48e5ec29958f1df5037c7c1e0c95184ddf0b05cbfa104"},
    {"std:gc",
     "7aa624fef1cb1ade0933f06177a780562220805049bee9563cd6ab0ef22b56ee"},
    {"std:nav",
     "8e4119f3608f82f75be6e96308ebc046c407e96514dfa05a8b795bb4e56af56b"},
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
  buildMemoizeModule(module("std:memoize"));
  buildFunctionalModule(module("std:functional"));
  buildCollectionsModule(module("std:collections"));
  buildLogicModule(module("std:logic"));
  buildGoalModule(module("std:goal"));
  buildArrayModule(module("sys:array"));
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

void VortexStdLib::buildMemoizeModule(abi::ModuleInstaller &mod) {
  // memoize: targetOp, cacheKey, capacity
  {
    CellRef targetOp = core_.arena().makeCell();
    CellRef cacheKey = core_.arena().makeCell();
    CellRef capacity = core_.arena().makeCell();
    CellRef op       = vm_.mintOpcode(OpcodeKind::Nop, "#MEMO_WRAPPER");
    core_.bindInput(op, targetOp);
    core_.bindInput(op, cacheKey);
    core_.bindInput(op, capacity);
    routineBindings_[op] = {.inputParams  = {targetOp, cacheKey, capacity},
                            .outputParams = {}};
    exportTo(mod, "memoize", op);
  }

  // flush: cacheKey -> status
  {
    CellRef cacheKey = core_.arena().makeCell();
    CellRef status   = core_.arena().makeCell();
    CellRef op       = vm_.mintOpcode(OpcodeKind::Nop, "#MEMO_FLUSH");
    core_.bindInput(op, cacheKey);
    core_.bindOutput(op, status);
    routineBindings_[op] = {.inputParams  = {cacheKey},
                            .outputParams = {status}};
    exportTo(mod, "flush", op);
  }

  // retire: cacheKey -> status
  {
    CellRef cacheKey = core_.arena().makeCell();
    CellRef status   = core_.arena().makeCell();
    CellRef op       = vm_.mintOpcode(OpcodeKind::Nop, "#MEMO_RETIRE");
    core_.bindInput(op, cacheKey);
    core_.bindOutput(op, status);
    routineBindings_[op] = {.inputParams  = {cacheKey},
                            .outputParams = {status}};
    exportTo(mod, "retire", op);
  }
}

void VortexStdLib::buildFunctionalModule(abi::ModuleInstaller &mod) {
  // map: inHead, inDim, outDim, fnOp -> outHead
  {
    CellRef inHead = core_.arena().makeCell();
    CellRef inDim  = core_.arena().makeCell();
    CellRef outDim = core_.arena().makeCell();
    CellRef fnOp   = core_.arena().makeCell();
    CellRef out    = core_.arena().makeCell();
    CellRef op     = vm_.mintOpcode(OpcodeKind::Nop, "#FUNC_MAP");
    core_.bindInput(op, inHead);
    core_.bindInput(op, inDim);
    core_.bindInput(op, outDim);
    core_.bindInput(op, fnOp);
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams  = {inHead, inDim, outDim, fnOp},
                            .outputParams = {out}};
    exportTo(mod, "map", op);
  }

  // filter: inHead, inDim, outDim, predOp -> outHead
  {
    CellRef inHead = core_.arena().makeCell();
    CellRef inDim  = core_.arena().makeCell();
    CellRef outDim = core_.arena().makeCell();
    CellRef predOp = core_.arena().makeCell();
    CellRef out    = core_.arena().makeCell();
    CellRef op     = vm_.mintOpcode(OpcodeKind::Nop, "#FUNC_FILTER");
    core_.bindInput(op, inHead);
    core_.bindInput(op, inDim);
    core_.bindInput(op, outDim);
    core_.bindInput(op, predOp);
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams  = {inHead, inDim, outDim, predOp},
                            .outputParams = {out}};
    exportTo(mod, "filter", op);
  }

  // fold: inHead, inDim, initial, fnOp -> acc
  {
    CellRef inHead  = core_.arena().makeCell();
    CellRef inDim   = core_.arena().makeCell();
    CellRef initial = core_.arena().makeCell();
    CellRef fnOp    = core_.arena().makeCell();
    CellRef out     = core_.arena().makeCell();
    CellRef op      = vm_.mintOpcode(OpcodeKind::Nop, "#FUNC_FOLD");
    core_.bindInput(op, inHead);
    core_.bindInput(op, inDim);
    core_.bindInput(op, initial);
    core_.bindInput(op, fnOp);
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams  = {inHead, inDim, initial, fnOp},
                            .outputParams = {out}};
    exportTo(mod, "fold", op);
  }

  // zip: headA, headB, dimA, dimB, outDim -> outHead
  {
    CellRef headA  = core_.arena().makeCell();
    CellRef headB  = core_.arena().makeCell();
    CellRef dimA   = core_.arena().makeCell();
    CellRef dimB   = core_.arena().makeCell();
    CellRef outDim = core_.arena().makeCell();
    CellRef out    = core_.arena().makeCell();
    CellRef op     = vm_.mintOpcode(OpcodeKind::Nop, "#FUNC_ZIP");
    core_.bindInput(op, headA);
    core_.bindInput(op, headB);
    core_.bindInput(op, dimA);
    core_.bindInput(op, dimB);
    core_.bindInput(op, outDim);
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams  = {headA, headB, dimA, dimB, outDim},
                            .outputParams = {out}};
    exportTo(mod, "zip", op);
  }
}

void VortexStdLib::buildCollectionsModule(abi::ModuleInstaller &mod) {
  // list: items, dim -> head
  {
    CellRef inItems = core_.arena().makeCell();
    CellRef inDim   = core_.arena().makeCell();
    CellRef outHead = core_.arena().makeCell();
    CellRef op      = vm_.mintOpcode(OpcodeKind::Nop, "#COLL_LIST");
    core_.bindInput(op, inItems);
    core_.bindInput(op, inDim);
    core_.bindOutput(op, outHead);
    routineBindings_[op] = {.inputParams  = {inItems, inDim},
                            .outputParams = {outHead}};
    exportTo(mod, "list", op);
  }

  // map: entries -> head
  {
    CellRef inEntries = core_.arena().makeCell();
    CellRef outHead   = core_.arena().makeCell();
    CellRef op        = vm_.mintOpcode(OpcodeKind::Nop, "#COLL_MAP");
    core_.bindInput(op, inEntries);
    core_.bindOutput(op, outHead);
    routineBindings_[op] = {.inputParams  = {inEntries},
                            .outputParams = {outHead}};
    exportTo(mod, "map", op);
  }

  // grid: rows, cols -> head
  {
    CellRef inRows  = core_.arena().makeCell();
    CellRef inCols  = core_.arena().makeCell();
    CellRef outHead = core_.arena().makeCell();
    CellRef op      = vm_.mintOpcode(OpcodeKind::Nop, "#COLL_GRID");
    core_.bindInput(op, inRows);
    core_.bindInput(op, inCols);
    core_.bindOutput(op, outHead);
    routineBindings_[op] = {.inputParams  = {inRows, inCols},
                            .outputParams = {outHead}};
    exportTo(mod, "grid", op);
  }

  // push_back: head, val, dim
  {
    CellRef inHead = core_.arena().makeCell();
    CellRef inVal  = core_.arena().makeCell();
    CellRef inDim  = core_.arena().makeCell();
    CellRef op     = vm_.mintOpcode(OpcodeKind::Nop, "#COLL_PUSH_BACK");
    core_.bindInput(op, inHead);
    core_.bindInput(op, inVal);
    core_.bindInput(op, inDim);
    routineBindings_[op] = {.inputParams  = {inHead, inVal, inDim},
                            .outputParams = {}};
    exportTo(mod, "push_back", op);
  }

  // push_front: head, val, dim -> outHead
  {
    CellRef inHead  = core_.arena().makeCell();
    CellRef inVal   = core_.arena().makeCell();
    CellRef inDim   = core_.arena().makeCell();
    CellRef outHead = core_.arena().makeCell();
    CellRef op      = vm_.mintOpcode(OpcodeKind::Nop, "#COLL_PUSH_FRONT");
    core_.bindInput(op, inHead);
    core_.bindInput(op, inVal);
    core_.bindInput(op, inDim);
    core_.bindOutput(op, outHead);
    routineBindings_[op] = {.inputParams  = {inHead, inVal, inDim},
                            .outputParams = {outHead}};
    exportTo(mod, "push_front", op);
  }

  // pop_back: head, dim -> outVal
  {
    CellRef inHead = core_.arena().makeCell();
    CellRef inDim  = core_.arena().makeCell();
    CellRef outVal = core_.arena().makeCell();
    CellRef op     = vm_.mintOpcode(OpcodeKind::Nop, "#COLL_POP_BACK");
    core_.bindInput(op, inHead);
    core_.bindInput(op, inDim);
    core_.bindOutput(op, outVal);
    routineBindings_[op] = {.inputParams  = {inHead, inDim},
                            .outputParams = {outVal}};
    exportTo(mod, "pop_back", op);
  }
}

std::optional<CellRef> VortexStdLib::resolve(std::string_view path) const {
  const auto slashPos = path.find('/');
  const auto module   = core_.findModule(path.substr(0, slashPos));
  if (slashPos == std::string_view::npos) {
    return module;
  }
  // A symbol is a cell on its module's d.symbols rank; its entry op hangs off
  // it on d.values.
  const auto symName = path.substr(slashPos + 1);
  return module
      .and_then([&](const CellRef mod) {
        return firstOf(rankAfter(core_.arena(), mod, core_.dims().symbols) |
                       std::views::filter([&](const CellRef sym) {
                         return core_.arena().textOf(sym) == symName;
                       }));
      })
      .and_then([this](const CellRef sym) {
        // An entry several exports share is entered through a reference
        // cell per export (module ABI §6.3).
        return abi::exportEntry(core_, sym);
      });
}

bool VortexStdLib::has(std::string_view path) const {
  return resolve(path).has_value();
}

std::vector<std::string> VortexStdLib::modules() const {
  return namesAfter(core_.home(), core_.dims().stdlib);
}

std::vector<std::string>
VortexStdLib::symbolsInModule(std::string_view modulePath) const {
  return resolve(modulePath)
      .transform([this](const CellRef mod) {
        return namesAfter(mod, core_.dims().symbols);
      })
      .value_or(std::vector<std::string>{});
}

std::vector<CellValue> VortexStdLib::call(std::string_view path,
                                          const std::vector<CellValue> &args) {
  const auto op = resolve(path);
  if (!op) {
    return {};
  }
  return call(*op, args);
}

std::vector<CellValue> VortexStdLib::call(CellRef fnOp,
                                          const std::vector<CellValue> &args) {
  // A service a step called (a contract executor, say) would otherwise spawn
  // a cursor and run a nested program inside that step.
  if (vm_.executing())
    throw ReentrancyRefused(
        "stdlib calls cannot run while the VM is executing a step");
  if (vm_.hasActiveGuards())
    throw std::invalid_argument(
        "stdlib calls cannot run while runtime contract guards are active");
  if (vm_.hasActiveFrames())
    throw std::invalid_argument(
        "stdlib calls cannot run during activation-frame execution");
  if (fnOp == noCell) {
    return {};
  }
  // A call runs in place and writes the wing cells the installer ids hash.
  noteRanInPlace();
  // Every opcode a raw call may not run names its own refusal in the table.
  if (const auto kind = vm_.getOpcodeKind(fnOp);
      kind && opcodeInfo(*kind).rawCallRefusal)
    throw std::invalid_argument(std::string{*opcodeInfo(*kind).rawCallRefusal});
  const auto routine = routineOf(fnOp);
  // A cell, and a dimension (which is a cell), arrives and leaves as a
  // CellReference; an integer that happens to equal a cell's number names
  // nothing, so an operand that is not a reference reads as absent. A routine
  // with no cell to answer gives the empty reference's value, false, the same
  // absent answer the VM's own opcodes give (absentAnswer()), never a number.
  // Counts, text and directions are data and stay numbers.
  const auto refArg = [&args](const std::size_t i) -> std::optional<CellRef> {
    if (i >= args.size()) return std::nullopt;
    const auto *ref = std::get_if<CellReference>(&args[i]);
    return nullptr == ref ? std::nullopt : std::optional<CellRef>{ref->cell};
  };
  const auto countArg = [&args](const std::size_t i) -> std::size_t {
    return i < args.size() ? static_cast<std::size_t>(requireInteger(args[i]))
                           : 0;
  };
  const auto directionArg = [&args](const std::size_t i) {
    return i < args.size() && requireInteger(args[i]) < 0 ? DimVector::NEG
                                                          : DimVector::POS;
  };
  const auto answer =
      [](const std::optional<CellRef> cell) -> std::vector<CellValue> {
    if (!cell) return {absentAnswer()};
    return {CellValue{CellReference{.cell = *cell}}};
  };
  // A routine is its cell: the label on the cell is display text, and a cell
  // that merely carries a routine's spelling is no routine, so it falls
  // through to the bindings below like any other opcode cell.
  const auto reference =
      [](const std::optional<CellRef> cell) -> std::vector<CellValue> {
    if (!cell) return {};
    return {CellValue{CellReference{.cell = *cell}}};
  };
  if (routine) switch (*routine) {
    case RoutineKind::ArrayIota: {
      const auto dim = refArg(1);
      return answer(arrayIota(countArg(0), dim));
    }
    case RoutineKind::ArrayTally: {
      if (args.size() < 2) {
        throw std::invalid_argument("array tally expects origin and dimension");
      }
      // The empty array's origin is the absent answer (false), whose tally is
      // 0. Any other operand that is not a reference to a cell of the arena,
      // an integer included, is an error instead of becoming zero.
      const auto *const empty = std::get_if<bool>(&args[0]);
      if (empty != nullptr && !*empty) return {static_cast<std::int64_t>(0)};
      const auto origin = refArg(0);
      const auto dim    = refArg(1);
      if (!origin || !dim) {
        throw std::invalid_argument(
            "array tally expects cell references for origin and dimension");
      }
      const auto tally = arrayTally(*origin, *dim);
      if (!tally) {
        throw std::invalid_argument("array tally origin is not in the arena");
      }
      return {static_cast<std::int64_t>(*tally)};
    }
    case RoutineKind::ArrayTake:
    case RoutineKind::ArrayDrop:
    case RoutineKind::ArrayReverse: {
      const auto origin = refArg(0);
      const auto dim    = args.size() > 1
                              ? refArg(1)
                              : std::optional<DimRef>{core_.dims().step};
      if (!origin || !dim) return answer(std::nullopt);
      if (*routine == RoutineKind::ArrayTake)
        return answer(arrayTake(*origin, *dim, countArg(2)));
      if (*routine == RoutineKind::ArrayDrop)
        return answer(arrayDrop(*origin, *dim, countArg(2)));
      return answer(arrayReverse(*origin, *dim));
    }
    case RoutineKind::ZzStep: {
      const auto dim = refArg(1);
      if (!dim) return answer(std::nullopt);
      return answer(zzStep(refArg(0), *dim, directionArg(2)));
    }
    case RoutineKind::ZzInsert: {
      const auto cursor = refArg(0);
      const auto dim    = refArg(1);
      if (!cursor || !dim) return answer(std::nullopt);
      std::string text =
          args.size() > 3 && std::holds_alternative<std::string>(args[3])
              ? std::get<std::string>(args[3])
              : "";
      return answer(zzInsert(*cursor, *dim, directionArg(2), text));
    }
    case RoutineKind::ZzUnlink: {
      const auto cursor = refArg(0);
      const auto dim    = refArg(1);
      if (!cursor || !dim) return answer(std::nullopt);
      return answer(zzUnlink(*cursor, *dim, directionArg(2)));
    }
    case RoutineKind::ZzLink: {
      const auto cellA = refArg(0);
      const auto cellB = refArg(1);
      const auto dim   = refArg(2);
      if (!cellA || !cellB || !dim) return answer(std::nullopt);
      return answer(zzLink(*cellA, *cellB, *dim, directionArg(3)));
    }
    case RoutineKind::ZzDelete:
      return answer(
          refArg(0).and_then([this](const CellRef c) { return zzDelete(c); }));
    case RoutineKind::ZzCloneChain: {
      const auto sym = refArg(0);
      const auto tgt = refArg(1);
      if (!sym || !tgt) return answer(std::nullopt);
      return answer(zzCloneToChain(*sym, *tgt));
    }
    case RoutineKind::ZzDuplicate:
      return answer(refArg(0).and_then(
          [this](const CellRef c) { return zzDuplicate(c); }));
    case RoutineKind::NavHopHead:
    case RoutineKind::NavHopTail: {
      const auto cell = refArg(0);
      const auto dim  = refArg(1);
      if (!cell || !dim) return answer(std::nullopt);
      return answer(*routine == RoutineKind::NavHopHead ? hopHead(*cell, *dim)
                                                        : hopTail(*cell, *dim));
    }
    case RoutineKind::NavJumpHome:
      return answer(jumpHome());
    case RoutineKind::Acknowledge:
      return {static_cast<std::int64_t>(1)};
    case RoutineKind::GcSweep:
      return {static_cast<std::int64_t>(gcSweep())};
    // std:goal's host-driven routines: the synchronous forms of control
    // structures the vicon compiler emits inline. Operands read as the
    // routines above read them; a goal that produces nothing answers nothing.
    case RoutineKind::GoalBang: {
      // !x over a rank: every element as a reference in a std:collections
      // list, eagerly. The lazy one-#Choice-per-step form is the inline
      // emission.
      const auto head  = refArg(0);
      const DimRef dim = refArg(1).value_or(core_.dims().step);
      std::vector<CellValue> items;
      if (head && core_.arena().contains(*head)) {
        for (const CellRef cell : zigzag::rank(core_.arena(), *head, dim)) {
          items.emplace_back(CellReference{.cell = cell});
        }
      }
      return reference(createList(items));
    }
    case RoutineKind::GoalEvery: {
      const auto entry = refArg(0);
      if (!entry) return {};
      const CellRef haltOp = refArg(2).value_or(goalHalt_);
      const auto values    = goalResults(*entry, refArg(1), haltOp);
      return reference(createList(values));
    }
    case RoutineKind::GoalIf: {
      const auto condEntry = refArg(0);
      if (!condEntry) return {};
      const CellRef haltOp = refArg(6).value_or(goalHalt_);
      if (goalBoundedFirst(*condEntry, refArg(1), haltOp).has_value()) {
        // The condition produced; the if's result is the then-arm's.
        const auto thenEntry = refArg(2);
        if (!thenEntry) return {};
        if (auto v = goalBoundedFirst(*thenEntry, refArg(3), haltOp)) {
          return {*v};
        }
        return {};
      }
      const auto elseEntry = refArg(4);
      if (!elseEntry) {
        return {}; // no else arm: a failing condition fails the if
      }
      if (auto v = goalBoundedFirst(*elseEntry, refArg(5), haltOp)) {
        return {*v};
      }
      return {};
    }
    case RoutineKind::GoalWhile:
    case RoutineKind::GoalUntil: {
      const auto condEntry = refArg(0);
      const auto condOut   = refArg(1);
      const auto bodyEntry = refArg(2);
      const auto bodyOut   = refArg(3);
      if (!condEntry || !bodyEntry) return {};
      const CellRef haltOp    = refArg(4).value_or(goalHalt_);
      const bool isWhile      = *routine == RoutineKind::GoalWhile;
      std::int64_t iterations = 0;
      // The condition is re-entered each iteration under bounded evaluation
      // (section 5.1); the same run-cycle bound guards a `repeat` condition.
      while (static_cast<std::uint64_t>(iterations) < goalMaxIterations_) {
        if (goalBoundedFirst(*condEntry, condOut, haltOp).has_value() !=
            isWhile) {
          break;
        }
        std::ignore = goalBoundedFirst(*bodyEntry, bodyOut, haltOp);
        ++iterations;
      }
      return {iterations};
    }
    }
  auto it = routineBindings_.find(fnOp);
  if (it != routineBindings_.end()) {
    const auto &bindings = it->second;
    for (std::size_t i = 0;
         i < std::min(args.size(), bindings.inputParams.size()); ++i) {
      core_.writeValue(bindings.inputParams[i], 0, std::nullopt, args[i]);
    }
    CellRef cursor = vm_.spawnCursor(fnOp, "call");
    auto execRes   = vm_.run(cursor, static_cast<std::size_t>(callMaxCycles_));
    if (!execRes.success) {
      return {};
    }
    std::vector<CellValue> results;
    results.reserve(bindings.outputParams.size());
    for (CellRef outCell : bindings.outputParams) {
      results.push_back(core_.render(outCell).value());
    }
    return results;
  }

  // Fallback: Bind directly to opcode input wings
  std::vector<CellRef> inCells = core_.inputsOf(fnOp);
  for (std::size_t i = 0; i < std::min(args.size(), inCells.size()); ++i) {
    core_.writeValue(inCells[i], 0, std::nullopt, args[i]);
  }
  CellRef cursor = vm_.spawnCursor(fnOp, "call");
  auto execRes   = vm_.run(cursor, static_cast<std::size_t>(callMaxCycles_));
  if (!execRes.success) {
    return {};
  }
  std::vector<CellRef> outCells = core_.outputsOf(fnOp);
  std::vector<CellValue> results;
  results.reserve(outCells.size());
  for (CellRef outCell : outCells) {
    results.push_back(core_.render(outCell).value());
  }
  return results;
}

// -- Module 1: std:memoize ----------------------------------------------------
std::expected<CellRef, std::string>
VortexStdLib::memoize(CellRef op, std::string_view cacheKey,
                      std::size_t /*capacity*/) {
  auto enabled = vm_.enableMemoization(op, cacheKey);
  if (!enabled) return std::unexpected(std::move(enabled.error()));
  return core_.getOrCreateMemoPin(cacheKey);
}

bool VortexStdLib::flushMemo(std::string_view cacheKey) {
  return core_.flushMemo(cacheKey);
}

bool VortexStdLib::retireMemo(std::string_view cacheKey) {
  return core_.retireMemo(cacheKey);
}

std::size_t VortexStdLib::memoEntryCount(std::string_view cacheKey) const {
  auto pinOpt = core_.findPin(cacheKey);
  if (!pinOpt) {
    return 0;
  }
  return static_cast<std::size_t>(std::ranges::distance(
      rankAfter(core_.arena(), *pinOpt, core_.dims().cache)));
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

CellRef VortexStdLib::createRequireRange(CellRef inParam, double lo,
                                         double hi) {
  CellRef loCell = core_.arena().makeScalarCell(lo);
  CellRef hiCell = core_.arena().makeScalarCell(hi);
  CellRef gte    = vm_.mintOpcode(OpcodeKind::Gte, "#RANGE_LO");
  core_.bindInput(gte, inParam);
  core_.bindInput(gte, loCell);

  CellRef lte = vm_.mintOpcode(OpcodeKind::Lte, "#RANGE_HI");
  core_.bindInput(lte, inParam);
  core_.bindInput(lte, hiCell);

  CellRef andOp = vm_.mintOpcode(OpcodeKind::And, "#RANGE_AND");
  core_.bindInput(andOp, gte);
  core_.bindInput(andOp, lte);
  return andOp;
}

CellRef VortexStdLib::createRequireNonEmpty(CellRef inParam) {
  CellRef emptyStr = core_.arena().makeCell("");
  CellRef req      = vm_.mintOpcode(OpcodeKind::Neq, "#REQUIRE_NON_EMPTY");
  core_.bindInput(req, inParam);
  core_.bindInput(req, emptyStr);
  return req;
}

CellRef VortexStdLib::createEnsureGrowth(CellRef outParam, CellRef inParam) {
  CellRef req = vm_.mintOpcode(OpcodeKind::Gte, "#ENSURE_GROWTH");
  core_.bindInput(req, outParam);
  core_.bindInput(req, inParam);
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

CellRef VortexStdLib::createClampPipeline(double lo, double hi) {
  CellRef op     = vm_.mintOpcode(OpcodeKind::Clamp, "#PIPE_CLAMP");
  CellRef loCell = core_.arena().makeScalarCell(lo);
  CellRef hiCell = core_.arena().makeScalarCell(hi);
  core_.bindInput(op, loCell);
  core_.bindInput(op, hiCell);
  return op;
}

CellRef VortexStdLib::createParseNumPipeline() {
  return vm_.mintOpcode(OpcodeKind::Add, "#PIPE_PARSE_NUM");
}

CellRef VortexStdLib::createFormatCurrencyPipeline() {
  return vm_.mintOpcode(OpcodeKind::Add, "#PIPE_FORMAT_CURRENCY");
}

// -- Module 4: std:functional -------------------------------------------------
std::optional<CellRef> VortexStdLib::map(
    CellRef head, DimRef inDim, DimRef outDim,
    gleditor::cpp26::function_ref<CellValue(const CellValue &)> fn) {
  // Pre-render inputs serially (one arena read pass, single-threaded), then
  // apply fn across workers over the pure value vector (no arena access during
  // the parallel phase), then mint outputs serially in index order. The result
  // is bit-identical to the serial path for any worker count, because fn is
  // applied to the same value at the same index regardless of which worker
  // runs it (vortex-multithreading-study.md §6.2). Arena mutation stays on the
  // calling thread, so the single-arena model is never touched concurrently.
  const auto inputs = rank(core_.arena(), head, inDim) |
                      std::views::transform([this](const CellRef cell) {
                        return core_.render(cell).value();
                      }) |
                      std::ranges::to<std::vector>();

  std::vector<CellValue> results(inputs.size());
  if (workerPool_ != nullptr && inputs.size() >= parallelThreshold_ &&
      workerPool_->parallelism() > 1) {
    const std::uint32_t chunks = workerPool_->parallelism();
    const std::size_t chunkSize =
        (inputs.size() + chunks - 1) / std::max<std::uint32_t>(chunks, 1);
    workerPool_->run(chunks, [&](std::uint32_t c) {
      const std::size_t begin = static_cast<std::size_t>(c) * chunkSize;
      const std::size_t end   = std::min(begin + chunkSize, inputs.size());
      for (std::size_t i = begin; i < end; ++i) {
        results[i] = fn(inputs[i]);
      }
    });
  } else {
    for (std::size_t i = 0; i < inputs.size(); ++i) {
      results[i] = fn(inputs[i]);
    }
  }

  std::vector<CellRef> outCells;
  outCells.reserve(results.size());
  for (const auto &v : results) {
    outCells.push_back(valueCell(v));
  }
  return chainCells(core_.arena(), outCells, outDim);
}

std::optional<CellRef> VortexStdLib::map(CellRef head, DimRef inDim,
                                         DimRef outDim, CellRef fnOp) {
  return map(head, inDim, outDim, [this, fnOp](const CellValue &val) {
    auto res = call(fnOp, {val});
    return res.empty() ? val : res[0];
  });
}

std::optional<CellRef> VortexStdLib::filter(
    CellRef head, DimRef inDim, DimRef outDim,
    gleditor::cpp26::function_ref<bool(const CellValue &)> pred) {
  // Rendered once into values first: pred may be a Vortex call, and a filter
  // over a transform would render each kept cell twice. The predicate is then
  // applied across workers over the pure value vector; the kept cells are
  // minted serially in input order, so the result is bit-identical to serial
  // for any worker count (vortex-multithreading-study.md §6.2).
  const auto values = rank(core_.arena(), head, inDim) |
                      std::views::transform([this](const CellRef cell) {
                        return core_.render(cell).value();
                      }) |
                      std::ranges::to<std::vector>();

  std::vector<char> keep(values.size());
  if (workerPool_ != nullptr && values.size() >= parallelThreshold_ &&
      workerPool_->parallelism() > 1) {
    const std::uint32_t chunks = workerPool_->parallelism();
    const std::size_t chunkSize =
        (values.size() + chunks - 1) / std::max<std::uint32_t>(chunks, 1);
    workerPool_->run(chunks, [&](std::uint32_t c) {
      const std::size_t begin = static_cast<std::size_t>(c) * chunkSize;
      const std::size_t end   = std::min(begin + chunkSize, values.size());
      for (std::size_t i = begin; i < end; ++i) {
        keep[i] = pred(values[i]) ? char{1} : char{0};
      }
    });
  } else {
    for (std::size_t i = 0; i < values.size(); ++i) {
      keep[i] = pred(values[i]) ? char{1} : char{0};
    }
  }

  std::vector<CellRef> kept;
  for (std::size_t i = 0; i < values.size(); ++i) {
    if (keep[i] != 0) {
      kept.push_back(valueCell(values[i]));
    }
  }
  return chainCells(core_.arena(), kept, outDim);
}

std::optional<CellRef> VortexStdLib::filter(CellRef head, DimRef inDim,
                                            DimRef outDim, CellRef predOp) {
  return filter(head, inDim, outDim, [this, predOp](const CellValue &val) {
    auto res = call(predOp, {val});
    if (res.empty()) return false;
    return VortexCore::evaluateTruthiness(res[0]);
  });
}

CellValue
VortexStdLib::fold(CellRef head, DimRef inDim, CellValue initial,
                   gleditor::cpp26::function_ref<CellValue(const CellValue &,
                                                           const CellValue &)>
                       fn) {
  // A general left fold is inherently sequential: its accumulator may have a
  // different type than the elements (e.g. fold a list of ints into a string),
  // and fn is applied strictly left-to-right, so there is no safe way to split
  // it into independent per-chunk partials without assuming the combiner is a
  // homogeneous monoid. The data-parallel win in VPL is in map/filter (one
  // independent function per element); fold stays a serial left fold here, so
  // it is bit-identical for every combiner, commutative or not
  // (vortex-multithreading-study.md §6.2: the determinism guarantee is that a
  // non-commutative combiner matches the serial fold -- which a serial fold
  // satisfies by construction). The arena reads are the only part worth
  // parallelising, and they are unsafe to run concurrently on one arena, so
  // the render pass is serial too.
  return std::ranges::fold_left(
      rank(core_.arena(), head, inDim) |
          std::views::transform([this](const CellRef cell) {
            return core_.render(cell).value();
          }),
      std::move(initial), fn);
}

CellValue VortexStdLib::fold(CellRef head, DimRef inDim, CellValue initial,
                             CellRef fnOp) {
  return fold(head, inDim, std::move(initial),
              [this, fnOp](const CellValue &acc, const CellValue &item) {
                auto res = call(fnOp, {acc, item});
                return res.empty() ? acc : res[0];
              });
}

std::optional<CellRef> VortexStdLib::zip(CellRef headA, CellRef headB,
                                         DimRef dimA, DimRef dimB,
                                         DimRef outDim) {
  auto &arena = core_.arena();
  // In zzstructures, a pair cell can link its A cell negward on dimA, and its
  // B cell posward on dimB. Materialised before any pair is linked: linking a
  // pair onto dimA would otherwise put it on the rank still being walked.
  const auto pairs =
      std::views::zip(rank(arena, headA, dimA), rank(arena, headB, dimB)) |
      std::ranges::to<std::vector>();
  return chainCells(
      arena,
      pairs | std::views::transform([&](const auto &pair) {
        const auto [a, b]      = pair;
        const CellRef pairCell = arena.makeCell();
        zigzag::expectWritten(arena.link(pairCell, dimA, DimVector::NEG, a));
        zigzag::expectWritten(arena.link(pairCell, dimB, DimVector::POS, b));
        return pairCell;
      }) | std::ranges::to<std::vector>(),
      outDim);
}

// -- Module 5: std:collections ----------------------------------------------
std::optional<CellRef>
VortexStdLib::createList(const std::vector<CellValue> &items,
                         std::optional<DimRef> dim) {
  return chainCells(core_.arena(),
                    items | std::views::transform([this](const CellValue &v) {
                      return valueCell(v);
                    }) | std::ranges::to<std::vector>(),
                    listDim(dim));
}

std::vector<CellValue>
VortexStdLib::listToVector(CellRef head, std::optional<DimRef> dim) const {
  return rank(core_.arena(), head, listDim(dim)) |
         std::views::transform([this](const CellRef cell) {
           return core_.render(cell).value();
         }) |
         std::ranges::to<std::vector>();
}

void VortexStdLib::pushBack(CellRef head, const CellValue &val,
                            std::optional<DimRef> dim) {
  if (head == noCell) return;
  const DimRef linkDim = listDim(dim);
  zigzag::expectWritten(
      core_.arena().link(rankTail(core_.arena(), head, linkDim), linkDim,
                         DimVector::POS, valueCell(val)));
}

CellRef VortexStdLib::pushFront(CellRef head, const CellValue &val,
                                std::optional<DimRef> dim) {
  const CellRef c = valueCell(val);
  if (head != noCell) {
    zigzag::expectWritten(
        core_.arena().link(c, listDim(dim), DimVector::POS, head));
  }
  return c;
}

std::optional<CellValue> VortexStdLib::popBack(CellRef head,
                                               std::optional<DimRef> dim) {
  if (head == noCell) return std::nullopt;
  const DimRef linkDim = listDim(dim);
  // The last pair of the list is (the new tail, the cell popped). A list of
  // one has no pair, and popping it leaves the head where it is.
  const auto lastPair =
      lastOf(rank(core_.arena(), head, linkDim) | std::views::adjacent<2>);
  if (!lastPair) {
    return core_.render(head).value();
  }
  const auto [newTail, popped] = *lastPair;
  CellValue val                = core_.render(popped).value();
  core_.breakLink(newTail, linkDim, DimVector::POS);
  return val;
}

std::optional<CellRef> VortexStdLib::popFront(std::optional<CellRef> head,
                                              std::optional<DimRef> dim) {
  if (!head || *head == noCell || !core_.arena().contains(*head)) {
    return std::nullopt;
  }
  const DimRef linkDim = listDim(dim);
  const auto next      = core_.arena().linked(*head, linkDim, DimVector::POS);
  core_.breakLink(*head, linkDim, DimVector::POS);
  return next;
}

std::size_t VortexStdLib::listLength(CellRef head,
                                     std::optional<DimRef> dim) const {
  return static_cast<std::size_t>(
      std::ranges::distance(rank(core_.arena(), head, listDim(dim))));
}

CellRef VortexStdLib::createMap() { return core_.arena().makeCell("map"); }

void VortexStdLib::mapSet(CellRef mapRoot, std::string_view key,
                          const CellValue &val) {
  if (mapRoot == noCell) return;
  auto &arena = core_.arena();
  if (const auto keyCell = mapKeyCell(mapRoot, key)) {
    // An existing key: restate its value cell, minting one if it had none.
    const auto valCell = step(arena, *keyCell, core_.dims().values);
    if (valCell) {
      core_.writeValue(*valCell, 0, std::nullopt, val);
    } else {
      zigzag::expectWritten(
          arena.link(*keyCell, core_.dims().values, false, valueCell(val)));
    }
    return;
  }

  // A fresh key-value pair onto the tail of the key rank.
  const CellRef keyCell = arena.makeCell(key);
  zigzag::expectWritten(
      arena.link(keyCell, core_.dims().values, false, valueCell(val)));
  zigzag::expectWritten(arena.link(rankTail(arena, mapRoot, core_.dims().vars),
                                   core_.dims().vars, false, keyCell));
}

std::optional<CellValue> VortexStdLib::mapGet(CellRef mapRoot,
                                              std::string_view key) const {
  if (mapRoot == noCell) return std::nullopt;
  return mapKeyCell(mapRoot, key)
      .and_then(hop(core_.arena(), core_.dims().values))
      .transform(
          [this](const CellRef cell) { return core_.render(cell).value(); });
}

bool VortexStdLib::mapHas(CellRef mapRoot, std::string_view key) const {
  return mapGet(mapRoot, key).has_value();
}

std::vector<std::string> VortexStdLib::mapKeys(CellRef mapRoot) const {
  return rankAfter(core_.arena(), mapRoot, core_.dims().vars) |
         std::views::transform([this](const CellRef cell) {
           return core_.arena().textOf(cell);
         }) |
         std::ranges::to<std::vector>();
}

GridResult VortexStdLib::createGrid(std::size_t rows, std::size_t cols,
                                    DimRef dRow, DimRef dCol,
                                    const CellValue &initVal) {
  if (rows == 0 || cols == 0) {
    return GridResult{.head = std::nullopt, .rows = rows, .cols = cols};
  }
  std::vector<std::vector<CellRef>> grid(rows,
                                         std::vector<CellRef>(cols, noCell));

  for (std::size_t r = 0; r < rows; ++r) {
    for (std::size_t c = 0; c < cols; ++c) {
      grid[r][c] = core_.arena().makeCell();
      core_.writeValue(grid[r][c], 0, std::nullopt, initVal);
    }
  }

  // Link horizontally on dCol
  for (std::size_t r = 0; r < rows; ++r) {
    for (std::size_t c = 0; c + 1 < cols; ++c) {
      zigzag::expectWritten(
          core_.arena().link(grid[r][c], dCol, DimVector::POS, grid[r][c + 1]));
    }
  }

  // Link vertically on dRow
  for (std::size_t r = 0; r + 1 < rows; ++r) {
    for (std::size_t c = 0; c < cols; ++c) {
      zigzag::expectWritten(
          core_.arena().link(grid[r][c], dRow, DimVector::POS, grid[r + 1][c]));
    }
  }

  return GridResult{.head = grid[0][0], .rows = rows, .cols = cols};
}

std::optional<CellValue> VortexStdLib::getGrid(CellRef gridRoot, std::size_t r,
                                               std::size_t c, DimRef dRow,
                                               DimRef dCol) const {
  return gridCell(gridRoot, r, c, dRow, dCol)
      .transform(
          [this](const CellRef cell) { return core_.render(cell).value(); });
}

void VortexStdLib::setGrid(CellRef gridRoot, std::size_t r, std::size_t c,
                           DimRef dRow, DimRef dCol, const CellValue &val) {
  if (const auto cell = gridCell(gridRoot, r, c, dRow, dCol)) {
    core_.writeValue(*cell, 0, std::nullopt, val);
  }
}

std::optional<CellRef> VortexStdLib::gridCell(const CellRef gridRoot,
                                              const std::size_t r,
                                              const std::size_t c,
                                              const DimRef dRow,
                                              const DimRef dCol) const {
  return hops(core_.arena(), gridRoot, dRow, r)
      .and_then(
          [&](const CellRef row) { return hops(core_.arena(), row, dCol, c); });
}

CellRef VortexStdLib::valueCell(const CellValue &val) {
  const CellRef cell = core_.arena().makeCell();
  core_.writeValue(cell, 0, std::nullopt, val);
  return cell;
}

CellRef VortexStdLib::copyValueCell(const CellRef source) {
  // Typed bits copy as bits (R6); anything else copies as its rendering.
  auto &arena = core_.arena();
  const auto scalar =
      arena.asDouble(source)
          .transform([&](const double d) { return arena.makeScalarCell(d); })
          .or_else([&] {
            return arena.asInt64(source).transform(
                [&](const std::int64_t n) { return arena.makeScalarCell(n); });
          })
          .or_else([&] {
            return arena.asBool(source).transform(
                [&](const bool b) { return arena.makeScalarCell(b); });
          });
  return scalar ? *scalar : valueCell(core_.render(source).value());
}

DimRef VortexStdLib::listDim(const std::optional<DimRef> dim) const noexcept {
  return dim.value_or(core_.dims().step);
}

std::optional<CellRef>
VortexStdLib::mapKeyCell(const CellRef mapRoot,
                         const std::string_view key) const {
  return firstOf(rankAfter(core_.arena(), mapRoot, core_.dims().vars) |
                 std::views::filter([&](const CellRef cell) {
                   return core_.arena().textOf(cell) == key;
                 }));
}

// -- Module 6: std:math -------------------------------------------------------
CellValue VortexStdLib::mathAbs(const CellValue &x) {
  if (std::holds_alternative<double>(x)) {
    return std::abs(std::get<double>(x));
  }
  std::int64_t v = requireInteger(x);
  return v < 0 ? -v : v;
}

CellValue VortexStdLib::mathMin(const CellValue &a, const CellValue &b) {
  if (std::holds_alternative<double>(a) || std::holds_alternative<double>(b)) {
    return std::min(requireReal(a), requireReal(b));
  }
  return std::min(requireInteger(a), requireInteger(b));
}

CellValue VortexStdLib::mathMax(const CellValue &a, const CellValue &b) {
  if (std::holds_alternative<double>(a) || std::holds_alternative<double>(b)) {
    return std::max(requireReal(a), requireReal(b));
  }
  return std::max(requireInteger(a), requireInteger(b));
}

CellValue VortexStdLib::mathClamp(const CellValue &x, const CellValue &lo,
                                  const CellValue &hi) {
  if (std::holds_alternative<double>(x) || std::holds_alternative<double>(lo) ||
      std::holds_alternative<double>(hi)) {
    return std::clamp(requireReal(x), requireReal(lo), requireReal(hi));
  }
  return std::clamp(requireInteger(x), requireInteger(lo), requireInteger(hi));
}

std::int64_t VortexStdLib::mathGcd(std::int64_t a, std::int64_t b) {
  return std::gcd(a, b);
}

std::int64_t VortexStdLib::mathLcm(std::int64_t a, std::int64_t b) {
  return std::lcm(a, b);
}

double VortexStdLib::mathPow(double base, double exp) {
  return std::pow(base, exp);
}

double VortexStdLib::mathSqrt(double x) { return std::sqrt(x); }

// -- Module 7: std:string -----------------------------------------------------
std::string VortexStdLib::strToUpper(std::string_view s) {
  std::string res(s);
  for (char &c : res) {
    c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
  }
  return res;
}

std::string VortexStdLib::strToLower(std::string_view s) {
  std::string res(s);
  for (char &c : res) {
    c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  }
  return res;
}

bool VortexStdLib::strStartsWith(std::string_view s, std::string_view prefix) {
  return s.starts_with(prefix);
}

bool VortexStdLib::strEndsWith(std::string_view s, std::string_view suffix) {
  return s.ends_with(suffix);
}

std::vector<std::string> VortexStdLib::strSplit(std::string_view s,
                                                std::string_view delim) {
  std::vector<std::string> parts;
  if (delim.empty()) {
    parts.emplace_back(s);
    return parts;
  }
  std::size_t start = 0;
  while (start < s.size()) {
    auto pos = s.find(delim, start);
    if (pos == std::string_view::npos) {
      parts.emplace_back(s.substr(start));
      break;
    }
    parts.emplace_back(s.substr(start, pos - start));
    start = pos + delim.size();
  }
  return parts;
}

std::string VortexStdLib::strJoin(const std::vector<std::string> &parts,
                                  std::string_view delim) {
  std::string res;
  for (std::size_t i = 0; i < parts.size(); ++i) {
    if (i > 0) res += delim;
    res += parts[i];
  }
  return res;
}

std::string VortexStdLib::strTrim(std::string_view s) {
  auto start = s.find_first_not_of(" \t\n\r");
  if (start == std::string_view::npos) return "";
  auto end = s.find_last_not_of(" \t\n\r");
  return std::string(s.substr(start, end - start + 1));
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

  // Host-driven routines: the synchronous forms of the control structures
  // the compiler emits inline, dispatched by routine cell inside call() --
  // the same registry as the array and zigzag routines. Their operand cells
  // carry entry-op and result-cell refs as CellReference values.
  const auto hostRoutine =
      [this, &mod](std::string_view symbol, RoutineKind kind,
                   std::initializer_list<CellRef> ins, CellRef outCell) {
        CellRef op = mintRoutine(kind);
        for (const CellRef in : ins) {
          core_.bindInput(op, in);
        }
        core_.bindOutput(op, outCell);
        routineBindings_[op] = {.inputParams  = std::vector<CellRef>(ins),
                                .outputParams = {outCell}};
        exportTo(mod, symbol, op);
      };

  // every: genEntry, genOut, halt -> list of every produce.
  hostRoutine("every", RoutineKind::GoalEvery,
              {operand(), operand(), operand()}, operand());
  // bang: !x -- head, dim -> list of element refs (eager rank walk).
  hostRoutine("bang", RoutineKind::GoalBang, {operand(), operand()}, operand());
  // if: condEntry, condOut, thenEntry, thenOut, elseEntry, elseOut, halt.
  hostRoutine("if", RoutineKind::GoalIf,
              {operand(), operand(), operand(), operand(), operand(), operand(),
               operand()},
              operand());
  // while/until: condEntry, condOut, bodyEntry, bodyOut, halt -> iteration
  // count.
  hostRoutine("while", RoutineKind::GoalWhile,
              {operand(), operand(), operand(), operand(), operand()},
              operand());
  hostRoutine("until", RoutineKind::GoalUntil,
              {operand(), operand(), operand(), operand(), operand()},
              operand());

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

std::optional<CellValue>
VortexStdLib::goalBoundedFirst(const CellRef entryOp,
                               const std::optional<CellRef> outCell,
                               const CellRef haltOp) {
  if (entryOp == noCell || !core_.arena().contains(entryOp)) {
    return std::nullopt;
  }
  const std::size_t base = vm_.choiceDepth();
  const CellRef cursor   = vm_.spawnCursor(entryOp, "goal.bounded");
  vm_.pushChoicePoint(cursor, goalSentinel_);
  const auto res = vm_.run(cursor);
  if (res.success && vm_.getCursorOpcode(cursor) == haltOp) {
    const CellValue v =
        outCell ? core_.render(*outCell).value() : CellValue{true};
    // Bounded evaluation commits its first result: the choice points are
    // discarded and the produce write stands (spec section 4.4).
    vm_.cut(base);
    vm_.setCursorOpcode(cursor, std::nullopt);
    return v;
  }
  while (vm_.choiceDepth() > base && vm_.backtrack(cursor)) {
  }
  vm_.setCursorOpcode(cursor, std::nullopt);
  return std::nullopt;
}

std::vector<CellValue>
VortexStdLib::goalResults(const CellRef entryOp,
                          const std::optional<CellRef> outCell,
                          const CellRef haltOp) {
  std::vector<CellValue> results;
  if (entryOp == noCell || !core_.arena().contains(entryOp)) {
    return results;
  }
  const std::size_t base = vm_.choiceDepth();
  const CellRef cursor   = vm_.spawnCursor(entryOp, "goal.every");
  vm_.pushChoicePoint(cursor, goalSentinel_);
  for (;;) {
    const auto res = vm_.run(cursor);
    if (!res.success) {
      break;
    }
    const auto pc = vm_.getCursorOpcode(cursor);
    if (!pc || *pc == goalSentinel_ || *pc != haltOp) {
      break; // drained to the sentinel, or finished without producing
    }
    results.push_back(outCell ? core_.render(*outCell).value()
                              : CellValue{true});
    // Resume: land on the shared #Fail, which backtracks into the next
    // alternative -- or onto the sentinel when the generator is dry.
    vm_.setCursorOpcode(cursor, goalFail_);
  }
  while (vm_.choiceDepth() > base && vm_.backtrack(cursor)) {
  }
  vm_.setCursorOpcode(cursor, std::nullopt);
  return results;
}

std::span<const CellRef>
VortexStdLib::routineInputs(const CellRef entryOp) const {
  const auto it = routineBindings_.find(entryOp);
  return it == routineBindings_.end()
             ? std::span<const CellRef>{}
             : std::span<const CellRef>{it->second.inputParams};
}

std::span<const CellRef>
VortexStdLib::routineOutputs(const CellRef entryOp) const {
  const auto it = routineBindings_.find(entryOp);
  return it == routineBindings_.end()
             ? std::span<const CellRef>{}
             : std::span<const CellRef>{it->second.outputParams};
}

std::optional<CellRef> VortexStdLib::scanPush(const CellRef subject) {
  if (!core_.arena().contains(subject)) {
    return std::nullopt;
  }
  // &pos is 1-based; appended at the tail, so the posward-most cursor is
  // the current one (spec section 6.1).
  const CellRef cursor =
      core_.arena().makeScalarCell(static_cast<std::int64_t>(1));
  zigzag::expectWritten(core_.arena().link(
      zigzag::rankTail(core_.arena(), core_.home(), scanDim_), scanDim_,
      DimVector::POS, cursor));
  zigzag::expectWritten(
      core_.arena().link(cursor, core_.dims().grab, DimVector::POS, subject));
  return cursor;
}

void VortexStdLib::scanPop(const CellRef cursor) {
  if (cursor == noCell || !core_.arena().contains(cursor)) {
    return;
  }
  const auto prev =
      zigzag::step(core_.arena(), cursor, scanDim_, DimVector::NEG);
  const auto next =
      zigzag::step(core_.arena(), cursor, scanDim_, DimVector::POS);
  zigzag::expectWritten(core_.arena().unlink(cursor, scanDim_, DimVector::NEG));
  zigzag::expectWritten(core_.arena().unlink(cursor, scanDim_, DimVector::POS));
  // Heal the gap so the enclosing scan's cursor is reachable again.
  if (prev.has_value() && next.has_value()) {
    zigzag::expectWritten(
        core_.arena().link(*prev, scanDim_, DimVector::POS, *next));
  }
}

std::optional<CellRef> VortexStdLib::scanCursor() const {
  const CellRef tail = zigzag::rankTail(core_.arena(), core_.home(), scanDim_);
  return tail != core_.home() ? std::optional<CellRef>{tail} : std::nullopt;
}

std::optional<CellRef> VortexStdLib::scanSubject() const {
  return scanCursor().and_then(zigzag::hop(core_.arena(), core_.dims().grab));
}

std::optional<std::int64_t> VortexStdLib::scanPos() const {
  return scanCursor().and_then(
      [this](const CellRef cursor) { return core_.arena().asInt64(cursor); });
}

bool VortexStdLib::scanSetPos(const std::int64_t pos) {
  return scanCursor()
      .and_then([this, pos](const CellRef cursor) {
        // Trailed under any live mark taken inside the scan, so an
        // inner #Fail restores &pos for free (spec section 6.2).
        return core_.writeValue(cursor, 0, std::nullopt, pos);
      })
      .has_value();
}

void VortexStdLib::buildArrayModule(abi::ModuleInstaller &mod) {
  // iota: n, dim -> head
  {
    CellRef inN     = core_.arena().makeCell();
    CellRef inDim   = core_.arena().makeCell();
    CellRef outHead = core_.arena().makeCell();
    CellRef op      = mintRoutine(RoutineKind::ArrayIota);
    core_.bindInput(op, inN);
    core_.bindInput(op, inDim);
    core_.bindOutput(op, outHead);
    routineBindings_[op] = {.inputParams  = {inN, inDim},
                            .outputParams = {outHead}};
    exportTo(mod, "iota", op);
  }

  // shape: origin, dim -> shape
  {
    CellRef inOrigin = core_.arena().makeCell();
    CellRef inDim    = core_.arena().makeCell();
    CellRef outShape = core_.arena().makeCell();
    CellRef op       = vm_.mintOpcode(OpcodeKind::Nop, "#ARRAY_SHAPE");
    core_.bindInput(op, inOrigin);
    core_.bindInput(op, inDim);
    core_.bindOutput(op, outShape);
    routineBindings_[op] = {.inputParams  = {inOrigin, inDim},
                            .outputParams = {outShape}};
    exportTo(mod, "shape", op);
  }

  // take: origin, dim, count -> head
  {
    CellRef inOrigin = core_.arena().makeCell();
    CellRef inDim    = core_.arena().makeCell();
    CellRef inCount  = core_.arena().makeCell();
    CellRef outHead  = core_.arena().makeCell();
    CellRef op       = mintRoutine(RoutineKind::ArrayTake);
    core_.bindInput(op, inOrigin);
    core_.bindInput(op, inDim);
    core_.bindInput(op, inCount);
    core_.bindOutput(op, outHead);
    routineBindings_[op] = {.inputParams  = {inOrigin, inDim, inCount},
                            .outputParams = {outHead}};
    exportTo(mod, "take", op);
  }

  // drop: origin, dim, count -> head
  {
    CellRef inOrigin = core_.arena().makeCell();
    CellRef inDim    = core_.arena().makeCell();
    CellRef inCount  = core_.arena().makeCell();
    CellRef outHead  = core_.arena().makeCell();
    CellRef op       = mintRoutine(RoutineKind::ArrayDrop);
    core_.bindInput(op, inOrigin);
    core_.bindInput(op, inDim);
    core_.bindInput(op, inCount);
    core_.bindOutput(op, outHead);
    routineBindings_[op] = {.inputParams  = {inOrigin, inDim, inCount},
                            .outputParams = {outHead}};
    exportTo(mod, "drop", op);
  }

  // reverse: origin, dim -> head
  {
    CellRef inOrigin = core_.arena().makeCell();
    CellRef inDim    = core_.arena().makeCell();
    CellRef outHead  = core_.arena().makeCell();
    CellRef op       = mintRoutine(RoutineKind::ArrayReverse);
    core_.bindInput(op, inOrigin);
    core_.bindInput(op, inDim);
    core_.bindOutput(op, outHead);
    routineBindings_[op] = {.inputParams  = {inOrigin, inDim},
                            .outputParams = {outHead}};
    exportTo(mod, "reverse", op);
  }

  // tally: origin, dim -> count
  {
    CellRef inOrigin = core_.arena().makeCell();
    CellRef inDim    = core_.arena().makeCell();
    CellRef outCount = core_.arena().makeCell();
    CellRef op       = mintRoutine(RoutineKind::ArrayTally);
    core_.bindInput(op, inOrigin);
    core_.bindInput(op, inDim);
    core_.bindOutput(op, outCount);
    routineBindings_[op] = {.inputParams  = {inOrigin, inDim},
                            .outputParams = {outCount}};
    exportTo(mod, "tally", op);
  }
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

// -- Module 9: sys:array ----------------------------------------------------
std::optional<CellRef> VortexStdLib::arrayIota(std::size_t n,
                                               std::optional<DimRef> dim,
                                               std::optional<CellRef> origin) {
  if (origin && !core_.arena().contains(*origin)) {
    throw std::invalid_argument("arrayIota origin is not in the arena");
  }
  if (n == 0) {
    return std::nullopt;
  }
  DimRef linkDim = dim.value_or(core_.dims().step);
  CellRef head{};
  if (origin) {
    head = *origin;
  } else {
    head = core_.arena().makeScalarCell(static_cast<std::int64_t>(1));
  }
  CellRef prev = head;
  for (std::size_t i = 1; i < n; ++i) {
    CellRef next =
        core_.arena().makeScalarCell(static_cast<std::int64_t>(i + 1));
    zigzag::expectWritten(
        core_.arena().link(prev, linkDim, DimVector::POS, next));
    prev = next;
  }
  return head;
}

std::optional<std::vector<std::size_t>>
VortexStdLib::arrayShape(CellRef origin, std::span<const DimRef> dims) const {
  if (origin == noCell || !core_.arena().contains(origin)) {
    return std::nullopt;
  }
  if (dims.empty()) {
    const auto tally = arrayTally(origin, core_.dims().step);
    if (!tally) return std::nullopt;
    return std::vector<std::size_t>{*tally};
  }
  const auto held = [this](const CellRef cell) {
    return core_.arena().contains(cell);
  };
  return dims | std::views::transform([&](const DimRef d) {
           return static_cast<std::size_t>(std::ranges::distance(
               rank(core_.arena(), origin, d) | std::views::take_while(held)));
         }) |
         std::ranges::to<std::vector>();
}

std::optional<CellRef> VortexStdLib::arrayTake(CellRef origin, DimRef dim,
                                               std::size_t count) {
  if (!core_.arena().contains(origin)) {
    throw std::invalid_argument("arrayTake origin is not in the arena");
  }
  if (count == 0) {
    return std::nullopt;
  }
  const DimRef linkDim = listDim(dim);
  return chainCells(core_.arena(),
                    rank(core_.arena(), origin, linkDim) |
                        std::views::take(count) |
                        std::views::transform([this](const CellRef cell) {
                          return copyValueCell(cell);
                        }) |
                        std::ranges::to<std::vector>(),
                    linkDim);
}

std::optional<CellRef> VortexStdLib::arrayDrop(CellRef origin, DimRef dim,
                                               std::size_t count) {
  if (!core_.arena().contains(origin)) {
    throw std::invalid_argument("arrayDrop origin is not in the arena");
  }
  return hops(core_.arena(), origin, listDim(dim), count);
}

std::optional<CellRef> VortexStdLib::arrayReverse(CellRef origin, DimRef dim) {
  if (!core_.arena().contains(origin)) {
    throw std::invalid_argument("arrayReverse origin is not in the arena");
  }
  const DimRef linkDim = listDim(dim);
  // Collected first: a rank is a forward range, and reverse needs both ends.
  const auto cells =
      rank(core_.arena(), origin, linkDim) | std::ranges::to<std::vector>();
  return chainCells(core_.arena(),
                    cells | std::views::reverse |
                        std::views::transform([this](const CellRef cell) {
                          return copyValueCell(cell);
                        }) |
                        std::ranges::to<std::vector>(),
                    linkDim);
}

std::optional<std::size_t> VortexStdLib::arrayTally(CellRef origin,
                                                    DimRef dim) const {
  if (origin == noCell || !core_.arena().contains(origin)) {
    return std::nullopt;
  }
  return static_cast<std::size_t>(
      std::ranges::distance(rank(core_.arena(), origin, listDim(dim))));
}

void VortexStdLib::buildZigzagModule(abi::ModuleInstaller &mod) {
  // step: cursor, dim, dir -> next
  {
    CellRef cursor = core_.arena().makeCell();
    CellRef dim    = core_.arena().makeCell();
    CellRef dir    = core_.arena().makeCell();
    CellRef out    = core_.arena().makeCell();
    CellRef op     = mintRoutine(RoutineKind::ZzStep);
    core_.bindInput(op, cursor);
    core_.bindInput(op, dim);
    core_.bindInput(op, dir);
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams  = {cursor, dim, dir},
                            .outputParams = {out}};
    exportTo(mod, "step", op);
  }

  // insert: cursor, dim, dir, text -> fresh
  {
    CellRef cursor = core_.arena().makeCell();
    CellRef dim    = core_.arena().makeCell();
    CellRef dir    = core_.arena().makeCell();
    CellRef text   = core_.arena().makeCell();
    CellRef out    = core_.arena().makeCell();
    CellRef op     = mintRoutine(RoutineKind::ZzInsert);
    core_.bindInput(op, cursor);
    core_.bindInput(op, dim);
    core_.bindInput(op, dir);
    core_.bindInput(op, text);
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams  = {cursor, dim, dir, text},
                            .outputParams = {out}};
    exportTo(mod, "insert", op);
  }

  // unlink: cursor, dim, dir -> old
  {
    CellRef cursor = core_.arena().makeCell();
    CellRef dim    = core_.arena().makeCell();
    CellRef dir    = core_.arena().makeCell();
    CellRef out    = core_.arena().makeCell();
    CellRef op     = mintRoutine(RoutineKind::ZzUnlink);
    core_.bindInput(op, cursor);
    core_.bindInput(op, dim);
    core_.bindInput(op, dir);
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams  = {cursor, dim, dir},
                            .outputParams = {out}};
    exportTo(mod, "unlink", op);
  }

  // link: cellA, cellB, dim, dir -> cellB
  {
    CellRef cellA = core_.arena().makeCell();
    CellRef cellB = core_.arena().makeCell();
    CellRef dim   = core_.arena().makeCell();
    CellRef dir   = core_.arena().makeCell();
    CellRef out   = core_.arena().makeCell();
    CellRef op    = mintRoutine(RoutineKind::ZzLink);
    core_.bindInput(op, cellA);
    core_.bindInput(op, cellB);
    core_.bindInput(op, dim);
    core_.bindInput(op, dir);
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams  = {cellA, cellB, dim, dir},
                            .outputParams = {out}};
    exportTo(mod, "link", op);
  }

  // delete: cell -> cell
  {
    CellRef cell = core_.arena().makeCell();
    CellRef out  = core_.arena().makeCell();
    CellRef op   = mintRoutine(RoutineKind::ZzDelete);
    core_.bindInput(op, cell);
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams = {cell}, .outputParams = {out}};
    exportTo(mod, "delete", op);
  }

  // clone_to_chain: symbolOp, targetCell -> clone
  {
    CellRef sym = core_.arena().makeCell();
    CellRef tgt = core_.arena().makeCell();
    CellRef out = core_.arena().makeCell();
    CellRef op  = mintRoutine(RoutineKind::ZzCloneChain);
    core_.bindInput(op, sym);
    core_.bindInput(op, tgt);
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams = {sym, tgt}, .outputParams = {out}};
    exportTo(mod, "clone_to_chain", op);
  }

  // duplicate: cell -> clone (#ZZ_DUPLICATE)
  {
    CellRef cell = core_.arena().makeCell();
    CellRef out  = core_.arena().makeCell();
    CellRef op   = mintRoutine(RoutineKind::ZzDuplicate);
    core_.bindInput(op, cell);
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams = {cell}, .outputParams = {out}};
    exportTo(mod, "duplicate", op);
  }

  constexpr std::pair<std::string_view, std::string_view> kExtraZzActions[] = {
      {"rasterize_print", "#ZZ_RASTERIZE_PRINT"},
      {"export_link_package", "#ZZ_EXPORT_LINK_PACKAGE"},
      {"insert_cell_x_pos", "#ZZ_INSERT_CELL_X_POS"},
      {"insert_cell_x_neg", "#ZZ_INSERT_CELL_X_NEG"},
      {"insert_cell_y_pos", "#ZZ_INSERT_CELL_Y_POS"},
      {"insert_cell_y_neg", "#ZZ_INSERT_CELL_Y_NEG"},
      {"unlink_x_pos", "#ZZ_UNLINK_X_POS"},
      {"unlink_x_neg", "#ZZ_UNLINK_X_NEG"},
      {"delete_focus_cell", "#ZZ_DELETE_FOCUS_CELL"},
      {"delete_focus_cell_bksp", "#ZZ_DELETE_FOCUS_CELL_BKSP"},
      {"save_store", "#ZZ_SAVE_STORE"},
      {"zigzag_duplicate_cell", "#ZZ_ZZ_DUPLICATE_CELL"},
      {"zigzag_save_store", "#ZZ_ZZ_SAVE_STORE"},
  };
  for (const auto &[name, opcode] : kExtraZzActions) {
    CellRef out = core_.arena().makeCell();
    CellRef op  = vm_.mintOpcode(OpcodeKind::Nop, opcode);
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams = {}, .outputParams = {out}};
    exportTo(mod, name, op);
  }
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

void VortexStdLib::buildNavModule(abi::ModuleInstaller &mod) {
  // hop_head: cursor, dim -> head (#NAV_HOP_HEAD)
  {
    CellRef cursor = core_.arena().makeCell();
    CellRef dim    = core_.arena().makeCell();
    CellRef out    = core_.arena().makeCell();
    CellRef op     = mintRoutine(RoutineKind::NavHopHead);
    core_.bindInput(op, cursor);
    core_.bindInput(op, dim);
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams  = {cursor, dim},
                            .outputParams = {out}};
    exportTo(mod, "hop_head", op);
  }

  // hop_tail: cursor, dim -> tail (#NAV_HOP_TAIL)
  {
    CellRef cursor = core_.arena().makeCell();
    CellRef dim    = core_.arena().makeCell();
    CellRef out    = core_.arena().makeCell();
    CellRef op     = mintRoutine(RoutineKind::NavHopTail);
    core_.bindInput(op, cursor);
    core_.bindInput(op, dim);
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams  = {cursor, dim},
                            .outputParams = {out}};
    exportTo(mod, "hop_tail", op);
  }

  // jump_home: -> home (#NAV_JUMP_HOME)
  {
    CellRef out = core_.arena().makeCell();
    CellRef op  = mintRoutine(RoutineKind::NavJumpHome);
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams = {}, .outputParams = {out}};
    exportTo(mod, "jump_home", op);
  }
}

std::optional<CellRef> VortexStdLib::zzStep(std::optional<CellRef> cursor,
                                            DimRef dim, DimVector dir) {
  if (!cursor || *cursor == noCell || !core_.arena().contains(*cursor)) {
    return std::nullopt;
  }
  auto res = core_.readLink(*cursor, dim, dir);
  return res;
}

std::optional<CellRef> VortexStdLib::zzInsert(CellRef cursor, DimRef dim,
                                              DimVector dir,
                                              std::string_view text) {
  if (cursor == noCell || !core_.arena().contains(cursor)) {
    return std::nullopt;
  }
  return core_.newCell(cursor, dim, dir, std::string(text));
}

std::optional<CellRef> VortexStdLib::zzUnlink(CellRef cursor, DimRef dim,
                                              DimVector dir) {
  if (cursor == noCell || !core_.arena().contains(cursor)) {
    return std::nullopt;
  }
  return core_.breakLink(cursor, dim, dir);
}

std::optional<CellRef> VortexStdLib::zzLink(CellRef cellA, CellRef cellB,
                                            DimRef dim, DimVector dir) {
  if (cellA == noCell || !core_.arena().contains(cellA) || cellB == noCell ||
      !core_.arena().contains(cellB)) {
    return std::nullopt;
  }
  return core_.setLink(cellA, dim, dir, cellB);
}

std::optional<CellRef> VortexStdLib::zzDelete(CellRef cell) {
  if (cell == noCell || !core_.arena().contains(cell)) {
    return std::nullopt;
  }
  auto dims = core_.arena().dimensionsOf(cell);
  for (const auto &dLink : dims) {
    if (dLink.pos != noCell) {
      core_.breakLink(cell, dLink.dim, DimVector::POS);
    }
    if (dLink.neg != noCell) {
      core_.breakLink(cell, dLink.dim, DimVector::NEG);
    }
  }
  return cell;
}

std::optional<CellRef> VortexStdLib::zzCloneToChain(CellRef symbolOp,
                                                    CellRef targetCell) {
  if (symbolOp == noCell || !core_.arena().contains(symbolOp) ||
      targetCell == noCell || !core_.arena().contains(targetCell)) {
    return std::nullopt;
  }
  CellRef clone = core_.arena().makeCell();
  zigzag::expectWritten(
      core_.arena().link(symbolOp, core_.dims().clone, DimVector::POS, clone));
  zigzag::expectWritten(
      core_.arena().link(targetCell, core_.dims().spin, DimVector::POS, clone));
  return clone;
}

std::size_t VortexStdLib::gcSweep() { return core_.collectGarbage(); }

std::optional<CellRef> VortexStdLib::zzDuplicate(CellRef cell) {
  if (cell == noCell || !core_.arena().contains(cell)) {
    return std::nullopt;
  }
  std::string text = core_.arena().textOf(cell);
  CellRef dup      = core_.arena().makeCell(text);
  auto vk          = core_.arena().valueKindOf(cell);
  if (vk != xanadu::ValueKind::None) {
    if (auto d = core_.arena().asDouble(cell)) {
      zigzag::expectWritten(core_.arena().setValueBits(
          dup, vk, std::bit_cast<std::uint64_t>(*d)));
    } else if (auto i = core_.arena().asInt64(cell)) {
      zigzag::expectWritten(
          core_.arena().setValueBits(dup, vk, static_cast<std::uint64_t>(*i)));
    } else if (auto b = core_.arena().asBool(cell)) {
      zigzag::expectWritten(
          core_.arena().setValueBits(dup, vk, *b ? 1ULL : 0ULL));
    }
  }
  core_.setLink(cell, core_.dims().clone, DimVector::POS, dup);
  return dup;
}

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

std::optional<CellRef> VortexStdLib::hopHead(CellRef cursor, DimRef dim) {
  if (cursor == noCell || !core_.arena().contains(cursor) || dim == noCell) {
    return std::nullopt;
  }
  return rankTail(core_.arena(), cursor, dim, DimVector::NEG);
}

std::optional<CellRef> VortexStdLib::hopTail(CellRef cursor, DimRef dim) {
  if (cursor == noCell || !core_.arena().contains(cursor) || dim == noCell) {
    return std::nullopt;
  }
  return rankTail(core_.arena(), cursor, dim, DimVector::POS);
}

CellRef VortexStdLib::jumpHome() const noexcept { return core_.home(); }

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

CellRef VortexStdLib::bridgeDocText(const xanadu::Store &store) {
  auto ver        = store.allVersions().empty() ? xanadu::MicroversionId{}
                                                : store.primaryCurrentVersion();
  std::string txt = store.textOf(ver);
  return core_.arena().makeCell(txt);
}

CellRef VortexStdLib::bridgeStoreVersion(const xanadu::Store &store) {
  auto ver = store.allVersions().empty() ? xanadu::MicroversionId{}
                                         : store.primaryCurrentVersion();
  return core_.arena().makeCell(ver.str());
}

bool VortexStdLib::bridgeCellToDoc(xanadu::Store &store, CellRef cell,
                                   std::uint32_t docOffset) {
  if (cell == noCell || !core_.arena().contains(cell)) {
    return false;
  }
  std::string text = core_.arena().textOf(cell);
  auto parent      = store.allVersions().empty() ? xanadu::MicroversionId{}
                                                 : store.primaryCurrentVersion();
  auto newVer      = store.insert(parent, docOffset, text);
  store.repointCurrentVersion(newVer);
  return true;
}

CellRef VortexStdLib::bridgeDocToCell(xanadu::Store &store,
                                      std::uint32_t docOffset,
                                      std::uint32_t length) {
  auto ver            = store.allVersions().empty() ? xanadu::MicroversionId{}
                                                    : store.primaryCurrentVersion();
  std::string docText = store.textOf(ver);
  if (docOffset >= docText.size()) {
    return core_.arena().makeCell("");
  }
  std::string sub = docText.substr(docOffset, length);
  return core_.arena().makeCell(sub);
}

std::optional<xanadu::TranscopyrightDescriptor> VortexStdLib::bridgeCellRoyalty(
    const xanadu::ZigzagPresentationSurface &surface, const CellRef cell) {
  return surface.cellRoyalty(cell);
}

bool VortexStdLib::bridgeCellUnlock(xanadu::ZigzagPresentationSurface &surface,
                                    const CellRef cell) {
  return surface.unlockCell(cell);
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
