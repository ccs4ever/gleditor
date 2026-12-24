/**
 * @file view_axes.hpp
 * @brief Which two dimensions a slice opens along, when nobody has said.
 *
 * Device-free. A slice has no saved view, and its home cell links along
 * whatever its author built: `d.1`/`d.2` in an ordinary grid, `d.groups` and
 * `d.vars` in a settings store, `d.result` in a query's. Opening along the
 * conventional pair showed a lone home cell for the stores that do not use it;
 * the choice here is made from the structure itself, by how many cells each of
 * home's dimensions leads to.
 */
#ifndef COMMON_XANADU_ZIGZAG_VIEW_AXES_HPP
#define COMMON_XANADU_ZIGZAG_VIEW_AXES_HPP

#include <cstddef>
#include <span>
#include <string>
#include <vector>

#include "common/xanadu/zigzag/manifold.hpp"
#include "common/xanadu/zigzag/zzstructure.hpp"

namespace zigzag {

/// One dimension home links along, and how much structure it leads to.
struct AxisCandidate {
  DimID name;
  /// Cells on home's rank along the dimension, both ways, home not counted.
  /// Stops counting at the probe budget, so a long rank reads "at least".
  std::size_t reach{};

  bool operator==(const AxisCandidate &) const = default;
};

/**
 * The dimensions @p home links along, each with the length of its rank.
 *
 * Bounded: at most @p budget cells are visited along each dimension, so the
 * work is the budget times home's dimension count however large the slice is.
 * d.dims, which every slice has, and unnamed dimensions are left out.
 * Candidates come back most structure first; equal reach is ordered by name,
 * so the answer does not depend on the order cells were made.
 */
[[nodiscard]] std::vector<AxisCandidate>
homeAxisCandidates(const Manifold &manifold, const xanadu::SpanReader &reader,
                   CellRef home, std::size_t budget);

/**
 * The X and Y a slice opens along. A slice whose home leads only along
 * dimensions the conventional view shows keeps it, and one other dimension
 * goes on X. Otherwise: the two with the most structure, the most
 * across the Y (a long list reads downward) and the next across X. A pair that
 * is already the conventional one keeps its axes, and a dimension that is
 * already a conventional axis stays on it. Z is the third when it
 * leads to more than one cell, so the key that cycles the axes brings round
 * the third most structured dimension; otherwise it stays as in
 * @p conventional.
 */
[[nodiscard]] ViewAxisBinding
chooseViewAxes(std::span<const AxisCandidate> candidates,
               const ViewAxisBinding &conventional);

} // namespace zigzag

#endif // COMMON_XANADU_ZIGZAG_VIEW_AXES_HPP
