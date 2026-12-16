/**
 * @file module_verify.hpp
 * @brief The static checks `verify` makes over a module's code before any
 *        call (vortex-module-abi.md §6.4, §9.1): the WritesPublishedCode
 *        diagnostic over every frame descriptor in the closure, and the yield
 *        point of a wing-bound Generator.
 *
 * A diagnostic, not the guarantee: the write scan after each call is the
 * guarantee (§6.4). What can be proved from the cells is refused here, early.
 */
#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>

#include "common/xanadu/vortex/module_abi.hpp"
#include "common/xanadu/vortex/vortex_core.hpp"

namespace zigzag::vortex {
class VortexVM;
}

namespace zigzag::vortex::abi {

/// What the caller names a refusal by: the export the frame belongs to, and
/// the visit ordinal of a cell in the module's walk.
struct FrameVerifyNames {
  std::function<std::string(CellRef)> exportOf;
  std::function<std::optional<std::uint32_t>(CellRef)> ordinalOf;
};

/// The first frame descriptor among @p cells with an op that provably writes
/// outside its locals, as Malformed{WritesPublishedCode}: an output-wing
/// target, a mutation subject (the first input of a `sourceMutatingFrom` op,
/// and a Link's other end), that is not a local; any Linked; or a parameter
/// pipeline on an operand. A frame's ops are those reached from its entry by
/// spin and control-target edges (Call and Choice targets included) with
/// their pre- and postconditions; InvokeFrame, ApplyClosure, the tail rows,
/// RunCall and RunResume are not followed into, their callees being checked as
/// their own descriptors. The test reads OpcodeInfo, so no emitter list can
/// fall out of step with it.
[[nodiscard]] std::optional<Fault>
verifyFrameWrites(const VortexVM &vm, std::span<const CellRef> cells,
                  const FrameVerifyNames &names);

/// ext.tail-call: Malformed{MalformedDescriptor} for a tail row
/// (TailInvokeFrame or TailApplyClosure) among the module's enumerated @p ops
/// that has a +d.spin successor, or that no frame body among @p cells reaches.
/// A tail call ends the frame it replaces, as ReturnFrame does, and has no
/// frame to replace outside a body. Whether the callee's result ports match the
/// replaced frame's is known only when the call runs, and is refused there.
[[nodiscard]] std::optional<Fault>
verifyTailCalls(const VortexVM &vm, std::span<const CellRef> ops,
                std::span<const CellRef> cells, const FrameVerifyNames &names);

/// Malformed{MalformedDescriptor} unless a walk from @p entry along spin and
/// control-target edges, following a Call to its continuation and not into
/// its callee, reaches @p halt and no Return: a wing-bound entry runs on a
/// cursor with no caller, where a Return ends the run (§9.1).
[[nodiscard]] std::optional<Fault> verifyYieldPoint(const VortexVM &vm,
                                                    CellRef entry, CellRef halt,
                                                    const std::string &name);

} // namespace zigzag::vortex::abi
