/**
 * @file kept_term.cpp
 * @brief Values that outlive the backtracking that finds the next one.
 */
#include "common/xanadu/vortex/kept_term.hpp"

#include <algorithm>
#include <array>
#include <limits>
#include <span>
#include <stdexcept>
#include <string>
#include <unordered_map>

#include <gleditor/cpp26.hpp>

#include "common/xanadu/vortex/closure_witness.hpp"
#include "common/xanadu/vortex/lazy_value.hpp"
#include "common/xanadu/vortex/path_cells.hpp"
#include "common/xanadu/vortex/shape_cells.hpp"
#include "common/xanadu/vortex/string_mark.hpp"
#include "common/xanadu/vortex/view_cells.hpp"

namespace zigzag::vortex {
namespace {

/// Whether backtracking to @p mark releases @p cell.
bool madeSince(const zigzag::Mark &mark, const CellRef cell) {
  return zigzag::isEphemeral(cell) &&
         (cell & ~zigzag::ephemeralBit) >= mark.cellCount;
}

/// The dimensions a shape, a path or a view is made of, in one order, but for
/// the one that holds the epoch.
struct HandleDimensions {
  std::vector<zigzag::DimRef> links;
  /// The place in `links` of the edge that names a dimension.
  static constexpr std::size_t dimension = 0;
  /// Of the one that names the cell a view is over, when a view was ever made.
  std::optional<std::size_t> viewed;
  zigzag::DimRef epoch{};
};

HandleDimensions handleDimensions(const VortexCore &core,
                                  const ShapeDimensions &shape,
                                  const PathDimensions &path) {
  HandleDimensions dims{
      .links  = {shape.dim, core.dims().grab, shape.marker, shape.rule,
                 shape.kind, shape.to, shape.neg, shape.bidir, shape.dir,
                 shape.target, shape.voided, shape.nested, shape.late, shape.via,
                 shape.fn, path.marker, path.step, path.clamp},
      .viewed = std::nullopt,
      .epoch  = shape.epoch};
  if (const auto view = findViewDimensions(core)) {
    dims.viewed = dims.links.size();
    dims.links.insert(dims.links.end(), {view->marker, view->of});
  }
  return dims;
}

class CellCopy;

/// @p root's handle, copied; its functions, and the cells its views are over,
/// with the linked cells in @p copy.
std::shared_ptr<const KeptHandle> copyHandle(const VortexVM &vm,
                                             VortexCore &core, CellRef root,
                                             const zigzag::Mark &since,
                                             CellCopy &copy);

/// The links of cells that are theirs, as a program made them.
class OwnLinks {
public:
  explicit OwnLinks(const VortexCore &core) : core_(core) {}

  /// Calls @p each with the links of @p cell, and says whether it has any. Its
  /// links on d.step are those of an argument to the next one when it stands in
  /// a term, unless @p inRank says that it was reached along that rank.
  template <typename Each>
  bool of(const CellRef cell, const bool inRank, const Each &each) const {
    bool any = false;
    for (const auto &link : core_.arena().dimensionsOf(cell)) {
      if (isStructural(link.dim)) continue;
      if (!present(link.pos) && !present(link.neg)) continue;
      if (link.dim == core_.dims().step && !inRank && isArgument(cell))
        continue;
      any = true;
      if (!each(link)) return true;
    }
    return any;
  }

private:
  /// Whether links on @p dim are the engine's: one of the system dimensions,
  /// or one the engine names for the parts of its own values.
  [[nodiscard]] bool isStructural(const zigzag::DimRef dim) const {
    const auto [known, fresh] = structural_.try_emplace(dim);
    if (!fresh) return known->second;
    const auto &dims = core_.dims();
    const auto name  = core_.arena().textOf(dim);
    known->second =
        name.starts_with("d.vortex.") || name == thunkDimensionName ||
        dim == dims.grab || dim == dims.spin || dim == dims.stack ||
        dim == dims.contract || dim == dims.clone || dim == dims.cursors ||
        dim == dims.cache || dim == dims.vars || dim == dims.symbols ||
        dim == dims.values || dim == dims.pinningCursors || dim == dims.name ||
        dim == dims.role || dim == dims.dims || dim == dims.stdlib ||
        dim == dims.clause || dim == dims.stores || dim == dims.absent ||
        dim == dims.open || dim == dims.varName || dim == dims.fragmentResult ||
        dim == dims.fragmentProduced || dim == dims.runtimeObjectClaim;
    return known->second;
  }

