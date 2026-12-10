/**
 * @file logic_relations_internal.hpp
 * @brief Internal definitions shared between logic_relations.cpp and
 * logic_relations_arena.cpp (Cards P3 and P4).
 */
#ifndef COMMON_XANADU_VORTEX_LOGIC_RELATIONS_INTERNAL_HPP
#define COMMON_XANADU_VORTEX_LOGIC_RELATIONS_INTERNAL_HPP

#include <algorithm>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>

#include "common/xanadu/vortex/logic_compile.hpp"
#include "common/xanadu/vortex/vortex_core.hpp"
#include "common/xanadu/vortex/vortex_stdlib.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"

namespace zigzag::vortex::logic {

/// What a relation accepts for a bound argument. A variable is always
/// accepted: it is the generative mode.
enum class ArgKind : std::uint8_t {
  Any,     ///< no constraint (a value the relation only unifies)
  Atom,    ///< a name or text
  Integer, ///< a step or slot index: data
  Cell,    ///< a reference to a cell (an OpHandle), never an integer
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
                           std::span<const ArgKind> kinds,
                           std::span<const CellRef> arguments) {
  for (std::size_t i = 0; i < kinds.size() && i < arguments.size(); ++i) {
    if (kinds[i] == ArgKind::Any) continue;
    const auto bound = stdlib.deref(arguments[i]);
    if (!bound || stdlib.isVar(*bound)) continue;
    const bool integer = arena.valueKindOf(*bound) == xanadu::ValueKind::Int64;
    const bool cell    = arena.handleTarget(*bound).has_value();
    const bool textual = arena.valueKindOf(*bound) == xanadu::ValueKind::None &&
                         stdlib.argumentsOf(*bound).empty();
    if (kinds[i] == ArgKind::Integer ? integer
        : kinds[i] == ArgKind::Cell  ? cell
                                     : textual)
      continue;
    throw RelationError("type error: " + key.display() + " argument " +
                        std::to_string(i + 1) + " must be " +
                        (kinds[i] == ArgKind::Integer ? "an integer"
                         : kinds[i] == ArgKind::Cell  ? "a cell reference"
                                                      : "an atom") +
                        ", found " + stdlib.renderTerm(*bound).value_or("?"));
  }
}

/// The cell a reference argument names, when the arena holds it. An integer
/// never names a cell: checkArguments refuses one before a provider runs, and a
/// reference to a cell the arena has lost (an OpHandle whose target is gone)
/// names nothing.
inline std::optional<CellRef>
cellRefArgument(const zigzag::ArenaManifold &arena, const CellRef argument) {
  const auto target = arena.handleTarget(argument);
  return target && arena.contains(*target) ? target : std::nullopt;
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
