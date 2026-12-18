#ifndef COMMON_XANADU_ZIGZAG_BUDGET_EXHAUSTED_HPP
#define COMMON_XANADU_ZIGZAG_BUDGET_EXHAUSTED_HPP

#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>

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

  /// The counter that ran out, or nullopt when the site did not say.
  [[nodiscard]] std::optional<BudgetDimension> dimension() const noexcept {
    return dimension_;
  }

private:
  std::optional<BudgetDimension> dimension_;
};

} // namespace zigzag

#endif // COMMON_XANADU_ZIGZAG_BUDGET_EXHAUSTED_HPP
