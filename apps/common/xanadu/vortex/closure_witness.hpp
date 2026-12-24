#pragma once

/**
 * @file closure_witness.hpp
 * @brief The freshness witness of a closure value
 *        (design/projects/vortex-arena-moves-closures.md section 14).
 *
 * A closure value is cells the arena moves, so a holder that keeps one by
 * reference follows it. What a bare number cannot do is say whether it still
 * names the cell it was taken for, and a closure root's number is the one every
 * apply, capture and lens use is given. So the root carries, on d.vortex.epoch
 * (the dimension a view, shape or path handle's witness is on), a scalar box
 * holding the release epoch its cell was minted in. ArenaManifold::freshness()
 * is the one reader: a base cell is fresh by definition, an arena cell while
 * its epoch is the recorded one, and a root with no box is refused by name.
 *
 * Whatever mints a root under a new number (a collection, a settle, a topology
 * copy) takes the witness again for that cell; a number the arena made over
 * (assignment, release and re-mint) then no longer matches and refuses.
 *
 * A closure a module holds is copied with it into every arena that has the
 * module, where its cell has another epoch, and lives as long as the module's
 * cells do. Its box holds kModuleWitness instead, which is fresh anywhere, so
 * the module's id does not depend on the epoch it was built in.
 */

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

#include "common/xanadu/vortex/vortex_core.hpp"

namespace zigzag::vortex {

/// The claim text of a closure value root; a closure descriptor has another.
inline constexpr std::string_view closureValueClaimText =
    "VORTEX_CLOSURE_VALUE/1";

/// Whether @p cell is a closure value root: its claim link names a cell whose
/// text is the closure value claim.
[[nodiscard]] bool isClosureValueRoot(const VortexCore &core, CellRef cell);

/// What the box of a closure a module holds records in place of an epoch.
inline constexpr std::int64_t kModuleWitness{-1};

/// Gives the fresh closure root @p root the witness of its own cell.
void witnessClosureRoot(VortexCore &core, CellRef root);

/// Takes the witness again for each of @p cells that is a closure root with
/// one: for the roots a move re-minted under new numbers, whose copied box
/// still holds the epoch of the cell they replaced. Other cells, and closures a
/// module holds, are left alone.
void refreshClosureWitnesses(VortexCore &core, std::span<const CellRef> cells);

/// Marks each of @p cells that is a closure root with a witness as a module's
/// (kModuleWitness). Answers whether that changed any cell.
bool settleModuleWitnesses(VortexCore &core, std::span<const CellRef> cells);

/// Why @p cell, a number given where a closure is applied, captured or used as
/// a lens, no longer names the closure it was taken for: nullopt when it is
/// fresh and for a cell that is not a closure value at all (closureValue()
/// refuses that by its own words). A number that names no cell is stale.
[[nodiscard]] std::optional<std::string>
closureStaleReason(const VortexCore &core, CellRef cell);

} // namespace zigzag::vortex
