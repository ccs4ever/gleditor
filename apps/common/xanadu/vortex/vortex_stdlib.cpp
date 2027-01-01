/**
 * @file vortex_stdlib.cpp
 * @brief Implementation of Vortex Standard Library in Vortex.
 */
#include "common/xanadu/vortex/vortex_stdlib.hpp"
#include "gleditor/stdlib_compat.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <limits>
#include <numeric>
#include <ranges>
#include <sstream>
#include <stdexcept>
#include <tuple>
#include <unordered_set>

#include <gleditor/logging.hpp>

#include "common/xanadu/microversion.hpp"
#include "common/xanadu/relocation_marks.hpp"
#include "common/xanadu/spool_write.hpp"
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

using xanadu::MicroversionId;

namespace {

/// Link @p cells into one rank along @p dim and answer its optional head.
/// An empty vector is a valid empty collection, not an allocation failure.
std::optional<CellRef> chainCells(ArenaManifold &arena,
                                  const std::vector<CellRef> &cells,
                                  const DimRef dim) {
  for (const auto [from, to] : cells | gleditor::compat::views::pairwise) {
    zigzag::expectWritten(arena.link(from, dim, DimVector::POS, to));
  }
  return cells.empty() ? std::nullopt : std::optional<CellRef>{cells.front()};
}

/// Charge @p amount units of work fuel: the arena's consumeWork() spends one.
void chargeWork(const ArenaManifold &arena, const std::size_t amount) {
  for (std::size_t i = 0; i < amount; ++i) arena.consumeWork();
}

/// Total order over map keys: numbers by value across Int/Float, then by
/// variant kind, then within a kind (text lexically, references by cell).
int compareCellValues(const CellValue &a, const CellValue &b) {
  const auto number = [](const CellValue &v) -> std::optional<double> {
    if (const auto *i = std::get_if<std::int64_t>(&v))
      return static_cast<double>(*i);
    if (const auto *d = std::get_if<double>(&v)) return *d;
    return std::nullopt;
  };
  if (std::holds_alternative<std::int64_t>(a) &&
      std::holds_alternative<std::int64_t>(b)) {
    const auto va = std::get<std::int64_t>(a);
    const auto vb = std::get<std::int64_t>(b);
    return (va < vb) ? -1 : (va > vb ? 1 : 0);
  }
  const auto na = number(a);
  const auto nb = number(b);
  if (na && nb) return (*na < *nb) ? -1 : (*na > *nb ? 1 : 0);
  if (a.index() != b.index()) return a.index() < b.index() ? -1 : 1;
  if (const auto *sa = std::get_if<std::string>(&a))
    return sa->compare(std::get<std::string>(b));
  if (const auto *ba = std::get_if<bool>(&a)) {
    const bool bb = std::get<bool>(b);
    return (*ba < bb) ? -1 : (*ba > bb ? 1 : 0);
  }
  if (const auto *ra = std::get_if<CellReference>(&a)) {
    const auto rb = std::get<CellReference>(b).cell;
    return (ra->cell < rb) ? -1 : (ra->cell > rb ? 1 : 0);
  }
  return 0;
}

} // namespace

