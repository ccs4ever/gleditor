/**
 * @file vagent_import_test.cpp
 * @brief `import lib:geo (add, inc)` in VAgent (OAF-23 step 7): beyond the
 *        std: catalogs, an import names a module's Routine or Generator
 *        exports, which the checker types as Int functions and a body calls
 *        through a LinkedCall on the module's dependency binding, so the
 *        call reaches the callee's instance and obeys revocation.
 */
#include <gtest/gtest.h>

#include <array>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "../support/vortex_abi_fixture.hpp"
#include "common/xanadu/identity/standard_crypto_engine.hpp"
#include "common/xanadu/vagent/decls.hpp"
#include "common/xanadu/vagent/frontend.hpp"
#include "common/xanadu/vagent/module.hpp"
#include "common/xanadu/vortex/module_abi.hpp"
#include "common/xanadu/vortex/module_builder.hpp"
#include "common/xanadu/vortex/module_link.hpp"
#include "common/xanadu/vortex/module_revocation.hpp"
#include "common/xanadu/vortex/module_runtime.hpp"
#include "common/xanadu/vql/compiler.hpp"
#include "common/xanadu/vql/contract_executor.hpp"

namespace xanadu::vagent {
namespace {

namespace abi = zigzag::vortex::abi;
using test_support::AbiFixture;

const abi::ContextBase kVqlBase{.manifold = nullptr,
                                .reader   = nullptr,
                                .setup    = vql::installContractExecutor};

constexpr std::string_view kGeo =
    "def pure add($a: Int, $b: Int): Int := $a + $b; "
    "def pure inc($a: Int): Int := $a + 1; ##";

constexpr std::string_view kSums = R"(module lib:agent
import lib:geo (add, inc)
event Boot
agent A {
  def sum3(a: Int, b: Int, c: Int): Int { add(add(a, b), c) }
  def next(x: Int): Int { inc(x) }
  on Boot { }
}
)";

struct Imports : AbiFixture {
  Imports() : AbiFixture({}, &kVqlBase) {
    runtime->enableExtension(
        std::string{zigzag::vortex::kLinkedCallsExtension});
    runtime->registerPayloadSchema(std::string{kDeclarationsPayload},
                                   kDeclarationsPayloadVersion);
  }

  /// The program lowers in a context of its own that holds lib:geo as well,
  /// and finishes into this one, as a package does.
  AbiFixture source{{}, &kVqlBase};
  abi::ModuleId geoId{};

  static abi::ModuleId publishGeo(AbiFixture &into) {
    vql::CompilationOptions options;
    options.module = vql::CompilationOptions::ModuleBuild{
        .path = "lib:geo", .version = "1", .definitions = {"add", "inc"}};
    vql::VQLCompiler vql(into.core, into.vm);
    auto compiled = vql.compile(std::string{kGeo}, options);
    if (!compiled.success) throw std::runtime_error(compiled.errorMessage);
    auto made = compiled.module->finish(*into.context, {});
    if (!made) throw std::runtime_error(made.error().message);
    const auto info = into.context->inspect(*made);
    if (!info || !info->id) throw std::runtime_error("lib:geo has no id");
    auto done = into.context->publish(std::nullopt, std::array{*made}, {});
    if (!done) throw std::runtime_error(done.error().message);
    std::ignore = into.context->release(*made);
    return *info->id;
  }

  void geo() {
    geoId = publishGeo(*this);
    EXPECT_EQ(publishGeo(source), geoId);
  }

  /// The first diagnostic of compiling and lowering @p program in the source
  /// context, or nothing when it lowers.
  std::string refusal(const std::string_view program, bool resolver = true) {
    const auto imports = moduleImports(source.vm);
    auto artifacts =
        compileArtifacts(program, {}, resolver ? &imports : nullptr);
    if (!artifacts) return artifacts.error().front().detail;
    auto image = lowerProgram(artifacts->program, source.core, source.vm, {},
                              &artifacts->expansion, &artifacts->fragmentInfo);
    if (!image) return image.error().front().detail;
    return {};
  }

  struct Published {
    abi::ModuleSetHandle set;
    abi::InstanceHandle instance;
  };
  Published module(const std::string_view program = kSums) {
    const auto imports = moduleImports(source.vm);
    auto artifacts     = compileArtifacts(program, {}, &imports);
    if (!artifacts) throw std::runtime_error(artifacts.error().front().detail);
    auto image = lowerProgram(artifacts->program, source.core, source.vm, {},
                              &artifacts->expansion, &artifacts->fragmentInfo);
    if (!image) throw std::runtime_error(image.error().front().detail);
    auto builder = agentModule(source.core, *image);
    if (!builder) throw std::runtime_error(builder.error().message);
    auto made = builder->finish(*context, {});
    if (!made) throw std::runtime_error(made.error().message);
    const auto info = context->inspect(*made);
    if (!info || !info->id) throw std::runtime_error("no module id");
    auto done = context->publish(std::nullopt, std::array{*made}, {});
    if (!done) throw std::runtime_error(done.error().message);
    std::ignore = context->release(*made);
    auto inst   = context->instantiate(done->set, *info->id, {});
    if (!inst) throw std::runtime_error(inst.error().message);
    return {done->set, *inst};
  }

