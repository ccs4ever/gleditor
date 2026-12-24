/**
 * @file polyglot_module_test.cpp
 * @brief Modules of every frontend in one Context (OAF-23 step 4): one VQL
 *        module, and a Vicon, Vprolog, VAgent, VLACE and VPL module that each
 *        link to it, published side by side and called in the same context;
 *        plain VLACE and VPL programs calling it there too;
 *        and calls into image code: a Vicon generator and a VAgent def,
 *        each run in the calling instance's image.
 */
#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <exception>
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

#include "../support/vortex_abi_fixture.hpp"
#include "common/xanadu/vagent/decls.hpp"
#include "common/xanadu/vagent/frontend.hpp"
#include "common/xanadu/vagent/module.hpp"
#include "common/xanadu/vicon/compiler.hpp"
#include "common/xanadu/vlace/compiler.hpp"
#include "common/xanadu/vlace/parser.hpp"
#include "common/xanadu/vortex/logic_compile.hpp"
#include "common/xanadu/vortex/module_abi.hpp"
#include "common/xanadu/vortex/module_builder.hpp"
#include "common/xanadu/vortex/module_link.hpp"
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
                                   "sum3 a b c = add a (inc b + c);\n"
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
    auto artifacts = xanadu::vagent::compileArtifacts(program, {}, &imports);
    if (!artifacts) throw std::runtime_error(artifacts.error().front().detail);
    auto image = xanadu::vagent::lowerProgram(
        artifacts->program, source.core, source.vm, {}, &artifacts->expansion,
        &artifacts->fragmentInfo);
    if (!image) throw std::runtime_error(image.error().front().detail);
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

TEST(PolyglotModuleTest,
     AModuleOfEveryFrontendLinksToOneVqlModuleInOneContext) {
  Polyglot f;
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

TEST(PolyglotModuleTest, ModulesOfOtherFrontendsCallAViconGeneratorAsLinked) {
  // A Vicon export is a wing-bound Generator, which runs from the calling
  // instance's image of lib:icon: a linked call runs it to the end there and
  // answers with every value it produced.
  Polyglot f;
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

TEST(PolyglotModuleTest, AModuleCallsAVagentDefAsLinked) {
  // A VAgent def is a Fragment over its head, which runs from the calling
  // instance's image of lib:agent; here it calls on into lib:geo.
  Polyglot f;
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

TEST(PolyglotModuleTest, AVagentCallRunsAGeneratorOnlyToItsFirstAnswer) {
  Polyglot f;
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
  const auto header = f.arena.linked(*root, core.dims().grab, zigzag::Posward);
  ASSERT_TRUE(header);
  const auto first = f.arena.linked(*header, core.dims().step, zigzag::Posward);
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
      out.push_back(zigzag::vortex::termText(core, program->resultCell));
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

TEST(PolyglotLazyTest, VagentReadsTheStartOfAnEndlessVlaceList) {
  LazyPolyglot f;
  const auto agent =
      f.agent("module lib:agent\nimport vlace:lazy (nats)\nevent Boot\n"
              "agent A {\n"
              "  def nth(i: Int): Int { let xs := nats(1)\n xs[i] }\n"
              "  def sum(i: Int): Int { let xs := nats(1)\n"
              "    xs[i] + xs[i + 1] }\n"
              "  on Boot { }\n}\n");
  const auto at = f.instantiate(agent);
  std::vector<std::int64_t> read;
  for (std::int64_t i = 0; i < 20; ++i)
    for (const auto value :
         f.call(agent, at, "lib:agent", "nth", {abi::Value{i}}))
      read.push_back(value);
  std::vector<std::int64_t> twenty(20);
  std::ranges::iota(twenty, 1);
  EXPECT_EQ(read, twenty);
  EXPECT_EQ(
      f.call(agent, at, "lib:agent", "sum", {abi::Value{std::int64_t{2}}}),
      std::vector<std::int64_t>{7});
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

TEST(PolyglotLazyTest, AnArgumentVlaceNeverUsesIsNeverComputed) {
  LazyPolyglot f;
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
              "  on Boot { }\n}\n");
  const auto there = f.instantiate(agent);
  EXPECT_EQ(f.call(agent, there, "lib:picker", "unused", one),
            std::vector<std::int64_t>{1});
  EXPECT_EQ(f.call(agent, there, "lib:picker", "used", one),
            std::vector<std::int64_t>{9});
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

TEST(PolyglotLazyTest, VagentHasLazyLocalsAndParameters) {
  LazyPolyglot f;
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

} // namespace