VortexStdLib::VortexStdLib(VortexCore &core, VortexVM &vm)
    : core_(core), vm_(vm),
      scanDim_(core.findOrMintDimension(scanDimensionName)),
      mapLeftDim_(core.findOrMintDimension("d.left")),
      mapRightDim_(core.findOrMintDimension("d.right")) {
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
  // which only a published copy has. The one rank of variables (d.vars) is
  // no content either: a copy joins it in an order of its own.
  const auto edgesOf = [&](const CellRef cell) {
    std::vector<std::tuple<DimRef, bool, CellRef>> out;
    for (const auto &edge : arena.dimensionsOf(cell)) {
      const auto name = arena.textOf(edge.dim);
      if (name == "d.dims" || name == "d.stdlib" || name == "d.symbols" ||
          name == "d.vars")
        continue;
      if (zigzag::present(edge.pos)) out.emplace_back(edge.dim, true, edge.pos);
      if (zigzag::present(edge.neg) &&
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
  // both copies have it.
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
                               const CellRef descriptor,
                               const std::string_view signature) {
  if (auto added = mod.addFrameExport(std::string{name}, descriptor, signature);
      !added)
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
constexpr std::array<InstallerModuleRow, 20> kInstallerModules{{
    {"std:contract",
     "e9b987bee0722a82bbbe67d5c83d4373e08e90d5a1865d7ad8620944bf9fe874"},
    {"std:pipeline",
     "574600b4d1067db1221549a7291fa91f0384168169eed587e63b9f9441cf10e5"},
    {"std:memoize",
     "423f86d7405e1e9ed26a9522f6f3be36090baf71a8df4e338d8e3fa97efc9957"},
    {"std:functional",
     "d57fe493331bc737d53ce452181dc6cfacd6af676b798fb7c1561bb8779147b5"},
    {"std:math",
     "1d0d30f135c126b7a8f05ec6ed7544715d24c0f02fddc4db196d014e33d608fd"},
    {"std:string",
     "07d9c61ebb80485938ec10beaab5e380118d91e0a77eed69e3c11dd45f94d542"},
    {"std:logic",
     "6ab384654873516ad7943f246e70f54defa6a9a914c3e12d924aa9b63f46acd0"},
    // std:goal weaves in after std:logic because its generators call
    // std:logic's #Choice/#Fail plumbing (vicon spec section 7.1).
    {"std:goal",
     "40817ba5aa1a55ab9d6b8088515e209be2e60fe4e43f2854f96bf3c53c92a108"},
    {"sys:array",
     "dcb315ab08692afe4ef6bee34e4471a48d2b5115a09dcb8dd57c46a56f9fd122"},
    {"std:list",
     "73fd8568778575f7234b68d77e723aa169d659bbf91b11839d187e9b270f22d2"},
    {"std:term",
     "5bb1a5a43ad79d3598f39421f1a887d9c6b4819e33471985e27949bd8a5632b7"},
    {"std:vql",
     "931faa1fb16c9f8909817159c10939557d9a8bb67200e1d00bdf194b1ed2fbbb"},
    {"std:zigzag",
     "472122eb2688f5815c09eb69ca411670e77c13ef254f4406064e27648c43a0fc"},
    {"std:gc",
     "7aa624fef1cb1ade0933f06177a780562220805049bee9563cd6ab0ef22b56ee"},
    {"std:nav",
     "7f3a7797d30f51c03be5fad054e7453d814c56c35d28c73c43f37bbb5d5eb04a"},
    {"std:shape",
     "6a2a90e05f31b0c6b60637c7195dc1e37515bfd8536cc67fd9154b4baf573754"},
    // The self-hosted compiler's host modules, appended so no earlier id moves.
    {"std:env",
     "bf6230ef31e69fecaf69d4d4a3775d207142c79e3ca098a4fe20c0d45be5655a"},
    {"std:io",
     "edf0b3f19e8e48fdd2b973d290effe667de28329bf5268cc86f8c9ae465e7a52"},
    {"std:map",
     "c6c4a40fc48f76f0999990f18f0f4ee32f0d27431decfa45db58391acd8fdc4b"},
    {"std:hypertime",
     "ee30107bd69c03a59fbb350a192f3df966e0974c0d8fb0f04fd33d08e7ee43e7"},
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
  buildTermModule(module("std:term"));
  buildQueryModule(module("std:vql"));
  buildZigzagModule(module("std:zigzag"));
  buildGCModule(module("std:gc"));
  buildNavModule(module("std:nav"));
  buildShapeModule(module("std:shape"));
  buildEnvModule(module("std:env"));
  buildIoModule(module("std:io"));
  buildMapModule(module("std:map"));
  buildHypertimeModule(module("std:hypertime"));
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
  // Export executable primitives; graph callers still supply their own call
  // ABI.
  for (const auto &[name, kind] : std::array{
           std::pair{"exp", OpcodeKind::Exp}, std::pair{"ln", OpcodeKind::Ln},
           std::pair{"sqrt", OpcodeKind::Sqrt}}) {
    const CellRef input  = core_.arena().makeScalarCell(0.0);
    const CellRef output = core_.arena().makeScalarCell(0.0);
    const CellRef op     = vm_.mintOpcode(kind, std::string("#MATH_") + name);
    core_.bindInput(op, input);
    core_.bindOutput(op, output);
    routineBindings_[op] = {.inputParams = {input}, .outputParams = {output}};
    exportTo(mod, name, op);
  }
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
VortexStdLib::runHostRoutine(const CellRef entry,
                             const std::span<const CellValue> args) {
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
  auto results = dispatchRoutine(*routine, args);
  if (results.empty()) return std::unexpected(HostRoutineRefusal::NoResult);
  return results;
}

std::vector<CellValue>
VortexStdLib::dispatchRoutine(const RoutineKind routine,
                              const std::span<const CellValue> args) {
  // A cell arrives and leaves as a CellReference; an integer that happens to
  // equal a cell's number names nothing, so an operand that is not a
  // reference reads as absent. A routine with no cell to answer gives
  // absentAnswer(), the absent answer the VM's own opcodes give, never a
  // number.
  const auto refArg = [&args](const std::size_t i) -> std::optional<CellRef> {
    if (i >= args.size()) return std::nullopt;
    const auto *ref = std::get_if<CellReference>(&args[i]);
    return nullptr == ref ? std::nullopt : std::optional<CellRef>{ref->cell};
  };
  const auto answer =
      [](const std::optional<CellRef> cell) -> std::vector<CellValue> {
    if (!cell) return {absentAnswer()};
    return {CellValue{CellReference{.cell = *cell}}};
  };
  switch (routine) {
  case RoutineKind::Acknowledge:
    return {static_cast<std::int64_t>(1)};
  case RoutineKind::GcSweep:
    return {static_cast<std::int64_t>(gcSweep())};
  // String scanning (P18.4): with two operands the first is the scanning
  // cursor and the second the value; with one, the current scan's cursor.
  // A scan that does not apply fails with no answer.
  case RoutineKind::GoalTab:
  case RoutineKind::GoalMove:
  case RoutineKind::GoalMatch:
  case RoutineKind::GoalFind:
  case RoutineKind::GoalUpto:
  case RoutineKind::GoalAny:
  case RoutineKind::GoalMany:
  case RoutineKind::GoalBal: {
    const bool explicitCursor =
        args.size() >= 2 && routine != RoutineKind::GoalBal;
    const auto cursor = explicitCursor ? refArg(0) : std::optional<CellRef>{};
    if (explicitCursor && !cursor) return {};
    const std::size_t at = explicitCursor ? 1 : 0;
    const auto text      = [&args](const std::size_t i) -> std::string {
      if (i >= args.size()) return {};
      const auto *str = std::get_if<std::string>(&args[i]);
      return nullptr == str ? std::string{} : *str;
    };
    const auto integer = [&args](const std::size_t i) -> std::int64_t {
      return i < args.size() ? requireInteger(args[i]) : 0;
    };
    const auto one = [](const auto &res) -> std::vector<CellValue> {
      if (!res) return {};
      return {CellValue{*res}};
    };
    const auto list = [&](const std::vector<std::int64_t> &matches)
        -> std::vector<CellValue> {
      std::vector<CellValue> items(matches.begin(), matches.end());
      return answer(createList(items));
    };
    switch (routine) {
    case RoutineKind::GoalTab:
      return one(scanTab(integer(at), cursor));
    case RoutineKind::GoalMove:
      return one(scanMove(integer(at), cursor));
    case RoutineKind::GoalMatch:
      return one(scanMatch(text(at), cursor));
    case RoutineKind::GoalFind:
      return list(scanFind(text(at), cursor));
    case RoutineKind::GoalUpto:
      return list(scanUpto(text(at), cursor));
    case RoutineKind::GoalAny:
      return one(scanAny(text(at), cursor));
    case RoutineKind::GoalMany:
      return one(scanMany(text(at), cursor));
    default: {
      const std::string open  = text(1);
      const std::string close = text(2);
      return list(scanBal(text(0), open.empty() ? "(" : open,
                          close.empty() ? ")" : close));
    }
    }
  }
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

// -- Module 5: std:collections ----------------------------------------------
std::optional<CellRef>
VortexStdLib::createList(const std::vector<CellValue> &items,
                         std::optional<DimRef> dim) {
  // Empty input is the structural nil, not a rendered "[]": the rank ops and
  // a user string "[]" must stay distinguishable.
  if (items.empty()) return core_.vlog().makeNil();
  return chainCells(core_.arena(),
                    items | std::views::transform([this](const CellValue &v) {
                      return valueCell(v);
                    }) | std::ranges::to<std::vector>(),
                    listDim(dim));
}

CellRef VortexStdLib::createTermList(const std::vector<CellValue> &items) {
  const auto cells = items | std::views::transform([this](const CellValue &v) {
                       return valueCell(v);
                     }) |
                     std::ranges::to<std::vector>();
  return makeList(std::span<const CellRef>{cells});
}

bool VortexStdLib::isEmptyList(CellRef cell) const {
  if (cell == core_.emptyListCell()) return true;
  if (!core_.arena().contains(cell)) return false;
  // A term is held through a reference cell (vortex_lazy's held result), and
  // a structural nil is such a term: follow the reference before asking, so a
  // list's empty answer is not read as the text "[]".
  if (const auto target = core_.referenceTarget(cell);
      target && *target != cell)
    return isEmptyList(*target);
  return core_.vlog().isNil(cell);
}

bool VortexStdLib::isConsCell(CellRef cell) const {
  if (!core_.arena().contains(cell)) return false;
  auto vlog          = core_.vlog();
  const CellRef term = vlog.deref(cell);
  const auto content = core_.render(term);
  return content && std::holds_alternative<std::string>(*content) &&
         std::get<std::string>(*content) == "." &&
         vlog.argumentsOf(term).size() == 2;
}

std::optional<std::vector<CellValue>>
VortexStdLib::termElements(CellRef head) const {
  auto vlog         = core_.vlog();
  const auto isTerm = [&](const CellRef cell, const std::string_view name) {
    const auto content = core_.render(cell);
    return content && std::holds_alternative<std::string>(*content) &&
           std::get<std::string>(*content) == name;
  };
  const auto isCons = [&](const CellRef cell) {
    return isTerm(cell, ".") && vlog.argumentsOf(cell).size() == 2;
  };
  if (!core_.arena().contains(head)) return std::nullopt;
  CellRef cursor = vlog.deref(head);
  if (isEmptyList(cursor)) return std::vector<CellValue>{};
  if (!isCons(cursor)) return std::nullopt;
  std::vector<CellValue> items;
  std::unordered_set<CellRef> seen;
  while (true) {
    if (isEmptyList(cursor)) return items;
    if (!isCons(cursor) || !seen.insert(cursor).second) return std::nullopt;
    const auto args    = vlog.argumentsOf(cursor);
    const CellRef each = vlog.deref(args[0]);
    // A nested list is the term itself, or the cell that references it.
    if (isCons(each) || isEmptyList(each))
      items.emplace_back(CellReference{each});
    else
      items.push_back(core_.render(each).value_or(CellValue{}));
    cursor = vlog.deref(args[1]);
  }
}

std::vector<CellValue>
VortexStdLib::rankElements(CellRef head, std::optional<DimRef> dim) const {
  // Three list shapes reach the list ops: VAgent's own lists are cons terms
  // (`createTermList`, ending in structural nil), the stdlib's lists head the
  // chain themselves (e0 -step→ e1…, `createList`/`pushBack`), and the
  // compiler's `[Cell]` and tuple literals hang a container head off the first
  // element — head -grab→ e0 then e0 -step→ e1… (`materialize`).
  // Normalize all of them to the rendered element vector. An open or cyclic
  // cons tail is not a list, so it yields no elements rather than a prefix.
  if (isEmptyList(head)) return {};
  if (auto terms = termElements(head)) return std::move(*terms);
  if (isConsCell(head)) return {};
  std::vector<CellValue> items;
  const auto grabbed = rank(core_.arena(), head, core_.dims().grab) |
                       std::views::drop(1) | std::ranges::to<std::vector>();
  if (!grabbed.empty()) {
    // Code fills a container's elements, which are its frame's in a frame.
    const CellRef first = grabbed.front();
    items.push_back(vm_.renderFrameCell(first).value_or(CellValue{}));
    for (const CellRef cell :
         rankAfter(core_.arena(), first, core_.dims().step))
      items.push_back(vm_.renderFrameCell(cell).value_or(CellValue{}));
  } else {
    items = listToVector(head, dim);
  }
  return items;
}

std::vector<CellValue>
VortexStdLib::listToVector(CellRef head, std::optional<DimRef> dim) const {
  // Structural nil has no rank. A user string "[]" does not have that role
  // marker, so it remains an ordinary one-element rank value.
  if (isEmptyList(head)) return {};
  if (isConsCell(head))
    return termElements(head).value_or(std::vector<CellValue>{});
  return rank(core_.arena(), head, listDim(dim)) |
         std::views::transform([this](const CellRef cell) {
           return core_.render(cell).value();
         }) |
         std::ranges::to<std::vector>();
}

void VortexStdLib::pushBack(CellRef head, const CellValue &val,
                            std::optional<DimRef> dim) {
  // Structural nil is immutable — appending to it awaits the copy-on-write
  // `++` lowering; mutating it would corrupt every `[]`.
  if (isEmptyList(head)) return;
  const DimRef linkDim = listDim(dim);
  zigzag::expectWritten(
      core_.arena().link(rankTail(core_.arena(), head, linkDim), linkDim,
                         DimVector::POS, valueCell(val)));
}

std::size_t VortexStdLib::listLength(CellRef head,
                                     std::optional<DimRef> dim) const {
  if (isEmptyList(head)) return 0;
  if (isConsCell(head))
    return termElements(head).value_or(std::vector<CellValue>{}).size();
  return static_cast<std::size_t>(
      std::ranges::distance(rank(core_.arena(), head, listDim(dim))));
}

CellRef VortexStdLib::createMap() { return core_.arena().makeCell("map"); }

// -- std:map AVL balancing (Track 1C) -----------------------------------------
//
// Node heights ride a +d.height link to an Int64 scalar — the same
// cell-graph encoding every other map payload uses, so promote/P39 treat
// them as ordinary cells. d.step is deliberately untouched by rotations:
// AVL preserves in-order, so the sorted rank mapKeys/mapLen enumerate never
// moves.

DimRef VortexStdLib::mapHeightDim() {
  if (!mapHeightDim_) mapHeightDim_ = core_.findOrMintDimension("d.height");
  return *mapHeightDim_;
}

std::optional<CellRef> VortexStdLib::mapChild(const CellRef node,
                                              const bool left) const {
  return step(core_.arena(), node, left ? mapLeftDim_ : mapRightDim_);
}

std::optional<std::int64_t>
VortexStdLib::mapStoredHeight(const CellRef node) const {
  std::optional<DimRef> hdim = mapHeightDim_;
  if (!hdim) {
    // Read-only resolution: the name may already be filed on a legacy fold's
    // d.dims rank even though SystemDimensions never learned the member.
    hdim = xanadu::findDimensionByName(core_.arena(), "d.height", &core_);
  }
  if (!hdim) {
    return std::nullopt;
  }
  const auto hc = step(core_.arena(), node, *hdim);
  if (!hc) {
    return std::nullopt;
  }
  return core_.arena().asInt64(*hc);
}

void VortexStdLib::mapSetNodeHeight(const CellRef node,
                                    const std::int64_t height) {
  auto &arena       = core_.arena();
  const DimRef hdim = mapHeightDim();
  if (const auto hc = step(arena, node, hdim)) {
    zigzag::expectWritten(arena.setValueBits(
        *hc, xanadu::ValueKind::Int64, std::bit_cast<std::uint64_t>(height)));
    return;
  }
  zigzag::expectWritten(
      arena.link(node, hdim, DimVector::POS, arena.makeScalarCell(height)));
}

std::int64_t VortexStdLib::mapNodeHeight(const CellRef node) {
  if (const auto stored = mapStoredHeight(node)) {
    return *stored;
  }
  auto &arena = core_.arena();
  // Iterative post-order: only nodes still missing a height expand, so each
  // untouched subtree pays one walk — ever — instead of recursion as deep as
  // a pre-AVL degenerate map is tall.
  struct Frame {
    CellRef cell;
    bool expanded;
  };
  std::vector<Frame> work{{node, false}};
  while (!work.empty()) {
    const Frame frame = work.back();
    work.pop_back();
    if (!arena.contains(frame.cell) ||
        mapStoredHeight(frame.cell).has_value()) {
      continue;
    }
    if (!frame.expanded) {
      work.push_back({frame.cell, true});
      for (const bool left : {true, false}) {
        if (const auto child = mapChild(frame.cell, left);
            child && !mapStoredHeight(*child).has_value()) {
          work.push_back({*child, false});
        }
      }
      continue;
    }
    const auto childHeight = [&](const bool left) -> std::int64_t {
      return mapChild(frame.cell, left)
          .and_then([&](const CellRef c) { return mapStoredHeight(c); })
          .value_or(0);
    };
    mapSetNodeHeight(frame.cell,
                     1 + std::max(childHeight(true), childHeight(false)));
  }
  return mapStoredHeight(node).value_or(1);
}

void VortexStdLib::mapUpdateHeight(const CellRef node) {
  const auto childHeight = [&](const bool left) -> std::int64_t {
    return mapChild(node, left)
        .transform([&](const CellRef c) { return mapNodeHeight(c); })
        .value_or(0);
  };
  mapSetNodeHeight(node, 1 + std::max(childHeight(true), childHeight(false)));
}

CellRef VortexStdLib::mapRotateLeft(CellRef mapRoot, CellRef x,
                                    std::optional<CellRef> parent,
                                    DimRef parentDim) {
  auto &arena         = core_.arena();
  const DimRef dLeft  = mapLeftDim_;
  const DimRef dRight = mapRightDim_;
  const auto rOpt     = step(arena, x, dRight);
  if (!rOpt) {
    return x;
  }
  const CellRef r = *rOpt;
  const auto b    = step(arena, r, dLeft);
  // Detach x's parent edge first: link() clears displaced occupants as a
  // side effect, and a stale parent pointer still on x would be cleared as
  // one mid-rotation — taking the reciprocal we are about to write with it.
  if (parent) {
    zigzag::expectWritten(arena.unlink(*parent, parentDim, DimVector::POS));
  }
  zigzag::expectWritten(arena.unlink(x, dRight, DimVector::POS));
  zigzag::expectWritten(arena.unlink(r, dLeft, DimVector::POS));
  zigzag::expectWritten(arena.link(r, dLeft, DimVector::POS, x));
  zigzag::expectWritten(arena.link(x, dRight, DimVector::POS, b));
  if (parent) {
    zigzag::expectWritten(arena.link(*parent, parentDim, DimVector::POS, r));
  } else {
    zigzag::expectWritten(
        arena.link(mapRoot, core_.dims().grab, DimVector::POS, r));
  }
  mapUpdateHeight(x);
  mapUpdateHeight(r);
  return r;
}

CellRef VortexStdLib::mapRotateRight(CellRef mapRoot, CellRef x,
                                     std::optional<CellRef> parent,
                                     DimRef parentDim) {
  auto &arena         = core_.arena();
  const DimRef dLeft  = mapLeftDim_;
  const DimRef dRight = mapRightDim_;
  const auto lOpt     = step(arena, x, dLeft);
  if (!lOpt) {
    return x;
  }
  const CellRef l = *lOpt;
  const auto lr   = step(arena, l, dRight);
  if (parent) {
    zigzag::expectWritten(arena.unlink(*parent, parentDim, DimVector::POS));
  }
  zigzag::expectWritten(arena.unlink(x, dLeft, DimVector::POS));
  zigzag::expectWritten(arena.unlink(l, dRight, DimVector::POS));
  zigzag::expectWritten(arena.link(l, dRight, DimVector::POS, x));
  zigzag::expectWritten(arena.link(x, dLeft, DimVector::POS, lr));
  if (parent) {
    zigzag::expectWritten(arena.link(*parent, parentDim, DimVector::POS, l));
  } else {
    zigzag::expectWritten(
        arena.link(mapRoot, core_.dims().grab, DimVector::POS, l));
  }
  mapUpdateHeight(x);
  mapUpdateHeight(l);
  return l;
}

std::optional<CellRef> VortexStdLib::mapKeyCell(CellRef mapRoot,
                                                const CellValue &key) const {
  if (!core_.arena().contains(mapRoot)) {
    return std::nullopt;
  }
  auto current = step(core_.arena(), mapRoot, core_.dims().grab);
  while (current) {
    chargeWork(core_.arena(), 1);
    const auto currentVal = core_.render(*current);
    if (!currentVal) break;
    const int cmp = compareCellValues(key, *currentVal);
    if (cmp == 0) {
      return current;
    }
    if (cmp < 0) {
      current = step(core_.arena(), *current, mapLeftDim_);
    } else {
      current = step(core_.arena(), *current, mapRightDim_);
    }
  }
  return std::nullopt;
}

std::optional<CellRef> VortexStdLib::mapKeyCell(CellRef mapRoot,
                                                std::string_view key) const {
  return mapKeyCell(mapRoot, CellValue(std::string(key)));
}

bool VortexStdLib::mapSet(CellRef mapRoot, const CellValue &key,
                          const CellValue &val, std::int64_t marks) {
  if (!core_.arena().contains(mapRoot)) {
    return false;
  }
  auto &arena = core_.arena();
  // P39: `marks` licenses a relocation mark per stored payload — bit 0
  // the key cell, bit 1 the value cell — but cannot see ephemerality, so
  // each site decodes the stored bits and gates on the referent. A
  // payload that stops naming an ephemeral cell drops any stale mark, or
  // the harvest would read the plain integer as a position at the next
  // fold. `fresh` slots were just minted and cannot carry a mark, so
  // they skip the clear-side dimension lookup entirely.
  const auto syncMark = [&](const CellRef slot, const bool licensed,
                            const bool fresh) {
    const auto target = xanadu::relocationTarget(arena, slot);
    const bool mark   = licensed && target && zigzag::isEphemeral(*target);
    if (mark) {
      const auto reloc =
          core_.findOrMintDimension(xanadu::cellRelocationDimension);
      // markCellRelocation is not idempotent — a second marker would
      // orphan the live one, so the linked() guard decides the mint.
      if (!arena.linked(slot, reloc, zigzag::DimVector::POS))
        xanadu::markCellRelocation(arena, core_, slot);
      return;
    }
    if (fresh) return;
    if (const auto reloc = xanadu::findDimensionByName(
            arena, xanadu::cellRelocationDimension, &core_)) {
      if (const auto stale = arena.linked(slot, *reloc, zigzag::DimVector::POS))
        zigzag::expectWritten(
            arena.unlink(slot, *reloc, zigzag::DimVector::POS));
    }
  };
  const bool markKey   = (marks & xanadu::mapSetMarkKey) != 0;
  const bool markValue = (marks & xanadu::mapSetMarkValue) != 0;
  auto rootNode        = step(arena, mapRoot, core_.dims().grab);
  if (!rootNode) {
    chargeWork(core_.arena(), 1);
    const CellRef keyCell = makeValueCell(arena, key);
    const CellRef valCell = valueCell(val);
    syncMark(keyCell, markKey, true);
    syncMark(valCell, markValue, true);
    zigzag::expectWritten(
        arena.link(keyCell, core_.dims().values, false, valCell));
    zigzag::expectWritten(
        arena.link(mapRoot, core_.dims().grab, false, keyCell));
    zigzag::expectWritten(
        arena.link(mapRoot, core_.dims().step, false, keyCell));
    mapSetNodeHeight(keyCell, 1);
    return true;
  }

  CellRef current = *rootNode;
  // The descent path as (node, direction-taken) pairs so insertion can unwind
  // it for height refresh and AVL rotation. The last entry is the insert
  // parent; its flag names the edge the new node hangs from.
  std::vector<std::pair<CellRef, bool>> path;
  const auto mintPayload = [&]() -> CellRef {
    const CellRef keyCell = makeValueCell(arena, key);
    const CellRef valCell = valueCell(val);
    syncMark(keyCell, markKey, true);
    syncMark(valCell, markValue, true);
    zigzag::expectWritten(
        arena.link(keyCell, core_.dims().values, false, valCell));
    return keyCell;
  };
  const auto finishInsert = [&](const CellRef keyCell, const bool wentLeft) {
    // Tree edge, then the d.step splice: a left insert lands between the
    // predecessor and current, a right insert between current and successor —
    // the same in-order slot the unbalanced tree always used.
    zigzag::expectWritten(arena.link(current,
                                     wentLeft ? mapLeftDim_ : mapRightDim_,
                                     DimVector::POS, keyCell));
    if (wentLeft) {
      if (const auto pred =
              step(arena, current, core_.dims().step, DimVector::NEG)) {
        zigzag::expectWritten(
            arena.unlink(*pred, core_.dims().step, DimVector::POS));
        zigzag::expectWritten(
            arena.link(*pred, core_.dims().step, DimVector::POS, keyCell));
      }
      zigzag::expectWritten(
          arena.link(keyCell, core_.dims().step, DimVector::POS, current));
    } else {
      if (const auto succ =
              step(arena, current, core_.dims().step, DimVector::POS)) {
        zigzag::expectWritten(
            arena.unlink(current, core_.dims().step, DimVector::POS));
        zigzag::expectWritten(
            arena.link(keyCell, core_.dims().step, DimVector::POS, *succ));
      }
      zigzag::expectWritten(
          arena.link(current, core_.dims().step, DimVector::POS, keyCell));
    }
    mapSetNodeHeight(keyCell, 1);
    path.push_back({current, wentLeft});
    // Unwind: refresh heights and rotate wherever the balance factor leaves
    // [-1, 1]. d.step is never touched here — rotations preserve in-order.
    for (std::size_t i = path.size(); i-- > 0;) {
      const CellRef node = path[i].first;
      chargeWork(core_.arena(), 1);
      mapUpdateHeight(node);
      const auto nodeHeight = [&](const bool left) -> std::int64_t {
        return mapChild(node, left)
            .transform([&](const CellRef c) { return mapNodeHeight(c); })
            .value_or(0);
      };
      const std::int64_t bf = nodeHeight(false) - nodeHeight(true);
      if (bf > 1 || bf < -1) {
        const bool rightHeavy = bf > 1;
        const auto heavyChild = mapChild(node, !rightHeavy);
        if (!heavyChild) continue;
        const CellRef heavy    = *heavyChild;
        const auto grandHeight = [&](const bool left) -> std::int64_t {
          return mapChild(heavy, left)
              .transform([&](const CellRef c) { return mapNodeHeight(c); })
              .value_or(0);
        };
        const std::optional<CellRef> parent =
            i > 0 ? std::optional{path[i - 1].first} : std::nullopt;
        const DimRef parentDim =
            i > 0 ? (path[i - 1].second ? mapLeftDim_ : mapRightDim_)
                  : core_.dims().grab;
        if (rightHeavy) {
          // bf = right - left > 1: the right subtree is tall, so the
          // node rotates LEFT — its right child comes up. A left-leaning
          // right child rotates right first — the double rotation.
          if (grandHeight(true) > grandHeight(false)) {
            mapRotateRight(mapRoot, heavy, node, mapRightDim_);
          }
          mapRotateLeft(mapRoot, node, parent, parentDim);
        } else {
          // bf < -1 mirrors it: rotate RIGHT at the node, and a
          // right-leaning left child rotates left first.
          if (grandHeight(false) > grandHeight(true)) {
            mapRotateLeft(mapRoot, heavy, node, mapLeftDim_);
          }
          mapRotateRight(mapRoot, node, parent, parentDim);
        }
      }
    }
  };
  while (true) {
    chargeWork(core_.arena(), 1);
    const auto currentVal = core_.render(current);
    if (!currentVal) return false;
    const int cmp = compareCellValues(key, *currentVal);
    if (cmp == 0) {
      const auto valCell = step(arena, current, core_.dims().values);
      if (valCell) {
        core_.writeValue(*valCell, 0, std::nullopt, val);
        // writeValue lands on the clone master — the mark must ride the
        // cell actually holding the payload.
        const CellRef payload =
            arena.cloneMaster(*valCell, core_.dims().clone).value_or(*valCell);
        syncMark(payload, markValue, false);
      } else {
        const CellRef fresh = valueCell(val);
        syncMark(fresh, markValue, true);
        zigzag::expectWritten(
            arena.link(current, core_.dims().values, false, fresh));
      }
      return true;
    }
    const bool wentLeft = cmp < 0;
    if (const auto child = mapChild(current, wentLeft)) {
      path.push_back({current, wentLeft});
      current = *child;
      continue;
    }
    finishInsert(mintPayload(), wentLeft);
    return true;
  }
}

void VortexStdLib::mapSet(CellRef mapRoot, std::string_view key,
                          const CellValue &val, std::int64_t marks) {
  mapSet(mapRoot, CellValue(std::string(key)), val, marks);
}

std::optional<CellValue> VortexStdLib::mapGet(CellRef mapRoot,
                                              const CellValue &key) const {
  return mapKeyCell(mapRoot, key)
      .and_then(hop(core_.arena(), core_.dims().values))
      .transform(
          [this](const CellRef cell) { return core_.render(cell).value(); });
}

std::optional<CellValue> VortexStdLib::mapGet(CellRef mapRoot,
                                              std::string_view key) const {
  return mapGet(mapRoot, CellValue(std::string(key)));
}

bool VortexStdLib::mapHas(CellRef mapRoot, const CellValue &key) const {
  return mapKeyCell(mapRoot, key).has_value();
}

bool VortexStdLib::mapHas(CellRef mapRoot, std::string_view key) const {
  return mapHas(mapRoot, CellValue(std::string(key)));
}

std::vector<CellValue> VortexStdLib::mapKeys(CellRef mapRoot) const {
  if (!core_.arena().contains(mapRoot)) {
    return {};
  }
  std::vector<CellValue> result;
  for (const CellRef cell :
       rankAfter(core_.arena(), mapRoot, core_.dims().step)) {
    if (const auto val = core_.render(cell)) {
      result.push_back(*val);
    }
  }
  return result;
}

std::size_t VortexStdLib::mapLen(CellRef mapRoot) const {
  if (!core_.arena().contains(mapRoot)) {
    return 0;
  }
  return static_cast<std::size_t>(std::ranges::distance(
      rankAfter(core_.arena(), mapRoot, core_.dims().step)));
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

  // bool_not: bool -> !bool (#BOOL_NOT) — strict {0,1} flip, shared
  // across vortex; the .vagent `bool_not` builtin emits the same op.
  {
    CellRef in  = core_.arena().makeCell();
    CellRef out = core_.arena().makeCell();
    CellRef op  = vm_.mintOpcode(OpcodeKind::Nop, "#BOOL_NOT");
    core_.bindInput(op, in);
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams = {in}, .outputParams = {out}};
    exportTo(mod, "bool_not", op);
  }

  // bool_and/bool_or: (bool, bool) -> bool (#BOOL_AND/#BOOL_OR) — the
  // value-level companions to goal `&`/`|`; the .vagent `and`/`or`
  // operators emit the same ops, strict {0,1} domain shared with
  // bool_not.
  for (const auto &[name, label] :
       {std::pair{"bool_and", "#BOOL_AND"}, {"bool_or", "#BOOL_OR"}}) {
    CellRef in1 = core_.arena().makeCell();
    CellRef in2 = core_.arena().makeCell();
    CellRef out = core_.arena().makeCell();
    CellRef op  = vm_.mintOpcode(OpcodeKind::Nop, label);
    core_.bindInput(op, in1);
    core_.bindInput(op, in2);
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams = {in1, in2}, .outputParams = {out}};
    exportTo(mod, name, op);
  }

  // Predicate: equal/2
  // equal(X, X).
  {
    predEqual_   = createPredicate("equal");
    CellRef x    = makeVar();
    CellRef head = makeTerm("equal", {x, x});
    addClause(*predEqual_, head);
    exportTo(mod, "equal", *predEqual_);
  }

  // Predicate: =/2
  // =(X, X).
  {
    predUnify_   = createPredicate("=");
    CellRef x    = makeVar();
    CellRef head = makeTerm("=", {x, x});
    addClause(*predUnify_, head);
    exportTo(mod, "=", *predUnify_);
  }

  // Predicate: member/2
  // member(X, [X | _]).
  // member(X, [_ | T]) :- member(X, T).
  {
    predMember_   = createPredicate("member");
    CellRef x1    = makeVar();
    CellRef wild1 = makeVar();
    CellRef head1 = makeTerm("member", {x1, makeCons(x1, wild1)});
    addClause(*predMember_, head1);

    CellRef x2    = makeVar();
    CellRef wild2 = makeVar();
    CellRef t2    = makeVar();
    CellRef head2 = makeTerm("member", {x2, makeCons(wild2, t2)});
    CellRef body2 = makeTerm("member", {x2, t2});
    addClause(*predMember_, head2, std::span<const CellRef>{&body2, 1});

    exportTo(mod, "member", *predMember_);
  }

  // Predicate: append/3
  // append([], L, L).
  // append([H | T], L, [H | R]) :- append(T, L, R).
  {
    predAppend_       = createPredicate("append");
    CellRef emptyList = core_.vlog().makeNil();
    CellRef l1        = makeVar();
    CellRef head1     = makeTerm("append", {emptyList, l1, l1});
    addClause(*predAppend_, head1);

    CellRef h     = makeVar();
    CellRef t     = makeVar();
    CellRef l2    = makeVar();
    CellRef r     = makeVar();
    CellRef head2 = makeTerm("append", {makeCons(h, t), l2, makeCons(h, r)});
    CellRef body2 = makeTerm("append", {t, l2, r});
    addClause(*predAppend_, head2, std::span<const CellRef>{&body2, 1});

    exportTo(mod, "append", *predAppend_);
  }

  // Predicate: length/2
  // length([], 0).
  // length([_ | T], N) :- length(T, M), N is M + 1.
  {
    predLength_       = createPredicate("length");
    CellRef emptyList = core_.vlog().makeNil();
    CellRef zero  = core_.arena().makeScalarCell(static_cast<std::int64_t>(0));
    CellRef head1 = makeTerm("length", {emptyList, zero});
    addClause(*predLength_, head1);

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
    addClause(*predLength_, head2, body2);

    exportTo(mod, "length", *predLength_);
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
    addClause(*predEval_, makeTerm("$eval", {unbound, ignored}), unboundBody);

    CellRef number             = makeVar();
    CellRef numberOut          = makeVar();
    const CellRef numberBody[] = {makeTerm("$number", {number}), cut(),
                                  makeTerm("=", {numberOut, number})};
    addClause(*predEval_, makeTerm("$eval", {number, numberOut}), numberBody);

    for (const std::string_view op : {"+", "-", "*", "/", "//", "mod", "rem"}) {
      CellRef a            = makeVar();
      CellRef b            = makeVar();
      CellRef out          = makeVar("Result");
      CellRef left         = makeVar("Left");
      CellRef right        = makeVar("Right");
      const CellRef body[] = {
          cut(), makeTerm("$eval", {a, left}), makeTerm("$eval", {b, right}),
          makeTerm("is", {out, makeTerm(op, {left, right})})};
      addClause(*predEval_, makeTerm("$eval", {makeTerm(op, {a, b}), out}),
                body);
    }
    for (const std::string_view op : {"-", "+"}) {
      CellRef a            = makeVar();
      CellRef out          = makeVar("Result");
      CellRef x            = makeVar("Operand");
      const CellRef body[] = {cut(), makeTerm("$eval", {a, x}),
                              makeTerm("is", {out, makeTerm(op, {x})})};
      addClause(*predEval_, makeTerm("$eval", {makeTerm(op, {a}), out}), body);
    }
    // Nothing above matched: an atom, a Bool or an unknown functor.
    const CellRef rest[] = {
        makeTerm("$raise", {core_.arena().makeCell("type")})};
    addClause(*predEval_, makeTerm("$eval", {makeVar(), makeVar()}), rest);
  }

  // Predicate: vortex_function/2 and vortex_module/1 introspection
  {
    predVortexFunction_ = createPredicate("vortex_function");
    exportTo(mod, "vortex_function", *predVortexFunction_);

    predVortexModule_ = createPredicate("vortex_module");
    exportTo(mod, "vortex_module", *predVortexModule_);

    predVortexInstruction_ = createPredicate("vortex_instruction");
    exportTo(mod, "vortex_instruction", *predVortexInstruction_);

    predVortexContract_ = createPredicate("vortex_contract");
    exportTo(mod, "vortex_contract", *predVortexContract_);

    predVortexParam_ = createPredicate("vortex_param");
    exportTo(mod, "vortex_param", *predVortexParam_);

    predSetting_ = createPredicate("setting");
    exportTo(mod, "setting", *predSetting_);

    predSettingShape_ = createPredicate("setting_shape");
    exportTo(mod, "setting_shape", *predSettingShape_);

    predSettingDefault_ = createPredicate("setting_default");
    exportTo(mod, "setting_default", *predSettingDefault_);

    predCellValue_ = createPredicate("cell_value");
    exportTo(mod, "cell_value", *predCellValue_);

    predCellLink_ = createPredicate("cell_link");
    exportTo(mod, "cell_link", *predCellLink_);

    predTransclude_ = createPredicate("transclude");
    exportTo(mod, "transclude", *predTransclude_);

    predXanalink_ = createPredicate("xanalink");
    exportTo(mod, "xanalink", *predXanalink_);

    predCellSpan_ = createPredicate("cell_span");
    exportTo(mod, "cell_span", *predCellSpan_);

    predBridgeEdge_ = createPredicate("bridge_edge");
    exportTo(mod, "bridge_edge", *predBridgeEdge_);
  }
}

// -- Module 15: std:goal ------------------------------------------------------
//
// Icon's goal-directed evaluation over Vlog's choice-point frame
// (design/vicon-goal-directed-language.md section 7), assembled per the
// emission idioms pinned in design/vicon-implementation.md. Every export is
// an entry opcode whose operand cells take the cell-arg convention: the
// caller (serviceHostOp(), a test, or a compiled program's prologue) writes
// argument values -- and refs where an operand names an op -- spawns a cursor
// at the entry, and the graph obeys the shared suspension protocol:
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
    return core_.makeReference(goalHalt_.value()).value();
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
  routineBindings_[*goalHalt_] = {.inputParams = {}, .outputParams = {}};
  exportTo(mod, "halt", *goalHalt_);
  routineBindings_[*goalFail_] = {.inputParams = {}, .outputParams = {}};
  exportTo(mod, "fail", *goalFail_);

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

  // Host-driven routines: the string scanning built-ins, dispatched by
  // routine cell inside serviceHostOp() and runHostRoutine(). Their operand
  // cells carry the scanning cursor and the value as CellValues.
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

  // String scanning built-ins (§3.3, P18.4)
  hostRoutine("tab", RoutineKind::GoalTab, {operand()}, operand());
  hostRoutine("move", RoutineKind::GoalMove, {operand()}, operand());
  hostRoutine("match", RoutineKind::GoalMatch, {operand()}, operand());
  hostRoutine("find", RoutineKind::GoalFind, {operand()}, operand());
  hostRoutine("upto", RoutineKind::GoalUpto, {operand()}, operand());
  hostRoutine("any", RoutineKind::GoalAny, {operand()}, operand());
  hostRoutine("many", RoutineKind::GoalMany, {operand()}, operand());
  hostRoutine("bal", RoutineKind::GoalBal, {operand(), operand(), operand()},
              operand());

  GLEDITOR_LOG_DEBUG("vortex.stdlib",
                     "std:goal woven: generators, limit, cmp, scan plumbing");
}

std::optional<CellRef>
VortexStdLib::goalProduce(const CellRef entryOp,
                          const std::optional<CellRef> haltOp,
                          const std::string_view name) {
  // An unwoven std:goal has no ops, so it refuses here.
  if (!core_.arena().contains(entryOp) || !haltOp ||
      !core_.arena().contains(*haltOp)) {
    return std::nullopt;
  }
  const std::size_t base = vm_.choiceDepth();
  const CellRef cursor   = vm_.spawnCursor(entryOp, name);
  // A generator may walk streams (an import's answers, a lazy value's
  // captures), and a cursor can take the stream tables only while no choice
  // point stands: before the sentinel.
  if (const auto owner = vm_.streamOwner();
      base == 0 && (!owner || !vm_.getCursorOpcode(*owner)))
    vm_.setStreamOwner(cursor);
  // The sentinel frame sits beneath the generator's own: when the sequence
  // runs dry the drain lands on it -- a Halt -- instead of consuming choice
  // points that are not this activation's.
  vm_.pushChoicePoint(cursor, goalSentinel_.value());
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

std::optional<CellRef>
VortexStdLib::goalResume(const CellRef cursor,
                         const std::optional<CellRef> failOp,
                         const std::optional<CellRef> haltOp) {
  if (!core_.arena().contains(cursor) || !failOp ||
      !core_.arena().contains(*failOp)) {
    return std::nullopt;
  }
  // Landing on a #Fail is Icon's resumption: backtrack pops the top choice
  // point, releases its Mark, and continues at the recorded altOp.
  vm_.setCursorOpcode(cursor, failOp);
  const auto res = vm_.run(cursor);
  if (res.success && haltOp && vm_.getCursorOpcode(cursor) == haltOp) {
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
  if (!core_.arena().contains(cursor)) {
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

// Cursor-parameterized scanning primitives: the same &subject/&pos
// environment as the goal routines, addressed by an explicit cursor.

std::optional<std::int64_t>
VortexStdLib::scanPos(std::optional<std::int64_t> target,
                      std::optional<CellRef> cursor) {
  const std::optional<CellRef> found = cursor ? cursor : scanCursor();
  if (!found || !core_.arena().contains(*found)) {
    return std::nullopt;
  }
  const CellRef cur   = *found;
  const auto maybePos = core_.arena().asInt64(cur);
  if (!maybePos.has_value()) {
    return std::nullopt;
  }
  const std::int64_t currentPos = *maybePos;
  if (!target.has_value()) {
    return currentPos;
  }
  const auto maybeSubj = zigzag::hop(core_.arena(), core_.dims().grab)(cur);
  if (!maybeSubj.has_value() || !core_.arena().contains(*maybeSubj)) {
    return std::nullopt;
  }
  const std::string subjStr = core_.arena().textOf(*maybeSubj);
  const std::int64_t len    = static_cast<std::int64_t>(subjStr.size());
  const std::int64_t norm   = *target <= 0 ? (len + 1 + *target) : *target;
  if (norm < 1 || norm > len + 1) {
    return std::nullopt;
  }
  if (currentPos == norm) {
    return norm;
  }
  return std::nullopt;
}

std::optional<std::string>
VortexStdLib::scanTab(const std::int64_t targetPos,
                      std::optional<CellRef> cursor) {
  const std::optional<CellRef> found = cursor ? cursor : scanCursor();
  if (!found || !core_.arena().contains(*found)) {
    return std::nullopt;
  }
  const CellRef cur    = *found;
  const auto maybeSubj = zigzag::hop(core_.arena(), core_.dims().grab)(cur);
  if (!maybeSubj.has_value() || !core_.arena().contains(*maybeSubj)) {
    return std::nullopt;
  }
  const auto maybePos = core_.arena().asInt64(cur);
  if (!maybePos.has_value()) {
    return std::nullopt;
  }
  const std::int64_t currentPos = *maybePos;
  const std::string subjStr     = core_.arena().textOf(*maybeSubj);
  const std::int64_t len        = static_cast<std::int64_t>(subjStr.size());
  const std::int64_t norm = targetPos <= 0 ? (len + 1 + targetPos) : targetPos;
  if (norm < 1 || norm > len + 1) {
    return std::nullopt;
  }
  const std::int64_t lo     = std::min(currentPos, norm);
  const std::int64_t hi     = std::max(currentPos, norm);
  const std::int64_t count  = hi - lo;
  const std::int64_t offset = lo - 1;
  std::string traversed     = count > 0 && offset >= 0 && offset < len
                                  ? subjStr.substr(static_cast<std::size_t>(offset),
                                                   static_cast<std::size_t>(count))
                                  : "";
  (void)core_.writeValue(cur, 0, std::nullopt, norm);
  return traversed;
}

std::optional<std::string>
VortexStdLib::scanMove(const std::int64_t offset,
                       std::optional<CellRef> cursor) {
  const std::optional<CellRef> found = cursor ? cursor : scanCursor();
  if (!found || !core_.arena().contains(*found)) {
    return std::nullopt;
  }
  const CellRef cur   = *found;
  const auto maybePos = core_.arena().asInt64(cur);
  if (!maybePos.has_value()) {
    return std::nullopt;
  }
  return scanTab(*maybePos + offset, cursor);
}

std::optional<std::int64_t>
VortexStdLib::scanMatch(const std::string_view prefix,
                        std::optional<CellRef> cursor) {
  const std::optional<CellRef> found = cursor ? cursor : scanCursor();
  if (!found || !core_.arena().contains(*found)) {
    return std::nullopt;
  }
  const CellRef cur    = *found;
  const auto maybeSubj = zigzag::hop(core_.arena(), core_.dims().grab)(cur);
  if (!maybeSubj.has_value() || !core_.arena().contains(*maybeSubj)) {
    return std::nullopt;
  }
  const auto maybePos = core_.arena().asInt64(cur);
  if (!maybePos.has_value()) {
    return std::nullopt;
  }
  const std::int64_t currentPos = *maybePos;
  const std::string subjStr     = core_.arena().textOf(*maybeSubj);
  const std::int64_t pos0       = currentPos - 1;
  if (pos0 < 0 ||
      static_cast<std::size_t>(pos0) + prefix.size() > subjStr.size()) {
    return std::nullopt;
  }
  if (std::string_view(subjStr).substr(static_cast<std::size_t>(pos0),
                                       prefix.size()) == prefix) {
    return currentPos + static_cast<std::int64_t>(prefix.size());
  }
  return std::nullopt;
}

std::vector<std::int64_t>
VortexStdLib::scanFind(const std::string_view needle,
                       std::optional<CellRef> cursor) {
  std::vector<std::int64_t> matches;
  const std::optional<CellRef> found = cursor ? cursor : scanCursor();
  if (!found || !core_.arena().contains(*found)) {
    return matches;
  }
  const CellRef cur    = *found;
  const auto maybeSubj = zigzag::hop(core_.arena(), core_.dims().grab)(cur);
  if (!maybeSubj.has_value() || !core_.arena().contains(*maybeSubj)) {
    return matches;
  }
  const auto maybePos = core_.arena().asInt64(cur);
  if (!maybePos.has_value()) {
    return matches;
  }
  const std::string subjStr = core_.arena().textOf(*maybeSubj);
  const std::int64_t pos0   = std::max<std::int64_t>(0, *maybePos - 1);
  if (needle.empty()) {
    matches.push_back(*maybePos);
    return matches;
  }
  std::size_t idx = static_cast<std::size_t>(pos0);
  while ((idx = subjStr.find(needle, idx)) != std::string::npos) {
    matches.push_back(static_cast<std::int64_t>(idx + 1));
    ++idx;
  }
  return matches;
}

std::vector<std::int64_t>
VortexStdLib::scanUpto(const std::string_view cset,
                       std::optional<CellRef> cursor) {
  std::vector<std::int64_t> matches;
  const std::optional<CellRef> found = cursor ? cursor : scanCursor();
  if (!found || !core_.arena().contains(*found)) {
    return matches;
  }
  const CellRef cur    = *found;
  const auto maybeSubj = zigzag::hop(core_.arena(), core_.dims().grab)(cur);
  if (!maybeSubj.has_value() || !core_.arena().contains(*maybeSubj)) {
    return matches;
  }
  const auto maybePos = core_.arena().asInt64(cur);
  if (!maybePos.has_value()) {
    return matches;
  }
  const std::string subjStr = core_.arena().textOf(*maybeSubj);
  const std::int64_t pos0   = std::max<std::int64_t>(0, *maybePos - 1);
  for (std::size_t i = static_cast<std::size_t>(pos0); i < subjStr.size();
       ++i) {
    if (cset.find(subjStr[i]) != std::string_view::npos) {
      matches.push_back(static_cast<std::int64_t>(i + 1));
    }
  }
  return matches;
}

std::optional<std::int64_t>
VortexStdLib::scanAny(const std::string_view cset,
                      std::optional<CellRef> cursor) {
  const std::optional<CellRef> found = cursor ? cursor : scanCursor();
  if (!found || !core_.arena().contains(*found)) {
    return std::nullopt;
  }
  const CellRef cur    = *found;
  const auto maybeSubj = zigzag::hop(core_.arena(), core_.dims().grab)(cur);
  if (!maybeSubj.has_value() || !core_.arena().contains(*maybeSubj)) {
    return std::nullopt;
  }
  const auto maybePos = core_.arena().asInt64(cur);
  if (!maybePos.has_value()) {
    return std::nullopt;
  }
  const std::int64_t pos0   = *maybePos - 1;
  const std::string subjStr = core_.arena().textOf(*maybeSubj);
  if (pos0 < 0 || static_cast<std::size_t>(pos0) >= subjStr.size()) {
    return std::nullopt;
  }
  if (cset.find(subjStr[static_cast<std::size_t>(pos0)]) !=
      std::string_view::npos) {
    return *maybePos + 1;
  }
  return std::nullopt;
}

std::optional<std::int64_t>
VortexStdLib::scanMany(const std::string_view cset,
                       std::optional<CellRef> cursor) {
  const std::optional<CellRef> found = cursor ? cursor : scanCursor();
  if (!found || !core_.arena().contains(*found)) {
    return std::nullopt;
  }
  const CellRef cur    = *found;
  const auto maybeSubj = zigzag::hop(core_.arena(), core_.dims().grab)(cur);
  if (!maybeSubj.has_value() || !core_.arena().contains(*maybeSubj)) {
    return std::nullopt;
  }
  const auto maybePos = core_.arena().asInt64(cur);
  if (!maybePos.has_value()) {
    return std::nullopt;
  }
  const std::int64_t pos0   = *maybePos - 1;
  const std::string subjStr = core_.arena().textOf(*maybeSubj);
  if (pos0 < 0 || static_cast<std::size_t>(pos0) >= subjStr.size()) {
    return std::nullopt;
  }
  if (cset.find(subjStr[static_cast<std::size_t>(pos0)]) ==
      std::string_view::npos) {
    return std::nullopt;
  }
  std::size_t p = static_cast<std::size_t>(pos0) + 1;
  while (p < subjStr.size() &&
         cset.find(subjStr[p]) != std::string_view::npos) {
    ++p;
  }
  return static_cast<std::int64_t>(p + 1);
}

std::vector<std::int64_t> VortexStdLib::scanBal(const std::string_view cset,
                                                const std::string_view open,
                                                const std::string_view close,
                                                std::optional<CellRef> cursor) {
  std::vector<std::int64_t> matches;
  const std::optional<CellRef> found = cursor ? cursor : scanCursor();
  if (!found || !core_.arena().contains(*found)) {
    return matches;
  }
  const CellRef cur    = *found;
  const auto maybeSubj = zigzag::hop(core_.arena(), core_.dims().grab)(cur);
  if (!maybeSubj.has_value() || !core_.arena().contains(*maybeSubj)) {
    return matches;
  }
  const auto maybePos = core_.arena().asInt64(cur);
  if (!maybePos.has_value()) {
    return matches;
  }
  const std::string subjStr = core_.arena().textOf(*maybeSubj);
  const std::int64_t pos0   = std::max<std::int64_t>(0, *maybePos - 1);
  std::int64_t depth        = 0;
  for (std::size_t i = static_cast<std::size_t>(pos0); i < subjStr.size();
       ++i) {
    const char ch = subjStr[i];
    if (depth == 0 && cset.find(ch) != std::string_view::npos) {
      matches.push_back(static_cast<std::int64_t>(i + 1));
    }
    if (open.find(ch) != std::string_view::npos) {
      ++depth;
    } else if (close.find(ch) != std::string_view::npos) {
      if (depth <= 0) {
        break;
      }
      --depth;
    }
  }
  return matches;
}

std::optional<std::string> VortexStdLib::goalSubjectText() {
  const auto subj = scanSubject();
  if (!subj || !core_.arena().contains(*subj)) {
    return std::nullopt;
  }
  return core_.arena().textOf(*subj);
}

std::optional<std::int64_t>
VortexStdLib::goalPos(std::optional<std::int64_t> target) {
  if (!target.has_value()) {
    return scanPos();
  }
  const auto subjText = goalSubjectText();
  if (!subjText) {
    return std::nullopt;
  }
  const auto curPosOpt = scanPos();
  if (!curPosOpt) {
    return std::nullopt;
  }
  const std::int64_t curPos = *curPosOpt;
  const std::int64_t len    = static_cast<std::int64_t>(subjText->size());
  const std::int64_t t      = *target <= 0 ? (len + 1 + *target) : *target;
  if (curPos == t) {
    return t;
  }
  return std::nullopt;
}

std::optional<std::string> VortexStdLib::goalTab(std::int64_t targetPos) {
  const auto subjText = goalSubjectText();
  if (!subjText) {
    return std::nullopt;
  }
  const auto curPosOpt = scanPos();
  if (!curPosOpt) {
    return std::nullopt;
  }
  const std::int64_t curPos = *curPosOpt;
  const std::int64_t len    = static_cast<std::int64_t>(subjText->size());
  const std::int64_t target =
      targetPos <= 0 ? (len + 1 + targetPos) : targetPos;
  if (target < 1 || target > len + 1) {
    return std::nullopt;
  }
  if (!scanSetPos(target)) {
    return std::nullopt;
  }
  const std::int64_t from = std::min(curPos, target);
  const std::int64_t to   = std::max(curPos, target);
  const std::size_t start = static_cast<std::size_t>(from - 1);
  const std::size_t count = static_cast<std::size_t>(to - from);
  return subjText->substr(start, count);
}

std::optional<std::string> VortexStdLib::goalMove(std::int64_t delta) {
  const auto curPosOpt = scanPos();
  if (!curPosOpt) {
    return std::nullopt;
  }
  return goalTab(*curPosOpt + delta);
}

std::optional<std::int64_t> VortexStdLib::goalMatch(std::string_view prefix) {
  const auto subjText = goalSubjectText();
  if (!subjText) {
    return std::nullopt;
  }
  const auto curPosOpt = scanPos();
  if (!curPosOpt) {
    return std::nullopt;
  }
  const std::int64_t curPos = *curPosOpt;
  if (curPos < 1 || curPos > static_cast<std::int64_t>(subjText->size() + 1)) {
    return std::nullopt;
  }
  const std::size_t offset = static_cast<std::size_t>(curPos - 1);
  if (offset + prefix.size() <= subjText->size() &&
      std::string_view(*subjText).substr(offset, prefix.size()) == prefix) {
    return curPos + static_cast<std::int64_t>(prefix.size());
  }
  return std::nullopt;
}

std::optional<std::int64_t> VortexStdLib::goalMany(std::string_view charset) {
  const auto subjText = goalSubjectText();
  if (!subjText) {
    return std::nullopt;
  }
  const auto curPosOpt = scanPos();
  if (!curPosOpt) {
    return std::nullopt;
  }
  const std::int64_t curPos = *curPosOpt;
  if (curPos < 1 || curPos > static_cast<std::int64_t>(subjText->size())) {
    return std::nullopt;
  }
  const std::size_t offset = static_cast<std::size_t>(curPos - 1);
  std::size_t count        = 0;
  while (offset + count < subjText->size() &&
         charset.find((*subjText)[offset + count]) != std::string_view::npos) {
    ++count;
  }
  if (count > 0) {
    return curPos + static_cast<std::int64_t>(count);
  }
  return std::nullopt;
}

std::optional<std::int64_t> VortexStdLib::goalUpto(std::string_view charset) {
  const auto subjText = goalSubjectText();
  if (!subjText) {
    return std::nullopt;
  }
  const auto curPosOpt = scanPos();
  if (!curPosOpt) {
    return std::nullopt;
  }
  const std::int64_t curPos = *curPosOpt;
  if (curPos < 1 || curPos > static_cast<std::int64_t>(subjText->size() + 1)) {
    return std::nullopt;
  }
  const std::size_t offset = static_cast<std::size_t>(curPos - 1);
  const auto idx           = subjText->find_first_of(charset, offset);
  if (idx != std::string::npos) {
    return static_cast<std::int64_t>(idx + 1);
  }
  return std::nullopt;
}

std::optional<std::int64_t> VortexStdLib::goalAny(std::string_view charset) {
  const auto subjText = goalSubjectText();
  if (!subjText) {
    return std::nullopt;
  }
  const auto curPosOpt = scanPos();
  if (!curPosOpt) {
    return std::nullopt;
  }
  const std::int64_t curPos = *curPosOpt;
  if (curPos < 1 || curPos > static_cast<std::int64_t>(subjText->size())) {
    return std::nullopt;
  }
  const std::size_t offset = static_cast<std::size_t>(curPos - 1);
  if (charset.find((*subjText)[offset]) != std::string_view::npos) {
    return curPos + 1;
  }
  return std::nullopt;
}

std::optional<std::int64_t> VortexStdLib::goalFind(std::string_view needle) {
  const auto subjText = goalSubjectText();
  if (!subjText) {
    return std::nullopt;
  }
  const auto curPosOpt = scanPos();
  if (!curPosOpt) {
    return std::nullopt;
  }
  const std::int64_t curPos = *curPosOpt;
  if (curPos < 1 || curPos > static_cast<std::int64_t>(subjText->size() + 1)) {
    return std::nullopt;
  }
  const std::size_t offset = static_cast<std::size_t>(curPos - 1);
  const auto idx           = subjText->find(needle, offset);
  if (idx != std::string::npos) {
    return static_cast<std::int64_t>(idx + 1);
  }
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
  CellRef tail = core_.vlog().makeNil();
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
  return termText(core_, term);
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

std::optional<CellRef> VortexStdLib::zzStep(std::optional<CellRef> cursor,
                                            DimRef dim, DimVector dir) {
  if (!cursor || !core_.arena().contains(*cursor)) {
    return std::nullopt;
  }
  auto res = core_.readLink(*cursor, dim, dir);
  return res;
}

std::optional<CellRef> VortexStdLib::zzInsert(CellRef cursor, DimRef dim,
                                              DimVector dir,
                                              std::string_view text) {
  if (!core_.arena().contains(cursor)) {
    return std::nullopt;
  }
  return core_.newCell(cursor, dim, dir, std::string(text));
}

std::optional<CellRef> VortexStdLib::zzUnlink(CellRef cursor, DimRef dim,
                                              DimVector dir) {
  if (!core_.arena().contains(cursor)) {
    return std::nullopt;
  }
  return core_.breakLink(cursor, dim, dir);
}

std::optional<CellRef> VortexStdLib::zzLink(CellRef cellA, CellRef cellB,
                                            DimRef dim, DimVector dir) {
  if (!core_.arena().contains(cellA) || !core_.arena().contains(cellB)) {
    return std::nullopt;
  }
  return core_.setLink(cellA, dim, dir, cellB);
}

std::optional<CellRef> VortexStdLib::zzDelete(CellRef cell) {
  if (!core_.arena().contains(cell)) {
    return std::nullopt;
  }
  auto dims = core_.arena().dimensionsOf(cell);
  for (const auto &dLink : dims) {
    if (zigzag::present(dLink.pos)) {
      core_.breakLink(cell, dLink.dim, DimVector::POS);
    }
    if (zigzag::present(dLink.neg)) {
      core_.breakLink(cell, dLink.dim, DimVector::NEG);
    }
  }
  return cell;
}

std::optional<CellRef> VortexStdLib::zzCloneToChain(CellRef symbolOp,
                                                    CellRef targetCell) {
  if (!core_.arena().contains(symbolOp) ||
      !core_.arena().contains(targetCell)) {
    return std::nullopt;
  }
  CellRef clone = core_.arena().makeCell();
  const CellRef symTail =
      zigzag::rankTail(core_.arena(), symbolOp, core_.dims().clone);
  zigzag::expectWritten(
      core_.arena().link(symTail, core_.dims().clone, DimVector::POS, clone));
  const CellRef tgtTail =
      zigzag::rankTail(core_.arena(), targetCell, core_.dims().spin);
  zigzag::expectWritten(
      core_.arena().link(tgtTail, core_.dims().spin, DimVector::POS, clone));
  return clone;
}

std::optional<CellRef> VortexStdLib::zzDuplicate(CellRef cell) {
  auto &arena = core_.arena();
  if (!arena.contains(cell)) return std::nullopt;
  const CellRef dup = arena.makeCell(arena.textOf(cell));
  if (const auto kind = arena.valueKindOf(cell);
      kind != xanadu::ValueKind::None) {
    if (const auto d = arena.asDouble(cell))
      zigzag::expectWritten(
          arena.setValueBits(dup, kind, std::bit_cast<std::uint64_t>(*d)));
    else if (const auto i = arena.asInt64(cell))
      zigzag::expectWritten(
          arena.setValueBits(dup, kind, static_cast<std::uint64_t>(*i)));
    else if (const auto b = arena.asBool(cell))
      zigzag::expectWritten(arena.setValueBits(dup, kind, *b ? 1ULL : 0ULL));
  }
  core_.setLink(cell, core_.dims().clone, DimVector::POS, dup);
  return dup;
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
            if (!zigzag::present(partner) || !namesNoCell(partner)) continue;
            bookkeeping.insert({record, partner, rank.dim, edge.dim});
          }
        }
      }
    }
  }

  std::vector<CellRef> order;
  for (const auto &slot : srcManifold.cells()) {
    const CellRef srcRef = slot.birthOp;
    if (zigzag::present(srcRef) && home != srcRef &&
        !isDimension.contains(srcRef) && !bookkeeping.contains(srcRef))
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

// -- Module 10: std:zigzag (additions) ---------------------------------------
std::optional<CellRef> VortexStdLib::zzMakeCell(std::string_view text) {
  return core_.arena().makeCell(text);
}

std::optional<std::string> VortexStdLib::zzTextOf(CellRef cell) {
  if (!core_.arena().contains(cell)) {
    return std::nullopt;
  }
  return core_.arena().textOf(cell);
}

bool VortexStdLib::zzSetText(CellRef cell, std::string_view text) {
  if (!core_.arena().contains(cell)) {
    return false;
  }
  return core_.arena().setText(cell, text).has_value();
}

bool VortexStdLib::zzSetValue(CellRef cell, const CellValue &val) {
  if (!core_.arena().contains(cell)) {
    return false;
  }
  return core_.writeValue(cell, 0, std::nullopt, val).has_value();
}

std::optional<DimRef> VortexStdLib::zzResolveDim(std::string_view name) {
  if (!core_.arena().contains(core_.dims().dims)) {
    return std::nullopt;
  }
  std::string target(name);
  std::string dotted = name.starts_with("d.") ? target : "d." + target;
  for (const CellRef dimCell :
       zigzag::rank(core_.arena(), core_.dims().dims, core_.dims().dims)) {
    const std::string text = core_.arena().textOf(dimCell);
    if (text == target || text == dotted) {
      return dimCell;
    }
  }
  return std::nullopt;
}

std::optional<std::string>
VortexStdLib::zzPromote(CellRef root, std::optional<std::size_t> maxOps) {
  if (!boundStore_) {
    return std::nullopt;
  }
  std::vector<CellRef> extraRoots;
  extraRoots.push_back(core_.dims().dims);
  if (const auto relocDim = zzResolveDim("mesh.relocation")) {
    if (const auto target =
            core_.arena().linked(root, *relocDim, DimVector::POS)) {
      extraRoots.push_back(*target);
    }
  }
  // P39: a marked Int64 payload names its referent in scalar bits the
  // edge walk cannot follow — without the harvest the referent never
  // mints a twin and the post-promotion restate has nothing to name.
  // Scoped to this promote's discovery walk: an arena-wide sweep would
  // also seed stdlib-internal refCells this promote never named.
  for (const auto target :
       xanadu::harvestRelocationTargetsFor(core_.arena(), root)) {
    extraRoots.push_back(target);
  }
  const auto shadows = core_.arena().shadowOrder();
  extraRoots.insert(extraRoots.end(), shadows.begin(), shadows.end());

  zigzag::PromotionBudget budget{};
  if (maxOps) {
    budget.maxOps = *maxOps;
  }

  auto promoted =
      zigzag::promote(*boundStore_, boundStore_->primaryCurrentVersion(),
                      core_.arena(), root, budget, extraRoots);
  if (!promoted) {
    return std::nullopt;
  }
  // The generic marked-slot tail restates Int64 payloads at their
  // persistent twins; repoint only after every restate has landed, so
  // the current version names the physical head they wrote.
  promoted->version = xanadu::restateMarkedSlots(
      *boundStore_, promoted->version, core_.arena(), *promoted);
  boundStore_->repointCurrentVersion(promoted->version);
  return promoted->version.str();
}

// -- Module 11: std:env -------------------------------------------------------
std::optional<CellRef> VortexStdLib::envArgs() {
  if (cliArgs_.empty()) {
    return std::nullopt;
  }
  std::vector<CellValue> vals;
  vals.reserve(cliArgs_.size());
  for (const auto &arg : cliArgs_) {
    vals.emplace_back(arg);
  }
  return createList(vals, core_.dims().step);
}

std::optional<std::string> VortexStdLib::envGetVar(std::string_view key) {
  const std::string keyStr(key);
  const char *val = std::getenv(keyStr.c_str());
  if (!val) {
    return std::nullopt;
  }
  return std::string(val);
}

// -- Module 12: std:io --------------------------------------------------------
std::optional<std::string> VortexStdLib::ioReadFile(std::string_view path) {
  constexpr std::size_t kMaxInputBytes = 67108864; // 64 MiB
  std::ifstream file(std::string(path), std::ios::binary | std::ios::ate);
  if (!file.is_open()) {
    return std::nullopt;
  }
  const auto size = file.tellg();
  if (size < 0 || static_cast<std::size_t>(size) > kMaxInputBytes) {
    return std::nullopt;
  }
  chargeWork(core_.arena(), static_cast<std::size_t>(size));
  file.seekg(0, std::ios::beg);
  std::string content(static_cast<std::size_t>(size), '\0');
  if (size > 0 && !file.read(content.data(), size)) {
    return std::nullopt;
  }
  return content;
}

std::optional<std::string> VortexStdLib::ioReadStdin() {
  constexpr std::size_t kMaxInputBytes = 67108864; // 64 MiB
  std::string result;
  constexpr std::size_t kChunkSize = 65536;
  std::vector<char> buffer(kChunkSize);
  while (std::cin.good()) {
    std::cin.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
    const auto count = std::cin.gcount();
    if (count <= 0) break;
    if (result.size() + static_cast<std::size_t>(count) > kMaxInputBytes) {
      return std::nullopt;
    }
    chargeWork(core_.arena(), static_cast<std::size_t>(count));
    result.append(buffer.data(), static_cast<std::size_t>(count));
  }
  return result;
}

void VortexStdLib::ioPrint(std::string_view text) {
  std::cout << text << std::flush;
}

void VortexStdLib::ioEprint(std::string_view text) {
  std::cerr << text << std::flush;
}

// -- Module 13: std:map (builder) ---------------------------------------------
// std:env, std:io, std:map and std:hypertime export the host ops the
// self-hosted compiler calls; each routine is a `#`-labelled Nop.
void VortexStdLib::buildEnvModule(abi::ModuleInstaller &mod) {
  // args: -> listHead (#ENV_ARGS)
  {
    CellRef out = core_.arena().makeCell();
    CellRef op  = vm_.mintOpcode(OpcodeKind::Nop, "#ENV_ARGS");
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams = {}, .outputParams = {out}};
    exportTo(mod, "args", op);
  }
  // get_var: key -> val (#ENV_GET_VAR)
  {
    CellRef key = core_.arena().makeCell();
    CellRef out = core_.arena().makeCell();
    CellRef op  = vm_.mintOpcode(OpcodeKind::Nop, "#ENV_GET_VAR");
    core_.bindInput(op, key);
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams = {key}, .outputParams = {out}};
    exportTo(mod, "get_var", op);
  }
}

void VortexStdLib::buildIoModule(abi::ModuleInstaller &mod) {
  // read_file: path -> content (#IO_READ_FILE)
  {
    CellRef path = core_.arena().makeCell();
    CellRef out  = core_.arena().makeCell();
    CellRef op   = vm_.mintOpcode(OpcodeKind::Nop, "#IO_READ_FILE");
    core_.bindInput(op, path);
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams = {path}, .outputParams = {out}};
    exportTo(mod, "read_file", op);
  }
  // read_stdin: -> content (#IO_READ_STDIN)
  {
    CellRef out = core_.arena().makeCell();
    CellRef op  = vm_.mintOpcode(OpcodeKind::Nop, "#IO_READ_STDIN");
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams = {}, .outputParams = {out}};
    exportTo(mod, "read_stdin", op);
  }
  // print: text -> (#IO_PRINT)
  {
    CellRef text = core_.arena().makeCell();
    CellRef op   = vm_.mintOpcode(OpcodeKind::Nop, "#IO_PRINT");
    core_.bindInput(op, text);
    routineBindings_[op] = {.inputParams = {text}, .outputParams = {}};
    exportTo(mod, "print", op);
  }
  // eprint: text -> (#IO_EPRINT)
  {
    CellRef text = core_.arena().makeCell();
    CellRef op   = vm_.mintOpcode(OpcodeKind::Nop, "#IO_EPRINT");
    core_.bindInput(op, text);
    routineBindings_[op] = {.inputParams = {text}, .outputParams = {}};
    exportTo(mod, "eprint", op);
  }
}

void VortexStdLib::buildMapModule(abi::ModuleInstaller &mod) {
  // create: -> mapRoot (#MAP_CREATE)
  {
    CellRef out = core_.arena().makeCell();
    CellRef op  = vm_.mintOpcode(OpcodeKind::Nop, "#MAP_CREATE");
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams = {}, .outputParams = {out}};
    exportTo(mod, "create", op);
  }
  // set: mapRoot, key, val, marks -> mapRoot (#MAP_SET)
  {
    CellRef root  = core_.arena().makeCell();
    CellRef key   = core_.arena().makeCell();
    CellRef val   = core_.arena().makeCell();
    CellRef marks = core_.arena().makeCell();
    CellRef out   = core_.arena().makeCell();
    CellRef op    = vm_.mintOpcode(OpcodeKind::Nop, "#MAP_SET");
    core_.bindInput(op, root);
    core_.bindInput(op, key);
    core_.bindInput(op, val);
    core_.bindInput(op, marks);
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams  = {root, key, val, marks},
                            .outputParams = {out}};
    exportTo(mod, "set", op);
  }
  // get: mapRoot, key -> val (#MAP_GET)
  {
    CellRef root = core_.arena().makeCell();
    CellRef key  = core_.arena().makeCell();
    CellRef out  = core_.arena().makeCell();
    CellRef op   = vm_.mintOpcode(OpcodeKind::Nop, "#MAP_GET");
    core_.bindInput(op, root);
    core_.bindInput(op, key);
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams = {root, key}, .outputParams = {out}};
    exportTo(mod, "get", op);
  }
  // has: mapRoot, key -> bool (#MAP_HAS)
  {
    CellRef root = core_.arena().makeCell();
    CellRef key  = core_.arena().makeCell();
    CellRef out  = core_.arena().makeCell();
    CellRef op   = vm_.mintOpcode(OpcodeKind::Nop, "#MAP_HAS");
    core_.bindInput(op, root);
    core_.bindInput(op, key);
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams = {root, key}, .outputParams = {out}};
    exportTo(mod, "has", op);
  }
  // keys: mapRoot -> listHead (#MAP_KEYS)
  {
    CellRef root = core_.arena().makeCell();
    CellRef out  = core_.arena().makeCell();
    CellRef op   = vm_.mintOpcode(OpcodeKind::Nop, "#MAP_KEYS");
    core_.bindInput(op, root);
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams = {root}, .outputParams = {out}};
    exportTo(mod, "keys", op);
  }
  // len: mapRoot -> count (#MAP_LEN)
  {
    CellRef root = core_.arena().makeCell();
    CellRef out  = core_.arena().makeCell();
    CellRef op   = vm_.mintOpcode(OpcodeKind::Nop, "#MAP_LEN");
    core_.bindInput(op, root);
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams = {root}, .outputParams = {out}};
    exportTo(mod, "len", op);
  }
}

