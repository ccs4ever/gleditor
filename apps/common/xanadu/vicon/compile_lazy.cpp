/**
 * @file compile_lazy.cpp
 * @brief Lazy values in Vicon (ext.lazy): `delay e`, `!x`, and
 *        evaluating a value where something looks at it.
 *
 * Every Vicon value sits in a cell as that cell's own content, copied from
 * cell to cell as it is produced, bound and passed. A lazy value and a term
 * are held as a reference to the cell they are, so copying one shares it: what
 * is evaluated through one name is evaluated for all. An operator looks at a
 * value; binding, passing and returning it do not.
 *
 * `delay e` runs e in a frame of its own. The names in e are captured when
 * the delay is made, so a later assignment does not change them, and a name
 * assigned inside e belongs to it. A procedure's cells are not per call, so
 * the frame saves those of every procedure e can reach: e may run in the
 * middle of any of them.
 */
#include "common/xanadu/vicon/compiler.hpp"

#include <algorithm>
#include <array>
#include <ranges>
#include <unordered_set>

#include "common/xanadu/vicon/ast_walk.hpp"

namespace xanadu::vicon {

using zigzag::CellRef;
using zigzag::vortex::ClosureInputSource;
using zigzag::vortex::FramePort;
using zigzag::vortex::FramePortKind;
using zigzag::vortex::OpcodeKind;

namespace {

/// Whether @p e holds a `delay`, or a `!x`, which walks terms.
bool usesLazyForms(const Expr &e) {
  if (std::holds_alternative<EDelay>(e.node)) return true;
  if (const auto *unary = std::get_if<EUnary>(&e.node);
      unary != nullptr && unary->op == EUnary::Op::Bang)
    return true;
  if (const auto *call = std::get_if<ECall>(&e.node);
      call != nullptr && call->name == "delay")
    return true;
  bool found = false;
  forEachChild(
      e, [&](const Expr &child) { found = found || usesLazyForms(child); });
  return found;
}

/// The names @p e reads, and those it assigns outside any delay in it, each
/// once, in order.
void collectNames(const Expr &e, std::vector<std::string> &reads,
                  std::vector<std::string> &assigned, const bool inner) {
  const auto add = [](std::vector<std::string> &names,
                      const std::string &name) {
    if (!std::ranges::contains(names, name)) names.push_back(name);
  };
  if (const auto *ident = std::get_if<EIdent>(&e.node)) {
    add(reads, ident->name);
    return;
  }
  if (const auto *binary = std::get_if<EBinary>(&e.node);
      binary != nullptr && (binary->op == EBinary::Op::Assign ||
                            binary->op == EBinary::Op::RevAssign)) {
    const auto *target = std::get_if<EIdent>(&binary->left->node);
    if (target != nullptr && !inner) add(assigned, target->name);
    collectNames(*binary->right, reads, assigned, inner);
    return;
  }
  const bool nested = inner || std::holds_alternative<EDelay>(e.node);
  forEachChild(e, [&](const Expr &child) {
    collectNames(child, reads, assigned, nested);
  });
}

} // namespace

bool Compiler::holdsLazyValues(const Program &program) const {
  if (std::ranges::any_of(imports_, [](const auto &entry) {
        return entry.second.link.lazyAnswers;
      }))
    return true;
  if (std::ranges::any_of(program.statements, [](const ExprPtr &statement) {
        return usesLazyForms(*statement);
      }))
    return true;
  if (std::ranges::any_of(program.globals, [](const GlobalDecl &decl) {
        return decl.initial && usesLazyForms(*decl.initial);
      }))
    return true;
  return std::ranges::any_of(program.procedures, [](const ProcDecl &decl) {
    return (decl.body && usesLazyForms(*decl.body)) ||
           std::ranges::any_of(decl.defaults, [](const ExprPtr &standard) {
             return standard &&
                    !std::holds_alternative<ELiteral>(standard->node);
           });
  });
}

bool Compiler::mayHold(const Expr &e) const {
  if (!lazy_) return false;
  if (std::holds_alternative<ELiteral>(e.node) ||
      std::holds_alternative<EKeyword>(e.node) ||
      std::holds_alternative<ETo>(e.node) ||
      std::holds_alternative<EEvery>(e.node) ||
      std::holds_alternative<EWhile>(e.node) ||
      std::holds_alternative<EUntil>(e.node))
    return false;
  if (const auto *unary = std::get_if<EUnary>(&e.node))
    return unary->op == EUnary::Op::Bang;
  if (const auto *limit = std::get_if<ELimit>(&e.node))
    return mayHold(*limit->expr);
  if (const auto *binary = std::get_if<EBinary>(&e.node)) {
    switch (binary->op) {
    case EBinary::Op::Add:
    case EBinary::Op::Sub:
    case EBinary::Op::Mul:
    case EBinary::Op::Div:
    case EBinary::Op::Mod:
    case EBinary::Op::Pow:
    case EBinary::Op::Concat:
      return false;
    default:
      // A comparison gives its right operand, an assignment what it assigned.
      return mayHold(*binary->right);
    }
  }
  return true;
}

std::pair<CellRef, CellRef>
Compiler::emitLook(const Expr &e, const CellRef cell, const CellRef next) {
  if (!mayHold(e)) return {cell, next};
  const CellRef value = core_.arena().makeCell();
  const CellRef force = mintOp(OpcodeKind::Force, "VICON_LOOK");
  core_.bindInput(force, cell);
  core_.bindInput(force, mintScalar(kHeld));
  core_.bindOutput(force, value);
  spin(force, next);
  return {value, force};
}

CellRef Compiler::emitWhole(const CellRef in, const CellRef out,
                            const CellRef next) {
  const CellRef force = mintOp(OpcodeKind::ForceDeep, "VICON_WHOLE");
  core_.bindInput(force, in);
  core_.bindInput(force, mintScalar(kHeld));
  core_.bindOutput(force, out);
  spin(force, next);
  return force;
}

CellRef Compiler::emitDeliver(const CellRef srcCell) {
  // The halt op hands the value to whoever runs the program, or to the module
  // that called it: backtracking into the program takes back what it made,
  // and neither is promised to know a lazy value.
  if (!lazy_ || plumbing().produceCont != plumbing().haltOp)
    return emitProduce(srcCell);
  const CellRef whole = core_.arena().makeCell();
  return emitWhole(srcCell, whole, emitProduce(whole));
}

std::optional<CellRef> Compiler::delayedName(const std::string &name) const {
  if (delay_ == nullptr) return std::nullopt;
  const auto found = delay_->names.find(name);
  return found == delay_->names.end() ? std::nullopt
                                      : std::optional{found->second};
}

std::expected<CellRef, CompileFailure>
Compiler::emitDelay(const Expr &e, const SourceLocation loc) {
  const auto refused = [&](const std::string &message) {
    return std::unexpected(
        CompileFailure{.code   = CompileError::UnsupportedConstruct,
                       .detail = "delay: " + message,
                       .loc    = loc});
  };
  auto &arena      = core_.arena();
  const auto frame = vm_.reserveFrameDescriptor();
  if (!frame) return refused(frame.error().message);

  std::vector<std::string> reads;
  std::vector<std::string> assigned;
  collectNames(e, reads, assigned, false);
  // The name of a function is no variable; that of a call may be one.
  std::erase_if(reads,
                [&](const std::string &name) { return namesFunction(name); });
  eachExpression(e, [&](const Expr &inner) {
    if (const auto *call = std::get_if<ECall>(&inner.node);
        call != nullptr && variables_.contains(call->name) &&
        !procTargets_.contains(call->name) && !imports_.contains(call->name) &&
        !std::ranges::contains(reads, call->name))
      reads.push_back(call->name);
  });
  auto made   = std::make_unique<Delay>();
  made->frame = *frame;
  made->out   = arena.makeCell();
  made->loc   = loc;
  for (const auto *names : {&reads, &assigned})
    for (const auto &name : *names)
      if (!made->names.contains(name))
        made->names.emplace(name, arena.makeCell());

  // The body: each captured name into its own cell, then e, whose first
  // result is evaluated and returned.
  const std::size_t first = minted_.size();
  const CellRef raw       = arena.makeCell();
  const CellRef looked    = arena.makeCell();
  const CellRef force     = mintOp(OpcodeKind::Force, "VICON_DELAY_VALUE");
  const CellRef share     = mintOp(OpcodeKind::Force, "VICON_DELAY_SHARE");
  const CellRef done      = mintOp(OpcodeKind::ReturnFrame, "VICON_DELAY_RET");
  core_.bindInput(force, raw);
  core_.bindInput(force, mintScalar(zigzag::vortex::lazyHeldOperand));
  core_.bindOutput(force, looked);
  // A scalar goes out in a cell of its own: the frame takes this one back.
  core_.bindInput(share, looked);
  core_.bindInput(share, mintScalar(zigzag::vortex::lazyKeep));
  core_.bindOutput(share, made->out);
  core_.bindInput(done, *frame);
  spin(force, share);
  spin(share, done);

  Delay *const outer = delay_;
  const auto res     = std::exchange(procRes_, std::nullopt);
  const auto depth   = std::exchange(callDepth_, std::nullopt);
  const auto slots   = std::exchange(slots_, {});
  const auto loops   = std::exchange(loopStack_, {});
  delay_             = made.get();
  auto body          = emitInto(e, raw, force);
  delay_             = outer;
  procRes_           = res;
  callDepth_         = depth;
  slots_             = slots;
  loopStack_         = loops;
  if (!body) return body;
  // The body writes the content of its cells, which a frame gives no cell to
  // write until this op has.
  made->open = mintOp(OpcodeKind::Force, "VICON_DELAY_OPEN");
  core_.bindInput(made->open, plumbing().zero);
  core_.bindInput(made->open, mintScalar(zigzag::vortex::lazyHeldResult |
                                         zigzag::vortex::lazyKeep));
  core_.bindOutput(made->open, arena.makeCell());
  made->entry = *body;
  for (const auto &name : reads) {
    const CellRef port = arena.makeCell();
    const CellRef take = mintOp(OpcodeKind::Force, "VICON_DELAY_NAME");
    core_.bindInput(take, port);
    core_.bindInput(take, mintScalar(zigzag::vortex::lazyHeldResult |
                                     zigzag::vortex::lazyKeep));
    core_.bindOutput(take, made->names.at(name));
    spin(take, made->entry);
    made->entry = take;
    made->captures.push_back(port);
  }
  spin(made->open, made->entry);
  made->entry = made->open;
  made->ops   = {first, minted_.size()};

  // Here: what each name holds now, in a cell of its own, then the closure
  // over them and the lazy value.
  const CellRef create = mintOp(OpcodeKind::CreateClosure, "VICON_DELAY_CODE");
  const CellRef delay  = mintOp(OpcodeKind::Delay, "VICON_DELAY");
  const CellRef hold   = mintOp(OpcodeKind::MakeReference, "VICON_DELAY_HOLD");
  const CellRef code   = arena.makeCell();
  const CellRef lazy   = arena.makeCell();
  const CellRef held   = arena.makeCell();
  core_.bindOutput(create, code);
  // Its operands wait for the descriptor, which needs the finished frame.
  made->create = create;
  core_.bindInput(delay, code);
  core_.bindOutput(delay, lazy);
  core_.bindInput(hold, lazy);
  core_.bindOutput(hold, held);
  spin(create, delay);
  spin(delay, hold);
  spin(hold, emitDeliver(held));
  CellRef entry = create;
  for (const auto &name : reads) {
    const CellRef stream = arena.makeCell();
    made->held.push_back(stream);
    CellRef now          = arena.makeCell();
    const CellRef own    = arena.makeCell();
    const CellRef keep   = mintOp(OpcodeKind::Force, "VICON_DELAY_KEEP");
    const CellRef clear  = mintOp(OpcodeKind::StreamClear, "VICON_DELAY_IN");
    const CellRef append = mintOp(OpcodeKind::StreamAppend, "VICON_DELAY_ADD");
    CellRef start        = keep;
    if (const auto held = heldName(name)) {
      now   = *held;
      start = emitEnsured(name, keep);
    } else {
      start = mintOp(OpcodeKind::Resolve, "VICON_IDENT");
      core_.bindInput(start, arena.makeCell(variableName(name)));
      core_.bindOutput(start, now);
      spin(start, keep);
    }
    core_.bindInput(keep, now);
    core_.bindInput(keep, mintScalar(zigzag::vortex::lazyHeldOperand |
                                     zigzag::vortex::lazyKeep));
    core_.bindOutput(keep, own);
    core_.bindOutput(clear, stream);
    core_.bindInput(append, own);
    core_.bindOutput(append, stream);
    spin(keep, clear);
    spin(clear, append);
    spin(append, entry);
    entry = start;
  }
  delays_.push_back(std::move(made));
  return entry;
}

void Compiler::closeEnds() {
  // Inside a frame the VM refuses an op with nothing after it, a Fail and a
  // Return too, so each gets a successor that is never reached.
  if (delays_.empty() && functions_.empty()) return;
  for (std::size_t index = 0, end = minted_.size(); index < end; ++index) {
    const auto kind = vm_.getOpcodeKind(minted_[index]);
    if ((kind == OpcodeKind::Fail || kind == OpcodeKind::Return) &&
        !core_.arena().linked(minted_[index], core_.dims().spin,
                              zigzag::DimVector::POS))
      spin(minted_[index], mintOp(OpcodeKind::Nop, "VICON_NEVER"));
  }
}

Compiler::WrittenCells
Compiler::cellsWritten(const std::pair<std::size_t, std::size_t> ops) const {
  WrittenCells out;
  for (std::size_t index = ops.first; index < ops.second; ++index) {
    const CellRef op  = minted_[index];
    const auto inputs = core_.inputsOf(op);
    std::ranges::copy(core_.outputsOf(op), std::back_inserter(out.all));
    if (vm_.getOpcodeKind(op) != OpcodeKind::Value || inputs.size() < 4)
      continue;
    // The register of a variable names the cell its call bound.
    if (slotRegisters_.contains(inputs.front())) continue;
    // A global is the module's, not the call's.
    if (std::ranges::any_of(globalCells_, [&](const auto &global) {
          return inputs.front() == global.second.value ||
                 inputs.front() == global.second.given;
        }))
      continue;
    out.all.push_back(inputs.front());
    out.content.push_back(inputs.front());
  }
  return out;
}

std::expected<void, CompileFailure> Compiler::finishFunctions() {
  for (const auto &function : functions_) {
    // Every cell the procedure, or one it can reach, writes.
    std::vector<CellRef> owned;
    std::vector<CellRef> content;
    std::unordered_set<CellRef> known;
    std::unordered_set<CellRef> opened;
    std::unordered_set<std::string> reached;
    std::vector<std::string> waiting{function.procedure};
    while (!waiting.empty()) {
      const auto name = std::move(waiting.back());
      waiting.pop_back();
      if (!reached.insert(name).second) continue;
      if (const auto ops = procOps_.find(name); ops != procOps_.end()) {
        const auto cells = cellsWritten(ops->second);
        for (const CellRef cell : cells.all)
          if (known.insert(cell).second) owned.push_back(cell);
        for (const CellRef cell : cells.content)
          if (opened.insert(cell).second) content.push_back(cell);
      }
      const auto &calls = procCalls_[name];
      waiting.insert(waiting.end(), calls.begin(), calls.end());
    }
    const auto &parameters = procParams_[function.procedure];
    std::vector<std::string> names;
    for (const auto &name : parameters)
      names.push_back(parameterName(function.procedure, name));
    const auto made = zigzag::vortex::abi::solutionFunction(
        core_, vm_, function.procedure, 0, parameters.size(),
        [&](zigzag::vortex::RoutineAssembler &as, std::span<const CellRef>,
            const std::span<const CellRef> arguments) {
          for (const CellRef cell : owned) as.own(cell);
          // The body writes the content of its cells, which a frame gives no
          // cell to write until this op has.
          if (!content.empty())
            as.op(OpcodeKind::Force,
                  std::array{as.zero(),
                             as.constant(zigzag::vortex::lazyHeldResult |
                                         zigzag::vortex::lazyKeep)},
                  content);
          for (std::size_t i = 0; i < parameters.size(); ++i) {
            // The parameter is a copy, and names the cell the caller gave.
            const CellRef copy = as.local();
            as.op(OpcodeKind::Force,
                  {arguments[i], as.constant(zigzag::vortex::lazyHeldResult |
                                             zigzag::vortex::lazyKeep |
                                             zigzag::vortex::lazyNamesOrigin)},
                  {copy});
            as.op(OpcodeKind::Bind,
                  {as.constant(std::string_view{names[i]}), copy});
          }
          as.op(OpcodeKind::Call, {procTargets_[function.procedure]});
          return procResultCells_[function.procedure];
        });
    if (!made)
      return std::unexpected(
          CompileFailure{.code   = CompileError::UnsupportedConstruct,
                         .detail = function.procedure +
                                   " as a function: " + made.error().message,
                         .loc = function.loc});
    minted_.insert(minted_.end(), made->instructions.begin(),
                   made->instructions.end());
    core_.bindInput(function.create, made->descriptor);
  }
  return {};
}

std::expected<void, CompileFailure> Compiler::finishDelays() {
  for (const auto &delay : delays_) {
    // Every cell the body, or a procedure it can reach, writes.
    std::vector<CellRef> locals = delay->captures;
    std::unordered_set<CellRef> known{locals.begin(), locals.end()};
    const auto add = [&](const CellRef cell) {
      if (known.insert(cell).second) locals.push_back(cell);
    };
    add(delay->out);
    std::unordered_set<CellRef> opened;
    const auto written = [&](const std::pair<std::size_t, std::size_t> range) {
      const auto cells = cellsWritten(range);
      std::ranges::for_each(cells.all, add);
      for (const CellRef cell : cells.content)
        if (opened.insert(cell).second) core_.bindOutput(delay->open, cell);
    };
    written(delay->ops);
    std::unordered_set<std::string> reached;
    auto waiting = delay->calls;
    // A call of a function a variable holds may enter any the program holds so.
    const auto reachHeld = [&] {
      waiting.insert(waiting.end(), functionProcs_.begin(),
                     functionProcs_.end());
    };
    if (delay->callsFunctions) reachHeld();
    while (!waiting.empty()) {
      const auto name = std::move(waiting.back());
      waiting.pop_back();
      if (!reached.insert(name).second) continue;
      if (procWrites_.contains(name))
        return std::unexpected(
            CompileFailure{.code   = CompileError::UnsupportedConstruct,
                           .detail = std::string{kNoEffects} + "; it calls " +
                                     name + ", which does",
                           .loc = delay->loc});
      if (const auto ops = procOps_.find(name); ops != procOps_.end())
        written(ops->second);
      const auto &calls = procCalls_[name];
      waiting.insert(waiting.end(), calls.begin(), calls.end());
      if (functionCallers_.contains(name)) reachHeld();
    }
    zigzag::vortex::FrameDescriptorSpec spec{
        .entry         = delay->entry,
        .locals        = std::move(locals),
        .argumentPorts = {},
        .resultPorts   = {FramePort{delay->out, FramePortKind::Cell}}};
    for (const CellRef port : delay->captures)
      spec.argumentPorts.emplace_back(port, FramePortKind::Cell);
    if (const auto done = vm_.finalizeFrameDescriptor(delay->frame, spec);
        !done)
      return std::unexpected(
          CompileFailure{.code   = CompileError::UnsupportedConstruct,
                         .detail = "delay: " + done.error().message,
                         .loc    = delay->loc});
    zigzag::vortex::ClosureDescriptorSpec code{.frameDescriptor = delay->frame,
                                               .captureStreamCount =
                                                   delay->captures.size(),
                                               .maxFormalCount = 0};
    for (std::size_t index = 0; index < delay->captures.size(); ++index)
      code.frameInputs.push_back(
          {.source = ClosureInputSource::Capture, .index = index});
    const auto closure = vm_.makeClosureDescriptor(code);
    if (!closure)
      return std::unexpected(
          CompileFailure{.code   = CompileError::UnsupportedConstruct,
                         .detail = "delay: " + closure.error().message,
                         .loc    = delay->loc});
    core_.bindInput(delay->create, *closure);
    for (const CellRef stream : delay->held)
      core_.bindInput(delay->create, stream);
  }
  return {};
}

CellRef Compiler::emitCharacters(const CellRef value) {
  auto &arena         = core_.arena();
  const CellRef text  = arena.makeCell();
  const CellRef is    = arena.makeCell();
  const CellRef size  = arena.makeCell();
  const CellRef at    = arena.makeCell();
  const CellRef to    = arena.makeCell();
  const CellRef byte  = arena.makeCell();
  const CellRef wide  = arena.makeCell();
  const CellRef there = arena.makeCell();
  const CellRef item  = arena.makeCell();
  std::vector<CellRef> chain;
  const auto op = [&](const OpcodeKind kind, const std::string_view name,
                      const std::initializer_list<CellRef> inputs,
                      const std::initializer_list<CellRef> outputs) {
    const CellRef made = mintOp(kind, name);
    for (const CellRef input : inputs) core_.bindInput(made, input);
    for (const CellRef output : outputs) core_.bindOutput(made, output);
    if (!chain.empty()) spin(chain.back(), made);
    chain.push_back(made);
    return made;
  };
  const CellRef one = plumbing().one;
  // Only a text is its own text.
  op(OpcodeKind::ScalarToText, "VICON_BANG_TEXT", {value}, {text});
  op(OpcodeKind::Eq, "VICON_BANG_IS_TEXT", {text, value}, {is});
  op(OpcodeKind::Assert, "VICON_BANG_CHECK",
     {is, arena.makeCell("!x generates the characters of a text, the elements "
                         "of a list or the fields of a term; this is none of "
                         "them")},
     {});
  op(OpcodeKind::StrLen, "VICON_BANG_SIZE", {text}, {size});
  op(OpcodeKind::Add, "VICON_BANG_START", {one, plumbing().zero}, {at});
  const CellRef head =
      op(OpcodeKind::Lte, "VICON_BANG_AT", {at, size}, {there});
  const CellRef end  = mintOp(OpcodeKind::Not, "VICON_BANG_OVER");
  const CellRef over = arena.makeCell();
  const CellRef done = mintOp(OpcodeKind::Fail, "VICON_BANG_TEXT_DONE");
  core_.bindInput(end, there);
  core_.bindOutput(end, over);
  spin(head, end);
  chain.push_back(end);
  op(OpcodeKind::Branch, "VICON_BANG_STOP", {over, opref(done)}, {});
  // A character is as many bytes as its first one says (UTF-8).
  op(OpcodeKind::ByteAt, "VICON_BANG_BYTE", {text, at}, {byte});
  op(OpcodeKind::Add, "VICON_BANG_TO", {at, plumbing().zero}, {to});
  for (const std::int64_t lead : {0xC0, 0xE0, 0xF0}) {
    op(OpcodeKind::Gte, "VICON_BANG_WIDE", {byte, mintScalar(lead)}, {wide});
    op(OpcodeKind::Add, "VICON_BANG_TO", {to, wide}, {to});
  }
  op(OpcodeKind::Min, "VICON_BANG_TO", {to, size}, {to});
  const CellRef step  = mintOp(OpcodeKind::Add, "VICON_BANG_STEP");
  const CellRef again = mintOp(OpcodeKind::Jump, "VICON_BANG_AGAIN");
  core_.bindInput(step, to);
  core_.bindInput(step, one);
  core_.bindOutput(step, at);
  core_.bindInput(again, opref(head));
  spin(step, again);
  op(OpcodeKind::Choice, "VICON_BANG_CHOICE", {opref(step)}, {});
  const CellRef slice =
      op(OpcodeKind::StrSlice, "VICON_BANG_ITEM", {text, at, to}, {item});
  spin(slice, emitDeliver(item));
  return chain.front();
}

std::expected<CellRef, CompileFailure> Compiler::emitElements(const EUnary &e) {
  auto &arena          = core_.arena();
  const CellRef in     = arena.makeCell();
  const CellRef term   = arena.makeCell();
  const CellRef field  = arena.makeCell();
  const CellRef there  = arena.makeCell();
  const CellRef item   = arena.makeCell();
  const CellRef isList = arena.makeCell();
  const auto op        = [&](const OpcodeKind kind, const std::string_view name,
                      const std::initializer_list<CellRef> inputs,
                      const std::initializer_list<CellRef> outputs) {
    const CellRef made = mintOp(kind, name);
    for (const CellRef input : inputs) core_.bindInput(made, input);
    for (const CellRef output : outputs) core_.bindOutput(made, output);
    return made;
  };
  const auto then = [&](const std::initializer_list<CellRef> ops) {
    for (const auto *at = ops.begin(); at + 1 < ops.end(); ++at)
      spin(*at, *(at + 1));
  };
  const auto grab   = core_.dims().grab;
  const auto step   = core_.dims().step;
  const CellRef one = plumbing().one;

  // The value, evaluated to its outermost layer, and its first field.
  const CellRef open =
      op(OpcodeKind::Force, "VICON_BANG_OPEN",
         {in, mintScalar(zigzag::vortex::lazyHeldOperand)}, {term});
  const CellRef first =
      op(OpcodeKind::Link, "VICON_BANG_FIRST", {term, grab, one}, {field});
  const CellRef some =
      op(OpcodeKind::SameCell, "VICON_BANG_SOME", {field, field}, {there});
  // The empty list has no elements; a scalar is no list at all. The runtime's
  // structural nil predicate distinguishes it from a user string "[]".
  const CellRef end  = op(OpcodeKind::Nop, "#IS_EMPTY_LIST", {term}, {isList});
  const CellRef none = op(OpcodeKind::Fail, "VICON_BANG_NONE", {}, {});
  const CellRef known =
      op(OpcodeKind::Branch, "VICON_BANG_LIST", {isList, opref(none)}, {});
  const CellRef text = emitCharacters(term);
  // One element, evaluated to its outermost layer; the next is the choice
  // point's, and only it looks at the rest of the list.
  const CellRef resume = op(OpcodeKind::Eq, "VICON_BANG_KIND",
                            {term, arena.makeCell(".")}, {isList});
  const CellRef next =
      op(OpcodeKind::Link, "VICON_BANG_NEXT", {field, step, one}, {field});
  const CellRef take =
      op(OpcodeKind::Choice, "VICON_BANG_CHOICE", {opref(resume)}, {});
  const CellRef look = op(OpcodeKind::Force, "VICON_BANG_ITEM",
                          {field, mintScalar(kHeld)}, {item});
  const CellRef enter =
      op(OpcodeKind::Branch, "VICON_BANG_ENTER", {there, opref(take)}, {});
  then({open, first, some, enter, end, known, text});
  then({take, look});
  spin(look, emitDeliver(item));

  // A list goes on with its tail, another term with its next field.
  const CellRef tail =
      op(OpcodeKind::Force, "VICON_BANG_TAIL",
         {field, mintScalar(zigzag::vortex::lazyHeldOperand)}, {term});
  const CellRef again =
      op(OpcodeKind::Jump, "VICON_BANG_AGAIN", {opref(first)}, {});
  const CellRef left =
      op(OpcodeKind::SameCell, "VICON_BANG_LEFT", {field, field}, {there});
  const CellRef more =
      op(OpcodeKind::Branch, "VICON_BANG_MORE", {there, opref(take)}, {});
  const CellRef over = op(OpcodeKind::Fail, "VICON_BANG_DONE", {}, {});
  const CellRef kind =
      op(OpcodeKind::Branch, "VICON_BANG_WALK", {isList, opref(tail)}, {});
  then({resume, next, kind, left, more, over});
  spin(tail, again);
  return emitBounded(*e.operand, in, open);
}

} // namespace xanadu::vicon
