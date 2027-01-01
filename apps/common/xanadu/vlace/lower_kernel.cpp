/**
 * @file lower_kernel.cpp
 * @brief Card L2: the thunk / force / apply kernel, `let`, lambda, application,
 *        letrec and top-level declarations, lowered to Vortex graphs.
 *
 * Representation (every cell below is an arena cell; nothing is host state):
 *  - A *function* is a closure value (CreateClosure) over a frame. Closures are
 *    curried and unary, so `fn x y => b` is a closure whose frame returns a
 *    second closure, and a partial application is just the inner closure.
 *  - A *thunk* is a lazy value of the shape every front end shares
 *    (vortex/lazy_value.hpp): a fresh cell holding its state, whose `d.thunk`
 *    edge names the closure to run. The VM's Force runs it once and repoints
 *    `d.thunk` at a memo of the result.
 *  - A top-level declaration is a global thunk cell, lowered on first use.
 */
#include <algorithm>
#include <functional>
#include <limits>
#include <ranges>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <variant>

#include "common/xanadu/vlace/kernel.hpp"
#include "common/xanadu/vlace/tail_position.hpp"
#include "common/xanadu/vortex/path_cells.hpp"
#include "common/xanadu/vortex/view_cells.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"
#include "common/xanadu/zigzag/query_scalar.hpp"
#include "common/xanadu/zigzag/vlog.hpp"

