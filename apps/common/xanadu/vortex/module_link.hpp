#pragma once
/**
 * @file module_link.hpp
 * @brief The link a LinkedCall makes from one module to another's export
 *        (vortex-module-abi-extensions.md §9, OAF-23).
 *
 * A LinkedCall's first operand names a binding row of its own module's
 * manifest: the row under a dependency record, whose text is the remote
 * export's name and whose d.module.arity row, when present, its arity. The
 * dependency record holds the callee module's id. The link resolves only
 * when that id is still the current module at its path on the d.stdlib
 * rank and no trusted revocation names it; a refusal is Unresolved with a
 * LinkDetail saying which rule failed.
 */

#include <optional>
#include <string>

#include "common/xanadu/vortex/module_abi.hpp"
#include "common/xanadu/vortex/module_descriptor.hpp"
#include "common/xanadu/vortex/module_revocation.hpp"
#include "common/xanadu/vortex/vortex_core.hpp"

namespace zigzag::vortex {
class VortexVM;
}

namespace zigzag::vortex::abi {

/// What a binding row says: who links, to which module id, for which key.
struct LinkSite {
  CellRef caller{noCell};
  ModulePath callerPath;
  ModuleId target;
  ExportKey key;
};

/// Reads @p binding as a binding row of a module's dependency record.
/// Malformed{MalformedDescriptor} when it is not one.
[[nodiscard]] Result<LinkSite> readLinkSite(const VortexCore &core,
                                            const ModuleDimensions &dims,
                                            CellRef binding);

/// The callee a link resolved to.
struct ResolvedLink {
  CellRef module{noCell};
  CellRef symbol{noCell};
  /// The frame or closure descriptor the call enters.
  CellRef descriptor{noCell};
  SymbolKind kind{SymbolKind::Routine};
};

/// Resolves @p binding against @p core's d.stdlib rank and @p revocations
/// (none: nothing is revoked). Unresolved{LinkDetail} for a module that is
/// unpublished, superseded at its path or revoked; MissingSymbol for a key
/// the module does not export; Unsupported for a kind or convention a
/// linked call cannot enter (v1: a Routine or Generator over a frame or
/// capture-free closure descriptor).
[[nodiscard]] Result<ResolvedLink>
resolveLink(const VortexVM &vm, const ModuleDimensions &dims, CellRef binding,
            const RevocationList::Snapshot *revocations);

/// Every binding row the LinkedCall ops of @p module name, in op order.
[[nodiscard]] std::vector<CellRef> linkSitesOf(const VortexCore &core,
                                               const ModuleDimensions &dims,
                                               CellRef module);

} // namespace zigzag::vortex::abi