void VortexStdLib::buildHypertimeModule(abi::ModuleInstaller &mod) {
  const auto reg1 = [&](std::string_view name, std::string_view opcode) {
    CellRef in0 = core_.arena().makeCell();
    CellRef out = core_.arena().makeCell();
    CellRef op  = vm_.mintOpcode(OpcodeKind::Nop, opcode);
    core_.bindInput(op, in0);
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams = {in0}, .outputParams = {out}};
    exportTo(mod, name, op);
  };
  const auto reg2 = [&](std::string_view name, std::string_view opcode) {
    CellRef in0 = core_.arena().makeCell();
    CellRef in1 = core_.arena().makeCell();
    CellRef out = core_.arena().makeCell();
    CellRef op  = vm_.mintOpcode(OpcodeKind::Nop, opcode);
    core_.bindInput(op, in0);
    core_.bindInput(op, in1);
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams = {in0, in1}, .outputParams = {out}};
    exportTo(mod, name, op);
  };
  const auto reg0 = [&](std::string_view name, std::string_view opcode) {
    CellRef out = core_.arena().makeCell();
    CellRef op  = vm_.mintOpcode(OpcodeKind::Nop, opcode);
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams = {}, .outputParams = {out}};
    exportTo(mod, name, op);
  };

  reg2("lca", "#HYPER_LCA");
  reg1("path", "#HYPER_PATH");
  reg2("is_ancestor_of", "#HYPER_IS_ANCESTOR_OF");
  reg1("depth", "#HYPER_DEPTH");
  reg2("jump_ancestor", "#HYPER_JUMP_ANCESTOR");
  reg1("parent", "#HYPER_PARENT");
  reg1("next", "#HYPER_NEXT");
  reg1("children", "#HYPER_CHILDREN");
  reg2("branch", "#HYPER_BRANCH");
  reg1("branch_letters", "#HYPER_BRANCH_LETTERS");
  reg0("latest", "#HYPER_LATEST");
  reg0("head", "#HYPER_HEAD");
  reg0("heads", "#HYPER_HEADS");
  reg1("repoint_head", "#HYPER_REPOINT_HEAD");
  reg1("to_str", "#HYPER_TO_STR");
  reg1("parse", "#HYPER_PARSE");
}

