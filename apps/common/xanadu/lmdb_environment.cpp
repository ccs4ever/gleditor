/**
 * @file lmdb_environment.cpp
 * @brief The turns in which processes open and close an LMDB environment, and
 *        the environments this process has open.
 */
#include "lmdb_environment.hpp"

#if defined(__unix__) || defined(__APPLE__)
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#include <algorithm>
#include <cerrno>
#include <mutex>
#include <optional>
#include <system_error>
#include <utility>
#include <vector>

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

/// Which lock file an environment uses, by the file and not its path: one that
/// was removed and made again is another.
#if defined(__unix__) || defined(__APPLE__)
using Identity = std::pair<dev_t, ino_t>;

std::optional<Identity> identityAt(const std::filesystem::path &directory) {
  struct stat file{};
  if (::stat((directory / "lock.mdb").c_str(), &file) != 0) return std::nullopt;
  return Identity{file.st_dev, file.st_ino};
}

long thisProcess() { return ::getpid(); }
#else
using Identity = std::filesystem::path;

std::optional<Identity> identityAt(const std::filesystem::path &directory) {
  std::error_code error;
  auto path = std::filesystem::canonical(directory / "lock.mdb", error);
  return error ? std::nullopt : std::optional{std::move(path)};
}

long thisProcess() { return 0; }
#endif

struct Open {
  MDB_env *env;
  std::filesystem::path directory;
  std::optional<Identity> identity;
  /// A forked child may use none of its parent's environments.
  long process;
  std::size_t shares;
};

struct Opened {
  std::mutex mutex;
  std::vector<Open> all;
};

/// Never destroyed: an environment in a static object closes after it would be.
Opened &opened() {
  static auto *const environments = new Opened;
  return *environments;
}

void closeInTurn(MDB_env *const env,
                 const std::filesystem::path &directory) noexcept {
  std::optional<Turn> turn;
  try {
    turn.emplace(directory);
  } catch (const std::exception &) {
    // The directory may be gone by now. The environment is closed all the same.
  }
  mdb_env_close(env);
}

} // namespace

std::expected<LmdbEnvironment, int>
openLmdb(const std::filesystem::path &directory, const LmdbOptions &options) {
  auto &[mutex, all] = opened();
  const std::scoped_lock lock(mutex);
  if (const auto identity = identityAt(directory)) {
    const auto shared = std::ranges::find_if(all, [&](const Open &open) {
      return open.identity == identity && open.process == thisProcess();
    });
    if (shared != all.end()) {
      ++shared->shares;
      return LmdbEnvironment{shared->env};
    }
  }

  MDB_env *env = nullptr;
  if (const int code = mdb_env_create(&env); code != MDB_SUCCESS)
    return std::unexpected(code);
  int code = MDB_SUCCESS;
  if (options.mapSize) code = mdb_env_set_mapsize(env, *options.mapSize);
  if (code == MDB_SUCCESS && options.namedDatabases)
    code = mdb_env_set_maxdbs(env, *options.namedDatabases);
  try {
    all.reserve(all.size() + 1);
    if (code == MDB_SUCCESS) {
      const Turn turn(directory);
      code = mdb_env_open(env, directory.string().c_str(), options.flags, 0600);
    }
    if (code == MDB_SUCCESS) {
      all.push_back({.env       = env,
                     .directory = directory,
                     .identity  = identityAt(directory),
                     .process   = thisProcess(),
                     .shares    = 1});
      return LmdbEnvironment{env};
    }
  } catch (...) {
    closeInTurn(env, directory);
    throw;
  }
  closeInTurn(env, directory);
  return std::unexpected(code);
}

void LmdbCloser::operator()(MDB_env *const env) const noexcept {
  auto &[mutex, all] = opened();
  const std::scoped_lock lock(mutex);
  const auto open = std::ranges::find(all, env, &Open::env);
  if (open == all.end() || open->process != thisProcess() || --open->shares > 0)
    return;
  // Closed before the lock is released, so that no other part of the program
  // opens a second one meanwhile.
  closeInTurn(env, open->directory);
  all.erase(open);
}

} // namespace xanadu
