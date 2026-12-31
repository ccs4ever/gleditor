/**
 * @file vlog.hpp
 * @brief Unification over an ArenaManifold: Vlog §4, as a program.
 *
 * The claim design/vlog-logic-extension.md makes is that resolution needs no
 * primitive of its own -- that unification is a program over link, value and
 * cloneMaster, and that a binding is one link rather than an assignment to be
 * undone. This file is that claim, written out, and it is deliberately small
 * because the argument is that there is nothing here.
 *
 * A term is a cell. Its functor is the cell's content; its arguments hang off
 * the Inputs Wing -- first on +d.grab, the rest chained on +d.step -- which is
 * Vortex's ordinary calling convention and not a term representation invented
 * for this. A variable is a cell on the d.vars rank whose clone master carries
 * nothing. A binding is a splice of two d.clone ranks.
 *
 * Nothing here allocates a heap, a trail or a binding environment: the clone
 * ranks *are* the bindings, the arena's mark/release is the undo, and a
 * failed unification leaves its partial bindings for the caller's release() to
 * take away -- which is what Prolog does too, and for the same reason.
 */
#ifndef ZIGZAG_VLOG_HPP
#define ZIGZAG_VLOG_HPP

#include <cstdint>
#include <expected>
#include <initializer_list>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

#include "common/xanadu/zigzag/arena_manifold.hpp"

namespace zigzag {

/// The one structural dimension of the empty list: a nil term is a `[]` cell
/// linked to itself along `d.nil`. Dedicated so ordinary `d.role` marks and
/// user text cannot collide with it.
inline constexpr std::string_view kNilDimension = "d.nil";

/// Why two terms did not unify. The comments in unify() used to be the only
/// record of which of these it was; a caller tracing a failed goal needs it.
enum class UnifyFailure : std::uint8_t {
  ValueMismatch,   ///< both carry typed values, and the kinds or bits differ
  FunctorMismatch, ///< different functors, or different atoms
  ArityMismatch,   ///< same functor, different positional argument counts
  /// Named arguments disagree: a name one side requires is missing from the
  /// other, a closed term's name sets differ, or a term names a field twice
  /// (which no unification can make sense of, so it is refused rather than
  /// matched against whichever copy came first).
  FieldMismatch,
};

/// Why a term could not be built.
enum class TermRefusal : std::uint8_t {
  DuplicateField,   ///< two arguments of one term carry the same field name
  MissingDimension, ///< this Vlog has no d.name dimension to label with
};

/// One argument of a record: a value and, optionally, the field it fills.
struct Argument {
  CellRef value;
  std::optional<std::string_view> name; ///< unset for a positional argument
};

using UnifyResult = std::expected<void, UnifyFailure>;

/**
 * @brief The dimensions unification walks, and the arena it walks in.
 *
 * Held rather than looked up per call: a dimension is an ordinary cell (R2),
 * so there is no compiled-in ordinal to reach for and finding one by name is a
 * rank walk. A resolution engine does this a million times.
 */
struct Vlog {
  /// Every dimension is an argument: an omitted rank would silently disable
  /// binding, argument walking or named-term matching. `name`, `open` and
  /// `varName` are optional because a caller may deliberately build a Vlog
  /// without those term features, but when present they are real dimensions.
  Vlog(ArenaManifold &arena, DimRef cloneDim, DimRef grabDim, DimRef stepDim,
       DimRef varsDim, std::optional<DimRef> nameDim,
       std::optional<DimRef> openDim, std::optional<DimRef> varNameDim,
       DimRef nilDimValue)
      : m(arena), clone(cloneDim), grab(grabDim), step(stepDim), vars(varsDim),
        name(nameDim), open(openDim), varName(varNameDim), nilDim(nilDimValue) {
    if (clone == noCell || grab == noCell || step == noCell || vars == noCell ||
        nilDim == noCell)
      throw std::invalid_argument(
          "Vlog requires clone, grab, step, vars and nil dimensions");
    if ((name && *name == noCell) || (open && *open == noCell) ||
        (varName && *varName == noCell))
      throw std::invalid_argument(
          "Vlog optional dimensions must be present or absent, not noCell");
  }

