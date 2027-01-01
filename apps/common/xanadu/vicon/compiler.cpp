/**
 * @file compiler.cpp
 * @brief Lowers a vicon AST to inline Vortex opcode graphs
 *        (design/vicon-implementation.md).
 *
 * Emission contract: an expression's entry op is what a `Jump`/spin link or
 * `#Choice` altOp lands on; producing writes `plumbing().produceOut` and jumps
 * to `plumbing().produceCont`; exhaustion falls to a `#Fail`, which pops the
 * next outer choice point. The produce context travels through members because
 * the emit* signatures return only the fragment's entry op.
 *
 * VIcon resume-control values live in VM-owned Resume tokens, not arena cells.
 * Their references participate in ChoicePoint snapshots, while their scalar
 * values survive ArenaManifold release so a generator can count resumed
 * results without weakening data rollback.
 */
#include "common/xanadu/vicon/compiler.hpp"

#include <algorithm>
#include <functional>
#include <iterator>
#include <optional>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <variant>

#include "common/xanadu/vicon/ast_walk.hpp"
#include "common/xanadu/vicon/parser.hpp"
#include "common/xanadu/vortex/module_descriptor.hpp"
#include "common/xanadu/vortex/module_loader.hpp"
#include "common/xanadu/vortex/signed_call.hpp"
#include "gleditor/logging.hpp"

