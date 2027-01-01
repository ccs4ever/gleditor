/**
 * @file module_loader_test.cpp
 * @brief importCells, one-link publication, plain-unlink retirement, exact
 *        resolution, the bounded promote, the idempotent bootstrap, and the
 *        logic relations over a shared definition
 *        (vortex-module-abi.md §6.5, §6.7, §6.9, PR-7, PR-10, PR-11, PR-18;
 *        OAF-11b).
 */
#include <gtest/gtest.h>

#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "common/ui/vortex_host.hpp"
#include "common/xanadu/store.hpp"
#include "common/xanadu/vortex/vortex_stdlib.hpp"
#include "common/xanadu/vprolog/compiler.hpp"
#include "common/xanadu/zigzag/cell_views.hpp"
#include "module_test_support.hpp"

namespace {

using namespace module_test;

std::vector<CellRef> rankOf(const Engine &engine) {
  std::vector<CellRef> out;
  for (const CellRef module : zigzag::rankAfter(
           engine.arena, engine.core.home(), engine.core.dims().stdlib))
    out.push_back(module);
  return out;
}

BuiltModule buildOne(Engine &engine, const std::string &path,
                     const std::int64_t constant = 7) {
  auto builder     = oneRoutine(engine, path, "f", constant);
  const auto built = builder.build();
  EXPECT_TRUE(built) << built.error().message;
  return *built;
}

TEST(ModuleLoaderTest, PublicationIsOneLinkAndOneGenerationPerId) {
  Engine engine;
  const auto built = buildOne(engine, "test:pub");
  EXPECT_TRUE(rankOf(engine).empty()) << "building never publishes";
  const auto published = publishModule(engine.core, built.module);
  ASSERT_TRUE(published) << published.error().message;
  EXPECT_EQ(*published, built.module);
  EXPECT_EQ(rankOf(engine), std::vector<CellRef>{built.module});

  // Equal bytes under another path are the same module: the rank keeps the
  // first cell, with its path, and the second build is left unreachable.
  const auto again = buildOne(engine, "test:other-path");
  EXPECT_EQ(again.id, built.id);
  const auto existing = publishModule(engine.core, again.module);
  ASSERT_TRUE(existing);
  EXPECT_EQ(*existing, built.module);
  EXPECT_EQ(rankOf(engine), std::vector<CellRef>{built.module});

  const auto dims = findModuleDimensions(engine.core);
  ASSERT_TRUE(dims);
  EXPECT_EQ(findModuleById(engine.core, *dims, built.id), built.module);
  EXPECT_EQ(findModuleByPath(engine.core, "test:pub"), built.module);
  EXPECT_FALSE(findModuleByPath(engine.core, "test:other-path"));
}

TEST(ModuleLoaderTest, PublicationIsRefusedUnderAMark) {
  Engine engine;
  const auto built   = buildOne(engine, "test:mark");
  const auto mark    = engine.arena.mark();
  const auto refused = publishModule(engine.core, built.module);
  ASSERT_FALSE(refused);
  EXPECT_EQ(refused.error().kind, FaultKind::OpenScope);
  ASSERT_TRUE(engine.arena.release(mark));
  EXPECT_TRUE(rankOf(engine).empty());
}

// A dependency is published first, and is retired last: retiring one that a
// live module names writes nothing and names the dependent.
TEST(ModuleLoaderTest, DependenciesPublishFirstAndRetireLast) {
  Engine engine;
  const auto leaf = buildOne(engine, "test:leaf", 1);

  auto builder = oneRoutine(engine, "test:root", "g", 2);
  const std::vector<ImportBinding> bindings{
      {.remote = std::string("f"), .localAlias = {}}};
  ASSERT_TRUE(builder.addDependency(leaf.id, bindings));
  const auto root = builder.build();
  ASSERT_TRUE(root);

  const auto early = publishModule(engine.core, root->module);
  ASSERT_FALSE(early);
  EXPECT_EQ(early.error().kind, FaultKind::MissingModule);
  EXPECT_TRUE(rankOf(engine).empty());

  ASSERT_TRUE(publishModule(engine.core, leaf.module));
  ASSERT_TRUE(publishModule(engine.core, root->module));
  EXPECT_EQ(rankOf(engine), (std::vector<CellRef>{leaf.module, root->module}));

  const auto blocked = retireModule(engine.core, leaf.id);
  ASSERT_FALSE(blocked);
  EXPECT_EQ(blocked.error().kind, FaultKind::DependentsLive);
  const auto *dependent = std::get_if<DependentDetail>(&blocked.error().detail);
  ASSERT_NE(dependent, nullptr);
  EXPECT_EQ(dependent->dependent, root->id);
  EXPECT_EQ(rankOf(engine), (std::vector<CellRef>{leaf.module, root->module}))
      << "a refused retire writes nothing";

  // Retiring the tail unlinks it from its predecessor; retiring the head
  // relinks home to what followed it.
  ASSERT_TRUE(retireModule(engine.core, root->id));
  EXPECT_EQ(rankOf(engine), std::vector<CellRef>{leaf.module});
  ASSERT_TRUE(retireModule(engine.core, leaf.id));
  EXPECT_TRUE(rankOf(engine).empty());
  const auto gone = retireModule(engine.core, leaf.id);
  ASSERT_FALSE(gone);
  EXPECT_EQ(gone.error().kind, FaultKind::MissingModule);
}

TEST(ModuleLoaderTest, RetiringAMiddleModuleRelinksItsNeighbours) {
  Engine engine;
  const auto a = buildOne(engine, "test:a", 1);
  const auto b = buildOne(engine, "test:b", 2);
  const auto c = buildOne(engine, "test:c", 3);
  for (const auto *built : {&a, &b, &c})
    ASSERT_TRUE(publishModule(engine.core, built->module));
  ASSERT_TRUE(retireModule(engine.core, b.id));
  EXPECT_EQ(rankOf(engine), (std::vector<CellRef>{a.module, c.module}));
  EXPECT_FALSE(
      engine.arena.linked(b.module, engine.core.dims().stdlib, DimVector::NEG));
  EXPECT_FALSE(
      engine.arena.linked(b.module, engine.core.dims().stdlib, DimVector::POS));
}

TEST(ModuleLoaderTest, ResolutionIsByTheWholeKey) {
  Engine engine;
  const Chain chain = makeChain(engine);
  auto builder      = ModuleBuilder::create(engine.core, "a/b", "1");
  ASSERT_TRUE(builder);
  const auto def = builder->addDefinition(chain.entry);
  ASSERT_TRUE(builder->addOp(chain.entry));
  ASSERT_TRUE(builder->addOp(chain.halt));
  ASSERT_TRUE(builder->addExport({.key        = std::string("b/c"),
                                  .kind       = SymbolKind::Routine,
                                  .definition = *def,
                                  .routine    = wingRoutine()}));
  ASSERT_TRUE(builder->addExport({.key  = PredicateKey{.name = "p", .arity = 2},
                                  .kind = SymbolKind::PredicateSet,
                                  .definition = *def,
                                  .logic      = LogicDescriptor{}}));
  const auto built = builder->build();
  ASSERT_TRUE(built);
  const auto dims = findModuleDimensions(engine.core);
  ASSERT_TRUE(dims);
  EXPECT_TRUE(
      resolveExport(engine.core, *dims, built->module, std::string("b/c")));
  EXPECT_TRUE(resolveExport(engine.core, *dims, built->module,
                            PredicateKey{.name = "p", .arity = 2}));
  for (const ExportKey &missing :
       {ExportKey{std::string("b")}, ExportKey{std::string("p")},
        ExportKey{PredicateKey{.name = "p", .arity = 3}},
        ExportKey{PredicateKey{.name = "b/c", .arity = 0}}}) {
    const auto refused =
        resolveExport(engine.core, *dims, built->module, missing);
    ASSERT_FALSE(refused) << keyName(missing);
    EXPECT_EQ(refused.error().kind, FaultKind::MissingSymbol);
  }
}

// importCells copies a module's copy set into another arena: dimensions by
// name first, so the module is one run, no d.stdlib or d.dims link, and the
// id recomputed in the destination is the source's.
TEST(ModuleLoaderTest, ImportCellsCarriesAModuleBetweenArenas) {
  Engine source;
  const auto built   = buildOne(source, "test:carry");
  const auto closure = walk(source, built.module);
  ASSERT_TRUE(closure);
  const auto dims = dimensionRank(source.core);

  Engine destination;
  for (int i = 0; i < 11; ++i) (void)destination.arena.makeCell("padding");
  const auto rankBefore = rankOf(destination);
  auto imported         = importCells(destination.core, source.arena, nullptr,
                                      {.order      = closure->copySet,
                                       .dimensions = dims,
                                       .sourceHome = source.core.home()});
  ASSERT_TRUE(imported) << imported.error().fault.message;
  ASSERT_EQ(imported->modules.size(), 1U);
  const CellRef module = imported->modules.front();
  EXPECT_EQ(imported->cellMap.at(built.module), module);
  EXPECT_EQ(rankOf(destination), rankBefore) << "importing never publishes";

  // One contiguous run of cells.
  std::vector<CellRef> minted;
  for (const auto &[from, to] : imported->cellMap) minted.push_back(to);
  std::ranges::sort(minted);
  EXPECT_EQ(minted.back() - minted.front() + 1, minted.size());

  const auto recomputed = walk(destination, module);
  ASSERT_TRUE(recomputed) << recomputed.error().message;
  EXPECT_EQ(recomputed->id, built.id);
  EXPECT_EQ(recomputed->recordedId, built.id);
  ASSERT_TRUE(publishModule(destination.core, module));
  EXPECT_EQ(rankOf(destination).back(), module);
}

TEST(ModuleLoaderTest, AnArenaCanBeItsOwnSource) {
  Engine engine;
  const auto built   = buildOne(engine, "test:self");
  const auto closure = walk(engine, built.module);
  ASSERT_TRUE(closure);
  const auto dims     = dimensionRank(engine.core);
  const auto imported = importCells(engine.core, engine.arena, nullptr,
                                    {.order      = closure->copySet,
                                     .dimensions = dims,
                                     .sourceHome = engine.core.home()});
  ASSERT_TRUE(imported);
  ASSERT_EQ(imported->modules.size(), 1U);
  const auto copy = walk(engine, imported->modules.front());
  ASSERT_TRUE(copy);
  EXPECT_EQ(copy->id, built.id);
}

TEST(ModuleLoaderTest, ALinkAlongAnUnlistedDimensionRefusesBeforeAnyMint) {
  Engine source;
  const auto built   = buildOne(source, "test:unlisted");
  const auto closure = walk(source, built.module);
  ASSERT_TRUE(closure);
  // The rank without d.symbols: the module's symbol link is then unnamed.
  std::vector<CellRef> dims;
  for (const CellRef dim : dimensionRank(source.core))
    if (dim != source.core.dims().symbols) dims.push_back(dim);

  Engine destination;
  const auto before   = destination.arena.cellCount();
  const auto imported = importCells(destination.core, source.arena, nullptr,
                                    {.order      = closure->copySet,
                                     .dimensions = dims,
                                     .sourceHome = source.core.home()});
  ASSERT_FALSE(imported);
  EXPECT_EQ(imported.error().fault.kind, FaultKind::Malformed);
  EXPECT_EQ(refusalOf(imported.error().fault), RefusalReason::MalformedPackage);
  EXPECT_EQ(destination.arena.cellCount(), before);
}

TEST(ModuleLoaderTest, AReferenceOutsideTheOrderIsUnresolvedByName) {
  Engine source;
  const auto built   = buildOne(source, "test:outside");
  const auto closure = walk(source, built.module);
  ASSERT_TRUE(closure);
  // Leave the entry instruction behind: the definition table's reference
  // to it then names a cell of no import.
  std::vector<CellRef> order;
  const auto entry =
      exportEntry(source.core,
                  *source.arena.linked(built.module, source.core.dims().symbols,
                                       DimVector::POS));
  ASSERT_TRUE(entry);
  for (const CellRef cell : closure->copySet)
    if (cell != *entry) order.push_back(cell);
  const auto dims = dimensionRank(source.core);
  Engine destination;
  const auto imported = importCells(
      destination.core, source.arena, nullptr,
      {.order = order, .dimensions = dims, .sourceHome = source.core.home()});
  ASSERT_FALSE(imported);
  EXPECT_EQ(imported.error().fault.kind, FaultKind::Unresolved);
  EXPECT_EQ(imported.error().target, entry);
}

// PR-7's walk boundary: a rejected neighbour is not discovered, so promote
// writes no link to it; a rejected handle target refuses the handle.
TEST(ModuleLoaderTest, PromoteFollowsOnlyTheEdgesThePredicateAccepts) {
  ArenaManifold arena;
  VortexCore core(arena);
  const CellRef root  = arena.makeCell("root");
  const CellRef kept  = arena.makeCell("kept");
  const CellRef other = arena.makeCell("other");
  ASSERT_TRUE(arena.link(root, core.dims().step, DimVector::POS, kept));
  ASSERT_TRUE(arena.link(root, core.dims().stdlib, DimVector::POS, other));

  xanadu::Store store;
  const auto genesis   = store.sliceGenesis({});
  const auto stdlibDim = core.dims().stdlib;
  const auto offRank   = [&](CellRef, std::optional<DimRef> dim, DimVector,
                           CellRef) { return dim != stdlibDim; };
  const auto promoted  = zigzag::promote(
      store, genesis, arena, root,
      zigzag::PromotionBudget{.maxOps = 100, .followEdge = offRank});
  ASSERT_TRUE(promoted);
  std::set<CellRef> written(promoted->arena.begin(), promoted->arena.end());
  EXPECT_TRUE(written.contains(root));
  EXPECT_TRUE(written.contains(kept));
  EXPECT_FALSE(written.contains(other));
  EXPECT_FALSE(written.contains(stdlibDim));

  // A vouched reference whose target the predicate rejects.
  const auto holder = core.makeReference(other);
  ASSERT_TRUE(holder);
  ASSERT_TRUE(arena.link(root, core.dims().values, DimVector::POS, *holder));
  const std::vector<CellRef> vouched{*holder};
  const auto rejectOther = [&](CellRef, std::optional<DimRef> dim, DimVector,
                               CellRef to) {
    return dim != stdlibDim && to != other;
  };
  xanadu::Store second;
  const auto refused =
      zigzag::promote(second, second.sliceGenesis({}), arena, root,
                      zigzag::PromotionBudget{.maxOps           = 100,
                                              .relocatedHandles = vouched,
                                              .followEdge       = rejectOther});
  ASSERT_FALSE(refused);
  EXPECT_EQ(refused.error().reason,
            zigzag::PromoteReason::ReferenceTargetOutsideWalk);
  EXPECT_EQ(refused.error().target, other);
}

// The library exporter seeds a genesis and carries the arena's dimensions,
// so the importer finds every dimension by name on the library's rank.
TEST(ModuleLoaderTest, AnExportedLibraryCarriesItsDimensionRank) {
  ArenaManifold arena;
  VortexCore core(arena);
  VortexVM vm(core);
  VortexStdLib stdlib(core, vm);
  xanadu::Store store;
  const auto exported = stdlib.exportModuleToStore("std:math", store);
  ASSERT_TRUE(exported) << exported.error().message;
  ASSERT_TRUE(store.homeCell());
  const auto fold = store.rebuildManifold(store.primaryCurrentVersion());
  std::set<std::string> filed;
  for (const CellRef dim : fold.dimensions())
    filed.insert(fold.textOf(dim, store));
  for (const CellRef dim : dimensionRank(core))
    if (zigzag::isEphemeral(dim))
      EXPECT_TRUE(filed.contains(arena.textOf(dim))) << arena.textOf(dim);

  ArenaManifold target;
  VortexCore targetCore(target);
  VortexVM targetVm(targetCore);
  VortexStdLib targetLib(targetCore, targetVm);
  const auto imported = targetLib.importModuleFromStore(store);
  ASSERT_TRUE(imported) << imported.error().message;
  // One module, not the rank it hung on.
  ASSERT_EQ(imported->size(), 1U);
  EXPECT_EQ(target.textOf(imported->front()), "std:math");
}

// PR-11: a host bootstraps its primary context and a worker context; each
// exports every (module, symbol) once.
TEST(ModuleLoaderTest, BootstrapIsIdempotent) {
  VortexHost host;
  auto &worker = host.makeWorkerContext();
  for (WorkerContext *context : {&host.primaryContext(), &worker}) {
    const auto before = context->arena.cellCount();
    context->stdlib.bootstrap();
    EXPECT_EQ(context->arena.cellCount(), before)
        << "a second call builds nothing";
    std::map<std::pair<std::string, std::string>, int> seen;
    std::map<std::string, int> modules;
    for (const CellRef module :
         zigzag::rankAfter(context->arena, context->core.home(),
                           context->core.dims().stdlib)) {
      const std::string path = context->arena.textOf(module);
      ++modules[path];
      for (const CellRef symbol : zigzag::rankAfter(
               context->arena, module, context->core.dims().symbols))
        ++seen[{path, context->arena.textOf(symbol)}];
    }
    for (const auto &[path, count] : modules) EXPECT_EQ(count, 1) << path;
    for (const auto &[key, count] : seen)
      EXPECT_EQ(count, 1) << key.first << "/" << key.second;
  }
}

// PR-18: the relations follow an export's reference cell, so two exports of
// one definition both answer its instructions.
TEST(ModuleLoaderTest, LogicRelationsFollowAnExportsReferenceCell) {
  ArenaManifold arena;
  VortexCore core(arena);
  VortexVM vm(core);
  xanadu::vprolog::Compiler compiler(core, vm);
  const CellRef add  = vm.mintOpcode(OpcodeKind::Add, "#SHARED_ADD");
  const CellRef halt = vm.mintOpcode(OpcodeKind::Halt, "#SHARED_HALT");
  ASSERT_TRUE(arena.link(add, core.dims().spin, DimVector::POS, halt));
  auto builder = ModuleBuilder::create(core, "test:shared", "1");
  ASSERT_TRUE(builder);
  const auto def = builder->addDefinition(add);
  ASSERT_TRUE(builder->addOp(add));
  ASSERT_TRUE(builder->addOp(halt));
  for (const auto *name : {"first", "second"})
    ASSERT_TRUE(builder->addExport({.key        = std::string(name),
                                    .kind       = SymbolKind::Routine,
                                    .definition = *def,
                                    .routine    = wingRoutine()}));
  const auto built = builder->build();
  ASSERT_TRUE(built) << built.error().message;
  ASSERT_TRUE(publishModule(core, built->module));

  for (const std::string name : {"first", "second"}) {
    const auto compiled = compiler.compileQuery(
        "vortex_instruction('test:shared', " + name + ", S, L).");
    std::vector<std::string> labels;
    for (const auto &solution : compiler.solve(compiled, 100))
      labels.push_back(solution.formatted.at("L"));
    EXPECT_EQ(labels, (std::vector<std::string>{"#SHARED_ADD", "#SHARED_HALT"}))
        << name;
  }
}

} // namespace
