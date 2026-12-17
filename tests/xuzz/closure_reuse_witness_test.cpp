/**
 * @file closure_reuse_witness_test.cpp
 * @brief REUSEWITNESS (design/projects/vortex-arena-moves-closures.md section
 * 15): a runtime object is never a bare integer. The number of a closure that
 * was released and re-minted by CreateClosure names a correctly witnessed
 * closure, so no epoch box can refuse it; the answer is that no integer names
 * a runtime object at all. IntOfCell and CellOfInt refuse one by name, and the
 * opcodes that create one write their result slot as a reference, which a
 * copy, a reclaim and a copy-out follow.
 *
 * R1 to R6 are the routes of section 15.2; each asserts the named refusal (or
 * the reference) and that the closure that now lives at the old number never
 * ran. The controls at the end are holders that stay legal.
 *
 * The routes are DISABLED_ in the first stage (S1), where they are red: each
 * is enabled by the stage that makes it pass (S2 the reference slots, S3 the
 * two refusals).
 */
#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "../support/scratch_dir.hpp"
#include "common/xanadu/store.hpp"
#include "common/xanadu/user_permascroll.hpp"
#include "common/xanadu/vortex/closure_witness.hpp"
#include "common/xanadu/vortex/program_export.hpp"
#include "common/xanadu/vortex/reclaim_roots.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"
#include "common/xanadu/zigzag/arena_copy_out.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"

namespace zigzag::vortex {
namespace {

using testing::HasSubstr;
namespace fs = std::filesystem;

constexpr auto namedByNothing =
    [](CellRef, gleditor::cpp26::function_ref<void(CellRef)>) {};

/// A VM over a fresh arena that has already made one closure, so the witness
/// dimension exists below every mark a test takes (section 14.1).
struct Harness {
  ArenaManifold arena;
  VortexCore core{arena};
  VortexVM vm{core};

  Harness() { (void)makeClosure(0); }

  struct Made {
    CellRef closure{};
    CellRef descriptor{};
    CellRef captured{};
  };

  /// A closure over one captured cell. Its body answers that cell, so a
  /// closure that ran is visible as its captured number.
  Made makeClosure(const std::int64_t captured) {
    Made made;
    const auto slot  = arena.makeCell("captured stream");
    const auto body  = vm.mintOpcode(OpcodeKind::ReturnFrame);
    const auto frame = vm.makeFrameDescriptor(FrameDescriptorSpec{
        .entry         = body,
        .locals        = {slot},
        .argumentPorts = {{slot, FramePortKind::Stream}},
        .resultPorts   = {{slot, FramePortKind::Stream}},
    });
    EXPECT_TRUE(frame);
    core.bindInput(body, *frame);
    const auto descriptor = vm.makeClosureDescriptor(ClosureDescriptorSpec{
        .frameDescriptor    = *frame,
        .captureStreamCount = 1,
        .maxFormalCount     = 0,
        .frameInputs        = {{ClosureInputSource::Capture, 0}},
    });
    EXPECT_TRUE(descriptor);
    made.descriptor  = descriptor.value_or(0);
    made.captured    = arena.makeScalarCell(captured);
    const auto value = vm.makeClosureValue(
        made.descriptor, std::vector<std::vector<CellRef>>{{made.captured}});
    EXPECT_TRUE(value);
    made.closure = value.value_or(0);
    return made;
  }

  /// A closure descriptor with no captures and no ports, for CreateClosure to
  /// run over (the opcode's only input).
  CellRef bareDescriptor() {
    const auto body  = vm.mintOpcode(OpcodeKind::ReturnFrame);
    const auto frame = vm.makeFrameDescriptor(FrameDescriptorSpec{
        .entry = body,
    });
    EXPECT_TRUE(frame);
    core.bindInput(body, *frame);
    const auto descriptor = vm.makeClosureDescriptor(ClosureDescriptorSpec{
        .frameDescriptor    = *frame,
        .captureStreamCount = 0,
        .maxFormalCount     = 0,
    });
    EXPECT_TRUE(descriptor);
    return descriptor.value_or(0);
  }

  ExecutionResult convert(const OpcodeKind kind, const CellRef in,
                          const CellRef out) {
    const auto opcode = vm.mintOpcode(kind);
    core.bindInput(opcode, in);
    core.bindOutput(opcode, out);
    return vm.step(vm.spawnCursor(opcode));
  }

