#pragma once

// Shared record/rank helpers for the `+d.vars` / `+d.patch` / `+d.recipe`
// cell shapes. meta.cpp (the runtime's mutation surface) and genesis.cpp
// (the replay ceremony) read and write the same records — keyed `d.vars`
// records, patch fields, `+d.step` chains and rank tails — so the cell
// manipulation lives once here rather than being re-implemented per TU.

#include "common/xanadu/vortex/vortex_core.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"
#include "common/xanadu/zigzag/cell_views.hpp"
#include "common/xanadu/zigzag/dim_vector.hpp"

#include <algorithm>
#include <bit>
#include <charconv>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace xanadu::vagent {

/// The `+d.step`-linked chain that follows a single lead edge — the
/// `d.refs`/`d.recipe`/`d.patch-head` shape.
[[nodiscard]] inline std::vector<CellRef>
stepChain(zigzag::ArenaManifold &arena, CellRef origin, DimRef leadDim,
          DimRef step) {
  std::vector<CellRef> out;
  for (auto cell = arena.linked(origin, leadDim, Posward);
       cell && arena.contains(*cell); cell = arena.linked(*cell, step, Posward))
    out.push_back(*cell);
  return out;
}

/// Unlink @p cell off a same-dim rank with predecessor→successor repair
/// (the `prune`/`unlearn` unlink idiom). The forward edge drops first so
/// the successor's backlink is free before the predecessor repair rewires
/// it.
inline void unlinkRank(zigzag::ArenaManifold &arena, CellRef cell, DimRef dim) {
  const auto pred = arena.linked(cell, dim, Negward);
  const auto succ = arena.linked(cell, dim, Posward);
  if (succ) zigzag::expectWritten(arena.unlink(cell, dim, Posward));
  if (pred) {
    if (succ)
      zigzag::expectWritten(arena.link(*pred, dim, Posward, *succ));
    else
      zigzag::expectWritten(arena.unlink(*pred, dim, Posward));
  }
}

/// What a reference cell names. A reference is a cell of its own (an OpHandle),
/// never an integer, so promote and export relocate it by what it names; an
/// Int64 is a number and nothing else. The Int64 reading survives only for the
/// marked recipe members of a reified copy and the descriptor head positions,
/// which later cards convert.
[[nodiscard]] inline std::optional<CellRef>
referentOf(const zigzag::ArenaManifold &arena, CellRef cell) noexcept {
  if (const auto handle = arena.handleTarget(cell)) return handle;
  return zigzag::vortex::cellNumber(arena, cell);
}

/// The reference cell for @p ref, or nullopt when the arena holds no such cell.
/// Absence is the lack of a field, never a number standing in for one: a
/// caller whose referent may be missing (an intention with no owner) writes
/// no `+d.values` link at all, and the readers see an absent field.
[[nodiscard]] inline std::optional<CellRef>
optionalRefCell(zigzag::ArenaManifold &arena, CellRef ref) {
  return arena.makeReference(ref);
}

/// Mint the reference cell for @p ref: a record field, a member ref or a term
/// ref. Promote follows it when the caller vouches `referenceHandles(arena)`,
/// so it needs no marker or inventory record. For a referent
/// that must exist; a missing one is a bug in the caller and refused by name
/// rather than written as a number a reader would take for a cell.
[[nodiscard]] inline CellRef refCell(zigzag::ArenaManifold &arena,
                                     zigzag::vortex::VortexCore &,
                                     CellRef ref) {
  if (const auto handle = optionalRefCell(arena, ref)) return *handle;
  throw std::logic_error("refCell: the referent is not a cell of the arena");
}

