/**
 * @file vpl_compiler_test.cpp
 * @brief Unit tests for the VPL Bytecode Compiler (vplc) translating AST to
 * Vortex.
 */
#include <chrono>
#include <filesystem>
#include <functional>
#include <gtest/gtest.h>
#include <memory>

#include "../support/scratch_dir.hpp"
#include "common/xanadu/store.hpp"
#include "common/xanadu/user_permascroll.hpp"
#include "common/xanadu/vortex/module_descriptor.hpp"
#include "common/xanadu/vortex/module_loader.hpp"
#include "common/xanadu/vortex/module_promotion.hpp"
#include "common/xanadu/vortex/vortex_core.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"
#include "common/xanadu/vpl/compiler.hpp"
#include "common/xanadu/vpl/parser.hpp"
#include "common/xanadu/vpl/vpl_engine.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"

namespace xanadu::vpl {
namespace {

using zigzag::CellRef;
using zigzag::noCell;
using zigzag::vortex::OpcodeKind;
using zigzag::vortex::VortexCore;
using zigzag::vortex::VortexVM;

class VPLCompilerTest : public ::testing::Test {
protected:
  void SetUp() override {
    core = std::make_unique<VortexCore>(arena);
    vm   = std::make_unique<VortexVM>(*core);
  }

