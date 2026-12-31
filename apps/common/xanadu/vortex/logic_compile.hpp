/**
 * @file logic_compile.hpp
 * @brief The shared surface of Prolog/Vlog resolution lowered to Vortex graphs.
 *
 * Design (c) of the P0 logic spike: each predicate (name, arity) compiles to a
 * VM frame whose entry is a `Choice` retry chain over its clauses; body goals
 * compile inline; the extensional builtins (data that lives in C++ state) are
 * read through one accessor opcode, `RelationNext`, by a retry loop that is
 * itself graph. A solution driver runs the compiled query on the VM.
 *
 * This header is the only place the cards P1-P4 meet. Every function declared
 * here is defined by exactly one card, in that card's own file, so no card
 * edits another's file or this header. Until its card lands, a definition is a
 * stub that throws LogicRefusal carrying the library's existing "unavailable"
 * text.
 *
 * Emission convention: goals are emitted FORWARD into a Chain. An emitter
 * appends ops to the chain's tail; a failing test branches to
 * FrameScope::failOp; success falls through to whatever is appended next.
 * Jump targets are Labels, which may be placed before or after the ops that
 * target them (see newLabel).
 *
 * Ownership of each declaration is the "Owner:" line above it.
 */
#ifndef COMMON_XANADU_VORTEX_LOGIC_COMPILE_HPP
#define COMMON_XANADU_VORTEX_LOGIC_COMPILE_HPP

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <variant>
#include <vector>

#include "common/xanadu/vortex/module_signature.hpp"
#include "common/xanadu/vortex/predicate_key.hpp"
#include "common/xanadu/vortex/vortex_core.hpp"
#include "common/xanadu/vortex/vortex_stdlib.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"

namespace zigzag::vortex::abi {
struct ResolvedLink;
}

