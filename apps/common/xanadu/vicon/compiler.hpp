/**
 * @file compiler.hpp
 * @brief Lowers a vicon AST to Vortex opcode streams (spec §8.2).
 *
 * Every expression compiles to an opcode graph that produces zero or more
 * result cells. The emission idioms — the retry `altOp` loop, the CP-exit
 * loop boundary, the kill-flag for `\` and bounded evaluation — are pinned
 * in design/vicon-implementation.md; this file is the contract the compiler
 * and its tests are written against.
 *
 * Conventions a compiled program obeys:
 *  - Each generator mints `#Choice` on entry and re-pushes the same `altOp`
 *    per production; exhaustion falls to `#Fail` which pops the next outer
 *    choice point.
 *  - "Produce" writes the result cell and jumps to a shared `Halt` opcode —
 *    reaching `Halt` is Icon's suspension.
 *  - `Driver::resume()` lands the cursor on a `#Fail` opcode, which is Icon's
 *    resumption.
 *  - Variables live on the cursor's `+d.vars`/`+d.values` scope: a program or
 *    a procedure binds the names it assigns when it begins, and `Resolve`
 *    reads them. `<-` is an ordinary trailed write of the bound cell, `:=` one
 *    that backtracking leaves (copyStands).
 *  - Whatever gives one result only is entered with the depth of the choice
 *    stack read and left with a `Cut` to it.
 */
#ifndef COMMON_XANADU_VICON_COMPILER_HPP
#define COMMON_XANADU_VICON_COMPILER_HPP

#include <cstdint>
#include <expected>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "common/xanadu/vicon/ast.hpp"
#include "common/xanadu/vortex/function_value.hpp"
#include "common/xanadu/vortex/module_builder.hpp"
#include "common/xanadu/vortex/module_link.hpp"
#include "common/xanadu/vortex/vortex_core.hpp"
#include "common/xanadu/vortex/vortex_stdlib.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"

namespace xanadu::vicon {

/// One compiled vicon program: its entry opcode, the result and suspension
/// plumbing the driver needs, and the procedures it exported.
struct CompiledProgram {
  // compile() returns a CompiledProgram only once every one of these exists
  // (a failure is a std::unexpected), so none of them is optional.
  zigzag::CellRef entry;
  zigzag::CellRef resultCell; ///< each produce writes here
  zigzag::CellRef haltOp;     ///< the shared suspension point
  zigzag::CellRef failOp;     ///< shared `#Fail` for resume()
  std::vector<std::pair<std::string, zigzag::CellRef>> procedures;
  /// Calls an import, so it walks streams under Vicon's choice points: a host
  /// that puts a choice point beneath it first gives its cursor the VM's
  /// streams (VortexVM::setStreamOwner).
  bool importing{false};
  /// Filled only by a compiler built withExports(): the export of `main` and
  /// one stub per procedure, and every instruction the program minted (the
  /// module's op enumeration).
  struct ExportStub {
    std::string name;
    zigzag::CellRef entry; ///< a Nop shell whose input wings are the actuals
    std::size_t arity;
  };
  std::vector<ExportStub> exports;
  std::vector<zigzag::CellRef> ops;
  /// Filled only withExports(): each imported call's LinkedCall holder, the
  /// module id it links to and the key, for moduleOf()'s link sites.
  struct LinkSite {
    zigzag::CellRef holder;
    zigzag::vortex::abi::ModuleId id;
    zigzag::vortex::abi::ExportKey key;
  };
  std::vector<LinkSite> links;
  /// The program handles lazy values, so its procedures take one as it is.
  bool takesLazy{false};
};

/// Why a source expression could not be compiled — named, so a REPL can say
/// which, rather than returning an empty program (spec §8.2).
enum class CompileError : std::uint8_t {
  LexicalError,
  UnexpectedToken,
  UnboundIdentifier,
  UnbalancedScan,
  BreakOutsideLoop,
  NextOutsideLoop,
  UnsupportedConstruct,
};

struct CompileFailure {
  CompileError code{CompileError::UnexpectedToken};
  std::string detail;
  SourceLocation loc{};
};

class Compiler {
public:
  /// Compiles on @p vm, the caller's VM over @p core. A module context may
  /// run it, so a plain program's call into image code gets a scratch
  /// instance there.
  Compiler(zigzag::vortex::VortexCore &core, zigzag::vortex::VortexVM &vm);

