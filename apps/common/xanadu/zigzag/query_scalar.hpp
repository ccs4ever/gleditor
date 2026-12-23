#ifndef COMMON_XANADU_ZIGZAG_QUERY_SCALAR_HPP
#define COMMON_XANADU_ZIGZAG_QUERY_SCALAR_HPP

#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <string_view>
#include <variant>

#include "common/xanadu/zigzag/arena_manifold.hpp"

namespace zigzag {

/// Scalar value read by query operations, in the same order as Vortex
/// CellValue.
using QueryScalar = std::variant<std::string, double, std::int64_t, bool>;

enum class QueryScalarReadError {
  Missing,
  InvalidForeign,
  UnsupportedHandle,
  Unreadable,
};

inline constexpr std::string_view runtimeObjectProbeText = "<runtime-object>";
/// What a closure descriptor's kind cell says. A word compared whole, like a
/// view's rule kinds: the shape of the records beneath it is the ops format's
/// to version (segmented_ops_spool.hpp), not a number spelled into this text.
inline constexpr std::string_view closureDescriptorKind = "closure-descriptor";
inline constexpr std::string_view vortexBindingsDescriptorTag =
    "VORTEX_BINDINGS/1";
inline constexpr std::string_view runtimeObjectClaimDimensionName =
    "d.runtime-object";

enum class RuntimeObjectClaimResult {
  NoClaim,
  Claimed,
  /// The root or its claim candidate carries more relations than
  /// `arena.runtime_object.max_root_relations`.
  RootRelationsExceeded,
  /// The metadata mapping needed more work than
  /// `arena.runtime_object.max_mapping_work`.
  MappingWorkExceeded,
  FuelExhausted,
  Unreadable,
};

/// The `system://settings` row a classification ran out of, as data; nothing
/// for a result that is not a bound (`FuelExhausted` is the caller's own fuel).
[[nodiscard]] constexpr std::optional<std::string_view>
limitKeyOf(const RuntimeObjectClaimResult result) noexcept {
  switch (result) {
  case RuntimeObjectClaimResult::RootRelationsExceeded:
    return arena_key::objectRootRelations;
  case RuntimeObjectClaimResult::MappingWorkExceeded:
    return arena_key::objectMappingWork;
  case RuntimeObjectClaimResult::NoClaim:
  case RuntimeObjectClaimResult::Claimed:
  case RuntimeObjectClaimResult::FuelExhausted:
  case RuntimeObjectClaimResult::Unreadable:
    break;
  }
  return std::nullopt;
}

/// Recognise a structural Vortex runtime object marker. Text alone never
/// claims an object; the root must also carry the reserved positive claim edge.
[[nodiscard]] RuntimeObjectClaimResult classifyRuntimeObjectRoot(
    const ArenaManifold &arena, CellRef root, DimRef claimDimension,
    RuntimeObjectReadLimits limits = zigzagLimits().runtimeObject);

/// Resolve clone and foreign identity, then read typed bits or untyped text.
/// The runtime-object claim dimension is resolved once by VortexCore. Text
/// bytes and clone hops are charged to the arena's execution budget.
[[nodiscard]] std::expected<QueryScalar, QueryScalarReadError>
readQueryScalar(ArenaManifold &arena, CellRef cell, DimRef cloneDimension,
                DimRef runtimeObjectClaimDimension,
                RuntimeObjectReadLimits limits = zigzagLimits().runtimeObject);

} // namespace zigzag

#endif // COMMON_XANADU_ZIGZAG_QUERY_SCALAR_HPP
