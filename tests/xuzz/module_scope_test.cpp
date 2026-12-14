/**
 * @file module_scope_test.cpp
 * @brief The module ABI's LIFO scopes, call entries and minting rules
 *        (vortex-module-abi.md §7.5, §7.6, §16.1 "Scopes and streams",
 *        "Minting under open", "Reentrancy").
 */
#include <gtest/gtest.h>

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "../support/vortex_abi_fixture.hpp"
#include "common/xanadu/vortex/module_abi.hpp"
#include "common/xanadu/vortex/module_runtime.hpp"

namespace zigzag::vortex::abi {
namespace {

using test_support::AbiFixture;

[[nodiscard]] CallableHandle callable(AbiFixture &f, const std::string &path,
                                      const std::string &symbol) {
  auto made = f.callable(path, symbol);
  EXPECT_TRUE(made.has_value()) << (made ? "" : made.error().message);
  return *made;
}

[[nodiscard]] Invocation call(Context &context, CallScope &scope,
                              const CallableHandle callee,
                              const std::vector<Value> &args) {
  return context.invoke(scope, CallRequest{.callee       = callee,
                                           .positional   = args,
                                           .named        = {},
                                           .budget       = {},
                                           .cancellation = {}});
}

[[nodiscard]] std::optional<FaultKind> failedKind(const Invocation &done) {
  if (const auto *failed = std::get_if<Failed>(&done.outcome))
    return failed->fault.kind;
  return std::nullopt;
}

[[nodiscard]] std::int64_t returnedInt(const Invocation &done) {
  const auto *returned = std::get_if<Returned>(&done.outcome);
  EXPECT_NE(returned, nullptr);
  if (returned == nullptr || returned->values.empty()) return -1;
  const auto *value = std::get_if<std::int64_t>(&returned->values[0].view());
  EXPECT_NE(value, nullptr);
  return value == nullptr ? -1 : *value;
}

TEST(ModuleScopeTest, ACallReturnsItsRoutinesResult) {
  AbiFixture f;
  const auto abs = callable(f, "std:math", "abs");
  auto scope     = f.context->beginScope({});
  ASSERT_TRUE(scope);
  const auto done = call(*f.context, *scope, abs, {Value{std::int64_t{-7}}});
  EXPECT_EQ(returnedInt(done), 7);
  EXPECT_GT(done.usage.cycles, 0U);
  EXPECT_TRUE(scope->end());
}

TEST(ModuleScopeTest, AnEntryAboveTheTargetIsNotInnermost) {
  AbiFixture f;
  const auto abs = callable(f, "std:math", "abs");
  auto outer     = f.context->beginScope({});
  ASSERT_TRUE(outer);
  auto inner = f.context->beginScope({});
  ASSERT_TRUE(inner);
  EXPECT_EQ(failedKind(call(*f.context, *outer, abs, {Value{std::int64_t{1}}})),
            FaultKind::NotInnermost);
  const auto minted = f.context->makeScalar(*outer, Value{std::int64_t{3}});
  ASSERT_FALSE(minted);
  EXPECT_EQ(minted.error().kind, FaultKind::NotInnermost);
  // beginScope is always legal and the innermost scope takes the call.
  EXPECT_EQ(
      returnedInt(call(*f.context, *inner, abs, {Value{std::int64_t{-2}}})), 2);
  ASSERT_TRUE(inner->end());
  EXPECT_EQ(
      returnedInt(call(*f.context, *outer, abs, {Value{std::int64_t{-3}}})), 3);
}

TEST(ModuleScopeTest, EndTwiceSucceedsAndAnOuterEndUnwindsTheInner) {
  AbiFixture f;
  auto outer = f.context->beginScope({});
  ASSERT_TRUE(outer);
  auto inner = f.context->beginScope({});
  ASSERT_TRUE(inner);
  const auto depth = f.vm.choiceDepth();
  EXPECT_TRUE(outer->end(ScopeEnd::Commit));
  EXPECT_LT(f.vm.choiceDepth(), depth);
  EXPECT_TRUE(inner->end());
  EXPECT_TRUE(outer->end());
  EXPECT_EQ(f.vm.choiceDepth(), 0U);
}

TEST(ModuleScopeTest, ScopesDestroyedInForwardOrderLeaveTheContextUsable) {
  AbiFixture f;
  const auto abs = callable(f, "std:math", "abs");
  {
    std::vector<CallScope> scopes;
    for (int i = 0; i < 4; ++i) {
      auto scope = f.context->beginScope({});
      ASSERT_TRUE(scope);
      scopes.push_back(std::move(*scope));
    }
    // Erasing from the front destroys the outermost scope first, whose end
    // unwinds every scope above it.
    scopes.erase(scopes.begin());
  }
  EXPECT_EQ(f.vm.choiceDepth(), 0U);
  auto scope = f.context->beginScope({});
  ASSERT_TRUE(scope);
  EXPECT_EQ(
      returnedInt(call(*f.context, *scope, abs, {Value{std::int64_t{-4}}})), 4);
}

TEST(ModuleScopeTest, AFailedCallLeavesTheScopesEarlierCallsAndResults) {
  AbiFixture f;
  const auto iota = callable(f, "sys:array", "iota");
  const auto fail = callable(f, "std:logic", "fail");
  auto scope      = f.context->beginScope({});
  ASSERT_TRUE(scope);
  const auto first = call(*f.context, *scope, iota, {Value{std::int64_t{3}}});
  const auto *made = std::get_if<Returned>(&first.outcome);
  ASSERT_NE(made, nullptr);
  ASSERT_EQ(made->values.size(), 1U);
  const auto *ref = std::get_if<Reference>(&made->values[0].view());
  ASSERT_NE(ref, nullptr);
  const auto origin = cellOf(*f.context, ref->target);
  ASSERT_TRUE(origin);

  EXPECT_EQ(failedKind(call(*f.context, *scope, fail, {})),
            FaultKind::NoSolution);
  // The first call's result is still the scope's and still readable.
  EXPECT_TRUE(cellOf(*f.context, ref->target));
  EXPECT_TRUE(f.arena.contains(*origin));
  EXPECT_TRUE(scope->end(ScopeEnd::Commit));
  EXPECT_TRUE(f.arena.contains(*origin));
  // The scope's handles end with it.
  const auto stale = cellOf(*f.context, ref->target);
  ASSERT_FALSE(stale);
  EXPECT_EQ(stale.error().kind, FaultKind::Stale);
}

TEST(ModuleScopeTest, AFailedCallReleasesItsCellsAndTheNextReusesThemClean) {
  AbiFixture f;
  const auto div  = callable(f, "std:math", "div");
  const auto iota = callable(f, "sys:array", "iota");
  auto scope      = f.context->beginScope({});
  ASSERT_TRUE(scope);
  const auto before = f.arena.cellCount();
  const auto failed = call(*f.context, *scope, div,
                           {Value{std::int64_t{4}}, Value{std::int64_t{0}}});
  EXPECT_EQ(failedKind(failed), FaultKind::Contract);
  EXPECT_EQ(f.arena.cellCount(), before);
  const auto done = call(*f.context, *scope, iota, {Value{std::int64_t{2}}});
  EXPECT_TRUE(std::holds_alternative<Returned>(done.outcome));
}

TEST(ModuleScopeTest, ARollbackTruncatesTheScopesCellsAndStalesItsHandles) {
  AbiFixture f;
  const auto before = f.arena.cellCount();
  auto scope        = f.context->beginScope({});
  ASSERT_TRUE(scope);
  const auto made = f.context->makeScalar(*scope, Value{std::int64_t{42}});
  ASSERT_TRUE(made);
  const auto value = f.context->read(*made);
  ASSERT_TRUE(value);
  EXPECT_EQ(std::get<std::int64_t>(value->view()), 42);
  EXPECT_TRUE(scope->end(ScopeEnd::Rollback));
  EXPECT_EQ(f.arena.cellCount(), before);
  const auto stale = f.context->read(*made);
  ASSERT_FALSE(stale);
  EXPECT_EQ(stale.error().kind, FaultKind::Stale);
  // The read value owns its copy and outlives the scope.
  EXPECT_EQ(std::get<std::int64_t>(value->view()), 42);
}

TEST(ModuleScopeTest, MintingOutsideAScopeIsRefusedWhileOneIsOpen) {
  AbiFixture f;
  const auto set = f.context->moduleSet();
  ASSERT_TRUE(set);
  const auto id = f.context->lookup(*set, "std:math");
  ASSERT_TRUE(id);
  auto scope = f.context->beginScope({});
  ASSERT_TRUE(scope);
  const auto scalar = f.context->makeScalar(Value{std::int64_t{1}});
  ASSERT_FALSE(scalar);
  EXPECT_EQ(scalar.error().kind, FaultKind::OpenScope);
  const auto instance = f.context->instantiate(*set, *id, {});
  ASSERT_FALSE(instance);
  EXPECT_EQ(instance.error().kind, FaultKind::OpenScope);
  // Registry-only operations take no mint and stay legal.
  const auto symbol = f.context->resolve(*set, "std:math", ExportKey{"abs"});
  ASSERT_TRUE(symbol);
  const auto adopted = adopt(*f.context, f.core.home());
  ASSERT_TRUE(adopted);
  EXPECT_TRUE(f.context->release(*adopted));
  EXPECT_TRUE(f.context->release(*symbol));
  ASSERT_TRUE(scope->end());
  EXPECT_TRUE(f.context->makeScalar(Value{std::int64_t{1}}));
  const auto made = f.context->instantiate(*set, *id, {});
  ASSERT_TRUE(made);
  const auto unloaded = f.context->unload(*made);
  EXPECT_TRUE(unloaded);
  const auto after = f.context->unload(*made);
  ASSERT_FALSE(after);
  EXPECT_EQ(after.error().kind, FaultKind::Stale);
}

TEST(ModuleScopeTest, AScopeHandleIsStaleAfterTheScopeFails) {
  AbiFixture f;
  const auto fail = callable(f, "std:logic", "fail");
  auto scope      = f.context->beginScope({});
  ASSERT_TRUE(scope);
  const auto made = f.context->makeScalar(*scope, Value{TextRef{"held"}});
  ASSERT_TRUE(made);
  EXPECT_EQ(failedKind(call(*f.context, *scope, fail, {})),
            FaultKind::NoSolution);
  EXPECT_TRUE(f.context->read(*made));
  ASSERT_TRUE(scope->end(ScopeEnd::Rollback));
  const auto stale = f.context->read(*made);
  ASSERT_FALSE(stale);
  EXPECT_EQ(stale.error().kind, FaultKind::Stale);
}

TEST(ModuleScopeTest, ARollbackAtFirstUseLeavesThePoolCursorIntact) {
  AbiFixture f;
  const auto abs = callable(f, "std:math", "abs");
  {
    auto scope = f.context->beginScope({});
    ASSERT_TRUE(scope);
    ASSERT_TRUE(scope->end(ScopeEnd::Rollback));
  }
  auto scope = f.context->beginScope({});
  ASSERT_TRUE(scope);
  EXPECT_EQ(
      returnedInt(call(*f.context, *scope, abs, {Value{std::int64_t{-9}}})), 9);
}

TEST(ModuleScopeTest, TheScopeDepthIsBoundedByThePool) {
  RuntimeLimits limits;
  limits.abiMaxScopeDepth = 3;
  AbiFixture f{limits};
  const auto abs = callable(f, "std:math", "abs");
  std::vector<CallScope> scopes;
  for (int i = 0; i < 2; ++i) {
    auto scope = f.context->beginScope({});
    ASSERT_TRUE(scope);
    scopes.push_back(std::move(*scope));
  }
  const auto refused = f.context->beginScope({});
  ASSERT_FALSE(refused);
  EXPECT_EQ(refused.error().kind, FaultKind::Budget);
  EXPECT_EQ(budgetDimensionOf(refused.error()), BudgetDimension::Depth);
  // The innermost of the two still takes a call on the last cursor.
  EXPECT_EQ(returnedInt(call(*f.context, scopes.back(), abs,
                             {Value{std::int64_t{-1}}})),
            1);
}

TEST(ModuleScopeTest, AHostRoutineReturnsItsReference) {
  AbiFixture f;
  const auto home = callable(f, "std:nav", "jump_home");
  auto scope      = f.context->beginScope({});
  ASSERT_TRUE(scope);
  const auto done     = call(*f.context, *scope, home, {});
  const auto *results = std::get_if<Returned>(&done.outcome);
  ASSERT_NE(results, nullptr);
  ASSERT_EQ(results->values.size(), 1U);
  const auto *ref = std::get_if<Reference>(&results->values[0].view());
  ASSERT_NE(ref, nullptr);
  EXPECT_EQ(cellOf(*f.context, ref->target).value_or(noCell), f.core.home());
}

TEST(ModuleScopeTest, NamedAndSurplusActualsAreRefusedBeforeAnyEffect) {
  AbiFixture f;
  const auto abs = callable(f, "std:math", "abs");
  auto scope     = f.context->beginScope({});
  ASSERT_TRUE(scope);
  const auto cells = f.arena.cellCount();
  const std::vector<Value> two{Value{std::int64_t{1}}, Value{std::int64_t{2}}};
  const auto surplus = call(*f.context, *scope, abs, two);
  ASSERT_EQ(failedKind(surplus), FaultKind::Refused);
  EXPECT_EQ(refusalOf(std::get<Failed>(surplus.outcome).fault),
            RefusalReason::ArityMismatch);
  const NamedArg named{.formal = "in", .value = Value{std::int64_t{1}}};
  const auto byName =
      f.context->invoke(*scope, CallRequest{.callee       = abs,
                                            .positional   = {},
                                            .named        = {&named, 1},
                                            .budget       = {},
                                            .cancellation = {}});
  ASSERT_EQ(failedKind(byName), FaultKind::Refused);
  EXPECT_EQ(refusalOf(std::get<Failed>(byName.outcome).fault),
            RefusalReason::NamedActualRefused);
  EXPECT_EQ(f.arena.cellCount(), cells);
}

/// A RelationNext over @p relation with no arguments, then Halt: a step that
/// calls back into host code.
CellRef relationProgram(WorkerContext &w, const std::string_view relation) {
  const auto op = w.vm.mintOpcode(OpcodeKind::RelationNext);
  w.core.bindInput(op, w.arena.makeCell(relation));
  w.core.bindInput(op, w.arena.makeScalarCell(std::int64_t{0}));
  w.core.bindInput(op, w.arena.makeScalarCell(std::int64_t{0}));
  for (const auto *name : {"found", "next position", "next limit"})
    w.core.bindOutput(op, w.arena.makeCell(name));
  const auto halt = w.vm.mintOpcode(OpcodeKind::Halt);
  EXPECT_TRUE(w.arena.link(op, w.core.dims().spin, DimVector::POS, halt));
  return op;
}

TEST(ModuleScopeTest, AnAbiEntryFromInsideAStepIsAReentrancyFault) {
  AbiFixture f;
  const auto abs = callable(f, "std:math", "abs");
  std::optional<FaultKind> begin;
  std::optional<FaultKind> set;
  std::optional<FaultKind> scalar;
  f.vm.setRelationProvider(
      "reenter", [&](const RelationQuery &) -> RelationResult {
        if (const auto made = f.context->beginScope({}); !made)
          begin = made.error().kind;
        if (const auto made = f.context->moduleSet(); !made)
          set = made.error().kind;
        if (const auto made = f.context->makeScalar(Value{std::int64_t{1}});
            !made)
          scalar = made.error().kind;
        return std::optional<RelationAnswer>{};
      });
  // The VM's own nested run still works: the program runs to its Halt.
  const auto run =
      f.vm.run(f.vm.spawnCursor(relationProgram(f.worker, "reenter")), 10);
  ASSERT_TRUE(run.success) << run.errorMessage;
  EXPECT_EQ(begin, FaultKind::Reentrancy);
  EXPECT_EQ(set, FaultKind::Reentrancy);
  EXPECT_EQ(scalar, FaultKind::Reentrancy);
  auto scope = f.context->beginScope({});
  ASSERT_TRUE(scope);
  EXPECT_EQ(
      returnedInt(call(*f.context, *scope, abs, {Value{std::int64_t{-5}}})), 5);
}

} // namespace
} // namespace zigzag::vortex::abi
