/**
 * @file held_closure_test.cpp
 * @brief V6 item 1: a closure assembled as session-owned cells outlives its
 * program, is called by the ordinary ApplyClosure, captures by value, and is
 * refused by name where it cannot yet be carried (export, seal, a reachable
 * reclaim).
 */
#include <gtest/gtest.h>

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "common/xanadu/multi_store.hpp"
#include "common/xanadu/store.hpp"
#include "common/xanadu/user_permascroll.hpp"
#include "common/xanadu/vortex/held_closure.hpp"
#include "common/xanadu/vortex/mesh_evaluator.hpp"
#include "common/xanadu/vortex/opcode_table.hpp"
#include "common/xanadu/vortex/program_export.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"
#include "common/xanadu/vql/execution.hpp"
#include "common/xanadu/vql/vql_engine.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"

namespace zigzag::vortex {
namespace {

namespace mesh = zigzag::vortex::mesh;

struct Harness {
  ArenaManifold arena;
  VortexCore core{arena};
  VortexVM vm{core};

  CellRef op(const OpcodeKind kind) { return vm.mintOpcode(kind); }

  void next(const CellRef from, const CellRef to) {
    ASSERT_TRUE(arena.link(from, core.dims().spin, DimVector::POS, to));
  }

  CellRef cursor(const CellRef start) {
    const auto halt = op(OpcodeKind::Halt);
    auto tail       = start;
    while (const auto following =
               arena.linked(tail, core.dims().spin, DimVector::POS))
      tail = *following;
    next(tail, halt);
    return vm.spawnCursor(start, "held_closure_test");
  }

  /// A frame whose body returns its capture stream and its applied stream, the
  /// body naming its own frame back (a cycle the image must close).
  CellRef streamFrameDescriptor(const bool viaJump = false) {
    const auto captured = arena.makeCell("captured stream argument");
    const auto applied  = arena.makeCell("applied stream argument");
    const auto ret      = op(OpcodeKind::ReturnFrame);
    // A Jump entry reaches the return only through its target operand, so a
    // copy that left the target on the source would run the source's return.
    const auto jump =
        viaJump ? std::optional{op(OpcodeKind::Jump)} : std::nullopt;
    if (jump) core.bindInput(*jump, ret);
    const auto frame = vm.makeFrameDescriptor(FrameDescriptorSpec{
        .entry         = jump.value_or(ret),
        .locals        = {captured, applied},
        .argumentPorts = {{captured, FramePortKind::Stream},
                          {applied, FramePortKind::Stream}},
        .resultPorts   = {{captured, FramePortKind::Stream},
                          {applied, FramePortKind::Stream}},
    });
    EXPECT_TRUE(frame);
    core.bindInput(ret, *frame);
    const auto descriptor = vm.makeClosureDescriptor(ClosureDescriptorSpec{
        .frameDescriptor    = *frame,
        .captureStreamCount = 1,
        .maxFormalCount     = 1,
        .frameInputs        = {{ClosureInputSource::Capture, 0},
                               {ClosureInputSource::Applied, 0}},
    });
    EXPECT_TRUE(descriptor);
    return *descriptor;
  }

  CellRef closureOver(const CellRef captured, const bool viaJump = false) {
    const auto value =
        vm.makeClosureValue(streamFrameDescriptor(viaJump),
                            std::vector<std::vector<CellRef>>{{captured}});
    EXPECT_TRUE(value);
    return *value;
  }

  struct Call {
    CellRef cursor;
    CellRef capture;
    CellRef applied;
  };

