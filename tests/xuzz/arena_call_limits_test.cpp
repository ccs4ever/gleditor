/**
 * @file arena_call_limits_test.cpp
 * @brief PR-19's arena half: each limit can be read and restored on its own,
 *        the cell ceiling has a production setter, and every arena budget stop
 *        names the counter that ran out (design/vortex-module-abi.md §7.8).
 */
#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <cstdint>
#include <optional>
#include <string>

#include "common/xanadu/vortex/vortex_core.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"
#include "common/xanadu/zigzag/budget_exhausted.hpp"

namespace {

using zigzag::ArenaManifold;
using zigzag::BudgetDimension;
using zigzag::BudgetExhausted;

/// The dimension @p action's BudgetExhausted names; nullopt when it throws
/// none, and a test failure when it throws something else.
template <class Action>
std::optional<std::optional<BudgetDimension>> stopOf(Action &&action) {
  try {
    action();
  } catch (const BudgetExhausted &stop) {
    return stop.dimension();
  }
  return std::nullopt;
}

TEST(ArenaCallLimitsTest, ScratchLimitReadsAndRestoresUnlimited) {
  ArenaManifold arena;
  EXPECT_FALSE(arena.scratchLimit().has_value());
  const auto start = arena.scratchBytes();
  (void)arena.intern("abc");
  EXPECT_EQ(arena.scratchBytes(), start + 3);

  // A call that may add two bytes, then the parent's unlimited scratch back.
  const auto saved = arena.scratchLimit();
  arena.setScratchLimit(arena.scratchBytes() + 2);
  EXPECT_EQ(arena.scratchLimit(), arena.scratchBytes() + 2);
  EXPECT_NO_THROW((void)arena.intern("de"));
  EXPECT_EQ(stopOf([&] { (void)arena.intern("f"); }),
            std::optional{std::optional{BudgetDimension::ScratchBytes}});
  arena.setScratchLimit(saved);
  EXPECT_FALSE(arena.scratchLimit().has_value());
  EXPECT_NO_THROW((void)arena.intern("ghi"));
}

TEST(ArenaCallLimitsTest, ExemptTextCountsNowhereUntilAnUndoTakesIt) {
  ArenaManifold arena;
  (void)arena.intern("abc");
  const auto counted = arena.scratchBytes();
  const auto put     = [&](const std::string_view text) {
    const auto start = arena.scratchEnd();
    (void)arena.intern(text);
    arena.exemptScratch(start);
  };
  const auto before = arena.mark();
  put("some code");
  EXPECT_EQ(arena.scratchBytes(), counted);
  EXPECT_EQ(arena.scratchEnd(), counted + 9);

  // The limit is the program's alone, whatever code stands between its text.
  arena.setScratchLimit(arena.scratchBytes() + 4);
  EXPECT_NO_THROW((void)arena.intern("de"));
  arena.setScratchLimit(std::nullopt);
  const auto within = arena.mark();
  put("more");
  put("code");
  arena.setScratchLimit(counted + 4);
  EXPECT_NO_THROW((void)arena.intern("fg"));
  EXPECT_EQ(stopOf([&] { (void)arena.intern("h"); }),
            std::optional{std::optional{BudgetDimension::ScratchBytes}});

  // An undo gives back what the text it takes counted, and no more.
  std::ignore = arena.release(within);
  EXPECT_EQ(arena.scratchBytes(), counted + 2);
  std::ignore = arena.release(before);
  EXPECT_EQ(arena.scratchBytes(), counted);
  EXPECT_EQ(arena.scratchEnd(), counted);
  EXPECT_NO_THROW((void)arena.intern("four"));
  EXPECT_EQ(stopOf([&] { (void)arena.intern("h"); }),
            std::optional{std::optional{BudgetDimension::ScratchBytes}});

  // A part of what is exempt already changes nothing twice.
  arena.setScratchLimit(std::nullopt);
  const auto start = arena.scratchEnd();
  (void)arena.intern("inner");
  arena.exemptScratch(start + 2)->exemptScratch(start)->exemptScratch(start);
  EXPECT_EQ(arena.scratchBytes(), counted + 4);
}

TEST(ArenaCallLimitsTest, SettingOneLimitLeavesTheOthersAlone) {
  ArenaManifold arena;
  arena.setExecutionLimits(1'000'000, 50, 4096);
  arena.setCellCeiling(static_cast<std::uint32_t>(arena.cellCount() + 1))
      ->setScratchLimit(std::nullopt);
  EXPECT_EQ(arena.workRemaining(), std::optional<std::size_t>{50});
  EXPECT_EQ(arena.allocationLimit(), arena.cellCount() + 1);
  EXPECT_FALSE(arena.scratchLimit().has_value());
}

TEST(ArenaCallLimitsTest, TheCellCeilingStopIsATypedBudgetWithItsWords) {
  ArenaManifold arena;
  arena.setCellCeiling(static_cast<std::uint32_t>(arena.cellCount() + 1));
  EXPECT_NO_THROW((void)arena.makeCell("first"));
  try {
    (void)arena.makeCell("second");
    FAIL() << "expected the ceiling to refuse";
  } catch (const BudgetExhausted &stop) {
    EXPECT_EQ(stop.dimension(), BudgetDimension::Cells);
    EXPECT_THAT(stop.what(), testing::HasSubstr("cannot allocate beyond"));
    EXPECT_EQ(zigzag::vortex::faultOf(stop),
              (zigzag::vortex::FaultCause{zigzag::vortex::FaultKind::Budget,
                                          BudgetDimension::Cells}));
  }
}

TEST(ArenaCallLimitsTest, AFuelStopNamesFuel) {
  ArenaManifold arena;
  arena.setExecutionLimits(1'000'000, 0, 1'000'000);
  EXPECT_EQ(stopOf([&] { arena.consumeWork(); }),
            std::optional{std::optional{BudgetDimension::Fuel}});
}

TEST(ArenaCallLimitsTest, AnUntypedBudgetStopSaysNothingOfItsDimension) {
  const BudgetExhausted untyped("some count ran out");
  EXPECT_FALSE(untyped.dimension().has_value());
  const auto fault = zigzag::vortex::faultOf(untyped);
  ASSERT_TRUE(fault.has_value());
  EXPECT_EQ(fault->kind, zigzag::vortex::FaultKind::Budget);
  EXPECT_FALSE(fault->dimension.has_value());
}

} // namespace
