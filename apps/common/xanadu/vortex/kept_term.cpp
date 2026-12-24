/**
 * @file kept_term.cpp
 * @brief Values that outlive the backtracking that finds the next one.
 */
#include "common/xanadu/vortex/kept_term.hpp"

#include <algorithm>
#include <array>
#include <span>
#include <stdexcept>
#include <unordered_map>

#include "common/xanadu/vortex/closure_witness.hpp"
#include "common/xanadu/vortex/lazy_value.hpp"
#include "common/xanadu/vortex/path_cells.hpp"
#include "common/xanadu/vortex/shape_cells.hpp"

namespace zigzag::vortex {
namespace {

/// Whether backtracking to @p mark releases @p cell.
bool madeSince(const zigzag::Mark &mark, const CellRef cell) {
  return zigzag::isEphemeral(cell) &&
         (cell & ~zigzag::ephemeralBit) >= mark.cellCount;
}

/// The dimensions a shape or a path is made of, in one order, but for the one
/// that names a dimension and the one that holds the epoch.
struct HandleDimensions {
  std::vector<zigzag::DimRef> links;
  /// Their place in `links`, of the edge that names a dimension.
  std::size_t dimension{0};
  zigzag::DimRef epoch{};
};

HandleDimensions handleDimensions(const VortexCore &core,
                                  const ShapeDimensions &shape,
                                  const PathDimensions &path) {
  return {.links     = {shape.dim, core.dims().grab, shape.marker, shape.rule,
                        shape.kind, shape.to, shape.neg, shape.bidir, shape.dir,
                        shape.target, shape.voided, shape.nested, shape.late,
                        shape.via, path.marker, path.step, path.clamp},
          .dimension = 0,
          .epoch     = shape.epoch};
}

std::shared_ptr<const KeptHandle>
copyHandle(VortexCore &core, const CellRef root, const zigzag::Mark &since) {
  const auto &arena = core.arena();
  const auto dims   = handleDimensions(core, ensureShapeDimensions(core),
                                       ensurePathDimensions(core));
  auto kept         = std::make_shared<KeptHandle>();
  std::vector<CellRef> cells{root};
  std::unordered_map<CellRef, std::size_t> places{{root, 0}};
  kept->cells.emplace_back();
  std::vector<bool> namesDimension{false};
  const auto placeOf = [&](const CellRef cell, const bool dimension) {
    const auto [known, fresh] = places.try_emplace(cell, cells.size());
    if (fresh) {
      cells.push_back(cell);
      kept->cells.emplace_back();
      namesDimension.push_back(dimension);
    }
    return known->second;
  };
  for (std::size_t at = 0; at < cells.size(); ++at) {
    arena.consumeWork();
    const CellRef cell = cells[at];
    KeptHandle::Cell made;
    made.value = core.render(cell).value_or(CellValue{Absent{}});
    if (const auto named = core.referenceTarget(cell)) {
      if (namesDimension[at] && arena.contains(*named))
        made.dimension = arena.textOf(*named);
      else if (arena.contains(*named) && madeSince(since, *named))
        made.names = placeOf(*named, false);
      else
        made.outside = *named;
    }
    for (std::size_t dim = 0; dim < dims.links.size(); ++dim)
      if (const auto next = arena.linked(cell, dims.links[dim], DimVector::POS))
        made.links.emplace_back(dim, placeOf(*next, dim == dims.dimension));
    made.witnessed = arena.linked(cell, dims.epoch, DimVector::POS).has_value();
    kept->cells[at] = std::move(made);
  }
  return kept;
}

CellRef mintHandle(VortexCore &core, const KeptHandle &kept) {
  auto &arena     = core.arena();
  const auto dims = handleDimensions(core, ensureShapeDimensions(core),
                                     ensurePathDimensions(core));
  std::vector<CellRef> made;
  made.reserve(kept.cells.size());
  for (const auto &cell : kept.cells) {
    arena.consumeWork();
    made.push_back(arena.makeCell());
    const bool names = cell.names || cell.dimension || cell.outside != noCell;
    if (!names) core.writeValue(made.back(), 0, std::nullopt, cell.value);
  }
  for (std::size_t at = 0; at < made.size(); ++at) {
    const auto &cell = kept.cells[at];
    if (cell.names)
      core.setReference(made[at], made[*cell.names]);
    else if (cell.dimension)
      core.setReference(made[at], core.findOrMintDimension(*cell.dimension));
    else if (cell.outside != noCell)
      core.setReference(made[at], cell.outside);
    for (const auto &[dim, to] : cell.links)
      zigzag::expectWritten(
          arena.link(made[at], dims.links[dim], DimVector::POS, made[to]));
    if (cell.witnessed)
      if (const auto box = arena.mintWitness(made[at]))
        zigzag::expectWritten(
            arena.link(made[at], dims.epoch, DimVector::POS, *box));
  }
  return made.front();
}

/// Copies one value, part after part.
class TermCopy {
public:
  TermCopy(const VortexVM &vm, VortexCore &core, const zigzag::Mark &since)
      : vm_(vm), core_(core), since_(since) {}

