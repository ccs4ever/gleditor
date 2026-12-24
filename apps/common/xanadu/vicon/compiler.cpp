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

#include "common/xanadu/vicon/parser.hpp"
#include "common/xanadu/vortex/module_descriptor.hpp"
#include "common/xanadu/vortex/module_loader.hpp"
#include "common/xanadu/vortex/signed_call.hpp"
#include "gleditor/logging.hpp"

namespace xanadu::vicon {

using zigzag::CellRef;
using zigzag::vortex::CellValue;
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

/// Runs @p seen for @p expr and every expression in it.
void eachExpression(const Expr &expr,
                    const std::function<void(const Expr &)> &seen) {
  seen(expr);
  std::visit(
      [&](const auto &node) {
        using T          = std::decay_t<decltype(node)>;
        const auto visit = [&](const ExprPtr &child) {
          if (child) eachExpression(*child, seen);
        };
        if constexpr (std::is_same_v<T, EUnary>) {
          visit(node.operand);
        } else if constexpr (std::is_same_v<T, EBinary>) {
          visit(node.left);
          visit(node.right);
        } else if constexpr (std::is_same_v<T, EAlternation>) {
          visit(node.first);
          visit(node.second);
        } else if constexpr (std::is_same_v<T, ETo>) {
          visit(node.lo);
          visit(node.hi);
          visit(node.by);
        } else if constexpr (std::is_same_v<T, ELimit>) {
          visit(node.expr);
          visit(node.count);
        } else if constexpr (std::is_same_v<T, ECall>) {
          for (const auto &arg : node.args) visit(arg);
        } else if constexpr (std::is_same_v<T, ESubscript>) {
          visit(node.base);
          visit(node.index);
        } else if constexpr (std::is_same_v<T, ESlice>) {
          visit(node.base);
          visit(node.from);
          visit(node.to);
        } else if constexpr (std::is_same_v<T, ESequence>) {
          for (const auto &child : node.exprs) visit(child);
        } else if constexpr (std::is_same_v<T, EIf>) {
          visit(node.cond);
          visit(node.thenBranch);
          visit(node.elseBranch);
        } else if constexpr (std::is_same_v<T, EWhile> ||
                             std::is_same_v<T, EUntil>) {
          visit(node.cond);
          visit(node.body);
        } else if constexpr (std::is_same_v<T, EEvery>) {
          visit(node.gen);
          visit(node.body);
        } else if constexpr (std::is_same_v<T, EBreak>) {
          visit(node.result);
        } else if constexpr (std::is_same_v<T, EReturn> ||
                             std::is_same_v<T, ESuspend> ||
                             std::is_same_v<T, ERepeat>) {
          visit(node.expr);
        } else if constexpr (std::is_same_v<T, ECase>) {
          visit(node.subject);
          for (const auto &arm : node.arms) {
            visit(arm.match);
            visit(arm.body);
          }
          visit(node.otherwise);
        }
      },
      expr.node);
}

std::optional<std::pair<std::string, SourceLocation>>
recursiveProcedure(const Program &program) {
  std::unordered_set<std::string> declared;
  for (const auto &decl : program.procedures) declared.insert(decl.name);

  std::unordered_map<std::string, std::vector<std::string>> graph;
  for (const auto &decl : program.procedures) {
    std::vector<std::string> calls;
    if (decl.body)
      eachExpression(*decl.body, [&](const Expr &expr) {
        if (const auto *call = std::get_if<ECall>(&expr.node))
          calls.push_back(call->name);
      });
    for (auto &name : calls) {
      if (name != "write" && declared.contains(name)) {
        graph[decl.name].push_back(std::move(name));
      }
    }
  }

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

CellRef Compiler::emitProduce(CellRef srcCell) {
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
  core_.bindInput(susp, opref(plumbing().produceCont));
  return prod;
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
          CellRef tmp = core_.arena().makeCell();
          CellRef res = mintOp(OpcodeKind::Resolve, "VICON_IDENT");
          core_.bindInput(res, core_.arena().makeCell(n.name));
          core_.bindOutput(res, tmp);
          spin(res, emitProduce(tmp));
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
          if (n.op != EUnary::Op::Neg) {
            // `!x` needs a rank walk (I3 scanning family); `not e` needs
            // genuine produce-vs-fail commit, which trailed cells cannot
            // express inline (see the deviation note).
            return fail(CompileError::UnsupportedConstruct,
                        "unary operator is not supported in iteration 2",
                        e.loc);
          }
          CellRef in  = core_.arena().makeCell();
          CellRef res = core_.arena().makeCell();
          CellRef neg = mintOp(OpcodeKind::Neg, "VICON_NEG");
          core_.bindInput(neg, in);
          core_.bindOutput(neg, res);
          spin(neg, emitProduce(res));
          return emitBounded(*n.operand, in, neg);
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
          return emitCall(n);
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

  auto arithEntry = [&](OpcodeKind kind) -> CellRef {
    CellRef op = mintOp(kind, "VICON_BIN");
    core_.bindInput(op, lC);
    core_.bindInput(op, rC);
    core_.bindOutput(op, res);
    spin(op, emitProduce(res));
    return op;
  };
  auto cmpEntry = [&](OpcodeKind kind) -> CellRef {
    // A comparison is a generator of its right operand: produce rC when the
    // test holds, else fall to #Fail (no booleans in the language).
    CellRef cmp   = mintOp(kind, "VICON_CMP");
    CellRef br    = mintOp(OpcodeKind::Branch, "VICON_CMP_BR");
    CellRef dead  = mintOp(OpcodeKind::Fail, "VICON_CMP_FAIL");
    CellRef t     = core_.arena().makeCell();
    CellRef prodE = emitProduce(rC);
    core_.bindInput(cmp, lC);
    core_.bindInput(cmp, rC);
    core_.bindOutput(cmp, t);
    core_.bindInput(br, t);
    core_.bindInput(br, opref(prodE));
    spin(cmp, br);
    spin(br, dead);
    spin(dead, prodE);
    return cmp;
  };

  std::optional<CellRef> opEntry;
  switch (b.op) {
  case EBinary::Op::Add:
  case EBinary::Op::Concat: // || concatenates strings; Add does that already
    opEntry = arithEntry(OpcodeKind::Add);
    break;
  case EBinary::Op::Sub:
    opEntry = arithEntry(OpcodeKind::Sub);
    break;
  case EBinary::Op::Mul:
    opEntry = arithEntry(OpcodeKind::Mul);
    break;
  case EBinary::Op::Div:
    opEntry = arithEntry(OpcodeKind::Div);
    break;
  case EBinary::Op::Mod:
    opEntry = arithEntry(OpcodeKind::Mod);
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
    CellRef bind = mintOp(OpcodeKind::Bind, "VICON_ASSIGN");
    core_.bindInput(bind, core_.arena().makeCell(id->name));
    core_.bindInput(bind, res);
    spin(bind, emitProduce(res));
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
  const CellRef loC = core_.arena().makeCell();
  const CellRef hiC = core_.arena().makeCell();
  const CellRef byC =
      nullptr == to.by ? plumbing().one : CellRef{core_.arena().makeCell()};
  const CellRef cur = core_.arena().makeCell();
  const CellRef dir = core_.arena().makeCell();
  const CellRef t   = core_.arena().makeCell();
  const CellRef ok  = core_.arena().makeCell();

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

  // Bounds evaluate in order lo, hi, by, each producing into its operand
  // cell and falling into the next stage.
  const CellRef head = init;
  auto byStage       = head;
  if (nullptr != to.by) {
    auto e = emitBounded(*to.by, byC, head);
    if (!e) {
      return e;
    }
    byStage = *e;
  }
  auto hi = emitBounded(*to.hi, hiC, byStage);
  if (!hi) {
    return hi;
  }
  return emitBounded(*to.lo, loC, *hi);
}

std::expected<CellRef, CompileFailure> Compiler::emitLimit(const ELimit &lim) {
  const CellRef nC      = core_.arena().makeCell();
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

  CellRef delivE = emitProduce(eRes);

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
  spin(setKill, delivE);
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

  return emitBounded(*lim.count, nC, entry);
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

  spin(init, entry);
  spin(entry, *cond);
  spin(guard, *elseE);
  spin(setT, setJ);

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

std::expected<CellRef, CompileFailure> Compiler::emitCall(const ECall &c) {
  // The `write` builtin asks the host to print its argument's text and a new
  // line, then hands the argument on. At top level (the produce target IS the
  // halt op) the plain produce already prints.
  if (c.name == "write") {
    if (c.args.size() != 1) {
      return fail(CompileError::UnexpectedToken,
                  "write takes exactly one argument", {});
    }
    const CellRef in   = core_.arena().makeCell();
    const CellRef tail = emitProduce(in);
    if (plumbing().produceCont == plumbing().haltOp)
      return emitInto(*c.args.front(), in, tail);
    const CellRef print = mintOp(OpcodeKind::HostRequest, "VICON_WRITE");
    core_.bindInput(print,
                    core_.arena().makeCell(zigzag::vortex::kOutputService));
    core_.bindInput(print, in);
    core_.bindInput(print, core_.arena().makeCell("\n"));
    spin(print, tail);
    return emitInto(*c.args.front(), in, print);
  }

  if (const auto imported = imports_.find(c.name); imported != imports_.end())
    return emitImportedCall(c, imported->second);

  const auto target = procTargets_.find(c.name);
  if (target == procTargets_.end()) {
    if (variables_.contains(c.name)) return emitFunctionCall(c);
    return fail(CompileError::UnboundIdentifier,
                "no procedure or builtin named " + c.name, {});
  }
  const auto params = procParams_[c.name];
  const CellRef rC  = procResultCells_[c.name];
  // The call's produce continuation: copy the procedure's result cell into
  // the caller's produce sink and jump outward.
  const CellRef retCont = emitProduce(rC);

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
  CellRef tail            = retB;
  const std::size_t bound = std::min(params.size(), c.args.size());
  for (std::size_t i = bound; i-- > 0;) {
    CellRef b = mintOp(OpcodeKind::Bind, "VICON_CALL_ARG");
    core_.bindInput(b, core_.arena().makeCell(params[i]));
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
      if (procedure || name == "write")
        return std::unexpected(CompileFailure{
            .code   = CompileError::UnsupportedConstruct,
            .detail = "import of " + name + " from \"" + decl.modulePath +
                      "\" clashes with the procedure of that name",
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
        {.holder = callee.target, .id = target.id, .key = target.key});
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
  Callee callee;
  callee.label    = "VICON_FUNCTION_CALL " + c.name;
  callee.variable = c.name;
  return emitApplication(c, callee);
}

std::expected<CellRef, CompileFailure>
Compiler::emitApplication(const ECall &c, const Callee &callee) {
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
    emit(OpcodeKind::Resolve, "VICON_CALL_VALUE",
         {core_.arena().makeCell(name)}, {value});
    return value;
  };

  std::vector<CellRef> argCells;
  std::vector<CellRef> actuals;
  for (std::size_t i = 0; i < c.args.size(); ++i) {
    argCells.push_back(core_.arena().makeCell());
    // `_` passes its variable as it is; a value goes by a name of its own, no
    // identifier, which reads a reference as what it refers to.
    const bool open = callee.predicate && isOpenArgument(*c.args[i]);
    CellRef value   = argCells.back();
    if (!open) {
      const std::string name = "#argument " + std::to_string(i + 1);
      emit(OpcodeKind::Bind, "VICON_CALL_ARG",
           {core_.arena().makeCell(name), value}, {});
      value = read(name);
    }
    const bool cellPort = callee.cellPorts && i < callee.cellPorts->size() &&
                          (*callee.cellPorts)[i];
    actuals.push_back(cellPort ? value : streamOf(value));
  }
  const CellRef answer = callee.answersStream
                             ? streamOf(std::nullopt)
                             : CellRef{core_.arena().makeCell()};
  CellRef target       = callee.target;
  if (callee.closureDescriptor) {
    target = core_.arena().makeCell();
    emit(OpcodeKind::CreateClosure, "VICON_IMPORT_CLOSURE",
         {*callee.closureDescriptor}, {target});
  } else if (!callee.variable.empty()) {
    target = read(callee.variable);
  }
  if (callee.cellPorts) {
    const CellRef call = emit(callee.op, callee.label, {target}, {answer});
    for (const CellRef actual : actuals) core_.bindInput(call, actual);
  } else {
    const CellRef context = streamOf(std::nullopt);
    const CellRef call =
        emit(callee.op, callee.label,
             {target,
              mintScalar(static_cast<std::int64_t>(
                  zigzag::vortex::ClosureCallMode::Explicit)),
              context, mintScalar(static_cast<std::int64_t>(actuals.size()))},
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
    core_.bindInput(push, opref(guardedAlt(head)));
    spin(head, more);
    spin(more, done);
    spin(push, emitProduceAnswer(item));
    chain.push_back(head);
  } else {
    chain.push_back(emitProduceAnswer(answer));
  }
  for (std::size_t i = 0; i + 1 < chain.size(); ++i)
    spin(chain[i], chain[i + 1]);

  // Arguments evaluate left to right, the last landing on the call's ops.
  auto entry = std::expected<CellRef, CompileFailure>{chain.front()};
  for (std::size_t i = c.args.size(); i-- > 0;) {
    if (callee.predicate && isOpenArgument(*c.args[i])) {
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
    entry = emitBounded(*c.args[i], argCells[i], *entry);
    if (!entry) return entry;
  }
  return entry;
}

CellRef Compiler::emitProduceAnswer(const CellRef item) {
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
  spin(term, emitProduce(item));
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
  walksStreams_ = true;
  auto made     = [&]() -> abi::Result<abi::FunctionForm> {
    if (const auto request = importRequests_.find(name);
        request != importRequests_.end())
      return abi::importedFunction(core_, vm_, request->second, expected);
    const auto &parameters = procParams_[name];
    return abi::solutionFunction(
        core_, vm_, name, 0, parameters.size(),
        [&](zigzag::vortex::RoutineAssembler &as, std::span<const CellRef>,
            const std::span<const CellRef> arguments) {
          for (std::size_t i = 0; i < parameters.size(); ++i)
            as.op(OpcodeKind::Bind,
                      {as.constant(std::string_view{parameters[i]}), arguments[i]});
          as.op(OpcodeKind::Call, {procTargets_[name]});
          return procResultCells_[name];
        });
  }();
  if (!made)
    return fail(CompileError::UnsupportedConstruct,
                name + " as a function: " + made.error().message, loc);
  minted_.insert(minted_.end(), made->instructions.begin(),
                 made->instructions.end());
  if (made->holder)
    links_.push_back(
        {.holder = *made->holder, .id = made->id, .key = made->key});
  const CellRef closure = core_.arena().makeCell();
  const CellRef create  = mintOp(OpcodeKind::CreateClosure, "VICON_FUNCTION");
  core_.bindInput(create, made->descriptor);
  core_.bindOutput(create, closure);
  spin(create, emitProduceAnswer(closure));
  return create;
}

CellRef Compiler::emitExportStub(const ProcDecl &decl) {
  // The top-level call `p(a1, ..., an)` with each argument already in its
  // cell: the ABI writes the actuals onto the shell's input wings, the Binds
  // name them for the body, and the call's produce continuation copies the
  // result to the program's result cell and suspends at VICON_HALT.
  const CellRef retCont = emitProduce(procResultCells_[decl.name]);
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
    core_.bindInput(bind, core_.arena().makeCell(decl.params[i]));
    core_.bindInput(bind, actuals[i]);
    spin(bind, tail);
    tail = bind;
  }
  spin(shell, primeStreams(tail));
  return shell;
}

CellRef Compiler::primeStreams(const CellRef next) {
  if (!walksStreams_) return next;
  const CellRef claim = mintOp(OpcodeKind::StreamClear, "VICON_STREAM_OWNER");
  core_.bindOutput(claim, core_.arena().makeCell());
  spin(claim, next);
  return claim;
}

zigzag::vortex::abi::Result<zigzag::vortex::abi::ModuleBuilder>
Compiler::moduleOf(const CompiledProgram &program, std::string path,
                   std::string versionLabel) {
  namespace abi = zigzag::vortex::abi;
  if (program.exports.empty())
    return std::unexpected(abi::fault(
        zigzag::vortex::FaultKind::InvalidState,
        "the program was compiled without withExports(), so it has no stubs"));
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
    abi::Export exported{.key        = stub.name,
                         .kind       = abi::SymbolKind::Generator,
                         .definition = *def,
                         .routine    = std::move(routine)};
    if (auto added = made->addExport(exported); !added)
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
  procResultCells_.clear();
  killGuards_.clear();
  imports_.clear();
  importRequests_.clear();
  variables_.clear();
  walksStreams_ = !program.imports.empty();
  links_.clear();
  if (auto resolved = resolveImports(program); !resolved)
    return std::unexpected(resolved.error());
  const auto noteAssigned = [&](const Expr &expr) {
    if (const auto *op = std::get_if<EBinary>(&expr.node);
        op != nullptr &&
        (op->op == EBinary::Op::Assign || op->op == EBinary::Op::RevAssign))
      if (const auto *name = std::get_if<EIdent>(&op->left->node))
        variables_.insert(name->name);
  };
  for (const auto &decl : program.procedures) {
    variables_.insert(decl.params.begin(), decl.params.end());
    if (decl.body) eachExpression(*decl.body, noteAssigned);
  }
  for (const auto &statement : program.statements)
    if (statement) eachExpression(*statement, noteAssigned);

  // Register signatures first so calls (forward or recursive) can jump
  // through the indirection cell before its value is patched.
  for (const auto &decl : program.procedures) {
    procTargets_[decl.name]     = mintOp(OpcodeKind::Nop, "VICON_PROC_ENTRY");
    procParams_[decl.name]      = decl.params;
    procResultCells_[decl.name] = core_.arena().makeCell();
    GLEDITOR_LOG_DEBUG("vicon.compile", "registered procedure {}", decl.name);
  }

  auto entry = emitSequence(program.statements);
  if (!entry) {
    return std::unexpected(entry.error());
  }

  // Bodies produce into their result cell and bridge back to the caller's
  // continuation.
  for (const auto &decl : program.procedures) {
    procRes_  = procResultCells_[decl.name];
    auto body = emitInto(*decl.body, *procRes_, plumbing().retResolve);
    procRes_.reset();
    if (!body) {
      return std::unexpected(body.error());
    }
    // Link the entry Nop to the body now that it exists, so a call emitted
    // before the body resolves to it.
    spin(procTargets_[decl.name], *body);
    procEntries_[decl.name] = *body;
  }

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
                      .ops        = {}};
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
  program.statements.push_back(std::move(*expr));
  return compile(program);
}

} // namespace xanadu::vicon
