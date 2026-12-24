/**
 * @file fault_kind.hpp
 * @brief The one list of fault kinds and contract-violation kinds, apart from
 *        the engine header, so the module ABI's consumer header can name them
 *        without pulling in the arena (design/vortex-module-abi.md §7.1, §7.7).
 */
#ifndef COMMON_XANADU_VORTEX_FAULT_KIND_HPP
#define COMMON_XANADU_VORTEX_FAULT_KIND_HPP

#include <cstdint>

#include "common/xanadu/zigzag/budget_exhausted.hpp"

namespace zigzag::vortex {

/// Re-exported so a consumer that names fault kinds has the dimension of a
/// Budget fault from the same header.
using zigzag::BudgetDimension;

enum class ContractViolationKind : std::uint8_t {
  None,
  Precondition,
  Postcondition,
  /// P15 (design/vagent-metaprogramming.md §6.5/M10): the write funnel
  /// refused a program-value write aimed at an opcodeMap_-registered
  /// cell's clone master — kind immutability, which no trail could
  /// undo because the map is not arena state.
  KindImmutability,
};

/// What kind of refusal stopped a run, for consumers that must react to the
/// kind rather than to the words in errorMessage. The VM's own sites raise
/// only Budget and Contract (and Reentrancy from runHostRoutine); the rest
/// are raised by the module layer (module ABI §7.7, which says what raises
/// each). Cancellation is not a kind: ExecutionResult::stopped says it.
enum class FaultKind : std::uint8_t {
  /// A cycle, work, byte, depth or count budget ran out.
  Budget,
  /// A contract refused: ExecutionResult::contractViolation says which.
  Contract,
  Internal,
  OutOfMemory,
  InvalidHandle,
  Stale,
  NotInnermost,
  InvalidState,
  OpenScope,
  /// An entry made while the VM is executing a step (§7.9).
  Reentrancy,
  NoSolution,
  Refused,
  Malformed,
  PublishedWrite,
  Unsupported,
  MissingModule,
  MissingSymbol,
  MissingService,
  Unresolved,
  DuplicateExport,
  DependencyCycle,
  IdentityMismatch,
  DependentsLive,
  NonPortable,
  InitializationFailed,
  /// A lazy value demanded itself while it was being evaluated (ext.lazy).
  Loop,
  /// The body of a lazy value failed where a failure has no meaning: a Force
  /// in Trap mode (ext.lazy).
  LazyFailed,
};

} // namespace zigzag::vortex

#endif // COMMON_XANADU_VORTEX_FAULT_KIND_HPP