namespace xanadu::vicon {

using zigzag::CellRef;
using zigzag::vortex::CellValue;
using zigzag::vortex::CopyOrigin;
using zigzag::vortex::OpcodeKind;
namespace abi = zigzag::vortex::abi;

namespace {

std::unexpected<CompileFailure> fail(CompileError code, std::string detail,
                                     SourceLocation loc = {}) {
  return std::unexpected(
      CompileFailure{.code = code, .detail = std::move(detail), .loc = loc});
}

/// A parse refusal becomes the closest-named compile refusal.
CompileError mapParseError(ParseError code) {
  switch (code) {
  case ParseError::LexicalError:
    return CompileError::LexicalError;
  case ParseError::UnbalancedScan:
    return CompileError::UnbalancedScan;
  case ParseError::Unimplemented:
    return CompileError::UnsupportedConstruct;
  default:
    return CompileError::UnexpectedToken;
  }
}

/// Whether @p expr is the `_` that leaves an argument of a predicate open.
bool isOpenArgument(const Expr &expr) {
  const auto *name = std::get_if<EIdent>(&expr.node);
  return name != nullptr && name->name == abi::kOpenArgument;
}

void collectProcedureCalls(const Expr &expr, std::vector<std::string> &calls) {
  if (const auto *call = std::get_if<ECall>(&expr.node))
    calls.push_back(call->name);
  forEachChild(expr,
               [&](const Expr &child) { collectProcedureCalls(child, calls); });
}

std::optional<std::pair<std::string, SourceLocation>>
recursiveProcedure(const Program &program) {
  std::unordered_set<std::string> declared;
  for (const auto &decl : program.procedures) declared.insert(decl.name);
  // Reading a global may run its first value, so that counts as a call.
  std::unordered_set<std::string> globals;
  for (const auto &decl : program.globals) globals.insert(decl.name);

  std::unordered_map<std::string, std::vector<std::string>> graph;
  for (const auto &decl : program.procedures) {
    std::vector<std::string> calls;
    if (decl.body) collectProcedureCalls(*decl.body, calls);
    for (const auto &standard : decl.defaults)
      if (standard) collectProcedureCalls(*standard, calls);
    for (auto &name : calls) {
      if (name != "write" && declared.contains(name)) {
        graph[decl.name].push_back(std::move(name));
      }
    }
    const auto reads = [&](const std::string &name) {
      if (globals.contains(name) && !std::ranges::contains(decl.params, name))
        graph[decl.name].push_back(globalReader(name));
    };
    if (decl.body) eachReadName(*decl.body, reads);
    for (const auto &standard : decl.defaults)
      if (standard) eachReadName(*standard, reads);
  }
  for (const auto &decl : program.globals)
    if (decl.initial)
      eachReadName(*decl.initial, [&](const std::string &name) {
        if (globals.contains(name))
          graph[globalReader(decl.name)].push_back(globalReader(name));
        else if (declared.contains(name))
          graph[globalReader(decl.name)].push_back(name);
      });

  enum class Visit : std::uint8_t { Active, Complete };
  std::unordered_map<std::string, Visit> visits;
  std::function<bool(const std::string &)> hasCycle = [&](const auto &name) {
    if (const auto found = visits.find(name); found != visits.end()) {
      return found->second == Visit::Active;
    }
    visits.emplace(name, Visit::Active);
    for (const auto &callee : graph[name]) {
      if (hasCycle(callee)) return true;
    }
    visits[name] = Visit::Complete;
    return false;
  };
  for (const auto &decl : program.globals)
    if (hasCycle(globalReader(decl.name)))
      return std::pair{globalReader(decl.name), decl.loc};
  for (const auto &decl : program.procedures) {
    if (hasCycle(decl.name)) return std::pair{decl.name, decl.loc};
  }
  return std::nullopt;
}

} // namespace

Compiler::Compiler(zigzag::vortex::VortexCore &core,
                   zigzag::vortex::VortexVM &vm)
    : core_(core), vm_(vm), stdlib_(core, vm_) {
  if (&vm.core() != &core)
    throw std::invalid_argument("vicon: the compiler's VM runs another core");
}

// -- Emission helpers ---------------------------------------------------------

CellRef Compiler::mintOp(OpcodeKind kind, std::string_view label) {
  const CellRef op = vm_.mintOpcode(kind, label);
  minted_.push_back(op);
  return op;
}

CellRef Compiler::mintScalar(std::int64_t v) {
  return core_.arena().makeScalarCell(v);
}

/// A static Jump/Branch/Choice target is the opcode cell itself, so export
/// relocates it with the graph, and the return bridge's Call pushes a
/// reference too, so no cell reaches the VM as a number.
CellRef Compiler::opref(CellRef target) { return target; }

void Compiler::spin(CellRef from, CellRef to) {
  zigzag::expectWritten(
      core_.arena().link(from, core_.dims().spin, zigzag::DimVector::POS, to));
}

CellRef Compiler::emitProduce(CellRef srcCell, const CopyOrigin origin) {
  // Value out := src (whole-content write), then Jump to the op the current
  // continuation names. Landing on plumbing().haltOp suspends; landing on
  // another fragment continues inline.
  CellRef prod = mintOp(OpcodeKind::Value, "VICON_PRODUCE");
  CellRef susp = mintOp(OpcodeKind::Jump, "VICON_SUSPEND");
  spin(prod, susp);
  core_.bindInput(prod, plumbing().produceOut);
  core_.bindInput(prod, plumbing().zero);
  core_.bindInput(prod, plumbing().negOne);
  core_.bindInput(prod, srcCell);
  // A program that neither calls a module nor is one has nobody to pass a
  // copy on to.
  if (exports_ || !imports_.empty())
    core_.bindInput(prod, origin == CopyOrigin::Keep
                              ? plumbing().one
                              : mintScalar(std::to_underlying(origin)));
  core_.bindInput(susp, opref(plumbing().produceCont));
  return prod;
}

CellRef Compiler::emitHandOver(const CellRef srcCell) {
  // As emitProduce, but the slot comes to name the cell itself.
  const CellRef give = mintOp(OpcodeKind::CopyCellRefs, "VICON_HAND_OVER");
  const CellRef susp = mintOp(OpcodeKind::Jump, "VICON_SUSPEND");
  spin(give, susp);
  core_.bindInput(give, srcCell);
  core_.bindOutput(give, plumbing().produceOut);
  core_.bindInput(susp, opref(plumbing().produceCont));
  return give;
}

std::expected<CellRef, CompileFailure>
Compiler::emitInto(const Expr &e, CellRef out, CellRef cont) {
  const CellRef saveOut  = plumbing().produceOut;
  const CellRef saveCont = plumbing().produceCont;
  plumbing().produceOut  = out;
  plumbing().produceCont = cont;
  auto res               = emitExpr(e);
  plumbing().produceOut  = saveOut;
  plumbing().produceCont = saveCont;
  return res;
}

/// Bounded positions (operands of `to`, a `\n` count, call arguments,
/// non-final sequence elements) compose structurally: the operand's produce
/// writes `resultCell` and jumps to `contOp`, and its exhaustion propagates
/// to the next outer choice point. See the file-top deviation note.
std::expected<CellRef, CompileFailure>
Compiler::emitBounded(const Expr &e, CellRef resultCell, CellRef contOp) {
  return emitInto(e, resultCell, contOp);
}

Compiler::Barrier Compiler::openBarrier(const CellRef next) {
  if (imports_.empty()) return {.entry = next, .depth = std::nullopt};
  const CellRef depth = core_.arena().makeCell();
  const CellRef read  = mintOp(OpcodeKind::ChoiceDepth, "VICON_BOUND_DEPTH");
  core_.bindOutput(read, depth);
  spin(read, next);
  return {.entry = read, .depth = depth};
}

CellRef Compiler::closeBarrier(const Barrier &barrier, const CellRef next) {
  if (!barrier.depth) return next;
  const CellRef cut = mintOp(OpcodeKind::Cut, "VICON_BOUND_CUT");
  core_.bindInput(cut, *barrier.depth);
  spin(cut, next);
  return cut;
}

CellRef Compiler::guardedAlt(CellRef alt) {
  // Every resume path inside a limited `e` checks each active kill flag
  // first: Branch kill -> KILL, else fall through to the real altOp.
  for (const auto &[flag, killOp] : killGuards_) {
    CellRef gate = mintOp(OpcodeKind::Branch, "VICON_KILLGATE");
    core_.bindInput(gate, flag);
    core_.bindInput(gate, opref(killOp));
    spin(gate, alt);
    alt = gate;
  }
  return alt;
}

std::expected<CellRef, CompileFailure>
Compiler::emitSequence(const std::vector<ExprPtr> &exprs) {
  if (exprs.empty()) {
    return mintOp(OpcodeKind::Fail, "VICON_SEQ_EMPTY");
  }
  // Emit right-to-left so each earlier expression's produce continuation is
  // the next expression's entry.
  auto next =
      emitInto(*exprs.back(), plumbing().produceOut, plumbing().produceCont);
  if (!next) {
    return next;
  }
  for (std::size_t i = exprs.size() - 1; i-- > 0;) {
    next = emitBounded(*exprs[i], plumbing().scratchCell, *next);
    if (!next) {
      return next;
    }
  }
  return next;
}

CellRef Compiler::emitJump(const CellRef to) {
  const CellRef jump = mintOp(OpcodeKind::Jump, "VICON_JUMP");
  core_.bindInput(jump, opref(to));
  return jump;
}

// -- Leaf fragments -----------------------------------------------------------

std::expected<CellRef, CompileFailure>
Compiler::emitLiteral(const ELiteral &l) {
  const auto mint = [&]() -> CellRef {
    switch (l.kind) {
    case ELiteral::Kind::Int:
      return mintScalar(l.intValue);
    case ELiteral::Kind::Real:
      return core_.arena().makeScalarCell(l.realValue);
    case ELiteral::Kind::Str:
    case ELiteral::Kind::Cset:
      // I2 has no cset representation; the text rides along as a string.
      return core_.arena().makeCell(l.text);
    }
    throw std::logic_error("unknown vicon literal kind");
  };
  return emitProduce(mint());
}

std::expected<CellRef, CompileFailure> Compiler::emitExpr(const Expr &e) {
  return std::visit(
      [&](const auto &n) -> std::expected<CellRef, CompileFailure> {
        using T = std::decay_t<decltype(n)>;

        if constexpr (std::is_same_v<T, ELiteral>) {
          return emitLiteral(n);
        } else if constexpr (std::is_same_v<T, EIdent>) {
          if (namesFunction(n.name))
            return emitFunctionValue(n.name, nullptr, e.loc);
          // Resolve the newest binding of the name in the cursor's scope.
          if (const auto held = heldName(n.name))
            return emitEnsured(n.name, emitDeliver(*held));
          CellRef tmp = core_.arena().makeCell();
          CellRef res = mintOp(OpcodeKind::Resolve, "VICON_IDENT");
          core_.bindInput(res, core_.arena().makeCell(variableName(n.name)));
          core_.bindOutput(res, tmp);
          spin(res, emitDeliver(tmp));
          return res;
        } else if constexpr (std::is_same_v<T, EKeyword>) {
          if (n.name == "null") {
            return emitProduce(plumbing().nullCell);
          }
          if (n.name == "fail") {
            return mintOp(OpcodeKind::Fail, "VICON_KEYFAIL");
          }
          return fail(CompileError::UnsupportedConstruct,
                      "&" + n.name + " is not supported in iteration 2", e.loc);
        } else if constexpr (std::is_same_v<T, EUnary>) {
          if (n.op == EUnary::Op::Bang) return emitElements(n);
          if (n.op != EUnary::Op::Neg) {
            // `not e` needs genuine produce-vs-fail commit, which trailed
            // cells cannot express inline (see the deviation note).
            return fail(CompileError::UnsupportedConstruct,
                        "unary operator is not supported in iteration 2",
                        e.loc);
          }
          CellRef in                = core_.arena().makeCell();
          CellRef res               = core_.arena().makeCell();
          CellRef neg               = mintOp(OpcodeKind::Neg, "VICON_NEG");
          const auto [value, entry] = emitLook(*n.operand, in, neg);
          core_.bindInput(neg, value);
          core_.bindOutput(neg, res);
          spin(neg, emitProduce(res));
          return emitBounded(*n.operand, in, entry);
        } else if constexpr (std::is_same_v<T, EBinary>) {
          if (n.op == EBinary::Op::Scan) {
            return emitScan(n);
          }
          return emitBinary(n);
        } else if constexpr (std::is_same_v<T, EAlternation>) {
          return emitAlternation(n);
        } else if constexpr (std::is_same_v<T, ETo>) {
          return emitTo(n);
        } else if constexpr (std::is_same_v<T, ELimit>) {
          return emitLimit(n);
        } else if constexpr (std::is_same_v<T, ECall>) {
          return emitCall(n, e.loc);
        } else if constexpr (std::is_same_v<T, EDelay>) {
          return emitDelay(*n.expr, e.loc);
        } else if constexpr (std::is_same_v<T, ESequence>) {
          return emitSequence(n.exprs);
        } else if constexpr (std::is_same_v<T, EIf>) {
          return emitIf(n);
        } else if constexpr (std::is_same_v<T, EEvery>) {
          return emitEvery(n);
        } else if constexpr (std::is_same_v<T, EWhile>) {
          return emitWhile(n);
        } else if constexpr (std::is_same_v<T, EUntil>) {
          return emitUntil(n);
        } else if constexpr (std::is_same_v<T, EFail>) {
          return mintOp(OpcodeKind::Fail, "VICON_FAIL");
        } else if constexpr (std::is_same_v<T, EReturn>) {
          // Inside a procedure a return produces through the shared return
          // bridge; at top level it is just the expression.
          if (procRes_) {
            if (nullptr == n.expr) {
              // Bare `return` yields &null to the caller.
              CellRef p = mintOp(OpcodeKind::Value, "VICON_RET_NULL");
              CellRef j = mintOp(OpcodeKind::Jump, "VICON_RET_J");
              core_.bindInput(p, *procRes_);
              core_.bindInput(p, plumbing().zero);
              core_.bindInput(p, plumbing().negOne);
              core_.bindInput(p, plumbing().nullCell);
              core_.bindInput(j, opref(plumbing().retResolve));
              spin(p, j);
              return p;
            }
            return emitInto(*n.expr, *procRes_, plumbing().retResolve);
          }
          return nullptr == n.expr ? emitProduce(plumbing().nullCell)
                                   : emitExpr(*n.expr);
        } else if constexpr (std::is_same_v<T, EBreak>) {
          return fail(loopStack_.empty() ? CompileError::BreakOutsideLoop
                                         : CompileError::UnsupportedConstruct,
                      "break is iteration 4", e.loc);
        } else if constexpr (std::is_same_v<T, ENext>) {
          return fail(loopStack_.empty() ? CompileError::NextOutsideLoop
                                         : CompileError::UnsupportedConstruct,
                      "next is iteration 4", e.loc);
        } else {
          // ESubscript, ESlice, ESuspend, ERepeat, ECase.
          return fail(CompileError::UnsupportedConstruct,
                      "construct is scheduled for a later iteration", e.loc);
        }
      },
      e.node);
}

// -- Operators ----------------------------------------------------------------

std::expected<CellRef, CompileFailure> Compiler::emitBinary(const EBinary &b) {
  const CellRef lC  = core_.arena().makeCell();
  const CellRef rC  = core_.arena().makeCell();
  const CellRef res = core_.arena().makeCell();

  // An operator looks at its operands, so a lazy one is evaluated first.
  const auto operands = [&](const CellRef op) -> CellRef {
    const auto [right, afterLeft] = emitLook(*b.right, rC, op);
    const auto [left, entry]      = emitLook(*b.left, lC, afterLeft);
    core_.bindInput(op, left);
    core_.bindInput(op, right);
    return entry;
  };
  auto arithEntry = [&](OpcodeKind kind) -> CellRef {
    CellRef op          = mintOp(kind, "VICON_BIN");
    const CellRef entry = operands(op);
    core_.bindOutput(op, res);
    spin(op, emitProduce(res));
    return entry;
  };
  // Dividing by zero is a mistake in the program, which the VM's Div and Mod
  // answer 0 for.
  auto divideEntry = [&](OpcodeKind kind) -> CellRef {
    const CellRef op              = mintOp(kind, "VICON_BIN");
    const CellRef out             = emitProduce(res);
    const CellRef guard           = mintOp(OpcodeKind::Nop, "VICON_DIVISOR");
    const auto [right, afterLeft] = emitLook(*b.right, rC, guard);
    const auto [left, entry]      = emitLook(*b.left, lC, afterLeft);
    const CellRef divide =
        kind == OpcodeKind::Mod ? emitRemainder(left, right, res, op, out) : op;
    spin(guard, isNonZero(*b.right)
                    ? divide
                    : emitNonZero(right, "division by zero", divide));
    core_.bindInput(op, left);
    core_.bindInput(op, right);
    core_.bindOutput(op, res);
    spin(op, out);
    return entry;
  };
  // Each side goes as its text, a number too.
  auto joinEntry = [&]() -> CellRef {
    const CellRef join            = mintOp(OpcodeKind::Add, "VICON_JOIN");
    const CellRef first           = mintOp(OpcodeKind::Nop, "VICON_JOIN_TEXTS");
    const auto [right, afterLeft] = emitLook(*b.right, rC, first);
    const auto [left, entry]      = emitLook(*b.left, lC, afterLeft);
    CellRef last                  = first;
    for (const auto &[side, value] :
         {std::pair{b.left.get(), left}, std::pair{b.right.get(), right}}) {
      const auto *literal = std::get_if<ELiteral>(&side->node);
      if (literal != nullptr && (literal->kind == ELiteral::Kind::Str ||
                                 literal->kind == ELiteral::Kind::Cset)) {
        core_.bindInput(join, value);
        continue;
      }
      const CellRef text = core_.arena().makeCell();
      const CellRef read = mintOp(OpcodeKind::ScalarToText, "VICON_TEXT");
      core_.bindInput(read, value);
      core_.bindOutput(read, text);
      core_.bindInput(join, text);
      spin(last, read);
      last = read;
    }
    spin(last, join);
    core_.bindOutput(join, res);
    spin(join, emitProduce(res));
    return entry;
  };
  auto cmpEntry = [&](OpcodeKind kind) -> CellRef {
    // A comparison is a generator of its right operand: produce rC when the
    // test holds, else fall to #Fail (no booleans in the language).
    CellRef cmp         = mintOp(kind, "VICON_CMP");
    CellRef br          = mintOp(OpcodeKind::Branch, "VICON_CMP_BR");
    CellRef dead        = mintOp(OpcodeKind::Fail, "VICON_CMP_FAIL");
    CellRef t           = core_.arena().makeCell();
    CellRef prodE       = mayHold(*b.right) ? emitDeliver(rC) : emitProduce(rC);
    const CellRef entry = operands(cmp);
    core_.bindOutput(cmp, t);
    core_.bindInput(br, t);
    core_.bindInput(br, opref(prodE));
    spin(cmp, br);
    spin(br, dead);
    spin(dead, prodE);
    return entry;
  };

  std::optional<CellRef> opEntry;
  switch (b.op) {
  case EBinary::Op::Add:
    opEntry = arithEntry(OpcodeKind::Add);
    break;
  case EBinary::Op::Concat:
    opEntry = joinEntry();
    break;
  case EBinary::Op::Sub:
    opEntry = arithEntry(OpcodeKind::Sub);
    break;
  case EBinary::Op::Mul:
    opEntry = arithEntry(OpcodeKind::Mul);
    break;
  case EBinary::Op::Div:
    opEntry = divideEntry(OpcodeKind::Div);
    break;
  case EBinary::Op::Mod:
    opEntry = divideEntry(OpcodeKind::Mod);
    break;
  case EBinary::Op::Lt:
  case EBinary::Op::StrLt:
    opEntry = cmpEntry(OpcodeKind::Lt);
    break;
  case EBinary::Op::Le:
  case EBinary::Op::StrLe:
    opEntry = cmpEntry(OpcodeKind::Lte);
    break;
  case EBinary::Op::Eq:
  case EBinary::Op::StrEq:
    opEntry = cmpEntry(OpcodeKind::Eq);
    break;
  case EBinary::Op::Ne:
  case EBinary::Op::StrNe:
    opEntry = cmpEntry(OpcodeKind::Neq);
    break;
  case EBinary::Op::Gt:
  case EBinary::Op::StrGt:
    opEntry = cmpEntry(OpcodeKind::Gt);
    break;
  case EBinary::Op::Ge:
  case EBinary::Op::StrGe:
    opEntry = cmpEntry(OpcodeKind::Gte);
    break;
  case EBinary::Op::Assign:
  case EBinary::Op::RevAssign: {
    // Both spellings emit a Bind: a fresh binding shadows the name on the
    // cursor's +d.vars rank. `:=` cannot skip the trail in this VM, so for
    // I2 both forms revert on backtrack like `<-` (spec calls that out).
    // The left side is the target *name* — it is never run as an
    // expression; only the rhs is evaluated and then bound.
    const auto *id = std::get_if<EIdent>(&b.left->node);
    if (nullptr == id) {
      return fail(CompileError::UnexpectedToken,
                  "assignment target must be an identifier", b.left->loc);
    }
    // Inside a delayed expression a name is that expression's own.
    if (const auto held = heldName(id->name))
      return emitBounded(
          *b.right, res,
          emitHeldSet(*held, res, emitSettled(id->name, emitDeliver(res))));
    CellRef bind = mintOp(OpcodeKind::Bind, "VICON_ASSIGN");
    core_.bindInput(bind, core_.arena().makeCell(variableName(id->name)));
    core_.bindInput(bind, res);
    spin(bind, emitDeliver(res));
    return emitBounded(*b.right, res, bind);
  }
  case EBinary::Op::Pow:
    return fail(CompileError::UnsupportedConstruct,
                "^ has no opcode; use * for now", {});
  default:
    return fail(CompileError::UnsupportedConstruct,
                "binary operator is not supported in iteration 2", {});
  }

  // Left produces into lC and falls into the right operand; right produces
  // into rC and lands on the operator op. LIFO resumption varies the right
  // operand fastest, which is Icon's ordering.
  auto rEntry = emitBounded(*b.right, rC, *opEntry);
  if (!rEntry) {
    return rEntry;
  }
  return emitBounded(*b.left, lC, *rEntry);
}

// -- Generators ---------------------------------------------------------------

std::expected<CellRef, CompileFailure>
Compiler::emitAlternation(const EAlternation &alt) {
  // Choice ALT then fall through to e1; e1's exhaustion pops the frame and
  // lands on e2.
  auto e2 =
      emitInto(*alt.second, plumbing().produceOut, plumbing().produceCont);
  if (!e2) {
    return e2;
  }
  auto e1 = emitInto(*alt.first, plumbing().produceOut, plumbing().produceCont);
  if (!e1) {
    return e1;
  }
  CellRef entry = mintOp(OpcodeKind::Choice, "VICON_ALT");
  core_.bindInput(entry, opref(guardedAlt(*e2)));
  spin(entry, *e1);
  return entry;
}

std::expected<CellRef, CompileFailure> Compiler::emitTo(const ETo &to) {
  const CellRef loIn = core_.arena().makeCell();
  const CellRef hiIn = core_.arena().makeCell();
  const CellRef byIn = core_.arena().makeCell();
  const CellRef cur  = core_.arena().makeCell();
  const CellRef dir  = core_.arena().makeCell();
  const CellRef t    = core_.arena().makeCell();
  const CellRef ok   = core_.arena().makeCell();

  // The retry idiom, with the bound test ahead of every produce so
  // `5 to 3` produces nothing. `init` runs before the first #Choice so a
  // resume's release() cannot revert it.
  CellRef init  = mintOp(OpcodeKind::Add, "VICON_TO_INIT");
  CellRef dirT  = mintOp(OpcodeKind::Gte, "VICON_TO_DIR");
  CellRef dirBr = mintOp(OpcodeKind::Branch, "VICON_TO_DIRBR");
  CellRef negT  = mintOp(OpcodeKind::Lt, "VICON_TO_NEG");
  CellRef join  = mintOp(OpcodeKind::Jump, "VICON_TO_JOIN");
  CellRef posT  = mintOp(OpcodeKind::Lt, "VICON_TO_POS");
  CellRef test  = mintOp(OpcodeKind::Not, "VICON_TO_TEST");
  CellRef okBr  = mintOp(OpcodeKind::Branch, "VICON_TO_OKBR");
  CellRef dead  = mintOp(OpcodeKind::Fail, "VICON_TO_FAIL");
  CellRef push  = mintOp(OpcodeKind::Choice, "VICON_TO_CHOICE");
  CellRef step  = mintOp(OpcodeKind::Add, "VICON_TO_STEP");
  CellRef jHead = mintOp(OpcodeKind::Jump, "VICON_TO_HEAD");
  CellRef prodE = emitProduce(cur);

  // Bounds evaluate in order lo, hi, by, each producing into its operand
  // cell and falling into the next stage; then the ops look at them.
  auto byLook = std::pair{plumbing().one, init};
  if (to.by) {
    const CellRef start = mintOp(OpcodeKind::Nop, "VICON_TO_BY");
    byLook              = emitLook(*to.by, byIn, start);
    spin(start, isNonZero(*to.by)
                    ? init
                    : emitNonZero(byLook.first, "to by 0 never ends", init));
  }
  const auto [byC, byEntry] = byLook;
  const auto [hiC, hiEntry] = emitLook(*to.hi, hiIn, byEntry);
  const auto [loC, looked]  = emitLook(*to.lo, loIn, hiEntry);

  spin(init, dirT);
  spin(dirT, dirBr);
  spin(dirBr, negT);
  spin(negT, join);
  spin(join, posT);
  spin(posT, test);
  spin(test, okBr);
  spin(okBr, dead);
  spin(dead, push);
  spin(push, prodE);
  spin(step, jHead);

  core_.bindInput(init, loC);
  core_.bindInput(init, plumbing().zero);
  core_.bindOutput(init, cur);
  // dir := (step >= 0): the bound check differs per walking direction.
  core_.bindInput(dirT, byC);
  core_.bindInput(dirT, plumbing().zero);
  core_.bindOutput(dirT, dir);
  core_.bindInput(dirBr, dir);
  core_.bindInput(dirBr, opref(posT));
  // Descending: exhausted once cur < hi. Ascending: once hi < cur.
  core_.bindInput(negT, cur);
  core_.bindInput(negT, hiC);
  core_.bindOutput(negT, t);
  core_.bindInput(join, opref(test));
  core_.bindInput(posT, hiC);
  core_.bindInput(posT, cur);
  core_.bindOutput(posT, t);
  core_.bindInput(test, t);
  core_.bindOutput(test, ok);
  core_.bindInput(okBr, ok);
  core_.bindInput(okBr, opref(push));
  core_.bindInput(push, opref(guardedAlt(step)));
  core_.bindInput(step, cur);
  core_.bindInput(step, byC);
  core_.bindOutput(step, cur);
  core_.bindInput(jHead, opref(dirT));

  auto entry = std::expected<CellRef, CompileFailure>{looked};
  if (to.by) entry = emitBounded(*to.by, byIn, *entry);
  if (!entry) return entry;
  entry = emitBounded(*to.hi, hiIn, *entry);
  if (!entry) return entry;
  return emitBounded(*to.lo, loIn, *entry);
}

std::expected<CellRef, CompileFailure> Compiler::emitLimit(const ELimit &lim) {
  const CellRef nIn     = core_.arena().makeCell();
  const CellRef cnt     = core_.arena().makeCell();
  const CellRef kill    = core_.arena().makeCell();
  const CellRef eRes    = core_.arena().makeCell();
  const CellRef cntNext = core_.arena().makeCell();
  const CellRef t       = core_.arena().makeCell();
  const CellRef starts  = core_.arena().makeCell();

  CellRef entry   = mintOp(OpcodeKind::Choice, "VICON_LIMIT");
  CellRef initCnt = mintOp(OpcodeKind::ResumeInit, "VICON_LIMIT_INIT");
  CellRef initK   = mintOp(OpcodeKind::ResumeInit, "VICON_LIMIT_KILLCLR");
  CellRef startT  = mintOp(OpcodeKind::Gt, "VICON_LIMIT_START");
  CellRef startBr = mintOp(OpcodeKind::Branch, "VICON_LIMIT_STARTBR");
  CellRef startNo = mintOp(OpcodeKind::Fail, "VICON_LIMIT_EMPTY");
  CellRef gate    = mintOp(OpcodeKind::Sub, "VICON_LIMIT_GATE");
  CellRef setCnt  = mintOp(OpcodeKind::ResumeSet, "VICON_LIMIT_SETCOUNT");
  CellRef cntT    = mintOp(OpcodeKind::Lte, "VICON_LIMIT_CNT");
  CellRef killBr  = mintOp(OpcodeKind::Branch, "VICON_LIMIT_KILLBR");
  CellRef delivJ  = mintOp(OpcodeKind::Jump, "VICON_LIMIT_DELIVJ");
  CellRef setKill = mintOp(OpcodeKind::ResumeSet, "VICON_LIMIT_KILLSET");
  CellRef killOp  = mintOp(OpcodeKind::Fail, "VICON_LIMIT_KILL");
  CellRef exit    = mintOp(OpcodeKind::Fail, "VICON_LIMIT_EXIT");

  // e's produce continuation is the gate; every resume path emitted inside
  // e is poisoned by the kill flag while this site is on the stack.
  killGuards_.push_back({kill, killOp});
  auto eEntry = emitInto(*lim.expr, eRes, gate);
  killGuards_.pop_back();
  if (!eEntry) {
    return eEntry;
  }

  const Barrier barrier   = openBarrier(entry);
  const auto [nC, looked] = emitLook(*lim.count, nIn, barrier.entry);

  CellRef delivE = mayHold(*lim.expr) ? emitDeliver(eRes) : emitProduce(eRes);

  spin(entry, initCnt);
  spin(initCnt, initK);
  spin(initK, startT);
  spin(startT, startBr);
  spin(startBr, startNo);
  spin(startNo, *eEntry);
  spin(gate, setCnt);
  spin(cntT, killBr);
  spin(killBr, delivJ);
  spin(delivJ, setKill);
  // The last result: what else e could give is given up here, since an
  // imported generator's choices are not behind the kill flag.
  spin(setKill, closeBarrier(barrier, delivE));
  spin(setCnt, cntT);

  core_.bindInput(entry, opref(guardedAlt(exit)));
  core_.bindInput(initCnt, nC);
  core_.bindOutput(initCnt, cnt);
  core_.bindInput(initK, plumbing().zero);
  core_.bindOutput(initK, kill);
  core_.bindInput(startT, nC);
  core_.bindInput(startT, plumbing().zero);
  core_.bindOutput(startT, starts);
  core_.bindInput(startBr, starts);
  core_.bindInput(startBr, opref(*eEntry));
  core_.bindInput(gate, cnt);
  core_.bindInput(gate, plumbing().one);
  core_.bindOutput(gate, cntNext);
  core_.bindInput(setCnt, cnt);
  core_.bindInput(setCnt, cntNext);
  core_.bindInput(cntT, cnt);
  core_.bindInput(cntT, plumbing().zero);
  core_.bindOutput(cntT, t);
  core_.bindInput(killBr, t);
  core_.bindInput(killBr, opref(setKill));
  core_.bindInput(delivJ, opref(delivE));
  core_.bindInput(setKill, kill);
  core_.bindInput(setKill, plumbing().one);

  return emitBounded(*lim.count, nIn, looked);
}

std::expected<CellRef, CompileFailure> Compiler::emitScan(const EBinary &) {
  return fail(CompileError::UnsupportedConstruct,
              "string scanning ? is iteration 3", {});
}

// -- Control structures
// ---------------------------------------------------------

std::expected<CellRef, CompileFailure> Compiler::emitIf(const EIf &e) {
  // The catch frame's alt lands on the guard: once the condition has
  // produced, the resume token kills a stale else alternative. Re-entry
  // initializes a fresh token for this activation.
  const CellRef taken = core_.arena().makeCell();
  CellRef init        = mintOp(OpcodeKind::ResumeInit, "VICON_IF_INIT");
  CellRef dead        = mintOp(OpcodeKind::Fail, "VICON_IF_DEAD");
  CellRef guard       = mintOp(OpcodeKind::Branch, "VICON_IF_GUARD");
  CellRef entry       = mintOp(OpcodeKind::Choice, "VICON_IF");
  CellRef setT        = mintOp(OpcodeKind::ResumeSet, "VICON_IF_TAKEN");
  CellRef setJ        = mintOp(OpcodeKind::Jump, "VICON_IF_TAKENJ");

  auto elseE = e.elseBranch ? emitInto(*e.elseBranch, plumbing().produceOut,
                                       plumbing().produceCont)
                            : std::expected<CellRef, CompileFailure>{dead};
  if (!elseE) {
    return elseE;
  }
  auto thenE =
      emitInto(*e.thenBranch, plumbing().produceOut, plumbing().produceCont);
  if (!thenE) {
    return thenE;
  }
  killGuards_.push_back({taken, dead});
  auto cond = emitBounded(*e.cond, plumbing().scratchCell, setT);
  killGuards_.pop_back();
  if (!cond) {
    return cond;
  }

  const Barrier barrier = openBarrier(entry);
  spin(init, barrier.entry);
  spin(entry, *cond);
  spin(guard, *elseE);
  spin(setT, closeBarrier(barrier, setJ));

  core_.bindInput(init, plumbing().zero);
  core_.bindOutput(init, taken);
  core_.bindInput(entry, opref(guardedAlt(guard)));
  core_.bindInput(guard, taken);
  core_.bindInput(guard, opref(dead));
  core_.bindInput(setT, taken);
  core_.bindInput(setT, plumbing().one);
  core_.bindInput(setJ, opref(*thenE));
  return init;
}

std::expected<CellRef, CompileFailure> Compiler::emitEvery(const EEvery &e) {
  // Choice DONE then drive the generator: each produce runs the body, whose
  // own produces land on #Fail and drain LIFO into the generator's frames.
  const CellRef drain = mintOp(OpcodeKind::Fail, "VICON_EVERY_DRAIN");
  auto body           = nullptr == e.body
                            ? std::expected<CellRef, CompileFailure>{drain}
                            : emitInto(*e.body, plumbing().scratchCell, drain);
  if (!body) {
    return body;
  }
  auto gen = emitInto(*e.gen, plumbing().scratchCell, *body);
  if (!gen) {
    return gen;
  }
  const CellRef done  = emitProduce(plumbing().nullCell);
  const CellRef entry = mintOp(OpcodeKind::Choice, "VICON_EVERY");
  core_.bindInput(entry, opref(guardedAlt(done)));
  spin(entry, *gen);
  return entry;
}

std::expected<CellRef, CompileFailure> Compiler::emitWhile(const EWhile &e) {
  // Choice DONE then evaluate the condition; each produce runs the body and
  // jumps back to re-enter the condition fresh. The body is consumed — its
  // produce is a side effect that loops, never a result of the `while`.
  const CellRef loop = mintOp(OpcodeKind::Jump, "VICON_WHILE_LOOP");
  auto body          = nullptr == e.body
                           ? std::expected<CellRef, CompileFailure>{loop}
                           : emitInto(*e.body, plumbing().scratchCell, loop);
  if (!body) {
    return body;
  }
  auto cond = emitBounded(*e.cond, plumbing().scratchCell, *body);
  if (!cond) {
    return cond;
  }
  const CellRef done  = emitProduce(plumbing().nullCell);
  const CellRef entry = mintOp(OpcodeKind::Choice, "VICON_WHILE");
  core_.bindInput(entry, opref(guardedAlt(done)));
  core_.bindInput(loop, opref(*cond));
  spin(entry, *cond);
  return entry;
}

std::expected<CellRef, CompileFailure> Compiler::emitUntil(const EUntil &e) {
  // `until e1 do e2`: loop condition is evaluated at each iteration.
  // When e1 fails, #Fail pops to body and loops back.
  // When e1 succeeds, it cuts the loop choice point and finishes with &null.
  // The barrier is the depth read once at loop entry, so the cut removes the
  // loop's own choices and nothing an enclosing generator or call pushed.
  const CellRef entryDepth = core_.arena().makeCell();
  const CellRef readDepth =
      mintOp(OpcodeKind::ChoiceDepth, "VICON_UNTIL_DEPTH");
  core_.bindOutput(readDepth, entryDepth);
  CellRef loopHead = mintOp(OpcodeKind::Choice, "VICON_UNTIL_HEAD");
  CellRef cutOp    = mintOp(OpcodeKind::Cut, "VICON_UNTIL_CUT");
  core_.bindInput(cutOp, entryDepth);
  CellRef loopBack    = mintOp(OpcodeKind::Jump, "VICON_UNTIL_LOOP");
  const CellRef prodE = emitProduce(plumbing().nullCell);

  auto body = nullptr == e.body
                  ? std::expected<CellRef, CompileFailure>{loopBack}
                  : emitInto(*e.body, plumbing().scratchCell, loopBack);
  if (!body) {
    return body;
  }

  auto cond = emitBounded(*e.cond, plumbing().scratchCell, cutOp);
  if (!cond) {
    return cond;
  }

  // loopBack reaches loopHead by its Jump operand; a spin link too would take
  // loopHead's one -spin neighbor from readDepth.
  spin(readDepth, loopHead);
  spin(loopHead, *cond);
  spin(cutOp, prodE);

  core_.bindInput(loopHead, opref(guardedAlt(*body)));
  core_.bindInput(loopBack, opref(loopHead));

  return readDepth;
}

// -- Calls
// ----------------------------------------------------------------------

std::expected<CellRef, CompileFailure>
Compiler::emitCall(const ECall &c, const SourceLocation loc) {
  // The `write` builtin asks the host to print its argument's text and a new
  // line, then hands the argument on. At top level (the produce target IS the
  // halt op) the plain produce already prints.
  if (c.name == "write") {
    if (c.args.size() != 1) {
      return fail(CompileError::UnexpectedToken,
                  "write takes exactly one argument", {});
    }
    if (delay_)
      return fail(CompileError::UnsupportedConstruct, std::string{kNoEffects},
                  loc);
    const CellRef raw  = core_.arena().makeCell();
    const bool holds   = mayHold(*c.args.front());
    const CellRef in   = holds ? CellRef{core_.arena().makeCell()} : raw;
    const CellRef tail = emitProduce(in);
    CellRef body       = tail;
    if (plumbing().produceCont != plumbing().haltOp) {
      body = mintOp(OpcodeKind::HostRequest, "VICON_WRITE");
      core_.bindInput(body,
                      core_.arena().makeCell(zigzag::vortex::kOutputService));
      core_.bindInput(body, in);
      core_.bindInput(body, core_.arena().makeCell("\n"));
      spin(body, tail);
    }
    return emitInto(*c.args.front(), raw,
                    holds ? emitWhole(raw, in, body) : body);
  }
  if (c.name == "delay" && c.args.size() == 1 &&
      !procTargets_.contains(c.name) && !imports_.contains(c.name))
    return emitDelay(*c.args.front(), loc);

  if (const auto imported = imports_.find(c.name); imported != imports_.end())
    return emitImportedCall(c, imported->second);

  const auto target = procTargets_.find(c.name);
  if (target == procTargets_.end()) {
    if (variables_.contains(c.name)) return emitFunctionCall(c);
    return fail(CompileError::UnboundIdentifier,
                "no procedure or builtin named " + c.name, {});
  }
  const auto &params = procParams_[c.name];
  const CellRef rC   = procResultCells_[c.name];
  // The call's produce continuation: copy the procedure's result cell into
  // the caller's produce sink and jump outward.
  const CellRef retCont = emitDeliver(rC);
  if (delay_) delay_->calls.push_back(c.name);

  // Tail of the call frame: bind each declared parameter, then Call the
  // procedure. Call pushes a reference to its successor, the produce
  // continuation, which the body's Return resumes at; a choice point inside
  // the body restores the stack to the call, so a resumed generator returns
  // the same way again.
  CellRef callGo = mintOp(OpcodeKind::Call, "VICON_CALL_GO");
  core_.bindInput(callGo, target->second);
  spin(callGo, retCont);
  CellRef retB = callGo;

  std::vector<CellRef> argCells;
  argCells.reserve(c.args.size());
  for (std::size_t i = 0; i < c.args.size(); ++i) {
    argCells.push_back(core_.arena().makeCell());
  }
  CellRef tail = retB;
  // A parameter the call leaves out takes its default, unevaluated: it is a
  // lazy value of the call's own, made after the parameters given.
  const auto &defaults = procDefaults_[c.name];
  for (std::size_t i = defaults.size(); i-- > c.args.size();) {
    if (defaults[i] == nullptr) continue;
    const CellRef value = core_.arena().makeCell();
    const CellRef bind  = mintOp(OpcodeKind::Bind, "VICON_CALL_DEFAULT");
    core_.bindInput(bind,
                    core_.arena().makeCell(parameterName(c.name, params[i])));
    core_.bindInput(bind, value);
    spin(bind, tail);
    const bool literal = std::holds_alternative<ELiteral>(defaults[i]->node);
    const auto outer   = std::exchange(parametersOf_, c.name);
    auto made          = literal ? emitBounded(*defaults[i], value, bind)
                                 : withProduce(value, bind, [&] {
                            return emitDelay(*defaults[i], defaults[i]->loc);
                          });
    parametersOf_      = outer;
    if (!made) return made;
    tail = *made;
  }
  const std::size_t bound = std::min(params.size(), c.args.size());
  for (std::size_t i = bound; i-- > 0;) {
    CellRef b = mintOp(OpcodeKind::Bind, "VICON_CALL_ARG");
    core_.bindInput(b,
                    core_.arena().makeCell(parameterName(c.name, params[i])));
    core_.bindInput(b, argCells[i]);
    spin(b, tail);
    tail = b;
  }

  // Evaluate arguments left to right; the last produce lands on the binds.
  auto chain = std::expected<CellRef, CompileFailure>{tail};
  for (std::size_t i = c.args.size(); i-- > 0;) {
    chain = emitBounded(*c.args[i], argCells[i], *chain);
    if (!chain) {
      return chain;
    }
  }
  return chain;
}

std::expected<void, CompileFailure>
Compiler::resolveImports(const Program &program) {
  for (const auto &decl : program.imports) {
    for (const auto &imported : decl.names) {
      const auto &name = imported.local;
      const bool procedure =
          std::ranges::any_of(program.procedures, [&](const ProcDecl &proc) {
            return proc.name == name;
          });
      if (procedure || name == "write" || globals_.contains(name))
        return std::unexpected(CompileFailure{
            .code   = CompileError::UnsupportedConstruct,
            .detail = "import of " + name + " from \"" + decl.modulePath +
                      "\" clashes with the " +
                      (globals_.contains(name) ? "global" : "procedure") +
                      " of that name",
            .loc = decl.loc});
      const abi::CalleeRequest request{.path     = decl.modulePath,
                                       .imported = imported,
                                       .building = exports_,
                                       .mode     = abi::AnswerMode::Each,
                                       .caller   = "this program"};
      auto target = abi::bindImport(core_, vm_, request);
      if (!target)
        return std::unexpected(CompileFailure{
            .code   = CompileError::UnboundIdentifier,
            .detail = "import of " + name + " from \"" + decl.modulePath +
                      "\": " + target.error().message,
            .loc = decl.loc});
      if (!imports_.emplace(name, std::move(target->target)).second)
        return std::unexpected(
            CompileFailure{.code   = CompileError::UnsupportedConstruct,
                           .detail = "duplicate import of " + name,
                           .loc    = decl.loc});
      importRequests_.emplace(name, request);
      minted_.insert(minted_.end(), target->instructions.begin(),
                     target->instructions.end());
      if (target->holder)
        links_.push_back(
            {.holder = *target->holder, .id = target->id, .key = target->key});
    }
  }
  return {};
}

std::expected<CellRef, CompileFailure>
Compiler::emitImportedCall(const ECall &c, const abi::ImportTarget &imported) {
  // Only a predicate has several arities under one name, and a call of one
  // passes every argument, so the call's own count picks it.
  const auto &target = imported.forArguments(c.args.size());
  const auto &link   = target.link;
  if (c.args.size() < link.minFormals ||
      (!link.variadic && c.args.size() > link.maxFormals))
    return fail(CompileError::UnsupportedConstruct,
                "imported " + c.name + " from \"" + target.path + "\" takes " +
                    (link.minFormals == link.maxFormals
                         ? std::to_string(link.minFormals)
                         : std::to_string(link.minFormals) + " to " +
                               std::to_string(link.maxFormals)) +
                    " arguments; the call passes " +
                    std::to_string(c.args.size()),
                {});
  Callee callee{.op                = OpcodeKind::InvokeFrame,
                .target            = link.descriptor,
                .label             = {},
                .cellPorts         = std::nullopt,
                .closureDescriptor = std::nullopt,
                .variable          = {},
                .answersStream     = true,
                .predicate         = link.predicate(),
                .lazyAnswers       = link.lazyAnswers,
                .takesLazy         = {},
                .parameters        = {}};
  if (link.form == abi::CallForm::Frame) {
    const auto frame = vm_.frameDescriptor(link.descriptor);
    if (!frame)
      return fail(CompileError::UnsupportedConstruct,
                  "imported " + c.name + ": " + frame.error().message, {});
    auto &ports = callee.cellPorts.emplace();
    for (const auto &port : frame->argumentPorts)
      ports.push_back(port.kind == zigzag::vortex::FramePortKind::Cell);
    callee.answersStream = !frame->resultPorts.empty() &&
                           frame->resultPorts.front().kind ==
                               zigzag::vortex::FramePortKind::Stream;
  }
  if (target.signature)
    for (const auto &parameter : target.signature->parameters)
      callee.parameters.push_back(parameter.type);
  for (std::size_t i = 0; i < c.args.size(); ++i)
    callee.takesLazy.push_back(link.takesLazy(i));
  // A plain run calls image code through a link site of its own, in a
  // scratch instance made for the run.
  const bool plainImage = link.image && !exports_;
  const bool linked     = (exports_ && !target.local) || plainImage;
  if (plainImage) {
    auto site = abi::plainImageLink(vm_, target);
    if (!site)
      return fail(CompileError::UnsupportedConstruct,
                  "imported " + c.name + ": " + site.error().message, {});
    callee.target = *site;
  } else if (linked) {
    callee.target = core_.arena().makeCell();
    links_.push_back(
        {.holder = *callee.target, .id = target.id, .key = target.key});
  } else if (!target.local) {
    if (auto ready = abi::preparePlainCall(vm_, target); !ready)
      return fail(CompileError::UnsupportedConstruct,
                  "imported " + c.name + ": " + ready.error().message, {});
  }
  callee.label =
      std::string{linked ? "VICON_LINKED_CALL " : "VICON_IMPORT_CALL "} +
      target.path + " " + c.name;
  // A linked call is a LinkedCallEach: a generator's answers come one at a
  // time, the next on backtracking into the call.
  if (linked) {
    callee.op = OpcodeKind::LinkedCallEach;
  } else if (!callee.cellPorts) {
    callee.op                = OpcodeKind::ApplyClosure;
    callee.closureDescriptor = link.descriptor;
  }
  return emitApplication(c, callee);
}

std::expected<CellRef, CompileFailure>
Compiler::emitFunctionCall(const ECall &c) {
  walksStreams_ = true;
  if (delay_)
    delay_->callsFunctions = true;
  else if (emitting_)
    functionCallers_.insert(*emitting_);
  Callee callee;
  callee.label    = "VICON_FUNCTION_CALL " + c.name;
  callee.variable = c.name;
  return emitApplication(c, callee);
}

std::expected<CellRef, CompileFailure>
Compiler::emitApplication(const ECall &c, const Callee &callee) {
  // Vicon's values are content, which a produce copies. What one imported
  // routine answers straight to another goes as the cell it is, so a rank, a
  // term or a shape reaches it whole.
  const bool handOver        = std::exchange(handOver_, false);
  const auto answersStraight = [&](const std::size_t index) {
    const auto *inner = std::get_if<ECall>(&c.args[index]->node);
    return inner != nullptr && inner->name != "write" &&
           imports_.contains(inner->name);
  };
  const auto deliver = [&](const CellRef answer) {
    if (!handOver) return emitProduceAnswer(answer);
    if (!lazy_) return emitHandOver(answer);
    const CellRef held = core_.arena().makeCell();
    const CellRef hold = emitHold(answer, held);
    spin(hold, emitHandOver(held));
    return hold;
  };
  // The ops run in order once every argument has produced: each argument
  // a stream of its one value (or the value, where a frame port takes a
  // cell), then the call, then the walk of its answer.
  std::vector<CellRef> chain;
  const auto emit = [&](const OpcodeKind kind, const std::string_view name,
                        std::initializer_list<CellRef> in,
                        std::initializer_list<CellRef> out) {
    const CellRef op = mintOp(kind, name);
    for (const CellRef cell : in) core_.bindInput(op, cell);
    for (const CellRef cell : out) core_.bindOutput(op, cell);
    chain.push_back(op);
    return op;
  };
  const auto streamOf = [&](const std::optional<CellRef> value) {
    const CellRef stream = core_.arena().makeCell();
    emit(OpcodeKind::StreamClear, "VICON_IMPORT_STREAM", {}, {stream});
    if (value)
      emit(OpcodeKind::StreamAppend, "VICON_IMPORT_ITEM", {*value}, {stream});
    return stream;
  };
  // A register over the value of the variable @p name: the term or function
  // itself where the variable holds a reference to one.
  const auto read = [&](const std::string &name) {
    const CellRef value = core_.arena().makeCell();
    if (const auto held = heldName(name)) {
      if (const auto ready = ensuringCall(name)) chain.push_back(*ready);
      emit(OpcodeKind::Force, "VICON_CALL_VALUE",
           {*held, mintScalar(zigzag::vortex::lazyHeldOperand |
                              zigzag::vortex::lazyKeep)},
           {value});
      return value;
    }
    emit(OpcodeKind::Resolve, "VICON_CALL_VALUE",
         {core_.arena().makeCell(variableName(name))}, {value});
    return value;
  };

  // A copy of what a call answered goes as the cell it was made from
  // (vortex/origin.hpp).
  const auto original = [&](const CellRef value) {
    const CellRef made = core_.arena().makeCell();
    emit(OpcodeKind::Deref, "VICON_CALL_ORIGINAL", {value}, {made});
    return made;
  };

  // Argument @p index, which @p cell holds, as the callee takes it. `_` passes
  // its variable as it is.
  const auto isOpen = [&](const std::size_t index) {
    return callee.predicate && isOpenArgument(*c.args[index]);
  };
  const auto argument = [&](const std::size_t index,
                            const CellRef cell) -> CellRef {
    if (isOpen(index)) return cell;
    const bool holds = mayHold(*c.args[index]);
    const bool lazily =
        index < callee.takesLazy.size() && callee.takesLazy[index];
    if (lazily && (holds || !callee.predicate)) {
      // The callee may keep it after the call, when the cell it was evaluated
      // into may hold another.
      const CellRef own = core_.arena().makeCell();
      emit(
          OpcodeKind::Force, "VICON_IMPORT_KEEP",
          {cell,
           mintScalar(
               zigzag::vortex::lazyHeldOperand | zigzag::vortex::lazyKeep |
               (answersStraight(index) ? zigzag::vortex::lazyNamesOrigin : 0))},
          {own});
      return own;
    }
    if (holds) {
      const CellRef whole = core_.arena().makeCell();
      emit(OpcodeKind::ForceDeep, "VICON_IMPORT_WHOLE",
           {cell, mintScalar(zigzag::vortex::lazyHeldOperand)}, {whole});
      return original(whole);
    }
    if (answersStraight(index)) return cell;
    // A value goes by a name of its own, no identifier, which reads a
    // reference as what it refers to.
    const std::string name = "#argument " + std::to_string(index + 1);
    emit(OpcodeKind::Bind, "VICON_CALL_ARG",
         {core_.arena().makeCell(variableName(name)), cell}, {});
    return original(read(name));
  };

  std::vector<CellRef> argCells;
  std::vector<CellRef> actuals;
  for (std::size_t i = 0; i < c.args.size(); ++i) {
    argCells.push_back(core_.arena().makeCell());
    const CellRef value = argument(i, argCells.back());
    const bool cellPort = callee.cellPorts && i < callee.cellPorts->size() &&
                          (*callee.cellPorts)[i];
    actuals.push_back(cellPort ? value : streamOf(value));
  }
  const CellRef answer = callee.answersStream
                             ? streamOf(std::nullopt)
                             : CellRef{core_.arena().makeCell()};
  CellRef target;
  if (callee.closureDescriptor) {
    target = core_.arena().makeCell();
    emit(OpcodeKind::CreateClosure, "VICON_IMPORT_CLOSURE",
         {*callee.closureDescriptor}, {target});
  } else if (!callee.variable.empty()) {
    target = read(callee.variable);
  } else {
    target = *callee.target;
  }
  if (callee.cellPorts) {
    const CellRef call = emit(callee.op, callee.label, {target}, {answer});
    for (const CellRef actual : actuals) core_.bindInput(call, actual);
  } else {
    const CellRef context = streamOf(std::nullopt);
    // A list comes one element at a time, each when it is asked for, and a
    // part of an element when something looks at it (ext.lazy).
    const std::int64_t mode =
        static_cast<std::int64_t>(zigzag::vortex::ClosureCallMode::Explicit) |
        (callee.lazyAnswers
             ? zigzag::vortex::callAnswerLazy | zigzag::vortex::callAnswerEach
             : 0);
    const CellRef call =
        emit(callee.op, callee.label,
             {target, mintScalar(mode), context,
              mintScalar(static_cast<std::int64_t>(actuals.size()))},
             {answer});
    for (const CellRef actual : actuals) {
      const CellRef unnamed = core_.arena().makeCell();
      core_.writeValue(unnamed, 0, std::nullopt, CellValue{std::string{}});
      core_.bindInput(call, unnamed);
      core_.bindInput(call, actual);
    }
  }

  if (callee.answersStream) {
    // The retry idiom over the answer: each item is produced under a choice
    // point whose alternative takes the next, and the end of the stream
    // fails outward.
    const CellRef iterator = core_.arena().makeCell();
    const CellRef item     = core_.arena().makeCell();
    const CellRef present  = core_.arena().makeCell();
    emit(OpcodeKind::StreamBegin, "VICON_IMPORT_WALK", {answer}, {iterator});
    const CellRef head = mintOp(OpcodeKind::IteratorNext, "VICON_IMPORT_NEXT");
    core_.bindInput(head, iterator);
    core_.bindOutput(head, item);
    core_.bindOutput(head, present);
    const CellRef more = mintOp(OpcodeKind::Branch, "VICON_IMPORT_MORE");
    const CellRef done = mintOp(OpcodeKind::Fail, "VICON_IMPORT_DONE");
    const CellRef push = mintOp(OpcodeKind::Choice, "VICON_IMPORT_CHOICE");
    core_.bindInput(more, present);
    core_.bindInput(more, opref(push));
    // The call runs on into the head, so what comes back to it jumps there.
    const CellRef again = mintOp(OpcodeKind::Jump, "VICON_IMPORT_AGAIN");
    core_.bindInput(again, opref(head));
    core_.bindInput(push, opref(guardedAlt(again)));
    spin(head, more);
    spin(more, done);
    spin(push, deliver(item));
    chain.push_back(head);
  } else {
    chain.push_back(deliver(answer));
  }
  for (std::size_t i = 0; i + 1 < chain.size(); ++i)
    spin(chain[i], chain[i + 1]);

  // Arguments evaluate left to right, the last landing on the call's ops.
  auto entry = std::expected<CellRef, CompileFailure>{chain.front()};
  for (std::size_t i = c.args.size(); i-- > 0;) {
    if (isOpen(i)) {
      const CellRef open = mintOp(OpcodeKind::MakeVar, "VICON_OPEN_ARGUMENT");
      core_.bindOutput(open, argCells[i]);
      spin(open, *entry);
      entry = open;
      continue;
    }
    // A function named where one is asked for takes the type asked for.
    if (const auto *name = std::get_if<EIdent>(&c.args[i]->node);
        name != nullptr && i < callee.parameters.size() &&
        namesFunction(name->name)) {
      const Plumbing outer   = plumbing();
      plumbing_->produceOut  = argCells[i];
      plumbing_->produceCont = *entry;
      entry =
          emitFunctionValue(name->name, &callee.parameters[i], c.args[i]->loc);
      plumbing_ = outer;
      if (!entry) return entry;
      continue;
    }
    handOver_ = answersStraight(i);
    entry     = emitBounded(*c.args[i], argCells[i], *entry);
    handOver_ = false;
    if (!entry) return entry;
  }
  return entry;
}

CellRef Compiler::emitHold(const CellRef answer, const CellRef held) {
  // The answer may be a term, or hold values not evaluated yet.
  const CellRef hold = mintOp(OpcodeKind::Force, "VICON_IMPORT_HOLD");
  core_.bindInput(hold, answer);
  core_.bindInput(hold, mintScalar(kHeld | zigzag::vortex::lazyNamesOrigin));
  core_.bindOutput(hold, held);
  return hold;
}

CellRef Compiler::emitProduceAnswer(const CellRef item) {
  if (lazy_) {
    const CellRef held = core_.arena().makeCell();
    const CellRef hold = emitHold(item, held);
    spin(hold, emitDeliver(held));
    return hold;
  }
  // Whatever has fields is held as a reference to the term it is; content
  // alone would keep its name and lose them.
  const CellRef fields = core_.arena().makeCell();
  const CellRef held   = core_.arena().makeCell();
  const CellRef box    = core_.arena().makeCell();
  const CellRef link   = mintOp(OpcodeKind::Link, "VICON_ANSWER_FIELDS");
  core_.bindInput(link, item);
  core_.bindInput(link, core_.dims().grab);
  core_.bindInput(link, plumbing().one);
  core_.bindOutput(link, fields);
  const CellRef same = mintOp(OpcodeKind::SameCell, "VICON_ANSWER_IS_TERM");
  core_.bindInput(same, fields);
  core_.bindInput(same, fields);
  core_.bindOutput(same, held);
  const CellRef refer = mintOp(OpcodeKind::MakeReference, "VICON_ANSWER_TERM");
  core_.bindInput(refer, item);
  core_.bindOutput(refer, box);
  const CellRef term = mintOp(OpcodeKind::Branch, "VICON_ANSWER_KIND");
  core_.bindInput(term, held);
  core_.bindInput(term, opref(refer));
  spin(link, same);
  spin(same, term);
  spin(term, emitProduce(item, CopyOrigin::Name));
  spin(refer, emitProduce(box));
  return link;
}

bool Compiler::namesFunction(const std::string &name) const {
  return !variables_.contains(name) &&
         (procTargets_.contains(name) || imports_.contains(name));
}

std::expected<CellRef, CompileFailure>
Compiler::emitFunctionValue(const std::string &name,
                            const abi::SignatureType *expected,
                            const SourceLocation loc) {
  walksStreams_         = true;
  const CellRef closure = core_.arena().makeCell();
  const CellRef create  = mintOp(OpcodeKind::CreateClosure, "VICON_FUNCTION");
  core_.bindOutput(create, closure);
  spin(create, emitProduceAnswer(closure));
  const auto request = importRequests_.find(name);
  if (request == importRequests_.end()) {
    functionProcs_.insert(name);
    functions_.push_back({.procedure = name, .create = create, .loc = loc});
    return create;
  }
  auto made = abi::importedFunction(core_, vm_, request->second, expected);
  if (!made)
    return fail(CompileError::UnsupportedConstruct,
                name + " as a function: " + made.error().message, loc);
  minted_.insert(minted_.end(), made->instructions.begin(),
                 made->instructions.end());
  if (made->holder)
    links_.push_back(
        {.holder = *made->holder, .id = made->id, .key = made->key});
  core_.bindInput(create, made->descriptor);
  return create;
}

CellRef Compiler::emitExportStub(const ProcDecl &decl) {
  // The top-level call `p(a1, ..., an)` with each argument already in its
  // cell: the ABI writes the actuals onto the shell's input wings, the Binds
  // name them for the body, and the call's produce continuation copies the
  // result to the program's result cell and suspends at VICON_HALT.
  const CellRef retCont = emitDeliver(procResultCells_[decl.name]);
  const CellRef callGo  = mintOp(OpcodeKind::Call, "VICON_CALL_GO");
  core_.bindInput(callGo, procTargets_[decl.name]);
  spin(callGo, retCont);
  const CellRef shell = mintOp(OpcodeKind::Nop, "VICON_EXPORT");
  std::vector<CellRef> actuals;
  actuals.reserve(decl.params.size());
  for (std::size_t i = 0; i < decl.params.size(); ++i) {
    actuals.push_back(core_.arena().makeCell());
    core_.bindInput(shell, actuals.back());
  }
  CellRef tail = callGo;
  for (std::size_t i = decl.params.size(); i-- > 0;) {
    const CellRef bind = mintOp(OpcodeKind::Bind, "VICON_CALL_ARG");
    core_.bindInput(
        bind, core_.arena().makeCell(parameterName(decl.name, decl.params[i])));
    core_.bindInput(bind, actuals[i]);
    spin(bind, tail);
    tail = bind;
  }
  spin(shell, primeStreams(tail));
  return shell;
}

CellRef Compiler::primeStreams(const CellRef next) {
  if (!walksStreams_ && !lazy_) return next;
  const CellRef claim = mintOp(OpcodeKind::StreamClear, "VICON_STREAM_OWNER");
  core_.bindOutput(claim, core_.arena().makeCell());
  spin(claim, next);
  return claim;
}

zigzag::vortex::abi::Result<zigzag::vortex::abi::ModuleBuilder>
Compiler::moduleOf(const CompiledProgram &program, std::string path,
                   std::string versionLabel) {
  namespace abi = zigzag::vortex::abi;
  if (!exports_)
    return std::unexpected(abi::fault(
        zigzag::vortex::FaultKind::InvalidState,
        "the program was compiled without withExports(), so it has no stubs"));
  if (program.exports.empty())
    return std::unexpected(abi::fault(zigzag::vortex::FaultKind::InvalidState,
                                      "it defines nothing to import"));
  auto made = abi::ModuleBuilder::create(core_, std::move(path),
                                         std::move(versionLabel));
  if (!made) return std::unexpected(std::move(made.error()));
  for (const CellRef op : program.ops)
    if (auto added = made->addOp(op); !added)
      return std::unexpected(std::move(added.error()));
  const auto halt = made->addDefinition(program.haltOp);
  if (!halt) return std::unexpected(std::move(halt.error()));
  const auto out = made->addDefinition(program.resultCell);
  if (!out) return std::unexpected(std::move(out.error()));
  for (const auto &stub : program.exports) {
    auto def = made->addDefinition(stub.entry);
    if (!def) return std::unexpected(std::move(def.error()));
    // Every Vicon expression yields zero or more results, so every export is
    // a Generator; a resume fails into the procedure's choice points.
    abi::RoutineDescriptor routine{
        .convention   = abi::CallConvention::WingRoutine,
        .parameters   = std::vector<abi::FormalParameter>(stub.arity),
        .results      = {abi::ResultPort{}},
        .captures     = {},
        .namedActuals = abi::NamedActuals::Refuse,
        .yield        = abi::YieldPoint{.haltOp = *halt, .outCell = *out}};
    abi::Export record{.key        = stub.name,
                       .kind       = abi::SymbolKind::Generator,
                       .definition = *def,
                       .routine    = std::move(routine)};
    if (program.takesLazy && stub.arity != 0)
      record.payloads.push_back(
          abi::lazyFormalsPayload(core_, std::vector<bool>(stub.arity, true)));
    if (auto added = made->addExport(std::move(record)); !added)
      return std::unexpected(std::move(added.error()));
  }
  // std:goal is an ordinary dependency (§11.4): the generation this
  // compiler's stdlib installed, by its exact id.
  const auto dims = abi::findModuleDimensions(core_);
  const auto goal =
      dims ? abi::findModuleByPath(core_, "std:goal") : std::nullopt;
  const auto id =
      goal ? abi::recordedModuleId(core_, *dims, *goal) : std::nullopt;
  if (!id)
    return std::unexpected(abi::fault(
        zigzag::vortex::FaultKind::MissingModule,
        "a Vicon module depends on std:goal, which this core lacks"));
  if (auto added = made->addDependency(*id, {}); !added)
    return std::unexpected(std::move(added.error()));
  // Each imported module once, with every key its calls bind, then one link
  // site per call.
  std::vector<std::pair<abi::ModuleId, std::vector<abi::ImportBinding>>>
      imported;
  for (const auto &site : program.links) {
    auto found = std::ranges::find_if(
        imported, [&](const auto &entry) { return entry.first == site.id; });
    if (found == imported.end()) {
      imported.emplace_back(site.id, std::vector<abi::ImportBinding>{});
      found = std::prev(imported.end());
    }
    const abi::ImportBinding binding{.remote     = abi::ExportKey{site.key},
                                     .localAlias = std::nullopt};
    if (std::ranges::find(found->second, binding) == found->second.end())
      found->second.push_back(binding);
  }
  for (const auto &[module, keys] : imported)
    if (auto added = made->addDependency(module, keys); !added)
      return std::unexpected(std::move(added.error()));
  for (const auto &site : program.links)
    if (auto added =
            made->addLinkSite(site.holder, site.id, abi::ExportKey{site.key});
        !added)
      return std::unexpected(std::move(added.error()));
  return made;
}

// -- Program assembly
// -----------------------------------------------------------

std::expected<CompiledProgram, CompileFailure>
Compiler::compile(const Program &program) {
  if (const auto recursive = recursiveProcedure(program)) {
    return fail(CompileError::UnsupportedConstruct,
                "recursive procedure calls are unsupported: " +
                    recursive->first,
                recursive->second);
  }

  minted_.clear();
  // Per-program plumbing.
  Plumbing p{};
  p.resultCell  = core_.arena().makeCell();
  p.nullCell    = core_.arena().makeCell();
  p.scratchCell = core_.arena().makeCell();
  p.zero        = mintScalar(0);
  p.one         = mintScalar(1);
  p.negOne      = mintScalar(-1);
  p.haltOp      = mintOp(OpcodeKind::Halt, "VICON_HALT");
  p.failOp      = mintOp(OpcodeKind::Fail, "VICON_FAIL");
  // The procedure-return bridge: one Return, which pops the reference the
  // caller's Call pushed and resumes there.
  p.retResolve = mintOp(OpcodeKind::Return, "VICON_RET");
  // Top-level statements produce the program's results.
  p.produceOut  = p.resultCell;
  p.produceCont = p.haltOp;
  plumbing_     = p;

  procTargets_.clear();
  procEntries_.clear();
  procParams_.clear();
  procDefaults_.clear();
  procOps_.clear();
  procCalls_.clear();
  procWrites_.clear();
  delays_.clear();
  delay_ = nullptr;
  functionProcs_.clear();
  functionCallers_.clear();
  emitting_.reset();
  functions_.clear();
  procResultCells_.clear();
  killGuards_.clear();
  imports_.clear();
  importRequests_.clear();
  variables_.clear();
  globals_.clear();
  globalCells_.clear();
  parametersOf_.reset();
  if (auto checked = checkGlobals(program); !checked)
    return std::unexpected(checked.error());
  for (const auto &decl : program.globals) {
    globals_.emplace(decl.name, &decl);
    globalCells_.emplace(
        decl.name, GlobalCells{.value = core_.arena().makeScalarCell(false),
                               .given = core_.arena().makeScalarCell(false)});
    variables_.insert(decl.name);
  }
  walksStreams_ = !program.imports.empty();
  links_.clear();
  if (auto resolved = resolveImports(program); !resolved)
    return std::unexpected(resolved.error());
  const auto noteAssigned = [&](const Expr &expr) {
    if (const auto *set = nameAssignment(expr))
      variables_.insert(std::get<EIdent>(set->left->node).name);
  };
  for (const auto &decl : program.procedures) {
    variables_.insert(decl.params.begin(), decl.params.end());
    if (decl.body) eachExpression(*decl.body, noteAssigned);
    for (const auto &standard : decl.defaults)
      if (standard) eachExpression(*standard, noteAssigned);
  }
  for (const auto &statement : program.statements)
    if (statement) eachExpression(*statement, noteAssigned);
  for (const auto &decl : program.globals)
    if (decl.initial) eachExpression(*decl.initial, noteAssigned);
  if (exports_)
    if (auto alone = checkStandsAlone(program); !alone)
      return std::unexpected(alone.error());

  // Register signatures first so calls (forward or recursive) can jump
  // through the indirection cell before its value is patched.
  for (const auto &decl : program.procedures) {
    if (procTargets_.contains(decl.name))
      return fail(CompileError::UnexpectedToken,
                  "procedure " + decl.name + " is defined twice", decl.loc);
    procTargets_[decl.name] = mintOp(OpcodeKind::Nop, "VICON_PROC_ENTRY");
    procParams_[decl.name]  = decl.params;
    auto &calls             = procCalls_[decl.name];
    if (decl.body) collectProcedureCalls(*decl.body, calls);
    if (std::ranges::contains(calls, std::string{"write"}))
      procWrites_.insert(decl.name);
    auto &defaults = procDefaults_[decl.name];
    for (const auto &standard : decl.defaults)
      defaults.push_back(standard.get());
    procResultCells_[decl.name] = core_.arena().makeCell();
    GLEDITOR_LOG_DEBUG("vicon.compile", "registered procedure {}", decl.name);
  }
  for (const auto &decl : program.globals) {
    const auto name        = globalReader(decl.name);
    procTargets_[name]     = mintOp(OpcodeKind::Nop, "VICON_GLOBAL");
    procResultCells_[name] = core_.arena().makeCell();
    auto &calls            = procCalls_[name];
    if (decl.initial) collectProcedureCalls(*decl.initial, calls);
    if (std::ranges::contains(calls, "write")) procWrites_.insert(name);
  }

  lazy_ = holdsLazyValues(program);

  auto entry = emitSequence(program.statements);
  if (!entry) {
    return std::unexpected(entry.error());
  }

  // Bodies produce into their result cell and bridge back to the caller's
  // continuation.
  for (const auto &decl : program.procedures) {
    procRes_                = procResultCells_[decl.name];
    const std::size_t first = minted_.size();
    emitting_               = decl.name;
    parametersOf_           = decl.name;
    auto body = emitInto(*decl.body, *procRes_, plumbing().retResolve);
    parametersOf_.reset();
    emitting_.reset();
    procOps_[decl.name] = {first, minted_.size()};
    procRes_.reset();
    if (!body) {
      return std::unexpected(body.error());
    }
    // Link the entry Nop to the body now that it exists, so a call emitted
    // before the body resolves to it.
    spin(procTargets_[decl.name], *body);
    procEntries_[decl.name] = *body;
  }

  for (const auto &decl : program.globals)
    if (auto made = emitGlobal(decl); !made)
      return std::unexpected(made.error());

  closeEnds();
  if (auto finished = finishFunctions(); !finished)
    return std::unexpected(finished.error());
  if (auto finished = finishDelays(); !finished)
    return std::unexpected(finished.error());

  // A program that calls an import walks streams under Vicon's choice
  // points, and the VM hands stream ownership to a cursor only while no
  // ordinary choice point stands: claim it first, before any can.
  entry = primeStreams(*entry);
  CompiledProgram out{.entry      = *entry,
                      .resultCell = plumbing().resultCell,
                      .haltOp     = plumbing().haltOp,
                      .failOp     = plumbing().failOp,
                      .procedures = {},
                      .importing  = walksStreams_,
                      .exports    = {},
                      .ops        = {},
                      .links      = {},
                      .takesLazy  = lazy_};
  for (const auto &decl : program.procedures) {
    out.procedures.emplace_back(decl.name, procEntries_[decl.name]);
  }
  if (exports_) {
    // `main` enters the program through a shell with no input wings, so no
    // actual can land on an operand of the program's first op. A file of
    // procedures alone has no program to enter.
    if (!program.statements.empty()) {
      const CellRef mainShell = mintOp(OpcodeKind::Nop, "VICON_EXPORT");
      spin(mainShell, *entry);
      out.exports.push_back({.name = "main", .entry = mainShell, .arity = 0});
    }
    for (const auto &decl : program.procedures)
      out.exports.push_back({.name  = decl.name,
                             .entry = emitExportStub(decl),
                             .arity = decl.params.size()});
    // Another program reads a global by a call of no arguments.
    for (const auto &decl : program.globals) {
      ProcDecl reader;
      reader.name = globalReader(decl.name);
      out.exports.push_back(
          {.name = decl.name, .entry = emitExportStub(reader), .arity = 0});
    }
    out.ops   = minted_;
    out.links = links_;
  }
  GLEDITOR_LOG_DEBUG("vicon.compile", "compiled entry={} halt={}",
                     static_cast<long long>(out.entry),
                     static_cast<long long>(out.haltOp));
  return out;
}

std::expected<CompiledProgram, CompileFailure>
Compiler::compileSource(std::string_view source) {
  Parser parser(source);
  auto program = parser.parseProgram();
  if (!program) {
    return std::unexpected(
        CompileFailure{.code   = mapParseError(program.error().code),
                       .detail = program.error().detail,
                       .loc    = program.error().loc});
  }
  return compile(*program);
}

std::expected<CompiledProgram, CompileFailure>
Compiler::compileExpression(std::string_view source) {
  Parser parser(source);
  auto expr = parser.parseExpression();
  if (!expr) {
    return std::unexpected(
        CompileFailure{.code   = mapParseError(expr.error().code),
                       .detail = expr.error().detail,
                       .loc    = expr.error().loc});
  }
  Program program;
  program.imports = parser.literalImports();
  program.statements.push_back(std::move(*expr));
  return compile(program);
}

} // namespace xanadu::vicon
