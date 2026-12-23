/**
 * @file store_ancestry_test.cpp
 * @brief The two per-write chain walks OAF-30 removed (design/projects/
 *        promote-spike.md): the context-reachability check in Store::putOp
 *        and Store::activeXanadocOnBranch. Both old walks are kept here as
 *        oracles, written against the store's public spool and birth tables,
 *        so each new answer is checked against what the walk would say.
 */
#include <gtest/gtest.h>

#include <cstdint>
#include <limits>
#include <optional>
#include <random>
#include <stdexcept>
#include <string>
#include <vector>

#include "../support/scratch_dir.hpp"
#include "common/xanadu/compact_op.hpp"
#include "common/xanadu/enfilade/chronofilade.hpp"
#include "common/xanadu/microversion.hpp"
#include "common/xanadu/store.hpp"

namespace {

using xanadu::CompactOpNode;
using xanadu::MicroversionId;
using xanadu::OpKind;
using xanadu::Store;
using xanadu::StructureKind;
using xanadu::StructureVerb;
using xanadu::enfilade::Chronofilade;

/// Chronofilade::MaxLiftingPower hops are 2^18; a jump this long or longer
/// lost its high bits before OAF-30.
constexpr std::uint32_t kLiftLimit = std::uint32_t{1}
                                     << Chronofilade::MaxLiftingPower;

/// The loop Store::putOp ran before OAF-30, word for word apart from reading
/// the spool through its public accessor: is @p context on the ancestral path
/// of @p parent? (Both are spool indices; the future-context refusal is a
/// separate check that comes first.)
[[nodiscard]] bool oracleReachable(const Store &store, std::uint32_t context,
                                   std::uint32_t parent) {
  for (auto curr = parent; curr != 0 && curr >= context;) {
    if (curr == context) return true;
    const CompactOpNode *const node = store.segmentedOps().get(curr);
    if (nullptr == node) break;
    curr = node->parentIndex;
  }
  return false;
}

/// The walk Store::activeXanadocOnBranch ran before OAF-30.
[[nodiscard]] std::optional<std::uint32_t>
oracleActiveXanadoc(const Store &store, const MicroversionId &parent) {
  auto current = store.segmentedOps().indexOf(parent);
  while (current && *current != 0) {
    const auto index = *current;
    if (const auto birth = store.editedBirthOf(index)) {
      const auto *const node = store.segmentedOps().get(*birth);
      if (node && node->kind == OpKind::Structure &&
          xanadu::structureVerbOf(node->flags) == StructureVerb::Make &&
          xanadu::structureKindOf(node->flags) == StructureKind::Xanadoc)
        return birth;
    }
    const auto *const node = store.segmentedOps().get(index);
    if (!node || node->parentIndex >= index) break;
    current = node->parentIndex;
  }
  return std::nullopt;
}

/// File a cell under @p parent naming @p context; the state it made, or the
/// text of the refusal.
struct Attempt {
  std::optional<MicroversionId> made;
  std::string refusal;
};

[[nodiscard]] Attempt tryMakeCell(Store &store, const MicroversionId &parent,
                                  const MicroversionId &context) {
  try {
    return {.made = store.makeCell(parent, "x", context), .refusal = {}};
  } catch (const std::invalid_argument &e) {
    return {.made = std::nullopt, .refusal = e.what()};
  }
}

[[nodiscard]] std::string refusalOf(Store &store, const MicroversionId &parent,
                                    const MicroversionId &context) {
  return tryMakeCell(store, parent, context).refusal;
}

[[nodiscard]] std::string notOnPath(std::uint32_t context,
                                    std::uint32_t parent) {
  return "context operation " + std::to_string(context) +
         " is not on active ancestral path of parent " + std::to_string(parent);
}

[[nodiscard]] std::string inTheFuture(std::uint32_t context,
                                      std::uint32_t parent) {
  return "context operation " + std::to_string(context) +
         " is in the future relative to parent " + std::to_string(parent);
}

/// A chain deeper than the lifting table's longest hop, built once: operation
/// `i` has depth `i`, so `at[i]` is both. A side branch leaves the chain after
/// operation kBranchPoint. Every operation is a cell birth, which a context
/// may name.
class DeepChain : public ::testing::Test {
protected:
  static constexpr std::uint32_t kDepth       = 300'000;
  static constexpr std::uint32_t kBranchPoint = 5;
  static constexpr std::uint32_t kSideLength  = 3;

