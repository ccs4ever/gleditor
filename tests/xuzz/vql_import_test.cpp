/**
 * @file vql_import_test.cpp
 * @brief VQL `import "path" (names);` (OAF-23 step 2): an imported export is
 *        called like a def, by position or by UFCS, directly in a plain
 *        compile and through a LinkedCall in a module build; the refusals for
 *        a clash with a def, an unknown module or name, and a wrong arity.
 */
#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <variant>
#include <vector>

#include "../support/vortex_abi_fixture.hpp"
#include "common/xanadu/vortex/module_abi.hpp"
#include "common/xanadu/vortex/module_builder.hpp"
#include "common/xanadu/vortex/module_link.hpp"
#include "common/xanadu/vortex/module_loader.hpp"
#include "common/xanadu/vortex/module_runtime.hpp"
#include "common/xanadu/vortex/opcode_table.hpp"
#include "common/xanadu/vql/compiler.hpp"
#include "common/xanadu/vql/contract_executor.hpp"

namespace xanadu::vql {
namespace {

namespace abi = zigzag::vortex::abi;
using test_support::AbiFixture;
using zigzag::CellRef;
using zigzag::DimVector;
using zigzag::vortex::OpcodeKind;

[[nodiscard]] CompilationOptions exporting(std::string path,
                                           std::vector<std::string> defs,
                                           const bool entry = false) {
  CompilationOptions options;
  options.module =
      CompilationOptions::ModuleBuild{.path        = std::move(path),
                                      .version     = "1",
                                      .definitions = std::move(defs),
                                      .entry       = entry};
  return options;
}

const abi::ContextBase kVqlBase{
    .manifold = nullptr, .reader = nullptr, .setup = installContractExecutor};

constexpr std::string_view kGeo =
    "def pure add($a: Int, $b: Int): Int := $a + $b; "
    "def pure tagof($c) := $c/+d.tag; ##";

struct Imports : AbiFixture {
  Imports() : AbiFixture({}, &kVqlBase) {
    runtime->enableExtension(
        std::string{zigzag::vortex::kLinkedCallsExtension});
  }

  struct Published {
    abi::ModuleSetHandle set;
    abi::InstanceHandle instance;
    abi::ModuleId id;
  };

  Published publish(const std::string &source,
                    const CompilationOptions &options) {
    VQLCompiler compiler(core, vm);
    auto compiled = compiler.compile(source, options);
    EXPECT_TRUE(compiled.success) << compiled.errorMessage;
    EXPECT_TRUE(compiled.module);
    auto made = compiled.module->finish(*context, {});
    EXPECT_TRUE(made) << made.error().message;
    const auto info = context->inspect(*made);
    EXPECT_TRUE(info);
    auto done = context->publish(std::nullopt, std::array{*made}, {});
    EXPECT_TRUE(done) << done.error().message;
    std::ignore   = context->release(*made);
    auto instance = context->instantiate(done->set, *info->id, {});
    EXPECT_TRUE(instance) << instance.error().message;
    return {done->set, *instance, *info->id};
  }

  Published geo() {
    return publish(std::string{kGeo}, exporting("lib:geo", {"add", "tagof"}));
  }

  CompilationResult compile(const std::string &source) {
    VQLCompiler compiler(core, vm);
    last = compiler.compile(source, {});
    return last;
  }

