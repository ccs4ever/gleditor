#include "result_rows.hpp"

#include <utility>

#include "common/xanadu/scalar.hpp"
#include "common/xanadu/vortex/result_text.hpp"

namespace xanadu {

std::vector<ResultRow>
vqlResultRows(const MultiStoreCoordinator &coordinator,
              const std::vector<zigzag::CellRef> &results) {
  std::vector<ResultRow> rows;
  rows.reserve(results.size());
  for (const auto cell : results) {
    const auto value = coordinator.core().render(cell);
    if (!value) continue;
    // A row is what writeResultSlice persists, so an absent value keeps the
    // text G8 gave it (the Bool false) until the owner rules on what a result
    // row holds for absence; resultText would write "absent" into a store.
    ResultRow row{.text = std::holds_alternative<zigzag::vortex::Absent>(*value)
                              ? xanadu::scalarValue(false).text
                              : zigzag::vortex::resultText(*value)};
    // A value that is a cell is stored as a reference to it; its "#N" spelling
    // is display only and stays on the text output.
    if (const auto *named = std::get_if<zigzag::vortex::CellReference>(&*value))
      row.reference = *named;
    const auto cloneMaster = coordinator.derefCloneMaster(cell);
    const auto master      = cloneMaster.value_or(cell);
    // Only a stored cell is a source: one the query minted has no origin.
    if (coordinator.arena().ownerOf(master))
      row.sources.push_back(zigzag::vortex::CellReference{master});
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
