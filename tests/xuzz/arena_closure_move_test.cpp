/**
 * @file arena_closure_move_test.cpp
 * @brief The arena moves a closure: copy-out and reclaim carry its root and
 * records like any cell, and what the VM keys by a body's cell number follows
 * (design/projects/vortex-arena-moves-closures.md).
 */
#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "../support/scratch_dir.hpp"
#include "common/xanadu/store.hpp"
#include "common/xanadu/user_permascroll.hpp"
#include "common/xanadu/vortex/closure_witness.hpp"
#include "common/xanadu/vortex/program_export.hpp"
#include "common/xanadu/vortex/reclaim_roots.hpp"
#include "common/xanadu/vortex/view_cells.hpp"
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

using testing::HasSubstr;

/// The box a closure root records its epoch in, on the dimension a view
/// handle's witness is on.
std::optional<CellRef> witnessBoxOf(Harness &h, const CellRef root) {
  const auto edge = h.core.findDimension(viewEpochDimension);
  if (!edge) return std::nullopt;
  return h.arena.linked(root, *edge, DimVector::POS);
}

/// What a closure that was released and its number reused would look like: the
/// box names another epoch than the cell's own.
void forgeStale(Harness &h, const CellRef root) {
  const auto box = witnessBoxOf(h, root);
  ASSERT_TRUE(box);
  const auto recorded = h.arena.asInt64(*box);
  ASSERT_TRUE(recorded);
  ASSERT_TRUE(h.arena.setValueBits(*box, xanadu::ValueKind::Int64,
                                   static_cast<std::uint64_t>(*recorded + 5)));
}

struct Applied {
  bool success{};
  std::string message;
  std::optional<std::int64_t> answer;
};

/// A program whose one instruction is ApplyClosure over @p closure with no
/// actuals; the closure answers the one cell it captured.
struct ApplyProgram {
  CellRef op{};
  CellRef out{};
};

ApplyProgram applyProgram(Harness &h, const CellRef closure) {
  const auto op = h.vm.mintOpcode(OpcodeKind::ApplyClosure);
  h.core.bindInput(op, closure);
  h.core.bindInput(op, h.arena.makeScalarCell(static_cast<std::int64_t>(
                           ClosureCallMode::Explicit)));
  h.core.bindInput(op, h.arena.makeCell("hidden context"));
  h.core.bindInput(op, h.arena.makeScalarCell(std::int64_t{0}));
  const auto out = h.arena.makeCell("out");
  h.core.bindOutput(op, out);
  const auto halt = h.vm.mintOpcode(OpcodeKind::Halt);
  expectWritten(h.arena.link(op, h.core.dims().spin, DimVector::POS, halt));
  return {.op = op, .out = out};
}

