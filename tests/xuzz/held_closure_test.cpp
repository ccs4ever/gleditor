/**
 * @file held_closure_test.cpp
 * @brief V6 item 1: a closure assembled as session-owned cells outlives its
 * program, is called by the ordinary ApplyClosure, captures by value, and is
 * refused by name where it cannot yet be carried (export, seal, a reachable
 * reclaim).
 */
#include <gtest/gtest.h>

#include <cstdint>
#include <format>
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
#include "vortex_frame_test_access.hpp"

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

  // N1: a closure value is no longer refused, it is copied as a node; the
  // other runtime object, a bindings record, still is.
  const auto inner = h.closureOver(h.arena.makeCell("inner"));
  EXPECT_EQ(refusal(inner), "") << "a captured closure is held, as a node";
  RuntimeBindingSnapshot snapshot;
  snapshot.cellReferences.emplace(h.arena.makeCell("slot"),
                                  h.arena.makeCell("target"));
  const auto record = h.vm.makeBindingsDescriptor(snapshot);
  ASSERT_TRUE(record);
  EXPECT_NE(refusal(record.value()).find("is a bindings record"),
            std::string::npos);

  const auto handle = h.arena.makeCell("handle");
  ASSERT_TRUE(h.arena.setValueBits(handle, xanadu::ValueKind::ExternRef, 3));
  const auto handled = refusal(handle);
  EXPECT_NE(handled.find("holds a handle value"), std::string::npos) << handled;
  EXPECT_EQ(refusal(h.arena.makeCell("x")), "")
      << "control: a plain cell holds";
}

