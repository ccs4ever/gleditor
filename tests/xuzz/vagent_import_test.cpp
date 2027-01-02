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
#include <format>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "../support/vagent_compilers.hpp"
#include "../support/vortex_abi_fixture.hpp"
#include "common/xanadu/identity/standard_crypto_engine.hpp"
#include "common/xanadu/vagent/decls.hpp"
#include "common/xanadu/vagent/module.hpp"
#include "common/xanadu/vicon/compiler.hpp"
#include "common/xanadu/vlace/compiler.hpp"
#include "common/xanadu/vlace/parser.hpp"
#include "common/xanadu/vortex/module_abi.hpp"
#include "common/xanadu/vortex/module_builder.hpp"
#include "common/xanadu/vortex/module_link.hpp"
#include "common/xanadu/vortex/module_revocation.hpp"
#include "common/xanadu/vortex/module_runtime.hpp"
#include "common/xanadu/vprolog/compiler.hpp"
#include "common/xanadu/vprolog/parser.hpp"
#include "common/xanadu/vql/compiler.hpp"
#include "common/xanadu/vql/contract_executor.hpp"

namespace xanadu::vagent {
namespace {

namespace abi = zigzag::vortex::abi;
using test_support::AbiFixture;
using test_support::VagentCompiler;
using test_support::vagentImage;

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
  explicit Imports(const VagentCompiler by)
      : AbiFixture({}, &kVqlBase), compiler(by) {
    runtime->enableExtension(
        std::string{zigzag::vortex::kLinkedCallsExtension});
    runtime->registerPayloadSchema(std::string{kDeclarationsPayload},
                                   kDeclarationsPayloadVersion);
  }

  /// The program lowers in a context of its own that holds lib:geo as well,
  /// and finishes into this one, as a package does.
  AbiFixture source{{}, &kVqlBase};
  abi::ModuleId geoId{};
  VagentCompiler compiler;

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

  /// The first reason not to compile @p program in the source context, or
  /// nothing when it compiles.
  std::string refusal(const std::string_view program, bool resolver = true) {
    const auto imports = moduleImports(source.vm);
    const auto image   = vagentImage(compiler, program, source.core, source.vm,
                                   resolver ? &imports : nullptr);
    return image ? std::string{} : image.error();
  }

