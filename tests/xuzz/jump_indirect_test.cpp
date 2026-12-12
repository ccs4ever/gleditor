/**
 * @file jump_indirect_test.cpp
 * @brief JumpIndirect jumps to the instruction a reference cell names, so a
 * computed control target is a reference and no control transfer reads a
 * number (design/projects/vortex-export-relocation.md, section 12).
 */
#include <gtest/gtest.h>

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <system_error>
#include <vector>

#include <gmock/gmock.h>

#include "../support/scratch_dir.hpp"
#include "../support/vortex_result_probe.hpp"
#include "common/xanadu/store.hpp"
#include "common/xanadu/user_permascroll.hpp"
#include "common/xanadu/vortex/held_closure.hpp"
#include "common/xanadu/vortex/opcode_table.hpp"
#include "common/xanadu/vortex/program_export.hpp"
#include "common/xanadu/vortex/vortex_host.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"

namespace {
using testing::HasSubstr;
using zigzag::CellRef;
using zigzag::DimVector;
using namespace zigzag::vortex;

struct TempDir {
  std::filesystem::path path =
      test_support::scratchRoot() /
      ("jump_indirect_" +
       std::to_string(
           std::chrono::steady_clock::now().time_since_epoch().count()));
  TempDir() { std::filesystem::create_directories(path); }
  ~TempDir() {
    std::error_code ignored;
    std::filesystem::remove_all(path, ignored);
  }
};

struct Graph {
  zigzag::ArenaManifold arena;
  VortexCore core{arena};
  VortexVM vm{core};
  std::vector<CellRef> opcodes;

