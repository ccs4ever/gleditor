/**
 * @file vicon_import_test.cpp
 * @brief `import "path" (name, ...)` in Vicon (OAF-23 step 7): a Routine or
 *        Generator export of another module called like a procedure, whose
 *        answer the call generates item by item, through a LinkedCall in a
 *        module build.
 */
#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "../support/vortex_abi_fixture.hpp"
#include "common/xanadu/vicon/compiler.hpp"
#include "common/xanadu/vortex/module_abi.hpp"
#include "common/xanadu/vortex/module_builder.hpp"
#include "common/xanadu/vortex/module_link.hpp"
#include "common/xanadu/vortex/module_runtime.hpp"
#include "common/xanadu/vql/compiler.hpp"
#include "common/xanadu/vql/contract_executor.hpp"

namespace xanadu::vicon {
namespace {

namespace abi = zigzag::vortex::abi;
using test_support::AbiFixture;

const abi::ContextBase kVqlBase{.manifold = nullptr,
                                .reader   = nullptr,
                                .setup    = vql::installContractExecutor};

constexpr std::string_view kGeo =
    "def pure add($a: Int, $b: Int): Int := $a + $b; "
    "def pure inc($a: Int): Int := $a + 1; ##";

struct Imports : AbiFixture {
  Imports() : AbiFixture({}, &kVqlBase) {
    runtime->enableExtension(
        std::string{zigzag::vortex::kLinkedCallsExtension});
  }

  /// Made once lib:geo is published, and dropped once lib:vicon is: a
  /// publish may reuse cells a VM made before it, so the compiler's VM lives
  /// only while it compiles.
  std::optional<Compiler> compiler;
  std::optional<abi::ModuleSetHandle> set;
  std::optional<abi::InstanceHandle> instance;
  CompiledProgram program{};

  /// Publishes lib:geo, a VQL module exporting add and inc, and returns its id.
  abi::ModuleId geo() {
    vql::CompilationOptions options;
    options.module = vql::CompilationOptions::ModuleBuild{
        .path = "lib:geo", .version = "1", .definitions = {"add", "inc"}};
    vql::VQLCompiler vql(core, vm);
    auto compiled = vql.compile(std::string{kGeo}, options);
    EXPECT_TRUE(compiled.success) << compiled.errorMessage;
    const auto id = publish(*compiled.module).first;
    compiler.emplace(core);
    return id;
  }

  std::pair<abi::ModuleId, abi::ModuleSetHandle>
  publish(abi::ModuleBuilder &module) {
    auto made = module.finish(*context, {});
    EXPECT_TRUE(made) << made.error().message;
    const auto info = context->inspect(*made);
    EXPECT_TRUE(info);
    auto done = context->publish(std::nullopt, std::array{*made}, {});
    EXPECT_TRUE(done) << done.error().message;
    std::ignore = context->release(*made);
    return {*info->id, done->set};
  }

  /// Compiles @p source as the module lib:vicon, publishes and instantiates
  /// it; the compile error's detail, or nothing.
  std::optional<std::string> vicon(const std::string_view source) {
    compiler->withExports();
    auto compiled = compiler->compileSource(source);
    if (!compiled) return compiled.error().detail;
    program     = *compiled;
    auto module = compiler->moduleOf(program, "lib:vicon", "1");
    if (!module) return module.error().message;
    const auto [id, published] = publish(*module);
    set.emplace(published);
    // The compiler's VM took the core's write guard; the context's VM runs
    // the module, so it takes the guard back.
    compiler.reset();
    vm.installWriteGuard();
    auto made = context->instantiate(*set, id, {});
    if (!made) return made.error().message;
    instance.emplace(*made);
    return std::nullopt;
  }

  std::int64_t intOf(const abi::OwnedValue &value) {
    const abi::Value &v = value.view();
    if (const auto *i = std::get_if<std::int64_t>(&v)) return *i;
    if (const auto *ref = std::get_if<abi::Reference>(&v)) {
      auto read = context->read(ref->target);
      if (read)
        if (const auto *i = std::get_if<std::int64_t>(&read->view())) return *i;
    }
    return -1;
  }