TEST(HeldClosureTest, AHandleOperandThatIsLinkedButNoHandleRefusesByName) {
  // The four shape and path rows are captured with the handle their operand
  // is (section 24). An operand that carries a link but is neither a shape nor
  // a path is a position in a slice, and refuses as any linked operand does.
  for (const auto kind : {OpcodeKind::ApplyPath, OpcodeKind::ShapeHolds,
                          OpcodeKind::ApplyShape, OpcodeKind::ShapeProject}) {
    Harness h;
    const auto name = std::string{opcodeInfo(kind).identifier};
    SCOPED_TRACE(name);
    EXPECT_FALSE(opcodeInfo(kind).captureRefusal);
    const auto handleOp = h.op(kind);
    const auto subject  = h.arena.makeCell("subject");
    const auto notShape = h.arena.makeCell("not a shape");
    ASSERT_TRUE(h.arena.link(notShape, h.core.dims().name, DimVector::POS,
                             h.arena.makeCell("neighbour")));
    h.core.bindInput(handleOp, subject);
    h.core.bindInput(handleOp, notShape);
    const auto frame =
        h.vm.makeFrameDescriptor(FrameDescriptorSpec{.entry = handleOp});
    ASSERT_TRUE(frame);
    const auto descriptor = h.vm.makeClosureDescriptor(
        ClosureDescriptorSpec{.frameDescriptor = *frame});
    ASSERT_TRUE(descriptor);
    const auto value = h.vm.makeClosureValue(*descriptor, {});
    ASSERT_TRUE(value);
    const auto held = holdClosure(h.vm, *value);
    ASSERT_FALSE(held);
    EXPECT_NE(held.error().message.find("operand cell " +
                                        std::to_string(notShape) +
                                        " is linked on dimension"),
              std::string::npos)
        << held.error().message;
  }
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

TEST(HeldClosureTest, ExportWritesASessionThatHoldsOneAndRefusesAStaleOne) {
  Harness h;
  const auto held = holdClosure(h.vm, h.closureOver(h.arena.makeCell("v")));
  ASSERT_TRUE(held);
  const auto halt = h.op(OpcodeKind::Halt);
  const std::vector<CellRef> program{halt};
  {
    auto scroll = std::make_shared<xanadu::UserPermascroll>();
    xanadu::Store store(scroll);
    EXPECT_NO_THROW((void)exportProgram(h.core, h.vm, program, store));
  }
  // The same number after its witness no longer holds: the cell it names is
  // not the one that was held, so export refuses it by name and writes nothing.
  const auto dimension = heldClosureDimension(h.core);
  ASSERT_TRUE(dimension);
  const auto box = h.arena.linked(*held, *dimension, DimVector::POS);
  ASSERT_TRUE(box);
  ASSERT_TRUE(h.arena.setValueBits(*box, xanadu::ValueKind::Int64, 999));
  auto scroll = std::make_shared<xanadu::UserPermascroll>();
  xanadu::Store store(scroll);
  const auto before = store.latest();
  try {
    (void)exportProgram(h.core, h.vm, program, store);
    FAIL() << "export accepted a stale held closure";
  } catch (const std::runtime_error &error) {
    EXPECT_NE(std::string{error.what()}.find("stale held closure"),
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

/// Runs @p query with a VM of the test's own so the cycles it ran can be read.
struct Timed {
  std::expected<std::vector<CellRef>, QueryExecutionError> result;
  std::size_t cycles{};
};

Timed runTimed(Session &s, const std::string_view query) {
  zigzag::vortex::VortexVM vm{s.core};
  QueryExecutor executor(s.engine, vm);
  const auto before = vm.totalCycles();
  auto result       = executor.execute(query);
  s.retained        = executor.programRetainedBecause();
  return {std::move(result), vm.totalCycles() - before};
}

std::int64_t intAt(const Session &s, const CellRef cell) {
  const auto value = s.intOf(cell);
  EXPECT_TRUE(value);
  return value.value_or(-1);
}

/// A closure root is held when it carries the d.vortex.held witness.
bool isHeld(const Session &s, const CellRef cell) {
  const auto dimension = zigzag::vortex::heldClosureDimension(s.core);
  return dimension &&
         zigzag::vortex::heldClosureIsCurrent(s.arena, *dimension, cell);
}

/// Cells the query's results leave unrooted: garbage a collection takes.
void makeGarbage(Session &s, const int queries) {
  for (int i = 0; i < queries; ++i) {
    const auto made = s.run("let $k := 1; return $k");
    ASSERT_TRUE(made) << made.error().message;
  }
}

/// The first hold of a session names d.vortex.held, which writes the d.dims
/// tail (an older cell), so the first collection after it declines and pins
/// what is below. One throwaway collection moves that pin past the dimension,
/// as it does in a session that has held a closure before.
void settleTheDimension(Session &s) {
  const auto first = s.run(R"(let $f := \($x) $x; return $f)");
  ASSERT_TRUE(first) << first.error().message;
  std::vector<CellRef> none;
  (void)s.engine.reclaim(none);
}

TEST(HeldClosureVqlTest, AQueryResultThatIsAClosureIsHeldNotRetained) {
  Session s;
  const auto before = s.arena.cellCount();
  const auto made =
      s.run(R"(let $k := 10; let $f := \($x) $x + $k; return $f)");
  ASSERT_TRUE(made) << made.error().message;
  EXPECT_FALSE(s.retained) << s.retained.value_or("");
  const auto added = s.arena.cellCount() - before;
  // Before this card the program was kept whole: 148 cells for this query,
  // measured on the unmodified base. Now it is the closure's cells and the
  // dimension the first one names, which the next test shows are all live.
  EXPECT_LT(added, 148U);
  ASSERT_EQ(made->size(), 1U);
  EXPECT_TRUE(isHeld(s, made->front()));
  s.engine.setVariable("g", made->front());
  const auto applied = s.run("return $g(5)");
  ASSERT_TRUE(applied) << applied.error().message;
  EXPECT_EQ(intAt(s, applied->front()), 15);
  // The same closure again adds only its own cells, whatever the program was.
  const auto second = s.arena.cellCount();
  const auto again =
      s.run(R"(let $k := 10; let $f := \($x) $x + $k; return $f)");
  ASSERT_TRUE(again);
  EXPECT_FALSE(s.retained);
  EXPECT_EQ(s.arena.cellCount() - second, added - 2U)
      << "the dimensions d.vortex.held and d.vortex.uses are named once";
}

TEST(HeldClosureVqlTest, NoCellOfTheProgramIsLeftBehindByTheClosureResult) {
  Session s;
  settleTheDimension(s);
  const auto before = s.arena.cellCount();
  const auto made =
      s.run(R"(let $k := 10; let $f := \($x) $x + $k; return $f)");
  ASSERT_TRUE(made) << made.error().message;
  ASSERT_FALSE(s.retained) << s.retained.value_or("");
  const auto added = s.arena.cellCount() - before;
  // The closure is rooted by its variable; a collection that finds anything
  // else above the pin has found a cell the program left behind.
  std::vector<CellRef> results;
  const auto done = s.engine.reclaim(results);
  ASSERT_TRUE(done) << VQLEngine::toString(done.error().reason);
  EXPECT_EQ(done->cellsAfter - before, added)
      << "every cell the query left is the closure's";
}

TEST(HeldClosureVqlTest, AVqlLambdaIsHeldAndCalledAfterItsProgramIsGone) {
  Session s;
  const auto made =
      s.run(R"(let $k := 10; let $f := \($x) $x + $k; return $f)");
  ASSERT_TRUE(made) << made.error().message;
  EXPECT_FALSE(s.retained) << s.retained.value_or("");
  s.engine.setVariable("g", made->front());
  const auto viaHeld = s.run("return $g(5)");
  ASSERT_TRUE(viaHeld) << viaHeld.error().message;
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

TEST(HeldClosureVqlTest, SeveralClosuresSharingACaptureAreHeldTogether) {
  Session s;
  // $f is the result; $g is only a session binding, and both capture $k.
  const auto made = s.run(
      R"(let $k := 10; let $f := \($x) $x + $k; let $g := \($x) $x + $k + $k; return $f)");
  ASSERT_TRUE(made) << made.error().message;
  EXPECT_FALSE(s.retained) << s.retained.value_or("");
  const auto f = s.engine.getVariable("f");
  const auto g = s.engine.getVariable("g");
  ASSERT_EQ(f.size(), 1U);
  ASSERT_EQ(g.size(), 1U);
  EXPECT_EQ(made->front(), f.front());
  EXPECT_NE(f.front(), g.front());
  EXPECT_TRUE(isHeld(s, f.front()));
  EXPECT_TRUE(isHeld(s, g.front()));
  const auto sum     = s.run("return $f(3)");
  const auto doubled = s.run("return $g(3)");
  ASSERT_TRUE(sum) << sum.error().message;
  ASSERT_TRUE(doubled) << doubled.error().message;
  EXPECT_EQ(intAt(s, sum->front()), 13);
  EXPECT_EQ(intAt(s, doubled->front()), 23);
}

TEST(HeldClosureVqlTest, ANestedClosureIsHeldAndTheProgramIsReleased) {
  Session s;
  const auto before = s.arena.cellCount();
  const auto made =
      s.run(R"(let $f := \($x) $x + 1; let $g := \($y) $f($y); return $g)");
  ASSERT_TRUE(made) << made.error().message;
  EXPECT_FALSE(s.retained) << s.retained.value_or("");
  ASSERT_EQ(made->size(), 1U);
  EXPECT_TRUE(isHeld(s, made->front()));
  // Nothing of the program is left: the closure's own cells, its inner
  // closure's, and no more (the kept program was hundreds of cells).
  EXPECT_LT(s.arena.cellCount() - before, 400U);
  s.engine.setVariable("g", made->front());
  const auto applied = s.run("return $g(4)");
  ASSERT_TRUE(applied) << applied.error().message;
  EXPECT_EQ(intAt(s, applied->front()), 5);
}

TEST(HeldClosureVqlTest, ABoundClosureSurvivesReclaimRenumberedAndRewritten) {
  Session s;
  settleTheDimension(s);
  makeGarbage(s, 40);
  const auto made =
      s.run(R"(let $k := 10; let $f := \($x) $x + $k; return $f)");
  ASSERT_TRUE(made) << made.error().message;
  ASSERT_FALSE(s.retained) << s.retained.value_or("");
  const auto root = made->front();
  s.engine.setVariable("g", root);
  const auto beforeRun = runTimed(s, "return $g(5)");
  ASSERT_TRUE(beforeRun.result) << beforeRun.result.error().message;
  EXPECT_EQ(intAt(s, beforeRun.result->front()), 15);
  const auto cellsBefore = s.arena.cellCount();

  std::vector<CellRef> results;
  const auto done = s.engine.reclaim(results);
  ASSERT_TRUE(done) << VQLEngine::toString(done.error().reason);
  EXPECT_LT(done->cellsAfter, cellsBefore);

  const auto &bound = s.engine.variables().at("g");
  ASSERT_EQ(bound.size(), 1U);
  EXPECT_NE(bound.front(), root) << "the closure moved down past the garbage";
  EXPECT_TRUE(isHeld(s, bound.front()))
      << "its witness names the epoch it was assembled again in";
  const auto afterRun = runTimed(s, "return $g(5)");
  ASSERT_TRUE(afterRun.result) << afterRun.result.error().message;
  EXPECT_EQ(intAt(s, afterRun.result->front()), 15);
  EXPECT_EQ(afterRun.cycles, beforeRun.cycles);
  // The old numbers are gone: nothing the session holds names them.
  EXPECT_FALSE(s.retained);
}

// The shared collection (V/reclaim_roots) rekeys the engine's VM before it
// assembles the held closures again, so after a collection that moved a
// closure the VM a session keeps across queries still runs it: its opcode
// registrations name the cells that are there now, and none names a number
// the move gave to another cell. The executor attaches its VM only while a
// query runs, so the collection here runs attached, as endQuery's does.
TEST(HeldClosureVqlTest, ACollectionLeavesTheEnginesVmKeyedToLiveCells) {
  Session s;
  settleTheDimension(s);
  zigzag::vortex::VortexVM vm{s.core};
  const auto run = [&](const std::string_view query) {
    QueryExecutor executor(s.engine, vm);
    return executor.execute(query);
  };
  for (int i = 0; i < 30; ++i) ASSERT_TRUE(run("let $k := 1; return $k"));
  const auto made = run(R"(let $k := 10; let $f := \($x) $x + $k; return $f)");
  ASSERT_TRUE(made) << made.error().message;
  const auto root = made->front();
  s.engine.setVariable("g", root);
  const auto before = run("return $g(5)");
  ASSERT_TRUE(before) << before.error().message;
  EXPECT_EQ(intAt(s, before->front()), 15);
  for (int i = 0; i < 30; ++i) ASSERT_TRUE(run("let $k := 1; return $k"));

  std::vector<CellRef> results;
  s.engine.attachVm(&vm);
  const auto done = s.engine.reclaim(results);
  s.engine.attachVm(nullptr);
  ASSERT_TRUE(done) << VQLEngine::toString(done.error().reason);
  EXPECT_NE(s.engine.variables().at("g").front(), root)
      << "the closure moved, so it was assembled again";
  for (const auto key : zigzag::vortex::FrameTestAccess::opcodeKeys(vm)) {
    zigzag::vortex::VortexVM decoder{s.core};
    EXPECT_EQ(vm.getOpcodeKind(key), decoder.getOpcodeKind(key))
        << "the registration of cell " << key
        << " is not the opcode the cell now holds";
  }
  const auto after = run("return $g(5)");
  ASSERT_TRUE(after) << after.error().message;
  EXPECT_EQ(intAt(s, after->front()), 15);
}

// Section 24: a closure whose body applies a shape carries its own copy, and
// reclaim moves it as a whole. The body is built over the VM because a VQL
// lambda cannot hold the opcode today (a shape variable named in a lambda is a
// captured cell, which the compiler refuses as "not a shape handle"); the
// source shape is released with its query, so only the closure's copy remains.
TEST(HeldClosureVqlTest, ACapturedShapeSurvivesReclaim) {
  Session s;
  // The first shape of a session names the d.vql.* dimensions, which writes
  // the d.dims tail and pins what is below it for one collection.
  ASSERT_TRUE(s.engine.tryExecute("let $w := { +d.warm } return $w"));
  settleTheDimension(s);
  const auto tag     = s.engine.resolveDimension("d.tag");
  const auto mark    = s.engine.resolveDimension("d.mark");
  const auto subject = s.arena.makeCell("subject");
  ASSERT_TRUE(s.arena.link(subject, tag, zigzag::DimVector::POS,
                           s.arena.makeCell("red")));
  s.engine.setVariable("one", subject);
  makeGarbage(s, 40);
  const auto shape =
      s.engine.tryExecute(R"(let $s := { +d.tag, +d.mark: "x" } return $s)");
  ASSERT_TRUE(shape) << shape.error().message;

  zigzag::vortex::VortexVM vm{s.core};
  using zigzag::vortex::OpcodeKind;
  const auto local  = s.arena.makeCell("applied subject");
  const auto answer = s.arena.makeCell("answer");
  const auto body   = vm.mintOpcode(OpcodeKind::ApplyShape);
  s.core.bindInput(body, local);
  s.core.bindInput(body, shape->front());
  for (const std::int64_t limit : {16, 4, 8})
    s.core.bindInput(body, s.arena.makeScalarCell(limit));
  s.core.bindOutput(body, answer);
  const auto ret = vm.mintOpcode(OpcodeKind::ReturnFrame);
  ASSERT_TRUE(
      s.arena.link(body, s.core.dims().spin, zigzag::DimVector::POS, ret));
  const auto frame = vm.makeFrameDescriptor(zigzag::vortex::FrameDescriptorSpec{
      .entry         = body,
      .locals        = {local, answer},
      .argumentPorts = {{local, zigzag::vortex::FramePortKind::Stream}},
      .resultPorts   = {{answer, zigzag::vortex::FramePortKind::Stream}}});
  ASSERT_TRUE(frame);
  s.core.bindInput(ret, *frame);
  const auto descriptor =
      vm.makeClosureDescriptor(zigzag::vortex::ClosureDescriptorSpec{
          .frameDescriptor = *frame,
          .maxFormalCount  = 1,
          .frameInputs = {{zigzag::vortex::ClosureInputSource::Applied, 0}}});
  ASSERT_TRUE(descriptor);
  const auto value = vm.makeClosureValue(*descriptor, {});
  ASSERT_TRUE(value);
  const auto held = zigzag::vortex::holdClosure(vm, *value);
  ASSERT_TRUE(held) << held.error().message;
  s.engine.setVariable("g", *held);
  // The shape and body the closure was written over are not roots of anything.
  makeGarbage(s, 40);
  std::vector<CellRef> results;
  const auto done = s.engine.reclaim(results);
  ASSERT_TRUE(done) << VQLEngine::toString(done.error().reason);
  EXPECT_LT(done->cellsAfter, done->cellsBefore);
  const auto &bound = s.engine.variables().at("g");
  ASSERT_EQ(bound.size(), 1U);
  EXPECT_TRUE(isHeld(s, bound.front()))
      << "assembled again, so its witness names the new epoch";
  const auto applied = s.run("return $g($one)");
  ASSERT_TRUE(applied) << applied.error().message;
  const auto assigned = s.arena.linked(subject, mark, zigzag::DimVector::POS);
  ASSERT_TRUE(assigned) << "the copied shape was applied after the move";
  EXPECT_EQ(s.arena.textOf(*assigned), "x");
}

TEST(HeldClosureVqlTest, ReclaimDeclinesByNameWhenAHeldClosureCannotBeRead) {
  Session s;
  const auto position = s.core.findOrMintDimension("d.test.position");
  settleTheDimension(s);
  const auto made =
      s.run(R"(let $k := 10; let $f := \($x) $x + $k; return $f)");
  ASSERT_TRUE(made) << made.error().message;
  s.engine.setVariable("g", made->front());
  // A captured cell that gains a link is a position, not a value: the image
  // refuses it, so the closure keeps its number and the collection declines
  // on it by name instead of moving a closure it cannot copy.
  zigzag::vortex::VortexVM vm{s.core};
  const auto parsed = vm.closureValue(made->front());
  ASSERT_TRUE(parsed);
  ASSERT_FALSE(parsed->captures.empty());
  ASSERT_FALSE(parsed->captures.front().empty());
  const auto other = s.arena.makeCell("elsewhere");
  ASSERT_TRUE(s.arena.link(parsed->captures.front().front(), position,
                           zigzag::DimVector::POS, other));
  const auto image = zigzag::vortex::captureClosure(vm, made->front());
  ASSERT_FALSE(image);
  EXPECT_NE(image.error().message.find("is linked on dimension"),
            std::string::npos)
      << image.error().message;
  std::vector<CellRef> results;
  const auto done = s.engine.reclaim(results);
  ASSERT_FALSE(done);
  EXPECT_EQ(done.error().reason, VQLEngine::ReclaimDeclined::Reason::Unmovable)
      << VQLEngine::toString(done.error().reason);
  const auto applied = s.run("return $g(8)");
  ASSERT_TRUE(applied) << applied.error().message;
  EXPECT_EQ(intAt(s, applied->front()), 18);
}

TEST(HeldClosureVqlTest, AStaleHeldClosureRefusesByNameWhenApplied) {
  Session s;
  settleTheDimension(s);
  makeGarbage(s, 10);
  const auto firstClosureCell = static_cast<std::uint32_t>(s.arena.cellCount());
  const auto made             = s.run(R"(let $f := \($x) $x; return $f)");
  ASSERT_TRUE(made) << made.error().message;
  const auto root      = made->front();
  const auto dimension = zigzag::vortex::heldClosureDimension(s.core);
  ASSERT_TRUE(dimension);
  ASSERT_TRUE(zigzag::vortex::heldClosureIsCurrent(s.arena, *dimension, root));

  // A collection that does not know about held closures: the garbage below
  // the closure goes, the closure's cells slide down and are reborn in a later
  // epoch, and its witness box still records the old one. The number the
  // session holds now names another cell; the new one is not what was held.
  std::vector<CellRef> closureCells;
  for (auto dense = firstClosureCell; dense < s.arena.cellCount(); ++dense)
    closureCells.push_back(zigzag::ArenaManifold::refOf(dense));
  const auto floor = s.engine.reclaimFloor();
  const auto moved = s.arena.reclaim(
      floor, closureCells,
      [](CellRef, gleditor::cpp26::function_ref<void(CellRef)>) {},
      [](CellRef) { return true; });
  ASSERT_TRUE(moved);
  ASSERT_TRUE(moved->moved.contains(root));
  const auto slid = moved->moved.at(root);
  EXPECT_FALSE(zigzag::vortex::heldClosureIsCurrent(s.arena, *dimension, slid));
  const auto reason = zigzag::vortex::heldClosureStaleReason(s.core, slid);
  ASSERT_TRUE(reason);
  EXPECT_NE(reason->find("stale"), std::string::npos) << *reason;

  // Mint over the old numbers, then apply what the session still calls g.
  makeGarbage(s, 5);
  s.engine.setVariable("g", slid);
  const auto applied = s.run("return $g(1)");
  ASSERT_FALSE(applied);
  EXPECT_NE(applied.error().message.find("stale"), std::string::npos)
      << applied.error().message;
  // And a capture of it is refused the same way: no copy of a stale closure.
  zigzag::vortex::VortexVM vm{s.core};
  const auto image = zigzag::vortex::captureClosure(vm, slid);
  ASSERT_FALSE(image);
  EXPECT_NE(image.error().message.find("stale"), std::string::npos);
}

// N0 pins (design/projects/vortex-nested-closures.md). Each asserts what the
// code does today, so the card that changes it flips the line deliberately.

TEST(HeldClosureVqlTest, PinCurryingABodyThatCreatesAClosureIsHeld) {
  Session s;
  const auto made = s.run(R"(let $f := \($a) \($b) $a + $b; return $f)");
  ASSERT_TRUE(made) << made.error().message;
  EXPECT_FALSE(s.retained) << s.retained.value_or("");
  ASSERT_EQ(made->size(), 1U);
  EXPECT_TRUE(isHeld(s, made->front()));
  s.engine.setVariable("f", made->front());
  // The program that built it is gone; applying the outer makes the inner at
  // run time and the second application finishes the sum.
  const auto applied = s.run("let $h := $f(1); return $h(2)");
  ASSERT_TRUE(applied) << applied.error().message;
  EXPECT_EQ(intAt(s, applied->front()), 3);
  // The partial application is itself a closure result: settled as any other.
  const auto partial = s.run("return $f(10)");
  ASSERT_TRUE(partial) << partial.error().message;
  EXPECT_FALSE(s.retained) << s.retained.value_or("");
  s.engine.setVariable("h", partial->front());
  const auto finished = s.run("return $h(5)");
  ASSERT_TRUE(finished) << finished.error().message;
  EXPECT_EQ(intAt(s, finished->front()), 15);
}

// N1 flipped N0's two pins about reading B: a closure that holds a closure is
// held, and a bound one no longer stops the collection.
TEST(HeldClosureVqlTest, CapturingAClosureThatHoldsAClosureIsHeldAndEqual) {
  Session s;
  // The source closure, run live in the same program, is the reference for
  // both the value and the cycles.
  const auto live = runTimed(
      s, R"(let $f := \($x) $x + 1; let $g := \($y) $f($y); return $g(4))");
  ASSERT_TRUE(live.result) << live.result.error().message;
  const auto want = intAt(s, live.result->front());
  const auto made =
      s.run(R"(let $f := \($x) $x + 1; let $g := \($y) $f($y); return $g)");
  ASSERT_TRUE(made) << made.error().message;
  EXPECT_FALSE(s.retained) << s.retained.value_or("");
  EXPECT_TRUE(isHeld(s, made->front()));
  s.engine.setVariable("g", made->front());
  const auto held = runTimed(s, "return $g(4)");
  ASSERT_TRUE(held.result) << held.result.error().message;
  EXPECT_EQ(intAt(s, held.result->front()), want);
  EXPECT_EQ(want, 5);
  // Calling the held outer costs the outer's cycles plus one application of
  // the source of the inner (the live program also compiled and bound them).
  const auto again = runTimed(s, "return $g(4)");
  ASSERT_TRUE(again.result);
  EXPECT_EQ(again.cycles, held.cycles);
}

TEST(HeldClosureVqlTest, ComposeOfTwoClosuresIsHeldAndCalledAfterTheProgram) {
  Session s;
  const auto made = s.run(
      R"(let $inc := \($x) $x + 1; let $compose := \($f, $g) \($x) $f($g($x)); return $compose($inc, $inc))");
  ASSERT_TRUE(made) << made.error().message;
  EXPECT_FALSE(s.retained) << s.retained.value_or("");
  EXPECT_TRUE(isHeld(s, made->front()));
  s.engine.setVariable("h", made->front());
  const auto applied = s.run("return $h(10)");
  ASSERT_TRUE(applied) << applied.error().message;
  EXPECT_EQ(intAt(s, applied->front()), 12);
}

TEST(HeldClosureVqlTest, ABoundNestedClosureSurvivesReclaimWithTheSameCycles) {
  Session s;
  settleTheDimension(s);
  makeGarbage(s, 40);
  const auto made =
      s.run(R"(let $f := \($x) $x + 1; let $g := \($y) $f($y); return $g)");
  ASSERT_TRUE(made) << made.error().message;
  ASSERT_FALSE(s.retained) << s.retained.value_or("");
  const auto root = made->front();
  s.engine.setVariable("g", root);
  const auto beforeRun = runTimed(s, "return $g(5)");
  ASSERT_TRUE(beforeRun.result) << beforeRun.result.error().message;
  EXPECT_EQ(intAt(s, beforeRun.result->front()), 6);
  const auto cellsBefore = s.arena.cellCount();
  std::vector<CellRef> results;
  const auto done = s.engine.reclaim(results);
  ASSERT_TRUE(done) << VQLEngine::toString(done.error().reason);
  EXPECT_LT(done->cellsAfter, cellsBefore);
  const auto &bound = s.engine.variables().at("g");
  ASSERT_EQ(bound.size(), 1U);
  EXPECT_NE(bound.front(), root);
  EXPECT_TRUE(isHeld(s, bound.front()));
  const auto afterRun = runTimed(s, "return $g(5)");
  ASSERT_TRUE(afterRun.result) << afterRun.result.error().message;
  EXPECT_EQ(intAt(s, afterRun.result->front()), 6);
  EXPECT_EQ(afterRun.cycles, beforeRun.cycles);
  // A second collection moves it again: the first left nothing pinned.
  makeGarbage(s, 20);
  ASSERT_TRUE(s.engine.reclaim(results));
  const auto third = runTimed(s, "return $g(5)");
  ASSERT_TRUE(third.result) << third.result.error().message;
  EXPECT_EQ(intAt(s, third.result->front()), 6);
  EXPECT_EQ(third.cycles, beforeRun.cycles);
}

TEST(HeldClosureVqlTest, ANestedResultNoLongerPinsTheCollection) {
  Session s;
  settleTheDimension(s);
  makeGarbage(s, 20);
  const auto made =
      s.run(R"(let $f := \($x) $x + 1; let $g := \($y) $f($y); return $g)");
  ASSERT_TRUE(made) << made.error().message;
  EXPECT_FALSE(s.retained) << s.retained.value_or("");
  s.engine.setVariable("g", made->front());
  const auto floorBefore = s.engine.reclaimFloor();
  std::vector<CellRef> results;
  const auto done = s.engine.reclaim(results);
  ASSERT_TRUE(done) << "N0 pinned LinkedFromOlderCell here: "
                    << VQLEngine::toString(done.error().reason);
  EXPECT_LT(done->cellsAfter, done->cellsBefore);
  EXPECT_GE(s.engine.reclaimFloor(), floorBefore);
  const auto applied = s.run("return $g(4)");
  ASSERT_TRUE(applied) << applied.error().message;
  EXPECT_EQ(intAt(s, applied->front()), 5);
}

/// The held closure @p outer captured as a value: the first captured cell that
/// carries a witness of its own.
std::optional<CellRef> innerOf(Session &s, const CellRef outer) {
  zigzag::vortex::VortexVM vm{s.core};
  const auto parsed    = vm.closureValue(outer);
  const auto dimension = zigzag::vortex::heldClosureDimension(s.core);
  if (!parsed || !dimension) return std::nullopt;
  for (const auto &stream : parsed->captures)
    for (const auto cell : stream)
      if (zigzag::vortex::heldClosureEpoch(s.arena, *dimension, cell))
        return cell;
  return std::nullopt;
}

TEST(HeldClosureVqlTest, ANestedClosureHasItsOwnWitnessAndAStaleInnerRefuses) {
  Session s;
  const auto made =
      s.run(R"(let $f := \($x) $x + 1; let $g := \($y) $f($y); return $g)");
  ASSERT_TRUE(made) << made.error().message;
  const auto outer = made->front();
  s.engine.setVariable("g", outer);
  const auto inner = innerOf(s, outer);
  ASSERT_TRUE(inner) << "the captured closure is a held closure of its own";
  EXPECT_NE(*inner, outer);
  const auto dimension = zigzag::vortex::heldClosureDimension(s.core);
  ASSERT_TRUE(dimension);
  // What a foreign collection leaves behind: the number is not the cell that
  // was held, and its box still records the old epoch.
  const auto box = s.arena.linked(*inner, *dimension, zigzag::DimVector::POS);
  ASSERT_TRUE(box);
  ASSERT_TRUE(
      s.arena.setValueBits(*box, xanadu::ValueKind::Int64, std::uint64_t{999}));
  // The outer's own box is still fresh, so applying it gets as far as its
  // body, which applies the inner and is refused there by name.
  EXPECT_FALSE(zigzag::vortex::heldClosureStaleReason(s.core, outer));
  const auto applied = s.run("return $g(1)");
  ASSERT_FALSE(applied);
  EXPECT_NE(applied.error().message.find("stale"), std::string::npos)
      << applied.error().message;
  // And a capture of the outer refuses the stale inner, naming it.
  zigzag::vortex::VortexVM vm{s.core};
  const auto image = zigzag::vortex::captureClosure(vm, outer);
  ASSERT_FALSE(image);
  EXPECT_NE(image.error().message.find("stale"), std::string::npos)
      << image.error().message;
  EXPECT_NE(image.error().message.find(std::to_string(*inner)),
            std::string::npos)
      << image.error().message;
}

/// N0 question 4, flipped by A5 (owner ruling 2026-12-08, option 3 of
/// design/projects/vortex-nested-closures.md 13.7): the closure-creation cap
/// bounds one program, not a VM. A cap of 64 lets the test reach it in a few
/// queries; the default 65,536 is the same code.
TEST(HeldClosureVqlTest, TheClosureValueCapIsPerProgramNotPerVm) {
  constexpr std::size_t cap = 64;
  const auto limited        = [&](zigzag::vortex::VortexVM &vm) {
    auto limits             = vm.closureLimits();
    limits.maxValuesCreated = cap;
    vm.setClosureLimits(limits);
  };
  // One VM that outlives its programs (what a host that kept one would do):
  // each query is a program of its own, so the count starts again and the
  // VM never accumulates, however many closure results it settles.
  Session shared;
  zigzag::vortex::VortexVM vm{shared.core};
  limited(vm);
  for (std::size_t i = 0; i < cap * 4; ++i) {
    QueryExecutor executor(shared.engine, vm);
    const auto made = executor.execute(R"(let $f := \($x) $x; return $f)");
    ASSERT_TRUE(made) << i << ": " << made.error().message;
    EXPECT_FALSE(executor.programRetainedBecause());
    // The program's one CreateClosure is all it spent; the settle's assembly
    // spent nothing.
    EXPECT_EQ(vm.closureSpend().values, 1U);
  }
  // A program that creates more than the cap is still refused by name; the
  // VM-level case (one program, many CreateClosure) is in
  // nested_closure_test.cpp.
}

/// The closure a closure captured, found through the VM's own reader.
std::optional<CellRef> capturedClosureOf(Session &s, const CellRef outer) {
  zigzag::vortex::VortexVM vm{s.core};
  const auto parsed = vm.closureValue(outer);
  if (!parsed) return std::nullopt;
  for (const auto &stream : parsed->captures)
    for (const auto cell : stream)
      if (vm.closureValue(cell)) return cell;
  return std::nullopt;
}

/// The first plain cell a closure captured.
std::optional<CellRef> capturedValueOf(Session &s, const CellRef closure) {
  zigzag::vortex::VortexVM vm{s.core};
  const auto parsed = vm.closureValue(closure);
  if (!parsed) return std::nullopt;
  for (const auto &stream : parsed->captures)
    for (const auto cell : stream)
      if (!vm.closureValue(cell)) return cell;
  return std::nullopt;
}

/// N2. The owner's ruling: a captured inner closure stays the same closure.
/// $g captures $f; both are bound in one program. After the hold the capture
/// of $g is $f's own cell, so a write through $f's captured cell is read
/// through $g (the observable the ruling names).
void expectOneClosure(Session &s, const std::string_view when) {
  const auto &f = s.engine.variables().at("f");
  const auto &g = s.engine.variables().at("g");
  ASSERT_EQ(f.size(), 1U) << when;
  ASSERT_EQ(g.size(), 1U) << when;
  const auto inner = capturedClosureOf(s, g.front());
  ASSERT_TRUE(inner) << when;
  EXPECT_EQ(*inner, f.front()) << when << ": $g's inner is not $f";
  const auto cell = capturedValueOf(s, f.front());
  const auto seen = capturedValueOf(s, *inner);
  ASSERT_TRUE(cell && seen) << when;
  ASSERT_EQ(*cell, *seen) << when;
  const auto before = s.arena.asInt64(*cell);
  ASSERT_TRUE(before) << when;
  const auto wrote = *before + 100;
  ASSERT_TRUE(s.arena.setValueBits(*cell, s.arena.valueKindOf(*cell),
                                   static_cast<std::uint64_t>(wrote)))
      << when;
  EXPECT_EQ(
      s.arena.asInt64(*capturedValueOf(s, *capturedClosureOf(s, g.front()))),
      wrote)
      << when << ": a write through $f is not seen through $g";
  // Put it back so the closures still answer as they did.
  static_cast<void>(s.arena.setValueBits(*cell, s.arena.valueKindOf(*cell),
                                         static_cast<std::uint64_t>(*before)));
}

TEST(HeldClosureVqlTest,
     JointSettleKeepsABoundClosureAndItsCapturerOneClosure) {
  Session s;
  const auto made = s.run(
      R"(let $k := 10; let $f := \($x) $x + $k; let $g := \($y) $f($y) + 1; return $g)");
  ASSERT_TRUE(made) << made.error().message;
  ASSERT_FALSE(s.retained) << s.retained.value_or("");
  expectOneClosure(s, "after settle");
  const auto applied = s.run("return $g(5)");
  ASSERT_TRUE(applied) << applied.error().message;
  EXPECT_EQ(intAt(s, applied->front()), 16);
}

TEST(HeldClosureVqlTest, JointReclaimKeepsThemOneClosureTwice) {
  Session s;
  settleTheDimension(s);
  makeGarbage(s, 40);
  const auto made = s.run(
      R"(let $k := 10; let $f := \($x) $x + $k; let $g := \($y) $f($y) + 1; return $g)");
  ASSERT_TRUE(made) << made.error().message;
  ASSERT_FALSE(s.retained) << s.retained.value_or("");
  const auto first = s.engine.variables().at("f").front();
  std::vector<CellRef> results;
  for (int round = 0; round < 2; ++round) {
    makeGarbage(s, 20);
    ASSERT_TRUE(s.engine.reclaim(results)) << round;
    expectOneClosure(s, round == 0 ? "after the first reclaim"
                                   : "after the second reclaim");
    const auto applied = s.run("return $g(5)");
    ASSERT_TRUE(applied) << applied.error().message;
    EXPECT_EQ(intAt(s, applied->front()), 16);
  }
  EXPECT_NE(s.engine.variables().at("f").front(), first) << "it moved";
}

// The left fold with every intermediate bound: the settle's joint image holds
// the chain once, so what a fold of n leaves behind is linear in n.
TEST(HeldClosureVqlTest, ABoundLeftFoldIsHeldInLinearCells) {
  const auto cellsFor = [](const int steps) {
    Session s;
    std::string query = R"(let $c0 := \($x) $x + 1; )";
    for (int i = 1; i <= steps; ++i)
      query += std::format("let $c{} := \\($x) $c{}($x); ", i, i - 1);
    query += std::format("return $c{}", steps);
    const auto before = s.arena.cellCount();
    const auto made   = s.run(query);
    EXPECT_TRUE(made) << (made ? "" : made.error().message);
    EXPECT_FALSE(s.retained) << s.retained.value_or("");
    return static_cast<double>(s.arena.cellCount() - before);
  };
  const auto at10 = cellsFor(10);
  const auto at40 = cellsFor(40);
  // Linear: four times the steps is about four times the cells. Quadratic
  // would be about sixteen.
  EXPECT_LT(at40, at10 * 6.0)
      << at10 << " cells at 10 steps, " << at40 << " at 40";
}

// N3. The same ruling across queries: $f was held by an earlier query, and
// the $g that a later query makes captures that held closure itself, not a
// copy of it.
TEST(HeldClosureVqlTest, AcrossQueriesACapturedHeldClosureIsTheSameClosure) {
  Session s;
  const auto first =
      s.run(R"(let $k := 10; let $f := \($x) $x + $k; return $f)");
  ASSERT_TRUE(first) << first.error().message;
  ASSERT_FALSE(s.retained) << s.retained.value_or("");
  const auto held   = s.engine.variables().at("f").front();
  const auto second = s.run(R"(let $g := \($y) $f($y) + 1; return $g)");
  ASSERT_TRUE(second) << second.error().message;
  ASSERT_FALSE(s.retained) << s.retained.value_or("");
  EXPECT_EQ(s.engine.variables().at("f").front(), held);
  expectOneClosure(s, "after the second query");
  const auto applied = s.run("return $g(5)");
  ASSERT_TRUE(applied) << applied.error().message;
  EXPECT_EQ(intAt(s, applied->front()), 16);
}

TEST(HeldClosureVqlTest, ReclaimTwiceKeepsAcrossQueryIdentity) {
  Session s;
  settleTheDimension(s);
  makeGarbage(s, 40);
  ASSERT_TRUE(s.run(R"(let $k := 10; let $f := \($x) $x + $k; return $f)"));
  ASSERT_TRUE(s.run(R"(let $g := \($y) $f($y) + 1; return $g)"));
  ASSERT_FALSE(s.retained) << s.retained.value_or("");
  std::vector<CellRef> results;
  for (int round = 0; round < 2; ++round) {
    makeGarbage(s, 20);
    const auto done = s.engine.reclaim(results);
    ASSERT_TRUE(done) << round << ": " << static_cast<int>(done.error().reason);
    expectOneClosure(s, round == 0 ? "after the first reclaim"
                                   : "after the second reclaim");
    const auto applied = s.run("return $g(5)");
    ASSERT_TRUE(applied) << applied.error().message;
    EXPECT_EQ(intAt(s, applied->front()), 16);
  }
}

// The fold kept step by step: each step is its own query whose result
// captures the previous held result. What a step leaves behind must not grow
// with the chain.
TEST(HeldClosureVqlTest, AStepByStepFoldIsHeldInLinearCells) {
  Session s;
  ASSERT_TRUE(s.run(R"(let $c0 := \($x) $x + 1; return $c0)"));
  std::vector<double> added;
  for (int i = 1; i <= 40; ++i) {
    const auto before = s.arena.cellCount();
    const auto made   = s.run(
        std::format("let $c{} := \\($x) $c{}($x); return $c{}", i, i - 1, i));
    ASSERT_TRUE(made) << made.error().message;
    ASSERT_FALSE(s.retained) << s.retained.value_or("");
    added.push_back(static_cast<double>(s.arena.cellCount() - before));
  }
  EXPECT_LE(added.back(), added.front() * 1.5)
      << "step 1 left " << added.front() << " cells, step 40 left "
      << added.back();
  const auto applied = s.run("return $c40(1)");
  ASSERT_TRUE(applied) << applied.error().message;
  EXPECT_EQ(intAt(s, applied->front()), 2);
}

} // namespace
} // namespace xanadu::vql
