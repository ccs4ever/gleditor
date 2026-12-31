/**
 * @file kernel.hpp
 * @brief Card L2's additions that the later cards may want, kept out of
 *        lower_cards.hpp (L0's, not edited again).
 */
#ifndef COMMON_XANADU_VLACE_KERNEL_HPP
#define COMMON_XANADU_VLACE_KERNEL_HPP

#include "common/xanadu/vlace/lower_cards.hpp"
#include "common/xanadu/vortex/lazy_value.hpp"

namespace xanadu::vlace::lower {

/// The two thunk states lowering names (vortex/lazy_value.hpp): a freshly
/// boxed cell holds the constant 0, which is a suspended thunk without a
/// write, and a finished thunk holds 2.
inline constexpr std::int64_t thunkSuspended = zigzag::vortex::lazySuspended;
inline constexpr std::int64_t thunkDone      = zigzag::vortex::lazyDone;

/// Emit `dst := src` into the current block as a *reference* copy: @p dst
/// afterwards names the same cell @p src names, and nothing about that cell is
/// read or written. This is the copy for a closure, a thunk or any other
/// operand that is a cell identity rather than a number; a value copy would
/// read the cell's content and hand back the content of a closure root instead
/// of the closure.
void emitCopyReference(LowerContext &ctx, Operand src, Operand dst);

/// Refuse, as NonLinearPattern, a variable bound twice across @p patterns (one
/// scope: the alternatives of a `case` are separate scopes, the parameters of
/// one lambda or function are one). Defined in lower_data.cpp.
[[nodiscard]] Lowered<void> checkLinear(std::span<const Pattern> patterns);

} // namespace xanadu::vlace::lower

#endif // COMMON_XANADU_VLACE_KERNEL_HPP
