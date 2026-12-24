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
 *  - Variables live on the cursor's `+d.vars`/`+d.values` scope via `Bind`/
 *    `Resolve` opcodes; `<-` is an ordinary trailed write, `:=` the same
 *    write past the live mark.
 */
#ifndef COMMON_XANADU_VICON_COMPILER_HPP
#define COMMON_XANADU_VICON_COMPILER_HPP

#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "common/xanadu/vicon/ast.hpp"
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
  /// the op enumeration, for moduleOf().
  Compiler *withExports(const bool exports = true) noexcept {
    exports_ = exports;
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

  std::expected<zigzag::CellRef, CompileFailure> emitExpr(const Expr &e);
  std::expected<zigzag::CellRef, CompileFailure>
  emitLiteral(const ELiteral &lit);
  std::expected<zigzag::CellRef, CompileFailure> emitTo(const ETo &to);
  std::expected<zigzag::CellRef, CompileFailure>
  emitAlternation(const EAlternation &alt);
  std::expected<zigzag::CellRef, CompileFailure> emitLimit(const ELimit &lim);
  std::expected<zigzag::CellRef, CompileFailure> emitBinary(const EBinary &b);
  std::expected<zigzag::CellRef, CompileFailure> emitIf(const EIf &e);
  std::expected<zigzag::CellRef, CompileFailure> emitEvery(const EEvery &e);
  std::expected<zigzag::CellRef, CompileFailure> emitWhile(const EWhile &e);
  std::expected<zigzag::CellRef, CompileFailure> emitUntil(const EUntil &e);
  std::expected<zigzag::CellRef, CompileFailure> emitCall(const ECall &c,
                                                          SourceLocation loc);
  /// A call of an imported export: the callee's descriptor entered directly,
  /// or a LinkedCall withExports(); a stream answer generates its items.
  std::expected<zigzag::CellRef, CompileFailure>
  emitImportedCall(const ECall &c,
                   const zigzag::vortex::abi::ImportTarget &target);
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
  /// `!x`: the elements of a list, or the fields of another term.
  std::expected<zigzag::CellRef, CompileFailure> emitElements(const EUnary &e);
  /// Inside a delayed expression, the cell its name @p name is held in.
  [[nodiscard]] std::optional<zigzag::CellRef>
  delayedName(const std::string &name) const;
  /// Closes the frames of every `delay` once each procedure is emitted: a
  /// frame saves the cells of the procedures its expression can reach.
  std::expected<void, CompileFailure> finishDelays();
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
  zigzag::CellRef emitProduce(zigzag::CellRef srcCell);
  /// The produce of an imported call that is itself an argument of one.
  zigzag::CellRef emitHandOver(zigzag::CellRef srcCell);
  /// emitExpr under a produce context ({out, cont}) that differs from the
  /// enclosing one; the previous context is restored on return.
  std::expected<zigzag::CellRef, CompileFailure>
  emitInto(const Expr &e, zigzag::CellRef out, zigzag::CellRef cont);
  /// Emit a statement list / expression sequence: earlier elements produce
  /// into scratch and fall through to the next; the last produces outward.
  std::expected<zigzag::CellRef, CompileFailure>
  emitSequence(const std::vector<ExprPtr> &exprs);
  /// The export stub of procedure @p decl: `p(a1, ..., an)` at top level
  /// over a Nop shell whose input wings are the actual cells (§11.4).
  zigzag::CellRef emitExportStub(const ProcDecl &decl);
  /// @p next, preceded by an op that claims stream ownership for the
  /// cursor when the program calls an import; @p next alone otherwise.
  zigzag::CellRef primeStreams(zigzag::CellRef next);
  /// Where a bounded expression begins, when the program has imports: the op to
  /// enter by, and the cell with the depth of the choice stack there.
  struct Barrier {
    zigzag::CellRef entry{zigzag::noCell};
    std::optional<zigzag::CellRef> depth;
  };
  Barrier openBarrier(zigzag::CellRef next);
  /// Gives up every choice made since @p barrier, then goes on at @p next. An
  /// imported generator makes choices of its own, which no kill flag guards.
  zigzag::CellRef closeBarrier(const Barrier &barrier, zigzag::CellRef next);
  /// Guard @p alt with every active `e \ n` kill flag: returns @p alt when
  /// no limit is being emitted, else the head of a `Branch kill -> KILL`
  /// chain falling through to @p alt (design's poisoned-resume idiom).
  zigzag::CellRef guardedAlt(zigzag::CellRef alt);

  zigzag::vortex::VortexCore &core_;
  zigzag::vortex::VortexVM &vm_;
  zigzag::vortex::VortexStdLib stdlib_;
  std::vector<LoopContext> loopStack_;
  std::optional<zigzag::CellRef> scanSubject_;
  bool exports_{false};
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
    zigzag::CellRef create{zigzag::noCell};
    /// The op that gives the body cells to write, which finishDelays() names.
    zigzag::CellRef open{zigzag::noCell};
    std::vector<zigzag::CellRef> held;
    std::vector<zigzag::CellRef> captures;
    /// The names in the expression, each in a cell of the frame.
    std::unordered_map<std::string, zigzag::CellRef> names;
    std::vector<std::string> calls;
    std::pair<std::size_t, std::size_t> ops;
    SourceLocation loc;
  };
  std::vector<std::unique_ptr<Delay>> delays_;
  /// The one being emitted, if any.
  Delay *delay_{nullptr};
  /// name -> the cell the body's produce writes before returning.
  std::unordered_map<std::string, zigzag::CellRef> procResultCells_;
  /// name -> the export an `import` binds it to.
  std::unordered_map<std::string, zigzag::vortex::abi::ImportTarget> imports_;
  /// The next imported call hands its answer over instead of copying it.
  bool handOver_{false};
  /// The link sites of the program being compiled withExports().
  std::vector<CompiledProgram::LinkSite> links_;
  /// Active `e \ n` sites: every resume path emitted inside an `e` checks
  /// each flag and fails through to the site's kill op (design §limit).
  std::vector<std::pair<zigzag::CellRef, zigzag::CellRef>> killGuards_;
};

} // namespace xanadu::vicon

#endif // COMMON_XANADU_VICON_COMPILER_HPP
