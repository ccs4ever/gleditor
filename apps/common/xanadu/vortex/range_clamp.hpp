/**
 * @file range_clamp.hpp
 * @brief The `[start, end]` window a path step applies to its output.
 *
 * A step's clamp is a fact about the path, not about the syntax that wrote it:
 * the cell vocabulary (path_cells.hpp) holds one and every frontend that
 * writes paths converts its own surface bounds to it.
 */
#ifndef COMMON_XANADU_VORTEX_RANGE_CLAMP_HPP
#define COMMON_XANADU_VORTEX_RANGE_CLAMP_HPP

#include <cstdint>
#include <optional>

namespace zigzag::vortex {

/// Places count from 0, like every Vortex position, and from -1 at the end. A
/// frontend that counts from 1 converts its own bounds (VQL does in
/// vql/ast.hpp).
struct RangeClamp {
  std::int64_t start{0};
  std::optional<std::int64_t> end{std::nullopt};
};

} // namespace zigzag::vortex

#endif // COMMON_XANADU_VORTEX_RANGE_CLAMP_HPP