  /// The items export @p name of lib:vicon generates for @p args.
  std::vector<std::int64_t> drain(const std::string &name,
                                  const std::vector<abi::Value> &args = {}) {
    auto symbol = context->resolve(*set, "lib:vicon", abi::ExportKey{name});
    EXPECT_TRUE(symbol) << symbol.error().message;
    auto callee = context->bind(*symbol, *instance);
    std::ignore = context->release(*symbol);
    EXPECT_TRUE(callee) << callee.error().message;
    auto scope      = context->beginScope({});
    const auto done = context->invoke(*scope, {.callee       = *callee,
                                               .positional   = args,
                                               .named        = {},
                                               .budget       = {},
                                               .cancellation = {}});
    std::vector<std::int64_t> items;
    const auto *yielded = std::get_if<abi::Yielded>(&done.outcome);
    EXPECT_NE(yielded, nullptr)
        << (std::holds_alternative<abi::Failed>(done.outcome)
                ? std::get<abi::Failed>(done.outcome).fault.message
                : "the call did not yield");
    if (yielded == nullptr) return items;
    while (items.size() < 50) {
      const auto pulled = context->pull(yielded->stream, {});
      const auto *item  = std::get_if<abi::Item>(&pulled.outcome);
      if (item == nullptr) {
        EXPECT_TRUE(std::holds_alternative<abi::End>(pulled.outcome))
            << std::get<abi::Failed>(pulled.outcome).fault.message;
        break;
      }
      items.push_back(intOf(item->values.at(0)));
    }
    EXPECT_TRUE(context->close(yielded->stream, abi::CloseMode::Abandon));
    EXPECT_TRUE(scope->end(abi::ScopeEnd::Rollback));
    return items;
  }
};

TEST(ViconImportTest, AnImportedDefIsCalledLikeAProcedure) {
  Imports f;
  f.geo();
  ASSERT_EQ(f.vicon("import \"lib:geo\" (add, inc)\nadd(40, 2) | inc(9)"),
            std::nullopt);
  EXPECT_EQ(f.drain("main"), (std::vector<std::int64_t>{42, 10}));
}

TEST(ViconImportTest, AGeneratorArgumentDrivesTheCallOncePerResult) {
  Imports f;
  f.geo();
  ASSERT_EQ(f.vicon("import \"lib:geo\" (add)\nadd(1 to 3, 10)"), std::nullopt);
  EXPECT_EQ(f.drain("main"), (std::vector<std::int64_t>{11, 12, 13}));
}

TEST(ViconImportTest, AProcedureCallsTheImportWithItsParameter) {
  Imports f;
  f.geo();
  ASSERT_EQ(f.vicon("import \"lib:geo\" (inc)\n"
                    "procedure twice(n) inc(inc(n)) end\n"
                    "twice(1)"),
            std::nullopt);
  EXPECT_EQ(f.drain("twice", {abi::Value{std::int64_t{40}}}),
            (std::vector<std::int64_t>{42}));
}

TEST(ViconImportTest, AModuleBuildLinksEachCallToTheImportedModule) {
  Imports f;
  const auto geo = f.geo();
  ASSERT_EQ(f.vicon("import \"lib:geo\" (add, inc)\ninc(add(1, 2)) | inc(5)"),
            std::nullopt);
  ASSERT_EQ(f.program.links.size(), 3U);
  for (const auto &site : f.program.links) EXPECT_EQ(site.id, geo);
  const auto dims   = abi::findModuleDimensions(f.core);
  const auto module = abi::findModuleByPath(f.core, "lib:vicon");
  ASSERT_TRUE(dims && module);
  std::vector<std::string> keys;
  for (const auto binding : abi::linkSitesOf(f.core, *dims, *module)) {
    const auto site = abi::readLinkSite(f.core, *dims, binding);
    ASSERT_TRUE(site) << site.error().message;
    EXPECT_EQ(site->target, geo);
    keys.push_back(std::get<std::string>(site->key));
  }
  std::ranges::sort(keys);
  EXPECT_EQ(keys, (std::vector<std::string>{"add", "inc", "inc"}));
  EXPECT_EQ(f.drain("main"), (std::vector<std::int64_t>{4, 6}));
}

TEST(ViconImportTest, AnUnknownNameIsRefusedByName) {
  Imports f;
  f.geo();
  const auto refused = f.vicon("import \"lib:geo\" (mul)\nmul(1, 2)");
  ASSERT_TRUE(refused);
  EXPECT_NE(refused->find("mul"), std::string::npos) << *refused;
}

TEST(ViconImportTest, ANameThatClashesWithAProcedureIsRefused) {
  Imports f;
  f.geo();
  const auto refused =
      f.vicon("import \"lib:geo\" (inc)\nprocedure inc(n) n end\ninc(1)");
  ASSERT_TRUE(refused);
  EXPECT_NE(refused->find("clashes"), std::string::npos) << *refused;
}

TEST(ViconImportTest, AWrongArityIsRefused) {
  Imports f;
  f.geo();
  const auto refused = f.vicon("import \"lib:geo\" (add)\nadd(1)");
  ASSERT_TRUE(refused);
  EXPECT_NE(refused->find("takes 2 arguments"), std::string::npos) << *refused;
}

TEST(ViconImportTest, ImportIsOnlyATopLevelDeclaration) {
  Imports f;
  f.geo();
  const auto refused =
      f.vicon("procedure p() import \"lib:geo\" (inc) end\np()");
  ASSERT_TRUE(refused);
  EXPECT_NE(refused->find("top level"), std::string::npos) << *refused;
}

} // namespace
} // namespace xanadu::vicon
