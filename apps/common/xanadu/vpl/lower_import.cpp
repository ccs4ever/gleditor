/**
 * @file lower_import.cpp
 * @brief `import 'path' (name ...)` in VPL (OAF-23 step 2): a Routine or
 *        Generator export of another module used as a verb.
 *
 * `f x` passes one argument and `x f y` two, the left first. An argument
 * passes as a stream of its cells in the order the view presents them (a
 * scalar is a stream of one), or as the cell itself where the callee's port
 * takes a Cell. `f` alone passes none, which is how another program's view is
 * read: a view is called through the Generator that yields the cells it
 * presents (emitViewCells). A stream result becomes a fresh rank on d.1 whose
 * cells hold copies of the result's values; a Cell result is a scalar.
 *
 * A module build lowers the call to a LinkedCall whose holder becomes a
 * binding row of the manifest. A plain compile has no manifest: the callee's
 * descriptor is on this core, so the call enters it directly.
 */
#include <algorithm>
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

// The one output of the op `kind` over `in`, in a fresh register.
CellRef computed(LowerContext &ctx, OpcodeKind kind, std::string_view label,
                 std::initializer_list<CellRef> in) {
  const auto op = ctx.emitOp(kind, label);
  for (const CellRef cell : in) ctx.emitInput(op, cell);
  const auto out = ctx.core().arena().makeCell();
  ctx.emitOutput(op, out);
  return out;
}

// Copies one answer into `result`: a value as itself, and a list (the logic
// term `.` and `[]` every frontend shares) as its elements, since a rank has
// no nesting. Any other compound answer, a list inside a list and an unbound
// variable have no place in a rank: the run stops and says so, where a copy
// would leave a constructor's name behind in place of its fields.
void mintAnswer(LowerContext &ctx, const Minting &result, CellRef item) {
  const auto &dims    = ctx.core().dims();
  const auto constant = [&](const char *text) {
    return ctx.emitConstant(std::string{text});
  };
  const auto at = emit::aliasRegister(
      ctx, computed(ctx, OpcodeKind::Deref, "#IMPORT_ANSWER", {item}));
  const auto below = [&](CellRef cell, zigzag::DimRef dimension) {
    const auto op = ctx.emitOp(OpcodeKind::Link, "#IMPORT_ANSWER_LINK");
    ctx.emitInput(op, cell);
    ctx.emitInput(op, dimension);
    ctx.emitInputConstant(op, std::int64_t{1});
    const auto out = ctx.core().arena().makeCell();
    ctx.emitOutput(op, out);
    return out;
  };
  // Whether a register names a cell, not whether what that holds is true.
  const auto present = [&](CellRef cell) {
    return computed(ctx, OpcodeKind::SameCell, "#IMPORT_IS_CELL", {cell, cell});
  };
  const auto top      = emit::mintLabel(ctx, "#IMPORT_LIST");
  const auto value    = emit::mintLabel(ctx, "#IMPORT_VALUE");
  const auto bound    = emit::mintLabel(ctx, "#IMPORT_BOUND");
  const auto notEmpty = emit::mintLabel(ctx, "#IMPORT_NOT_EMPTY");
  const auto element  = emit::mintLabel(ctx, "#IMPORT_ELEMENT");
  const auto refused  = emit::mintLabel(ctx, "#IMPORT_REFUSED");
  const auto done     = emit::mintLabel(ctx, "#IMPORT_ANSWERED");
  const auto inList   = ctx.core().arena().makeCell();
  zero(ctx, inList, "#IMPORT_IN_LIST");

  emit::placeLabel(ctx, top);
  const auto fields = below(at, dims.grab);
  emit::branchIfFalse(ctx, present(fields), value, "#IMPORT_IF_TERM");
  emit::branchIfFalse(
      ctx,
      computed(ctx, OpcodeKind::Eq, "#IMPORT_IS_LIST", {at, constant(".")}),
      refused, "#IMPORT_IF_LIST");
  const auto head = computed(ctx, OpcodeKind::Deref, "#IMPORT_HEAD", {fields});
  emit::branchIfFalse(ctx, present(below(head, dims.grab)), element,
                      "#IMPORT_IF_NESTED");
  emit::branchAlways(ctx, refused, "#IMPORT_NESTED");
  emit::placeLabel(ctx, element);
  std::ignore = mintValue(ctx, result, head);
  increment(ctx, inList, "#IMPORT_IN_LIST");
  copyRegister(ctx,
               computed(ctx, OpcodeKind::Deref, "#IMPORT_TAIL",
                        {below(fields, dims.step)}),
               at, "#IMPORT_NEXT");
  emit::branchAlways(ctx, top, "#IMPORT_AGAIN");

  emit::placeLabel(ctx, value);
  emit::branchIfFalse(ctx,
                      computed(ctx, OpcodeKind::IsVar, "#IMPORT_IS_OPEN", {at}),
                      bound, "#IMPORT_IF_OPEN");
  emit::branchAlways(ctx, refused, "#IMPORT_OPEN");
  emit::placeLabel(ctx, bound);
  emit::branchIfFalse(
      ctx,
      computed(ctx, OpcodeKind::Eq, "#IMPORT_IS_EMPTY", {at, constant("[]")}),
      notEmpty, "#IMPORT_IF_EMPTY");
  emit::branchAlways(ctx, done, "#IMPORT_LIST_END");
  emit::placeLabel(ctx, notEmpty);
  // A list whose tail is no list is no rank either.
  emit::branchIfFalse(
      ctx, computed(ctx, OpcodeKind::Not, "#IMPORT_IS_VALUE", {inList}),
      refused, "#IMPORT_IF_VALUE");
  std::ignore = mintValue(ctx, result, at);
  emit::branchAlways(ctx, done, "#IMPORT_VALUE_END");

  emit::placeLabel(ctx, refused);
  const auto stop = ctx.emitOp(OpcodeKind::Assert, "#IMPORT_REFUSE");
  ctx.emitInputConstant(stop, false);
  ctx.emitInputConstant(
      stop, std::string{"VPL: an imported verb answered a compound value or an "
                        "unbound variable, which a rank cannot hold; it "
                        "takes values and lists of values"});
  emit::placeLabel(ctx, done);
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
  emit::iteratorLoop(ctx, iterator,
                     [&](CellRef item) { mintAnswer(ctx, result, item); });
  const auto first      = endResult(ctx, result);
  ctx.rankAxes()[first] = {DirectedDim{dimension, DimVector::POS}};
  emit::mergeRankInputDependencies(ctx, first, inputs);
  return first;
}

