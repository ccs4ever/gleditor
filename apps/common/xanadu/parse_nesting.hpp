/**
 * @file parse_nesting.hpp
 * @brief The nesting bound of a recursive-descent parser, counted where the
 *        parser recurses, and the refusal that names its row
 *        (design/projects/limits-as-settings.md §3.5, card L4).
 *
 * Standard library only. A parser that recurses once per level of its input
 * spends native stack per level, so an input of a million open brackets is a
 * crash, not an error, unless the parser counts. Each parser keeps a counter
 * beside its cursor and opens a `NestingLevel` at the head of every function
 * that is on a cycle of its call graph (one per cycle is enough; the guarded
 * set is the one `tests/xuzz/native_stack_limits_test.cpp` checks by running
 * the deepest input). The row that bounds it carries a `max` from the stack
 * measured per level (`limit_row.hpp`, `nativeDepthBounds`).
 */
#ifndef COMMON_XANADU_PARSE_NESTING_HPP
#define COMMON_XANADU_PARSE_NESTING_HPP

#include <cstddef>
#include <stdexcept>
#include <string>
#include <string_view>

#include "common/xanadu/limit_stop.hpp"

namespace xanadu {

/// One level of a recursive production, open for the life of the object.
class NestingLevel {
public:
  explicit NestingLevel(std::size_t &depth) noexcept : depth_(depth) {
    ++depth_;
  }
  NestingLevel(const NestingLevel &)            = delete;
  NestingLevel &operator=(const NestingLevel &) = delete;
  ~NestingLevel() { --depth_; }

  /// True once the open levels, this one included, pass @p limit.
  [[nodiscard]] bool exceeds(const std::size_t limit) const noexcept {
    return depth_ > limit;
  }

private:
  std::size_t &depth_;
};

/// A parser stopped by its nesting row, for the parsers that report by
/// exception. The row's key is data (`limitKey()`), the message names the
/// place the parser had reached and never echoes the input.
class NestingRefusal : public std::runtime_error, public LimitKeyHolder {
public:
  NestingRefusal(const std::string_view language, const std::size_t limit,
                 const std::size_t line, const std::size_t column,
                 const std::string_view key)
      : std::runtime_error(std::string{language} + " nesting is deeper than " +
                           std::to_string(limit) + " levels at line " +
                           std::to_string(line) + ", column " +
                           std::to_string(column)),
        LimitKeyHolder(key) {}
};

} // namespace xanadu

#endif // COMMON_XANADU_PARSE_NESTING_HPP
