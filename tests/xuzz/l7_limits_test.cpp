/**
 * @file l7_limits_test.cpp
 * @brief Card L7 of design/projects/limits-as-settings.md: a row of each area
 * bites at an edited value and the refusal carries its key; every untrusted
 * input row has a finite maximum; lowering a row never touches data.
 */
#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <cstdint>
#include <fstream>
#include <limits>
#include <string>
#include <vector>

#include "../support/scratch_dir.hpp"
#include "common/xanadu/anchor_lanes.hpp"
#include "common/xanadu/bencode.hpp"
#include "common/xanadu/identity/identity_limits.hpp"
#include "common/xanadu/identity/identity_validation.hpp"
#include "common/xanadu/interaction_limits.hpp"
#include "common/xanadu/limit_stop.hpp"
#include "common/xanadu/limits.hpp"
#include "common/xanadu/reader_link_packages.hpp"
#include "common/xanadu/resolver.hpp"
#include "common/xanadu/session_container.hpp"
#include "common/xanadu/store_limits.hpp"
#include "common/xanadu/swarm_limits.hpp"

namespace {

using testing::HasSubstr;
using testing::Not;

TEST(L7LimitsTest, ABencodeDepthRowBitesAndTheStopNamesIt) {
  xanadu::SwarmLimits limits;
  limits.bencode.maxDepth = 3;
  const xanadu::ScopedSwarmLimits scope(limits);
  EXPECT_NO_THROW((void)xanadu::bencode::decode("llleee"));
  try {
    (void)xanadu::bencode::decode("llllleeeee");
    FAIL() << "a list nested past the row decoded";
  } catch (const std::exception &error) {
    EXPECT_EQ(xanadu::limitKeyOf(error),
              std::optional<std::string_view>{xanadu::swarm_key::bencodeDepth});
    EXPECT_THAT(error.what(), HasSubstr("swarm.bencode.max_depth"));
    EXPECT_THAT(error.what(), Not(HasSubstr("llll")));
  }
}

TEST(L7LimitsTest, ASessionPackageRowRefusesAnOversizeArchiveByKey) {
  xanadu::StoreLimits limits;
  limits.sessionContainer.maxPackageBytes = 16;
  const xanadu::ScopedStoreLimits scope(limits);
  const test_support::ScopedTempDir dir("l7-package");
  const auto file = dir.path() / "big.xsession";
  std::ofstream(file, std::ios::binary) << std::string(64, 'A');
  const auto imported = xanadu::importPackage(file, std::nullopt, false);
  ASSERT_FALSE(imported.has_value());
  EXPECT_EQ(imported.error(), xanadu::SessionValidationError::PackageTooLarge);
  EXPECT_EQ(
      xanadu::limitKeyOf(imported.error()),
      std::optional<std::string_view>{xanadu::store_key::sessionPackageBytes});
  EXPECT_THAT(xanadu::validationErrorText(imported.error()),
              HasSubstr("store.session_container.max_package_bytes"));
}

TEST(L7LimitsTest, ThePieceCacheFollowsItsRowAtTheNextInsertion) {
  xanadu::VerifiedPieceCache cache;
  const xanadu::InfoHash torrent{};
  const std::string piece(1024, 'x');
  xanadu::StoreLimits limits;
  limits.pieceCache.maxBytes = 2048;
  const xanadu::ScopedStoreLimits scope(limits);
  for (std::size_t index = 0; index < 8; ++index)
    cache.put(torrent, index, piece);
  EXPECT_LE(cache.stats().bytes, 2048U);
  EXPECT_GT(cache.stats().bytes, 0U);
}

TEST(L7LimitsTest, TheHashcashMintRowBoundsTheSearch) {
  xanadu::identity::IdentityLimits limits;
  limits.hashcash.maxMintIterations = 1;
  const xanadu::identity::ScopedIdentityLimits scope(limits);
  // 32 leading zero bits cannot be found in one try.
  EXPECT_FALSE(
      xanadu::identity::HashcashEngine::mint("resource", 0, 32).has_value());
}

TEST(L7LimitsTest, TheMarginLaneRowIsTheDefaultOfTheLaneAssigner) {
  const std::vector<xanadu::AnchorExtent> extents{
      {10, 0}, {10, 0}, {10, 0}, {10, 0}, {10, 0}};
  EXPECT_EQ(xanadu::assignAnchorLanes(extents).back().lanes, 4);
  xanadu::InteractionLimits limits;
  limits.link.maxMarginLanes = 2;
  const xanadu::ScopedInteractionLimits scope(limits);
  EXPECT_EQ(xanadu::assignAnchorLanes(extents).back().lanes, 2);
}

TEST(L7LimitsTest, EveryNewRowHasAFiniteMaximumAndTheDefaultInsideIt) {
  for (const auto &entry : xanadu::limitRegistry()) {
    const std::string_view key = entry.key;
    const bool l7              = key.starts_with("store.") ||
                    key.starts_with("publication.") ||
                    key.starts_with("swarm.") || key.starts_with("identity.") ||
                    key.starts_with("view.") || key.starts_with("link.") ||
                    key.starts_with("ui.");
    if (!l7) continue;
    EXPECT_LT(entry.max, std::numeric_limits<std::int64_t>::max()) << key;
    EXPECT_GE(entry.fallback, entry.min) << key;
    EXPECT_LE(entry.fallback, entry.max) << key;
  }
}

TEST(L7LimitsTest, AnEditedL7RowReachesTheProcessSnapshot) {
  xanadu::EngineLimits limits;
  ASSERT_TRUE(limits.set("swarm.session.max_connections", 7));
  ASSERT_TRUE(limits.set("store.piece_cache.max_bytes", 12345));
  limits.applyStoreAndNetwork();
  EXPECT_EQ(xanadu::swarmLimits().session.maxConnections, 7U);
  EXPECT_EQ(xanadu::storeLimits().pieceCache.maxBytes, 12345U);
  xanadu::EngineLimits{}.applyStoreAndNetwork();
  EXPECT_EQ(xanadu::swarmLimits().session.maxConnections, 128U);
}

TEST(L7LimitsTest, ALoweredReaderRowRefusesTheFileByKeyAndKeepsIt) {
  const test_support::ScopedTempDir dir("l7-reader");
  const auto file = dir.path() / "reader.prefs";
  {
    xanadu::ReaderLinkPackages written(file);
    ASSERT_TRUE(written.setEnabled(xanadu::InfoHash::fromHex(
                                       std::string(40, 'a')),
                                   false));
  }
  std::ifstream before(file, std::ios::binary);
  const std::string kept{std::istreambuf_iterator<char>(before),
                         std::istreambuf_iterator<char>()};
  ASSERT_FALSE(kept.empty());
  xanadu::InteractionLimits limits;
  limits.reader.maxPreferencesBytes = 4;
  const xanadu::ScopedInteractionLimits scope(limits);
  try {
    xanadu::ReaderLinkPackages refused(file);
    FAIL() << "a file over the lowered row opened";
  } catch (const xanadu::ReaderLinkPackagesUnreadable &error) {
    EXPECT_THAT(error.what(), HasSubstr("link.reader.max_preferences_bytes"));
  }
  std::ifstream after(file, std::ios::binary);
  EXPECT_EQ(std::string(std::istreambuf_iterator<char>(after),
                        std::istreambuf_iterator<char>()),
            kept);
}

TEST(L7LimitsTest, TheHostRowsKeepTodaysDefaults) {
  const xanadu::InteractionLimits defaults;
  EXPECT_EQ(defaults.host.maxSolutions, 50U);
  EXPECT_EQ(defaults.host.maxPromoteOps, 1000U);
  EXPECT_EQ(defaults.agent.defaultTurns, 100000U);
}

} // namespace
