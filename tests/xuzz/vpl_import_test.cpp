/**
 * @file vpl_import_test.cpp
 * @brief VPL `import 'path' (names)` (OAF-23 step 2): an imported export is a
 *        verb, called monadically with one argument or dyadically with two,
 *        left first; directly in a plain compile and through a LinkedCall in
 *        a module build; the refusals for an unknown module or name, a wrong
 *        arity, an assignment to an imported name, an import after an
 *        expression, and an operator on an imported verb.
 */
#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "../support/vortex_abi_fixture.hpp"
#include "common/xanadu/vortex/module_abi.hpp"
#include "common/xanadu/vortex/module_builder.hpp"
#include "common/xanadu/vortex/module_link.hpp"
#include "common/xanadu/vortex/module_loader.hpp"
#include "common/xanadu/vortex/module_runtime.hpp"
#include "common/xanadu/vortex/opcode_table.hpp"
#include "common/xanadu/vpl/compiler.hpp"
#include "common/xanadu/vpl/execution.hpp"
#include "common/xanadu/vpl/parser.hpp"
#include "common/xanadu/vql/compiler.hpp"
#include "common/xanadu/vql/contract_executor.hpp"

namespace xanadu::vpl {
namespace {

namespace abi = zigzag::vortex::abi;
using test_support::AbiFixture;
using zigzag::CellRef;
using zigzag::vortex::OpcodeKind;

const abi::ContextBase kVqlBase{.manifold = nullptr,
                                .reader   = nullptr,
                                .setup    = vql::installContractExecutor};

constexpr std::string_view kGeo =
    "def pure add($a: Int, $b: Int): Int := $a + $b; "
    "def pure inc($a: Int): Int := $a + 1; def pure size($xs) := count($xs); "
    "##";

struct Imports : AbiFixture {
  Imports() : AbiFixture({}, &kVqlBase) {
    runtime->enableExtension(
        std::string{zigzag::vortex::kLinkedCallsExtension});
    runtime->registerPayloadSchema(std::string{kViewPayload},
                                   kViewPayloadVersion);
  }

  /// Publishes lib:geo, a VQL module exporting add and inc, and returns its id.
  abi::ModuleId geo() {
    vql::CompilationOptions options;
    options.module = vql::CompilationOptions::ModuleBuild{
        .path        = "lib:geo",
        .version     = "1",
        .definitions = {"add", "inc", "size"}};
    vql::VQLCompiler compiler(core, vm);
    auto compiled = compiler.compile(std::string{kGeo}, options);
    EXPECT_TRUE(compiled.success) << compiled.errorMessage;
    auto made = compiled.module->finish(*context, {});
    EXPECT_TRUE(made) << made.error().message;
    const auto info = context->inspect(*made);
    EXPECT_TRUE(info);
    auto done = context->publish(std::nullopt, std::array{*made}, {});
    EXPECT_TRUE(done) << done.error().message;
    std::ignore = context->release(*made);
    return *info->id;
  }

  /// Runs @p source as a plain VPL program and reads its cells as integers.
  std::optional<std::vector<std::int64_t>> run(const std::string &source) {
    Executor executor(core, vm);
    return run(executor, source);
  }
  /// The same, with the names the earlier programs of @p executor gave.
  std::optional<std::vector<std::int64_t>> run(Executor &executor,
                                               const std::string &source) {
    const auto result = executor.execute(source);
    EXPECT_TRUE(result) << result.error().message;
    if (!result) return std::nullopt;
    std::vector<std::int64_t> out;
    if (result->view.isScalar()) {
      out.push_back(result->view.scalarInt());
      return out;
    }
    for (const CellRef cell : result->view.collectCells(arena)) {
      const auto value = arena.asInt64(cell);
      out.push_back(value ? *value : -9999);
    }
    return out;
  }