  struct Published {
    abi::ModuleSetHandle set;
    abi::InstanceHandle instance;
  };
  Published module(const std::string_view program = kSums) {
    const auto imports = moduleImports(source.vm);
    auto image =
        vagentImage(compiler, program, source.core, source.vm, &imports);
    if (!image) throw std::runtime_error(image.error());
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
    const auto ended = scope->end(abi::ScopeEnd::Rollback);
    EXPECT_TRUE(ended) << ended.error().message;
    return out;
  }
};

using Answer = std::variant<std::int64_t, std::string>;

class VagentImportTest : public testing::TestWithParam<VagentCompiler> {};

INSTANTIATE_TEST_SUITE_P(Compilers, VagentImportTest,
                         testing::Values(VagentCompiler::Cpp,
                                         VagentCompiler::InLanguage),
                         test_support::compilerName);

TEST_P(VagentImportTest, ADefCallsAnImportedExportThroughItsBinding) {
  Imports f{GetParam()};
  f.geo();
  const auto m = f.module();
  EXPECT_EQ(
      f.call(m, "sum3", {std::int64_t{1}, std::int64_t{2}, std::int64_t{3}}),
      Answer{std::int64_t{6}});
  EXPECT_EQ(f.call(m, "next", {std::int64_t{41}}), Answer{std::int64_t{42}});
}

TEST_P(VagentImportTest, TheDependencyBindsEachCalledExport) {
  Imports f{GetParam()};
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

TEST_P(VagentImportTest, ARevokedImportRefusesTheCall) {
  Imports f{GetParam()};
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

TEST_P(VagentImportTest, WithoutAResolverAModuleImportIsRefused) {
  Imports f{GetParam()};
  f.geo();
  const auto why = f.refusal(kSums, false);
  EXPECT_NE(why.find("module loading is not available"), std::string::npos)
      << why;
}

TEST_P(VagentImportTest, AnUnknownExportIsRefusedByName) {
  Imports f{GetParam()};
  f.geo();
  const auto why = f.refusal("module lib:agent\nimport lib:geo (mul)\n"
                             "event Boot\nagent A { on Boot { } }\n");
  EXPECT_NE(why.find("mul"), std::string::npos) << why;
}

TEST_P(VagentImportTest, AnImportMustListItsNames) {
  Imports f{GetParam()};
  f.geo();
  const auto why = f.refusal("module lib:agent\nimport lib:geo\n"
                             "event Boot\nagent A { on Boot { } }\n");
  EXPECT_NE(why.find("must list"), std::string::npos) << why;
}

TEST_P(VagentImportTest, AnImportThatClashesWithADeclarationIsRefused) {
  Imports f{GetParam()};
  f.geo();
  const auto why = f.refusal("module lib:agent\nimport lib:geo (inc)\n"
                             "event inc\nevent Boot\n"
                             "agent A { on Boot { } }\n");
  EXPECT_NE(why.find("clashes"), std::string::npos) << why;
}

TEST_P(VagentImportTest, AnImportedCallTakesItsArity) {
  Imports f{GetParam()};
  f.geo();
  const auto why = f.refusal(
      "module lib:agent\nimport lib:geo (inc)\nevent Boot\n"
      "agent A {\n  def two(x: Int): Int { inc(x, x) }\n  on Boot { }\n}\n");
  EXPECT_NE(why.find("wrong number of call arguments"), std::string::npos)
      << why;
}

/// Modules of four languages for the samples below.
constexpr std::string_view kFun =
    "nats n = n : nats (n + 1);\n"
    "nums n = [n, n + 1, n + 2];\n"
    "big n = n > 3;\n"
    "pick c a b = if c == 0 then a else b;\n"
    "signed b n = if b then n else 0 - n;\n"
    "twice f x = f (f x) + 0;\n"
    "total xs = case xs of [] => 0 ; (h : t) => h + total t;\n"
    "wrap n = (n, n + 1);\n";
constexpr std::string_view kFacts = "ready.\nlikes(1, 10).\nlikes(1, 11).\n"
                                    "likes(2, 20).\nlikes(2, 20, 3).\n"
                                    "sum(X, Y, Z) :- Z is X + Y.\n"
                                    "named(1, one).\n";
constexpr std::string_view kIcon =
    "procedure upto(n) 1 to n end\n"
    "procedure over(n, m) if n > m then n else fail end\n"
    "procedure never(n) fail end\n"
    "1";

struct Sample {
  std::string_view imports;
  std::string_view body; ///< of the agent, whose def `go` is called with 5
};

struct Languages : Imports {
  Languages() : Imports(VagentCompiler::Cpp) {
    runtime->enableExtension(std::string{zigzag::vortex::kTailCallExtension});
    runtime->enableExtension(std::string{zigzag::vortex::kLazyExtension});
    source.runtime->enableExtension(
        std::string{zigzag::vortex::kLinkedCallsExtension});
    source.runtime->enableExtension(
        std::string{zigzag::vortex::kTailCallExtension});
    source.runtime->enableExtension(
        std::string{zigzag::vortex::kLazyExtension});
    geo();
    for (AbiFixture *const into : {static_cast<AbiFixture *>(this), &source}) {
      publish(*into, [&] {
        vlace::Compiler fun{into->core, into->vm};
        vlace::Parser parser(kFun);
        return fun.moduleOf(parser.parseProgram().value(), "lib:fun", "1")
            .value();
      }());
      publish(*into, [&] {
        vprolog::Compiler logic(into->core, into->vm);
        vprolog::Parser parser(kFacts);
        logic.compileProgram(parser.parseProgram());
        return logic.moduleOf("lib:facts", "1").value();
      }());
      publish(*into, [&] {
        vicon::Compiler icon(into->core, into->vm);
        icon.withExports();
        return icon.moduleOf(icon.compileSource(kIcon).value(), "lib:icon", "1")
            .value();
      }());
    }
  }

  static void publish(AbiFixture &into, abi::ModuleBuilder built) {
    auto made = built.finish(*into.context, {});
    if (!made) throw std::runtime_error(made.error().message);
    auto done = into.context->publish(std::nullopt, std::array{*made}, {});
    if (!done) throw std::runtime_error(done.error().message);
    std::ignore = into.context->release(*made);
  }

  /// What `go` of @p sample answers when @p by compiled it, or "refused" and
  /// why.
  std::string outcome(const Sample &sample, const VagentCompiler by) {
    compiler = by;
    const auto program =
        std::format("module lib:agent\n{}\nevent Boot\nagent A {{\n{}\n  on "
                    "Boot {{ }}\n}}\n",
                    sample.imports, sample.body);
    if (const auto why = refusal(program); !why.empty())
      return "refused: " + why;
    try {
      const auto answer = call(module(program), "go", {std::int64_t{5}});
      if (const auto *number = std::get_if<std::int64_t>(&answer))
        return std::to_string(*number);
      return std::get<std::string>(answer);
    } catch (const std::runtime_error &error) {
      return error.what();
    }
  }
};

TEST(VagentImportSamplesTest, BothCompilersDoTheSame) {
  const std::string both =
      "import lib:geo (add, inc)\n"
      "import lib:fun (nats, nums, big, pick, signed, total, wrap)\n"
      "import lib:fun (twice \"(Int -> Int) Int -> Int\")\n"
      "import lib:facts (likes, sum, ready)\n"
      "import lib:icon (upto, over, never)\n"
      "import lib:icon (upto as all \"Int -> Int*\")";
  const std::vector<Sample> samples{
      {both, R"(  def go(n: Int): Int { add(n, inc(n)) * inc(inc(0)) })"},
      {both,
       R"(  def go(n: Int): Int { let x := add(n, n)
   if x > 9 then inc(x) else 0 })"},
      {both,
       R"(  def go(n: Int): Int { let t := 0
   for i in 1..n do { t := add(t, i) }
   t })"},
      {both,
       R"(  def go(n: Int): Int { let t := 0
   while inc(t) < n do { t := inc(t) }
   t })"},
      {both,
       R"(  def go(n: Int): Int { match add(n, 1) with { 6 => 60
   _ => 1 } })"},
      {both, R"(  def go(n: Int): Int { add(n, "a") })"},
      {both, R"(  def go(n: Int): Int { add(n) })"},
      {both, R"(  def go(n: Int): Int { mul(n, n) })"},
      {both, R"(  def go(n: Int): Str { add(n, 1) ++ "a" })"},
      {both, R"(  def go(n: Int): Int { nats(n)[3] })"},
      {both,
       R"(  def go(n: Int): Int { let l := nats(n)
   l[1] + l[2] })"},
      {both,
       R"(  def go(n: Int): Int { let l := nums(n)
   let t := 0
   for e in l do { t := t * 10 + e }
   t })"},
      {both,
       R"(  def go(n: Int): Int { let l := nums(n)
   let m := l[2..3]
   m[2] })"},
      {both,
       R"(  def go(n: Int): Int { match nums(n) with { [a, b, c] => a * b + c
   _ => 1 } })"},
      {both,
       R"(  def go(n: Int): Int { match nums(n) with { [a, ...r] => r[1]
   _ => 1 } })"},
      {both,
       R"(  def go(n: Int): Int { let [a, b, c] := nums(n) else fail
   a + c })"},
      {both, R"(  def go(n: Int): Int { total(nums(n)) })"},
      {both, R"(  def go(n: Int): Int { total([n, n, 1]) })"},
      {both, R"(  def go(n: Int): Int { total([1, 2]) + total([]) })"},
      {both, R"(  def go(n: Int): Int { total(nums(n)[1..2]) })"},
      {both,
       R"(  def go(n: Int): Int { let l := [n, 2, 3]
   total(l) })"},
      {both, R"(  def go(n: Int): Int { big(n) + big(1) * 10 })"},
      {both, R"(  def go(n: Int): Int { if big(n) then 1 else 2 })"},
      {both, R"(  def go(n: Int): Int { if big(1) then 1 else 2 })"},
      {both, R"(  def go(n: Int): Int { signed(1, n) + signed(0, 1) })"},
      {both, R"(  def go(n: Int): Int { signed(big(n), n) + signed(7, 1) })"},
      {both, R"(  def go(n: Int): Int { pick(0, n, 1 / (n - 5)) })"},
      {both, R"(  def go(n: Int): Int { pick(0, n, lazy 1 / (n - 5)) })"},
      {both,
       R"(  def go(n: Int): Int { let x := lazy add(n, 1)
   x + x })"},
      {both,
       R"(  def go(n: Int): Int { let x := lazy 1 / (n - 5)
   pick(0, n, x) })"},
      {both,
       R"(  def boom(n: Int): Int { 1 / (n - 5) }
  def go(n: Int): Int { pick(1, n, lazy boom(n)) })"},
      {both, R"(  def go(n: Int): Int { pick(0, n, "a") })"},
      {both,
       R"(  def go(n: Int): Int { let w := wrap(n)
   3 })"},
      {both, R"(  def go(n: Int): Cell { wrap(n) })"},
      {both, R"(  def go(n: Int): Int { wrap(n) + 1 })"},
      {both,
       R"(  def dbl(n: Int): Int { n * 2 }
  def go(n: Int): Int { twice(dbl, n) })"},
      {both, R"(  def go(n: Int): Int { twice(inc, n) })"},
      {both,
       R"(  def go(n: Int): Int { let f := inc
   f(f(n)) })"},
      {both,
       R"(  def ap(f: (Int) -> Int, n: Int): Int { f(n) }
  def go(n: Int): Int { ap(inc, n) * ap(big, n) })"},
      {both,
       R"(  def ap(f: (Int, Int) -> Int, n: Int): Int { f(n, n) }
  def go(n: Int): Int { ap(add, n) })"},
      {both,
       R"(  def ap(f: (Int) -> Int, n: Int): Int { f(n) }
  def go(n: Int): Int { ap(add, n) })"},
      {both, R"(  def go(n: Int): Int { twice(add, n) })"},
      {both, R"(  def go(n: Int): Int { twice(3, n) })"},
      {both, R"(  def go(n: Int): Int { likes(1, _) })"},
      {both, R"(  def go(n: Int): Int { likes(_, 20) + sum(n, 1, _) })"},
      {both, R"(  def go(n: Int): Int { if likes(1, 11) then 1 else 0 })"},
      {both, R"(  def go(n: Int): Int { if likes(1, 12) then 1 else 0 })"},
      {both,
       R"(  def go(n: Int): Int { likes(1, 12)
   4 })"},
      {both, R"(  def go(n: Int): Int { likes(3, _) | 7 })"},
      {both, R"(  def go(n: Int): Int { likes(2, _, 3) })"},
      {both, R"(  def go(n: Int): Int { likes(1, _, _, 3) })"},
      {both,
       R"(  def go(n: Int): Int { let c := likes(_, _)
   2 })"},
      {both, R"(  def go(n: Int): Int { likes(1, [1]) })"},
      {both, R"(  def go(n: Int): Int { inc(_) })"},
      {both, R"(  def go(n: Int): Int { if ready() then 3 else 4 })"},
      {both, R"(  def go(n: Int): Int { upto(n) })"},
      {both, R"(  def go(n: Int): Int { upto(0) | 9 })"},
      {both, R"(  def go(n: Int): Int { all(n)[4] })"},
      {both,
       R"(  def go(n: Int): Int { let t := 0
   for e in all(n) do { t := t + e }
   t })"},
      {both,
       R"(  def go(n: Int): Int { let l := all(0)
   let t := 3
   for e in l do { t := 0 }
   t })"},
      {both, R"(  def go(n: Int): Int { total(all(n)) })"},
      {both, R"(  def go(n: Int): Int { over(n, 7) | over(n, 2) })"},
      {both, R"(  def go(n: Int): Int { never(n) else 8 })"},
      {both,
       R"(  def go(n: Int): Int { let x := never(n) else 8
   x + 1 })"},
      {both,
       R"(  def go(n: Int): Int { never(n)
   6 })"},
      {both,
       R"(  def go(n: Int): Int { let inc := 3
   inc + n })"},
      {both,
       R"(  def inc2(n: Int): Int { inc(inc(n)) }
  def go(n: Int): Int { inc2(n) })"},
      {both, R"(  def go(add: Int): Int { add + 1 })"},
      {both, R"(  def go(n: Int): Int { lib.add(n, 1) })"},
      {both, R"(  def go(n: Int): [Int] { nums(n) })"},
      {both,
       R"(  def give(n: Int): [Int] { nums(n) }
  def go(n: Int): Int { give(n)[2] + total(give(1)) })"},
      {both,
       R"(  def give(n: Int): [Int] { all(n) }
  def go(n: Int): Int { total(give(n)) })"},
      {both,
       R"(  def go(n: Int): Int { let l: [Str] := nums(n)
   1 })"},
      {both,
       R"(  var k: Int := 3
  def go(n: Int): Int { add(k, n) })"},
      {both,
       R"(  var k: Int := add(3, 4)
  def go(n: Int): Int { k })"},
      {both,
       R"(  def go(n: Int): Int { { let y := add(n, 1)
     y * 2 } + 1 })"},
      {both,
       R"(  def go(n: Int): Int { let f := all
   f(n)[2] })"},
      {both,
       R"(  def go(n: Int): Int { let x := lazy nums(n)
   x[3] + total(x) })"},
  };
  auto f         = std::make_unique<Languages>();
  std::size_t at = 0;
  for (const auto &sample : samples) {
    SCOPED_TRACE(std::format("{}: {}", ++at, sample.body));
    const auto answer = [&](const VagentCompiler by) {
      auto said = f->outcome(sample, by);
      // A run that fails can leave a context that takes no more calls.
      if (!said.starts_with("refused") &&
          said.find_first_not_of("-0123456789") != std::string::npos)
        f = std::make_unique<Languages>();
      return said;
    };
    const auto cpp    = answer(VagentCompiler::Cpp);
    const auto vagent = answer(VagentCompiler::InLanguage);
    if (cpp.starts_with("refused"))
      EXPECT_TRUE(vagent.starts_with("refused")) << cpp << "\n" << vagent;
    else
      EXPECT_EQ(vagent, cpp);
  }
}

} // namespace
} // namespace xanadu::vagent
