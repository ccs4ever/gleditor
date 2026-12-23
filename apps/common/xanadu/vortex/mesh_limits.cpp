/**
 * @file mesh_limits.cpp
 * @brief The live mesh limit snapshot and the text of a limit refusal
 *        (design/projects/limits-as-settings.md §1.7, card L5).
 */
#include "common/xanadu/vortex/mesh_limits.hpp"

#include <atomic>
#include <format>

namespace zigzag::vortex::mesh {

namespace {

/// The snapshot in force. An atomic shared pointer, so a host thread that
/// checks a bound while the UI thread applies an edit reads one whole
/// snapshot or the other.
std::atomic<std::shared_ptr<const MeshLimits>> &inForce() {
  static std::atomic<std::shared_ptr<const MeshLimits>> snapshot{
      std::make_shared<const MeshLimits>()};
  return snapshot;
}

} // namespace

MeshRefusal limitStop(const std::string_view key, const std::int64_t,
                      const std::string_view what) {
  // The message is the plain stop; the key is data. A program names the row
  // and its value where it prints, through `xanadu::namingTheRow`, the one
  // path every limit stop shares.
  return {std::string{what}, key};
}

MeshRefusal overBudget(const ByteBudget budget, const std::string_view what) {
  return budget.limit.empty()
             ? MeshRefusal{std::string{what}}
             : limitStop(budget.limit, static_cast<std::int64_t>(budget.row),
                         what);
}

void LimitStopLog::record(const std::string_view key) {
  const std::scoped_lock lock(mutex_);
  ++counts_[key];
}

std::vector<LimitStopCount> LimitStopLog::snapshot() const {
  const std::scoped_lock lock(mutex_);
  std::vector<LimitStopCount> out;
  out.reserve(counts_.size());
  for (const auto &[key, count] : counts_) out.push_back({key, count});
  return out;
}

std::shared_ptr<const MeshLimits> meshLimits() { return inForce().load(); }

void setMeshLimits(MeshLimits limits) {
  inForce().store(std::make_shared<const MeshLimits>(std::move(limits)));
}

ScopedMeshLimits::ScopedMeshLimits(MeshLimits limits)
    : previous_(meshLimits()) {
  setMeshLimits(std::move(limits));
}

ScopedMeshLimits::~ScopedMeshLimits() { inForce().store(previous_); }

} // namespace zigzag::vortex::mesh