  /// The error message of compiling @p source, empty when it compiled.
  std::string refusal(const std::string &source) {
    VPLCompiler compiler(core, vm);
    const auto compiled = compiler.compile(source);
    return compiled.success ? std::string{} : compiled.errorMessage;
  }
};

TEST(VPLImportTest, AnImportedExportIsAMonadicVerb) {
  Imports f;
  f.geo();
  EXPECT_EQ(f.run("import 'lib:geo' (inc)\ninc 41"),
            std::vector<std::int64_t>{42});
}

TEST(VPLImportTest, ADyadicCallPassesTheLeftArgumentFirst) {
  Imports f;
  f.geo();
  EXPECT_EQ(f.run("import 'lib:geo' (add)\n20 add 22"),
            std::vector<std::int64_t>{42});
}

/// A name keeps a dimension, and the way along it, for the programs after the
/// one that wrote it.
TEST(VPLImportTest, ALaterProgramPassesADimensionAnEarlierOneNamed) {
  Imports f;
  Executor executor(f.core, f.vm);
  ASSERT_TRUE(executor.execute("w ← -d.back\nv ← d.on"));
  EXPECT_EQ(f.run(executor, "import 'std:shape' (apply reach)\n"
                            "reach[apply[1; { -d.back: 7 }]; w]"),
            std::vector<std::int64_t>{7});
  EXPECT_EQ(f.run(executor, "import 'std:shape' (apply reach)\n"
                            "reach[apply[1; { +d.on: 8 }]; v]"),
            std::vector<std::int64_t>{8});
  EXPECT_EQ(f.run(executor, "+/ 3 ⍳ -d.back"), std::vector<std::int64_t>{6});
}

TEST(VPLImportTest, OneImportNamesSeveralVerbs) {
  Imports f;
  f.geo();
  EXPECT_EQ(f.run("import 'lib:geo' (add, inc)\ninc 40 add 1"),
            std::vector<std::int64_t>{42});
}

TEST(VPLImportTest, AVectorIsOneArgumentHoldingEveryItem) {
  Imports f;
  f.geo();
  EXPECT_EQ(f.run("import 'lib:geo' (size)\nsize 5 6 7"),
            std::vector<std::int64_t>{3});
}

TEST(VPLImportTest, AnImportedResultFeedsAPrimitive) {
  Imports f;
  f.geo();
  EXPECT_EQ(f.run("import 'lib:geo' (inc)\n2 × inc 20"),
            std::vector<std::int64_t>{42});
}

TEST(VPLImportTest, AnUnknownModuleOrNameIsRefusedByName) {
  Imports f;
  f.geo();
  const auto module = f.refusal("import 'lib:nowhere' (inc)\ninc 1");
  EXPECT_NE(module.find("lib:nowhere"), std::string::npos) << module;
  const auto name = f.refusal("import 'lib:geo' (sub)\nsub 1");
  EXPECT_NE(name.find("sub"), std::string::npos) << name;
}

TEST(VPLImportTest, AWrongArityIsRefusedAtCompile) {
  Imports f;
  f.geo();
  EXPECT_FALSE(f.refusal("import 'lib:geo' (add)\nadd 1").empty());
  EXPECT_FALSE(f.refusal("import 'lib:geo' (inc)\n1 inc 2").empty());
}

TEST(VPLImportTest, AnImportedNameCannotBeAssigned) {
  Imports f;
  f.geo();
  EXPECT_FALSE(f.refusal("import 'lib:geo' (inc)\ninc ← 3").empty());
}

TEST(VPLImportTest, AnImportComesBeforeAnyExpression) {
  Imports f;
  f.geo();
  EXPECT_FALSE(f.refusal("1 + 2\nimport 'lib:geo' (inc)").empty());
}

TEST(VPLImportTest, ImportIsAReservedWord) {
  Imports f;
  EXPECT_FALSE(f.refusal("import ← 3").empty());
}

TEST(VPLImportTest, AModuleBuildCallsItsImportThroughALinkedCall) {
  Imports f;
  const auto geo = f.geo();
  CompilationOptions options;
  options.module = CompilationOptions::ModuleBuild{
      .path = "vpl:app", .version = "1", .view = "main"};
  VPLCompiler compiler(f.core, f.vm);
  auto compiled =
      compiler.compile("import 'lib:geo' (add, inc)\ninc 20 add 21", options);
  ASSERT_TRUE(compiled.success) << compiled.errorMessage;
  std::size_t linked = 0;
  std::size_t direct = 0;
  for (const CellRef op : compiled.generatedOpcodes) {
    const auto kind = f.vm.getOpcodeKind(op);
    if (kind == OpcodeKind::LinkedCall) ++linked;
    if (kind == OpcodeKind::ApplyClosure || kind == OpcodeKind::InvokeFrame)
      ++direct;
  }
  EXPECT_EQ(linked, 2U);
  EXPECT_EQ(direct, 0U);

  auto made = compiled.module->finish(*f.context, {});
  ASSERT_TRUE(made) << made.error().message;
  const auto info = f.context->inspect(*made);
  ASSERT_TRUE(info);
  auto done = f.context->publish(std::nullopt, std::array{*made}, {});
  ASSERT_TRUE(done) << done.error().message;

  const auto dims = abi::findModuleDimensions(f.core);
  ASSERT_TRUE(dims);
  const auto cell = abi::findModuleById(f.core, *dims, *info->id);
  ASSERT_TRUE(cell);
  const auto sites = abi::linkSitesOf(f.core, *dims, *cell);
  ASSERT_EQ(sites.size(), 2U);
  std::vector<std::string> keys;
  for (const CellRef row : sites) {
    const auto site = abi::readLinkSite(f.core, *dims, row);
    ASSERT_TRUE(site) << site.error().message;
    EXPECT_EQ(site->target, geo);
    EXPECT_EQ(site->callerPath, "vpl:app");
    keys.push_back(abi::keyName(site->key));
  }
  std::ranges::sort(keys);
  EXPECT_EQ(keys, (std::vector<std::string>{"add", "inc"}));
}

} // namespace
} // namespace xanadu::vpl
