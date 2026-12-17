/**
 * @file vql_module_test.cpp
 * @brief A VQL compilation as a module (vortex-module-abi.md §11.1, §13.2):
 *        per-def Generator exports over closure descriptors, the query as the
 *        GraphEntry `main`, the refusals that keep a def that is not
 *        frame-eligible and closed out of a module, and the session export
 *        with its bounded retention.
 */
#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <unordered_map>
#include <variant>
#include <vector>

#include "../support/vortex_abi_fixture.hpp"
#include "common/xanadu/vortex/module_abi.hpp"
#include "common/xanadu/vortex/module_builder.hpp"
#include "common/xanadu/vortex/opcode_table.hpp"
#include "common/xanadu/vql/compiler.hpp"
#include "common/xanadu/vql/contract_executor.hpp"
#include "common/xanadu/vql/frame_eligibility.hpp"
#include "common/xanadu/vql/parser.hpp"
#include "common/xanadu/vql/session_module.hpp"

namespace xanadu::vql {
namespace {

namespace abi = zigzag::vortex::abi;
using test_support::AbiFixture;
using zigzag::vortex::FaultKind;

[[nodiscard]] CompilationOptions exporting(std::vector<std::string> defs,
                                           const bool entry = false) {
  CompilationOptions options;
  options.module =
      CompilationOptions::ModuleBuild{.path        = "lib:vql",
                                      .version     = "1",
                                      .definitions = std::move(defs),
                                      .entry       = entry};
  return options;
}

/// A typed formal is checked by a contract opcode, so a context that runs
/// VQL modules installs the executor its setup reports (§7.9).
const zigzag::vortex::abi::ContextBase kVqlBase{
    .manifold = nullptr, .reader = nullptr, .setup = installContractExecutor};

struct Modules : AbiFixture {
  Modules() : AbiFixture({}, &kVqlBase) {}

  struct Published {
    abi::ModuleSetHandle set;
    abi::InstanceHandle instance;
  };

  /// Compiles @p source in the context's own arena as the module @p options
  /// asks for, then finishes, publishes and instantiates it.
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
    return {done->set, *instance};
  }

  std::optional<abi::CallableHandle> bound(const Published &module,
                                           const std::string &path,
                                           const std::string &key) {
    auto symbol = context->resolve(module.set, path, abi::ExportKey{key});
    EXPECT_TRUE(symbol) << symbol.error().message;
    if (!symbol) return std::nullopt;
    auto callee = context->bind(*symbol, module.instance);
    EXPECT_TRUE(callee) << callee.error().message;
    std::ignore = context->release(*symbol);
    if (!callee) return std::nullopt;
    return *callee;
  }

  abi::Invocation call(abi::CallScope &scope, const abi::CallableHandle callee,
                       const std::vector<abi::Value> &positional,
                       const std::vector<abi::NamedArg> &named = {}) {
    return context->invoke(scope, {.callee       = callee,
                                   .positional   = positional,
                                   .named        = named,
                                   .budget       = {},
                                   .cancellation = {}});
  }

  std::optional<std::int64_t> intOf(const abi::OwnedValue &value) {
    const auto *ref = std::get_if<abi::Reference>(&value.view());
    if (ref == nullptr) return std::nullopt;
    auto read = context->read(ref->target);
    if (!read) return std::nullopt;
    if (const auto *i = std::get_if<std::int64_t>(&read->view())) return *i;
    return std::nullopt;
  }

  /// The Int64 items of a call that yielded, or an empty list after a
  /// failure the test reports.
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
      if (item == nullptr) {
        EXPECT_TRUE(std::holds_alternative<abi::End>(pulled.outcome));
        break;
      }
      out.push_back(intOf(item->values.at(0)).value_or(-1));
    }
    EXPECT_TRUE(context->close(yielded->stream, abi::CloseMode::Commit));
    return out;
  }
};

[[nodiscard]] std::optional<abi::Fault> failure(const abi::Invocation &done) {
  if (const auto *failed = std::get_if<abi::Failed>(&done.outcome))
    return failed->fault;
  return std::nullopt;
}

