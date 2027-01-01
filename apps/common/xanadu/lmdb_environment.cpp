/**
 * @file lmdb_environment.cpp
 * @brief The turns in which processes open and close an LMDB environment.
 */
#include "lmdb_environment.hpp"

#if defined(__unix__) || defined(__APPLE__)
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#endif

#include <cerrno>
#include <optional>
#include <system_error>

namespace xanadu {

namespace {

/// Held by one process, and one thread of it, at a time. The kernel releases
/// it if the process dies.
class Turn {
public:
#if defined(__unix__) || defined(__APPLE__)
  explicit Turn(const std::filesystem::path &directory)
      : fd_(::open((directory / "turn.lock").c_str(),
                   O_RDWR | O_CREAT | O_CLOEXEC, 0600)) {
    if (fd_ < 0) fail(errno);
    while (::flock(fd_, LOCK_EX) != 0) {
      if (errno == EINTR) continue;
      const int why = errno;
      ::close(fd_);
      fail(why);
    }
  }
  ~Turn() { ::close(fd_); }

private:
  [[noreturn]] static void fail(const int why) {
    throw std::system_error(why, std::generic_category(),
                            "LMDB environment lock");
  }
  int fd_;

public:
#else
  // LMDB's locks there are named objects, which no process destroys.
  explicit Turn(const std::filesystem::path &) {}
#endif
  Turn(const Turn &)            = delete;
  Turn &operator=(const Turn &) = delete;
};

} // namespace

int openLmdb(MDB_env *const env, const std::filesystem::path &directory,
             const unsigned int flags) {
  const Turn turn(directory);
  return mdb_env_open(env, directory.string().c_str(), flags, 0600);
}

void closeLmdb(MDB_env *const env,
               const std::filesystem::path &directory) noexcept {
  std::optional<Turn> turn;
  try {
    turn.emplace(directory);
  } catch (const std::exception &) {
    // The directory may be gone by now. The environment is closed all the same.
  }
  mdb_env_close(env);
}

} // namespace xanadu
