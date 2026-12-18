/**
 * @file vortex_logic_test.cpp
 * @brief Unit tests and benchmarks for the Vlog Vortex Extension & std:logic.
 */
#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <chrono>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "../support/vortex_abi_fixture.hpp"
#include "common/xanadu/store.hpp"
#include "common/xanadu/system_docs.hpp"
#include "common/xanadu/vortex/program_export.hpp"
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

struct LogicHarness {
  ArenaManifold arena;
  VortexCore core{arena};
  VortexVM vm{core};
  VortexStdLib stdlib{core, vm};
};

/// The harness of the tests that call routines, through the module ABI.
struct AbiLogicHarness {
  test_support::AbiFixture abi;
  ArenaManifold &arena = abi.arena;
  VortexCore &core     = abi.core;
  VortexVM &vm         = abi.vm;
  VortexStdLib &stdlib = abi.stdlib;
};

TEST(VortexLogicTest, GenesisMintsDClauseDimension) {
  LogicHarness h;
  EXPECT_NE(h.core.dims().clause, noCell);
  EXPECT_TRUE(h.core.arena().contains(h.core.dims().clause));
  EXPECT_EQ(h.core.arena().textOf(h.core.dims().clause), "d.clause");
}

TEST(VortexLogicTest, PruneCursorsUnlinksDeadTwins) {
  LogicHarness h;
  // §5.2: dead twins earlier incarnations left on home+d.cursors unlink,
  // with the predecessor repair keeping the surviving cursor reachable.
  const CellRef op = h.vm.mintOpcode(OpcodeKind::New);
  const CellRef c1 = h.vm.spawnCursor(op, "one");
  const CellRef c2 = h.vm.spawnCursor(op, "two");
  const CellRef c3 = h.vm.spawnCursor(op, "three");
  EXPECT_EQ(h.vm.activeCursors(), (std::vector<CellRef>{c1, c2, c3}));
  h.vm.pruneCursors(c3);
  EXPECT_EQ(h.vm.activeCursors(), (std::vector<CellRef>{c3}));
  // Idempotent, and keeping a mid-rank cursor repairs both sides.
  h.vm.pruneCursors(c3);
  EXPECT_EQ(h.vm.activeCursors().size(), 1u);
  const CellRef c4 = h.vm.spawnCursor(op, "four");
  const CellRef c5 = h.vm.spawnCursor(op, "five");
  EXPECT_EQ(h.vm.activeCursors(), (std::vector<CellRef>{c3, c4, c5}));
  h.vm.pruneCursors(c4);
  EXPECT_EQ(h.vm.activeCursors(), (std::vector<CellRef>{c4}));
}

TEST(VortexLogicTest, OpcodeUnifyAtomsAndScalarNumbers) {
  LogicHarness h;

  // 1. Atoms: same content succeeds
  CellRef a1 = h.core.arena().makeCell("cat");
  CellRef a2 = h.core.arena().makeCell("cat");
  CellRef a3 = h.core.arena().makeCell("dog");

  CellRef op1  = h.vm.mintOpcode(OpcodeKind::Unify);
  CellRef out1 = h.core.arena().makeCell();
  h.core.bindInput(op1, a1);
  h.core.bindInput(op1, a2);
  h.core.bindOutput(op1, out1);

  CellRef cur1 = h.vm.spawnCursor(op1);
  auto res1    = h.vm.step(cur1);
  EXPECT_TRUE(res1.success);
  EXPECT_EQ(h.core.render(out1), CellValue(true));

  // Atoms: differing content fails
  CellRef op2  = h.vm.mintOpcode(OpcodeKind::Unify);
  CellRef out2 = h.core.arena().makeCell();
  h.core.bindInput(op2, a1);
  h.core.bindInput(op2, a3);
  h.core.bindOutput(op2, out2);

  CellRef cur2 = h.vm.spawnCursor(op2);
  auto res2    = h.vm.step(cur2);
  EXPECT_TRUE(res2.success);
  EXPECT_EQ(h.core.render(out2), CellValue(false));

  // 2. Numbers: 64-bit bit equality
  CellRef n1 = h.core.arena().makeScalarCell(static_cast<std::int64_t>(42));
  CellRef n2 = h.core.arena().makeScalarCell(static_cast<std::int64_t>(42));
  CellRef n3 = h.core.arena().makeScalarCell(static_cast<std::int64_t>(99));

  CellRef op3  = h.vm.mintOpcode(OpcodeKind::Unify);
  CellRef out3 = h.core.arena().makeCell();
  h.core.bindInput(op3, n1);
  h.core.bindInput(op3, n2);
  h.core.bindOutput(op3, out3);

  CellRef cur3 = h.vm.spawnCursor(op3);
  h.vm.step(cur3);
  EXPECT_EQ(h.core.render(out3), CellValue(true));

  CellRef op4  = h.vm.mintOpcode(OpcodeKind::Unify);
  CellRef out4 = h.core.arena().makeCell();
  h.core.bindInput(op4, n1);
  h.core.bindInput(op4, n3);
  h.core.bindOutput(op4, out4);

  CellRef cur4 = h.vm.spawnCursor(op4);
  h.vm.step(cur4);
  EXPECT_EQ(h.core.render(out4), CellValue(false));
}

TEST(VortexLogicTest, OpcodeMakeVarAndIsVar) {
  LogicHarness h;

  // Mint var via opcode
  CellRef opVar  = h.vm.mintOpcode(OpcodeKind::MakeVar);
  CellRef outVar = h.core.arena().makeCell();
  h.core.bindOutput(opVar, outVar);

  CellRef cur1 = h.vm.spawnCursor(opVar);
  h.vm.step(cur1);
  auto varVal = h.core.render(outVar).value();
  ASSERT_TRUE(std::holds_alternative<std::int64_t>(varVal));
  CellRef varCell = static_cast<CellRef>(std::get<std::int64_t>(varVal));
  EXPECT_NE(varCell, noCell);

  // Check is_var on the newly minted var
  CellRef opIsVar  = h.vm.mintOpcode(OpcodeKind::IsVar);
  CellRef outIsVar = h.core.arena().makeCell();
  h.core.bindInput(opIsVar, varCell);
  h.core.bindOutput(opIsVar, outIsVar);

  CellRef cur2 = h.vm.spawnCursor(opIsVar);
  h.vm.step(cur2);
  EXPECT_EQ(h.core.render(outIsVar), CellValue(true));

  // Check is_var on an atom (should be false)
  CellRef atom      = h.core.arena().makeCell("not_a_var");
  CellRef opIsVar2  = h.vm.mintOpcode(OpcodeKind::IsVar);
  CellRef outIsVar2 = h.core.arena().makeCell();
  h.core.bindInput(opIsVar2, atom);
  h.core.bindOutput(opIsVar2, outIsVar2);

  CellRef cur3 = h.vm.spawnCursor(opIsVar2);
  h.vm.step(cur3);
  EXPECT_EQ(h.core.render(outIsVar2), CellValue(false));
}

