/**
 * @file sqlite_backend.hpp
 * @brief SqliteBackend: the round-one SqlBackend implementation over a
 * read-only sqlite3 connection (design/sql-to-zigzag.md §7.2).
 */
#ifndef COMMON_XANADU_ZIGZAG_SQLITE_BACKEND_HPP
#define COMMON_XANADU_ZIGZAG_SQLITE_BACKEND_HPP

#include "common/xanadu/zigzag/sql_backend.hpp"

#include <string>
#include <string_view>

#include "common/xanadu/zigzag/arena_limits.hpp"

namespace zigzag {

/// Open-time knobs. The per-value fetch budget (spec §3.5), the wall time of
/// one statement before the progress handler interrupts it (a runaway query
/// returns unexpected, not a hang) and the busy wait are the `lens.sqlite.*`
/// rows of `system://settings`, read when a database is opened
/// (`SqliteLimits`, arena_limits.hpp).
struct SqliteOpenOptions {
  /// Open READWRITE and let execWrite() through the authorizer's
  /// UPDATE/INSERT/DELETE rungs. Off: the layered read-only
  /// guarantee (spec section 7.2) is unchanged.
  bool writable{false};
};

/// Open a database read-only. The path is percent-encoded into a file: URI
/// (a literal '?'/'#' in a filename would otherwise parse as URI query and
/// smuggle flags); an input already starting with "file:" is used verbatim.
/// Refuses on SQLite < 3.30 (NULLS FIRST|LAST syntax + the read-only hot-wal
/// fallback floor, spec §7.2) and on open errors.
[[nodiscard]] std::expected<std::unique_ptr<SqlBackend>, std::string>
openSqliteBackend(std::string_view path, const SqliteOpenOptions &opts = {});

} // namespace zigzag

#endif // COMMON_XANADU_ZIGZAG_SQLITE_BACKEND_HPP
