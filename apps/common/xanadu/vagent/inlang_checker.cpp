#include "common/xanadu/vagent/inlang_checker.hpp"

#include <algorithm>
#include <expected>
#include <filesystem>
#include <format>
#include <fstream>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <unordered_set>
#include <variant>
#include <vector>

#include "common/xanadu/relocation_marks.hpp"
#include "common/xanadu/vagent/decls.hpp"
#include "common/xanadu/vagent/frontend.hpp"
#include "common/xanadu/vagent/meta.hpp"
#include "common/xanadu/vagent/records.hpp"
#include "common/xanadu/vortex/vortex_stdlib.hpp"
#include "common/xanadu/zigzag/cell_views.hpp"
#include "common/xanadu/zigzag/dim_vector.hpp"

namespace xanadu::vagent {

namespace {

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

std::optional<CellRef> findCheckerSym(zigzag::ArenaManifold &arena,
                                      zigzag::vortex::VortexCore &core,
                                      std::string_view symName) {
  const auto &dims      = core.dims();
  const auto lineageDim = core.findDimension("d.lineage");
  if (core.home() == noCell || dims.stdlib == noCell) return std::nullopt;
  for (const CellRef mod : zigzag::rankAfter(arena, core.home(), dims.stdlib)) {
    if (arena.textOf(mod) != "std:compiler:checker") continue;
    for (const CellRef sym : zigzag::rankAfter(arena, mod, dims.vars)) {
      if (arena.textOf(sym) != symName) continue;
      if (const auto head = arena.linked(sym, dims.values, Posward);
          head && arena.contains(*head)) {
        return *head;
      }
      if (lineageDim) {
        if (const auto head = arena.linked(sym, *lineageDim, Posward);
            head && arena.contains(*head)) {
          return *head;
        }
      }
    }
  }
  return std::nullopt;
}

bool stdlibImagePresent(zigzag::ArenaManifold &arena,
                        zigzag::vortex::VortexCore &core) {
  const auto &dims = core.dims();
  if (core.home() == noCell || dims.vars == noCell) return false;
  for (const CellRef key : zigzag::rankAfter(arena, core.home(), dims.vars)) {
    if (arena.textOf(key) == "stdlib.image" &&
        arena.linked(key, dims.values, Posward)) {
      return true;
    }
  }
  return false;
}

struct ScopedHostOp {
  std::optional<VortexStdLib> stdlib;
  zigzag::vortex::VortexVM *vm{nullptr};