TEST(VortexLogicTest, CursorOpcodeAbsenceSurvivesAnUncachedVm) {
  LogicHarness h;
  const auto opcode = h.vm.mintOpcode(OpcodeKind::Nop);
  const auto cursor = h.vm.spawnCursor(opcode);
  VortexVM uncached(h.core);
  EXPECT_EQ(uncached.getCursorOpcode(cursor), opcode);
  EXPECT_THROW(h.vm.setCursorOpcode(cursor, CellRef{0}), std::invalid_argument);
  h.vm.setCursorOpcode(cursor, std::nullopt);
  EXPECT_FALSE(h.vm.getCursorOpcode(cursor));
  EXPECT_FALSE(uncached.getCursorOpcode(cursor));
  const auto finished = h.vm.run(cursor);
  EXPECT_TRUE(finished.success);
  EXPECT_EQ(finished.errorMessage, "Finished");
}

TEST(VortexLogicTest, InvalidSerializedOpcodeKindsAreNotDecoded) {
  LogicHarness h;
  const auto negative = h.arena.makeScalarCell(std::int64_t{-1});
  const auto tooLarge = h.arena.makeScalarCell(
      static_cast<std::int64_t>(zigzag::vortex::opcodeCount));

  EXPECT_FALSE(h.vm.getOpcodeKind(negative));
  EXPECT_FALSE(h.vm.getOpcodeKind(tooLarge));
}

TEST(VortexLogicTest, OpcodeMakeTermAndDeref) {
  LogicHarness h;

  CellRef arg1 = h.core.arena().makeCell("apple");
  CellRef arg2 = h.core.arena().makeCell("banana");

  // MakeTerm "fruit"(apple, banana)
  CellRef functorCell = h.core.arena().makeCell("fruit");
  CellRef opTerm      = h.vm.mintOpcode(OpcodeKind::MakeTerm);
  CellRef outTerm     = h.core.arena().makeCell();
  h.core.bindInput(opTerm, functorCell);
  h.core.bindInput(opTerm, arg1);
  h.core.bindInput(opTerm, arg2);
  h.core.bindOutput(opTerm, outTerm);

  CellRef cur1 = h.vm.spawnCursor(opTerm);
  h.vm.step(cur1);
  CellRef termRef = static_cast<CellRef>(
      std::get<std::int64_t>(h.core.render(outTerm).value()));
  EXPECT_NE(termRef, noCell);
  EXPECT_EQ(h.stdlib.functorOf(termRef).value(), "fruit");

  auto args = h.stdlib.argumentsOf(termRef);
  ASSERT_EQ(args.size(), 2u);
  EXPECT_EQ(h.core.arena().textOf(args[0]), "apple");
  EXPECT_EQ(h.core.arena().textOf(args[1]), "banana");

  // Unify var X with termRef
  CellRef x = h.stdlib.makeVar();
  EXPECT_TRUE(h.stdlib.unify(x, termRef));
  EXPECT_EQ(h.stdlib.deref(x), std::optional<CellRef>{termRef});
}

TEST(VortexLogicTest, ChoiceAndFailBacktracking) {
  LogicHarness h;

  CellRef x = h.stdlib.makeVar();

  CellRef opChoice = h.vm.mintOpcode(OpcodeKind::Choice);
  CellRef opUnify1 = h.vm.mintOpcode(OpcodeKind::Unify);
  CellRef opFail   = h.vm.mintOpcode(OpcodeKind::Fail);
  CellRef opAlt    = h.vm.mintOpcode(OpcodeKind::Unify);
  CellRef opHalt   = h.vm.mintOpcode(OpcodeKind::Halt);

  // Link spin: opChoice -> opUnify1 -> opFail
  EXPECT_TRUE(
      h.core.arena().link(opChoice, h.core.dims().spin, false, opUnify1));
  EXPECT_TRUE(h.core.arena().link(opUnify1, h.core.dims().spin, false, opFail));
  // alt branch: opAlt -> opHalt
  EXPECT_TRUE(h.core.arena().link(opAlt, h.core.dims().spin, false, opHalt));

  // Bind inputs
  h.core.bindInput(opChoice, opAlt);

  CellRef valFirst = h.core.arena().makeCell("first");
  h.core.bindInput(opUnify1, x);
  h.core.bindInput(opUnify1, valFirst);

  CellRef valSecond = h.core.arena().makeCell("second");
  h.core.bindInput(opAlt, x);
  h.core.bindInput(opAlt, valSecond);

  CellRef cursor = h.vm.spawnCursor(opChoice);

  // Step 1: Choice point recorded
  h.vm.step(cursor);
  EXPECT_EQ(h.vm.choiceDepth(), 1u);
  EXPECT_EQ(h.vm.getCursorOpcode(cursor), opUnify1);

  // Step 2: X unifies with "first"
  h.vm.step(cursor);
  EXPECT_EQ(h.core.arena().textOf(h.stdlib.deref(x).value()), "first");
  EXPECT_EQ(h.vm.getCursorOpcode(cursor), opFail);

  // Step 3: #FAIL triggers backtrack to opAlt, X reverts to unbound!
  h.vm.step(cursor);
  EXPECT_TRUE(h.stdlib.isVar(x));
  EXPECT_EQ(h.vm.getCursorOpcode(cursor), opAlt);
  EXPECT_EQ(h.vm.choiceDepth(), 0u);

  // Step 4: Alt branch executes, unifying X with "second"
  h.vm.step(cursor);
  EXPECT_EQ(h.core.arena().textOf(h.stdlib.deref(x).value()), "second");
}

TEST(VortexLogicTest, ChoiceRequiresAValidAlternativeBeforeRecording) {
  const auto checkRejectedChoice = [](const bool bindAlternative,
                                      const std::int64_t alternative) {
    LogicHarness h;
    const auto choice = h.vm.mintOpcode(OpcodeKind::Choice);
    if (bindAlternative) {
      const auto target = h.core.arena().makeScalarCell(alternative);
      h.core.bindInput(choice, target);
    }
    const auto cursor = h.vm.spawnCursor(choice);

    const auto result = h.vm.step(cursor);
    EXPECT_FALSE(result.success);
    EXPECT_THAT(result.errorMessage,
                ::testing::HasSubstr("valid alternative opcode"));
    EXPECT_EQ(h.vm.choiceDepth(), 0U);
    EXPECT_EQ(h.vm.getCursorOpcode(cursor), choice);
    EXPECT_EQ(h.arena.outstandingMarks(), 0U);
  };

  checkRejectedChoice(false, 0);
  // A cell holding a small number, noCell (0) included, decodes as that
  // opcode (0 is Add), the reading BranchFalseCell's operand has always had,
  // so a negative number is what stands for "not an instruction" here.
  checkRejectedChoice(true, -1);
}

