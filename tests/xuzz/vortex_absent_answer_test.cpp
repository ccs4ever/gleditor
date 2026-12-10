/**
 * @file vortex_absent_answer_test.cpp
 * @brief Link and DimByName answer "nothing there" as the empty reference
 *        (value false).
 */
#include <gtest/gtest.h>

#include <cstdint>

#include "common/xanadu/vortex/vortex_vm.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"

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

} // namespace
} // namespace zigzag::vortex
