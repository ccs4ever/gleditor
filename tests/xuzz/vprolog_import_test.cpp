/**
 * @file vprolog_import_test.cpp
 * @brief `:- import("path", [name, ...]).` in Vprolog (OAF-23 step 7): a
 *        Routine or Generator export of n arguments is the predicate
 *        name/(n+1), whose last argument unifies with each item of the
 *        answer; in a local solve, and in a module whose dependency binding
 *        the query entry resolves, so the import obeys revocation.
 */
#include <gtest/gtest.h>

#include <array>
#include <memory>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "../support/vortex_abi_fixture.hpp"
#include "common/xanadu/identity/standard_crypto_engine.hpp"
#include "common/xanadu/vortex/logic_compile.hpp"
#include "common/xanadu/vortex/module_abi.hpp"
#include "common/xanadu/vortex/module_builder.hpp"
#include "common/xanadu/vortex/module_link.hpp"
#include "common/xanadu/vortex/module_revocation.hpp"
#include "common/xanadu/vortex/module_runtime.hpp"
#include "common/xanadu/vprolog/compiler.hpp"
#include "common/xanadu/vprolog/parser.hpp"
#include "common/xanadu/vql/compiler.hpp"
#include "common/xanadu/vql/contract_executor.hpp"

namespace xanadu::vprolog {
namespace {

namespace abi = zigzag::vortex::abi;
using test_support::AbiFixture;
using zigzag::vortex::logic::PredicateKey;

const abi::ContextBase kVqlBase{.manifold = nullptr,
                                .reader   = nullptr,
                                .setup    = vql::installContractExecutor};

constexpr std::string_view kGeo =
    "def pure add($a: Int, $b: Int): Int := $a + $b; "
    "def pure inc($a: Int): Int := $a + 1; ##";

constexpr std::string_view kSums = R"(
:- import("lib:geo", [add, inc]).
sum3(A, B, C, S) :- add(A, B, T), add(T, C, S).
next(X, Y) :- inc(X, Y).
)";

struct Imports : AbiFixture {
  Imports() : AbiFixture({}, &kVqlBase) {
    runtime->enableExtension(
        std::string{zigzag::vortex::kLinkedCallsExtension});
  }

  /// The program's own arena, a context of its own that holds lib:geo as
  /// well: a module compiled on the core it is published to shares that
  /// core's term tables, which a query then writes, so the program takes the
  /// road a package takes, compiled apart and finished into this context.
  AbiFixture source{{}, &kVqlBase};
  /// Made once lib:geo is published in the source context.
  std::optional<Compiler> compiler;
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

  /// Publishes lib:geo here and in the source context, one module id in both.
  void geo() {
    geoId = publishGeo(*this);
    EXPECT_EQ(publishGeo(source), geoId);
    compiler.emplace(source.core, source.vm);
    // A local solve runs lib:geo on the compiler's VM, which needs VQL's
    // contract executor as the context's VM has it.
    std::ignore = vql::installContractExecutor(compiler->vm());
  }

  void load(const std::string_view source) {
    Parser parser(source);
    compiler->compileProgram(parser.parseProgram());
  }

  /// The binding of @p variable in each solution of @p query, solved here.
  std::vector<std::string> solve(const std::string_view query,
                                 const std::string &variable) {
    auto compiled = compiler->compileQuery(query);
    std::vector<std::string> out;
    for (auto &solution : compiler->solve(compiled))
      out.push_back(solution.formatted[variable]);
    return out;
  }

