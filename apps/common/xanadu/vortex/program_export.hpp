#ifndef COMMON_XANADU_VORTEX_PROGRAM_EXPORT_HPP
#define COMMON_XANADU_VORTEX_PROGRAM_EXPORT_HPP

#include <map>
#include <optional>
#include <span>
#include <vector>

#include "common/xanadu/store.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"

namespace zigzag::vortex {

/// What a program's operand wings and reference cells name, found by walking
/// its instructions once and scanning the arena for reference cells. Both
/// persistence roads read this one map: a wing slot is an Int64 naming an arena
/// cell, a reference holder is an OpHandle naming an instruction, and neither
/// survives a move to a store unless it is rewritten by what it names. Throws
/// std::runtime_error, by name, for what no road can carry (a computed value
/// standing as a control target, an Int64 cell number export cannot relocate,
/// the table's exportRefusal rows).
struct ProgramRelocations {
  /// Every instruction the walk reached, in cell order.
  std::vector<CellRef> instructions;
  /// A slot that names a cell by number (a wing slot, a descriptor record,
  /// a dimension operand) and the cell it names.
  std::map<CellRef, CellRef> references;
  /// Every reference cell (OpHandle) of the arena and the cell it names: a
  /// JumpIndirect's holder, a shape rule's dimension, a shared handle.
  std::map<CellRef, CellRef> referenceHolders;
  /// The holders among `referenceHolders` that name a dimension.
  std::map<CellRef, DimRef> dimensionHolders;
  /// The slots among `references` that name a dimension.
  std::map<CellRef, DimRef> dimensionOperands;
};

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
