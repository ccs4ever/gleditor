/**
 * @file result_text.hpp
 * @brief How a query result's value reads to a person, for every CellValue
 *        alternative the host can receive.
 */
#ifndef COMMON_XANADU_VORTEX_RESULT_TEXT_HPP
#define COMMON_XANADU_VORTEX_RESULT_TEXT_HPP

#include <string>

#include "common/xanadu/vortex/vortex_core.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"

namespace zigzag::vortex {

/// A cell the result names, spelled as the other front ends spell one
/// ("#12"). It is an address for reading, never a value to compute with: the
/// reference itself is what promote and export relocate.
[[nodiscard]] std::string referenceText(const CellReference &reference);

/// The result value as a person reads it: text as itself, a number or boolean
/// by its shortest round-trip spelling, a reference by referenceText.
[[nodiscard]] std::string resultText(const CellValue &value);

/// The arguments of a request of the output service (kOutputService) as the
/// one text it asks to print: each by resultText, in order.
[[nodiscard]] std::string hostText(const HostRequest &request);

} // namespace zigzag::vortex

#endif // COMMON_XANADU_VORTEX_RESULT_TEXT_HPP
