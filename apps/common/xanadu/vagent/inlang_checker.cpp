#include "common/xanadu/vagent/inlang_checker.hpp"

#include <algorithm>
#include <expected>
#include <filesystem>
#include <format>
#include <fstream>
#include <optional>
#include <ranges>
#include <sstream>
#include <string>
#include <string_view>
#include <unordered_set>
#include <variant>
#include <vector>

#include "common/xanadu/vagent/decls.hpp"
#include "common/xanadu/vagent/frontend.hpp"
#include "common/xanadu/vagent/meta.hpp"
#include "common/xanadu/vagent/module.hpp"
#include "common/xanadu/vagent/records.hpp"
#include "common/xanadu/vagent/vagent_limits.hpp"
#include "common/xanadu/vortex/vortex_stdlib.hpp"
#include "common/xanadu/zigzag/cell_views.hpp"
#include "common/xanadu/zigzag/dim_vector.hpp"

namespace xanadu::vagent {

namespace {

constexpr std::string_view kCheckerModule = "std:compiler:checker";

using zigzag::CellRef;
using zigzag::noCell;
using zigzag::Posward;
using zigzag::vortex::CellValue;
using zigzag::vortex::VortexStdLib;

std::expected<std::string, std::string> loadCheckerSource() {
  static const std::string cached = []() -> std::string {
    const char *candidates[] = {
        "apps/common/xanadu/vagent/stdlib/checker.vagent",
        "../apps/common/xanadu/vagent/stdlib/checker.vagent",
        "../../apps/common/xanadu/vagent/stdlib/checker.vagent",
    };
    for (const char *path : candidates) {
      if (!std::filesystem::exists(path)) continue;
      std::ifstream input(path);
      if (!input.is_open()) continue;
      std::ostringstream ss;
      ss << input.rdbuf();
      return ss.str();
    }
    return {};
  }();
  if (cached.empty()) {
    return std::unexpected("unable to locate stdlib/checker.vagent");
  }
  return cached;
}

/// The checker's declaration table. lowerProgram leaves a module's table
/// as a free cell named by its path; ensureCheckerR1Head parks it on
/// core.home()'s d.lineage rank (which promote() skips). A checker module
/// registered on d.stdlib answers through its declarations payload.
std::optional<CellRef> findCheckerModule(zigzag::ArenaManifold &arena,
                                         zigzag::vortex::VortexCore &core) {
  if (core.home() == noCell) return std::nullopt;
  if (const auto lineageDim = core.findDimension("d.lineage"))
    for (const CellRef table :
         zigzag::rankAfter(arena, core.home(), *lineageDim))
      if (arena.textOf(table) == kCheckerModule) return table;
  const auto &dims = core.dims();
  if (dims.stdlib == noCell) return std::nullopt;
  for (const CellRef mod : zigzag::rankAfter(arena, core.home(), dims.stdlib))
    if (arena.textOf(mod) == kCheckerModule)
      if (const auto table = declarationTable(arena, core, mod)) return table;
  return std::nullopt;
}

std::optional<CellRef> findCheckerSym(zigzag::ArenaManifold &arena,
                                      zigzag::vortex::VortexCore &core,
                                      std::string_view symName) {
  const auto &dims      = core.dims();
  const auto lineageDim = core.findDimension("d.lineage");
  const auto table      = findCheckerModule(arena, core);
  if (!table) return std::nullopt;
  const auto sym = declarationNamed(arena, core, *table, symName);
  if (!sym) return std::nullopt;
  if (const auto head = arena.linked(*sym, dims.values, Posward);
      head && arena.contains(*head))
    return *head;
  if (lineageDim)
    if (const auto head = arena.linked(*sym, *lineageDim, Posward);
        head && arena.contains(*head))
      return *head;
  return std::nullopt;
}

struct ScopedHostOp {
  std::optional<VortexStdLib> stdlib;
  zigzag::vortex::VortexVM *vm{nullptr};

  void activate(zigzag::vortex::VortexCore &core, zigzag::vortex::VortexVM &v) {
    if (vm != nullptr) return;
    stdlib.emplace(core, v);
    vm = &v;
    vm->setHostOpHandler(
        [this](CellRef op, const std::vector<CellValue> &inputs) {
          return stdlib->serviceHostOp(op, inputs);
        });
  }

  ~ScopedHostOp() {
    if (vm != nullptr) {
      vm->setHostOpHandler({});
    }
  }

