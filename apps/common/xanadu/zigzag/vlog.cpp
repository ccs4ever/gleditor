#include "common/xanadu/zigzag/vlog.hpp"

#include <algorithm>
#include <unordered_set>
#include <vector>

#include "common/xanadu/zigzag/cell_views.hpp"

namespace zigzag {

Vlog Vlog::over(ArenaManifold &arena) {
  const DimRef clone   = arena.makeCell("d.clone");
  const DimRef grab    = arena.makeCell("d.grab");
  const DimRef step    = arena.makeCell("d.step");
  const DimRef vars    = arena.makeCell("d.vars");
  const DimRef name    = arena.makeCell("d.name");
  const DimRef open    = arena.makeCell("d.open");
  const DimRef varName = arena.makeCell("d.var-name");
  const DimRef nilDim  = arena.ensureDimension(kNilDimension);
  return Vlog{arena, clone, grab, step, vars, name, open, varName, nilDim};
}

CellRef Vlog::endOfRank(const CellRef from, const DimRef dim,
                        const DimVector dir) const noexcept {
  return rankTail(m, from, dim, dir);
}

CellRef Vlog::makeVar() {
  const auto var = m.makeCell();
  // Onto the tail of the d.vars rank: variablehood is membership of a rank,
  // not a flag bit, following R12's precedent for dimensions. A rank is
  // already something the manifold can answer questions about; a bit is not.
  zigzag::expectWritten(
      m.link(endOfRank(vars, vars, DimVector::POS), vars, DimVector::POS, var));
  return var;
}

std::vector<CellRef> Vlog::chainArguments(const CellRef term,
                                          const std::span<const CellRef> args,
                                          const bool aliasLabelled) {
  std::optional<CellRef> previous;
  std::vector<CellRef> seen;
  for (const CellRef arg : args) {
    CellRef actualArg = arg;
    // A cell already in a chain, or already used in this one, cannot sit in
    // two places on d.step, so the term gets a clone of it instead. A cell that
    // already carries a field label is aliased for the same reason when the
    // caller is about to label it: the label belongs to the position, not to
    // the cell the position refers to.
    const bool labelled = aliasLabelled && name &&
                          m.linked(arg, *name, DimVector::POS).has_value();
    if (noCell != arg && (labelled || std::ranges::contains(seen, arg) ||
                          m.linked(arg, grab, DimVector::NEG).has_value() ||
                          m.linked(arg, step, DimVector::NEG).has_value() ||
                          m.linked(arg, step, DimVector::POS).has_value())) {
      actualArg = m.makeCell();
      zigzag::expectWritten(m.link(endOfRank(arg, clone, DimVector::POS), clone,
                                   DimVector::POS, actualArg));
    }
    seen.push_back(actualArg);
    if (!previous) {
      zigzag::expectWritten(m.link(term, grab, DimVector::POS, actualArg));
    } else {
      zigzag::expectWritten(m.link(*previous, step, DimVector::POS, actualArg));
    }
    previous = actualArg;
  }
  return seen;
}

CellRef Vlog::makeTerm(const std::string_view functor,
                       const std::span<const CellRef> args) {
  if (functor == "[]" && args.empty()) return makeNil();
  const auto term = m.makeCell(functor);
  chainArguments(term, args, false);
  return term;
}

CellRef Vlog::makeNil() {
  const auto term = m.makeCell("[]");
  zigzag::expectWritten(m.link(term, nilDim, DimVector::POS, term));
  return term;
}

bool Vlog::isNil(const CellRef ref) const noexcept {
  const CellRef cell = deref(ref);
  if (!m.contains(cell)) return false;
  const auto linked = m.linked(cell, nilDim, DimVector::POS);
  if (linked && *linked == cell) return true;
  // A nil can cross an arena/store boundary. The destination may name its
  // nil dimension by a different cell, but the structural marker is the
  // same: a self-link on the dimension named `d.nil`. Match by that
  // structural name, never by the ordinary `d.role` classification rank, so
  // an arbitrary cell with only a role self-link is not nil.
  for (const auto &edge : m.dimensionsOf(cell)) {
    if (edge.pos == cell && m.textOf(edge.dim) == kNilDimension) return true;
  }
  return false;
}

std::expected<CellRef, TermRefusal>
Vlog::makeRecord(const std::string_view functor,
                 const std::span<const Argument> args) {
  std::vector<std::string_view> labels;
  for (const auto &arg : args) {
    if (!arg.name) {
      continue;
    }
    if (!name) {
      return std::unexpected{TermRefusal::MissingDimension};
    }
    // Refused before anything is minted: a refusal must leave the arena as it
    // found it, since there is no undo for a cell nobody linked.
    if (std::ranges::contains(labels, *arg.name)) {
      return std::unexpected{TermRefusal::DuplicateField};
    }
    labels.push_back(*arg.name);
  }
  std::vector<CellRef> values;
  values.reserve(args.size());
  for (const auto &arg : args) {
    values.push_back(arg.value);
  }
  const auto term   = m.makeCell(functor);
  const auto actual = chainArguments(term, values, true);
  for (const auto [arg, cell] : std::views::zip(args, actual)) {
    if (arg.name) {
      zigzag::expectWritten(
          m.link(cell, *name, DimVector::POS, m.makeCell(*arg.name)));
    }
  }
  return term;
}

std::expected<CellRef, TermRefusal>
Vlog::makeRecord(const std::string_view functor,
                 const std::initializer_list<Argument> args) {
  return makeRecord(functor,
                    std::span<const Argument>{args.begin(), args.end()});
}

bool Vlog::onRank(const CellRef cell,
                  const std::optional<DimRef> rank) const noexcept {
  return rank && (m.linked(cell, *rank, DimVector::NEG).has_value() ||
                  m.linked(cell, *rank, DimVector::POS).has_value());
}

Vlog *Vlog::markOpen(const CellRef term) {
  if (open && !isOpen(term)) {
    zigzag::expectWritten(m.link(endOfRank(*open, *open, DimVector::POS), *open,
                                 DimVector::POS, term));
  }
  return this;
}

bool Vlog::isOpen(const CellRef term) const noexcept {
  return onRank(deref(term), open);
}

Vlog *Vlog::nameVar(const CellRef var, const std::string_view displayName) {
  if (varName) {
    zigzag::expectWritten(
        m.link(var, *varName, DimVector::POS, m.makeCell(displayName)));
  }
  return this;
}

std::optional<std::string> Vlog::nameOfVar(const CellRef var) const {
  if (!varName) {
    return std::nullopt;
  }
  const auto label = m.linked(var, *varName, DimVector::POS);
  if (!label || !m.contains(*label)) {
    return std::nullopt;
  }
  return m.textOf(*label);
}

std::optional<std::string> Vlog::fieldNameOf(const CellRef arg) const {
  if (!name) {
    return std::nullopt;
  }
  const auto label = m.linked(arg, *name, DimVector::POS);
  if (!label || !m.contains(*label)) {
    return std::nullopt;
  }
  return m.textOf(*label);
}

CellRef Vlog::makeTerm(const std::string_view functor,
                       const std::initializer_list<CellRef> args) {
  return makeTerm(functor, std::span<const CellRef>{args.begin(), args.end()});
}

std::vector<CellRef> Vlog::argumentsOf(const CellRef ref) const {
  std::vector<CellRef> args;
  // A term's arguments are the d.step rank off its d.grab head. The rank
  // stops on a ring by itself; the contains() check stops a lasso at its
  // first repeat rather than at the traversal bound.
  if (const auto head = m.linked(deref(ref), grab)) {
    for (const auto arg : rank(m, *head, step)) {
      if (std::ranges::contains(args, arg)) {
        break;
      }
      args.push_back(arg);
    }
  }
  return args;
}

std::optional<CellRef> Vlog::fieldOf(const CellRef term,
                                     const std::string_view field) const {
  for (const auto arg : argumentsOf(term)) {
    if (const auto label = fieldNameOf(arg); label && *label == field) {
      return arg;
    }
  }
  return std::nullopt;
}

CellRef Vlog::settled(CellRef master) const noexcept {
  // A value is never lazy itself, so one step is the rule; the bound is for
  // cells a caller linked by hand.
  constexpr int bound = 64;
  for (int turn = 0; turn < bound; ++turn) {
    if (m.asInt64(master) != lazy->done) return master;
    const auto memo = m.linked(master, lazy->dim, DimVector::POS);
    if (!memo || m.linked(*memo, step, DimVector::POS)) return master;
    const auto value = m.handleTarget(*memo);
    if (!value) return master;
    master = m.cloneMaster(*value, clone).value_or(*value);
  }
  return master;
}

bool Vlog::isUnbound(const CellRef ref) const noexcept {
  const auto cell       = deref(ref);
  const bool onVarsRank = m.linked(cell, vars, DimVector::NEG).has_value() ||
                          m.linked(cell, vars, DimVector::POS).has_value();
  return onVarsRank && m.contentOf(cell).empty() &&
         xanadu::ValueKind::None == m.valueKindOf(cell);
}

void Vlog::bind(const CellRef v, const CellRef t) {
  // One link. applyStructure()'s rule -- a link is one edge with two ends, and
  // setting it maintains both -- is what makes this the whole edit rather than
  // three edits and a repair, and a rank tail has no posward neighbour to
  // evict, so there is nothing else to fix up.
  zigzag::expectWritten(m.link(endOfRank(t, clone, DimVector::POS), clone,
                               DimVector::POS,
                               endOfRank(v, clone, DimVector::NEG)));
}

std::expected<Vlog::Shape, UnifyFailure>
Vlog::shapeOf(const CellRef term) const {
  Shape shape;
  for (const auto arg : argumentsOf(term)) {
    auto label = fieldNameOf(arg);
    if (!label) {
      shape.positional.push_back(arg);
      continue;
    }
    if (std::ranges::contains(shape.named, *label,
                              &std::pair<std::string, CellRef>::first)) {
      return std::unexpected{UnifyFailure::FieldMismatch};
    }
    shape.named.emplace_back(std::move(*label), arg);
  }
  return shape;
}

void Vlog::collectVariables(const CellRef term, std::vector<CellRef> &out,
                            std::unordered_set<CellRef> &visited) const {
  const auto cell = deref(term);
  if (!visited.insert(cell).second) {
    return;
  }
  if (isUnbound(cell)) {
    out.push_back(cell);
    return;
  }
  for (const auto arg : argumentsOf(cell)) {
    collectVariables(arg, out, visited);
  }
}

std::vector<CellRef> Vlog::variablesOf(const CellRef term) const {
  std::vector<CellRef> out;
  std::unordered_set<CellRef> visited;
  collectVariables(term, out, visited);
  return out;
}

std::optional<bool> Vlog::truthOf(const CellRef cell) const {
  const auto kind = m.valueKindOf(cell);
  if (xanadu::ValueKind::Bool != kind &&
      (xanadu::ValueKind::None != kind || !argumentsOf(cell).empty()))
    return std::nullopt;
  const auto name = m.textOf(cell);
  if ("true" == name) return true;
  if ("false" == name) return false;
  // A store gives a cell it reads back the kind its text looks like, so "on"
  // and "yes" are of the Boolean kind too, and are still two atoms.
  if (xanadu::ValueKind::Bool == kind && name.empty()) return m.asBool(cell);
  return std::nullopt;
}

std::expected<std::vector<std::pair<CellRef, CellRef>>, UnifyFailure>
Vlog::unifyLayer(const CellRef x, const CellRef y) const {
  using Pairs = std::vector<std::pair<CellRef, CellRef>>;
  // Both bound. Numbers compare as bits and never as text: R6 put the
  // canonical bits in the cell beside the rendering precisely so that a query
  // never has to parse, and every NaN having collapsed to one pattern is what
  // makes the comparison total.
  const auto kind = m.valueKindOf(x);
  // Absent is the lack of a value, so two of them share nothing to agree on:
  // unifying them would assert a fact about two cells that do not exist.
  if (m.holdsAbsent(x) || m.holdsAbsent(y))
    return std::unexpected{UnifyFailure::ValueMismatch};
  if (xanadu::ValueKind::None != kind ||
      xanadu::ValueKind::None != m.valueKindOf(y)) {
    if (kind == m.valueKindOf(y) &&
        m.slot(x)->valueBits == m.slot(y)->valueBits) {
      return Pairs{};
    }
    // A Boolean another language put inside a term is the atom a clause
    // writes it as; without this the two would quietly never match.
    if (const auto truth = truthOf(x); truth && truth == truthOf(y))
      return Pairs{};
    return std::unexpected{UnifyFailure::ValueMismatch};
  }

  if (m.textOf(x) != m.textOf(y)) {
    return std::unexpected{UnifyFailure::FunctorMismatch};
  }

  const auto left = shapeOf(x);
  if (!left) {
    return std::unexpected{left.error()};
  }
  const auto right = shapeOf(y);
  if (!right) {
    return std::unexpected{right.error()};
  }
  if (left->positional.size() != right->positional.size()) {
    return std::unexpected{UnifyFailure::ArityMismatch};
  }

  // Settle which names must be present before binding anything, so a field
  // mismatch leaves no partial bindings for the caller to release. A name
  // missing from the far side is fatal unless the far side is open, which
  // ignores what it was not asked about; two open terms therefore agree on
  // whatever they both name.
  const auto lookup = [](const Shape &shape, const std::string &label) {
    return std::ranges::find(shape.named, label,
                             &std::pair<std::string, CellRef>::first);
  };
  const bool xOpen = isOpen(x);
  const bool yOpen = isOpen(y);
  for (const auto &[label, cell] : left->named) {
    if (right->named.end() == lookup(*right, label) && !yOpen) {
      return std::unexpected{UnifyFailure::FieldMismatch};
    }
  }
  for (const auto &[label, cell] : right->named) {
    if (left->named.end() == lookup(*left, label) && !xOpen) {
      return std::unexpected{UnifyFailure::FieldMismatch};
    }
  }

  Pairs pairs;
  pairs.reserve(left->positional.size() + left->named.size());
  for (const auto [l, r] :
       std::views::zip(left->positional, right->positional)) {
    pairs.emplace_back(l, r);
  }
  for (const auto &[label, l] : left->named) {
    if (const auto other = lookup(*right, label); right->named.end() != other) {
      pairs.emplace_back(l, other->second);
    }
  }
  return pairs;
}

UnifyResult Vlog::unify(const CellRef a, const CellRef b) {
  const auto x = deref(a);
  const auto y = deref(b);
  if (x == y) {
    return {}; // already the same rank
  }
  if (isUnbound(x)) {
    bind(x, y);
    return {};
  }
  if (isUnbound(y)) {
    bind(y, x);
    return {};
  }

  const auto pairs = unifyLayer(x, y);
  if (!pairs) {
    return std::unexpected{pairs.error()};
  }
  for (const auto &[l, r] : *pairs) {
    if (auto unified = unify(l, r); !unified) {
      return unified;
    }
  }
  return {};
}

} // namespace zigzag
