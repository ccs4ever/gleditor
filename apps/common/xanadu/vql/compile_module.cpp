/**
 * @file compile_module.cpp
 * @brief A VQL compilation as a module (vortex-module-abi.md §11.1, §13.2):
 *        per-def Generator exports over closure descriptors, the query as a
 *        GraphEntry, and the refusals that keep a def that is not
 *        frame-eligible and closed out of a module.
 */
#include <algorithm>
#include <string>
#include <unordered_set>
#include <vector>

#include "common/xanadu/vortex/module_builder.hpp"
#include "common/xanadu/vortex/module_link.hpp"

#include "common/xanadu/vql/compiler.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"
#include <algorithm>
#include <map>

namespace xanadu::vql {

using zigzag::CellRef;
using zigzag::vortex::ClosureFrameInput;
using zigzag::vortex::ClosureInputSource;
using zigzag::vortex::FaultKind;
using zigzag::vortex::OpcodeKind;
namespace abi = zigzag::vortex::abi;

namespace {

[[nodiscard]] std::string joinAliases(const std::vector<std::string> &names) {
  std::string out;
  for (const auto &name : names) {
    if (!out.empty()) out += ", ";
    out += "$" + name;
  }
  return out;
}

[[nodiscard]] QueryErrorCategory categoryOf(const abi::Fault &fault) {
  switch (fault.kind) {
  case FaultKind::DuplicateExport:
  case FaultKind::Malformed:
    return QueryErrorCategory::Malformed;
  case FaultKind::Budget:
    return QueryErrorCategory::Budget;
  default:
    return QueryErrorCategory::Unsupported;
  }
}

template <class T> T checked(abi::Result<T> result) {
  if (!result)
    throw QueryRefusal(categoryOf(result.error()), result.error().message);
  if constexpr (!std::is_void_v<T>) return std::move(*result);
}

// A typed or destructured variadic is matched group by group, so a frame
// that any host can call takes its tail as one Groups port, as a lambda does.
[[nodiscard]] bool groupedRest(const DefDeclaration &definition) {
  if (definition.params.empty() || !definition.params.back().isVariadic)
    return false;
  const auto &rest = definition.params.back();
  return rest.type != nullptr ||
         std::holds_alternative<DestructurePattern>(rest.target);
}

} // namespace

std::vector<CellRef>
VQLCompiler::queueModuleExports(const CompilationOptions::ModuleBuild &build) {
  std::vector<CellRef> frames;
  frames.reserve(build.definitions.size());
  for (const auto &name : build.definitions) {
    const auto found = definitions_.find(name);
    if (found == definitions_.end())
      throw QueryRefusal(QueryErrorCategory::Unknown,
                         "no def named " + name + " to export");
    const auto refuse = [&name](const std::string &why) {
      throw QueryRefusal(QueryErrorCategory::Unsupported,
                         "def " + name + " is not exportable: " + why);
    };
    // A def that is not frame-eligible is lowered again at each call site,
    // so it has no entry a module could name (§11.1).
    if (!reusableFrameDefinitions_.contains(name)) {
      const auto reason = frameRefusalReasons_.find(name);
      refuse(reason != frameRefusalReasons_.end()
                 ? reason->second
                 : std::string{"it has no reusable frame"});
    }
    // Closed: nothing is read from a call site, because a host call has none.
    if (const auto captures = frameFreeCaptureNames_.find(name);
        captures != frameFreeCaptureNames_.end() && !captures->second.empty())
      refuse("it captures " + joinAliases(captures->second) +
             " from each call site");
    for (const auto *table : {&frameRequiredDefaultCaptureBindings_,
                              &frameConditionalRequiredDefaultCaptureBindings_,
                              &frameOmittedRestRequiredDefaultCaptureBindings_})
      if (const auto aliases = table->find(name);
          aliases != table->end() && !aliases->second.empty())
        refuse("its defaults read " + joinAliases(aliases->second) +
               " from each call site");
    if (const auto functors = frameFunctorFormalIndices_.find(name);
        functors != frameFunctorFormalIndices_.end() &&
        !functors->second.empty())
      refuse("it takes a path functor argument, which each call site binds "
             "while compiling");

    const FrameDefinitionKey key{
        .name = name, .runtimeRestGroups = groupedRest(found->second)};
    if (const auto state = frameDefinitions_.find(key);
        state != frameDefinitions_.end()) {
      frames.push_back(state->second.descriptor);
      continue;
    }
    if (frameDefinitions_.size() >= maxNamedFrameVariants_)
      throw QueryRefusal(QueryErrorCategory::Budget,
                         "named frame variant budget exhausted for " + name);
    const auto reserved = vm_.reserveFrameDescriptor();
    if (!reserved) throw std::invalid_argument(reserved.error().message);
    frameDefinitions_.emplace(
        key, FrameDefinitionState{.descriptor = *reserved, .queued = true});
    pendingFrameDefinitions_.push_back(key);
    frames.push_back(*reserved);
  }
  return frames;
}

namespace {

/// The signature of a def's type: one value, `Stream<T>` several, `T?` at most
/// one. A type a signature has no name for is any value.
struct TypedValues {
  abi::SignatureType type;
  abi::AnswerCount count{abi::AnswerCount::One};
};
TypedValues valuesOf(const TypeExpr &declared) {
  using Kind                = abi::SignatureType::Kind;
  constexpr auto kAnyValues = abi::AnswerCount::Any;
  if (declared.unionType.members.size() != 1)
    return {.type = {}, .count = kAnyValues};
  const auto &member = declared.unionType.members.front();
  if (const auto *grouped =
          std::get_if<std::shared_ptr<TypeExpr>>(&member.kind);
      grouped != nullptr && *grouped && !member.isOptional)
    return valuesOf(**grouped);
  if (const auto *generic = std::get_if<GenericType>(&member.kind)) {
    if (generic->name != "Stream" || generic->args.size() != 1 ||
        !generic->args.front())
      return {.type = {}, .count = kAnyValues};
    return {.type = valuesOf(*generic->args.front()).type, .count = kAnyValues};
  }
  TypedValues out{.type  = {},
                  .count = member.isOptional ? abi::AnswerCount::AtMostOne
                                             : abi::AnswerCount::One};
  if (const auto *basic = std::get_if<BasicType>(&member.kind))
    switch (basic->kind) {
    case BasicType::Kind::Int:
      out.type.kind = Kind::Int;
      break;
    case BasicType::Kind::Float:
      out.type.kind = Kind::Float;
      break;
    case BasicType::Kind::String:
      out.type.kind = Kind::Str;
      break;
    case BasicType::Kind::Bool:
      out.type.kind = Kind::Bool;
      break;
    default:
      break;
    }
  return out;
}

/// The signature a def publishes: one whose every parameter and answer is
/// typed. A parameter that may be absent takes several values.
std::optional<abi::Signature> signatureOf(const DefDeclaration &definition) {
  if (!definition.returnType) return std::nullopt;
  abi::Signature out;
  for (const auto &parameter : definition.params) {
    if (!parameter.type || parameter.isVariadic || parameter.defaultValue)
      return std::nullopt;
    // The def itself checks a lazy value, when it reads one.
    if (parameter.isLazy) {
      out.parameters.emplace_back();
      continue;
    }
    auto values = valuesOf(*parameter.type);
    out.parameters.push_back(
        {.type    = std::move(values.type),
         .several = values.count != abi::AnswerCount::One});
  }
  auto answer = valuesOf(*definition.returnType);
  out.answer  = std::move(answer.type);
  out.count   = answer.count;
  return out;
}

} // namespace

abi::ModuleBuilder
VQLCompiler::recordModule(const CompilationOptions &options,
                          const std::vector<CellRef> &frames) {
  const auto &build = options.module.value();
  auto &arena       = core_.arena();
  auto builder =
      checked(abi::ModuleBuilder::create(core_, build.path, build.version));

  for (std::size_t index = 0; index < build.definitions.size(); ++index) {
    const auto &name       = build.definitions[index];
    const auto &definition = definitions_.at(name);
    // A closure descriptor over the frame hides the context port and the
    // presence flags, so the formals are the def's own parameters (§9.1).
    // Leading parameters with no default are required; VQL refuses a call
    // that omits one.
    const bool grouped = groupedRest(definition);
    const bool hasRest =
        !definition.params.empty() && definition.params.back().isVariadic;
    std::vector<ClosureFrameInput> inputs{
        {.source = ClosureInputSource::Context, .index = 0}};
    std::size_t required = 0;
    bool optionalSeen    = false;
    for (std::size_t formal = 0; formal < definition.params.size(); ++formal) {
      const auto &parameter = definition.params[formal];
      const bool rest       = hasRest && formal + 1 == definition.params.size();
      const auto source     = !rest     ? ClosureInputSource::Applied
                              : grouped ? ClosureInputSource::AppliedRestGroups
                                        : ClosureInputSource::AppliedRest;
      inputs.push_back({.source = source, .index = formal});
      if (parameter.defaultValue)
        inputs.push_back(
            {.source = ClosureInputSource::AppliedPresence, .index = formal});
      if (rest || parameter.defaultValue) optionalSeen = true;
      if (!optionalSeen) ++required;
    }
    const auto descriptor = vm_.makeClosureDescriptor(
        {.frameDescriptor    = frames[index],
         .captureStreamCount = 0,
         .minFormalCount     = required,
         .maxFormalCount     = definition.params.size(),
         .frameInputs        = std::move(inputs),
         .variadicFormalIndex =
             hasRest ? std::optional{definition.params.size() - 1}
                     : std::nullopt,
         // A named def takes positional actuals only (§11.1).
         .formalNames = std::nullopt});
    if (!descriptor)
      throw QueryRefusal(QueryErrorCategory::Unsupported,
                         "def " + name + ": " + descriptor.error().message);
    const auto entry = checked(builder.addDefinition(*descriptor));
    abi::Export record{.key            = name,
                       .kind           = abi::SymbolKind::Generator,
                       .definition     = entry,
                       .routine        = {},
                       .frameSignature = true};
    if (const auto signature = signatureOf(definition))
      record.payloads.push_back(abi::signaturePayload(core_, *signature));
    std::vector<bool> lazyFormals;
    for (const auto &parameter : definition.params)
      lazyFormals.push_back(parameter.isLazy);
    if (std::ranges::contains(lazyFormals, true))
      record.payloads.push_back(abi::lazyFormalsPayload(core_, lazyFormals));
    checked(builder.addExport(record));
  }

  if (build.entry) {
    const auto entry = checked(builder.addDefinition(entryOp_.value()));
    abi::Export record{.key        = std::string{"main"},
                       .kind       = abi::SymbolKind::GraphEntry,
                       .definition = entry};
    for (const CellRef slot : lastResultCells_)
      record.outputs.push_back(checked(builder.addDefinition(slot)));
    // The cells the query was handed are data bindings, not code: a record
    // per binding, in name order, of reference cells naming the bound cells.
    // The closure walk follows them, so a binding that cannot travel with
    // the module refuses at finish (§11.1).
    std::vector<std::pair<std::string, std::vector<CellRef>>> bindings;
    if (!options.contextCells.empty())
      bindings.emplace_back(".", options.contextCells);
    for (const auto &[name, cells] : options.initialBindings)
      bindings.emplace_back(name, cells);
    std::ranges::sort(bindings, {}, &decltype(bindings)::value_type::first);
    if (!bindings.empty()) {
      const auto &dims   = core_.dims();
      const CellRef root = arena.makeCell();
      std::optional<CellRef> previous;
      for (const auto &[name, cells] : bindings) {
        const CellRef binding = arena.makeCell(std::string_view{name});
        zigzag::expectWritten(
            previous ? arena.link(*previous, dims.step, false, binding)
                     : arena.link(root, dims.values, false, binding));
        previous = binding;
        std::optional<CellRef> last;
        for (const CellRef cell : cells) {
          const auto reference = core_.makeReference(cell);
          if (!reference)
            throw QueryRefusal(QueryErrorCategory::Unsupported,
                               "data binding $" + name +
                                   " names a cell that cannot be referenced");
          zigzag::expectWritten(
              last ? arena.link(*last, dims.step, false, *reference)
                   : arena.link(binding, dims.values, false, *reference));
          last = *reference;
        }
      }
      record.payloads.push_back({.namespaceId = "vql.data-bindings",
                                 .version     = 1,
                                 .required    = false,
                                 .root        = root,
                                 .opaque      = {}});
    }
    checked(builder.addExport(record));
  }

  // Each imported call site is a LinkedCall whose holder names a binding row
  // of the dependency (OAF-23): one dependency per module, one binding per
  // distinct key, then a link site per call.
  if (!pendingLinkSites_.empty()) {
    std::vector<abi::ModuleId> order;
    std::map<abi::ModuleId, std::vector<abi::ExportKey>> keys;
    for (const auto &site : pendingLinkSites_) {
      auto [it, fresh] = keys.try_emplace(site.id);
      if (fresh) order.push_back(site.id);
      if (std::ranges::find(it->second, site.key) == it->second.end())
        it->second.push_back(site.key);
    }
    for (const auto &id : order) {
      std::vector<abi::ImportBinding> bindings;
      for (const auto &key : keys.at(id))
        bindings.push_back({.remote = abi::ExportKey{key}, .localAlias = {}});
      checked(builder.addDependency(id, bindings));
    }
    for (const auto &site : pendingLinkSites_)
      checked(
          builder.addLinkSite(site.holder, site.id, abi::ExportKey{site.key}));
  }

  bool contracts = false;
  bool tailCalls = false;
  for (const CellRef op : allOps_) {
    checked(builder.addOp(op));
    const auto kind = vm_.getOpcodeKind(op);
    contracts       = contracts || kind == OpcodeKind::MatchContract ||
                kind == OpcodeKind::RequireContract;
    tailCalls = tailCalls || (kind && zigzag::vortex::isTailCall(*kind));
  }
  // A module that holds a tail row requires ext.tail-call (OAF-34); one that
  // holds none is unchanged in id and cost.
  if (tailCalls)
    checked(builder.addExtension(
        std::string{zigzag::vortex::kTailCallExtension}, true));
  // A tail application of a closure that may return a Cell relies on the VM
  // returning it as a stream (TAILGEN-b); a `$self`-only module does not.
  if (cellResultTailEmitted_)
    checked(builder.addExtension(
        std::string{zigzag::vortex::kTailCallCellResultExtension}, true));
  // The contract opcodes run through the executor VQL installs (§7.9).
  if (contracts)
    checked(builder.addService({.service    = "vql.contract-executor",
                                .minVersion = 1,
                                .required   = true}));
  return builder;
}

DefinitionsModule compileDefinitions(VQLCompiler &compiler,
                                     const QueryExpression &query,
                                     const std::string &path,
                                     const std::string &version,
                                     CompilationOptions options) {
  const auto compile = [&](std::vector<std::string> names) {
    options.module = CompilationOptions::ModuleBuild{
        .path = path, .version = version, .definitions = std::move(names)};
    return compiler.compile(query, options);
  };
  std::vector<std::string> names;
  for (const auto &definition : query.defs) names.push_back(definition.name);
  DefinitionsModule out{.compiled = compile(names), .leftOut = {}};
  if (out.compiled.success) return out;
  // One that cannot be exported keeps the others from being, so each is tried
  // by itself.
  std::erase_if(names, [&](const std::string &name) {
    auto alone = compile({name});
    if (!alone.success)
      out.leftOut.push_back(
          {.name = name, .why = std::move(alone.errorMessage)});
    return !alone.success;
  });
  if (!names.empty()) out.compiled = compile(names);
  return out;
}

} // namespace xanadu::vql
