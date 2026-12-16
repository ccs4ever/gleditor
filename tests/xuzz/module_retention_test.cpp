/**
 * @file module_retention_test.cpp
 * @brief The module ABI's durable regions, call ends and collection
 *        (vortex-module-abi.md §7.14, §16.1 "Retention", "Tables").
 */
#include <gtest/gtest.h>

#include <cstdint>
#include <string>
#include <vector>

#include "../support/vortex_abi_fixture.hpp"
#include "common/xanadu/vortex/module_abi.hpp"
#include "common/xanadu/vortex/module_runtime.hpp"
#include "common/xanadu/zigzag/cell_views.hpp"
#include "vortex_frame_test_access.hpp"

namespace zigzag::vortex::abi {
namespace {

using test_support::AbiFixture;

[[nodiscard]] std::size_t cursorRank(AbiFixture &f) {
  std::size_t count = 0;
  for ([[maybe_unused]] const CellRef cursor :
       rankAfter(f.arena, f.core.home(), f.core.dims().cursors))
    ++count;
  return count;
}

[[nodiscard]] Invocation callIn(AbiFixture &f, CallScope &scope,
                                const std::string &path,
                                const std::string &symbol,
                                const std::vector<Value> &args) {
  // The fixture's callables are bound before any scope opens.
  const auto callee = f.callable(path, symbol);
  EXPECT_TRUE(callee) << (callee ? "" : callee.error().message);
  return f.context->invoke(scope, CallRequest{.callee       = *callee,
                                              .positional   = args,
                                              .named        = {},
                                              .budget       = {},
                                              .cancellation = {}});
}

TEST(ModuleRetentionTest, TheBaseRegionClosesAtCreateContext) {
  AbiFixture f;
  const auto info = f.context->retention();
  EXPECT_EQ(info.pinned, info.cells);
  EXPECT_EQ(info.cells, f.arena.cellCount());
  EXPECT_EQ(info.regions, 1U);
  EXPECT_EQ(info.collections, 0U);
  EXPECT_EQ(info.declines, 0U);
  EXPECT_FALSE(info.lastDecline);
  EXPECT_EQ(info.trigger, info.pinned + f.runtime->limits().abiReclaimCells);
  EXPECT_EQ(cursorRank(f), f.runtime->limits().abiMaxScopeDepth);
}

TEST(ModuleRetentionTest, GoalRoutinesThatLeaveCursorsStayFlat) {
  RuntimeLimits limits;
  limits.abiReclaimCells = 512;
  AbiFixture f{limits};
  const auto halt = adopt(*f.context, f.stdlib.goalHaltOp());
  ASSERT_TRUE(halt);
  const auto pinned   = f.context->retention().pinned;
  std::size_t largest = 0;
  for (int i = 0; i < 10'000; ++i) {
    auto scope = f.context->beginScope({});
    ASSERT_TRUE(scope);
    const auto before = f.arena.cellCount();
    const auto done   = callIn(
        f, *scope, "std:goal", "if",
        {Value{Reference{*halt}}, Value{Absent{}}, Value{Reference{*halt}}});
    ASSERT_TRUE(std::holds_alternative<Returned>(done.outcome)) << i;
    largest = std::max(largest, f.arena.cellCount() - before);
    ASSERT_TRUE(scope->end());
  }
  const auto info = f.context->retention();
  EXPECT_GE(info.collections, 1U);
  EXPECT_EQ(info.declines, 0U);
  EXPECT_LT(info.cells, pinned + limits.abiReclaimCells + largest +
                            (info.trigger - pinned - limits.abiReclaimCells));
  EXPECT_EQ(cursorRank(f), limits.abiMaxScopeDepth);
}

TEST(ModuleRetentionTest, AWingRoutineWithAReferenceActualStaysFlat) {
  RuntimeLimits limits;
  limits.abiReclaimCells = 512;
  AbiFixture f{limits};
  const auto pinned = f.context->retention().pinned;
  for (int i = 0; i < 10'000; ++i) {
    auto scope = f.context->beginScope({});
    ASSERT_TRUE(scope);
    // The actual is a cell of the call's scope, so the routine's input wing,
    // a base-region cell, names a cell above the floor once the call commits.
    const auto made = f.context->makeScalar(*scope, Value{std::int64_t{i}});
    ASSERT_TRUE(made);
    const auto done =
        callIn(f, *scope, "std:logic", "deref", {Value{Reference{*made}}});
    ASSERT_TRUE(std::holds_alternative<Returned>(done.outcome)) << i;
    ASSERT_TRUE(scope->end());
  }
  const auto info = f.context->retention();
  EXPECT_GE(info.collections, 1U);
  EXPECT_EQ(info.declines, 0U);
  EXPECT_LT(info.cells, pinned + 2 * limits.abiReclaimCells);
}

TEST(ModuleRetentionTest, RollbackScopesLeaveTheArenaAndTablesFlat) {
  AbiFixture f;
  const auto cells   = f.arena.cellCount();
  const auto opcodes = FrameTestAccess::opcodeKeys(f.vm).size();
  for (int i = 0; i < 10'000; ++i) {
    auto scope = f.context->beginScope({});
    ASSERT_TRUE(scope);
    const auto done =
        callIn(f, *scope, "sys:array", "iota", {Value{std::int64_t{3}}});
    ASSERT_TRUE(std::holds_alternative<Returned>(done.outcome));
    ASSERT_TRUE(scope->end(ScopeEnd::Rollback));
  }
  EXPECT_EQ(f.arena.cellCount(), cells);
  EXPECT_EQ(FrameTestAccess::opcodeKeys(f.vm).size(), opcodes);
  EXPECT_EQ(f.context->retention().collections, 0U);
}

TEST(ModuleRetentionTest, AContextLevelHandleIsARootAndFollowsTheMove) {
  RuntimeLimits limits;
  limits.abiReclaimCells = 300;
  AbiFixture f{limits};
  // Garbage below the kept cell, so the collection moves it down.
  for (int i = 0; i < 40; ++i) {
    auto scope = f.context->beginScope({});
    ASSERT_TRUE(scope);
    ASSERT_TRUE(std::holds_alternative<Returned>(
        callIn(f, *scope, "sys:array", "iota", {Value{std::int64_t{4}}})
            .outcome));
  }
  const auto kept = f.context->makeScalar(Value{TextRef{"kept"}});
  ASSERT_TRUE(kept);
  const auto before = cellOf(*f.context, *kept);
  ASSERT_TRUE(before);
  for (int i = 0; i < 40; ++i) {
    auto scope = f.context->beginScope({});
    ASSERT_TRUE(scope);
    ASSERT_TRUE(std::holds_alternative<Returned>(
        callIn(f, *scope, "sys:array", "iota", {Value{std::int64_t{4}}})
            .outcome));
  }
  ASSERT_GE(f.context->retention().collections, 1U);
  const auto after = cellOf(*f.context, *kept);
  ASSERT_TRUE(after) << after.error().message;
  EXPECT_LT(*after, *before) << "the root moved down past the garbage";
  const auto read = f.context->read(*kept);
  ASSERT_TRUE(read);
  EXPECT_EQ(std::get<TextRef>(read->view()).utf8, "kept");
}

} // namespace
} // namespace zigzag::vortex::abi
