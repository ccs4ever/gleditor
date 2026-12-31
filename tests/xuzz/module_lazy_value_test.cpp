/**
 * @file module_lazy_value_test.cpp
 * @brief A host's lazy values (vortex-module-abi-extensions.md §18.8): a call
 *        that asks for a lazy answer, reading and forcing a part of it, how
 *        long its handles live, and a lazy value as an actual.
 */
#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include "../support/lazy_code.hpp"
#include "../support/vortex_abi_fixture.hpp"
#include "common/xanadu/vicon/compiler.hpp"
#include "common/xanadu/vlace/compiler.hpp"
#include "common/xanadu/vlace/parser.hpp"
#include "common/xanadu/vortex/module_abi.hpp"
#include "common/xanadu/vortex/module_builder.hpp"
#include "common/xanadu/vortex/module_link.hpp"
#include "common/xanadu/vortex/module_runtime.hpp"
#include "common/xanadu/vortex/opcode_table.hpp"
#include "common/xanadu/vql/compiler.hpp"
#include "common/xanadu/vql/contract_executor.hpp"

namespace zigzag::vortex::abi {
namespace {

using test_support::AbiFixture;
using testing::ElementsAre;
using testing::HasSubstr;

const ContextBase kVqlBase{.manifold = nullptr,
                           .reader   = nullptr,
                           .setup    = xanadu::vql::installContractExecutor};

/// Functions whose answers have parts that are not evaluated yet.
constexpr std::string_view kFun =
    "nats n = n : nats (n + 1);\n"
    "upto n = if n == 0 then [] else n : upto (n - 1);\n"
    "both x = (x + 1, x * 2);\n"
    "tk n xs = if n == 0 then [] else (case xs of [] => [] ; (y : ys) => "
    "y : tk (n - 1) ys);\n"
    "spin n = if n == 0 then 7 else spin (n - 1);\n"
    "slow n = (spin n, 1);\n";

struct Host : AbiFixture {
  explicit Host(const RuntimeLimits &limits = {})
      : AbiFixture(limits, &kVqlBase) {
    runtime->enableExtension(std::string{kLinkedCallsExtension});
    runtime->enableExtension(std::string{kTailCallExtension});
    runtime->enableExtension(std::string{kLazyExtension});
    vm.countLazyRepeats(true);
  }

  struct Published {
    ModuleId id;
    ModuleSetHandle set;
    std::string path;
  };
  Published publish(ModuleBuilder &module, const std::string &path) {
    auto made = module.finish(*context, {});
    if (!made) throw std::runtime_error(made.error().message);
    const auto info = context->inspect(*made);
    if (!info || !info->id) throw std::runtime_error("the module has no id");
    auto done = context->publish(std::nullopt, std::array{*made}, {});
    if (!done) throw std::runtime_error(done.error().message);
    std::ignore = context->release(*made);
    return {.id = *info->id, .set = done->set, .path = path};
  }
  Published fun(const std::string_view program = kFun,
                const std::string &path        = "vlace:lazy") {
    xanadu::vlace::Compiler compiler{core, vm};
    xanadu::vlace::Parser parser(program);
    const auto parsed = parser.parseProgram();
    if (!parsed) throw std::runtime_error(parsed.error().detail);
    auto module = compiler.moduleOf(*parsed, path, "1");
    if (!module) throw std::runtime_error(module.error().detail);
    return publish(*module, path);
  }
  Published geo() {
    xanadu::vql::CompilationOptions options;
    options.module = xanadu::vql::CompilationOptions::ModuleBuild{
        .path = "lib:geo", .version = "1", .definitions = {"inc", "pick"}};
    xanadu::vql::VQLCompiler vql(core, vm);
    auto compiled =
        vql.compile("def pure inc($a: Int): Int := $a + 1; "
                    "def pure pick($a: Int, $x: lazy Int): Int := $a; ##",
                    options);
    if (!compiled.success) throw std::runtime_error(compiled.errorMessage);
    return publish(*compiled.module, "lib:geo");
  }
  Published icon(const std::string_view source,
                 const std::string &path = "lib:icon") {
    xanadu::vicon::Compiler compiler(core, vm);
    compiler.withExports();
    auto program = compiler.compileSource(source);
    if (!program) throw std::runtime_error(program.error().detail);
    auto module = compiler.moduleOf(*program, path, "1");
    if (!module) throw std::runtime_error(module.error().message);
    return publish(*module, path);
  }

