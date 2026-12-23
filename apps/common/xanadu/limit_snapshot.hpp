/**
 * @file limit_snapshot.hpp
 * @brief A live, process-wide snapshot of one limits struct: the one writer
 *        publishes a whole struct, every checking site reads a whole one
 *        (design/projects/limits-as-settings.md §3.1, the shape card L5 used
 *        for the mesh rows).
 *
 * Standard library only, so a header that owns a limits struct can hold its
 * snapshot beside it. A site that checks a bound asks the snapshot where it
 * checks, so an object made before a settings edit sees the edited value at
 * its next check. `EngineLimits::applyLanguages` is the writer.
 */
#ifndef COMMON_XANADU_LIMIT_SNAPSHOT_HPP
#define COMMON_XANADU_LIMIT_SNAPSHOT_HPP

#include <atomic>
#include <memory>
#include <utility>

namespace xanadu {

/// An atomic `shared_ptr<const T>`: a host thread that checks a bound while
/// the UI thread applies an edit reads one whole snapshot or the other. Starts
/// as `T{}`, so a process that never applies limits runs on the defaults.
template <class T> class LimitSnapshot {
public:
  LimitSnapshot() : inForce_(std::make_shared<const T>()) {}

  [[nodiscard]] std::shared_ptr<const T> get() const { return inForce_.load(); }
  void set(T value) {
    inForce_.store(std::make_shared<const T>(std::move(value)));
  }
  void restore(std::shared_ptr<const T> previous) {
    inForce_.store(std::move(previous));
  }

private:
  std::atomic<std::shared_ptr<const T>> inForce_;
};

/// Puts a value in force on @p snapshot and restores what was in force when it
/// goes: for a test that edits a limit, so the next test starts from where
/// this one found the process.
template <class T> class ScopedLimitSnapshot {
public:
  ScopedLimitSnapshot(LimitSnapshot<T> &snapshot, T value)
      : snapshot_(snapshot), previous_(snapshot.get()) {
    snapshot_.set(std::move(value));
  }
  ScopedLimitSnapshot(const ScopedLimitSnapshot &)            = delete;
  ScopedLimitSnapshot &operator=(const ScopedLimitSnapshot &) = delete;
  ~ScopedLimitSnapshot() { snapshot_.restore(std::move(previous_)); }

private:
  LimitSnapshot<T> &snapshot_;
  std::shared_ptr<const T> previous_;
};

} // namespace xanadu

#endif // COMMON_XANADU_LIMIT_SNAPSHOT_HPP
