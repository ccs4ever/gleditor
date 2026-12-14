/**
 * @file fault_kind.hpp
 * @brief The one list of fault kinds, shared by the VM and the module ABI.
 *
 * Its own header because the module ABI's consumer surface names
 * Fault::kind and cannot include vortex_core.hpp, which pulls in the arena
 * (vortex-module-abi.md §7.1, §7.7, PR-13). vortex_core.hpp includes it, so
 * existing users see the same names.
 */
#pragma once

#include <cstdint>

namespace zigzag::vortex {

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

/// What kind of refusal stopped a run or a module operation, for consumers
/// that must react to the kind rather than to the words of a message. The VM
/// raises only the first two; every other kind is raised by the module layer
/// (vortex-module-abi.md §7.7 lists what raises each).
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
};

} // namespace zigzag::vortex