  ArenaManifold &m;
  DimRef clone; ///< where a binding lives
  DimRef grab;  ///< a term's first argument
  DimRef step;  ///< its second and subsequent
  DimRef vars;  ///< the rank that says "these cells are variables"
  /// A field label on an argument cell (+d.name). Unset, a Vlog treats every
  /// argument as positional.
  std::optional<DimRef> name;
  /// The rank of open terms: a term root on it matches a subset of fields.
  /// Unset, no term is open.
  std::optional<DimRef> open;
  /// A variable's display name (+d.var-name). Apart from `name` because an
  /// argument cell that is a variable would otherwise carry two meanings on
  /// one dimension: its field label and its own name.
  std::optional<DimRef> varName;
  /// The structural rank of the empty list. A nil term is the cell `[]` linked
  /// to itself on this rank: a user string "[]" has the same text but no such
  /// link, and a cons tail may therefore be checked without rendering. This
  /// is the dedicated `d.nil` dimension, never the general `d.role`
  /// classification rank: an arbitrary cell with only a role self-link is not
  /// nil. The core passes its stable d.nil; Vlog::over() ensures the same
  /// named dimension for standalone use.
  DimRef nilDim;
  /// How an evaluated lazy value names its value (vortex/lazy_value.hpp):
  /// the dimension its memo is on, and the scalar that says it has one. With
  /// it set, deref() reads through such a value, so nothing that walks a term
  /// sees where evaluation was put off. One not evaluated yet is a term of its
  /// own, which only the VM can evaluate.
  struct Lazy {
    DimRef dim;
    std::int64_t done;
  };
  std::optional<Lazy> lazy{std::nullopt};

  /// Mint the seven dimensions in @p arena in their canonical order and answer
  /// a Vlog over it.
  [[nodiscard]] static Vlog over(ArenaManifold &arena);

  // -- terms ------------------------------------------------------------------

  /// A fresh unbound variable: a bare cell on the d.vars rank.
  CellRef makeVar();

  /// A term whose functor reads as @p functor and whose arguments are @p args,
  /// chained on the Inputs Wing. The structural nil `[]` is the one zero-
  /// argument term that carries the nil role marker; a string cell "[]" does
  /// not.
  CellRef makeTerm(std::string_view functor,
                   std::initializer_list<CellRef> args);
  CellRef makeTerm(std::string_view functor, std::span<const CellRef> args);

  /// A fresh structural nil: a cell reading `[]` linked to itself on nilRole.
  /// Cons-list constructors use this as their tail instead of the canonical
  /// VM empty cell, which belongs to one arena's epoch.
  [[nodiscard]] CellRef makeNil();
  /// Whether @p ref dereferences to the structural nil. A bare cell reading
  /// `[]` is not nil.
  [[nodiscard]] bool isNil(CellRef ref) const noexcept;

  /// A term whose arguments may be named. A named argument is an argument
  /// cell carrying a +d.name link to a cell reading the field; the shape of
  /// the term (grab, then step) is exactly makeTerm's. Refused, building
  /// nothing, when two arguments carry one name.
  std::expected<CellRef, TermRefusal>
  makeRecord(std::string_view functor, std::span<const Argument> args);
  std::expected<CellRef, TermRefusal>
  makeRecord(std::string_view functor, std::initializer_list<Argument> args);

  /// Put @p term on the d.open rank, so it matches by the names it lists
  /// and ignores the other side's extras. Chains. Openness is membership of a
  /// rank, as variablehood is, so it is something the manifold can be asked.
  Vlog *markOpen(CellRef term);
  [[nodiscard]] bool isOpen(CellRef term) const noexcept;

  /// Give @p var its display name, on d.var-name. Chains.
  Vlog *nameVar(CellRef var, std::string_view displayName);
  /// The display name @p var carries, if it carries one.
  [[nodiscard]] std::optional<std::string> nameOfVar(CellRef var) const;

  /// @p ref's arguments, in order. Empty for an atom or a number.
  [[nodiscard]] std::vector<CellRef> argumentsOf(CellRef ref) const;

  /// The field name argument cell @p arg carries, if it carries one.
  [[nodiscard]] std::optional<std::string> fieldNameOf(CellRef arg) const;

  /// The argument of @p term that fills field @p field, if it has one. The one
  /// definition of "a term's field named X": argumentsOf() filtered by
  /// fieldNameOf(), so a reader and unify() agree on what a name selects.
  [[nodiscard]] std::optional<CellRef> fieldOf(CellRef term,
                                               std::string_view field) const;

