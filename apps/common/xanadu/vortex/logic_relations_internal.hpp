/**
 * @file logic_relations_internal.hpp
 * @brief Internal definitions shared between logic_relations.cpp and
 * logic_relations_arena.cpp (Cards P3 and P4).
 */
#ifndef COMMON_XANADU_VORTEX_LOGIC_RELATIONS_INTERNAL_HPP
#define COMMON_XANADU_VORTEX_LOGIC_RELATIONS_INTERNAL_HPP

#include <algorithm>
#include <array>
#include <cstdint>
#include <limits>
#include <optional>
#include <ranges>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>

#include "common/xanadu/vortex/logic_compile.hpp"
#include "common/xanadu/vortex/vortex_core.hpp"
#include "common/xanadu/vortex/vortex_stdlib.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"
#include "common/xanadu/zigzag/cell_views.hpp"

namespace zigzag::vortex::logic {

/// The cell a reference argument names, when the arena holds it. An integer
/// never names a cell: checkArguments refuses one before a provider runs, and a
/// reference to a cell the arena has lost (an OpHandle whose target is gone)
/// names nothing.
inline std::optional<CellRef>
cellRefArgument(const zigzag::ArenaManifold &arena, const CellRef argument) {
  const auto target = arena.handleTarget(argument);
  return target && arena.contains(*target) ? target : std::nullopt;
}

/// What a relation accepts for a bound argument. A variable is always
/// accepted: it is the generative mode.
enum class ArgKind : std::uint8_t {
  Any,       ///< no constraint (a value the relation only unifies)
  Atom,      ///< a name or text
  Integer,   ///< a step or slot index: data
  Cell,      ///< a reference to a cell (an OpHandle), never an integer
  Dimension, ///< a reference to a cell on the d.dims rank
  Role,      ///< a reference to one of the provider's own d.role cells
};

/// The roles the logic relations answer in place of a word. Internal: a role
/// is told apart by its cell, and its spelling exists only as that cell's text
/// (roleName), the single place a query-visible name is written.
enum class RelationRole : std::uint8_t {
  Precondition,
  Postcondition,
  Input,
  Output,
};

inline constexpr std::array<RelationRole, 4> kAllRelationRoles{
    RelationRole::Precondition, RelationRole::Postcondition,
    RelationRole::Input, RelationRole::Output};

[[nodiscard]] constexpr std::string_view
roleName(const RelationRole role) noexcept {
  switch (role) {
  case RelationRole::Precondition:
    return "precondition";
  case RelationRole::Postcondition:
    return "postcondition";
  case RelationRole::Input:
    return "input";
  case RelationRole::Output:
    return "output";
  }
  return {};
}

/// The role cells of one solve: a rank along d.role, one cell per role, minted
/// on first use. They are ordinary arena cells, so a role is compared by the
/// cell it names and two cells with the same text are two roles. Minted per
/// solve because the arena a solve's marks release takes them with it.
class RoleCells {
public:
  /// Forgets the cells of an earlier solve.
  RoleCells *reset() noexcept {
    cells_.fill(std::nullopt);
    return this;
  }

  [[nodiscard]] CellRef cellOf(VortexCore &core, const RelationRole role) {
    if (!cells_[index(role)]) mintAll(core);
    return *cells_[index(role)];
  }

  /// The role @p target is, among @p allowed, when it is one of this solve's
  /// role cells; nullopt otherwise, including before any was minted.
  [[nodiscard]] std::optional<RelationRole>
  roleOf(const CellRef target,
         const std::span<const RelationRole> allowed) const noexcept {
    for (const RelationRole role : allowed)
      if (cells_[index(role)] && *cells_[index(role)] == target) return role;
    return std::nullopt;
  }

private:
  static constexpr std::size_t index(const RelationRole role) noexcept {
    return static_cast<std::size_t>(role);
  }

  void mintAll(VortexCore &core) {
    auto &arena = core.arena();
    std::optional<CellRef> previous;
    for (const RelationRole role : kAllRelationRoles) {
      const CellRef cell = arena.makeCell(std::string(roleName(role)));
      if (previous)
        zigzag::expectWritten(
            arena.link(*previous, core.dims().role, DimVector::POS, cell));
      cells_[index(role)] = cell;
      previous            = cell;
    }
  }

  std::array<std::optional<CellRef>, 4> cells_{};
};

/// A bound argument of the wrong type. The relation adapter turns it into the
/// query's error, as the arithmetic builtins do for a non-number.
class RelationError : public std::runtime_error {
public:
  using std::runtime_error::runtime_error;
};

/// Base class for relation providers that need access to VortexCore.
class CoreBoundProvider : public RelationProvider {
public:
  void bindCore(VortexCore *c) noexcept { core_ = c; }

