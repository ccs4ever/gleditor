// VAgent as a module of the Vortex module ABI (vortex-module-abi.md §11.3,
// OAF-16): the module a program builds, the registration of its instance
// image, the runner's order, and the lineage promotes over the image.
#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <memory>

#include "../../apps/common/xanadu/store.hpp"
#include "../../apps/common/xanadu/vagent/adapter.hpp"
#include "../../apps/common/xanadu/vagent/decls.hpp"
#include "../../apps/common/xanadu/vagent/executor.hpp"
#include "../../apps/common/xanadu/vagent/frontend.hpp"
#include "../../apps/common/xanadu/vagent/lineage.hpp"
#include "../../apps/common/xanadu/vagent/meta.hpp"
#include "../../apps/common/xanadu/vagent/module.hpp"
#include "../../apps/common/xanadu/vagent/records.hpp"
#include "../../apps/common/xanadu/vortex/module_descriptor.hpp"
#include "../../apps/common/xanadu/vortex/module_identity.hpp"
#include "../support/vagent_image.hpp"
#include "../support/vortex_abi_fixture.hpp"

namespace {

using namespace xanadu::vagent;
namespace abi = zigzag::vortex::abi;
using xanadu::identity::ActorPid;
using xanadu::identity::MessageType;
using zigzag::CellRef;
using zigzag::DimVector;
using zigzag::vortex::CellReference;
using zigzag::vortex::CellValue;
using zigzag::vortex::OpcodeKind;
using zigzag::vortex::WorkerContext;
using zigzag::vortex::mesh::ActorExecution;
using zigzag::vortex::mesh::ActorGenesis;
using zigzag::vortex::mesh::ActorGrant;
using zigzag::vortex::mesh::ActorMessage;

ActorExecution execution(WorkerContext &ctx,
                         std::optional<std::string> event = std::nullopt) {
  ActorExecution exec;
  exec.pid   = ActorPid{"worker", "agent", 1, 1};
  exec.grant = ActorGrant{.programRef      = "sha256:p",
                          .baseRef         = "sha256:b",
                          .maxInstructions = 100'000,
                          .maxCells        = 10'000};
  if (event) {
    ActorMessage msg;
    msg.type      = MessageType::ActorSend;
    msg.requestId = "req-1";
    msg.value     = *event;
    exec.message  = std::move(msg);
  }
  exec.cursor =
      ctx.vm.spawnCursor(ctx.vm.mintOpcode(OpcodeKind::Halt), "actor");
  return exec;
}

constexpr std::string_view kGrafter = R"vagent(module demo
import std:meta

event Boot
goal Feed() perform

agent Forager {
  def probe(): Int { 7 }
  on Boot {
    graft_plan("Feed", "near_water", code"()", code"{ }")
  }
}
)vagent";

/// A lineage seeded the way the runner seeds it: the program lowers into a
/// scratch context over the filed vocabulary, its module is instantiated in
/// an ABI context over the same fold, and that context's image promotes.
struct Seeded {
  xanadu::Store lineage;
  zigzag::ArenaManifold stage;
  std::optional<DimensionFiling> filed;
  std::unique_ptr<WorkerContext> compile;
  std::optional<LoweredImage> image;
  std::optional<AgentHost> host;
  std::unique_ptr<zigzag::Manifold> fold;

