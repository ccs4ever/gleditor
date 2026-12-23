/**
 * @file live_limits.hpp
 * @brief A process-wide limits snapshot a check reads where it checks, so an
 *        object made before a settings edit sees the edit at its next check
 *        (design/projects/limits-as-settings.md §3.2, card L6).
 *
 * Standard library only. Used for the bounds whose owners are built all over
 * the engine (arenas, readers, decoders) and so cannot each be handed a struct
 * by `EngineLimits::apply`. The read is one acquire load and no lock, so it
 * is safe in a hot function; the writer (a settings edit, a program's start)
 * publishes a whole new value.
 *
 * A published value is never freed: a reader holds a plain reference, and the
 * cost is one `Limits` per edit (a few hundred bytes), which is bounded by how
 * often a person edits a setting.
 */
#ifndef COMMON_XANADU_LIVE_LIMITS_HPP
#define COMMON_XANADU_LIVE_LIMITS_HPP

#include <atomic>
#include <deque>
#include <mutex>
#include <utility>

namespace xanadu {

/// The limits of type @p Limits now in force, starting at `Limits{}`.
template <class Limits> class LiveLimits {
public:
  LiveLimits() : current_(&published_.emplace_back()) {}
  LiveLimits(const LiveLimits &)            = delete;
  LiveLimits &operator=(const LiveLimits &) = delete;

  /// The limits in force. The reference stays valid, and unchanged, for the
  /// life of the process; a later `publish` makes the next call return a newer
  /// value.
  [[nodiscard]] const Limits &get() const noexcept {
    return *current_.load(std::memory_order_acquire);
  }

  /// Puts @p limits in force and returns what was in force. Thread-safe.
  const Limits &publish(Limits limits) {
    const std::scoped_lock lock(mutex_);
    const Limits &previous = *current_.load(std::memory_order_relaxed);
    current_.store(&published_.emplace_back(std::move(limits)),
                   std::memory_order_release);
    return previous;
  }

private:
  std::mutex mutex_;
  std::deque<Limits> published_; ///< a deque: growing it moves nothing
  std::atomic<const Limits *> current_;
};

/// Puts a limits value in force for a scope and restores what was in force
/// when it goes. For a test that edits a limit, so the next test starts from
/// where this one found the process.
template <class Limits> class ScopedLiveLimits {
public:
  ScopedLiveLimits(LiveLimits<Limits> &live, Limits limits)
      : live_(live), previous_(live.publish(std::move(limits))) {}
  ScopedLiveLimits(const ScopedLiveLimits &)            = delete;
  ScopedLiveLimits &operator=(const ScopedLiveLimits &) = delete;
  ~ScopedLiveLimits() { live_.publish(previous_); }

private:
  LiveLimits<Limits> &live_;
  const Limits &previous_;
};

} // namespace xanadu

#endif // COMMON_XANADU_LIVE_LIMITS_HPP