TEST(VortexLogicTest, AnonymousChoicePointRemainsBacktrackable) {
  LogicHarness h;
  const auto alternative = h.vm.mintOpcode(OpcodeKind::Halt);

  h.vm.pushChoicePoint(std::nullopt, alternative);
  ASSERT_EQ(h.vm.choiceDepth(), 1U);
  EXPECT_FALSE(h.vm.choiceStack().back().cursor);
  EXPECT_TRUE(h.vm.backtrack(std::nullopt));
  EXPECT_EQ(h.vm.choiceDepth(), 0U);
  EXPECT_EQ(h.arena.outstandingMarks(), 0U);
}

TEST(VortexLogicTest, BacktrackStopsAtForeignCursorChoicePoint) {
  LogicHarness h;
  const auto altOp = h.vm.mintOpcode(OpcodeKind::Halt);
  const auto curA  = h.vm.spawnCursor(altOp, "a");
  const auto curB  = h.vm.spawnCursor(altOp, "b");

  h.vm.pushChoicePoint(curA, altOp); // A's own point, below
  h.vm.pushChoicePoint(curB, altOp); // foreign point, on top
  const auto marksBefore = h.arena.outstandingMarks();
  ASSERT_EQ(marksBefore, 2U);
  ASSERT_EQ(h.vm.choiceDepth(), 2U);

  // A's backtrack must stop at B's point: not consumed, mark not leaked.
  EXPECT_FALSE(h.vm.backtrack(curA));
  EXPECT_EQ(h.vm.choiceDepth(), 2U);
  EXPECT_EQ(h.arena.outstandingMarks(), marksBefore);

  // B's own backtrack consumes it and releases its mark.
  EXPECT_TRUE(h.vm.backtrack(curB));
  EXPECT_EQ(h.vm.choiceDepth(), 1U);
  EXPECT_EQ(h.arena.outstandingMarks(), 1U);

  // A's point is then reachable and drains cleanly.
  EXPECT_TRUE(h.vm.backtrack(curA));
  EXPECT_EQ(h.vm.choiceDepth(), 0U);
  EXPECT_EQ(h.arena.outstandingMarks(), 0U);
}

TEST(VortexLogicTest, DetachedChoicePointsStayIsolatedBothDirections) {
  LogicHarness h;
  const auto altOp = h.vm.mintOpcode(OpcodeKind::Halt);
  const auto cur   = h.vm.spawnCursor(altOp, "run");

  // A cursor-owned point below, a detached point on top: the cursor's
  // backtrack must not consume the detached point — its mark sits
  // under allocations the run may already have minted.
  h.vm.pushChoicePoint(cur, altOp);
  h.vm.pushChoicePoint(std::nullopt, altOp);
  ASSERT_EQ(h.vm.choiceDepth(), 2U);
  EXPECT_FALSE(h.vm.backtrack(cur));
  EXPECT_EQ(h.vm.choiceDepth(), 2U);

  // The detached point unwinds itself, then the cursor's own is
  // reachable again.
  EXPECT_TRUE(h.vm.backtrack(std::nullopt));
  EXPECT_TRUE(h.vm.backtrack(cur));
  EXPECT_EQ(h.vm.choiceDepth(), 0U);
  EXPECT_EQ(h.arena.outstandingMarks(), 0U);

  // The mirror: a detached backtrack must not eat a cursor-owned top.
  h.vm.pushChoicePoint(cur, altOp);
  EXPECT_FALSE(h.vm.backtrack(std::nullopt));
  EXPECT_EQ(h.vm.choiceDepth(), 1U);
  EXPECT_TRUE(h.vm.backtrack(cur));
  EXPECT_EQ(h.vm.choiceDepth(), 0U);
  EXPECT_EQ(h.arena.outstandingMarks(), 0U);
}

TEST(VortexLogicTest, DisposeCursorUnlinksTheRankAndForgetsThePc) {
  LogicHarness h;
  const auto altOp = h.vm.mintOpcode(OpcodeKind::Halt);
  const auto keep  = h.vm.spawnCursor(altOp, "keep");
  const auto spec  = h.vm.spawnCursor(altOp, "speculative");
  ASSERT_EQ(h.vm.activeCursors().size(), 2U);

  h.vm.disposeCursor(spec);
  const auto live = h.vm.activeCursors();
  ASSERT_EQ(live.size(), 1U);
  EXPECT_EQ(live.front(), keep);
  EXPECT_FALSE(h.vm.getCursorOpcode(spec).has_value());
  // The surviving cursor is untouched.
  EXPECT_TRUE(h.vm.getCursorOpcode(keep).has_value());
}

TEST(VortexLogicTest, MemoKeyLookupDistinguishesEmptyKeyFromMiss) {
  LogicHarness h;
  const auto unregistered = h.vm.mintOpcode(OpcodeKind::Add);
  const auto emptyKeyOp   = h.vm.mintOpcode(OpcodeKind::Add);

  EXPECT_FALSE(h.vm.getMemoKey(unregistered));
  ASSERT_TRUE(h.vm.enableMemoization(emptyKeyOp, ""));
  ASSERT_TRUE(h.vm.getMemoKey(emptyKeyOp));
  EXPECT_TRUE(h.vm.getMemoKey(emptyKeyOp)->empty());
}

TEST(VortexLogicTest, CutPrunesInnerChoicePoints) {
  LogicHarness h;

  CellRef dummyAlt = h.vm.mintOpcode(OpcodeKind::Nop);
  CellRef cursor   = h.vm.spawnCursor(dummyAlt);

  h.vm.pushChoicePoint(cursor, dummyAlt);
  h.vm.pushChoicePoint(cursor, dummyAlt);
  h.vm.pushChoicePoint(cursor, dummyAlt);
  EXPECT_EQ(h.vm.choiceDepth(), 3u);

  // Cut down to depth 1
  h.vm.cut(1);
  EXPECT_EQ(h.vm.choiceDepth(), 1u);

  // Cut down to depth 0
  h.vm.cut(0);
  EXPECT_EQ(h.vm.choiceDepth(), 0u);
}

TEST(VortexLogicTest, ChoiceDepthReadsTheCurrentRuntimeBarrier) {
  LogicHarness h;
  const auto op     = h.vm.mintOpcode(OpcodeKind::ChoiceDepth);
  const auto output = h.core.arena().makeCell();
  h.core.bindOutput(op, output);
  const auto alternative = h.vm.mintOpcode(OpcodeKind::Nop);
  const auto cursor      = h.vm.spawnCursor(op);

  ASSERT_TRUE(h.vm.step(cursor).success);
  EXPECT_EQ(h.core.render(output), CellValue(std::int64_t{0}));
  h.vm.pushChoicePoint(cursor, alternative);
  h.vm.pushChoicePoint(cursor, alternative);
  h.vm.setCursorOpcode(cursor, op);
  ASSERT_TRUE(h.vm.step(cursor).success);
  EXPECT_EQ(h.core.render(output), CellValue(std::int64_t{2}));
  EXPECT_EQ(h.vm.choiceDepth(), 2U);
  h.vm.clearChoicePoints();
}