// -- Module 14: std:hypertime -------------------------------------------------
namespace {
std::optional<MicroversionId> tryParseMv(std::string_view text) {
  try {
    // Cells carry the canonical "@…" surface form (sigil + str()); the bare
    // str() path is what MicroversionId::parse reads, so drop the sigil.
    // Op outputs already return bare str(), so this is a no-op for them.
    if (!text.empty() && text.front() == '@') text.remove_prefix(1);
    if (text.empty()) return std::nullopt;
    return MicroversionId::parse(text);
  } catch (...) {
    return std::nullopt;
  }
}
} // namespace

std::optional<MicroversionId>
VortexStdLib::resolveMvArg(std::string_view text) {
  // "@HEAD"/"@head" names the bound store's primary current version — a
  // dynamic value only resolvable with a store, unlike the literal "@…"
  // paths tryParseMv decodes. Everything else falls through to the parse.
  std::string_view bare = text;
  if (!bare.empty() && bare.front() == '@') bare.remove_prefix(1);
  if (bare == "HEAD" || bare == "head") {
    if (!boundStore_) return std::nullopt;
    return boundStore_->primaryCurrentVersion();
  }
  return tryParseMv(text);
}

std::optional<std::int64_t> VortexStdLib::hyperCmp(std::string_view a,
                                                   std::string_view b) {
  const auto mvA = resolveMvArg(a);
  const auto mvB = resolveMvArg(b);
  if (!mvA || !mvB) return std::nullopt;
  // operator<=> orders segment-wise (branch ordinal, then number, then
  // length) — NOT the lexical order of the "@…" str() cells, which inverts
  // on bijective-base-26 branch letters and unpadded segment numbers.
  const auto ord = *mvA <=> *mvB;
  if (ord < 0) return std::int64_t{-1};
  if (ord > 0) return std::int64_t{1};
  return std::int64_t{0};
}

