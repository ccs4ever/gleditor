/**
 * @file lower_import.cpp
 * @brief `import 'path' (name ...)` in VPL (OAF-23 step 2): a Routine or
 *        Generator export of another module used as a verb.
 *
 * `f x` passes one argument and `x f y` two, the left first. An argument
 * passes as a stream of its cells in the order the view presents them (a
 * scalar is a stream of one), or as the cell itself where the callee's port
 * takes a Cell. A stream result becomes a fresh rank on d.1 whose cells hold
 * copies of the result's values; a Cell result is a scalar.
 *
 * A module build lowers the call to a LinkedCall whose holder becomes a
 * binding row of the manifest. A plain compile has no manifest: the callee's
 * descriptor is on this core, so the call enters it directly.
 */
#include <array>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include "common/xanadu/vortex/module_link.hpp"
#include "common/xanadu/vpl/compiler.hpp"
#include "common/xanadu/vpl/graph_emit.hpp"
#include "common/xanadu/vpl/lower_decls.hpp"
#include "common/xanadu/vpl/lower_support.hpp"

namespace xanadu::vpl {

namespace abi = zigzag::vortex::abi;

void VPLCompiler::resolveImports(const Program &program) {
  importedVerbs_.clear();
  for (const auto &declaration : program.imports()) {
    for (const auto &name : declaration.names) {
      auto target = abi::findImportTarget(vm_, declaration.modulePath,
                                          abi::ExportKey{name}, "this program");
      if (!target)
        throw std::invalid_argument("VPL import of " + name + " from '" +
                                    declaration.modulePath +
                                    "': " + target.error().message);
      if (!importedVerbs_.emplace(name, std::move(*target)).second)
        throw std::invalid_argument("VPL duplicate import of " + name);
    }
  }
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

[[noreturn]] void refuseImport(const std::string &name,
                               const std::string &why) {
  refuse("VPL imported verb " + name + " " + why);
}

void refuseOperand(LowerContext &ctx, const std::string &name, CellRef cell) {
  if (ctx.dimensionValuesOf(cell) != nullptr)
    refuseImport(name, "takes no dimension value");
  if (ctx.isEnclosed(cell)) refuseImport(name, "takes no enclosed value");
  if (ctx.valenceOf(cell) > 1)
    refuseImport(name, "takes a scalar or a vector, not a rank of valence " +
                           std::to_string(ctx.valenceOf(cell)));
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

// The cells of `operand` as a stream: a vector in the order its view presents
// them, a scalar as itself.
CellRef argumentStream(LowerContext &ctx, CellRef operand) {
  const auto stream = freshStream(ctx, "#IMPORT_ARGUMENTS");
  if (const auto *axes = ctx.axesOf(operand); axes != nullptr && !axes->empty())
    walkView(ctx, operand, axes->front(),
             [&](CellRef item) { append(ctx, item, stream); });
  else
    append(ctx, operand, stream);
  return stream;
}

// A stream result as a fresh rank on d.1 holding copies of its values.
CellRef rankOfStream(LowerContext &ctx, CellRef stream,
                     std::span<const CellRef> inputs) {
  const auto dimension = ctx.resolveDimension(kResultDimension);
  const auto result    = beginResult(ctx, dimension);
  const auto begin     = ctx.emitOp(OpcodeKind::StreamBegin, "#IMPORT_RESULT");
  ctx.emitInput(begin, stream);
  const auto iterator = ctx.core().arena().makeCell();
  ctx.emitOutput(begin, iterator);
  emit::iteratorLoop(ctx, iterator, [&](CellRef item) {
    std::ignore = mintValue(ctx, result, item);
  });
  const auto first      = endResult(ctx, result);
  ctx.rankAxes()[first] = {DirectedDim{dimension, DimVector::POS}};
  emit::mergeRankInputDependencies(ctx, first, inputs);
  return first;
}

std::string arity(const abi::ResolvedLink &link) {
  if (link.minFormals == link.maxFormals)
    return std::to_string(link.minFormals);
  if (link.variadic) return std::to_string(link.minFormals) + " or more";
  return std::to_string(link.minFormals) + " to " +
         std::to_string(link.maxFormals);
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

  const auto dimension = ctx.resolveDimension(kResultDimension);
  const auto result    = beginResult(ctx, dimension);
  const auto current   = arena.makeCell();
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
  const auto end     = emit::mintLabel(ctx, "#LAZY_LIST_END");
  const auto element = arena.makeCell();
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
                      single, "#LAZY_LIST_IF_LIST");
  force(OpcodeKind::Force, "#LAZY_LIST_ELEMENT", head, element);
  std::ignore = mintValue(ctx, result, element);
  took();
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
  emit::branchIfFalse(ctx,
                      emitBinaryOp(ctx, OpcodeKind::Eq, "#LAZY_LIST_IS_NIL",
                                   current,
                                   ctx.emitConstant(std::string{"[]"})),
                      single, "#LAZY_LIST_IF_NIL");
  emit::branchAlways(ctx, end, "#LAZY_LIST_NIL");
  emit::placeLabel(ctx, single);
  std::ignore = mintValue(ctx, result, current);
  took();
  emit::placeLabel(ctx, end);
  if (left)
    assertCell(ctx,
               emitBinaryOp(ctx, OpcodeKind::Lte, "#LAZY_LIST_FITS", *left,
                            std::int64_t{0}),
               "#LAZY_LIST_FITS", tooFew);
  const auto first      = endResult(ctx, result);
  ctx.rankAxes()[first] = {DirectedDim{dimension, DimVector::POS}};
  std::vector<CellRef> inputs{list};
  if (count) inputs.push_back(*count);
  emit::mergeRankInputDependencies(ctx, first, inputs);
  return first;
}

Maybe lowerImportedCall(LowerContext &ctx, const std::string &name,
                        const std::optional<CellRef> left,
                        const CellRef right) {
  const auto *target = ctx.importedVerb(name);
  if (target == nullptr) refuse("VPL verb " + name + " is not imported");
  const auto &link = target->link;

  std::vector<CellRef> operands;
  if (left) operands.push_back(*left);
  operands.push_back(right);
  for (const CellRef operand : operands) refuseOperand(ctx, name, operand);
  if (operands.size() < link.minFormals ||
      (!link.variadic && operands.size() > link.maxFormals))
    refuseImport(name, "from '" + target->path + "' takes " + arity(link) +
                           " arguments; the call passes " +
                           std::to_string(operands.size()));

  // A plain run calls image code through a link site of its own, in a
  // scratch instance made for the run.
  const bool plainImage = link.image && !ctx.buildingModule();
  const bool linked     = ctx.buildingModule() || plainImage;
  auto &arena           = ctx.core().arena();
  CellRef holder        = zigzag::noCell;
  if (plainImage) {
    auto site = abi::plainImageLink(ctx.vm(), *target);
    if (!site) refuseImport(name, site.error().message);
    holder = *site;
  } else {
    holder = arena.makeCell();
  }
  const auto label  = std::string{linked ? "#LINKED_CALL " : "#IMPORT_CALL "} +
                     target->path + " " + name;

  if (link.form == abi::CallForm::Frame) {
    const auto frame = ctx.vm().frameDescriptor(link.descriptor);
    if (!frame) refuseImport(name, frame.error().message);
    if (frame->resultPorts.size() != 1)
      refuseImport(name, "returns " +
                             std::to_string(frame->resultPorts.size()) +
                             " results; a verb returns one");
    std::vector<CellRef> actuals;
    for (std::size_t index = 0; index < operands.size(); ++index) {
      const CellRef operand = operands[index];
      const bool cellPort =
          index < frame->argumentPorts.size() &&
          frame->argumentPorts[index].kind == FramePortKind::Cell;
      if (cellPort && ctx.isRank(operand))
        refuseImport(name, "takes a single cell as argument " +
                               std::to_string(index + 1));
      actuals.push_back(cellPort ? operand : argumentStream(ctx, operand));
    }
    const auto call = ctx.emitOp(
        linked ? OpcodeKind::LinkedCall : OpcodeKind::InvokeFrame, label);
    ctx.emitInput(call, linked ? holder : link.descriptor);
    for (const CellRef actual : actuals) ctx.emitInput(call, actual);
    const bool streamResult =
        frame->resultPorts.front().kind == FramePortKind::Stream;
    const auto result =
        streamResult ? freshStream(ctx, "#IMPORT_RESULTS") : arena.makeCell();
    ctx.emitOutput(call, result);
    if (linked && !plainImage) ctx.addLinkSite(holder, target->id, name);
    return streamResult ? rankOfStream(ctx, result, operands) : result;
  }

  std::vector<CellRef> actuals;
  for (CellRef operand : operands) {
    // A lazy answer may keep an argument after the call, when the cell it was
    // computed into may hold another.
    if (link.lazyAnswers && !ctx.isRank(operand)) {
      const auto box = ctx.emitOp(OpcodeKind::BoxScalar, "#IMPORT_KEEP");
      ctx.emitInput(box, operand);
      operand = arena.makeCell();
      ctx.emitOutput(box, operand);
    }
    actuals.push_back(argumentStream(ctx, operand));
  }
  CellRef callee = holder;
  if (!linked) {
    const auto create =
        ctx.emitOp(OpcodeKind::CreateClosure, "#IMPORT_CLOSURE");
    ctx.emitInput(create, link.descriptor);
    callee = arena.makeCell();
    ctx.emitOutput(create, callee);
  }
  const auto call = ctx.emitOp(
      linked ? OpcodeKind::LinkedCall : OpcodeKind::ApplyClosure, label);
  ctx.emitInput(call, callee);
  ctx.emitInputConstant(
      call, static_cast<std::int64_t>(ClosureCallMode::Explicit) |
                (link.lazyAnswers ? zigzag::vortex::callAnswerLazy : 0));
  ctx.emitInput(call, freshStream(ctx, "#IMPORT_NO_CONTEXT"));
  ctx.emitInputConstant(call, static_cast<std::int64_t>(actuals.size()));
  for (const CellRef actual : actuals) {
    ctx.emitInput(call, ctx.emitConstant(std::string{}));
    ctx.emitInput(call, actual);
  }
  const auto result = arena.makeCell();
  ctx.emitOutput(call, result);
  if (linked && !plainImage) ctx.addLinkSite(holder, target->id, name);
  if (!link.lazyAnswers) return rankOfStream(ctx, result, operands);

  // One value, whole and lazy: held in a cell, and read as far as a verb
  // reaches.
  const auto begin    = ctx.emitOp(OpcodeKind::StreamBegin, "#IMPORT_RESULT");
  const auto iterator = arena.makeCell();
  ctx.emitInput(begin, result);
  ctx.emitOutput(begin, iterator);
  const auto next    = ctx.emitOp(OpcodeKind::IteratorNext, "#IMPORT_ANSWER");
  const auto item    = arena.makeCell();
  const auto present = arena.makeCell();
  ctx.emitInput(next, iterator);
  ctx.emitOutput(next, item);
  ctx.emitOutput(next, present);
  assertCell(ctx, present, "#IMPORT_ANSWERED",
             "VPL imported verb gave no answer");
  const auto held = arena.makeCell();
  const auto hold = ctx.emitOp(OpcodeKind::Force, "#IMPORT_HOLD");
  ctx.emitInput(hold, item);
  ctx.emitInputConstant(
      hold, static_cast<std::int64_t>(zigzag::vortex::LazyMode::Trap) |
                zigzag::vortex::lazyHeldOperand |
                zigzag::vortex::lazyHeldResult);
  ctx.emitOutput(hold, held);
  ctx.markLazyList(held);
  emit::mergeRankInputDependencies(ctx, held, operands);
  return held;
}

} // namespace lower
} // namespace xanadu::vpl
