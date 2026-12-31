#pragma once

// Shared record/rank helpers for the `+d.vars` / `+d.patch` / `+d.recipe`
// cell shapes. meta.cpp (the runtime's mutation surface) and genesis.cpp
// (the replay ceremony) read and write the same records — keyed `d.vars`
// records, patch fields, `+d.step` chains and rank tails — so the cell
// manipulation lives once here rather than being re-implemented per TU.

#include "common/xanadu/identity/identity_layout.hpp"
#include "common/xanadu/vortex/vortex_core.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"
#include "common/xanadu/zigzag/cell_views.hpp"
#include "common/xanadu/zigzag/dim_vector.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <charconv>
#include <cstdint>
#include <expected>
#include <format>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace xanadu::vagent {

using zigzag::CellRef;
using zigzag::DimRef;
using zigzag::Negward;
using zigzag::Posward;
using zigzag::vortex::VortexCore;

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

/// VAgent's own fragment and program-image fields. Core genesis mints only
/// RunResume's d.fragment-result and d.fragment-produced; these belong to
/// VAgent, which mints them through findOrMintDimension and files them with
/// its lineage vocabulary.
inline constexpr std::string_view fragmentPureDimensionName = "d.fragment-pure";
inline constexpr std::string_view fragmentClosedDimensionName =
    "d.fragment-closed";
inline constexpr std::string_view fragmentArityDimensionName =
    "d.fragment-arity";
inline constexpr std::string_view fragmentParamDimensionName =
    "d.fragment-param";
inline constexpr std::string_view imageFloorDimensionName = "d.image-floor";
inline constexpr std::string_view imageOpsDimensionName   = "d.image-ops";
inline constexpr std::array kFragmentRecordDimensionNames{
    fragmentPureDimensionName,
    fragmentClosedDimensionName,
    fragmentArityDimensionName,
    fragmentParamDimensionName,
    imageFloorDimensionName,
    imageOpsDimensionName,
    zigzag::vortex::bodyLocalsDimensionName,
};

/// VAgent's declaration table: the agent's events, goals, predicates, skills
/// and methods hang on one table cell's rank along this dimension, the payload
/// root of the module's `vagent.declarations` block (vortex-module-abi.md
/// §11.3). Not d.symbols: that rank is the module's export table, which the
/// instance image's partial walk does not follow and importCells does not
/// copy, so declarations on it would not reach the image.
inline constexpr std::string_view declarationDimensionName = "d.decl";

/// The record of the declaration table that lists the cells `install` writes: a
/// cell for each used capacity, named by it, which holds the skill's frame, and
/// one for each of its methods, named `Capacity.method`, which holds its head.
/// They are empty while no skill of the capacity is installed.
inline constexpr std::string_view kInstallSlots = "installSlots";

/// The record of a handler's clause that says where it stands in its source:
/// the handlers of an event and of what it extends are on ranks of their own.
/// Only a program where that happens has it.
inline constexpr std::string_view kClausePosition = "position";

[[nodiscard]] inline DimRef declarationDim(VortexCore &core) {
  return core.findOrMintDimension(declarationDimensionName);
}

/// The dimensions of kFragmentRecordDimensionNames, resolved on one core.
struct FragmentRecordDims {
  DimRef pure;       ///< descriptor → purity record
  DimRef closed;     ///< descriptor → closed record
  DimRef arity;      ///< descriptor → arity record
  DimRef param;      ///< descriptor → parameter-type records
  DimRef locals;     ///< descriptor → the body's kept registers
  DimRef imageFloor; ///< image record → floor record
  DimRef imageOps;   ///< image record → ops-rank record
};

/// Find or mint VAgent's fragment record dimensions on @p core. A mint files
/// the d.dims rank, so call it outside a live mark.
[[nodiscard]] inline FragmentRecordDims fragmentRecordDims(VortexCore &core) {
  return FragmentRecordDims{
      .pure   = core.findOrMintDimension(fragmentPureDimensionName),
      .closed = core.findOrMintDimension(fragmentClosedDimensionName),
      .arity  = core.findOrMintDimension(fragmentArityDimensionName),
      .param  = core.findOrMintDimension(fragmentParamDimensionName),
      .locals =
          core.findOrMintDimension(zigzag::vortex::bodyLocalsDimensionName),
      .imageFloor = core.findOrMintDimension(imageFloorDimensionName),
      .imageOps   = core.findOrMintDimension(imageOpsDimensionName),
  };
}

