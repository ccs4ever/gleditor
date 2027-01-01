#include "common/xanadu/vagent/meta.hpp"

#include "common/xanadu/foreign_op_handle.hpp"
#include "common/xanadu/scalar.hpp"
#include "common/xanadu/vagent/module.hpp"
#include "common/xanadu/vagent/opcode_policy.hpp"
#include "common/xanadu/vagent/pattern_vars.hpp"
#include "common/xanadu/vagent/records.hpp"
#include "common/xanadu/vagent/term_args.hpp"

#include <algorithm>
#include <bit>
#include <cerrno>
#include <cstdlib>
#include <deque>
#include <format>
#include <map>
#include <ranges>
#include <set>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace xanadu::vagent {
namespace {

/// The apparatus dims §6.1's bind set carries, in file order.
constexpr std::pair<const char *, DimRef MetaDimensions::*> kDimNames[] = {
    {"d.code", &MetaDimensions::code},
    {"d.patch", &MetaDimensions::patch},
    {"d.weight", &MetaDimensions::weight},
    {"d.synapse", &MetaDimensions::synapse},
    {"d.entry", &MetaDimensions::entry},
    {"d.patch-head", &MetaDimensions::patchHead},
    {"d.validate", &MetaDimensions::validate},
    {"d.refs", &MetaDimensions::refs},
    {"d.ref", &MetaDimensions::ref},
    {"d.recipe", &MetaDimensions::recipe},
    {"d.refFor", &MetaDimensions::refFor},
    {"d.lineage", &MetaDimensions::lineage},
    {"d.kind-registered", &MetaDimensions::kindRegistered},
    {"d.pending-reg", &MetaDimensions::pendingReg},
    {"d.ast.kinds", &MetaDimensions::astKinds},
    {"d.patch-clause", &MetaDimensions::patchClause},
    {"d.patch-symbol", &MetaDimensions::patchSymbol},
    {"d.patch-target", &MetaDimensions::patchTarget},
    {"d.patch-over", &MetaDimensions::patchOver},
    {"d.patch-fault", &MetaDimensions::patchFault},
    {"d.patch-unlearn", &MetaDimensions::patchUnlearn},
    {"d.target-module", &MetaDimensions::targetModule},
    {"d.apparatus", &MetaDimensions::apparatus},
    {"d.decl", &MetaDimensions::declarations},
};

/// The dim names of `MetaDimensions::patchVerb`, in `PatchVerb` order. They
/// are dimension names, the one place a verb is spelled.
constexpr std::array<const char *, 5> kPatchVerbDimNames = {
    "d.learn-plan", "d.learn-handler", "d.learn-where",
    "d.learn-body", "d.learn-method",
};

/// `d.clone` — the binding dim `capture_slot_clone` appends `cap$N` cells
/// onto (§6.3). Not part of the §6.1 read-surface bind set; reify
/// resolves it by name and mints it lazily outside marks, matching the
/// no-marks dimension rule.
constexpr std::string_view kCloneDimName = "d.clone";

/// `next_rand`'s LCG (§8.6): `a·s + c mod 2^64` — Vortex carries no XOR
/// or shift, so the prelude computes it by `DivMod`/`Mod` halves; the
/// engine arm is plain unsigned wraparound, which is defined.
constexpr std::uint64_t kLcgA = 6364136223846793005ULL;
constexpr std::uint64_t kLcgC = 1442695040888963407ULL;

/// `graphRoot`'s `+d.entry` chain bound: wrapper heads delegate to
/// their attach head (see `wrap`), so resolution hops until an op or
/// a dead end — the bound turns a malformed cycle into a miss rather
/// than a hang.
constexpr std::size_t kMaxEntryChain = 16;

template <std::ranges::input_range R> [[nodiscard]] auto collect(R &&range) {
  return std::ranges::to<std::vector>(std::forward<R>(range));
}

} // namespace

// ---------------------------------------------------------------------------
// Harness bind-set mint (V10/no-marks)
// ---------------------------------------------------------------------------

std::expected<MetaBindSet, std::string>
mintMetaBindSet(zigzag::ArenaManifold &arena, VortexCore &core,
                CellRef programRoot, CellRef agentCell) {
  if (arena.outstandingMarks() != 0)
    return std::unexpected(
        "meta bind mint refuses under live marks: arena-local dimension "
        "state is not trailed and would desync on release");
  if (!arena.contains(programRoot) || !arena.contains(agentCell))
    return std::unexpected("meta bind mint: roots must name arena cells");

  MetaBindSet binds;
  binds.programRoot = programRoot;
  binds.agentCell   = agentCell;
  for (const auto &[name, member] : kDimNames) {
    const auto dim = core.findOrMintDimension(name);
    if (!zigzag::present(dim))
      return std::unexpected(std::format(
          "meta bind mint: dimension '{}' could not be filed", name));
    binds.dims.*member = dim;
  }
  for (std::size_t verb = 0; verb < kPatchVerbDimNames.size(); ++verb) {
    const auto dim = core.findOrMintDimension(kPatchVerbDimNames[verb]);
    if (!zigzag::present(dim))
      return std::unexpected(
          std::format("meta bind mint: dimension '{}' could not be filed",
                      kPatchVerbDimNames[verb]));
    binds.dims.patchVerb[verb] = dim;
  }
  binds.dims.fragment = fragmentRecordDims(core);

  // §6.1: the opcode enum's integers arrive as bound data cells, not
  // prelude literals — same for the arity table and the impure-kind
  // set.
  const auto mintInt = [&](std::int64_t value) {
    return arena.makeScalarCell(value);
  };
  binds.validate.linkedCeiling =
      mintInt(static_cast<std::int64_t>(zigzag::vortex::lastOpcode));
  binds.validate.arityTable    = arena.makeCell();
  binds.validate.variadicKinds = arena.makeCell();
  binds.validate.impureKinds   = arena.makeCell();

  // Canonical VAgent arity, one (op, in, out) triple per validatable
  // kind on the table cell's `+d.step` rank, plus the variadic strides and
  // impure kinds. Which kinds is VAgent's policy (opcode_policy.hpp); their
  // shapes are the opcode table's. VAgent deliberately uses the row's
  // canonical `in`/`out`, never `acceptedForms`: the VM's legacy forms are
  // executable but are not shapes the VAgent compiler may emit. A bounded
  // variadic row carries (kind, stride, maxInputCount), so Linked's canonical
  // filter form is 4 or 6, not 8.
  const auto stepDim   = core.dims().step;
  CellRef tableTail    = binds.validate.arityTable;
  CellRef variadicTail = binds.validate.variadicKinds;
  CellRef impureTail   = binds.validate.impureKinds;
  const auto append    = [&](CellRef &tail, const std::int64_t value) {
    const auto cell = mintInt(value);
    zigzag::expectWritten(arena.link(tail, stepDim, Posward, cell));
    tail = cell;
  };
  for (const auto &row : zigzag::vortex::opcodeTable) {
    if (!vagentValidates(row.kind)) continue;
    const auto ordinal = static_cast<std::int64_t>(row.kind);
    const auto in      = vagentInputShape(row.kind);
    const auto out     = vagentOutputShape(row.kind);
    append(tableTail, ordinal);
    append(tableTail, in.fixed);
    append(tableTail, out.fixed);
    if (in.variadic()) {
      append(variadicTail, ordinal);
      append(variadicTail, in.stride);
      append(variadicTail,
             static_cast<std::int64_t>(zigzag::vortex::maximumInputCount(in)));
    }
    if (vagentImpure(row.kind)) append(impureTail, ordinal);
    // A read of a link takes one operand less than a write of it.
    if (vagentReadsLink(row.kind, kLinkReadInputs)) {
      append(tableTail, ordinal);
      append(tableTail, static_cast<std::int64_t>(kLinkReadInputs));
      append(tableTail, out.fixed);
    }
    // Host-call Nops: one (Nop, in, 1) row per admitted input count.
    if (row.kind == OpcodeKind::Nop)
      for (std::size_t inputs = 0; inputs <= kHostCallMaxInputs; ++inputs) {
        append(tableTail, ordinal);
        append(tableTail, static_cast<std::int64_t>(inputs));
        append(tableTail, 1);
      }
  }

  // The durable lineage record lowerProgram filed beside the image —
  // learn_*'s §6.6 gate and genesis (c)'s bind both read it. An image
  // whose lowering never filed one (hand-minted fixtures) binds no
  // lineage, and the gate refuses closed as it always has.
  if (const auto rec =
          varsRecord(arena, core, programRoot, "imageExtent", false))
    if (const auto v = arena.linked(*rec, core.dims().values, Posward))
      if (const auto extent = arena.asInt64(*v); extent && *extent > 0)
        binds.lineage =
            MetaLineage{.programRef  = programRoot,
                        .imageExtent = static_cast<std::uint32_t>(*extent)};
  return binds;
}

// ---------------------------------------------------------------------------
// Roots and the reflect family
// ---------------------------------------------------------------------------

std::optional<CellRef> MetaRuntime::moduleNamed(std::string_view path) const {
  // The own path names the agent's own table, the instance image's: the
  // published generation at the same path is the template, which no verb
  // reads or writes.
  if (zigzag::present(binds_.ownModule) && arena().contains(binds_.ownModule) &&
      arena().textOf(binds_.ownModule) == path)
    return binds_.ownModule;
  for (const auto candidate :
       zigzag::rankAfter(arena(), binds_.programRoot, core_.dims().stdlib))
    if (arena().textOf(candidate) == path) {
      if (const auto table = declarationTable(arena(), core_, candidate))
        return *table;
      return candidate;
    }
  return std::nullopt;
}

std::optional<CellRef> MetaRuntime::symbolNamed(std::string_view owner,
                                                std::string_view name) const {
  const auto module = moduleNamed(owner);
  if (!module) return std::nullopt;
  return symbolNamed(*module, name);
}

std::optional<CellRef> MetaRuntime::symbolNamed(CellRef module,
                                                std::string_view name) const {
  if (!arena().contains(module)) return std::nullopt;
  // The retired patch that installed a symbol is what the suppression check
  // keys on, so a resurrected learn_method symbol stays unresolvable even
  // though its d.decl link never persisted as removed.
  for (const auto symbol : zigzag::rankAfter(arena(), module, declDim()))
    if (arena().textOf(symbol) == name && !symbolRetired(symbol)) return symbol;
  return std::nullopt;
}

std::vector<CellRef> MetaRuntime::clausesOf(CellRef cell) const {
  std::vector<CellRef> out;
  for (const auto clause :
       zigzag::rankAfter(arena(), cell, core_.dims().clause))
    // A resurrected-but-tombstoned clause stays unresolvable: promote commits
    // the unlink only for lineages written under commitShadowed (Clears) —
    // older stores carry the shadow-drop without the clear, so rank
    // membership alone cannot name it dead; the patch's tombstone can.
    if (!clauseRetired(clause)) out.push_back(clause);
  return out;
}

std::optional<std::string> MetaRuntime::labelOf(CellRef cell) const {
  const auto label = arena().linked(cell, core_.dims().name, Posward);
  if (!label || !arena().contains(*label)) return std::nullopt;
  return arena().textOf(*label);
}

std::optional<CellRef>
MetaRuntime::planNamed(std::string_view label,
                       std::optional<CellRef> module) const {
  const auto match = [&](CellRef host) -> std::optional<CellRef> {
    for (const auto symbol : zigzag::rankAfter(arena(), host, declDim()))
      for (const auto clause : clausesOf(symbol))
        if (!apparatusLabelled(clause) && labelOf(clause).value_or("") == label)
          return clause;
    return std::nullopt;
  };
  if (module) return match(*module);
  // No first match across modules: a bare label is the agent's own.
  if (!zigzag::present(binds_.ownModule) || !arena().contains(binds_.ownModule))
    return std::nullopt;
  return match(binds_.ownModule);
}

std::optional<CellRef> MetaRuntime::codeNamed(std::string_view label) const {
  if (label.starts_with("boot:")) return std::nullopt;
  // The agent's registered `d.code` heads first — no first-`:` split;
  // `demo:Forager.f` is an opaque label, never `code_named("f")` on a
  // `demo` module arm.
  for (const auto head :
       zigzag::rankAfter(arena(), binds_.agentCell, binds_.dims.code))
    if (labelOf(head).value_or("") == label) return head;

  // Fallthrough: the program-image label walk — the §6.6 program
  // vocabulary outbound from the program root. A head-shaped cell
  // (carries `+d.entry`) whose `+d.name` text is the label wins.
  const auto &dims          = core_.dims();
  std::vector<DimRef> vocab = {
      dims.stdlib, dims.symbols,      dims.vars,        dims.clause,
      dims.values, binds_.dims.entry, dims.grab,        dims.spin,
      dims.step,   dims.contract,     binds_.dims.refs, binds_.dims.recipe,
      declDim()};
  if (const auto extends = arena().dimensionNamed("d.extends"))
    vocab.push_back(*extends);
  // The own table is a root of its own: the image is reached from home only
  // through the ownModule record's reference, which no link walk follows.
  std::set<CellRef> seen{binds_.programRoot};
  std::deque<CellRef> frontier{binds_.programRoot};
  if (zigzag::present(binds_.ownModule) && arena().contains(binds_.ownModule) &&
      seen.insert(binds_.ownModule).second)
    frontier.push_back(binds_.ownModule);
  std::size_t steps = 0;
  const auto bound  = arena().traversalBound();
  while (!frontier.empty() && steps++ < bound) {
    const auto cell = frontier.front();
    frontier.pop_front();
    if (arena().linked(cell, binds_.dims.entry, Posward).has_value() &&
        labelOf(cell).value_or("") == label)
      return cell;
    for (const auto dim : vocab)
      for (const auto next : zigzag::rankAfter(arena(), cell, dim))
        if (seen.insert(next).second) frontier.push_back(next);
  }
  return std::nullopt;
}

// ---------------------------------------------------------------------------
// Memoized test/body wrappers (§6.1's memoization contract)
// ---------------------------------------------------------------------------

bool MetaRuntime::isOpCell(CellRef cell) const {
  const auto ordinal = arena().asInt64(cell);
  if (!ordinal) return false;
  const auto ceiling =
      arena()
          .asInt64(binds_.validate.linkedCeiling)
          .value_or(static_cast<std::int64_t>(zigzag::vortex::lastOpcode));
  return *ordinal >= 0 && *ordinal <= ceiling;
}

std::optional<CellRef> MetaRuntime::graphRoot(CellRef attach) const {
  // Op first, head second (§6.1's discriminator): an op cell is the
  // graph root directly; a head carries `+d.entry` toward it. The hop
  // is transitive rather than once — a memoized wrapper head cannot
  // `+d.entry →` the same root its attach does (`-d.entry` is
  // single-valued per cell, so the second link would evict the
  // attach's), so it delegates to the attach head and the chain
  // resolves onward to the op. Bounded against link cycles.
  auto current = attach;
  for (std::size_t hops = 0; hops <= kMaxEntryChain; ++hops) {
    if (isOpCell(current)) return current;
    const auto next = arena().linked(current, binds_.dims.entry, Posward);
    if (!next || !arena().contains(*next)) return std::nullopt;
    current = *next;
  }
  return std::nullopt;
}

std::optional<CellRef>
MetaRuntime::varsRecord(CellRef owner, std::string_view key, bool mint) const {
  return vagent::varsRecord(arena(), core_, owner, key, mint);
}

void MetaRuntime::markUnlearned(CellRef patch) const {
  retirePatch(arena(), core_, binds_.dims.patchUnlearn, binds_.dims.ref,
              binds_.agentCell, patch, std::nullopt);
}

void MetaRuntime::markFaulted(CellRef patch, std::string_view why) const {
  retirePatch(arena(), core_, binds_.dims.patchFault, binds_.dims.ref,
              binds_.agentCell, patch, why);
}

bool MetaRuntime::patchRetired(CellRef patch) const {
  return vagent::patchRetired(arena(), binds_.dims.patchFault, binds_.dims.ref,
                              binds_.agentCell, patch) ||
         vagent::patchRetired(arena(), binds_.dims.patchUnlearn,
                              binds_.dims.ref, binds_.agentCell, patch);
}

bool MetaRuntime::clauseRetired(CellRef clause) const {
  for (const auto patch : retiredPatches(arena(), binds_.dims.patchUnlearn,
                                         binds_.dims.ref, binds_.agentCell))
    if (patchClause(arena(), patch, binds_.dims.patchClause) == clause)
      return true;
  return false;
}

bool MetaRuntime::symbolRetired(CellRef symbol) const {
  for (const auto patch : retiredPatches(arena(), binds_.dims.patchUnlearn,
                                         binds_.dims.ref, binds_.agentCell))
    if (referenceOf(arena(), patch, binds_.dims.patchSymbol) == symbol)
      return true;
  return false;
}

bool MetaRuntime::liveClause(CellRef clause) const {
  return arena().contains(clause) &&
         arena().linked(clause, core_.dims().clause, Negward).has_value() &&
         !clauseRetired(clause);
}

std::optional<CellRef> MetaRuntime::patchInstalling(CellRef clause) const {
  const auto rank =
      collect(zigzag::rankAfter(arena(), binds_.agentCell, binds_.dims.patch));
  for (const auto patch : rank | std::views::reverse)
    if (patchClause(arena(), patch, binds_.dims.patchClause) == clause)
      return patch;
  return std::nullopt;
}

void MetaRuntime::linkPatchTarget(CellRef patch, CellRef clause) const {
  if (const auto installer = patchInstalling(clause))
    linkReference(arena(), core_, binds_.dims.patchOver, patch, *installer);
  else
    linkReference(arena(), core_, binds_.dims.patchTarget, patch, clause);
}

std::optional<CellRef> MetaRuntime::patchTargetClause(CellRef patch) const {
  std::optional<CellRef> clause;
  if (const auto over = referenceOf(arena(), patch, binds_.dims.patchOver))
    clause = patchClause(arena(), *over, binds_.dims.patchClause);
  else
    clause = referenceOf(arena(), patch, binds_.dims.patchTarget);
  if (clause && liveClause(*clause)) return clause;
  return std::nullopt;
}

bool MetaRuntime::patchConcerns(CellRef patch, CellRef cell) const {
  if (patchClause(arena(), patch, binds_.dims.patchClause) == cell ||
      referenceOf(arena(), patch, binds_.dims.patchSymbol) == cell)
    return true;
  if (const auto over = referenceOf(arena(), patch, binds_.dims.patchOver))
    return patchClause(arena(), *over, binds_.dims.patchClause) == cell;
  return referenceOf(arena(), patch, binds_.dims.patchTarget) == cell;
}

void MetaRuntime::stampClauseOwner(CellRef clause) const {
  if (!zigzag::present(binds_.agentCell)) return;
  auto &arena = core_.arena();
  // A reference cell, never a direct cell edge — the same channel
  // Lowerer::mintClause and mintHolder write, so dispatchEvent's
  // clauseOwnerCell reads learned/grafted clauses identically to declared
  // `on` clauses, and promote relocates it by what it names. The dim
  // mints on demand like holderDim() does.
  const auto holder = core_.findOrMintDimension("d.holder");
  zigzag::expectWritten(arena.link(clause, holder, Posward,
                                   refCell(arena, core_, binds_.agentCell)));
}

std::expected<std::int64_t, std::string> MetaRuntime::nextSerial() const {
  auto &arena = core_.arena();
  const auto record =
      varsRecord(binds_.agentCell, kMetaSerialKey, /*mint=*/true);
  if (!record)
    return std::unexpected("meta serial: could not mint the d.vars counter");
  const auto value = arena.linked(*record, core_.dims().values, Posward);
  if (!value || !arena.contains(*value)) {
    // The cell holds the *next* serial: mint 1 and hand out 0, or the
    // first two callers would both read 0.
    zigzag::expectWritten(arena.link(*record, core_.dims().values, Posward,
                                     arena.makeScalarCell(std::int64_t{1})));
    return 0;
  }
  const auto current = arena.asInt64(*value);
  if (!current)
    return std::unexpected("meta serial: counter cell is not an int64");
  // Mint-and-repoint, never an in-place value write: promote restates cell
  // content only under ShadowCommit::Values — a stage no consumer opts into
  // (delta-completeness §4.2) — so a setValueBits here rewinds to the folded
  // value at the next genesis and every verb would re-mint patch:<n>
  // serials that already shipped.
  zigzag::expectWritten(arena.link(*record, core_.dims().values, Posward,
                                   arena.makeScalarCell(*current + 1)));
  return *current;
}

