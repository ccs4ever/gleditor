#pragma once

// A pattern's logic variable as a Vlog variable cell, not as `?name` text.
// A variable is a cell on the d.vars rank (zigzag::Vlog::makeVar); its name,
// when it has one, is a display cell on d.pattern-name. The name is never
// consulted to decide that a cell is a variable: a constant whose text begins
// with `?` is an ordinary atom. d.name is not used for the name because a
// record's field name already rides there on the argument cell.

#include "common/xanadu/vortex/vortex_core.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"
#include "common/xanadu/zigzag/vlog.hpp"

#include <map>
#include <optional>
#include <string>
#include <string_view>

namespace xanadu::vagent {

inline constexpr std::string_view kPatternNameDimName = "d.pattern-name";

struct PatternVars {
  zigzag::Vlog vlog;
  zigzag::DimRef nameDim{zigzag::noCell};

  /// Resolve once before any mark is taken: a dimension minted under a live
  /// mark rolls back with it.
  [[nodiscard]] static PatternVars over(zigzag::vortex::VortexCore &core) {
    const auto &dims = core.dims();
    return PatternVars{.vlog = zigzag::Vlog{.m     = core.arena(),
                                            .clone = dims.clone,
                                            .grab  = dims.grab,
                                            .step  = dims.step,
                                            .vars  = dims.vars},
                       .nameDim =
                           core.findOrMintDimension(kPatternNameDimName)};
  }

  /// A fresh variable; @p name empty means a wildcard that captures nothing.
  [[nodiscard]] zigzag::CellRef make(std::string_view name) {
    auto &arena     = vlog.m;
    const auto cell = vlog.makeVar();
    if (!name.empty())
      zigzag::expectWritten(arena.link(cell, nameDim, zigzag::Posward,
                                       arena.makeCell(std::string{name})));
    return cell;
  }

  /// Rank membership, deliberately not a dereference: a variable that has
  /// been bound is still a variable node of its pattern.
  [[nodiscard]] bool isVar(zigzag::CellRef cell) const noexcept {
    return vlog.m.linked(cell, vlog.vars, zigzag::DimVector::NEG).has_value() ||
           vlog.m.linked(cell, vlog.vars, zigzag::DimVector::POS).has_value();
  }

  /// The display name; absent for a wildcard.
  [[nodiscard]] std::optional<std::string> nameOf(zigzag::CellRef var) const {
    if (const auto name = vlog.m.linked(var, nameDim, zigzag::Posward))
      return std::string{vlog.m.textOf(*name)};
    return std::nullopt;
  }
};

/// A pattern's named variables by name, so one name is one variable.
using PatternScope = std::map<std::string, zigzag::CellRef, std::less<>>;

} // namespace xanadu::vagent
