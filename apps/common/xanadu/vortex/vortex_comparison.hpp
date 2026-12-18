#ifndef COMMON_XANADU_VORTEX_VORTEX_COMPARISON_HPP
#define COMMON_XANADU_VORTEX_VORTEX_COMPARISON_HPP

#include "common/xanadu/vortex/vortex_core.hpp"
#include "common/xanadu/zigzag/query_scalar.hpp"

namespace zigzag::vortex {

/// The Equal case of the VM's VqlCompare, for a caller that holds two scalars
/// and not two operand slots. It is the one definition of "equal by value":
/// two plain text cells compare as text, and only a text against a number
/// infers a number from the text. A caller outside the VM (the path walker's
/// match test) calls this and keeps no copy of the rules.
/// A scalar read from a cell, as the VM's value type.
[[nodiscard]] inline CellValue cellValueOf(zigzag::QueryScalar scalar) {
  return std::visit([](auto &&held) -> CellValue { return std::move(held); },
                    std::move(scalar));
}

[[nodiscard]] bool equalByValue(const CellValue &left, const CellValue &right);

} // namespace zigzag::vortex

#endif // COMMON_XANADU_VORTEX_VORTEX_COMPARISON_HPP
