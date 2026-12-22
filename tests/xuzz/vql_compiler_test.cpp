/**
 * @file vql_compiler_test.cpp
 * @brief Unit tests for the VQL Compiler (vqueryc) translating AST to Vortex.
 */
#include <filesystem>
#include <gtest/gtest.h>
#include <memory>
#include <vector>

#include "../support/scratch_dir.hpp"
#include "../support/vortex_result_probe.hpp"
#include "common/xanadu/scalar.hpp"
#include "common/xanadu/store.hpp"
#include "common/xanadu/user_permascroll.hpp"
#include "common/xanadu/vortex/module_descriptor.hpp"
#include "common/xanadu/vortex/module_loader.hpp"
#include "common/xanadu/vortex/module_promotion.hpp"
#include "common/xanadu/vortex/vortex_core.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"
#include "common/xanadu/vql/compiler.hpp"
#include "common/xanadu/vql/parser.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"

namespace xanadu::vql {
namespace {

using zigzag::CellRef;
using zigzag::noCell;
using zigzag::vortex::OpcodeKind;
using zigzag::vortex::VortexCore;
using zigzag::vortex::VortexVM;

class VQLCompilerTest : public ::testing::Test {
protected:
  void SetUp() override {
    core = std::make_unique<VortexCore>(arena);
    vm   = std::make_unique<VortexVM>(*core);
  }

