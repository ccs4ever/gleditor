/**
 * @file result_slice.hpp
 * @brief Inspectable result rows shared by the query and array REPLs.
 */
#ifndef COMMON_XANADU_RESULT_SLICE_HPP
#define COMMON_XANADU_RESULT_SLICE_HPP

#include <cstdint>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <variant>
#include <vector>

#include "common/xanadu/extern_ref.hpp"
#include "common/xanadu/store.hpp"
#include "common/xanadu/vortex/vortex_core.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"

namespace xanadu {

/// Bytes that already have an address: spans in @ref store's own scrolls.
struct QuotedSpans {
  const Store *store{nullptr};
  std::vector<PrimediaSpan> spans;
};

/// @p cell of @p store as a GlobalOpRef whose scroll is the store's own
/// document identity ("store:" and its DocumentId). Nothing when @p store holds
/// no operation there. A GlobalOpRef exists only at this IO boundary: rows hold
/// arena cells, and the writer and reader convert at the store's edge.
[[nodiscard]] std::optional<GlobalOpRef> storeCellRef(const Store &store,
                                                      zigzag::CellRef cell);

struct ResultRow {
  /// What the row reads as. Typed only when there is no @ref quote and no
  /// @ref reference: a value the query constructed, such as a count, has no
  /// address to point at.
  std::string text;
  /// The cell the row is, in the arena the row was produced in or read into.
  /// Written as a reference cell in the output store (an operation handle)
  /// rather than as the "#N" text that names it; text output still prints "#N"
  /// from the producer's own value. A row must not outlive that arena.
  std::optional<zigzag::vortex::CellReference> reference;
  /// The cells the row came from, in order, arena cells like @ref reference:
  /// a foreign operation handle each, filed along d.source. Never a
  /// "<store>#cell=<N>" string.
  std::vector<zigzag::vortex::CellReference> sources;
  /// Where the row's text already lives. A row written from one transcludes
  /// those bytes rather than typing a copy of them.
  std::optional<QuotedSpans> quote;

  /// Rows are equal by what they say; a row read back from a store quotes
  /// that store, which the row it was written from did not.
  bool operator==(const ResultRow &other) const {
    return (reference || other.reference ? reference == other.reference
                                         : text == other.text) &&
           sources == other.sources;
  }
};

/// promote() refused to carry a row's cell, or a cell it came from, into the
/// output store; refusal() is its typed reason. The store was not written to
/// by the refused promotion (promote refuses before its first operation).
class ResultCellRefused : public std::invalid_argument {
public:
  explicit ResultCellRefused(zigzag::PromoteRefusal refusal)
      : std::invalid_argument("result cell refused: " +
                              zigzag::toString(refusal)),
        refusal_(refusal) {}
  [[nodiscard]] const zigzag::PromoteRefusal &refusal() const noexcept {
    return refusal_;
  }

private:
  zigzag::PromoteRefusal refusal_;
};

/**
 * @brief Write rows on d.result; d.source hangs an inspectable provenance
 *        cell from each row.
 *
 * Every cell a row names is an arena cell of @p arena. One a store owns
 * (ArenaManifold::ownerOf) is written as a foreign operation handle naming
 * that store and operation; one the evaluation minted goes through promote()
 * and is relocated with its content.
 *
 * @return The store's designated current version.
 * @throws std::invalid_argument when a row quotes bytes @p store cannot name
 *         -- a scroll another permascroll holds -- rather than copying them.
 * @throws ResultCellRefused when promote() refuses a row's cell or source.
 */
MicroversionId writeResultSlice(Store &store, std::span<const ResultRow> rows,
                                const zigzag::ArenaManifold &arena);

/// Attach @p store to @p arena as a space (once per store: a store already
/// attached answers its space), so the cells of its result rank are arena
/// cells. @p store must outlive @p arena.
[[nodiscard]] std::uint32_t attachResultStore(zigzag::ArenaManifold &arena,
                                              const Store &store,
                                              MicroversionId version);

/// The result rank's cells in order as arena cells of the space attached for
/// @p store by attachResultStore().
[[nodiscard]] std::vector<zigzag::vortex::CellReference>
resultCells(zigzag::ArenaManifold &arena, const Store &store,
            MicroversionId version);

/// What readResultSlice does with each row's d.source cells.
enum class SourceCells : std::uint8_t {
  Resolve, ///< name each as an arena cell; a store the arena lacks is refused
  Skip,    ///< leave @ref ResultRow::sources empty, for a reader that names the
           ///< rows themselves as the provenance of what it writes next
};

/// Read the public result rank, preserving row order and provenance. A text
/// row quotes its cell's spans in @p store, which must outlive the rows; a
/// reference row is the arena cell of the operation its handle names, which
/// must belong to a store already attached to @p arena (the rows are valid
/// while that arena lives). A reference to a store the arena does not hold, and
/// a source that is not a reference (a store written before sources were
/// cells), are refused, not guessed.
[[nodiscard]] std::vector<ResultRow>
readResultSlice(const Store &store, MicroversionId version,
                zigzag::ArenaManifold &arena,
                SourceCells sourceCells = SourceCells::Resolve);

} // namespace xanadu

#endif // COMMON_XANADU_RESULT_SLICE_HPP