  /// The unbound variables of @p term in order of first appearance, each
  /// once. Bound variables are followed, not reported; a cyclic term is
  /// walked once.
  [[nodiscard]] std::vector<CellRef> variablesOf(CellRef term) const;

  // -- the two questions §3 turns on -----------------------------------------

  /// Vlog's `deref`, which is cloneMaster and was already there. Total: a
  /// cell the arena cannot reach dereferences to itself, as a term with no
  /// bindings does. A lazy value already evaluated is its value.
  [[nodiscard]] CellRef deref(CellRef ref) const noexcept {
    const CellRef master = m.cloneMaster(ref, clone).value_or(ref);
    return lazy ? settled(master) : master;
  }

  /// Whether @p ref is an unbound variable.
  ///
  /// §3.2: membership of the d.vars rank *and* an empty value, which is what
  /// separates an unbound variable from a bound one -- and the rank membership
  /// is what separates it from the atom `''`. Once bound, deref() answers the
  /// term, which was never minted onto d.vars, so no "bound" marker is ever
  /// written.
  [[nodiscard]] bool isUnbound(CellRef ref) const noexcept;

  // -- §4 ---------------------------------------------------------------------

  /**
   * @brief Unify @p a and @p b, binding variables along the way.
   *
   * Leaves partial bindings behind on failure. That is not a defect: a caller
   * takes a Mark before a head unification and releases it on failure, which
   * is cheaper than unwinding one binding at a time and is the entire reason
   * §5.2 exists.
   *
   * Named arguments (§4.6 of design/vlog-logic-extension.md): arguments
   * that carry a field name match by name, in any order, and the rest match
   * by position. A closed term needs the same names on both sides; an open
   * one needs only its own names present on the other. Names are settled
   * before any argument is unified, so a field mismatch binds nothing.
   *
   * Rational trees by default (§4.4): X = f(X) builds a cycle rather than
   * being refused, because a zzstructure is happy with one and cloneMaster()
   * already guards the walk.
   */
  UnifyResult unify(CellRef a, CellRef b);

  /// One layer of unify over two dereferenced terms, neither an unbound
  /// variable: whether their values, functors and argument names agree, and
  /// the argument pairs still to unify, in the order unify takes them. Binds
  /// nothing. For a unifier that must look at each pair itself before it goes
  /// deeper (UnifyLazy).
  [[nodiscard]] std::expected<std::vector<std::pair<CellRef, CellRef>>,
                              UnifyFailure>
  unifyLayer(CellRef x, CellRef y) const;

  /// Bind the unbound variable @p v to @p t: splice v's clone rank onto the
  /// posward tail of t's, so the combined rank's master is t's master.
  void bind(CellRef v, CellRef t);

  /// The far end of @p from's rank along @p dim, cycle-bounded: on a ring,
  /// the cell before @p from.
  [[nodiscard]] CellRef
  endOfRank(CellRef from, DimRef dim,
            DimVector dir = DimVector::POS) const noexcept;
  [[nodiscard]] CellRef endOfRank(CellRef from,
                                  DirectedDim target) const noexcept {
    return endOfRank(from, target.dim, target.dir);
  }
  [[nodiscard]] CellRef endOfRank(CellRef from, DimRef dim,
                                  bool negward) const noexcept {
    return endOfRank(from, dim, fromNegward(negward));
  }

private:
  /// The value @p master stands for when it is an evaluated lazy value.
  [[nodiscard]] CellRef settled(CellRef master) const noexcept;
  /// Arguments split into the two address spaces unify matches in.
  struct Shape {
    std::vector<CellRef> positional;
    std::vector<std::pair<std::string, CellRef>> named;
  };
  [[nodiscard]] std::expected<Shape, UnifyFailure> shapeOf(CellRef term) const;
  /// What a Bool cell or the atom `true` or `false` says, or nothing for any
  /// other term.
  [[nodiscard]] std::optional<bool> truthOf(CellRef cell) const;
  std::vector<CellRef> chainArguments(CellRef term,
                                      std::span<const CellRef> args,
                                      bool aliasLabelled);
  [[nodiscard]] bool onRank(CellRef cell,
                            std::optional<DimRef> rank) const noexcept;
  void collectVariables(CellRef term, std::vector<CellRef> &out,
                        std::unordered_set<CellRef> &visited) const;
};

} // namespace zigzag

#endif // ZIGZAG_VLOG_HPP
