// The extension gate and its foundation (vortex-module-abi-extensions.md §3,
// OAF-34, PR-25): the registry, a module that names an unknown or unavailable
// extension refused by name on every route into a context, the ABI range rule
// of vortex-module-abi.md §7.11, the opcode rows' `extension` and
// `requiresService` fields, and the module-level payload block.
#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

#include "../support/vortex_abi_fixture.hpp"
#include "common/xanadu/vortex/module_extensions.hpp"
#include "common/xanadu/vortex/module_runtime.hpp"
#include "module_package_support.hpp"

namespace module_test {
namespace {

using test_support::AbiFixture;

constexpr std::string_view kFuture = "ext.future";

const ExtensionDetail *extensionOf(const Fault &fault) {
  return std::get_if<ExtensionDetail>(&fault.detail);
}

// -- the pieces that build modules -------------------------------------------

/// A routine module, with a Data export whose kind ordinal this runtime does
/// not have: what a module that uses an extension's appended enumerator looks
/// like to a runtime without the extension.
void addFutureKind(ModuleBuilder &builder) {
  ASSERT_TRUE(builder.addExport({.key        = std::string("later"),
                                 .kind       = static_cast<SymbolKind>(10),
                                 .definition = DefinitionRef{0}}));
}

/// Rewrites the ABI rows of a built module and its id row to match, as a
/// module written by another build would carry them. Test-side, because the
/// builder only ever writes this runtime's own constants.
void rewriteAbi(Engine &engine, BuiltModule &built, const std::int64_t major,
                const std::int64_t min) {
  const auto dims = findModuleDimensions(engine.core);
  ASSERT_TRUE(dims);
  const auto set = [&](const ModuleDim dim, const std::int64_t value) {
    const auto cell =
        engine.arena.linked(built.module, (*dims)[dim], DimVector::POS);
    ASSERT_TRUE(cell);
    ASSERT_TRUE(engine.arena.setValueBits(*cell, xanadu::ValueKind::Int64,
                                          static_cast<std::uint64_t>(value)));
  };
  set(ModuleDim::AbiMajor, major);
  set(ModuleDim::AbiMin, min);
  const auto closure = walk(engine, built.module);
  ASSERT_TRUE(closure) << closure.error().message;
  const auto idCell =
      engine.arena.linked(built.module, (*dims)[ModuleDim::Id], DimVector::POS);
  ASSERT_TRUE(idCell);
  const std::array spans{engine.arena.intern(closure->id.hex())};
  ASSERT_TRUE(engine.arena.setContent(*idCell, spans));
  built.id = closure->id;
}

/// One author's module, packaged. @p prepare edits the builder before it is
/// built and @p after edits the built cells.
struct Authored {
  Engine engine;
  Author author;
  xanadu::Store store;
  BuiltModule built;
  std::vector<std::uint8_t> bytes;

  explicit Authored(
      const std::function<void(ModuleBuilder &)> &prepare       = {},
      const std::function<void(Engine &, BuiltModule &)> &after = {}) {
    auto builder = oneRoutine(engine, "lib:ext");
    if (prepare) prepare(builder);
    auto made = builder.build();
    EXPECT_TRUE(made) << made.error().message;
    built = *made;
    if (after) after(engine, built);
    authorStore(engine, built.module, store);
    auto package = buildModulePackage(store, author.signer);
    EXPECT_TRUE(package) << package.error().message;
    bytes = bytesOf(*package);
  }