  struct Published {
    abi::ModuleSetHandle set;
    abi::InstanceHandle instance;
  };
  Published module() {
    auto built = compiler->moduleOf("lib:sums", "1");
    if (!built) throw std::runtime_error(built.error().message);
    auto made = built->finish(*context, {});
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

  /// The rendered last argument of each solution of @p key over @p args in
  /// the published lib:sums, or the fault's message as the one entry.
  std::vector<std::string> query(const Published &m, const PredicateKey &key,
                                 std::span<const abi::QueryArgument> args) {
    auto predicate = context->resolve(m.set, "lib:sums", key);
    if (!predicate) return {"FAULT:" + predicate.error().message};
    auto scope  = context->beginScope({});
    auto stream = context->query(*scope, {.predicate    = *predicate,
                                          .instance     = m.instance,
                                          .arguments    = args,
                                          .budget       = {},
                                          .cancellation = {}});
    std::ignore = context->release(*predicate);
    if (!stream) {
      EXPECT_TRUE(scope->end(abi::ScopeEnd::Rollback));
      return {"FAULT:" + stream.error().message};
    }
    std::vector<std::string> out;
    while (out.size() < 20) {
      const auto pulled = context->pull(*stream, {});
      const auto *item  = std::get_if<abi::Item>(&pulled.outcome);
      if (item == nullptr) {
        if (const auto *failed = std::get_if<abi::Failed>(&pulled.outcome))
          out.push_back("FAULT:" + failed->fault.message);
        break;
      }
      if (item->values.empty()) {
        out.push_back("true");
        continue;
      }
      const auto *ref =
          std::get_if<abi::Reference>(&item->values.back().view());
      if (ref == nullptr) continue;
      auto text = context->renderTerm(ref->target);
      out.push_back(text ? *text : std::string{"?"});
    }
    EXPECT_TRUE(context->close(*stream, abi::CloseMode::Abandon));
    EXPECT_TRUE(scope->end(abi::ScopeEnd::Rollback));
    return out;
  }
};

TEST(VprologImportTest, AnImportedDefIsAPredicateWhoseLastArgumentIsItsAnswer) {
  Imports f;
  f.geo();
  f.load(kSums);
  EXPECT_EQ(f.solve("sum3(1, 2, 3, S).", "S"), (std::vector<std::string>{"6"}));
  EXPECT_EQ(f.solve("next(41, Y).", "Y"), (std::vector<std::string>{"42"}));
  EXPECT_EQ(f.solve("add(40, 2, 42).", "_"), (std::vector<std::string>{""}));
  EXPECT_TRUE(f.solve("add(40, 2, 43).", "_").empty());
}

TEST(VprologImportTest, ABoundVariableArgumentPassesItsValue) {
  Imports f;
  f.geo();
  f.load(kSums);
  EXPECT_EQ(f.solve("X = 10, inc(X, Y).", "Y"),
            (std::vector<std::string>{"11"}));
}

TEST(VprologImportTest, AModuleQueryResolvesItsImportThroughItsBinding) {
  Imports f;
  f.geo();
  f.load(kSums);
  const auto m = f.module();
  const std::array<abi::QueryArgument, 4> args{
      abi::Value{std::int64_t{1}}, abi::Value{std::int64_t{2}},
      abi::Value{std::int64_t{3}}, abi::Unbound{}};
  EXPECT_EQ(f.query(m, PredicateKey{"sum3", 4}, args),
            (std::vector<std::string>{"6"}));

  const auto dims   = abi::findModuleDimensions(f.core);
  const auto module = abi::findModuleByPath(f.core, "lib:sums");
  ASSERT_TRUE(dims && module);
  std::vector<std::string> keys;
  for (const auto row : abi::bindingRowsOf(f.core, *dims, *module)) {
    const auto site = abi::readLinkSite(f.core, *dims, row);
    ASSERT_TRUE(site) << site.error().message;
    EXPECT_EQ(site->target, f.geoId);
    keys.push_back(std::get<std::string>(site->key));
  }
  EXPECT_EQ(keys, (std::vector<std::string>{"add", "inc"}));
}

TEST(VprologImportTest, ARevokedImportRefusesTheQuery) {
  Imports f;
  f.geo();
  f.load(kSums);
  auto key = identity::StandardCryptoEngine::generate();
  ASSERT_TRUE(key);
  auto list = std::make_shared<zigzag::vortex::abi::RevocationList>(
      std::vector{key->publicKey()});
  f.runtime->setRevocations(list);
  const auto m    = f.module();
  auto revocation = zigzag::vortex::abi::signRevocation(
      *key, {.id     = f.geoId,
             .reason = zigzag::vortex::abi::ModuleRevocationReason::Vulnerable,
             .supersededBy = std::nullopt,
             .sequence     = 1,
             .signer       = {},
             .signature    = {}});
  ASSERT_TRUE(revocation) << revocation.error().message;
  ASSERT_TRUE(list->add(*revocation));
  const std::array<abi::QueryArgument, 2> args{abi::Value{std::int64_t{1}},
                                               abi::Unbound{}};
  const auto out = f.query(m, PredicateKey{"next", 2}, args);
  ASSERT_EQ(out.size(), 1U);
  EXPECT_NE(out.front().find("FAULT:"), std::string::npos) << out.front();
  EXPECT_NE(out.front().find("revoked"), std::string::npos) << out.front();
}

TEST(VprologImportTest, AnUnknownNameIsRefusedByName) {
  Imports f;
  f.geo();
  try {
    f.load(":- import(\"lib:geo\", [mul]).\n");
    FAIL() << "the import was accepted";
  } catch (const zigzag::vortex::logic::LogicRefusal &refusal) {
    EXPECT_NE(std::string{refusal.what()}.find("mul"), std::string::npos)
        << refusal.what();
  }
}

TEST(VprologImportTest, AnImportThatClashesWithAPredicateIsRefused) {
  Imports f;
  f.geo();
  try {
    f.load(":- import(\"lib:geo\", [inc]).\ninc(1, 2).\n");
    FAIL() << "the clash was accepted";
  } catch (const zigzag::vortex::logic::LogicRefusal &refusal) {
    EXPECT_NE(std::string{refusal.what()}.find("clashes"), std::string::npos)
        << refusal.what();
  }
}

} // namespace
} // namespace xanadu::vprolog