  CellRef op(const OpcodeKind kind) {
    opcodes.push_back(vm.mintOpcode(kind));
    return opcodes.back();
  }
  CellRef num(const std::int64_t value) { return arena.makeScalarCell(value); }
  CellRef reference(const CellRef target) {
    const auto holder = core.makeReference(target);
    EXPECT_TRUE(holder);
    return holder.value_or(zigzag::noCell);
  }
  void next(const CellRef from, const CellRef to) {
    zigzag::expectWritten(
        arena.link(from, core.dims().spin, DimVector::POS, to));
  }
  void entry(const CellRef first) { next(core.home(), first); }
  /// Runs from @p start; the step's verdict, with its message.
  ExecutionResult run(const CellRef start) {
    const auto cursor = vm.spawnCursor(start, "jump-indirect");
    return vm.run(cursor, 1000);
  }
  std::optional<std::int64_t> answer(const CellRef probe) const {
    const auto inputs = core.inputsOf(probe);
    if (inputs.size() != 1) return std::nullopt;
    const auto cell = vm.resultCell(inputs.front());
    return cell ? arena.asInt64(*cell) : std::nullopt;
  }
};

/// i = 7; JumpIndirect holder -> halt (a Fail follows the jump and is skipped).
struct Skip {
  CellRef jump{};
  CellRef holder{};
  CellRef halt{};
  CellRef probe{};
};

Skip buildSkip(Graph &g) {
  const auto i    = g.num(7);
  const auto jump = g.op(OpcodeKind::JumpIndirect);
  const auto fail = g.op(OpcodeKind::Fail);
  const auto halt = g.op(OpcodeKind::Halt);
  const auto hold = g.reference(halt);
  g.core.bindInput(jump, hold);
  g.next(jump, fail);
  g.entry(jump);
  const auto probe = test_support::attachResultProbe(g.core, g.vm, halt, {i});
  return {jump, hold, halt, probe};
}

TEST(JumpIndirectTest, TheRowDescribesAnOperandThatIsAReference) {
  const auto &row = opcodeInfo(OpcodeKind::JumpIndirect);
  EXPECT_EQ(row.name, "JUMP_INDIRECT");
  EXPECT_EQ(row.identifier, "JumpIndirect");
  ASSERT_TRUE(row.controlTarget);
  EXPECT_EQ(row.controlTarget->operand, 0);
  EXPECT_TRUE(row.controlTarget->transfers);
  EXPECT_TRUE(row.controlTarget->viaReference);
  EXPECT_EQ(transferTargetOperand(OpcodeKind::JumpIndirect), std::uint8_t{0});
  // The seal refuses it by name, and export does not.
  EXPECT_FALSE(row.meshRunnable);
  EXPECT_TRUE(row.meshRefusal);
  EXPECT_FALSE(row.exportRefusal);
  for (const auto kind : {OpcodeKind::Jump, OpcodeKind::Branch,
                          OpcodeKind::Call, OpcodeKind::Choice})
    EXPECT_FALSE(opcodeInfo(kind).controlTarget->viaReference);
}

TEST(JumpIndirectTest, AReferenceCellIsNotAnInteger) {
  Graph g;
  const auto halt   = g.op(OpcodeKind::Halt);
  const auto holder = g.reference(halt);
  EXPECT_EQ(g.core.referenceTarget(holder), halt);
  EXPECT_FALSE(g.arena.asInt64(holder));
  EXPECT_FALSE(g.core.referenceTarget(g.num(static_cast<std::int64_t>(halt))));
}

TEST(JumpIndirectTest, JumpsToTheInstructionTheReferenceNames) {
  Graph g;
  const auto built = buildSkip(g);
  ASSERT_TRUE(g.run(built.jump).success);
  EXPECT_EQ(g.answer(built.probe), std::optional<std::int64_t>{7});
}

TEST(JumpIndirectTest, ARunTimeRewriteOfTheReferenceRedirectsTheJump) {
  Graph g;
  const auto built = buildSkip(g);
  const auto other = g.op(OpcodeKind::Halt);
  const auto otherProbe =
      test_support::attachResultProbe(g.core, g.vm, other, {g.num(11)});
  ASSERT_TRUE(g.core.setReference(built.holder, other));
  ASSERT_TRUE(g.run(built.jump).success);
  EXPECT_EQ(g.answer(otherProbe), std::optional<std::int64_t>{11});
}

TEST(JumpIndirectTest, ANumberIsNeverAControlTarget) {
  struct Case {
    OpcodeKind kind;
    bool needsCondition;
  };
  for (const auto &c :
       {Case{OpcodeKind::Jump, false}, Case{OpcodeKind::JumpIndirect, false},
        Case{OpcodeKind::Branch, true}, Case{OpcodeKind::Call, false}}) {
    Graph g;
    const auto halt = g.op(OpcodeKind::Halt);
    const auto jump = g.op(c.kind);
    if (c.needsCondition) g.core.bindInput(jump, g.num(1));
    // The number a generator's continuation used to be.
    g.core.bindInput(jump, g.num(static_cast<std::int64_t>(halt)));
    g.next(jump, g.op(OpcodeKind::Fail));
    g.entry(jump);
    const auto result = g.run(jump);
    EXPECT_FALSE(result.success) << opcodeInfo(c.kind).identifier;
    EXPECT_THAT(result.errorMessage,
                HasSubstr(std::string{opcodeInfo(c.kind).identifier}))
        << result.errorMessage;
    EXPECT_THAT(result.errorMessage, HasSubstr("not an instruction"));
  }
  Graph g;
  const auto halt   = g.op(OpcodeKind::Halt);
  const auto choice = g.op(OpcodeKind::Choice);
  g.core.bindInput(choice, g.num(static_cast<std::int64_t>(halt)));
  g.entry(choice);
  const auto result = g.run(choice);
  EXPECT_FALSE(result.success);
  EXPECT_THAT(result.errorMessage, HasSubstr("Choice requires"));
}

TEST(JumpIndirectTest, AReferenceToNothingRefusesByName) {
  Graph g;
  const auto built = buildSkip(g);
  // The holder now names a data cell, not an instruction.
  ASSERT_TRUE(g.core.setReference(built.holder, g.arena.makeCell("data")));
  const auto result = g.run(built.jump);
  EXPECT_FALSE(result.success);
  EXPECT_THAT(result.errorMessage, HasSubstr("JumpIndirect"));
}

/// Call f; Halt, with f = (Return). Stops right after the Call.
struct Called {
  CellRef call{};
  CellRef ret{};
  CellRef halt{};
  CellRef cursor{};
};

Called buildCalled(Graph &g) {
  const auto call = g.op(OpcodeKind::Call);
  const auto halt = g.op(OpcodeKind::Halt);
  const auto ret  = g.op(OpcodeKind::Return);
  g.core.bindInput(call, ret);
  g.next(call, halt);
  g.entry(call);
  const auto cursor = g.vm.spawnCursor(call, "called");
  EXPECT_TRUE(g.vm.step(cursor).success);
  return {call, ret, halt, cursor};
}

TEST(JumpIndirectTest, ACallsReturnAddressIsAReferenceNotANumber) {
  Graph g;
  const auto called = buildCalled(g);
  const auto frame =
      g.arena.linked(called.cursor, g.core.dims().stack, DimVector::POS);
  ASSERT_TRUE(frame);
  EXPECT_EQ(g.core.referenceTarget(*frame), called.halt);
  EXPECT_FALSE(g.arena.asInt64(*frame));
  const auto result = g.vm.run(called.cursor, 100);
  EXPECT_TRUE(result.success) << result.errorMessage;
}

TEST(JumpIndirectTest, AReturnFrameHoldingANumberRefusesByName) {
  Graph g;
  const auto called = buildCalled(g);
  const auto frame =
      g.arena.linked(called.cursor, g.core.dims().stack, DimVector::POS);
  ASSERT_TRUE(frame);
  zigzag::expectWritten(
      g.arena.setValueBits(*frame, xanadu::ValueKind::Int64,
                           static_cast<std::uint64_t>(called.halt)));
  const auto result = g.vm.run(called.cursor, 100);
  EXPECT_FALSE(result.success);
  EXPECT_THAT(result.errorMessage, HasSubstr("Return"));
  EXPECT_THAT(result.errorMessage, HasSubstr("not an instruction"));
}

TEST(JumpIndirectTest, NoControlTransferReadsAnIntegerInTheVm) {
  // The old reader was a cast of the operand's Int64 into a cell number; a
  // control opcode's body may not mention it again.
  const auto source = std::filesystem::path{__FILE__}
                          .parent_path()
                          .parent_path()
                          .parent_path() /
                      "apps/common/xanadu/vortex/vortex_vm.cpp";
  std::ifstream in{source};
  ASSERT_TRUE(in) << source;
  const std::string text{std::istreambuf_iterator<char>{in}, {}};
  EXPECT_EQ(text.find("static_cast<CellRef>(toInt(inputs[controlTargetOf"),
            std::string::npos);
  EXPECT_EQ(text.find("directControlTarget"), std::string::npos);
  EXPECT_EQ(text.find("returnOpVal"), std::string::npos);
  EXPECT_EQ(text.find("rawAlt"), std::string::npos);
}

// -- Export ------------------------------------------------------------------

/// Export @p g, reload it into a fresh VM and answer from the instruction the
/// reloaded JumpIndirect names.
std::optional<std::int64_t> runReloaded(Graph &g) {
  TempDir temporary;
  auto scroll = std::make_shared<xanadu::UserPermascroll>(
      xanadu::UserPermascroll::Config{.storageDir = temporary.path / "scroll"});
  {
    xanadu::Store store(scroll);
    (void)exportProgram(g.core, g.vm, g.opcodes, store);
    store.save((temporary.path / "program").string());
  }
  xanadu::Store reloaded(scroll);
  reloaded.load((temporary.path / "program").string());
  if (!reloaded.structureHead()) return std::nullopt;
  const auto manifold = reloaded.rebuildManifold(*reloaded.structureHead());
  zigzag::ArenaManifold arena(&manifold, reloaded);
  VortexCore core(arena);
  VortexVM vm(core);
  const auto entry =
      arena.linked(core.home(), core.dims().spin, DimVector::POS);
  if (!entry || vm.getOpcodeKind(*entry) != OpcodeKind::JumpIndirect)
    return std::nullopt;
  const auto halt = arena.handleTarget(core.inputsOf(*entry).front());
  if (!halt || vm.getOpcodeKind(*halt) != OpcodeKind::Halt) return std::nullopt;
  const auto cursor = vm.spawnCursor(*entry, "reloaded-jump-indirect");
  if (!vm.run(cursor, 1000).success) return std::nullopt;
  const auto probe = test_support::resultProbeAfter(core, vm, *halt);
  if (!probe) return std::nullopt;
  const auto inputs = core.inputsOf(*probe);
  if (inputs.size() != 1) return std::nullopt;
  const auto cell = vm.resultCell(inputs.front());
  return cell ? arena.asInt64(*cell) : std::nullopt;
}

TEST(JumpIndirectTest, AProgramWithAnIndirectJumpExportsReloadsAndRuns) {
  Graph live;
  const auto built = buildSkip(live);
  ASSERT_TRUE(live.run(built.jump).success);
  EXPECT_EQ(live.answer(built.probe), std::optional<std::int64_t>{7});

  Graph g;
  (void)buildSkip(g);
  EXPECT_EQ(runReloaded(g), std::optional<std::int64_t>{7});
}

std::string exportRefusal(Graph &g) {
  auto scroll = std::make_shared<xanadu::UserPermascroll>();
  xanadu::Store store(scroll);
  const auto before = store.latest();
  std::string message;
  try {
    (void)exportProgram(g.core, g.vm, g.opcodes, store);
  } catch (const std::runtime_error &error) {
    message = error.what();
  }
  if (!message.empty())
    EXPECT_EQ(store.latest(), before) << "a refusal writes nothing";
  return message;
}

// promoteAndAttachToStore, the road the zigzag palette persists a program by,
// relocates the reference cell through the same map exportProgram does, so a
// persisted JumpIndirect names the persisted instruction once loaded.
TEST(JumpIndirectTest, APromotedProgramWithAnIndirectJumpReloadsAndRuns) {
  TempDir temporary;
  auto scroll = std::make_shared<xanadu::UserPermascroll>(
      xanadu::UserPermascroll::Config{.storageDir = temporary.path / "scroll"});
  CellRef entry{};
  {
    xanadu::Store store(scroll);
    const auto genesis = store.sliceGenesis({});
    const auto base    = store.rebuildManifold(genesis);
    VortexHost host(&base);
    auto &ctx        = host.primaryContext();
    const auto halt  = ctx.vm.mintOpcode(OpcodeKind::Halt);
    const auto fail  = ctx.vm.mintOpcode(OpcodeKind::Fail);
    const auto jump  = ctx.vm.mintOpcode(OpcodeKind::JumpIndirect);
    const auto value = ctx.arena.makeScalarCell(std::int64_t{7});
    const auto hold  = ctx.core.makeReference(halt);
    ASSERT_TRUE(hold);
    ctx.core.bindInput(jump, *hold);
    test_support::attachResultProbe(ctx.core, ctx.vm, halt, {value});
    zigzag::expectWritten(
        ctx.arena.link(jump, ctx.core.dims().spin, DimVector::POS, fail));
    const auto promoted = host.promoteAndAttachToStore(
        jump, zigzag::noCell, "d.spin", DimVector::POS, store, genesis);
    ASSERT_TRUE(promoted);
    entry = promoted->cells.front();
    store.save((temporary.path / "program").string());
  }
  xanadu::Store reloaded(scroll);
  reloaded.load((temporary.path / "program").string());
  const auto manifold =
      reloaded.rebuildManifold(reloaded.primaryCurrentVersion());
  VortexHost host(&manifold);
  auto &ctx = host.primaryContext();
  ASSERT_EQ(ctx.vm.getOpcodeKind(entry), OpcodeKind::JumpIndirect);
  const auto halt = ctx.arena.handleTarget(ctx.core.inputsOf(entry).front());
  ASSERT_TRUE(halt);
  ASSERT_EQ(ctx.vm.getOpcodeKind(*halt), OpcodeKind::Halt);
  const auto cursor = ctx.vm.spawnCursor(entry, "promoted-jump-indirect");
  const auto result = ctx.vm.run(cursor, 1000);
  ASSERT_TRUE(result.success) << result.errorMessage;
  const auto probe = test_support::resultProbeAfter(ctx.core, ctx.vm, *halt);
  ASSERT_TRUE(probe);
  const auto cell = ctx.vm.resultCell(ctx.core.inputsOf(*probe).front());
  ASSERT_TRUE(cell);
  EXPECT_EQ(ctx.arena.asInt64(*cell), std::optional<std::int64_t>{7});
}

// A raw Int64 standing as a reference is refused by the shared walk, so the
// palette road refuses it by name and writes nothing, as export does.
TEST(JumpIndirectTest, APromotedNumberOperandIsRefusedAndWritesNothing) {
  VortexHost host(nullptr);
  auto &ctx       = host.primaryContext();
  const auto halt = ctx.vm.mintOpcode(OpcodeKind::Halt);
  const auto jump = ctx.vm.mintOpcode(OpcodeKind::JumpIndirect);
  ctx.core.bindInput(jump,
                     ctx.arena.makeScalarCell(static_cast<std::int64_t>(halt)));
  auto scroll = std::make_shared<xanadu::UserPermascroll>();
  xanadu::Store store(scroll);
  const auto before   = store.opCount();
  const auto promoted = host.promoteAndAttachToStore(
      jump, zigzag::noCell, "d.spin", DimVector::POS, store, store.latest());
  EXPECT_FALSE(promoted);
  EXPECT_EQ(store.opCount(), before);
}

TEST(JumpIndirectTest, ANumberOperandRefusesExportByName) {
  Graph g;
  const auto jump = g.op(OpcodeKind::JumpIndirect);
  g.core.bindInput(jump, g.num(static_cast<std::int64_t>(jump)));
  EXPECT_THAT(exportRefusal(g), HasSubstr("cannot export JumpIndirect"));
}

TEST(JumpIndirectTest, AReferenceToADataCellRefusesExportByName) {
  Graph g;
  const auto jump = g.op(OpcodeKind::JumpIndirect);
  g.core.bindInput(jump, g.reference(g.arena.makeCell("data")));
  const auto message = exportRefusal(g);
  EXPECT_THAT(message, HasSubstr("cannot export JumpIndirect"));
  EXPECT_THAT(message, HasSubstr("not an instruction"));
}

TEST(JumpIndirectTest, AReferenceNoJumpIndirectReadsIsCarriedLikeAnyOther) {
  Graph g;
  (void)buildSkip(g);
  (void)g.reference(g.opcodes.front());
  // Every reference cell is relocated by what it names, so one that nothing
  // reads is no longer a refusal.
  EXPECT_EQ(exportRefusal(g), "");
}

TEST(JumpIndirectTest, AReferenceNamingNoCellRefusesExportByName) {
  Graph g;
  (void)buildSkip(g);
  const auto dangling = g.arena.makeCell("dangling");
  ASSERT_TRUE(g.arena.setValueBits(dangling, xanadu::ValueKind::OpHandle,
                                   std::uint64_t{1} << 20));
  EXPECT_THAT(exportRefusal(g), HasSubstr("names no cell"));
}

TEST(JumpIndirectTest, ALiveReturnFrameStillRefusesExport) {
  Graph g;
  (void)buildCalled(g);
  EXPECT_THAT(exportRefusal(g), HasSubstr("live return frame"));
}

// -- Held closures -----------------------------------------------------------

struct Held {
  zigzag::ArenaManifold arena;
  VortexCore core{arena};
  VortexVM vm{core};

