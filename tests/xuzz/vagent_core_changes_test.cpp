/**
 * @file vagent_core_changes_test.cpp
 * @brief Tests for the Vortex VM and arena changes vagent depends on:
 * #ChoiceDepth (P1), optional Dewey tracking (P12), trail clearing (P13) and
 * handle operands (P16).
 */
#include <gtest/gtest.h>

#include <cstdint>
#include <initializer_list>
#include <vector>

#include "common/xanadu/store.hpp"
#include "common/xanadu/vortex/vortex_core.hpp"
#include "common/xanadu/vortex/vortex_stdlib.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"

namespace {

using zigzag::ArenaManifold;
using zigzag::CellRef;
using zigzag::DimRef;
using zigzag::noCell;
using namespace zigzag::vortex;

// Bound on steps per program so a wiring mistake fails the test, not hangs it.
constexpr int maxTestSteps = 64;

struct Harness {
  ArenaManifold arena;
  VortexCore core{arena};
  VortexVM vm{core};
  VortexStdLib stdlib{core, vm};

  CellRef chain(std::initializer_list<CellRef> ops) {
    CellRef prev = noCell;
    CellRef head = noCell;
    for (const CellRef op : ops) {
      if (head == noCell) {
        head = op;
      }
      if (prev != noCell) {
        EXPECT_TRUE(arena.link(prev, core.dims().spin, false, op));
      }
      prev = op;
    }
    return head;
  }

  CellRef depthOp(CellRef out) {
    const CellRef op = vm.mintOpcode(OpcodeKind::ChoiceDepth);
    core.bindOutput(op, out);
    return op;
  }

  CellRef choiceOp(CellRef alt) {
    const CellRef op = vm.mintOpcode(OpcodeKind::Choice);
    core.bindInput(op, alt);
    return op;
  }

  CellRef cutOp(CellRef depthCell) {
    const CellRef op = vm.mintOpcode(OpcodeKind::Cut);
    core.bindInput(op, depthCell);
    return op;
  }

  CellRef unifyOp(CellRef var, CellRef value) {
    const CellRef op = vm.mintOpcode(OpcodeKind::Unify);
    core.bindInput(op, var);
    core.bindInput(op, value);
    return op;
  }

  CellRef op(OpcodeKind kind, std::initializer_list<CellRef> in,
             std::initializer_list<CellRef> out = {}) {
    const CellRef o = vm.mintOpcode(kind);
    for (const CellRef c : in) core.bindInput(o, c);
    for (const CellRef c : out) core.bindOutput(o, c);
    return o;
  }

  CellRef intCell(std::int64_t v) { return arena.makeScalarCell(v); }

  // The value of a cell naming `target`, the form #Point reads.
  CellRef refTo(CellRef target) { return arena.makeReference(target).value(); }

