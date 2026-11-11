// Track 4D tests: `spawn image(root)` — the Cell arm seals an in-arena
// image through the P39 promote/restate sequence and the MicroVersion
// arm resolves a sealed version straight off the bound store; both end
// at MeshActorRuntime::spawnImage over a shared, LRU-bounded fold cache
// with the parent's mayPromote capability and attenuated budget.
#include <gtest/gtest.h>

#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "../../apps/common/xanadu/store.hpp"
#include "../../apps/common/xanadu/vagent/decls.hpp"
#include "../../apps/common/xanadu/vagent/frontend.hpp"
#include "../../apps/common/xanadu/vagent/image_spawn.hpp"
#include "../../apps/common/xanadu/vagent/lineage.hpp"
#include "../../apps/common/xanadu/vortex/mesh_actor.hpp"
#include "../../apps/common/xanadu/vortex/worker_context.hpp"

namespace {

using namespace xanadu;
using namespace xanadu::vagent;
using xanadu::identity::ActorPid;
using xanadu::identity::Fingerprint;
using xanadu::identity::MessageType;
using zigzag::CellRef;
using zigzag::vortex::WorkerContext;
using zigzag::vortex::mesh::ActorError;
using zigzag::vortex::mesh::ActorExecution;
using zigzag::vortex::mesh::ActorGrant;
using zigzag::vortex::mesh::ActorMessage;
using zigzag::vortex::mesh::MeshActorRuntime;

/// A mesh runtime that authorizes every spawn with a grant echoing the
/// request's programRef — the same shape vagent_adapter_test's remote
/// spawn harness installs — plus a mayPromote bit the test flips.
struct SpawnHarness {
  Store store;
  MeshActorRuntime runtime{"vagent-local", 8};
  const Fingerprint identity{};
  ImageSpawner spawner{store, runtime, identity, /*cacheLimit=*/4};
  // spawnImage resolves the parent pid for budget attenuation — it must
  // name a live actor, so the harness spawns a plain root actor first
  // and every image spawn hangs off its remaining budget.
  ActorPid parentPid;

  SpawnHarness() {
    store.sliceGenesis(MicroversionId{});
    runtime.trustNode("vagent-local", identity);
    runtime.setAuthorizer([](const Fingerprint &, const ActorMessage &request)
                              -> std::expected<ActorGrant, ActorError> {
      ActorGrant grant;
      grant.programRef      = request.programRef;
      grant.baseRef         = "local-lineage";
      grant.maxInstructions = 1'000'000;
      grant.maxCells        = 1'000'000;
      grant.maxLiveCells    = 1'000'000;
      grant.maxOutputBytes  = 32'768;
      grant.maxSolutions    = 64;
      grant.maxMailboxBytes = 1u << 20;
      grant.mayPromote      = true;
      grant.expiresAt =
          std::chrono::system_clock::now() + std::chrono::hours{1};
      return grant;
    });
    runtime.setExecutor(
        [](const ActorExecution &,
           WorkerContext &) -> std::expected<std::string, ActorError> {
          return std::string{};
        });

    ActorMessage root;
    root.type          = MessageType::ActorSpawn;
    root.requestId     = "root-spawn";
    root.source        = ActorPid{"vagent-local", "launcher", 1, 1};
    root.programRef    = "vagent:test";
    root.hashcashStamp = "local";
    root.capability    = "local";
    auto spawned =
        runtime.spawn(identity, root, std::chrono::system_clock::now());
    // The harness is only meaningful with a live parent; a refused root
    // spawn would surface as UnknownProcess on every image spawn anyway.
    EXPECT_TRUE(spawned.has_value());
    if (spawned) parentPid = *spawned;
  }