TEST(VortexLogicTest, RecordedBarrierCutsStatementChoicesButKeepsTheCaller) {
  LogicHarness h;
  const auto depth = h.vm.mintOpcode(OpcodeKind::ChoiceDepth);
  const auto saved = h.core.arena().makeCell();
  h.core.bindOutput(depth, saved);
  const auto choose = h.vm.mintOpcode(OpcodeKind::Choice);
  const auto cut    = h.vm.mintOpcode(OpcodeKind::Cut);
  h.core.bindInput(cut, saved);
  ASSERT_TRUE(h.core.arena().link(depth, h.core.dims().spin, false, choose));
  ASSERT_TRUE(h.core.arena().link(choose, h.core.dims().spin, false, cut));
  const auto alternative = h.vm.mintOpcode(OpcodeKind::Nop);
  h.core.bindInput(choose, alternative);
  const auto cursor = h.vm.spawnCursor(depth);

  h.vm.pushChoicePoint(cursor, alternative);
  ASSERT_TRUE(h.vm.step(cursor).success);
  ASSERT_TRUE(h.vm.step(cursor).success);
  EXPECT_EQ(h.vm.choiceDepth(), 2U);
  ASSERT_TRUE(h.vm.step(cursor).success);
  EXPECT_EQ(h.vm.choiceDepth(), 1U);
  h.vm.clearChoicePoints();
}

// OAF-3: the floor is read inside cut(), so a barrier-0 Cut cannot pop the
// choice points an enclosing call or stream left below it.
TEST(VortexLogicTest, CutFloorClampsEveryBarrierAndRestores) {
  LogicHarness h;
  EXPECT_EQ(h.vm.cutFloor(), 0U);
  const auto alternative = h.vm.mintOpcode(OpcodeKind::Nop);
  const auto cursor      = h.vm.spawnCursor(alternative);
  for (int index = 0; index < 3; ++index)
    h.vm.pushChoicePoint(cursor, alternative);
  const auto marks = h.arena.outstandingMarks();
  EXPECT_EQ(h.vm.setCutFloor(2), &h.vm);
  EXPECT_EQ(h.vm.cutFloor(), 2U);

  const auto cut = h.vm.mintOpcode(OpcodeKind::Cut);
  h.core.bindInput(cut, h.arena.makeScalarCell(std::int64_t{0}));
  h.vm.setCursorOpcode(cursor, cut);
  ASSERT_TRUE(h.vm.step(cursor).success);
  EXPECT_EQ(h.vm.choiceDepth(), 2U);
  EXPECT_EQ(h.arena.outstandingMarks(), marks - 1);
  h.vm.clearChoicePoints();
  EXPECT_EQ(h.vm.choiceDepth(), 2U) << "the host's cut is clamped as well";

  // A barrier above the floor cuts to itself; lowering the floor lets the
  // owner of the choices below unwind them.
  h.vm.pushChoicePoint(cursor, alternative);
  h.vm.cut(3);
  EXPECT_EQ(h.vm.choiceDepth(), 3U);
  h.vm.setCutFloor(0)->cut(0);
  EXPECT_EQ(h.vm.choiceDepth(), 0U);
}

TEST(VortexLogicTest, CutWritesNothingAndRefusesAMissingBarrier) {
  AbiLogicHarness h;
  const auto cut      = h.vm.mintOpcode(OpcodeKind::Cut);
  const auto cursor   = h.vm.spawnCursor(cut);
  const auto executed = h.vm.step(cursor);
  EXPECT_FALSE(executed.success);
  EXPECT_NE(executed.errorMessage.find("Cut rejects 0 input"),
            std::string::npos)
      << executed.errorMessage;

  const auto routine = h.abi.entry("std:logic", "cut");
  ASSERT_TRUE(routine.has_value());
  EXPECT_EQ(h.core.inputsOf(*routine).size(), 1U);
  EXPECT_TRUE(h.core.outputsOf(*routine).empty());
  EXPECT_TRUE(h.abi.call("std:logic", "cut", {std::int64_t{0}}).empty());
}

// The verify fallback of PR-3: the barrier is a depth the program read.
TEST(VortexLogicTest, CutBarrierMustBeAReadDepthOrAConstantOffsetOfOne) {
  LogicHarness h;
  const auto depthOp = h.vm.mintOpcode(OpcodeKind::ChoiceDepth);
  const auto depth   = h.arena.makeCell();
  h.core.bindOutput(depthOp, depth);
  const auto offset = [&](const OpcodeKind kind, const bool depthFirst) {
    const auto op       = h.vm.mintOpcode(kind);
    const auto constant = h.arena.makeScalarCell(std::int64_t{1});
    h.core.bindInput(op, depthFirst ? depth : constant);
    h.core.bindInput(op, depthFirst ? constant : depth);
    const auto out = h.arena.makeCell();
    h.core.bindOutput(op, out);
    return std::pair{op, out};
  };
  const auto cutTo = [&](const CellRef barrier) {
    const auto op = h.vm.mintOpcode(OpcodeKind::Cut);
    h.core.bindInput(op, barrier);
    return op;
  };
  const auto verify = [&](std::vector<CellRef> program) {
    return cutBarrierRefusal(h.core, h.vm, program);
  };

  EXPECT_EQ(verify({depthOp, cutTo(depth)}), std::nullopt);
  for (const auto &[kind, depthFirst] :
       {std::pair{OpcodeKind::Add, true}, std::pair{OpcodeKind::Add, false},
        std::pair{OpcodeKind::Sub, true}}) {
    const auto [op, out] = offset(kind, depthFirst);
    EXPECT_EQ(verify({depthOp, op, cutTo(out)}), std::nullopt)
        << opcodeInfo(kind).identifier
        << (depthFirst ? " depth+c" : " c+depth");
  }

  const auto refused = [&](std::vector<CellRef> program,
                           const std::string_view why) {
    const auto refusal = verify(std::move(program));
    ASSERT_TRUE(refusal.has_value()) << why;
    EXPECT_NE(refusal->find("Cut "), std::string::npos) << *refusal;
  };
  refused({cutTo(h.arena.makeScalarCell(std::int64_t{0}))}, "literal");
  refused({cutTo(h.arena.makeCell())}, "unproduced");
  refused({cutTo(depth)}, "depth not read by the program");
  {
    const auto [op, out] = offset(OpcodeKind::Sub, false);
    refused({depthOp, op, cutTo(out)}, "constant minus depth");
  }
  {
    const auto scale = h.vm.mintOpcode(OpcodeKind::Mul);
    h.core.bindInput(scale, depth);
    h.core.bindInput(scale, h.arena.makeScalarCell(std::int64_t{1}));
    const auto out = h.arena.makeCell();
    h.core.bindOutput(scale, out);
    refused({depthOp, scale, cutTo(out)}, "only Add and Sub offset a depth");
  }
  {
    const auto twice   = h.vm.mintOpcode(OpcodeKind::Add);
    const auto doubled = h.arena.makeCell();
    h.core.bindInput(twice, depth);
    h.core.bindInput(twice, depth);
    h.core.bindOutput(twice, doubled);
    refused({depthOp, twice, cutTo(doubled)}, "depth plus depth");
  }

  // Export runs the same check over the instructions its walk reaches.
  const std::vector<CellRef> literal{
      cutTo(h.arena.makeScalarCell(std::int64_t{0}))};
  try {
    (void)collectProgramRelocations(h.core, h.vm, literal);
    ADD_FAILURE() << "a literal barrier exported";
  } catch (const std::runtime_error &error) {
    EXPECT_NE(std::string_view{error.what()}.find("cannot export: Cut"),
              std::string_view::npos)
        << error.what();
  }
  const std::vector<CellRef> read{depthOp, cutTo(depth)};
  EXPECT_NO_THROW((void)collectProgramRelocations(h.core, h.vm, read));
}