  void runAll(CellRef cursor) {
    for (int i = 0; i < maxTestSteps; ++i) {
      if (!vm.getCursorOpcode(cursor) || !vm.step(cursor).success) {
        break;
      }
    }
  }
};

std::int64_t asInt(const std::optional<CellValue> &v) {
  EXPECT_TRUE(v.has_value());
  return std::get<std::int64_t>(v.value());
}

TEST(VagentCoreChanges, ChoiceDepthReportsNestingAndCutRestoresIt) {
  Harness h;
  const CellRef d0 = h.arena.makeCell();
  const CellRef d1 = h.arena.makeCell();
  const CellRef d2 = h.arena.makeCell();
  const CellRef x  = h.stdlib.makeVar();
  const CellRef v  = h.arena.makeCell("kept");

  const CellRef alt = h.vm.mintOpcode(OpcodeKind::Halt);
  const CellRef one = h.arena.makeScalarCell(static_cast<std::int64_t>(1));
  const CellRef head =
      h.chain({h.depthOp(d0), h.choiceOp(alt), h.depthOp(d1), h.choiceOp(alt),
               h.depthOp(d2), h.unifyOp(x, v), h.cutOp(one)});

  h.runAll(h.vm.spawnCursor(head));

  EXPECT_EQ(asInt(h.core.render(d0)), 0);
  EXPECT_EQ(asInt(h.core.render(d1)), 1);
  EXPECT_EQ(asInt(h.core.render(d2)), 2);
  EXPECT_EQ(h.vm.choiceDepth(), 1u);
  const auto resolved = h.stdlib.deref(x);
  ASSERT_TRUE(resolved);
  EXPECT_EQ(h.arena.textOf(*resolved), "kept");
}

TEST(VagentCoreChanges, BoundedStatementLeavesNoChoicePointAndKeepsWrites) {
  Harness h;
  const CellRef d  = h.arena.makeCell();
  const CellRef x  = h.stdlib.makeVar();
  const CellRef v  = h.arena.makeCell("one");
  const CellRef sf = h.vm.mintOpcode(OpcodeKind::Halt);

  const CellRef head = h.chain({h.depthOp(d), h.choiceOp(sf), h.unifyOp(x, v),
                                h.cutOp(d), h.vm.mintOpcode(OpcodeKind::Halt)});
  h.runAll(h.vm.spawnCursor(head));

  EXPECT_EQ(h.vm.choiceDepth(), 0u);
  const auto resolved = h.stdlib.deref(x);
  ASSERT_TRUE(resolved);
  EXPECT_EQ(h.arena.textOf(*resolved), "one");
}

TEST(VagentCoreChanges, FailedBoundedStatementUndoesOnlyItsOwnWrites) {
  Harness h;
  const CellRef d     = h.arena.makeCell();
  const CellRef early = h.stdlib.makeVar();
  const CellRef own   = h.stdlib.makeVar();
  const CellRef a     = h.arena.makeCell("a");
  const CellRef b     = h.arena.makeCell("b");
  const CellRef sf    = h.vm.mintOpcode(OpcodeKind::Halt);

  const CellRef head =
      h.chain({h.unifyOp(early, a), h.depthOp(d), h.choiceOp(sf),
               h.unifyOp(own, b), h.vm.mintOpcode(OpcodeKind::Fail)});
  const CellRef cur = h.vm.spawnCursor(head);
  h.runAll(cur);

  EXPECT_EQ(h.vm.getCursorOpcode(cur), sf);
  EXPECT_EQ(h.vm.choiceDepth(), 0u);
  const auto resolved = h.stdlib.deref(early);
  ASSERT_TRUE(resolved);
  EXPECT_EQ(h.arena.textOf(*resolved), "a");
  EXPECT_TRUE(h.stdlib.isVar(own));
}

TEST(VagentCoreChanges, DeweyPathStaysOutOfChoicePointsWhenTrackingIsOff) {
  Harness h;
  const CellRef alt = h.vm.mintOpcode(OpcodeKind::Nop);
  const CellRef cur = h.vm.spawnCursor(alt);

  EXPECT_EQ(h.vm.setDeweyTracking(false), &h.vm);
  constexpr std::size_t pushes = 5;
  for (std::size_t i = 0; i < pushes; ++i) {
    h.vm.pushChoicePoint(cur, alt);
  }

  EXPECT_TRUE(h.vm.currentDeweyPath().empty());
  ASSERT_EQ(h.vm.choiceDepth(), pushes);
  for (const auto &cp : h.vm.choiceStack()) {
    EXPECT_TRUE(cp.deweyPath.empty());
  }
  EXPECT_TRUE(h.vm.backtrack(cur));
  EXPECT_TRUE(h.vm.currentDeweyPath().empty());
}

TEST(VagentCoreChanges, DeweyPathIsMaintainedWhenEnabled) {
  Harness h;
  const CellRef alt = h.vm.mintOpcode(OpcodeKind::Nop);
  const CellRef cur = h.vm.spawnCursor(alt);

  EXPECT_FALSE(h.vm.deweyTracking());
  EXPECT_EQ(h.vm.setDeweyTracking(true), &h.vm);
  EXPECT_TRUE(h.vm.deweyTracking());
  constexpr std::size_t pushes = 3;
  for (std::size_t i = 0; i < pushes; ++i) {
    h.vm.pushChoicePoint(cur, alt);
  }

  EXPECT_EQ(h.vm.currentDeweyPath().size(), pushes);
  EXPECT_EQ(h.vm.choiceStack().back().deweyPath.size(), pushes);
  EXPECT_EQ(h.vm.currentDeweyKey(), "0.0.0");
}

TEST(VagentCoreChanges, DiscardingTheOnlyMarkClearsTheTrail) {
  ArenaManifold arena;
  const CellRef a  = arena.makeCell("a");
  const CellRef b  = arena.makeCell("b");
  const DimRef dim = arena.ensureDimension("d.test");
  const auto mark  = arena.mark();
  EXPECT_TRUE(arena.link(a, dim, false, b));
  EXPECT_GT(arena.trailSize(), 0u);

  EXPECT_TRUE(arena.discard(mark).has_value());

  EXPECT_EQ(arena.outstandingMarks(), 0u);
  EXPECT_EQ(arena.trailSize(), 0u);
  EXPECT_EQ(arena.linked(a, dim, false), b);
}

TEST(VagentCoreChanges, InnerDiscardKeepsTrailForTheOuterRelease) {
  ArenaManifold arena;
  const CellRef a  = arena.makeCell("a");
  const CellRef b  = arena.makeCell("b");
  const DimRef dim = arena.ensureDimension("d.test");

  const auto outer = arena.mark();
  const auto inner = arena.mark();
  EXPECT_TRUE(arena.link(a, dim, false, b));
  const std::size_t trailed = arena.trailSize();
  EXPECT_GT(trailed, 0u);

  EXPECT_TRUE(arena.discard(inner).has_value());
  EXPECT_EQ(arena.trailSize(), trailed);

  EXPECT_TRUE(arena.release(outer).has_value());
  EXPECT_FALSE(arena.linked(a, dim, false));
  EXPECT_EQ(arena.trailSize(), 0u);
}

// The VM reads one reference, an operand's slot, and does not follow a
// second: a #Point that outputs into an operation's own input slot is how a
// program makes that operation read a cell named at run time.
TEST(VagentCoreChanges, PointRebindsAnOperandSlotAndLeavesItsTargetAlone) {
  Harness h;
  const CellRef a    = h.intCell(40);
  const CellRef b    = h.intCell(100);
  const CellRef two  = h.intCell(2);
  const CellRef out1 = h.arena.makeCell();
  const CellRef out2 = h.arena.makeCell();

  const CellRef add1  = h.op(OpcodeKind::Add, {h.arena.makeCell(), two}, {out1});
  const CellRef add2  = h.op(OpcodeKind::Add, {h.arena.makeCell(), two}, {out2});
  const CellRef slot1 = h.core.rawWingSlotsOf(add1).front();
  const CellRef slot2 = h.core.rawWingSlotsOf(add2).front();

  const CellRef head = h.chain({
      h.op(OpcodeKind::Point, {h.refTo(a)}, {slot1}),
      add1,
      h.op(OpcodeKind::Point, {h.refTo(b)}, {slot2}),
      add2,
  });
  h.runAll(h.vm.spawnCursor(head));

  EXPECT_EQ(asInt(h.core.render(out1)), 42);
  EXPECT_EQ(asInt(h.core.render(out2)), 102);
  // #Point rebound each slot rather than writing through it.
  EXPECT_EQ(h.arena.handleTarget(slot1), a);
  EXPECT_EQ(h.arena.handleTarget(slot2), b);
  EXPECT_EQ(h.arena.asInt64(a), 40);
  EXPECT_EQ(h.arena.asInt64(b), 100);
}

TEST(VagentCoreChanges, HandleCellHasNoInt64ForOperandFallbackToMisread) {
  Harness h;
  const CellRef handle = h.arena.makeCell();
  const CellRef target = h.intCell(7);
  ASSERT_TRUE(
      h.arena.setValueBits(handle, xanadu::ValueKind::OpHandle, target));
  EXPECT_FALSE(h.arena.asInt64(handle).has_value());
  EXPECT_EQ(h.arena.handleTarget(handle), target);
}

TEST(VagentCoreChanges, SlotsPointedAtARunTimeMintedCellWorkForValueLinkAndEq) {
  Harness h;
  const CellRef empty  = h.arena.makeCell();
  const CellRef minted = h.arena.makeCell();
  const CellRef other  = h.arena.makeCell("other");
  const CellRef text   = h.arena.makeCell("hello");
  const CellRef zero   = h.intCell(0);
  const CellRef whole  = h.intCell(-1);
  const CellRef pos    = h.intCell(1);
  const DimRef dim     = h.arena.ensureDimension("d.test");
  const CellRef eqOut  = h.arena.makeCell();

  // Value on an empty cell with length 0 mints a cell and outputs its ref:
  // the compiler's alloc, and the only way to get a ref nobody wired in.
  const CellRef value =
      h.op(OpcodeKind::Value, {h.arena.makeCell(), zero, whole, text});
  const CellRef link =
      h.op(OpcodeKind::Link, {h.arena.makeCell(), dim, pos, other});
  const CellRef eq = h.op(OpcodeKind::Eq, {h.arena.makeCell(), text}, {eqOut});
  const auto slotOf = [&h](const CellRef op) {
    return h.core.rawWingSlotsOf(op).front();
  };

  const CellRef head = h.chain({
      h.op(OpcodeKind::Value, {empty, zero, zero}, {minted}),
      h.op(OpcodeKind::Point, {minted}, {slotOf(value)}),
      value,
      h.op(OpcodeKind::Point, {minted}, {slotOf(link)}),
      link,
      h.op(OpcodeKind::Point, {minted}, {slotOf(eq)}),
      eq,
  });
  h.runAll(h.vm.spawnCursor(head));

  const auto target = h.arena.handleTarget(slotOf(value));
  ASSERT_TRUE(target.has_value());
  EXPECT_NE(*target, empty);
  EXPECT_EQ(h.arena.handleTarget(slotOf(link)), target);
  EXPECT_EQ(h.arena.handleTarget(slotOf(eq)), target);
  EXPECT_TRUE(h.arena.contains(*target));
  EXPECT_EQ(h.arena.textOf(*target), "hello");
  EXPECT_EQ(h.arena.linked(*target, dim, false), other);
  const auto equal = h.core.render(eqOut);
  ASSERT_TRUE(equal);
  EXPECT_TRUE(std::get<bool>(*equal));
}

TEST(VagentCoreChanges, HandleLocalSurvivesPromotionWithTargetRemapped) {
  Harness h;
  const CellRef target = h.intCell(7);
  const CellRef handle = h.arena.makeCell();
  h.runAll(h.vm.spawnCursor(
      h.chain({h.op(OpcodeKind::Point, {h.refTo(target)}, {handle})})));

  xanadu::Store store;
  auto at             = store.sliceGenesis(xanadu::MicroversionId{});
  const auto promoted = zigzag::promote(store, at, h.arena, handle);
  ASSERT_TRUE(promoted.has_value());

  const auto fold      = store.rebuildManifold(promoted->version);
  const auto realLocal = fold.handleTarget(promoted->cells.front());
  ASSERT_TRUE(realLocal.has_value());
  EXPECT_FALSE(zigzag::isEphemeral(*realLocal));
  EXPECT_EQ(fold.asInt64(*realLocal), 7);

  // Resumed: a new arena over the promoted fold reads through the same handle
  // to the remapped target, not to whatever the old ref names there.
  const ArenaManifold resumed(&fold, store);
  const CellRef resumedHandle = promoted->cells.front();
  EXPECT_EQ(resumed.handleTarget(resumedHandle), realLocal);
  EXPECT_EQ(resumed.asInt64(*realLocal), 7);
}

TEST(VagentCoreChanges, ProgramsWithoutHandlesBehaveAsBefore) {
  Harness h;
  const CellRef x   = h.intCell(40);
  const CellRef two = h.intCell(2);
  const CellRef out = h.arena.makeCell();
  h.runAll(h.vm.spawnCursor(h.chain({h.op(OpcodeKind::Add, {x, two}, {out})})));
  EXPECT_EQ(asInt(h.core.render(out)), 42);
}

} // namespace