  static void SetUpTestSuite() {
    store_ = new Store();
    at_.assign(1, MicroversionId{});
    for (std::uint32_t i = 1; i <= kDepth; ++i)
      at_.push_back(
          store_->makeScalarCell(at_.back(), std::int64_t{i % 1000}, {}));
    auto side = at_[kBranchPoint];
    for (std::uint32_t i = 0; i < kSideLength; ++i)
      side = store_->makeScalarCell(side, std::int64_t{i}, {});
    sideTip_ = side;
  }
  static void TearDownTestSuite() {
    delete store_;
    store_ = nullptr;
    at_.clear();
  }

  [[nodiscard]] static std::uint32_t indexOf(const MicroversionId &id) {
    return store_->segmentedOps().indexOf(id).value();
  }

  static inline Store *store_ = nullptr;
  static inline std::vector<MicroversionId> at_;
  static inline MicroversionId sideTip_;
};

TEST_F(DeepChain, DepthsMatchTheChain) {
  const auto *const chrono = store_->chronofilade();
  ASSERT_NE(chrono, nullptr);
  ASSERT_GT(kDepth, kLiftLimit + 1);
  // The tests below name operations by index; the chain is built so that
  // operation i is the i-th one filed.
  ASSERT_EQ(indexOf(at_[kDepth]), kDepth);
  EXPECT_EQ(chrono->depth(indexOf(at_[kDepth])),
            std::optional<std::uint32_t>{kDepth});
  EXPECT_EQ(chrono->depth(indexOf(sideTip_)),
            std::optional<std::uint32_t>{kBranchPoint + kSideLength});
}

TEST_F(DeepChain, JumpAncestorIsRightPastTheLiftingLimit) {
  const auto *const chrono = store_->chronofilade();
  const auto tip           = indexOf(at_[kDepth]);
  // The six step counts the spike measured, plus both sides of the limit.
  for (const std::uint32_t steps :
       {0U, 1U, 1'000U, 131'072U, kLiftLimit - 1, kLiftLimit, kLiftLimit + 1,
        280'000U, 299'000U, kDepth - 1}) {
    EXPECT_EQ(chrono->jumpAncestor(tip, steps),
              std::optional<std::uint32_t>{tip - steps})
        << "steps " << steps;
  }
  // Exactly the depth lands on State 0; more than the depth stays there.
  EXPECT_EQ(chrono->jumpAncestor(tip, kDepth), std::optional<std::uint32_t>{0});
  EXPECT_EQ(chrono->jumpAncestor(tip, kDepth + 1),
            std::optional<std::uint32_t>{0});
  EXPECT_EQ(
      chrono->jumpAncestor(tip, std::numeric_limits<std::uint32_t>::max()),
      std::optional<std::uint32_t>{0});
  EXPECT_FALSE(chrono->jumpAncestor(tip + 1000, 1));
}

TEST_F(DeepChain, IsAncestorOrSelfAtDepth) {
  const auto *const chrono = store_->chronofilade();
  const auto tip           = indexOf(at_[kDepth]);
  const auto side          = indexOf(sideTip_);
  EXPECT_EQ(chrono->isAncestorOrSelf(tip, tip), std::optional{true});
  EXPECT_EQ(chrono->isAncestorOrSelf(0, tip), std::optional{true});
  EXPECT_EQ(chrono->isAncestorOrSelf(1, tip), std::optional{true});
  for (const std::uint32_t steps :
       {1U, kLiftLimit - 1, kLiftLimit, kLiftLimit + 1}) {
    EXPECT_EQ(chrono->isAncestorOrSelf(tip - steps, tip), std::optional{true})
        << "steps " << steps;
    // The same operation one hop further up, or one hop down, is wrong.
    EXPECT_EQ(chrono->isAncestorOrSelf(tip, tip - steps), std::optional{false});
  }
  // The side branch shares the chain only up to its branch point.
  EXPECT_EQ(chrono->isAncestorOrSelf(kBranchPoint, side), std::optional{true});
  EXPECT_EQ(chrono->isAncestorOrSelf(kBranchPoint + 1, side),
            std::optional{false});
  EXPECT_EQ(chrono->isAncestorOrSelf(side, tip), std::optional{false});
  // No recorded depth: cannot say, which is not "no".
  EXPECT_EQ(chrono->isAncestorOrSelf(tip + 1000, tip), std::nullopt);
  EXPECT_EQ(chrono->isAncestorOrSelf(tip, tip + 1000), std::nullopt);
}

TEST_F(DeepChain, LowestCommonAncestorBeyondTheLiftingLimit) {
  const auto *const chrono = store_->chronofilade();
  const auto tip           = indexOf(at_[kDepth]);
  const auto side          = indexOf(sideTip_);
  // 299,995 hops from the tip to the branch point: past 2^18.
  EXPECT_EQ(chrono->lowestCommonAncestor(tip, side),
            std::optional<std::uint32_t>{kBranchPoint});
  EXPECT_EQ(chrono->lowestCommonAncestor(side, tip),
            std::optional<std::uint32_t>{kBranchPoint});
  EXPECT_EQ(chrono->lowestCommonAncestor(tip, tip - kLiftLimit - 1),
            std::optional<std::uint32_t>{tip - kLiftLimit - 1});
}

TEST_F(DeepChain, ContextsAtTheLiftingLimitAreAccepted) {
  const auto parent = at_[kDepth];
  // Context depth 1, and 2^18-1, 2^18 and 2^18+1 hops up from the tip.
  for (const std::uint32_t context :
       {1U, kDepth - (kLiftLimit - 1), kDepth - kLiftLimit,
        kDepth - (kLiftLimit + 1), kDepth - 1, kDepth}) {
    ASSERT_TRUE(oracleReachable(*store_, context, kDepth));
    EXPECT_EQ(refusalOf(*store_, parent, at_[context]), "")
        << "context depth " << context;
  }
}

TEST_F(DeepChain, ContextsOffThePathAreRefusedAtDepth) {
  const auto side = indexOf(sideTip_);
  // The side branch leaves the chain after operation kBranchPoint, so the
  // chain's later operations are earlier in the spool but not on its path.
  for (const std::uint32_t context :
       {kBranchPoint + 1, kLiftLimit - 1, kLiftLimit, kLiftLimit + 1, kDepth}) {
    ASSERT_FALSE(oracleReachable(*store_, context, side));
    EXPECT_EQ(refusalOf(*store_, sideTip_, at_[context]),
              notOnPath(context, side))
        << "context " << context;
  }
  // The branch point itself is on the side branch's path.
  EXPECT_TRUE(oracleReachable(*store_, kBranchPoint, side));
  EXPECT_EQ(refusalOf(*store_, sideTip_, at_[kBranchPoint]), "");
}

TEST_F(DeepChain, ContextsInTheFutureAreRefusedAtDepth) {
  for (const std::uint32_t parent : {kLiftLimit, kLiftLimit + 1, kDepth - 10}) {
    const auto context = kDepth;
    EXPECT_EQ(refusalOf(*store_, at_[parent], at_[context]),
              inTheFuture(context, parent));
    EXPECT_EQ(refusalOf(*store_, at_[parent], at_[parent + 1]),
              inTheFuture(parent + 1, parent));
  }
}

/// Every (context, parent) pair of a randomly branched history gets the same
/// verdict from the store as from the old loop: accepted exactly when the
/// context is the parent or an ancestor, refused with the old message
/// otherwise.
TEST(StoreAncestryParity, RandomlyBranchedHistory) {
  Store store;
  std::mt19937 rng(20261214);
  std::vector<MicroversionId> ids{MicroversionId{}};
  std::size_t accepted = 0;
  std::size_t futures  = 0;
  std::size_t offPath  = 0;
  for (int attempt = 0; attempt < 6000; ++attempt) {
    // Recent states are favoured so chains grow, early ones so branches form.
    const auto pick = [&] {
      const auto n = ids.size();
      return rng() % 3 == 0 ? rng() % n
                            : n - 1 - rng() % std::min<std::size_t>(n, 8);
    };
    const auto parent  = ids[pick()];
    const auto context = ids[pick()];
    if (context.isZero()) {
      ids.push_back(store.makeScalarCell(parent, std::int64_t{attempt}, {}));
      ++accepted;
      continue;
    }
    const auto parentIdx  = store.segmentedOps().indexOf(parent).value();
    const auto contextIdx = store.segmentedOps().indexOf(context).value();
    const auto tried      = tryMakeCell(store, parent, context);
    const auto &problem   = tried.refusal;
    if (contextIdx > parentIdx) {
      EXPECT_EQ(problem, inTheFuture(contextIdx, parentIdx));
      ++futures;
    } else if (oracleReachable(store, contextIdx, parentIdx)) {
      EXPECT_EQ(problem, "")
          << "context " << contextIdx << " parent " << parentIdx;
      ++accepted;
      ASSERT_TRUE(tried.made.has_value());
      ids.push_back(*tried.made);
    } else {
      EXPECT_EQ(problem, notOnPath(contextIdx, parentIdx));
      ++offPath;
    }
  }
  // The history must exercise all three outcomes, or the parity proves little.
  EXPECT_GT(accepted, 500U);
  EXPECT_GT(futures, 50U);
  EXPECT_GT(offPath, 50U);
}

/// Build a history with Xanadocs born at several depths and on several
/// branches, with cell edits inside them and root text beside them.
struct XanadocHistory {
  Store store;
  std::vector<MicroversionId> states;

