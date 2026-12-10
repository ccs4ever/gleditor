#ifndef COMMON_XANADU_ZIGZAG_BUDGET_EXHAUSTED_HPP
#define COMMON_XANADU_ZIGZAG_BUDGET_EXHAUSTED_HPP

#include <stdexcept>

namespace zigzag {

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
  using std::runtime_error::runtime_error;
};

} // namespace zigzag

#endif // COMMON_XANADU_ZIGZAG_BUDGET_EXHAUSTED_HPP