TEST(VQLModuleTest, ADefExportsAsAGeneratorThatYieldsItsResult) {
  Modules f;
  const auto m = f.publish("def pure add($a: Int, $b: Int): Int := $a + $b; ##",
                           exporting({"add"}));
  const auto info = f.context->describe(
      m.set, {*f.context->lookup(m.set, "lib:vql"), abi::ExportKey{"add"}});
  ASSERT_TRUE(info) << info.error().message;
  EXPECT_EQ(info->kind, abi::SymbolKind::Generator);
  ASSERT_TRUE(info->routine);
  // The closure descriptor hides the context port: the formals are the
  // def's own two parameters, positional only.
  EXPECT_EQ(info->routine->convention, abi::CallConvention::FrameRoutine);
  ASSERT_EQ(info->routine->parameters.size(), 2U);
  for (const auto &formal : info->routine->parameters) {
    EXPECT_EQ(formal.cls, abi::ParamClass::Stream);
    EXPECT_EQ(formal.presence, abi::Presence::Required);
  }
  EXPECT_EQ(info->routine->namedActuals, abi::NamedActuals::Refuse);

  const auto callee = f.bound(m, "lib:vql", "add");
  ASSERT_TRUE(callee);
  auto scope = f.context->beginScope({});
  ASSERT_TRUE(scope);
  EXPECT_EQ(
      f.items(f.call(*scope, *callee, {std::int64_t{1}, std::int64_t{2}})),
      std::vector<std::int64_t>{3});
  EXPECT_EQ(
      f.items(f.call(*scope, *callee, {std::int64_t{20}, std::int64_t{22}})),
      std::vector<std::int64_t>{42});
}

TEST(VQLModuleTest, ADefaultIsAnOptionalFormalEvaluatedInTheCallee) {
  Modules f;
  const auto m =
      f.publish("def pure bump($a: Int, $by: Int := 10): Int := $a + $by; ##",
                exporting({"bump"}));
  const auto info = f.context->describe(
      m.set, {*f.context->lookup(m.set, "lib:vql"), abi::ExportKey{"bump"}});
  ASSERT_TRUE(info && info->routine);
  ASSERT_EQ(info->routine->parameters.size(), 2U);
  EXPECT_EQ(info->routine->parameters[0].presence, abi::Presence::Required);
  EXPECT_EQ(info->routine->parameters[1].presence, abi::Presence::Optional);

  const auto callee = f.bound(m, "lib:vql", "bump");
  ASSERT_TRUE(callee);
  auto scope = f.context->beginScope({});
  ASSERT_TRUE(scope);
  EXPECT_EQ(f.items(f.call(*scope, *callee, {std::int64_t{1}})),
            std::vector<std::int64_t>{11});
  EXPECT_EQ(
      f.items(f.call(*scope, *callee, {std::int64_t{1}, std::int64_t{2}})),
      std::vector<std::int64_t>{3});
}

TEST(VQLModuleTest, ANamedDefRefusesNamedAndMissingActuals) {
  Modules f;
  const auto m = f.publish("def pure add($a: Int, $b: Int): Int := $a + $b; ##",
                           exporting({"add"}));
  const auto callee = f.bound(m, "lib:vql", "add");
  ASSERT_TRUE(callee);
  auto scope = f.context->beginScope({});
  ASSERT_TRUE(scope);
  const auto named = failure(f.call(*scope, *callee, {std::int64_t{1}},
                                    {{"b", abi::Value{std::int64_t{2}}}}));
  ASSERT_TRUE(named);
  EXPECT_EQ(abi::refusalOf(*named), abi::RefusalReason::NamedActualRefused);
  const auto missing = failure(f.call(*scope, *callee, {std::int64_t{1}}));
  ASSERT_TRUE(missing);
  EXPECT_EQ(abi::refusalOf(*missing), abi::RefusalReason::ArityMismatch);
}

