/**
 * @file stack_thread.hpp
 * @brief A joining thread that asks for the stack it runs on, so engine
 *        recursion has the same room on every platform
 *        (design/projects/limits-as-settings.md §3.5, card L4).
 *
 * `std::thread` and `std::jthread` take the platform's default stack: 8 MiB on
 * Linux (the `ulimit -s` of the process), 512 KiB on macOS, 1 MiB on Android
 * and Windows, 128 KiB on musl. A thread that parses or evaluates a language
 * runs the recursion that `native_stack.hpp` budgets, so it asks for
 * `kNativeStackBytes` itself. The behaviour is `std::jthread`'s: the thread is
 * handed a stop token, the destructor requests a stop and joins. Where the
 * platform has no way to name a stack (Windows takes it from the link line,
 * which the Makefile sets) the thread is a plain `std::jthread`.
 */
#ifndef COMMON_XANADU_STACK_THREAD_HPP
#define COMMON_XANADU_STACK_THREAD_HPP

#include <cstddef>
#include <functional>
#include <memory>
#include <stop_token>
#include <thread>
#include <type_traits>
#include <utility>

#include "common/xanadu/native_stack.hpp"

#if defined(__unix__) || defined(__APPLE__)
#include <pthread.h>
#define XANADU_STACK_THREAD_POSIX 1
#endif

namespace xanadu {

class StackThread {
public:
  StackThread() = default;

  /// Starts a thread of @p stackBytes of stack that runs `body(stopToken)`.
  /// A body that takes no stop token (a `std::thread`'s) is accepted too.
  template <class Body>
  explicit StackThread(const std::size_t stackBytes, Body body)
      : state_(std::make_unique<State>(adapt(std::move(body)))) {
    start(stackBytes);
  }
  template <class Body>
    requires(!std::is_same_v<std::remove_cvref_t<Body>, StackThread>)
  explicit StackThread(Body body)
      : StackThread(kNativeStackBytes, std::move(body)) {}

  StackThread(const StackThread &)            = delete;
  StackThread &operator=(const StackThread &) = delete;
  StackThread(StackThread &&other) noexcept
      : state_(std::move(other.state_)),
        started_(std::exchange(other.started_, false)),
#if XANADU_STACK_THREAD_POSIX
        handle_(other.handle_),
#endif
        fallback_(std::move(other.fallback_)) {
  }
  StackThread &operator=(StackThread &&other) noexcept {
    if (this != &other) {
      stopAndJoin();
      state_   = std::move(other.state_);
      started_ = std::exchange(other.started_, false);
#if XANADU_STACK_THREAD_POSIX
      handle_ = other.handle_;
#endif
      fallback_ = std::move(other.fallback_);
    }
    return *this;
  }
  ~StackThread() { stopAndJoin(); }

  [[nodiscard]] bool joinable() const noexcept {
    return started_ || fallback_.joinable();
  }
  void request_stop() noexcept {
    if (state_) state_->stop.request_stop();
  }
  void join() {
    if (fallback_.joinable()) {
      fallback_.join();
      return;
    }
#if XANADU_STACK_THREAD_POSIX
    if (started_) {
      pthread_join(handle_, nullptr);
      started_ = false;
    }
#endif
  }

private:
  template <class Body>
  static std::function<void(std::stop_token)> adapt(Body body) {
    if constexpr (std::is_invocable_v<Body &, std::stop_token>)
      return body;
    else
      return [body = std::move(body)](std::stop_token) mutable { body(); };
  }

  struct State {
    explicit State(std::function<void(std::stop_token)> fn)
        : body(std::move(fn)) {}
    std::function<void(std::stop_token)> body;
    std::stop_source stop;
  };

  void stopAndJoin() {
    if (!joinable()) return;
    request_stop();
    join();
  }

  void start(const std::size_t stackBytes) {
#if XANADU_STACK_THREAD_POSIX
    pthread_attr_t attributes;
    if (pthread_attr_init(&attributes) == 0) {
      const bool sized =
          pthread_attr_setstacksize(&attributes, stackBytes) == 0;
      const bool made = sized && pthread_create(
                                     &handle_, &attributes,
                                     [](void *argument) -> void * {
                                       auto *state =
                                           static_cast<State *>(argument);
                                       state->body(state->stop.get_token());
                                       return nullptr;
                                     },
                                     state_.get()) == 0;
      pthread_attr_destroy(&attributes);
      if (made) {
        started_ = true;
        return;
      }
    }
#else
    (void)stackBytes;
#endif
    // No way to name a stack here (or the system refused the size): the
    // platform's default one.
    auto *state = state_.get();
    fallback_ = std::thread([state] { state->body(state->stop.get_token()); });
  }

  std::unique_ptr<State> state_;
  bool started_{false};
#if XANADU_STACK_THREAD_POSIX
  pthread_t handle_{};
#endif
  std::thread fallback_;
};

} // namespace xanadu

#endif // COMMON_XANADU_STACK_THREAD_HPP
