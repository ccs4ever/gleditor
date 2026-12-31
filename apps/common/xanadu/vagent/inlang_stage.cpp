#include "common/xanadu/vagent/inlang_stage.hpp"

#include <filesystem>
#include <format>
#include <fstream>
#include <map>
#include <optional>
#include <ranges>
#include <sstream>
#include <unordered_set>
#include <variant>

#include "common/xanadu/vagent/decls.hpp"
#include "common/xanadu/vagent/frontend.hpp"
#include "common/xanadu/vagent/module.hpp"
#include "common/xanadu/vagent/records.hpp"
#include "common/xanadu/vortex/vortex_stdlib.hpp"
#include "common/xanadu/zigzag/cell_views.hpp"
#include "common/xanadu/zigzag/dim_vector.hpp"

namespace xanadu::vagent {

namespace {

using zigzag::ArenaManifold;
using zigzag::CellRef;
using zigzag::DimRef;
using zigzag::Posward;
using zigzag::vortex::CellValue;
using zigzag::vortex::VortexCore;
using zigzag::vortex::VortexStdLib;
using zigzag::vortex::VortexVM;

std::expected<std::string, std::string>
loadStageSource(const std::string_view file) {
  static std::map<std::string, std::string, std::less<>> cached;
  if (const auto found = cached.find(file); found != cached.end())
    return found->second;
  const std::string name =
      std::format("apps/common/xanadu/vagent/stdlib/{}.vagent", file);
  for (const char *const up : {"", "../", "../../"}) {
    std::ifstream input(up + name);
    if (!input.is_open()) continue;
    std::ostringstream text;
    text << input.rdbuf();
    return cached.emplace(file, text.str()).first->second;
  }
  return std::unexpected(std::format("unable to locate {}", name));
}

/// The module's declaration table. lowerProgram leaves a module's table as a
/// free cell named by its path; ensureStage parks it on core.home()'s
/// d.lineage rank (which promote() skips). A module registered on d.stdlib
/// answers through its declarations payload.
std::optional<CellRef> findTable(ArenaManifold &arena, VortexCore &core,
                                 const std::string_view module) {
  if (!zigzag::present(core.home())) return std::nullopt;
  if (const auto lineage = core.findDimension("d.lineage"))
    for (const CellRef table : zigzag::rankAfter(arena, core.home(), *lineage))
      if (arena.textOf(table) == module) return table;
  const auto &dims = core.dims();
  if (!zigzag::present(dims.stdlib)) return std::nullopt;
  for (const CellRef mod : zigzag::rankAfter(arena, core.home(), dims.stdlib))
    if (arena.textOf(mod) == module)
      if (const auto table = declarationTable(arena, core, mod)) return table;
  return std::nullopt;
}

/// The head of the def @p name, parked or not, if this VM can run it.
std::optional<CellRef> findHead(ArenaManifold &arena, VortexCore &core,
                                const VortexVM &vm, const CellRef table,
                                const std::string_view name) {
  const auto sym = declarationNamed(arena, core, table, name);
  if (!sym) return std::nullopt;
  auto head = arena.linked(*sym, core.dims().values, Posward);
  if (!head)
    if (const auto lineage = core.findDimension("d.lineage"))
      head = arena.linked(*sym, *lineage, Posward);
  const auto along = core.findDimension("d.entry");
  if (!head || !along || !arena.contains(*head)) return std::nullopt;
  const auto entry = arena.linked(*head, *along, Posward);
  if (!entry || !arena.contains(*entry) || !vm.hasOpcodeKind(*entry))
    return std::nullopt;
  return head;
}

/// The host operations a stage calls, for a VM that has no handler yet.
struct ScopedHostOp {
  std::optional<VortexStdLib> stdlib;
  VortexVM *vm{nullptr};

  ScopedHostOp(const ArenaManifold &arena, VortexCore &core, VortexVM &v) {
    // The stdlib bootstraps with whoever installs the handler, so an installed
    // handler means std:zigzag is live and must survive this pass untouched.
    if (v.hasHostOpHandler() || arena.liveMarks() != 0) return;
    stdlib.emplace(core, v);
    vm = &v;
    vm->setHostOpHandler(
        [this](CellRef op, const std::vector<CellValue> &inputs) {
          return stdlib->serviceHostOp(op, inputs);
        });
  }
  ~ScopedHostOp() {
    if (vm != nullptr) vm->setHostOpHandler({});
  }
  ScopedHostOp(const ScopedHostOp &)            = delete;
  ScopedHostOp &operator=(const ScopedHostOp &) = delete;
};

/// lowerProgram writes the image it makes on home; the caller's image there
/// must stand after a stage is lowered.
struct SavedHomeRecord {
  std::string_view key;
  std::optional<CellRef> record;
  std::optional<CellRef> value;

