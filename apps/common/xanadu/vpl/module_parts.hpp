/**
 * @file module_parts.hpp
 * @brief What a VPL file offers as a module: each name it sets and the value
 *        it ends with, each as a program that holds only what that one needs.
 */
#ifndef COMMON_XANADU_VPL_MODULE_PARTS_HPP
#define COMMON_XANADU_VPL_MODULE_PARTS_HPP

#include <string>
#include <vector>

#include "common/xanadu/vpl/ast.hpp"

namespace xanadu::vpl {

/// One export of a file.
struct ModulePart {
  std::string name;
  /// The statements the export reads, then its value. Its arguments are what
  /// the export takes; its functions in braces stay the file's.
  Program program;
};

/// The exports of @p file: every name it sets, as what the name holds at the
/// end, and as @p result the value of a last statement that sets none. A name
/// that holds a function in braces is that function, so that a call from
/// another module passes its arguments. Throws std::invalid_argument when the
/// file sets @p result and ends in a value too, or offers nothing.
[[nodiscard]] std::vector<ModulePart> modulePartsOf(const Program &file,
                                                    const std::string &result);

} // namespace xanadu::vpl

#endif // COMMON_XANADU_VPL_MODULE_PARTS_HPP
