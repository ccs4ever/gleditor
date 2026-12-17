/**
 * @file vortex_control_target_test.cpp
 * @brief Jump, Branch, Call and Choice name their target as the opcode cell
 * itself (design/projects/vortex-export-relocation.md, option B), so export
 * relocates them like BranchFalseCell's, and one table row says which operand.
 */
#include <gtest/gtest.h>

#include <chrono>
#include <cstdint>
#include <filesystem>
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
#include "common/xanadu/vortex/opcode_table.hpp"
#include "common/xanadu/vortex/program_export.hpp"
#include "common/xanadu/vpl/execution.hpp"

namespace {
using testing::HasSubstr;
using zigzag::CellRef;
using zigzag::DimVector;
using zigzag::vortex::OpcodeKind;

struct TempDir {
  std::filesystem::path path =
      test_support::scratchRoot() /
      ("vortex_control_" +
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
  zigzag::vortex::VortexCore core{arena};
  zigzag::vortex::VortexVM vm{core};
  std::vector<CellRef> opcodes;

  CellRef op(const OpcodeKind kind) {
    opcodes.push_back(vm.mintOpcode(kind));
    return opcodes.back();
  }
  CellRef num(const std::int64_t value) { return arena.makeScalarCell(value); }
  void next(const CellRef from, const CellRef to) {
    zigzag::expectWritten(
        arena.link(from, core.dims().spin, DimVector::POS, to));
  }
  void entry(const CellRef first) { next(core.home(), first); }
};

/// The program's answer: the cell its result probe carries.
using Answer = std::optional<std::int64_t>;

Answer answerOf(const zigzag::ArenaManifold &arena,
                const zigzag::vortex::VortexCore &core,
                const zigzag::vortex::VortexVM &vm, const CellRef probe) {
  const auto inputs = core.inputsOf(probe);
  if (inputs.size() != 1) return std::nullopt;
  const auto cell = vm.resultCell(inputs.front());
  if (!cell) return std::nullopt;
  return arena.asInt64(*cell);
}

struct Built {
  CellRef entry{};
  CellRef halt{};
  CellRef probe{};
};

/// i = 0; loop: i += 1; keep = i < 5; Branch keep -> loop; Halt, and the
/// result probe after it, carries i.
Built buildLoop(Graph &g) {
  const auto i    = g.arena.makeScalarCell(std::int64_t{0});
  const auto keep = g.arena.makeCell();
  const auto add  = g.op(OpcodeKind::Add);
  const auto lt   = g.op(OpcodeKind::Lt);
  const auto back = g.op(OpcodeKind::Branch);
  const auto halt = g.op(OpcodeKind::Halt);
  g.core.bindInput(add, i);
  g.core.bindInput(add, g.num(1));
  g.core.bindOutput(add, i);
  g.core.bindInput(lt, i);
  g.core.bindInput(lt, g.num(5));
  g.core.bindOutput(lt, keep);
  g.core.bindInput(back, keep);
  g.core.bindInput(back, add);
  g.next(add, lt);
  g.next(lt, back);
  g.next(back, halt);
  g.entry(add);
  const auto probe = test_support::attachResultProbe(g.core, g.vm, halt, {i});
  return {add, halt, probe};
}

/// Call f; the result probe carries i, with f = (i += 1; Return) and a Jump
/// over a Fail.
Built buildCall(Graph &g) {
  const auto i    = g.arena.makeScalarCell(std::int64_t{40});
  const auto call = g.op(OpcodeKind::Call);
  const auto halt = g.op(OpcodeKind::Halt);
  const auto add  = g.op(OpcodeKind::Add);
  const auto skip = g.op(OpcodeKind::Jump);
  const auto fail = g.op(OpcodeKind::Fail);
  const auto ret  = g.op(OpcodeKind::Return);
  g.core.bindInput(add, i);
  g.core.bindInput(add, g.num(2));
  g.core.bindOutput(add, i);
  g.core.bindInput(skip, ret);
  g.core.bindInput(call, add);
  g.next(call, halt);
  g.next(add, skip);
  g.next(skip, fail);
  g.next(fail, ret);
  g.entry(call);
  const auto probe = test_support::attachResultProbe(g.core, g.vm, halt, {i});
  return {call, halt, probe};
}

/// Choice alt; x = 1; Fail; alt: x = 2; the result probe carries x.
/// Backtracking restores x before the alternative runs, so only the
/// alternative's write is seen.
Built buildChoice(Graph &g) {
  const auto x      = g.arena.makeScalarCell(std::int64_t{0});
  const auto choice = g.op(OpcodeKind::Choice);
  const auto first  = g.op(OpcodeKind::Add);
  const auto fail   = g.op(OpcodeKind::Fail);
  const auto alt    = g.op(OpcodeKind::Add);
  const auto halt   = g.op(OpcodeKind::Halt);
  g.core.bindInput(choice, alt);
  g.core.bindInput(first, g.num(0));
  g.core.bindInput(first, g.num(1));
  g.core.bindOutput(first, x);
  g.core.bindInput(alt, g.num(0));
  g.core.bindInput(alt, g.num(2));
  g.core.bindOutput(alt, x);
  g.next(choice, first);
  g.next(first, fail);
  g.next(alt, halt);
  g.entry(choice);
  const auto probe = test_support::attachResultProbe(g.core, g.vm, halt, {x});
  return {choice, halt, probe};
}

Answer runLive(Graph &g, const Built &built) {
  const auto cursor = g.vm.spawnCursor(built.entry, "control-target");
  const auto result = g.vm.run(cursor, 1000);
  if (!result.success) return std::nullopt;
  return answerOf(g.arena, g.core, g.vm, built.probe);
}

/// Export @p g, reload it into a fresh VM and run it there.
Answer runReloaded(Graph &g) {
  TempDir temporary;
  auto scroll = std::make_shared<xanadu::UserPermascroll>(
      xanadu::UserPermascroll::Config{.storageDir = temporary.path / "scroll"});
  {
    xanadu::Store store(scroll);
    (void)zigzag::vortex::exportProgram(g.core, g.vm, g.opcodes, store);
    store.save((temporary.path / "program").string());
  }
  xanadu::Store reloaded(scroll);
  reloaded.load((temporary.path / "program").string());
  if (!reloaded.structureHead()) return std::nullopt;
  const auto manifold = reloaded.rebuildManifold(*reloaded.structureHead());
  zigzag::ArenaManifold arena(&manifold, reloaded);
  zigzag::vortex::VortexCore core(arena);
  zigzag::vortex::VortexVM vm(core);
  const auto entry =
      arena.linked(core.home(), core.dims().spin, DimVector::POS);
  if (!entry) return std::nullopt;
  const auto cursor = vm.spawnCursor(*entry, "reloaded-control-target");
  const auto result = vm.run(cursor, 1000);
  if (!result.success) return std::nullopt;
  // A Choice program's result probe hangs off the alternative, not the entry
  // chain.
  auto start = *entry;
  if (vm.getOpcodeKind(start) == OpcodeKind::Choice)
    start = core.inputsOf(start).front();
  const auto probe = test_support::resultProbeAtEnd(core, vm, start);
  if (!probe) return std::nullopt;
  return answerOf(arena, core, vm, *probe);
}

struct Case {
  const char *name;
  Built (*build)(Graph &);
  std::int64_t answer;
};

constexpr Case cases[] = {
    {"loop (Branch back-edge)", buildLoop, 5},
    {"call, jump, return", buildCall, 42},
    {"choice then fail", buildChoice, 2},
};

TEST(VortexControlTargetTest, EachProgramRunsAsItAlwaysDid) {
  for (const auto &c : cases) {
    Graph g;
    const auto built = c.build(g);
    EXPECT_EQ(runLive(g, built), Answer{c.answer}) << c.name;
  }
}

TEST(VortexControlTargetTest, EachProgramExportsReloadsAndRunsTheSame) {
  for (const auto &c : cases) {
    Graph g;
    (void)c.build(g);
    EXPECT_EQ(runReloaded(g), Answer{c.answer}) << c.name;
  }
}

TEST(VortexControlTargetTest, TheTargetOperandIsTheOpcodeCellItself) {
  Graph g;
  const auto built = buildLoop(g);
  const auto back  = g.arena.linked(
      *g.arena.linked(built.entry, g.core.dims().spin, DimVector::POS),
      g.core.dims().spin, DimVector::POS);
  ASSERT_TRUE(back);
  const auto inputs = g.core.inputsOf(*back);
  ASSERT_EQ(inputs.size(), 2u);
  EXPECT_EQ(inputs[1], built.entry);
  EXPECT_EQ(g.vm.getOpcodeKind(inputs[1]), OpcodeKind::Add);
}

TEST(VortexControlTargetTest, ANumberWrittenAsATargetRefusesByNameAtRunTime) {
  Graph g;
  const auto jump = g.op(OpcodeKind::Jump);
  const auto fail = g.op(OpcodeKind::Fail);
  const auto halt = g.op(OpcodeKind::Halt);
  // A number written at run time, as a generator's `cont` used to be: a
  // computed target is a JumpIndirect's reference now, and no number is read.
  g.core.bindInput(jump, g.num(static_cast<std::int64_t>(halt)));
  g.next(jump, fail);
  g.entry(jump);
  const auto cursor = g.vm.spawnCursor(jump, "number-target");
  const auto result = g.vm.run(cursor, 1000);
  EXPECT_FALSE(result.success);
  EXPECT_THAT(result.errorMessage, HasSubstr("Jump"));
}

TEST(VortexControlTargetTest, ANonOpcodeTargetCellRefusesByName) {
  Graph g;
  const auto call = g.op(OpcodeKind::Call);
  g.core.bindInput(call, g.arena.makeCell("not an instruction"));
  auto scroll = std::make_shared<xanadu::UserPermascroll>();
  xanadu::Store store(scroll);
  try {
    (void)zigzag::vortex::exportProgram(g.core, g.vm, g.opcodes, store);
    FAIL() << "a data cell is not a control target";
  } catch (const std::runtime_error &error) {
    EXPECT_THAT(error.what(), HasSubstr("cannot export Call"));
  }
}

TEST(VortexControlTargetTest, ALiveReturnFrameRefusesExportBeforeWriting) {
  Graph g;
  const auto built  = buildCall(g);
  const auto cursor = g.vm.spawnCursor(built.entry, "inside-a-call");
  ASSERT_TRUE(g.vm.step(cursor).success);
  auto scroll = std::make_shared<xanadu::UserPermascroll>();
  xanadu::Store store(scroll);
  const auto before = store.latest();
  try {
    (void)zigzag::vortex::exportProgram(g.core, g.vm, g.opcodes, store);
    FAIL() << "a return frame is a reference export does not restore";
  } catch (const std::runtime_error &error) {
    EXPECT_THAT(error.what(), HasSubstr("live return frame"));
  }
  EXPECT_EQ(store.latest(), before);
}

TEST(VortexControlTargetTest, ALiveChoicePointRefusesExportBeforeWriting) {
  Graph g;
  const auto built  = buildChoice(g);
  const auto cursor = g.vm.spawnCursor(built.entry, "choosing");
  ASSERT_TRUE(g.vm.step(cursor).success);
  ASSERT_FALSE(g.vm.choiceStack().empty());
  auto scroll = std::make_shared<xanadu::UserPermascroll>();
  xanadu::Store store(scroll);
  const auto before = store.latest();
  try {
    (void)zigzag::vortex::exportProgram(g.core, g.vm, g.opcodes, store);
    FAIL() << "a choice point lives in the VM and would be dropped";
  } catch (const std::runtime_error &error) {
    EXPECT_THAT(error.what(), HasSubstr("live choice point"));
  }
  EXPECT_EQ(store.latest(), before);
}

TEST(VortexControlTargetTest, TheTableNamesTheSeventeenTargetsAndNothingElse) {
  using namespace zigzag::vortex;
  std::vector<OpcodeKind> withTarget;
  for (std::size_t ordinal = 0; ordinal < opcodeCount; ++ordinal) {
    const auto kind = static_cast<OpcodeKind>(ordinal);
    const auto &row = opcodeInfo(kind);
    if (!row.controlTarget) continue;
    withTarget.push_back(kind);
    EXPECT_LT(row.controlTarget->operand, row.in.fixed) << row.identifier;
    EXPECT_FALSE(row.exportRefusal) << row.identifier;
  }
  EXPECT_THAT(withTarget,
              testing::UnorderedElementsAre(
                  OpcodeKind::Jump, OpcodeKind::Branch, OpcodeKind::Call,
                  OpcodeKind::Choice, OpcodeKind::BranchFalseCell,
                  OpcodeKind::ScopedChoice, OpcodeKind::JumpIndirect,
                  OpcodeKind::RunCall, OpcodeKind::RunResume,
                  // The string scanner's moves jump to their failure
                  // target when the subject doesn't match.
                  OpcodeKind::ScanTab, OpcodeKind::ScanMove,
                  OpcodeKind::ScanMatch, OpcodeKind::ScanMany,
                  OpcodeKind::ScanUpto, OpcodeKind::ScanAny,
                  OpcodeKind::ScanFind, OpcodeKind::ScanSubject));
  EXPECT_EQ(controlTargetOf(OpcodeKind::Branch)->operand, 1);
  EXPECT_FALSE(transferTargetOperand(OpcodeKind::Choice));
  EXPECT_FALSE(transferTargetOperand(OpcodeKind::ScopedChoice));
  EXPECT_EQ(transferTargetOperand(OpcodeKind::Call), std::uint8_t{0});
}

TEST(VortexControlTargetTest, TheHandleOpcodesAreExportableAndCapturable) {
  using namespace zigzag::vortex;
  for (const auto kind : {OpcodeKind::ApplyPath, OpcodeKind::ShapeHolds,
                          OpcodeKind::ShapeProject, OpcodeKind::ApplyShape}) {
    EXPECT_FALSE(opcodeInfo(kind).exportRefusal) << opcodeInfo(kind).identifier;
    EXPECT_FALSE(opcodeInfo(kind).captureRefusal)
        << opcodeInfo(kind).identifier;
  }
}

TEST(VortexControlTargetTest, VplReadsTheSameTableForAnUnplacedTarget) {
  using namespace zigzag::vortex;
  for (const auto kind : {OpcodeKind::Jump, OpcodeKind::Branch,
                          OpcodeKind::Call, OpcodeKind::BranchFalseCell}) {
    Graph g;
    const auto control = g.op(kind);
    const auto stray   = g.vm.mintOpcode(OpcodeKind::Nop);
    // Fill every operand before the target with a plain cell.
    for (std::uint8_t at = 0; at < transferTargetOperand(kind).value(); ++at)
      g.core.bindInput(control, g.arena.makeCell());
    g.core.bindInput(control, stray);
    const auto message = xanadu::vpl::unplacedBranchTarget(g.vm, g.opcodes);
    ASSERT_TRUE(message) << opcodeInfo(kind).identifier;
    EXPECT_THAT(*message, HasSubstr("never placed"));
    // Placed in the chain, the same graph is accepted.
    g.opcodes.push_back(stray);
    EXPECT_FALSE(xanadu::vpl::unplacedBranchTarget(g.vm, g.opcodes))
        << opcodeInfo(kind).identifier;
  }
}

} // namespace