TEST(VQLModuleTest, SeveralDefsExportTogetherAndCallEachOtherInside) {
  Modules f;
  const auto m =
      f.publish("def pure twice($n: Int): Int := $n + $n; "
                "def pure quad($n: Int): Int := twice(twice($n)); ##",
                exporting({"twice", "quad"}));
  const auto quad = f.bound(m, "lib:vql", "quad");
  ASSERT_TRUE(quad);
  auto scope = f.context->beginScope({});
  ASSERT_TRUE(scope);
  EXPECT_EQ(f.items(f.call(*scope, *quad, {std::int64_t{3}})),
            std::vector<std::int64_t>{12});
}

TEST(VQLModuleTest, TheQueryRunsAsTheGraphEntryMain) {
  Modules f;
  const auto m =
      f.publish("def pure three(): Int := 1 + 2; three()", exporting({}, true));
  auto symbol = f.context->resolve(m.set, "lib:vql", abi::ExportKey{"main"});
  ASSERT_TRUE(symbol) << symbol.error().message;
  auto scope = f.context->beginScope({});
  ASSERT_TRUE(scope);
  const auto done = f.context->run(*scope, {.entry        = *symbol,
                                            .instance     = m.instance,
                                            .budget       = {},
                                            .cancellation = {}});
  EXPECT_EQ(f.items(done), std::vector<std::int64_t>{3});
}

TEST(VQLModuleTest, AContractListsTheContractExecutorService) {
  Modules f;
  VQLCompiler compiler(f.core, f.vm);
  auto compiled =
      compiler.compile("def pure checked($n: Int): Int := $n; checked(1)",
                       exporting({"checked"}, true));
  ASSERT_TRUE(compiled.success) << compiled.errorMessage;
  ASSERT_TRUE(compiled.module);
  bool contract = false;
  for (const auto op : compiled.generatedOpcodes) {
    const auto kind = f.vm.getOpcodeKind(op);
    contract = contract || kind == zigzag::vortex::OpcodeKind::MatchContract ||
               kind == zigzag::vortex::OpcodeKind::RequireContract;
  }
  auto made = compiled.module->finish(*f.context, {});
  ASSERT_TRUE(made) << made.error().message;
  const auto info = f.context->inspect(*made);
  ASSERT_TRUE(info);
  const bool listed = std::ranges::any_of(info->services, [](const auto &s) {
    return s.service == "vql.contract-executor" && s.minVersion == 1 &&
           s.required;
  });
  // A typed formal is checked by a contract opcode.
  EXPECT_TRUE(contract);
  EXPECT_TRUE(listed);
}

TEST(VQLModuleTest, CompilingAModuleLinksNothingOffHome) {
  AbiFixture f;
  const auto spinBefore =
      f.arena.linked(f.core.home(), f.core.dims().spin, false);
  VQLCompiler compiler(f.core, f.vm);
  const auto compiled = compiler.compile("def pure id($n: Int): Int := $n; ##",
                                         exporting({"id"}, true));
  ASSERT_TRUE(compiled.success) << compiled.errorMessage;
  EXPECT_FALSE(compiled.cursor);
  EXPECT_EQ(f.arena.linked(f.core.home(), f.core.dims().spin, false),
            spinBefore);
}

// -- refusals ----------------------------------------------------------------

struct Refusal {
  const char *name;
  const char *source;
  const char *reason;
};

