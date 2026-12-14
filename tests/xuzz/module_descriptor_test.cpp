/**
 * @file module_descriptor_test.cpp
 * @brief The module cell projection: the d.module.* vocabulary, the
 *        validated builder, and the reader's round trip and range checks
 *        (vortex-module-abi.md §6.2, §6.3, §9.1; OAF-11b).
 */
#include <gtest/gtest.h>

#include <algorithm>
#include <set>
#include <string>
#include <vector>

#include "common/xanadu/vagent/lineage.hpp"
#include "module_test_support.hpp"

namespace {

using namespace module_test;

TEST(ModuleDescriptorTest, TheVocabularyIsThirtyThreeDistinctModuleNames) {
  const std::set<std::string_view> names(kModuleDimensionNames.begin(),
                                         kModuleDimensionNames.end());
  EXPECT_EQ(names.size(), 33U);
  for (const auto name : kModuleDimensionNames)
    EXPECT_TRUE(name.starts_with("d.module.")) << name;
}

TEST(ModuleDescriptorTest, TheLineageSweepFilesEveryModuleDimension) {
  ArenaManifold arena;
  const auto vocabulary = xanadu::vagent::dimensionVocabulary(arena);
  for (const auto name : kModuleDimensionNames)
    EXPECT_TRUE(vocabulary.contains(std::string(name))) << name;
}

TEST(ModuleDescriptorTest, MintingIsRefusedUnderAMarkAndIdempotentAfter) {
  Engine engine;
  ASSERT_FALSE(findModuleDimensions(engine.core));
  {
    const auto before = engine.arena.cellCount();
    const auto mark   = engine.arena.mark();
    const auto minted = ensureModuleDimensions(engine.core);
    ASSERT_FALSE(minted);
    EXPECT_EQ(minted.error().kind, FaultKind::OpenScope);
    EXPECT_EQ(engine.arena.cellCount(), before) << "a refusal mints nothing";
    ASSERT_TRUE(engine.arena.release(mark));
  }
  const auto minted = ensureModuleDimensions(engine.core);
  ASSERT_TRUE(minted);
  ASSERT_TRUE(findModuleDimensions(engine.core));
  // With every dimension named, a mark is no obstacle and nothing is minted.
  const auto before = engine.arena.cellCount();
  const auto mark   = engine.arena.mark();
  const auto again  = ensureModuleDimensions(engine.core);
  ASSERT_TRUE(again);
  EXPECT_EQ((*again)[ModuleDim::Kind], (*minted)[ModuleDim::Kind]);
  EXPECT_EQ(engine.arena.cellCount(), before);
  ASSERT_TRUE(engine.arena.release(mark));
}

TEST(ModuleDescriptorTest, TheBuilderRefusesASecondExportWithTheSameKey) {
  Engine engine;
  auto builder = oneRoutine(engine, "test:dup");
  const Export again{.key        = std::string("f"),
                     .kind       = SymbolKind::Routine,
                     .definition = {0},
                     .routine    = wingRoutine()};
  const auto refused = builder.addExport(again);
  ASSERT_FALSE(refused);
  EXPECT_EQ(refused.error().kind, FaultKind::DuplicateExport);

  // A predicate key is a different key from a name with the same text, and
  // two arities are two keys.
  const Export two{.key        = PredicateKey{.name = "f", .arity = 2},
                   .kind       = SymbolKind::PredicateSet,
                   .definition = {0},
                   .logic      = LogicDescriptor{}};
  Export three = two;
  three.key    = PredicateKey{.name = "f", .arity = 3};
  EXPECT_TRUE(builder.addExport(two));
  EXPECT_TRUE(builder.addExport(three));
  const auto dupPredicate = builder.addExport(three);
  ASSERT_FALSE(dupPredicate);
  EXPECT_EQ(dupPredicate.error().kind, FaultKind::DuplicateExport);
}

TEST(ModuleDescriptorTest, TheBuilderRefusesWhatTheValidityTableForbids) {
  Engine engine;
  const Chain chain = makeChain(engine);
  auto builder      = ModuleBuilder::create(engine.core, "test:valid", "1");
  ASSERT_TRUE(builder);
  const auto def = builder->addDefinition(chain.entry);
  ASSERT_TRUE(def);
  const auto refusedAs = [&](const Export &record) {
    const auto result = builder->addExport(record);
    EXPECT_FALSE(result) << keyName(record.key);
    return result ? std::optional<RefusalReason>{} : refusalOf(result.error());
  };
  const auto descriptorRefusal =
      std::optional<RefusalReason>{RefusalReason::MalformedDescriptor};

  // A predicate key on a Routine, a name on a PredicateSet.
  EXPECT_EQ(refusedAs({.key        = PredicateKey{.name = "p", .arity = 1},
                       .kind       = SymbolKind::Routine,
                       .definition = *def}),
            descriptorRefusal);
  EXPECT_EQ(refusedAs({.key        = std::string("p"),
                       .kind       = SymbolKind::PredicateSet,
                       .definition = *def}),
            descriptorRefusal);
  // A definition outside the table.
  EXPECT_EQ(refusedAs({.key        = std::string("far"),
                       .kind       = SymbolKind::Data,
                       .definition = {9}}),
            descriptorRefusal);
  // A Stream result port on a Routine makes it a Generator.
  RoutineDescriptor streaming = wingRoutine();
  streaming.results.push_back(
      {.cls = ParamClass::Stream, .arity = ResultArity::ExactlyOne});
  EXPECT_EQ(refusedAs({.key        = std::string("s"),
                       .kind       = SymbolKind::Routine,
                       .definition = *def,
                       .routine    = streaming}),
            descriptorRefusal);
  // A wing-bound Generator without a yield point.
  EXPECT_EQ(refusedAs({.key        = std::string("g"),
                       .kind       = SymbolKind::Generator,
                       .definition = *def,
                       .routine    = wingRoutine()}),
            descriptorRefusal);
  // A variadic formal that is not the last.
  RoutineDescriptor variadic = wingRoutine();
  variadic.parameters        = {{.presence = Presence::Variadic},
                                {.presence = Presence::Required}};
  EXPECT_EQ(refusedAs({.key        = std::string("v"),
                       .kind       = SymbolKind::Routine,
                       .definition = *def,
                       .routine    = variadic}),
            descriptorRefusal);
  // A convention the kind does not allow.
  EXPECT_EQ(refusedAs({.key        = std::string("c"),
                       .kind       = SymbolKind::ClosureTemplate,
                       .definition = *def,
                       .routine    = wingRoutine()}),
            descriptorRefusal);
  // A second Initializer.
  RoutineDescriptor init = wingRoutine();
  init.results           = {{}};
  ASSERT_TRUE(builder->addExport({.key        = std::string("init"),
                                  .kind       = SymbolKind::Initializer,
                                  .definition = *def,
                                  .routine    = init}));
  EXPECT_EQ(refusedAs({.key        = std::string("init2"),
                       .kind       = SymbolKind::Initializer,
                       .definition = *def,
                       .routine    = init}),
            descriptorRefusal);
}

// Three service records and six symbols over one template: every export
// keeps its own entry through its own reference cell, two exports of one
// kind both read their kind back, and every field returns as written.
TEST(ModuleDescriptorTest, AModuleOfSixSymbolsOverOneTemplateRoundTrips) {
  Engine engine;
  const Chain chain = makeChain(engine);
  auto builder      = ModuleBuilder::create(engine.core, "test:six", "2.1");
  ASSERT_TRUE(builder);
  const auto def = builder->addDefinition(chain.entry);
  const auto out = builder->addDefinition(chain.halt);
  ASSERT_TRUE(def && out);
  ASSERT_TRUE(builder->addOp(chain.entry));
  ASSERT_TRUE(builder->addOp(chain.halt));
  for (const auto *service : {"svc.c", "svc.a", "svc.b"})
    ASSERT_TRUE(builder->addService(
        {.service = service, .minVersion = 3, .required = true}));
  ASSERT_TRUE(builder->addExtension("ext.example", false));
  ModuleId dependency;
  dependency.sha256.fill(std::byte{0xab});
  const std::vector<ImportBinding> bindings{
      {.remote = std::string("helper"), .localAlias = std::string("h")},
      {.remote = PredicateKey{.name = "member", .arity = 2}, .localAlias = {}}};
  ASSERT_TRUE(builder->addDependency(dependency, bindings));

  RoutineDescriptor generator = wingRoutine();
  generator.parameters   = {{.name = std::string("x"), .cls = ParamClass::Cell},
                            {.name         = std::string("y"),
                             .cls          = ParamClass::Cell,
                             .presence     = Presence::Optional,
                             .defaultEntry = *out}};
  generator.results      = {{.cls = ParamClass::Cell}};
  generator.captures     = {{.name = "env"}};
  generator.namedActuals = NamedActuals::Accept;
  generator.yield        = YieldPoint{.haltOp = *out, .outCell = *def};

  std::vector<Export> exports{
      {.key        = PredicateKey{.name = "append", .arity = 3},
       .kind       = SymbolKind::PredicateSet,
       .definition = *def,
       .logic      = LogicDescriptor{}},
      {.key        = PredicateKey{.name = "append", .arity = 2},
       .kind       = SymbolKind::PredicateSet,
       .definition = *def,
       .logic      = LogicDescriptor{}},
      {.key        = std::string("eq"),
       .kind       = SymbolKind::Routine,
       .definition = *def,
       .routine    = wingRoutine()},
      {.key        = std::string("ne"),
       .kind       = SymbolKind::Routine,
       .definition = *def,
       .routine    = wingRoutine()},
      {.key        = std::string("gen"),
       .kind       = SymbolKind::Generator,
       .definition = *def,
       .routine    = generator},
      {.key        = std::string("table"),
       .kind       = SymbolKind::Data,
       .definition = *def,
       .payloads   = {{.namespaceId = "test.data",
                       .version     = 4,
                       .required    = false,
                       .root        = chain.halt,
                       .opaque      = std::int64_t{12}}}},
  };
  for (const auto &record : exports) ASSERT_TRUE(builder->addExport(record));
  const auto built = builder->build();
  ASSERT_TRUE(built) << built.error().message;

  const auto dims = findModuleDimensions(engine.core);
  ASSERT_TRUE(dims);
  const auto info = readModuleInfo(engine.core, *dims, built->module);
  ASSERT_TRUE(info) << info.error().message;
  EXPECT_EQ(info->path, "test:six");
  EXPECT_EQ(info->version, "2.1");
  EXPECT_EQ(info->id, built->id);
  EXPECT_EQ(info->format, kModuleManifestFormat);
  EXPECT_EQ(info->abi, kAbiVersion);
  ASSERT_EQ(info->services.size(), 3U);
  EXPECT_EQ(info->services[0].service, "svc.a") << "canonical order";
  EXPECT_EQ(info->services[2].minVersion, 3U);
  ASSERT_EQ(info->extensions.size(), 1U);
  EXPECT_FALSE(info->extensions[0].required);
  ASSERT_EQ(info->dependencies.size(), 1U);
  EXPECT_EQ(info->dependencies[0].id, dependency);
  EXPECT_EQ(info->dependencies[0].bindings, bindings);

  // Canonical symbol order: bytewise by name, then by arity.
  ASSERT_EQ(info->exports.size(), 6U);
  std::vector<std::string> order;
  for (const auto &exported : info->exports)
    order.push_back(std::holds_alternative<PredicateKey>(exported.key)
                        ? std::get<PredicateKey>(exported.key).display()
                        : keyName(exported.key));
  EXPECT_EQ(order, (std::vector<std::string>{"append/2", "append/3", "eq",
                                             "gen", "ne", "table"}));
  for (const auto &exported : info->exports) {
    const auto source = std::ranges::find(exports, exported.key, &Export::key);
    ASSERT_NE(source, exports.end());
    EXPECT_EQ(exported.kind, source->kind);
    EXPECT_EQ(exported.routine, source->routine) << keyName(exported.key);
    EXPECT_EQ(exported.logic, source->logic);
    ASSERT_EQ(exported.payloads.size(), source->payloads.size());
  }
  EXPECT_EQ(info->exports.back().payloads.front().namespaceId, "test.data");
  EXPECT_EQ(info->exports.back().payloads.front().version, 4U);

  // No fan-in: each export enters the shared definition through its own
  // reference cell, and each entry is the definition.
  std::set<CellRef> entryCells;
  for (const CellRef symbol : zigzag::rankAfter(engine.arena, built->module,
                                                engine.core.dims().symbols)) {
    const auto holder =
        engine.arena.linked(symbol, engine.core.dims().values, DimVector::POS);
    ASSERT_TRUE(holder);
    EXPECT_EQ(engine.arena.valueKindOf(*holder), xanadu::ValueKind::OpHandle);
    entryCells.insert(*holder);
    EXPECT_EQ(exportEntry(engine.core, symbol), chain.entry);
  }
  EXPECT_EQ(entryCells.size(), 6U);
  EXPECT_FALSE(engine.arena.linked(built->module, engine.core.dims().stdlib,
                                   DimVector::NEG))
      << "building never publishes";
}

TEST(ModuleDescriptorTest, AnExportOfAUniqueDefinitionLinksItsEntry) {
  Engine engine;
  auto builder     = oneRoutine(engine, "test:direct");
  const auto built = builder.build();
  ASSERT_TRUE(built);
  const auto symbol = engine.arena.linked(
      built->module, engine.core.dims().symbols, DimVector::POS);
  ASSERT_TRUE(symbol);
  const auto entry =
      engine.arena.linked(*symbol, engine.core.dims().values, DimVector::POS);
  ASSERT_TRUE(entry);
  EXPECT_NE(engine.arena.valueKindOf(*entry), xanadu::ValueKind::OpHandle);
  EXPECT_EQ(exportEntry(engine.core, *symbol), entry);
}

TEST(ModuleDescriptorTest, AnOutOfRangeOrdinalIsMalformed) {
  Engine engine;
  auto builder     = oneRoutine(engine, "test:ordinal");
  const auto built = builder.build();
  ASSERT_TRUE(built);
  const auto dims = findModuleDimensions(engine.core);
  ASSERT_TRUE(dims);
  const auto symbol = engine.arena.linked(
      built->module, engine.core.dims().symbols, DimVector::POS);
  ASSERT_TRUE(symbol);
  const auto kind =
      engine.arena.linked(*symbol, (*dims)[ModuleDim::Kind], DimVector::POS);
  ASSERT_TRUE(kind);
  ASSERT_TRUE(engine.arena.setValueBits(*kind, xanadu::ValueKind::Int64,
                                        static_cast<std::uint64_t>(99)));
  const auto info = readModuleInfo(engine.core, *dims, built->module);
  ASSERT_FALSE(info);
  EXPECT_EQ(info.error().kind, FaultKind::Malformed);
  EXPECT_EQ(refusalOf(info.error()), RefusalReason::MalformedDescriptor);
}

TEST(ModuleDescriptorTest, BuildingIsRefusedUnderAMark) {
  Engine engine;
  auto builder     = oneRoutine(engine, "test:marked");
  const auto mark  = engine.arena.mark();
  const auto built = builder.build();
  ASSERT_FALSE(built);
  EXPECT_EQ(built.error().kind, FaultKind::OpenScope);
  ASSERT_TRUE(engine.arena.release(mark));
  EXPECT_TRUE(builder.build());
}

} // namespace
