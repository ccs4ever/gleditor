// Phase 6's P16 ceremony object (design/vagent-metaprogramming-
// implementation.md lines 526-575; spec :2163-2179's flag windows). The
// concrete `CheckpointCeremony` the adapter installs per actor; the mesh side
// (mesh_actor.cpp) drives the hooks from the `Executor` callback inside
// `pumpOne`.
//
// The ceremony used to re-kind every marked position `Int64 → OpHandle`
// before the publish and restore it after, because a reified copy's recipe
// members were numbers that only a handle let promote relocate. Every cell a
// recipe member, slot or record field names is a reference cell now, which
// promote follows by what it names, so what is left is the flag state
// machine and the no-interleave publish.
//
// ASSUMED CALL ORDER — documented, not enforced here; the mesh owns the
// queue/wake semantics this depends on:
//
//   * `onFlagged()` — the flagged turn's end-of-callback window, after the
//     caller has established sole-queue depth. Opens the checkpoint window.
//   * `onFlaggedTurnEnd()` — the mailbox-empty re-check passed. Issues the
//     bound publish command synchronously, in the same callback frame, so
//     no turn of either kind can interleave. A refusal closes the window and
//     the flag stays armed for the next attempt.
//   * `restoreAll()` — every exit path (a veto, a publish refusal, a short
//     turn, an ActorDown): closes whatever window is open.
#include "common/xanadu/vagent/p16.hpp"

#include <utility>

#include "common/xanadu/relocation_marks.hpp"
#include "common/xanadu/vagent/meta.hpp"

namespace xanadu::vagent {
namespace {

class EngineP16Ceremony final : public CheckpointCeremony {
public:
  explicit EngineP16Ceremony(P16Publish publish)
      : publish_(std::move(publish)) {}

  bool onFlagged() override {
    // A window still open means the last one never saw its publish or
    // drain — refuse rather than stack a second window on top (the caller
    // restores and re-arms).
    if (flag_ == CheckpointFlag::Checkpoint) return false;
    flag_ = CheckpointFlag::Checkpoint;
    return true;
  }

  std::expected<void, std::string> onFlaggedTurnEnd() override {
    if (flag_ != CheckpointFlag::Checkpoint) {
      flag_ = CheckpointFlag::Clear;
      return std::unexpected(
          "P16: the turn-end window was reached with no checkpoint window "
          "open — refusing the publish");
    }
    if (!publish_) {
      flag_ = CheckpointFlag::Clear;
      return std::unexpected("P16: no publish command bound — the "
                             "turn-end window cannot publish");
    }
    auto published = publish_();
    flag_          = CheckpointFlag::Clear;
    if (!published) return std::unexpected(published.error());
    return {};
  }

  void restoreAll() override { flag_ = CheckpointFlag::Clear; }

private:
  P16Publish publish_;
  CheckpointFlag flag_{CheckpointFlag::Clear};
};

} // namespace

std::unique_ptr<CheckpointCeremony> makeP16Ceremony(P16Publish publish) {
  return std::make_unique<EngineP16Ceremony>(std::move(publish));
}

} // namespace xanadu::vagent
