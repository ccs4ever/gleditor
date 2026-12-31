/**
 * @file vlace_import_test.cpp
 * @brief VLACE imports across modules and frontends (OAF-23 steps 2 and 3):
 *        another frontend's Routine or Generator called as a curried function
 *        of its arity, whose stream answer is a list; directly in a plain run
 *        and through a LinkedCall in a module build; and every imported name
 *        typed by its module, a VLACE export by the scheme its `vlace.types`
 *        payload carries, another frontend's by its arity.
 */
#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <string>
#include <string_view>
#include <vector>

#include "../support/vortex_abi_fixture.hpp"
#include "common/xanadu/vlace/compiler.hpp"
#include "common/xanadu/vlace/parser.hpp"
#include "common/xanadu/vlace/types.hpp"
#include "common/xanadu/vortex/module_abi.hpp"
#include "common/xanadu/vortex/module_builder.hpp"
#include "common/xanadu/vortex/module_link.hpp"
#include "common/xanadu/vortex/module_loader.hpp"
#include "common/xanadu/vortex/module_runtime.hpp"
#include "common/xanadu/vortex/opcode_table.hpp"
#include "common/xanadu/vql/compiler.hpp"
#include "common/xanadu/vql/contract_executor.hpp"

namespace xanadu::vlace {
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
    "def pure inc($a: Int): Int := $a + 1; ##";

constexpr std::string_view kShapes =
    "data Shape = Circle Int | Square Int;\n"
    "data Point = Point { px :: Int, py :: Int };\n"
    "area s = case s of\n"
    "  Circle r => 3 * r * r ;\n"
    "  Square w => w * w ;\n";

struct Imports : AbiFixture {
  Imports() : AbiFixture({}, &kVqlBase) {
    runtime->enableExtension(
        std::string{zigzag::vortex::kLinkedCallsExtension});
    // A VLACE module that recurses through a tail call requires it.
    runtime->enableExtension(std::string{zigzag::vortex::kTailCallExtension});
    runtime->enableExtension(std::string{zigzag::vortex::kLazyExtension});
  }

  Compiler compiler{core, vm};

  /// Publishes lib:geo, a VQL module exporting add and inc, and returns its id.
  abi::ModuleId geo() {
    vql::CompilationOptions options;
    options.module = vql::CompilationOptions::ModuleBuild{
        .path = "lib:geo", .version = "1", .definitions = {"add", "inc"}};
    vql::VQLCompiler vql(core, vm);
    auto compiled = vql.compile(std::string{kGeo}, options);
    EXPECT_TRUE(compiled.success) << compiled.errorMessage;
    return publish(*compiled.module);
  }

  abi::ModuleId publish(abi::ModuleBuilder &module) {
    auto made = module.finish(*context, {});
    EXPECT_TRUE(made) << made.error().message;
    const auto info = context->inspect(*made);
    EXPECT_TRUE(info);
    auto done = context->publish(std::nullopt, std::array{*made}, {});
    EXPECT_TRUE(done) << done.error().message;
    std::ignore = context->release(*made);
    return *info->id;
  }

  /// Publishes @p source as the VLACE module at @p path.
  void vlace(const std::string_view source, const std::string &path) {
    Parser parser(source);
    const auto prog = parser.parseProgram();
    ASSERT_TRUE(prog) << prog.error().detail;
    auto module = compiler.moduleOf(*prog, path, "1");
    ASSERT_TRUE(module) << module.error().detail;
    publish(*module);
  }

  /// The rendered value of @p source, or "ERR:<code>:<detail>".
  std::string run(const std::string_view source) {
    Parser parser(source);
    const auto prog = parser.parseProgram();
    if (!prog) return "ERR:parse:" + prog.error().detail;
    const auto value = compiler.evaluateProgram(*prog);
    if (!value)
      return "ERR:" + std::string(compileErrorName(value.error().code)) + ":" +
             value.error().detail;
    return compiler.render(*value);
  }