  explicit Seeded(std::string_view source) {
    auto files = fileDimensionVocabulary(lineage, stage, {});
    EXPECT_TRUE(files) << (files ? "" : files.error());
    filed.emplace(std::move(*files));
    compile        = std::make_unique<WorkerContext>(&filed->fold, &lineage);
    auto artifacts = compileArtifacts(source);
    EXPECT_TRUE(artifacts);
    auto lowered =
        lowerProgram(artifacts->program, compile->core, compile->vm, {},
                     &artifacts->expansion, &artifacts->fragmentInfo);
    EXPECT_TRUE(lowered);
    image.emplace(std::move(*lowered));
    auto loaded = loadAgentImage(&filed->fold, &lineage, compile->core, *image);
    EXPECT_TRUE(loaded) << (loaded ? "" : loaded.error());
    host.emplace(std::move(*loaded));
    auto &core  = host->vm->core();
    auto seeded = seedProgramImage(lineage, core.arena(), core.home());
    EXPECT_TRUE(seeded) << (seeded ? "" : seeded.error());
    fold = std::make_unique<zigzag::Manifold>(
        lineage.rebuildManifold(seeded->version));
  }
};

/// The bind set an executor turn mints over @p ctx: the agent, and the own
/// table the ownModule record names.
MetaBindSet turnBinds(WorkerContext &ctx, CellRef agent) {
  auto binds = mintMetaBindSet(ctx.arena, ctx.core, ctx.core.home(), agent);
  EXPECT_TRUE(binds) << (binds ? "" : binds.error());
  if (const auto table = ownDeclarations(ctx.arena, ctx.core, ctx.core.home()))
    binds->ownModule = *table;
  return *binds;
}

// The first step of OAF-16 asked which module a bare graft name binds. Before
// the card the executor took the first +d.stdlib member of home, and the
// context's stdlib publishes std:contract before lowering appended the agent's
// module, so a bare `Feed` resolved on std:contract, where it is not. The
// own table is the one the ownModule record names now.
TEST(VagentModuleTest, ABareGraftNameBindsTheAgentsOwnTable) {
  WorkerContext ctx;
  auto artifacts = compileArtifacts(kGrafter);
  ASSERT_TRUE(artifacts);
  const auto image =
      test::lowerRegistered(artifacts->program, ctx.core, ctx.vm, {},
                            &artifacts->expansion, &artifacts->fragmentInfo);
  ASSERT_TRUE(image);
  const auto first =
      zigzag::rankAfter(ctx.arena, ctx.core.home(), ctx.core.dims().stdlib)
          .front();
  EXPECT_EQ(ctx.arena.textOf(first), "std:contract");
  auto binds = turnBinds(ctx, image->agentCell);
  EXPECT_EQ(binds.ownModule, image->declarations);
  const MetaRuntime meta(ctx.core, ctx.vm, binds);
  EXPECT_TRUE(meta.symbolNamed(binds.ownModule, "Feed").has_value());
  EXPECT_FALSE(meta.symbolNamed(first, "Feed").has_value());
  // The own path names the own table, never the module at that path.
  EXPECT_EQ(meta.moduleNamed("demo"), std::optional{image->declarations});
  VagentExecutor exec;
  ASSERT_TRUE(exec(execution(ctx), ctx));
  ASSERT_TRUE(exec(execution(ctx, "Boot"), ctx));
}

TEST(VagentModuleTest, TheModuleExportsDeclarationsFragmentsAndAnInitializer) {
  WorkerContext ctx;
  auto artifacts = compileArtifacts(kGrafter);
  ASSERT_TRUE(artifacts);
  const auto image =
      lowerProgram(artifacts->program, ctx.core, ctx.vm, {},
                   &artifacts->expansion, &artifacts->fragmentInfo);
  ASSERT_TRUE(image);
  auto builder = agentModule(ctx.core, *image);
  ASSERT_TRUE(builder) << builder.error().message;
  const auto built = builder->build();
  ASSERT_TRUE(built) << built.error().message;
  const auto dims = abi::findModuleDimensions(ctx.core);
  ASSERT_TRUE(dims);
  const auto info = abi::readModuleInfo(ctx.vm, *dims, built->module);
  ASSERT_TRUE(info) << info.error().message;
  EXPECT_EQ(info->path, "demo");
  std::map<std::string, abi::SymbolKind> kinds;
  for (const auto &exported : info->exports)
    kinds.emplace(abi::keyName(exported.key), exported.kind);
  EXPECT_EQ(kinds.at("$initialize"), abi::SymbolKind::Initializer);
  EXPECT_EQ(kinds.at("probe"), abi::SymbolKind::Fragment);
  EXPECT_EQ(kinds.at("Boot"), abi::SymbolKind::Data);
  EXPECT_EQ(kinds.at("Feed"), abi::SymbolKind::Data);
  // The initializer carries the declaration table, whose holder is the
  // agent.
  const auto &init = *std::ranges::find(
      info->exports, std::string{"$initialize"},
      [](const abi::ExportInfo &e) { return abi::keyName(e.key); });
  ASSERT_EQ(init.payloads.size(), 1u);
  EXPECT_EQ(init.payloads.front().namespaceId, kDeclarationsPayload);
  EXPECT_TRUE(init.payloads.front().required);
  EXPECT_EQ(declarationTable(ctx.arena, ctx.core, built->module),
            std::optional{image->declarations});
  EXPECT_EQ(tableAgent(ctx.arena, ctx.core, image->declarations),
            std::optional{image->agentCell});
  // The import of std:goal is a dependency on its exact generation; std:meta
  // is a catalog, not a module, and adds none.
  EXPECT_TRUE(info->dependencies.empty());
}

// A module's id covers what its cells hold. A number that stood for a cell of
// the arena would put the arena's layout in it.
TEST(VagentModuleTest, IdDoesNotDependOnArenaLayout) {
  constexpr std::string_view source = R"vagent(module layout
event Boot
event Seen { n: Int }

agent Watcher {
  var count: Int := 1
  def twice(n: Int): Int { n * 2 }
  def note(n: Int): () {
    let more := n + count
    if more > 1 then {
      emit Seen { n: more }
    }
    if more > 3 then note(n - 1)
  }
  on Boot {
    let first := twice(count)
    if first > 1 then {
      emit Seen { n: first }
      note(first)
    }
  }
}
)vagent";
  const auto idAfter =
      [&](const int cellsBefore) -> std::optional<abi::ModuleId> {
    WorkerContext ctx;
    for (int made = 0; made < cellsBefore; ++made)
      ctx.arena.makeCell("unrelated");
    auto artifacts = compileArtifacts(source);
    EXPECT_TRUE(artifacts);
    if (!artifacts) return std::nullopt;
    const auto image =
        lowerProgram(artifacts->program, ctx.core, ctx.vm, {},
                     &artifacts->expansion, &artifacts->fragmentInfo);
    EXPECT_TRUE(image);
    if (!image) return std::nullopt;
    EXPECT_THAT(image->unlowered, testing::IsEmpty());
    EXPECT_THAT(image->stubbed, testing::IsEmpty());
    auto builder = agentModule(ctx.core, *image);
    EXPECT_TRUE(builder);
    if (!builder) return std::nullopt;
    const auto built = builder->build();
    EXPECT_TRUE(built);
    if (!built) return std::nullopt;
    const auto dims = abi::findModuleDimensions(ctx.core);
    return abi::recordedModuleId(ctx.core, *dims, built->module);
  };
  const auto fresh = idAfter(0);
  EXPECT_TRUE(fresh);
  EXPECT_EQ(fresh, idAfter(1000));
}

