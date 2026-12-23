// Phase-5 plumbing tests (design/vagent-metaprogramming-implementation.md
// :374-524): the seeded lineage Store round-trip, the dimension-filing
// sweep's coverage of the whole minted vocabulary (fixed lists + session
// mints), the once-only orphan-twin bound, and a full
// promote → rebuild → fresh-context re-genesis cycle preserving
// promote-visible session mutations across ≥2 folds.
#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <format>
#include <map>
#include <memory>
#include <optional>
#include <ranges>
#include <set>
#include <string>
#include <tuple>
#include <vector>

#include "../support/vagent_image.hpp"
#include "common/xanadu/publication.hpp"
#include "common/xanadu/scroll.hpp"
#include "common/xanadu/store.hpp"
#include "common/xanadu/swarm.hpp"
#include "common/xanadu/vagent/decls.hpp"
#include "common/xanadu/vagent/executor.hpp"
#include "common/xanadu/vagent/frontend.hpp"
#include "common/xanadu/vagent/lineage.hpp"
#include "common/xanadu/vagent/meta.hpp"
#include "common/xanadu/vagent/records.hpp"
#include "common/xanadu/vagent/step_marks.hpp"
#include "common/xanadu/zigzag/cell_views.hpp"
#include "common/xanadu/zigzag/dim_vector.hpp"
#include "common/xanadu/zigzag/vlog.hpp"

namespace {

using namespace xanadu::vagent;
using zigzag::ArenaManifold;
using zigzag::CellRef;
using zigzag::DimRef;
using zigzag::DimVector;
using zigzag::noCell;
using zigzag::Posward;

/// How many cells on the manifold's d.dims rank read as @p name —
/// the V10 one-cell-per-name check's shape.
std::size_t rankCountOf(const zigzag::Manifold &fold,
                        const xanadu::Store &store,
                        const std::string_view name) {
  std::size_t count = 0;
  for (const auto dim : fold.dimensions()) {
    if (fold.textOf(dim, store) == name) ++count;
  }
  return count;
}

/// Every name a rank holds, for twin detection.
std::map<std::string, std::size_t> rankNameCounts(const zigzag::Manifold &fold,
                                                  const xanadu::Store &store) {
  std::map<std::string, std::size_t> counts;
  for (const auto dim : fold.dimensions()) {
    ++counts[fold.textOf(dim, store)];
  }
  return counts;
}

// ---- seed ---------------------------------------------------------------

TEST(VagentLineageTest, SeedResolvesArtifactLocalSpanNames) {
  // The artifact: genesis, one dim, and a program-ish link — the sealed
  // image band's stand-in.
  xanadu::Store artifact;
  auto at                = artifact.sliceGenesis({});
  auto dimRes            = artifact.makeDimension(at, "d.testdim");
  at                     = dimRes.version;
  at                     = artifact.makeCell(at, "program-root");
  const auto programRoot = artifact.cellRefOf(at).value();
  at                     = artifact.makeCell(at, "clause-cell");
  const auto clause      = artifact.cellRefOf(at).value();
  at = artifact.setLink(at, programRoot, dimRes.dim, Posward, clause);

  xanadu::Scroll became;
  became.publisher  = xanadu::createMutableKeys().publicKey;
  became.salt       = "vagent-lineage";
  const auto sealed = xanadu::sealableOps(artifact);

  auto lineage = seedLineageStore(sealed, became, {}, nullptr);
  ASSERT_TRUE(lineage.has_value()) << (lineage ? "" : lineage.error());
  // The span-source pair landed: the scroll the ops call local is bound.
  EXPECT_EQ(lineage->store->publishedLocalScroll(), lineage->selfScroll);
  EXPECT_NE(lineage->selfScroll, xanadu::localScroll);

  // Bytes arrive through the live author buffer here — the same way
  // binary_ops.cpp's reader fixtures plant a publisher's primedia.
  const auto key = xanadu::scrollKey(became).value();
  lineage->store->setExternalLiveBytes(key, 0,
                                       artifact.userPermascroll().bytes());

  auto fold = lineage->store->rebuildManifold(lineage->store->latest());
  // Artifact-local span names resolve instead of dead-reading "".
  EXPECT_EQ(fold.textOf(programRoot, *lineage->store), "program-root");
  EXPECT_EQ(fold.textOf(dimRes.dim, *lineage->store), "d.testdim");
  EXPECT_EQ(fold.linked(programRoot, dimRes.dim, Posward), clause);
}

TEST(VagentLineageTest, SeedRefusesBogusSegments) {
  xanadu::Scroll became;
  became.publisher = xanadu::createMutableKeys().publicKey;
  became.salt      = "vagent-lineage-bogus";
  auto lineage =
      seedLineageStore(std::string_view{"not a seal"}, became, {}, nullptr);
  EXPECT_FALSE(lineage.has_value());
}

// ---- the filing sweep ----------------------------------------------------

TEST(VagentLineageTest, VocabularyCoversFixedListsAndSessionMints) {
  ArenaManifold arena;
  // Session-style mints — the arena-local table, never a rank append.
  arena.ensureDimension("d.session-mint");
  arena.ensureDimension("d.another");

  const auto names = dimensionVocabulary(arena);
  for (const auto name : kGenesisDimensionNames) {
    EXPECT_TRUE(names.contains(std::string{name})) << name;
  }
  for (const auto name : kMetaDimensionNames) {
    EXPECT_TRUE(names.contains(std::string{name})) << name;
  }
  for (const auto name : kFragmentRecordDimensionNames) {
    EXPECT_TRUE(names.contains(std::string{name})) << name;
  }
  EXPECT_TRUE(names.contains(std::string{zigzag::vortex::scanDimensionName}));
  for (const auto name : kAgentDimensionNames) {
    EXPECT_TRUE(names.contains(std::string{name})) << name;
  }
  EXPECT_TRUE(names.contains("d.session-mint"));
  EXPECT_TRUE(names.contains("d.another"));
  // `home` is a genesis cell, not a filed dim name.
  EXPECT_FALSE(names.contains("home"));
}

TEST(VagentLineageTest, FilingFilesTheWholeVocabularyOnce) {
  xanadu::Store lineage;
  ArenaManifold stage; // the enumeration surface — no base, scratch cells
  stage.ensureDimension("d.session-mint");

  auto filing = fileDimensionVocabulary(lineage, stage, {});
  ASSERT_TRUE(filing.has_value()) << (filing ? "" : filing.error());
  const auto names = dimensionVocabulary(stage);

  // Every swept name resolves on the filed fold — and resolves to a
  // rank-resident cell, never an invisible orphan.
  for (const auto &name : names) {
    const auto dim = filing->fold.dimensionNamed(name, lineage);
    EXPECT_TRUE(dim.has_value()) << name;
    EXPECT_EQ(rankCountOf(filing->fold, lineage, name), 1U) << name;
  }
  // No name the rank carries was missed by the sweep.
  for (const auto &[name, count] : rankNameCounts(filing->fold, lineage)) {
    EXPECT_TRUE(names.contains(name)) << name;
    EXPECT_EQ(count, 1U) << name;
  }

  // Idempotent by name: a second sweep mints nothing.
  const auto opsBefore = lineage.segmentedOps().size();
  auto again           = fileDimensionVocabulary(lineage, stage, {});
  ASSERT_TRUE(again.has_value());
  EXPECT_EQ(lineage.segmentedOps().size(), opsBefore);
}

TEST(VagentLineageTest, FileDimensionNamesIsTheEmitLineageArm) {
  // The emit lineage's form — an explicit list, no arena surface. This
  // is how the artifact's image emission files before ITS initGenesis.
  xanadu::Store lineage;
  const std::vector<std::string_view> emission = {
      "d.dims", "d.grab", "d.values", "d.custom-source-dim"};
  auto filing = fileDimensionNames(lineage, {}, emission);
  ASSERT_TRUE(filing.has_value()) << (filing ? "" : filing.error());
  for (const auto name : emission) {
    EXPECT_EQ(rankCountOf(filing->fold, lineage, name), 1U) << name;
  }
}

// ---- the image seed ------------------------------------------------------

TEST(VagentLineageTest, ProgramImageSeedsThroughProgramRootedPromote) {
  // A scratch arena holding a program-ish graph — the compile arena's
  // stand-in. The program-rooted promote is the one-time exception to
  // the agent-cell-only root rule.
  ArenaManifold compileArena;
  const auto entryDim    = compileArena.ensureDimension("d.entry");
  const auto programRoot = compileArena.makeCell("program-root");
  const auto entry       = compileArena.makeCell("entry-op");
  zigzag::expectWritten(
      compileArena.link(programRoot, entryDim, Posward, entry));

  xanadu::Store lineage;
  auto image = seedProgramImage(lineage, compileArena, programRoot);
  ASSERT_TRUE(image.has_value()) << (image ? "" : image.error());
  ASSERT_FALSE(image->cells.empty());
  // order[0] is the root — its persistent twin leads the minted list.
  const auto imageRoot = image->cells.front();

  auto fold = lineage.rebuildManifold(image->version);
  EXPECT_EQ(fold.textOf(imageRoot, lineage), "program-root");
  EXPECT_TRUE(fold.contains(imageRoot));
}

// ---- the full re-genesis cycle -------------------------------------------

/// A seeded lineage over a filed fold, plus a fresh WorkerContext — the
/// spawn-lineage pin this phase's cycles then run over.
struct LineageHarness {
  xanadu::Store lineage;
  ArenaManifold stage; // holds only scratch mints for the first sweep
  std::unique_ptr<zigzag::Manifold> fold;
  std::unique_ptr<zigzag::vortex::WorkerContext> context;

  LineageHarness() {
    auto filing = fileDimensionVocabulary(lineage, stage, {});
    EXPECT_TRUE(filing.has_value()) << (filing ? "" : filing.error());
    fold = std::make_unique<zigzag::Manifold>(std::move(filing->fold));
    context =
        std::make_unique<zigzag::vortex::WorkerContext>(fold.get(), &lineage);
  }

