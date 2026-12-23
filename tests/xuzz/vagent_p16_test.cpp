// Phase-6 P16 checkpoint-ceremony tests (design/vagent-metaprogramming-
// implementation.md :526-575; spec :2163-2179's flag windows). `p16.cpp`'s
// concrete object is driven here the way the mesh's `pumpOne` drives it: flag
// -> publish -> drain, with `regenesisCycle` standing in for the bound
// publish command.
//
// The ceremony no longer re-kinds anything: a reified copy's recipe members
// are reference cells, which promote relocates by what they name, so the
// checkpoint needs no Int64 -> OpHandle window. What is tested is the flag
// state machine, and the acceptance journey: learn_plan -> onFlagged ->
// publish inside onFlaggedTurnEnd (a real promote+rebuild) -> runGenesis ->
// learn_where -> the same again, with exactly one installed clause after each
// resume.
#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <ranges>
#include <string>
#include <vector>

#include "common/xanadu/store.hpp"
#include "common/xanadu/vagent/genesis.hpp"
#include "common/xanadu/vagent/lineage.hpp"
#include "common/xanadu/vagent/meta.hpp"
#include "common/xanadu/vagent/p16.hpp"
#include "common/xanadu/vagent/records.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"
#include "common/xanadu/vortex/worker_context.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"
#include "common/xanadu/zigzag/cell_views.hpp"
#include "common/xanadu/zigzag/dim_vector.hpp"
#include "common/xanadu/zigzag/manifold.hpp"

namespace {

using namespace xanadu::vagent;
using xanadu::MicroversionId;
using xanadu::Store;
using zigzag::ArenaManifold;
using zigzag::CellRef;
using zigzag::DimRef;
using zigzag::noCell;
using zigzag::Posward;
using zigzag::vortex::OpcodeKind;
using zigzag::vortex::WorkerContext;

/// The fixed filing list: the three name arrays, verbatim — the same set
/// the genesis fixture files.
std::vector<std::string_view> filedNames() {
  std::vector<std::string_view> out;
  for (const auto name : kGenesisDimensionNames) out.push_back(name);
  for (const auto name : kMetaDimensionNames) out.push_back(name);
  for (const auto name : kFragmentRecordDimensionNames) out.push_back(name);
  out.push_back(zigzag::vortex::scanDimensionName);
  for (const auto name : kAgentDimensionNames) out.push_back(name);
  return out;
}

/// Store-side authoring, same shape as the genesis fixture's Author.
struct Author {
  Store &store;

