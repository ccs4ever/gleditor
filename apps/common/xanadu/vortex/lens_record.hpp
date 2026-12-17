#pragma once

/**
 * @file lens_record.hpp
 * @brief The lens record: how a get closure's root names its put callback.
 *
 * A run-time lens (V6 item 3) is a closure whose root links on d.vortex.lens
 * to a record cell, and the record links on the same dimension to the put
 * closure's root. The arena moves both closures like any cell, so the record
 * needs nothing beyond its two links.
 */

#include <cstddef>
#include <optional>
#include <string_view>

#include "common/xanadu/vortex/vortex_core.hpp"

namespace zigzag::vortex {

/// The dimension a lens's get root links on, to its lens record.
inline constexpr std::string_view lensDimensionName = "d.vortex.lens";

/// ApplyLens's operand counts: the lens and the subject read through get, and
/// the replacement as a third writes through put.
inline constexpr std::size_t applyLensGetInputs = 2;
inline constexpr std::size_t applyLensPutInputs = 3;

/// The two callbacks of a lens: the get closure's root (the lens itself, as a
/// value is passed around) and the put closure's root when there is one.
struct LensParts {
  CellRef get{};
  std::optional<CellRef> put;
};

/// What @p cell is as a lens: its callbacks when it is a get closure root that
/// carries a lens record, nullopt for any other cell. Reads two links; callers
/// that charge cycles charge them.
[[nodiscard]] inline std::optional<LensParts> lensOf(const VortexCore &core,
                                                     const CellRef cell) {
  const auto dimension = core.findDimension(lensDimensionName);
  if (!dimension) return std::nullopt;
  const auto &arena = core.arena();
  if (!arena.contains(cell)) return std::nullopt;
  const auto record = arena.linked(cell, *dimension, DimVector::POS);
  if (!record) return std::nullopt;
  return LensParts{.get = cell,
                   .put = arena.linked(*record, *dimension, DimVector::POS)};
}

} // namespace zigzag::vortex