TEST(VagentModuleTest, AnImportedModuleIsAnExactDependency) {
  WorkerContext ctx;
  auto artifacts = compileArtifacts(
      "module demo\nimport std:goal\nevent Boot\nagent A { on Boot { } }\n");
  ASSERT_TRUE(artifacts);
  const auto image =
      lowerProgram(artifacts->program, ctx.core, ctx.vm, {},
                   &artifacts->expansion, &artifacts->fragmentInfo);
  ASSERT_TRUE(image);
  auto builder = agentModule(ctx.core, *image);
  ASSERT_TRUE(builder) << builder.error().message;
  const auto built = builder->build();
  ASSERT_TRUE(built) << built.error().message;
  const auto dims = abi::findModuleDimensions(ctx.core);
  const auto info = abi::readModuleInfo(ctx.vm, *dims, built->module);
  ASSERT_TRUE(info) << info.error().message;
  const auto goal = abi::findModuleByPath(ctx.core, "std:goal");
  ASSERT_TRUE(goal);
  ASSERT_EQ(info->dependencies.size(), 1u);
  EXPECT_EQ(info->dependencies.front().id,
            abi::recordedModuleId(ctx.core, *dims, *goal));
}

// The runner's order: finish, publish and instantiate in an ABI context,
// then register the image, never the published template.
TEST(VagentModuleTest, TheRunnerRegistersTheInstanceImage) {
  Seeded s{kGrafter};
  ASSERT_TRUE(s.host);
  auto &core      = s.host->vm->core();
  auto &arena     = core.arena();
  const auto &reg = s.host->registration;
  const auto published =
      abi::findModuleById(core, *abi::findModuleDimensions(core), s.host->id);
  ASSERT_TRUE(published);
  // The image is not the published generation, and its table and agent are
  // the image's copies.
  EXPECT_NE(reg.module, *published);
  EXPECT_EQ(ownModuleOf(arena, core, core.home()), std::optional{reg.module});
  const auto imageTable    = declarationTable(arena, core, reg.module);
  const auto templateTable = declarationTable(arena, core, *published);
  ASSERT_TRUE(imageTable);
  ASSERT_TRUE(templateTable);
  EXPECT_NE(*imageTable, *templateTable);
  EXPECT_EQ(tableAgent(arena, core, *imageTable), std::optional{reg.agent});
  EXPECT_NE(reg.agent, tableAgent(arena, core, *templateTable));
  // The image's op record names the image's ops, which the VM registered.
  EXPECT_NE(reg.imageRecord, s.image->imageRecord);
  const auto dirs   = core.findOrMintDimension("d.dirs");
  const auto agents = core.findOrMintDimension("d.agents");
  EXPECT_TRUE(reg.mintedDirectory);
  EXPECT_EQ(arena.linked(core.home(), dirs, DimVector::POS),
            std::optional{reg.directory});
  EXPECT_EQ(arena.linked(reg.directory, agents, DimVector::POS),
            std::optional{reg.agent});
  // The extent was taken last.
  const auto rec = varsRecord(arena, core, core.home(), "imageExtent", false);
  ASSERT_TRUE(rec);
  const auto value = arena.linked(*rec, core.dims().values, DimVector::POS);
  ASSERT_TRUE(value);
  EXPECT_EQ(arena.asInt64(*value),
            std::optional<std::int64_t>{reg.imageExtent});

  // Teardown before unload leaves home with nothing of the registration.
  ASSERT_TRUE(unloadAgentImage(*s.host));
  EXPECT_FALSE(arena.linked(core.home(), dirs, DimVector::POS));
  EXPECT_FALSE(ownModuleOf(arena, core, core.home()));
}

