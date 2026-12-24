/**
 * @file logic_lazy.cpp
 * @brief lazy/2 and lazy_value/1: a logic variable whose value is computed the
 *        first time something reads it (ext.lazy,
 *        design/vortex-module-abi-extensions.md §18).
 *
 * `lazy(X, Goal)` compiles Goal into a frame of its own, whose arguments are
 * Goal's other variables, and gives X a suspended value over a closure of that
 * frame. The frame has a fresh variable in X's place: Goal runs to its first
 * solution, and what the variable is bound to is the value.
 */
#include <algorithm>
#include <array>
#include <cstddef>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

#include "common/xanadu/vortex/logic_compile.hpp"

namespace zigzag::vortex::logic {

namespace {

constexpr std::string_view kLazy      = "lazy";
constexpr std::string_view kLazyValue = "lazy_value";
/// What a compiled lazy goal's frame is called in a refusal.
constexpr std::string_view kLazyFrame = "$lazy";

/// Goals with an effect. A lazy goal runs at a time the program does not say,
/// and again after backtracking, so it may have none.
constexpr std::array<std::string_view, 17> kEffects{
    "assert", "asserta", "assertz", "retract", "retractall", "write",
    "print",  "nl",      "format",  "writeq",  "read",       "consult",
    "halt",   "put",     "tab",     "writeln", "put_char",
};

/// The goals whose arguments, or the one at @p goalAt, are goals too.
struct GoalOfGoals {
  std::string_view name;
  std::size_t arity;
  std::optional<std::size_t> goalAt{};
};
constexpr std::array<GoalOfGoals, 9> kGoalsOfGoals{{
    {.name = ",", .arity = 2},
    {.name = ";", .arity = 2},
    {.name = "->", .arity = 2},
    {.name = "\\+", .arity = 1},
    {.name = "once", .arity = 1},
    {.name = "ignore", .arity = 1},
    {.name = "forall", .arity = 2},
    {.name = "call", .arity = 1},
    {.name = "findall", .arity = 3, .goalAt = 1},
}};

/// Refuses the first goal in reach of a lazy goal that has an effect.
class EffectSearch {
public:
  explicit EffectSearch(const CompileContext &ctx) : ctx_(ctx) {}

  /// Looks at @p goal, the goals it takes, and, once each, the clauses of the
  /// predicates it calls. A goal known only when it runs is not seen, nor is
  /// what another language's export does.
  void refuse(const CellRef goal, const bool library) {
    look(goal, library, {});
    while (!called_.empty()) {
      const auto [key, origin] = std::move(called_.back());
      called_.pop_back();
      for (const CellRef each : goalsOfClauses(ctx_, key, origin))
        look(each, origin == PredicateOrigin::Library, key.display());
    }
  }

private:
  void look(const CellRef goal, const bool library, const std::string &in) {
    const auto functor = ctx_.stdlib.functorOf(goal);
    if (!functor || ctx_.stdlib.isVar(goal)) return;
    const auto args = ctx_.stdlib.argumentsOf(goal);
    const PredicateKey key{*functor, args.size()};
    const auto origin = predicateOrigin(ctx_, key, library);
    if (origin != PredicateOrigin::Program && !library &&
        ctx_.foreign.contains(key))
      return;
    // The library's own `print` prints; a program's may do anything.
    if (origin != PredicateOrigin::Program &&
        std::ranges::contains(kEffects, std::string_view{*functor}))
      throw LogicRefusal(
          "lazy/2 cannot run " + key.display() +
          (in.empty() ? std::string{} : ", called in " + in) +
          ", which has an effect: a lazy goal runs when its value is first "
          "read, and again after backtracking");
    if (origin) {
      if (seen_.insert({key, *origin}).second)
        called_.emplace_back(key, *origin);
      return;
    }
    for (const auto &[name, arity, goalAt] : kGoalsOfGoals) {
      if (name != *functor || arity != args.size()) continue;
      for (std::size_t at = 0; at < args.size(); ++at)
        if (!goalAt || *goalAt == at) look(args[at], library, in);
    }
  }