/// One source per refusal reason of the eligibility analysis that VQL syntax
/// reaches. The def is never called, so the query never lowers it inline and
/// the export is the first to see it.
const Refusal kAnalysisRefusals[] = {
    {"Weave", "def weave f($n) := $n; ##",
     "weave definitions are not reusable frame candidates"},
    {"DuplicateFormal", "def f($a, $a) := $a; ##",
     "frame parameters must have unique variable names"},
    {"TwoContextFormals", "def f(., .) := .; ##",
     "multiple context parameters remain on inline graph lowering"},
    {"PartialPathFunctor", "def f($n) := /+d.parent; ##",
     "partial path functors are not reusable frame bodies"},
    {"NamedArguments", "def g($x) := $x; def f($n) := $n/g(x: 1); ##",
     "named function arguments are not reusable frame calls"},
    {"Watch",
     "def f($n) := { watch ##/d.items as $item { return $item; } return $n; "
     "}; ##",
     "watch statements are not reusable frame bodies"},
    {"ShapeProjection", "def f($n) := $n/d.x{ d.y: _ }; ##",
     "shape projection is outside the native frame subset"},
    {"ShapeRules", "def f($n) := { d.x: _ }; ##",
     "shape rules are not frame eligible"},
    {"DynamicAnchor", "def f($n) := ^; ##",
     "dynamic or historical anchors are not frame eligible"},
    {"Creation", "def f($n) := $n/d.step%\"x\"; ##",
     "creation expressions are not reusable frame bodies"},
    {"VersionPin", "def f($n) := ##@(1)/d.x; ##",
     "historical version pins are not frame eligible"},
    {"PerspectiveBlock", "def f($n) := { with perspective(\"a\") { $n } }; ##",
     "perspective blocks are not reusable frame bodies"},
    {"PathMorphism", "def f($n) := $n/d.x => [\"a\"]; ##",
     "path morphisms are not frame eligible"},
    {"YieldMode", "def f($n) := $n/d.x!last; ##",
     "non-default path yield modes are not frame eligible"},
    {"SliceSelector", "def f($n) := $n/slices(\"x\"); ##",
     "document and slice selectors are not frame eligible"},
    {"CloneTail", "def f($n) := $n/d.x >< $n/d.y; ##",
     "clone tails are not reusable frame bodies"},
    {"EffectClause",
     "def f($n) := { weave $n/+d.x => [\"a\"]; return $n; }; ##",
     "effect clauses are not reusable frame bodies"},
    {"PerspectiveSelector", "def f($n) := $n/@alice:d.x; ##",
     "perspective selectors are not frame eligible"},
    {"VariadicPathLambda", "def f($n) := $n/\\(...$xs) $n; ##",
     "variadic path lambdas are not frame eligible"},
};

class VQLModuleRefusalTest : public testing::TestWithParam<Refusal> {};

TEST_P(VQLModuleRefusalTest, ANonEligibleDefRefusesByNameWithTheReason) {
  const Refusal &row = GetParam();
  // The text is the analysis's own, not a copy that could drift from it.
  const auto analysis =
      analyzeFrameEligibility(Parser(row.source).parseQuery());
  ASSERT_TRUE(analysis) << analysis.error().message;
  ASSERT_TRUE(analysis->refusalReasons.contains("f"));
  EXPECT_EQ(analysis->refusalReasons.at("f"), row.reason);

  zigzag::ArenaManifold arena;
  zigzag::vortex::VortexCore core(arena);
  zigzag::vortex::VortexVM vm(core);
  VQLCompiler compiler(core, vm);
  const auto compiled = compiler.compile(row.source, exporting({"f"}));
  ASSERT_FALSE(compiled.success);
  EXPECT_EQ(compiled.category, QueryErrorCategory::Unsupported);
  EXPECT_EQ(compiled.errorMessage,
            "def f is not exportable: " + analysis->refusalReasons.at("f"));
}

INSTANTIATE_TEST_SUITE_P(Reasons, VQLModuleRefusalTest,
                         testing::ValuesIn(kAnalysisRefusals),
                         [](const testing::TestParamInfo<Refusal> &info) {
                           return info.param.name;
                         });

[[nodiscard]] CompilationResult compileRefused(const std::string &source,
                                               std::vector<std::string> defs) {
  zigzag::ArenaManifold arena;
  zigzag::vortex::VortexCore core(arena);
  zigzag::vortex::VortexVM vm(core);
  VQLCompiler compiler(core, vm);
  return compiler.compile(source, exporting(std::move(defs)));
}

TEST(VQLModuleTest, AnOpenDefRefusesWithTheAliasesItCaptures) {
  const auto compiled = compileRefused(
      "def pure open($node: Cell): Cell := $outside; ##", {"open"});
  ASSERT_FALSE(compiled.success);
  EXPECT_NE(compiled.errorMessage.find(
                "def open is not exportable: it captures $outside from each "
                "call site"),
            std::string::npos)
      << compiled.errorMessage;
}