  void build() {
    auto current = store.insert(MicroversionId{}, 0, "root ", MicroversionId{});
    states.push_back(current);
    const auto grow = [&](const int count) {
      for (int i = 0; i < count; ++i) {
        current = store.insert(current, 0, "t");
        states.push_back(current);
      }
    };
    grow(10);
    const auto firstDoc = store.makeXanadoc(current, "first");
    states.push_back(firstDoc);
    current = firstDoc;
    grow(70); // crosses two checkpoints inside the first Xanadoc
    const auto cellIn = store.makeCell(current, "inside", firstDoc);
    states.push_back(cellIn);
    current = cellIn;
    grow(5);
    // A branch from before the first Xanadoc: it must not see it.
    auto branch = store.insert(states[5], 0, "b", MicroversionId{});
    states.push_back(branch);
    const auto secondDoc = store.makeXanadoc(branch, "second");
    states.push_back(secondDoc);
    branch = secondDoc;
    for (int i = 0; i < 40; ++i) {
      branch = store.insert(branch, 0, "s");
      states.push_back(branch);
    }
    // A branch from inside the first Xanadoc that opens a nested one.
    const auto nested = store.makeXanadoc(states[40], "nested");
    states.push_back(nested);
    auto deep = nested;
    for (int i = 0; i < 40; ++i) {
      deep = store.insert(deep, 0, "n");
      states.push_back(deep);
    }
  }
};

void expectMemoMatchesWalk(const Store &store,
                           const std::vector<MicroversionId> &states,
                           const std::string &label) {
  std::size_t withDoc = 0;
  for (const auto &id : states) {
    const auto walked = oracleActiveXanadoc(store, id);
    EXPECT_EQ(store.activeXanadocOnBranch(id), walked)
        << label << " at " << id.str();
    if (walked) ++withDoc;
  }
  EXPECT_GT(withDoc, 100U) << "the history must put Xanadocs on the path";
  EXPECT_EQ(store.activeXanadocOnBranch(MicroversionId{}), std::nullopt);
}

TEST(StoreXanadocMemo, EqualsTheWalkAfterEveryWrite) {
  XanadocHistory h;
  h.build();
  expectMemoMatchesWalk(h.store, h.states, "built");
  // The checkpoints keyed by the memo replay the right operations.
  for (std::size_t i = 0; i < h.states.size(); i += 7)
    EXPECT_TRUE(h.store.verifyAgainstFullRebuild(h.states[i])) << i;
}

TEST(StoreXanadocMemo, EqualsTheWalkAfterAReload) {
  XanadocHistory h;
  h.build();
  const auto dir = test_support::scratchDir("xanadoc-memo");
  h.store.save(dir.string());

  Store reloaded;
  reloaded.load(dir.string());
  ASSERT_EQ(reloaded.segmentedOps().size(), h.store.segmentedOps().size());
  expectMemoMatchesWalk(reloaded, h.states, "reloaded");
  for (const auto &id : h.states)
    EXPECT_EQ(reloaded.activeXanadocOnBranch(id),
              h.store.activeXanadocOnBranch(id))
        << id.str();

  // A write after the reload extends the memo from the loaded one.
  auto next = reloaded.insert(h.states.back(), 0, "after");
  auto more = h.states;
  more.push_back(next);
  next = reloaded.makeXanadoc(next, "late");
  more.push_back(next);
  next = reloaded.insert(next, 0, "late text");
  more.push_back(next);
  expectMemoMatchesWalk(reloaded, more, "reloaded and extended");
  EXPECT_TRUE(reloaded.verifyAgainstFullRebuild(next));
}

} // namespace
