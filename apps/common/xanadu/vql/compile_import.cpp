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
  for (const auto &declaration : query.imports) {
    for (const auto &name : declaration.names) {
      if (definitions_.contains(name))
        throw QueryRefusal(QueryErrorCategory::Malformed,
                           "import of " + name + " from \"" +
                               declaration.modulePath +
                               "\" clashes with the def of that name");
      auto target = abi::findImportTarget(vm_, declaration.modulePath,
                                          abi::ExportKey{name}, "this query");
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
      if (!importedFunctions_.emplace(name, std::move(*target)).second)
        throw QueryRefusal(QueryErrorCategory::Malformed,
                           "duplicate import of " + name);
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

std::vector<CellRef> VQLCompiler::compileImportedCall(
    const std::string &name, const FunctionInvocation &invocation,
    const std::optional<CellRef> context, const bool ufcs, const bool each) {
  const auto &target = importedFunctions_.at(name);
  const auto &link   = target.link;
  if (invocation.isSliceRead)
    throw QueryRefusal(QueryErrorCategory::Unsupported,
                       "imported " + name + " does not support slice reads");
  requirePositionalArguments(invocation);
  for (const auto &argument : invocation.args)
    if (functorArgument(argument))
      throw QueryRefusal(QueryErrorCategory::Unsupported,
                         "imported " + name +
                             " takes values; a path functor is bound only by "
                             "a def compiled here");

  // Arguments belong to the caller's scope, evaluated in order, each
  // normalized before the next can rebind it.
  std::vector<CellRef> actuals;
  if (ufcs && context && link.maxFormals > invocation.args.size())
    actuals.push_back(normalizeFrameStream(std::vector{*context}));
  for (const auto &argument : invocation.args) {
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
    actuals.push_back(
        normalizeFrameStream(compileArgument(argument, argumentContext)));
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
  const bool linked     = buildingModule_ || plainImage;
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
    holder = core_.arena().makeCell();
  }
  const auto label = std::string{linked ? "#LINKED_CALL " : "#IMPORT_CALL "} +
                     target.path + " " + name;
  if (link.form == abi::CallForm::Frame) {
    const auto frame = vm_.frameDescriptor(link.descriptor);
    if (!frame)
      throw QueryRefusal(QueryErrorCategory::Unsupported,
                         "imported " + name + ": " + frame.error().message);
    const CellRef call =
        emitOp(linked ? linkedKind : OpcodeKind::InvokeFrame, label);
    emitInput(call, linked ? holder : link.descriptor);
    for (const CellRef actual : actuals) emitInput(call, actual);
    std::vector<CellRef> results;
    for (const auto &port : frame->resultPorts) {
      const CellRef result = port.kind == FramePortKind::Stream
                                 ? emitStreamClear()
                                 : core_.arena().makeCell();
      emitOutput(call, result);
      if (port.kind == FramePortKind::Stream) dynamicStreams_.insert(result);
      results.push_back(result);
    }
    if (linked && !plainImage)
      pendingLinkSites_.push_back(
          {.holder = holder, .id = target.id, .key = name});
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
  const CellRef call =
      emitOp(linked ? linkedKind : OpcodeKind::ApplyClosure, label);
  emitInput(call, callee);
  // Answered one at a time, a list comes an element at a time, each when it is
  // asked for, and its parts when a step looks at them (ext.lazy). Any other
  // call takes all of the answer, evaluated in full.
  emitInputConstant(call, static_cast<std::int64_t>(ClosureCallMode::Explicit) |
                              (each && link.lazyAnswers
                                   ? zigzag::vortex::callAnswerLazy |
                                         zigzag::vortex::callAnswerEach
                                   : 0));
  emitInput(call, contextStream);
  emitInputConstant(call, static_cast<std::int64_t>(actuals.size()));
  for (const CellRef actual : actuals) {
    emitInput(call, emitConstant(zigzag::vortex::CellValue(std::string{})));
    emitInput(call, actual);
  }
  const CellRef result = core_.arena().makeCell();
  emitOutput(call, result);
  dynamicStreams_.insert(result);
  if (linked && !plainImage)
    pendingLinkSites_.push_back(
        {.holder = holder, .id = target.id, .key = name});
  lastResultCells_ = {result};
  return lastResultCells_;
}

} // namespace xanadu::vql