  const CompileContext &ctx_;
  std::set<std::pair<PredicateKey, PredicateOrigin>> seen_;
  std::vector<std::pair<PredicateKey, PredicateOrigin>> called_;
};

/// The variables of @p goal other than @p answer, dereferenced, each once.
std::vector<CellRef> capturesOf(CompileContext &ctx, const CellRef goal,
                                const CellRef answer) {
  std::vector<CellRef> out;
  for (const CellRef variable : ctx.core.vlog().variablesOf(goal)) {
    const CellRef master = ctx.stdlib.deref(variable).value_or(variable);
    if (master != answer && !std::ranges::contains(out, master))
      out.push_back(master);
  }
  return out;
}

/// The closure descriptor of @p goal's frame: @p captures in, the value of
/// @p answer out.
CellRef lazyGoalClosure(CompileContext &ctx, const CellRef goal,
                        const CellRef answer,
                        const std::vector<CellRef> &captures,
                        const bool library) {
  const auto reserved = ctx.vm.reserveFrameDescriptor();
  if (!reserved)
    throw LogicRefusal("cannot reserve a frame for a lazy goal: " +
                       reserved.error().message);
  FrameScope scope;
  scope.descriptor = *reserved;
  scope.library    = library;
  scope.predicate  = PredicateKey{std::string(kLazyFrame), captures.size()};
  scope.failOp     = makeFailOp(ctx);
  for (const CellRef variable : captures)
    scope.variableSlots.emplace(variable, newLocal(ctx, scope));
  scope.barrier = newLocal(ctx, scope);

  Chain chain;
  const std::array<CellRef, 1> barrierOut{*scope.barrier};
  appendOp(ctx, chain, OpcodeKind::ChoiceDepth, {}, barrierOut);
  const CellRef slot = variableSlot(ctx, scope, chain, answer);
  emitGoal(ctx, scope, chain, goal);
  // The first solution must have bound the variable: an unbound one is no
  // value, and nothing could ever bind it.
  const CellRef unbound = newLocal(ctx, scope);
  const std::array<CellRef, 1> read{slot};
  const std::array<CellRef, 1> test{unbound};
  appendOp(ctx, chain, OpcodeKind::IsVar, read, test);
  const Label bound = newLabel(ctx);
  emitBranchUnless(ctx, chain, unbound, bound);
  const std::array<CellRef, 2> refusal{
      emitConstant(ctx, chain, false),
      emitConstant(ctx, chain,
                   "instantiation error: the goal of lazy/2 left its variable "
                   "unbound")};
  appendOp(ctx, chain, OpcodeKind::Assert, refusal);
  placeLabel(ctx, chain, bound);
  const CellRef result = newLocal(ctx, scope);
  const std::array<CellRef, 1> value{result};
  appendOp(ctx, chain, OpcodeKind::Deref, read, value);
  const std::array<CellRef, 1> self{*reserved};
  appendOp(ctx, chain, OpcodeKind::ReturnFrame, self);

  FrameDescriptorSpec spec{
      .entry       = chain.head,
      .locals      = scope.locals,
      .resultPorts = {FramePort{result, FramePortKind::Cell}}};
  ClosureDescriptorSpec closure{.frameDescriptor    = *reserved,
                                .captureStreamCount = captures.size(),
                                .maxFormalCount     = 0};
  for (std::size_t index = 0; index < captures.size(); ++index) {
    spec.argumentPorts.emplace_back(scope.locals[index], FramePortKind::Cell);
    closure.frameInputs.push_back(
        {.source = ClosureInputSource::Capture, .index = index});
  }
  if (const auto done = ctx.vm.finalizeFrameDescriptor(*reserved, spec); !done)
    throw LogicRefusal("cannot finish the frame of a lazy goal: " +
                       done.error().message);
  const auto made = ctx.vm.makeClosureDescriptor(closure);
  if (!made)
    throw LogicRefusal("cannot make a lazy goal: " + made.error().message);
  return *made;
}

} // namespace

bool isLazyGoal(const PredicateKey &key) {
  return (key.name == kLazy && key.arity == 2) ||
         (key.name == kLazyValue && key.arity == 1);
}

CellRef emitIsUnevaluated(CompileContext &ctx, FrameScope &scope, Chain &chain,
                          const CellRef slot) {
  // Deref reads through a value already computed, so the one cell left with an
  // edge on d.thunk is one that is not.
  const CellRef held = newLocal(ctx, scope);
  const std::array<CellRef, 1> inputs{slot};
  const std::array<CellRef, 1> outputs{held};
  appendOp(ctx, chain, OpcodeKind::Deref, inputs, outputs);
  const CellRef code = newLocal(ctx, scope);
  const std::array<CellRef, 3> read{held, ctx.core.mintThunkDimension(),
                                    emitConstant(ctx, chain, std::int64_t{1})};
  const std::array<CellRef, 1> named{code};
  appendOp(ctx, chain, OpcodeKind::Link, read, named);
  const CellRef there = newLocal(ctx, scope);
  const std::array<CellRef, 2> same{code, code};
  const std::array<CellRef, 1> verdict{there};
  appendOp(ctx, chain, OpcodeKind::SameCell, same, verdict);
  return there;
}

void emitLazyGoal(CompileContext &ctx, FrameScope &scope, Chain &chain,
                  const PredicateKey &key, const CellRef goal) {
  // Everything in reach of a lazy value is compiled to expect one.
  ctx.lazy        = true;
  const auto args = ctx.stdlib.argumentsOf(goal);
  if (key.arity == 1) {
    const CellRef term  = emitTerm(ctx, scope, chain, args[0]);
    const CellRef there = emitIsUnevaluated(ctx, scope, chain, term);
    emitFailUnless(ctx, scope, chain, there);
    return;
  }
  const auto answer = ctx.stdlib.deref(args[0]);
  if (!answer || !ctx.stdlib.isVar(*answer))
    throw LogicRefusal("the first argument of lazy/2 is the variable its goal "
                       "gives a value");
  if (!ctx.stdlib.functorOf(args[1]) || ctx.stdlib.isVar(args[1]))
    throw LogicRefusal("the second argument of lazy/2 is a goal, written out");
  EffectSearch{ctx}.refuse(args[1], scope.library);

  const auto captures = capturesOf(ctx, args[1], *answer);
  const CellRef descriptor =
      lazyGoalClosure(ctx, args[1], *answer, captures, scope.library);
  std::vector<CellRef> inputs{descriptor};
  for (const CellRef variable : captures) {
    const CellRef slot   = variableSlot(ctx, scope, chain, variable);
    const CellRef stream = newLocal(ctx, scope);
    const std::array<CellRef, 1> in{slot};
    const std::array<CellRef, 1> out{stream};
    appendOp(ctx, chain, OpcodeKind::StreamClear, {}, out);
    appendOp(ctx, chain, OpcodeKind::StreamAppend, in, out);
    inputs.push_back(stream);
  }
  const CellRef code = newLocal(ctx, scope);
  const CellRef lazy = newLocal(ctx, scope);
  const std::array<CellRef, 1> codeSlot{code};
  const std::array<CellRef, 1> lazySlot{lazy};
  appendOp(ctx, chain, OpcodeKind::CreateClosure, inputs, codeSlot);
  appendOp(ctx, chain, OpcodeKind::Delay, codeSlot, lazySlot);
  emitUnifyOrFail(ctx, scope, chain, variableSlot(ctx, scope, chain, *answer),
                  lazy);
}

} // namespace zigzag::vortex::logic
