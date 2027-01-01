/**
 * @file origin.hpp
 * @brief The cell that a copy of another language's value was made from.
 *
 * A name of Vicon, VLACE or VPL holds the content of a value in a cell of its
 * own, so the links of the cell a routine answered stay behind. A copy of such
 * an answer therefore names the cell it was made from on `+d.vortex.origin`,
 * by a reference cell of its own, as a link would evict what the far end held.
 * What reads the copy's value sees no difference. What passes it on to another
 * language passes the cell it names (VortexCore::originOf, or the opcode Deref
 * in code), so a routine that follows links finds them, and one that writes
 * links writes them where every copy finds them.
 *
 * Code says when it makes such a copy, by a fifth operand of the Value that
 * writes the whole content (CopyOrigin): code that copies a cell to have one of
 * its own to link leaves it out. A copy of a copy names the same cell. A cell
 * that is written to is a copy no longer, so a variable that is given another
 * value lets go of the first.
 *
 * The same operand says whether backtracking takes the write back (copyStands):
 * the assignment of a goal-directed language stays when the goal it stands in
 * is tried again (vortex_standing.cpp).
 */
#ifndef COMMON_XANADU_VORTEX_ORIGIN_HPP
#define COMMON_XANADU_VORTEX_ORIGIN_HPP

#include <cstdint>
#include <string_view>

namespace zigzag::vortex {

inline constexpr std::string_view originDimensionName = "d.vortex.origin";

enum class CopyOrigin : std::int64_t {
  Keep = 1, ///< names what the source names, when that is a copy itself
  Name = 2, ///< and the source otherwise: a cell another language answered
};

/// Added to a CopyOrigin, or alone: backtracking leaves the write as it is.
inline constexpr std::int64_t copyStands = 4;

} // namespace zigzag::vortex

#endif // COMMON_XANADU_VORTEX_ORIGIN_HPP
