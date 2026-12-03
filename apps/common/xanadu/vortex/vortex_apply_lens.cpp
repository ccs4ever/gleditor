// ApplyLens (opcode 104): apply a held lens to a subject at run time. The
// lens is a held closure (its get callback) that carries a lens record, and the
// record reaches the put callback; see held_closure.hpp. This file resolves
// which callback runs and checks the witnesses; running it is
// applyClosureValue, the code ApplyClosure runs, so the callback's cycles,
// arity and capture rules are the same as the closure applied by hand.
#include "common/xanadu/vortex/held_closure.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"

#include <array>
#include <format>

namespace zigzag::vortex {

ExecutionResult
VortexVM::executeApplyLens(const CellRef opcode, const CellRef cursor,
                           const std::vector<CellRef> &inputs,
                           const std::vector<CellRef> &outputs,
                           const std::optional<CellRef> continuation) {
  const auto fail = [opcode](std::string message) {
    return ExecutionResult{.success       = false,
                           .failingClause = opcode,
                           .errorMessage  = std::move(message)};
  };
  const auto exhausted = [] {
    return ExecutionResult{.success      = false,
                           .errorMessage = std::string{maxCyclesMessage}};
  };
  // Every refusal below is a read, made before the callback is applied, so a
  // refusal leaves nothing behind: nothing is minted or written until
  // applyClosureValue, whose own savepoint covers the rest.
  if (!acceptsOperands(OpcodeKind::ApplyLens, inputs.size(), outputs.size()) ||
      inputs.size() > applyLensPutInputs)
    return fail("ApplyLens requires a lens, a subject, optionally a "
                "replacement, and one output");
  const bool write = inputs.size() == applyLensPutInputs;
  for (const CellRef slot : inputs)
    if (iteratorSlots_.contains(slot) || isGroupsPort(slot))
      return fail("ApplyLens operands cannot be iterator or Groups registers");

  const auto lensCells = resultCells(inputs.front());
  if (lensCells.size() != 1)
    return fail(std::format("ApplyLens requires exactly one lens; the first "
                            "operand holds {}",
                            lensCells.size()));
  auto &arena       = core_.arena();
  const CellRef get = lensCells.front();
  if (!arena.contains(get))
    return fail("ApplyLens lens does not resolve to a cell");
  if (const auto stale = heldClosureStaleReason(core_, get))
    return fail("ApplyLens: " + *stale);
  // One cycle per link read to find the callback, so the run's budget bounds
  // the lookup as it bounds every other opcode.
  if (!chargeCycle()) return exhausted();
  const auto lens = lensOf(core_, get);
  if (!lens)
    return fail(std::format(
        "ApplyLens: cell {} is not a lens: it carries no lens record (a "
        "closure that is not a lens is applied with ApplyClosure)",
        get));

  CellRef callback = get;
  if (write) {
    if (!chargeCycle()) return exhausted();
    if (!lens->put)
      return fail(std::format("ApplyLens: lens {} has no put: callback, so it "
                              "cannot be written through",
                              get));
    if (const auto stale = heldClosureStaleReason(core_, *lens->put))
      return fail("ApplyLens: " + *stale);
    callback = *lens->put;
  }
  // get reads the subject as its context; put takes the source cell and the
  // replacement as its two actuals, with the source as context too, as the
  // static lowering compiles it.
  const std::array<CellRef, 2> putActuals{inputs[1], write ? inputs[2] : 0};
  return applyClosureValue(
      {.who    = "ApplyLens",
       .handle = callback,
       .mode = write ? ClosureCallMode::Explicit : ClosureCallMode::Contextual,
       .context   = inputs[1],
       .arguments = write ? std::span<const CellRef>{putActuals}
                          : std::span<const CellRef>{},
       .nameSlots = nullptr},
      outputs, opcode, cursor, continuation);
}

} // namespace zigzag::vortex