  Result<ModuleHandle> link(AbiFixture &f) const {
    test_support::ScopedTempDir directory("module_extension");
    return f.context->verifyAndLink(
        {.bytes = bytes, .directory = directory.path() / "store"}, {});
  }
};

// -- the registry
// --------------------------------------------------------------

TEST(ModuleExtensionRegistryTest, NothingIsEnabledUntilAHostEnablesIt) {
  AbiFixture f;
  EXPECT_FALSE(f.runtime->hasExtension(kFuture));
  EXPECT_FALSE(f.runtime->hasExtension(""));
  EXPECT_EQ(f.runtime->enableExtension(std::string{kFuture}), f.runtime.get())
      << "setters chain";
  EXPECT_TRUE(f.runtime->hasExtension(kFuture));
  EXPECT_FALSE(f.runtime->hasExtension("ext.future.2"))
      << "an id is its own version: another id is another extension";
  EXPECT_FALSE(f.runtime->hasExtension("ext.futur"));
}

TEST(ModuleExtensionRegistryTest,
     AnEmptyIdIsAProgrammingErrorAndEnablesNothing) {
  AbiFixture f;
  EXPECT_THROW(f.runtime->enableExtension(""), std::invalid_argument);
  EXPECT_FALSE(f.runtime->hasExtension(""));
}

TEST(ModuleExtensionRegistryTest,
     ARuntimesContextsShareItAndAnotherRuntimeDoesNot) {
  AbiFixture first;
  AbiFixture second;
  first.runtime->enableExtension("ext.shared");
  const auto context = first.runtime->createContext({});
  ASSERT_TRUE(context) << context.error().message;
  first.runtime->enableExtension("ext.later");
  EXPECT_TRUE(first.runtime->hasExtension("ext.shared"));
  EXPECT_TRUE(first.runtime->hasExtension("ext.later"))
      << "an id enabled after a context exists is seen by it";
  EXPECT_FALSE(second.runtime->hasExtension("ext.shared"));
}

// -- finish -------------------------------------------------------------------

TEST(ModuleExtensionGateTest,
     FinishRefusesARequiredExtensionByNameUntilEnabled) {
  AbiFixture f;
  auto builder = oneRoutine(f, "lib:ext");
  ASSERT_TRUE(builder.addExtension(std::string{kFuture}, true));
  const auto refused = builder.finish(*f.context, {});
  ASSERT_FALSE(refused);
  EXPECT_EQ(refused.error().kind, FaultKind::Unsupported);
  const auto *detail = extensionOf(refused.error());
  ASSERT_NE(detail, nullptr);
  EXPECT_EQ(detail->id, kFuture);
  EXPECT_THAT(refused.error().message, testing::HasSubstr("lib:ext"));
  EXPECT_THAT(refused.error().message,
              testing::HasSubstr(std::string{kFuture}));

  f.runtime->enableExtension(std::string{kFuture});
  auto again = oneRoutine(f, "lib:ext");
  ASSERT_TRUE(again.addExtension(std::string{kFuture}, true));
  const auto accepted = again.finish(*f.context, {});
  EXPECT_TRUE(accepted) << accepted.error().message;
}

TEST(ModuleExtensionGateTest, AnEnabledExtensionDoesNotAcceptAnotherId) {
  AbiFixture f;
  f.runtime->enableExtension("ext.sandbox");
  auto builder = oneRoutine(f, "lib:ext");
  ASSERT_TRUE(builder.addExtension("ext.sandbox.2", true));
  const auto refused = builder.finish(*f.context, {});
  ASSERT_FALSE(refused);
  ASSERT_NE(extensionOf(refused.error()), nullptr);
  EXPECT_EQ(extensionOf(refused.error())->id, "ext.sandbox.2");
}

TEST(ModuleExtensionGateTest, AnUnknownOptionalExtensionIsIgnoredInFinish) {
  AbiFixture f;
  auto builder = oneRoutine(f, "lib:ext");
  ASSERT_TRUE(builder.addExtension(std::string{kFuture}, false));
  const auto accepted = builder.finish(*f.context, {});
  EXPECT_TRUE(accepted) << accepted.error().message;
}

TEST(ModuleExtensionGateTest, TheFirstUnavailableRequiredExtensionIsNamed) {
  AbiFixture f;
  f.runtime->enableExtension("ext.a");
  auto builder = oneRoutine(f, "lib:ext");
  ASSERT_TRUE(builder.addExtension("ext.a", true));
  ASSERT_TRUE(builder.addExtension("ext.b", true));
  ASSERT_TRUE(builder.addExtension("ext.c", false));
  const auto refused = builder.finish(*f.context, {});
  ASSERT_FALSE(refused);
  ASSERT_NE(extensionOf(refused.error()), nullptr);
  EXPECT_EQ(extensionOf(refused.error())->id, "ext.b");
}

// -- verifyAndLink ------------------------------------------------------------

TEST(ModuleExtensionGateTest, VerifyAndLinkRefusesARequiredExtensionByName) {
  const Authored authored([](ModuleBuilder &b) {
    ASSERT_TRUE(b.addExtension(std::string{kFuture}, true));
  });
  AbiFixture f;
  const auto before = f.context->moduleSet();
  ASSERT_TRUE(before);
  const auto refused = authored.link(f);
  ASSERT_FALSE(refused);
  EXPECT_EQ(refused.error().kind, FaultKind::Unsupported);
  ASSERT_NE(extensionOf(refused.error()), nullptr);
  EXPECT_EQ(extensionOf(refused.error())->id, kFuture);

  f.runtime->enableExtension(std::string{kFuture});
  const auto linked = authored.link(f);
  ASSERT_TRUE(linked) << linked.error().message;
  const auto info = f.context->inspect(*linked);
  ASSERT_TRUE(info);
  EXPECT_EQ(info->id, authored.built.id);
  ASSERT_EQ(info->extensions.size(), 1U);
  EXPECT_EQ(info->extensions[0].id, kFuture);
}

TEST(ModuleExtensionGateTest,
     AnUnknownOptionalExtensionIsIgnoredInVerifyAndLink) {
  const Authored authored([](ModuleBuilder &b) {
    ASSERT_TRUE(b.addExtension(std::string{kFuture}, false));
  });
  AbiFixture f;
  const auto linked = authored.link(f);
  EXPECT_TRUE(linked) << linked.error().message;
}

// The defect of finding 2: the decoder range-checks every enumerator before
// the extension list was read, so a module using an extension's appended
// SymbolKind failed as Malformed, whatever it required.
TEST(ModuleExtensionGateTest,
     AModuleUsingAnAppendedEnumeratorIsRefusedByTheExtensionsName) {
  const Authored authored([](ModuleBuilder &b) {
    addFutureKind(b);
    ASSERT_TRUE(b.addExtension(std::string{kFuture}, true));
  });
  AbiFixture f;
  const auto refused = authored.link(f);
  ASSERT_FALSE(refused);
  EXPECT_EQ(refused.error().kind, FaultKind::Unsupported)
      << refused.error().message;
  ASSERT_NE(extensionOf(refused.error()), nullptr);
  EXPECT_EQ(extensionOf(refused.error())->id, kFuture);

  // With the extension enabled the decode runs, and this runtime has no such
  // enumerator, which is what Malformed is for. It proves the order.
  f.runtime->enableExtension(std::string{kFuture});
  const auto decoded = authored.link(f);
  ASSERT_FALSE(decoded);
  EXPECT_EQ(decoded.error().kind, FaultKind::Malformed);
  const auto *detail = std::get_if<RefusalDetail>(&decoded.error().detail);
  ASSERT_NE(detail, nullptr);
  EXPECT_EQ(detail->reason, RefusalReason::MalformedDescriptor);
}

TEST(ModuleExtensionGateTest,
     AModuleUsingAnAppendedEnumeratorWithoutNamingItIsMalformed) {
  const Authored authored([](ModuleBuilder &b) { addFutureKind(b); });
  AbiFixture f;
  const auto refused = authored.link(f);
  ASSERT_FALSE(refused);
  EXPECT_EQ(refused.error().kind, FaultKind::Malformed);
}

TEST(ModuleExtensionGateTest, TheGateReaderSucceedsWhereTheFullDecodeCannot) {
  Engine engine;
  auto builder = oneRoutine(engine, "lib:ext");
  addFutureKind(builder);
  ASSERT_TRUE(builder.addExtension(std::string{kFuture}, true));
  const auto built = builder.build();
  ASSERT_TRUE(built) << built.error().message;
  const auto dims = findModuleDimensions(engine.core);
  ASSERT_TRUE(dims);
  EXPECT_FALSE(readModuleInfo(engine.vm, *dims, built->module));
  const auto gate = readModuleGate(engine.vm, *dims, built->module);
  ASSERT_TRUE(gate) << gate.error().message;
  EXPECT_EQ(gate->abi, kAbiVersion);
  ASSERT_EQ(gate->extensions.size(), 1U);
  EXPECT_EQ(gate->extensions[0],
            (ExtensionRequirement{std::string{kFuture}, true}));
}

// -- instantiate --------------------------------------------------------------

/// A store holding one module that requires @p extension, and a base over it:
/// a module that reaches a context without finish or verifyAndLink.
struct MountedExtension {
  Engine engine;
  xanadu::Store store;
  BuiltModule built;
  Manifold manifold;
  ContextBase base;

