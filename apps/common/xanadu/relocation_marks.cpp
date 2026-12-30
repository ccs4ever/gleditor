#include "common/xanadu/relocation_marks.hpp"

#include <bit>
#include <optional>
#include <unordered_map>

#include "common/xanadu/store.hpp"

namespace xanadu {

MicroversionId restateMarkedSlots(Store &store, MicroversionId version,
                                  const zigzag::ArenaManifold &arena,
                                  const zigzag::Promoted &promoted) {
  std::unordered_map<zigzag::CellRef, zigzag::CellRef> twin;
  twin.reserve(promoted.arena.size());
  for (std::size_t i = 0; i < promoted.arena.size(); ++i)
    twin.emplace(promoted.arena[i], promoted.cells[i]);
  const auto twinOf =
      [&](const zigzag::CellRef ref) -> std::optional<zigzag::CellRef> {
    if (!zigzag::isEphemeral(ref)) return ref;
    const auto it = twin.find(ref);
    return it == twin.end() ? std::nullopt
                            : std::optional<zigzag::CellRef>{it->second};
  };
  for (const auto slot : markedRelocationSlots(arena)) {
    // Only Int64 payloads copy verbatim through promote; an OpHandle
    // mark's target was already translated by the handle arm at mint.
    if (arena.valueKindOf(slot) != ValueKind::Int64) continue;
    const auto named = relocationTarget(arena, slot);
    if (!named) continue;
    const auto position = twinOf(*named);
    // A persistent referent names itself across the fold, and an
    // ephemeral one outside the promoted subgraph has no twin — either
    // way the stored bits are already the right answer.
    if (!position || position == *named) continue;
    const auto foldSlot = twinOf(slot);
    if (!foldSlot) continue;
    version = store.setValue(
        version, *foldSlot, PrimediaSpan{}, ValueKind::Int64,
        std::bit_cast<std::uint64_t>(static_cast<std::int64_t>(*position)));
  }
  return version;
}

} // namespace xanadu
