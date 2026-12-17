#pragma once

#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <vector>

#include <gleditor/cpp26.hpp>

#include "common/xanadu/zigzag/arena_manifold.hpp"
#include "common/xanadu/zigzag/dim_vector.hpp"

namespace zigzag {

/**
 * @brief Which signed edges a topology copy follows, resolved by the caller
 *        from a shape's rules so no rule walk happens at run time.
 *
 * An edge is selected when it was added after the last wildcard, or when a
 * wildcard selected everything and the edge was not removed since. The caller
 * folds the rules in order, so a later rule on one signed edge has already
 * replaced an earlier one.
 */
struct EdgeSelection {
  bool everything{false};
  std::vector<DirectedDim> add;
  std::vector<DirectedDim> remove;

  [[nodiscard]] bool selects(DirectedDim edge) const noexcept;
};

/// Why a topology copy was refused before it minted anything.
enum class TopologyCopyRefusal : std::uint8_t {
  UnknownSubject,  ///< a subject is not a cell the arena holds
  QuoteOccurrence, ///< a presentation cell, whose edges are view-induced
  HandleValue,     ///< a handle that names no cell of this arena
  RuntimeObject,   ///< an integer naming a closure or bindings record, which a
                   ///< copy would leave naming the original
  AllocationLimit, ///< the copy would not fit under the arena's cell limit
  OutOfCycles, ///< the host's cycle charge refused a cell, so none is minted
};

[[nodiscard]] constexpr const char *toString(TopologyCopyRefusal why) noexcept {
  switch (why) {
  case TopologyCopyRefusal::UnknownSubject:
    return "subject is not a cell of this arena";
  case TopologyCopyRefusal::QuoteOccurrence:
    return "quote occurrence cell";
  case TopologyCopyRefusal::HandleValue:
    return "handle that names no cell of this arena";
  case TopologyCopyRefusal::RuntimeObject:
    return "integer naming a runtime object";
  case TopologyCopyRefusal::AllocationLimit:
    return "copy exceeds the arena's cell allocation limit";
  case TopologyCopyRefusal::OutOfCycles:
    return "the run's cycles were spent before the copy was";
  }
  return "unknown";
}

struct TopologyCopyRefused {
  TopologyCopyRefusal reason{TopologyCopyRefusal::UnknownSubject};
  CellRef cell{noCell};
};

[[nodiscard]] std::string toString(const TopologyCopyRefused &refused);

/**
 * @brief Copy the sub-graph reachable from @p subjects along the selected
 *        edges into fresh ephemeral cells, answering the copy of each subject.
 *
 * Content spans and quote bindings are shared, not re-spelled: a cell that
 * quotes store bytes copies to a quote of the same spans in the same space, so
 * the copy still transcludes them, and scratch spans are copied by value. A
 * cell's content and group master follow @p cloneDim, as a clone reads. The
 * copy links only to copies -- never to a source cell, which would overwrite
 * that cell's reciprocal edge -- and no source cell is written. Shared cells
 * and cycles stay shared and finite, memoised by source cell.
 *
 * The walk writes no existing cell and finishes before the first copy is
 * minted, so a refusal leaves no copy and no source touched. It is not
 * byte-for-byte as it was: a foreign neighbour is read with linkedMinting,
 * which mints the proxy standing for it, and that proxy stays. Each cell and
 * each edge probed consumes work, which bounds a copy by the arena's execution
 * limits.
 *
 * @p charge, when given, is asked once for each distinct cell the walk finds,
 * which is each cell the copy will mint, and answers false when the host's
 * cycles are spent. It is asked during the walk, before anything is minted, so
 * a refusal for cycles leaves no copy behind. The copy's size is not known
 * until the walk has found it, and the walk is where the work is, so this is
 * where a host can charge for the copy and still stop it.
 *
 * @p mintedCells, when given, receives every cell the copy made (not only the
 * subjects' copies), for a holder that must take a witness again for cells it
 * recognises among them: a copy is a cell of a later epoch than its source's
 * witness recorded.
 */
using TopologyCharge = gleditor::cpp26::function_ref<bool()>;

[[nodiscard]] std::expected<std::vector<CellRef>, TopologyCopyRefused>
copyTopology(ArenaManifold &arena, std::span<const CellRef> subjects,
             const EdgeSelection &selection, DimRef cloneDim,
             std::optional<DimRef> runtimeObjectClaim = std::nullopt,
             std::optional<TopologyCharge> charge     = std::nullopt,
             std::vector<CellRef> *mintedCells        = nullptr);

} // namespace zigzag