/// A fragment descriptor's full declared signature in order: its
/// `d.fragment-param` records (@p paramDim), each `+d.name`-labelled and
/// `+d.values`-typed. This is VAgent's own record. The descriptor's `+d.grab`
/// chain is the shorter caller-bindable signature RunCall binds; it leaves out
/// a member head's trailing `$owner`, which the executor supplies and a
/// RunCall callee resolves from its caller's vars.
[[nodiscard]] inline std::vector<CellRef>
fragmentParameters(const zigzag::ArenaManifold &arena, const DimRef paramDim,
                   CellRef descriptor) {
  std::vector<CellRef> out;
  for (auto cell = arena.linked(descriptor, paramDim, Posward);
       cell && arena.contains(*cell);
       cell = arena.linked(*cell, paramDim, Posward))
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
/// ref. Promote follows it when the caller vouches it (`collectVouchList`),
/// so it needs no marker or inventory record. For a referent
/// that must exist; a missing one is a bug in the caller and refused by name
/// rather than written as a number a reader would take for a cell.
[[nodiscard]] inline CellRef refCell(zigzag::ArenaManifold &arena,
                                     zigzag::vortex::VortexCore &,
                                     CellRef ref) {
  if (const auto handle = optionalRefCell(arena, ref)) return *handle;
  throw std::logic_error("refCell: the referent is not a cell of the arena");
}

/// The rank vagent's keyed records hang off, on their own dimension. They used
/// to ride +d.vars, which is also the rank Vlog reads as "these cells are
/// variables": a record key is a cell with text and no value, and anything
/// that asked a pattern's cells "are you a variable" by rank membership
/// alone (PatternVars::isVar) would have said yes to one. Module symbols live
/// on d.symbols and the VM's fragment-descriptor records on their own field
/// dimensions, so they are not on the variable rank either.
inline constexpr std::string_view kRecordKeyDimName = "d.record-key";

[[nodiscard]] inline DimRef recordKeyDim(VortexCore &core) {
  return core.findOrMintDimension(kRecordKeyDimName);
}

/// Mint or find the record keyed @p key on @p owner.
///
/// The key rank is shared — module symbols' and their records' keys ride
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
  const auto vars = recordKeyDim(core);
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

/// The lineage shape: which term shape and record layout an agent's store was
/// written in. 1 is the flat +d.step terms and d.vars-keyed records that
/// carried no version at all; 2 is Vlog terms with records on d.record-key;
/// 3 adds the belief history (d.belief-history, d.retracted, d.supersedes);
/// 4 moves module symbols to d.symbols and the VM fragment/image records
/// off d.vars onto their own dimensions; 5 leaves a member head's trailing
/// `$owner` off the descriptor's caller-bindable `+d.grab` chain (the full
/// signature is the d.fragment-param records) and binds a member call's
/// RunCall/RunResume to the method's head, not its symbol, since the VM
/// follows neither convention any more; 6 calls a capacity's method through the
/// cells `install` fills (kInstallSlots) instead of a host step, and keeps the
/// runtime's own records of an agent under names that begin with `$`, which no
/// field has. Its fragment descriptors list the registers a call keeps. Agents
/// regenerate from `.vagent` source, so an older store is refused by number
/// rather than read in a shape the matchers no longer know: a belief of the old
/// shape would match nothing, silently.
inline constexpr std::int64_t kLineageShapeVersion = 6;
inline constexpr std::string_view kLineageShapeKey = "$lineageShape";

/// An agent store whose shape version is missing or is not the current one.
struct LineageShapeRefusal {
  std::optional<std::int64_t> found; ///< nullopt: the store carries no version
  std::int64_t expected{kLineageShapeVersion};

  [[nodiscard]] std::string describe() const {
    return found ? std::format("lineage shape version {} is not the supported "
                               "version {}; regenerate the agent from its "
                               ".vagent source",
                               *found, expected)
                 : std::format("the store carries no lineage shape version "
                               "(supported version {}); regenerate the agent "
                               "from its .vagent source",
                               expected);
  }
};

/// The four dims a pid's components leave along (kAgentDimensionNames files
/// them). A pid is a cell of its own and its parts are cells on these dims, so
/// a node named `3:x` or a cursor of digits can never be mistaken for a
/// separator or a length: nothing is split back apart.
inline constexpr std::string_view kPidNodeDim     = "d.pid-node";
inline constexpr std::string_view kPidCursorDim   = "d.pid-cursor";
inline constexpr std::string_view kPidEpochDim    = "d.pid-epoch";
inline constexpr std::string_view kPidSequenceDim = "d.pid-sequence";

/// Make a pid cell for @p pid and link it as @p record's `+d.values` value.
/// Epoch and sequence are unsigned 64-bit; the scalar cell is signed, so the
/// bits ride through bit_cast and read back the same way.
inline void writePid(zigzag::ArenaManifold &arena, VortexCore &core,
                     CellRef record, const xanadu::identity::ActorPid &pid) {
  const auto part = [&](std::string_view dim, CellRef value, CellRef holder) {
    zigzag::expectWritten(
        arena.link(holder, core.findOrMintDimension(dim), Posward, value));
  };
  const auto holder = arena.makeCell();
  part(kPidNodeDim, arena.makeCell(pid.node), holder);
  part(kPidCursorDim, arena.makeCell(pid.cursor), holder);
  part(kPidEpochDim,
       arena.makeScalarCell(std::bit_cast<std::int64_t>(pid.epoch)), holder);
  part(kPidSequenceDim,
       arena.makeScalarCell(std::bit_cast<std::int64_t>(pid.spawnSequence)),
       holder);
  if (arena.linked(record, core.dims().values, Posward))
    zigzag::expectWritten(arena.unlink(record, core.dims().values, Posward));
  zigzag::expectWritten(
      arena.link(record, core.dims().values, Posward, holder));
}

/// The pid @p record's value cell carries, when every component is present
/// and the pid is valid.
[[nodiscard]] inline std::optional<xanadu::identity::ActorPid>
readPid(zigzag::ArenaManifold &arena, VortexCore &core, CellRef record) {
  const auto holder = arena.linked(record, core.dims().values, Posward);
  if (!holder) return std::nullopt;
  const auto at = [&](std::string_view dim) {
    return arena.linked(*holder, core.findOrMintDimension(dim), Posward);
  };
  const auto node   = at(kPidNodeDim);
  const auto cursor = at(kPidCursorDim);
  const auto epoch  = at(kPidEpochDim);
  const auto seq    = at(kPidSequenceDim);
  if (!node || !cursor || !epoch || !seq) return std::nullopt;
  const auto epochBits = arena.asInt64(*epoch);
  const auto seqBits   = arena.asInt64(*seq);
  if (!epochBits || !seqBits) return std::nullopt;
  xanadu::identity::ActorPid pid{
      .node          = std::string{arena.textOf(*node)},
      .cursor        = std::string{arena.textOf(*cursor)},
      .epoch         = std::bit_cast<std::uint64_t>(*epochBits),
      .spawnSequence = std::bit_cast<std::uint64_t>(*seqBits)};
  return pid.isValid() ? std::optional{std::move(pid)} : std::nullopt;
}

/// Write the current shape version on @p agent. Genesis from source calls this
/// once, when the agent cell is minted.
inline void writeLineageShape(zigzag::ArenaManifold &arena, VortexCore &core,
                              CellRef agent) {
  if (const auto record =
          varsRecord(arena, core, agent, kLineageShapeKey, true))
    zigzag::expectWritten(
        arena.link(*record, core.dims().values, Posward,
                   arena.makeScalarCell(kLineageShapeVersion)));
}

/// Whether @p agent's store was written in the current shape. Reads without
/// minting: a store of the old shape never filed the record-key dimension, and
/// the check must not create one to look in.
[[nodiscard]] inline std::expected<void, LineageShapeRefusal>
checkLineageShape(zigzag::ArenaManifold &arena, VortexCore &core,
                  CellRef agent) {
  std::optional<std::int64_t> found;
  if (core.findDimension(kRecordKeyDimName) ||
      arena.dimensionNamed(kRecordKeyDimName))
    if (const auto record =
            varsRecord(arena, core, agent, kLineageShapeKey, false))
      if (const auto value = arena.linked(*record, core.dims().values, Posward))
        found = arena.asInt64(*value);
  if (found == kLineageShapeVersion) return {};
  return std::unexpected(LineageShapeRefusal{.found = found});
}

/// The same check without a VortexCore, for the re-genesis path, which runs
/// before a fresh context exists. It resolves the two dimensions read-only,
/// so a store that never filed d.record-key reports "no version" rather than
/// minting one.
[[nodiscard]] inline std::expected<void, LineageShapeRefusal>
checkLineageShape(zigzag::ArenaManifold &arena, CellRef agent) {
  std::optional<std::int64_t> found;
  const auto recordKey = arena.dimensionNamed(kRecordKeyDimName);
  const auto values    = arena.dimensionNamed("d.values");
  const auto owner     = arena.dimensionNamed("d.owner");
  if (recordKey && values) {
    for (const auto record : zigzag::rankAfter(arena, agent, *recordKey)) {
      if (arena.textOf(record) != kLineageShapeKey) continue;
      if (owner) {
        const auto scope = arena.linked(record, *owner, Posward);
        // Unscoped records (test fixtures, pre-scope writes) match any
        // owner; a scoped record must name this agent.
        if (scope && arena.handleTarget(*scope) != std::optional{agent})
          continue;
      }
      if (const auto value = arena.linked(record, *values, Posward))
        found = arena.asInt64(*value);
      break;
    }
  }
  if (found == kLineageShapeVersion) return {};
  return std::unexpected(LineageShapeRefusal{.found = found});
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

/// A patch record's text field: `descriptor` selects the `+d.values`
/// descriptor's `d.vars` chain (target/verb/parent), false selects the
/// patch cell's own (alias).
[[nodiscard]] inline std::optional<std::string>
patchField(zigzag::ArenaManifold &arena, VortexCore &core, CellRef patch,
           std::string_view key, bool descriptor) {
  const auto owner = descriptor
                         ? arena.linked(patch, core.dims().values, Posward)
                         : std::optional{patch};
  if (!owner || !arena.contains(*owner)) return std::nullopt;
  for (const auto record :
       zigzag::rankAfter(arena, *owner, recordKeyDim(core))) {
    if (arena.textOf(record) == key) {
      const auto value = arena.linked(record, core.dims().values, Posward);
      if (!value) return std::nullopt;
      return arena.textOf(*value);
    }
  }
  return std::nullopt;
}

/// A scalar field of the patch cell's own `d.vars` (ordinal, priority), as
/// the value the cell holds: a number never takes a detour through its text.
[[nodiscard]] inline std::optional<std::int64_t>
patchInt(zigzag::ArenaManifold &arena, VortexCore &core, CellRef patch,
         std::string_view key) {
  if (!arena.contains(patch)) return std::nullopt;
  for (const auto record : zigzag::rankAfter(arena, patch, recordKeyDim(core)))
    if (arena.textOf(record) == key)
      if (const auto value = arena.linked(record, core.dims().values, Posward))
        return arena.asInt64(*value);
  return std::nullopt;
}

/// Append one registered head to a patch's `+d.patch-head` chain: a record
/// whose `+d.ref` names @p head. The head's cell is the identity replay and
/// undo compare, never its `+d.name` text (a rename or a same-labelled image
/// head would fool a name). @p tail is the chain's last record, or nullopt for
/// the first; the new tail is returned so the caller threads it.
inline CellRef appendPatchHead(zigzag::ArenaManifold &arena, VortexCore &core,
                               DimRef patchHead, DimRef refDim, CellRef patch,
                               std::optional<CellRef> tail, CellRef head) {
  const auto record = arena.makeCell();
  linkReference(arena, core, refDim, record, head);
  if (tail)
    zigzag::expectWritten(arena.link(*tail, core.dims().step, Posward, record));
  else
    zigzag::expectWritten(arena.link(patch, patchHead, Posward, record));
  return record;
}

/// The registered heads a patch installed, in chain order. A record that names
/// no cell ends the chain (the chain is positional, so reading past a hole
/// would give later heads the wrong index); a reader that wants index N then
/// finds it missing and says so.
[[nodiscard]] inline std::vector<CellRef>
patchHeads(zigzag::ArenaManifold &arena, VortexCore &core, CellRef patch,
           DimRef patchHead, DimRef refDim) {
  std::vector<CellRef> heads;
  for (const auto record :
       stepChain(arena, patch, patchHead, core.dims().step)) {
    const auto head = referenceOf(arena, record, refDim);
    if (!head) break;
    heads.push_back(*head);
  }
  return heads;
}

/// A clause's `+d.holder` owner: the clause's own mark first, then the
/// host symbol's first-writer mark — every writer (Lowerer::mintClause,
/// Lowerer::mintHolder, MetaRuntime::stampClauseOwner) writes the same
/// reference cell. Nullopt is the legacy broadcast: an unmarked
/// clause selects and runs for every bound agent.
[[nodiscard]] inline std::optional<CellRef>
clauseOwnerCell(zigzag::ArenaManifold &arena, DimRef holder, CellRef clause,
                CellRef host) {
  for (const CellRef cell : {clause, host}) {
    if (const auto mark = arena.linked(cell, holder, Posward))
      if (const auto owner = arena.handleTarget(*mark)) return *owner;
  }
  return std::nullopt;
}

/// The `+d.dirs` directory cell @p member sits on — the directory whose
/// `+d.agents` rank holds it. Nullopt when the member is on no
/// directory: hand-bound cells and images lowered before directories
/// existed carry no module context to resolve.
[[nodiscard]] inline std::optional<CellRef>
memberDirectoryOf(zigzag::ArenaManifold &arena, VortexCore &core, DimRef dirs,
                  DimRef agents, CellRef member) {
  if (!zigzag::present(member)) return std::nullopt;
  for (const CellRef dir : zigzag::rankAfter(arena, core.home(), dirs))
    for (const CellRef m : zigzag::rankAfter(arena, dir, agents))
      if (m == member) return dir;
  return std::nullopt;
}

/// The module cell @p member's directory declares. Each `lowerProgram`
/// stamps its directory's `+d.name` with the `ownModule` cell, so the
/// per-agent module resolution `binds.ownModule` and spawn placement
/// need is one edge once the directory is known. Nullopt for members on
/// no directory or directories minted before the stamp existed — the
/// caller falls back to the first `+d.stdlib` member.
[[nodiscard]] inline std::optional<CellRef>
agentModuleCellOf(zigzag::ArenaManifold &arena, VortexCore &core, DimRef dirs,
                  DimRef agents, CellRef member) {
  const auto dir = memberDirectoryOf(arena, core, dirs, agents, member);
  if (!dir) return std::nullopt;
  return arena.linked(*dir, core.dims().name, Posward);
}

/// A member cell's agent *type*: the first same-named member of its own
/// directory. Declared agents file during lowering and spawned
/// incarnations append later on the same `+d.agents` rank, so the head
/// of a name group is always the declaration every incarnation of that
/// agent type shares. Clause `+d.holder` ownership names the declaring
/// agent cell; an incarnation must match it through this type cell or
/// its clauses would never run on a spawned member's turn.
[[nodiscard]] inline std::optional<CellRef>
agentTypeCellOf(zigzag::ArenaManifold &arena, VortexCore &core, DimRef dirs,
                DimRef agents, CellRef member) {
  if (!zigzag::present(member)) return std::nullopt;
  const auto nameEdge = arena.linked(member, core.dims().name, Posward);
  if (!nameEdge) return std::nullopt;
  const auto wanted = arena.textOf(*nameEdge);
  // The member's own directory scopes the name match — a same-named
  // agent in another module is a different type and must not answer.
  const auto home = memberDirectoryOf(arena, core, dirs, agents, member);
  if (!home) return std::nullopt;
  for (const CellRef m : zigzag::rankAfter(arena, *home, agents)) {
    const auto ne = arena.linked(m, core.dims().name, Posward);
    if (ne && arena.textOf(*ne) == wanted) return m;
  }
  return member;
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
