// Module packages as `.xuzzpkg` containers (vortex-module-abi.md §6.8,
// §16.1 "Packages"): the round trip, determinism, and each refusal of the
// loader's seven checks, named, with nothing published.
#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "../support/vortex_abi_fixture.hpp"
#include "common/ui/vortex_host.hpp"
#include "common/xanadu/link_package.hpp"
#include "common/xanadu/scroll.hpp"
#include "common/xanadu/store_loader.hpp"
#include "common/xanadu/vortex/module_runtime.hpp"
#include "module_package_support.hpp"

namespace module_test {
namespace {

using test_support::AbiFixture;

/// One author's module, promoted into its own store and packaged.
struct Packaged {
  Engine engine;
  Author author;
  xanadu::Store store;
  BuiltModule built;
  xanadu::SessionPackage pkg;

  explicit Packaged(const std::int64_t constant = 7) {
    auto made = oneRoutine(engine, "lib:add", "f", constant).build();
    EXPECT_TRUE(made) << made.error().message;
    built = *made;
    authorStore(engine, built.module, store);
    auto package = buildModulePackage(store, author.signer);
    EXPECT_TRUE(package) << package.error().message;
    pkg = std::move(*package);
  }
};

/// The loader's refusal of @p bytes: Malformed{MalformedPackage} with
/// "check <n>" in its message.
void expectRefused(const std::vector<std::uint8_t> &bytes, const int check,
                   const std::string &mentions = {}) {
  test_support::ScopedTempDir directory("module_package");
  const auto loaded = loadModulePackage(bytes, directory.path() / "store", {});
  ASSERT_FALSE(loaded) << "check " << check << " passed";
  EXPECT_EQ(loaded.error().kind, FaultKind::Malformed)
      << loaded.error().message;
  const auto *detail = std::get_if<RefusalDetail>(&loaded.error().detail);
  ASSERT_NE(detail, nullptr);
  EXPECT_EQ(detail->reason, RefusalReason::MalformedPackage);
  EXPECT_THAT(loaded.error().message,
              testing::HasSubstr("check " + std::to_string(check)));
  if (!mentions.empty())
    EXPECT_THAT(loaded.error().message, testing::HasSubstr(mentions));
}

TEST(ModulePackageTest, APackageRoundTripsAndPublishesItsModule) {
  Packaged packaged;
  const auto bytes = bytesOf(packaged.pkg);
  // Deterministic: the store packaged again gives equal bytes.
  const auto again = packModule(packaged.store, packaged.author.signer);
  ASSERT_TRUE(again) << again.error().message;
  ASSERT_EQ(again->size(), bytes.size());
  const auto differs = std::ranges::mismatch(*again, bytes);
  EXPECT_EQ(differs.in1, again->end())
      << "the bytes differ at offset " << (differs.in1 - again->begin());

  // The section indexes the module; only the listed text is bundled.
  EXPECT_TRUE(packaged.pkg.primediaSlice.empty());
  EXPECT_FALSE(packaged.pkg.scrollFragments.empty());

  AbiFixture f;
  test_support::ScopedTempDir directory("module_package");
  const auto set0 = f.context->moduleSet();
  ASSERT_TRUE(set0);
  const auto linked = f.context->verifyAndLink(
      {.bytes = bytes, .directory = directory.path() / "store"}, {});
  ASSERT_TRUE(linked) << linked.error().message;
  const auto info = f.context->inspect(*linked);
  ASSERT_TRUE(info) << info.error().message;
  EXPECT_EQ(info->id, packaged.built.id);
  EXPECT_EQ(info->path, "lib:add");
  EXPECT_FALSE(f.context->lookup(*set0, "lib:add"))
      << "verifyAndLink publishes nothing";
  const auto published = f.context->publish(std::nullopt, {{*linked}}, {});
  ASSERT_TRUE(published) << published.error().message;
  const auto id = f.context->lookup(published->set, "lib:add");
  ASSERT_TRUE(id);
  EXPECT_EQ(*id, packaged.built.id);
  const auto instance = f.context->instantiate(published->set, *id, {});
  ASSERT_TRUE(instance) << instance.error().message;
  const auto symbol =
      f.context->resolve(published->set, "lib:add", ExportKey{"f"});
  ASSERT_TRUE(symbol);
  const auto callee = f.context->bind(*symbol, *instance);
  ASSERT_TRUE(callee) << callee.error().message;
  auto scope = f.context->beginScope({});
  ASSERT_TRUE(scope);
  const auto done      = f.context->invoke(*scope, {.callee = *callee});
  const auto *returned = std::get_if<Returned>(&done.outcome);
  ASSERT_NE(returned, nullptr);
  ASSERT_EQ(returned->values.size(), 1U);
  EXPECT_EQ(std::get<std::int64_t>(returned->values[0].view()), 14);
}

// A renewed certificate changes the package bytes and not the ModuleId.
TEST(ModulePackageTest, ACertificateChangesTheBytesAndNotTheId) {
  Packaged packaged;
  PackageSigner renewed = packaged.author.signer;
  renewed.deviceCert    = packaged.author.certificate();
  const auto first      = packModule(packaged.store, packaged.author.signer);
  const auto second     = packModule(packaged.store, renewed);
  ASSERT_TRUE(first);
  ASSERT_TRUE(second);
  if (renewed.deviceCert != packaged.author.signer.deviceCert)
    EXPECT_NE(*first, *second);
  test_support::ScopedTempDir directory("module_package");
  const auto a = loadModulePackage(*first, directory.path() / "a", {});
  const auto b = loadModulePackage(*second, directory.path() / "b", {});
  ASSERT_TRUE(a) << a.error().message;
  ASSERT_TRUE(b) << b.error().message;
  EXPECT_EQ(a->closure.id, b->closure.id);
  EXPECT_EQ(a->closure.id, packaged.built.id);
}

TEST(ModulePackageTest, AChangedByteInAMemberIsCheckOne) {
  {
    Packaged packaged;
    auto pkg = packaged.pkg;
    reinterpret_cast<std::uint8_t *>(pkg.opsNodes.data())[3] ^= 0x01U;
    expectRefused(bytesOf(pkg), 1, "hash");
  }
  {
    Packaged packaged;
    auto pkg = packaged.pkg;
    pkg.storeTables.back() ^= 0x01U;
    expectRefused(bytesOf(pkg), 1, "hash");
  }
  {
    Packaged packaged;
    auto pkg = packaged.pkg;
    pkg.scrollFragments.front().bytes.front() ^= 0x01U;
    expectRefused(bytesOf(pkg), 1, "hash");
  }
}

TEST(ModulePackageTest, ABadSignatureOrCertificateIsCheckOne) {
  {
    Packaged packaged;
    auto pkg = packaged.pkg;
    pkg.signature[0] ^= 0x01U;
    expectRefused(bytesOf(pkg), 1, "signature");
  }
  {
    Packaged packaged;
    const Author stranger("stranger_device");
    auto pkg = resigned(
        packaged.pkg, packaged.author, [&](xanadu::SessionManifest &manifest) {
          manifest.deviceCertSha256 =
              xanadu::computeSha256Hex(stranger.signer.deviceCert);
        });
    pkg.deviceCert = stranger.signer.deviceCert;
    expectRefused(bytesOf(pkg), 1, "certificate");
  }
}

TEST(ModulePackageTest, AMissingMemberHashIsCheckThree) {
  for (const auto &edit :
       std::vector<std::function<void(xanadu::SessionManifest &)>>{
           [](auto &m) { m.opsSha256.clear(); },
           [](auto &m) { m.storeTablesSha256.clear(); },
           [](auto &m) {
             auto &entry = m.scrollFragmentEntries.front();
             entry       = entry.substr(0, entry.rfind(':') + 1);
           }}) {
    Packaged packaged;
    expectRefused(bytesOf(resigned(packaged.pkg, packaged.author, edit)), 3);
  }
}

// A fragment member the manifest does not list: the container takes it by
// file name and hashes it itself, which proves nothing (gap 2).
TEST(ModulePackageTest, AFragmentWithNoManifestEntryIsCheckThree) {
  Packaged packaged;
  const auto pkg = resigned(packaged.pkg, packaged.author,
                            [](xanadu::SessionManifest &manifest) {
                              manifest.scrollFragmentEntries.clear();
                              manifest.scrollFragmentCount = 0;
                            });
  expectRefused(bytesOf(pkg), 3, "scroll_fragment_");
}

TEST(ModulePackageTest, AListedSpanNoFragmentCoversIsCheckFive) {
  Packaged packaged;
  auto pkg       = packaged.pkg;
  auto &fragment = pkg.scrollFragments.front();
  fragment.length -= 1;
  fragment.bytes.pop_back();
  fragment.sha256.clear();
  expectRefused(bytesOf(resigned(pkg, packaged.author, [](auto &) {})), 5,
                "missing fragment");
}

TEST(ModulePackageTest, AFragmentNoListedSpanCoversIsCheckFive) {
  Packaged packaged;
  auto pkg       = packaged.pkg;
  const auto end = pkg.scrollFragments.back().end();
  pkg.addScrollFragment({.scrollId = xanadu::localScroll,
                         .start    = end + 100,
                         .length   = 4,
                         .bytes    = {'e', 'x', 't', 'r'},
                         .sha256   = {}});
  expectRefused(bytesOf(resigned(pkg, packaged.author, [](auto &) {})), 5,
                "unlisted primedia");
}

TEST(ModulePackageTest, AFragmentOfAnUnrecordedScrollIsCheckFive) {
  Packaged packaged;
  auto pkg = packaged.pkg;
  pkg.addScrollFragment({.scrollId = 7,
                         .start    = 0,
                         .length   = 4,
                         .bytes    = {'f', 'a', 'r', '!'},
                         .sha256   = {}});
  expectRefused(bytesOf(resigned(pkg, packaged.author, [](auto &) {})), 5,
                "store.tables lacks");
}

TEST(ModulePackageTest, AnotherOpsFormatIsCheckTwo) {
  Packaged packaged;
  const auto pkg = resigned(packaged.pkg, packaged.author, [](auto &m) {
    setField(m, std::string{kModuleOpsFormatKey}, "7");
  });
  expectRefused(bytesOf(pkg), 2, "module_ops_format");
}

TEST(ModulePackageTest, ASessionPackageIsCheckTwo) {
  Author author;
  xanadu::Store plain;
  const auto v1  = plain.insert({}, 0, "a document");
  const auto pkg = xanadu::createFatStorePackage(
      plain, author.signer.deviceId, author.signer.devicePrivateKey,
      author.signer.masterFingerprint, "0", v1.str(), false, {}, {},
      author.signer.deviceCert);
  ASSERT_TRUE(pkg);
  expectRefused(bytesOf(*pkg), 2, "module_format");
}

// A module_id re-signed to disagree with the cells: the recompute decides.
TEST(ModulePackageTest, AForgedModuleIdIsCheckSeven) {
  Packaged packaged;
  Packaged other(9);
  const auto pkg = resigned(packaged.pkg, packaged.author, [&](auto &m) {
    setField(m, std::string{kModuleIdKey}, other.built.id.hex());
  });
  expectRefused(bytesOf(pkg), 7, packaged.built.id.hex());
}

TEST(ModulePackageTest, ALinkPackageIsCheckFour) {
  Packaged packaged;
  auto pkg           = packaged.pkg;
  const auto curator = xanadu::createMutableKeys();
  pkg.addLinkPackage(xanadu::publishLinkPackage(curator, "salt", "links", 1,
                                                1700000000, {}, {}));
  expectRefused(bytesOf(resigned(pkg, packaged.author, [](auto &) {})), 4,
                "link package");
}

TEST(ModulePackageTest, AManifestOverTheBoundIsRefused) {
  Packaged packaged;
  test_support::ScopedTempDir directory("module_package");
  RuntimeLimits tight;
  tight.moduleMaxManifestBytes = 64;
  const auto loaded            = loadModulePackage(bytesOf(packaged.pkg),
                                                   directory.path() / "store", {}, tight);
  ASSERT_FALSE(loaded);
  EXPECT_THAT(loaded.error().message,
              testing::HasSubstr("vortex.module.max_manifest_bytes"));
}

// A refused package publishes nothing and leaves the context's set as it
// was; a session import of a module package is WrongPackageKind (PR-23).
TEST(ModulePackageTest, ARefusalPublishesNothingAndSessionImportRefuses) {
  Packaged packaged;
  auto pkg = packaged.pkg;
  pkg.signature[0] ^= 0x01U;
  AbiFixture f;
  const auto before = f.context->moduleSet();
  ASSERT_TRUE(before);
  test_support::ScopedTempDir directory("module_package");
  const auto bytes   = bytesOf(pkg);
  const auto refused = f.context->verifyAndLink(
      {.bytes = bytes, .directory = directory.path() / "store"}, {});
  ASSERT_FALSE(refused);
  EXPECT_EQ(refused.error().kind, FaultKind::Malformed);
  const auto after = f.context->moduleSet();
  ASSERT_TRUE(after);
  EXPECT_FALSE(f.context->lookup(*after, "lib:add"));

  const auto file = directory.path() / "lib.xuzzpkg";
  ASSERT_TRUE(xanadu::exportPackage(packaged.pkg, file));
  const auto session =
      xanadu::importStorePackage(file, directory.path() / "station");
  ASSERT_FALSE(session);
  EXPECT_EQ(session.error(), xanadu::SessionValidationError::WrongPackageKind);
}

// :export-lib and :import-lib go through the package: a host over a store
// writes its module as a .xuzzpkg, and a second host imports and publishes
// it once.
TEST(ModulePackageTest, TheHostLibraryCommandsUseThePackage) {
  xanadu::Store hostStore;
  const auto hostBase = hostStore.rebuildManifold(hostStore.sliceGenesis({}));
  zigzag::vortex::VortexHost host(&hostBase);
  auto built = oneRoutine(host.primaryContext(), "lib:hosted").build();
  ASSERT_TRUE(built) << built.error().message;
  ASSERT_TRUE(publishModule(host.primaryContext().core, built->module));
  Author author;
  host.setLibrarySigner(author.signer);
  test_support::ScopedTempDir directory("module_package");
  const auto file = (directory.path() / "hosted.xuzzpkg").string();
  ASSERT_TRUE(host.exportLibrary("lib:hosted", file));

  zigzag::vortex::VortexHost reader;
  const auto &core = reader.primaryContext().core;
  ASSERT_FALSE(findModuleByPath(core, "lib:hosted"));
  ASSERT_TRUE(reader.importLibrary(file));
  const auto imported = findModuleByPath(core, "lib:hosted");
  ASSERT_TRUE(imported);
  const auto dims = findModuleDimensions(core);
  ASSERT_TRUE(dims);
  EXPECT_EQ(recordedModuleId(core, *dims, *imported), built->id);
  const auto ranked = std::ranges::distance(
      rankAfter(reader.arena(), core.home(), core.dims().stdlib));
  ASSERT_TRUE(reader.importLibrary(file)) << "a second import is a no-op";
  EXPECT_EQ(std::ranges::distance(
                rankAfter(reader.arena(), core.home(), core.dims().stdlib)),
            ranked);
}

} // namespace
} // namespace module_test
