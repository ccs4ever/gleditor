/**
 * @file lower_import.cpp
 * @brief `import 'path' (name ...)` in VPL (OAF-23 step 2): an export of
 *        another module used as a verb, `f x`, `x f y` or `f[a; b; c]`.
 *
 * An argument passes as a stream of its cells in the order the view presents
 * them (a scalar is a stream of one), or as the cell itself where the callee's
 * port takes a Cell. A matrix passes as one list of its rows, and an enclosed
 * value as one list of its cells. `f` alone passes none, which is how another
 * program's view is read: a view is called through the Generator that yields
 * the cells it presents (emitViewCells).
 *
 * Several answers become a fresh rank on d.1 whose cells hold copies of them,
 * and one becomes a scalar, a rank for a list, or a matrix for a list of equal
 * rows, where a signature says so. A tuple, a constructor and a list inside a
 * list stand in a rank as one cell that names the term (a box): VPL passes it
 * on whole and `std:term` takes it apart.
 *
 * `f¨ v`, `f/ v`, `f\ v` and `a ∘.f b` call the verb once per cell or pair.
 *
 * A module build lowers the call to a LinkedCall whose holder becomes a
 * binding row of the manifest. A plain compile has no manifest: the callee's
 * descriptor is on this core, so the call enters it directly.
 */
#include <algorithm>
#include <array>
#include <cstdint>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

#include "common/xanadu/shape_literal.hpp"
#include "common/xanadu/vortex/signed_call.hpp"
#include "common/xanadu/vpl/compiler.hpp"
#include "common/xanadu/vpl/execution.hpp"
#include "common/xanadu/vpl/graph_emit.hpp"
#include "common/xanadu/vpl/lower_decls.hpp"
#include "common/xanadu/vpl/lower_support.hpp"
#include "common/xanadu/zigzag/query_scalar.hpp"

