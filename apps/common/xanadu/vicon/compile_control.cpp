/**
 * @file compile_control.cpp
 * @brief How Vicon bounds an expression: statements, `if`, the loops, `e \ n`,
 *        `return` and `fail`, and the variables of a program or a procedure.
 *
 * What gives one result only reads the depth of the choice stack before it
 * begins, and cuts back to that depth once it has its result. The cut drops
 * every choice made in between, those of a procedure or an import the
 * expression called too, and releases nothing, so what the expression did
 * stays. Where a failure is to be met and not passed on, a choice point pushed
 * right after the depth is read takes control to what comes next, and the same
 * cut drops it when there was a result.
 *
 * A statement that is a block, an `if` or a loop is bounded part by part and
 * not as a whole: a part that fails then takes back nothing the parts before it
 * did.
 */
#include "common/xanadu/vicon/compiler.hpp"

#include <algorithm>
#include <ranges>
#include <utility>

#include "common/xanadu/vicon/ast_walk.hpp"
#include "common/xanadu/vortex/origin.hpp"

namespace xanadu::vicon {

using zigzag::CellRef;
using zigzag::vortex::CopyOrigin;
using zigzag::vortex::OpcodeKind;

CellRef Compiler::emitDepth(const CellRef depth, const CellRef next) {
  const CellRef read = mintOp(OpcodeKind::ChoiceDepth, "VICON_BOUND_DEPTH");
  core_.bindOutput(read, depth);
  spin(read, next);
  return read;
}

CellRef Compiler::emitCut(const CellRef depth, const CellRef next) {
  const CellRef cut = mintOp(OpcodeKind::Cut, "VICON_BOUND_CUT");
  core_.bindInput(cut, depth);
  spin(cut, next);
  return cut;
}

// -- Statements ---------------------------------------------------------------

std::expected<CellRef, CompileFailure>
Compiler::emitSequence(const std::vector<ExprPtr> &exprs) {
  if (exprs.empty()) return mintOp(OpcodeKind::Fail, "VICON_SEQ_EMPTY");
  // Right to left, so that each statement knows where the next begins.
  auto next =
      emitInto(*exprs.back(), plumbing().produceOut, plumbing().produceCont);
  for (const auto &expr : exprs | std::views::reverse | std::views::drop(1)) {
    if (!next) return next;
    next = emitStatement(*expr, *next);
  }
  return next;
}

std::expected<CellRef, CompileFailure>
Compiler::emitConjunction(const std::vector<ExprPtr> &exprs) {
  auto next =
      emitInto(*exprs.back(), plumbing().produceOut, plumbing().produceCont);
  for (const auto &expr : exprs | std::views::reverse | std::views::drop(1)) {
    if (!next) return next;
    next = emitBounded(*expr, plumbing().scratchCell, *next);
  }
  return next;
}

bool Compiler::givesOnce(const Expr &e) const {
  const auto looked = [this](const Expr &inner) {
    return givesOnce(inner) && !mayHold(inner);
  };
  if (std::holds_alternative<ELiteral>(e.node)) return true;
  if (const auto *keyword = std::get_if<EKeyword>(&e.node))
    return keyword->name == "null";
  if (const auto *name = std::get_if<EIdent>(&e.node))
    return !namesFunction(name->name) && !startsLater(name->name);
  if (const auto *unary = std::get_if<EUnary>(&e.node))
    return unary->op == EUnary::Op::Neg && looked(*unary->operand);
  if (const auto *call = std::get_if<ECall>(&e.node))
    return call->name == "write" && call->args.size() == 1 &&
           looked(*call->args.front());
  if (const auto *set = nameAssignment(e)) return givesOnce(*set->right);
  const auto *binary = std::get_if<EBinary>(&e.node);
  if (binary == nullptr) return false;
  switch (binary->op) {
  case EBinary::Op::Add:
  case EBinary::Op::Sub:
  case EBinary::Op::Mul:
  case EBinary::Op::Div:
  case EBinary::Op::Mod:
  case EBinary::Op::Concat:
    return looked(*binary->left) && looked(*binary->right);
  default:
    return false;
  }
}

std::expected<CellRef, CompileFailure>
Compiler::emitStatement(const Expr &e, const CellRef next) {
  if (const auto *block = std::get_if<ESequence>(&e.node);
      block != nullptr && !block->conjunction) {
    std::expected<CellRef, CompileFailure> entry = next;
    for (const auto &expr : block->exprs | std::views::reverse) {
      entry = emitStatement(*expr, *entry);
      if (!entry) return entry;
    }
    return entry;
  }
  if (const auto *loop = std::get_if<EWhile>(&e.node))
    return emitWhile(*loop, next);
  if (const auto *loop = std::get_if<EUntil>(&e.node))
    return emitUntil(*loop, next);
  if (const auto *loop = std::get_if<EEvery>(&e.node))
    return emitEvery(*loop, next);
  if (const auto *test = std::get_if<EIf>(&e.node)) {
    auto thenE = emitStatement(*test->thenBranch, next);
    if (!thenE) return thenE;
    auto elseE = test->elseBranch
                     ? emitStatement(*test->elseBranch, next)
                     : std::expected<CellRef, CompileFailure>{next};
    if (!elseE) return elseE;
    return emitTest(*test->cond, *thenE, *elseE);
  }
  // These never come back here.
  const bool ends = callDepth_ && (std::holds_alternative<EReturn>(e.node) ||
                                   std::holds_alternative<EFail>(e.node));
  if (ends && (procRes_ || std::holds_alternative<EFail>(e.node)))
    return emitExpr(e);
  if (givesOnce(e)) return emitBounded(e, plumbing().scratchCell, next);
  return emitTest(e, next, next);
}

// -- Control structures
// ---------------------------------------------------------

std::expected<CellRef, CompileFailure>
Compiler::emitTest(const Expr &e, const CellRef held,
                   const std::optional<CellRef> failed) {
  const CellRef depth = core_.arena().makeCell();
  auto test =
      emitBounded(e, plumbing().scratchCell, emitCut(depth, emitJump(held)));
  if (!test) return test;
  if (!failed) return emitDepth(depth, emitJump(*test));
  const CellRef meet = mintOp(OpcodeKind::Choice, "VICON_TEST");
  core_.bindInput(meet, opref(*failed));
  spin(meet, emitJump(*test));
  return emitDepth(depth, meet);
}

std::expected<CellRef, CompileFailure> Compiler::emitIf(const EIf &e) {
  const auto branch = [&](const Expr &inner) {
    return emitInto(inner, plumbing().produceOut, plumbing().produceCont);
  };
  auto thenE = branch(*e.thenBranch);
  if (!thenE) return thenE;
  // Without an else, an `if` whose condition fails does too.
  std::optional<CellRef> elseE;
  if (e.elseBranch) {
    auto made = branch(*e.elseBranch);
    if (!made) return made;
    elseE = *made;
  }
  return emitTest(*e.cond, *thenE, elseE);
}

std::expected<CellRef, CompileFailure> Compiler::emitEvery(const EEvery &e,
                                                           const CellRef done) {
  // Choice DONE then drive the generator: each produce runs the body, whose
  // own produces land on #Fail and drain LIFO into the generator's frames.
  const CellRef drain = mintOp(OpcodeKind::Fail, "VICON_EVERY_DRAIN");
  auto body           = nullptr == e.body
                            ? std::expected<CellRef, CompileFailure>{drain}
                            : emitInto(*e.body, plumbing().scratchCell, drain);
  if (!body) return body;
  auto gen = emitInto(*e.gen, plumbing().scratchCell, *body);
  if (!gen) return gen;
  const CellRef entry = mintOp(OpcodeKind::Choice, "VICON_EVERY");
  core_.bindInput(entry, opref(done));
  spin(entry, emitJump(*gen));
  return entry;
}

std::expected<CellRef, CompileFailure> Compiler::emitWhile(const EWhile &e,
                                                           const CellRef done) {
  // Each turn tests the condition anew, and its body is a statement.
  const CellRef again = mintOp(OpcodeKind::Jump, "VICON_WHILE_LOOP");
  auto body = nullptr == e.body ? std::expected<CellRef, CompileFailure>{again}
                                : emitStatement(*e.body, again);
  if (!body) return body;
  auto head = emitTest(*e.cond, *body, done);
  if (head) core_.bindInput(again, opref(*head));
  return head;
}

std::expected<CellRef, CompileFailure> Compiler::emitUntil(const EUntil &e,
                                                           const CellRef done) {
  const CellRef again = mintOp(OpcodeKind::Jump, "VICON_UNTIL_LOOP");
  auto body = nullptr == e.body ? std::expected<CellRef, CompileFailure>{again}
                                : emitStatement(*e.body, again);
  if (!body) return body;
  auto head = emitTest(*e.cond, done, *body);
  if (head) core_.bindInput(again, opref(*head));
  return head;
}

std::expected<CellRef, CompileFailure> Compiler::emitLimit(const ELimit &lim) {
  const CellRef nIn   = core_.arena().makeCell();
  const CellRef left  = core_.arena().makeCell();
  const CellRef after = core_.arena().makeCell();
  const CellRef eRes  = core_.arena().makeCell();
  const CellRef t     = core_.arena().makeCell();
  const CellRef some  = core_.arena().makeCell();
  const CellRef depth = core_.arena().makeCell();

  // How many are left is counted in a register backtracking leaves, and the
  // last one is given with every choice of e dropped.
  const CellRef count  = mintOp(OpcodeKind::ResumeInit, "VICON_LIMIT_INIT");
  const CellRef any    = mintOp(OpcodeKind::Gt, "VICON_LIMIT_START");
  const CellRef anyBr  = mintOp(OpcodeKind::Branch, "VICON_LIMIT_STARTBR");
  const CellRef none   = mintOp(OpcodeKind::Fail, "VICON_LIMIT_EMPTY");
  const CellRef gate   = mintOp(OpcodeKind::Sub, "VICON_LIMIT_GATE");
  const CellRef keep   = mintOp(OpcodeKind::ResumeSet, "VICON_LIMIT_SETCOUNT");
  const CellRef last   = mintOp(OpcodeKind::Lte, "VICON_LIMIT_CNT");
  const CellRef lastBr = mintOp(OpcodeKind::Branch, "VICON_LIMIT_LASTBR");

  auto eEntry = emitInto(*lim.expr, eRes, gate);
  if (!eEntry) return eEntry;
  const auto [nC, looked] = emitLook(*lim.count, nIn, emitDepth(depth, count));
  const CellRef deliver =
      mayHold(*lim.expr) ? emitDeliver(eRes) : emitProduce(eRes);

  core_.bindInput(count, nC);
  core_.bindOutput(count, left);
  core_.bindInput(any, nC);
  core_.bindInput(any, plumbing().zero);
  core_.bindOutput(any, some);
  core_.bindInput(anyBr, some);
  core_.bindInput(anyBr, opref(*eEntry));
  spin(count, any);
  spin(any, anyBr);
  spin(anyBr, none);

  core_.bindInput(gate, left);
  core_.bindInput(gate, plumbing().one);
  core_.bindOutput(gate, after);
  core_.bindInput(keep, left);
  core_.bindInput(keep, after);
  core_.bindInput(last, after);
  core_.bindInput(last, plumbing().zero);
  core_.bindOutput(last, t);
  core_.bindInput(lastBr, t);
  core_.bindInput(lastBr, opref(emitCut(depth, emitJump(deliver))));
  spin(gate, keep);
  spin(keep, last);
  spin(last, lastBr);
  spin(lastBr, emitJump(deliver));
  return emitBounded(*lim.count, nIn, looked);
}

std::expected<CellRef, CompileFailure> Compiler::emitReturn(const EReturn &e) {
  // At top level a return is just its expression.
  if (!procRes_)
    return nullptr == e.expr ? emitProduce(plumbing().nullCell)
                             : emitExpr(*e.expr);
  // Nothing of the call is wanted from here on but this one result, or its
  // failure.
  const auto value = withProduce(
      *procRes_, plumbing().retResolve,
      [&]() -> std::expected<CellRef, CompileFailure> {
        const CellRef value = core_.arena().makeCell();
        const CellRef out   = emitDeliver(value);
        const CellRef go    = callDepth_ ? emitCut(*callDepth_, out) : out;
        return e.expr ? emitBounded(*e.expr, value, go)
                      : withProduce(value, go, [&] {
                          return std::expected<CellRef, CompileFailure>{
                              emitProduce(plumbing().nullCell)};
                        });
      });
  if (!value || !callDepth_) return value;
  return emitCut(*callDepth_, emitJump(*value));
}

// -- Variables
// ------------------------------------------------------------------

void Compiler::nameSlots(const std::vector<const Expr *> &code) {
  slots_.clear();
  for (const Expr *expr : code)
    eachAssignedName(*expr, [&](const std::string &name) {
      if (isGlobal(name) || slots_.contains(name)) return;
      const CellRef slot = core_.arena().makeCell();
      slots_.emplace(name, slot);
      slotRegisters_.insert(slot);
    });
}

CellRef Compiler::bindNames(const std::vector<const Expr *> &code,
                            CellRef next) {
  std::unordered_set<std::string> bound;
  for (const Expr *expr : code)
    eachAssignedName(*expr, [&](const std::string &name) {
      const auto slot = slots_.find(name);
      if (slot == slots_.end() || !bound.insert(name).second) return;
      // Until it is assigned here it is what it is outside: the value the
      // caller gave a parameter, or that of the program's variable.
      const CellRef text  = core_.arena().makeCell(variableName(name));
      const CellRef now   = core_.arena().makeCell();
      const CellRef named = core_.arena().makeCell();
      const CellRef read  = mintOp(OpcodeKind::Resolve, "VICON_NAME_NOW");
      const CellRef bind  = mintOp(OpcodeKind::Bind, "VICON_NAME");
      const CellRef keep  = mintOp(OpcodeKind::CopyCellRefs, "VICON_NAME_CELL");
      core_.bindInput(read, text);
      core_.bindOutput(read, now);
      core_.bindInput(bind, text);
      core_.bindInput(bind, now);
      core_.bindOutput(bind, named);
      core_.bindInput(keep, named);
      core_.bindOutput(keep, slot->second);
      spin(read, bind);
      spin(bind, keep);
      spin(keep, next);
      next = read;
    });
  return next;
}

std::expected<CellRef, CompileFailure> Compiler::emitScoped(
    const std::vector<const Expr *> &code,
    const std::function<std::expected<CellRef, CompileFailure>()> &emit) {
  const auto slots = std::exchange(slots_, {});
  const auto depth = std::exchange(callDepth_, std::nullopt);
  nameSlots(code);
  if (std::ranges::any_of(code,
                          [](const Expr *expr) { return endsItsCall(*expr); }))
    callDepth_ = core_.arena().makeCell();
  auto entry = emit();
  if (entry) entry = bindNames(code, *entry);
  if (entry && callDepth_) entry = emitDepth(*callDepth_, *entry);
  slots_     = slots;
  callDepth_ = depth;
  return entry;
}

CellRef Compiler::emitVariableSet(const CellRef slot, const CellRef value,
                                  const CellRef next, const bool stays) {
  const CellRef set = mintOp(OpcodeKind::Value, "VICON_ASSIGN");
  core_.bindInput(set, slot);
  core_.bindInput(set, plumbing().zero);
  core_.bindInput(set, plumbing().negOne);
  core_.bindInput(set, value);
  core_.bindInput(set, mintScalar(std::to_underlying(CopyOrigin::Keep) +
                                  (stays ? zigzag::vortex::copyStands : 0)));
  spin(set, next);
  return set;
}

} // namespace xanadu::vicon
