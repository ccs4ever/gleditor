/**
 * @file closure_self_test.cpp
 * @brief REC1 and REC2 of design/projects/vortex-closure-recursion.md: the
 * `Self` frame-input source (a body applies the closure it is the body of,
 * the closure's own cell supplied at apply time) and the lifecycle a
 * self-recursive closure must survive, built by hand at the VM level: copy-out,
 * collection, topology copy, export, promote and reload, stale refusal, the
 * depth bound, sealing and the opcode count. The query-level rows (settle, a
 * bound lambda) are in vql_closure_self_test.cpp.
 */
#include <gmock/gmock.h>
#include <gtest/gtest.h>
#include <pthread.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <system_error>
#include <unordered_set>
#include <vector>

#include "../support/scratch_dir.hpp"
#include "common/ui/vortex_host.hpp"
#include "common/xanadu/store.hpp"
#include "common/xanadu/user_permascroll.hpp"
#include "common/xanadu/vortex/closure_witness.hpp"
#include "common/xanadu/vortex/mesh_evaluator.hpp"
#include "common/xanadu/vortex/opcode_table.hpp"
#include "common/xanadu/vortex/program_export.hpp"
#include "common/xanadu/vortex/reclaim_roots.hpp"
#include "common/xanadu/vortex/view_cells.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"
#include "common/xanadu/zigzag/arena_copy_out.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"
#include "common/xanadu/zigzag/arena_topology_copy.hpp"

namespace zigzag::vortex {
namespace {

using testing::HasSubstr;
namespace fs   = std::filesystem;
namespace mesh = zigzag::vortex::mesh;

constexpr auto namedByNothing =
    [](CellRef, gleditor::cpp26::function_ref<void(CellRef)>) {};
constexpr auto shareNothing = [](CellRef) { return false; };

/// What one application of a closure did.
struct Ran {
  bool success{};
  std::string message;
  std::optional<FaultCause> fault;
  std::optional<std::int64_t> number;
  std::optional<bool> truth;
  std::optional<CellRef> cell;
  std::uint64_t cycles{};
  std::size_t depthAfter{};
};

/// Hand-built closures over a VM, on whatever arena, core and VM it is given
/// (a host's, for promote).
struct Builder {
  ArenaManifold &arena;
  VortexCore &core;
  VortexVM &vm;

  CellRef op(const OpcodeKind kind) { return vm.mintOpcode(kind); }
  void next(const CellRef from, const CellRef to) {
    expectWritten(arena.link(from, core.dims().spin, DimVector::POS, to));
  }
  CellRef integer(const std::int64_t value) {
    return arena.makeScalarCell(value);
  }

  struct Made {
    CellRef closure{};
    CellRef descriptor{};
    CellRef frame{};
  };

  /// The ApplyClosure (or TailApplyClosure) of @p handle over one explicit
  /// actual @p argument (none when absent), the body's own idiom.
  CellRef applyOp(const OpcodeKind kind, const CellRef handle,
                  const std::optional<CellRef> argument) {
    const auto apply = op(kind);
    core.bindInput(apply, handle);
    core.bindInput(
        apply, integer(static_cast<std::int64_t>(ClosureCallMode::Explicit)));
    core.bindInput(apply, arena.makeCell("hidden context"));
    core.bindInput(apply, integer(argument ? 1 : 0));
    if (argument) {
      core.bindInput(apply, arena.makeCell(""));
      core.bindInput(apply, *argument);
    }
    return apply;
  }

  Made finish(const CellRef entry, const std::vector<CellRef> &locals,
              const std::vector<FramePort> &arguments,
              const std::vector<FramePort> &results,
              const std::vector<CellRef> &returns,
              const ClosureDescriptorSpec &spec,
              const std::vector<std::vector<CellRef>> &captures = {}) {
    const auto frame = vm.makeFrameDescriptor(FrameDescriptorSpec{
        .entry         = entry,
        .locals        = locals,
        .argumentPorts = arguments,
        .resultPorts   = results,
    });
    EXPECT_TRUE(frame);
    for (const auto ret : returns) core.bindInput(ret, *frame);
    auto withFrame            = spec;
    withFrame.frameDescriptor = *frame;
    const auto descriptor     = vm.makeClosureDescriptor(withFrame);
    EXPECT_TRUE(descriptor) << (descriptor ? "" : descriptor.error().message);
    const auto value = vm.makeClosureValue(*descriptor, captures);
    EXPECT_TRUE(value) << (value ? "" : value.error().message);
    return {.closure    = value.value_or(0),
            .descriptor = *descriptor,
            .frame      = *frame};
  }

