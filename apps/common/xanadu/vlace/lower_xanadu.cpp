/**
 * @file lower_xanadu.cpp
 * @brief Card L7: the pure `std:xanadu` arena verbs.
 */
#include <algorithm>
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "common/xanadu/vlace/kernel.hpp"
#include "common/xanadu/vlace/lower_cards.hpp"
#include "common/xanadu/vlace/parser.hpp"
#include "common/xanadu/vortex/path_cells.hpp"
#include "common/xanadu/vortex/shape_frames.hpp"
#include "common/xanadu/vortex/view_cells.hpp"

namespace xanadu::vlace::lower {

namespace {

constexpr std::string_view xanaduBuiltinNames[] = {
    "makeText",        "makeDim",       "dimensionNamed", "setLink",
    "cellText",        "linked",        "childrenAll",    "words",
    "__vlace_char_at", dimensionBuiltin};

class BlockSwap {
public:
  explicit BlockSwap(LowerContext &ctx)
      : ctx_(ctx), saved_(ctx.swapBlock(Block{})) {}
  BlockSwap(const BlockSwap &)            = delete;
  BlockSwap &operator=(const BlockSwap &) = delete;
  ~BlockSwap() { ctx_.swapBlock(std::move(saved_)); }
  Block take() { return ctx_.swapBlock(Block{}); }

private:
  LowerContext &ctx_;
  Block saved_;
};

template <typename T = Operand>
Lowered<T> internalError(std::string message, SourceLocation loc = {}) {
  return fail(CompileError::UnexpectedToken, "vlace: " + std::move(message),
              loc);
}

inline Lowered<Operand> makeTerm(LowerContext &ctx, std::string_view tag,
                                 std::initializer_list<Operand> fields,
                                 SourceLocation loc = {}) {
  std::vector<Operand> v(fields);
  return makeTerm(ctx, tag, std::span<const Operand>{v}, loc);
}

zigzag::CellRef emit(LowerContext &ctx, zigzag::vortex::OpcodeKind kind,
                     std::string_view label,
                     std::initializer_list<zigzag::CellRef> inputs,
                     std::initializer_list<zigzag::CellRef> outputs = {}) {
  const auto op = ctx.emitOp(kind, label);
  for (const auto cell : inputs) ctx.emitInput(op, cell);
  for (const auto cell : outputs) ctx.emitOutput(op, cell);
  return op;
}

/// Fails the run, naming the verb, unless the (already forced) name operand is
/// non-empty text. The VM refuses an empty name too, but with its own message
/// (about DimByName) and no VLace code.
void requireDimensionName(LowerContext &c, const Operand &name,
                          std::string_view verb, SourceLocation loc) {
  const auto empty = c.newRegister();
  emit(c, zigzag::vortex::OpcodeKind::Eq, "#dim_name_empty",
       {name.cell,
        c.emitConstant(zigzag::vortex::CellValue{std::string{}}).cell},
       {empty.cell});
  const auto ok = c.mintLabel("#dim_name_ok");
  c.branchIfFalse(empty, ok);
  c.emitRuntimeFailure(CompileError::InvalidArgument, loc,
                       std::string(verb) +
                           ": dimension name must not be empty");
  c.placeLabel(ok);
}

Operand emitLinkRead(LowerContext &ctx, zigzag::CellRef subject,
                     zigzag::DimRef dim) {
  const auto out = ctx.newRegister();
  emit(ctx, zigzag::vortex::OpcodeKind::Link, "#vlace_link_read",
       {subject, dim,
        ctx.emitConstant(zigzag::vortex::CellValue{std::int64_t{1}}).cell},
       {out.cell});
  return out;
}

/// A reference cell naming @p cell: what a `Cell` or `Dim` term holds, so the
/// cell reaches the VM as a reference and never as its number.
Operand emitMakeReference(LowerContext &ctx, zigzag::CellRef cell) {
  const auto out = ctx.newRegister();
  emit(ctx, zigzag::vortex::OpcodeKind::MakeReference, "#vlace_make_reference",
       {cell}, {out.cell});
  return out;
}

/// The frames that step through a view, made as this program first needs them.
struct ViewState {
  std::optional<zigzag::vortex::ShapeFrames> frames;
  std::size_t noted{0};
};

void callShapeFrame(
    LowerContext &ctx,
    zigzag::CellRef (zigzag::vortex::ShapeFrames::*const frame)(),
    const std::string_view label,
    const std::initializer_list<zigzag::CellRef> arguments,
    const std::initializer_list<zigzag::CellRef> results) {
  auto &state = ctx.state().cardState<ViewState>(Card::Xanadu);
  if (!state.frames) state.frames.emplace(ctx.core(), ctx.vm(), "vlace");
  const auto descriptor = ((*state.frames).*frame)();
  const auto &made      = state.frames->instructions();
  for (; state.noted < made.size(); ++state.noted)
    ctx.state().noteOp(made[state.noted]);
  const auto call = ctx.emitOp(zigzag::vortex::OpcodeKind::InvokeFrame, label);
  ctx.emitInput(call, descriptor);
  for (const auto cell : arguments) ctx.emitInput(call, cell);
  for (const auto cell : results) ctx.emitOutput(call, cell);
}

Lowered<Operand> unwrapCell(LowerContext &ctx, Operand wrapped,
                            SourceLocation loc) {
  auto forced = forceOperand(ctx, wrapped, loc);
  if (!forced) return forced;
  auto out          = ctx.newRegister();
  const auto unwrap = [&]() -> Lowered<Operand> {
    const auto header = emitLinkRead(ctx, forced->cell, ctx.core().dims().grab);
    const auto slot   = emitLinkRead(ctx, header.cell, ctx.core().dims().step);
    auto slotForced   = forceOperand(ctx, slot, loc);
    if (!slotForced) return slotForced;
    emit(ctx, zigzag::vortex::OpcodeKind::CellOfReference, "#vlace_unwrap_cell",
         {slotForced->cell}, {out.cell});
    return Operand(out.cell, Evaluation::Whnf);
  };
  if (!viewsMayBeMet(ctx)) return unwrap();
  // A view is a cell already, whichever language made it.
  const auto term   = ctx.mintLabel("#vlace_cell_of_term");
  const auto done   = ctx.mintLabel("#vlace_cell_done");
  const auto marker = emitLinkRead(
      ctx, forced->cell,
      ctx.core().findOrMintDimension(zigzag::vortex::viewMarkerDimension));
  const auto viewed = ctx.newRegister();
  emit(ctx, zigzag::vortex::OpcodeKind::SameCell, "#vlace_cell_view",
       {marker.cell, marker.cell}, {viewed.cell});
  ctx.branchIfFalse(viewed, term);
  emitCopyReference(ctx, *forced, out);
  ctx.jumpTo(done);
  ctx.placeLabel(term);
  const auto unwrapped = unwrap();
  if (!unwrapped) return unwrapped;
  ctx.placeLabel(done);
  return Operand(out.cell, Evaluation::Whnf);
}

/// The Dim of the dimension @p dimension. The term's d.vortex.dim edge is a
/// reference to the dimension's own cell, which is what another language gets
/// for the term (toTermFrameDescriptor).
Lowered<Operand> makeDimTerm(LowerContext &ctx, const zigzag::CellRef dimension,
                             const SourceLocation loc) {
  auto term = makeTerm(ctx, "Dim", {emitMakeReference(ctx, dimension)}, loc);
  if (!term) return term;
  emit(ctx, zigzag::vortex::OpcodeKind::Link, "#vlace_dim_edge",
       {term->cell,
        ctx.core().findOrMintDimension(zigzag::vortex::dimensionEdgeDimension),
        ctx.emitConstant(zigzag::vortex::CellValue{std::int64_t{1}}).cell,
        emitMakeReference(ctx, dimension).cell});
  return term;
}

/// A dimension and the way along it, 1 or -1.
struct Signed {
  Operand dimension;
  Operand way;
};

/// What a Dim names: a term of makeDim's, a path of one step (`-d.x`), or the
/// dimension another language gave, whose text is its name. Fails the run,
/// naming @p verb, for a path that is no single step one way.
Lowered<Signed> unwrapDimension(LowerContext &ctx, const Operand wrapped,
                                const std::string_view verb,
                                const SourceLocation loc) {
  using zigzag::vortex::OpcodeKind;
  auto &core        = ctx.core();
  const auto forced = forceOperand(ctx, wrapped, loc);
  if (!forced) return std::unexpected(forced.error());
  const Signed out{.dimension = ctx.newRegister(), .way = ctx.newRegister()};
  const auto one =
      ctx.emitConstant(zigzag::vortex::CellValue{std::int64_t{1}}).cell;
  const auto zero =
      ctx.emitConstant(zigzag::vortex::CellValue{std::int64_t{0}}).cell;
  const auto along = [&](const zigzag::CellRef from,
                         const std::string_view dimension) {
    return emitLinkRead(ctx, from, core.findOrMintDimension(dimension));
  };
  const auto there = [&](const Operand cell) {
    const auto test = ctx.newRegister();
    emit(ctx, OpcodeKind::SameCell, "#vlace_dim_there", {cell.cell, cell.cell},
         {test.cell});
    return test;
  };
  const auto notPath = ctx.mintLabel("#vlace_dim_not_path");
  const auto named   = ctx.mintLabel("#vlace_dim_named");
  const auto refused = ctx.mintLabel("#vlace_dim_refused");
  const auto text    = ctx.mintLabel("#vlace_dim_text");
  const auto done    = ctx.mintLabel("#vlace_dim_done");

  ctx.branchIfFalse(
      there(along(forced->cell, zigzag::vortex::pathMarkerDimension)), notPath);
  const auto step   = along(forced->cell, zigzag::vortex::pathStepDimension);
  const auto either = [&](const Operand left, const Operand right) {
    const auto test = ctx.newRegister();
    emit(ctx, OpcodeKind::Or, "#vlace_dim_more", {left.cell, right.cell},
         {test.cell});
    return test;
  };
  const auto more = either(
      either(there(along(step.cell, zigzag::vortex::pathStepDimension)),
             there(along(step.cell, zigzag::vortex::pathClampDimension))),
      along(step.cell, zigzag::vortex::viewBidirDimension));
  ctx.branchIfFalse(more, named);
  ctx.jumpTo(refused);
  ctx.placeLabel(named);
  emit(ctx, OpcodeKind::Add, "#vlace_dim_way",
       {along(step.cell, zigzag::vortex::viewDirDimension).cell, zero},
       {out.way.cell});
  emit(ctx, OpcodeKind::CellOfReference, "#vlace_dim_of_step",
       {along(step.cell, zigzag::vortex::dimensionEdgeDimension).cell},
       {out.dimension.cell});
  ctx.jumpTo(done);
  ctx.placeLabel(refused);
  ctx.emitRuntimeFailure(CompileError::InvalidArgument, loc,
                         std::string{verb} +
                             ": a link goes one step one way along a "
                             "dimension, as d.x or -d.x does");

  ctx.placeLabel(notPath);
  emit(ctx, OpcodeKind::Add, "#vlace_dim_way", {one, zero}, {out.way.cell});
  const auto edge = along(forced->cell, zigzag::vortex::dimensionEdgeDimension);
  ctx.branchIfFalse(there(edge), text);
  emit(ctx, OpcodeKind::CellOfReference, "#vlace_dim_of_term", {edge.cell},
       {out.dimension.cell});
  ctx.jumpTo(done);
  ctx.placeLabel(text);
  requireDimensionName(ctx, *forced, verb, loc);
  emit(ctx, OpcodeKind::DimByName, "#vlace_dim_of_text",
       {forced->cell, ctx.emitConstant(zigzag::vortex::CellValue{true}).cell},
       {out.dimension.cell});
  ctx.placeLabel(done);
  return out;
}

Lowered<zigzag::CellRef> buildFrameLevel(LowerContext &ctx, std::size_t arity,
                                         std::size_t currentArgIndex,
                                         const NativeBody &body,
                                         SourceLocation loc) {
  const auto reserved = ctx.vm().reserveFrameDescriptor();
  if (!reserved)
    return internalError<zigzag::CellRef>(
        "frame descriptor: " + reserved.error().message, loc);

  BlockSwap swap(ctx);
  std::vector<zigzag::vortex::FramePort> ports;
  std::vector<zigzag::vortex::ClosureFrameInput> inputs;

  std::vector<Operand> innerArgs;
  innerArgs.reserve(currentArgIndex + 1);
  if (currentArgIndex > 0) {
    const auto portCap = ctx.newRegister();
    const auto iterCap = ctx.newRegister();
    emit(ctx, zigzag::vortex::OpcodeKind::StreamBegin, "#vlace_unpack_caps",
         {portCap.cell}, {iterCap.cell});
    for (std::size_t i = 0; i < currentArgIndex; ++i) {
      const auto capReg = ctx.newRegister();
      const auto pres   = ctx.newRegister();
      emit(ctx, zigzag::vortex::OpcodeKind::IteratorNext, "#vlace_unpack_cap",
           {iterCap.cell}, {capReg.cell, pres.cell});
      innerArgs.push_back(capReg);
    }
    ports.emplace_back(portCap.cell, zigzag::vortex::FramePortKind::Stream);
    inputs.push_back(
        {.source = zigzag::vortex::ClosureInputSource::Capture, .index = 0});
  }

  const auto portArg = ctx.newRegister();
  const auto iterArg = ctx.newRegister();
  emit(ctx, zigzag::vortex::OpcodeKind::StreamBegin, "#vlace_unpack_arg",
       {portArg.cell}, {iterArg.cell});
  const auto argReg  = ctx.newRegister();
  const auto presArg = ctx.newRegister();
  emit(ctx, zigzag::vortex::OpcodeKind::IteratorNext, "#vlace_unpack_arg_item",
       {iterArg.cell}, {argReg.cell, presArg.cell});
  innerArgs.push_back(argReg);
  ports.emplace_back(portArg.cell, zigzag::vortex::FramePortKind::Stream);
  inputs.push_back(
      {.source = zigzag::vortex::ClosureInputSource::Applied, .index = 0U});

  const auto returned = ctx.newRegister();
  if (currentArgIndex + 1 == arity) {
    auto result = body(ctx, innerArgs);
    if (!result) return std::unexpected(result.error());
    emitCopyReference(ctx, *result, returned);
  } else {
    auto nextDesc = buildFrameLevel(ctx, arity, currentArgIndex + 1, body, loc);
    if (!nextDesc) return std::unexpected(nextDesc.error());

    const auto capStream = ctx.newRegister();
    const auto append    = ctx.emitOp(zigzag::vortex::OpcodeKind::StreamAppend,
                                      "#vlace_cap_stream");
    for (const auto &arg : innerArgs) ctx.emitInput(append, arg.cell);
    ctx.emitOutput(append, capStream.cell);

    const auto closureHandle = ctx.newRegister();
    const auto create =
        ctx.emitOp(zigzag::vortex::OpcodeKind::CreateClosure, "#vlace_closure");
    ctx.emitInput(create, *nextDesc);
    ctx.emitInput(create, capStream.cell);
    ctx.emitOutput(create, closureHandle.cell);

    emitCopyReference(ctx, closureHandle, returned);
  }

  emit(ctx, zigzag::vortex::OpcodeKind::ReturnFrame, "#vlace_return",
       {*reserved});
  const Block bodyBlock = swap.take();
  if (!bodyBlock.entry)
    return internalError<zigzag::CellRef>("frame emitted nothing", loc);

  std::vector<zigzag::CellRef> distinctLocals;
  distinctLocals.reserve(bodyBlock.locals.size());
  for (const auto c : bodyBlock.locals) {
    if (std::ranges::find(distinctLocals, c) == distinctLocals.end())
      distinctLocals.push_back(c);
  }

  const auto done = ctx.vm().finalizeFrameDescriptor(
      *reserved, zigzag::vortex::FrameDescriptorSpec{
                     .entry         = bodyBlock.entry,
                     .locals        = std::move(distinctLocals),
                     .argumentPorts = std::move(ports),
                     .resultPorts   = {zigzag::vortex::FramePort{
                         returned.cell, zigzag::vortex::FramePortKind::Cell}}});
  if (!done)
    return internalError<zigzag::CellRef>(
        "finalizeFrame: " + done.error().message, loc);

  const auto closure =
      ctx.vm().makeClosureDescriptor(zigzag::vortex::ClosureDescriptorSpec{
          .frameDescriptor    = *reserved,
          .captureStreamCount = currentArgIndex > 0 ? 1U : 0U,
          .maxFormalCount     = 1U,
          .frameInputs        = std::move(inputs)});
  if (!closure)
    return internalError<zigzag::CellRef>(
        "makeClosure: " + closure.error().message, loc);
  return *closure;
}

} // namespace

Lowered<Operand> buildNativeClosure(LowerContext &ctx, std::size_t arity,
                                    const NativeBody &body,
                                    SourceLocation loc) {
  auto desc = buildFrameLevel(ctx, arity, 0, body, loc);
  if (!desc) return std::unexpected(desc.error());

  const auto handle = ctx.newRegister();
  const auto create = ctx.emitOp(zigzag::vortex::OpcodeKind::CreateClosure,
                                 "#vlace_native_closure");
  ctx.emitInput(create, *desc);
  ctx.emitOutput(create, handle.cell);
  return Operand(handle.cell, Evaluation::Whnf);
}

std::optional<Lowered<Operand>> lowerXanaduBuiltin(LowerContext &ctx,
                                                   std::string_view name,
                                                   SourceLocation loc) {
  if (!isOneOf(name, xanaduBuiltinNames)) return std::nullopt;

  if (name == "makeText") {
    return buildNativeClosure(
        ctx, 1,
        [loc](LowerContext &c,
              std::span<const Operand> args) -> Lowered<Operand> {
          auto sForced = forceOperand(c, args[0], loc);
          if (!sForced) return sForced;
          auto op = c.emitOp(zigzag::vortex::OpcodeKind::MakeTerm, "#makeText");
          c.emitInput(op, sForced->cell);
          auto cellRefReg = c.newRegister();
          c.emitOutput(op, cellRefReg.cell);
          return makeTerm(c, "Cell", {emitMakeReference(c, cellRefReg.cell)},
                          loc);
        },
        loc);
  }

  if (name == "makeDim" || name == dimensionBuiltin) {
    return buildNativeClosure(
        ctx, 1,
        [loc](LowerContext &c,
              std::span<const Operand> args) -> Lowered<Operand> {
          auto nameForced = forceOperand(c, args[0], loc);
          if (!nameForced) return nameForced;
          requireDimensionName(c, *nameForced, "makeDim", loc);
          auto op = c.emitOp(zigzag::vortex::OpcodeKind::DimByName, "#makeDim");
          c.emitInput(op, nameForced->cell);
          c.emitInput(op, c.emitConstant(zigzag::vortex::CellValue{true}).cell);
          auto dimRefReg = c.newRegister();
          c.emitOutput(op, dimRefReg.cell);
          return makeDimTerm(c, dimRefReg.cell, loc);
        },
        loc);
  }

  if (name == "dimensionNamed") {
    return buildNativeClosure(
        ctx, 1,
        [loc](LowerContext &c,
              std::span<const Operand> args) -> Lowered<Operand> {
          auto nameForced = forceOperand(c, args[0], loc);
          if (!nameForced) return nameForced;
          requireDimensionName(c, *nameForced, "dimensionNamed", loc);
          auto op = c.emitOp(zigzag::vortex::OpcodeKind::DimByName,
                             "#dimensionNamed");
          c.emitInput(op, nameForced->cell);
          c.emitInput(op,
                      c.emitConstant(zigzag::vortex::CellValue{false}).cell);
          auto dimRefReg = c.newRegister();
          c.emitOutput(op, dimRefReg.cell);

          // The VM answers an absent dimension with the empty reference, whose
          // truth value is false, so the register itself is the test.
          const auto elseArm = c.mintLabel("#dim_none");
          const auto done    = c.mintLabel("#dim_done");
          c.branchIfFalse(dimRefReg, elseArm);

          auto dimTerm = makeDimTerm(c, dimRefReg.cell, loc);
          if (!dimTerm) return dimTerm;
          auto someTerm = makeTerm(c, "Some", {*dimTerm}, loc);
          if (!someTerm) return someTerm;
          const auto result = c.newRegister();
          emitCopyReference(c, *someTerm, result);
          c.jumpTo(done);

          c.placeLabel(elseArm);
          auto noneTerm = makeTerm(c, "None", {}, loc);
          if (!noneTerm) return noneTerm;
          emitCopyReference(c, *noneTerm, result);

          c.placeLabel(done);
          return Operand(result.cell, Evaluation::Whnf);
        },
        loc);
  }

  if (name == "cellText") {
    return buildNativeClosure(
        ctx, 1,
        [loc](LowerContext &c,
              std::span<const Operand> args) -> Lowered<Operand> {
          auto inner = unwrapCell(c, args[0], loc);
          if (!inner) return inner;
          // A view holds the text its cell had when it was made.
          auto read = *inner;
          if (viewsMayBeMet(c)) {
            read = c.newRegister();
            callShapeFrame(c, &zigzag::vortex::ShapeFrames::source,
                           "#cellText_source", {inner->cell}, {read.cell});
          }
          auto op =
              c.emitOp(zigzag::vortex::OpcodeKind::ScalarToText, "#cellText");
          c.emitInput(op, read.cell);
          auto out = c.newRegister();
          c.emitOutput(op, out.cell);
          return Operand(out.cell, Evaluation::Whnf);
        },
        loc);
  }

  if (name == "setLink") {
    return buildNativeClosure(
        ctx, 3,
        [loc](LowerContext &c,
              std::span<const Operand> args) -> Lowered<Operand> {
          auto fromInner = unwrapCell(c, args[0], loc);
          if (!fromInner) return fromInner;
          auto dimInner = unwrapDimension(c, args[1], "setLink", loc);
          if (!dimInner) return std::unexpected(dimInner.error());
          auto toInner = unwrapCell(c, args[2], loc);
          if (!toInner) return toInner;

          // Through a view, the link is one of the cell it is over, along the
          // dimension its shape goes to.
          auto from  = *fromInner;
          auto along = dimInner->dimension;
          auto to    = *toInner;
          if (viewsMayBeMet(c)) {
            from  = c.newRegister();
            along = c.newRegister();
            to    = c.newRegister();
            // A cell reached through a view is one, and what is linked is the
            // cell it shows.
            callShapeFrame(c, &zigzag::vortex::ShapeFrames::source,
                           "#setLink_to", {toInner->cell}, {to.cell});
            callShapeFrame(
                c, &zigzag::vortex::ShapeFrames::place, "#setLink_place",
                {fromInner->cell, dimInner->dimension.cell, dimInner->way.cell},
                {from.cell, along.cell});
          }
          auto op = c.emitOp(zigzag::vortex::OpcodeKind::Link, "#setLink");
          c.emitInput(op, from.cell);
          c.emitInput(op, along.cell);
          c.emitInput(op, dimInner->way.cell);
          c.emitInput(op, to.cell);
          auto linkOut = c.newRegister();
          c.emitOutput(op, linkOut.cell);

          return makeTerm(c, "Unit", {}, loc);
        },
        loc);
  }

  if (name == "linked") {
    return buildNativeClosure(
        ctx, 2,
        [loc](LowerContext &c,
              std::span<const Operand> args) -> Lowered<Operand> {
          auto fromInner = unwrapCell(c, args[0], loc);
          if (!fromInner) return fromInner;
          auto dimInner = unwrapDimension(c, args[1], "linked", loc);
          if (!dimInner) return std::unexpected(dimInner.error());

          auto neighbor = c.newRegister();
          if (viewsMayBeMet(c)) {
            callShapeFrame(
                c, &zigzag::vortex::ShapeFrames::next, "#linked",
                {fromInner->cell, dimInner->dimension.cell, dimInner->way.cell},
                {neighbor.cell});
          } else {
            auto op = c.emitOp(zigzag::vortex::OpcodeKind::Link, "#linked");
            c.emitInput(op, fromInner->cell);
            c.emitInput(op, dimInner->dimension.cell);
            c.emitInput(op, dimInner->way.cell);
            c.emitOutput(op, neighbor.cell);
          }

          // A rank with no neighbour answers the empty reference. Its truth
          // value is false, but so is a neighbour that holds false, 0 or empty
          // text, which is Some: absence is asked of the register's kind.
          const auto elseArm = c.mintLabel("#linked_none");
          const auto done    = c.mintLabel("#linked_done");
          c.branchIfAbsent(neighbor, elseArm);

          auto cellTerm =
              makeTerm(c, "Cell", {emitMakeReference(c, neighbor.cell)}, loc);
          if (!cellTerm) return cellTerm;
          auto someTerm = makeTerm(c, "Some", {*cellTerm}, loc);
          if (!someTerm) return someTerm;
          const auto result = c.newRegister();
          emitCopyReference(c, *someTerm, result);
          c.jumpTo(done);

          c.placeLabel(elseArm);
          auto noneTerm = makeTerm(c, "None", {}, loc);
          if (!noneTerm) return noneTerm;
          emitCopyReference(c, *noneTerm, result);

          c.placeLabel(done);
          return Operand(result.cell, Evaluation::Whnf);
        },
        loc);
  }

  if (name == "__vlace_char_at") {
    return buildNativeClosure(
        ctx, 2,
        [loc](LowerContext &c,
              std::span<const Operand> args) -> Lowered<Operand> {
          auto sForced = forceOperand(c, args[0], loc);
          if (!sForced) return sForced;
          auto offForced = forceOperand(c, args[1], loc);
          if (!offForced) return offForced;

          auto op =
              c.emitOp(zigzag::vortex::OpcodeKind::Value, "#vlace_char_at");
          c.emitInput(op, sForced->cell);
          c.emitInput(op, offForced->cell);
          c.emitInput(
              op,
              c.emitConstant(zigzag::vortex::CellValue{std::int64_t{1}}).cell);
          auto out = c.newRegister();
          c.emitOutput(op, out.cell);
          return Operand(out.cell, Evaluation::Whnf);
        },
        loc);
  }

  if (name == "childrenAll") {
    static constexpr const char *kChildrenAllSrc = R"VLACE(
fn parent =>
  case dimensionNamed "d.contains" of
    None => [] ;
    Some dContains =>
      (case dimensionNamed "d.seq" of
         None => (case linked parent dContains of
                    None => [] ;
                    Some first => [first]) ;
         Some dSeq =>
           letrec walk = fn cur =>
             case cur of
               None => [] ;
               Some c => c : walk (linked c dSeq)
           in walk (linked parent dContains))
)VLACE";
    Parser p(kChildrenAllSrc);
    auto expr = p.parseExpressionOnly();
    if (!expr)
      return fail(CompileError::UnexpectedToken, "childrenAll parse", loc);
    return lowerExpr(ctx, **expr);
  }

  if (name == "words") {
    static constexpr const char *kWordsSrc = R"VLACE(
fn s =>
  let isWs = fn ch => ch == " " || ch == "\t" || ch == "\n" || ch == "\r" in
  letrec loop = fn off => fn cur =>
    let ch = __vlace_char_at s off in
    if ch == "" then
      (if cur == "" then [] else [cur])
    else if isWs ch then
      (if cur == "" then loop (off + 1) ""
       else cur : loop (off + 1) "")
    else
      loop (off + 1) (cur ++ ch)
  in loop 0 ""
)VLACE";
    Parser p(kWordsSrc);
    auto expr = p.parseExpressionOnly();
    if (!expr) return fail(CompileError::UnexpectedToken, "words parse", loc);
    return lowerExpr(ctx, **expr);
  }

  return std::nullopt;
}

} // namespace xanadu::vlace::lower
