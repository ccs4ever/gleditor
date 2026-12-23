/**
 * @file module_value_test.cpp
 * @brief The module ABI's values, cell handles and term reads
 *        (vortex-module-abi.md §7.3, §7.4, §16.1 "Handles", "Values").
 */
#include <gtest/gtest.h>

#include <cmath>
#include <cstdint>
#include <limits>
#include <string>
#include <utility>
#include <vector>

#include "../support/vortex_abi_fixture.hpp"
#include "common/xanadu/vortex/module_abi.hpp"
#include "common/xanadu/vortex/module_runtime.hpp"

namespace zigzag::vortex::abi {
namespace {

using test_support::AbiFixture;

[[nodiscard]] OwnedValue readBack(AbiFixture &f, const Value &value) {
  const auto made = f.context->makeScalar(value);
  EXPECT_TRUE(made) << (made ? "" : made.error().message);
  auto read = f.context->read(*made);
  EXPECT_TRUE(read) << (read ? "" : read.error().message);
  return std::move(*read);
}

TEST(ModuleValueTest, AbsentFalseZeroAndEmptyTextAreDistinct) {
  AbiFixture f;
  EXPECT_EQ(classOf(readBack(f, Value{Absent{}}).view()), ValueClass::Absent);
  const auto no = readBack(f, Value{false});
  ASSERT_EQ(classOf(no.view()), ValueClass::Bool);
  EXPECT_FALSE(std::get<bool>(no.view()));
  const auto zero = readBack(f, Value{std::int64_t{0}});
  ASSERT_EQ(classOf(zero.view()), ValueClass::Int64);
  EXPECT_EQ(std::get<std::int64_t>(zero.view()), 0);
  const auto empty = readBack(f, Value{TextRef{""}});
  ASSERT_EQ(classOf(empty.view()), ValueClass::Text);
  EXPECT_TRUE(std::get<TextRef>(empty.view()).utf8.empty());
  const auto half = readBack(f, Value{0.5});
  ASSERT_EQ(classOf(half.view()), ValueClass::Double);
  EXPECT_EQ(std::get<double>(half.view()), 0.5);
}

TEST(ModuleValueTest, ASignallingNaNIsRefusedAtTheBoundary) {
  AbiFixture f;
  const auto refused = f.context->makeScalar(
      Value{std::numeric_limits<double>::signaling_NaN()});
  ASSERT_FALSE(refused);
  EXPECT_EQ(refused.error().kind, FaultKind::Refused);
  const auto quiet =
      readBack(f, Value{std::numeric_limits<double>::quiet_NaN()});
  EXPECT_TRUE(std::isnan(std::get<double>(quiet.view())));
}

TEST(ModuleValueTest, ReadTextOutlivesItsScopeAndAMovedValueKeepsIt) {
  AbiFixture f;
  std::optional<OwnedValue> kept;
  {
    auto scope = f.context->beginScope({});
    ASSERT_TRUE(scope);
    const auto made = f.context->makeScalar(*scope, Value{TextRef{"kept"}});
    ASSERT_TRUE(made);
    auto read = f.context->read(*made);
    ASSERT_TRUE(read);
    kept.emplace(std::move(*read));
    ASSERT_TRUE(scope->end(ScopeEnd::Rollback));
  }
  OwnedValue moved = std::move(*kept);
  kept.reset();
  EXPECT_EQ(std::get<TextRef>(moved.view()).utf8, "kept");
}

TEST(ModuleValueTest, AReferenceRoundTripsAndToAReleasedCellReadsAbsent) {
  AbiFixture f;
  auto target = f.context->makeScalar(Value{std::int64_t{5}});
  ASSERT_TRUE(target);
  const auto ref = f.context->makeScalar(Value{Reference{*target}});
  ASSERT_TRUE(ref);
  const auto read = f.context->read(*ref);
  ASSERT_TRUE(read);
  const auto *named = std::get_if<Reference>(&read->view());
  ASSERT_NE(named, nullptr);
  EXPECT_EQ(cellOf(*f.context, named->target).value_or(noCell),
            cellOf(*f.context, *target).value_or(noCell));

  // A reference cell whose target a rollback truncated reads Absent: here
  // one names a number past the arena's last cell.
  auto scope = f.context->beginScope({});
  ASSERT_TRUE(scope);
  ASSERT_TRUE(f.context->makeScalar(*scope, Value{std::int64_t{9}}));
  ASSERT_TRUE(scope->end(ScopeEnd::Rollback));
  const auto dangling =
      makeReferenceCell(f.arena, CellReference{f.core.home()});
  const auto released =
      ArenaManifold::refOf(static_cast<std::uint32_t>(f.arena.cellCount() + 5));
  ASSERT_TRUE(
      f.arena.setValueBits(dangling, xanadu::ValueKind::OpHandle, released));
  const auto adopted = adopt(*f.context, dangling);
  ASSERT_TRUE(adopted);
  const auto absent = f.context->read(*adopted);
  ASSERT_TRUE(absent);
  EXPECT_EQ(classOf(absent->view()), ValueClass::Absent);
}

TEST(ModuleValueTest, HandlesOfAnotherContextKindOrReleaseAreRefused) {
  AbiFixture f;
  AbiFixture g;
  const auto mine = f.context->makeScalar(Value{std::int64_t{1}});
  ASSERT_TRUE(mine);
  const auto foreign = g.context->read(*mine);
  ASSERT_FALSE(foreign);
  EXPECT_EQ(foreign.error().kind, FaultKind::InvalidHandle);
  EXPECT_TRUE(f.context->release(*mine));
  const auto twice = f.context->release(*mine);
  ASSERT_FALSE(twice);
  EXPECT_EQ(twice.error().kind, FaultKind::InvalidHandle);
  const auto after = f.context->read(*mine);
  ASSERT_FALSE(after);
  // A reused slot reads as stale, never as the new handle.
  const auto reuse = f.context->makeScalar(Value{std::int64_t{2}});
  ASSERT_TRUE(reuse);
  const auto old = f.context->read(*mine);
  ASSERT_FALSE(old);
  EXPECT_EQ(old.error().kind, FaultKind::Stale);
  EXPECT_EQ(std::get<std::int64_t>(f.context->read(*reuse)->view()), 2);
}

TEST(ModuleValueTest, TheHandleTableStaysFlatAcrossReleases) {
  AbiFixture f;
  const auto set = f.context->moduleSet();
  ASSERT_TRUE(set);
  const auto id = f.context->lookup(*set, "std:math");
  ASSERT_TRUE(id);
  for (int i = 0; i < 10'000; ++i) {
    const auto instance = f.context->instantiate(*set, *id, {});
    ASSERT_TRUE(instance);
    ASSERT_TRUE(f.context->unload(*instance));
    const auto scalar = f.context->makeScalar(Value{std::int64_t{i}});
    ASSERT_TRUE(scalar);
    ASSERT_TRUE(f.context->release(*scalar));
  }
  RuntimeLimits tight;
  tight.abiMaxHandles = 4;
  auto runtime        = Runtime::create({.limits = tight});
  ASSERT_TRUE(runtime);
  auto context = (*runtime)->createContext({});
  ASSERT_TRUE(context);
  std::vector<CellHandle> held;
  for (int i = 0; i < 4; ++i) {
    const auto made = (*context)->makeScalar(Value{std::int64_t{i}});
    ASSERT_TRUE(made);
    held.push_back(*made);
  }
  const auto full = (*context)->makeScalar(Value{std::int64_t{9}});
  ASSERT_FALSE(full);
  EXPECT_EQ(full.error().kind, FaultKind::Budget);
  ASSERT_TRUE((*context)->release(held.back()));
  EXPECT_TRUE((*context)->makeScalar(Value{std::int64_t{9}}));
}

TEST(ModuleValueTest, CopyForFollowsTheTable) {
  AbiFixture f;
  AbiFixture g;
  const auto text   = readBack(f, Value{TextRef{"carried"}});
  const auto copied = text.copyFor(*g.context);
  ASSERT_TRUE(copied);
  EXPECT_EQ(std::get<TextRef>(copied->view()).utf8, "carried");
  // Two base-less contexts share no ContextBase, and an arena-born cell is
  // the arena's own: a reference does not cross.
  const auto made = f.context->makeScalar(Value{std::int64_t{1}});
  ASSERT_TRUE(made);
  const auto ref = f.context->copyValue(Value{Reference{*made}});
  ASSERT_TRUE(ref);
  const auto crossed = ref->copyFor(*g.context);
  ASSERT_FALSE(crossed);
  EXPECT_EQ(crossed.error().kind, FaultKind::NonPortable);
}

TEST(ModuleValueTest, ReadAnswersLeavesAndRenderTermRendersTerms) {
  AbiFixture f;
  const auto one  = f.arena.makeScalarCell(std::int64_t{1});
  const auto two  = f.arena.makeScalarCell(std::int64_t{2});
  const auto list = f.stdlib.makeList({one, two});
  const auto term = f.stdlib.makeTerm("foo", {one, two});
  const auto var  = f.stdlib.makeVar("X");
  const auto atom = f.arena.makeCell(std::string_view{""});

  const auto listHandle = adopt(*f.context, list);
  ASSERT_TRUE(listHandle);
  const auto rendered = f.context->renderTerm(*listHandle);
  ASSERT_TRUE(rendered);
  EXPECT_EQ(*rendered, "[1, 2]");

  const auto termHandle = adopt(*f.context, term);
  ASSERT_TRUE(termHandle);
  const auto compound = f.context->read(*termHandle);
  ASSERT_FALSE(compound);
  EXPECT_EQ(refusalOf(compound.error()), RefusalReason::WrongValueClass);
  EXPECT_EQ(*f.context->renderTerm(*termHandle), "foo(1, 2)");

  const auto varHandle = adopt(*f.context, var);
  ASSERT_TRUE(varHandle);
  const auto unbound = f.context->read(*varHandle);
  ASSERT_FALSE(unbound);
  EXPECT_EQ(refusalOf(unbound.error()), RefusalReason::UnboundVariable);
  EXPECT_EQ(*f.context->renderTerm(*varHandle), "X");

  const auto atomHandle = adopt(*f.context, atom);
  ASSERT_TRUE(atomHandle);
  const auto empty = f.context->read(*atomHandle);
  ASSERT_TRUE(empty);
  EXPECT_TRUE(std::get<TextRef>(empty->view()).utf8.empty());
}

TEST(ModuleValueTest, ACyclicTermIsRefusedByRenderTerm) {
  AbiFixture f;
  const auto x = f.stdlib.makeVar("X");
  const std::vector<CellRef> args{x};
  const auto term = f.stdlib.makeTerm("f", args);
  f.core.vlog().bind(x, term);
  const auto handle = adopt(*f.context, term);
  ASSERT_TRUE(handle);
  const auto refused = f.context->renderTerm(*handle);
  ASSERT_FALSE(refused);
  EXPECT_EQ(refusalOf(refused.error()), RefusalReason::CyclicTerm);
}

TEST(ModuleValueTest, RenderTermRendersADeepTermWithoutRecursing) {
  AbiFixture f;
  std::vector<CellRef> elements;
  CellRef nested = f.arena.makeScalarCell(std::int64_t{0});
  for (int i = 0; i < 50'000; ++i) {
    const std::vector<CellRef> args{nested};
    nested = f.stdlib.makeTerm("s", args);
  }
  const auto handle = adopt(*f.context, nested);
  ASSERT_TRUE(handle);
  const auto rendered = f.context->renderTerm(*handle);
  ASSERT_TRUE(rendered) << rendered.error().message;
  EXPECT_TRUE(rendered->starts_with("s(s(s("));
  EXPECT_NE(rendered->find("s(0)"), std::string::npos);
  EXPECT_TRUE(rendered->ends_with(")))"));
}

TEST(ModuleValueTest, AValueOfADestroyedContextIsInert) {
  std::optional<OwnedValue> kept;
  {
    AbiFixture f;
    const auto made = f.context->makeScalar(Value{std::int64_t{1}});
    ASSERT_TRUE(made);
    auto ref = f.context->copyValue(Value{Reference{*made}});
    ASSERT_TRUE(ref);
    kept.emplace(std::move(*ref));
  }
  EXPECT_EQ(classOf(kept->view()), ValueClass::Reference);
  kept.reset();
}

} // namespace
} // namespace zigzag::vortex::abi
