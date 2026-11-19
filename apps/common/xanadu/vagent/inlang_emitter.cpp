#include "common/xanadu/vagent/inlang_emitter.hpp"

#include <charconv>
#include <cmath>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <limits>
#include <optional>
#include <ranges>
#include <set>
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
using zigzag::DimRef;
using zigzag::DimVector;
using zigzag::noCell;
using zigzag::Posward;
using zigzag::vortex::CellValue;
using zigzag::vortex::OpcodeKind;
using zigzag::vortex::VortexCore;
using zigzag::vortex::VortexStdLib;
using zigzag::vortex::VortexVM;

constexpr std::string_view kEmitterModule = "std:compiler:expr_emitter";

std::expected<std::string, std::string> loadEmitterSource() {
  static const std::string cached = []() -> std::string {
    const char *candidates[] = {
        "apps/common/xanadu/vagent/stdlib/expr_emitter.vagent",
        "../apps/common/xanadu/vagent/stdlib/expr_emitter.vagent",
        "../../apps/common/xanadu/vagent/stdlib/expr_emitter.vagent",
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
    return std::unexpected("unable to locate stdlib/expr_emitter.vagent");
  }
  return cached;
}

std::optional<CellRef> findEmitterModule(const zigzag::ArenaManifold &arena,
                                         const VortexCore &core) {
  const auto &dims = core.dims();
  if (core.home() == noCell) return std::nullopt;
  if (const auto lineageDim = core.findDimension("d.lineage")) {
    for (const CellRef mod :
         zigzag::rankAfter(arena, core.home(), *lineageDim)) {
      if (arena.textOf(mod) == kEmitterModule) return mod;
    }
  }
  if (dims.stdlib == noCell) return std::nullopt;
  for (const CellRef mod : zigzag::rankAfter(arena, core.home(), dims.stdlib)) {
    if (arena.textOf(mod) == kEmitterModule) return mod;
  }
  return std::nullopt;
}

std::optional<CellRef> findEmitterSym(const zigzag::ArenaManifold &arena,
                                      const VortexCore &core,
                                      std::string_view symName) {
  const auto mod = findEmitterModule(arena, core);
  if (!mod) return std::nullopt;
  const auto &dims = core.dims();
  for (const CellRef sym : zigzag::rankAfter(arena, *mod, dims.vars)) {
    if (arena.textOf(sym) == symName) return sym;
  }
  return std::nullopt;
}

std::optional<CellRef> findEmitterAgent(zigzag::ArenaManifold &arena,
                                        VortexCore &core, CellRef moduleCell) {
  const DimRef dirs   = core.findOrMintDimension("d.dirs");
  const DimRef agents = core.findOrMintDimension("d.agents");
  const auto nameD    = core.dims().name;
  for (const CellRef dir : zigzag::rankAfter(arena, moduleCell, dirs)) {
    for (const CellRef agent : zigzag::rankAfter(arena, dir, agents)) {
      const auto agentName = arena.linked(agent, nameD, Posward);
      if (agentName && arena.textOf(*agentName) == "ExprEmitter") return agent;
    }
  }
  for (const CellRef dir : zigzag::rankAfter(arena, core.home(), dirs)) {
    const auto dirMod = arena.linked(dir, nameD, Posward);
    if (dirMod && *dirMod != moduleCell) continue;
    for (const CellRef agent : zigzag::rankAfter(arena, dir, agents)) {
      const auto agentName = arena.linked(agent, nameD, Posward);
      if (agentName && arena.textOf(*agentName) == "ExprEmitter") return agent;
    }
  }
  for (const CellRef dir : zigzag::rankAfter(arena, core.home(), dirs)) {
    for (const CellRef agent : zigzag::rankAfter(arena, dir, agents)) {
      const auto agentName = arena.linked(agent, nameD, Posward);
      if (agentName && arena.textOf(*agentName) == "ExprEmitter") return agent;
    }
  }
  return std::nullopt;
}

bool stdlibImagePresent(const zigzag::ArenaManifold &arena,
                        const VortexCore &core) {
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
  VortexVM *vm{nullptr};

  void activate(VortexCore &core, VortexVM &v) {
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

struct EmitterImage {
  CellRef moduleCell{noCell};
  CellRef agentCell{noCell};
};

[[nodiscard]] std::optional<CellRef>
toCellRef(const std::int64_t pos) noexcept {
  if (pos <= 0 ||
      static_cast<std::uint64_t>(pos) > std::numeric_limits<CellRef>::max()) {
    return std::nullopt;
  }
  return static_cast<CellRef>(pos);
}

struct SavedHomeImageRecords {
  std::optional<CellRef> imageRecordRec;
  std::optional<CellRef> imageRecordVal;
  std::optional<CellRef> imageExtentRec;
  std::optional<CellRef> imageExtentVal;

  static SavedHomeImageRecords capture(zigzag::ArenaManifold &arena,
                                       VortexCore &core) {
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

  void restore(zigzag::ArenaManifold &arena, VortexCore &core) const {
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

struct ScopedEmitterRelocCleanup {
  zigzag::ArenaManifold &arena;
  VortexCore &core;
  VortexVM &vm;
  const MetaRuntime &meta;
  DimRef reloc;
  std::unordered_set<CellRef> preExisting;
  std::unordered_set<CellRef> preExistingCursors;
  CellRef moduleCell{noCell};
  CellRef agentCell{noCell};
  CellRef emittedHead{noCell};

  ScopedEmitterRelocCleanup(zigzag::ArenaManifold &a, VortexCore &c,
                            VortexVM &v, const MetaRuntime &m, DimRef r)
      : arena(a), core(c), vm(v), meta(m), reloc(r) {
    const auto slots = xanadu::markedRelocationSlots(arena);
    preExisting.insert(slots.begin(), slots.end());
    if (core.home() != noCell && core.dims().cursors != noCell) {
      for (const CellRef cur :
           zigzag::rankAfter(arena, core.home(), core.dims().cursors)) {
        preExistingCursors.insert(cur);
      }
    }
  }

  ~ScopedEmitterRelocCleanup() {
    if (reloc == noCell) return;
    std::unordered_set<CellRef> keep;
    if (emittedHead != noCell && arena.contains(emittedHead)) {
      const auto &dims       = core.dims();
      const DimRef refsDim   = meta.binds().dims.refs;
      const DimRef refDim    = meta.binds().dims.ref;
      const DimRef recipeDim = meta.binds().dims.recipe;
      std::vector<CellRef> queue;
      const auto enqueue = [&](CellRef c) {
        if (c == noCell || !arena.contains(c) || arena.isProvenanceCell(c)) {
          return;
        }
        if (c == core.home() || c == moduleCell || c == agentCell ||
            c == meta.binds().agentCell) {
          return;
        }
        if (keep.insert(c).second) {
          queue.push_back(c);
        }
      };
      enqueue(emittedHead);
      for (std::size_t qi = 0; qi < queue.size(); ++qi) {
        const CellRef cur = queue[qi];
        if (!zigzag::isEphemeral(cur) && !arena.holdsOwn(cur)) continue;
        if (const auto target = xanadu::relocationTarget(arena, cur)) {
          enqueue(*target);
        }
        if (refsDim != noCell && refDim != noCell) {
          if (const auto rfFirst = arena.linked(cur, refsDim, Posward)) {
            for (const auto rec : zigzag::rank(arena, *rfFirst, dims.step)) {
              enqueue(rec);
              if (const auto marked = arena.linked(rec, refDim, Posward)) {
                enqueue(*marked);
              }
            }
          }
        }
        if (recipeDim != noCell) {
          if (const auto rFirst = arena.linked(cur, recipeDim, Posward)) {
            for (const auto m : zigzag::rank(arena, *rFirst, dims.step)) {
              enqueue(m);
              if (const auto pos = arena.asInt64(m);
                  pos && *pos != 1 && *pos != -1) {
                if (const auto target = toCellRef(*pos)) {
                  enqueue(*target);
                }
              }
            }
          }
        }
        for (const auto &edge : arena.dimensionsOf(cur)) {
          const auto dimName = arena.textOf(edge.dim);
          if (dimName == "d.lineage" || dimName == "d.dims" ||
              dimName == "d.stdlib" || dimName == "d.dirs" ||
              dimName == "d.agents" || dimName == "d.cursors" ||
              dimName == "d.pinning-cursors") {
            continue;
          }
          enqueue(edge.pos);
          enqueue(edge.neg);
        }
      }
    }
    for (const CellRef slot : xanadu::markedRelocationSlots(arena)) {
      if (!zigzag::isEphemeral(slot)) continue;
      if (preExisting.contains(slot) || keep.contains(slot)) continue;
      zigzag::expectWritten(arena.unlink(slot, reloc, Posward));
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

  ScopedEmitterRelocCleanup(const ScopedEmitterRelocCleanup &) = delete;
  ScopedEmitterRelocCleanup &
  operator=(const ScopedEmitterRelocCleanup &)                       = delete;
  ScopedEmitterRelocCleanup(ScopedEmitterRelocCleanup &&)            = delete;
  ScopedEmitterRelocCleanup &operator=(ScopedEmitterRelocCleanup &&) = delete;
};

std::expected<EmitterImage, std::string>
ensureExprEmitter(zigzag::ArenaManifold &arena, VortexCore &core,
                  VortexVM &vm) {
  if (const auto mod = findEmitterModule(arena, core)) {
    if (const auto agent = findEmitterAgent(arena, core, *mod)) {
      return EmitterImage{*mod, *agent};
    }
  }

  const auto source = loadEmitterSource();
  if (!source) return std::unexpected(source.error());

  auto artifacts = compileArtifacts(*source);
  if (!artifacts) {
    std::string detail;
    for (const auto &d : artifacts.error()) {
      if (!detail.empty()) detail += "; ";
      detail += formatDiagnostic(d);
    }
    return std::unexpected(
        std::format("expr_emitter.vagent compile failed: {}", detail));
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
        std::format("expr_emitter.vagent lower failed: {}", detail));
  }

  const auto mod   = findEmitterModule(arena, core);
  const auto agent = mod ? findEmitterAgent(arena, core, *mod)
                         : (image->agentCell != noCell
                                ? std::optional<CellRef>{image->agentCell}
                                : std::nullopt);
  if (!mod || !agent) {
    return std::unexpected(
        "std:compiler:expr_emitter lowered without ExprEmitter agent");
  }

  // Park the lowered compiler-internal module and its directory off d.stdlib /
  // d.dirs onto core.home() + d.lineage (which promote() skips) so a subsequent
  // regenesisCycle / promote on the caller's arena does not traverse the huge
  // compiler module graph through core.home().
  const DimRef lineageDim = core.findOrMintDimension("d.lineage");
  const DimRef dirsDim    = core.findOrMintDimension("d.dirs");
  unlinkRank(arena, *mod, core.dims().stdlib);
  zigzag::expectWritten(
      arena.link(zigzag::rankTail(arena, core.home(), lineageDim), lineageDim,
                 Posward, *mod));
  if (image->directory != noCell && arena.contains(image->directory)) {
    unlinkRank(arena, image->directory, dirsDim);
    zigzag::expectWritten(arena.link(zigzag::rankTail(arena, *mod, dirsDim),
                                     dirsDim, Posward, image->directory));
  }

  return EmitterImage{*mod, *agent};
}

} // namespace

InlangEmitResult runInlangEmitter(zigzag::ArenaManifold &arena,
                                  VortexCore &core, VortexVM &vm,
                                  MetaRuntime &meta, std::string_view label,
                                  CellRef r1Root,
                                  std::optional<CellRef> params) {
  InlangEmitResult result;
  result.label = std::string(label);

  if (!arena.contains(r1Root)) {
    result.error = "invalid R1 AST root cell";
    return result;
  }

  std::ignore          = core.findOrMintDimension("d.owner");
  const DimRef verbDim = core.findOrMintDimension("d.verb");
  const DimRef varslot = core.findOrMintDimension("d.varslot");
  const DimRef reloc   = meta.binds().dims.meshRelocation != noCell
                             ? meta.binds().dims.meshRelocation
                             : core.findOrMintDimension("d.mesh.relocation");
  const DimRef stateAg = core.findOrMintDimension("d.stateagent");
  const DimRef clauseD = core.findOrMintDimension("d.clause");

  ScopedHostOp hostOpGuard;
  const bool hadStdlib = stdlibImagePresent(arena, core);
  if (!hadStdlib && arena.liveMarks() == 0) {
    hostOpGuard.activate(core, vm);
  }

  // Snapshot pre-existing relocation marks before lowering or running
  // expr_emitter.vagent so only newly created compiler-internal marks (outside
  // the emitted fragment's subgraph) are stripped on exit.
  ScopedEmitterRelocCleanup relocCleanup(arena, core, vm, meta, reloc);

  const auto image = ensureExprEmitter(arena, core, vm);
  if (!image) {
    result.error = image.error();
    return result;
  }
  relocCleanup.moduleCell = image->moduleCell;
  relocCleanup.agentCell  = image->agentCell;

  if (hadStdlib && hostOpGuard.vm == nullptr && arena.liveMarks() == 0) {
    bool hostOpActive = false;
    if (const auto probeSym =
            findEmitterSym(arena, core, "emitter_probe_host")) {
      if (const auto probeHead =
              arena.linked(*probeSym, core.dims().values, Posward)) {
        const auto probe = meta.runFragment(*probeHead, {});
        hostOpActive     = probe.refusal == MetaRunOutcome::Refusal::None &&
                       probe.produced && probe.result.has_value() &&
                       std::holds_alternative<std::int64_t>(*probe.result) &&
                       std::get<std::int64_t>(*probe.result) > 0;
      }
    }
    if (!hostOpActive) {
      hostOpGuard.activate(core, vm);
    }
  }

  const auto &dims        = core.dims();
  const CellRef agentCell = image->agentCell;

  const auto refCell = [&](CellRef referent) -> CellRef {
    const CellRef box =
        arena.makeScalarCell(static_cast<std::int64_t>(referent));
    xanadu::markCellRelocation(arena, core, box);
    return box;
  };

  const auto storeVar = [&](CellRef rec, const CellValue &val) {
    if (const auto holder = arena.linked(rec, dims.values, Posward)) {
      if (arena.linked(*holder, varslot, Posward)) {
        std::ignore = core.writeValue(*holder, 0, std::nullopt, val);
        if (const auto stale = arena.linked(*holder, reloc, Posward)) {
          zigzag::expectWritten(arena.unlink(*holder, reloc, Posward));
        }
        return;
      }
      zigzag::expectWritten(arena.unlink(rec, dims.values, Posward));
    }
    const auto value = std::visit(
        [&](const auto &v) -> CellRef {
          using V = std::decay_t<decltype(v)>;
          if constexpr (std::is_same_v<V, std::string>)
            return arena.makeCell(v);
          else
            return arena.makeScalarCell(v);
        },
        val);
    zigzag::expectWritten(arena.link(rec, dims.values, Posward, value));
  };

  const auto storeVarRef = [&](CellRef rec, CellRef referent) {
    if (referent == noCell) {
      storeVar(rec, CellValue{std::int64_t{0}});
      return;
    }
    if (const auto holder = arena.linked(rec, dims.values, Posward)) {
      if (arena.linked(*holder, varslot, Posward)) {
        std::ignore =
            core.writeValue(*holder, 0, std::nullopt,
                            CellValue{static_cast<std::int64_t>(referent)});
        if (!arena.linked(*holder, reloc, Posward)) {
          zigzag::expectWritten(
              arena.link(*holder, reloc, Posward, arena.makeCell("cell")));
        }
        return;
      }
      zigzag::expectWritten(arena.unlink(rec, dims.values, Posward));
    }
    zigzag::expectWritten(
        arena.link(rec, dims.values, Posward, refCell(referent)));
  };

  const auto setAgentCellVar = [&](std::string_view name, CellRef target) {
    if (const auto rec = varsRecord(arena, core, agentCell, name, false)) {
      storeVarRef(*rec, target);
    }
  };
  const auto setAgentScalarVar = [&](std::string_view name,
                                     const CellValue &val) {
    if (const auto rec = varsRecord(arena, core, agentCell, name, false)) {
      storeVar(*rec, val);
    }
  };

  const bool hasParams =
      params.has_value() && *params != noCell && arena.contains(*params);

  setAgentCellVar("in_node", r1Root);
  setAgentCellVar("in_params", hasParams ? *params : agentCell);
  setAgentScalarVar("in_has_params",
                    CellValue{static_cast<std::int64_t>(hasParams ? 1 : 0)});
  setAgentScalarVar("in_label", CellValue{std::string(label)});
  setAgentScalarVar("emit_root_always", CellValue{std::int64_t{1}});

  const CellRef cursor =
      vm.spawnCursor(vm.mintOpcode(OpcodeKind::Halt), "inlang_emitter");
  struct ScopedCursorDispose {
    VortexVM &vm;
    CellRef cursor;
    ~ScopedCursorDispose() { vm.disposeCursor(cursor); }
  } cursorGuard{vm, cursor};
  constexpr std::size_t kEmitCycleBudget = 10'000'000;

  struct SpineTail {
    CellValue value;
    CellRef head;
  };
  std::string spineError;

  std::function<bool(CellRef, const std::vector<CellValue> &,
                     std::optional<SpineTail> *)>
      runSpine;

  const auto runHostStep =
      [&](CellRef step, const std::vector<CellValue> &spineArgs) -> bool {
    const auto verbCell = arena.linked(step, verbDim, Posward);
    if (!verbCell) {
      spineError = "missing d.verb on spine step";
      return false;
    }
    const auto verb  = arena.textOf(*verbCell);
    const auto field = [&](std::string_view name) -> CellRef {
      if (const auto rec = varsRecord(arena, core, step, name, false)) {
        if (const auto value = arena.linked(*rec, dims.values, Posward)) {
          return *value;
        }
      }
      return noCell;
    };
    const CellRef bindAgent =
        arena.linked(step, stateAg, Posward).value_or(agentCell);

    if (verb.starts_with("meta:")) {
      const auto metaVerb = verb.substr(5);
      const std::function<CellValue(CellRef)> evalMetaArg =
          [&](CellRef argCell) -> CellValue {
        if (argCell == noCell) return CellValue{std::int64_t{0}};
        if (const auto rec = varsRecord(arena, core, argCell, "kind", false)) {
          if (const auto v = arena.linked(*rec, dims.values, Posward)) {
            const auto kindStr = arena.textOf(*v);
            if (kindStr == "subfrag") {
              if (const auto headRef = arena.asInt64(argCell)) {
                const auto outcome =
                    meta.runFragment(static_cast<CellRef>(*headRef), spineArgs,
                                     cursor, kEmitCycleBudget);
                if (outcome.refusal == MetaRunOutcome::Refusal::None &&
                    outcome.produced && outcome.result) {
                  return *outcome.result;
                }
              }
            } else if (kindStr == "ident") {
              const auto varName = arena.textOf(argCell);
              if (const auto r =
                      varsRecord(arena, core, agentCell, varName, false)) {
                if (const auto val = arena.linked(*r, dims.values, Posward)) {
                  if (const auto n = arena.asInt64(*val)) return CellValue{*n};
                  if (const auto d = arena.asDouble(*val)) return CellValue{*d};
                  if (const auto b = arena.asBool(*val)) return CellValue{*b};
                  return CellValue{std::string{arena.textOf(*val)}};
                }
              }
              return CellValue{std::string{varName}};
            } else if (kindStr == "list") {
              return CellValue{static_cast<std::int64_t>(argCell)};
            } else if (kindStr == "cellref") {
              if (const auto target = arena.asInt64(argCell)) {
                return evalMetaArg(static_cast<CellRef>(*target));
              }
            }
          }
        }
        if (const auto n = arena.asInt64(argCell)) return CellValue{*n};
        if (const auto d = arena.asDouble(argCell)) return CellValue{*d};
        if (const auto b = arena.asBool(argCell)) return CellValue{*b};
        return CellValue{std::string{arena.textOf(argCell)}};
      };

      const auto asCell = [&](const CellValue &cv) -> CellRef {
        if (std::holds_alternative<std::int64_t>(cv)) {
          return static_cast<CellRef>(std::get<std::int64_t>(cv));
        }
        return noCell;
      };
      const auto asStr = [&](const CellValue &cv) -> std::string {
        if (std::holds_alternative<std::string>(cv)) {
          return std::get<std::string>(cv);
        }
        if (std::holds_alternative<std::int64_t>(cv)) {
          return std::to_string(std::get<std::int64_t>(cv));
        }
        return {};
      };
      const auto noneRef = static_cast<std::int64_t>(core.noneCell());
      const auto optCell = [&](std::optional<CellRef> v) -> CellValue {
        return v ? CellValue{static_cast<std::int64_t>(*v)}
                 : CellValue{noneRef};
      };
      const auto optStr = [&](std::optional<std::string> v) -> CellValue {
        return v ? CellValue{*v} : CellValue{noneRef};
      };

      std::vector<CellValue> metaArgs;
      if (const auto payload = field("payload"); payload != noCell) {
        for (const CellRef argCell :
             zigzag::rankAfter(arena, payload, dims.step)) {
          metaArgs.push_back(evalMetaArg(argCell));
        }
      }

      std::optional<CellValue> resVal;
      if (metaVerb == "register") {
        if (metaArgs.empty()) return false;
        auto res = meta.registerCode(asCell(metaArgs[0]));
        if (!res) {
          spineError = std::format("register failed: {}", res.error());
          return false;
        }
        resVal = CellValue{static_cast<std::int64_t>(*res)};
      } else if (metaVerb == "validate") {
        if (metaArgs.empty()) return false;
        auto rep = meta.validate(asCell(metaArgs[0]));
        if (!rep.ok) {
          spineError = std::format("validate failed: {}", rep.detail);
        }
        resVal = CellValue{rep.ok};
      } else if (metaVerb == "dim_named") {
        if (metaArgs.empty()) return false;
        resVal = optCell(meta.dimNamed(asStr(metaArgs[0])));
      } else if (metaVerb == "head_of") {
        if (metaArgs.empty()) return false;
        resVal = metaArgs[0];
      } else if (metaVerb == "var_of") {
        if (metaArgs.size() < 2) return false;
        resVal = optCell(meta.varOf(asCell(metaArgs[0]), asStr(metaArgs[1])));
      } else if (metaVerb == "label_of") {
        if (metaArgs.empty()) return false;
        resVal = optStr(meta.labelOf(asCell(metaArgs[0])));
      } else if (metaVerb == "value_of") {
        if (metaArgs.empty()) return false;
        resVal = meta.valueOf(asCell(metaArgs[0])).value_or(CellValue{noneRef});
      } else if (metaVerb == "make_cell") {
        if (metaArgs.empty()) return false;
        CellRef freshCell = noCell;
        const auto &val   = metaArgs[0];
        if (std::holds_alternative<std::int64_t>(val)) {
          freshCell = arena.makeScalarCell(std::get<std::int64_t>(val));
        } else if (std::holds_alternative<double>(val)) {
          freshCell = arena.makeScalarCell(std::get<double>(val));
        } else if (std::holds_alternative<bool>(val)) {
          freshCell = arena.makeScalarCell(std::get<bool>(val));
        } else if (std::holds_alternative<std::string>(val)) {
          freshCell = arena.makeCell(std::get<std::string>(val));
        } else {
          freshCell = arena.makeCell();
        }
        resVal = CellValue{static_cast<std::int64_t>(freshCell)};
      } else if (metaVerb == "program") {
        resVal = CellValue{static_cast<std::int64_t>(core.home())};
      } else if (metaVerb == "agent_cell") {
        resVal = CellValue{static_cast<std::int64_t>(agentCell)};
      } else if (metaVerb == "none_cell") {
        resVal = CellValue{static_cast<std::int64_t>(core.noneCell())};
      } else if (metaVerb == "str_to_double") {
        if (metaArgs.empty()) return false;
        auto spelling = asStr(metaArgs[0]);
        std::erase(spelling, '_');
        double value{};
        const auto parsed = std::from_chars(
            spelling.data(), spelling.data() + spelling.size(), value);
        resVal = CellValue{(parsed.ec == std::errc{} &&
                            parsed.ptr == spelling.data() + spelling.size() &&
                            std::isfinite(value))
                               ? value
                               : 0.0};
      } else if (metaVerb == "build_fragment") {
        if (metaArgs.empty()) return false;
        const CellRef specCell = asCell(metaArgs[0]);
        auto bf                = meta.buildFragmentFromSpec(specCell);
        if (!bf) {
          spineError = "build_fragment returned none";
        } else {
          // Ensure every covered body cell in spec +d.refs that holds an
          // internal ephemeral CellRef (control-op target ref-boxes, list/
          // record head ref-boxes, bootstrap slot ref-boxes) is marked for
          // P16 relocation and recorded on head +d.refs so P16 checkpoint +
          // runGenesis relocates and rehydrates it alongside recipe members.
          const CellRef head     = *bf;
          const DimRef refsDim   = meta.binds().dims.refs;
          const DimRef refDim    = meta.binds().dims.ref;
          const DimRef recipeDim = meta.binds().dims.recipe;
          std::vector<CellRef> bodyCells;
          if (refsDim != noCell) {
            if (const auto rFirst = arena.linked(specCell, refsDim, Posward)) {
              for (const auto r : zigzag::rank(arena, *rFirst, dims.step)) {
                if (arena.linked(r, dims.name, Posward)) continue;
                if (const auto cPos = arena.asInt64(r)) {
                  if (const auto c = toCellRef(*cPos); c && arena.contains(*c))
                    bodyCells.push_back(*c);
                }
              }
            }
          }
          std::set<CellRef> internal{head};
          if (recipeDim != noCell) {
            if (const auto mFirst = arena.linked(head, recipeDim, Posward)) {
              for (const auto m : zigzag::rank(arena, *mFirst, dims.step)) {
                if (const auto pos = arena.asInt64(m);
                    pos && *pos != 1 && *pos != -1) {
                  if (const auto c = toCellRef(*pos)) {
                    internal.insert(*c);
                  }
                }
              }
            }
          }
          std::set<CellRef> alreadyInRefs;
          CellRef refsTail = noCell;
          if (refsDim != noCell && refDim != noCell) {
            if (const auto rfFirst = arena.linked(head, refsDim, Posward)) {
              for (const auto rec : zigzag::rank(arena, *rfFirst, dims.step)) {
                refsTail = rec;
                if (const auto m = arena.linked(rec, refDim, Posward)) {
                  alreadyInRefs.insert(*m);
                }
              }
            }
          }
          const auto nonePos = static_cast<std::int64_t>(core.noneCell());
          const auto emptyListPos =
              static_cast<std::int64_t>(core.emptyListCell());
          const auto recordSentinelIfNeeded = [&](CellRef cell) {
            if (alreadyInRefs.contains(cell)) return;
            if (refsDim == noCell || refDim == noCell) return;
            if (arena.valueKindOf(cell) != xanadu::ValueKind::Int64) return;
            const auto pos = arena.asInt64(cell);
            if (!pos || (*pos != nonePos && *pos != emptyListPos)) return;
            const CellRef rec = arena.makeCell();
            zigzag::expectWritten(arena.link(rec, refDim, Posward, cell));
            zigzag::expectWritten(arena.link(
                rec, dims.name, Posward,
                arena.makeCell(*pos == nonePos ? "$none" : "$empty_list")));
            zigzag::expectWritten(arena.link(rec, dims.grab, Posward,
                                             arena.makeCell("sentinel")));
            if (refsTail == noCell) {
              zigzag::expectWritten(arena.link(head, refsDim, Posward, rec));
            } else {
              zigzag::expectWritten(
                  arena.link(refsTail, dims.step, Posward, rec));
            }
            refsTail = rec;
            alreadyInRefs.insert(cell);
          };
          for (const CellRef c : bodyCells) {
            recordSentinelIfNeeded(c);
            for (const CellRef opIn : core.inputsOf(c)) {
              recordSentinelIfNeeded(opIn);
            }
          }
          for (const CellRef c : bodyCells) {
            if (alreadyInRefs.contains(c)) continue;
            if (arena.valueKindOf(c) != xanadu::ValueKind::Int64) continue;
            const auto pos = arena.asInt64(c);
            if (!pos) continue;
            const auto target = toCellRef(*pos);
            if (!target || !zigzag::isEphemeral(*target) ||
                !arena.contains(*target) || !internal.contains(*target)) {
              continue;
            }
            if (!arena.linked(c, reloc, Posward)) {
              xanadu::markCellRelocation(arena, core, c);
            }
            const CellRef rec = arena.makeCell();
            zigzag::expectWritten(arena.link(rec, refDim, Posward, c));
            if (refsTail == noCell) {
              zigzag::expectWritten(arena.link(head, refsDim, Posward, rec));
            } else {
              zigzag::expectWritten(
                  arena.link(refsTail, dims.step, Posward, rec));
            }
            refsTail = rec;
            alreadyInRefs.insert(c);
          }
        }
        resVal = optCell(bf);
      } else if (metaVerb == "grab_of") {
        if (metaArgs.empty()) return false;
        resVal = optCell(meta.grabOf(asCell(metaArgs[0])));
      } else if (metaVerb == "step_of") {
        if (metaArgs.empty()) return false;
        resVal = optCell(meta.stepOf(asCell(metaArgs[0])));
      } else if (metaVerb == "values_of") {
        if (metaArgs.empty()) return false;
        resVal = optCell(meta.valuesOf(asCell(metaArgs[0])));
      } else if (metaVerb == "set_values") {
        if (metaArgs.size() < 2) return false;
        resVal =
            CellValue{meta.setValues(asCell(metaArgs[0]), asCell(metaArgs[1]))};
      } else if (metaVerb == "set_var") {
        if (metaArgs.size() < 3) return false;
        resVal = CellValue{meta.setVar(asCell(metaArgs[0]), asStr(metaArgs[1]),
                                       asCell(metaArgs[2]))};
      } else if (metaVerb == "link_of") {
        if (metaArgs.size() < 2) return false;
        resVal = optCell(meta.linkOf(asCell(metaArgs[0]), asStr(metaArgs[1])));
      } else if (metaVerb == "link_or") {
        if (metaArgs.size() < 3) return false;
        resVal = CellValue{static_cast<std::int64_t>(meta.linkOr(
            asCell(metaArgs[0]), asStr(metaArgs[1]), asCell(metaArgs[2])))};
      } else if (metaVerb == "links_of") {
        if (metaArgs.size() < 2) return false;
        CellRef outHead = arena.makeCell("List");
        for (CellRef c :
             meta.linksOf(asCell(metaArgs[0]), asStr(metaArgs[1]))) {
          zigzag::expectWritten(arena.link(
              zigzag::rankTail(arena, outHead, dims.step), dims.step, Posward,
              arena.makeScalarCell(static_cast<std::int64_t>(c))));
        }
        resVal = CellValue{static_cast<std::int64_t>(outHead)};
      } else if (metaVerb == "set_link") {
        if (metaArgs.size() < 3) return false;
        resVal = CellValue{meta.setLink(asCell(metaArgs[0]), asStr(metaArgs[1]),
                                        asCell(metaArgs[2]))};
      } else if (metaVerb == "append_link") {
        if (metaArgs.size() < 3) return false;
        resVal = CellValue{meta.appendLink(
            asCell(metaArgs[0]), asStr(metaArgs[1]), asCell(metaArgs[2]))};
      } else if (metaVerb == "mint_op") {
        if (metaArgs.empty()) return false;
        std::optional<CellRef> minted;
        std::string opLabel;
        if (metaArgs.size() > 1) {
          if (const auto *s = std::get_if<std::string>(&metaArgs[1])) {
            opLabel = *s;
          }
        }
        if (const auto *i = std::get_if<std::int64_t>(&metaArgs[0])) {
          minted = meta.mintOpKind(*i, opLabel);
        } else if (const auto *s = std::get_if<std::string>(&metaArgs[0])) {
          minted = meta.mintOpNamed(*s, opLabel);
        }
        resVal = optCell(minted);
      } else if (metaVerb == "op_bind_in" || metaVerb == "op_bind_out") {
        if (metaArgs.size() < 2) return false;
        const auto op   = asCell(metaArgs[0]);
        const auto cell = asCell(metaArgs[1]);
        const bool ok   = metaVerb == "op_bind_in" ? meta.bindOpInput(op, cell)
                                                   : meta.bindOpOutput(op, cell);
        resVal          = CellValue{ok};
      } else {
        spineError = std::format("unsupported meta verb '{}'", metaVerb);
        return false;
      }

      CellRef boundVarCell = field("out");
      if (boundVarCell == noCell) boundVarCell = field("result");
      if (boundVarCell != noCell && resVal) {
        const auto varName = arena.textOf(boundVarCell);
        if (const auto rec =
                varsRecord(arena, core, bindAgent, varName, true)) {
          storeVar(*rec, *resVal);
        }
      }
      return true;
    }

    if (verb == "member:call") {
      const auto targetCell = field("target");
      const auto symNum     = targetCell != noCell ? arena.asInt64(targetCell)
                                                   : std::optional<std::int64_t>{};
      if (!symNum) return false;
      const auto symCell    = static_cast<CellRef>(*symNum);
      const auto methodCell = arena.linked(symCell, dims.values, Posward);
      if (!methodCell || !arena.contains(*methodCell)) return false;

      const auto evalMemberArg = [&](CellRef argCell) -> CellValue {
        if (argCell == noCell) return CellValue{std::int64_t{0}};
        if (const auto rec = varsRecord(arena, core, argCell, "kind", false)) {
          if (const auto v = arena.linked(*rec, dims.values, Posward)) {
            const auto kind = arena.textOf(*v);
            if (kind == "slot") {
              if (const auto slotRef = arena.asInt64(argCell)) {
                return meta.factValue(static_cast<CellRef>(*slotRef));
              }
            } else if (kind == "subfrag") {
              if (const auto headRef = arena.asInt64(argCell)) {
                const auto outcome =
                    meta.runFragment(static_cast<CellRef>(*headRef), spineArgs,
                                     cursor, kEmitCycleBudget);
                if (outcome.refusal == MetaRunOutcome::Refusal::None &&
                    outcome.produced && outcome.result) {
                  return *outcome.result;
                }
              }
            }
          }
        }
        if (const auto n = arena.asInt64(argCell)) return CellValue{*n};
        if (const auto d = arena.asDouble(argCell)) return CellValue{*d};
        if (const auto b = arena.asBool(argCell)) return CellValue{*b};
        return CellValue{std::string{arena.textOf(argCell)}};
      };

      std::vector<CellValue> callArgs;
      if (const auto payload = field("payload"); payload != noCell) {
        for (const CellRef argCell :
             zigzag::rankAfter(arena, payload, dims.step)) {
          callArgs.push_back(evalMemberArg(argCell));
        }
      }

      std::optional<SpineTail> tail;
      if (!runSpine(*methodCell, callArgs, &tail)) return false;
      CellRef boundVarCell = field("out");
      if (boundVarCell == noCell) boundVarCell = field("result");
      if (boundVarCell == noCell || !tail) return true;
      const auto varName = arena.textOf(boundVarCell);
      const bool refResult =
          std::holds_alternative<std::int64_t>(tail->value) &&
          meta.resultIsRefTyped(tail->head);
      if (const auto rec = varsRecord(arena, core, bindAgent, varName, true)) {
        if (refResult) {
          storeVarRef(
              *rec, static_cast<CellRef>(std::get<std::int64_t>(tail->value)));
        } else {
          storeVar(*rec, tail->value);
        }
      }
      return true;
    }

    spineError = std::format("unsupported spine verb '{}'", verb);
    return false;
  };

  runSpine = [&](CellRef clause, const std::vector<CellValue> &args,
                 std::optional<SpineTail> *tailOut) -> bool {
    std::optional<CellValue> tail;
    CellRef tailHead = noCell;
    std::vector<CellRef> letCells;
    if (const auto lrec = varsRecord(arena, core, clause, "lets", false)) {
      if (const auto lchain = arena.linked(*lrec, dims.values, Posward)) {
        for (const CellRef lv : zigzag::rankAfter(arena, *lchain, dims.step)) {
          if (const auto idx = arena.asInt64(lv)) {
            letCells.push_back(static_cast<CellRef>(*idx));
          }
        }
      }
    }

    for (const CellRef member : zigzag::rankAfter(arena, clause, dims.step)) {
      if (const auto grec = varsRecord(arena, core, member, "guard", false)) {
        if (const auto gchain = arena.linked(*grec, dims.values, Posward)) {
          bool skip = false;
          for (const CellRef gv :
               zigzag::rankAfter(arena, *gchain, dims.step)) {
            const auto head = arena.asInt64(gv);
            if (!head) continue;
            const auto outcome = meta.runFragment(
                static_cast<CellRef>(*head), args, cursor, kEmitCycleBudget);
            if (outcome.refusal != MetaRunOutcome::Refusal::None) {
              spineError = std::format(
                  "guard [{}]: {}",
                  meta.labelOf(static_cast<CellRef>(*head)).value_or("?"),
                  outcome.detail.empty() ? "guard fragment refused"
                                         : outcome.detail);
              return false;
            }
            const bool pass = outcome.produced && outcome.result &&
                              std::holds_alternative<bool>(*outcome.result) &&
                              std::get<bool>(*outcome.result);
            if (!pass) {
              skip = true;
              break;
            }
          }
          if (skip) continue;
        }
      }

      if (const auto verbLink = arena.linked(member, verbDim, Posward)) {
        const bool memberCall = arena.textOf(*verbLink) == "member:call";
        std::vector<std::pair<CellRef, CellValue>> saved;
        if (memberCall) {
          for (const CellRef lc : letCells) {
            if (const auto v = core.render(lc)) saved.emplace_back(lc, *v);
          }
        }
        const bool ok = runHostStep(member, args);
        if (memberCall) {
          for (const auto &[lc, v] : saved) {
            std::ignore = core.writeValue(lc, 0, std::nullopt, v);
          }
        }
        if (!ok) return false;
      } else {
        const auto outcome =
            meta.runFragment(member, args, cursor, kEmitCycleBudget);
        if (outcome.refusal != MetaRunOutcome::Refusal::None) {
          spineError =
              std::format("member [{}]: {}", meta.labelOf(member).value_or("?"),
                          outcome.detail.empty() ? "segment fragment refused"
                                                 : outcome.detail);
          return false;
        }
        if (outcome.produced && outcome.result) {
          tail     = *outcome.result;
          tailHead = member;
        }
      }
    }
    if (tailOut && tail) *tailOut = SpineTail{*tail, tailHead};
    return true;
  };

  const auto emitSym = findEmitterSym(arena, core, "EmitExprFrag");
  if (!emitSym) {
    result.error = "std:compiler:expr_emitter missing EmitExprFrag symbol";
    return result;
  }
  const auto clauses = zigzag::rankAfter(arena, *emitSym, clauseD) |
                       std::ranges::to<std::vector>();
  if (clauses.empty()) {
    result.error = "EmitExprFrag has no clause";
    return result;
  }

  const auto occTerm = arena.makeCell("EmitExprFrag");
  if (!runSpine(clauses.front(),
                {CellValue{static_cast<std::int64_t>(occTerm)}}, nullptr)) {
    result.error = spineError.empty() ? "expr_emitter.vagent execution failed"
                                      : spineError;
    return result;
  }

  CellRef head = noCell;
  if (const auto xrec = varsRecord(arena, core, agentCell, "xhead", false)) {
    if (const auto val = arena.linked(*xrec, dims.values, Posward)) {
      if (const auto pos = arena.asInt64(*val)) {
        head = static_cast<CellRef>(*pos);
      }
    }
  }
  if (head == noCell || head == core.noneCell() || !arena.contains(head)) {
    result.error = spineError.empty() ? "expr_emitter.vagent produced no head"
                                      : spineError;
    return result;
  }

  relocCleanup.emittedHead = head;
  result.ok                = true;
  result.head              = head;
  return result;
}

} // namespace xanadu::vagent