  /// sum(n) = n + sum(n - 1), sum(0) = 0, the recursive call a plain
  /// ApplyClosure of the Self port.
  Made sum() {
    const auto self = arena.makeCell("self");
    const auto n    = arena.makeCell("n");
    const auto cond = arena.makeCell("n is zero");
    const auto dec  = arena.makeCell("n - 1");
    const auto kid  = arena.makeCell("sum(n - 1)");
    const auto out  = arena.makeCell("result");
    const auto zero = integer(0);
    const auto one  = integer(1);

    const auto isZero = op(OpcodeKind::Eq);
    core.bindInput(isZero, n);
    core.bindInput(isZero, zero);
    core.bindOutput(isZero, cond);
    const auto branch   = op(OpcodeKind::BranchFalseCell);
    const auto decrease = op(OpcodeKind::Sub);
    core.bindInput(branch, cond);
    core.bindInput(branch, decrease);
    core.bindInput(decrease, n);
    core.bindInput(decrease, one);
    core.bindOutput(decrease, dec);
    const auto base = op(OpcodeKind::CopyCellRefs);
    core.bindInput(base, zero);
    core.bindOutput(base, out);
    const auto baseReturn = op(OpcodeKind::ReturnFrame);
    const auto recurse    = applyOp(OpcodeKind::ApplyClosure, self, dec);
    core.bindOutput(recurse, kid);
    const auto add = op(OpcodeKind::Add);
    core.bindInput(add, kid);
    core.bindInput(add, n);
    core.bindOutput(add, out);
    const auto ret = op(OpcodeKind::ReturnFrame);
    next(isZero, branch);
    next(branch, base);
    next(base, baseReturn);
    next(decrease, recurse);
    next(recurse, add);
    next(add, ret);
    return finish(isZero, {self, n, cond, dec, kid, out}, {self, n}, {out},
                  {baseReturn, ret},
                  {.captureStreamCount = 0,
                   .maxFormalCount     = 1,
                   .frameInputs        = {{ClosureInputSource::Self, 0},
                                          {ClosureInputSource::Applied, 0}}});
  }

  /// countdown(n) = n == 0 ? 0 : countdown(n - 1), the call a tail call.
  Made countdown() {
    const auto self = arena.makeCell("self");
    const auto n    = arena.makeCell("n");
    const auto cond = arena.makeCell("n is zero");
    const auto dec  = arena.makeCell("n - 1");
    const auto out  = arena.makeCell("result");
    const auto zero = integer(0);
    const auto one  = integer(1);

    const auto isZero = op(OpcodeKind::Eq);
    core.bindInput(isZero, n);
    core.bindInput(isZero, zero);
    core.bindOutput(isZero, cond);
    const auto branch   = op(OpcodeKind::BranchFalseCell);
    const auto decrease = op(OpcodeKind::Sub);
    core.bindInput(branch, cond);
    core.bindInput(branch, decrease);
    core.bindInput(decrease, n);
    core.bindInput(decrease, one);
    core.bindOutput(decrease, dec);
    const auto base = op(OpcodeKind::CopyCellRefs);
    core.bindInput(base, zero);
    core.bindOutput(base, out);
    const auto baseReturn = op(OpcodeKind::ReturnFrame);
    // A tail call replaces the frame: it has no output and no successor.
    const auto again = applyOp(OpcodeKind::TailApplyClosure, self, dec);
    next(isZero, branch);
    next(branch, base);
    next(base, baseReturn);
    next(decrease, again);
    return finish(isZero, {self, n, cond, dec, out}, {self, n}, {out},
                  {baseReturn},
                  {.captureStreamCount = 0,
                   .maxFormalCount     = 1,
                   .frameInputs        = {{ClosureInputSource::Self, 0},
                                          {ClosureInputSource::Applied, 0}}});
  }

  /// Answers whether its Self port and its one actual are the same cell.
  Made sameAsActual() {
    const auto self   = arena.makeCell("self");
    const auto actual = arena.makeCell("actual");
    const auto out    = arena.makeCell("same");
    const auto same   = op(OpcodeKind::SameCell);
    core.bindInput(same, self);
    core.bindInput(same, actual);
    core.bindOutput(same, out);
    const auto ret = op(OpcodeKind::ReturnFrame);
    next(same, ret);
    return finish(same, {self, actual, out}, {self, actual}, {out}, {ret},
                  {.captureStreamCount = 0,
                   .maxFormalCount     = 1,
                   .frameInputs        = {{ClosureInputSource::Self, 0},
                                          {ClosureInputSource::Applied, 0}}});
  }

  /// Returns its Self port.
  Made returnsSelf() {
    const auto self = arena.makeCell("self");
    const auto ret  = op(OpcodeKind::ReturnFrame);
    return finish(ret, {self}, {self}, {self}, {ret},
                  {.captureStreamCount = 0,
                   .maxFormalCount     = 0,
                   .frameInputs        = {{ClosureInputSource::Self, 0}}});
  }

  /// Applies its one captured closure, in tail position.
  Made tailsToCapture(const CellRef target) {
    const auto captured = arena.makeCell("captured");
    const auto n        = arena.makeCell("n");
    const auto out      = arena.makeCell("result");
    const auto again    = applyOp(OpcodeKind::TailApplyClosure, captured, n);
    return finish(again, {captured, n, out}, {captured, n}, {out}, {},
                  {.captureStreamCount = 1,
                   .maxFormalCount     = 1,
                   .frameInputs        = {{ClosureInputSource::Capture, 0},
                                          {ClosureInputSource::Applied, 0}}},
                  {{target}});
  }

  /// The program that applies @p closure to @p argument, not yet run.
  struct Program {
    CellRef entry{};
    CellRef out{};
  };
  Program program(const CellRef closure,
                  const std::optional<std::int64_t> argument) {
    const auto apply =
        applyOp(OpcodeKind::ApplyClosure, closure,
                argument ? std::optional{integer(*argument)} : std::nullopt);
    const auto out = arena.makeCell("out");
    core.bindOutput(apply, out);
    next(apply, op(OpcodeKind::Halt));
    return {apply, out};
  }

