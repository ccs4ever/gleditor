#ifndef COMMON_XANADU_VAGENT_LATE_CODE_HPP
#define COMMON_XANADU_VAGENT_LATE_CODE_HPP

/**
 * @file late_code.hpp
 * @brief The closures of a program that wait for all its other code.
 *
 * The body of a `lazy e` and a `def` passed as a function run in a frame, which
 * lists every cell that they write, in the defs they call as well. So whatever
 * compiler emits them, their frames are made once every def has its code.
 */

#include <expected>
#include <vector>

#include "common/xanadu/vagent/fragment.hpp"
#include "common/xanadu/vortex/vortex_core.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"

namespace xanadu::vagent {

/// Makes the function of each `def` a program names as a value, and clears
/// @p functions. @p ops gets the instructions it makes.
[[nodiscard]] std::expected<void, Diagnostic>
finishFunctions(zigzag::vortex::VortexCore &core, zigzag::vortex::VortexVM &vm,
                std::vector<PendingFunction> &functions,
                std::vector<zigzag::CellRef> &ops);

/// Finishes the bodies of the program's `lazy e` expressions, and clears
/// @p delays. @p ops gets the instructions it makes.
[[nodiscard]] std::expected<void, Diagnostic>
finishDelays(zigzag::vortex::VortexCore &core, zigzag::vortex::VortexVM &vm,
             std::vector<PendingDelay> &delays,
             std::vector<zigzag::CellRef> &ops);

} // namespace xanadu::vagent

#endif // COMMON_XANADU_VAGENT_LATE_CODE_HPP