// Calls `body` for each cell that axis `index` and the ones after it present
// from `row`. The first axis is walked from the view's origin, whose bound and
// flag it holds. A later one starts again at each cell of the axis before it:
// its bound names the end of the first row, so a bounded one is read by the
// count of cells the first row has.
void walkAxes(LowerContext &ctx, CellRef view, CellRef row, std::size_t index,
              const std::vector<std::optional<CellRef>> &extents,
              gleditor::cpp26::function_ref<void(CellRef item)> body) {
  const auto &axes = *ctx.axesOf(view);
  if (index == axes.size()) {
    body(row);
    return;
  }
  const auto axis = axes[index];
  const auto next = [&](CellRef item) {
    walkAxes(ctx, view, item, index + 1, extents, body);
  };
  if (index == 0) {
    walkView(ctx, view, axis, next);
  } else if (!extents[index]) {
    emit::walkRank(ctx, row, axis.dim, axis.dir, next, std::nullopt);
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
      next(hop(ctx, row, at, axis.dim, axis.dir));
    });
  }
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

ViewCells emitViewCells(LowerContext &ctx, const CellRef view) {
  auto &arena = ctx.core().arena();
  // The program's own run finds the flag unset and goes on to its Halt; the
  // export's entry sets it, then runs the program.
  const CellRef wanted = arena.makeScalarCell(false);
  const auto end       = emit::mintLabel(ctx, "#VIEW_CELLS_END");
  emit::branchIfFalse(ctx, wanted, end, "#VIEW_CELLS_IF_WANTED");

  const auto cells = freshStream(ctx, "#VIEW_CELLS");
  if (const auto *axes = ctx.axesOf(view); axes != nullptr && !axes->empty()) {
    std::vector<std::optional<CellRef>> extents(axes->size());
    for (std::size_t index = 1; index < axes->size(); ++index)
      if (const auto bound = ctx.boundOf(view, index);
          bound || ctx.isReversed(view, index))
        extents[index] = emit::extentOf(ctx, view, (*axes)[index].dim,
                                        (*axes)[index].dir, bound);
    walkAxes(ctx, view, view, 0, extents,
             [&](CellRef item) { append(ctx, item, cells); });
  } else {
    append(ctx, view, cells);
  }

  const CellRef out   = arena.makeCell();
  const auto begin    = ctx.emitOp(OpcodeKind::StreamBegin, "#VIEW_CELLS_WALK");
  const auto iterator = arena.makeCell();
  ctx.emitInput(begin, cells);
  ctx.emitOutput(begin, iterator);
  CellRef halt = zigzag::noCell;
  emit::iteratorLoop(ctx, iterator, [&](CellRef item) {
    const auto next   = emit::mintLabel(ctx, "#VIEW_CELLS_NEXT");
    const auto choice = ctx.emitOp(OpcodeKind::Choice, "#VIEW_CELLS_CHOICE");
    ctx.emitInput(choice, next);
    emit::copyValue(ctx, item, out);
    halt = ctx.emitOp(OpcodeKind::Halt, "#VIEW_CELLS_YIELD");
    emit::placeLabel(ctx, next);
  });
  ctx.emitOp(OpcodeKind::Fail, "#VIEW_CELLS_DONE");
  emit::placeLabel(ctx, end);

  const auto entry = ctx.mintOpcode(OpcodeKind::Eq, "#VIEW_CELLS_ENTRY");
  ctx.emitInputConstant(entry, std::int64_t{0});
  ctx.emitInputConstant(entry, std::int64_t{0});
  ctx.emitOutput(entry, wanted);
  zigzag::expectWritten(arena.link(entry, ctx.core().dims().spin,
                                   DimVector::POS, ctx.entryOpcode()));
  return {.entry = entry, .halt = halt, .out = out};
}