  Ran run(const CellRef closure, const std::optional<std::int64_t> argument,
          const std::uint64_t fuel = 100'000) {
    const auto [entry, out] = program(closure, argument);
    return runProgram(entry, out, fuel);
  }

  Ran runProgram(const CellRef entry, const CellRef out,
                 const std::uint64_t fuel = 100'000) {
    const auto cursor = vm.spawnCursor(entry, "closure_self_test");
    const auto before = vm.totalCycles();
    const auto done   = vm.run(cursor, fuel);
    Ran ran{.success    = done.success,
            .message    = done.errorMessage,
            .fault      = done.fault,
            .cycles     = vm.totalCycles() - before,
            .depthAfter = vm.activationDepth(cursor)};
    if (done.success)
      if (const auto cells = vm.resultCells(cursor, out); cells.size() == 1) {
        ran.cell   = cells.front();
        ran.number = arena.asInt64(cells.front());
        ran.truth  = arena.asBool(cells.front());
      }
    return ran;
  }
};

/// An arena that has named its closure dimensions already, so that what is
/// measured below is the closure and not the one-time naming (the first
/// closure of an arena writes an older cell and cannot be undone by a release).
struct Harness {
  ArenaManifold arena;
  VortexCore core{arena};
  VortexVM vm{core};
  Builder build{arena, core, vm};