  /// Whether the rank @p cell stands in on d.step hangs from a term.
  [[nodiscard]] bool isArgument(CellRef cell) const {
    const auto &arena   = core_.arena();
    const CellRef first = cell;
    while (const auto before =
               arena.linked(cell, core_.dims().step, DimVector::NEG)) {
      arena.consumeWork();
      if (*before == first) return false;
      cell = *before;
    }
    return arena.linked(cell, core_.dims().grab, DimVector::NEG).has_value();
  }

  const VortexCore &core_;
  mutable std::unordered_map<zigzag::DimRef, bool> structural_;
};

/// Copies the linked cells of one answer, and every cell their links lead to.
class CellCopy {
public:
  CellCopy(const VortexVM &vm, VortexCore &core, const zigzag::Mark &since,
           KeptCells &kept)
      : vm_(vm), core_(core), since_(since), kept_(kept), links_(core) {}

  [[nodiscard]] bool hasLinks(const CellRef cell) const {
    return links_.of(cell, false, [](const auto &) { return false; });
  }
  /// Whether @p cell goes with a view that is over it: backtracking releases it
  /// or, when it stays, all the links it has, as those `apply` gives a call's
  /// parameter. One with other links too stays the one it is, as a copy cannot
  /// take the place it has beside a cell that stays.
  [[nodiscard]] bool goesWithAView(const CellRef cell) const {
    if (madeSince(since_, cell)) return true;
    bool whole     = true;
    const bool any = links_.of(cell, false, [&](const zigzag::DimLink &link) {
      for (const auto to : {present(link.pos), present(link.neg)})
        whole = whole && (!to || goes(*to));
      return whole;
    });
    return any && whole;
  }

  /// The place among this answer's cells of @p cell, copied by run().
  std::size_t add(const CellRef cell, const bool inRank = false) {
    const auto [known, fresh] = places_.try_emplace(cell, cells_.size());
    if (fresh) {
      cells_.push_back({.was = cell, .epoch = core_.arena().epochOfCell(cell)});
      inRank_.push_back(inRank);
    }
    return known->second;
  }

  /// Has the places in @p term, or @p handle, lead to KeptCells once settle()
  /// knows them.
  void settleLater(const std::shared_ptr<KeptTerm> &term) {
    terms_.push_back(term);
  }
  void settleLater(const std::shared_ptr<KeptHandle> &handle) {
    handles_.push_back(handle);
  }

  /// The place in KeptCells of @p cell when nothing it is linked with was
  /// written since it was copied, so that it need not be looked at again.
  [[nodiscard]] std::optional<std::size_t> unchanged(CellRef cell);
  /// Copies the cells added, and those they lead to; false when one of them is
  /// a value that cannot be copied.
  bool run();
  /// Moves the copies to KeptCells, but for those that are there already.
  void settle();
  [[nodiscard]] std::size_t settled(const std::size_t at) const {
    return settled_[at];
  }

private:
  /// Whether @p cell is copied when a cell linked to it is.
  [[nodiscard]] bool goes(const CellRef cell) const {
    return madeSince(since_, cell) || places_.contains(cell);
  }

  /// Whether the latest copy of the cell @p now was has it as it is, among the
  /// latest copies of those around it.
  [[nodiscard]] bool same(const KeptCells::Cell &now) const {
    const auto known = kept_.latest.find(now.was);
    if (known == kept_.latest.end() || now.term) return false;
    const auto &then      = kept_.cells[known->second];
    const auto sameAround = [&](const std::optional<std::size_t> before,
                                const std::optional<std::size_t> place) {
      if (!before || !place) return !before && !place;
      const auto there = kept_.latest.find(cells_[*place].was);
      return there != kept_.latest.end() && there->second == *before;
    };
    return !then.term && then.epoch == now.epoch && then.value == now.value &&
           then.dimension == now.dimension &&
           sameAround(then.names, now.names) &&
           std::ranges::equal(
               then.links, now.links,
               [&](const KeptCells::Link &one, const KeptCells::Link &other) {
                 return one.dim == other.dim && one.name == other.name &&
                        one.dir == other.dir && one.to == other.to &&
                        sameAround(one.place, other.place);
               });
  }

