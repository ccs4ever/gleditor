#include "common/xanadu/vortex/result_text.hpp"

#include <type_traits>
#include <variant>

#include "common/xanadu/scalar.hpp"

namespace zigzag::vortex {

std::string referenceText(const CellReference &reference) {
  return "#" + std::to_string(reference.cell);
}

std::string resultText(const CellValue &value) {
  return std::visit(
      [](const auto &held) -> std::string {
        using T = std::decay_t<decltype(held)>;
        if constexpr (std::is_same_v<T, std::string>)
          return held;
        else if constexpr (std::is_same_v<T, CellReference>)
          return referenceText(held);
        else if constexpr (std::is_same_v<T, Absent>)
          return std::string{absentText};
        else
          return xanadu::scalarValue(held).text;
      },
      value);
}

std::string hostText(const HostRequest &request) {
  std::string out;
  for (const CellRef argument : request.arguments)
    if (const auto value = request.core.render(argument))
      out += resultText(*value);
  return out;
}

} // namespace zigzag::vortex
