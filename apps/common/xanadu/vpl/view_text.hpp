/**
 * @file view_text.hpp
 * @brief How a VPL value reads when a program prints it.
 *
 * Device-free.
 */
#ifndef COMMON_XANADU_VPL_VIEW_TEXT_HPP
#define COMMON_XANADU_VPL_VIEW_TEXT_HPP

#include <string>

#include "common/xanadu/vortex/vortex_core.hpp"
#include "common/xanadu/vpl/view.hpp"

namespace xanadu::vpl {

/// @p view as a program prints it: a matrix a row to a line, any other array
/// with its elements a space apart, an enclosed value between `<` and `>`.
[[nodiscard]] std::string viewText(const VplView &view,
                                   zigzag::vortex::VortexCore &core);

} // namespace xanadu::vpl

#endif // COMMON_XANADU_VPL_VIEW_TEXT_HPP