std::optional<CellRef> MetaRuntime::wrap(CellRef clause, DimRef attachDim,
                                         std::string_view memoKind) {
  auto &arena       = core_.arena();
  const auto attach = arena.linked(clause, attachDim, Posward);
  if (!attach || !arena.contains(*attach)) return std::nullopt;
  const auto root = graphRoot(*attach);
  if (!root) return std::nullopt;
  const auto key = labelOf(*attach);

  // Clause-side memo records: `clause +d.code → first`, `+d.step`
  // chain; each `{+d.values → wrapper, +d.name → kind label, +d.grab →
  // scalar key cell}`. Records of a different kind, or none, stay put.
  if (key) {
    std::optional<CellRef> previous;
    auto record = arena.linked(clause, binds_.dims.code, Posward);
    while (record && arena.contains(*record)) {
      const auto next     = arena.linked(*record, core_.dims().step, Posward);
      const auto kindCell = arena.linked(*record, core_.dims().name, Posward);
      const auto kind     = kindCell ? arena.textOf(*kindCell) : std::string{};
      const auto keyCell  = arena.linked(*record, core_.dims().grab, Posward);
      const auto recKey =
          keyCell ? std::optional{arena.textOf(*keyCell)} : std::nullopt;
      const bool hit = kind == memoKind && recKey && *recKey == *key;
      if (hit) {
        if (const auto wrapper =
                arena.linked(*record, core_.dims().values, Posward);
            wrapper && arena.contains(*wrapper))
          return *wrapper;
        // The wrapper died under a mark release — a stale record the
        // splice below removes before the fresh wrap.
      }
      if (kind == memoKind && !hit) {
        // Wrong-key or broken memo record: the attach's label moved or
        // the record is malformed. Unlink rather than leave a key that
        // can never hit.
        zigzag::expectWritten(
            arena.unlink(*record, core_.dims().step, Posward));
        const auto leadDim  = previous ? core_.dims().step : binds_.dims.code;
        const auto leadFrom = previous.value_or(clause);
        if (next)
          zigzag::expectWritten(arena.link(leadFrom, leadDim, Posward, *next));
        else
          zigzag::expectWritten(arena.unlink(leadFrom, leadDim, Posward));
      } else {
        previous = *record;
      }
      record = next;
    }
  }

  // Fresh wrap: a session-side head — `+d.entry` to the *attach*, not
  // the root. `-d.entry` is single-valued per cell: pointing the
  // wrapper at the attach's root would evict the attach's own entry
  // edge, so the wrapper delegates one head-hop upstream and
  // `graphRoot` walks the chain to the op. Never registered on the
  // agent's durable `d.code` rank. Its descriptor purity/closed flags
  // are unknown by construction, so a pure-required graft must refuse
  // it (§6.1).
  const auto wrapper = arena.makeCell();
  zigzag::expectWritten(
      arena.link(wrapper, binds_.dims.entry, Posward, *attach));
  if (key) {
    const auto record = arena.makeCell();
    zigzag::expectWritten(
        arena.link(record, core_.dims().values, Posward, wrapper));
    zigzag::expectWritten(arena.link(record, core_.dims().name, Posward,
                                     arena.makeCell(memoKind)));
    // The key rides as a *fresh scalar cell*, not the label cell
    // itself: two attach cells sharing a label compare equal by
    // content, which is the memo hit rule.
    zigzag::expectWritten(
        arena.link(record, core_.dims().grab, Posward, arena.makeCell(*key)));
    // `clause +d.code → first record`, records chained `+d.step`.
    if (const auto first = arena.linked(clause, binds_.dims.code, Posward)) {
      auto tail = *first;
      for (auto next = arena.linked(tail, core_.dims().step, Posward);
           next && arena.contains(*next);
           next = arena.linked(tail, core_.dims().step, Posward))
        tail = *next;
      zigzag::expectWritten(
          arena.link(tail, core_.dims().step, Posward, record));
    } else {
      zigzag::expectWritten(
          arena.link(clause, binds_.dims.code, Posward, record));
    }
  }
  return wrapper;
}

std::optional<CellRef> MetaRuntime::testOf(CellRef clause) {
  return wrap(clause, core_.dims().grab, "test");
}

std::optional<CellRef> MetaRuntime::bodyOf(CellRef clause) {
  return wrap(clause, core_.dims().spin, "body");
}

// ---------------------------------------------------------------------------
// Reads
// ---------------------------------------------------------------------------

MetaValidateReport MetaRuntime::validate(CellRef graphRootCell,
                                         MetaValidateOptions options) const {
  auto &arena      = core_.arena();
  const auto &dims = core_.dims();

  const auto bad = [&](std::string_view why) -> MetaValidateReport {
    if (arena.contains(graphRootCell) && !imageRef(graphRootCell)) {
      if (const auto rec =
              varsRecord(graphRootCell, "$validate_error", /*mint=*/true)) {
        zigzag::expectWritten(arena.link(*rec, core_.dims().values, Posward,
                                         arena.makeCell(why)));
      }
    }
    return {false, std::string{why}};
  };

  // A head operand resolves through the `+d.entry` chain — transitive
  // because a wrapper head delegates to its attach (see `graphRoot`);
  // an op operand stands.
  const auto resolved = graphRoot(graphRootCell);
  const CellRef root  = resolved.value_or(graphRootCell);

  const auto ceiling =
      arena.asInt64(binds_.validate.linkedCeiling)
          .value_or(static_cast<std::int64_t>(zigzag::vortex::lastOpcode));
  if (!isOpCell(root)) return {false, "validate: root is not an op cell"};

  // Decode the bound arity table: `(op, in, out)` triples on `+d.step`.
  std::map<std::int64_t, std::vector<std::pair<std::size_t, std::size_t>>>
      arity;
  {
    const auto fields = collect(
        zigzag::rankAfter(arena, binds_.validate.arityTable, dims.step));
    if (fields.size() % 3 != 0)
      return bad("validate: arity table is not a triple chain");
    for (std::size_t i = 0; i + 2 < fields.size(); i += 3) {
      const auto op  = arena.asInt64(fields[i]);
      const auto in  = arena.asInt64(fields[i + 1]);
      const auto out = arena.asInt64(fields[i + 2]);
      if (!op || !in || !out || *in < 0 || *out < 0)
        return bad("validate: arity table field is not an int64 triple");
      arity[*op].emplace_back(static_cast<std::size_t>(*in),
                              static_cast<std::size_t>(*out));
    }
  }
  struct VariadicShape {
    std::size_t stride;
    std::size_t maxInputs;
  };
  std::map<std::int64_t, VariadicShape> variadicShape;
  {
    const auto fields = collect(
        zigzag::rankAfter(arena, binds_.validate.variadicKinds, dims.step));
    if (fields.size() % 3 != 0)
      return {false, "validate: variadic table is not a triple chain"};
    for (std::size_t i = 0; i + 2 < fields.size(); i += 3) {
      const auto op        = arena.asInt64(fields[i]);
      const auto stride    = arena.asInt64(fields[i + 1]);
      const auto maxInputs = arena.asInt64(fields[i + 2]);
      if (!op || !stride || !maxInputs || *stride <= 0 || *maxInputs < 0)
        return {false, "validate: variadic table field is not a positive "
                       "int64 triple"};
      variadicShape[*op] = {static_cast<std::size_t>(*stride),
                            static_cast<std::size_t>(*maxInputs)};
    }
  }
  std::set<std::int64_t> impure;
  for (const auto cell :
       zigzag::rankAfter(arena, binds_.validate.impureKinds, dims.step))
    if (const auto kind = arena.asInt64(cell)) impure.insert(*kind);

  CellRef recipeHead = graphRootCell;
  if (recipeHead == root && zigzag::present(binds_.dims.entry)) {
    if (const auto back = arena.linked(root, binds_.dims.entry, Negward)) {
      recipeHead = *back;
    }
  }
  std::set<CellRef> internalCells;
  if (recipeHead != root && zigzag::present(binds_.dims.recipe)) {
    for (const auto member :
         stepChain(arena, recipeHead, binds_.dims.recipe, dims.step)) {
      if (const auto named = arena.handleTarget(member))
        internalCells.insert(*named);
    }
  }

  // Op-graph reachability, bounded. Wing slots are walked for target
  // referents (control ops carry op refs as int64 slots); slots are
  // data cells and never become visited ops themselves.
  std::set<CellRef> seen{root};
  std::deque<CellRef> frontier{root};
  std::size_t visited = 0;
  const auto bound    = arena.traversalBound();
  // The operands a row says must be computed, checked once every visited op's
  // outputs are known.
  std::set<CellRef> computed;
  /// The cells that a four-input Value fills, each with what it fills them
  /// from: computed when that is.
  std::vector<std::pair<CellRef, CellRef>> filled;
  std::vector<std::pair<CellRef, std::int64_t>> mustBeComputed;
  while (!frontier.empty()) {
    const auto op = frontier.front();
    frontier.pop_front();
    core_.arena().consumeWork();
    if (++visited > binds_.limits.maxRegisterOps)
      return bad("validate: op count exceeds max_register_ops");
    if (visited > bound)
      return bad("validate: op graph exceeds the arena bound");

    const auto ordinal = arena.asInt64(op);
    if (!ordinal || *ordinal < 0 || *ordinal > ceiling)
      return {false,
              std::format("validate: op int64 outside [0, {}]",
                          zigzag::vortex::opcodeInfo(zigzag::vortex::lastOpcode)
                              .identifier)};
    const auto shape = arity.find(*ordinal);
    const bool trusted =
        options.compiled && vagentCompiles(static_cast<OpcodeKind>(*ordinal));
    if (shape == arity.end() && !trusted)
      return {false,
              std::format(
                  "validate: op kind {} ({}) absent from the arity "
                  "table",
                  *ordinal,
                  zigzag::vortex::opcodeInfo(static_cast<OpcodeKind>(*ordinal))
                      .identifier)};
    const auto opKind     = static_cast<OpcodeKind>(*ordinal);
    const auto inCells    = core_.inputsOf(op);
    const auto outCells   = core_.outputsOf(op);
    const auto variadic   = variadicShape.find(*ordinal);
    const bool arityMatch =
        trusted ||
        std::ranges::any_of(
            shape->second, [&](const std::pair<std::size_t, std::size_t> &p) {
              const auto [minIn, wantOut] = p;
              const bool inputsFit =
                  variadic == variadicShape.end()
                      ? inCells.size() == minIn
                      : inCells.size() >= minIn &&
                            inCells.size() <= variadic->second.maxInputs &&
                            (inCells.size() - minIn) %
                                    variadic->second.stride ==
                                0;
              return inputsFit && outCells.size() == wantOut;
            });
    if (!arityMatch)
      return {false, std::format("validate: op kind {} wing arity differs "
                                 "from the table",
                                 *ordinal)};
    for (const auto output : outCells) computed.insert(output);
    if (opKind == OpcodeKind::Value && inCells.size() == 4)
      filled.emplace_back(inCells[0], inCells[3]);
    // A reference to a head, as a code literal's value is, is no number.
    if (opKind == OpcodeKind::Value && inCells.size() == 4)
      if (const auto head = arena.handleTarget(inCells[3]);
          head && arena.contains(*head) &&
          arena.linked(*head, binds_.dims.entry, Posward))
        computed.insert(inCells[3]);
    if (const auto at =
            zigzag::vortex::opcodeInfo(static_cast<OpcodeKind>(*ordinal))
                .computedOperand;
        at && *at < inCells.size())
      mustBeComputed.emplace_back(inCells[*at], *ordinal);
    // A New with a bound output is accepted, as metacircular's validator
    // does: the compilers emit that shape for cell creation, and the VM
    // itself refuses the one unsafe re-run (an append whose output is
    // already linked) with "Compiled creation output was already used".
    // A Value op that copies into a cell the fragment's own recipe covers
    // writes nothing outside the fragment: the self-hosted emitter publishes
    // its result that way, so a pure fragment may still carry one.
    const bool internalValueCopy =
        opKind == OpcodeKind::Value &&
        (inCells.size() == 1 ||
         (inCells.size() == 4 && internalCells.contains(inCells[0])));
    if (options.expectPure && impure.contains(*ordinal) && !internalValueCopy &&
        !vagentReadsLink(opKind, inCells.size()))
      return {false,
              std::format("validate: impure op in a pure-flagged fragment ({})",
                          zigzag::vortex::opcodeInfo(opKind).identifier)};

    const auto enqueue =
        [&](CellRef target) -> std::optional<MetaValidateReport> {
      if (!arena.contains(target) || !isOpCell(target))
        return bad("validate: control target does not resolve to an op");
      if (seen.insert(target).second) frontier.push_back(target);
      return std::nullopt;
    };

    // `+d.spin` continuation; a run-reachable chain must tail Return
    // (or transfer via Jump / unwind via Fail to a Choice arm that tails
    // Return).
    if (const auto next = arena.linked(op, dims.spin, Posward)) {
      if (const auto fail = enqueue(*next)) return *fail;
    } else if (options.runReachable && opKind != OpcodeKind::Return &&
               opKind != OpcodeKind::Jump && opKind != OpcodeKind::Fail) {
      return bad("validate: run-reachable op chain ends without "
                 "Return");
    }

    // The control target is the op's wing operand directly (`inputsOf`
    // resolves each slot to the operand cell it names), and the opcode table
    // says which operand that is.
    if (const auto target =
            zigzag::vortex::controlTargetOf(static_cast<OpcodeKind>(*ordinal));
        target && !target->viaReference) {
      if (target->operand >= inCells.size())
        return bad(std::format("validate: control op is missing its target "
                               "slot {}",
                               target->operand));
      if (const auto fail = enqueue(inCells[target->operand])) return *fail;
    }
    // ScanPos binds `pos()` or `pos(n)`, so its failure target is whichever
    // operand comes last, which a fixed controlTarget index cannot name.
    if (opKind == OpcodeKind::ScanPos) {
      if (inCells.empty())
        return bad("validate: ScanPos is missing its failure target");
      if (const auto fail = enqueue(inCells.back())) return *fail;
    }
  }
  for (bool grew = !mustBeComputed.empty(); grew;) {
    grew = false;
    for (const auto &[cell, from] : filled)
      if (computed.contains(from)) grew |= computed.insert(cell).second;
  }
  for (const auto &[operand, ordinal] : mustBeComputed)
    if (!computed.contains(operand) ||
        std::ranges::any_of(filled, [&](const auto &fill) {
          return fill.first == operand && !computed.contains(fill.second);
        }))
      return {false,
              std::format(
                  "validate: {} operand is a constant, which would "
                  "name a cell by number; only a number computed in "
                  "the fragment is accepted",
                  zigzag::vortex::opcodeInfo(static_cast<OpcodeKind>(ordinal))
                      .identifier)};
  return {true, {}};
}

std::optional<double> MetaRuntime::weightOf(CellRef cell) const {
  // A junction (synapse edge) reads its own `d.weight` scalar.
  if (const auto weight = arena().linked(cell, binds_.dims.weight, Posward)) {
    if (const auto value = arena().asDouble(*weight)) return *value;
    if (const auto bits = arena().asInt64(*weight))
      return static_cast<double>(*bits);
  }
  // A labelled cell's weight rides the agent's `d.vars` record keyed
  // by the label — the state-side channel §6.1 names.
  if (const auto label = labelOf(cell)) {
    const auto record = varsRecord(binds_.agentCell, *label, /*mint=*/false);
    if (record)
      if (const auto value =
              arena().linked(*record, core_.dims().values, Posward))
        if (const auto number = arena().asDouble(*value)) return *number;
  }
  return std::nullopt;
}

std::optional<CellValue> MetaRuntime::valueOf(CellRef cell) const {
  return core_.render(cell);
}

std::int64_t MetaRuntime::nextRand(CellRef seed) const {
  const auto s = static_cast<std::uint64_t>(arena().asInt64(seed).value_or(0));
  return std::bit_cast<std::int64_t>(s * kLcgA + kLcgC);
}

// ---------------------------------------------------------------------------
// run
// ---------------------------------------------------------------------------

std::optional<CellRef> MetaRuntime::descriptorField(CellRef descriptor,
                                                    DimRef fieldDim) const {
  return arena().linked(descriptor, fieldDim, Posward);
}

std::vector<CellRef> MetaRuntime::parameterCells(CellRef descriptor) const {
  // The full declared signature, a member head's trailing `$owner`
  // included: the executor binds every parameter itself.
  return fragmentParameters(arena(), binds_.dims.fragment.param, descriptor);
}

MetaRunOutcome MetaRuntime::runFragment(CellRef head,
                                        const std::vector<CellValue> &args,
                                        std::optional<CellRef> cursor,
                                        std::size_t maxCycles) {
  if (registration(head) == "pending") {
    return MetaRunOutcome{.refusal  = MetaRunOutcome::Refusal::VmFault,
                          .produced = false,
                          .result   = std::nullopt,
                          .detail   = "pending_registration"};
  }
  auto &arena      = core_.arena();
  const auto &dims = core_.dims();

  // The headless-run arm: `run` takes a head-valued fragment. An
  // op-valued symbol (a `def`'s `+d.values` entry op) is *not* a head —
  // that is the §6.1 refusal, not a silent treat-as-head. The
  // `+d.entry` edge is the head discriminator; the cursor entry is the
  // chain's resolved op, since a memoized wrapper's edge lands on its
  // attach head, not the op.
  if (const auto direct = arena.linked(head, binds_.dims.entry, Posward);
      !direct || !arena.contains(*direct) || isOpCell(head))
    return {MetaRunOutcome::Refusal::NotAHead, false, std::nullopt,
            "run operand carries no +d.entry — not a fragment head"};
  const auto entry = graphRoot(head);
  if (!entry)
    return {MetaRunOutcome::Refusal::NotAHead, false, std::nullopt,
            "run operand's +d.entry chain reaches no opcode"};
  auto descriptor = arena.linked(head, dims.values, Posward);
  if (!descriptor || !arena.contains(*descriptor)) {
    if (const auto direct = arena.linked(head, binds_.dims.entry, Posward)) {
      if (!isOpCell(*direct)) {
        descriptor = arena.linked(*direct, dims.values, Posward);
      }
    }
  }
  if (!descriptor || !arena.contains(*descriptor))
    return {MetaRunOutcome::Refusal::NoDescriptor, false, std::nullopt,
            "fragment head carries no +d.values descriptor"};

  const auto resultRecord = descriptorField(*descriptor, dims.fragmentResult);
  const auto producedRecord =
      descriptorField(*descriptor, dims.fragmentProduced);
  const auto resultCell =
      resultRecord ? arena.linked(*resultRecord, dims.values, Posward)
                   : std::nullopt;
  const auto producedCell =
      producedRecord ? arena.linked(*producedRecord, dims.values, Posward)
                     : std::nullopt;
  if (!resultCell || !producedCell)
    return {MetaRunOutcome::Refusal::NoDescriptor, false, std::nullopt,
            "descriptor lacks result/produced cells"};

  const auto params = parameterCells(*descriptor);
  if (const auto arityRecord =
          descriptorField(*descriptor, binds_.dims.fragment.arity))
    if (const auto arityCell = arena.linked(*arityRecord, dims.values, Posward))
      if (const auto declared = arena.asInt64(*arityCell);
          declared && *declared != static_cast<std::int64_t>(params.size()))
        return {MetaRunOutcome::Refusal::NoDescriptor, false, std::nullopt,
                "descriptor arity disagrees with its parameter "
                "chain"};
  if (params.size() != args.size())
    return {MetaRunOutcome::Refusal::ArityMismatch, false, std::nullopt,
            std::format("run args ({}) differ from fragment arity ({})",
                        args.size(), params.size())};

  // Spill before the frame: `result`/`produced` are the head's
  // descriptor state, and a rerun must not leak a previous outcome.
  const auto spillResult   = core_.render(*resultCell);
  const auto spillProduced = core_.render(*producedCell);

  const bool spawned = !cursor.has_value();
  const auto cur     = cursor.value_or(vm_.spawnCursor(*entry));
  // The pre-run rank heads: a faulted run never reaches the Return that
  // would pop the frame, and the bound args outlive their use — both are
  // restored below so a caller-supplied cursor survives `run` unchanged.
  const auto priorStack = arena.linked(cur, dims.stack, Posward);
  const auto priorVars  = arena.linked(cur, dims.vars, Posward);
  // The `vortex_vm.cpp:854-893` frame shape: a reference cell naming the
  // successor op, pushed on the cursor's `+d.stack`. For a kernel-side
  // run the successor is a fresh Halt — `Return` pops the frame and
  // lands there, ending `run` cleanly.
  // `Halt` ≤ `FieldSet` decodes by content, so an unregistered scalar cell
  // lands `Return` identically — `mintOpcode` would write the untrailed
  // `opcodeMap_` under whatever marks this capcall runs in, and the entry
  // would outlive a released cell (P17).
  const auto landing =
      arena.makeScalarCell(static_cast<std::int64_t>(OpcodeKind::Halt));
  // The frame is a reference cell, which is what Return reads.
  const auto frame = core_.makeReference(landing).value();
  if (const auto top = arena.linked(cur, dims.stack, Posward))
    zigzag::expectWritten(arena.link(frame, dims.stack, Posward, *top));
  zigzag::expectWritten(arena.link(cur, dims.stack, Posward, frame));

  // Arguments bind name-keyed on the cursor's `d.vars` rank — where #BIND
  // writes and #RESOLVE reads (vortex_vm.cpp:896-943), not on the frame
  // cell. Each variable prepends between the cursor and the rank's head,
  // so the last argument sits innermost like a #BIND sequence's.
  for (std::size_t i = 0; i < args.size(); ++i) {
    const auto paramName = labelOf(params[i]).value_or(std::format("arg{}", i));
    const auto variable  = arena.makeCell(paramName);
    const auto value     = zigzag::vortex::makeValueCell(arena, args[i]);
    zigzag::expectWritten(arena.link(variable, dims.values, Posward, value));
    if (const auto head = arena.linked(cur, dims.vars, Posward))
      zigzag::expectWritten(arena.link(variable, dims.vars, Posward, *head));
    zigzag::expectWritten(arena.link(cur, dims.vars, Posward, variable));
  }

  // `run` is an observation — a caller-supplied cursor must survive it
  // unchanged. The bound args always sit on `+d.vars` afterward, and a
  // faulted run never reaches the Return that pops the frame, so both ranks
  // are repointed at their pre-run heads rather than relying on the unwind.
  const auto restoreRank = [&](DimRef dim, const std::optional<CellRef> &top) {
    if (top)
      zigzag::expectWritten(arena.link(cur, dim, Posward, *top));
    else
      zigzag::expectWritten(arena.unlink(cur, dim, Posward));
  };
  const auto restore = [&] {
    restoreRank(dims.stack, priorStack);
    restoreRank(dims.vars, priorVars);
  };

  // A body that calls into another module walks the streams of its answers,
  // and a turn runs over choice points of its own, under which no cursor can
  // claim them: this one is given them for the run, unless it runs inside
  // one that has them.
  const auto holder = vm_.streamOwner();
  const auto held   = holder ? vm_.getCursorOpcode(*holder) : std::nullopt;
  const bool ownsStreams =
      !held || vm_.getOpcodeKind(*held) == OpcodeKind::Halt;
  if (ownsStreams) vm_.setStreamOwner(cur);
  const auto releaseStreams = [&] {
    if (!ownsStreams) return;
    // A faulted run stands on the op that failed, where it still owns them.
    vm_.setCursorOpcode(cur, std::nullopt);
    vm_.setStreamOwner(std::nullopt);
  };

  vm_.setCursorOpcode(cur, *entry);
  const auto choices = vm_.choiceDepth();
  zigzag::vortex::ExecutionResult outcome;
  // Choicepoints a fragment leaves open (a goal-directed `|` or scan that
  // succeeded keeps its alternative) belong to this run, not the shared
  // VM: cut back to the entry depth so their arena marks release.
  const auto choiceBarrier = vm_.choiceDepth();
  try {
    outcome = vm_.run(cur, maxCycles);
  } catch (...) {
    // A thrown fault (budget exhaustion, an arena invariant) must not
    // strand the pushed frame and bound args on a caller's cursor.
    vm_.cut(choiceBarrier);
    restore();
    releaseStreams();
    if (spawned) vm_.disposeCursor(cur);
    throw;
  }
  vm_.cut(choiceBarrier);
  restore();
  releaseStreams();
  // An internally spawned cursor is anonymous — nothing can name it
  // after return, so leaving it on home+d.cursors would grow a dead
  // twin per kernel-side run (guards, conditions, arm speculation).
  if (spawned) vm_.disposeCursor(cur);

  // The produced flag is a truthiness flag: a comparison op's own bool
  // output, or an Int 1/0 the self-hosted emitter mints (vagent has no
  // Bool literal).
  const auto produced =
      arena.asBool(*producedCell)
          .value_or(arena.asInt64(*producedCell).value_or(0) != 0);
  MetaRunOutcome report;
  report.produced = produced;
  if (!outcome.success) {
    // Its choices are nobody's: their marks would lie over the caller's.
    if (vm_.choiceDepth() > choices) vm_.cut(choices);
    report.refusal = MetaRunOutcome::Refusal::VmFault;
    report.detail  = outcome.errorMessage;
  } else if (produced) {
    report.result = core_.render(*resultCell);
  }

  // Restore the spill so the descriptor is unchanged across `run`.
  if (spillResult) core_.writeValue(*resultCell, 0, std::nullopt, *spillResult);
  if (spillProduced)
    core_.writeValue(*producedCell, 0, std::nullopt, *spillProduced);
  return report;
}