std::optional<std::string> VortexStdLib::hyperLca(std::string_view a,
                                                  std::string_view b) {
  const auto mvA = resolveMvArg(a);
  const auto mvB = resolveMvArg(b);
  if (!mvA || !mvB) return std::nullopt;

  // Store-validated only: a MicroversionId is a name, and name-prefix
  // approximations fabricate ancestry for foreign-store versions — unsafe
  // for swarm MicroVersion exchange. No bound store or a non-member input
  // is `none`, never a guess.
  if (!boundStore_ || !boundStore_->chronofilade()) return std::nullopt;
  const auto opA = boundStore_->segmentedOps().indexOf(*mvA);
  const auto opB = boundStore_->segmentedOps().indexOf(*mvB);
  if (!opA || !opB) return std::nullopt;
  if (const auto lcaIdx =
          boundStore_->chronofilade()->lowestCommonAncestor(*opA, *opB)) {
    if (const auto mvLca = boundStore_->segmentedOps().idOf(*lcaIdx)) {
      return mvLca->str();
    }
  }
  return std::nullopt;
}

std::vector<std::string> VortexStdLib::hyperPath(std::string_view v) {
  const auto mv = resolveMvArg(v);
  if (!mv || mv->isZero()) return {};
  const auto p = mv->path();
  std::vector<std::string> result;
  result.reserve(p.size());
  for (const auto &item : p) {
    result.push_back(item.str());
  }
  return result;
}

