/**
 * @file vortex_absent_answer_test.cpp
 * @brief Link, DimByName, Value, Deref, VqlFieldProbe, Find and Linked answer
 *        "nothing there" as the Absent value, which is false to a truth test
 *        and nothing else, and IsAbsent tells it from a present cell that
 *        holds false. The value survives a memo hit and a slot-to-slot copy.
 */
#include <gtest/gtest.h>

#include <cstdint>
#include <tuple>

#include "common/xanadu/multi_store.hpp"
#include "common/xanadu/vortex/numeric_coercion.hpp"
#include "common/xanadu/vortex/result_text.hpp"
#include "common/xanadu/vortex/vortex_comparison.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"
#include "common/xanadu/zigzag/vlog.hpp"
#include "vortex_frame_test_access.hpp"

namespace zigzag::vortex {
namespace {

struct Harness {
  zigzag::ArenaManifold arena;
  VortexCore core{arena};
  VortexVM vm{core};

  CellRef linkRead(const CellRef from, const DimRef dim) {
    const auto link = vm.mintOpcode(OpcodeKind::Link);
    const auto slot = arena.makeCell("answer");
    core.bindInput(link, from);
    core.bindInput(link, dim);
    core.bindInput(link, arena.makeScalarCell(std::int64_t{1}));
    core.bindOutput(link, slot);
    const auto result = vm.step(vm.spawnCursor(link));
    EXPECT_TRUE(result.success) << result.errorMessage;
    return slot;
  }