  CellRef cell(std::string_view text, MicroversionId &at) {
    at             = store.makeCell(at, text);
    const auto ref = store.cellRefOf(at);
    EXPECT_TRUE(ref.has_value()) << "makeCell produced no cell";
    return ref.value_or(noCell);
  }
  CellRef scalar(std::int64_t value, MicroversionId &at) {
    at             = store.makeScalarCell(at, value);
    const auto ref = store.cellRefOf(at);
    EXPECT_TRUE(ref.has_value()) << "makeScalarCell produced no cell";
    return ref.value_or(noCell);
  }
  CellRef opHandle(std::uint32_t target, MicroversionId &at) {
    at             = store.makeOpHandle(at, target, "");
    const auto ref = store.cellRefOf(at);
    EXPECT_TRUE(ref.has_value()) << "makeOpHandle produced no cell";
    return ref.value_or(noCell);
  }
  void link(CellRef from, DimRef dim, CellRef to, MicroversionId &at) {
    at = store.setLink(at, from, dim, Posward, to);
  }
};

/// A minimal program image: dims filed, program root + stdlib chain, a
/// "boot" host symbol, and two heads in the [literal(H), literal(O),
/// tuple(H, d.entry, +, O)] recipe shape learn_*'s reify replays.
struct Image {
  Store store;
  MicroversionId at;
  std::map<std::string, DimRef> dim;
  CellRef programRoot{noCell}, sysModule{noCell}, libModule{noCell};
  CellRef hostSym{noCell};
  CellRef progHeadA{noCell}, progHeadB{noCell};
  CellRef opA{noCell}, opB{noCell}, imageRecord{noCell};
  std::uint32_t imageExtent{0};
};

DimRef dimAt(const std::map<std::string, DimRef> &dim, std::string_view name) {
  return dim.at(std::string{name});
}

template <typename F> DimRef dimAt(const F &f, std::string_view name) {
  return dimAt(f.dim, name);
}

void buildImage(Image &f) {
  Author a{f.store};
  f.at        = a.store.sliceGenesis({});
  auto filing = fileDimensionNames(a.store, f.at, filedNames());
  ASSERT_TRUE(filing.has_value()) << (filing ? "" : filing.error());
  for (const auto name : filedNames())
    f.dim[std::string{name}] =
        filing->fold.dimensionNamed(name, a.store).value_or(noCell);
  f.at = filing->head;

  f.programRoot = a.cell("program-root", f.at);
  f.sysModule   = a.cell("sys", f.at);
  f.libModule   = a.cell("lib", f.at);
  a.link(f.programRoot, dimAt(f, "d.stdlib"), f.sysModule, f.at);
  a.link(f.sysModule, dimAt(f, "d.stdlib"), f.libModule, f.at);
  f.hostSym = a.cell("boot", f.at);
  a.link(f.sysModule, dimAt(f, "d.decl"), f.hostSym, f.at);

  f.opA = a.scalar(static_cast<std::int64_t>(OpcodeKind::Nop), f.at);
  f.opB = a.scalar(static_cast<std::int64_t>(OpcodeKind::Return), f.at);

  const auto progHead = [&](std::string_view label, CellRef op) {
    const auto head  = a.cell("", f.at);
    const auto entry = dimAt(f, "d.entry");
    a.link(head, entry, op, f.at);
    a.link(head, dimAt(f, "d.name"), a.cell(label, f.at), f.at);
    const auto desc = a.cell("", f.at);
    a.link(head, dimAt(f, "d.values"), desc, f.at);
    const auto pure = a.cell("pure", f.at);
    a.link(pure, dimAt(f, "d.values"), a.scalar(1, f.at), f.at);
    a.link(desc, dimAt(f, "d.fragment-pure"), pure, f.at);
    const auto result = a.cell("result", f.at);
    a.link(result, dimAt(f, "d.name"), a.cell("()", f.at), f.at);
    a.link(desc, dimAt(f, "d.fragment-result"), result, f.at);
    const auto mH = a.scalar(static_cast<std::int64_t>(head), f.at);
    const auto mO = a.scalar(static_cast<std::int64_t>(op), f.at);
    const auto mF = a.scalar(static_cast<std::int64_t>(head), f.at);
    const auto an = a.scalar(static_cast<std::int64_t>(entry), f.at);
    a.link(an, dimAt(f, "d.name"), a.cell("d.entry", f.at), f.at);
    const auto mD = a.scalar(1, f.at);
    const auto mT = a.scalar(static_cast<std::int64_t>(op), f.at);
    a.link(head, dimAt(f, "d.recipe"), mH, f.at);
    a.link(mH, dimAt(f, "d.step"), mO, f.at);
    a.link(mO, dimAt(f, "d.step"), mF, f.at);
    a.link(mF, dimAt(f, "d.step"), an, f.at);
    a.link(an, dimAt(f, "d.step"), mD, f.at);
    a.link(mD, dimAt(f, "d.step"), mT, f.at);
    return head;
  };
  f.progHeadA = progHead("frag-a", f.opA);
  f.progHeadB = progHead("frag-b", f.opB);

  f.imageRecord      = a.cell("image-record", f.at);
  const auto opsRec  = a.cell("ops", f.at);
  const auto opsHead = a.cell("", f.at);
  a.link(opsRec, dimAt(f, "d.values"), opsHead, f.at);
  a.link(f.imageRecord, dimAt(f, "d.image-ops"), opsRec, f.at);
  CellRef tail = opsHead;
  for (const auto op : {f.opA, f.opB}) {
    const auto m = a.opHandle(op, f.at);
    a.link(tail, dimAt(f, "d.step"), m, f.at);
    tail = m;
  }
  f.imageExtent = static_cast<std::uint32_t>(a.store.segmentedOps().size());
}

/// One session: a fold, its fresh WorkerContext, an agent cell, and the
/// bound set the ceremony factory takes.
struct Session {
  std::unique_ptr<zigzag::Manifold> fold;
  std::unique_ptr<WorkerContext> ctx;
  CellRef agentCell{noCell};
  MetaBindSet binds;