  zigzag::ArenaManifold arena;
  std::unique_ptr<VortexCore> core;
  std::unique_ptr<VortexVM> vm;
};

TEST_F(VPLCompilerTest, CompileExecutableStore) {
  VPLCompiler compiler(*core, *vm);

  CompilationOptions opts;

  auto result = compiler.compile("3 + 4", opts);
  ASSERT_TRUE(result.success) << result.errorMessage;
  ASSERT_TRUE(result.entryOpcode);

  // Home should be linked along +d.spin to entryOpcode
  const auto spinTarget =
      core->arena().linked(core->home(), core->dims().spin, false);
  ASSERT_TRUE(spinTarget);
  EXPECT_EQ(*spinTarget, *result.entryOpcode);

  // Active cursor should be spawned
  auto cursors = vm->activeCursors();
  ASSERT_FALSE(cursors.empty());
  EXPECT_EQ(vm->getCursorOpcode(cursors.front()), *result.entryOpcode);

  // Last instruction in stream should be Halt
  CellRef lastOp = *result.entryOpcode;
  auto cur       = core->arena().linked(lastOp, core->dims().spin, false);
  while (cur) {
    lastOp = *cur;
    cur    = core->arena().linked(*cur, core->dims().spin, false);
  }
  auto kind = vm->getOpcodeKind(lastOp);
  ASSERT_TRUE(kind.has_value());
  EXPECT_EQ(*kind, OpcodeKind::Halt);
}

TEST_F(VPLCompilerTest, CompileModuleRecordsTheViewWithoutLinkingHome) {
  VPLCompiler compiler(*core, *vm);

  CompilationOptions opts;
  opts.module = CompilationOptions::ModuleBuild{
      .path = "vpl:math", .version = "1", .view = "add_nums"};

  auto result = compiler.compile("10 + 20", opts);
  ASSERT_TRUE(result.success) << result.errorMessage;
  ASSERT_TRUE(result.entryOpcode);
  ASSERT_TRUE(result.module);
  EXPECT_FALSE(core->arena().linked(core->home(), core->dims().spin, false));
  EXPECT_FALSE(result.cursor);

  const auto built = result.module->build();
  ASSERT_TRUE(built) << built.error().message;
  EXPECT_EQ(core->arena().textOf(built->module), "vpl:math");
  const auto dims = zigzag::vortex::abi::findModuleDimensions(*core);
  ASSERT_TRUE(dims);
  const auto symbol = zigzag::vortex::abi::resolveExport(
      *core, *dims, built->module, zigzag::vortex::abi::ExportKey{"add_nums"});
  ASSERT_TRUE(symbol) << symbol.error().message;
  // The View's entry is its vpl.view record, whose origin names the result.
  const auto record = zigzag::vortex::abi::exportEntry(*core, *symbol);
  ASSERT_TRUE(record);
  const auto fields = ensureViewPayloadDimensions(*core);
  const auto origin = core->arena().linked(*record, fields.origin, false);
  ASSERT_TRUE(origin);
  EXPECT_EQ(core->arena().handleTarget(*origin), result.resultSlots.at(0));

  CellRef lastOp = *result.entryOpcode;
  auto cur       = core->arena().linked(lastOp, core->dims().spin, false);
  while (cur) {
    lastOp = *cur;
    cur    = core->arena().linked(*cur, core->dims().spin, false);
  }
  auto kind = vm->getOpcodeKind(lastOp);
  ASSERT_TRUE(kind.has_value());
  EXPECT_EQ(*kind, OpcodeKind::Halt);
}

TEST_F(VPLCompilerTest,
       CompilesDyadicIotaToAGraphInBothSyntaxesWithoutRunningIt) {
  const auto dimension   = core->findOrMintDimension("d.1");
  const auto expectGraph = [&](const std::string &source, std::size_t count,
                               std::size_t &opcodeCount) {
    VPLCompiler compiler(*core, *vm);
    const auto result = compiler.compile(source);
    ASSERT_TRUE(result.success) << source << ": " << result.errorMessage;
    ASSERT_TRUE(result.entryOpcode);
    EXPECT_NE(result.disassembly.find("#MINT_CELL"), std::string::npos);
    EXPECT_NE(result.disassembly.find("#BIND A"), std::string::npos);
    ASSERT_TRUE(result.terminalOpcode);
    EXPECT_EQ(vm->getOpcodeKind(*result.terminalOpcode), OpcodeKind::Halt);
    ASSERT_EQ(result.resultAxes.size(), 1U);
    EXPECT_EQ(result.resultAxes.front().dim, dimension);
    EXPECT_EQ(result.resultAxes.front().dir, zigzag::DimVector::POS);
    // Compiling mints no element: the work waits for the VM.
    EXPECT_FALSE(
        core->arena().linked(core->home(), dimension, zigzag::DimVector::POS))
        << "N=" << count;
    opcodeCount = result.generatedOpcodes.size();
  };

  std::size_t small{};
  std::size_t large{};
  expectGraph("A ← 5⍳d.1", 5, small);
  expectGraph("A ← 500⍳d.1", 500, large);
  // The program size does not grow with N, so the elements are a loop.
  EXPECT_EQ(small, large);
  std::size_t jSyntax{};
  expectGraph("A =. 5 i. d.1", 5, jSyntax);
  EXPECT_EQ(jSyntax, small);
}

TEST_F(VPLCompilerTest, CompileMonadicOperations) {
  VPLCompiler compiler(*core, *vm);

  auto resNeg = compiler.compile("- 42");
  ASSERT_TRUE(resNeg.success);
  EXPECT_NE(resNeg.disassembly.find("#NEG"), std::string::npos);

  auto resAbs = compiler.compile("| -10");
  ASSERT_TRUE(resAbs.success);
  EXPECT_NE(resAbs.disassembly.find("#ABS"), std::string::npos);

  auto resNot = compiler.compile("∼ 0");
  ASSERT_TRUE(resNot.success);
  EXPECT_NE(resNot.disassembly.find("#NOT"), std::string::npos);

  auto resRecip = compiler.compile("÷ 2");
  ASSERT_TRUE(resRecip.success);
  EXPECT_NE(resRecip.disassembly.find("#RECIPROCAL"), std::string::npos);
}

TEST_F(VPLCompilerTest, CompileReduceAndScan) {
  VPLCompiler compiler(*core, *vm);

  auto resRed = compiler.compile("+/ 1 2 3 4 5");
  ASSERT_TRUE(resRed.success);
  EXPECT_NE(resRed.disassembly.find("#REDUCE_ADD"), std::string::npos);

  auto resScan = compiler.compile("+\\ 1 2 3 4 5");
  ASSERT_TRUE(resScan.success);
  EXPECT_NE(resScan.disassembly.find("#SCAN_ADD"), std::string::npos);
  ASSERT_EQ(resRed.resultSlots.size(), 1u);
  EXPECT_TRUE(resRed.resultAxes.empty());
  ASSERT_EQ(resScan.resultSlots.size(), 1u);
  ASSERT_EQ(resScan.resultAxes.size(), 1u);
  EXPECT_EQ(resScan.resultAxes.front(),
            (zigzag::DirectedDim{core->dims().step, zigzag::DimVector::POS}));
}

TEST_F(VPLCompilerTest, ProgramExposesOnlyFinalResultAndRankAxes) {
  VPLCompiler compiler(*core, *vm);

  const auto result = compiler.compile("A ← 1 2 3; B ← A; B");
  ASSERT_TRUE(result.success) << result.errorMessage;
  ASSERT_EQ(result.resultSlots.size(), 1u);
  ASSERT_EQ(result.resultAxes.size(), 1u);
  EXPECT_EQ(result.resultAxes.front(),
            (zigzag::DirectedDim{core->dims().step, zigzag::DimVector::POS}));
  ASSERT_TRUE(result.assignedBindings.contains("A"));
  ASSERT_TRUE(result.assignedBindings.contains("B"));
  ASSERT_EQ(result.assignedBindings.at("A").axes.size(), 1u);
  EXPECT_EQ(result.assignedBindings.at("A").axes.front(),
            result.resultAxes.front());
  EXPECT_EQ(result.assignedBindings.at("B").axes,
            result.assignedBindings.at("A").axes);

  const auto multiple = compiler.compile("1; 2; 3");
  ASSERT_TRUE(multiple.success) << multiple.errorMessage;
  ASSERT_EQ(multiple.resultSlots.size(), 1u);
  EXPECT_TRUE(multiple.resultAxes.empty());
}

TEST_F(VPLCompilerTest,
       ScalarArithmeticLowersRankOperandsAndRefusesDimensionValues) {
  VPLCompiler compiler(*core, *vm);

  const auto dyadic = compiler.compile("1 2 3 + 4 5 6");
  ASSERT_TRUE(dyadic.success) << dyadic.errorMessage;
  ASSERT_EQ(dyadic.resultSlots.size(), 1u);
  ASSERT_EQ(dyadic.resultAxes.size(), 1u);
  EXPECT_EQ(dyadic.resultAxes.front(),
            (zigzag::DirectedDim{core->dims().step, zigzag::DimVector::POS}));

  const auto monadic = compiler.compile("- 1 2 3");
  ASSERT_TRUE(monadic.success) << monadic.errorMessage;
  ASSERT_EQ(monadic.resultSlots.size(), 1u);
  ASSERT_EQ(monadic.resultAxes.size(), 1u);
  EXPECT_EQ(monadic.resultAxes.front(),
            (zigzag::DirectedDim{core->dims().step, zigzag::DimVector::POS}));

  const auto dimLeft = compiler.compile("d.1 + 1 2 3");
  EXPECT_FALSE(dimLeft.success);
  EXPECT_NE(dimLeft.errorMessage.find("dimension value"), std::string::npos);

  const auto dimRight = compiler.compile("1 2 3 + d.1");
  EXPECT_FALSE(dimRight.success);
  EXPECT_NE(dimRight.errorMessage.find("dimension value"), std::string::npos);

  const auto dimMonadic = compiler.compile("- d.1");
  EXPECT_FALSE(dimMonadic.success);
  EXPECT_NE(dimMonadic.errorMessage.find("dimension value"), std::string::npos);
}

TEST_F(VPLCompilerTest, UnboundIdentifierIsRefused) {
  VPLCompiler compiler(*core, *vm);

  const auto unbound = compiler.compile("missing");
  EXPECT_FALSE(unbound.success);
  EXPECT_NE(unbound.errorMessage.find("unbound VPL identifier"),
            std::string::npos);
}

TEST_F(VPLCompilerTest, CompileOptimizationConstantFolding) {
  VPLCompiler compiler(*core, *vm);

  CompilationOptions unopt;
  unopt.optimize = false;
  auto resUnopt  = compiler.compile("3 + 4", unopt);
  ASSERT_TRUE(resUnopt.success);
  EXPECT_NE(resUnopt.disassembly.find("#ADD"), std::string::npos);
  EXPECT_EQ(resUnopt.generatedOpcodes.size(), 2u); // Add + Halt

  zigzag::ArenaManifold arenaOpt;
  VortexCore coreOpt(arenaOpt);
  VortexVM vmOpt(coreOpt);
  VPLCompiler compilerOpt(coreOpt, vmOpt);

  CompilationOptions opt;
  opt.optimize = true;
  auto resOpt  = compilerOpt.compile("3 + 4", opt);
  ASSERT_TRUE(resOpt.success);
  // Add should be folded away!
  EXPECT_EQ(resOpt.disassembly.find("#ADD"), std::string::npos);
  EXPECT_EQ(resOpt.generatedOpcodes.size(), 1u); // Only Halt
}

TEST_F(VPLCompilerTest, EncloseAndDiscloseLowering) {
  VPLCompiler compiler(*core, *vm);

  const auto enclose = compiler.compile("⊂ 42");
  EXPECT_TRUE(enclose.success) << enclose.errorMessage;
  EXPECT_TRUE(enclose.resultEnclosed);

  EXPECT_FALSE(compiler.compile("⊃ C").success);
}

TEST_F(VPLCompilerTest, IndexingLowering) {
  VPLCompiler compiler(*core, *vm);

  const auto unbound = compiler.compile("A[3]");
  EXPECT_FALSE(unbound.success);
  EXPECT_NE(unbound.errorMessage.find("unbound VPL identifier"),
            std::string::npos);

  const auto bound = compiler.compile("A ← 10 20 30; A[1]");
  EXPECT_TRUE(bound.success) << bound.errorMessage;
  EXPECT_TRUE(bound.resultAxes.empty());
}

// A dimension is lowered: its value is compile-time structure (no cells), so
// the compiled program carries it as a dimension value, not as an error.
TEST_F(VPLCompilerTest, LowersDimensionValue) {
  VPLCompiler compiler(*core, *vm);

  const auto dimension = compiler.compile("d.1");
  EXPECT_TRUE(dimension.success) << dimension.errorMessage;
  ASSERT_TRUE(dimension.resultDimensionValues.has_value());
  ASSERT_EQ(dimension.resultDimensionValues->size(), 1U);
  EXPECT_EQ(dimension.resultDimensionValues->front().dim,
            core->findOrMintDimension("d.1"));
}

// Intent (rewritten from "both entry points throw"): the facade's AST and
// source entry points must be the VM and nothing else. Evaluation advances the
// VM's cycle counter, a tiny cycle budget stops it (a host interpreter has no
// such budget), and forms the compiler does not lower are refused through the
// same path at compile time.
TEST_F(VPLCompilerTest, DirectEvaluationEntryPointsRunOnTheVmOnly) {
  VPLEngine engine(*core);
  Parser parser("1 + 2");
  const auto ast = parser.parseProgram();
  ASSERT_NE(ast, nullptr);

  const auto before = engine.totalCycles();
  EXPECT_EQ(engine.evaluate(*ast).scalarInt(), 3);
  const auto afterAst = engine.totalCycles();
  EXPECT_GT(afterAst, before);
  EXPECT_EQ(engine.evaluate("1 + 2").scalarInt(), 3);
  EXPECT_GT(engine.totalCycles(), afterAst);

  engine.setCycleBudget(1);
  for (const auto &attempt :
       {std::function<VplView()>{[&] { return engine.evaluate(*ast); }},
        std::function<VplView()>{[&] { return engine.evaluate("1 + 2"); }}}) {
    try {
      static_cast<void>(attempt());
      FAIL() << "a one-cycle budget must stop the VM";
    } catch (const VPLExecutionError &error) {
      EXPECT_EQ(error.stage(), ExecutionError::Stage::Budget) << error.what();
    }
  }
  engine.setCycleBudget(VplRunLimits{}.maxCycles);

  try {
    static_cast<void>(engine.evaluate("1 2 ⍤ 1 3"));
    FAIL() << "an unlowered verb must be refused";
  } catch (const VPLExecutionError &error) {
    EXPECT_EQ(error.stage(), ExecutionError::Stage::Compile);
    EXPECT_NE(std::string(error.what()).find("conjunction"), std::string::npos);
    EXPECT_EQ(std::string(error.what()).find("unbound"), std::string::npos);
  }
  try {
    static_cast<void>(engine.evaluate("missing"));
    FAIL() << "an unbound name must be refused";
  } catch (const VPLExecutionError &error) {
    EXPECT_EQ(error.stage(), ExecutionError::Stage::Compile);
    EXPECT_NE(
        std::string(error.what()).find("unbound VPL identifier 'missing'"),
        std::string::npos);
  }
}

TEST_F(VPLCompilerTest, RenderASTFormatting) {
  Parser parser("A ← 5⍳d.1");
  auto ast = parser.parseProgram();
  ASSERT_NE(ast, nullptr);

  std::string rendered = VPLCompiler::renderAST(*ast);
  EXPECT_FALSE(rendered.empty());
  EXPECT_NE(rendered.find("Program"), std::string::npos);
  EXPECT_NE(rendered.find("AssignExpr: A"), std::string::npos);
  EXPECT_NE(rendered.find("DyadicExpr: ⍳"), std::string::npos);
  EXPECT_NE(rendered.find("ScalarExpr: 5"), std::string::npos);
  EXPECT_NE(rendered.find("DimensionExpr: d.1"), std::string::npos);
}

TEST_F(VPLCompilerTest, ExportToStorePersistence) {
  VPLCompiler compiler(*core, *vm);

  CompilationOptions opts;
  opts.module = CompilationOptions::ModuleBuild{
      .path = "vpl:persisted", .version = "1", .view = "calculate"};

  auto result = compiler.compile("10 + 20", opts);
  ASSERT_TRUE(result.success) << result.errorMessage;
  ASSERT_TRUE(result.module);
  const auto built = result.module->build();
  ASSERT_TRUE(built) << built.error().message;

  auto permascroll = std::make_shared<UserPermascroll>();
  Store store(permascroll);

  const auto exported =
      zigzag::vortex::abi::exportModule(*core, built->module, store, {});
  ASSERT_TRUE(exported) << exported.error().message;
  EXPECT_FALSE(exported->version.isZero());
  EXPECT_TRUE(store.homeCell().has_value());

  std::string tempDir =
      (test_support::scratchRoot() / "test_vpl_compiler_store_").string() +
      std::to_string(
          std::chrono::system_clock::now().time_since_epoch().count());
  std::filesystem::create_directories(tempDir);

  store.save(tempDir);
  EXPECT_TRUE(std::filesystem::exists(tempDir + "/ops.nodes"));
  EXPECT_TRUE(std::filesystem::exists(tempDir + "/store.tables"));

  Store reloaded(permascroll);
  EXPECT_NO_THROW(reloaded.load(tempDir));
  EXPECT_EQ(reloaded.homeCell().value(), store.homeCell().value());

  std::filesystem::remove_all(tempDir);
}

TEST_F(VPLCompilerTest, VortexVMExecutionRun) {
  VPLCompiler compiler(*core, *vm);

  CompilationOptions opts;
  opts.optimize = false;

  auto result = compiler.compile("3 + 4", opts);
  ASSERT_TRUE(result.success);

  auto cursors = vm->activeCursors();
  ASSERT_FALSE(cursors.empty());
  CellRef cursor = cursors.front();

  // Execute bytecode using VortexVM run
  auto execRes = vm->run(cursor, 100);
  EXPECT_TRUE(execRes.success);
  EXPECT_EQ(execRes.errorMessage, "Halted");

  // Output cell of Add opcode should contain 7
  ASSERT_TRUE(result.entryOpcode);
  CellRef addOp = *result.entryOpcode;
  auto outCells = core->outputsOf(addOp);
  ASSERT_FALSE(outCells.empty());
  EXPECT_EQ(core->arena().asInt64(outCells.front()), 7);
}

TEST_F(VPLCompilerTest, TerminalHaltHasNoOperandWing) {
  VPLCompiler compiler(*core, *vm);
  const auto result = compiler.compile("3 + 4");
  ASSERT_TRUE(result.success) << result.errorMessage;
  ASSERT_TRUE(result.terminalOpcode);
  EXPECT_EQ(vm->getOpcodeKind(*result.terminalOpcode),
            zigzag::vortex::OpcodeKind::Halt);
  EXPECT_TRUE(core->inputsOf(*result.terminalOpcode).empty());
  EXPECT_TRUE(core->outputsOf(*result.terminalOpcode).empty());
}

} // namespace
} // namespace xanadu::vpl