// ---------------------------------------------------------------------------
// The belief store — §3.1 predicate banks, §3.8 host-routine verbs
// ---------------------------------------------------------------------------

std::optional<CellRef> MetaRuntime::beliefBank(std::string_view predicate,
                                               bool mint) {
  if (!zigzag::present(binds_.agentCell)) return std::nullopt;
  auto &arena    = core_.arena();
  const auto dim = core_.findOrMintDimension("d.belief");
  for (const auto bank : zigzag::rankAfter(arena, binds_.agentCell, dim))
    if (arena.textOf(bank) == predicate) return bank;
  if (!mint) return std::nullopt;
  const auto bank = arena.makeCell(std::string(predicate));
  // rankTail-append: a bare link would repoint the agent's +d.belief edge
  // and orphan every bank already on the rank.
  zigzag::expectWritten(arena.link(
      zigzag::rankTail(arena, binds_.agentCell, dim), dim, Posward, bank));
  return bank;
}

std::vector<CellRef> MetaRuntime::beliefsOf(std::string_view predicate) const {
  const auto bank = const_cast<MetaRuntime *>(this)->beliefBank(predicate);
  if (!bank.has_value()) return {};
  return std::ranges::to<std::vector>(
      zigzag::rankAfter(core_.arena(), *bank, core_.dims().clause));
}

bool MetaRuntime::believes(std::string_view predicate, CellRef term) const {
  auto &arena     = core_.arena();
  const auto grab = core_.dims().grab;
  for (const auto clause : beliefsOf(predicate)) {
    const auto head = arena.linked(clause, grab, Posward);
    if (head.has_value() && termMatches(*head, term)) return true;
  }
  return false;
}

bool MetaRuntime::termMatches(CellRef a, CellRef b) const {
  auto &arena = core_.arena();
  auto vlog   = core_.vlog();
  // Bindings are taken under a choice point and always released, so the
  // terms compared are exactly as they were: a pattern is shared by every
  // fact it is tried against.
  const auto choice  = arena.mark();
  const bool unified = vlog.unify(a, b).has_value();
  zigzag::expectMarkOrder(arena.release(choice));
  return unified;
}

CellValue MetaRuntime::factValue(CellRef cell) const {
  auto &arena = core_.arena();
  if (const auto target = arena.handleTarget(cell))
    return CellValue{CellReference{*target}};
  // Typed bits only: a cell minted as text stays text. Every fact cell is
  // minted through marshalTermExpr or makeScalarCell, so the old read-time
  // coercion of "4" to 4 had nothing left to repair.
  if (const auto n = arena.asInt64(cell)) return CellValue{*n};
  if (const auto d = arena.asDouble(cell)) return CellValue{*d};
  if (const auto b = arena.asBool(cell)) return CellValue{*b};
  // A compound is captured as the term itself: its functor text would lose
  // the arguments the pattern matched against.
  if (isCompound(core_, cell)) return CellValue{CellReference{cell}};
  return CellValue{std::string{arena.textOf(cell)}};
}

std::optional<MetaRuntime::Captures> MetaRuntime::match(CellRef pattern,
                                                        CellRef fact) const {
  auto &arena = core_.arena();
  auto vlog   = core_.vlog();
  // Taken before the mark, and before any binding: variablesOf reports only
  // what is still unbound, in first-appearance order, which is the order the
  // lowerer gave a handler's params.
  const auto variables = vlog.variablesOf(pattern);
  const auto choice    = arena.mark();
  const bool unified   = vlog.unify(pattern, fact).has_value();
  Captures captured;
  if (unified)
    for (const auto var : variables) {
      const auto name = vlog.nameOfVar(var);
      if (!name) continue;
      // Read off the dereferenced variable. A variable the match left unbound
      // captures nothing: it is no value, and Absent is never produced here.
      const auto value = vlog.deref(var);
      if (vlog.isUnbound(value)) continue;
      captured.emplace_back(*name, factValue(value));
    }
  zigzag::expectMarkOrder(arena.release(choice));
  if (!unified) return std::nullopt;
  return captured;
}

bool MetaRuntime::sameValue(const CellValue &a, const CellValue &b) const {
  // Two captures of a compound are two cells even when they are the same
  // term, so identity would reject a fact the seeded argument equals.
  const auto *ra = std::get_if<CellReference>(&a);
  const auto *rb = std::get_if<CellReference>(&b);
  if (ra != nullptr && rb != nullptr)
    return ra->cell == rb->cell || termMatches(ra->cell, rb->cell);
  return a == b;
}

bool MetaRuntime::matchInto(CellRef pattern, CellRef fact,
                            CaptureEnv &env) const {
  const auto captured = match(pattern, fact);
  if (!captured) return false;
  // A name already in env is a constraint, not a rebind: the adopted arg
  // or an earlier conjunct's capture decides what the fact must be.
  for (const auto &[name, value] : *captured) {
    const auto bound = env.find(name);
    if (bound == env.end())
      env.emplace(name, value);
    else if (!sameValue(bound->second, value))
      return false;
  }
  return true;
}

std::expected<CellRef, std::string>
MetaRuntime::believe(std::string_view predicate, CellRef term, CellRef peer,
                     std::int64_t turn, std::optional<CellRef> evidence) {
  return appendFact(predicate, term, peer, turn, evidence, true);
}

std::expected<CellRef, std::string>
MetaRuntime::appendFact(std::string_view predicate, CellRef term, CellRef peer,
                        std::int64_t turn, std::optional<CellRef> evidence,
                        const bool raises) {
  auto &arena     = core_.arena();
  const auto bank = beliefBank(predicate, /*mint=*/true);
  if (!bank.has_value())
    return std::unexpected(
        std::format("believe: no agent cell bound for '{}'", predicate));

  const auto clause = arena.makeCell();
  // Same orphaning hazard on the bank's +d.clause rank — append so the
  // earlier facts survive to unify against.
  zigzag::expectWritten(
      arena.link(zigzag::rankTail(arena, *bank, core_.dims().clause),
                 core_.dims().clause, Posward, clause));
  zigzag::expectWritten(arena.link(clause, core_.dims().grab, Posward, term));

  // +d.source → the {peer, turn} provenance record — the same keyed
  // varsRecord shape the weight ledger uses. peer rides as scalar
  // content, not a live edge: N clauses sourced from one peer would
  // each try to occupy the peer cell's -d.values slot and displace
  // the previous provenance — the +d.owner/+d.holder convention.
  {
    const auto source = arena.makeCell();
    zigzag::expectWritten(arena.link(
        clause, core_.findOrMintDimension("d.source"), Posward, source));
    if (const auto slot = varsRecord(source, "peer", true))
      zigzag::expectWritten(arena.link(*slot, core_.dims().values, Posward,
                                       refCell(arena, core_, peer)));
    if (const auto slot = varsRecord(source, "turn", true))
      zigzag::expectWritten(arena.link(*slot, core_.dims().values, Posward,
                                       arena.makeScalarCell(turn)));
  }
  // +d.evidence → the journaled percept the belief grounds in — the
  // edge owns the cell through promote's frontier (§3.6).
  if (evidence.has_value())
    zigzag::expectWritten(arena.link(
        clause, core_.findOrMintDimension("d.evidence"), Posward, *evidence));
  // An assert is the `on +p` trigger point — matched handlers queue
  // on the agent's pending rank and run under the settle's drain,
  // never inside the step that wrote the fact.
  if (raises) stageBeliefTriggers(predicate, "+", clause);
  return clause;
}

void MetaRuntime::retireClause(std::string_view predicate, CellRef bank,
                               CellRef clause, std::optional<std::int64_t> turn,
                               const bool raises) {
  auto &arena        = core_.arena();
  const auto history = core_.findOrMintDimension("d.belief-history");
  // `on -p` fires against the fact as it still stood; the clause's cells
  // persist, so the pending's grab stays readable after the move.
  if (raises) stageBeliefTriggers(predicate, "-", clause);
  unlinkRank(clause, core_.dims().clause);
  // Prepend, never rankTail: the history only grows, so a walk to its end
  // would make the Nth retraction cost N. The head moves first because a
  // cell's backlink slot holds one edge.
  if (const auto newest = arena.linked(bank, history, Posward)) {
    zigzag::expectWritten(arena.unlink(bank, history, Posward));
    zigzag::expectWritten(arena.link(clause, history, Posward, *newest));
  }
  zigzag::expectWritten(arena.link(bank, history, Posward, clause));
  if (turn.has_value())
    zigzag::expectWritten(arena.link(clause,
                                     core_.findOrMintDimension("d.retracted"),
                                     Posward, arena.makeScalarCell(*turn)));
}

std::vector<CellRef>
MetaRuntime::retireMatching(std::string_view predicate,
                            std::optional<CellRef> term,
                            std::optional<std::int64_t> turn) {
  auto &arena     = core_.arena();
  const auto grab = core_.dims().grab;
  const auto bank = beliefBank(predicate);
  if (!bank.has_value()) return {};
  // The snapshot precedes the moves: retiring repairs the live rank's
  // pairings as it goes, which a live walk would read mid-mutation.
  std::vector<CellRef> retired;
  for (const auto clause : beliefsOf(predicate)) {
    const auto head = arena.linked(clause, grab, Posward);
    if (term.has_value() && !(head.has_value() && termMatches(*head, *term)))
      continue;
    retireClause(predicate, *bank, clause, turn);
    retired.push_back(clause);
  }
  return retired;
}

std::size_t MetaRuntime::forget(std::string_view predicate, CellRef term,
                                std::optional<std::int64_t> turn) {
  return retireMatching(predicate, term, turn).size();
}

std::expected<CellRef, std::string>
MetaRuntime::revise(std::string_view predicate, CellRef oldTerm,
                    CellRef newTerm, CellRef peer, std::int64_t turn,
                    std::optional<CellRef> evidence) {
  const auto retired = retireMatching(predicate, oldTerm, turn);
  auto clause        = believe(predicate, newTerm, peer, turn, evidence);
  if (clause && !retired.empty())
    zigzag::expectWritten(
        arena().link(*clause, core_.findOrMintDimension("d.supersedes"),
                     Posward, retired.front()));
  return clause;
}

std::expected<CellRef, std::string>
MetaRuntime::reviseBank(std::string_view predicate, CellRef newTerm,
                        CellRef peer, std::int64_t turn) {
  const auto retired = retireMatching(predicate, std::nullopt, turn);
  auto clause        = believe(predicate, newTerm, peer, turn);
  if (clause && !retired.empty())
    zigzag::expectWritten(
        arena().link(*clause, core_.findOrMintDimension("d.supersedes"),
                     Posward, retired.back()));
  return clause;
}

std::optional<CellRef> MetaRuntime::sourceOf(CellRef clause) const {
  const auto source = core_.arena().linked(
      clause, core_.findOrMintDimension("d.source"), Posward);
  const auto peer =
      source ? varsRecord(*source, "peer", /*mint=*/false) : std::nullopt;
  const auto value =
      peer ? core_.arena().linked(*peer, core_.dims().values, Posward)
           : std::nullopt;
  return value ? referentOf(core_.arena(), *value) : std::nullopt;
}

bool MetaRuntime::heldElsewhere(std::string_view predicate,
                                CellRef clause) const {
  auto &arena     = core_.arena();
  const auto fact = arena.linked(clause, core_.dims().grab, Posward);
  return fact &&
         std::ranges::any_of(beliefsOf(predicate), [&](const CellRef other) {
           const auto head = arena.linked(other, core_.dims().grab, Posward);
           return other != clause && head && termMatches(*head, *fact);
         });
}

std::expected<CellRef, std::string>
MetaRuntime::assertFact(std::string_view predicate, CellRef term, CellRef peer,
                        std::int64_t turn, const std::size_t keys,
                        const bool revises) {
  auto &arena     = core_.arena();
  const auto grab = core_.dims().grab;
  const auto bank = beliefBank(predicate);
  // Whether @p fact is one that the new one takes the place of.
  const auto made     = termArgs(core_, term);
  const auto replaced = [&](const CellRef fact) {
    if (keys == 0) return revises;
    const auto held = termArgs(core_, fact);
    if (held.size() < keys || made.size() < keys) return false;
    for (std::size_t i = 0; i < keys; ++i)
      if (!termMatches(held[i].value, made[i].value)) return false;
    return true;
  };
  std::optional<CellRef> same;
  std::optional<CellRef> retired;
  bool known = false;
  for (const auto clause : beliefsOf(predicate)) {
    const auto fact = arena.linked(clause, grab, Posward);
    if (!fact) continue;
    const bool own = sourceOf(clause) == std::optional{peer};
    if (termMatches(*fact, term)) {
      known = true;
      if (own) same = clause;
    } else if (own && replaced(*fact)) {
      retireClause(predicate, *bank, clause, turn,
                   !heldElsewhere(predicate, clause));
      retired = clause;
    }
  }
  if (same) return *same;
  auto clause = appendFact(predicate, term, peer, turn, std::nullopt, !known);
  if (clause && retired)
    zigzag::expectWritten(arena.link(
        *clause, core_.findOrMintDimension("d.supersedes"), Posward, *retired));
  return clause;
}

std::size_t MetaRuntime::retractFact(std::string_view predicate, CellRef term,
                                     CellRef peer, std::int64_t turn) {
  std::size_t retired = 0;
  for (const auto clause : beliefsOf(predicate)) {
    const auto fact = core_.arena().linked(clause, core_.dims().grab, Posward);
    if (!fact || sourceOf(clause) != std::optional{peer} ||
        !termMatches(*fact, term))
      continue;
    retireClause(predicate, *beliefBank(predicate), clause, turn,
                 !heldElsewhere(predicate, clause));
    ++retired;
  }
  return retired;
}

std::vector<CellRef>
MetaRuntime::beliefHistoryOf(std::string_view predicate) const {
  const auto bank = const_cast<MetaRuntime *>(this)->beliefBank(predicate);
  if (!bank.has_value()) return {};
  return std::ranges::to<std::vector>(zigzag::rankAfter(
      core_.arena(), *bank, core_.findOrMintDimension("d.belief-history")));
}

std::optional<CellRef> MetaRuntime::supersededBy(CellRef clause) const {
  return core_.arena().linked(clause, core_.findOrMintDimension("d.supersedes"),
                              Posward);
}

std::optional<std::int64_t> MetaRuntime::retractedAt(CellRef clause) const {
  const auto at = core_.arena().linked(
      clause, core_.findOrMintDimension("d.retracted"), Posward);
  return at ? core_.arena().asInt64(*at) : std::nullopt;
}

void MetaRuntime::stageBeliefTriggers(std::string_view predicate,
                                      std::string_view sign,
                                      CellRef factClause) {
  auto &arena = core_.arena();
  if (!zigzag::present(binds_.agentCell)) return;
  const auto factHead = arena.linked(factClause, core_.dims().grab, Posward);
  if (!factHead) return;
  const auto key = std::string{sign} + std::string{predicate};

  // §5.7's merge shape, belief-triggers arm: the agent's own table
  // then each mounted behavior descriptor's in mount order — the
  // owner rides the pending record so a behavior clause binds its
  // instance, not the agent.
  std::vector<std::pair<CellRef, std::optional<CellRef>>> tables;
  const auto collect = [&](CellRef host, std::optional<CellRef> owner) {
    const auto rec = varsRecord(host, "beliefHandlers", /*mint=*/false);
    if (!rec) return;
    const auto term = arena.linked(*rec, core_.dims().values, Posward);
    if (!term) return;
    for (const CellRef child :
         zigzag::rankAfter(arena, *term, core_.dims().step))
      if (arena.textOf(child) == key) tables.emplace_back(child, owner);
  };
  collect(binds_.agentCell, std::nullopt);
  for (const CellRef inst : zigzag::rankAfter(
           arena, binds_.agentCell, core_.findOrMintDimension("d.behavior"))) {
    const auto rec = varsRecord(inst, "behavior", /*mint=*/false);
    if (!rec) continue;
    const auto v   = arena.linked(*rec, core_.dims().values, Posward);
    const auto ref = v ? referentOf(arena, *v) : std::nullopt;
    if (!ref) continue;
    collect(*ref, inst);
  }
  if (tables.empty()) return;

  // A binding's marshal keeps factValue's read-back shape — typed
  // bits for scalars and booleans, plain text for strings.
  const auto bindingCell = [&](const CellValue &value) -> CellRef {
    if (const auto n = std::get_if<std::int64_t>(&value))
      return arena.makeScalarCell(*n);
    if (const auto d = std::get_if<double>(&value)) {
      const auto cell = arena.makeCell(std::to_string(*d));
      zigzag::expectWritten(arena.setValueBits(
          cell, xanadu::ValueKind::Double, xanadu::canonicalDoubleBits(*d)));
      return cell;
    }
    if (const auto b = std::get_if<bool>(&value)) {
      const auto cell = arena.makeCell(*b ? "true" : "false");
      zigzag::expectWritten(arena.setValueBits(cell, xanadu::ValueKind::Bool,
                                               *b ? std::uint64_t{1} : 0));
      return cell;
    }
    if (const auto *ref = std::get_if<CellReference>(&value))
      return zigzag::vortex::makeReferenceCell(arena, *ref);
    if (!std::holds_alternative<std::string>(value))
      throw std::invalid_argument(
          "a binding value is text, a number, a boolean or a term, never an "
          "absent value");
    return arena.makeCell(std::get<std::string>(value));
  };
  const auto priorityOf = [&](CellRef clause) -> std::int64_t {
    if (const auto rec = varsRecord(clause, "priority", /*mint=*/false))
      if (const auto v = arena.linked(*rec, core_.dims().values, Posward))
        if (const auto n = arena.asInt64(*v)) return *n;
    return 0;
  };
  struct Match {
    CellRef clause;
    std::optional<CellRef> owner;
    std::vector<CellValue> bindings;
  };
  std::vector<Match> matched;
  for (const auto &[table, owner] : tables)
    for (const CellRef clause : clausesOf(table)) {
      std::optional<CellRef> pattern;
      if (const auto rec = varsRecord(clause, "pattern", /*mint=*/false))
        if (const auto v = arena.linked(*rec, core_.dims().values, Posward))
          if (const auto ref = referentOf(arena, *v)) pattern = *ref;
      if (!pattern) continue;
      const auto captured = match(*pattern, *factHead);
      if (!captured) continue;
      Match m{.clause = clause, .owner = owner};
      for (const auto &[name, value] : *captured) m.bindings.push_back(value);
      matched.push_back(std::move(m));
    }
  // §3.5's merged order on the staged records too — priority first,
  // the rank walk's source order breaking ties.
  std::stable_sort(matched.begin(), matched.end(),
                   [&](const Match &a, const Match &b) {
                     return priorityOf(a.clause) > priorityOf(b.clause);
                   });
  const auto pending = core_.findOrMintDimension("d.pending");
  for (const auto &m : matched) {
    // The bindings are the pending record's arguments, a term named for the
    // trigger like every other term the executor reads positionally.
    std::vector<CellRef> bindingCells;
    for (const auto &value : m.bindings)
      bindingCells.push_back(bindingCell(value));
    const auto pend = core_.vlog().makeTerm(key, bindingCells);
    const auto ref  = [&](std::string_view name, CellRef cell) {
      if (const auto rec = varsRecord(pend, name, /*mint=*/true))
        zigzag::expectWritten(arena.link(*rec, core_.dims().values, Posward,
                                          refCell(arena, core_, cell)));
    };
    ref("beliefClause", m.clause);
    ref("grab", factClause);
    if (m.owner) ref("owner", *m.owner);
    zigzag::expectWritten(
        arena.link(zigzag::rankTail(arena, binds_.agentCell, pending), pending,
                   Posward, pend));
  }
}

// ---------------------------------------------------------------------------
// Selection — §6.3-amended virtual weight-order (actor-executor §3.4)
// ---------------------------------------------------------------------------

std::optional<CellRef> MetaRuntime::agentTypeCell() const {
  if (!zigzag::present(binds_.agentCell)) return std::nullopt;
  // Resolve-only: the dims are filed by lowering and the executor's
  // pre-mark block — a mint here could land under a live turn mark,
  // the P17 desync findOrMintDimension warns about.
  const auto dirs   = core_.findDimension("d.dirs");
  const auto agents = core_.findDimension("d.agents");
  if (!dirs || !agents) return std::nullopt;
  return agentTypeCellOf(arena(), core_, *dirs, *agents, binds_.agentCell);
}

std::expected<std::optional<std::pair<CellRef, std::optional<CellRef>>>,
              std::string>
