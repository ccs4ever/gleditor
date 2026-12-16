#pragma once

// The mesh's checkpoint-turn ceremony interface: a three-state flag, the
// checkpoint window around one flagged turn, and the rule that no other turn
// interleaves between that turn's end and its publish.
//
// MeshActorRuntime drives the hooks from inside pumpOne, in the executor
// callback frame of the flagged turn. A language that checkpoints actors
// implements the ceremony and installs one per actor
// (MeshActorRuntime::setCheckpointCeremony); VAgent's is in vagent/p16.cpp.
// The interface lives in the layer that drives it, so the dependency points
// down from the language to the mesh.

#include <cstdint>
#include <expected>
#include <optional>
#include <string>

namespace zigzag::vortex {

// The checkpoint flag's three states. The runtime samples the mailbox after
// it pops the turn's message, so an empty mailbox at that point means the
// flagged turn was sole-queued; an empty mailbox again at the turn's end is
// the test a self-send inside the turn fails.
enum class CheckpointFlag : std::uint8_t { Clear, Raised, Checkpoint };

class CheckpointCeremony {
public:
  // Flag-time window: the flagged turn ran sole-queued. Opens the checkpoint
  // window. Returns false to veto.
  [[nodiscard]] virtual bool onFlagged() = 0;

  // End-of-flagged-turn window: the mailbox is still empty. Returns the
  // publish's verdict, issued synchronously from the same callback frame so
  // that no turn of either kind runs between this point and the publish.
  [[nodiscard]] virtual std::expected<void, std::string> onFlaggedTurnEnd() = 0;

  // Closes the window on every exit path (veto, fault, short turn).
  // Idempotent: safe to call when no window is open.
  virtual void restoreAll() = 0;

  virtual ~CheckpointCeremony() = default;
};

} // namespace zigzag::vortex
