#ifndef COMMON_XANADU_VAGENT_KEPT_VALUES_HPP
#define COMMON_XANADU_VAGENT_KEPT_VALUES_HPP

/**
 * @file kept_values.hpp
 * @brief What a `def` passed as a function changes in its agent.
 *
 * A function is called back inside a Collect, which undoes what it wrote once
 * it has answered. So that a field the `def` gave a value keeps it, as text
 * written there stays written, the turn holds the value outside the arena:
 *
 * - before the agent calls out, it hands over its fields as they are now;
 * - the `def` takes them when it is called and hands them back when it answers;
 * - once the call has answered, the agent takes them and writes them itself.
 *
 * A call whose changes are not wanted, as in a condition, is one after which
 * nothing takes them: the next call out hands over the agent's own values
 * again. Both are requests to the host (HostRequest), which backtracking does
 * not take back, and which last as long as the turn.
 */

#include <string>
#include <string_view>
#include <unordered_map>

#include "common/xanadu/vortex/vortex_vm.hpp"

namespace xanadu::vagent {

/// Hands over fields: the name and the cell of each, in turn.
inline constexpr std::string_view kKeepService{"agent-keep"};
/// Answers the value handed over last for the field whose name it is given.
inline constexpr std::string_view kKeptService{"agent-kept"};

/// Offers the two services to what runs on @p vm while this lives.
class KeptValues {
public:
  explicit KeptValues(zigzag::vortex::VortexVM &vm);
  KeptValues(const KeptValues &)            = delete;
  KeptValues &operator=(const KeptValues &) = delete;
  ~KeptValues();

private:
  zigzag::vortex::VortexVM &vm_;
  std::unordered_map<std::string, zigzag::vortex::CellValue> values_;
};

} // namespace xanadu::vagent

#endif // COMMON_XANADU_VAGENT_KEPT_VALUES_HPP