  CellRef op(const OpcodeKind kind) { return vm.mintOpcode(kind); }

  /// A closure whose frame enters through a JumpIndirect to its return, so a
  /// copy that left the reference on the source would run the source's return.
  CellRef closure(const CellRef captured) {
    const auto applied = arena.makeCell("applied stream argument");
    const auto ret     = op(OpcodeKind::ReturnFrame);
    const auto jump    = op(OpcodeKind::JumpIndirect);
    core.bindInput(jump, core.makeReference(ret).value());
    const auto frame = vm.makeFrameDescriptor(FrameDescriptorSpec{
        .entry         = jump,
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
    const auto value = vm.makeClosureValue(
        *descriptor, std::vector<std::vector<CellRef>>{{captured}});
    EXPECT_TRUE(value);
    return *value;
  }

  std::optional<std::string> call(const CellRef closure,
                                  const std::string_view text) {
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
    const auto halt = op(OpcodeKind::Halt);
    zigzag::expectWritten(
        arena.link(apply, core.dims().spin, DimVector::POS, halt));
    const auto cursor = vm.spawnCursor(apply, "held_jump_indirect");
    if (!vm.run(cursor, 100).success) return std::nullopt;
    return arena.textOf(capture) + "|" + arena.textOf(applied);
  }
};

TEST(JumpIndirectTest, AHeldClosureCopiesTheReferenceAndRunsTheCopy) {
  Held h;
  const auto live = h.closure(h.arena.makeCell("seven"));
  const auto want = h.call(live, "nine");
  ASSERT_TRUE(want);

  auto program      = h.arena.mark();
  const auto source = h.closure(h.arena.makeCell("seven"));
  const auto image  = captureClosure(h.vm, source);
  ASSERT_TRUE(image) << image.error().message;
  ASSERT_TRUE(h.arena.release(program));
  h.vm.pruneAssemblyState();
  const auto held = assembleClosure(h.vm, *image);
  ASSERT_TRUE(held) << held.error().message;
  EXPECT_EQ(h.call(*held, "nine"), want);
}

TEST(JumpIndirectTest, AHeldClosureRefusesAReferenceThatNamesNoInstruction) {
  Held h;
  const auto jump = h.op(OpcodeKind::JumpIndirect);
  h.core.bindInput(jump,
                   h.core.makeReference(h.arena.makeCell("data")).value());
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
  EXPECT_THAT(held.error().message,
              HasSubstr("not a reference to an instruction"));
}

} // namespace
