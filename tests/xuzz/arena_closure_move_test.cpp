/**
 * @file arena_closure_move_test.cpp
 * @brief The arena moves a closure: copy-out and reclaim carry its root and
 * records like any cell, and what the VM keys by a body's cell number follows
 * (design/projects/vortex-arena-moves-closures.md).
 */
#include <gtest/gtest.h>

#include <algorithm>
#include <unordered_map>
#include <vector>

#include "common/xanadu/vortex/reclaim_roots.hpp"
#include "common/xanadu/vortex/vortex_core.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"
#include "common/xanadu/zigzag/arena_copy_out.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"
#include "common/xanadu/zigzag/arena_topology_copy.hpp"

namespace zigzag::vortex {
namespace {

constexpr auto namedByNothing =
    [](CellRef, gleditor::cpp26::function_ref<void(CellRef)>) {};

struct Harness {
  ArenaManifold arena;
  VortexCore core{arena};
  VortexVM vm{core};

  /// The first closure of an arena names its dimensions, which writes an older
  /// cell and cannot be undone by a release, so the tests make one first and
  /// start from what a session that has run a closure looks like.
  Harness() { (void)makeClosure(0); }

  /// A closure over one captured cell: root, descriptor, frame, body and the
  /// captured cell, all minted now.
  struct Made {
    CellRef closure{};
    CellRef descriptor{};
    CellRef captured{};
    CellRef body{};
  };