  ArenaManifold &arena() { return ctx->arena; }
  VortexCore &core() { return ctx->core; }
};

Session makeSession(Image &f) {
  Session s;
  s.fold = std::make_unique<zigzag::Manifold>(
      f.store.rebuildManifold(f.store.latest()));
  s.ctx       = std::make_unique<WorkerContext>(s.fold.get(), &f.store);
  s.agentCell = s.ctx->arena.makeCell("agent");
  writeLineageShape(s.ctx->arena, s.ctx->core, s.agentCell);
  auto binds =
      mintMetaBindSet(s.ctx->arena, s.ctx->core, f.programRoot, s.agentCell);
  EXPECT_TRUE(binds.has_value()) << (binds ? "" : binds.error());
  binds->ownModule = f.sysModule;
  binds->lineage   = MetaLineage{
        .programRef  = f.programRoot,
        .imageExtent = f.imageExtent,
  };
  s.binds = *binds;
  return s;
}

// ---------------------------------------------------------------------------
// The flag state machine in isolation
// ---------------------------------------------------------------------------

TEST(VagentP16Test, TurnEndPublishesInsideTheOpenWindow) {
  int published = 0;
  auto c        = makeP16Ceremony([&]() -> std::expected<void, std::string> {
    ++published;
    return {};
  });
  ASSERT_TRUE(c->onFlagged());
  EXPECT_TRUE(c->onFlaggedTurnEnd().has_value());
  EXPECT_EQ(published, 1);
}

TEST(VagentP16Test, SecondWindowOnTopOfAnOpenOneVetoes) {
  auto c =
      makeP16Ceremony([]() -> std::expected<void, std::string> { return {}; });
  ASSERT_TRUE(c->onFlagged());
  EXPECT_FALSE(c->onFlagged())
      << "a window never drained must not stack a second";
  c->restoreAll();
  EXPECT_TRUE(c->onFlagged()) << "restoreAll closes the window";
}

TEST(VagentP16Test, PublishRefusalClosesTheWindowAndReArms) {
  bool refuse = true;
  auto c      = makeP16Ceremony([&]() -> std::expected<void, std::string> {
    if (refuse) return std::unexpected("refused");
    return {};
  });
  ASSERT_TRUE(c->onFlagged());
  const auto first = c->onFlaggedTurnEnd();
  ASSERT_FALSE(first.has_value());
  EXPECT_EQ(first.error(), "refused");
  refuse = false;
  ASSERT_TRUE(c->onFlagged()) << "the flag re-arms after a refusal";
  EXPECT_TRUE(c->onFlaggedTurnEnd().has_value());
}

TEST(VagentP16Test, TurnEndWithNoWindowRefuses) {
  int published = 0;
  auto c        = makeP16Ceremony([&]() -> std::expected<void, std::string> {
    ++published;
    return {};
  });
  EXPECT_FALSE(c->onFlaggedTurnEnd().has_value());
  EXPECT_EQ(published, 0);
}

/// The clauses a host symbol carries whose `+d.name` starts `patch:` —
/// the patch serial is a session draw, so tests key on the prefix, never
/// the number.
std::vector<CellRef> patchClauses(ArenaManifold &arena, CellRef host,
                                  DimRef clauseDim, DimRef name) {
  std::vector<CellRef> out;
  for (const auto c : zigzag::rankAfter(arena, host, clauseDim)) {
    const auto label = arena.linked(c, name, Posward);
    if (label && arena.textOf(*label).starts_with("patch:")) out.push_back(c);
  }
  return out;
}

/// Follow a cell's `+d.entry` chain to the first Int64-bearing cell —
/// the head-private op twin its recorded kind rode in on.
std::optional<std::int64_t> resolveOpInt(ArenaManifold &arena, CellRef at,
                                         DimRef entry) {
  for (std::size_t hops = 0; hops < 8; ++hops) {
    if (const auto v = arena.asInt64(at)) return *v;
    const auto next = arena.linked(at, entry, Posward);
    if (!next) return std::nullopt;
    at = *next;
  }
  return std::nullopt;
}

// ---------------------------------------------------------------------------
// The acceptance journey: learn → checkpoint → resume, twice
// ---------------------------------------------------------------------------

TEST(VagentP16Test, LearnCheckpointResumeLearnCheckpointResume) {
  Image f;
  buildImage(f);

  // -- Session 1: learn_plan over the image fold -----------------------
  auto s0   = makeSession(f);
  auto &a0  = s0.arena();
  auto &co0 = s0.core();
  MetaRuntime meta0(co0, s0.ctx->vm, s0.binds);
  const auto clause =
      meta0.learnPlan({std::nullopt, "boot"}, "main", f.progHeadA, f.progHeadB);
  ASSERT_TRUE(clause.has_value()) << (clause ? "" : clause.error());

  // Cycle 1's publish command IS the re-genesis: promote under the
  // re-kinded handles, file, rebuild, fresh context — bound the way the
  // adapter binds publishValue.
  std::optional<RegenesisResult> cycle;
  auto c1 = makeP16Ceremony([&](void) -> std::expected<void, std::string> {
    auto c = regenesisCycle(f.store, a0, s0.agentCell, f.imageExtent);
    if (!c) return std::unexpected(c.error());
    cycle = std::move(*c);
    return {};
  });
  ASSERT_TRUE(c1->onFlagged()) << "the flag-time window refused";
  ASSERT_TRUE(c1->onFlaggedTurnEnd().has_value());
  ASSERT_TRUE(cycle.has_value()) << "no publish command ran";

  // -- Resume: genesis over the checkpoint's fold ----------------------
  const GenesisRoots roots{
      .programRoot = f.programRoot,
      .agentCell   = cycle->agentCell,
      .ownModule   = f.sysModule,
      .imageRecord = f.imageRecord,
      .imageExtent = f.imageExtent,
  };
  auto &a1  = cycle->context->arena;
  auto out1 = runGenesis(f.store, f.store, a1, cycle->context->core,
                         cycle->context->vm, roots);
  ASSERT_TRUE(out1.has_value()) << (out1 ? "" : out1.error());
  EXPECT_EQ(out1->patchesReplayed, 1U);
  EXPECT_EQ(out1->patchesDropped, 0U);

  // The replayed clause resolves to the recorded op kind — the isomorph
  // is real: its recipe replayed positions, not delegation fall-through.
  const auto &dims1   = cycle->context->core.dims();
  const auto clauses1 = patchClauses(a1, f.hostSym, dims1.clause, dims1.name);
  ASSERT_EQ(clauses1.size(), 1U)
      << "the learned clause must install exactly once across a resume";
  const auto clauseOnRank = clauses1.front();
  const auto grabCopy     = a1.linked(clauseOnRank, dims1.grab, Posward);
  ASSERT_TRUE(grabCopy.has_value());
  EXPECT_EQ(resolveOpInt(a1, *grabCopy, dimAt(f, "d.entry")).value_or(-1),
            static_cast<std::int64_t>(OpcodeKind::Nop));

  // The copy's recipe members are reference cells; the only numbers are a
  // tuple's direction and a dimension anchor, and nothing is marked.
  std::size_t referenceMembers = 0;
  for (auto member = a1.linked(*grabCopy, out1->binds.dims.recipe, Posward);
       member && a1.contains(*member);
       member = a1.linked(*member, dims1.step, Posward)) {
    if (a1.valueKindOf(*member) == xanadu::ValueKind::OpHandle) {
      ++referenceMembers;
      continue;
    }
    const auto number = a1.asInt64(*member);
    ASSERT_TRUE(number.has_value());
    EXPECT_TRUE(*number == 1 || *number == -1 ||
                a1.linked(*member, dims1.name, Posward))
        << "a recipe member is a bare position, not a reference";
  }
  EXPECT_GT(referenceMembers, 0U);

  // A fold that already carries the learned clause (a second genesis over the
  // same arena stands for a reference that carried it) is recognised: the same
  // clause cell stays, no second install appears.
  const auto again = runGenesis(f.store, f.store, a1, cycle->context->core,
                                cycle->context->vm, roots);
  ASSERT_TRUE(again.has_value()) << (again ? "" : again.error());
  const auto after = patchClauses(a1, f.hostSym, dims1.clause, dims1.name);
  ASSERT_EQ(after.size(), 1U) << "a carried clause was installed a second time";
  EXPECT_EQ(after.front(), clauseOnRank) << "the clause lost its identity";

  // -- Session 2 on the resumed context: learn_where, checkpoint again -
  auto binds1 = mintMetaBindSet(a1, cycle->context->core, f.programRoot,
                                cycle->agentCell);
  ASSERT_TRUE(binds1.has_value()) << (binds1 ? "" : binds1.error());
  binds1->ownModule = f.sysModule;
  binds1->lineage   = MetaLineage{
        .programRef  = f.programRoot,
        .imageExtent = f.imageExtent,
  };
  MetaRuntime meta1(cycle->context->core, cycle->context->vm, *binds1);
  const auto replaced = meta1.learnWhere(clauseOnRank, f.progHeadB);
  ASSERT_TRUE(replaced.has_value()) << (replaced ? "" : replaced.error());

  std::optional<RegenesisResult> cycle2;
  auto c2 = makeP16Ceremony([&](void) -> std::expected<void, std::string> {
    auto c = regenesisCycle(f.store, a1, cycle->agentCell, f.imageExtent);
    if (!c) return std::unexpected(c.error());
    cycle2 = std::move(*c);
    return {};
  });
  ASSERT_TRUE(c2->onFlagged());
  ASSERT_TRUE(c2->onFlaggedTurnEnd().has_value());
  ASSERT_TRUE(cycle2.has_value());

  auto &a2 = cycle2->context->arena;
  const GenesisRoots roots2{
      .programRoot = f.programRoot,
      .agentCell   = cycle2->agentCell,
      .ownModule   = f.sysModule,
      .imageRecord = f.imageRecord,
      .imageExtent = f.imageExtent,
  };
  auto out2 = runGenesis(f.store, f.store, a2, cycle2->context->core,
                         cycle2->context->vm, roots2);
  ASSERT_TRUE(out2.has_value()) << (out2 ? "" : out2.error());
  EXPECT_EQ(out2->patchesReplayed, 2U)
      << "both patch records must replay across the second checkpoint";
  EXPECT_EQ(out2->patchesDropped, 0U);

  // patch:N's clause re-installed and patch:M's learn_where re-pointed
  // the *same* clause's +d.grab — the where-copy resolves to frag-b's
  // recorded op kind.
  const auto &dims2   = cycle2->context->core.dims();
  const auto clauses2 = patchClauses(a2, f.hostSym, dims2.clause, dims2.name);
  ASSERT_EQ(clauses2.size(), 1U)
      << "learn_where re-points a clause; it never installs a second";
  const auto grab2 = a2.linked(clauses2.front(), dims2.grab, Posward);
  ASSERT_TRUE(grab2.has_value());
  EXPECT_EQ(resolveOpInt(a2, *grab2, dimAt(f, "d.entry")).value_or(-1),
            static_cast<std::int64_t>(OpcodeKind::Return))
      << "the where-copy's entry resolves to frag-b's op kind";

  // A permuted lineage still refuses at (a) — the checkpoint's band is
  // the comparand.
  Store foreign;
  auto at = foreign.sliceGenesis({});
  for (std::size_t i = 0; i < f.imageExtent; ++i)
    at = foreign.makeCell(at, "foreign");
  const auto refused = runGenesis(f.store, foreign, a2, cycle2->context->core,
                                  cycle2->context->vm, roots2);
  EXPECT_FALSE(refused.has_value())
      << "a foreign band of the same extent must refuse the bind";
}

// The replay guard keys on the clause's cell, reached through the patch
// record's d.patch-clause reference: neither a renamed clause nor a foreign
// clause carrying the patch's label can change the answer.
TEST(VagentP16Test, ReplayGuardIsTheClauseCellNotItsLabel) {
  Image f;
  buildImage(f);
  auto s0   = makeSession(f);
  auto &co0 = s0.core();
  MetaRuntime meta0(co0, s0.ctx->vm, s0.binds);
  const auto learned =
      meta0.learnPlan({std::nullopt, "boot"}, "main", f.progHeadA, f.progHeadB);
  ASSERT_TRUE(learned.has_value()) << (learned ? "" : learned.error());

  std::optional<RegenesisResult> cycle;
  auto c1 = makeP16Ceremony([&](void) -> std::expected<void, std::string> {
    auto c = regenesisCycle(f.store, s0.arena(), s0.agentCell, f.imageExtent);
    if (!c) return std::unexpected(c.error());
    cycle = std::move(*c);
    return {};
  });
  ASSERT_TRUE(c1->onFlagged());
  ASSERT_TRUE(c1->onFlaggedTurnEnd().has_value());
  ASSERT_TRUE(cycle.has_value());

  const GenesisRoots roots{
      .programRoot = f.programRoot,
      .agentCell   = cycle->agentCell,
      .ownModule   = f.sysModule,
      .imageRecord = f.imageRecord,
      .imageExtent = f.imageExtent,
  };
  auto &a   = cycle->context->arena;
  auto &co  = cycle->context->core;
  auto out1 = runGenesis(f.store, f.store, a, co, cycle->context->vm, roots);
  ASSERT_TRUE(out1.has_value()) << (out1 ? "" : out1.error());
  const auto &dims   = co.dims();
  const auto edgeDim = out1->binds.dims.patchClause;
  std::vector<CellRef> patches;
  for (const auto p :
       zigzag::rankAfter(a, cycle->agentCell, out1->binds.dims.patch))
    patches.push_back(p);
  ASSERT_EQ(patches.size(), 1U);
  const auto patch = patches.front();

  const auto rankOf = [&] {
    std::vector<CellRef> out;
    for (const auto c : zigzag::rankAfter(a, f.hostSym, dims.clause))
      out.push_back(c);
    return out;
  };
  const auto installed = patchClause(a, patch, edgeDim);
  ASSERT_TRUE(installed.has_value()) << "the patch names the clause it made";
  ASSERT_EQ(rankOf().size(), 1U);
  ASSERT_EQ(rankOf().front(), *installed);

  // Renaming the carried clause does not make the replay install another.
  zigzag::expectWritten(
      a.link(*installed, dims.name, Posward, a.makeCell("renamed-by-hand")));
  const auto renamed =
      runGenesis(f.store, f.store, a, co, cycle->context->vm, roots);
  ASSERT_TRUE(renamed.has_value()) << (renamed ? "" : renamed.error());
  ASSERT_EQ(rankOf().size(), 1U) << "a renamed clause was installed twice";
  EXPECT_EQ(rankOf().front(), *installed);

  // A foreign clause bearing the patch's own label, with the real clause
  // gone, is not the install: the replay makes the clause and repoints.
  const auto patchLabel = a.textOf(*a.linked(patch, dims.name, Posward));
  unlinkRank(a, *installed, dims.clause);
  const auto impostor = a.makeCell();
  zigzag::expectWritten(
      a.link(impostor, dims.name, Posward, a.makeCell(patchLabel)));
  zigzag::expectWritten(a.link(zigzag::rankTail(a, f.hostSym, dims.clause),
                               dims.clause, Posward, impostor));
  const auto collided =
      runGenesis(f.store, f.store, a, co, cycle->context->vm, roots);
  ASSERT_TRUE(collided.has_value()) << (collided ? "" : collided.error());
  const auto after = rankOf();
  ASSERT_EQ(after.size(), 2U) << "the label collision fooled the guard";
  const auto remade = patchClause(a, patch, edgeDim);
  ASSERT_TRUE(remade.has_value());
  EXPECT_NE(*remade, impostor);
  EXPECT_NE(*remade, *installed);
  EXPECT_EQ(after.back(), *remade);
}

/// One checkpoint and one resume: promote @p arena through
/// `regenesisCycle`, then run genesis over the fresh fold. The clause a
/// learned patch installed is re-minted by this, so only the patch's own
/// cell is the same before and after.
struct Resumed {
  RegenesisResult cycle;
  GenesisOutcome out;
};

std::optional<Resumed> checkpointAndResume(Image &f, ArenaManifold &arena,
                                           CellRef agentCell) {
  auto cycle = regenesisCycle(f.store, arena, agentCell, f.imageExtent);
  EXPECT_TRUE(cycle.has_value()) << (cycle ? "" : cycle.error());
  if (!cycle) return std::nullopt;
  const GenesisRoots roots{
      .programRoot = f.programRoot,
      .agentCell   = cycle->agentCell,
      .ownModule   = f.sysModule,
      .imageRecord = f.imageRecord,
      .imageExtent = f.imageExtent,
  };
  auto out = runGenesis(f.store, f.store, cycle->context->arena,
                        cycle->context->core, cycle->context->vm, roots);
  EXPECT_TRUE(out.has_value()) << (out ? "" : out.error());
  if (!out) return std::nullopt;
  return Resumed{std::move(*cycle), std::move(*out)};
}

// A tombstone keys the patch's cell: an unlearn after a resume names the
// re-minted clause, retires the patch that installed it, and survives a
// second resume however the clause is renamed or a label collides.
TEST(VagentP16Test, UnlearnTombstoneIsThePatchCellAcrossGenesis) {
  Image f;
  buildImage(f);
  auto s0 = makeSession(f);
  MetaRuntime meta0(s0.core(), s0.ctx->vm, s0.binds);
  const auto first =
      meta0.learnPlan({std::nullopt, "boot"}, "main", f.progHeadA, f.progHeadB);
  ASSERT_TRUE(first.has_value()) << (first ? "" : first.error());

  auto r1 = checkpointAndResume(f, s0.arena(), s0.agentCell);
  ASSERT_TRUE(r1.has_value());
  auto &a1         = r1->cycle.context->arena;
  const auto b     = r1->out.binds;
  const auto &dims = r1->cycle.context->core.dims();
  const auto patches =
      zigzag::rankAfter(a1, r1->cycle.agentCell, b.dims.patch) |
      std::ranges::to<std::vector>();
  ASSERT_EQ(patches.size(), 1U);
  const auto patch    = patches.front();
  const auto reminted = patchClause(a1, patch, b.dims.patchClause);
  ASSERT_TRUE(reminted.has_value());

  // Unlearn finds the patch from the clause cell the resume minted.
  MetaRuntime meta1(r1->cycle.context->core, r1->cycle.context->vm, b);
  ASSERT_TRUE(meta1.unlearn(*reminted).has_value());
  EXPECT_TRUE(patchRetired(a1, b.dims.patchUnlearn, b.dims.ref,
                           r1->cycle.agentCell, patch))
      << "the tombstone names the patch's cell";
  EXPECT_FALSE(patchRetired(a1, b.dims.patchFault, b.dims.ref,
                            r1->cycle.agentCell, patch));
  EXPECT_TRUE(meta1.clausesOf(f.hostSym).empty())
      << "the unlearned clause leaves the host's clauses";

  // Resurrect the clause under another name, and add an impostor that
  // bears the patch's own label: only the clause the retired patch
  // installed stays dead.
  zigzag::expectWritten(
      a1.link(*reminted, dims.name, Posward, a1.makeCell("renamed")));
  zigzag::expectWritten(a1.link(zigzag::rankTail(a1, f.hostSym, dims.clause),
                                dims.clause, Posward, *reminted));
  const auto impostor = a1.makeCell();
  zigzag::expectWritten(a1.link(impostor, dims.name, Posward,
                                a1.makeCell(*meta1.labelOf(patch))));
  zigzag::expectWritten(a1.link(zigzag::rankTail(a1, f.hostSym, dims.clause),
                                dims.clause, Posward, impostor));
  const auto live = meta1.clausesOf(f.hostSym);
  ASSERT_EQ(live.size(), 1U);
  EXPECT_EQ(live.front(), impostor)
      << "a label collision must not be retired with the patch";

  // The next resume skips the tombstoned patch: nothing replays.
  auto r2 = checkpointAndResume(f, a1, r1->cycle.agentCell);
  ASSERT_TRUE(r2.has_value());
  EXPECT_EQ(r2->out.patchesReplayed, 0U);
  EXPECT_EQ(r2->out.patchesDropped, 0U);
  EXPECT_TRUE(patchRetired(r2->cycle.context->arena,
                           r2->out.binds.dims.patchUnlearn,
                           r2->out.binds.dims.ref, r2->cycle.agentCell, patch))
      << "the tombstone survives a resumed fold, matched by cell";
}

// learn_where on a learned clause names the clause by its installing patch:
// after a resume re-mints the clause the where patch replays onto the new
// cell, unlearn of that cell undoes the latest patch concerning it (the
// where), and a second unlearn then retires the plan patch.
TEST(VagentP16Test, WherePatchFollowsTheInstallingPatchAcrossGenesis) {
  Image f;
  buildImage(f);
  auto s0 = makeSession(f);
  MetaRuntime meta0(s0.core(), s0.ctx->vm, s0.binds);
  const auto clause =
      meta0.learnPlan({std::nullopt, "boot"}, "main", f.progHeadA, f.progHeadB);
  ASSERT_TRUE(clause.has_value()) << (clause ? "" : clause.error());
  const auto where = meta0.learnWhere(*clause, f.progHeadA);
  ASSERT_TRUE(where.has_value()) << (where ? "" : where.error());

  auto r1 = checkpointAndResume(f, s0.arena(), s0.agentCell);
  ASSERT_TRUE(r1.has_value());
  EXPECT_EQ(r1->out.patchesReplayed, 2U);
  EXPECT_EQ(r1->out.patchesDropped, 0U);
  auto &a1     = r1->cycle.context->arena;
  const auto b = r1->out.binds;
  const auto patches =
      zigzag::rankAfter(a1, r1->cycle.agentCell, b.dims.patch) |
      std::ranges::to<std::vector>();
  ASSERT_EQ(patches.size(), 2U);
  const auto reminted = patchClause(a1, patches[0], b.dims.patchClause);
  ASSERT_TRUE(reminted.has_value());

  MetaRuntime meta1(r1->cycle.context->core, r1->cycle.context->vm, b);
  EXPECT_EQ(meta1.patchTargetClause(patches[1]), reminted)
      << "the where patch reaches the re-minted clause through its patch";
  ASSERT_TRUE(meta1.unlearn(*reminted).has_value());
  EXPECT_TRUE(meta1.patchRetired(patches[1]));
  EXPECT_FALSE(meta1.patchRetired(patches[0]));
  ASSERT_TRUE(meta1.unlearn(*reminted).has_value());
  EXPECT_TRUE(meta1.patchRetired(patches[0]));
}

/// A learned plan after one resume: the patch and the registered heads its
/// chain names.
struct ResumedPlan {
  Resumed resumed;
  CellRef patch{noCell};
  std::vector<CellRef> heads;
};

std::optional<ResumedPlan> learnPlanAndResume(Image &f) {
  auto s0 = makeSession(f);
  MetaRuntime meta0(s0.core(), s0.ctx->vm, s0.binds);
  const auto learned =
      meta0.learnPlan({std::nullopt, "boot"}, "main", f.progHeadA, f.progHeadB);
  EXPECT_TRUE(learned.has_value()) << (learned ? "" : learned.error());
  auto r = checkpointAndResume(f, s0.arena(), s0.agentCell);
  if (!r) return std::nullopt;
  auto &a = r->cycle.context->arena;
  const auto patches =
      zigzag::rankAfter(a, r->cycle.agentCell, r->out.binds.dims.patch) |
      std::ranges::to<std::vector>();
  EXPECT_EQ(patches.size(), 1U);
  if (patches.size() != 1U) return std::nullopt;
  MetaRuntime meta(r->cycle.context->core, r->cycle.context->vm, r->out.binds);
  auto heads = meta.patchHeads(patches.front());
  return ResumedPlan{std::move(*r), patches.front(), std::move(heads)};
}

/// Run genesis again over the resumed fold's own arena, the way the tests
/// above do: program-side shadows (the host's clause rank) are re-derived by
/// the replay, which a promote would not carry.
std::expected<GenesisOutcome, std::string> rerunGenesis(Image &f, Resumed &r) {
  const GenesisRoots roots{
      .programRoot = f.programRoot,
      .agentCell   = r.cycle.agentCell,
      .ownModule   = f.sysModule,
      .imageRecord = f.imageRecord,
      .imageExtent = f.imageExtent,
  };
  return runGenesis(f.store, f.store, r.cycle.context->arena,
                    r.cycle.context->core, r.cycle.context->vm, roots);
}

// A chain record names the registered head by its cell: renaming the head
// leaves the patch replaying, where a name-keyed record would drop it for a
// head that "no longer resolves".
TEST(VagentP16Test, PatchHeadIsTheHeadCellNotItsLabel) {
  Image f;
  buildImage(f);
  auto r1 = learnPlanAndResume(f);
  ASSERT_TRUE(r1.has_value());
  auto &a          = r1->resumed.cycle.context->arena;
  const auto b     = r1->resumed.out.binds;
  const auto &dims = r1->resumed.cycle.context->core.dims();
  MetaRuntime meta(r1->resumed.cycle.context->core,
                   r1->resumed.cycle.context->vm, b);
  ASSERT_EQ(r1->heads.size(), 2U);
  for (const auto head : r1->heads)
    EXPECT_TRUE(meta.codeRegistered(head))
        << "the chain names a registered head";
  for (const auto record : stepChain(a, r1->patch, b.dims.patchHead, dims.step))
    EXPECT_FALSE(a.linked(record, dims.values, Posward).has_value())
        << "a chain record carries a reference, never a name";

  for (const auto head : r1->heads)
    zigzag::expectWritten(
        a.link(head, dims.name, Posward, a.makeCell("renamed-by-hand")));
  // Remove the carried clause so the replay must resolve the renamed heads
  // rather than recognise its own install.
  const auto carried = patchClause(a, r1->patch, b.dims.patchClause);
  ASSERT_TRUE(carried.has_value());
  unlinkRank(a, *carried, dims.clause);
  const auto r2 = rerunGenesis(f, r1->resumed);
  ASSERT_TRUE(r2.has_value()) << (r2 ? "" : r2.error());
  EXPECT_EQ(r2->patchesReplayed, 1U);
  EXPECT_EQ(r2->patchesDropped, 0U) << "a renamed head is still the head";
  EXPECT_EQ(meta.clausesOf(f.hostSym).size(), 1U);
}

// A head that left d.code is a fault named in the patch's drop, never a
// replay against a same-labelled head of the program image.
TEST(VagentP16Test, LostRegistrationDoesNotFallThroughToTheImage) {
  Image f;
  buildImage(f);
  auto r1 = learnPlanAndResume(f);
  ASSERT_TRUE(r1.has_value());
  auto &a          = r1->resumed.cycle.context->arena;
  const auto b     = r1->resumed.out.binds;
  const auto &dims = r1->resumed.cycle.context->core.dims();
  MetaRuntime meta(r1->resumed.cycle.context->core,
                   r1->resumed.cycle.context->vm, b);
  ASSERT_EQ(r1->heads.size(), 2U);
  const auto lost  = r1->heads.front();
  const auto label = meta.labelOf(lost).value_or("");

  // An image-side head bearing the lost head's label: `codeNamed` falls
  // through to it once the registration is gone.
  const auto impostor = a.makeCell();
  zigzag::expectWritten(a.link(impostor, b.dims.entry, Posward,
                               *a.linked(lost, b.dims.entry, Posward)));
  zigzag::expectWritten(
      a.link(impostor, dims.name, Posward, a.makeCell(label)));
  zigzag::expectWritten(a.link(f.programRoot, dims.step, Posward, impostor));
  unlinkRank(a, lost, b.dims.code);
  // The carried clause would make the replay a no-op (the install is already
  // there); remove it so the replay has to resolve its heads.
  const auto carried = patchClause(a, r1->patch, b.dims.patchClause);
  ASSERT_TRUE(carried.has_value());
  unlinkRank(a, *carried, dims.clause);
  ASSERT_FALSE(meta.codeRegistered(lost));
  ASSERT_EQ(meta.codeNamed(label), impostor)
      << "the precondition: the label still resolves, to the wrong cell";

  const auto r2 = rerunGenesis(f, r1->resumed);
  ASSERT_TRUE(r2.has_value()) << (r2 ? "" : r2.error());
  EXPECT_EQ(r2->patchesReplayed, 0U);
  ASSERT_EQ(r2->patchesDropped, 1U);
  ASSERT_EQ(r2->faults.size(), 1U);
  EXPECT_NE(r2->faults.front().find("is no longer on d.code"),
            std::string::npos)
      << r2->faults.front();
  EXPECT_NE(r2->faults.front().find(label), std::string::npos)
      << "the fault names the lost head";
  EXPECT_TRUE(meta.clausesOf(f.hostSym).empty())
      << "no clause was installed from the image's head";
}

// Two patches name one registered head: a learn_where records the head it
// replaced (its prior) beside its own, so the plan patch's test head is named
// by both. Undoing the where leaves that head registered, since the plan patch
// still names it, and drops only the where's own head; undoing the plan then
// retires the rest. The comparison is by cell.
TEST(VagentP16Test, SharedHeadSurvivesUnlearnOfOneNamer) {
  Image f;
  buildImage(f);
  auto s0 = makeSession(f);
  MetaRuntime meta(s0.core(), s0.ctx->vm, s0.binds);
  const auto clause =
      meta.learnPlan({std::nullopt, "boot"}, "main", f.progHeadA, f.progHeadB);
  ASSERT_TRUE(clause.has_value()) << (clause ? "" : clause.error());
  const auto patches = [&] {
    return zigzag::rankAfter(s0.arena(), s0.agentCell, s0.binds.dims.patch) |
           std::ranges::to<std::vector>();
  };
  ASSERT_EQ(patches().size(), 1U);
  const auto planHeads = meta.patchHeads(patches().front());
  ASSERT_EQ(planHeads.size(), 2U);
  const auto shared = planHeads.front();
  const auto where  = meta.learnWhere(*clause, f.progHeadA);
  ASSERT_TRUE(where.has_value()) << (where ? "" : where.error());
  ASSERT_EQ(patches().size(), 2U);
  const auto whereHeads = meta.patchHeads(patches().back());
  ASSERT_EQ(whereHeads.size(), 2U);
  EXPECT_EQ(whereHeads.back(), shared)
      << "the where's prior is the plan's registered test head, by cell";
  EXPECT_NE(whereHeads.front(), shared);

  ASSERT_TRUE(meta.unlearn(*clause).has_value());
  EXPECT_TRUE(meta.codeRegistered(shared))
      << "the plan patch still names the head";
  EXPECT_FALSE(meta.codeRegistered(whereHeads.front()))
      << "the where's own head has no namer left";
  ASSERT_TRUE(meta.unlearn(*clause).has_value());
  EXPECT_FALSE(meta.codeRegistered(shared))
      << "no surviving patch names it: the registration drops";
  EXPECT_FALSE(meta.codeRegistered(planHeads.back()));
}

} // namespace