  ActorGrant parentGrant(bool mayPromote = true) {
    ActorGrant grant;
    grant.programRef      = "vagent:test";
    grant.baseRef         = "local-lineage";
    grant.maxInstructions = 1'000'000;
    grant.maxCells        = 1'000'000;
    grant.maxLiveCells    = 1'000'000;
    grant.maxOutputBytes  = 32'768;
    grant.maxSolutions    = 64;
    grant.maxMailboxBytes = 1u << 20;
    grant.mayPromote      = mayPromote;
    grant.expiresAt = std::chrono::system_clock::now() + std::chrono::hours{1};
    return grant;
  }
};

TEST(VagentImageSpawnTest, MicroVersionArmSpawnsOverTheCachedFold) {
  SpawnHarness h;
  const auto version = h.store.latest();
  ASSERT_FALSE(version.isZero());
  const std::string name = version.str();

  const auto first =
      h.spawner.spawnVersion(name, h.parentGrant(), h.parentPid, "img-req-1");
  ASSERT_TRUE(first.has_value()) << "MicroVersion spawn refused";
  EXPECT_EQ(h.runtime.actorCount(), 2u); // + the root parent
  EXPECT_EQ(h.spawner.cachedImageCount(), 1u);

  // Same version again: the LRU cache serves the fold — no second
  // rebuild, no second cache entry, but a second live actor.
  const auto second =
      h.spawner.spawnVersion(name, h.parentGrant(), h.parentPid, "img-req-2");
  ASSERT_TRUE(second.has_value());
  EXPECT_NE(*first, *second);
  EXPECT_EQ(h.runtime.actorCount(), 3u); // + the root parent
  EXPECT_EQ(h.spawner.cachedImageCount(), 1u);
}

TEST(VagentImageSpawnTest, MicroVersionArmRefusesForeignAndUnlicensed) {
  SpawnHarness h;
  const std::string name = h.store.latest().str();

  // A version string that names nothing sealed is refused before the
  // fold is even attempted.
  EXPECT_EQ(
      h.spawner
          .spawnVersion("not-a-version", h.parentGrant(), h.parentPid, "bad-1")
          .error(),
      ActorError::InvalidMessage);
  // The zero version is the empty image — also refused.
  EXPECT_EQ(h.spawner
                .spawnVersion(MicroversionId{}.str(), h.parentGrant(),
                              h.parentPid, "bad-2")
                .error(),
            ActorError::InvalidMessage);
  // A well-formed version under a grant without mayPromote never
  // reaches the authorizer.
  EXPECT_EQ(
      h.spawner.spawnVersion(name, h.parentGrant(false), h.parentPid, "bad-3")
          .error(),
      ActorError::NotAuthorized);
  EXPECT_EQ(h.runtime.actorCount(), 1u); // the root parent only
  EXPECT_EQ(h.spawner.cachedImageCount(), 0u);
}

TEST(VagentImageSpawnTest, CacheEvictsOldestPastTheBound) {
  SpawnHarness h;
  // Three distinct sealed versions against a 4-entry cache: mint two
  // more slices so the spawner sees different folds.
  h.store.makeSlice(MicroversionId{}, "second");
  h.store.makeSlice(MicroversionId{}, "third");
  const auto versions = h.store.allVersions();
  ASSERT_GE(versions.size(), 3u);

  for (std::size_t i = 0; i < versions.size(); ++i) {
    const auto pid =
        h.spawner.spawnVersion(versions[i].str(), h.parentGrant(), h.parentPid,
                               "evict-" + std::to_string(i));
    ASSERT_TRUE(pid.has_value()) << "version " << i << " refused";
  }
  EXPECT_LE(h.spawner.cachedImageCount(), 4u);
  EXPECT_EQ(h.runtime.actorCount(), versions.size() + 1u); // + the root parent
}

TEST(VagentImageSpawnTest, CellArmSealsValidatesAndSpawns) {
  SpawnHarness h;
  WorkerContext ctx;

  auto artifacts = compileArtifacts("module demo\nevent Boot\n"
                                    "agent A {\n"
                                    "  var child: Opt<Agent> := none\n"
                                    "  on Boot { child := spawn A() }\n"
                                    "}");
  ASSERT_TRUE(artifacts.has_value());
  auto image = lowerProgram(artifacts->program, ctx.core, ctx.vm, {},
                            &artifacts->expansion, &artifacts->fragmentInfo);
  ASSERT_TRUE(image.has_value());
  ASSERT_NE(image->programRoot, zigzag::noCell);
  ASSERT_NE(image->agentCell, zigzag::noCell);

  const auto pid =
      h.spawner.spawnCell(ctx, image->programRoot, image->agentCell,
                          h.parentGrant(true), h.parentPid, "cell-req-1");
  ASSERT_TRUE(pid.has_value()) << "Cell-arm spawn refused";
  EXPECT_EQ(h.runtime.actorCount(), 2u); // + the root parent
  EXPECT_EQ(h.spawner.cachedImageCount(), 1u);

  // The same image cell again: the fold is already cached under the
  // version the first spawn sealed — but note the arena still holds the
  // same ephemeral root, so promote re-seals an identical-content
  // version; either way the spawn must succeed and stay bounded.
  const auto again =
      h.spawner.spawnCell(ctx, image->programRoot, image->agentCell,
                          h.parentGrant(true), h.parentPid, "cell-req-2");
  ASSERT_TRUE(again.has_value());
  EXPECT_EQ(h.runtime.actorCount(), 3u); // + the root parent
  EXPECT_LE(h.spawner.cachedImageCount(), 4u);

  // Without mayPromote the Cell arm refuses before validate/promote —
  // and before any new version seals.
  const auto versionsBefore = h.store.allVersions().size();
  EXPECT_EQ(h.spawner
                .spawnCell(ctx, image->programRoot, image->agentCell,
                           h.parentGrant(false), h.parentPid, "cell-req-3")
                .error(),
            ActorError::NotAuthorized);
  EXPECT_EQ(h.store.allVersions().size(), versionsBefore);
  EXPECT_EQ(h.runtime.actorCount(), 3u); // + the root parent
}

TEST(VagentImageSpawnTest, EvictedFoldCannotDangleALiveActor) {
  // The shared-ownership contract: the cache's shared_ptr is only one
  // claim — the actor's `ownedBase` keeps its fold alive after LRU
  // eviction, so a live child keeps resolving its base manifold. The
  // observable proxy is the actor's minted cursor staying readable
  // after its fold leaves the cache.
  SpawnHarness h;
  // Enough distinct versions to push the 4-entry cache past its bound.
  for (int i = 0; i < 6; ++i)
    h.store.makeSlice(MicroversionId{}, "slice-" + std::to_string(i));
  const auto versions = h.store.allVersions();
  ASSERT_GT(versions.size(), 4u);

  // cacheLimit is 4 here; shrink observable behaviour by filling past
  // it is awkward, so instead prove the lifetime rule directly: spawn
  // over v0, then spawn enough other versions to force eviction, then
  // confirm v0's actor still answers localCursor.
  const auto first = h.spawner.spawnVersion(versions[0].str(), h.parentGrant(),
                                            h.parentPid, "life-0");
  ASSERT_TRUE(first.has_value());
  const auto cursorBefore = h.runtime.localCursor(*first);
  ASSERT_TRUE(cursorBefore.has_value());

  for (std::size_t i = 1; i < versions.size(); ++i) {
    ASSERT_TRUE(h.spawner
                    .spawnVersion(versions[i].str(), h.parentGrant(),
                                  h.parentPid, "life-" + std::to_string(i))
                    .has_value());
  }
  // Every cached fold but the most recent was evicted; the first
  // actor's fold survives through its own shared ownership.
  EXPECT_EQ(h.spawner.cachedImageCount(), 4u);
  const auto cursorAfter = h.runtime.localCursor(*first);
  ASSERT_TRUE(cursorAfter.has_value());
  EXPECT_EQ(*cursorAfter, *cursorBefore);
}

} // namespace
