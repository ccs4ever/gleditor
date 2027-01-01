/**
 * @file logic_compile_builtins.cpp
 * @brief Card P2: control and arithmetic builtins (true, fail, !, is, the six
 * comparisons, \\+ and \\=) lowered to ordinary Vortex graph ops.
 *
 * Arithmetic is emitted over dereferenced terms: a constant leaf is a static
 * cell, a variable leaf is `Deref` plus a numeric type test, and each operator
 * is one VM arithmetic op. A variable bound at run time to a compound
 * (`E = 1+2, X is E`) takes the slow path through the internal `'$eval'/2`
 * clause predicate, which walks the term and calls back into `is`.
 */
#include <algorithm>
#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "common/xanadu/vortex/logic_compile.hpp"
#include "common/xanadu/vortex/module_link.hpp"

namespace zigzag::vortex::logic {

namespace {

constexpr std::string_view kNegation = "\\+";
/// `not/1`, the older spelling of `\\+/1`.
constexpr std::string_view kNegationWord   = "not";
constexpr std::string_view kNotUnifiable   = "\\=";
constexpr std::string_view kIs             = "is";
constexpr std::string_view kConjunction    = ",";
constexpr std::string_view kCut            = "!";
constexpr std::string_view kTrue           = "true";
constexpr std::string_view kWrite          = "write";
constexpr std::string_view kPrint          = "print";
constexpr std::string_view kWriteLine      = "writeln";
constexpr std::string_view kNewLine        = "nl";
constexpr std::string_view kFail           = "fail";
constexpr std::string_view kFalse          = "false";
constexpr std::string_view kLess           = "<";
constexpr std::string_view kGreater        = ">";
constexpr std::string_view kLessEqual      = "=<";
constexpr std::string_view kGreaterEqual   = ">=";
constexpr std::string_view kNumericEqual   = "=:=";
constexpr std::string_view kNumericUnequal = "=\\=";
// Internal names: the guards the stdlib's `'$eval'/2` clauses are written with.
constexpr std::string_view kNumberTest      = "$number";
constexpr std::string_view kEvalName        = "$eval";
constexpr std::string_view kVarTest         = "var";
constexpr std::string_view kNonvarTest      = "nonvar";
constexpr std::string_view kInternalVarTest = "$var";
constexpr std::string_view kRaise           = "$raise";
constexpr std::string_view kInstantiation   = "instantiation";

constexpr std::size_t kNoArguments = 0;
constexpr std::size_t kUnary       = 1;
constexpr std::size_t kBinary      = 2;

[[nodiscard]] bool isComparison(std::string_view name) {
  return name == kLess || name == kGreater || name == kLessEqual ||
         name == kGreaterEqual || name == kNumericEqual ||
         name == kNumericUnequal;
}

CellRef op1(CompileContext &ctx, FrameScope &scope, Chain &chain,
            OpcodeKind kind, CellRef a) {
  const CellRef out = newLocal(ctx, scope);
  const std::array<CellRef, 1> inputs{a};
  const std::array<CellRef, 1> outputs{out};
  appendOp(ctx, chain, kind, inputs, outputs);
  return out;
}

CellRef op2(CompileContext &ctx, FrameScope &scope, Chain &chain,
            OpcodeKind kind, CellRef a, CellRef b) {
  const CellRef out = newLocal(ctx, scope);
  const std::array<CellRef, 2> inputs{a, b};
  const std::array<CellRef, 1> outputs{out};
  appendOp(ctx, chain, kind, inputs, outputs);
  return out;
}

// Backtracks. A real Jump (not a branch on a constant) so the intent reads in a
// graph dump; its target is the shared Fail op itself.
void emitFailNow(CompileContext &ctx, FrameScope &scope, Chain &chain) {
  const std::array<CellRef, 1> inputs{scope.failOp};
  appendOp(ctx, chain, OpcodeKind::Jump, inputs);
}

// A failure to evaluate is an error, not a quiet backtrack: the query aborts
// with this text (the driver rethrows an Assert's message as a
// std::runtime_error, the way integer overflow already aborts).
void emitRaise(CompileContext &ctx, Chain &chain, std::string message) {
  const std::array<CellRef, 2> inputs{emitConstant(ctx, chain, false),
                                      emitConstant(ctx, chain, message)};
  appendOp(ctx, chain, OpcodeKind::Assert, inputs);
}

[[nodiscard]] std::string render(CompileContext &ctx, CellRef term) {
  return ctx.stdlib.renderTerm(term).value_or("?");
}

// Evaluates @p term into a slot that holds a number at run time, emitting the
// ops. @p site is the rendered goal, named by every error raised for it.
[[nodiscard]] CellRef emitEval(CompileContext &ctx, FrameScope &scope,
                               Chain &chain, CellRef term,
                               const std::string &site);

// A Bool: `bound` is an Int64 or a Double. IsNumber asks the value's own type,
// which is the one numeric test the instruction set offers; the arithmetic ops
// refuse an atom, a Bool or an unbound variable with a fault, so they cannot
// be used to find out.
[[nodiscard]] CellRef emitNumericTest(CompileContext &ctx, FrameScope &scope,
                                      Chain &chain, CellRef bound) {
  return op1(ctx, scope, chain, OpcodeKind::IsNumber, bound);
}

// A variable leaf holds a number at run time or is evaluated: a number takes
// the fast path; an unbound variable raises the instantiation error naming the
// goal; anything else goes to '$eval'(Var, Result), which raises for a
// non-number and otherwise binds Result to the value. The returned slot is the
// same local on every path, so the join needs no copy.
[[nodiscard]] CellRef emitVariableLeaf(CompileContext &ctx, FrameScope &scope,
                                       Chain &chain, CellRef variable,
                                       const std::string &site) {
  const CellRef slot = variableSlot(ctx, scope, chain, variable);
  const CellRef bound =
      emitForced(ctx, scope, chain,
                 op1(ctx, scope, chain, OpcodeKind::Deref, slot), false);
  const CellRef numeric = emitNumericTest(ctx, scope, chain, bound);

  // The call goal is built over two fresh placeholder variables that are then
  // mapped to the existing slots: makeTerm would otherwise link the clause's
  // own variable cell into a term rank.
  const CellRef argument = ctx.stdlib.makeVar();
  const CellRef result   = ctx.stdlib.makeVar();
  scope.variableSlots.emplace(argument, slot);
  const CellRef resultSlot = variableSlot(ctx, scope, chain, result);
  const CellRef goal       = ctx.stdlib.makeTerm(kEvalName, {argument, result});

  const Label done     = newLabel(ctx);
  const Label evaluate = newLabel(ctx);
  emitBranchIf(ctx, chain, numeric, done);
  const CellRef unbound = op1(ctx, scope, chain, OpcodeKind::IsVar, bound);
  emitBranchUnless(ctx, chain, unbound, evaluate);
  emitRaise(ctx, chain,
            "instantiation error: " + render(ctx, variable) +
                " is unbound in " + site);
  placeLabel(ctx, chain, evaluate);
  emitUserCall(ctx, scope, chain, PredicateKey{std::string(kEvalName), kBinary},
               goal);
  const std::array<CellRef, 1> inputs{resultSlot};
  const std::array<CellRef, 1> outputs{bound};
  appendOp(ctx, chain, OpcodeKind::Deref, inputs, outputs);
  placeLabel(ctx, chain, done);
  scope.variableSlots.erase(argument);
  scope.variableSlots.erase(result);
  return bound;
}

// `value` as a Double, whatever it was.
[[nodiscard]] CellRef asDouble(CompileContext &ctx, FrameScope &scope,
                               Chain &chain, CellRef value) {
  return op2(ctx, scope, chain, OpcodeKind::Add, value,
             emitConstant(ctx, chain, 0.0));
}

// `//`, `mod` and `rem` are of integers, as in ISO: a float is a type error,
// whole or not. Only of an integer is the difference with itself the integer 0.
void emitRequireInteger(CompileContext &ctx, FrameScope &scope, Chain &chain,
                        const CellRef value, const std::string &site) {
  if (ctx.core.arena().valueKindOf(value) == xanadu::ValueKind::Int64) return;
  const CellRef whole =
      op2(ctx, scope, chain, OpcodeKind::Eq,
          op2(ctx, scope, chain, OpcodeKind::Sub, value, value),
          emitConstant(ctx, chain, std::int64_t{0}));
  const Label proceed = newLabel(ctx);
  emitBranchIf(ctx, chain, whole, proceed);
  emitRaise(ctx, chain, "type error: a float is not an integer in " + site);
  placeLabel(ctx, chain, proceed);
}

// Raises on a zero divisor.
void emitNonZeroDivisor(CompileContext &ctx, FrameScope &scope, Chain &chain,
                        const CellRef divisor, const ScalarConstant &zero,
                        const std::string &site) {
  const CellRef nonZero = op2(ctx, scope, chain, OpcodeKind::Neq, divisor,
                              emitConstant(ctx, chain, zero));
  const Label proceed   = newLabel(ctx);
  emitBranchIf(ctx, chain, nonZero, proceed);
  emitRaise(ctx, chain, "evaluation error: zero divisor in " + site);
  placeLabel(ctx, chain, proceed);
}

// The VM's Mod keeps the dividend's sign (rem); `mod` takes the divisor's, so
// a non-zero remainder whose sign differs from the divisor's is shifted by it.
[[nodiscard]] CellRef emitFlooredMod(CompileContext &ctx, FrameScope &scope,
                                     Chain &chain, CellRef left,
                                     CellRef divisor) {
  const CellRef zero = emitConstant(ctx, chain, std::int64_t{0});
  const CellRef remainder =
      op2(ctx, scope, chain, OpcodeKind::Mod, left, divisor);
  const CellRef nonZero =
      op2(ctx, scope, chain, OpcodeKind::Neq, remainder, zero);
  const CellRef remNeg =
      op2(ctx, scope, chain, OpcodeKind::Lt, remainder, zero);
  const CellRef divNeg = op2(ctx, scope, chain, OpcodeKind::Lt, divisor, zero);
  const CellRef differ =
      op2(ctx, scope, chain, OpcodeKind::Neq, remNeg, divNeg);
  const CellRef shift =
      op2(ctx, scope, chain, OpcodeKind::And, nonZero, differ);
  const Label keep = newLabel(ctx);
  emitBranchUnless(ctx, chain, shift, keep);
  const std::array<CellRef, 2> inputs{remainder, divisor};
  const std::array<CellRef, 1> outputs{remainder};
  appendOp(ctx, chain, OpcodeKind::Add, inputs, outputs);
  placeLabel(ctx, chain, keep);
  return remainder;
}

[[nodiscard]] std::optional<CellRef>
emitCompound(CompileContext &ctx, FrameScope &scope, Chain &chain, CellRef term,
             std::string_view functor, const std::string &site) {
  const auto args = ctx.stdlib.argumentsOf(term);
  if (args.size() == kUnary && (functor == "-" || functor == "+")) {
    const CellRef operand = emitEval(ctx, scope, chain, args[0], site);
    if (functor == "+") return operand;
    return op1(ctx, scope, chain, OpcodeKind::Neg, operand);
  }
  if (args.size() != kBinary) return std::nullopt;
  const bool known = functor == "+" || functor == "-" || functor == "*" ||
                     functor == "/" || functor == "//" || functor == "mod" ||
                     functor == "rem";
  if (!known) return std::nullopt;

  const CellRef left  = emitEval(ctx, scope, chain, args[0], site);
  const CellRef right = emitEval(ctx, scope, chain, args[1], site);

  if (functor == "+")
    return op2(ctx, scope, chain, OpcodeKind::Add, left, right);
  if (functor == "-")
    return op2(ctx, scope, chain, OpcodeKind::Sub, left, right);
  if (functor == "*")
    return op2(ctx, scope, chain, OpcodeKind::Mul, left, right);
  if (functor == "/") {
    // The VM's Div is integer division on two integers and answers 0 for a
    // zero divisor; `/` is always a float quotient.
    const CellRef dividend = asDouble(ctx, scope, chain, left);
    const CellRef divisor  = asDouble(ctx, scope, chain, right);
    emitNonZeroDivisor(ctx, scope, chain, divisor, 0.0, site);
    return op2(ctx, scope, chain, OpcodeKind::Div, dividend, divisor);
  }
  emitRequireInteger(ctx, scope, chain, left, site);
  emitRequireInteger(ctx, scope, chain, right, site);
  emitNonZeroDivisor(ctx, scope, chain, right, std::int64_t{0}, site);
  if (functor == "mod") return emitFlooredMod(ctx, scope, chain, left, right);
  if (functor == "rem")
    return op2(ctx, scope, chain, OpcodeKind::Mod, left, right);
  const CellRef quotient  = newLocal(ctx, scope);
  const CellRef remainder = newLocal(ctx, scope);
  const std::array<CellRef, 2> inputs{left, right};
  const std::array<CellRef, 2> outputs{quotient, remainder};
  appendOp(ctx, chain, OpcodeKind::DivMod, inputs, outputs);
  return quotient;
}

CellRef emitEval(CompileContext &ctx, FrameScope &scope, Chain &chain,
                 CellRef term, const std::string &site) {
  const auto actual = ctx.stdlib.deref(term);
  if (!actual) throw LogicRefusal("arithmetic operand is not a cell");
  if (ctx.stdlib.isVar(*actual))
    return emitVariableLeaf(ctx, scope, chain, *actual, site);

  auto &arena = ctx.core.arena();
  switch (arena.valueKindOf(*actual)) {
  case xanadu::ValueKind::Int64:
    if (const auto v = arena.asInt64(*actual))
      return emitConstant(ctx, chain, *v);
    break;
  case xanadu::ValueKind::Double:
    if (const auto v = arena.asDouble(*actual))
      return emitConstant(ctx, chain, *v);
    break;
  default:
    break;
  }

  if (const auto functor = ctx.stdlib.functorOf(*actual);
      functor && !ctx.stdlib.argumentsOf(*actual).empty()) {
    if (const auto value =
            emitCompound(ctx, scope, chain, *actual, *functor, site))
      return *value;
  }
  // An atom (quoted digits included), a Bool or an unknown functor. The raise
  // always aborts; the constant only keeps the surrounding ops well formed.
  emitRaise(ctx, chain,
            "type error: " + render(ctx, *actual) + " is not a number in " +
                site);
  return emitConstant(ctx, chain, std::int64_t{0});
}

void emitIs(CompileContext &ctx, FrameScope &scope, Chain &chain,
            CellRef goal) {
  const auto args     = ctx.stdlib.argumentsOf(goal);
  const CellRef value = emitEval(ctx, scope, chain, args[1], render(ctx, goal));
  const CellRef target = emitTerm(ctx, scope, chain, args[0]);
  emitUnifyOrFail(ctx, scope, chain, target, value);
}

void emitComparison(CompileContext &ctx, FrameScope &scope, Chain &chain,
                    const PredicateKey &key, CellRef goal) {
  const auto args        = ctx.stdlib.argumentsOf(goal);
  const std::string site = render(ctx, goal);
  const CellRef left     = emitEval(ctx, scope, chain, args[0], site);
  const CellRef right    = emitEval(ctx, scope, chain, args[1], site);
  CellRef holds{};
  if (key.name == kLess) {
    holds = op2(ctx, scope, chain, OpcodeKind::Lt, left, right);
  } else if (key.name == kGreater) {
    holds = op2(ctx, scope, chain, OpcodeKind::Gt, left, right);
  } else if (key.name == kLessEqual) {
    holds = op2(ctx, scope, chain, OpcodeKind::Lte, left, right);
  } else if (key.name == kGreaterEqual) {
    holds = op2(ctx, scope, chain, OpcodeKind::Gte, left, right);
  } else if (key.name == kNumericEqual) {
    // Eq compares variants, so 1 =:= 1.0 would be false; Lte and Gte compare
    // numerically and stay exact on two integers.
    const CellRef below = op2(ctx, scope, chain, OpcodeKind::Lte, left, right);
    const CellRef above = op2(ctx, scope, chain, OpcodeKind::Gte, left, right);
    holds               = op2(ctx, scope, chain, OpcodeKind::And, below, above);
  } else {
    const CellRef below = op2(ctx, scope, chain, OpcodeKind::Lt, left, right);
    const CellRef above = op2(ctx, scope, chain, OpcodeKind::Gt, left, right);
    holds               = op2(ctx, scope, chain, OpcodeKind::Or, below, above);
  }
  emitFailUnless(ctx, scope, chain, holds);
}

// '$number', '$var', var and nonvar: one VM test on the dereferenced argument.
void emitTypeTest(CompileContext &ctx, FrameScope &scope, Chain &chain,
                  const PredicateKey &key, CellRef argument) {
  if (key.name == kRaise) {
    // The inner operands of a runtime-bound expression, where the goal text is
    // no longer known; the top-level goal is named by the static checks.
    emitRaise(ctx, chain,
              ctx.stdlib.functorOf(argument) == kInstantiation
                  ? "instantiation error: unbound variable in an arithmetic "
                    "expression"
                  : "type error: a non-number in an arithmetic expression");
    return;
  }
  const CellRef term = emitTerm(ctx, scope, chain, argument);
  if (key.name == kNumberTest) {
    const CellRef bound =
        emitForced(ctx, scope, chain,
                   op1(ctx, scope, chain, OpcodeKind::Deref, term), false);
    emitFailUnless(ctx, scope, chain,
                   emitNumericTest(ctx, scope, chain, bound));
    return;
  }
  const CellRef unbound = op1(ctx, scope, chain, OpcodeKind::IsVar, term);
  emitFailUnless(ctx, scope, chain,
                 key.name == kNonvarTest
                     ? op1(ctx, scope, chain, OpcodeKind::Not, unbound)
                     : unbound);
}

// The variables of @p term, each once, depth first.
void collectTermVariables(CompileContext &ctx, CellRef term,
                          std::vector<CellRef> &out) {
  if (ctx.stdlib.isVar(term)) {
    if (!std::ranges::contains(out, term)) out.push_back(term);
    return;
  }
  for (const CellRef argument : ctx.stdlib.argumentsOf(term))
    collectTermVariables(ctx, argument, out);
}

// `not G` is the checked negation: every variable of G must be bound when it
// runs, since with one unbound the answer depends on which bindings happen to
// exist rather than on G. `\+ G` keeps Prolog's meaning, where a variable
// local to G (`\+ \+ p(X)`, `\+ (p(Y), Y > X)`) is the point.
void emitFlounderGuard(CompileContext &ctx, FrameScope &scope, Chain &chain,
                       CellRef goal) {
  std::vector<CellRef> variables;
  collectTermVariables(ctx, goal, variables);
  for (const CellRef variable : variables) {
    const CellRef slot    = variableSlot(ctx, scope, chain, variable);
    const CellRef bound   = op1(ctx, scope, chain, OpcodeKind::Deref, slot);
    const CellRef unbound = op1(ctx, scope, chain, OpcodeKind::IsVar, bound);
    const Label ok        = newLabel(ctx);
    emitBranchUnless(ctx, chain, unbound, ok);
    emitRaise(ctx, chain,
              "floundered negation: " + render(ctx, variable) +
                  " is unbound in not(" + render(ctx, goal) + ")");
    placeLabel(ctx, chain, ok);
  }
}

} // namespace

// `\+ G` and `\=` share the shape: push a CONT choice, run a test that FAILS
// when the goal does not hold (backtracking into CONT, which rolls the test's
// bindings back and continues), and when the test succeeds cut CONT away and
// fail. The caller supplies the test, emitted inside the negation scope.
void emitNegation(CompileContext &ctx, FrameScope &scope, Chain &chain,
                  const std::function<void()> &test) {
  const NegationScope negation = openNegationScope(ctx, scope, chain);
  const Label cont             = newLabel(ctx);
  emitChoice(ctx, chain, cont);
  test();
  closeNegationScope(scope, negation);
  emitCutTo(ctx, chain, negation.barrier);
  emitFailNow(ctx, scope, chain);
  placeLabel(ctx, chain, cont);
}

namespace {

[[nodiscard]] bool isPrinting(const PredicateKey &key) {
  if (key.arity == kNoArguments) return key.name == kNewLine;
  return key.arity == kUnary &&
         (key.name == kWrite || key.name == kPrint || key.name == kWriteLine);
}

/// Asks the host to print the goal's term, if it has one, and the end of the
/// line where the goal writes one. Backtracking does not take it back.
void emitPrinting(CompileContext &ctx, FrameScope &scope, Chain &chain,
                  const PredicateKey &key,
                  const std::span<const CellRef> args) {
  std::vector<CellRef> inputs{
      emitConstant(ctx, chain, std::string{kOutputService})};
  if (!args.empty())
    inputs.push_back(emitForced(ctx, scope, chain,
                                emitTerm(ctx, scope, chain, args[0]), true));
  if (key.name == kWriteLine || key.name == kNewLine)
    inputs.push_back(emitConstant(ctx, chain, std::string{"\n"}));
  appendOp(ctx, chain, OpcodeKind::HostRequest, inputs);
}

} // namespace

static bool isNegation(std::string_view name) {
  return name == kNegation || name == kNegationWord;
}

bool isControlBuiltin(const PredicateKey &key) {
  if (isPrinting(key)) return true;
  if (key.arity == kNoArguments)
    return key.name == kTrue || key.name == kFail || key.name == kFalse ||
           key.name == kCut;
  if (key.arity == kUnary)
    return isNegation(key.name) || key.name == kNumberTest ||
           key.name == kInternalVarTest || key.name == kRaise ||
           key.name == kVarTest || key.name == kNonvarTest;
  if (key.arity == kBinary)
    return key.name == kIs || key.name == kNotUnifiable ||
           key.name == kConjunction || isComparison(key.name);
  return false;
}

void emitControlBuiltin(CompileContext &ctx, FrameScope &scope, Chain &chain,
                        const PredicateKey &key, CellRef goal) {
  if (!isControlBuiltin(key)) refuseUnlowered("P2", "builtin " + key.display());
  if (key.name == kTrue) return;
  if (key.name == kFail || key.name == kFalse) {
    emitFailNow(ctx, scope, chain);
    return;
  }
  if (key.name == kCut) {
    emitCut(ctx, scope, chain);
    return;
  }
  const auto args = ctx.stdlib.argumentsOf(goal);
  if (isPrinting(key)) {
    emitPrinting(ctx, scope, chain, key, args);
    return;
  }
  if (key.arity == kUnary && !isNegation(key.name)) {
    emitTypeTest(ctx, scope, chain, key, args[0]);
    return;
  }
  if (key.name == kIs) {
    emitIs(ctx, scope, chain, goal);
  } else if (key.name == kConjunction) {
    // Only reachable as a goal argument (`\+ (a, b)`); a clause body is
    // already a goal list. The old solver found no predicate named "," and
    // failed, which made every negated conjunction succeed.
    emitGoal(ctx, scope, chain, args[0]);
    emitGoal(ctx, scope, chain, args[1]);
  } else if (isNegation(key.name)) {
    if (key.name == kNegationWord)
      emitFlounderGuard(ctx, scope, chain, args[0]);
    emitNegation(ctx, scope, chain,
                 [&] { emitGoal(ctx, scope, chain, args[0]); });
  } else if (key.name == kNotUnifiable) {
    emitNegation(ctx, scope, chain, [&] {
      const CellRef left  = emitTerm(ctx, scope, chain, args[0]);
      const CellRef right = emitTerm(ctx, scope, chain, args[1]);
      emitUnifyOrFail(ctx, scope, chain, left, right);
    });
  } else {
    emitComparison(ctx, scope, chain, key, goal);
  }
}

std::optional<ForeignPredicate>
foreignPredicateOf(const VortexVM &vm, const abi::ResolvedLink &link,
                   std::string label) {
  if (link.variadic || link.minFormals != link.maxFormals ||
      link.resultPorts > 1)
    return std::nullopt;
  ForeignPredicate out{.descriptor   = link.descriptor,
                       .closure      = link.form == abi::CallForm::Closure,
                       .cellPorts    = {},
                       .streamAnswer = true,
                       .label        = std::move(label),
                       .binding      = std::nullopt,
                       .image        = link.image,
                       .lazyAnswers  = link.lazyAnswers,
                       .lazyFormals  = {},
                       .predicate    = link.predicate()};
  for (std::size_t formal = 0; formal < link.maxFormals; ++formal)
    out.lazyFormals.push_back(link.takesLazy(formal));
  if (!out.closure) {
    const auto frame = vm.frameDescriptor(link.descriptor);
    if (!frame) return std::nullopt;
    for (const auto &port : frame->argumentPorts)
      out.cellPorts.push_back(port.kind == FramePortKind::Cell);
    out.streamAnswer = frame->resultPorts.empty() ||
                       frame->resultPorts.front().kind == FramePortKind::Stream;
  }
  return out;
}

PredicateKey foreignKey(std::string name, const abi::ResolvedLink &link) {
  return PredicateKey{.name  = std::move(name),
                      .arity = link.minFormals + (link.predicate() ? 0 : 1)};
}

namespace {

/// Whether @p term is an expression an argument passes the value of: a
/// compound that emitEval evaluates.
[[nodiscard]] bool isArithmetic(CompileContext &ctx, const CellRef term) {
  const auto functor = ctx.stdlib.functorOf(term);
  const auto arity   = ctx.stdlib.argumentsOf(term).size();
  if (!functor) return false;
  const std::string_view name = *functor;
  if (arity == kUnary) return name == "-" || name == "+";
  return arity == kBinary &&
         (name == "+" || name == "-" || name == "*" || name == "/" ||
          name == "//" || name == "mod" || name == "rem");
}

/// The value a goal's variable is bound to when the goal runs, or a raise
/// when it is still unbound.
[[nodiscard]] CellRef emitBoundVariable(CompileContext &ctx, FrameScope &scope,
                                        Chain &chain, const CellRef variable,
                                        const std::string &site,
                                        const bool whole) {
  const CellRef slot  = variableSlot(ctx, scope, chain, variable);
  const CellRef bound = op1(ctx, scope, chain, OpcodeKind::Deref, slot);
  const CellRef open  = op1(ctx, scope, chain, OpcodeKind::IsVar, bound);
  const Label ready   = newLabel(ctx);
  emitBranchUnless(ctx, chain, open, ready);
  emitRaise(ctx, chain,
            "instantiation error: " + render(ctx, variable) +
                " is unbound in " + site);
  placeLabel(ctx, chain, ready);
  return whole ? emitForced(ctx, scope, chain, bound, true) : bound;
}

constexpr std::string_view kTrueAtom  = "true";
constexpr std::string_view kFalseAtom = "false";

/// The Boolean the atom @p term stands for, when it is `true` or `false`.
[[nodiscard]] std::optional<bool> booleanAtom(CompileContext &ctx,
                                              const CellRef term) {
  if (!ctx.stdlib.argumentsOf(term).empty()) return std::nullopt;
  const auto name = ctx.stdlib.functorOf(term);
  if (name == kTrueAtom) return true;
  if (name == kFalseAtom) return false;
  return std::nullopt;
}

} // namespace

CellRef emitBooleanArgument(CompileContext &ctx, FrameScope &scope,
                            Chain &chain, const CellRef value) {
  const CellRef passed = newLocal(ctx, scope);
  const std::array<CellRef, 1> out{passed};
  const Label done = newLabel(ctx);
  for (const bool truth : {true, false}) {
    const Label other  = newLabel(ctx);
    const CellRef same = op2(
        ctx, scope, chain, OpcodeKind::Eq, value,
        emitConstant(ctx, chain, std::string{truth ? kTrueAtom : kFalseAtom}));
    emitBranchUnless(ctx, chain, same, other);
    const std::array<CellRef, 1> in{emitConstant(ctx, chain, truth)};
    appendOp(ctx, chain, OpcodeKind::CopyCellRefs, in, out);
    emitJump(ctx, chain, done);
    placeLabel(ctx, chain, other);
  }
  const std::array<CellRef, 1> in{value};
  appendOp(ctx, chain, OpcodeKind::CopyCellRefs, in, out);
  placeLabel(ctx, chain, done);
  return passed;
}

namespace {

/// A stream of the values of @p value where a routine takes a list: the
/// elements of a Prolog list, or the one value anything else is.
[[nodiscard]] CellRef emitListItems(CompileContext &ctx, FrameScope &scope,
                                    Chain &chain, const CellRef value) {
  const auto &dims     = ctx.core.dims();
  const CellRef one    = emitConstant(ctx, chain, std::int64_t{1});
  const CellRef stream = newLocal(ctx, scope);
  const CellRef at     = newLocal(ctx, scope);
  const std::array<CellRef, 1> streamOut{stream};
  const std::array<CellRef, 1> atOut{at};
  const auto follow = [&](const CellRef from, const CellRef dimension,
                          const CellRef to) {
    const std::array<CellRef, 3> in{from, dimension, one};
    const std::array<CellRef, 1> out{to};
    appendOp(ctx, chain, OpcodeKind::Link, in, out);
  };
  const auto append = [&](const CellRef item) {
    const std::array<CellRef, 1> in{item};
    appendOp(ctx, chain, OpcodeKind::StreamAppend, in, streamOut);
  };
  // Structural nil is a `[]` term whose d.nil link names itself, or the
  // canonical empty-list cell. A user string "[]" is neither, and neither is
  // a cell that merely carries a d.role self-link.
  const CellRef nilDim = ctx.core.findOrMintDimension(zigzag::kNilDimension);
  const auto structuralNil = [&](const CellRef cell) {
    const CellRef neighbor = newLocal(ctx, scope);
    follow(cell, nilDim, neighbor);
    const CellRef present =
        op2(ctx, scope, chain, OpcodeKind::SameCell, neighbor, neighbor);
    const CellRef same =
        op2(ctx, scope, chain, OpcodeKind::SameCell, cell, neighbor);
    const CellRef marked =
        op2(ctx, scope, chain, OpcodeKind::And, present, same);
    const CellRef canonical = op2(ctx, scope, chain, OpcodeKind::SameCell, cell,
                                  ctx.core.emptyListCell());
    return op2(ctx, scope, chain, OpcodeKind::Or, marked, canonical);
  };
  const Label again    = newLabel(ctx);
  const Label noFields = newLabel(ctx);
  const Label other    = newLabel(ctx);
  const Label single   = newLabel(ctx);
  const Label done     = newLabel(ctx);
  // Only the initial value may stand for itself. Once a cons is consumed the
  // list must end in structural nil, so a bad tail fails instead of becoming
  // one more value.
  const CellRef taken = newLocal(ctx, scope);
  const std::array<CellRef, 1> takenOut{taken};
  const std::array<CellRef, 1> noneTaken{emitConstant(ctx, chain, false)};
  const std::array<CellRef, 1> someTaken{emitConstant(ctx, chain, true)};
  appendOp(ctx, chain, OpcodeKind::StreamClear, {}, streamOut);
  appendOp(ctx, chain, OpcodeKind::CopyCellRefs, noneTaken, takenOut);
  const std::array<CellRef, 1> given{value};
  appendOp(ctx, chain, OpcodeKind::CopyCellRefs, given, atOut);
  placeLabel(ctx, chain, again);
  const CellRef cell = op1(ctx, scope, chain, OpcodeKind::Deref, at);
  const CellRef head = newLocal(ctx, scope);
  follow(cell, dims.grab, head);
  emitBranchUnless(ctx, chain,
                   op2(ctx, scope, chain, OpcodeKind::SameCell, head, head),
                   noFields);
  emitBranchUnless(ctx, chain,
                   op2(ctx, scope, chain, OpcodeKind::Eq, cell,
                       emitConstant(ctx, chain, std::string{"."})),
                   other);
  append(op1(ctx, scope, chain, OpcodeKind::Deref, head));
  appendOp(ctx, chain, OpcodeKind::CopyCellRefs, someTaken, takenOut);
  follow(head, dims.step, at);
  emitJump(ctx, chain, again);
  placeLabel(ctx, chain, noFields);
  emitBranchUnless(ctx, chain, structuralNil(cell), other);
  emitJump(ctx, chain, done);
  placeLabel(ctx, chain, other);
  emitBranchUnless(ctx, chain, taken, single);
  emitFailNow(ctx, scope, chain);
  placeLabel(ctx, chain, single);
  append(cell);
  placeLabel(ctx, chain, done);
  return stream;
}

} // namespace

void emitUnifyAnswer(CompileContext &ctx, FrameScope &scope, Chain &chain,
                     const CellRef target, const CellRef item,
                     const bool mayBeLazy) {
  const Label done = newLabel(ctx);
  if (mayBeLazy) {
    // One not evaluated is unified as it is: a Boolean it gives later unifies
    // with the atom.
    const Label known = newLabel(ctx);
    emitBranchUnless(ctx, chain, emitIsUnevaluated(ctx, scope, chain, item),
                     known);
    emitUnifyOrFail(ctx, scope, chain, target, item);
    emitJump(ctx, chain, done);
    placeLabel(ctx, chain, known);
  }
  for (const bool truth : {true, false}) {
    const Label other  = newLabel(ctx);
    const CellRef same = op2(ctx, scope, chain, OpcodeKind::Eq, item,
                             emitConstant(ctx, chain, truth));
    emitBranchUnless(ctx, chain, same, other);
    emitUnifyOrFail(
        ctx, scope, chain, target,
        emitConstant(ctx, chain, std::string{truth ? kTrueAtom : kFalseAtom}));
    emitJump(ctx, chain, done);
    placeLabel(ctx, chain, other);
  }
  emitUnifyOrFail(ctx, scope, chain, target, item);
  placeLabel(ctx, chain, done);
}

CellRef emitStreamOf(CompileContext &ctx, FrameScope &scope, Chain &chain,
                     const std::optional<CellRef> value) {
  const CellRef stream = newLocal(ctx, scope);
  const std::array<CellRef, 1> out{stream};
  appendOp(ctx, chain, OpcodeKind::StreamClear, {}, out);
  if (value) {
    const std::array<CellRef, 1> in{*value};
    appendOp(ctx, chain, OpcodeKind::StreamAppend, in, out);
  }
  return stream;
}

CellRef emitEachItem(CompileContext &ctx, FrameScope &scope, Chain &chain,
                     const CellRef answer) {
  // The relation goal's retry, over the answer's iterator: it advances
  // before the choice point, so a retry takes the next item.
  const CellRef iterator = newLocal(ctx, scope);
  const std::array<CellRef, 1> answerIn{answer};
  const std::array<CellRef, 1> iteratorOut{iterator};
  appendOp(ctx, chain, OpcodeKind::StreamBegin, answerIn, iteratorOut);
  const Label next = newLabel(ctx);
  placeLabel(ctx, chain, next);
  const CellRef item    = newLocal(ctx, scope);
  const CellRef present = newLocal(ctx, scope);
  const std::array<CellRef, 1> iteratorIn{iterator};
  const std::array<CellRef, 2> itemOut{item, present};
  appendOp(ctx, chain, OpcodeKind::IteratorNext, iteratorIn, itemOut);
  emitFailUnless(ctx, scope, chain, present);
  emitChoice(ctx, chain, next);
  return item;
}

void emitForeignGoal(CompileContext &ctx, FrameScope &scope, Chain &chain,
                     const PredicateKey &key, const CellRef goal) {
  const ForeignPredicate &foreign = ctx.foreign.at(key);
  const auto args                 = ctx.stdlib.argumentsOf(goal);
  if (args.empty() && !foreign.predicate)
    throw LogicRefusal("foreign predicate " + key.display() +
                       " has no argument for its answer");
  const std::string site = render(ctx, goal);
  const auto streamOf    = [&](const std::optional<CellRef> value) {
    return emitStreamOf(ctx, scope, chain, value);
  };

  std::vector<CellRef> actuals;
  const std::size_t passed =
      foreign.predicate ? args.size() : args.size() - std::size_t{1};
  for (std::size_t i = 0; i < passed; ++i) {
    const auto actual = ctx.stdlib.deref(args[i]);
    if (!actual) throw LogicRefusal("argument of " + site + " is not a cell");
    CellRef value{};
    const bool function =
        i < foreign.parameters.size() &&
        foreign.parameters[i].kind == abi::SignatureType::Kind::Function;
    if (function && (!foreign.predicate || !ctx.stdlib.isVar(*actual))) {
      value =
          emitFunctionValue(ctx, scope, chain, *actual, foreign.parameters[i]);
    } else if (foreign.predicate) {
      value = emitTerm(ctx, scope, chain, *actual);
      // The frame of a signed call looks at an argument it has a type for.
      if (i < foreign.lazyFormals.size() && !foreign.lazyFormals[i])
        value = emitForced(ctx, scope, chain, value, true);
    } else if (ctx.lazy && ctx.stdlib.isVar(*actual) &&
               i < foreign.lazyFormals.size() && foreign.lazyFormals[i]) {
      // A lazy value goes over as it is where the callee takes one.
      value                = newLocal(ctx, scope);
      const Label evaluate = newLabel(ctx);
      const Label done     = newLabel(ctx);
      const CellRef slot   = variableSlot(ctx, scope, chain, *actual);
      const CellRef held   = op1(ctx, scope, chain, OpcodeKind::Deref, slot);
      const std::array<CellRef, 1> out{value};
      const auto give = [&](const CellRef from) {
        const std::array<CellRef, 1> in{from};
        appendOp(ctx, chain, OpcodeKind::CopyCellRefs, in, out);
      };
      emitBranchUnless(ctx, chain, emitIsUnevaluated(ctx, scope, chain, slot),
                       evaluate);
      give(held);
      emitJump(ctx, chain, done);
      placeLabel(ctx, chain, evaluate);
      give(emitBooleanArgument(
          ctx, scope, chain,
          emitBoundVariable(ctx, scope, chain, *actual, site, false)));
      placeLabel(ctx, chain, done);
    } else if (ctx.stdlib.isVar(*actual)) {
      value = emitBooleanArgument(
          ctx, scope, chain,
          emitBoundVariable(ctx, scope, chain, *actual, site, true));
    } else if (isArithmetic(ctx, *actual)) {
      value = emitEval(ctx, scope, chain, *actual, site);
    } else if (const auto truth = booleanAtom(ctx, *actual)) {
      value = emitConstant(ctx, chain, *truth);
    } else {
      const bool lazily =
          i < foreign.lazyFormals.size() && foreign.lazyFormals[i];
      const CellRef term = emitTerm(ctx, scope, chain, *actual);
      value = lazily ? term : emitForced(ctx, scope, chain, term, true);
    }
    const bool cellPort = i < foreign.cellPorts.size() && foreign.cellPorts[i];
    // A routine's stream port takes a list; a function's takes its values.
    const bool listPort = i < foreign.cellPorts.size() && !cellPort;
    actuals.push_back(cellPort ? value
                      : listPort && !foreign.whole
                          ? emitListItems(ctx, scope, chain, value)
                          : streamOf(value));
  }

  const CellRef answer =
      foreign.streamAnswer ? streamOf(std::nullopt) : newLocal(ctx, scope);
  const std::array<CellRef, 1> answerOut{answer};
  // Through a binding the call is a LinkedCallEach whose first operand
  // refers to the binding row, so a generator's answers come one at a time,
  // each on a retry of the goal; otherwise it enters the descriptor
  // directly.
  std::optional<CellRef> holder;
  if (foreign.image && !foreign.binding)
    throw LogicRefusal(foreign.label +
                       " runs in a module instance's image of its module, and "
                       "the goal has no link to it");
  if (foreign.binding) {
    holder = ctx.core.makeReference(*foreign.binding);
    if (!holder)
      throw LogicRefusal("cannot refer to the binding of " + foreign.label);
  }
  std::vector<CellRef> inputs;
  if (!foreign.closure) {
    inputs.push_back(holder.value_or(foreign.descriptor));
    inputs.insert(inputs.end(), actuals.begin(), actuals.end());
    appendOp(ctx, chain,
             holder ? OpcodeKind::LinkedCallEach : OpcodeKind::InvokeFrame,
             inputs, answerOut);
  } else {
    CellRef closure = holder.value_or(CellRef{});
    if (!holder) {
      closure = newLocal(ctx, scope);
      const std::array<CellRef, 1> descriptor{foreign.descriptor};
      const std::array<CellRef, 1> closureOut{closure};
      appendOp(ctx, chain, OpcodeKind::CreateClosure, descriptor, closureOut);
    }
    inputs.push_back(closure);
    auto mode = static_cast<std::int64_t>(ClosureCallMode::Explicit);
    if (ctx.lazy && foreign.lazyAnswers)
      mode |= callAnswerLazy | callAnswerEach;
    else if (ctx.lazy && foreign.predicate)
      mode |= callAnswerLazy;
    inputs.push_back(emitConstant(ctx, chain, mode));
    inputs.push_back(streamOf(std::nullopt));
    inputs.push_back(
        emitConstant(ctx, chain, static_cast<std::int64_t>(actuals.size())));
    for (const CellRef actual : actuals) {
      inputs.push_back(emitConstant(ctx, chain, std::string{}));
      inputs.push_back(actual);
    }
    appendOp(ctx, chain,
             holder ? OpcodeKind::LinkedCallEach : OpcodeKind::ApplyClosure,
             inputs, answerOut);
  }

  // A predicate has bound the goal's variables itself.
  if (foreign.predicate) return;

  const CellRef item =
      foreign.streamAnswer ? emitEachItem(ctx, scope, chain, answer) : answer;
  const CellRef target = emitTerm(ctx, scope, chain, args.back());
  emitUnifyAnswer(ctx, scope, chain, target, item,
                  foreign.lazyAnswers && ctx.lazy);
}

} // namespace zigzag::vortex::logic
