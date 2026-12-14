// ShapeProject (opcode 103): project of a shape handle read at run time. The
// edge selection is read from the handle's cells (vql/shape_project.cpp) and
// handed to the same copy ProjectTopology makes (projectStream), so the two
// differ only in where the selection comes from. It is C++ for the reason
// ShapeHolds is: it is the body of a query step over the arena's links and
// work budget, and it shares copyTopology.
#include "common/xanadu/vortex/path_cells.hpp"
#include "common/xanadu/vortex/shape_project.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"

namespace zigzag::vortex {

ExecutionResult
VortexVM::executeShapeProject(const CellRef opcode,
                              const std::vector<CellRef> &inputs,
                              const std::vector<CellRef> &slots) {
  const auto fail = [opcode](std::string message) {
    return ExecutionResult{.success       = false,
                           .failingClause = opcode,
                           .errorMessage  = std::move(message)};
  };
  try {
    const auto operands =
        readShapeOperands(OpcodeKind::ShapeProject, opcode, inputs, slots);
    if (!operands) return fail(operands.error());
    const auto shapeDims = zigzag::vortex::findShapeDimensions(core_);
    const auto pathDims  = zigzag::vortex::findPathDimensions(core_);
    if (!shapeDims || !pathDims)
      return fail("VQL a shape handle was projected but no shape was ever "
                  "made here");

    // One cycle per rule read, so the run's cycle budget bounds the fold as it
    // bounds every other opcode; the copy is charged one per cell by the same
    // charge (projectStream).
    bool spent        = false;
    const auto charge = [&] {
      if (chargeCycle()) return true;
      spent = true;
      return false;
    };
    const zigzag::vortex::ShapeLimits limits{.maxRules = operands->maxRules,
                                             .maxDepth = operands->maxDepth,
                                             .maxPathSteps =
                                                 operands->maxSteps};
    const auto selection = zigzag::vortex::planShapeProject(
        core_, *shapeDims, *pathDims, operands->handle, limits, charge);
    if (spent)
      return ExecutionResult::budgetFailure(std::string{maxCyclesMessage},
                                            BudgetDimension::Cycles);
    if (!selection) return fail(selection.error());
    return projectStream(inputs.front(), *selection, slots.front(),
                         "ShapeProject");
  } catch (const std::exception &error) {
    return fail(error.what()).causedBy(error);
  }
}

} // namespace zigzag::vortex
