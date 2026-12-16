/**
 * @file numeric_coercion.hpp
 * @brief The one road from a CellValue to a number.
 *
 * Every opcode and stdlib routine that needs a number reads it here. A typed
 * value (Int64, Double, Bool) converts; a reference and a string do not, and
 * say so. Text is never parsed at read time: a number is made a number when
 * its cell is minted (makeScalarCell), and a string that arrives here is data
 * that was never a number, which reading as 0 used to hide.
 */
#pragma once

#include <concepts>
#include <cstdint>
#include <expected>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <variant>

#include "common/xanadu/vortex/vortex_core.hpp"

namespace zigzag::vortex {

/// Why a value is no number.
enum class NotNumber : std::uint8_t {
  /// A reference names a cell; the cell's number is not its value.
  Reference,
  /// A string value: text that was never minted as a number.
  Text,
  /// Absent: there is no value to read as one.
  Absent,
};

/// The value as an Int64, or why it is not one. A Double truncates, a Bool is
/// 0 or 1, exactly as the callers read them before.
[[nodiscard]] inline std::expected<std::int64_t, NotNumber>
integerOf(const CellValue &value) noexcept {
  return std::visit(
      [](const auto &held) -> std::expected<std::int64_t, NotNumber> {
        using Held = std::remove_cvref_t<decltype(held)>;
        if constexpr (std::same_as<Held, std::int64_t>)
          return held;
        else if constexpr (std::same_as<Held, double>)
          return static_cast<std::int64_t>(held);
        else if constexpr (std::same_as<Held, bool>)
          return held ? 1 : 0;
        else if constexpr (std::same_as<Held, CellReference>)
          return std::unexpected{NotNumber::Reference};
        else if constexpr (std::same_as<Held, Absent>)
          return std::unexpected{NotNumber::Absent};
        else
          return std::unexpected{NotNumber::Text};
      },
      value);
}

/// The value as a Double, or why it is not one.
[[nodiscard]] inline std::expected<double, NotNumber>
realOf(const CellValue &value) noexcept {
  return std::visit(
      [](const auto &held) -> std::expected<double, NotNumber> {
        using Held = std::remove_cvref_t<decltype(held)>;
        if constexpr (std::same_as<Held, double>)
          return held;
        else if constexpr (std::same_as<Held, std::int64_t>)
          return static_cast<double>(held);
        else if constexpr (std::same_as<Held, bool>)
          return held ? 1.0 : 0.0;
        else if constexpr (std::same_as<Held, CellReference>)
          return std::unexpected{NotNumber::Reference};
        else if constexpr (std::same_as<Held, Absent>)
          return std::unexpected{NotNumber::Absent};
        else
          return std::unexpected{NotNumber::Text};
      },
      value);
}

[[nodiscard]] constexpr std::string_view
describe(const NotNumber why) noexcept {
  switch (why) {
  case NotNumber::Reference:
    return "a reference names a cell and is not a number";
  case NotNumber::Absent:
    return "an absent value is not a number";
  case NotNumber::Text:
    break;
  }
  return "a string value is not a number";
}

/// Thrown where a number is wanted and the operand is none. The VM catches it
/// at the opcode boundary and reports the ordinary typed Precondition fault;
/// stdlib callers see an std::invalid_argument, their usual refusal.
struct OperandIsNotANumber : std::invalid_argument {
  explicit OperandIsNotANumber(const NotNumber reason)
      : std::invalid_argument(std::string{describe(reason)}), why(reason) {}
  NotNumber why;
};

/// Thrown where an operand must name a cell and is absent. Caught at the
/// opcode boundary like OperandIsNotANumber, as a Precondition fault.
struct OperandIsAbsent : std::invalid_argument {
  OperandIsAbsent()
      : std::invalid_argument("an absent operand names no cell") {}
};

/// integerOf for a site that cannot go on without a number.
[[nodiscard]] inline std::int64_t requireInteger(const CellValue &value) {
  const auto number = integerOf(value);
  if (!number) throw OperandIsNotANumber{number.error()};
  return *number;
}

/// realOf for a site that cannot go on without a number.
[[nodiscard]] inline double requireReal(const CellValue &value) {
  const auto number = realOf(value);
  if (!number) throw OperandIsNotANumber{number.error()};
  return *number;
}

} // namespace zigzag::vortex
