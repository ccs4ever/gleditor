/**
 * @file lmdb_environment.hpp
 * @brief Opens and closes an LMDB environment that several programs, and
 *        several parts of one program, share.
 *
 * The last process to close an environment destroys the mutexes in its lock
 * file, and LMDB leaves two cases to its caller:
 *
 * - **Between processes.** One that opens the environment at that moment finds
 *   the file set up and the mutexes gone, and its first transaction fails with
 *   EINVAL. So a process opens and closes in turns with the others. While it
 *   only has the environment open it keeps nobody waiting: the one that closes
 *   then is not the last.
 * - **Within one.** The file locks that tell who is last belong to the whole
 *   process. Were a directory opened twice, closing one would look like the
 *   last close and break the other. So a process has one environment for a
 *   directory, and whoever opens it again shares it.
 */
#ifndef COMMON_XANADU_LMDB_ENVIRONMENT_HPP
#define COMMON_XANADU_LMDB_ENVIRONMENT_HPP

#include <lmdb.h>

#include <cstddef>
#include <expected>
#include <filesystem>
#include <memory>
#include <optional>

namespace xanadu {

struct LmdbOptions {
  std::optional<std::size_t> mapSize;
  std::optional<MDB_dbi> namedDatabases;
  unsigned int flags{0};
};

/// Gives up one share of an environment that openLmdb() answered; the last one
/// closes it.
struct LmdbCloser {
  void operator()(MDB_env *env) const noexcept;
};

using LmdbEnvironment = std::unique_ptr<MDB_env, LmdbCloser>;

/// The environment at @p directory, which exists; or LMDB's error code. Where
/// this process has it open already, that one, with the options it was opened
/// with. Throws std::system_error when the lock file for the turns cannot be
/// used.
[[nodiscard]] std::expected<LmdbEnvironment, int>
openLmdb(const std::filesystem::path &directory,
         const LmdbOptions &options = {});

} // namespace xanadu

#endif // COMMON_XANADU_LMDB_ENVIRONMENT_HPP