  /// Compile a whole program; std::expected so a failure names its reason
  /// rather than throwing or returning a half-built stream.
  [[nodiscard]] std::expected<CompiledProgram, CompileFailure>
  compile(const Program &program);

  /// Parse and compile one source string into a runnable program.
  [[nodiscard]] std::expected<CompiledProgram, CompileFailure>
  compileSource(std::string_view source);

  /// Parse and compile a single expression (REPL path). The program's entry
  /// produces the expression's results in order.
  [[nodiscard]] std::expected<CompiledProgram, CompileFailure>
  compileExpression(std::string_view source);

  /// Setters chain (AGENTS.md).
  Compiler *withScanningSubject(zigzag::CellRef subject) noexcept {
    scanSubject_ = subject;
    return this;
  }
  /// compile() also emits the export stubs of module ABI §11.4 and records
  /// the op enumeration, for moduleOf(). A module's code runs in its caller's
  /// variable scope, so @p scope, the module's path, goes before the name of
  /// each of its variables, which neither side then takes for its own.
  Compiler *withExports(std::string scope = {}) {
    exports_ = true;
    scope_   = std::move(scope);
    return this;
  }

  /// @p program, compiled withExports(), as a module (module ABI §11.4):
  /// `main` and each procedure a wing-bound Generator whose yield point is
  /// the program's `VICON_HALT` and result cell, with std:goal as a
  /// dependency. Unbuilt: the caller finishes it into a Context.
  [[nodiscard]] zigzag::vortex::abi::Result<zigzag::vortex::abi::ModuleBuilder>
  moduleOf(const CompiledProgram &program, std::string path,
           std::string versionLabel);

  [[nodiscard]] zigzag::vortex::VortexCore &core() noexcept { return core_; }
  [[nodiscard]] zigzag::vortex::VortexVM &vm() noexcept { return vm_; }
  [[nodiscard]] const zigzag::vortex::VortexVM &vm() const noexcept {
    return vm_;
  }
  [[nodiscard]] zigzag::vortex::VortexStdLib &stdlib() noexcept {
    return stdlib_;
  }

private:
  // Emission helpers shared by every node kind. Each emit* writes opcode
  // cells into the arena and returns the entry cell of that fragment.
  /// Loop context: flags consulted on every produce path in the loop's
  /// dynamic extent (design doc, break/next idiom).
  struct LoopContext {
    std::optional<zigzag::CellRef> breakFlag;
    std::optional<zigzag::CellRef> nextFlag;
    std::optional<zigzag::CellRef> afterLoop;
    std::optional<zigzag::CellRef> loopHead;
    std::optional<zigzag::CellRef> resultCell;
  };

  /// The cells one compile() mints before it emits anything and every emit*
  /// then relies on. They are a group, not independent optionals: they exist
  /// together from the start of compile() on, so one optional guards them all
  /// and plumbing() names the misuse (an emit* called outside compile()) once.
  struct Plumbing {
    zigzag::CellRef produceOut; ///< where the current fragment's produce writes
    zigzag::CellRef produceCont; ///< where produce jumps
    zigzag::CellRef resultCell;  ///< top-level produce sink
    zigzag::CellRef haltOp;      ///< shared suspension point
    zigzag::CellRef failOp;      ///< shared resume/fail op
    zigzag::CellRef nullCell;    ///< &null
    zigzag::CellRef scratchCell;
    zigzag::CellRef zero;
    zigzag::CellRef one;
    zigzag::CellRef negOne;
    zigzag::CellRef retResolve; ///< the one shared Return
  };
  [[nodiscard]] Plumbing &plumbing() {
    if (!plumbing_)
      throw std::logic_error("vicon emission used outside compile()");
    return *plumbing_;
  }