TEST(VQLModuleTest, ADefaultThatReadsTheCallSiteRefusesAsACapture) {
  const auto compiled = compileRefused(
      "def later($first: Int := $second, $second: Int := 1): Int := $first; ##",
      {"later"});
  ASSERT_FALSE(compiled.success);
  EXPECT_NE(compiled.errorMessage.find("def later is not exportable: it "
                                       "captures $second from each call site"),
            std::string::npos)
      << compiled.errorMessage;
}

TEST(VQLModuleTest, APathFunctorFormalRefuses) {
  const auto compiled = compileRefused(
      "def pure apply($node: Cell, $route): Cell := $node/$route; ##",
      {"apply"});
  ASSERT_FALSE(compiled.success);
  EXPECT_NE(compiled.errorMessage.find(
                "def apply is not exportable: it takes a path functor "
                "argument, which each call site binds while compiling"),
            std::string::npos)
      << compiled.errorMessage;
}

TEST(VQLModuleTest, AnUnknownDefRefusesByName) {
  const auto compiled =
      compileRefused("def pure id($n: Int): Int := $n; ##", {"absent"});
  ASSERT_FALSE(compiled.success);
  EXPECT_EQ(compiled.category, QueryErrorCategory::Unknown);
  EXPECT_NE(compiled.errorMessage.find("no def named absent to export"),
            std::string::npos)
      << compiled.errorMessage;
}

TEST(VQLModuleTest, ADefThatStepsADynamicViewRefuses) {
  zigzag::ArenaManifold arena;
  zigzag::vortex::VortexCore core(arena);
  zigzag::vortex::VortexVM vm(core);
  // A view compiled first names the view dimensions, so the def's dimension
  // step may meet a view handle and is compiled through the view routines.
  {
    VQLCompiler views(core, vm);
    const auto made = views.compile("##{ d.1 <=> d.priority }", {});
    ASSERT_TRUE(made.success) << made.errorMessage;
  }
  VQLCompiler compiler(core, vm);
  const auto compiled = compiler.compile(
      "def pure step($n: Cell): Cell := $n/+d.1; ##", exporting({"step"}));
  ASSERT_FALSE(compiled.success);
  EXPECT_NE(compiled.errorMessage.find(
                "def step is not exportable: it steps a dynamic view"),
            std::string::npos)
      << compiled.errorMessage;
}

TEST(VQLModuleTest, ARefusedExportLeavesNoCell) {
  zigzag::ArenaManifold arena;
  zigzag::vortex::VortexCore core(arena);
  zigzag::vortex::VortexVM vm(core);
  ASSERT_TRUE(abi::ensureModuleDimensions(core));
  const auto cells = arena.cellCount();
  VQLCompiler compiler(core, vm);
  const auto compiled =
      compiler.compile("def weave f($n) := $n; ##", exporting({"f"}));
  ASSERT_FALSE(compiled.success);
  EXPECT_EQ(arena.cellCount(), cells);
}

// -- Stream-port callees at depth (OAF-29, PR-24) ----------------------------

// Every VQL port is a Stream, so each exported def needs the VM's stream
// tables on its pooled cursor. The context makes that cursor the stream owner
// while the call runs and settles the owner to the innermost open stream
// after, so a call is legal one LIFO entry deeper (§7.5).

/// Opens @p depth scopes, each holding an open stream over `id(k)`, then
/// closes them innermost first. The Int64 each stream yields, in close order.
void nestedIds(Modules &f, const abi::CallableHandle callee, const int depth,
               std::vector<std::int64_t> &out) {
  std::vector<abi::CallScope> scopes;
  std::vector<abi::Invocation> calls;
  for (int k = 1; k <= depth; ++k) {
    auto scope = f.context->beginScope({});
    ASSERT_TRUE(scope) << scope.error().message;
    scopes.push_back(std::move(*scope));
    calls.push_back(f.call(scopes.back(), callee, {std::int64_t{k}}));
    ASSERT_NE(std::get_if<abi::Yielded>(&calls.back().outcome), nullptr)
        << "depth " << k << ": "
        << failure(calls.back()).value_or(abi::Fault{}).message;
  }
  while (!scopes.empty()) {
    for (const auto item : f.items(calls.back())) out.push_back(item);
    ASSERT_TRUE(scopes.back().end(abi::ScopeEnd::Rollback));
    scopes.pop_back();
    calls.pop_back();
  }
}

