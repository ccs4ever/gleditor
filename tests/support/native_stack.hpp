/**
 * @file native_stack.hpp
 * @brief Test support for the native-stack rows of
 * design/projects/limits-as-settings.md §3.5 (card L4): run code on a thread
 * whose stack has an exact size, read how much of it the code touched, and run
 * code that may crash in a child process so a failure cannot take the test
 * binary down.
 *
 * POSIX only (`pthread_attr_setstack`, `fork`); the callers are skipped
 * elsewhere.
 */
#ifndef TESTS_SUPPORT_NATIVE_STACK_HPP
#define TESTS_SUPPORT_NATIVE_STACK_HPP

#include <pthread.h>
#include <signal.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <optional>
#include <string>

namespace test_support {

/// The fill a fresh stack carries, so a byte the code never wrote is told from
/// one it did.
inline constexpr unsigned char kStackCanary = 0xA5;

/// How a body ended: the text it reported, and whether it completed.
struct BodyResult {
  std::string report;
};

using Body = std::function<std::string()>;

namespace detail {

struct ThreadJob {
  const Body *body;
  std::string report;
};

inline void *threadMain(void *argument) {
  auto *job   = static_cast<ThreadJob *>(argument);
  job->report = (*job->body)();
  return nullptr;
}

} // namespace detail

/// What running a body on a stack of an exact size left behind.
struct StackUse {
  std::size_t
      usedBytes{};    ///< from the first byte the thread touched to the top
  std::string report; ///< what the body returned
};

/// Runs @p body on a new thread whose whole stack is @p stackBytes (a guard
/// page sits beneath it, so an overflow is a fault, not a neighbour's
/// memory). Returns the stack the body touched. Not safe for a body that
/// overflows: run it in a child (`inChild`).
[[nodiscard]] inline std::optional<StackUse>
runOnStack(const std::size_t stackBytes, const Body &body) {
  const auto page  = static_cast<std::size_t>(sysconf(_SC_PAGESIZE));
  const auto guard = page;
  const auto total = guard + stackBytes;
  void *mapping    = mmap(nullptr, total, PROT_READ | PROT_WRITE,
                          MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
  if (mapping == MAP_FAILED) return std::nullopt;
  auto *base = static_cast<unsigned char *>(mapping);
  mprotect(base, guard, PROT_NONE);
  auto *stack = base + guard;
  std::memset(stack, kStackCanary, stackBytes);
  detail::ThreadJob job{.body = &body, .report = {}};
  pthread_attr_t attributes;
  pthread_attr_init(&attributes);
  pthread_attr_setstack(&attributes, stack, stackBytes);
  pthread_t thread;
  const int made =
      pthread_create(&thread, &attributes, detail::threadMain, &job);
  pthread_attr_destroy(&attributes);
  if (made != 0) {
    munmap(mapping, total);
    return std::nullopt;
  }
  pthread_join(thread, nullptr);
  std::size_t untouched = 0;
  while (untouched < stackBytes && stack[untouched] == kStackCanary)
    ++untouched;
  StackUse use{.usedBytes = stackBytes - untouched,
               .report    = std::move(job.report)};
  munmap(mapping, total);
  return use;
}

/// How a child process ended.
struct ChildEnd {
  bool exitedCleanly{false}; ///< exit status 0
  int exitStatus{-1};        ///< the exit status when it exited
  int signal{0};             ///< the signal that killed it, or 0
  std::string report;        ///< what the body returned
};

/// Runs @p body in a forked child with an alarm of @p seconds and reports how
/// the child ended. The body returns a short report that crosses a pipe; the
/// child exits 0 when it returns, so a signal (a stack overflow is SIGSEGV)
/// and a timeout (SIGALRM) are told from a body that finished.
[[nodiscard]] inline ChildEnd inChild(const Body &body,
                                      const unsigned seconds = 120) {
  int channel[2];
  if (pipe(channel) != 0) return {};
  const pid_t child = fork();
  if (child < 0) {
    close(channel[0]);
    close(channel[1]);
    return {};
  }
  if (child == 0) {
    close(channel[0]);
    alarm(seconds);
    std::string report = body();
    if (report.size() > 4000) report.resize(4000);
    const auto *data = report.data();
    std::size_t left = report.size();
    while (left > 0) {
      const auto wrote = write(channel[1], data, left);
      if (wrote <= 0) break;
      data += wrote;
      left -= static_cast<std::size_t>(wrote);
    }
    close(channel[1]);
    _exit(0);
  }
  close(channel[1]);
  ChildEnd end;
  char buffer[512];
  for (;;) {
    const auto got = read(channel[0], buffer, sizeof buffer);
    if (got <= 0) break;
    end.report.append(buffer, static_cast<std::size_t>(got));
  }
  close(channel[0]);
  int status = 0;
  while (waitpid(child, &status, 0) < 0 && errno == EINTR) {
  }
  if (WIFEXITED(status)) {
    end.exitStatus    = WEXITSTATUS(status);
    end.exitedCleanly = end.exitStatus == 0;
  }
  if (WIFSIGNALED(status)) end.signal = WTERMSIG(status);
  return end;
}

/// Runs @p body in a child, on its main thread with the stack limited to
/// @p stackBytes (the limit a process starts with is the main thread's stack).
[[nodiscard]] inline ChildEnd inChildMainThread(const std::size_t stackBytes,
                                                const Body &body,
                                                const unsigned seconds = 120) {
  return inChild(
      [&] {
        rlimit limit{};
        getrlimit(RLIMIT_STACK, &limit);
        limit.rlim_cur = stackBytes;
        setrlimit(RLIMIT_STACK, &limit);
        return body();
      },
      seconds);
}

/// Runs @p body in a child, on a worker thread whose stack is @p stackBytes.
[[nodiscard]] inline ChildEnd inChildOnStack(const std::size_t stackBytes,
                                             const Body &body,
                                             const unsigned seconds = 120) {
  return inChild(
      [&] {
        const auto use = runOnStack(stackBytes, body);
        return use ? use->report : std::string{"thread not made"};
      },
      seconds);
}

} // namespace test_support

#endif // TESTS_SUPPORT_NATIVE_STACK_HPP
