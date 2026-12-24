/**
 * @file vlace_module_test.cpp
 * @brief VLACE on the module resolver (vortex-module-abi.md §11.6): a program
 *        as a module of function and data-constructor exports, `import`
 *        resolved by exact path and key (plain, aliased, selective), and the
 *        prelude as the module `std:fun` instead of a prepended string.
 */
#include <gtest/gtest.h>

#include <algorithm>

#include <string>
#include <string_view>

#include "../support/vortex_abi_fixture.hpp"
#include "common/xanadu/vlace/compiler.hpp"
#include "common/xanadu/vlace/parser.hpp"
#include "common/xanadu/vlace/prelude.hpp"
#include "common/xanadu/vortex/module_link.hpp"
#include "common/xanadu/vortex/module_loader.hpp"
#include "common/xanadu/vql/compiler.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"

namespace xanadu::vlace {
namespace {

namespace abi = zigzag::vortex::abi;

struct Vlace {
  zigzag::ArenaManifold arena;
  zigzag::vortex::VortexCore core{arena};
  zigzag::vortex::VortexVM vm{core};
  Compiler compiler{core, vm};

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

  std::expected<zigzag::CellRef, EvalError>
  publish(const std::string_view source, const std::string &path) {
    Parser parser(source);
    const auto prog = parser.parseProgram();
    EXPECT_TRUE(prog);
    return compiler.publishModule(*prog, path, "1");
  }
};

TEST(VlaceModuleTest, ThePreludeIsADependencyAProgramImports) {
  Vlace f;
  EXPECT_FALSE(abi::findModuleByPath(f.core, "std:fun"));
  EXPECT_EQ(f.run("import \"std:fun\";\nmap (fn x => x * x) [1, 2, 3]"),
            "[1, 4, 9]");
  const auto installed = abi::findModuleByPath(f.core, "std:fun");
  ASSERT_TRUE(installed);
  // A second import finds the same generation; nothing is built again.
  EXPECT_EQ(f.run("import \"std:fun\";\ntake 3 (repeat 7)"), "[7, 7, 7]");
  EXPECT_EQ(abi::findModuleByPath(f.core, "std:fun"), installed);
  const auto again = f.compiler.installPrelude();
  ASSERT_TRUE(again);
  EXPECT_EQ(*again, *installed);
}

TEST(VlaceModuleTest, WithoutAnImportThePreludeIsNotInScope) {
  Vlace f;
  EXPECT_TRUE(f.run("length [1, 2]").starts_with("ERR:UnboundIdentifier"));
}

TEST(VlaceModuleTest, ASelectiveImportBindsOnlyItsNames) {
  Vlace f;
  EXPECT_EQ(f.run("import \"std:fun\" (length);\nlength [1, 2, 3]"), "3");
  EXPECT_TRUE(f.run("import \"std:fun\" (length);\nreverse [1, 2]")
                  .starts_with("ERR:UnboundIdentifier"));
  const auto missing = f.run("import \"std:fun\" (nosuch);\n1");
  EXPECT_TRUE(missing.starts_with("ERR:UnboundIdentifier")) << missing;
  EXPECT_NE(missing.find("exports no nosuch"), std::string::npos) << missing;
}

TEST(VlaceModuleTest, AnAliasedImportBindsQualifiedNames) {
  Vlace f;
  EXPECT_EQ(f.run("import \"std:fun\" as F;\nF.length [4, 5]"), "2");
  EXPECT_TRUE(f.run("import \"std:fun\" as F;\nlength [4, 5]")
                  .starts_with("ERR:UnboundIdentifier"));
}

TEST(VlaceModuleTest, AnUnknownModuleIsRefusedByPath) {
  Vlace f;
  const auto refused = f.run("import \"lib:absent\";\n1");
  EXPECT_TRUE(refused.starts_with("ERR:UnknownModule")) << refused;
  EXPECT_NE(refused.find("lib:absent"), std::string::npos) << refused;
}

TEST(VlaceModuleTest, AUserModuleExportsFunctionsAndConstructors) {
  Vlace f;
  const auto published = f.publish("data Shape = Circle Int | Square Int;\n"
                                   "area s = case s of\n"
                                   "  Circle r => 3 * r * r ;\n"
                                   "  Square w => w * w ;\n",
                                   "lib:shapes");
  ASSERT_TRUE(published) << published.error().detail;
  EXPECT_EQ(f.run("import \"lib:shapes\";\narea (Square 4)"), "16");
  EXPECT_EQ(f.run("import \"lib:shapes\" (area, Circle);\narea (Circle 2)"),
            "12");
}

// A lazy value is exported as Data of its template thunk, with the template
// as its vlace.value payload; the module's own code reads it through the
// instance's own cell (LinkedValue with the instance flag), so no code
// forces the template.
TEST(VlaceModuleTest, AModuleExportsALazyValueAsATemplate) {
  Vlace f;
  const auto built = f.publish(
      "xs = [1, 2, 3];\nfirst = case xs of (h : t) => h ;\n", "lib:values");
  ASSERT_TRUE(built) << built.error().detail;
  const auto dims = abi::findModuleDimensions(f.core);
  ASSERT_TRUE(dims);
  const auto info = abi::readModuleInfo(f.vm, *dims, *built);
  ASSERT_TRUE(info);
  ASSERT_EQ(info->exports.size(), 2U);
  for (const auto &exported : info->exports) {
    EXPECT_EQ(exported.kind, abi::SymbolKind::Data);
    EXPECT_TRUE(std::ranges::any_of(exported.payloads, [](const auto &payload) {
      return payload.namespaceId == "vlace.value";
    }));
  }
  const auto sites = abi::valueSitesOf(f.core, *dims, *built);
  ASSERT_EQ(sites.size(), 1U);
  EXPECT_EQ(sites.front().flags, zigzag::vortex::kLinkedValueInstance);
}

// An importing module builds: it reads each imported value through a
// LinkedValue whose binding the loader resolves, so its closure holds none of
// the dependency's cells, and it requires ext.linked-calls.
TEST(VlaceModuleTest, AnImportingModuleLinksTheValuesItUses) {
  Vlace f;
  const auto built =
      f.publish("import \"std:fun\";\ntwice xs = map (fn x => x * 2) xs;\n",
                "lib:importer");
  ASSERT_TRUE(built) << built.error().detail;
  const auto dims = abi::findModuleDimensions(f.core);
  ASSERT_TRUE(dims);
  const auto sites = abi::valueSitesOf(f.core, *dims, *built);
  ASSERT_EQ(sites.size(), 1U);
  EXPECT_EQ(sites.front().payload, "vlace.value");
  const auto site = abi::readLinkSite(f.core, *dims, sites.front().target);
  ASSERT_TRUE(site) << site.error().message;
  EXPECT_EQ(site->key, abi::ExportKey{"map"});
  const auto info = abi::readModuleInfo(f.vm, *dims, *built);
  ASSERT_TRUE(info);
  EXPECT_TRUE(std::ranges::any_of(info->extensions, [](const auto &e) {
    return e.id == "ext.linked-calls";
  }));
}

// Another frontend's code is called as a function of its arity (OAF-23); a
// VQL def that takes no argument has nothing to apply, so an import of it is
// refused by name, whole-module or selective.
TEST(VlaceModuleTest, AnImportRefusesCodeThatTakesNoArgument) {
  Vlace f;
  vql::VQLCompiler vql(f.core, f.vm);
  vql::CompilationOptions options;
  options.module = vql::CompilationOptions::ModuleBuild{
      .path = "lib:vqlgen", .version = "1", .definitions = {"seven"}};
  auto compiled = vql.compile("def seven() := 7; seven()", options);
  ASSERT_TRUE(compiled.success) << compiled.errorMessage;
  ASSERT_TRUE(compiled.module);
  const auto built = compiled.module->build();
  ASSERT_TRUE(built) << built.error().message;
  ASSERT_TRUE(abi::publishModule(f.core, built->module));

  for (const auto *source :
       {"import \"lib:vqlgen\";\n1", "import \"lib:vqlgen\" (seven);\n1"}) {
    SCOPED_TRACE(source);
    const auto refused = f.run(source);
    EXPECT_TRUE(refused.starts_with("ERR:NotExportable")) << refused;
    EXPECT_NE(refused.find("seven"), std::string::npos) << refused;
    EXPECT_NE(refused.find("at least 1"), std::string::npos) << refused;
  }
}

TEST(VlaceModuleTest, ThePreludeHasOneModuleIdOnEveryCore) {
  Vlace first;
  Vlace second;
  // A compiler that has lowered other code first still builds the same
  // module: the prelude is lowered afresh.
  EXPECT_EQ(second.run("1 + 2"), "3");
  const auto a = first.compiler.installPrelude();
  const auto b = second.compiler.installPrelude();
  ASSERT_TRUE(a && b);
  const auto dimsA = abi::findModuleDimensions(first.core);
  const auto dimsB = abi::findModuleDimensions(second.core);
  ASSERT_TRUE(dimsA && dimsB);
  const auto idA = abi::recordedModuleId(first.core, *dimsA, *a);
  const auto idB = abi::recordedModuleId(second.core, *dimsB, *b);
  ASSERT_TRUE(idA && idB);
  EXPECT_EQ(*idA, *idB);
}

// The prelude's closure holds its own code and the kernel frames it calls,
// and nothing of the compiling core, so it finishes into a context's arena.
TEST(VlaceModuleTest, ThePreludeModuleFinishesIntoAContext) {
  Vlace f;
  Parser parser(kPrelude);
  const auto prog = parser.parseProgram();
  ASSERT_TRUE(prog);
  auto module = f.compiler.moduleOf(*prog, "std:fun", "prelude/1");
  ASSERT_TRUE(module) << module.error().detail;
  test_support::AbiFixture context;
  // The prelude's foldl, drop and find recurse through a tail call
  // (ext.tail-call, design §8.8); a runtime that would link it enables the
  // extension, as core §7.11 and the extension design require by name.
  context.runtime->enableExtension("ext.tail-call");
  context.runtime->enableExtension("ext.lazy");
  const auto made = module->finish(*context.context, {});
  ASSERT_TRUE(made) << made.error().message;
  const auto info = context.context->inspect(*made);
  ASSERT_TRUE(info);
  EXPECT_FALSE(info->exports.empty());
  // A function is its callable form, a Generator carrying its lazy value
  // for a VLACE importer; a constructor is Data.
  for (const auto &exported : info->exports) {
    const bool value = std::ranges::any_of(
        exported.payloads, [](const abi::PayloadInfo &payload) {
          return payload.namespaceId == "vlace.value";
        });
    EXPECT_EQ(exported.kind,
              value ? abi::SymbolKind::Generator : abi::SymbolKind::Data);
  }
}

} // namespace
} // namespace xanadu::vlace