TEST(VQLModuleTest, AStreamPortCalleeOneEntryDeeperYields) {
  Modules f;
  const auto m =
      f.publish("def pure id($n: Int): Int := $n; ##", exporting({"id"}));
  const auto callee = f.bound(m, "lib:vql", "id");
  ASSERT_TRUE(callee);
  auto outer = f.context->beginScope({});
  ASSERT_TRUE(outer);
  const auto first = f.call(*outer, *callee, {std::int64_t{1}});
  ASSERT_NE(std::get_if<abi::Yielded>(&first.outcome), nullptr);
  {
    auto inner = f.context->beginScope({});
    ASSERT_TRUE(inner);
    EXPECT_EQ(f.items(f.call(*inner, *callee, {std::int64_t{2}})),
              std::vector<std::int64_t>{2});
    ASSERT_TRUE(inner->end(abi::ScopeEnd::Rollback));
  }
  // The outer stream, opened before the nested call, still has its item.
  EXPECT_EQ(f.items(first), std::vector<std::int64_t>{1});
  EXPECT_FALSE(f.vm.streamOwner()) << "no stream entry is open";
}

TEST(VQLModuleTest, ACallInANestedScopeWithNoStreamOpenYields) {
  Modules f;
  const auto m =
      f.publish("def pure id($n: Int): Int := $n; ##", exporting({"id"}));
  const auto callee = f.bound(m, "lib:vql", "id");
  ASSERT_TRUE(callee);
  auto outer = f.context->beginScope({});
  ASSERT_TRUE(outer);
  EXPECT_EQ(f.items(f.call(*outer, *callee, {std::int64_t{1}})),
            std::vector<std::int64_t>{1});
  auto inner = f.context->beginScope({});
  ASSERT_TRUE(inner);
  EXPECT_EQ(f.items(f.call(*inner, *callee, {std::int64_t{2}})),
            std::vector<std::int64_t>{2});
  auto third = f.context->beginScope({});
  ASSERT_TRUE(third);
  EXPECT_EQ(f.items(f.call(*third, *callee, {std::int64_t{3}})),
            std::vector<std::int64_t>{3});
  ASSERT_TRUE(third->end(abi::ScopeEnd::Rollback));
  ASSERT_TRUE(inner->end(abi::ScopeEnd::Rollback));
  ASSERT_TRUE(outer->end(abi::ScopeEnd::Commit));
}

TEST(VQLModuleTest, NestedStreamPortCalleesAtDepthTwoAndThreeYield) {
  Modules f;
  const auto m =
      f.publish("def pure id($n: Int): Int := $n; ##", exporting({"id"}));
  const auto callee = f.bound(m, "lib:vql", "id");
  ASSERT_TRUE(callee);
  for (const int depth : {2, 3}) {
    std::vector<std::int64_t> got;
    nestedIds(f, *callee, depth, got);
    std::vector<std::int64_t> want;
    for (int k = depth; k >= 1; --k) want.push_back(k);
    EXPECT_EQ(got, want) << "depth " << depth;
  }
}

// -- session export ----------------------------------------------------------

[[nodiscard]] std::unordered_map<std::string, DefDeclaration>
definitionsOf(const std::string &source) {
  std::unordered_map<std::string, DefDeclaration> out;
  for (auto &definition : Parser(source).parseQuery().defs)
    out[definition.name] = std::move(definition);
  return out;
}

struct Session : Modules {
  std::vector<std::int64_t> callIn(const abi::ModuleSetHandle set,
                                   const std::string &key,
                                   const std::vector<abi::Value> &args) {
    const auto id = context->lookup(set, exporter.path());
    EXPECT_TRUE(id) << id.error().message;
    auto instance = context->instantiate(set, *id, {});
    EXPECT_TRUE(instance) << instance.error().message;
    const auto callee = bound({set, *instance}, exporter.path(), key);
    if (!callee) return {};
    std::vector<std::int64_t> out;
    {
      auto scope = context->beginScope({});
      EXPECT_TRUE(scope);
      out = items(call(*scope, *callee, args));
      EXPECT_TRUE(scope->end(abi::ScopeEnd::Rollback));
    }
    std::ignore = context->release(*callee);
    EXPECT_TRUE(context->unload(*instance));
    return out;
  }