  const VortexVM &vm_;
  VortexCore &core_;
  const zigzag::Mark &since_;
  KeptCells &kept_;
  OwnLinks links_;
  std::vector<KeptCells::Cell> cells_;
  std::vector<bool> inRank_;
  std::unordered_map<CellRef, std::size_t> places_;
  std::vector<std::shared_ptr<KeptTerm>> terms_;
  std::vector<std::shared_ptr<KeptHandle>> handles_;
  std::vector<std::size_t> settled_;
};

/// Copies one value, part after part.
class TermCopy {
public:
  TermCopy(const VortexVM &vm, VortexCore &core, const zigzag::Mark &since,
           CellCopy &cells)
      : vm_(vm), core_(core), since_(since), cells_(cells) {}

  /// With @p held, one not evaluated yet is copied as it is. So is one that
  /// is being evaluated: backtracking past the cell it is ends that.
  std::shared_ptr<KeptTerm> of(const CellRef root, const bool held = false) {
    held_      = held;
    auto first = valueCell(vm_, core_, root);
    if (!first && held)
      if (const auto lazy = vm_.lazyCell(root)) first = lazy->cell;
    if (!first) return nullptr;
    add(*first, held);
    const std::size_t bound = core_.arena().cellCount() + 1;
    for (std::size_t at = 0; at < parts_.size(); ++at) {
      core_.arena().consumeWork();
      if (parts_.size() > bound || !fill(at)) return nullptr;
    }
    return std::move(kept_);
  }

private:
  struct Part {
    CellRef cell;
    /// Whether a function holds it, so that a part of it that is not
    /// evaluated yet is copied as it is.
    bool captured;
  };

  std::size_t add(const CellRef cell, const bool captured) {
    parts_.push_back({.cell = cell, .captured = captured});
    kept_->nodes.emplace_back();
    return parts_.size() - 1;
  }

  /// Adds the value of @p cell as a part; false when it has none yet.
  bool attach(const std::size_t to, const CellRef cell, const bool captured) {
    CellRef part = core_.vlog().deref(cell);
    if (const auto held = valueCell(vm_, core_, cell))
      part = *held;
    else if (!captured)
      return false;
    else if (const auto lazy = vm_.lazyCell(part))
      part = lazy->cell;
    // A value not evaluated yet may be reached through itself.
    if (captured && vm_.lazyCell(part)) {
      const auto [known, fresh] = lazies_.try_emplace(part, parts_.size());
      if (!fresh) {
        kept_->nodes[to].args.push_back(known->second);
        return true;
      }
    }
    const std::size_t place = add(part, captured);
    kept_->nodes[to].args.push_back(place);
    return true;
  }

  bool fill(const std::size_t at) {
    auto &arena                 = core_.arena();
    const auto vlog             = core_.vlog();
    const auto [cell, captured] = parts_[at];
    const auto node = [&]() -> KeptTerm::Node & { return kept_->nodes[at]; };
    if (vlog.isUnbound(cell)) {
      node().variable = cell;
      return true;
    }
    if (const auto lazy = vm_.lazyCell(cell)) {
      if (!madeSince(since_, cell)) {
        node().standing = cell;
        return true;
      }
      // Only code that has not started can run again as it is.
      if (lazy->state != lazySuspended && (!held_ || lazy->done()))
        return false;
      node().lazy = true;
      return attach(at, core_.referenceTarget(lazy->code).value_or(lazy->code),
                    true);
    }
    if (isClosureValueRoot(core_, cell)) {
      if (!madeSince(since_, cell)) {
        node().standing = cell;
        return true;
      }
      const auto closure = vm_.closureValue(cell);
      if (!closure || !closure->descriptor ||
          madeSince(since_, *closure->descriptor))
        return false;
      node().descriptor = closure->descriptor;
      for (const auto &stream : closure->captures) {
        node().streams.push_back(stream.size());
        for (const CellRef held : stream)
          if (!attach(at, held, true)) return false;
      }
      return true;
    }
    if (arena.linked(cell, core_.dims().grab, DimVector::POS) &&
        handleKind(core_, cell)) {
      if (!madeSince(since_, cell)) {
        node().standing = cell;
        return true;
      }
      node().handle = copyHandle(vm_, core_, cell, since_, cells_);
      return node().handle != nullptr;
    }
    if (const auto named = core_.referenceTarget(cell);
        named && arena.contains(*named) && madeSince(since_, *named)) {
      node().reference = true;
      return attach(at, *named, captured);
    }
    node().value  = core_.render(cell).value_or(CellValue{Absent{}});
    node().string = isString(core_, cell);
    // A term is made again with its arguments, and any other cell that has
    // links with what they lead to. The value stands beside one that stays, in
    // case the call wrote another there.
    if (!isStructured(core_, cell)) {
      const CellRef original = core_.originOf(cell).value_or(cell);
      if (at != 0 && cells_.hasLinks(original)) {
        if (madeSince(since_, original))
          node().linked = cells_.add(original);
        else
          node().standing = original;
      }
      return true;
    }
    for (const CellRef position : vlog.argumentsOf(cell)) {
      if (!attach(at, position, captured)) return false;
      if (const auto field = vlog.fieldNameOf(position)) {
        node().fields.resize(node().args.size());
        node().fields.back() = std::string{*field};
      }
    }
    return true;
  }

