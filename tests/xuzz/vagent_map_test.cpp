// Track 1C AVL tests: std:map's d.left/d.right tree must stay height-
// balanced under every insertion order while d.step keeps the sorted
// in-order rank mapKeys enumerates, and every node's +d.height Int64
// payload must agree with the subtree it names — including nodes a
// pre-AVL fold never stamped, whose heights mapNodeHeight derives once
// and caches.
#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <numeric>
#include <optional>
#include <random>
#include <string>
#include <utility>
#include <vector>

#include "common/xanadu/vortex/vortex_core.hpp"
#include "common/xanadu/vortex/vortex_stdlib.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"
#include "common/xanadu/zigzag/dim_vector.hpp"
#include "common/xanadu/zigzag/manifold.hpp"

namespace {

using namespace xanadu;
using namespace zigzag::vortex;
using zigzag::ArenaManifold;
using zigzag::CellRef;
using zigzag::DimVector;
using zigzag::noCell;

struct StdHarness {
  ArenaManifold arena;
  VortexCore core{arena};
  VortexVM vm{core};
  VortexStdLib stdlib{core, vm};
};

/// One node's contribution to the whole-tree audit: computed height,
/// node count, and the two invariants a broken rotation or stale height
/// payload would violate.
struct TreeAudit {
  std::int64_t height{0};
  std::size_t nodes{0};
  bool balanced{true};
  bool heightsStored{true};
};

/// Recursive post-order walk of the d.left/d.right tree off the map's
/// d.grab root. Heights are read back through the same +d.height link
/// mapSetNodeHeight writes, so a mismatch here means the stored payload
/// drifted from the structure it claims to describe.
TreeAudit auditNode(StdHarness &h, CellRef node) {
  if (node == noCell) return {};
  const auto child = [&](const bool left) -> CellRef {
    return h.arena
        .linked(node,
                left ? h.core.findOrMintDimension("d.left")
                     : h.core.findOrMintDimension("d.right"),
                DimVector::POS)
        .value_or(noCell);
  };
  const TreeAudit l = auditNode(h, child(true));
  const TreeAudit r = auditNode(h, child(false));
  const std::int64_t bf =
      static_cast<std::int64_t>(r.height) - static_cast<std::int64_t>(l.height);
  const auto storedCell = h.arena.linked(
      node, h.core.findOrMintDimension("d.height"), DimVector::POS);
  TreeAudit out;
  out.height        = 1 + std::max(l.height, r.height);
  out.nodes         = 1 + l.nodes + r.nodes;
  out.balanced      = l.balanced && r.balanced && bf >= -1 && bf <= 1;
  out.heightsStored = l.heightsStored && r.heightsStored &&
                      storedCell.has_value() &&
                      h.arena.asInt64(*storedCell).value_or(-1) == out.height;
  return out;
}

TreeAudit auditMap(StdHarness &h, CellRef map) {
  const auto root = h.arena.linked(map, h.core.dims().grab, DimVector::POS);
  return auditNode(h, root.value_or(noCell));
}

/// Every key payload along the d.step thread, in order — the rank a
/// rotation must never disturb.
std::vector<std::int64_t> stepKeys(StdHarness &h, CellRef map) {
  std::vector<std::int64_t> keys;
  for (auto node = h.arena.linked(map, h.core.dims().step, DimVector::POS);
       node && h.arena.contains(*node);
       node = h.arena.linked(*node, h.core.dims().step, DimVector::POS)) {
    if (const auto rendered = h.core.render(*node)) {
      if (const auto *i = std::get_if<std::int64_t>(&*rendered)) {
        keys.push_back(*i);
      }
    }
  }
  return keys;
}

void expectAllPresent(StdHarness &h, CellRef map,
                      const std::vector<std::int64_t> &keys) {
  for (const auto k : keys) {
    const auto got =
        h.stdlib.mapGet(map, CellValue(static_cast<std::int64_t>(k)));
    ASSERT_TRUE(got.has_value()) << "missing key " << k;
    const auto *i = std::get_if<std::int64_t>(&*got);
    ASSERT_NE(i, nullptr);
    EXPECT_EQ(*i, k * 10) << "wrong value for key " << k;
  }
}

void insertKeys(StdHarness &h, CellRef map,
                const std::vector<std::int64_t> &keys) {
  for (const auto k : keys) {
    ASSERT_TRUE(h.stdlib.mapSet(map, CellValue(static_cast<std::int64_t>(k)),
                                CellValue(static_cast<std::int64_t>(k * 10))));
  }
}

TEST(VagentMapAvlTest, SortedInsertRotatesAndStaysBalanced) {
  StdHarness h;
  const CellRef map = h.stdlib.createMap();
  ASSERT_NE(map, noCell);

  // Ascending insertion is the degenerate case a plain BST cannot
  // survive: without rotations this tree is a 128-node chain.
  std::vector<std::int64_t> keys(128);
  std::iota(keys.begin(), keys.end(), 0);
  insertKeys(h, map, keys);

  const TreeAudit audit = auditMap(h, map);
  EXPECT_TRUE(audit.balanced) << "sorted insert left an unbalanced tree";
  EXPECT_TRUE(audit.heightsStored) << "a +d.height payload drifted";
  EXPECT_EQ(audit.nodes, keys.size());
  // AVL height bound: ~1.44*log2(128) ≈ 11; a chain would read 128.
  EXPECT_LE(audit.height, 12) << "tree is effectively unbalanced";

  const auto sorted = stepKeys(h, map);
  EXPECT_EQ(sorted, keys) << "d.step rank must stay sorted through rotations";
  expectAllPresent(h, map, keys);
}

TEST(VagentMapAvlTest, DescendingAndShuffledInsertsStayBalanced) {
  StdHarness h;
  const CellRef map = h.stdlib.createMap();
  ASSERT_NE(map, noCell);

  std::vector<std::int64_t> keys(200);
  std::iota(keys.begin(), keys.end(), 0);
  // Reverse-sorted then a seeded shuffle: both extremes plus the
  // interleaved case exercise left, right, and double rotations.
  std::vector<std::int64_t> order = keys;
  std::reverse(order.begin(), order.end());
  insertKeys(h, map, order);
  EXPECT_TRUE(auditMap(h, map).balanced);

  StdHarness h2;
  const CellRef map2 = h2.stdlib.createMap();
  ASSERT_NE(map2, noCell);
  std::mt19937_64 rng(0x5eed);
  std::shuffle(keys.begin(), keys.end(), rng);
  insertKeys(h2, map2, keys);

  const TreeAudit audit = auditMap(h2, map2);
  EXPECT_TRUE(audit.balanced);
  EXPECT_TRUE(audit.heightsStored);
  EXPECT_EQ(audit.nodes, keys.size());
  EXPECT_LE(audit.height, 15);

  auto got = stepKeys(h2, map2);
  std::sort(got.begin(), got.end());
  auto want = keys;
  std::sort(want.begin(), want.end());
  EXPECT_EQ(got, want);
  expectAllPresent(h2, map2, keys);
}

TEST(VagentMapAvlTest, UpdatesAndMixedKeyKindsKeepInvariants) {
  StdHarness h;
  const CellRef map = h.stdlib.createMap();
  ASSERT_NE(map, noCell);

  // String and int keys share the same tree; compareCellValues orders
  // across kinds deterministically, so the audit only needs balance.
  for (std::int64_t i = 0; i < 64; ++i) {
    ASSERT_TRUE(h.stdlib.mapSet(
        map, CellValue(std::string("k") + std::to_string(i % 7)),
        CellValue(static_cast<std::int64_t>(i))));
    ASSERT_TRUE(
        h.stdlib.mapSet(map, CellValue(static_cast<std::int64_t>(i)),
                        CellValue(std::string("v") + std::to_string(i))));
  }
  // Overwrite every int key — the update path must not disturb shape.
  for (std::int64_t i = 0; i < 64; ++i) {
    ASSERT_TRUE(
        h.stdlib.mapSet(map, CellValue(static_cast<std::int64_t>(i)),
                        CellValue(std::string("w") + std::to_string(i))));
  }
  const TreeAudit audit = auditMap(h, map);
  EXPECT_TRUE(audit.balanced);
  EXPECT_TRUE(audit.heightsStored);
  EXPECT_EQ(audit.nodes, 71U); // 7 string keys + 64 int keys

  const auto got =
      h.stdlib.mapGet(map, CellValue(static_cast<std::int64_t>(42)));
  ASSERT_TRUE(got.has_value());
  EXPECT_EQ(std::get<std::string>(*got), "w42");
}

TEST(VagentMapAvlTest, LegacyNodesDeriveAndCacheHeights) {
  StdHarness h;
  const CellRef map = h.stdlib.createMap();
  ASSERT_NE(map, noCell);

  std::vector<std::int64_t> keys(48);
  std::iota(keys.begin(), keys.end(), 0);
  insertKeys(h, map, keys);
  ASSERT_TRUE(auditMap(h, map).balanced);

  // Simulate a pre-AVL fold: strip every node's +d.height payload so the
  // next insert must derive heights from structure alone.
  const auto hdim = h.core.findOrMintDimension("d.height");
  ASSERT_NE(hdim, noCell);
  for (auto node = h.arena.linked(map, h.core.dims().step, DimVector::POS);
       node && h.arena.contains(*node);
       node = h.arena.linked(*node, h.core.dims().step, DimVector::POS)) {
    zigzag::expectWritten(h.arena.unlink(*node, hdim, DimVector::POS));
  }
  // The cached heights are gone with the links; insert into the middle
  // to force mapNodeHeight's derivation walk over untouched subtrees.
  ASSERT_TRUE(h.stdlib.mapSet(map, CellValue(static_cast<std::int64_t>(-1)),
                              CellValue(static_cast<std::int64_t>(-10))));
  ASSERT_TRUE(h.stdlib.mapSet(map, CellValue(static_cast<std::int64_t>(1000)),
                              CellValue(static_cast<std::int64_t>(10000))));

  const TreeAudit audit = auditMap(h, map);
  EXPECT_TRUE(audit.balanced) << "legacy-height derivation broke balance";
  EXPECT_TRUE(audit.heightsStored)
      << "derived heights were not re-stamped on every node";
  EXPECT_EQ(audit.nodes, keys.size() + 2);
  expectAllPresent(h, map, keys);
}

TEST(VagentMapAvlTest, SingleAndDoubleRotationsBothOccur) {
  // A targeted sequence forces a left-right double rotation: insert
  // 30, 10, 20, 40, 50, 25 — the classic LR case under ascending bias.
  StdHarness h;
  const CellRef map = h.stdlib.createMap();
  ASSERT_NE(map, noCell);
  for (const auto k : {30, 10, 20, 40, 50, 25, 5, 15, 35, 45}) {
    ASSERT_TRUE(h.stdlib.mapSet(map, CellValue(static_cast<std::int64_t>(k)),
                                CellValue(static_cast<std::int64_t>(k))));
  }
  const TreeAudit audit = auditMap(h, map);
  EXPECT_TRUE(audit.balanced);
  EXPECT_TRUE(audit.heightsStored);
  EXPECT_EQ(audit.nodes, 10U);
  const auto got = stepKeys(h, map);
  const std::vector<std::int64_t> want{5, 10, 15, 20, 25, 30, 35, 40, 45, 50};
  EXPECT_EQ(got, want);
}

} // namespace