  explicit MountedExtension(const std::string &extension) {
    auto builder = oneRoutine(engine, "lib:ext");
    EXPECT_TRUE(builder.addExtension(extension, true));
    auto made = builder.build();
    EXPECT_TRUE(made) << made.error().message;
    built = *made;
    authorStore(engine, built.module, store);
    manifold = store.rebuildManifold(store.primaryCurrentVersion());
    base = ContextBase{.manifold = &manifold, .reader = &store, .setup = {}};
  }
};

TEST(ModuleExtensionGateTest,
     InstantiateRefusesABaseResidentModuleRequiringAnUnavailableExtension) {
  MountedExtension mounted(std::string{kFuture});
  AbiFixture over({}, &mounted.base);
  const auto set = over.context->moduleSet();
  ASSERT_TRUE(set);
  const auto id = over.context->lookup(*set, "lib:ext");
  ASSERT_TRUE(id) << id.error().message;
  const auto refused = over.context->instantiate(*set, *id, {});
  ASSERT_FALSE(refused);
  EXPECT_EQ(refused.error().kind, FaultKind::Unsupported);
  ASSERT_NE(extensionOf(refused.error()), nullptr);
  EXPECT_EQ(extensionOf(refused.error())->id, kFuture);

  over.runtime->enableExtension(std::string{kFuture});
  const auto accepted = over.context->instantiate(*set, *id, {});
  EXPECT_TRUE(accepted) << accepted.error().message;
}

// -- the ABI range ------------------------------------------------------------

TEST(ModuleAbiRangeTest, TheRuleAcceptsOneMajorAndNoMinorAboveTheRuntimes) {
  EXPECT_FALSE(checkAbiRange({1, 0}, "m"));
  EXPECT_FALSE(checkAbiRange({1, 0}, "m", {1, 3}));
  EXPECT_FALSE(checkAbiRange({1, 3}, "m", {1, 3}));
  const auto above = checkAbiRange({1, 4}, "lib:m", {1, 3});
  ASSERT_TRUE(above);
  EXPECT_EQ(above->kind, FaultKind::Unsupported);
  const auto *detail = std::get_if<AbiDetail>(&above->detail);
  ASSERT_NE(detail, nullptr);
  EXPECT_EQ(detail->required, (AbiVersion{1, 4}));
  EXPECT_EQ(detail->have, (AbiVersion{1, 3}));
  EXPECT_THAT(above->message, testing::HasSubstr("lib:m"));
  for (const std::uint32_t major : {0U, 2U, 9U}) {
    const auto other = checkAbiRange({major, 0}, "m");
    ASSERT_TRUE(other) << major;
    EXPECT_EQ(other->kind, FaultKind::Unsupported) << major;
  }
}

TEST(ModuleAbiRangeTest, AMajorOfTwoIsUnsupportedWithAnAbiDetail) {
  const Authored authored(
      {}, [](Engine &e, BuiltModule &b) { rewriteAbi(e, b, 2, 0); });
  AbiFixture f;
  const auto refused = authored.link(f);
  ASSERT_FALSE(refused);
  EXPECT_EQ(refused.error().kind, FaultKind::Unsupported);
  const auto *detail = std::get_if<AbiDetail>(&refused.error().detail);
  ASSERT_NE(detail, nullptr);
  EXPECT_EQ(detail->required, (AbiVersion{2, 0}));
  EXPECT_EQ(detail->have, kAbiVersion);
}

TEST(ModuleAbiRangeTest,
     AMinimumAboveTheRuntimesMinorIsUnsupportedWithAnAbiDetail) {
  const Authored authored(
      {}, [](Engine &e, BuiltModule &b) { rewriteAbi(e, b, 1, 1); });
  AbiFixture f;
  const auto refused = authored.link(f);
  ASSERT_FALSE(refused);
  EXPECT_EQ(refused.error().kind, FaultKind::Unsupported);
  const auto *detail = std::get_if<AbiDetail>(&refused.error().detail);
  ASSERT_NE(detail, nullptr);
  EXPECT_EQ(detail->required, (AbiVersion{1, 1}));
}

TEST(ModuleAbiRangeTest, ANegativeAbiRowIsMalformedAndNotARange) {
  const Authored authored(
      {}, [](Engine &e, BuiltModule &b) { rewriteAbi(e, b, 1, -1); });
  AbiFixture f;
  const auto refused = authored.link(f);
  ASSERT_FALSE(refused);
  EXPECT_EQ(refused.error().kind, FaultKind::Malformed);
}

TEST(ModuleAbiRangeTest, TheRangeIsCheckedBeforeTheExtensionList) {
  const Authored authored(
      [](ModuleBuilder &b) {
        ASSERT_TRUE(b.addExtension(std::string{kFuture}, true));
      },
      [](Engine &e, BuiltModule &b) { rewriteAbi(e, b, 2, 0); });
  AbiFixture f;
  const auto refused = authored.link(f);
  ASSERT_FALSE(refused);
  EXPECT_TRUE(std::holds_alternative<AbiDetail>(refused.error().detail))
      << "a module of another major is not read any further";
}

TEST(ModuleAbiRangeTest, AModuleOfThisRuntimesRangeLoadsAndKeepsItsId) {
  const Authored authored;
  AbiFixture f;
  const auto linked = authored.link(f);
  ASSERT_TRUE(linked) << linked.error().message;
  const auto info = f.context->inspect(*linked);
  ASSERT_TRUE(info);
  EXPECT_EQ(info->abi, kAbiVersion);
  EXPECT_EQ(info->id, authored.built.id);
}

// -- opcode rows against the module ------------------------------------------

/// A table of three rows: a core one, one that needs an extension, and one
/// that reaches a service; the real table has no such row yet.
struct SyntheticRows {
  std::array<OpcodeInfo, 4> rows{};
  SyntheticRows() {
    rows[0] = {.kind = OpcodeKind::Add, .identifier = "Plain"};
    rows[1] = {.kind       = OpcodeKind::Sub,
               .identifier = "NeedsExtension",
               .extension  = "ext.row"};
    rows[2] = {.kind            = OpcodeKind::Mul,
               .identifier      = "NeedsService",
               .requiresService = "svc.row"};
    rows[3] = {.kind            = OpcodeKind::Div,
               .identifier      = "NeedsBoth",
               .extension       = "ext.row",
               .requiresService = "svc.row"};
  }
  [[nodiscard]] RowLookup lookup() const {
    return [this](const std::int64_t ordinal) -> const OpcodeInfo * {
      return ordinal >= 0 && ordinal < static_cast<std::int64_t>(rows.size())
                 ? &rows[static_cast<std::size_t>(ordinal)]
                 : nullptr;
    };
  }
};

std::optional<Fault> check(const SyntheticRows &table,
                           const std::vector<std::int64_t> &ordinals,
                           const std::vector<ExtensionRequirement> &extensions,
                           const std::vector<ServiceRequirement> &services) {
  std::vector<OpRow> ops;
  CellRef cell = 40;
  for (const auto ordinal : ordinals)
    ops.push_back({.op = cell++, .ordinal = ordinal});
  return checkOpcodeRows(ops, "lib:rows", extensions, services, table.lookup());
}

TEST(ModuleOpcodeRowTest, ACoreRowNeedsNothingListed) {
  const SyntheticRows table;
  EXPECT_FALSE(check(table, {0, 0}, {}, {}));
}

TEST(ModuleOpcodeRowTest,
     ARowWithAnUnlistedExtensionIsMalformedNamingOpRowAndExtension) {
  const SyntheticRows table;
  const auto refused = check(table, {0, 1}, {}, {});
  ASSERT_TRUE(refused);
  EXPECT_EQ(refused->kind, FaultKind::Malformed);
  const auto *detail = std::get_if<RefusalDetail>(&refused->detail);
  ASSERT_NE(detail, nullptr);
  EXPECT_EQ(detail->reason, RefusalReason::MalformedDescriptor);
  EXPECT_THAT(refused->message, testing::HasSubstr("op 41"));
  EXPECT_THAT(refused->message, testing::HasSubstr("lib:rows"));
  EXPECT_THAT(refused->message, testing::HasSubstr("NeedsExtension"));
  EXPECT_THAT(refused->message, testing::HasSubstr("ext.row"));
}

TEST(ModuleOpcodeRowTest, AnOptionalOrOtherExtensionDoesNotCoverTheRow) {
  const SyntheticRows table;
  EXPECT_TRUE(check(table, {1}, {{"ext.row", false}}, {}))
      << "optional is not required";
  EXPECT_TRUE(check(table, {1}, {{"ext.other", true}}, {}));
  EXPECT_FALSE(check(table, {1}, {{"ext.row", true}}, {}));
}

TEST(ModuleOpcodeRowTest,
     ARowWithAnUnlistedServiceIsMalformedNamingTheService) {
  const SyntheticRows table;
  const auto refused = check(table, {2}, {}, {});
  ASSERT_TRUE(refused);
  EXPECT_EQ(refused->kind, FaultKind::Malformed);
  EXPECT_THAT(refused->message, testing::HasSubstr("NeedsService"));
  EXPECT_THAT(refused->message, testing::HasSubstr("svc.row"));
  EXPECT_TRUE(
      check(table, {2}, {},
            {{.service = "svc.row", .minVersion = 1, .required = false}}))
      << "an optional service does not cover it";
  EXPECT_FALSE(
      check(table, {2}, {},
            {{.service = "svc.row", .minVersion = 1, .required = true}}));
}

TEST(ModuleOpcodeRowTest, ARowThatNeedsBothNeedsBothListed) {
  const SyntheticRows table;
  EXPECT_TRUE(check(table, {3}, {{"ext.row", true}}, {}));
  EXPECT_TRUE(
      check(table, {3}, {},
            {{.service = "svc.row", .minVersion = 1, .required = true}}));
  EXPECT_FALSE(
      check(table, {3}, {{"ext.row", true}},
            {{.service = "svc.row", .minVersion = 1, .required = true}}));
}

TEST(ModuleOpcodeRowTest, AModuleMayListWhatItHoldsNoRowOf) {
  const SyntheticRows table;
  EXPECT_FALSE(
      check(table, {0}, {{"ext.row", true}},
            {{.service = "svc.row", .minVersion = 1, .required = true}}));
}

TEST(ModuleOpcodeRowTest, AnOrdinalTheTableLacksOrACellWithNoIntIsMalformed) {
  const SyntheticRows table;
  const auto beyond = check(table, {0, 4}, {}, {});
  ASSERT_TRUE(beyond);
  EXPECT_EQ(beyond->kind, FaultKind::Malformed);
  EXPECT_THAT(beyond->message, testing::HasSubstr("holds no opcode ordinal"));
  const std::vector<OpRow> none{{.op = 7, .ordinal = std::nullopt}};
  const auto absent = checkOpcodeRows(none, "lib:rows", {}, {}, table.lookup());
  ASSERT_TRUE(absent);
  EXPECT_THAT(absent->message, testing::HasSubstr("op 7"));
  EXPECT_TRUE(check(table, {-1}, {}, {}));
}

TEST(ModuleOpcodeRowTest, TheRealTableAcceptsEveryCoreRowWithNothingListed) {
  std::vector<OpRow> ops;
  for (std::size_t ordinal = 0; ordinal < opcodeCount; ++ordinal)
    if (opcodeTable[ordinal].extension.empty() &&
        opcodeTable[ordinal].requiresService.empty())
      ops.push_back({.op      = static_cast<CellRef>(ordinal),
                     .ordinal = static_cast<std::int64_t>(ordinal)});
  EXPECT_FALSE(checkOpcodeRows(ops, "lib:core", {}, {}));
  const std::vector<OpRow> past{
      {.op = 1, .ordinal = static_cast<std::int64_t>(opcodeCount)}};
  EXPECT_TRUE(checkOpcodeRows(past, "lib:core", {}, {}));
}

TEST(ModuleOpcodeRowTest, ExtensionRowsCanOnlyBeAppendedPastTheCoreTable) {
  EXPECT_GE(opcodeCount, kFirstExtensionOrdinal);
  EXPECT_TRUE(extensionRowsAreAppended(opcodeTable, kFirstExtensionOrdinal));
  const SyntheticRows table;
  // Row 1 names an extension: legal only where the core ends at or before it.
  EXPECT_TRUE(extensionRowsAreAppended(table.rows, 1));
  EXPECT_FALSE(extensionRowsAreAppended(table.rows, 2));
  EXPECT_FALSE(extensionRowsAreAppended(table.rows, 4));
  EXPECT_TRUE(extensionRowsAreAppended(std::span<const OpcodeInfo>{}, 0));
  EXPECT_EQ(opcodeInfo(OpcodeKind::Add).extension, "");
  EXPECT_EQ(opcodeInfo(OpcodeKind::Add).requiresService, "");
}

// -- the module-level payload block ------------------------------------------

/// A routine module with one block of @p ns, rooted at a text cell.
template <class E>
ModuleBuilder withPayload(E &engine, const std::string &ns,
                          const bool required = false) {
  auto builder = oneRoutine(engine, "lib:pay");
  EXPECT_TRUE(builder.addPayload({.namespaceId = ns,
                                  .version     = 3,
                                  .required    = required,
                                  .root        = engine.arena.makeCell("root"),
                                  .opaque      = std::int64_t{12}}));
  return builder;
}

TEST(ModuleModulePayloadTest, ABlockRoundTripsThroughBuildInspectAndTheDigest) {
  Engine plain;
  const auto without = oneRoutine(plain, "lib:pay").build();
  ASSERT_TRUE(without) << without.error().message;

  Engine engine;
  auto builder     = withPayload(engine, "ext.test");
  const auto built = builder.build();
  ASSERT_TRUE(built) << built.error().message;
  EXPECT_NE(built->id, without->id) << "the block is inside the ModuleId";

  const auto dims = findModuleDimensions(engine.core);
  ASSERT_TRUE(dims);
  const auto info = readModuleInfo(engine.vm, *dims, built->module);
  ASSERT_TRUE(info) << info.error().message;
  ASSERT_EQ(info->payloads.size(), 1U);
  EXPECT_EQ(info->payloads[0],
            (PayloadInfo{
                .namespaceId = "ext.test", .version = 3, .required = false}));
  EXPECT_TRUE(info->exports[0].payloads.empty())
      << "a module block is not an export's";
  const auto closure = walk(engine, built->module);
  ASSERT_TRUE(closure);
  EXPECT_EQ(closure->id, built->id);
}

TEST(ModuleModulePayloadTest, AModuleWithoutABlockKeepsTheIdItAlwaysHad) {
  Engine a;
  Engine b;
  const auto first  = oneRoutine(a, "lib:pay").build();
  const auto second = oneRoutine(b, "lib:pay").build();
  ASSERT_TRUE(first && second);
  EXPECT_EQ(first->id, second->id);
  const auto dims = findModuleDimensions(a.core);
  ASSERT_TRUE(dims);
  const auto info = readModuleInfo(a.vm, *dims, first->module);
  ASSERT_TRUE(info);
  EXPECT_TRUE(info->payloads.empty());
}

TEST(ModuleModulePayloadTest, TheOrderBlocksAreAddedInDoesNotChangeTheId) {
  const auto idWith = [](const std::vector<std::string> &order) {
    Engine engine;
    auto builder = oneRoutine(engine, "lib:pay");
    for (const auto &ns : order)
      EXPECT_TRUE(builder.addPayload({.namespaceId = ns,
                                      .version     = 1,
                                      .root = engine.arena.makeCell("root")}));
    const auto built = builder.build();
    EXPECT_TRUE(built);
    return built->id;
  };
  EXPECT_EQ(idWith({"ext.a", "ext.b"}), idWith({"ext.b", "ext.a"}));
}

TEST(ModuleModulePayloadTest, TheBuilderRefusesABadBlock) {
  Engine engine;
  auto builder           = oneRoutine(engine, "lib:pay");
  const auto malformedAs = [](const Result<void> &result) {
    if (result) return false;
    const auto *detail = std::get_if<RefusalDetail>(&result.error().detail);
    return result.error().kind == FaultKind::Malformed && detail != nullptr &&
           detail->reason == RefusalReason::MalformedDescriptor;
  };
  const CellRef root = engine.arena.makeCell("root");
  EXPECT_TRUE(
      malformedAs(builder.addPayload({.namespaceId = "", .root = root})));
  EXPECT_TRUE(malformedAs(builder.addPayload(
      {.namespaceId = "ext.a",
       .root        = static_cast<CellRef>(engine.arena.cellCount() + 100)})));
  ASSERT_TRUE(builder.addPayload({.namespaceId = "ext.a", .root = root}));
  EXPECT_TRUE(
      malformedAs(builder.addPayload({.namespaceId = "ext.a", .root = root})))
      << "one block per namespace";
}

TEST(ModuleModulePayloadTest, FinishCarriesTheBlockToTheContext) {
  AbiFixture f;
  auto builder    = withPayload(f, "ext.test");
  const auto made = builder.finish(*f.context, {});
  ASSERT_TRUE(made) << made.error().message;
  const auto info = f.context->inspect(*made);
  ASSERT_TRUE(info) << info.error().message;
  ASSERT_EQ(info->payloads.size(), 1U);
  EXPECT_EQ(info->payloads[0].namespaceId, "ext.test");
  EXPECT_EQ(info->payloads[0].version, 3U);
}

TEST(ModuleModulePayloadTest,
     ARequiredBlockWithNoSchemaIsRefusedByNameAtFinish) {
  AbiFixture f;
  auto builder       = withPayload(f, "ext.test", true);
  const auto refused = builder.finish(*f.context, {});
  ASSERT_FALSE(refused);
  EXPECT_EQ(refused.error().kind, FaultKind::Unsupported);
  ASSERT_NE(extensionOf(refused.error()), nullptr);
  EXPECT_EQ(extensionOf(refused.error())->id, "ext.test");

  f.runtime->registerPayloadSchema("ext.test", 2);
  auto older = withPayload(f, "ext.test", true);
  EXPECT_FALSE(older.finish(*f.context, {}))
      << "a schema of version 2 is below 3";
  f.runtime->registerPayloadSchema("ext.test", 3);
  auto current        = withPayload(f, "ext.test", true);
  const auto accepted = current.finish(*f.context, {});
  EXPECT_TRUE(accepted) << accepted.error().message;
}

TEST(ModuleModulePayloadTest, AnOptionalBlockWithNoSchemaIsIgnored) {
  AbiFixture f;
  auto builder        = withPayload(f, "ext.test", false);
  const auto accepted = builder.finish(*f.context, {});
  EXPECT_TRUE(accepted) << accepted.error().message;
}

TEST(ModuleModulePayloadTest,
     ABlockSurvivesAPackageAndAnUnknownRequiredOneIsRefused) {
  const auto prepare = [](Engine &engine, const bool required) {
    return [&engine, required](ModuleBuilder &b) {
      ASSERT_TRUE(b.addPayload({.namespaceId = "ext.test",
                                .version     = 3,
                                .required    = required,
                                .root        = engine.arena.makeCell("root")}));
    };
  };
  // A package whose module carries an optional block: same id, block kept.
  {
    Engine engine;
    Author author;
    xanadu::Store store;
    auto builder = oneRoutine(engine, "lib:pay");
    prepare(engine, false)(builder);
    const auto built = builder.build();
    ASSERT_TRUE(built) << built.error().message;
    authorStore(engine, built->module, store);
    const auto package = buildModulePackage(store, author.signer);
    ASSERT_TRUE(package) << package.error().message;
    const auto bytes = bytesOf(*package);
    AbiFixture f;
    test_support::ScopedTempDir directory("module_extension");
    const auto linked = f.context->verifyAndLink(
        {.bytes = bytes, .directory = directory.path() / "store"}, {});
    ASSERT_TRUE(linked) << linked.error().message;
    const auto info = f.context->inspect(*linked);
    ASSERT_TRUE(info);
    EXPECT_EQ(info->id, built->id);
    ASSERT_EQ(info->payloads.size(), 1U);
    EXPECT_EQ(info->payloads[0].namespaceId, "ext.test");
  }
  // The same with a required block, on a runtime that has no schema for it.
  {
    Engine engine;
    Author author;
    xanadu::Store store;
    auto builder = oneRoutine(engine, "lib:pay");
    prepare(engine, true)(builder);
    const auto built = builder.build();
    ASSERT_TRUE(built) << built.error().message;
    authorStore(engine, built->module, store);
    const auto package = buildModulePackage(store, author.signer);
    ASSERT_TRUE(package) << package.error().message;
    const auto bytes = bytesOf(*package);
    AbiFixture f;
    test_support::ScopedTempDir directory("module_extension");
    const PackageView view{.bytes     = bytes,
                           .directory = directory.path() / "store"};
    const auto refused = f.context->verifyAndLink(view, {});
    ASSERT_FALSE(refused);
    EXPECT_EQ(refused.error().kind, FaultKind::Unsupported);
    ASSERT_NE(extensionOf(refused.error()), nullptr);
    EXPECT_EQ(extensionOf(refused.error())->id, "ext.test");
    f.runtime->registerPayloadSchema("ext.test", 3);
    EXPECT_TRUE(f.context->verifyAndLink(view, {}));
  }
}

} // namespace
} // namespace module_test