bool VortexStdLib::hyperIsAncestorOf(std::string_view a, std::string_view d) {
  const auto mvA = resolveMvArg(a);
  const auto mvD = resolveMvArg(d);
  if (!mvA || !mvD) return false;
  return mvA->isAncestorOf(*mvD);
}

std::optional<std::int64_t> VortexStdLib::hyperDepth(std::string_view v) {
  const auto mv = resolveMvArg(v);
  if (!mv) return std::nullopt;

  // Chronofilade depth is store topology, not name arithmetic — a
  // well-formed name absent from the bound store has no depth here.
  if (!boundStore_ || !boundStore_->chronofilade()) return std::nullopt;
  const auto opIdx = boundStore_->segmentedOps().indexOf(*mv);
  if (!opIdx) return std::nullopt;
  if (const auto d = boundStore_->chronofilade()->depth(*opIdx)) {
    return static_cast<std::int64_t>(*d);
  }
  return std::nullopt;
}

std::optional<std::string> VortexStdLib::hyperJumpAncestor(std::string_view v,
                                                           std::int64_t steps) {
  const auto mv = resolveMvArg(v);
  if (!mv || steps < 0) return std::nullopt;

  // Same store-membership rule as hyperLca/hyperDepth: jumping ancestors
  // of a non-member name would fabricate a lineage the store never had.
  if (!boundStore_ || !boundStore_->chronofilade()) return std::nullopt;
  const auto opIdx = boundStore_->segmentedOps().indexOf(*mv);
  if (!opIdx) return std::nullopt;
  if (const auto ancIdx = boundStore_->chronofilade()->jumpAncestor(
          *opIdx, static_cast<std::size_t>(steps))) {
    if (const auto ancId = boundStore_->segmentedOps().idOf(*ancIdx)) {
      return ancId->str();
    }
  }
  return std::nullopt;
}

