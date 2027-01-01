#include "common/xanadu/vortex/program_export.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

#include "common/xanadu/user_permascroll.hpp"
#include "common/xanadu/vortex/closure_witness.hpp"
#include "common/xanadu/vortex/path_cells.hpp"
#include "common/xanadu/vortex/shape_cells.hpp"
#include "common/xanadu/vortex/view_cells.hpp"
#include "common/xanadu/zigzag/dimension_registry.hpp"
#include "common/xanadu/zigzag/query_scalar.hpp"

namespace zigzag::vortex {
namespace {

std::optional<std::string> boundedArenaText(const ArenaManifold &arena,
                                            const CellRef cell,
                                            const std::size_t limit) {
  const auto spans = arena.contentOf(cell);
  if (spans.size() > limit) return std::nullopt;
  std::size_t bytes = 0;
  for (const auto &span : spans) {
    if (span.length > limit - std::min(bytes, limit)) return std::nullopt;
    bytes += static_cast<std::size_t>(span.length);
  }
  const auto text = arena.textOf(cell);
  if (text.size() != bytes) return std::nullopt;
  return text;
}

/// Refuses, by name, a shape, path or view anywhere in the arena whose boxes
/// cannot be trusted. Export writes the whole arena, so one stale handle blocks
/// it.
void refuseUntrustedShapes(const VortexCore &core) {
  const auto &arena = core.arena();
  const auto shape  = zigzag::vortex::findShapeDimensions(core);
  const auto path   = zigzag::vortex::findPathDimensions(core);
  const auto view   = zigzag::vortex::findViewDimensions(core);
  for (const auto &cell : arena.cells()) {
    const auto handle = cell.birthOp;
    const auto where  = " (cell " + std::to_string(handle) + ")";
    if (shape && zigzag::vortex::carriesShapeMarker(arena, handle)) {
      if (const auto stale =
              zigzag::vortex::staleShapeReason(arena, *shape, handle))
        throw std::runtime_error("export refuses a stale shape" + where + ": " +
                                 *stale);
      const auto late = zigzag::vortex::hasLateRule(arena, *shape, handle);
      if (!late) throw std::runtime_error(late.error());
      if (*late)
        throw std::runtime_error(
            "export refuses a late shape" + where +
            ": its rule target is read where it is consumed, not stored");
    }
    if (path && zigzag::vortex::isPathCell(arena, *path, handle))
      if (const auto stale =
              zigzag::vortex::stalePathReason(arena, *path, handle))
        throw std::runtime_error("export refuses a stale path" + where + ": " +
                                 *stale);
    if (view && arena.linked(handle, view->marker, DimVector::POS)) {
      const auto ends = zigzag::vortex::viewEndsOf(arena, *view, handle);
      if (!ends ||
          !zigzag::vortex::viewHandleIsFresh(arena, *view, handle, *ends))
        throw std::runtime_error("export refuses a stale view" + where +
                                 ": the cell it is over or its shape is gone");
    }
  }
}

void addFrameReferences(const VortexVM &vm, const CellRef descriptor,
                        std::vector<CellRef> &instructions) {
  const auto parsed = vm.frameDescriptor(descriptor);
  if (!parsed) throw std::runtime_error(parsed.error().message);
  if (parsed->entry) instructions.push_back(*parsed->entry);
}

void collectClosureReferences(const VortexCore &core, const VortexVM &vm,
                              const CellRef root,
                              std::vector<CellRef> &instructions) {
  const auto dimension = core.dims().runtimeObjectClaim;
  if (!dimension)
    throw std::runtime_error("Vortex runtime-object dimension is unavailable");
  const auto metadataBytes = vm.closureLimits().maxMetadataBytes;
  const auto claim         = zigzag::classifyRuntimeObjectRoot(
      core.arena(), root, *dimension,
      {.maxRootRelations = 64,
               .maxMappingWork   = metadataBytes > SIZE_MAX / 4
                                       ? SIZE_MAX
                                       : std::max<std::size_t>(4096, metadataBytes * 4)});
  if (claim == zigzag::RuntimeObjectClaimResult::FuelExhausted)
    throw std::runtime_error("Vortex evaluation work budget exhausted");
  if (claim != zigzag::RuntimeObjectClaimResult::Claimed)
    throw std::runtime_error("export found a malformed claimed runtime object");
  const auto tagCell = core.arena().linked(root, *dimension, DimVector::POS);
  const auto tag     = tagCell
                           ? boundedArenaText(core.arena(), *tagCell, metadataBytes)
                           : std::nullopt;
  if (!tag)
    throw std::runtime_error("export found an unreadable runtime-object tag");
  if (*tag == zigzag::closureDescriptorKind) {
    const auto parsed = vm.closureDescriptor(root);
    if (!parsed) throw std::runtime_error(parsed.error().message);
    if (parsed->frameDescriptor)
      addFrameReferences(vm, *parsed->frameDescriptor, instructions);
    return;
  }
  if (*tag == "VORTEX_CLOSURE_VALUE/1") {
    const auto parsed = vm.closureValue(root);
    if (!parsed) throw std::runtime_error(parsed.error().message);
    const auto descriptor = vm.closureDescriptor(*parsed->descriptor);
    if (!descriptor) throw std::runtime_error(descriptor.error().message);
    if (descriptor->frameDescriptor)
      addFrameReferences(vm, *descriptor->frameDescriptor, instructions);
    return;
  }
  if (*tag == "VORTEX_BINDINGS/1") {
    const auto parsed = vm.bindingsDescriptor(root);
    if (!parsed) throw std::runtime_error(parsed.error().message);
    return;
  }
  throw std::runtime_error(
      "export found an unknown claimed runtime-object tag");
}

/// The instruction a run enters through @p head: the +d.entry chain from the
/// head to the first instruction. RunCall takes the head itself, so a cell
/// that is not one (a front end's symbol, say) has no entry here, as it has
/// none in the VM. Bounded like the VM's walk.
std::optional<CellRef> calleeEntry(const VortexCore &core, const VortexVM &vm,
                                   const CellRef head, const DimRef entry) {
  const auto &arena = core.arena();
  if (!arena.contains(head)) return std::nullopt;
  constexpr std::size_t maxEntryHops = 16;
  auto current                       = head;
  for (std::size_t hops = 0; hops < maxEntryHops; ++hops) {
    arena.consumeWork();
    if (current != head && vm.getOpcodeKind(current)) return current;
    const auto next = arena.linked(current, entry, DimVector::POS);
    if (!next || !arena.contains(*next)) return std::nullopt;
    current = *next;
  }
  return std::nullopt;
}

} // namespace

std::optional<std::string>
cutBarrierRefusal(const VortexCore &core, const VortexVM &vm,
                  const std::span<const CellRef> instructions) {
  // Each written cell and the instructions that write it.
  std::multimap<CellRef, CellRef> writers;
  for (const auto opcode : instructions)
    for (const auto output : core.outputsOf(opcode))
      writers.emplace(output, opcode);
  const auto kindOf = [&vm](const auto &entry) {
    return vm.getOpcodeKind(entry.second);
  };
  const auto isDepth = [&](const CellRef cell) {
    const auto [first, last] = writers.equal_range(cell);
    return first != last && std::all_of(first, last, [&](const auto &entry) {
             return kindOf(entry) == OpcodeKind::ChoiceDepth;
           });
  };
  const auto isConstant = [&](const CellRef cell) {
    return !writers.contains(cell) && core.arena().asInt64(cell).has_value();
  };
  // Add commutes, so either operand may be the depth; Sub only subtracts.
  const auto isOffset = [&](const CellRef opcode, const OpcodeKind kind) {
    const auto inputs = core.inputsOf(opcode);
    if (inputs.size() != 2) return false;
    if (isDepth(inputs[0]) && isConstant(inputs[1])) return true;
    return kind == OpcodeKind::Add && isConstant(inputs[0]) &&
           isDepth(inputs[1]);
  };
  for (const auto opcode : instructions) {
    if (vm.getOpcodeKind(opcode) != OpcodeKind::Cut) continue;
    const auto name   = "Cut " + std::to_string(opcode);
    const auto inputs = core.inputsOf(opcode);
    if (inputs.size() != 1) return name + " needs exactly one barrier";
    const auto [first, last] = writers.equal_range(inputs.front());
    if (first == last)
      return name + ": its barrier is a literal or a cell no instruction " +
             "writes, so it would cut to a fixed depth; read the depth with " +
             "ChoiceDepth";
    for (auto entry = first; entry != last; ++entry) {
      const auto kind = kindOf(*entry);
      if (kind == OpcodeKind::ChoiceDepth) continue;
      if ((kind == OpcodeKind::Add || kind == OpcodeKind::Sub) &&
          isOffset(entry->second, *kind))
        continue;
      return name + ": its barrier is written by " +
             (kind ? std::string{opcodeInfo(*kind).identifier}
                   : std::string{"a cell that is not an instruction"}) +
             ", not by ChoiceDepth or a constant offset of one";
    }
  }
  return std::nullopt;
}

std::vector<CellRef> referenceHolders(const ArenaManifold &arena) {
  std::vector<CellRef> holders;
  for (const auto &cell : arena.cells())
    if (static_cast<xanadu::ValueKind>(cell.valueKind) ==
        xanadu::ValueKind::OpHandle)
      holders.push_back(cell.birthOp);
  return holders;
}

ProgramWalk walkProgram(const VortexCore &core, const VortexVM &vm,
                        std::span<const CellRef> opcodes) {
  using zigzag::CellRef;
  using zigzag::DimRef;
  using zigzag::DimVector;
  using zigzag::vortex::OpcodeKind;
  const auto &arena = core.arena();
  // Validate before appending operations.
  // The dimension cells the program names, so they join the exported axes.
  std::set<DimRef> dimensions;
  std::vector<CellRef> instructions(opcodes.begin(), opcodes.end());
  // A closure is ordinary cells of this arena, so export writes it with the
  // rest: its body is walked and relocated below like any closure's. A root
  // whose witness no longer holds is another cell wearing a closure's number,
  // so it is refused by name and nothing is written. A loaded arena's cells are
  // base cells, fresh by definition (ArenaManifold::freshness).
  for (const auto &cell : arena.cells()) {
    if (const auto claimDimension = core.dims().runtimeObjectClaim;
        claimDimension &&
        arena.linked(cell.birthOp, *claimDimension, DimVector::POS)) {
      if (const auto stale = closureStaleReason(core, cell.birthOp))
        throw std::runtime_error("export refuses a stale closure: " + *stale);
      collectClosureReferences(core, vm, cell.birthOp, instructions);
    }
  }
  std::set<CellRef> visitedInstructions;
  std::vector<std::pair<CellRef, std::string_view>> numberOperands;
  std::vector<std::pair<CellRef, std::string_view>> handleOperands;
  std::optional<std::string_view> pendingRefusal;
  struct DimensionCandidate {
    CellRef operand;
    std::string_view opcode;
  };
  std::vector<DimensionCandidate> dimensionCandidates;
  for (std::size_t index = 0; index < instructions.size(); ++index) {
    const auto opcode = instructions[index];
    arena.consumeWork();
    if (!visitedInstructions.insert(opcode).second) continue;
    const auto kind = vm.getOpcodeKind(opcode);
    if (!kind) throw std::runtime_error("cannot export an unknown opcode");
    // Frame entries may be disconnected from the submitted main chain. Only
    // declared code edges extend the walk; ordinary input values are data.
    if (const auto next =
            arena.linked(opcode, core.dims().spin, DimVector::POS))
      instructions.push_back(*next);
    for (const auto condition : core.preconditionsOf(opcode))
      instructions.push_back(condition);
    for (const auto condition : core.postconditionsOf(opcode))
      instructions.push_back(condition);
    // A control target is an opcode cell in the operand wing, so the wing
    // relocation below rewrites it and the walk only has to follow it. A
    // JumpIndirect's operand is a reference cell instead: the walk follows
    // the instruction it names and records the cell, whose reference is
    // rewritten with the rest. Anything that is neither is a number, which
    // nothing says is a reference, so it is refused rather than guessed at.
    if (const auto target = controlTargetOf(*kind)) {
      const auto inputs = core.inputsOf(opcode);
      const auto &row   = opcodeInfo(*kind);
      if (!acceptsOperands(*kind, inputs.size(), core.outputsOf(opcode).size()))
        throw std::runtime_error("invalid " + std::string{row.identifier} +
                                 " operand layout");
      const CellRef operand = inputs[target->operand];
      if (target->viaReference) {
        const auto named = arena.handleTarget(operand);
        if (!named)
          throw std::runtime_error("cannot export " +
                                   std::string{row.identifier} +
                                   ": its operand is not a reference cell");
        if (!vm.getOpcodeKind(*named))
          throw std::runtime_error(
              "cannot export " + std::string{row.identifier} +
              ": its reference names a cell that is not an instruction");
        instructions.push_back(*named);
      } else {
        if (!vm.getOpcodeKind(operand))
          throw std::runtime_error(
              "cannot export " + std::string{row.identifier} +
              ": its control target is a computed value, not an opcode cell");
        instructions.push_back(operand);
      }
    }
    // A run's head is a cell the operand wing already relocates; the walk
    // also has to enter the callee's body, which nothing else names, so its
    // instructions are validated and their own operands relocated. Only a head
    // fixed at mint can be followed: one chosen at run time is a number a
    // Code value carried, which nothing says is a reference to this graph.
    if (*kind == OpcodeKind::RunCall) {
      const auto inputs = core.inputsOf(opcode);
      const auto &row   = opcodeInfo(*kind);
      if (!acceptsOperands(*kind, inputs.size(), core.outputsOf(opcode).size()))
        throw std::runtime_error("invalid " + std::string{row.identifier} +
                                 " operand layout");
      // The entry dimension is a cell of the operand wing, so a constant one
      // is read as the cell it is; one an instruction computes has no cell
      // before the run, so the callee cannot be followed.
      const auto entryDimension = inputs[row.dimensionOperands.front()];
      std::optional<CellRef> callee;
      if (arena.contains(entryDimension))
        callee = calleeEntry(core, vm, inputs[*row.headOperand],
                             static_cast<DimRef>(entryDimension));
      if (!callee)
        throw std::runtime_error(
            "cannot export " + std::string{row.identifier} +
            ": its head is chosen at run time, not a head fixed at mint");
      instructions.push_back(*callee);
    }
    // A shape or path opcode's handle is a cell in the operand wing, which the
    // wing relocation below rewrites, so the handle travels like any operand.
    // What cannot is a handle found by a number, which names a cell only in
    // this session; that is checked once every output is known. A shape the
    // program makes when it runs is made again wherever it runs.
    if (const auto at = handleOperandOf(*kind)) {
      // An op with no such operand is a malformed program the VM refuses when
      // it runs; there is no handle here to relocate or to find computed.
      const auto inputs = core.inputsOf(opcode);
      if (*at < inputs.size())
        handleOperands.emplace_back(inputs[*at], opcodeInfo(*kind).identifier);
    }
    // The table's exportRefusal rows: the opcodes whose operands are still not
    // exportable. Raised after the walk, so what a lifted row would also need
    // (above) is refused by its own name first.
    if (const auto &row = opcodeInfo(*kind);
        !row.exportable() && !pendingRefusal)
      pendingRefusal = row.exportRefusal;
    for (const auto side : {DimVector::POS, DimVector::NEG}) {
      std::set<CellRef> seen;
      std::optional<CellRef> last;
      for (const CellRef slot : core.wingSlots(opcode, side)) {
        if (!seen.insert(slot).second)
          throw std::runtime_error("cyclic opcode parameter wing");
        last = slot;
        // A slot is a reference cell, so the generalised rule below relocates
        // it by what it names; here it is only checked and its operand's
        // pipeline followed.
        const auto referent = slotTarget(arena, slot);
        if (!referent)
          throw std::runtime_error("opcode parameter slot " +
                                   std::to_string(slot) +
                                   " is not a reference cell");
        if (!arena.contains(*referent))
          throw std::runtime_error(
              "opcode parameter slot has no relocatable target");
        if (const auto pipeline = core.getPipelineHead(*referent))
          instructions.push_back(*pipeline);
      }
      // The rank view stops quietly at a ring or a self-link; export must
      // not, so a wing whose last slot still has a successor is cyclic.
      if (last && arena.linked(*last, core.dims().step, DimVector::POS))
        throw std::runtime_error("cyclic opcode parameter wing");
    }
    if (*kind == OpcodeKind::InvokeFrame || *kind == OpcodeKind::ReturnFrame ||
        *kind == OpcodeKind::TailInvokeFrame ||
        *kind == OpcodeKind::PushGuard) {
      const auto inputs = core.inputsOf(opcode);
      if (inputs.empty())
        throw std::runtime_error(
            "frame or guard opcode has no descriptor operand");
      addFrameReferences(vm, inputs.front(), instructions);
    }
    {
      const auto &row    = opcodeInfo(*kind);
      const auto inputs  = core.inputsOf(opcode);
      const auto outputs = core.outputsOf(opcode).size();
      for (const auto slot : row.dimensionOperands) {
        // The accepted form says whether this position is a dimension in
        // this instruction. Linked's legacy 5-input form has a follow at 3
        // and an ignored tail at 4, not a filter dimension.
        if (!operandNamesDimension(*kind, inputs.size(), outputs, slot))
          continue;
        if (inputs.size() <= slot) {
          if (slot >= row.in.fixed) continue;
          throw std::runtime_error(
              "structural opcode has no dimension operand");
        }
        // Whether the operand is constant or computed is known only once every
        // output of the program is (the opcode table's `dimensionOperands`),
        // so the check waits for the end of the walk.
        dimensionCandidates.push_back({inputs[slot], row.identifier});
      }
      // The groups of a variadic tail each carry one dimension (a
      // ProjectTopology edge), so the accepted form names the place and the
      // count is the instruction's own.
      for (std::size_t at = 0; at < inputs.size(); ++at)
        if (groupDimensionOperandAt(*kind, inputs.size(), outputs, at))
          dimensionCandidates.push_back({inputs[at], row.identifier});
    }
    // A cell number is data, not a reference operand, so export cannot
    // relocate it: a constant naming a cell here would name a different cell
    // (or none) once loaded. CellOfInt is therefore exportable only when its
    // operand is computed by an exported instruction; the check runs after the
    // walk, when every output slot is known. EpochOfCell reads a number the
    // same way, so a constant operand of it is refused alike.
    if (*kind == OpcodeKind::CellOfInt || *kind == OpcodeKind::IntOfCell ||
        *kind == OpcodeKind::EpochOfCell) {
      if (!acceptsOperands(*kind, core.inputsOf(opcode).size(),
                           core.outputsOf(opcode).size()))
        throw std::runtime_error(
            "cell-number conversion needs one input and one output");
      if (*kind == OpcodeKind::CellOfInt || *kind == OpcodeKind::EpochOfCell)
        numberOperands.emplace_back(core.inputsOf(opcode).front(),
                                    *opcodeInfo(*kind).exportRefusal);
    }
    // The probe carries the mask's operands and differs only by its one
    // output; the dimensions are the table's group dimensions, checked with the
    // rest, so only the keep bits are read here.
    if (*kind == OpcodeKind::MaskLinks || *kind == OpcodeKind::MaskProbe) {
      const auto inputs = core.inputsOf(opcode);
      const std::string name{opcodeInfo(*kind).identifier};
      if (!acceptsOperands(*kind, inputs.size(), core.outputsOf(opcode).size()))
        throw std::runtime_error("invalid " + name + " operand layout");
      const auto &shape = opcodeInfo(*kind).in;
      for (std::size_t index = shape.fixed; index < inputs.size();
           index += shape.stride) {
        const auto bits = arena.asInt64(inputs[index + 1]);
        if (!bits || *bits < 0 || *bits > 3)
          throw std::runtime_error("invalid " + name + " keep bits");
      }
    }
  }
  {
    const std::vector<CellRef> visited(visitedInstructions.begin(),
                                       visitedInstructions.end());
    if (const auto refusal = cutBarrierRefusal(core, vm, visited))
      throw std::runtime_error("cannot export: " + *refusal);
  }
  if (!numberOperands.empty() || !handleOperands.empty() ||
      !dimensionCandidates.empty()) {
    std::set<CellRef> computed;
    std::set<CellRef> numbered;
    std::vector<CellRef> carriers;
    for (const auto opcode : visitedInstructions) {
      const auto kind = vm.getOpcodeKind(opcode);
      for (const auto output : core.outputsOf(opcode)) {
        computed.insert(output);
        if (kind == OpcodeKind::CellOfInt) numbered.insert(output);
      }
      if (kind == OpcodeKind::CopyCellRefs) carriers.push_back(opcode);
    }
    // A CopyCellRefs output holds the reference its paired input held, so a
    // copy of a cell found by its number is still one. Copies may chain, and
    // the walk's order is not the run's, so the carried set grows until no copy
    // adds to it.
    for (bool grew = !numbered.empty(); grew;) {
      grew = false;
      for (const auto copy : carriers) {
        const auto inputs  = core.inputsOf(copy);
        const auto outputs = core.outputsOf(copy);
        for (std::size_t at = 0; at < inputs.size() && at < outputs.size();
             ++at)
          if (numbered.contains(inputs[at]) &&
              numbered.insert(outputs[at]).second)
            grew = true;
      }
    }
    for (const auto &[operand, refusal] : numberOperands)
      if (!computed.contains(operand))
        throw std::runtime_error(std::string{refusal});
    for (const auto &[operand, name] : handleOperands)
      if (numbered.contains(operand))
        throw std::runtime_error(
            "cannot export " + std::string{name} +
            ": its handle is computed from a cell's number, so it names a "
            "cell only in the session that ran it");
    // A dimension operand an instruction of the program computes is that
    // instruction's output, already in the program; one that is constant is
    // the dimension cell itself, which travels as the reference to it does and
    // so must be a dimension.
    for (const auto &[operand, name] : dimensionCandidates) {
      if (computed.contains(operand)) continue;
      if (!arena.contains(operand) || arena.textOf(operand).empty())
        throw std::runtime_error("structural dimension operand of " +
                                 std::string{name} + " is not a dimension");
      dimensions.insert(operand);
    }
  }
  if (pendingRefusal) throw std::runtime_error(std::string{*pendingRefusal});
  refuseUntrustedShapes(core);
  // Every reference cell is relocated by what it names, whoever wrote it:
  // one that names no cell is refused by name.
  for (const auto holder : referenceHolders(arena)) {
    const auto named = arena.handleTarget(holder);
    if (!named || !arena.contains(*named))
      throw std::runtime_error(
          "export refuses a reference that names no cell (cell " +
          std::to_string(holder) + "): the cell it named was released");
    // A dimension is the cell the core names by its text; the arena's own
    // registry holds none of the core's dimensions.
    if (core.findDimension(arena.textOf(*named)) == named)
      dimensions.insert(static_cast<DimRef>(*named));
  }
  return ProgramWalk{.instructions =
                         std::vector<CellRef>(visitedInstructions.begin(),
                                              visitedInstructions.end()),
                     .dimensions = std::move(dimensions)};
}

xanadu::MicroversionId
exportProgram(const VortexCore &core, const VortexVM &vm,
              std::span<const CellRef> opcodes, xanadu::Store &store,
              std::optional<xanadu::MicroversionId> parent) {
  using zigzag::CellRef;
  using zigzag::DimRef;
  using zigzag::DimVector;
  using zigzag::vortex::OpcodeKind;
  const auto &arena = core.arena();
  if (arena.base())
    throw std::runtime_error(
        "export of a base-backed query requires a source binding");
  if (vm.hasActiveGuards() || vm.hasLiveGroupsState() ||
      std::ranges::any_of(vm.choiceStack(), [](const auto &choice) {
        return !choice.guardStacks.empty() ||
               !choice.pendingGuardChecks.empty() ||
               !choice.guardScopes.empty() || !choice.mutationGroups.empty();
      }))
    throw std::runtime_error("export of live or restorable guards/groups "
                             "requires persisted runtime state");
  if (vm.hasActiveFrames())
    throw std::runtime_error(
        "export of a live activation frame requires persisted runtime state");

  // A plain choice point (an alternative, a mark and a path) lives in the VM's
  // own stack, not in a cell, so an export would drop it without a word.
  if (!vm.choiceStack().empty())
    throw std::runtime_error(
        "export of a live choice point requires persisted runtime state");

  // A return frame is a reference cell (an OpHandle) on the cursor's d.stack,
  // naming the instruction Return resumes at. It could be relocated like a
  // JumpIndirect's, but a live frame also needs the cursor's stack and program
  // counter to resume, which this export does not claim to restore, so a
  // program that stopped inside a Call is refused.
  for (const auto &cell : arena.cells())
    if (arena.linked(cell.birthOp, core.dims().stack, DimVector::POS))
      throw std::runtime_error("export of a live return frame (cell " +
                               std::to_string(cell.birthOp) +
                               ") requires persisted runtime state");

  const auto originalEntry =
      arena.linked(core.home(), core.dims().spin, DimVector::POS);
  const auto bindings    = vm.snapshotBindings(originalEntry);
  const bool hasBindings = !bindings.cellReferences.empty() ||
                           !bindings.streams.empty() ||
                           !bindings.iterators.empty();
  if (hasBindings && !originalEntry)
    throw std::runtime_error(
        "runtime bindings require an executable home.spin entry");
  if (hasBindings && !core.dims().runtimeObjectClaim)
    throw std::runtime_error("Vortex runtime-object dimension is unavailable");

  if (std::ranges::any_of(vm.choiceStack(),
                          [](const auto &choice) { return choice.scoped; }))
    throw std::runtime_error(
        "export of a live scoped choice requires persisted runtime state");
  const auto walk = walkProgram(core, vm, opcodes);
  std::set<DimRef> axes;
  bool anyAbsent = false;
  for (const auto &cell : arena.cells()) {
    // An absent cell is written valueless and marked by a link below, so its
    // dimension is an axis of the export.
    if (static_cast<xanadu::ValueKind>(cell.valueKind) ==
        zigzag::absentValueKind) {
      anyAbsent = true;
      continue;
    }
    switch (static_cast<xanadu::ValueKind>(cell.valueKind)) {
    case xanadu::ValueKind::None:
    case xanadu::ValueKind::Double:
    case xanadu::ValueKind::Bool:
    case xanadu::ValueKind::Int64:
    case xanadu::ValueKind::Timestamp:
      break;
    case xanadu::ValueKind::OpHandle:
      // Every reference cell is in the relocation map, which refused any that
      // names no cell.
      break;
    default:
      throw std::runtime_error("export of handle values requires relocation");
    }
    if (arena.isProxy(cell.birthOp))
      throw std::runtime_error(
          "export of foreign query cells requires a source binding");
    for (const auto &link : arena.dimensionsOf(cell.birthOp))
      axes.insert(link.dim);
  }
  // A dimension a constant operand or a reference names joins the axes as
  // the cell it is, even one nothing is linked on yet.
  axes.insert(walk.dimensions.begin(), walk.dimensions.end());
  // Every dimension the program named maps to the store's dimension of that
  // name. The rank is copied over the store's below, so one left out would be
  // minted afresh as an empty twin and hide the store's own from a lookup by
  // name; a contract tree names its dimensions as text and links along none.
  for (const auto named :
       zigzag::rank(arena, core.dims().dims, core.dims().dims))
    axes.insert(named);
  axes.insert(core.dims().grab);
  axes.insert(core.dims().step);
  axes.insert(core.dims().spin);
  if (anyAbsent) axes.insert(core.dims().absent);
  if (core.dims().runtimeObjectClaim)
    axes.insert(*core.dims().runtimeObjectClaim);
  for (const auto axis : axes)
    if (!arena.contains(axis) || arena.textOf(axis).empty())
      throw std::runtime_error(
          "export dimension has no local identity or name");

  // Check every reference and edge before the first Store mutation. Every
  // cell that names another is a reference cell, which the relocation map
  // already refused if it names no cell; integer payloads are ordinary data.
  for (const auto &[source, target] : bindings.cellReferences) {
    if (!arena.contains(source) || (target && !arena.contains(*target)))
      throw std::runtime_error("runtime binding has an unmapped endpoint");
  }
  for (const auto &[slot, members] : bindings.streams) {
    if (!arena.contains(slot) ||
        !std::ranges::all_of(members, [&](const CellRef value) {
          return arena.contains(value);
        }))
      throw std::runtime_error("runtime stream has an unmapped member");
  }
  for (const auto &[slot, _] : bindings.iterators)
    if (!arena.contains(slot))
      throw std::runtime_error("runtime iterator has an unmapped slot");
  if (hasBindings) {
    const auto limits     = vm.bindingsLimits();
    std::size_t records   = 0;
    const auto addRecords = [&](const std::size_t count) {
      if (count > limits.maxDescriptorRecords -
                      std::min(records, limits.maxDescriptorRecords))
        throw std::runtime_error(
            "runtime binding descriptor exceeds the record limit");
      records += count;
    };
    addRecords(bindings.cellReferences.size());
    addRecords(bindings.streams.size());
    addRecords(bindings.iterators.size());
    addRecords(bindings.cellReferences.size());
    for (const auto &[_, members] : bindings.streams) {
      addRecords(members.size());
    }
    if (records > limits.maxDescriptorRecords ||
        limits.maxMetadataRelations < 2 ||
        limits.maxMetadataBytes < zigzag::runtimeObjectProbeText.size() ||
        limits.maxMetadataBytes < std::string_view{"VORTEX_BINDINGS/1"}.size())
      throw std::runtime_error(
          "runtime binding descriptor exceeds metadata limits");
    for (const auto role :
         {"ref.cell.slot", "ref.cell.target", "ref.stream.slot",
          "ref.stream.member", "ref.iterator.unavailable",
          "ref.iterator.exhausted"})
      if (std::string_view{role}.size() > limits.maxMetadataBytes)
        throw std::runtime_error(
            "runtime binding descriptor role exceeds the metadata limit");
  }
  for (const auto &cell : arena.cells())
    for (const auto &edge : arena.dimensionsOf(cell.birthOp))
      if (const auto target = edge.neighbor(DimVector::POS);
          target && !arena.contains(*target))
        throw std::runtime_error("export edge has an unmapped endpoint");

  auto version =
      parent.value_or(store.structureHead().value_or(store.latest()));
  if (parent && store.homeCell() && !store.rebuildManifold(*parent).home())
    throw std::runtime_error("export parent does not contain the store origin");
  if (!store.homeCell()) version = store.sliceGenesis(version);
  auto manifold = store.rebuildManifold(version);
  std::map<CellRef, CellRef> cells{{core.home(), *store.homeCell()}};
  std::map<DimRef, DimRef> dimensions;
  for (const auto axis : axes) {
    const auto persisted = zigzag::DimensionRegistry::instance().getOrCreate(
        store, version, manifold, arena.textOf(axis));
    if (!persisted)
      throw std::runtime_error("cannot persist an export dimension");
    dimensions.emplace(axis, *persisted);
    cells.emplace(axis, *persisted);
  }
  // Arena slots carry full CellRefs; dense slot positions are never cell IDs.
  for (const auto &slot : arena.cells()) {
    const auto source = slot.birthOp;
    if (cells.contains(source)) continue;
    version = store.makeCell(version, std::string_view{});
    cells.emplace(source, *store.cellRefOf(version));
  }
  const auto appendText = [&](std::string_view text) {
    return xanadu::requireSpoolWrite(store.userPermascroll().append(text),
                                     "append program export primedia");
  };
  // Content and scalar bits are independent halves. Minting from text infers
  // numbers, while scalar minting canonicalizes display text; neither preserves
  // an arena slot exactly. Restate both halves even for the mapped root/axes.
  for (const auto &slot : arena.cells()) {
    const auto source  = slot.birthOp;
    const auto content = appendText(arena.textOf(source));
    // A reference cell's bits name an arena cell; the persisted one names its
    // birth, so it is the mapped cell that is written.
    const auto named = static_cast<xanadu::ValueKind>(slot.valueKind) ==
                               xanadu::ValueKind::OpHandle
                           ? arena.handleTarget(source)
                           : std::nullopt;
    const auto bits =
        named ? static_cast<std::uint64_t>(cells.at(*named)) : slot.valueBits;
    const bool absent = static_cast<xanadu::ValueKind>(slot.valueKind) ==
                        zigzag::absentValueKind;
    version =
        absent ? store.setValue(version, cells.at(source), content,
                                xanadu::ValueKind::None, 0)
               : store.setValue(version, cells.at(source), content,
                                static_cast<xanadu::ValueKind>(slot.valueKind),
                                bits);
  }
  // The marker that makes a valueless cell read back as Absent: a self-link
  // along d.absent, per cell, because a shared marker would be a rank and a
  // rank gives a cell one neighbour, not a membership.
  for (const auto &slot : arena.cells()) {
    if (static_cast<xanadu::ValueKind>(slot.valueKind) !=
        zigzag::absentValueKind)
      continue;
    const auto born = cells.at(slot.birthOp);
    version = store.setLink(version, born, dimensions.at(core.dims().absent),
                            DimVector::POS, born);
  }
  std::optional<CellRef> persistedBindings;
  if (hasBindings) {
    const auto claimAxis = dimensions.at(*core.dims().runtimeObjectClaim);
    const auto grabAxis  = dimensions.at(core.dims().grab);
    const auto stepAxis  = dimensions.at(core.dims().step);
    const auto rootText  = appendText(zigzag::runtimeObjectProbeText);
    version              = store.makeCell(version, rootText);
    persistedBindings    = *store.cellRefOf(version);
    version              = store.setValue(version, *persistedBindings, rootText,
                                          xanadu::ValueKind::None, 0);
    const auto tagText   = appendText("VORTEX_BINDINGS/1");
    version              = store.makeCell(version, tagText);
    const auto tagCell   = *store.cellRefOf(version);
    version =
        store.setValue(version, tagCell, tagText, xanadu::ValueKind::None, 0);
    version = store.setLink(version, *persistedBindings, claimAxis,
                            DimVector::POS, tagCell);

    std::optional<CellRef> lastRecord;
    // Every record is a reference cell naming a persisted cell; a binding with
    // no target is a record that names nothing, not a number standing for it.
    auto addRecord = [&](const std::string_view role,
                         const std::optional<CellRef> named) {
      const auto roleText = appendText(role);
      version             = store.makeCell(version, roleText);
      const auto record   = *store.cellRefOf(version);
      version             = store.setValue(version, record, roleText,
                               named ? xanadu::ValueKind::OpHandle
                                                 : xanadu::ValueKind::None,
                               named ? static_cast<std::uint64_t>(*named) : 0);
      version = store.setLink(version, lastRecord.value_or(*persistedBindings),
                              lastRecord ? stepAxis : grabAxis, DimVector::POS,
                              record);
      lastRecord = record;
    };
    for (const auto &[slot, target] : bindings.cellReferences) {
      addRecord("ref.cell.slot", cells.at(slot));
      addRecord("ref.cell.target",
                target ? std::optional{cells.at(*target)} : std::nullopt);
    }
    for (const auto &[slot, members] : bindings.streams) {
      addRecord("ref.stream.slot", cells.at(slot));
      for (const auto member : members)
        addRecord("ref.stream.member", cells.at(member));
    }
    for (const auto &[slot, state] : bindings.iterators)
      addRecord(state == ClosedIteratorState::Unavailable
                    ? "ref.iterator.unavailable"
                    : "ref.iterator.exhausted",
                cells.at(slot));

    const auto emptyText     = appendText("");
    version                  = store.makeCell(version, emptyText);
    const auto restoreOpcode = *store.cellRefOf(version);
    version                  = store.setValue(
        version, restoreOpcode, emptyText, xanadu::ValueKind::Int64,
        static_cast<std::uint64_t>(OpcodeKind::RestoreBindings));
    version            = store.makeCell(version, emptyText);
    const auto operand = *store.cellRefOf(version);
    // The restore's one operand slot is a reference to the descriptor, like
    // every slot of a program.
    version =
        store.setValue(version, operand, emptyText, xanadu::ValueKind::OpHandle,
                       static_cast<std::uint64_t>(*persistedBindings));
    version = store.setLink(version, restoreOpcode, grabAxis, DimVector::POS,
                            operand);
    version = store.setLink(version, *store.homeCell(),
                            dimensions.at(core.dims().spin), DimVector::POS,
                            restoreOpcode);
    version =
        store.setLink(version, restoreOpcode, dimensions.at(core.dims().spin),
                      DimVector::POS, cells.at(*originalEntry));
  }
  for (const auto &slot : arena.cells()) {
    const auto source = slot.birthOp;
    for (const auto &edge : arena.dimensionsOf(source)) {
      if (hasBindings && source == core.home() &&
          edge.dim == core.dims().spin &&
          edge.neighbor(DimVector::POS) == originalEntry)
        continue;
      if (const auto target = edge.neighbor(DimVector::POS)) {
        if (!cells.contains(*target))
          throw std::runtime_error("export edge refers to an unmapped cell");
        version =
            store.setLink(version, cells.at(source), dimensions.at(edge.dim),
                          DimVector::POS, cells.at(*target));
      }
    }
  }
  return version;
}
} // namespace zigzag::vortex
