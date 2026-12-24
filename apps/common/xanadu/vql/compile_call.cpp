#include "common/xanadu/vql/compiler.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <limits>
#include <stdexcept>

#include "common/xanadu/scalar.hpp"
#include "common/xanadu/vql/closed_functor_syntax.hpp"
#include "common/xanadu/vql/closure_lambda_syntax.hpp"
#include "common/xanadu/vql/contract_cells.hpp"
#include "common/xanadu/vql/contracts.hpp"
#include "common/xanadu/vql/invocation.hpp"
#include "common/xanadu/vql/lazy_syntax.hpp"

namespace xanadu::vql {
namespace {
using zigzag::CellRef;
using zigzag::vortex::CellValue;
using zigzag::vortex::FrameDescriptorSpec;
using zigzag::vortex::FramePortKind;
using zigzag::vortex::OpcodeKind;

bool frameDescriptorCountsFit(const zigzag::vortex::FrameLimits limits,
                              const std::size_t locals,
                              const std::size_t argumentPorts,
                              const std::size_t resultPorts) {
  if (locals > limits.maxLocalsPerFrame || limits.maxDescriptorRecords == 0 ||
      locals > limits.maxDescriptorRecords - 1)
    return false;
  std::size_t remaining = limits.maxDescriptorRecords - 1 - locals;
  if (argumentPorts > remaining) return false;
  remaining -= argumentPorts;
  return resultPorts <= remaining;
}

bool addFrameCount(std::size_t &total, const std::size_t amount,
                   const std::size_t limit) {
  if (total > limit || amount > limit - total) return false;
  total += amount;
  return true;
}

std::string
frameVariantSuffix(const std::optional<std::size_t> restGroupCount) {
  if (!restGroupCount) return {};
  return "<rest=" + std::to_string(*restGroupCount) + ">";
}

template <class Action> struct RestoreScope {
  Action action;
  ~RestoreScope() { action(); }
};

/// Refuses with the category the scan's own flag names, never one read back
/// out of its message.
[[noreturn]] void throwEligibilityError(const FrameEligibilityError &error) {
  if (error.budgetExhausted)
    throw QueryRefusal(QueryErrorCategory::Budget, error.message);
  throw std::invalid_argument(error.message);
}

} // namespace

class VQLCompiler::IsolatedCompileState {
public:
  explicit IsolatedCompileState(VQLCompiler &compiler)
      : compiler_(compiler), entry_(compiler.entryOp_),
        current_(compiler.currentOp_), variables_(compiler.varBindings_),
        streams_(compiler.streamBindings_),
        functors_(compiler.functorBindings_),
        context_(compiler.ambientContext_), results_(compiler.lastResultCells_),
        dynamicStreams_(compiler.dynamicStreams_),
        frameMutableSlots_(compiler.frameMutableSlots_),
        activeCalls_(compiler.activeCalls_),
        compilingFrameDefinition_(compiler.compilingFrameDefinition_),
        compilingFrameDefinitionName_(compiler.compilingFrameDefinitionName_),
        tailCandidate_(compiler.tailCandidate_),
        tailBlock_(compiler.tailBlock_),
        tailRowEmitted_(compiler.tailRowEmitted_),
        frameTailEligible_(compiler.frameTailEligible_),
        frameReturnType_(compiler.frameReturnType_),
        frameSelfSlot_(compiler.frameSelfSlot_) {
    compiler_.tailCandidate_     = nullptr;
    compiler_.tailBlock_         = nullptr;
    compiler_.tailRowEmitted_    = false;
    compiler_.frameTailEligible_ = false;
    compiler_.frameReturnType_   = nullptr;
    compiler_.frameSelfSlot_.reset();
    compiler_.entryOp_.reset();
    compiler_.currentOp_.reset();
    compiler_.lastResultCells_.clear();
    compiler_.varBindings_.clear();
    compiler_.streamBindings_.clear();
    compiler_.functorBindings_.clear();
    compiler_.dynamicStreams_.clear();
    compiler_.frameMutableSlots_.clear();
    compiler_.ambientContext_.reset();
  }

  IsolatedCompileState(const IsolatedCompileState &)            = delete;
  IsolatedCompileState &operator=(const IsolatedCompileState &) = delete;

