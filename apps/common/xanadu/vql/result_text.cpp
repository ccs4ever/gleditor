#include "common/xanadu/vql/result_text.hpp"

#include <type_traits>
#include <variant>

#include "common/xanadu/scalar.hpp"

namespace xanadu::vql {

std::string referenceText(const zigzag::vortex::CellReference &reference) {
  return "#" + std::to_string(reference.cell);
}

std::string resultText(const zigzag::vortex::CellValue &value) {
  return std::visit(
      [](const auto &held) -> std::string {
        using T = std::decay_t<decltype(held)>;
        if constexpr (std::is_same_v<T, std::string>)
          return held;
        else if constexpr (std::is_same_v<T, zigzag::vortex::CellReference>)
          return referenceText(held);
        else
          return scalarValue(held).text;
      },
      value);
}

} // namespace xanadu::vql
