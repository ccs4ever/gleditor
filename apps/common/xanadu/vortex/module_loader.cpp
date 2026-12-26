/**
 * @file module_loader.cpp
 * @brief importCells, publication, retirement and exact resolution
 *        (vortex-module-abi.md §6.5, §6.7, §6.9).
 */
#include "common/xanadu/vortex/module_loader.hpp"
#include "common/xanadu/vortex/closure_witness.hpp"

#include <algorithm>
#include <string>
#include <unordered_set>
#include <utility>

#include "common/xanadu/ops.hpp"
#include "common/xanadu/spool.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"
#include "common/xanadu/zigzag/cell_views.hpp"

namespace zigzag::vortex::abi {

namespace {

std::string textOf(const Manifold &source, const xanadu::SpanReader *reader,
                   const CellRef cell) {
  return source.textOf(cell, *reader);
}
std::string textOf(const ArenaManifold &source,
                   const xanadu::SpanReader *reader, const CellRef cell) {
  return source.textOf(cell, reader);
}

[[nodiscard]] ImportRefusal refusal(Fault fault,
                                    const std::optional<CellRef> holder = {},
                                    const std::optional<CellRef> target = {}) {
  return ImportRefusal{
      .fault = std::move(fault), .holder = holder, .target = target};
}

// One source cell read by value, before anything is minted: minting can
// reallocate an arena's runs, and an arena may be its own source.
struct Snapshot {
  CellRef source{noCell};
  std::uint8_t kind{0};
  std::uint64_t bits{0};
  std::string text;
  std::vector<DimLink> links;
};

template <class Source>
std::expected<ImportedCells, ImportRefusal>
importFrom(VortexCore &destination, const Source &source,
           const xanadu::SpanReader *reader, const ImportRequest &request) {
  std::unordered_map<CellRef, std::string> dimensionNames;
  for (const CellRef dim : request.dimensions) {
    std::string name = textOf(source, reader, dim);
    // A dimension maps by its name, and no dimension is unnamed: an empty
    // name is text the reader cannot supply (a library read without its
    // author's permascroll), refused rather than mapped to a guess.
    if (name.empty())
      return std::unexpected(
          refusal(malformed(RefusalReason::MalformedPackage,
                            "the name of dimension " + std::to_string(dim) +
                                " cannot be read from the source"),
                  dim));
    dimensionNames.emplace(dim, std::move(name));
  }
  const auto isHome = [&](const CellRef cell) {
    return request.sourceHome && *request.sourceHome == cell;
  };

  std::unordered_set<CellRef> carried;
  for (const CellRef cell : request.order)
    if (!isHome(cell) && !dimensionNames.contains(cell)) carried.insert(cell);

  std::vector<Snapshot> cells;
  cells.reserve(carried.size());
  std::unordered_set<CellRef> taken;
  for (const CellRef cell : request.order) {
    if (!carried.contains(cell) || !taken.insert(cell).second) continue;
    const auto slot = source.slot(cell);
    if (!slot)
      return std::unexpected(
          refusal(malformed(RefusalReason::MalformedPackage,
                            "cell " + std::to_string(cell) +
                                " is not a cell of the source"),
                  cell));
    Snapshot snapshot{.source = cell,
                      .kind   = slot->valueKind,
                      .bits   = slot->valueBits,
                      .text   = textOf(source, reader, cell),
                      .links  = {}};
    for (const auto &link : source.dimensionsOf(cell))
      snapshot.links.push_back(link);
    cells.push_back(std::move(snapshot));
  }
  if (cells.empty())
    return std::unexpected(
        refusal(fault(FaultKind::MissingModule, "the import carries no cell")));

  // Every reference and every link is checked before the first mint, so a
  // refusal leaves the destination exactly as it was.
  for (const Snapshot &cell : cells) {
    if (static_cast<xanadu::ValueKind>(cell.kind) ==
        xanadu::ValueKind::OpHandle) {
      const auto target = static_cast<CellRef>(cell.bits);
      if (!carried.contains(target) && !isHome(target) &&
          !dimensionNames.contains(target))
        return std::unexpected(
            refusal(fault(FaultKind::Unresolved,
                          "reference cell " + std::to_string(cell.source) +
                              " names operation " + std::to_string(target) +
                              ", which is not a cell of the import"),
                    cell.source, target));
    }
    for (const auto &link : cell.links) {
      if (link.pos == noCell && link.neg == noCell) continue;
      if (!dimensionNames.contains(link.dim))
        return std::unexpected(refusal(
            malformed(RefusalReason::MalformedPackage,
                      "cell " + std::to_string(cell.source) +
                          " links along cell " + std::to_string(link.dim) +
                          " (\"" + textOf(source, reader, link.dim) +
                          "\"), which is not on the source's dimension rank"),
            cell.source, link.dim));
    }
  }

  // Dimensions first, so the module's cells are one contiguous run.
  std::unordered_map<CellRef, CellRef> dimensionMap;
  for (const auto &[dim, name] : dimensionNames)
    dimensionMap.emplace(dim, destination.resolveDimension(name));

  auto &arena = destination.arena();
  ImportedCells out;
  std::vector<std::pair<CellRef, CellRef>> handles;
  for (const Snapshot &cell : cells) {
    // An empty text is no content at all, as the source has it: a cell
    // minted over an empty scratch span reads as a labelled scalar to
    // promote, which then has no label to restate its value on.
    const CellRef made =
        cell.text.empty() ? arena.makeCell() : arena.makeCell(cell.text);
    const auto kind = static_cast<xanadu::ValueKind>(cell.kind);
    if (kind == xanadu::ValueKind::OpHandle) {
      // Re-aimed below, once every cell it may name has a counterpart.
      handles.emplace_back(made, static_cast<CellRef>(cell.bits));
    } else if (kind == absentValueKind) {
      zigzag::expectWritten(arena.setAbsent(made));
    } else if (cell.kind != 0) {
      zigzag::expectWritten(arena.setValueBits(made, kind, cell.bits));
    }
    out.cellMap.emplace(cell.source, made);
  }
  for (const auto &[holder, target] : handles) {
    const CellRef aimed = isHome(target) ? destination.home()
                          : dimensionMap.contains(target)
                              ? dimensionMap.at(target)
                              : out.cellMap.at(target);
    zigzag::expectWritten(
        arena.setValueBits(holder, xanadu::ValueKind::OpHandle,
                           static_cast<std::uint64_t>(aimed)));
  }

  // Links between imported cells only. d.dims, d.stdlib and d.vars are the
  // context's own ranks, and a link to home would rewire the destination's
  // home. A variable joins the destination's d.vars rank instead, in import
  // order, which is all Vlog's variablehood asks of it.
  std::optional<CellRef> varsTail;
  for (const Snapshot &cell : cells) {
    const CellRef from = out.cellMap.at(cell.source);
    bool variable      = false;
    for (const auto &link : cell.links) {
      const std::string &name = dimensionNames.at(link.dim);
      if (name == "d.vars" && (link.pos != noCell || link.neg != noCell))
        variable = true;
      if (name == "d.dims" || name == "d.stdlib" || name == "d.vars") continue;
      if (request.skipSymbolLinks && name == "d.symbols") continue;
      const CellRef dim = dimensionMap.at(link.dim);
      for (const auto &[neighbour, dir] :
           {std::pair{link.pos, DimVector::POS},
            std::pair{link.neg, DimVector::NEG}}) {
        const auto to = out.cellMap.find(neighbour);
        if (neighbour == noCell || to == out.cellMap.end()) continue;
        zigzag::expectWritten(arena.link(from, dim, dir, to->second));
      }
    }
    if (variable) {
      const DimRef vars = destination.dims().vars;
      if (!varsTail) varsTail = zigzag::rankTail(arena, vars, vars);
      zigzag::expectWritten(arena.link(*varsTail, vars, DimVector::POS, from));
      varsTail = from;
    }
  }
  // Vlog appends every new variable at the rank's tail, and a link onto a
  // published cell is a write to it (§6.4), so the tail is left on a cell of
  // the destination's own, never on one of the module's variables.
  if (varsTail) {
    const DimRef vars = destination.dims().vars;
    zigzag::expectWritten(
        arena.link(*varsTail, vars, DimVector::POS, arena.makeCell()));
  }

  // A module is recognised by what hangs from it: a cell on the source's
  // d.stdlib rank, or the head of a d.symbols rank. Rank order first.
  std::unordered_set<CellRef> onModuleRank;
  std::unordered_set<CellRef> modules;
  const auto edgeOn = [&](const Snapshot &cell, const std::string_view dim,
                          const DimVector dir) -> std::optional<CellRef> {
    for (const auto &link : cell.links)
      if (dimensionNames.at(link.dim) == dim) {
        const CellRef neighbour = dir == DimVector::POS ? link.pos : link.neg;
        if (neighbour != noCell) return neighbour;
      }
    return std::nullopt;
  };
  std::unordered_map<CellRef, const Snapshot *> bySource;
  for (const Snapshot &cell : cells) bySource.emplace(cell.source, &cell);
  for (const Snapshot &cell : cells) {
    const bool ranked = edgeOn(cell, "d.stdlib", DimVector::POS) ||
                        edgeOn(cell, "d.stdlib", DimVector::NEG);
    const bool headsSymbols = edgeOn(cell, "d.symbols", DimVector::POS) &&
                              !edgeOn(cell, "d.symbols", DimVector::NEG);
    if (ranked) onModuleRank.insert(cell.source);
    if (ranked || headsSymbols) modules.insert(cell.source);
  }
  std::unordered_set<CellRef> emitted;
  for (const Snapshot &cell : cells) {
    if (!onModuleRank.contains(cell.source)) continue;
    const auto before = edgeOn(cell, "d.stdlib", DimVector::NEG);
    if (before && onModuleRank.contains(*before)) continue; // not a head
    for (std::optional<CellRef> at = cell.source;
         at && onModuleRank.contains(*at) && emitted.insert(*at).second;
         at = edgeOn(*bySource.at(*at), "d.stdlib", DimVector::POS))
      out.modules.push_back(out.cellMap.at(*at));
  }
  for (const Snapshot &cell : cells)
    if (modules.contains(cell.source) && emitted.insert(cell.source).second)
      out.modules.push_back(out.cellMap.at(cell.source));
  // A copied closure root is a new identity: its witness records the epoch
  // of the cell it was copied from, so it is recorded afresh here. The
  // digest spells a witness by role, so the copy keeps its module's id.
  std::vector<CellRef> copied;
  copied.reserve(out.cellMap.size());
  for (const auto &[from, to] : out.cellMap) copied.push_back(to);
  refreshClosureWitnesses(destination, copied);
  return out;
}

// The text of a module's dependency records.
std::vector<std::string> dependencyIds(const VortexCore &core,
                                       const ModuleDimensions &dims,
                                       const CellRef module) {
  std::vector<std::string> out;
  for (const CellRef record : recordChain(
           core.arena(), module, dims[ModuleDim::Dependency], core.dims().step))
    out.push_back(core.arena().textOf(record));
  return out;
}

} // namespace

std::expected<ImportedCells, ImportRefusal>
importCells(VortexCore &destination, const Manifold &source,
            const xanadu::SpanReader &reader, const ImportRequest &request) {
  return importFrom(destination, source, &reader, request);
}

std::expected<ImportedCells, ImportRefusal>
importCells(VortexCore &destination, const ArenaManifold &source,
            const xanadu::SpanReader *reader, const ImportRequest &request) {
  return importFrom(destination, source, reader, request);
}

std::optional<ModuleId> recordedModuleId(const VortexCore &core,
                                         const ModuleDimensions &dims,
                                         const CellRef module) {
  const auto idCell =
      core.arena().linked(module, dims[ModuleDim::Id], DimVector::POS);
  if (!idCell) return std::nullopt;
  return ModuleId::fromHex(core.arena().textOf(*idCell));
}

std::optional<CellRef> findModuleById(const VortexCore &core,
                                      const ModuleDimensions &dims,
                                      const ModuleId &id) {
  for (const CellRef module :
       zigzag::rankAfter(core.arena(), core.home(), core.dims().stdlib))
    if (recordedModuleId(core, dims, module) == id) return module;
  return std::nullopt;
}

std::optional<CellRef> findModuleByPath(const VortexCore &core,
                                        const std::string_view path) {
  std::optional<CellRef> last;
  for (const CellRef module :
       zigzag::rankAfter(core.arena(), core.home(), core.dims().stdlib))
    if (core.arena().textOf(module) == path) last = module;
  return last;
}

Result<CellRef> resolveExport(const VortexCore &core,
                              const ModuleDimensions &dims,
                              const CellRef module, const ExportKey &key) {
  const auto &arena = core.arena();
  const auto wanted = keyArity(key);
  const auto &name  = keyName(key);
  for (const CellRef symbol :
       zigzag::rankAfter(arena, module, core.dims().symbols)) {
    if (arena.textOf(symbol) != name) continue;
    const auto arityCell =
        arena.linked(symbol, dims[ModuleDim::Arity], DimVector::POS);
    const auto arity = arityCell ? arena.asInt64(*arityCell) : std::nullopt;
    if (arity.has_value() != wanted.has_value()) continue;
    if (arity && static_cast<std::size_t>(*arity) != *wanted) continue;
    return symbol;
  }
  return std::unexpected(
      fault(FaultKind::MissingSymbol,
            "module " + arena.textOf(module) + " exports no " +
                (wanted ? std::get<PredicateKey>(key).display() : name)));
}

Result<CellRef> publishModule(VortexCore &core, const CellRef module) {
  auto &arena = core.arena();
  if (arena.outstandingMarks() != 0)
    return std::unexpected(
        fault(FaultKind::OpenScope,
              "a module cannot be published while a mark is outstanding"));
  if (!arena.contains(module))
    return std::unexpected(
        fault(FaultKind::MissingModule, "cell " + std::to_string(module) +
                                            " is not a cell of the arena"));
  // A core that never minted the module fields holds no module with an id
  // or a dependency record, so there is nothing to check.
  const auto found = findModuleDimensions(core);
  if (found) return publishModule(core, *found, module);
  if (arena.linked(module, core.dims().stdlib, DimVector::NEG))
    return std::unexpected(
        fault(FaultKind::InvalidState,
              arena.textOf(module) + " is already on the module rank"));
  zigzag::expectWritten(
      arena.link(zigzag::rankTail(arena, core.home(), core.dims().stdlib),
                 core.dims().stdlib, DimVector::POS, module));
  return module;
}

Result<CellRef> publishModule(VortexCore &core, const ModuleDimensions &dims,
                              const CellRef module) {
  auto &arena = core.arena();
  if (arena.outstandingMarks() != 0)
    return std::unexpected(
        fault(FaultKind::OpenScope,
              "a module cannot be published while a mark is outstanding"));
  if (!arena.contains(module))
    return std::unexpected(
        fault(FaultKind::MissingModule, "cell " + std::to_string(module) +
                                            " is not a cell of the arena"));
  const auto id = recordedModuleId(core, dims, module);
  if (id)
    if (const auto existing = findModuleById(core, dims, *id)) return *existing;
  const auto dependencies = dependencyIds(core, dims, module);
  for (const std::string &dependency : dependencies) {
    const auto depId = ModuleId::fromHex(dependency);
    if (!depId)
      return std::unexpected(
          malformed(RefusalReason::MalformedDescriptor,
                    "a dependency record of " + arena.textOf(module) +
                        " is not 64 lowercase hex characters"));
    if (id && *depId == *id)
      return std::unexpected(fault(FaultKind::DependencyCycle,
                                   arena.textOf(module) + " imports itself"));
    if (!findModuleById(core, dims, *depId))
      return std::unexpected(
          fault(FaultKind::MissingModule, arena.textOf(module) +
                                              " depends on " + dependency +
                                              ", which is not published"));
  }
  if (arena.linked(module, core.dims().stdlib, DimVector::NEG))
    return std::unexpected(
        fault(FaultKind::InvalidState,
              arena.textOf(module) + " is already on the module rank"));
  // The publication: one link, the last write.
  zigzag::expectWritten(
      arena.link(zigzag::rankTail(arena, core.home(), core.dims().stdlib),
                 core.dims().stdlib, DimVector::POS, module));
  return module;
}

Result<void> retireModule(VortexCore &core, const ModuleId &id) {
  auto &arena = core.arena();
  if (arena.outstandingMarks() != 0)
    return std::unexpected(
        fault(FaultKind::OpenScope,
              "a module cannot be retired while a mark is outstanding"));
  const auto found = findModuleDimensions(core);
  if (!found)
    return std::unexpected(fault(FaultKind::MissingModule,
                                 "no published module has id " + id.hex()));
  const ModuleDimensions &dims = *found;
  const auto module            = findModuleById(core, dims, id);
  if (!module)
    return std::unexpected(fault(FaultKind::MissingModule,
                                 "no published module has id " + id.hex()));
  const std::string hex = id.hex();
  for (const CellRef other :
       zigzag::rankAfter(arena, core.home(), core.dims().stdlib)) {
    if (other == *module) continue;
    const auto ids = dependencyIds(core, dims, other);
    if (std::ranges::find(ids, hex) == ids.end()) continue;
    Fault refused = fault(FaultKind::DependentsLive,
                          arena.textOf(other) + " depends on " + hex);
    if (const auto dependent = recordedModuleId(core, dims, other))
      refused.detail = DependentDetail{*dependent};
    return std::unexpected(std::move(refused));
  }
  // Retirement: one plain unlink. Linking the neighbours evicts the module
  // from both ends of the rank; a tail module is unlinked from its
  // predecessor.
  const auto before = arena.linked(*module, core.dims().stdlib, DimVector::NEG);
  const auto after  = arena.linked(*module, core.dims().stdlib, DimVector::POS);
  if (!before)
    return std::unexpected(fault(FaultKind::InvalidState,
                                 "module " + hex + " has no predecessor"));
  if (after)
    zigzag::expectWritten(
        arena.link(*before, core.dims().stdlib, DimVector::POS, *after));
  else
    zigzag::expectWritten(
        arena.unlink(*before, core.dims().stdlib, DimVector::POS));
  return {};
}

} // namespace zigzag::vortex::abi
