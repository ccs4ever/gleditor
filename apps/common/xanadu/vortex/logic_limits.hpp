/**
 * @file logic_limits.hpp
 * @brief The bounds of one logic solve (vprolog and the Vlog runtime), as data
 *        a host sets: the struct, its `system://settings` rows and nothing
 *        else (design/projects/limits-as-settings.md §1.3).
 *
 * Standard library only (limit_row.hpp and limit_keys.hpp are too), so the
 * stdlib header that holds a `LogicLimits` and the compile step that reads it
 * share one definition. Each default is the member initialiser, and the seeded
 * row reads it back from there.
 */
#ifndef COMMON_XANADU_VORTEX_LOGIC_LIMITS_HPP
#define COMMON_XANADU_VORTEX_LOGIC_LIMITS_HPP

#include <array>
#include <cstddef>
#include <cstdint>

#include "common/xanadu/limit_row.hpp"
#include "common/xanadu/vortex/limit_keys.hpp"

namespace zigzag::vortex {

/// The widest arity either arity row may be set to: the opcode operand
/// ceiling (design/projects/limits-as-settings.md §1.0), which a relation
/// call's arguments ride on. Neither arity sizes a table; each only bounds a
/// lookup loop, so this is the layout's limit, not a measured one.
inline constexpr std::int64_t kMaxRelationArityCeiling = 255;

/// The limits of one logic solve. The cycle default is large because a
/// recursive search over a few thousand facts needs more than the 100000 the
/// VM runs with by default.
struct LogicLimits {
  /// VM steps one solve may spend.
  std::size_t maxCycles{10'000'000};
  /// Simultaneously active solve frames. A runaway recursion is bounded by the
  /// cycle budget; this only keeps its frame stack from exhausting memory
  /// first.
  std::size_t maxFrameDepth{1'000'000};
  /// Locals in one clause frame (the descriptor holds twice that). All of a
  /// predicate's clauses share one frame, so a fact table of thousands of
  /// clauses puts thousands of locals in it.
  std::size_t maxLocalsPerFrame{65'536};
  /// Solutions one solve returns when its caller names no count.
  std::size_t maxSolutions{100};
  /// The widest provider arity the relation scan looks for. The widest
  /// relation today is vortex_param/5.
  std::size_t maxProviderArity{5};
  /// The widest arity a wrong-arity call is checked against, so a relation
  /// called with the wrong number of arguments is named, not failed quietly.
  std::size_t maxRelationArity{8};

  /// Descriptor records one clause frame may hold: two per local.
  [[nodiscard]] constexpr std::size_t maxDescriptorRecords() const noexcept {
    return 2 * maxLocalsPerFrame;
  }

  bool operator==(const LogicLimits &) const = default;
};

/// The `LogicLimits` settings, in the order they are seeded.
inline constexpr std::array kLogicLimitRows{
    xanadu::limitRow<&LogicLimits::maxCycles>(
        limit_key::kLogicMaxCycles, "VM steps",
        "VM cycles one vprolog or Vlog solve may spend before it stops with "
        "a budget error rather than returning a partial answer set"),
    xanadu::limitRow<&LogicLimits::maxFrameDepth>(
        limit_key::kLogicMaxFrameDepth, "frames",
        "solve frames that may be active at once in one logic solve",
        "each is a heap record, so a runaway recursion costs memory before "
        "the cycle budget stops it"),
    xanadu::limitRow<&LogicLimits::maxLocalsPerFrame>(
        limit_key::kLogicMaxLocals, "locals",
        "locals in one clause frame of a logic solve (its descriptor holds "
        "twice as many records)",
        "a predicate's clauses share one frame, so a large fact table needs "
        "many"),
    xanadu::limitRow<&LogicLimits::maxSolutions>(
        limit_key::kLogicMaxSolutions, "solutions",
        "solutions one vprolog or Vlog solve returns when the caller names "
        "no count; the vprolog -m flag overrides it"),
    xanadu::limitRow<&LogicLimits::maxProviderArity>(
        limit_key::kLogicMaxProviderArity, "arguments",
        "the widest arity the relation scan looks for a built-in relation "
        "provider at",
        "no table is sized by it; a provider of a wider arity is not found",
        xanadu::LimitBounds{.min = 1, .max = kMaxRelationArityCeiling}),
    xanadu::limitRow<&LogicLimits::maxRelationArity>(
        limit_key::kLogicMaxRelationArity, "arguments",
        "the widest arity a call to a built-in relation is checked against, "
        "so a call with the wrong number of arguments is named, not failed "
        "quietly",
        "no table is sized by it; one lookup per arity per call",
        xanadu::LimitBounds{.min = 1, .max = kMaxRelationArityCeiling}),
};

} // namespace zigzag::vortex

#endif // COMMON_XANADU_VORTEX_LOGIC_LIMITS_HPP