namespace zigzag::vortex::logic {

class ClauseIndexCache;

/// The text VortexStdLib::solve has always thrown; stubs extend it with the
/// card that owes the form, never replace it.
inline constexpr std::string_view kLogicUnavailable =
    "Vortex logic execution is unavailable: VM resolution lowering is not "
    "implemented";

/// A refusal to lower or run a logic form. Derives from std::logic_error so
/// callers that already catch the library's refusal keep catching it.
class LogicRefusal : public std::logic_error {
public:
  using std::logic_error::logic_error;
};

/// Throws LogicRefusal "<kLogicUnavailable> (<owner card>: <what>)".
[[noreturn]] void refuseUnlowered(std::string_view ownerCard,
                                  std::string_view what);

// -- Limits a solve runs under ----------------------------------------------
// Declared here, not file-local to the compiler, because the module ABI's
// query entry runs a solve under the same raised limits and renders its
// bindings with the same cycle test (vortex-module-abi.md PR-18).

// Nesting depth of simultaneously active frames one solve may reach. The old
// solver stopped silently at 1000, which truncated solutions; recursion here is
// bounded by the cycle budget, and this cap only keeps a runaway frame stack
// from exhausting memory before the budget does.
inline constexpr std::size_t kLogicMaxFrameDepth = 1'000'000;

// Frame size caps. All of a predicate's clauses share one frame, so a fact
// table of thousands of clauses or a large list literal puts thousands of
// locals in one descriptor; the VM defaults (4096 locals, 8192 records) are
// sized for hand-written graphs, and the old solver had no such cap. Locals
// are pooled and the unify flag is shared, so these only bound genuinely many
// distinct clause variables.
inline constexpr std::size_t kLogicMaxLocalsPerFrame = 65'536;
inline constexpr std::size_t kLogicMaxDescriptorRecords =
    2 * kLogicMaxLocalsPerFrame;

/// What a cyclic binding renders as.
inline constexpr std::string_view kCyclicText = "<cyclic>";

/// Raises the frame limits for one compile or solve and puts them back. Raises
/// only: a caller that configured more keeps it.
class FrameLimitScope {
public:
  explicit FrameLimitScope(VortexVM &vm) : vm_(vm), saved_(vm.frameLimits()) {
    FrameLimits raised = saved_;
    raised.maxDepth    = std::max(raised.maxDepth, kLogicMaxFrameDepth);
    // Never decremented by the VM, so a long-lived VM would otherwise run out
    // across many solves.
    raised.maxBackingCells = std::numeric_limits<std::size_t>::max();
    raised.maxLocalsPerFrame =
        std::max(raised.maxLocalsPerFrame, kLogicMaxLocalsPerFrame);
    raised.maxDescriptorRecords =
        std::max(raised.maxDescriptorRecords, kLogicMaxDescriptorRecords);
    vm_.setFrameLimits(raised);
  }
  ~FrameLimitScope() { vm_.setFrameLimits(saved_); }
  FrameLimitScope(const FrameLimitScope &)            = delete;
  FrameLimitScope &operator=(const FrameLimitScope &) = delete;
  FrameLimitScope(FrameLimitScope &&)                 = delete;
  FrameLimitScope &operator=(FrameLimitScope &&)      = delete;

private:
  VortexVM &vm_;
  FrameLimits saved_;
};

/// True when @p term reaches itself. Unification has no occurs check, so
/// `X = f(X)` binds a rational tree; rendering one recurses without end.
/// Iterative, so a 100,000-element acyclic list does not take the stack down.
/// @p path and @p cleared carry what earlier calls proved, across the terms of
/// one solution.
[[nodiscard]] bool isCyclic(const VortexStdLib &stdlib, CellRef term,
                            std::unordered_set<CellRef> &path,
                            std::unordered_set<CellRef> &cleared);

// -- Relations (extensional builtins) ----------------------------------------

/// What a provider is asked: the RelationNext opcode's inputs after the key.
struct RelationRequest {
  /// The goal's argument cells, not dereferenced. A provider derefs them:
  /// unbound = wildcard, bound = filter or point lookup, an ill-typed bound
  /// argument = exhausted.
  std::span<const CellRef> arguments;
  /// First candidate to consider. Opaque to the graph; 0 on the first call.
  std::size_t position{};
  /// Candidate bound fixed by the first call (the arena cellCount snapshot),
  /// so a scan that mints answer cells does not chase its own tail. Nullopt on
  /// the first call, which means "take the snapshot now"; an empty relation
  /// then answers with a present limit of 0, which is not the same thing.
  std::optional<std::size_t> limit;
};

/// One matching tuple. `cells` holds exactly one fresh answer cell per
/// argument (arity() of them); the graph unifies each with its argument.
struct RelationAnswer {
  std::size_t nextPosition{};
  std::size_t limit{};
  std::vector<CellRef> cells;
};

/// A read-only accessor over host state. It does no resolution: it returns the
/// first matching tuple at or after request.position and nothing else.
class RelationProvider {
public:
  virtual ~RelationProvider()                              = default;
  [[nodiscard]] virtual std::size_t arity() const noexcept = 0;
  /// Nullopt means exhausted.
  [[nodiscard]] virtual std::optional<RelationAnswer>
  next(const RelationRequest &request) = 0;
};

/// name/arity -> provider. Filled by registerStdlibRelations (P3) and
/// registerArenaRelations (P4); read by the dispatch and by
/// installRelationProvider.
class RelationRegistry {
public:
  /// Registers @p provider under @p name and provider->arity(). A second
  /// registration of the same key replaces the first (later card wins).
  RelationRegistry *add(std::string name,
                        std::unique_ptr<RelationProvider> provider) {
    PredicateKey key{std::move(name), provider->arity()};
    providers_[std::move(key)] = std::move(provider);
    return this;
  }
  [[nodiscard]] RelationProvider *find(const PredicateKey &key) const {
    const auto it = providers_.find(key);
    return it == providers_.end() ? nullptr : it->second.get();
  }
  [[nodiscard]] std::size_t size() const noexcept { return providers_.size(); }
  [[nodiscard]] std::vector<PredicateKey> keys() const {
    std::vector<PredicateKey> out;
    out.reserve(providers_.size());
    for (const auto &entry : providers_) out.push_back(entry.first);
    return out;
  }

private:
  std::map<PredicateKey, std::unique_ptr<RelationProvider>> providers_;
};

// -- Compile context ----------------------------------------------------------

/// Everything the lowering reads of one VortexStdLib, built by
/// VortexStdLib::logicContext (logic_solve.cpp). Ops are minted only through
/// `vm`, the stdlib's own VM: a temporary VM would disable the core's write
/// guard (spike R11).
/// A Routine or Generator export of another module called as a predicate
/// (OAF-23): a goal of its arity plus one passes the first arguments as its
/// actuals and unifies the last with each item of its answer, one per retry.
struct ForeignPredicate {
  /// The frame or closure descriptor the call enters.
  CellRef descriptor{};
  bool closure{false};
  /// Per actual: the frame port takes the value itself, not a stream of it.
  std::vector<bool> cellPorts;
  /// The answer is a stream whose items are retried, not one value.
  bool streamAnswer{true};
  /// Who the goal calls, for the op's label.
  std::string label;
  /// A module's dependency binding: the goal is a LinkedCall through it, so
  /// the context resolves the callee in its instance, never the published
  /// descriptor itself.
  std::optional<CellRef> binding;
  /// The callee runs from an instance's image, so only a binding reaches it.
  bool image{false};
  /// The callee can answer lazily, one item for each retry.
  bool lazyAnswers{false};
  /// Per actual: the callee takes an unevaluated value there. May be shorter.
  std::vector<bool> lazyFormals;
  /// Another logic module's predicate: the goal passes every argument as the
  /// term it is and has no answer argument, since the callee unifies with
  /// the goal's own variables. The goal succeeds once per solution.
  bool predicate{false};
  /// A signed call's frame (signed_call.hpp): each argument passes as the one
  /// value it is, a list whole, and the frame makes of it what its signature
  /// says.
  bool whole{false};
  /// The type of each parameter, where the call's signature says: an argument
  /// for a function names the predicate to call (emitFunctionValue).
  std::vector<abi::SignatureType> parameters{};
};

struct CompileContext {
  VortexCore &core;
  VortexVM &vm;
  VortexStdLib &stdlib;
  /// Null when no store is bound; the store providers then answer "no
  /// solutions" or walk home, as the old solver did.
  const xanadu::Store *store{nullptr};
  /// The program's predicate cells, matched to a goal by NAME, as
  /// `core.arena().textOf(pred) == functor`.
  std::vector<CellRef> candidatePredicates;
  /// The library's predicate cells: std:prolog's, then std:logic's own, the
  /// first with clauses of a goal's name and arity answering it. A
  /// goal of the program finds one when the program has no clauses of its
  /// name and arity; a goal of the library finds the library's first, so a
  /// program that defines its own reverse/2 changes nothing inside it.
  std::vector<CellRef> libraryPredicates;
  /// VM cycle budget for one solve. Real, not the 100000 vm.run default.
  std::size_t maxCycles{};
  RelationRegistry relations;
  /// Adds every predicate @p module exports to libraryPredicates.
  void addLibraryModule(CellRef module);
  /// Compiled predicate frames. Entry-first protocol: a predicate's frame
  /// descriptor is registered here BEFORE its body is compiled, so recursion
  /// and mutual recursion can refer to it. Owner: P1.
  std::unordered_map<PredicateKey, CellRef, PredicateKeyHash> frames;
  /// The same for the library's predicates.
  std::unordered_map<PredicateKey, CellRef, PredicateKeyHash> libraryFrames;
  /// Some compiled goal holds a list in a register, so the query's cursor
  /// must own the VM's streams before its first choice point.
  bool usesStreams{false};
  /// The goals of the query being compiled, and the names the program and the
  /// query hold, gathered when a goal first calls another held in a term.
  std::vector<CellRef> queryGoals;
  std::optional<std::unordered_set<std::string>> mentions;
  /// Imported callables called as predicates, by their goal's key.
  std::unordered_map<PredicateKey, ForeignPredicate, PredicateKeyHash> foreign;
  /// Whether a goal may meet a lazy value (ext.lazy): unification then forces
  /// one it meets (UnifyLazy), and what reads a term evaluates it first. Set
  /// when this core has a dimension for lazy values, so a program on a core
  /// where nothing is lazy compiles exactly as it always did.
  bool lazy{false};
  /// The program's clauses of each predicate and their first-argument indexes
  /// (logic_clause_index.hpp). A context makes its own on first use; a module
  /// instance hands every context of it the same one, so a query does not walk
  /// the clauses again.
  mutable std::shared_ptr<ClauseIndexCache> clauseCache;
};

/// Forward-emission cursor. Empty until the first op is appended.
struct Chain {
  std::optional<CellRef> head;
  std::optional<CellRef> tail;
};

/// A jump target. See newLabel for when it may be placed.
struct Label {
  CellRef op{};
};

/// The predicate frame being compiled, as seen by clause and goal emitters.
struct FrameScope {
  PredicateKey predicate;
  /// Its descriptor, which ReturnFrame names.
  CellRef descriptor{};
  /// The clauses are the library's: its goals find the library first.
  bool library{false};
  /// The shared Fail op: a failing test branches here.
  CellRef failOp{};
  /// Frame-local slots. Argument port i is `locals[i]` (read it with
  /// argumentPort); variables, temporaries and the barrier follow.
  std::vector<CellRef> locals;
  /// call/N's frame, whose goals are held in terms: a goal in a variable is
  /// part of the goal called, so a cut in it cuts to this frame's barrier.
  bool callsTerms{false};
  /// Cut barrier slot, written by `ChoiceDepth`. P1 sets it at every predicate
  /// frame entry AND in the query-level scope that lowerQuery builds, so it is
  /// engaged whenever a card sees a scope. P2 never reads it: use emitCut,
  /// openNegationScope and closeNegationScope.
  std::optional<CellRef> barrier;
  /// Dereferenced clause/query variable cell -> its local slot. emitClause
  /// clears it on entry (every clause is a fresh renaming per activation) and
  /// nothing else clears it.
  std::unordered_map<CellRef, CellRef> variableSlots;
  /// The frame's one shared unify-result local: every head unify writes its
  /// Bool here and the very next branch consumes it, so one slot serves the
  /// whole frame instead of one per unify. Survives emitClause's clear of
  /// variableSlots (it is a frame property, not a clause renaming).
  std::optional<CellRef> scratchOk;
  /// Term temporaries free for reuse: a slot whose value was consumed is
  /// handed back instead of growing the frame. Reset by emitClause together
  /// with variableSlots, because a temporary freed in one clause may still be
  /// live on the other clause's branch.
  std::vector<CellRef> freeTemps;
};

// -- Compilation services (Owner: P1, logic_compile_core.cpp) -----------------
// P2 and P3 emit through these, so they are declared here and not in P2's/P3's
// files.

/// Appends one op to @p chain, spin-linked after the tail, and returns it.
CellRef appendOp(CompileContext &ctx, Chain &chain, OpcodeKind kind,
                 std::span<const CellRef> inputs  = {},
                 std::span<const CellRef> outputs = {});

/// A fresh frame-local slot (temporary) in @p scope.
CellRef newLocal(CompileContext &ctx, FrameScope &scope);

/// A scalar a graph can carry as a constant.
using ScalarConstant = std::variant<std::int64_t, double, std::string, bool>;

/// A static cell holding @p value, usable as an op input anywhere in @p chain.
/// Numbers are scalar cells (makeScalarCell), text is a text cell. Needed for
/// the zero-divisor guard, numeric conversion, boxing an arithmetic result and
/// the relation key and start position.
CellRef emitConstant(CompileContext &ctx, Chain &chain,
                     const ScalarConstant &value);

/// Port @p index of @p scope's frame: `scope.locals[index]`. Nullopt past the
/// predicate's arity.
[[nodiscard]] std::optional<CellRef> argumentPort(const FrameScope &scope,
                                                  std::size_t index);

/// Head-argument rule. A head argument that is a variable seen for the first
/// time IS its port: call this, which records the port as the variable's slot
/// and emits nothing. Returns false (and changes nothing) if the variable
/// already has a slot; the caller then emits `Unify port, variableSlot`. Any
/// other head argument is built with emitTerm and unified with the port. In a
/// body, variableSlot mints a fresh `MakeVar` instead.
bool bindArgumentPort(FrameScope &scope, CellRef variable, std::size_t index);

/// The slot of variable @p variable (deref'd), minting it with `MakeVar` into
/// @p chain on first occurrence.
CellRef variableSlot(CompileContext &ctx, FrameScope &scope, Chain &chain,
                     CellRef variable);

/// Emits ops building @p term (variables from variableSlot, ground parts as
/// static cells, compound parts with MakeTerm, post-order) and returns the
/// slot holding it.
CellRef emitTerm(CompileContext &ctx, FrameScope &scope, Chain &chain,
                 CellRef term);

/// Appends `Unify a, b -> ok; Not; Branch -> failOp`.
void emitUnifyOrFail(CompileContext &ctx, FrameScope &scope, Chain &chain,
                     CellRef a, CellRef b);

/// The value of the cell in @p slot, evaluated: to its outermost layer, or,
/// with @p deep, every part of it. @p slot itself where nothing is lazy.
/// A lazy value whose goal fails fails here.
CellRef emitForced(CompileContext &ctx, FrameScope &scope, Chain &chain,
                   CellRef slot, bool deep);

/// @p value as another language takes it: the Boolean where it is `true` or
/// `false`, which Vprolog writes as atoms, and anything else as it is.
CellRef emitBooleanArgument(CompileContext &ctx, FrameScope &scope,
                            Chain &chain, CellRef value);

/// Appends `Not; Branch -> failOp` on the Bool in @p ok.
void emitFailUnless(CompileContext &ctx, FrameScope &scope, Chain &chain,
                    CellRef ok);

/// A fresh, unplaced jump target. It may be targeted by emitChoice, emitJump,
/// emitBranchIf and emitBranchUnless BEFORE or AFTER it is placed, so forward
/// targets (a clause chain's next alternative) and backward targets (a loop
/// head: `placeLabel; RelationNext ...; Choice -> label`) are both expressible.
/// Placing it appends a landing op to the chain, which the following ops
/// continue from. Placing a label twice, or leaving a targeted label unplaced
/// when the frame is finished, is a LogicRefusal.
Label newLabel(CompileContext &ctx);
void placeLabel(CompileContext &ctx, Chain &chain, Label label);
/// Appends `Choice target`.
CellRef emitChoice(CompileContext &ctx, Chain &chain, Label target);
/// Appends a `Collect` that ends at @p end: until then `Keep` adds copies of
/// terms to @p out, a stream, and they outlive backtracking.
CellRef emitCollect(CompileContext &ctx, Chain &chain, Label end, CellRef out);
/// Appends an unconditional `Jump target`.
CellRef emitJump(CompileContext &ctx, Chain &chain, Label target);
/// Appends a `Branch` to @p target taken when the Bool in @p condition is true
/// (emitBranchIf) or false (emitBranchUnless).
CellRef emitBranchIf(CompileContext &ctx, Chain &chain, CellRef condition,
                     Label target);
CellRef emitBranchUnless(CompileContext &ctx, Chain &chain, CellRef condition,
                         Label target);

// -- Cut (Owner: P1) ----------------------------------------------------------
// Semantics, from the old solver (e9090999^ vortex_stdlib.cpp:405, 795, 1371,
// 4331): a clause body's `!` cuts the alternatives of that predicate call (its
// remaining clauses and every choice its earlier goals left) and keeps the
// bindings; the caller's choices survive. A query-level `!` has frame id 1,
// which no clause matches, so it cuts every pending alternative of the query
// to its left and the goals to its right still run. `\+ G` runs G in a nested
// solve with its own cut state, so a `!` inside G cuts only G's alternatives;
// the old code seeds that nested goal's frame id with the NEXT unassigned
// frame id, which collides with the first predicate called inside G, and I
// could not determine whether that was intended. The specified behaviour here
// is the clean one: a cut inside `\+` is local to the negation.

/// Appends `Cut barrier` for the current scope's barrier. A scope without a
/// barrier is a LogicRefusal.
CellRef emitCut(CompileContext &ctx, FrameScope &scope, Chain &chain);

/// What openNegationScope displaced.
struct NegationScope {
  CellRef barrier{};
  std::optional<CellRef> outer;
};

/// For `\+ G`: allocates a fresh slot, appends `ChoiceDepth -> slot`, and makes
/// it @p scope's barrier so that emitGoal(G) lowers a `!` inside G to a cut
/// local to the negation. The caller then appends `Choice CONT`, G, a cut to
/// `.barrier` (emitCutTo) and `Fail`. Restore the outer barrier with
/// closeNegationScope.
NegationScope openNegationScope(CompileContext &ctx, FrameScope &scope,
                                Chain &chain);
void closeNegationScope(FrameScope &scope, const NegationScope &negation);
/// Appends `Cut barrier` for an explicit barrier slot (negation's final cut).
CellRef emitCutTo(CompileContext &ctx, Chain &chain, CellRef barrier);
/// The Fail op a frame's failing tests branch to, one for each frame.
[[nodiscard]] CellRef makeFailOp(CompileContext &ctx);

// -- Lazy values (ext.lazy, logic_lazy.cpp) -----------------------------------

/// lazy/2 and lazy_value/1, unless the program has clauses of its own for
/// them.
[[nodiscard]] bool isLazyGoal(const PredicateKey &key);
/// `lazy(X, Goal)` unifies X with a value that is not computed yet: the first
/// time something reads it, Goal runs to its first solution, which must bind
/// X. When it fails, whatever read the value fails. `lazy_value(X)` holds for
/// such a value that nothing has read yet, and does not read it.
void emitLazyGoal(CompileContext &ctx, FrameScope &scope, Chain &chain,
                  const PredicateKey &key, CellRef goal);
/// Whether what @p slot holds, dereferenced, is a lazy value not evaluated
/// yet: a slot for BranchFalse to read.
[[nodiscard]] CellRef emitIsUnevaluated(CompileContext &ctx, FrameScope &scope,
                                        Chain &chain, CellRef slot);

// -- Query lowering and driving (Owner: P1, logic_compile_core.cpp) -----------

/// A compiled conjunction: run from `entry`; reaching `haltOp` is a solution;
/// failing into `failOp` backtracks.
struct LoweredQuery {
  CellRef entry{};
  CellRef haltOp{};
  CellRef failOp{};
  /// Query variables in the old solver's collectVariables order (depth first
  /// over the goal terms, deref-aware, cycle-safe, anonymous included), with
  /// the cell that holds each at run time.
  std::vector<std::pair<CellRef, CellRef>> variables;
};

/// Compiles @p goals and the transitive closure of predicates reachable from
/// them. An empty @p goals lowers to a query that reaches haltOp at once.
[[nodiscard]] LoweredQuery lowerQuery(CompileContext &ctx,
                                      std::span<const CellRef> goals);

/// What a call to SolutionDriver::next() ended with. Exhaustion and a spent
/// cycle budget are different results on purpose: the old drivers read both as
/// "no more solutions" (spike R10).
enum class DriveOutcome : std::uint8_t {
  Solution,    ///< Bindings are live; read them with SolutionDriver::solution.
  Exhausted,   ///< The search space is finished.
  BudgetSpent, ///< maxCycles ran out first; more solutions may exist.
};

/// Runs a LoweredQuery on ctx.vm. Resume is "fail into the last choice": next()
/// after a Solution backtracks for the following one. Bindings are live only
/// between next() returning Solution and the following next()/stop()/dtor, the
/// contract onSolution has always had. The destructor releases the outer arena
/// mark (so cells minted during the search are gone, as before) and restores
/// the frame limits it raised.
class SolutionDriver {
public:
  SolutionDriver(CompileContext &ctx, const LoweredQuery &query);
  ~SolutionDriver();
  SolutionDriver(const SolutionDriver &)            = delete;
  SolutionDriver &operator=(const SolutionDriver &) = delete;

