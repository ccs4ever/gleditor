/**
 * @file module_loader.hpp
 * @brief Bringing module cells into an arena, publishing and retiring them,
 *        and resolving exact names (vortex-module-abi.md §6.5, §6.7, §6.9).
 *
 * importCells is the one store-to-arena and arena-to-arena importer. It maps
 * every dimension of the caller's list by name before it mints a cell, so a
 * module arrives as one contiguous run; it copies no d.dims or d.stdlib link,
 * so it never publishes and never rewrites the context's dimension rank; and
 * it refuses before the first mint, so a refusal leaves the arena as it was.
 *
 * Publication is the one link that appends a module cell to the d.stdlib
 * rank, and retirement the one unlink that takes it off. Resolution is exact:
 * a module by its id or its last live path, an export by its whole key.
 */
#pragma once

#include <optional>
#include <span>
#include <unordered_map>
#include <vector>

#include "common/xanadu/vortex/module_abi.hpp"
#include "common/xanadu/vortex/module_descriptor.hpp"
#include "common/xanadu/vortex/vortex_core.hpp"

namespace xanadu {
class SpanReader;
}

namespace zigzag::vortex::abi {

struct ImportRequest {
  /// The source cells to import, in the order they are minted.
  std::span<const CellRef> order;
  /// Every dimension a link or an operand of the order may run along, the
  /// source's d.dims cell included. Each maps by name to the destination's.
  std::span<const CellRef> dimensions;
  /// The source's home: a reference to it names the destination's home, and
  /// a link to it is not written.
  std::optional<CellRef> sourceHome;
  /// Leave d.symbols links unwritten, so the caller relinks an image's
  /// symbols itself (§6.9).
  bool skipSymbolLinks{false};
};

struct ImportedCells {
  /// The imported module cells, in the source's d.stdlib rank order and then
  /// in import order: a cell on that rank, or the head of a d.symbols rank.
  std::vector<CellRef> modules;
  /// Source cell to destination cell, for every imported cell.
  std::unordered_map<CellRef, CellRef> cellMap;
};

/// Why importCells wrote nothing, with the cells that refused.
struct ImportRefusal {
  Fault fault;
  std::optional<CellRef> holder;
  std::optional<CellRef> target;
};

/// Imports @p request's cells from a store's rebuilt Manifold (texts read
/// through @p reader) or from an arena, which may be the destination itself.
/// Refusals: Unresolved for a reference to a cell outside the order (other
/// than home or a dimension); Malformed{MalformedPackage} for a link along a
/// cell that is not in the dimension list.
[[nodiscard]] std::expected<ImportedCells, ImportRefusal>
importCells(VortexCore &destination, const Manifold &source,
            const xanadu::SpanReader &reader, const ImportRequest &request);
[[nodiscard]] std::expected<ImportedCells, ImportRefusal>
importCells(VortexCore &destination, const ArenaManifold &source,
            const xanadu::SpanReader *reader, const ImportRequest &request);

/// The module's id row, when it has a well-formed one.
[[nodiscard]] std::optional<ModuleId>
recordedModuleId(const VortexCore &core, const ModuleDimensions &dims,
                 CellRef module);

/// The module cell on the d.stdlib rank whose id row is @p id.
[[nodiscard]] std::optional<CellRef>
findModuleById(const VortexCore &core, const ModuleDimensions &dims,
               const ModuleId &id);

/// The last live module cell on the d.stdlib rank whose path is @p path.
[[nodiscard]] std::optional<CellRef> findModuleByPath(const VortexCore &core,
                                                      std::string_view path);

/// The symbol of @p module whose whole key is @p key: a name matches a
/// symbol with no arity row, a predicate one whose arity row equals its
/// arity. MissingSymbol otherwise; no first-match fallback.
[[nodiscard]] Result<CellRef> resolveExport(const VortexCore &core,
                                            const ModuleDimensions &dims,
                                            CellRef module,
                                            const ExportKey &key);

/// Appends @p module to the d.stdlib rank with one link, after checking that
/// its dependencies are published. A module whose id is already on the rank
/// is not linked a second time: the existing cell is returned (§6.7). A
/// module with no id row (a library store's) is linked as it is.
/// OpenScope while a mark is outstanding; MissingModule for an unpublished
/// dependency; DependencyCycle for a module that imports itself.
[[nodiscard]] Result<CellRef> publishModule(VortexCore &core, CellRef module);
/// The same over module dimensions the caller already holds.
[[nodiscard]] Result<CellRef>
publishModule(VortexCore &core, const ModuleDimensions &dims, CellRef module);

/// Takes the module whose id is @p id off the d.stdlib rank with one unlink
/// and writes nothing else. DependentsLive, writing nothing, while a module
/// on the rank has a dependency record naming it; MissingModule when no
/// module on the rank has that id; OpenScope while a mark is outstanding.
[[nodiscard]] Result<void> retireModule(VortexCore &core, const ModuleId &id);

} // namespace zigzag::vortex::abi