  ScopedHostOp()                                = default;
  ScopedHostOp(const ScopedHostOp &)            = delete;
  ScopedHostOp &operator=(const ScopedHostOp &) = delete;
  ScopedHostOp(ScopedHostOp &&)                 = delete;
  ScopedHostOp &operator=(ScopedHostOp &&)      = delete;
};

bool isCheckerProbeSym(const std::string_view name) noexcept {
  return name == "r1_probe_host" || name == "r1_id_cell";
}

struct SavedHomeImageRecords {
  std::optional<CellRef> imageRecordRec;
  std::optional<CellRef> imageRecordVal;
  std::optional<CellRef> imageExtentRec;
  std::optional<CellRef> imageExtentVal;

  static SavedHomeImageRecords capture(zigzag::ArenaManifold &arena,
                                       zigzag::vortex::VortexCore &core) {
    SavedHomeImageRecords saved;
    const auto &dims = core.dims();
    if (core.home() == noCell) return saved;
    saved.imageRecordRec =
        varsRecord(arena, core, core.home(), "imageRecord", false);
    if (saved.imageRecordRec) {
      saved.imageRecordVal =
          arena.linked(*saved.imageRecordRec, dims.values, Posward);
    }
    saved.imageExtentRec =
        varsRecord(arena, core, core.home(), "imageExtent", false);
    if (saved.imageExtentRec) {
      saved.imageExtentVal =
          arena.linked(*saved.imageExtentRec, dims.values, Posward);
    }
    return saved;
  }

  void restore(zigzag::ArenaManifold &arena,
               zigzag::vortex::VortexCore &core) const {
    const auto &dims = core.dims();
    if (core.home() == noCell) return;
    const auto restoreKey = [&](std::string_view key,
                                const std::optional<CellRef> &prevRec,
                                const std::optional<CellRef> &prevVal) {
      const auto curRec = varsRecord(arena, core, core.home(), key, false);
      if (!curRec) return;
      if (!prevRec) {
        unlinkRank(arena, *curRec, recordKeyDim(core));
        return;
      }
      if (arena.linked(*curRec, dims.values, Posward)) {
        zigzag::expectWritten(arena.unlink(*curRec, dims.values, Posward));
      }
      if (prevVal && arena.contains(*prevVal)) {
        zigzag::expectWritten(
            arena.link(*curRec, dims.values, Posward, *prevVal));
      }
    };
    restoreKey("imageRecord", imageRecordRec, imageRecordVal);
    restoreKey("imageExtent", imageExtentRec, imageExtentVal);
  }
};

struct ScopedCheckerCleanup {
  zigzag::ArenaManifold &arena;
  zigzag::vortex::VortexCore &core;
  zigzag::vortex::VortexVM &vm;
  std::unordered_set<CellRef> preExistingCursors;
  CellRef checkerMod{noCell};
  bool manageParking{false};

  ScopedCheckerCleanup(zigzag::ArenaManifold &a, zigzag::vortex::VortexCore &c,
                       zigzag::vortex::VortexVM &v)
      : arena(a), core(c), vm(v) {
    if (core.home() != noCell && core.dims().cursors != noCell) {
      for (const CellRef cur :
           zigzag::rankAfter(arena, core.home(), core.dims().cursors)) {
        preExistingCursors.insert(cur);
      }
    }
  }

  void unparkModuleSymbols(CellRef mod) {
    if (mod == noCell || !arena.contains(mod)) return;
    const auto lineageDim = core.findDimension("d.lineage");
    if (!lineageDim) return;
    const auto &dims = core.dims();
    bool anyUnparked = false;
    for (const CellRef sym :
         zigzag::rankAfter(arena, mod, declarationDim(core))) {
      if (isCheckerProbeSym(arena.textOf(sym))) continue;
      if (arena.linked(sym, dims.values, Posward)) continue;
      if (const auto val = arena.linked(sym, *lineageDim, Posward)) {
        zigzag::expectWritten(arena.unlink(sym, *lineageDim, Posward));
        zigzag::expectWritten(arena.link(sym, dims.values, Posward, *val));
        anyUnparked = true;
      }
    }
    if (anyUnparked) {
      checkerMod    = mod;
      manageParking = true;
    }
  }

