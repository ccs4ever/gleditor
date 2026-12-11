#pragma once

#include <optional>
#include <string>

#include "common/xanadu/zigzag/arena_manifold.hpp"

namespace xanadu::vpl {

/// The text a result row persists for @p cell, or nullopt when the cell holds
/// Absent: an absent value is the lack of a cell, so it promotes to no row
/// (design/projects/vortex-operand-references.md section 28, G9 part 2).
/// Numbers and booleans are written as their canonical scalar text.
[[nodiscard]] std::optional<std::string>
persistedCellText(const zigzag::ArenaManifold &arena, zigzag::CellRef cell);

} // namespace xanadu::vpl