// A context over the seeded fold — spawn's pinned fold — reads the module
// from the ownModule record: its table is the image's, not the published
// template's, so graft and learn rewrite the image.
TEST(VagentModuleTest, AContextOverTheFoldBindsTheImage) {
  Seeded s{kGrafter};
  WorkerContext ctx{s.fold.get(), &s.lineage};
  const auto table = ownDeclarations(ctx.arena, ctx.core, ctx.core.home());
  ASSERT_TRUE(table);
  const auto published = abi::findModuleByPath(ctx.core, "demo");
  ASSERT_TRUE(published);
  const auto templateTable = declarationTable(ctx.arena, ctx.core, *published);
  ASSERT_TRUE(templateTable);
  EXPECT_NE(*templateTable, *table);
  const auto agent = tableAgent(ctx.arena, ctx.core, *table);
  ASSERT_TRUE(agent);
  auto binds = turnBinds(ctx, *agent);
  const MetaRuntime meta(ctx.core, ctx.vm, binds);
  EXPECT_EQ(meta.moduleNamed("demo"), table);
  EXPECT_TRUE(meta.symbolNamed(*table, "Feed").has_value());
  VagentExecutor exec;
  ASSERT_TRUE(exec(execution(ctx), ctx));
  ASSERT_TRUE(exec(execution(ctx, "Boot"), ctx));
}

// Spawn's genesis over the fold runs the (a)–(e) ceremony from the image's
// records: the band binds, the image's ops re-register, and a foreign
// comparand is refused, which only (a) can decide.
TEST(VagentModuleTest, GenesisOverTheFoldBindsTheImageRecords) {
  Seeded s{"module demo\nevent Ready\nagent A {\n"
           "  on Initialize { emit Ready{} }\n"
           "  on Ready { }\n"
           "}"};
  WorkerContext ctx{s.fold.get(), &s.lineage};
  VagentAdapter adapter;
  ActorGenesis genesis;
  genesis.pid = ActorPid{"worker", "agent", 1, 9};
  ASSERT_TRUE(adapter.genesis(genesis, ctx));
  ASSERT_TRUE(adapter.memberForPid(ctx, genesis.pid).has_value());
  // The executor's turn over the image: Initialize emits Ready, which the
  // image's own handler receives.
  ASSERT_TRUE(adapter(execution(ctx), ctx));
  xanadu::Store foreign;
  ActorGenesis reincarnation;
  reincarnation.pid         = ActorPid{"worker", "agent", 1, 10};
  reincarnation.transported = &foreign;
  EXPECT_FALSE(adapter.genesis(reincarnation, ctx));
}

// Registration is find-or-replace: over a fold that already holds a
// directory, the image's agent replaces the head and keeps the members after
// it, and no second directory is minted.
TEST(VagentModuleTest, ARegistrationOverAHeldDirectoryReplacesItsHead) {
  Seeded s{kGrafter};
  WorkerContext probe{s.fold.get(), &s.lineage};
  const auto dirs   = probe.core.findOrMintDimension("d.dirs");
  const auto agents = probe.core.findOrMintDimension("d.agents");
  const auto heldDirectory =
      probe.arena.linked(probe.core.home(), dirs, DimVector::POS);
  ASSERT_TRUE(heldDirectory);

  // A second run over the seeded fold, as a resume's rebuild would be.
  auto artifacts = compileArtifacts(kGrafter);
  ASSERT_TRUE(artifacts);
  WorkerContext compile{s.fold.get(), &s.lineage};
  auto image = lowerProgram(artifacts->program, compile.core, compile.vm, {},
                            &artifacts->expansion, &artifacts->fragmentInfo);
  ASSERT_TRUE(image);
  // A spawned peer already follows the held head.
  auto again = loadAgentImage(s.fold.get(), &s.lineage, compile.core, *image);
  ASSERT_TRUE(again) << again.error();
  auto &core     = again->vm->core();
  auto &arena    = core.arena();
  const auto reg = again->registration;
  EXPECT_FALSE(reg.mintedDirectory);
  EXPECT_EQ(reg.directory, *heldDirectory);
  const auto members = zigzag::rankAfter(arena, reg.directory, agents) |
                       std::ranges::to<std::vector>();
  ASSERT_EQ(members.size(), 1u);
  EXPECT_EQ(members.front(), reg.agent);
  EXPECT_EQ(std::ranges::distance(zigzag::rankAfter(arena, core.home(), dirs)),
            1);

  // With a member after the head, the replacement keeps it.
  const auto peer = arena.makeCell("peer");
  zigzag::expectWritten(arena.link(reg.agent, agents, DimVector::POS, peer));
  auto third = registerAgentImage(arena, core, reg.module);
  ASSERT_TRUE(third) << third.error();
  EXPECT_THAT(zigzag::rankAfter(arena, reg.directory, agents) |
                  std::ranges::to<std::vector>(),
              ::testing::ElementsAre(reg.agent, peer));
  ASSERT_TRUE(unloadAgentImage(*again));
}

