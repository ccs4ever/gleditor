/**
 * @file reclaim.cpp
 * @brief RECLAIM R-C: the session's arena collected from its roots.
 *
 * design/projects/vql-shape-dispatch-design.md §7.4. A query's own cells are
 * released with a mark; what survives a query (a handle a variable keeps, a
 * result) is re-minted above everything older, so a handle the session later
 * drops leaves its cells mid-arena where no mark spans them. This collects
 * them: from the session's roots into fresh arena storage, then a swap.
 */
#include <algorithm>
#include <format>
#include <unordered_map>
#include <unordered_set>

#include "common/xanadu/vortex/held_closure.hpp"
#include "common/xanadu/vql/path_cells.hpp"
#include "common/xanadu/vql/shape_cells.hpp"
#include "common/xanadu/vql/view_cells.hpp"
#include "common/xanadu/vql/vql_engine.hpp"
#include "common/xanadu/zigzag/arena_copy_out.hpp"
#include <gleditor/logging.hpp>

namespace xanadu::vql {

std::string_view VQLEngine::toString(const ReclaimDeclined::Reason reason) {
  using Reason = ReclaimDeclined::Reason;
  switch (reason) {
  case Reason::MarksOutstanding:
    return "a mark is outstanding";
  case Reason::Unmovable:
    return "a reachable runtime object names cells by number";
  case Reason::LinkedFromOlderCell:
    return "an older cell links into the cells that would move";
  case Reason::WatchesActive:
    return "a watch subscription holds cells by number";
  }
  return "unknown reason";
}

void VQLEngine::pinEverything() {
  reclaimFloor_ = static_cast<std::uint32_t>(arena().cellCount());
  reclaimKept_  = 0;
}

void VQLEngine::beginQuery(const std::span<const zigzag::CellRef> context) {
  // Size and epoch both: a foreign release-then-mint of the same number of
  // cells leaves the size alone but not the epoch. If this session releases
  // by a path leaveQuery() does not cover, the epoch reads as foreign here and
  // pins: safe (the arena stops shrinking), where trusting it would renumber a
  // host's cells.
  if (!settledCells_ || *settledCells_ != arena().cellCount() ||
      settledEpoch_ != arena().releaseEpoch()) {
    pinEverything();
    settledCells_ = arena().cellCount();
    settledEpoch_ = arena().releaseEpoch();
  }
  // Past the highest context cell, not around it: the floor is a prefix, and a
  // cell the host passes in must keep its number whichever query made it.
  std::uint32_t above = reclaimFloor_;
  for (const auto cell : context)
    if (const auto dense = arena().denseOf(cell))
      above = std::max(above, *dense + 1);
  if (above == reclaimFloor_) return;
  reclaimKept_ -= std::min<std::size_t>(reclaimKept_, above - reclaimFloor_);
  reclaimFloor_ = above;
}

void VQLEngine::leaveQuery() noexcept {
  if (settledCells_ && *settledCells_ == arena().cellCount())
    settledEpoch_ = arena().releaseEpoch();
}

std::string_view VQLEngine::toString(const HostRootRefused::Reason reason) {
  switch (reason) {
  case HostRootRefused::Reason::NotACell:
    return "the number names no cell of the arena";
  case HostRootRefused::Reason::Unknown:
    return "no such root is registered";
  case HostRootRefused::Reason::Died:
    return "the registered cell was released or its number reused";
  }
  return "unknown reason";
}

bool VQLEngine::hostRootHolds(const HostRoot &root) const {
  return !root.died && arena().epochOfCell(root.cell) == root.epoch;
}

std::expected<VQLEngine::HostRootId, VQLEngine::HostRootRefused>
VQLEngine::registerRoot(const zigzag::CellRef cell) {
  const auto epoch = arena().epochOfCell(cell);
  if (!epoch || !arena().denseOf(cell))
    return std::unexpected{HostRootRefused{HostRootRefused::Reason::NotACell}};
  const HostRootId id{nextHostRoot_++};
  hostRoots_.emplace(id.value, HostRoot{cell, *epoch, false});
  // Only a session that has settled a query has a size to move forward.
  // A host that released cells since is not covered: it may hold what it
  // released by number, so that stays the pin beginQuery takes.
  if (settledCells_ && settledEpoch_ == arena().releaseEpoch())
    settledCells_ = arena().cellCount();
  return id;
}

std::expected<VQLEngine *, VQLEngine::HostRootRefused>
VQLEngine::unregisterRoot(const HostRootId id) {
  if (hostRoots_.erase(id.value) == 0)
    return std::unexpected{HostRootRefused{HostRootRefused::Reason::Unknown}};
  return this;
}

std::expected<zigzag::CellRef, VQLEngine::HostRootRefused>
VQLEngine::rootCell(const HostRootId id) const {
  const auto found = hostRoots_.find(id.value);
  if (found == hostRoots_.end())
    return std::unexpected{HostRootRefused{HostRootRefused::Reason::Unknown}};
  if (!hostRootHolds(found->second))
    return std::unexpected{HostRootRefused{HostRootRefused::Reason::Died}};
  return found->second.cell;
}

void VQLEngine::endQuery(std::vector<zigzag::CellRef> &results) {
  settledCells_      = arena().cellCount();
  settledEpoch_      = arena().releaseEpoch();
  const auto trigger = shapeLimits_.reclaimTriggerCells;
  // The pin floor can only rise past reclaimFloor_, so this is the cheap
  // upper bound on what a collection could find; the real floor is read only
  // once it has passed.
  if (arena().cellCount() < reclaimFloor_ + reclaimKept_ + trigger) return;
  if (const auto done = reclaim(results); !done)
    GLEDITOR_LOG_DEBUG("vql.reclaim", "collection declined: {}",
                       toString(done.error().reason));
  else
    GLEDITOR_LOG_DEBUG("vql.reclaim", "collected {} cells down to {}",
                       done->cellsBefore, done->cellsAfter);
}

std::expected<VQLEngine::ReclaimReport, VQLEngine::ReclaimDeclined>
VQLEngine::reclaim(std::vector<zigzag::CellRef> &results) {
  using Reason = ReclaimDeclined::Reason;
  if (!watches_.empty())
    return std::unexpected{ReclaimDeclined{Reason::WatchesActive, {}}};

  // The roots the session keeps by number. A handle's own cells are reached
  // through its links; the numbers it holds in boxes are named below.
  std::vector<zigzag::CellRef> roots(results.begin(), results.end());
  // A registration that no longer names its cell dies here and stays dead: a
  // later cell at the number must not be adopted as the host's.
  for (auto &[id, root] : hostRoots_) {
    if (!hostRootHolds(root))
      root.died = true;
    else
      roots.push_back(root.cell);
  }
  for (const auto &[name, cells] : env_)
    roots.insert(roots.end(), cells.begin(), cells.end());
  for (const auto &[handle, entry] : compiledShapes_) roots.push_back(handle);
  for (const auto &[name, mount] : sessionMounts_)
    roots.insert(roots.end(), mount.roots.begin(), mount.roots.end());

  // A held closure names its cells by number, so its cells cannot be moved one
  // by one; but its image is by value, so it moves as a whole: read here, left
  // out of the roots so its old cells are garbage, and assembled again once
  // the collection is done. A closure whose image cannot be read stays a root
  // and the collection declines on it by name (Unmovable), as it did before.
  struct HeldToMove {
    zigzag::CellRef root;
    zigzag::vortex::HeldClosureImage image;
  };
  std::vector<HeldToMove> heldMoves;
  std::optional<zigzag::vortex::VortexVM> ownVm;
  const auto vm = [&]() -> zigzag::vortex::VortexVM & {
    if (vm_) return *vm_;
    if (!ownVm) ownVm.emplace(core());
    return *ownVm;
  };
  if (const auto heldDim = zigzag::vortex::heldClosureDimension(core())) {
    // Below the arena's own floor a cell keeps its number, so a copy of it
    // would only be a second closure.
    const auto movableFrom = std::max(reclaimFloor_, arena().identityFloor());
    std::unordered_set<zigzag::CellRef> offered;
    for (const auto root : roots) {
      const auto dense = arena().denseOf(root);
      if (!dense || *dense < movableFrom || !offered.insert(root).second ||
          !zigzag::vortex::heldClosureEpoch(arena(), *heldDim, root))
        continue;
      if (auto image = zigzag::vortex::captureClosure(
              vm(), root, zigzag::vortex::defaultHeldClosureNodeLimit,
              zigzag::vortex::WorkCharge::Uncharged))
        heldMoves.push_back({root, std::move(*image)});
    }
    std::erase_if(roots, [&](const zigzag::CellRef root) {
      return std::ranges::any_of(
          heldMoves, [&](const auto &held) { return held.root == root; });
    });
  }

  const auto viewDims  = findViewDimensions(core());
  const auto shapeDims = findShapeDimensions(core());
  const auto pathDims  = findPathDimensions(core());

  // What each live handle names, read before anything moves. A handle already
  // stale (its number was released and reused) is left alone: refreshing its
  // witness after the move would make it name whatever sits at the number.
  struct ViewBoxes {
    zigzag::CellRef handle, sourceBox, source, viewBox, view;
  };
  std::vector<ViewBoxes> views;
  std::vector<zigzag::CellRef> shapes;
  std::vector<zigzag::CellRef> paths;
  std::unordered_set<zigzag::CellRef> seen;
  const auto namedBy =
      [&](const zigzag::CellRef cell,
          const gleditor::cpp26::function_ref<void(zigzag::CellRef)> reach) {
        if (!seen.insert(cell).second) return;
        if (viewDims)
          if (const auto parts = handleParts(arena(), *viewDims, cell);
              parts &&
              !xanadu::vql::staleHandleReason(arena(), *viewDims, cell)) {
            reach(parts->source);
            reach(parts->view);
            views.push_back({cell, parts->sourceBox, parts->source,
                             parts->viewBox, parts->view});
          }
        // Not only the handles the compiler's table records: a handle a host
        // bound, or one a box names after its variable was dropped, is a live
        // shape with a witness all the same, and a box inside it names cells
        // that must be kept and followed.
        if (shapeDims &&
            arena().linked(cell, shapeDims->marker, zigzag::DimVector::POS) &&
            !staleShapeReason(arena(), *shapeDims, cell,
                              shapeLimits_.maxDepth)) {
          shapes.push_back(cell);
          // A rule's d.vql.dim box names its dimension by number, which the
          // arena cannot see: a dimension cell is renumbered like any other
          // above the floor, so it is reached through the box and the box is
          // rewritten once it has moved.
          if (const auto boxes = ruleDimensionBoxes(arena(), *shapeDims, cell,
                                                    shapeLimits_.maxDepth))
            for (const auto box : *boxes)
              if (const auto named = arena().asInt64(box))
                reach(static_cast<zigzag::CellRef>(*named));
          // A box naming a shared handle the same way: it keeps that handle,
          // and its cells, alive when only this outer handle is held.
          if (const auto boxes = sharedShapeBoxes(arena(), *shapeDims, cell,
                                                  shapeLimits_.maxDepth))
            for (const auto box : *boxes)
              if (const auto named = arena().asInt64(box))
                reach(static_cast<zigzag::CellRef>(*named));
        }
        if (pathDims && isPathCell(arena(), *pathDims, cell) &&
            !stalePathReason(arena(), *pathDims, cell)) {
          paths.push_back(cell);
          for (const auto box : stepDimensionBoxes(arena(), *pathDims, cell))
            if (const auto named = arena().asInt64(box))
              reach(static_cast<zigzag::CellRef>(*named));
        }
      };
  const auto mayMove = [&](const zigzag::CellRef cell) {
    return !zigzag::carriesRuntimeObjectClaim(arena(), cell,
                                              core().dims().runtimeObjectClaim);
  };

  auto done = arena().reclaim(reclaimFloor_, roots, namedBy, mayMove);
  if (!done) {
    const auto &refused = done.error();
    using Why           = zigzag::ReclaimRefusal;
    // Only a mark is a passing reason; a cell that must keep its number will
    // keep it, so the cells below it are no longer this session's to move.
    if (refused.reason != Why::MarksOutstanding) pinEverything();
    return std::unexpected{ReclaimDeclined{
        refused.reason == Why::MarksOutstanding ? Reason::MarksOutstanding
        : refused.reason == Why::Unmovable      ? Reason::Unmovable
                                                : Reason::LinkedFromOlderCell,
        refused.cell}};
  }

  const auto &moved = done->moved;
  // Assembled after the swap: the old cells were garbage, and the new ones
  // are the newest cells, whose box records the epoch the swap just began.
  std::unordered_map<zigzag::CellRef, zigzag::CellRef> heldMoved;
  if (!heldMoves.empty()) {
    vm().pruneAssemblyState();
    for (const auto &held : heldMoves) {
      const auto made = zigzag::vortex::assembleClosure(
          vm(), held.image, zigzag::vortex::WorkCharge::Uncharged);
      if (!made)
        throw std::runtime_error(
            std::format("a held closure could not be assembled again after "
                        "the collection: {}",
                        made.error().message));
      heldMoved.emplace(held.root, *made);
    }
  }
  const auto to = [&moved, &heldMoved](const zigzag::CellRef cell) {
    if (const auto held = heldMoved.find(cell); held != heldMoved.end())
      return held->second;
    const auto found = moved.find(cell);
    return found == moved.end() ? cell : found->second;
  };
  const auto rekey = [&](std::vector<zigzag::CellRef> &cells) {
    for (auto &cell : cells) cell = to(cell);
  };
  rekey(results);
  for (auto &[id, root] : hostRoots_) {
    if (root.died ||
        (!moved.contains(root.cell) && !heldMoved.contains(root.cell)))
      continue;
    root.cell  = to(root.cell);
    root.epoch = arena().epochOfCell(root.cell).value_or(root.epoch);
  }
  for (auto &[name, cells] : env_) rekey(cells);
  for (auto &[name, mount] : sessionMounts_) rekey(mount.roots);

  // A moved handle is a cell of a later epoch, so each table keeps what it
  // recorded about the cell, not about the number.
  const auto epochOf = [&](const zigzag::CellRef cell,
                           const zigzag::ArenaManifold::ReleaseEpoch kept) {
    return arena().epochOfCell(cell).value_or(kept);
  };
  CompiledHandleTable shapeTable;
  shapeTable.reserve(compiledShapes_.size());
  for (auto &[handle, entry] : compiledShapes_)
    shapeTable.emplace(to(handle), std::move(entry));
  compiledShapes_.swap(shapeTable);
  decltype(shapeEpochs_) epochs;
  for (const auto &[handle, kept] : shapeEpochs_)
    epochs.emplace(to(handle),
                   moved.contains(handle) ? epochOf(to(handle), kept) : kept);
  shapeEpochs_.swap(epochs);
  decltype(heldEpochs_) held;
  for (const auto &[key, kept] : heldEpochs_) {
    const auto cell = to(key.second);
    held.emplace(std::pair{key.first, cell},
                 moved.contains(key.second) ? epochOf(cell, kept) : kept);
  }
  heldEpochs_.swap(held);

  // The numbers a view handle holds in its boxes follow what they name, and
  // its witness is taken again for the cells' new epochs.
  std::vector<zigzag::CellRef> refresh;
  for (const auto &entry : views) {
    const auto write = [&](const zigzag::CellRef box,
                           const zigzag::CellRef target) {
      if (!moved.contains(target)) return;
      if (!core().writeValue(
              to(box), 0, std::nullopt,
              zigzag::vortex::CellValue{static_cast<std::int64_t>(to(target))}))
        throw std::logic_error(
            "a dynamic view handle's box could not be rewritten");
    };
    write(entry.sourceBox, entry.source);
    write(entry.viewBox, entry.view);
    refresh.push_back(to(entry.handle));
  }
  if (viewDims) refreshViewWitnesses(arena(), *viewDims, refresh);
  rekey(shapes);
  if (shapeDims)
    if (const auto refused = refreshShapeWitnesses(arena(), *shapeDims, shapes,
                                                   shapeLimits_.maxDepth))
      throw std::runtime_error(*refused);
  rekey(paths);
  if (pathDims) refreshPathWitnesses(arena(), *pathDims, paths);
  // The boxes follow the dimension cells they name. Read after the swap, so
  // the boxes are the moved ones and a number that did not move is left as it
  // is.
  const auto follow = [&](const zigzag::CellRef box) {
    const auto named = arena().asInt64(box);
    if (!named) return;
    const auto was = static_cast<zigzag::CellRef>(*named);
    if (moved.contains(was)) rewriteDimensionEdge(arena(), box, to(was));
  };
  if (shapeDims)
    for (const auto shape : shapes) {
      if (const auto boxes = ruleDimensionBoxes(arena(), *shapeDims, shape,
                                                shapeLimits_.maxDepth))
        for (const auto box : *boxes) follow(box);
      // The same for a shared handle, which each box names by its old number.
      // Each handle is in `shapes` once and its boxes are read once, so a
      // handle that moved to a number another moved handle left is not moved
      // twice.
      if (const auto boxes = sharedShapeBoxes(arena(), *shapeDims, shape,
                                              shapeLimits_.maxDepth))
        for (const auto box : *boxes)
          if (const auto named = arena().asInt64(box)) {
            const auto was = static_cast<zigzag::CellRef>(*named);
            if (moved.contains(was)) rewriteSharedShape(arena(), box, to(was));
          }
    }
  if (pathDims)
    for (const auto path : paths)
      for (const auto box : stepDimensionBoxes(arena(), *pathDims, path))
        follow(box);

  settledCells_ = arena().cellCount();
  settledEpoch_ = arena().releaseEpoch();
  // Counted after the held closures were assembled again: they are survivors,
  // and the pin floor and the collection trigger measure what is kept.
  const auto cellsAfter = static_cast<std::uint32_t>(arena().cellCount());
  reclaimKept_          = cellsAfter - done->floor;
  return ReclaimReport{.cellsBefore = done->cellsBefore,
                       .cellsAfter  = cellsAfter};
}

} // namespace xanadu::vql