  /// Apply @p closure to a fresh cell holding @p text and run it.
  std::optional<std::pair<std::string, std::string>>
  call(const CellRef closure, const std::string_view text,
       std::size_t *cycles = nullptr) {
    const auto actual  = arena.makeCell(text);
    const auto apply   = op(OpcodeKind::ApplyClosure);
    const auto context = arena.makeCell("hidden context");
    core.bindInput(apply, closure);
    core.bindInput(apply, arena.makeScalarCell(static_cast<std::int64_t>(
                              ClosureCallMode::Explicit)));
    core.bindInput(apply, context);
    core.bindInput(apply, arena.makeScalarCell(std::int64_t{1}));
    core.bindInput(apply, arena.makeCell(""));
    core.bindInput(apply, actual);
    const auto capture = arena.makeCell("capture out");
    const auto applied = arena.makeCell("applied out");
    core.bindOutput(apply, capture);
    core.bindOutput(apply, applied);
    const auto cur    = cursor(apply);
    const auto before = vm.totalCycles();
    const auto done   = vm.run(cur, 100);
    if (cycles) *cycles = vm.totalCycles() - before;
    if (!done.success) return std::nullopt;
    const auto c = vm.resultCells(cur, capture);
    const auto a = vm.resultCells(cur, applied);
    if (c.size() != 1 || a.size() != 1) return std::nullopt;
    return std::pair{arena.textOf(c.front()), arena.textOf(a.front())};
  }
};

TEST(HeldClosureTest, SurvivesItsProgramsReleaseAndGivesTheSameResults) {
  Harness h;
  const auto live = h.closureOver(h.arena.makeCell("seven"));
  const auto want = h.call(live, "nine");
  ASSERT_TRUE(want);

  const auto cellsBefore = h.arena.cellCount();
  auto program           = h.arena.mark();
  const auto source      = h.closureOver(h.arena.makeCell("seven"));
  const auto image       = captureClosure(h.vm, source);
  ASSERT_TRUE(image) << image.error().message;
  ASSERT_TRUE(h.arena.release(program));
  EXPECT_EQ(h.arena.cellCount(), cellsBefore);
  EXPECT_FALSE(h.arena.contains(source));

  const auto held = assembleClosure(h.vm, *image);
  ASSERT_TRUE(held) << held.error().message;
  // A later program area comes and goes; the held closure is below its mark.
  auto later = h.arena.mark();
  (void)h.arena.makeCell("scratch of a later program");
  ASSERT_TRUE(h.arena.release(later));
  const auto got = h.call(*held, "nine");
  ASSERT_TRUE(got);
  EXPECT_EQ(*got, *want);
  EXPECT_EQ(got->first, "seven");
  EXPECT_EQ(got->second, "nine");
}

TEST(HeldClosureTest, CapturesByValueSoChangingTheSourceDoesNotReachIt) {
  Harness h;
  const auto source = h.arena.makeCell("before");
  const auto live   = h.closureOver(source);
  const auto held   = holdClosure(h.vm, live);
  ASSERT_TRUE(held) << held.error().message;
  const auto span = h.arena.intern("after");
  ASSERT_TRUE(h.arena.setContent(source, std::vector{span}));
  // The live closure captures the cell itself and sees the change; the held
  // one captured its content.
  EXPECT_EQ(h.call(live, "x")->first, "after");
  EXPECT_EQ(h.call(*held, "x")->first, "before");
  const auto captured = h.vm.closureValue(*held);
  ASSERT_TRUE(captured);
  EXPECT_NE(captured->captures.at(0).at(0), source);
}

TEST(HeldClosureTest, EachRefusedCaptureRefusesByName) {
  Harness h;
  const auto refusal = [&](const CellRef captured) {
    const auto held = holdClosure(h.vm, h.closureOver(captured));
    return held ? std::string{} : held.error().message;
  };
  const auto linked = h.arena.makeCell("linked");
  ASSERT_TRUE(h.arena.link(linked, h.core.dims().name, DimVector::POS,
                           h.arena.makeCell("neighbour")));
  EXPECT_NE(refusal(linked).find("captured cell " + std::to_string(linked) +
                                 " is linked on dimension"),
            std::string::npos);

  const auto inner = h.closureOver(h.arena.makeCell("inner"));
  EXPECT_NE(refusal(inner).find("is a runtime object"), std::string::npos);

  const auto handle = h.arena.makeCell("handle");
  ASSERT_TRUE(h.arena.setValueBits(handle, xanadu::ValueKind::ExternRef, 3));
  const auto handled = refusal(handle);
  EXPECT_NE(handled.find("holds a handle value"), std::string::npos) << handled;
  EXPECT_EQ(refusal(h.arena.makeCell("x")), "")
      << "control: a plain cell holds";
}

TEST(HeldClosureTest, AnInstructionWithAnExportRefusalRefusesByName) {
  Harness h;
  // ApplyPath keeps its refusal (an A-class handle row); Jump no longer has
  // one, see the control-target tests below.
  const auto jump = h.op(OpcodeKind::ApplyPath);
  const auto frame =
      h.vm.makeFrameDescriptor(FrameDescriptorSpec{.entry = jump});
  ASSERT_TRUE(frame);
  const auto descriptor = h.vm.makeClosureDescriptor(
      ClosureDescriptorSpec{.frameDescriptor = *frame});
  ASSERT_TRUE(descriptor);
  const auto value = h.vm.makeClosureValue(*descriptor, {});
  ASSERT_TRUE(value);
  const auto held = holdClosure(h.vm, *value);
  ASSERT_FALSE(held);
  EXPECT_NE(held.error().message.find("(ApplyPath)"), std::string::npos)
      << held.error().message;
}

TEST(HeldClosureTest, ControlFlowIsCapturedWithItsTargetRelocated) {
  Harness h;
  const auto live = h.closureOver(h.arena.makeCell("seven"), true);
  const auto want = h.call(live, "nine");
  ASSERT_TRUE(want);

  auto program      = h.arena.mark();
  const auto source = h.closureOver(h.arena.makeCell("seven"), true);
  const auto image  = captureClosure(h.vm, source);
  ASSERT_TRUE(image) << image.error().message;
  // The source program goes away before assembly; a copy whose Jump still
  // named the source's return would name a released cell.
  ASSERT_TRUE(h.arena.release(program));
  // As every caller that releases a program area does: the released ops'
  // registrations would otherwise name whatever cell reuses their number.
  h.vm.pruneAssemblyState();
  const auto held = assembleClosure(h.vm, *image);
  ASSERT_TRUE(held) << held.error().message;
  const auto got = h.call(*held, "nine");
  ASSERT_TRUE(got);
  EXPECT_EQ(*got, *want);
}

TEST(HeldClosureTest, AComputedControlTargetRefusesByName) {
  Harness h;
  const auto jump = h.op(OpcodeKind::Jump);
  // A cell number written as data, as a generator's continuation operand is.
  h.core.bindInput(jump, h.arena.makeScalarCell(
                             static_cast<std::int64_t>(h.op(OpcodeKind::Nop))));
  const auto frame =
      h.vm.makeFrameDescriptor(FrameDescriptorSpec{.entry = jump});
  ASSERT_TRUE(frame);
  const auto descriptor = h.vm.makeClosureDescriptor(
      ClosureDescriptorSpec{.frameDescriptor = *frame});
  ASSERT_TRUE(descriptor);
  const auto value = h.vm.makeClosureValue(*descriptor, {});
  ASSERT_TRUE(value);
  const auto held = holdClosure(h.vm, *value);
  ASSERT_FALSE(held);
  EXPECT_NE(held.error().message.find("computed control target"),
            std::string::npos)
      << held.error().message;
}

TEST(HeldClosureTest, AssemblyRefusesInsideAProgramArea) {
  Harness h;
  const auto live  = h.closureOver(h.arena.makeCell("v"));
  const auto image = captureClosure(h.vm, live);
  ASSERT_TRUE(image);
  auto program    = h.arena.mark();
  const auto held = assembleClosure(h.vm, *image);
  ASSERT_FALSE(held);
  EXPECT_NE(held.error().message.find("a mark is outstanding"),
            std::string::npos);
  ASSERT_TRUE(h.arena.release(program));
  EXPECT_TRUE(assembleClosure(h.vm, *image));
}

TEST(HeldClosureTest, ALargeImageRefusesAtItsLimit) {
  Harness h;
  const auto live = h.closureOver(h.arena.makeCell("v"));
  const auto held = holdClosure(h.vm, live, 3);
  ASSERT_FALSE(held);
  EXPECT_NE(held.error().message.find("exceeds its limit"), std::string::npos);
}

TEST(HeldClosureTest, TheRootCarriesItsEpochWitness) {
  Harness h;
  const auto held = holdClosure(h.vm, h.closureOver(h.arena.makeCell("v")));
  ASSERT_TRUE(held);
  const auto dimension = heldClosureDimension(h.core);
  ASSERT_TRUE(dimension);
  EXPECT_EQ(heldClosureEpoch(h.arena, *dimension, *held),
            h.arena.epochOfCell(*held));
  EXPECT_TRUE(heldClosureIsCurrent(h.arena, *dimension, *held));
  const auto plain = h.closureOver(h.arena.makeCell("v"));
  EXPECT_FALSE(heldClosureEpoch(h.arena, *dimension, plain));
}

TEST(HeldClosureTest, CallingItCostsTheCyclesCallingTheSourceDoes) {
  Harness h;
  const auto live = h.closureOver(h.arena.makeCell("c"));
  const auto held = holdClosure(h.vm, live);
  ASSERT_TRUE(held);
  std::size_t liveCycles = 0, heldCycles = 0;
  ASSERT_TRUE(h.call(live, "a", &liveCycles));
  ASSERT_TRUE(h.call(*held, "a", &heldCycles));
  EXPECT_EQ(liveCycles, heldCycles);
}

TEST(HeldClosureTest, ExportRefusesASessionThatHoldsOne) {
  Harness h;
  ASSERT_TRUE(holdClosure(h.vm, h.closureOver(h.arena.makeCell("v"))));
  const auto halt = h.op(OpcodeKind::Halt);
  const std::vector<CellRef> program{halt};
  auto scroll = std::make_shared<xanadu::UserPermascroll>();
  xanadu::Store store(scroll);
  const auto before = store.latest();
  try {
    (void)exportProgram(h.core, h.vm, program, store);
    FAIL() << "export accepted a held closure";
  } catch (const std::runtime_error &error) {
    EXPECT_NE(std::string{error.what()}.find("held closure"),
              std::string::npos);
  }
  EXPECT_EQ(store.latest(), before);
}

TEST(HeldClosureTest, SealRefusesTheOpcodesThatApplyOne) {
  for (const auto kind :
       {OpcodeKind::ApplyClosure, OpcodeKind::CheckClosureCall}) {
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

TEST(HeldClosureTest, EveryClosureFamilyRowIsRefusedByTheMesh) {
  for (const auto &row : opcodeTable)
    if (row.family == Family::Closure)
      EXPECT_TRUE(!row.meshRunnable && row.meshRefusal) << row.identifier;
}

} // namespace
} // namespace zigzag::vortex

namespace xanadu::vql {
namespace {

using zigzag::CellRef;

struct Session {
  zigzag::ArenaManifold arena;
  zigzag::vortex::VortexCore core{arena};
  MultiStoreCoordinator coordinator{core};
  VQLEngine engine{coordinator};
  std::optional<std::string> retained;