MetaRuntime::selectClause(CellRef host,
                          const std::unordered_set<CellRef> &tried,
                          std::size_t whereFuel,
                          const std::vector<CellValue> &args) {
  auto &arena = core_.arena();
  if (!arena.contains(host))
    return std::unexpected("selectClause: host is not an arena cell");

  // Weight snapshot once per selection — the O(V + C) walk over the
  // keyed ledger — then a stable order by (weight desc, rank asc).
  // Rank position falls out of clausesOf's walk order: index is the
  // tie-break, which is exactly the stable_sort.
  struct Candidate {
    CellRef clause;
    std::optional<CellRef> owner;
    double weight;
  };
  // +d.holder names a clause's owning agent — the mark mintClause
  // stamps per clause, read through the same scalar-int64 channel
  // mintHolder writes (records.hpp's clauseOwnerCell, the read
  // dispatchEvent shares). The host symbol's first-writer-wins mark is
  // the fallback for clauses minted before the per-clause stamp
  // existed; a clause with neither mark keeps the legacy broadcast and
  // selects for any bound agent.
  const auto holderDim    = core_.findDimension("d.holder");
  const auto receiverType = agentTypeCell();
  std::vector<Candidate> candidates;
  for (const CellRef clause : clausesOf(host)) {
    // Isolate each declarer: a clause owned by a different agent type
    // never selects for this agent — same-module multi-agent goals
    // depend on it, while a spawned member still selects its own
    // type's clauses.
    if (holderDim)
      if (const auto owner = clauseOwnerCell(arena, *holderDim, clause, host);
          owner && *owner != binds_.agentCell &&
          (!receiverType || *owner != *receiverType))
        continue;
    candidates.push_back(
        Candidate{clause, std::nullopt, weightOf(clause).value_or(0.0)});
  }
  // §5.7's plan list is the agent's plans, then each mounted
  // behavior's in +d.behavior order — the descriptor's "plans" table
  // keys per-goal clause ranks, so a mounted behavior contributes
  // without its clauses ever filing on the shared goal symbol.
  // The instance rides the candidate: two mounts of one behavior
  // share the clause cell, so a clause-keyed owner map would bind
  // the first mount's fields to every copy's `where` guard.
  if (zigzag::present(binds_.agentCell)) {
    const auto bDim = core_.findOrMintDimension("d.behavior");
    for (const CellRef inst :
         zigzag::rankAfter(arena, binds_.agentCell, bDim)) {
      const auto rec = varsRecord(inst, "behavior", /*mint=*/false);
      if (!rec) continue;
      const auto ref  = arena.linked(*rec, core_.dims().values, Posward);
      const auto desc = ref ? referentOf(arena, *ref) : std::nullopt;
      if (!desc) continue;
      const auto table = varsRecord(*desc, "plans",
                                    /*mint=*/false);
      if (!table) continue;
      const auto term = arena.linked(*table, core_.dims().values, Posward);
      if (!term) continue;
      for (const CellRef child :
           zigzag::rankAfter(arena, *term, core_.dims().step))
        if (arena.textOf(child) == arena.textOf(host))
          for (const CellRef clause : clausesOf(child))
            candidates.push_back(
                Candidate{clause, inst, weightOf(clause).value_or(0.0)});
    }
  }
  std::stable_sort(candidates.begin(), candidates.end(),
                   [](const Candidate &a, const Candidate &b) {
                     return a.weight > b.weight;
                   });

  for (const auto &candidate : candidates) {
    const auto clause = candidate.clause;
    if (tried.contains(clause)) continue;
    const auto guard = arena.linked(clause, core_.dims().grab, Posward);
    if (!guard.has_value()) continue;
    // A refused guard is a failed `where`, never a selection fault —
    // the next clause still gets its turn. Success is production:
    // §8.2's Icon semantics give comparisons no falsy value — `b` in
    // `a == b` is produced even when it is `0` or `false`, so the
    // produced value itself never discriminates.
    auto callArgs = args;
    if (candidate.owner)
      callArgs.push_back(CellValue{CellReference{*candidate.owner}});
    const auto outcome = runFragment(*guard, callArgs, std::nullopt, whereFuel);
    if (outcome.refusal != MetaRunOutcome::Refusal::None) continue;
    if (outcome.produced)
      return std::optional<std::pair<CellRef, std::optional<CellRef>>>{
          std::pair{clause, candidate.owner}};
  }
  return std::optional<std::pair<CellRef, std::optional<CellRef>>>{
      std::nullopt};
}

// ---------------------------------------------------------------------------
// Intentions — §3.5's records, not cursors
// ---------------------------------------------------------------------------

std::optional<std::int64_t>
MetaRuntime::intentionField(CellRef intention, std::string_view field) const {
  const auto record = varsRecord(intention, field, /*mint=*/false);
  if (!record) return std::nullopt;
  const auto value = arena().linked(*record, core_.dims().values, Posward);
  if (!value) return std::nullopt;
  // The reference fields (owner, goal, plan) are reference cells; the rest
  // are numbers. One reader answers both so callers keep the int64 contract.
  if (const auto target = arena().handleTarget(*value))
    return static_cast<std::int64_t>(*target);
  return arena().asInt64(*value);
}

std::optional<CellRef> MetaRuntime::intentionRef(CellRef intention,
                                                 std::string_view field) const {
  const auto record = varsRecord(intention, field, /*mint=*/false);
  if (!record) return std::nullopt;
  const auto value = arena().linked(*record, core_.dims().values, Posward);
  if (!value) return std::nullopt;
  return arena().handleTarget(*value);
}

void MetaRuntime::setIntentionField(CellRef intention, std::string_view field,
                                    std::int64_t value) {
  auto &arena    = core_.arena();
  const auto rec = varsRecord(intention, field, /*mint=*/true);
  if (!rec) return;
  // Mint-and-repoint, never an in-place scalar write — content restates
  // only under ShadowCommit::Values, which nothing opts into.
  if (const auto old = arena.linked(*rec, core_.dims().values, Posward))
    zigzag::expectWritten(arena.unlink(*rec, core_.dims().values, Posward));
  zigzag::expectWritten(arena.link(*rec, core_.dims().values, Posward,
                                   arena.makeScalarCell(value)));
}

void MetaRuntime::setIntentionRef(CellRef intention, std::string_view field,
                                  std::optional<CellRef> referent) {
  auto &arena    = core_.arena();
  const auto rec = varsRecord(intention, field, /*mint=*/true);
  if (!rec) return;
  if (const auto old = arena.linked(*rec, core_.dims().values, Posward))
    zigzag::expectWritten(arena.unlink(*rec, core_.dims().values, Posward));
  // A missing referent (an intention with no owner) leaves the field
  // absent, as optionalRefCell's readers expect.
  if (const auto ref = referent.and_then(
          [&](CellRef r) { return optionalRefCell(arena, r); }))
    zigzag::expectWritten(arena.link(*rec, core_.dims().values, Posward, *ref));
}

std::expected<CellRef, std::string>
MetaRuntime::adoptGoal(CellRef goal, std::int64_t turn, std::size_t whereFuel,
                       const std::vector<CellValue> &args,
                       std::span<const CellRef> argRefs) {
  auto &arena = core_.arena();
  if (!zigzag::present(binds_.agentCell))
    return std::unexpected("adopt: no agent cell bound");

  const auto picked = selectClause(goal, {}, whereFuel, args);
  if (!picked) return std::unexpected(picked.error());
  if (!picked->has_value())
    return std::unexpected(
        "adopt: no clause on the goal's bank holds — the tried-set "
        "and where-guards exhausted selection");
  const auto [clause, owner] = **picked;

  // §3.5's resume identity: the registered-head name of the clause's
  // body head, snapshotted at adoption — a grafted or pruned body
  // re-points +d.spin and the names diverge, which resume reads as
  // body_replaced, never a silent wrong-statement resume.
  const auto bodyName = bodyNameOf(clause);

  const auto serial = nextSerial();
  if (!serial) return std::unexpected(serial.error());

  const auto intention = arena.makeCell();
  const auto intentDim = core_.findOrMintDimension("d.intention");
  zigzag::expectWritten(
      arena.link(zigzag::rankTail(arena, binds_.agentCell, intentDim),
                 intentDim, Posward, intention));

  const auto field = [&](std::string_view name, CellRef value) {
    if (const auto rec = varsRecord(intention, name, /*mint=*/true))
      zigzag::expectWritten(
          arena.link(*rec, core_.dims().values, Posward, value));
  };
  const auto intField = [&](std::string_view name, std::int64_t v) {
    field(name, arena.makeScalarCell(v));
  };

  intField("id", *serial);
  field("kind", arena.makeCell("adopt"));
  // §5.8: a behavior-owned clause's runtime owner rides the intention —
  // the plan body's `$owner` binds it at every resume, so the instance
  // survives checkpoint like the plan cell itself does. The mark is the
  // §3.5 form of that survival: a session-minted owner is an ephemeral
  // position that must restate at its twin, and a stable image cell
  // reads through the mark untouched.
  if (const auto ownerRef =
          owner.and_then([&](CellRef o) { return optionalRefCell(arena, o); }))
    field("owner", *ownerRef);
  // goal/plan are shared program-image cells: an edge here is the
  // single inbound +d.values slot a second adoption of the same goal
  // (a maintain monitor's restorer, say) would evict. Scalar refs
  // ride the delegator convention instead — and a learned clause is
  // itself session-minted, so the marked form covers both cases.
  field("goal", refCell(arena, core_, goal));
  field("plan", refCell(arena, core_, clause));
  field("tried", arena.makeCell());
  intField("step", 0);
  intField("waiting", 0);
  intField("ready", 1);
  intField("blocked_until", 0);
  intField("faulted", 0);
  intField("frame", 0);
  intField("delegator", 0);
  field("bodyName", arena.makeCell(bodyName));
  field("adoptedTurn", arena.makeScalarCell(turn));
  // The goal call's bound values, in order — clause heads bind them
  // positionally (plan bindings rename the goal's parameters, so the
  // position is the contract, not the name). Value cells are fresh
  // mints: the caller's arg cells are shared marshal state.
  if (!args.empty()) {
    std::vector<CellRef> cells;
    for (std::size_t i = 0; i < args.size(); ++i) {
      // A ref arg stores the marked position of its source cell — a
      // bare Int64 dead-reads across the fold. argRefs shorter than
      // args means the tail args are plain values.
      if (i < argRefs.size() && zigzag::present(argRefs[i]))
        cells.push_back(refCell(arena, core_, argRefs[i]));
      else
        cells.push_back(zigzag::vortex::makeValueCell(arena, args[i]));
    }
    // A term with no functor: the arguments are the point.
    const auto chain = core_.vlog().makeTerm("", cells);
    field("args", chain);
  }
  return intention;
}

std::string MetaRuntime::bodyNameOf(CellRef clause) const {
  const auto &arena = core_.arena();
  if (const auto head = arena.linked(clause, core_.dims().spin, Posward))
    if (const auto name = arena.linked(*head, core_.dims().name, Posward))
      return std::string{arena.textOf(*name)};
  return {};
}

std::expected<bool, std::string>
MetaRuntime::tryNextPlan(CellRef intention, std::size_t whereFuel,
                         const std::vector<CellValue> &args) {
  auto &arena     = core_.arena();
  const auto goal = intentionRef(intention, "goal");
  if (!goal) return std::unexpected("replan: the intention names no goal");
  const auto record = varsRecord(intention, "tried", /*mint=*/true);
  if (!record) return std::unexpected("replan: no tried-set");
  auto list = arena.linked(*record, core_.dims().values, Posward);
  if (!list) {
    list = arena.makeCell();
    zigzag::expectWritten(
        arena.link(*record, core_.dims().values, Posward, *list));
  }
  if (const auto plan = intentionRef(intention, "plan"))
    zigzag::expectWritten(
        arena.link(zigzag::rankTail(arena, *list, core_.dims().step),
                   core_.dims().step, Posward, refCell(arena, core_, *plan)));
  std::unordered_set<CellRef> tried;
  for (const CellRef entry : zigzag::rankAfter(arena, *list, core_.dims().step))
    if (const auto plan = referentOf(arena, entry)) tried.insert(*plan);
  const auto picked = selectClause(*goal, tried, whereFuel, args);
  if (!picked) return std::unexpected(picked.error());
  if (!picked->has_value()) return false;
  const auto [clause, owner] = **picked;
  setIntentionRef(intention, "plan", clause);
  if (const auto held = varsRecord(intention, "owner", /*mint=*/false))
    if (arena.linked(*held, core_.dims().values, Posward))
      zigzag::expectWritten(arena.unlink(*held, core_.dims().values, Posward));
  if (owner) setIntentionRef(intention, "owner", *owner);
  if (const auto name = varsRecord(intention, "bodyName", /*mint=*/true)) {
    if (arena.linked(*name, core_.dims().values, Posward))
      zigzag::expectWritten(arena.unlink(*name, core_.dims().values, Posward));
    zigzag::expectWritten(arena.link(*name, core_.dims().values, Posward,
                                     arena.makeCell(bodyNameOf(clause))));
  }
  setIntentionField(intention, "step", 0);
  setIntentionField(intention, "waiting", 0);
  setIntentionField(intention, "delegated", 0);
  setIntentionField(intention, "faulted", 0);
  setIntentionField(intention, "ready", 1);
  return true;
}

// ---------------------------------------------------------------------------
// reify — the +d.recipe replay
// ---------------------------------------------------------------------------

std::expected<DimRef, std::string>
MetaRuntime::resolveDimension(std::string_view name) const {
  auto &arena = core_.arena();
  // Filed or bound names resolve under marks; a *mint* does not —
  // `arenaDims_` is untrailed (the P17-class desync §6.5 names).
  // Two filing tables exist: `findOrMintDimension` files on the core's
  // `d.dims` rank (where the apparatus dims and every rank-filed name
  // live), while `arenaDims_` names only `ensureDimension`-minted and
  // base-filed dims. Both must be consulted or a rank-filed name
  // re-mints as a second, disconnected DimRef. The mint arm is
  // `ensureDimension` (the spec's name): the arena-local table, which
  // is exactly why a mint under live marks is refused.
  if (const auto dim = core_.findDimension(name)) return *dim;
  if (const auto dim = arena.dimensionNamed(name)) return *dim;
  if (arena.outstandingMarks() != 0)
    return std::unexpected(
        std::format("reify: dimension '{}' is not filed and cannot be minted "
                    "under live marks",
                    name));
  return arena.ensureDimension(name);
}

std::expected<CellRef, std::string> MetaRuntime::reify(CellRef head) {
  auto &arena      = core_.arena();
  const auto &dims = core_.dims();

  const auto entry = arena.linked(head, binds_.dims.entry, Posward);
  if (!entry || !arena.contains(*entry))
    return std::unexpected(
        "reify operand carries no +d.entry — not a fragment head");
  const auto recipe = arena.linked(head, binds_.dims.recipe, Posward);
  if (!recipe || !arena.contains(*recipe))
    return std::unexpected("fragment head carries no +d.recipe chain");

  // The recipe chain in order: head `+d.recipe → first`, `+d.step`
  // links.
  std::vector<CellRef> members;
  for (auto cell = recipe; cell && arena.contains(*cell);
       cell      = arena.linked(*cell, dims.step, Posward)) {
    arena.consumeWork();
    members.push_back(*cell);
  }

  // Pass 1 — classify. A member bearing `+d.refFor` is a ref-capture
  // record; a member bearing `+d.name` is a tuple's dim-name field;
  // anything else is a data member (a literal-born field or a tuple
  // endpoint/direction field).
  enum class Kind { Data, DimAnchor, RefCapture };
  std::vector<Kind> kinds(members.size(), Kind::Data);
  std::set<std::size_t> consumed;
  std::set<std::size_t> directions;
  for (std::size_t i = 0; i < members.size(); ++i) {
    const auto m = members[i];
    if (arena.linked(m, binds_.dims.refFor, Posward)) {
      kinds[i] = Kind::RefCapture;
      continue;
    }
    if (arena.linked(m, dims.name, Posward)) {
      kinds[i] = Kind::DimAnchor;
      if (i < 1 || i + 2 >= members.size())
        return std::unexpected("reify: dim-name member has no (from, dir, to) "
                               "neighbours");
      consumed.insert({i - 1, i + 1, i + 2});
      directions.insert(i + 1);
    }
  }

  const auto serial = nextSerial();
  if (!serial) return std::unexpected(serial.error());
  const auto sourceLabel = labelOf(head).value_or("");

  // old → new cell map; the head's twin mints first so recipes that
  // reference the head itself resolve.
  std::map<CellRef, CellRef> fresh;
  const auto newHead = arena.makeCell();
  fresh.emplace(head, newHead);
  // The copy is a head like its source: `+d.entry` delegates to the
  // source head rather than duplicating its entry edge — `-d.entry` is
  // single-valued, so `newHead +d.entry → entry` would evict `head`'s
  // own. `graphRoot` walks the chain to the op.
  zigzag::expectWritten(arena.link(newHead, binds_.dims.entry, Posward, head));
  const auto mapCell = [&](CellRef source) {
    if (const auto found = fresh.find(source); found != fresh.end())
      return found->second;
    const auto twin = arena.makeCell();
    fresh.emplace(source, twin);
    return twin;
  };
  const auto mapped = [&](CellRef source) {
    const auto found = fresh.find(source);
    return found != fresh.end() ? found->second : source;
  };
  // A recipe member naming a cell is a reference cell; a tuple's direction
  // is a number. One read covers both so the replay needs no kind guard.
  const auto posOf = [&](CellRef cell) -> std::optional<std::int64_t> {
    if (arena.valueKindOf(cell) == xanadu::ValueKind::OpHandle)
      if (const auto target = arena.handleTarget(cell))
        return static_cast<std::int64_t>(*target);
    return arena.asInt64(cell);
  };

  // Pass 2 — replay: tuples relink through the map, literals copy
  // content, ref-capture slots rebind after every cell exists.
  for (std::size_t i = 0; i < members.size(); ++i) {
    const auto m = members[i];
    if (kinds[i] == Kind::DimAnchor) {
      const auto fromPos = posOf(members[i - 1]);
      const auto dirPos  = posOf(members[i + 1]);
      const auto toPos   = posOf(members[i + 2]);
      if (!fromPos || !dirPos || !toPos)
        return std::unexpected(
            "reify: link tuple member is not an int64 position");
      const auto nameCell = arena.linked(m, dims.name, Posward);
      const auto dim      = resolveDimension(arena.textOf(*nameCell));
      if (!dim) return std::unexpected(dim.error());
      const auto from = mapCell(static_cast<CellRef>(*fromPos));
      const auto to   = mapCell(static_cast<CellRef>(*toPos));
      zigzag::expectWritten(
          arena.link(from, *dim, *dirPos < 0 ? Negward : Posward, to));
      continue;
    }
    if (kinds[i] == Kind::RefCapture || consumed.contains(i)) continue;
    const auto pos = posOf(m);
    if (!pos)
      return std::unexpected(
          "reify: unclassified recipe member is not a position");
    const auto twin = mapCell(static_cast<CellRef>(*pos));
    if (const auto content = core_.render(static_cast<CellRef>(*pos)))
      core_.writeValue(twin, 0, std::nullopt, *content);
  }

  // Ref-capture records: `+d.refFor → the source slot`. Internal
  // referents rebind through the fresh map; external verbatim; a
  // `+d.name`-bearing member re-resolves a dimension *name*.
  for (std::size_t i = 0; i < members.size(); ++i) {
    if (kinds[i] != Kind::RefCapture) continue;
    const auto m    = members[i];
    const auto slot = arena.linked(m, binds_.dims.refFor, Posward);
    if (!slot || !arena.contains(*slot))
      return std::unexpected(
          "reify: ref-capture member lacks a +d.refFor slot");
    const auto newSlot = mapCell(*slot);
    if (const auto nameCell = arena.linked(m, dims.name, Posward)) {
      const auto dim = resolveDimension(arena.textOf(*nameCell));
      if (!dim) return std::unexpected(dim.error());
      writeReferent(arena, newSlot, *dim);
    } else {
      const auto referent = posOf(*slot);
      if (!referent)
        return std::unexpected("reify: ref-capture slot has no referent");
      writeReferent(arena, newSlot, mapped(static_cast<CellRef>(*referent)));
    }
    // `cap$N` arm: a `+d.values` edge marks a capture member — the
    // slot's int64 names the binding whose `d.clone` rank takes this
    // slot (`New` + `Link`, never `Clone`). The edge itself points at
    // the slot, not the binding — a live edge onto a state-side holder
    // would evict its only `-d.values` (the var record's own); the
    // slot's referent is external and verbatim through `mapped`.
    if (arena.linked(m, dims.values, Posward)) {
      const auto referent = posOf(*slot);
      if (!referent)
        return std::unexpected("reify: capture slot has no binding referent");
      const auto binding  = mapped(static_cast<CellRef>(*referent));
      const auto cloneDim = resolveDimension(kCloneDimName);
      if (!cloneDim) return std::unexpected(cloneDim.error());
      zigzag::expectWritten(
          arena.link(zigzag::rankTail(arena, binding, *cloneDim), *cloneDim,
                     Posward, newSlot));
    }
  }

  // `+d.refs` regeneration on the copy — the same chain shape the memo
  // records and the recipe use: head `+d.refs → first`, `+d.step`
  // thereafter. Name-records re-link to fresh verbatim name cells and
  // re-point their slot through the map.
  std::optional<CellRef> refsTail;
  const auto appendRef = [&](CellRef record) {
    if (!refsTail)
      zigzag::expectWritten(
          arena.link(newHead, binds_.dims.refs, Posward, record));
    else
      zigzag::expectWritten(arena.link(*refsTail, dims.step, Posward, record));
    refsTail = record;
  };
  const auto refChain = [](zigzag::ArenaManifold &a, CellRef host,
                           DimRef refDim, DimRef stepDim) {
    std::vector<CellRef> out;
    for (auto cell = a.linked(host, refDim, Posward); cell && a.contains(*cell);
         cell      = a.linked(*cell, stepDim, Posward))
      out.push_back(*cell);
    return out;
  };
  for (const auto rec : refChain(arena, head, binds_.dims.refs, dims.step)) {
    arena.consumeWork();
    const auto target = arena.linked(rec, binds_.dims.ref, Posward);
    const auto name   = arena.linked(rec, dims.name, Posward);
    if (!target)
      return std::unexpected("reify: +d.refs record has no +d.ref cell");
    // Only a name-record is an inventory entry: every cell a recipe member or
    // a slot names is a reference cell, which promote relocates by what it
    // names, so nothing writes a nameless record for one.
    if (!name)
      return std::unexpected("reify: +d.refs record carries no +d.name — the "
                             "inventory holds name-records only");
    // The referent: an internal cell re-points to its member twin. An
    // *external* one cannot be re-marked verbatim — `+d.ref` is a
    // single-link dim, so the copy's edge would evict the original
    // record's — the copy marks a fresh ref-box carrying the same
    // content instead. A name-record's slot is bookkeeping; a
    // ref-record's still names the same position.
    const auto markedCopy = [&] {
      if (const auto found = fresh.find(*target); found != fresh.end())
        return found->second;
      const auto refbox = arena.makeCell();
      if (const auto content = core_.render(*target))
        core_.writeValue(refbox, 0, std::nullopt, *content);
      return refbox;
    }();
    const auto copy = arena.makeCell();
    zigzag::expectWritten(
        arena.link(copy, binds_.dims.ref, Posward, markedCopy));
    zigzag::expectWritten(arena.link(copy, dims.name, Posward,
                                     arena.makeCell(arena.textOf(*name))));
    if (const auto role = arena.linked(rec, dims.grab, Posward))
      zigzag::expectWritten(arena.link(copy, dims.grab, Posward,
                                       arena.makeCell(arena.textOf(*role))));
    appendRef(copy);
  }

  // `+d.recipe` regeneration — a self-describing copy, same taxonomy,
  // positions rewritten through the fresh map. A member naming a cell is a
  // reference cell, as the emitter's are; a tuple's direction and a dimension
  // anchor are numbers. Carrying the copy's cells by reference is safe
  // because the learned-clause replay recognises a carried copy (genesis
  // `replayPatch`) instead of installing a second one.
  std::optional<CellRef> recipeTail;
  for (std::size_t i = 0; i < members.size(); ++i) {
    const auto m = members[i];
    CellRef c{};
    switch (kinds[i]) {
    case Kind::DimAnchor: {
      const auto nameCell = arena.linked(m, dims.name, Posward);
      const auto dim      = resolveDimension(arena.textOf(*nameCell));
      if (!dim) return std::unexpected(dim.error());
      c = zigzag::vortex::makeSlot(arena, *dim);
      zigzag::expectWritten(arena.link(
          c, dims.name, Posward, arena.makeCell(arena.textOf(*nameCell))));
      break;
    }
    case Kind::RefCapture: {
      const auto slot = arena.linked(m, binds_.dims.refFor, Posward);
      c               = zigzag::vortex::makeSlot(arena, mapped(*slot));
      zigzag::expectWritten(
          arena.link(c, binds_.dims.refFor, Posward, mapped(*slot)));
      if (const auto binding = arena.linked(m, dims.values, Posward))
        zigzag::expectWritten(
            arena.link(c, dims.values, Posward, mapped(*binding)));
      break;
    }
    case Kind::Data: {
      const auto pos = posOf(m);
      if (!pos)
        return std::unexpected(
            "reify: unclassified recipe member on the copy pass");
      if (directions.contains(i))
        c = arena.makeScalarCell(*pos);
      else
        c = zigzag::vortex::makeSlot(arena, mapped(static_cast<CellRef>(*pos)));
      break;
    }
    }
    if (!recipeTail)
      zigzag::expectWritten(
          arena.link(newHead, binds_.dims.recipe, Posward, c));
    else
      zigzag::expectWritten(arena.link(*recipeTail, dims.step, Posward, c));
    recipeTail = c;
  }

  // `reify:<src>:<serial>` off the one durable counter — the same
  // counter `patch:<n>` draws in phase 4.
  const auto reifyLabel =
      arena.makeCell(std::format("reify:{}:{}", sourceLabel, *serial));
  zigzag::expectWritten(arena.link(newHead, dims.name, Posward, reifyLabel));
  markApparatus(reifyLabel);

  if (zigzag::present(binds_.dims.lineage)) {
    const auto tail =
        zigzag::rankTail(arena, head, binds_.dims.lineage, Negward);
    zigzag::expectWritten(
        arena.link(newHead, binds_.dims.lineage, Posward, tail));
  }
  return newHead;
}