  /// One CreateClosure over @p descriptor; the slot it wrote.
  CellRef createClosure(const CellRef descriptor) {
    const auto slot   = arena.makeCell("closure result slot");
    const auto create = vm.mintOpcode(OpcodeKind::CreateClosure);
    core.bindInput(create, descriptor);
    core.bindOutput(create, slot);
    const auto done = vm.step(vm.spawnCursor(create));
    EXPECT_TRUE(done.success) << done.errorMessage;
    return slot;
  }
};

/// What applying @p closure answers, or the refusal.
struct Applied {
  bool success{};
  std::string message;
  std::optional<std::int64_t> answer;
};

Applied apply(Harness &h, const CellRef closure, const bool withOutput = true) {
  const auto op = h.vm.mintOpcode(OpcodeKind::ApplyClosure);
  h.core.bindInput(op, closure);
  h.core.bindInput(op, h.arena.makeScalarCell(static_cast<std::int64_t>(
                           ClosureCallMode::Explicit)));
  h.core.bindInput(op, h.arena.makeCell("hidden context"));
  h.core.bindInput(op, h.arena.makeScalarCell(std::int64_t{0}));
  const auto out = h.arena.makeCell("out");
  if (withOutput) h.core.bindOutput(op, out);
  const auto halt = h.vm.mintOpcode(OpcodeKind::Halt);
  expectWritten(h.arena.link(op, h.core.dims().spin, DimVector::POS, halt));
  const auto cursor = h.vm.spawnCursor(op, "closure_reuse_witness_test");
  const auto done   = h.vm.run(cursor, 200);
  Applied result{.success = done.success, .message = done.errorMessage};
  if (done.success && withOutput)
    if (const auto cells = h.vm.resultCells(cursor, out); cells.size() == 1)
      result.answer = h.arena.asInt64(cells.front());
  return result;
}

/// How far into one makeClosure() its root is minted, so a test can pad the
/// arena until the root lands on a chosen number: the way a program that
/// re-mints after a release or a collection reuses one.
std::size_t rootOffset(Harness &h) {
  const auto before = h.arena.cellCount();
  const auto made   = h.makeClosure(0);
  return *h.arena.denseOf(made.closure) - before;
}

/// A closure whose root is @p number, made after plain padding.
std::optional<Harness::Made> mintAt(Harness &h, const CellRef number,
                                    const std::int64_t captured,
                                    const std::size_t offset) {
  const auto wanted = *h.arena.denseOf(number) - offset;
  while (h.arena.cellCount() < wanted) (void)h.arena.makeCell("padding");
  if (h.arena.cellCount() != wanted) return std::nullopt;
  const auto made = h.makeClosure(captured);
  if (made.closure != number) return std::nullopt;
  return made;
}

// -- R1: a number kept across a release ------------------------------------

// The number is data below the mark; the closure it named is released and a
// different closure takes the number. Converting the number back must not
// yield that other closure, and must not run it.
TEST(ClosureReuseWitnessTest,
     DISABLED_R1ANumberKeptAcrossAReleaseNamesNoClosure) {
  Harness h;
  const auto offset = rootOffset(h);
  const auto kept   = h.arena.makeScalarCell(std::int64_t{0});
  const auto floor  = h.arena.mark();
  const auto first  = h.makeClosure(1);
  expectMarkOrder(h.arena.release(floor));
  ASSERT_FALSE(h.arena.contains(first.closure));
  // What a settle does with a data cell: the Int64 is carried unchanged.
  ASSERT_TRUE(h.arena.setValueBits(kept, xanadu::ValueKind::Int64,
                                   static_cast<std::uint64_t>(first.closure)));
  const auto second = mintAt(h, first.closure, 99, offset);
  ASSERT_TRUE(second) << "the number was not re-minted";

  const auto back = h.arena.makeCell();
  const auto done = h.convert(OpcodeKind::CellOfInt, kept, back);
  EXPECT_FALSE(done.success);
  EXPECT_THAT(done.errorMessage, HasSubstr("runtime object"));
  EXPECT_FALSE(h.vm.cellReferenceOf(back));
}

// The source of such a number: IntOfCell of a closure root refuses by name.
TEST(ClosureReuseWitnessTest, DISABLED_R1IntOfCellRefusesAClosureRoot) {
  Harness h;
  const auto made   = h.makeClosure(5);
  const auto number = h.arena.makeCell();
  const auto done   = h.convert(OpcodeKind::IntOfCell, made.closure, number);
  EXPECT_FALSE(done.success);
  EXPECT_THAT(done.errorMessage, HasSubstr("runtime object"));
  EXPECT_FALSE(h.arena.asInt64(number));
}

// -- R2: a number kept across a collection ---------------------------------

TEST(ClosureReuseWitnessTest,
     DISABLED_R2ANumberKeptAcrossACollectionNamesNoClosure) {
  Harness h;
  const auto offset = rootOffset(h);
  const auto kept   = h.arena.makeScalarCell(std::int64_t{0});
  const auto pinned = static_cast<std::uint32_t>(h.arena.cellCount());
  // Enough dead cells that the root moves below the number it leaves, which
  // the next closure then takes.
  for (int dead = 0; dead < 64; ++dead) (void)h.arena.makeCell("dead");
  const auto first = h.makeClosure(7);
  ASSERT_TRUE(h.arena.setValueBits(kept, xanadu::ValueKind::Int64,
                                   static_cast<std::uint64_t>(first.closure)));
  const std::vector<CellRef> roots{first.closure};
  const auto done = reclaimRoots(
      h.core, &h.vm,
      {.pinned = pinned, .roots = roots, .namedBy = namedByNothing});
  ASSERT_TRUE(done);
  const CellRef moved = done->to(first.closure);
  ASSERT_NE(moved, first.closure);
  const auto second = mintAt(h, first.closure, 99, offset);
  ASSERT_TRUE(second) << "the number the closure left was not re-minted";

  const auto back      = h.arena.makeCell();
  const auto converted = h.convert(OpcodeKind::CellOfInt, kept, back);
  EXPECT_FALSE(converted.success);
  EXPECT_THAT(converted.errorMessage, HasSubstr("runtime object"));
  const auto ran = apply(h, moved);
  ASSERT_TRUE(ran.success) << ran.message;
  EXPECT_EQ(ran.answer, std::optional<std::int64_t>{7});
}

// -- R3, R4: the slot's content is a reference ------------------------------

// A copy of the slot's value takes the reference, which a release re-numbers
// and a copy-out re-points; with a bare number it took a number.
TEST(ClosureReuseWitnessTest,
     DISABLED_R3CreateClosureWritesItsSlotAsAReference) {
  Harness h;
  const auto slot = h.createClosure(h.bareDescriptor());
  ASSERT_TRUE(h.vm.resultCell(slot));
  EXPECT_EQ(h.arena.valueKindOf(slot), xanadu::ValueKind::OpHandle);
  EXPECT_EQ(h.arena.handleTarget(slot), h.vm.resultCell(slot));
  EXPECT_TRUE(h.vm.closureValue(*h.vm.resultCell(slot)));
}

TEST(ClosureReuseWitnessTest,
     DISABLED_R4CheckClosureCallWritesItsSlotAsAReference) {
  Harness h;
  const auto made = h.makeClosure(3);
  const auto out  = h.arena.makeCell("checked handle");
  const auto op   = h.vm.mintOpcode(OpcodeKind::CheckClosureCall);
  h.core.bindInput(op, made.closure);
  h.core.bindInput(op, h.arena.makeScalarCell(static_cast<std::int64_t>(
                           ClosureCallMode::Contextual)));
  h.core.bindInput(op, h.arena.makeScalarCell(std::int64_t{0}));
  h.core.bindOutput(op, out);
  const auto done = h.vm.step(h.vm.spawnCursor(op));
  ASSERT_TRUE(done.success) << done.errorMessage;
  EXPECT_EQ(h.arena.valueKindOf(out), xanadu::ValueKind::OpHandle);
  EXPECT_EQ(h.arena.handleTarget(out), std::optional{made.closure});
}

// A closure in a result slot is carried out of a program like any result: its
// reference is re-pointed at the copy. A bare number naming the closure is
// refused by copy-out ("integer naming a runtime object the program minted").
TEST(ClosureReuseWitnessTest, DISABLED_AClosureSlotIsCarriedOutOfAProgram) {
  Harness h;
  const auto floor = h.arena.mark();
  const auto slot  = h.createClosure(h.bareDescriptor());
  const std::vector<CellRef> cells{slot};
  const auto captured =
      CopyOut::capture(h.arena, floor, cells, h.core.dims().runtimeObjectClaim,
                       [](CellRef) { return false; });
  ASSERT_TRUE(captured) << toString(captured.error());
  expectMarkOrder(h.arena.release(floor));
  const auto replaced = captured->materialize(h.arena);
  const auto copy     = replaced.find(slot);
  ASSERT_NE(copy, replaced.end());
  EXPECT_EQ(h.arena.valueKindOf(copy->second), xanadu::ValueKind::OpHandle);
  const auto target = h.arena.handleTarget(copy->second);
  ASSERT_TRUE(target);
  EXPECT_TRUE(
      isRuntimeObject(h.arena, *target, h.core.dims().runtimeObjectClaim));
}

// -- R6: a lens root named by a number -------------------------------------

// A lens root is a closure root, so the same refusals cover it.
TEST(ClosureReuseWitnessTest, DISABLED_R6ALensRootIsARuntimeObjectToo) {
  Harness h;
  const auto made = h.makeClosure(2);
  EXPECT_TRUE(
      isRuntimeObject(h.arena, made.closure, h.core.dims().runtimeObjectClaim));
  const auto number =
      h.arena.makeScalarCell(static_cast<std::int64_t>(made.closure));
  const auto back = h.arena.makeCell();
  const auto done = h.convert(OpcodeKind::CellOfInt, number, back);
  EXPECT_FALSE(done.success);
  EXPECT_THAT(done.errorMessage, HasSubstr("runtime object"));
}

// -- every other claimed runtime object ------------------------------------

TEST(ClosureReuseWitnessTest,
     DISABLED_ADescriptorIsARuntimeObjectAndHasNoNumber) {
  Harness h;
  const auto made = h.makeClosure(4);
  const auto out  = h.arena.makeCell();
  const auto to   = h.convert(OpcodeKind::IntOfCell, made.descriptor, out);
  EXPECT_FALSE(to.success);
  EXPECT_THAT(to.errorMessage, HasSubstr("runtime object"));
  const auto number =
      h.arena.makeScalarCell(static_cast<std::int64_t>(made.descriptor));
  const auto back = h.arena.makeCell();
  const auto from = h.convert(OpcodeKind::CellOfInt, number, back);
  EXPECT_FALSE(from.success);
  EXPECT_THAT(from.errorMessage, HasSubstr("runtime object"));
}

TEST(ClosureReuseWitnessTest, DISABLED_ABindingsDescriptorHasNoNumberEither) {
  Harness h;
  const RuntimeBindingSnapshot snapshot;
  const auto descriptor = h.vm.makeBindingsDescriptor(snapshot);
  ASSERT_TRUE(descriptor);
  const auto out = h.arena.makeCell();
  const auto to  = h.convert(OpcodeKind::IntOfCell, *descriptor, out);
  EXPECT_FALSE(to.success);
  EXPECT_THAT(to.errorMessage, HasSubstr("runtime object"));
  const auto number =
      h.arena.makeScalarCell(static_cast<std::int64_t>(*descriptor));
  const auto back = h.arena.makeCell();
  const auto from = h.convert(OpcodeKind::CellOfInt, number, back);
  EXPECT_FALSE(from.success);
  EXPECT_THAT(from.errorMessage, HasSubstr("runtime object"));
}

// -- controls ---------------------------------------------------------------

// A plain cell and a dimension still convert both ways.
TEST(ClosureReuseWitnessTest, APlainCellStillRoundTrips) {
  Harness h;
  const auto plain  = h.arena.makeCell("plain");
  const auto number = h.arena.makeCell();
  ASSERT_TRUE(h.convert(OpcodeKind::IntOfCell, plain, number).success);
  const auto back = h.arena.makeCell();
  ASSERT_TRUE(h.convert(OpcodeKind::CellOfInt, number, back).success);
  EXPECT_EQ(h.vm.cellReferenceOf(back), std::optional{plain});
}

// A reference to a closure is no number: CellOfInt over a reference slot is
// still the identity, and the closure applies through it.
TEST(ClosureReuseWitnessTest,
     DISABLED_AReferenceToAClosureStillConvertsAndRuns) {
  Harness h;
  const auto slot = h.createClosure(h.bareDescriptor());
  const auto back = h.arena.makeCell();
  const auto done = h.convert(OpcodeKind::CellOfInt, slot, back);
  EXPECT_TRUE(done.success) << done.errorMessage;
  const auto ran = apply(h, slot, false);
  EXPECT_TRUE(ran.success) << ran.message;
}

// A legitimate closure applies twice.
TEST(ClosureReuseWitnessTest, AClosureAppliedTwiceAnswersTwice) {
  Harness h;
  const auto made = h.makeClosure(6);
  for (int round = 0; round < 2; ++round) {
    const auto ran = apply(h, made.closure);
    ASSERT_TRUE(ran.success) << ran.message;
    EXPECT_EQ(ran.answer, std::optional<std::int64_t>{6});
  }
}

// -- R5: a number that names a base cell ------------------------------------

struct ScratchDir {
  fs::path path =
      test_support::scratchRoot() /
      ("closure_reuse_witness_" +
       std::to_string(
           std::chrono::steady_clock::now().time_since_epoch().count()));
  ScratchDir() { fs::create_directories(path); }
  ~ScratchDir() {
    std::error_code ignored;
    fs::remove_all(path, ignored);
  }
};

// A saved program's descriptor is a base cell, fresh by definition, so no
// epoch can refuse a number that names it; the number is refused for what the
// cell is, and CreateClosure over it still writes a reference.
TEST(ClosureReuseWitnessTest,
     DISABLED_R5ANumberNamingAReloadedRuntimeObjectRefuses) {
  ScratchDir temporary;
  auto scroll = std::make_shared<xanadu::UserPermascroll>(
      xanadu::UserPermascroll::Config{.storageDir = temporary.path / "scroll"});
  {
    Harness h;
    const auto descriptor = h.bareDescriptor();
    const auto create     = h.vm.mintOpcode(OpcodeKind::CreateClosure);
    h.core.bindInput(create, descriptor);
    h.core.bindOutput(create, h.arena.makeCell("closure result slot"));
    const auto halt = h.vm.mintOpcode(OpcodeKind::Halt);
    expectWritten(
        h.arena.link(create, h.core.dims().spin, DimVector::POS, halt));
    expectWritten(h.arena.link(h.core.home(), h.core.dims().spin,
                               DimVector::POS, create));
    xanadu::Store store(scroll);
    const std::vector<CellRef> program{create, halt};
    EXPECT_FALSE(exportProgram(h.core, h.vm, program, store).isZero());
    store.save((temporary.path / "program").string());
  }
  xanadu::Store loaded(scroll);
  loaded.load((temporary.path / "program").string());
  ASSERT_TRUE(loaded.structureHead());
  const auto manifold = loaded.rebuildManifold(*loaded.structureHead());
  ArenaManifold arena(&manifold, loaded);
  VortexCore core(arena);
  VortexVM vm(core);
  const auto create =
      arena.linked(core.home(), core.dims().spin, DimVector::POS);
  ASSERT_TRUE(create);
  ASSERT_EQ(vm.getOpcodeKind(*create), OpcodeKind::CreateClosure);
  const auto descriptor = core.inputsOf(*create).front();
  ASSERT_FALSE(isEphemeral(descriptor));
  EXPECT_TRUE(
      isRuntimeObject(arena, descriptor, core.dims().runtimeObjectClaim));

  const auto number =
      arena.makeScalarCell(static_cast<std::int64_t>(descriptor));
  const auto back = arena.makeCell();
  const auto op   = vm.mintOpcode(OpcodeKind::CellOfInt);
  core.bindInput(op, number);
  core.bindOutput(op, back);
  const auto refused = vm.step(vm.spawnCursor(op));
  EXPECT_FALSE(refused.success);
  EXPECT_THAT(refused.errorMessage, HasSubstr("runtime object"));

  const auto cursor = vm.spawnCursor(*create, "reloaded");
  const auto done   = vm.run(cursor, 50);
  ASSERT_TRUE(done.success) << done.errorMessage;
  const auto slot = core.outputsOf(*create).front();
  EXPECT_EQ(arena.valueKindOf(slot), xanadu::ValueKind::OpHandle);
}

} // namespace
} // namespace zigzag::vortex
