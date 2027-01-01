/**
 * @file polyglot_module_test.cpp
 * @brief Modules of every frontend in one Context (OAF-23 step 4): one VQL
 *        module, and a Vicon, Vprolog, VAgent, VLACE and VPL module that each
 *        link to it, published side by side and called in the same context;
 *        plain VLACE and VPL programs calling it there too;
 *        and calls into image code: a Vicon generator and a VAgent def,
 *        each run in the calling instance's image.
 */
#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <exception>
#include <memory>
#include <numeric>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <variant>
#include <vector>

#include "../support/vagent_compilers.hpp"
#include "../support/vortex_abi_fixture.hpp"
#include "common/xanadu/identity/standard_crypto_engine.hpp"
#include "common/xanadu/vagent/decls.hpp"
#include "common/xanadu/vagent/foreign_types.hpp"
#include "common/xanadu/vagent/frontend.hpp"
#include "common/xanadu/vagent/module.hpp"
#include "common/xanadu/vicon/compiler.hpp"
#include "common/xanadu/vlace/compiler.hpp"
#include "common/xanadu/vlace/parser.hpp"
#include "common/xanadu/vortex/logic_compile.hpp"
#include "common/xanadu/vortex/module_abi.hpp"
#include "common/xanadu/vortex/module_builder.hpp"
#include "common/xanadu/vortex/module_link.hpp"
#include "common/xanadu/vortex/module_revocation.hpp"
#include "common/xanadu/vortex/module_runtime.hpp"
#include "common/xanadu/vortex/result_text.hpp"
#include "common/xanadu/vpl/compiler.hpp"
#include "common/xanadu/vpl/execution.hpp"
#include "common/xanadu/vprolog/compiler.hpp"
#include "common/xanadu/vprolog/parser.hpp"
#include "common/xanadu/vql/compiler.hpp"
#include "common/xanadu/vql/contract_executor.hpp"

namespace {

namespace abi = zigzag::vortex::abi;
using test_support::AbiFixture;
using zigzag::CellRef;
using zigzag::vortex::logic::PredicateKey;

const abi::ContextBase kVqlBase{.manifold = nullptr,
                                .reader   = nullptr,
                                .setup = xanadu::vql::installContractExecutor};

/// lib:geo, in VQL: every def a Generator over a frame, which a linked call
/// enters.
constexpr std::string_view kGeo =
    "def pure add($a: Int, $b: Int): Int := $a + $b; "
    "def pure inc($a: Int): Int := $a + 1; ##";

/// lib:icon, in Vicon, over lib:geo: a procedure and a generator.
constexpr std::string_view kIcon = "import \"lib:geo\" (add, inc)\n"
                                   "procedure twice(n) add(n, n) end\n"
                                   "procedure upto(n) inc(0 to n - 1) end\n"
                                   "twice(1)";

/// lib:logic, in Vprolog, over lib:geo.
constexpr std::string_view kLogic = R"(
:- import("lib:geo", [add, inc]).
quad(X, Y) :- add(X, X, T), add(T, T, Y).
odd(X, Y) :- add(X, X, T), inc(T, Y).
)";

/// lib:agent, in VAgent, over lib:geo.
constexpr std::string_view kAgent = R"(module lib:agent
import lib:geo (add, inc)
event Boot
agent A {
  def odd_of(x: Int): Int { inc(add(x, x)) }
  on Boot { }
}
)";

/// vlace:app and vpl:app, over lib:geo.
constexpr std::string_view kFun  = "import \"lib:geo\" (add, inc);\n"
                                   "sum3 a b c = add a (head (inc b) + c);\n"
                                   "next x = inc x;\n";
constexpr std::string_view kView = "import 'lib:geo' (add, inc)\ninc 20 add 21";

void enable(AbiFixture &f) {
  f.runtime->enableExtension(
      std::string{zigzag::vortex::kLinkedCallsExtension});
  f.runtime->enableExtension(std::string{zigzag::vortex::kTailCallExtension});
  f.runtime->enableExtension(std::string{zigzag::vortex::kLazyExtension});
  f.runtime->registerPayloadSchema(
      std::string{xanadu::vagent::kDeclarationsPayload},
      xanadu::vagent::kDeclarationsPayloadVersion);
  f.runtime->registerPayloadSchema(std::string{xanadu::vpl::kViewPayload},
                                   xanadu::vpl::kViewPayloadVersion);
}

struct Published {
  abi::ModuleId id;
  abi::ModuleSetHandle set;
};

Published publish(AbiFixture &f, abi::ModuleBuilder &module) {
  auto made = module.finish(*f.context, {});
  if (!made) throw std::runtime_error(made.error().message);
  const auto info = f.context->inspect(*made);
  if (!info || !info->id) throw std::runtime_error("the module has no id");
  auto done = f.context->publish(std::nullopt, std::array{*made}, {});
  if (!done) throw std::runtime_error(done.error().message);
  std::ignore = f.context->release(*made);
  return {*info->id, done->set};
}

abi::ModuleId publishGeo(AbiFixture &f) {
  xanadu::vql::CompilationOptions options;
  options.module = xanadu::vql::CompilationOptions::ModuleBuild{
      .path = "lib:geo", .version = "1", .definitions = {"add", "inc"}};
  xanadu::vql::VQLCompiler vql(f.core, f.vm);
  auto compiled = vql.compile(std::string{kGeo}, options);
  if (!compiled.success) throw std::runtime_error(compiled.errorMessage);
  return publish(f, *compiled.module).id;
}

/// Publishes lib:icon in @p f, compiled on the context's VM after lib:geo is
/// published.
Published publishIcon(AbiFixture &f, const std::string_view source = kIcon,
                      const std::string &path = "lib:icon") {
  xanadu::vicon::Compiler icon(f.core, f.vm);
  icon.withExports();
  auto program = icon.compileSource(source);
  if (!program) throw std::runtime_error(program.error().detail);
  auto module = icon.moduleOf(*program, path, "1");
  if (!module) throw std::runtime_error(module.error().message);
  return publish(f, *module);
}

/// What @p f throws, or nothing.
template <typename F> std::string thrown(F &&f) {
  try {
    std::forward<F>(f)();
  } catch (const std::exception &error) {
    return error.what();
  }
  return {};
}

using test_support::VagentCompiler;

/// The tests with an agent in them, for each of its two compilers.
class PolyglotAgentTest : public testing::TestWithParam<VagentCompiler> {};

INSTANTIATE_TEST_SUITE_P(Compilers, PolyglotAgentTest,
                         testing::Values(VagentCompiler::Cpp,
                                         VagentCompiler::InLanguage),
                         test_support::compilerName);

struct Polyglot : AbiFixture {
  explicit Polyglot(const zigzag::vortex::RuntimeLimits &limits = {})
      : AbiFixture(limits, &kVqlBase) {
    enable(*this);
    enable(source);
    geo = publishGeo(*this);
    EXPECT_EQ(publishGeo(source), geo);
  }

  /// Where the Vprolog and VAgent modules compile before they finish into
  /// this context: a module compiled on the core it is published to would
  /// share that core's term tables, which a query then writes. It holds the
  /// same lib:geo, by the same id.
  AbiFixture source{{}, &kVqlBase};
  abi::ModuleId geo{};
  VagentCompiler vagent{VagentCompiler::Cpp}; ///< compiles the agents

  abi::InstanceHandle instantiate(const Published &m) {
    auto inst = context->instantiate(m.set, m.id, {});
    if (!inst) throw std::runtime_error(inst.error().message);
    return *inst;
  }

  /// lib:logic built in the source context and finished here.
  Published logic(const std::string_view program = kLogic,
                  const std::string &path        = "lib:logic") {
    xanadu::vprolog::Compiler compiler(source.core, source.vm);
    xanadu::vprolog::Parser parser(program);
    compiler.compileProgram(parser.parseProgram());
    auto made = compiler.moduleOf(path, "1");
    if (!made) throw std::runtime_error(made.error().message);
    return publish(*this, *made);
  }

  /// lib:agent built in the source context and finished here.
  Published agent(const std::string_view program = kAgent) {
    const auto imports = xanadu::vagent::moduleImports(source.vm);
    auto image         = test_support::vagentImage(vagent, program, source.core,
                                                   source.vm, &imports);
    if (!image) throw std::runtime_error(image.error());
    auto builder = xanadu::vagent::agentModule(source.core, *image);
    if (!builder) throw std::runtime_error(builder.error().message);
    return publish(*this, *builder);
  }

  Published fun(const std::string_view program = kFun,
                const std::string &path        = "vlace:app") {
    xanadu::vlace::Compiler compiler{core, vm};
    xanadu::vlace::Parser parser(program);
    const auto prog = parser.parseProgram();
    if (!prog) throw std::runtime_error(prog.error().detail);
    auto module = compiler.moduleOf(*prog, path, "1");
    if (!module) throw std::runtime_error(module.error().detail);
    return publish(*this, *module);
  }

  /// A VLACE module built in the source context and finished here, as the
  /// Vprolog and VAgent ones are.
  Published sourceFun(const std::string_view program, const std::string &path) {
    std::optional<abi::ModuleBuilder> built;
    {
      xanadu::vlace::Compiler compiler{source.core, source.vm};
      xanadu::vlace::Parser parser(program);
      const auto prog = parser.parseProgram();
      if (!prog) throw std::runtime_error(prog.error().detail);
      auto module = compiler.moduleOf(*prog, path, "1");
      if (!module) throw std::runtime_error(module.error().detail);
      built.emplace(std::move(*module));
    }
    return publish(*this, *built);
  }

  Published view() {
    xanadu::vpl::CompilationOptions options;
    options.module = xanadu::vpl::CompilationOptions::ModuleBuild{
        .path = "vpl:app", .version = "1", .view = "main"};
    xanadu::vpl::VPLCompiler compiler(core, vm);
    auto compiled = compiler.compile(std::string{kView}, options);
    if (!compiled.success) throw std::runtime_error(compiled.errorMessage);
    return publish(*this, *compiled.module);
  }

  /// The module each link site of the module at @p path targets.
  std::vector<abi::ModuleId> targets(const std::string &path) {
    const auto dims   = abi::findModuleDimensions(core);
    const auto module = abi::findModuleByPath(core, path);
    std::vector<abi::ModuleId> out;
    if (!dims || !module) return out;
    for (const CellRef binding : abi::linkSitesOf(core, *dims, *module)) {
      const auto site = abi::readLinkSite(core, *dims, binding);
      EXPECT_TRUE(site) << site.error().message;
      if (site) out.push_back(site->target);
    }
    return out;
  }

  /// @p value as an integer, 1 or 0 for a Bool, and -1 for anything else.
  std::int64_t intOf(const abi::OwnedValue &value) {
    const auto scalar = [](const abi::Value &v) -> std::optional<std::int64_t> {
      if (const auto *i = std::get_if<std::int64_t>(&v)) return *i;
      if (const auto *b = std::get_if<bool>(&v)) return *b ? 1 : 0;
      return std::nullopt;
    };
    const abi::Value &v = value.view();
    if (const auto *ref = std::get_if<abi::Reference>(&v)) {
      auto read = context->read(ref->target);
      return read ? scalar(read->view()).value_or(-1) : -1;
    }
    return scalar(v).value_or(-1);
  }

  /// What export @p name of the module at @p path answers for @p args: each
  /// item a generator yields, or the values a call returns.
  std::vector<std::int64_t> call(const Published &m,
                                 const abi::InstanceHandle instance,
                                 const std::string &path,
                                 const std::string &name,
                                 const std::vector<abi::Value> &args,
                                 const abi::BudgetLimit &budget = {}) {
    auto symbol = context->resolve(m.set, path, abi::ExportKey{name});
    EXPECT_TRUE(symbol) << symbol.error().message;
    if (!symbol) return {};
    auto callee = context->bind(*symbol, instance);
    std::ignore = context->release(*symbol);
    EXPECT_TRUE(callee) << callee.error().message;
    if (!callee) return {};
    auto scope      = context->beginScope({});
    const auto done = context->invoke(*scope, {.callee       = *callee,
                                               .positional   = args,
                                               .named        = {},
                                               .budget       = budget,
                                               .cancellation = {}});
    std::vector<std::int64_t> out;
    if (const auto *returned = std::get_if<abi::Returned>(&done.outcome)) {
      for (const auto &value : returned->values) out.push_back(intOf(value));
    } else if (const auto *yielded = std::get_if<abi::Yielded>(&done.outcome)) {
      while (out.size() < 50) {
        const auto pulled = context->pull(yielded->stream, {});
        const auto *item  = std::get_if<abi::Item>(&pulled.outcome);
        if (item == nullptr) {
          if (const auto *failed = std::get_if<abi::Failed>(&pulled.outcome))
            ADD_FAILURE() << failed->fault.message;
          break;
        }
        out.push_back(intOf(item->values.at(0)));
      }
      EXPECT_TRUE(context->close(yielded->stream, abi::CloseMode::Abandon));
    } else if (const auto *failed = std::get_if<abi::Failed>(&done.outcome)) {
      ADD_FAILURE() << path << " " << name << ": " << failed->fault.message;
    }
    EXPECT_TRUE(scope->end(abi::ScopeEnd::Rollback));
    return out;
  }

