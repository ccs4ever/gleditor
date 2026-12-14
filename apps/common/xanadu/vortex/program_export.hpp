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

/// What a program's operand wings and reference cells name, found by walking
/// its instructions once and scanning the arena for reference cells. Both
/// persistence roads read this one map: a wing slot is a reference cell (an
/// OpHandle) naming its operand, as are a descriptor record, a cursor's
/// program counter and every other reference holder, so a reference survives a
/// move to a store by being relocated to what it names, and no integer is
/// rewritten. Throws std::runtime_error, by name, for what no road can carry (a
/// computed value standing as a control target, an Int64 cell number export
/// cannot relocate, the table's exportRefusal rows).
struct ProgramRelocations {
  /// Every instruction the walk reached, in cell order.
  std::vector<CellRef> instructions;
  /// Every reference cell (OpHandle) of the arena and the cell it names: an
  /// operand slot, a JumpIndirect's holder, a shape rule's dimension, a shared
  /// handle. Promote is vouched for all of them.
  std::map<CellRef, CellRef> referenceHolders;
  /// The holders among `referenceHolders` that name a dimension.
  std::map<CellRef, DimRef> dimensionHolders;
  /// The dimension cells constant dimension operands are (the table's
  /// `dimensionOperands`), which join the exported axes.
  std::set<DimRef> dimensionOperands;
};

/// Module ABI §7.5: a Cut's barrier is a depth the program read, never a
/// literal. It is accepted when every instruction among `instructions` that
/// writes it is a ChoiceDepth, or an Add or Sub of a ChoiceDepth output and an
/// integer constant (VQL's contract depth offset, Prolog's negation barrier).
/// A literal barrier, or one no instruction writes, would cut to a fixed depth
/// whatever scope the program runs in. Returns the first refusal, by name.
[[nodiscard]] std::optional<std::string>
cutBarrierRefusal(const VortexCore &core, const VortexVM &vm,
                  std::span<const CellRef> instructions);

[[nodiscard]] ProgramRelocations
collectProgramRelocations(const VortexCore &core, const VortexVM &vm,
                          std::span<const CellRef> opcodes);

/// Persist an executable graph with explicit operand and cursor relocation.
[[nodiscard]] xanadu::MicroversionId
exportProgram(const VortexCore &core, const VortexVM &vm,
              std::span<const CellRef> opcodes, xanadu::Store &store,
              std::optional<xanadu::MicroversionId> parent = std::nullopt);

} // namespace zigzag::vortex

#endif // COMMON_XANADU_VORTEX_PROGRAM_EXPORT_HPP
