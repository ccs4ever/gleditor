/**
 * @file arena_limits.hpp
 * @brief Every bound of the ZigZag arena and its readers as a
 *        `system://settings` row, and the live snapshot those readers consult
 *        where they check (design/projects/limits-as-settings.md §1.8, card
 * L6).
 *
 * Standard library only (`limit_row.hpp` and `live_limits.hpp` are too), so
 * `manifold.hpp`, `arena_manifold.hpp` and `query_scalar.hpp` can include it
 * and `limits.hpp` can compose its tables.
 *
 * Arenas, decoders and readers are built all over the engine (every VM
 * context, every mesh evaluation, every spark), so none of them is handed a
 * struct by `EngineLimits::apply`: each asks `zigzagLimits()` where it checks,
 * and an object made before a settings edit sees the edit at its next check.
 * `EngineLimits::applyArena` is the one writer. The three SQLite rows are the
 * exception: SQLite connections are opened once, so they are read when a
 * database is opened and an edit reaches the next database opened (their notes
 * say so).
 *
 * A refusal carries the key of the row as data: `limitKeyOf` maps the typed
 * refusal of each reader to its row, and `BudgetExhausted` / `LimitExceeded`
 * carry it as a field. Nothing is matched out of a message.
 */
#ifndef COMMON_XANADU_ZIGZAG_ARENA_LIMITS_HPP
#define COMMON_XANADU_ZIGZAG_ARENA_LIMITS_HPP

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <utility>

#include "common/xanadu/limit_row.hpp"
#include "common/xanadu/live_limits.hpp"