// OAF-8's deferred item: a context over a base that already carries an
// installer generation resolves the base's module cells, and their host and
// wing routines run as this context's own.
TEST(VagentModuleTest, AContextOverAnInstallerGenerationRunsItsRoutines) {
  Seeded s{kGrafter};
  const abi::ContextBase base{
      .manifold = s.fold.get(), .reader = &s.lineage, .setup = {}};
  test_support::AbiFixture f{{}, &base};
  // The base's generation is the one on the rank, not a second install.
  const auto math = abi::findModuleByPath(f.core, "std:math");
  ASSERT_TRUE(math);
  EXPECT_FALSE(zigzag::isEphemeral(*math));
  const auto abs = f.call("std:math", "abs", {CellValue{std::int64_t{-5}}});
  ASSERT_EQ(abs.size(), 1u);
  EXPECT_EQ(std::get<std::int64_t>(abs.front()), 5);
  const auto tally = f.call("sys:array", "tally", {CellValue{false}});
  ASSERT_EQ(tally.size(), 1u);
  const auto *count = std::get_if<CellReference>(&tally.front());
  ASSERT_NE(count, nullptr);
  EXPECT_EQ(f.core.render(count->cell), CellValue{std::int64_t{1}});
}

// The lineage promotes vouch what the promote's own walk meets, by the
// closure walk's rule, and nothing else in the arena.
TEST(VagentModuleTest, TheVouchListIsTheWalksReferencesButHome) {
  // Over a fold, as a lineage's context is: home is a base cell, which
  // promote maps to the destination's own home with no vouch.
  xanadu::Store lineage;
  zigzag::ArenaManifold stage;
  auto filed = fileDimensionVocabulary(lineage, stage, {});
  ASSERT_TRUE(filed);
  WorkerContext ctx{&filed->fold, &lineage};
  auto &arena       = ctx.arena;
  const auto root   = arena.makeCell("root");
  const auto leaf   = arena.makeCell("leaf");
  const auto stray  = arena.makeCell("stray");
  const auto next   = ctx.core.findOrMintDimension("d.next");
  const auto toLeaf = *arena.makeReference(leaf);
  const auto toHome = *arena.makeReference(ctx.core.home());
  zigzag::expectWritten(arena.link(root, next, DimVector::POS, toLeaf));
  zigzag::expectWritten(arena.link(leaf, next, DimVector::POS, toHome));
  // A reference no walk from the root reaches.
  const auto unreached = *arena.makeReference(stray);
  const auto vouched   = abi::collectVouchList(arena, root);
  EXPECT_THAT(vouched, ::testing::Contains(toLeaf));
  EXPECT_THAT(vouched, ::testing::Not(::testing::Contains(toHome)));
  EXPECT_THAT(vouched, ::testing::Not(::testing::Contains(unreached)));
}

// A program whose code holds Vlog variables builds and instantiates: the
// arena's d.vars rank is bookkeeping, not module content.
TEST(VagentModuleTest, PatternVariablesStayInsideTheModule) {
  Seeded s{R"(predicate reading(key sensor: Str, value: Int)
event Sample { sensor: Str, value: Int }
agent Readings {
  var latest: Int := 0
  on Sample as s { revise reading(s.sensor, s.value) }
  on +reading(?sensor, ?value) { latest := value }
}
)"};
  ASSERT_TRUE(s.host);
  WorkerContext ctx{s.fold.get(), &s.lineage};
  VagentExecutor exec;
  ASSERT_TRUE(exec(execution(ctx), ctx));
}

} // namespace
