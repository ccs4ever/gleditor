/**
 * @file range_clamp.hpp
 * @brief The `[start, end]` window a path step applies to its output.
 *
 * A step's clamp is a fact about the path, not about the syntax that wrote it:
 * the cell vocabulary (path_cells.hpp) and the VQL AST both hold one, so the
 * type lives in the lowest shared layer and neither side keeps a copy.
 */
#ifndef COMMON_XANADU_VORTEX_RANGE_CLAMP_HPP
#define COMMON_XANADU_VORTEX_RANGE_CLAMP_HPP

#include <cstdint>
#include <optional>

namespace zigzag::vortex {

struct RangeClamp {
  std::int64_t start{1};
  std::optional<std::int64_t> end{std::nullopt};
};

} // namespace zigzag::vortex

#endif // COMMON_XANADU_VORTEX_RANGE_CLAMP_HPP