  /// What a call enters, once it is resolved.
  struct Callee {
    /// The opcode of the call, and what names its callee: a descriptor, a link
    /// or, for a function the program holds, the closure.
    zigzag::vortex::OpcodeKind op{zigzag::vortex::OpcodeKind::ApplyClosure};
    std::optional<zigzag::CellRef> target;
    std::string label;
    /// The call takes a frame's operands, and which ports take a cell; or it
    /// takes a closure's.
    std::optional<std::vector<bool>> cellPorts;
    /// A descriptor to make the closure from first.
    std::optional<zigzag::CellRef> closureDescriptor;
    /// The variable that holds the closure.
    std::string variable;
    bool answersStream{true};
    /// `_` leaves an argument of a predicate open.
    bool predicate{false};
    /// The callee reads what form of answer the call takes (ext.lazy).
    bool lazyAnswers{false};
    /// Which arguments may go to it unevaluated.
    std::vector<bool> takesLazy;
    /// The type of each parameter, where a signature says.
    std::vector<zigzag::vortex::abi::SignatureType> parameters;
  };

  std::expected<zigzag::CellRef, CompileFailure> emitExpr(const Expr &e);
  std::expected<zigzag::CellRef, CompileFailure>
  emitLiteral(const ELiteral &lit);
  std::expected<zigzag::CellRef, CompileFailure> emitTo(const ETo &to);
  std::expected<zigzag::CellRef, CompileFailure>
  emitAlternation(const EAlternation &alt);
  std::expected<zigzag::CellRef, CompileFailure> emitLimit(const ELimit &lim);
  std::expected<zigzag::CellRef, CompileFailure> emitBinary(const EBinary &b);
  std::expected<zigzag::CellRef, CompileFailure> emitIf(const EIf &e);
  /// Runs @p e to its first result and goes on at @p held with no choice of it
  /// left, or at @p failed where it has none; with no @p failed, it fails.
  std::expected<zigzag::CellRef, CompileFailure>
  emitTest(const Expr &e, zigzag::CellRef held,
           std::optional<zigzag::CellRef> failed);
  /// The loops go on at @p done once they have ended.
  std::expected<zigzag::CellRef, CompileFailure>
  emitEvery(const EEvery &e, zigzag::CellRef done);
  std::expected<zigzag::CellRef, CompileFailure>
  emitWhile(const EWhile &e, zigzag::CellRef done);
  std::expected<zigzag::CellRef, CompileFailure>
  emitUntil(const EUntil &e, zigzag::CellRef done);
  /// `return e` ends the call with the first result of e.
  std::expected<zigzag::CellRef, CompileFailure> emitReturn(const EReturn &e);
  std::expected<zigzag::CellRef, CompileFailure> emitCall(const ECall &c,
                                                          SourceLocation loc);
  /// A call of an imported export: the callee's descriptor entered directly,
  /// or a LinkedCall withExports(); a stream answer generates its items.
  std::expected<zigzag::CellRef, CompileFailure>
  emitImportedCall(const ECall &c,
                   const zigzag::vortex::abi::ImportTarget &target);
  /// The call of @p callee, a frame or a closure (@p fn: whether it is a
  /// value the program holds, already in a register), with @p args, and the
  /// walk of its answer.
  std::expected<zigzag::CellRef, CompileFailure>
  emitApplication(const ECall &c, const Callee &callee);
  /// A call of the function the variable @p c names holds.
  std::expected<zigzag::CellRef, CompileFailure>
  emitFunctionCall(const ECall &c);
  /// Produces the function called @p name, a procedure or an import, as a
  /// value another language can call; @p expected is the type of the parameter
  /// it goes to.
  std::expected<zigzag::CellRef, CompileFailure>
  emitFunctionValue(const std::string &name,
                    const zigzag::vortex::abi::SignatureType *expected,
                    SourceLocation loc);
  /// The variable @p name stands for here, as its Bind and Resolve name it.
  [[nodiscard]] std::string variableName(const std::string &name) const;
  /// The parameter @p name of @p procedure, named the same way. It is that
  /// procedure's alone: one it calls may have a parameter of the name too.
  [[nodiscard]] std::string parameterName(const std::string &procedure,
                                          const std::string &name) const;
  /// Whether @p name is a parameter of the procedure whose code this is.
  [[nodiscard]] bool isParameter(const std::string &name) const;
  /// Whether @p name is a `global` here, and no parameter.
  [[nodiscard]] bool isGlobal(const std::string &name) const;
  /// Whether @p name is a global here whose initial value may still have to be
  /// worked out.
  [[nodiscard]] bool startsLater(const std::string &name) const;
  /// @p next, after an op that gives the global @p name its first value if it
  /// has none yet; @p next alone for any other name.
  zigzag::CellRef emitEnsured(const std::string &name, zigzag::CellRef next);
  /// The op of emitEnsured(), to be linked to what follows it.
  std::optional<zigzag::CellRef> ensuringCall(const std::string &name);
  /// Emits the procedure of the global @p decl: it gives the global its first
  /// value unless it has one, and answers what it holds.
  std::expected<void, CompileFailure> emitGlobal(const GlobalDecl &decl);
  /// @p next, after the global @p name was assigned: its first value is not
  /// wanted any more.
  zigzag::CellRef emitSettled(const std::string &name, zigzag::CellRef next,
                              bool stays = true);
  /// Why @p program's globals cannot be what they say, if so.
  [[nodiscard]] std::expected<void, CompileFailure>
  checkGlobals(const Program &program) const;
  /// Why a procedure of @p program could not run without its statements, which
  /// an import does not run: it reads a variable only they set.
  [[nodiscard]] std::expected<void, CompileFailure>
  checkStandsAlone(const Program &program) const;
  /// Why a name that @p program reads can have no value, if so: nothing it can
  /// see sets it.
  [[nodiscard]] std::expected<void, CompileFailure>
  checkNames(const Program &program) const;
  /// Whether @p name written alone is a function and no variable.
  [[nodiscard]] bool namesFunction(const std::string &name) const;
  /// emitDeliver for the value a call answered, which may be a term or lazy:
  /// that is held by reference, any other value by its content.
  zigzag::CellRef emitProduceAnswer(zigzag::CellRef item);
  /// The op that holds the answer @p answer in @p held as a variable does.
  zigzag::CellRef emitHold(zigzag::CellRef answer, zigzag::CellRef held);
  /// Resolves every name of @p program's imports on this core.
  std::expected<void, CompileFailure> resolveImports(const Program &program);
  std::expected<zigzag::CellRef, CompileFailure> emitScan(const EBinary &s);
  std::expected<zigzag::CellRef, CompileFailure>
  emitBounded(const Expr &e, zigzag::CellRef resultCell,
              zigzag::CellRef contOp);