  zigzag::ArenaManifold &arena() { return context->arena; }
};

TEST(VagentLineageTest, FiledDimsBindInFreshContextNotEphemeralTwins) {
  LineageHarness h;
  // initGenesis ran over the filed fold at construction: every system
  // dim resolved the filed rank cell — the persistent name, not an
  // arena twin. isEphemeral, not denseOf: a session write shadows a
  // base cell and gives it a dense slot, but the ref is still the
  // filed identity.
  for (const auto name : kGenesisDimensionNames) {
    const auto dim = h.arena().dimensionNamed(name);
    ASSERT_TRUE(dim.has_value()) << name;
    EXPECT_FALSE(zigzag::isEphemeral(*dim))
        << name << " resolved to an ephemeral mint, not the filed cell";
  }
}

TEST(VagentLineageTest, RegenesisPreservesSessionMutationsAcrossFolds) {
  LineageHarness h;
  auto &a0 = h.arena();

  // Session mutations in the promote-visible class: a fresh ephemeral
  // agent cell, and a d.vars record whose +d.values names a fresh
  // scalar — the d.vars serial counter's mint-and-repoint form.
  const auto agent = a0.makeCell("agent");
  writeLineageShape(a0, h.context->core, agent);
  const auto vars    = a0.dimensionNamed("d.vars").value();
  const auto values  = a0.dimensionNamed("d.values").value();
  const auto record  = a0.makeCell("meta.serial");
  const auto serial0 = a0.makeScalarCell(std::int64_t{0});
  zigzag::expectWritten(a0.link(record, values, Posward, serial0));
  zigzag::expectWritten(
      a0.link(zigzag::rankTail(a0, agent, vars), vars, Posward, record));

  // Cycle 1: the agent cell and its record fold in.
  auto c1 = regenesisCycle(h.lineage, a0, agent, 0);
  ASSERT_TRUE(c1.has_value()) << (c1 ? "" : c1.error());
  auto &a1 = c1->context->arena;
  ASSERT_TRUE(a1.contains(c1->agentCell));
  const auto vars1   = a1.dimensionNamed("d.vars").value();
  const auto values1 = a1.dimensionNamed("d.values").value();

  CellRef rec1 = noCell;
  for (const auto cell : zigzag::rankAfter(a1, c1->agentCell, vars1)) {
    if (a1.textOf(cell) == "meta.serial") rec1 = cell;
  }
  ASSERT_NE(rec1, noCell) << "the d.vars record did not fold";
  const auto held0 = a1.linked(rec1, values1, Posward);
  ASSERT_TRUE(held0.has_value());
  EXPECT_EQ(a1.asInt64(*held0).value_or(-1), 0);

  // Bump the serial the durable way — mint a fresh ephemeral value and
  // repoint the record's +d.values (a link-write on a holdsOwn cell),
  // never an in-place writeValue on the old scalar.
  const auto serial7 = a1.makeScalarCell(std::int64_t{7});
  zigzag::expectWritten(a1.link(rec1, values1, Posward, serial7));

  // Cycle 2: the repoint folds — the record reads 7 on the new arena.
  auto c2 = regenesisCycle(h.lineage, a1, c1->agentCell, 0);
  ASSERT_TRUE(c2.has_value()) << (c2 ? "" : c2.error());
  auto &a2 = c2->context->arena;
  EXPECT_EQ(c2->agentCell, c1->agentCell)
      << "a base-cell root keeps its persistent name across folds";

  const auto vars2   = a2.dimensionNamed("d.vars").value();
  const auto values2 = a2.dimensionNamed("d.values").value();
  CellRef rec2       = noCell;
  for (const auto cell : zigzag::rankAfter(a2, c2->agentCell, vars2)) {
    if (a2.textOf(cell) == "meta.serial") rec2 = cell;
  }
  ASSERT_NE(rec2, noCell) << "the record dropped at fold 2";
  const auto held7 = a2.linked(rec2, values2, Posward);
  ASSERT_TRUE(held7.has_value());
  EXPECT_EQ(a2.asInt64(*held7).value_or(-1), 7);
}
TEST(VagentLineageTest, RegenesisChecksTheLineageShapeBeforePromoting) {
  LineageHarness h;
  auto &a0             = h.arena();
  const auto opsBefore = h.lineage.segmentedOps().size();

  // A root with no version at all: the old shape, which predates the
  // version cell. Nothing may be promoted before the refusal.
  const auto missing = a0.makeCell("agent-without-shape");
  auto refused       = regenesisCycle(h.lineage, a0, missing, 0);
  ASSERT_FALSE(refused.has_value());
  EXPECT_NE(refused.error().find("no lineage shape version"), std::string::npos)
      << refused.error();
  EXPECT_EQ(h.lineage.segmentedOps().size(), opsBefore);

  // A root explicitly written at an older version names both numbers.
  const auto old = a0.makeCell("agent-old-shape");
  const auto record =
      varsRecord(a0, h.context->core, old, kLineageShapeKey, true);
  ASSERT_TRUE(record.has_value());
  zigzag::expectWritten(a0.link(*record, h.context->core.dims().values, Posward,
                                a0.makeScalarCell(kLineageShapeVersion - 1)));
  refused = regenesisCycle(h.lineage, a0, old, 0);
  ASSERT_FALSE(refused.has_value());
  EXPECT_NE(refused.error().find(
                std::format("version {} is not the supported version {}",
                            kLineageShapeVersion - 1, kLineageShapeVersion)),
            std::string::npos)
      << refused.error();
  EXPECT_EQ(h.lineage.segmentedOps().size(), opsBefore);
}

TEST(VagentLineageTest, PatternVariableCellsSurviveRegenesis) {
  LineageHarness h;
  auto &a0       = h.arena();
  const auto dim = [](auto &arena, std::string_view name) {
    return arena.dimensionNamed(name).value();
  };
  const auto agent = a0.makeCell("agent");
  writeLineageShape(a0, h.context->core, agent);
  auto vlog       = h.context->core.vlog();
  const auto var  = vlog.makeVar();
  const auto twin = vlog.makeVar();
  vlog.nameVar(var, "x");
  ASSERT_TRUE(vlog.unify(var, twin));
  const auto pattern = vlog.makeTerm("price", {var});
  const auto keys    = dim(a0, "d.record-key");
  zigzag::expectWritten(
      a0.link(zigzag::rankTail(a0, agent, keys), keys, Posward, pattern));

  auto c1 = regenesisCycle(h.lineage, a0, agent, 0);
  ASSERT_TRUE(c1.has_value()) << (c1 ? "" : c1.error());
  auto &a1          = c1->context->arena;
  const auto vars1  = dim(a1, "d.vars");
  const auto keys1  = dim(a1, "d.record-key");
  const auto clone1 = dim(a1, "d.clone");

  CellRef pattern1 = noCell;
  for (const auto cell : zigzag::rankAfter(a1, c1->agentCell, keys1))
    if (a1.textOf(cell) == "price") pattern1 = cell;
  ASSERT_NE(pattern1, noCell);
  auto vlog1      = c1->context->core.vlog();
  const auto args = vlog1.argumentsOf(pattern1);
  ASSERT_EQ(args.size(), 1U);
  EXPECT_TRUE(a1.linked(args[0], vars1, Posward).has_value() ||
              a1.linked(args[0], vars1, zigzag::Negward).has_value());
  EXPECT_TRUE(vlog1.isUnbound(args[0]));
  EXPECT_EQ(vlog1.nameOfVar(args[0]), std::optional<std::string>{"x"});
  EXPECT_TRUE(a1.linked(args[0], clone1, Posward).has_value() ||
              a1.linked(args[0], clone1, zigzag::Negward).has_value())
      << "the shared-variable clone rank folded";
  const auto fact = a1.makeScalarCell(std::int64_t{4});
  ASSERT_TRUE(vlog1.unify(args[0], fact));
  EXPECT_EQ(vlog1.deref(args[0]), fact);
}

// V1c: a record keeps its functor, its field labels and a nested compound's
// own arguments through a re-genesis.
TEST(VagentLineageTest, RecordTermsSurviveRegenesis) {
  LineageHarness h;
  auto &a0         = h.arena();
  const auto agent = a0.makeCell("agent");
  writeLineageShape(a0, h.context->core, agent);
  auto vlog = h.context->core.vlog();
  const auto inner =
      vlog.makeTerm("Inner", {a0.makeScalarCell(std::int64_t{3})});
  const auto outer = vlog.makeRecord(
      "Outer", {zigzag::Argument{inner, "loc"},
                zigzag::Argument{a0.makeScalarCell(std::int64_t{9}), "n"}});
  ASSERT_TRUE(outer.has_value());
  const auto keys = h.context->core.findOrMintDimension("d.record-key");
  zigzag::expectWritten(
      a0.link(zigzag::rankTail(a0, agent, keys), keys, Posward, *outer));

  auto c1 = regenesisCycle(h.lineage, a0, agent, 0);
  ASSERT_TRUE(c1.has_value()) << (c1 ? "" : c1.error());
  auto &a1       = c1->context->arena;
  auto vlog1     = c1->context->core.vlog();
  const auto k1  = c1->context->core.findOrMintDimension("d.record-key");
  CellRef outer1 = noCell;
  for (const auto cell : zigzag::rankAfter(a1, c1->agentCell, k1))
    if (a1.textOf(cell) == "Outer") outer1 = cell;
  ASSERT_NE(outer1, noCell);
  ASSERT_EQ(vlog1.argumentsOf(outer1).size(), 2U);
  const auto loc = vlog1.fieldOf(outer1, "loc");
  const auto n   = vlog1.fieldOf(outer1, "n");
  ASSERT_TRUE(loc && n);
  EXPECT_EQ(a1.textOf(vlog1.deref(*loc)), "Inner");
  EXPECT_EQ(vlog1.argumentsOf(vlog1.deref(*loc)).size(), 1U);
  EXPECT_EQ(a1.asInt64(vlog1.deref(*n)).value_or(-1), 9);
  EXPECT_TRUE(checkLineageShape(a1, c1->context->core, c1->agentCell));
}

TEST(VagentLineageTest, MarkedRefSlotsRestateThroughRegenesis) {
  LineageHarness h;
  auto &a0 = h.arena();

  // A `var child` member ref: the scalar carries the member's arena
  // position behind the relocation mark, and the member itself has no
  // edge inbound from the agent — the harvest is the only thing that
  // reaches it. Pre-mark this Int64 went verbatim through promote and
  // the rebuilt arena read a dead position.
  const auto agent = a0.makeCell("agent");
  writeLineageShape(a0, h.context->core, agent);
  const auto member = a0.makeCell("child-member");
  const auto vars   = a0.dimensionNamed("d.vars").value();
  const auto values = a0.dimensionNamed("d.values").value();
  const auto record = a0.makeCell("child");
  zigzag::expectWritten(
      a0.link(record, values, Posward, refCell(a0, h.context->core, member)));
  zigzag::expectWritten(
      a0.link(zigzag::rankTail(a0, agent, vars), vars, Posward, record));

  auto c1 = regenesisCycle(h.lineage, a0, agent, 0);
  ASSERT_TRUE(c1.has_value()) << (c1 ? "" : c1.error());
  auto &a1 = c1->context->arena;

  const auto vars1   = a1.dimensionNamed("d.vars").value();
  const auto values1 = a1.dimensionNamed("d.values").value();
  CellRef rec1       = noCell;
  for (const auto cell : zigzag::rankAfter(a1, c1->agentCell, vars1)) {
    if (a1.textOf(cell) == "child") rec1 = cell;
  }
  ASSERT_NE(rec1, noCell) << "the d.vars record did not fold";
  const auto held = a1.linked(rec1, values1, Posward);
  ASSERT_TRUE(held.has_value());
  const auto named = referentOf(a1, *held);
  ASSERT_TRUE(named.has_value());

  // The slot restated: the Int64 names the member's persistent twin on
  // this fold, not the old ephemeral position (ephemeralBit set and
  // unreachable on a fresh context).
  const auto restated = *named;
  EXPECT_FALSE(zigzag::isEphemeral(restated))
      << "the member ref kept its ephemeral position across the fold";
  ASSERT_TRUE(a1.contains(restated));
  EXPECT_EQ(a1.textOf(restated), "child-member");
  // The holder is still a reference cell: the next cycle relocates it by what
  // it names.
  EXPECT_TRUE(a1.handleTarget(*held).has_value());
}

TEST(VagentLineageTest, VarSlotMemberRefRestatesThroughRegenesis) {
  LineageHarness h;
  auto &a0 = h.arena();

  // The shape storeVarRef's var.slot arm writes for `child := spawn
  // A()`: a stable holder on d.var-slot whose value is a reference
  // to the member — writeValue keeps the slot identity (fragment
  // bindings resolved it) and promote relocates the reference by what it
  // names, with no mark or manifest.
  const auto agent = a0.makeCell("agent");
  writeLineageShape(a0, h.context->core, agent);
  const auto member  = a0.makeCell("child-member");
  const auto vars    = a0.dimensionNamed("d.vars").value();
  const auto values  = a0.dimensionNamed("d.values").value();
  const auto slotDim = a0.dimensionNamed("d.var-slot").value();
  const auto record  = a0.makeCell("child");
  const auto holder  = a0.makeCell();
  zigzag::expectWritten(a0.link(record, values, Posward, holder));
  zigzag::expectWritten(a0.link(holder, slotDim, Posward, a0.makeCell()));
  h.context->core.writeValue(
      holder, 0, std::nullopt,
      zigzag::vortex::CellValue{zigzag::vortex::CellReference{member}});
  zigzag::expectWritten(
      a0.link(zigzag::rankTail(a0, agent, vars), vars, Posward, record));

  auto c1 = regenesisCycle(h.lineage, a0, agent, 0);
  ASSERT_TRUE(c1.has_value()) << (c1 ? "" : c1.error());
  auto &a1 = c1->context->arena;

  const auto vars1   = a1.dimensionNamed("d.vars").value();
  const auto values1 = a1.dimensionNamed("d.values").value();
  CellRef rec1       = noCell;
  for (const auto cell : zigzag::rankAfter(a1, c1->agentCell, vars1)) {
    if (a1.textOf(cell) == "child") rec1 = cell;
  }
  ASSERT_NE(rec1, noCell) << "the var record did not fold";
  const auto held = a1.linked(rec1, values1, Posward);
  ASSERT_TRUE(held.has_value());
  const auto named = a1.handleTarget(*held);
  ASSERT_TRUE(named.has_value()) << "the var.slot stayed a reference";
  const auto restated = *named;
  EXPECT_TRUE(a1.contains(restated))
      << "the var.slot's reference names a live cell on the new arena";
  if (a1.contains(restated)) {
    EXPECT_EQ(a1.textOf(restated), "child-member");
  }
}

TEST(VagentLineageTest, PidCellsSurviveRegenesis) {
  LineageHarness h;
  auto &a0         = h.arena();
  auto &core0      = h.context->core;
  const auto agent = a0.makeCell("agent");
  writeLineageShape(a0, core0, agent);
  const xanadu::identity::ActorPid pid{"n1:2", "3:c", 7, 9};
  const auto rec = varsRecord(a0, core0, agent, "pid", true);
  ASSERT_TRUE(rec);
  writePid(a0, core0, *rec, pid);

  auto c1 = regenesisCycle(h.lineage, a0, agent, 0);
  ASSERT_TRUE(c1.has_value()) << (c1 ? "" : c1.error());
  auto &a1 = c1->context->arena;
  const auto rec1 =
      varsRecord(a1, c1->context->core, c1->agentCell, "pid", false);
  ASSERT_TRUE(rec1) << "the pid record did not fold";
  EXPECT_EQ(readPid(a1, c1->context->core, *rec1), pid);
}

TEST(VagentLineageTest, SessionMintFilesOnceWithNoVisibleTwin) {
  LineageHarness h;
  auto &a0         = h.arena();
  const auto agent = a0.makeCell("agent");
  writeLineageShape(a0, h.context->core, agent);

  auto c1 = regenesisCycle(h.lineage, a0, agent, 0);
  ASSERT_TRUE(c1.has_value()) << (c1 ? "" : c1.error());
  auto &a1 = c1->context->arena;

  // A mid-session dim mint — the class filing exists to cover, since
  // the arena-local d.dims rank never carried it.
  const auto sessionDim = a1.ensureDimension("d.session-mint");
  const auto note       = a1.makeCell("note");
  zigzag::expectWritten(a1.link(c1->agentCell, sessionDim, Posward, note));

  auto c2 = regenesisCycle(h.lineage, a1, c1->agentCell, 0);
  ASSERT_TRUE(c2.has_value()) << (c2 ? "" : c2.error());

  // The once-only bound: exactly one rank cell reads "d.session-mint" —
  // the filed cell. The orphan twin (promote's mint of the ephemeral
  // arena cell) exists in the fold but is dimensionNamed-invisible.
  EXPECT_EQ(rankCountOf(*c2->fold, h.lineage, "d.session-mint"), 1U);
  auto &a2         = c2->context->arena;
  const auto filed = a2.dimensionNamed("d.session-mint");
  ASSERT_TRUE(filed.has_value());
  EXPECT_FALSE(zigzag::isEphemeral(*filed))
      << "the name resolved an ephemeral twin, not the filed cell";

  // Now the durable arm: an edge naming the *filed* dim promotes
  // verbatim (a non-ephemeral endpoint maps to itself), so the
  // canonical cell carries rank-readable edges post-fold.
  const auto clean = a2.makeCell("clean");
  zigzag::expectWritten(a2.link(c2->agentCell, *filed, Posward, clean));

  auto c3 = regenesisCycle(h.lineage, a2, c2->agentCell, 0);
  ASSERT_TRUE(c3.has_value()) << (c3 ? "" : c3.error());
  auto &a3 = c3->context->arena;

  // The filed ref is persistent — the same CellRef names it here.
  std::optional<CellRef> reached;
  for (const auto cell : zigzag::rankAfter(a3, c3->agentCell, *filed)) {
    if (a3.textOf(cell) == "clean") reached = cell;
  }
  EXPECT_TRUE(reached.has_value())
      << "an edge on the filed dim did not ride the fold";
  // And the whole rank stays one-cell-per-name across three folds.
  for (const auto &[name, count] : rankNameCounts(*c3->fold, h.lineage)) {
    EXPECT_EQ(count, 1U) << name;
  }
}

TEST(VagentLineageTest, LearnedClauseCallsLearnedMethodAcrossFolds) {
  LineageHarness h;
  auto &a0 = h.arena();

  // A patch-installed shape: the agent's d.patch entry holds a clause
  // that calls a learned method — clause --d.ref--> symbol, symbol's
  // +d.values naming its entry body (a module symbol's shape). Every cell
  // starts ephemeral; the whole graph is what promote folds.
  const auto agent = a0.makeCell("agent");
  writeLineageShape(a0, h.context->core, agent);
  const auto patch  = a0.dimensionNamed("d.patch").value();
  const auto code   = a0.dimensionNamed("d.code").value();
  const auto ref    = a0.dimensionNamed("d.ref").value();
  const auto values = a0.dimensionNamed("d.values").value();

  const auto patchCell = a0.makeCell("patch:0");
  const auto clause    = a0.makeCell("clause:learned");
  const auto method    = a0.makeCell("sym:method");
  const auto entry0    = a0.makeCell("entry:0");
  const auto vars      = a0.dimensionNamed("d.vars").value();
  zigzag::expectWritten(
      a0.link(zigzag::rankTail(a0, agent, patch), patch, Posward, patchCell));
  zigzag::expectWritten(a0.link(patchCell, code, Posward, clause));
  zigzag::expectWritten(a0.link(clause, ref, Posward, method));
  zigzag::expectWritten(a0.link(method, values, Posward, entry0));
  // The symbol also lives on the agent's own vars rank — the export
  // surface. A repoint under an unmodified persistent prefix is NOT
  // promote-visible (the walk prunes unshadowed base cells), which is
  // why the rebind targets the rank one hop off the root.
  zigzag::expectWritten(
      a0.link(zigzag::rankTail(a0, agent, vars), vars, Posward, method));

  auto c1 = regenesisCycle(h.lineage, a0, agent, 0);
  ASSERT_TRUE(c1.has_value()) << (c1 ? "" : c1.error());
  auto &a1 = c1->context->arena;

  // After one fold every member names a persistent cell — durable
  // identity, the property the second re-genesis loses when a
  // re-linking implementation drops patch:<n>.
  const auto patch1  = a1.dimensionNamed("d.patch").value();
  const auto code1   = a1.dimensionNamed("d.code").value();
  const auto ref1    = a1.dimensionNamed("d.ref").value();
  const auto values1 = a1.dimensionNamed("d.values").value();
  CellRef patchC1 = noCell, clause1 = noCell, method1 = noCell;
  for (const auto cell : zigzag::rankAfter(a1, c1->agentCell, patch1)) {
    if (a1.textOf(cell) == "patch:0") patchC1 = cell;
  }
  ASSERT_NE(patchC1, noCell) << "the d.patch entry did not fold";
  clause1 = a1.linked(patchC1, code1, Posward).value_or(noCell);
  ASSERT_NE(clause1, noCell);
  method1 = a1.linked(clause1, ref1, Posward).value_or(noCell);
  ASSERT_NE(method1, noCell);
  const auto held0 = a1.linked(method1, values1, Posward);
  ASSERT_TRUE(held0.has_value());
  EXPECT_EQ(a1.textOf(*held0), "entry:0");

  // The learned method's body is repointed — a session mutation on a
  // now-persistent symbol — then a SECOND re-genesis must still find
  // the patch, the clause, and the new body.
  const auto entry1 = a1.makeCell("entry:1");
  zigzag::expectWritten(a1.link(method1, values1, Posward, entry1));

  auto c2 = regenesisCycle(h.lineage, a1, c1->agentCell, 0);
  ASSERT_TRUE(c2.has_value()) << (c2 ? "" : c2.error());
  auto &a2           = c2->context->arena;
  const auto patch2  = a2.dimensionNamed("d.patch").value();
  const auto code2   = a2.dimensionNamed("d.code").value();
  const auto ref2    = a2.dimensionNamed("d.ref").value();
  const auto values2 = a2.dimensionNamed("d.values").value();

  CellRef patchC2 = noCell;
  for (const auto cell : zigzag::rankAfter(a2, c2->agentCell, patch2)) {
    if (a2.textOf(cell) == "patch:0") patchC2 = cell;
  }
  ASSERT_NE(patchC2, noCell) << "patch:0 lost at the second fold";
  const auto clause2 = a2.linked(patchC2, code2, Posward);
  ASSERT_TRUE(clause2.has_value());
  const auto method2 = a2.linked(*clause2, ref2, Posward);
  ASSERT_TRUE(method2.has_value());
  const auto held1 = a2.linked(*method2, values2, Posward);
  ASSERT_TRUE(held1.has_value());
  EXPECT_EQ(a2.textOf(*held1), "entry:1")
      << "the repointed learned body did not ride the second fold";
}

TEST(VagentLineageTest, DimensionFieldRecipeReadsFiledDimRefAfterFold) {
  LineageHarness h;
  auto &a0 = h.arena();

  // A dimension-field recipe: an Int64 payload naming a DimRef. Only a
  // *filed* ref stays meaningful across the fold — promote translates
  // cells, never the integer's bits — so the session mint files in
  // cycle one, and the recipe records the persistent ref the name
  // resolved to after it.
  const auto agent = a0.makeCell("agent");
  writeLineageShape(a0, h.context->core, agent);
  const auto minted = a0.ensureDimension("d.recipe-target");
  const auto marker = a0.makeCell("marker");
  zigzag::expectWritten(a0.link(agent, minted, Posward, marker));

  auto c1 = regenesisCycle(h.lineage, a0, agent, 0);
  ASSERT_TRUE(c1.has_value()) << (c1 ? "" : c1.error());
  auto &a1 = c1->context->arena;

  // The name now resolves to its filed — persistent — cell.
  const auto filed = a1.dimensionNamed("d.recipe-target");
  ASSERT_TRUE(filed.has_value());
  ASSERT_FALSE(zigzag::isEphemeral(*filed));

  // Write the recipe in the fresh arena: an Int64 scalar naming the
  // filed DimRef, hung off the agent's d.recipe rank.
  const auto recipe1 = a1.dimensionNamed("d.recipe").value();
  const auto scalar  = a1.makeScalarCell(static_cast<std::int64_t>(*filed));
  zigzag::expectWritten(a1.link(zigzag::rankTail(a1, c1->agentCell, recipe1),
                                recipe1, Posward, scalar));

  auto c2 = regenesisCycle(h.lineage, a1, c1->agentCell, 0);
  ASSERT_TRUE(c2.has_value()) << (c2 ? "" : c2.error());
  auto &a2 = c2->context->arena;

  const auto recipe2 = a2.dimensionNamed("d.recipe").value();
  std::optional<CellRef> recipeScalar;
  for (const auto cell : zigzag::rankAfter(a2, c2->agentCell, recipe2)) {
    recipeScalar = cell;
  }
  ASSERT_TRUE(recipeScalar.has_value()) << "the recipe did not fold";
  const auto raw = a2.asInt64(*recipeScalar);
  ASSERT_TRUE(raw.has_value());

  // Int64(DimRef) — the same bits back, still naming the filed cell.
  const auto decoded = static_cast<CellRef>(*raw);
  ASSERT_FALSE(zigzag::isEphemeral(decoded))
      << "a recipe can only carry a filed dim — an ephemeral ref's "
         "bits name nothing after the fold";
  EXPECT_TRUE(a2.contains(decoded));
  EXPECT_EQ(decoded, *filed);
  EXPECT_EQ(a2.textOf(decoded), "d.recipe-target");
}

TEST(VagentLineageTest, RegenesisRefusesABaseOnAnotherStore) {
  LineageHarness h;
  xanadu::Store foreign;
  auto foreignFold = foreign.rebuildManifold(foreign.latest());
  zigzag::ArenaManifold alien(&foreignFold);
  const auto agent = alien.makeCell("agent");

  auto refused = regenesisCycle(h.lineage, alien, agent, 0);
  EXPECT_FALSE(refused.has_value());
}

TEST(VagentLineageTest, RegenesisRefusesAnAlienRoot) {
  LineageHarness h;
  std::ignore = h.arena().makeCell("agent");
  // An arena-shaped ref with no slot: denseOf is index arithmetic, so a
  // *foreign* arena's cell could alias a live index and is not
  // distinguishable here — but an index this arena never minted is, and
  // promote's contains() is the boundary that says so.
  const auto alien = ArenaManifold::refOf(
      static_cast<std::uint32_t>(h.arena().cellCount()) + 64);
  auto refused = regenesisCycle(h.lineage, h.arena(), alien, 0);
  EXPECT_FALSE(refused.has_value());
}

// ---- executor-on-lineage: durable refs written by a real turn -------------

/// The executor's Tick-shaped ActorExecution over the harness context —
/// the same envelope the mesh grant carries.
zigzag::vortex::mesh::ActorExecution
tickOn(zigzag::vortex::WorkerContext &ctx) {
  zigzag::vortex::mesh::ActorExecution exec;
  exec.pid   = xanadu::identity::ActorPid{"worker", "agent", 1, 1};
  exec.grant = zigzag::vortex::mesh::ActorGrant{.programRef      = "sha256:p",
                                                .baseRef         = "sha256:b",
                                                .maxInstructions = 100'000,
                                                .maxCells        = 10'000};
  xanadu::identity::ActorMessage msg;
  msg.type      = xanadu::identity::MessageType::ActorSend;
  msg.requestId = "req-1";
  msg.value     = "Tick";
  exec.message  = std::move(msg);
  exec.cursor   = ctx.vm.spawnCursor(
      ctx.vm.mintOpcode(zigzag::vortex::OpcodeKind::Halt), "actor");
  return exec;
}

/// The +d.values cell of `key`'s record on `owner` — noCell when the
/// record or its value arm is absent.
CellRef fieldValue(ArenaManifold &arena, zigzag::vortex::VortexCore &core,
                   CellRef owner, std::string_view key) {
  const auto rec = varsRecord(arena, core, owner, key, false);
  if (!rec) return noCell;
  return arena.linked(*rec, core.dims().values, Posward).value_or(noCell);
}

TEST(VagentLineageTest, DelegatedRestorerRefsSurviveRegenesis) {
  LineageHarness h;
  auto &ctx = *h.context;

  // Tick adopts the maintain goal; the empty belief bank fires the
  // restorer as a delegated subgoal in the same settle, and the
  // restorer's plan parks on the await. Both intentions carry marked
  // ref fields (delegator/goal/plan) minted this session — ephemeral,
  // so only a marked position survives the fold.
  auto artifacts = compileArtifacts(
      "module demo\nevent Tick\nevent Go\n"
      "predicate flag()\n"
      "goal Keep(v: Int) maintain { holds believes flag() from self }\n"
      "agent A {\n"
      "  on Tick { adopt Keep(4) }\n"
      "  plan p for Keep { await Go as g within 99s }\n"
      "}");
  if (!artifacts)
    for (const auto &d : artifacts.error())
      fprintf(stderr, "frontend %zu:%zu: %s\n", d.loc.line, d.loc.column,
              d.detail.c_str());
  ASSERT_TRUE(artifacts.has_value());
  auto image =
      test::lowerRegistered(artifacts->program, ctx.core, ctx.vm, {},
                            &artifacts->expansion, &artifacts->fragmentInfo);
  if (!image)
    for (const auto &d : image.error())
      fprintf(stderr, "lower %zu:%zu: %s\n", d.loc.line, d.loc.column,
              d.detail.c_str());
  ASSERT_TRUE(image.has_value());

  VagentExecutor exec;
  ASSERT_TRUE(exec(tickOn(ctx), ctx));

  auto &a0          = ctx.arena;
  const auto iDim   = ctx.core.findOrMintDimension("d.intention");
  const auto parked = zigzag::rankAfter(a0, image->agentCell, iDim) |
                      std::ranges::to<std::vector>();
  ASSERT_EQ(parked.size(), 2u) << "monitor plus delegated restorer";

  // The restorer is the intention whose delegator names the monitor —
  // the setIntentionRef write.
  CellRef restorer = noCell, monitor = noCell;
  for (const auto i : parked) {
    const auto delegator = fieldValue(a0, ctx.core, i, "delegator");
    if (delegator != noCell && referentOf(a0, delegator).value_or(0) != 0) {
      restorer = i;
    } else {
      monitor = i;
    }
  }
  ASSERT_NE(restorer, noCell);
  ASSERT_NE(monitor, noCell);

  // Pre-fold: the goal/plan fields are marked refs — adoptGoal's
  // refCell writes — and the restorer's delegator marks the monitor.
  for (const auto i : {monitor, restorer}) {
    for (const std::string_view key : {"goal", "plan"}) {
      const auto value = fieldValue(a0, ctx.core, i, key);
      ASSERT_NE(value, noCell) << key;
      EXPECT_TRUE(a0.handleTarget(value).has_value())
          << "intention field " << key << " is not a reference cell";
    }
  }

  auto c1 = regenesisCycle(h.lineage, a0, image->agentCell, 0);
  ASSERT_TRUE(c1.has_value()) << (c1 ? "" : c1.error());
  auto &a1 = c1->context->arena;

  const auto iDim1 = a1.dimensionNamed("d.intention").value();
  const auto twins = zigzag::rankAfter(a1, c1->agentCell, iDim1) |
                     std::ranges::to<std::vector>();
  ASSERT_EQ(twins.size(), 2u);

  CellRef restorer1 = noCell, monitor1 = noCell;
  for (const auto i : twins) {
    const auto delegator = fieldValue(a1, c1->context->core, i, "delegator");
    if (delegator != noCell && referentOf(a1, delegator).value_or(0) != 0) {
      restorer1 = i;
    } else {
      monitor1 = i;
    }
  }
  ASSERT_NE(restorer1, noCell);
  ASSERT_NE(monitor1, noCell);

  // The delegator arm restated to the monitor's twin — not verbatim,
  // not dead.
  const auto delegator1 =
      fieldValue(a1, c1->context->core, restorer1, "delegator");
  ASSERT_NE(delegator1, noCell);
  const auto named = referentOf(a1, delegator1);
  ASSERT_TRUE(named.has_value());
  EXPECT_EQ(*named, monitor1);

  // Both intentions' goal field restates to the Keep symbol's twin —
  // the folded position names a live cell whose content is the name.
  for (const auto i : {monitor1, restorer1}) {
    const auto goal = fieldValue(a1, c1->context->core, i, "goal");
    ASSERT_NE(goal, noCell);
    const auto pos = referentOf(a1, goal);
    ASSERT_TRUE(pos.has_value());
    const auto referent = *pos;
    ASSERT_TRUE(a1.contains(referent))
        << "the folded goal position names a dead cell";
    EXPECT_EQ(a1.textOf(referent), "Keep");
    const auto plan = fieldValue(a1, c1->context->core, i, "plan");
    ASSERT_NE(plan, noCell);
    const auto planPos = referentOf(a1, plan);
    ASSERT_TRUE(planPos.has_value());
    EXPECT_TRUE(a1.contains(*planPos))
        << "the folded plan position names a dead cell";
  }
}

TEST(VagentLineageTest, AdoptResultSlotRestatesThroughRegenesis) {
  LineageHarness h;
  auto &ctx = *h.context;

  // `task := adopt` is the real storeVarRef path: the hoisted result
  // binding writes the child intention's position through the var.slot
  // holder as a reference cell — the shape the earlier test mints
  // by hand, driven here by an actual turn.
  auto artifacts =
      compileArtifacts("module demo\nevent Tick\nevent Go { x: Int, y: Int }\n"
                       "goal Work() perform\n"
                       "agent A {\n"
                       "  var task: Intention := none\n"
                       "  on Tick { task := adopt Work() }\n"
                       "  plan p for Work { await Go as g within 99s }\n"
                       "}");
  if (!artifacts)
    for (const auto &d : artifacts.error())
      fprintf(stderr, "frontend %zu:%zu: %s\n", d.loc.line, d.loc.column,
              d.detail.c_str());
  ASSERT_TRUE(artifacts.has_value());
  auto image =
      test::lowerRegistered(artifacts->program, ctx.core, ctx.vm, {},
                            &artifacts->expansion, &artifacts->fragmentInfo);
  ASSERT_TRUE(image.has_value());

  VagentExecutor exec;
  ASSERT_TRUE(exec(tickOn(ctx), ctx));

  auto &a0       = ctx.arena;
  const auto rec = varsRecord(a0, ctx.core, image->agentCell, "task", false);
  ASSERT_TRUE(rec.has_value());
  const auto slot = a0.linked(*rec, ctx.core.dims().values, Posward);
  ASSERT_TRUE(slot.has_value());

  // The parked intention is the holder's referent.
  const auto iDim   = ctx.core.findOrMintDimension("d.intention");
  const auto parked = zigzag::rankAfter(a0, image->agentCell, iDim) |
                      std::ranges::to<std::vector>();
  ASSERT_EQ(parked.size(), 1u);
  const auto held = a0.handleTarget(*slot);
  ASSERT_TRUE(held.has_value());
  EXPECT_EQ(*held, parked.front());
  EXPECT_TRUE(a0.handleTarget(*slot).has_value())
      << "storeVarRef left the var.slot holder as a number";

  auto c1 = regenesisCycle(h.lineage, a0, image->agentCell, 0);
  ASSERT_TRUE(c1.has_value()) << (c1 ? "" : c1.error());
  auto &a1 = c1->context->arena;

  const auto rec1 =
      varsRecord(a1, c1->context->core, c1->agentCell, "task", false);
  ASSERT_TRUE(rec1.has_value()) << "the var record did not fold";
  const auto slot1 =
      a1.linked(*rec1, a1.dimensionNamed("d.values").value(), Posward);
  ASSERT_TRUE(slot1.has_value());
  const auto restated = a1.handleTarget(*slot1);
  ASSERT_TRUE(restated.has_value());
  const auto intention1 =
      zigzag::rankAfter(a1, c1->agentCell,
                        a1.dimensionNamed("d.intention").value()) |
      std::ranges::to<std::vector>();
  ASSERT_EQ(intention1.size(), 1u);
  EXPECT_EQ(*restated, intention1.front())
      << "the slot names the intention's twin, not a dead position";
}

TEST(VagentLineageTest, CapcallRefResultRestatesThroughRegenesis) {
  LineageHarness h;
  auto &ctx = *h.context;

  // `let r := Nav.probe()` drives the real boundary: runFragment
  // renders the method's Ping result as a bare Int64 — the record
  // term's position — and only the head's declared type says it is a
  // ref. Unmarked it dead-reads verbatim through the fold.
  auto artifacts = compileArtifacts(
      "module demo\nevent Tick\nevent Done\nevent Ping { x: Int }\n"
      "capacity Nav { def probe(): Ping }\n"
      "skill W implements Nav {\n"
      "  def probe(): Ping { Ping{x: 7} }\n"
      "}\n"
      "goal Work() perform\n"
      "agent A {\n"
      "  uses Nav\n"
      "  on Tick { adopt Work() }\n"
      "  plan p for Work { install W()\n"
      "                    let r := Nav.probe()\n"
      "                    emit Done{} }\n"
      "}");
  if (!artifacts)
    for (const auto &d : artifacts.error())
      fprintf(stderr, "frontend %zu:%zu: %s\n", d.loc.line, d.loc.column,
              d.detail.c_str());
  ASSERT_TRUE(artifacts.has_value());
  auto image =
      test::lowerRegistered(artifacts->program, ctx.core, ctx.vm, {},
                            &artifacts->expansion, &artifacts->fragmentInfo);
  ASSERT_TRUE(image.has_value());

  VagentExecutor exec;
  ASSERT_TRUE(exec(tickOn(ctx), ctx)); // adopt + install
  auto wake = tickOn(ctx);
  wake.message.reset();
  ASSERT_TRUE(exec(wake, ctx)); // capcall binds r
  auto wake2 = tickOn(ctx);
  wake2.message.reset();
  ASSERT_TRUE(exec(wake2, ctx)); // emit Done

  auto &a0       = ctx.arena;
  const auto rec = varsRecord(a0, ctx.core, image->agentCell, "r", false);
  ASSERT_TRUE(rec.has_value());
  const auto value = a0.linked(*rec, ctx.core.dims().values, Posward);
  ASSERT_TRUE(value.has_value());
  const auto pos = referentOf(a0, *value);
  ASSERT_TRUE(pos.has_value());
  const auto referent = *pos;
  ASSERT_TRUE(a0.contains(referent))
      << "the produced Ping term position names a live cell";
  EXPECT_EQ(a0.textOf(referent), "Ping");
  EXPECT_TRUE(a0.handleTarget(*value).has_value())
      << "a ref-typed capcall result must ride the manifest";

  auto c1 = regenesisCycle(h.lineage, a0, image->agentCell, 0);
  ASSERT_TRUE(c1.has_value()) << (c1 ? "" : c1.error());
  auto &a1 = c1->context->arena;

  const auto rec1 =
      varsRecord(a1, c1->context->core, c1->agentCell, "r", false);
  ASSERT_TRUE(rec1.has_value()) << "the var record did not fold";
  const auto value1 =
      a1.linked(*rec1, a1.dimensionNamed("d.values").value(), Posward);
  ASSERT_TRUE(value1.has_value());
  const auto restated = referentOf(a1, *value1);
  ASSERT_TRUE(restated.has_value());
  const auto twin = *restated;
  ASSERT_TRUE(a1.contains(twin))
      << "the folded r names a dead position — the mark was not restated";
}

TEST(VagentLineageTest, CapcallCodeResultRestatesThroughRegenesis) {
  LineageHarness h;
  auto &ctx = *h.context;

  // `def probe(): Code<Int> { code"…" }` — the literal's fragment
  // record lives in the expansion's table, so the method body emits
  // through it only because lowerProgram threads the tables. Without
  // them the body silently stubs to () and `r` binds "".
  auto artifacts =
      compileArtifacts("module demo\nevent Tick\nevent Done\n"
                       "capacity Nav { def probe(): Code<Int> }\n"
                       "skill W implements Nav {\n"
                       "  def probe(): Code<Int> { code\"1 + 2\" }\n"
                       "}\n"
                       "goal Work() perform\n"
                       "agent A {\n"
                       "  uses Nav\n"
                       "  on Tick { adopt Work() }\n"
                       "  plan p for Work { install W()\n"
                       "                    let r := Nav.probe()\n"
                       "                    emit Done{} }\n"
                       "}");
  if (!artifacts)
    for (const auto &d : artifacts.error())
      fprintf(stderr, "frontend %zu:%zu: %s\n", d.loc.line, d.loc.column,
              d.detail.c_str());
  ASSERT_TRUE(artifacts.has_value());
  auto image =
      test::lowerRegistered(artifacts->program, ctx.core, ctx.vm, {},
                            &artifacts->expansion, &artifacts->fragmentInfo);
  ASSERT_TRUE(image.has_value());

  VagentExecutor exec;
  ASSERT_TRUE(exec(tickOn(ctx), ctx)); // adopt + install
  auto wake = tickOn(ctx);
  wake.message.reset();
  ASSERT_TRUE(exec(wake, ctx)); // capcall binds r
  auto wake2 = tickOn(ctx);
  wake2.message.reset();
  ASSERT_TRUE(exec(wake2, ctx)); // emit Done

  auto &a0       = ctx.arena;
  const auto rec = varsRecord(a0, ctx.core, image->agentCell, "r", false);
  ASSERT_TRUE(rec.has_value());
  const auto value = a0.linked(*rec, ctx.core.dims().values, Posward);
  ASSERT_TRUE(value.has_value());
  const auto pos = referentOf(a0, *value);
  ASSERT_TRUE(pos.has_value())
      << "a code\"…\" result emits its namedRef head position, not ''";
  const auto referent = *pos;
  ASSERT_TRUE(a0.contains(referent))
      << "the produced code literal head position names a live cell";
  EXPECT_TRUE(
      a0.linked(referent, ctx.core.findOrMintDimension("d.entry"), Posward)
          .has_value())
      << "the referent is the literal's emitted head";
  EXPECT_TRUE(a0.handleTarget(*value).has_value())
      << "a ref-typed capcall result must ride the manifest";

  auto c1 = regenesisCycle(h.lineage, a0, image->agentCell, 0);
  ASSERT_TRUE(c1.has_value()) << (c1 ? "" : c1.error());
  auto &a1 = c1->context->arena;

  const auto rec1 =
      varsRecord(a1, c1->context->core, c1->agentCell, "r", false);
  ASSERT_TRUE(rec1.has_value()) << "the var record did not fold";
  const auto value1 =
      a1.linked(*rec1, a1.dimensionNamed("d.values").value(), Posward);
  ASSERT_TRUE(value1.has_value());
  const auto restated = referentOf(a1, *value1);
  ASSERT_TRUE(restated.has_value());
  const auto twin = *restated;
  ASSERT_TRUE(a1.contains(twin))
      << "the folded r names a dead position — the mark was not restated";
}

TEST(VagentLineageTest, RunSeesEnclosingLetLocals) {
  LineageHarness h;
  auto &ctx = *h.context;

  // `probe`'s body runs a code literal that names `x`, a let-local of
  // that same body, and declares parameter `n`. Expand mints cap$0 →
  // x; the env join resolves it through the frame-local overlay to
  // the caller's own slot cell, and the capture slot reads the live
  // value at run time. `run(c, [4])` also exercises RunCall's
  // descriptor-arity + name-binding half — n=4, x=5 → 9.
  auto artifacts =
      compileArtifacts("module demo\nimport std:meta\nevent Tick\nevent Done\n"
                       "capacity Nav { def probe(): Int }\n"
                       "skill W implements Nav {\n"
                       "  def probe(): Int {\n"
                       "    let x := 5;\n"
                       "    let c := code\"n: Int | n + x\";\n"
                       "    run(c, [4])\n"
                       "  }\n"
                       "}\n"
                       "goal Work() perform\n"
                       "agent A {\n"
                       "  uses Nav\n"
                       "  on Tick { adopt Work() }\n"
                       "  plan p for Work { install W()\n"
                       "                    let r := Nav.probe()\n"
                       "                    emit Done{} }\n"
                       "}");
  ASSERT_TRUE(artifacts.has_value());
  auto image =
      test::lowerRegistered(artifacts->program, ctx.core, ctx.vm, {},
                            &artifacts->expansion, &artifacts->fragmentInfo);
  if (!image)
    for (const auto &d : image.error())
      fprintf(stderr, "lower %zu:%zu: %s\n", d.loc.line, d.loc.column,
              d.detail.c_str());
  ASSERT_TRUE(image.has_value());
  EXPECT_THAT(image->stubbed, ::testing::IsEmpty());

  VagentExecutor exec;
  ASSERT_TRUE(exec(tickOn(ctx), ctx)); // adopt + install
  auto wake = tickOn(ctx);
  wake.message.reset();
  ASSERT_TRUE(exec(wake, ctx)); // capcall binds r
  auto wake2 = tickOn(ctx);
  wake2.message.reset();
  ASSERT_TRUE(exec(wake2, ctx)); // emit Done

  auto &a0       = ctx.arena;
  const auto rec = varsRecord(a0, ctx.core, image->agentCell, "r", false);
  ASSERT_TRUE(rec.has_value());
  const auto value = a0.linked(*rec, ctx.core.dims().values, Posward);
  ASSERT_TRUE(value.has_value());
  const auto pos = referentOf(a0, *value);
  ASSERT_TRUE(pos.has_value())
      << "a run() result must surface as the bound scalar, not ''";
  EXPECT_EQ(*pos, 9)
      << "run(c, [4]) must bind n by descriptor name and evaluate "
         "x's let-local value — 4 + 5";
}

TEST(VagentLineageTest, RunSeesOwnerFieldCaptures) {
  LineageHarness h;
  auto &ctx = *h.context;

  // `probe`'s literal names `v`, a skill var — expand mints cap$0 → v,
  // but no frame local or state binding knows `v`: it lives on the
  // installed instance's fields rank and resolves through $owner.
  // compileFragment gives the literal the member convention's trailing
  // $owner Cell parameter, and RunCall forwards the caller's own $owner
  // binding onto the callee's fresh vars rank — the callee's #RESOLVE
  // finds it there — while the env join marks cap$0 owner-relative: its
  // operand lowers to the same #FIND hop a bare `v` would, keyed on the
  // field's own name.
  auto artifacts =
      compileArtifacts("module demo\nimport std:meta\nevent Tick\nevent Done\n"
                       "capacity Nav { def probe(): Int }\n"
                       "skill W implements Nav {\n"
                       "  var v: Int := 7\n"
                       "  def probe(): Int {\n"
                       "    let c := code\"v + 1\"\n"
                       "    run(c)\n"
                       "  }\n"
                       "}\n"
                       "goal Work() perform\n"
                       "agent A {\n"
                       "  uses Nav\n"
                       "  on Tick { adopt Work() }\n"
                       "  plan p for Work { install W()\n"
                       "                    let r := Nav.probe()\n"
                       "                    emit Done{} }\n"
                       "}");
  ASSERT_TRUE(artifacts.has_value());
  auto image =
      test::lowerRegistered(artifacts->program, ctx.core, ctx.vm, {},
                            &artifacts->expansion, &artifacts->fragmentInfo);
  if (!image)
    for (const auto &d : image.error())
      fprintf(stderr, "lower %zu:%zu: %s\n", d.loc.line, d.loc.column,
              d.detail.c_str());
  ASSERT_TRUE(image.has_value());
  EXPECT_THAT(image->stubbed, ::testing::IsEmpty());

  VagentExecutor exec;
  ASSERT_TRUE(exec(tickOn(ctx), ctx)); // adopt + install
  auto wake = tickOn(ctx);
  wake.message.reset();
  ASSERT_TRUE(exec(wake, ctx)); // capcall binds r
  auto wake2 = tickOn(ctx);
  wake2.message.reset();
  ASSERT_TRUE(exec(wake2, ctx)); // emit Done

  auto &a0       = ctx.arena;
  const auto rec = varsRecord(a0, ctx.core, image->agentCell, "r", false);
  ASSERT_TRUE(rec.has_value());
  const auto value = a0.linked(*rec, ctx.core.dims().values, Posward);
  ASSERT_TRUE(value.has_value());
  const auto pos = referentOf(a0, *value);
  ASSERT_TRUE(pos.has_value())
      << "a run() result must surface as the bound scalar, not ''";
  EXPECT_EQ(*pos, 8)
      << "the literal's cap$0 must #FIND the installed W's v — 7 + 1";
}

TEST(VagentLineageTest, AgentVarCaptureKeepsTheVarEdge) {
  LineageHarness h;
  auto &ctx = *h.context;

  // An agent member's `var` lives state-side: cap$0 → v resolves to
  // the var record's cell through context.bindings — where the
  // clone-slot capture path's recipe record re-aims +d.values at the
  // holder and evicts the var record's own edge (the documented
  // state-side hazard at compiler.cpp's capName arm).
  auto artifacts =
      compileArtifacts("module demo\nimport std:meta\nevent Tick\nevent Done\n"
                       "goal Work() perform\n"
                       "agent A {\n"
                       "  var v: Int := 7\n"
                       "  def probe(): Int {\n"
                       "    let c := code\"v + 1\"\n"
                       "    run(c)\n"
                       "  }\n"
                       "  on Tick { adopt Work() }\n"
                       "  plan p for Work { let r := probe()\n"
                       "                    emit Done{} }\n"
                       "}");
  ASSERT_TRUE(artifacts.has_value());
  auto image =
      test::lowerRegistered(artifacts->program, ctx.core, ctx.vm, {},
                            &artifacts->expansion, &artifacts->fragmentInfo);
  ASSERT_TRUE(image.has_value());

  auto &a0       = ctx.arena;
  const auto rec = varsRecord(a0, ctx.core, image->agentCell, "v", false);
  ASSERT_TRUE(rec.has_value());
  const auto value = a0.linked(*rec, ctx.core.dims().values, Posward);
  ASSERT_TRUE(value.has_value())
      << "a cap$0 → v capture must not evict the var record's "
         "+d.values edge";
  const auto pos = referentOf(a0, *value);
  ASSERT_TRUE(pos.has_value());
  EXPECT_EQ(*pos, 7);
}

TEST(VagentLineageTest, MemberDefCallFromPlanAndHandler) {
  LineageHarness h;
  auto &ctx = *h.context;

  // `bump` is declared *after* both callsites: the member pre-pass
  // mints every def's head up front so a caller's emit binds it, and
  // the callee's own walk later fills that head in. Tick: v = 7 →
  // bump → v = 8; plan: the let r is frame-local, so v := r carries
  // the second call's result state-side — 8 + 1 = 9.
  auto artifacts =
      compileArtifacts("module demo\nimport std:meta\nevent Tick\nevent Done\n"
                       "goal Work() perform\n"
                       "agent A {\n"
                       "  var v: Int := 7\n"
                       "  on Tick { v := bump()\n"
                       "            adopt Work() }\n"
                       "  plan p for Work { let r := bump()\n"
                       "                    v := r\n"
                       "                    emit Done{} }\n"
                       "  def bump(): Int { v + 1 }\n"
                       "}");
  ASSERT_TRUE(artifacts.has_value());
  auto image =
      test::lowerRegistered(artifacts->program, ctx.core, ctx.vm, {},
                            &artifacts->expansion, &artifacts->fragmentInfo);
  if (!image)
    for (const auto &d : image.error())
      fprintf(stderr, "lower %zu:%zu: %s\n", d.loc.line, d.loc.column,
              d.detail.c_str());
  ASSERT_TRUE(image.has_value());
  EXPECT_THAT(image->stubbed, ::testing::IsEmpty());

  VagentExecutor exec;
  ASSERT_TRUE(exec(tickOn(ctx), ctx)); // v := bump(); adopt
  auto wake = tickOn(ctx);
  wake.message.reset();
  ASSERT_TRUE(exec(wake, ctx)); // let r := bump(); v := r
  auto wake2 = tickOn(ctx);
  wake2.message.reset();
  ASSERT_TRUE(exec(wake2, ctx)); // emit Done

  auto &a0       = ctx.arena;
  const auto rec = varsRecord(a0, ctx.core, image->agentCell, "v", false);
  ASSERT_TRUE(rec.has_value());
  const auto value = a0.linked(*rec, ctx.core.dims().values, Posward);
  ASSERT_TRUE(value.has_value());
  const auto pos = referentOf(a0, *value);
  ASSERT_TRUE(pos.has_value());
  // 9 — not 8 — proves both calls ran: the handler's bump() first
  // (v 7→8), then the plan's bump() saw the updated state (8→9).
  EXPECT_EQ(*pos, 9) << "handler and plan must each run bump()";
}

TEST(VagentLineageTest, MemberDefCallBindsTheCalleeHeadItself) {
  LineageHarness h;
  auto &ctx = *h.context;

  // The callsite precedes `bump`. Its RunCall and RunResume still name
  // bump's head itself, the cell the module symbol's +d.values names
  // and the one carrying +d.entry: VAgent resolved the member, so the
  // VM is handed a direct head and follows no symbol.
  auto artifacts = compileArtifacts("module demo\nevent Tick\n"
                                    "agent A {\n"
                                    "  var v: Int := 7\n"
                                    "  on Tick { v := bump() }\n"
                                    "  def bump(): Int { v + 1 }\n"
                                    "}");
  ASSERT_TRUE(artifacts.has_value());
  auto image =
      test::lowerRegistered(artifacts->program, ctx.core, ctx.vm, {},
                            &artifacts->expansion, &artifacts->fragmentInfo);
  ASSERT_TRUE(image.has_value());
  EXPECT_THAT(image->stubbed, ::testing::IsEmpty());

  auto &a0         = ctx.arena;
  const auto &dims = ctx.core.dims();
  std::optional<CellRef> head;
  for (const auto symbol : image->symbols)
    if (a0.textOf(symbol) == "bump")
      head = a0.linked(symbol, dims.values, Posward);
  ASSERT_TRUE(head.has_value());
  EXPECT_TRUE(
      a0.linked(*head, ctx.core.findOrMintDimension("d.entry"), Posward));

  const auto opsRecord = a0.linked(
      image->imageRecord, fragmentRecordDims(ctx.core).imageOps, Posward);
  ASSERT_TRUE(opsRecord.has_value());
  const auto opsHead = a0.linked(*opsRecord, dims.values, Posward);
  ASSERT_TRUE(opsHead.has_value());
  std::size_t namingOps = 0;
  for (const auto cell : zigzag::rankAfter(a0, *opsHead, dims.step)) {
    const auto op = a0.handleTarget(cell);
    ASSERT_TRUE(op.has_value());
    const auto kind = ctx.vm.getOpcodeKind(*op);
    if (kind != zigzag::vortex::OpcodeKind::RunCall &&
        kind != zigzag::vortex::OpcodeKind::RunResume)
      continue;
    ++namingOps;
    const auto inputs = ctx.core.inputsOf(*op);
    ASSERT_FALSE(inputs.empty());
    EXPECT_EQ(inputs.front(), *head);
  }
  EXPECT_EQ(namingOps, 2U) << "one RunCall and one RunResume";

  VagentExecutor exec;
  ASSERT_TRUE(exec(tickOn(ctx), ctx));
  const auto rec = varsRecord(a0, ctx.core, image->agentCell, "v", false);
  ASSERT_TRUE(rec.has_value());
  const auto value = a0.linked(*rec, dims.values, Posward);
  ASSERT_TRUE(value.has_value());
  EXPECT_EQ(referentOf(a0, *value), std::optional<CellRef>{8});
}

TEST(VagentLineageTest, StaticVarSeedEvalsAfterMemberWalk) {
  LineageHarness h;
  auto &ctx = *h.context;

  // §5.5's deferred eval: `later` is declared *after* the var whose
  // initializer calls it — the drain runs once the member walk has
  // filled `later`'s head in, so the seed folds its real result, not a
  // placeholder.
  auto artifacts = compileArtifacts("module demo\nevent Tick\nevent Done\n"
                                    "goal Work() perform\n"
                                    "agent A {\n"
                                    "  var v: Int := static (later(21))\n"
                                    "  on Tick { adopt Work() }\n"
                                    "  plan p for Work { emit Done{} }\n"
                                    "  def later(n: Int): Int { n * 2 }\n"
                                    "}");
  ASSERT_TRUE(artifacts.has_value());
  auto image =
      test::lowerRegistered(artifacts->program, ctx.core, ctx.vm, {},
                            &artifacts->expansion, &artifacts->fragmentInfo);
  if (!image)
    for (const auto &d : image.error())
      fprintf(stderr, "lower %zu:%zu: %s\n", d.loc.line, d.loc.column,
              d.detail.c_str());
  ASSERT_TRUE(image.has_value());
  EXPECT_THAT(image->stubbed, ::testing::IsEmpty());

  auto &a0       = ctx.arena;
  const auto rec = varsRecord(a0, ctx.core, image->agentCell, "v", false);
  ASSERT_TRUE(rec.has_value());
  const auto value = a0.linked(*rec, ctx.core.dims().values, Posward);
  ASSERT_TRUE(value.has_value());
  const auto pos = referentOf(a0, *value);
  ASSERT_TRUE(pos.has_value());
  EXPECT_EQ(*pos, 42) << "var seed must fold later(21)*2 at drain";
}

TEST(VagentLineageTest, StaticOperandSeesClosedLetsAndCalls) {
  LineageHarness h;
  auto &ctx = *h.context;

  // Closed-name overlay: `let b := 5` mints a manifest cell the eval
  // reads, and `static (later(b))` runs the member `def` in the
  // compile arena — Tick folds b*10=50 + the call's 60 into v = 110.
  auto artifacts =
      compileArtifacts("module demo\nevent Tick\nevent Done\n"
                       "goal Work() perform\n"
                       "agent A {\n"
                       "  var v: Int := 0\n"
                       "  on Tick { let b := 5\n"
                       "            v := static (b * 10) + static (later(b))\n"
                       "            adopt Work() }\n"
                       "  plan p for Work { emit Done{} }\n"
                       "  def later(n: Int): Int { n * 12 }\n"
                       "}");
  ASSERT_TRUE(artifacts.has_value());
  auto image =
      test::lowerRegistered(artifacts->program, ctx.core, ctx.vm, {},
                            &artifacts->expansion, &artifacts->fragmentInfo);
  if (!image)
    for (const auto &d : image.error())
      fprintf(stderr, "lower %zu:%zu: %s\n", d.loc.line, d.loc.column,
              d.detail.c_str());
  ASSERT_TRUE(image.has_value());
  EXPECT_THAT(image->stubbed, ::testing::IsEmpty());

  VagentExecutor exec;
  ASSERT_TRUE(exec(tickOn(ctx), ctx)); // v := 50 + 60

  auto &a0       = ctx.arena;
  const auto rec = varsRecord(a0, ctx.core, image->agentCell, "v", false);
  ASSERT_TRUE(rec.has_value());
  const auto value = a0.linked(*rec, ctx.core.dims().values, Posward);
  ASSERT_TRUE(value.has_value());
  const auto pos = referentOf(a0, *value);
  ASSERT_TRUE(pos.has_value());
  EXPECT_EQ(*pos, 110) << "closed let and member call must each fold at drain";
}

TEST(VagentLineageTest, StaticEvalChainsStaticLets) {
  LineageHarness h;
  auto &ctx = *h.context;

  // `let x := static(…)` binds the placeholder itself — drained in
  // emit order, so the second eval reads the first's folded value.
  auto artifacts = compileArtifacts("module demo\nevent Tick\nevent Done\n"
                                    "goal Work() perform\n"
                                    "agent A {\n"
                                    "  var v: Int := 0\n"
                                    "  on Tick { let x := static (2 * 3)\n"
                                    "            let y := x\n"
                                    "            v := static (y + 1)\n"
                                    "            adopt Work() }\n"
                                    "  plan p for Work { emit Done{} }\n"
                                    "}");
  ASSERT_TRUE(artifacts.has_value());
  auto image =
      test::lowerRegistered(artifacts->program, ctx.core, ctx.vm, {},
                            &artifacts->expansion, &artifacts->fragmentInfo);
  if (!image)
    for (const auto &d : image.error())
      fprintf(stderr, "lower %zu:%zu: %s\n", d.loc.line, d.loc.column,
              d.detail.c_str());
  ASSERT_TRUE(image.has_value());
  EXPECT_THAT(image->stubbed, ::testing::IsEmpty());

  VagentExecutor exec;
  ASSERT_TRUE(exec(tickOn(ctx), ctx)); // v := 6 + 1

  auto &a0       = ctx.arena;
  const auto rec = varsRecord(a0, ctx.core, image->agentCell, "v", false);
  ASSERT_TRUE(rec.has_value());
  const auto value = a0.linked(*rec, ctx.core.dims().values, Posward);
  ASSERT_TRUE(value.has_value());
  const auto pos = referentOf(a0, *value);
  ASSERT_TRUE(pos.has_value());
  EXPECT_EQ(*pos, 7) << "chained static lets must drain in emission order";
}

TEST(VagentLineageTest, MemberDefCallBindsPositionalArgs) {
  LineageHarness h;
  auto &ctx = *h.context;

  // Positional args stage on the caller's +d.grab/+d.step rank and
  // RunCall binds them by the descriptor's +d.name labels — the same
  // convention dynamic run(c, […]) uses. `add` reads `v` state-side
  // inside its body, and `code"…"` inside `dbl` calls `add` too —
  // literals inherit the member walk's methods table through the
  // shared FragmentContext.
  auto artifacts =
      compileArtifacts("module demo\nimport std:meta\nevent Tick\nevent Done\n"
                       "goal Work() perform\n"
                       "agent A {\n"
                       "  var v: Int := 1\n"
                       "  var w: Int := 0\n"
                       "  def add(n: Int, m: Int): Int { n + m }\n"
                       "  def dbl(): Int { run(code\"add(10, 5)\") }\n"
                       "  on Tick { adopt Work() }\n"
                       "  plan p for Work { v := add(v, 41)\n"
                       "                    w := dbl()\n"
                       "                    emit Done{} }\n"
                       "}");
  ASSERT_TRUE(artifacts.has_value());
  auto image =
      test::lowerRegistered(artifacts->program, ctx.core, ctx.vm, {},
                            &artifacts->expansion, &artifacts->fragmentInfo);
  if (!image)
    for (const auto &d : image.error())
      fprintf(stderr, "lower %zu:%zu: %s\n", d.loc.line, d.loc.column,
              d.detail.c_str());
  ASSERT_TRUE(image.has_value());
  EXPECT_THAT(image->stubbed, ::testing::IsEmpty());

  VagentExecutor exec;
  ASSERT_TRUE(exec(tickOn(ctx), ctx)); // adopt
  for (int i = 0; i < 3; ++i) {
    auto wake = tickOn(ctx);
    wake.message.reset();
    ASSERT_TRUE(exec(wake, ctx));
  }

  auto &a0       = ctx.arena;
  const auto rec = varsRecord(a0, ctx.core, image->agentCell, "v", false);
  ASSERT_TRUE(rec.has_value());
  const auto value = a0.linked(*rec, ctx.core.dims().values, Posward);
  ASSERT_TRUE(value.has_value());
  const auto pos = referentOf(a0, *value);
  ASSERT_TRUE(pos.has_value());
  EXPECT_EQ(*pos, 42) << "add(v, 41) binds n=1, m=41 by descriptor name";

  const auto recQ = varsRecord(a0, ctx.core, image->agentCell, "w", false);
  ASSERT_TRUE(recQ.has_value());
  const auto valueQ = a0.linked(*recQ, ctx.core.dims().values, Posward);
  ASSERT_TRUE(valueQ.has_value());
  const auto posQ = a0.asInt64(*valueQ);
  ASSERT_TRUE(posQ.has_value());
  EXPECT_EQ(*posQ, 15) << "a literal's add(10, 5) resolves the same way";
}

TEST(VagentLineageTest, MemberDefCallRefusesOutsideAgentScope) {
  LineageHarness h;
  auto &ctx = *h.context;

  // The methods table is agent-scoped: `helper()` inside a skill body
  // resolves at the checker (skills carry their own member defs) but
  // must not bind the agent's flat-name table at lowering — the skill
  // walk keeps the table empty, so probe's head files under stubbed
  // rather than resolving `helper()` to the agent's `helper` — skill
  // methods dispatch through `S.m` capcall instead.
  auto artifacts =
      compileArtifacts("module demo\nimport std:meta\nevent Tick\nevent Done\n"
                       "capacity Nav { def probe(): Int }\n"
                       "skill W implements Nav {\n"
                       "  def helper(): Int { 1 }\n"
                       "  def probe(): Int { helper() }\n"
                       "}\n"
                       "goal Work() perform\n"
                       "agent A {\n"
                       "  def helper(): Int { 2 }\n"
                       "  on Tick { adopt Work() }\n"
                       "  plan p for Work { emit Done{} }\n"
                       "}");
  ASSERT_TRUE(artifacts.has_value());
  auto image =
      test::lowerRegistered(artifacts->program, ctx.core, ctx.vm, {},
                            &artifacts->expansion, &artifacts->fragmentInfo);
  ASSERT_TRUE(image.has_value());
  EXPECT_THAT(image->stubbed, ::testing::Contains("probe"))
      << "a flat helper() inside a skill body must stub probe's head, "
         "not bind the agent's helper";
}

// A field naming a cell is a reference cell, which promote relocates by what it
// names.
CellRef referenceTo(ArenaManifold &arena, zigzag::vortex::VortexCore &,
                    CellRef target) {
  return zigzag::vortex::makeReferenceCell(
      arena, zigzag::vortex::CellReference{target});
}

TEST(
    VagentLineageTest,
    ScopedRelocationHarvestExcludesDetachedSubgraphsAndPreservesMultiHopChains) {
  LineageHarness h;
  auto &a0    = h.arena();
  auto &core0 = h.context->core;
  // Fields hang on the record-key rank, as varsRecord files them.
  const auto vars  = recordKeyDim(core0);
  const auto vals  = a0.dimensionNamed("d.values").value();
  const auto reloc = core0.findOrMintDimension("d.mesh.relocation");

  const auto attachVar = [](ArenaManifold &arena, DimRef varsDim,
                            DimRef valuesDim, CellRef owner,
                            std::string_view key, CellRef slot) {
    const auto rec = arena.makeCell(key);
    zigzag::expectWritten(arena.link(rec, valuesDim, Posward, slot));
    zigzag::expectWritten(arena.link(zigzag::rankTail(arena, owner, varsDim),
                                     varsDim, Posward, rec));
    return rec;
  };

  // Agent subgraph with a 4-hop transitive relocation chain mixing marked
  // Int64 and OpHandle slots; none of the hop targets have zigzag edges from
  // `agent`, so only fixed-point harvesting reaches them.
  const auto agent = a0.makeCell("agent");
  writeLineageShape(a0, core0, agent);
  const auto hop1Target = a0.makeCell("hop1-node");
  const auto hop2Target = a0.makeCell("hop2-node");
  const auto hop3Target = a0.makeCell("hop3-node");
  const auto hop4Target = a0.makeCell("hop4-leaf");

  attachVar(a0, vars, vals, agent, "hop1", referenceTo(a0, core0, hop1Target));
  attachVar(a0, vars, vals, hop1Target, "hop2",
            referenceTo(a0, core0, hop2Target));
  const auto hop3Handle = a0.makeCell();
  zigzag::expectWritten(
      a0.setValueBits(hop3Handle, xanadu::ValueKind::OpHandle,
                      static_cast<std::uint64_t>(hop3Target)));
  zigzag::expectWritten(
      a0.link(hop3Handle, reloc, Posward, a0.makeCell("cell")));
  attachVar(a0, vars, vals, hop2Target, "hop3", hop3Handle);
  attachVar(a0, vars, vals, hop3Target, "hop4",
            referenceTo(a0, core0, hop4Target));

  // Detached VortexStdLib-like ephemeral subgraph carrying relocation marks
  // outside `agent`'s closure — larger than the tight `maxOps` budget below so
  // an arena-wide harvest would both pull it in and overflow PromotionBudget.
  const auto plantDetached = [&](ArenaManifold &arena,
                                 zigzag::vortex::VortexCore &core,
                                 std::string_view tag) {
    const auto vDim   = recordKeyDim(core);
    const auto valDim = arena.dimensionNamed("d.values").value();
    const auto sDim   = arena.dimensionNamed("d.step").value();
    const auto mod =
        arena.makeCell(std::string{"detached-mod-"} + std::string{tag});
    const auto head =
        arena.makeCell(std::string{"detached-payload-"} + std::string{tag});
    CellRef tail = head;
    for (int i = 0; i < 120; ++i) {
      const auto node =
          arena.makeCell(std::format("detached-node-{}-{}", tag, i));
      zigzag::expectWritten(arena.link(tail, sDim, Posward, node));
      tail = node;
    }
    attachVar(arena, vDim, valDim, mod, "ref", referenceTo(arena, core, head));
    // Also plant an unlinked standalone marked refCell pointing to a detached
    // target cell.
    const auto stray =
        arena.makeCell(std::string{"detached-stray-"} + std::string{tag});
    std::ignore = referenceTo(arena, core, stray);
  };
  plantDetached(a0, core0, "c1");

  constexpr std::uint32_t kTightBudget = 64;
  auto c1 = regenesisCycle(h.lineage, a0, agent, 0, kTightBudget);
  ASSERT_TRUE(c1.has_value())
      << "detached relocation marks must not count against agentRoot's "
         "PromotionBudget: "
      << (c1 ? "" : c1.error());

  // Verify no detached cell entered the promoted fold.
  const auto expectNoDetached = [&](const zigzag::Manifold &fold) {
    const auto opCount = static_cast<CellRef>(h.lineage.segmentedOps().size());
    for (CellRef ref = 0; ref < opCount; ++ref) {
      if (!fold.contains(ref)) continue;
      const auto text = fold.textOf(ref, h.lineage);
      EXPECT_FALSE(text.starts_with("detached-"))
          << "detached cell leaked into fold: " << text;
    }
  };
  expectNoDetached(*c1->fold);

  // Verify the entire 4-hop chain promoted and restated cleanly.
  auto &a1                = c1->context->arena;
  auto &core1             = c1->context->core;
  const auto followIntRef = [&](CellRef owner, std::string_view key,
                                std::string_view expectedText) -> CellRef {
    const auto slot = fieldValue(a1, core1, owner, key);
    EXPECT_NE(slot, noCell) << key;
    if (slot == noCell) return noCell;
    const auto named = a1.handleTarget(slot);
    EXPECT_TRUE(named.has_value()) << key;
    if (!named) return noCell;
    const auto target = *named;
    EXPECT_FALSE(zigzag::isEphemeral(target)) << key;
    EXPECT_TRUE(a1.contains(target)) << key;
    if (!a1.contains(target)) return noCell;
    EXPECT_EQ(a1.textOf(target), expectedText) << key;
    return target;
  };

  const CellRef h1 = followIntRef(c1->agentCell, "hop1", "hop1-node");
  ASSERT_NE(h1, noCell);
  const CellRef h2 = followIntRef(h1, "hop2", "hop2-node");
  ASSERT_NE(h2, noCell);
  const CellRef h3Slot = fieldValue(a1, core1, h2, "hop3");
  ASSERT_NE(h3Slot, noCell);
  const auto h3Target = a1.handleTarget(h3Slot);
  ASSERT_TRUE(h3Target.has_value());
  EXPECT_FALSE(zigzag::isEphemeral(*h3Target));
  ASSERT_TRUE(a1.contains(*h3Target));
  EXPECT_EQ(a1.textOf(*h3Target), "hop3-node");
  const CellRef h4 = followIntRef(*h3Target, "hop4", "hop4-leaf");
  ASSERT_NE(h4, noCell);

  // Cycle 2: repoint the now-persistent `hop1` record (sitting behind an
  // unshadowed base record) to point to a fresh 2-hop ephemeral chain while
  // planting another oversized detached marked subgraph.
  const CellRef hop1Slot1 = fieldValue(a1, core1, c1->agentCell, "hop1");
  ASSERT_NE(hop1Slot1, noCell);
  ASSERT_FALSE(zigzag::isEphemeral(hop1Slot1));
  const CellRef updated      = a1.makeCell("hop1-updated");
  const CellRef updatedChild = a1.makeCell("hop1-updated-child");
  attachVar(a1, recordKeyDim(core1), a1.dimensionNamed("d.values").value(),
            updated, "nested", referenceTo(a1, core1, updatedChild));
  // The durable way: mint a fresh reference and repoint the record's
  // +d.values, never an in-place write on the persistent slot.
  const auto hop1Record = varsRecord(a1, core1, c1->agentCell, "hop1", false);
  ASSERT_TRUE(hop1Record.has_value());
  zigzag::expectWritten(a1.link(*hop1Record,
                                a1.dimensionNamed("d.values").value(), Posward,
                                referenceTo(a1, core1, updated)));
  plantDetached(a1, core1, "c2");

  auto c2 = regenesisCycle(h.lineage, a1, c1->agentCell, 0, kTightBudget);
  ASSERT_TRUE(c2.has_value())
      << "cycle 2 must promote shadowed base slot's ephemeral chain while "
         "ignoring detached marks: "
      << (c2 ? "" : c2.error());
  expectNoDetached(*c2->fold);

  auto &a2                = c2->context->arena;
  auto &core2             = c2->context->core;
  const CellRef hop1Slot2 = fieldValue(a2, core2, c2->agentCell, "hop1");
  ASSERT_NE(hop1Slot2, noCell);
  const auto namedUpd = a2.handleTarget(hop1Slot2);
  ASSERT_TRUE(namedUpd.has_value());
  const auto updTwin = *namedUpd;
  EXPECT_FALSE(zigzag::isEphemeral(updTwin));
  ASSERT_TRUE(a2.contains(updTwin));
  EXPECT_EQ(a2.textOf(updTwin), "hop1-updated");

  const CellRef nestedSlot = fieldValue(a2, core2, updTwin, "nested");
  ASSERT_NE(nestedSlot, noCell);
  const auto namedNested = a2.handleTarget(nestedSlot);
  ASSERT_TRUE(namedNested.has_value());
  const auto nestedTwin = *namedNested;
  EXPECT_FALSE(zigzag::isEphemeral(nestedTwin));
  ASSERT_TRUE(a2.contains(nestedTwin));
  EXPECT_EQ(a2.textOf(nestedTwin), "hop1-updated-child");
}

} // namespace

TEST(VagentLineageTest, RoleMarksSurviveRegenesis) {
  LineageHarness h;
  auto &ctx      = *h.context;
  auto artifacts = compileArtifacts("module demo\nevent Tick\n"
                                    "predicate fact(v: Int)\n"
                                    "agent A {\n"
                                    "  var n: Int := 5\n"
                                    "  on Tick { tell parent fact(1) }\n"
                                    "}");
  ASSERT_TRUE(artifacts.has_value());
  auto image =
      test::lowerRegistered(artifacts->program, ctx.core, ctx.vm, {},
                            &artifacts->expansion, &artifacts->fragmentInfo);
  ASSERT_TRUE(image.has_value());

  auto c1 = regenesisCycle(h.lineage, ctx.arena, image->agentCell, 0);
  ASSERT_TRUE(c1.has_value()) << (c1 ? "" : c1.error());
  auto &a1         = c1->context->arena;
  auto &core1      = c1->context->core;
  const auto marks = StepMarks::resolve(core1);

  std::optional<CellRef> fact, tickSym;
  if (const auto table = ownDeclarations(a1, core1, core1.home())) {
    fact    = declarationNamed(a1, core1, *table, "fact");
    tickSym = declarationNamed(a1, core1, *table, "Tick");
  }
  ASSERT_TRUE(fact.has_value());
  ASSERT_TRUE(tickSym.has_value());
  EXPECT_TRUE(StepMarks::has(a1, *fact, marks.predicate));

  // The host step still decodes as `tell`, with its peer still marked.
  std::vector<CellRef> steps;
  for (const auto clause : zigzag::rankAfter(a1, *tickSym, core1.dims().clause))
    for (const auto member : zigzag::rankAfter(a1, clause, core1.dims().step))
      steps.push_back(member);
  ASSERT_EQ(steps.size(), 1U);
  EXPECT_EQ(marks.verbOf(a1, steps[0]), std::optional{HostVerb::Tell});
  const auto peerRec = varsRecord(a1, core1, steps[0], "peer", false);
  ASSERT_TRUE(peerRec.has_value());
  const auto peer = a1.linked(*peerRec, core1.dims().values, Posward);
  ASSERT_TRUE(peer.has_value());
  EXPECT_TRUE(StepMarks::has(a1, *peer, marks.parentPeer));

  // The declared var's holder is still a slot.
  const auto rec = varsRecord(a1, core1, c1->agentCell, "n", false);
  ASSERT_TRUE(rec.has_value());
  const auto holder = a1.linked(*rec, core1.dims().values, Posward);
  ASSERT_TRUE(holder.has_value());
  EXPECT_TRUE(StepMarks::has(a1, *holder, marks.varSlot));
}

// V1e: retired beliefs are reachable from their bank, so the promote that
// carries the live belief carries them too. They survive genesis, and what
// they cost in operations is the same for the Nth revise as for the first.
namespace {

struct BeliefChain {
  std::size_t live{0};
  std::size_t history{0};
  std::optional<std::int64_t> newestRetractedAt;
};

BeliefChain readBank(ArenaManifold &arena, CellRef agent) {
  BeliefChain out;
  const auto beliefDim  = arena.dimensionNamed("d.belief").value();
  const auto clauseDim  = arena.dimensionNamed("d.clause").value();
  const auto historyDim = arena.dimensionNamed("d.belief-history").value();
  const auto retiredDim = arena.dimensionNamed("d.retracted").value();
  for (const auto bank : zigzag::rankAfter(arena, agent, beliefDim)) {
    if (arena.textOf(bank) != "reading") continue;
    out.live = std::ranges::distance(zigzag::rankAfter(arena, bank, clauseDim));
    for (const auto clause : zigzag::rankAfter(arena, bank, historyDim)) {
      if (out.history++ == 0)
        if (const auto at = arena.linked(clause, retiredDim, Posward))
          out.newestRetractedAt = arena.asInt64(*at);
    }
  }
  return out;
}

/// Revise one reading @p revises times in a fresh agent, then run one
/// regenesis cycle. Returns the operations the cycle appended.
std::size_t opsForRevises(int revises, BeliefChain *after = nullptr) {
  LineageHarness h;
  auto &ctx      = *h.context;
  auto artifacts = compileArtifacts("module demo\nevent Tick\n"
                                    "agent A { on Tick { } }");
  EXPECT_TRUE(artifacts.has_value());
  auto image =
      test::lowerRegistered(artifacts->program, ctx.core, ctx.vm, {},
                            &artifacts->expansion, &artifacts->fragmentInfo);
  EXPECT_TRUE(image.has_value());
  auto binds =
      mintMetaBindSet(ctx.arena, ctx.core, ctx.core.home(), image->agentCell);
  EXPECT_TRUE(binds.has_value());
  MetaRuntime meta(ctx.core, ctx.vm, *binds);
  const auto peer = ctx.arena.makeCell("peer");
  const auto term = [&](std::int64_t n) {
    return ctx.core.vlog().makeTerm("reading", {ctx.arena.makeScalarCell(n)});
  };
  EXPECT_TRUE(meta.believe("reading", term(0), peer, 0).has_value());
  for (int i = 1; i <= revises; ++i)
    EXPECT_TRUE(
        meta.revise("reading", term(i - 1), term(i), peer, i).has_value());
  const auto before = h.lineage.opCount();
  auto c1           = regenesisCycle(h.lineage, ctx.arena, image->agentCell, 0);
  EXPECT_TRUE(c1.has_value()) << (c1 ? "" : c1.error());
  if (c1 && after) *after = readBank(c1->context->arena, c1->agentCell);
  return h.lineage.opCount() - before;
}

} // namespace

TEST(VagentLineageTest, RetiredBeliefsSurviveRegenesis) {
  // A thousand: the chain is a rank, and promote must not recurse down it.
  BeliefChain chain;
  (void)opsForRevises(1000, &chain);
  EXPECT_EQ(chain.live, 1u);
  EXPECT_EQ(chain.history, 1000u)
      << "genesis keeps the history; it is not dropped";
  EXPECT_EQ(chain.newestRetractedAt, std::optional<std::int64_t>{1000});
}

TEST(VagentLineageTest, ARevisePromotesTheSameOperationsEveryTime) {
  const auto at50  = opsForRevises(50);
  const auto at100 = opsForRevises(100);
  const auto at200 = opsForRevises(200);
  std::fprintf(stderr,
               "V1e: promoted ops: 50 revises %zu, 100 revises %zu, 200 "
               "revises %zu (%.1f per revise)\n",
               at50, at100, at200, static_cast<double>(at200 - at100) / 100.0);
  // Linear: the second hundred costs what the first hundred did.
  EXPECT_EQ(at200 - at100, (at100 - at50) * 2);
}

// What a second cycle does with a retirement made on a persisted belief: the
// live clause leaves the live rank and joins the history, and both facts
// reach the next fold.
TEST(VagentLineageTest, ARetirementOnAPersistedBeliefReachesTheNextFold) {
  LineageHarness h;
  auto &ctx      = *h.context;
  auto artifacts = compileArtifacts("module demo\nevent Tick\n"
                                    "agent A { on Tick { } }");
  ASSERT_TRUE(artifacts.has_value());
  auto image =
      test::lowerRegistered(artifacts->program, ctx.core, ctx.vm, {},
                            &artifacts->expansion, &artifacts->fragmentInfo);
  ASSERT_TRUE(image.has_value());
  auto binds =
      mintMetaBindSet(ctx.arena, ctx.core, ctx.core.home(), image->agentCell);
  ASSERT_TRUE(binds.has_value());
  MetaRuntime meta(ctx.core, ctx.vm, *binds);
  const auto peer = ctx.arena.makeCell("peer");
  const auto term = ctx.core.vlog().makeTerm(
      "reading", {ctx.arena.makeScalarCell(std::int64_t{1})});
  ASSERT_TRUE(meta.believe("reading", term, peer, 1).has_value());
  auto c1 = regenesisCycle(h.lineage, ctx.arena, image->agentCell, 0);
  ASSERT_TRUE(c1.has_value()) << (c1 ? "" : c1.error());
  auto &a1    = c1->context->arena;
  auto &core1 = c1->context->core;
  EXPECT_EQ(readBank(a1, c1->agentCell).live, 1u);

  auto binds1 = mintMetaBindSet(a1, core1, core1.home(), c1->agentCell);
  ASSERT_TRUE(binds1.has_value());
  MetaRuntime meta1(core1, c1->context->vm, *binds1);
  const auto again =
      core1.vlog().makeTerm("reading", {a1.makeScalarCell(std::int64_t{1})});
  ASSERT_EQ(meta1.forget("reading", again, 2), 1u);
  EXPECT_EQ(readBank(a1, c1->agentCell).live, 0u);

  auto c2 = regenesisCycle(h.lineage, a1, c1->agentCell, 0);
  ASSERT_TRUE(c2.has_value()) << (c2 ? "" : c2.error());
  const auto after = readBank(c2->context->arena, c2->agentCell);
  EXPECT_EQ(after.live, 0u);
  EXPECT_EQ(after.history, 1u);
}