  [[nodiscard]] DriveOutcome next();
  /// The current solution's bindings/varMap/formatted. Valid after Solution.
  [[nodiscard]] LogicSolution solution() const;
  /// Cuts the remaining search (onSolution returned false or maxSolutions hit).
  void stop();

private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

/// The one entry VortexStdLib::solve will call once P1 lands: lower, drive,
/// call @p onSolution per solution while its bindings are live, stop at
/// @p maxSolutions or when it returns false, and throw (std::runtime_error) on
/// a spent budget. Empty @p goals returns true without calling back, as the
/// pre-cutoff solve() did.
bool compileAndRunQuery(
    CompileContext &ctx, std::span<const CellRef> goals,
    const std::function<bool(const LogicSolution &)> &onSolution,
    std::size_t maxSolutions);

// -- Builtins (Owner: P2, logic_compile_builtins.cpp) -------------------------

/// True for the control and arithmetic builtins P2 lowers: true/0, fail/0, !/0,
/// is/2, < > =< >= =:= =\= (/2), \+/1, \=/2.
[[nodiscard]] bool isControlBuiltin(const PredicateKey &key);

/// Emits @p goal (a builtin for which isControlBuiltin is true).
void emitControlBuiltin(CompileContext &ctx, FrameScope &scope, Chain &chain,
                        const PredicateKey &key, CellRef goal);

/// `\+`: emits @p test, which fails when its goal does not hold, and goes on
/// only when it failed; its bindings are undone either way.
void emitNegation(CompileContext &ctx, FrameScope &scope, Chain &chain,
                  const std::function<void()> &test);

// -- Prolog's library (logic_compile_library.cpp) -----------------------------

/// True for the goals the library stands on that no clause can say: ;/2,
/// ->/2, call/1-8, once/1, ignore/1, forall/2, findall/3, the type tests, the
/// standard order (==, \==, @<, @>, @=<, @>=, compare/3) and the library's
/// own `$` goals.
[[nodiscard]] bool isLibraryGoal(const PredicateKey &key);

/// '$function'(Goal, Arity, Boolean, Function): Function is Goal as a function
/// of Arity arguments, which answers a Boolean when Boolean is 1
/// (emitFunctionValue), or Goal itself when it is a function already. Vprolog
/// writes it into the clauses of a predicate that declares such an answer.
inline constexpr std::string_view kMakeFunction = "$function";

/// Emits @p goal (one for which isLibraryGoal is true).
void emitLibraryGoal(CompileContext &ctx, FrameScope &scope, Chain &chain,
                     const PredicateKey &key, CellRef goal);

/// Calls the goal @p goal names with @p extras added to its arguments. One
/// known now is emitted in place; one a variable holds goes through call/N's
/// frame, which finds the predicate by name and arity when it runs. A cut in
/// the goal is its own, unless it is @p partOfGoal of a goal being called.
void emitCall(CompileContext &ctx, FrameScope &scope, Chain &chain,
              CellRef goal, std::span<const CellRef> extras,
              bool partOfGoal = false);

// -- Relations (Owner: P3 machinery, logic_relations.cpp; providers: P3, P4) --

/// Registers vortex_module/1, vortex_function/1-2 (+ stdlib_ aliases),
/// vortex_instruction/4, vortex_contract/4, vortex_param/5, setting/2,
/// setting_shape/2, setting_default/2, transclude/3, xanalink/3. (P3)
void registerStdlibRelations(RelationRegistry &registry, VortexStdLib &stdlib);

/// Registers cell_value/2, cell_link/4, cell_span/3, bridge_edge/2-3, and the
/// lens and SQL fact enumerations that ride on them. (P4,
/// logic_relations_arena.cpp)
void registerArenaRelations(RelationRegistry &registry, VortexStdLib &stdlib);

/// Emits the retry loop around RelationNext for @p goal, whose key is in
/// ctx.relations: positions and limit in pre-Choice locals, `Choice` retry,
/// one Unify per argument. (P3, logic_relations.cpp)
void emitRelationGoal(CompileContext &ctx, FrameScope &scope, Chain &chain,
                      const PredicateKey &key, CellRef goal);

/// @p link as a foreign predicate, or nothing when its arity is not fixed
/// or it answers on more than one port. Owner: OAF-23,
/// logic_compile_builtins.cpp.
[[nodiscard]] std::optional<ForeignPredicate>
foreignPredicateOf(const VortexVM &vm, const abi::ResolvedLink &link,
                   std::string label);

/// The goal that calls @p link as @p name: a predicate's own arity, or one
/// more than a callable's, for its answer.
[[nodiscard]] PredicateKey foreignKey(std::string name,
                                      const abi::ResolvedLink &link);

/// Emits the call of @p goal's foreign predicate (ctx.foreign) and the
/// retry over its answer: each item unified with the goal's last argument
/// under a `Choice` that takes the next. An arithmetic expression passes its
/// value and any other argument the term it is; a variable must be bound by
/// then. Another logic module's predicate takes every argument as it is and
/// binds the goal's own variables.
/// The items of the stream @p answer one at a time: a register naming the
/// first, and the next on each retry; no item fails.
[[nodiscard]] CellRef emitEachItem(CompileContext &ctx, FrameScope &scope,
                                   Chain &chain, CellRef answer);
/// Unifies @p target with an answer from another language: a Boolean is the
/// atom Vprolog writes it as. @p mayBeLazy: the answer may be a value not
/// evaluated yet, which is unified as it is.
void emitUnifyAnswer(CompileContext &ctx, FrameScope &scope, Chain &chain,
                     CellRef target, CellRef item, bool mayBeLazy);
/// A stream of @p value, or an empty one.
[[nodiscard]] CellRef emitStreamOf(CompileContext &ctx, FrameScope &scope,
                                   Chain &chain, std::optional<CellRef> value);
/// The goal @p goal, a predicate's name or a goal that lacks its last
/// arguments, as a function of type @p type another language can call: a
/// register naming a closure that calls it as call/N does, with one argument
/// more for the answer. Where a predicate of that name takes no such argument
/// and the function answers a Boolean, it answers whether the goal holds.
[[nodiscard]] CellRef emitFunctionValue(CompileContext &ctx, FrameScope &scope,
                                        Chain &chain, CellRef goal,
                                        const abi::SignatureType &type);

void emitForeignGoal(CompileContext &ctx, FrameScope &scope, Chain &chain,
                     const PredicateKey &key, CellRef goal);

/// Connects ctx.relations to the VM's relation hook. The hook itself is O1's
/// (`VortexVM::setRelationProvider`); this is the single place that adapts to
/// its final signature. (P3, logic_relations.cpp)
void installRelationProvider(CompileContext &ctx);

// -- User predicates (Owner: P1, logic_compile_core.cpp) ----------------------

/// Where a goal's clauses are.
enum class PredicateOrigin : std::uint8_t { Program, Library };

/// Whose clauses answer @p key: the program's, or the library's when the
/// program has none of its name and arity (the other way round when
/// @p fromLibrary). Nullopt when neither has a predicate of that name.
[[nodiscard]] std::optional<PredicateOrigin>
predicateOrigin(const CompileContext &ctx, const PredicateKey &key,
                bool fromLibrary);

/// The goals in the clauses of @p key in @p origin, clause by clause.
[[nodiscard]] std::vector<CellRef> goalsOfClauses(const CompileContext &ctx,
                                                  const PredicateKey &key,
                                                  PredicateOrigin origin);

/// The program's clauses of @p key in clause order, remembered in
/// ctx.clauseCache.
[[nodiscard]] const std::vector<CellRef> &
programClauses(const CompileContext &ctx, const PredicateKey &key);

/// Emits the body of @p key's frame as a first-argument index over
/// @p clauses (programClauses), when there are enough of them and not too many
/// need compiling (logic_clause_index.cpp). False, with nothing emitted, when
/// the predicate keeps its retry chain.
[[nodiscard]] bool emitIndexedClauses(CompileContext &ctx, FrameScope &scope,
                                      Chain &chain, const PredicateKey &key,
                                      const std::vector<CellRef> &clauses);

/// Connects the first-argument indexes of ctx.clauseCache to the VM's relation
/// hook. Called by installRelationProvider.
void installClauseIndexes(CompileContext &ctx);

/// Emits `InvokeFrame descriptor, args...` for @p goal, compiling the
/// predicate's frame first if it is not in ctx.frames.
void emitUserCall(CompileContext &ctx, FrameScope &scope, Chain &chain,
                  const PredicateKey &key, CellRef goal);

/// The frame descriptor of @p key's clauses in @p origin, compiled on first
/// use (entry-first, so recursion closes).
[[nodiscard]] CellRef compilePredicateFrame(CompileContext &ctx,
                                            const PredicateKey &key,
                                            PredicateOrigin origin);

/// The frame descriptor of @p key in ctx.frames, its body emitted by @p body
/// on first use; for a predicate that is no clauses, as call/N is.
[[nodiscard]] CellRef
compileFrame(CompileContext &ctx, const PredicateKey &key,
             const std::function<void(FrameScope &, Chain &)> &body);

/// Appends the return of @p scope's frame.
void emitFrameReturn(CompileContext &ctx, const FrameScope &scope,
                     Chain &chain);

/// What the dispatch does with a functor nobody owns (no candidate predicate
/// matched by name, no builtin, no relation). The old solver failed silently
/// here: no candidate, so the goal simply had no solutions and raised nothing.
/// P1 emits a branch to scope.failOp and raises no error. Until then it
/// refuses naming the predicate.
void emitUnknownPredicate(CompileContext &ctx, FrameScope &scope, Chain &chain,
                          const PredicateKey &key);

/// A goal that is not a term (an unbound variable or other non-callable cell).
/// The old solver did `if (!functorOf(goal)) return true;`: it skipped the
/// goal and went on with the next one, with no error and no failure. P1
/// emits nothing for it, so control falls through to the following goal.
void emitNonTermGoal(CompileContext &ctx, FrameScope &scope, Chain &chain,
                     CellRef goal);

/// One clause of a predicate chain: head unification then body goals then
/// ReturnFrame, appended to @p chain. Clears scope.variableSlots on entry.
/// @p last is true for the final clause, which pushes no `Choice`.
void emitClause(CompileContext &ctx, FrameScope &scope, Chain &chain,
                CellRef clause, bool last);

// -- Dispatch (Owner: P0, final; logic_dispatch.cpp) --------------------------

/// A fresh context for @p stdlib: candidates, store, budget, and the relation
/// registry filled by both register functions.
[[nodiscard]] CompileContext
makeCompileContext(VortexCore &core, VortexVM &vm, VortexStdLib &stdlib,
                   std::span<const CellRef> customPredicates,
                   std::size_t maxCycles);

/// Emits @p goal by the lookup order user predicates (P1), control and
/// arithmetic builtins (P2), extensional relations (P3, P4). An unowned
/// functor/arity goes to emitUnknownPredicate (P1), which names it in its
/// refusal until P1 decides otherwise.
void emitGoal(CompileContext &ctx, FrameScope &scope, Chain &chain,
              CellRef goal);

} // namespace zigzag::vortex::logic

#endif // COMMON_XANADU_VORTEX_LOGIC_COMPILE_HPP
