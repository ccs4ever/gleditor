/**
 * @file lower_scalars.cpp
 * @brief Card L1: literals, variables, scalar operators, `if`, True/False.
 *
 * A scalar is one register: Int and Char an int64 cell, Float a double cell,
 * Bool a bool cell (which BranchFalseCell consumes directly), String a text
 * cell. Text cells carry ValueKind::None, so a string that looks like a number
 * ("3") is still text to the VM's Add and to read-back.
 */
#include <array>
#include <utility>

#include "common/xanadu/vlace/kernel.hpp"
#include "common/xanadu/vlace/run_vm.hpp"
#include "common/xanadu/vlace/tail_position.hpp"

namespace xanadu::vlace::lower {

namespace {

using zigzag::vortex::CellValue;
using zigzag::vortex::OpcodeKind;

/// Binary operators the VM evaluates with one opcode. `++` is Add on two text
/// operands; the type checker keeps the operand types apart.
constexpr std::array<std::pair<std::string_view, OpcodeKind>, 12> opcodeOf{{
    {"+", OpcodeKind::Add},
    {"-", OpcodeKind::Sub},
    {"*", OpcodeKind::Mul},
    {"/", OpcodeKind::Div},
    {"%", OpcodeKind::Mod},
    {"==", OpcodeKind::Eq},
    {"/=", OpcodeKind::Neq},
    {"<", OpcodeKind::Lt},
    {"<=", OpcodeKind::Lte},
    {">", OpcodeKind::Gt},
    {">=", OpcodeKind::Gte},
    {"++", OpcodeKind::Add},
}};

constexpr std::string_view andOp = "&&";
constexpr std::string_view orOp  = "||";

std::optional<OpcodeKind> opcodeFor(std::string_view op) {
  for (const auto &[name, kind] : opcodeOf) {
    if (name == op) return kind;
  }
  return std::nullopt;
}

/// `++` (string concatenation) and `+` (numeric addition) both lower to Add,
/// which the VM dispatches on its operands' variants. Type checking is the only
/// other guard, so with it off a literal operand of the wrong kind is refused
/// here. A non-literal operand would need a type-test opcode, which the VM does
/// not have; that case stays with the type checker.
std::optional<std::string> addOperandRefusal(std::string_view op,
                                             const EBinOp &e) {
  const auto literalKind =
      [](const Expr &operand) -> std::optional<LiteralKind> {
    if (const auto *lit = std::get_if<ELiteral>(&operand->node))
      return lit->lit.kind;
    return std::nullopt;
  };
  const std::array operands{literalKind(e.lhs), literalKind(e.rhs)};
  for (const auto kind : operands) {
    if (!kind) continue;
    if (op == "++" && *kind != LiteralKind::String)
      return "operator '++' concatenates Strings, not this literal";
    if (op == "+" && *kind == LiteralKind::String)
      return "operator '+' adds numbers, not a String literal";
  }
  return std::nullopt;
}

/// A value in weak head normal form: forced unless lowering already knows it.
Lowered<Operand> toWhnf(LowerContext &ctx, Operand operand,
                        SourceLocation loc) {
  if (operand.state == Evaluation::Whnf) return operand;
  return forceOperand(ctx, operand, loc); // L2
}

Lowered<Operand> lowerForced(LowerContext &ctx, const ExprNode &e) {
  auto operand = lowerExpr(ctx, e);
  if (!operand) return operand;
  return toWhnf(ctx, *operand, e.loc);
}

Operand emitBinary(LowerContext &ctx, OpcodeKind kind, Operand lhs, Operand rhs,
                   bool wraps = false) {
  const auto out = ctx.newRegister();
  const auto op  = ctx.emitOp(kind, "#vlace_binop");
  ctx.emitInput(op, lhs.cell);
  ctx.emitInput(op, rhs.cell);
  // A whole number that does not fit wraps around (spec §4.6).
  if (wraps) ctx.emitInput(op, ctx.emitConstant(CellValue{true}).cell);
  ctx.emitOutput(op, out.cell);
  return Operand(out.cell, Evaluation::Whnf);
}

/// `/` and `%` by zero are a run-time failure, never a silent 0 (spec §6.6, an
/// arithmetic fault). The divisor's kind is not known while lowering, and the
/// VM's Eq compares variants (3 == 3.0 is false), so both zero constants are
/// tested; a zero that matches either fails through an Assert in the graph.
void emitDivisorGuard(LowerContext &ctx, Operand divisor, SourceLocation loc) {
  const std::array zeros{CellValue{std::int64_t{0}}, CellValue{0.0}};
  for (const auto &zero : zeros) {
    const auto isZero =
        emitBinary(ctx, OpcodeKind::Eq, divisor, ctx.emitConstant(zero));
    const auto nonZero = ctx.mintLabel("#vlace_nonzero");
    ctx.branchIfFalse(isZero, nonZero);
    ctx.emitRuntimeFailure(CompileError::ArithFault, loc, "division by zero");
    ctx.placeLabel(nonZero);
  }
}

/// Fail at run time unless @p operand is exactly a Bool. With type checking
/// off nothing else stops a number, a string or a closure from reaching a
/// branch, and BranchFalseCell would then test the truthiness of whatever the
/// cell holds. Eq compares variants (an Int 1 or the String "true" is not the
/// Bool true; a closure root renders as text), so the pair of Eq tests accepts
/// only a Bool.
void emitBoolGuard(LowerContext &ctx, Operand operand, SourceLocation loc,
                   std::string_view message) {
  const auto isTrue  = emitBinary(ctx, OpcodeKind::Eq, operand,
                                  ctx.emitConstant(CellValue{true}));
  const auto isFalse = emitBinary(ctx, OpcodeKind::Eq, operand,
                                  ctx.emitConstant(CellValue{false}));
  const auto isBool  = emitBinary(ctx, OpcodeKind::Or, isTrue, isFalse);
  const auto bad     = ctx.mintLabel("#vlace_not_bool");
  const auto ok      = ctx.mintLabel("#vlace_is_bool");
  ctx.branchIfFalse(isBool, bad);
  ctx.jumpTo(ok);
  ctx.placeLabel(bad);
  ctx.emitRuntimeFailure(CompileError::TypeMismatch, loc, message);
  ctx.placeLabel(ok);
}

/// `lhs && rhs` and `lhs || rhs`: the right operand is lowered after a branch
/// that skips it when the left already decides, so its effects (a run-time
/// failure, a divergence) are never reached.
Lowered<Operand> lowerShortCircuit(LowerContext &ctx, const EBinOp &e,
                                   bool isAnd, SourceLocation loc) {
  const std::string message = "operator '" + e.op + "' needs a Bool";
  auto lhs                  = lowerForced(ctx, *e.lhs);
  if (!lhs) return lhs;
  emitBoolGuard(ctx, *lhs, loc, message);
  const auto result = ctx.newRegister();
  const auto done = ctx.mintLabel(isAnd ? "#vlace_and_done" : "#vlace_or_done");
  emitCopyReference(ctx, *lhs, result);
  if (isAnd) {
    ctx.branchIfFalse(*lhs, done);
  } else {
    // Skip the right operand when the left is true: branch on its negation.
    const auto negated = ctx.newRegister();
    const auto notOp   = ctx.emitOp(OpcodeKind::Not, "#vlace_not");
    ctx.emitInput(notOp, lhs->cell);
    ctx.emitOutput(notOp, negated.cell);
    ctx.branchIfFalse(negated, done);
  }
  auto rhs = lowerForced(ctx, *e.rhs);
  if (!rhs) return rhs;
  emitBoolGuard(ctx, *rhs, loc, message);
  emitCopyReference(ctx, *rhs, result);
  ctx.placeLabel(done);
  return Operand(result.cell, Evaluation::Whnf);
}

} // namespace

Lowered<Operand> lowerLiteral(LowerContext &ctx, const ELiteral &e,
                              SourceLocation) {
  switch (e.lit.kind) {
  case LiteralKind::Int:
  case LiteralKind::Char: // a Char is its code point, as it always was
    return ctx.emitConstant(CellValue{e.lit.intValue});
  case LiteralKind::Float:
    return ctx.emitConstant(CellValue{e.lit.floatValue});
  case LiteralKind::String:
    return ctx.emitConstant(CellValue{e.lit.textValue});
  }
  return ctx.emitConstant(CellValue{std::int64_t{0}});
}

Lowered<Operand> lowerVar(LowerContext &ctx, const EVar &e,
                          SourceLocation loc) {
  const auto hit = ctx.lookup(e.name);
  if (!hit) return resolveGlobalName(ctx, e.name, loc);
  if (hit->frameDepth > 0) {
    auto captured = captureOperand(ctx, *hit, loc); // L2
    if (!captured) return captured;
    return toWhnf(ctx, *captured, loc);
  }
  return toWhnf(ctx, hit->operand, loc);
}

Lowered<Operand> lowerBinOp(LowerContext &ctx, const EBinOp &e,
                            SourceLocation loc) {
  if (e.op == andOp) return lowerShortCircuit(ctx, e, true, loc);
  if (e.op == orOp) return lowerShortCircuit(ctx, e, false, loc);
  const auto kind = opcodeFor(e.op);
  if (!kind) {
    return fail(CompileError::UnexpectedToken,
                "unknown operator '" + e.op + "'", loc);
  }
  if (const auto refusal = addOperandRefusal(e.op, e)) {
    return fail(CompileError::TypeMismatch, *refusal, loc);
  }
  auto lhs = lowerForced(ctx, *e.lhs);
  if (!lhs) return lhs;
  auto rhs = lowerForced(ctx, *e.rhs);
  if (!rhs) return rhs;
  if (*kind == OpcodeKind::Div || *kind == OpcodeKind::Mod)
    emitDivisorGuard(ctx, *rhs, loc);
  const bool arithmetic =
      e.op == "+" || e.op == "-" || e.op == "*" || e.op == "/" || e.op == "%";
  return emitBinary(ctx, *kind, *lhs, *rhs, arithmetic);
}

/// Shared lowering of `if`: @p tail puts the `then` and `else` arms in tail
/// position (ext.tail-call, design §8.8), each lowered by lowerExprTail; an
/// arm that ends the frame (std::nullopt) is not copied into the join
/// register and does not jump to it. The join register and label are minted
/// only once an arm actually needs them, so an `if` whose every arm tail-ends
/// mints neither and reports std::nullopt itself.
Lowered<std::optional<Operand>> lowerIfCore(LowerContext &ctx, const EIf &e,
                                            SourceLocation loc, bool tail) {
  auto cond = lowerForced(ctx, *e.cond);
  if (!cond) return std::unexpected(cond.error());
  emitBoolGuard(ctx, *cond, loc, "'if' needs a Bool condition");
  const auto elseArm = ctx.mintLabel("#vlace_else");
  ctx.branchIfFalse(*cond, elseArm);

  std::optional<Operand> result;
  std::optional<zigzag::CellRef> done;
  const auto join = [&](Operand value) {
    if (!result) result = ctx.newRegister();
    emitCopyReference(ctx, value, *result);
    if (!done) done = ctx.mintLabel("#vlace_endif");
    ctx.jumpTo(*done);
  };

  if (tail) {
    auto thenValue = lowerExprTail(ctx, *e.then);
    if (!thenValue) return std::unexpected(thenValue.error());
    if (*thenValue) join(**thenValue);
  } else {
    auto thenValue = lowerForced(ctx, *e.then);
    if (!thenValue) return std::unexpected(thenValue.error());
    join(*thenValue);
  }

  ctx.placeLabel(elseArm);

  if (tail) {
    auto elseValue = lowerExprTail(ctx, *e.elze);
    if (!elseValue) return std::unexpected(elseValue.error());
    if (*elseValue) join(**elseValue);
  } else {
    auto elseValue = lowerForced(ctx, *e.elze);
    if (!elseValue) return std::unexpected(elseValue.error());
    join(*elseValue);
  }

  if (done) ctx.placeLabel(*done);
  if (!result) return std::optional<Operand>{std::nullopt};
  return std::optional<Operand>{Operand(result->cell, Evaluation::Whnf)};
}

Lowered<Operand> lowerIf(LowerContext &ctx, const EIf &e, SourceLocation loc) {
  auto outcome = lowerIfCore(ctx, e, loc, false);
  if (!outcome) return std::unexpected(outcome.error());
  // tail=false never ends the frame: the join register is always made.
  return **outcome;
}

Lowered<std::optional<Operand>> lowerIfTail(LowerContext &ctx, const EIf &e,
                                            SourceLocation loc) {
  return lowerIfCore(ctx, e, loc, true);
}

Lowered<Operand> lowerBoolCtor(LowerContext &ctx, bool value, SourceLocation) {
  return ctx.emitConstant(CellValue{value});
}

} // namespace xanadu::vlace::lower