  SessionModuleExporter exporter{*context, "session:vql"};
};

TEST(VQLModuleTest, ASessionExportPublishesTheCurrentDefinitionSet) {
  Session f;
  auto defs = definitionsOf("def pure add($a: Int, $b: Int): Int := $a + $b; "
                            "def pure dbl($n: Int): Int := $n + $n; ##");
  const auto first = f.exporter.exportDefinitions(defs);
  ASSERT_TRUE(first);
  EXPECT_EQ(f.callIn(first->set, "add", {std::int64_t{2}, std::int64_t{3}}),
            std::vector<std::int64_t>{5});

  // A redefinition overwrites by name, as the session's map does, and the
  // next export carries the new body with no dependency on the first.
  for (auto &[name, def] : definitionsOf(
           "def pure add($a: Int, $b: Int): Int := $a + $b + 100; ##"))
    defs[name] = std::move(def);
  const auto second = f.exporter.exportDefinitions(defs);
  ASSERT_TRUE(second);
  EXPECT_TRUE(second->oldGenerationCollected);
  EXPECT_EQ(f.callIn(second->set, "add", {std::int64_t{2}, std::int64_t{3}}),
            std::vector<std::int64_t>{105});
  EXPECT_EQ(f.callIn(second->set, "dbl", {std::int64_t{4}}),
            std::vector<std::int64_t>{8});
  const auto id = f.context->lookup(second->set, "session:vql");
  ASSERT_TRUE(id);
  const auto info = f.context->moduleSet();
  ASSERT_TRUE(info);
  EXPECT_EQ(*f.context->lookup(*info, "session:vql"), *id);
  std::ignore = f.context->release(*info);
}

TEST(VQLModuleTest, ARefusedSessionExportKeepsThePreviousGeneration) {
  Session f;
  auto defs        = definitionsOf("def pure id($n: Int): Int := $n; ##");
  const auto first = f.exporter.exportDefinitions(defs);
  ASSERT_TRUE(first);
  for (auto &[name, def] : definitionsOf("def weave w($n) := $n; ##"))
    defs[name] = std::move(def);
  const auto refused = f.exporter.exportDefinitions(defs);
  ASSERT_FALSE(refused);
  const auto *error = std::get_if<QueryError>(&refused.error());
  ASSERT_NE(error, nullptr);
  EXPECT_NE(error->message.find("def w is not exportable: weave definitions "
                                "are not reusable frame candidates"),
            std::string::npos)
      << error->message;
  ASSERT_TRUE(f.exporter.snapshot());
  EXPECT_EQ(f.callIn(*f.exporter.snapshot(), "id", {std::int64_t{7}}),
            std::vector<std::int64_t>{7});
}

TEST(VQLModuleTest, AThousandSessionExportsStayFlat) {
  Session f;
  std::optional<std::size_t> settled;
  for (int cycle = 0; cycle < 1'000; ++cycle) {
    // A body that differs each time, so every export is a new generation
    // that replaces the last: an equal set hashes to the same ModuleId.
    const auto defs =
        definitionsOf("def pure add($a: Int, $b: Int): Int := $a + $b + " +
                      std::to_string(cycle) + "; ##");
    const auto done = f.exporter.exportDefinitions(defs);
    ASSERT_TRUE(done) << cycle;
    if (cycle > 0) EXPECT_TRUE(done->oldGenerationCollected) << cycle;
    if (cycle == 10) settled = f.arena.cellCount();
  }
  ASSERT_TRUE(settled);
  EXPECT_LE(f.arena.cellCount(), *settled + 64);
  EXPECT_LE(f.context->retention().regions, 2U);
}

