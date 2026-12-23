/**
 * @file vortex_memoization_test.cpp
 * @brief OA-M: memoization is a default-false, table-granted capability.
 *
 * The VM consults the opcode row, not a hand-written negative list, before a
 * cache hit may skip an opcode body. Control transfer, arena/cursor/choice
 * state and cell identity can therefore never be replayed from a value cache.
 * The two public opt-in entry points refuse an ineligible opcode by name
 * before creating a memo pin or any other arena effect.
 */
#include <gtest/gtest.h>

#include <cstdint>
#include <string>
#include <string_view>

#include "../support/vortex_abi_fixture.hpp"
#include "common/xanadu/vortex/vortex_core.hpp"
#include "common/xanadu/vortex/vortex_stdlib.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"
#include "common/xanadu/zigzag/vlog.hpp"

namespace zigzag::vortex {
namespace {

struct Harness {
  test_support::AbiFixture abi;
  ArenaManifold &arena = abi.arena;
  VortexCore &core     = abi.core;
  VortexVM &vm         = abi.vm;
  VortexStdLib &stdlib = abi.stdlib;
};

std::string refusalFor(const OpcodeInfo &row) {
  return std::string{row.identifier} + " cannot be memoized";
}

TEST(VortexMemoizationTest, EveryIneligibleRowIsRefusedByNameWithoutEffects) {
  Harness h;
  std::size_t refused = 0;
  for (const auto &row : opcodeTable) {
    if (row.memoizable) continue;
    const auto op     = h.vm.mintOpcode(row.kind);
    const auto key    = std::string{"oa-m:"} + std::string{row.identifier};
    const auto before = h.arena.cellCount();

    const auto result = h.vm.enableMemoization(op, key);

    ASSERT_FALSE(result) << row.identifier;
    EXPECT_NE(result.error().find(refusalFor(row)), std::string::npos)
        << row.identifier << ": " << result.error();
    EXPECT_FALSE(h.vm.isMemoized(op)) << row.identifier;
    EXPECT_FALSE(h.core.findPin(key)) << row.identifier;
    EXPECT_EQ(h.arena.cellCount(), before) << row.identifier;
    ++refused;
  }
  EXPECT_EQ(refused, opcodeCount - 33U);
}

TEST(VortexMemoizationTest, EveryEligibleRowCanOptIntoMemoization) {
  Harness h;
  std::size_t accepted = 0;
  for (const auto &row : opcodeTable) {
    if (!row.memoizable) continue;
    const auto op     = h.vm.mintOpcode(row.kind);
    const auto result = h.vm.enableMemoization(
        op, std::string{"oa-m:"} + std::string{row.identifier});
    ASSERT_TRUE(result) << row.identifier;
    EXPECT_EQ(*result, &h.vm);
    EXPECT_TRUE(h.vm.isMemoized(op)) << row.identifier;
    ++accepted;
  }
  EXPECT_EQ(accepted, 33U);
}

TEST(VortexMemoizationTest, ACellWithNoOpcodeKindIsRefusedWithoutAPin) {
  Harness h;
  const auto notAnOpcode = h.arena.makeCell("not an opcode");
  const auto before      = h.arena.cellCount();

  const auto result = h.vm.enableMemoization(notAnOpcode, "oa-m:not-an-opcode");

  ASSERT_FALSE(result);
  EXPECT_NE(result.error().find("has no opcode kind"), std::string::npos)
      << result.error();
  EXPECT_FALSE(h.vm.isMemoized(notAnOpcode));
  EXPECT_FALSE(h.core.findPin("oa-m:not-an-opcode"));
  EXPECT_EQ(h.arena.cellCount(), before);
}

TEST(VortexMemoizationTest, StdlibMemoizeRefusesBeforeCreatingAPin) {
  Harness h;
  const auto jump   = h.vm.mintOpcode(OpcodeKind::Jump);
  const auto before = h.arena.cellCount();

  const auto refused = h.stdlib.memoize(jump, "oa-m:stdlib-jump");

  ASSERT_FALSE(refused);
  EXPECT_NE(refused.error().find("Jump cannot be memoized"), std::string::npos)
      << refused.error();
  EXPECT_FALSE(h.vm.isMemoized(jump));
  EXPECT_FALSE(h.core.findPin("oa-m:stdlib-jump"));
  EXPECT_EQ(h.arena.cellCount(), before);

  const auto add = h.vm.mintOpcode(OpcodeKind::Add);
  const auto pin = h.stdlib.memoize(add, "oa-m:stdlib-add");
  ASSERT_TRUE(pin);
  EXPECT_TRUE(h.vm.isMemoized(add));
  EXPECT_EQ(h.core.findPin("oa-m:stdlib-add"), *pin);
}

TEST(VortexMemoizationTest, ExportedStdMemoizeWrapperCannotBypassEligibility) {
  Harness h;
  const auto jump = h.vm.mintOpcode(OpcodeKind::Jump);

  // std:memoize/memoize is a declared stdlib wrapper, not a direct route to
  // VortexStdLib::memoize: calling it must not opt an ineligible opcode in.
  // If the wrapper is wired to the C++ method later, that method now refuses
  // by table eligibility before it creates the pin.
  const auto answer =
      h.abi.call("std:memoize", "memoize",
                 {CellValue{CellReference{.cell = jump}},
                  std::string{"oa-m:wrapper"}, std::int64_t{100}});

  EXPECT_TRUE(answer.empty());
  EXPECT_FALSE(h.vm.isMemoized(jump));
  EXPECT_FALSE(h.core.findPin("oa-m:wrapper"));
}

TEST(VortexMemoizationTest, JumpControlTransferIsNotReplayedFromCache) {
  Harness h;
  const auto target = h.vm.mintOpcode(OpcodeKind::Halt);
  const auto jump   = h.vm.mintOpcode(OpcodeKind::Jump);
  h.core.bindInput(jump, target);
  const auto cursor  = h.vm.spawnCursor(jump, "jump-memo-refusal");
  const auto refused = h.vm.enableMemoization(jump, "oa-m:jump-behavior");
  ASSERT_FALSE(refused);

  const auto result = h.vm.step(cursor);

  ASSERT_TRUE(result.success) << result.errorMessage;
  EXPECT_EQ(h.vm.getCursorOpcode(cursor), target);
  EXPECT_FALSE(h.core.findPin("oa-m:jump-behavior"));
}

TEST(VortexMemoizationTest, OutputLessNewStillMintsOnEveryExecution) {
  Harness h;
  const auto anchor = h.arena.makeCell("anchor");
  const auto dim    = h.core.findOrMintDimension("d.oa-m-new");
  const auto fresh  = h.vm.mintOpcode(OpcodeKind::New);
  h.core.bindInput(fresh, anchor);
  h.core.bindInput(fresh, dim);
  h.core.bindInput(fresh, h.arena.makeScalarCell(std::int64_t{1}));
  const auto cursor = h.vm.spawnCursor(fresh, "new-memo-refusal");
  ASSERT_FALSE(h.vm.enableMemoization(fresh, "oa-m:new-behavior"));

  const auto beforeFirst = h.arena.cellCount();
  ASSERT_TRUE(h.vm.step(cursor).success);
  const auto afterFirst = h.arena.cellCount();
  EXPECT_GT(afterFirst, beforeFirst);

  h.vm.setCursorOpcode(cursor, fresh);
  ASSERT_TRUE(h.vm.step(cursor).success);
  EXPECT_GT(h.arena.cellCount(), afterFirst);
  EXPECT_FALSE(h.core.findPin("oa-m:new-behavior"));
}

TEST(VortexMemoizationTest, LinkedFollowsCurrentTopologyInsteadOfACache) {
  Harness h;
  const auto dim     = h.core.findOrMintDimension("d.oa-m-linked");
  const auto subject = h.arena.makeCell("subject");
  const auto first   = h.arena.makeCell("first");
  const auto second  = h.arena.makeCell("second");
  ASSERT_TRUE(h.arena.link(subject, dim, DimVector::POS, first));
  const auto linked = h.vm.mintOpcode(OpcodeKind::Linked);
  const auto output = h.arena.makeCell("linked-output");
  h.core.bindInput(linked, subject);
  h.core.bindInput(linked, dim);
  h.core.bindInput(linked, h.arena.makeScalarCell(std::int64_t{1}));
  h.core.bindInput(linked, h.arena.makeScalarCell(false));
  h.core.bindOutput(linked, output);
  const auto cursor  = h.vm.spawnCursor(linked, "linked-memo-refusal");
  const auto refused = h.vm.enableMemoization(linked, "oa-m:linked-behavior");
  ASSERT_FALSE(refused);

  ASSERT_TRUE(h.vm.step(cursor).success);
  auto box = h.arena.linked(output, h.core.dims().grab, DimVector::POS);
  ASSERT_TRUE(box);
  EXPECT_EQ(h.core.referenceTarget(*box), first);
  ASSERT_TRUE(h.core.setLink(subject, dim, DimVector::POS, second));
  h.vm.setCursorOpcode(cursor, linked);
  ASSERT_TRUE(h.vm.step(cursor).success);
  box = h.arena.linked(output, h.core.dims().grab, DimVector::POS);
  ASSERT_TRUE(box);
  EXPECT_EQ(h.core.referenceTarget(*box), second);
  EXPECT_FALSE(h.core.findPin("oa-m:linked-behavior"));
}

TEST(VortexMemoizationTest, UnifyStillChangesLogicState) {
  Harness h;
  auto vlog         = h.core.vlog();
  const auto var    = vlog.makeVar();
  const auto atom   = h.arena.makeCell("bound");
  const auto unify  = h.vm.mintOpcode(OpcodeKind::Unify);
  const auto output = h.arena.makeCell("unified");
  h.core.bindInput(unify, var);
  h.core.bindInput(unify, atom);
  h.core.bindOutput(unify, output);
  const auto cursor  = h.vm.spawnCursor(unify, "unify-memo-refusal");
  const auto refused = h.vm.enableMemoization(unify, "oa-m:unify-behavior");
  ASSERT_FALSE(refused);

  const auto result = h.vm.step(cursor);

  ASSERT_TRUE(result.success) << result.errorMessage;
  EXPECT_EQ(h.core.render(output), CellValue{true});
  EXPECT_FALSE(vlog.isUnbound(var));
  EXPECT_EQ(vlog.deref(var), atom);
  EXPECT_FALSE(h.core.findPin("oa-m:unify-behavior"));
}

TEST(VortexMemoizationTest, FieldSetStillWritesTheMemberOnEveryExecution) {
  Harness h;
  auto vlog          = h.core.vlog();
  const auto initial = h.arena.makeCell("initial");
  const auto term    = vlog.makeRecord("P", {{initial, "field"}});
  ASSERT_TRUE(term);
  const auto reference = h.core.makeReference(*term);
  ASSERT_TRUE(reference);
  const auto written = h.arena.makeCell("written");
  const auto set     = h.vm.mintOpcode(OpcodeKind::FieldSet);
  const auto answer  = h.arena.makeCell("set-answer");
  h.core.bindInput(set, *reference);
  h.core.bindInput(set, h.arena.makeCell("field"));
  h.core.bindInput(set, written);
  h.core.bindOutput(set, answer);
  const auto cursor  = h.vm.spawnCursor(set, "field-set-memo-refusal");
  const auto refused = h.vm.enableMemoization(set, "oa-m:field-set-behavior");
  ASSERT_FALSE(refused);

  ASSERT_TRUE(h.vm.step(cursor).success);
  const auto member = vlog.fieldOf(*term, "field");
  ASSERT_TRUE(member);
  EXPECT_EQ(h.core.render(*member), CellValue{std::string{"written"}});

  // Change the member behind the op's back. A cached `true` would skip the
  // write and leave the outside value in place.
  ASSERT_TRUE(h.core.writeValue(*member, 0, std::nullopt,
                                CellValue{std::string{"outside"}}));
  h.vm.setCursorOpcode(cursor, set);
  ASSERT_TRUE(h.vm.step(cursor).success);
  EXPECT_EQ(h.core.render(*member), CellValue{std::string{"written"}});
  EXPECT_FALSE(h.core.findPin("oa-m:field-set-behavior"));
}

TEST(VortexMemoizationTest, EligibleScalarAndStringOpsStillUseMemoHits) {
  Harness h;
  const auto trim   = h.vm.mintOpcode(OpcodeKind::Trim);
  const auto input  = h.arena.makeCell("  padded  ");
  const auto output = h.arena.makeCell("trimmed");
  h.core.bindInput(trim, input);
  h.core.bindOutput(trim, output);
  ASSERT_TRUE(h.vm.enableMemoization(trim, "oa-m:trim"));
  const auto trimCursor = h.vm.spawnCursor(trim, "trim-memo");
  ASSERT_TRUE(h.vm.step(trimCursor).success);
  ASSERT_EQ(h.core.render(output), CellValue{std::string{"padded"}});

  // Change the destination, then rerun the same inputs. Only a cache hit can
  // restore the result without executing the body again.
  ASSERT_TRUE(h.core.writeValue(output, 0, std::nullopt,
                                CellValue{std::string{"dirty"}}));
  h.vm.setCursorOpcode(trimCursor, trim);
  ASSERT_TRUE(h.vm.step(trimCursor).success);
  EXPECT_EQ(h.core.render(output), CellValue{std::string{"padded"}});
  EXPECT_EQ(h.stdlib.memoEntryCount("oa-m:trim"), 1U);

  const auto negate = h.vm.mintOpcode(OpcodeKind::Not);
  const auto no     = h.arena.makeScalarCell(false);
  const auto yes    = h.arena.makeCell("not-answer");
  h.core.bindInput(negate, no);
  h.core.bindOutput(negate, yes);
  ASSERT_TRUE(h.vm.enableMemoization(negate, "oa-m:not"));
  const auto notCursor = h.vm.spawnCursor(negate, "not-memo");
  ASSERT_TRUE(h.vm.step(notCursor).success);
  ASSERT_EQ(h.core.render(yes), CellValue{true});
  ASSERT_TRUE(h.core.writeValue(yes, 0, std::nullopt, CellValue{false}));
  h.vm.setCursorOpcode(notCursor, negate);
  ASSERT_TRUE(h.vm.step(notCursor).success);
  EXPECT_EQ(h.core.render(yes), CellValue{true});
  EXPECT_EQ(h.stdlib.memoEntryCount("oa-m:not"), 1U);
}

} // namespace
} // namespace zigzag::vortex