  void activate(zigzag::vortex::VortexCore &core, zigzag::vortex::VortexVM &v) {
    if (vm != nullptr) return;
    stdlib.emplace(core, v, VortexStdLib::Bootstrap::Automatic);
    vm = &v;
    vm->setHostOpHandler(
        [this](CellRef op, const std::vector<CellValue> &inputs) {
          return stdlib->call(op, inputs);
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
        unlinkRank(arena, *curRec, dims.vars);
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

struct ScopedCheckerRelocCleanup {
  zigzag::ArenaManifold &arena;
  zigzag::vortex::VortexCore &core;
  zigzag::vortex::VortexVM &vm;
  std::unordered_set<CellRef> preExisting;
  std::unordered_set<CellRef> preExistingCursors;
  CellRef checkerMod{noCell};
  std::vector<CellRef> keepRoots;
  bool manageParking{false};

  ScopedCheckerRelocCleanup(zigzag::ArenaManifold &a,
                            zigzag::vortex::VortexCore &c,
                            zigzag::vortex::VortexVM &v)
      : arena(a), core(c), vm(v) {
    const auto slots = xanadu::markedRelocationSlots(arena);
    preExisting.insert(slots.begin(), slots.end());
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
    for (const CellRef sym : zigzag::rankAfter(arena, mod, dims.vars)) {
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

  ~ScopedCheckerRelocCleanup() {
    if (manageParking && checkerMod != noCell && arena.contains(checkerMod)) {
      const auto &dims      = core.dims();
      const auto lineageDim = core.findOrMintDimension("d.lineage");
      for (const CellRef sym :
           zigzag::rankAfter(arena, checkerMod, dims.vars)) {
        if (isCheckerProbeSym(arena.textOf(sym))) continue;
        if (const auto val = arena.linked(sym, dims.values, Posward)) {
          zigzag::expectWritten(arena.unlink(sym, dims.values, Posward));
          zigzag::expectWritten(arena.link(sym, lineageDim, Posward, *val));
        }
      }
    }
    const auto relocDim = xanadu::findDimensionByName(
        arena, xanadu::cellRelocationDimension, &core);
    if (!relocDim) return;
    std::unordered_set<CellRef> keep;
    std::vector<CellRef> queue;
    for (const CellRef root : keepRoots) {
      if (root != noCell && arena.contains(root) && keep.insert(root).second) {
        queue.push_back(root);
      }
    }
    for (std::size_t qi = 0; qi < queue.size(); ++qi) {
      const CellRef cur = queue[qi];
      if (!zigzag::isEphemeral(cur) && !arena.holdsOwn(cur)) continue;
      if (const auto target = xanadu::relocationTarget(arena, cur);
          target && arena.contains(*target) && keep.insert(*target).second) {
        queue.push_back(*target);
      }
      for (const auto &edge : arena.dimensionsOf(cur)) {
        const auto dn = arena.textOf(edge.dim);
        if (dn == "d.lineage" || dn == "d.dims" || dn == "d.stdlib" ||
            dn == "d.dirs" || dn == "d.vars") {
          continue;
        }
        for (const auto nxt : {edge.pos, edge.neg}) {
          if (nxt != noCell && arena.contains(nxt) &&
              !arena.isProvenanceCell(nxt) && keep.insert(nxt).second) {
            queue.push_back(nxt);
          }
        }
      }
    }
    for (const CellRef slot : xanadu::markedRelocationSlots(arena)) {
      if (!zigzag::isEphemeral(slot)) continue;
      if (preExisting.contains(slot) || keep.contains(slot)) continue;
      zigzag::expectWritten(arena.unlink(slot, *relocDim, Posward));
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

  ScopedCheckerRelocCleanup(const ScopedCheckerRelocCleanup &) = delete;
  ScopedCheckerRelocCleanup &
  operator=(const ScopedCheckerRelocCleanup &)                       = delete;
  ScopedCheckerRelocCleanup(ScopedCheckerRelocCleanup &&)            = delete;
  ScopedCheckerRelocCleanup &operator=(ScopedCheckerRelocCleanup &&) = delete;
};

struct CheckerEnsureResult {
  CellRef head{noCell};
  CellRef mod{noCell};
  bool freshlyLowered{false};
};

std::optional<CellRef> findCheckerModule(zigzag::ArenaManifold &arena,
                                         zigzag::vortex::VortexCore &core) {
  const auto &dims = core.dims();
  if (core.home() == noCell || dims.stdlib == noCell) return std::nullopt;
  for (const CellRef mod : zigzag::rankAfter(arena, core.home(), dims.stdlib)) {
    if (arena.textOf(mod) == "std:compiler:checker") return mod;
  }
  return std::nullopt;
}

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
  // If a stale std:compiler:checker shell remains on core.home() + d.stdlib
  // (for example, promoted across a P16 turn boundary without its opcodes
  // registered in this VM's opcodeMap_), unlink it before re-lowering so
  // getOrCreateModule("std:compiler:checker") builds a fresh live module.
  if (const auto staleMod = findCheckerModule(arena, core)) {
    unlinkRank(arena, *staleMod, core.dims().stdlib);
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

  if (const auto head = findCheckerSym(arena, core, "check_r1")) {
    // Park AstChecker's directory off core.home() + d.dirs onto d.lineage
    // (which promote() skips); symbol def bodies are parked on d.lineage by
    // ScopedCheckerRelocCleanup after check_r1 finishes executing.
    const auto lineageDim = core.findOrMintDimension("d.lineage");
    const auto dirsDim    = core.findOrMintDimension("d.dirs");
    if (image->directory != noCell && arena.contains(image->directory)) {
      unlinkRank(arena, image->directory, dirsDim);
      zigzag::expectWritten(
          arena.link(zigzag::rankTail(arena, core.home(), lineageDim),
                     lineageDim, Posward, image->directory));
    }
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
  const bool hadStdlib = stdlibImagePresent(arena, core);
  if (!hadStdlib && arena.liveMarks() == 0) {
    hostOpGuard.activate(core, vm);
  }

  // Snapshot pre-existing relocation marks before lowering or running
  // checker.vagent so only newly created compiler-internal marks are stripped.
  ScopedCheckerRelocCleanup relocCleanup(arena, core, vm);

  const auto ensured = ensureCheckerR1Head(arena, core, vm);
  if (!ensured) {
    result.error = ensured.error();
    return result;
  }
  const CellRef head = ensured->head;
  if (ensured->freshlyLowered) {
    relocCleanup.checkerMod    = ensured->mod;
    relocCleanup.manageParking = true;
  } else {
    relocCleanup.unparkModuleSymbols(ensured->mod);
  }
  if (const auto probeHead = findCheckerSym(arena, core, "r1_probe_host")) {
    relocCleanup.keepRoots.push_back(*probeHead);
  }
  if (const auto idHead = findCheckerSym(arena, core, "r1_id_cell")) {
    relocCleanup.keepRoots.push_back(*idHead);
  }

  if (hadStdlib && hostOpGuard.vm == nullptr && arena.liveMarks() == 0) {
    bool hostOpActive = false;
    if (const auto probeHead = findCheckerSym(arena, core, "r1_probe_host");
        probeHead && isLiveCheckerHead(arena, core, vm, *probeHead)) {
      const auto probe = meta.runFragment(*probeHead, {});
      hostOpActive     = probe.refusal == MetaRunOutcome::Refusal::None &&
                     probe.produced && probe.result.has_value() &&
                     std::holds_alternative<std::int64_t>(*probe.result) &&
                     std::get<std::int64_t>(*probe.result) > 0;
    }
    if (!hostOpActive) {
      hostOpGuard.activate(core, vm);
    }
  }

  const bool hasParams =
      params.has_value() && *params != noCell && arena.contains(*params);
  const CellRef paramsArg = hasParams ? *params : r1Root;

  constexpr std::size_t kCheckCycleBudget = 10'000'000;
  const auto outcome =
      meta.runFragment(head,
                       {CellValue{static_cast<std::int64_t>(r1Root)},
                        CellValue{static_cast<std::int64_t>(paramsArg)},
                        CellValue{static_cast<std::int64_t>(hasParams ? 1 : 0)},
                        CellValue{importStdMeta}},
                       std::nullopt, kCheckCycleBudget);

  if (outcome.refusal != MetaRunOutcome::Refusal::None) {
    result.error = outcome.detail.empty() ? "checker.vagent execution refused"
                                          : outcome.detail;
    return result;
  }
  if (!outcome.produced || !outcome.result) {
    result.error = "checker.vagent produced no result";
    return result;
  }

  const auto *reportPos = std::get_if<std::int64_t>(&*outcome.result);
  if (!reportPos) {
    result.error = "checker.vagent returned non-cell report";
    return result;
  }
  const auto reportCell = static_cast<CellRef>(*reportPos);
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
