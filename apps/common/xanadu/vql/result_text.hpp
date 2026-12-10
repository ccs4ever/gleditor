/**
 * @file result_text.hpp
 * @brief How a query result's value reads to a person, for every CellValue
 *        alternative the host can receive.
 */
#ifndef COMMON_XANADU_VQL_RESULT_TEXT_HPP
#define COMMON_XANADU_VQL_RESULT_TEXT_HPP

#include <string>

#include "common/xanadu/vortex/vortex_core.hpp"

namespace xanadu::vql {

/// A cell the result names, spelled as the other front ends spell one
/// ("#12"). It is an address for reading, never a value to compute with: the
/// reference itself is what promote and export relocate.
[[nodiscard]] std::string
referenceText(const zigzag::vortex::CellReference &reference);

/// The result value as a person reads it: text as itself, a number or boolean
/// by its shortest round-trip spelling, a reference by referenceText.
[[nodiscard]] std::string resultText(const zigzag::vortex::CellValue &value);

} // namespace xanadu::vql

#endif // COMMON_XANADU_VQL_RESULT_TEXT_HPP