namespace xanadu::vpl {

namespace abi = zigzag::vortex::abi;

namespace {

/// Several answers are collected by the call itself (lowerImportedCall), which
/// can stop the callee after the first few.
abi::AnswerMode modeOf(const std::string &signature) {
  const auto written = abi::parseSignature(signature);
  return written && written->count == abi::AnswerCount::Any
             ? abi::AnswerMode::Each
             : abi::AnswerMode::Keep;
}

} // namespace

Parser::IsValue importedValues(const zigzag::vortex::VortexVM &vm) {
  return [&vm](const std::string &path, const std::string &name) {
    const auto target =
        abi::findImportTarget(vm, path, abi::ExportKey{name}, "this program");
    return target && target->link.maxFormals == 0 && !target->link.variadic;
  };
}

void VPLCompiler::resolveImports(const Program &program) {
  importedVerbs_.clear();
  importRequests_.clear();
  auto declarations = program.imports();
  // What another language gets for a dimension with a '-' is made by a routine,
  // which the program imports when it writes one, not when an earlier program
  // did.
  const auto isNegward = [](const auto &named) {
    return std::ranges::any_of(named.second,
                               [](const zigzag::DirectedDim &each) {
                                 return each.dir == zigzag::DimVector::NEG;
                               });
  };
  if (!declarations.empty() &&
      std::ranges::any_of(varDimensionValues_, isNegward)) {
    ShapeRoutines routines;
    const auto step = routines.use("step");
    if (std::ranges::none_of(declarations, [&](const auto &declaration) {
          return std::ranges::any_of(declaration.names, [&](const auto &name) {
            return name.local == step;
          });
        }))
      declarations.push_back({.modulePath = std::string{shapeModulePath},
                              .names      = routines.imports(),
                              .location   = declarations.front().location});
  }
  for (const auto &declaration : declarations) {
    for (const auto &imported : declaration.names) {
      const auto &name = imported.local;
      const abi::CalleeRequest request{.path     = declaration.modulePath,
                                       .imported = imported,
                                       .building = buildingModule_,
                                       .mode     = modeOf(imported.signature),
                                       .caller   = "this program"};
      auto target = abi::bindImport(core_, vm_, request);
      if (!target)
        throw std::invalid_argument("VPL import of " + name + " from '" +
                                    declaration.modulePath +
                                    "': " + target.error().message);
      if (!importedVerbs_.emplace(name, std::move(target->target)).second)
        throw std::invalid_argument("VPL duplicate import of " + name);
      importRequests_.insert_or_assign(name, request);
      allOps_.insert(allOps_.end(), target->instructions.begin(),
                     target->instructions.end());
      if (target->holder)
        pendingLinkSites_.push_back(
            {.holder = *target->holder, .id = target->id, .key = target->key});
    }
  }
}

zigzag::CellRef
VPLCompiler::compileNamedFunction(const std::string &name,
                                  const abi::SignatureType &type) {
  auto made =
      abi::importedFunction(core_, vm_, importRequests_.at(name), &type);
  if (!made)
    throw std::invalid_argument("VPL: " + name +
                                " as a function: " + made.error().message);
  return functionOf(*made);
}

zigzag::CellRef VPLCompiler::functionOf(const abi::FunctionForm &form) {
  allOps_.insert(allOps_.end(), form.instructions.begin(),
                 form.instructions.end());
  if (form.holder)
    pendingLinkSites_.push_back(
        {.holder = *form.holder, .id = form.id, .key = form.key});
  const zigzag::CellRef function = core_.arena().makeCell();
  const zigzag::CellRef create =
      emitOp(zigzag::vortex::OpcodeKind::CreateClosure, "#AS_FUNCTION");
  emitInput(create, form.descriptor);
  emitOutput(create, function);
  return function;
}

namespace {

using zigzag::CellRef;
using zigzag::vortex::CopyOrigin;
using zigzag::vortex::OpcodeKind;
using zigzag::vortex::RoutineAssembler;

CellRef valueOf(RoutineAssembler &as, const OpcodeKind kind,
                const std::initializer_list<CellRef> in) {
  const CellRef out = as.local();
  as.op(kind, in, {out});
  return out;
}

/// Whether @p value is a number or a truth value, as emitIsNumeric asks it.
CellRef isNumeric(RoutineAssembler &as, const CellRef value) {
  const CellRef twice =
      valueOf(as, OpcodeKind::Not, {valueOf(as, OpcodeKind::Not, {value})});
  return valueOf(as, OpcodeKind::Or,
                 {valueOf(as, OpcodeKind::IsNumber, {value}),
                  valueOf(as, OpcodeKind::Eq, {value, twice})});
}

/// `left = right`, two numbers by value, as emitEquals compares.
CellRef areEqual(RoutineAssembler &as, const CellRef left,
                 const CellRef right) {
  const CellRef out = as.local();
  const auto done   = as.label();
  as.op(OpcodeKind::Eq, {left, right}, {out});
  as.branchUnless(
      valueOf(as, OpcodeKind::And, {isNumeric(as, left), isNumeric(as, right)}),
      done);
  as.op(OpcodeKind::And,
        {valueOf(as, OpcodeKind::Lte, {left, right}),
         valueOf(as, OpcodeKind::Gte, {left, right})},
        {out});
  as.placeLabel(done);
  return out;
}

/// `left ÷ right` on doubles, as emitDivide divides.
CellRef quotient(RoutineAssembler &as, const CellRef left,
                 const CellRef right) {
  const CellRef none    = as.constant(0.0);
  const CellRef divisor = valueOf(as, OpcodeKind::Add, {right, none});
  as.require(valueOf(as, OpcodeKind::Neq, {divisor, none}),
             "VPL divide by zero (DOMAIN ERROR)");
  return valueOf(as, OpcodeKind::Div,
                 {valueOf(as, OpcodeKind::Add, {left, none}), divisor});
}

/// Refuses an argument of `~` that emitNot does.
void requireTruthValue(RoutineAssembler &as, const CellRef value) {
  as.require(isNumeric(as, value), lower::msg::notNeedsTruth);
  as.require(valueOf(as, OpcodeKind::Or,
                     {areEqual(as, value, as.constant(std::int64_t{0})),
                      areEqual(as, value, as.constant(std::int64_t{1}))}),
             lower::msg::notNeedsTruth);
}

/// The residue, as emitResidue leaves it.
CellRef residue(RoutineAssembler &as, const CellRef of, const CellRef by) {
  const CellRef rest     = as.local();
  const CellRef none     = as.constant(std::int64_t{0});
  const CellRef most     = as.constant(lower::kLargestExactWhole);
  const auto fractions   = as.label();
  const auto done        = as.label();
  const CellRef quotient = valueOf(as, OpcodeKind::Div, {of, by});
  const CellRef near =
      valueOf(as, OpcodeKind::Clamp,
              {quotient, as.constant(-lower::kLargestExactWhole), most});
  const CellRef whole =
      valueOf(as, OpcodeKind::Mod,
              {near, as.constant(std::numeric_limits<std::int64_t>::max())});
  as.branchUnless(valueOf(as, OpcodeKind::Eq, {near, whole}), fractions);
  as.op(OpcodeKind::Mod, {of, by}, {rest});
  as.jump(done).placeLabel(fractions);
  as.op(OpcodeKind::Add, {of, none}, {rest});
  as.branchUnless(valueOf(as, OpcodeKind::Or,
                          {valueOf(as, OpcodeKind::Lt, {by, none}),
                           valueOf(as, OpcodeKind::Gt, {by, none})}),
                  done);
  const CellRef realBy =
      valueOf(as, OpcodeKind::Add, {by, as.constant(lower::kZeroDouble)});
  as.op(OpcodeKind::Sub, {of, valueOf(as, OpcodeKind::Mul, {realBy, whole})},
        {rest});
  as.op(OpcodeKind::Mul,
        {rest, valueOf(as, OpcodeKind::Lt,
                       {valueOf(as, OpcodeKind::Abs, {quotient}), most})},
        {rest});
  as.placeLabel(done);
  const auto against = [&](const OpcodeKind restIs, const OpcodeKind byIs) {
    return valueOf(
        as, OpcodeKind::And,
        {valueOf(as, restIs, {rest, none}), valueOf(as, byIs, {by, none})});
  };
  const CellRef wrong = valueOf(as, OpcodeKind::Or,
                                {against(OpcodeKind::Lt, OpcodeKind::Gt),
                                 against(OpcodeKind::Gt, OpcodeKind::Lt)});
  return valueOf(as, OpcodeKind::Add,
                 {rest, valueOf(as, OpcodeKind::Mul, {by, wrong})});
}

/// The opcode of @p verb with one argument that is a number.
std::optional<OpcodeKind> monadicOpcode(const TokenKind verb) {
  switch (verb) {
  case TokenKind::Minus:
    return OpcodeKind::Neg;
  case TokenKind::Magnitude:
    return OpcodeKind::Abs;
  case TokenKind::Not:
    return OpcodeKind::Not;
  default:
    return std::nullopt;
  }
}

} // namespace

CellRef VPLCompiler::compileVerbFunction(const TokenKind verb,
                                         const abi::SignatureType *type) {
  const std::string glyph{tokenKindToString(verb)};
  const std::size_t arity = type != nullptr ? type->parts.size() - 1 : 2;
  const auto dyadic       = lower::scalarDyadicVerb(verb);
  const auto monadic      = monadicOpcode(verb);
  if ((arity != 1 || (!monadic && verb != TokenKind::Divide)) &&
      (arity != 2 || !dyadic))
    throw std::invalid_argument(
        "VPL: " + glyph + " is no function of " + std::to_string(arity) +
        (arity == 1 ? " argument" : " arguments") + " to pass on");
  const auto body = [&](RoutineAssembler &as, std::span<const CellRef>,
                        const std::span<const CellRef> given) {
    if (lower::isArithmeticVerb(verb))
      for (const CellRef argument : given)
        as.require(isNumeric(as, argument), lower::textArithmeticMessage(verb));
    const auto answer = [&] {
      if (verb == TokenKind::Divide)
        return arity == 1 ? quotient(as, as.constant(1.0), given[0])
                          : quotient(as, given[0], given[1]);
      if (verb == TokenKind::Not) requireTruthValue(as, given[0]);
      if (arity == 1) return valueOf(as, *monadic, {given[0]});
      if (verb == TokenKind::Magnitude) return residue(as, given[0], given[1]);
      if (verb == TokenKind::Equal) return areEqual(as, given[0], given[1]);
      if (verb == TokenKind::NotEqual)
        return valueOf(as, OpcodeKind::Not, {areEqual(as, given[0], given[1])});
      return valueOf(as, dyadic->opcode, {given[0], given[1]});
    }();
    return valueOf(as, OpcodeKind::BoxScalar, {answer});
  };
  auto made = abi::solutionFunction(core_, vm_, glyph, 0, arity, body);
  if (!made)
    throw std::invalid_argument("VPL: " + glyph +
                                " as a function: " + made.error().message);
  return functionOf(*made);
}

namespace lower {
namespace {

using zigzag::CellRef;
using zigzag::DimVector;
using zigzag::DirectedDim;
using zigzag::vortex::ClosureCallMode;
using zigzag::vortex::FramePortKind;
using zigzag::vortex::OpcodeKind;

constexpr std::string_view kResultDimension = "d.1";
/// The functors every language shares for a list.
constexpr std::string_view kPair      = ".";
constexpr std::string_view kEmptyList = "[]";

/// The name of a value that is called where an array would be indexed.
constexpr std::string_view kCalledValue = "in the value before [";

/// What a message calls the verb @p name.
std::string verbText(const std::string &name) {
  if (isWrittenFunction(name)) return "function in braces";
  return (isOperandName(name) || name == kCalledValue ? "function "
                                                      : "imported verb ") +
         name;
}

[[noreturn]] void refuseImport(const std::string &name,
                               const std::string &why) {
  refuse("VPL " + verbText(name) + " " + why);
}

CellRef freshStream(LowerContext &ctx, std::string_view label) {
  const auto stream = ctx.core().arena().makeCell();
  const auto clear  = ctx.emitOp(OpcodeKind::StreamClear, label);
  ctx.emitOutput(clear, stream);
  return stream;
}

void append(LowerContext &ctx, CellRef item, CellRef stream) {
  const auto op = ctx.emitOp(OpcodeKind::StreamAppend, "#IMPORT_ARGUMENT");
  ctx.emitInput(op, item);
  ctx.emitOutput(op, stream);
}

// The one output of the op `kind` over `in`, in a fresh register.
CellRef computed(LowerContext &ctx, OpcodeKind kind, std::string_view label,
                 std::initializer_list<CellRef> in) {
  const auto op = ctx.emitOp(kind, label);
  for (const CellRef cell : in) ctx.emitInput(op, cell);
  const auto out = ctx.core().arena().makeCell();
  ctx.emitOutput(op, out);
  return out;
}

/// append() of what a cell of an array is to another language: the term it
/// stands for, the cell it was copied from (vortex/origin.hpp), or itself.
void appendCell(LowerContext &ctx, CellRef cell, CellRef stream) {
  if (!ctx.mayHoldTerms()) {
    append(ctx, cell, stream);
    return;
  }
  const auto term  = emit::heldTerm(ctx, cell);
  const auto plain = emit::mintLabel(ctx, "#IMPORT_PASS_PLAIN");
  const auto done  = emit::mintLabel(ctx, "#IMPORT_PASSED");
  emit::branchIfFalse(ctx, emit::namesCell(ctx, term), plain,
                      "#IMPORT_PASS_IF_TERM");
  append(ctx, term, stream);
  emit::branchAlways(ctx, done, "#IMPORT_PASS_DONE");
  emit::placeLabel(ctx, plain);
  append(ctx, computed(ctx, OpcodeKind::Deref, "#IMPORT_PASS_ORIGINAL", {cell}),
         stream);
  emit::placeLabel(ctx, done);
}

CellRef textConstant(LowerContext &ctx, const std::string_view text) {
  return ctx.emitConstant(std::string{text});
}

CellRef linked(LowerContext &ctx, CellRef cell, zigzag::DimRef dimension) {
  const auto op = ctx.emitOp(OpcodeKind::Link, "#IMPORT_LINK");
  ctx.emitInput(op, cell);
  ctx.emitInput(op, dimension);
  ctx.emitInputConstant(op, kOneStep);
  const auto out = ctx.core().arena().makeCell();
  ctx.emitOutput(op, out);
  return out;
}

/// Stops the run with @p message.
void stopRun(LowerContext &ctx, const std::string &message) {
  const auto stop = ctx.emitOp(OpcodeKind::Assert, "#IMPORT_REFUSE");
  ctx.emitInputConstant(stop, false);
  ctx.emitInputConstant(stop, message);
}

/// Calls `body` for each item of `stream`, in order or from its end.
void forEachIn(LowerContext &ctx, CellRef stream,
               gleditor::cpp26::function_ref<void(CellRef item)> body,
               const bool reversed = false) {
  const auto begin = ctx.emitOp(reversed ? OpcodeKind::StreamReverseBegin
                                         : OpcodeKind::StreamBegin,
                                "#IMPORT_WALK");
  ctx.emitInput(begin, stream);
  const auto iterator = ctx.core().arena().makeCell();
  ctx.emitOutput(begin, iterator);
  emit::iteratorLoop(ctx, iterator, body);
}

/// The first item of `stream`, and whether it has one.
std::pair<CellRef, CellRef> firstOf(LowerContext &ctx, CellRef stream) {
  auto &arena      = ctx.core().arena();
  const auto begin = ctx.emitOp(OpcodeKind::StreamBegin, "#IMPORT_FIRST");
  ctx.emitInput(begin, stream);
  const auto iterator = arena.makeCell();
  ctx.emitOutput(begin, iterator);
  const auto item = arena.makeCell();
  const auto held = arena.makeCell();
  const auto next = ctx.emitOp(OpcodeKind::IteratorNext, "#IMPORT_FIRST_ITEM");
  ctx.emitInput(next, iterator);
  ctx.emitOutput(next, item);
  ctx.emitOutput(next, held);
  return {item, held};
}

/// True when `cell` is structural nil: a `[]` term whose d.nil link names
/// itself, or the VM's canonical empty-list cell. A user string "[]" is not.
/// The operand is wrapped as a reference: a host op receives rendered input,
/// so a bare text cell reading "[]" would otherwise arrive as a string.
CellRef structuralNil(LowerContext &ctx, const CellRef cell,
                      const std::string_view label) {
  const auto refer = computed(ctx, OpcodeKind::MakeReference, label, {cell});
  return computed(ctx, OpcodeKind::Nop, "#IS_EMPTY_LIST", {refer});
}

/// The items of `stream` as one list term.
CellRef listOf(LowerContext &ctx, CellRef stream) {
  const auto list = ctx.core().arena().makeCell();
  copyRegister(ctx,
               computed(ctx, OpcodeKind::MakeTerm, "#IMPORT_LIST_NIL",
                        {textConstant(ctx, "[]")}),
               list, "#IMPORT_LIST_END");
  forEachIn(
      ctx, stream,
      [&](CellRef item) {
        copyRegister(ctx,
                     computed(ctx, OpcodeKind::MakeTerm, "#IMPORT_PAIR",
                              {textConstant(ctx, kPair), item, list}),
                     list, "#IMPORT_LIST_GROWS");
      },
      true);
  return list;
}

/// Calls `body` for each element of the list term `term`, dereferenced, and
/// goes on after it; what is no list goes to `otherwise`. A non-empty
/// `brokenTail` stops the run with that message instead when the list ends in
/// no list after an element: only the initial term may stand for itself.
void forEachElement(LowerContext &ctx, CellRef term, CellRef otherwise,
                    gleditor::cpp26::function_ref<void(CellRef item)> body,
                    const std::string_view brokenTail = {}) {
  const auto &dims = ctx.core().dims();
  const auto taken = ctx.core().arena().makeCell();
  if (!brokenTail.empty())
    copyRegister(ctx, ctx.emitConstant(false), taken, "#IMPORT_LIST_FRESH");
  const auto refuse = emit::mintLabel(ctx, "#IMPORT_LIST_OPEN");
  const auto at     = emit::aliasRegister(
      ctx, computed(ctx, OpcodeKind::Deref, "#IMPORT_LIST", {term}));
  const auto top  = emit::mintLabel(ctx, "#IMPORT_LIST_NEXT");
  const auto pair = emit::mintLabel(ctx, "#IMPORT_LIST_PAIR");
  const auto done = emit::mintLabel(ctx, "#IMPORT_LIST_DONE");
  emit::placeLabel(ctx, top);
  const auto fields = linked(ctx, at, dims.grab);
  emit::branchIfFalse(ctx,
                      computed(ctx, OpcodeKind::Not, "#IMPORT_LIST_ENDS",
                               {emit::namesCell(ctx, fields)}),
                      pair, "#IMPORT_LIST_IF_END");
  const auto bad = brokenTail.empty() ? otherwise : refuse;
  emit::branchIfFalse(ctx, structuralNil(ctx, at, "#IMPORT_LIST_IS_EMPTY"), bad,
                      "#IMPORT_LIST_IF_EMPTY");
  emit::branchAlways(ctx, done, "#IMPORT_LIST_FINISHED");
  emit::placeLabel(ctx, pair);
  emit::branchIfFalse(ctx,
                      computed(ctx, OpcodeKind::Eq, "#IMPORT_LIST_IS_PAIR",
                               {at, textConstant(ctx, kPair)}),
                      bad, "#IMPORT_LIST_IF_PAIR");
  // A pair has two fields: its element and the rest of the list.
  const auto tail = linked(ctx, fields, dims.step);
  emit::branchIfFalse(ctx, emit::namesCell(ctx, tail), bad,
                      "#IMPORT_LIST_IF_TAIL");
  emit::branchIfFalse(
      ctx,
      computed(ctx, OpcodeKind::Not, "#IMPORT_LIST_IS_TWO",
               {emit::namesCell(ctx, linked(ctx, tail, dims.step))}),
      bad, "#IMPORT_LIST_IF_TWO");
  const auto next = emit::aliasRegister(ctx, tail);
  body(computed(ctx, OpcodeKind::Deref, "#IMPORT_ELEMENT", {fields}));
  if (!brokenTail.empty())
    copyRegister(ctx, ctx.emitConstant(true), taken, "#IMPORT_LIST_TOOK");
  copyRegister(ctx, computed(ctx, OpcodeKind::Deref, "#IMPORT_TAIL", {next}),
               at, "#IMPORT_LIST_STEP");
  emit::branchAlways(ctx, top, "#IMPORT_LIST_AGAIN");
  if (!brokenTail.empty()) {
    emit::placeLabel(ctx, refuse);
    emit::branchIfFalse(ctx, taken, otherwise, "#IMPORT_LIST_IF_TOOK");
    stopRun(ctx, std::string{brokenTail});
  }
  emit::placeLabel(ctx, done);
}

/// The cell an array holds for the answer `item`: its value, or for a term
/// with arguments a cell that stands for it (emit::holdTerm). An unbound
/// variable has no meaning in an array, so the run stops and says so.
CellRef heldAs(LowerContext &ctx, const std::string &name, CellRef item) {
  const auto held  = ctx.core().arena().makeCell();
  const auto cell  = computed(ctx, OpcodeKind::Deref, "#IMPORT_ANSWER", {item});
  const auto plain = emit::mintLabel(ctx, "#IMPORT_PLAIN");
  const auto bound = emit::mintLabel(ctx, "#IMPORT_BOUND");
  const auto done  = emit::mintLabel(ctx, "#IMPORT_HELD");
  emit::branchIfFalse(
      ctx, emit::namesCell(ctx, linked(ctx, cell, ctx.core().dims().grab)),
      plain, "#IMPORT_IF_TERM");
  const auto box = computed(ctx, OpcodeKind::BoxScalar, "#IMPORT_BOX",
                            {textConstant(ctx, "")});
  emit::holdTerm(ctx, box, cell);
  copyRegister(ctx, box, held, "#IMPORT_BOXED");
  emit::branchAlways(ctx, done, "#IMPORT_BOX_DONE");
  emit::placeLabel(ctx, plain);
  emit::branchIfFalse(
      ctx, computed(ctx, OpcodeKind::IsVar, "#IMPORT_IS_OPEN", {cell}), bound,
      "#IMPORT_IF_OPEN");
  stopRun(ctx, "VPL: the " + verbText(name) +
                   " answered an unbound variable, which has no value an "
                   "array could hold");
  emit::placeLabel(ctx, bound);
  copyRegister(ctx, cell, held, "#IMPORT_VALUE");
  emit::placeLabel(ctx, done);
  return held;
}

/// Adds one answer to `result`: a value or a box as one cell, and a list as
/// its elements.
void mintAnswer(LowerContext &ctx, const std::string &name,
                const Minting &result, CellRef item) {
  const auto single = emit::mintLabel(ctx, "#IMPORT_SINGLE");
  const auto done   = emit::mintLabel(ctx, "#IMPORT_ANSWERED");
  // What is no list is one value. A list that ends in no list after some
  // elements has no values: its elements are not emitted before it is refused.
  forEachElement(
      ctx, item, single,
      [&](CellRef element) {
        std::ignore = mintValue(ctx, result, heldAs(ctx, name, element),
                                CopyOrigin::Name);
      },
      "VPL: the " + verbText(name) +
          " answered a list that does not end in []");
  emit::branchAlways(ctx, done, "#IMPORT_LIST_SPREAD");
  emit::placeLabel(ctx, single);
  std::ignore =
      mintValue(ctx, result, heldAs(ctx, name, item), CopyOrigin::Name);
  emit::placeLabel(ctx, done);
}

CellRef finishRank(LowerContext &ctx, const Minting &result,
                   std::span<const CellRef> inputs) {
  const auto first      = endResult(ctx, result);
  ctx.rankAxes()[first] = {DirectedDim{result.dimension, DimVector::POS}};
  emit::mergeRankInputDependencies(ctx, first, inputs);
  return first;
}

// A stream result as a fresh rank on d.1 holding copies of its values.
CellRef rankOfStream(LowerContext &ctx, const std::string &name, CellRef stream,
                     std::span<const CellRef> inputs) {
  const auto result = beginResult(ctx, ctx.resolveDimension(kResultDimension));
  forEachIn(ctx, stream,
            [&](CellRef item) { mintAnswer(ctx, name, result, item); });
  return finishRank(ctx, result, inputs);
}

/// The matrix of the list of rows that `stream`'s one item is.
CellRef matrixOfStream(LowerContext &ctx, const std::string &name,
                       CellRef stream, std::span<const CellRef> inputs) {
  auto lattice            = beginLattice(ctx);
  const auto width        = ctx.core().arena().makeCell();
  const auto broken       = emit::mintLabel(ctx, "#IMPORT_MATRIX_BROKEN");
  const auto done         = emit::mintLabel(ctx, "#IMPORT_MATRIX_DONE");
  const auto [rows, held] = firstOf(ctx, stream);
  std::ignore             = held;
  forEachElement(ctx, rows, broken, [&](CellRef row) {
    beginRow(ctx, lattice);
    forEachElement(ctx, row, broken, [&](CellRef item) {
      mintInRow(ctx, lattice, heldAs(ctx, name, item), CopyOrigin::Name);
    });
    const auto later = emit::mintLabel(ctx, "#IMPORT_LATER_ROW");
    const auto known = emit::mintLabel(ctx, "#IMPORT_WIDTH_KNOWN");
    emit::branchIfFalse(ctx,
                        emitBinaryOp(ctx, OpcodeKind::Eq, "#IMPORT_FIRST_ROW",
                                     lattice.rowIndex, kNoneYet),
                        later, "#IMPORT_IF_FIRST_ROW");
    copyNumber(ctx, lattice.columnIndex, width, "#IMPORT_WIDTH");
    emit::branchAlways(ctx, known, "#IMPORT_WIDTH_SET");
    emit::placeLabel(ctx, later);
    assertCell(ctx,
               emitBinaryOp(ctx, OpcodeKind::Eq, "#IMPORT_EVEN",
                            lattice.columnIndex, width),
               "#IMPORT_EVEN_ROWS",
               "VPL: the " + verbText(name) +
                   " answered rows of different lengths, which make no "
                   "matrix");
    emit::placeLabel(ctx, known);
    assertCell(ctx,
               emitBinaryOp(ctx, OpcodeKind::Gt, "#IMPORT_ROW_FILLED",
                            lattice.columnIndex, kNoneYet),
               "#IMPORT_ROW_NOT_EMPTY",
               "VPL: the " + verbText(name) +
                   " answered an empty row, and a matrix keeps no extent "
                   "without cells");
    endRow(ctx, lattice);
  });
  emit::branchAlways(ctx, done, "#IMPORT_MATRIX_MADE");
  emit::placeLabel(ctx, broken);
  stopRun(ctx, "VPL: the " + verbText(name) +
                   " answered something else than a list of rows");
  emit::placeLabel(ctx, done);
  const auto root = endLattice(ctx, lattice);
  emit::mergeRankInputDependencies(ctx, root, inputs);
  return root;
}

// Calls `body` for each cell of axis `index` of `view` from `row`. The first
// axis is walked from the view's origin, whose bound and flag it holds. A
// later one starts again at each cell of the axis before it: its bound names
// the end of the first row, so a bounded one is read by the count of cells the
// first row has.
void walkAxis(LowerContext &ctx, CellRef view, CellRef row, std::size_t index,
              const std::vector<std::optional<CellRef>> &extents,
              gleditor::cpp26::function_ref<void(CellRef item)> body) {
  const auto axis = (*ctx.axesOf(view))[index];
  if (index == 0) {
    walkView(ctx, view, axis, body);
  } else if (!extents[index]) {
    emit::walkRank(ctx, row, axis.dim, axis.dir, body, std::nullopt);
  } else {
    emit::countedLoop(ctx, *extents[index], [&](CellRef step) {
      auto at = step;
      if (ctx.isReversed(view, index)) {
        const auto left = ctx.core().arena().makeCell();
        const auto from = ctx.emitOp(OpcodeKind::Sub, "#VIEW_CELLS_FROM_END");
        ctx.emitInput(from, *extents[index]);
        ctx.emitInput(from, step);
        ctx.emitOutput(from, left);
        at              = ctx.core().arena().makeCell();
        const auto last = ctx.emitOp(OpcodeKind::Sub, "#VIEW_CELLS_LAST");
        ctx.emitInput(last, left);
        ctx.emitInputConstant(last, kOneStep);
        ctx.emitOutput(last, at);
      }
      body(hop(ctx, row, at, axis.dim, axis.dir));
    });
  }
}

/// How many cells the later axes of `view` have, where a bound or a reversal
/// needs it (walkAxis).
std::vector<std::optional<CellRef>> extentsOf(LowerContext &ctx, CellRef view) {
  const auto &axes = *ctx.axesOf(view);
  std::vector<std::optional<CellRef>> extents(axes.size());
  for (std::size_t index = 1; index < axes.size(); ++index)
    if (const auto bound = ctx.boundOf(view, index);
        bound || ctx.isReversed(view, index))
      extents[index] =
          emit::extentOf(ctx, view, axes[index].dim, axes[index].dir, bound);
  return extents;
}

/// The cells of axis `index` of `view` from `row` as a stream, and where axes
/// follow, a list of each.
CellRef axisStream(LowerContext &ctx, CellRef view, CellRef row,
                   std::size_t index,
                   const std::vector<std::optional<CellRef>> &extents) {
  const auto stream = freshStream(ctx, "#IMPORT_ARGUMENTS");
  walkAxis(ctx, view, row, index, extents, [&](CellRef item) {
    if (index + 1 == ctx.axesOf(view)->size())
      appendCell(ctx, item, stream);
    else
      append(ctx, listOf(ctx, axisStream(ctx, view, item, index + 1, extents)),
             stream);
  });
  return stream;
}

/// The cells of `view` as a stream: a vector in the order it presents them, a
/// matrix as the lists of its rows, a scalar as itself.
CellRef cellsOf(LowerContext &ctx, CellRef view) {
  if (const auto *axes = ctx.axesOf(view); axes != nullptr && !axes->empty())
    return axisStream(ctx, view, view, 0, extentsOf(ctx, view));
  const auto stream = freshStream(ctx, "#IMPORT_ARGUMENTS");
  appendCell(ctx, view, stream);
  return stream;
}

/// The one item `term`, as the term it is.
CellRef termStream(LowerContext &ctx, CellRef term) {
  const auto stream = freshStream(ctx, "#IMPORT_ARGUMENTS");
  append(ctx, term, stream);
  return stream;
}

CellRef streamOfOne(LowerContext &ctx, CellRef item) {
  const auto stream = freshStream(ctx, "#IMPORT_ARGUMENTS");
  appendCell(ctx, item, stream);
  return stream;
}

CellRef answersOf(LowerContext &ctx, const std::string &name,
                  const abi::ImportTarget &target,
                  std::span<const CellRef> actuals, std::int64_t limit = 0,
                  std::int64_t form = 0);

/// Dimension values as another language takes them: the dimension's own cell,
/// and for one against its direction the path of that step.
CellRef dimensionStream(LowerContext &ctx, const std::string &name,
                        const std::vector<DirectedDim> &dimensions) {
  const auto stream = freshStream(ctx, "#IMPORT_DIMENSIONS");
  for (const auto &each : dimensions) {
    if (each.dir != DimVector::NEG) {
      append(ctx, each.dim, stream);
      continue;
    }
    const auto step    = ShapeRoutines::local("step");
    const auto *target = ctx.importedVerb(step);
    if (target == nullptr)
      refuseImport(name, "takes a dimension with a '-' only where the same "
                         "program writes it");
    const auto text = termStream(
        ctx, textConstant(
                 ctx, "-" + std::string{ctx.core().arena().textOf(each.dim)}));
    forEachIn(ctx, answersOf(ctx, step, *target, std::array{text}),
              [&](CellRef path) { append(ctx, path, stream); });
  }
  return stream;
}

/// The operand as a call passes it: the cells of a vector, a scalar, one list
/// of a matrix's rows or of an enclosed value's cells.
CellRef argumentStream(LowerContext &ctx, const std::string &name,
                       CellRef operand) {
  if (const auto answered = ctx.handedOver(operand)) return answered->stream;
  if (const auto *dimensions = ctx.dimensionValuesOf(operand))
    return dimensionStream(ctx, name, *dimensions);
  if (!ctx.isEnclosed(operand))
    return ctx.valenceOf(operand) > 1
               ? streamOfOne(ctx, listOf(ctx, cellsOf(ctx, operand)))
               : cellsOf(ctx, operand);
  // What the box holds, a scalar as a list of one.
  const auto inner = linked(
      ctx, operand, ctx.core().findOrMintDimension(enclosureDimensionName));
  if (const auto *axes = ctx.axesOf(operand)) ctx.rankAxes()[inner] = *axes;
  if (const auto *reversed = ctx.reversedOf(operand))
    ctx.rankReversed()[inner] = *reversed;
  return streamOfOne(ctx, listOf(ctx, cellsOf(ctx, inner)));
}

// Calls `body` for each cell that axis `index` and the ones after it present
// from `row`.
void walkAxes(LowerContext &ctx, CellRef view, CellRef row, std::size_t index,
              const std::vector<std::optional<CellRef>> &extents,
              gleditor::cpp26::function_ref<void(CellRef item)> body) {
  if (index == ctx.axesOf(view)->size()) {
    body(row);
    return;
  }
  walkAxis(ctx, view, row, index, extents, [&](CellRef item) {
    walkAxes(ctx, view, item, index + 1, extents, body);
  });
}

std::string arity(const abi::ResolvedLink &link) {
  if (link.minFormals == link.maxFormals)
    return std::to_string(link.minFormals);
  if (link.variadic) return std::to_string(link.minFormals) + " or more";
  return std::to_string(link.minFormals) + " to " +
         std::to_string(link.maxFormals);
}

} // namespace

namespace {

/// What a call of @p target answers, as far as its form and its signature say.
struct AnswerShape {
  /// Each call answers exactly one value.
  bool one{false};
  /// The type of that value.
  abi::SignatureType type;
};
bool answersCell(LowerContext &ctx, const abi::ImportTarget &target) {
  if (target.link.form != abi::CallForm::Frame) return false;
  const auto frame = ctx.vm().frameDescriptor(target.link.descriptor);
  return frame && frame->resultPorts.size() == 1 &&
         frame->resultPorts.front().kind == FramePortKind::Cell;
}
AnswerShape shapeOf(LowerContext &ctx, const abi::ImportTarget &target) {
  if (target.signature)
    return {.one  = target.signature->count == abi::AnswerCount::One,
            .type = target.signature->answer};
  return {.one = answersCell(ctx, target), .type = {}};
}

/// What a named verb calls: the export an `import` bound, or a function the
/// program holds in a cell.
struct Verb {
  const abi::ImportTarget *target{nullptr};
  std::optional<CellRef> function;
  /// What a function in braces answers.
  const WrittenAnswers *written{nullptr};
};

/// The function that the cell @p value of an array holds; the run stops with
/// @p message when it holds anything else.
CellRef functionIn(LowerContext &ctx, const CellRef value,
                   const std::string_view message) {
  const auto held  = emit::heldTerm(ctx, value);
  const auto other = emit::mintLabel(ctx, "#FUNCTION_OTHER");
  const auto known = emit::mintLabel(ctx, "#FUNCTION_KNOWN");
  const auto is    = ctx.core().arena().makeCell();
  copyRegister(ctx, ctx.emitConstant(false), is, "#FUNCTION_NONE");
  emit::branchIfFalse(ctx, emit::namesCell(ctx, held), other,
                      "#FUNCTION_IF_HELD");
  copyRegister(
      ctx,
      computed(ctx, OpcodeKind::Eq, "#FUNCTION_IS",
               {held, textConstant(ctx, zigzag::runtimeObjectProbeText)}),
      is, "#FUNCTION_TEST");
  emit::branchAlways(ctx, known, "#FUNCTION_TESTED");
  emit::placeLabel(ctx, other);
  emit::placeLabel(ctx, known);
  assertCell(ctx, is, "#FUNCTION_CHECK", message);
  return held;
}

Verb callee(LowerContext &ctx, const std::string &name,
            const std::size_t arguments) {
  if (const auto given = ctx.operand(name, arguments))
    return {.target   = nullptr,
            .function = functionIn(ctx, *given,
                                   "VPL: " + name +
                                       " is a function to call, and the "
                                       "caller passed another value"),
            .written  = ctx.writtenAnswers(*given)};
  const auto *imported = ctx.importedVerb(name);
  if (imported == nullptr)
    refuse(isOperandName(name)
               ? "VPL " + name +
                     " is a function a caller passes, so only a module that "
                     "another program calls has one"
               : "VPL verb " + name + " is not imported");
  // Only a predicate has several arities under one name, and a call of one
  // passes every argument, so the call's own count picks it.
  const auto &target = imported->forArguments(arguments);
  const auto &link   = target.link;
  if (arguments < link.minFormals ||
      (!link.variadic && arguments > link.maxFormals))
    refuseImport(name, "from '" + target.path + "' takes " + arity(link) +
                           " arguments; the call passes " +
                           std::to_string(arguments));
  if (link.resultPorts != 1)
    refuseImport(name, "returns " + std::to_string(link.resultPorts) +
                           " results; a verb returns one");
  return {.target = &target, .function = std::nullopt, .written = nullptr};
}

/// The answers of the function @p function for a stream for each argument, in
/// a fresh stream.
CellRef answersOf(LowerContext &ctx, const std::string &name,
                  const CellRef function,
                  const std::span<const CellRef> actuals) {
  // As for an import: the first stream op of a run comes before the call.
  const auto context = freshStream(ctx, "#FUNCTION_NO_CONTEXT");
  const auto result  = ctx.core().arena().makeCell();
  const auto call =
      ctx.emitOp(OpcodeKind::ApplyClosure, "#FUNCTION_CALL " + name);
  ctx.emitInput(call, function);
  ctx.emitInputConstant(call,
                        static_cast<std::int64_t>(ClosureCallMode::Explicit));
  ctx.emitInput(call, context);
  ctx.emitInputConstant(call, static_cast<std::int64_t>(actuals.size()));
  for (const CellRef actual : actuals) {
    ctx.emitInput(call, ctx.emitConstant(std::string{}));
    ctx.emitInput(call, actual);
  }
  ctx.emitOutput(call, result);
  const auto answers = freshStream(ctx, "#FUNCTION_ANSWERS");
  append(ctx, result, answers);
  return answers;
}

/// The one value of @p stream, which is argument @p index of @p name.
CellRef onlyOf(LowerContext &ctx, const std::string &name,
               const std::size_t index, const CellRef stream) {
  auto &arena         = ctx.core().arena();
  const auto begin    = ctx.emitOp(OpcodeKind::StreamBegin, "#IMPORT_ONLY");
  const auto iterator = arena.makeCell();
  ctx.emitInput(begin, stream);
  ctx.emitOutput(begin, iterator);
  const auto next = [&] {
    const auto op   = ctx.emitOp(OpcodeKind::IteratorNext, "#IMPORT_ONLY_ITEM");
    const auto item = arena.makeCell();
    const auto held = arena.makeCell();
    ctx.emitInput(op, iterator);
    ctx.emitOutput(op, item);
    ctx.emitOutput(op, held);
    return std::pair{item, held};
  };
  const auto what = "VPL " + verbText(name) + " takes one value as argument " +
                    std::to_string(index + 1);
  const auto [item, held] = next();
  assertCell(ctx, held, "#IMPORT_ARGUMENT_THERE", what);
  assertCell(
      ctx,
      computed(ctx, OpcodeKind::Not, "#IMPORT_ARGUMENT_ENDS", {next().second}),
      "#IMPORT_ARGUMENT_ALONE",
      what + ", and this one has several; ¨ calls it for each, and ⊂ "
             "passes them as one list");
  return item;
}

/// The call of @p target with a stream for each argument, its answers in a
/// fresh stream. @p limit, where it is not zero, is how many answers the
/// callee is asked for. @p form adds to the call's mode what form of answer it
/// takes (ext.lazy).
CellRef answersOf(LowerContext &ctx, const std::string &name,
                  const abi::ImportTarget &target,
                  const std::span<const CellRef> actuals,
                  const std::int64_t limit, const std::int64_t form) {
  const auto &link = target.link;
  auto &arena      = ctx.core().arena();
  // A plain run calls image code through a link site of its own, in a
  // scratch instance made for the run.
  const bool plainImage = link.image && !ctx.buildingModule();
  const bool isLinked   = (ctx.buildingModule() && !target.local) || plainImage;
  CellRef holder;
  if (plainImage) {
    auto site = abi::plainImageLink(ctx.vm(), target);
    if (!site) refuseImport(name, site.error().message);
    holder = *site;
  } else {
    if (!ctx.buildingModule() && !target.local)
      if (auto ready = abi::preparePlainCall(ctx.vm(), target); !ready)
        refuseImport(name, ready.error().message);
    holder = arena.makeCell();
  }
  const auto label = std::string{isLinked ? "#LINKED_CALL " : "#IMPORT_CALL "} +
                     target.path + " " + name;

  // Answers taken one at a time: a signed call of a callee with several, and
  // image code that is asked for only the first few.
  const bool oneAtATime =
      (target.local && target.signature->count == abi::AnswerCount::Any) ||
      (link.image && limit != 0);
  const auto kept = arena.makeCell();
  const auto end  = emit::mintLabel(ctx, "#IMPORT_COLLECTED");
  if (oneAtATime) {
    // A run's first stream op has to come before any choice point.
    std::ignore        = freshStream(ctx, "#IMPORT_STREAMS");
    const auto collect = ctx.emitOp(OpcodeKind::Collect, "#IMPORT_COLLECT");
    ctx.emitInput(collect, end);
    ctx.emitInputConstant(collect, zigzag::vortex::kCollectTerms);
    ctx.emitInputConstant(collect, limit);
    ctx.emitOutput(collect, kept);
  }

  auto result = arena.makeCell();
  if (link.form == abi::CallForm::Frame) {
    const auto frame = ctx.vm().frameDescriptor(link.descriptor);
    if (!frame) refuseImport(name, frame.error().message);
    std::vector<CellRef> inputs;
    for (std::size_t index = 0; index < actuals.size(); ++index) {
      const bool cellPort =
          index < frame->argumentPorts.size() &&
          frame->argumentPorts[index].kind == FramePortKind::Cell;
      if (!cellPort) {
        inputs.push_back(actuals[index]);
        continue;
      }
      inputs.push_back(onlyOf(ctx, name, index, actuals[index]));
    }
    // Cleared before the call, which fills it.
    if (frame->resultPorts.front().kind == FramePortKind::Stream)
      result = freshStream(ctx, "#IMPORT_RESULTS");
    const auto call = ctx.emitOp(!isLinked    ? OpcodeKind::InvokeFrame
                                 : oneAtATime ? OpcodeKind::LinkedCallEach
                                              : OpcodeKind::LinkedCall,
                                 label);
    ctx.emitInput(call, isLinked ? holder : link.descriptor);
    for (const CellRef input : inputs) ctx.emitInput(call, input);
    ctx.emitOutput(call, result);
  } else {
    CellRef entered = holder;
    if (!isLinked) {
      const auto create =
          ctx.emitOp(OpcodeKind::CreateClosure, "#IMPORT_CLOSURE");
      ctx.emitInput(create, link.descriptor);
      entered = arena.makeCell();
      ctx.emitOutput(create, entered);
    }
    // The hidden context is empty. Its op comes before the call: the first
    // stream op of a run clears what an earlier run left, and would clear the
    // answer of a call with no argument.
    const auto context = freshStream(ctx, "#IMPORT_NO_CONTEXT");
    const auto call    = ctx.emitOp(!isLinked    ? OpcodeKind::ApplyClosure
                                    : oneAtATime ? OpcodeKind::LinkedCallEach
                                                 : OpcodeKind::LinkedCall,
                                 label);
    ctx.emitInput(call, entered);
    ctx.emitInputConstant(
        call, static_cast<std::int64_t>(ClosureCallMode::Explicit) | form);
    ctx.emitInput(call, context);
    ctx.emitInputConstant(call, static_cast<std::int64_t>(actuals.size()));
    for (const CellRef actual : actuals) {
      ctx.emitInput(call, ctx.emitConstant(std::string{}));
      ctx.emitInput(call, actual);
    }
    ctx.emitOutput(call, result);
  }
  if (isLinked && !plainImage) ctx.addLinkSite(holder, target.id, target.key);
  if (oneAtATime) {
    ctx.emitInput(ctx.emitOp(OpcodeKind::Keep, "#IMPORT_KEEP"), result);
    ctx.emitOp(OpcodeKind::Fail, "#IMPORT_NEXT");
    emit::placeLabel(ctx, end);
    return kept;
  }
  // One reading of a cell and of a stream.
  const auto answers = freshStream(ctx, "#IMPORT_ANSWERS");
  append(ctx, result, answers);
  return answers;
}

/// How many items `stream` has.
CellRef countOf(LowerContext &ctx, const CellRef stream) {
  const auto count = ctx.core().arena().makeCell();
  zero(ctx, count, "#IMPORT_COUNT");
  forEachIn(ctx, stream,
            [&](CellRef) { increment(ctx, count, "#IMPORT_COUNT"); });
  return count;
}

/// The answer to a call for one cell or pair, as the cell of a result holds
/// it: the value, or one list of the answers of a callee that may have
/// several. A function says nothing of that, so its one answer is the value
/// and any other number of them a list.
CellRef elementAnswer(LowerContext &ctx, const std::string &name,
                      const Verb &verb, const std::span<const CellRef> items) {
  std::vector<CellRef> actuals;
  for (const CellRef item : items) actuals.push_back(streamOfOne(ctx, item));
  if (verb.target == nullptr) {
    const auto answers = answersOf(ctx, name, *verb.function, actuals);
    const auto held    = ctx.core().arena().makeCell();
    const auto several = emit::mintLabel(ctx, "#FUNCTION_SEVERAL");
    const auto done    = emit::mintLabel(ctx, "#FUNCTION_ANSWERED");
    emit::branchIfFalse(ctx,
                        emitBinaryOp(ctx, OpcodeKind::Eq, "#FUNCTION_IS_ONE",
                                     countOf(ctx, answers), kOneStep),
                        several, "#FUNCTION_IF_ONE");
    copyRegister(ctx, heldAs(ctx, name, firstOf(ctx, answers).first), held,
                 "#FUNCTION_ONE");
    emit::branchAlways(ctx, done, "#FUNCTION_ONE_DONE");
    emit::placeLabel(ctx, several);
    copyRegister(ctx, heldAs(ctx, name, listOf(ctx, answers)), held,
                 "#FUNCTION_LIST");
    emit::placeLabel(ctx, done);
    return held;
  }
  const auto &target = *verb.target;
  const auto answers = answersOf(ctx, name, target, actuals);
  const auto shape   = shapeOf(ctx, target);
  // An unsigned callee that answers a list gives its elements one by one.
  if (!shape.one ||
      (!target.local && shape.type.kind == abi::SignatureType::Kind::List))
    return heldAs(ctx, name, listOf(ctx, answers));
  const auto [item, held] = firstOf(ctx, answers);
  assertCell(ctx, held, "#IMPORT_ANSWER_THERE",
             "VPL " + verbText(name) + " answered nothing");
  return heldAs(ctx, name, item);
}

/// The one answer a fold goes on with.
CellRef foldAnswer(LowerContext &ctx, const std::string &name, const Verb &verb,
                   CellRef left, CellRef right) {
  const std::array actuals{streamOfOne(ctx, left), streamOfOne(ctx, right)};
  constexpr std::int64_t kOneAndASecond = 2;
  const auto answers =
      verb.target != nullptr
          ? answersOf(ctx, name, *verb.target, actuals, kOneAndASecond)
          : answersOf(ctx, name, *verb.function, actuals);
  const auto count  = ctx.core().arena().makeCell();
  const auto result = ctx.core().arena().makeCell();
  zero(ctx, count, "#IMPORT_FOLD_COUNT");
  forEachIn(ctx, answers, [&](CellRef item) {
    copyRegister(ctx, item, result, "#IMPORT_FOLD_ANSWER");
    increment(ctx, count, "#IMPORT_FOLD_COUNT");
  });
  assertCell(
      ctx,
      emitBinaryOp(ctx, OpcodeKind::Eq, "#IMPORT_FOLD_ONE", count, kOneStep),
      "#IMPORT_FOLD_ONE_ANSWER",
      "VPL reduction with the " + verbText(name) +
          " needs one answer from each call");
  return result;
}

/// The right fold of the items of `stream`, as APL reads `f/ v`.
CellRef foldStream(LowerContext &ctx, const std::string &name, const Verb &verb,
                   CellRef stream) {
  auto &arena      = ctx.core().arena();
  const auto acc   = arena.makeCell();
  const auto begun = arena.makeCell();
  zero(ctx, begun, "#IMPORT_FOLD_BEGUN");
  forEachIn(
      ctx, stream,
      [&](CellRef item) {
        const auto first = emit::mintLabel(ctx, "#IMPORT_FOLD_FIRST");
        const auto next  = emit::mintLabel(ctx, "#IMPORT_FOLD_NEXT");
        emit::branchIfFalse(ctx, begun, first, "#IMPORT_FOLD_IF_FIRST");
        copyRegister(ctx, foldAnswer(ctx, name, verb, item, acc), acc,
                     "#IMPORT_FOLDED");
        emit::branchAlways(ctx, next, "#IMPORT_FOLD_ON");
        emit::placeLabel(ctx, first);
        copyRegister(ctx, item, acc, "#IMPORT_FOLD_LAST");
        increment(ctx, begun, "#IMPORT_FOLD_BEGUN");
        emit::placeLabel(ctx, next);
      },
      true);
  assertCell(
      ctx,
      emitBinaryOp(ctx, OpcodeKind::Eq, "#IMPORT_FOLD_ANY", begun, kOneStep),
      "#IMPORT_FOLD_NOT_EMPTY",
      "VPL reduce of an empty rank has no identity for " + name);
  return acc;
}

/// `value`, which heldAs gave, in a cell of its own.
CellRef inFreshCell(LowerContext &ctx, CellRef value) {
  const auto cell = computed(ctx, OpcodeKind::BoxScalar, "#IMPORT_CELL",
                             {textConstant(ctx, "")});
  emit::copyValue(ctx, value, cell, CopyOrigin::Name);
  return cell;
}

/// The one value in @p answers, in a cell of its own.
CellRef onlyAnswer(LowerContext &ctx, const std::string &name,
                   const CellRef answers) {
  const auto [item, held] = firstOf(ctx, answers);
  assertCell(ctx, held, "#IMPORT_ANSWER_THERE",
             "VPL " + verbText(name) + " answered nothing");
  return inFreshCell(ctx, heldAs(ctx, name, item));
}

/// The one value in @p answers, whole and lazy: held in a cell, and read as far
/// as a verb reaches.
CellRef heldLazily(LowerContext &ctx, const std::string &name,
                   const CellRef answers,
                   const std::span<const CellRef> operands) {
  const auto [item, present] = firstOf(ctx, answers);
  assertCell(ctx, present, "#IMPORT_ANSWERED",
             "VPL " + verbText(name) + " gave no answer");
  const auto held = ctx.core().arena().makeCell();
  const auto hold = ctx.emitOp(OpcodeKind::Force, "#IMPORT_HOLD");
  ctx.emitInput(hold, item);
  ctx.emitInputConstant(
      hold, static_cast<std::int64_t>(zigzag::vortex::LazyMode::Trap) |
                zigzag::vortex::lazyHeldOperand |
                zigzag::vortex::lazyHeldResult |
                zigzag::vortex::lazyNamesOrigin);
  ctx.emitOutput(hold, held);
  ctx.markLazyList(held, name);
  emit::mergeRankInputDependencies(ctx, held, operands);
  return held;
}

} // namespace

CellRef readLazyList(LowerContext &ctx, const CellRef list,
                     const std::optional<CellRef> count,
                     const std::string_view tooFew) {
  using zigzag::vortex::LazyMode;
  // A VPL expression has no failure, so one inside a lazy value is a fault.
  constexpr std::int64_t mode = static_cast<std::int64_t>(LazyMode::Trap) |
                                zigzag::vortex::lazyHeldOperand;
  auto &arena      = ctx.core().arena();
  const auto grab  = ctx.core().dims().grab;
  const auto step  = ctx.core().dims().step;
  const auto force = [&](const OpcodeKind kind, const std::string_view label,
                         const CellRef from, const CellRef to) {
    const auto op = ctx.emitOp(kind, label);
    ctx.emitInput(op, from);
    ctx.emitInputConstant(op, mode);
    ctx.emitOutput(op, to);
  };
  const auto follow = [&](const CellRef from, const zigzag::DimRef dim) {
    const auto out = arena.makeCell();
    const auto op  = ctx.emitOp(OpcodeKind::Link, "#LAZY_LIST_FIELD");
    ctx.emitInput(op, from);
    ctx.emitInput(op, dim);
    ctx.emitInputConstant(op, std::int64_t{1});
    ctx.emitOutput(op, out);
    return out;
  };

  const std::string verb = ctx.lazyListVerb(list);
  const auto result  = beginResult(ctx, ctx.resolveDimension(kResultDimension));
  const auto current = arena.makeCell();
  // All of a list is evaluated under the limit first, so one with no end says
  // so instead of filling the arena.
  force(count ? OpcodeKind::Force : OpcodeKind::ForceDeep, "#LAZY_LIST_OPEN",
        list, current);
  std::optional<CellRef> left;
  if (count) {
    const auto box = ctx.emitOp(OpcodeKind::BoxScalar, "#LAZY_LIST_LEFT");
    left           = arena.makeCell();
    ctx.emitInput(box, *count);
    ctx.emitOutput(box, *left);
  }
  const auto took = [&] {
    if (left)
      emit::copyValue(ctx,
                      emitBinaryOp(ctx, OpcodeKind::Sub, "#LAZY_LIST_TOOK",
                                   *left, std::int64_t{1}),
                      *left);
  };
  const auto top     = emit::mintLabel(ctx, "#LAZY_LIST_NEXT");
  const auto scalar  = emit::mintLabel(ctx, "#LAZY_LIST_SCALAR");
  const auto single  = emit::mintLabel(ctx, "#LAZY_LIST_SINGLE");
  const auto other   = emit::mintLabel(ctx, "#LAZY_LIST_OTHER");
  const auto end     = emit::mintLabel(ctx, "#LAZY_LIST_END");
  const auto element = arena.makeCell();
  // Only the initial value may stand for itself. Once an element is taken the
  // list must end in structural nil.
  const auto taken = arena.makeCell();
  copyRegister(ctx, ctx.emitConstant(false), taken, "#LAZY_LIST_FRESH");
  emit::placeLabel(ctx, top);
  if (left)
    emit::branchIfFalse(ctx,
                        emitBinaryOp(ctx, OpcodeKind::Gt, "#LAZY_LIST_MORE",
                                     *left, std::int64_t{0}),
                        end, "#LAZY_LIST_IF_MORE");
  const auto head = follow(current, grab);
  emit::branchIfFalse(
      ctx,
      emitBinaryOp(ctx, OpcodeKind::SameCell, "#LAZY_LIST_ANY", head, head),
      scalar, "#LAZY_LIST_IF_ANY");
  emit::branchIfFalse(ctx,
                      emitBinaryOp(ctx, OpcodeKind::Eq, "#LAZY_LIST_IS_LIST",
                                   current, ctx.emitConstant(std::string{"."})),
                      other, "#LAZY_LIST_IF_LIST");
  // An array holds what an element is, so all of it is evaluated.
  force(OpcodeKind::ForceDeep, "#LAZY_LIST_ELEMENT", head, element);
  std::ignore =
      mintValue(ctx, result, heldAs(ctx, verb, element), CopyOrigin::Name);
  took();
  copyRegister(ctx, ctx.emitConstant(true), taken, "#LAZY_LIST_TOOK_ANY");
  // The tail is evaluated only for another element.
  if (left)
    emit::branchIfFalse(ctx,
                        emitBinaryOp(ctx, OpcodeKind::Gt, "#LAZY_LIST_MORE",
                                     *left, std::int64_t{0}),
                        end, "#LAZY_LIST_IF_MORE");
  force(OpcodeKind::Force, "#LAZY_LIST_TAIL", follow(head, step), current);
  emit::branchAlways(ctx, top, "#LAZY_LIST_LOOP");
  // The end of a list, or an answer that is no list: one element, itself.
  emit::placeLabel(ctx, scalar);
  emit::branchIfFalse(ctx, structuralNil(ctx, current, "#LAZY_LIST_NIL"), other,
                      "#LAZY_LIST_IF_NIL");
  emit::branchAlways(ctx, end, "#LAZY_LIST_NIL");
  emit::placeLabel(ctx, other);
  emit::branchIfFalse(ctx, taken, single, "#LAZY_LIST_IF_TOOK");
  stopRun(ctx, "VPL: the " + verbText(verb) +
                   " answered a list that does not end in []");
  emit::placeLabel(ctx, single);
  std::ignore =
      mintValue(ctx, result, heldAs(ctx, verb, current), CopyOrigin::Name);
  took();
  emit::placeLabel(ctx, end);
  if (left)
    assertCell(ctx,
               emitBinaryOp(ctx, OpcodeKind::Lte, "#LAZY_LIST_FITS", *left,
                            std::int64_t{0}),
               "#LAZY_LIST_FITS", tooFew);
  std::vector<CellRef> inputs{list};
  if (count) inputs.push_back(*count);
  return finishRank(ctx, result, inputs);
}

CellRef lowerFunctionCall(LowerContext &ctx, const std::string &name,
                          const CellRef function,
                          const std::span<const CellRef> operands,
                          const WrittenAnswers *const written) {
  // A handed on answer is a stream already.
  const auto isVector = [&](const CellRef operand) {
    return ctx.valenceOf(operand) == 1 && !ctx.isEnclosed(operand) &&
           !ctx.handedOver(operand);
  };
  std::vector<CellRef> actuals;
  std::size_t version = 0;
  for (std::size_t index = 0; index < operands.size(); ++index) {
    const CellRef operand = operands[index];
    const auto given      = argumentStream(ctx, name, operand);
    const bool whole      = written != nullptr && isVector(operand);
    actuals.push_back(whole ? streamOfOne(ctx, listOf(ctx, given)) : given);
    if (whole || ctx.valenceOf(operand) > 1 || ctx.isEnclosed(operand))
      version |= std::size_t{1} << index;
  }
  const auto answers = answersOf(ctx, name, function, actuals);
  const bool one     = std::ranges::none_of(operands, [&](const CellRef each) {
    return ctx.handedOver(each).has_value();
  });
  if (written != nullptr && one && version < written->size() &&
      (*written)[version]) {
    const auto valence = *(*written)[version];
    if (valence == 0) return onlyAnswer(ctx, name, answers);
    if (valence == 2) return matrixOfStream(ctx, name, answers, operands);
  }
  return rankOfStream(ctx, name, answers, operands);
}

CellRef lowerHeldCall(LowerContext &ctx, const CellRef value,
                      const std::span<const CellRef> operands) {
  return lowerFunctionCall(
      ctx, std::string{kCalledValue},
      functionIn(
          ctx, value,
          "VPL brackets after a single value call the function it holds, "
          "and this one holds no function to call"),
      operands, ctx.writtenAnswers(value));
}

Maybe lowerImportedCall(LowerContext &ctx, const std::string &name,
                        const std::span<const CellRef> operands,
                        const std::int64_t limit, const bool handOver) {
  const auto verb = callee(ctx, name, operands.size());
  if (verb.target == nullptr)
    return lowerFunctionCall(ctx, name, *verb.function, operands, verb.written);
  const auto &target = *verb.target;
  const auto &link   = target.link;
  const auto isOne   = [&](const CellRef operand) {
    const auto given = ctx.handedOver(operand);
    return !ctx.isRank(operand) && !ctx.isEnclosed(operand) &&
           !(given && given->several);
  };
  std::vector<CellRef> actuals;
  for (CellRef operand : operands) {
    // A lazy answer may keep an argument after the call, when the cell it was
    // computed into may hold another. An element of an array is a cell already.
    if (link.lazyAnswers && isOne(operand) && !ctx.handedOver(operand)) {
      const auto keep = ctx.emitOp(OpcodeKind::Force, "#IMPORT_KEEP");
      ctx.emitInput(keep, operand);
      ctx.emitInputConstant(keep, zigzag::vortex::lazyKeep);
      operand = ctx.core().arena().makeCell();
      ctx.emitOutput(keep, operand);
    }
    actuals.push_back(argumentStream(ctx, name, operand));
  }
  // An operand of several values may mean several calls, each with an answer
  // of its own, so all of them are asked for in full.
  if (link.lazyAnswers && std::ranges::all_of(operands, isOne))
    return heldLazily(ctx, name,
                      answersOf(ctx, name, target, actuals, limit,
                                zigzag::vortex::callAnswerLazy),
                      operands);
  const auto answers = answersOf(ctx, name, target, actuals, limit);
  // Without a signature of its own the import keeps the shape the callee's
  // form gives: a stream is a rank, and a cell a scalar.
  const auto shape = target.local
                         ? shapeOf(ctx, target)
                         : AnswerShape{.one = answersCell(ctx, target)};
  using Kind       = abi::SignatureType::Kind;
  // A routine's answers are cells; a function's may still have to be read.
  if (handOver && (shape.one ? shape.type.kind != Kind::List
                             : link.form == abi::CallForm::Frame)) {
    const auto answer = ctx.core().arena().makeCell();
    ctx.handOver(answer, {.stream = answers, .several = !shape.one});
    return answer;
  }
  if (!shape.one) return rankOfStream(ctx, name, answers, operands);
  if (shape.type.kind == Kind::List)
    return shape.type.parts.front().kind == Kind::List
               ? matrixOfStream(ctx, name, answers, operands)
               : rankOfStream(ctx, name, answers, operands);
  return onlyAnswer(ctx, name, answers);
}

Maybe lowerImportedEach(LowerContext &ctx, const std::string &name,
                        const CellRef operand) {
  const auto verb     = callee(ctx, name, 1);
  const auto answered = [&](const CellRef item) {
    return elementAnswer(ctx, name, verb, std::array{item});
  };
  constexpr std::size_t kMatrix = 2;
  const auto valence = ctx.isEnclosed(operand) ? 0 : ctx.valenceOf(operand);
  if (valence > kMatrix)
    refuseImport(name, "under ¨ takes a scalar, a vector or a matrix");
  if (valence == kMatrix) {
    // Each cell of a matrix, into a matrix of the same rows.
    const auto extents = extentsOf(ctx, operand);
    auto lattice       = beginLattice(ctx);
    walkAxis(ctx, operand, operand, 0, extents, [&](const CellRef row) {
      beginRow(ctx, lattice);
      walkAxis(ctx, operand, row, 1, extents, [&](const CellRef item) {
        mintInRow(ctx, lattice, answered(item), CopyOrigin::Name);
      });
      endRow(ctx, lattice);
    });
    const auto root = endLattice(ctx, lattice);
    emit::mergeRankInputDependencies(ctx, root, std::array{operand});
    return root;
  }
  const auto items = argumentStream(ctx, name, operand);
  // A scalar, or what a box holds as one list.
  if (!ctx.isRank(operand) || ctx.isEnclosed(operand))
    return inFreshCell(ctx, answered(firstOf(ctx, items).first));
  const auto result = beginResult(ctx, ctx.resolveDimension(kResultDimension));
  forEachIn(ctx, items, [&](CellRef item) {
    std::ignore = mintValue(ctx, result, answered(item), CopyOrigin::Name);
  });
  return finishRank(ctx, result, std::array{operand});
}

Maybe lowerImportedFold(LowerContext &ctx, const std::string &name,
                        const CellRef operand, const bool scan) {
  const auto verb = callee(ctx, name, 2);
  if (!ctx.isEnclosed(operand) && ctx.valenceOf(operand) > 1)
    refuseImport(name, "folds a vector, and this array has several axes");
  const auto items = argumentStream(ctx, name, operand);
  if (!scan)
    return inFreshCell(ctx,
                       heldAs(ctx, name, foldStream(ctx, name, verb, items)));
  // Each prefix folded from its end, as APL reads `f\ v`.
  const auto prefix = freshStream(ctx, "#IMPORT_SCAN_PREFIX");
  const auto result = beginResult(ctx, ctx.core().dims().step);
  forEachIn(ctx, items, [&](CellRef item) {
    append(ctx, item, prefix);
    std::ignore = mintValue(
        ctx, result, heldAs(ctx, name, foldStream(ctx, name, verb, prefix)),
        CopyOrigin::Name);
  });
  return finishRank(ctx, result, std::array{operand});
}

CellRef importedPairAnswer(LowerContext &ctx, const std::string &name,
                           const CellRef left, const CellRef right) {
  return elementAnswer(ctx, name, callee(ctx, name, 2),
                       std::array{left, right});
}

namespace {

/// What a call entered the program for: nothing for the program's own run,
/// its cells one by one, or the one list they make.
constexpr std::int64_t kNothingWanted = 0;
constexpr std::int64_t kCellsWanted   = 1;
constexpr std::int64_t kListWanted    = 2;

/// Fills @p answers with what @p result answers a call that asks for
/// @p wanted.
void answerCall(LowerContext &ctx, const CellRef result, const CellRef wanted,
                const CellRef answers) {
  const std::string name{"main"};
  const auto cells  = argumentStream(ctx, name, result);
  const bool isList = ctx.isEnclosed(result) || ctx.valenceOf(result) > 1;
  const auto single = emit::mintLabel(ctx, "#VIEW_ONE_BY_ONE");
  const auto done   = emit::mintLabel(ctx, "#VIEW_ANSWERED");
  if (!ctx.isRank(result) || ctx.isEnclosed(result)) {
    append(ctx, cells, answers);
    return;
  }
  emit::branchIfFalse(
      ctx,
      emitBinaryOp(ctx, OpcodeKind::Eq, "#VIEW_IS_LIST", wanted, kListWanted),
      single, "#VIEW_IF_LIST");
  append(ctx, isList ? cells : listOf(ctx, cells), answers);
  emit::branchAlways(ctx, done, "#VIEW_LIST_DONE");
  emit::placeLabel(ctx, single);
  if (isList)
    walkAxes(ctx, result, result, 0, extentsOf(ctx, result),
             [&](CellRef item) { appendCell(ctx, item, answers); });
  else
    append(ctx, cells, answers);
  emit::placeLabel(ctx, done);
}

/// What the view's one answer cell holds for @p item: its value, or for a term
/// with arguments a reference to it, since a value alone is only its name.
CellRef yieldedAs(LowerContext &ctx, const CellRef item) {
  const auto held  = ctx.core().arena().makeCell();
  const auto cell  = computed(ctx, OpcodeKind::Deref, "#VIEW_ITEM", {item});
  const auto plain = emit::mintLabel(ctx, "#VIEW_ITEM_PLAIN");
  const auto done  = emit::mintLabel(ctx, "#VIEW_ITEM_HELD");
  // A term names its arguments, and structural nil names itself on d.nil.
  // Both have to travel as the cell they are: copying only the "[]" text
  // would turn the empty list into a user string.
  const auto isTerm =
      computed(ctx, OpcodeKind::Or, "#VIEW_ITEM_IS_TERM",
               {emit::namesCell(ctx, linked(ctx, cell, ctx.core().dims().grab)),
                structuralNil(ctx, cell, "#VIEW_ITEM_IS_NIL")});
  emit::branchIfFalse(ctx, isTerm, plain, "#VIEW_IF_TERM");
  copyRegister(ctx,
               computed(ctx, OpcodeKind::MakeReference, "#VIEW_TERM", {cell}),
               held, "#VIEW_TERM_HELD");
  emit::branchAlways(ctx, done, "#VIEW_TERM_DONE");
  emit::placeLabel(ctx, plain);
  copyRegister(ctx, cell, held, "#VIEW_VALUE");
  emit::placeLabel(ctx, done);
  return held;
}

/// Yields the items of @p answers one by one, and the entries that ask for
/// them: a call writes its arguments to the inputs of the entry's first op,
/// which are @p arguments.
ViewCells yieldAnswers(LowerContext &ctx, const CellRef wanted,
                       const CellRef answers,
                       const std::span<const CellRef> arguments) {
  auto &arena         = ctx.core().arena();
  const CellRef out   = arena.makeCell();
  const auto begin    = ctx.emitOp(OpcodeKind::StreamBegin, "#VIEW_CELLS_WALK");
  const auto iterator = arena.makeCell();
  ctx.emitInput(begin, answers);
  ctx.emitOutput(begin, iterator);
  std::optional<CellRef> halt;
  std::vector<CellRef> ops;
  emit::iteratorLoop(ctx, iterator, [&](CellRef item) {
    const auto next   = emit::mintLabel(ctx, "#VIEW_CELLS_NEXT");
    const auto choice = ctx.emitOp(OpcodeKind::Choice, "#VIEW_CELLS_CHOICE");
    ctx.emitInput(choice, next);
    emit::copyValue(ctx, yieldedAs(ctx, item), out);
    halt = ctx.emitOp(OpcodeKind::Halt, "#VIEW_CELLS_YIELD");
    emit::placeLabel(ctx, next);
  });
  ctx.emitOp(OpcodeKind::Fail, "#VIEW_CELLS_DONE");

  // An entry takes the arguments, says what is wanted, then runs the program.
  const auto entryFor = [&](const std::int64_t what) {
    const auto entry = ctx.mintOpcode(OpcodeKind::Nop, "#VIEW_CELLS_ENTRY");
    for (const CellRef argument : arguments) ctx.emitInput(entry, argument);
    const auto want = ctx.mintOpcode(OpcodeKind::Add, "#VIEW_CELLS_WANTED");
    ctx.emitInputConstant(want, what);
    ctx.emitInputConstant(want, std::int64_t{0});
    ctx.emitOutput(want, wanted);
    const auto start = ctx.mintOpcode(OpcodeKind::Jump, "#VIEW_CELLS_START");
    ctx.emitInput(start, ctx.entryOpcode());
    std::optional<CellRef> before;
    for (const CellRef op : {entry, want, start}) {
      if (before)
        zigzag::expectWritten(
            arena.link(*before, ctx.core().dims().spin, DimVector::POS, op));
      ops.push_back(op);
      before = op;
    }
    return entry;
  };
  const auto entry     = entryFor(kCellsWanted);
  const auto listEntry = entryFor(kListWanted);
  return {.entry     = entry,
          .listEntry = listEntry,
          .halt      = *halt,
          .out       = out,
          .ops       = std::move(ops)};
}

/// Goes to @p otherwise unless @p cell holds a list, or, with @p list unset,
/// unless it holds anything else.
void requireShape(LowerContext &ctx, const CellRef cell, const bool list,
                  const CellRef otherwise) {
  const auto at     = computed(ctx, OpcodeKind::Deref, "#ARGUMENT", {cell});
  const auto pair   = emit::mintLabel(ctx, "#ARGUMENT_PAIR");
  const auto fits   = emit::mintLabel(ctx, "#ARGUMENT_FITS");
  const auto fields = linked(ctx, at, ctx.core().dims().grab);
  const auto check  = [&](const std::string_view functor) {
    const auto same = functor == kEmptyList
                           ? structuralNil(ctx, at, "#ARGUMENT_IS_LIST")
                           : computed(ctx, OpcodeKind::Eq, "#ARGUMENT_IS_LIST",
                                      {at, textConstant(ctx, functor)});
    emit::branchIfFalse(
        ctx,
        list ? same
              : computed(ctx, OpcodeKind::Not, "#ARGUMENT_IS_VALUE", {same}),
        otherwise, "#ARGUMENT_IF_FITS");
  };
  emit::branchIfFalse(ctx,
                      computed(ctx, OpcodeKind::Not, "#ARGUMENT_IS_ATOM",
                               {emit::namesCell(ctx, fields)}),
                      pair, "#ARGUMENT_IF_PAIR");
  check(kEmptyList);
  emit::branchAlways(ctx, fits, "#ARGUMENT_CHECKED");
  emit::placeLabel(ctx, pair);
  check(kPair);
  emit::placeLabel(ctx, fits);
}

} // namespace

ViewCells emitViewCells(LowerContext &ctx, const CellRef view) {
  // The program's own run finds nothing wanted and goes on to its Halt; an
  // export's entry says what is, then runs the program.
  const CellRef wanted = ctx.core().arena().makeScalarCell(kNothingWanted);
  const auto end       = emit::mintLabel(ctx, "#VIEW_CELLS_END");
  emit::branchIfFalse(ctx,
                      emitBinaryOp(ctx, OpcodeKind::Gt, "#VIEW_CELLS_ASKED",
                                   wanted, kNothingWanted),
                      end, "#VIEW_CELLS_IF_WANTED");
  const auto answers = freshStream(ctx, "#VIEW_CELLS");
  answerCall(ctx, view, wanted, answers);
  auto cells = yieldAnswers(ctx, wanted, answers, {});
  emit::placeLabel(ctx, end);
  return cells;
}

FunctionBody::FunctionBody(LowerContext &ctx, const std::size_t arguments,
                           const bool called)
    : ctx_(ctx), wanted_(ctx.core().arena().makeScalarCell(
                     called ? kCellsWanted : kNothingWanted)),
      called_(called), answers_(freshStream(ctx, "#VIEW_CELLS")),
      yield_(emit::mintLabel(ctx, "#FUNCTION_ANSWERS")) {
  for (std::size_t index = 0; index < arguments; ++index)
    arguments_.push_back(ctx.core().arena().makeCell());
}

std::vector<CellRef> FunctionBody::begin(const std::vector<std::string> &names,
                                         const std::vector<bool> &ranks) {
  next_ = emit::mintLabel(ctx_, "#FUNCTION_NEXT_VERSION");
  // A call of a function given says when it is none.
  for (std::size_t index = 0; index < arguments_.size(); ++index)
    if (!isOperandName(names[index]))
      requireShape(ctx_, arguments_[index], ranks[index], *next_);
  std::vector<CellRef> values;
  for (std::size_t index = 0; index < arguments_.size(); ++index)
    values.push_back(
        ranks[index]
            ? rankOfStream(ctx_, names[index],
                           termStream(ctx_, arguments_[index]), {})
            : inFreshCell(ctx_, heldAs(ctx_, names[index], arguments_[index])));
  return values;
}

void FunctionBody::end(const CellRef result) {
  // A call of a function in braces answers a matrix as the list of its rows.
  const auto wanted = called_ && ctx_.valenceOf(result) > 1
                          ? ctx_.core().arena().makeScalarCell(kListWanted)
                          : wanted_;
  answerCall(ctx_, result, wanted, answers_);
  emit::branchAlways(ctx_, yield_, "#FUNCTION_ANSWERED");
  emit::placeLabel(ctx_, *next_);
}

ViewCells FunctionBody::finish() {
  stopRun(ctx_, "VPL: this function takes no arguments of these shapes");
  emit::placeLabel(ctx_, yield_);
  return yieldAnswers(ctx_, wanted_, answers_, arguments_);
}

CellRef FunctionBody::finishCall() {
  stopRun(ctx_, "VPL: this function takes no arguments of these shapes");
  emit::placeLabel(ctx_, yield_);
  ctx_.emitOp(OpcodeKind::Return, "#FUNCTION_RETURNS");
  return answers_;
}

CellRef capturedStream(LowerContext &ctx, const std::string &name,
                       const CellRef cell) {
  if (ctx.isEnclosed(cell) || ctx.valenceOf(cell) > 2)
    refuse("VPL: a function in braces keeps the value of a name that holds one "
           "value, a vector or a matrix, and " +
           name + " holds another array");
  if (!ctx.isRank(cell)) return streamOfOne(ctx, inFreshCell(ctx, cell));
  const auto cells = argumentStream(ctx, name, cell);
  return ctx.valenceOf(cell) > 1 ? cells : streamOfOne(ctx, listOf(ctx, cells));
}

CellRef capturedValue(LowerContext &ctx, const std::string &name,
                      const CellRef held, const std::size_t valence) {
  if (valence == 0) return inFreshCell(ctx, heldAs(ctx, name, held));
  return valence == 1 ? rankOfStream(ctx, name, termStream(ctx, held), {})
                      : matrixOfStream(ctx, name, streamOfOne(ctx, held), {});
}

CellRef functionValue(LowerContext &ctx, const CellRef function) {
  return inFreshCell(ctx, heldAs(ctx, std::string{kWrittenFunction}, function));
}

CellRef rankOfCells(LowerContext &ctx, const std::span<const CellRef> cells,
                    const zigzag::DimRef dimension) {
  auto first = cells.front();
  if (ctx.inWritten()) {
    const auto result = beginResult(ctx, dimension);
    for (const CellRef cell : cells) std::ignore = mintValue(ctx, result, cell);
    first = endResult(ctx, result);
  } else {
    zigzag::expectWritten(ctx.core().arena().linkChain(
        std::vector(cells.begin(), cells.end()), dimension, DimVector::POS));
  }
  ctx.rankAxes()[first] = {DirectedDim{dimension, DimVector::POS}};
  return first;
}

} // namespace lower
} // namespace xanadu::vpl