/// Parse a record field as int64. `std::stoll` throws on a malformed
/// record — a crash mid-ceremony — so fields read through this stay a
/// `std::nullopt` the caller can fall back or fault on.
[[nodiscard]] inline std::optional<std::int64_t>
toInt64(std::string_view text) noexcept {
  std::int64_t value   = 0;
  const auto *first    = text.data();
  const auto *last     = first + text.size();
  const auto [ptr, ec] = std::from_chars(first, last, value);
  if (ec != std::errc{} || ptr != last) return std::nullopt;
  return value;
}

/// Mint or find the `+d.vars` record keyed @p key on @p owner.
///
/// +d.vars is a shared rank — module symbols and their records ride
/// the same chain, so a member's text alone cannot scope a key to its
/// owner (a symbol missing 'holdsTest' would find the next symbol's).
/// The record's +d.owner arm is the scope, as a *reference cell* the way
/// +d.holder carries the agent ref: N records pointing at one owner
/// cannot share a live edge — the owner's -d.owner slot holds one — and a
/// reference cell is a cell of its own, so promote relocates it by what it
/// names.
/// Members keyed for another owner are skipped, wherever they sit.
[[nodiscard]] inline std::optional<CellRef>
varsRecord(zigzag::ArenaManifold &arena, VortexCore &core, CellRef owner,
           std::string_view key, bool mint) {
  const auto vars = core.dims().vars;
  const auto of   = core.findOrMintDimension("d.owner");
  const auto owns = [&](CellRef record) {
    const auto v = arena.linked(record, of, Posward);
    // A record minted without +d.owner (test fixtures, pre-scope writes)
    // is unscoped and matches any owner; a scoped record must name this
    // one — that is what keeps sibling symbols' keys apart.
    return !v || arena.handleTarget(*v) == std::optional{owner};
  };
  for (const auto record : zigzag::rankAfter(arena, owner, vars))
    if (arena.textOf(record) == key && owns(record)) return record;
  if (!mint) return std::nullopt;
  const auto record = arena.makeCell(key);
  zigzag::expectWritten(
      arena.link(zigzag::rankTail(arena, owner, vars), vars, Posward, record));
  zigzag::expectWritten(
      arena.link(record, of, Posward, refCell(arena, core, owner)));
  return record;
}

/// Point @p from at @p to along @p dim by a fresh reference cell, minted and
/// repointed (a later write names its new referent; the old reference cell is
/// simply abandoned, as a serial's is). The referent's cell is the identity a
/// reader compares, never a `+d.name` text.
inline void linkReference(zigzag::ArenaManifold &arena, VortexCore &core,
                          DimRef dim, CellRef from, CellRef to) {
  zigzag::expectWritten(
      arena.link(from, dim, Posward, refCell(arena, core, to)));
}

/// The cell @p from names along @p dim, when it names one.
[[nodiscard]] inline std::optional<CellRef>
referenceOf(zigzag::ArenaManifold &arena, CellRef from, DimRef dim) {
  if (const auto edge = arena.linked(from, dim, Posward))
    return arena.handleTarget(*edge);
  return std::nullopt;
}

/// Record that @p patch installed @p clause (`d.patch-clause`). A patch
/// re-installed at a later genesis names its new clause.
inline void linkPatchClause(zigzag::ArenaManifold &arena, VortexCore &core,
                            DimRef dim, CellRef patch, CellRef clause) {
  linkReference(arena, core, dim, patch, clause);
}

/// The clause @p patch installed, when it names one.
[[nodiscard]] inline std::optional<CellRef>
patchClause(zigzag::ArenaManifold &arena, CellRef patch, DimRef dim) {
  return referenceOf(arena, patch, dim);
}

/// The patches tombstoned on @p rankDim of @p agent. A tombstone is a cell on
/// the agent's rank whose `+d.ref` names the retired patch by reference, so
/// the patch's own cell, which every genesis finds again, is the key; a
/// clause or symbol is re-minted at each genesis and cannot be.
[[nodiscard]] inline std::vector<CellRef>
retiredPatches(zigzag::ArenaManifold &arena, DimRef rankDim, DimRef refDim,
               CellRef agent) {
  std::vector<CellRef> out;
  for (const auto tomb : zigzag::rankAfter(arena, agent, rankDim))
    if (const auto patch = referenceOf(arena, tomb, refDim))
      out.push_back(*patch);
  return out;
}