TEST(VortexLogicTest, StdLogicModuleRegistrationAndDiscovery) {
  AbiLogicHarness h;

  EXPECT_TRUE(h.abi.has("std:logic"));
  EXPECT_TRUE(h.abi.has("std:logic", "unify"));
  EXPECT_TRUE(h.abi.has("std:logic", "var"));
  EXPECT_TRUE(h.abi.has("std:logic", "is_var"));
  EXPECT_TRUE(h.abi.has("std:logic", "term"));
  EXPECT_TRUE(h.abi.has("std:logic", "deref"));
  EXPECT_TRUE(h.abi.has("std:logic", "choice"));
  EXPECT_TRUE(h.abi.has("std:logic", "fail"));
  EXPECT_TRUE(h.abi.has("std:logic", "cut"));
  EXPECT_TRUE(h.abi.has("std:logic", "equal"));
  EXPECT_TRUE(h.abi.has("std:logic", "member"));
  EXPECT_TRUE(h.abi.has("std:logic", "append"));
  EXPECT_TRUE(h.abi.has("std:logic", "length"));
}

TEST(VortexLogicTest, PredicateEqualResolution) {
  LogicHarness h;

  // equal(X, 42)
  CellRef x = h.stdlib.makeVar("X");
  CellRef fortyTwo =
      h.core.arena().makeScalarCell(static_cast<std::int64_t>(42));
  CellRef goal = h.stdlib.makeTerm("equal", {x, fortyTwo});

  auto solutions = h.stdlib.solveQuery(goal);
  ASSERT_EQ(solutions.size(), 1u);
  EXPECT_EQ(solutions[0].formatted["X"], "42");

  // equal("hello", "world") -> no solution
  CellRef goalFail =
      h.stdlib.makeTerm("equal", {h.core.arena().makeCell("hello"),
                                  h.core.arena().makeCell("world")});
  auto noSolutions = h.stdlib.solveQuery(goalFail);
  EXPECT_TRUE(noSolutions.empty());
}

TEST(VortexLogicTest, PredicateMemberVerificationAndGeneration) {
  LogicHarness h;

  CellRef e1   = h.core.arena().makeScalarCell(static_cast<std::int64_t>(10));
  CellRef e2   = h.core.arena().makeScalarCell(static_cast<std::int64_t>(20));
  CellRef e3   = h.core.arena().makeScalarCell(static_cast<std::int64_t>(30));
  CellRef list = h.stdlib.makeList({e1, e2, e3});

  // 1. Verify membership
  CellRef goalCheck = h.stdlib.makeTerm("member", {e2, list});
  auto solsCheck    = h.stdlib.solveQuery(goalCheck);
  EXPECT_EQ(solsCheck.size(), 1u);

  // 2. Verify non-membership
  CellRef e99 = h.core.arena().makeScalarCell(static_cast<std::int64_t>(99));
  CellRef goalNonMember = h.stdlib.makeTerm("member", {e99, list});
  auto solsNonMember    = h.stdlib.solveQuery(goalNonMember);
  EXPECT_TRUE(solsNonMember.empty());

  // 3. Generate all members with backtracking: member(X, [10, 20, 30])
  CellRef x       = h.stdlib.makeVar("X");
  CellRef goalGen = h.stdlib.makeTerm("member", {x, list});
  auto solsGen    = h.stdlib.solveQuery(goalGen);
  ASSERT_EQ(solsGen.size(), 3u);
  EXPECT_EQ(solsGen[0].formatted["X"], "10");
  EXPECT_EQ(solsGen[1].formatted["X"], "20");
  EXPECT_EQ(solsGen[2].formatted["X"], "30");
}

TEST(VortexLogicTest, PredicateAppendConcatenation) {
  LogicHarness h;

  // append([1, 2], [3, 4], X)
  CellRef n1 = h.core.arena().makeScalarCell(static_cast<std::int64_t>(1));
  CellRef n2 = h.core.arena().makeScalarCell(static_cast<std::int64_t>(2));
  CellRef n3 = h.core.arena().makeScalarCell(static_cast<std::int64_t>(3));
  CellRef n4 = h.core.arena().makeScalarCell(static_cast<std::int64_t>(4));

  CellRef l1 = h.stdlib.makeList({n1, n2});
  CellRef l2 = h.stdlib.makeList({n3, n4});
  CellRef x  = h.stdlib.makeVar("X");

  CellRef goal   = h.stdlib.makeTerm("append", {l1, l2, x});
  auto solutions = h.stdlib.solveQuery(goal);

  ASSERT_EQ(solutions.size(), 1u);
  EXPECT_EQ(solutions[0].formatted["X"], "[1, 2, 3, 4]");
}

TEST(VortexLogicTest, PredicateAppendReversibleSplitting) {
  LogicHarness h;

  // append(X, Y, [1, 2, 3])
  CellRef n1 = h.core.arena().makeScalarCell(static_cast<std::int64_t>(1));
  CellRef n2 = h.core.arena().makeScalarCell(static_cast<std::int64_t>(2));
  CellRef n3 = h.core.arena().makeScalarCell(static_cast<std::int64_t>(3));
  CellRef fullList = h.stdlib.makeList({n1, n2, n3});

  CellRef x = h.stdlib.makeVar("X");
  CellRef y = h.stdlib.makeVar("Y");

  CellRef goal   = h.stdlib.makeTerm("append", {x, y, fullList});
  auto solutions = h.stdlib.solveQuery(goal);

  ASSERT_EQ(solutions.size(), 4u);
  // Solution 1: X = [], Y = [1, 2, 3]
  EXPECT_EQ(solutions[0].formatted["X"], "[]");
  EXPECT_EQ(solutions[0].formatted["Y"], "[1, 2, 3]");

  // Solution 2: X = [1], Y = [2, 3]
  EXPECT_EQ(solutions[1].formatted["X"], "[1]");
  EXPECT_EQ(solutions[1].formatted["Y"], "[2, 3]");

  // Solution 3: X = [1, 2], Y = [3]
  EXPECT_EQ(solutions[2].formatted["X"], "[1, 2]");
  EXPECT_EQ(solutions[2].formatted["Y"], "[3]");

  // Solution 4: X = [1, 2, 3], Y = []
  EXPECT_EQ(solutions[3].formatted["X"], "[1, 2, 3]");
  EXPECT_EQ(solutions[3].formatted["Y"], "[]");
}

