// Promotion of one module into a store (vortex-module-abi.md §6.7, §6.9,
// PR-7): the closure walk decides the copy set, the vouch list and the id
// before the destination is written; the promote is bounded by that copy set;
// the publication link from the destination rank's tail is the last write.
#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <string>
#include <vector>

#include "common/xanadu/scroll.hpp"
#include "common/xanadu/store.hpp"
#include "common/xanadu/swarm.hpp"
#include "common/xanadu/vortex/module_promotion.hpp"
#include "common/xanadu/vortex/vortex_stdlib.hpp"
#include "common/xanadu/zigzag/cell_views.hpp"
#include "module_test_support.hpp"

namespace module_test {
namespace {

/// An engine whose arena stands over a store with a genesis, so its home is
/// a base cell that promote maps onto a destination's own home (§6.9 step 4).
struct BaseEngine {
  xanadu::Store store;
  Manifold base{store.rebuildManifold(store.sliceGenesis({}))};
  ArenaManifold arena{&base, store};
  VortexCore core{arena};
  VortexVM vm{core};
};

/// A one-routine module whose `Add` reads home through an operand slot.
template <class E> CellRef homeReferringModule(E &engine) {
  const CellRef out  = engine.arena.makeCell();
  const CellRef link = engine.vm.mintOpcode(OpcodeKind::Add, "#ADD_HOME");
  engine.core.bindInput(link, engine.core.home());
  engine.core.bindInput(link, engine.core.home());
  engine.core.bindOutput(link, out);
  const CellRef halt = engine.vm.mintOpcode(OpcodeKind::Halt, "#HALT");
  EXPECT_TRUE(
      engine.arena.link(link, engine.core.dims().spin, DimVector::POS, halt));
  auto builder = ModuleBuilder::create(engine.core, "test:home", "1");
  EXPECT_TRUE(builder);
  const auto def = builder->addDefinition(link);
  EXPECT_TRUE(builder->addOp(link));
  EXPECT_TRUE(builder->addOp(halt));
  EXPECT_TRUE(builder->addExport({.key        = std::string{"f"},
                                  .kind       = SymbolKind::Routine,
                                  .definition = *def,
                                  .routine    = wingRoutine()}));
  auto built = builder->build();
  EXPECT_TRUE(built) << built.error().message;
  return built->module;
}

std::vector<std::string> modulePaths(const xanadu::Store &store) {
  const auto fold = store.rebuildManifold(store.primaryCurrentVersion());
  std::vector<std::string> out;
  for (const CellRef module : storeModuleRank(fold, store))
    out.push_back(fold.textOf(module, store));
  return out;
}

// Two modules on one arena's rank: exporting one copies none of the other,
// and no store metadata, and the store's rank holds exactly it.
TEST(ModulePromotionTest, PromotingOneModuleCopiesNoSibling) {
  Engine engine;
  auto first = oneRoutine(engine, "test:first", "f", 7).build();
  ASSERT_TRUE(first);
  ASSERT_TRUE(publishModule(engine.core, first->module));
  auto second = oneRoutine(engine, "test:second", "g", 9).build();
  ASSERT_TRUE(second);
  ASSERT_TRUE(publishModule(engine.core, second->module));

  xanadu::Store store;
  const auto exported = exportModule(engine.core, second->module, store, {});
  ASSERT_TRUE(exported) << exported.error().message;
  EXPECT_FALSE(exported->existing);
  EXPECT_EQ(exported->id, second->id);
  EXPECT_EQ(modulePaths(store), std::vector<std::string>{"test:second"});
  const auto fold = store.rebuildManifold(store.primaryCurrentVersion());
  for (const auto &cell : fold.cells())
    EXPECT_NE(fold.textOf(cell.birthOp, store), "test:first")
        << "the sibling module was copied";

  // The promoted meaning: the store's copy recomputes the same id.
  const auto dims = storeDimensionList(fold);
  const auto here =
      walkModuleClosure(fold, store,
                        {.module     = exported->module,
                         .home       = fold.home(),
                         .dimensions = dims,
                         .maxCells   = RuntimeLimits{}.moduleMaxClosureCells});
  ASSERT_TRUE(here) << here.error().message;
  EXPECT_EQ(here->id, second->id);
  EXPECT_EQ(storeModuleId(fold, store, exported->module), second->id);
}

// The publication link is the last write: every microversion the export
// wrote before it shows no module, and from it on the whole module.
TEST(ModulePromotionTest, AScrubNeverShowsAPartialModule) {
  Engine engine;
  auto built = oneRoutine(engine, "test:scrub").build();
  ASSERT_TRUE(built);
  xanadu::Store store;
  const auto exported = exportModule(engine.core, built->module, store, {});
  ASSERT_TRUE(exported) << exported.error().message;
  std::size_t visible = 0;
  for (const auto &version : store.allVersions()) {
    const auto fold   = store.rebuildManifold(version);
    const auto ranked = storeModuleRank(fold, store);
    if (ranked.empty()) continue;
    ++visible;
    EXPECT_EQ(version, exported->version)
        << "a module is visible before its publication link";
    EXPECT_EQ(storeModuleId(fold, store, ranked.front()), built->id);
  }
  EXPECT_EQ(visible, 1U);
}

// One generation per id: a second export of equal bytes finds the id on the
// destination's rank and writes nothing.
TEST(ModulePromotionTest, ASecondExportOfOneIdWritesNothing) {
  Engine engine;
  auto built = oneRoutine(engine, "test:once").build();
  ASSERT_TRUE(built);
  xanadu::Store store;
  ASSERT_TRUE(exportModule(engine.core, built->module, store, {}));
  const auto ops = store.opCount();

  Engine other;
  auto twin = oneRoutine(other, "test:renamed").build();
  ASSERT_TRUE(twin);
  ASSERT_EQ(twin->id, built->id) << "the path is not identity";
  const auto again = exportModule(other.core, twin->module, store, {});
  ASSERT_TRUE(again) << again.error().message;
  EXPECT_TRUE(again->existing);
  EXPECT_EQ(store.opCount(), ops);
  EXPECT_EQ(modulePaths(store), std::vector<std::string>{"test:once"});
}

// A path is answered by its last module on the rank, so going back to code
// that was exported before puts that module last, and keeps every other.
TEST(ModulePromotionTest, ExportingAnEarlierGenerationAgainMakesItTheLast) {
  Engine engine;
  xanadu::Store store;
  const auto send = [&](const std::string &path, const std::int64_t value) {
    auto built = oneRoutine(engine, path, "f", value).build();
    EXPECT_TRUE(built);
    const auto sent = exportModule(engine.core, built->module, store, {});
    EXPECT_TRUE(sent) << sent.error().message;
    return *sent;
  };
  const auto ranked = [&store] {
    const auto fold = store.rebuildManifold(store.primaryCurrentVersion());
    std::vector<ModuleId> out;
    for (const CellRef module : storeModuleRank(fold, store))
      out.push_back(*storeModuleId(fold, store, module));
    return out;
  };
  const auto one   = send("test:again", 1);
  const auto other = send("test:other", 9);
  const auto two   = send("test:again", 2);
  EXPECT_EQ(ranked(), (std::vector{one.id, other.id, two.id}));

  const auto back = send("test:again", 1);
  EXPECT_TRUE(back.existing);
  EXPECT_EQ(back.module, one.module);
  EXPECT_EQ(ranked(), (std::vector{other.id, two.id, one.id}));
  EXPECT_EQ(back.version, store.primaryCurrentVersion());

  // And from the middle of the rank.
  EXPECT_TRUE(send("test:again", 2).existing);
  EXPECT_EQ(ranked(), (std::vector{other.id, one.id, two.id}));
  const auto ops = store.opCount();
  send("test:again", 2);
  send("test:other", 9);
  EXPECT_EQ(store.opCount(), ops) << "each is its path's last already";
}

// Cells written after the id was computed hash to another id: the export is
// IdentityMismatch, naming the module, and the destination is untouched.
TEST(ModulePromotionTest, CellsWrittenAfterTheIdAreIdentityMismatch) {
  Engine engine;
  const Chain chain = makeChain(engine, 7);
  auto builder      = ModuleBuilder::create(engine.core, "test:tampered", "1");
  ASSERT_TRUE(builder);
  const auto def = builder->addDefinition(chain.entry);
  ASSERT_TRUE(builder->addOp(chain.entry));
  ASSERT_TRUE(builder->addOp(chain.halt));
  ASSERT_TRUE(builder->addExport({.key        = std::string{"f"},
                                  .kind       = SymbolKind::Routine,
                                  .definition = *def,
                                  .routine    = wingRoutine()}));
  auto built = builder->build();
  ASSERT_TRUE(built);
  const CellRef constant = engine.core.inputsOf(chain.entry).front();
  ASSERT_TRUE(engine.arena.setValueBits(constant, xanadu::ValueKind::Int64, 8));

  xanadu::Store store;
  const auto ops     = store.opCount();
  const auto refused = exportModule(engine.core, built->module, store, {});
  ASSERT_FALSE(refused);
  EXPECT_EQ(refused.error().kind, FaultKind::IdentityMismatch);
  EXPECT_THAT(refused.error().message, testing::HasSubstr("test:tampered"));
  EXPECT_EQ(store.opCount(), ops) << "nothing is written";
  EXPECT_FALSE(store.homeCell()) << "not even a genesis";
}

// A link into another module's cells is refused by the closure walk as
// Unresolved before any destination write.
TEST(ModulePromotionTest, AnEdgeIntoAnotherModuleIsUnresolvedBeforeAnyWrite) {
  Engine engine;
  auto first = oneRoutine(engine, "test:a").build();
  ASSERT_TRUE(first);
  ASSERT_TRUE(publishModule(engine.core, first->module));
  auto second = oneRoutine(engine, "test:b", "g", 9).build();
  ASSERT_TRUE(second);
  const auto secondClosure = walk(engine, second->module);
  ASSERT_TRUE(secondClosure);
  ASSERT_TRUE(engine.arena.link(secondClosure->digestSet.back(),
                                engine.core.dims().grab, DimVector::POS,
                                first->module));
  xanadu::Store store;
  const auto refused = exportModule(engine.core, second->module, store, {});
  ASSERT_FALSE(refused);
  EXPECT_EQ(refused.error().kind, FaultKind::Unresolved);
  EXPECT_EQ(store.opCount(), 0U);
}

// home maps in a base arena (it stands for the destination's home) and is
// refused unvouched in a base-less one, whose home is an ordinary cell.
TEST(ModulePromotionTest, HomeMapsOverABaseAndIsRefusedWithoutOne) {
  BaseEngine based;
  const CellRef module = homeReferringModule(based);
  xanadu::Store store;
  const auto exported = exportModule(based.core, module, store, {});
  ASSERT_TRUE(exported) << exported.error().message;
  const auto fold = store.rebuildManifold(exported->version);
  bool namesHome  = false;
  for (const auto &cell : fold.cells())
    if (const auto target = fold.handleTarget(cell.birthOp);
        target && target == fold.home())
      namesHome = true;
  EXPECT_TRUE(namesHome) << "the slot names the destination's own home";

  Engine bare;
  const CellRef unbased = homeReferringModule(bare);
  xanadu::Store elsewhere;
  const auto refused = exportModule(bare.core, unbased, elsewhere, {});
  ASSERT_FALSE(refused);
  EXPECT_EQ(refused.error().kind, FaultKind::Unresolved);
  EXPECT_THAT(refused.error().message, testing::HasSubstr("relocatedHandles"));
}

// Over a base that already names some of the core's dimensions, genesis
// chains the rest after that base dimension, off the rank the core walks;
// the exporter's dimension list still holds them, so a module whose symbols
// link along d.values exports.
TEST(ModulePromotionTest, ABaseThatNamesSomeCoreDimensionsStillExports) {
  xanadu::Store store;
  const auto minted = store.makeDimension(store.sliceGenesis({}), "d.clone");
  const auto base   = store.rebuildManifold(minted.version);
  ArenaManifold arena(&base, store);
  VortexCore core(arena);
  VortexVM vm(core);
  ASSERT_EQ(core.dims().clone, minted.dim) << "the base's d.clone is reused";
  struct View {
    ArenaManifold &arena;
    VortexCore &core;
    VortexVM &vm;
  } engine{arena, core, vm};
  auto built = oneRoutine(engine, "test:based").build();
  ASSERT_TRUE(built) << built.error().message;
  xanadu::Store destination;
  const auto exported = exportModule(core, built->module, destination, {});
  ASSERT_TRUE(exported) << exported.error().message;
  EXPECT_EQ(exported->id, built->id);
}

// A library export into a store with no genesis is seeded by the exporter,
// one module at a time, and its import returns every module cell while the
// importer's d.stdlib rank stays as it was until the caller links them.
TEST(ModulePromotionTest, AStdlibExportSeedsItsStoreAndRoundTrips) {
  BaseEngine source;
  VortexStdLib stdlib(source.core, source.vm);
  xanadu::Store store;
  ASSERT_FALSE(store.homeCell());
  const auto exported = stdlib.exportStandardLibraryToStore(store);
  ASSERT_TRUE(exported) << exported.error().message;
  ASSERT_TRUE(store.homeCell());
  EXPECT_EQ(modulePaths(store), stdlib.modules());

  Engine target;
  VortexStdLib targetLib(target.core, target.vm);
  const auto rankBefore = std::ranges::distance(
      rankAfter(target.arena, target.core.home(), target.core.dims().stdlib));
  const auto imported = targetLib.importModuleFromStore(store);
  ASSERT_TRUE(imported) << imported.error().message;
  EXPECT_EQ(imported->size(), exported->size());
  EXPECT_EQ(std::ranges::distance(rankAfter(target.arena, target.core.home(),
                                            target.core.dims().stdlib)),
            rankBefore);
}

// A store with no d.dims rank predates library genesis: refused as
// malformed before the first mint.
TEST(ModulePromotionTest, AStoreWithNoDimensionRankIsMalformed) {
  xanadu::Store bare;
  const auto made = bare.makeCell({}, std::string_view{"std:old"});
  bare.repointCurrentVersion(made);
  Engine target;
  VortexStdLib targetLib(target.core, target.vm);
  const auto before  = target.arena.cellCount();
  const auto refused = targetLib.importModuleFromStore(bare);
  ASSERT_FALSE(refused);
  EXPECT_EQ(refused.error().reason, LibraryImportRefusal::Reason::Malformed);
  EXPECT_EQ(target.arena.cellCount(), before);
}

// The origin row: an export under a named scroll records the destination's
// MakeCell of the module cell; the row survives import and a second
// promotion, which keeps the author's origin and writes no new one.
TEST(ModulePromotionTest, TheOriginSurvivesImportAndPromotion) {
  Engine engine;
  auto built = oneRoutine(engine, "test:attributed").build();
  ASSERT_TRUE(built);
  const auto author = xanadu::createMutableKeys();
  xanadu::Scroll sealed;
  sealed.publisher = author.publicKey;
  sealed.salt      = "module-author";
  xanadu::Store authored;
  const auto exported =
      exportModule(engine.core, built->module, authored, {.sealedAs = &sealed});
  ASSERT_TRUE(exported) << exported.error().message;
  const auto fold   = authored.rebuildManifold(exported->version);
  const auto origin = storeModuleOrigin(fold, authored, exported->module);
  ASSERT_TRUE(origin);
  EXPECT_EQ(origin->scroll, xanadu::scrollKey(sealed).value());
  EXPECT_EQ(storeModuleId(fold, authored, exported->module), built->id)
      << "the origin is a header row, outside the id";

  Engine reader;
  VortexStdLib readerLib(reader.core, reader.vm);
  const auto imported = readerLib.importModuleFromStore(authored);
  ASSERT_TRUE(imported) << imported.error().message;
  ASSERT_EQ(imported->size(), 1U);
  const auto dims = findModuleDimensions(reader.core);
  ASSERT_TRUE(dims);
  const auto info = readModuleInfo(reader.vm, *dims, imported->front());
  ASSERT_TRUE(info) << info.error().message;
  EXPECT_EQ(info->origin, origin);

  xanadu::Scroll other;
  other.publisher = xanadu::createMutableKeys().publicKey;
  other.salt      = "re-publisher";
  xanadu::Store copied;
  const auto again = exportModule(reader.core, imported->front(), copied,
                                  {.sealedAs = &other});
  ASSERT_TRUE(again) << again.error().message;
  const auto copiedFold = copied.rebuildManifold(again->version);
  EXPECT_EQ(storeModuleOrigin(copiedFold, copied, again->module), origin)
      << "the author's origin, not the re-publisher's";
  EXPECT_EQ(again->id, built->id);
}

} // namespace
} // namespace module_test
