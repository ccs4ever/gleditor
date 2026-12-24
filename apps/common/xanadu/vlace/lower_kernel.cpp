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
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <variant>

#include "common/xanadu/vlace/kernel.hpp"
#include "common/xanadu/vlace/tail_position.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"

namespace xanadu::vlace::lower {

namespace {

using zigzag::CellRef;
using zigzag::DimVector;
using zigzag::vortex::CellValue;
using zigzag::vortex::ClosureCallMode;
using zigzag::vortex::ClosureDescriptorSpec;
using zigzag::vortex::ClosureFrameInput;
using zigzag::vortex::ClosureInputSource;
using zigzag::vortex::FrameDescriptorSpec;
using zigzag::vortex::FramePort;
using zigzag::vortex::FramePortKind;
using zigzag::vortex::LazyMode;
using zigzag::vortex::OpcodeKind;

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
  auto out  = std::make_unique<ExprNode>();
  out->loc  = e.loc;
  out->node = std::visit(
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
  CellRef cell; ///< the global thunk cell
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

struct KernelState {
  std::optional<CellRef> boxClosure;
  /// The frame that evaluates a value and gives it to another language, a
  /// layer at a time.
  std::optional<CellRef> lazyTermFrame;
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
  // The type checker and the evaluator this replaces both treat `let` as a
  // recursive group, so every right-hand side sees every name; `recursive` is
  // not consulted.
  for (const auto &b : e.bindings) {
    if (!std::holds_alternative<PVar>(b.pattern->node)) {
      return fail(CompileError::NonExhaustiveMatch,
                  "let binds a simple variable (destructuring let is a later "
                  "stage)",
                  b.pattern->loc);
    }
  }
  const auto scope = ctx.pushScope(ScopeKind::Block);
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
    return linkThunkTo(sub, entry.cell, *code);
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
  sub.core().writeValue(entry.cell, 0, std::nullopt, CellValue{thunkDone});
  entry.function = *function;
  return linkThunkTo(sub, entry.cell, *memo);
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
      const CellRef value = entry.cell;
      const auto ref      = ctx.core().makeReference(value);
      if (!ref)
        return Lowered<Operand>(internalError("a value has no reference"));
      noteLinkedValue(ctx);
      const auto slot = ctx.newRegister();
      emit(ctx, OpcodeKind::LinkedValue, "#LINKED_VALUE own",
           {intConstant(ctx, zigzag::vortex::kLinkedValueInstance), *ref,
            ctx.emitConstant(CellValue{std::string{}}).cell},
           {slot.cell});
      return instanceThunk(ctx, slot, [value](LowerContext &) {
        return Lowered<Operand>(Operand(value, Evaluation::Unknown));
      });
    }
    return Operand(entry.cell, Evaluation::Unknown);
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
  return entry.cell;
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
  return top.at(std::string(name)).cell;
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

namespace {

/// The logic term's names for a list, which every other front end reads and
/// writes: `.` with a head and a tail, and `[]`.
constexpr std::string_view termConsName = ".";
constexpr std::string_view termNilName  = "[]";

/// `out := a suspended lazy term of the value in slot`: the body of
/// @p closure over that one cell.
Operand emitLazyTermOf(LowerContext &ctx, const CellRef closure,
                       const CellRef value) {
  // Cleared each time: the register is one across the turns of a loop.
  const auto capture = ctx.newRegister();
  emit(ctx, OpcodeKind::StreamClear, "#vlace_lazy_term_capture", {},
       {capture.cell});
  emit(ctx, OpcodeKind::StreamAppend, "#vlace_lazy_term_capture", {value},
       {capture.cell});
  const auto code = ctx.newRegister();
  emit(ctx, OpcodeKind::CreateClosure, "#vlace_lazy_term_code",
       {closure, capture.cell}, {code.cell});
  const auto lazy = ctx.newRegister();
  emit(ctx, OpcodeKind::Delay, "#vlace_lazy_term", {code.cell}, {lazy.cell});
  return lazy;
}

/// The frame that turns its argument into the logic term every front end
/// shares, one layer at a time: the value is evaluated to its
/// outermost constructor, whose name heads a fresh term, and each field is a
/// lazy value that does the same for it. A list is `.` and `[]`; a scalar, a
/// function and a logic variable are themselves. So an infinite value crosses
/// to another language, which evaluates as much of it as it reads.
Lowered<CellRef> lazyTermFrame(LowerContext &ctx) {
  auto &k = kernel(ctx);
  if (k.lazyTermFrame) return *k.lazyTermFrame;
  const auto frame = ctx.vm().reserveFrameDescriptor();
  if (!frame)
    return internalError("frame descriptor: " + frame.error().message);
  // A field's lazy value is a closure whose own frame only enters this one.
  // This one names that closure in turn: a frame can be named before it is
  // built, and a closure descriptor can't.
  const auto entry = ctx.vm().reserveFrameDescriptor();
  if (!entry)
    return internalError("frame descriptor: " + entry.error().message);
  {
    BlockSwap swap(ctx);
    const auto held = ctx.newRegister();
    const auto term = ctx.newRegister();
    emit(ctx, OpcodeKind::InvokeFrame, "#vlace_lazy_term_enter",
         {*frame, held.cell}, {term.cell});
    emit(ctx, OpcodeKind::ReturnFrame, "#vlace_return", {*entry});
    const Block body = swap.take();
    if (auto done = finalizeFrame(ctx, *entry, body,
                                  {FramePort{held.cell, FramePortKind::Cell}},
                                  FramePort{term.cell, FramePortKind::Cell});
        !done)
      return std::unexpected(done.error());
  }
  const auto closure = makeClosureDescriptor(
      ctx, *entry, 1, 0, {{.source = ClosureInputSource::Capture, .index = 0}});
  if (!closure) return std::unexpected(closure.error());
  const auto grab = ctx.core().dims().grab;
  const auto step = ctx.core().dims().step;

  BlockSwap swap(ctx);
  const auto subject  = ctx.newRegister();
  const auto result   = ctx.newRegister();
  const auto previous = ctx.newRegister();
  const auto slot     = ctx.newRegister();
  const auto test     = [&](const OpcodeKind kind, const CellRef left,
                        const CellRef right) {
    const auto out = ctx.newRegister();
    emit(ctx, kind, "#vlace_lazy_term_test", {left, right}, {out.cell});
    return out;
  };
  const auto text = [&](const std::string_view value) {
    return ctx.emitConstant(CellValue{std::string{value}}).cell;
  };
  const auto asIs   = ctx.mintLabel("#vlace_lazy_term_as_is");
  const auto notRow = ctx.mintLabel("#vlace_lazy_term_not_cons");
  const auto notNil = ctx.mintLabel("#vlace_lazy_term_not_nil");
  const auto named  = ctx.mintLabel("#vlace_lazy_term_named");
  const auto fields = ctx.mintLabel("#vlace_lazy_term_fields");
  const auto ret    = ctx.mintLabel("#vlace_lazy_term_return");

  const auto value =
      emitForce(ctx, OpcodeKind::Force, "#vlace_lazy_term_force", subject.cell);
  // A constructor's rank opens with a header holding its length; nothing else
  // VLACE makes has a `+d.grab` edge of its own.
  const auto header = emitLinkRead(ctx, value.cell, grab);
  ctx.branchIfFalse(test(OpcodeKind::SameCell, header.cell, header.cell), asIs);
  const auto &length = header;
  const auto name    = ctx.newRegister();
  const auto nameIs  = [&](const CellRef source) {
    emit(ctx, OpcodeKind::BoxScalar, "#vlace_lazy_term_name", {source},
          {name.cell});
  };
  ctx.branchIfFalse(
      test(OpcodeKind::And, test(OpcodeKind::Eq, value.cell, text("Cons")).cell,
           test(OpcodeKind::Eq, length.cell, intConstant(ctx, 3)).cell),
      notRow);
  nameIs(text(termConsName));
  ctx.jumpTo(named);
  ctx.placeLabel(notRow);
  ctx.branchIfFalse(
      test(OpcodeKind::And, test(OpcodeKind::Eq, value.cell, text("Nil")).cell,
           test(OpcodeKind::Eq, length.cell, intConstant(ctx, 1)).cell),
      notNil);
  nameIs(text(termNilName));
  ctx.jumpTo(named);
  ctx.placeLabel(notNil);
  // BoxScalar takes a slot that holds a scalar, not one that names a cell.
  nameIs(test(OpcodeKind::Add, value.cell, text("")).cell);

  ctx.placeLabel(named);
  emitCopyReference(ctx, name, result);
  emitCopyReference(ctx, name, previous);
  emitCopyReference(ctx, emitLinkRead(ctx, header.cell, step), slot);
  const auto toStep = ctx.mintLabel("#vlace_lazy_term_step");
  ctx.branchIfFalse(test(OpcodeKind::SameCell, slot.cell, slot.cell), ret);
  const auto first = emitLazyTermOf(ctx, *closure, slot.cell);
  emitLinkWrite(ctx, previous.cell, grab, first.cell);
  emitCopyReference(ctx, first, previous);
  ctx.jumpTo(toStep);
  ctx.placeLabel(fields);
  const auto next = emitLazyTermOf(ctx, *closure, slot.cell);
  emitLinkWrite(ctx, previous.cell, step, next.cell);
  emitCopyReference(ctx, next, previous);
  ctx.placeLabel(toStep);
  emitCopyReference(ctx, emitLinkRead(ctx, slot.cell, step), slot);
  ctx.branchIfFalse(test(OpcodeKind::SameCell, slot.cell, slot.cell), ret);
  ctx.jumpTo(fields);

  ctx.placeLabel(asIs);
  emitCopyReference(ctx, value, result);
  ctx.placeLabel(ret);
  emit(ctx, OpcodeKind::ReturnFrame, "#vlace_return", {*frame});
  const Block body = swap.take();
  if (auto done = finalizeFrame(ctx, *frame, body,
                                {FramePort{subject.cell, FramePortKind::Cell}},
                                FramePort{result.cell, FramePortKind::Cell});
      !done)
    return std::unexpected(done.error());
  k.lazyTermFrame = *frame;
  return *frame;
}

} // namespace

Lowered<CellRef> exportCallable(LowerContext &ctx, const std::string_view name,
                                const std::size_t arity,
                                const SourceLocation loc) {
  const DepthGuard depth;
  if (arity == 0)
    return fail(CompileError::NotExportable,
                "'" + std::string(name) + "' takes no argument to call", loc);
  auto function = topLevelOperand(ctx, name);
  if (!function)
    return fail(CompileError::UnboundIdentifier,
                "no top-level declaration '" + std::string(name) + "'", loc);
  if (!*function) return std::unexpected(function->error());
  const auto reserved = ctx.vm().reserveFrameDescriptor();
  if (!reserved)
    return internalError("frame descriptor: " + reserved.error().message, loc);

  FrameScope frame(ctx);
  std::vector<FramePort> ports;
  std::vector<ClosureFrameInput> inputs;
  Operand callee = **function;
  for (std::size_t index = 0; index < arity; ++index) {
    const auto port = ctx.newRegister();
    const auto item = ctx.newRegister();
    emitUnpackFirst(ctx, port.cell, item.cell);
    ports.emplace_back(port.cell, FramePortKind::Stream);
    inputs.push_back({.source = ClosureInputSource::Applied, .index = index});
    auto applied =
        applyOperand(ctx, callee, Operand(item.cell, Evaluation::Whnf), loc);
    if (!applied) return std::unexpected(applied.error());
    callee = *applied;
  }
  const auto mode = ctx.newRegister();
  ports.emplace_back(mode.cell, FramePortKind::Cell);
  inputs.push_back({.source = ClosureInputSource::AnswerMode, .index = 0});
  auto result = toWhnf(ctx, callee, loc);
  if (!result) return std::unexpected(result.error());

  // The answer, as the call's mode operand asks for it (ext.lazy). A caller
  // that says nothing of it gets a value evaluated fully first, up to the
  // setting vortex.lazy.max_deep_nodes, as a list's elements in order or as
  // the one item. A caller that can hold lazy values gets the value as it is
  // (callAnswerLazy), or a list's elements one at a time (callAnswerEach).
  const auto grab   = ctx.core().dims().grab;
  const auto step   = ctx.core().dims().step;
  const auto equals = [&](const CellRef cell, const CellValue &value) {
    const auto test = ctx.newRegister();
    emit(ctx, OpcodeKind::Eq, "#vlace_callable_test",
         {cell, ctx.emitConstant(value).cell}, {test.cell});
    return test;
  };
  const auto out     = ctx.newRegister();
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
    const CellRef top    = ctx.mintLabel("#vlace_callable_list");
    const CellRef notRow = ctx.mintLabel("#vlace_callable_nil");
    const CellRef one    = ctx.mintLabel("#vlace_callable_one");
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
  const CellRef end  = ctx.mintLabel("#vlace_callable_end");
  const CellRef full = ctx.mintLabel("#vlace_callable_full");
  const CellRef each = ctx.mintLabel("#vlace_callable_each");

  // What a caller that holds lazy values gets of @p cell: the shape every
  // front end shares, made as far as it is read.
  const auto term = lazyTermFrame(ctx);
  if (!term) return std::unexpected(term.error());
  const auto lazily = [&](const CellRef cell) {
    const auto made = ctx.newRegister();
    emit(ctx, OpcodeKind::InvokeFrame, "#vlace_callable_term", {*term, cell},
         {made.cell});
    return made.cell;
  };

  emitCopyReference(ctx, *result, current);
  ctx.branchIfFalse(
      equals(mode.cell, CellValue{zigzag::vortex::callAnswerLazy}), each);
  clear();
  append(lazily(current.cell));
  ctx.jumpTo(end);

  // Each element is an answer of its own: the choice point under it takes the
  // rest of the list when the caller backtracks for the next.
  ctx.placeLabel(each);
  ctx.branchIfFalse(
      equals(mode.cell, CellValue{zigzag::vortex::callAnswerLazy |
                                  zigzag::vortex::callAnswerEach}),
      full);
  if (auto done = walk(
          [&](const CellRef head) {
            const CellRef rest = ctx.mintLabel("#vlace_callable_rest");
            emit(ctx, OpcodeKind::Choice, "#vlace_callable_choice", {rest}, {});
            clear();
            append(lazily(head));
            ctx.jumpTo(end);
            ctx.placeLabel(rest);
          },
          [&] { emit(ctx, OpcodeKind::Fail, "#vlace_callable_none", {}, {}); },
          [&] {
            clear();
            append(lazily(current.cell));
            ctx.jumpTo(end);
          });
      !done)
    return std::unexpected(done.error());

  ctx.placeLabel(full);
  const auto whole = emitForce(ctx, OpcodeKind::ForceDeep,
                               "#vlace_callable_deep", current.cell);
  emitCopyReference(ctx, whole, current);
  clear();
  if (auto done = walk([&](const CellRef head) { append(head); },
                       [&] { ctx.jumpTo(end); }, [&] { append(current.cell); });
      !done)
    return std::unexpected(done.error());
  ctx.placeLabel(end);
  emit(ctx, OpcodeKind::ReturnFrame, "#vlace_callable_return", {*reserved});

  if (!frame.captures().empty())
    return internalError("the callable form of '" + std::string(name) +
                             "' would capture a variable",
                         loc);
  const Block body = frame.take();
  if (auto done = finalizeFrame(ctx, *reserved, body, std::move(ports),
                                FramePort{out.cell, FramePortKind::Stream});
      !done)
    return std::unexpected(done.error());
  const auto made = ctx.vm().makeClosureDescriptor(
      ClosureDescriptorSpec{.frameDescriptor    = *reserved,
                            .captureStreamCount = 0,
                            .minFormalCount     = arity,
                            .maxFormalCount     = arity,
                            .frameInputs        = std::move(inputs)});
  if (!made)
    return internalError("closure descriptor: " + made.error().message, loc);
  return *made;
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
                                   TopLevel{.cell     = zigzag::noCell,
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

Lowered<Operand> lowerLazy(LowerContext &ctx, const ExprNode &e) {
  if (const auto *var = std::get_if<EVar>(&e.node)) {
    // A variable names an existing thunk or value; delaying it again would
    // only add a layer.
    const auto hit = ctx.lookup(var->name);
    if (!hit) {
      if (auto global = topLevelOperand(ctx, var->name)) return *global;
      return resolveGlobalName(ctx, var->name, e.loc);
    }
    if (hit->frameDepth > 0) return captureOperand(ctx, *hit, e.loc);
    return hit->operand;
  }
  if (isStaticWhnf(ctx, e)) return lowerExpr(ctx, e);
  return delayedThunk(ctx, e);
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
