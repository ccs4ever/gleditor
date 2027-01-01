/**
 * @file module_promotion.hpp
 * @brief Promoting one module into a store, and reading the modules a store
 *        holds (vortex-module-abi.md §6.7, §6.9).
 *
 * exportModule is the export half of PR-7: the closure walk of §6.4 runs
 * first and decides everything before the destination is written. Its id is
 * compared with the module's own id row, the destination's d.stdlib rank is
 * searched for that id, and only then is a genesis seeded and the closure
 * promoted, bounded by the walk's copy set and vouched by the walk's list.
 * The publication link from the destination rank's tail is the last write,
 * so every microversion before it shows the store without the module and
 * every one from it on shows the whole module.
 */
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "common/xanadu/ops.hpp"
#include "common/xanadu/vortex/module_abi.hpp"
#include "common/xanadu/vortex/vortex_core.hpp"

namespace xanadu {
class SpanReader;
class Store;
struct Scroll;
} // namespace xanadu

namespace zigzag {
class Manifold;
}

namespace zigzag::vortex::abi {

struct ModuleExportOptions {
  /// `vortex.module.max_closure_cells` (§7.8): the walk's bound, and with
  /// it the promotion's, in place of the old literals.
  std::uint32_t maxClosureCells{RuntimeLimits{}.moduleMaxClosureCells};
  /// The scroll the destination's operations are published under. When it
  /// is given and the module carries no origin row, the destination's
  /// MakeCell of the module cell is recorded as the module's origin (§6.1).
  /// Borrowed for the call.
  const xanadu::Scroll *sealedAs{nullptr};
};

struct ExportedModule {
  /// The destination state after the publication link, or the state the
  /// destination already had when it held the id.
  xanadu::MicroversionId version;
  /// The module cell in the destination.
  CellRef module;
  ModuleId id;
  /// The destination's rank already held the id, so no cell was written. It
  /// was moved to the rank's end if its path had gone to another module.
  bool existing{false};
};

/// Promotes @p module of @p core into @p destination with one bounded
/// promote and one publication link. Refusals, each before any write:
/// the closure walk's (Unresolved, Malformed, Budget); IdentityMismatch when
/// the cells hash to an id other than the module's own id row; and the
/// promote's, as Unresolved with its reason. A destination with no home is
/// seeded with Store::sliceGenesis, and every dimension on the arena's rank
/// is carried, so an operand-only dimension is filed too.
[[nodiscard]] Result<ExportedModule>
exportModule(const VortexCore &core, CellRef module, xanadu::Store &destination,
             const ModuleExportOptions &options);

/// The module cells on @p source's d.stdlib rank, in rank order. Empty for a
/// store with no home or no d.stdlib dimension.
[[nodiscard]] std::vector<CellRef>
storeModuleRank(const Manifold &source, const xanadu::SpanReader &reader);

/// A store module's id row, when it has a well-formed one.
[[nodiscard]] std::optional<ModuleId>
storeModuleId(const Manifold &source, const xanadu::SpanReader &reader,
              CellRef module);

/// The origin row of a store module (`M +d.module.origin`, a
/// ForeignOpHandle cell), when it has one that parses (§6.1).
[[nodiscard]] std::optional<ModuleOrigin>
storeModuleOrigin(const Manifold &source, const xanadu::SpanReader &reader,
                  CellRef module);

/// The module @p locator names in a mounted, read-only store: the cell on the
/// store's d.stdlib rank whose id row is the locator's id, recomputed from
/// its cells through @p reader. MissingModule when no module there has the
/// id; IdentityMismatch when its cells hash to another id. The store and
/// publication names are the host's: it chose @p source by them.
[[nodiscard]] Result<CellRef> locateModule(
    const Manifold &source, const xanadu::SpanReader &reader,
    const StoreModuleLocator &locator,
    std::uint32_t maxClosureCells = RuntimeLimits{}.moduleMaxClosureCells);

/// Every dimension of a store's rebuilt Manifold: its d.dims cell and the
/// rank after it, the list importCells and the closure walk take (§6.9).
/// Empty for a store with no d.dims rank.
[[nodiscard]] std::vector<CellRef> storeDimensionList(const Manifold &source);

} // namespace zigzag::vortex::abi
