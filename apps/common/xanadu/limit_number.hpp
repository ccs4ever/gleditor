/**
 * @file limit_number.hpp
 * @brief The one way a limit's number is read from text and printed back:
 *        locale-independent, strict, and exact for every double
 *        (design/projects/limits-as-settings.md, card REALROWS).
 *
 * Standard library only. `std::from_chars` and `std::to_chars` never consult
 * the locale, `from_chars` must use up the whole text, and `to_chars` prints
 * the shortest text that reads back to the same bits, so a printed limit is
 * the number that was held, not a neighbour of it.
 */
#ifndef COMMON_XANADU_LIMIT_NUMBER_HPP
#define COMMON_XANADU_LIMIT_NUMBER_HPP

#include <array>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace xanadu {

/// @p text as an integer, or nothing: no sign but `-`, no space, no trailing
/// character, so `1.5`, `12abc` and `` are not integers.
[[nodiscard]] inline std::optional<std::int64_t>
parseLimitInteger(const std::string_view text) noexcept {
  std::int64_t value{};
  const auto [end, error] =
      std::from_chars(text.data(), text.data() + text.size(), value);
  if (text.empty() || error != std::errc{} || end != text.data() + text.size())
    return std::nullopt;
  return value;
}

/// @p text as a finite real, or nothing: no space, no trailing character, and
/// neither `nan` nor `inf`. An integer's text is a real.
[[nodiscard]] inline std::optional<double>
parseLimitReal(const std::string_view text) noexcept {
  double value{};
  const auto [end, error] =
      std::from_chars(text.data(), text.data() + text.size(), value);
  if (text.empty() || error != std::errc{} ||
      end != text.data() + text.size() || !std::isfinite(value))
    return std::nullopt;
  return value;
}

/// @p value as the shortest text that `parseLimitReal` reads back to the same
/// bits. A non-finite value has no limit text.
[[nodiscard]] inline std::string formatLimitReal(const double value) {
  std::array<char, 64> buffer{};
  const auto [end, error] =
      std::to_chars(buffer.data(), buffer.data() + buffer.size(), value);
  if (error != std::errc{}) return {};
  return std::string{buffer.data(), end};
}

} // namespace xanadu

#endif // COMMON_XANADU_LIMIT_NUMBER_HPP
