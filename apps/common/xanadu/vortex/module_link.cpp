/**
 * @file module_link.cpp
 * @brief Reading and resolving a LinkedCall's binding row (OAF-23).
 */
#include "common/xanadu/vortex/module_link.hpp"

#include <algorithm>
#include <format>
#include <ranges>
#include <unordered_set>
#include <vector>

#include "common/xanadu/vortex/module_loader.hpp"
#include "common/xanadu/vortex/opcode_kind.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"

namespace zigzag::vortex::abi {
namespace {

[[nodiscard]] Fault descriptorFault(std::string message) {
  return malformed(RefusalReason::MalformedDescriptor, std::move(message));
}

/// The first cell of the `+d.step` chain @p cell sits on.
[[nodiscard]] CellRef chainHead(const ArenaManifold &arena, CellRef cell,
                                const DimRef step) {
  for (std::size_t guard = 0; guard < (std::size_t{1} << 20U); ++guard) {
    const auto before = arena.linked(cell, step, DimVector::NEG);
    if (!before) return cell;
    cell = *before;
  }
  return cell;
}

/// The owner whose `+dim` neighbour heads @p cell's chain.
[[nodiscard]] std::optional<CellRef> chainOwner(const ArenaManifold &arena,
                                                const CellRef cell,
                                                const DimRef dim,
                                                const DimRef step) {
  return arena.linked(chainHead(arena, cell, step), dim, DimVector::NEG);
}

[[nodiscard]] Fault
linkFault(const SymbolRef &target, const std::string &subject,
          const LinkRefusal why, const std::optional<ModuleId> current,
          const std::optional<ModuleRevocationReason> reason,
          const std::string &targetPath) {
  std::string message =
      subject + " " + (targetPath.empty() ? std::string{} : targetPath + " ") +
      target.module.hex() + ": ";
  if (why == LinkRefusal::Revoked) {
    message += "revoked (" +
               std::string(revocationReasonName(
                   reason.value_or(ModuleRevocationReason::Withdrawn))) +
               ")";
    if (current) message += ", superseded by " + current->hex();
  } else if (current) {
    message += "superseded by " + current->hex();
  } else {
    message += "superseded: no module is current at its path";
  }
  return Fault{.kind    = FaultKind::Unresolved,
               .detail  = LinkDetail{.target  = target.module,
                                     .why     = why,
                                     .current = current,
                                     .reason  = reason},
               .blame   = target,
               .message = std::move(message)};
}

} // namespace

std::optional<Fault>
versionRefusal(const VortexCore &core, const ModuleDimensions &dims,
               const std::optional<CellRef> module, const SymbolRef &target,
               const std::string &subject,
               const RevocationList::Snapshot *revocations) {
  // A module whose publication is gone has no path, so it is superseded.
  const std::string path =
      module ? std::string{core.arena().textOf(*module)} : std::string{};
  if (revocations != nullptr)
    if (const auto *revoked = revocations->find(target.module))
      return linkFault(target, subject, LinkRefusal::Revoked,
                       revoked->supersededBy, revoked->reason, path);
  const auto latest = findModuleByPath(core, path);
  if (latest && *latest == module) return std::nullopt;
  return linkFault(
      target, subject, LinkRefusal::Superseded,
      latest ? recordedModuleId(core, dims, *latest) : std::nullopt, {}, path);
}

Result<LinkSite> readLinkSite(const VortexCore &core,
                              const ModuleDimensions &dims,
                              const CellRef binding) {
  const auto &arena = core.arena();
  const DimRef step = core.dims().step;
  if (!arena.contains(binding))
    return std::unexpected(descriptorFault(
        "binding row " + std::to_string(binding) + " is not in the arena"));
  const auto record =
      chainOwner(arena, binding, dims[ModuleDim::Binding], step);
  if (!record)
    return std::unexpected(
        descriptorFault("cell " + std::to_string(binding) +
                        " is not a binding row of a dependency record"));
  const auto module =
      chainOwner(arena, *record, dims[ModuleDim::Dependency], step);
  if (!module)
    return std::unexpected(descriptorFault(
        "dependency record " + std::to_string(*record) +
        " does not hang from a module's d.module.dependency chain"));
  const auto target = ModuleId::fromHex(arena.textOf(*record));
  if (!target)
    return std::unexpected(
        descriptorFault("dependency record " + std::to_string(*record) +
                        " does not hold 64 lowercase hex characters"));
  LinkSite site{.caller     = *module,
                .callerPath = arena.textOf(*module),
                .target     = *target,
                .key        = ExportKey{arena.textOf(binding)}};
  if (const auto alias =
          arena.linked(binding, dims[ModuleDim::Alias], DimVector::POS))
    site.localAlias = arena.textOf(*alias);
  if (const auto signature =
          arena.linked(binding, dims[ModuleDim::Signature], DimVector::POS))
    site.signature = arena.textOf(*signature);
  if (const auto arity =
          arena.linked(binding, dims[ModuleDim::Arity], DimVector::POS)) {
    const auto value = arena.asInt64(*arity);
    if (!value || *value < 0)
      return std::unexpected(descriptorFault("the arity row of binding " +
                                             arena.textOf(binding) +
                                             " is not a non-negative Int64"));
    site.key = PredicateKey{.name  = arena.textOf(binding),
                            .arity = static_cast<std::size_t>(*value)};
  }
  return site;
}

namespace {

/// The module @p binding links, once the version rule and @p revocations
/// pass: the generation current at the dependency's path and not revoked.
struct CurrentTarget {
  LinkSite site;
  CellRef module;
};
[[nodiscard]] Result<CurrentTarget>
currentTarget(const VortexCore &core, const ModuleDimensions &dims,
              const CellRef binding,
              const RevocationList::Snapshot *revocations) {
  auto site = readLinkSite(core, dims, binding);
  if (!site) return std::unexpected(std::move(site.error()));

  const auto module = findModuleById(core, dims, site->target);
  if (!module)
    return std::unexpected(
        Fault{.kind    = FaultKind::MissingModule,
              .detail  = {},
              .blame   = SymbolRef{.module = site->target, .key = site->key},
              .message = site->callerPath + " links " + site->target.hex() +
                         ", which is not published here"});
  if (auto refusal =
          versionRefusal(core, dims, *module,
                         SymbolRef{.module = site->target, .key = site->key},
                         site->callerPath + " links", revocations))
    return std::unexpected(std::move(*refusal));
  return CurrentTarget{.site = std::move(*site), .module = *module};
}

} // namespace

Result<ResolvedLink> resolveLink(const VortexVM &vm,
                                 const ModuleDimensions &dims,
                                 const CellRef binding,
                                 const RevocationList::Snapshot *revocations) {
  auto target = currentTarget(vm.core(), dims, binding, revocations);
  if (!target) return std::unexpected(std::move(target.error()));
  return resolveCallTarget(vm, dims, target->module, target->site.key,
                           target->site.callerPath);
}

Result<CellRef> exportValue(const VortexCore &core,
                            const ModuleDimensions &dims, const CellRef module,
                            const ExportKey &key,
                            const std::string_view payload,
                            const std::string &caller) {
  const std::string path = core.arena().textOf(module);
  auto symbol            = resolveExport(core, dims, module, key);
  if (!symbol) return std::unexpected(std::move(symbol.error()));
  const auto root = payload.empty() ? exportEntry(core, *symbol)
                                    : payloadRoot(core, dims, *symbol, payload);
  if (!root)
    return std::unexpected(fault(
        FaultKind::Unsupported,
        caller + " links the value of " + keyName(key) + " of " + path +
            (payload.empty()
                 ? std::string{", which names no definition"}
                 : ", which carries no " + std::string{payload} + " payload")));
  return *root;
}

Result<CellRef> resolveValueLink(const VortexCore &core,
                                 const ModuleDimensions &dims,
                                 const CellRef binding,
                                 const std::string_view payload,
                                 const RevocationList::Snapshot *revocations) {
  auto target = currentTarget(core, dims, binding, revocations);
  if (!target) return std::unexpected(std::move(target.error()));
  return exportValue(core, dims, target->module, target->site.key, payload,
                     target->site.callerPath);
}

std::vector<ValueSite> valueSitesOf(const VortexCore &core,
                                    const ModuleDimensions &dims,
                                    const CellRef module) {
  std::vector<ValueSite> out;
  const auto &arena = core.arena();
  const auto record =
      arena.linked(module, dims[ModuleDim::Ops], DimVector::POS);
  if (!record) return out;
  for (auto member = arena.linked(*record, core.dims().values, DimVector::POS);
       member;
       member = arena.linked(*member, core.dims().step, DimVector::POS)) {
    const auto op = arena.handleTarget(*member);
    if (!op || arena.asInt64(*op) !=
                   static_cast<std::int64_t>(OpcodeKind::LinkedValue))
      continue;
    const auto inputs = core.inputsOf(*op);
    if (inputs.size() < 3) continue;
    const auto target = core.referenceTarget(inputs[1]);
    const auto flags  = arena.asInt64(inputs[0]);
    if (!target || !flags) continue;
    out.push_back(ValueSite{.op      = *op,
                            .flags   = *flags,
                            .target  = *target,
                            .payload = arena.textOf(inputs[2])});
  }
  return out;
}

PayloadBlock lazyFormalsPayload(VortexCore &core,
                                const std::vector<bool> &formals) {
  std::string letters;
  for (const bool lazy : formals) letters += lazy ? 'l' : 's';
  return PayloadBlock{.namespaceId = std::string{kLazyFormalsPayload},
                      .version     = kLazyFormalsVersion,
                      .required    = false,
                      .root        = core.arena().makeCell(letters),
                      .opaque      = std::nullopt};
}

namespace {

Result<ResolvedLink> resolveCallee(const VortexVM &vm,
                                   const ModuleDimensions &dims,
                                   const CellRef module, const ExportKey &key,
                                   const std::string &caller) {
  const auto &core       = vm.core();
  const std::string path = core.arena().textOf(module);
  auto symbol            = resolveExport(core, dims, module, key);
  if (!symbol) return std::unexpected(std::move(symbol.error()));
  auto info = readModuleInfo(vm, dims, module);
  if (!info) return std::unexpected(std::move(info.error()));
  const auto exported = std::ranges::find(info->exports, key, &ExportInfo::key);
  if (exported == info->exports.end())
    return std::unexpected(
        fault(FaultKind::MissingSymbol, path + " exports no " + keyName(key)));
  const auto unsupported = [&](const std::string &why) {
    return std::unexpected(
        fault(FaultKind::Unsupported, caller + " links export " + keyName(key) +
                                          " of " + path + ", " + why));
  };
  if (exported->kind != SymbolKind::Routine &&
      exported->kind != SymbolKind::Generator &&
      exported->kind != SymbolKind::Fragment &&
      exported->kind != SymbolKind::PredicateSet)
    return unsupported(
        exported->kind == SymbolKind::Data
            ? "which is data or a declaration; nothing calls it"
            : "a " + std::string(symbolKindName(exported->kind)) +
                  "; a linked call enters a Routine, a Generator, a "
                  "Fragment or a PredicateSet");
  const auto entry = exportEntry(core, *symbol);
  if (!entry) return unsupported("which names no entry");
  // A predicate's clauses are data, compiled for the instance that calls it;
  // every argument is passed, an open one as an unbound variable.
  if (const auto *predicate = std::get_if<PredicateKey>(&key))
    return ResolvedLink{.module      = module,
                        .symbol      = *symbol,
                        .descriptor  = *entry,
                        .kind        = exported->kind,
                        .form        = CallForm::Closure,
                        .minFormals  = predicate->arity,
                        .maxFormals  = predicate->arity,
                        .variadic    = false,
                        .resultPorts = 1,
                        .image       = true};
  // Image code: a fragment, or a wing-bound routine or generator, runs from
  // the calling instance's image of the module (§6.4).
  const auto imageCall =
      [&](const RoutineDescriptor &routine) -> Result<ResolvedLink> {
    if (!routine.captures.empty())
      return unsupported("whose routine takes captures");
    if (std::ranges::any_of(routine.parameters, [](const auto &formal) {
          return formal.presence != Presence::Required;
        }))
      return unsupported("whose image routine has an optional formal");
    return ResolvedLink{.module      = module,
                        .symbol      = *symbol,
                        .descriptor  = *entry,
                        .kind        = exported->kind,
                        .form        = CallForm::Closure,
                        .minFormals  = routine.parameters.size(),
                        .maxFormals  = routine.parameters.size(),
                        .variadic    = false,
                        .resultPorts = 1,
                        .image       = true};
  };
  if (exported->kind == SymbolKind::Fragment) {
    auto routine = deriveFragment(core, *entry);
    if (!routine) return std::unexpected(std::move(routine.error()));
    return imageCall(*routine);
  }
  if (!exported->routine) return unsupported("which has no routine descriptor");
  if (exported->routine->convention == CallConvention::WingRoutine)
    return imageCall(*exported->routine);
  if (exported->routine->convention != CallConvention::FrameRoutine)
    return unsupported("whose convention is not a frame, closure or wing "
                       "routine");
  if (!exported->routine->captures.empty())
    return unsupported("whose routine takes captures");
  const CellRef descriptor =
      signatureDescriptor(core, dims, *symbol).value_or(*entry);
  ResolvedLink out{.module     = module,
                   .symbol     = *symbol,
                   .descriptor = descriptor,
                   .kind       = exported->kind};
  if (const auto frame = vm.frameDescriptor(descriptor)) {
    out.form        = CallForm::Frame;
    out.minFormals  = frame->argumentPorts.size();
    out.maxFormals  = frame->argumentPorts.size();
    out.resultPorts = frame->resultPorts.size();
    out.variadic    = false;
    return out;
  }
  const auto closure = vm.closureDescriptor(descriptor);
  if (!closure) return unsupported("which has no frame or closure descriptor");
  if (closure->captureStreamCount != 0)
    return unsupported("whose closure descriptor takes captures");
  out.form        = CallForm::Closure;
  out.minFormals  = closure->minFormalCount;
  out.maxFormals  = closure->maxFormalCount;
  out.resultPorts = 1;
  out.variadic    = closure->variadicFormalIndex.has_value();
  out.lazyAnswers = std::ranges::any_of(
      closure->frameInputs, [](const ClosureFrameInput &input) {
        return input.source == ClosureInputSource::AnswerMode;
      });
  return out;
}

} // namespace

Result<std::optional<Signature>>
publishedSignature(const VortexCore &core, const ModuleDimensions &dims,
                   const CellRef symbol) {
  const auto text = payloadRoot(core, dims, symbol, kSignaturePayload);
  if (!text) return std::optional<Signature>{};
  auto read = parseSignature(core.arena().textOf(*text));
  if (!read)
    return std::unexpected(
        fault(FaultKind::Malformed, "the export's " + read.error()));
  return std::optional{*std::move(read)};
}

Result<ResolvedLink> resolveCallTarget(const VortexVM &vm,
                                       const ModuleDimensions &dims,
                                       const CellRef module,
                                       const ExportKey &key,
                                       const std::string &caller) {
  auto link = resolveCallee(vm, dims, module, key, caller);
  if (!link) return link;
  if (const auto root =
          payloadRoot(vm.core(), dims, link->symbol, kLazyFormalsPayload))
    for (const char letter : vm.core().arena().textOf(*root))
      link->lazyFormals.push_back(letter == 'l');
  return link;
}
Result<ImportTarget> findImportTarget(const VortexVM &vm,
                                      const ModulePath &path,
                                      const ExportKey &key,
                                      const std::string &caller) {
  const auto &core = vm.core();
  const auto dims  = findModuleDimensions(core);
  const auto module =
      dims ? findModuleByPath(core, path) : std::optional<CellRef>{};
  if (!module)
    return std::unexpected(
        fault(FaultKind::MissingModule, "no module at path \"" + path + "\""));
  const auto id = recordedModuleId(core, *dims, *module);
  if (!id)
    return std::unexpected(
        fault(FaultKind::Malformed,
              "the module at \"" + path + "\" records no module id"));
  const auto targetOf = [&](const ExportKey &named) -> Result<ImportTarget> {
    auto link = resolveCallTarget(vm, *dims, *module, named, caller);
    if (!link) return std::unexpected(std::move(link.error()));
    auto signature = publishedSignature(core, *dims, link->symbol);
    if (!signature) return std::unexpected(std::move(signature.error()));
    return ImportTarget{.link      = *link,
                        .id        = *id,
                        .path      = path,
                        .key       = named,
                        .overloads = {},
                        .signature = *std::move(signature)};
  };
  const auto *name = std::get_if<std::string>(&key);
  if (name == nullptr) return targetOf(key);
  const auto info = readModuleInfo(vm, *dims, *module);
  if (!info) return std::unexpected(info.error());
  const auto same = std::ranges::find(info->exports, key, &ExportInfo::key);
  if (same != info->exports.end()) {
    const ExportKey cells{viewCellsKey(*name)};
    if (same->kind == SymbolKind::View &&
        std::ranges::contains(info->exports, cells, &ExportInfo::key))
      return targetOf(cells);
    return targetOf(key);
  }
  std::vector<PredicateKey> predicates;
  for (const auto &exported : info->exports)
    if (const auto *predicate = std::get_if<PredicateKey>(&exported.key);
        predicate != nullptr && predicate->name == *name)
      predicates.push_back(*predicate);
  if (predicates.empty()) {
    if (const auto why = vm.whyLeftOut(path, *name))
      return std::unexpected(
          fault(FaultKind::MissingSymbol,
                std::format("{} does not export {}: {}", path, *name, *why)));
    return targetOf(key);
  }
  std::ranges::sort(predicates, {}, &PredicateKey::arity);
  auto first = targetOf(predicates.front());
  if (!first) return first;
  for (const auto &predicate : predicates | std::views::drop(1)) {
    auto other = targetOf(predicate);
    if (!other) return other;
    first->overloads.push_back(std::move(*other));
  }
  return first;
}

const ImportTarget &
ImportTarget::forArguments(const std::size_t arguments) const noexcept {
  if (link.minFormals == arguments) return *this;
  const auto found = std::ranges::find_if(overloads, [&](const auto &other) {
    return other.link.minFormals == arguments;
  });
  return found == overloads.end() ? *this : *found;
}

std::string viewCellsKey(const std::string_view name) {
  return std::string{name} + ".cells";
}
std::string viewListKey(const std::string_view name) {
  return std::string{name} + ".list";
}

namespace {

/// Whether @p module's code runs only in an instance: it, or a module its
/// linked calls enter, calls image code or reads a value with state. A link
/// that does not resolve is left to the call that meets it.
bool needsInstance(const VortexVM &vm, const ModuleDimensions &dims,
                   const CellRef module) {
  std::vector<CellRef> pending{module};
  std::unordered_set<CellRef> seen;
  while (!pending.empty()) {
    const CellRef next = pending.back();
    pending.pop_back();
    if (!seen.insert(next).second) continue;
    if (std::ranges::any_of(valueSitesOf(vm.core(), dims, next),
                            [](const auto &site) {
                              return (site.flags & kLinkedValueInstance) != 0;
                            }))
      return true;
    for (const CellRef site : linkSitesOf(vm.core(), dims, next)) {
      const auto link = resolveLink(vm, dims, site, nullptr);
      if (!link) continue;
      if (link->image) return true;
      pending.push_back(link->module);
    }
  }
  return false;
}

} // namespace

Result<void> preparePlainCall(VortexVM &vm, const ImportTarget &target) {
  const auto dims = findModuleDimensions(vm.core());
  if (!dims || !needsInstance(vm, *dims, target.link.module)) return {};
  if (auto refused = vm.preparePlainImage(target.link.module))
    return std::unexpected(
        fault(FaultKind::Unsupported,
              target.path + " " + keyName(target.key) + ": " + *refused));
  return {};
}

Result<CellRef> plainImageLink(VortexVM &vm, const ImportTarget &target) {
  auto &core      = vm.core();
  auto &arena     = core.arena();
  const auto dims = findModuleDimensions(core);
  if (!dims)
    return std::unexpected(
        fault(FaultKind::MissingModule, "this core holds no modules"));
  const auto module = findModuleById(core, *dims, target.id);
  if (!module)
    return std::unexpected(fault(FaultKind::MissingModule,
                                 target.path + " is not published here"));
  const std::string &name = keyName(target.key);
  if (auto refused = vm.preparePlainImage(*module))
    return std::unexpected(fault(FaultKind::Unsupported,
                                 target.path + " " + name + ": " + *refused));
  const CellRef caller  = arena.makeCell("a plain run");
  const CellRef record  = arena.makeCell(target.id.hex());
  const CellRef binding = arena.makeCell(name);
  if (const auto *predicate = std::get_if<PredicateKey>(&target.key))
    zigzag::expectWritten(arena.link(
        binding, (*dims)[ModuleDim::Arity], DimVector::POS,
        arena.makeScalarCell(static_cast<std::int64_t>(predicate->arity))));
  zigzag::expectWritten(arena.link(caller, (*dims)[ModuleDim::Dependency],
                                   DimVector::POS, record));
  zigzag::expectWritten(
      arena.link(record, (*dims)[ModuleDim::Binding], DimVector::POS, binding));
  const auto holder = core.makeReference(binding);
  if (!holder)
    return std::unexpected(
        fault(FaultKind::Malformed, "the call's binding has no reference"));
  return *holder;
}

Result<CellRef> plainValueLink(VortexVM &vm, const ModuleId &id,
                               const ModulePath &path, const std::string &key,
                               const std::string_view payload) {
  auto &core      = vm.core();
  auto &arena     = core.arena();
  const auto dims = findModuleDimensions(core);
  if (!dims)
    return std::unexpected(
        fault(FaultKind::MissingModule, "this core holds no modules"));
  if (!findModuleById(core, *dims, id))
    return std::unexpected(
        fault(FaultKind::MissingModule, path + " is not published here"));
  const CellRef caller  = arena.makeCell("a plain run");
  const CellRef record  = arena.makeCell(id.hex());
  const CellRef binding = arena.makeCell(key);
  zigzag::expectWritten(arena.link(caller, (*dims)[ModuleDim::Dependency],
                                   DimVector::POS, record));
  zigzag::expectWritten(
      arena.link(record, (*dims)[ModuleDim::Binding], DimVector::POS, binding));
  if (auto refused = vm.preparePlainValue(binding, payload))
    return std::unexpected(
        fault(FaultKind::Unsupported, path + " " + key + ": " + *refused));
  const auto holder = core.makeReference(binding);
  if (!holder)
    return std::unexpected(
        fault(FaultKind::Malformed, "the value's binding has no reference"));
  return *holder;
}

std::vector<CellRef> bindingRowsOf(const VortexCore &core,
                                   const ModuleDimensions &dims,
                                   const CellRef module) {
  std::vector<CellRef> out;
  const auto &arena = core.arena();
  const DimRef step = core.dims().step;
  for (auto record =
           arena.linked(module, dims[ModuleDim::Dependency], DimVector::POS);
       record; record = arena.linked(*record, step, DimVector::POS))
    for (auto binding =
             arena.linked(*record, dims[ModuleDim::Binding], DimVector::POS);
         binding; binding = arena.linked(*binding, step, DimVector::POS))
      out.push_back(*binding);
  return out;
}

std::vector<CellRef> linkSitesOf(const VortexCore &core,
                                 const ModuleDimensions &dims,
                                 const CellRef module) {
  std::vector<CellRef> out;
  const auto &arena = core.arena();
  const auto record =
      arena.linked(module, dims[ModuleDim::Ops], DimVector::POS);
  if (!record) return out;
  auto member = arena.linked(*record, core.dims().values, DimVector::POS);
  while (member) {
    const auto kind = [&](const CellRef op) {
      const auto raw = arena.asInt64(op);
      return raw &&
             (*raw == static_cast<std::int64_t>(OpcodeKind::LinkedCall) ||
              *raw == static_cast<std::int64_t>(OpcodeKind::LinkedCallEach));
    };
    if (const auto op = arena.handleTarget(*member); op && kind(*op)) {
      const auto inputs = core.inputsOf(*op);
      if (!inputs.empty())
        if (const auto binding = core.referenceTarget(inputs.front()))
          out.push_back(*binding);
    }
    member = arena.linked(*member, core.dims().step, DimVector::POS);
  }
  return out;
}

} // namespace zigzag::vortex::abi
