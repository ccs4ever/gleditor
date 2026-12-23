/**
 * @file run_vm.hpp
 * @brief Card L1's additions for the cards that build on the run loop: the
 *        per-Compiler cycle limit, and the register copy that joins two arms
 *        of a branch.
 *
 * Kept out of lower_cards.hpp (L0's, not edited again) so a later card
 * includes this header only when it needs one of these.
 */
#ifndef COMMON_XANADU_VLACE_RUN_VM_HPP
#define COMMON_XANADU_VLACE_RUN_VM_HPP

#include <cstddef>
#include <optional>

#include "common/xanadu/vlace/lower_cards.hpp"
#include "common/xanadu/vlace/run_limits.hpp"

namespace xanadu::vlace::lower {

/// Limit the VM cycles every later runBlock of @p compiler may spend; nullopt
/// restores the default. Past the limit the run fails as BudgetExhausted.
/// Chainable.
Compiler *setCycleLimit(Compiler &compiler, std::optional<std::size_t> cycles);

/// The rows every later runBlock of @p compiler runs under: the cycles it may
/// spend and the frames it may nest. Without a call a run uses the defaults of
/// `VlaceLimits`. Chainable.
Compiler *setRunLimits(Compiler &compiler, const VlaceLimits &limits);

} // namespace xanadu::vlace::lower

#endif // COMMON_XANADU_VLACE_RUN_VM_HPP