namespace zigzag {

/// The ceiling of a byte or work-count row: keeps sums and doubled budgets of
/// such limits inside 64 bits (a terabyte is no bound any run meets).
inline constexpr std::int64_t kArenaByteCeiling = std::int64_t{1} << 40;
/// The ceiling of a count of cells, spans or slots: a cell reference is 32
/// bits and its top bit marks an ephemeral cell, so no manifold holds more.
inline constexpr std::int64_t kArenaCellCeiling = 0x7FFF'FFFF;
/// The most a settings edit may raise a hostile-input guard above its default.
/// These rows bound what an untrusted peer can make a decoder allocate, so
/// they have a ceiling a setting cannot exceed (§5, approval 7).
inline constexpr std::int64_t kHostileCeilingFactor =
    xanadu::kHostileCeilingFactor;

/// What a promotion may mint when its caller names no bound: cells reachable
/// from the root. The default of `vortex.promote.max_cells`
/// (`StdLibLimits::promoteMaxCells`), which owns the row.
inline constexpr std::uint32_t kDefaultPromotionCells = 65'536;

/// The keys of the arena rows, each written once and used by both the row and
/// the refusal that names it.
namespace arena_key {
inline constexpr std::string_view lookupDirectoryCells =
    "arena.dimension_lookup.max_directory_cells";
inline constexpr std::string_view lookupContentSpans =
    "arena.dimension_lookup.max_content_spans";
inline constexpr std::string_view lookupBytes =
    "arena.dimension_lookup.max_bytes";
inline constexpr std::string_view lookupWork =
    "arena.dimension_lookup.max_work";

inline constexpr std::string_view prefixSlots = "arena.prefix.max_slots";
inline constexpr std::string_view prefixLinks = "arena.prefix.max_links";
inline constexpr std::string_view prefixContent =
    "arena.prefix.max_content_runs";
inline constexpr std::string_view prefixShadows = "arena.prefix.max_shadows";
inline constexpr std::string_view prefixDimensions =
    "arena.prefix.max_dimensions";

inline constexpr std::string_view objectRootRelations =
    "arena.runtime_object.max_root_relations";
inline constexpr std::string_view objectMappingWork =
    "arena.runtime_object.max_mapping_work";

inline constexpr std::string_view frontierSteps = "arena.frontier.max_steps";

inline constexpr std::string_view sqliteBlobBytes =
    "lens.sqlite.max_blob_bytes";
inline constexpr std::string_view sqliteStatementSlice =
    "lens.sqlite.statement_slice_ms";
inline constexpr std::string_view sqliteBusyWait = "lens.sqlite.busy_wait_ms";
} // namespace arena_key

/// Keep collision diagnostics finite for authored manifolds with large or
/// malformed dimension directories. Work also charges copied bytes, so it can
/// stop a lookup before the independent directory/span/byte ceilings; callers
/// may raise these limits on an arena for a known larger source.
struct DimensionLookupLimits {
  std::size_t directoryCells{4096};
  std::size_t contentSpans{4096};
  std::size_t bytes{1'048'576};
  std::size_t work{16'384};
  bool operator==(const DimensionLookupLimits &) const = default;
};

inline constexpr std::array kDimensionLookupLimitRows{
    xanadu::limitRow<&DimensionLookupLimits::directoryCells>(
        arena_key::lookupDirectoryCells, "cells",
        "dimension-directory cells one name lookup may walk; a lookup past it "
        "is refused",
        "", {.max = kArenaCellCeiling}),
    xanadu::limitRow<&DimensionLookupLimits::contentSpans>(
        arena_key::lookupContentSpans, "spans",
        "content spans one name lookup may read; a lookup past it is refused",
        "", {.max = kArenaCellCeiling}),
    xanadu::limitRow<&DimensionLookupLimits::bytes>(
        arena_key::lookupBytes, "bytes",
        "bytes of dimension names one lookup may copy; a lookup past it is "
        "refused",
        "", {.max = kArenaByteCeiling}),
    xanadu::limitRow<&DimensionLookupLimits::work>(
        arena_key::lookupWork, "work units",
        "work one dimension lookup may spend (one unit per cell probed, plus "
        "copied bytes); a lookup past it is refused",
        "an arena holding its own limits (setDimensionLookupLimits) keeps "
        "them",
        {.max = kArenaByteCeiling}),
};

/// What an arena-prefix decoder will allocate for bytes a peer sent. The wire
/// counts are 32-bit; these bound what a hostile count may make the decoder
/// reserve (a slot is 32 bytes, a link 12, a content run 20).
struct ArenaPrefixLimits {
  std::uint32_t maxSlots{1'000'000};
  std::uint32_t maxLinks{4'000'000};
  std::uint32_t maxContent{4'000'000};
  std::uint32_t maxShadows{1'000'000};
  std::uint32_t maxDimensions{100'000};
  bool operator==(const ArenaPrefixLimits &) const = default;
};

namespace detail {
/// The `max` of a hostile-input row whose default is @p fallback.
[[nodiscard]] consteval xanadu::LimitBounds
hostileBounds(const std::int64_t fallback) {
  return xanadu::hostileBounds(fallback);
}
} // namespace detail

inline constexpr std::array kArenaPrefixLimitRows{
    xanadu::limitRow<&ArenaPrefixLimits::maxSlots>(
        arena_key::prefixSlots, "slots",
        "cells one encoded arena prefix may hold; a prefix over it is neither "
        "encoded nor decoded",
        "32 bytes per slot at the decoder; a setting cannot exceed sixteen "
        "times the default",
        detail::hostileBounds(1'000'000)),
    xanadu::limitRow<&ArenaPrefixLimits::maxLinks>(
        arena_key::prefixLinks, "links",
        "link records one encoded arena prefix may hold; a prefix over it is "
        "neither encoded nor decoded",
        "12 bytes per link at the decoder; a setting cannot exceed sixteen "
        "times the default",
        detail::hostileBounds(4'000'000)),
    xanadu::limitRow<&ArenaPrefixLimits::maxContent>(
        arena_key::prefixContent, "runs",
        "content runs one encoded arena prefix may hold; a prefix over it is "
        "neither encoded nor decoded",
        "20 bytes per run at the decoder; a setting cannot exceed sixteen "
        "times the default",
        detail::hostileBounds(4'000'000)),
    xanadu::limitRow<&ArenaPrefixLimits::maxShadows>(
        arena_key::prefixShadows, "cells",
        "shadowed cells one encoded arena prefix may hold; a prefix over it "
        "is neither encoded nor decoded",
        "a setting cannot exceed sixteen times the default",
        detail::hostileBounds(1'000'000)),
    xanadu::limitRow<&ArenaPrefixLimits::maxDimensions>(
        arena_key::prefixDimensions, "dimensions",
        "named dimensions one encoded arena prefix may carry; a prefix over "
        "it is neither encoded nor decoded",
        "a setting cannot exceed sixteen times the default",
        detail::hostileBounds(100'000)),
};

/// One runtime-object read (a closure or bindings descriptor's root and its
/// metadata mapping).
struct RuntimeObjectReadLimits {
  std::size_t maxRootRelations{64};
  std::size_t maxMappingWork{4096};
  bool operator==(const RuntimeObjectReadLimits &) const = default;
};

inline constexpr std::array kRuntimeObjectLimitRows{
    xanadu::limitRow<&RuntimeObjectReadLimits::maxRootRelations>(
        arena_key::objectRootRelations, "relations",
        "relations one runtime-object root may carry before it is not read "
        "as one",
        "", {.max = 255}),
    xanadu::limitRow<&RuntimeObjectReadLimits::maxMappingWork>(
        arena_key::objectMappingWork, "work units",
        "work one runtime-object metadata mapping may spend; a read that "
        "needs more is refused (a closure read raises it to four times its "
        "metadata bytes when that is larger)",
        "", {.max = kArenaByteCeiling}),
};

/// Pre-minting a frontier of proxies.
struct FrontierLimits {
  std::size_t maxSteps{100};
  bool operator==(const FrontierLimits &) const = default;
};

inline constexpr std::array kFrontierLimitRows{
    xanadu::limitRow<&FrontierLimits::maxSteps>(
        arena_key::frontierSteps, "steps",
        "cells one frontier pre-mint may walk along a foreign dimension when "
        "its caller names no bound",
        "", {.max = kArenaCellCeiling}),
};

/// The SQLite lens's connection knobs. Read when a database is opened.
struct SqliteLimits {
  std::size_t maxBlobBytes{64 * 1024};
  std::uint32_t statementSliceMs{5000};
  std::uint32_t busyWaitMs{250};
  bool operator==(const SqliteLimits &) const = default;
};

/// The ceiling of a SQLite duration row: SQLite takes an `int` of
/// milliseconds.
inline constexpr std::int64_t kSqliteMillisecondCeiling = 0x7FFF'FFFF;

inline constexpr std::array kSqliteLimitRows{
    xanadu::limitRow<&SqliteLimits::maxBlobBytes>(
        arena_key::sqliteBlobBytes, "bytes",
        "bytes of one BLOB value a SQL lens fetches; the rest is cut off. "
        "Applies to a database opened after the edit",
        "", {.max = 0x7FFF'FFFF}),
    xanadu::limitRow<&SqliteLimits::statementSliceMs>(
        arena_key::sqliteStatementSlice, "milliseconds",
        "wall time one SQL lens fetch may run before the statement is "
        "interrupted. Applies to a database opened after the edit",
        "", {.max = kSqliteMillisecondCeiling}),
    xanadu::limitRow<&SqliteLimits::busyWaitMs>(
        arena_key::sqliteBusyWait, "milliseconds",
        "how long a SQL lens waits for another writer's lock before it gives "
        "up. Applies to a database opened after the edit",
        "", {.max = kSqliteMillisecondCeiling}),
};

/// Every arena limit in force for the process.
struct ZigzagLimits {
  DimensionLookupLimits dimensionLookup{};
  ArenaPrefixLimits prefix{};
  RuntimeObjectReadLimits runtimeObject{};
  FrontierLimits frontier{};
  SqliteLimits sqlite{};
  /// A mirror of `vortex.promote.max_cells` (the row is `StdLibLimits`'s):
  /// what a promotion whose caller names no bound may mint. `applyArena`
  /// copies it, as it copies `vortex.mesh.max_artifact_nodes` for the mesh.
  std::uint32_t promotionCells{kDefaultPromotionCells};
  bool operator==(const ZigzagLimits &) const = default;
};

/// The process-wide holder of the limits in force.
[[nodiscard]] inline xanadu::LiveLimits<ZigzagLimits> &liveZigzagLimits() {
  static xanadu::LiveLimits<ZigzagLimits> live;
  return live;
}
/// The limits in force now. Read where a bound is checked, never cached in an
/// object. One acquire load; the reference stays valid, and unchanged, for the
/// life of the process.
[[nodiscard]] inline const ZigzagLimits &zigzagLimits() noexcept {
  return liveZigzagLimits().get();
}
/// Replaces the limits in force. Thread-safe; a check already under way
/// finishes on the value it read.
inline void setZigzagLimits(ZigzagLimits limits) {
  liveZigzagLimits().publish(std::move(limits));
}

/// Puts @p limits in force and restores what was in force when it goes. For a
/// test that edits a limit.
class ScopedZigzagLimits {
public:
  explicit ScopedZigzagLimits(ZigzagLimits limits)
      : scope_(liveZigzagLimits(), std::move(limits)) {}

private:
  xanadu::ScopedLiveLimits<ZigzagLimits> scope_;
};

} // namespace zigzag

#endif // COMMON_XANADU_ZIGZAG_ARENA_LIMITS_HPP