  ~ScopedCheckerCleanup() {
    if (manageParking && checkerMod != noCell && arena.contains(checkerMod)) {
      const auto &dims      = core.dims();
      const auto lineageDim = core.findOrMintDimension("d.lineage");
      for (const CellRef sym :
           zigzag::rankAfter(arena, checkerMod, declarationDim(core))) {
        if (isCheckerProbeSym(arena.textOf(sym))) continue;
        if (const auto val = arena.linked(sym, dims.values, Posward)) {
          zigzag::expectWritten(arena.unlink(sym, dims.values, Posward));
          zigzag::expectWritten(arena.link(sym, lineageDim, Posward, *val));
        }
      }
    }
    if (core.home() != noCell && core.dims().cursors != noCell) {
      std::vector<CellRef> dispose;
      for (const CellRef cur :
           zigzag::rankAfter(arena, core.home(), core.dims().cursors)) {
        if (!preExistingCursors.contains(cur)) dispose.push_back(cur);
      }
      for (const CellRef cur : dispose) {
        vm.disposeCursor(cur);
      }
    }
  }

  ScopedCheckerCleanup(const ScopedCheckerCleanup &)            = delete;
  ScopedCheckerCleanup &operator=(const ScopedCheckerCleanup &) = delete;
  ScopedCheckerCleanup(ScopedCheckerCleanup &&)                 = delete;
  ScopedCheckerCleanup &operator=(ScopedCheckerCleanup &&)      = delete;
};

struct CheckerEnsureResult {
  CellRef head{noCell};
  CellRef mod{noCell};
  bool freshlyLowered{false};
};

bool isLiveCheckerHead(const zigzag::ArenaManifold &arena,
                       const zigzag::vortex::VortexCore &core,
                       const zigzag::vortex::VortexVM &vm, CellRef head) {
  if (head == noCell || !arena.contains(head)) return false;
  const auto entryDim = core.findDimension("d.entry");
  if (!entryDim) return false;
  const auto entry = arena.linked(head, *entryDim, Posward);
  return entry && arena.contains(*entry) && vm.hasOpcodeKind(*entry);
}

std::expected<CheckerEnsureResult, std::string>
ensureCheckerR1Head(zigzag::ArenaManifold &arena,
                    zigzag::vortex::VortexCore &core,
                    zigzag::vortex::VortexVM &vm) {
  if (const auto existing = findCheckerSym(arena, core, "check_r1")) {
    const auto probe = findCheckerSym(arena, core, "r1_probe_host");
    if (isLiveCheckerHead(arena, core, vm, *existing) &&
        (!probe || isLiveCheckerHead(arena, core, vm, *probe))) {
      return CheckerEnsureResult{
          .head           = *existing,
          .mod            = findCheckerModule(arena, core).value_or(noCell),
          .freshlyLowered = false,
      };
    }
  }
  // If a stale std:compiler:checker table remains parked on core.home()
  // (for example, promoted across a P16 turn boundary without its opcodes
  // registered in this VM's opcodeMap_), unlink it before re-lowering so
  // the fresh table is the one findCheckerModule finds.
  if (const auto staleMod = findCheckerModule(arena, core)) {
    if (const auto lineageDim = core.findDimension("d.lineage"))
      unlinkRank(arena, *staleMod, *lineageDim);
  }
  const auto source = loadCheckerSource();
  if (!source) return std::unexpected(source.error());

  auto artifacts = compileArtifacts(*source);
  if (!artifacts) {
    std::string detail;
    for (const auto &d : artifacts.error()) {
      if (!detail.empty()) detail += "; ";
      detail += formatDiagnostic(d);
    }
    return std::unexpected(
        std::format("checker.vagent compile failed: {}", detail));
  }

  const auto savedImageRecs = SavedHomeImageRecords::capture(arena, core);
  auto image                = lowerProgram(artifacts->program, core, vm, {},
                                           &artifacts->expansion, &artifacts->fragmentInfo);
  savedImageRecs.restore(arena, core);
  if (!image) {
    std::string detail;
    for (const auto &d : image.error()) {
      if (!detail.empty()) detail += "; ";
      detail += formatDiagnostic(d);
    }
    return std::unexpected(
        std::format("checker.vagent lower failed: {}", detail));
  }
  if (!image->stubbed.empty()) {
    std::string names;
    for (const auto &s : image->stubbed) {
      if (!names.empty()) names += ", ";
      names += s;
    }
    return std::unexpected(
        std::format("checker.vagent stubbed defs: {}", names));
  }

  // Park the lowered table on core.home() + d.lineage, where
  // findCheckerModule finds it and promote() does not walk.
  {
    const DimRef lineageDim = core.findOrMintDimension("d.lineage");
    zigzag::expectWritten(
        arena.link(zigzag::rankTail(arena, core.home(), lineageDim), lineageDim,
                   Posward, image->declarations));
  }
  if (const auto head = findCheckerSym(arena, core, "check_r1")) {
    // Symbol def bodies are parked on d.lineage (which promote() skips) by
    // ScopedCheckerCleanup after check_r1 finishes executing.
    return CheckerEnsureResult{
        .head           = *head,
        .mod            = findCheckerModule(arena, core).value_or(noCell),
        .freshlyLowered = true,
    };
  }
  return std::unexpected(
      "std:compiler:checker lowered without check_r1 symbol");
}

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