  SavedHomeRecord(ArenaManifold &arena, VortexCore &core,
                  const std::string_view name)
      : key(name) {
    if (!zigzag::present(core.home())) return;
    record = varsRecord(arena, core, core.home(), key, false);
    if (record) value = arena.linked(*record, core.dims().values, Posward);
  }

  void restore(ArenaManifold &arena, VortexCore &core) const {
    if (!zigzag::present(core.home())) return;
    const auto &dims = core.dims();
    const auto now   = varsRecord(arena, core, core.home(), key, false);
    if (!now) return;
    if (!record) {
      unlinkRank(arena, *now, recordKeyDim(core));
      return;
    }
    if (arena.linked(*now, dims.values, Posward))
      zigzag::expectWritten(arena.unlink(*now, dims.values, Posward));
    if (value && arena.contains(*value))
      zigzag::expectWritten(arena.link(*now, dims.values, Posward, *value));
  }
};

/// Takes away the cursors a stage leaves.
struct ScopedCursors {
  ArenaManifold &arena;
  VortexCore &core;
  VortexVM &vm;
  std::unordered_set<CellRef> before;

  ScopedCursors(ArenaManifold &a, VortexCore &c, VortexVM &v)
      : arena(a), core(c), vm(v) {
    for (const CellRef cursor : live()) before.insert(cursor);
  }
  ~ScopedCursors() {
    for (const CellRef cursor : live())
      if (!before.contains(cursor)) vm.disposeCursor(cursor);
  }
  ScopedCursors(const ScopedCursors &)            = delete;
  ScopedCursors &operator=(const ScopedCursors &) = delete;

  [[nodiscard]] std::vector<CellRef> live() const {
    if (!zigzag::present(core.home()) || !zigzag::present(core.dims().cursors))
      return {};
    return zigzag::rankAfter(arena, core.home(), core.dims().cursors) |
           std::ranges::to<std::vector>();
  }
};

/// Keeps a module's bodies on d.lineage, which promote() skips, but while the
/// stage runs.
class ScopedBodies {
public:
  ScopedBodies(ArenaManifold &a, VortexCore &c, const InlangStage &s)
      : arena(a), core(c), stage(s) {}
  ~ScopedBodies() {
    if (table) move(core.dims().values, core.findOrMintDimension("d.lineage"));
  }
  ScopedBodies(const ScopedBodies &)            = delete;
  ScopedBodies &operator=(const ScopedBodies &) = delete;

  void take(const CellRef of) {
    // A published module keeps its bodies where it has them.
    if (!arena.linked(of, core.findOrMintDimension("d.lineage"),
                      zigzag::Negward))
      return;
    table = of;
    move(core.findOrMintDimension("d.lineage"), core.dims().values);
  }

private:
  void move(const DimRef from, const DimRef to) {
    if (!arena.contains(*table)) return;
    for (const CellRef sym :
         zigzag::rankAfter(arena, *table, declarationDim(core)) |
             std::ranges::to<std::vector>()) {
      if (std::ranges::contains(stage.kept, arena.textOf(sym)) ||
          arena.linked(sym, to, Posward))
        continue;
      if (const auto body = arena.linked(sym, from, Posward)) {
        zigzag::expectWritten(arena.unlink(sym, from, Posward));
        zigzag::expectWritten(arena.link(sym, to, Posward, *body));
      }
    }
  }

