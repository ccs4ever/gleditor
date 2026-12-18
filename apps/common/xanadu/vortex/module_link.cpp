/**
 * @file module_link.cpp
 * @brief Reading and resolving a LinkedCall's binding row (OAF-23).
 */
#include "common/xanadu/vortex/module_link.hpp"

#include <algorithm>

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
linkFault(const LinkSite &site, const LinkRefusal why,
          const std::optional<ModuleId> current,
          const std::optional<ModuleRevocationReason> reason,
          const std::string &targetPath) {
  std::string message =
      site.callerPath + " links " +
      (targetPath.empty() ? std::string{} : targetPath + " ") +
      site.target.hex() + ": ";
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
               .detail  = LinkDetail{.target  = site.target,
                                     .why     = why,
                                     .current = current,
                                     .reason  = reason},
               .blame   = SymbolRef{.module = site.target, .key = site.key},
               .message = std::move(message)};
}

} // namespace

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

Result<ResolvedLink> resolveLink(const VortexVM &vm,
                                 const ModuleDimensions &dims,
                                 const CellRef binding,
                                 const RevocationList::Snapshot *revocations) {
  const auto &core = vm.core();
  auto site        = readLinkSite(core, dims, binding);
  if (!site) return std::unexpected(std::move(site.error()));

  const auto module = findModuleById(core, dims, site->target);
  if (!module)
    return std::unexpected(
        Fault{.kind    = FaultKind::MissingModule,
              .detail  = {},
              .blame   = SymbolRef{.module = site->target, .key = site->key},
              .message = site->callerPath + " links " + site->target.hex() +
                         ", which is not published here"});
  const std::string path = core.arena().textOf(*module);

  if (revocations != nullptr)
    if (const auto *revoked = revocations->find(site->target))
      return std::unexpected(linkFault(*site, LinkRefusal::Revoked,
                                       revoked->supersededBy, revoked->reason,
                                       path));
  const auto latest = findModuleByPath(core, path);
  if (!latest || *latest != *module) {
    const auto current =
        latest ? recordedModuleId(core, dims, *latest) : std::nullopt;
    return std::unexpected(
        linkFault(*site, LinkRefusal::Superseded, current, {}, path));
  }

  auto symbol = resolveExport(core, dims, *module, site->key);
  if (!symbol) return std::unexpected(std::move(symbol.error()));
  auto info = readModuleInfo(vm, dims, *module);
  if (!info) return std::unexpected(std::move(info.error()));
  const auto exported =
      std::ranges::find(info->exports, site->key, &ExportInfo::key);
  if (exported == info->exports.end())
    return std::unexpected(fault(FaultKind::MissingSymbol,
                                 path + " exports no " + keyName(site->key)));
  const auto unsupported = [&](const std::string &why) {
    return std::unexpected(
        fault(FaultKind::Unsupported, site->callerPath + " links export " +
                                          keyName(site->key) + " of " + path +
                                          ", " + why));
  };
  if (exported->kind != SymbolKind::Routine &&
      exported->kind != SymbolKind::Generator)
    return unsupported("a " + std::string(symbolKindName(exported->kind)) +
                       "; a linked call enters a Routine or a Generator");
  if (!exported->routine ||
      exported->routine->convention != CallConvention::FrameRoutine)
    return unsupported("which is not a frame routine");
  if (!exported->routine->captures.empty())
    return unsupported("whose routine takes captures");
  const auto entry = exportEntry(core, *symbol);
  if (!entry) return unsupported("which names no entry");
  const CellRef descriptor =
      signatureDescriptor(core, dims, *symbol).value_or(*entry);
  if (!vm.frameDescriptor(descriptor)) {
    const auto closure = vm.closureDescriptor(descriptor);
    if (!closure)
      return unsupported("which has no frame or closure descriptor");
    if (closure->captureStreamCount != 0)
      return unsupported("whose closure descriptor takes captures");
  }
  return ResolvedLink{.module     = *module,
                      .symbol     = *symbol,
                      .descriptor = descriptor,
                      .kind       = exported->kind};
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
    if (const auto op = arena.handleTarget(*member);
        op && arena.asInt64(*op) ==
                  static_cast<std::int64_t>(OpcodeKind::LinkedCall)) {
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