// ---------------------------------------------------------------------------
// Mutation surface (§6.1, §6.3, §6.4, §6.6 — the phase-4 half)
// ---------------------------------------------------------------------------
//
// Every write below is an ordinary trailed arena link/unlink/value —
// §6.4's session arm needs nothing else: under live marks the trail
// restores the pre-mutation graph on release, so no session verb needs
// a marks guard of its own. The under-execution/turn-boundary arm is
// the adapter's, not this surface's: mutation mid-spin (a live
// `#Call` frame or choice structure on the *target*) is deferred to
// the next turn boundary by whoever drives the VM, and the kernel
// never sees it. P15's opcode-kind write guard is the sibling's lane —
// the verbs here write edges and fresh cells, never an op's kind.

namespace {

/// The structural-dimension vocabulary `program()` reachability walks —
/// §6.6's promotion set: `d.source` and `d.dims` stay out (the source
/// text is not structure; the dim rank is promotion-exempt).
[[nodiscard]] std::vector<DimRef>
programVocabulary(const xanadu::vagent::MetaBindSet &binds,
                  const zigzag::vortex::VortexCore &core) {
  const auto &dims = core.dims();
  std::vector<DimRef> vocab{dims.stdlib,      dims.symbols,     dims.vars,
                            dims.clause,      dims.values,      dims.name,
                            dims.grab,        dims.spin,        dims.step,
                            dims.contract,    binds.dims.entry, binds.dims.refs,
                            binds.dims.recipe};
  if (zigzag::present(binds.dims.declarations))
    vocab.push_back(binds.dims.declarations);
  else if (const auto decl = core.findDimension(declarationDimensionName))
    vocab.push_back(*decl);
  if (const auto extends = core.arena().dimensionNamed("d.extends"))
    vocab.push_back(*extends);
  return vocab;
}

} // namespace

MetaRuntime::MetaSignature MetaRuntime::signatureOf(CellRef head) const {
  MetaSignature sig;
  const auto descriptor = arena().linked(head, core_.dims().values, Posward);
  if (!descriptor || !arena().contains(*descriptor)) return sig;
  sig.descriptor = true;
  for (const auto param : parameterCells(*descriptor)) {
    const auto name = labelOf(param);
    const auto type = arena().linked(param, core_.dims().values, Posward);
    sig.params.emplace_back(name.value_or(""),
                            type ? arena().textOf(*type) : std::string{});
  }
  if (const auto result =
          descriptorField(*descriptor, core_.dims().fragmentResult)) {
    const auto type = arena().linked(*result, core_.dims().name, Posward);
    if (type) sig.resultType = arena().textOf(*type);
  }
  if (const auto pure =
          descriptorField(*descriptor, binds_.dims.fragment.pure)) {
    const auto flag = arena().linked(*pure, core_.dims().values, Posward);
    if (flag)
      sig.pure = arena().asBool(*flag).value_or(false) ||
                 arena().asInt64(*flag).value_or(0) != 0;
  }
  return sig;
}

std::optional<std::string> MetaRuntime::resultTypeOf(CellRef head) const {
  const auto sig = signatureOf(head);
  if (!sig.descriptor) return std::nullopt;
  return sig.resultType;
}

bool MetaRuntime::resultIsRefTyped(CellRef head) const {
  const auto type = resultTypeOf(head);
  if (!type) return false;
  std::string_view inner{*type};
  // `<any>` is the lowering's stamp for a thunk whose real type the
  // checker did not thread through — unclassifiable Int64s take the
  // scalar path, the same default as a descriptor-less head.
  if (inner.empty() || inner == "<any>") return false;
  if (inner.starts_with("Opt<") && inner.ends_with('>'))
    inner = inner.substr(4, inner.size() - 5);
  return inner != "Int" && inner != "Float" && inner != "Str" &&
         inner != "Bool" && inner != "()" && inner != "Duration" &&
         inner != "Time";
}

std::expected<CellRef, std::string>
MetaRuntime::moduleOf(const SymbolTarget &target) const {
  if (target.module) {
    if (const auto module = moduleNamed(*target.module)) return *module;
    return std::unexpected(
        std::format("module '{}' does not resolve", *target.module));
  }
  if (!zigzag::present(binds_.ownModule) || !arena().contains(binds_.ownModule))
    return std::unexpected(
        std::format("'{}': no own module bound for a bare name", target.name));
  return binds_.ownModule;
}

std::expected<CellRef, std::string>
MetaRuntime::clauseHost(const SymbolTarget &target) const {
  // The host is the goal/event *symbol* — its +d.clause rank owns the
  // attachment.
  const auto module = moduleOf(target);
  if (!module)
    return std::unexpected(std::format("graft host: {}", module.error()));
  for (const auto candidate : zigzag::rankAfter(arena(), *module, declDim()))
    if (arena().textOf(candidate) == target.name) return candidate;
  return std::unexpected(
      std::format("graft host '{}': no such symbol on the resolved "
                  "module",
                  target.name));
}

bool MetaRuntime::installed(CellRef head) const {
  auto &arena      = core_.arena();
  const auto &dims = core_.dims();
  // M14's occupancy test verbatim — any install-dim backlink marks the
  // head consumed. No "still on a rank" refinement: a replaced
  // method's dead symbol keeps its +d.values→head wing, and that edge
  // *is* the evidence the head was installed (occupancy, not
  // destruction).
  return arena.linked(head, dims.grab, Negward).has_value() ||
         arena.linked(head, dims.spin, Negward).has_value() ||
         arena.linked(head, dims.values, Negward).has_value();
}

bool MetaRuntime::codeRegistered(CellRef head) const {
  return arena().rankContains(binds_.agentCell, head, binds_.dims.code);
}

std::expected<CellRef, std::string> MetaRuntime::installable(CellRef head) {
  // A d.code-resident head is a durable registration — grafting it in
  // place would couple the registry to the session rank, so the graft
  // installs a fresh reified copy (§6.3).
  if (!codeRegistered(head)) return head;
  return reify(head);
}

MetaRuntime::MetaMutation MetaRuntime::headShape(CellRef head,
                                                 bool pureRequired,
                                                 std::string_view role) const {
  auto &arena = core_.arena();
  if (!arena.contains(head))
    return std::unexpected(std::format("graft {}: operand is not an arena "
                                       "cell",
                                       role));
  if (isOpCell(head))
    return std::unexpected(
        std::format("graft {}: operand is an op cell — attach heads, never ops "
                    "(op wings are single-occupancy)",
                    role));
  if (!arena.linked(head, binds_.dims.entry, Posward).has_value())
    return std::unexpected(std::format(
        "graft {}: operand carries no +d.entry — not a fragment head", role));
  const auto sig = signatureOf(head);
  if (pureRequired && (!sig.descriptor || !sig.pure))
    return std::unexpected(
        std::format("graft {}: attachment is pure-required and the head's "
                    "descriptor does not flag it pure",
                    role));
  return {};
}

MetaRuntime::MetaMutation MetaRuntime::graftable(CellRef head,
                                                 bool pureRequired,
                                                 std::string_view role) const {
  if (const auto ok = headShape(head, pureRequired, role); !ok) return ok;
  if (installed(head))
    return std::unexpected(
        std::format("graft {}: head is already installed — a grafted head is "
                    "consumed",
                    role));
  const auto report =
      validate(head, MetaValidateOptions{.runReachable = true,
                                         .expectPure   = pureRequired});
  if (!report.ok)
    return std::unexpected(std::format("graft {}: {}", role, report.detail));
  return {};
}

MetaRuntime::MetaMutation MetaRuntime::learnGate(CellRef head,
                                                 bool pureRequired,
                                                 std::string_view role) const {
  if (const auto ok = headShape(head, pureRequired, role); !ok) return ok;
  if (installed(head))
    return std::unexpected(std::format(
        "learn {}: head is already installed — an installed head is "
        "consumed (M14)",
        role));
  if (const auto ok = learnable(head); !ok) return ok;
  // Structural validate arm (P8): rejects malformed op graphs, bad wing
  // arities, bogus control targets, contract graphs, and impure ops smuggled
  // behind a pure=1 descriptor. `runReachable` stays false so minimal
  // non-Return store-fixture heads remain admissible; `validate` never
  // inspects +d.refs run-role records, so §6.6 fail-until-resume graphs stay
  // admitted here and judged at genesis.
  const auto report =
      validate(head, MetaValidateOptions{.runReachable = false,
                                         .expectPure   = pureRequired});
  if (!report.ok)
    return std::unexpected(std::format("learn {}: {}", role, report.detail));
  return {};
}

MetaRuntime::MetaSignature MetaRuntime::clauseFormals(CellRef host) const {
  for (const auto clause : clausesOf(host)) {
    const auto attach = arena().linked(clause, core_.dims().grab, Posward);
    if (!attach) continue;
    const auto sig = signatureOf(*attach);
    if (sig.descriptor) return sig;
  }
  return {};
}

MetaRuntime::MetaMutation
MetaRuntime::matchAttach(CellRef clause, DimRef dim, CellRef head,
                         std::string_view role) const {
  const auto sig = signatureOf(head);
  if (!sig.descriptor)
    return std::unexpected(std::format(
        "graft {}: head carries no descriptor signature to compare", role));
  const bool bodyArm = dim == core_.dims().spin;
  if (bodyArm && sig.resultType != "()")
    return std::unexpected(
        std::format("graft {}: a body must be Code<()>-shaped (result '{}')",
                    role, sig.resultType));
  const auto attach = arena().linked(clause, dim, Posward);
  if (!attach) return {}; // a clause with no current attach has no formals
  const auto canonical = signatureOf(*attach);
  if (!canonical.descriptor) return {};
  // A test is a goal: success is its verdict and its value is never read,
  // so only the formals have to agree. A body's result shape still does.
  if (sig.params != canonical.params ||
      (bodyArm && sig.resultType != canonical.resultType))
    return std::unexpected(std::format(
        "graft {}: signature does not match the clause's formals", role));
  return {};
}

DimRef MetaRuntime::declDim() const {
  if (zigzag::present(binds_.dims.declarations))
    return binds_.dims.declarations;
  return declarationDim(core_);
}

void MetaRuntime::unlinkRank(CellRef cell, DimRef dim) const {
  vagent::unlinkRank(arena(), cell, dim);
}

MetaRuntime::MetaMutation MetaRuntime::graftWhere(CellRef clause,
                                                  CellRef test) {
  if (const auto ok = graftable(test, /*pureRequired=*/true, "test"); !ok)
    return ok;
  if (const auto ok = matchAttach(clause, core_.dims().grab, test, "test"); !ok)
    return ok;
  const auto head = installable(test);
  if (!head) return std::unexpected(head.error());
  // One trailed re-point — link() evicts the clause's old +d.grab; the
  // old graph stays allocated but detached.
  zigzag::expectWritten(
      arena().link(clause, core_.dims().grab, Posward, *head));
  return {};
}

MetaRuntime::MetaMutation MetaRuntime::graftBody(CellRef clause, CellRef body) {
  if (const auto ok = graftable(body, /*pureRequired=*/false, "body"); !ok)
    return ok;
  if (const auto ok = matchAttach(clause, core_.dims().spin, body, "body"); !ok)
    return ok;
  const auto head = installable(body);
  if (!head) return std::unexpected(head.error());
  zigzag::expectWritten(
      arena().link(clause, core_.dims().spin, Posward, *head));
  return {};
}

std::expected<CellRef, std::string>
MetaRuntime::graftPlan(const SymbolTarget &goal, std::string_view name,
                       CellRef test, CellRef body) {
  const auto host = clauseHost(goal);
  if (!host) return std::unexpected(host.error());
  if (const auto ok = graftable(test, true, "test"); !ok)
    return std::unexpected(ok.error());
  if (const auto ok = graftable(body, false, "body"); !ok)
    return std::unexpected(ok.error());

  // The goal's canonical clause formals: the first clause whose
  // +d.grab attach carries a descriptor supplies them — a plan's
  // clauses share one formal list.
  const auto canonical = clauseFormals(*host);
  const auto matchSig  = [&](CellRef head, std::string_view role,
                            bool testArm) -> MetaMutation {
    const auto sig = signatureOf(head);
    if (!sig.descriptor)
      return std::unexpected(std::format(
          "graft_plan: {} head carries no descriptor signature", role));
    if (!testArm && sig.resultType != "()")
      return std::unexpected(
          std::format("graft_plan: {} must be Code<()>-shaped (result '{}')",
                       role, sig.resultType));
    if (!canonical.descriptor) return {};
    // A test arm's value is never read (success is the verdict), so only
    // its formals must match the goal's.
    if (sig.params != canonical.params)
      return std::unexpected(std::format(
          "graft_plan: {} signature does not match the goal's clause "
           "formals",
          role));
    return {};
  };
  if (const auto ok = matchSig(test, "test", true); !ok)
    return std::unexpected(ok.error());
  if (const auto ok = matchSig(body, "body", false); !ok)
    return std::unexpected(ok.error());

  const auto testHead = installable(test);
  if (!testHead) return std::unexpected(testHead.error());
  const auto bodyHead = installable(body);
  if (!bodyHead) return std::unexpected(bodyHead.error());

  auto &arena       = core_.arena();
  const auto clause = arena.makeCell();
  zigzag::expectWritten(
      arena.link(clause, core_.dims().name, Posward, arena.makeCell(name)));
  zigzag::expectWritten(
      arena.link(clause, core_.dims().grab, Posward, *testHead));
  zigzag::expectWritten(
      arena.link(clause, core_.dims().spin, Posward, *bodyHead));
  stampClauseOwner(clause);
  zigzag::expectWritten(
      arena.link(zigzag::rankTail(arena, *host, core_.dims().clause),
                 core_.dims().clause, Posward, clause));
  return clause;
}

std::expected<CellRef, std::string>
MetaRuntime::graftHandler(const SymbolTarget &event, std::string_view name,
                          CellRef guard, CellRef body, std::int64_t priority) {
  const auto host = clauseHost(event);
  if (!host) return std::unexpected(host.error());
  if (const auto ok = graftable(guard, true, "guard"); !ok)
    return std::unexpected(ok.error());
  if (const auto ok = graftable(body, false, "body"); !ok)
    return std::unexpected(ok.error());
  // A handler's guard binds `occurrence` — the canonical formals come
  // off the event's existing clauses the way graft_plan's do.
  const auto canonical = clauseFormals(*host);
  const auto guardSig  = signatureOf(guard);
  const auto bodySig   = signatureOf(body);
  if (canonical.descriptor) {
    if (guardSig.descriptor && guardSig.params != canonical.params)
      return std::unexpected(
          "graft_handler: guard signature does not match the event's "
          "clause formals");
    if (bodySig.descriptor && bodySig.params != canonical.params)
      return std::unexpected(
          "graft_handler: body signature does not match the event's "
          "clause formals");
  }
  if (bodySig.descriptor && bodySig.resultType != "()")
    return std::unexpected("graft_handler: body must be Code<()>-shaped");

  const auto guardHead = installable(guard);
  if (!guardHead) return std::unexpected(guardHead.error());
  const auto bodyHead = installable(body);
  if (!bodyHead) return std::unexpected(bodyHead.error());

  auto &arena       = core_.arena();
  const auto clause = arena.makeCell();
  zigzag::expectWritten(
      arena.link(clause, core_.dims().name, Posward, arena.makeCell(name)));
  zigzag::expectWritten(
      arena.link(clause, core_.dims().grab, Posward, *guardHead));
  zigzag::expectWritten(
      arena.link(clause, core_.dims().spin, Posward, *bodyHead));
  // The handler's priority rides clause-side as a keyed d.vars record —
  // session-visible like a clause weight, never a patch field.
  const auto rec = varsRecord(clause, "priority", /*mint=*/true);
  if (rec)
    zigzag::expectWritten(arena.link(*rec, core_.dims().values, Posward,
                                     arena.makeScalarCell(priority)));
  stampClauseOwner(clause);
  zigzag::expectWritten(
      arena.link(zigzag::rankTail(arena, *host, core_.dims().clause),
                 core_.dims().clause, Posward, clause));
  return clause;
}

std::expected<CellRef, std::string>
MetaRuntime::graftMethod(const SymbolTarget &owner, std::string_view name,
                         CellRef code) {
  const auto resolved = moduleOf(owner);
  if (!resolved)
    return std::unexpected(std::format("graft owner: {}", resolved.error()));
  const auto module    = *resolved;
  const auto agentName = owner.name;
  if (const auto ok = graftable(code, false, "code"); !ok)
    return std::unexpected(ok.error());
  // The declared-signature match against the host member is the
  // adapter's arm — the engine cannot read a capacity's decl — so an
  // effect-mismatch refusal never reaches this layer.

  const auto head = installable(code);
  if (!head) return std::unexpected(head.error());

  auto &arena          = core_.arena();
  const auto qualified = std::format("{}.{}", agentName, name);
  // Redefinition is replacement: symbol lookup is first-match-wins, so
  // any existing same-named symbol unlinks first.
  const auto decl = declDim();
  for (const auto symbol : zigzag::rankAfter(arena, module, decl))
    if (arena.textOf(symbol) == qualified) {
      unlinkRank(symbol, decl);
      break;
    }
  const auto symbol = arena.makeCell(qualified);
  zigzag::expectWritten(
      arena.link(symbol, core_.dims().values, Posward, *head));
  zigzag::expectWritten(
      arena.link(zigzag::rankTail(arena, module, decl), decl, Posward, symbol));
  return symbol;
}

MetaRuntime::MetaMutation MetaRuntime::prune(CellRef clause) {
  auto &arena = core_.arena();
  if (!arena.linked(clause, core_.dims().clause, Negward).has_value() &&
      !arena.linked(clause, core_.dims().clause, Posward).has_value())
    return std::unexpected("prune: operand is not on a clause rank");
  unlinkRank(clause, core_.dims().clause);
  return {};
}

// ---------------------------------------------------------------------------
// learn_* — durable twins
// ---------------------------------------------------------------------------

bool MetaRuntime::imageRef(CellRef cell) const {
  const auto extent = binds_.lineage ? binds_.lineage->imageExtent : 0u;
  if (zigzag::isEphemeral(cell))
    // Dense ids only line up with the image extent in a flat arena. On a
    // checkpoint overlay an ephemeral cell is session-minted above the base —
    // always post-image — so the dense-id test must not run: it reads a
    // fresh dense index that does not correspond to a spool position and
    // would classify a reified copy as image (program-side), letting it
    // graft/learn closed-unchecked.
    return arena().base() == nullptr &&
           arena().denseOf(cell).value_or(0) < extent;
  // A persistent ref names its spool position; image cells sit at or
  // before the image's op extent.
  return cell <= extent;
}

bool MetaRuntime::hasProgramLineage() const {
  // §6.6's conjunction, kernel-simulable half: a bound lineage record
  // whose program() is an image-side ref. The reachability half is
  // programCells() — the gate refuses closed without a lineage record
  // at all.
  if (!binds_.lineage) return false;
  const auto ref = binds_.lineage->programRef;
  if (!zigzag::present(ref) || !arena().contains(ref)) return false;
  return imageRef(ref);
}

