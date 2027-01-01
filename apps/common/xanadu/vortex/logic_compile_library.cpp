/**
 * @file logic_compile_library.cpp
 * @brief The goals Prolog's library is written with: branches, calls of a
 * goal held in a term, findall/3, the type tests, the standard order of terms
 * and the take-apart and put-together of terms.
 *
 * Everything else of the library is Prolog clauses (std:prolog). Comparing
 * and sorting is not done here: a goal calls the rule std:logic exports as a
 * function, and std:list's sort, which takes any language's rule.
 */
#include <algorithm>
#include <array>
#include <cstdint>
#include <iterator>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

#include "common/xanadu/vortex/function_value.hpp"
#include "common/xanadu/vortex/logic_compile.hpp"
#include "common/xanadu/vortex/module_descriptor.hpp"
#include "common/xanadu/vortex/module_loader.hpp"
#include "common/xanadu/vortex/routine_assembler.hpp"
#include "common/xanadu/vortex/string_mark.hpp"
#include "common/xanadu/zigzag/cell_views.hpp"
#include "common/xanadu/zigzag/query_scalar.hpp"

namespace zigzag::vortex::logic {

namespace {

/// The frame that runs a goal held in a term: '$body'(Goal, Barrier). No
/// program can name it.
constexpr std::string_view kBodyFrame = "$body";
/// The most arguments call/N adds to its goal.
constexpr std::size_t kMaxCallExtras = 7;

constexpr std::array<std::string_view, 8> kTypeTests{
    "atom",  "atomic",   "number",   "integer",
    "float", "compound", "callable", "string"};

struct OrderTest {
  std::string_view name;
  OpcodeKind holds;
};
constexpr std::array kOrderTests{
    OrderTest{"==", OpcodeKind::Eq},   OrderTest{"\\==", OpcodeKind::Neq},
    OrderTest{"@<", OpcodeKind::Lt},   OrderTest{"@>", OpcodeKind::Gt},
    OrderTest{"@=<", OpcodeKind::Lte}, OrderTest{"@>=", OpcodeKind::Gte}};

/// The fixed goals of this file: public ones first, then the ones only the
/// library's clauses use.
constexpr std::array<std::pair<std::string_view, std::size_t>, 13> kGoals{{
    {";", 2},
    {"->", 2},
    {"once", 1},
    {"ignore", 1},
    {"forall", 2},
    {"findall", 3},
    {"compare", 3},
    {"$functor", 3},
    {"$args", 2},
    {"$make", 3},
    {"$sort", 3},
    {"$predsort", 3},
    {kMakeFunction, 4},
}};

CellRef op(CompileContext &ctx, FrameScope &scope, Chain &chain,
           const OpcodeKind kind, const std::initializer_list<CellRef> inputs) {
  const CellRef out = newLocal(ctx, scope);
  const std::array<CellRef, 1> outputs{out};
  appendOp(ctx, chain, kind, {inputs.begin(), inputs.size()}, outputs);
  return out;
}

CellRef constant(CompileContext &ctx, Chain &chain, const std::int64_t value) {
  return emitConstant(ctx, chain, ScalarConstant{value});
}

CellRef text(CompileContext &ctx, Chain &chain, const std::string_view value) {
  return emitConstant(ctx, chain, ScalarConstant{std::string{value}});
}

/// A register that is true when @p slot names a cell.
CellRef present(CompileContext &ctx, FrameScope &scope, Chain &chain,
                const CellRef slot) {
  return op(ctx, scope, chain, OpcodeKind::SameCell, {slot, slot});
}

/// A routine of the shared library, by the frame it is.
CellRef routine(const CompileContext &ctx, const std::string_view module,
                const std::string_view name) {
  const auto dims = abi::findModuleDimensions(ctx.core);
  const auto cell =
      dims ? abi::findModuleByPath(ctx.core, module) : std::nullopt;
  if (cell)
    if (const auto found = abi::resolveExport(
            ctx.core, *dims, *cell, abi::ExportKey{std::string{name}}))
      if (const auto entry = abi::exportEntry(ctx.core, *found)) return *entry;
  throw LogicRefusal("the library routine " + std::string{module} + " " +
                     std::string{name} + " is not installed");
}

/// The frame @p descriptor as a function value, to pass as an argument.
CellRef functionValue(const CompileContext &ctx, const CellRef descriptor) {
  const auto ports = ctx.vm.frameDescriptor(descriptor)->argumentPorts.size();
  ClosureDescriptorSpec spec{.frameDescriptor     = descriptor,
                             .captureStreamCount  = 0,
                             .minFormalCount      = ports,
                             .maxFormalCount      = ports,
                             .frameInputs         = {},
                             .variadicFormalIndex = {},
                             .formalNames         = {}};
  for (std::size_t i = 0; i < ports; ++i)
    spec.frameInputs.push_back(
        {.source = ClosureInputSource::Applied, .index = i});
  const auto closure = ctx.vm.makeClosureDescriptor(spec);
  if (!closure)
    throw LogicRefusal("a library function: " + closure.error().message);
  const auto value = ctx.vm.makeClosureValue(*closure, {});
  if (!value)
    throw LogicRefusal("a library function: " + value.error().message);
  return *value;
}

/// Calls the library frame @p descriptor; the register of its answer, a
/// cleared stream when @p list.
CellRef callRoutine(CompileContext &ctx, FrameScope &scope, Chain &chain,
                    const CellRef descriptor,
                    const std::initializer_list<CellRef> arguments,
                    const bool list) {
  const CellRef out = newLocal(ctx, scope);
  const std::array<CellRef, 1> outputs{out};
  ctx.usesStreams = true;
  if (list) appendOp(ctx, chain, OpcodeKind::StreamClear, {}, outputs);
  std::vector<CellRef> inputs{descriptor};
  inputs.insert(inputs.end(), arguments.begin(), arguments.end());
  appendOp(ctx, chain, OpcodeKind::InvokeFrame, inputs, outputs);
  return out;
}

void raise(CompileContext &ctx, Chain &chain, const CellRef message) {
  const std::array<CellRef, 2> inputs{
      emitConstant(ctx, chain, ScalarConstant{false}), message};
  appendOp(ctx, chain, OpcodeKind::Assert, inputs);
}

void failNow(CompileContext &ctx, FrameScope &scope, Chain &chain) {
  const std::array<CellRef, 1> inputs{scope.failOp};
  appendOp(ctx, chain, OpcodeKind::Jump, inputs);
}

/// The depth of the choice stack here, for a cut back to it.
CellRef depthHere(CompileContext &ctx, FrameScope &scope, Chain &chain) {
  return op(ctx, scope, chain, OpcodeKind::ChoiceDepth, {});
}

/// The term @p argument is with every lazy value in it evaluated, for a goal
/// that reads all of it.
CellRef wholeTerm(CompileContext &ctx, FrameScope &scope, Chain &chain,
                  const CellRef argument) {
  return emitForced(ctx, scope, chain, emitTerm(ctx, scope, chain, argument),
                    true);
}

/// What @p slot is bound to, a lazy value evaluated as far as its functor.
CellRef boundTerm(CompileContext &ctx, FrameScope &scope, Chain &chain,
                  const CellRef slot) {
  return emitForced(ctx, scope, chain,
                    op(ctx, scope, chain, OpcodeKind::Deref, {slot}), false);
}

/// Emits @p goal so that a cut inside it cuts only its own alternatives.
void emitOpaque(CompileContext &ctx, FrameScope &scope, Chain &chain,
                const CellRef goal) {
  const auto outer = scope.barrier;
  scope.barrier    = depthHere(ctx, scope, chain);
  emitGoal(ctx, scope, chain, goal);
  scope.barrier = outer;
}

/// `( Condition -> Then ; Otherwise )`. No @p then succeeds, and with no
/// @p otherwise a condition that fails fails, or succeeds when @p ignoring.
void emitIfThenElse(CompileContext &ctx, FrameScope &scope, Chain &chain,
                    const CellRef condition, const std::optional<CellRef> then,
                    const std::optional<CellRef> otherwise,
                    const bool ignoring = false) {
  const Label elsewhere    = newLabel(ctx);
  const Label done         = newLabel(ctx);
  const NegationScope test = openNegationScope(ctx, scope, chain);
  emitChoice(ctx, chain, elsewhere);
  emitGoal(ctx, scope, chain, condition);
  closeNegationScope(scope, test);
  emitCutTo(ctx, chain, test.barrier);
  if (then) emitGoal(ctx, scope, chain, *then);
  emitJump(ctx, chain, done);
  placeLabel(ctx, chain, elsewhere);
  if (otherwise)
    emitGoal(ctx, scope, chain, *otherwise);
  else if (!ignoring)
    failNow(ctx, scope, chain);
  placeLabel(ctx, chain, done);
}

void emitDisjunction(CompileContext &ctx, FrameScope &scope, Chain &chain,
                     const CellRef left, const CellRef right) {
  if (const auto held = ctx.stdlib.deref(left);
      held && !ctx.stdlib.isVar(*held) && ctx.stdlib.functorOf(*held) == "->") {
    const auto parts = ctx.stdlib.argumentsOf(*held);
    if (parts.size() == 2) {
      emitIfThenElse(ctx, scope, chain, parts[0], parts[1], right);
      return;
    }
  }
  const Label other = newLabel(ctx);
  const Label done  = newLabel(ctx);
  emitChoice(ctx, chain, other);
  emitGoal(ctx, scope, chain, left);
  emitJump(ctx, chain, done);
  placeLabel(ctx, chain, other);
  emitGoal(ctx, scope, chain, right);
  placeLabel(ctx, chain, done);
}

/// findall(Template, Goal, List): every solution of Goal keeps a copy of
/// Template outside backtracking, and the list is made when there are no more.
void emitFindall(CompileContext &ctx, FrameScope &scope, Chain &chain,
                 const std::span<const CellRef> args) {
  const Label end    = newLabel(ctx);
  const CellRef kept = newLocal(ctx, scope);
  emitCollect(ctx, chain, end, kept);
  emitOpaque(ctx, scope, chain, args[1]);
  // Backtracking for the next solution takes back what a lazy value gave, so
  // the copy holds the value.
  const std::array<CellRef, 1> item{wholeTerm(ctx, scope, chain, args[0])};
  appendOp(ctx, chain, OpcodeKind::Keep, item);
  failNow(ctx, scope, chain);
  placeLabel(ctx, chain, end);
  const CellRef made = callRoutine(
      ctx, scope, chain, routine(ctx, "std:term", "list"), {kept}, false);
  emitUnifyOrFail(ctx, scope, chain, emitTerm(ctx, scope, chain, args[2]),
                  made);
}

void emitTypeTestOf(CompileContext &ctx, FrameScope &scope, Chain &chain,
                    const std::string_view name, const CellRef argument) {
  const auto require = [&](const CellRef holds) {
    emitFailUnless(ctx, scope, chain, holds);
  };
  const auto refuse = [&](const CellRef holds) {
    require(op(ctx, scope, chain, OpcodeKind::Not, {holds}));
  };
  const CellRef term =
      boundTerm(ctx, scope, chain, emitTerm(ctx, scope, chain, argument));
  refuse(op(ctx, scope, chain, OpcodeKind::IsVar, {term}));
  const CellRef numeric = op(ctx, scope, chain, OpcodeKind::IsNumber, {term});
  if (name == "number" || name == "integer" || name == "float") {
    require(numeric);
    if (name == "number") return;
    // Only an integer differs from itself made a float.
    const CellRef widened =
        op(ctx, scope, chain, OpcodeKind::Add,
           {term, emitConstant(ctx, chain, ScalarConstant{0.0})});
    require(op(ctx, scope, chain,
               name == "integer" ? OpcodeKind::Neq : OpcodeKind::Eq,
               {term, widened}));
    return;
  }
  if (name == "atom" || name == "callable" || name == "string") {
    const CellRef marked =
        present(ctx, scope, chain,
                op(ctx, scope, chain, OpcodeKind::Link,
                   {term, ctx.core.findOrMintDimension(stringMarkDimension),
                    constant(ctx, chain, 1)}));
    if (name == "string") {
      require(marked);
      return;
    }
    refuse(marked);
    refuse(numeric);
  }
  if (name == "callable") return;
  const CellRef compound =
      present(ctx, scope, chain,
              op(ctx, scope, chain, OpcodeKind::Link,
                 {term, ctx.core.dims().grab, constant(ctx, chain, 1)}));
  if (name == "compound")
    require(compound);
  else
    refuse(compound);
}

/// The rule's answer for two terms: below zero, zero or above zero.
CellRef emitOrder(CompileContext &ctx, FrameScope &scope, Chain &chain,
                  const CellRef left, const CellRef right) {
  const CellRef a = wholeTerm(ctx, scope, chain, left);
  const CellRef b = wholeTerm(ctx, scope, chain, right);
  return callRoutine(ctx, scope, chain, routine(ctx, "std:logic", "compare"),
                     {a, b}, false);
}

/// compare(Order, A, B): Order is <, = or >.
void emitCompare(CompileContext &ctx, FrameScope &scope, Chain &chain,
                 const std::span<const CellRef> args) {
  const CellRef order  = emitOrder(ctx, scope, chain, args[1], args[2]);
  const CellRef answer = newLocal(ctx, scope);
  const CellRef zero   = constant(ctx, chain, 0);
  const Label done     = newLabel(ctx);
  const auto say       = [&](const std::string_view word) {
    const std::array<CellRef, 1> from{text(ctx, chain, word)};
    const std::array<CellRef, 1> to{answer};
    appendOp(ctx, chain, OpcodeKind::BoxScalar, from, to);
  };
  for (const auto &[holds, word] :
       {std::pair{OpcodeKind::Lt, "<"}, std::pair{OpcodeKind::Gt, ">"}}) {
    const Label next = newLabel(ctx);
    emitBranchUnless(ctx, chain, op(ctx, scope, chain, holds, {order, zero}),
                     next);
    say(word);
    emitJump(ctx, chain, done);
    placeLabel(ctx, chain, next);
  }
  say("=");
  placeLabel(ctx, chain, done);
  emitUnifyOrFail(ctx, scope, chain, emitTerm(ctx, scope, chain, args[0]),
                  answer);
}

/// A list under @p rule, a function value, each value once when @p unique.
void emitSortBy(CompileContext &ctx, FrameScope &scope, Chain &chain,
                const CellRef rule, const CellRef list, const CellRef sorted,
                const bool unique) {
  CellRef items =
      callRoutine(ctx, scope, chain, routine(ctx, "std:term", "items"),
                  {wholeTerm(ctx, scope, chain, list)}, true);
  items = callRoutine(ctx, scope, chain, routine(ctx, "std:list", "sort"),
                      {rule, items}, true);
  if (unique)
    items = callRoutine(ctx, scope, chain, routine(ctx, "std:list", "unique"),
                        {rule, items}, true);
  const CellRef made = callRoutine(
      ctx, scope, chain, routine(ctx, "std:term", "list"), {items}, false);
  emitUnifyOrFail(ctx, scope, chain, emitTerm(ctx, scope, chain, sorted), made);
}

/// '$sort'(Rule, List, Sorted), Rule the name of a compare rule of std:logic.
void emitSort(CompileContext &ctx, FrameScope &scope, Chain &chain,
              const std::span<const CellRef> args) {
  const auto name = ctx.stdlib.functorOf(args[0]);
  if (!name) throw LogicRefusal("'$sort' needs the name of a rule");
  emitSortBy(ctx, scope, chain,
             functionValue(ctx, routine(ctx, "std:logic", *name)), args[1],
             args[2], false);
}

/// '$functor'(Term, Name, Arity), Term bound to a compound.
void emitFunctor(CompileContext &ctx, FrameScope &scope, Chain &chain,
                 const std::span<const CellRef> args) {
  const CellRef term =
      boundTerm(ctx, scope, chain, emitTerm(ctx, scope, chain, args[0]));
  const CellRef name =
      op(ctx, scope, chain, OpcodeKind::BoxScalar,
         {op(ctx, scope, chain, OpcodeKind::ScalarToText, {term})});
  const CellRef parts = callRoutine(
      ctx, scope, chain, routine(ctx, "std:term", "args"), {term}, true);
  const CellRef arity = callRoutine(
      ctx, scope, chain, routine(ctx, "std:list", "length"), {parts}, false);
  emitUnifyOrFail(ctx, scope, chain, emitTerm(ctx, scope, chain, args[1]),
                  name);
  emitUnifyOrFail(ctx, scope, chain, emitTerm(ctx, scope, chain, args[2]),
                  arity);
}

/// '$args'(Term, List) and '$make'(Name, List, Term).
void emitArguments(CompileContext &ctx, FrameScope &scope, Chain &chain,
                   const std::span<const CellRef> args) {
  const CellRef term =
      boundTerm(ctx, scope, chain, emitTerm(ctx, scope, chain, args[0]));
  const CellRef parts = callRoutine(
      ctx, scope, chain, routine(ctx, "std:term", "args"), {term}, true);
  const CellRef made = callRoutine(
      ctx, scope, chain, routine(ctx, "std:term", "list"), {parts}, false);
  emitUnifyOrFail(ctx, scope, chain, emitTerm(ctx, scope, chain, args[1]),
                  made);
}

void emitMake(CompileContext &ctx, FrameScope &scope, Chain &chain,
              const std::span<const CellRef> args) {
  const CellRef items =
      callRoutine(ctx, scope, chain, routine(ctx, "std:term", "items"),
                  {wholeTerm(ctx, scope, chain, args[1])}, true);
  const CellRef name =
      boundTerm(ctx, scope, chain, emitTerm(ctx, scope, chain, args[0]));
  const CellRef made =
      callRoutine(ctx, scope, chain, routine(ctx, "std:term", "make"),
                  {name, items}, false);
  emitUnifyOrFail(ctx, scope, chain, emitTerm(ctx, scope, chain, args[2]),
                  made);
}

// -- Calling a goal held in a term --------------------------------------------

/// Every name in the terms under @p roots: what a goal built at run time can
/// be named, short of one made from text.
void collectNames(const CompileContext &ctx, std::vector<CellRef> roots,
                  std::unordered_set<std::string> &names) {
  std::unordered_set<CellRef> seen;
  while (!roots.empty()) {
    const auto term = ctx.stdlib.deref(roots.back());
    roots.pop_back();
    if (!term || ctx.stdlib.isVar(*term) || !seen.insert(*term).second)
      continue;
    ctx.core.arena().consumeWork();
    if (const auto name = ctx.stdlib.functorOf(*term)) names.insert(*name);
    std::ranges::copy(ctx.stdlib.argumentsOf(*term), std::back_inserter(roots));
  }
}

/// The heads and goals of the clauses of @p predicates.
std::vector<CellRef> clauseTerms(const CompileContext &ctx,
                                 const std::span<const CellRef> predicates,
                                 const bool goals) {
  auto &arena      = ctx.core.arena();
  const auto &dims = ctx.core.dims();
  std::vector<CellRef> terms;
  for (const CellRef predicate : predicates) {
    if (!arena.contains(predicate)) continue;
    for (auto clause    = arena.linked(predicate, dims.clause, DimVector::POS);
         clause; clause = arena.linked(*clause, dims.clause, DimVector::POS)) {
      arena.consumeWork();
      if (const auto head = arena.linked(*clause, dims.grab, DimVector::POS))
        terms.push_back(*head);
      if (!goals) continue;
      for (auto goal = arena.linked(*clause, dims.spin, DimVector::POS); goal;
           goal      = arena.linked(*goal, dims.spin, DimVector::POS))
        terms.push_back(*goal);
    }
  }
  return terms;
}

/// What call/N may call: every predicate of the program, and each builtin,
/// import and library predicate whose name the program or the query has.
std::vector<PredicateKey> callable(CompileContext &ctx,
                                   const std::size_t extras) {
  std::vector<PredicateKey> keys;
  const auto add = [&](const PredicateKey &key) {
    if (key.arity >= extras && !std::ranges::contains(keys, key))
      keys.push_back(key);
  };
  for (const CellRef head : clauseTerms(ctx, ctx.candidatePredicates, false))
    if (const auto name = ctx.stdlib.functorOf(head))
      add({*name, ctx.stdlib.argumentsOf(head).size()});

  if (!ctx.mentions) {
    auto &names = ctx.mentions.emplace();
    auto roots  = clauseTerms(ctx, ctx.candidatePredicates, true);
    roots.insert(roots.end(), ctx.queryGoals.begin(), ctx.queryGoals.end());
    collectNames(ctx, std::move(roots), names);
  }
  const auto mentioned = [&](const PredicateKey &key) {
    if (ctx.mentions->contains(key.name)) add(key);
  };
  for (const CellRef head : clauseTerms(ctx, ctx.libraryPredicates, false))
    if (const auto name = ctx.stdlib.functorOf(head);
        name && !name->starts_with('$'))
      mentioned({*name, ctx.stdlib.argumentsOf(head).size()});
  for (const auto &entry : ctx.foreign) mentioned(entry.first);
  for (const auto &key : ctx.relations.keys()) mentioned(key);
  for (const auto &name : *ctx.mentions)
    for (std::size_t arity = extras; arity <= kMaxCallExtras + 1; ++arity)
      if (!name.starts_with('$'))
        if (const PredicateKey key{name, arity};
            isControlBuiltin(key) || isLibraryGoal(key) ||
            (isLazyGoal(key) && key.arity == 1))
          add(key);
  std::ranges::sort(keys);
  return keys;
}

/// One predicate of the dispatch: the goal's own arguments and the added ones
/// as @p key's, called, and the frame's return.
void emitDispatched(CompileContext &ctx, FrameScope &scope, Chain &chain,
                    const PredicateKey &key, const CellRef goal,
                    const std::size_t extras) {
  std::vector<CellRef> variables;
  CellRef at             = goal;
  const std::size_t held = key.arity - extras;
  for (std::size_t i = 0; i < key.arity; ++i) {
    CellRef value{};
    if (i < held) {
      value = op(ctx, scope, chain, OpcodeKind::Link,
                 {at, i == 0 ? ctx.core.dims().grab : ctx.core.dims().step,
                  constant(ctx, chain, 1)});
      at    = value;
    } else {
      value = *argumentPort(scope, i - held + 1);
    }
    variables.push_back(ctx.stdlib.makeVar());
    scope.variableSlots.emplace(variables.back(), value);
  }
  emitGoal(ctx, scope, chain, ctx.core.vlog().makeTerm(key.name, variables));
  emitFrameReturn(ctx, scope, chain);
}

/// The body of call/N's frame: finds the goal's name among @p keys by
/// halving, then its arity.
void emitSearch(CompileContext &ctx, FrameScope &scope, Chain &chain,
                const std::span<const PredicateKey> keys, const CellRef goal,
                const CellRef name, const CellRef arity,
                const std::size_t extras, const Label unknown) {
  if (keys.empty()) {
    emitJump(ctx, chain, unknown);
    return;
  }
  if (keys.front().name == keys.back().name) {
    emitBranchUnless(ctx, chain,
                     op(ctx, scope, chain, OpcodeKind::Eq,
                        {name, text(ctx, chain, keys.front().name)}),
                     unknown);
    for (const auto &key : keys) {
      const Label next = newLabel(ctx);
      emitBranchUnless(
          ctx, chain,
          op(ctx, scope, chain, OpcodeKind::Eq,
             {arity, constant(ctx, chain,
                              static_cast<std::int64_t>(key.arity - extras))}),
          next);
      emitDispatched(ctx, scope, chain, key, goal, extras);
      placeLabel(ctx, chain, next);
    }
    emitJump(ctx, chain, unknown);
    return;
  }
  // Halves that never split a name.
  auto middle = keys.begin() + static_cast<std::ptrdiff_t>(keys.size() / 2);
  if (const auto from =
          std::ranges::lower_bound(keys, middle->name, {}, &PredicateKey::name);
      from != keys.begin())
    middle = from;
  else
    middle =
        std::ranges::upper_bound(keys, middle->name, {}, &PredicateKey::name);
  const Label upper = newLabel(ctx);
  emitBranchUnless(ctx, chain,
                   op(ctx, scope, chain, OpcodeKind::Lt,
                      {name, text(ctx, chain, middle->name)}),
                   upper);
  emitSearch(ctx, scope, chain, {keys.begin(), middle}, goal, name, arity,
             extras, unknown);
  placeLabel(ctx, chain, upper);
  emitSearch(ctx, scope, chain, {middle, keys.end()}, goal, name, arity, extras,
             unknown);
}

/// call/N of a function another language made: its arguments but the last,
/// which takes each answer in turn.
void emitApplyFunction(CompileContext &ctx, FrameScope &scope, Chain &chain,
                       const CellRef function, const std::size_t extras) {
  ctx.usesStreams = true;
  std::vector<CellRef> inputs{
      function,
      constant(ctx, chain,
               static_cast<std::int64_t>(ClosureCallMode::Explicit)),
      emitStreamOf(ctx, scope, chain, std::nullopt),
      constant(ctx, chain, static_cast<std::int64_t>(extras - 1))};
  for (std::size_t i = 1; i < extras; ++i) {
    inputs.push_back(text(ctx, chain, ""));
    inputs.push_back(emitStreamOf(
        ctx, scope, chain,
        emitBooleanArgument(
            ctx, scope, chain,
            emitForced(ctx, scope, chain, *argumentPort(scope, i), true))));
  }
  const CellRef answer = newLocal(ctx, scope);
  const std::array<CellRef, 1> outputs{answer};
  appendOp(ctx, chain, OpcodeKind::ApplyClosure, inputs, outputs);
  // One reading for a function that answers a cell and one that answers many.
  const CellRef item =
      emitEachItem(ctx, scope, chain, emitStreamOf(ctx, scope, chain, answer));
  emitUnifyAnswer(ctx, scope, chain, *argumentPort(scope, extras), item, false);
  emitFrameReturn(ctx, scope, chain);
}

void emitCallBody(CompileContext &ctx, FrameScope &scope, Chain &chain,
                  const std::size_t extras) {
  scope.callsTerms    = true;
  const CellRef goal  = boundTerm(ctx, scope, chain, *argumentPort(scope, 0));
  const Label unknown = newLabel(ctx);
  const Label bound   = newLabel(ctx);
  emitBranchUnless(ctx, chain, op(ctx, scope, chain, OpcodeKind::IsVar, {goal}),
                   bound);
  raise(ctx, chain,
        text(ctx, chain, "instantiation error: call of an unbound variable"));
  placeLabel(ctx, chain, bound);
  if (extras > 0) {
    const Label named = newLabel(ctx);
    emitBranchUnless(
        ctx, chain,
        op(ctx, scope, chain, OpcodeKind::Eq,
           {goal, text(ctx, chain, zigzag::runtimeObjectProbeText)}),
        named);
    emitApplyFunction(ctx, scope, chain, goal, extras);
    placeLabel(ctx, chain, named);
  }
  const CellRef name  = op(ctx, scope, chain, OpcodeKind::ScalarToText, {goal});
  const CellRef parts = callRoutine(
      ctx, scope, chain, routine(ctx, "std:term", "args"), {goal}, true);
  const CellRef arity = callRoutine(
      ctx, scope, chain, routine(ctx, "std:list", "length"), {parts}, false);
  const auto keys = callable(ctx, extras);
  emitSearch(ctx, scope, chain, keys, goal, name, arity, extras, unknown);
  placeLabel(ctx, chain, unknown);
  raise(ctx, chain,
        op(ctx, scope, chain, OpcodeKind::Add,
           {text(ctx, chain, "existence error: call finds no predicate "),
            name}));
  failNow(ctx, scope, chain);
}

/// The frame that calls the goal in its first argument with @p extras more
/// arguments, or with none and the barrier its cuts cut to.
CellRef callFrame(CompileContext &ctx, const std::size_t extras) {
  const PredicateKey key = extras == 0
                               ? PredicateKey{std::string{kBodyFrame}, 2}
                               : PredicateKey{"call", extras + 1};
  return compileFrame(ctx, key, [&](FrameScope &body, Chain &code) {
    if (extras == 0) body.barrier = argumentPort(body, 1);
    emitCallBody(ctx, body, code, extras);
  });
}

/// '$predsort'(Predicate, List, Sorted): the compare rule is the program's own
/// predicate, call(Predicate, Order, A, B), made a function for std:list's
/// sort. A call that fails fails the sort.
void emitPredicateSort(CompileContext &ctx, FrameScope &scope, Chain &chain,
                       const std::span<const CellRef> args) {
  RoutineAssembler as(ctx.core, ctx.vm, "'$predsort' rule");
  const CellRef held  = as.listArgument();
  const CellRef a     = as.argument();
  const CellRef b     = as.argument();
  const CellRef out   = as.result();
  const CellRef goal  = as.local();
  const CellRef order = as.local();
  const CellRef depth = as.local();
  const CellRef word  = as.local();
  const CellRef test  = as.local();
  as.forEachIn(held, [&](const CellRef item) { as.copyRef(item, goal); });
  as.op(OpcodeKind::MakeVar, {}, {order});
  as.op(OpcodeKind::ChoiceDepth, {}, {depth});
  as.op(OpcodeKind::InvokeFrame, {callFrame(ctx, 3), goal, order, a, b});
  as.op(OpcodeKind::Cut, {depth});
  as.op(OpcodeKind::Deref, {order}, {word});
  const auto done = as.label();
  for (const auto &[name, answer] :
       {std::pair{"<", as.minusOne()}, std::pair{">", as.one()}}) {
    const auto next = as.label();
    as.op(OpcodeKind::Eq, {word, as.constant(std::string_view{name})}, {test});
    as.branchUnless(test, next);
    as.op(OpcodeKind::BoxScalar, {answer}, {out});
    as.jump(done).placeLabel(next);
  }
  as.op(OpcodeKind::Eq, {word, as.constant(std::string_view{"="})}, {test});
  as.require(test, "the order is <, = or >");
  as.op(OpcodeKind::BoxScalar, {as.zero()}, {out});
  as.placeLabel(done);
  const auto closure = ctx.vm.makeClosureDescriptor(ClosureDescriptorSpec{
      .frameDescriptor    = as.finish(),
      .captureStreamCount = 1,
      .minFormalCount     = 2,
      .maxFormalCount     = 2,
      .frameInputs = {{.source = ClosureInputSource::Capture, .index = 0},
                      {.source = ClosureInputSource::Applied, .index = 0},
                      {.source = ClosureInputSource::Applied, .index = 1}},
      .variadicFormalIndex = {},
      .formalNames         = {}});
  if (!closure)
    throw LogicRefusal("predsort's rule: " + closure.error().message);
  ctx.usesStreams       = true;
  const CellRef capture = newLocal(ctx, scope);
  const std::array<CellRef, 1> captures{capture};
  const std::array<CellRef, 1> predicate{emitTerm(ctx, scope, chain, args[0])};
  appendOp(ctx, chain, OpcodeKind::StreamClear, {}, captures);
  appendOp(ctx, chain, OpcodeKind::StreamAppend, predicate, captures);
  emitSortBy(
      ctx, scope, chain,
      op(ctx, scope, chain, OpcodeKind::CreateClosure, {*closure, capture}),
      args[1], args[2], true);
}

} // namespace

CellRef emitFunctionValue(CompileContext &ctx, FrameScope &scope, Chain &chain,
                          const CellRef goal, const abi::SignatureType &type) {
  const std::size_t arity = type.parts.size() - 1;
  const bool boolean = type.parts.back().kind == abi::SignatureType::Kind::Bool;
  // A Boolean function may be a predicate that says so by holding.
  bool holds = false;
  if (boolean && !ctx.stdlib.isVar(goal))
    if (const auto name = ctx.stdlib.functorOf(goal)) {
      const std::size_t held = ctx.stdlib.argumentsOf(goal).size();
      holds                  = std::ranges::contains(callable(ctx, arity),
                                                     PredicateKey{*name, held + arity}) &&
              !std::ranges::contains(callable(ctx, arity + 1),
                                     PredicateKey{*name, held + arity + 1});
    }
  const CellRef frame = callFrame(ctx, holds ? arity : arity + 1);
  auto made           = abi::solutionFunction(
      ctx.core, ctx.vm, "a predicate as a function", 1, arity,
      [&](RoutineAssembler &as, const std::span<const CellRef> captured,
          const std::span<const CellRef> arguments) {
        std::vector<CellRef> inputs{frame, captured.front()};
        inputs.insert(inputs.end(), arguments.begin(), arguments.end());
        const CellRef answer = as.local();
        const auto done      = as.label();
        const auto other     = as.label();
        const auto say       = [&](const bool truth) {
          as.op(OpcodeKind::BoxScalar, {as.truth(truth)}, {answer});
        };
        if (holds) {
          const CellRef depth = as.local();
          as.op(OpcodeKind::ChoiceDepth, {}, {depth});
          as.op(OpcodeKind::Choice, {other.op});
          as.op(OpcodeKind::InvokeFrame, inputs, {});
          as.op(OpcodeKind::Cut, {depth});
          say(true);
          as.jump(done).placeLabel(other);
          say(false);
          as.placeLabel(done);
          return answer;
        }
        as.op(OpcodeKind::MakeVar, {}, {answer});
        inputs.push_back(answer);
        as.op(OpcodeKind::InvokeFrame, inputs, {});
        if (ctx.lazy) {
          // Its caller is promised no value that is not evaluated yet.
          const CellRef whole = as.local();
          as.op(OpcodeKind::ForceDeep,
                          {answer,
                 as.constant(static_cast<std::int64_t>(LazyMode::Propagate))},
                          {whole});
          as.copyRef(whole, answer);
        }
        if (!boolean) return answer;
        // Vprolog writes truth as an atom.
        const CellRef truth = as.local();
        const CellRef word  = as.local();
        const CellRef test  = as.local();
        as.op(OpcodeKind::Deref, {answer}, {word});
        as.copyRef(word, truth);
        for (const bool value : {true, false}) {
          const auto next = as.label();
          as.op(OpcodeKind::Eq,
                          {word, as.constant(value ? std::string_view{"true"}
                                                   : std::string_view{"false"})},
                          {test});
          as.branchUnless(test, next);
          as.op(OpcodeKind::BoxScalar, {as.truth(value)}, {truth});
          as.placeLabel(next);
        }
        return truth;
      });
  if (!made)
    throw LogicRefusal("a predicate as a function: " + made.error().message);
  ctx.usesStreams = true;
  return op(
      ctx, scope, chain, OpcodeKind::CreateClosure,
      {made->descriptor,
       emitStreamOf(ctx, scope, chain, emitTerm(ctx, scope, chain, goal))});
}

namespace {

/// The most arguments a goal made a function takes.
constexpr std::int64_t kMostFunctionArguments = 255;

void emitMakeFunction(CompileContext &ctx, FrameScope &scope, Chain &chain,
                      const std::span<const CellRef> args) {
  const auto number = [&](const CellRef cell) {
    const auto held = ctx.stdlib.deref(cell);
    return held ? ctx.core.arena().asInt64(*held).value_or(0) : 0;
  };
  // A program may write the goal itself, with any number.
  const auto arity = number(args[1]);
  if (arity < 0 || arity > kMostFunctionArguments)
    throw LogicRefusal("a function takes 0 to " +
                       std::to_string(kMostFunctionArguments) +
                       " arguments, not " + std::to_string(arity));
  abi::SignatureType type{.kind  = abi::SignatureType::Kind::Function,
                          .name  = {},
                          .parts = std::vector<abi::SignatureType>(
                              static_cast<std::size_t>(arity) + 1)};
  if (number(args[2]) != 0)
    type.parts.back().kind = abi::SignatureType::Kind::Bool;
  const auto goal = ctx.stdlib.deref(args[0]);
  if (!goal) throw LogicRefusal("a function's goal is not a cell");
  const auto answer = [&](const CellRef function) {
    emitUnifyAnswer(ctx, scope, chain, emitTerm(ctx, scope, chain, args[3]),
                    function, false);
  };
  if (!ctx.stdlib.isVar(*goal)) {
    answer(emitFunctionValue(ctx, scope, chain, *goal, type));
    return;
  }
  // Another module may have made it a function already.
  const Label make = newLabel(ctx);
  const Label done = newLabel(ctx);
  const CellRef held =
      boundTerm(ctx, scope, chain, emitTerm(ctx, scope, chain, *goal));
  emitBranchUnless(ctx, chain,
                   op(ctx, scope, chain, OpcodeKind::Eq,
                      {held, text(ctx, chain, zigzag::runtimeObjectProbeText)}),
                   make);
  answer(held);
  emitJump(ctx, chain, done);
  placeLabel(ctx, chain, make);
  answer(emitFunctionValue(ctx, scope, chain, *goal, type));
  placeLabel(ctx, chain, done);
}

} // namespace

void emitCall(CompileContext &ctx, FrameScope &scope, Chain &chain,
              const CellRef goal, const std::span<const CellRef> extras,
              const bool partOfGoal) {
  const auto held = ctx.stdlib.deref(goal);
  if (!held) throw LogicRefusal("the goal of a call is not a cell");
  if (!ctx.stdlib.isVar(*held)) {
    const auto name = ctx.stdlib.functorOf(*held);
    if (!name)
      throw LogicRefusal(
          "type error: " + ctx.stdlib.renderTerm(*held).value_or("a call") +
          " is not callable");
    if (extras.empty()) {
      emitOpaque(ctx, scope, chain, *held);
      return;
    }
    // The goal's arguments and the added ones, each through a variable of
    // its own: a term over the clause's own cells would link them into it.
    std::vector<CellRef> variables;
    const auto pass = [&](const CellRef argument) {
      const CellRef value = emitTerm(ctx, scope, chain, argument);
      variables.push_back(ctx.stdlib.makeVar());
      scope.variableSlots.emplace(variables.back(), value);
    };
    for (const CellRef argument : ctx.stdlib.argumentsOf(*held)) pass(argument);
    for (const CellRef argument : extras) pass(argument);
    emitOpaque(ctx, scope, chain, ctx.core.vlog().makeTerm(*name, variables));
    return;
  }
  const CellRef frame = callFrame(ctx, extras.size());
  std::vector<CellRef> inputs{frame, emitTerm(ctx, scope, chain, goal)};
  if (extras.empty())
    inputs.push_back(scope.callsTerms && scope.barrier && partOfGoal
                         ? *scope.barrier
                         : depthHere(ctx, scope, chain));
  for (const CellRef argument : extras)
    inputs.push_back(emitTerm(ctx, scope, chain, argument));
  appendOp(ctx, chain, OpcodeKind::InvokeFrame, inputs);
}

bool isLibraryGoal(const PredicateKey &key) {
  if (key.name == "call")
    return key.arity >= 1 && key.arity <= kMaxCallExtras + 1;
  if (key.arity == 1 && std::ranges::contains(kTypeTests, key.name))
    return true;
  if (key.arity == 2 &&
      std::ranges::contains(kOrderTests, key.name, &OrderTest::name))
    return true;
  return std::ranges::any_of(kGoals, [&](const auto &goal) {
    return goal.first == key.name && goal.second == key.arity;
  });
}

void emitLibraryGoal(CompileContext &ctx, FrameScope &scope, Chain &chain,
                     const PredicateKey &key, const CellRef goal) {
  const auto args = ctx.stdlib.argumentsOf(goal);
  if (key.name == "call") {
    emitCall(ctx, scope, chain, args[0], std::span{args}.subspan(1));
  } else if (key.name == ";") {
    emitDisjunction(ctx, scope, chain, args[0], args[1]);
  } else if (key.name == "->") {
    emitIfThenElse(ctx, scope, chain, args[0], args[1], std::nullopt);
  } else if (key.name == "once") {
    emitIfThenElse(ctx, scope, chain, args[0], std::nullopt, std::nullopt);
  } else if (key.name == "ignore") {
    emitIfThenElse(ctx, scope, chain, args[0], std::nullopt, std::nullopt,
                   true);
  } else if (key.name == "forall") {
    emitNegation(ctx, scope, chain, [&] {
      emitGoal(ctx, scope, chain, args[0]);
      emitNegation(ctx, scope, chain,
                   [&] { emitGoal(ctx, scope, chain, args[1]); });
    });
  } else if (key.name == "findall") {
    emitFindall(ctx, scope, chain, args);
  } else if (key.name == "compare") {
    emitCompare(ctx, scope, chain, args);
  } else if (key.name == "$functor") {
    emitFunctor(ctx, scope, chain, args);
  } else if (key.name == "$args") {
    emitArguments(ctx, scope, chain, args);
  } else if (key.name == "$make") {
    emitMake(ctx, scope, chain, args);
  } else if (key.name == "$predsort") {
    emitPredicateSort(ctx, scope, chain, args);
  } else if (key.name == kMakeFunction) {
    emitMakeFunction(ctx, scope, chain, args);
  } else if (key.name == "$sort") {
    emitSort(ctx, scope, chain, args);
  } else if (const auto test =
                 std::ranges::find(kOrderTests, key.name, &OrderTest::name);
             test != kOrderTests.end()) {
    const CellRef order = emitOrder(ctx, scope, chain, args[0], args[1]);
    emitFailUnless(
        ctx, scope, chain,
        op(ctx, scope, chain, test->holds, {order, constant(ctx, chain, 0)}));
  } else {
    emitTypeTestOf(ctx, scope, chain, key.name, args[0]);
  }
}

} // namespace zigzag::vortex::logic
