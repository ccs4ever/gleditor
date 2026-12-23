/**
 * @file store_limits.hpp
 * @brief The bounds of the session container, the verified-piece cache and the
 *        LMDB content cache as `system://settings` rows, and the snapshot
 *        their readers consult where they check
 *        (design/projects/limits-as-settings.md §1.9, card L7).
 *
 * Standard library only, so `session_container.cpp`, `resolver.hpp` and
 * `lmdb_cache.hpp` can include it and `limits.hpp` can compose its tables.
 *
 * **Hostile input.** A session package is a file another person made, and its
 * zstd frame announces the size it will expand to, so the two session rows
 * have a finite `max` (sixteen times the default): a setting can let a larger
 * package in, never an unbounded one.
 *
 * **What lowering does.** A package over a lowered row is refused with the
 * row's key (`SessionValidationError::DecompressedTooLarge`,
 * `PackageTooLarge`) and nothing is read, written or removed; the file stays
 * where it was. The two cache rows cost only speed or disk: a piece cache over
 * a lowered budget evicts down to it at its next insertion, and LMDB never
 * maps less than the data it already holds (it raises the map to the
 * committed size on open), so lowering the map row loses nothing.
 */
#ifndef COMMON_XANADU_STORE_LIMITS_HPP
#define COMMON_XANADU_STORE_LIMITS_HPP

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <utility>

#include "common/xanadu/limit_row.hpp"
#include "common/xanadu/live_limits.hpp"

namespace xanadu {

/// The ceiling of a cache-size row: a terabyte is no cache this machine holds.
inline constexpr std::int64_t kStoreCacheCeiling = std::int64_t{1} << 40;

/// The keys of the store rows, each written once and used by both the row and
/// the refusal that names it.
namespace store_key {
inline constexpr std::string_view sessionDecompressedBytes =
    "store.session_container.max_decompressed_bytes";
inline constexpr std::string_view sessionPackageBytes =
    "store.session_container.max_package_bytes";
inline constexpr std::string_view pieceCacheBytes =
    "store.piece_cache.max_bytes";
inline constexpr std::string_view lmdbMapBytes = "store.lmdb_cache.map_bytes";
} // namespace store_key

/// What `importPackage` will read and expand.
struct SessionContainerLimits {
  std::size_t maxDecompressedBytes{256ULL * 1024 * 1024};
  std::uint64_t maxPackageBytes{256ULL * 1024 * 1024};
  bool operator==(const SessionContainerLimits &) const = default;
};

/// The verified-piece cache's budget.
struct PieceCacheLimits {
  std::size_t maxBytes{4ULL * 1024 * 1024};
  bool operator==(const PieceCacheLimits &) const = default;
};

/// The LMDB content cache's address-space map.
struct LmdbCacheLimits {
  std::size_t mapBytes{1024ULL * 1024 * 1024};
  bool operator==(const LmdbCacheLimits &) const = default;
};

inline constexpr std::array kSessionContainerLimitRows{
    limitRow<&SessionContainerLimits::maxDecompressedBytes>(
        store_key::sessionDecompressedBytes, "bytes",
        "bytes a session package may expand to when it is decompressed; a "
        "package that claims or grows past it is refused before it is read",
        "a setting cannot exceed sixteen times the default; applies to the "
        "next import",
        hostileBounds(256LL * 1024 * 1024, 0, 1024 * 1024)),
    limitRow<&SessionContainerLimits::maxPackageBytes>(
        store_key::sessionPackageBytes, "bytes",
        "bytes a session package file may hold before it is opened; a larger "
        "file is refused and left untouched",
        "a setting cannot exceed sixteen times the default; applies to the "
        "next import",
        hostileBounds(256LL * 1024 * 1024)),
};

inline constexpr std::array kPieceCacheLimitRows{
    limitRow<&PieceCacheLimits::maxBytes>(
        store_key::pieceCacheBytes, "bytes",
        "bytes of verified content pieces the reader keeps, so a frame that "
        "visits a piece twice hashes it once; the least recently used piece "
        "goes first",
        "read at each insertion: an edit applies at the next piece read, and "
        "a lowered row evicts down to it then",
        {.max = kStoreCacheCeiling}),
};

inline constexpr std::array kLmdbCacheLimitRows{
    limitRow<&LmdbCacheLimits::mapBytes>(
        store_key::lmdbMapBytes, "bytes",
        "address space the content cache's LMDB database may map, which is "
        "the most it can hold; a full cache refuses further writes",
        "read when the cache is opened, so an edit applies to a cache opened "
        "after it; LMDB never maps less than the data already committed",
        {.min = 1024 * 1024, .max = kStoreCacheCeiling}),
};

/// Every store limit in force for the process.
struct StoreLimits {
  SessionContainerLimits sessionContainer{};
  PieceCacheLimits pieceCache{};
  LmdbCacheLimits lmdbCache{};
  bool operator==(const StoreLimits &) const = default;
};

/// The process-wide holder of the limits in force.
[[nodiscard]] inline LiveLimits<StoreLimits> &liveStoreLimits() {
  static LiveLimits<StoreLimits> live;
  return live;
}
/// The limits in force now; read where a bound is checked.
[[nodiscard]] inline const StoreLimits &storeLimits() noexcept {
  return liveStoreLimits().get();
}
/// Replaces the limits in force. Thread-safe.
inline void setStoreLimits(StoreLimits limits) {
  liveStoreLimits().publish(std::move(limits));
}

/// Puts @p limits in force and restores what was in force when it goes.
class ScopedStoreLimits {
public:
  explicit ScopedStoreLimits(StoreLimits limits)
      : scope_(liveStoreLimits(), std::move(limits)) {}

private:
  ScopedLiveLimits<StoreLimits> scope_;
};

} // namespace xanadu

#endif // COMMON_XANADU_STORE_LIMITS_HPP
