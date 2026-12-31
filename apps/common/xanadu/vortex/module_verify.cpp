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
         isTailCall(kind) || kind == OpcodeKind::RunCall ||
         kind == OpcodeKind::RunResume;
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
  // The op a control operand names goes on along the program's own spin.
  const auto target = controlTarget(vm, kind, op);
  for (const CellRef slot : inputs)
    if (target != slot && core.hasPipeline(slot))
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

namespace {

/// Calls @p visit(descriptorCell, frame) for each frame descriptor among
/// @p cells that is finished, until one answers a Fault.
template <class Visit>
[[nodiscard]] std::optional<Fault>
forEachFrame(const VortexVM &vm, const std::span<const CellRef> cells,
             Visit &&visit) {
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
    if (auto fault = visit(cell, *frame)) return fault;
  }
  return std::nullopt;
}

/// Calls @p visit(op, kind) for each op of one frame's body, until one answers
/// a Fault. The body is what is reached from @p entry by spin and
/// control-target edges (Call and Choice targets included) with the pre- and
/// postconditions; InvokeFrame, ApplyClosure, the tail rows, RunCall and
/// RunResume are not followed into, their callees being checked as their own
/// descriptors.
template <class Visit>
[[nodiscard]] std::optional<Fault>
forEachBodyOp(const VortexVM &vm, const CellRef entry, Visit &&visit) {
  const auto &core  = vm.core();
  const auto &arena = core.arena();
  std::vector<CellRef> work{entry};
  std::unordered_set<CellRef> seen;
  while (!work.empty()) {
    const CellRef op = work.back();
    work.pop_back();
    if (!seen.insert(op).second) continue;
    const auto kind = vm.getOpcodeKind(op);
    if (!kind) continue;
    if (auto fault = visit(op, *kind)) return fault;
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
  return std::nullopt;
}

} // namespace

std::optional<Fault> verifyFrameWrites(const VortexVM &vm,
                                       const std::span<const CellRef> cells,
                                       const FrameVerifyNames &names) {
  return forEachFrame(
      vm, cells,
      [&](const CellRef cell,
          const FrameDescriptor &frame) -> std::optional<Fault> {
        const std::unordered_set<CellRef> locals(frame.locals.begin(),
                                                 frame.locals.end());
        return forEachBodyOp(
            vm, *frame.entry,
            [&](const CellRef op,
                const OpcodeKind kind) -> std::optional<Fault> {
              const auto why = writeOutsideLocals(vm, kind, op, locals);
              if (!why) return std::nullopt;
              const auto ordinal = names.ordinalOf
                                       ? names.ordinalOf(op)
                                       : std::optional<std::uint32_t>{};
              const std::string exported =
                  names.exportOf ? names.exportOf(cell) : std::string{};
              return malformed(
                  RefusalReason::WritesPublishedCode,
                  "frame " + std::to_string(cell) +
                      (exported.empty() ? std::string{}
                                        : " of export " + exported) +
                      " writes outside its locals: op " +
                      (ordinal ? "#" + std::to_string(*ordinal) + " "
                               : std::string{}) +
                      std::string{opcodeInfo(kind).name} + ": " + *why);
            });
      });
}

std::optional<Fault> verifyTailCalls(const VortexVM &vm,
                                     const std::span<const CellRef> ops,
                                     const std::span<const CellRef> cells,
                                     const FrameVerifyNames &names) {
  // Only the module's enumerated ops are asked: a data cell that holds 111 or
  // 112 decodes as a tail row, and an enumeration is what says a cell is code.
  std::vector<std::pair<CellRef, OpcodeKind>> tails;
  for (const CellRef op : ops)
    if (const auto kind = vm.getOpcodeKind(op); kind && isTailCall(*kind))
      tails.emplace_back(op, *kind);
  if (tails.empty()) return std::nullopt;

  const auto &core = vm.core();
  const auto name  = [&](const CellRef op, const OpcodeKind kind) {
    const auto ordinal =
        names.ordinalOf ? names.ordinalOf(op) : std::optional<std::uint32_t>{};
    return std::string{"op "} +
           (ordinal ? "#" + std::to_string(*ordinal) + " " : std::string{}) +
           std::string{opcodeInfo(kind).name};
  };
  for (const auto &[op, kind] : tails)
    if (core.arena().linked(op, core.dims().spin, DimVector::POS))
      return malformed(RefusalReason::MalformedDescriptor,
                       name(op, kind) +
                           " has a +d.spin successor: a tail call ends its "
                           "frame, as ReturnFrame does");

  std::unordered_set<CellRef> inBody;
  if (auto fault = forEachFrame(
          vm, cells,
          [&](const CellRef,
              const FrameDescriptor &frame) -> std::optional<Fault> {
            return forEachBodyOp(vm, *frame.entry,
                                 [&](const CellRef op, const OpcodeKind kind)
                                     -> std::optional<Fault> {
                                   if (isTailCall(kind)) inBody.insert(op);
                                   return std::nullopt;
                                 });
          }))
    return fault;
  for (const auto &[op, kind] : tails)
    if (!inBody.contains(op))
      return malformed(RefusalReason::MalformedDescriptor,
                       name(op, kind) +
                           " is outside every frame body: a tail call "
                           "replaces the active frame, so it needs one");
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