  // Lazy values (compile_lazy.cpp). A variable holds one, and a term, as a
  // reference in its cell; what looks at a value evaluates it first, and only
  // a program that can meet one pays for that.
  /// The mode operand of a Force whose operand and result are both held so.
  static constexpr std::int64_t kHeld =
      zigzag::vortex::lazyHeldOperand | zigzag::vortex::lazyHeldResult;
  static constexpr std::string_view kNoEffects =
      "a delayed expression runs when its value is first used, and again after "
      "backtracking, so it may not write";
  /// Whether @p program can meet a lazy value or a term at all.
  [[nodiscard]] bool holdsLazyValues(const Program &program) const;
  /// Whether @p e can give one: false for what always gives a scalar.
  [[nodiscard]] bool mayHold(const Expr &e) const;
  /// Before the op @p next looks at the value @p e left in @p cell: the cell
  /// to read it from, and the entry that evaluates it on the way to @p next.
  std::pair<zigzag::CellRef, zigzag::CellRef>
  emitLook(const Expr &e, zigzag::CellRef cell, zigzag::CellRef next);
  /// Puts the value held in @p in, evaluated to its last part, into @p out,
  /// then goes to @p next. Returns the entry.
  zigzag::CellRef emitWhole(zigzag::CellRef in, zigzag::CellRef out,
                            zigzag::CellRef next);
  /// emitProduce of a value that may be lazy: one that leaves the program is
  /// evaluated in full first.
  zigzag::CellRef emitDeliver(zigzag::CellRef srcCell);
  /// `delay e`.
  std::expected<zigzag::CellRef, CompileFailure> emitDelay(const Expr &e,
                                                           SourceLocation loc);
  /// The characters of the text @p value holds, one at a time; stops at any
  /// other value.
  zigzag::CellRef emitCharacters(zigzag::CellRef value);
  /// `!x`: the characters of a text, the elements of a list, or the fields of
  /// another term.
  std::expected<zigzag::CellRef, CompileFailure> emitElements(const EUnary &e);
  /// Inside a delayed expression, the cell its name @p name is held in.
  [[nodiscard]] std::optional<zigzag::CellRef>
  delayedName(const std::string &name) const;
  /// The cell that holds the variable @p name itself, where one does: a name of
  /// the delayed expression being emitted, or a global.
  [[nodiscard]] std::optional<zigzag::CellRef>
  heldName(const std::string &name) const;
  /// Gives the variable that @p held holds the value in @p value; with
  /// @p stays, backtracking does not take that back.
  zigzag::CellRef emitHeldSet(zigzag::CellRef held, zigzag::CellRef value,
                              zigzag::CellRef next, bool stays = true);
  /// Closes the frames of every `delay` once each procedure is emitted: a
  /// frame saves the cells of the procedures its expression can reach.
  std::expected<void, CompileFailure> finishDelays();
  /// Makes the functions of functions_, each a frame that owns what its
  /// procedure writes, so that code of another module may run it.
  std::expected<void, CompileFailure> finishFunctions();
  /// Gives every op that ends a path a successor, as an op of a frame needs.
  void closeEnds();
  struct WrittenCells {
    std::vector<zigzag::CellRef> all;
    /// Those whose content is written in place.
    std::vector<zigzag::CellRef> content;
  };
  /// The cells the ops of @p ops, a range of minted_, write.
  [[nodiscard]] WrittenCells
  cellsWritten(std::pair<std::size_t, std::size_t> ops) const;
  template <typename Emit>
  std::expected<zigzag::CellRef, CompileFailure>
  withProduce(const zigzag::CellRef out, const zigzag::CellRef cont,
              const Emit &emit) {
    const zigzag::CellRef saveOut  = plumbing().produceOut;
    const zigzag::CellRef saveCont = plumbing().produceCont;
    plumbing().produceOut          = out;
    plumbing().produceCont         = cont;
    auto made                      = emit();
    plumbing().produceOut          = saveOut;
    plumbing().produceCont         = saveCont;
    return made;
  }

