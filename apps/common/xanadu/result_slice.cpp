#include "result_slice.hpp"

#include <algorithm>
#include <ranges>
#include <stdexcept>
#include <utility>

#include "common/xanadu/foreign_op_handle.hpp"
#include "common/xanadu/publication.hpp"
#include "common/xanadu/zigzag/cell_views.hpp"
#include "common/xanadu/zigzag/manifold.hpp"

namespace xanadu {
namespace {

/// The cell of @p name in @p store: an operation handle for a stored cell, the
/// promoted twin for an arena cell.
zigzag::CellRef carry(Store &store, MicroversionId &version,
                      zigzag::Manifold &manifold, const CellName &name) {
  if (const auto *stored = std::get_if<GlobalOpRef>(&name)) {
    version = store.makeForeignOpHandle(version, *stored);
  } else {
    const auto &held = std::get<ArenaCell>(name);
    if (held.arena == nullptr)
      throw std::invalid_argument("result cell names no arena");
    const auto promoted =
        zigzag::promote(store, version, *held.arena, held.cell);
    if (!promoted) throw ResultCellRefused(promoted.error());
    const auto twin = std::ranges::find(promoted->arena, held.cell);
    if (twin == promoted->arena.end())
      throw std::invalid_argument("result cell " + std::to_string(held.cell) +
                                  " is not a cell promote writes");
    version = promoted->version;
    manifold.advanceOrRefold(store, version);
    return promoted
        ->cells[static_cast<std::size_t>(twin - promoted->arena.begin())];
  }
  const auto cell = store.cellRefOf(version).value();
  manifold.advanceOrRefold(store, version);
  return cell;
}

std::optional<CellName> nameOf(const Store &store,
                               const zigzag::Manifold &manifold,
                               const zigzag::CellRef cell) {
  switch (manifold.valueKindOf(cell)) {
  case ValueKind::ForeignOpHandle: {
    const auto target = foreignOpTarget(manifold, cell, store);
    if (!target)
      throw std::invalid_argument("result cell " + std::to_string(cell) +
                                  " is an unreadable foreign handle");
    return CellName{*target};
  }
  case ValueKind::OpHandle: {
    const auto target = manifold.handleTarget(cell);
    const auto named  = target ? storeCellRef(store, *target) : std::nullopt;
    if (!named)
      throw std::invalid_argument("result cell " + std::to_string(cell) +
                                  " names no operation");
    return CellName{*named};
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
                                const std::span<const ResultRow> rows) {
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
      cell = carry(store, version, manifold, *row.reference);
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
      const auto sourceCell = carry(store, version, manifold, from);
      version               = store.setLink(version, origin, source.dim,
                                            zigzag::DimVector::POS, sourceCell);
      manifold.advanceOrRefold(store, version);
      origin = sourceCell;
    }
  }
  store.setCurrentVersions({version});
  return version;
}

std::vector<ResultRow> readResultSlice(const Store &store,
                                       const MicroversionId version) {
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
    if (auto named = nameOf(store, manifold, *cell)) {
      row.reference = std::move(named);
    } else {
      const auto content = manifold.contentOf(*cell);
      row.text           = manifold.textOf(*cell, store);
      row.quote          = QuotedSpans{.store = &store,
                                       .spans = {content.begin(), content.end()}};
    }
    if (source) {
      auto origin = manifold.linked(*cell, *source, zigzag::DimVector::POS);
      for (std::size_t left = manifold.cellCount(); origin && left-- > 0;
           origin = manifold.linked(*origin, *source, zigzag::DimVector::POS)) {
        auto named = nameOf(store, manifold, *origin);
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
