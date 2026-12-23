#ifndef COMMON_XANADU_VORTEX_MESH_RESULT_HPP
#define COMMON_XANADU_VORTEX_MESH_RESULT_HPP

#include <cstddef>
#include <expected>
#include <string>
#include <vector>

#include "common/xanadu/vortex/mesh_limits.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"
#include "common/xanadu/zigzag/manifold.hpp"

namespace xanadu {
class SpanReader;
}

namespace zigzag::vortex::mesh {

struct EvaluatedValue;

/// Read the canonical target of one typed occurrence wrapper. This unwraps
/// exactly one layer; the target remains semantic data even if it is itself a
/// marked OpHandle.
[[nodiscard]] std::expected<CellRef, MeshRefusal>
readOccurrenceTarget(const ArenaManifold &arena, CellRef wrapper,
                     ResultReadLimits limits = meshLimits()->result);
[[nodiscard]] std::expected<CellRef, MeshRefusal>
readOccurrenceTarget(const Manifold &manifold, CellRef wrapper,
                     const xanadu::SpanReader &reader,
                     ResultReadLimits limits = meshLimits()->result);

/// Decode mesh:result/v2 as an ordered vector of canonical value cells. The
/// root count is an Int64 on d.mesh.count; d.mesh.items must contain exactly
/// that many rows. Errors reject the whole result and never return a partial
/// vector.
[[nodiscard]] std::expected<std::vector<CellRef>, MeshRefusal>
readResultCells(const ArenaManifold &arena, CellRef root,
                ResultReadLimits limits = meshLimits()->result);
[[nodiscard]] std::expected<std::vector<CellRef>, MeshRefusal>
readResultCells(const Manifold &manifold, CellRef root,
                const xanadu::SpanReader &reader,
                ResultReadLimits limits = meshLimits()->result);
[[nodiscard]] std::expected<std::vector<CellRef>, MeshRefusal>
readResultCells(const EvaluatedValue &value,
                ResultReadLimits limits = meshLimits()->result);

} // namespace zigzag::vortex::mesh

#endif
