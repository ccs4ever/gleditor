/**
 * @file vortex_tail_call.cpp
 * @brief ext.tail-call (OAF-25, PR-27): a call that replaces the active frame
 *        (design/vortex-module-abi-extensions.md section 8).
 *
 * TailInvokeFrame and TailApplyClosure reach here from executeFrameOpcode and
 * applyClosureValue. The replaced frame is popped with the journal ReturnFrame
 * uses, and the callee is pushed by invokeFramePrepared as for any call, so the
 * depth test, the backing-cell limit and every rollback are the ones a plain
 * call has. The stack depth is constant; the backing cells are not: each
 * iteration mints one cell per local and no call frees one (section 8.3).
 */
#include "common/xanadu/vortex/vortex_frame_journal.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"

#include <algorithm>

namespace zigzag::vortex {

std::expected<std::shared_ptr<const ActivationFrame>, std::string>
VortexVM::tailTarget(const CellRef cursor, const std::string_view who) const {
  const auto refuse = [who](const std::string_view why) {
    return std::unexpected(std::string{who} + ' ' + std::string{why});
  };
  const auto found = activationFrames_.find(cursor);
  if (found == activationFrames_.end() || found->second.empty())
    return refuse("requires an active frame");
  const auto owner  = found->second.back();
  const auto &frame = *owner;
  if (frame.parentResultSlots.size() != frame.resultPorts.size())
    return refuse("result arity does not match its descriptor");

  // A tail call would skip what ReturnFrame runs on the way out of the frame,
  // so it refuses a frame that still owes one of those, and names which.
  if (hasOwnedMutationGroup(cursor, frame.activationId))
    return refuse("cannot leave an owned mutation group open");
  if (!ownedParticipatingGuards(cursor, frame.activationId).empty())
    return refuse("cannot skip the validation of an owned participating guard");
  if (const auto pending = pendingGuardChecks_.find(cursor);
      pending != pendingGuardChecks_.end() && pending->second &&
      pending->second->ownerActivation == frame.activationId)
    return refuse("cannot skip a pending guard validation");
  const auto guards = guardStacks_.find(cursor);
  if (guards != guardStacks_.end() && guards->second &&
      std::ranges::any_of(*guards->second, [&](const RuntimeGuardRef &guard) {
        return guard && guard->ownerActivation == frame.activationId;
      }))
    return refuse("cannot leave an owned guard active");
  const auto scopes = guardScopes_.find(cursor);
  if (scopes != guardScopes_.end() && scopes->second &&
      std::ranges::any_of(*scopes->second, [&](const GuardScope &scope) {
        return scope.ownerActivation == frame.activationId;
      }))
    return refuse("cannot leave an owned guard scope open");
  return owner;
}

ExecutionResult VortexVM::tailInvokeFramePrepared(
    const CellRef descriptorCell, const FrameDescriptor &callee,
    const std::span<const PreparedFrameArgument> arguments,
    const CellRef cursor, const std::optional<CellRef> failureOp,
    const std::string_view who) {
  const auto fail = [failureOp](std::string message) {
    return ExecutionResult{.success       = false,
                           .failingClause = failureOp,
                           .errorMessage  = std::move(message)};
  };
  const auto target = tailTarget(cursor, who);
  if (!target) return fail(target.error());
  const auto frameOwner = *target;
  const auto &frame     = *frameOwner;

  // Everything that can be refused without touching the stack is refused
  // first, so the usual failure of a tail call has nothing to undo.
  if (arguments.size() != callee.argumentPorts.size())
    return fail(std::string{who} + " port arity does not match its descriptor");
  if (callee.resultPorts.size() != frame.resultPorts.size())
    return fail(std::string{who} + " callee has " +
                std::to_string(callee.resultPorts.size()) +
                " result port(s) and the replaced frame has " +
                std::to_string(frame.resultPorts.size()));
  for (std::size_t index = 0; index < frame.resultPorts.size(); ++index)
    if (callee.resultPorts[index].kind != frame.resultPorts[index].kind)
      return fail(std::string{who} + " callee result port " +
                  std::to_string(index) +
                  " is not of the kind of the replaced frame's");

  FrameJournal journal(*this, cursor, frameOwner);
  try {
    journal.pop();
    // The replaced frame's destinations and continuation: the callee returns
    // to the caller the replaced frame would have returned to.
    auto started = invokeFramePrepared(descriptorCell, callee, arguments,
                                       frame.parentResultSlots, cursor,
                                       frame.returnOpcode, failureOp);
    if (!started.success) journal.rollBack();
    return started;
  } catch (const std::exception &error) {
    journal.rollBack();
    return fail(error.what()).causedBy(error);
  }
}

} // namespace zigzag::vortex