  Harness() {
    // Each of these names dimensions on first use, which writes an older cell
    // that a collection would otherwise find linking to a cell it moves.
    (void)build.returnsSelf();
    const auto sum = build.sum();
    (void)build.run(sum.closure, 1);
    (void)build.run(build.countdown().closure, 1);
    const auto same = build.sameAsActual();
    (void)build.run(same.closure, 1);
    (void)build.tailsToCapture(sum.closure);
  }
};

std::optional<CellRef> witnessBoxOf(Harness &h, const CellRef root) {
  const auto edge = h.core.findDimension(viewEpochDimension);
  if (!edge) return std::nullopt;
  return h.arena.linked(root, *edge, DimVector::POS);
}

void forgeStale(Harness &h, const CellRef root) {
  const auto box = witnessBoxOf(h, root);
  ASSERT_TRUE(box);
  const auto recorded = h.arena.asInt64(*box);
  ASSERT_TRUE(recorded);
  ASSERT_TRUE(h.arena.setValueBits(*box, xanadu::ValueKind::Int64,
                                   static_cast<std::uint64_t>(*recorded + 5)));
}

void advanceEpoch(Harness &h) {
  const auto floor = h.arena.mark();
  (void)h.arena.makeCell("scratch");
  expectMarkOrder(h.arena.release(floor));
}

// -- REC1: the Self source ---------------------------------------------------

TEST(ClosureSelfTest, ASelfPortReceivesTheClosureItWasAppliedThrough) {
  Harness h;
  const auto made = h.build.returnsSelf();
  const auto ran  = h.build.run(made.closure, std::nullopt);
  ASSERT_TRUE(ran.success) << ran.message;
  EXPECT_EQ(ran.cell, std::optional{made.closure});
}

TEST(ClosureSelfTest, TheSelfPortAndTheCalleeAreTheSameCell) {
  Harness h;
  const auto made = h.build.sameAsActual();
  const auto same = h.build.run(made.closure, 5);
  // The one actual is an integer, so it is not the callee.
  ASSERT_TRUE(same.success) << same.message;
  EXPECT_EQ(same.truth, std::optional{false});
  // Applied with the closure itself as the actual: the very same cell.
  const auto apply =
      h.build.applyOp(OpcodeKind::ApplyClosure, made.closure, made.closure);
  const auto out = h.arena.makeCell("out");
  h.core.bindOutput(apply, out);
  h.build.next(apply, h.build.op(OpcodeKind::Halt));
  const auto ran = h.build.runProgram(apply, out);
  ASSERT_TRUE(ran.success) << ran.message;
  EXPECT_EQ(ran.truth, std::optional{true});
}

TEST(ClosureSelfTest, ARecursiveClosureAppliesItselfThroughItsSelfPort) {
  Harness h;
  const auto made = h.build.sum();
  for (const std::int64_t n : {0, 1, 5, 20}) {
    const auto ran = h.build.run(made.closure, n);
    ASSERT_TRUE(ran.success) << ran.message;
    EXPECT_EQ(ran.number, std::optional{n * (n + 1) / 2}) << n;
    EXPECT_EQ(ran.depthAfter, 0U);
  }
}

TEST(ClosureSelfTest, ASelfTailCallStaysFlatWhereTheNormalCallStopsAtTheLimit) {
  Harness h;
  const auto frameLimit = h.vm.frameLimits().maxDepth;
  const auto tail       = h.build.countdown();
  // Four times the frame limit, with a tail call: one frame throughout.
  const auto flat =
      h.build.run(tail.closure, static_cast<std::int64_t>(4 * frameLimit));
  ASSERT_TRUE(flat.success) << flat.message;
  EXPECT_EQ(flat.number, std::optional<std::int64_t>{0});
  const auto sum = h.build.sum();
  const auto deep =
      h.build.run(sum.closure, static_cast<std::int64_t>(2 * frameLimit));
  ASSERT_FALSE(deep.success);
  ASSERT_TRUE(deep.fault);
  EXPECT_EQ(deep.fault->kind, FaultKind::Budget);
  EXPECT_EQ(deep.fault->dimension, std::optional{BudgetDimension::Depth});
}

TEST(ClosureSelfTest, TheSelfSourceRoundTripsThroughTheDescriptor) {
  Harness h;
  const auto made   = h.build.sum();
  const auto parsed = h.vm.closureDescriptor(made.descriptor);
  ASSERT_TRUE(parsed) << parsed.error().message;
  ASSERT_EQ(parsed->frameInputs.size(), 2U);
  EXPECT_EQ(parsed->frameInputs[0].source, ClosureInputSource::Self);
  EXPECT_EQ(parsed->frameInputs[0].index, 0U);
  EXPECT_EQ(parsed->frameInputs[1].source, ClosureInputSource::Applied);
  // Self is not a formal: the closure still takes one actual.
  EXPECT_EQ(parsed->maxFormalCount, 1U);
}

/// A frame of @p ports whose descriptor is attempted over @p inputs.
std::expected<CellRef, ClosureDescriptorError>
describe(Harness &h, const std::vector<FramePort> &ports,
         const std::vector<ClosureFrameInput> &inputs,
         const std::size_t formals = 0) {
  const auto ret = h.build.op(OpcodeKind::ReturnFrame);
  std::vector<CellRef> locals;
  for (const auto &port : ports) locals.push_back(port.slot);
  const auto frame = h.vm.makeFrameDescriptor(FrameDescriptorSpec{
      .entry = ret, .locals = locals, .argumentPorts = ports});
  EXPECT_TRUE(frame);
  return h.vm.makeClosureDescriptor({.frameDescriptor = *frame,
                                     .maxFormalCount  = formals,
                                     .frameInputs     = inputs});
}

TEST(ClosureSelfTest, AMisplacedSelfSourceIsRefusedByName) {
  Harness h;
  const auto cell = [&] { return h.arena.makeCell("port"); };
  const auto twice =
      describe(h, {cell(), cell()},
               {{ClosureInputSource::Self, 0}, {ClosureInputSource::Self, 0}});
  ASSERT_FALSE(twice);
  EXPECT_THAT(twice.error().message,
              HasSubstr("closure self source must map once to a Cell port"));
  const auto stream = describe(h, {{cell(), FramePortKind::Stream}},
                               {{ClosureInputSource::Self, 0}});
  ASSERT_FALSE(stream);
  EXPECT_THAT(stream.error().message,
              HasSubstr("closure self source must map once to a Cell port"));
  const auto indexed = describe(h, {cell()}, {{ClosureInputSource::Self, 1}});
  ASSERT_FALSE(indexed);
  EXPECT_THAT(indexed.error().message,
              HasSubstr("closure self source must map once to a Cell port"));
  EXPECT_TRUE(describe(h, {cell()}, {{ClosureInputSource::Self, 0}}))
      << "control: one Self on a Cell port is accepted";
}

TEST(ClosureSelfTest,
     ASelfClosureAppliedThroughACopyOfItsHandleSuppliesTheRoot) {
  Harness h;
  const auto made = h.build.returnsSelf();
  // A cell that merely refers to the closure, as a variable or a result does.
  const auto copy   = h.arena.makeCell("a reference to the closure");
  const auto copyOp = h.build.op(OpcodeKind::CopyCellRefs);
  h.core.bindInput(copyOp, made.closure);
  h.core.bindOutput(copyOp, copy);
  const auto apply =
      h.build.applyOp(OpcodeKind::ApplyClosure, copy, std::nullopt);
  const auto out = h.arena.makeCell("out");
  h.core.bindOutput(apply, out);
  h.build.next(copyOp, apply);
  h.build.next(apply, h.build.op(OpcodeKind::Halt));
  const auto ran = h.build.runProgram(copyOp, out);
  ASSERT_TRUE(ran.success) << ran.message;
  EXPECT_EQ(ran.cell, std::optional{made.closure});
}

// -- REC2: the lifecycle matrix ----------------------------------------------

// T7: the closure mints exactly one record more than the closure without the
// Self port, and no cell it reaches reaches it back.
TEST(ClosureSelfLifecycleTest, ASelfClosureMintsOneRecordMoreAndHoldsNoCycle) {
  Harness h;
  const auto plainFrame = [&] {
    const auto n     = h.arena.makeCell("n");
    const auto ret   = h.build.op(OpcodeKind::ReturnFrame);
    const auto frame = h.vm.makeFrameDescriptor(FrameDescriptorSpec{
        .entry = ret, .locals = {n}, .argumentPorts = {n}, .resultPorts = {n}});
    EXPECT_TRUE(frame);
    return *frame;
  };
  const auto selfFrame = [&] {
    const auto self = h.arena.makeCell("self");
    const auto n    = h.arena.makeCell("n");
    const auto ret  = h.build.op(OpcodeKind::ReturnFrame);
    const auto frame =
        h.vm.makeFrameDescriptor(FrameDescriptorSpec{.entry         = ret,
                                                     .locals        = {self, n},
                                                     .argumentPorts = {self, n},
                                                     .resultPorts   = {n}});
    EXPECT_TRUE(frame);
    return *frame;
  };
  const auto plain = plainFrame();
  const auto with  = selfFrame();
  const auto mint  = [&](const CellRef frame,
                        std::vector<ClosureFrameInput> inputs) {
    const auto before     = h.arena.cellCount();
    const auto descriptor = h.vm.makeClosureDescriptor(
        {.frameDescriptor = frame, .maxFormalCount = 1, .frameInputs = inputs});
    EXPECT_TRUE(descriptor);
    const auto value = h.vm.makeClosureValue(*descriptor, {});
    EXPECT_TRUE(value);
    return std::pair{h.arena.cellCount() - before, *value};
  };
  const auto [plainCells, plainRoot] =
      mint(plain, {{ClosureInputSource::Applied, 0}});
  const auto [selfCells, selfRoot] = mint(
      with, {{ClosureInputSource::Self, 0}, {ClosureInputSource::Applied, 0}});
  EXPECT_EQ(selfCells, plainCells + 1)
      << "the descriptor gains the one input.self record";

  // No cell cycle through the root: of the cells the closure was made of, none
  // is a reference to it, and the VM reports it names nothing that is itself.
  // (A fresh arena numbers a cell by its place, so the cells minted for the
  // Self closure are the contiguous range below.)
  const auto selfBase = h.arena.cellCount() - selfCells;
  bool namesRoot      = false;
  for (auto cell = static_cast<CellRef>(selfBase);
       cell < static_cast<CellRef>(h.arena.cellCount()); ++cell)
    if (h.arena.contains(cell))
      if (const auto target = h.arena.handleTarget(cell))
        namesRoot = namesRoot || *target == selfRoot;
  EXPECT_FALSE(namesRoot) << "no cell of a Self closure refers to its root";
  const auto references = h.vm.closureReferences(selfRoot);
  ASSERT_TRUE(references);
  EXPECT_EQ(std::ranges::count(*references, selfRoot), 0)
      << "the VM sees no reference from the closure to itself";
}

/// A VM with no history, the way a query's VM is: a collection renames the
/// tables of the VM it is given, and a VM that has run a frame keeps backing
/// cells it cannot rename, so the runs around a collection use fresh ones.
struct FreshVm {
  Harness &h;
  VortexVM vm{h.core};
  Builder build{h.arena, h.core, vm};
};

// T3, T5, T6: collection moves the root; Self is the moved root.
TEST(ClosureSelfLifecycleTest, ACollectionMovesASelfClosureAndSelfFollows) {
  Harness h;
  const auto pinned = static_cast<std::uint32_t>(h.arena.cellCount());
  (void)h.arena.makeCell("dead");
  const auto sum  = h.build.sum();
  const auto same = h.build.sameAsActual();
  FreshVm live{h};
  const auto before = live.build.run(sum.closure, 12);
  ASSERT_TRUE(before.success) << before.message;
  // A finished cursor is linked from home's rank, an older cell, which would
  // keep a younger cell it links to in place.
  live.vm.pruneCursors(noCell);
  const std::vector<CellRef> roots{sum.closure, same.closure};
  auto done = reclaimRoots(
      h.core, nullptr,
      {.pinned = pinned, .roots = roots, .namedBy = namedByNothing});
  ASSERT_TRUE(done) << toString(done.error().reason);
  const CellRef movedSum  = done->to(sum.closure);
  const CellRef movedSame = done->to(same.closure);
  ASSERT_NE(movedSum, sum.closure);
  FreshVm moved{h};
  const auto after = moved.build.run(movedSum, 12);
  ASSERT_TRUE(after.success) << after.message;
  EXPECT_EQ(after.number, before.number);
  EXPECT_EQ(after.cycles, before.cycles)
      << "the moved closure costs what the live one did";
  // T6: the self cell is the callee after the move, as before it.
  const auto apply =
      moved.build.applyOp(OpcodeKind::ApplyClosure, movedSame, movedSame);
  const auto out = h.arena.makeCell("out");
  h.core.bindOutput(apply, out);
  moved.build.next(apply, moved.build.op(OpcodeKind::Halt));
  const auto identity = moved.build.runProgram(apply, out);
  ASSERT_TRUE(identity.success) << identity.message;
  EXPECT_EQ(identity.truth, std::optional{true});
  // And the number it left behind does not run.
  EXPECT_FALSE(moved.build.run(sum.closure, 3).success);
}

// T10: dropping the last reference returns every cell.
TEST(ClosureSelfLifecycleTest, ACollectionReturnsEveryCellOfADroppedClosure) {
  Harness h;
  const auto pinned = static_cast<std::uint32_t>(h.arena.cellCount());
  const auto sum    = h.build.sum();
  {
    FreshVm live{h};
    ASSERT_TRUE(live.build.run(sum.closure, 6).success);
    live.vm.pruneCursors(noCell);
  }
  const std::vector<CellRef> none;
  const auto done = reclaimRoots(
      h.core, nullptr,
      {.pinned = pinned, .roots = none, .namedBy = namedByNothing});
  ASSERT_TRUE(done) << toString(done.error().reason);
  EXPECT_EQ(h.arena.cellCount(), pinned)
      << "reachability: nothing of the closure is left once it is unreferenced";
  // A closure still referenced keeps exactly what it needs, no more: the
  // second collection finds the first left nothing it can take.
  const auto again = h.build.sum();
  const std::vector<CellRef> roots{again.closure};
  const auto first = reclaimRoots(
      h.core, nullptr,
      {.pinned = pinned, .roots = roots, .namedBy = namedByNothing});
  ASSERT_TRUE(first) << toString(first.error().reason);
  const auto held = h.arena.cellCount();
  const std::vector<CellRef> rooted{first->to(again.closure)};
  const auto second = reclaimRoots(
      h.core, nullptr,
      {.pinned = pinned, .roots = rooted, .namedBy = namedByNothing});
  ASSERT_TRUE(second) << toString(second.error().reason);
  EXPECT_EQ(h.arena.cellCount(), held);
}

// T3, T5 (copy-out): what a settle does to a result closure.
TEST(ClosureSelfLifecycleTest, ACopiedOutSelfClosureIsItsOwnSelf) {
  Harness h;
  const auto floor = h.arena.mark();
  const auto sum   = h.build.sum();
  const auto same  = h.build.sameAsActual();
  const auto live  = h.build.run(sum.closure, 9);
  ASSERT_TRUE(live.success) << live.message;
  const std::vector<CellRef> result{sum.closure, same.closure};
  const auto captured = CopyOut::capture(
      h.arena, floor, result, h.core.dims().runtimeObjectClaim, shareNothing);
  ASSERT_TRUE(captured) << toString(captured.error());
  const auto registrations = h.vm.registrationsOf(captured->sources());
  expectMarkOrder(h.arena.release(floor));
  h.vm.pruneAssemblyState();
  const auto replacements = captured->materialize(h.arena);
  h.vm.adoptRegistrations(registrations, replacements);
  std::vector<CellRef> remade;
  for (const auto &[from, to] : replacements) remade.push_back(to);
  refreshClosureWitnesses(h.core, remade);
  const CellRef sumCopy  = replacements.at(sum.closure);
  const CellRef sameCopy = replacements.at(same.closure);
  const auto ran         = h.build.run(sumCopy, 9);
  ASSERT_TRUE(ran.success) << ran.message;
  EXPECT_EQ(ran.number, live.number);
  EXPECT_EQ(ran.cycles, live.cycles);
  const auto apply =
      h.build.applyOp(OpcodeKind::ApplyClosure, sameCopy, sameCopy);
  const auto out = h.arena.makeCell("out");
  h.core.bindOutput(apply, out);
  h.build.next(apply, h.build.op(OpcodeKind::Halt));
  const auto identity = h.build.runProgram(apply, out);
  ASSERT_TRUE(identity.success) << identity.message;
  EXPECT_EQ(identity.truth, std::optional{true});
}

// project($f, {*}) copies a closure as a new identity: the copy's Self is the
// copy, not the source.
TEST(ClosureSelfLifecycleTest, AProjectedCopyIsItsOwnSelf) {
  Harness h;
  const auto same = h.build.sameAsActual();
  const auto self = h.build.returnsSelf();
  advanceEpoch(h);
  EdgeSelection everything;
  everything.everything = true;
  const std::vector<CellRef> subjects{same.closure, self.closure};
  std::vector<CellRef> minted;
  const auto copied =
      copyTopology(h.arena, subjects, everything, h.core.dims().clone,
                   h.core.dims().runtimeObjectClaim, std::nullopt, &minted);
  ASSERT_TRUE(copied) << toString(copied.error());
  refreshClosureWitnesses(h.core, minted);
  const CellRef sameCopy = (*copied)[0];
  const CellRef selfCopy = (*copied)[1];
  ASSERT_NE(selfCopy, self.closure);
  const auto ran = h.build.run(selfCopy, std::nullopt);
  ASSERT_TRUE(ran.success) << ran.message;
  EXPECT_EQ(ran.cell, std::optional{selfCopy})
      << "the copy supplies itself, not the closure it was copied from";
  const auto apply =
      h.build.applyOp(OpcodeKind::ApplyClosure, sameCopy, sameCopy);
  const auto out = h.arena.makeCell("out");
  h.core.bindOutput(apply, out);
  h.build.next(apply, h.build.op(OpcodeKind::Halt));
  const auto identity = h.build.runProgram(apply, out);
  ASSERT_TRUE(identity.success) << identity.message;
  EXPECT_EQ(identity.truth, std::optional{true});
  const auto crossed =
      h.build.applyOp(OpcodeKind::ApplyClosure, sameCopy, same.closure);
  const auto crossOut = h.arena.makeCell("out");
  h.core.bindOutput(crossed, crossOut);
  h.build.next(crossed, h.build.op(OpcodeKind::Halt));
  const auto cross = h.build.runProgram(crossed, crossOut);
  ASSERT_TRUE(cross.success) << cross.message;
  EXPECT_EQ(cross.truth, std::optional{false}) << "the copy is not the source";
}

// T8: stale refusal by name, at apply, tail-apply, capture and export.
TEST(ClosureSelfLifecycleTest, AStaleSelfClosureRefusesByNameWhereItIsUsed) {
  Harness h;
  advanceEpoch(h);
  const auto sum = h.build.sum();
  ASSERT_TRUE(h.build.run(sum.closure, 3).success);
  forgeStale(h, sum.closure);
  const auto applied = h.build.run(sum.closure, 3);
  ASSERT_FALSE(applied.success);
  EXPECT_THAT(applied.message, HasSubstr("ApplyClosure: closure"));
  EXPECT_THAT(applied.message, HasSubstr("is stale"));

  const auto outer    = h.build.returnsSelf();
  const auto captured = h.vm.makeClosureValue(
      outer.descriptor, std::vector<std::vector<CellRef>>{});
  ASSERT_TRUE(captured) << "control: a descriptor with no capture";
  const auto fresh  = h.build.sum();
  const auto tailer = h.build.tailsToCapture(fresh.closure);
  ASSERT_TRUE(h.build.run(tailer.closure, 2).success)
      << "control: a fresh target is tail-applied";
  forgeStale(h, fresh.closure);
  const auto tailed = h.build.run(tailer.closure, 2);
  ASSERT_FALSE(tailed.success);
  EXPECT_THAT(tailed.message, HasSubstr("TailApplyClosure: closure"));
  EXPECT_THAT(tailed.message, HasSubstr("is stale"));

  const auto captor = h.vm.makeClosureValue(
      tailer.descriptor, std::vector<std::vector<CellRef>>{{sum.closure}});
  ASSERT_FALSE(captor);
  EXPECT_THAT(captor.error().message, HasSubstr("closure capture"));
  EXPECT_THAT(captor.error().message, HasSubstr("is stale"));
}

// T8: a Self closure is the arena's, so an arena assigned over refuses it.
TEST(ClosureSelfLifecycleTest, AnArenaAssignedOverRefusesTheSelfClosureItHeld) {
  Harness h;
  const auto sum = h.build.sum();
  ASSERT_TRUE(h.build.run(sum.closure, 3).success);
  const ArenaManifold snapshot = h.arena;
  h.arena                      = snapshot;
  const auto ran               = h.build.run(sum.closure, 3);
  ASSERT_FALSE(ran.success);
  EXPECT_THAT(ran.message, HasSubstr("is stale"));
}

// T9: a recursion past the frame limit is a Depth budget stop, leaves the
// arena as it was, and uses no host stack: it runs here on a thread whose
// stack is far smaller than the recursion would need if the VM recursed.
struct DeepRun {
  bool refused{};
  std::optional<FaultCause> fault;
  std::size_t cellsBefore{};
  std::size_t cellsAfter{};
  std::size_t depthAfter{};
  std::int64_t depthRequested{};
};

void *deepRun(void *argument) {
  auto *result = static_cast<DeepRun *>(argument);
  Harness h;
  const auto sum      = h.build.sum();
  const auto program  = h.build.program(sum.closure, result->depthRequested);
  result->cellsBefore = h.arena.cellCount();
  const auto cursor   = h.vm.spawnCursor(program.entry, "deep");
  const auto done     = h.vm.run(cursor, 10'000'000);
  result->refused     = !done.success;
  result->fault       = done.fault;
  result->cellsAfter  = h.arena.cellCount();
  result->depthAfter  = h.vm.activationDepth(cursor);
  return nullptr;
}

TEST(ClosureSelfLifecycleTest, PastTheFrameLimitIsADepthStopOnASmallHostStack) {
  DeepRun result;
  result.depthRequested = 100'000;
  pthread_attr_t attributes;
  ASSERT_EQ(pthread_attr_init(&attributes), 0);
  ASSERT_EQ(pthread_attr_setstacksize(&attributes, 256 * 1024), 0);
  pthread_t thread;
  ASSERT_EQ(pthread_create(&thread, &attributes, deepRun, &result), 0);
  ASSERT_EQ(pthread_join(thread, nullptr), 0);
  pthread_attr_destroy(&attributes);
  EXPECT_TRUE(result.refused);
  ASSERT_TRUE(result.fault);
  EXPECT_EQ(result.fault->kind, FaultKind::Budget);
  EXPECT_EQ(result.fault->dimension, std::optional{BudgetDimension::Depth});
  EXPECT_LE(result.depthAfter, FrameLimits{}.maxDepth);
}

// T3, T5: export, save, load and run; promote, save, load and run.
struct TempDir {
  fs::path path =
      test_support::scratchRoot() /
      ("closure_self_" +
       std::to_string(
           std::chrono::steady_clock::now().time_since_epoch().count()));
  TempDir() { fs::create_directories(path); }
  ~TempDir() {
    std::error_code ignored;
    fs::remove_all(path, ignored);
  }
};

std::optional<std::int64_t> runReloaded(xanadu::Store &reloaded,
                                        const std::optional<CellRef> entry) {
  const auto manifold =
      reloaded.rebuildManifold(reloaded.primaryCurrentVersion());
  ArenaManifold arena(&manifold, reloaded);
  VortexCore core(arena);
  VortexVM vm(core);
  const auto start =
      entry ? entry
            : arena.linked(core.home(), core.dims().spin, DimVector::POS);
  if (!start) return std::nullopt;
  auto apply = *start;
  while (vm.getOpcodeKind(apply) != OpcodeKind::ApplyClosure)
    if (const auto following =
            arena.linked(apply, core.dims().spin, DimVector::POS))
      apply = *following;
    else
      return std::nullopt;
  const auto outputs = core.outputsOf(apply);
  if (outputs.size() != 1) {
    ADD_FAILURE() << "reloaded entry has " << outputs.size() << " outputs, "
                  << core.inputsOf(apply).size() << " inputs";
    return std::nullopt;
  }
  const auto cursor = vm.spawnCursor(*start, "closure-self-reload");
  const auto done   = vm.run(cursor, 100'000);
  if (!done.success) {
    ADD_FAILURE() << done.errorMessage;
    return std::nullopt;
  }
  const auto cells = vm.resultCells(cursor, outputs.front());
  return cells.size() == 1 ? arena.asInt64(cells.front()) : std::nullopt;
}

TEST(ClosureSelfLifecycleTest, AnExportedSelfClosureRunsAsTheLiveOneDoes) {
  TempDir temporary;
  auto scroll = std::make_shared<xanadu::UserPermascroll>(
      xanadu::UserPermascroll::Config{.storageDir = temporary.path / "scroll"});
  std::optional<std::int64_t> live;
  {
    Harness h;
    const auto sum     = h.build.sum();
    const auto program = h.build.program(sum.closure, 10);
    expectWritten(h.arena.link(h.core.home(), h.core.dims().spin,
                               DimVector::POS, program.entry));
    live = h.build.runProgram(program.entry, program.out).number;
    ASSERT_EQ(live, std::optional<std::int64_t>{55});
    xanadu::Store store(scroll);
    static_cast<void>(exportProgram(
        h.core, h.vm, std::vector<CellRef>{program.entry}, store));
    store.save((temporary.path / "program").string());
  }
  xanadu::Store reloaded(scroll);
  reloaded.load((temporary.path / "program").string());
  EXPECT_EQ(runReloaded(reloaded, std::nullopt), live);
}

TEST(ClosureSelfLifecycleTest, APromotedSelfClosureRunsAsTheLiveOneDoes) {
  TempDir temporary;
  auto scroll = std::make_shared<xanadu::UserPermascroll>(
      xanadu::UserPermascroll::Config{.storageDir = temporary.path / "scroll"});
  CellRef entry{};
  std::optional<std::int64_t> live;
  {
    xanadu::Store store(scroll);
    const auto genesis = store.sliceGenesis({});
    const auto base    = store.rebuildManifold(genesis);
    VortexHost host(&base);
    auto &ctx = host.primaryContext();
    Builder build{ctx.arena, ctx.core, ctx.vm};
    (void)build.returnsSelf();
    const auto sum     = build.sum();
    const auto program = build.program(sum.closure, 10);
    live               = build.runProgram(program.entry, program.out).number;
    ASSERT_EQ(live, std::optional<std::int64_t>{55});
    const auto promoted =
        host.promoteAndAttachToStore(program.entry, zigzag::noCell, "d.spin",
                                     DimVector::POS, store, genesis);
    ASSERT_TRUE(promoted.has_value());
    entry = promoted->cells.front();
    store.save((temporary.path / "program").string());
  }
  xanadu::Store reloaded(scroll);
  reloaded.load((temporary.path / "program").string());
  EXPECT_EQ(runReloaded(reloaded, entry), live);
}

TEST(ClosureSelfLifecycleTest, ExportRefusesAStaleSelfClosureByName) {
  TempDir temporary;
  auto scroll = std::make_shared<xanadu::UserPermascroll>(
      xanadu::UserPermascroll::Config{.storageDir = temporary.path / "scroll"});
  Harness h;
  advanceEpoch(h);
  const auto sum     = h.build.sum();
  const auto program = h.build.program(sum.closure, 3);
  expectWritten(h.arena.link(h.core.home(), h.core.dims().spin, DimVector::POS,
                             program.entry));
  forgeStale(h, sum.closure);
  xanadu::Store store(scroll);
  const auto before = store.latest();
  try {
    (void)exportProgram(h.core, h.vm, std::vector<CellRef>{program.entry},
                        store);
    FAIL() << "export accepted a stale closure";
  } catch (const std::runtime_error &error) {
    EXPECT_THAT(std::string{error.what()}, HasSubstr("stale closure"));
  }
  EXPECT_EQ(store.latest(), before);
}

// T12: no opcode was added for self; TailApplyClosure keeps ordinal 112, and
// the only later rows are the epistemic ones, ext.linked-calls', HostRequest
// and ext.lazy's.
TEST(ClosureSelfLifecycleTest, NoOpcodeWasAddedForSelf) {
  // 113 rows for the closure work: ordinals 0 .. 112, TailApplyClosure the
  // last of them (design note 3.1). The epistemic opcodes follow it, through
  // ScopedEvaluate at 133, then OAF-23's LinkedCall, LinkedCallEach, Collect,
  // Keep and LinkedValue, then HostRequest, and Delay, Force, ForceDeep and
  // UnifyLazy last, at 143.
  EXPECT_EQ(static_cast<std::size_t>(OpcodeKind::TailApplyClosure), 112U);
  EXPECT_EQ(opcodeCount, 144U);
  EXPECT_EQ(lastOpcode, OpcodeKind::UnifyLazy);
}

// T13: sealing is as before.
TEST(ClosureSelfLifecycleTest, SealingAProgramThatAppliesASelfClosureRefuses) {
  for (const auto kind :
       {OpcodeKind::ApplyClosure, OpcodeKind::TailApplyClosure}) {
    const auto &row = opcodeInfo(kind);
    EXPECT_FALSE(row.meshRunnable) << row.identifier;
    ASSERT_TRUE(row.meshRefusal) << row.identifier;
    const mesh::VortexProgram program{
        .cells        = {{}, {}, {}, {}},
        .instructions = {{0, kind, {2}, {3}, 1},
                         {1, OpcodeKind::Halt, {}, {}, {}}},
        .entry        = 0,
        .outputs      = {{3, false}}};
    const auto sealed = mesh::sealVortexProgram(program);
    ASSERT_FALSE(sealed) << row.identifier;
    EXPECT_EQ(sealed.error(), std::string{*row.meshRefusal});
  }
}

} // namespace
} // namespace zigzag::vortex
