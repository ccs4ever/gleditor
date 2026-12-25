/**
 * @file compile_import.cpp
 * @brief `import "path" (name, ...);` in VQL (vortex-module-abi-extensions.md
 *        §9, OAF-23 step 2): a Routine or Generator export of another module
 *        called as a def is.
 *
 * A module build lowers each call to a LinkedCall whose holder becomes a
 * binding row of the module's manifest, so the link is part of the module's
 * identity and resolves only to the generation it names. A plain compile has
 * no manifest: the callee's descriptor is on this core, so the call enters it
 * directly, as the host's own call of an export does.
 */
#include <map>
#include <string>
#include <vector>

#include "common/xanadu/vortex/signed_call.hpp"
#include "common/xanadu/vql/compiler.hpp"
#include "common/xanadu/vql/invocation.hpp"
#include "common/xanadu/vql/lazy_syntax.hpp"

namespace xanadu::vql {

using zigzag::CellRef;
using zigzag::vortex::ClosureCallMode;
using zigzag::vortex::FramePortKind;
using zigzag::vortex::OpcodeKind;
namespace abi = zigzag::vortex::abi;

void VQLCompiler::resolveImports(const QueryExpression &query) {
  importedFunctions_.clear();
  importRequests_.clear();
  for (const auto &declaration : query.imports) {
    for (const auto &imported : declaration.names) {
      const auto &name = imported.local;
      if (definitions_.contains(name))
        throw QueryRefusal(QueryErrorCategory::Malformed,
                           "import of " + name + " from \"" +
                               declaration.modulePath +
                               "\" clashes with the def of that name");
      const abi::CalleeRequest request{.path     = declaration.modulePath,
                                       .imported = imported,
                                       .building = buildingModule_,
                                       .mode     = abi::AnswerMode::Keep,
                                       .caller   = "this query"};
      auto target = abi::bindImport(core_, vm_, request);
      if (!target) {
        const auto kind = target.error().kind;
        throw QueryRefusal(
            kind == zigzag::vortex::FaultKind::MissingModule ||
                    kind == zigzag::vortex::FaultKind::MissingSymbol
                ? QueryErrorCategory::Unknown
                : QueryErrorCategory::Unsupported,
            "import of " + name + " from \"" + declaration.modulePath +
                "\": " + target.error().message);
      }
      if (!importedFunctions_.emplace(name, std::move(target->target)).second)
        throw QueryRefusal(QueryErrorCategory::Malformed,
                           "duplicate import of " + name);
      importRequests_.insert_or_assign(name, request);
      allOps_.insert(allOps_.end(), target->instructions.begin(),
                     target->instructions.end());
      if (target->holder)
        pendingLinkSites_.push_back(
            {.holder = *target->holder, .id = target->id, .key = target->key});
    }
  }
}

bool VQLCompiler::isLinkedImageCall(const std::string &name) const {
  const auto found = importedFunctions_.find(name);
  return found != importedFunctions_.end() && found->second.link.image;
}

bool VQLCompiler::isLazyCall(const std::string &name) const {
  const auto found = importedFunctions_.find(name);
  return found != importedFunctions_.end() && found->second.link.lazyAnswers;
}

namespace {

/// The name @p argument is when it is one alone, as `_` or a function's: it
/// parses as a path over a dimension of that name.
std::optional<std::string_view> bareName(const ValueExpr &argument) {
  const auto *held =
      std::get_if<std::shared_ptr<PathExpression>>(&argument.kind);
  if (held == nullptr || *held == nullptr) return std::nullopt;
  const auto &path = **held;
  if (!path.implicitContext || path.isFunctor || path.steps.size() != 1 ||
      path.anchorProjection || path.shapeProjection || path.cloneTail)
    return std::nullopt;
  const auto &only = path.steps.front();
  if (only.derefMaster || !only.predicates.empty() ||
      !only.shapePredicates.empty() || only.projectionAfter ||
      only.rangeClamp || only.versionPin)
    return std::nullopt;
  const auto *step = std::get_if<SignedDimensionStep>(&only.selector);
  if (step == nullptr || step->isBidir ||
      step->direction != zigzag::DimVector::POS || !step->creates.empty())
    return std::nullopt;
  return step->dimName;
}

/// `_`, which leaves an argument of an imported predicate open.
bool isOpenArgument(const ValueExpr &argument) {
  return bareName(argument) == abi::kOpenArgument;
}

} // namespace

bool VQLCompiler::namesFunction(const ValueExpr &expression) const {
  const auto name = bareName(expression);
  return name && (importRequests_.contains(std::string{*name}) ||
                  definitions_.contains(std::string{*name}));
}

std::optional<CellRef>
VQLCompiler::compileNamedFunction(const ValueExpr &argument,
                                  const abi::SignatureType &type) {
  const auto name = bareName(argument);
  if (!name) return std::nullopt;
  const std::string function{*name};
  if (const auto request = importRequests_.find(function);
      request != importRequests_.end()) {
    auto made = abi::importedFunction(core_, vm_, request->second, &type);
    if (!made)
      throw QueryRefusal(QueryErrorCategory::Unsupported,
                         function + " as a function: " + made.error().message);
    allOps_.insert(allOps_.end(), made->instructions.begin(),
                   made->instructions.end());
    if (made->holder)
      pendingLinkSites_.push_back(
          {.holder = *made->holder, .id = made->id, .key = made->key});
    const CellRef create = emitOp(OpcodeKind::CreateClosure, "#CREATE_CLOSURE");
    emitInput(create, made->descriptor);
    const CellRef handle = core_.arena().makeCell();
    emitOutput(create, handle);
    return handle;
  }
  if (!definitions_.contains(function)) return std::nullopt;
  // A def is no closure, so a lambda that calls it stands for it.
  PathLambda lambda;
  FunctionInvocation call{.name = function, .args = {}, .argNames = {}};
  for (std::size_t i = 0; i + 1 < type.parts.size(); ++i) {
    const std::string parameter = "argument" + std::to_string(i + 1);
    lambda.params.push_back(LambdaParam{.target = parameter});
    call.args.push_back(ValueExpr{parameter});
    call.argNames.emplace_back();
  }
  lambda.body = std::make_shared<ValueExpr>(
      ValueExpr{std::make_shared<FunctionInvocation>(std::move(call))});
  return compileClosureLambda(lambda);
}

std::vector<CellRef> VQLCompiler::compileImportedCall(
    const std::string &name, const FunctionInvocation &invocation,
    const std::optional<CellRef> context, const bool ufcs, const bool each) {
  const auto &imported = importedFunctions_.at(name);
  // Only a predicate has several arities under one name, and a call of one
  // passes every argument, so the call's own count picks it; a path step may
  // pass the cell it stands on as the first.
  const auto written = invocation.args.size();
  const auto &exact  = imported.forArguments(written);
  const auto &target = exact.link.maxFormals == written || !ufcs || !context
                           ? exact
                           : imported.forArguments(written + 1);
  const auto &link   = target.link;
  if (invocation.isSliceRead)
    throw QueryRefusal(QueryErrorCategory::Unsupported,
                       "imported " + name + " does not support slice reads");
  requirePositionalArguments(invocation);
  // A signature says which arguments are functions to call; a function's name
  // alone stands for one there.
  const std::size_t receivers = written < link.maxFormals && ufcs ? 1 : 0;
  std::vector<std::optional<CellRef>> functions(written);
  for (std::size_t i = 0; i < written; ++i) {
    if (!target.signature ||
        i + receivers >= target.signature->parameters.size())
      break;
    const auto &type = target.signature->parameters[i + receivers].type;
    if (type.kind == abi::SignatureType::Kind::Function)
      functions[i] = compileNamedFunction(invocation.args[i], type);
  }
  for (std::size_t i = 0; i < written; ++i)
    if (!functions[i] && functorArgument(invocation.args[i]))
      throw QueryRefusal(QueryErrorCategory::Unsupported,
                         "imported " + name +
                             " takes values; a path functor is bound only by "
                             "a def compiled here");

  // Arguments belong to the caller's scope, evaluated in order, each
  // normalized before the next can rebind it.
  std::vector<CellRef> actuals;
  if (ufcs && context && link.maxFormals > invocation.args.size())
    actuals.push_back(normalizeFrameStream(std::vector{*context}));
  for (std::size_t i = 0; i < written; ++i) {
    const auto &argument = invocation.args[i];
    if (functions[i]) {
      actuals.push_back(normalizeFrameStream(std::vector{*functions[i]}));
      continue;
    }
    if (link.predicate() && isOpenArgument(argument)) {
      const CellRef make = emitOp(OpcodeKind::MakeVar, "#OPEN_ARGUMENT");
      const CellRef open = core_.arena().makeCell();
      emitOutput(make, open);
      actuals.push_back(normalizeFrameStream(std::vector{open}));
      continue;
    }
    const auto argumentContext =
        context.has_value() ? context : ambientContext_;
    // An argument written lazily goes unevaluated only to an export that
    // takes it so.
    const auto *written =
        std::get_if<std::shared_ptr<FunctionInvocation>>(&argument.kind);
    const bool lazy = written && *written && isLazyFunction((*written)->name) &&
                      !definitions_.contains((*written)->name);
    if (lazy && (*written)->name == kDelayCall &&
        !link.takesLazy(actuals.size())) {
      actuals.push_back(normalizeFrameStream(
          compileArgument((*written)->args.front(), argumentContext)));
      continue;
    }
    // Another module's routine reads a shape as cells, whether it is written
    // here or a name holds it.
    const bool named = namesBareVariable(argument);
    std::vector<CellRef> given;
    {
      const ShapeUseScope passed{*this, named, "a value here"};
      given = compileArgument(argument, argumentContext);
    }
    for (CellRef &cell : given) cell = answeredShape(cell, named);
    actuals.push_back(normalizeFrameStream(given));
  }
  if (actuals.size() < link.minFormals ||
      (!link.variadic && actuals.size() > link.maxFormals))
    throw QueryRefusal(
        QueryErrorCategory::Unsupported,
        "imported " + name + " from \"" + target.path + "\" takes " +
            (link.minFormals == link.maxFormals
                 ? std::to_string(link.minFormals)
                 : std::to_string(link.minFormals) + " to " +
                       std::to_string(link.maxFormals)) +
            " arguments; the call passes " + std::to_string(actuals.size()));

  // A plain run calls image code through a link site of its own, in a
  // scratch instance made for the run.
  const bool plainImage = link.image && !buildingModule_;
  const bool linked     = (buildingModule_ && !target.local) || plainImage;
  const auto linkedKind =
      each ? OpcodeKind::LinkedCallEach : OpcodeKind::LinkedCall;
  CellRef holder = zigzag::noCell;
  if (plainImage) {
    auto site = abi::plainImageLink(vm_, target);
    if (!site)
      throw QueryRefusal(QueryErrorCategory::Unsupported,
                         "imported " + name + ": " + site.error().message);
    holder = *site;
  } else {
    if (!buildingModule_ && !target.local)
      if (auto ready = abi::preparePlainCall(vm_, target); !ready)
        throw QueryRefusal(QueryErrorCategory::Unsupported,
                           "imported " + name + ": " + ready.error().message);
    holder = core_.arena().makeCell();
  }
  const auto label = std::string{linked ? "#LINKED_CALL " : "#IMPORT_CALL "} +
                     target.path + " " + name;
  // A def's typed parameter holds a guard while its body runs, and the VM
  // refuses a write under a guard outside a mutation group. Another language's
  // code writes its own cells as it works, so the call is one group, whose end
  // checks the guards. Answers taken one at a time outlive the call, which a
  // group cannot; a predicate's clauses write no cell but by unification.
  const auto guarded = [&](const auto &emitCall) {
    if (each || link.predicate()) {
      emitCall();
      return;
    }
    const CellRef group = beginMutationGroup("#IMPORT_CALL_GROUP");
    emitCall();
    endMutationGroup(group, "#IMPORT_CALL_GROUP_END");
  };
  if (link.form == abi::CallForm::Frame) {
    const auto frame = vm_.frameDescriptor(link.descriptor);
    if (!frame)
      throw QueryRefusal(QueryErrorCategory::Unsupported,
                         "imported " + name + ": " + frame.error().message);
    // A stream register is cleared before the call, which fills it.
    std::vector<CellRef> results;
    for (const auto &port : frame->resultPorts) {
      const bool stream = port.kind == FramePortKind::Stream;
      results.push_back(stream ? emitStreamClear() : core_.arena().makeCell());
      if (stream) dynamicStreams_.insert(results.back());
    }
    guarded([&] {
      const CellRef call =
          emitOp(linked ? linkedKind : OpcodeKind::InvokeFrame, label);
      emitInput(call, linked ? holder : link.descriptor);
      for (const CellRef actual : actuals) emitInput(call, actual);
      for (const CellRef result : results) emitOutput(call, result);
    });
    if (linked && !plainImage)
      pendingLinkSites_.push_back(
          {.holder = holder, .id = target.id, .key = target.key});
    lastResultCells_ = results;
    return results;
  }

  const std::vector<CellRef> contextValues =
      context ? std::vector{*context} : std::vector<CellRef>{};
  const CellRef contextStream = normalizeFrameStream(contextValues);
  CellRef callee              = holder;
  if (!linked) {
    const CellRef create = emitOp(OpcodeKind::CreateClosure, "#CREATE_CLOSURE");
    emitInput(create, link.descriptor);
    callee = core_.arena().makeCell();
    emitOutput(create, callee);
  }
  const CellRef result = core_.arena().makeCell();
  guarded([&] {
    const CellRef call =
        emitOp(linked ? linkedKind : OpcodeKind::ApplyClosure, label);
    emitInput(call, callee);
    // Answered one at a time, a list comes an element at a time, each when it
    // is asked for, and its parts when a step looks at them (ext.lazy). Any
    // other call takes all of the answer, evaluated in full.
    emitInputConstant(
        call, static_cast<std::int64_t>(ClosureCallMode::Explicit) |
                  (each && link.lazyAnswers ? zigzag::vortex::callAnswerLazy |
                                                  zigzag::vortex::callAnswerEach
                                            : 0));
    emitInput(call, contextStream);
    emitInputConstant(call, static_cast<std::int64_t>(actuals.size()));
    for (const CellRef actual : actuals) {
      emitInput(call, emitConstant(zigzag::vortex::CellValue(std::string{})));
      emitInput(call, actual);
    }
    emitOutput(call, result);
  });
  dynamicStreams_.insert(result);
  if (linked && !plainImage)
    pendingLinkSites_.push_back(
        {.holder = holder, .id = target.id, .key = target.key});
  lastResultCells_ = {result};
  return lastResultCells_;
}

} // namespace xanadu::vql