  InstanceHandle instance(const Published &m, InstanceOptions options = {}) {
    auto made = context->instantiate(m.set, m.id, options);
    if (!made) throw std::runtime_error(made.error().message);
    return *made;
  }
  CallableHandle callee(const Published &m, const InstanceHandle at,
                        const std::string &name) {
    auto symbol = context->resolve(m.set, m.path, ExportKey{name});
    if (!symbol) throw std::runtime_error(symbol.error().message);
    auto bound  = context->bind(*symbol, at);
    std::ignore = context->release(*symbol);
    if (!bound) throw std::runtime_error(bound.error().message);
    return *bound;
  }
  Invocation ask(CallScope &scope, const CallableHandle of,
                 const std::vector<Value> &args,
                 const AnswerEvaluation answer = AnswerEvaluation::Lazy,
                 const BudgetLimit &budget     = {}) {
    return context->invoke(scope, {.callee       = of,
                                   .positional   = args,
                                   .named        = {},
                                   .budget       = budget,
                                   .cancellation = {},
                                   .answer       = answer});
  }

  /// The one item of the stream @p done opened.
  struct Answer {
    StreamHandle stream;
    OwnedValue value;
  };
  std::optional<Answer> one(const Invocation &done) {
    if (const auto *failed = std::get_if<Failed>(&done.outcome))
      ADD_FAILURE() << failed->fault.message;
    const auto *yielded = std::get_if<Yielded>(&done.outcome);
    if (yielded == nullptr) return std::nullopt;
    auto pulled = context->pull(yielded->stream, {});
    if (const auto *failed = std::get_if<Failed>(&pulled.outcome))
      ADD_FAILURE() << failed->fault.message;
    auto *item = std::get_if<Item>(&pulled.outcome);
    if (item == nullptr || item->values.size() != 1) return std::nullopt;
    return Answer{.stream = yielded->stream,
                  .value  = std::move(item->values.front())};
  }