  /// Fixes the cells an unbound-argument scan may visit for one solve: the
  /// dense arena indices in [@p scanBegin, @p scanEnd). The beginning is where
  /// the engine's own bootstrap cells (dimensions, std modules, stdlib
  /// clauses) stop; the end is the cell count when the solve started, so cells
  /// the query itself mints (terms, compiled ops, frames) are never visited
  /// and a growing arena cannot change what an iteration yields.
  void bindScan(std::size_t scanBegin, std::size_t scanEnd) noexcept {
    scanBegin_ = scanBegin;
    scanEnd_   = scanEnd;
  }

  /// Called once as a solve begins, before its query is lowered: a provider
  /// drops whatever it cached from the store or arena of an earlier solve.
  virtual void beginSolve() {}

  /// Types of the arguments in position order; empty means unchecked.
  [[nodiscard]] virtual std::span<const ArgKind> signature() const noexcept {
    return {};
  }

  /// Whether @p target, the cell a bound reference names, is what an argument
  /// of @p kind asks for. Only the kinds that name a cell by what it is
  /// (Dimension, Role) are asked.
  [[nodiscard]] virtual bool accepts(const ArgKind kind,
                                     const CellRef target) const {
    if (kind != ArgKind::Dimension || !core_) return false;
    const auto &arena = core_->arena();
    return std::ranges::any_of(
        zigzag::rank(arena, core_->dims().dims, core_->dims().dims),
        [&](const CellRef dim) { return dim == target; });
  }

  /// The cell an atom written in a query's source names for an argument of
  /// @p kind: resolving a name is source parsing and happens once, as the
  /// goal is lowered, never as the relation runs. nullopt when nothing is
  /// called that.
  [[nodiscard]] virtual std::optional<CellRef>
  resolveName(const ArgKind kind, const std::string_view name) {
    if (kind != ArgKind::Dimension || !core_) return std::nullopt;
    const auto dim = core_->findDimension(name);
    return dim ? core_->arena().makeReference(*dim) : std::nullopt;
  }

protected:
  [[nodiscard]] std::size_t scanBegin() const noexcept {
    return std::max<std::size_t>(1, scanBegin_);
  }
  [[nodiscard]] std::size_t scanEnd() const noexcept { return scanEnd_; }

  VortexCore *core_{nullptr};

private:
  std::size_t scanBegin_{0};
  std::size_t scanEnd_{0};
};

/// Raises RelationError for the first bound argument whose type @p kinds
/// refuses. A variable passes (generative mode); a wrong type is an ISO type
/// error naming the relation, the position and the offending term, never a
/// silent failure.
inline void checkArguments(const VortexStdLib &stdlib,
                           const zigzag::ArenaManifold &arena,
                           const PredicateKey &key,
                           const CoreBoundProvider &provider,
                           std::span<const CellRef> arguments) {
  const auto kinds = provider.signature();
  for (std::size_t i = 0; i < kinds.size() && i < arguments.size(); ++i) {
    if (kinds[i] == ArgKind::Any) continue;
    const auto bound = stdlib.deref(arguments[i]);
    if (!bound || stdlib.isVar(*bound)) continue;
    const bool integer = arena.valueKindOf(*bound) == xanadu::ValueKind::Int64;
    const bool cell    = arena.handleTarget(*bound).has_value();
    const bool textual = arena.valueKindOf(*bound) == xanadu::ValueKind::None &&
                         stdlib.argumentsOf(*bound).empty();
    const auto named = cellRefArgument(arena, *bound);
    const bool matches =
        kinds[i] == ArgKind::Integer ? integer
        : kinds[i] == ArgKind::Cell  ? cell
        : kinds[i] == ArgKind::Dimension || kinds[i] == ArgKind::Role
            ? named && provider.accepts(kinds[i], *named)
            : textual;
    if (matches) continue;
    throw RelationError("type error: " + key.display() + " argument " +
                        std::to_string(i + 1) + " must be " +
                        (kinds[i] == ArgKind::Integer     ? "an integer"
                         : kinds[i] == ArgKind::Cell      ? "a cell reference"
                         : kinds[i] == ArgKind::Dimension ? "a dimension cell"
                         : kinds[i] == ArgKind::Role      ? "a role cell"
                                                          : "an atom") +
                        ", found " + stdlib.renderTerm(*bound).value_or("?"));
  }
}

/// A fresh reference cell naming @p target, the form an answer carries a cell
/// in. @p target is a cell the provider just read from the arena, so a refusal
/// is a broken invariant and not a case to answer around.
inline CellRef referenceTo(zigzag::ArenaManifold &arena, const CellRef target) {
  const auto reference = arena.makeReference(target);
  if (!reference)
    throw std::logic_error("answer names a cell the arena does not hold");
  return *reference;
}

} // namespace zigzag::vortex::logic

#endif // COMMON_XANADU_VORTEX_LOGIC_RELATIONS_INTERNAL_HPP