  /// IsAbsent over @p slot, run as a step; the Bool it answers.
  bool isAbsent(const CellRef slot) {
    const auto test = vm.mintOpcode(OpcodeKind::IsAbsent);
    const auto out  = arena.makeCell("is-absent");
    core.bindInput(test, slot);
    core.bindOutput(test, out);
    const auto result = vm.step(vm.spawnCursor(test));
    EXPECT_TRUE(result.success) << result.errorMessage;
    const auto answer = core.render(out);
    EXPECT_TRUE(answer && std::holds_alternative<bool>(*answer));
    return answer && std::get<bool>(*answer);
  }
};

TEST(VortexAbsentAnswerTest, MissingNeighbourIsTheEmptyReferenceNotANumber) {
  Harness h;
  const auto anchor = h.arena.makeCell("anchor");
  const auto dim    = h.core.findOrMintDimension("d.absent-answer");
  const auto slot   = h.linkRead(anchor, dim);
  EXPECT_EQ(h.vm.cellReferenceOf(slot), std::nullopt);
  EXPECT_EQ(h.core.render(slot), absentAnswer());
}

TEST(VortexAbsentAnswerTest, ARealNeighbourIsTruthyAndNamesItsCell) {
  Harness h;
  const auto anchor = h.arena.makeCell("anchor");
  const auto other  = h.arena.makeCell("other");
  const auto dim    = h.core.findOrMintDimension("d.absent-answer");
  ASSERT_TRUE(h.arena.link(anchor, dim, DimVector::POS, other));
  const auto slot = h.linkRead(anchor, dim);
  EXPECT_EQ(h.vm.cellReferenceOf(slot), std::optional<CellRef>{other});
  EXPECT_TRUE(VortexCore::evaluateTruthiness(*h.core.render(slot)));
}

TEST(VortexAbsentAnswerTest, LinkOnAnAbsentSubjectStaysAbsent) {
  Harness h;
  const auto anchor = h.arena.makeCell("anchor");
  const auto dim    = h.core.findOrMintDimension("d.absent-answer");
  const auto first  = h.linkRead(anchor, dim);
  const auto link   = h.vm.mintOpcode(OpcodeKind::Link);
  const auto slot   = h.arena.makeCell("second");
  h.core.bindInput(link, first);
  h.core.bindInput(link, dim);
  h.core.bindInput(link, h.arena.makeScalarCell(std::int64_t{1}));
  h.core.bindOutput(link, slot);
  ASSERT_TRUE(h.vm.step(h.vm.spawnCursor(link)).success);
  EXPECT_EQ(h.vm.cellReferenceOf(slot), std::nullopt);
  EXPECT_EQ(h.core.render(slot), absentAnswer());
}

TEST(VortexAbsentAnswerTest, IsAbsentTellsNoCellFromACellHoldingFalse) {
  Harness h;
  const auto anchor = h.arena.makeCell("anchor");
  const auto dim    = h.core.findOrMintDimension("d.absent-answer");
  // Truth cannot tell these apart; the value can.
  const auto none = h.linkRead(anchor, dim);
  EXPECT_EQ(h.core.render(none), absentAnswer());
  EXPECT_TRUE(h.isAbsent(none));

  for (const auto &content : {CellValue{false}, CellValue{std::int64_t{0}},
                              CellValue{std::string{}}}) {
    const auto holder = h.arena.makeCell("holder");
    const auto held   = h.arena.makeScalarCell(false);
    ASSERT_TRUE(h.arena.link(holder, dim, DimVector::POS, held));
    ASSERT_TRUE(h.core.writeValue(held, 0, std::nullopt, content));
    const auto present = h.linkRead(holder, dim);
    EXPECT_EQ(h.vm.cellReferenceOf(present), std::optional<CellRef>{held});
    EXPECT_FALSE(VortexCore::evaluateTruthiness(
        h.core.render(held).value_or(CellValue{true})));
    EXPECT_FALSE(h.isAbsent(present));
  }

  // A plain Bool false slot is data, not an empty reference.
  EXPECT_FALSE(h.isAbsent(h.arena.makeScalarCell(false)));
}

TEST(VortexAbsentAnswerTest, ValueOfNoCellIsAbsentAndOfAFalseCellIsNot) {
  Harness h;
  const auto anchor = h.arena.makeCell("anchor");
  const auto dim    = h.core.findOrMintDimension("d.absent-answer");
  const auto none   = h.linkRead(anchor, dim);

  const auto read = [&](const CellRef subject) {
    const auto op   = h.vm.mintOpcode(OpcodeKind::Value);
    const auto slot = h.arena.makeCell("value-answer");
    h.core.bindInput(op, subject);
    h.core.bindOutput(op, slot);
    const auto result = h.vm.step(h.vm.spawnCursor(op));
    EXPECT_TRUE(result.success) << result.errorMessage;
    return slot;
  };
  EXPECT_TRUE(h.isAbsent(read(none)));
  const auto falseCell = h.arena.makeScalarCell(false);
  const auto answer    = read(falseCell);
  EXPECT_FALSE(h.isAbsent(answer));
  EXPECT_EQ(h.vm.cellReferenceOf(answer), std::optional<CellRef>{falseCell});
}

TEST(VortexAbsentAnswerTest, VqlFieldProbeAnswersAbsentOrTheNeighbour) {
  Harness h;
  xanadu::MultiStoreCoordinator coordinator{h.core};
  h.vm.setContractCoordinator(coordinator);
  const auto owner = h.arena.makeCell("owner");
  const auto probe = [&] {
    const auto op   = h.vm.mintOpcode(OpcodeKind::VqlFieldProbe);
    const auto slot = h.arena.makeCell("probe-answer");
    h.core.bindInput(op, owner);
    h.core.bindInput(op, h.arena.makeCell("d.probed"));
    h.core.bindInput(op, h.arena.makeScalarCell(std::int64_t{1}));
    h.core.bindOutput(op, slot);
    const auto result = h.vm.step(h.vm.spawnCursor(op));
    EXPECT_TRUE(result.success) << result.errorMessage;
    return slot;
  };
  const auto missing = probe();
  EXPECT_EQ(h.vm.cellReferenceOf(missing), std::nullopt);
  EXPECT_EQ(h.core.render(missing), absentAnswer());
  EXPECT_TRUE(h.isAbsent(missing));

  const auto held = h.arena.makeScalarCell(false);
  ASSERT_TRUE(h.arena.link(owner, coordinator.resolveDimension("d.probed"),
                           DimVector::POS, held));
  const auto found = probe();
  EXPECT_EQ(h.vm.cellReferenceOf(found), std::optional<CellRef>{held});
  EXPECT_FALSE(h.isAbsent(found));
}

TEST(VortexAbsentAnswerTest, FindAbsentIsToldFromAMemberHoldingFalse) {
  Harness h;
  const auto term   = h.arena.makeCell("term");
  const auto member = h.arena.makeScalarCell(false);
  const auto label  = h.arena.makeCell("field");
  ASSERT_TRUE(h.arena.link(term, h.core.dims().step, DimVector::POS, member));
  ASSERT_TRUE(h.arena.link(member, h.core.dims().name, DimVector::POS, label));
  const auto find = [&](const std::string_view name) {
    const auto op   = h.vm.mintOpcode(OpcodeKind::Find);
    const auto slot = h.arena.makeCell("find-answer");
    h.core.bindInput(op, h.core.makeReference(term).value());
    h.core.bindInput(op, h.arena.makeCell(name));
    h.core.bindOutput(op, slot);
    const auto result = h.vm.step(h.vm.spawnCursor(op));
    EXPECT_TRUE(result.success) << result.errorMessage;
    return slot;
  };
  const auto present = find("field");
  const auto missing = find("nothing");
  EXPECT_EQ(h.core.render(present), CellValue{false});
  EXPECT_EQ(h.core.render(missing), absentAnswer());
  EXPECT_FALSE(h.isAbsent(present));
  EXPECT_TRUE(h.isAbsent(missing));
}

TEST(VortexAbsentAnswerTest, LinkedAnswersTheHeadOrAbsent) {
  Harness h;
  const auto dim     = h.core.findOrMintDimension("d.absent-answer");
  const auto subject = h.arena.makeCell("subject");
  const auto member  = h.arena.makeCell("member");
  ASSERT_TRUE(h.arena.link(subject, dim, DimVector::POS, member));

  const auto answer = [&](const CellRef from) {
    const auto op   = h.vm.mintOpcode(OpcodeKind::Linked);
    const auto head = h.arena.makeCell("head");
    h.core.bindInput(op, from);
    h.core.bindInput(op, dim);
    h.core.bindInput(op, h.arena.makeScalarCell(std::int64_t{0}));
    h.core.bindInput(op, h.arena.makeScalarCell(false));
    h.core.bindOutput(op, head);
    std::vector<CellValue> outputs;
    const auto result = FrameTestAccess::body(
        h.vm, OpcodeKind::Linked, op,
        {CellValue{std::int64_t{0}}, CellValue{std::int64_t{0}},
         CellValue{std::int64_t{0}}, CellValue{false}},
        outputs);
    EXPECT_TRUE(result.success) << result.errorMessage;
    EXPECT_EQ(outputs.size(), 1U);
    return std::pair{head, outputs.empty() ? absentAnswer() : outputs.front()};
  };
  const auto [head, present] = answer(subject);
  EXPECT_EQ(present, CellValue{CellReference{head}});
  // A subject that is the empty reference leaves nothing to walk.
  const auto none = h.linkRead(h.arena.makeCell("anchor"), dim);
  EXPECT_EQ(answer(none).second, absentAnswer());
}

TEST(VortexAbsentValueTest, IsAbsentTellsAbsentFromFalseZeroAndEmptyText) {
  Harness h;
  const auto slotOf = [&](const CellValue &value) {
    const auto slot = h.arena.makeCell("held");
    EXPECT_TRUE(h.core.writeValue(slot, 0, std::nullopt, value));
    return slot;
  };
  EXPECT_TRUE(h.isAbsent(slotOf(absentAnswer())));
  for (const auto &data : {CellValue{false}, CellValue{std::int64_t{0}},
                           CellValue{0.0}, CellValue{std::string{}}})
    EXPECT_FALSE(h.isAbsent(slotOf(data)));
}

TEST(VortexAbsentValueTest, ACellHoldingAbsentRendersAbsentAndIsFalse) {
  Harness h;
  const auto cell = h.arena.makeCell("held");
  ASSERT_TRUE(h.core.writeValue(cell, 0, std::nullopt, absentAnswer()));
  EXPECT_EQ(h.core.render(cell), absentAnswer());
  EXPECT_NE(h.core.render(cell), CellValue{false});
  EXPECT_EQ(h.core.isTruthy(cell), std::optional{false});
  EXPECT_FALSE(VortexCore::evaluateTruthiness(absentAnswer()));
  // Writing a datum over it leaves no trace of absence.
  ASSERT_TRUE(h.core.writeValue(cell, 0, std::nullopt, CellValue{false}));
  EXPECT_EQ(h.core.render(cell), CellValue{false});
  // A fresh cell is never minted to hold it.
  EXPECT_THROW(std::ignore = makeValueCell(h.arena, absentAnswer()),
               std::invalid_argument);
}

TEST(VortexAbsentValueTest, TruthTestsReadAbsentAsFalse) {
  Harness h;
  const auto anchor = h.arena.makeCell("anchor");
  const auto dim    = h.core.findOrMintDimension("d.absent-value");
  const auto none   = h.linkRead(anchor, dim);

  const auto notOp  = h.vm.mintOpcode(OpcodeKind::Not);
  const auto notOut = h.arena.makeCell("not");
  h.core.bindInput(notOp, none);
  h.core.bindOutput(notOp, notOut);
  ASSERT_TRUE(h.vm.step(h.vm.spawnCursor(notOp)).success);
  EXPECT_EQ(h.core.render(notOut), CellValue{true});

  // BranchFalseCell jumps on absent, exactly as it did on false.
  const auto branch = h.vm.mintOpcode(OpcodeKind::BranchFalseCell);
  const auto taken  = h.vm.mintOpcode(OpcodeKind::Halt);
  h.core.bindInput(branch, none);
  h.core.bindInput(branch, taken);
  const auto cursor = h.vm.spawnCursor(branch);
  ASSERT_TRUE(h.vm.step(cursor).success);
  EXPECT_EQ(h.vm.getCursorOpcode(cursor), std::optional{taken});
}

TEST(VortexAbsentValueTest, AbsentSurvivesAMemoHit) {
  Harness h;
  const auto anchor = h.arena.makeCell("anchor");
  const auto dim    = h.core.findOrMintDimension("d.absent-value");
  const auto link   = h.vm.mintOpcode(OpcodeKind::Link);
  h.vm.enableMemoization(link, "absent-memo");
  const auto first  = h.arena.makeCell("first");
  const auto second = h.arena.makeCell("second");
  const auto bind   = [&](const CellRef out) {
    h.core.bindInput(link, anchor);
    h.core.bindInput(link, dim);
    h.core.bindInput(link, h.arena.makeScalarCell(std::int64_t{1}));
    h.core.bindOutput(link, out);
  };
  bind(first);
  ASSERT_TRUE(h.vm.step(h.vm.spawnCursor(link)).success);
  EXPECT_TRUE(h.isAbsent(first));
  // The same opcode again: the answer comes from the cache, not the walk.
  const auto replay = h.vm.mintOpcode(OpcodeKind::Link);
  h.vm.enableMemoization(replay, "absent-memo");
  h.core.bindInput(replay, anchor);
  h.core.bindInput(replay, dim);
  h.core.bindInput(replay, h.arena.makeScalarCell(std::int64_t{1}));
  h.core.bindOutput(replay, second);
  ASSERT_TRUE(h.vm.step(h.vm.spawnCursor(replay)).success);
  EXPECT_EQ(h.core.render(second), absentAnswer());
  EXPECT_TRUE(h.isAbsent(second));
  EXPECT_EQ(h.vm.cellReferenceOf(second), std::nullopt);
}

TEST(VortexAbsentValueTest, TheMemoTableStoresAbsentAsAValue) {
  Harness h;
  const auto pin = h.core.getOrCreateMemoPin("absent-table");
  h.core.recordMemo(pin, {CellValue{std::int64_t{7}}}, {absentAnswer()});
  const auto hit = h.core.lookupMemo(pin, {CellValue{std::int64_t{7}}});
  ASSERT_TRUE(hit);
  ASSERT_EQ(hit->size(), 1U);
  EXPECT_EQ(hit->front(), absentAnswer());
  EXPECT_NE(hit->front(), CellValue{false});
}

TEST(VortexAbsentValueTest, AbsentSurvivesASlotToSlotCopy) {
  Harness h;
  const auto anchor = h.arena.makeCell("anchor");
  const auto dim    = h.core.findOrMintDimension("d.absent-value");
  const auto none   = h.linkRead(anchor, dim);
  const auto copy   = h.vm.mintOpcode(OpcodeKind::CopyCellRefs);
  const auto target = h.arena.makeCell("target");
  h.core.bindInput(copy, none);
  h.core.bindOutput(copy, target);
  ASSERT_TRUE(h.vm.step(h.vm.spawnCursor(copy)).success);
  EXPECT_TRUE(h.isAbsent(target));
  EXPECT_EQ(h.core.render(target), absentAnswer());
}

TEST(VortexAbsentValueTest, EveryOpcodeThatMayAnswerNothingAnswersAbsent) {
  Harness h;
  const auto anchor = h.arena.makeCell("anchor");
  const auto dim    = h.core.findOrMintDimension("d.absent-value");
  const auto none   = h.linkRead(anchor, dim);
  const auto run    = [&](const OpcodeKind kind,
                       const std::vector<CellRef> &inputs) {
    const auto op   = h.vm.mintOpcode(kind);
    const auto slot = h.arena.makeCell("answer");
    for (const auto input : inputs) h.core.bindInput(op, input);
    h.core.bindOutput(op, slot);
    const auto result = h.vm.step(h.vm.spawnCursor(op));
    EXPECT_TRUE(result.success) << result.errorMessage;
    return slot;
  };
  const auto one = h.arena.makeScalarCell(std::int64_t{1});
  EXPECT_TRUE(h.isAbsent(run(OpcodeKind::Link, {none, dim, one})));
  EXPECT_TRUE(h.isAbsent(run(OpcodeKind::Break, {none, dim, one})));
  EXPECT_TRUE(h.isAbsent(run(OpcodeKind::Value, {none})));
  EXPECT_TRUE(h.isAbsent(run(OpcodeKind::Deref, {none})));
  const auto name = h.arena.makeCell("d.no-such-dimension-anywhere");
  EXPECT_TRUE(h.isAbsent(
      run(OpcodeKind::DimByName, {name, h.arena.makeScalarCell(false)})));
}

TEST(VortexAbsentValueTest, AbsentUnifiesWithNothingNotEvenAbsent) {
  Harness h;
  const auto anchor = h.arena.makeCell("anchor");
  const auto dim    = h.core.findOrMintDimension("d.absent-value");
  const auto first  = h.linkRead(anchor, dim);
  const auto second = h.linkRead(anchor, dim);
  const auto unify  = [&](const CellRef a, const CellRef b) {
    const auto op   = h.vm.mintOpcode(OpcodeKind::Unify);
    const auto slot = h.arena.makeCell("unified");
    h.core.bindInput(op, a);
    h.core.bindInput(op, b);
    h.core.bindOutput(op, slot);
    EXPECT_TRUE(h.vm.step(h.vm.spawnCursor(op)).success);
    return h.core.render(slot);
  };
  EXPECT_EQ(unify(first, second), CellValue{false});
  EXPECT_EQ(unify(first, h.arena.makeScalarCell(false)), CellValue{false});
  // Two cells that hold Absent as their value (no table entry) are as shut.
  const auto left  = h.arena.makeCell("left");
  const auto right = h.arena.makeCell("right");
  ASSERT_TRUE(h.core.writeValue(left, 0, std::nullopt, absentAnswer()));
  ASSERT_TRUE(h.core.writeValue(right, 0, std::nullopt, absentAnswer()));
  EXPECT_EQ(unify(left, right), CellValue{false});
  zigzag::Vlog vlog{.m     = h.arena,
                    .clone = h.core.dims().clone,
                    .grab  = h.core.dims().grab,
                    .step  = h.core.dims().step,
                    .vars  = h.core.dims().vars};
  EXPECT_FALSE(vlog.unify(left, right));
}

TEST(VortexAbsentValueTest, AbsentIsNotANumber) {
  EXPECT_EQ(integerOf(absentAnswer()), std::unexpected{NotNumber::Absent});
  EXPECT_EQ(realOf(absentAnswer()), std::unexpected{NotNumber::Absent});
  EXPECT_THROW(std::ignore = requireInteger(absentAnswer()),
               OperandIsNotANumber);
  EXPECT_FALSE(equalByValue(absentAnswer(), absentAnswer()));
  EXPECT_FALSE(equalByValue(absentAnswer(), CellValue{false}));

  // Through the VM: arithmetic on an absent operand is the typed fault H3's
  // path raises for any value that is no number.
  Harness h;
  const auto anchor = h.arena.makeCell("anchor");
  const auto dim    = h.core.findOrMintDimension("d.absent-value");
  const auto none   = h.linkRead(anchor, dim);
  const auto add    = h.vm.mintOpcode(OpcodeKind::Add);
  h.core.bindInput(add, none);
  h.core.bindInput(add, h.arena.makeScalarCell(std::int64_t{1}));
  h.core.bindOutput(add, h.arena.makeCell("sum"));
  const auto result = h.vm.step(h.vm.spawnCursor(add));
  EXPECT_FALSE(result.success);
  EXPECT_EQ(result.contractViolation, ContractViolationKind::Precondition);
  EXPECT_NE(result.errorMessage.find("absent"), std::string::npos);
}

TEST(VortexAbsentValueTest, AbsentRendersAsAbsentNeverAsFalse) {
  EXPECT_EQ(resultText(absentAnswer()), "absent");
  EXPECT_NE(resultText(absentAnswer()), resultText(CellValue{false}));
}

TEST(VortexAbsentValueTest, LinkGivenAnAbsentTargetFaultsInsteadOfReading) {
  Harness h;
  const auto anchor = h.arena.makeCell("anchor");
  const auto other  = h.arena.makeCell("other");
  const auto dim    = h.core.findOrMintDimension("d.absent-value");
  const auto none   = h.linkRead(anchor, dim);
  const auto link   = h.vm.mintOpcode(OpcodeKind::Link);
  const auto out    = h.arena.makeCell("out");
  h.core.bindInput(link, other);
  h.core.bindInput(link, dim);
  h.core.bindInput(link, h.arena.makeScalarCell(std::int64_t{1}));
  h.core.bindInput(link, none);
  h.core.bindOutput(link, out);
  const auto result = h.vm.step(h.vm.spawnCursor(link));
  EXPECT_FALSE(result.success);
  EXPECT_EQ(result.contractViolation, ContractViolationKind::Precondition);
  // Nothing was linked.
  EXPECT_FALSE(h.arena.linked(other, dim, DimVector::POS));
}

} // namespace
} // namespace zigzag::vortex
