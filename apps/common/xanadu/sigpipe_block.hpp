#ifndef XANADU_SIGPIPE_BLOCK_HPP
#define XANADU_SIGPIPE_BLOCK_HPP

// Holds SIGPIPE off the calling thread for as long as it lives, so that a
// write to a peer that has gone away fails with EPIPE instead of ending the
// process, then drops the SIGPIPE such a write raised before putting the old
// mask back. A SIGPIPE that was already pending on the way in is left where
// it was: it belonged to somebody else.
//
// The IRC, mail and process transports each carried their own copy of this;
// it lives here so that the platform differences below are settled once.
//
// Windows has no SIGPIPE -- a write to a closed socket simply fails -- so
// there it does nothing at all.

#if !defined(_WIN32)
#include <pthread.h>
#include <signal.h>
#include <time.h>
#endif

namespace xanadu {

class SigpipeBlock {
public:
#if defined(_WIN32)
  SigpipeBlock() = default;
  // Written out rather than defaulted: a guard with a trivial destructor is
  // reported as an unused variable wherever it is declared.
  ~SigpipeBlock() {}
#else
  SigpipeBlock() {
    sigemptyset(&set_);
    sigaddset(&set_, SIGPIPE);
    if (pthread_sigmask(SIG_BLOCK, &set_, &previous_) == 0) {
      active_ = true;
      sigset_t pending{};
      if (sigpending(&pending) == 0)
        wasPending_ = sigismember(&pending, SIGPIPE) == 1;
    }
  }
  ~SigpipeBlock() {
    if (!active_) return;
    if (!wasPending_) drainPending();
    static_cast<void>(pthread_sigmask(SIG_SETMASK, &previous_, nullptr));
  }
#endif
  SigpipeBlock(const SigpipeBlock &)            = delete;
  SigpipeBlock &operator=(const SigpipeBlock &) = delete;

private:
#if !defined(_WIN32)
  void drainPending() const {
#if defined(__APPLE__)
    // macOS has no sigtimedwait. sigwait is only called once sigpending has
    // shown a SIGPIPE waiting, and a SIGPIPE raised by a write is directed at
    // the writing thread, which has it blocked, so the wait cannot block.
    sigset_t pending{};
    int received{};
    while (sigpending(&pending) == 0 && sigismember(&pending, SIGPIPE) == 1 &&
           sigwait(&set_, &received) == 0) {
    }
#else
    timespec noWait{};
    while (sigtimedwait(&set_, nullptr, &noWait) == SIGPIPE) {
    }
#endif
  }

  sigset_t set_{};
  sigset_t previous_{};
  bool active_{};
  bool wasPending_{};
#endif
};

} // namespace xanadu

#endif