std::optional<std::string> VortexStdLib::hyperParent(std::string_view v) {
  const auto mv = resolveMvArg(v);
  if (!mv) return std::nullopt;
  return mv->parent().str();
}

std::optional<std::string> VortexStdLib::hyperNext(std::string_view v) {
  const auto mv = resolveMvArg(v);
  if (!mv) return std::nullopt;
  return mv->next().str();
}

std::optional<std::vector<std::string>>
VortexStdLib::hyperChildren(std::string_view v) {
  const auto mv = resolveMvArg(v);
  // nullopt surfaces "no bound store / non-member" as `none`, distinct
  // from a membered version that simply has no children (empty list).
  // Store::children probes derived names, so the parent itself must be
  // verified first — a foreign-store name could collide with real ones.
  if (!boundStore_ || !mv || !boundStore_->segmentedOps().contains(*mv)) {
    return std::nullopt;
  }
  const auto kids = boundStore_->children(*mv);
  std::vector<std::string> result;
  result.reserve(kids.size());
  for (const auto &kid : kids) {
    result.push_back(kid.str());
  }
  return result;
}

std::optional<std::string> VortexStdLib::hyperBranch(std::string_view v,
                                                     std::int64_t ordinal) {
  const auto mv = resolveMvArg(v);
  if (!mv || ordinal <= 0) return std::nullopt;
  return mv->branch(static_cast<std::uint32_t>(ordinal)).str();
}