  std::ignore = core.findOrMintDimension("d.owner");

  // Callers using raw (ArenaManifold, VortexCore, VortexVM) without
  // WorkerContext leave std:zigzag unbootstrapped and vm's HostOpHandler
  // unset. Wire a scoped VortexStdLib + HostOpHandler when absent, without
  // overwriting an active WorkerContext handler or double-bootstrapping.
  ScopedHostOp hostOpGuard;
  // The stdlib bootstraps with whoever installs the handler, so an installed
  // handler means std:zigzag is live and must survive this pass untouched.
  if (!vm.hasHostOpHandler() && arena.liveMarks() == 0) {
    hostOpGuard.activate(core, vm);
  }

  // Park checker.vagent symbol bodies on d.lineage and dispose transient
  // cursors on exit. Relocation marks inside detached compiler modules are
  // left untouched because lineage.cpp and p16.cpp scope relocation harvesting
  // strictly to each agent's reachable subgraph.
  ScopedCheckerCleanup checkerCleanup(arena, core, vm);

  const auto ensured = ensureCheckerR1Head(arena, core, vm);
  if (!ensured) {
    result.error = ensured.error();
    return result;
  }
  const CellRef head = ensured->head;
  if (ensured->freshlyLowered) {
    checkerCleanup.checkerMod    = ensured->mod;
    checkerCleanup.manageParking = true;
  } else {
    checkerCleanup.unparkModuleSymbols(ensured->mod);
  }

  const bool hasParams =
      params.has_value() && *params != noCell && arena.contains(*params);
  const CellRef paramsArg = hasParams ? *params : r1Root;

  const auto kCheckCycleBudget =
      static_cast<std::size_t>(vagentLimits()->inlang.checkCycles);
  // Built as a named vector, not a braced list in the call: GCC 15 at -O3
  // reports the list's string alternatives as maybe used uninitialized.
  std::vector<CellValue> checkArgs;
  checkArgs.reserve(4);
  checkArgs.emplace_back(zigzag::vortex::CellReference{r1Root});
  checkArgs.emplace_back(zigzag::vortex::CellReference{paramsArg});
  checkArgs.emplace_back(static_cast<std::int64_t>(hasParams ? 1 : 0));
  checkArgs.emplace_back(static_cast<std::int64_t>(importStdMeta ? 1 : 0));
  const auto outcome =
      meta.runFragment(head, checkArgs, std::nullopt, kCheckCycleBudget);

  if (outcome.refusal != MetaRunOutcome::Refusal::None) {
    result.error = outcome.detail.empty() ? "checker.vagent execution refused"
                                          : outcome.detail;
    return result;
  }
  if (!outcome.produced || !outcome.result) {
    result.error = "checker.vagent produced no result";
    return result;
  }

  // The report is a cell, so it arrives as a reference value.
  const auto *reportRef =
      std::get_if<zigzag::vortex::CellReference>(&*outcome.result);
  if (!reportRef) {
    result.error = "checker.vagent returned non-cell report";
    return result;
  }
  const auto reportCell = reportRef->cell;
  if (!arena.contains(reportCell)) {
    result.error = "checker.vagent returned invalid report cell";
    return result;
  }

  const auto &dims = core.dims();
  if (arena.textOf(reportCell) != "ok") {
    const auto errCell = arena.linked(reportCell, dims.name, Posward);
    result.error =
        errCell ? std::string(arena.textOf(*errCell))
                : "type checking or condition-position validation failed";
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