Applied apply(Harness &h, const CellRef closure) {
  const auto [op, out] = applyProgram(h, closure);
  const auto cursor    = h.vm.spawnCursor(op, "closure_witness_test");
  const auto done      = h.vm.run(cursor, 200);
  Applied result{.success = done.success, .message = done.errorMessage};
  if (done.success)
    if (const auto cells = h.vm.resultCells(cursor, out); cells.size() == 1)
      result.answer = h.arena.asInt64(cells.front());
  return result;
}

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
  const auto copied =
      copyTopology(h.arena, subjects, everything, h.core.dims().clone,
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

// -- the witness (design note section 14) ----------------------------------

// A mark and its release leave the arena in a later epoch, so a cell minted
// afterwards records an epoch other than the floor's.
void advanceEpoch(Harness &h) {
  const auto floor = h.arena.mark();
  (void)h.arena.makeCell("scratch");
  expectMarkOrder(h.arena.release(floor));
}

TEST(ClosureWitnessTest, TheRootRecordsTheEpochOfItsOwnCell) {
  Harness h;
  advanceEpoch(h);
  const auto made = h.makeClosure(3);
  const auto box  = witnessBoxOf(h, made.closure);
  ASSERT_TRUE(box) << "the root carries a witness box on d.vortex.epoch";
  const auto epoch = h.arena.epochOfCell(made.closure);
  ASSERT_TRUE(epoch);
  EXPECT_NE(*epoch, ArenaManifold::ReleaseEpoch{0});
  EXPECT_EQ(h.arena.asInt64(*box),
            std::optional{static_cast<std::int64_t>(*epoch)});
  EXPECT_FALSE(closureStaleReason(h.core, made.closure));
  const auto ran = apply(h, made.closure);
  ASSERT_TRUE(ran.success) << ran.message;
  EXPECT_EQ(ran.answer, std::optional<std::int64_t>{3});
}

TEST(ClosureWitnessTest, AWitnessThatNamesAnotherEpochRefusesByNameOnApply) {
  Harness h;
  advanceEpoch(h);
  const auto made = h.makeClosure(3);
  forgeStale(h, made.closure);
  const auto reason = closureStaleReason(h.core, made.closure);
  ASSERT_TRUE(reason);
  EXPECT_THAT(*reason, HasSubstr("is stale"));
  EXPECT_THAT(*reason, HasSubstr("Released"));
  const auto ran = apply(h, made.closure);
  ASSERT_FALSE(ran.success);
  EXPECT_THAT(ran.message, HasSubstr("ApplyClosure: closure"));
  EXPECT_THAT(ran.message, HasSubstr("is stale"));
}

TEST(ClosureWitnessTest, AStaleClosureIsNotCapturedByAnother) {
  Harness h;
  advanceEpoch(h);
  const auto inner = h.makeClosure(3);
  const auto outer = h.makeClosure(4);
  ASSERT_TRUE(h.vm.makeClosureValue(
      outer.descriptor, std::vector<std::vector<CellRef>>{{inner.closure}}))
      << "control: a fresh closure is captured";
  forgeStale(h, inner.closure);
  const auto refused = h.vm.makeClosureValue(
      outer.descriptor, std::vector<std::vector<CellRef>>{{inner.closure}});
  ASSERT_FALSE(refused);
  EXPECT_THAT(refused.error().message, HasSubstr("closure capture"));
  EXPECT_THAT(refused.error().message, HasSubstr("is stale"));
}

// The arena it was minted in was assigned over: every cell is a later epoch,
// so the number is another cell's by the arena's own account.
TEST(ClosureWitnessTest, AnArenaAssignedOverRefusesTheClosureItHeld) {
  Harness h;
  const auto made = h.makeClosure(3);
  const auto ok   = apply(h, made.closure);
  ASSERT_TRUE(ok.success) << ok.message;
  const ArenaManifold snapshot = h.arena;
  h.arena                      = snapshot;
  const auto reason            = closureStaleReason(h.core, made.closure);
  ASSERT_TRUE(reason);
  EXPECT_THAT(*reason, HasSubstr("Released"));
  const auto ran = apply(h, made.closure);
  ASSERT_FALSE(ran.success);
  EXPECT_THAT(ran.message, HasSubstr("is stale"));
}

// A closure above a mark is released with it. Its number then names no cell,
// and once the arena mints enough it names a plain one; neither runs.
TEST(ClosureWitnessTest,
     AReleasedNumberRefusesByNameAndAReMintedOneIsNoClosure) {
  Harness h;
  const auto floor = h.arena.mark();
  const auto made  = h.makeClosure(3);
  const auto taken = made.closure;
  expectMarkOrder(h.arena.release(floor));
  ASSERT_FALSE(h.arena.contains(taken));
  const auto gone = closureStaleReason(h.core, taken);
  ASSERT_TRUE(gone);
  EXPECT_THAT(*gone, HasSubstr("NoCell"));
  // Re-mint the number as an unrelated cell: it carries no closure claim, so
  // the closure reader refuses it by its own words.
  for (std::size_t minted = 0; !h.arena.contains(taken) && minted < 4096;
       ++minted)
    (void)h.arena.makeCell("another cell");
  ASSERT_TRUE(h.arena.contains(taken));
  const auto plain = apply(h, taken);
  ASSERT_FALSE(plain.success);
  EXPECT_THAT(plain.message, HasSubstr("closure value header"));
}

// A copy-out is a new cell in a later epoch whose box still holds the epoch of
// the cell it replaced: stale by the arena's rule until the witness is taken
// again, which is what a settle does for the cells it re-minted.
TEST(ClosureWitnessTest, ACopiedOutClosureIsFreshOnceItsWitnessIsTaken) {
  Harness h;
  const auto floor = h.arena.mark();
  const auto made  = h.makeClosure(41);
  const std::vector<CellRef> result{made.closure};
  const auto captured = CopyOut::capture(
      h.arena, floor, result, h.core.dims().runtimeObjectClaim, shareNothing);
  ASSERT_TRUE(captured) << toString(captured.error());
  expectMarkOrder(h.arena.release(floor));
  const auto replacements = captured->materialize(h.arena);
  const CellRef copy      = replacements.at(made.closure);
  const auto before       = closureStaleReason(h.core, copy);
  ASSERT_TRUE(before);
  EXPECT_THAT(*before, HasSubstr("Released"));
  std::vector<CellRef> remade;
  for (const auto &[from, to] : replacements) remade.push_back(to);
  refreshClosureWitnesses(h.core, remade);
  EXPECT_FALSE(closureStaleReason(h.core, copy));
  const auto box = witnessBoxOf(h, copy);
  ASSERT_TRUE(box);
  EXPECT_EQ(h.arena.asInt64(*box), std::optional{static_cast<std::int64_t>(
                                       h.arena.epochOfCell(copy).value_or(0))});
}

// Refreshing takes a witness again only for a closure root that has one: a
// cell that is not a closure is left exactly as it was.
TEST(ClosureWitnessTest, RefreshingLeavesACellThatIsNoClosureAlone) {
  Harness h;
  const auto edge = h.core.findDimension(viewEpochDimension);
  ASSERT_TRUE(edge);
  const auto owner = h.arena.makeCell("a view handle, say");
  const auto box   = h.arena.makeScalarCell(std::int64_t{99});
  ASSERT_TRUE(h.arena.link(owner, *edge, DimVector::POS, box));
  const std::vector<CellRef> cells{owner};
  refreshClosureWitnesses(h.core, cells);
  EXPECT_EQ(h.arena.asInt64(box), std::optional<std::int64_t>{99});
}

// A collection renumbers the root and every renumbered cell is a later epoch;
// the root holds the witness of its new cell, and the number it left names
// nothing that runs.
TEST(ClosureWitnessTest, AReclaimedClosureIsFreshAtItsNewNumber) {
  Harness h;
  const auto pinned = static_cast<std::uint32_t>(h.arena.cellCount());
  (void)h.arena.makeCell("dead");
  const auto made = h.makeClosure(7);
  const std::vector<CellRef> roots{made.closure};
  const auto done = reclaimRoots(
      h.core, &h.vm,
      {.pinned = pinned, .roots = roots, .namedBy = namedByNothing});
  ASSERT_TRUE(done);
  const CellRef moved = done->to(made.closure);
  ASSERT_NE(moved, made.closure);
  EXPECT_FALSE(closureStaleReason(h.core, moved));
  const auto box = witnessBoxOf(h, moved);
  ASSERT_TRUE(box);
  EXPECT_EQ(h.arena.asInt64(*box),
            std::optional{static_cast<std::int64_t>(
                h.arena.epochOfCell(moved).value_or(0))});
  const auto ran = apply(h, moved);
  ASSERT_TRUE(ran.success) << ran.message;
  EXPECT_EQ(ran.answer, std::optional<std::int64_t>{7});
  const auto old = apply(h, made.closure);
  ASSERT_FALSE(old.success) << "the number the closure left runs nothing";
  EXPECT_THAT(old.message, HasSubstr("closure"));
}

// A topology copy is a new identity: its cells are a later epoch than the box
// it copied recorded, and a taken witness makes it fresh without touching the
// source's.
TEST(ClosureWitnessTest, ATopologyCopyIsFreshOnceItsWitnessIsTaken) {
  Harness h;
  const auto made = h.makeClosure(41);
  advanceEpoch(h);
  EdgeSelection everything;
  everything.everything = true;
  const std::vector<CellRef> subjects{made.closure};
  std::vector<CellRef> minted;
  const auto copied =
      copyTopology(h.arena, subjects, everything, h.core.dims().clone,
                   h.core.dims().runtimeObjectClaim, std::nullopt, &minted);
  ASSERT_TRUE(copied) << toString(copied.error());
  const CellRef copy = copied->front();
  ASSERT_NE(copy, made.closure);
  EXPECT_FALSE(minted.empty());
  EXPECT_TRUE(std::ranges::find(minted, copy) != minted.end());
  const auto before = closureStaleReason(h.core, copy);
  ASSERT_TRUE(before) << "the copy's cell is a later epoch than its box says";
  refreshClosureWitnesses(h.core, minted);
  EXPECT_FALSE(closureStaleReason(h.core, copy));
  EXPECT_FALSE(closureStaleReason(h.core, made.closure))
      << "the source keeps its own witness";
  const auto sourceBox = witnessBoxOf(h, made.closure);
  const auto copyBox   = witnessBoxOf(h, copy);
  ASSERT_TRUE(sourceBox && copyBox);
  EXPECT_NE(*sourceBox, *copyBox) << "a copy has a witness box of its own";
}

namespace fs = std::filesystem;

struct ScratchDir {
  fs::path path =
      test_support::scratchRoot() /
      ("closure_witness_" +
       std::to_string(
           std::chrono::steady_clock::now().time_since_epoch().count()));
  ScratchDir() { fs::create_directories(path); }
  ~ScratchDir() {
    std::error_code ignored;
    fs::remove_all(path, ignored);
  }
};

// Export writes the witness with the closure and refuses a stale one by name,
// writing nothing. A loaded program's cells are base cells, fresh by
// definition, and still carry the box.
TEST(ClosureWitnessTest, ExportCarriesTheWitnessAndRefusesAStaleClosure) {
  ScratchDir temporary;
  auto scroll = std::make_shared<xanadu::UserPermascroll>(
      xanadu::UserPermascroll::Config{.storageDir = temporary.path / "scroll"});
  Harness h;
  advanceEpoch(h);
  const auto made  = h.makeClosure(9);
  const auto entry = applyProgram(h, made.closure).op;
  expectWritten(
      h.arena.link(h.core.home(), h.core.dims().spin, DimVector::POS, entry));
  const std::vector<CellRef> program{entry};
  {
    xanadu::Store store(scroll);
    EXPECT_NO_THROW((void)exportProgram(h.core, h.vm, program, store));
    store.save((temporary.path / "program").string());
  }
  xanadu::Store reloaded(scroll);
  reloaded.load((temporary.path / "program").string());
  const auto manifold =
      reloaded.rebuildManifold(reloaded.primaryCurrentVersion());
  ArenaManifold loaded(&manifold, reloaded);
  VortexCore loadedCore(loaded);
  // The exported program's first instruction is the apply; the closure it
  // names, and the box that is its witness, came back with it.
  const auto start =
      loaded.linked(loadedCore.home(), loadedCore.dims().spin, DimVector::POS);
  ASSERT_TRUE(start);
  const auto root = std::optional{loadedCore.inputsOf(*start).front()};
  const auto edge = loadedCore.findDimension(viewEpochDimension);
  ASSERT_TRUE(edge);
  const auto box = loaded.linked(*root, *edge, DimVector::POS);
  ASSERT_TRUE(box) << "the exported closure carries its witness box";
  EXPECT_TRUE(loaded.asInt64(*box));
  EXPECT_FALSE(closureStaleReason(loadedCore, *root))
      << "a loaded cell is a base cell, fresh by definition";

  forgeStale(h, made.closure);
  xanadu::Store refused(scroll);
  const auto before = refused.latest();
  try {
    (void)exportProgram(h.core, h.vm, program, refused);
    FAIL() << "export accepted a stale closure";
  } catch (const std::runtime_error &error) {
    EXPECT_THAT(std::string{error.what()}, HasSubstr("stale closure"));
  }
  EXPECT_EQ(refused.latest(), before);
}

} // namespace
} // namespace zigzag::vortex