TEST(VortexLogicTest, PredicateLengthComputation) {
  LogicHarness h;

  CellRef n1   = h.core.arena().makeCell("a");
  CellRef n2   = h.core.arena().makeCell("b");
  CellRef n3   = h.core.arena().makeCell("c");
  CellRef list = h.stdlib.makeList({n1, n2, n3});

  CellRef len  = h.stdlib.makeVar("Len");
  CellRef goal = h.stdlib.makeTerm("length", {list, len});

  auto solutions = h.stdlib.solveQuery(goal);
  ASSERT_EQ(solutions.size(), 1u);
  EXPECT_EQ(solutions[0].formatted["Len"], "3");

  // Empty list length
  CellRef emptyList = h.core.arena().makeCell("[]");
  CellRef emptyLen  = h.stdlib.makeVar("EmptyLen");
  CellRef goalEmpty = h.stdlib.makeTerm("length", {emptyList, emptyLen});
  auto solsEmpty    = h.stdlib.solveQuery(goalEmpty);
  ASSERT_EQ(solsEmpty.size(), 1u);
  EXPECT_EQ(solsEmpty[0].formatted["EmptyLen"], "0");
}

TEST(VortexLogicTest, RationalTreesAndCycleSafety) {
  LogicHarness h;

  // X = f(X): builds cyclic zzstructure
  CellRef x  = h.stdlib.makeVar("X");
  CellRef fx = h.stdlib.makeTerm("f", {x});

  EXPECT_TRUE(h.stdlib.unify(x, fx));
  EXPECT_FALSE(h.stdlib.isVar(x));

  // Cycle traversal in deref does not loop
  CellRef master = h.stdlib.deref(x).value();
  EXPECT_NE(master, noCell);
  EXPECT_EQ(h.stdlib.functorOf(master).value(), "f");
}

TEST(VortexLogicTest,
     DereferenceDistinguishesInvalidRefsFromValidZeroAndFalse) {
  LogicHarness h;

  EXPECT_EQ(h.stdlib.deref(noCell), std::nullopt);

  const CellRef zero      = h.core.arena().makeScalarCell(std::int64_t{0});
  const CellRef no        = h.core.arena().makeScalarCell(false);
  const auto resolvedZero = h.stdlib.deref(zero);
  const auto resolvedNo   = h.stdlib.deref(no);
  ASSERT_TRUE(resolvedZero);
  ASSERT_TRUE(resolvedNo);
  EXPECT_EQ(h.core.arena().asInt64(*resolvedZero), std::int64_t{0});
  EXPECT_EQ(h.core.arena().asBool(*resolvedNo), false);
}

TEST(VortexLogicTest, FunctorAndRenderingDistinguishInvalidFromEmptyAtom) {
  LogicHarness h;

  EXPECT_EQ(h.stdlib.functorOf(noCell), std::nullopt);
  EXPECT_EQ(h.stdlib.renderTerm(noCell), std::nullopt);

  const CellRef emptyAtom = h.core.arena().makeCell("");
  EXPECT_EQ(h.stdlib.functorOf(emptyAtom),
            std::optional<std::string>{std::string{}});
  EXPECT_EQ(h.stdlib.renderTerm(emptyAtom),
            std::optional<std::string>{std::string{}});
}

TEST(VortexLogicTest, HighThroughputResolutionBenchmark) {
  LogicHarness h;

  // Benchmark 10,000 unifications & backtracks in ArenaManifold
  constexpr std::size_t kIterations = 10000;
  auto start                        = std::chrono::steady_clock::now();

  CellRef termTemplate = h.stdlib.makeTerm(
      "pred", {
                  h.core.arena().makeScalarCell(static_cast<std::int64_t>(100)),
                  h.core.arena().makeCell("active"),
              });

  for (std::size_t i = 0; i < kIterations; ++i) {
    auto mark         = h.core.arena().mark();
    CellRef v1        = h.stdlib.makeVar();
    CellRef v2        = h.stdlib.makeVar();
    CellRef queryTerm = h.stdlib.makeTerm("pred", {v1, v2});

    const bool ok = h.stdlib.unify(queryTerm, termTemplate).has_value();
    EXPECT_TRUE(ok);

    // Rollback instantly
    EXPECT_TRUE(h.core.arena().release(mark));
  }

  auto elapsed = std::chrono::duration_cast<std::chrono::microseconds>(
      std::chrono::steady_clock::now() - start);

  double opsSec = (static_cast<double>(kIterations) /
                   static_cast<double>(elapsed.count())) *
                  1e6;
  std::cout << "[ BENCHMARK ] Vortex logic unification & backtrack: "
            << kIterations << " iterations in " << elapsed.count() << " us ("
            << static_cast<std::int64_t>(opsSec) << " inferences/sec)"
            << std::endl;

  EXPECT_GT(opsSec, 10000.0);
}

TEST(VortexLogicTest, HypermediaSettingPredicates) {
  LogicHarness h;
  xanadu::Store store;
  store.setSystem(true);
  xanadu::initializeSystemStore(store, xanadu::SystemDocKind::Settings);

  h.stdlib.setBoundStore(&store);
  EXPECT_EQ(h.stdlib.boundStore(), &store);

  // 1. Query setting_shape(Key, Shape)
  CellRef kFont =
      h.core.arena().makeCell(std::string(xanadu::settings::kFontSize));
  CellRef sVar      = h.stdlib.makeVar("Shape");
  CellRef goalShape = h.stdlib.makeTerm("setting_shape", {kFont, sVar});
  auto shapeSols    = h.stdlib.solveQuery(goalShape);
  ASSERT_FALSE(shapeSols.empty());
  EXPECT_EQ(shapeSols[0].formatted["Shape"], "[float]");

  // 2. Query setting_default(Key, Def)
  CellRef defVar  = h.stdlib.makeVar("Def");
  CellRef goalDef = h.stdlib.makeTerm("setting_default", {kFont, defVar});
  auto defSols    = h.stdlib.solveQuery(goalDef);
  ASSERT_FALSE(defSols.empty());
  EXPECT_FALSE(defSols[0].formatted["Def"].empty());

  // 3. Query setting(Key, Val) with bound key
  CellRef valVar      = h.stdlib.makeVar("Val");
  CellRef goalSetting = h.stdlib.makeTerm("setting", {kFont, valVar});
  auto settingSols    = h.stdlib.solveQuery(goalSetting);
  ASSERT_FALSE(settingSols.empty());
  EXPECT_FALSE(settingSols[0].formatted["Val"].empty());

  // 4. Query all settings: setting(Key, Val)
  CellRef keyVar  = h.stdlib.makeVar("K");
  CellRef vVar2   = h.stdlib.makeVar("V");
  CellRef goalAll = h.stdlib.makeTerm("setting", {keyVar, vVar2});
  auto allSols    = h.stdlib.solveQuery(goalAll);
  EXPECT_GE(allSols.size(), 5u);
}

