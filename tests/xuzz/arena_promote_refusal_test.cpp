/**
 * @file arena_promote_refusal_test.cpp
 * @brief promote() says why it wrote nothing: each PromoteReason, with the cell
 *        that refused, and F4's shadowed-home case.
 */
#include <gtest/gtest.h>

#include <array>
#include <queue>
#include <unordered_set>

#include "common/xanadu/foreign_op_handle.hpp"
#include "common/xanadu/store.hpp"
#include "common/xanadu/vortex/vortex_core.hpp"
#include "common/xanadu/vortex/vortex_stdlib.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"

namespace {

using zigzag::ArenaManifold;
using zigzag::CellRef;
using zigzag::DimVector;
using zigzag::PromoteReason;

CellRef makeHandle(ArenaManifold &arena, const CellRef target) {
  const CellRef handle = arena.makeCell();
  EXPECT_TRUE(arena.setValueBits(handle, xanadu::ValueKind::OpHandle, target));
  return handle;
}

TEST(ArenaPromoteRefusalTest, ARootThatIsNotACellNamesTheRoot) {
  xanadu::Store store;
  ArenaManifold arena;
  const auto refused = zigzag::promote(store, {}, arena, CellRef{7});
  ASSERT_FALSE(refused);
  EXPECT_EQ(refused.error().reason, PromoteReason::RootNotInArena);
  EXPECT_EQ(refused.error().cell, CellRef{7});
  EXPECT_EQ(store.opCount(), 0U);
}

TEST(ArenaPromoteRefusalTest, AWalkOverTheBudgetNamesTheCellItStoppedAt) {
  xanadu::Store store;
  ArenaManifold arena;
  const CellRef dim  = arena.makeCell("d.chain");
  const CellRef head = arena.makeCell("head");
  CellRef tail       = head;
  for (int i = 0; i < 4; ++i) {
    const CellRef next = arena.makeCell("link");
    ASSERT_TRUE(arena.link(tail, dim, DimVector::POS, next));
    tail = next;
  }
  const auto refused = zigzag::promote(store, {}, arena, head,
                                       zigzag::PromotionBudget{.maxOps = 2});
  ASSERT_FALSE(refused);
  EXPECT_EQ(refused.error().reason, PromoteReason::BudgetExceeded);
  EXPECT_TRUE(refused.error().cell);
  EXPECT_EQ(store.opCount(), 0U);
}

TEST(ArenaPromoteRefusalTest, AVouchedCellThatIsNoReferenceNamesTheCell) {
  xanadu::Store store;
  ArenaManifold arena;
  const CellRef plain = arena.makeCell("not a reference");
  const std::array<CellRef, 1> vouched{plain};
  const auto refused =
      zigzag::promote(store, {}, arena, plain,
                      zigzag::PromotionBudget{.relocatedHandles = vouched});
  ASSERT_FALSE(refused);
  EXPECT_EQ(refused.error().reason, PromoteReason::HandleWithoutTarget);
  EXPECT_EQ(refused.error().cell, plain);
}

TEST(ArenaPromoteRefusalTest, AVouchedReferenceToNoCellNamesBothCells) {
  xanadu::Store store;
  ArenaManifold arena;
  const CellRef handle = makeHandle(arena, CellRef{4242});
  const std::array<CellRef, 1> vouched{handle};
  const auto refused =
      zigzag::promote(store, {}, arena, handle,
                      zigzag::PromotionBudget{.relocatedHandles = vouched});
  ASSERT_FALSE(refused);
  EXPECT_EQ(refused.error().reason, PromoteReason::RootNotInArena);
  EXPECT_EQ(refused.error().cell, handle);
  EXPECT_EQ(refused.error().target, CellRef{4242});
}

TEST(ArenaPromoteRefusalTest, AReferenceNobodyVouchedForNamesTheReference) {
  xanadu::Store store;
  ArenaManifold arena;
  const CellRef target = arena.makeCell("named");
  const CellRef handle = makeHandle(arena, target);
  const auto refused   = zigzag::promote(store, {}, arena, handle);
  ASSERT_FALSE(refused);
  EXPECT_EQ(refused.error().reason, PromoteReason::UnvouchedReference);
  EXPECT_EQ(refused.error().cell, handle);
  EXPECT_EQ(refused.error().target, target);
  EXPECT_EQ(store.opCount(), 0U);
  EXPECT_NE(zigzag::toString(refused.error()).find("relocatedHandles"),
            std::string::npos);
}

TEST(ArenaPromoteRefusalTest, AVouchedReferenceUsedAsADimensionIsNotWalked) {
  xanadu::Store store;
  ArenaManifold arena;
  const CellRef from   = arena.makeCell("from");
  const CellRef to     = arena.makeCell("to");
  const CellRef target = arena.makeCell("named");
  const CellRef handle = makeHandle(arena, target);
  // A dimension is named by its cell and is not expanded, so what the
  // reference names is never reached.
  ASSERT_TRUE(arena.link(from, handle, DimVector::POS, to));
  const std::array<CellRef, 1> vouched{handle};
  const auto refused =
      zigzag::promote(store, {}, arena, from,
                      zigzag::PromotionBudget{.relocatedHandles = vouched});
  ASSERT_FALSE(refused);
  EXPECT_EQ(refused.error().reason, PromoteReason::ReferenceTargetOutsideWalk);
  EXPECT_EQ(refused.error().cell, handle);
  EXPECT_EQ(refused.error().target, target);
}

TEST(ArenaPromoteRefusalTest, AReferenceToAStoredCellTheDestinationLacks) {
  xanadu::Store source;
  const auto genesis = source.sliceGenesis({});
  const auto version = source.makeCell(genesis, std::string_view{"stored"});
  const auto stored  = source.cellRefOf(version).value();
  const auto base    = source.rebuildManifold(version);
  ArenaManifold arena(&base, source);
  const CellRef handle = makeHandle(arena, stored);
  xanadu::Store elsewhere;
  const std::array<CellRef, 1> vouched{handle};
  const auto refused =
      zigzag::promote(elsewhere, {}, arena, handle,
                      zigzag::PromotionBudget{.relocatedHandles = vouched});
  ASSERT_FALSE(refused);
  EXPECT_EQ(refused.error().reason, PromoteReason::TargetNotInDestination);
  EXPECT_EQ(refused.error().cell, handle);
  EXPECT_EQ(refused.error().target, stored);
  EXPECT_EQ(elsewhere.opCount(), 0U);
}

TEST(ArenaPromoteRefusalTest, AForeignReferenceWithNoAddressNamesTheCell) {
  xanadu::Store store;
  ArenaManifold arena;
  const CellRef handle = arena.makeCell("not an address");
  ASSERT_TRUE(
      arena.setValueBits(handle, xanadu::ValueKind::ForeignOpHandle, 0));
  const auto refused = zigzag::promote(store, {}, arena, handle);
  ASSERT_FALSE(refused);
  EXPECT_EQ(refused.error().reason, PromoteReason::ForeignTargetUnnameable);
  EXPECT_EQ(refused.error().cell, handle);
}

TEST(ArenaPromoteRefusalTest, ABaseFromAnotherStoreRefusesShadowCommits) {
  xanadu::Store base;
  const auto genesis = base.sliceGenesis({});
  const auto version = base.makeCell(genesis, std::string_view{"base"});
  const auto folded  = base.rebuildManifold(version);
  ArenaManifold arena(&folded, base);
  const CellRef fresh = arena.makeCell("fresh");
  xanadu::Store destination;
  const auto policy = [](const CellRef) {
    return zigzag::ShadowCommit::Additive;
  };
  zigzag::PromotionBudget budget;
  budget.commitShadowed = policy;
  const auto refused = zigzag::promote(destination, {}, arena, fresh, budget);
  ASSERT_FALSE(refused);
  EXPECT_EQ(refused.error().reason, PromoteReason::BaseStoreMismatch);
  EXPECT_EQ(destination.opCount(), 0U);
}

// F4: an answer linked from home, in an arena that holds VortexStdLib. The link
// shadows home, so the walk reaches the stdlib's ephemeral reference cells,
// which relocatedHandles does not vouch for. The refusal names one of them.
TEST(ArenaPromoteRefusalTest, ShadowedHomeNamesAStdlibCellNotTheAnswer) {
  xanadu::Store store;
  const auto genesis = store.sliceGenesis({});
  const auto head    = store.makeCell(genesis, std::string_view{"payload"});
  const auto base    = store.rebuildManifold(head);
  ArenaManifold arena(&base, store);
  zigzag::vortex::VortexCore core(arena);
  zigzag::vortex::VortexVM vm(core);
  zigzag::vortex::VortexStdLib lib(core, vm);

  const CellRef gamma = arena.makeCell("the answer's subject");
  const auto answer   = arena.makeReference(gamma);
  const CellRef dim   = arena.makeCell("d.test");
  ASSERT_TRUE(answer);
  ASSERT_TRUE(arena.link(core.home(), dim, DimVector::POS, *answer));
  const std::array<CellRef, 1> vouched{*answer};
  const auto refused =
      zigzag::promote(store, head, arena, *answer,
                      zigzag::PromotionBudget{.relocatedHandles = vouched},
                      std::array<CellRef, 1>{gamma});
  ASSERT_FALSE(refused);
  ASSERT_EQ(refused.error().reason, PromoteReason::UnvouchedReference);
  ASSERT_TRUE(refused.error().cell);
  const CellRef offender = *refused.error().cell;
  EXPECT_NE(offender, *answer);
  EXPECT_TRUE(zigzag::isEphemeral(offender));

  // The offender hangs off the d.stdlib rank, not off the answer.
  const auto stdlibRoot =
      arena.linked(core.home(), core.dims().stdlib, DimVector::POS);
  ASSERT_TRUE(stdlibRoot);
  std::unordered_set<CellRef> reached{*stdlibRoot};
  std::queue<CellRef> frontier;
  frontier.push(*stdlibRoot);
  while (!frontier.empty()) {
    const CellRef at = frontier.front();
    frontier.pop();
    for (const auto &edge : arena.dimensionsOf(at))
      for (const CellRef next : {edge.pos, edge.neg})
        if (next != zigzag::noCell && reached.insert(next).second)
          frontier.push(next);
  }
  EXPECT_TRUE(reached.contains(offender));
}

} // namespace