  Made makeClosure(const std::int64_t captured) {
    Made made;
    const auto slot  = arena.makeCell("captured stream");
    made.body        = vm.mintOpcode(OpcodeKind::ReturnFrame);
    const auto frame = vm.makeFrameDescriptor(FrameDescriptorSpec{
        .entry         = made.body,
        .locals        = {slot},
        .argumentPorts = {{slot, FramePortKind::Stream}},
        .resultPorts   = {{slot, FramePortKind::Stream}},
    });
    EXPECT_TRUE(frame);
    core.bindInput(made.body, *frame);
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
};

constexpr auto shareNothing = [](CellRef) { return false; };

// A closure the program minted is carried out like any result: the copy is a
// closure value whose records name the copies of what the source's named.
TEST(ArenaClosureMoveTest, CopyOutCarriesAClosureAndItsRecordsFollowIt) {
  Harness h;
  const auto floor = h.arena.mark();
  const auto made  = h.makeClosure(41);
  const std::vector<CellRef> result{made.closure};
  const auto captured = CopyOut::capture(
      h.arena, floor, result, h.core.dims().runtimeObjectClaim, shareNothing);
  ASSERT_TRUE(captured) << toString(captured.error());
  expectMarkOrder(h.arena.release(floor));
  const auto replacements = captured->materialize(h.arena);

  const CellRef copy = replacements.at(made.closure);
  const auto parsed  = h.vm.closureValue(copy);
  ASSERT_TRUE(parsed) << parsed.error().message;
  ASSERT_TRUE(parsed->descriptor);
  EXPECT_EQ(*parsed->descriptor, replacements.at(made.descriptor));
  ASSERT_EQ(parsed->captures.size(), 1U);
  ASSERT_EQ(parsed->captures.front().size(), 1U);
  EXPECT_EQ(parsed->captures.front().front(), replacements.at(made.captured));
  EXPECT_EQ(h.arena.asInt64(parsed->captures.front().front()),
            std::optional<std::int64_t>{41});
}

// A topology copy of a closure value is a new identity with the same
// behaviour: a new root and records over the descriptor and captures the
// source named.
TEST(ArenaClosureMoveTest, ATopologyCopyOfAClosureNamesTheSameDescriptor) {
  Harness h;
  const auto made = h.makeClosure(41);
  EdgeSelection everything;
  everything.everything = true;
  const std::vector<CellRef> subjects{made.closure};
  const auto copied = copyTopology(h.arena, subjects, everything,
                                   h.core.dims().clone,
                                   h.core.dims().runtimeObjectClaim);
  ASSERT_TRUE(copied) << toString(copied.error());
  const CellRef copy = copied->front();
  EXPECT_NE(copy, made.closure);
  const auto parsed = h.vm.closureValue(copy);
  ASSERT_TRUE(parsed) << parsed.error().message;
  EXPECT_EQ(parsed->descriptor, std::optional<CellRef>{made.descriptor});
  ASSERT_EQ(parsed->captures.size(), 1U);
  ASSERT_EQ(parsed->captures.front().size(), 1U);
  EXPECT_EQ(parsed->captures.front().front(), made.captured);
}

// The kind of a body's instruction is a row of the VM keyed by cell number, so
// the copy is registered where it now sits.
TEST(ArenaClosureMoveTest, TheVmRegistersTheCopiesOfARegisteredCell) {
  Harness h;
  const auto floor = h.arena.mark();
  // A cell whose own value does not say its kind, which only the table does.
  const auto op = h.arena.makeCell("body");
  h.vm.setOpcodeKind(op, OpcodeKind::Halt);
  const std::vector<CellRef> result{op};
  const auto captured = CopyOut::capture(
      h.arena, floor, result, h.core.dims().runtimeObjectClaim, shareNothing);
  ASSERT_TRUE(captured);
  const auto registrations = h.vm.registrationsOf(captured->sources());
  ASSERT_EQ(registrations.size(), 1U);
  expectMarkOrder(h.arena.release(floor));
  h.vm.pruneAssemblyState();
  const auto replacements = captured->materialize(h.arena);
  EXPECT_FALSE(h.vm.getOpcodeKind(replacements.at(op)));
  h.vm.adoptRegistrations(registrations, replacements);
  EXPECT_EQ(h.vm.getOpcodeKind(replacements.at(op)),
            std::optional{OpcodeKind::Halt});
}

// An integer that names a closure the program minted cannot be re-pointed, so
// it is the one thing copy-out still refuses.
TEST(ArenaClosureMoveTest,
     AnIntegerNamingAClosureTheProgramMintedStaysRefused) {
  Harness h;
  const auto floor = h.arena.mark();
  const auto made  = h.makeClosure(1);
  const auto names =
      h.arena.makeScalarCell(static_cast<std::int64_t>(made.closure));
  const std::vector<CellRef> result{names};
  const auto refused =
      CopyOut::capture(h.arena, floor, result, h.core.dims().runtimeObjectClaim,
                       [](CellRef) { return true; });
  ASSERT_FALSE(refused);
  EXPECT_EQ(refused.error().reason, CopyOutRefusal::RuntimeObject);
}

// Reclaim moves a closure and renames the VM's tables with it.
TEST(ArenaClosureMoveTest, ReclaimMovesAClosureWhenTheVmRekeys) {
  Harness h;
  const auto pinned = static_cast<std::uint32_t>(h.arena.cellCount());
  (void)h.arena.makeCell("dead");
  const auto made = h.makeClosure(7);
  const std::vector<CellRef> roots{made.closure};
  auto done = reclaimRoots(
      h.core, &h.vm,
      {.pinned = pinned, .roots = roots, .namedBy = namedByNothing});
  ASSERT_TRUE(done);
  ASSERT_TRUE(done->renamed(made.closure));
  const CellRef moved = done->to(made.closure);
  const auto parsed   = h.vm.closureValue(moved);
  ASSERT_TRUE(parsed) << parsed.error().message;
  EXPECT_EQ(*parsed->descriptor, done->to(made.descriptor));
  EXPECT_EQ(h.arena.asInt64(parsed->captures.front().front()),
            std::optional<std::int64_t>{7});
  // The body's kind follows its cell: the table was rekeyed, not rebuilt.
  EXPECT_EQ(h.vm.getOpcodeKind(done->to(made.body)),
            std::optional{OpcodeKind::ReturnFrame});
}

// A session with no VM keeps no table, so there is nothing to rename and the
// closure moves; its instruction kinds are read from the cells themselves.
TEST(ArenaClosureMoveTest, ReclaimMovesAClosureWhenNoVmKeepsATable) {
  Harness h;
  const auto pinned = static_cast<std::uint32_t>(h.arena.cellCount());
  (void)h.arena.makeCell("dead");
  const auto made = h.makeClosure(7);
  const std::vector<CellRef> roots{made.closure};
  const auto done = reclaimRoots(
      h.core, nullptr,
      {.pinned = pinned, .roots = roots, .namedBy = namedByNothing});
  ASSERT_TRUE(done);
  EXPECT_TRUE(h.vm.closureValue(done->to(made.closure)));
}

// With a VM whose tables cannot be renamed a body's kinds would name released
// cells, so a closure is not moved, by name, and nothing changes. With no VM at
// all there is nothing to rename and it moves.
TEST(ArenaClosureMoveTest,
     ReclaimWithNoTableVmDeclinesAClosureAndChangesNothing) {
  Harness h;
  const auto pinned = static_cast<std::uint32_t>(h.arena.cellCount());
  (void)h.arena.makeCell("dead");
  const auto made   = h.makeClosure(7);
  const auto before = h.arena.cellCount();
  const std::vector<CellRef> roots{made.closure};
  const auto done = reclaimRoots(h.core, nullptr,
                                 {.pinned           = pinned,
                                  .roots            = roots,
                                  .namedBy          = namedByNothing,
                                  .tablesNotRenamed = true});
  ASSERT_FALSE(done);
  EXPECT_EQ(done.error().reason, ReclaimRefusal::Unmovable);
  EXPECT_EQ(h.arena.cellCount(), before);
}

// A number is not a reference: an integer that names a closure never moves,
// even when the VM could rename the closure's own tables.
TEST(ArenaClosureMoveTest, ReclaimNeverMovesAnIntegerThatNamesAClosure) {
  Harness h;
  const auto pinned = static_cast<std::uint32_t>(h.arena.cellCount());
  (void)h.arena.makeCell("dead");
  const auto made = h.makeClosure(7);
  const auto names =
      h.arena.makeScalarCell(static_cast<std::int64_t>(made.closure));
  const std::vector<CellRef> roots{names};
  const auto done = reclaimRoots(
      h.core, &h.vm,
      {.pinned = pinned, .roots = roots, .namedBy = namedByNothing});
  ASSERT_FALSE(done);
  EXPECT_EQ(done.error().reason, ReclaimRefusal::Unmovable);
}

} // namespace
} // namespace zigzag::vortex