  std::expected<std::vector<CellRef>, QueryExecutionError>
  run(const std::string_view query) {
    zigzag::vortex::VortexVM vm{core};
    QueryExecutor executor(engine, vm);
    auto result = executor.execute(query);
    retained    = executor.programRetainedBecause();
    return result;
  }
  std::optional<std::int64_t> intOf(const CellRef cell) const {
    return arena.asInt64(cell);
  }
};

CellRef heldFrom(Session &s, const CellRef closure) {
  zigzag::vortex::VortexVM vm{s.core};
  const auto held = zigzag::vortex::holdClosure(vm, closure);
  EXPECT_TRUE(held) << (held ? "" : held.error().message);
  return held ? *held : closure;
}

TEST(HeldClosureVqlTest, AVqlLambdaIsHeldAndCalledAfterItsProgramIsGone) {
  Session s;
  const auto made =
      s.run(R"(let $k := 10; let $f := \($x) $x + $k; return $f)");
  ASSERT_TRUE(made) << made.error().message;
  ASSERT_TRUE(s.retained);
  const auto held = heldFrom(s, made->front());
  s.engine.setVariable("g", held);
  const auto viaLive = s.run("return $f(5)");
  const auto viaHeld = s.run("return $g(5)");
  ASSERT_TRUE(viaLive) << viaLive.error().message;
  ASSERT_TRUE(viaHeld) << viaHeld.error().message;
  EXPECT_EQ(s.intOf(viaLive->front()), std::optional<std::int64_t>{15});
  EXPECT_EQ(s.intOf(viaHeld->front()), std::optional<std::int64_t>{15});
  // Calling it is a read-only program: released, nothing retained, flat.
  EXPECT_FALSE(s.retained) << s.retained.value_or("");
  const auto before = s.arena.cellCount();
  for (int run = 0; run < 5; ++run) {
    const auto again = s.run("return $g(1)");
    ASSERT_TRUE(again);
    EXPECT_EQ(s.intOf(again->front()), std::optional<std::int64_t>{11});
    EXPECT_FALSE(s.retained) << s.retained.value_or("");
  }
  EXPECT_EQ(s.arena.cellCount() - before, 5U);
}

TEST(HeldClosureVqlTest, SettleSharesAHeldClosureByNumber) {
  Session s;
  const auto made = s.run(R"(let $f := \($x) $x; return $f)");
  ASSERT_TRUE(made);
  const auto held = heldFrom(s, made->front());
  s.engine.setVariable("g", held);
  const auto again = s.run("return $g");
  ASSERT_TRUE(again) << again.error().message;
  EXPECT_FALSE(s.retained) << s.retained.value_or("");
  ASSERT_EQ(again->size(), 1U);
  EXPECT_EQ(again->front(), held);
}

TEST(HeldClosureVqlTest, ReclaimDeclinesByNameWhileARootReachesAHeldClosure) {
  Session s;
  const auto made = s.run(R"(let $f := \($x) $x; return $f)");
  ASSERT_TRUE(made);
  const auto held = heldFrom(s, made->front());
  s.engine.setVariable("g", held);
  std::vector<CellRef> results;
  const auto done = s.engine.reclaim(results);
  ASSERT_FALSE(done);
  // Naming d.vortex.held on the first hold writes an older cell (the d.dims
  // tail), which LinkedFromOlderCell reports before the walk reaches the root
  // and Unmovable would; both are named declines that keep every cell where
  // it is, which is the whole requirement until copy-out admits a held closure.
  using Reason = VQLEngine::ReclaimDeclined::Reason;
  EXPECT_TRUE(done.error().reason == Reason::Unmovable ||
              done.error().reason == Reason::LinkedFromOlderCell)
      << VQLEngine::toString(done.error().reason);
  EXPECT_TRUE(done.error().cell);
  const auto applied = s.run("return $g(8)");
  ASSERT_TRUE(applied) << applied.error().message;
  EXPECT_EQ(s.intOf(applied->front()), std::optional<std::int64_t>{8});
}

} // namespace
} // namespace xanadu::vql