std::set<CellRef> MetaRuntime::programCells() const {
  // Outbound walk over the structural vocabulary — image cells join
  // unconditionally (the persistent-image arm), then everything the
  // walk reaches is program-side too (a state→program link would make
  // program structure reachable, and this set is how the closed walk
  // refuses to smuggle one back).
  std::set<CellRef> program{binds_.programRoot};
  std::deque<CellRef> frontier{binds_.programRoot};
  // The own table roots the image, which home reaches only by reference.
  if (zigzag::present(binds_.ownModule) && arena().contains(binds_.ownModule) &&
      program.insert(binds_.ownModule).second)
    frontier.push_back(binds_.ownModule);
  const auto vocab  = programVocabulary(binds_, core_);
  std::size_t steps = 0;
  const auto bound  = arena().traversalBound();
  // Only the immediate neighbour per dim: the BFS reaches the rest of a
  // rank transitively, while expanding each cell to its whole rankAfter
  // rescans every long chain (vars records, d.refs lists) from every cell
  // on it — quadratic, and it ran on every verifyClosed.
  while (!frontier.empty() && steps++ < bound) {
    const auto cell = frontier.front();
    frontier.pop_front();
    for (const auto dim : vocab)
      if (const auto next = arena().linked(cell, dim, Posward))
        if (program.insert(*next).second) frontier.push_back(*next);
  }
  return program;
}

MetaRuntime::MetaMutation MetaRuntime::learnable(CellRef head) const {
  bool hasLineage = hasProgramLineage() || kindRegistered(head);
  if (!hasLineage && zigzag::present(binds_.dims.lineage)) {
    auto current = head;
    std::set<CellRef> seen{head};
    while (const auto next =
               arena().linked(current, binds_.dims.lineage, Posward)) {
      if (!arena().contains(*next) || !seen.insert(*next).second) break;
      if (imageRef(*next) || kindRegistered(*next)) {
        hasLineage = true;
        break;
      }
      current = *next;
    }
  }
  if (!hasLineage)
    return std::unexpected(
        "learn refuses: no program lineage — the bind set carries no "
        "image-bound program() record (§6.6)");
  const auto report = verifyClosed(head);
  if (!report.closed)
    return std::unexpected(std::format("learn refuses: {}", report.detail));
  return {};
}

std::expected<MetaRuntime::MetaLearnCopies, std::string>
MetaRuntime::learnCopies(CellRef head) {
  // Two reifications: the registered head and the installed copy — the
  // original program-side fragment is never registered or installed.
  // The carve-out: an argument already d.code-registered reuses itself
  // as the registered head, and only the installed copy reifies.
  if (codeRegistered(head)) {
    auto installed = reify(head);
    if (!installed) return std::unexpected(installed.error());
    return MetaLearnCopies{head, *installed};
  }
  auto registered = reify(head);
  if (!registered) return std::unexpected(registered.error());
  auto installed = reify(head);
  if (!installed) return std::unexpected(installed.error());
  return MetaLearnCopies{*registered, *installed};
}

MetaRuntime::MetaMutation MetaRuntime::registerHead(CellRef head) const {
  auto &arena      = core_.arena();
  const auto label = labelOf(head).value_or("");
  for (const auto member :
       zigzag::rankAfter(arena, binds_.agentCell, binds_.dims.code))
    if (member != head && labelOf(member).value_or("") == label)
      return std::unexpected(std::format(
          "d.code registration refuses a second head carrying label "
          "'{}'",
          label));
  if (!codeRegistered(head))
    zigzag::expectWritten(
        arena.link(zigzag::rankTail(arena, binds_.agentCell, binds_.dims.code),
                   binds_.dims.code, Posward, head));
  return {};
}

std::optional<std::string> MetaRuntime::patchField(CellRef patch,
                                                   std::string_view key,
                                                   bool descriptor) const {
  return vagent::patchField(arena(), core_, patch, key, descriptor);
}

std::optional<std::int64_t> MetaRuntime::patchInt(CellRef patch,
                                                  std::string_view key) const {
  return vagent::patchInt(arena(), core_, patch, key);
}

std::optional<PatchVerb> MetaRuntime::patchVerb(CellRef patch) const {
  for (std::size_t verb = 0; verb < binds_.dims.patchVerb.size(); ++verb)
    if (arena().linked(patch, binds_.dims.patchVerb[verb], Posward))
      return static_cast<PatchVerb>(verb);
  return std::nullopt;
}

std::optional<CellRef> MetaRuntime::patchModule(CellRef patch) const {
  return referenceOf(arena(), patch, binds_.dims.targetModule);
}

void MetaRuntime::markApparatus(CellRef label) const {
  zigzag::expectWritten(
      arena().link(label, binds_.dims.apparatus, Posward, arena().makeCell()));
}

bool MetaRuntime::apparatusLabelled(CellRef cell) const {
  const auto label = arena().linked(cell, core_.dims().name, Posward);
  return label && arena().linked(*label, binds_.dims.apparatus, Posward);
}

std::vector<CellRef> MetaRuntime::patchHeads(CellRef patch) const {
  return vagent::patchHeads(arena(), core_, patch, binds_.dims.patchHead,
                            binds_.dims.ref);
}

std::optional<CellRef> MetaRuntime::priorAttachHead(CellRef clause,
                                                    DimRef attachDim) const {
  // Latest patch recording this clause walks back: a learn_plan /
  // learn_handler chain is [test, body], a replace chain [installed,
  // prior?] — so the prior for a grab attach is always index 0 of the
  // newest clause-touching patch; for a spin attach index 1 of a
  // plan/handler patch, index 0 of a learn_body patch.
  auto &arena = core_.arena();
  const auto rank =
      collect(zigzag::rankAfter(arena, binds_.agentCell, binds_.dims.patch));
  for (const auto patch : rank | std::views::reverse) {
    if (!patchConcerns(patch, clause)) continue;
    const auto verb  = patchVerb(patch);
    const auto heads = patchHeads(patch);
    if (!verb) continue;
    const bool clauseArm =
        *verb == PatchVerb::LearnPlan || *verb == PatchVerb::LearnHandler;
    if (attachDim == core_.dims().grab) {
      if ((clauseArm || *verb == PatchVerb::LearnWhere) && !heads.empty())
        return heads.front();
    } else {
      if (clauseArm && heads.size() > 1) return heads[1];
      if (*verb == PatchVerb::LearnBody && !heads.empty()) return heads[0];
    }
  }
  return std::nullopt;
}

std::expected<CellRef, std::string> MetaRuntime::mintPatch(
    std::int64_t ordinal, PatchVerb verb, std::string_view target,
    std::optional<std::string_view> parent, std::optional<CellRef> module,
    std::optional<std::string_view> alias, std::optional<std::int64_t> priority,
    std::span<const CellRef> heads) {
  auto &arena      = core_.arena();
  const auto patch = arena.makeCell();
  zigzag::expectWritten(arena.link(patch, core_.dims().name, Posward,
                                   arena.makeCell(patchLabel(ordinal))));
  // The verb is the dim the patch leaves by; the marker it lands on carries
  // nothing, so replay cannot read it as text.
  zigzag::expectWritten(
      arena.link(patch, binds_.dims.patchVerb[static_cast<std::size_t>(verb)],
                 Posward, arena.makeCell()));
  if (module)
    linkReference(arena, core_, binds_.dims.targetModule, patch, *module);
  const auto descriptor = arena.makeCell();
  zigzag::expectWritten(
      arena.link(patch, core_.dims().values, Posward, descriptor));
  const auto field = [&](CellRef owner, std::string_view key, CellRef value) {
    const auto rec = arena.makeCell(key);
    zigzag::expectWritten(arena.link(rec, core_.dims().values, Posward, value));
    zigzag::expectWritten(
        arena.link(zigzag::rankTail(arena, owner, recordKeyDim(core_)),
                   recordKeyDim(core_), Posward, rec));
    return rec;
  };
  field(descriptor, "target", arena.makeCell(target));
  if (parent) field(descriptor, "parent", arena.makeCell(*parent));
  field(patch, "ordinal", arena.makeScalarCell(ordinal));
  if (alias) field(patch, "alias", arena.makeCell(*alias));
  if (priority) field(patch, "priority", arena.makeScalarCell(*priority));

  // The patch-head chain: one record per registered head this patch
  // installed, `+d.ref` to the head's own cell — the identity genesis and
  // undo compare, so a renamed head or a same-labelled image head cannot
  // stand in for it.
  std::optional<CellRef> chainTail;
  for (const auto head : heads)
    chainTail = appendPatchHead(arena, core_, binds_.dims.patchHead,
                                binds_.dims.ref, patch, chainTail, head);
  zigzag::expectWritten(
      arena.link(zigzag::rankTail(arena, binds_.agentCell, binds_.dims.patch),
                 binds_.dims.patch, Posward, patch));
  return patch;
}

std::expected<CellRef, std::string>
MetaRuntime::learnPlan(const SymbolTarget &goal, std::string_view alias,
                       CellRef test, CellRef body) {
  const auto host = clauseHost(goal);
  if (!host) return std::unexpected(host.error());
  const auto module = moduleOf(goal);
  if (!module) return std::unexpected(module.error());
  if (const auto ok = learnGate(test, true, "test"); !ok)
    return std::unexpected(ok.error());
  if (const auto ok = learnGate(body, false, "body"); !ok)
    return std::unexpected(ok.error());

  const auto testCopies = learnCopies(test);
  if (!testCopies) return std::unexpected(testCopies.error());
  const auto bodyCopies = learnCopies(body);
  if (!bodyCopies) return std::unexpected(bodyCopies.error());
  if (const auto ok = registerHead(testCopies->registered); !ok)
    return std::unexpected(ok.error());
  if (const auto ok = registerHead(bodyCopies->registered); !ok)
    return std::unexpected(ok.error());

  auto &arena = core_.arena();
  // Verbatim alias dedupe on the install rank only — a declared clause
  // carrying the alias label unlinks first (the durable replacement
  // the patch records; learned clauses are patch:<n>-labelled and
  // unreachable by alias).
  for (const auto clause : clausesOf(*host))
    if (!apparatusLabelled(clause) && labelOf(clause).value_or("") == alias)
      unlinkRank(clause, core_.dims().clause);

  // One serial for the pair — the clause's +d.name and the patch
  // record's +d.name are the same patch:<n> label.
  const auto serial = nextSerial();
  if (!serial) return std::unexpected(serial.error());
  const auto label = patchLabel(*serial);

  const auto clause    = arena.makeCell();
  const auto labelCell = arena.makeCell(label);
  zigzag::expectWritten(
      arena.link(clause, core_.dims().name, Posward, labelCell));
  markApparatus(labelCell);
  zigzag::expectWritten(
      arena.link(clause, core_.dims().grab, Posward, testCopies->installed));
  zigzag::expectWritten(
      arena.link(clause, core_.dims().spin, Posward, bodyCopies->installed));
  stampClauseOwner(clause);
  zigzag::expectWritten(
      arena.link(zigzag::rankTail(arena, *host, core_.dims().clause),
                 core_.dims().clause, Posward, clause));

  const auto patch = mintPatch(
      *serial, PatchVerb::LearnPlan, label, goal.name, *module, alias,
      std::nullopt, std::array{testCopies->registered, bodyCopies->registered});
  if (!patch) return std::unexpected(patch.error());
  linkPatchClause(arena, core_, binds_.dims.patchClause, *patch, clause);
  return clause;
}

std::expected<CellRef, std::string>
MetaRuntime::learnHandler(const SymbolTarget &event, std::string_view alias,
                          CellRef guard, CellRef body, std::int64_t priority) {
  const auto host = clauseHost(event);
  if (!host) return std::unexpected(host.error());
  const auto module = moduleOf(event);
  if (!module) return std::unexpected(module.error());
  if (const auto ok = learnGate(guard, true, "guard"); !ok)
    return std::unexpected(ok.error());
  if (const auto ok = learnGate(body, false, "body"); !ok)
    return std::unexpected(ok.error());

  const auto guardCopies = learnCopies(guard);
  if (!guardCopies) return std::unexpected(guardCopies.error());
  const auto bodyCopies = learnCopies(body);
  if (!bodyCopies) return std::unexpected(bodyCopies.error());
  if (const auto ok = registerHead(guardCopies->registered); !ok)
    return std::unexpected(ok.error());
  if (const auto ok = registerHead(bodyCopies->registered); !ok)
    return std::unexpected(ok.error());

  auto &arena       = core_.arena();
  const auto serial = nextSerial();
  if (!serial) return std::unexpected(serial.error());
  const auto label = patchLabel(*serial);

  // Additive: learn_handler carries no alias dedupe — a second
  // same-alias clause appends under its own patch:<n>.
  const auto clause    = arena.makeCell();
  const auto labelCell = arena.makeCell(label);
  zigzag::expectWritten(
      arena.link(clause, core_.dims().name, Posward, labelCell));
  markApparatus(labelCell);
  zigzag::expectWritten(
      arena.link(clause, core_.dims().grab, Posward, guardCopies->installed));
  zigzag::expectWritten(
      arena.link(clause, core_.dims().spin, Posward, bodyCopies->installed));
  if (const auto rec = varsRecord(clause, "priority", /*mint=*/true))
    zigzag::expectWritten(arena.link(*rec, core_.dims().values, Posward,
                                     arena.makeScalarCell(priority)));
  stampClauseOwner(clause);
  zigzag::expectWritten(
      arena.link(zigzag::rankTail(arena, *host, core_.dims().clause),
                 core_.dims().clause, Posward, clause));

  const auto patch = mintPatch(
      *serial, PatchVerb::LearnHandler, label, event.name, *module, alias,
      priority, std::array{guardCopies->registered, bodyCopies->registered});
  if (!patch) return std::unexpected(patch.error());
  linkPatchClause(arena, core_, binds_.dims.patchClause, *patch, clause);
  return clause;
}

MetaRuntime::MetaMutation MetaRuntime::learnWhere(CellRef clause,
                                                  CellRef test) {
  auto &arena = core_.arena();
  if (const auto ok = learnGate(test, true, "test"); !ok) return ok;
  if (const auto ok = matchAttach(clause, core_.dims().grab, test, "test"); !ok)
    return ok;

  const auto copies = learnCopies(test);
  if (!copies) return std::unexpected(copies.error());
  if (const auto ok = registerHead(copies->registered); !ok) return ok;

  const auto serial = nextSerial();
  if (!serial) return std::unexpected(serial.error());
  const auto prior = priorAttachHead(clause, core_.dims().grab);
  zigzag::expectWritten(
      arena.link(clause, core_.dims().grab, Posward, copies->installed));
  std::vector<CellRef> heads{copies->registered};
  if (prior) heads.push_back(*prior);
  const auto patch =
      mintPatch(*serial, PatchVerb::LearnWhere, labelOf(clause).value_or(""),
                std::nullopt, std::nullopt, std::nullopt, std::nullopt, heads);
  if (!patch) return std::unexpected(patch.error());
  linkPatchTarget(*patch, clause);
  return {};
}

MetaRuntime::MetaMutation MetaRuntime::learnBody(CellRef clause, CellRef body) {
  auto &arena = core_.arena();
  if (const auto ok = learnGate(body, false, "body"); !ok) return ok;
  if (const auto ok = matchAttach(clause, core_.dims().spin, body, "body"); !ok)
    return ok;

  const auto copies = learnCopies(body);
  if (!copies) return std::unexpected(copies.error());
  if (const auto ok = registerHead(copies->registered); !ok) return ok;

  const auto serial = nextSerial();
  if (!serial) return std::unexpected(serial.error());
  const auto prior = priorAttachHead(clause, core_.dims().spin);
  zigzag::expectWritten(
      arena.link(clause, core_.dims().spin, Posward, copies->installed));
  std::vector<CellRef> heads{copies->registered};
  if (prior) heads.push_back(*prior);
  const auto patch =
      mintPatch(*serial, PatchVerb::LearnBody, labelOf(clause).value_or(""),
                std::nullopt, std::nullopt, std::nullopt, std::nullopt, heads);
  if (!patch) return std::unexpected(patch.error());
  linkPatchTarget(*patch, clause);
  return {};
}

std::expected<CellRef, std::string>
MetaRuntime::learnMethod(const SymbolTarget &owner, std::string_view name,
                         CellRef code) {
  const auto resolved = moduleOf(owner);
  if (!resolved)
    return std::unexpected(std::format("graft owner: {}", resolved.error()));
  const auto module    = *resolved;
  const auto agentName = owner.name;
  if (const auto ok = learnGate(code, false, "code"); !ok)
    return std::unexpected(ok.error());

  const auto copies = learnCopies(code);
  if (!copies) return std::unexpected(copies.error());
  if (const auto ok = registerHead(copies->registered); !ok)
    return std::unexpected(ok.error());

  auto &arena          = core_.arena();
  const auto qualified = std::format("{}.{}", agentName, name);
  const auto decl      = declDim();
  for (const auto symbol : zigzag::rankAfter(arena, module, decl))
    if (arena.textOf(symbol) == qualified) {
      unlinkRank(symbol, decl);
      break;
    }
  const auto symbol = arena.makeCell(qualified);
  zigzag::expectWritten(
      arena.link(symbol, core_.dims().values, Posward, copies->installed));
  zigzag::expectWritten(
      arena.link(zigzag::rankTail(arena, module, decl), decl, Posward, symbol));

  // The record's target is the symbol's own dotted name; its module is the
  // patch's `d.target-module` reference, so replay never joins or splits.
  const auto serial = nextSerial();
  if (!serial) return std::unexpected(serial.error());
  const auto patch = mintPatch(*serial, PatchVerb::LearnMethod, qualified,
                               std::nullopt, module, std::nullopt, std::nullopt,
                               std::array{copies->registered});
  if (!patch) return std::unexpected(patch.error());
  linkReference(arena, core_, binds_.dims.patchSymbol, *patch, symbol);
  return symbol;
}

MetaRuntime::MetaMutation MetaRuntime::undoPatch(CellRef patch) {
  auto &arena      = core_.arena();
  const auto verb  = patchVerb(patch);
  const auto heads = patchHeads(patch);

  const auto dropDead = [&](std::string_view why) -> MetaMutation {
    // A patch whose install can no longer be resolved is dead — drop
    // it and leave a ConditionFault-shaped fault record on the agent,
    // the way a dropped d.patch names its own failure.
    unlinkRank(patch, binds_.dims.patch);
    markFaulted(patch, why);
    // The unlink commits under regenesisCycle's Clears policy; the unlearn
    // tombstone still matters — the clause this patch installed, on an older
    // lineage folded without clears, would otherwise come back live.
    markUnlearned(patch);
    return std::unexpected(
        std::format("unlearn: dead patch dropped — {}", why));
  };

  if (!verb) {
    return dropDead("patch carries no replayable verb");
  } else if (*verb == PatchVerb::LearnPlan ||
             *verb == PatchVerb::LearnHandler) {
    const auto clause = patchClause(arena, patch, binds_.dims.patchClause);
    if (!clause || !liveClause(*clause))
      return dropDead("the learned clause no longer resolves");
    unlinkRank(*clause, core_.dims().clause);
  } else if (*verb == PatchVerb::LearnMethod) {
    const auto symbol = referenceOf(arena, patch, binds_.dims.patchSymbol);
    if (!symbol || !arena.contains(*symbol) || symbolRetired(*symbol) ||
        !arena.linked(*symbol, declDim(), Negward).has_value())
      return dropDead("the learned symbol no longer resolves");
    unlinkRank(*symbol, declDim());
  } else if (*verb == PatchVerb::LearnWhere || *verb == PatchVerb::LearnBody) {
    const auto clause = patchTargetClause(patch);
    if (!clause) return dropDead("the patched clause no longer resolves");
    const auto dim =
        *verb == PatchVerb::LearnWhere ? core_.dims().grab : core_.dims().spin;
    if (heads.size() > 1) {
      // A recorded prior: re-point through a fresh reify of the named
      // registered head — a closed copy is safe to link state-side.
      // The prior is a cell: a head that left d.code is a fault, never a
      // same-labelled stand-in from the program image.
      if (!codeRegistered(heads[1]))
        return dropDead("the recorded prior head is no longer on d.code");
      auto copy = reify(heads[1]);
      if (!copy) return std::unexpected(copy.error());
      zigzag::expectWritten(arena.link(*clause, dim, Posward, *copy));
    } else {
      // Program-original attachment: never recorded, never restored
      // through a state→program link — detach and let genesis's image
      // replay put the original back.
      zigzag::expectWritten(arena.unlink(*clause, dim, Posward));
    }
  } else {
    return dropDead("patch carries no replayable verb");
  }

  // The patch drops; every head it recorded — installs and prior heads
  // alike — loses one namer, and a registration no surviving patch still
  // names drops with it (a where/body chain's prior head rides exactly for
  // this undo, so it counts as a namer too). Heads compare by cell.
  const auto survivors =
      collect(zigzag::rankAfter(arena, binds_.agentCell, binds_.dims.patch));
  const auto stillNamed = [&](CellRef head) {
    return std::ranges::any_of(survivors, [&](CellRef other) {
      return other != patch && std::ranges::contains(patchHeads(other), head);
    });
  };
  unlinkRank(patch, binds_.dims.patch);
  for (const auto head : heads)
    if (!stillNamed(head) && codeRegistered(head))
      unlinkRank(head, binds_.dims.code);

  // regenesisCycle's commitShadowed policy (Clears on state-side shadows)
  // now commits the unlinks above durably; the tombstone still retires the
  // names that must stay dead — for lineages folded before the clears, and
  // as the replay-time belt-and-suspenders: the patch's own cell (genesis's
  // tombstone arm skips its replay, and the clause or symbol it installed
  // is retired through the same cell). A where/body unlearn keeps its clause
  // live — only the patch tombstone lands for it.
  markUnlearned(patch);
  return {};
}

