// Cross-store loading (vortex-module-abi.md §6.9, §16.1 "Mesh and store"):
// a read-only mounted module runs from its verified store, a writable
// destination receives a promoted copy, a locator's id is checked against
// the bytes, an imported module keeps its author's origin, and one id is one
// module whatever the path or origin.
#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "../support/vortex_abi_fixture.hpp"
#include "common/xanadu/scroll.hpp"
#include "common/xanadu/vortex/module_runtime.hpp"
#include "module_package_support.hpp"

namespace module_test {
namespace {

using test_support::AbiFixture;

/// A store holding one promoted module, and a base over its current state.
struct MountedStore {
  Engine engine;
  xanadu::Store store;
  BuiltModule built;
  Manifold manifold;
  ContextBase base;

  explicit MountedStore(const std::string &path = "lib:add") {
    auto made = oneRoutine(engine, path).build();
    EXPECT_TRUE(made) << made.error().message;
    built = *made;
    authorStore(engine, built.module, store);
    manifold = store.rebuildManifold(store.primaryCurrentVersion());
    base = ContextBase{.manifold = &manifold, .reader = &store, .setup = {}};
  }
};

/// Instantiates @p id in @p f's current set and calls its `f`.
std::int64_t callF(AbiFixture &f, const std::string &path, const ModuleId &id) {
  const auto set = f.context->moduleSet();
  EXPECT_TRUE(set);
  const auto instance = f.context->instantiate(*set, id, {});
  EXPECT_TRUE(instance) << instance.error().message;
  const auto symbol = f.context->resolve(*set, path, ExportKey{"f"});
  EXPECT_TRUE(symbol) << symbol.error().message;
  const auto callee = f.context->bind(*symbol, *instance);
  EXPECT_TRUE(callee) << callee.error().message;
  auto scope = f.context->beginScope({});
  EXPECT_TRUE(scope);
  const auto done      = f.context->invoke(*scope, {.callee = *callee});
  const auto *returned = std::get_if<Returned>(&done.outcome);
  if (returned == nullptr || returned->values.empty()) return -1;
  return std::get<std::int64_t>(returned->values[0].view());
}

// A module promoted into a base store is in a context's set over that base
// without any import, and runs the same entry with the same result as the
// generation built in an arena.
TEST(ModuleCrossStoreTest, AReadOnlyMountedModuleRunsFromItsVerifiedStore) {
  MountedStore mounted;
  const auto located = locateModule(
      mounted.manifold, mounted.store,
      {.store = "mounted", .publication = "local", .module = mounted.built.id});
  ASSERT_TRUE(located) << located.error().message;

  AbiFixture over({}, &mounted.base);
  const auto set = over.context->moduleSet();
  ASSERT_TRUE(set);
  const auto id = over.context->lookup(*set, "lib:add");
  ASSERT_TRUE(id) << id.error().message;
  EXPECT_EQ(*id, mounted.built.id);
  EXPECT_EQ(callF(over, "lib:add", *id), 14);

  // The same module built in an arena: the same entry, the same answer.
  AbiFixture here;
  auto builder    = oneRoutine(here, "lib:add");
  const auto made = builder.finish(*here.context, {});
  ASSERT_TRUE(made) << made.error().message;
  ASSERT_TRUE(here.context->publish(std::nullopt, {{*made}}, {}));
  EXPECT_EQ(callF(here, "lib:add", mounted.built.id), 14);
}

// A locator names the exact id: another id is MissingModule, and bytes that
// hash elsewhere are IdentityMismatch.
TEST(ModuleCrossStoreTest, ALocatorChecksTheBytesAgainstItsId) {
  MountedStore mounted;
  const StoreModuleLocator wrong{
      .store = "mounted", .publication = "local", .module = ModuleId{}};
  const auto missing = locateModule(mounted.manifold, mounted.store, wrong);
  ASSERT_FALSE(missing);
  EXPECT_EQ(missing.error().kind, FaultKind::MissingModule);

  // Rewrite the constant the routine adds: the id row stays, the cells move.
  auto version       = mounted.store.primaryCurrentVersion();
  const auto dims    = storeDimensionList(mounted.manifold);
  const auto closure = walkModuleClosure(
      mounted.manifold, mounted.store,
      {.module     = storeModuleRank(mounted.manifold, mounted.store).front(),
       .home       = mounted.manifold.home(),
       .dimensions = dims});
  ASSERT_TRUE(closure);
  std::optional<CellRef> constant;
  for (const CellRef cell : closure->digestSet)
    if (mounted.manifold.asInt64(cell) == 7) constant = cell;
  ASSERT_TRUE(constant);
  const auto eight = mounted.store.userPermascroll().append("8");
  ASSERT_TRUE(eight);
  version             = mounted.store.setValue(version, *constant, *eight,
                                               xanadu::ValueKind::Int64, 8);
  const auto tampered = mounted.store.rebuildManifold(version);
  const auto refused  = locateModule(
      tampered, mounted.store,
      {.store = "mounted", .publication = "local", .module = mounted.built.id});
  ASSERT_FALSE(refused);
  EXPECT_EQ(refused.error().kind, FaultKind::IdentityMismatch);
}

// A writable destination receives a promoted copy: a package linked into a
// context, published, and exported from the context's arena into another
// store, which holds the same id.
TEST(ModuleCrossStoreTest, AWritableDestinationReceivesAPromotedCopy) {
  MountedStore source;
  Author author;
  const auto bytes = packModule(source.store, author.signer);
  ASSERT_TRUE(bytes) << bytes.error().message;
  AbiFixture f;
  test_support::ScopedTempDir directory("cross_store");
  const auto linked = f.context->verifyAndLink(
      {.bytes = *bytes, .directory = directory.path() / "store"}, {});
  ASSERT_TRUE(linked) << linked.error().message;
  ASSERT_TRUE(f.context->publish(std::nullopt, {{*linked}}, {}));
  const auto dims = findModuleDimensions(f.core);
  ASSERT_TRUE(dims);
  const auto module = findModuleById(f.core, *dims, source.built.id);
  ASSERT_TRUE(module);

  xanadu::Store destination;
  const auto exported = exportModule(f.core, *module, destination, {});
  ASSERT_TRUE(exported) << exported.error().message;
  EXPECT_EQ(exported->id, source.built.id);
  const auto fold = destination.rebuildManifold(exported->version);
  EXPECT_EQ(storeModuleId(fold, destination, exported->module),
            source.built.id);
}

// The origin row an author's export wrote reaches the importer through the
// package, and inspect reports it.
TEST(ModuleCrossStoreTest, AnImportedModuleKeepsItsAuthorsOrigin) {
  Engine engine;
  auto built = oneRoutine(engine, "lib:add").build();
  ASSERT_TRUE(built);
  const auto keys = xanadu::createMutableKeys();
  xanadu::Scroll sealed;
  sealed.publisher = keys.publicKey;
  sealed.salt      = "author";
  xanadu::Store store;
  const auto exported =
      exportModule(engine.core, built->module, store, {.sealedAs = &sealed});
  ASSERT_TRUE(exported) << exported.error().message;
  Author author;
  const auto bytes = packModule(store, author.signer);
  ASSERT_TRUE(bytes) << bytes.error().message;

  AbiFixture f;
  test_support::ScopedTempDir directory("cross_store");
  const auto linked = f.context->verifyAndLink(
      {.bytes = *bytes, .directory = directory.path() / "store"}, {});
  ASSERT_TRUE(linked) << linked.error().message;
  const auto info = f.context->inspect(*linked);
  ASSERT_TRUE(info) << info.error().message;
  ASSERT_TRUE(info->origin);
  EXPECT_EQ(info->origin->scroll, xanadu::scrollKey(sealed).value());
  EXPECT_EQ(info->id, built->id);
}

// Equal bytes under another path and with another origin are one module:
// the second import writes nothing and returns the generation the context
// has, under the path it has.
TEST(ModuleCrossStoreTest, EqualBytesWithAnotherPathOrOriginAreOneModule) {
  MountedStore first("lib:add");
  Engine engine;
  auto renamed = oneRoutine(engine, "lib:renamed").build();
  ASSERT_TRUE(renamed);
  ASSERT_EQ(renamed->id, first.built.id);
  const auto keys = xanadu::createMutableKeys();
  xanadu::Scroll sealed;
  sealed.publisher = keys.publicKey;
  sealed.salt      = "second-author";
  xanadu::Store secondStore;
  ASSERT_TRUE(exportModule(engine.core, renamed->module, secondStore,
                           {.sealedAs = &sealed}));
  Author author;
  const auto a = packModule(first.store, author.signer);
  const auto b = packModule(secondStore, author.signer);
  ASSERT_TRUE(a);
  ASSERT_TRUE(b);

  AbiFixture f;
  test_support::ScopedTempDir directory("cross_store");
  const auto one = f.context->verifyAndLink(
      {.bytes = *a, .directory = directory.path() / "a"}, {});
  ASSERT_TRUE(one) << one.error().message;
  ASSERT_TRUE(f.context->publish(std::nullopt, {{*one}}, {}));
  const auto cells = f.arena.cellCount();
  const auto two   = f.context->verifyAndLink(
      {.bytes = *b, .directory = directory.path() / "b"}, {});
  ASSERT_TRUE(two) << two.error().message;
  EXPECT_EQ(f.arena.cellCount(), cells) << "the second import writes nothing";
  const auto info = f.context->inspect(*two);
  ASSERT_TRUE(info);
  EXPECT_EQ(info->path, "lib:add");
  EXPECT_FALSE(info->origin) << "the existing cell keeps its own origin";
}

// One package in two contexts over different bases: each imports its own
// copy, and both copies have one ModuleId.
TEST(ModuleCrossStoreTest, OnePackageInTwoContextsOverDifferentBases) {
  MountedStore source;
  Author author;
  const auto bytes = packModule(source.store, author.signer);
  ASSERT_TRUE(bytes);
  xanadu::Store other;
  const auto otherBase = other.rebuildManifold(other.sliceGenesis({}));
  const ContextBase base{.manifold = &otherBase, .reader = &other, .setup = {}};
  AbiFixture plain;
  AbiFixture based({}, &base);
  test_support::ScopedTempDir directory("cross_store");
  for (auto *f : {&plain, &based}) {
    const auto linked = f->context->verifyAndLink(
        {.bytes     = *bytes,
         .directory = directory.path() / (f == &plain ? std::string{"plain"}
                                                      : std::string{"based"})},
        {});
    ASSERT_TRUE(linked) << linked.error().message;
    const auto info = f->context->inspect(*linked);
    ASSERT_TRUE(info);
    EXPECT_EQ(info->id, source.built.id);
    ASSERT_TRUE(f->context->publish(std::nullopt, {{*linked}}, {}));
    EXPECT_EQ(callF(*f, "lib:add", source.built.id), 14);
  }
}

} // namespace
} // namespace module_test
