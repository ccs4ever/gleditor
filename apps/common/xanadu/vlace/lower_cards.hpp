/**
 * @file lower_cards.hpp
 * @brief Every function a lowering card L1-L8 fills in, grouped by card, plus
 *        the dispatch entry points (lower_dispatch.cpp) that call them.
 *
 * Written once by card L0. Each card replaces the bodies of its own functions
 * in its own file and never edits this header; the stubs refuse with today's
 * "VM lowering is not implemented for VLace <what>" text until filled.
 * `/data/git/gleditor-restore/.logs/w2/L-stub-table.md` lists, per card, each
 * function, its file and the dispatch site that calls it.
 */
#ifndef COMMON_XANADU_VLACE_LOWER_CARDS_HPP
#define COMMON_XANADU_VLACE_LOWER_CARDS_HPP

#include <cstdint>
#include <expected>
#include <functional>
#include <iosfwd>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "common/xanadu/vlace/driver.hpp"
#include "common/xanadu/vlace/lower_context.hpp"
#include "common/xanadu/vortex/module_signature.hpp"
#include "common/xanadu/vortex/worker_context.hpp"

namespace xanadu::vlace::lower {

/// How a pattern reports a mismatch. The caller (the `case` lowering, or a
/// lambda's parameter prologue) mints `join` with ctx.mintLabel() BEFORE
/// lowering the pattern. Every test the pattern emits is
/// `ctx.branchIfFalse(test, site.join)`, and the pattern appends each branch op
/// it emitted to `branches`. Nothing needs patching afterwards: the caller
/// places `join` (ctx.placeLabel) at the start of whatever runs on a mismatch,
/// once, after the matched path has jumped past it. Variables bind in the
/// innermost scope of the context as the pattern is lowered; on a mismatch
/// path they are unreachable, so a failed alternative leaves no binding.
struct PatternSite {
  Operand scrutinee;
  zigzag::CellRef join;                  ///< where every mismatch lands
  std::vector<zigzag::CellRef> branches; ///< the branch ops emitted so far
};

// =============================================================================
// Dispatch (lower_dispatch.cpp, card L0): one entry per AST node kind. Each
// case calls the card function named in the comment on the case.
// =============================================================================

[[nodiscard]] Lowered<Operand> lowerExpr(LowerContext &ctx, const ExprNode &e);

/// Lower a pattern against `site.scrutinee`, binding its variables in the
/// innermost scope of @p ctx and recording mismatch branches in `site`.
[[nodiscard]] Lowered<void>
lowerPattern(LowerContext &ctx, const PatternNode &p, PatternSite &site);

[[nodiscard]] Lowered<void> lowerDecl(LowerContext &ctx, const Decl &d,
                                      SourceLocation loc = {});

/// Declarations in order, then the trailing expression if any (nullopt when
/// the program has none).
[[nodiscard]] Lowered<std::optional<Operand>> lowerProgram(LowerContext &ctx,
                                                           const Program &prog);

/// The names no scope binds: top-level values (L2), record field accessors
/// (L4), then IO builders (L6), `std:xanadu` verbs (L7), effect leaves (L8),
/// in that order; UnboundIdentifier when none claims the name. Card L1's
/// lowerVar calls this after its scope lookup misses.
[[nodiscard]] Lowered<Operand>
resolveGlobalName(LowerContext &ctx, std::string_view name, SourceLocation loc);

// =============================================================================
// L1: scalars, the run loop, read-back skeleton (lower_scalars.cpp, run_vm.cpp,
// readback.cpp)
// =============================================================================

[[nodiscard]] Lowered<Operand>
lowerLiteral(LowerContext &ctx, const ELiteral &e, SourceLocation loc);
/// A local (scope lookup, force unless known WHNF), else resolveGlobalName.
[[nodiscard]] Lowered<Operand> lowerVar(LowerContext &ctx, const EVar &e,
                                        SourceLocation loc);
/// `+ - * / % == /= < <= > >= && || ++` only; `:`, `$`, `>>=` and `>>` are
/// routed by the dispatch to L3, L2 and L6.
[[nodiscard]] Lowered<Operand> lowerBinOp(LowerContext &ctx, const EBinOp &e,
                                          SourceLocation loc);
[[nodiscard]] Lowered<Operand> lowerIf(LowerContext &ctx, const EIf &e,
                                       SourceLocation loc);
/// `True` / `False` as a scalar bool register.
[[nodiscard]] Lowered<Operand> lowerBoolCtor(LowerContext &ctx, bool value,
                                             SourceLocation loc);

/// Run @p block on the VM and return @p result, the register the block
/// computed. Lower, run on the VM, map a failure with failureToEval: this is
/// the one road for every host-side force, apply and read-back step
/// (forceValueOnVm, renderValue, the L6 trampoline, runIoOnVm); none of them
/// may evaluate through an AST walk. Failures come back as EvalError
/// (BudgetExhausted for the budget texts).
[[nodiscard]] Lowered<Operand> runBlock(LowerContext &ctx, Block block,
                                        Operand result);

/// Compiler::evaluate / evaluateProgram bodies: build a LowerContext, lower,
/// assemble, run the VM, read the result back.
[[nodiscard]] std::expected<ValuePtr, EvalError>
evaluateExpressionOnVm(Compiler &compiler, const Expr &expr);
[[nodiscard]] std::expected<ValuePtr, EvalError>
evaluateProgramOnVm(Compiler &compiler, const Program &prog);
/// The arena, core and VM of a run that was given none.
struct RunMachine {
  zigzag::ArenaManifold arena;
  zigzag::vortex::VortexCore core{arena};
  zigzag::vortex::VortexVM vm{core};
};

/// Driver::run's evaluation half (after parse and type check): fills
/// `partial.value` and returns it, or a "compile" / "eval" phase error. It runs
/// on @p worker as the caller set it up, or, without one, on a machine of its
/// own whose VM is given @p limits.
[[nodiscard]] std::expected<DriverResult, DriverError>
driverEvaluate(const Program &prog, DriverResult partial,
               const EngineLimits &limits,
               zigzag::vortex::WorkerContext *worker);

/// Read the cell back into a host Value. Classifies by the cell: kernel cells
/// (thunk or closure, L2) first, then scalars (L1), then data terms (L3); a
/// cell no hook claims is refused. These are the per-kind hooks; nullopt = not
/// mine.
[[nodiscard]] std::expected<ValuePtr, EvalError>
readbackCell(Compiler &compiler, zigzag::CellRef cell);
[[nodiscard]] std::optional<Lowered<ValuePtr>>
readbackScalar(Compiler &compiler, zigzag::CellRef cell);
/// Compiler::render body. Scalars and closures are L1's; a constructed value
/// is delegated to renderData (L3).
[[nodiscard]] std::string renderValue(Compiler &compiler, const ValuePtr &v,
                                      int depthBudget);

// =============================================================================
// L2: thunk / force / apply kernel; let, lambda, application, top level
// (lower_kernel.cpp)
// =============================================================================

[[nodiscard]] Lowered<Operand> lowerLet(LowerContext &ctx, const ELet &e,
                                        SourceLocation loc);
[[nodiscard]] Lowered<Operand> lowerLambda(LowerContext &ctx, const ELambda &e,
                                           SourceLocation loc);
[[nodiscard]] Lowered<Operand> lowerApp(LowerContext &ctx, const EApp &e,
                                        SourceLocation loc);
/// `f $ x`, the `$` binary operator; same lowering as EApp.
[[nodiscard]] Lowered<Operand> lowerDollar(LowerContext &ctx, const EBinOp &e,
                                           SourceLocation loc);
[[nodiscard]] Lowered<void>
lowerValueDecl(LowerContext &ctx, const ValueDecl &d, SourceLocation loc);
/// Top-level value or known function named @p name; nullopt when no such
/// declaration exists (an empty table is a correct answer until L2 fills it).
[[nodiscard]] std::optional<Lowered<Operand>>
lookupTopLevel(LowerContext &ctx, std::string_view name, SourceLocation loc);

/// The global thunk cell of the top-level function @p name, built if it was
/// not yet: what a module exports for it. A value declaration is refused as
/// NotExportable: its thunk is a live one its first force writes.
[[nodiscard]] Lowered<zigzag::CellRef>
exportTopLevel(LowerContext &ctx, std::string_view name, SourceLocation loc);
/// The closure value of the top-level function @p name, built: the value a
/// VLACE importer binds for it (`vlace.value`). A value, not a thunk, so a
/// force answers it as it is and no memo's capture has to survive a copy of
/// the module into another arena.
[[nodiscard]] Lowered<zigzag::CellRef>
exportFunctionValue(LowerContext &ctx, std::string_view name,
                    SourceLocation loc);

/// The closure descriptor of a callable form of the top-level function
/// @p name, for another frontend's call (§11.6, amended 2026-12-23): it takes
/// one argument per entry of @p parameters, each a stream of evaluated values,
/// applies the function to each combination of them, the last argument's
/// varying fastest, and answers a stream of the results in order: a list's
/// elements, each evaluated fully, and any other value, evaluated fully, as
/// one item. A parameter of a list type takes several values as one list, and
/// one of a function type a function of another language (receiveFunction);
/// for any other each value is one call.
/// With @p performs an IO action the function answers is performed in the
/// call, through the host's services, and what it answers is the answer.
/// Each argument arrives through fromForeign and each answer leaves through
/// toForeign's shape.
/// With @p scalarAnswer the checker has typed the answer as a scalar (Int,
/// Float or Bool): it is never a list, so the callable leaves out the walk
/// over a list's elements and the conversion of a non-scalar, which is most of
/// its cells.
[[nodiscard]] Lowered<zigzag::CellRef>
exportCallable(LowerContext &ctx, std::string_view name,
               std::span<const zigzag::vortex::abi::SignatureType> parameters,
               bool performs, SourceLocation loc, bool scalarAnswer = false);
/// @p function, a function another language hands over (function_value.hpp),
/// as a curried VLACE function of @p type: a call of it converts each argument
/// as toForeign does and the answer as fromForeign does.
[[nodiscard]] Lowered<Operand>
receiveFunction(LowerContext &ctx, Operand function,
                const zigzag::vortex::abi::SignatureType &type,
                SourceLocation loc);
/// The VLACE function @p function as one of @p type that another language can
/// call: receiveFunction's inverse.
[[nodiscard]] Lowered<Operand>
passFunction(LowerContext &ctx, Operand function,
             const zigzag::vortex::abi::SignatureType &type,
             SourceLocation loc);
/// The IO actions that are neither text nor sequencing: a VLACE run performs
/// them itself (performEffectLeaf).
[[nodiscard]] std::span<const std::string_view> effectLeafNames();
/// @p value as another frontend reads it: evaluated fully, then the logic term
/// it is, in fresh cells. A constructor is its name with its fields as
/// arguments, a list `.` and `[]`, a scalar itself.
[[nodiscard]] Lowered<Operand> toForeign(LowerContext &ctx, Operand value,
                                         SourceLocation loc);
/// toForeign for a callee that takes a lazy value: the same term, made as far
/// as the callee reads it.
[[nodiscard]] Lowered<Operand> toForeignLazily(LowerContext &ctx,
                                               Operand value);
/// The VLACE value of a cell another frontend handed over, toForeign's
/// inverse: a term with arguments is the constructor of its name.
[[nodiscard]] Lowered<Operand> fromForeign(LowerContext &ctx, Operand value,
                                           SourceLocation loc);
/// The items of @p stream as a VLACE list, in stream order: walked from its
/// end, each consed onto what is built so far. Each is of type @p element,
/// where it is known: a function takes a form of its own.
[[nodiscard]] Lowered<Operand>
listOfStream(LowerContext &ctx, Operand stream, SourceLocation loc,
             const zigzag::vortex::abi::SignatureType *element = nullptr);
/// A fresh unbound variable, what `_` passes to an imported predicate.
[[nodiscard]] Lowered<Operand> openArgument(LowerContext &ctx);
/// Binds @p name to @p thunk, an exported global of another module, as a
/// built top-level: a use forces it like any global.
void bindTopLevel(LowerContext &ctx, std::string name, zigzag::CellRef thunk);
/// Whether this lowering builds a module (Compiler::moduleOf): its code then
/// reads values through LinkedValue, never a cell of another module or a
/// value cell of its own.
[[nodiscard]] bool buildingModule(LowerContext &ctx);

/// The value a module's own or imported value with state stands for in the
/// running instance: @p slot is a LinkedValue's answer, the instance's own
/// cell. A blank cell is made a suspended thunk whose code runs the template
/// @p templateOf emits a read of, so the template is never forced.
[[nodiscard]] Lowered<Operand> instanceThunk(
    LowerContext &ctx, Operand slot,
    const std::function<Lowered<Operand>(LowerContext &)> &templateOf);

/// The template thunk of the top-level value @p name, built: what a module
/// exports for it, which no code forces (instanceThunk).
[[nodiscard]] Lowered<zigzag::CellRef>
exportValueTemplate(LowerContext &ctx, std::string_view name,
                    SourceLocation loc);

/// Binds @p name to a value reached through a link at each use (a module
/// build's import, OAF-23): @p use emits the read and answers its operand,
/// unforced, so the module's code holds no cell of the dependency.
using LinkedUse = std::function<Lowered<Operand>(LowerContext &)>;
void bindLinkedTopLevel(LowerContext &ctx, std::string name, LinkedUse use);

/// A variable bound outside the frame being lowered (`hit.frameDepth > 0`).
/// Records the capture with ctx.addCapture and returns the register the
/// capturing frame reads it from. Called by L1's lowerVar.
[[nodiscard]] Lowered<Operand>
captureOperand(LowerContext &ctx, const ScopeHit &hit, SourceLocation loc);

/// Shared kernel helpers that L3-L8 call. All return a register.
/// A register for @p e that is evaluated later: the value itself when its form
/// is statically WHNF, otherwise a fresh thunk capturing what @p e needs.
[[nodiscard]] Lowered<Operand> lowerLazy(LowerContext &ctx, const ExprNode &e);
/// Whether a top-level name is @p name, and whether this program declares it
/// itself (an import binds one it does not).
[[nodiscard]] bool isTopLevel(LowerContext &ctx, std::string_view name);
[[nodiscard]] bool isDeclaredHere(LowerContext &ctx, std::string_view name);
/// Emit the shared `force` frame call on @p value; the result is in WHNF.
[[nodiscard]] Lowered<Operand> forceOperand(LowerContext &ctx, Operand value,
                                            SourceLocation loc);
/// Emit the shared `apply` call of the unary closure @p fn to @p arg.
[[nodiscard]] Lowered<Operand> applyOperand(LowerContext &ctx, Operand fn,
                                            Operand arg, SourceLocation loc);

/// Compiler::forceValue body: run the force frame on `value->cell` on the VM,
/// then read back.
[[nodiscard]] std::expected<ValuePtr, EvalError>
forceValueOnVm(Compiler &compiler, ValuePtr value);
/// Read-back hook for thunk cells (memo edge present: read the memo target)
/// and closure roots (Kind::Closure). nullopt = not a kernel cell.
[[nodiscard]] std::optional<Lowered<ValuePtr>>
readbackKernel(Compiler &compiler, zigzag::CellRef cell);

// =============================================================================
// L3: constructors, tuples, lists, patterns, case, builtin ctors
// (lower_data.cpp)
// =============================================================================

/// A constructor used as a value (nullary term, or a curried builder when it
/// takes arguments). A saturated application is built by makeTerm directly.
[[nodiscard]] Lowered<Operand> lowerCtor(LowerContext &ctx, const ECtor &e,
                                         SourceLocation loc);
[[nodiscard]] Lowered<Operand> lowerTuple(LowerContext &ctx, const ETuple &e,
                                          SourceLocation loc);
[[nodiscard]] Lowered<Operand> lowerList(LowerContext &ctx, const EList &e,
                                         SourceLocation loc);
/// `h : t`; the dispatch routes the `:` operator here.
[[nodiscard]] Lowered<Operand> lowerCons(LowerContext &ctx, const EBinOp &e,
                                         SourceLocation loc);
[[nodiscard]] Lowered<Operand> lowerCase(LowerContext &ctx, const ECase &e,
                                         SourceLocation loc);
[[nodiscard]] Lowered<void> lowerPatVar(LowerContext &ctx, const PVar &p,
                                        SourceLocation loc, PatternSite &site);
[[nodiscard]] Lowered<void> lowerPatLiteral(LowerContext &ctx,
                                            const PLiteral &p,
                                            SourceLocation loc,
                                            PatternSite &site);
[[nodiscard]] Lowered<void> lowerPatConstructor(LowerContext &ctx,
                                                const PConstructor &p,
                                                SourceLocation loc,
                                                PatternSite &site);
[[nodiscard]] Lowered<void> lowerPatTuple(LowerContext &ctx, const PTuple &p,
                                          SourceLocation loc,
                                          PatternSite &site);
/// Register a `data` declaration in the constructor / field tables; refuses a
/// reserved or duplicate tag.
[[nodiscard]] Lowered<void> lowerDataDecl(LowerContext &ctx, const DataDecl &d,
                                          SourceLocation loc);
/// Install None/Some/Ok/Err and the runtime-owned tags (Cell, Dim, Unit,
/// SInt, SFloat, SBool, Nil, Cons, Tuple, True, False) in the ctor table. Run
/// once per Compiler, before the first evaluation. A no-op stub is correct
/// until L3: nothing resolves a constructor before then.
void installBuiltinCtors(LowerState &state);

/// Shared term builders that L6-L8 (and L2 for partial constructors) call.
/// A saturated constructor term: one fresh slot per field holding the field.
[[nodiscard]] Lowered<Operand> makeTerm(LowerContext &ctx, std::string_view tag,
                                        std::span<const Operand> fields,
                                        SourceLocation loc);
/// A field slot for @p value, a cell something else also holds: a new cell
/// that evaluates to it.
[[nodiscard]] Lowered<Operand> forwardSlot(LowerContext &ctx, Operand value);
/// A curried builder closure for (tag, arity) over makeTerm.
[[nodiscard]] Lowered<Operand> termBuilder(LowerContext &ctx,
                                           std::string_view tag,
                                           std::size_t arity,
                                           SourceLocation loc);

/// Read-back of a term cell into Kind::Ctor (tag, args, ctorArity); nullopt
/// when the cell is not a term.
[[nodiscard]] std::optional<Lowered<ValuePtr>>
readbackData(Compiler &compiler, zigzag::CellRef cell);
/// Deep rendering of a constructed value: lists `[a, b]`, tuples `(a, b)`,
/// `Tag a b`; children are forced through compiler.forceValue.
[[nodiscard]] std::string renderData(Compiler &compiler, const Value &v,
                                     int depthBudget);

// =============================================================================
// L4: records (lower_records.cpp)
// =============================================================================

[[nodiscard]] Lowered<Operand> lowerRecordUpdate(LowerContext &ctx,
                                                 const ERecordUpdate &e,
                                                 SourceLocation loc);
/// A record field used as a function (`x p`), when @p name is a field no scope
/// shadows; nullopt when it is not a field name.
[[nodiscard]] std::optional<Lowered<Operand>>
lowerFieldAccessor(LowerContext &ctx, std::string_view name,
                   SourceLocation loc);
[[nodiscard]] Lowered<void> lowerPatRecord(LowerContext &ctx, const PRecord &p,
                                           SourceLocation loc,
                                           PatternSite &site);

// =============================================================================
// L6: IO descriptions and the host trampoline (lower_io.cpp)
// =============================================================================

/// `>>=` and `>>` (the operator string selects IO.Bind / IO.Then).
[[nodiscard]] Lowered<Operand> lowerIoBind(LowerContext &ctx, const EBinOp &e,
                                           SourceLocation loc);
/// pure bind then putStr putStrLn getLine isEOF; nullopt for any other name.
[[nodiscard]] std::optional<Lowered<Operand>>
lowerIoBuiltin(LowerContext &ctx, std::string_view name, SourceLocation loc);

/// The state a trampoline step and an effect leaf share.
struct IoRunContext {
  Compiler &compiler;
  LowerContext &lower;
  std::istream &in;
  std::ostream &out;
};

/// Compiler::runIO body.
[[nodiscard]] std::expected<ValuePtr, EvalError>
runIoOnVm(Compiler &compiler, const ValuePtr &action, std::istream &in,
          std::ostream &out);
/// Driver::runIO's evaluation half; same contract as driverEvaluate.
[[nodiscard]] std::expected<DriverResult, DriverError>
driverEvaluateIO(const Program &prog, DriverResult partial, std::istream &in,
                 std::ostream &out, const EngineLimits &limits,
                 zigzag::vortex::WorkerContext *worker);

// =============================================================================
// L7: std:xanadu pure verbs (lower_xanadu.cpp)
// =============================================================================

/// The body of a native closure: the lowering of its saturated application
/// to @p args, each an operand as the caller passed it (not yet forced).
using NativeBody =
    std::function<Lowered<Operand>(LowerContext &, std::span<const Operand>)>;

/// A curried closure of @p arity (at least 1) whose saturated application
/// runs @p body: one closure frame per argument, the earlier arguments
/// captured.
[[nodiscard]] Lowered<Operand> buildNativeClosure(LowerContext &ctx,
                                                  std::size_t arity,
                                                  const NativeBody &body,
                                                  SourceLocation loc);

/// makeText makeDim dimensionNamed setLink cellText linked childrenAll words;
/// nullopt for any other name.
[[nodiscard]] std::optional<Lowered<Operand>>
lowerXanaduBuiltin(LowerContext &ctx, std::string_view name,
                   SourceLocation loc);

// =============================================================================
// L8: effect leaves and lens (lower_effects.cpp)
// =============================================================================

/// promote openLens the nine lens* verbs and cellKey cellEq cellScalar;
/// nullopt for any other name.
[[nodiscard]] std::optional<Lowered<Operand>>
lowerEffectBuiltin(LowerContext &ctx, std::string_view name,
                   SourceLocation loc);
/// Perform one effect leaf the L6 trampoline met: @p tag is the IO.* tag,
/// @p args the leaf's already-evaluated argument registers. Returns the
/// leaf's result register; nullopt when @p tag is not an L8 leaf.
[[nodiscard]] std::optional<Lowered<Operand>>
performEffectLeaf(IoRunContext &run, std::string_view tag,
                  std::span<const Operand> args, SourceLocation loc);

// =============================================================================
// L9: modules, imports and the prelude (lower_modules.cpp)
// =============================================================================

/// The path of the prelude module (§7.4 of the vlace design), built from
/// kPrelude the first time a program imports it.
inline constexpr std::string_view preludePath = "std:fun";

/// An `import` on the module resolver (module ABI §11.6): the module at the
/// path, by the exact resolver, and each export by its whole key. A plain
/// import binds every export, `as C` binds `C.name`, a selective import only
/// the names it lists. A data-constructor export declares its constructor,
/// unqualified. UnknownModule for a path no module has, UnboundIdentifier
/// for a selected name the module does not export.
[[nodiscard]] Lowered<void> lowerImport(LowerContext &ctx, const ImportDecl &d,
                                        SourceLocation loc);

/// Another frontend's export that an `import` bound under @p name (a Routine
/// or a Generator; OAF-23): a curried closure whose saturated application
/// calls it, directly in a plain run and through a LinkedCall in a module
/// build. nullopt for a name no import bound so.
[[nodiscard]] std::optional<Lowered<Operand>>
lowerForeignVerb(LowerContext &ctx, std::string_view name, SourceLocation loc);
/// `f (g x)` for two imports: what `g` answers goes to `f` as the cell it is,
/// so `f` may follow the links it has, as holds and reach of std:shape do.
/// Nothing when no argument of `f` is such a call.
[[nodiscard]] std::optional<Lowered<Operand>> lowerHandOver(LowerContext &ctx,
                                                            const ExprNode &e);
/// `take n (g x)`, `head (g x)`, `any p (g x)`, `fold f z (g x)` and
/// `length (g x)`, where g is another frontend's generator: its answers are
/// read as they come, and it runs only as far as they are needed. Nothing when
/// @p e is no such application.
[[nodiscard]] std::optional<Lowered<Operand>>
lowerBoundedForm(LowerContext &ctx, const ExprNode &e);
/// Whether an `import` bound under @p name a Vprolog predicate of @p arity.
[[nodiscard]] bool isImportedPredicate(LowerContext &ctx, std::string_view name,
                                       std::size_t arity);
/// Whether an `import` bound under @p name a VPL view, which is a value: the
/// list of the cells it presents, read by a linked call when it is used.
[[nodiscard]] bool isImportedView(LowerContext &ctx, std::string_view name);

/// Whether a cell this program steps from may be a view of a shape: one was
/// made in this core, or another module gives or takes cells here.
[[nodiscard]] bool viewsMayBeMet(LowerContext &ctx);
/// The linked call of the imported predicate @p name with every argument in
/// @p args, an open one as an unbound variable: the list of its answers.
[[nodiscard]] Lowered<Operand> lowerPredicate(LowerContext &ctx,
                                              std::string_view name,
                                              std::span<const Operand> args,
                                              SourceLocation loc);

} // namespace xanadu::vlace::lower

#endif // COMMON_XANADU_VLACE_LOWER_CARDS_HPP
