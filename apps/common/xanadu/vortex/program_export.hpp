#ifndef COMMON_XANADU_VORTEX_PROGRAM_EXPORT_HPP
#define COMMON_XANADU_VORTEX_PROGRAM_EXPORT_HPP

#include <map>
#include <optional>
#include <set>
#include <span>
#include <vector>

#include "common/xanadu/store.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"

namespace zigzag::vortex {

/// What a program's operand wings and reference cells name, found by walking
/// its instructions once and scanning the arena for reference cells. Both
/// persistence roads read this one map: a wing slot is a reference cell (an
/// OpHandle) naming its operand, as is every other reference holder, and an
/// Int64 that names a cell (a descriptor record, a dimension or term operand)
/// survives a move to a store only if it is rewritten by what it names. Throws
/// std::runtime_error, by name, for what no road can carry (a computed value
/// standing as a control target, an Int64 cell number export cannot relocate,
/// the table's exportRefusal rows).
struct ProgramRelocations {
  /// Every instruction the walk reached, in cell order.
  std::vector<CellRef> instructions;
  /// An Int64 cell that names a cell by number (a descriptor record, a
  /// dimension operand, a term operand) and the cell it names. A wing slot is
  /// not here: it is a reference cell, and is in `referenceHolders`.
  std::map<CellRef, CellRef> references;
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
