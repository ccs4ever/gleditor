/**
 * @file vortex_standing_test.cpp
 * @brief Writes that backtracking leaves as they are (copyStands, origin.hpp).
 */
#include <gtest/gtest.h>

#include <cstdint>
#include <initializer_list>
#include <optional>
#include <string>
#include <vector>

#include "common/xanadu/vortex/origin.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"

namespace {
using zigzag::CellRef;
using zigzag::DimVector;
using zigzag::vortex::OpcodeKind;

struct Harness {
  zigzag::ArenaManifold arena;
  zigzag::vortex::VortexCore core{arena};
  zigzag::vortex::VortexVM vm{core};

  CellRef op(const OpcodeKind kind,
             const std::initializer_list<CellRef> inputs  = {},
             const std::initializer_list<CellRef> outputs = {}) {
    const auto made = vm.mintOpcode(kind);
    for (const auto input : inputs) core.bindInput(made, input);
    for (const auto output : outputs) core.bindOutput(made, output);
    return made;
  }
  CellRef number(const std::int64_t value) {
    return arena.makeScalarCell(value);
  }
  /// Writes all of @p to, with @p how as the fifth operand.
  CellRef write(const CellRef to, const CellRef value, const std::int64_t how) {
    return op(OpcodeKind::Value,
              {to, number(0), number(-1), value, number(how)});
  }
  void chain(const std::vector<CellRef> &ops) {
    for (std::size_t i = 1; i < ops.size(); ++i)
      zigzag::expectWritten(
          arena.link(ops[i - 1], core.dims().spin, DimVector::POS, ops[i]));
  }
  void run(const CellRef entry) {
    const auto cursor = vm.spawnCursor(entry, "standing");
    const auto ran    = vm.run(cursor);
    EXPECT_TRUE(ran.success) << ran.errorMessage;
  }
};

using zigzag::vortex::copyStands;

TEST(VortexStandingTest, BacktrackingTakesBackOnlyTheWriteThatDoesNotStand) {
  Harness h;
  const auto stands = h.number(1);
  const auto goes   = h.number(1);
  const auto halt   = h.op(OpcodeKind::Halt);
  const auto entry  = h.op(OpcodeKind::Choice, {halt});
  h.chain({entry, h.write(stands, h.number(2), copyStands),
           h.write(goes, h.number(2), 1), h.op(OpcodeKind::Fail)});
  h.run(entry);
  EXPECT_EQ(h.arena.asInt64(stands), std::optional{std::int64_t{2}});
  EXPECT_EQ(h.arena.asInt64(goes), std::optional{std::int64_t{1}});
  EXPECT_FALSE(h.vm.hasStandingWrites());
}

TEST(VortexStandingTest, TheLatestWriteStandsThroughEveryChoicePoint) {
  Harness h;
  const auto slot  = h.number(1);
  const auto halt  = h.op(OpcodeKind::Halt);
  const auto again = h.op(OpcodeKind::Fail);
  const auto entry = h.op(OpcodeKind::Choice, {halt});
  h.chain({entry, h.write(slot, h.number(2), copyStands),
           h.op(OpcodeKind::Choice, {again}),
           h.write(slot, h.number(3), copyStands), h.op(OpcodeKind::Fail)});
  h.run(entry);
  EXPECT_EQ(h.arena.asInt64(slot), std::optional{std::int64_t{3}});
}

TEST(VortexStandingTest, ACutHandsItsWritesToTheChoicePointThatIsLeft) {
  Harness h;
  const auto slot  = h.number(1);
  const auto depth = h.arena.makeCell();
  const auto halt  = h.op(OpcodeKind::Halt);
  const auto entry = h.op(OpcodeKind::Choice, {halt});
  h.chain({entry, h.op(OpcodeKind::ChoiceDepth, {}, {depth}),
           h.op(OpcodeKind::Choice, {halt}),
           h.write(slot, h.number(2), copyStands),
           h.op(OpcodeKind::Cut, {depth}), h.op(OpcodeKind::Fail)});
  h.run(entry);
  EXPECT_EQ(h.arena.asInt64(slot), std::optional{std::int64_t{2}});
}

TEST(VortexStandingTest, AWriteThatCouldGoCoversNoneThatStands) {
  // The write that goes comes first, and the one that stands keeps its value.
  Harness h;
  const auto slot  = h.number(1);
  const auto halt  = h.op(OpcodeKind::Halt);
  const auto entry = h.op(OpcodeKind::Choice, {halt});
  h.chain({entry, h.write(slot, h.number(2), copyStands),
           h.write(slot, h.number(3), 1), h.op(OpcodeKind::Fail)});
  h.run(entry);
  EXPECT_EQ(h.arena.asInt64(slot), std::optional{std::int64_t{2}});
}

TEST(VortexStandingTest, AValueMadeSinceTheChoicePointIsMadeAgain) {
  Harness h;
  const auto slot  = h.number(1);
  const auto made  = h.arena.makeCell();
  const auto halt  = h.op(OpcodeKind::Halt);
  const auto entry = h.op(OpcodeKind::Choice, {halt});
  h.chain({entry, h.op(OpcodeKind::Add, {h.number(20), h.number(22)}, {made}),
           h.write(slot, made, copyStands), h.op(OpcodeKind::Fail)});
  h.run(entry);
  EXPECT_EQ(h.arena.asInt64(slot), std::optional{std::int64_t{42}});
}

} // namespace
