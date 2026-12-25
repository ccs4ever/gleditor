// Steps that may meet a view of a cell. A plain cell is stepped as ever; a view
// is stepped by the frames std:shape is made of (shape_frames.hpp), which read
// its shape's rules as the run goes. Nothing is known here but the step: which
// cell, which shape and which rule answers are cells.
#include "common/xanadu/vql/compiler.hpp"

#include <array>
#include <string>

namespace xanadu::vql {
using zigzag::CellRef;
using zigzag::DimRef;
using zigzag::vortex::CellValue;
using zigzag::vortex::OpcodeKind;

namespace {

constexpr std::int64_t forward = 1;

/// The way of a step as the frames take it: 0 for both.
std::int64_t wayOf(const SignedDimensionStep &step) {
  return step.isBidir
             ? 0
             : static_cast<std::int64_t>(zigzag::toSign(step.direction));
}

} // namespace

CellRef VQLCompiler::emitLinkRead(const CellRef from, const DimRef dimension) {
  const CellRef result = core_.arena().makeCell();
  const auto read      = emitOp(OpcodeKind::Link, "#VIEW_READ");
  emitInput(read, from);
  emitInput(read, dimension);
  emitInputConstant(read, forward);
  emitOutput(read, result);
  return result;
}

CellRef VQLCompiler::emitIsAbsent(const CellRef value,
                                  const std::string_view label) {
  const CellRef result = core_.arena().makeCell();
  const auto op        = emitOp(OpcodeKind::IsAbsent, label);
  emitInput(op, value);
  emitOutput(op, result);
  return result;
}

void VQLCompiler::emitRequire(const CellRef condition,
                              const std::string &message) {
  const auto require = emitOp(OpcodeKind::Assert, "#VIEW_REQUIRE");
  emitInput(require, condition);
  emitInputConstant(require, message);
}

void VQLCompiler::emitJump(const CellRef target) {
  const auto jump = emitOp(OpcodeKind::BranchFalseCell, "#VIEW_JUMP");
  emitInputConstant(jump, false);
  emitInput(jump, target);
}

CellRef VQLCompiler::emitRawCopy(const CellRef value) {
  const CellRef copy = core_.arena().makeCell();
  const auto add     = emitOp(OpcodeKind::Add, "#VIEW_COPY_FLAG");
  emitInput(add, value);
  emitOutput(add, copy);
  return copy;
}

CellRef VQLCompiler::emitReferenceCopy(const CellRef reference) {
  const CellRef copy = core_.arena().makeCell();
  const auto cp      = emitOp(OpcodeKind::CopyCellRefs, "#VIEW_COPY_REF");
  emitInput(cp, reference);
  emitOutput(cp, copy);
  return copy;
}

bool VQLCompiler::viewsMayBeMet(const QueryExpression &query) const {
  // A core that names the dimension has had a view made in it. An import can
  // answer one made while the query runs; of the libraries only std:shape does.
  return findViewDimensions(core_).has_value() ||
         std::ranges::any_of(query.imports, [](const auto &imported) {
           return !imported.modulePath.starts_with("std:") ||
                  imported.modulePath == "std:shape";
         });
}

std::optional<DimRef> VQLCompiler::viewMarker() {
  if (!viewsMet_ && !buildingModule_) {
    viewGuardsSkipped_ = true;
    return std::nullopt;
  }
  if (!viewMarker_)
    viewMarker_ =
        core_.findOrMintDimension(zigzag::vortex::viewMarkerDimension);
  return viewMarker_;
}

CellRef VQLCompiler::callShapeFrame(CellRef (ShapeFrames::*const frame)(),
                                    const std::string_view label,
                                    const std::span<const CellRef> arguments,
                                    const std::span<const CellRef> results) {
  if (!shapeFrames_) shapeFrames_.emplace(core_, vm_, "VQL");
  const CellRef descriptor = ((*shapeFrames_).*frame)();
  // The frames are assembled as they are asked for, and are the program's.
  const auto &made = shapeFrames_->instructions();
  allOps_.insert(allOps_.end(),
                 made.begin() + static_cast<std::ptrdiff_t>(shapeFrameOps_),
                 made.end());
  shapeFrameOps_  = made.size();
  const auto call = emitOp(OpcodeKind::InvokeFrame, label);
  emitInput(call, descriptor);
  for (const CellRef argument : arguments) emitInput(call, argument);
  for (const CellRef result : results) emitOutput(call, result);
  return call;
}

void VQLCompiler::emitWhenView(const CellRef item, const DimRef marker,
                               const EmitBody whenView,
                               const EmitBody whenPlain) {
  // A plain cell has no link there, which is the absent answer and is false; a
  // view's is a reference to the cell it is over, which is true whatever that
  // cell holds.
  const CellRef found = emitLinkRead(item, marker);
  const CellRef plain = mintOpcode(OpcodeKind::Nop, "#VIEW_IS_PLAIN");
  const CellRef end   = mintOpcode(OpcodeKind::Nop, "#VIEW_STEP_END");
  const auto dispatch = emitOp(OpcodeKind::BranchFalseCell, "#VIEW_DISPATCH");
  emitInput(dispatch, found);
  emitInput(dispatch, plain);
  whenView();
  emitJump(end);
  appendOpcode(plain);
  whenPlain();
  appendOpcode(end);
}

void VQLCompiler::emitViewWalk(const CellRef view,
                               const SignedDimensionStep &step,
                               const CellRef into) {
  callShapeFrame(&ShapeFrames::stepNamed, "#VIEW_STEP",
                 std::array{view, emitConstant(CellValue(step.dimName)),
                            emitConstant(CellValue(wayOf(step)))},
                 std::array{into});
}

std::vector<CellRef> VQLCompiler::emitGuardedWalk(const PathStep &step,
                                                  const CellRef item,
                                                  const bool hasContext,
                                                  const DimRef marker) {
  const auto &dimension = std::get<SignedDimensionStep>(step.selector);
  const auto refusal    = viewStepRefusal(step);
  const CellRef out     = emitStreamClear();
  emitWhenView(
      item, marker,
      [&] {
        if (refusal)
          emitRequire(emitConstant(CellValue(false)), *refusal);
        else
          emitViewWalk(item, dimension, out);
      },
      [&] {
        if (dimension.placement != Placement::Default) {
          emitAppendStream(out, compileSelector(step, item, hasContext));
          return;
        }
        const DimRef along = resolveDimension(dimension.dimName);
        if (!dimension.isBidir) {
          emitRankInto(out, item, along, dimension.direction);
          return;
        }
        emitRankInto(out, item, along, zigzag::DimVector::POS);
        emitRankInto(out, item, along, zigzag::DimVector::NEG);
      });
  return {out};
}

std::vector<CellRef>
VQLCompiler::emitViewStep(const PathStep &step,
                          const std::span<const CellRef> stream,
                          const bool hasContext, const DimRef marker) {
  const auto *dimension = std::get_if<SignedDimensionStep>(&step.selector);
  // Named while compiling, as the plain step names it.
  if (dimension) (void)resolveDimension(dimension->dimName);
  // What a view cannot take is named when one arrives, not when the step is
  // compiled: whether a cell is a view is a fact of the run.
  const auto refusal = viewStepRefusal(step);
  return emitMap(stream, [&](const CellRef current) {
    const CellRef out = emitStreamClear();
    emitWhenView(
        current, marker,
        [&] {
          if (refusal) {
            emitRequire(emitConstant(CellValue(false)), *refusal);
          } else if (!dimension) {
            // value() and count() leave the view: they answer about the cell.
            const CellRef source = core_.arena().makeCell();
            callShapeFrame(&ShapeFrames::source, "#VIEW_SOURCE",
                           std::array{current}, std::array{source});
            emitAppendStream(out, compileSelector(step, source, hasContext));
          } else if (dimension->creates.empty()) {
            emitViewWalk(current, *dimension, out);
          } else {
            const CellRef cell  = core_.arena().makeCell();
            const CellRef along = core_.arena().makeCell();
            callShapeFrame(
                &ShapeFrames::targetNamed, "#VIEW_WRITE",
                std::array{current, emitConstant(CellValue(dimension->dimName)),
                           emitConstant(CellValue(static_cast<std::int64_t>(
                               zigzag::toSign(dimension->direction))))},
                std::array{cell, along});
            // A hidden step reaches nothing and creates nothing.
            const CellRef hidden =
                mintOpcode(OpcodeKind::Nop, "#VIEW_HIDDEN_END");
            const CellRef shown = emitCellPresence(cell);
            const auto skip =
                emitOp(OpcodeKind::BranchFalseCell, "#VIEW_HIDDEN");
            emitInput(skip, shown);
            emitInput(skip, hidden);
            for (const CellRef created : compileDimensionCreation(
                     cell, *dimension, DimOperand::fromSlot(along))) {
              const CellRef seen = core_.arena().makeCell();
              callShapeFrame(&ShapeFrames::like, "#VIEW_LIKE",
                             std::array{current, created}, std::array{seen});
              emitAppendStream(out, std::array{seen});
            }
            appendOpcode(hidden);
          }
        },
        [&] {
          emitAppendStream(out, compileSelector(step, current, hasContext));
        });
    return std::vector<CellRef>{out};
  });
}

} // namespace xanadu::vql
