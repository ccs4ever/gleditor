#include "common/xanadu/vql/compiler.hpp"

#include <algorithm>

namespace xanadu::vql {
using zigzag::CellRef;
using zigzag::DimRef;
using zigzag::DimVector;
using zigzag::vortex::OpcodeKind;

void VQLCompiler::appendOpcode(CellRef opcode) {
  chargeContractEmission();
  if (currentOp_)
    zigzag::expectWritten(
        core_.arena().link(*currentOp_, core_.dims().spin, false, opcode));
  else
    entryOp_ = opcode;
  currentOp_ = opcode;
  allOps_.push_back(opcode);
}

void VQLCompiler::abandonTail() { currentOp_ = core_.arena().makeCell(); }

CellRef VQLCompiler::emitStreamClear() {
  const auto result = core_.arena().makeCell();
  const auto clear  = emitOp(OpcodeKind::StreamClear, "#STREAM_CLEAR");
  emitOutput(clear, result);
  dynamicStreams_.insert(result);
  return result;
}

void VQLCompiler::emitIteratorLoop(
    CellRef iterator, gleditor::cpp26::function_ref<void(CellRef)> body) {
  const auto next = emitOp(OpcodeKind::IteratorNext, "#ITERATOR_NEXT");
  emitInput(next, iterator);
  const auto item    = core_.arena().makeCell();
  const auto present = core_.arena().makeCell();
  emitOutput(next, item);
  emitOutput(next, present);
  const auto end = mintOpcode(OpcodeKind::Nop, "#ITERATOR_END");
  const auto branch =
      emitOp(OpcodeKind::BranchFalseCell, "#ITERATOR_EXHAUSTED");
  emitInput(branch, present);
  emitInput(branch, end);
  {
    const LoopScope inLoop{*this};
    body(item);
  }
  const auto repeat = emitOp(OpcodeKind::BranchFalseCell, "#ITERATOR_REPEAT");
  emitInputConstant(repeat, false);
  emitInput(repeat, next);
  appendOpcode(end);
}

CellRef VQLCompiler::emitReverse(std::span<const CellRef> inputs) {
  const auto result = emitStreamClear();
  const auto begin  = emitOp(OpcodeKind::StreamReverseBegin, "#REVERSE_BEGIN");
  for (const auto input : inputs) emitInput(begin, input);
  const auto iterator = core_.arena().makeCell();
  emitOutput(begin, iterator);
  emitIteratorLoop(iterator, [&](CellRef item) {
    const auto append = emitOp(OpcodeKind::StreamAppend, "#REVERSE_YIELD");
    emitInput(append, item);
    emitOutput(append, result);
  });
  return result;
}

CellRef VQLCompiler::emitDereference(CellRef candidate) {
  const auto master =
      emitExtreme(candidate, core_.dims().clone, DimVector::NEG);
  const auto terminal = emitOp(OpcodeKind::Link, "#MASTER_TERMINAL");
  emitInput(terminal, master);
  emitInput(terminal, core_.dims().clone);
  emitInputConstant(terminal, std::int64_t{-1});
  const auto neighbor = core_.arena().makeCell();
  emitOutput(terminal, neighbor);
  const auto repeated = emitCellPresence(neighbor);
  const auto end      = mintOpcode(OpcodeKind::Nop, "#MASTER_END");
  const auto branch   = emitOp(OpcodeKind::BranchFalseCell, "#MASTER_CYCLE");
  emitInput(branch, repeated);
  emitInput(branch, end);
  const auto restore = emitOp(OpcodeKind::CopyCellRefs, "#MASTER_ORIGINAL");
  emitInput(restore, candidate);
  emitOutput(restore, master);
  appendOpcode(end);
  return master;
}

void VQLCompiler::bindDimension(const CellRef op, const DimOperand &dimension) {
  if (dimension.fixed)
    emitInput(op, *dimension.fixed);
  else
    emitInput(op, dimension.slot);
}

CellRef VQLCompiler::emitExtreme(CellRef anchor, DimRef dimension,
                                 DimVector direction) {
  return emitExtreme(anchor, DimOperand::constant(dimension), direction);
}

CellRef VQLCompiler::emitExtreme(CellRef anchor, const DimOperand &dimension,
                                 DimVector direction) {
  const auto extreme = core_.arena().makeCell();
  const auto initial = emitOp(OpcodeKind::CopyCellRefs, "#EXTREME_START");
  emitInput(initial, anchor);
  emitOutput(initial, extreme);
  const auto begin = emitOp(OpcodeKind::RankBegin, "#EXTREME_BEGIN");
  emitInput(begin, anchor);
  bindDimension(begin, dimension);
  emitInputConstant(begin, static_cast<std::int64_t>(toSign(direction)));
  const auto iterator = core_.arena().makeCell();
  emitOutput(begin, iterator);
  emitIteratorLoop(iterator, [&](CellRef item) {
    const auto copy = emitOp(OpcodeKind::CopyCellRefs, "#EXTREME_NEXT");
    emitInput(copy, item);
    emitOutput(copy, extreme);
  });
  return extreme;
}

void VQLCompiler::emitRefuseCycle(const CellRef extreme, const DimRef dimension,
                                  const DimVector direction,
                                  const std::string_view what) {
  emitRefuseCycle(extreme, DimOperand::constant(dimension), direction, what);
}

void VQLCompiler::emitRefuseCycle(const CellRef extreme,
                                  const DimOperand &dimension,
                                  const DimVector direction,
                                  const std::string_view what) {
  const auto onward = emitOp(OpcodeKind::Link, "#CYCLE_PROBE");
  emitInput(onward, extreme);
  bindDimension(onward, dimension);
  emitInputConstant(onward, static_cast<std::int64_t>(toSign(direction)));
  const auto neighbor = core_.arena().makeCell();
  emitOutput(onward, neighbor);
  const auto looped = emitCellPresence(neighbor);
  const auto open   = core_.arena().makeCell();
  const auto negate = emitOp(OpcodeKind::Not, "#CYCLE_OPEN");
  emitInput(negate, looped);
  emitOutput(negate, open);
  const auto require = emitOp(OpcodeKind::Assert, "#CYCLE_REFUSE");
  emitInput(require, open);
  emitInputConstant(require, std::string{what});
}

CellRef VQLCompiler::emitRank(CellRef anchor, DimRef dimension,
                              DimVector direction) {
  const auto result = emitStreamClear();
  emitRankInto(result, anchor, dimension, direction);
  return result;
}

void VQLCompiler::emitRankInto(const CellRef result, const CellRef anchor,
                               const DimRef dimension,
                               const DimVector direction) {
  const auto begin = emitOp(OpcodeKind::RankBegin, "#RANK_BEGIN");
  emitInput(begin, anchor);
  emitInput(begin, dimension);
  emitInputConstant(begin, static_cast<std::int64_t>(toSign(direction)));
  const auto iterator = core_.arena().makeCell();
  emitOutput(begin, iterator);
  emitIteratorLoop(iterator, [&](CellRef item) {
    const auto append = emitOp(OpcodeKind::StreamAppend, "#RANK_YIELD");
    emitInput(append, item);
    emitOutput(append, result);
  });
}

std::vector<CellRef> VQLCompiler::emitMap(
    std::span<const CellRef> inputs,
    gleditor::cpp26::function_ref<std::vector<CellRef>(CellRef)> body) {
  const auto result = emitStreamClear();
  const auto begin  = emitOp(OpcodeKind::StreamBegin, "#STREAM_BEGIN");
  for (const auto input : inputs) emitInput(begin, input);
  const auto iterator = core_.arena().makeCell();
  emitOutput(begin, iterator);
  emitIteratorLoop(iterator, [&](CellRef item) {
    struct RestoreContext {
      std::optional<CellRef> &context;
      std::optional<CellRef> saved;
      ~RestoreContext() { context = saved; }
    };
    const RestoreContext restore{ambientContext_, ambientContext_};
    ambientContext_   = item;
    const auto values = body(item);
    emitAppendStream(result, values);
  });
  return {result};
}

CellRef VQLCompiler::emitForce(const CellRef item, const bool deep) {
  const auto force = emitOp(deep ? OpcodeKind::ForceDeep : OpcodeKind::Force,
                            deep ? "#LAZY_WHOLE" : "#LAZY_LOOK");
  emitInput(force, item);
  emitInputConstant(
      force, static_cast<std::int64_t>(zigzag::vortex::LazyMode::Propagate));
  const auto value = core_.arena().makeCell();
  emitOutput(force, value);
  return value;
}

void VQLCompiler::emitFused(
    const std::span<const CellRef> source,
    const std::span<const FusedStage> stages,
    const gleditor::cpp26::function_ref<void(CellRef)> sink) {
  const auto lazyBefore = [&](const std::size_t stage) {
    return std::ranges::any_of(stages.first(stage), &FusedStage::lazy);
  };
  // Depth first, so items leave in the order a stage-by-stage walk would put
  // them in: everything from the first item, then from the second.
  const auto run = [&](const auto &self, const std::size_t stage,
                       const CellRef item) -> void {
    // Each answer of a lazy stage comes evaluated to its outermost layer.
    const bool lazy = stage != 0 && lazyBefore(stage - 1);
    if (stage == stages.size()) {
      sink(lazy ? emitForce(item, false) : item);
      return;
    }
    const auto looked =
        lazy && !stages[stage].position ? emitForce(item, false) : item;
    // A backtracking stage's answers come one per success: the choice point
    // here is where its exhaustion goes on, past the Fail that asks it for
    // the next answer once this one's items are through.
    std::optional<CellRef> resume;
    if (stages[stage].backtracks) {
      resume            = mintOpcode(OpcodeKind::Nop, "#FUSED_RESUME_END");
      const auto choice = emitOp(OpcodeKind::Choice, "#FUSED_RESUME");
      emitInput(choice, *resume);
    }
    std::vector<CellRef> outputs;
    {
      struct RestoreContext {
        std::optional<CellRef> &context;
        std::optional<CellRef> saved;
        ~RestoreContext() { context = saved; }
      };
      const RestoreContext restore{ambientContext_, ambientContext_};
      ambientContext_ = looked;
      outputs         = stages[stage].emit(looked);
    }
    // A stage answers cells, streams or a cell left empty (a predicate that
    // dropped its item); each is read as a stream of what it holds, as an
    // append would.
    const auto begin = emitOp(OpcodeKind::StreamBegin, "#FUSED_BEGIN");
    for (const auto output : outputs) emitInput(begin, output);
    const auto iterator = core_.arena().makeCell();
    emitOutput(begin, iterator);
    emitIteratorLoop(iterator, [&](const CellRef next) {
      self(self, stage + 1, stages[stage].keepsItem ? item : next);
    });
    if (resume) {
      emitOp(OpcodeKind::Fail, "#FUSED_NEXT_ANSWER");
      appendOpcode(*resume);
    }
  };
  const auto begin = emitOp(OpcodeKind::StreamBegin, "#FUSED_SOURCE");
  for (const auto input : source) emitInput(begin, input);
  const auto iterator = core_.arena().makeCell();
  emitOutput(begin, iterator);
  emitIteratorLoop(iterator, [&](const CellRef item) { run(run, 0, item); });
}

bool VQLCompiler::fusedBacktracks(const std::span<const FusedStage> stages) {
  return std::ranges::any_of(
      stages, [](const FusedStage &stage) { return stage.backtracks; });
}

CellRef VQLCompiler::emitFusedCollect(const std::span<const CellRef> source,
                                      const std::span<const FusedStage> stages,
                                      const std::int64_t mode,
                                      const std::int64_t limit) {
  // What the nest yields outlives the backtracking that asks a generator for
  // its next answer: Keep adds it to the Collect, and when the last answer
  // has been read (or the limit met) backtracking reaches the Collect's
  // sentinel, which writes the result and goes on at its end.
  const auto end     = mintOpcode(OpcodeKind::Nop, "#COLLECT_END");
  const auto result  = core_.arena().makeCell();
  const auto collect = emitOp(OpcodeKind::Collect, "#COLLECT");
  emitInput(collect, end);
  emitInputConstant(collect, mode);
  emitInputConstant(collect, limit);
  emitOutput(collect, result);
  // A count keeps no value, so it evaluates none.
  const bool whole =
      mode == 0 && std::ranges::any_of(stages, &FusedStage::lazy);
  emitFused(source, stages, [&](const CellRef item) {
    const auto value = whole ? emitForce(item, true) : item;
    const auto keep  = emitOp(OpcodeKind::Keep, "#FUSED_KEEP");
    emitInput(keep, value);
  });
  emitOp(OpcodeKind::Fail, "#COLLECT_DONE");
  appendOpcode(end);
  return result;
}

std::vector<CellRef>
VQLCompiler::emitFusedStream(const std::span<const CellRef> source,
                             const std::span<const FusedStage> stages,
                             const std::int64_t limit) {
  if (fusedBacktracks(stages)) {
    const auto result = emitFusedCollect(source, stages, 0, limit);
    dynamicStreams_.insert(result);
    return {result};
  }
  const auto result = emitStreamClear();
  emitFused(source, stages, [&](const CellRef item) {
    const auto append = emitOp(OpcodeKind::StreamAppend, "#FUSED_YIELD");
    emitInput(append, item);
    emitOutput(append, result);
  });
  return {result};
}

std::vector<CellRef>
VQLCompiler::emitFusedCount(const std::span<const CellRef> source,
                            const std::span<const FusedStage> stages) {
  const auto boxScalar = [&](const CellRef count) {
    const auto box = emitOp(OpcodeKind::BoxScalar, "#COUNT_WALK_BOX");
    emitInput(box, count);
    const auto boxed = core_.arena().makeCell();
    emitOutput(box, boxed);
    return std::vector<CellRef>{boxed};
  };
  if (fusedBacktracks(stages))
    return boxScalar(emitFusedCollect(source, stages, 1, 0));
  // As compilePathFunctionWalk counts: minted by an Add, so an empty walk
  // leaves a present zero.
  const auto add = [&](CellRef left, CellRef right, CellRef destination) {
    const auto opcode = emitOp(OpcodeKind::Add, "#COUNT_WALK_ADD");
    emitInput(opcode, left);
    emitInput(opcode, right);
    emitOutput(opcode, destination);
  };
  const auto zero  = emitConstant(std::int64_t{0});
  const auto one   = emitConstant(std::int64_t{1});
  const auto count = core_.arena().makeCell();
  add(zero, zero, count);
  emitFused(source, stages, [&](CellRef) { add(count, one, count); });
  return boxScalar(count);
}

void VQLCompiler::emitAppendStream(CellRef output,
                                   std::span<const CellRef> inputs) {
  if (std::ranges::none_of(inputs, [&](CellRef input) {
        return dynamicStreams_.contains(input);
      })) {
    const auto append = emitOp(OpcodeKind::StreamAppend, "#STREAM_YIELD");
    for (const auto input : inputs) emitInput(append, input);
    emitOutput(append, output);
    return;
  }
  const auto begin = emitOp(OpcodeKind::StreamBegin, "#YIELD_BEGIN");
  for (const auto input : inputs) emitInput(begin, input);
  const auto iterator = core_.arena().makeCell();
  emitOutput(begin, iterator);
  emitIteratorLoop(iterator, [&](CellRef item) {
    const auto append = emitOp(OpcodeKind::StreamAppend, "#STREAM_YIELD");
    emitInput(append, item);
    emitOutput(append, output);
  });
}

CellRef VQLCompiler::emitFirstCell(CellRef input) {
  if (!dynamicStreams_.contains(input)) return input;
  const auto begin = emitOp(OpcodeKind::StreamBegin, "#SCALAR_BEGIN");
  emitInput(begin, input);
  const auto iterator = core_.arena().makeCell();
  emitOutput(begin, iterator);
  const auto next = emitOp(OpcodeKind::IteratorNext, "#SCALAR_FIRST");
  emitInput(next, iterator);
  const auto item    = core_.arena().makeCell();
  const auto present = core_.arena().makeCell();
  emitOutput(next, item);
  emitOutput(next, present);
  return item;
}

CellRef VQLCompiler::emitCellPresence(CellRef candidate) {
  return emitStreamPresence(std::span{&candidate, 1});
}

CellRef
VQLCompiler::emitContextFallback(const CellRef candidate,
                                 const std::optional<CellRef> previousContext) {
  const CellRef merged = core_.arena().makeCell();
  const auto clear     = emitOp(OpcodeKind::ClearCellRefs, "#CONTEXT_CLEAR");
  emitOutput(clear, merged);
  if (previousContext) {
    const auto fallback = emitOp(OpcodeKind::CopyCellRefs, "#CONTEXT_FALLBACK");
    emitInput(fallback, *previousContext);
    emitOutput(fallback, merged);
  }

  const auto present = emitCellPresence(candidate);
  const auto end     = mintOpcode(OpcodeKind::Nop, "#CONTEXT_CAPTURE_END");
  const auto branch  = emitOp(OpcodeKind::BranchFalseCell, "#CONTEXT_TEST");
  emitInput(branch, present);
  emitInput(branch, end);
  const auto capture = emitOp(OpcodeKind::CopyCellRefs, "#CONTEXT_CAPTURE");
  emitInput(capture, candidate);
  emitOutput(capture, merged);
  appendOpcode(end);
  return merged;
}

CellRef VQLCompiler::emitStreamPresence(std::span<const CellRef> inputs) {
  const auto begin = emitOp(OpcodeKind::StreamBegin, "#PRESENCE_BEGIN");
  for (const auto input : inputs) emitInput(begin, input);
  const auto iterator = core_.arena().makeCell();
  emitOutput(begin, iterator);
  const auto next = emitOp(OpcodeKind::IteratorNext, "#PRESENCE_NEXT");
  emitInput(next, iterator);
  const auto item    = core_.arena().makeCell();
  const auto present = core_.arena().makeCell();
  emitOutput(next, item);
  emitOutput(next, present);
  return present;
}
} // namespace xanadu::vql
