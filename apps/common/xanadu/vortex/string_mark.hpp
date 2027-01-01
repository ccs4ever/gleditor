/**
 * @file string_mark.hpp
 * @brief What sets a text written "so" apart from an atom.
 *
 * Both are a cell with content, and every language reads and compares the two
 * alike: "abc" = abc holds, as it has to for a text that VQL or VPL made. A
 * string has one link more, to itself on a dimension of the engine's own, for
 * the goals that ask which of the two a program wrote.
 */
#ifndef XANADU_VORTEX_STRING_MARK_HPP
#define XANADU_VORTEX_STRING_MARK_HPP

#include <algorithm>
#include <string_view>

#include "common/xanadu/vortex/vortex_core.hpp"

namespace zigzag::vortex {

/// Named as one of the engine's, so that a marked text crosses to another
/// language as the plain text it is (kept_term.cpp, OwnLinks).
inline constexpr std::string_view stringMarkDimension = "d.vortex.string";

/// Makes the text @p cell holds a string.
inline void markString(VortexCore &core, const CellRef cell) {
  zigzag::expectWritten(
      core.arena().link(cell, core.findOrMintDimension(stringMarkDimension),
                        DimVector::POS, cell));
}

/// Whether the cell itself, not what it is bound to, is a string.
[[nodiscard]] inline bool isString(const VortexCore &core, const CellRef cell) {
  const auto &arena = core.arena();
  return std::ranges::any_of(
      arena.dimensionsOf(cell), [&](const zigzag::DimLink &link) {
        return link.pos == cell &&
               arena.textOf(link.dim) == stringMarkDimension;
      });
}

} // namespace zigzag::vortex

#endif // XANADU_VORTEX_STRING_MARK_HPP