/// Whether @p patch is tombstoned on @p rankDim.
[[nodiscard]] inline bool patchRetired(zigzag::ArenaManifold &arena,
                                       DimRef rankDim, DimRef refDim,
                                       CellRef agent, CellRef patch) {
  return std::ranges::contains(retiredPatches(arena, rankDim, refDim, agent),
                               patch);
}

/// Tombstone @p patch on @p rankDim, with @p why as the tombstone's
/// `+d.values` when given. Idempotent: the first tombstone stands.
inline void retirePatch(zigzag::ArenaManifold &arena, VortexCore &core,
                        DimRef rankDim, DimRef refDim, CellRef agent,
                        CellRef patch, std::optional<std::string_view> why) {
  if (patchRetired(arena, rankDim, refDim, agent, patch)) return;
  const auto tomb = arena.makeCell();
  zigzag::expectWritten(
      arena.link(tomb, refDim, Posward, refCell(arena, core, patch)));
  if (why)
    zigzag::expectWritten(
        arena.link(tomb, core.dims().values, Posward, arena.makeCell(*why)));
  zigzag::expectWritten(arena.link(zigzag::rankTail(arena, agent, rankDim),
                                   rankDim, Posward, tomb));
}

/// A patch record's field text/int: `descriptor` selects the `+d.values`
/// descriptor's `d.vars` chain (target/verb/parent), false selects the
/// patch cell's own (ordinal/alias/priority).
[[nodiscard]] inline std::optional<std::string>
patchField(zigzag::ArenaManifold &arena, VortexCore &core, CellRef patch,
           std::string_view key, bool descriptor) {
  const auto owner = descriptor
                         ? arena.linked(patch, core.dims().values, Posward)
                         : std::optional{patch};
  if (!owner || !arena.contains(*owner)) return std::nullopt;
  for (const auto record : zigzag::rankAfter(arena, *owner, core.dims().vars)) {
    if (arena.textOf(record) == key) {
      const auto value = arena.linked(record, core.dims().values, Posward);
      if (!value) return std::nullopt;
      if (const auto number = arena.asInt64(*value))
        return std::to_string(*number);
      return arena.textOf(*value);
    }
  }
  return std::nullopt;
}

/// The `+d.patch-head` chain's recorded head names, in order.
[[nodiscard]] inline std::vector<std::string>
patchHeadNames(zigzag::ArenaManifold &arena, VortexCore &core, CellRef patch,
               DimRef patchHead) {
  std::vector<std::string> names;
  for (const auto record :
       stepChain(arena, patch, patchHead, core.dims().step)) {
    const auto name = arena.linked(record, core.dims().values, Posward);
    names.emplace_back(name ? arena.textOf(*name) : std::string{});
  }
  return names;
}

/// An int64 value write leaving content alone. Arena cells carry no
/// clone-master indirection — setValueBits takes the cell itself.
inline void writeInt(zigzag::ArenaManifold &arena, CellRef cell,
                     std::int64_t value) {
  zigzag::expectWritten(arena.setValueBits(
      cell, xanadu::ValueKind::Int64, std::bit_cast<std::uint64_t>(value)));
}

/// Points the reference cell @p cell at @p target. A slot whose referent is
/// rebound after a replay (a dimension, a registered head) stays a reference
/// cell: promote follows it by what it names, so it needs no number spelling.
inline void writeReferent(zigzag::ArenaManifold &arena, CellRef cell,
                          CellRef target) {
  zigzag::expectWritten(arena.setValueBits(cell, xanadu::ValueKind::OpHandle,
                                           static_cast<std::uint64_t>(target)));
}

} // namespace xanadu::vagent
