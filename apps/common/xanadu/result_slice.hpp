/**
 * @file result_slice.hpp
 * @brief Inspectable result rows shared by the query and array REPLs.
 */
#ifndef COMMON_XANADU_RESULT_SLICE_HPP
#define COMMON_XANADU_RESULT_SLICE_HPP

#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <variant>
#include <vector>

#include "common/xanadu/extern_ref.hpp"
#include "common/xanadu/store.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"

namespace xanadu {

/// Bytes that already have an address: spans in @ref store's own scrolls.
struct QuotedSpans {
  const Store *store{nullptr};
  std::vector<PrimediaSpan> spans;
};

/// A cell the producer holds in an arena. The writer carries it into the
/// output store with promote(), so a proxy of a loaded store's cell becomes a
/// foreign operation handle and a cell the query minted is relocated.
struct ArenaCell {
  const zigzag::ArenaManifold *arena{nullptr};
  zigzag::CellRef cell{};
  bool operator==(const ArenaCell &) const = default;
};

/// A cell named without a spelling: one the producer holds (written through
/// promote) or an operation of some store, named by that store's identity and
/// the operation it produced (read back from a result store).
using CellName = std::variant<ArenaCell, GlobalOpRef>;

/// @p cell of @p store as a GlobalOpRef whose scroll is the store's own
/// document identity ("store:" and its DocumentId), for a producer with no
/// arena to promote from. Nothing when @p store holds no operation there.
[[nodiscard]] std::optional<GlobalOpRef> storeCellRef(const Store &store,
                                                      zigzag::CellRef cell);

struct ResultRow {
  /// What the row reads as. Typed only when there is no @ref quote and no
  /// @ref reference: a value the query constructed, such as a count, has no
  /// address to point at.
  std::string text;
  /// The cell the row is. Written as a reference cell in the output store
  /// (an operation handle) rather than as the "#N" text that names it; text
  /// output still prints "#N" from the producer's own value.
  std::optional<CellName> reference;
  /// The cells the row came from, in order: a foreign operation handle each,
  /// filed along d.source. Never a "<store>#cell=<N>" string.
  std::vector<CellName> sources;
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
 * @return The store's designated current version.
 * @throws std::invalid_argument when a row quotes bytes @p store cannot name
 *         -- a scroll another permascroll holds -- rather than copying them.
 * @throws ResultCellRefused when promote() refuses a row's cell or source.
 */
MicroversionId writeResultSlice(Store &store, std::span<const ResultRow> rows);

/// Read the public result rank, preserving row order and provenance. A text
/// row quotes its cell's spans in @p store, which must outlive the rows; a
/// reference row names its operation. A source that is not a reference (a
/// store written before sources were cells) is refused, not parsed.
[[nodiscard]] std::vector<ResultRow> readResultSlice(const Store &store,
                                                     MicroversionId version);

} // namespace xanadu

#endif // COMMON_XANADU_RESULT_SLICE_HPP
