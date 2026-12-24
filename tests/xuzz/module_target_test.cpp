// ext.targets (vortex-module-abi-extensions.md §6, OAF-37): a module declares
// the execution targets it is written for, and a runtime verifies the claim
// with the sandbox's opcode predicate. The suites cover the declaration and its
// refusals, each check by name at finish and at verifyAndLink, the sealed mesh
// target against the mesh allowlist, a runtime without the extension, and the
// round trip through a package and inspect.
#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <variant>
#include <vector>

#include "../support/vortex_abi_fixture.hpp"
#include "common/xanadu/vortex/mesh_evaluator.hpp"
#include "common/xanadu/vortex/module_sandbox.hpp"
#include "common/xanadu/vortex/module_target.hpp"
#include "common/xanadu/vql/compiler.hpp"
#include "common/xanadu/vql/contract_executor.hpp"
#include "module_package_support.hpp"

namespace module_test {
namespace {

using test_support::AbiFixture;
using ::testing::HasSubstr;
namespace mesh = zigzag::vortex::mesh;

constexpr std::string_view kContract = "vql.contract-executor";

std::optional<RefusalReason> reasonOf(const Fault &fault) {
  if (const auto *detail = std::get_if<RefusalDetail>(&fault.detail))
    return detail->reason;
  return std::nullopt;
}
const ExtensionDetail *extensionOf(const Fault &fault) {
  return std::get_if<ExtensionDetail>(&fault.detail);
}
const TargetDetail *targetsOf(const Fault &fault) {
  return std::get_if<TargetDetail>(&fault.detail);
}

/// Malformed{MalformedDescriptor}, the refusal of a claim a module makes that
/// does not hold.
void expectMalformed(const Fault &fault) {
  EXPECT_EQ(fault.kind, FaultKind::Malformed) << fault.message;
  EXPECT_EQ(reasonOf(fault), RefusalReason::MalformedDescriptor)
      << fault.message;
}

const std::vector<std::string> kMesh{std::string{kMeshSealedTarget}};
const std::vector<std::string> kVm{std::string{kVmTarget}};
const std::vector<std::string> kBoth{std::string{kVmTarget},
                                     std::string{kMeshSealedTarget}};

// -- the pieces that build modules -------------------------------------------

/// A module whose GraphEntry `main` is `Add c c -> out; Halt`, the adder the
/// mesh admission suite publishes, with @p unreached opcode rows enumerated
/// but not on its path (a refusal reads the enumeration, so a row that is only
/// listed is enough) and @p reached rows on the path, each writing a cell of
/// its own. @p kind makes the export of another kind.
template <class E>
ModuleBuilder graphModule(E &e, const std::string &path,
                          const std::vector<OpcodeKind> &unreached = {},
                          const std::vector<OpcodeKind> &reached   = {},
                          const SymbolKind kind = SymbolKind::GraphEntry) {
  const CellRef value = e.arena.makeScalarCell(std::int64_t{7});
  const CellRef out   = e.arena.makeCell();
  const CellRef add   = e.vm.mintOpcode(OpcodeKind::Add, "#ADD");
  e.core.bindInput(add, value);
  e.core.bindInput(add, value);
  e.core.bindOutput(add, out);
  std::vector<CellRef> ops{add};
  CellRef tail = add;
  for (const OpcodeKind row : reached) {
    const CellRef made = e.vm.mintOpcode(row, "#REACHED");
    e.core.bindOutput(made, e.arena.makeCell());
    EXPECT_TRUE(e.arena.link(tail, e.core.dims().spin, DimVector::POS, made));
    ops.push_back(made);
    tail = made;
  }
  const CellRef halt = e.vm.mintOpcode(OpcodeKind::Halt, "#HALT");
  EXPECT_TRUE(e.arena.link(tail, e.core.dims().spin, DimVector::POS, halt));
  ops.push_back(halt);
  for (const OpcodeKind row : unreached)
    ops.push_back(e.vm.mintOpcode(row, "#UNREACHED"));

  auto builder = ModuleBuilder::create(e.core, path, "1");
  EXPECT_TRUE(builder) << builder.error().message;
  const auto entry  = builder->addDefinition(add);
  const auto output = builder->addDefinition(out);
  EXPECT_TRUE(entry && output);
  for (const CellRef op : ops) EXPECT_TRUE(builder->addOp(op));
  if (kind == SymbolKind::GraphEntry)
    EXPECT_TRUE(builder->addExport({.key        = std::string{"main"},
                                    .kind       = kind,
                                    .definition = *entry,
                                    .outputs    = {*output}}));
  else
    EXPECT_TRUE(builder->addExport({.key        = std::string{"main"},
                                    .kind       = kind,
                                    .definition = *entry,
                                    .routine    = wingRoutine()}));
  return std::move(*builder);
}

template <class E>
void declare(ModuleBuilder &builder, E &e,
             const std::vector<std::string> &targets) {
  const auto done = declareTargets(builder, e.core, targets);
  ASSERT_TRUE(done) << done.error().message;
}

/// The declaration's cells by hand, for the shapes declareTargets refuses.
template <class E> CellRef chainOf(E &e, const std::vector<std::string> &ids) {
  CellRef first{noCell};
  CellRef previous{noCell};
  for (const auto &id : ids) {
    const CellRef record = e.arena.makeCell(std::string_view{id});
    if (previous == noCell)
      first = record;
    else
      EXPECT_TRUE(
          e.arena.link(previous, e.core.dims().step, DimVector::POS, record));
    previous = record;
  }
  return first;
}

template <class E>
void addBlock(ModuleBuilder &builder, E &e, const std::uint32_t version,
              const bool required, const std::vector<std::string> &ids) {
  ASSERT_TRUE(builder.addPayload({.namespaceId = std::string{kTargetsExtension},
                                  .version     = version,
                                  .required    = required,
                                  .root        = chainOf(e, ids),
                                  .opaque      = std::nullopt}));
}

/// An AbiFixture on a runtime that has enabled ext.targets (both built-ins).
struct Targeted : AbiFixture {
  explicit Targeted(const bool enable = true) {
    if (enable) runtime->enableExtension(std::string{kTargetsExtension});
  }
};

// -- the registry
// --------------------------------------------------------------

TEST(ModuleTargetRegistryTest, NothingIsImplementedUntilAHostEnablesIt) {
  AbiFixture f;
  EXPECT_FALSE(f.runtime->hasTarget(kVmTarget));
  EXPECT_FALSE(f.runtime->hasTarget(kMeshSealedTarget));
  EXPECT_FALSE(f.runtime->hasExtension(kTargetsExtension));
}

TEST(ModuleTargetRegistryTest, EnablingTheExtensionAddsTheTwoBuiltInTargets) {
  AbiFixture f;
  EXPECT_EQ(f.runtime->enableExtension(std::string{kTargetsExtension}),
            f.runtime.get())
      << "setters chain";
  EXPECT_TRUE(f.runtime->hasTarget(kVmTarget));
  EXPECT_TRUE(f.runtime->hasTarget(kMeshSealedTarget));
  EXPECT_FALSE(f.runtime->hasTarget("vortex.gpu"));
  EXPECT_EQ(vmTarget().opcodes, OpcodeProfile::Full);
  EXPECT_TRUE(vmTarget().kinds.empty()) << "any kind";
  EXPECT_EQ(meshSealedTarget().opcodes, OpcodeProfile::Sealed);
  EXPECT_EQ(meshSealedTarget().kinds,
            std::vector<SymbolKind>{SymbolKind::GraphEntry});
}

TEST(ModuleTargetRegistryTest,
     OneTargetTurnsTheExtensionOnAndAddsNoBuiltInBeside) {
  AbiFixture f;
  EXPECT_EQ(f.runtime->enableTarget(vmTarget()), f.runtime.get());
  EXPECT_TRUE(f.runtime->hasExtension(kTargetsExtension));
  EXPECT_TRUE(f.runtime->hasTarget(kVmTarget));
  EXPECT_FALSE(f.runtime->hasTarget(kMeshSealedTarget));
}

TEST(ModuleTargetRegistryTest, AnEmptyIdIsAProgrammingErrorAndAddsNothing) {
  AbiFixture f;
  EXPECT_THROW(f.runtime->enableTarget({.id = ""}), std::invalid_argument);
  EXPECT_FALSE(f.runtime->hasExtension(kTargetsExtension));
  EXPECT_FALSE(f.runtime->hasTarget(""));
}

TEST(ModuleTargetRegistryTest, ASecondTargetOfOneIdReplacesTheFirst) {
  TargetRegistry registry;
  registry.enable(vmTarget());
  registry.enable({.id      = std::string{kVmTarget},
                   .opcodes = OpcodeProfile::Isolated,
                   .kinds   = {SymbolKind::Routine}});
  const auto found = registry.find(kVmTarget);
  ASSERT_TRUE(found);
  EXPECT_EQ(found->opcodes, OpcodeProfile::Isolated);
  EXPECT_EQ(registry.ids(), std::vector<std::string>{std::string{kVmTarget}});
  // A host's own definition of a built-in survives the extension's install.
  installBuiltInTargets(registry);
  EXPECT_EQ(registry.find(kVmTarget)->opcodes, OpcodeProfile::Isolated);
  EXPECT_TRUE(registry.has(kMeshSealedTarget));
  EXPECT_EQ(registry.ids(),
            (std::vector<std::string>{std::string{kMeshSealedTarget},
                                      std::string{kVmTarget}}))
      << "sorted";
}

// -- the declaration
// -----------------------------------------------------------

TEST(ModuleTargetDeclarationTest,
     TheBuilderRefusesAnEmptyListAnEmptyIdAndARepeatedId) {
  Engine e;
  auto builder = graphModule(e, "lib:graph");
  for (const auto &ids :
       {std::vector<std::string>{}, std::vector<std::string>{"vortex.vm", ""},
        std::vector<std::string>{"vortex.vm", "vortex.vm"}}) {
    const auto refused = declareTargets(builder, e.core, ids);
    ASSERT_FALSE(refused);
    expectMalformed(refused.error());
  }
  const auto built = builder.build();
  ASSERT_TRUE(built) << built.error().message;
  const auto dims = findModuleDimensions(e.core);
  ASSERT_TRUE(dims);
  const auto info = readModuleInfo(e.vm, *dims, built->module);
  ASSERT_TRUE(info);
  EXPECT_TRUE(info->payloads.empty())
      << "a refused declaration records nothing";
}

TEST(ModuleTargetDeclarationTest,
     ADeclarationRoundTripsThroughFinishAndInspect) {
  Targeted f;
  auto plain      = graphModule(f, "lib:graph");
  const auto bare = plain.finish(*f.context, {});
  ASSERT_TRUE(bare) << bare.error().message;
  const auto bareInfo = f.context->inspect(*bare);
  ASSERT_TRUE(bareInfo);
  EXPECT_TRUE(bareInfo->targets.empty());

  auto builder = graphModule(f, "lib:graph");
  declare(builder, f, kBoth);
  const auto made = builder.finish(*f.context, {});
  ASSERT_TRUE(made) << made.error().message;
  const auto info = f.context->inspect(*made);
  ASSERT_TRUE(info) << info.error().message;
  EXPECT_EQ(info->targets, kBoth) << "in the order declared";
  ASSERT_EQ(info->payloads.size(), 1U);
  EXPECT_EQ(info->payloads[0],
            (PayloadInfo{.namespaceId = std::string{kTargetsExtension},
                         .version     = 1,
                         .required    = true}));
  EXPECT_NE(info->id, bareInfo->id) << "the declaration is inside the ModuleId";
}

TEST(ModuleTargetDeclarationTest, TheTargetListIsInsideTheModuleId) {
  Engine a;
  Engine b;
  Engine c;
  auto first  = graphModule(a, "lib:graph");
  auto second = graphModule(b, "lib:graph");
  auto third  = graphModule(c, "lib:graph");
  declare(first, a, kMesh);
  declare(second, b, kVm);
  declare(third, c, kMesh);
  const auto x = first.build();
  const auto y = second.build();
  const auto z = third.build();
  ASSERT_TRUE(x && y && z);
  EXPECT_NE(x->id, y->id);
  EXPECT_EQ(x->id, z->id) << "the same declaration is the same id";
}

TEST(ModuleTargetDeclarationTest,
     ABlockThatIsNotRequiredOfVersionZeroOrWithABadIdIsMalformed) {
  struct Shape {
    std::uint32_t version;
    bool required;
    std::vector<std::string> ids;
    const char *named;
  };
  const std::vector<Shape> shapes{
      {1, false, kMesh, "is not marked required"},
      {0, true, kMesh, "is version 0"},
      {1, true, {"vortex.vm", ""}, "an empty target id"},
      {1, true, {"vortex.vm", "vortex.vm"}, "twice"},
      {1, true, {""}, "an empty target id"},
  };
  for (const auto &shape : shapes) {
    Targeted f;
    auto builder = graphModule(f, "lib:graph");
    addBlock(builder, f, shape.version, shape.required, shape.ids);
    const auto refused = builder.finish(*f.context, {});
    ASSERT_FALSE(refused) << shape.named;
    expectMalformed(refused.error());
    EXPECT_THAT(refused.error().message, HasSubstr(shape.named));
    EXPECT_THAT(refused.error().message, HasSubstr("lib:graph"));
  }
}

TEST(ModuleTargetDeclarationTest,
     AVersionThisRuntimeDoesNotReadIsRefusedByTheExtensionsName) {
  Targeted f;
  auto builder = graphModule(f, "lib:graph");
  addBlock(builder, f, 2, true, kMesh);
  const auto refused = builder.finish(*f.context, {});
  ASSERT_FALSE(refused);
  EXPECT_EQ(refused.error().kind, FaultKind::Unsupported);
  ASSERT_NE(extensionOf(refused.error()), nullptr);
  EXPECT_EQ(extensionOf(refused.error())->id, kTargetsExtension);
}

// -- finish
// --------------------------------------------------------------------

TEST(ModuleTargetCheckTest,
     AGraphEntryOverTheSealedAllowlistVerifiesOnMeshSealed) {
  Targeted f;
  auto builder = graphModule(f, "lib:graph");
  declare(builder, f, kMesh);
  const auto made = builder.finish(*f.context, {});
  ASSERT_TRUE(made) << made.error().message;

  // The same graph as a sealed artifact raises no opcode refusal either.
  const mesh::VortexProgram program{
      .cells = {{}, {}, {zigzag::vortex::CellValue{std::int64_t{7}}, {}}, {}},
      .instructions = {{0, OpcodeKind::Add, {2, 2}, {3}, 1},
                       {1, OpcodeKind::Halt, {}, {}, {}}},
      .entry        = 0,
      .outputs      = {{3, false}}};
  const auto sealed = mesh::sealVortexProgram(program);
  EXPECT_TRUE(sealed) << (sealed ? "" : sealed.error());
}

TEST(ModuleTargetCheckTest,
     AFrameRowIsRefusedNamingTheTargetAndTheRowBeforeAnythingIsImported) {
  Targeted f;
  auto builder = graphModule(f, "lib:graph", {OpcodeKind::InvokeFrame});
  declare(builder, f, kMesh);
  const auto cells   = f.arena.cellCount();
  const auto refused = builder.finish(*f.context, {});
  ASSERT_FALSE(refused);
  expectMalformed(refused.error());
  EXPECT_THAT(refused.error().message,
              testing::AllOf(HasSubstr("target vortex.mesh-sealed"),
                             HasSubstr("lib:graph"), HasSubstr("InvokeFrame"),
                             HasSubstr("Sealed")));
  EXPECT_EQ(f.arena.cellCount(), cells) << "no cell was written or imported";
}

TEST(ModuleTargetCheckTest, ARowOffTheAllowlistThatIsNotAFrameIsRefusedToo) {
  Targeted f;
  auto sealed = graphModule(f, "lib:graph", {}, {OpcodeKind::CurrentTimestamp});
  declare(sealed, f, kMesh);
  const auto refused = sealed.finish(*f.context, {});
  ASSERT_FALSE(refused);
  expectMalformed(refused.error());
  EXPECT_THAT(refused.error().message, HasSubstr("CurrentTimestamp"));

  auto full = graphModule(f, "lib:graph", {}, {OpcodeKind::CurrentTimestamp});
  declare(full, f, kVm);
  const auto accepted = full.finish(*f.context, {});
  EXPECT_TRUE(accepted) << accepted.error().message;
}

TEST(ModuleTargetCheckTest, AnExportOfAnotherKindIsRefusedNamingTheKind) {
  Targeted f;
  auto builder = graphModule(f, "lib:graph", {}, {}, SymbolKind::Routine);
  declare(builder, f, kMesh);
  const auto refused = builder.finish(*f.context, {});
  ASSERT_FALSE(refused);
  expectMalformed(refused.error());
  EXPECT_THAT(refused.error().message,
              testing::AllOf(HasSubstr("target vortex.mesh-sealed"),
                             HasSubstr("export main"), HasSubstr("Routine"),
                             HasSubstr("GraphEntry")));

  auto vm = graphModule(f, "lib:graph", {}, {}, SymbolKind::Routine);
  declare(vm, f, kVm);
  const auto accepted = vm.finish(*f.context, {});
  EXPECT_TRUE(accepted) << accepted.error().message
                        << " (vortex.vm holds any kind)";
}

TEST(ModuleTargetCheckTest, EveryDeclaredTargetTheRuntimeHasMustHold) {
  Targeted f;
  auto both = graphModule(f, "lib:graph", {}, {OpcodeKind::CurrentTimestamp});
  declare(both, f, kBoth);
  const auto refused = both.finish(*f.context, {});
  ASSERT_FALSE(refused) << "it holds on vortex.vm and not on the sealed target";
  EXPECT_THAT(refused.error().message, HasSubstr("vortex.mesh-sealed"));
  EXPECT_THAT(refused.error().message, testing::Not(HasSubstr("vortex.vm:")));

  auto vmOnly = graphModule(f, "lib:graph", {}, {OpcodeKind::CurrentTimestamp});
  declare(vmOnly, f, kVm);
  EXPECT_TRUE(vmOnly.finish(*f.context, {}));
}

TEST(ModuleTargetCheckTest, ATargetTheRuntimeLacksBesideOneItHasIsNotChecked) {
  Targeted f;
  auto builder =
      graphModule(f, "lib:graph", {}, {OpcodeKind::CurrentTimestamp});
  declare(builder, f, {"vortex.gpu", std::string{kVmTarget}});
  const auto accepted = builder.finish(*f.context, {});
  EXPECT_TRUE(accepted) << accepted.error().message;
}

TEST(ModuleTargetCheckTest,
     OnlyTargetsTheRuntimeLacksIsUnsupportedWithBothListsAtFinish) {
  AbiFixture f;
  f.runtime->enableTarget(vmTarget());
  auto builder = graphModule(f, "lib:graph");
  declare(builder, f, {std::string{kMeshSealedTarget}, "vortex.gpu"});
  const auto cells   = f.arena.cellCount();
  const auto refused = builder.finish(*f.context, {});
  ASSERT_FALSE(refused);
  EXPECT_EQ(refused.error().kind, FaultKind::Unsupported);
  const auto *detail = targetsOf(refused.error());
  ASSERT_NE(detail, nullptr);
  EXPECT_EQ(
      detail->declared,
      (std::vector<std::string>{"vortex.gpu", std::string{kMeshSealedTarget}}))
      << "sorted";
  EXPECT_EQ(detail->available,
            std::vector<std::string>{std::string{kVmTarget}});
  EXPECT_THAT(refused.error().message, HasSubstr("lib:graph"));
  EXPECT_EQ(f.arena.cellCount(), cells);
}

TEST(ModuleTargetCheckTest, ARuntimeWithoutTheExtensionRefusesByNameAtFinish) {
  Targeted f(false);
  auto builder = graphModule(f, "lib:graph");
  declare(builder, f, kMesh);
  const auto refused = builder.finish(*f.context, {});
  ASSERT_FALSE(refused);
  EXPECT_EQ(refused.error().kind, FaultKind::Unsupported);
  ASSERT_NE(extensionOf(refused.error()), nullptr);
  EXPECT_EQ(extensionOf(refused.error())->id, kTargetsExtension);

  // One call enables it, and the same builder shape then loads.
  f.runtime->enableExtension(std::string{kTargetsExtension});
  auto again = graphModule(f, "lib:graph");
  declare(again, f, kMesh);
  EXPECT_TRUE(again.finish(*f.context, {}));
}

TEST(ModuleTargetCheckTest, AModuleWithNoDeclarationLoadsAsItAlwaysDid) {
  AbiFixture none; // a runtime that registered nothing
  auto plain =
      graphModule(none, "lib:graph", {}, {OpcodeKind::CurrentTimestamp});
  const auto accepted = plain.finish(*none.context, {});
  EXPECT_TRUE(accepted) << accepted.error().message;

  Targeted f;
  auto with = graphModule(f, "lib:graph", {}, {OpcodeKind::CurrentTimestamp});
  EXPECT_TRUE(with.finish(*f.context, {}))
      << "no declaration is not checked against any target";
}

// -- the predicate, over rows no fixture reaches
// --------------------------------

std::vector<OpRow> rowsOf(const std::vector<OpcodeKind> &kinds) {
  std::vector<OpRow> rows;
  CellRef cell = 100;
  for (const auto kind : kinds)
    rows.push_back({.op = cell++, .ordinal = static_cast<std::int64_t>(kind)});
  return rows;
}

std::optional<Fault> check(const TargetRegistry &targets,
                           const ExtensionRegistry &extensions,
                           const std::vector<std::string> &declared,
                           const std::vector<OpRow> &rows,
                           const std::vector<ServiceRequirement> &services = {},
                           const std::vector<TargetExport> &exports        = {},
                           const RowLookup &lookup = tableRow) {
  const std::string path = "lib:probe";
  return checkTargets(targets, extensions,
                      {.path     = path,
                       .declared = declared,
                       .ops      = rows,
                       .exports  = exports,
                       .services = services},
                      lookup);
}

TEST(ModuleTargetPredicateTest,
     TheContractRowsNeedTheServiceAndAreNeverSealable) {
  TargetRegistry targets;
  installBuiltInTargets(targets);
  const ExtensionRegistry extensions;
  const auto rows = rowsOf({OpcodeKind::Add, OpcodeKind::MatchContract,
                            OpcodeKind::RequireContract, OpcodeKind::Halt});
  const std::vector<ServiceRequirement> listed{
      {.service = std::string{kContract}, .minVersion = 1, .required = true}};

  // Sealed: both rows refused, with the service listed or not.
  for (const auto &services : {std::vector<ServiceRequirement>{}, listed}) {
    const auto refused = check(targets, extensions, kMesh, rows, services);
    ASSERT_TRUE(refused);
    expectMalformed(*refused);
    EXPECT_THAT(refused->message,
                testing::AllOf(HasSubstr("vortex.mesh-sealed"),
                               HasSubstr("MatchContract"),
                               HasSubstr("vql.contract-executor")));
  }
  // The full VM admits them when the module requires the service.
  EXPECT_FALSE(check(targets, extensions, kVm, rows, listed));
  const auto unlisted = check(targets, extensions, kVm, rows);
  ASSERT_TRUE(unlisted);
  expectMalformed(*unlisted);
  EXPECT_THAT(unlisted->message, HasSubstr("MatchContract"));
}

TEST(ModuleTargetPredicateTest, AnExtensionRowNeedsTheExtensionOnTheFullVm) {
  OpcodeInfo future{.kind         = OpcodeKind::Add,
                    .identifier   = "FutureRow",
                    .meshRunnable = true,
                    .extension    = "ext.future"};
  const RowLookup lookup =
      [&](const std::int64_t ordinal) -> const OpcodeInfo * {
    return ordinal == 500 ? &future : nullptr;
  };
  TargetRegistry targets;
  installBuiltInTargets(targets);
  const std::vector<OpRow> rows{{.op = 100, .ordinal = 500}};

  ExtensionRegistry off;
  const auto refusedOff = check(targets, off, kVm, rows, {}, {}, lookup);
  ASSERT_TRUE(refusedOff);
  expectMalformed(*refusedOff);
  EXPECT_THAT(refusedOff->message, HasSubstr("ext.future"));
  ExtensionRegistry on;
  on.enable("ext.future");
  EXPECT_FALSE(check(targets, on, kVm, rows, {}, {}, lookup));
  // A sealed artifact cannot name an extension, enabled or not.
  const auto sealed = check(targets, on, kMesh, rows, {}, {}, lookup);
  ASSERT_TRUE(sealed);
  EXPECT_THAT(sealed->message, HasSubstr("ext.future"));
}

TEST(ModuleTargetPredicateTest, AnOpWithNoOrdinalOfTheTableIsRefused) {
  TargetRegistry targets;
  installBuiltInTargets(targets);
  const ExtensionRegistry extensions;
  for (const auto &ids : {kVm, kMesh}) {
    const std::vector<OpRow> rows{{.op = 100, .ordinal = std::nullopt},
                                  {.op = 101, .ordinal = 99999}};
    const auto refused = check(targets, extensions, ids, rows);
    ASSERT_TRUE(refused);
    expectMalformed(*refused);
    EXPECT_THAT(refused->message, HasSubstr("op 0 (cell 100)"));
    ASSERT_NE(refused->cause, nullptr) << "the sandbox's refusal is kept";
    EXPECT_EQ(reasonOf(*refused->cause), RefusalReason::OpcodeForbidden);
  }
}

TEST(ModuleTargetPredicateTest, NothingDeclaredChecksNothing) {
  TargetRegistry targets;
  const ExtensionRegistry extensions;
  EXPECT_FALSE(
      check(targets, extensions, {}, rowsOf({OpcodeKind::InvokeFrame})));
}

// -- verifyAndLink and the package
// ---------------------------------------------

/// One author's module, packaged. @p prepare edits the builder before it is
/// built; build() runs none of finish's checks, so a package can carry what
/// finish would have refused.
struct Authored {
  Engine engine;
  Author author;
  xanadu::Store store;
  BuiltModule built;
  std::vector<std::uint8_t> bytes;

