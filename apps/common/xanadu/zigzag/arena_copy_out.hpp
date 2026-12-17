#pragma once

#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

#include <gleditor/cpp26.hpp>

#include "common/xanadu/ops.hpp"
#include "common/xanadu/spool.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"

namespace zigzag {

/// Why a result cell cannot be carried across a release() exactly.
enum class CopyOutRefusal : std::uint8_t {
  ProxyCell,  ///< names a cell in a foreign space the release detaches
  QuotedCell, ///< quotes spans in a space the release detaches, or is an
              ///< occurrence view
  LinkedCell, ///< links to a cell that outlives the release, or on a dimension
              ///< the release un-names
  DimensionCell, ///< is an arena dimension, which release() un-names
  HandleValue,   ///< its value is a handle that names no cell, or a kind of
                 ///< handle (extern or foreign) a copy cannot restate
  RuntimeObject, ///< an integer that names a runtime object (a closure or
                 ///< bindings record) the program minted, which a copy cannot
                 ///< re-point
};

[[nodiscard]] constexpr const char *toString(CopyOutRefusal why) noexcept {
  switch (why) {
  case CopyOutRefusal::ProxyCell:
    return "proxy cell";
  case CopyOutRefusal::QuotedCell:
    return "quoted cell in a space the program attached";
  case CopyOutRefusal::LinkedCell:
    return "cell linked to a cell that outlives the program";
  case CopyOutRefusal::DimensionCell:
    return "dimension cell";
  case CopyOutRefusal::HandleValue:
    return "handle-valued cell that names no cell";
  case CopyOutRefusal::RuntimeObject:
    return "integer naming a runtime object the program minted";
  }
  return "unknown";
}

struct CopyOutRefused {
  CopyOutRefusal reason{CopyOutRefusal::LinkedCell};
  CellRef cell{noCell};
};

[[nodiscard]] std::string toString(const CopyOutRefused &refused);

/// Whether @p cell is itself a claimed runtime object (a closure value or
/// descriptor root, a bindings descriptor, or the tag cell they share): it
/// carries the claim edge in either direction, or the reserved probe text. A
/// number is not one; runtimeObjectOf() is the question for a number. This is
/// the one predicate a conversion between a cell and an integer asks, because
/// an object's number is not stable across a release and a bare integer
/// cannot be re-pointed (design/projects/vortex-arena-moves-closures.md 15).
[[nodiscard]] bool isRuntimeObject(const ArenaManifold &arena, CellRef cell,
                                   std::optional<DimRef> claimDimension);

/// The runtime object @p cell is or names (an integer naming one), if any: the
/// cell itself when it is the object, another cell when it is an integer. An
/// object's records are reference cells, which a copy re-points and a
/// collection renumbers, so the object moves; an integer naming one is a number
/// and does not, which is the case callers refuse.
[[nodiscard]] std::optional<CellRef>
runtimeObjectOf(const ArenaManifold &arena, CellRef cell,
                std::optional<DimRef> claimDimension);

/**
 * @brief Cells a program minted under a mark, read out so they can outlive
 *        that mark's release().
 *
 * release() truncates everything above the mark, so a cell cannot be moved
 * below it: it is described here, the mark is released, and equal cells are
 * minted afresh afterwards. A cell is described by its value, its content run
 * (a quote keeps its space and spans) and its links to other cells the program
 * minted, and the cells those links reach are carried with it, so a linked
 * result keeps its whole topology. Anything else is refused by name rather than
 * copied inexactly. A cell that is not above the mark is not the program's,
 * and is passed through unchanged.
 */
class CopyOut {
public:
  /// Describe the cells of @p cells that @p arena minted since @p floor was
  /// taken. One description per distinct cell, so a cell appearing twice
  /// stays one cell.
  ///
  /// A runtime object the program minted is carried like any cell: its records
  /// are references, re-pointed at the copy. An integer that names one is a
  /// number a copy cannot re-point: it is copied as it is when it names an
  /// older object and @p mayShareRuntimeObject agrees that nothing the object
  /// names is the program's, and refused otherwise.
  [[nodiscard]] static std::expected<CopyOut, CopyOutRefused>
  capture(const ArenaManifold &arena, const Mark &floor,
          std::span<const CellRef> cells,
          std::optional<DimRef> runtimeObjectClaim,
          gleditor::cpp26::function_ref<bool(CellRef)> mayShareRuntimeObject);

  /// Mint the described cells in @p arena, which has been released to the
  /// floor, and answer the replacement of each cell captured.
  [[nodiscard]] std::unordered_map<CellRef, CellRef>
  materialize(ArenaManifold &arena) const;

  [[nodiscard]] std::size_t size() const noexcept { return cells_.size(); }

  /// The cells described, in the order they were found: what a caller that
  /// keeps state by cell number reads before the release, to carry it to the
  /// copies materialize() answers with.
  [[nodiscard]] std::vector<CellRef> sources() const;

private:
  /// One run piece: a span that outlives the release, or scratch text to be
  /// interned again.
  struct Piece {
    xanadu::PrimediaSpan span;
    std::string scratch;
    bool isScratch{false};
  };
  /// One link, to the cell it reached as the program held it.
  struct Edge {
    DimRef dim{noCell};
    DimVector dir{DimVector::POS};
    CellRef target{noCell};
  };
  struct Described {
    CellRef source{noCell};
    std::uint8_t valueKind{0};
    std::uint64_t valueBits{0};
    /// The cell a reference cell names, to be re-pointed at its copy when the
    /// program minted it.
    std::optional<CellRef> names;
    std::vector<Piece> run;
    /// Set for a cell quoting a store's spans, which stay addressed there.
    std::optional<std::uint32_t> quoteSpace;
    std::vector<Edge> edges;
  };
  std::vector<Described> cells_;
};

/// Rewrite every ref of @p cells that @p replacements names.
void applyCopyOut(const std::unordered_map<CellRef, CellRef> &replacements,
                  std::vector<CellRef> &cells) noexcept;

} // namespace zigzag