TEST(VortexLogicTest, HypermediaManifoldPredicates) {
  LogicHarness h;

  CellRef c1 = h.core.arena().makeScalarCell(static_cast<std::int64_t>(100));
  CellRef c2 = h.core.arena().makeScalarCell(static_cast<std::int64_t>(200));
  DimRef d1  = h.core.mintDimension("d.test");

  EXPECT_TRUE(h.core.arena().link(c1, d1, zigzag::DimVector::POS, c2));

  // 1. Query cell_value(CellId, Val) for c1
  CellRef c1Ref   = h.core.arena().makeReference(c1).value();
  CellRef valVar  = h.stdlib.makeVar("Val");
  CellRef goalVal = h.stdlib.makeTerm("cell_value", {c1Ref, valVar});
  auto valSols    = h.stdlib.solveQuery(goalVal);
  ASSERT_FALSE(valSols.empty());
  EXPECT_EQ(valSols[0].formatted["Val"], "100");

  // 2. Query cell_link(From, Dim, Dir, To)
  CellRef fromRef = h.core.arena().makeReference(c1).value();
  CellRef toVar   = h.stdlib.makeVar("To");
  CellRef dimVar  = h.stdlib.makeVar("Dim");
  CellRef dirVar  = h.stdlib.makeVar("Dir");
  CellRef goalLink =
      h.stdlib.makeTerm("cell_link", {fromRef, dimVar, dirVar, toVar});
  auto linkSols = h.stdlib.solveQuery(goalLink);
  ASSERT_FALSE(linkSols.empty());
  EXPECT_EQ(linkSols[0].formatted["Dir"], "1");
  EXPECT_EQ(linkSols[0].formatted["To"], "#" + std::to_string(c2));

  // 3. Query bridge_edge(U, Dim, V)
  CellRef uVar       = h.stdlib.makeVar("U");
  CellRef vVar       = h.stdlib.makeVar("V");
  CellRef dRef       = h.core.arena().makeReference(d1).value();
  CellRef goalBridge = h.stdlib.makeTerm("bridge_edge", {uVar, dRef, vVar});
  auto bridgeSols    = h.stdlib.solveQuery(goalBridge);
  ASSERT_FALSE(bridgeSols.empty());
  EXPECT_EQ(bridgeSols[0].formatted["U"], "#" + std::to_string(c1));
  EXPECT_EQ(bridgeSols[0].formatted["V"], "#" + std::to_string(c2));

  // 4. Query cell_span(CellId, Span)
  CellRef cellWithSpan = h.core.arena().makeCell(xanadu::PrimediaSpan{
      .scroll = 1,
      .start  = 42,
      .length = 10,
  });
  CellRef cSpanRef     = h.core.arena().makeReference(cellWithSpan).value();
  CellRef startVar     = h.stdlib.makeVar("Start");
  CellRef lengthVar    = h.stdlib.makeVar("Length");
  CellRef goalSpan =
      h.stdlib.makeTerm("cell_span", {cSpanRef, startVar, lengthVar});
  auto spanSols = h.stdlib.solveQuery(goalSpan);
  ASSERT_FALSE(spanSols.empty());
  EXPECT_EQ(spanSols[0].formatted["Start"], "42");
  EXPECT_EQ(spanSols[0].formatted["Length"], "10");
}

// An integer never names a cell, wide or narrow, and a reference to a cell the
// arena no longer holds names nothing.
TEST(VortexLogicTest, HypermediaPredicatesRefuseIntegersAndStaleReferences) {
  LogicHarness h;
  const auto c1  = h.core.arena().makeScalarCell(std::int64_t{100});
  const auto c2  = h.core.arena().makeScalarCell(std::int64_t{200});
  const auto dim = h.core.mintDimension("d.test");
  ASSERT_TRUE(h.core.arena().link(c1, dim, zigzag::DimVector::POS, c2));

  const auto wrappedId =
      (std::uint64_t{1} << 32U) + static_cast<std::uint64_t>(c1);
  const auto integer =
      h.core.arena().makeScalarCell(static_cast<std::int64_t>(wrappedId));
  const auto stale = h.core.arena().makeCell();
  ASSERT_TRUE(h.core.arena().setValueBits(stale, xanadu::ValueKind::OpHandle,
                                          wrappedId));

  const auto value     = h.stdlib.makeVar("Value");
  const auto dimension = h.stdlib.makeVar("Dimension");
  const auto direction = h.stdlib.makeVar("Direction");
  const auto target    = h.stdlib.makeVar("Target");
  const auto start     = h.stdlib.makeVar("Start");
  const auto length    = h.stdlib.makeVar("Length");
  const auto bridgeDim = h.core.arena().makeReference(dim).value();
  for (const auto bad : {integer, stale}) {
    const auto run = [&](const CellRef goal) {
      return h.stdlib.solveQuery(goal);
    };
    const std::array<CellRef, 4> goals{
        h.stdlib.makeTerm("cell_value", {bad, value}),
        h.stdlib.makeTerm("cell_link", {bad, dimension, direction, target}),
        h.stdlib.makeTerm("cell_span", {bad, start, length}),
        h.stdlib.makeTerm("bridge_edge", {bad, bridgeDim, target})};
    for (const auto goal : goals) {
      if (bad == integer)
        EXPECT_THROW((void)run(goal), std::exception);
      else
        EXPECT_TRUE(run(goal).empty());
    }
  }
}

TEST(VortexLogicTest, HypermediaTransclusionAndXanalinkPredicates) {
  LogicHarness h;
  xanadu::Store store;

  // Insert transclusion op
  const auto v0 = store.insert(xanadu::MicroversionId{}, 0,
                               "Alpha Beta Gamma Delta Epsilon");
  store.transclude(xanadu::MicroversionId{}, 0, v0, 6, 10);

  // Insert a xanalink
  xanadu::Link link;
  link.id    = 1;
  link.type  = xanadu::LinkType::Comment;
  link.left  = {xanadu::PrimediaSpan{.scroll = 1, .start = 100, .length = 15}};
  link.right = {xanadu::PrimediaSpan{.scroll = 1, .start = 200, .length = 30}};
  store.addLink(store.primaryCurrentVersion(), link);

  h.stdlib.setBoundStore(&store);

  // 1. Solve transclude(OriginDoc, OriginSpan, TargetDoc)
  CellRef oDoc           = h.stdlib.makeVar("ODoc");
  CellRef oSpan          = h.stdlib.makeVar("OSpan");
  CellRef tDoc           = h.stdlib.makeVar("TDoc");
  CellRef goalTransclude = h.stdlib.makeTerm("transclude", {oDoc, oSpan, tDoc});
  auto transSols         = h.stdlib.solveQuery(goalTransclude);
  ASSERT_FALSE(transSols.empty());
  EXPECT_EQ(transSols[0].formatted["ODoc"], "store");
  EXPECT_EQ(transSols[0].formatted["TDoc"], "active");

  // 2. Solve xanalink(FromSpan, LinkType, ToSpan)
  CellRef fromSpan = h.stdlib.makeVar("FromSpan");
  CellRef lType    = h.stdlib.makeVar("Type");
  CellRef toSpan   = h.stdlib.makeVar("ToSpan");
  CellRef goalXanalink =
      h.stdlib.makeTerm("xanalink", {fromSpan, lType, toSpan});
  auto xanaSols = h.stdlib.solveQuery(goalXanalink);
  ASSERT_FALSE(xanaSols.empty());
  EXPECT_EQ(xanaSols[0].formatted["FromSpan"], "[100,15]");
  EXPECT_EQ(xanaSols[0].formatted["ToSpan"], "[200,30]");
}