MetaRuntime::MetaMutation MetaRuntime::unlearn(CellRef clauseOrSymbol) {
  auto &arena = core_.arena();
  if (!arena.contains(clauseOrSymbol))
    return std::unexpected("unlearn: operand is not an arena cell");
  // A d.patch record rides the same rank it would undo — refuse it by
  // its backlink before any name resolution.
  if (arena.linked(clauseOrSymbol, binds_.dims.patch, Negward).has_value())
    return std::unexpected(
        "unlearn: a d.patch record is not a learnable attachment");

  // The operand names the patch by cell: the clause or symbol a patch
  // installed, or the clause a where/body patch re-attached — never a
  // label, since a learned clause and symbol are re-minted at each genesis.
  const auto rank =
      collect(zigzag::rankAfter(arena, binds_.agentCell, binds_.dims.patch));
  for (const auto patch : rank | std::views::reverse)
    if (patchConcerns(patch, clauseOrSymbol)) return undoPatch(patch);
  return std::unexpected(
      "unlearn: no d.patch record concerns the operand cell");
}

MetaRuntime::MetaMutation MetaRuntime::setWeight(CellRef cell, double weight) {
  auto &arena = core_.arena();
  if (!arena.contains(cell))
    return std::unexpected("set_weight: operand is not an arena cell");
  // Junction arm: the cell's own +d.weight edge takes a fresh scalar —
  // mint-and-repoint, never an in-place write, so a shared scalar is
  // never mutated under a reader.
  if (arena.linked(cell, binds_.dims.weight, Posward).has_value()) {
    zigzag::expectWritten(arena.link(cell, binds_.dims.weight, Posward,
                                     arena.makeScalarCell(weight)));
    return {};
  }
  // Clause arm: the agent's keyed d.vars record — minted on first
  // write, keyed by the clause's +d.name verbatim.
  if (const auto label = labelOf(cell)) {
    const auto record = varsRecord(binds_.agentCell, *label, /*mint=*/true);
    if (!record)
      return std::unexpected(
          "set_weight: could not mint the agent's d.vars record");
    zigzag::expectWritten(arena.link(*record, core_.dims().values, Posward,
                                     arena.makeScalarCell(weight)));
    return {};
  }
  return std::unexpected(
      "set_weight: a name-less clause carries no weight channel — it "
      "has neither +d.weight nor +d.name");
}

std::expected<CellRef, std::string>
MetaRuntime::sproutSynapse(std::string_view from, std::string_view to,
                           double weight) {
  auto &arena         = core_.arena();
  const auto junction = arena.makeCell();
  zigzag::expectWritten(arena.link(junction, binds_.dims.weight, Posward,
                                   arena.makeScalarCell(weight)));
  if (const auto rec = varsRecord(junction, "from", /*mint=*/true))
    zigzag::expectWritten(
        arena.link(*rec, core_.dims().values, Posward, arena.makeCell(from)));
  if (const auto rec = varsRecord(junction, "to", /*mint=*/true))
    zigzag::expectWritten(
        arena.link(*rec, core_.dims().values, Posward, arena.makeCell(to)));
  zigzag::expectWritten(
      arena.link(zigzag::rankTail(arena, binds_.agentCell, binds_.dims.synapse),
                 binds_.dims.synapse, Posward, junction));
  return junction;
}

namespace {

thread_local const std::set<std::string, std::less<>> *g_batchLabels = nullptr;

struct ScopedBatchLabels {
  const std::set<std::string, std::less<>> *prev;
  explicit ScopedBatchLabels(const std::set<std::string, std::less<>> *labels)
      : prev(g_batchLabels) {
    g_batchLabels = labels;
  }
  ~ScopedBatchLabels() { g_batchLabels = prev; }
};

} // namespace

MetaClosedReport MetaRuntime::verifyClosed(CellRef head) const {
  auto &arena = core_.arena();
  MetaClosedReport report;
  const auto fail = [&](std::string detail) {
    report.closed = false;
    report.detail = std::move(detail);
    return report;
  };

  // The recipe-covered internal set: the positions members name as covered
  // cells — literals, tuple endpoints, capture slots — plus the head.
  // Ref-records whose marked cell resolves inside it are internal by
  // construction. Covered positions are persistent *or* ephemeral — an
  // image-resident fragment's members name image-side cells — so ephemerality
  // cannot discriminate; the lone non-position is the `±1` direction flag.
  std::set<CellRef> internal{head};
  std::map<CellRef, CellRef> captureFor;
  for (const auto member :
       stepChain(arena, head, binds_.dims.recipe, core_.dims().step)) {
    core_.arena().consumeWork();
    if (const auto slot = arena.linked(member, binds_.dims.refFor, Posward))
      captureFor[*slot] = member;
    // Every member value is a covered position — persistent or ephemeral
    // alike (an image-resident fragment's members name image-side cells) —
    // except the link-tuple direction flag, the lone member storing ±1.
    if (const auto target = arena.handleTarget(member))
      internal.insert(*target);
    else if (const auto pos = arena.asInt64(member))
      if (*pos != 1 && *pos != -1) internal.insert(static_cast<CellRef>(*pos));
  }

  const auto program     = programCells();
  const auto programSide = [&](CellRef cell) {
    return imageRef(cell) || program.contains(cell);
  };

  // A run/call name-record's rebind class: a record carrying a
  // `d.target-module` reference re-resolves through module→symbol→+d.values;
  // every other label through code_named. A resolved head (or a call
  // record's op) is fine; a run record landing head-less is fail-forever;
  // unresolved is fail-until-resume — the emission-fixed slot only genesis
  // fills.
  const auto rebindClass = [&](CellRef record, std::string_view name,
                               std::string_view role) -> std::string {
    std::optional<CellRef> target;
    if (const auto module =
            referenceOf(arena, record, binds_.dims.targetModule))
      if (const auto symbol = symbolNamed(*module, name))
        target = arena.linked(*symbol, core_.dims().values, Posward);
    if (target && arena.contains(*target)) {
      const bool isHead =
          arena.linked(*target, binds_.dims.entry, Posward).has_value();
      if (role == "run" && !isHead)
        return std::format(
            "run-role record '{}' resolves head-less — fail-forever", name);
      return {};
    }
    for (const auto h : zigzag::rankAfter(arena, binds_.agentCell,
                                          binds_.dims.kindRegistered)) {
      if (labelOf(h).value_or("") == name) return {};
    }
    if (codeNamed(name).has_value()) return {};
    if (g_batchLabels && g_batchLabels->contains(name)) return {};
    return std::format("{}-role record '{}' unresolved — "
                       "fail-until-resume",
                       role, name);
  };

  for (const auto record :
       stepChain(arena, head, binds_.dims.refs, core_.dims().step)) {
    core_.arena().consumeWork();
    const auto marked   = arena.linked(record, binds_.dims.ref, Posward);
    const auto nameCell = arena.linked(record, core_.dims().name, Posward);
    if (nameCell) {
      // NAME-record: resolved by name at genesis. Only run/call-role
      // records classify a refusal future — an ordinary name-record
      // always rebinds verbatim.
      const auto roleCell = arena.linked(record, core_.dims().grab, Posward);
      const auto role     = roleCell ? arena.textOf(*roleCell) : std::string{};
      if (role == "run" || role == "call") {
        const auto kind = rebindClass(record, arena.textOf(*nameCell), role);
        if (!kind.empty()) {
          if (kind.ends_with("fail-forever"))
            return fail(std::format("closed violation: {}", kind));
          report.notes.push_back(kind);
        }
      }
      continue;
    }
    if (!marked || !arena.contains(*marked))
      return fail("closed: +d.refs record has no +d.ref cell");
    const auto referent = referentOf(arena, *marked);
    const auto pos =
        referent
            ? std::optional<std::int64_t>{static_cast<std::int64_t>(*referent)}
            : arena.asInt64(*marked);
    if (pos && internal.contains(static_cast<CellRef>(*pos))) continue;
    // A slot's int64 is the referent; the paired ref-capture record
    // classifies dim and cap$N endpoints.
    const auto member = captureFor.find(*marked);
    if (member != captureFor.end()) {
      if (arena.linked(member->second, core_.dims().name, Posward).has_value())
        continue; // dimension referent — re-resolves by name
      if (const auto binding =
              arena.linked(member->second, core_.dims().values, Posward)) {
        if (programSide(*binding))
          return fail(std::format(
              "closed violation: cap$N capture binds program-side cell {}",
              static_cast<std::uint64_t>(*binding)));
        continue;
      }
    } else {
      // `marked` is a recipe member cell, not a ref-slot: a dim anchor
      // re-resolves by name through its own `+d.name`, and a bare `±1`
      // direction flag is a field value, not a referent — neither is an
      // outbound edge.
      if (arena.linked(*marked, core_.dims().name, Posward).has_value())
        continue;
      if (pos && (*pos == 1 || *pos == -1)) continue;
    }
    if (!pos) {
      // An unwritten ref-record slot carries no referent to smuggle —
      // the emission-fixed unwritten-slot arm rides verbatim.
      report.notes.push_back(
          "ref-record slot carries no referent — emission-fixed "
          "unwritten slot");
      continue;
    }
    if (programSide(static_cast<CellRef>(*pos)))
      return fail(std::format(
          "closed violation: outbound edge to program-side cell {} lacks "
          "name-resolution",
          *pos));
  }
  report.closed = true;
  return report;
}

bool MetaRuntime::kindRegistered(CellRef head) const {
  if (!zigzag::present(head) || !zigzag::present(binds_.dims.kindRegistered))
    return false;
  for (const auto cell : zigzag::rankAfter(arena(), binds_.agentCell,
                                           binds_.dims.kindRegistered)) {
    if (cell == head) return true;
  }
  return false;
}

std::string_view MetaRuntime::registration(CellRef head) const {
  if (kindRegistered(head)) return "committed";
  if (arena().contains(head) &&
      arena().linked(head, binds_.dims.entry, Posward).has_value() &&
      imageRef(head)) {
    return "committed";
  }
  if (zigzag::present(binds_.dims.pendingReg)) {
    for (const auto req :
         zigzag::rankAfter(arena(), binds_.agentCell, binds_.dims.pendingReg)) {
      if (arena().asInt64(req) == static_cast<std::int64_t>(head)) {
        return "pending";
      }
    }
  }
  return "absent";
}

std::optional<CellRef> MetaRuntime::dimNamed(std::string_view name) const {
  return core_.findDimension(name);
}

std::optional<CellRef> MetaRuntime::asBody(CellRef head) const {
  if (const auto shape = headShape(head, /*pureRequired=*/false, "as_body");
      !shape) {
    return std::nullopt;
  }
  const auto sig = signatureOf(head);
  if (!sig.descriptor || !sig.params.empty() || sig.resultType != "()") {
    return std::nullopt;
  }
  return head;
}

std::optional<CellRef> MetaRuntime::varOf(CellRef owner,
                                          std::string_view key) const {
  if (!arena().contains(owner)) return std::nullopt;
  const auto rec = varsRecord(owner, key, /*mint=*/false);
  if (!rec) return std::nullopt;
  return arena().linked(*rec, core_.dims().values, Posward);
}

std::optional<CellRef> MetaRuntime::grabOf(CellRef cell) const {
  if (!arena().contains(cell)) return std::nullopt;
  return arena().linked(cell, core_.dims().grab, Posward);
}

std::optional<CellRef> MetaRuntime::stepOf(CellRef cell) const {
  if (!arena().contains(cell)) return std::nullopt;
  return arena().linked(cell, core_.dims().step, Posward);
}

std::optional<CellRef> MetaRuntime::valuesOf(CellRef cell) const {
  if (!arena().contains(cell)) return std::nullopt;
  return arena().linked(cell, core_.dims().values, Posward);
}

bool MetaRuntime::setValues(CellRef cell, CellRef val) {
  if (!arena().contains(cell) || !arena().contains(val)) return false;
  if (const auto oldVal = arena().linked(cell, core_.dims().values, Posward)) {
    zigzag::expectWritten(arena().unlink(cell, core_.dims().values, Posward));
  }
  return arena().link(cell, core_.dims().values, Posward, val).has_value();
}

bool MetaRuntime::setVar(CellRef owner, std::string_view key, CellRef val) {
  if (!arena().contains(owner) || !arena().contains(val)) return false;
  const auto rec = varsRecord(owner, key, /*mint=*/true);
  if (!rec) return false;
  if (const auto oldVal = arena().linked(*rec, core_.dims().values, Posward)) {
    zigzag::expectWritten(arena().unlink(*rec, core_.dims().values, Posward));
  }
  return arena().link(*rec, core_.dims().values, Posward, val).has_value();
}

std::optional<CellRef> MetaRuntime::linkOf(CellRef cell,
                                           std::string_view dim) const {
  const auto d = dimNamed(dim);
  if (!d || !arena().contains(cell)) return std::nullopt;
  return arena().linked(cell, *d, Posward);
}

std::vector<CellRef> MetaRuntime::linksOf(CellRef cell,
                                          std::string_view dim) const {
  std::vector<CellRef> out;
  const auto d = dimNamed(dim);
  if (!d || !arena().contains(cell)) return out;
  for (const auto member : zigzag::rankAfter(arena(), cell, *d))
    out.push_back(member);
  return out;
}

CellRef MetaRuntime::linkOr(CellRef cell, std::string_view dim,
                            CellRef fallback) const {
  if (const auto l = linkOf(cell, dim)) return *l;
  return arena().contains(fallback) ? fallback : core_.noneCell();
}

bool MetaRuntime::setLink(CellRef cell, std::string_view dim, CellRef val) {
  const auto d = dimNamed(dim);
  if (!d || !arena().contains(cell) || !arena().contains(val)) return false;
  return arena().link(cell, *d, Posward, val).has_value();
}

bool MetaRuntime::appendLink(CellRef cell, std::string_view dim, CellRef val) {
  const auto d = dimNamed(dim);
  if (!d || !arena().contains(cell) || !arena().contains(val)) return false;
  return arena()
      .link(zigzag::rankTail(arena(), cell, *d), *d, Posward, val)
      .has_value();
}

std::optional<CellRef> MetaRuntime::mintOpKind(const std::int64_t kind,
                                               const std::string_view label) {
  // isRegistrableOpcode bounds the persisted kind int; mintOpcode then
  // registers the cell in this VM's opcodeMap_ — required for kinds
  // above the content-decodable ceiling (the scan ops), which a bare
  // scalar cell could never decode back.
  if (!zigzag::vortex::opcodeKindAt(kind).has_value()) return std::nullopt;
  return vm_.mintOpcode(static_cast<OpcodeKind>(kind), label);
}

std::optional<CellRef> MetaRuntime::mintOpNamed(const std::string_view name,
                                                const std::string_view label) {
  // A `#`-prefixed name is a stdlib host call, not an ABI opcode: the
  // VM's Nop arm dispatches `#`-labels to the registered host-op
  // handler, so mint Nop carrying the name as its dispatch label. This
  // lets a single mint_op(name) cover both scalar opcodes and host
  // calls; an explicit label arg keeps its own meaning and is not
  // overridden by the `#` convention.
  if (name.starts_with("#") && label.empty())
    return mintOpKind(static_cast<std::int64_t>(OpcodeKind::Nop), name);
  for (const auto &row : zigzag::vortex::opcodeTable)
    if (row.identifier == name)
      return mintOpKind(static_cast<std::int64_t>(row.kind), label);
  return std::nullopt;
}

bool MetaRuntime::bindOpInput(const CellRef op, const CellRef operand) {
  if (!arena().contains(op) || !arena().contains(operand)) return false;
  // A control op's target is the instruction itself. A program that made
  // a cell from the instruction hands in a reference cell, so the target
  // binds what it names (Scan ops end on their failure target too).
  const auto kind = arena().asInt64(op).and_then(
      [](std::int64_t k) { return zigzag::vortex::opcodeKindAt(k); });
  if (kind) {
    const auto target = zigzag::vortex::controlTargetOf(*kind);
    const bool scan =
        zigzag::vortex::opcodeInfo(*kind).identifier.starts_with("Scan");
    if ((target && !target->viaReference) || scan) {
      if (const auto named = arena().handleTarget(operand);
          named && arena().contains(*named) && vm_.hasOpcodeKind(*named)) {
        core_.bindInput(op, *named);
        return true;
      }
    }
    // The VM reads a dimension, the head a run goes to, a shape handle and
    // RunCall's argument rank as cells, never through a value: a program
    // that made a cell from one hands in a reference cell, so the slot
    // binds what it names, as a control target does.
    const auto slot     = core_.inputsOf(op).size();
    const auto &info    = zigzag::vortex::opcodeInfo(*kind);
    const bool cellSlot = std::ranges::contains(info.dimensionOperands, slot) ||
                          info.headOperand == slot ||
                          info.handleOperand == slot ||
                          (*kind == OpcodeKind::RunCall && slot == 3);
    if (cellSlot)
      if (const auto named = arena().handleTarget(operand);
          named && arena().contains(*named)) {
        core_.bindInput(op, *named);
        return true;
      }
  }
  core_.bindInput(op, operand);
  return true;
}

bool MetaRuntime::bindOpOutput(const CellRef op, const CellRef target) {
  if (!arena().contains(op) || !arena().contains(target)) return false;
  core_.bindOutput(op, target);
  return true;
}

std::expected<std::vector<CellRef>, std::string>
MetaRuntime::collectCoveredOps(CellRef head) const {
  auto &arena      = core_.arena();
  const auto &dims = core_.dims();

  if (const auto descriptor = arena.linked(head, dims.values, Posward);
      descriptor && arena.contains(*descriptor)) {
    for (const auto param : parameterCells(*descriptor)) {
      if (core_.hasPipeline(param))
        return std::unexpected(
            "collectCoveredOps: parameter pipelines are out of v1 scope");
    }
  }

  const auto entry = arena.linked(head, binds_.dims.entry, Posward);
  if (!entry || !arena.contains(*entry))
    return std::unexpected("collectCoveredOps: head carries no entry");

  std::set<CellRef> coveredCells{head};
  for (const auto member :
       stepChain(arena, head, binds_.dims.recipe, dims.step)) {
    // A member naming a cell is a reference cell, or a bare position as the
    // image-resident recipes carry; the lone ±1 is a tuple's direction.
    std::optional<CellRef> named = arena.handleTarget(member);
    if (!named)
      if (const auto pos = arena.asInt64(member);
          pos && *pos != 1 && *pos != -1)
        named = static_cast<CellRef>(*pos);
    if (named) {
      const auto cell = *named;
      {
        coveredCells.insert(cell);
        if (arena.contains(cell) && isOpCell(cell)) {
          if (const auto opOrd = arena.asInt64(cell)) {
            if (!zigzag::vortex::opcodeKindAt(*opOrd).has_value()) {
              return std::unexpected(std::format(
                  "collectCoveredOps: invalid registrable opcode {}", *opOrd));
            }
          }
        }
      }
    }
  }

  for (const auto record :
       stepChain(arena, head, binds_.dims.refs, dims.step)) {
    if (const auto marked = arena.linked(record, binds_.dims.ref, Posward)) {
      coveredCells.insert(*marked);
      if (const auto named = arena.handleTarget(*marked))
        coveredCells.insert(*named);
    }
  }

  std::set<CellRef> reachableOps;
  std::deque<CellRef> frontier;

  const auto enqueue = [&](CellRef op) {
    if (arena.contains(op) && isOpCell(op)) {
      if (reachableOps.insert(op).second) {
        frontier.push_back(op);
      }
    }
  };

  enqueue(*entry);

  while (!frontier.empty()) {
    const auto op = frontier.front();
    frontier.pop_front();

    if (reachableOps.size() > binds_.limits.maxRegisterOps) {
      return std::unexpected(
          "collectCoveredOps: op count exceeds max_register_ops");
    }

    if (const auto next = arena.linked(op, dims.spin, Posward)) {
      enqueue(*next);
    }

    const auto ordinal = arena.asInt64(op);
    if (!ordinal) continue;

    const auto inCells = core_.inputsOf(op);
    const auto target  = [&](std::size_t index) -> std::optional<CellRef> {
      if (index >= inCells.size()) return std::nullopt;
      const CellRef firstHop = inCells[index];
      if (vm_.hasOpcodeKind(firstHop) ||
          arena.linked(firstHop, dims.spin, Posward).has_value() ||
          arena.linked(firstHop, dims.grab, Posward).has_value()) {
        return firstHop;
      }
      if (const auto val = arena.asInt64(firstHop)) {
        const CellRef twoHop = static_cast<CellRef>(*val);
        if (arena.contains(twoHop) &&
            !arena.linked(firstHop, dims.spin, Posward).has_value()) {
          if (isOpCell(twoHop)) return twoHop;
          if (const auto val2 = arena.asInt64(twoHop)) {
            const CellRef threeHop = static_cast<CellRef>(*val2);
            if (arena.contains(threeHop) && isOpCell(threeHop) &&
                !arena.linked(twoHop, dims.spin, Posward).has_value()) {
              return threeHop;
            }
          }
        }
      }
      return firstHop;
    };

    switch (static_cast<OpcodeKind>(*ordinal)) {
    case OpcodeKind::Jump:
    case OpcodeKind::Choice:
      if (const auto t = target(0)) enqueue(*t);
      break;
    case OpcodeKind::Call:
      if (const auto t = target(0)) {
        if (coveredCells.contains(*t)) enqueue(*t);
      }
      break;
    case OpcodeKind::Branch:
      if (const auto t = target(1)) enqueue(*t);
      break;
    case OpcodeKind::RunCall:
      if (const auto t = target(2)) enqueue(*t);
      break;
    case OpcodeKind::RunResume:
      if (const auto t = target(1)) enqueue(*t);
      break;
    case OpcodeKind::ScanTab:
    case OpcodeKind::ScanMove:
    case OpcodeKind::ScanMatch:
    case OpcodeKind::ScanMany:
    case OpcodeKind::ScanUpto:
    case OpcodeKind::ScanAny:
    case OpcodeKind::ScanFind:
      if (const auto t = target(1)) enqueue(*t);
      break;
    case OpcodeKind::ScanPos:
      if (const auto t = target(inCells.size() - 1)) enqueue(*t);
      break;
    case OpcodeKind::ScanSubject:
      if (const auto t = target(0)) enqueue(*t);
      break;
    default:
      break;
    }
  }

  for (const auto op : reachableOps) {
    if (!coveredCells.contains(op)) {
      return std::unexpected(std::format(
          "collectCoveredOps: reachable op {} not covered in recipe/refs",
          static_cast<std::uint64_t>(op)));
    }
  }

  return std::vector<CellRef>(reachableOps.begin(), reachableOps.end());
}