  explicit Authored(
      const std::function<void(Engine &, ModuleBuilder &)> &prepare,
      const std::vector<OpcodeKind> &unreached = {},
      const SymbolKind kind                    = SymbolKind::GraphEntry) {
    auto builder = graphModule(engine, "lib:graph", unreached, {}, kind);
    prepare(engine, builder);
    auto made = builder.build();
    EXPECT_TRUE(made) << made.error().message;
    built = *made;
    authorStore(engine, built.module, store);
    auto package = buildModulePackage(store, author.signer);
    EXPECT_TRUE(package) << package.error().message;
    bytes = bytesOf(*package);
  }

  Result<ModuleHandle> link(AbiFixture &f) const {
    test_support::ScopedTempDir directory("module_target");
    return f.context->verifyAndLink(
        {.bytes = bytes, .directory = directory.path() / "store"}, {});
  }
};

TEST(ModuleTargetPackageTest, ADeclarationRoundTripsThroughAPackageAndInspect) {
  const Authored authored([](Engine &e, ModuleBuilder &b) {
    declare(b, e, {std::string{kMeshSealedTarget}, std::string{kVmTarget}});
  });
  Targeted f;
  const auto linked = authored.link(f);
  ASSERT_TRUE(linked) << linked.error().message;
  const auto info = f.context->inspect(*linked);
  ASSERT_TRUE(info) << info.error().message;
  EXPECT_EQ(info->id, authored.built.id);
  EXPECT_EQ(info->targets,
            (std::vector<std::string>{std::string{kMeshSealedTarget},
                                      std::string{kVmTarget}}));
  ASSERT_EQ(info->payloads.size(), 1U);
  EXPECT_TRUE(info->payloads[0].required);

  // A runtime that implements only the full VM checks the declared target it
  // has and loads the module: the sealed target is not its business.
  AbiFixture vmOnly;
  vmOnly.runtime->enableTarget(vmTarget());
  EXPECT_TRUE(authored.link(vmOnly));
}

TEST(ModuleTargetPackageTest, VerifyAndLinkRefusesARowAKindAndAMissingTarget) {
  Targeted f;
  {
    const Authored frame(
        [](Engine &e, ModuleBuilder &b) { declare(b, e, kMesh); },
        {OpcodeKind::InvokeFrame});
    const auto refused = frame.link(f);
    ASSERT_FALSE(refused);
    expectMalformed(refused.error());
    EXPECT_THAT(refused.error().message,
                testing::AllOf(HasSubstr("target vortex.mesh-sealed"),
                               HasSubstr("InvokeFrame")));
  }
  {
    const Authored kind(
        [](Engine &e, ModuleBuilder &b) { declare(b, e, kMesh); }, {},
        SymbolKind::Routine);
    const auto refused = kind.link(f);
    ASSERT_FALSE(refused);
    expectMalformed(refused.error());
    EXPECT_THAT(refused.error().message,
                testing::AllOf(HasSubstr("export main"), HasSubstr("Routine")));
  }
  {
    const Authored missing([](Engine &e, ModuleBuilder &b) {
      declare(b, e, {std::string{kMeshSealedTarget}});
    });
    AbiFixture vmOnly;
    vmOnly.runtime->enableTarget(vmTarget());
    const auto refused = missing.link(vmOnly);
    ASSERT_FALSE(refused);
    EXPECT_EQ(refused.error().kind, FaultKind::Unsupported);
    const auto *detail = targetsOf(refused.error());
    ASSERT_NE(detail, nullptr);
    EXPECT_EQ(detail->declared, kMesh);
    EXPECT_EQ(detail->available, kVm);
  }
}

TEST(ModuleTargetPackageTest,
     VerifyAndLinkOnARuntimeWithoutTheExtensionRefuses) {
  const Authored authored(
      [](Engine &e, ModuleBuilder &b) { declare(b, e, kMesh); });
  AbiFixture f;
  const auto refused = authored.link(f);
  ASSERT_FALSE(refused);
  EXPECT_EQ(refused.error().kind, FaultKind::Unsupported);
  ASSERT_NE(extensionOf(refused.error()), nullptr);
  EXPECT_EQ(extensionOf(refused.error())->id, kTargetsExtension);

  // A module that declares nothing links on it, as it always did.
  const Authored plain([](Engine &, ModuleBuilder &) {});
  const auto linked = plain.link(f);
  EXPECT_TRUE(linked) << linked.error().message;
}

TEST(ModuleTargetPackageTest,
     AVersionThisRuntimeDoesNotReadIsUnsupportedByName) {
  const Authored authored(
      [](Engine &e, ModuleBuilder &b) { addBlock(b, e, 2, true, kMesh); });
  Targeted f;
  const auto refused = authored.link(f);
  ASSERT_FALSE(refused);
  EXPECT_EQ(refused.error().kind, FaultKind::Unsupported);
  ASSERT_NE(extensionOf(refused.error()), nullptr);
  EXPECT_EQ(extensionOf(refused.error())->id, kTargetsExtension);
}

TEST(ModuleTargetPackageTest, ABadDeclarationInAPackageIsMalformed) {
  const Authored authored(
      [](Engine &e, ModuleBuilder &b) { addBlock(b, e, 1, false, kMesh); });
  Targeted f;
  const auto refused = authored.link(f);
  ASSERT_FALSE(refused);
  expectMalformed(refused.error());
  EXPECT_THAT(refused.error().message, HasSubstr("not marked required"));
}

// -- the sealed mesh target against the mesh allowlist
// -------------------------

/// What the sealer does with a one-instruction artifact of @p kind: whether it
/// refuses the opcode (its own table text, or the generic one) and not
/// something else about the graph.
bool sealerRefusesTheOpcode(const OpcodeKind kind) {
  const mesh::VortexProgram program{
      .cells = {{}, {}, {zigzag::vortex::CellValue{std::int64_t{5}}, {}}, {}},
      .instructions = {{0, kind, {2, 2}, {3}, 1},
                       {1, OpcodeKind::Halt, {}, {}, {}}},
      .entry        = 0,
      .outputs      = {{3, false}}};
  const auto sealed = mesh::sealVortexProgram(program);
  if (sealed) return false;
  const auto &row = opcodeInfo(kind);
  return sealed.error() == row.meshRefusal.value_or(std::string{}) ||
         sealed.error().find("Invalid, effectful or duplicate") !=
             std::string::npos;
}

TEST(ModuleTargetMeshTest,
     TheSealedTargetAdmitsEveryRowTheSealerDoesNotRefuse) {
  TargetRegistry targets;
  installBuiltInTargets(targets);
  const ExtensionRegistry extensions;
  std::size_t admitted = 0;
  for (const auto &row : opcodeTable) {
    const auto rows    = rowsOf({row.kind});
    const auto refused = check(targets, extensions, kMesh, rows);
    // The sealer decodes where no service or extension exists, so a row that
    // names either is the one place the target is stricter than the sealer.
    const bool expected = !sealerRefusesTheOpcode(row.kind) &&
                          row.requiresService.empty() && row.extension.empty();
    EXPECT_EQ(!refused.has_value(), expected) << row.identifier;
    admitted += refused ? 0 : 1;
  }
  EXPECT_EQ(admitted, 62U) << "the 64 mesh rows less the two contract rows";
}

TEST(ModuleTargetMeshTest, TheFullVmTargetAdmitsEveryRowThatNamesNoService) {
  TargetRegistry targets;
  installBuiltInTargets(targets);
  const ExtensionRegistry extensions;
  for (const auto &row : opcodeTable)
    EXPECT_EQ(!check(targets, extensions, kVm, rowsOf({row.kind})).has_value(),
              row.requiresService.empty() && row.extension.empty() &&
                  row.kind != OpcodeKind::HostRequest)
        << row.identifier;
}

/// A context that runs VQL modules installs the contract executor.
const ContextBase kVqlBase{.manifold = nullptr,
                           .reader   = nullptr,
                           .setup    = xanadu::vql::installContractExecutor};

// A VQL query is a GraphEntry that yields through a stream, and the stream
// rows are not on the mesh allowlist: the mesh-eligible VQL route is the flat
// artifact the frontend runner builds, not a module. The target says so at
// verify, naming the row, where the sealer would say so at seal.
TEST(ModuleTargetMeshTest,
     AVqlQueryModuleIsRefusedOnTheSealedTargetByItsStream) {
  const auto compile = [](AbiFixture &f) {
    xanadu::vql::VQLCompiler compiler(f.core, f.vm);
    xanadu::vql::CompilationOptions options;
    options.module = xanadu::vql::CompilationOptions::ModuleBuild{
        .path = "lib:vql", .version = "1", .definitions = {}, .entry = true};
    return compiler.compile("def pure three(): Int := 1 + 2; three()", options);
  };
  AbiFixture f({}, &kVqlBase);
  f.runtime->enableExtension(std::string{kTargetsExtension});

  auto sealed = compile(f);
  ASSERT_TRUE(sealed.success) << sealed.errorMessage;
  ASSERT_TRUE(sealed.module);
  bool onlySealable = true;
  for (const CellRef op : sealed.generatedOpcodes) {
    const auto &row = opcodeInfo(*f.vm.getOpcodeKind(op));
    onlySealable = onlySealable && row.meshRunnable && row.extension.empty() &&
                   row.requiresService.empty();
  }
  EXPECT_FALSE(onlySealable) << "the query holds a row the sealer refuses";
  declare(*sealed.module, f, kMesh);
  const auto refused = sealed.module->finish(*f.context, {});
  ASSERT_FALSE(refused);
  expectMalformed(refused.error());
  EXPECT_THAT(refused.error().message,
              testing::AllOf(HasSubstr("target vortex.mesh-sealed"),
                             HasSubstr("lib:vql"), HasSubstr("StreamBegin")));

  auto full = compile(f);
  ASSERT_TRUE(full.success) << full.errorMessage;
  ASSERT_TRUE(full.module);
  declare(*full.module, f, kVm);
  const auto accepted = full.module->finish(*f.context, {});
  EXPECT_TRUE(accepted) << accepted.error().message;
}

} // namespace
} // namespace module_test