namespace xanadu::vlace::lower {

namespace {

using zigzag::CellRef;
using zigzag::DimVector;
using zigzag::vortex::CellValue;
using zigzag::vortex::ClosureCallMode;
using zigzag::vortex::ClosureDescriptorSpec;
using zigzag::vortex::ClosureFrameInput;
using zigzag::vortex::ClosureInputSource;
using zigzag::vortex::CopyOrigin;
using zigzag::vortex::FrameDescriptorSpec;
using zigzag::vortex::FramePort;
using zigzag::vortex::FramePortKind;
using zigzag::vortex::LazyMode;
using zigzag::vortex::OpcodeKind;
using zigzag::vortex::abi::SignatureType;

/// Link direction operand for the Link opcode: +1 reads/writes posward.
constexpr std::int64_t linkPosward = 1;

/// How deeply one expression may nest before lowering (and copying a
/// declaration) is refused. The parser and the checker enforce the same bound,
/// but lowering recurses on the host stack and a Compiler can be fed a tree
/// directly, so it keeps its own guard. Reported as BudgetExhausted like the
/// other evaluation budgets.
constexpr std::size_t maxAstDepth = maxExprNesting;

/// Host recursion depth of the functions that walk an expression tree.
thread_local std::size_t astDepth = 0;

class DepthGuard {
public:
  DepthGuard() {
    if (++astDepth > maxAstDepth) {
      --astDepth;
      throw LoweringBudgetExceeded(EvalError{
          .code   = CompileError::BudgetExhausted,
          .detail = "Vlace evaluation budget exhausted: expression nesting",
          .loc    = {}});
    }
  }
  DepthGuard(const DepthGuard &)            = delete;
  DepthGuard &operator=(const DepthGuard &) = delete;
  ~DepthGuard() { --astDepth; }
};

/// Name prefix for a capture the frame records; the name is never looked up
/// (captureOperand receives a ScopeHit, which carries no name).
constexpr std::string_view captureNamePrefix = "#capture:";

// -- Small emission helpers

std::unexpected<EvalError> internalError(std::string detail,
                                         SourceLocation loc = {}) {
  return fail(CompileError::UnexpectedToken, "vlace: " + std::move(detail),
              loc);
}

CellRef emit(LowerContext &ctx, OpcodeKind kind, std::string_view label,
             std::initializer_list<CellRef> inputs,
             std::initializer_list<CellRef> outputs = {}) {
  const auto op = ctx.emitOp(kind, label);
  for (const auto cell : inputs) ctx.emitInput(op, cell);
  for (const auto cell : outputs) ctx.emitOutput(op, cell);
  return op;
}

CellRef intConstant(LowerContext &ctx, std::int64_t value) {
  return ctx.emitConstant(CellValue{value}).cell;
}

CellRef emitApplyClosure(LowerContext &ctx, const std::string_view label,
                         const CellRef handle,
                         const std::optional<CellRef> explicitArgument,
                         const CellRef output) {
  const auto context = ctx.newRegister();
  emit(ctx, OpcodeKind::StreamClear, "#vlace_empty_closure_context", {},
       {context.cell});
  const auto op = ctx.emitOp(OpcodeKind::ApplyClosure, label);
  ctx.emitInput(op, handle);
  ctx.emitInput(op, intConstant(ctx, static_cast<std::int64_t>(
                                         ClosureCallMode::Explicit)));
  ctx.emitInput(op, context.cell);
  ctx.emitInput(op, intConstant(ctx, explicitArgument ? 1 : 0));
  if (explicitArgument) {
    const auto positional = ctx.emitConstant(CellValue{std::string{}});
    ctx.emitInput(op, positional.cell);
    ctx.emitInput(op, *explicitArgument);
  }
  ctx.emitOutput(op, output);
  return op;
}

/// `TailApplyClosure(handle, explicit argument)`: as emitApplyClosure, but it
/// replaces the active frame instead of returning to it (ext.tail-call,
/// design/vortex-module-abi-extensions.md §8.2, §8.8), so it has no output
/// and must have no `+d.spin` successor. Every VLace application is unary and
/// explicit, so @p argument is never absent, unlike emitApplyClosure's.
void emitTailApplyClosure(LowerContext &ctx, const CellRef handle,
                          const CellRef argument) {
  const auto context = ctx.newRegister();
  emit(ctx, OpcodeKind::StreamClear, "#vlace_empty_closure_context", {},
       {context.cell});
  const auto op = ctx.emitOp(OpcodeKind::TailApplyClosure, "#vlace_tail_apply");
  ctx.emitInput(op, handle);
  ctx.emitInput(op, intConstant(ctx, static_cast<std::int64_t>(
                                         ClosureCallMode::Explicit)));
  ctx.emitInput(op, context.cell);
  ctx.emitInput(op, intConstant(ctx, 1));
  const auto positional = ctx.emitConstant(CellValue{std::string{}});
  ctx.emitInput(op, positional.cell);
  ctx.emitInput(op, argument);
  ctx.abandonTail();
  ctx.state().markUsesTailCall();
}

/// `out := Link(subject, dim, +1)`: the cell @p subject links to posward on
/// @p dim, or a null reference when it has no such edge.
Operand emitLinkRead(LowerContext &ctx, CellRef subject, zigzag::DimRef dim) {
  const auto out = ctx.newRegister();
  emit(ctx, OpcodeKind::Link, "#vlace_link_read",
       {subject, dim, intConstant(ctx, linkPosward)}, {out.cell});
  return out;
}

/// Whether @p value is the structural empty list: its own nil-dimension
/// self-link, or the VM's canonical empty cell, never the text "[]". A user
/// string "[]" is an ordinary value. The runtime predicate resolves the nil
/// dimension structurally, so a module instantiated beside another core's
/// dimension still recognizes its nil; a local link test does not.
Operand emitIsStructuralNil(LowerContext &ctx, const CellRef value) {
  const auto refer = ctx.newRegister();
  emit(ctx, OpcodeKind::MakeReference, "#vlace_structural_nil_ref", {value},
       {refer.cell});
  const auto out = ctx.newRegister();
  emit(ctx, OpcodeKind::Nop, "#IS_EMPTY_LIST", {refer.cell}, {out.cell});
  return out;
}

void emitLinkWrite(LowerContext &ctx, CellRef subject, zigzag::DimRef dim,
                   CellRef target) {
  emit(ctx, OpcodeKind::Link, "#vlace_link_write",
       {subject, dim, intConstant(ctx, linkPosward), target});
}

/// Overwrite the scalar content of the cell @p subject names (the Value opcode
/// resolves a reference register to its target, an output would not).
void emitStateWrite(LowerContext &ctx, CellRef subject, CellRef state) {
  const auto zero = intConstant(ctx, 0);
  emit(ctx, OpcodeKind::Value, "#vlace_thunk_state",
       {subject, zero, zero, state});
}

std::vector<CellRef> distinct(std::vector<CellRef> cells) {
  std::unordered_set<CellRef> seen;
  std::erase_if(cells, [&seen](CellRef c) { return !seen.insert(c).second; });
  return cells;
}

/// Swap in an empty Block for the extent of a scope and swap the caller's
/// back, so a throw (the cell budget) cannot leave a half-built frame as the
/// context's current block.
class BlockSwap {
public:
  explicit BlockSwap(LowerContext &ctx)
      : ctx_(ctx), saved_(ctx.swapBlock(Block{})) {}
  BlockSwap(const BlockSwap &)            = delete;
  BlockSwap &operator=(const BlockSwap &) = delete;
  ~BlockSwap() { ctx_.swapBlock(std::move(saved_)); }
  /// The block emitted so far; the current block becomes empty again.
  Block take() { return ctx_.swapBlock(Block{}); }

private:
  LowerContext &ctx_;
  Block saved_;
};

// -- Copying a declaration out of its Program

/// A top-level declaration, copied out of the Program because the Program only
/// lives for one evaluation and a Compiler outlives it.
struct DeclCopy {
  std::vector<Pattern> params;
  Expr body;
  SourceLocation loc;
};

Pattern clonePattern(const PatternNode &p);
Expr cloneExpr(const ExprNode &e);

Pattern clonePattern(const PatternNode &p) {
  const DepthGuard depth;
  auto out  = std::make_unique<PatternNode>();
  out->loc  = p.loc;
  out->node = std::visit(
      [](const auto &n) -> decltype(PatternNode::node) {
        using T = std::decay_t<decltype(n)>;
        if constexpr (std::is_same_v<T, PConstructor>) {
          PConstructor c{.ctor = n.ctor, .args = {}};
          for (const auto &a : n.args) c.args.push_back(clonePattern(*a));
          return c;
        } else if constexpr (std::is_same_v<T, PTuple>) {
          PTuple t;
          for (const auto &a : n.elems) t.elems.push_back(clonePattern(*a));
          return t;
        } else if constexpr (std::is_same_v<T, PRecord>) {
          PRecord r{.ctor = n.ctor, .fields = {}};
          for (const auto &[name, a] : n.fields)
            r.fields.emplace_back(name, clonePattern(*a));
          return r;
        } else {
          return n; // wildcard, variable and literal patterns copy by value
        }
      },
      p.node);
  return out;
}

Expr cloneExpr(const ExprNode &e) {
  const DepthGuard depth;
  auto out    = std::make_unique<ExprNode>();
  out->loc    = e.loc;
  out->needed = e.needed;
  out->node   = std::visit(
      [](const auto &n) -> decltype(ExprNode::node) {
        using T = std::decay_t<decltype(n)>;
        if constexpr (std::is_same_v<T, ELet>) {
          ELet l{.recursive = n.recursive, .bindings = {}, .body = nullptr};
          for (const auto &b : n.bindings)
            l.bindings.push_back(Binding{.pattern = clonePattern(*b.pattern),
                                           .value   = cloneExpr(*b.value)});
          l.body = cloneExpr(*n.body);
          return l;
        } else if constexpr (std::is_same_v<T, EIf>) {
          return EIf{.cond = cloneExpr(*n.cond),
                       .then = cloneExpr(*n.then),
                       .elze = cloneExpr(*n.elze)};
        } else if constexpr (std::is_same_v<T, ECase>) {
          ECase c{.scrutinee = cloneExpr(*n.scrutinee), .alts = {}};
          for (const auto &a : n.alts) {
            Alt alt{.pattern = clonePattern(*a.pattern),
                      .guard   = std::nullopt,
                      .body    = cloneExpr(*a.body)};
            if (a.guard) alt.guard = cloneExpr(**a.guard);
            c.alts.push_back(std::move(alt));
          }
          return c;
        } else if constexpr (std::is_same_v<T, ELambda>) {
          ELambda l{.params = {}, .body = cloneExpr(*n.body)};
          for (const auto &p : n.params) l.params.push_back(clonePattern(*p));
          return l;
        } else if constexpr (std::is_same_v<T, EApp>) {
          return EApp{.fn = cloneExpr(*n.fn), .arg = cloneExpr(*n.arg)};
        } else if constexpr (std::is_same_v<T, EBinOp>) {
          return EBinOp{
                .op = n.op, .lhs = cloneExpr(*n.lhs), .rhs = cloneExpr(*n.rhs)};
        } else if constexpr (std::is_same_v<T, EList>) {
          EList l;
          for (const auto &x : n.elems) l.elems.push_back(cloneExpr(*x));
          return l;
        } else if constexpr (std::is_same_v<T, ETuple>) {
          ETuple t;
          for (const auto &x : n.elems) t.elems.push_back(cloneExpr(*x));
          return t;
        } else if constexpr (std::is_same_v<T, ERecordUpdate>) {
          ERecordUpdate r{.record = cloneExpr(*n.record), .fields = {}};
          for (const auto &[name, x] : n.fields)
            r.fields.emplace_back(name, cloneExpr(*x));
          return r;
        } else {
          return n; // variables, constructors and literals copy by value
        }
      },
      e.node);
  return out;
}

// -- Per-Compiler kernel state

/// One variable a closure frame under construction captured from outside.
struct CaptureRecord {
  CellRef outer;     ///< the register in the frame `depth` frames out
  std::size_t depth; ///< Frame scopes between the use and the binding
  Evaluation state;  ///< what lowering knew about the outer register
  Operand inner;     ///< the register the frame reads it from
};

struct FrameBuild {
  std::vector<CaptureRecord> captures;
};

enum class Phase : std::uint8_t { Declared, Lowering, Ready, Failed };

struct TopLevel {
  std::optional<CellRef> cell; ///< the global thunk cell; none when linked
  Phase phase{Phase::Declared};
  std::shared_ptr<DeclCopy> decl;
  std::optional<EvalError> failure;
  std::optional<CellRef>
      function; ///< the closure root, once a function is built
  /// An import reached through a link at each use (bindLinkedTopLevel).
  LinkedUse linked;
  /// A declaration with no parameters: a lazy value its first force writes.
  bool constant{false};
};

/// A shared frame of one cell in and one out, and the closure of it that a
/// lazy value runs over the cell it holds (layerFrame).
struct LayerFrame {
  CellRef frame;
  CellRef closure;
};

struct KernelState {
  /// The frames that turn an evaluated value into the logic term another
  /// frontend reads, and back.
  std::optional<CellRef> toTermFrame;
  std::optional<CellRef> fromTermFrame;
  /// The frame that performs an IO action through the host's services.
  std::optional<CellRef> performFrame;
  std::optional<CellRef> boxClosure;
  /// The frames that do the same a layer at a time, for a value that crosses
  /// lazily, and the one that makes a list of what a lazy value gives.
  std::optional<LayerFrame> lazyTerm;
  std::optional<LayerFrame> lazyValue;
  std::optional<LayerFrame> lazyList;
  std::optional<CellRef> delegateClosure;
  std::unordered_map<std::string, TopLevel> top;
  std::vector<FrameBuild> frames;
};

KernelState &kernel(LowerContext &ctx) {
  return ctx.state().cardState<KernelState>(Card::Kernel);
}

/// Finalise a reserved frame descriptor from a finished block.
Lowered<void> finalizeFrame(LowerContext &ctx, CellRef reserved,
                            const Block &block,
                            std::vector<FramePort> arguments,
                            FramePort result) {
  if (!block.entry) return internalError("a frame body emitted no operations");
  FrameDescriptorSpec spec{.entry         = block.entry,
                           .locals        = distinct(block.locals),
                           .argumentPorts = std::move(arguments),
                           .resultPorts   = {result}};
  const auto done = ctx.vm().finalizeFrameDescriptor(reserved, spec);
  if (!done) return internalError("frame descriptor: " + done.error().message);
  return {};
}

Lowered<CellRef> makeClosureDescriptor(LowerContext &ctx, CellRef frame,
                                       std::size_t captureStreams,
                                       std::size_t appliedStreams,
                                       std::vector<ClosureFrameInput> inputs) {
  const auto made = ctx.vm().makeClosureDescriptor(
      ClosureDescriptorSpec{.frameDescriptor    = frame,
                            .captureStreamCount = captureStreams,
                            .maxFormalCount     = appliedStreams,
                            .frameInputs        = std::move(inputs)});
  if (!made)
    return internalError("closure descriptor: " + made.error().message);
  return *made;
}

/// `dst := the first cell of a stream port`: StreamBegin + IteratorNext.
void emitUnpackFirst(LowerContext &ctx, CellRef streamPort, CellRef dst) {
  const auto iterator = ctx.newRegister();
  const auto present  = ctx.newRegister();
  emit(ctx, OpcodeKind::StreamBegin, "#vlace_unpack", {streamPort},
       {iterator.cell});
  emit(ctx, OpcodeKind::IteratorNext, "#vlace_unpack_next", {iterator.cell},
       {dst, present.cell});
}

// -- Forcing, and the memo box a built function's thunk is finished with

/// `out := Force(value)` or ForceDeep. A VLace expression has no failure to
/// give, so one inside the thunk's body (it can come from another language's
/// lazy value) is a fault.
Operand emitForce(LowerContext &ctx, const OpcodeKind kind,
                  const std::string_view label, const CellRef value) {
  const auto out = ctx.newRegister();
  emit(ctx, kind, label,
       {value, intConstant(ctx, static_cast<std::int64_t>(LazyMode::Trap))},
       {out.cell});
  return Operand(out.cell, Evaluation::Whnf);
}

/// The closure descriptor of the memo box: one captured cell, returned when
/// applied.
Lowered<CellRef> boxClosureDescriptor(LowerContext &ctx) {
  auto &k = kernel(ctx);
  if (k.boxClosure) return *k.boxClosure;
  const auto reserved = ctx.vm().reserveFrameDescriptor();
  if (!reserved)
    return internalError("frame descriptor: " + reserved.error().message);
  BlockSwap swap(ctx);
  const auto port = ctx.newRegister();
  const auto item = ctx.newRegister();
  const auto res  = ctx.newRegister();
  emitUnpackFirst(ctx, port.cell, item.cell);
  emitCopyReference(ctx, item, res);
  emit(ctx, OpcodeKind::ReturnFrame, "#vlace_return", {*reserved});
  const Block body = swap.take();
  if (auto done = finalizeFrame(ctx, *reserved, body,
                                {FramePort{port.cell, FramePortKind::Stream}},
                                FramePort{res.cell, FramePortKind::Cell});
      !done)
    return std::unexpected(done.error());
  auto closure = makeClosureDescriptor(
      ctx, *reserved, 1, 0,
      {{.source = ClosureInputSource::Capture, .index = 0}});
  if (closure) k.boxClosure = *closure;
  return closure;
}

/// The closure descriptor of an instance's thunk for a module value (OAF-23):
/// one captured cell, the published template thunk, whose code closure it
/// runs when applied. The template itself is never forced, so its module is
/// never written; the instance's own cell keeps the state and the memo.
Lowered<CellRef> delegateClosureDescriptor(LowerContext &ctx) {
  auto &k = kernel(ctx);
  if (k.delegateClosure) return *k.delegateClosure;
  const auto reserved = ctx.vm().reserveFrameDescriptor();
  if (!reserved)
    return internalError("frame descriptor: " + reserved.error().message);
  const auto thunkDim = ctx.state().kernelDims(ctx.core()).thunk;
  BlockSwap swap(ctx);
  const auto port      = ctx.newRegister();
  const auto template_ = ctx.newRegister();
  const auto res       = ctx.newRegister();
  emitUnpackFirst(ctx, port.cell, template_.cell);
  const auto code = emitLinkRead(ctx, template_.cell, thunkDim);
  emitApplyClosure(ctx, "#vlace_delegate_run", code.cell, std::nullopt,
                   res.cell);
  emit(ctx, OpcodeKind::ReturnFrame, "#vlace_return", {*reserved});
  const Block body = swap.take();
  if (auto done = finalizeFrame(ctx, *reserved, body,
                                {FramePort{port.cell, FramePortKind::Stream}},
                                FramePort{res.cell, FramePortKind::Cell});
      !done)
    return std::unexpected(done.error());
  auto closure = makeClosureDescriptor(
      ctx, *reserved, 1, 0,
      {{.source = ClosureInputSource::Capture, .index = 0}});
  if (closure) k.delegateClosure = *closure;
  return closure;
}

/// The text of a closure value's own cell, whose kind stands beside it on the
/// runtime objects' dimension: a function value is in normal form, and is not
/// walked.
constexpr std::string_view closureValueText = zigzag::runtimeObjectProbeText;

/// The logic term's names for a list, which every other frontend reads and
/// writes: `.` with a head and a tail, and `[]`.
constexpr std::string_view termConsName = ".";
constexpr std::string_view termNilName  = "[]";
constexpr std::string_view consName     = "Cons";
constexpr std::string_view nilName      = "Nil";

/// Emits the test of the registers a conversion frame reads: whether @p cell
/// is a value that crosses as it is: a closure, a shape, a path or a view, or
/// an unbound variable.
Operand emitCrossesAsIs(LowerContext &ctx, const CellRef cell) {
  const auto isClosure = ctx.newRegister();
  emit(ctx, OpcodeKind::Eq, "#vlace_convert_is_closure",
       {cell, ctx.emitConstant(CellValue{std::string{closureValueText}}).cell},
       {isClosure.cell});
  const auto isVariable = ctx.newRegister();
  emit(ctx, OpcodeKind::IsVar, "#vlace_convert_is_variable", {cell},
       {isVariable.cell});
  auto asIs = ctx.newRegister();
  emit(ctx, OpcodeKind::Or, "#vlace_convert_as_is",
       {isClosure.cell, isVariable.cell}, {asIs.cell});
  // The marker of a shape and of a path is a link to itself, a view's names the
  // cell it is over.
  for (const auto marker : {zigzag::vortex::shapeMarkerDimension,
                            zigzag::vortex::pathMarkerDimension,
                            zigzag::vortex::viewMarkerDimension}) {
    const auto found =
        emitLinkRead(ctx, cell, ctx.core().findOrMintDimension(marker));
    const auto marked = ctx.newRegister();
    emit(ctx, OpcodeKind::SameCell, "#vlace_convert_is_handle",
         {found.cell, found.cell}, {marked.cell});
    const auto either = ctx.newRegister();
    emit(ctx, OpcodeKind::Or, "#vlace_convert_as_is", {asIs.cell, marked.cell},
         {either.cell});
    asIs = either;
  }
  return asIs;
}

/// The reference to the dimension the evaluated value in @p cell names, when it
/// is a Dim (makeDimTerm); absent for any other value.
Operand emitDimensionEdge(LowerContext &ctx, const CellRef cell) {
  return emitLinkRead(
      ctx, cell,
      ctx.core().findOrMintDimension(zigzag::vortex::dimensionEdgeDimension));
}
Operand emitDimensionOf(LowerContext &ctx, const Operand edge) {
  const auto out = ctx.newRegister();
  emit(ctx, OpcodeKind::CellOfReference, "#vlace_convert_dimension",
       {edge.cell}, {out.cell});
  return out;
}

/// A fresh cell in @p out holding a copy of the scalar @p value names.
void emitScalarCopy(LowerContext &ctx, const CellRef value, const Operand out,
                    const CopyOrigin origin = CopyOrigin::Keep) {
  const auto fresh = ctx.newRegister();
  emit(ctx, OpcodeKind::BoxScalar, "#vlace_convert_cell",
       {ctx.emitConstant(CellValue{std::string{}}).cell}, {fresh.cell});
  emit(ctx, OpcodeKind::Value, "#vlace_convert_copy",
       {fresh.cell, intConstant(ctx, 0), intConstant(ctx, -1), value,
        intConstant(ctx, std::to_underlying(origin))});
  emitCopyReference(ctx, fresh, out);
}

/// The cell that @p value was copied from (vortex/origin.hpp), or itself: what
/// another module gets for it.
Operand emitOriginal(LowerContext &ctx, const CellRef value) {
  const auto out = ctx.newRegister();
  emit(ctx, OpcodeKind::Deref, "#vlace_convert_original", {value}, {out.cell});
  return Operand(out.cell, Evaluation::Whnf);
}

/// `out := a suspended lazy value of what @p closure makes of the cell in
/// @p value`.
Operand emitLazilyMade(LowerContext &ctx, const CellRef closure,
                       const CellRef value) {
  // Cleared each time: the register is one across the turns of a loop.
  const auto capture = ctx.newRegister();
  emit(ctx, OpcodeKind::StreamClear, "#vlace_layer_capture", {},
       {capture.cell});
  emit(ctx, OpcodeKind::StreamAppend, "#vlace_layer_capture", {value},
       {capture.cell});
  const auto code = ctx.newRegister();
  emit(ctx, OpcodeKind::CreateClosure, "#vlace_layer_code",
       {closure, capture.cell}, {code.cell});
  const auto lazy = ctx.newRegister();
  emit(ctx, OpcodeKind::Delay, "#vlace_layer_lazy", {code.cell}, {lazy.cell});
  return lazy;
}

/// A shared frame of one cell in and one out, and the closure of it that a
/// lazy value runs over the one cell it holds.
///
/// The closure's own frame only enters the other. That one names the closure
/// in turn, for the parts it leaves lazy: a frame can be named before it is
/// built, and a closure descriptor can't.
template <class Body>
Lowered<LayerFrame> layerFrame(LowerContext &ctx,
                               std::optional<LayerFrame> KernelState::*cached,
                               const Body &body) {
  if (const auto &made = kernel(ctx).*cached) return *made;
  const auto frame = ctx.vm().reserveFrameDescriptor();
  if (!frame)
    return internalError("frame descriptor: " + frame.error().message);
  const auto entry = ctx.vm().reserveFrameDescriptor();
  if (!entry)
    return internalError("frame descriptor: " + entry.error().message);
  {
    BlockSwap swap(ctx);
    const auto held = ctx.newRegister();
    const auto made = ctx.newRegister();
    emit(ctx, OpcodeKind::InvokeFrame, "#vlace_layer_enter",
         {*frame, held.cell}, {made.cell});
    emit(ctx, OpcodeKind::ReturnFrame, "#vlace_return", {*entry});
    const Block block = swap.take();
    if (auto done = finalizeFrame(ctx, *entry, block,
                                  {FramePort{held.cell, FramePortKind::Cell}},
                                  FramePort{made.cell, FramePortKind::Cell});
        !done)
      return std::unexpected(done.error());
  }
  const auto closure = makeClosureDescriptor(
      ctx, *entry, 1, 0, {{.source = ClosureInputSource::Capture, .index = 0}});
  if (!closure) return std::unexpected(closure.error());

  BlockSwap swap(ctx);
  const auto subject = ctx.newRegister();
  const auto result  = ctx.newRegister();
  const auto value =
      emitForce(ctx, OpcodeKind::Force, "#vlace_layer_force", subject.cell);
  body(value, result, *closure);
  emit(ctx, OpcodeKind::ReturnFrame, "#vlace_return", {*frame});
  const Block block = swap.take();
  if (auto done = finalizeFrame(ctx, *frame, block,
                                {FramePort{subject.cell, FramePortKind::Cell}},
                                FramePort{result.cell, FramePortKind::Cell});
      !done)
    return std::unexpected(done.error());
  const LayerFrame made{.frame = *frame, .closure = *closure};
  kernel(ctx).*cached = made;
  return made;
}

/// The two registers of a test, and its answer.
Operand emitTest(LowerContext &ctx, const OpcodeKind kind, const CellRef left,
                 const CellRef right) {
  const auto out = ctx.newRegister();
  emit(ctx, kind, "#vlace_test", {left, right}, {out.cell});
  return out;
}

CellRef textConstant(LowerContext &ctx, const std::string_view value) {
  return ctx.emitConstant(CellValue{std::string{value}}).cell;
}

/// Turns a value into the logic term every frontend shares (toTerm's shape),
/// one layer at a time: it is evaluated to its outermost constructor, whose
/// name heads a fresh term, and each field is a lazy value that does the same
/// for it. A scalar, a function and a logic variable are themselves. So an
/// infinite value crosses to another language, which evaluates as much of it
/// as it reads.
Lowered<LayerFrame> lazyTermFrame(LowerContext &ctx) {
  return layerFrame(
      ctx, &KernelState::lazyTerm,
      [&ctx](const Operand value, const Operand result, const CellRef closure) {
        const auto grab     = ctx.core().dims().grab;
        const auto step     = ctx.core().dims().step;
        const auto previous = ctx.newRegister();
        const auto slot     = ctx.newRegister();
        const auto name     = ctx.newRegister();
        const auto asIs     = ctx.mintLabel("#vlace_lazy_term_as_is");
        const auto made     = ctx.mintLabel("#vlace_lazy_term_made");
        const auto notCons  = ctx.mintLabel("#vlace_lazy_term_not_cons");
        const auto notNil   = ctx.mintLabel("#vlace_lazy_term_not_nil");
        const auto named    = ctx.mintLabel("#vlace_lazy_term_named");
        const auto fields   = ctx.mintLabel("#vlace_lazy_term_fields");
        const auto toStep   = ctx.mintLabel("#vlace_lazy_term_step");
        const auto ret      = ctx.mintLabel("#vlace_lazy_term_return");
        const auto there    = [&](const Operand reg) {
          return emitTest(ctx, OpcodeKind::SameCell, reg.cell, reg.cell);
        };
        // Whether the value is the constructor @p named of a rank of
        // @p length cells, its header included.
        const auto is = [&](const std::string_view wanted, const CellRef header,
                            const std::int64_t length) {
          return emitTest(
              ctx, OpcodeKind::And,
              emitTest(ctx, OpcodeKind::Eq, value.cell,
                       textConstant(ctx, wanted))
                  .cell,
              emitTest(ctx, OpcodeKind::Eq, header, intConstant(ctx, length))
                  .cell);
        };
        ctx.branchIfFalse(emitCrossesAsIs(ctx, value.cell), made);
        ctx.jumpTo(asIs);
        ctx.placeLabel(made);
        // A Dim is the dimension's own cell elsewhere.
        const auto notDim = ctx.mintLabel("#vlace_lazy_term_not_dimension");
        const auto edge   = emitDimensionEdge(ctx, value.cell);
        ctx.branchIfFalse(there(edge), notDim);
        emitCopyReference(ctx, emitDimensionOf(ctx, edge), result);
        ctx.jumpTo(ret);
        ctx.placeLabel(notDim);
        // A constructor's rank opens with a header holding its length.
        const auto header = emitLinkRead(ctx, value.cell, grab);
        ctx.branchIfFalse(there(header), asIs);
        ctx.branchIfFalse(is(consName, header.cell, 3), notCons);
        emitScalarCopy(ctx, textConstant(ctx, termConsName), name);
        ctx.jumpTo(named);
        ctx.placeLabel(notCons);
        ctx.branchIfFalse(is(nilName, header.cell, 1), notNil);
        // A VLACE Nil is a constructor, but the shared logic term is
        // structural nil: a bare text "[]" would be a user string.
        {
          const auto nil = ctx.newRegister();
          emit(ctx, OpcodeKind::MakeTerm, "#vlace_lazy_term_nil",
               {textConstant(ctx, termNilName)}, {nil.cell});
          emitCopyReference(ctx, nil, result);
          ctx.jumpTo(ret);
        }
        ctx.placeLabel(notNil);
        emitScalarCopy(ctx, value.cell, name);

        ctx.placeLabel(named);
        emitCopyReference(ctx, name, result);
        emitCopyReference(ctx, name, previous);
        emitCopyReference(ctx, emitLinkRead(ctx, header.cell, step), slot);
        ctx.branchIfFalse(there(slot), ret);
        const auto first = emitLazilyMade(ctx, closure, slot.cell);
        emitLinkWrite(ctx, previous.cell, grab, first.cell);
        emitCopyReference(ctx, first, previous);
        ctx.jumpTo(toStep);
        ctx.placeLabel(fields);
        const auto next = emitLazilyMade(ctx, closure, slot.cell);
        emitLinkWrite(ctx, previous.cell, step, next.cell);
        emitCopyReference(ctx, next, previous);
        ctx.placeLabel(toStep);
        emitCopyReference(ctx, emitLinkRead(ctx, slot.cell, step), slot);
        ctx.branchIfFalse(there(slot), ret);
        ctx.jumpTo(fields);

        ctx.placeLabel(asIs);
        emitCopyReference(ctx, value, result);
        ctx.placeLabel(ret);
      });
}

/// lazyTermFrame's inverse, for a lazy value another language passes: its
/// outermost functor as VLACE's constructor (fromTerm's rules), each field a
/// lazy value that does the same for it.
Lowered<LayerFrame> lazyValueFrame(LowerContext &ctx) {
  return layerFrame(
      ctx, &KernelState::lazyValue,
      [&ctx](const Operand forced, const Operand result,
             const CellRef closure) {
        const auto grab     = ctx.core().dims().grab;
        const auto step     = ctx.core().dims().step;
        const auto one      = intConstant(ctx, 1);
        const auto value    = ctx.newRegister();
        const auto count    = ctx.newRegister();
        const auto walker   = ctx.newRegister();
        const auto made     = ctx.newRegister();
        const auto previous = ctx.newRegister();
        const auto notCode  = ctx.mintLabel("#vlace_lazy_value_not_closure");
        const auto asIs     = ctx.mintLabel("#vlace_lazy_value_as_is");
        const auto counting = ctx.mintLabel("#vlace_lazy_value_count");
        const auto counted  = ctx.mintLabel("#vlace_lazy_value_counted");
        const auto notCons  = ctx.mintLabel("#vlace_lazy_value_not_cons");
        const auto notNil   = ctx.mintLabel("#vlace_lazy_value_not_nil");
        const auto headed   = ctx.mintLabel("#vlace_lazy_value_headed");
        const auto fields   = ctx.mintLabel("#vlace_lazy_value_fields");
        const auto ret      = ctx.mintLabel("#vlace_lazy_value_return");
        const auto there    = [&](const Operand reg) {
          return emitTest(ctx, OpcodeKind::SameCell, reg.cell, reg.cell);
        };
        const auto raise = [&](const CellRef to) {
          const auto more = ctx.newRegister();
          emit(ctx, OpcodeKind::Add, "#vlace_lazy_value_arity",
               {count.cell, one}, {more.cell});
          emit(ctx, OpcodeKind::Add, "#vlace_lazy_value_arity", {more.cell},
               {to});
        };
        const auto is = [&](const std::string_view wanted,
                            const std::int64_t arity) {
          return emitTest(
              ctx, OpcodeKind::And,
              emitTest(ctx, OpcodeKind::Eq, value.cell,
                       textConstant(ctx, wanted))
                  .cell,
              emitTest(ctx, OpcodeKind::Eq, count.cell, intConstant(ctx, arity))
                  .cell);
        };
        emit(ctx, OpcodeKind::Deref, "#vlace_lazy_value_deref", {forced.cell},
             {value.cell});
        ctx.branchIfFalse(emitCrossesAsIs(ctx, value.cell), notCode);
        ctx.jumpTo(asIs);
        ctx.placeLabel(notCode);
        emit(ctx, OpcodeKind::Add, "#vlace_lazy_value_arity",
             {intConstant(ctx, 0)}, {count.cell});
        const auto argument = emitLinkRead(ctx, value.cell, grab);
        emitCopyReference(ctx, argument, walker);
        ctx.placeLabel(counting);
        ctx.branchIfFalse(there(walker), counted);
        raise(count.cell);
        emitCopyReference(ctx, emitLinkRead(ctx, walker.cell, step), walker);
        ctx.jumpTo(counting);

        ctx.placeLabel(counted);
        ctx.branchIfFalse(is(termConsName, 2), notCons);
        emitScalarCopy(ctx, textConstant(ctx, consName), made);
        ctx.jumpTo(headed);
        ctx.placeLabel(notCons);
        const auto structuralNil = emitIsStructuralNil(ctx, value.cell);
        ctx.branchIfFalse(emitTest(ctx, OpcodeKind::And, structuralNil.cell,
                                   emitTest(ctx, OpcodeKind::Eq, count.cell,
                                            intConstant(ctx, 0))
                                       .cell),
                          notNil);
        emitScalarCopy(ctx, textConstant(ctx, nilName), made);
        ctx.jumpTo(headed);
        ctx.placeLabel(notNil);
        ctx.branchIfFalse(
            emitTest(ctx, OpcodeKind::Gt, count.cell, intConstant(ctx, 0)),
            asIs);
        emitScalarCopy(ctx, value.cell, made);

        ctx.placeLabel(headed);
        const auto length = ctx.newRegister();
        raise(length.cell);
        const auto header = ctx.newRegister();
        emitScalarCopy(ctx, length.cell, header);
        emitLinkWrite(ctx, made.cell, grab, header.cell);
        emitCopyReference(ctx, made, result);
        emitCopyReference(ctx, header, previous);
        emitCopyReference(ctx, argument, walker);
        ctx.placeLabel(fields);
        ctx.branchIfFalse(there(walker), ret);
        const auto field = emitLazilyMade(ctx, closure, walker.cell);
        emitLinkWrite(ctx, previous.cell, step, field.cell);
        emitCopyReference(ctx, field, previous);
        emitCopyReference(ctx, emitLinkRead(ctx, walker.cell, step), walker);
        ctx.jumpTo(fields);

        ctx.placeLabel(asIs);
        emitCopyReference(ctx, value, result);
        ctx.placeLabel(ret);
      });
}

/// A lazy value passed where a list is wanted: the list it gives, or a list of
/// the one value it is.
Lowered<LayerFrame> lazyListFrame(LowerContext &ctx) {
  return layerFrame(
      ctx, &KernelState::lazyList,
      [&ctx](const Operand forced, const Operand result, CellRef) {
        const auto value   = ctx.newRegister();
        const auto notCons = ctx.mintLabel("#vlace_lazy_list_not_cons");
        const auto single  = ctx.mintLabel("#vlace_lazy_list_single");
        const auto ret     = ctx.mintLabel("#vlace_lazy_list_return");
        emit(ctx, OpcodeKind::Deref, "#vlace_lazy_list_deref", {forced.cell},
             {value.cell});
        emitCopyReference(ctx, value, result);
        const auto fields =
            emitLinkRead(ctx, value.cell, ctx.core().dims().grab);
        const auto is = [&](const std::string_view wanted) {
          return emitTest(ctx, OpcodeKind::Eq, value.cell,
                          textConstant(ctx, wanted));
        };
        ctx.branchIfFalse(is(termConsName), notCons);
        ctx.branchIfFalse(
            emitTest(ctx, OpcodeKind::SameCell, fields.cell, fields.cell),
            single);
        ctx.jumpTo(ret);
        ctx.placeLabel(notCons);
        ctx.branchIfFalse(emitIsStructuralNil(ctx, value.cell), single);
        ctx.jumpTo(ret);
        ctx.placeLabel(single);
        const auto nil = ctx.newRegister();
        emit(ctx, OpcodeKind::MakeTerm, "#vlace_lazy_list_nil",
             {textConstant(ctx, termNilName)}, {nil.cell});
        const auto list = ctx.newRegister();
        emit(ctx, OpcodeKind::MakeTerm, "#vlace_lazy_list_cons",
             {textConstant(ctx, termConsName), value.cell, nil.cell},
             {list.cell});
        emitCopyReference(ctx, list, result);
        ctx.placeLabel(ret);
      });
}

/// Whether @p cell, dereferenced, is a lazy value that is not evaluated yet:
/// Deref reads through one that is.
Operand emitIsUnevaluated(LowerContext &ctx, const CellRef cell) {
  const auto code =
      emitLinkRead(ctx, cell, ctx.state().kernelDims(ctx.core()).thunk);
  return emitTest(ctx, OpcodeKind::SameCell, code.cell, code.cell);
}

/// The shared `toTerm` frame. Argument: an evaluated value (ForceDeep has
/// walked it). Result: a fresh logic term of it, the one shape every frontend
/// shares: a constructor's name with its fields as arguments, a list as `.`
/// and `[]`, a nullary constructor as its name, a scalar as itself. A closure
/// or an unbound variable crosses as it is, under a bound variable where it is
/// an argument, since its own cell may already be one elsewhere. The last
/// field is converted in place, so a list takes no frame per cell.
Lowered<CellRef> toTermFrameDescriptor(LowerContext &ctx) {
  auto &k = kernel(ctx);
  if (k.toTermFrame) return *k.toTermFrame;
  const auto reserved = ctx.vm().reserveFrameDescriptor();
  if (!reserved)
    return internalError("frame descriptor: " + reserved.error().message);
  const auto grab = ctx.core().dims().grab;
  const auto step = ctx.core().dims().step;

  BlockSwap swap(ctx);
  const auto subject  = ctx.newRegister();
  const auto current  = ctx.newRegister();
  const auto result   = ctx.newRegister();
  const auto attached = ctx.newRegister(); // is there a term to attach to
  const auto previous = ctx.newRegister(); // the cell the next one follows
  const auto first    = ctx.newRegister(); // is that cell the term itself
  const auto made     = ctx.newRegister();
  const auto arity    = ctx.newRegister();
  const auto slot     = ctx.newRegister();
  const auto one      = intConstant(ctx, 1);
  const auto zero     = intConstant(ctx, 0);
  const auto set      = [&](const Operand reg, const CellRef value) {
    emit(ctx, OpcodeKind::Add, "#vlace_convert_set", {value}, {reg.cell});
  };
  const auto test = [&](const OpcodeKind kind, const CellRef left,
                        const CellRef right) {
    const auto out = ctx.newRegister();
    emit(ctx, kind, "#vlace_convert_test", {left, right}, {out.cell});
    return out;
  };
  const auto text = [&](const std::string_view value) {
    return ctx.emitConstant(CellValue{std::string{value}}).cell;
  };
  // Links @p cell as the argument after `previous`.
  const auto follow = [&](const CellRef cell) {
    const auto notFirst = ctx.mintLabel("#vlace_to_term_not_first");
    const auto linked   = ctx.mintLabel("#vlace_to_term_linked");
    ctx.branchIfFalse(first, notFirst);
    emitLinkWrite(ctx, previous.cell, grab, cell);
    ctx.jumpTo(linked);
    ctx.placeLabel(notFirst);
    emitLinkWrite(ctx, previous.cell, step, cell);
    ctx.placeLabel(linked);
  };
  // A cell of its own for @p value, which crosses as it is.
  const auto wrap = [&](const CellRef value, const Operand out) {
    const auto variable = ctx.newRegister();
    emit(ctx, OpcodeKind::MakeVar, "#vlace_to_term_position", {},
         {variable.cell});
    const auto bound = ctx.newRegister();
    emit(ctx, OpcodeKind::Unify, "#vlace_to_term_bind", {variable.cell, value},
         {bound.cell});
    emitCopyReference(ctx, variable, out);
  };

  const auto top     = ctx.mintLabel("#vlace_to_term_top");
  const auto convert = ctx.mintLabel("#vlace_to_term_convert");
  const auto direct  = ctx.mintLabel("#vlace_to_term_direct");
  const auto scalar  = ctx.mintLabel("#vlace_to_term_scalar");
  const auto notCons = ctx.mintLabel("#vlace_to_term_not_cons");
  const auto notNil  = ctx.mintLabel("#vlace_to_term_not_nil");
  const auto attach  = ctx.mintLabel("#vlace_to_term_attach");
  const auto root    = ctx.mintLabel("#vlace_to_term_root");
  const auto fields  = ctx.mintLabel("#vlace_to_term_fields");
  const auto placed  = ctx.mintLabel("#vlace_to_term_placed");
  const auto notLast = ctx.mintLabel("#vlace_to_term_not_last");
  const auto fresh   = ctx.mintLabel("#vlace_to_term_fresh");
  const auto ret     = ctx.mintLabel("#vlace_to_term_return");

  emitCopyReference(ctx, subject, current);
  set(attached, zero);
  set(first, zero);

  ctx.placeLabel(top);
  const auto value =
      emitForce(ctx, OpcodeKind::Force, "#vlace_to_term_force", current.cell);
  set(arity, zero);
  ctx.branchIfFalse(emitCrossesAsIs(ctx, value.cell), convert);
  ctx.branchIfFalse(attached, direct);
  wrap(value.cell, made);
  ctx.jumpTo(attach);
  ctx.placeLabel(direct);
  emitCopyReference(ctx, value, result);
  ctx.jumpTo(ret);

  ctx.placeLabel(convert);
  const auto notDim = ctx.mintLabel("#vlace_to_term_not_dimension");
  const auto edge   = emitDimensionEdge(ctx, value.cell);
  ctx.branchIfFalse(test(OpcodeKind::SameCell, edge.cell, edge.cell), notDim);
  // A Dim is the dimension's own cell elsewhere.
  emitCopyReference(ctx, emitDimensionOf(ctx, edge), value);
  ctx.branchIfFalse(attached, direct);
  wrap(value.cell, made);
  ctx.jumpTo(attach);
  ctx.placeLabel(notDim);
  const auto header = emitLinkRead(ctx, value.cell, grab);
  ctx.branchIfFalse(header, scalar);
  emit(ctx, OpcodeKind::Sub, "#vlace_to_term_arity", {header.cell, one},
       {arity.cell});
  emitCopyReference(ctx, emitLinkRead(ctx, header.cell, step), slot);
  ctx.branchIfFalse(
      test(OpcodeKind::And,
           test(OpcodeKind::Eq, value.cell, text(consName)).cell,
           test(OpcodeKind::Eq, arity.cell, intConstant(ctx, 2)).cell),
      notCons);
  emitScalarCopy(ctx, text(termConsName), made);
  ctx.jumpTo(attach);
  ctx.placeLabel(notCons);
  ctx.branchIfFalse(test(OpcodeKind::And,
                         test(OpcodeKind::Eq, value.cell, text(nilName)).cell,
                         test(OpcodeKind::Eq, arity.cell, zero).cell),
                    notNil);
  // `[]` as a Vlog term is structural nil, not a bare text cell: a user
  // string "[]" must stay an ordinary VLACE string.
  emit(ctx, OpcodeKind::MakeTerm, "#vlace_to_term_nil", {text(termNilName)},
       {made.cell});
  ctx.jumpTo(attach);
  ctx.placeLabel(notNil);
  ctx.placeLabel(scalar);
  emitScalarCopy(ctx, value.cell, made);

  ctx.placeLabel(attach);
  ctx.branchIfFalse(attached, root);
  follow(made.cell);
  ctx.jumpTo(placed);
  ctx.placeLabel(root);
  emitCopyReference(ctx, made, result);
  set(attached, one);
  ctx.placeLabel(placed);
  ctx.branchIfFalse(test(OpcodeKind::Gt, arity.cell, zero), ret);
  emitCopyReference(ctx, made, previous);
  set(first, one);

  ctx.placeLabel(fields);
  ctx.branchIfFalse(test(OpcodeKind::Eq, arity.cell, one), notLast);
  emitCopyReference(ctx, slot, current);
  ctx.jumpTo(top);

  ctx.placeLabel(notLast);
  const auto field = ctx.newRegister();
  emit(ctx, OpcodeKind::InvokeFrame, "#vlace_to_term_field",
       {*reserved, slot.cell}, {field.cell});
  const auto position = ctx.newRegister();
  emitCopyReference(ctx, field, position);
  // A value that crosses as it is, or a dimension, may be linked elsewhere.
  const auto shared =
      test(OpcodeKind::Or, emitCrossesAsIs(ctx, field.cell).cell, [&] {
        const auto whole = emitForce(ctx, OpcodeKind::Force,
                                     "#vlace_to_term_field_whole", slot.cell);
        const auto of    = emitDimensionEdge(ctx, whole.cell);
        return test(OpcodeKind::SameCell, of.cell, of.cell).cell;
      }());
  ctx.branchIfFalse(shared, fresh);
  wrap(field.cell, position);
  ctx.placeLabel(fresh);
  follow(position.cell);
  emitCopyReference(ctx, position, previous);
  set(first, zero);
  emitCopyReference(ctx, emitLinkRead(ctx, slot.cell, step), slot);
  const auto fewer = ctx.newRegister();
  emit(ctx, OpcodeKind::Sub, "#vlace_to_term_next", {arity.cell, one},
       {fewer.cell});
  set(arity, fewer.cell);
  ctx.jumpTo(fields);

  ctx.placeLabel(ret);
  emit(ctx, OpcodeKind::ReturnFrame, "#vlace_return", {*reserved});
  const Block body = swap.take();
  if (auto done = finalizeFrame(ctx, *reserved, body,
                                {FramePort{subject.cell, FramePortKind::Cell}},
                                FramePort{result.cell, FramePortKind::Cell});
      !done)
    return std::unexpected(done.error());
  k.toTermFrame = *reserved;
  return *reserved;
}

/// The shared `fromTerm` frame, toTerm's inverse. Argument: a cell another
/// frontend handed over. Result: the VLACE value of the logic term it is, in
/// fresh cells: `.` with two arguments and `[]` as a list, any other term as
/// the constructor of its name and arity, a scalar or a closure as itself, and
/// a lazy value not evaluated yet as a lazy value (lazyValueFrame). An unbound
/// variable is itself too: a value a program can hold and pass on, and that no
/// pattern but a name matches.
Lowered<CellRef> fromTermFrameDescriptor(LowerContext &ctx) {
  auto &k = kernel(ctx);
  if (k.fromTermFrame) return *k.fromTermFrame;
  const auto lazily = lazyValueFrame(ctx);
  if (!lazily) return std::unexpected(lazily.error());
  const auto reserved = ctx.vm().reserveFrameDescriptor();
  if (!reserved)
    return internalError("frame descriptor: " + reserved.error().message);
  const auto grab = ctx.core().dims().grab;
  const auto step = ctx.core().dims().step;

  BlockSwap swap(ctx);
  const auto subject  = ctx.newRegister();
  const auto current  = ctx.newRegister();
  const auto result   = ctx.newRegister();
  const auto attached = ctx.newRegister();
  const auto previous = ctx.newRegister();
  const auto made     = ctx.newRegister();
  const auto count    = ctx.newRegister();
  const auto slot     = ctx.newRegister();
  const auto one      = intConstant(ctx, 1);
  const auto zero     = intConstant(ctx, 0);
  const auto set      = [&](const Operand reg, const CellRef value) {
    emit(ctx, OpcodeKind::Add, "#vlace_convert_set", {value}, {reg.cell});
  };
  const auto test = [&](const OpcodeKind kind, const CellRef left,
                        const CellRef right) {
    const auto out = ctx.newRegister();
    emit(ctx, kind, "#vlace_convert_test", {left, right}, {out.cell});
    return out;
  };
  const auto text = [&](const std::string_view value) {
    return ctx.emitConstant(CellValue{std::string{value}}).cell;
  };
  const auto top       = ctx.mintLabel("#vlace_from_term_top");
  const auto evaluated = ctx.mintLabel("#vlace_from_term_evaluated");
  const auto notCode   = ctx.mintLabel("#vlace_from_term_not_closure");
  const auto direct    = ctx.mintLabel("#vlace_from_term_direct");
  const auto counting  = ctx.mintLabel("#vlace_from_term_count");
  const auto counted   = ctx.mintLabel("#vlace_from_term_counted");
  const auto notCons   = ctx.mintLabel("#vlace_from_term_not_cons");
  const auto notNil    = ctx.mintLabel("#vlace_from_term_not_nil");
  const auto headed    = ctx.mintLabel("#vlace_from_term_headed");
  const auto plain     = ctx.mintLabel("#vlace_from_term_plain");
  const auto attach    = ctx.mintLabel("#vlace_from_term_attach");
  const auto root      = ctx.mintLabel("#vlace_from_term_root");
  const auto placed    = ctx.mintLabel("#vlace_from_term_placed");
  const auto fields    = ctx.mintLabel("#vlace_from_term_fields");
  const auto notLast   = ctx.mintLabel("#vlace_from_term_not_last");
  const auto freshSlot = ctx.mintLabel("#vlace_from_term_fresh");
  const auto ret       = ctx.mintLabel("#vlace_from_term_return");

  emitCopyReference(ctx, subject, current);
  set(attached, zero);

  ctx.placeLabel(top);
  const auto value = ctx.newRegister();
  emit(ctx, OpcodeKind::Deref, "#vlace_from_term_deref", {current.cell},
       {value.cell});
  set(count, zero);
  ctx.branchIfFalse(emitIsUnevaluated(ctx, value.cell), evaluated);
  emitCopyReference(ctx, emitLazilyMade(ctx, lazily->closure, value.cell),
                    made);
  ctx.jumpTo(attach);
  ctx.placeLabel(evaluated);
  ctx.branchIfFalse(emitCrossesAsIs(ctx, value.cell), notCode);
  ctx.branchIfFalse(attached, direct);
  auto held = forwardSlot(ctx, Operand(value.cell, Evaluation::Whnf));
  if (!held) return std::unexpected(held.error());
  emitCopyReference(ctx, *held, made);
  ctx.jumpTo(attach);
  ctx.placeLabel(direct);
  emitCopyReference(ctx, value, result);
  ctx.jumpTo(ret);

  ctx.placeLabel(notCode);
  const auto argument = emitLinkRead(ctx, value.cell, grab);
  emitCopyReference(ctx, argument, slot);
  const auto walker = ctx.newRegister();
  emitCopyReference(ctx, argument, walker);
  ctx.placeLabel(counting);
  // Whether there is an argument, not whether what it holds is true.
  ctx.branchIfFalse(test(OpcodeKind::SameCell, walker.cell, walker.cell),
                    counted);
  const auto greater = ctx.newRegister();
  emit(ctx, OpcodeKind::Add, "#vlace_from_term_arity", {count.cell, one},
       {greater.cell});
  set(count, greater.cell);
  emitCopyReference(ctx, emitLinkRead(ctx, walker.cell, step), walker);
  ctx.jumpTo(counting);

  ctx.placeLabel(counted);
  ctx.branchIfFalse(
      test(OpcodeKind::And,
           test(OpcodeKind::Eq, value.cell, text(termConsName)).cell,
           test(OpcodeKind::Eq, count.cell, intConstant(ctx, 2)).cell),
      notCons);
  emitScalarCopy(ctx, text(consName), made);
  ctx.jumpTo(headed);
  ctx.placeLabel(notCons);
  const auto structuralNil = emitIsStructuralNil(ctx, value.cell);
  ctx.branchIfFalse(test(OpcodeKind::And, structuralNil.cell,
                         test(OpcodeKind::Eq, count.cell, zero).cell),
                    notNil);
  emitScalarCopy(ctx, text(nilName), made);
  ctx.jumpTo(headed);
  ctx.placeLabel(notNil);
  ctx.branchIfFalse(test(OpcodeKind::Gt, count.cell, zero), plain);
  emitScalarCopy(ctx, value.cell, made);

  // A VLACE term's rank opens with a header holding its length.
  ctx.placeLabel(headed);
  const auto length = ctx.newRegister();
  emit(ctx, OpcodeKind::Add, "#vlace_from_term_length", {count.cell, one},
       {length.cell});
  const auto header = ctx.newRegister();
  emitScalarCopy(ctx, length.cell, header);
  emitLinkWrite(ctx, made.cell, grab, header.cell);
  ctx.jumpTo(attach);

  ctx.placeLabel(plain);
  emitScalarCopy(ctx, value.cell, made, CopyOrigin::Name);

  ctx.placeLabel(attach);
  ctx.branchIfFalse(attached, root);
  emitLinkWrite(ctx, previous.cell, step, made.cell);
  ctx.jumpTo(placed);
  ctx.placeLabel(root);
  emitCopyReference(ctx, made, result);
  set(attached, one);
  ctx.placeLabel(placed);
  ctx.branchIfFalse(test(OpcodeKind::Gt, count.cell, zero), ret);
  emitCopyReference(ctx, header, previous);

  ctx.placeLabel(fields);
  ctx.branchIfFalse(test(OpcodeKind::Eq, count.cell, one), notLast);
  emitCopyReference(ctx, slot, current);
  ctx.jumpTo(top);

  ctx.placeLabel(notLast);
  const auto field = ctx.newRegister();
  emit(ctx, OpcodeKind::InvokeFrame, "#vlace_from_term_field",
       {*reserved, slot.cell}, {field.cell});
  const auto position = ctx.newRegister();
  emitCopyReference(ctx, field, position);
  ctx.branchIfFalse(emitCrossesAsIs(ctx, field.cell), freshSlot);
  auto forwarded = forwardSlot(ctx, Operand(field.cell, Evaluation::Whnf));
  if (!forwarded) return std::unexpected(forwarded.error());
  emitCopyReference(ctx, *forwarded, position);
  ctx.placeLabel(freshSlot);
  emitLinkWrite(ctx, previous.cell, step, position.cell);
  emitCopyReference(ctx, position, previous);
  emitCopyReference(ctx, emitLinkRead(ctx, slot.cell, step), slot);
  const auto fewer = ctx.newRegister();
  emit(ctx, OpcodeKind::Sub, "#vlace_from_term_next", {count.cell, one},
       {fewer.cell});
  set(count, fewer.cell);
  ctx.jumpTo(fields);

  ctx.placeLabel(ret);
  emit(ctx, OpcodeKind::ReturnFrame, "#vlace_return", {*reserved});
  const Block body = swap.take();
  if (auto done = finalizeFrame(ctx, *reserved, body,
                                {FramePort{subject.cell, FramePortKind::Cell}},
                                FramePort{result.cell, FramePortKind::Cell});
      !done)
    return std::unexpected(done.error());
  k.fromTermFrame = *reserved;
  return *reserved;
}

// -- Closure frames

/// A closure whose frame is built: its descriptor and what it captures.
struct BuiltClosure {
  CellRef descriptor;
  std::vector<CaptureRecord> captures; ///< in capture-stream order
};

/// Keeps the kernel's frame stack, the lexical scope and the context's current
/// block balanced across the early returns and throws of a frame under
/// construction.
class FrameScope {
public:
  explicit FrameScope(LowerContext &ctx)
      : ctx_(ctx), swap_(ctx), scope_(ctx.pushScope(ScopeKind::Frame)) {
    kernel(ctx).frames.emplace_back();
  }
  FrameScope(const FrameScope &)            = delete;
  FrameScope &operator=(const FrameScope &) = delete;
  ~FrameScope() { kernel(ctx_).frames.pop_back(); }
  Block take() { return swap_.take(); }
  [[nodiscard]] std::vector<CaptureRecord> captures() const {
    return kernel(ctx_).frames.back().captures;
  }

private:
  LowerContext &ctx_;
  BlockSwap swap_;
  LowerContext::ScopeGuard scope_;
};

/// @p body returns the frame's result expression in WHNF, or std::nullopt
/// when it ended the frame itself with a tail row (ext.tail-call, design
/// §8.8): buildClosure then skips the copy into the result register and the
/// ReturnFrame that would otherwise close the frame a second time.
using BodyFn = std::function<Lowered<std::optional<Operand>>(
    LowerContext &, std::optional<Operand>)>;

Lowered<Operand> toWhnf(LowerContext &ctx, Operand v, SourceLocation loc) {
  if (v.state == Evaluation::Whnf) return v;
  return forceOperand(ctx, v, loc);
}

/// Build a closure frame. @p takesArgument adds one applied stream, whose
/// single cell is handed to @p body as its Operand; @p body's result is this
/// frame's own tail position (ext.tail-call, design §8.8).
Lowered<BuiltClosure> buildClosure(LowerContext &ctx, bool takesArgument,
                                   const BodyFn &body, SourceLocation loc) {
  const DepthGuard depth;
  const auto reserved = ctx.vm().reserveFrameDescriptor();
  if (!reserved)
    return internalError("frame descriptor: " + reserved.error().message, loc);

  FrameScope frame(ctx);
  std::optional<Operand> item;
  if (takesArgument) item = ctx.newRegister();
  auto result = body(ctx, item);
  if (!result) return std::unexpected(result.error());
  // The result port every closure built here declares, whether or not this
  // invocation's body writes it: a tail call that replaced the frame fills
  // the caller's own result slots directly and never reaches this one.
  const auto returned = ctx.newRegister();
  if (*result) {
    emitCopyReference(ctx, **result, returned);
    emit(ctx, OpcodeKind::ReturnFrame, "#vlace_return", {*reserved});
  }

  const auto captures   = frame.captures();
  const Block bodyBlock = frame.take();

  // Unpacking the streams has to run before the body, but which variables the
  // body captures is only known once it is lowered: emit it into a block of
  // its own and chain the two.
  std::vector<FramePort> ports;
  std::vector<ClosureFrameInput> inputs;
  if (!captures.empty()) {
    const auto port     = ctx.newRegister();
    const auto iterator = ctx.newRegister();
    emit(ctx, OpcodeKind::StreamBegin, "#vlace_unpack_captures", {port.cell},
         {iterator.cell});
    for (const auto &capture : captures) {
      const auto present = ctx.newRegister();
      emit(ctx, OpcodeKind::IteratorNext, "#vlace_unpack_capture",
           {iterator.cell}, {capture.inner.cell, present.cell});
    }
    ports.emplace_back(port.cell, FramePortKind::Stream);
    inputs.push_back({.source = ClosureInputSource::Capture, .index = 0});
  }
  if (item) {
    const auto port = ctx.newRegister();
    emitUnpackFirst(ctx, port.cell, item->cell);
    ports.emplace_back(port.cell, FramePortKind::Stream);
    inputs.push_back({.source = ClosureInputSource::Applied, .index = 0});
  }
  const Block prologue = frame.take();
  Block whole          = bodyBlock;
  if (prologue.entry) {
    if (bodyBlock.entry) {
      zigzag::expectWritten(ctx.arena().link(
          *prologue.tail, ctx.core().dims().spin, false, *bodyBlock.entry));
    }
    whole.entry = prologue.entry;
    whole.locals.insert(whole.locals.end(), prologue.locals.begin(),
                        prologue.locals.end());
  }
  if (auto done = finalizeFrame(ctx, *reserved, whole, std::move(ports),
                                FramePort{returned.cell, FramePortKind::Cell});
      !done)
    return std::unexpected(done.error());
  auto descriptor =
      makeClosureDescriptor(ctx, *reserved, captures.empty() ? 0 : 1,
                            takesArgument ? 1 : 0, std::move(inputs));
  if (!descriptor) return std::unexpected(descriptor.error());
  return BuiltClosure{.descriptor = *descriptor, .captures = captures};
}

/// Emit the creation of a built closure in the current frame; the result is a
/// register naming the closure.
Lowered<Operand> emitClosureCreation(LowerContext &ctx,
                                     const BuiltClosure &built,
                                     SourceLocation loc) {
  std::vector<CellRef> sources;
  sources.reserve(built.captures.size());
  for (const auto &capture : built.captures) {
    if (capture.depth <= 1) {
      sources.push_back(capture.outer);
      continue;
    }
    // The binding lives further out than the frame that creates this closure,
    // so that frame has to capture it first.
    auto hop = captureOperand(
        ctx,
        ScopeHit{.operand    = Operand(capture.outer, capture.state),
                 .frameDepth = capture.depth - 1},
        loc);
    if (!hop) return hop;
    sources.push_back(hop->cell);
  }
  std::optional<Operand> stream;
  if (!sources.empty()) {
    stream = ctx.newRegister();
    const auto append =
        ctx.emitOp(OpcodeKind::StreamAppend, "#vlace_capture_stream");
    for (const auto cell : sources) ctx.emitInput(append, cell);
    ctx.emitOutput(append, stream->cell);
  }
  const auto handle = ctx.newRegister();
  const auto create = ctx.emitOp(OpcodeKind::CreateClosure, "#vlace_closure");
  ctx.emitInput(create, built.descriptor);
  if (stream) ctx.emitInput(create, stream->cell);
  ctx.emitOutput(create, handle.cell);
  return Operand(handle.cell, Evaluation::Whnf);
}

Lowered<BuiltClosure> buildThunkClosure(LowerContext &ctx, const ExprNode &e) {
  return buildClosure(
      ctx, false,
      [&e](LowerContext &c, std::optional<Operand>)
          -> Lowered<std::optional<Operand>> { return lowerExprTail(c, e); },
      e.loc);
}

/// Bind a lambda parameter to the cell the closure was applied to. A variable
/// binds directly; any other pattern is matched, and a mismatch fails at run
/// time (spike: the arity of a lambda is not statically a match).
Lowered<void> bindParameter(LowerContext &ctx, const PatternNode &p,
                            Operand item) {
  if (const auto *var = std::get_if<PVar>(&p.node)) {
    ctx.bind(var->name, item);
    return {};
  }
  if (std::holds_alternative<PWildcard>(p.node)) return {};
  PatternSite site{.scrutinee = item,
                   .join      = ctx.mintLabel("#vlace_param_mismatch"),
                   .branches  = {}};
  if (auto matched = lowerPattern(ctx, p, site); !matched) return matched;
  if (site.branches.empty()) return {};
  const auto ok = ctx.mintLabel("#vlace_param_matched");
  ctx.jumpTo(ok);
  ctx.placeLabel(site.join);
  ctx.emitRuntimeFailure(CompileError::NonExhaustiveMatch, p.loc,
                         "lambda argument did not match its parameter pattern");
  ctx.placeLabel(ok);
  return {};
}

/// The closure for parameters `index..` of a lambda: it binds one parameter
/// and either returns the closure for the rest or evaluates the body.
Lowered<BuiltClosure> buildLambdaClosure(LowerContext &ctx,
                                         const std::vector<Pattern> &params,
                                         std::size_t index,
                                         const ExprNode &body,
                                         SourceLocation loc) {
  return buildClosure(
      ctx, true,
      [&params, index, &body, loc](LowerContext &c, std::optional<Operand> item)
          -> Lowered<std::optional<Operand>> {
        if (auto bound = bindParameter(c, *params[index], *item); !bound)
          return std::unexpected(bound.error());
        if (index + 1 < params.size()) {
          // Building the next curried closure is a value, not a call: never
          // a tail position to replace.
          auto rest = buildLambdaClosure(c, params, index + 1, body, loc);
          if (!rest) return std::unexpected(rest.error());
          auto created = emitClosureCreation(c, *rest, loc);
          if (!created) return std::unexpected(created.error());
          return std::optional<Operand>{*created};
        }
        return lowerExprTail(c, body);
      },
      loc);
}

// -- Thunks

/// A fresh cell to be a thunk. BoxScalar mints a new cell per execution
/// holding the scalar read from its input, which is how a frame that runs many
/// times gets a distinct thunk identity each time.
Operand freshThunkCell(LowerContext &ctx) {
  const auto cell = ctx.newRegister();
  emit(ctx, OpcodeKind::BoxScalar, "#vlace_thunk_cell",
       {intConstant(ctx, thunkSuspended)}, {cell.cell});
  return cell;
}

/// A thunk of @p e: its closure, delayed.
Lowered<Operand> delayedThunk(LowerContext &ctx, const ExprNode &e) {
  auto built = buildThunkClosure(ctx, e);
  if (!built) return std::unexpected(built.error());
  auto code = emitClosureCreation(ctx, *built, e.loc);
  if (!code) return std::unexpected(code.error());
  const auto cell = ctx.newRegister();
  emit(ctx, OpcodeKind::Delay, "#vlace_thunk", {code->cell}, {cell.cell});
  return cell;
}

/// Give the thunk cell @p cell the code for @p e. For a `let`, whose
/// right-hand sides capture the cells of the whole group, so those exist
/// before any code does.
Lowered<void> installThunk(LowerContext &ctx, Operand cell, const ExprNode &e) {
  auto built = buildThunkClosure(ctx, e);
  if (!built) return std::unexpected(built.error());
  auto code = emitClosureCreation(ctx, *built, e.loc);
  if (!code) return std::unexpected(code.error());
  emitLinkWrite(ctx, cell.cell, ctx.state().kernelDims(ctx.core()).thunk,
                code->cell);
  return {};
}

/// The constructor and arguments when @p e is a constructor applied to exactly
/// its arity, which builds a term directly instead of calling a builder.
struct SaturatedCtor {
  std::string name;
  std::vector<const ExprNode *> args;
};

std::optional<SaturatedCtor> saturatedConstructor(LowerContext &ctx,
                                                  const EApp &e) {
  std::vector<const ExprNode *> reversed{e.arg.get()};
  const ExprNode *head = e.fn.get();
  while (const auto *inner = std::get_if<EApp>(&head->node)) {
    reversed.push_back(inner->arg.get());
    head = inner->fn.get();
  }
  const auto *ctor = std::get_if<ECtor>(&head->node);
  if (ctor == nullptr || ctor->name == "True" || ctor->name == "False")
    return std::nullopt;
  const auto info = ctx.state().ctors().find(ctor->name);
  if (!info || info->arity != reversed.size()) return std::nullopt;
  return SaturatedCtor{.name = ctor->name,
                       .args = std::vector<const ExprNode *>(reversed.rbegin(),
                                                             reversed.rend())};
}

/// Forms whose value is a constructor, lambda or literal: already in WHNF, so
/// no thunk is needed to delay them (their own fields are lazy).
bool isStaticWhnf(LowerContext &ctx, const ExprNode &e) {
  return std::visit(
      [&ctx](const auto &n) -> bool {
        using T = std::decay_t<decltype(n)>;
        if constexpr (std::is_same_v<T, ELiteral> ||
                      std::is_same_v<T, ELambda> || std::is_same_v<T, ECtor> ||
                      std::is_same_v<T, ETuple> || std::is_same_v<T, EList>) {
          return true;
        } else if constexpr (std::is_same_v<T, EBinOp>) {
          return n.op == ":";
        } else if constexpr (std::is_same_v<T, EApp>) {
          return saturatedConstructor(ctx, n).has_value();
        } else if constexpr (std::is_same_v<T, ERecordUpdate>) {
          return std::holds_alternative<ECtor>(n.record->node);
        } else {
          return false;
        }
      },
      e.node);
}

Lowered<Operand> applyTo(LowerContext &ctx, const ExprNode &fn,
                         const ExprNode &arg, SourceLocation loc) {
  auto callee = lowerExpr(ctx, fn);
  if (!callee) return callee;
  auto function = toWhnf(ctx, *callee, loc);
  if (!function) return function;
  auto argument = lowerLazy(ctx, arg);
  if (!argument) return argument;
  return applyOperand(ctx, *function, *argument, loc);
}

/// `fn arg`, in tail position (ext.tail-call, design §8.8): the callee and
/// argument are lowered exactly as applyTo lowers them, and the call replaces
/// the active frame instead of returning to it.
Lowered<std::optional<Operand>> applyToTail(LowerContext &ctx,
                                            const ExprNode &fn,
                                            const ExprNode &arg,
                                            SourceLocation loc) {
  auto callee = lowerExpr(ctx, fn);
  if (!callee) return std::unexpected(callee.error());
  auto function = toWhnf(ctx, *callee, loc);
  if (!function) return std::unexpected(function.error());
  auto argument = lowerLazy(ctx, arg);
  if (!argument) return std::unexpected(argument.error());
  emitTailApplyClosure(ctx, function->cell, argument->cell);
  return std::optional<Operand>{std::nullopt};
}

} // namespace

void emitCopyReference(LowerContext &ctx, Operand src, Operand dst) {
  emit(ctx, OpcodeKind::CopyCellRefs, "#vlace_copy_ref", {src.cell},
       {dst.cell});
}

namespace {

/// Shared lowering of `let`: @p tail puts the body (the `in` expression) in
/// tail position (ext.tail-call, design §8.8), lowered by lowerExprTail; a
/// body that tail-calls ends the frame and reports std::nullopt. Installing
/// the bindings' thunks is never a tail position itself: it is a value, not
/// this expression's own last step.
Lowered<std::optional<Operand>> lowerLetCore(LowerContext &ctx, const ELet &e,
                                             bool tail) {
  const DepthGuard depth;
  for (const auto &b : e.bindings) {
    if (!std::holds_alternative<PVar>(b.pattern->node)) {
      return fail(CompileError::NonExhaustiveMatch,
                  "let binds a simple variable (destructuring let is a later "
                  "stage)",
                  b.pattern->loc);
    }
  }
  const auto scope = ctx.pushScope(ScopeKind::Block);
  if (e.recursive) {
    // Every right-hand side sees every name, so the cells they name are there
    // before any code is.
    std::vector<std::optional<Operand>> thunks;
    thunks.reserve(e.bindings.size());
    for (const auto &b : e.bindings) {
      const auto &name = std::get<PVar>(b.pattern->node).name;
      if (std::holds_alternative<ELiteral>(b.value->node)) {
        // A literal cannot refer to any name, so it needs no thunk.
        auto constant = lowerExpr(ctx, *b.value);
        if (!constant) return std::unexpected(constant.error());
        ctx.bind(name, *constant);
        thunks.emplace_back(std::nullopt);
        continue;
      }
      const auto cell = freshThunkCell(ctx);
      ctx.bind(name, cell);
      thunks.emplace_back(cell);
    }
    for (std::size_t i = 0; i < e.bindings.size(); ++i) {
      if (!thunks[i]) continue;
      if (auto installed = installThunk(ctx, *thunks[i], *e.bindings[i].value);
          !installed)
        return std::unexpected(installed.error());
    }
  } else {
    // A right-hand side sees the names before it (§5.2), not its own.
    for (const auto &b : e.bindings) {
      auto value = lowerLazy(ctx, *b.value);
      if (!value) return std::unexpected(value.error());
      ctx.bind(std::get<PVar>(b.pattern->node).name, *value);
    }
  }
  if (tail) return lowerExprTail(ctx, *e.body);
  auto body = lowerExpr(ctx, *e.body);
  if (!body) return std::unexpected(body.error());
  auto value = toWhnf(ctx, *body, e.body->loc);
  if (!value) return std::unexpected(value.error());
  return std::optional<Operand>{*value};
}

} // namespace

Lowered<Operand> lowerLet(LowerContext &ctx, const ELet &e, SourceLocation) {
  auto outcome = lowerLetCore(ctx, e, false);
  if (!outcome) return std::unexpected(outcome.error());
  // tail=false never ends the frame.
  return **outcome;
}

Lowered<std::optional<Operand>> lowerLetTail(LowerContext &ctx, const ELet &e,
                                             SourceLocation) {
  return lowerLetCore(ctx, e, true);
}

Lowered<Operand> lowerLambda(LowerContext &ctx, const ELambda &e,
                             SourceLocation loc) {
  if (e.params.empty())
    return internalError("a lambda without parameters", loc);
  if (auto linear = checkLinear(e.params); !linear)
    return std::unexpected(linear.error());
  auto built = buildLambdaClosure(ctx, e.params, 0, *e.body, loc);
  if (!built) return std::unexpected(built.error());
  return emitClosureCreation(ctx, *built, loc);
}

namespace {

/// The call of an imported predicate that @p e writes out in full, when it is
/// one: only there may `_` leave an argument open, and only there does the
/// number of arguments pick the predicate among those of its name.
std::optional<Lowered<Operand>>
lowerPredicateCall(LowerContext &ctx, const EApp &e, const SourceLocation loc) {
  std::vector<const ExprNode *> args{e.arg.get()};
  const ExprNode *head = e.fn.get();
  while (const auto *inner = std::get_if<EApp>(&head->node)) {
    args.push_back(inner->arg.get());
    head = inner->fn.get();
  }
  const auto *name = std::get_if<EVar>(&head->node);
  if (name == nullptr || !isImportedPredicate(ctx, name->name, args.size()) ||
      ctx.lookup(name->name) || kernel(ctx).top.contains(name->name))
    return std::nullopt;
  std::vector<Operand> operands;
  for (const auto *arg : args | std::views::reverse) {
    const auto *var = std::get_if<EVar>(&arg->node);
    auto operand    = var != nullptr && var->name == openArgumentName
                          ? openArgument(ctx)
                          : lowerLazy(ctx, *arg);
    if (!operand) return std::unexpected(operand.error());
    operands.push_back(*operand);
  }
  return lowerPredicate(ctx, name->name, operands, loc);
}

} // namespace

Lowered<Operand> lowerApp(LowerContext &ctx, const EApp &e,
                          SourceLocation loc) {
  const DepthGuard depth;
  if (const auto ctor = saturatedConstructor(ctx, e)) {
    std::vector<Operand> fields;
    fields.reserve(ctor->args.size());
    for (const auto *arg : ctor->args) {
      auto field = lowerLazy(ctx, *arg);
      if (!field) return field;
      fields.push_back(*field);
    }
    return makeTerm(ctx, ctor->name, fields, loc); // L3
  }
  if (auto call = lowerPredicateCall(ctx, e, loc)) return *call; // L9
  return applyTo(ctx, *e.fn, *e.arg, loc);
}

Lowered<Operand> lowerDollar(LowerContext &ctx, const EBinOp &e,
                             SourceLocation loc) {
  return applyTo(ctx, *e.lhs, *e.rhs, loc);
}

Lowered<std::optional<Operand>> lowerAppTail(LowerContext &ctx, const EApp &e,
                                             SourceLocation loc) {
  const DepthGuard depth;
  if (const auto ctor = saturatedConstructor(ctx, e)) {
    // Building a term is a value, not a call: never a tail position to
    // replace.
    std::vector<Operand> fields;
    fields.reserve(ctor->args.size());
    for (const auto *arg : ctor->args) {
      auto field = lowerLazy(ctx, *arg);
      if (!field) return std::unexpected(field.error());
      fields.push_back(*field);
    }
    auto term = makeTerm(ctx, ctor->name, fields, loc); // L3
    if (!term) return std::unexpected(term.error());
    return std::optional<Operand>{*term};
  }
  if (auto call = lowerPredicateCall(ctx, e, loc)) { // L9
    if (!*call) return std::unexpected(call->error());
    return std::optional<Operand>{**call};
  }
  return applyToTail(ctx, *e.fn, *e.arg, loc);
}

Lowered<std::optional<Operand>>
lowerDollarTail(LowerContext &ctx, const EBinOp &e, SourceLocation loc) {
  return applyToTail(ctx, *e.lhs, *e.rhs, loc);
}

Lowered<void> lowerValueDecl(LowerContext &ctx, const ValueDecl &d,
                             SourceLocation loc) {
  if (auto linear = checkLinear(d.params); !linear)
    return std::unexpected(linear.error());
  auto copy = std::make_shared<DeclCopy>();
  for (const auto &p : d.params) copy->params.push_back(clonePattern(*p));
  copy->body = cloneExpr(*d.body);
  copy->loc  = loc;
  // A redeclaration gets a new cell; code lowered against the old one keeps it.
  kernel(ctx).top.insert_or_assign(
      d.name, TopLevel{.cell     = ctx.arena().makeScalarCell(thunkSuspended),
                       .phase    = Phase::Declared,
                       .decl     = std::move(copy),
                       .failure  = std::nullopt,
                       .function = std::nullopt,
                       .linked   = {},
                       .constant = d.params.empty()});
  return {};
}

namespace {

Lowered<void> linkThunkTo(LowerContext &ctx, CellRef thunk, CellRef target) {
  zigzag::expectWritten(ctx.arena().link(
      thunk, ctx.state().kernelDims(ctx.core()).thunk, DimVector::POS, target));
  return {};
}

/// Lower a declaration in a context of its own (so no local of the referring
/// code is visible to it) and wire its global cell: a function becomes an
/// already-forced thunk over a box of its closure, a value an unforced thunk.
Lowered<void> materialize(LowerContext &ctx, TopLevel &entry) {
  LowerContext sub(ctx.compiler());
  const DeclCopy &decl = *entry.decl;
  const std::span<const std::vector<CellRef>> noCaptures;
  if (decl.params.empty()) {
    auto built = buildThunkClosure(sub, *decl.body);
    if (!built) return std::unexpected(built.error());
    if (!built->captures.empty())
      return internalError("a top-level value captured a local", decl.loc);
    const auto code = sub.vm().makeClosureValue(built->descriptor, noCaptures);
    if (!code) return internalError("closure: " + code.error().message);
    return linkThunkTo(sub, *entry.cell, *code);
  }
  auto built = buildLambdaClosure(sub, decl.params, 0, *decl.body, decl.loc);
  if (!built) return std::unexpected(built.error());
  if (!built->captures.empty())
    return internalError("a top-level function captured a local", decl.loc);
  const auto function =
      sub.vm().makeClosureValue(built->descriptor, noCaptures);
  if (!function) return internalError("closure: " + function.error().message);
  auto box = boxClosureDescriptor(sub);
  if (!box) return std::unexpected(box.error());
  const std::vector<std::vector<CellRef>> boxed{{*function}};
  const auto memo = sub.vm().makeClosureValue(*box, boxed);
  if (!memo) return internalError("closure: " + memo.error().message);
  sub.core().writeValue(*entry.cell, 0, std::nullopt, CellValue{thunkDone});
  entry.function = *function;
  return linkThunkTo(sub, *entry.cell, *memo);
}

} // namespace

namespace {

/// The declared name's operand as it stands: the closure root of a built
/// function, otherwise the global thunk cell, unforced.
std::optional<Lowered<Operand>> topLevelOperand(LowerContext &ctx,
                                                std::string_view name,
                                                const bool use = true) {
  auto &top        = kernel(ctx).top;
  const auto found = top.find(std::string(name));
  if (found == top.end()) return std::nullopt;
  auto &entry = found->second;
  if (entry.phase == Phase::Declared) {
    entry.phase     = Phase::Lowering;
    const auto fail = [&entry](EvalError error) {
      entry.phase   = Phase::Failed;
      entry.failure = std::move(error);
      entry.decl.reset();
    };
    try {
      if (auto built = materialize(ctx, entry); !built) {
        fail(built.error());
        return std::unexpected(*entry.failure);
      }
    } catch (const LoweringBudgetExceeded &budget) {
      fail(budget.error());
      throw;
    } catch (const std::exception &error) {
      // Leave no entry stuck in Lowering: a later use must see the failure,
      // not an operand for a cell that never got code.
      fail(budgetErrorOf(error).value_or(
          EvalError{.code   = CompileError::UnexpectedToken,
                    .detail = std::string("vlace: ") + error.what(),
                    .loc    = {}}));
      throw;
    }
    entry.phase = Phase::Ready;
    entry.decl.reset();
  }
  if (entry.linked) return entry.linked(ctx);
  switch (entry.phase) {
  case Phase::Failed:
    return std::unexpected(*entry.failure);
  case Phase::Ready:
    if (entry.function) return Operand(*entry.function, Evaluation::Whnf);
    [[fallthrough]];
  default:
    // A module's value is a thunk its first force writes, so a module build
    // reads the instance's own copy of it, never the published template.
    if (use && entry.constant && buildingModule(ctx)) {
      const CellRef value = *entry.cell;
      const auto ref      = ctx.core().makeReference(value);
      if (!ref)
        return Lowered<Operand>(internalError("a value has no reference"));
      const auto slot = ctx.newRegister();
      emit(ctx, OpcodeKind::LinkedValue, "#LINKED_VALUE own",
           {intConstant(ctx, zigzag::vortex::kLinkedValueInstance), *ref,
            ctx.emitConstant(CellValue{std::string{}}).cell},
           {slot.cell});
      return instanceThunk(ctx, slot, [value](LowerContext &) {
        return Lowered<Operand>(Operand(value, Evaluation::Unknown));
      });
    }
    return Operand(*entry.cell, Evaluation::Unknown);
  }
}

} // namespace

std::optional<Lowered<Operand>>
lookupTopLevel(LowerContext &ctx, std::string_view name, SourceLocation loc) {
  auto operand = topLevelOperand(ctx, name);
  if (!operand || !*operand) return operand;
  // The caller (lowerVar) hands this back as the value of the expression, so
  // it has to be in WHNF; lowerLazy asks for the unforced operand instead.
  return toWhnf(ctx, **operand, loc);
}

Lowered<Operand> instanceThunk(LowerContext &ctx, const Operand slot,
                               const LinkedUse &templateOf) {
  const auto delegate = delegateClosureDescriptor(ctx);
  if (!delegate) return std::unexpected(delegate.error());
  const auto thunkDim = ctx.state().kernelDims(ctx.core()).thunk;
  const auto init     = ctx.mintLabel("#vlace_instance_init");
  const auto ready    = ctx.mintLabel("#vlace_instance_ready");
  const auto code     = emitLinkRead(ctx, slot.cell, thunkDim);
  ctx.branchIfFalse(code, init);
  ctx.jumpTo(ready);
  ctx.placeLabel(init);
  // Blank: this instance has not read the value since its cell was made, or
  // backtracking undid the read. It becomes a suspended thunk whose code runs
  // the template's.
  auto value = templateOf(ctx);
  if (!value) return std::unexpected(value.error());
  const auto stream = ctx.newRegister();
  emit(ctx, OpcodeKind::StreamClear, "#vlace_instance_capture", {},
       {stream.cell});
  emit(ctx, OpcodeKind::StreamAppend, "#vlace_instance_capture_item",
       {value->cell}, {stream.cell});
  const auto closure = ctx.newRegister();
  emit(ctx, OpcodeKind::CreateClosure, "#vlace_instance_thunk",
       {*delegate, stream.cell}, {closure.cell});
  emitLinkWrite(ctx, slot.cell, thunkDim, closure.cell);
  emitStateWrite(ctx, slot.cell, intConstant(ctx, thunkSuspended));
  ctx.placeLabel(ready);
  return Operand(slot.cell, Evaluation::Unknown);
}

Lowered<CellRef> exportValueTemplate(LowerContext &ctx,
                                     const std::string_view name,
                                     const SourceLocation loc) {
  auto built = topLevelOperand(ctx, name, false);
  if (!built)
    return fail(CompileError::UnboundIdentifier,
                "no top-level declaration '" + std::string(name) + "'", loc);
  if (!*built) return std::unexpected(built->error());
  const auto &entry = kernel(ctx).top.at(std::string(name));
  if (entry.function)
    return fail(CompileError::NotExportable,
                "'" + std::string(name) + "' is a function", loc);
  if (!entry.cell)
    return fail(CompileError::NotExportable,
                "'" + std::string(name) + "' is a linked import", loc);
  return *entry.cell;
}

Lowered<CellRef> exportTopLevel(LowerContext &ctx, const std::string_view name,
                                const SourceLocation loc) {
  auto &top        = kernel(ctx).top;
  const auto found = top.find(std::string(name));
  if (found == top.end())
    return fail(CompileError::UnboundIdentifier,
                "no top-level declaration '" + std::string(name) + "'", loc);
  // A value's thunk is written by its first force, so a module that held it
  // would change under its readers; a function's is forced when it is built.
  const bool value = found->second.decl ? found->second.decl->params.empty()
                                        : !found->second.function;
  if (value)
    return fail(CompileError::NotExportable,
                "'" + std::string(name) +
                    "' is a lazy value, a live thunk, which a module cannot "
                    "export; export a function",
                loc);
  if (auto built = topLevelOperand(ctx, name, false); built && !*built)
    return std::unexpected(built->error());
  return *top.at(std::string(name)).cell;
}

Lowered<CellRef> exportFunctionValue(LowerContext &ctx,
                                     const std::string_view name,
                                     const SourceLocation loc) {
  auto function = topLevelOperand(ctx, name, false);
  if (!function)
    return fail(CompileError::UnboundIdentifier,
                "no top-level declaration '" + std::string(name) + "'", loc);
  if (!*function) return std::unexpected(function->error());
  const auto &entry = kernel(ctx).top.at(std::string(name));
  if (!entry.function)
    return fail(CompileError::NotExportable,
                "'" + std::string(name) + "' is not a function", loc);
  return *entry.function;
}

Lowered<Operand> toForeign(LowerContext &ctx, const Operand value,
                           SourceLocation) {
  const auto toTerm = toTermFrameDescriptor(ctx);
  if (!toTerm) return std::unexpected(toTerm.error());
  const auto whole =
      emitForce(ctx, OpcodeKind::ForceDeep, "#vlace_foreign_deep", value.cell);
  const auto term = ctx.newRegister();
  emit(ctx, OpcodeKind::InvokeFrame, "#vlace_foreign_term",
       {*toTerm, whole.cell}, {term.cell});
  return emitOriginal(ctx, term.cell);
}

Lowered<Operand> toForeignLazily(LowerContext &ctx, const Operand value) {
  const auto layer = lazyTermFrame(ctx);
  if (!layer) return std::unexpected(layer.error());
  if (value.state != Evaluation::Whnf)
    return emitLazilyMade(ctx, layer->closure, value.cell);
  const auto term = ctx.newRegister();
  emit(ctx, OpcodeKind::InvokeFrame, "#vlace_foreign_term",
       {layer->frame, value.cell}, {term.cell});
  return Operand(term.cell, Evaluation::Whnf);
}

Lowered<Operand> fromForeign(LowerContext &ctx, const Operand value,
                             SourceLocation) {
  const auto fromTerm = fromTermFrameDescriptor(ctx);
  if (!fromTerm) return std::unexpected(fromTerm.error());
  const auto out = ctx.newRegister();
  emit(ctx, OpcodeKind::InvokeFrame, "#vlace_foreign_value",
       {*fromTerm, value.cell}, {out.cell});
  // A lazy value another language passed is one here too.
  return Operand(out.cell, Evaluation::Unknown);
}

Lowered<Operand> listOfStream(LowerContext &ctx, const Operand stream,
                              const SourceLocation loc,
                              const SignatureType *element) {
  auto nil = makeTerm(ctx, "Nil", {}, loc);
  if (!nil) return nil;
  const auto acc = ctx.newRegister();
  emitCopyReference(ctx, *nil, acc);
  const auto iterator = ctx.newRegister();
  emit(ctx, OpcodeKind::StreamReverseBegin, "#vlace_foreign_result",
       {stream.cell}, {iterator.cell});
  const CellRef loop = ctx.mintLabel("#vlace_foreign_result_loop");
  const CellRef done = ctx.mintLabel("#vlace_foreign_result_done");
  ctx.placeLabel(loop);
  const auto item    = ctx.newRegister();
  const auto present = ctx.newRegister();
  emit(ctx, OpcodeKind::IteratorNext, "#vlace_foreign_result_item",
       {iterator.cell}, {item.cell, present.cell});
  ctx.branchIfFalse(present, done);
  const Operand given(item.cell, Evaluation::Whnf);
  auto value =
      element != nullptr && element->kind == SignatureType::Kind::Function
          ? receiveFunction(ctx, given, *element, loc)
          : fromForeign(ctx, given, loc);
  if (!value) return value;
  const std::array fields{*value, Operand(acc.cell, Evaluation::Whnf)};
  auto cons = makeTerm(ctx, "Cons", fields, loc);
  if (!cons) return cons;
  emitCopyReference(ctx, *cons, acc);
  ctx.jumpTo(loop);
  ctx.placeLabel(done);
  return Operand(acc.cell, Evaluation::Whnf);
}

Lowered<Operand> openArgument(LowerContext &ctx) {
  const auto open = ctx.newRegister();
  emit(ctx, OpcodeKind::MakeVar, "#vlace_open_argument", {}, {open.cell});
  return Operand(open.cell, Evaluation::Whnf);
}

namespace {

/// The values @p port brings a parameter of a list type, as a stream to call
/// the function for: the port itself when its first item is a list, else one
/// list of every item it holds. Only the parameter's type tells a list from
/// several values, so a VPL vector or a VQL sequence of three numbers is one
/// list of three, and one of no value is the empty list. One lazy value is
/// asked which it is only when the list is read.
Lowered<Operand> listArgument(LowerContext &ctx, const CellRef port) {
  const auto lazily = lazyListFrame(ctx);
  if (!lazily) return std::unexpected(lazily.error());
  const auto values   = ctx.newRegister();
  const auto iterator = ctx.newRegister();
  const auto first    = ctx.newRegister();
  const auto present  = ctx.newRegister();
  const auto text     = [&](const std::string_view value) {
    return ctx.emitConstant(CellValue{std::string{value}}).cell;
  };
  const auto test = [&](const OpcodeKind kind, const CellRef left,
                        const CellRef right) {
    const auto out = ctx.newRegister();
    emit(ctx, kind, "#vlace_list_argument_test", {left, right}, {out.cell});
    return out;
  };
  const CellRef pack    = ctx.mintLabel("#vlace_list_argument_pack");
  const CellRef known   = ctx.mintLabel("#vlace_list_argument_known");
  const CellRef lazy    = ctx.mintLabel("#vlace_list_argument_lazy");
  const auto list       = ctx.newRegister();
  const CellRef notCons = ctx.mintLabel("#vlace_list_argument_not_cons");
  const CellRef whole   = ctx.mintLabel("#vlace_list_argument_whole");
  const CellRef loop    = ctx.mintLabel("#vlace_list_argument_loop");
  const CellRef packed  = ctx.mintLabel("#vlace_list_argument_packed");
  const CellRef done    = ctx.mintLabel("#vlace_list_argument_done");

  emit(ctx, OpcodeKind::StreamBegin, "#vlace_list_argument", {port},
       {iterator.cell});
  emit(ctx, OpcodeKind::IteratorNext, "#vlace_list_argument_first",
       {iterator.cell}, {first.cell, present.cell});
  ctx.branchIfFalse(present, pack);
  const auto value = ctx.newRegister();
  emit(ctx, OpcodeKind::Deref, "#vlace_list_argument_value", {first.cell},
       {value.cell});
  ctx.branchIfFalse(emitIsUnevaluated(ctx, value.cell), known);
  const auto second  = ctx.newRegister();
  const auto another = ctx.newRegister();
  emit(ctx, OpcodeKind::IteratorNext, "#vlace_list_argument_second",
       {iterator.cell}, {second.cell, another.cell});
  ctx.branchIfFalse(another, lazy);
  ctx.jumpTo(pack);
  ctx.placeLabel(lazy);
  emitCopyReference(ctx, emitLazilyMade(ctx, lazily->closure, value.cell),
                    list);
  ctx.jumpTo(packed);
  ctx.placeLabel(known);
  const auto fields = emitLinkRead(ctx, value.cell, ctx.core().dims().grab);
  ctx.branchIfFalse(test(OpcodeKind::Eq, value.cell, text(termConsName)),
                    notCons);
  // Whether there is a field, not whether what it holds is true.
  ctx.branchIfFalse(test(OpcodeKind::SameCell, fields.cell, fields.cell), pack);
  ctx.jumpTo(whole);
  ctx.placeLabel(notCons);
  ctx.branchIfFalse(emitIsStructuralNil(ctx, value.cell), pack);
  ctx.placeLabel(whole);
  emit(ctx, OpcodeKind::StreamBegin, "#vlace_list_argument_lists", {port},
       {values.cell});
  ctx.jumpTo(done);

  // Walked from the end, each item consed onto the list built so far, in the
  // form every other language writes a list.
  ctx.placeLabel(pack);
  emit(ctx, OpcodeKind::MakeTerm, "#vlace_list_argument_nil",
       {text(termNilName)}, {list.cell});
  const auto items = ctx.newRegister();
  emit(ctx, OpcodeKind::StreamReverseBegin, "#vlace_list_argument_items",
       {port}, {items.cell});
  ctx.placeLabel(loop);
  const auto item = ctx.newRegister();
  const auto more = ctx.newRegister();
  emit(ctx, OpcodeKind::IteratorNext, "#vlace_list_argument_item", {items.cell},
       {item.cell, more.cell});
  ctx.branchIfFalse(more, packed);
  const auto cons = ctx.newRegister();
  emit(ctx, OpcodeKind::MakeTerm, "#vlace_list_argument_cons",
       {text(termConsName), item.cell, list.cell}, {cons.cell});
  emitCopyReference(ctx, cons, list);
  ctx.jumpTo(loop);
  ctx.placeLabel(packed);
  const auto one = ctx.newRegister();
  emit(ctx, OpcodeKind::StreamClear, "#vlace_list_argument_one", {},
       {one.cell});
  emit(ctx, OpcodeKind::StreamAppend, "#vlace_list_argument_list", {list.cell},
       {one.cell});
  emit(ctx, OpcodeKind::StreamBegin, "#vlace_list_argument_walk", {one.cell},
       {values.cell});
  ctx.placeLabel(done);
  return values;
}

/// Whether one of the first @p count streams of @p ports holds more than one
/// value, so there may be another combination of them.
Operand severalValues(LowerContext &ctx, const std::span<const FramePort> ports,
                      const std::size_t count) {
  auto several = ctx.emitConstant(CellValue{false});
  for (const FramePort &port : ports.first(count)) {
    const auto walk    = ctx.newRegister();
    const auto item    = ctx.newRegister();
    const auto present = ctx.newRegister();
    emit(ctx, OpcodeKind::StreamBegin, "#vlace_callable_several", {port.slot},
         {walk.cell});
    for (int turn = 0; turn < 2; ++turn)
      emit(ctx, OpcodeKind::IteratorNext, "#vlace_callable_several_next",
           {walk.cell}, {item.cell, present.cell});
    several = emitTest(ctx, OpcodeKind::Or, several.cell, present.cell);
  }
  return several;
}

} // namespace

namespace {

/// The shared `perform` frame: runIO (lower_io.cpp) for a caller that is not a
/// VLACE run. Argument: any value. Result: what performing it answers when it
/// is an IO action, and the value itself otherwise. Text goes to the host's
/// output service and a line comes from its input service (HostRequest), so an
/// action works wherever its host offers them. What follows an action waits on
/// a chain of cells, not on a frame, so a loop of actions is as long as it
/// likes. Running out of input, or an action no request stands for (a lens, a
/// promote), is a run-time failure that says so.
Lowered<CellRef> performFrameDescriptor(LowerContext &ctx) {
  auto &k = kernel(ctx);
  if (k.performFrame) return *k.performFrame;
  const auto reserved = ctx.vm().reserveFrameDescriptor();
  if (!reserved)
    return internalError("frame descriptor: " + reserved.error().message);
  const auto grab = ctx.core().dims().grab;
  const auto step = ctx.core().dims().step;

  BlockSwap swap(ctx);
  const auto subject  = ctx.newRegister();
  const auto action   = ctx.newRegister();
  const auto result   = ctx.newRegister();
  const auto waiting  = ctx.newRegister(); // the last thing to follow
  const auto constant = [&](const CellValue &value) {
    return ctx.emitConstant(value).cell;
  };
  const auto text = [&](const std::string_view value) {
    return constant(CellValue{std::string{value}});
  };
  const auto test = [&](const OpcodeKind kind, const CellRef left,
                        const CellRef right) {
    const auto out = ctx.newRegister();
    emit(ctx, kind, "#vlace_perform_test", {left, right}, {out.cell});
    return out;
  };
  // The field @p index of the action, whose first field is after its header.
  const auto fieldOf = [&](const Operand node, const std::size_t index) {
    auto slot = emitLinkRead(ctx, node.cell, grab);
    for (std::size_t at = 0; at <= index; ++at)
      slot = emitLinkRead(ctx, slot.cell, step);
    return slot;
  };
  const auto ask = [&](const std::string_view service,
                       const std::initializer_list<CellRef> arguments,
                       const std::optional<CellRef> answer) {
    const auto op = ctx.emitOp(OpcodeKind::HostRequest, "#vlace_perform_ask");
    ctx.emitInput(op, text(service));
    for (const CellRef argument : arguments) ctx.emitInput(op, argument);
    if (answer) ctx.emitOutput(op, *answer);
  };
  // A cell of its own over what @p from names, reached posward on d.grab.
  const auto refer = [&](const Operand holder, const Operand from) {
    const auto reference = ctx.newRegister();
    emit(ctx, OpcodeKind::MakeReference, "#vlace_perform_keep", {from.cell},
         {reference.cell});
    emitLinkWrite(ctx, holder.cell, grab, reference.cell);
  };

  const auto top      = ctx.mintLabel("#vlace_perform_top");
  const auto answered = ctx.mintLabel("#vlace_perform_answered");
  const auto applies  = ctx.mintLabel("#vlace_perform_applies");
  const auto ret      = ctx.mintLabel("#vlace_perform_return");

  emitCopyReference(ctx, subject, action);
  emit(ctx, OpcodeKind::ClearCellRefs, "#vlace_perform_none", {},
       {waiting.cell});
  ctx.placeLabel(top);
  auto node = toWhnf(ctx, Operand(action.cell, Evaluation::Unknown), {});
  if (!node) return std::unexpected(node.error());
  // Runs @p body when the action is a @p tag, and goes on after it otherwise.
  const auto on = [&](const std::string_view tag, const auto &body) {
    const auto other = ctx.mintLabel("#vlace_perform_other");
    ctx.branchIfFalse(test(OpcodeKind::Eq, node->cell, text(tag)), other);
    body();
    ctx.placeLabel(other);
  };
  const auto thenRun = [&](const bool withAnswer) {
    const auto entry = ctx.newRegister();
    emit(ctx, OpcodeKind::BoxScalar, "#vlace_perform_wait",
         {constant(CellValue{withAnswer})}, {entry.cell});
    refer(entry, fieldOf(*node, 1));
    const auto bottom = ctx.mintLabel("#vlace_perform_bottom");
    ctx.branchIfFalse(test(OpcodeKind::SameCell, waiting.cell, waiting.cell),
                      bottom);
    emitLinkWrite(ctx, entry.cell, step, waiting.cell);
    ctx.placeLabel(bottom);
    emitCopyReference(ctx, entry, waiting);
    emitCopyReference(ctx, fieldOf(*node, 0), action);
    ctx.jumpTo(top);
  };
  std::optional<EvalError> refused;
  const auto unit = [&] {
    auto made = makeTerm(ctx, "Unit", {}, {});
    if (!made) {
      refused = made.error();
      return;
    }
    emitCopyReference(ctx, *made, result);
    ctx.jumpTo(answered);
  };
  const auto print = [&](const bool line) {
    auto shown = toWhnf(ctx, fieldOf(*node, 0), {});
    if (!shown) {
      refused = shown.error();
      return;
    }
    if (line)
      ask(zigzag::vortex::kOutputService, {shown->cell, text("\n")}, {});
    else
      ask(zigzag::vortex::kOutputService, {shown->cell}, {});
    unit();
  };
  on("IO.Then", [&] { thenRun(false); });
  on("IO.Bind", [&] { thenRun(true); });
  on("IO.Pure", [&] {
    emitCopyReference(ctx, fieldOf(*node, 0), result);
    ctx.jumpTo(answered);
  });
  on("IO.PutStr", [&] { print(false); });
  on("IO.PutStrLn", [&] { print(true); });
  on("IO.GetLine", [&] {
    ask(zigzag::vortex::kInputService, {}, result.cell);
    const auto ended = ctx.mintLabel("#vlace_perform_input_ended");
    ctx.branchIfFalse(test(OpcodeKind::SameCell, result.cell, result.cell),
                      ended);
    ctx.jumpTo(answered);
    ctx.placeLabel(ended);
    ctx.emitRuntimeFailure(CompileError::UnexpectedToken, {},
                           "getLine: end of input");
  });
  on("IO.IsEOF", [&] {
    ask(zigzag::vortex::kInputEndService, {}, result.cell);
    ctx.jumpTo(answered);
  });
  for (const auto tag : effectLeafNames())
    on(tag, [&] {
      ctx.emitRuntimeFailure(
          CompileError::NotExportable, {},
          "the action '" + std::string{tag} +
              "' runs only in a VLACE program, not in a call from another "
              "language");
    });
  // No action: the value itself.
  emitCopyReference(ctx, *node, result);

  // What waited goes on with the answer.
  ctx.placeLabel(answered);
  ctx.branchIfFalse(test(OpcodeKind::SameCell, waiting.cell, waiting.cell),
                    ret);
  const auto entry = ctx.newRegister();
  emitCopyReference(ctx, waiting, entry);
  emitCopyReference(ctx, emitLinkRead(ctx, entry.cell, step), waiting);
  const auto follows = ctx.newRegister();
  emit(ctx, OpcodeKind::CellOfReference, "#vlace_perform_follows",
       {emitLinkRead(ctx, entry.cell, grab).cell}, {follows.cell});
  ctx.branchIfFalse(entry, applies);
  auto next = applyOperand(ctx, Operand(follows.cell, Evaluation::Unknown),
                           Operand(result.cell, Evaluation::Unknown), {});
  if (!next) return std::unexpected(next.error());
  emitCopyReference(ctx, *next, action);
  ctx.jumpTo(top);
  ctx.placeLabel(applies);
  emitCopyReference(ctx, follows, action);
  ctx.jumpTo(top);

  ctx.placeLabel(ret);
  emit(ctx, OpcodeKind::ReturnFrame, "#vlace_return", {*reserved});
  if (refused) return std::unexpected(*refused);
  const Block body = swap.take();
  if (auto done = finalizeFrame(ctx, *reserved, body,
                                {FramePort{subject.cell, FramePortKind::Cell}},
                                FramePort{result.cell, FramePortKind::Cell});
      !done)
    return std::unexpected(done.error());
  k.performFrame = *reserved;
  return *reserved;
}

/// A stream of the one cell @p cell.
Operand singleStream(LowerContext &ctx, const CellRef cell) {
  const auto stream = ctx.newRegister();
  emit(ctx, OpcodeKind::StreamClear, "#vlace_single", {}, {stream.cell});
  emit(ctx, OpcodeKind::StreamAppend, "#vlace_single_item", {cell},
       {stream.cell});
  return stream;
}

/// fromForeign of a value of @p type, which a function takes a form of its own
/// for.
Lowered<Operand> receive(LowerContext &ctx, const Operand value,
                         const SignatureType &type, const SourceLocation loc) {
  return type.kind == SignatureType::Kind::Function
             ? receiveFunction(ctx, value, type, loc)
             : fromForeign(ctx, value, loc);
}

Lowered<CellRef> passedCallable(LowerContext &ctx, const SignatureType &type,
                                SourceLocation loc);
Operand passedClosure(LowerContext &ctx, CellRef callable, CellRef function);

/// What buildCallable makes callable, and how a call of it goes.
struct CallableSpec {
  std::string name;
  std::span<const SignatureType> parameters;
  /// Emits the function, inside the callable's frame; without one it is the
  /// value the closure captures.
  std::function<Lowered<Operand>(LowerContext &)> function;
  /// An IO action the function answers is performed in the call.
  bool performs{false};
  /// A list is one answer, not its elements.
  bool wholeList{false};
  /// The checker typed the answer as a scalar (Int, Float or Bool), so it is
  /// never a list and goes as the plain cell it is: the walk over a list's
  /// elements, and the term conversion of a non-scalar, are left out.
  bool scalarAnswer{false};
  /// The type of a function it answers, or of each of several, which goes to
  /// the caller as passFunction() makes one; null where it answers no function.
  const SignatureType *answersFunction{nullptr};
};

/// The closure descriptor of @p spec: see exportCallable.
Lowered<CellRef> buildCallable(LowerContext &ctx, const CallableSpec &spec,
                               const SourceLocation loc) {
  const DepthGuard depth;
  const auto &name    = spec.name;
  const auto &shapes  = spec.parameters;
  const bool performs = spec.performs;
  const bool captures = !spec.function;
  const auto reserved = ctx.vm().reserveFrameDescriptor();
  if (!reserved)
    return internalError("frame descriptor: " + reserved.error().message, loc);

  FrameScope frame(ctx);
  std::vector<FramePort> ports;
  std::vector<ClosureFrameInput> inputs;
  Lowered<Operand> function = ctx.newRegister();
  if (captures) {
    const auto held     = ctx.newRegister();
    const auto iterator = ctx.newRegister();
    ports.emplace_back(held.cell, FramePortKind::Stream);
    inputs.push_back({.source = ClosureInputSource::Capture, .index = 0});
    emit(ctx, OpcodeKind::StreamBegin, "#vlace_callable_captured", {held.cell},
         {iterator.cell});
    emit(ctx, OpcodeKind::IteratorNext, "#vlace_callable_function",
         {iterator.cell}, {function->cell, ctx.newRegister().cell});
  } else {
    function = spec.function(ctx);
    if (!function) return std::unexpected(function.error());
  }
  for (std::size_t index = 0; index < shapes.size(); ++index) {
    ports.emplace_back(ctx.newRegister().cell, FramePortKind::Stream);
    inputs.push_back({.source = ClosureInputSource::Applied, .index = index});
  }
  const auto out = ctx.newRegister();
  emit(ctx, OpcodeKind::StreamClear, "#vlace_callable_answer", {}, {out.cell});
  const CellRef finished = ctx.mintLabel("#vlace_callable_finished");

  // An argument may bring several values, or none: the function is called for
  // each combination, the last argument's varying fastest, as a call into
  // image code is (module ABI, extensions §9.3). One loop per argument, each
  // inside the one before; a loop that runs out goes on with the next value
  // of the argument before it.
  CellRef next                = finished;
  Operand callee              = *function;
  const std::size_t firstPort = captures ? 1 : 0;
  for (std::size_t index = 0; index < shapes.size(); ++index) {
    auto values        = ctx.newRegister();
    const CellRef port = ports[firstPort + index].slot;
    if (shapes[index].kind == SignatureType::Kind::List) {
      const auto lists = listArgument(ctx, port);
      if (!lists) return std::unexpected(lists.error());
      values = *lists;
    } else {
      emit(ctx, OpcodeKind::StreamBegin, "#vlace_callable_values", {port},
           {values.cell});
    }
    const CellRef each = ctx.mintLabel("#vlace_callable_each");
    ctx.placeLabel(each);
    const auto item    = ctx.newRegister();
    const auto present = ctx.newRegister();
    emit(ctx, OpcodeKind::IteratorNext, "#vlace_callable_value", {values.cell},
         {item.cell, present.cell});
    ctx.branchIfFalse(present, next);
    next = each;
    const auto actual =
        receive(ctx, Operand(item.cell, Evaluation::Whnf), shapes[index], loc);
    if (!actual) return std::unexpected(actual.error());
    auto applied = applyOperand(ctx, callee, *actual, loc);
    if (!applied) return std::unexpected(applied.error());
    callee = *applied;
  }
  const auto mode = ctx.newRegister();
  ports.emplace_back(mode.cell, FramePortKind::Cell);
  inputs.push_back({.source = ClosureInputSource::AnswerMode, .index = 0});
  if (performs) {
    const auto perform = performFrameDescriptor(ctx);
    if (!perform) return std::unexpected(perform.error());
    const auto answered = ctx.newRegister();
    emit(ctx, OpcodeKind::InvokeFrame, "#vlace_callable_perform",
         {*perform, callee.cell}, {answered.cell});
    callee = Operand(answered.cell, Evaluation::Unknown);
  }
  auto result = toWhnf(ctx, callee, loc);
  if (!result) return std::unexpected(result.error());
  std::optional<CellRef> passed;
  if (spec.answersFunction != nullptr) {
    const auto made = passedCallable(ctx, *spec.answersFunction, loc);
    if (!made) return std::unexpected(made.error());
    passed = *made;
  }

  // The answer, as the call's mode operand asks for it (ext.lazy). A caller
  // that says nothing of it gets a value evaluated fully first, up to the
  // setting vortex.lazy.max_deep_nodes, as a list's elements in order or as
  // the one item. A caller that can hold lazy values gets the value as it is
  // (callAnswerLazy), or a list's elements one at a time (callAnswerEach).
  const auto grab = ctx.core().dims().grab;
  const auto step = ctx.core().dims().step;
  std::optional<CellRef> toTerm;
  if (!spec.scalarAnswer) {
    const auto made = toTermFrameDescriptor(ctx);
    if (!made) return std::unexpected(made.error());
    toTerm = *made;
  }
  const auto equals = [&](const CellRef cell, const CellValue &value) {
    const auto test = ctx.newRegister();
    emit(ctx, OpcodeKind::Eq, "#vlace_callable_test",
         {cell, ctx.emitConstant(value).cell}, {test.cell});
    return test;
  };
  const auto current = ctx.newRegister();
  const auto clear   = [&] {
    emit(ctx, OpcodeKind::StreamClear, "#vlace_callable_answer", {},
           {out.cell});
  };
  const auto append = [&](const CellRef cell) {
    emit(ctx, OpcodeKind::StreamAppend, "#vlace_callable_item", {cell},
         {out.cell});
  };
  // One turn over a list: @p item sees each Cons's head and tail slots, and
  // says where the walk goes on; @p nil and @p other are the two ends.
  const auto walk = [&](const auto &item, const auto &nil,
                        const auto &other) -> std::expected<void, EvalError> {
    if (spec.scalarAnswer) {
      other();
      return {};
    }
    const CellRef top    = ctx.mintLabel("#vlace_callable_list");
    const CellRef notRow = ctx.mintLabel("#vlace_callable_nil");
    const CellRef one    = ctx.mintLabel("#vlace_callable_one");
    if (spec.wholeList) ctx.jumpTo(one);
    ctx.placeLabel(top);
    ctx.branchIfFalse(equals(current.cell, CellValue{std::string{"Cons"}}),
                      notRow);
    const auto consHeader = emitLinkRead(ctx, current.cell, grab);
    ctx.branchIfFalse(equals(consHeader.cell, CellValue{std::int64_t{3}}),
                      notRow);
    const auto headSlot = emitLinkRead(ctx, consHeader.cell, step);
    const auto tailSlot = emitLinkRead(ctx, headSlot.cell, step);
    auto head = toWhnf(ctx, Operand(headSlot.cell, Evaluation::Unknown), loc);
    if (!head) return std::unexpected(head.error());
    item(head->cell);
    auto tail = toWhnf(ctx, Operand(tailSlot.cell, Evaluation::Unknown), loc);
    if (!tail) return std::unexpected(tail.error());
    emitCopyReference(ctx, *tail, current);
    ctx.jumpTo(top);
    ctx.placeLabel(notRow);
    ctx.branchIfFalse(equals(current.cell, CellValue{std::string{"Nil"}}), one);
    const auto nilHeader = emitLinkRead(ctx, current.cell, grab);
    ctx.branchIfFalse(equals(nilHeader.cell, CellValue{std::int64_t{1}}), one);
    nil();
    ctx.placeLabel(one);
    other();
    return {};
  };
  const CellRef full   = ctx.mintLabel("#vlace_callable_full");
  const CellRef each   = ctx.mintLabel("#vlace_callable_one_by_one");
  const CellRef answer = ctx.mintLabel("#vlace_callable_answer_one");
  const auto oneByOne  = [&] {
    return equals(mode.cell, CellValue{zigzag::vortex::callAnswerLazy |
                                       zigzag::vortex::callAnswerEach});
  };

  // What a caller that holds lazy values gets of @p cell: the shape every
  // front end shares, made as far as it is read.
  const auto term = lazyTermFrame(ctx);
  if (!term) return std::unexpected(term.error());
  const auto lazily = [&](const CellRef cell) {
    if (spec.answersFunction != nullptr)
      return passedClosure(ctx, *passed, cell).cell;
    const auto made = ctx.newRegister();
    emit(ctx, OpcodeKind::InvokeFrame, "#vlace_callable_term",
         {term->frame, cell}, {made.cell});
    return made.cell;
  };

  emitCopyReference(ctx, *result, current);
  ctx.branchIfFalse(
      equals(mode.cell, CellValue{zigzag::vortex::callAnswerLazy}), each);
  append(lazily(current.cell));
  ctx.jumpTo(next);

  // Each element is an answer of its own: the choice point under it takes the
  // rest of the list, and then the next combination of the arguments' values,
  // when the caller backtracks for the next.
  ctx.placeLabel(each);
  ctx.branchIfFalse(oneByOne(), full);
  if (auto done = walk(
          [&](const CellRef head) {
            const CellRef rest = ctx.mintLabel("#vlace_callable_rest");
            emit(ctx, OpcodeKind::Choice, "#vlace_callable_choice", {rest}, {});
            clear();
            append(lazily(head));
            ctx.jumpTo(answer);
            ctx.placeLabel(rest);
          },
          [&] { ctx.jumpTo(next); },
          [&] {
            // No choice point where there is one combination.
            const CellRef only = ctx.mintLabel("#vlace_callable_only");
            ctx.branchIfFalse(severalValues(ctx,
                                            std::span(ports).subspan(firstPort),
                                            shapes.size()),
                              only);
            emit(ctx, OpcodeKind::Choice, "#vlace_callable_choice", {next}, {});
            ctx.placeLabel(only);
            clear();
            append(lazily(current.cell));
            ctx.jumpTo(answer);
          });
      !done)
    return std::unexpected(done.error());

  ctx.placeLabel(full);
  if (spec.answersFunction == nullptr)
    emitCopyReference(ctx,
                      emitForce(ctx, OpcodeKind::ForceDeep,
                                "#vlace_callable_deep", current.cell),
                      current);
  // A scalar goes as the cell it is, which spares a list of them a frame call
  // for each; anything else as another frontend's term.
  const auto give = [&](const CellRef cell) {
    if (spec.answersFunction != nullptr)
      return append(passedClosure(ctx, *passed, cell).cell);
    if (spec.scalarAnswer) return append(emitOriginal(ctx, cell).cell);
    const CellRef plain = ctx.mintLabel("#vlace_callable_plain");
    const CellRef given = ctx.mintLabel("#vlace_callable_given");
    ctx.branchIfFalse(emitLinkRead(ctx, cell, grab), plain);
    const auto made = ctx.newRegister();
    emit(ctx, OpcodeKind::InvokeFrame, "#vlace_callable_term", {*toTerm, cell},
         {made.cell});
    append(made.cell);
    ctx.jumpTo(given);
    ctx.placeLabel(plain);
    // A copy goes as the cell it was made from (origin.hpp).
    append(emitOriginal(ctx, cell).cell);
    ctx.placeLabel(given);
  };
  if (auto done = walk([&](const CellRef head) { give(head); },
                       [&] { ctx.jumpTo(next); }, [&] { give(current.cell); });
      !done)
    return std::unexpected(done.error());
  ctx.jumpTo(next);
  // Every combination is done: a caller that took the answers one at a time
  // has had them all.
  ctx.placeLabel(finished);
  ctx.branchIfFalse(oneByOne(), answer);
  emit(ctx, OpcodeKind::Fail, "#vlace_callable_none", {}, {});
  ctx.placeLabel(answer);
  emit(ctx, OpcodeKind::ReturnFrame, "#vlace_callable_return", {*reserved});

  if (!frame.captures().empty())
    return internalError(
        "the callable form of '" + name + "' would capture a variable", loc);
  const Block body = frame.take();
  if (auto done = finalizeFrame(ctx, *reserved, body, std::move(ports),
                                FramePort{out.cell, FramePortKind::Stream});
      !done)
    return std::unexpected(done.error());
  const auto made = ctx.vm().makeClosureDescriptor(
      ClosureDescriptorSpec{.frameDescriptor    = *reserved,
                            .captureStreamCount = captures ? 1U : 0U,
                            .minFormalCount     = shapes.size(),
                            .maxFormalCount     = shapes.size(),
                            .frameInputs        = std::move(inputs)});
  if (!made)
    return internalError("closure descriptor: " + made.error().message, loc);
  return *made;
}

} // namespace

Lowered<CellRef> exportCallable(LowerContext &ctx, const std::string_view name,
                                const std::span<const SignatureType> parameters,
                                const bool performs, const SourceLocation loc,
                                const bool scalarAnswer) {
  const auto function = topLevelOperand(ctx, name);
  if (!function)
    return fail(CompileError::UnboundIdentifier,
                "no top-level declaration '" + std::string(name) + "'", loc);
  if (!*function) return std::unexpected(function->error());
  return buildCallable(
      ctx,
      {.name       = std::string(name),
       .parameters = parameters,
       .function   = [&](LowerContext &inner) -> Lowered<Operand> {
         // A constant is read where it is asked for, from the running
         // instance.
         return parameters.empty() ? *topLevelOperand(inner, name) : *function;
       },
       .performs     = performs,
       .wholeList    = false,
       .scalarAnswer = scalarAnswer},
      loc);
}

Lowered<Operand> receiveFunction(LowerContext &ctx, const Operand function,
                                 const SignatureType &type,
                                 const SourceLocation loc) {
  // Its first argument is the function received, applied at once.
  const std::size_t arity = type.parts.size() - 1;
  const auto apply        = buildNativeClosure(
      ctx, arity + 1,
      [type, arity, loc](LowerContext &c, const std::span<const Operand> args)
          -> Lowered<Operand> {
        std::vector<CellRef> actuals;
        for (std::size_t i = 0; i < arity; ++i) {
          auto value = type.parts[i].kind == SignatureType::Kind::Function
                                  ? passFunction(c, args[i + 1], type.parts[i], loc)
                                  : toForeign(c, args[i + 1], loc);
          if (!value) return value;
          actuals.push_back(singleStream(c, value->cell).cell);
        }
        const auto context = c.newRegister();
        emit(c, OpcodeKind::StreamClear, "#vlace_received_no_context", {},
                    {context.cell});
        const auto answer   = c.newRegister();
        const auto function = emitForce(
            c, OpcodeKind::Force, "#vlace_received_function", args[0].cell);
        const CellRef call =
            c.emitOp(OpcodeKind::ApplyClosure, "#vlace_received_function_call");
        c.emitInput(call, function.cell);
        c.emitInput(call, intConstant(c, static_cast<std::int64_t>(
                                             ClosureCallMode::Explicit)));
        c.emitInput(call, context.cell);
        c.emitInput(call, intConstant(c, static_cast<std::int64_t>(arity)));
        for (const CellRef actual : actuals) {
          c.emitInput(call, c.emitConstant(CellValue{std::string{}}).cell);
          c.emitInput(call, actual);
        }
        c.emitOutput(call, answer.cell);
        // One reading for a function that answers a cell and one that answers
        // a stream.
        const auto answers = singleStream(c, answer.cell);
        if (type.count != zigzag::vortex::abi::AnswerCount::One)
          return listOfStream(c, answers, loc, &type.parts.back());
        auto values = c.newRegister();
        if (type.parts.back().kind == SignatureType::Kind::List) {
          const auto lists = listArgument(c, answers.cell);
          if (!lists) return lists;
          values = *lists;
        } else {
          emit(c, OpcodeKind::StreamBegin, "#vlace_received_answers",
                      {answers.cell}, {values.cell});
        }
        const auto item    = c.newRegister();
        const auto present = c.newRegister();
        emit(c, OpcodeKind::IteratorNext, "#vlace_received_answer",
                    {values.cell}, {item.cell, present.cell});
        const CellRef none = c.mintLabel("#vlace_received_nothing");
        const CellRef done = c.mintLabel("#vlace_received");
        c.branchIfFalse(present, none);
        c.jumpTo(done);
        c.placeLabel(none);
        c.emitRuntimeFailure(CompileError::NotExportable, loc,
                                    "a function from another language answered "
                                           "nothing; its type says it answers");
        c.placeLabel(done);
        return receive(c, Operand(item.cell, Evaluation::Whnf),
                              type.parts.back(), loc);
      },
      loc);
  if (!apply) return apply;
  return applyOperand(ctx, *apply, function, loc);
}

namespace {

/// The code that every function passed as one of @p type runs: the function
/// itself is what its closure captures.
Lowered<CellRef> passedCallable(LowerContext &ctx, const SignatureType &type,
                                const SourceLocation loc) {
  using Kind         = SignatureType::Kind;
  const auto &answer = type.parts.back();
  const bool one     = type.count == zigzag::vortex::abi::AnswerCount::One;
  return buildCallable(
      ctx,
      {.name       = "a function passed to another language",
       .parameters = std::span{type.parts}.first(type.parts.size() - 1),
       .function   = {},
       .performs   = false,
       .wholeList =
           one && (answer.kind == Kind::List || answer.kind == Kind::Function),
       .answersFunction = answer.kind == Kind::Function ? &answer : nullptr},
      loc);
}

/// @p function as a value for another language, which @p callable runs.
Operand passedClosure(LowerContext &ctx, const CellRef callable,
                      const CellRef function) {
  const auto captured = singleStream(ctx, function);
  const auto closure  = ctx.newRegister();
  emit(ctx, OpcodeKind::CreateClosure, "#vlace_passed_function",
       {callable, captured.cell}, {closure.cell});
  return Operand(closure.cell, Evaluation::Whnf);
}

} // namespace

Lowered<Operand> passFunction(LowerContext &ctx, const Operand function,
                              const SignatureType &type,
                              const SourceLocation loc) {
  const auto made = passedCallable(ctx, type, loc);
  if (!made) return std::unexpected(made.error());
  return passedClosure(ctx, *made, function.cell);
}

void bindTopLevel(LowerContext &ctx, std::string name, const CellRef thunk) {
  kernel(ctx).top.insert_or_assign(std::move(name),
                                   TopLevel{.cell     = thunk,
                                            .phase    = Phase::Ready,
                                            .decl     = nullptr,
                                            .failure  = std::nullopt,
                                            .function = std::nullopt,
                                            .linked   = {},
                                            .constant = false});
}

void bindLinkedTopLevel(LowerContext &ctx, std::string name, LinkedUse use) {
  kernel(ctx).top.insert_or_assign(std::move(name),
                                   TopLevel{.cell     = std::nullopt,
                                            .phase    = Phase::Ready,
                                            .decl     = nullptr,
                                            .failure  = std::nullopt,
                                            .function = std::nullopt,
                                            .linked   = std::move(use),
                                            .constant = false});
}

Lowered<Operand> captureOperand(LowerContext &ctx, const ScopeHit &hit,
                                SourceLocation loc) {
  auto &frames = kernel(ctx).frames;
  if (frames.empty())
    return internalError("a variable outside every closure frame needs capture",
                         loc);
  auto &build = frames.back();
  for (const auto &capture : build.captures) {
    if (capture.outer == hit.operand.cell)
      return Operand(capture.inner.cell, capture.state);
  }
  const auto inner = ctx.newRegister();
  build.captures.push_back(CaptureRecord{.outer = hit.operand.cell,
                                         .depth = hit.frameDepth,
                                         .state = hit.operand.state,
                                         .inner = inner});
  ctx.addCapture(std::string(captureNamePrefix) +
                     std::to_string(build.captures.size()),
                 hit.operand, inner);
  return Operand(inner.cell, hit.operand.state);
}

bool isTopLevel(LowerContext &ctx, const std::string_view name) {
  return kernel(ctx).top.contains(std::string{name});
}

bool isDeclaredHere(LowerContext &ctx, const std::string_view name) {
  const auto &top  = kernel(ctx).top;
  const auto found = top.find(std::string{name});
  return found != top.end() && found->second.decl != nullptr;
}

namespace {

/// lowerLazy, whether or not the value is sure to be read.
Lowered<Operand> lowerWaiting(LowerContext &ctx, const ExprNode &e) {
  if (const auto *var = std::get_if<EVar>(&e.node)) {
    // A variable names an existing thunk or value; delaying it again would
    // only add a layer.
    const auto hit = ctx.lookup(var->name);
    if (!hit) {
      if (auto global = topLevelOperand(ctx, var->name)) return *global;
      // An imported view is read by a call, which waits for its use.
      if (!isImportedView(ctx, var->name))
        return resolveGlobalName(ctx, var->name, e.loc);
    } else {
      if (hit->frameDepth > 0) return captureOperand(ctx, *hit, e.loc);
      return hit->operand;
    }
  }
  if (isStaticWhnf(ctx, e)) return lowerExpr(ctx, e);
  return delayedThunk(ctx, e);
}

} // namespace

Lowered<Operand> lowerLazy(LowerContext &ctx, const ExprNode &e) {
  auto value = lowerWaiting(ctx, e);
  if (!value || !e.needed) return value;
  // The cell goes on as it is, and holds its value from here on.
  if (auto forced = forceOperand(ctx, *value, e.loc); !forced) return forced;
  return value;
}

Lowered<Operand> forceOperand(LowerContext &ctx, Operand value,
                              SourceLocation) {
  if (value.state == Evaluation::Whnf) return value;
  return emitForce(ctx, OpcodeKind::Force, "#vlace_force", value.cell);
}

Lowered<Operand> applyOperand(LowerContext &ctx, Operand fn, Operand arg,
                              SourceLocation loc) {
  auto function = toWhnf(ctx, fn, loc);
  if (!function) return function;
  const auto out = ctx.newRegister();
  emitApplyClosure(ctx, "#vlace_apply", function->cell, arg.cell, out.cell);
  return Operand(out.cell, Evaluation::Whnf);
}

std::expected<ValuePtr, EvalError> forceValueOnVm(Compiler &compiler,
                                                  ValuePtr value) {
  if (!value) {
    return fail(CompileError::UnexpectedToken,
                "VM thunk forcing needs a value to force");
  }
  if (!value->cell || value->kind != Value::Kind::Thunk) return value;
  // A field read back while its parent was being read is tagged Thunk even
  // when its cell already holds a constructed term or a scalar. Reading the
  // cell again settles that without a VM run; a run is only for a cell that
  // really is an unevaluated thunk. Without this every element of a literal
  // list cost one run, each slower than the last (see the note below).
  if (auto direct = readbackCell(compiler, *value->cell);
      !direct || (*direct)->kind != Value::Kind::Thunk)
    return direct;
  // Each run of a genuinely lazy tail (a list built by recursion) costs about
  // what the one before did: the VM's frame opcodes journal the entries they
  // change instead of copying its tables (card VM-FRAME), and RunLimits raises
  // the VM's lifetime backing-cell count to a ceiling a run cannot reach. A
  // lazy list of 4,000 elements renders in a few seconds, linearly.
  LowerContext ctx(compiler);
  try {
    auto forced = forceOperand(ctx, Operand(*value->cell), {});
    if (!forced) return std::unexpected(forced.error());
    auto ran = runBlock(ctx, ctx.swapBlock(Block{}), *forced);
    if (!ran) return std::unexpected(ran.error());
    return readbackCell(compiler, ran->cell);
  } catch (const LoweringBudgetExceeded &budget) {
    return std::unexpected(budget.error());
  } catch (const std::exception &error) {
    if (auto budget = budgetErrorOf(error)) return std::unexpected(*budget);
    return internalError(error.what());
  }
}

std::optional<Lowered<ValuePtr>> readbackKernel(Compiler &compiler,
                                                CellRef cell) {
  auto &vm             = compiler.vm();
  const auto makeValue = [cell](Value::Kind kind) {
    auto v  = std::make_shared<Value>();
    v->kind = kind;
    v->cell = cell;
    return v;
  };
  // A register that names another cell stands for it.
  if (const auto target = vm.cellReferenceOf(cell); target && *target != cell)
    return readbackCell(compiler, *target);
  if (vm.lazyCell(cell)) {
    if (const auto settled = vm.settledValue(cell))
      return readbackCell(compiler, *settled);
    return makeValue(Value::Kind::Thunk);
  }
  if (vm.closureValue(cell)) return makeValue(Value::Kind::Closure);
  return std::nullopt;
}

} // namespace xanadu::vlace::lower