TEST(VortexLogicTest,
     InactiveDeweyTrackingDoesNotAccumulateAcrossChoicesAndCuts) {
  LogicHarness h;
  const auto alternative               = h.vm.mintOpcode(OpcodeKind::Halt);
  const auto cursor                    = h.vm.spawnCursor(alternative);
  constexpr std::size_t statementCount = 256;

  for (std::size_t statement = 0; statement < statementCount; ++statement) {
    h.vm.pushChoicePoint(cursor, alternative);
    ASSERT_EQ(h.vm.choiceDepth(), 1U);
    EXPECT_TRUE(h.vm.choiceStack().back().deweyPath.empty());
    EXPECT_TRUE(h.vm.currentDeweyPath().empty());
    h.vm.cut(0);
    EXPECT_EQ(h.vm.choiceDepth(), 0U);
    EXPECT_TRUE(h.vm.currentDeweyPath().empty());
    EXPECT_EQ(h.arena.outstandingMarks(), 0U);
  }

  constexpr std::size_t nestedDepth = 64;
  for (std::size_t depth = 0; depth < nestedDepth; ++depth) {
    h.vm.pushChoicePoint(cursor, alternative);
    EXPECT_TRUE(h.vm.choiceStack().back().deweyPath.empty());
  }
  for (std::size_t depth = 0; depth < nestedDepth; ++depth) {
    ASSERT_TRUE(h.vm.backtrack(cursor));
    EXPECT_TRUE(h.vm.currentDeweyPath().empty());
    EXPECT_EQ(h.vm.getCursorOpcode(cursor), alternative);
  }
  EXPECT_FALSE(h.vm.backtrack(cursor));
  EXPECT_EQ(h.arena.outstandingMarks(), 0U);
}

TEST(VortexLogicTest, CutObserverTracksBranchesBeforeReportingTheirPrefixes) {
  LogicHarness h;
  std::vector<std::string> pruned;
  h.vm.setCutCallback(
      [&pruned](std::string_view prefix) { pruned.emplace_back(prefix); });
  const auto alternative = h.vm.mintOpcode(OpcodeKind::Halt);
  const auto cursor      = h.vm.spawnCursor(alternative);

  h.vm.pushChoicePoint(cursor, alternative);
  EXPECT_THAT(h.vm.currentDeweyPath(), ::testing::ElementsAre(0));
  EXPECT_THAT(h.vm.choiceStack().back().deweyPath, ::testing::ElementsAre(1));
  h.vm.pushChoicePoint(cursor, alternative);
  EXPECT_THAT(h.vm.currentDeweyPath(), ::testing::ElementsAre(0, 0));
  EXPECT_THAT(h.vm.choiceStack().back().deweyPath,
              ::testing::ElementsAre(0, 1));

  h.vm.cut(1);
  EXPECT_EQ(h.vm.choiceDepth(), 1U);
  EXPECT_THAT(pruned, ::testing::ElementsAre("0"));
  EXPECT_THAT(h.vm.currentDeweyPath(), ::testing::ElementsAre(0, 0));
  ASSERT_TRUE(h.vm.backtrack(cursor));
  EXPECT_THAT(h.vm.currentDeweyPath(), ::testing::ElementsAre(1));
  EXPECT_EQ(h.vm.getCursorOpcode(cursor), alternative);
  EXPECT_EQ(h.arena.outstandingMarks(), 0U);
}

TEST(VortexLogicTest, OracleTrackingContinuesAfterItsDirectedPrefixIsConsumed) {
  LogicHarness h;
  const auto first       = h.vm.mintOpcode(OpcodeKind::Choice);
  const auto second      = h.vm.mintOpcode(OpcodeKind::Choice);
  const auto alternative = h.vm.mintOpcode(OpcodeKind::Halt);
  h.core.bindInput(first, alternative);
  h.core.bindInput(second, alternative);
  ASSERT_TRUE(h.arena.link(first, h.core.dims().spin, false, second));
  const auto cursor = h.vm.spawnCursor(first);
  const std::vector<std::uint16_t> oracle{0};
  h.vm.setOraclePath(oracle);

  ASSERT_TRUE(h.vm.step(cursor).success);
  EXPECT_EQ(h.vm.choiceDepth(), 0U);
  EXPECT_THAT(h.vm.currentDeweyPath(), ::testing::ElementsAre(0));
  ASSERT_TRUE(h.vm.step(cursor).success);
  ASSERT_EQ(h.vm.choiceDepth(), 1U);
  EXPECT_THAT(h.vm.currentDeweyPath(), ::testing::ElementsAre(0, 0));
  EXPECT_THAT(h.vm.choiceStack().back().deweyPath,
              ::testing::ElementsAre(0, 1));
  ASSERT_TRUE(h.vm.backtrack(cursor));
  EXPECT_THAT(h.vm.currentDeweyPath(), ::testing::ElementsAre(0, 1));
  EXPECT_EQ(h.vm.getCursorOpcode(cursor), alternative);
  EXPECT_EQ(h.arena.outstandingMarks(), 0U);
}

TEST(VortexLogicTest, OracleAlternativeJumpsWithoutMintingAChoicePoint) {
  LogicHarness h;
  const auto choice      = h.vm.mintOpcode(OpcodeKind::Choice);
  const auto alternative = h.vm.mintOpcode(OpcodeKind::Halt);
  h.core.bindInput(choice, alternative);
  const auto cursor = h.vm.spawnCursor(choice);
  const std::vector<std::uint16_t> oracle{1};
  h.vm.setOraclePath(oracle);

  ASSERT_TRUE(h.vm.step(cursor).success);
  EXPECT_EQ(h.vm.choiceDepth(), 0U);
  EXPECT_THAT(h.vm.currentDeweyPath(), ::testing::ElementsAre(1));
  EXPECT_EQ(h.vm.getCursorOpcode(cursor), alternative);
  EXPECT_EQ(h.arena.outstandingMarks(), 0U);
}

} // namespace