  zigzag::CellRef mintOp(zigzag::vortex::OpcodeKind kind,
                         std::string_view label = {});
  zigzag::CellRef mintScalar(std::int64_t v);
  zigzag::CellRef opref(zigzag::CellRef target);
  void spin(zigzag::CellRef from, zigzag::CellRef to);

  /// The produce contract: `Value produceOut_ := src; Jump produceCont_`.
  /// Emits the two-op fragment and returns its entry.
  /// The value names the cell it was copied from as @p origin says.
  zigzag::CellRef emitProduce(
      zigzag::CellRef srcCell,
      zigzag::vortex::CopyOrigin origin = zigzag::vortex::CopyOrigin::Keep);
  /// The produce of an imported call that is itself an argument of one.
  zigzag::CellRef emitHandOver(zigzag::CellRef srcCell);
  /// emitExpr under a produce context ({out, cont}) that differs from the
  /// enclosing one; the previous context is restored on return.
  std::expected<zigzag::CellRef, CompileFailure>
  emitInto(const Expr &e, zigzag::CellRef out, zigzag::CellRef cont);
  /// Emit a statement list / expression sequence: the last produces outward,
  /// and each of the others is emitStatement.
  std::expected<zigzag::CellRef, CompileFailure>
  emitSequence(const std::vector<ExprPtr> &exprs);
  /// `e1 & e2 & ...`: each runs for every result of the one before it.
  std::expected<zigzag::CellRef, CompileFailure>
  emitConjunction(const std::vector<ExprPtr> &exprs);
  /// @p e as a statement: it runs to its first result, and then, or when it
  /// has none, @p next does, with no choice of it left (section 4.4).
  std::expected<zigzag::CellRef, CompileFailure>
  emitStatement(const Expr &e, zigzag::CellRef next);
  /// Whether @p e gives exactly one result and leaves no choice.
  [[nodiscard]] bool givesOnce(const Expr &e) const;
  /// Emits the code of a program or a procedure, @p code by @p emit: binds the
  /// names it assigns, which slots_ then holds, before it.
  std::expected<zigzag::CellRef, CompileFailure> emitScoped(
      const std::vector<const Expr *> &code,
      const std::function<std::expected<zigzag::CellRef, CompileFailure>()>
          &emit);
  /// @p next, after the names @p code assigns are bound to what they hold so
  /// far outside it.
  zigzag::CellRef bindNames(const std::vector<const Expr *> &code,
                            zigzag::CellRef next);
  /// Makes the cells of slots_ for bindNames.
  void nameSlots(const std::vector<const Expr *> &code);
  /// Gives the variable whose bound cell @p slot names the value in @p value.
  zigzag::CellRef emitVariableSet(zigzag::CellRef slot, zigzag::CellRef value,
                                  zigzag::CellRef next, bool stays);
  zigzag::CellRef emitJump(zigzag::CellRef to);
  /// Stops with @p message when @p cell holds zero, else goes to @p next.
  zigzag::CellRef emitNonZero(zigzag::CellRef cell, std::string_view message,
                              zigzag::CellRef next);
  /// Puts the remainder of @p left by @p right into @p res and goes to @p next,
  /// where either is a fraction; two whole numbers go to @p whole, the VM's own
  /// Mod, which drops what comes after the point.
  zigzag::CellRef emitRemainder(zigzag::CellRef left, zigzag::CellRef right,
                                zigzag::CellRef res, zigzag::CellRef whole,
                                zigzag::CellRef next);
  /// Whether @p e is a number that is not zero, as it is written.
  [[nodiscard]] static bool isNonZero(const Expr &e);
  /// The export stub of procedure @p decl: `p(a1, ..., an)` at top level
  /// over a Nop shell whose input wings are the actual cells (§11.4).
  zigzag::CellRef emitExportStub(const ProcDecl &decl);
  /// @p next, preceded by an op that claims stream ownership for the
  /// cursor when the program calls an import; @p next alone otherwise.
  zigzag::CellRef primeStreams(zigzag::CellRef next);
  /// @p next, after the depth of the choice stack goes to @p depth.
  zigzag::CellRef emitDepth(zigzag::CellRef depth, zigzag::CellRef next);
  /// Gives up every choice made since emitDepth, then goes on at @p next.
  zigzag::CellRef emitCut(zigzag::CellRef depth, zigzag::CellRef next);