  /// The type of @p source with its imports typed by their modules, or
  /// "ERR:<detail>".
  std::string typeOf(const std::string_view source) {
    Parser parser(source);
    const auto prog = parser.parseProgram();
    if (!prog) return "ERR:parse:" + prog.error().detail;
    TypeChecker checker;
    if (auto declared = compiler.declareImportTypes(checker, *prog); !declared)
      return "ERR:" + declared.error().detail;
    const auto type = checker.checkProgram(*prog);
    return type ? *type : "ERR:" + type.error().detail;
  }
};

TEST(VlaceImportTest, AVqlDefIsACurriedFunctionWhoseStreamIsAList) {
  Imports f;
  f.geo();
  EXPECT_EQ(f.run("import \"lib:geo\" (add);\nadd 20 22"), "[42]");
  EXPECT_EQ(f.run("import \"lib:geo\" (inc);\ninc 41"), "[42]");
}

TEST(VlaceImportTest, APartialApplicationWaitsForItsLastArgument) {
  Imports f;
  f.geo();
  EXPECT_EQ(f.run("import \"lib:geo\" (add);\nlet plus = add 40 in plus 2"),
            "[42]");
}

TEST(VlaceImportTest, AnAliasQualifiesTheImportedFunction) {
  Imports f;
  f.geo();
  EXPECT_EQ(f.run("import \"lib:geo\" as G (inc);\nG.inc 41"), "[42]");
}

TEST(VlaceImportTest, TheAnswerIsAnOrdinaryList) {
  Imports f;
  f.geo();
  EXPECT_EQ(f.run("import \"std:fun\";\nimport \"lib:geo\" (inc);\n"
                  "map (fn x => x * 2) (inc 20)"),
            "[42]");
  EXPECT_EQ(f.run("import \"lib:geo\" (inc);\n"
                  "case inc 1 of\n  [n] => n * 21 ;\n  _ => 0"),
            "42");
}

TEST(VlaceImportTest, AnUnknownNameIsRefusedByName) {
  Imports f;
  f.geo();
  const auto refused = f.run("import \"lib:geo\" (nosuch);\n1");
  EXPECT_TRUE(refused.starts_with("ERR:UnboundIdentifier")) << refused;
  EXPECT_NE(refused.find("nosuch"), std::string::npos) << refused;
}

TEST(VlaceImportTest, AnotherFrontendsExportIsTypedByItsArity) {
  Imports f;
  f.geo();
  EXPECT_FALSE(
      f.typeOf("import \"lib:geo\" (add);\nadd 1 2").starts_with("ERR"));
  EXPECT_FALSE(f.typeOf("import \"lib:geo\" (add);\nadd 1").starts_with("ERR"));
  // A stream answer is a list, so it is not a number.
  EXPECT_TRUE(
      f.typeOf("import \"lib:geo\" (add);\nadd 1 2 + 1").starts_with("ERR"));
  EXPECT_TRUE(
      f.typeOf("import \"lib:geo\" (inc);\ninc 1 2").starts_with("ERR"));
}

TEST(VlaceImportTest, AVlaceExportIsTypedByTheSchemeItsModuleCarries) {
  Imports f;
  f.vlace(kShapes, "lib:shapes");
  EXPECT_EQ(f.typeOf("import \"lib:shapes\";\narea (Square 4)"), "Int");
  EXPECT_EQ(f.typeOf("import \"lib:shapes\" as S (area, Circle);\n"
                     "S.area (Circle 2)"),
            "Int");
  const auto refused = f.typeOf("import \"lib:shapes\";\narea 4");
  EXPECT_TRUE(refused.starts_with("ERR")) << refused;
  EXPECT_EQ(f.typeOf("import \"lib:shapes\";\npx (Point 1 2)"), "Int");
  EXPECT_EQ(f.typeOf("import \"lib:shapes\";\n"
                     "case Circle 1 of\n  Circle r => r ;\n  Square w => w"),
            "Int");
  EXPECT_EQ(f.run("import \"lib:shapes\";\narea (Square 4)"), "16");
}

TEST(VlaceImportTest, ThePreludeIsTypedByItsModule) {
  Imports f;
  EXPECT_EQ(f.typeOf("import \"std:fun\";\nmap (fn x => x + 1) [1, 2]"),
            "[Int]");
  EXPECT_TRUE(f.typeOf("import \"std:fun\";\nlength 3").starts_with("ERR"));
}

TEST(VlaceImportTest, AModuleBuildCallsItsImportThroughALinkedCall) {
  Imports f;
  const auto geo = f.geo();
  Parser parser("import \"lib:geo\" (add, inc);\n"
                "sum3 a b c = add a (head (inc b) + c);\n"
                "next x = inc x;\n");
  const auto prog = parser.parseProgram();
  ASSERT_TRUE(prog) << prog.error().detail;
  auto module = f.compiler.moduleOf(*prog, "vlace:app", "1");
  ASSERT_TRUE(module) << module.error().detail;
  auto made = module->finish(*f.context, {});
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
  ASSERT_EQ(sites.size(), 3U);
  std::vector<std::string> keys;
  for (const CellRef row : sites) {
    const auto site = abi::readLinkSite(f.core, *dims, row);
    ASSERT_TRUE(site) << site.error().message;
    EXPECT_EQ(site->target, geo);
    EXPECT_EQ(site->callerPath, "vlace:app");
    keys.push_back(abi::keyName(site->key));
  }
  std::ranges::sort(keys);
  EXPECT_EQ(keys, (std::vector<std::string>{"add", "inc", "inc"}));
}

// A module that imports another VLACE module's function builds: it reads the
// function through a linked LinkedValue (no cell of lib:shapes is in its
// closure), and a LinkedCall still names its other frontends' code.
TEST(VlaceImportTest, AModuleThatImportsAVlaceValueLinksIt) {
  Imports f;
  f.vlace(kShapes, "lib:shapes");
  Parser parser("import \"lib:shapes\" (area);\ntwice s = area s * 2;\n");
  const auto prog = parser.parseProgram();
  ASSERT_TRUE(prog);
  auto module = f.compiler.moduleOf(*prog, "vlace:app2", "1");
  ASSERT_TRUE(module) << module.error().detail;
  const auto built = module->build();
  ASSERT_TRUE(built) << built.error().message;
  const auto dims = abi::findModuleDimensions(f.core);
  ASSERT_TRUE(dims);
  const auto values = abi::valueSitesOf(f.core, *dims, built->module);
  ASSERT_EQ(values.size(), 1U);
  const auto site = abi::readLinkSite(f.core, *dims, values.front().target);
  ASSERT_TRUE(site) << site.error().message;
  EXPECT_EQ(site->key, abi::ExportKey{"area"});
  EXPECT_EQ(site->callerPath, "vlace:app2");
}

} // namespace
} // namespace xanadu::vlace
