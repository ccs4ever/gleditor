#include "common/xanadu/vql/compiler.hpp"
#include "common/xanadu/vql/contracts.hpp"
#include "common/xanadu/vql/invocation.hpp"

#include <stdexcept>

namespace xanadu::vql {
using zigzag::CellRef;
using zigzag::vortex::OpcodeKind;
namespace {

void validatePathLambdaSignature(const PathLambda &lambda) {
  if (lambda.params.size() > 1)
    throw std::invalid_argument(
        "path-step lambdas support at most one parameter");
  if (!lambda.params.empty() && lambda.params.front().isVariadic)
    throw std::invalid_argument("variadic path-step lambdas are unsupported");

  const DefDeclaration signature{
      .name   = "#vql-inline-path-lambda-signature",
      .params = lambda.params,
      .body   = lambda.body,
  };
  try {
    validateFunctionSignature(signature);
  } catch (const TypeContractError &error) {
    throw std::invalid_argument(error.what());
  }
}

/// Whether @p step goes from an argument of a term to its neighbour on d.step,
/// or back to the term on -d.grab.
bool isPositionStep(const SignedDimensionStep &step) {
  return step.dimName == "d.step" ||
         (step.dimName == "d.grab" && !step.isBidir &&
          step.direction == zigzag::DimVector::NEG);
}

} // namespace

bool VQLCompiler::isWholeWalkStep(const FunctionInvocation &fn) {
  if (!fn.args.empty()) return false;
  return fn.name == "count" || fn.name == "any" || fn.name == "all" ||
         fn.name == "none" || fn.name == "one" || fn.name == "optional_one" ||
         fn.name == "first";
}

std::vector<CellRef>
VQLCompiler::compileWholeWalkStep(const FunctionInvocation &fn,
                                  const std::span<const CellRef> stream,
                                  const bool hasContext) {
  if (fn.name == "count") return compilePathFunctionWalk(fn, stream);
  return compileSemanticQuantifierWalk(fn, stream, hasContext);
}

std::vector<CellRef>
VQLCompiler::emitMountFallback(const SignedDimensionStep &step,
                               std::vector<CellRef> walked) {
  const auto mounted = mounts_.find(mountKey(step.dimName));
  if (mounted == mounts_.end() || mounted->second.roots.empty() ||
      walked.empty())
    return walked;
  if (!step.isBidir && step.direction != mounted->second.direction)
    return walked;
  // The walk is empty only as a whole (every input found nothing), which is
  // known at run time, so the fallback is a branch around an append.
  const auto present = emitStreamPresence(walked);
  const auto absent  = core_.arena().makeCell();
  const auto negate  = emitOp(OpcodeKind::Not, "#MOUNT_FALLBACK_NOT");
  emitInput(negate, present);
  emitOutput(negate, absent);
  const auto end    = mintOpcode(OpcodeKind::Nop, "#MOUNT_FALLBACK_END");
  const auto branch = emitOp(OpcodeKind::BranchFalseCell, "#MOUNT_FALLBACK");
  emitInput(branch, absent);
  emitInput(branch, end);
  emitAppendStream(walked.front(), mounted->second.roots);
  appendOpcode(end);
  return walked;
}

std::vector<CellRef> VQLCompiler::compileSteps(std::span<const PathStep> steps,
                                               std::vector<CellRef> stream,
                                               bool hasContext,
                                               bool allowInitialEmptyCall) {
  // The filters a step's predicates apply, one candidate at a time.
  const auto filter = [&](const auto &predicate, const CellRef candidate) {
    const auto result = core_.arena().makeCell();
    const auto clear  = emitOp(OpcodeKind::ClearCellRefs, "#FILTER_CLEAR");
    emitOutput(clear, result);
    auto condition = compileCandidatePredicate(predicate, candidate);
    if (!condition) condition = emitConstant(false);
    const auto end    = mintOpcode(OpcodeKind::Nop, "#FILTER_END");
    const auto branch = emitOp(OpcodeKind::BranchFalseCell, "#FILTER_BRANCH");
    emitInput(branch, *condition);
    emitInput(branch, end);
    const auto copy = emitOp(OpcodeKind::CopyCellRefs, "#FILTER_RESULT");
    emitInput(copy, candidate);
    emitOutput(copy, result);
    appendOpcode(end);
    return std::vector<CellRef>{result};
  };
  const auto shapeFilter = [&](const auto &shape, const CellRef candidate) {
    const auto result = core_.arena().makeCell();
    const auto clear  = emitOp(OpcodeKind::ClearCellRefs, "#SHAPE_CLEAR");
    emitOutput(clear, result);
    const auto condition = compileShapePredicate(shape, candidate);
    const auto end       = mintOpcode(OpcodeKind::Nop, "#SHAPE_FILTER_END");
    const auto branch    = emitOp(OpcodeKind::BranchFalseCell, "#SHAPE_FILTER");
    emitInput(branch, condition);
    emitInput(branch, end);
    const auto copy = emitOp(OpcodeKind::CopyCellRefs, "#SHAPE_KEEP");
    emitInput(copy, candidate);
    emitOutput(copy, result);
    appendOpcode(end);
    return std::vector<CellRef>{result};
  };
  // Read-only dimension steps and their filters are not run stage by stage:
  // they gather here and run as one nest of loops, so each item goes through
  // every step before the next is read and nothing between steps is
  // materialized. `stream` is then the nest's source. Anything that needs the
  // whole stream (a clamp, a creation, a mount's fallback, a yield mode, a
  // view guard) first materializes what has gathered.
  std::vector<FusedStage> pending;
  const auto flush = [&] {
    if (pending.empty()) return;
    stream = emitFusedStream(stream, pending);
    pending.clear();
  };
  // Only the first item of this walk is read (first() over it): the last
  // nest stops after it, so a generator in it runs no further.
  const auto finalLimit = std::exchange(finalStepsLimit_, 0);
  for (std::size_t stepIndex = 0; stepIndex < steps.size(); ++stepIndex) {
    const auto &written = steps[stepIndex];
    // A stream that may hold view handles (a variable, a context, or the
    // result of a projection) is stepped through the view guard once the
    // session has made a view; before that no handle exists to guard against.
    std::optional<ViewDimensions> viewDims;
    if (guardSteps_ && hasContext) {
      viewDims = viewDimensions();
      if (!viewDims) viewGuardsSkipped_ = true;
      // A handle another core made names its boxes and rules on dimensions
      // this core has no number for; walking it as a plain cell would answer
      // nothing and say nothing. Only a cell the compiler holds can be seen.
      // With steps gathered, `stream` is their source, checked already.
      if (pending.empty())
        for (const CellRef cell : stream) {
          if (carriesForeignViewMarker(core_.arena(), viewDims, cell))
            throw QueryRefusal(
                QueryErrorCategory::Unsupported,
                "VQL a dynamic view handle made through another core cannot "
                "be stepped here: its view and source are named on dimensions "
                "this core does not hold");
        }
    }
    const auto *fusibleDimension =
        std::get_if<SignedDimensionStep>(&written.selector);
    const bool plainStep = !viewDims && !written.versionPin &&
                           !written.capturedFunctor &&
                           written.yieldMode == YieldMode::Default;
    const bool fusible = plainStep && fusibleDimension &&
                         !fusibleDimension->dimName.starts_with('$') &&
                         fusibleDimension->creates.empty() &&
                         !mounts_.contains(mountKey(fusibleDimension->dimName));
    // A call of a linked generator in an instance's image hands its answers
    // back one at a time (LinkedCallEach), so it joins the nest as a stage
    // that backtracks, and nothing it answers is gathered before the next
    // stage reads it. A first step that may run with no receiver keeps the
    // collecting call.
    const auto *callStep = std::get_if<FunctionInvocation>(&written.selector);
    const bool generatorStage =
        plainStep && callStep && !definitions_.contains(callStep->name) &&
        (isLinkedImageCall(callStep->name) || isLazyCall(callStep->name)) &&
        !(allowInitialEmptyCall && stepIndex == 0);
    const auto *countStep = callStep;
    const bool fusedCount =
        !pending.empty() && !viewDims && countStep &&
        countStep->name == "count" && countStep->args.empty() && hasContext &&
        !definitions_.contains(countStep->name) && !isImported(countStep->name);
    if (fusible || generatorStage) {
      if (generatorStage)
        pending.push_back(
            {.emit =
                 [this, callStep, context = hasContext](CellRef item) {
                   return compileImportedCall(callStep->name, *callStep,
                                              context ? std::optional{item}
                                                      : std::nullopt,
                                              true, true);
                 },
             .backtracks = true,
             .lazy       = isLazyCall(callStep->name)});
      else
        pending.push_back(
            {.emit =
                 [this, &written, context = hasContext](CellRef item) {
                   return compileSelector(written, item, context);
                 },
             .position = isPositionStep(*fusibleDimension)});
      if (written.derefMaster)
        pending.push_back({.emit = [this](CellRef candidate) {
          return std::vector<CellRef>{emitDereference(candidate)};
        }});
      for (const auto &predicate : written.predicates)
        pending.push_back({.emit =
                               [&filter, &predicate](CellRef candidate) {
                                 return filter(predicate, candidate);
                               },
                           .keepsItem = true});
      for (const auto &shape : written.shapePredicates)
        pending.push_back({.emit =
                               [&shapeFilter, &shape](CellRef candidate) {
                                 return shapeFilter(shape, candidate);
                               },
                           .keepsItem = true});
      if (written.rangeClamp) {
        // A range from the front reads no further than its end, so a
        // generator before it runs no further either.
        const auto &range = *written.rangeClamp;
        const auto last   = range.end.value_or(range.start);
        if (range.start > 0 && last >= range.start &&
            fusedBacktracks(pending)) {
          stream = emitFusedStream(stream, pending, last);
          pending.clear();
        }
        flush();
        stream = emitClamp(stream, *written.rangeClamp);
      }
      if (written.projectionAfter) {
        flush();
        stream = applyShapeProjection(stream, *written.projectionAfter);
      }
      hasContext = true;
      continue;
    }
    if (!fusedCount) flush();
    const std::string stepRefusal =
        viewDims ? viewStepRefusal(written).value_or(std::string{}) : "";
    const auto refuseHandles = [&](const std::string &message) {
      if (viewDims) rejectViewHandlesAtRunTime(stream, message);
    };
    const PathStep &step = written;
    if (step.versionPin) {
      refuseHandles(stepRefusal);
      stream =
          compileVersionPinnedStep(step, std::move(stream), hasContext,
                                   allowInitialEmptyCall && stepIndex == 0);
      continue;
    }
    const auto stepInput = stream;
    std::vector<CellRef> nextStream;

    const auto *function = std::get_if<FunctionInvocation>(&step.selector);
    const auto *runtimeCall =
        std::get_if<std::shared_ptr<RuntimeClosureInvocation>>(&step.selector);
    const auto *dimension   = std::get_if<SignedDimensionStep>(&step.selector);
    const bool userCall = function && (definitions_.contains(function->name) ||
                                       isImported(function->name));
    const bool rootUserCall = allowInitialEmptyCall && stepIndex == 0 &&
                              (userCall || (runtimeCall && *runtimeCall));
    // An unanchored builtin call inside a frame may run with no receiver when
    // the frame's ambient context is empty. Whole-walk builtins, value() and
    // link() already have their own no-context contract.
    const bool emptyBuiltinCall =
        allowInitialEmptyCall && stepIndex == 0 && !activeCalls_.empty() &&
        function && !userCall && !isWholeWalkStep(*function) &&
        function->name != "value" && function->name != "link";
    const auto present = (rootUserCall || emptyBuiltinCall)
                             ? std::optional{emitStreamPresence(stream)}
                             : std::nullopt;
    const bool creationStep =
        !step.capturedFunctor &&
        ((dimension && !dimension->dimName.starts_with('$') &&
          !dimension->creates.empty()) ||
         (function && function->name == "link" && function->args.size() >= 2));
    if (const auto *lambda =
            std::get_if<std::shared_ptr<PathLambda>>(&step.selector)) {
      if (!*lambda)
        throw std::invalid_argument("null VQL path lambda selector");
      validatePathLambdaSignature(**lambda);
    }
    if (step.capturedFunctor) {
      nextStream = compileSteps(*step.capturedFunctor, stream, hasContext);
    } else if (dimension && dimension->dimName.starts_with('$')) {
      const std::string name = dimension->dimName.substr(1);
      const auto lens =
          functorBindings_.contains(name) ? std::nullopt : lensBoundTo(name);
      if (lens) {
        refuseHandles(stepRefusal);
        if (step.yieldMode != YieldMode::Default &&
            step.yieldMode != YieldMode::New)
          throw QueryRefusal(QueryErrorCategory::Unsupported,
                             "VQL lens " + dimension->dimName +
                                 " does not take a yield mode (!keep, !last, "
                                 "!both)");
        nextStream = emitMap(stream, [&](const CellRef source) {
          return compileLensApplication(*dimension, *lens, source, hasContext);
        });
      } else if (const auto found = functorBindings_.find(name);
                 found != functorBindings_.end()) {
        // Calls can replace binding maps while compiling their bodies.
        const auto captured = found->second;
        nextStream          = compileSteps(captured, stream, hasContext);
      } else if (streamBindings_.contains(name) ||
                 varBindings_.contains(name)) {
        std::vector<CellRef> aliases;
        if (const auto bound = streamBindings_.find(name);
            bound != streamBindings_.end()) {
          aliases = bound->second;
        } else if (const auto bound = varBindings_.find(name);
                   bound != varBindings_.end() && bound->second) {
          aliases.push_back(*bound->second);
        }
        refuseShapeCells(aliases, "a path step or a dimension modifier");
        for (const CellRef alias : aliases)
          if (handleKindOf(alias) == HandleKind::ViewHandle)
            throw QueryRefusal(
                QueryErrorCategory::Unsupported,
                "VQL $" + name +
                    " holds a dynamic view handle, which is neither a lens "
                    "nor a closure: step it with a dimension, not with /$" +
                    name);
        // V6: a run-time lens is applied by ApplyLens. One is known when this
        // compile made it or a session cell carries its record; a write
        // through a variable that is not known (a def's parameter) is also
        // routed here, because only the opcode can say whether the value it
        // holds is a lens, and a closure was never writable.
        const bool lensRoute =
            !dimension->creates.empty() ||
            (!aliases.empty() && std::ranges::all_of(aliases, [&](CellRef a) {
              return isRuntimeLens(a);
            }));
        if (lensRoute) {
          if (aliases.size() != 1)
            throw QueryRefusal(QueryErrorCategory::Unsupported,
                               "VQL $" + name + " holds " +
                                   std::to_string(aliases.size()) +
                                   " values; apply one lens at a time");
          refuseHandles(stepRefusal);
          if (step.yieldMode != YieldMode::Default &&
              step.yieldMode != YieldMode::New)
            throw QueryRefusal(QueryErrorCategory::Unsupported,
                               "VQL lens " + dimension->dimName +
                                   " does not take a yield mode (!keep, "
                                   "!last, !both)");
          nextStream = emitMap(stream, [&](const CellRef source) {
            return compileRuntimeLensApplication(*dimension, aliases, source,
                                                 hasContext);
          });
        } else {
          if (dimension->direction != zigzag::DimVector::POS ||
              dimension->isBidir ||
              dimension->placement != Placement::Default ||
              step.yieldMode != YieldMode::Default)
            throw std::invalid_argument(
                "dynamic closure aliases do not support dimension modifiers");
          // RP2: a variable that holds path values applies them. The handle is
          // read at compile time (it is a cell of this session) and checked
          // again, by its epoch witness, each time the opcode runs.
          const auto isPath = [&](const CellRef alias) {
            return handleKindOf(alias) == HandleKind::PathHandle;
          };
          if (std::ranges::any_of(aliases, isPath)) {
            if (!std::ranges::all_of(aliases, isPath))
              throw QueryRefusal(
                  QueryErrorCategory::Unsupported,
                  "VQL $" + name +
                      " holds a path value and other values; a path is applied "
                      "only when every value it holds is a path");
            if (aliases.size() != 1)
              throw QueryRefusal(QueryErrorCategory::Unsupported,
                                 "VQL $" + name + " holds " +
                                     std::to_string(aliases.size()) +
                                     " path values; apply one path at a time");
            refuseHandles(stepRefusal);
            if (!hasContext) stream = {core_.home()};
            // The clamp, predicates and the rest are applied below, as for any
            // step.
            nextStream = emitApplyPath(stream, aliases.front());
          } else {
            // A session variable that holds an empty cell and no closure is
            // what a lens handle looks like once the table that explained it is
            // gone (another engine or session): say so instead of failing in
            // the VM.
            for (const CellRef alias : aliases)
              if (constantCells_.contains(alias) &&
                  core_.arena().textOf(alias).empty() &&
                  !vm_.closureValue(alias))
                throw QueryRefusal(
                    QueryErrorCategory::Unsupported,
                    "VQL lens value $" + name +
                        " is not statically known: it is bound to an empty "
                        "cell "
                        "that is neither a closure nor a lens this session "
                        "compiled (a handle from another engine or session)");
            if (!hasContext) {
              nextStream = aliases;
              hasContext = true;
              stream     = nextStream;
              continue;
            }
            refuseHandles(stepRefusal);
            nextStream = emitMap(stream, [&](const CellRef candidate) {
              RuntimeClosureInvocation invocation{.callee =
                                                      ValueExpr{.kind = name},
                                                  .args     = {},
                                                  .argNames = {}};
              return compileClosureInvocation(
                  invocation, candidate,
                  zigzag::vortex::ClosureCallMode::Contextual);
            });
          }
        }
      } else {
        throw std::invalid_argument("unbound point-free functor '" +
                                    dimension->dimName + "'");
      }
    } else if (fusedCount) {
      // count() at the end of fused steps counts what comes out of them.
      nextStream = emitFusedCount(stream, pending);
      pending.clear();
    } else if (function && !userCall && hasContext &&
               isWholeWalkStep(*function)) {
      // Whole-walk builtins consume the incoming stream once, including when
      // it is empty. User definitions and argument-taking calls stay per-cell.
      // count() only counts the elements, handle or not; the others read what
      // each element is, which for a handle is not its own cell.
      if (function->name != "count") refuseHandles(stepRefusal);
      nextStream = compileWholeWalkStep(*function, stream, hasContext);
    } else if (std::holds_alternative<PerspectiveStep>(step.selector)) {
      refuseHandles(stepRefusal);
      std::vector<CellRef> res;
      for (const auto cell : stream) {
        auto stepRes = compileSelector(step, cell, hasContext);
        res.insert(res.end(), stepRes.begin(), stepRes.end());
      }
      nextStream = res;
    } else if (viewDims && isViewFollowableStep(step)) {
      nextStream = emitViewStep(step, stream, hasContext,
                                steps.subspan(stepIndex + 1), *viewDims);
      if (dimension && dimension->creates.empty())
        nextStream = emitMountFallback(*dimension, std::move(nextStream));
    } else {
      refuseHandles(stepRefusal);
      nextStream = emitMap(stream, [&](CellRef current) {
        return compileSelector(step, current, hasContext);
      });
      if (dimension && dimension->creates.empty())
        nextStream = emitMountFallback(*dimension, std::move(nextStream));
    }
    if (rootUserCall || emptyBuiltinCall) {
      const CellRef empty = mintOpcode(OpcodeKind::Nop, "#ROOT_CALL_EMPTY");
      const CellRef end   = mintOpcode(OpcodeKind::Nop, "#ROOT_CALL_END");
      const CellRef choose =
          emitOp(OpcodeKind::BranchFalseCell, "#ROOT_CALL_TEST");
      emitInput(choose, *present);
      emitInput(choose, empty);
      const CellRef done =
          emitOp(OpcodeKind::BranchFalseCell, "#ROOT_CALL_SKIP");
      emitInputConstant(done, false);
      emitInput(done, end);
      appendOpcode(empty);
      if (userCall && !definitions_.contains(function->name)) {
        const auto fallback =
            compileImportedCall(function->name, *function, std::nullopt, true);
        emitAppendStream(nextStream.front(), fallback);
      } else if (userCall) {
        requirePositionalArguments(*function);
        const auto fallback = compileCall(definitions_.at(function->name),
                                          function->args, std::nullopt, true);
        emitAppendStream(nextStream.front(), fallback);
      } else {
        const auto fallback = compileSelector(step, core_.home(), false);
        emitAppendStream(nextStream.front(), fallback);
      }
      appendOpcode(end);
    }
    if (step.derefMaster) {
      nextStream = emitMap(nextStream, [&](CellRef candidate) {
        const auto master = emitDereference(candidate);
        return std::vector<CellRef>{master};
      });
    }
    for (const auto &predicate : step.predicates)
      nextStream = emitMap(nextStream, [&](CellRef candidate) {
        return filter(predicate, candidate);
      });

    for (const auto &shape : step.shapePredicates)
      nextStream = emitMap(nextStream, [&](const CellRef candidate) {
        return shapeFilter(shape, candidate);
      });

    if (step.rangeClamp) nextStream = emitClamp(nextStream, *step.rangeClamp);

    if (creationStep) {
      if (step.yieldMode == YieldMode::Keep) {
        // Keep the incoming context while retaining the selector's writes.
      } else if (step.yieldMode == YieldMode::Last) {
        if (!nextStream.empty()) {
          nextStream = emitClamp(nextStream, RangeClamp{.start = -1});
        }
        stream = std::move(nextStream);
      } else if (step.yieldMode == YieldMode::Both) {
        const auto both = emitStreamClear();
        emitAppendStream(both, stepInput);
        emitAppendStream(both, nextStream);
        stream = {both};
      } else {
        stream = std::move(nextStream);
      }
    } else if (step.yieldMode != YieldMode::Keep) {
      stream = std::move(nextStream);
    }
    if (step.projectionAfter)
      stream = applyShapeProjection(stream, *step.projectionAfter);
    hasContext = true;
  }
  if (!pending.empty()) {
    stream = emitFusedStream(stream, pending, finalLimit);
    pending.clear();
  }
  return stream;
}
} // namespace xanadu::vql