  zigzag::vortex::VortexCore &core_;
  zigzag::vortex::VortexVM &vm_;
  zigzag::vortex::VortexStdLib stdlib_;
  std::vector<LoopContext> loopStack_;
  std::optional<zigzag::CellRef> scanSubject_;
  bool exports_{false};
  /// What goes before the name of each variable of a module.
  std::string scope_;
  /// name -> its `global` declaration; the program owns them.
  std::unordered_map<std::string, const GlobalDecl *> globals_;
  /// Where a global is kept: its value and, if it has an initial one, whether
  /// it was given any yet.
  struct GlobalCells {
    zigzag::CellRef value;
    zigzag::CellRef given;
  };
  std::unordered_map<std::string, GlobalCells> globalCells_;
  /// The procedure whose parameters are in scope, where they hide any other
  /// variable of the name.
  std::optional<std::string> parametersOf_;
  /// Every op mintOp() made since compile() began, for the op enumeration.
  std::vector<zigzag::CellRef> minted_;
  std::optional<Plumbing> plumbing_;
  /// The result cell of the procedure body being emitted; absent at top level,
  /// which is also how `return` tells the two apart. A call site's Call pushes
  /// the return address on the cursor's d.stack and every body ends in the
  /// shared Return.
  std::optional<zigzag::CellRef> procRes_;
  /// name -> the Nop a call site targets, linked to the body's entry once the
  /// body is emitted (a call may precede the body it names).
  std::unordered_map<std::string, zigzag::CellRef> procTargets_;
  /// name -> emitted entry op, for CompiledProgram::procedures.
  std::unordered_map<std::string, zigzag::CellRef> procEntries_;
  /// name -> declared parameter names, bound at each call site.
  std::unordered_map<std::string, std::vector<std::string>> procParams_;
  /// name -> each parameter's default, or null; the program owns them.
  std::unordered_map<std::string, std::vector<const Expr *>> procDefaults_;
  /// name -> the ops of the body, as a range of minted_.
  std::unordered_map<std::string, std::pair<std::size_t, std::size_t>> procOps_;
  /// name -> the procedures it calls.
  std::unordered_map<std::string, std::vector<std::string>> procCalls_;
  /// The procedures the program holds as function values.
  std::unordered_set<std::string> functionProcs_;
  /// The procedures that call a function a variable holds.
  std::unordered_set<std::string> functionCallers_;
  /// The procedure whose body is being emitted, if any.
  std::optional<std::string> emitting_;
  /// The procedures that write.
  std::unordered_set<std::string> procWrites_;
  /// Whether the program being compiled can meet a lazy value.
  bool lazy_{false};
  /// One `delay e`: the frame its expression runs in, still to be closed.
  struct Delay {
    zigzag::CellRef frame;
    zigzag::CellRef entry;
    zigzag::CellRef out;
    /// The CreateClosure whose operands finishDelays() binds: the closure's
    /// descriptor, then the streams in `held`.
    zigzag::CellRef create;
    /// The op that gives the body cells to write, which finishDelays() names.
    zigzag::CellRef open;
    std::vector<zigzag::CellRef> held;
    std::vector<zigzag::CellRef> captures;
    /// The names in the expression, each in a cell of the frame.
    std::unordered_map<std::string, zigzag::CellRef> names;
    std::vector<std::string> calls;
    /// Whether it calls a function a variable holds.
    bool callsFunctions{false};
    std::pair<std::size_t, std::size_t> ops;
    SourceLocation loc;
  };
  std::vector<std::unique_ptr<Delay>> delays_;
  /// A procedure as a value: the CreateClosure that finishFunctions() gives
  /// its descriptor, once every procedure is emitted.
  struct Function {
    std::string procedure;
    zigzag::CellRef create;
    SourceLocation loc;
  };
  std::vector<Function> functions_;
  /// The one being emitted, if any.
  Delay *delay_{nullptr};
  /// name -> the cell the body's produce writes before returning.
  std::unordered_map<std::string, zigzag::CellRef> procResultCells_;
  /// name -> the export an `import` binds it to.
  std::unordered_map<std::string, zigzag::vortex::abi::ImportTarget> imports_;
  /// name -> how that import was asked for, to bind it again as a function
  /// value.
  std::unordered_map<std::string, zigzag::vortex::abi::CalleeRequest>
      importRequests_;
  /// Every parameter and every name the program assigns.
  std::unordered_set<std::string> variables_;
  /// Whether the program calls an import or a function value, or makes one: it
  /// then walks streams under Vicon's choice points.
  bool walksStreams_{false};
  /// The next imported call hands its answer over instead of copying it.
  bool handOver_{false};
  /// The link sites of the program being compiled withExports().
  std::vector<CompiledProgram::LinkSite> links_;
  /// The cell with the choice depth at which the call being emitted began, in
  /// code that may end it early.
  std::optional<zigzag::CellRef> callDepth_;
  /// name -> the register that names the cell it is bound to, for each name
  /// the code being emitted assigns; one in a delayed expression has a cell of
  /// its own there instead.
  std::unordered_map<std::string, zigzag::CellRef> slots_;
  /// Every register slots_ ever held.
  std::unordered_set<zigzag::CellRef> slotRegisters_;
};

} // namespace xanadu::vicon

#endif // COMMON_XANADU_VICON_COMPILER_HPP
