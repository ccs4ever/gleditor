/**
 * @file logic_clause_index.cpp
 * @brief First-argument indexing of a predicate's program clauses (see
 * logic_clause_index.hpp for the design).
 *
 * The frame this emits, for a predicate of arity n:
 *
 *     pos = 0; limit = 0
 *   L:  RelationNext "<relation>", pos, limit, a0..a(n-1), 0, 0
 *         -> found, pos', limit', r0..r(n-1), kind, more
 *       fail unless found
 *       pos = pos'; limit = limit'
 *       branch to S unless more; Choice -> L          (S: the clause body)
 *       if kind < 0: unify a_i with r_i; return       (a ground fact)
 *       if kind == j: the j-th compiled clause        (a rule)
 *
 * The two extra inputs are placeholders: the provider's answers are the n
 * head arguments, then the kind and the more flag, which is what the opcode's
 * one-answer-per-argument contract leaves room for.
 */
#include <algorithm>
#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

#include "common/xanadu/vortex/logic_clause_index.hpp"

#include "common/xanadu/vortex/string_mark.hpp"

namespace zigzag::vortex::logic {

namespace {

constexpr std::uint64_t mix(std::uint64_t x) noexcept {
  x ^= x >> 33;
  x *= 0xff51afd7ed558ccdULL;
  x ^= x >> 33;
  x *= 0xc4ceb9fe1a85ec53ULL;
  x ^= x >> 33;
  return x;
}

constexpr std::uint64_t kIntSalt  = 0x1b873593ULL;
constexpr std::uint64_t kNameSalt = 0x9e3779b97f4a7c15ULL;

/// The key of the term in @p cell as the first argument of a clause or goal,
/// or nothing when it is a wildcard: a variable, or anything whose unification
/// the key does not decide.
std::optional<std::uint64_t> keyOf(VortexCore &core, const VortexStdLib &stdlib,
                                   CellRef cell) {
  const auto actual = stdlib.deref(cell);
  if (!actual || stdlib.isVar(*actual)) return std::nullopt;
  auto &arena = core.arena();
  if (arena.handleTarget(*actual)) return std::nullopt;
  switch (arena.valueKindOf(*actual)) {
  case xanadu::ValueKind::Int64:
    if (const auto value = arena.asInt64(*actual))
      return mix(static_cast<std::uint64_t>(*value) ^ kIntSalt);
    return std::nullopt;
  case xanadu::ValueKind::None:
    break;
  default:
    return std::nullopt;
  }
  const auto vlog = core.vlog();
  if (vlog.isOpen(*actual)) return std::nullopt;
  const auto args = vlog.argumentsOf(*actual);
  for (const CellRef arg : args)
    if (vlog.fieldNameOf(arg)) return std::nullopt;
  const std::string text = arena.textOf(*actual);
  // A Boolean from another language unifies with these atoms.
  if (args.empty() && (text == "true" || text == "false")) return std::nullopt;
  return mix(std::hash<std::string_view>{}(text)*kNameSalt + args.size());
}

/// Whether @p term is a ground term of the plain kinds copyGround rebuilds
/// exactly: atoms, numbers, Booleans, references and compounds of them with
/// positional arguments. Explicit stack: a list is as deep as it is long. A
/// term past the budget counts as not plain, which only costs the clause its
/// place in the table.
bool isPlainGround(VortexCore &core, const VortexStdLib &stdlib, CellRef term) {
  constexpr std::size_t kBudget = 1U << 20;
  std::vector<CellRef> pending{term};
  std::size_t seen = 0;
  const auto vlog  = core.vlog();
  auto &arena      = core.arena();
  while (!pending.empty()) {
    const CellRef next = pending.back();
    pending.pop_back();
    const auto actual = stdlib.deref(next);
    if (!actual || stdlib.isVar(*actual) || ++seen > kBudget) return false;
    switch (arena.valueKindOf(*actual)) {
    case xanadu::ValueKind::None:
    case xanadu::ValueKind::Int64:
    case xanadu::ValueKind::Double:
    case xanadu::ValueKind::Bool:
      break;
    default:
      return false;
    }
    if (vlog.isOpen(*actual)) return false;
    for (const CellRef arg : vlog.argumentsOf(*actual)) {
      if (vlog.fieldNameOf(arg)) return false;
      pending.push_back(arg);
    }
  }
  return true;
}

/// A fresh copy of the ground term @p term, in the writable region. Binding a
/// goal's variable to a cell splices it into that cell's clone rank, which a
/// published clause's cell must never take; so a fact's arguments are copied
/// where the compiled clause would have built them, leaf by leaf as
/// emitTerm does.
CellRef copyGround(VortexCore &core, const VortexStdLib &stdlib, CellRef term) {
  struct Open {
    std::string functor;
    std::vector<CellRef> args;
    std::size_t next{};
    std::vector<CellRef> built;
  };
  auto &arena     = core.arena();
  auto vlog       = core.vlog();
  const auto leaf = [&](CellRef actual) -> CellRef {
    if (const auto named = arena.handleTarget(actual))
      if (const auto copy = arena.makeReference(*named)) return *copy;
    if (vlog.isNil(actual) || actual == core.emptyListCell())
      return vlog.makeNil();
    switch (arena.valueKindOf(actual)) {
    case xanadu::ValueKind::Int64:
      if (const auto v = arena.asInt64(actual)) return arena.makeScalarCell(*v);
      break;
    case xanadu::ValueKind::Double:
      if (const auto v = arena.asDouble(actual))
        return arena.makeScalarCell(*v);
      break;
    case xanadu::ValueKind::Bool:
      if (const auto v = arena.asBool(actual)) return arena.makeScalarCell(*v);
      break;
    default:
      break;
    }
    const CellRef text = arena.makeCell(arena.textOf(actual));
    if (isString(core, actual)) markString(core, text);
    return text;
  };
  std::vector<Open> stack;
  std::optional<CellRef> result;
  const auto enter = [&](CellRef cell) {
    const CellRef actual = stdlib.deref(cell).value_or(cell);
    auto args            = vlog.argumentsOf(actual);
    if (args.empty()) {
      const CellRef copy = leaf(actual);
      if (stack.empty())
        result = copy;
      else
        stack.back().built.push_back(copy);
      return;
    }
    stack.push_back(Open{arena.textOf(actual), std::move(args), 0, {}});
  };
  enter(term);
  while (!stack.empty()) {
    Open &top = stack.back();
    if (top.next < top.args.size()) {
      const CellRef arg = top.args[top.next++];
      enter(arg);
      continue;
    }
    const CellRef made = vlog.makeTerm(top.functor, top.built);
    stack.pop_back();
    if (stack.empty())
      result = made;
    else
      stack.back().built.push_back(made);
  }
  return *result;
}

std::shared_ptr<ClauseIndex> buildIndex(CompileContext &ctx,
                                        const PredicateKey &key,
                                        const std::vector<CellRef> &clauses) {
  if (key.arity == 0 || clauses.size() < kMinIndexedClauses) return nullptr;
  auto &arena      = ctx.core.arena();
  const auto &dims = ctx.core.dims();
  auto index       = std::make_shared<ClauseIndex>();
  index->arity     = key.arity;
  index->relation  = "$clauses " + key.display() + " #" +
                    std::to_string(static_cast<std::uint64_t>(clauses.front()));
  index->slots.reserve(clauses.size());
  for (std::uint32_t ordinal = 0; ordinal < clauses.size(); ++ordinal) {
    arena.consumeWork();
    const CellRef clause = clauses[ordinal];
    const auto head      = arena.linked(clause, dims.grab, DimVector::POS);
    if (!head) return nullptr;
    const auto args = ctx.stdlib.argumentsOf(*head);
    if (args.size() != key.arity) return nullptr;
    bool fact = !arena.linked(clause, dims.spin, DimVector::POS).has_value();
    for (std::size_t i = 0; fact && i < args.size(); ++i)
      fact = isPlainGround(ctx.core, ctx.stdlib, args[i]);
    ClauseIndex::Slot slot{.clause = clause, .head = *head, .rule = -1};
    if (!fact) {
      if (index->rules.size() >= kMaxCompiledClauses) return nullptr;
      slot.rule = static_cast<std::int32_t>(index->rules.size());
      index->rules.push_back(clause);
    }
    index->slots.push_back(slot);
    if (const auto first = keyOf(ctx.core, ctx.stdlib, args.front()))
      index->keyed.emplace_back(*first, ordinal);
    else
      index->wild.push_back(ordinal);
  }
  // An index that tells few clauses apart is no index.
  if (index->keyed.size() < clauses.size() / 2) return nullptr;
  std::ranges::sort(index->keyed);
  return index;
}

constexpr unsigned kCursorShift     = 32;
constexpr std::uint64_t kCursorMask = 0xffffffffULL;

/// The next clause of @p index that can unify with the goal in @p query, at or
/// after its position, as the provider answers: the clause's head arguments
/// (or the goal's own, for a compiled clause), its kind and whether another
/// candidate follows.
///
/// The position is the cursor of one scan. With a first argument that has a
/// key, its high half counts the key's clauses passed and its low half the
/// wildcard clauses passed, and the two lists merge in clause order. With one
/// that has none, the position is the next clause ordinal.
zigzag::vortex::RelationResult lookup(const ClauseIndex &index,
                                      VortexCore &core,
                                      const VortexStdLib &stdlib,
                                      const zigzag::vortex::RelationQuery &q) {
  if (q.arguments.size() != index.arity + 2)
    return std::unexpected("RelationNext: " + index.relation + " takes " +
                           std::to_string(index.arity + 2) + " arguments");
  const auto none = zigzag::vortex::RelationResult{
      std::optional<zigzag::vortex::RelationAnswer>{}};
  const auto position =
      static_cast<std::uint64_t>(std::max<std::int64_t>(0, q.position));
  std::uint32_t ordinal{};
  std::uint64_t next{};
  bool more{};
  if (const auto first = keyOf(core, stdlib, q.arguments.front())) {
    const auto &keyed = index.keyed;
    const auto lo     = std::ranges::lower_bound(
        keyed, std::pair<std::uint64_t, std::uint32_t>{*first, 0});
    const auto hi = std::ranges::upper_bound(
        lo, keyed.end(),
        std::pair<std::uint64_t, std::uint32_t>{*first, UINT32_MAX});
    auto passedKeyed     = position >> kCursorShift;
    auto passedWild      = position & kCursorMask;
    const auto keyedLeft = static_cast<std::uint64_t>(hi - lo) > passedKeyed;
    const auto wildLeft  = index.wild.size() > passedWild;
    if (!keyedLeft && !wildLeft) return none;
    if (keyedLeft &&
        (!wildLeft || (lo + static_cast<std::ptrdiff_t>(passedKeyed))->second <
                          index.wild[passedWild])) {
      ordinal = (lo + static_cast<std::ptrdiff_t>(passedKeyed))->second;
      ++passedKeyed;
    } else {
      ordinal = index.wild[passedWild];
      ++passedWild;
    }
    more = static_cast<std::uint64_t>(hi - lo) > passedKeyed ||
           index.wild.size() > passedWild;
    next = (passedKeyed << kCursorShift) | passedWild;
  } else {
    if (position >= index.slots.size()) return none;
    ordinal = static_cast<std::uint32_t>(position);
    next    = position + 1;
    more    = next < index.slots.size();
  }
  const auto &slot = index.slots[ordinal];
  std::vector<CellRef> answers;
  answers.reserve(index.arity + 2);
  std::int64_t kind = -1;
  if (slot.rule >= 0) {
    answers.assign(q.arguments.begin(),
                   q.arguments.begin() +
                       static_cast<std::ptrdiff_t>(index.arity));
    kind = slot.rule;
  } else {
    const auto head = core.vlog().argumentsOf(slot.head);
    if (head.size() != index.arity)
      return std::unexpected("RelationNext: " + index.relation +
                             " has a clause whose head changed");
    for (const CellRef arg : head)
      answers.push_back(copyGround(core, stdlib, arg));
  }
  answers.push_back(q.arena.makeScalarCell(kind));
  answers.push_back(q.arena.makeScalarCell(more));
  return std::optional<zigzag::vortex::RelationAnswer>{
      zigzag::vortex::RelationAnswer{.nextPosition =
                                         static_cast<std::int64_t>(next),
                                     .limit   = 0,
                                     .answers = std::move(answers)}};
}

/// `kind op zero` as a fresh Bool local.
CellRef compareKind(CompileContext &ctx, FrameScope &scope, Chain &chain,
                    OpcodeKind op, CellRef kind, CellRef operand) {
  const CellRef out = newLocal(ctx, scope);
  const std::array<CellRef, 2> inputs{kind, operand};
  const std::array<CellRef, 1> outputs{out};
  appendOp(ctx, chain, op, inputs, outputs);
  return out;
}

} // namespace

bool emitIndexedClauses(CompileContext &ctx, FrameScope &scope, Chain &chain,
                        const PredicateKey &key,
                        const std::vector<CellRef> &clauses) {
  if (!ctx.clauseCache) ctx.clauseCache = std::make_shared<ClauseIndexCache>();
  auto &entry = ctx.clauseCache->entries[key];
  if (!entry.judged) {
    entry.judged = true;
    entry.index  = buildIndex(ctx, key, clauses);
    if (entry.index) ctx.clauseCache->indexes.push_back(entry.index);
  }
  if (!entry.index) return false;
  const ClauseIndex &index = *entry.index;

  const CellRef zero  = emitConstant(ctx, chain, std::int64_t{0});
  const CellRef name  = emitConstant(ctx, chain, index.relation);
  const CellRef pos   = newLocal(ctx, scope);
  const CellRef limit = newLocal(ctx, scope);
  const std::array<CellRef, 2> zeros{zero, zero};
  const std::array<CellRef, 1> posOut{pos};
  const std::array<CellRef, 1> limitOut{limit};
  appendOp(ctx, chain, OpcodeKind::Add, zeros, posOut);
  appendOp(ctx, chain, OpcodeKind::Add, zeros, limitOut);

  // The provider reads the first argument outside the VM, so a lazy one is
  // evaluated before it is asked.
  std::vector<CellRef> inputs{name, pos, limit};
  for (std::size_t i = 0; i < key.arity; ++i) {
    CellRef port = *argumentPort(scope, i);
    if (i == 0 && ctx.lazy) port = emitForced(ctx, scope, chain, port, false);
    inputs.push_back(port);
  }
  inputs.push_back(zero);
  inputs.push_back(zero);

  const Label loop = newLabel(ctx);
  placeLabel(ctx, chain, loop);
  const CellRef found     = newLocal(ctx, scope);
  const CellRef nextPos   = newLocal(ctx, scope);
  const CellRef nextLimit = newLocal(ctx, scope);
  std::vector<CellRef> answers;
  for (std::size_t i = 0; i < key.arity; ++i)
    answers.push_back(newLocal(ctx, scope));
  const CellRef kind = newLocal(ctx, scope);
  const CellRef more = newLocal(ctx, scope);
  std::vector<CellRef> outputs{found, nextPos, nextLimit};
  outputs.insert(outputs.end(), answers.begin(), answers.end());
  outputs.push_back(kind);
  outputs.push_back(more);
  appendOp(ctx, chain, OpcodeKind::RelationNext, inputs, outputs);
  emitFailUnless(ctx, scope, chain, found);

  const std::array<CellRef, 2> nextPosIn{nextPos, zero};
  appendOp(ctx, chain, OpcodeKind::Add, nextPosIn, posOut);
  const std::array<CellRef, 2> nextLimitIn{nextLimit, zero};
  appendOp(ctx, chain, OpcodeKind::Add, nextLimitIn, limitOut);

  // A retry only when another candidate follows: the one match of a unique
  // key leaves no choice point.
  const Label settled = newLabel(ctx);
  emitBranchUnless(ctx, chain, more, settled);
  emitChoice(ctx, chain, loop);
  placeLabel(ctx, chain, settled);

  const Label fact = newLabel(ctx);
  emitBranchIf(ctx, chain,
               compareKind(ctx, scope, chain, OpcodeKind::Lt, kind, zero),
               fact);
  std::vector<Label> ruleLabels;
  for (std::size_t j = 0; j < index.rules.size(); ++j) {
    ruleLabels.push_back(newLabel(ctx));
    const CellRef number = emitConstant(ctx, chain, std::int64_t(j));
    emitBranchIf(ctx, chain,
                 compareKind(ctx, scope, chain, OpcodeKind::Eq, kind, number),
                 ruleLabels.back());
  }
  emitJump(ctx, chain, fact);

  placeLabel(ctx, chain, fact);
  for (std::size_t i = 0; i < key.arity; ++i)
    emitUnifyOrFail(ctx, scope, chain, *argumentPort(scope, i), answers[i]);
  emitFrameReturn(ctx, scope, chain);

  for (std::size_t j = 0; j < index.rules.size(); ++j) {
    placeLabel(ctx, chain, ruleLabels[j]);
    emitClause(ctx, scope, chain, index.rules[j], true);
  }
  return true;
}

void installClauseIndexes(CompileContext &ctx) {
  if (!ctx.clauseCache) return;
  VortexCore *core     = &ctx.core;
  VortexStdLib *stdlib = &ctx.stdlib;
  for (const auto &index : ctx.clauseCache->indexes) {
    ctx.vm.setRelationProvider(
        index->relation,
        [index, core, stdlib](const zigzag::vortex::RelationQuery &query) {
          return lookup(*index, *core, *stdlib, query);
        });
  }
}

} // namespace zigzag::vortex::logic
