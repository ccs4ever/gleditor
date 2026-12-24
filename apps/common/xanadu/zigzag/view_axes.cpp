#include "common/xanadu/zigzag/view_axes.hpp"

#include <algorithm>
#include <unordered_set>
#include <utility>

namespace zigzag {

namespace {

/// Cells along @p dim from @p start in one direction, up to @p budget. A rank
/// that loops back to home stops there.
std::size_t walk(const Manifold &manifold, const CellRef home, const DimRef dim,
                 const DimVector direction, const std::size_t budget) {
  std::size_t count = 0;
  auto at           = manifold.linked(home, dim, direction);
  while (at && *at != home && count < budget) {
    ++count;
    at = manifold.linked(*at, dim, direction);
  }
  return count;
}

} // namespace

std::vector<AxisCandidate> homeAxisCandidates(const Manifold &manifold,
                                              const xanadu::SpanReader &reader,
                                              const CellRef home,
                                              const std::size_t budget) {
  std::vector<AxisCandidate> out;
  std::unordered_set<DimID> seen;
  for (const auto &link : manifold.dimensionsOf(home)) {
    auto name = manifold.textOf(link.dim, reader);
    if (name.empty() || "d.dims" == name || !seen.insert(name).second) {
      continue;
    }
    const auto pos = walk(manifold, home, link.dim, DimVector::POS, budget);
    const auto neg = walk(manifold, home, link.dim, DimVector::NEG, budget);
    if (0 == pos + neg) {
      continue;
    }
    out.push_back(
        {.name = std::move(name), .reach = std::min(pos + neg, budget)});
  }
  std::ranges::sort(out, [](const AxisCandidate &a, const AxisCandidate &b) {
    return a.reach != b.reach ? a.reach > b.reach : a.name < b.name;
  });
  return out;
}

ViewAxisBinding chooseViewAxes(const std::span<const AxisCandidate> candidates,
                               const ViewAxisBinding &conventional) {
  auto axes = conventional;
  if (candidates.empty()) {
    return axes;
  }
  const auto shown = [&](const DimID &name) {
    return name == conventional.x_dimension ||
           name == conventional.y_dimension || name == conventional.z_dimension;
  };
  // A slice that already reads well along the conventional axes does not
  // move: the choice is made only when they would hide a dimension home
  // leads along.
  if (std::ranges::all_of(candidates, [&](const AxisCandidate &candidate) {
        return shown(candidate.name);
      })) {
    return axes;
  }
  const auto &most = candidates[0].name;
  if (candidates.size() == 1) {
    axes.x_dimension = most; // its neighbour sits to the right, as before
    return axes;
  }
  const auto &next = candidates[1].name;
  const auto isX   = [&](const DimID &name) {
    return name == conventional.x_dimension;
  };
  const auto isY = [&](const DimID &name) {
    return name == conventional.y_dimension;
  };
  if ((isX(most) || isY(most)) && (isX(next) || isY(next))) {
    return axes; // the conventional pair, whichever is longer
  }
  if (isX(most) || isY(next)) {
    axes.x_dimension = most;
    axes.y_dimension = next;
  } else if (isX(next) || isY(most)) {
    axes.x_dimension = next;
    axes.y_dimension = most;
  } else {
    axes.y_dimension = most;
    axes.x_dimension = next;
  }
  // The third, if it leads anywhere, is what the view-cycling key brings
  // round. A lone cell (a store's note) on Z would only be drawn over home.
  if (candidates.size() > 2 && candidates[2].reach > 1) {
    axes.z_dimension = candidates[2].name;
  }
  return axes;
}

} // namespace zigzag
