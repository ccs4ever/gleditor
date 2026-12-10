/**
 * @file vortex_absent_answer_test.cpp
 * @brief Link, DimByName, Value, VqlFieldProbe, Find and Linked answer "nothing
 *        there" as the empty reference (value false), and IsAbsent tells that
 *        from a present cell that holds false.
 */
#include <gtest/gtest.h>

#include <cstdint>

#include "common/xanadu/multi_store.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"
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
  EXPECT_EQ(h.core.render(slot), CellValue{false});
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
  EXPECT_EQ(h.core.render(slot), CellValue{false});
}

TEST(VortexAbsentAnswerTest, IsAbsentTellsNoCellFromACellHoldingFalse) {
  Harness h;
  const auto anchor = h.arena.makeCell("anchor");
  const auto dim    = h.core.findOrMintDimension("d.absent-answer");
  // Truth cannot tell these apart; the kind can.
  const auto none = h.linkRead(anchor, dim);
  EXPECT_EQ(h.core.render(none), CellValue{false});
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
  EXPECT_EQ(h.core.render(missing), CellValue{false});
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
  EXPECT_EQ(h.core.render(missing), CellValue{false});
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

} // namespace
} // namespace zigzag::vortex
