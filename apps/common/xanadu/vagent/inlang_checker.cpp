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
#include <variant>

#include "common/xanadu/vagent/decls.hpp"
#include "common/xanadu/vagent/frontend.hpp"
#include "common/xanadu/vagent/meta.hpp"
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
  const auto &dims = core.dims();
  if (core.home() == noCell || dims.stdlib == noCell) return std::nullopt;
  for (const CellRef mod : zigzag::rankAfter(arena, core.home(), dims.stdlib)) {
    if (arena.textOf(mod) != "std:compiler:checker") continue;
    for (const CellRef sym : zigzag::rankAfter(arena, mod, dims.vars)) {
      if (arena.textOf(sym) != symName) continue;
      const auto head = arena.linked(sym, dims.values, Posward);
      if (head && arena.contains(*head)) return *head;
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

std::expected<CellRef, std::string>
ensureCheckerR1Head(zigzag::ArenaManifold &arena,
                    zigzag::vortex::VortexCore &core,
                    zigzag::vortex::VortexVM &vm) {
  if (const auto existing = findCheckerSym(arena, core, "check_r1")) {
    return *existing;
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

  auto image = lowerProgram(artifacts->program, core, vm, {},
                            &artifacts->expansion, &artifacts->fragmentInfo);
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
    return *head;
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

  const auto head = ensureCheckerR1Head(arena, core, vm);
  if (!head) {
    result.error = head.error();
    return result;
  }

  if (hadStdlib && hostOpGuard.vm == nullptr && arena.liveMarks() == 0) {
    bool hostOpActive = false;
    if (const auto probeHead = findCheckerSym(arena, core, "r1_probe_host")) {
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
      meta.runFragment(*head,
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
