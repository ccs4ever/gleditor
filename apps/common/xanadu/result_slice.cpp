#include "result_slice.hpp"

#include <algorithm>
#include <memory>
#include <ranges>
#include <stdexcept>
#include <utility>

#include "common/xanadu/foreign_op_handle.hpp"
#include "common/xanadu/publication.hpp"
#include "common/xanadu/zigzag/cell_views.hpp"
#include "common/xanadu/zigzag/manifold.hpp"

namespace xanadu {
namespace {

using zigzag::vortex::CellReference;

/// The cell of @p named in @p store: an operation handle for a cell a store
/// owns, the promoted twin for one the evaluation minted.
zigzag::CellRef carry(Store &store, MicroversionId &version,
                      zigzag::Manifold &manifold,
                      const zigzag::ArenaManifold &arena,
                      const CellReference &named) {
  if (const auto owner = arena.ownerOf(named.cell)) {
    const auto stored = storeCellRef(*owner->store, owner->op);
    if (!stored)
      throw std::invalid_argument("result cell " + std::to_string(named.cell) +
                                  " names no operation of its store");
    version         = store.makeForeignOpHandle(version, *stored);
    const auto cell = store.cellRefOf(version).value();
    manifold.advanceOrRefold(store, version);
    return cell;
  }
  const auto promoted = zigzag::promote(store, version, arena, named.cell);
  if (!promoted) throw ResultCellRefused(promoted.error());
  const auto twin = std::ranges::find(promoted->arena, named.cell);
  if (twin == promoted->arena.end())
    throw std::invalid_argument("result cell " + std::to_string(named.cell) +
                                " is not a cell promote writes");
  version = promoted->version;
  manifold.advanceOrRefold(store, version);
  return promoted
      ->cells[static_cast<std::size_t>(twin - promoted->arena.begin())];
}

std::string documentScroll(const Store &store) {
  return "store:" + store.documentId().str();
}

/// The arena cell of the operation @p target names, in the store of that
/// identity once the arena holds it: a space's proxy, or the cell itself when
/// the arena's own base is that store.
CellReference arenaCellOf(zigzag::ArenaManifold &arena,
                          const GlobalOpRef &target) {
  const auto holds = [&](const Store &store) {
    return documentScroll(store) == target.scroll;
  };
  for (std::uint32_t id = 1; id <= arena.spaceCount(); ++id) {
    const auto space = arena.spaceAt(id);
    if (!space || space->store == nullptr || !holds(*space->store)) continue;
    if (const auto op = space->store->segmentedOps().indexOf(target.produces))
      return CellReference{arena.proxyFor(id, *op)};
  }
  if (arena.store() != nullptr && holds(*arena.store())) {
    if (const auto op = arena.store()->segmentedOps().indexOf(target.produces);
        op && arena.contains(*op))
      return CellReference{*op};
  }
  throw std::invalid_argument("result row names a cell of " + target.scroll +
                              ", which the arena has not attached");
}

std::optional<CellReference>
nameOf(const Store &store, zigzag::ArenaManifold &arena, MicroversionId version,
       const zigzag::Manifold &manifold, const zigzag::CellRef cell) {
  switch (manifold.valueKindOf(cell)) {
  case ValueKind::ForeignOpHandle: {
    const auto target = foreignOpTarget(manifold, cell, store);
    if (!target)
      throw std::invalid_argument("result cell " + std::to_string(cell) +
                                  " is an unreadable foreign handle");
    return arenaCellOf(arena, *target);
  }
  case ValueKind::OpHandle: {
    const auto target = manifold.handleTarget(cell);
    if (!target || !storeCellRef(store, *target))
      throw std::invalid_argument("result cell " + std::to_string(cell) +
                                  " names no operation");
    return CellReference{
        arena.proxyFor(attachResultStore(arena, store, version), *target)};
  }
  default:
    return std::nullopt;
  }
}

} // namespace

std::optional<GlobalOpRef> storeCellRef(const Store &store,
                                        const zigzag::CellRef cell) {
  const auto produced = store.segmentedOps().idOf(cell);
  if (!produced) return std::nullopt;
  return GlobalOpRef{"store:" + store.documentId().str(), *produced};
}

MicroversionId writeResultSlice(Store &store,
                                const std::span<const ResultRow> rows,
                                const zigzag::ArenaManifold &arena) {
  if (store.homeCell().has_value()) {
    throw std::invalid_argument("result output store must be empty");
  }
  // Every quotation checked before anything is written: a refused row leaves
  // the store as it was.
  for (const auto &row : rows) {
    if (row.quote && !row.reference &&
        (row.quote->spans.empty() ||
         !std::ranges::all_of(row.quote->spans, [&](const PrimediaSpan &span) {
           return canCarry(*row.quote->store, store, span);
         }))) {
      throw std::invalid_argument("result row \"" + row.text +
                                  "\" quotes a scroll this store cannot name");
    }
  }

  auto version      = store.sliceGenesis(MicroversionId{});
  const auto result = store.makeDimension(version, "d.result");
  version           = result.version;
  const auto source = store.makeDimension(version, "d.source");
  version           = source.version;

  auto manifold = store.rebuildManifold(version);
  auto previous = store.homeCell().value();
  for (const auto &row : rows) {
    zigzag::CellRef cell{};
    if (row.reference) {
      cell = carry(store, version, manifold, arena, *row.reference);
    } else if (row.quote) {
      // The quoted bytes, transcluded: the first span makes the cell and
      // each after it is spliced on, one span per operation (U3).
      const auto &spans = row.quote->spans;
      version           = store.makeCell(version,
                                         *carrySpan(*row.quote->store, store, spans[0]));
      cell              = store.cellRefOf(version).value();
      manifold.advanceOrRefold(store, version);
      std::uint64_t at = spans[0].length;
      for (const auto &quoted : spans | std::views::drop(1)) {
        version = store.spliceCellSpan(
            version, cell, at, 0, *carrySpan(*row.quote->store, store, quoted));
        manifold.advanceOrRefold(store, version);
        at += quoted.length;
      }
    } else {
      version = store.makeCell(version, row.text);
      cell    = store.cellRefOf(version).value();
      manifold.advanceOrRefold(store, version);
    }
    version = store.setLink(version, previous, result.dim,
                            zigzag::DimVector::POS, cell);
    manifold.advanceOrRefold(store, version);
    previous    = cell;
    auto origin = cell;
    for (const auto &from : row.sources) {
      const auto sourceCell = carry(store, version, manifold, arena, from);
      version               = store.setLink(version, origin, source.dim,
                                            zigzag::DimVector::POS, sourceCell);
      manifold.advanceOrRefold(store, version);
      origin = sourceCell;
    }
  }
  store.setCurrentVersions({version});
  return version;
}

std::uint32_t attachResultStore(zigzag::ArenaManifold &arena,
                                const Store &store,
                                const MicroversionId version) {
  for (std::uint32_t id = 1; id <= arena.spaceCount(); ++id)
    if (const auto space = arena.spaceAt(id); space && space->store == &store)
      return id;
  auto folded =
      std::make_shared<const zigzag::Manifold>(store.rebuildManifold(version));
  return arena.attach(zigzag::Space{.manifold      = folded.get(),
                                    .ownedManifold = folded,
                                    .store         = &store,
                                    .reader        = &store,
                                    .label         = documentScroll(store)});
}

std::vector<CellReference> resultCells(zigzag::ArenaManifold &arena,
                                       const Store &store,
                                       const MicroversionId version) {
  const auto space    = attachResultStore(arena, store, version);
  const auto manifold = store.rebuildManifold(version);
  const auto result   = manifold.dimensionNamed("d.result", store);
  std::vector<CellReference> cells;
  if (!result || !manifold.home()) return cells;
  for (auto cell =
           manifold.linked(*manifold.home(), *result, zigzag::DimVector::POS);
       cell && cells.size() <= manifold.cellCount();
       cell = manifold.linked(*cell, *result, zigzag::DimVector::POS))
    cells.push_back(CellReference{arena.proxyFor(space, *cell)});
  return cells;
}

std::vector<ResultRow> readResultSlice(const Store &store,
                                       const MicroversionId version,
                                       zigzag::ArenaManifold &arena,
                                       const SourceCells sourceCells) {
  const auto manifold = store.rebuildManifold(version);
  const auto result   = manifold.dimensionNamed("d.result", store);
  if (!result) {
    throw std::invalid_argument("store has no d.result rank");
  }
  const auto source = manifold.dimensionNamed("d.source", store);
  std::vector<ResultRow> rows;
  auto cell =
      zigzag::step(manifold, manifold.home(), result, zigzag::DimVector::POS);
  for (std::size_t remaining = manifold.cellCount(); cell && remaining-- > 0;
       cell = manifold.linked(*cell, *result, zigzag::DimVector::POS)) {
    ResultRow row;
    if (auto named = nameOf(store, arena, version, manifold, *cell)) {
      row.reference = std::move(named);
    } else {
      const auto content = manifold.contentOf(*cell);
      row.text           = manifold.textOf(*cell, store);
      row.quote          = QuotedSpans{.store = &store,
                                       .spans = {content.begin(), content.end()}};
    }
    if (source && sourceCells == SourceCells::Resolve) {
      auto origin = manifold.linked(*cell, *source, zigzag::DimVector::POS);
      for (std::size_t left = manifold.cellCount(); origin && left-- > 0;
           origin = manifold.linked(*origin, *source, zigzag::DimVector::POS)) {
        auto named = nameOf(store, arena, version, manifold, *origin);
        if (!named)
          throw std::invalid_argument("result source cell " +
                                      std::to_string(*origin) +
                                      " is not a reference");
        row.sources.push_back(std::move(*named));
      }
    }
    rows.push_back(std::move(row));
  }
  return rows;
}

} // namespace xanadu
