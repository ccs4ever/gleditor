#ifndef COMMON_XANADU_VORTEX_PROGRAM_EXPORT_HPP
#define COMMON_XANADU_VORTEX_PROGRAM_EXPORT_HPP

#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <vector>

#include "common/xanadu/store.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"

namespace zigzag::vortex {

/// What walking a program finds. A wing slot is a reference cell (an
/// OpHandle) naming its operand, as are a descriptor record, a cursor's
/// program counter and every other reference holder, so a reference survives a
/// move to a store by being relocated to what it names, and no integer is
/// rewritten. Throws std::runtime_error, by name, for what no road can carry (a
/// computed value standing as a control target, a reference that names no
/// cell, an Int64 cell number export cannot relocate, the table's
/// exportRefusal rows).
struct ProgramWalk {
  /// Every instruction the walk reached, in cell order.
  std::vector<CellRef> instructions;
  /// The dimension cells the program names without a link on them: the
  /// constant dimension operands (the table's `dimensionOperands`) and the
  /// dimensions a reference names (a shape rule's). They join the exported
  /// axes.
  std::set<DimRef> dimensions;
};

/// Every reference cell (OpHandle) of the arena, in cell order: an operand
/// slot, a JumpIndirect's holder, a shape rule's dimension, a shared handle.
/// What each names is `arena.handleTarget(holder)`, which `walkProgram` has
/// checked is a cell; promote is vouched for all of them.
[[nodiscard]] std::vector<CellRef>
referenceHolders(const zigzag::ArenaManifold &arena);

/// Module ABI §7.5: a Cut's barrier is a depth the program read, never a
/// literal. It is accepted when every instruction among `instructions` that
/// writes it is a ChoiceDepth, or an Add or Sub of a ChoiceDepth output and an
/// integer constant (VQL's contract depth offset, Prolog's negation barrier).
/// A literal barrier, or one no instruction writes, would cut to a fixed depth
/// whatever scope the program runs in. Returns the first refusal, by name.
[[nodiscard]] std::optional<std::string>
cutBarrierRefusal(const VortexCore &core, const VortexVM &vm,
                  std::span<const CellRef> instructions);

[[nodiscard]] ProgramWalk walkProgram(const VortexCore &core,
                                      const VortexVM &vm,
                                      std::span<const CellRef> opcodes);

/// Persist an executable graph with explicit operand and cursor relocation.
[[nodiscard]] xanadu::MicroversionId
exportProgram(const VortexCore &core, const VortexVM &vm,
              std::span<const CellRef> opcodes, xanadu::Store &store,
              std::optional<xanadu::MicroversionId> parent = std::nullopt);

} // namespace zigzag::vortex

#endif // COMMON_XANADU_VORTEX_PROGRAM_EXPORT_HPP