Maybe lowerImportedCall(LowerContext &ctx, const std::string &name,
                        const std::span<const CellRef> operands) {
  const auto *imported = ctx.importedVerb(name);
  if (imported == nullptr) refuse("VPL verb " + name + " is not imported");
  // Only a predicate has several arities under one name, and a call of one
  // passes every argument, so the call's own count picks it.
  const auto *target = &imported->forArguments(operands.size());
  const auto &link   = target->link;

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
    if (!ctx.buildingModule())
      if (auto ready = abi::preparePlainCall(ctx.vm(), *target); !ready)
        refuseImport(name, ready.error().message);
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
    // Cleared before the call, which fills it.
    const bool streamResult =
        frame->resultPorts.front().kind == FramePortKind::Stream;
    const auto result =
        streamResult ? freshStream(ctx, "#IMPORT_RESULTS") : arena.makeCell();
    const auto call = ctx.emitOp(
        linked ? OpcodeKind::LinkedCall : OpcodeKind::InvokeFrame, label);
    ctx.emitInput(call, linked ? holder : link.descriptor);
    for (const CellRef actual : actuals) ctx.emitInput(call, actual);
    ctx.emitOutput(call, result);
    if (linked && !plainImage) ctx.addLinkSite(holder, target->id, target->key);
    return streamResult ? rankOfStream(ctx, result, operands) : result;
  }

  std::vector<CellRef> actuals;
  for (CellRef operand : operands) {
    // A lazy answer may keep an argument after the call, when the cell it was
    // computed into may hold another. An element of an array is a cell already.
    if (link.lazyAnswers && !ctx.isRank(operand)) {
      const auto keep = ctx.emitOp(OpcodeKind::Force, "#IMPORT_KEEP");
      ctx.emitInput(keep, operand);
      ctx.emitInputConstant(keep, zigzag::vortex::lazyKeep);
      operand = arena.makeCell();
      ctx.emitOutput(keep, operand);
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
  // The hidden context is empty. Its op comes before the call: the first
  // stream op of a run clears what an earlier run left, and would clear the
  // answer of a call with no argument.
  const auto context = freshStream(ctx, "#IMPORT_NO_CONTEXT");
  const auto call    = ctx.emitOp(
      linked ? OpcodeKind::LinkedCall : OpcodeKind::ApplyClosure, label);
  ctx.emitInput(call, callee);
  // An operand of several values may mean several calls, each with an answer
  // of its own, so all of them are asked for in full.
  const bool lazy = link.lazyAnswers &&
                    std::ranges::none_of(operands, [&](const CellRef operand) {
                      return ctx.isRank(operand);
                    });
  ctx.emitInputConstant(call,
                        static_cast<std::int64_t>(ClosureCallMode::Explicit) |
                            (lazy ? zigzag::vortex::callAnswerLazy : 0));
  ctx.emitInput(call, context);
  ctx.emitInputConstant(call, static_cast<std::int64_t>(actuals.size()));
  for (const CellRef actual : actuals) {
    ctx.emitInput(call, ctx.emitConstant(std::string{}));
    ctx.emitInput(call, actual);
  }
  const auto result = arena.makeCell();
  ctx.emitOutput(call, result);
  if (linked && !plainImage) ctx.addLinkSite(holder, target->id, target->key);
  if (!lazy) return rankOfStream(ctx, result, operands);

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