  /// Compiles @p source as a plain query and runs it on the context's VM.
  std::optional<std::vector<CellRef>> run(const std::string &source) {
    const auto program = compile(source);
    EXPECT_TRUE(program.success) << program.errorMessage;
    if (!program.success || !program.cursor) return std::nullopt;
    const auto execution = vm.run(*program.cursor, 200'000);
    EXPECT_TRUE(execution.success) << execution.errorMessage;
    std::vector<CellRef> values;
    for (const CellRef slot : program.resultSlots) {
      const auto results = vm.resultCells(slot);
      values.insert(values.end(), results.begin(), results.end());
    }
    vm.abortScopedChoices(*program.cursor);
    vm.setCursorOpcode(*program.cursor, std::nullopt);
    if (!execution.success) return std::nullopt;
    return values;
  }

  std::size_t count(const OpcodeKind kind) const {
    std::size_t n = 0;
    for (const CellRef op : last.generatedOpcodes)
      if (vm.getOpcodeKind(op) == kind) ++n;
    return n;
  }

  std::optional<std::int64_t> intOf(const abi::OwnedValue &value) {
    const auto *ref = std::get_if<abi::Reference>(&value.view());
    if (ref == nullptr) return std::nullopt;
    auto read = context->read(ref->target);
    if (!read) return std::nullopt;
    if (const auto *i = std::get_if<std::int64_t>(&read->view())) return *i;
    return std::nullopt;
  }

  std::vector<std::int64_t> items(const abi::Invocation &done) {
    const auto *yielded = std::get_if<abi::Yielded>(&done.outcome);
    if (yielded == nullptr) {
      const auto *failed = std::get_if<abi::Failed>(&done.outcome);
      ADD_FAILURE() << "the call did not yield: "
                    << (failed ? failed->fault.message : "no fault");
      return {};
    }
    std::vector<std::int64_t> out;
    for (;;) {
      const auto pulled = context->pull(yielded->stream, {});
      const auto *item  = std::get_if<abi::Item>(&pulled.outcome);
      if (item == nullptr) break;
      out.push_back(intOf(item->values.at(0)).value_or(-1));
    }
    EXPECT_TRUE(context->close(yielded->stream, abi::CloseMode::Commit));
    return out;
  }

  std::vector<std::int64_t> runMain(const Published &module,
                                    const std::string &path) {
    auto set = context->moduleSet();
    EXPECT_TRUE(set);
    auto symbol = context->resolve(*set, path, abi::ExportKey{"main"});
    EXPECT_TRUE(symbol) << symbol.error().message;
    if (!symbol) return {};
    auto scope = context->beginScope({});
    EXPECT_TRUE(scope);
    return items(context->run(*scope, {.entry        = *symbol,
                                       .instance     = module.instance,
                                       .budget       = {},
                                       .cancellation = {}}));
  }

  CompilationResult last;
};

// -- plain compiles -----------------------------------------------------------

TEST(VQLImportTest, AnImportedDefIsCalledLikeADef) {
  Imports f;
  f.geo();
  const auto values = f.run("import \"lib:geo\" (add); add(20, 22)");
  ASSERT_TRUE(values);
  ASSERT_EQ(values->size(), 1U);
  EXPECT_EQ(f.arena.asInt64(values->front()), std::optional<std::int64_t>{42});
  // A plain compile calls the callee on the same core, with no link.
  EXPECT_EQ(f.count(OpcodeKind::LinkedCall), 0U);
  EXPECT_GT(f.count(OpcodeKind::ApplyClosure), 0U);
}

TEST(VQLImportTest, AnImportedCallNestsInsideAnExpression) {
  Imports f;
  f.geo();
  const auto values =
      f.run("import \"lib:geo\" (add); add(add(1, 2), add(3, 4))");
  ASSERT_TRUE(values);
  ASSERT_EQ(values->size(), 1U);
  EXPECT_EQ(f.arena.asInt64(values->front()), std::optional<std::int64_t>{10});
}

TEST(VQLImportTest, APathStepPassesItsContextAsTheFirstArgument) {
  Imports f;
  f.geo();
  const auto dItems  = f.core.resolveDimension("d.items");
  const auto dTag    = f.core.resolveDimension("d.tag");
  const CellRef item = f.arena.makeCell("Book");
  const CellRef tag  = f.arena.makeCell("SciFi");
  ASSERT_TRUE(f.arena.link(f.core.home(), dItems, DimVector::POS, item));
  ASSERT_TRUE(f.arena.link(item, dTag, DimVector::POS, tag));
  const auto values = f.run("import \"lib:geo\" (tagof); ##/+d.items/tagof()");
  ASSERT_TRUE(values);
  ASSERT_EQ(values->size(), 1U);
  EXPECT_EQ(values->front(), tag);
}

TEST(VQLImportTest, ANameThatClashesWithADefIsRefused) {
  Imports f;
  f.geo();
  const auto program = f.compile(
      "import \"lib:geo\" (add); def pure add($a: Int): Int := $a; add(1)");
  EXPECT_FALSE(program.success);
  EXPECT_NE(program.errorMessage.find("add"), std::string::npos)
      << program.errorMessage;
}

TEST(VQLImportTest, AnUnknownModuleOrNameIsRefusedByName) {
  Imports f;
  f.geo();
  const auto module = f.compile("import \"lib:nowhere\" (add); 1");
  EXPECT_FALSE(module.success);
  EXPECT_NE(module.errorMessage.find("lib:nowhere"), std::string::npos)
      << module.errorMessage;
  const auto name = f.compile("import \"lib:geo\" (nope); 1");
  EXPECT_FALSE(name.success);
  EXPECT_NE(name.errorMessage.find("nope"), std::string::npos)
      << name.errorMessage;
}

TEST(VQLImportTest, AWrongArityIsRefusedAtCompile) {
  Imports f;
  f.geo();
  const auto many = f.compile("import \"lib:geo\" (add); add(1, 2, 3)");
  EXPECT_FALSE(many.success);
  const auto few = f.compile("import \"lib:geo\" (add); add(1)");
  EXPECT_FALSE(few.success);
}

TEST(VQLImportTest, ImportIsAReservedWord) {
  Imports f;
  const auto program = f.compile("import 1");
  EXPECT_FALSE(program.success);
}

// -- module builds ------------------------------------------------------------

TEST(VQLImportTest, AModuleQueryCallsItsImportThroughALinkedCall) {
  Imports f;
  const auto geo = f.geo();
  const auto app = f.publish("import \"lib:geo\" (add); add(20, 22)",
                             exporting("lib:app", {}, true));
  EXPECT_EQ(f.runMain(app, "lib:app"), std::vector<std::int64_t>{42});

  // Every link site (the call and its no-context branch at the root) names
  // lib:geo's id and the export it binds.
  const auto dims = abi::findModuleDimensions(f.core);
  ASSERT_TRUE(dims);
  const auto cell = abi::findModuleById(f.core, *dims, app.id);
  ASSERT_TRUE(cell);
  const auto sites = abi::linkSitesOf(f.core, *dims, *cell);
  ASSERT_FALSE(sites.empty());
  for (const CellRef row : sites) {
    const auto site = abi::readLinkSite(f.core, *dims, row);
    ASSERT_TRUE(site) << site.error().message;
    EXPECT_EQ(site->target, geo.id);
    EXPECT_EQ(site->key, abi::ExportKey{"add"});
    EXPECT_EQ(site->callerPath, "lib:app");
  }
}

TEST(VQLImportTest, AnExportedDefCallsAnImportAcrossModules) {
  Imports f;
  f.geo();
  const auto app = f.publish("import \"lib:geo\" (add); "
                             "def pure twice($n: Int): Int := add($n, $n); ##",
                             exporting("lib:app", {"twice"}));
  auto symbol = f.context->resolve(app.set, "lib:app", abi::ExportKey{"twice"});
  ASSERT_TRUE(symbol) << symbol.error().message;
  auto callee = f.context->bind(*symbol, app.instance);
  ASSERT_TRUE(callee) << callee.error().message;
  auto scope = f.context->beginScope({});
  ASSERT_TRUE(scope);
  const std::vector<abi::Value> positional{std::int64_t{21}};
  const auto done = f.context->invoke(*scope, {.callee       = *callee,
                                               .positional   = positional,
                                               .named        = {},
                                               .budget       = {},
                                               .cancellation = {}});
  EXPECT_EQ(f.items(done), std::vector<std::int64_t>{42});
}

TEST(VQLImportTest, NestedCallsToOneExportEachHaveASite) {
  Imports f;
  f.geo();
  const auto one = f.publish("import \"lib:geo\" (add); add(1, 2)",
                             exporting("lib:one", {}, true));
  const auto two = f.publish("import \"lib:geo\" (add); add(add(1, 2), 3)",
                             exporting("lib:two", {}, true));
  EXPECT_EQ(f.runMain(two, "lib:two"), std::vector<std::int64_t>{6});
  const auto dims = abi::findModuleDimensions(f.core);
  ASSERT_TRUE(dims);
  const auto sitesOf = [&](const abi::ModuleId &id) {
    const auto cell = abi::findModuleById(f.core, *dims, id);
    EXPECT_TRUE(cell);
    return cell ? abi::linkSitesOf(f.core, *dims, *cell).size() : 0U;
  };
  // The inner call adds its own sites beside the outer call's.
  EXPECT_GT(sitesOf(two.id), sitesOf(one.id));
}

} // namespace
} // namespace xanadu::vql
