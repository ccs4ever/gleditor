#ifndef COMMON_XANADU_ZIGZAG_BUDGET_EXHAUSTED_HPP
#define COMMON_XANADU_ZIGZAG_BUDGET_EXHAUSTED_HPP

#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>

namespace zigzag {

/// Which counter a budget stop ran out of. A site that knows names it, so a
/// consumer can report the dimension without reading the message.
enum class BudgetDimension : std::uint8_t {
  Fuel,         ///< arena work fuel (ArenaManifold::consumeWork)
  Cycles,       ///< VM steps a run may take
  Cells,        ///< the arena's cell ceiling
  ScratchBytes, ///< the arena's scratch text limit
  Depth,        ///< activation-frame depth
};

/**
 * @brief A work, byte, depth or count budget ran out.
 *
 * Its own type, so a consumer that must tell "ran out of budget" from any
 * other failure dispatches on the type and never on the message text, which
 * is for display only. It derives from std::runtime_error so every existing
 * handler that already treats a budget refusal as a runtime failure still
 * catches it.
 */
class BudgetExhausted : public std::runtime_error {
public:
  /// A stop whose site does not say which counter ran out.
  using std::runtime_error::runtime_error;

  BudgetExhausted(const std::string &message, const BudgetDimension dimension)
      : std::runtime_error(message), dimension_(dimension) {}
  BudgetExhausted(const char *message, const BudgetDimension dimension)
      : std::runtime_error(message), dimension_(dimension) {}

  /// A stop at a limit that is a `system://settings` row: @p limitKey is that
  /// row's key, carried as data so no consumer names the row by reading the
  /// message (design/projects/limits-as-settings.md §3.4). The key is a
  /// string literal with static storage, so it is held by view.
  BudgetExhausted(const std::string &message, const std::string_view limitKey)
      : std::runtime_error(message), limitKey_(limitKey) {}
  BudgetExhausted(const char *message, const std::string_view limitKey)
      : std::runtime_error(message), limitKey_(limitKey) {}

  /// The counter that ran out, or nullopt when the site did not say.
  [[nodiscard]] std::optional<BudgetDimension> dimension() const noexcept {
    return dimension_;
  }

  /// The row this stop ran out of, when the site names one.
  [[nodiscard]] std::optional<std::string_view> limitKey() const noexcept {
    return limitKey_;
  }

private:
  std::optional<BudgetDimension> dimension_;
  std::optional<std::string_view> limitKey_;
};

/**
 * @brief A size or count limit was exceeded: the refusal that is not a spent
 *        work budget (a descriptor, snapshot or pipeline that is too large).
 *
 * A `std::length_error`, so every handler that caught the old throw still
 * does, carrying the `system://settings` key of the row it stopped at as
 * data.
 */
class LimitExceeded : public std::length_error {
public:
  LimitExceeded(const std::string &message, const std::string_view limitKey)
      : std::length_error(message), limitKey_(limitKey) {}
  LimitExceeded(const char *message, const std::string_view limitKey)
      : std::length_error(message), limitKey_(limitKey) {}

  [[nodiscard]] std::string_view limitKey() const noexcept { return limitKey_; }

private:
  std::string_view limitKey_;
};

/// The row key a caught exception stands for, or nothing when its site did not
/// name one. Dispatches on the type, never on the message.
[[nodiscard]] inline std::optional<std::string_view>
limitKeyOf(const std::exception &cause) noexcept {
  if (const auto *budget = dynamic_cast<const BudgetExhausted *>(&cause))
    return budget->limitKey();
  if (const auto *limit = dynamic_cast<const LimitExceeded *>(&cause))
    return limit->limitKey();
  return std::nullopt;
}

} // namespace zigzag

#endif // COMMON_XANADU_ZIGZAG_BUDGET_EXHAUSTED_HPP
