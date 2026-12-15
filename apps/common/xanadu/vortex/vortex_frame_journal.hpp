/**
 * @file vortex_frame_journal.hpp
 * @brief The undo log of one activation-frame pop, shared by ReturnFrame and
 *        the tail calls of ext.tail-call (OAF-25, PR-27).
 *
 * Private to the VM's frame code: it is a member class of VortexVM so it can
 * journal the VM's tables, and only vortex_frames.cpp and vortex_tail_call.cpp
 * include it.
 */
#ifndef COMMON_XANADU_VORTEX_VORTEX_FRAME_JOURNAL_HPP
#define COMMON_XANADU_VORTEX_VORTEX_FRAME_JOURNAL_HPP

#include <memory>
#include <optional>
#include <unordered_map>
#include <utility>

#include "common/xanadu/vortex/table_undo.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"

namespace zigzag::vortex {

/// What popping the top frame of one cursor changes, each on a per-key undo
/// log (table_undo.hpp). A return also writes its results into the caller's
/// slots and trims guard state through the same logs; a tail call journals
/// only the pop, and starts the callee's frame on top of it. rollBack() puts
/// every table, and the frame, back, so a failed step is a no-op.
struct VortexVM::FrameJournal {
  FrameJournal(VortexVM &machine, const CellRef owner,
               std::shared_ptr<const ActivationFrame> popping)
      : vm(machine), cursor(owner), frame(std::move(popping)),
        guardScopes(machine.guardScopes_, machine.frameProbe_),
        guardStacks(machine.guardStacks_, machine.frameProbe_),
        references(machine.cellReferences_, machine.frameProbe_),
        streams(machine.streams_, machine.frameProbe_),
        iterators(machine.iterators_, machine.frameProbe_),
        groupIterators(machine.groupIterators_, machine.frameProbe_),
        groupOwners(machine.groupOwners_, machine.frameProbe_),
        streamSlots(machine.streamSlots_, machine.frameProbe_),
        iteratorSlots(machine.iteratorSlots_, machine.frameProbe_),
        groupIteratorSlots(machine.groupIteratorSlots_, machine.frameProbe_),
        programCounters(machine.cursorPC_, machine.frameProbe_),
        previousStreamCursor(machine.streamCursor_) {}
  FrameJournal(const FrameJournal &)            = delete;
  FrameJournal &operator=(const FrameJournal &) = delete;

  VortexVM &vm;
  const CellRef cursor;
  /// The frame being popped. Held here so it outlives its removal from the
  /// stack, and so a rollback has it to put back.
  const std::shared_ptr<const ActivationFrame> frame;
  MapUndo<GuardScopeMap> guardScopes;
  MapUndo<GuardStackMap> guardStacks;
  MapUndo<CellReferenceMap> references;
  MapUndo<StreamMap> streams;
  MapUndo<IteratorMap> iterators;
  MapUndo<GroupIteratorMap> groupIterators;
  MapUndo<GroupOwnerMap> groupOwners;
  SetUndo streamSlots;
  SetUndo iteratorSlots;
  SetUndo groupIteratorSlots;
  MapUndo<std::unordered_map<CellRef, std::optional<CellRef>>> programCounters;
  const std::optional<CellRef> previousStreamCursor;
  bool popped{false};

  /// clearTypedRegister, journalled.
  void clearTyped(const CellRef slot) {
    streamSlots.erase(slot);
    iteratorSlots.erase(slot);
    groupIteratorSlots.erase(slot);
    streams.erase(slot);
    iterators.erase(slot);
    groupIterators.erase(slot);
  }

  /// Removes the frame from its cursor's stack and erases its backing cells
  /// from every register table. The cells stay in the arena. The order and
  /// the failpoints are the ones ReturnFrame always had: the frame-rollback
  /// sweeps count them.
  void pop() {
    auto &frames = vm.activationFrames_.at(cursor);
    frames.pop_back();
    // Nothing that can throw may sit between the pop_back above and this
    // flag, or rollBack() would not know to push the frame back.
    popped = true;
    vm.frameProbe_.hit();
    for (const auto &[logical, backing] : frame->localBacking) {
      (void)logical;
      references.erase(backing);
      streams.erase(backing);
      iterators.erase(backing);
      groupIterators.erase(backing);
      groupOwners.erase(backing);
      streamSlots.erase(backing);
      iteratorSlots.erase(backing);
      groupIteratorSlots.erase(backing);
    }
    if (frames.empty()) vm.activationFrames_.erase(cursor);
    vm.frameProbe_.hit();
  }

  void rollBack() {
    guardScopes.rollback();
    guardStacks.rollback();
    references.rollback();
    streams.rollback();
    iterators.rollback();
    groupIterators.rollback();
    groupOwners.rollback();
    streamSlots.rollback();
    iteratorSlots.rollback();
    groupIteratorSlots.rollback();
    programCounters.rollback();
    if (popped) {
      vm.activationFrames_[cursor].push_back(frame);
      popped = false;
    }
    vm.streamCursor_ = previousStreamCursor;
  }
};

} // namespace zigzag::vortex

#endif // COMMON_XANADU_VORTEX_VORTEX_FRAME_JOURNAL_HPP
