/**
 * @file module_verify.cpp
 * @brief The static verify checks of a module's code (vortex-module-abi.md
 *        §6.4, §9.1).
 */
#include "common/xanadu/vortex/module_verify.hpp"

#include <algorithm>
#include <unordered_set>
#include <vector>

#include "common/xanadu/vortex/opcode_table.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"

namespace zigzag::vortex::abi {

namespace {

/// The instruction an op's control-target operand names, read from the
/// opcode table as the VM reads it: the operand itself, or the instruction a
/// reference-cell operand names.
[[nodiscard]] std::optional<CellRef>
controlTarget(const VortexVM &vm, const OpcodeKind kind, const CellRef op) {
  const auto &row = opcodeInfo(kind);
  if (!row.controlTarget) return std::nullopt;
  std::vector<CellRef> inputs;
  try {
    inputs = vm.core().inputsOf(op);
  } catch (const std::exception &) {
    return std::nullopt;
  }
  if (row.controlTarget->operand >= inputs.size()) return std::nullopt;
  const CellRef operand = inputs[row.controlTarget->operand];
  const auto named      = row.controlTarget->viaReference
                              ? vm.core().referenceTarget(operand)
                              : std::optional<CellRef>{operand};
  if (!named || !vm.getOpcodeKind(*named)) return std::nullopt;
  return named;
}

/// An op that enters a callee checked as its own definition (§6.4).
[[nodiscard]] bool entersCallee(const OpcodeKind kind) {
  return kind == OpcodeKind::InvokeFrame || kind == OpcodeKind::ApplyClosure ||
         kind == OpcodeKind::RunCall || kind == OpcodeKind::RunResume;
}

[[nodiscard]] std::optional<std::string>
writeOutsideLocals(const VortexVM &vm, const OpcodeKind kind, const CellRef op,
                   const std::unordered_set<CellRef> &locals) {
  const auto &core = vm.core();
  const auto &row  = opcodeInfo(kind);
  if (kind == OpcodeKind::Linked)
    return "Linked reads its wings from the core, past the frame's "
           "redirection";
  std::vector<CellRef> inputs;
  std::vector<CellRef> outputs;
  try {
    inputs  = core.inputsOf(op);
    outputs = core.outputsOf(op);
  } catch (const std::exception &error) {
    return std::string{"its operand wing is malformed: "} + error.what();
  }
  for (const CellRef slot : inputs)
    if (core.hasPipeline(slot))
      return "an operand carries a parameter pipeline";
  for (const CellRef slot : outputs) {
    if (core.hasPipeline(slot))
      return "an operand carries a parameter pipeline";
    if (!locals.contains(slot)) return "an output-wing target is not a local";
  }
  if (row.sourceMutatingFrom && inputs.size() >= *row.sourceMutatingFrom) {
    if (!locals.contains(inputs.front()))
      return "the mutation subject is not a local";
    // A link writes both of its ends.
    if (kind == OpcodeKind::Link && inputs.size() >= 4 &&
        !locals.contains(inputs[3]))
      return "the Link target is not a local";
  }
  return std::nullopt;
}

} // namespace

std::optional<Fault> verifyFrameWrites(const VortexVM &vm,
                                       const std::span<const CellRef> cells,
                                       const FrameVerifyNames &names) {
  const auto &core   = vm.core();
  const auto &arena  = core.arena();
  const auto markDim = core.findDimension("d.vortex.frame");
  if (!markDim) return std::nullopt; // no frame descriptor was ever made
  for (const CellRef cell : cells) {
    if (!arena.contains(cell) ||
        arena.linked(cell, *markDim, DimVector::POS) != cell)
      continue;
    const auto frame = vm.frameDescriptor(cell);
    if (!frame || !frame->entry) continue; // reserved, or not a frame
    const std::unordered_set<CellRef> locals(frame->locals.begin(),
                                             frame->locals.end());
    std::vector<CellRef> work{*frame->entry};
    std::unordered_set<CellRef> seen;
    while (!work.empty()) {
      const CellRef op = work.back();
      work.pop_back();
      if (!seen.insert(op).second) continue;
      const auto kind = vm.getOpcodeKind(op);
      if (!kind) continue;
      if (const auto why = writeOutsideLocals(vm, *kind, op, locals)) {
        const auto ordinal = names.ordinalOf ? names.ordinalOf(op)
                                             : std::optional<std::uint32_t>{};
        const std::string exported =
            names.exportOf ? names.exportOf(cell) : std::string{};
        return malformed(
            RefusalReason::WritesPublishedCode,
            "frame " + std::to_string(cell) +
                (exported.empty() ? std::string{} : " of export " + exported) +
                " writes outside its locals: op " +
                (ordinal ? "#" + std::to_string(*ordinal) + " "
                         : std::string{}) +
                std::string{opcodeInfo(*kind).name} + ": " + *why);
      }
      for (const CellRef condition : core.preconditionsOf(op))
        work.push_back(condition);
      for (const CellRef condition : core.postconditionsOf(op))
        work.push_back(condition);
      if (const auto next = arena.linked(op, core.dims().spin, DimVector::POS))
        work.push_back(*next);
      if (entersCallee(*kind)) {
        // RunCall's fail target is the caller's, so it is followed; the
        // callee is not.
        if (const auto target = controlTarget(vm, *kind, op))
          work.push_back(*target);
        continue;
      }
      if (const auto target = controlTarget(vm, *kind, op))
        work.push_back(*target);
    }
  }
  return std::nullopt;
}

std::optional<Fault> verifyYieldPoint(const VortexVM &vm, const CellRef entry,
                                      const CellRef halt,
                                      const std::string &name) {
  const auto &core  = vm.core();
  const auto &arena = core.arena();
  std::vector<CellRef> work{entry};
  std::unordered_set<CellRef> seen;
  bool reached = false;
  while (!work.empty()) {
    const CellRef op = work.back();
    work.pop_back();
    if (!seen.insert(op).second) continue;
    if (op == halt) reached = true;
    const auto kind = vm.getOpcodeKind(op);
    if (!kind) continue;
    if (*kind == OpcodeKind::Return)
      return malformed(RefusalReason::MalformedDescriptor,
                       "generator " + name +
                           " reaches a Return from its entry: a wing-bound "
                           "entry has no caller to return to");
    if (const auto next = arena.linked(op, core.dims().spin, DimVector::POS))
      work.push_back(*next);
    // A Call is followed to its continuation, never into its callee.
    if (*kind == OpcodeKind::Call) continue;
    if (const auto target = controlTarget(vm, *kind, op))
      work.push_back(*target);
  }
  if (!reached)
    return malformed(RefusalReason::MalformedDescriptor,
                     "generator " + name +
                         " cannot reach its yield Halt from its entry");
  return std::nullopt;
}

} // namespace zigzag::vortex::abi