  /// The term @p value is, evaluated to its outermost layer.
  std::optional<Term> term(const Value &value) {
    const auto held = whnf(value);
    if (!held) return std::nullopt;
    auto read = context->readTerm(std::get<Reference>(held->view()).target);
    if (!read) {
      ADD_FAILURE() << read.error().message;
      return std::nullopt;
    }
    return std::move(*read);
  }
  std::optional<OwnedValue> whnf(const Value &value,
                                 const ForceOptions &options = {}) {
    auto done = context->force(value, options);
    if (const auto *failed = std::get_if<Failed>(&done.outcome))
      ADD_FAILURE() << failed->fault.message;
    auto *returned = std::get_if<Returned>(&done.outcome);
    if (returned == nullptr || returned->values.size() != 1)
      return std::nullopt;
    return std::move(returned->values.front());
  }
  /// What @p value comes to, as an integer.
  std::int64_t number(const Value &value) {
    const auto held = whnf(value);
    if (!held) return -1;
    const auto read = context->read(std::get<Reference>(held->view()).target);
    if (!read) {
      ADD_FAILURE() << read.error().message;
      return -1;
    }
    const auto *n = std::get_if<std::int64_t>(&read->view());
    return n != nullptr ? *n : -1;
  }
  /// The first @p count numbers of the list @p value, walked as a host does.
  std::vector<std::int64_t> prefix(const Value &value,
                                   const std::size_t count) {
    std::vector<std::int64_t> out;
    auto cell = term(value);
    while (cell && out.size() < count && cell->functor == ".") {
      out.push_back(number(cell->arguments.at(0).view()));
      if (out.size() == count) break;
      cell = term(cell->arguments.at(1).view());
    }
    return out;
  }
  std::string text(const Value &value) {
    const auto shown = context->renderTerm(std::get<Reference>(value).target);
    return shown ? *shown : "ERR:" + shown.error().message;
  }
};

const Fault *faultOf(const Invocation &done) {
  const auto *failed = std::get_if<Failed>(&done.outcome);
  return failed != nullptr ? &failed->fault : nullptr;
}

TEST(ModuleLazyValueTest, AHostReadsThePartOfAnEndlessListItWants) {
  Host f;
  const auto m    = f.fun();
  const auto at   = f.instance(m);
  const auto nats = f.callee(m, at, "nats");
  auto scope      = f.context->beginScope({});
  ASSERT_TRUE(scope);
  const auto answer = f.one(f.ask(*scope, nats, {Value{std::int64_t{3}}}));
  ASSERT_TRUE(answer);
  EXPECT_EQ(classOf(answer->value.view()), ValueClass::Reference);
  EXPECT_THAT(f.prefix(answer->value.view(), 5), ElementsAre(3, 4, 5, 6, 7));
  // Walked again, it is all there, and no body runs twice.
  const auto bodies = f.vm.lazyCounts().bodies;
  EXPECT_THAT(f.prefix(answer->value.view(), 5), ElementsAre(3, 4, 5, 6, 7));
  EXPECT_EQ(f.vm.lazyCounts().bodies, bodies);
  EXPECT_EQ(f.vm.lazyCounts().repeated, 0U);
  EXPECT_TRUE(f.context->close(answer->stream, CloseMode::Abandon));
  EXPECT_TRUE(scope->end(ScopeEnd::Rollback));
}

TEST(ModuleLazyValueTest, AnEndlessListAskedForInFullStillStops) {
  RuntimeLimits limits;
  limits.callMaxCycles = 100'000'000;
  Host f{limits};
  f.vm.setLazyLimits({.maxDeepNodes = 50});
  const auto m    = f.fun();
  const auto at   = f.instance(m);
  const auto nats = f.callee(m, at, "nats");
  auto scope      = f.context->beginScope({});
  ASSERT_TRUE(scope);
  const auto done =
      f.ask(*scope, nats, {Value{std::int64_t{0}}}, AnswerEvaluation::Full);
  ASSERT_NE(faultOf(done), nullptr);
  EXPECT_THAT(faultOf(done)->message, HasSubstr("max_deep_nodes"));
}

TEST(ModuleLazyValueTest, APartRunsOnlyWhenItIsForcedAndOnlyOnce) {
  Host f;
  const auto m    = f.fun();
  const auto at   = f.instance(m);
  const auto both = f.callee(m, at, "both");
  auto scope      = f.context->beginScope({});
  ASSERT_TRUE(scope);
  const auto answer = f.one(f.ask(*scope, both, {Value{std::int64_t{20}}}));
  ASSERT_TRUE(answer);
  const auto &whole = std::get<Reference>(answer->value.view());
  auto pair         = f.context->readTerm(whole.target);
  ASSERT_TRUE(pair) << pair.error().message;
  EXPECT_EQ(pair->functor, "Tuple");
  ASSERT_EQ(pair->arguments.size(), 2U);
  for (const auto &part : pair->arguments)
    EXPECT_EQ(classOf(part.view()), ValueClass::Lazy);

  const auto before = f.vm.lazyCounts().bodies;
  EXPECT_EQ(f.number(pair->arguments[1].view()), 40);
  const auto first = f.vm.lazyCounts().bodies;
  EXPECT_GT(first, before);
  EXPECT_EQ(f.number(pair->arguments[1].view()), 40);
  EXPECT_EQ(f.vm.lazyCounts().bodies, first);

  // Taken apart again, the forced part is a value and the other is not.
  auto again = f.context->readTerm(whole.target);
  ASSERT_TRUE(again);
  EXPECT_EQ(classOf(again->arguments[0].view()), ValueClass::Lazy);
  ASSERT_EQ(classOf(again->arguments[1].view()), ValueClass::Reference);
  EXPECT_EQ(f.text(again->arguments[1].view()), "40");
  // What is not evaluated is not read as a value.
  EXPECT_THAT(f.text(answer->value.view()), HasSubstr("40"));
  EXPECT_THAT(f.text(answer->value.view()), testing::Not(HasSubstr("21")));
}

TEST(ModuleLazyValueTest, ForceDeepEvaluatesAllOfAValue) {
  Host f;
  const auto m    = f.fun();
  const auto at   = f.instance(m);
  const auto upto = f.callee(m, at, "upto");
  auto scope      = f.context->beginScope({});
  ASSERT_TRUE(scope);
  const auto answer = f.one(f.ask(*scope, upto, {Value{std::int64_t{4}}}));
  ASSERT_TRUE(answer);
  const auto cell =
      f.context->readTerm(std::get<Reference>(answer->value.view()).target);
  ASSERT_TRUE(cell);
  auto tail = f.context->forceDeep(cell->arguments.at(1).view(), {});
  ASSERT_EQ(faultOf(tail), nullptr) << faultOf(tail)->message;
  const auto &values = std::get<Returned>(tail.outcome).values;
  ASSERT_EQ(values.size(), 1U);
  EXPECT_EQ(f.text(values.front().view()), "[3, 2, 1]");
  EXPECT_GT(tail.usage.cycles, 0U);

  // A Reference to a term with lazy parts is evaluated in place.
  auto whole = f.context->forceDeep(answer->value.view(), {});
  ASSERT_EQ(faultOf(whole), nullptr) << faultOf(whole)->message;
  EXPECT_EQ(f.text(answer->value.view()), "[4, 3, 2, 1]");
}

TEST(ModuleLazyValueTest, ForceDeepOfAnEndlessValueIsABudgetFault) {
  Host f;
  f.vm.setLazyLimits({.maxDeepNodes = 40});
  const auto m    = f.fun();
  const auto at   = f.instance(m);
  const auto nats = f.callee(m, at, "nats");
  auto scope      = f.context->beginScope({});
  ASSERT_TRUE(scope);
  const auto answer = f.one(f.ask(*scope, nats, {Value{std::int64_t{0}}}));
  ASSERT_TRUE(answer);
  const auto done = f.context->forceDeep(answer->value.view(), {});
  ASSERT_NE(faultOf(done), nullptr);
  EXPECT_EQ(faultOf(done)->kind, FaultKind::Budget);
  EXPECT_THAT(faultOf(done)->message, HasSubstr("max_deep_nodes"));
  // The answer is still there to be read a part at a time.
  EXPECT_THAT(f.prefix(answer->value.view(), 3), ElementsAre(0, 1, 2));
}

TEST(ModuleLazyValueTest, AForceHasABudgetOfItsOwn) {
  Host f;
  const auto m    = f.fun();
  const auto at   = f.instance(m);
  const auto slow = f.callee(m, at, "slow");
  auto scope      = f.context->beginScope({});
  ASSERT_TRUE(scope);
  const auto answer = f.one(f.ask(*scope, slow, {Value{std::int64_t{200}}}));
  ASSERT_TRUE(answer);
  const auto pair =
      f.context->readTerm(std::get<Reference>(answer->value.view()).target);
  ASSERT_TRUE(pair);
  BudgetLimit tight;
  tight.cycles       = 100;
  const auto starved = f.context->force(pair->arguments[0].view(),
                                        {.budget = tight, .cancellation = {}});
  ASSERT_NE(faultOf(starved), nullptr);
  EXPECT_EQ(faultOf(starved)->kind, FaultKind::Budget)
      << faultOf(starved)->message;
  EXPECT_LE(starved.usage.cycles, 100U);
  // Nothing of the stopped run is left behind.
  EXPECT_EQ(f.number(pair->arguments[0].view()), 7);
}

TEST(ModuleLazyValueTest, ACallStoppedInsideALazyBodyLeavesTheContextUsable) {
  Host f;
  const auto m    = f.fun();
  const auto at   = f.instance(m);
  const auto slow = f.callee(m, at, "slow");
  for (const std::size_t cycles : {40U, 100U, 400U}) {
    auto scope = f.context->beginScope({});
    ASSERT_TRUE(scope) << scope.error().message;
    BudgetLimit tight;
    tight.cycles       = cycles;
    const auto stopped = f.ask(*scope, slow, {Value{std::int64_t{100'000}}},
                               AnswerEvaluation::Full, tight);
    ASSERT_NE(faultOf(stopped), nullptr);
    EXPECT_EQ(faultOf(stopped)->kind, FaultKind::Budget)
        << faultOf(stopped)->message;
    EXPECT_TRUE(scope->end(ScopeEnd::Rollback));
  }
  auto scope = f.context->beginScope({});
  ASSERT_TRUE(scope) << scope.error().message;
  const auto answer = f.one(f.ask(*scope, slow, {Value{std::int64_t{3}}}));
  ASSERT_TRUE(answer);
}

TEST(ModuleLazyValueTest, AHandleEndsWithItsCall) {
  Host f;
  Host other;
  const auto m    = f.fun();
  const auto at   = f.instance(m);
  const auto both = f.callee(m, at, "both");
  auto scope      = f.context->beginScope({});
  ASSERT_TRUE(scope);
  auto answer = f.one(f.ask(*scope, both, {Value{std::int64_t{1}}}));
  ASSERT_TRUE(answer);
  auto pair =
      f.context->readTerm(std::get<Reference>(answer->value.view()).target);
  ASSERT_TRUE(pair);
  const Value part = pair->arguments[0].view();
  const auto lazy  = std::get<LazyHandle>(part);

  // It is no cell, and another context's is not this one's.
  EXPECT_EQ(refusalOf(f.context->makeScalar(*scope, part).error()),
            std::nullopt); // the stream is innermost, so the scope refuses
  const auto foreign = other.context->force(part, {});
  ASSERT_NE(faultOf(foreign), nullptr);
  EXPECT_EQ(faultOf(foreign)->kind, FaultKind::InvalidHandle);
  const auto crossed = pair->arguments[0].copyFor(*other.context);
  ASSERT_FALSE(crossed);
  EXPECT_EQ(crossed.error().kind, FaultKind::InvalidHandle);

  // A copy is a handle of its own.
  auto copy = f.context->copyValue(part);
  ASSERT_TRUE(copy);
  EXPECT_TRUE(f.context->release(lazy));
  EXPECT_FALSE(f.context->release(lazy));
  EXPECT_EQ(faultOf(f.context->force(part, {}))->kind,
            FaultKind::InvalidHandle);
  EXPECT_EQ(f.number(copy->view()), 2);

  EXPECT_TRUE(f.context->close(answer->stream, CloseMode::Abandon));
  const auto stale = f.context->force(copy->view(), {});
  ASSERT_NE(faultOf(stale), nullptr);
  EXPECT_EQ(faultOf(stale)->kind, FaultKind::Stale);
  EXPECT_TRUE(scope->end(ScopeEnd::Rollback));
  const auto closed = f.context->force(copy->view(), {});
  EXPECT_NE(faultOf(closed), nullptr);
}

TEST(ModuleLazyValueTest, RollingBackAForceMakesTheNextOneRunAgain) {
  Host f;
  const auto m    = f.fun();
  const auto at   = f.instance(m);
  const auto both = f.callee(m, at, "both");
  auto scope      = f.context->beginScope({});
  ASSERT_TRUE(scope);
  const auto answer = f.one(f.ask(*scope, both, {Value{std::int64_t{5}}}));
  ASSERT_TRUE(answer);
  const auto pair =
      f.context->readTerm(std::get<Reference>(answer->value.view()).target);
  ASSERT_TRUE(pair);
  std::optional<OwnedValue> inner;
  {
    auto nested = f.context->beginScope({});
    ASSERT_TRUE(nested);
    inner = f.whnf(pair->arguments[0].view());
    ASSERT_TRUE(inner);
    EXPECT_EQ(f.text(inner->view()), "6");
    EXPECT_TRUE(nested->end(ScopeEnd::Rollback));
  }
  // The result ended with the scope it was forced in; the lazy value did not.
  EXPECT_EQ(
      f.context->read(std::get<Reference>(inner->view()).target).error().kind,
      FaultKind::Stale);
  const auto bodies = f.vm.lazyCounts().bodies;
  EXPECT_EQ(f.number(pair->arguments[0].view()), 6);
  EXPECT_GT(f.vm.lazyCounts().bodies, bodies);
}

TEST(ModuleLazyValueTest, ALazyActualGoesAsItIsWhereTheCalleeReadsItLazily) {
  Host f;
  const auto m    = f.fun();
  const auto at   = f.instance(m);
  const auto nats = f.callee(m, at, "nats");
  const auto take = f.callee(m, at, "tk");
  auto scope      = f.context->beginScope({});
  ASSERT_TRUE(scope);
  const auto answer = f.one(f.ask(*scope, nats, {Value{std::int64_t{10}}}));
  ASSERT_TRUE(answer);
  const auto cell =
      f.context->readTerm(std::get<Reference>(answer->value.view()).target);
  ASSERT_TRUE(cell);
  auto inner = f.context->beginScope({});
  ASSERT_TRUE(inner);
  // The endless tail, and then the list itself, whose tail is not evaluated.
  const auto rest = f.one(f.ask(
      *inner, take, {Value{std::int64_t{3}}, cell->arguments.at(1).view()}));
  ASSERT_TRUE(rest);
  EXPECT_THAT(f.prefix(rest->value.view(), 9), ElementsAre(11, 12, 13));
  EXPECT_TRUE(f.context->close(rest->stream, CloseMode::Abandon));
  const auto all = f.one(
      f.ask(*inner, take, {Value{std::int64_t{2}}, answer->value.view()}));
  ASSERT_TRUE(all);
  EXPECT_THAT(f.prefix(all->value.view(), 9), ElementsAre(10, 11));
}

TEST(ModuleLazyValueTest, ALazyActualIsEvaluatedForACalleeThatTakesValues) {
  Host f;
  const auto g    = f.geo();
  const auto m    = f.fun();
  const auto at   = f.instance(m);
  const auto geo  = f.instance(g);
  const auto both = f.callee(m, at, "both");
  const auto slow = f.callee(m, at, "slow");
  const auto inc  = f.callee(g, geo, "inc");
  const auto pick = f.callee(g, geo, "pick");
  auto scope      = f.context->beginScope({});
  ASSERT_TRUE(scope);
  const auto answer = f.one(f.ask(*scope, both, {Value{std::int64_t{20}}}));
  ASSERT_TRUE(answer);
  const auto pair =
      f.context->readTerm(std::get<Reference>(answer->value.view()).target);
  ASSERT_TRUE(pair);
  auto inner = f.context->beginScope({});
  ASSERT_TRUE(inner);
  const auto sum = f.one(f.ask(*inner, inc, {pair->arguments[1].view()}));
  ASSERT_TRUE(sum);
  EXPECT_EQ(f.number(sum->value.view()), 41);
  EXPECT_TRUE(f.context->close(sum->stream, CloseMode::Abandon));

  // A formal the callee declares lazy takes it as it is: nothing runs.
  const auto parts = f.one(f.ask(*inner, slow, {Value{std::int64_t{100}}}));
  ASSERT_TRUE(parts);
  const auto slowPair =
      f.context->readTerm(std::get<Reference>(parts->value.view()).target);
  ASSERT_TRUE(slowPair);
  auto last = f.context->beginScope({});
  ASSERT_TRUE(last);
  const auto bodies = f.vm.lazyCounts().bodies;
  const auto picked = f.one(f.ask(
      *last, pick, {Value{std::int64_t{9}}, slowPair->arguments[0].view()}));
  ASSERT_TRUE(picked);
  EXPECT_EQ(f.number(picked->value.view()), 9);
  EXPECT_EQ(f.vm.lazyCounts().bodies, bodies);
  EXPECT_TRUE(f.context->close(picked->stream, CloseMode::Abandon));

  // Evaluating an actual spends the call's own budget.
  BudgetLimit tight;
  tight.cycles      = 60;
  const auto short_ = f.ask(*last, inc, {slowPair->arguments[0].view()},
                            AnswerEvaluation::Full, tight);
  ASSERT_NE(faultOf(short_), nullptr);
  EXPECT_EQ(faultOf(short_)->kind, FaultKind::Budget);
  EXPECT_LE(short_.usage.cycles, 60U);
  // A call its actuals do not fit runs none of them.
  const auto before = f.vm.lazyCounts().bodies;
  const auto wrong  = f.ask(
      *last, inc, {slowPair->arguments[0].view(), Value{std::int64_t{1}}});
  ASSERT_NE(faultOf(wrong), nullptr);
  EXPECT_EQ(refusalOf(*faultOf(wrong)), RefusalReason::ArityMismatch);
  EXPECT_EQ(f.vm.lazyCounts().bodies, before);
}

TEST(ModuleLazyValueTest, APartWhoseCodeCallsImageCodeRunsInItsInstance) {
  // The lazy field calls a Vicon procedure, which runs in the image the
  // instance holds, though the call that made the field has returned.
  Host f;
  f.icon("procedure twice(n) return n + n end\ntwice(1)");
  const auto m  = f.fun("import \"lib:icon\" (twice);\n"
                         "later x = (twice x, 1);\n",
                        "vlace:later");
  const auto at = f.instance(m);
  auto scope    = f.context->beginScope({});
  ASSERT_TRUE(scope);
  const auto answer =
      f.one(f.ask(*scope, f.callee(m, at, "later"), {Value{std::int64_t{21}}}));
  ASSERT_TRUE(answer);
  const auto pair =
      f.context->readTerm(std::get<Reference>(answer->value.view()).target);
  ASSERT_TRUE(pair);
  EXPECT_EQ(classOf(pair->arguments[0].view()), ValueClass::Lazy);
  // A Vicon procedure may answer more than once, so VLACE reads a list.
  EXPECT_THAT(f.prefix(pair->arguments[0].view(), 5), ElementsAre(42));
}

TEST(ModuleLazyValueTest, ALazyPartSpendsItsInstancesSandboxQuota) {
  Host f;
  f.runtime->enableExtension("ext.sandbox");
  const auto m = f.fun();
  SandboxProfile profile;
  profile.opcodes         = OpcodeProfile::Full;
  profile.lifetime.cycles = 3'000;
  const auto at           = f.instance(m, {.budget = {}, .sandbox = profile});
  const auto slow         = f.callee(m, at, "slow");
  auto scope              = f.context->beginScope({});
  ASSERT_TRUE(scope);
  const auto answer =
      f.one(f.ask(*scope, slow, {Value{std::int64_t{100'000}}}));
  ASSERT_TRUE(answer);
  const auto pair =
      f.context->readTerm(std::get<Reference>(answer->value.view()).target);
  ASSERT_TRUE(pair);
  const auto done = f.context->force(pair->arguments[0].view(), {});
  ASSERT_NE(faultOf(done), nullptr);
  EXPECT_EQ(faultOf(done)->kind, FaultKind::Budget) << faultOf(done)->message;
  EXPECT_LE(done.usage.cycles, 3'000U);
  // The quota is spent, so the instance's lazy values run no more.
  const auto after = f.context->force(pair->arguments[1].view(), {});
  ASSERT_NE(faultOf(after), nullptr);
  EXPECT_EQ(faultOf(after)->kind, FaultKind::Budget);
  EXPECT_EQ(after.usage.cycles, 0U);
}

TEST(ModuleLazyValueTest, ACalleeThatHoldsNoLazyValuesAnswersTheSame) {
  // Vicon evaluates what it returns, whatever the caller could hold.
  Host f;
  const auto m =
      f.icon("procedure later(n) delay ((1 to n) * 10) end\nlater(1)");
  const auto later = f.callee(m, f.instance(m), "later");
  for (const auto form : {AnswerEvaluation::Full, AnswerEvaluation::Lazy}) {
    auto scope = f.context->beginScope({});
    ASSERT_TRUE(scope);
    const auto answer =
        f.one(f.ask(*scope, later, {Value{std::int64_t{2}}}, form));
    ASSERT_TRUE(answer);
    EXPECT_EQ(classOf(answer->value.view()), ValueClass::Int64);
  }
}

TEST(ModuleLazyValueTest, ABodyThatFailsIsNoSolution) {
  // A lazy value the host's own code made: a body of one op, which fails.
  Host f;
  const auto lazy =
      adopt(*f.context, test_support::lazyOf(f.vm, OpcodeKind::Fail, {}));
  ASSERT_TRUE(lazy);
  auto scope = f.context->beginScope({});
  ASSERT_TRUE(scope);
  const auto done = f.context->force(Value{Reference{*lazy}}, {});
  ASSERT_NE(faultOf(done), nullptr);
  EXPECT_EQ(faultOf(done)->kind, FaultKind::NoSolution)
      << faultOf(done)->message;
}

TEST(ModuleLazyValueTest, ReadTermAnswersTermsAndTheEndOfAListAlone) {
  Host f;
  const auto one  = f.arena.makeScalarCell(std::int64_t{1});
  const auto open = f.stdlib.makeVar("X");
  const auto list = adopt(*f.context, f.stdlib.makeList({one}));
  const auto term = adopt(*f.context, f.stdlib.makeTerm("foo", {one, open}));
  const auto leaf = adopt(*f.context, one);
  const auto text = adopt(*f.context, f.arena.makeCell("[]"));
  const auto free = adopt(*f.context, open);
  const auto read = f.context->readTerm(*list);
  ASSERT_TRUE(read) << read.error().message;
  EXPECT_EQ(read->functor, ".");
  ASSERT_EQ(read->arguments.size(), 2U);
  const auto end = f.context->readTerm(
      std::get<Reference>(read->arguments[1].view()).target);
  ASSERT_TRUE(end) << end.error().message;
  EXPECT_EQ(end->functor, "[]");
  EXPECT_TRUE(end->arguments.empty());
  const auto foo = f.context->readTerm(*term);
  ASSERT_TRUE(foo);
  EXPECT_EQ(foo->functor, "foo");
  EXPECT_EQ(foo->arguments.size(), 2U);
  // The text "[]" is no end of a list.
  for (const auto &handle : {leaf, text})
    EXPECT_EQ(refusalOf(f.context->readTerm(*handle).error()),
              RefusalReason::WrongValueClass);
  EXPECT_EQ(refusalOf(f.context->readTerm(*free).error()),
            RefusalReason::UnboundVariable);
  // Only a lazy value or a reference is forced, and in a scope.
  EXPECT_EQ(refusalOf(*faultOf(f.context->force(Value{true}, {}))),
            RefusalReason::WrongValueClass);
  EXPECT_EQ(faultOf(f.context->force(Value{Reference{*leaf}}, {}))->kind,
            FaultKind::InvalidState);
}

} // namespace
} // namespace zigzag::vortex::abi