  /// The rendered last argument of each solution of @p key in lib:logic.
  std::vector<std::string> query(const Published &m,
                                 const abi::InstanceHandle instance,
                                 const PredicateKey &key,
                                 std::span<const abi::QueryArgument> args,
                                 const std::string &path = "lib:logic") {
    auto predicate = context->resolve(m.set, path, key);
    if (!predicate) return {"FAULT:" + predicate.error().message};
    auto scope  = context->beginScope({});
    auto stream = context->query(*scope, {.predicate    = *predicate,
                                          .instance     = instance,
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
      // A goal with no open argument has nothing to report: each solution is
      // a plain "true".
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

  /// The rendered value of the VLACE program @p text run here, or "ERR:".
  std::string vlace(const std::string_view text) {
    xanadu::vlace::Compiler compiler{core, vm};
    xanadu::vlace::Parser parser(text);
    const auto prog = parser.parseProgram();
    if (!prog) return "ERR:" + prog.error().detail;
    const auto value = compiler.evaluateProgram(*prog);
    if (!value) return "ERR:" + value.error().detail;
    return compiler.render(*value);
  }

  /// The cells of the VPL program @p text run here, as integers.
  std::vector<std::int64_t> vpl(const std::string &text) {
    xanadu::vpl::Executor executor(core, vm);
    const auto result = executor.execute(text);
    EXPECT_TRUE(result) << result.error().message;
    std::vector<std::int64_t> out;
    if (!result) return out;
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

  /// Why the VPL program @p text does not compile here, or nothing.
  std::string vplRefusal(const std::string &text) {
    xanadu::vpl::VPLCompiler compiler(core, vm);
    const auto compiled = compiler.compile(text);
    return compiled.success ? std::string{} : compiled.errorMessage;
  }
};

TEST_P(PolyglotAgentTest,
       AModuleOfEveryFrontendLinksToOneVqlModuleInOneContext) {
  Polyglot f;
  f.vagent         = GetParam();
  const auto icon  = publishIcon(f);
  const auto logic = f.logic();
  const auto agent = f.agent();
  const auto fun   = f.fun();
  const auto view  = f.view();
  for (const auto *path : {"lib:geo", "lib:icon", "lib:logic", "lib:agent",
                           "vlace:app", "vpl:app"})
    EXPECT_TRUE(abi::findModuleByPath(f.core, path)) << path;
  // Every call site of every frontend's module links to the one lib:geo.
  for (const auto &[path, sites] :
       std::vector<std::pair<std::string, std::size_t>>{{"lib:icon", 2},
                                                        {"lib:logic", 0},
                                                        {"lib:agent", 2},
                                                        {"vlace:app", 3},
                                                        {"vpl:app", 2}}) {
    const auto targets = f.targets(path);
    if (sites != 0) {
      EXPECT_EQ(targets.size(), sites) << path;
    }
    for (const auto &target : targets) EXPECT_EQ(target, f.geo) << path;
  }
  std::ignore = fun;
  std::ignore = view;

  // The Vicon, Vprolog and VAgent modules each run their call into VQL here.
  const auto iconAt = f.instantiate(icon);
  EXPECT_EQ(
      f.call(icon, iconAt, "lib:icon", "twice", {abi::Value{std::int64_t{21}}}),
      std::vector<std::int64_t>{42});
  EXPECT_EQ(
      f.call(icon, iconAt, "lib:icon", "upto", {abi::Value{std::int64_t{3}}}),
      (std::vector<std::int64_t>{1, 2, 3}));
  const auto logicAt = f.instantiate(logic);
  const std::array<abi::QueryArgument, 2> five{abi::Value{std::int64_t{5}},
                                               abi::Unbound{}};
  EXPECT_EQ(f.query(logic, logicAt, PredicateKey{"quad", 2}, five),
            (std::vector<std::string>{"20"}));
  EXPECT_EQ(f.query(logic, logicAt, PredicateKey{"odd", 2}, five),
            (std::vector<std::string>{"11"}));
  const auto agentAt = f.instantiate(agent);
  EXPECT_EQ(f.call(agent, agentAt, "lib:agent", "odd_of",
                   {abi::Value{std::int64_t{20}}}),
            std::vector<std::int64_t>{41});

  // Plain VLACE and VPL programs call the same lib:geo in the same context.
  EXPECT_EQ(f.vlace("import \"lib:geo\" (add);\nadd 20 22"), "[42]");
  EXPECT_EQ(f.vpl("import 'lib:geo' (inc)\ninc 41"),
            std::vector<std::int64_t>{42});
}

TEST_P(PolyglotAgentTest, ModulesOfOtherFrontendsCallAViconGeneratorAsLinked) {
  // A Vicon export is a wing-bound Generator, which runs from the calling
  // instance's image of lib:icon: a linked call runs it to the end there and
  // answers with every value it produced.
  Polyglot f;
  f.vagent        = GetParam();
  const auto icon = publishIcon(f);
  publishIcon(f.source);

  const auto agent =
      f.agent("module lib:agent\nimport lib:icon (twice, upto)\nevent Boot\n"
              "agent A {\n  def dbl(x: Int): Int { twice(x) }\n"
              "  def first(x: Int): Int { upto(x) }\n  on Boot { }\n}\n");
  const auto agentAt = f.instantiate(agent);
  EXPECT_EQ(f.call(agent, agentAt, "lib:agent", "dbl",
                   {abi::Value{std::int64_t{21}}}),
            std::vector<std::int64_t>{42});
  EXPECT_EQ(f.call(agent, agentAt, "lib:agent", "first",
                   {abi::Value{std::int64_t{3}}}),
            std::vector<std::int64_t>{1});

  const auto logic   = f.logic(":- import(\"lib:icon\", [twice, upto]).\n"
                                 "q(X, Y) :- twice(X, Y).\n"
                                 "r(X, Y) :- upto(X, Y).\n");
  const auto logicAt = f.instantiate(logic);
  const std::array<abi::QueryArgument, 2> half{abi::Value{std::int64_t{21}},
                                               abi::Unbound{}};
  EXPECT_EQ(f.query(logic, logicAt, PredicateKey{"q", 2}, half),
            (std::vector<std::string>{"42"}));
  const std::array<abi::QueryArgument, 2> three{abi::Value{std::int64_t{3}},
                                                abi::Unbound{}};
  EXPECT_EQ(f.query(logic, logicAt, PredicateKey{"r", 2}, three),
            (std::vector<std::string>{"1", "2", "3"}));

  xanadu::vql::CompilationOptions options;
  options.module = xanadu::vql::CompilationOptions::ModuleBuild{
      .path = "lib:vql", .version = "1", .definitions = {"dbl"}};
  xanadu::vql::VQLCompiler vql(f.core, f.vm);
  auto compiled = vql.compile(
      "import \"lib:icon\" (twice); def dbl($a) := twice($a); ##", options);
  ASSERT_TRUE(compiled.success) << compiled.errorMessage;
  const auto query   = publish(f, *compiled.module);
  const auto queryAt = f.instantiate(query);
  EXPECT_EQ(
      f.call(query, queryAt, "lib:vql", "dbl", {abi::Value{std::int64_t{21}}}),
      std::vector<std::int64_t>{42});

  // A VLACE module links to it too; the host has no call into a VLACE
  // function (ABI §11.6), so only its link site is checked here.
  f.sourceFun("import \"lib:icon\" (twice);\ng x = twice x;\n", "vlace:icon");
  EXPECT_EQ(f.targets("vlace:icon"), std::vector<abi::ModuleId>{icon.id});
}

TEST_P(PolyglotAgentTest, AModuleCallsAVagentDefAsLinked) {
  // A VAgent def is a Fragment over its head, which runs from the calling
  // instance's image of lib:agent; here it calls on into lib:geo.
  Polyglot f;
  f.vagent         = GetParam();
  const auto agent = f.agent();
  std::ignore      = agent;
  const auto icon  = publishIcon(
      f, "import \"lib:agent\" (odd_of)\nprocedure h(n) odd_of(n) end\nh(1)",
      "lib:icon2");
  const auto iconAt = f.instantiate(icon);
  EXPECT_EQ(
      f.call(icon, iconAt, "lib:icon2", "h", {abi::Value{std::int64_t{20}}}),
      std::vector<std::int64_t>{41});
}

TEST(PolyglotModuleTest, APlainRunCallsAnImageCalleeInAScratchInstance) {
  // A plain run has no instance: the context makes one for it from the
  // module's published code, and it goes when the run that used it ends, so
  // the next run gets a fresh one.
  Polyglot f;
  publishIcon(f);
  publishIcon(f.source);
  EXPECT_EQ(f.vlace("import \"lib:icon\" (twice);\ntwice 21"), "[42]");
  EXPECT_EQ(f.vpl("import 'lib:icon' (twice)\ntwice 21"),
            std::vector<std::int64_t>{42});
  EXPECT_EQ(f.vlace("import \"lib:icon\" (twice);\ntwice 4"), "[8]");
}

TEST(PolyglotModuleTest, AnImageCalleeAnswersAnArgumentOfOneValue) {
  // The callee takes each argument as one value, as the host passes it.
  Polyglot f;
  publishIcon(f);
  publishIcon(f.source);
  const auto logic   = f.logic(":- import(\"lib:icon\", [twice]).\n"
                                 "q(X, Y) :- twice(X, Y).\n");
  const auto logicAt = f.instantiate(logic);
  const std::array<abi::QueryArgument, 2> unbound{abi::Unbound{},
                                                  abi::Unbound{}};
  const auto answers = f.query(logic, logicAt, PredicateKey{"q", 2}, unbound);
  ASSERT_EQ(answers.size(), 1U);
  EXPECT_EQ(answers.front().rfind("FAULT:", 0), 0U) << answers.front();
}

/// lib:seq, in Vicon: a generator with far more answers than any caller
/// here reads.
constexpr std::string_view kSeq = "procedure seqn(n) 1 to n end\nseqn(1)";

TEST(PolyglotModuleTest, PlainViconAndVprologProgramsCallImageCode) {
  // Given the context's VM, the Vicon and Vprolog compilers' plain programs
  // get a scratch instance as the other frontends' do; a Vicon program
  // resumes across runs, so the instance stays while a choice point could
  // resume into it.
  Polyglot f;
  publishIcon(f, kSeq, "lib:seq");
  std::vector<std::int64_t> icon;
  {
    xanadu::vicon::Compiler compiler(f.core, f.vm);
    auto program = compiler.compileSource("import \"lib:seq\" (seqn)\nseqn(3)");
    ASSERT_TRUE(program) << program.error().detail;
    const auto valueOf = [&](const CellRef cell) -> std::int64_t {
      const auto value = f.core.render(cell);
      if (!value) return -1;
      if (const auto *i = std::get_if<std::int64_t>(&*value)) return *i;
      if (const auto *ref = std::get_if<zigzag::vortex::CellReference>(&*value))
        return f.arena.asInt64(ref->cell).value_or(-1);
      return -1;
    };
    // The resume loop by hand: each run ends at the program's halt with one
    // result, and a resume fails back into the generator. A program that
    // calls an import owns the stream cursor, which no choice point may sit
    // under, so the drain ends when a resume finds no choice point left.
    const CellRef cursor = f.vm.spawnCursor(program->entry, "vicon:plain");
    while (icon.size() < 10) {
      const auto run = f.vm.run(cursor, 100'000);
      if (!run.success) {
        EXPECT_NE(run.errorMessage.find("no remaining choice points"),
                  std::string::npos)
            << run.errorMessage;
        break;
      }
      if (f.vm.getCursorOpcode(cursor) != program->haltOp) break;
      icon.push_back(valueOf(program->resultCell));
      f.vm.setCursorOpcode(cursor, program->failOp);
    }
    // The drained program gives the stream cursor back for the next run.
    f.vm.clearChoicePoints();
    f.vm.setCursorOpcode(cursor, std::nullopt);
    f.vm.setStreamOwner(std::nullopt);
  }
  EXPECT_EQ(icon, (std::vector<std::int64_t>{1, 2, 3}));

  xanadu::vprolog::Compiler logic(f.core, f.vm);
  xanadu::vprolog::Parser parser(":- import(\"lib:seq\", [seqn]).\n");
  logic.compileProgram(parser.parseProgram());
  const auto solutions = logic.solve(logic.compileQuery("seqn(3, X)"));
  std::vector<std::string> xs;
  for (const auto &solution : solutions)
    if (const auto x = solution.formatted.find("X");
        x != solution.formatted.end())
      xs.push_back(x->second);
  EXPECT_EQ(xs, (std::vector<std::string>{"1", "2", "3"}));
}

TEST(PolyglotModuleTest, ARetryPullsAViconGeneratorOneAnswerAtATime) {
  // A Vprolog goal over a linked generator takes one answer per retry: the
  // generator runs only as far as the answers read, so a hundred million
  // are no more work than twenty.
  Polyglot f;
  publishIcon(f, kSeq, "lib:seq");
  publishIcon(f.source, kSeq, "lib:seq");
  const auto logic   = f.logic(":- import(\"lib:seq\", [seqn]).\n"
                                 "s(X, Y) :- seqn(X, Y).\n");
  const auto logicAt = f.instantiate(logic);
  const std::array<abi::QueryArgument, 2> huge{
      abi::Value{std::int64_t{100'000'000}}, abi::Unbound{}};
  std::vector<std::string> first20;
  for (int i = 1; i <= 20; ++i) first20.push_back(std::to_string(i));
  EXPECT_EQ(f.query(logic, logicAt, PredicateKey{"s", 2}, huge), first20);
}

TEST_P(PolyglotAgentTest, AVagentCallRunsAGeneratorOnlyToItsFirstAnswer) {
  Polyglot f;
  f.vagent = GetParam();
  publishIcon(f, kSeq, "lib:seq");
  publishIcon(f.source, kSeq, "lib:seq");
  const auto agent =
      f.agent("module lib:agent\nimport lib:seq (seqn)\nevent Boot\n"
              "agent A {\n  def head(x: Int): Int { seqn(x) }\n"
              "  on Boot { }\n}\n");
  const auto agentAt = f.instantiate(agent);
  EXPECT_EQ(f.call(agent, agentAt, "lib:agent", "head",
                   {abi::Value{std::int64_t{100'000'000}}}),
            std::vector<std::int64_t>{1});
}

TEST(PolyglotModuleTest, ACollectingCallKeepsMoreThanTenThousandAnswers) {
  // A VQL def takes a generator's answers as one stream, with no cap on how
  // many it keeps beyond the run's own budgets, which are raised here.
  zigzag::vortex::RuntimeLimits limits;
  limits.callMaxCycles = 100'000'000;
  Polyglot f{limits};
  publishIcon(f, kSeq, "lib:seq");
  xanadu::vql::CompilationOptions options;
  options.module = xanadu::vql::CompilationOptions::ModuleBuild{
      .path = "lib:many", .version = "1", .definitions = {"all"}};
  xanadu::vql::VQLCompiler vql(f.core, f.vm);
  auto compiled = vql.compile(
      "import \"lib:seq\" (seqn); def all($a) := seqn($a); ##", options);
  ASSERT_TRUE(compiled.success) << compiled.errorMessage;
  const auto many   = publish(f, *compiled.module);
  const auto manyAt = f.instantiate(many);
  // One more than the 10,000 the nested-run collector refused past.
  const auto items = f.call(many, manyAt, "lib:many", "all",
                            {abi::Value{std::int64_t{10'001}}});
  ASSERT_EQ(items.size(), 50U);
  EXPECT_EQ(items.front(), 1);
  EXPECT_EQ(items.back(), 50);
}

/// Publishes, in @p f, a VQL module at @p path whose defs @p names are
/// @p source's, over lib:seq.
Published publishVql(Polyglot &f, const std::string &source,
                     const std::string &path, std::vector<std::string> names) {
  xanadu::vql::CompilationOptions options;
  options.module = xanadu::vql::CompilationOptions::ModuleBuild{
      .path = path, .version = "1", .definitions = std::move(names)};
  xanadu::vql::VQLCompiler vql(f.core, f.vm);
  auto compiled = vql.compile(source, options);
  if (!compiled.success) throw std::runtime_error(compiled.errorMessage);
  return publish(f, *compiled.module);
}

TEST(PolyglotModuleTest, AVqlPathTakesAGeneratorsFirstAnswerWithoutTheRest) {
  // first() of a path over a linked generator stops the nest at its first
  // item, so a
  // hundred million answers cost no more than one.
  Polyglot f;
  publishIcon(f, kSeq, "lib:seq");
  const auto head = publishVql(
      f, "import \"lib:seq\" (seqn); def head($a) := first(##/seqn($a)); ##",
      "lib:head", {"head"});
  const auto headAt = f.instantiate(head);
  EXPECT_EQ(f.call(head, headAt, "lib:head", "head",
                   {abi::Value{std::int64_t{100'000'000}}}),
            std::vector<std::int64_t>{1});
}

TEST(PolyglotModuleTest, AVqlPathStreamsAGeneratorThroughItsSteps) {
  // Each answer goes through the filter as it comes, the generator's writes
  // undone before the next; what the filter keeps outlives that, in order,
  // and count() keeps only how many.
  Polyglot f;
  publishIcon(f, kSeq, "lib:seq");
  const auto lib = publishVql(f,
                              "import \"lib:seq\" (seqn); "
                              "def big($a) := ##/seqn($a)[. > 3]; "
                              "def cnt($a) := ##/seqn($a)/count(); ##",
                              "lib:walk", {"big", "cnt"});
  const auto at  = f.instantiate(lib);
  EXPECT_EQ(f.call(lib, at, "lib:walk", "big", {abi::Value{std::int64_t{6}}}),
            (std::vector<std::int64_t>{4, 5, 6}));
  EXPECT_EQ(f.call(lib, at, "lib:walk", "cnt", {abi::Value{std::int64_t{500}}}),
            std::vector<std::int64_t>{500});
  EXPECT_EQ(f.call(lib, at, "lib:walk", "cnt", {abi::Value{std::int64_t{0}}}),
            std::vector<std::int64_t>{0});
}

TEST(PolyglotModuleTest, AnArgumentOfSeveralValuesCallsTheCalleeForEach) {
  // seqn over 1, 2 and 3 answers each one's answers in turn: the callee is
  // called once per value, as goal-directed evaluation would.
  Polyglot f;
  publishIcon(f, kSeq, "lib:seq");
  const auto lib = publishVql(f,
                              "import \"lib:seq\" (seqn); "
                              "def tri($a) := seqn(##/seqn($a)); "
                              "def none($a) := seqn(##/seqn($a)[. > 9]); ##",
                              "lib:tri", {"tri", "none"});
  const auto at  = f.instantiate(lib);
  EXPECT_EQ(f.call(lib, at, "lib:tri", "tri", {abi::Value{std::int64_t{3}}}),
            (std::vector<std::int64_t>{1, 1, 2, 1, 2, 3}));
  // An argument with no value calls nothing.
  EXPECT_EQ(f.call(lib, at, "lib:tri", "none", {abi::Value{std::int64_t{3}}}),
            std::vector<std::int64_t>{});
}

TEST(PolyglotModuleTest, OtherFrontendsCallVlaceFunctions) {
  // A VLACE function is exported as a callable Generator: its arguments come
  // in evaluated, and its answer goes back evaluated, a list as a stream of
  // its elements. A VLACE importer still binds the lazy function itself.
  Polyglot f;
  const auto fun =
      f.fun("pair x = [x, x + 1];\nscale k x = k * x;\n", "vlace:pairs");
  std::ignore    = fun;
  const auto lib = publishVql(
      f,
      "import \"vlace:pairs\" (pair, scale); "
      "def both($a) := pair($a); def times($a, $b) := scale($a, $b); ##",
      "lib:usesvlace", {"both", "times"});
  const auto at = f.instantiate(lib);
  EXPECT_EQ(
      f.call(lib, at, "lib:usesvlace", "both", {abi::Value{std::int64_t{20}}}),
      (std::vector<std::int64_t>{20, 21}));
  EXPECT_EQ(f.call(lib, at, "lib:usesvlace", "times",
                   {abi::Value{std::int64_t{6}}, abi::Value{std::int64_t{7}}}),
            std::vector<std::int64_t>{42});
  EXPECT_EQ(f.vpl("import 'vlace:pairs' (scale)\n6 scale 7"),
            std::vector<std::int64_t>{42});
  EXPECT_EQ(f.vlace("import \"vlace:pairs\" (pair);\npair 3"), "[3, 4]");
}

TEST_P(PolyglotAgentTest, EveryFrontendCallsTheSharedLibrary) {
  // std:list is Vortex code that takes and answers a list as every language
  // passes one, so no language needs a library of its own for it.
  Polyglot f;
  f.vagent = GetParam();
  const std::vector<abi::Value> five{abi::Value{std::int64_t{5}}};
  const std::vector<std::int64_t> oneToFive{1, 2, 3, 4, 5};
  const auto icon   = publishIcon(f,
                                  "import \"std:list\" (range, length)\n"
                                    "procedure upto(n) range(n) end\n"
                                    "procedure size(n) length(n) end\nupto(1)",
                                  "lib:icon");
  const auto iconAt = f.instantiate(icon);
  EXPECT_EQ(f.call(icon, iconAt, "lib:icon", "upto", five), oneToFive);
  EXPECT_EQ(f.call(icon, iconAt, "lib:icon", "size", five),
            std::vector<std::int64_t>{1});

  const auto logic = f.logic(":- import(\"std:list\", [range]).\n"
                             "upto(N, X) :- range(N, X).\n");
  const std::array<abi::QueryArgument, 2> open{abi::Value{std::int64_t{5}},
                                               abi::Unbound{}};
  EXPECT_EQ(f.query(logic, f.instantiate(logic), PredicateKey{"upto", 2}, open),
            (std::vector<std::string>{"1", "2", "3", "4", "5"}));

  const auto agent =
      f.agent("module lib:agent\nimport std:list (range)\nevent Boot\n"
              "agent A {\n  def first(x: Int): Int { range(x) }\n"
              "  on Boot { }\n}\n");
  EXPECT_EQ(f.call(agent, f.instantiate(agent), "lib:agent", "first", five),
            std::vector<std::int64_t>{1});

  const auto query   = publishVql(f,
                                  "import \"std:list\" "
                                    "(range, length, reverse, take, drop, nth); "
                                    "def size($n) := length(range($n)); "
                                    "def back($n) := reverse(range($n)); "
                                    "def mid($n) := drop(1, take(3, range($n))); "
                                    "def third($n) := nth(2, reverse(range($n))); "
                                    "##",
                                  "lib:vql", {"size", "back", "mid", "third"});
  const auto queryAt = f.instantiate(query);
  EXPECT_EQ(f.call(query, queryAt, "lib:vql", "size", five),
            std::vector<std::int64_t>{5});
  EXPECT_EQ(f.call(query, queryAt, "lib:vql", "back", five),
            (std::vector<std::int64_t>{5, 4, 3, 2, 1}));
  EXPECT_EQ(f.call(query, queryAt, "lib:vql", "mid", five),
            (std::vector<std::int64_t>{2, 3}));
  EXPECT_EQ(f.call(query, queryAt, "lib:vql", "third", five),
            std::vector<std::int64_t>{3});

  EXPECT_EQ(f.vlace("import \"std:list\" (range);\nrange 5"),
            "[1, 2, 3, 4, 5]");
  EXPECT_EQ(f.vpl("import 'std:list' (range, reverse)\nreverse range 5"),
            (std::vector<std::int64_t>{5, 4, 3, 2, 1}));
  EXPECT_EQ(f.vpl("import 'std:list' (length)\nlength 7 8 9"),
            std::vector<std::int64_t>{3});
}

TEST(PolyglotModuleTest, FrontendsMakeAndUseShapesAndPaths) {
  // A shape is a value of the shared VM: each language makes one with
  // std:shape and asks it of a cell. iota's cells are linked along d.step.
  // language_pairs_test.cpp has every pair of languages.
  Polyglot f;
  const std::vector<abi::Value> four{abi::Value{std::int64_t{4}}};
  const std::vector<std::int64_t> yes{1};
  const std::vector<std::int64_t> no{0};
  const std::vector<std::int64_t> after{2, 3, 4};

  const auto icon = publishIcon(
      f,
      "import \"std:shape\" (has_value, lacks, combine, holds, step, reach)\n"
      "import \"sys:array\" (iota)\n"
      "procedure two(n) holds(iota(n), combine(has_value(\"d.step\", 2), "
      "lacks(\"d.other\"))) end\n"
      "procedure nine(n) holds(iota(n), has_value(\"d.step\", 9)) end\n"
      "procedure rest(n) reach(iota(n), step(\"d.step\")) end\ntwo(1)",
      "lib:icon");
  const auto iconAt = f.instantiate(icon);
  EXPECT_EQ(f.call(icon, iconAt, "lib:icon", "two", four), yes);
  EXPECT_EQ(f.call(icon, iconAt, "lib:icon", "nine", four), no);
  EXPECT_EQ(f.call(icon, iconAt, "lib:icon", "rest", four), after);

  // Vprolog imports no routine with an argument to leave out, as iota has, so
  // its cells are a term's: the arguments hang on +d.grab, along d.step.
  const auto logic = f.logic(
      ":- import(\"std:shape\", [has_value, combine, holds, step, reach]).\n"
      "is(N, V, X) :- has_value('d.step', V, A), "
      "has_value('d.grab', A, S), holds(pt(N, 2), S, X).\n"
      "two(N, X) :- is(N, 2, X).\nnine(N, X) :- is(N, 9, X).\n"
      "rest(N, X) :- step('d.grab', P), reach(pt(N, 2), P, X).\n");
  const auto logicAt = f.instantiate(logic);
  const std::array<abi::QueryArgument, 2> open{abi::Value{std::int64_t{4}},
                                               abi::Unbound{}};
  const auto ask = [&](const std::string &name) {
    return f.query(logic, logicAt, PredicateKey{name, 2}, open);
  };
  EXPECT_EQ(ask("two"), std::vector<std::string>{"true"});
  EXPECT_EQ(ask("nine"), std::vector<std::string>{"false"});
  EXPECT_EQ(ask("rest"), std::vector<std::string>{"4"});

  // VQL exports a shape and takes one another language made. A def a module
  // exports makes it with std:shape: `{ ... }` is not frame eligible.
  const auto query =
      publishVql(f,
                 "import \"std:shape\" (has_value, holds); "
                 "import \"sys:array\" (iota); "
                 "def steps_to($v) := has_value(\"d.step\", $v); "
                 "def pick($n, $s) := { let $c := iota($n); "
                 "return $c/+d.step[$s]; }; "
                 "def two($n) := holds(iota($n), steps_to(2)); "
                 "def made($n) := pick($n, has_value(\"d.step\", 4)); "
                 "##",
                 "lib:vql", {"steps_to", "pick", "two", "made"});
  const auto queryAt = f.instantiate(query);
  EXPECT_EQ(f.call(query, queryAt, "lib:vql", "two", four), yes);
  EXPECT_EQ(f.call(query, queryAt, "lib:vql", "made", four),
            std::vector<std::int64_t>{3});
  const auto both =
      publishIcon(f,
                  "import \"lib:vql\" (steps_to, pick)\n"
                  "import \"std:shape\" (has_value, holds)\n"
                  "import \"sys:array\" (iota)\n"
                  "procedure theirs(n) holds(iota(n), steps_to(2)) end\n"
                  "procedure mine(n) pick(n, has_value(\"d.step\", 3)) "
                  "end\ntheirs(1)",
                  "lib:both");
  const auto bothAt = f.instantiate(both);
  EXPECT_EQ(f.call(both, bothAt, "lib:both", "theirs", four), yes);
  EXPECT_EQ(f.call(both, bothAt, "lib:both", "mine", four),
            std::vector<std::int64_t>{2});
}

TEST(PolyglotModuleTest, ALogicListThatEndsInNoNilIsNoStreamOfValues) {
  // `[1, 2|a]` is a cons whose tail is no list. Only a first value may stand
  // for itself: after a cons, a tail that is not structural nil fails the goal
  // instead of becoming one more value of the stream.
  Polyglot f;
  const std::array<abi::QueryArgument, 2> open{abi::Value{std::int64_t{5}},
                                               abi::Unbound{}};
  const auto logic = f.logic(":- import(\"std:list\", [drop]).\n"
                             "closed(_, X) :- drop(1, [1, 2], X).\n"
                             "tailed(_, X) :- drop(1, [1, 2|a], X).\n"
                             "loose(_, X) :- drop(1, [1, 2|_], X).\n",
                             "lib:ends");
  const auto at    = f.instantiate(logic);
  const auto ask   = [&](const std::string &name) {
    return f.query(logic, at, PredicateKey{name, 2}, open, "lib:ends");
  };
  EXPECT_EQ(ask("closed"), std::vector<std::string>{"2"});
  EXPECT_EQ(ask("tailed"), std::vector<std::string>{});
  EXPECT_EQ(ask("loose"), std::vector<std::string>{});
}

TEST(PolyglotModuleTest, TheLibraryReadsAListHoweverALanguageWritesOne) {
  // VLACE and Vprolog build a list out of cells; the library's routines take
  // its values. A list in a list stays one value.
  Polyglot f;
  EXPECT_EQ(f.vlace("import \"std:list\" (map, reverse);\n"
                    "reverse (map (fn x => x * 3) [1, 2, 3])"),
            "[9, 6, 3]");
  EXPECT_EQ(f.vlace("import \"std:list\" (length);\n"
                    "[length [], length [7], length [[1, 2], [3]], length 4]"),
            "[0, 1, 2, 1]");
  const auto logic = f.logic(":- import(\"std:list\", [nth, take, drop]).\n"
                             "third(L, X) :- nth(2, L, X).\n"
                             "held(N, X) :- L = [a, [b, c], N], third(L, X).\n"
                             "none(_, X) :- take(1, [], X).\n"
                             "back(N, X) :- drop(1, [1, 2, N], X).\n",
                             "lib:lists");
  const auto at    = f.instantiate(logic);
  const std::array<abi::QueryArgument, 2> open{abi::Value{std::int64_t{5}},
                                               abi::Unbound{}};
  const auto ask = [&](const std::string &name) {
    return f.query(logic, at, PredicateKey{name, 2}, open, "lib:lists");
  };
  EXPECT_EQ(ask("held"), std::vector<std::string>{"5"});
  EXPECT_EQ(ask("none"), std::vector<std::string>{});
  EXPECT_EQ(ask("back"), (std::vector<std::string>{"2", "5"}));
}

TEST(PolyglotModuleTest, ALanguagesOwnFunctionTakesAConditionAStageOrAMemory) {
  // std:contract, std:pipeline and std:memoize take a function as the
  // language makes one and answer another it calls the same way.
  Polyglot f;
  EXPECT_EQ(f.vlace("import \"std:memoize\" (memoize);\n"
                    "let triple = memoize (fn x => x * 3) in "
                    "triple 4 + triple 4"),
            "24");
  const std::string positive = "import \"std:contract\" (requires);\n"
                               "half = requires (fn x => x > 0) "
                               "\"half needs a positive number\" "
                               "(fn x => x / 2);\n";
  EXPECT_EQ(f.vlace(positive + "half 8"), "4");
  EXPECT_NE(
      f.vlace(positive + "half (0 - 8)").find("half needs a positive number"),
      std::string::npos);
  EXPECT_EQ(f.vlace("import \"std:pipeline\" (after);\n"
                    "(after (fn x => x + 1) (fn x => x * 3)) 5"),
            "16");

  const auto query = publishVql(
      f,
      "import \"std:list\" (map, sort, range); import \"std:vql\" (compare); "
      "import \"std:memoize\" (memoize); "
      "import \"std:contract\" (requires); import \"std:pipeline\" (before); "
      "def next($n) := map(\\($x) $x + 1, range($n)); "
      "def down($n) := sort(\\($x, $y) compare($y, $x), range($n)); "
      "def kept($n) := (memoize(\\($x, $y) $x + $y))($n, 3) + 0; "
      "def small($n) := (requires(\\($x) $x > 0, \"positive\", "
      "\\($x) $x + 1))($n) + 0; "
      "def late($n) := (before(0, \\($x) $x + 10, \\($x) $x + 1))($n) + 0; "
      "##",
      "lib:vql", {"next", "down", "kept", "small", "late"});
  const auto at      = f.instantiate(query);
  const auto answers = [&](const std::string &name) {
    return f.call(query, at, "lib:vql", name, {abi::Value{std::int64_t{4}}});
  };
  EXPECT_EQ(answers("next"), (std::vector<std::int64_t>{2, 3, 4, 5}));
  EXPECT_EQ(answers("down"), (std::vector<std::int64_t>{4, 3, 2, 1}));
  EXPECT_EQ(answers("kept"), std::vector<std::int64_t>{7});
  EXPECT_EQ(answers("small"), std::vector<std::int64_t>{5});
  EXPECT_EQ(answers("late"), std::vector<std::int64_t>{15});
}

/// A VLACE module published in both contexts, so a module built in the
/// source context can import it: built twice on a third core before either
/// publication, so the two are one module, and each finished into its
/// context from there. The published one here.
Published sharedFun(Polyglot &f, const std::string_view program,
                    const std::string &path) {
  AbiFixture builder{{}, &kVqlBase};
  std::vector<abi::ModuleBuilder> built;
  for (int copy = 0; copy < 2; ++copy) {
    xanadu::vlace::Compiler compiler{builder.core, builder.vm};
    xanadu::vlace::Parser parser(program);
    const auto prog = parser.parseProgram();
    if (!prog) throw std::runtime_error(prog.error().detail);
    auto module = compiler.moduleOf(*prog, path, "1");
    if (!module) throw std::runtime_error(module.error().detail);
    built.push_back(std::move(*module));
  }
  const auto there = publish(f.source, built[0]);
  const auto here  = publish(f, built[1]);
  EXPECT_EQ(there.id.hex(), here.id.hex()) << path;
  return here;
}

TEST(PolyglotModuleTest, VlaceModulesUseEachOthersFunctionsLazily) {
  // A module that imports another VLACE module's functions builds: each use
  // reads the function through a LinkedValue, so the importer holds none of
  // the dependency's cells, and the call stays lazy. `from` never ends; only
  // a lazy call lets `take` stop it.
  Polyglot f;
  std::ignore = sharedFun(f,
                          "from n = n : from (n + 1) ;\ndouble x = x * 2 ;\n"
                          "nats = from 1 ;\nbase = 100 ;\n"
                          "bump x = x + base ;\n",
                          "vlace:nums");
  const auto use =
      f.sourceFun("import \"vlace:nums\" (from, double, nats, bump);\n"
                  "take n xs = if n <= 0 then [] else case xs of\n"
                  "  [] => [] ;\n"
                  "  (h : t) => h : take (n - 1) t ;\n"
                  "map f xs = case xs of\n"
                  "  [] => [] ;\n"
                  "  (h : t) => f h : map f t ;\n"
                  "firsts k = map double (take k (from 1)) ;\n"
                  "firstNats k = take k nats ;\n"
                  "bumpAll k = map bump (take k nats) ;\n",
                  "vlace:firsts");
  const auto dims   = abi::findModuleDimensions(f.core);
  const auto module = abi::findModuleByPath(f.core, "vlace:firsts");
  ASSERT_TRUE(dims && module);
  // Every read is linked; `nats` is a value with state, so its reads take
  // the instance's own cell and the template it starts from.
  const auto sites = abi::valueSitesOf(f.core, *dims, *module);
  EXPECT_EQ(sites.size(), 7U);
  for (const auto &site : sites)
    EXPECT_NE(site.flags & zigzag::vortex::kLinkedValueLinked, 0);

  const auto at = f.instantiate(use);
  EXPECT_EQ(
      f.call(use, at, "vlace:firsts", "firsts", {abi::Value{std::int64_t{3}}}),
      (std::vector<std::int64_t>{2, 4, 6}));
  // A lazy constant of the dependency, infinite, read in this instance;
  // the dependency's own code reads its constant `base` the same way.
  EXPECT_EQ(f.call(use, at, "vlace:firsts", "firstNats",
                   {abi::Value{std::int64_t{3}}}),
            (std::vector<std::int64_t>{1, 2, 3}));
  EXPECT_EQ(
      f.call(use, at, "vlace:firsts", "bumpAll", {abi::Value{std::int64_t{2}}}),
      (std::vector<std::int64_t>{101, 102}));
  EXPECT_EQ(f.call(use, at, "vlace:firsts", "firstNats",
                   {abi::Value{std::int64_t{2}}}),
            (std::vector<std::int64_t>{1, 2}));
  // A plain program reads a module's constant through a scratch instance.
  EXPECT_EQ(f.vlace("import \"vlace:nums\" (base);\nbase + 1"), "101");
  EXPECT_EQ(f.vlace("import \"vlace:firsts\" (firstNats);\nfirstNats 2"),
            "[1, 2]");
  // A plain program calls the importer, which links its dependency in turn.
  EXPECT_EQ(f.vlace("import \"vlace:firsts\" (firsts);\nfirsts 4"),
            "[2, 4, 6, 8]");
  // And so does another language's module.
  const auto lib = publishVql(
      f, "import \"vlace:firsts\" (firsts); def two($k) := firsts($k); ##",
      "lib:usesfirsts", {"two"});
  const auto in = f.instantiate(lib);
  EXPECT_EQ(
      f.call(lib, in, "lib:usesfirsts", "two", {abi::Value{std::int64_t{2}}}),
      (std::vector<std::int64_t>{2, 4}));
}

TEST(PolyglotModuleTest, AVlaceAnswerComesBackFullyEvaluated) {
  // A tuple's fields are lazy inside VLACE. Handed to another language, each
  // field is evaluated and its slot holds the value itself, not a thunk.
  zigzag::vortex::RuntimeLimits limits;
  limits.callMaxCycles = 100'000'000;
  Polyglot f{limits};
  const auto fun =
      f.sourceFun("both x = (x + 1, x * 2);\n"
                  "nats n = n : nats (n + 1);\n"
                  "upto n = if n == 0 then [] else n : upto (n - 1);\n",
                  "vlace:deep");
  const auto at     = f.instantiate(fun);
  const auto answer = [&](const std::string &name, const std::int64_t arg) {
    auto symbol =
        f.context->resolve(fun.set, "vlace:deep", abi::ExportKey{name});
    EXPECT_TRUE(symbol) << symbol.error().message;
    auto callee = f.context->bind(*symbol, at);
    std::ignore = f.context->release(*symbol);
    EXPECT_TRUE(callee) << callee.error().message;
    const std::array<abi::Value, 1> args{abi::Value{arg}};
    auto scope = f.context->beginScope({});
    auto done  = f.context->invoke(*scope, {.callee       = *callee,
                                            .positional   = args,
                                            .named        = {},
                                            .budget       = {},
                                            .cancellation = {}});
    return std::pair{std::move(scope), std::move(done)};
  };

  auto [scope, done]  = answer("both", 20);
  const auto *yielded = std::get_if<abi::Yielded>(&done.outcome);
  ASSERT_NE(yielded, nullptr);
  const auto pulled = f.context->pull(yielded->stream, {});
  const auto *item  = std::get_if<abi::Item>(&pulled.outcome);
  ASSERT_NE(item, nullptr);
  const auto *ref = std::get_if<abi::Reference>(&item->values.at(0).view());
  ASSERT_NE(ref, nullptr);
  const auto root = abi::cellOf(*f.context, ref->target);
  ASSERT_TRUE(root);
  auto &core          = f.core;
  const auto thunkDim = core.findOrMintDimension("d.thunk");
  // It is the logic term every frontend reads: the constructor's name with
  // its fields as arguments.
  EXPECT_EQ(f.arena.textOf(*root), "Tuple");
  const auto first = f.arena.linked(*root, core.dims().grab, zigzag::Posward);
  ASSERT_TRUE(first);
  const auto second = f.arena.linked(*first, core.dims().step, zigzag::Posward);
  ASSERT_TRUE(second);
  const std::array<std::pair<CellRef, std::int64_t>, 2> fields{
      {{*first, 21}, {*second, 40}}};
  for (const auto &[slot, want] : fields) {
    EXPECT_FALSE(f.arena.linked(slot, thunkDim, zigzag::Posward));
    const auto value = f.arena.asInt64(slot);
    ASSERT_TRUE(value);
    EXPECT_EQ(*value, want);
  }
  EXPECT_TRUE(f.context->close(yielded->stream, abi::CloseMode::Abandon));
  EXPECT_TRUE(scope->end(abi::ScopeEnd::Rollback));

  // A long finite list comes back whole.
  {
    auto [scope1, done1] = answer("upto", 2000);
    const auto *list     = std::get_if<abi::Yielded>(&done1.outcome);
    if (const auto *bad = std::get_if<abi::Failed>(&done1.outcome))
      ADD_FAILURE() << bad->fault.message;
    ASSERT_NE(list, nullptr);
    EXPECT_TRUE(f.context->close(list->stream, abi::CloseMode::Abandon));
    EXPECT_TRUE(scope1->end(abi::ScopeEnd::Rollback));
  }

  // An infinite list stops at the part limit, with a message that says so,
  // well before the raised cycle budget.
  auto [scope2, done2] = answer("nats", 0);
  const auto *failed   = std::get_if<abi::Failed>(&done2.outcome);
  ASSERT_NE(failed, nullptr);
  EXPECT_NE(failed->fault.message.find("vortex.lazy.max_deep_nodes"),
            std::string::npos)
      << failed->fault.message;
  EXPECT_TRUE(scope2->end(abi::ScopeEnd::Rollback));
}

TEST(PolyglotModuleTest, TheDeepNodeSettingBoundsAVlaceAnswer) {
  // vortex.lazy.max_deep_nodes, as the running VM holds it, bounds how many
  // parts an answer may have: here 50, so 20 elements (40 parts) come back
  // and 100 do not.
  Polyglot f;
  f.vm.setLazyLimits({.maxDeepNodes = 50});
  const auto fun = f.sourceFun(
      "upto n = if n == 0 then [] else n : upto (n - 1);\n", "vlace:bounded");
  const auto at = f.instantiate(fun);
  EXPECT_EQ(
      f.call(fun, at, "vlace:bounded", "upto", {abi::Value{std::int64_t{3}}}),
      (std::vector<std::int64_t>{3, 2, 1}));
  EXPECT_EQ(
      f.call(fun, at, "vlace:bounded", "upto", {abi::Value{std::int64_t{20}}})
          .size(),
      20U);
  auto symbol =
      f.context->resolve(fun.set, "vlace:bounded", abi::ExportKey{"upto"});
  ASSERT_TRUE(symbol) << symbol.error().message;
  auto callee = f.context->bind(*symbol, at);
  std::ignore = f.context->release(*symbol);
  ASSERT_TRUE(callee) << callee.error().message;
  const std::array<abi::Value, 1> args{abi::Value{std::int64_t{100}}};
  auto scope         = f.context->beginScope({});
  const auto done    = f.context->invoke(*scope, {.callee       = *callee,
                                                  .positional   = args,
                                                  .named        = {},
                                                  .budget       = {},
                                                  .cancellation = {}});
  const auto *failed = std::get_if<abi::Failed>(&done.outcome);
  ASSERT_NE(failed, nullptr);
  EXPECT_NE(failed->fault.message.find("more than 50 parts"), std::string::npos)
      << failed->fault.message;
  EXPECT_NE(failed->fault.message.find("vortex.lazy.max_deep_nodes"),
            std::string::npos)
      << failed->fault.message;
  EXPECT_TRUE(scope->end(abi::ScopeEnd::Rollback));
}

TEST(PolyglotModuleTest, ImageCallsNestDeeperThanEight) {
  // Each module's procedure calls the one below it, twelve deep; the calls
  // run on the calling cursor, bounded by the frame depth budget.
  Polyglot f;
  std::optional<Published> top;
  constexpr int kDepth = 12;
  for (int level = 0; level <= kDepth; ++level) {
    const std::string name = "f" + std::to_string(level);
    std::string source;
    if (level == 0) {
      source = "procedure f0(n) n + 1 end\nf0(1)";
    } else {
      const std::string below = "f" + std::to_string(level - 1);
      source = "import \"lib:n" + std::to_string(level - 1) + "\" (" + below +
               ")\nprocedure " + name + "(n) " + below + "(n) + 1 end\n" +
               name + "(1)";
    }
    top = publishIcon(f, source, "lib:n" + std::to_string(level));
  }
  const auto at = f.instantiate(*top);
  EXPECT_EQ(f.call(*top, at, "lib:n" + std::to_string(kDepth),
                   "f" + std::to_string(kDepth), {abi::Value{std::int64_t{0}}}),
            std::vector<std::int64_t>{kDepth + 1});
}

/// lib:facts, in Vprolog: relations another language asks in any direction,
/// one name at two arities, and predicates over compound terms.
constexpr std::string_view kFacts = R"(
ready.
likes(1, 10).
likes(1, 11).
likes(2, 20).
likes(2, 20, 3).
route(1, 2, 5).
route(1, 3, 7).
sum(X, Y, Z) :- Z is X + Y.
total([], 0).
total([H|T], N) :- total(T, M), N is M + H.
wrap(X, box(X, [X, 2])).
unwrap(box(X, _), X).
)";

/// A context that holds lib:facts.
struct Facts : Polyglot {
  using Polyglot::Polyglot;
  Published facts = logic(kFacts, "lib:facts");

  /// Publishes lib:facts in the source context too, where the modules built
  /// there find it by the same id.
  void shareFacts() {
    std::optional<abi::ModuleBuilder> built;
    {
      xanadu::vprolog::Compiler compiler(source.core, source.vm);
      xanadu::vprolog::Parser parser(kFacts);
      compiler.compileProgram(parser.parseProgram());
      auto made = compiler.moduleOf("lib:facts", "1");
      if (!made) throw std::runtime_error(made.error().message);
      built.emplace(std::move(*made));
    }
    source.vm.installWriteGuard();
    EXPECT_EQ(publish(source, *built).id, facts.id);
  }

  /// What each export in @p names of the VQL module of @p defs answers.
  std::vector<std::vector<std::int64_t>>
  viaVql(const std::string &defs, const std::vector<std::string> &names) {
    const auto lib = publishVql(*this, defs + " ##", "vql:caller", names);
    const auto at  = instantiate(lib);
    std::vector<std::vector<std::int64_t>> out;
    out.reserve(names.size());
    for (const auto &name : names)
      out.push_back(call(lib, at, "vql:caller", name, {}));
    return out;
  }
  std::vector<std::int64_t> viaIcon(const std::string &source,
                                    const std::string &name,
                                    const std::string &path) {
    const auto lib = publishIcon(*this, source, path);
    return call(lib, instantiate(lib), path, name, {});
  }
};

using Answers = std::vector<std::int64_t>;

TEST(PolyglotModuleTest, AVqlModuleAsksAPredicateInEveryDirection) {
  Facts f;
  const auto answers =
      f.viaVql("import \"lib:facts\" (ready, likes, route, sum); "
               "def forward() := likes(1, _); "
               "def back() := likes(_, 20); "
               "def three() := likes(2, _, 3); "
               "def added() := sum(2, 40, _); "
               "def ways() := ##/route(1, _, _)/+d.grab;",
               {"forward", "back", "three", "added", "ways"});
  EXPECT_EQ(answers, (std::vector<Answers>{{10, 11}, {2}, {20}, {42}, {2, 3}}));
}

TEST(PolyglotModuleTest, AVlaceProgramAsksAPredicateInEveryDirection) {
  Facts f;
  const std::string import =
      "import \"lib:facts\" (ready, likes, route, sum, total, wrap, unwrap);\n";
  EXPECT_EQ(f.vlace(import + "likes 1 _"), "[10, 11]");
  EXPECT_EQ(f.vlace(import + "likes _ 20"), "[2]");
  EXPECT_EQ(f.vlace(import + "likes 2 _ 3"), "[20]");
  EXPECT_EQ(f.vlace(import + "likes 1 10"), "[True]");
  EXPECT_EQ(f.vlace(import + "likes 1 12"), "[]");
  EXPECT_EQ(f.vlace(import + "ready"), "[True]");
  EXPECT_EQ(f.vlace(import + "sum 2 40 _"), "[42]");
  EXPECT_EQ(f.vlace(import + "route 1 _ _"), "[(2, 5), (3, 7)]");
  EXPECT_EQ(f.vlace(import + "total [1, 2, 3] _"), "[6]");
  EXPECT_EQ(f.vlace(import + "total (likes 1 _) _"), "[21]");
}

TEST(PolyglotModuleTest, AVplProgramAsksAPredicateInEveryDirection) {
  Facts f;
  const std::string import = "import 'lib:facts' (ready likes sum)\n";
  EXPECT_EQ(f.vpl(import + "1 likes _"), (Answers{10, 11}));
  EXPECT_EQ(f.vpl(import + "_ likes 20"), Answers{2});
  EXPECT_EQ(f.vpl(import + "+/ 1 likes _"), Answers{21});
  EXPECT_EQ(f.vpl(import + "≢ ready"), Answers{1});
  EXPECT_EQ(f.vpl(import + "≢ 1 likes 10"), Answers{1});
  EXPECT_EQ(f.vpl(import + "≢ 1 likes 12"), Answers{0});
}

TEST(PolyglotModuleTest, AViconModuleAsksAPredicateInEveryDirection) {
  Facts f;
  const std::string import = "import \"lib:facts\" (ready, likes, sum)\n";
  EXPECT_EQ(
      f.viaIcon(import + "procedure a() likes(1, _) end\na()", "a", "icon:a"),
      (Answers{10, 11}));
  EXPECT_EQ(
      f.viaIcon(import + "procedure a() likes(_, 20) end\na()", "a", "icon:b"),
      Answers{2});
  EXPECT_EQ(f.viaIcon(import + "procedure a() likes(2, _, 3) end\na()", "a",
                      "icon:c"),
            Answers{20});
  // A predicate is a goal: its call succeeds once per solution, and a later
  // expression runs for each.
  EXPECT_EQ(f.viaIcon(import + "procedure a() sum(likes(1, _), 1, _) end\na()",
                      "a", "icon:d"),
            (Answers{11, 12}));
  EXPECT_EQ(
      f.viaIcon(import + "procedure a() (ready() & 7) end\na()", "a", "icon:e"),
      Answers{7});
  EXPECT_EQ(f.viaIcon(import + "procedure a() (likes(1, 12) & 7) end\na()", "a",
                      "icon:f"),
            Answers{});
}

TEST_P(PolyglotAgentTest, AVagentModuleAsksAPredicate) {
  // An agent takes the first answer: an Int for the argument it leaves open.
  Facts f;
  f.vagent = GetParam();
  f.shareFacts();
  const auto agent = f.agent(R"(module lib:agent
import lib:facts (likes, sum)
event Boot
agent A {
  def liked(x: Int): Int { likes(x, _) }
  def liker(x: Int): Int { likes(_, x) }
  def three(x: Int): Int { likes(x, _, 3) }
  def plus(x: Int): Int { sum(x, 1, _) }
  on Boot { }
}
)");
  std::ignore      = agent;
  const auto lib   = publishVql(
      f,
      "import \"lib:agent\" (liked, liker, three, plus); "
        "def a() := liked(1); def b() := liker(20); def c() := three(2); "
        "def d() := plus(41); ##",
      "vql:agent", {"a", "b", "c", "d"});
  const auto at = f.instantiate(lib);
  EXPECT_EQ(f.call(lib, at, "vql:agent", "a", {}), Answers{10});
  EXPECT_EQ(f.call(lib, at, "vql:agent", "b", {}), Answers{2});
  EXPECT_EQ(f.call(lib, at, "vql:agent", "c", {}), Answers{20});
  EXPECT_EQ(f.call(lib, at, "vql:agent", "d", {}), Answers{42});
}

/// The solutions of X in the Vprolog query @p goal over a program that
/// imports @p names of @p path, run here.
std::vector<std::string> prolog(Polyglot &f, const std::string &program,
                                const std::string &goal) {
  xanadu::vprolog::Compiler logic(f.core, f.vm);
  xanadu::vprolog::Parser parser(program);
  logic.compileProgram(parser.parseProgram());
  std::vector<std::string> out;
  for (const auto &solution : logic.solve(logic.compileQuery(goal))) {
    const auto x = solution.formatted.find("X");
    out.push_back(x == solution.formatted.end() ? "yes" : x->second);
  }
  return out;
}

using Texts = std::vector<std::string>;

TEST(PolyglotModuleTest, AVprologProgramAsksAnotherModulesPredicate) {
  // The imported predicate is the one name in any direction, over terms, and
  // the two modules' own predicates of one name stay apart.
  Facts f;
  const std::string program =
      ":- import(\"lib:facts\", [likes, wrap, unwrap, total, ready]).\n"
      "route(9, 9, 9).\n"
      "mine(X) :- likes(1, X), route(9, 9, 9).\n";
  EXPECT_EQ(prolog(f, program, "likes(1, X)"), (Texts{"10", "11"}));
  EXPECT_EQ(prolog(f, program, "likes(X, 20)"), Texts{"2"});
  EXPECT_EQ(prolog(f, program, "likes(2, 20, X)"), Texts{"3"});
  EXPECT_EQ(prolog(f, program, "mine(X)"), (Texts{"10", "11"}));
  EXPECT_EQ(prolog(f, program, "wrap(7, X)"), Texts{"box(7, [7, 2])"});
  EXPECT_EQ(prolog(f, program, "wrap(X, box(7, [7, 2]))"), Texts{"7"});
  EXPECT_EQ(prolog(f, program, "unwrap(box(foo(1), z), X)"), Texts{"foo(1)"});
  EXPECT_EQ(prolog(f, program, "total([4, 5], X)"), Texts{"9"});
  EXPECT_EQ(prolog(f, program, "ready"), Texts{"yes"});
  EXPECT_EQ(prolog(f, program, "likes(1, 12)"), Texts{});
}

/// Publishes the VPL program @p text as the view `main` of @p path.
Published publishView(Polyglot &f, const std::string &text,
                      const std::string &path) {
  xanadu::vpl::CompilationOptions options;
  options.module = xanadu::vpl::CompilationOptions::ModuleBuild{
      .path = path, .version = "1", .view = "main"};
  xanadu::vpl::VPLCompiler compiler(f.core, f.vm);
  auto compiled = compiler.compile(text, options);
  if (!compiled.success) throw std::runtime_error(compiled.errorMessage);
  return publish(f, *compiled.module);
}

TEST(PolyglotModuleTest, EveryLanguageReadsAViewInTheOrderItPresents) {
  Polyglot f;
  publishView(f, "⌽ 10 × ⍳3", "vpl:rev");
  const Answers want = f.vpl("⌽ 10 × ⍳3");
  ASSERT_EQ(want.size(), 3U);
  ASSERT_GT(want[0], want[2]);
  std::string list;
  Texts texts;
  for (const auto item : want) {
    list += (list.empty() ? "[" : ", ") + std::to_string(item);
    texts.push_back(std::to_string(item));
  }
  EXPECT_EQ(f.vlace("import \"vpl:rev\" (main);\nmain"), list + "]");
  EXPECT_EQ(f.vpl("import 'vpl:rev' (main)\n1 + main"),
            (Answers{want[0] + 1, want[1] + 1, want[2] + 1}));
  EXPECT_EQ(prolog(f, ":- import(\"vpl:rev\", [main]).\n", "main(X)"), texts);

  const auto vql = publishVql(
      f, "import \"vpl:rev\" (main); def a() := main(); ##", "vql:view", {"a"});
  EXPECT_EQ(f.call(vql, f.instantiate(vql), "vql:view", "a", {}), want);
  const auto icon = publishIcon(
      f, "import \"vpl:rev\" (main)\nprocedure a() main() + 1 end\na()",
      "icon:view");
  EXPECT_EQ(f.call(icon, f.instantiate(icon), "icon:view", "a", {}),
            (Answers{want[0] + 1, want[1] + 1, want[2] + 1}));
}

TEST(PolyglotModuleTest, AViewOfAnyShapeIsRead) {
  Polyglot f;
  int n           = 0;
  const auto same = [&](const std::string &text) {
    const auto path = "vpl:shape" + std::to_string(n++);
    const auto want = f.vpl(text);
    publishView(f, text, path);
    EXPECT_EQ(f.vpl("import '" + path + "' (main)\nmain"), want) << text;
    // A second read answers the same.
    EXPECT_EQ(f.vpl("import '" + path + "' (main)\nmain"), want) << text;
  };
  same("⍳5");
  same("3↑⍳5");
  same("⌽ 3↑⍳5");
  same("(1 2 3) ∘.+ (10 20)");
  same("⍉ (1 2 3) ∘.+ (10 20)");
  same("⌽ (1 2 3) ∘.+ (10 20)");
  same("⌽ ⍉ (1 2 3) ∘.+ (10 20)");
  same("7");
  same("0↑⍳5");
  EXPECT_EQ(f.vpl("import 'vpl:shape0' (main)\n+/ main"), f.vpl("+/ ⍳5"));
}

TEST(PolyglotModuleTest, AnAnswerThatEndsInNoNilIsNotSpreadIntoValues) {
  Facts f;
  f.logic("closed([1, 2]). tailed([1, 2|a]). bare(a).", "lib:ends");
  // A proper list spreads into its values, and an answer that is no list is
  // the one value it is.
  EXPECT_EQ(f.vpl("import 'lib:ends' (closed bare)\nclosed _"),
            (Answers{1, 2}));
  // After a cons, the tail must be structural nil: `.(1, .(2, a))` is not the
  // values 1, 2, a, and none of its elements are emitted before it is refused.
  xanadu::vpl::Executor executor(f.core, f.vm);
  const auto spread = executor.execute("import 'lib:ends' (tailed)\ntailed _");
  ASSERT_FALSE(spread) << "the improper list was spread into values";
  EXPECT_THAT(spread.error().message, testing::HasSubstr("does not end in []"));
  // VLACE builds the term with std:term, then hands it to a routine that takes
  // a list: a tail that is not structural nil is refused.
  const std::string imports = "import \"std:list\" (length);\n"
                              "import \"std:term\" (make);\n";
  EXPECT_THAT(f.vlace(imports + "length (make \".\" [1, 2])"),
              testing::HasSubstr("does not end in []"));
  EXPECT_THAT(f.vlace(imports + "length (make \".\" [1, make \".\" [2, 3]])"),
              testing::HasSubstr("does not end in []"));
  EXPECT_EQ(f.vlace(imports + "length (make \".\" [1, make \"[]\" []])"), "1");
}

TEST(PolyglotModuleTest, CompoundValuesCrossBothWays) {
  Facts f;
  // A list spreads into a VPL rank, and any other term is one element.
  f.logic("items([4, 0, 6]). nested([1, [2]]). boxed(box(1)). none([]).\n"
          "loose(X, X).",
          "lib:terms");
  const std::string import =
      "import 'lib:terms' (items nested boxed none loose)\n";
  EXPECT_EQ(f.vpl(import + "items _"), (Answers{4, 0, 6}));
  EXPECT_EQ(f.vpl(import + "none _"), Answers{});
  EXPECT_EQ(f.vpl(import + "≢ nested _"), Answers{2});
  EXPECT_EQ(f.vpl(import + "≢ boxed _"), Answers{1});

  // Vprolog terms are VLACE constructors by name, and back.
  EXPECT_EQ(f.vlace("import \"lib:facts\" (wrap);\nwrap 7 _"),
            "[box 7 [7, 2]]");
  EXPECT_EQ(f.vlace("import \"lib:facts\" (wrap);\nwrap 0 _"),
            "[box 0 [0, 2]]");
  EXPECT_EQ(f.vlace("import \"lib:terms\" (nested);\nnested _"), "[[1, [2]]]");
  EXPECT_EQ(f.vlace("import \"lib:facts\" (unwrap, wrap);\n"
                    "unwrap (case wrap 7 _ of\n  [b] => b) _"),
            "[7]");
}

TEST(PolyglotModuleTest, AVlaceFunctionTakesAndAnswersTerms) {
  // A VLACE function called from Vprolog reads the term it is passed as its
  // own constructors, and its answer unifies with the caller's terms.
  Polyglot f;
  f.sourceFun("sum xs = case xs of\n  [] => 0 ;\n  y : ys => y + sum ys;\n"
              "swap p = case p of (a, b) => (b, a);\n"
              "deep n = (n, [n, n + 1]);\n",
              "vlace:terms");
  const std::string program = ":- import(\"vlace:terms\", [sum, swap, deep]).\n"
                              "second(X) :- deep(4, 'Tuple'(_, [_, X])).\n";
  EXPECT_EQ(prolog(f, program, "sum([1, 2, 3], X)"), Texts{"6"});
  EXPECT_EQ(prolog(f, program, "swap('Tuple'(1, [2]), X)"),
            Texts{"Tuple([2], 1)"});
  EXPECT_EQ(prolog(f, program, "second(X)"), Texts{"5"});
}

TEST(PolyglotModuleTest, ModulesAskAPredicateThroughTheirLinks) {
  // The VLACE, VPL and Vprolog modules hold no copy of lib:facts: each link
  // names it, and the calling instance's image of it answers.
  Facts f;
  f.shareFacts();
  const auto fun   = f.sourceFun("import \"lib:facts\" (likes, total);\n"
                                   "tastes x = likes x _;\n"
                                   "whole x = total (likes x _) _;\n",
                                 "vlace:asks");
  const auto funAt = f.instantiate(fun);
  EXPECT_EQ(f.targets("vlace:asks").at(0), f.facts.id);
  EXPECT_EQ(
      f.call(fun, funAt, "vlace:asks", "tastes", {abi::Value{std::int64_t{1}}}),
      (Answers{10, 11}));
  EXPECT_EQ(
      f.call(fun, funAt, "vlace:asks", "whole", {abi::Value{std::int64_t{1}}}),
      Answers{21});

  publishView(f, "import 'lib:facts' (likes)\n1 likes _", "vpl:asks");
  EXPECT_EQ(f.targets("vpl:asks").at(0), f.facts.id);
  EXPECT_EQ(f.vpl("import 'vpl:asks' (main)\nmain"), (Answers{10, 11}));

  const auto logic   = f.logic(":- import(\"lib:facts\", [likes, wrap]).\n"
                                 "likes_back(Y, X) :- likes(X, Y).\n"
                                 "wrapped(X, Y) :- wrap(X, Y).\n",
                               "lib:asks");
  const auto logicAt = f.instantiate(logic);
  const std::array<abi::QueryArgument, 2> back{abi::Value{std::int64_t{20}},
                                               abi::Unbound{}};
  EXPECT_EQ(
      f.query(logic, logicAt, PredicateKey{"likes_back", 2}, back, "lib:asks"),
      Texts{"2"});
  const std::array<abi::QueryArgument, 2> wrapped{abi::Value{std::int64_t{3}},
                                                  abi::Unbound{}};
  EXPECT_EQ(
      f.query(logic, logicAt, PredicateKey{"wrapped", 2}, wrapped, "lib:asks"),
      Texts{"box(3, [3, 2])"});
}

TEST_P(PolyglotAgentTest, AnAgentReadsTheFirstCellOfAView) {
  Polyglot f;
  f.vagent               = GetParam();
  const std::string text = "⌽ ⍳4";
  const auto here        = publishView(f, text, "vpl:list");
  {
    xanadu::vpl::CompilationOptions options;
    options.module = xanadu::vpl::CompilationOptions::ModuleBuild{
        .path = "vpl:list", .version = "1", .view = "main"};
    xanadu::vpl::VPLCompiler compiler(f.source.core, f.source.vm);
    auto compiled = compiler.compile(text, options);
    ASSERT_TRUE(compiled.success) << compiled.errorMessage;
    EXPECT_EQ(publish(f.source, *compiled.module).id, here.id);
  }
  std::ignore = f.agent(R"(module lib:agent
import vpl:list (main)
event Boot
agent A {
  def last(x: Int): Int { main() + x }
  on Boot { }
}
)");
  const auto lib =
      publishVql(f, "import \"lib:agent\" (last); def a() := last(100); ##",
                 "vql:last", {"a"});
  EXPECT_EQ(f.call(lib, f.instantiate(lib), "vql:last", "a", {}),
            Answers{f.vpl(text).front() + 100});
}

TEST(PolyglotModuleTest, VqlAndViconReadACompoundAnswersParts) {
  // Neither language has constructors: a compound answer is the term's cells,
  // its name with its arguments on +d.grab, then +d.step.
  Polyglot f;
  f.fun("both x = (x + 1, [x, 0]);\n", "vlace:both");
  const auto lib =
      publishVql(f,
                 "import \"vlace:both\" (both); "
                 "def left() := ##/both(4)/+d.grab; "
                 "def head() := ##/both(4)/+d.grab/+d.step/+d.grab; ##",
                 "vql:both", {"left", "head"});
  const auto at = f.instantiate(lib);
  EXPECT_EQ(f.call(lib, at, "vql:both", "left", {}), Answers{5});
  EXPECT_EQ(f.call(lib, at, "vql:both", "head", {}), Answers{4});
}

TEST(PolyglotModuleTest, AnOpenArgumentIsRefusedOutsideAPredicate) {
  Facts f;
  EXPECT_NE(f.vlace("import \"lib:geo\" (inc);\ninc _").find("'_'"),
            std::string::npos);
  EXPECT_NE(f.vlace("_").find("'_'"), std::string::npos);
  EXPECT_NE(f.vplRefusal("import 'lib:geo' (inc)\ninc _"), "");
  EXPECT_NE(thrown([&] {
              publishVql(f,
                         "import \"lib:facts\" (likes); "
                         "def a() := likes(1, 2, 3, _); ##",
                         "vql:bad", {"a"});
            }).find("arguments"),
            std::string::npos);
}

TEST(PolyglotModuleTest, AVlaceModuleIsTheSameWhateverTheArenasEpoch) {
  // A function's value holds a closure, whose witness named the release epoch
  // it was built in; a module's names none, so it runs in any arena and equal
  // programs have equal ids.
  constexpr std::string_view program = "next x = inc x;\nplain x = x + 1;\n";
  const std::string source =
      "import \"lib:geo\" (inc);\n" + std::string{program};
  Polyglot f;
  const auto here = f.sourceFun(source, "vlace:epoch");
  Polyglot g;
  for (int i = 0; i < 3; ++i) {
    const auto mark = g.source.arena.mark();
    g.source.arena.makeCell("released");
    zigzag::expectMarkOrder(g.source.arena.release(mark));
  }
  const auto there = g.sourceFun(source, "vlace:epoch");
  EXPECT_EQ(here.id, there.id);
  for (auto *const each : {&f, &g}) {
    const auto &m = each == &f ? here : there;
    const auto at = each->instantiate(m);
    EXPECT_EQ(each->call(m, at, "vlace:epoch", "next",
                         {abi::Value{std::int64_t{41}}}),
              Answers{42});
    EXPECT_EQ(each->call(m, at, "vlace:epoch", "plain",
                         {abi::Value{std::int64_t{41}}}),
              Answers{42});
  }
}

TEST_P(PolyglotAgentTest, AnAgentAsksWhetherAPredicateHolds) {
  Facts f;
  f.vagent = GetParam();
  f.shareFacts();
  std::ignore = f.agent(R"(module lib:agent
import lib:facts (likes)
event Boot
agent A {
  def known(x: Int): Int { if likes(x, 10) then 1 else 0 }
  on Boot { }
}
)");
  const auto lib =
      publishVql(f, "import \"lib:agent\" (known); def a() := known(1); ##",
                 "vql:known", {"a"});
  EXPECT_EQ(f.call(lib, f.instantiate(lib), "vql:known", "a", {}), Answers{1});
}

TEST(PolyglotModuleTest, AnEnclosedViewAnswersOneList) {
  Polyglot f;
  publishView(f, "⊂ ⍳3", "vpl:box");
  EXPECT_EQ(f.vlace("import \"vpl:box\" (main);\nmain"), "[[1, 2, 3]]");
}

TEST(PolyglotModuleTest, AVlaceFunctionIsCalledForEachValueOfAnArgument) {
  // As an image callee is: once for each combination, the last argument's
  // values varying fastest, and not at all for an argument of no value.
  Facts f;
  std::ignore = f.fun("same x = x;\nbump x = x + 1;\nscale k x = 10 * k + x;\n"
                      "pair x = [x, x + 100];\n",
                      "vlace:each");
  const std::string import = "import 'vlace:each' (same bump scale pair)\n";
  EXPECT_EQ(f.vpl(import + "bump 1 2 3"), (Answers{2, 3, 4}));
  EXPECT_EQ(f.vpl(import + "same 1 2 3"), (Answers{1, 2, 3}));
  EXPECT_EQ(f.vpl(import + "1 2 scale 3 4"), (Answers{13, 14, 23, 24}));
  EXPECT_EQ(f.vpl(import + "pair 1 2"), (Answers{1, 101, 2, 102}));
  EXPECT_EQ(f.vpl(import + "≢ bump ⍳0"), Answers{0});
  EXPECT_EQ(f.vpl(import + "bump 41"), Answers{42});
  publishIcon(f, kSeq, "lib:seq");
  EXPECT_EQ(f.viaVql("import \"vlace:each\" (bump); "
                     "import \"lib:seq\" (seqn); "
                     "def all() := bump(seqn(3)); def one() := bump(4);",
                     {"all", "one"}),
            (std::vector<Answers>{{2, 3, 4}, {5}}));
}

TEST(PolyglotModuleTest, AVlaceListParameterTakesEveryValueAsOneList) {
  // Nothing but the parameter's type says that several values are one list.
  Polyglot f;
  std::ignore =
      f.fun("total xs = case xs of [] => 0 ; (x : r) => x + total r;\n"
            "over n xs = n * total xs;\n",
            "vlace:total");
  const std::string import = "import 'vlace:total' (total over)\n";
  EXPECT_EQ(f.vpl(import + "total 1 2 3"), Answers{6});
  EXPECT_EQ(f.vpl(import + "total 7"), Answers{7});
  EXPECT_EQ(f.vpl(import + "total ⍳0"), Answers{0});
  EXPECT_EQ(f.vpl(import + "2 3 over 1 2 3"), (Answers{12, 18}));
  // A list that arrives whole is that list, not a list of it.
  EXPECT_EQ(prolog(f, ":- import(\"vlace:total\", [total]).\nq(0).\n",
                   "total([1, 2, 3], X)"),
            Texts{"6"});
}

TEST(PolyglotModuleTest, AnImportedPredicateNamedLazyIsCalled) {
  Facts f;
  std::ignore =
      publishVql(f, "def lazy($x) := $x + 1; ##", "vql:named", {"lazy"});
  EXPECT_EQ(prolog(f, ":- import(\"vql:named\", [lazy]).\n", "lazy(1, X)"),
            Texts{"2"});
}

TEST(PolyglotModuleTest, ABooleanIsVprologsTrueOrFalse) {
  Facts f;
  std::ignore = publishVql(f,
                           "def over($a) := $a > 2; "
                           "def yes($b) := $b == (2 > 1); ##",
                           "vql:truth", {"over", "yes"});
  const std::string program =
      ":- import(\"vql:truth\", [over, yes]).\nq(false).\n";
  EXPECT_EQ(prolog(f, program, "over(3, true)"), Texts{"yes"});
  EXPECT_EQ(prolog(f, program, "over(1, true)"), Texts{});
  EXPECT_EQ(prolog(f, program, "over(1, false)"), Texts{"yes"});
  EXPECT_EQ(prolog(f, program, "(over(3, X), X = true)"), Texts{"true"});
  EXPECT_EQ(prolog(f, program, "yes(true, X)"), Texts{"true"});
  EXPECT_EQ(prolog(f, program, "yes(false, X)"), Texts{"false"});
  EXPECT_EQ(prolog(f, program, "(q(B), yes(B, true))"), Texts{});
  EXPECT_EQ(prolog(f, program, "(q(B), yes(B, false))"), Texts{"yes"});

  // And a predicate asked with a Boolean, or answering with one.
  std::ignore = f.logic("lamp(1, true).\nlamp(2, false).\n", "lib:lamps");
  EXPECT_EQ(f.viaVql("import \"lib:lamps\" (lamp); "
                     "def lit() := lamp(_, 2 > 1); "
                     "def unlit() := lamp(_, 1 > 2); "
                     "def is() := lamp(2, _) == (1 > 2);",
                     {"lit", "unlit", "is"}),
            (std::vector<Answers>{{1}, {2}, {1}}));
  EXPECT_EQ(f.vlace("import \"lib:lamps\" (lamp);\nlamp _ True"), "[1]");
  EXPECT_EQ(f.vlace("import \"lib:lamps\" (lamp);\nlamp 2 _"), "[False]");
}

/// Hands what a program writes on @p vm to a text, and the lines given to a
/// program that reads.
struct Console {
  std::string written;
  std::vector<std::string> lines;

  explicit Console(zigzag::vortex::VortexVM &vm) {
    using zigzag::vortex::HostAnswer;
    using zigzag::vortex::HostRequest;
    std::ignore =
        vm.setHostService(std::string{zigzag::vortex::kOutputService},
                          [this](const HostRequest &request) -> HostAnswer {
                            written += zigzag::vortex::hostText(request);
                            return std::nullopt;
                          });
    std::ignore =
        vm.setHostService(std::string{zigzag::vortex::kInputService},
                          [this](const HostRequest &request) -> HostAnswer {
                            if (lines.empty()) return std::nullopt;
                            const auto line = lines.front();
                            lines.erase(lines.begin());
                            return request.core.arena().makeCell(line);
                          });
  }
  [[nodiscard]] std::string taken() { return std::exchange(written, {}); }
};

TEST(PolyglotModuleTest, WhatAProcedureWritesReachesTheHostFromEveryLanguage) {
  Polyglot f;
  publishIcon(f,
              "procedure say(n) (write(\"hi\") & write(n) & n + 1) end\n"
              "procedure deep(n) say(n) * 2 end\n0",
              "lib:say");
  Console console{f.vm};
  EXPECT_EQ(f.vpl("import 'lib:say' (say deep)\nsay 7"), Answers{8});
  EXPECT_EQ(console.taken(), "hi\n7\n");
  EXPECT_EQ(f.vpl("import 'lib:say' (say deep)\ndeep 7"), Answers{16});
  EXPECT_EQ(console.taken(), "hi\n7\n");
  EXPECT_EQ(f.vlace("import \"lib:say\" (say);\nsay 3"), "[4]");
  EXPECT_EQ(console.taken(), "hi\n3\n");
  publishVql(f,
             "import \"lib:say\" (say); def twice($n) := "
             "say($n) + say($n + 1); ##",
             "lib:twice", {"twice"});
  EXPECT_EQ(f.vpl("import 'lib:twice' (twice)\ntwice 1"), Answers{5});
  EXPECT_EQ(console.taken(), "hi\n1\nhi\n2\n");
}

TEST(PolyglotModuleTest, AHostWithoutAPlaceToWriteIsNamed) {
  Polyglot f;
  publishIcon(f, "procedure say(n) (write(n) & n) end\n0", "lib:say");
  xanadu::vpl::Executor executor(f.core, f.vm);
  const auto result = executor.execute("import 'lib:say' (say)\nsay 7");
  ASSERT_FALSE(result);
  EXPECT_THAT(result.error().message,
              testing::HasSubstr("asks its host for output, which this host "
                                 "does not offer"));
}

TEST(PolyglotModuleTest, AnActionOfVlaceRunsWhenAnotherLanguageCallsIt) {
  Polyglot f;
  f.fun("greet n = putStrLn (\"hello \" ++ n) >> pure 5;\n"
        "echo q = putStr q >> getLine >>= "
        "(fn a => putStrLn a >> pure 6);\n0",
        "lib:greet");
  Console console{f.vm};
  console.lines = {"Ada"};
  EXPECT_EQ(f.vpl("import 'lib:greet' (greet echo)\ngreet 'vpl'"), Answers{5});
  EXPECT_EQ(console.taken(), "hello vpl\n");
  EXPECT_EQ(f.vpl("import 'lib:greet' (greet echo)\necho '? '"), Answers{6});
  EXPECT_EQ(console.taken(), "? Ada\n");
}

// -- Lazy answers (ext.lazy) --------------------------------------------------

/// vlace:lazy: lists with no end, whole and inside a value, and an answer with
/// a part nobody may look at.
constexpr std::string_view kLazyFun = "nats n = n : nats (n + 1);\n"
                                      "nested n = [nats n];\n"
                                      "partly n = (n, 1 / 0);\n"
                                      "pick c a b = if c == 0 then a else b;\n";

/// 1 to @p count, as the text a front end prints.
std::vector<std::string> countTo(const int count) {
  std::vector<std::string> out;
  for (int i = 1; i <= count; ++i) out.push_back(std::to_string(i));
  return out;
}

/// Publishes the VLACE module @p program at @p path in @p f.
Published publishFun(AbiFixture &f, const std::string_view program,
                     const std::string &path) {
  xanadu::vlace::Compiler compiler{f.core, f.vm};
  xanadu::vlace::Parser parser(program);
  const auto prog = parser.parseProgram();
  if (!prog) throw std::runtime_error(prog.error().detail);
  auto module = compiler.moduleOf(*prog, path, "1");
  if (!module) throw std::runtime_error(module.error().detail);
  return publish(f, *module);
}

struct LazyPolyglot : Polyglot {
  LazyPolyglot() {
    std::ignore = publishFun(*this, kLazyFun, "vlace:lazy");
    std::ignore = publishFun(source, kLazyFun, "vlace:lazy");
    vm.installWriteGuard();
  }

  /// What a plain Vicon program over the module gives, @p most results.
  std::vector<std::string> icon(const std::string &source,
                                const std::size_t most = 30) {
    xanadu::vicon::Compiler compiler(core, vm);
    auto program = compiler.compileSource(
        "import \"vlace:lazy\" (nats, nested, partly, pick)\n" + source);
    if (!program) return {program.error().detail};
    std::vector<std::string> out;
    const CellRef cursor = vm.spawnCursor(program->entry, "vicon:lazy");
    while (out.size() < most) {
      const auto run = vm.run(cursor, 2'000'000);
      if (!run.success) {
        if (!run.errorMessage.contains("no remaining choice points"))
          out.push_back(run.errorMessage);
        break;
      }
      if (vm.getCursorOpcode(cursor) != program->haltOp) break;
      out.push_back(zigzag::vortex::heldText(core, program->resultCell));
      vm.setCursorOpcode(cursor, program->failOp);
    }
    vm.clearChoicePoints();
    vm.setCursorOpcode(cursor, std::nullopt);
    vm.setStreamOwner(std::nullopt);
    return out;
  }

  /// X of each solution of a plain Vprolog query over the module.
  std::vector<std::string> prolog(const std::string &clauses,
                                  const std::string &goal,
                                  const std::size_t most = 30) {
    xanadu::vprolog::Compiler compiler(core, vm);
    const std::string program =
        ":- import(\"vlace:lazy\", [nats, nested, partly, pick]).\n" + clauses;
    xanadu::vprolog::Parser parser(program);
    compiler.compileProgram(parser.parseProgram());
    std::vector<std::string> out;
    for (const auto &solution :
         compiler.solve(compiler.compileQuery(goal), most))
      if (const auto x = solution.formatted.find("X");
          x != solution.formatted.end())
        out.push_back(x->second);
    return out;
  }
};

TEST(PolyglotLazyTest, ViconReadsTheStartOfAnEndlessVlaceList) {
  LazyPolyglot f;
  EXPECT_EQ(f.icon("nats(1) \\ 20"), countTo(20));
  // A list inside an answer is one value, and `!` gives its elements.
  EXPECT_EQ(f.icon("(!nested(1)) \\ 20"), countTo(20));
  EXPECT_EQ(f.icon("xs := nested(5)\n((!xs) + (!xs)) \\ 3"),
            (std::vector<std::string>{"10", "11", "12"}));
  // A part nothing looks at is never computed.
  EXPECT_EQ(f.icon("(!partly(7)) \\ 1"), std::vector<std::string>{"7"});
}

TEST(PolyglotLazyTest, VprologReadsTheStartOfAnEndlessVlaceList) {
  LazyPolyglot f;
  EXPECT_EQ(f.prolog("", "nats(1, X)", 20), countTo(20));
  EXPECT_EQ(f.prolog("", "nested(1, _Xs), member(X, _Xs)", 20), countTo(20));
  EXPECT_EQ(f.prolog("from(N, X) :- nested(N, Xs), member(X, Xs).\n",
                     "from(1, X)", 20),
            countTo(20));
  EXPECT_EQ(
      f.prolog("first(N, X) :- partly(N, 'Tuple'(X, _)).\n", "first(7, X)"),
      std::vector<std::string>{"7"});
  EXPECT_EQ(f.prolog("", "nested(3, [A, B | _]), X is A * B"),
            std::vector<std::string>{"12"});
}

TEST(PolyglotLazyTest, VqlReadsTheStartOfAnEndlessVlaceList) {
  LazyPolyglot f;
  const auto lib = publishVql(f,
                              "import \"vlace:lazy\" (nats, partly); "
                              "def head($a) := first(##/nats($a)); "
                              "def twenty($a) := ##/nats($a)[1,20]; "
                              "def late($a) := ##/nats($a)[. > 4][1,3]; "
                              "##",
                              "lib:lazy", {"head", "twenty", "late"});
  const auto at  = f.instantiate(lib);
  const std::vector<abi::Value> one{abi::Value{std::int64_t{1}}};
  EXPECT_EQ(f.call(lib, at, "lib:lazy", "head", one),
            std::vector<std::int64_t>{1});
  std::vector<std::int64_t> twenty(20);
  std::ranges::iota(twenty, 1);
  EXPECT_EQ(f.call(lib, at, "lib:lazy", "twenty", one), twenty);
  EXPECT_EQ(f.call(lib, at, "lib:lazy", "late", one),
            (std::vector<std::int64_t>{5, 6, 7}));
}

TEST_P(PolyglotAgentTest, VagentReadsTheStartOfAnEndlessVlaceList) {
  LazyPolyglot f;
  f.vagent = GetParam();
  const auto agent =
      f.agent("module lib:agent\nimport vlace:lazy (nats)\nevent Boot\n"
              "agent A {\n"
              "  def nth(i: Int): Int { let xs := nats(1)\n xs[i] }\n"
              "  def sum(i: Int): Int { let xs := nats(1)\n"
              "    xs[i] + xs[i + 1] }\n"
              "  def either(i: Int): Int {\n"
              "    (if i > 1 then nats(10) else nats(20))[i] }\n"
              "  def held(i: Int): Int {\n"
              "    let xs := if i > 1 then nats(10) else nats(20)\n"
              "    xs[1] + xs[i] }\n"
              "  on Boot { }\n}\n");
  const auto at = f.instantiate(agent);
  std::vector<std::int64_t> read;
  for (std::int64_t i = 1; i <= 20; ++i)
    for (const auto value :
         f.call(agent, at, "lib:agent", "nth", {abi::Value{i}}))
      read.push_back(value);
  std::vector<std::int64_t> twenty(20);
  std::ranges::iota(twenty, 1);
  EXPECT_EQ(read, twenty);
  EXPECT_EQ(
      f.call(agent, at, "lib:agent", "sum", {abi::Value{std::int64_t{2}}}),
      std::vector<std::int64_t>{5});
  // A list may come out of a conditional.
  const auto pick = [&](const std::string &name, const std::int64_t i) {
    return f.call(agent, at, "lib:agent", name, {abi::Value{i}});
  };
  EXPECT_EQ(pick("either", 2), std::vector<std::int64_t>{11});
  EXPECT_EQ(pick("either", 1), std::vector<std::int64_t>{20});
  EXPECT_EQ(pick("held", 3), std::vector<std::int64_t>{22});
}

TEST(PolyglotLazyTest, VplReadsTheStartOfAnEndlessVlaceList) {
  LazyPolyglot f;
  std::vector<std::int64_t> twenty(20);
  std::ranges::iota(twenty, 1);
  EXPECT_EQ(f.vpl("import 'vlace:lazy' (nats)\n20 ↑ nats 1"), twenty);
  EXPECT_EQ(f.vpl("import 'vlace:lazy' (nats)\nxs ← nats 1\n3 ↑ xs"),
            (std::vector<std::int64_t>{1, 2, 3}));
  EXPECT_EQ(f.vpl("import 'vlace:lazy' (nats)\nxs ← nats 5\nxs[4]"),
            std::vector<std::int64_t>{9});
  // Whatever needs all of it says that there may be no end.
  xanadu::vpl::Executor executor(f.core, f.vm);
  f.vm.setLazyLimits({.maxDeepNodes = 500});
  const auto all =
      executor.execute("import 'vlace:lazy' (nats)\n+/ nats 1", 5'000'000);
  ASSERT_FALSE(all);
  EXPECT_NE(all.error().message.find("may be infinite"), std::string::npos)
      << all.error().message;
}

// -- Lazy arguments (ext.lazy) ------------------------------------------------

TEST_P(PolyglotAgentTest, AnArgumentVlaceNeverUsesIsNeverComputed) {
  LazyPolyglot f;
  f.vagent = GetParam();
  EXPECT_EQ(f.icon("pick(0, 5, delay 1 / 0)"), std::vector<std::string>{"5"});
  EXPECT_EQ(f.icon("pick(1, delay 1 / 0, delay 2 + 4)"),
            std::vector<std::string>{"6"});
  EXPECT_EQ(f.prolog("", "lazy(_B, _B is 1 // 0), pick(0, 5, _B, X)"),
            std::vector<std::string>{"5"});
  EXPECT_EQ(f.prolog("", "lazy(_B, _B is 3 * 3), pick(1, 5, _B, X)"),
            std::vector<std::string>{"9"});

  const std::vector<abi::Value> one{abi::Value{std::int64_t{1}}};
  const auto lib = publishVql(f,
                              "import \"vlace:lazy\" (pick); "
                              "def spin($n) := spin($n + 1); "
                              "def unused($a) := pick(0, $a, lazy(spin($a))); "
                              "def used($a) := pick(1, $a, lazy($a + 8)); ##",
                              "lib:args", {"unused", "used"});
  const auto at  = f.instantiate(lib);
  EXPECT_EQ(f.call(lib, at, "lib:args", "unused", one),
            std::vector<std::int64_t>{1});
  EXPECT_EQ(f.call(lib, at, "lib:args", "used", one),
            std::vector<std::int64_t>{9});

  const auto agent =
      f.agent("module lib:picker\nimport vlace:lazy (pick)\nevent Boot\n"
              "agent A {\n"
              "  def unused(i: Int): Int { pick(0, i, lazy 1 / (i - i)) }\n"
              "  def used(i: Int): Int { pick(1, i, lazy i + 8) }\n"
              "  def boom(i: Int): Int { 1 / (i - i) }\n"
              "  def local(i: Int): Int { let x := lazy boom(i)\n"
              "    pick(0, i, x) }\n"
              "  def through(i: Int, x: Lazy<Int>): Int { pick(0, i, x) }\n"
              "  def param(i: Int): Int { through(i, lazy boom(i)) }\n"
              "  on Boot { }\n}\n");
  const auto there = f.instantiate(agent);
  EXPECT_EQ(f.call(agent, there, "lib:picker", "unused", one),
            std::vector<std::int64_t>{1});
  EXPECT_EQ(f.call(agent, there, "lib:picker", "used", one),
            std::vector<std::int64_t>{9});
  // A lazy local or parameter goes on unevaluated too.
  EXPECT_EQ(f.call(agent, there, "lib:picker", "local", one),
            std::vector<std::int64_t>{1});
  EXPECT_EQ(f.call(agent, there, "lib:picker", "param", one),
            std::vector<std::int64_t>{1});
}

TEST_P(PolyglotAgentTest, VagentTakesAndGivesAVlaceBoolAsInt) {
  LazyPolyglot f;
  f.vagent = GetParam();
  std::ignore =
      publishFun(f, "big n = n > 3;\nflip b = if b then False else True;\n",
                 "vlace:truth");
  std::ignore = publishFun(
      f.source, "big n = n > 3;\nflip b = if b then False else True;\n",
      "vlace:truth");
  const auto agent =
      f.agent("module lib:truth\nimport vlace:truth (big, flip)\nevent Boot\n"
              "agent A {\n"
              "  def is_big(i: Int): Int { big(i) }\n"
              "  def small(i: Int): Int { flip(big(i)) }\n"
              "  on Boot { }\n}\n");
  const auto at  = f.instantiate(agent);
  const auto run = [&](const std::string &name, const std::int64_t i) {
    return f.call(agent, at, "lib:truth", name, {abi::Value{i}});
  };
  EXPECT_EQ(run("is_big", 5), Answers{1});
  EXPECT_EQ(run("is_big", 2), Answers{0});
  EXPECT_EQ(run("small", 5), Answers{0});
  EXPECT_EQ(run("small", 2), Answers{1});
}

// A Bool inside a list answer is not converted, so VAgent must not take the
// answer for an Int or for the Ints a [Int] holds: it is an opaque Cell,
// passed on unread, and arithmetic or indexing on it is refused. A direct
// Bool stays an Int.
TEST_P(PolyglotAgentTest, VagentRefusesAVlaceBoolListAsInts) {
  LazyPolyglot f;
  f.vagent               = GetParam();
  const std::string text = "flags n = [n > 1, n > 3];\nbig n = n > 3;\n";
  std::ignore            = publishFun(f, text, "vlace:flags");
  std::ignore            = publishFun(f.source, text, "vlace:flags");
  const auto body        = [](const std::string &def) {
    return "module lib:flags\nimport vlace:flags (flags, big)\nevent Boot\n"
                  "agent A {\n  " +
           def + "\n  on Boot { }\n}\n";
  };
  for (const std::string def : {"def a(i: Int): Int { flags(i) + 1 }",
                                "def a(i: Int): Int { flags(i)[1] }",
                                "def a(i: Int): Int { flags(i) * 2 }"}) {
    SCOPED_TRACE(def);
    try {
      std::ignore = f.agent(body(def));
      ADD_FAILURE() << "a Bool list was taken for Ints";
    } catch (const std::runtime_error &error) {
      EXPECT_THAT(error.what(), testing::Not(testing::HasSubstr("no module")));
    }
  }
  // Both foreign-signature paths agree: the ABI signature and the VLACE
  // scheme an unsigned export carries. The name Bool never becomes a VAgent
  // type.
  const auto bools = [](const auto &self,
                        const xanadu::vagent::Type &type) -> bool {
    return type.name == "Bool" ||
           std::ranges::any_of(type.arguments, [&](const auto &argument) {
             return self(self, argument);
           });
  };
  const xanadu::vagent::Type opaque{"<any>", {}};
  for (const bool signed_ : {true, false}) {
    SCOPED_TRACE(signed_ ? "signed" : "scheme");
    auto list =
        abi::findImportTarget(f.source.vm, "vlace:flags",
                              abi::ExportKey{std::string{"flags"}}, "test");
    auto one = abi::findImportTarget(
        f.source.vm, "vlace:flags", abi::ExportKey{std::string{"big"}}, "test");
    ASSERT_TRUE(list.has_value() && one.has_value());
    ASSERT_TRUE(list->signature.has_value() && one->signature.has_value());
    if (signed_) {
      EXPECT_EQ(xanadu::vagent::signatureType(list->signature->answer), opaque);
      EXPECT_EQ(xanadu::vagent::signatureType(one->signature->answer),
                (xanadu::vagent::Type{"Int", {}}));
      continue;
    }
    list->signature.reset();
    one->signature.reset();
    const auto listed = xanadu::vagent::foreignSignature(f.source.core, *list);
    EXPECT_EQ(listed.result, opaque);
    EXPECT_FALSE(listed.boolResult);
    const std::vector<xanadu::vagent::Type> intParameter{{"Int", {}}};
    EXPECT_EQ(listed.parameters, intParameter);
    const auto direct = xanadu::vagent::foreignSignature(f.source.core, *one);
    EXPECT_EQ(direct.result, (xanadu::vagent::Type{"Int", {}}));
    EXPECT_TRUE(direct.boolResult);
    for (const auto &type : {listed.result, direct.result})
      EXPECT_FALSE(bools(bools, type));
  }
  // Held and left unread it is harmless; the scalar Bool is still an Int.
  const auto agent =
      f.agent(body("def a(i: Int): Int { let xs := flags(i)\n big(i) }"));
  const auto at = f.instantiate(agent);
  EXPECT_EQ(f.call(agent, at, "lib:flags", "a", {abi::Value{std::int64_t{5}}}),
            Answers{1});
}

TEST(PolyglotLazyTest, VlaceLeavesAnArgumentALazyFormalMayNotUse) {
  LazyPolyglot f;
  const auto lib = publishVql(
      f,
      "def choose($c, $x: lazy Int) := { if ($c = 1) return ($x + $x) "
      "else return (7) }; ##",
      "lib:choose", {"choose"});
  const auto icon = publishIcon(
      f,
      "procedure choice(c, x, y := delay 1) if c = 1 then x + x else 7 end\n"
      "choice(0, 1)",
      "lib:choice");
  std::ignore     = lib;
  std::ignore     = icon;
  const auto main = publishFun(
      f,
      "import \"lib:choose\" (choose);\nimport \"lib:choice\" (choice);\n"
      "vql c = choose c (12 / c);\n"
      "icon c = choice c (12 / c) 0;\n",
      "vlace:caller");
  const auto at = f.instantiate(main);
  for (const std::string name : {"vql", "icon"}) {
    EXPECT_EQ(
        f.call(main, at, "vlace:caller", name, {abi::Value{std::int64_t{0}}}),
        std::vector<std::int64_t>{7})
        << name;
    EXPECT_EQ(
        f.call(main, at, "vlace:caller", name, {abi::Value{std::int64_t{1}}}),
        std::vector<std::int64_t>{24})
        << name;
  }
}

TEST_P(PolyglotAgentTest, VagentHasLazyLocalsAndParameters) {
  LazyPolyglot f;
  f.vagent         = GetParam();
  const auto agent = f.agent(
      "module lib:own\nevent Boot\n"
      "agent A {\n"
      "  def boom(i: Int): Int { 1 / (i - i) }\n"
      "  def unused(i: Int): Int { let x := lazy boom(i)\n i }\n"
      "  def used(i: Int): Int { let x := lazy boom(i)\n"
      "    if x > 0 then 1 else 8 }\n"
      "  def twice(i: Int): Int { let x: Lazy<Int> := lazy i + 1\n"
      "    let y: Int := x\n x * y }\n"
      "  def before(i: Int): Int { let y := i\n let x := lazy y + 1\n"
      "    y := 50\n x + y }\n"
      "  def take(n: Int, x: Lazy<Int>): Int { if n > 0 then x else 7 }\n"
      "  def skip(i: Int): Int { take(0, lazy boom(i)) }\n"
      "  def give(i: Int): Int { take(1, lazy i * 3) + take(1, i) }\n"
      "  def down(n: Int, x: Lazy<Int>): Int {\n"
      "    if n == 0 then x else down(n - 1, lazy x + n) }\n"
      "  def sum(i: Int): Int { down(i, lazy down(2, lazy 10)) }\n"
      "  def whole(i: Int): Int { force (i + 1) }\n"
      "  def typed(i: Int): Int { let x: Lazy<Int> := lazy boom(i)\n i }\n"
      "  def minus(i: Int): Int { let x := lazy -i\n x + force -i }\n"
      "  on Boot { }\n}\n");
  const auto at  = f.instantiate(agent);
  const auto run = [&](const std::string &name) {
    return f.call(agent, at, "lib:own", name, {abi::Value{std::int64_t{3}}});
  };
  using Results = std::vector<std::int64_t>;
  EXPECT_EQ(run("unused"), Results{3});
  EXPECT_EQ(run("used"), Results{8});
  EXPECT_EQ(run("twice"), Results{16});
  EXPECT_EQ(run("before"), Results{54});
  EXPECT_EQ(run("skip"), Results{7});
  EXPECT_EQ(run("give"), Results{12});
  EXPECT_EQ(run("sum"), Results{19});
  EXPECT_EQ(run("whole"), Results{4});
  EXPECT_EQ(run("typed"), Results{3});
  EXPECT_EQ(run("minus"), Results{-6});
}

// -- VLACE over another language's generator ----------------------------------

TEST(PolyglotLazyTest, VlaceReadsOnlyTheAnswersItNeeds) {
  LazyPolyglot f;
  const auto icon = publishIcon(
      f, "procedure seqn(n) 1 to n end\nprocedure none(n) n > n end\nseqn(1)",
      "lib:seq");
  std::ignore     = icon;
  const auto main = publishFun(
      f,
      "import \"lib:seq\" (seqn, none);\n"
      "start n = take 20 (seqn n);\n"
      "first n = head (seqn n);\n"
      "past n = if any (fn x => x > 40) (seqn n) then 1 else 0;\n"
      "never n = if any (fn x => x > n) (seqn 9) then 1 else 0;\n"
      "total n = fold (fn a x => a + x) 0 (seqn n);\n"
      "many n = length (seqn n);\n"
      "nothing n = take 0 (seqn n);\n"
      "all n = take n $ seqn 3;\n"
      "empty n = fold (fn a x => a + x) 5 (none n) + length (none n);\n",
      "vlace:bounded");
  const auto at  = f.instantiate(main);
  const auto run = [&](const std::string &name, const std::int64_t n) {
    return f.call(main, at, "vlace:bounded", name, {abi::Value{n}});
  };
  using Results               = std::vector<std::int64_t>;
  constexpr std::int64_t huge = 100'000'000;
  Results twenty(20);
  std::ranges::iota(twenty, 1);
  EXPECT_EQ(run("start", huge), twenty);
  EXPECT_EQ(run("start", 2), (Results{1, 2}));
  EXPECT_EQ(run("first", huge), Results{1});
  EXPECT_EQ(run("past", huge), Results{1});
  EXPECT_EQ(run("never", 9), Results{0});
  EXPECT_EQ(run("total", 100), Results{5050});
  EXPECT_EQ(run("many", 1000), Results{1000});
  EXPECT_EQ(run("nothing", huge), Results{});
  EXPECT_EQ(run("all", 10), (Results{1, 2, 3}));
  EXPECT_EQ(run("empty", 1), Results{5});
}

TEST(PolyglotLazyTest, VlacesBoundedFormsAskForNoFunctionTheyDoNotUse) {
  LazyPolyglot f;
  std::ignore = publishIcon(
      f, "procedure none(n) n > n end\nprocedure one(n) n end\none(1)",
      "lib:seq");
  std::ignore =
      publishIcon(f, "procedure length(n) 101 end\nlength(1)", "lib:own");
  const auto main =
      publishFun(f,
                 "import \"lib:seq\" (none, one);\n"
                 "bad n = bad n;\n"
                 "noany n = if any (bad n) (none n) then 1 else 0;\n"
                 "nofold n = fold (bad n) 42 (none n);\n",
                 "vlace:unused");
  const auto at = f.instantiate(main);
  const std::vector<abi::Value> one{abi::Value{std::int64_t{1}}};
  EXPECT_EQ(f.call(main, at, "vlace:unused", "noany", one), Answers{0});
  EXPECT_EQ(f.call(main, at, "vlace:unused", "nofold", one), Answers{42});

  // An imported `length` is no form of VLACE's.
  EXPECT_EQ(f.vlace("import \"lib:seq\" (one);\n"
                    "import \"lib:own\" (length);\nlength (one 1)"),
            "[101]");
}

TEST(PolyglotLazyTest, VplPassesAnElementToALazyAnswer) {
  LazyPolyglot f;
  EXPECT_EQ(f.vpl("import 'vlace:lazy' (nats)\nxs ← 4 5 6\n2 ↑ nats xs[1]"),
            (Answers{5, 6}));
}

// -- Lazy values and Vprolog's predicates
// --------------------------------------

/// lib:lazily, in Vprolog: predicates that read only some of what they are
/// passed, and ones whose answers are lazy where they are made.
constexpr std::string_view kLazily = R"(
either(0, A, _, A).
either(1, _, B, B).
second([_, B | _], B).
is_two(2).
later(X) :- lazy(X, X is 40 + 2).
held(N, box(N, Y)) :- lazy(Y, Y is N * 2).
never(X) :- lazy(X, X is 1 // 0).
more(X) :- member(N, [1, 2, 3]), lazy(X, X is N * 10).
from(N, [N | T]) :- lazy(T, (M is N + 1, from(M, T))).
)";

struct LazyPredicates : LazyPolyglot {
  Published lazily = logic(kLazily, "lib:lazily");

  /// What the plain Vicon expression @p source gives, with the names of
  /// lib:lazily.
  Texts goal(const std::string &source, const std::size_t most = 30) {
    return icon("import \"lib:lazily\" (either, second, is_two, later, held, "
                "never, more)\n" +
                    source,
                most);
  }
  /// The solutions of X in @p query, over the same names, and how many lazy
  /// bodies ran for it.
  Texts ask(const std::string &query, const std::string &clauses = "") {
    const auto before = vm.lazyCounts().bodies;
    auto out          = ::prolog(*this,
                                 ":- import(\"lib:lazily\", [either, second, is_two, "
                                          "later, held, never, more, from]).\n" +
                                     clauses,
                                 query);
    bodies            = vm.lazyCounts().bodies - before;
    return out;
  }
  std::uint64_t bodies{0};
};

TEST(PolyglotLazyTest, APredicateEvaluatesALazyArgumentWhereAClauseNeedsIt) {
  LazyPredicates f;
  EXPECT_EQ(f.goal("either(0, 5, delay 1 / 0, _)"), Texts{"5"});
  EXPECT_EQ(f.goal("either(1, delay 1 / 0, delay 2 + 4, _)"), Texts{"6"});
  EXPECT_EQ(f.goal("is_two(delay 1 + 1) & 9"), Texts{"9"});
  EXPECT_EQ(f.goal("is_two(delay 1 + 2) & 9"), Texts{});

  EXPECT_EQ(f.ask("lazy(_B, _B is 1 // 0), either(0, 5, _B, X)"), Texts{"5"});
  EXPECT_EQ(f.bodies, 0U);
  EXPECT_EQ(f.ask("lazy(_B, _B is 3 * 3), either(1, 5, _B, X)"), Texts{"9"});
  EXPECT_EQ(f.ask("lazy(_B, _B is 1 + 1), is_two(_B), X = yes"), Texts{"yes"});
  EXPECT_EQ(f.ask("lazy(_T, _T = [8 | _U]), second([7 | _T], X)"), Texts{"8"});

  const std::string import = "import \"lib:lazily\" (either, second, is_two);\n"
                             "nats n = n : nats (n + 1);\n";
  EXPECT_EQ(f.vlace(import + "either 0 5 (1 / 0) _"), "[5]");
  EXPECT_EQ(f.vlace(import + "either 1 (1 / 0) (2 + 4) _"), "[6]");
  // A list with no end is made as far as the clause reads it.
  EXPECT_EQ(f.vlace(import + "second (nats 1) _"), "[2]");
}

TEST(PolyglotLazyTest, AVqlModulePassesAPredicateALazyArgument) {
  LazyPredicates f;
  const auto lib =
      publishVql(f,
                 "import \"lib:lazily\" (either); "
                 "def spin($n) := spin($n + 1); "
                 "def unused($a) := either(0, $a, lazy(spin($a)), _); "
                 "def used($a) := either(1, $a, lazy($a + 8), _); ##",
                 "vql:lazily", {"unused", "used"});
  const auto at = f.instantiate(lib);
  const std::vector<abi::Value> one{abi::Value{std::int64_t{1}}};
  EXPECT_EQ(f.call(lib, at, "vql:lazily", "unused", one), Answers{1});
  EXPECT_EQ(f.call(lib, at, "vql:lazily", "used", one), Answers{9});
}

TEST_P(PolyglotAgentTest, AnAgentPassesAPredicateALazyArgument) {
  LazyPredicates f;
  f.vagent = GetParam();
  {
    xanadu::vprolog::Compiler compiler(f.source.core, f.source.vm);
    xanadu::vprolog::Parser parser(kLazily);
    compiler.compileProgram(parser.parseProgram());
    auto made = compiler.moduleOf("lib:lazily", "1");
    ASSERT_TRUE(made) << made.error().message;
    EXPECT_EQ(publish(f.source, *made).id, f.lazily.id);
  }
  const auto agent =
      f.agent("module lib:chooser\nimport lib:lazily (either)\nevent Boot\n"
              "agent A {\n"
              "  def unused(i: Int): Int {"
              " either(0, i, lazy 1 / (i - i), _) }\n"
              "  def used(i: Int): Int { either(1, i, lazy i + 8, _) }\n"
              "  on Boot { }\n}\n");
  const auto at = f.instantiate(agent);
  const std::vector<abi::Value> one{abi::Value{std::int64_t{1}}};
  EXPECT_EQ(f.call(agent, at, "lib:chooser", "unused", one), Answers{1});
  EXPECT_EQ(f.call(agent, at, "lib:chooser", "used", one), Answers{9});
}

TEST(PolyglotLazyTest, WhatAPredicateAnswersLazilyIsEvaluatedForItsCaller) {
  // Another language asked for no lazy answer, so it sees none.
  LazyPredicates f;
  EXPECT_EQ(f.goal("later(_)"), Texts{"42"});
  EXPECT_EQ(f.goal("held(3, _)"), Texts{"box(3, 6)"});
  EXPECT_EQ(f.goal("more(_)"), (Texts{"10", "20", "30"}));
  EXPECT_EQ(f.vpl("import 'lib:lazily' (later more)\nlater _"), Answers{42});
  EXPECT_EQ(f.vpl("import 'lib:lazily' (later more)\nmore _"),
            (Answers{10, 20, 30}));
  const std::string import = "import \"lib:lazily\" (later, held, more);\n";
  EXPECT_EQ(f.vlace(import + "later _"), "[42]");
  EXPECT_EQ(f.vlace(import + "more _"), "[10, 20, 30]");
}

TEST(PolyglotLazyTest, AVqlModuleIsAnsweredTheValueOfALazyAnswer) {
  LazyPredicates f;
  const auto lib =
      publishVql(f,
                 "import \"lib:lazily\" (later, more); def a() := later(_); "
                 "def b() := more(_); ##",
                 "vql:later", {"a", "b"});
  const auto at = f.instantiate(lib);
  EXPECT_EQ(f.call(lib, at, "vql:later", "a", {}), Answers{42});
  EXPECT_EQ(f.call(lib, at, "vql:later", "b", {}), (Answers{10, 20, 30}));
}

TEST(PolyglotLazyTest, AVprologProgramGetsAPredicatesLazyAnswerAsItIs) {
  // It knows of lazy values, so it reads one when it needs it.
  LazyPredicates f;
  EXPECT_EQ(f.ask("later(_Y), X = 1"), Texts{"1"});
  EXPECT_EQ(f.bodies, 0U);
  EXPECT_EQ(f.ask("never(_Y), X = 1"), Texts{"1"});
  EXPECT_EQ(f.ask("later(X)"), Texts{"42"});
  EXPECT_EQ(f.ask("held(3, box(_, X))"), Texts{"6"});
  EXPECT_EQ(f.ask("more(X)"), (Texts{"10", "20", "30"}));
  EXPECT_EQ(f.ask("from(1, [_, _, X | _])"), Texts{"3"});
}

TEST(PolyglotLazyTest, ALazyGoalOfAPredicateIsItsModules) {
  LazyPredicates f;
  auto signer = xanadu::identity::StandardCryptoEngine::generate();
  ASSERT_TRUE(signer);
  auto list =
      std::make_shared<abi::RevocationList>(std::vector{signer->publicKey()});
  f.runtime->setRevocations(list);
  // The host revokes the module between the answer and its first reading.
  bool revoke = false;
  std::ignore = f.vm.setHostService(
      std::string{zigzag::vortex::kOutputService},
      [&](const zigzag::vortex::HostRequest &) -> zigzag::vortex::HostAnswer {
        if (!revoke) return std::nullopt;
        const auto made = abi::signRevocation(
            *signer, {.id           = f.lazily.id,
                      .reason       = abi::ModuleRevocationReason::Vulnerable,
                      .supersededBy = std::nullopt,
                      .sequence     = 1,
                      .signer       = {},
                      .signature    = {}});
        EXPECT_TRUE(made && list->add(*made));
        return std::nullopt;
      });
  const std::string query = "later(_Y), nl, X is _Y + 0";
  EXPECT_EQ(f.ask(query), Texts{"42"});
  revoke          = true;
  const auto said = thrown([&] { std::ignore = f.ask(query); });
  EXPECT_NE(said.find("revoked (vulnerable)"), std::string::npos) << said;
}

TEST(PolyglotLazyTest, AVlaceFunctionReadsALazyTermAsItNeedsIt) {
  LazyPredicates f;
  std::ignore =
      publishFun(f,
                 "total xs = case xs of [] => 0 ;"
                 " (x : r) => x + total r;\n"
                 "two xs = case xs of [] => 0 ;"
                 " (a : t) => a + (case t of [] => 0 ;"
                 " (b : r) => b);\n"
                 "same xs k = if k == 0 then total xs else k;\n"
                 "left p = case p of (a, b) => a;\n"
                 "upto n = if n == 0 then [] else n : upto (n - 1);\n",
                 "vlace:reads");
  const auto ask = [&](const std::string &query) {
    return ::prolog(f,
                    ":- import(\"vlace:reads\", [total, two, same, left, "
                    "upto]).\n"
                    ":- import(\"lib:lazily\", [from]).\n",
                    query);
  };
  EXPECT_EQ(ask("lazy(_L, _L = [1, 2, 3]), total(_L, X)"), Texts{"6"});
  EXPECT_EQ(ask("from(1, _L), two(_L, X)"), Texts{"3"});
  EXPECT_EQ(ask("lazy(_L, from(4, _L)), two(_L, X)"), Texts{"9"});
  EXPECT_EQ(ask("lazy(_L, _L is 1 // 0), same(_L, 8, X)"), Texts{"8"});
  EXPECT_EQ(ask("lazy(_B, _B is 1 // 0), left('Tuple'(3, _B), X)"), Texts{"3"});
  // One lazy value that is no list is a list of it.
  const auto icon = [&](const std::string &source) {
    return f.icon("import \"vlace:reads\" (total, two, same, left, upto)\n" +
                  source);
  };
  EXPECT_EQ(icon("total(delay 3 + 4)"), Texts{"7"});
  EXPECT_EQ(icon("same(delay 1 / 0, 6)"), Texts{"6"});
  EXPECT_EQ(icon("upto(1 | 2)"), (Texts{"1", "2", "1"}));
}

TEST(PolyglotLazyTest, AnswersTakenOneAtATimeGoThroughEveryCombination) {
  LazyPolyglot f;
  publishIcon(f, kSeq, "lib:seq");
  std::ignore    = publishFun(f,
                              "upto n = if n == 0 then [] else n : upto (n - 1);\n"
                                 "plus a b = a * 10 + b;\n",
                              "vlace:each");
  const auto lib = publishVql(f,
                              "import \"vlace:each\" (upto, plus); "
                              "import \"lib:seq\" (seqn); "
                              "def all() := upto(seqn(3)); "
                              "def some() := ##/upto(seqn(3))[1,4]; "
                              "def pairs() := "
                              "##/plus(seqn(2), seqn(2))[. > 0]; "
                              "##",
                              "vql:each", {"all", "some", "pairs"});
  const auto at  = f.instantiate(lib);
  EXPECT_EQ(f.call(lib, at, "vql:each", "all", {}),
            (Answers{1, 2, 1, 3, 2, 1}));
  EXPECT_EQ(f.call(lib, at, "vql:each", "some", {}), (Answers{1, 2, 1, 3}));
  EXPECT_EQ(f.call(lib, at, "vql:each", "pairs", {}),
            (Answers{11, 12, 21, 22}));
  EXPECT_EQ(f.vpl("import 'vlace:each' (upto)\nupto 2 0 3"),
            (Answers{2, 1, 3, 2, 1}));
}

TEST(PolyglotLazyTest, TheHostIsAskedToPrintAValueNotALazyOne) {
  LazyPredicates f;
  std::ignore = publishFun(f, "say n = putStr n >> pure 5;\n", "vlace:say");
  Console console{f.vm};
  EXPECT_EQ(f.icon("write(delay 2 + 3) & 1"), Texts{"1"});
  EXPECT_EQ(console.taken(), "5\n");
  EXPECT_EQ(f.icon("import \"lib:lazily\" (held)\nwrite(held(3, _)) & 1"),
            Texts{"1"});
  EXPECT_EQ(console.taken(), "box(3, 6)\n");
  EXPECT_EQ(f.ask("lazy(_Y, _Y = f(1, [a])), write(_Y), X = 1"), Texts{"1"});
  EXPECT_EQ(console.taken(), "f(1, [a])");
  EXPECT_EQ(f.ask("held(4, _Y), print(_Y), nl, X = 1"), Texts{"1"});
  EXPECT_EQ(console.taken(), "box(4, 8)\n");
  EXPECT_EQ(f.icon("import \"vlace:say\" (say)\nsay(delay 6 * 7)"), Texts{"5"});
  EXPECT_EQ(console.taken(), "42");
}

TEST(PolyglotLazyTest, TheSharedCompareRuleReadsALazyValue) {
  // std:list and the compare rules are Vortex code that knows nothing of lazy
  // values, so a caller evaluates what it passes.
  LazyPredicates f;
  EXPECT_EQ(f.icon("import \"std:list\" (range)\nrange(delay 1 + 2)"),
            (Texts{"1", "2", "3"}));
  EXPECT_EQ(f.ask("held(1, _A), held(2, _B), compare(X, _A, _B)"), Texts{"<"});
  EXPECT_EQ(f.ask("held(2, _A), held(1, _B), msort([_A, _B], [X | _])"),
            Texts{"box(1, 2)"});
}

TEST_P(PolyglotAgentTest, EveryAgentsDefOfAMultiAgentModuleIsCallable) {
  // Each of three agents exports one def, and each def reads a def of its own
  // agent, so a call must enter the agent that declares it. A VLACE module
  // calls all three through links.
  Polyglot f;
  f.vagent = GetParam();
  const auto lib =
      f.agent("module lib:three\nevent Boot\n"
              "agent A1 {\n  def h1(x: Int): Int { x + 1 }\n"
              "  def d1(x: Int): Int { h1(x) * 2 }\n  on Boot { }\n}\n"
              "agent A2 {\n  def h2(x: Int): Int { x + 20 }\n"
              "  def d2(x: Int): Int { h2(x) * 3 }\n  on Boot { }\n}\n"
              "agent A3 {\n  def h3(x: Int): Int { x + 300 }\n"
              "  def d3(x: Int): Int { h3(x) * 4 }\n  on Boot { }\n}\n");
  const auto at   = f.instantiate(lib);
  const auto five = std::vector<abi::Value>{abi::Value{std::int64_t{5}}};
  EXPECT_EQ(f.call(lib, at, "lib:three", "d1", five),
            std::vector<std::int64_t>{12});
  EXPECT_EQ(f.call(lib, at, "lib:three", "d2", five),
            std::vector<std::int64_t>{75});
  EXPECT_EQ(f.call(lib, at, "lib:three", "d3", five),
            std::vector<std::int64_t>{1220});
  EXPECT_EQ(f.call(lib, at, "lib:three", "h3", five),
            std::vector<std::int64_t>{305});
  // A VAgent def answers through a closure, which VLACE reads as a list of
  // its answers unless the import says it answers one Int.
  const auto fun =
      f.fun("import \"lib:three\" (d1 \"Int -> Int\", d2 \"Int -> Int\", "
            "d3 \"Int -> Int\");\n"
            "all x = d1 x + d2 x + d3 x;\n",
            "vlace:three");
  EXPECT_EQ(f.call(fun, f.instantiate(fun), "vlace:three", "all", five),
            std::vector<std::int64_t>{12 + 75 + 1220});
}

/// Which frontend writes a module of a mixed chain.
enum class Lang { Vlace, Vql, Vicon };

/// Publishes the @p k-th module of a chain at "chain:m<k>": @p filler plain
/// statements of its own, and `top<k>`, which answers what `top<k-1>` of the
/// module before it answers, plus one. Module 1 answers its argument plus one.
/// A VLACE import of another language's export says it answers one Int, since
/// a closure or a generator would answer a list of answers to VLACE.
Published publishChainModule(Polyglot &f, const Lang lang, const std::size_t k,
                             const std::size_t filler) {
  const std::string path = "chain:m" + std::to_string(k);
  const std::string prev = "chain:m" + std::to_string(k - 1);
  const std::string top  = "top" + std::to_string(k);
  const std::string last = "top" + std::to_string(k - 1);
  const auto name        = [&](const std::size_t j) {
    return "g" + std::to_string(k) + "_" + std::to_string(j);
  };
  std::string src;
  switch (lang) {
  case Lang::Vlace:
    if (k > 1)
      src += "import \"" + prev + "\" (" + last + " \"Int -> Int\");\n";
    for (std::size_t j = 1; j <= filler; ++j)
      src += name(j) + " x = x + " + std::to_string(j) + ";\n";
    src += top + " x = " + (k > 1 ? last + " x + 1" : "x + 1") + ";\n";
    return f.fun(src, path);
  case Lang::Vql:
    if (k > 1) src += "import \"" + prev + "\" (" + last + "); ";
    for (std::size_t j = 1; j <= filler; ++j)
      src += "def pure " + name(j) + "($a: Int): Int := $a + " +
             std::to_string(j) + "; ";
    src += "def pure " + top +
           "($a: Int): Int := " + (k > 1 ? last + "($a)" : "$a") + " + 1; ##";
    return publishVql(f, src, path, {top});
  case Lang::Vicon:
    if (k > 1) src += "import \"" + prev + "\" (" + last + ")\n";
    for (std::size_t j = 1; j <= filler; ++j)
      src += "procedure " + name(j) + "(n) n + " + std::to_string(j) + " end\n";
    src += "procedure " + top + "(n) " + (k > 1 ? last + "(n)" : "n") +
           " + 1 end\n" + top + "(0)";
    return publishIcon(f, src, path);
  }
  throw std::logic_error("unknown language");
}

/// Builds a chain of @p langs, one module each, and calls the last one with 0:
/// the answer is the chain's length.
std::vector<std::int64_t> runChain(const std::vector<Lang> &langs,
                                   const std::size_t filler) {
  Polyglot f;
  for (std::size_t k = 1; k <= langs.size(); ++k)
    std::ignore = publishChainModule(f, langs[k - 1], k, filler);
  const auto set = f.context->moduleSet();
  if (!set) throw std::runtime_error(set.error().message);
  const auto id =
      f.context->lookup(*set, "chain:m" + std::to_string(langs.size()));
  if (!id) throw std::runtime_error("no top module");
  const Published top{*id, *set};
  return f.call(
      top, f.instantiate(top), "chain:m" + std::to_string(langs.size()),
      "top" + std::to_string(langs.size()), {abi::Value{std::int64_t{0}}});
}

TEST(PolyglotModuleTest,
     AVlaceModuleTakingAListOfAnswersForOneIsRefusedByName) {
  // A bare import of a Vicon procedure or a VQL def answers the list of its
  // answers. Adding one to that list is refused when the module is built,
  // naming the import, rather than when it runs, where the list's cell read
  // as a string to Add.
  Polyglot f;
  publishIcon(f, "procedure p(n) n + 1 end\np(0)", "icon:p");
  publishVql(f, "def pure q($a: Int): Int := $a + 1; ##", "vql:q", {"q"});
  const auto five = std::vector<abi::Value>{abi::Value{std::int64_t{5}}};
  for (const std::string name : {"p", "q"}) {
    const std::string from = name == "p" ? "icon:p" : "vql:q";
    const auto refused     = thrown([&] {
      f.fun("import \"" + from + "\" (" + name + ");\nt x = " + name +
                    " x + 1;\n",
                "vlace:bare_" + name);
    });
    EXPECT_NE(refused.find("'" + name + "' answers the list of its answers"),
              std::string::npos)
        << refused;
    const auto first = f.fun("import \"" + from + "\" (" + name +
                                 ");\nt x = head (" + name + " x) + 1;\n",
                             "vlace:head_" + name);
    EXPECT_EQ(
        f.call(first, f.instantiate(first), "vlace:head_" + name, "t", five),
        std::vector<std::int64_t>{7});
    const auto signed_ =
        f.fun("import \"" + from + "\" (" + name +
                  " \"Int -> Int\");\nt x = " + name + " x + 1;\n",
              "vlace:signed_" + name);
    EXPECT_EQ(f.call(signed_, f.instantiate(signed_), "vlace:signed_" + name,
                     "t", five),
              std::vector<std::int64_t>{7});
  }
}

TEST(PolyglotModuleTest,
     ChainsOfVlaceAndVqlModulesInAnyOrderAnswerTheirLength) {
  // A VQL def's typed parameter holds a guard; a VLACE callee below it writes
  // its own cells, so the guard joins the group of the VQL caller above and is
  // validated at the def's ReturnFrame.
  using L = Lang;
  for (const auto &langs : std::vector<std::vector<Lang>>{
           {L::Vql, L::Vql, L::Vql, L::Vql},
           {L::Vql, L::Vlace, L::Vql},
           {L::Vlace, L::Vql, L::Vql},
           {L::Vql, L::Vql, L::Vlace, L::Vql},
           {L::Vlace, L::Vql, L::Vql, L::Vlace, L::Vql, L::Vql}}) {
    std::string order;
    for (const auto lang : langs) order += lang == L::Vql ? "Q" : "V";
    EXPECT_EQ(runChain(langs, 1),
              std::vector<std::int64_t>{std::int64_t(langs.size())})
        << order;
  }
}

TEST(PolyglotModuleTest,
     AChainOfAlternatingVlaceAndVqlModulesAnswersItsLength) {
  for (const std::size_t n : {2, 3, 4, 8}) {
    std::vector<Lang> langs;
    for (std::size_t k = 1; k <= n; ++k)
      langs.push_back(k % 2 == 1 ? Lang::Vlace : Lang::Vql);
    for (const std::size_t filler : {0, 5})
      EXPECT_EQ(runChain(langs, filler),
                std::vector<std::int64_t>{std::int64_t(n)})
          << n << " modules, " << filler << " fillers";
  }
}

TEST(PolyglotModuleTest, AVlaceChainThroughAViconModuleAnswersItsLength) {
  for (const std::size_t n : {3, 5, 8}) {
    std::vector<Lang> langs(n, Lang::Vlace);
    for (const std::size_t at : {std::size_t{0}, n / 2, n - 1}) {
      auto mixed = langs;
      mixed[at]  = Lang::Vicon;
      EXPECT_EQ(runChain(mixed, 3), std::vector<std::int64_t>{std::int64_t(n)})
          << n << " modules, Vicon at " << at;
    }
  }
}

} // namespace

// PolyglotScaleTest: large-module stress and cell-growth measurements.
// The cases' Meter holds the fixture of this file's anonymous namespace; GCC
// would otherwise warn that a header class has a field of internal linkage.
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wsubobject-linkage"
#endif
#include "polyglot_scale_cases.hpp"
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic pop
#endif