std::expected<CellRef, std::string>
MetaRuntime::registerCode(CellRef head, const bool compiled) {
  const auto reg = registration(head);
  if (reg == "committed" || reg == "pending") {
    return head;
  }

  if (const auto shape = headShape(head, /*pureRequired=*/false, "register");
      !shape) {
    if (arena().contains(head) && !imageRef(head)) {
      if (const auto rec = varsRecord(head, "$validate_error", /*mint=*/true)) {
        zigzag::expectWritten(arena().link(*rec, core_.dims().values, Posward,
                                           arena().makeCell(shape.error())));
      }
    }
    return std::unexpected(shape.error());
  }

  const auto entry = arena().linked(head, binds_.dims.entry, Posward);
  if (!entry) return std::unexpected("register: missing entry");
  const auto sig = signatureOf(head);
  const auto val = validate(
      head,
      {.runReachable = true, .expectPure = sig.pure, .compiled = compiled});
  if (!val.ok) {
    if (arena().contains(head) && !imageRef(head)) {
      if (const auto rec = varsRecord(head, "$validate_error", /*mint=*/true)) {
        zigzag::expectWritten(arena().link(*rec, core_.dims().values, Posward,
                                           arena().makeCell(val.detail)));
      }
    }
    return std::unexpected(val.detail);
  }

  const auto ops = collectCoveredOps(head);
  if (!ops) {
    if (arena().contains(head) && !imageRef(head)) {
      if (const auto rec = varsRecord(head, "$validate_error", /*mint=*/true)) {
        zigzag::expectWritten(arena().link(*rec, core_.dims().values, Posward,
                                           arena().makeCell(ops.error())));
      }
    }
    return std::unexpected(ops.error());
  }

  const auto closed = verifyClosed(head);
  if (!closed.closed) {
    if (arena().contains(head) && !imageRef(head)) {
      if (const auto rec = varsRecord(head, "$validate_error", /*mint=*/true)) {
        zigzag::expectWritten(arena().link(*rec, core_.dims().values, Posward,
                                           arena().makeCell(closed.detail)));
      }
    }
    return std::unexpected(closed.detail);
  }

  if (arena().outstandingMarks() > 0 || vm_.scopedDepth() > 0) {
    std::size_t pendingCount = 0;
    if (zigzag::present(binds_.dims.pendingReg)) {
      for (const auto _ : zigzag::rankAfter(arena(), binds_.agentCell,
                                            binds_.dims.pendingReg)) {
        (void)_;
        ++pendingCount;
      }
    }
    if (pendingCount >= binds_.limits.maxPendingRegisters) {
      return std::unexpected("register: pending register queue exceeds limit");
    }
    const auto req = arena().makeScalarCell(static_cast<std::int64_t>(head));
    zigzag::expectWritten(arena().link(
        zigzag::rankTail(arena(), binds_.agentCell, binds_.dims.pendingReg),
        binds_.dims.pendingReg, Posward, req));
    return head;
  }

  std::size_t committedCount = 0;
  if (zigzag::present(binds_.dims.kindRegistered)) {
    for (const auto _ : zigzag::rankAfter(arena(), binds_.agentCell,
                                          binds_.dims.kindRegistered)) {
      (void)_;
      ++committedCount;
    }
  }
  if (committedCount >= binds_.limits.maxRegisteredHeads) {
    return std::unexpected("register: registered heads count exceeds limit");
  }

  for (const auto op : *ops) {
    if (const auto ord = arena().asInt64(op)) {
      vm_.setOpcodeKind(op, static_cast<OpcodeKind>(*ord));
    }
  }

  if (zigzag::present(binds_.dims.kindRegistered) && !kindRegistered(head)) {
    zigzag::expectWritten(arena().link(
        zigzag::rankTail(arena(), binds_.agentCell, binds_.dims.kindRegistered),
        binds_.dims.kindRegistered, Posward, head));
  }
  if (!codeRegistered(head)) {
    (void)registerHead(head);
  }

  return head;
}

void MetaRuntime::giveToModule(const CellRef head) {
  for (const auto dim : {binds_.dims.kindRegistered, binds_.dims.code})
    if (zigzag::present(dim)) unlinkRank(head, dim);
  if (arena().linked(head, binds_.dims.recipe, Posward))
    zigzag::expectWritten(arena().unlink(head, binds_.dims.recipe, Posward));
}

std::expected<std::vector<CellRef>, std::string>
MetaRuntime::registerAll(std::span<const CellRef> heads) {
  if (heads.empty()) return std::vector<CellRef>{};

  std::set<std::string, std::less<>> batchLabels;
  for (const auto h : heads) {
    if (const auto l = labelOf(h)) {
      batchLabels.insert(*l);
    }
  }

  ScopedBatchLabels scopedLabels(&batchLabels);

  std::vector<std::vector<CellRef>> allCoveredOps;
  allCoveredOps.reserve(heads.size());

  for (const auto h : heads) {
    const auto reg = registration(h);
    if (reg == "committed" || reg == "pending") {
      allCoveredOps.push_back({});
      continue;
    }

    if (const auto shape = headShape(h, /*pureRequired=*/false, "register");
        !shape) {
      if (arena().contains(h) && !imageRef(h)) {
        if (const auto rec = varsRecord(h, "$validate_error", /*mint=*/true)) {
          zigzag::expectWritten(arena().link(*rec, core_.dims().values, Posward,
                                             arena().makeCell(shape.error())));
        }
      }
      return std::unexpected(shape.error());
    }

    const auto entry = arena().linked(h, binds_.dims.entry, Posward);
    if (!entry) return std::unexpected("register_all: missing entry");
    const auto sig = signatureOf(h);
    const auto val =
        validate(*entry, {.runReachable = true, .expectPure = sig.pure});
    if (!val.ok) {
      if (arena().contains(h) && !imageRef(h)) {
        if (const auto rec = varsRecord(h, "$validate_error", /*mint=*/true)) {
          zigzag::expectWritten(arena().link(*rec, core_.dims().values, Posward,
                                             arena().makeCell(val.detail)));
        }
      }
      return std::unexpected(val.detail);
    }

    const auto ops = collectCoveredOps(h);
    if (!ops) {
      if (arena().contains(h) && !imageRef(h)) {
        if (const auto rec = varsRecord(h, "$validate_error", /*mint=*/true)) {
          zigzag::expectWritten(arena().link(*rec, core_.dims().values, Posward,
                                             arena().makeCell(ops.error())));
        }
      }
      return std::unexpected(ops.error());
    }

    const auto closed = verifyClosed(h);
    if (!closed.closed) {
      if (arena().contains(h) && !imageRef(h)) {
        if (const auto rec = varsRecord(h, "$validate_error", /*mint=*/true)) {
          zigzag::expectWritten(arena().link(*rec, core_.dims().values, Posward,
                                             arena().makeCell(closed.detail)));
        }
      }
      return std::unexpected(closed.detail);
    }

    allCoveredOps.push_back(*ops);
  }

  const bool deferred = arena().outstandingMarks() > 0 || vm_.scopedDepth() > 0;
  if (deferred) {
    std::size_t pendingCount = 0;
    if (zigzag::present(binds_.dims.pendingReg)) {
      for (const auto _ : zigzag::rankAfter(arena(), binds_.agentCell,
                                            binds_.dims.pendingReg)) {
        (void)_;
        ++pendingCount;
      }
    }
    if (pendingCount + heads.size() > binds_.limits.maxPendingRegisters) {
      return std::unexpected(
          "register_all: pending register queue exceeds limit");
    }
    for (const auto h : heads) {
      if (registration(h) == "pending" || registration(h) == "committed")
        continue;
      const auto req = arena().makeScalarCell(static_cast<std::int64_t>(h));
      zigzag::expectWritten(arena().link(
          zigzag::rankTail(arena(), binds_.agentCell, binds_.dims.pendingReg),
          binds_.dims.pendingReg, Posward, req));
    }
  } else {
    std::size_t committedCount = 0;
    if (zigzag::present(binds_.dims.kindRegistered)) {
      for (const auto _ : zigzag::rankAfter(arena(), binds_.agentCell,
                                            binds_.dims.kindRegistered)) {
        (void)_;
        ++committedCount;
      }
    }
    if (committedCount + heads.size() > binds_.limits.maxRegisteredHeads) {
      return std::unexpected(
          "register_all: registered heads count exceeds limit");
    }
    for (std::size_t i = 0; i < heads.size(); ++i) {
      const auto h = heads[i];
      if (registration(h) == "committed") continue;
      for (const auto op : allCoveredOps[i]) {
        if (const auto ord = arena().asInt64(op)) {
          vm_.setOpcodeKind(op, static_cast<OpcodeKind>(*ord));
        }
      }
      if (zigzag::present(binds_.dims.kindRegistered) && !kindRegistered(h)) {
        zigzag::expectWritten(
            arena().link(zigzag::rankTail(arena(), binds_.agentCell,
                                          binds_.dims.kindRegistered),
                         binds_.dims.kindRegistered, Posward, h));
      }
      if (!codeRegistered(h)) {
        (void)registerHead(h);
      }
    }
  }

  return std::vector<CellRef>(heads.begin(), heads.end());
}

std::size_t MetaRuntime::drainPendingRegisters() {
  if (arena().outstandingMarks() != 0 || vm_.scopedDepth() != 0) return 0;
  if (!zigzag::present(binds_.dims.pendingReg)) return 0;

  const auto reqs = collect(
      zigzag::rankAfter(arena(), binds_.agentCell, binds_.dims.pendingReg));
  if (reqs.empty()) return 0;

  std::vector<CellRef> candidates;
  for (const auto req : reqs) {
    if (const auto hPos = arena().asInt64(req)) {
      candidates.push_back(static_cast<CellRef>(*hPos));
    }
    unlinkRank(req, binds_.dims.pendingReg);
  }

  std::set<std::string, std::less<>> batchLabels;
  for (const auto h : candidates) {
    if (const auto l = labelOf(h)) {
      batchLabels.insert(*l);
    }
  }

  ScopedBatchLabels scopedLabels(&batchLabels);

  std::vector<std::pair<CellRef, std::vector<CellRef>>> validCandidates;
  for (const auto h : candidates) {
    const auto label = labelOf(h).value_or("");
    const auto fail  = [&](std::string_view reason) {
      if (const auto rec =
              varsRecord(binds_.agentCell, std::format("fault:{}", label),
                          /*mint=*/true)) {
        zigzag::expectWritten(arena().link(*rec, core_.dims().values, Posward,
                                            arena().makeCell(reason)));
      }
    };

    if (const auto shape = headShape(h, /*pureRequired=*/false, "register");
        !shape) {
      fail(shape.error());
      continue;
    }
    const auto entry = arena().linked(h, binds_.dims.entry, Posward);
    if (!entry) {
      fail("drain: missing entry");
      continue;
    }
    const auto sig = signatureOf(h);
    const auto val =
        validate(*entry, {.runReachable = true, .expectPure = sig.pure});
    if (!val.ok) {
      fail(val.detail);
      continue;
    }
    const auto ops = collectCoveredOps(h);
    if (!ops) {
      fail(ops.error());
      continue;
    }
    const auto closed = verifyClosed(h);
    if (!closed.closed) {
      fail(closed.detail);
      continue;
    }

    validCandidates.emplace_back(h, *ops);
  }

  std::size_t committed = 0;
  for (const auto &[h, ops] : validCandidates) {
    for (const auto op : ops) {
      if (const auto ord = arena().asInt64(op)) {
        vm_.setOpcodeKind(op, static_cast<OpcodeKind>(*ord));
      }
    }
    if (zigzag::present(binds_.dims.kindRegistered) && !kindRegistered(h)) {
      zigzag::expectWritten(
          arena().link(zigzag::rankTail(arena(), binds_.agentCell,
                                        binds_.dims.kindRegistered),
                       binds_.dims.kindRegistered, Posward, h));
    }
    if (!codeRegistered(h)) {
      (void)registerHead(h);
    }
    ++committed;
  }

  return committed;
}

bool MetaRuntime::joinBatch(CellRef batch) {
  auto &arena      = core_.arena();
  const auto &dims = core_.dims();
  if (!arena.contains(batch)) return false;

  const auto firstTuple = arena.linked(batch, dims.grab, Posward);
  if (!firstTuple) return true;

  std::vector<CellRef> tuples = zigzag::rank(arena, *firstTuple, dims.step) |
                                std::ranges::to<std::vector>();

  for (const auto tuple : tuples) {
    core_.arena().consumeWork();
    const auto tupleText = arena.textOf(tuple);
    const auto firstArg  = arena.linked(tuple, dims.grab, Posward);
    if (!firstArg) return false;
    std::vector<CellRef> args = zigzag::rank(arena, *firstArg, dims.step) |
                                std::ranges::to<std::vector>();

    if (tupleText == "write") {
      if (args.size() != 2) return false;
      const auto targetRef = arena.asInt64(args[0]);
      if (!targetRef) return false;
      const CellRef target = static_cast<CellRef>(*targetRef);
      if (!arena.contains(target)) return false;
      if (imageRef(target) || vm_.hasOpcodeKind(target)) return false;

      const auto val = core_.render(args[1]);
      if (!val) return false;
      core_.writeValue(target, 0, std::nullopt, *val);
    } else if (tupleText == "link") {
      if (args.size() != 4) return false;
      const auto fromRef = arena.asInt64(args[0]);
      const auto dimRef  = arena.asInt64(args[1]);
      const auto dirVal  = arena.asInt64(args[2]);
      const auto toRef   = arena.asInt64(args[3]);
      if (!fromRef || !dimRef || !dirVal || !toRef) return false;

      const CellRef from = static_cast<CellRef>(*fromRef);
      const DimRef dim   = static_cast<DimRef>(*dimRef);
      const CellRef to   = static_cast<CellRef>(*toRef);
      if (!arena.contains(from) || !arena.contains(dim) || !arena.contains(to))
        return false;
      if (imageRef(from) || imageRef(to)) return false;

      const auto dir = *dirVal < 0 ? Negward : Posward;
      zigzag::expectWritten(arena.link(from, dim, dir, to));
    } else {
      return false;
    }
  }
  return true;
}

std::optional<CellRef> MetaRuntime::buildFragmentFromSpec(CellRef spec) {
  auto &arena      = core_.arena();
  const auto &dims = core_.dims();
  if (!arena.contains(spec)) return std::nullopt;

  // The spec names its cells by reference cells: an integer is never a
  // cell, so a number in a cell field names nothing.
  const auto referent = [&](CellRef value) -> std::optional<CellRef> {
    const auto target = arena.handleTarget(value);
    if (!target || !arena.contains(*target)) return std::nullopt;
    return target;
  };
  const auto named = [&](std::string_view field) -> std::optional<CellRef> {
    const auto value = varOf(spec, field);
    return value ? referent(*value) : std::nullopt;
  };
  const auto entry = named("entry");
  if (!entry) return std::nullopt;

  FragmentParts parts{.label    = std::string{arena.textOf(spec)},
                      .head     = std::nullopt,
                      .entry    = *entry,
                      .result   = named("result_slot").value_or(*entry),
                      .produced = named("produced_slot").value_or(*entry),
                      .params   = {},
                      .refs     = {},
                      .locals   = {}};
  if (const auto type = varOf(spec, "result_type"))
    parts.resultType = arena.textOf(*type);
  if (const auto pure = varOf(spec, "pure"))
    parts.pure = arena.asInt64(*pure).value_or(0) != 0;
  if (const auto closed = varOf(spec, "closed"))
    parts.closed = arena.asInt64(*closed).value_or(1) != 0;
  if (const auto first = arena.linked(spec, dims.grab, Posward))
    for (const auto param : zigzag::rank(arena, *first, dims.step)) {
      const auto type = arena.linked(param, dims.values, Posward);
      parts.params.push_back(
          {.name = std::string{arena.textOf(param)},
           .type = type ? std::string{arena.textOf(*type)} : "Any"});
    }
  if (const auto first = arena.linked(spec, binds_.dims.refs, Posward))
    for (const auto ref : zigzag::rank(arena, *first, dims.step)) {
      // A spec's ref entry names its cell by reference.
      const auto cell = referent(ref);
      if (!cell) continue;
      const auto text = [&](const DimRef dim) -> std::optional<std::string> {
        const auto at = arena.linked(ref, dim, Posward);
        return at ? std::optional{std::string{arena.textOf(*at)}}
                  : std::nullopt;
      };
      parts.refs.push_back(
          {.cell = *cell, .name = text(dims.name), .role = text(dims.grab)});
    }
  return buildFragment(parts);
}

CellRef MetaRuntime::buildFragment(const FragmentParts &parts) {
  auto &arena      = core_.arena();
  const auto &dims = core_.dims();

  const auto head = parts.head ? *parts.head : arena.makeCell();
  if (!parts.label.empty())
    zigzag::expectWritten(
        arena.link(head, dims.name, Posward, arena.makeCell(parts.label)));
  zigzag::expectWritten(
      arena.link(head, binds_.dims.entry, Posward, parts.entry));

  // The descriptor follows the fragment schema (fragment.hpp): every field
  // record hangs on its own dimension, and the caller-bindable signature is
  // the +d.grab chain.
  const auto fdims      = fragmentRecordDims(core_);
  const auto descriptor = arena.makeCell();
  zigzag::expectWritten(arena.link(head, dims.values, Posward, descriptor));

  struct AppLink {
    CellRef from;
    DimRef dim;
    bool neg;
    CellRef to;
    std::string dimName;
  };
  std::vector<CellRef> apparatusCells{descriptor};
  std::vector<AppLink> appLinks{
      {head, dims.values, false, descriptor, "d.values"}};
  const auto aCell = [&](CellRef cell) {
    apparatusCells.push_back(cell);
    return cell;
  };
  const auto aLink = [&](CellRef from, DimRef dim, CellRef to,
                         std::string_view dimName) {
    zigzag::expectWritten(arena.link(from, dim, Posward, to));
    appLinks.push_back({from, dim, false, to, std::string(dimName)});
  };
  const auto field = [&](DimRef fieldDim, CellRef value,
                         std::string_view dimName) {
    const auto rec = aCell(arena.makeCell());
    aLink(rec, dims.values, value, "d.values");
    aLink(zigzag::rankTail(arena, descriptor, fieldDim), fieldDim, rec,
          dimName);
    return rec;
  };

  const auto resRec =
      field(dims.fragmentResult, parts.result, "d.fragment-result");
  aLink(resRec, dims.name, aCell(arena.makeCell(parts.resultType)), "d.name");
  field(dims.fragmentProduced, parts.produced, "d.fragment-produced");
  field(fdims.pure, aCell(arena.makeScalarCell(parts.pure)),
        fragmentPureDimensionName);
  field(fdims.closed, aCell(arena.makeScalarCell(parts.closed)),
        fragmentClosedDimensionName);
  field(fdims.arity,
        aCell(arena.makeScalarCell(
            static_cast<std::int64_t>(parts.params.size()))),
        fragmentArityDimensionName);

  // What the body reads after a call, for RunCall to keep.
  for (CellRef last = descriptor; const auto local : parts.locals) {
    aLink(last, fdims.locals, local, zigzag::vortex::bodyLocalsDimensionName);
    last = local;
  }

  const auto &params = parts.params;
  for (const auto &param : params) {
    const auto rec = field(fdims.param, aCell(arena.makeCell(param.type)),
                           fragmentParamDimensionName);
    aLink(rec, dims.name, aCell(arena.makeCell(param.name)), "d.name");
  }
  // A member's trailing `$owner` is the executor's to supply, so it stays
  // off the caller-bindable chain.
  const auto bindable = std::span{params}.first(
      params.size() -
      (!params.empty() && params.back().name == "$owner" ? 1 : 0));
  std::optional<CellRef> paramTail;
  for (const auto &param : bindable) {
    const auto cell = aCell(arena.makeCell());
    aLink(cell, dims.name, aCell(arena.makeCell(param.name)), "d.name");
    aLink(cell, dims.values, aCell(arena.makeCell(param.type)), "d.values");
    if (!paramTail)
      aLink(descriptor, dims.grab, cell, "d.grab");
    else
      aLink(*paramTail, dims.step, cell, "d.step");
    paramTail = cell;
  }

  // Recipe members: a member naming a cell is a reference cell, which promote
  // relocates by what it names; a tuple's direction is a number, and its
  // dimension anchor names the dimension with its name beside it.
  std::vector<CellRef> recipeMembers;
  const auto member = [&](CellRef target) {
    const auto m = zigzag::vortex::makeSlot(arena, target);
    recipeMembers.push_back(m);
    return m;
  };
  for (const auto &item : parts.refs) member(item.cell);
  for (const auto c : apparatusCells) member(c);
  const auto addTuple = [&](CellRef from, DimRef dim, bool neg, CellRef to,
                            std::string_view dimName) {
    member(from);
    const auto anchor = member(dim);
    zigzag::expectWritten(
        arena.link(anchor, dims.name, Posward, arena.makeCell(dimName)));
    recipeMembers.push_back(arena.makeScalarCell(std::int64_t{neg ? -1 : 1}));
    member(to);
  };
  addTuple(head, binds_.dims.entry, false, parts.entry, "d.entry");
  for (const auto &al : appLinks)
    addTuple(al.from, al.dim, al.neg, al.to, al.dimName);

  if (!recipeMembers.empty()) {
    zigzag::expectWritten(
        arena.link(head, binds_.dims.recipe, Posward, recipeMembers.front()));
    for (std::size_t i = 1; i < recipeMembers.size(); ++i)
      zigzag::expectWritten(arena.link(recipeMembers[i - 1], dims.step, Posward,
                                       recipeMembers[i]));
  }

  // The refs inventory holds name-records only (label/call/run/dim). A
  // nameless ref is a reference cell and needs no record.
  std::vector<CellRef> refRecords;
  for (const auto &item : parts.refs) {
    if (!item.name) continue;
    const auto rec = arena.makeCell();
    zigzag::expectWritten(arena.link(rec, binds_.dims.ref, Posward, item.cell));
    zigzag::expectWritten(
        arena.link(rec, dims.name, Posward, arena.makeCell(*item.name)));
    if (item.role)
      zigzag::expectWritten(
          arena.link(rec, dims.grab, Posward, arena.makeCell(*item.role)));
    refRecords.push_back(rec);
  }
  if (!refRecords.empty()) {
    zigzag::expectWritten(
        arena.link(head, binds_.dims.refs, Posward, refRecords.front()));
    for (std::size_t i = 1; i < refRecords.size(); ++i)
      zigzag::expectWritten(
          arena.link(refRecords[i - 1], dims.step, Posward, refRecords[i]));
  }

  return head;
}

} // namespace xanadu::vagent
