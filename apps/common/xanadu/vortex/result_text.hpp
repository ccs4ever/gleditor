/**
 * @file result_text.hpp
 * @brief How a query result's value reads to a person, for every CellValue
 *        alternative the host can receive.
 */
#ifndef COMMON_XANADU_VORTEX_RESULT_TEXT_HPP
#define COMMON_XANADU_VORTEX_RESULT_TEXT_HPP

#include <string>

#include "common/xanadu/vortex/vortex_core.hpp"

namespace zigzag::vortex {

/// A cell the result names, spelled as the other front ends spell one
/// ("#12"). It is an address for reading, never a value to compute with: the
/// reference itself is what promote and export relocate.
[[nodiscard]] std::string referenceText(const CellReference &reference);

/// The result value as a person reads it: text as itself, a number or boolean
/// by its shortest round-trip spelling, a reference by referenceText.
[[nodiscard]] std::string resultText(const CellValue &value);

/// A term as Prolog writes one: `[1, 2]`, `pair(1, x)`. @p cell is its root, a
/// scalar or a reference to either; lazy values already evaluated are read
/// through, and one that is not is written `_lazy`. Never runs anything.
[[nodiscard]] std::string termText(const VortexCore &core, CellRef cell);

} // namespace zigzag::vortex

#endif // COMMON_XANADU_VORTEX_RESULT_TEXT_HPP