  zigzag::ArenaManifold arena;
  std::unique_ptr<VortexCore> core;
  std::unique_ptr<VortexVM> vm;
};

TEST_F(VQLCompilerTest, CompileExecutableStore) {
  VQLCompiler compiler(*core, *vm);

  CompilationOptions opts;

  auto result = compiler.compile("##/d.step%\"compiled\"", opts);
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

TEST_F(VQLCompilerTest, MissingLiteralAnchorProducesNoFallbackResult) {
  VQLCompiler compiler(*core, *vm);
  PathExpression path;
  path.anchor.kind   = AnchorKind::LiteralCellId;
  path.anchor.cellId = core->arena().cellCount() + 100;
  QueryExpression query;
  query.expr = path;

  const auto result = compiler.compile(query);
  ASSERT_TRUE(result.success) << result.errorMessage;
  ASSERT_TRUE(result.entryOpcode);
  ASSERT_EQ(result.generatedOpcodes.size(), 1u);
  const auto kind = vm->getOpcodeKind(*result.entryOpcode);
  ASSERT_TRUE(kind);
  EXPECT_EQ(*kind, OpcodeKind::Halt);
  EXPECT_FALSE(core->arena().linked(*result.entryOpcode, core->dims().grab,
                                    zigzag::DimVector::POS));
}

TEST_F(VQLCompilerTest, CompilesFunctionDefinitionsWithRuntimeContracts) {
  VQLCompiler compiler(*core, *vm);
  const auto result =
      compiler.compile("def pure identity($x: Int): Int := $x; identity(7)");
  ASSERT_TRUE(result.success) << result.errorMessage;
  ASSERT_FALSE(vm->activeCursors().empty());
  EXPECT_TRUE(vm->run(vm->activeCursors().back(), 1000).success);
  const auto slots = result.resultSlots;
  ASSERT_EQ(slots.size(), 1u);
  const auto cells = vm->resultCells(slots.front());
  ASSERT_EQ(cells.size(), 1u);
  EXPECT_EQ(core->arena().asInt64(cells.front()), 7);
}

TEST_F(VQLCompilerTest, CompilesAndRunsPointFreeFunctorBindingAndApplication) {
  const CellRef child  = core->arena().makeCell("child");
  const CellRef parent = core->arena().makeCell("parent");
  ASSERT_TRUE(core->arena().link(child, core->dims().step, false, parent));
  ASSERT_TRUE(
      core->arena().link(core->home(), core->dims().step, false, child));

  VQLCompiler compiler(*core, *vm);
  const auto result = compiler.compile("let $up := /+d.step return ##/$up");

  ASSERT_TRUE(result.success) << result.errorMessage;
  ASSERT_TRUE(result.entryOpcode);
  const auto cursors = vm->activeCursors();
  ASSERT_FALSE(cursors.empty());
  const auto execution = vm->run(cursors.front(), 1000);
  EXPECT_TRUE(execution.success) << execution.errorMessage;
  const auto slots = result.resultSlots;
  ASSERT_EQ(slots.size(), 1u);
  EXPECT_EQ(vm->resultCells(slots.front()),
            (std::vector<CellRef>{child, parent}));
}

TEST_F(VQLCompilerTest, ComposesBoundPointFreeFunctors) {
  const CellRef child  = core->arena().makeCell("child");
  const CellRef parent = core->arena().makeCell("parent");
  ASSERT_TRUE(
      core->arena().link(core->home(), core->dims().step, false, child));
  ASSERT_TRUE(core->arena().link(child, core->dims().step, false, parent));

  VQLCompiler compiler(*core, *vm);
  const auto result =
      compiler.compile("let $up := /+d.step; let $twice := $up / /$up "
                       "return ##/$twice");

  ASSERT_TRUE(result.success) << result.errorMessage;
  ASSERT_TRUE(result.entryOpcode);
  const auto cursors = vm->activeCursors();
  ASSERT_FALSE(cursors.empty());
  const auto execution = vm->run(cursors.front(), 1000);
  EXPECT_TRUE(execution.success) << execution.errorMessage;
  const auto slots = result.resultSlots;
  ASSERT_EQ(slots.size(), 1u);
  EXPECT_EQ(vm->resultCells(slots.front()), (std::vector<CellRef>{parent}));
}

TEST_F(VQLCompilerTest, RefusesSelfReferentialFunctorBinding) {
  VQLCompiler compiler(*core, *vm);
  const auto result = compiler.compile("let $self := /$self return ##/$self");

  EXPECT_FALSE(result.success);
  EXPECT_NE(result.errorMessage.find("unbound point-free functor"),
            std::string::npos);
}

TEST_F(VQLCompilerTest,
       RefusesQualifiedFunctorCaptureWithoutDroppingModifiers) {
  for (const auto suffix : {">", "@(88)"}) {
    VQLCompiler compiler(*core, *vm);
    auto query = Parser("def apply($f): Cell := ##/$f; "
                        "let $f := /+d.step; apply($f)")
                     .parseQuery();
    const auto qualified = Parser("$f" + std::string(suffix)).parseQuery();
    auto &path = std::get<PathExpression>(query.body.statements.back());
    auto &call = std::get<FunctionInvocation>(path.steps.front().selector);
    call.args.front().kind = std::make_shared<PathExpression>(
        std::get<PathExpression>(qualified.expr));
    const auto result = compiler.compile(query);
    EXPECT_FALSE(result.success);
    EXPECT_NE(result.errorMessage.find("qualified functor anchors"),
              std::string::npos)
        << result.errorMessage;
  }
}

TEST_F(VQLCompilerTest, RefusesNamedStoreWithoutCoordinator) {
  VQLCompiler compiler(*core, *vm);
  const auto result = compiler.compile("##missing/d.items");
  EXPECT_FALSE(result.success);
  EXPECT_NE(result.errorMessage.find("require a coordinator"),
            std::string::npos);
}

TEST_F(VQLCompilerTest, CompileModuleRecordsTheEntryWithoutLinkingHome) {
  VQLCompiler compiler(*core, *vm);

  CompilationOptions opts;
  opts.module = CompilationOptions::ModuleBuild{
      .path = "std:geometry", .version = "1", .definitions = {}, .entry = true};

  auto result =
      compiler.compile("##/d.step%\"compiled\"/d.width%\"field\"", opts);
  ASSERT_TRUE(result.success) << result.errorMessage;
  ASSERT_TRUE(result.entryOpcode);
  ASSERT_TRUE(result.module);
  // A module is run through the ABI: no home link and no cursor.
  EXPECT_FALSE(core->arena().linked(core->home(), core->dims().spin, false));
  EXPECT_FALSE(result.cursor);

  const auto built = result.module->build();
  ASSERT_TRUE(built) << built.error().message;
  EXPECT_EQ(core->arena().textOf(built->module), "std:geometry");
  // Built, not published: the module is not on the d.stdlib rank.
  EXPECT_FALSE(core->arena().linked(core->home(), core->dims().stdlib, false));
  const auto dims = zigzag::vortex::abi::findModuleDimensions(*core);
  ASSERT_TRUE(dims);
  const auto symbol = zigzag::vortex::abi::resolveExport(
      *core, *dims, built->module, zigzag::vortex::abi::ExportKey{"main"});
  ASSERT_TRUE(symbol) << symbol.error().message;
  EXPECT_EQ(zigzag::vortex::abi::exportEntry(*core, *symbol),
            result.entryOpcode);

  // The entry ends in Halt, with its results in the result slots.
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

TEST_F(VQLCompilerTest, LiteralCreationSugar) {
  VQLCompiler compiler(*core, *vm);

  CompilationOptions opts;
  auto result = compiler.compile("##/d.step%\"Alpha\"%\"Beta\"", opts);
  ASSERT_TRUE(result.success) << result.errorMessage;

  // Literal creation lowers to structural NEW and VALUE opcodes
  EXPECT_NE(result.disassembly.find("#NEW"), std::string::npos);
  EXPECT_NE(result.disassembly.find("#VALUE"), std::string::npos);
  EXPECT_NE(result.disassembly.find("Alpha"), std::string::npos);
  EXPECT_NE(result.disassembly.find("Beta"), std::string::npos);
}

TEST_F(VQLCompilerTest, BareCreationMintsTheNamedCellsWhenRun) {
  VQLCompiler compiler(*core, *vm);

  const auto run = [&](const char *query) {
    const auto result = compiler.compile(query);
    EXPECT_TRUE(result.success) << result.errorMessage;
    const auto cursors = vm->activeCursors();
    EXPECT_FALSE(cursors.empty());
    const auto execution = vm->run(cursors.back(), 1000);
    EXPECT_TRUE(execution.success) << execution.errorMessage;
    const auto slots = result.resultSlots;
    return slots.empty() ? std::vector<CellRef>{}
                         : vm->resultCells(slots.front());
  };

  const auto alpha = run("%\"Alpha\"");
  ASSERT_EQ(alpha.size(), 1U);
  EXPECT_EQ(arena.textOf(alpha.front()), "Alpha");

  const auto beta = run("%\"Alpha\"/d.child%\"Beta\"");
  ASSERT_EQ(beta.size(), 1U);
  EXPECT_EQ(arena.textOf(beta.front()), "Beta");
  const auto child = core->findDimension("d.child");
  ASSERT_TRUE(child);
  const auto parent = arena.linked(beta.front(), *child, true);
  ASSERT_TRUE(parent);
  EXPECT_EQ(arena.textOf(*parent), "Alpha");
  EXPECT_NE(*parent, alpha.front());
}

TEST_F(VQLCompilerTest, LowersForAndWhereControlFlow) {
  VQLCompiler compiler(*core, *vm);
  auto result = compiler.compile(
      "for $x in ##/d.items let $factor := 2 where $factor > 1 return $x");
  ASSERT_TRUE(result.success) << result.errorMessage;
  EXPECT_NE(result.disassembly.find("#FOR_BEGIN"), std::string::npos);
  EXPECT_NE(result.disassembly.find("#WHERE_FALSE"), std::string::npos);
  EXPECT_NE(result.disassembly.find("#STREAM_YIELD"), std::string::npos);
}

TEST_F(VQLCompilerTest, ForWhereReturnYieldsOnlyTheMatchingCells) {
  const auto items = core->findOrMintDimension("d.items");
  const CellRef a  = arena.makeCell("a");
  const CellRef b  = arena.makeCell("b");
  ASSERT_TRUE(arena.link(core->home(), items, false, a));
  ASSERT_TRUE(arena.link(a, items, false, b));

  VQLCompiler compiler(*core, *vm);
  const auto result =
      compiler.compile("for $x in ##/d.items where $x = \"b\" return $x");
  ASSERT_TRUE(result.success) << result.errorMessage;
  const auto cursors = vm->activeCursors();
  ASSERT_FALSE(cursors.empty());
  const auto execution = vm->run(cursors.back(), 1000);
  EXPECT_TRUE(execution.success) << execution.errorMessage;
  const auto slots = result.resultSlots;
  ASSERT_EQ(slots.size(), 1U);
  EXPECT_EQ(vm->resultCells(slots.front()), (std::vector<CellRef>{b}));
}

TEST_F(VQLCompilerTest, UnknownStoreGeneratorRefusesByName) {
  VQLCompiler compiler(*core, *vm);
  auto result = compiler.compile("topic(\"missing\")");
  EXPECT_FALSE(result.success);
  EXPECT_NE(result.errorMessage.find("store generator"), std::string::npos);
}

TEST_F(VQLCompilerTest, DisassemblyFormatting) {
  VQLCompiler compiler(*core, *vm);

  auto result = compiler.compile("##/d.step%\"compiled\"");
  ASSERT_TRUE(result.success);

  ASSERT_TRUE(result.entryOpcode);
  std::string dis = compiler.disassemble(*result.entryOpcode);
  EXPECT_FALSE(dis.empty());
  EXPECT_NE(dis.find("#RANK_BEGIN"), std::string::npos);
  EXPECT_NE(dis.find("#NEW"), std::string::npos);
  EXPECT_NE(dis.find("#HALT"), std::string::npos);
  EXPECT_NE(dis.find("in:"), std::string::npos);
}

TEST_F(VQLCompilerTest, ExportToStorePersistence) {
  // The query names home, which promotion keeps only as the destination's
  // own home, so the module compiles over the store it is exported to.
  auto permascroll = std::make_shared<UserPermascroll>();
  Store store(permascroll);
  std::ignore         = store.sliceGenesis(MicroversionId{});
  const auto manifold = store.rebuildManifold(store.primaryCurrentVersion());
  zigzag::ArenaManifold overStore(&manifold, store);
  VortexCore storeCore(overStore);
  VortexVM storeVm(storeCore);
  VQLCompiler compiler(storeCore, storeVm);

  CompilationOptions opts;
  opts.module = CompilationOptions::ModuleBuild{
      .path = "std:test_mod", .version = "1", .definitions = {}, .entry = true};

  auto result = compiler.compile("##/d.step%\"persisted_cell\"", opts);
  ASSERT_TRUE(result.success) << result.errorMessage;
  ASSERT_TRUE(result.module);
  const auto built = result.module->build();
  ASSERT_TRUE(built) << built.error().message;

  const auto exported =
      zigzag::vortex::abi::exportModule(storeCore, built->module, store, {});
  ASSERT_TRUE(exported) << exported.error().message;
  EXPECT_FALSE(exported->version.isZero());
  EXPECT_EQ(exported->id, built->id);
  EXPECT_TRUE(store.homeCell().has_value());
  // The module is filed on the store's own d.stdlib rank.
  const auto fold  = store.rebuildManifold(exported->version);
  const auto filed = zigzag::vortex::abi::storeModuleRank(fold, store);
  ASSERT_EQ(filed.size(), 1U);
  EXPECT_EQ(fold.textOf(filed.front(), store), "std:test_mod");
  EXPECT_EQ(store.primaryCurrentVersion(), exported->version);

  // Save to temporary directory and verify reloading
  std::string tempDir =
      (test_support::scratchRoot() / "test_vql_compiler_store_").string() +
      std::to_string(
          std::chrono::system_clock::now().time_since_epoch().count());
  std::filesystem::create_directories(tempDir);

  store.save(tempDir);
  EXPECT_TRUE(std::filesystem::exists(tempDir + "/ops.nodes"));
  EXPECT_TRUE(std::filesystem::exists(tempDir + "/store.tables"));

  Store reloaded(permascroll);
  EXPECT_NO_THROW(reloaded.load(tempDir));
  EXPECT_EQ(reloaded.homeCell().value(), store.homeCell().value());
  ASSERT_TRUE(reloaded.structureHead());
  const auto again = reloaded.rebuildManifold(*reloaded.structureHead());
  EXPECT_EQ(zigzag::vortex::abi::storeModuleRank(again, reloaded).size(), 1U);
  const auto current =
      reloaded.rebuildManifold(reloaded.primaryCurrentVersion());
  EXPECT_EQ(zigzag::vortex::abi::storeModuleRank(current, reloaded).size(), 1U);

  std::filesystem::remove_all(tempDir);
}

TEST_F(VQLCompilerTest, ExportToStoreKeepsATypedCellsOwnSpelling) {
  // R6 + exportProgram verbatim contract: content and scalar bits are
  // independent halves, so both survive exportToStore() verbatim — user
  // spellings stay uncanonicalized, computed scalars keep empty text, and
  // label-bearing typed cells (like opcode mnemonics) keep both label and bits.
  constexpr std::string_view spellings[] = {"1e3",  "007", "on",   "yes",
                                            "-0.0", "+5",  "1.50", "NaN"};
  for (const auto text : spellings) {
    const auto inferred = inferTextValue(text);
    const auto cell     = arena.makeCell(text);
    ASSERT_TRUE(arena.setValueBits(cell, inferred.kind, inferred.bits));
  }
  // exportProgram restates both halves of every slot, so a computed scalar
  // keeps its bits with no text, and text whose bits moved off it keeps both
  // its spelling and its bits.
  arena.makeScalarCell(1000.0);
  const auto moved = arena.makeCell("12e2");
  ASSERT_TRUE(arena.setValueBits(moved, ValueKind::Int64, 7U));
  const auto label = arena.makeCell("#ADD");
  ASSERT_TRUE(arena.setValueBits(label, ValueKind::Int64, 42U));

  VQLCompiler compiler(*core, *vm);
  auto permascroll = std::make_shared<UserPermascroll>();
  Store store(permascroll);
  const auto ver      = compiler.exportToStore(store);
  const auto manifold = store.rebuildManifold(ver);

  auto find = [&](const std::string_view text) -> std::optional<CellRef> {
    for (CellRef c = 1; c < store.segmentedOps().size(); ++c) {
      if (manifold.contains(c) && manifold.textOf(c, store) == text) return c;
    }
    return std::nullopt;
  };
  for (const auto text : spellings) {
    const auto inferred = inferTextValue(text);
    const auto cell     = find(text);
    ASSERT_TRUE(cell) << text;
    EXPECT_EQ(manifold.valueKindOf(*cell), inferred.kind) << text;
    EXPECT_EQ(manifold.slot(*cell)->valueBits, inferred.bits) << text;
  }
  // Computed scalar preserves empty text and Double(1000.0) bits verbatim.
  std::optional<CellRef> computed;
  for (CellRef c = 1; c < store.segmentedOps().size(); ++c) {
    if (manifold.contains(c) && manifold.textOf(c, store).empty() &&
        manifold.asDouble(c) == 1000.0) {
      computed = c;
      break;
    }
  }
  ASSERT_TRUE(computed);
  EXPECT_EQ(manifold.valueKindOf(*computed), ValueKind::Double);
  EXPECT_FALSE(find("1000"));
  // Mismatched text + bits (e.g. mutated scalar or opcode label) survive
  // verbatim rather than rewriting display text from bits.
  const auto preservedMoved = find("12e2");
  ASSERT_TRUE(preservedMoved);
  EXPECT_EQ(manifold.valueKindOf(*preservedMoved), ValueKind::Int64);
  EXPECT_EQ(manifold.asInt64(*preservedMoved), 7);
  const auto preservedLabel = find("#ADD");
  ASSERT_TRUE(preservedLabel);
  EXPECT_EQ(manifold.valueKindOf(*preservedLabel), ValueKind::Int64);
  EXPECT_EQ(manifold.asInt64(*preservedLabel), 42);
}

TEST_F(VQLCompilerTest, VortexVMExecutionEquivalence) {
  VQLCompiler compiler(*core, *vm);
  CompilationOptions opts;

  auto result = compiler.compile("##/d.step%\"compiled\"", opts);
  ASSERT_TRUE(result.success);

  auto cursors = vm->activeCursors();
  ASSERT_FALSE(cursors.empty());
  CellRef cursor = cursors.front();

  // Execute bytecode using VortexVM run
  auto execRes = vm->run(cursor, 100);
  EXPECT_TRUE(execRes.success);
  EXPECT_EQ(execRes.errorMessage, "Halted");
}

} // namespace
} // namespace xanadu::vql
