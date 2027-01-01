/**
 * @file lmdb_environment.hpp
 * @brief Opens and closes an LMDB environment that several programs share.
 *
 * The last process to close an environment destroys the mutexes in its lock
 * file. One that opens it at that moment finds the file set up and the mutexes
 * gone, and its first transaction fails with EINVAL. So a process opens and
 * closes in turns with the others. While it only has the environment open it
 * keeps nobody waiting: the one that closes then is not the last.
 *
 * In one process, a directory still takes one environment at a time. Closing a
 * second one would release the locks of the first.
 */
#ifndef COMMON_XANADU_LMDB_ENVIRONMENT_HPP
#define COMMON_XANADU_LMDB_ENVIRONMENT_HPP

#include <lmdb.h>

#include <filesystem>
#include <memory>

namespace xanadu {

/// mdb_env_open() of @p env at @p directory, in turn; its code. Throws
/// std::system_error when the turn's lock file cannot be used. The caller
/// closes @p env whatever comes of it, as LMDB asks.
[[nodiscard]] int openLmdb(MDB_env *env, const std::filesystem::path &directory,
                           unsigned int flags = 0);

/// mdb_env_close() of @p env, open at @p directory, in turn.
void closeLmdb(MDB_env *env, const std::filesystem::path &directory) noexcept;

struct LmdbCloser {
  std::filesystem::path directory;
  void operator()(MDB_env *env) const noexcept { closeLmdb(env, directory); }
};

/// An environment that closes in turn.
using LmdbEnvironment = std::unique_ptr<MDB_env, LmdbCloser>;

} // namespace xanadu

#endif // COMMON_XANADU_LMDB_ENVIRONMENT_HPP
