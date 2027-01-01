/**
 * @file module_promotion.cpp
 * @brief exportModule and the store-side module readers
 *        (vortex-module-abi.md §6.7, §6.9).
 */
#include "common/xanadu/vortex/module_promotion.hpp"

#include <algorithm>
#include <string>
#include <unordered_set>
#include <utility>

#include "common/xanadu/foreign_op_handle.hpp"
#include "common/xanadu/publication.hpp"
#include "common/xanadu/scroll.hpp"
#include "common/xanadu/store.hpp"
#include "common/xanadu/vortex/module_descriptor.hpp"
#include "common/xanadu/vortex/module_identity.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"
#include "common/xanadu/zigzag/cell_views.hpp"
#include "common/xanadu/zigzag/dimension_registry.hpp"
#include "common/xanadu/zigzag/manifold.hpp"

namespace zigzag::vortex::abi {

namespace {

constexpr std::string_view kStdlibDimension = "d.stdlib";

std::string_view moduleDimensionName(const ModuleDim dim) {
  return kModuleDimensionNames[static_cast<std::size_t>(dim)];
}

// The state a store is written from: its structure head when it has one, so
// an export lands on the store's current state rather than beside it.
xanadu::MicroversionId currentState(const xanadu::Store &store) {
  return store.allVersions().empty() ? xanadu::MicroversionId{}
                                     : store.primaryCurrentVersion();
}

// The store-side neighbour along a dimension named @p name.
std::optional<CellRef> storeField(const Manifold &source,
                                  const xanadu::SpanReader &reader,
                                  const CellRef cell,
                                  const std::string_view name) {
  const auto dim = source.dimensionNamed(name, reader);
  if (!dim) return std::nullopt;
  const auto next = source.linked(cell, *dim, DimVector::POS);
  if (!next) return std::nullopt;
  return *next;
}

} // namespace

std::vector<CellRef> storeDimensionList(const Manifold &source) {
  const auto dimsCell = source.dimsDimension();
  if (!dimsCell) return {};
  // dimensions() walks the rank after the d.dims cell, which home links to
  // along itself; the list is every dimension, so it holds that cell too.
  std::vector<CellRef> out{*dimsCell};
  for (const CellRef dim : source.dimensions())
    if (dim != *dimsCell) out.push_back(dim);
  return out;
}

std::vector<CellRef> storeModuleRank(const Manifold &source,
                                     const xanadu::SpanReader &reader) {
  const auto home = source.home();
  if (!home) return {};
  const auto stdlib = source.dimensionNamed(kStdlibDimension, reader);
  if (!stdlib) return {};
  std::vector<CellRef> out;
  for (const CellRef module : rankAfter(source, *home, *stdlib))
    out.push_back(module);
  return out;
}

std::optional<ModuleId> storeModuleId(const Manifold &source,
                                      const xanadu::SpanReader &reader,
                                      const CellRef module) {
  const auto idCell =
      storeField(source, reader, module, moduleDimensionName(ModuleDim::Id));
  if (!idCell) return std::nullopt;
  return ModuleId::fromHex(source.textOf(*idCell, reader));
}

std::optional<ModuleOrigin> storeModuleOrigin(const Manifold &source,
                                              const xanadu::SpanReader &reader,
                                              const CellRef module) {
  const auto originCell = storeField(source, reader, module,
                                     moduleDimensionName(ModuleDim::Origin));
  if (!originCell) return std::nullopt;
  const auto target = xanadu::foreignOpTarget(source, *originCell, reader);
  if (!target) return std::nullopt;
  return ModuleOrigin{.scroll   = target->scroll,
                      .produces = target->produces.str()};
}

Result<CellRef> locateModule(const Manifold &source,
                             const xanadu::SpanReader &reader,
                             const StoreModuleLocator &locator,
                             const std::uint32_t maxClosureCells) {
  for (const CellRef module : storeModuleRank(source, reader)) {
    if (storeModuleId(source, reader, module) != locator.module) continue;
    const auto dimensions = storeDimensionList(source);
    auto closure          = walkModuleClosure(source, reader,
                                              {.module     = module,
                                               .home       = source.home(),
                                               .dimensions = dimensions,
                                               .maxCells   = maxClosureCells});
    if (!closure) return std::unexpected(std::move(closure.error()));
    if (closure->id != locator.module)
      return std::unexpected(fault(FaultKind::IdentityMismatch,
                                   "the module " + locator.store +
                                       " holds under " + locator.module.hex() +
                                       " hashes to " + closure->id.hex()));
    return module;
  }
  return std::unexpected(
      fault(FaultKind::MissingModule,
            locator.store + " holds no module " + locator.module.hex()));
}

Result<ExportedModule> exportModule(const VortexCore &core,
                                    const CellRef module,
                                    xanadu::Store &destination,
                                    const ModuleExportOptions &options) {
  const auto &arena = core.arena();
  if (!arena.contains(module))
    return std::unexpected(
        fault(FaultKind::MissingModule, "cell " + std::to_string(module) +
                                            " is not a cell of the arena"));
  const auto path = arena.textOf(module);

  // 1. The closure walk decides everything before the destination is
  //    written: the copy set, the vouch list, and the id (§6.9 step 2).
  const auto dimensions = dimensionRank(core);
  auto closure          = walkModuleClosure(arena, nullptr,
                                            {.module     = module,
                                             .home       = core.home(),
                                             .dimensions = dimensions,
                                             .maxCells   = options.maxClosureCells});
  if (!closure) return std::unexpected(std::move(closure.error()));
  // Cells written after the id was computed hash to another id (§6.4).
  if (closure->recordedId && *closure->recordedId != closure->id)
    return std::unexpected(fault(
        FaultKind::IdentityMismatch,
        path + " hashes to " + closure->id.hex() + ", not its id row " +
            closure->recordedId->hex() + ": its cells were written after"));

  // 2. One generation per id: a destination that already holds it is
  //    returned as it is, and nothing is written (§6.7), unless the path has
  //    gone to another generation since. A path is answered by its last module
  //    on the rank, so the one saved again is moved to the rank's end.
  auto version = currentState(destination);
  if (destination.homeCell()) {
    const auto fold = destination.rebuildManifold(version);
    const auto rank = storeModuleRank(fold, destination);
    const auto held = std::ranges::find_if(rank, [&](const CellRef stored) {
      return storeModuleId(fold, destination, stored) == closure->id;
    });
    if (held != rank.end()) {
      const auto isPath = [&](const CellRef stored) {
        return fold.textOf(stored, destination) == path;
      };
      if (isPath(*held) &&
          std::ranges::any_of(std::next(held), rank.end(), isPath)) {
        const auto dim = *fold.dimensionNamed(kStdlibDimension, destination);
        const auto before =
            held == rank.begin() ? *fold.home() : *std::prev(held);
        version = destination.setLink(version, before, dim, DimVector::POS,
                                      *std::next(held));
        version = destination.setLink(version, rank.back(), dim, DimVector::POS,
                                      *held);
        destination.repointCurrentVersion(version);
      }
      return ExportedModule{.version  = version,
                            .module   = *held,
                            .id       = closure->id,
                            .existing = true};
    }
  }

  // 3. A destination with no home gets a genesis of its own, so promote
  //    files the arena's dimensions on a d.dims rank and the module cell is
  //    not taken for the destination's home (§6.9).
  if (!destination.homeCell()) version = destination.sliceGenesis(version);

  // Every dimension the arena files, an operand-only one included: the
  // opcodes find their dimensions by name on the d.dims rank.
  std::vector<CellRef> carried;
  for (const CellRef dim : dimensions)
    if (isEphemeral(dim)) carried.push_back(dim);
  // The walk's boundary is the closure: a link or a relocated reference
  // reaches a cell of the copy set, or a dimension. The d.stdlib rank's
  // other modules and home are outside it.
  const std::unordered_set<CellRef> inside(closure->copySet.begin(),
                                           closure->copySet.end());
  const std::unordered_set<CellRef> isDimension(dimensions.begin(),
                                                dimensions.end());
  const auto withinClosure = [&](CellRef, std::optional<DimRef>, DimVector,
                                 const CellRef to) {
    return inside.contains(to) || isDimension.contains(to);
  };
  // The destination's d.vars rank before the promote: the promote copies
  // the links among the module's variables and from the carried d.vars
  // dimension, which repoints the rank's head onto them (step 3b).
  std::optional<CellRef> priorVarsHead;
  if (destination.homeCell()) {
    const auto before = destination.rebuildManifold(version);
    if (const auto storeVars = before.dimensionNamed("d.vars", destination))
      priorVarsHead = before.linked(*storeVars, *storeVars, DimVector::POS);
  }
  const auto bound =
      static_cast<std::uint32_t>(closure->copySet.size() + dimensions.size());
  auto promoted = promote(destination, version, arena, module,
                          PromotionBudget{.maxOps            = bound,
                                          .keepsTexts        = true,
                                          .relocatedHandles  = closure->vouched,
                                          .carriedDimensions = carried,
                                          .followEdge        = withinClosure});
  if (!promoted)
    return std::unexpected(
        fault(FaultKind::Unresolved,
              "cannot promote " + path + ": " + toString(promoted.error())));
  version       = promoted->version;
  const auto at = std::ranges::find(promoted->arena, module);
  if (at == promoted->arena.end())
    return std::unexpected(
        fault(FaultKind::Internal, "promote wrote no cell for module " + path));
  const CellRef stored =
      promoted->cells[static_cast<std::size_t>(at - promoted->arena.begin())];

  auto fold      = destination.rebuildManifold(version);
  auto &registry = DimensionRegistry::instance();
  // 3b. The variables: d.vars is one rank over the whole arena, which the
  //     walk does not follow, but the promote copied the links among the
  //     module's variables and from the d.vars dimension, which made them
  //     the head of the destination's rank and cut off the variables already
  //     there. Those links are cleared, the rank's head restored, and the
  //     variables chained at its end, which is all Vlog's variablehood asks
  //     of them. A context over the store links each new variable at the
  //     rank's tail, and a link onto a published cell is a write to it
  //     (§6.4), so the tail is left on a cell of the store's own, never on
  //     one of the module's variables, as importCells does (§6.9).
  {
    const auto varsDim = core.dims().vars;
    std::vector<CellRef> variables;
    for (const CellRef cell : closure->copySet)
      if (arena.linked(cell, varsDim, DimVector::NEG) ||
          arena.linked(cell, varsDim, DimVector::POS)) {
        const auto twin = std::ranges::find(promoted->arena, cell);
        if (twin != promoted->arena.end())
          variables.push_back(promoted->cells[static_cast<std::size_t>(
              twin - promoted->arena.begin())]);
      }
    if (!variables.empty()) {
      const auto storeVars =
          registry.getOrCreate(destination, version, fold, "d.vars");
      if (!storeVars)
        return std::unexpected(fault(FaultKind::Internal,
                                     "cannot file d.vars in the destination"));
      const std::unordered_set<CellRef> isVariable(variables.begin(),
                                                   variables.end());
      for (const CellRef variable : variables)
        if (fold.linked(variable, *storeVars, DimVector::POS))
          version = destination.setLink(version, variable, *storeVars,
                                        DimVector::POS, std::nullopt);
      fold          = destination.rebuildManifold(version);
      const auto at = fold.linked(*storeVars, *storeVars, DimVector::POS);
      if (at && isVariable.contains(*at))
        version = destination.setLink(version, *storeVars, *storeVars,
                                      DimVector::POS, priorVarsHead);
      fold         = destination.rebuildManifold(version);
      CellRef tail = rankTail(fold, *storeVars, *storeVars);
      for (const CellRef variable : variables) {
        version = destination.setLink(version, tail, *storeVars, DimVector::POS,
                                      variable);
        tail    = variable;
      }
      version             = destination.makeCell(version, std::string_view{});
      const CellRef fresh = *destination.cellRefOf(version);
      version =
          destination.setLink(version, tail, *storeVars, DimVector::POS, fresh);
      fold = destination.rebuildManifold(version);
    }
  }
  // 4. The origin: an imported module carries its author's row, which the
  //    promote copied; a module minted here is attributed to this
  //    destination's MakeCell when the caller names the scroll its
  //    operations are published under (§6.1).
  const bool hasOrigin = storeField(fold, destination, stored,
                                    moduleDimensionName(ModuleDim::Origin))
                             .has_value();
  if (!hasOrigin && options.sealedAs != nullptr) {
    const auto origin = xanadu::opRefOf(
        destination, static_cast<std::uint32_t>(stored), *options.sealedAs);
    if (!origin)
      return std::unexpected(fault(FaultKind::Internal,
                                   "the module cell of " + path +
                                       " has no global name under the scroll"));
    const auto originDim = registry.getOrCreate(
        destination, version, fold, moduleDimensionName(ModuleDim::Origin));
    if (!originDim)
      return std::unexpected(
          fault(FaultKind::Internal,
                "cannot file d.module.origin in the destination"));
    version           = destination.makeForeignOpHandle(version, *origin);
    const CellRef row = *destination.cellRefOf(version);
    version =
        destination.setLink(version, stored, *originDim, DimVector::POS, row);
    fold = destination.rebuildManifold(version);
  }

  // 5. The publication: one link from the rank's tail, the last write.
  const auto stdlibDim =
      registry.getOrCreate(destination, version, fold, kStdlibDimension);
  if (!stdlibDim)
    return std::unexpected(
        fault(FaultKind::Internal, "cannot file d.stdlib in the destination"));
  const CellRef tail = rankTail(fold, *fold.home(), *stdlibDim);
  version =
      destination.setLink(version, tail, *stdlibDim, DimVector::POS, stored);
  destination.repointCurrentVersion(version);
  return ExportedModule{.version  = version,
                        .module   = stored,
                        .id       = closure->id,
                        .existing = false};
}

} // namespace zigzag::vortex::abi