  std::shared_ptr<const KeptTerm> of(const CellRef root) {
    const auto first = valueCell(vm_, core_, root);
    if (!first) return nullptr;
    add(*first, false);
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
      if (lazy->state != lazySuspended) return false;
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
      if (madeSince(since_, cell))
        node().handle = copyHandle(core_, cell, since_);
      else
        node().standing = cell;
      return true;
    }
    if (const auto named = core_.referenceTarget(cell);
        named && arena.contains(*named) && madeSince(since_, *named)) {
      node().reference = true;
      return attach(at, *named, captured);
    }
    node().value = core_.render(cell).value_or(CellValue{Absent{}});
    for (const CellRef position : vlog.argumentsOf(cell)) {
      if (!attach(at, position, captured)) return false;
      if (const auto field = vlog.fieldNameOf(position))
        kept_->nodes[node().args.back()].field = std::string{*field};
    }
    return true;
  }

  const VortexVM &vm_;
  VortexCore &core_;
  const zigzag::Mark &since_;
  std::vector<Part> parts_;
  std::unordered_map<CellRef, std::size_t> lazies_;
  std::shared_ptr<KeptTerm> kept_{std::make_shared<KeptTerm>()};
};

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
  return std::nullopt;
}

bool isStructured(VortexCore &core, const CellRef cell) {
  if (core.vlog().isUnbound(cell)) return true;
  if (!core.arena().linked(cell, core.dims().grab, DimVector::POS))
    return false;
  const auto functor = core.render(cell);
  return !functor || std::holds_alternative<std::string>(*functor);
}

std::optional<CellRef> valueCell(const VortexVM &vm, VortexCore &core,
                                 const CellRef cell) {
  const auto held = vm.settledValue(core.vlog().deref(cell));
  return held ? std::optional{core.vlog().deref(*held)} : std::nullopt;
}

std::shared_ptr<const KeptTerm> copyTerm(const VortexVM &vm, VortexCore &core,
                                         const CellRef root,
                                         const zigzag::Mark &since) {
  if (!core.arena().contains(root)) return nullptr;
  return TermCopy(vm, core, since).of(root);
}

std::shared_ptr<const KeptTerm> keepTerm(const VortexVM &vm, VortexCore &core,
                                         const CellRef root,
                                         const zigzag::Mark &since) {
  if (!core.arena().contains(root)) return nullptr;
  const auto held = valueCell(vm, core, root);
  if (!held || !isStructured(core, *held)) return nullptr;
  return copyTerm(vm, core, *held, since);
}

CellRef mintTerm(VortexVM &vm, VortexCore &core, const KeptTerm &kept) {
  auto &arena = core.arena();
  auto vlog   = core.vlog();
  std::vector<CellRef> made(kept.nodes.size(), noCell);
  std::unordered_map<CellRef, CellRef> variables;
  // What a function captured may lead back to it through a value not evaluated
  // yet, so those are there before anything that names one.
  for (std::size_t at = 0; at < kept.nodes.size(); ++at)
    if (kept.nodes[at].lazy) made[at] = arena.makeScalarCell(lazySuspended);
  // A cell of its own for a part that has one already, as an argument stands
  // in one term.
  const auto position = [&](const std::size_t part) {
    const auto &node = kept.nodes[part];
    if (node.standing == noCell && !node.descriptor && !node.handle &&
        !node.lazy)
      return made[part];
    const CellRef variable = vlog.makeVar();
    vlog.bind(variable, made[part]);
    return variable;
  };
  // Every other part stands after the value it belongs to, so from the last to
  // the first each finds its parts made.
  for (std::size_t at = kept.nodes.size(); at-- > 0;) {
    arena.consumeWork();
    const auto &node = kept.nodes[at];
    if (node.lazy) continue;
    if (node.standing != noCell) {
      made[at] = node.standing;
    } else if (node.handle) {
      made[at] = mintHandle(core, *node.handle);
    } else if (node.descriptor) {
      std::vector<std::vector<CellRef>> captures;
      auto part = node.args.begin();
      for (const std::size_t count : node.streams) {
        auto &stream = captures.emplace_back();
        for (std::size_t i = 0; i < count; ++i) stream.push_back(made[*part++]);
      }
      const auto closure = vm.makeClosureValue(*node.descriptor, captures);
      if (!closure)
        throw std::runtime_error("a kept function cannot be made again: " +
                                 closure.error().message);
      made[at] = *closure;
    } else if (node.reference) {
      made[at] = arena.makeCell();
      core.setReference(made[at], made[node.args.front()]);
    } else if (!node.value) {
      const auto [known, fresh] = variables.try_emplace(node.variable, noCell);
      if (fresh) known->second = vlog.makeVar();
      made[at] = known->second;
    } else if (node.args.empty()) {
      made[at] = arena.makeCell();
      core.writeValue(made[at], 0, std::nullopt, *node.value);
    } else {
      std::vector<zigzag::Argument> args;
      args.reserve(node.args.size());
      for (const std::size_t arg : node.args)
        args.push_back(
            {.value = position(arg),
             .name =
                 kept.nodes[arg].field
                     ? std::optional<std::string_view>{*kept.nodes[arg].field}
                     : std::nullopt});
      const auto *functor = std::get_if<std::string>(&*node.value);
      const auto record   = vlog.makeRecord(
          functor != nullptr ? std::string_view{*functor} : std::string_view{},
          std::span<const zigzag::Argument>{args});
      if (!record) throw std::runtime_error("a kept term cannot be made again");
      made[at] = *record;
      if (functor == nullptr)
        core.writeValue(made[at], 0, std::nullopt, *node.value);
    }
  }
  for (std::size_t at = 0; at < kept.nodes.size(); ++at)
    if (kept.nodes[at].lazy)
      zigzag::expectWritten(arena.link(made[at], core.mintThunkDimension(),
                                       DimVector::POS,
                                       made[kept.nodes[at].args.front()]));
  return made.front();
}

} // namespace zigzag::vortex
