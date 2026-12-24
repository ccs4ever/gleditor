/**
 * @file limit_stop.hpp
 * @brief A refusal that carries the `system://settings` key of the row whose
 *        bound caused it, as data (design/projects/limits-as-settings.md §3.4,
 *        card L7).
 *
 * Standard library only. The store, publication and swarm code reports a
 * bound that stops it by exception or by a status field; this is the one
 * exception type for it, so a caller reads the key from the type and never
 * from the message. The message names the row and the numbers and never the
 * input that tripped it (a hostile peer's title, address or bytes).
 */
#ifndef COMMON_XANADU_LIMIT_STOP_HPP
#define COMMON_XANADU_LIMIT_STOP_HPP

#include <cstdint>
#include <exception>
#include <format>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>

#include "common/xanadu/zigzag/budget_exhausted.hpp"

namespace xanadu {

/// The text a limit stop ends with: the row, its value and where to raise it.
/// The same shape `namingTheRow` gives a program, for code that reports to a
/// person rather than to a program (a download's status line).
[[nodiscard]] inline std::string limitStopText(const std::string_view what,
                                               const std::string_view key,
                                               const std::int64_t value) {
  return std::format("{} ({} = {}; raise it in system://settings)", what, key,
                     value);
}

/// What an exception that was stopped by a settings row carries as data: the
/// row's key. A base of every such exception, so `limitKeyOf` finds it by type
/// and never by message.
class LimitKeyHolder {
public:
  explicit LimitKeyHolder(const std::string_view key) noexcept : key_(key) {}
  virtual ~LimitKeyHolder()                         = default;
  LimitKeyHolder(const LimitKeyHolder &)            = default;
  LimitKeyHolder &operator=(const LimitKeyHolder &) = default;

  /// The row whose bound stopped the work.
  [[nodiscard]] std::string_view limitKey() const noexcept { return key_; }

private:
  std::string_view key_;
};

/// A bound that is a settings row stopped the work. A `std::runtime_error`,
/// so every handler that caught the plain error it replaces still does.
class LimitStop : public std::runtime_error, public LimitKeyHolder {
public:
  LimitStop(const std::string_view what, const std::string_view key,
            const std::int64_t value)
      : std::runtime_error(limitStopText(what, key, value)),
        LimitKeyHolder(key) {}
};

/// A refusal that carries its row's key as data when the site that made it
/// only has a message and a key (an error value an evaluator returned and a
/// route rethrows). Same base as `LimitStop`, without the value in the text.
class LimitRefusal : public std::runtime_error, public LimitKeyHolder {
public:
  LimitRefusal(const std::string &what, const std::string_view key)
      : std::runtime_error(what), LimitKeyHolder(key) {}
};

/// Throws @p what as a `LimitRefusal` when @p key names a row, as a plain
/// `std::runtime_error` when it does not.
[[noreturn]] inline void refuse(const std::string &what,
                                const std::optional<std::string_view> key) {
  if (key) throw LimitRefusal(what, *key);
  throw std::runtime_error(what);
}

/// The row key a caught exception stands for, or nothing when its site did not
/// name one. Dispatches on the type, never on the message.
[[nodiscard]] inline std::optional<std::string_view>
limitKeyOf(const std::exception &cause) noexcept {
  if (const auto *keyed = dynamic_cast<const LimitKeyHolder *>(&cause);
      keyed != nullptr && !keyed->limitKey().empty())
    return keyed->limitKey();
  return zigzag::limitKeyOf(cause);
}

} // namespace xanadu

#endif // COMMON_XANADU_LIMIT_STOP_HPP
