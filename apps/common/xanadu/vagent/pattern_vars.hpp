#pragma once

// A pattern's logic variable as a Vlog variable cell, not as `?name` text.
// A variable is a cell on the d.vars rank (zigzag::Vlog::makeVar); its name,
// when it has one, is a display cell on d.var-name (Vlog::nameVar). The name
// is never consulted to decide that a cell is a variable: a constant whose
// text begins with `?` is an ordinary atom. d.name is not used for the name
// because a record's field name already rides there on the argument cell.
//
// vagent's own keyed records live on d.record-key (records.hpp), so membership
// of d.vars means "variable" for every cell a pattern can reach.

#include "common/xanadu/vortex/vortex_core.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"
#include "common/xanadu/zigzag/vlog.hpp"

#include <map>
#include <optional>
#include <string>
#include <string_view>

namespace xanadu::vagent {

struct PatternVars {
  zigzag::Vlog vlog;

  /// Resolve once before any mark is taken: a dimension minted under a live
  /// mark rolls back with it. VortexCore::vlog() holds every dimension.
  [[nodiscard]] static PatternVars over(zigzag::vortex::VortexCore &core) {
    return PatternVars{.vlog = core.vlog()};
  }

  /// A fresh variable; @p name empty means a wildcard that captures nothing.
  [[nodiscard]] zigzag::CellRef make(std::string_view name) {
    const auto cell = vlog.makeVar();
    if (!name.empty()) vlog.nameVar(cell, name);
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
    return vlog.nameOfVar(var);
  }
};

/// A pattern's named variables by name, so one name is one variable.
using PatternScope = std::map<std::string, zigzag::CellRef, std::less<>>;

} // namespace xanadu::vagent