  ArenaManifold &arena;
  VortexCore &core;
  const InlangStage &stage;
  std::optional<CellRef> table;
};

std::string allDiagnostics(const std::vector<Diagnostic> &found) {
  std::string out;
  for (const auto &one : found) {
    if (!out.empty()) out += "; ";
    out += formatDiagnostic(one);
  }
  return out;
}

/// The module's table, compiled if this VM has none it can run.
std::expected<CellRef, std::string> ensureStage(ArenaManifold &arena,
                                                VortexCore &core, VortexVM &vm,
                                                const InlangStage &stage) {
  const DimRef lineage = core.findOrMintDimension("d.lineage");
  if (const auto table = findTable(arena, core, stage.module)) {
    // A published module is what this context compiles with. C++ compiles
    // none in its place.
    const bool published = !arena.linked(*table, lineage, zigzag::Negward);
    if (findHead(arena, core, vm, *table, stage.entry) &&
        std::ranges::all_of(stage.kept, [&](const std::string_view name) {
          return findHead(arena, core, vm, *table, name).has_value();
        }))
      return *table;
    if (published)
      return std::unexpected(
          std::format("the published module {} cannot run its {}", stage.module,
                      stage.entry));
    // A table left from before a turn boundary, whose instructions this VM does
    // not know, gives way to the one compiled now.
    unlinkRank(arena, *table, lineage);
  }
  const auto source = loadStageSource(stage.file);
  if (!source) return std::unexpected(source.error());
  auto artifacts = compileArtifacts(*source);
  if (!artifacts)
    return std::unexpected(std::format("{}.vagent compile failed: {}",
                                       stage.file,
                                       allDiagnostics(artifacts.error())));

  const SavedHomeRecord image(arena, core, "imageRecord");
  const SavedHomeRecord extent(arena, core, "imageExtent");
  auto lowered = lowerProgram(artifacts->program, core, vm, {},
                              &artifacts->expansion, &artifacts->fragmentInfo);
  image.restore(arena, core);
  extent.restore(arena, core);
  if (!lowered)
    return std::unexpected(std::format("{}.vagent lower failed: {}", stage.file,
                                       allDiagnostics(lowered.error())));
  // A def or a step that did not lower would leave its code out without a word.
  if (!lowered->stubbed.empty())
    return std::unexpected(std::format("{}.vagent has no code for '{}'",
                                       stage.file, lowered->stubbed.front()));
  if (!lowered->unlowered.empty())
    return std::unexpected(
        std::format("{}.vagent has no code for a step: {}", stage.file,
                    formatDiagnostic(lowered->unlowered.front().why)));

  // Where findTable finds it and promote() does not walk.
  zigzag::expectWritten(
      arena.link(zigzag::rankTail(arena, core.home(), lineage), lineage,
                 Posward, lowered->declarations));
  return lowered->declarations;
}

} // namespace

std::expected<CellRef, std::string>
runInlangStage(ArenaManifold &arena, VortexCore &core, VortexVM &vm,
               MetaRuntime &meta, const InlangStage &stage,
               const std::vector<CellValue> &args) {
  // The dimensions of the trees, which a stage finds by name and does not make.
  std::ignore = core.findOrMintDimension("d.owner");
  std::ignore = core.findOrMintDimension("d.at");
  const ScopedHostOp hostOps(arena, core, vm);
  const ScopedCursors cursors(arena, core, vm);
  ScopedBodies bodies(arena, core, stage);

  const auto table = ensureStage(arena, core, vm, stage);
  if (!table) return std::unexpected(table.error());
  bodies.take(*table);
  const auto head = findHead(arena, core, vm, *table, stage.entry);
  if (!head)
    return std::unexpected(
        std::format("{} lowered without its {}", stage.module, stage.entry));

  const auto outcome =
      meta.runFragment(*head, args, std::nullopt, stage.maxCycles);
  if (outcome.refusal != MetaRunOutcome::Refusal::None)
    return std::unexpected(
        outcome.detail.empty()
            ? std::format("{}.vagent execution refused", stage.file)
            : outcome.detail);
  if (!outcome.produced || !outcome.result)
    return std::unexpected(
        std::format("{}.vagent produced no result", stage.file));
  // A cell arrives as a reference value.
  const auto *cell =
      std::get_if<zigzag::vortex::CellReference>(&*outcome.result);
  if (cell == nullptr || !arena.contains(cell->cell))
    return std::unexpected(
        std::format("{}.vagent answered no cell", stage.file));
  return cell->cell;
}

void installInlangStage(
    ArenaManifold &arena, VortexCore &core, const std::string_view module,
    const std::span<const std::pair<std::string, CellRef>> heads) {
  const auto lineage = core.findOrMintDimension("d.lineage");
  const auto along   = declarationDim(core);
  while (const auto old = findTable(arena, core, module)) {
    if (!arena.linked(*old, lineage, zigzag::Negward)) break;
    unlinkRank(arena, *old, lineage);
  }
  const auto table = arena.makeCell(module);
  auto last        = table;
  for (const auto &[name, head] : heads) {
    const auto sym = arena.makeCell(name);
    zigzag::expectWritten(arena.link(last, along, Posward, sym));
    zigzag::expectWritten(arena.link(sym, lineage, Posward, head));
    last = sym;
  }
  zigzag::expectWritten(arena.link(
      zigzag::rankTail(arena, core.home(), lineage), lineage, Posward, table));
}

} // namespace xanadu::vagent