  /// The Int the def @p name of lib:agent returns for @p args, or the
  /// fault's message.
  std::variant<std::int64_t, std::string>
  call(const Published &m, const std::string &name,
       const std::vector<abi::Value> &args) {
    auto symbol = context->resolve(m.set, "lib:agent", abi::ExportKey{name});
    if (!symbol) return symbol.error().message;
    auto callee = context->bind(*symbol, m.instance);
    std::ignore = context->release(*symbol);
    if (!callee) return callee.error().message;
    auto scope      = context->beginScope({});
    const auto done = context->invoke(*scope, {.callee       = *callee,
                                               .positional   = args,
                                               .named        = {},
                                               .budget       = {},
                                               .cancellation = {}});
    std::variant<std::int64_t, std::string> out{std::string{"no value"}};
    if (const auto *failed = std::get_if<abi::Failed>(&done.outcome))
      out = failed->fault.message;
    else if (const auto *returned = std::get_if<abi::Returned>(&done.outcome);
             returned != nullptr && !returned->values.empty())
      if (const auto *i =
              std::get_if<std::int64_t>(&returned->values.front().view()))
        out = *i;
    EXPECT_TRUE(scope->end(abi::ScopeEnd::Rollback));
    return out;
  }
};

using Answer = std::variant<std::int64_t, std::string>;

TEST(VagentImportTest, ADefCallsAnImportedExportThroughItsBinding) {
  Imports f;
  f.geo();
  const auto m = f.module();
  EXPECT_EQ(
      f.call(m, "sum3", {std::int64_t{1}, std::int64_t{2}, std::int64_t{3}}),
      Answer{std::int64_t{6}});
  EXPECT_EQ(f.call(m, "next", {std::int64_t{41}}), Answer{std::int64_t{42}});
}

TEST(VagentImportTest, TheDependencyBindsEachCalledExport) {
  Imports f;
  f.geo();
  std::ignore       = f.module();
  const auto dims   = abi::findModuleDimensions(f.core);
  const auto module = abi::findModuleByPath(f.core, "lib:agent");
  ASSERT_TRUE(dims && module);
  std::vector<std::string> keys;
  for (const auto row : abi::bindingRowsOf(f.core, *dims, *module)) {
    const auto site = abi::readLinkSite(f.core, *dims, row);
    ASSERT_TRUE(site) << site.error().message;
    EXPECT_EQ(site->target, f.geoId);
    keys.push_back(std::get<std::string>(site->key));
  }
  EXPECT_EQ(keys, (std::vector<std::string>{"add", "inc"}));
  // One call site each, in the frame that checks the export's signature; the
  // program calls add twice.
  EXPECT_EQ(abi::linkSitesOf(f.core, *dims, *module).size(), 2U);
}

TEST(VagentImportTest, ARevokedImportRefusesTheCall) {
  Imports f;
  f.geo();
  auto key = identity::StandardCryptoEngine::generate();
  ASSERT_TRUE(key);
  auto list =
      std::make_shared<abi::RevocationList>(std::vector{key->publicKey()});
  f.runtime->setRevocations(list);
  const auto m    = f.module();
  auto revocation = abi::signRevocation(
      *key, {.id           = f.geoId,
             .reason       = abi::ModuleRevocationReason::Vulnerable,
             .supersededBy = std::nullopt,
             .sequence     = 1,
             .signer       = {},
             .signature    = {}});
  ASSERT_TRUE(revocation) << revocation.error().message;
  ASSERT_TRUE(list->add(*revocation));
  const auto out = f.call(m, "next", {std::int64_t{1}});
  ASSERT_TRUE(std::holds_alternative<std::string>(out));
  EXPECT_NE(std::get<std::string>(out).find("revoked"), std::string::npos)
      << std::get<std::string>(out);
}

TEST(VagentImportTest, WithoutAResolverAModuleImportIsRefused) {
  Imports f;
  f.geo();
  const auto why = f.refusal(kSums, false);
  EXPECT_NE(why.find("module loading is not available"), std::string::npos)
      << why;
}

TEST(VagentImportTest, AnUnknownExportIsRefusedByName) {
  Imports f;
  f.geo();
  const auto why = f.refusal("module lib:agent\nimport lib:geo (mul)\n"
                             "event Boot\nagent A { on Boot { } }\n");
  EXPECT_NE(why.find("mul"), std::string::npos) << why;
}

TEST(VagentImportTest, AnImportMustListItsNames) {
  Imports f;
  f.geo();
  const auto why = f.refusal("module lib:agent\nimport lib:geo\n"
                             "event Boot\nagent A { on Boot { } }\n");
  EXPECT_NE(why.find("must list"), std::string::npos) << why;
}

TEST(VagentImportTest, AnImportThatClashesWithADeclarationIsRefused) {
  Imports f;
  f.geo();
  const auto why = f.refusal("module lib:agent\nimport lib:geo (inc)\n"
                             "event inc\nevent Boot\n"
                             "agent A { on Boot { } }\n");
  EXPECT_NE(why.find("clashes"), std::string::npos) << why;
}

TEST(VagentImportTest, AnImportedCallTakesItsArity) {
  Imports f;
  f.geo();
  const auto why = f.refusal(
      "module lib:agent\nimport lib:geo (inc)\nevent Boot\n"
      "agent A {\n  def two(x: Int): Int { inc(x, x) }\n  on Boot { }\n}\n");
  EXPECT_NE(why.find("wrong number of call arguments"), std::string::npos)
      << why;
}

} // namespace
} // namespace xanadu::vagent
