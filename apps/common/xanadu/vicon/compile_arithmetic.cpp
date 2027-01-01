/**
 * @file compile_arithmetic.cpp
 * @brief What Vicon's arithmetic asks beyond one opcode: a remainder that
 *        keeps its fraction, and a divisor or a step that may not be zero.
 *
 * The VM's Mod takes whole numbers and drops a fraction, which VPL's checks go
 * by, and its Div and Mod by zero answer 0.
 */
#include "common/xanadu/vicon/compiler.hpp"

#include <limits>

namespace xanadu::vicon {

using zigzag::CellRef;
using zigzag::vortex::OpcodeKind;

CellRef Compiler::emitRemainder(const CellRef left, const CellRef right,
                                const CellRef res, const CellRef whole,
                                const CellRef next) {
  auto &arena         = core_.arena();
  const CellRef zero  = plumbing().zero;
  const CellRef none  = arena.makeCell();
  const CellRef both  = arena.makeCell();
  const CellRef is    = arena.makeCell();
  const CellRef times = arena.makeCell();
  const CellRef taken = arena.makeCell();
  // A quotient of 2^53 or more has no fraction left to drop.
  constexpr double kMostTimes = 9007199254740992.0;
  std::optional<CellRef> first;
  std::optional<CellRef> last;
  const auto op = [&](const OpcodeKind kind, const std::string_view name,
                      const std::initializer_list<CellRef> inputs,
                      const std::initializer_list<CellRef> outputs) {
    const CellRef made = mintOp(kind, name);
    for (const CellRef input : inputs) core_.bindInput(made, input);
    for (const CellRef output : outputs) core_.bindOutput(made, output);
    if (last) spin(*last, made);
    if (!first) first = made;
    last = made;
  };
  // Nothing times a whole number is the whole number 0, which the fraction 0.0
  // is not equal to.
  op(OpcodeKind::Mul, "VICON_REMAINDER_KIND", {left, zero}, {none});
  op(OpcodeKind::Mul, "VICON_REMAINDER_KIND", {right, zero}, {both});
  op(OpcodeKind::Add, "VICON_REMAINDER_KIND", {none, both}, {both});
  op(OpcodeKind::Eq, "VICON_REMAINDER_KIND", {both, zero}, {is});
  op(OpcodeKind::Branch, "VICON_REMAINDER_WHOLE", {is, opref(whole)}, {});
  // left - right * (left / right, without its fraction): Mod by the largest
  // whole number leaves a number as it is but for its fraction.
  op(OpcodeKind::Div, "VICON_REMAINDER_TIMES", {left, right}, {times});
  op(OpcodeKind::Abs, "VICON_REMAINDER_SIZE", {times}, {none});
  op(OpcodeKind::Lt, "VICON_REMAINDER_SIZE",
     {none, arena.makeScalarCell(kMostTimes)}, {is});
  op(OpcodeKind::Assert, "VICON_REMAINDER_SIZE",
     {is, arena.makeCell("the left side of % is too many times the right one "
                         "for a remainder")},
     {});
  op(OpcodeKind::Mod, "VICON_REMAINDER_TIMES",
     {times, mintScalar(std::numeric_limits<std::int64_t>::max())}, {times});
  op(OpcodeKind::Mul, "VICON_REMAINDER_TAKEN", {right, times}, {taken});
  op(OpcodeKind::Sub, "VICON_REMAINDER", {left, taken}, {res});
  spin(*last, emitJump(next));
  return *first;
}

bool Compiler::isNonZero(const Expr &e) {
  const Expr *inner = &e;
  if (const auto *unary = std::get_if<EUnary>(&e.node);
      unary != nullptr && unary->op == EUnary::Op::Neg)
    inner = unary->operand.get();
  const auto *literal = std::get_if<ELiteral>(&inner->node);
  if (literal == nullptr) return false;
  return literal->kind == ELiteral::Kind::Int ? literal->intValue != 0
         : literal->kind == ELiteral::Kind::Real
             ? literal->realValue < 0 || literal->realValue > 0
             : false;
}

CellRef Compiler::emitNonZero(const CellRef cell,
                              const std::string_view message,
                              const CellRef next) {
  // By order, as Eq tells 0.0 and 0 apart.
  const CellRef below  = core_.arena().makeCell();
  const CellRef above  = core_.arena().makeCell();
  const CellRef either = core_.arena().makeCell();
  const CellRef less   = mintOp(OpcodeKind::Lt, "VICON_NONZERO_BELOW");
  const CellRef more   = mintOp(OpcodeKind::Gt, "VICON_NONZERO_ABOVE");
  const CellRef join   = mintOp(OpcodeKind::Or, "VICON_NONZERO");
  const CellRef check  = mintOp(OpcodeKind::Assert, "VICON_NONZERO_CHECK");
  core_.bindInput(less, cell);
  core_.bindInput(less, plumbing().zero);
  core_.bindOutput(less, below);
  core_.bindInput(more, cell);
  core_.bindInput(more, plumbing().zero);
  core_.bindOutput(more, above);
  core_.bindInput(join, below);
  core_.bindInput(join, above);
  core_.bindOutput(join, either);
  core_.bindInput(check, either);
  core_.bindInput(check, core_.arena().makeCell(std::string{message}));
  spin(less, more);
  spin(more, join);
  spin(join, check);
  spin(check, next);
  return less;
}

} // namespace xanadu::vicon
