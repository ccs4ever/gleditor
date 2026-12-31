#include "common/xanadu/vortex/collapse_lazy.hpp"

#include <variant>

#include "common/xanadu/zigzag/arena_manifold.hpp"

namespace zigzag::vortex {

bool collapseLazy(VortexVM &vm, const CellRef cell) {
  auto &core      = vm.core();
  auto &arena     = core.arena();
  const auto dim  = core.thunkDimension();
  const auto lazy = dim ? vm.lazyCell(cell) : std::nullopt;
  if (!lazy || lazy->cell != cell || !lazy->done()) return false;
  const auto value = vm.settledValue(cell);
  if (!value || *value == cell || !arena.contains(*value)) return false;
  zigzag::expectWritten(arena.link(cell, *dim, DimVector::POS, std::nullopt));
  const bool compound =
      arena.linked(*value, core.dims().grab, DimVector::POS).has_value() ||
      core.vlog().isNil(*value) || *value == core.emptyListCell();
  if (const auto held = core.render(*value);
      !compound && held && !std::holds_alternative<CellReference>(*held)) {
    core.writeValue(cell, 0, std::nullopt, *held);
    return true;
  }
  // As a variable bound to it: the value may be an argument elsewhere, so it
  // cannot take this cell's place on a rank itself.
  zigzag::expectWritten(arena.setValueBits(cell, xanadu::ValueKind::None, 0));
  core.vlog().bind(cell, *value);
  return true;
}

} // namespace zigzag::vortex