  const VortexVM &vm_;
  VortexCore &core_;
  const zigzag::Mark &since_;
  CellCopy &cells_;
  bool held_{false};
  std::vector<Part> parts_;
  std::unordered_map<CellRef, std::size_t> lazies_;
  std::shared_ptr<KeptTerm> kept_{std::make_shared<KeptTerm>()};
};

std::shared_ptr<const KeptHandle>
copyHandle(const VortexVM &vm, VortexCore &core, const CellRef root,
           const zigzag::Mark &since, CellCopy &copy) {
  const auto &arena = core.arena();
  const auto dims   = handleDimensions(core, ensureShapeDimensions(core),
                                       ensurePathDimensions(core));
  const auto views  = findViewDimensions(core);
  auto kept         = std::make_shared<KeptHandle>();
  std::vector<CellRef> cells{root};
  std::unordered_map<CellRef, std::size_t> places{{root, 0}};
  kept->cells.emplace_back();
  // The dimension each cell was reached along, which says what it names.
  constexpr auto none = std::numeric_limits<std::size_t>::max();
  std::vector<std::size_t> along{none};
  const auto placeOf = [&](const CellRef cell, const std::size_t reached) {
    const auto [known, fresh] = places.try_emplace(cell, cells.size());
    if (fresh) {
      cells.push_back(cell);
      kept->cells.emplace_back();
      along.push_back(reached);
    }
    return known->second;
  };
  for (std::size_t at = 0; at < cells.size(); ++at) {
    arena.consumeWork();
    const CellRef cell = cells[at];
    KeptHandle::Cell made;
    made.value = core.render(cell).value_or(CellValue{Absent{}});
    if (const auto named = core.referenceTarget(cell)) {
      const bool source = dims.viewed && along[at] == *dims.viewed;
      if (source && !arena.contains(*named)) return nullptr;
      if (along[at] == dims.dimension && arena.contains(*named)) {
        made.dimension = arena.textOf(*named);
      } else if (!arena.contains(*named) ||
                 !(madeSince(since, *named) ||
                   (source && copy.goesWithAView(*named)))) {
        made.outside = *named;
      } else if (source && !handleKind(core, *named)) {
        made.linked = copy.add(*named);
      } else if (isClosureValueRoot(core, *named)) {
        auto function = TermCopy{vm, core, since, copy}.of(*named);
        if (!function) return nullptr;
        copy.settleLater(function);
        made.function = std::move(function);
      } else {
        made.names = placeOf(*named, none);
      }
    }
    for (std::size_t dim = 0; dim < dims.links.size(); ++dim)
      if (const auto next = arena.linked(cell, dims.links[dim], DimVector::POS))
        made.links.emplace_back(dim, placeOf(*next, dim));
    made.view = views && arena.linked(cell, views->marker, DimVector::POS);
    if (made.view) {
      // The numbers in one whose cells are gone may name others by now.
      const auto ends = viewEndsOf(arena, *views, cell);
      if (!ends || !viewHandleIsFresh(arena, *views, cell, *ends))
        return nullptr;
    }
    made.witnessed =
        !made.view && arena.linked(cell, dims.epoch, DimVector::POS);
    kept->cells[at] = std::move(made);
  }
  copy.settleLater(kept);
  return kept;
}

std::optional<std::size_t> CellCopy::unchanged(const CellRef cell) {
  auto &arena = core_.arena();
  if (!kept_.writes) {
    kept_.writes = arena.watchWrites();
    kept_.read   = kept_.writes->end();
    kept_.current.assign(kept_.current.size(), false);
    return std::nullopt;
  }
  const auto &writes = *kept_.writes;
  if (kept_.read < writes.dropped)
    kept_.current.assign(kept_.current.size(), false);
  else
    for (std::size_t at = kept_.read - writes.dropped; at < writes.cells.size();
         ++at)
      if (const auto known = kept_.latest.find(writes.cells[at]);
          known != kept_.latest.end())
        kept_.current[kept_.cells[known->second].group] = false;
  kept_.read       = writes.end();
  const auto known = kept_.latest.find(cell);
  if (known == kept_.latest.end()) return std::nullopt;
  const auto &then = kept_.cells[known->second];
  if (!kept_.current[then.group] || then.epoch != arena.epochOfCell(cell))
    return std::nullopt;
  return known->second;
}

bool CellCopy::run() {
  auto &arena = core_.arena();
  for (std::size_t at = 0; at < cells_.size(); ++at) {
    arena.consumeWork();
    const CellRef cell = cells_[at].was;
    KeptCells::Cell made{.was = cell, .epoch = cells_[at].epoch};
    if (arena.linked(cell, core_.dims().dims, DimVector::NEG)) {
      made.dimension = arena.textOf(cell);
      cells_[at]     = std::move(made);
      continue;
    }
    if (isStructured(core_, cell)) {
      auto term = TermCopy{vm_, core_, since_, *this}.of(cell);
      if (!term) return false;
      settleLater(term);
      made.term = std::move(term);
    } else if (const auto named = core_.referenceTarget(cell);
               named && arena.contains(*named) && madeSince(since_, *named)) {
      made.names = add(*named);
    } else {
      made.value = core_.render(cell);
    }
    links_.of(cell, inRank_[at], [&](const zigzag::DimLink &link) {
      for (const auto dir : {DimVector::POS, DimVector::NEG})
        if (const auto next = link.neighbor(dir); next) {
          KeptCells::Link kept{.dim = link.dim, .dir = dir, .to = *next};
          if (madeSince(since_, link.dim)) kept.name = arena.textOf(link.dim);
          if (goes(*next))
            kept.place = add(*next, link.dim == core_.dims().step);
          made.links.push_back(std::move(kept));
        }
      return true;
    });
    cells_[at] = std::move(made);
  }
  return true;
}

void CellCopy::settle() {
  // A cell an earlier answer held is that one's copy, unless it, or a cell it
  // leads to or is led to from, is not as it was then.
  std::vector<bool> changed(cells_.size());
  std::vector<bool> grouped(cells_.size());
  std::vector<std::size_t> next;
  std::vector<std::vector<std::size_t>> namedBy(cells_.size());
  for (std::size_t at = 0; at < cells_.size(); ++at) {
    if (cells_[at].names) namedBy[*cells_[at].names].push_back(at);
    if (same(cells_[at])) continue;
    changed[at] = true;
    next.push_back(at);
  }
  const auto change = [&](const std::size_t at) {
    if (changed[at]) return;
    changed[at] = true;
    next.push_back(at);
  };
  while (!next.empty()) {
    const auto at = next.back();
    next.pop_back();
    for (const auto &link : cells_[at].links)
      if (link.place) change(*link.place);
    if (cells_[at].names) change(*cells_[at].names);
    for (const auto by : namedBy[at]) change(by);
  }
  settled_.resize(cells_.size());
  for (std::size_t at = 0, place = kept_.cells.size(); at < cells_.size(); ++at)
    settled_[at] = changed[at] ? place++ : kept_.latest.at(cells_[at].was);
  // The copies made now that hang together are one group, and a group of which
  // every cell was looked at again and is the same still stands.
  std::unordered_map<std::size_t, std::size_t> seen;
  for (std::size_t first = 0; first < cells_.size(); ++first) {
    if (!changed[first]) {
      const auto group = kept_.cells[settled_[first]].group;
      if (++seen[group] == kept_.sizes[group]) kept_.current[group] = true;
      continue;
    }
    if (grouped[first]) continue;
    const std::size_t group = kept_.current.size();
    std::size_t size        = 0;
    bool terms              = false;
    const auto join         = [&](const std::size_t at) {
      if (grouped[at]) return;
      grouped[at] = true;
      next.push_back(at);
    };
    join(first);
    while (!next.empty()) {
      const auto at = next.back();
      next.pop_back();
      cells_[at].group = group;
      ++size;
      terms = terms || cells_[at].term;
      for (const auto &link : cells_[at].links)
        if (link.place) join(*link.place);
      if (cells_[at].names) join(*cells_[at].names);
      for (const auto by : namedBy[at]) join(by);
    }
    kept_.current.push_back(!terms);
    kept_.sizes.push_back(size);
  }
  for (std::size_t at = 0; at < cells_.size(); ++at) {
    if (!changed[at]) continue;
    auto &cell = cells_[at];
    if (cell.names) cell.names = settled_[*cell.names];
    for (auto &link : cell.links)
      if (link.place) link.place = settled_[*link.place];
    kept_.latest.insert_or_assign(cell.was, settled_[at]);
    kept_.cells.push_back(std::move(cell));
  }
  for (const auto &term : terms_)
    for (auto &node : term->nodes)
      if (node.linked) node.linked = settled_[*node.linked];
  for (const auto &handle : handles_)
    for (auto &cell : handle->cells)
      if (cell.linked) cell.linked = settled_[*cell.linked];
}

} // namespace

std::optional<std::string_view> handleKind(const VortexCore &core,
                                           const CellRef cell) {
  const auto &arena = core.arena();
  for (const auto &[marker, kind] :
       {std::pair{shapeMarkerDimension, std::string_view{"shape"}},
        std::pair{pathMarkerDimension, std::string_view{"path"}}})
    if (const auto dim = core.findDimension(marker);
        dim && arena.linked(cell, *dim, DimVector::POS) == cell)
      return kind;
  if (const auto views = findViewDimensions(core);
      views && arena.linked(cell, views->marker, DimVector::POS))
    return "view";
  return std::nullopt;
}

bool isStructured(VortexCore &core, const CellRef cell) {
  if (core.vlog().isUnbound(cell)) return true;
  if (!core.arena().linked(cell, core.dims().grab, DimVector::POS))
    return false;
  const auto functor = core.render(cell);
  // A view has the value of the cell it is over, whatever that is.
  return !functor || std::holds_alternative<std::string>(*functor) ||
         handleKind(core, cell);
}

std::optional<CellRef> valueCell(const VortexVM &vm, VortexCore &core,
                                 const CellRef cell) {
  const auto held = vm.settledValue(core.vlog().deref(cell));
  return held ? std::optional{core.vlog().deref(*held)} : std::nullopt;
}

bool hasOwnLinks(const VortexCore &core, const CellRef cell) {
  return OwnLinks{core}.of(cell, false, [](const auto &) { return false; });
}

KeptAnswer keepAnswer(const VortexVM &vm, VortexCore &core, const CellRef root,
                      const zigzag::Mark &since, KeptCells &cells,
                      const bool plain) {
  if (!core.arena().contains(root)) return {};
  const auto held = valueCell(vm, core, root);
  if (!held) return {};
  CellCopy copy{vm, core, since, cells};
  const bool linked = copy.hasLinks(*held);
  if (linked && !madeSince(since, *held)) return {.standing = *held};
  std::optional<std::size_t> place;
  std::shared_ptr<KeptTerm> term;
  if (linked) {
    if (const auto known = copy.unchanged(*held)) return {.linked = known};
    place = copy.add(*held);
  } else if (plain || isStructured(core, *held)) {
    term = TermCopy{vm, core, since, copy}.of(*held);
    if (!term) return {};
    copy.settleLater(term);
  } else {
    return {};
  }
  if (!copy.run()) return {};
  copy.settle();
  if (place) place = copy.settled(*place);
  return {.linked = place, .term = std::move(term)};
}

KeptAnswer keepHeld(const VortexVM &vm, VortexCore &core, const CellRef root,
                    const zigzag::Mark &since, KeptCells &cells) {
  if (auto kept = keepAnswer(vm, core, root, since, cells, true); !kept.empty())
    return kept;
  if (!core.arena().contains(root)) return {};
  CellCopy copy{vm, core, since, cells};
  auto term = TermCopy{vm, core, since, copy}.of(root, true);
  if (!term) return {};
  copy.settleLater(term);
  if (!copy.run()) return {};
  copy.settle();
  return {.term = std::move(term)};
}

namespace {

/// The cell made again for a place in KeptCells.
using CellAt = gleditor::cpp26::function_ref<CellRef(std::size_t)>;

CellRef mintTerm(VortexVM &vm, VortexCore &core, const KeptTerm &kept,
                 CellAt cellAt);

CellRef mintHandle(VortexVM &vm, VortexCore &core, const KeptHandle &kept,
                   const CellAt cellAt) {
  auto &arena = core.arena();
  // Named for the first time by what is kept, they went with it.
  if (std::ranges::any_of(kept.cells, &KeptHandle::Cell::view))
    (void)ensureViewDimensions(core);
  const auto dims = handleDimensions(core, ensureShapeDimensions(core),
                                     ensurePathDimensions(core));
  std::vector<CellRef> made;
  made.reserve(kept.cells.size());
  for (const auto &cell : kept.cells) {
    arena.consumeWork();
    made.push_back(arena.makeCell());
    const bool names = cell.names || cell.linked || cell.dimension ||
                       cell.function || cell.outside.has_value();
    if (!names) core.writeValue(made.back(), 0, std::nullopt, cell.value);
  }
  for (std::size_t at = 0; at < made.size(); ++at) {
    const auto &cell = kept.cells[at];
    if (cell.names)
      core.setReference(made[at], made[*cell.names]);
    else if (cell.linked)
      core.setReference(made[at], cellAt(*cell.linked));
    else if (cell.dimension)
      core.setReference(made[at], core.findOrMintDimension(*cell.dimension));
    else if (cell.function)
      core.setReference(made[at], mintTerm(vm, core, *cell.function, cellAt));
    else if (cell.outside)
      core.setReference(made[at], *cell.outside);
    for (const auto &[dim, to] : cell.links)
      zigzag::expectWritten(
          arena.link(made[at], dims.links[dim], DimVector::POS, made[to]));
    if (cell.witnessed)
      if (const auto box = arena.mintWitness(made[at]))
        zigzag::expectWritten(
            arena.link(made[at], dims.epoch, DimVector::POS, *box));
  }
  // The cell and the shape of a view are there by now.
  for (std::size_t at = 0; at < made.size(); ++at)
    if (kept.cells[at].view)
      recordViewWitnesses(arena, *findViewDimensions(core),
                          std::array{made[at]});
  return made.front();
}

/// @p kept in fresh cells: its root.
CellRef mintTerm(VortexVM &vm, VortexCore &core, const KeptTerm &kept,
                 const CellAt cellAt) {
  auto &arena = core.arena();
  auto vlog   = core.vlog();
  std::vector<std::optional<CellRef>> made(kept.nodes.size());
  std::unordered_map<CellRef, CellRef> variables;
  // What a function captured may lead back to it through a value not evaluated
  // yet, so those are there before anything that names one.
  for (std::size_t at = 0; at < kept.nodes.size(); ++at)
    if (kept.nodes[at].lazy) made[at] = arena.makeScalarCell(lazySuspended);
  // A cell of its own for a part that has one already, as an argument stands
  // in one term.
  const auto position = [&](const std::size_t part) {
    const auto &node = kept.nodes[part];
    if (!node.standing && !node.linked && !node.descriptor && !node.handle &&
        !node.lazy)
      return made[part].value();
    const CellRef variable = vlog.makeVar();
    vlog.bind(variable, made[part].value());
    return variable;
  };
  // Every other part stands after the value it belongs to, so from the last to
  // the first each finds its parts made.
  for (std::size_t at = kept.nodes.size(); at-- > 0;) {
    arena.consumeWork();
    const auto &node = kept.nodes[at];
    if (node.lazy) continue;
    if (node.standing &&
        (!node.value || core.render(*node.standing) == node.value)) {
      made[at] = node.standing;
    } else if (node.linked) {
      made[at] = cellAt(*node.linked);
    } else if (node.handle) {
      made[at] = mintHandle(vm, core, *node.handle, cellAt);
    } else if (node.descriptor) {
      std::vector<std::vector<CellRef>> captures;
      auto part = node.args.begin();
      for (const std::size_t count : node.streams) {
        auto &stream = captures.emplace_back();
        for (std::size_t i = 0; i < count; ++i)
          stream.push_back(made[*part++].value());
      }
      const auto closure = vm.makeClosureValue(*node.descriptor, captures);
      if (!closure)
        throw std::runtime_error("a kept function cannot be made again: " +
                                 closure.error().message);
      made[at] = *closure;
    } else if (node.reference) {
      made[at] = arena.makeCell();
      core.setReference(*made[at], made[node.args.front()].value());
    } else if (!node.value) {
      auto known = variables.find(node.variable.value());
      if (known == variables.end())
        known = variables.emplace(*node.variable, vlog.makeVar()).first;
      made[at] = known->second;
    } else if (node.args.empty()) {
      made[at] = arena.makeCell();
      core.writeValue(*made[at], 0, std::nullopt, *node.value);
      if (node.string) markString(core, *made[at]);
    } else {
      std::vector<zigzag::Argument> args;
      args.reserve(node.args.size());
      for (std::size_t i = 0; i < node.args.size(); ++i) {
        zigzag::Argument argument{.value = position(node.args[i]), .name = {}};
        if (i < node.fields.size() && node.fields[i])
          argument.name = *node.fields[i];
        args.push_back(argument);
      }
      const auto *functor = std::get_if<std::string>(&*node.value);
      const auto record   = vlog.makeRecord(
          functor != nullptr ? std::string_view{*functor} : std::string_view{},
          std::span<const zigzag::Argument>{args});
      if (!record) throw std::runtime_error("a kept term cannot be made again");
      made[at] = *record;
      if (functor == nullptr)
        core.writeValue(*made[at], 0, std::nullopt, *node.value);
    }
  }
  for (std::size_t at = 0; at < kept.nodes.size(); ++at)
    if (kept.nodes[at].lazy)
      vm.linkLazyCode(made[at].value(),
                      made[kept.nodes[at].args.front()].value());
  return made.front().value();
}

} // namespace

std::vector<CellRef> mintCells(VortexVM &vm, VortexCore &core,
                               const KeptCells &kept) {
  auto &arena = core.arena();
  std::vector<std::optional<CellRef>> made(kept.cells.size());
  for (std::size_t at = 0; at < made.size(); ++at) {
    arena.consumeWork();
    const auto &cell = kept.cells[at];
    if (cell.dimension) {
      made[at] = core.findOrMintDimension(*cell.dimension);
    } else if (!cell.term) {
      made[at] = arena.makeCell();
      if (cell.value) core.writeValue(*made[at], 0, std::nullopt, *cell.value);
    }
  }
  // The cell a view is over may be a term as well, which is then made first.
  std::vector<bool> begun(made.size());
  const auto cellAt = [&](this const auto &self,
                          const std::size_t at) -> CellRef {
    if (made[at]) return *made[at];
    if (begun[at])
      throw std::runtime_error("a kept view that is part of the term it is "
                               "over cannot be made again");
    begun[at]            = true;
    const CellRef minted = mintTerm(vm, core, *kept.cells[at].term, self);
    made[at]             = minted;
    return minted;
  };
  std::vector<CellRef> placed;
  placed.reserve(made.size());
  for (std::size_t at = 0; at < made.size(); ++at) placed.push_back(cellAt(at));
  for (std::size_t at = 0; at < made.size(); ++at) {
    arena.consumeWork();
    const auto &cell = kept.cells[at];
    if (cell.names) core.setReference(placed[at], placed[*cell.names]);
    for (const auto &link : cell.links) {
      const auto dim =
          link.name.empty() ? link.dim : core.findOrMintDimension(link.name);
      if (link.place) {
        if (link.dir == DimVector::POS)
          zigzag::expectWritten(
              arena.link(placed[at], dim, DimVector::POS, placed[*link.place]));
        continue;
      }
      // The call's change to a cell that stands is undone, so its end is free
      // unless it had a link there before, or a copy for another answer took
      // it.
      const auto back =
          link.dir == DimVector::POS ? DimVector::NEG : DimVector::POS;
      if (arena.contains(link.to) && !arena.linked(link.to, dim, back))
        zigzag::expectWritten(arena.link(placed[at], dim, link.dir, link.to));
    }
  }
  return placed;
}

CellRef mintAnswer(VortexVM &vm, VortexCore &core, const KeptAnswer &kept,
                   const std::span<const CellRef> cells) {
  if (kept.linked) return cells[*kept.linked];
  if (kept.standing) return *kept.standing;
  return mintTerm(vm, core, *kept.term,
                  [cells](const std::size_t at) { return cells[at]; });
}

} // namespace zigzag::vortex
