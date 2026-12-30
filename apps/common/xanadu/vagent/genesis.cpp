/**
 * @file genesis.cpp
 * @brief The genesis `(a)`–`(e)` ceremony — see genesis.hpp for the
 *        ordering contract. Every arm reads through the fresh context's
 *        arena (base fall-through) and writes ordinary trailed arena
 *        ops; nothing here mints `d.patch` records or draws `patch:<n>`
 *        serials.
 */
#include "common/xanadu/vagent/genesis.hpp"

#include <bit>
#include <format>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "common/xanadu/compact_op.hpp"
#include "common/xanadu/publication.hpp"
#include "common/xanadu/scroll.hpp"
#include "common/xanadu/spool.hpp"
#include "common/xanadu/vagent/lineage.hpp"
#include "common/xanadu/vagent/records.hpp"
#include "common/xanadu/zigzag/cell_views.hpp"
#include "common/xanadu/zigzag/manifold.hpp"

namespace xanadu::vagent {
namespace {

using zigzag::DimRef;
using zigzag::DimVector;
using zigzag::Negward;
using zigzag::Posward;

// ---------------------------------------------------------------------------
// Rank/record helpers come from records.hpp — the `+d.vars`/`+d.patch`/
// `+d.recipe` shapes shared with meta.cpp.
// ---------------------------------------------------------------------------

/// `ensureDimension`'s resolution with meta.cpp's two-table arm: the
/// core's `d.dims` rank first (where rank-filed names live), then the
/// arena's `arenaDims_`/base surface — minting through the arena only
/// under the no-marks rule.
[[nodiscard]] std::expected<DimRef, std::string>
resolveDimension(zigzag::ArenaManifold &arena, VortexCore &core,
                 std::string_view name) {
  if (const auto dim = core.findDimension(name)) return *dim;
  if (const auto dim = arena.dimensionNamed(name)) return *dim;
  if (arena.outstandingMarks() != 0)
    return std::unexpected(
        std::format("genesis: dimension '{}' is not filed and cannot be "
                    "minted under live marks",
                    name));
  return arena.ensureDimension(name);
}

// ---------------------------------------------------------------------------
// (a) — the pairwise band comparand
// ---------------------------------------------------------------------------

/// Scroll identity by global key: `globalKeyOf`'s arm set minus
/// `localScroll` — a break marker names itself, a local span names the
/// (same-machine) local spool, an engaged external its `scrollKey`, a
/// fixed reserved id its own constant — and anything else is a
/// disengaged id, which fails outright.
[[nodiscard]] std::optional<std::string>
scrollIdentityOf(const xanadu::Store &store, const xanadu::ScrollId id) {
  if (id == xanadu::breakMarkerScroll)
    return std::string{xanadu::breakMarkerKey};
  if (id == xanadu::localScroll) return std::string{"local:"};
  if (xanadu::isReservedScroll(id)) return std::format("reserved:{}", id);
  const auto scroll = store.scroll(id);
  if (!scroll) return std::nullopt;
  return xanadu::scrollKey(*scroll);
}

/// Every non-scroll field of a `CompactOpNode`, verbatim. The node's
/// own `==` would drag `scrollId` into the comparison; identity travels
/// through scrollIdentityOf instead.
[[nodiscard]] bool sameNode(const xanadu::CompactOpNode &a,
                            const xanadu::CompactOpNode &b) noexcept {
  return a.parentIndex == b.parentIndex && a.kind == b.kind &&
         a.flags == b.flags && a.branchOrdinal == b.branchOrdinal &&
         a.at == b.at && a.length == b.length && a.to == b.to &&
         a.sourceAt == b.sourceAt && a.sourceLength == b.sourceLength &&
         a.sourceOpIndex == b.sourceOpIndex && a.linkId == b.linkId &&
         a.spanStart == b.spanStart && a.spanLength == b.spanLength &&
         a.value == b.value;
}

} // namespace

std::expected<void, std::string>
verifyLineageBand(const xanadu::Store &lineage, const xanadu::Store &received,
                  const std::uint32_t extent) {
  const auto &kept     = lineage.segmentedOps();
  const auto &incoming = received.segmentedOps();
  if (incoming.size() < extent)
    return std::unexpected(
        std::format("genesis (a): received band holds {} ops, fewer than the "
                    "recorded image extent {} — a prefix-less lineage refuses",
                    incoming.size(), extent));
  for (std::uint32_t i = 1; i <= extent; ++i) {
    const auto *keptNode = kept.get(i);
    const auto *node     = incoming.get(i);
    if (keptNode == nullptr || node == nullptr)
      return std::unexpected(std::format(
          "genesis (a): position {} is absent from a band spool", i));
    // The op's own name first: a permutation moves records, which moves
    // produces-ids off their positions.
    if (kept.idOf(i) != incoming.idOf(i))
      return std::unexpected(std::format(
          "genesis (a): position {} produces a different state — the "
          "received band is permuted or foreign",
          i));
    if (!sameNode(*keptNode, *node))
      return std::unexpected(std::format(
          "genesis (a): operation {} differs from the recorded lineage "
          "band",
          i));
    const auto keptScroll = scrollIdentityOf(lineage, keptNode->scrollId);
    const auto scroll     = scrollIdentityOf(received, node->scrollId);
    if (!keptScroll || !scroll)
      return std::unexpected(std::format(
          "genesis (a): operation {} names a scroll its store never "
          "recorded",
          i));
    if (*keptScroll != *scroll)
      return std::unexpected(
          std::format("genesis (a): operation {} names scroll '{}' where the "
                      "recorded band names '{}'",
                      i, *scroll, *keptScroll));
  }
  return {};
}

namespace {

// ---------------------------------------------------------------------------
// (b) — dim-name sweep + P15 re-registration
// ---------------------------------------------------------------------------

/// `ensureDimension` over one name; reports whether the mint arm ran —
/// a filed name resolves, an unfiled one mints the one arena-side twin
/// per cycle the spec allows (filing onto the kept store is the
/// plumbing's pre-fold job).
[[nodiscard]] std::expected<bool, std::string>
sweepDimName(zigzag::ArenaManifold &arena, VortexCore &core,
             std::string_view name) {
  const auto filed = core.findDimension(name).has_value() ||
                     arena.dimensionNamed(name).has_value();
  const auto dim = resolveDimension(arena, core, name);
  if (!dim) return std::unexpected(dim.error());
  return !filed;
}

/// The dim *name* surface: the sibling's `dimensionVocabulary` — the
/// 19 genesis names, the 12 apparatus dims, the 13 V10 `std:agent`
/// dims and every `dimensions()` member's content text — plus every
/// `+d.name` a `+d.recipe` member of a registered head carries (the
/// `dimConstant` names the image records).
[[nodiscard]] std::expected<std::pair<std::size_t, std::vector<std::string>>,
                            std::string>
sweepDimensionVocabulary(zigzag::ArenaManifold &arena, VortexCore &core,
                         CellRef agentCell, DimRef codeDim, DimRef recipeDim) {
  auto names           = dimensionVocabulary(arena);
  const auto step      = core.dims().step;
  const auto name      = core.dims().name;
  const auto scanRanks = [&](DimRef dim) {
    if (!zigzag::present(dim)) return;
    for (const auto head : zigzag::rankAfter(arena, agentCell, dim))
      for (const auto member : stepChain(arena, head, recipeDim, step))
        if (const auto nameCell = arena.linked(member, name, Posward))
          if (auto text = arena.textOf(*nameCell); !text.empty())
            names.insert(std::move(text));
  };
  scanRanks(codeDim);
  if (const auto kindRegDim = core.findDimension("d.kind-registered")) {
    scanRanks(*kindRegDim);
  } else if (const auto kindRegDim2 =
                 arena.dimensionNamed("d.kind-registered")) {
    scanRanks(*kindRegDim2);
  }

  std::size_t resolved = 0;
  std::vector<std::string> minted;
  for (const auto &name : names) {
    const auto fresh = sweepDimName(arena, core, name);
    if (!fresh) return std::unexpected(fresh.error());
    if (*fresh)
      minted.push_back(name);
    else
      ++resolved;
  }
  return std::pair{resolved, std::move(minted)};
}

// ---------------------------------------------------------------------------
// (d) — the ordinal d.patch replay
// ---------------------------------------------------------------------------

/// The goal/event symbol a patch hung its clause on: the declaration on
/// @p module's table (`+d.decl`) whose text is @p symbol. The module is the
/// patch's own `d.target-module` reference, so nothing is split out of a
/// spelling.
[[nodiscard]] std::expected<CellRef, std::string>
clauseHost(MetaRuntime &meta, zigzag::ArenaManifold &arena,
           std::optional<CellRef> module, std::string_view symbol) {
  if (!module || !arena.contains(*module))
    return std::unexpected(std::format(
        "replay host '{}': the patch names no module that still resolves",
        symbol));
  for (const auto candidate :
       zigzag::rankAfter(arena, *module, declarationDim(meta.core())))
    if (arena.textOf(candidate) == symbol) return candidate;
  return std::unexpected(std::format(
      "replay host '{}': no such symbol on the resolved module", symbol));
}

/// Drop a dead patch: unlink off the `d.patch` rank and tombstone the patch's
/// own cell on the agent's `d.patch-fault` rank — the tombstone a
/// resurrected tail-record consults before re-running. The patch cell, not
/// its label, is the key: it persists across geneses, and the label is
/// display text.
void dropPatch(zigzag::ArenaManifold &arena, VortexCore &core,
               const MetaBindSet &binds, CellRef patch, std::string_view why) {
  unlinkRank(arena, patch, binds.dims.patch);
  retirePatch(arena, core, binds.dims.patchFault, binds.dims.ref,
              binds.agentCell, patch, why);
}

/// One patch record's re-enactment. Install copies land in `installed`
/// for (e). Errors return as strings so the caller drops the record —
/// a dead patch is compaction, never a genesis refusal.
[[nodiscard]] std::expected<void, std::string>
replayPatch(MetaRuntime &meta, zigzag::ArenaManifold &arena,
            const MetaBindSet &binds, CellRef patch,
            std::vector<CellRef> &installed) {
  const auto &dims = meta.core().dims();
  const auto verb  = meta.patchVerb(patch);
  if (!verb)
    return std::unexpected(
        std::format("patch {}: record carries no replayable verb",
                    meta.labelOf(patch).value_or("")));
  const auto module = meta.patchModule(patch);
  const auto parent = meta.patchField(patch, "parent", true);
  const auto heads  = meta.patchHeads(patch);
  const auto label  = meta.labelOf(patch).value_or("");

  const auto reifyNamed =
      [&](std::size_t index) -> std::expected<CellRef, std::string> {
    if (index >= heads.size())
      return std::unexpected(
          std::format("patch {}: no recorded head at index {}", label, index));
    // The recorded head is a cell and must still be a d.code registration.
    // A lost one is a fault: no re-registration from its recipe and no
    // fall-through to a same-labelled head of the program image, which would
    // replay the patch against a different fragment without a word.
    const auto head = heads[index];
    if (!meta.codeRegistered(head))
      return std::unexpected(
          std::format("patch {}: recorded head '{}' is no longer on d.code",
                      label, meta.labelOf(head).value_or("")));
    auto copy = meta.reify(head);
    if (!copy)
      return std::unexpected(std::format("patch {}: {}", label, copy.error()));
    installed.push_back(*copy);
    return *copy;
  };

  if (*verb == PatchVerb::LearnPlan || *verb == PatchVerb::LearnHandler) {
    if (!parent || parent->empty())
      return std::unexpected(
          std::format("patch {}: record carries no parent host", label));
    const auto host = clauseHost(meta, arena, module, *parent);
    if (!host) return std::unexpected(host.error());
    if (heads.size() < 2)
      return std::unexpected(
          std::format("patch {}: record names fewer than two heads", label));
    // A fold that already carries this record's clause is the same install,
    // not a second: promote follows a reference by what it names, so any
    // state-side reference into the copy's cells carries the clause with it.
    // The clause is recognised by cell — the patch's own `d.patch-clause`
    // reference, still a member of the host's rank — never by its `+d.name`
    // text, which a rename or a colliding alias would fool. The clause keeps
    // its identity; its heads still join (e)'s sweep.
    if (const auto carried = patchClause(arena, patch, binds.dims.patchClause))
      if (std::ranges::contains(zigzag::rankAfter(arena, *host, dims.clause),
                                *carried)) {
        for (const auto dim : {dims.grab, dims.spin})
          if (const auto head = arena.linked(*carried, dim, Posward))
            installed.push_back(*head);
        return {};
      }
    // learn_plan's verbatim alias re-match: the folded rank's declared
    // clause carrying the alias unlinks again on regeneration — the
    // durable replacement the record describes.
    if (*verb == PatchVerb::LearnPlan)
      if (const auto alias = meta.patchField(patch, "alias", false))
        for (const auto clause : meta.clausesOf(*host))
          if (meta.labelOf(clause).value_or("") == *alias)
            unlinkRank(arena, clause, dims.clause);
    const auto test = reifyNamed(0);
    if (!test) return std::unexpected(test.error());
    const auto body = reifyNamed(1);
    if (!body) return std::unexpected(body.error());
    const auto clause = arena.makeCell();
    // The patch:<n> display label is a verbatim re-mint — a fresh label
    // cell written with the record's text, never a re-link of the record's
    // own label cell (its -d.name occupancy would evict and drop the
    // label at the second genesis). Nothing reads it back as identity.
    const auto labelCell = arena.makeCell(label);
    zigzag::expectWritten(arena.link(clause, dims.name, Posward, labelCell));
    meta.markApparatus(labelCell);
    zigzag::expectWritten(arena.link(clause, dims.grab, Posward, *test));
    zigzag::expectWritten(arena.link(clause, dims.spin, Posward, *body));
    if (*verb == PatchVerb::LearnHandler)
      if (const auto priority = meta.patchInt(patch, "priority"))
        if (const auto rec = varsRecord(arena, meta.core(), clause, "priority",
                                        /*mint=*/true))
          zigzag::expectWritten(arena.link(*rec, dims.values, Posward,
                                           arena.makeScalarCell(*priority)));
    // learn_plan/learn_handler bypass those verbs on replay, so the
    // clause owner stamp they now carry has to be re-applied here —
    // the reincarnated agent inherits its own learned clauses.
    meta.stampClauseOwner(clause);
    zigzag::expectWritten(
        arena.link(zigzag::rankTail(arena, *host, dims.clause), dims.clause,
                   Posward, clause));
    linkPatchClause(arena, meta.core(), binds.dims.patchClause, patch, clause);
    return {};
  }

  if (*verb == PatchVerb::LearnWhere || *verb == PatchVerb::LearnBody) {
    const auto clause = meta.patchTargetClause(patch);
    if (!clause)
      return std::unexpected(std::format(
          "patch {}: the patched clause no longer resolves", label));
    const auto copy = reifyNamed(0);
    if (!copy) return std::unexpected(copy.error());
    // The re-point: no prior head is needed — a program-original
    // attachment was never recorded, and the fold restored it.
    zigzag::expectWritten(arena.link(
        *clause, *verb == PatchVerb::LearnWhere ? dims.grab : dims.spin,
        Posward, *copy));
    return {};
  }

  if (*verb == PatchVerb::LearnMethod) {
    // The target is the symbol's own dotted name; the module it lives on is
    // the patch's `d.target-module` reference, so no spelling is split.
    const auto qualified = meta.patchField(patch, "target", true).value_or("");
    if (qualified.empty())
      return std::unexpected(
          std::format("patch {}: method record carries no target", label));
    if (!module || !arena.contains(*module))
      return std::unexpected(std::format(
          "patch {}: the recorded module no longer resolves", label));
    // graft_method's unlink-first rides the same verb: a folded symbol
    // carrying the qualified spelling leaves the rank before the fresh
    // one appends.
    const auto decl = declarationDim(meta.core());
    for (const auto symbol : zigzag::rankAfter(arena, *module, decl))
      if (arena.textOf(symbol) == qualified) {
        unlinkRank(arena, symbol, decl);
        break;
      }
    const auto copy = reifyNamed(0);
    if (!copy) return std::unexpected(copy.error());
    const auto symbol = arena.makeCell(qualified);
    zigzag::expectWritten(arena.link(symbol, dims.values, Posward, *copy));
    zigzag::expectWritten(arena.link(zigzag::rankTail(arena, *module, decl),
                                     decl, Posward, symbol));
    linkReference(arena, meta.core(), binds.dims.patchSymbol, patch, symbol);
    return {};
  }

  return std::unexpected(
      std::format("patch {}: record carries no replayable verb", label));
}

// ---------------------------------------------------------------------------
// (e) — the +d.refs rehydration sweep
// ---------------------------------------------------------------------------

/// The dim-record arm over one head's `+d.recipe`: every `+d.name`-
/// bearing member is a dim referent — ref-capture records write
/// `Int64(DimRef)` into the `+d.refFor`-paired slot, dim-field members
/// into the member cell itself. `dimHandled` collects the cells this
/// arm owns so the ordinary ref-record arm leaves them alone.
[[nodiscard]] std::expected<std::size_t, std::string>
rebindDimRecords(MetaRuntime &meta, zigzag::ArenaManifold &arena, CellRef head,
                 DimRef recipeDim, std::set<CellRef> &dimHandled) {
  std::size_t count = 0;
  const auto step   = meta.core().dims().step;
  const auto name   = meta.core().dims().name;
  for (const auto member : stepChain(arena, head, recipeDim, step)) {
    const auto nameCell = arena.linked(member, name, Posward);
    if (!nameCell || !arena.contains(*nameCell)) continue;
    const auto dim =
        resolveDimension(arena, meta.core(), arena.textOf(*nameCell));
    if (!dim) return std::unexpected(dim.error());
    if (const auto slot =
            arena.linked(member, meta.binds().dims.refFor, Posward)) {
      writeReferent(arena, *slot, *dim);
      dimHandled.insert(*slot);
    } else {
      writeInt(arena, member, static_cast<std::int64_t>(*dim));
      dimHandled.insert(member);
    }
    ++count;
  }
  return count;
}

/// One head's `+d.refs` records: name-records rebind by role.
[[nodiscard]] std::expected<std::size_t, std::string>
rebindRefs(MetaRuntime &meta, zigzag::ArenaManifold &arena, CellRef head,
           const std::set<CellRef> &dimHandled,
           std::vector<std::string> &faults) {
  const auto &dims   = meta.core().dims();
  const auto refsDim = meta.binds().dims.refs;
  const auto refDim  = meta.binds().dims.ref;
  std::size_t names  = 0;
  for (const auto record : stepChain(arena, head, refsDim, dims.step)) {
    const auto marked = arena.linked(record, refDim, Posward);
    if (!marked || !arena.contains(*marked))
      return std::unexpected("genesis (e): +d.refs record has no +d.ref cell");
    if (dimHandled.contains(*marked)) continue;
    const auto nameCell = arena.linked(record, dims.name, Posward);
    if (nameCell) {
      const auto label    = arena.textOf(*nameCell);
      const auto roleCell = arena.linked(record, dims.grab, Posward);
      const auto role     = roleCell ? arena.textOf(*roleCell) : std::string{};
      std::optional<CellRef> endpoint;
      if (role == "sentinel") {
        // Core-minted ephemeral sentinels (`none` / `[]`) land at a fresh
        // arena position per VortexCore instance and must rebind in (e).
        if (label == "$none") {
          endpoint = meta.core().noneCell();
        } else if (label == "$empty_list") {
          endpoint = meta.core().emptyListCell();
        }
      } else if (role == "call") {
        // module reference + Owner.name → the table's d.decl → +d.values → the
        // op-or-head hop: a rebind that only resolves *after* (d)'s
        // installs, which is why (e) runs last.
        if (const auto module =
                referenceOf(arena, record, meta.binds().dims.targetModule))
          if (const auto symbol = meta.symbolNamed(*module, label))
            if (const auto target = arena.linked(*symbol, dims.values, Posward))
              endpoint = meta.graphRoot(*target);
        // A call into a registered `code"…"` head carries no module — fall
        // back to the same d.code label walk run-role records take before
        // the arm gives up on the slot.
        if (!endpoint) endpoint = meta.codeNamed(label);
      } else {
        // run-role and ordinary name-records rebind through the
        // image/d.code label walk — a reference to the head.
        endpoint = meta.codeNamed(label);
      }
      if (endpoint) {
        writeReferent(arena, *marked, *endpoint);
        ++names;
      } else {
        faults.emplace_back(std::format(
            "genesis (e): {}-role name-record '{}' unresolved — the "
            "emission-fixed slot stays unwritten",
            role.empty() ? "plain" : role, label));
      }
      continue;
    }
    // A nameless record would be a marked position, which nothing mints any
    // more: every cell a recipe member or slot names is a reference cell.
    faults.emplace_back("genesis (e): +d.refs record carries no +d.name — "
                        "nothing to rebind");
  }
  return names;
}

} // namespace

std::expected<std::size_t, std::string>
registerProgramImage(const VortexCore &core, VortexVM &vm,
                     const CellRef imageRecord) {
  const auto &arena = core.arena();
  if (!arena.contains(imageRecord))
    return std::unexpected(
        "registerProgramImage: image record is not an arena cell");
  // The image record names its op-enumeration rank along d.image-ops; the
  // record's +d.values edge is the +d.step rank head. No key text is read:
  // the dimension is the field.
  const auto opsDim = core.findDimension(imageOpsDimensionName);
  const auto opsRecord =
      opsDim ? arena.linked(imageRecord, *opsDim, Posward) : std::nullopt;
  const auto opsHead =
      opsRecord ? arena.linked(*opsRecord, core.dims().values, Posward)
                : std::nullopt;
  if (!opsHead)
    return std::unexpected(
        "registerProgramImage: image record carries no ops rank");
  std::vector<CellRef> enumeration;
  for (const auto member :
       zigzag::rankAfter(arena, *opsHead, core.dims().step)) {
    // An op is named by a reference cell, so promote carries the
    // enumeration across a checkpoint without a restatement pass.
    const auto position = arena.handleTarget(member);
    if (!position || !arena.contains(*position))
      return std::unexpected(
          "registerProgramImage: ops member does not name a cell");
    enumeration.push_back(*position);
  }
  return vm.registerProgramOps(enumeration);
}

// ---------------------------------------------------------------------------
// The ceremony
// ---------------------------------------------------------------------------

std::expected<GenesisOutcome, std::string>
runGenesis(const xanadu::Store &lineage, const xanadu::Store &received,
           zigzag::ArenaManifold &arena, VortexCore &core, VortexVM &vm,
           const GenesisRoots &roots) {
  // (a) — lineage bind: the pairwise band comparand runs before any
  // root resolves; a permuted, foreign or prefix-less received band
  // fails closed.
  if (!roots.imageExtent)
    return std::unexpected(
        "genesis: the roots record names no image extent — nothing to "
        "bind a lineage against");
  if (const auto ok = verifyLineageBand(lineage, received, *roots.imageExtent);
      !ok)
    return std::unexpected(ok.error());

  GenesisOutcome out;
  out.opsCompared = *roots.imageExtent;

  // Root sanity before (b): a root naming no cell of the received fold
  // is a bind refusal — every later arm resolves through it.
  const auto requireRoot =
      [&](CellRef ref,
          std::string_view which) -> std::expected<void, std::string> {
    if (!zigzag::present(ref) || !arena.contains(ref))
      return std::unexpected(
          std::format("genesis (c): {} names no cell of the received "
                      "manifold",
                      which));
    return {};
  };
  if (const auto ok = requireRoot(roots.programRoot, "program root"); !ok)
    return std::unexpected(ok.error());
  if (const auto ok = requireRoot(roots.agentCell, "agent cell"); !ok)
    return std::unexpected(ok.error());
  if (const auto ok = requireRoot(roots.imageRecord, "image record"); !ok)
    return std::unexpected(ok.error());
  // The store's shape before anything is read in it: an agent written in an
  // older term shape would bind and then match nothing.
  if (const auto shape = checkLineageShape(arena, core, roots.agentCell);
      !shape)
    return std::unexpected("genesis: " + shape.error().describe());
  // programRef is an image-side ref: a persistent position inside the
  // band — an ephemeral ref or one past the extent is no lineage.
  if (zigzag::isEphemeral(roots.programRoot) ||
      roots.programRoot > *roots.imageExtent)
    return std::unexpected(
        "genesis (c): program root is not an image-side persistent ref");

  // (b) — dims then opcodes: the sweep's name surface covers the fixed
  // vocabulary, the fold's filed dims, and the dim names the registered
  // heads' recipes record; P15's registration reads the recorded
  // instruction enumeration, never a scan.
  const auto codeDim   = resolveDimension(arena, core, "d.code");
  const auto recipeDim = resolveDimension(arena, core, "d.recipe");
  if (!codeDim || !recipeDim)
    return std::unexpected(codeDim ? recipeDim.error() : codeDim.error());
  auto dims = sweepDimensionVocabulary(arena, core, roots.agentCell, *codeDim,
                                       *recipeDim);
  if (!dims) return std::unexpected(dims.error());
  out.dimsResolved      = dims->first;
  out.dimsMinted        = std::move(dims->second);
  const auto registered = registerProgramImage(core, vm, roots.imageRecord);
  if (!registered)
    return std::unexpected(std::format("genesis (b): {}", registered.error()));
  out.opsRegistered = *registered;

  // (c) — the bind set: minted through the V10/no-marks mechanism, the
  // lineage record bound beside.
  auto binds = mintMetaBindSet(arena, core, roots.programRoot, roots.agentCell);
  if (!binds)
    return std::unexpected(std::format("genesis (c): {}", binds.error()));
  binds->ownModule = roots.ownModule;
  binds->lineage   = MetaLineage{
        .programRef  = roots.programRoot,
        .imageExtent = *roots.imageExtent,
  };
  out.binds = *binds;

  MetaRuntime meta(core, vm, *binds);

  // (b½) — durable d.kind-registered heads rehydration before (d):
  // walk agentCell +d.kind-registered, rehydrate dim records and P16-promoted
  // OpHandle ref-records on each head, re-verify, re-bind opcodes in vm,
  // ensure presence on d.code, and trip the circuit breaker on failures.
  std::map<CellRef, std::set<CellRef>> preReboundDims;
  if (zigzag::present(out.binds.dims.kindRegistered) &&
      arena.contains(roots.agentCell)) {
    std::vector<CellRef> kindRegHeads;
    for (const auto h : zigzag::rankAfter(arena, roots.agentCell,
                                          out.binds.dims.kindRegistered)) {
      kindRegHeads.push_back(h);
    }
    std::size_t replayFailures = 0;
    for (const auto head : kindRegHeads) {
      const auto label = meta.labelOf(head).value_or("<unlabelled>");
      // Skip if unlearned or faulted.
      const std::string faultKey   = std::format("fault:{}", label);
      const std::string unlearnKey = std::format("unlearn:{}", label);
      if (varsRecord(arena, core, roots.agentCell, faultKey, /*mint=*/false)
              .has_value() ||
          varsRecord(arena, core, roots.agentCell, unlearnKey, /*mint=*/false)
              .has_value()) {
        continue;
      }

      if (replayFailures >= out.binds.limits.maxReplayFailures) {
        // Circuit breaker tripped.
        unlinkRank(arena, head, out.binds.dims.kindRegistered);
        if (const auto rec = varsRecord(arena, core, roots.agentCell, faultKey,
                                        /*mint=*/true)) {
          zigzag::expectWritten(arena.link(*rec, core.dims().values, Posward,
                                           arena.makeCell("circuit_breaker")));
        }
        out.faults.push_back(std::format(
            "kind-registered '{}': circuit breaker tripped", label));
        ++out.registeredHeadsDropped;
        continue;
      }

      // Rebind dim records before collectCoveredOps/validate/verifyClosed
      // read them. Ordinary references are reference cells, which promotion
      // carries by what they name, so they need no rehydration here.
      std::set<CellRef> dimHandled;
      const auto dimsDone = rebindDimRecords(meta, arena, head,
                                             out.binds.dims.recipe, dimHandled);
      if (!dimsDone) return std::unexpected(dimsDone.error());

      std::string failureReason;

      // Re-verify head.
      std::expected<std::vector<CellRef>, std::string> coveredOps =
          std::unexpected(failureReason);
      if (failureReason.empty()) {
        coveredOps = meta.collectCoveredOps(head);
        if (!coveredOps) {
          failureReason = coveredOps.error();
        } else {
          const auto entryOp =
              arena.linked(head, out.binds.dims.entry, Posward);
          if (!entryOp || !arena.contains(*entryOp)) {
            failureReason = "missing entry op";
          } else {
            bool expectPure = false;
            if (const auto descriptor =
                    arena.linked(head, core.dims().values, Posward)) {
              // The purity record rides the descriptor's d.fragment-pure.
              if (arena.contains(*descriptor))
                if (const auto rec = arena.linked(
                        *descriptor, fragmentRecordDims(core).pure, Posward))
                  if (const auto flag =
                          arena.linked(*rec, core.dims().values, Posward))
                    expectPure = arena.asBool(*flag).value_or(false) ||
                                 arena.asInt64(*flag).value_or(0) != 0;
            }
            const auto report = meta.validate(
                *entryOp, MetaValidateOptions{.runReachable = true,
                                              .expectPure   = expectPure});
            if (!report.ok) {
              failureReason = report.detail;
            } else {
              const auto closedReport = meta.verifyClosed(head);
              if (!closedReport.closed) {
                failureReason = closedReport.detail;
              }
            }
          }
        }
      }

      if (!failureReason.empty()) {
        ++replayFailures;
        ++out.registeredHeadsDropped;
        unlinkRank(arena, head, out.binds.dims.kindRegistered);
        unlinkRank(arena, head, out.binds.dims.code);
        if (const auto rec = varsRecord(arena, core, roots.agentCell, faultKey,
                                        /*mint=*/true)) {
          zigzag::expectWritten(arena.link(*rec, core.dims().values, Posward,
                                           arena.makeCell(failureReason)));
        }
        out.faults.push_back(
            std::format("kind-registered '{}': {}", label, failureReason));
      } else {
        preReboundDims.emplace(head, std::move(dimHandled));
        out.dimRecordsRebound += *dimsDone;
        for (const auto op : *coveredOps) {
          if (const auto kind = arena.asInt64(op)) {
            vm.setOpcodeKind(op, static_cast<OpcodeKind>(*kind));
          }
        }
        bool onCode = false;
        for (const auto m :
             zigzag::rankAfter(arena, roots.agentCell, out.binds.dims.code)) {
          if (m == head) {
            onCode = true;
            break;
          }
        }
        if (!onCode) {
          (void)meta.registerHead(head);
        }
        ++out.registeredHeadsRehydrated;
        out.opsRegistered += coveredOps->size();
      }
    }
  }

  // (d) — the ordinal d.patch replay: rank order is append order, and
  // the recorded ordinal is the tie-break authority. Replay mints no
  // patch records and draws no patch:<n> serial.
  std::vector<std::pair<CellRef, std::int64_t>> queue;
  {
    std::int64_t index = 0;
    for (const auto patch :
         zigzag::rankAfter(arena, roots.agentCell, binds->dims.patch)) {
      queue.emplace_back(
          patch, patchInt(arena, core, patch, "ordinal").value_or(index));
      ++index;
    }
  }
  std::ranges::stable_sort(queue, {},
                           &std::pair<CellRef, std::int64_t>::second);
  for (const auto &[patch, ordinal] : queue) {
    // The tombstone arm: a record already dropped once (its fault
    // tombstone persists) or retired by a clean unlearn stays out of
    // replay — a resurrected tail-record never re-runs. Matched by the
    // patch's cell; the label is not consulted.
    if (meta.patchRetired(patch)) continue;
    if (const auto ok =
            replayPatch(meta, arena, *binds, patch, out.installedCopies);
        !ok) {
      dropPatch(arena, core, *binds, patch, ok.error());
      ++out.patchesDropped;
      out.faults.emplace_back(ok.error());
    } else {
      ++out.patchesReplayed;
    }
  }

  // (e) — last: the +d.refs rehydration over registered heads *and*
  // (d)'s install set — the copies hang off program-side anchors a
  // head-only sweep never reaches.
  std::vector<CellRef> sweep;
  std::set<CellRef> sweepSeen;
  const auto addSweep = [&](CellRef head) {
    if (zigzag::present(head) && arena.contains(head) &&
        sweepSeen.insert(head).second) {
      sweep.push_back(head);
    }
  };
  for (const auto head :
       zigzag::rankAfter(arena, roots.agentCell, binds->dims.code)) {
    addSweep(head);
  }
  if (zigzag::present(binds->dims.kindRegistered)) {
    for (const auto head : zigzag::rankAfter(arena, roots.agentCell,
                                             binds->dims.kindRegistered)) {
      addSweep(head);
    }
  }
  for (const auto copy : out.installedCopies) {
    addSweep(copy);
  }
  for (const auto head : sweep) {
    std::set<CellRef> dimHandled;
    if (const auto it = preReboundDims.find(head); it != preReboundDims.end()) {
      dimHandled = it->second;
    } else {
      const auto dimsDone =
          rebindDimRecords(meta, arena, head, binds->dims.recipe, dimHandled);
      if (!dimsDone) return std::unexpected(dimsDone.error());
      out.dimRecordsRebound += *dimsDone;
    }
    const auto refs = rebindRefs(meta, arena, head, dimHandled, out.faults);
    if (!refs) return std::unexpected(refs.error());
    out.nameRecordsRebound += *refs;
  }

  return out;
}

} // namespace xanadu::vagent