std::string VortexStdLib::hyperBranchLetters(std::int64_t ordinal) {
  if (ordinal <= 0) return "";
  return MicroversionId::branchLetters(static_cast<std::uint32_t>(ordinal));
}

std::optional<std::string> VortexStdLib::hyperLatest() {
  if (!boundStore_) return std::nullopt;
  return boundStore_->latest().str();
}

std::optional<std::string> VortexStdLib::hyperHead() {
  if (!boundStore_) return std::nullopt;
  return boundStore_->primaryCurrentVersion().str();
}

std::vector<std::string> VortexStdLib::hyperHeads() {
  if (!boundStore_) return {};
  const auto heads = boundStore_->currentVersions();
  std::vector<std::string> result;
  result.reserve(heads.size());
  for (const auto &h : heads) {
    result.push_back(h.str());
  }
  return result;
}

bool VortexStdLib::hyperRepointHead(std::string_view v) {
  if (!boundStore_) return false;
  const auto mv = resolveMvArg(v);
  if (!mv) return false;
  boundStore_->repointCurrentVersion(*mv);
  return true;
}

std::optional<std::string> VortexStdLib::hyperToStr(std::string_view v) {
  const auto mv = resolveMvArg(v);
  if (!mv) return std::nullopt;
  return mv->str();
}

std::optional<std::string> VortexStdLib::hyperParse(std::string_view s) {
  const auto mv = resolveMvArg(s);
  if (!mv) return std::nullopt;
  return mv->str();
}

} // namespace zigzag::vortex
