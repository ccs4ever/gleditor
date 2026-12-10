#include "result_rows.hpp"

#include <utility>

#include "common/xanadu/vortex/result_text.hpp"

namespace xanadu {
namespace {

/// The stored cell @p cell is, named by its store's identity and operation; a
/// cell the query minted has no such name and is carried by promote().
CellName nameOfCell(const MultiStoreCoordinator &coordinator,
                    const zigzag::CellRef cell) {
  const auto &arena = coordinator.arena();
  if (const auto foreign = arena.resolveSourceCell(cell)) {
    if (const auto named = storeCellRef(*foreign->first, foreign->second))
      return *named;
  }
  return ArenaCell{.arena = &arena, .cell = cell};
}

} // namespace

std::vector<ResultRow>
vqlResultRows(const MultiStoreCoordinator &coordinator,
              const std::vector<zigzag::CellRef> &results) {
  std::vector<ResultRow> rows;
  rows.reserve(results.size());
  for (const auto cell : results) {
    const auto value = coordinator.core().render(cell);
    if (!value) continue;
    ResultRow row{.text = zigzag::vortex::resultText(*value)};
    // A value that is a cell is stored as a reference to it; its "#N" spelling
    // is display only and stays on the text output.
    if (const auto *named = std::get_if<zigzag::vortex::CellReference>(&*value))
      row.reference = nameOfCell(coordinator, named->cell);
    const auto cloneMaster = coordinator.derefCloneMaster(cell);
    const auto master      = cloneMaster.value_or(cell);
    if (const auto foreign = coordinator.arena().resolveSourceCell(master)) {
      if (const auto named = storeCellRef(*foreign->first, foreign->second))
        row.sources.emplace_back(*named);
    }
    // The bytes where they already are: a cell of a loaded store, or a line a
    // search quoted out of a document. A constructed value has none.
    if (const auto quoted =
            cloneMaster ? coordinator.arena().quotedContent(*cloneMaster)
                        : std::nullopt) {
      row.quote = QuotedSpans{.store = quoted->store,
                              .spans = std::move(quoted->spans)};
    }
    rows.push_back(std::move(row));
  }
  return rows;
}

} // namespace xanadu
