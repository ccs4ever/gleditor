/**
 * @file module_identity_test.cpp
 * @brief ModuleId: the closure walk's determinism, what it commits to, and
 *        where it stops (vortex-module-abi.md §6.1, §6.4; OAF-11b).
 */
#include <gtest/gtest.h>

#include <algorithm>
#include <string>
#include <unordered_set>

#include "module_test_support.hpp"

namespace {

using namespace module_test;

TEST(ModuleIdentityTest, AnIdIsSixtyFourLowercaseHexCharacters) {
  ModuleId id;
  for (std::size_t i = 0; i < id.sha256.size(); ++i)
    id.sha256[i] = static_cast<std::byte>(i * 7);
  const std::string hex = id.hex();
  EXPECT_EQ(hex.size(), 64U);
  EXPECT_EQ(ModuleId::fromHex(hex), id);
  std::string upper = hex;
  std::ranges::transform(upper, upper.begin(), [](char c) {
    return static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
  });
  EXPECT_FALSE(ModuleId::fromHex(upper)) << "one id has one spelling";
  EXPECT_FALSE(ModuleId::fromHex(hex.substr(1)));
}

// Two machines whose home, dimension, and cell numbers differ compute one id.
TEST(ModuleIdentityTest, EqualCodeHasOneIdWhateverTheCellNumbers) {
  Engine plain;
  auto first       = oneRoutine(plain, "test:same");
  const auto built = first.build();
  ASSERT_TRUE(built) << built.error().message;

  Engine shifted;
  for (int i = 0; i < 37; ++i) (void)shifted.arena.makeCell("padding");
  (void)shifted.core.findOrMintDimension("d.unrelated");
  auto second        = oneRoutine(shifted, "test:same");
  const auto rebuilt = second.build();
  ASSERT_TRUE(rebuilt) << rebuilt.error().message;
  EXPECT_NE(built->module, rebuilt->module);
  EXPECT_EQ(built->id, rebuilt->id);
}

TEST(ModuleIdentityTest, ThePathAndVersionAreOutsideTheDigest) {
  Engine engine;
  auto a            = oneRoutine(engine, "test:one");
  auto b            = oneRoutine(engine, "test:other");
  const auto first  = a.build();
  const auto second = b.build();
  ASSERT_TRUE(first && second);
  EXPECT_EQ(first->id, second->id);
}

TEST(ModuleIdentityTest, ADifferentConstantOrNameIsADifferentId) {
  Engine engine;
  auto base     = oneRoutine(engine, "test:x", "f", 7);
  auto constant = oneRoutine(engine, "test:x", "f", 8);
  auto renamed  = oneRoutine(engine, "test:x", "g", 7);
  const auto a  = base.build();
  const auto b  = constant.build();
  const auto c  = renamed.build();
  ASSERT_TRUE(a && b && c);
  EXPECT_NE(a->id, b->id);
  EXPECT_NE(a->id, c->id);
}

TEST(ModuleIdentityTest, TheManifestOrderAProducerUsesDoesNotMatter) {
  const auto withServices = [](Engine &engine,
                               const std::vector<std::string> &order) {
    auto builder = oneRoutine(engine, "test:svc");
    for (const auto &service : order)
      EXPECT_TRUE(builder.addService({.service = service, .minVersion = 1}));
    return builder.build();
  };
  Engine one;
  Engine two;
  const auto a = withServices(one, {"a", "b", "c"});
  const auto b = withServices(two, {"c", "a", "b"});
  ASSERT_TRUE(a && b);
  EXPECT_EQ(a->id, b->id);

  Engine three;
  const auto c = withServices(three, {"a", "b"});
  ASSERT_TRUE(c);
  EXPECT_NE(a->id, c->id) << "the manifest is part of the commitment";
}

TEST(ModuleIdentityTest, TheWalkRecomputesTheRecordedIdAndCollectsTheSets) {
  Engine engine;
  auto builder     = oneRoutine(engine, "test:sets");
  const auto built = builder.build();
  ASSERT_TRUE(built);
  const auto closure = walk(engine, built->module);
  ASSERT_TRUE(closure) << closure.error().message;
  EXPECT_EQ(closure->id, built->id);
  EXPECT_EQ(closure->recordedId, built->id);

  const std::unordered_set<CellRef> digest(closure->digestSet.begin(),
                                           closure->digestSet.end());
  const std::unordered_set<CellRef> copy(closure->copySet.begin(),
                                         closure->copySet.end());
  EXPECT_EQ(copy.size(), closure->copySet.size()) << "every cell once";
  EXPECT_EQ(closure->copySet.front(), built->module);
  EXPECT_FALSE(digest.contains(built->module)) << "M is the anchor";
  for (const CellRef cell : closure->digestSet)
    EXPECT_TRUE(copy.contains(cell));
  // The id row and the scalar rows travel with the module and are not hashed.
  const auto dims = findModuleDimensions(engine.core);
  ASSERT_TRUE(dims);
  for (const ModuleDim header :
       {ModuleDim::Id, ModuleDim::Version, ModuleDim::Format}) {
    const auto row =
        engine.arena.linked(built->module, (*dims)[header], DimVector::POS);
    ASSERT_TRUE(row);
    EXPECT_TRUE(copy.contains(*row));
    EXPECT_FALSE(digest.contains(*row));
  }
  // Every vouched cell is a reference cell of the copy set.
  EXPECT_FALSE(closure->vouched.empty());
  for (const CellRef cell : closure->vouched) {
    EXPECT_TRUE(copy.contains(cell));
    EXPECT_TRUE(engine.arena.handleTarget(cell));
  }
}

TEST(ModuleIdentityTest, AReferenceToHomeIsNotVouchedAndALinkToHomeRefuses) {
  Engine engine;
  const Chain chain = makeChain(engine);
  engine.core.bindInput(chain.halt, engine.core.home());
  auto builder = ModuleBuilder::create(engine.core, "test:home", "1");
  ASSERT_TRUE(builder);
  const auto def = builder->addDefinition(chain.entry);
  ASSERT_TRUE(builder->addOp(chain.entry));
  ASSERT_TRUE(builder->addOp(chain.halt));
  ASSERT_TRUE(builder->addExport({.key        = std::string("f"),
                                  .kind       = SymbolKind::Routine,
                                  .definition = *def,
                                  .routine    = wingRoutine()}));
  const auto built = builder->build();
  ASSERT_TRUE(built) << built.error().message;
  const auto closure = walk(engine, built->module);
  ASSERT_TRUE(closure);
  for (const CellRef cell : closure->vouched)
    EXPECT_NE(engine.arena.handleTarget(cell), engine.core.home());

  // A link to home is not content: the copy would not write it.
  ASSERT_TRUE(engine.arena.link(chain.halt, engine.core.dims().clause,
                                DimVector::POS, engine.core.home()));
  const auto refused = walk(engine, built->module);
  ASSERT_FALSE(refused);
  EXPECT_EQ(refused.error().kind, FaultKind::Unresolved);
}

TEST(ModuleIdentityTest, ReachingAnotherModulesCellIsUnresolved) {
  Engine engine;
  auto other       = oneRoutine(engine, "test:other");
  const auto first = other.build();
  ASSERT_TRUE(first);

  const Chain chain = makeChain(engine);
  // The code names the other module's cell: no id can cover it.
  engine.core.bindInput(chain.halt, first->module);
  auto builder = ModuleBuilder::create(engine.core, "test:reach", "1");
  ASSERT_TRUE(builder);
  const auto def = builder->addDefinition(chain.entry);
  ASSERT_TRUE(builder->addOp(chain.entry));
  ASSERT_TRUE(builder->addOp(chain.halt));
  ASSERT_TRUE(builder->addExport({.key        = std::string("f"),
                                  .kind       = SymbolKind::Routine,
                                  .definition = *def,
                                  .routine    = wingRoutine()}));
  const auto built = builder->build();
  ASSERT_FALSE(built);
  EXPECT_EQ(built.error().kind, FaultKind::Unresolved);
}

TEST(ModuleIdentityTest, AnInstructionOutsideTheOpEnumerationIsUnresolved) {
  Engine engine;
  const Chain chain = makeChain(engine);
  auto builder      = ModuleBuilder::create(engine.core, "test:ops", "1");
  ASSERT_TRUE(builder);
  const auto def = builder->addDefinition(chain.entry);
  ASSERT_TRUE(builder->addOp(chain.entry)); // the Halt is left out
  ASSERT_TRUE(builder->addExport({.key        = std::string("f"),
                                  .kind       = SymbolKind::Routine,
                                  .definition = *def,
                                  .routine    = wingRoutine()}));
  const auto built = builder->build();
  ASSERT_FALSE(built);
  EXPECT_EQ(built.error().kind, FaultKind::Unresolved);
}

TEST(ModuleIdentityTest, TheWalkStopsAtItsBound) {
  Engine engine;
  auto builder     = oneRoutine(engine, "test:bound");
  const auto built = builder.build();
  ASSERT_TRUE(built);
  const auto closure = walk(engine, built->module);
  ASSERT_TRUE(closure);
  const auto bounded = walk(engine, built->module, closure->digestSet.size());
  EXPECT_TRUE(bounded) << "a closure of exactly the bound fits";
  const auto over = walk(engine, built->module, closure->digestSet.size() - 1);
  ASSERT_FALSE(over);
  EXPECT_EQ(over.error().kind, FaultKind::Budget);
}

} // namespace