TEST(VQLModuleTest, ReexportingAnUnchangedSetPublishesItAgain) {
  Session f;
  const auto defs = definitionsOf("def pure id($n: Int): Int := $n; ##");
  for (int round = 0; round < 3; ++round) {
    const auto done = f.exporter.exportDefinitions(defs);
    ASSERT_TRUE(done) << round;
    EXPECT_EQ(f.callIn(done->set, "id", {std::int64_t{round}}),
              std::vector<std::int64_t>{round});
  }
}

TEST(VQLModuleTest, AnInstanceOfAnOldGenerationKeepsItLive) {
  Session f;
  auto defs        = definitionsOf("def pure val($n: Int): Int := $n + 1; ##");
  const auto first = f.exporter.exportDefinitions(defs);
  ASSERT_TRUE(first);
  const auto id = f.context->lookup(first->set, "session:vql");
  ASSERT_TRUE(id);
  const auto held = f.context->instantiate(first->set, *id, {});
  ASSERT_TRUE(held) << held.error().message;
  const auto oldCallee = f.bound({first->set, *held}, "session:vql", "val");
  ASSERT_TRUE(oldCallee);

  for (auto &[name, def] :
       definitionsOf("def pure val($n: Int): Int := $n + 2; ##"))
    defs[name] = std::move(def);
  const auto second = f.exporter.exportDefinitions(defs);
  ASSERT_TRUE(second);
  EXPECT_FALSE(second->oldGenerationCollected);
  auto scope = f.context->beginScope({});
  ASSERT_TRUE(scope);
  EXPECT_EQ(f.items(f.call(*scope, *oldCallee, {std::int64_t{1}})),
            std::vector<std::int64_t>{2});
}

// DEPTHTAIL: a def whose last call is itself exports a TailInvokeFrame, so the
// module requires ext.tail-call and a runtime without it refuses by name; with
// it the loop runs far past the module call's depth allowance of 128.
TEST(VQLModuleTest, ATailRecursiveDefExportsWithTheTailCallExtension) {
  Session f;
  const auto defs = definitionsOf(
      "def tailsum($n, $acc) := { if $n > 0 return tailsum($n + -1, $acc + $n) "
      "else return ($acc) }; ##");
  const auto refused = f.exporter.exportDefinitions(defs);
  ASSERT_FALSE(refused);
  EXPECT_NE(std::get<abi::Fault>(refused.error()).message.find("ext.tail-call"),
            std::string::npos)
      << std::get<abi::Fault>(refused.error()).message;
  f.runtime->enableExtension(std::string{zigzag::vortex::kTailCallExtension});
  const auto done = f.exporter.exportDefinitions(defs);
  ASSERT_TRUE(done);
  EXPECT_EQ(
      f.callIn(done->set, "tailsum", {std::int64_t{1000}, std::int64_t{0}}),
      std::vector<std::int64_t>{500500});
}

// TAILGEN-b: a def whose last act is a call of a closure formal may replace its
// frame with a Cell-result callee, so the module requires
// ext.tail-call.cell-result and a runtime without it refuses by name; a def
// that only calls itself (above) lists ext.tail-call alone.
TEST(VQLModuleTest, AClosureTailCallRequiresTheCellResultExtension) {
  Session f;
  const auto defs = definitionsOf(
      "def via($g, $n) := { if $n > 0 return $g($n) else return (0) }; ##");
  f.runtime->enableExtension(std::string{zigzag::vortex::kTailCallExtension});
  const auto refused = f.exporter.exportDefinitions(defs);
  ASSERT_FALSE(refused);
  const auto &fault  = std::get<abi::Fault>(refused.error());
  const auto *detail = std::get_if<abi::ExtensionDetail>(&fault.detail);
  ASSERT_NE(detail, nullptr) << fault.message;
  EXPECT_EQ(detail->id, zigzag::vortex::kTailCallCellResultExtension);
  f.runtime->enableExtension(
      std::string{zigzag::vortex::kTailCallCellResultExtension});
  EXPECT_TRUE(f.exporter.exportDefinitions(defs));
}

} // namespace
} // namespace xanadu::vql
