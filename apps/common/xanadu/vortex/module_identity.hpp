/**
 * @file module_identity.hpp
 * @brief ModuleId: the deterministic closure walk and the digest over it
 *        (vortex-module-abi.md §6.1, §6.4, §6.9).
 *
 * One walk gives three answers: the digest set S (the cells it numbers, in
 * visit order), the copy set S_copy (S plus the module cell, its header, and
 * its manifest records, which promotion and import write), and the vouch list
 * (every reference cell of S_copy except one that names home). The ModuleId
 * hashes S, recorded by dimension name and visit index so two machines whose
 * home, dimension and cell numbers differ agree, together with the manifest
 * read straight from its cells.
 *
 * The walk reads a source manifold, so it runs over an arena (a compiler's,
 * or a context's) or over a store's rebuilt Manifold with the store's
 * SpanReader; the caller supplies the source's dimension rank, as importCells
 * does (§6.9), because no one accessor answers it for every source.
 */
#pragma once

#include <cstddef>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "common/xanadu/vortex/module_abi.hpp"
#include "common/xanadu/zigzag/manifold.hpp"

namespace xanadu {
class SpanReader;
}
namespace zigzag {
class ArenaManifold;
}

namespace zigzag::vortex::abi {

struct ClosureWalkRequest {
  CellRef module{noCell};
  /// The source's home, which a reference may name and a link may not.
  std::optional<CellRef> home;
  /// Every dimension of the source, d.dims included: links are recorded by
  /// these cells' names, and a link along any other cell is malformed.
  std::span<const CellRef> dimensions;
  /// `vortex.module.max_closure_cells` (§7.8); a context passes its runtime's.
  std::size_t maxCells{RuntimeLimits{}.moduleMaxClosureCells};
};

struct ModuleClosure {
  ModuleId id;
  /// S: the numbered cells, in visit order.
  std::vector<CellRef> digestSet;
  /// S_copy: the module cell first, then its header and manifest cells, then
  /// S. Every cell once.
  std::vector<CellRef> copySet;
  /// Every OpHandle cell of S_copy except one naming home: what a promote or
  /// an import may relocate (§6.9).
  std::vector<CellRef> vouched;
  /// The module's own `+d.module.id` row, if it has one, for the export and
  /// instantiate cross-check (§6.4).
  std::optional<ModuleId> recordedId;
};

/// Walks @p source from the module of @p request. Refusals:
/// Unresolved for a link to home, a cell of another module, or an
/// instruction the op enumeration does not name; Malformed{MalformedPackage}
/// for a link along a cell that is not a dimension of the list, or a text the
/// reader cannot supply; Malformed{MalformedDescriptor} for a manifest record
/// of the wrong shape; Budget past `maxCells`.
[[nodiscard]] Result<ModuleClosure>
walkModuleClosure(const Manifold &source, const xanadu::SpanReader &reader,
                  const ClosureWalkRequest &request);
[[nodiscard]] Result<ModuleClosure>
walkModuleClosure(const ArenaManifold &source, const xanadu::SpanReader *reader,
                  const ClosureWalkRequest &request);

/// The vouch list of a promote whose root is not a module (VAgent's two
/// lineage promotes, §11.3): the closure walk's rule, every reference cell
/// except one naming home, over a plain edge walk from @p root and
/// @p extraRoots with no boundary. The walk is the promote's own (every link
/// but d.dims, a held cell expanded, an unheld base cell or a proxy an
/// endpoint, a reference followed to what it names), so the list names
/// exactly the references that promote meets, and nothing else in the arena.
[[nodiscard]] std::vector<CellRef>
collectVouchList(const ArenaManifold &source, CellRef root,
                 std::span<const CellRef> extraRoots = {});

/// The partial walk of §6.4, for an image (S_img, from the image-class
/// export symbols) and for readExport (from one export's entry): the edges of
/// the full walk with two more boundaries, a d.symbols edge and an entry's
/// -d.values edge to the symbol that exports it, so it copies no sibling
/// export. The cells in visit order; @p request's module is the anchor the
/// walk stops at, and its digest fields are unused.
[[nodiscard]] Result<std::vector<CellRef>>
walkPartialClosure(const Manifold &source, const xanadu::SpanReader &reader,
                   const ClosureWalkRequest &request,
                   std::span<const CellRef> roots);
[[nodiscard]] Result<std::vector<CellRef>> walkPartialClosure(
    const ArenaManifold &source, const xanadu::SpanReader *reader,
    const ClosureWalkRequest &request, std::span<const CellRef> roots);

} // namespace zigzag::vortex::abi