  ~IsolatedCompileState() {
    compiler_.entryOp_                  = entry_;
    compiler_.currentOp_                = current_;
    compiler_.varBindings_              = std::move(variables_);
    compiler_.streamBindings_           = std::move(streams_);
    compiler_.functorBindings_          = std::move(functors_);
    compiler_.ambientContext_           = context_;
    compiler_.lastResultCells_          = std::move(results_);
    compiler_.dynamicStreams_           = std::move(dynamicStreams_);
    compiler_.frameMutableSlots_        = std::move(frameMutableSlots_);
    compiler_.activeCalls_              = std::move(activeCalls_);
    compiler_.compilingFrameDefinition_ = compilingFrameDefinition_;
    compiler_.compilingFrameDefinitionName_ =
        std::move(compilingFrameDefinitionName_);
    compiler_.tailCandidate_     = tailCandidate_;
    compiler_.tailBlock_         = tailBlock_;
    compiler_.tailRowEmitted_    = tailRowEmitted_;
    compiler_.frameTailEligible_ = frameTailEligible_;
    compiler_.frameReturnType_   = frameReturnType_;
    compiler_.frameSelfSlot_     = frameSelfSlot_;
  }

private:
  VQLCompiler &compiler_;
  std::optional<CellRef> entry_;
  std::optional<CellRef> current_;
  std::unordered_map<std::string, std::optional<CellRef>> variables_;
  std::unordered_map<std::string, std::vector<CellRef>> streams_;
  std::unordered_map<std::string, std::vector<PathStep>> functors_;
  std::optional<CellRef> context_;
  std::vector<CellRef> results_;
  std::unordered_set<CellRef> dynamicStreams_;
  std::unordered_set<CellRef> frameMutableSlots_;
  std::vector<std::string> activeCalls_;
  bool compilingFrameDefinition_;
  std::string compilingFrameDefinitionName_;
  const ValueExpr *tailCandidate_;
  const ExecutionBlock *tailBlock_;
  bool tailRowEmitted_;
  bool frameTailEligible_;
  const TypeExpr *frameReturnType_;
  std::optional<CellRef> frameSelfSlot_;
};

std::vector<CellRef>
VQLCompiler::emitContractDefaultSlots(const TypeExpr &type) {
  std::vector<CellRef> slots;
  std::vector<std::string> names;
  try {
    names = contractDefaultVariables(type);
  } catch (const ContractDescriptorError &error) {
    throw std::invalid_argument(error.what());
  }
  for (const auto &name : names) {
    if (functorBindings_.contains(name)) {
      throw std::invalid_argument("contract default $" + name +
                                  " cannot capture a path functor");
    }

    const auto found = streamBindings_.find(name);
    if (found == streamBindings_.end()) {
      if (const auto scalar = varBindings_.find(name);
          scalar != varBindings_.end() && scalar->second) {
        slots.push_back(*scalar->second);
      } else {
        throw std::invalid_argument("contract default $" + name +
                                    " has no prior lexical binding");
      }
    } else {
      const auto &bound = found->second;
      if (bound.size() > 1) {
        throw std::invalid_argument("contract default $" + name +
                                    " must resolve to at most one cell");
      }
      slots.push_back(bound.empty() ? emitStreamClear() : bound.front());
    }
    if (core_.hasPipeline(slots.back())) {
      throw std::invalid_argument(
          "contract default aliases cannot depend on parameter pipelines");
    }
  }
  return slots;
}

std::optional<CellRef>
VQLCompiler::compileBuiltinInvocation(const FunctionInvocation &invocation,
                                      const std::optional<CellRef> context) {
  if (invocation.name == "#vql-current-timestamp" ||
      (invocation.name == "now" && !definitions_.contains(invocation.name))) {
    if (invocation.isSliceRead)
      throw std::invalid_argument("now() does not support slice reads");
    requirePositionalArguments(invocation);
    if (!invocation.args.empty())
      throw QueryRefusal(QueryErrorCategory::Malformed,
                         "now() requires no arguments");
    const CellRef op =
        emitOp(OpcodeKind::CurrentTimestamp, "#CURRENT_TIMESTAMP");
    const CellRef result = core_.arena().makeCell();
    emitOutput(op, result);
    return result;
  }

  if (isLazyFunction(invocation.name) &&
      !definitions_.contains(invocation.name))
    return compileLazyCall(invocation, context);

  if (invocation.name != "string" || definitions_.contains(invocation.name))
    return std::nullopt;
  if (invocation.isSliceRead)
    throw std::invalid_argument("string() does not support slice reads");
  requirePositionalArguments(invocation);
  if (invocation.args.size() != 1)
    throw std::invalid_argument("string() requires exactly one argument");
  if (functorArgument(invocation.args.front()))
    throw std::invalid_argument("string() does not accept path functors");

  const auto argument = compileArgument(invocation.args.front(), context);
  const CellRef input = normalizeFrameStream(argument);
  const CellRef op    = emitOp(OpcodeKind::ScalarToText, "#STRING");
  emitInput(op, input);
  const CellRef result = core_.arena().makeCell();
  emitOutput(op, result);
  const CellRef box = emitOp(OpcodeKind::BoxScalar, "#BOX_SCALAR");
  emitInput(box, result);
  const CellRef boxed = core_.arena().makeCell();
  emitOutput(box, boxed);
  return boxed;
}

std::vector<CellRef>
VQLCompiler::compileArgument(const ValueExpr &argument,
                             std::optional<CellRef> context) {
  const ShapeUse shapeUse = takeShapeUse();
  if (const auto *name = std::get_if<std::string>(&argument.kind)) {
    std::vector<CellRef> held;
    if (const auto found = streamBindings_.find(*name);
        found != streamBindings_.end())
      held = found->second;
    else if (const auto found = varBindings_.find(*name);
             found != varBindings_.end() && found->second)
      held = {*found->second};
    else
      refuseUnboundSelf(*name);
    if (!shapeUse.consumes) refuseShapeCells(held, shapeUse.use);
    return held;
  }
  if (const auto *path =
          std::get_if<std::shared_ptr<PathExpression>>(&argument.kind)) {
    const ShapeUseScope pass{*this, shapeUse.consumes, shapeUse.use};
    const auto saved = ambientContext_;
    ambientContext_  = context;
    const RestoreScope restore{[&] { ambientContext_ = saved; }};
    compilePathExpression(**path, context.value_or(core_.home()));
    return lastResultCells_;
  }
  if (const auto *function =
          std::get_if<std::shared_ptr<FunctionInvocation>>(&argument.kind)) {
    if (!*function)
      throw std::invalid_argument("null compiled function invocation");
    if (const auto builtin = compileBuiltinInvocation(**function, context))
      return {*builtin};
    const auto found = definitions_.find((*function)->name);
    if (found == definitions_.end() && isImported((*function)->name))
      return compileImportedCall((*function)->name, **function, context, false);
    if (found == definitions_.end()) {
      const auto &invocation = **function;
      if (isSemanticShapeBuiltin(invocation.name))
        return compileSemanticShapeCall(invocation, context);
      if (isSemanticQuantifierBuiltin(invocation.name))
        return compileSemanticQuantifierCall(invocation, context);
      if (isLensFunction(invocation.name))
        return compileLensCall(invocation, context);
      if (isPathFunction(invocation.name))
        return compilePathFunctionCall(invocation, context);
      throwUnresolvedFunction(invocation,
                              isKnownUnloweredFunction(invocation.name)
                                  ? QueryErrorCategory::Unsupported
                                  : QueryErrorCategory::Unknown);
    }
    requirePositionalArguments(**function);
    if (const auto shape = compileShapeCall(**function)) return {*shape};
    return compileCall(found->second, (*function)->args, context, false, true,
                       tailCandidate_ == &argument);
  }
  if (const auto *closure =
          std::get_if<std::shared_ptr<RuntimeClosureInvocation>>(
              &argument.kind)) {
    if (!*closure)
      throw std::invalid_argument("null runtime closure invocation");
    return compileClosureInvocation(**closure, context,
                                    zigzag::vortex::ClosureCallMode::Explicit,
                                    tailCandidate_ == &argument);
  }
  const auto previousContext = ambientContext_;
  ambientContext_            = context;
  const RestoreScope restore{[&] { ambientContext_ = previousContext; }};
  const auto value = compileValueExpr(argument, context.value_or(core_.home()));
  return value ? std::vector<CellRef>{*value} : std::vector<CellRef>{};
}

bool VQLCompiler::compileTailValue(const ValueExpr &value,
                                   const std::optional<CellRef> context,
                                   std::vector<CellRef> &results) {
  const auto saved = tailCandidate_;
  tailCandidate_   = &value;
  tailRowEmitted_  = false;
  const RestoreScope restore{[&] { tailCandidate_ = saved; }};
  results = compileArgument(value, context);
  if (!std::exchange(tailRowEmitted_, false)) return false;
  abandonTail();
  return true;
}

std::vector<CellRef> VQLCompiler::compileClosureInvocation(
    const RuntimeClosureInvocation &invocation,
    const std::optional<CellRef> context,
    const zigzag::vortex::ClosureCallMode mode, const bool tailPosition) {
  if (invocation.argNames.size() != invocation.args.size())
    throw QueryRefusal(QueryErrorCategory::Malformed,
                       "runtime closure argument-name count is inconsistent");
  if (mode == zigzag::vortex::ClosureCallMode::Contextual &&
      !invocation.args.empty())
    throw std::invalid_argument(
        "contextual closure application cannot have explicit arguments");
  const auto limits         = vm_.closureLimits();
  std::size_t metadataBytes = 0;
  for (const auto &name : invocation.argNames) {
    if (name.size() > limits.maxMetadataBytes - metadataBytes)
      throw QueryRefusal(
          QueryErrorCategory::Unsupported,
          "runtime closure argument names exceed their text limit");
    metadataBytes += name.size();
  }
  if (invocation.argNames.size() > limits.maxMetadataRelations)
    throw QueryRefusal(QueryErrorCategory::Unsupported,
                       "runtime closure call exceeds its metadata limit");
  if (invocation.args.size() > limits.maxAppliedStreams ||
      invocation.args.size() >
          static_cast<std::size_t>(std::numeric_limits<std::int64_t>::max()))
    throw QueryRefusal(QueryErrorCategory::Unsupported,
                       "runtime closure call exceeds its argument limit");

  // Snapshot both values before the callee check and before any argument
  // expression is appended to the graph. Each argument group is normalized
  // immediately after its own evaluation so later arguments cannot rebind it.
  // A call through a name has no anchor to refuse an unbound `$self` at, so
  // the callee is read here.
  if (const auto *name = std::get_if<std::string>(&invocation.callee.kind))
    refuseUnboundSelf(*name);
  else if (const auto *path = std::get_if<std::shared_ptr<PathExpression>>(
               &invocation.callee.kind);
           path && *path && namesBareVariable(**path))
    refuseUnboundSelf((*path)->anchor.name);
  const auto calleeValues    = compileArgument(invocation.callee, context);
  const CellRef calleeStream = normalizeFrameStream(calleeValues);
  const std::vector<CellRef> contextValues =
      context ? std::vector{*context} : std::vector<CellRef>{};
  const CellRef contextStream = normalizeFrameStream(contextValues);
  const CellRef check =
      emitOp(OpcodeKind::CheckClosureCall, "#CHECK_CLOSURE_CALL");
  emitInput(check, calleeStream);
  emitInputConstant(check, static_cast<std::int64_t>(mode));
  emitInputConstant(check, static_cast<std::int64_t>(invocation.args.size()));
  std::vector<CellRef> nameCells;
  nameCells.reserve(invocation.argNames.size());
  for (const auto &name : invocation.argNames) {
    const CellRef nameCell = emitConstant(CellValue(std::string{name}));
    nameCells.push_back(nameCell);
    emitInput(check, nameCell);
  }
  const CellRef checkedHandle = core_.arena().makeCell();
  emitOutput(check, checkedHandle);

  std::vector<CellRef> actualStreams;
  actualStreams.reserve(invocation.args.size());
  for (const auto &argument : invocation.args) {
    const auto values = compileArgument(argument, context);
    actualStreams.push_back(normalizeFrameStream(values));
  }

  // Any explicit call in tail position replaces the frame. The callee is a VQL
  // frame (a Stream result, like this frame's) when it is the frame's own
  // `$self`; any other closure may be a vlace one with a Cell result, which the
  // VM returns as a stream (ext.tail-call.cell-result), so a module holding
  // such a row requires that extension. A frame that declares a return type
  // is never replaced: the callee is unknown, so nothing discharges it.
  const bool tail = tailPosition && frameTailEligible_ && !frameReturnType_ &&
                    mode == zigzag::vortex::ClosureCallMode::Explicit;
  const auto selfBinding = varBindings_.find("self");
  const bool appliesSelf = [&] {
    if (!frameSelfSlot_ || selfBinding == varBindings_.end() ||
        selfBinding->second != frameSelfSlot_)
      return false;
    if (const auto *name = std::get_if<std::string>(&invocation.callee.kind))
      return *name == "self";
    const auto *path =
        std::get_if<std::shared_ptr<PathExpression>>(&invocation.callee.kind);
    return path && *path && namesBareVariable(**path) &&
           (*path)->anchor.name == "self";
  }();
  if (tail && !appliesSelf) cellResultTailEmitted_ = true;
  const CellRef apply =
      tail ? emitOp(OpcodeKind::TailApplyClosure, "#TAIL_APPLY_CLOSURE_CALL")
           : emitOp(OpcodeKind::ApplyClosure, "#APPLY_CLOSURE_CALL");
  emitInput(apply, checkedHandle);
  emitInputConstant(apply, static_cast<std::int64_t>(mode));
  emitInput(apply, contextStream);
  emitInputConstant(apply, static_cast<std::int64_t>(actualStreams.size()));
  for (std::size_t index = 0; index < actualStreams.size(); ++index) {
    emitInput(apply, nameCells[index]);
    emitInput(apply, actualStreams[index]);
  }
  if (tail) {
    tailRowEmitted_ = true;
    return {};
  }
  const CellRef result = core_.arena().makeCell();
  emitOutput(apply, result);
  dynamicStreams_.insert(result);
  return {result};
}

std::vector<CellRef> VQLCompiler::compileCall(
    const DefDeclaration &definition, const std::vector<ValueExpr> &arguments,
    std::optional<CellRef> context, bool ufcs, const bool entersActiveCallStack,
    const bool tailPosition) {
  for (const ValueExpr &argument : arguments)
    refuseViewHandleArgument(argument);
  if (context) {
    const std::array<CellRef, 1> contextCell{*context};
    refuseViewHandles(contextCell, "a function call");
  }
  const bool hasVariadic =
      !definition.params.empty() && definition.params.back().isVariadic;
  if (!hasVariadic && arguments.size() > definition.params.size())
    throw QueryRefusal(QueryErrorCategory::Unsupported,
                       "VQL function '" + definition.name +
                           "' received too many arguments");
  std::vector<ClosedFunctorFormalKey> functorTemplates;
  std::vector<StaticFunctorProgram> staticFunctorPrograms;
  std::unordered_set<std::string> staticProgramCaptureNames;
  std::unordered_set<std::string> staticProgramRequiredNames;
  bool unsupportedFunctorArgument = false;
  const auto requiredFunctorFormals =
      frameFunctorFormalIndices_.find(definition.name);
  const std::span<const std::size_t> requiredFormalIndices =
      requiredFunctorFormals == frameFunctorFormalIndices_.end()
          ? std::span<const std::size_t>{}
          : std::span<const std::size_t>{requiredFunctorFormals->second};
  std::size_t functorIndex =
      ufcs && context && definition.params.size() > arguments.size() ? 1 : 0;
  for (const auto &argument : arguments) {
    const bool acceptsFunctor = functorIndex < definition.params.size() &&
                                !definition.params[functorIndex].type &&
                                !definition.params[functorIndex].isLazy &&
                                !definition.params[functorIndex].isVariadic &&
                                std::holds_alternative<std::string>(
                                    definition.params[functorIndex].target);
    const bool isFunctor = acceptsFunctor && isFunctorArgument(argument);
    const bool templateFormal =
        acceptsFunctor && !definition.params[functorIndex].defaultValue;
    const bool requiredFormal =
        std::ranges::binary_search(requiredFormalIndices, functorIndex);
    if (isFunctor) {
      if (templateFormal || requiredFormal) {
        if (const auto borrowed = closedFunctorArgumentSteps(argument)) {
          auto formal = normalizeClosedFunctorTemplate(*borrowed, functorIndex);
          if (formal) {
            functorTemplates.push_back(std::move(*formal));
            ++functorIndex;
            continue;
          }
        }
      }
      auto steps = functorArgument(argument);
      if ((!templateFormal && !requiredFormal) || !steps) {
        unsupportedFunctorArgument = true;
      } else {
        auto formal = normalizeClosedFunctorTemplate(*steps, functorIndex);
        if (formal) {
          functorTemplates.push_back(std::move(*formal));
        } else {
          auto program = normalizeStaticFunctorProgram(
              *steps, functorIndex,
              StaticFunctorProgramLimits{
                  .maxWork = remainingClosedFunctorTemplateWork_});
          if (!program) throw std::invalid_argument(program.error().message);
          if (!*program) {
            unsupportedFunctorArgument = true;
          } else {
            auto programScope = analyzeFrameStaticFunctorScope(
                *(*program)->steps,
                FrameEligibilityLimits{
                    .maxWork = remainingClosedFunctorTemplateWork_});
            if (!programScope) throwEligibilityError(programScope.error());
            if (programScope->refusalReason) {
              unsupportedFunctorArgument = true;
            } else {
              chargeClosedFunctorTemplateWork(programScope->workUnits);
              chargeClosedFunctorTemplateWork((*program)->workUnits);
              const auto applications =
                  frameFunctorApplicationScopes_.find(definition.name);
              const auto shadowedAtEveryUse = [&](const std::string &name) {
                if (applications == frameFunctorApplicationScopes_.end())
                  return true;
                for (const auto &site : applications->second) {
                  if (site.formalIndex != functorIndex) continue;
                  if (!site.visibleNames.contains(name)) return false;
                }
                return true;
              };
              const auto chargeCaptureName = [&](const std::string &name) {
                chargeClosedFunctorTemplateWork(
                    std::max(name.size(), std::size_t{1}));
              };
              for (const auto &alias : (*program)->aliases) {
                if (functorBindings_.contains(alias.name) &&
                    !shadowedAtEveryUse(alias.name))
                  unsupportedFunctorArgument = true;
              }
              const auto addDirectNames = [&](const auto &names) {
                for (const auto &name : names) {
                  if (!shadowedAtEveryUse(name)) {
                    chargeCaptureName(name);
                    staticProgramCaptureNames.insert(name);
                  }
                }
              };
              addDirectNames(programScope->freeCaptureNames);
              for (const auto &name :
                   programScope->requiredDefaultCaptureBindings) {
                if (shadowedAtEveryUse(name)) continue;
                chargeCaptureName(name);
                staticProgramCaptureNames.insert(name);
                chargeCaptureName(name);
                staticProgramRequiredNames.insert(name);
              }
              addDirectNames(
                  programScope->conditionalRequiredDefaultCaptureBindings);
              addDirectNames(
                  programScope->omittedRestRequiredDefaultCaptureBindings);
              for (const auto &callSite : programScope->callSites) {
                const auto callee = definitions_.find(callSite.callee);
                if (callee == definitions_.end()) continue;
                if (!reusableFrameDefinitions_.contains(callSite.callee)) {
                  unsupportedFunctorArgument = true;
                  continue;
                }
                const auto addDependencies = [&](const auto &metadata,
                                                 const bool required) {
                  const auto found = metadata.find(callSite.callee);
                  if (found == metadata.end()) return;
                  for (const auto &name : found->second) {
                    if (callSite.visibleNames.contains(name) ||
                        shadowedAtEveryUse(name))
                      continue;
                    chargeCaptureName(name);
                    staticProgramCaptureNames.insert(name);
                    if (required) {
                      chargeCaptureName(name);
                      staticProgramRequiredNames.insert(name);
                    }
                    if (functorBindings_.contains(name) &&
                        !shadowedAtEveryUse(name))
                      unsupportedFunctorArgument = true;
                  }
                };
                addDependencies(frameFreeCaptureNames_, false);
                addDependencies(frameRequiredDefaultCaptureBindings_, true);
                const auto &parameters = callee->second.params;
                if (parameters.empty() || !parameters.back().isVariadic)
                  continue;
                const std::size_t fixedCount = parameters.size() - 1;
                const bool injectContext =
                    callSite.mayInjectContext &&
                    parameters.size() > callSite.argumentCount;
                const std::size_t suppliedCount =
                    callSite.argumentCount +
                    static_cast<std::size_t>(injectContext);
                if (suppliedCount > fixedCount &&
                    (parameters.back().type ||
                     std::holds_alternative<DestructurePattern>(
                         parameters.back().target)))
                  addDependencies(
                      frameConditionalRequiredDefaultCaptureBindings_, true);
                if (parameters.back().defaultValue &&
                    suppliedCount <= fixedCount)
                  addDependencies(
                      frameOmittedRestRequiredDefaultCaptureBindings_, true);
              }
              staticFunctorPrograms.push_back(std::move(**program));
            }
          }
        }
      }
    }
    ++functorIndex;
  }
  const std::size_t suppliedActualCount =
      arguments.size() +
      static_cast<std::size_t>(ufcs && context &&
                               definition.params.size() > arguments.size());
  for (const std::size_t requiredIndex : requiredFormalIndices) {
    if (requiredIndex >= suppliedActualCount) {
      const auto &parameter = definition.params[requiredIndex];
      const auto defaultSteps =
          parameter.defaultValue
              ? closedTraversalFunctorLiteralSteps(*parameter.defaultValue)
              : std::nullopt;
      auto formal = defaultSteps ? normalizeClosedFunctorTemplate(*defaultSteps,
                                                                  requiredIndex)
                                 : std::nullopt;
      if (formal)
        functorTemplates.push_back(std::move(*formal));
      else if (!parameter.defaultValue ||
               !std::holds_alternative<std::shared_ptr<PathLambda>>(
                   parameter.defaultValue->kind))
        unsupportedFunctorArgument = true;
    }
    // A formal used as a path step can receive either a closed static path
    // template or an ordinary runtime closure handle. Only a supplied path
    // expression that looked static was required to normalize above.
  }
  std::ranges::sort(functorTemplates, {}, &ClosedFunctorFormalKey::formalIndex);
  std::ranges::sort(staticFunctorPrograms, {}, [](const auto &program) {
    return program.key.formalIndex;
  });
  std::vector<std::string> staticProgramCaptures(
      staticProgramCaptureNames.begin(), staticProgramCaptureNames.end());
  std::ranges::sort(staticProgramCaptures);
  std::vector<std::string> requiredStaticProgramCaptures(
      staticProgramRequiredNames.begin(), staticProgramRequiredNames.end());
  std::ranges::sort(requiredStaticProgramCaptures);
  // A lens is syntax the compiler resolves where it is applied; a reusable
  // frame would receive only its handle cell at run time, so a call that is
  // handed a lens is compiled inline.
  if (std::ranges::any_of(arguments, [this](const ValueExpr &argument) {
        if (const auto *name = std::get_if<std::string>(&argument.kind))
          return lensBoundTo(*name).has_value();
        if (const auto *call = std::get_if<std::shared_ptr<FunctionInvocation>>(
                &argument.kind))
          return *call && (*call)->name == "lens" &&
                 !definitions_.contains("lens");
        return false;
      }))
    unsupportedFunctorArgument = true;
  // A shape is syntax the compiler resolves where it is used (Q-SHAPEPRED), so
  // a call handed one is compiled inline, as a lens is, and a parameter used as
  // a shape finds it known. Only a call that is given one pays for this.
  const bool shapeArgument =
      std::ranges::any_of(arguments, [this](const ValueExpr &argument) {
        return argumentNamesShape(argument);
      });
  if (shapeArgument) unsupportedFunctorArgument = true;
  bool hasInlineCapture = false;
  if (const auto captures = frameFreeCaptureNames_.find(definition.name);
      captures != frameFreeCaptureNames_.end()) {
    hasInlineCapture =
        std::ranges::any_of(captures->second, [this](const std::string &name) {
          if (functorBindings_.contains(name)) return true;
          if (lensBoundTo(name)) return true;
          if (const auto stream = streamBindings_.find(name);
              stream != streamBindings_.end()) {
            return std::ranges::any_of(stream->second, [this](CellRef cell) {
              return core_.hasPipeline(cell);
            });
          }
          if (const auto scalar = varBindings_.find(name);
              scalar != varBindings_.end() && scalar->second)
            return core_.hasPipeline(*scalar->second);
          return false;
        });
  }
  if (reusableFrameDefinitions_.contains(definition.name) &&
      !unsupportedFunctorArgument && !hasInlineCapture) {
    if (compilingFrameDefinition_ && activeCalls_.size() > 1 &&
        activeCalls_.back() != compilingFrameDefinitionName_ &&
        std::ranges::contains(activeCalls_, definition.name))
      throw std::invalid_argument(
          "recursive cycle crosses an inline-only definition: " +
          definition.name);
    return compileReusableFrameCall(
        definition, arguments, context, ufcs, std::move(functorTemplates),
        std::move(staticFunctorPrograms), std::move(staticProgramCaptures),
        std::move(requiredStaticProgramCaptures), tailPosition);
  }
  if (entersActiveCallStack &&
      std::ranges::contains(activeCalls_, definition.name))
    throw std::invalid_argument(
        shapeArgument
            ? "recursive definition '" + definition.name +
                  "' cannot take a shape argument: a shape is resolved while "
                  "the query is compiled, which a recursive call frame cannot "
                  "do"
            : "recursive compiled call requires a VM frame: " +
                  definition.name);

  auto savedVariables     = varBindings_;
  auto savedStreams       = streamBindings_;
  auto savedFunctors      = functorBindings_;
  const auto savedContext = ambientContext_;
  bool callActivated      = false;
  const RestoreScope restore{[&] {
    varBindings_     = std::move(savedVariables);
    streamBindings_  = std::move(savedStreams);
    functorBindings_ = std::move(savedFunctors);
    ambientContext_  = savedContext;
    if (callActivated) activeCalls_.pop_back();
  }};

  // Arguments belong to the caller's lexical scope. Evaluate every operand
  // before introducing any parameter binding or executing the body.
  std::vector<std::vector<CellRef>> values;
  std::vector<std::optional<std::vector<PathStep>>> functors;
  if (ufcs && context && definition.params.size() > arguments.size()) {
    values.push_back({*context});
    functors.push_back(std::nullopt);
  }
  for (const auto &argument : arguments) {
    const auto index = values.size();
    std::optional<std::vector<PathStep>> functor;
    if (index < definition.params.size()) {
      const auto &parameter = definition.params[index];
      if (!parameter.type && !parameter.isVariadic &&
          std::holds_alternative<std::string>(parameter.target))
        functor = functorArgument(argument);
    }
    const ShapeUseScope passesOn{*this, namesBareVariable(argument),
                                 "an argument of a call"};
    const auto argumentContext =
        context.has_value() ? context : ambientContext_;
    values.push_back(functor ? std::vector<CellRef>{}
                             : compileArgument(argument, argumentContext));
    functors.push_back(std::move(functor));
  }
  ambientContext_ = context;
  if (entersActiveCallStack) {
    activeCalls_.push_back(definition.name);
    callActivated = true;
  }

  const auto clear =
      emitOp(OpcodeKind::ClearCellRefs, "#CALL_CLEAR " + definition.name);
  const CellRef guardScope =
      openGuardScope("#CALL_GUARD_SCOPE " + definition.name);
  const CellRef filterExit =
      mintOpcode(OpcodeKind::Nop, "#PARAM_FILTER_CLEANUP " + definition.name);
  const auto end  = mintOpcode(OpcodeKind::Nop, "#CALL_END " + definition.name);
  const auto bind = [&](const std::string &name, std::vector<CellRef> cells) {
    functorBindings_.erase(name);
    streamBindings_[name] = cells;
    varBindings_[name] =
        cells.empty() ? std::nullopt : std::optional{cells.front()};
  };
  const auto check = [&](const TypeExpr &type,
                         const std::vector<CellRef> &subjects,
                         const bool bindCaptures,
                         const PreparedContractValidator &prepared,
                         const std::string &diagnostic) {
    const CellRef matched = emitContractMatch(type, subjects, bindCaptures);
    const auto branch = emitOp(OpcodeKind::BranchFalseCell, "#PARAM_FILTER");
    emitInput(branch, matched);
    emitInput(branch, filterExit);
    pushContractGuard(prepared, diagnostic, "#PARAM_GUARD");
  };

  std::size_t argumentIndex = 0;
  for (std::size_t parameterIndex = 0;
       parameterIndex < definition.params.size(); ++parameterIndex) {
    const auto &parameter = definition.params[parameterIndex];
    if (!parameter.isVariadic && argumentIndex < functors.size() &&
        functors[argumentIndex]) {
      const auto &name       = std::get<std::string>(parameter.target);
      functorBindings_[name] = *functors[argumentIndex++];
      varBindings_.erase(name);
      streamBindings_.erase(name);
      continue;
    }
    std::vector<CellRef> cells;
    if (parameter.isVariadic) {
      std::vector<std::vector<CellRef>> restGroups;
      while (argumentIndex < values.size()) {
        restGroups.push_back(values[argumentIndex]);
        ++argumentIndex;
      }
      const bool omitted = restGroups.empty();
      if (omitted && parameter.defaultValue)
        restGroups.push_back(compileArgument(
            *parameter.defaultValue,
            ambientContext_.has_value() ? ambientContext_ : context));
      std::string diagnostic =
          definition.name + " parameter " + std::to_string(parameterIndex + 1);
      if (const auto *name = std::get_if<std::string>(&parameter.target))
        diagnostic += " ($" + *name + ")";
      else if (std::holds_alternative<DestructurePattern>(parameter.target))
        diagnostic += "destructure";
      else
        diagnostic += "context";
      if ((parameter.type ||
           std::holds_alternative<DestructurePattern>(parameter.target)) &&
          diagnostic.size() > vm_.guardLimits().maxDiagnosticBytes)
        throw QueryRefusal(
            QueryErrorCategory::Budget,
            "parameter guard diagnostic exceeds the configured text budget");
      std::optional<TypeExpr> restShape;
      if (const auto *pattern =
              std::get_if<DestructurePattern>(&parameter.target))
        restShape.emplace(TypeExpr{
            .unionType =
                UnionType{.members = {PrimaryType{
                              .kind = ShapeType{.pattern = *pattern}}}}});
      for (const auto &group : restGroups) {
        if (parameter.type) {
          const auto prepared =
              prepareContractValidator(*parameter.type, group);
          check(*parameter.type, group, false, prepared, diagnostic);
        }
        if (restShape) {
          const auto prepared = prepareContractValidator(*restShape, group);
          check(*restShape, group, false, prepared, diagnostic);
        }
        cells.insert(cells.end(), group.begin(), group.end());
      }
    } else {
      if (argumentIndex < values.size())
        cells = values[argumentIndex++];
      else if (parameter.defaultValue) {
        cells = compileArgument(*parameter.defaultValue,
                                ambientContext_.has_value() ? ambientContext_
                                                            : context);
      }
    }
    std::optional<PreparedContractValidator> typePrepared;
    std::optional<PreparedContractValidator> destructurePrepared;
    std::optional<TypeExpr> destructureType;
    std::string diagnostic = definition.name + " parameter ";
    diagnostic += std::to_string(parameterIndex + 1);
    if (const auto *name = std::get_if<std::string>(&parameter.target))
      diagnostic += " ($" + *name + ")";
    else if (std::holds_alternative<DestructurePattern>(parameter.target))
      diagnostic += "destructure";
    else
      diagnostic += "context";
    if (!parameter.isVariadic &&
        (parameter.type ||
         std::holds_alternative<DestructurePattern>(parameter.target))) {
      if (diagnostic.size() > vm_.guardLimits().maxDiagnosticBytes)
        throw QueryRefusal(
            QueryErrorCategory::Budget,
            "parameter guard diagnostic exceeds the configured text budget");
      if (parameter.type)
        typePrepared = prepareContractValidator(*parameter.type, cells);
      if (parameter.type)
        check(*parameter.type, cells, true, *typePrepared, diagnostic);
      if (const auto *pattern =
              std::get_if<DestructurePattern>(&parameter.target)) {
        destructureType.emplace(TypeExpr{
            .unionType =
                UnionType{.members = {PrimaryType{
                              .kind = ShapeType{.pattern = *pattern}}}}});
        destructurePrepared = prepareContractValidator(*destructureType, cells);
      }
    }
    if (!parameter.isVariadic &&
        std::holds_alternative<DestructurePattern>(parameter.target)) {
      if (destructureType && destructurePrepared)
        check(*destructureType, cells, true, *destructurePrepared, diagnostic);
    } else if (parameter.isVariadic &&
               std::holds_alternative<DestructurePattern>(parameter.target)) {
      // Rest shape checks are per original argument group and publish no
      // captures into the callee's lexical scope.
    } else if (const auto *name = std::get_if<std::string>(&parameter.target)) {
      bind(*name, std::move(cells));
    } else {
      bind(".", std::move(cells));
      const auto &contextCells = streamBindings_.at(".");
      if (contextCells.empty()) {
        ambientContext_.reset();
      } else if (contextCells.size() == 1) {
        ambientContext_ = contextCells.front();
      } else {
        const CellRef contextStream = emitStreamClear();
        emitAppendStream(contextStream, contextCells);
        ambientContext_ = contextStream;
      }
    }
    if (parameter.isVariadic) break;
  }

  std::vector<CellRef> bodyResults;
  if (const auto *value =
          std::get_if<std::shared_ptr<ValueExpr>>(&definition.body)) {
    const ShapeUseScope bodyUse{
        *this, false,
        "a definition's result (only a definition whose whole body is a "
        "shape, a parameter or a call of one is followed)"};
    bodyResults = compileArgument(
        **value, ambientContext_.has_value() ? ambientContext_ : context);
  } else {
    const auto &body = *std::get<std::shared_ptr<ScriptBody>>(definition.body);
    for (const auto &statement : body.statements) {
      lastResultCells_.clear();
      if (const auto *block = std::get_if<ExecutionBlock>(&statement))
        compileExecutionBlock(*block);
      else if (const auto *path = std::get_if<PathExpression>(&statement))
        compilePathExpression(*path, context.value_or(core_.home()));
      else if (const auto *weave = std::get_if<WeaveStatement>(&statement)) {
        compileExecutionBlock(
            ExecutionBlock{.action = ActionClause{.clause = weave->effect}});
      } else
        throw std::invalid_argument(
            "compiled definition body requires a supported block");
      bodyResults = lastResultCells_;
    }
  }
  if (definition.returnType) {
    emitRequiredContractMatch(*definition.returnType, bodyResults,
                              definition.name);
  }
  std::vector<CellRef> results;
  const auto copy =
      emitOp(OpcodeKind::CopyCellRefs, "#CALL_RESULTS " + definition.name);
  for (const auto result : bodyResults) {
    const auto slot = core_.arena().makeCell();
    emitInput(copy, result);
    emitOutput(copy, slot);
    emitOutput(clear, slot);
    if (dynamicStreams_.contains(result)) dynamicStreams_.insert(slot);
    results.push_back(slot);
  }
  lastResultCells_ = results;
  closeGuardScope(guardScope, "#CALL_GUARD_SCOPE_CLOSE " + definition.name);
  const CellRef skipFilterCleanup =
      emitOp(OpcodeKind::BranchFalseCell, "#CALL_SKIP_FILTER_CLEANUP");
  emitInputConstant(skipFilterCleanup, false);
  emitInput(skipFilterCleanup, end);
  appendOpcode(filterExit);
  closeGuardScope(guardScope,
                  "#CALL_FILTER_GUARD_SCOPE_CLOSE " + definition.name);
  appendOpcode(end);
  return results;
}

std::optional<VQLCompiler::ClosedFunctorFormalKey>
VQLCompiler::normalizeClosedFunctorTemplate(
    const std::span<const PathStep> steps, const std::size_t formalIndex) {
  if (steps.empty()) return std::nullopt;
  std::size_t work   = 1;
  const auto addWork = [&work](const std::size_t amount) {
    if (amount > std::numeric_limits<std::size_t>::max() - work)
      work = std::numeric_limits<std::size_t>::max();
    else
      work += amount;
  };
  for (const auto &step : steps) {
    const auto *dimension = std::get_if<SignedDimensionStep>(&step.selector);
    if (!dimension || !isClosedTraversalFunctorStep(step)) return std::nullopt;
    addWork(closedFunctorStepModifierWork);
    addWork(dimension->dimName.size());
    if (step.rangeClamp)
      addWork(closedFunctorClampWork(step.rangeClamp->end.has_value()));
    for (const auto &predicate : step.predicates) {
      if (!closedLiteralPredicateView(predicate)) return std::nullopt;
      const auto predicateWork = closedFunctorPredicateWork(predicate);
      if (predicateWork == std::numeric_limits<std::size_t>::max())
        throw QueryRefusal(
            QueryErrorCategory::Budget,
            "compiled VQL closed functor template work budget exhausted");
      addWork(predicateWork);
    }
  }
  if (steps.size() > std::numeric_limits<std::size_t>::max() - work)
    work = std::numeric_limits<std::size_t>::max();
  else
    work += steps.size();
  chargeClosedFunctorTemplateWork(work);

  ClosedFunctorFormalKey formal{.formalIndex = formalIndex};
  formal.steps.reserve(steps.size());
  for (const auto &step : steps) {
    const auto &dimension = std::get<SignedDimensionStep>(step.selector);
    ClosedFunctorStepKey stepKey{
        .dimName     = dimension.dimName,
        .direction   = dimension.direction,
        .isBidir     = dimension.isBidir,
        .derefMaster = step.derefMaster,
        .rangeClamp  = step.rangeClamp ? std::optional{ClosedFunctorClampKey{
                                             .start = step.rangeClamp->start,
                                             .end   = step.rangeClamp->end}}
                                       : std::nullopt};
    stepKey.predicates.reserve(step.predicates.size());
    for (const auto &predicate : step.predicates) {
      const auto view = closedLiteralPredicateView(predicate);
      if (!view)
        throw std::logic_error(
            "closed traversal predicate changed after validation");
      ClosedFunctorPredicateKey predicateKey;
      predicateKey.terms.reserve(view->terms.size());
      for (const auto &term : view->terms) {
        ClosedFunctorPredicateTermKey termKey;
        termKey.factors.reserve(term.factors.size());
        for (const auto &factor : term.factors) {
          const auto comparison = closedLiteralComparisonView(factor);
          if (!comparison)
            throw std::logic_error(
                "closed traversal factor changed after validation");
          auto literal = std::visit(
              [](const auto &value) -> ClosedFunctorPredicateLiteral {
                using T = std::decay_t<decltype(value)>;
                if constexpr (std::is_same_v<T, double>)
                  return scalarValue(value).bits;
                else
                  return value;
              },
              comparison->literal.get().value);
          termKey.factors.push_back(ClosedFunctorPredicateFactorKey{
              .negated       = comparison->negated,
              .op            = comparison->op,
              .literalOnLeft = comparison->literalOnLeft,
              .literal       = std::move(literal)});
        }
        predicateKey.terms.push_back(std::move(termKey));
      }
      stepKey.predicates.push_back(std::move(predicateKey));
    }
    formal.steps.push_back(std::move(stepKey));
  }
  return formal;
}

CellRef
VQLCompiler::normalizeFrameStream(const std::span<const CellRef> cells) {
  const CellRef stream = emitStreamClear();
  emitAppendStream(stream, cells);
  return stream;
}

void VQLCompiler::finalizeNativeFrame(
    const CellRef descriptor, FrameDescriptorSpec &spec,
    const std::optional<FrameDefinitionKey> definitionKey) {
  std::unordered_set<CellRef> localSet(spec.locals.begin(), spec.locals.end());
  std::vector<CellRef> mutableSlots(frameMutableSlots_.begin(),
                                    frameMutableSlots_.end());
  std::ranges::sort(mutableSlots);
  for (const auto output : mutableSlots) {
    if (core_.arena().contains(output) && !vm_.getOpcodeKind(output) &&
        localSet.insert(output).second) {
      if (core_.hasPipeline(output))
        throw std::invalid_argument(
            "reusable frame body produced a pipelined local slot");
      spec.locals.push_back(output);
    }
  }
  std::size_t recordCount = 1;
  const auto addRecords   = [this, &recordCount](const std::size_t count) {
    if (recordCount > remainingFrameDescriptorRecords_ ||
        count > remainingFrameDescriptorRecords_ - recordCount)
      throw QueryRefusal(
          QueryErrorCategory::Budget,
          "compiled VQL frame descriptor record budget exhausted");
    recordCount += count;
  };
  addRecords(spec.locals.size());
  addRecords(spec.argumentPorts.size());
  addRecords(spec.resultPorts.size());
  remainingFrameDescriptorRecords_ -= recordCount;
  spec.entry           = entryOp_;
  auto definitionState = frameDefinitions_.end();
  if (definitionKey) {
    chargeClosedFunctorTemplateWork(
        closedFunctorTemplateWork(definitionKey->functorTemplates));
    definitionState = frameDefinitions_.find(*definitionKey);
    if (definitionState == frameDefinitions_.end())
      throw std::invalid_argument("missing finalized frame definition");
  }
  const auto finalized = vm_.finalizeFrameDescriptor(descriptor, spec);
  if (!finalized) throw std::invalid_argument(finalized.error().message);
  if (definitionKey) {
    auto &state    = definitionState->second;
    state.entry    = entryOp_;
    state.compiled = true;
    state.queued   = false;
  }
}

CellRef VQLCompiler::emitNativeFrameReturn(const CellRef descriptor,
                                           const std::string_view label) {
  const CellRef opcode = mintOpcode(OpcodeKind::ReturnFrame, label);
  emitInput(opcode, descriptor);
  return opcode;
}

VQLCompiler::PreparedContractValidator
VQLCompiler::prepareContractValidator(const TypeExpr &type,
                                      const std::span<const CellRef> subjects) {
  validateContractAliases(type);
  struct FrozenInput {
    std::string name;
    std::vector<CellRef> cells;
    bool hasPort{true};
    std::optional<CellRef> slot;
  };

  std::vector<std::string> names;
  names.reserve(streamBindings_.size() + varBindings_.size());
  for (const auto &[name, _] : streamBindings_)
    if (name != ".") names.push_back(name);
  for (const auto &[name, _] : varBindings_)
    if (name != "." && !streamBindings_.contains(name)) names.push_back(name);
  std::ranges::sort(names);

  const auto frozenFunctors = functorBindings_;
  std::vector<FrozenInput> frozen;
  frozen.reserve(names.size());
  for (const auto &name : names) {
    if (const auto stream = streamBindings_.find(name);
        stream != streamBindings_.end()) {
      frozen.push_back({name, stream->second, true, std::nullopt});
      continue;
    }
    const auto variable = varBindings_.find(name);
    if (variable == varBindings_.end() || !variable->second) {
      frozen.push_back({name, {}, false, std::nullopt});
      continue;
    }
    frozen.push_back({name, {*variable->second}, true, std::nullopt});
  }

  const auto reserved = vm_.reserveFrameDescriptor();
  if (!reserved) throw std::invalid_argument(reserved.error().message);
  const CellRef descriptor = *reserved;
  FrameDescriptorSpec spec;
  const CellRef contextSlot = core_.arena().makeCell();
  const CellRef subjectSlot = core_.arena().makeCell();
  spec.locals               = {contextSlot, subjectSlot};
  spec.argumentPorts.emplace_back(contextSlot, FramePortKind::Stream);
  spec.argumentPorts.emplace_back(subjectSlot, FramePortKind::Stream);
  for (auto &input : frozen) {
    if (!input.hasPort) {
      continue;
    }
    const CellRef slot = core_.arena().makeCell();
    spec.locals.push_back(slot);
    spec.argumentPorts.emplace_back(slot, FramePortKind::Stream);
    input.slot = slot;
  }
  const auto internalId = nextContractValidatorId_++;

  {
    IsolatedCompileState isolated(*this);
    const std::size_t graphBegin = allOps_.size();
    compilingFrameDefinition_    = true;
    compilingFrameDefinitionName_ =
        "#contract-validator-" + std::to_string(internalId);
    activeCalls_.push_back(compilingFrameDefinitionName_);
    streamBindings_["."] = {contextSlot};
    varBindings_["."]    = contextSlot;
    ambientContext_      = contextSlot;
    dynamicStreams_.insert(contextSlot);
    dynamicStreams_.insert(subjectSlot);
    for (std::size_t index = 0; index < frozen.size(); ++index) {
      const auto &input = frozen[index];
      if (!input.slot) {
        varBindings_[input.name] = std::nullopt;
        continue;
      }
      const CellRef slot          = *input.slot;
      streamBindings_[input.name] = {slot};
      varBindings_[input.name]    = slot;
      dynamicStreams_.insert(slot);
    }
    functorBindings_           = frozenFunctors;
    const CellRef returnOpcode = emitNativeFrameReturn(
        descriptor, "#RETURN_CONTRACT_VALIDATOR " + std::to_string(internalId));
    const CellRef matched = emitContractGraphMatch(
        type, std::span{&subjectSlot, std::size_t{1}}, false);
    spec.resultPorts.emplace_back(matched, FramePortKind::Cell);
    appendOpcode(returnOpcode);

    std::unordered_set<CellRef> referencedInputs;
    for (std::size_t index = graphBegin; index < allOps_.size(); ++index) {
      for (const CellRef input : core_.inputsOf(allOps_[index]))
        referencedInputs.insert(input);
    }
    std::unordered_set<CellRef> unusedSlots;
    for (auto &input : frozen) {
      if (!input.slot || referencedInputs.contains(*input.slot)) continue;
      unusedSlots.insert(*input.slot);
      input.slot.reset();
    }
    std::erase_if(spec.argumentPorts, [&](const auto &port) {
      return unusedSlots.contains(port.slot);
    });
    std::erase_if(spec.locals, [&](const CellRef slot) {
      return unusedSlots.contains(slot);
    });
    if ((ambientContext_ && core_.hasPipeline(*ambientContext_)) ||
        std::ranges::any_of(
            subjects,
            [this](const CellRef cell) { return core_.hasPipeline(cell); }) ||
        std::ranges::any_of(frozen, [this](const FrozenInput &input) {
          return input.slot &&
                 std::ranges::any_of(input.cells, [this](const CellRef cell) {
                   return core_.hasPipeline(cell);
                 });
        }))
      throw std::invalid_argument(
          "mutation guards cannot freeze pipelined contract inputs");
    finalizeNativeFrame(descriptor, spec);
  }

  const CellRef contextStream =
      ambientContext_
          ? normalizeFrameStream(std::span{&*ambientContext_, std::size_t{1}})
          : normalizeFrameStream(std::span<const CellRef>{});
  const CellRef subjectStream = normalizeFrameStream(subjects);
  PreparedContractValidator prepared{.descriptor = descriptor,
                                     .id         = internalId};
  prepared.frozenStreams.reserve(frozen.size() + 2);
  prepared.frozenStreams.push_back(contextStream);
  prepared.frozenStreams.push_back(subjectStream);
  for (const auto &input : frozen)
    if (input.slot)
      prepared.frozenStreams.push_back(normalizeFrameStream(input.cells));
  return prepared;
}

CellRef VQLCompiler::invokeContractValidator(
    const PreparedContractValidator &prepared) {
  const CellRef invoke =
      emitOp(OpcodeKind::InvokeFrame,
             "#INVOKE_CONTRACT_VALIDATOR " + std::to_string(prepared.id));
  emitInput(invoke, prepared.descriptor);
  for (const CellRef stream : prepared.frozenStreams) emitInput(invoke, stream);
  const CellRef result = core_.arena().makeCell();
  emitOutput(invoke, result);
  return result;
}

CellRef
VQLCompiler::compileContractValidator(const TypeExpr &type,
                                      const std::span<const CellRef> subjects) {
  return invokeContractValidator(prepareContractValidator(type, subjects));
}

std::vector<CellRef> VQLCompiler::compileReusableFrameCall(
    const DefDeclaration &definition, const std::vector<ValueExpr> &arguments,
    const std::optional<CellRef> context, const bool ufcs,
    std::vector<ClosedFunctorFormalKey> functorTemplates,
    std::vector<StaticFunctorProgram> staticFunctorPrograms,
    std::vector<std::string> extraCaptureNames,
    std::vector<std::string> requiredProgramCaptureNames,
    const bool tailPosition) {
  const auto callerCaptureCells = [this](const std::string &name) {
    // A def has no closure of its own to name: its free `$self` is the
    // caller's, and a caller with none has nothing to give it.
    refuseUnboundSelf(name);
    if (const auto found = streamBindings_.find(name);
        found != streamBindings_.end())
      return found->second;
    if (const auto found = varBindings_.find(name);
        found != varBindings_.end() && found->second)
      return std::vector<CellRef>{*found->second};
    return std::vector<CellRef>{};
  };
  const bool hasVariadicRest =
      !definition.params.empty() && definition.params.back().isVariadic;
  const bool typedRest =
      hasVariadicRest && definition.params.back().type != nullptr;
  const bool injectContext =
      ufcs && context && definition.params.size() > arguments.size();
  const std::size_t fixedParameterCount =
      definition.params.size() - static_cast<std::size_t>(hasVariadicRest);
  const std::size_t suppliedActualCount =
      arguments.size() + static_cast<std::size_t>(injectContext);
  std::size_t staticFunctorProgramWork = 0;
  for (const auto &program : staticFunctorPrograms) {
    if (program.workUnits >
        std::numeric_limits<std::size_t>::max() - staticFunctorProgramWork)
      staticFunctorProgramWork = std::numeric_limits<std::size_t>::max();
    else
      staticFunctorProgramWork += program.workUnits;
  }
  std::size_t captureNameWork = 0;
  for (const auto &name : extraCaptureNames) {
    const auto amount = std::max(name.size(), std::size_t{1});
    if (amount > std::numeric_limits<std::size_t>::max() - captureNameWork)
      captureNameWork = std::numeric_limits<std::size_t>::max();
    else
      captureNameWork += amount;
  }
  for (const auto &name : requiredProgramCaptureNames) {
    const auto amount = std::max(name.size(), std::size_t{1});
    if (amount > std::numeric_limits<std::size_t>::max() - captureNameWork)
      captureNameWork = std::numeric_limits<std::size_t>::max();
    else
      captureNameWork += amount;
  }
  const auto baseCaptures = frameFreeCaptureNames_.find(definition.name);
  if (baseCaptures != frameFreeCaptureNames_.end()) {
    for (const auto &name : baseCaptures->second) {
      const auto amount = std::max(name.size(), std::size_t{1});
      if (amount > std::numeric_limits<std::size_t>::max() - captureNameWork)
        captureNameWork = std::numeric_limits<std::size_t>::max();
      else
        captureNameWork += amount;
    }
  }
  chargeClosedFunctorTemplateWork(staticFunctorProgramWork);
  chargeClosedFunctorTemplateWork(captureNameWork);
  std::vector<StaticFunctorProgramKey> staticFunctorProgramKeys;
  staticFunctorProgramKeys.reserve(staticFunctorPrograms.size());
  for (const auto &program : staticFunctorPrograms)
    staticFunctorProgramKeys.push_back(program.key);
  std::ranges::sort(staticFunctorProgramKeys, {},
                    &StaticFunctorProgramKey::formalIndex);
  std::vector<std::string> allCaptureNames;
  if (baseCaptures != frameFreeCaptureNames_.end())
    allCaptureNames = baseCaptures->second;
  allCaptureNames.insert(allCaptureNames.end(), extraCaptureNames.begin(),
                         extraCaptureNames.end());
  std::ranges::sort(allCaptureNames);
  allCaptureNames.erase(
      std::unique(allCaptureNames.begin(), allCaptureNames.end()),
      allCaptureNames.end());
  const auto *restPattern =
      hasVariadicRest
          ? std::get_if<DestructurePattern>(&definition.params.back().target)
          : nullptr;
  const bool groupedRest = typedRest || restPattern != nullptr;
  const std::size_t restGroupCount =
      groupedRest && suppliedActualCount > fixedParameterCount
          ? suppliedActualCount - fixedParameterCount
          : 0;
  const VQLCompiler::FrameDefinitionKey key{
      .name = definition.name,
      .restGroupCount =
          groupedRest ? std::optional{restGroupCount} : std::nullopt,
      .functorTemplates      = std::move(functorTemplates),
      .staticFunctorPrograms = std::move(staticFunctorProgramKeys)};

  chargeClosedFunctorTemplateWork(
      closedFunctorTemplateWork(key.functorTemplates));
  const auto limits              = vm_.frameLimits();
  const std::size_t captureCount = allCaptureNames.size();
  const std::size_t defaultCount =
      static_cast<std::size_t>(std::ranges::count_if(
          definition.params, [](const LambdaParam &parameter) {
            return parameter.defaultValue != nullptr;
          }));
  const std::size_t inputParameterCount =
      groupedRest ? fixedParameterCount : definition.params.size();
  std::size_t locals                      = 2;
  std::size_t argumentPortCount           = 1;
  const std::size_t descriptorRecordLimit = limits.maxDescriptorRecords;
  if (!addFrameCount(locals, captureCount, limits.maxLocalsPerFrame) ||
      !addFrameCount(locals, definition.params.size(),
                     limits.maxLocalsPerFrame) ||
      !addFrameCount(locals, defaultCount, limits.maxLocalsPerFrame) ||
      !addFrameCount(locals, groupedRest ? restGroupCount : 0,
                     limits.maxLocalsPerFrame) ||
      !addFrameCount(argumentPortCount, captureCount, descriptorRecordLimit) ||
      !addFrameCount(argumentPortCount, inputParameterCount,
                     descriptorRecordLimit) ||
      !addFrameCount(argumentPortCount, defaultCount, descriptorRecordLimit) ||
      !addFrameCount(argumentPortCount, groupedRest ? restGroupCount : 0,
                     descriptorRecordLimit) ||
      !frameDescriptorCountsFit(limits, locals, argumentPortCount, 1))
    throw std::invalid_argument(
        "native frame exceeds configured local or descriptor-port limits");

  std::optional<std::size_t> functorVariantOrdinal;
  std::optional<CellRef> frameDescriptor;
  {
    chargeClosedFunctorTemplateWork(
        closedFunctorTemplateWork(key.functorTemplates));
    auto state = frameDefinitions_.find(key);
    if (state == frameDefinitions_.end()) {
      if (frameDefinitions_.size() >= maxNamedFrameVariants_)
        throw QueryRefusal(QueryErrorCategory::Budget,
                           "named frame variant budget exhausted for " +
                               definition.name);
      const auto templateCopyWork =
          closedFunctorTemplateWork(key.functorTemplates);
      chargeClosedFunctorTemplateWork(templateCopyWork);
      chargeClosedFunctorTemplateWork(templateCopyWork);
      chargeClosedFunctorTemplateWork(templateCopyWork);
      chargeClosedFunctorTemplateWork(staticFunctorProgramWork);
      chargeClosedFunctorTemplateWork(staticFunctorProgramWork);
      chargeClosedFunctorTemplateWork(captureNameWork);
      std::vector<ClosedFunctorFormalKey> stateTemplates = key.functorTemplates;
      std::vector<StaticFunctorProgram> statePrograms = staticFunctorPrograms;
      std::vector<std::string> stateExtraCaptures     = extraCaptureNames;
      std::size_t requiredCaptureCopyWork             = 0;
      for (const auto &name : requiredProgramCaptureNames) {
        const auto amount = std::max(name.size(), std::size_t{1});
        if (amount >
            std::numeric_limits<std::size_t>::max() - requiredCaptureCopyWork)
          requiredCaptureCopyWork = std::numeric_limits<std::size_t>::max();
        else
          requiredCaptureCopyWork += amount;
      }
      chargeClosedFunctorTemplateWork(requiredCaptureCopyWork);
      std::vector<std::string> stateRequiredCaptures =
          requiredProgramCaptureNames;
      const auto reserved = vm_.reserveFrameDescriptor();
      if (!reserved) throw std::invalid_argument(reserved.error().message);
      if (!key.functorTemplates.empty() || !key.staticFunctorPrograms.empty()) {
        if (nextFunctorVariantOrdinal_ ==
            std::numeric_limits<std::size_t>::max())
          throw std::invalid_argument(
              "compiled VQL functor variant ordinal exhausted");
        functorVariantOrdinal = nextFunctorVariantOrdinal_++;
      }
      FrameDefinitionState newState{
          .descriptor            = *reserved,
          .functorTemplates      = std::move(stateTemplates),
          .staticFunctorPrograms = std::move(statePrograms),
          .extraCaptureNames     = std::move(stateExtraCaptures),
          .requiredCaptureNames  = std::move(stateRequiredCaptures),
          .functorVariantOrdinal = functorVariantOrdinal,
          .queued                = true};
      state = frameDefinitions_.emplace(key, std::move(newState)).first;
      pendingFrameDefinitions_.push_back(key);
    } else {
      functorVariantOrdinal = state->second.functorVariantOrdinal;
      if (state->second.extraCaptureNames != extraCaptureNames ||
          state->second.requiredCaptureNames != requiredProgramCaptureNames)
        throw std::invalid_argument(
            "static functor variant changed its capture contract");
      if (!state->second.queued && !state->second.compiled) {
        chargeClosedFunctorTemplateWork(
            closedFunctorTemplateWork(key.functorTemplates));
        chargeClosedFunctorTemplateWork(staticFunctorProgramWork);
        state->second.queued = true;
        pendingFrameDefinitions_.push_back(key);
      }
    }
    if (!functorVariantOrdinal)
      functorVariantOrdinal = state->second.functorVariantOrdinal;
    frameDescriptor = state->second.descriptor;
  }
  const CellRef descriptor = frameDescriptor.value();
  const auto functorSuffix =
      functorVariantOrdinal
          ? "<functor=" + std::to_string(*functorVariantOrdinal) + ">"
          : std::string{};

  std::vector<std::vector<CellRef>> actuals;
  if (injectContext) actuals.push_back({*context});
  std::size_t actualFormalIndex = static_cast<std::size_t>(injectContext);
  for (const auto &argument : arguments) {
    const auto functor =
        std::ranges::lower_bound(key.functorTemplates, actualFormalIndex, {},
                                 &ClosedFunctorFormalKey::formalIndex);
    const auto program =
        std::ranges::lower_bound(key.staticFunctorPrograms, actualFormalIndex,
                                 {}, &StaticFunctorProgramKey::formalIndex);
    if ((functor != key.functorTemplates.end() &&
         functor->formalIndex == actualFormalIndex) ||
        (program != key.staticFunctorPrograms.end() &&
         program->formalIndex == actualFormalIndex))
      actuals.emplace_back();
    else
      actuals.push_back(compileArgument(argument, context));
    ++actualFormalIndex;
  }

  std::vector<std::vector<CellRef>> typedRestGroups;
  if (hasVariadicRest) {
    if (groupedRest) {
      for (std::size_t index = fixedParameterCount; index < actuals.size();
           ++index)
        typedRestGroups.push_back(std::move(actuals[index]));
      actuals.resize(fixedParameterCount);
    } else {
      std::vector<CellRef> restCells;
      for (std::size_t index = fixedParameterCount; index < actuals.size();
           ++index) {
        const auto &actual = actuals[index];
        restCells.insert(restCells.end(), actual.begin(), actual.end());
      }
      actuals.resize(definition.params.size());
      actuals.back() = std::move(restCells);
    }
  }

  std::vector<std::string> requiredNames;
  if (const auto required =
          frameRequiredDefaultCaptureBindings_.find(definition.name);
      required != frameRequiredDefaultCaptureBindings_.end())
    requiredNames.insert(requiredNames.end(), required->second.begin(),
                         required->second.end());
  if (key.restGroupCount && *key.restGroupCount > 0) {
    if (const auto conditional =
            frameConditionalRequiredDefaultCaptureBindings_.find(
                definition.name);
        conditional != frameConditionalRequiredDefaultCaptureBindings_.end())
      requiredNames.insert(requiredNames.end(), conditional->second.begin(),
                           conditional->second.end());
  }
  if (hasVariadicRest && suppliedActualCount <= fixedParameterCount) {
    if (const auto omitted =
            frameOmittedRestRequiredDefaultCaptureBindings_.find(
                definition.name);
        omitted != frameOmittedRestRequiredDefaultCaptureBindings_.end())
      requiredNames.insert(requiredNames.end(), omitted->second.begin(),
                           omitted->second.end());
  }
  requiredNames.insert(requiredNames.end(), requiredProgramCaptureNames.begin(),
                       requiredProgramCaptureNames.end());
  if (const auto state = frameDefinitions_.find(key);
      state != frameDefinitions_.end())
    requiredNames.insert(requiredNames.end(),
                         state->second.requiredCaptureNames.begin(),
                         state->second.requiredCaptureNames.end());
  std::ranges::sort(requiredNames);
  requiredNames.erase(std::unique(requiredNames.begin(), requiredNames.end()),
                      requiredNames.end());
  for (const auto &name : requiredNames) {
    if (functorBindings_.contains(name))
      throw std::invalid_argument("contract default $" + name +
                                  " cannot capture a path functor");
    if (const auto stream = streamBindings_.find(name);
        stream != streamBindings_.end()) {
      if (stream->second.size() > 1)
        throw std::invalid_argument("contract default $" + name +
                                    " must resolve to at most one cell");
      if (!stream->second.empty() && core_.hasPipeline(stream->second.front()))
        throw std::invalid_argument(
            "contract default aliases cannot depend on parameter pipelines");
      continue;
    }
    if (const auto scalar = varBindings_.find(name);
        scalar != varBindings_.end() && scalar->second) {
      if (core_.hasPipeline(*scalar->second))
        throw std::invalid_argument(
            "contract default aliases cannot depend on parameter pipelines");
      continue;
    }
    throw std::invalid_argument("contract default $" + name +
                                " has no prior lexical binding");
  }

  std::vector<std::vector<CellRef>> capturedValues;
  capturedValues.reserve(allCaptureNames.size());
  for (const auto &name : allCaptureNames)
    capturedValues.push_back(callerCaptureCells(name));

  const CellRef contextStream =
      context ? normalizeFrameStream(std::span{&*context, std::size_t{1}})
              : normalizeFrameStream(std::span<const CellRef>{});
  std::vector<CellRef> captureStreams;
  captureStreams.reserve(capturedValues.size());
  for (const auto &capture : capturedValues)
    captureStreams.push_back(normalizeFrameStream(capture));
  std::vector<CellRef> argumentStreams;
  std::vector<std::optional<CellRef>> presenceFlags;
  argumentStreams.reserve(inputParameterCount);
  presenceFlags.reserve(inputParameterCount);
  for (std::size_t index = 0; index < inputParameterCount; ++index) {
    const std::vector<CellRef> empty;
    const bool present   = index < suppliedActualCount;
    const bool hasActual = index < actuals.size();
    const auto &actual   = hasActual ? actuals[index] : empty;
    argumentStreams.push_back(normalizeFrameStream(actual));
    presenceFlags.push_back(
        !definition.params[index].isVariadic &&
                definition.params[index].defaultValue
            ? std::optional{emitConstant(CellValue(present))}
            : std::nullopt);
  }
  const std::optional<CellRef> restPresence =
      hasVariadicRest && definition.params.back().defaultValue
          ? std::optional{emitConstant(
                CellValue(suppliedActualCount > fixedParameterCount))}
          : std::nullopt;
  std::vector<CellRef> typedRestStreams;
  typedRestStreams.reserve(typedRestGroups.size());
  for (const auto &group : typedRestGroups)
    typedRestStreams.push_back(normalizeFrameStream(group));

  if (compilingFrameDefinition_)
    frameCallees_[compilingFrameDefinitionName_].insert(definition.name);
  // A frame the call may replace has its result forwarded to its own caller,
  // so there is no result stream to clear or to bind.
  // A frame that declares a return type is replaced only by a call of a def
  // that declares that same type object (self-recursion), whose own check
  // discharges it.
  const bool tail =
      tailPosition && frameTailEligible_ &&
      (!frameReturnType_ || definition.returnType.get() == frameReturnType_);
  const std::optional<CellRef> resultStream =
      tail ? std::nullopt : std::optional{emitStreamClear()};
  const CellRef invoke =
      emitOp(tail ? OpcodeKind::TailInvokeFrame : OpcodeKind::InvokeFrame,
             std::string{tail ? "#TAIL_INVOKE_FRAME " : "#INVOKE_FRAME "} +
                 definition.name + frameVariantSuffix(key.restGroupCount) +
                 functorSuffix);
  emitInput(invoke, descriptor);
  emitInput(invoke, contextStream);
  for (const auto capture : captureStreams) emitInput(invoke, capture);

  for (std::size_t index = 0; index < inputParameterCount; ++index) {
    emitInput(invoke, argumentStreams[index]);
    if (presenceFlags[index]) emitInput(invoke, *presenceFlags[index]);
  }
  if (restPresence) emitInput(invoke, *restPresence);
  for (const CellRef groupStream : typedRestStreams)
    emitInput(invoke, groupStream);
  if (tail) {
    tailRowEmitted_  = true;
    lastResultCells_ = {};
    return lastResultCells_;
  }
  emitOutput(invoke, *resultStream);
  dynamicStreams_.insert(*resultStream);
  lastResultCells_ = {*resultStream};
  return lastResultCells_;
}

void VQLCompiler::compilePendingFrameDefinitions() {
  for (std::size_t index = 0; index < pendingFrameDefinitions_.size();
       ++index) {
    const auto &queuedKey = pendingFrameDefinitions_[index];
    chargeClosedFunctorTemplateWork(
        closedFunctorTemplateWork(queuedKey.functorTemplates));
    for (const auto &program : queuedKey.staticFunctorPrograms) {
      chargeClosedFunctorTemplateWork(
          std::max(program.structuralIdentity.size(), std::size_t{1}));
    }
    const auto key = queuedKey;
    bool compiled  = false;
    {
      chargeClosedFunctorTemplateWork(
          closedFunctorTemplateWork(key.functorTemplates));
      for (const auto &program : key.staticFunctorPrograms)
        chargeClosedFunctorTemplateWork(
            std::max(program.structuralIdentity.size(), std::size_t{1}));
      const auto state = frameDefinitions_.find(key);
      if (state != frameDefinitions_.end())
        for (const auto &program : state->second.staticFunctorPrograms)
          chargeClosedFunctorTemplateWork(program.workUnits);
      compiled = state == frameDefinitions_.end() || state->second.compiled;
    }
    if (compiled) continue;
    std::optional<DefDeclaration> definition;
    {
      const auto found = definitions_.find(key.name);
      if (found != definitions_.end()) definition = found->second;
    }
    if (!definition)
      throw std::invalid_argument("missing frame definition: " + key.name);
    compileFrameDefinition(*definition, key);
  }
}

void VQLCompiler::compileFrameDefinition(const DefDeclaration &definition,
                                         const FrameDefinitionKey &key) {
  IsolatedCompileState isolated(*this);

  std::optional<CellRef> reservedDescriptor;
  std::optional<std::size_t> functorVariantOrdinal;
  std::vector<ClosedFunctorFormalKey> functorTemplates;
  std::vector<StaticFunctorProgram> staticFunctorPrograms;
  std::vector<std::string> captureNames;
  {
    chargeClosedFunctorTemplateWork(
        closedFunctorTemplateWork(key.functorTemplates));
    for (const auto &program : key.staticFunctorPrograms)
      chargeClosedFunctorTemplateWork(
          std::max(program.structuralIdentity.size(), std::size_t{1}));
    const auto state = frameDefinitions_.find(key);
    if (state == frameDefinitions_.end())
      throw std::invalid_argument("missing reserved frame: " + definition.name);
    reservedDescriptor    = state->second.descriptor;
    functorVariantOrdinal = state->second.functorVariantOrdinal;
    chargeClosedFunctorTemplateWork(
        closedFunctorTemplateWork(state->second.functorTemplates));
    functorTemplates = state->second.functorTemplates;
    for (const auto &program : state->second.staticFunctorPrograms)
      chargeClosedFunctorTemplateWork(program.workUnits);
    staticFunctorPrograms = state->second.staticFunctorPrograms;
    if (const auto captures = frameFreeCaptureNames_.find(definition.name);
        captures != frameFreeCaptureNames_.end()) {
      std::size_t baseCaptureWork = 0;
      for (const auto &name : captures->second) {
        const auto amount = std::max(name.size(), std::size_t{1});
        if (amount > std::numeric_limits<std::size_t>::max() - baseCaptureWork)
          baseCaptureWork = std::numeric_limits<std::size_t>::max();
        else
          baseCaptureWork += amount;
      }
      chargeClosedFunctorTemplateWork(baseCaptureWork);
      captureNames = captures->second;
    }
    for (const auto &name : state->second.extraCaptureNames)
      chargeClosedFunctorTemplateWork(std::max(name.size(), std::size_t{1}));
    captureNames.insert(captureNames.end(),
                        state->second.extraCaptureNames.begin(),
                        state->second.extraCaptureNames.end());
    std::ranges::sort(captureNames);
    captureNames.erase(std::unique(captureNames.begin(), captureNames.end()),
                       captureNames.end());
  }
  const CellRef descriptor      = reservedDescriptor.value();
  compilingFrameDefinition_     = true;
  compilingFrameDefinitionName_ = definition.name;
  activeCalls_.push_back(definition.name);

  const bool groupedRest =
      key.restGroupCount.has_value() || key.runtimeRestGroups;
  const std::size_t restGroupCount =
      key.runtimeRestGroups ? std::size_t{1} : key.restGroupCount.value_or(0);
  const std::size_t fixedParameterCount =
      definition.params.size() -
      static_cast<std::size_t>(!definition.params.empty() &&
                               definition.params.back().isVariadic);
  const std::size_t inputParameterCount =
      groupedRest ? fixedParameterCount : definition.params.size();
  const std::size_t captureCount = captureNames.size();
  const bool takesSelf           = frameSelfLambdas_.contains(definition.name);
  // A typed or destructuring formal pushes a participating guard, which covers
  // the writes the body and its callees make to the formal's cells, and a
  // return type is a postcondition; a tail call would skip either, so the VM
  // refuses it by name. A definition whose whole call graph is read-only has no
  // write for the guard to cover, so its entry match stays and the push is
  // omitted (TAILGEN-a). A return type keeps the frame out of tail position.
  const bool guardElided = readOnlyDefinitions_.contains(definition.name);
  // A return type is a postcondition `RequireContract` checks on the result
  // and never rewrites (open question 2): a call to a def that declares the
  // same type is checked by that callee, so the frame may be replaced by it. A
  // computed default is the one case the graph match was not audited for.
  frameReturnType_ = definition.returnType.get();
  frameTailEligible_ =
      (!definition.returnType || !hasComputedDefault(*definition.returnType)) &&
      (guardElided || std::ranges::none_of(
                          definition.params, [](const LambdaParam &parameter) {
                            return parameter.type ||
                                   std::holds_alternative<DestructurePattern>(
                                       parameter.target);
                          }));
  const std::size_t defaultCount =
      static_cast<std::size_t>(std::ranges::count_if(
          definition.params, [](const LambdaParam &parameter) {
            return parameter.defaultValue != nullptr;
          }));
  const auto limits             = vm_.frameLimits();
  std::size_t localCount        = 2;
  std::size_t argumentPortCount = 1;
  if (!addFrameCount(localCount, takesSelf ? 1 : 0, limits.maxLocalsPerFrame) ||
      !addFrameCount(argumentPortCount, takesSelf ? 1 : 0,
                     limits.maxDescriptorRecords) ||
      !addFrameCount(localCount, captureCount, limits.maxLocalsPerFrame) ||
      !addFrameCount(localCount, definition.params.size(),
                     limits.maxLocalsPerFrame) ||
      !addFrameCount(localCount, defaultCount, limits.maxLocalsPerFrame) ||
      !addFrameCount(localCount, groupedRest ? restGroupCount : 0,
                     limits.maxLocalsPerFrame) ||
      !addFrameCount(argumentPortCount, captureCount,
                     limits.maxDescriptorRecords) ||
      !addFrameCount(argumentPortCount, inputParameterCount,
                     limits.maxDescriptorRecords) ||
      !addFrameCount(argumentPortCount, defaultCount,
                     limits.maxDescriptorRecords) ||
      !addFrameCount(argumentPortCount, groupedRest ? restGroupCount : 0,
                     limits.maxDescriptorRecords) ||
      !frameDescriptorCountsFit(limits, localCount, argumentPortCount, 1))
    throw std::invalid_argument(
        "native frame exceeds configured local or descriptor-port limits");

  FrameDescriptorSpec spec;
  const CellRef contextSlot = core_.arena().makeCell();
  const CellRef resultSlot  = core_.arena().makeCell();
  std::vector<CellRef> captureSlots;
  std::vector<CellRef> parameterSlots;
  std::vector<CellRef> restGroupSlots;
  std::vector<std::optional<CellRef>> presenceSlots;
  parameterSlots.reserve(definition.params.size());
  presenceSlots.reserve(definition.params.size());
  restGroupSlots.reserve(restGroupCount);
  spec.locals = {contextSlot, resultSlot};
  spec.argumentPorts.emplace_back(contextSlot, FramePortKind::Stream);
  spec.resultPorts.emplace_back(resultSlot, FramePortKind::Stream);
  if (!captureNames.empty()) {
    captureSlots.reserve(captureNames.size());
    for (std::size_t index = 0; index < captureNames.size(); ++index) {
      const CellRef slot = core_.arena().makeCell();
      captureSlots.push_back(slot);
      spec.locals.push_back(slot);
      spec.argumentPorts.emplace_back(slot, FramePortKind::Stream);
    }
  }
  // The closure's own cell: one Cell port between the captures and the
  // formals, matching the order the closure descriptor maps them in.
  std::optional<CellRef> selfSlot;
  if (takesSelf) {
    selfSlot       = core_.arena().makeCell();
    frameSelfSlot_ = selfSlot;
    spec.locals.push_back(*selfSlot);
    spec.argumentPorts.emplace_back(*selfSlot, FramePortKind::Cell);
  }
  for (std::size_t index = 0; index < definition.params.size(); ++index) {
    const auto &parameter = definition.params[index];
    if (!std::holds_alternative<std::string>(parameter.target) &&
        !std::holds_alternative<bool>(parameter.target) &&
        !std::holds_alternative<DestructurePattern>(parameter.target))
      throw std::invalid_argument(
          "frame definition has an unsupported parameter target");
    const CellRef slot = core_.arena().makeCell();
    parameterSlots.push_back(slot);
    presenceSlots.push_back(std::nullopt);
    spec.locals.push_back(slot);
    if (key.runtimeRestGroups && index + 1 == definition.params.size()) {
      const CellRef groupsSlot = core_.arena().makeCell();
      restGroupSlots.push_back(groupsSlot);
      spec.locals.push_back(groupsSlot);
      spec.argumentPorts.emplace_back(groupsSlot, FramePortKind::Groups);
    } else if (!(groupedRest && index == definition.params.size() - 1)) {
      spec.argumentPorts.emplace_back(slot, FramePortKind::Stream);
    }
    if (parameter.defaultValue) {
      const CellRef present = core_.arena().makeCell();
      presenceSlots.back()  = present;
      spec.locals.push_back(present);
      spec.argumentPorts.emplace_back(present, FramePortKind::Cell);
    }
  }
  for (std::size_t index = 0; index < restGroupCount && !key.runtimeRestGroups;
       ++index) {
    const CellRef slot = core_.arena().makeCell();
    restGroupSlots.push_back(slot);
    spec.locals.push_back(slot);
    spec.argumentPorts.emplace_back(slot, FramePortKind::Stream);
  }

  streamBindings_["."] = {contextSlot};
  varBindings_["."]    = contextSlot;
  ambientContext_      = contextSlot;
  dynamicStreams_.insert(contextSlot);
  if (!captureNames.empty()) {
    for (std::size_t index = 0; index < captureNames.size(); ++index) {
      const auto &name      = captureNames[index];
      const CellRef slot    = captureSlots[index];
      streamBindings_[name] = {slot};
      varBindings_[name]    = slot;
      dynamicStreams_.insert(slot);
    }
  }
  // A formal or a binding of the body called self, made after this, shadows
  // it, as the scope analysis (frame_eligibility.cpp) assumed.
  if (selfSlot) {
    streamBindings_["self"] = {*selfSlot};
    varBindings_["self"]    = *selfSlot;
    dynamicStreams_.insert(*selfSlot);
  }
  if (const auto handles = frameStaticHandles_.find(definition.name);
      handles != frameStaticHandles_.end())
    for (const auto &[handleName, handleCell] : handles->second) {
      streamBindings_[handleName] = {handleCell};
      varBindings_[handleName]    = handleCell;
    }
  for (const auto slot : parameterSlots) {
    dynamicStreams_.insert(slot);
  }
  if (!key.runtimeRestGroups)
    for (const auto slot : restGroupSlots) dynamicStreams_.insert(slot);
  dynamicStreams_.insert(resultSlot);

  const std::string suffix =
      frameVariantSuffix(key.restGroupCount) +
      (functorVariantOrdinal
           ? "<functor=" + std::to_string(*functorVariantOrdinal) + ">"
           : std::string{});
  const CellRef returnOpcode = emitNativeFrameReturn(
      descriptor, "#RETURN_FRAME " + definition.name + suffix);
  const auto emitMatch = [&](const TypeExpr &type,
                             const std::vector<CellRef> &subjects,
                             const PreparedContractValidator &prepared,
                             const std::string &diagnostic) {
    const CellRef matched = emitContractMatch(type, subjects, true);
    const CellRef branch =
        emitOp(OpcodeKind::BranchFalseCell, "#FRAME_PARAM_FILTER");
    emitInput(branch, matched);
    emitInput(branch, returnOpcode);
    if (!guardElided)
      pushContractGuard(prepared, diagnostic, "#FRAME_PARAM_GUARD");
  };

  for (std::size_t index = 0; index < definition.params.size(); ++index) {
    const auto &parameter      = definition.params[index];
    const CellRef slot         = parameterSlots[index];
    const auto functorTemplate = std::ranges::lower_bound(
        functorTemplates, index, {}, &ClosedFunctorFormalKey::formalIndex);
    if (functorTemplate != functorTemplates.end() &&
        functorTemplate->formalIndex == index) {
      const auto *name    = std::get_if<std::string>(&parameter.target);
      const auto required = frameFunctorFormalIndices_.find(definition.name);
      const bool requiredFunctor =
          required != frameFunctorFormalIndices_.end() &&
          std::ranges::binary_search(required->second, index);
      if (!name || parameter.type || parameter.isVariadic ||
          (parameter.defaultValue &&
           (!requiredFunctor ||
            !closedTraversalFunctorLiteralSteps(*parameter.defaultValue))))
        throw std::invalid_argument(
            "closed functor frame requires an untyped named formal");
      chargeClosedFunctorTemplateWork(closedFunctorTemplateWork(
          std::span{&*functorTemplate, std::size_t{1}}));
      std::vector<PathStep> steps;
      steps.reserve(functorTemplate->steps.size());
      for (const auto &templateStep : functorTemplate->steps) {
        SignedDimensionStep dimension{.dimName   = templateStep.dimName,
                                      .direction = templateStep.direction,
                                      .isBidir   = templateStep.isBidir};
        const auto rangeClamp =
            templateStep.rangeClamp
                ? std::optional{RangeClamp{.start =
                                               templateStep.rangeClamp->start,
                                           .end = templateStep.rangeClamp->end}}
                : std::nullopt;
        PathStep step{.selector    = std::move(dimension),
                      .derefMaster = templateStep.derefMaster,
                      .rangeClamp  = rangeClamp};
        step.predicates.reserve(templateStep.predicates.size());
        for (const auto &predicate : templateStep.predicates) {
          BooleanExpr predicateExpr;
          predicateExpr.terms.reserve(predicate.terms.size());
          for (const auto &term : predicate.terms) {
            BooleanTerm termExpr;
            termExpr.factors.reserve(term.factors.size());
            for (const auto &factor : term.factors) {
              auto literal = std::visit(
                  [](const auto &value) -> ScalarLiteral {
                    using T = std::decay_t<decltype(value)>;
                    if constexpr (std::is_same_v<T, std::uint64_t>)
                      return ScalarLiteral{.value =
                                               std::bit_cast<double>(value)};
                    else
                      return ScalarLiteral{.value = value};
                  },
                  factor.literal);
              ValueExpr literalExpr{.kind = std::move(literal)};
              PathExpression contextPath;
              contextPath.anchor.kind = AnchorKind::Context;
              ValueExpr contextExpr{.kind = std::make_shared<PathExpression>(
                                        std::move(contextPath))};
              ComparisonExpr comparison;
              comparison.op = factor.op;
              comparison.left =
                  factor.literalOnLeft
                      ? std::make_shared<ValueExpr>(std::move(literalExpr))
                      : std::make_shared<ValueExpr>(std::move(contextExpr));
              comparison.right =
                  factor.literalOnLeft
                      ? std::make_shared<ValueExpr>(std::move(contextExpr))
                      : std::make_shared<ValueExpr>(std::move(literalExpr));
              termExpr.factors.push_back(BooleanFactor{
                  .negated = factor.negated, .test = std::move(comparison)});
            }
            predicateExpr.terms.push_back(std::move(termExpr));
          }
          step.predicates.push_back(std::move(predicateExpr));
        }
        steps.push_back(std::move(step));
      }
      functorBindings_[*name] = std::move(steps);
      streamBindings_.erase(*name);
      varBindings_.erase(*name);
      continue;
    }
    const auto staticProgram = std::ranges::lower_bound(
        staticFunctorPrograms, index, {},
        [](const StaticFunctorProgram &item) { return item.key.formalIndex; });
    if (staticProgram != staticFunctorPrograms.end() &&
        staticProgram->key.formalIndex == index) {
      const auto *name    = std::get_if<std::string>(&parameter.target);
      const auto required = frameFunctorFormalIndices_.find(definition.name);
      const bool requiredFunctor =
          required != frameFunctorFormalIndices_.end() &&
          std::ranges::binary_search(required->second, index);
      if (!name || parameter.type || parameter.isVariadic ||
          (parameter.defaultValue && !requiredFunctor))
        throw std::invalid_argument(
            "static functor programs require an untyped named functor formal");
      chargeClosedFunctorTemplateWork(staticProgram->workUnits);
      functorBindings_[*name] = *staticProgram->steps;
      streamBindings_.erase(*name);
      varBindings_.erase(*name);
      continue;
    }
    if (groupedRest && index == definition.params.size() - 1) {
      std::string diagnostic =
          definition.name + " parameter " + std::to_string(index + 1);
      if (const auto *name = std::get_if<std::string>(&parameter.target))
        diagnostic += " ($" + *name + ")";
      else if (std::holds_alternative<DestructurePattern>(parameter.target))
        diagnostic += "destructure";
      else
        diagnostic += "context";
      if ((parameter.type ||
           std::holds_alternative<DestructurePattern>(parameter.target)) &&
          diagnostic.size() > vm_.guardLimits().maxDiagnosticBytes)
        throw QueryRefusal(
            QueryErrorCategory::Budget,
            "parameter guard diagnostic exceeds the configured text budget");
      const CellRef clearRest =
          emitOp(OpcodeKind::StreamClear, "#FRAME_TYPED_REST_CLEAR");
      emitOutput(clearRest, slot);
      std::optional<TypeExpr> restShape;
      if (const auto *pattern =
              std::get_if<DestructurePattern>(&parameter.target))
        restShape.emplace(TypeExpr{
            .unionType =
                UnionType{.members = {PrimaryType{
                              .kind = ShapeType{.pattern = *pattern}}}}});
      const auto emitRestMatch = [&](const TypeExpr &type,
                                     const CellRef group) {
        const auto prepared =
            prepareContractValidator(type, std::span{&group, std::size_t{1}});
        const CellRef matched =
            emitContractMatch(type, std::span{&group, std::size_t{1}}, false);
        const CellRef branch =
            emitOp(OpcodeKind::BranchFalseCell, "#FRAME_REST_PARAM_FILTER");
        emitInput(branch, matched);
        emitInput(branch, returnOpcode);
        if (!guardElided)
          pushContractGuard(prepared, diagnostic, "#FRAME_REST_PARAM_GUARD");
      };
      if (key.runtimeRestGroups) {
        const CellRef iterator = core_.arena().makeCell();
        const CellRef begin =
            emitOp(OpcodeKind::GroupBegin, "#FRAME_GROUPS_BEGIN");
        emitInput(begin, restGroupSlots.front());
        emitOutput(begin, iterator);
        const CellRef groupStream = core_.arena().makeCell();
        const CellRef present     = core_.arena().makeCell();
        const CellRef next =
            emitOp(OpcodeKind::GroupNext, "#FRAME_GROUPS_NEXT");
        emitInput(next, iterator);
        emitOutput(next, groupStream);
        emitOutput(next, present);
        dynamicStreams_.insert(groupStream);
        const CellRef end = mintOpcode(OpcodeKind::Nop, "#FRAME_GROUPS_END");
        const CellRef exhausted =
            emitOp(OpcodeKind::BranchFalseCell, "#FRAME_GROUPS_EXHAUSTED");
        emitInput(exhausted, present);
        emitInput(exhausted, end);
        {
          // The rest type's patterns can carry a default that makes a shape
          // value, and this body runs once per group.
          const LoopScope inLoop{*this};
          if (parameter.type) emitRestMatch(*parameter.type, groupStream);
          if (restShape) emitRestMatch(*restShape, groupStream);
        }
        emitAppendStream(slot, std::span{&groupStream, std::size_t{1}});
        const CellRef repeat =
            emitOp(OpcodeKind::BranchFalseCell, "#FRAME_GROUPS_REPEAT");
        emitInputConstant(repeat, false);
        emitInput(repeat, next);
        appendOpcode(end);
      } else {
        for (const CellRef group : restGroupSlots) {
          if (parameter.type) emitRestMatch(*parameter.type, group);
          if (restShape) emitRestMatch(*restShape, group);
          emitAppendStream(slot, std::span{&group, std::size_t{1}});
        }
      }
      if (parameter.defaultValue) {
        const CellRef notPresent = core_.arena().makeCell();
        const CellRef negate = emitOp(OpcodeKind::Not, "#FRAME_DEFAULT_TEST");
        emitInput(negate, *presenceSlots[index]);
        emitOutput(negate, notPresent);
        const CellRef skip = mintOpcode(OpcodeKind::Nop, "#FRAME_DEFAULT_SKIP");
        const CellRef branch =
            emitOp(OpcodeKind::BranchFalseCell, "#FRAME_DEFAULT_MISSING");
        emitInput(branch, notPresent);
        emitInput(branch, skip);
        const auto defaultCells =
            compileArgument(*parameter.defaultValue, ambientContext_);
        const CellRef defaultGroup = normalizeFrameStream(defaultCells);
        if (parameter.type) emitRestMatch(*parameter.type, defaultGroup);
        if (restShape) emitRestMatch(*restShape, defaultGroup);
        emitAppendStream(slot, std::span{&defaultGroup, std::size_t{1}});
        appendOpcode(skip);
      }
      if (const auto *name = std::get_if<std::string>(&parameter.target)) {
        streamBindings_[*name] = {slot};
        varBindings_[*name]    = slot;
      } else if (std::holds_alternative<bool>(parameter.target)) {
        streamBindings_["."] = {slot};
        varBindings_["."]    = slot;
        ambientContext_      = slot;
      }
      continue;
    }
    if (parameter.defaultValue && !(functorTemplate != functorTemplates.end() &&
                                    functorTemplate->formalIndex == index)) {
      const CellRef notPresent = core_.arena().makeCell();
      const CellRef negate     = emitOp(OpcodeKind::Not, "#FRAME_DEFAULT_TEST");
      emitInput(negate, *presenceSlots[index]);
      emitOutput(negate, notPresent);
      const CellRef skip = mintOpcode(OpcodeKind::Nop, "#FRAME_DEFAULT_SKIP");
      const CellRef branch =
          emitOp(OpcodeKind::BranchFalseCell, "#FRAME_DEFAULT_MISSING");
      emitInput(branch, notPresent);
      emitInput(branch, skip);
      const auto defaultCells =
          compileArgument(*parameter.defaultValue, ambientContext_);
      const CellRef clear =
          emitOp(OpcodeKind::StreamClear, "#FRAME_DEFAULT_CLEAR");
      emitOutput(clear, slot);
      if (!defaultCells.empty()) emitAppendStream(slot, defaultCells);
      appendOpcode(skip);
    }
    std::string diagnostic = definition.name + " parameter ";
    diagnostic += std::to_string(index + 1);
    if (const auto *name = std::get_if<std::string>(&parameter.target))
      diagnostic += " ($" + *name + ")";
    else if (std::holds_alternative<DestructurePattern>(parameter.target))
      diagnostic += "destructure";
    else
      diagnostic += "context";
    if ((parameter.type ||
         std::holds_alternative<DestructurePattern>(parameter.target)) &&
        diagnostic.size() > vm_.guardLimits().maxDiagnosticBytes)
      throw QueryRefusal(
          QueryErrorCategory::Budget,
          "parameter guard diagnostic exceeds the configured text budget");
    std::optional<PreparedContractValidator> typePrepared;
    std::optional<PreparedContractValidator> destructurePrepared;
    std::optional<TypeExpr> destructureType;
    if (parameter.type)
      typePrepared = prepareContractValidator(*parameter.type,
                                              std::span{&slot, std::size_t{1}});
    if (parameter.type)
      emitMatch(*parameter.type, {slot}, *typePrepared, diagnostic);
    if (const auto *pattern =
            std::get_if<DestructurePattern>(&parameter.target)) {
      destructureType.emplace(TypeExpr{
          .unionType =
              UnionType{.members = {PrimaryType{
                            .kind = ShapeType{.pattern = *pattern}}}}});
      destructurePrepared = prepareContractValidator(
          *destructureType, std::span{&slot, std::size_t{1}});
    }
    if (destructureType) {
      emitMatch(*destructureType, {slot}, *destructurePrepared, diagnostic);
    } else if (const auto *name = std::get_if<std::string>(&parameter.target)) {
      functorBindings_.erase(*name);
      streamBindings_[*name] = {slot};
      varBindings_[*name]    = slot;
    } else {
      streamBindings_["."] = {slot};
      varBindings_["."]    = slot;
      ambientContext_      = slot;
    }
  }

  const CellRef clearResult =
      emitOp(OpcodeKind::StreamClear, "#FRAME_RESULT_CLEAR");
  emitOutput(clearResult, resultSlot);
  std::vector<CellRef> bodyResults;
  if (const auto *value =
          std::get_if<std::shared_ptr<ValueExpr>>(&definition.body)) {
    if (frameTailEligible_)
      std::ignore = compileTailValue(**value, ambientContext_, bodyResults);
    else
      bodyResults = compileArgument(**value, ambientContext_);
  } else {
    const auto &body = *std::get<std::shared_ptr<ScriptBody>>(definition.body);
    for (std::size_t index = 0; index < body.statements.size(); ++index) {
      const auto &statement = body.statements[index];
      lastResultCells_.clear();
      if (const auto *block = std::get_if<ExecutionBlock>(&statement)) {
        if (frameTailEligible_ && index + 1 == body.statements.size())
          tailBlock_ = block;
        compileExecutionBlock(*block);
        tailBlock_ = nullptr;
      } else if (const auto *path = std::get_if<PathExpression>(&statement))
        compilePathExpression(*path, ambientContext_.value_or(core_.home()));
      else if (const auto *weave = std::get_if<WeaveStatement>(&statement)) {
        compileExecutionBlock(
            ExecutionBlock{.action = ActionClause{.clause = weave->effect}});
      } else
        throw std::invalid_argument(
            "frame definition body contains an unsupported statement");
      bodyResults = lastResultCells_;
    }
  }
  if (!bodyResults.empty()) emitAppendStream(resultSlot, bodyResults);

  if (definition.returnType) {
    emitRequiredContractMatch(*definition.returnType,
                              std::span{&resultSlot, std::size_t{1}},
                              definition.name);
  }

  if (!entryOp_)
    throw std::invalid_argument("frame definition emitted no entry opcode");
  appendOpcode(returnOpcode);
  chargeClosedFunctorTemplateWork(
      closedFunctorTemplateWork(key.functorTemplates));
  const std::optional<FrameDefinitionKey> completedKey{key};
  finalizeNativeFrame(descriptor, spec, completedKey);
}

CellRef VQLCompiler::compileLazyCall(const FunctionInvocation &call,
                                     const std::optional<CellRef> context) {
  requirePositionalArguments(call);
  if (call.args.empty())
    throw QueryRefusal(QueryErrorCategory::Malformed,
                       call.name + "() takes one expression");
  const auto &expression = call.args.front();
  if (call.name == kDelayCall) {
    // One body, run at most once per value: a closure of no arguments that
    // carries the context the expression was written in.
    const PathLambda body{.params = {},
                          .body   = std::make_shared<ValueExpr>(expression)};
    const CellRef code = compileClosureLambda(
        body, context.has_value() ? context : ambientContext_);
    const CellRef delay = emitOp(OpcodeKind::Delay, "#LAZY_DELAY");
    emitInput(delay, code);
    const CellRef made = core_.arena().makeCell();
    emitOutput(delay, made);
    const CellRef lazy = streamOf(std::span{&made, std::size_t{1}});
    lazyStreams_.insert(lazy);
    return lazy;
  }

  const CellRef held = streamOf(compileArgument(expression, context));
  // Without a mark this is a lazy value looked at at once.
  if (call.name == "lazy") return held;
  if (call.name == kPassLazyCall) {
    lazyStreams_.insert(held);
    return held;
  }
  const CellRef value = emitForce(held, call.name == "force");
  dynamicStreams_.insert(value);
  if (call.args.size() < 2) return value;

  // The declared type of a lazy parameter holds of the value, so it is
  // checked here; one that does not match is no value, as at a call.
  const auto *declared =
      std::get_if<std::shared_ptr<PathLambda>>(&call.args[1].kind);
  if (!declared || !*declared || (*declared)->params.size() != 1 ||
      !(*declared)->params.front().type)
    throw std::logic_error("a look at a lazy value names no type");
  const CellRef result = emitStreamClear();
  const CellRef matched =
      emitContractMatch(*(*declared)->params.front().type,
                        std::span{&value, std::size_t{1}}, true);
  const CellRef end = mintOpcode(OpcodeKind::Nop, "#LAZY_TYPE_END");
  const CellRef branch =
      emitOp(OpcodeKind::BranchFalseCell, "#LAZY_TYPE_FILTER");
  emitInput(branch, matched);
  emitInput(branch, end);
  emitAppendStream(result, std::span{&value, std::size_t{1}});
  appendOpcode(end);
  dynamicStreams_.insert(result);
  return result;
}

CellRef VQLCompiler::streamOf(const std::span<const CellRef> cells) {
  const CellRef stream = normalizeFrameStream(cells);
  dynamicStreams_.insert(stream);
  return stream;
}

CellRef
VQLCompiler::compileClosureLambda(const PathLambda &lambda,
                                  const std::optional<CellRef> fixedContext) {
  const auto analyzed = analyzeClosureLambdaSyntax(lambda);
  if (!analyzed) throwEligibilityError(analyzed.error());
  // The bounded walk must precede recursive type validation, including when
  // an unsupported type made scope analysis decline this closure form.
  DefDeclaration definition{
      .name = "lambda", .params = lambda.params, .body = lambda.body};
  validateFunctionSignature(definition);
  if (!*analyzed)
    throw std::invalid_argument(
        "VQL lambda value is outside the supported closure syntax");
  const auto &syntax = **analyzed;
  const bool hasVariadic =
      !lambda.params.empty() && lambda.params.back().isVariadic;
  const bool groupedVariadic =
      hasVariadic &&
      (lambda.params.back().type != nullptr ||
       std::holds_alternative<DestructurePattern>(lambda.params.back().target));

  const auto closureLimits = vm_.closureLimits();
  if (syntax.freeCaptureNames.size() > closureLimits.maxCaptureStreams ||
      lambda.params.size() > closureLimits.maxAppliedStreams)
    throw std::invalid_argument(
        "VQL lambda exceeds configured capture or formal limits");
  const auto chargeCaptureWork = [this](const std::size_t amount) {
    if (amount > remainingClosureCaptureWork_)
      throw QueryRefusal(QueryErrorCategory::Budget,
                         "VQL lambda capture metadata work budget exhausted");
    remainingClosureCaptureWork_ -= amount;
  };
  std::unordered_set<std::string> captureNames;
  captureNames.reserve(syntax.freeCaptureNames.size());
  for (const auto &capture : syntax.freeCaptureNames) {
    chargeCaptureWork(std::max(capture.size(), std::size_t{1}));
    captureNames.insert(capture);
  }
  std::unordered_set<std::string> requiredDefaultNames;
  std::unordered_set<std::string> conditionalDefaultNames;
  const auto addCapture = [&](const std::string &alias) {
    if (captureNames.contains(alias)) return;
    if (captureNames.size() >= closureLimits.maxCaptureStreams)
      throw std::invalid_argument(
          "VQL lambda exceeds configured closure stream limits");
    captureNames.insert(alias);
  };
  for (const auto &alias : syntax.requiredDefaultCaptureBindings) {
    chargeCaptureWork(std::max(alias.size(), std::size_t{1}));
    addCapture(alias);
    requiredDefaultNames.insert(alias);
  }
  for (const auto &alias : syntax.conditionalRequiredDefaultCaptureBindings) {
    chargeCaptureWork(std::max(alias.size(), std::size_t{1}));
    addCapture(alias);
    conditionalDefaultNames.insert(alias);
  }
  for (const auto &alias : syntax.omittedRestRequiredDefaultCaptureBindings) {
    chargeCaptureWork(std::max(alias.size(), std::size_t{1}));
    addCapture(alias);
    requiredDefaultNames.insert(alias);
  }
  for (const auto &site : syntax.callSites) {
    chargeCaptureWork(1);
    chargeCaptureWork(site.callee.size());
    const auto callee = definitions_.find(site.callee);
    if (callee == definitions_.end()) continue;

    const auto addVisibleDependencies = [&](const auto &metadata,
                                            auto &destination) {
      const auto found = metadata.find(site.callee);
      if (found == metadata.end()) return;
      for (const auto &alias : found->second) {
        chargeCaptureWork(std::max(alias.size(), std::size_t{1}));
        if (site.visibleNames.contains(alias)) continue;
        addCapture(alias);
        destination.insert(alias);
      }
    };
    if (const auto free = frameFreeCaptureNames_.find(site.callee);
        free != frameFreeCaptureNames_.end()) {
      for (const auto &alias : free->second) {
        chargeCaptureWork(std::max(alias.size(), std::size_t{1}));
        if (!site.visibleNames.contains(alias)) addCapture(alias);
      }
    }
    addVisibleDependencies(frameRequiredDefaultCaptureBindings_,
                           requiredDefaultNames);

    const auto &parameters = callee->second.params;
    const bool hasVariadic =
        !parameters.empty() && parameters.back().isVariadic;
    if (hasVariadic) {
      const std::size_t fixedCount = parameters.size() - 1;
      const bool injectContext =
          site.mayInjectContext && parameters.size() > site.argumentCount;
      const std::size_t suppliedCount =
          site.argumentCount + static_cast<std::size_t>(injectContext);
      const bool groupsRequireCaptureValidation =
          parameters.back().type ||
          std::holds_alternative<DestructurePattern>(parameters.back().target);
      if (groupsRequireCaptureValidation && suppliedCount > fixedCount)
        addVisibleDependencies(frameConditionalRequiredDefaultCaptureBindings_,
                               requiredDefaultNames);
      if (parameters.back().defaultValue && suppliedCount <= fixedCount)
        addVisibleDependencies(frameOmittedRestRequiredDefaultCaptureBindings_,
                               requiredDefaultNames);
    }
  }

  std::vector<std::string> captures(captureNames.begin(), captureNames.end());
  std::ranges::sort(captures);
  // A shape, a path or a static lens named in the body is a handle the compiler
  // knows by its own cell. It is bound in the body as that cell and not
  // captured as a stream: the opcode that applies it takes the cell as its
  // handle operand, and a held closure copies the handle by value from there
  // (design/projects/vortex-export-relocation.md section 26).
  std::vector<std::pair<std::string, CellRef>> staticHandles;
  {
    const std::unordered_set<std::string> free(syntax.freeCaptureNames.begin(),
                                               syntax.freeCaptureNames.end());
    std::erase_if(captures, [&](const std::string &capture) {
      if (!free.contains(capture) || requiredDefaultNames.contains(capture) ||
          conditionalDefaultNames.contains(capture) ||
          functorBindings_.contains(capture))
        return false;
      const auto held = cellsHeldBy(capture);
      if (held.size() != 1) return false;
      switch (handleKindOf(held.front())) {
      case HandleKind::Shape:
      case HandleKind::UnrecordedShape:
      case HandleKind::PathHandle:
      case HandleKind::Lens:
        staticHandles.emplace_back(capture, held.front());
        return true;
      default:
        return false;
      }
    });
  }
  // A lens that is not bound in the body as itself would be an empty cell that
  // fails in the VM: a closure captures its other variables as run-time cells,
  // and a static lens exists only while the query is compiled.
  for (const auto &capture : captures)
    if (lensBoundTo(capture))
      throw QueryRefusal(
          QueryErrorCategory::Unsupported,
          "VQL lens value $" + capture +
              " is not statically known inside a closure: a closure captures "
              "its variables as run-time cells, and a lens exists only while "
              "the query is compiled");
  std::vector<std::string> requiredDefaults(requiredDefaultNames.begin(),
                                            requiredDefaultNames.end());
  std::ranges::sort(requiredDefaults);
  std::vector<std::string> conditionalDefaults(conditionalDefaultNames.begin(),
                                               conditionalDefaultNames.end());
  std::ranges::sort(conditionalDefaults);

  if (captures.size() > closureLimits.maxCaptureStreams)
    throw std::invalid_argument(
        "VQL lambda exceeds configured closure stream limits");
  if (frameDefinitions_.size() >= maxNamedFrameVariants_)
    throw QueryRefusal(QueryErrorCategory::Budget,
                       "compiled VQL frame variant budget exhausted");

  const auto frameLimits         = vm_.frameLimits();
  const std::size_t defaultCount = static_cast<std::size_t>(
      std::ranges::count_if(lambda.params, [](const LambdaParam &param) {
        return param.defaultValue != nullptr;
      }));
  std::size_t localCount        = 2;
  std::size_t argumentPortCount = 1;
  const std::size_t selfCount   = syntax.usesSelf ? 1 : 0;
  if (!addFrameCount(localCount, captures.size(),
                     frameLimits.maxLocalsPerFrame) ||
      !addFrameCount(localCount, selfCount, frameLimits.maxLocalsPerFrame) ||
      !addFrameCount(argumentPortCount, selfCount,
                     frameLimits.maxDescriptorRecords) ||
      !addFrameCount(localCount, lambda.params.size(),
                     frameLimits.maxLocalsPerFrame) ||
      !addFrameCount(localCount, defaultCount, frameLimits.maxLocalsPerFrame) ||
      !addFrameCount(localCount, groupedVariadic ? 1 : 0,
                     frameLimits.maxLocalsPerFrame) ||
      !addFrameCount(argumentPortCount, captures.size(),
                     frameLimits.maxDescriptorRecords) ||
      !addFrameCount(argumentPortCount, lambda.params.size(),
                     frameLimits.maxDescriptorRecords) ||
      !addFrameCount(argumentPortCount, defaultCount,
                     frameLimits.maxDescriptorRecords) ||
      !addFrameCount(argumentPortCount, groupedVariadic ? 1 : 0,
                     frameLimits.maxDescriptorRecords) ||
      !frameDescriptorCountsFit(frameLimits, localCount, argumentPortCount, 1))
    throw std::invalid_argument("native closure frame exceeds configured local "
                                "or descriptor-port limits");

  const auto maxSize = std::numeric_limits<std::size_t>::max();
  if (definitions_.size() > maxSize - frameDefinitions_.size() ||
      definitions_.size() + frameDefinitions_.size() == maxSize)
    throw std::invalid_argument(
        "compiled VQL lambda name search bound is not representable");
  std::size_t nameAttempts = definitions_.size() + frameDefinitions_.size() + 1;
  std::optional<std::string> syntheticName;
  while (nameAttempts > 0) {
    if (nextClosureLambdaId_ == maxSize)
      throw std::invalid_argument("compiled VQL lambda identifier exhausted");
    std::string candidate =
        "#vql-closure-lambda-" + std::to_string(nextClosureLambdaId_++);
    --nameAttempts;
    const bool frameNameInUse =
        std::ranges::any_of(frameDefinitions_, [&candidate](const auto &entry) {
          return entry.first.name == candidate;
        });
    if (!definitions_.contains(candidate) && !frameNameInUse) {
      syntheticName = std::move(candidate);
      break;
    }
  }
  if (!syntheticName)
    throw std::invalid_argument(
        "compiled VQL lambda name search exhausted its bounded candidates");
  const std::string &name = *syntheticName;

  for (const auto &capture : captures)
    if (functorBindings_.contains(capture))
      throw std::invalid_argument(
          "VQL lambda value cannot capture path functor $" + capture);
  std::vector<std::string> requiredAliases = requiredDefaults;
  requiredAliases.insert(requiredAliases.end(), conditionalDefaults.begin(),
                         conditionalDefaults.end());
  requiredAliases.insert(
      requiredAliases.end(),
      syntax.omittedRestRequiredDefaultCaptureBindings.begin(),
      syntax.omittedRestRequiredDefaultCaptureBindings.end());
  std::ranges::sort(requiredAliases);
  requiredAliases.erase(
      std::unique(requiredAliases.begin(), requiredAliases.end()),
      requiredAliases.end());
  for (const auto &required : requiredAliases) {
    if (functorBindings_.contains(required))
      throw std::invalid_argument("contract default $" + required +
                                  " cannot capture a path functor");
    if (const auto stream = streamBindings_.find(required);
        stream != streamBindings_.end()) {
      if (stream->second.size() > 1)
        throw std::invalid_argument("contract default $" + required +
                                    " must resolve to at most one cell");
      if (!stream->second.empty() && core_.hasPipeline(stream->second.front()))
        throw std::invalid_argument(
            "contract default aliases cannot depend on parameter pipelines");
      continue;
    }
    if (const auto scalar = varBindings_.find(required);
        scalar != varBindings_.end() && scalar->second) {
      if (core_.hasPipeline(*scalar->second))
        throw std::invalid_argument(
            "contract default aliases cannot depend on parameter pipelines");
      continue;
    }
    throw std::invalid_argument("contract default $" + required +
                                " has no prior lexical binding");
  }

  definition.name = name;
  if (!staticHandles.empty())
    frameStaticHandles_.emplace(name, std::move(staticHandles));
  if (!frameFreeCaptureNames_.emplace(name, captures).second)
    throw std::invalid_argument("compiled VQL lambda name is already in use");
  if (syntax.usesSelf) frameSelfLambdas_.insert(name);
  frameRequiredDefaultCaptureBindings_.emplace(name, requiredDefaults);
  frameConditionalRequiredDefaultCaptureBindings_.emplace(name,
                                                          conditionalDefaults);

  const FrameDefinitionKey key{.name              = name,
                               .runtimeRestGroups = groupedVariadic};
  const auto reserved = vm_.reserveFrameDescriptor();
  if (!reserved) throw std::invalid_argument(reserved.error().message);
  FrameDefinitionState frameState{.descriptor = *reserved, .queued = true};
  if (!frameDefinitions_.emplace(key, std::move(frameState)).second)
    throw std::invalid_argument(
        "compiled VQL lambda frame is already reserved");
  // A lambda's frame is reached from the frame that creates it.
  if (compilingFrameDefinition_)
    frameCallees_[compilingFrameDefinitionName_].insert(name);
  compileFrameDefinition(definition, key);

  std::vector<CellRef> captureSources;
  captureSources.reserve(captures.size());
  for (const auto &capture : captures) {
    std::vector<CellRef> cells;
    if (const auto found = streamBindings_.find(capture);
        found != streamBindings_.end()) {
      cells = found->second;
    } else if (const auto found = varBindings_.find(capture);
               found != varBindings_.end() && found->second) {
      cells.push_back(*found->second);
    }
    captureSources.push_back(normalizeFrameStream(cells));
  }

  std::vector<zigzag::vortex::ClosureFrameInput> frameInputs;
  frameInputs.reserve(argumentPortCount);
  if (fixedContext) {
    frameInputs.push_back(
        {.source = zigzag::vortex::ClosureInputSource::Capture,
         .index  = captures.size()});
    captureSources.push_back(
        normalizeFrameStream(std::span{&*fixedContext, std::size_t{1}}));
  } else {
    frameInputs.push_back(
        {.source = zigzag::vortex::ClosureInputSource::Context, .index = 0});
  }
  for (std::size_t index = 0; index < captures.size(); ++index)
    frameInputs.push_back(
        {.source = zigzag::vortex::ClosureInputSource::Capture,
         .index  = index});
  // The frame's ports run context, captures, self, formals, in this order.
  if (syntax.usesSelf)
    frameInputs.push_back(
        {.source = zigzag::vortex::ClosureInputSource::Self, .index = 0});
  std::size_t defaultIndex = 0;
  for (std::size_t index = 0; index < lambda.params.size(); ++index) {
    const bool variadic = hasVariadic && index + 1 == lambda.params.size();
    const auto source =
        variadic ? (groupedVariadic
                        ? zigzag::vortex::ClosureInputSource::AppliedRestGroups
                        : zigzag::vortex::ClosureInputSource::AppliedRest)
                 : zigzag::vortex::ClosureInputSource::Applied;
    frameInputs.push_back({.source = source, .index = index});
    if (defaultIndex < syntax.defaultParameterIndices.size() &&
        syntax.defaultParameterIndices[defaultIndex] == index) {
      frameInputs.push_back(
          {.source = zigzag::vortex::ClosureInputSource::AppliedPresence,
           .index  = index});
      ++defaultIndex;
    }
  }

  std::vector<std::optional<std::string>> formalNames;
  formalNames.reserve(lambda.params.size());
  for (const auto &parameter : lambda.params) {
    if (const auto *name = std::get_if<std::string>(&parameter.target);
        name && !name->empty())
      formalNames.emplace_back(*name);
    else
      formalNames.emplace_back(std::nullopt);
  }
  const auto closureDescriptor = vm_.makeClosureDescriptor(
      {.frameDescriptor    = *reserved,
       .captureStreamCount = captureSources.size(),
       .minFormalCount     = 0,
       .maxFormalCount     = lambda.params.size(),
       .frameInputs        = std::move(frameInputs),
       .variadicFormalIndex =
           hasVariadic ? std::optional{lambda.params.size() - 1} : std::nullopt,
       .formalNames = std::move(formalNames)});
  if (!closureDescriptor)
    throw std::invalid_argument(closureDescriptor.error().message);

  const CellRef create = emitOp(OpcodeKind::CreateClosure, "#CREATE_CLOSURE");
  emitInput(create, *closureDescriptor);
  for (const CellRef source : captureSources) emitInput(create, source);
  const CellRef handle = core_.arena().makeCell();
  emitOutput(create, handle);
  return handle;
}
} // namespace xanadu::vql
