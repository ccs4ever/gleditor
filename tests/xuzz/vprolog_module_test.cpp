/**
 * @file vprolog_module_test.cpp
 * @brief A Vprolog program as a logic-package module (vortex-module-abi.md
 *        §9.4, §11.5): one PredicateSet export per (functor, arity), clauses
 *        in source order, std:logic as a dependency, and queries through the
 *        context as logic streams.
 */
#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <variant>
#include <vector>

#include "../support/vortex_abi_fixture.hpp"
#include "common/xanadu/vortex/module_abi.hpp"
#include "common/xanadu/vortex/module_builder.hpp"
#include "common/xanadu/vprolog/compiler.hpp"
#include "common/xanadu/vprolog/parser.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"

namespace xanadu::vprolog {
namespace {

namespace abi = zigzag::vortex::abi;
using test_support::AbiFixture;
using zigzag::vortex::FaultKind;
using zigzag::vortex::logic::PredicateKey;

// join/2 and join/3 are the design's append/2 and append/3 (§11.5).
constexpr std::string_view kLists = R"(
join([], L, L).
join([H|T], L, [H|R]) :- join(T, L, R).
join(X, Y) :- join(X, Y, [1, 2]).
count(0, []).
count(N, [N|T]) :- N > 0, M is N - 1, count(M, T).
len([], 0).
len([_|T], N) :- len(T, M), N is M + 1.
deep(N) :- count(2000, L), len(L, N).
colour(red).
colour(green).
colour(blue).
)";

/// A program compiled in its own arena, then finished into the fixture's
/// context, published and instantiated: the cross-arena road a package takes.
struct Prolog : AbiFixture {
  zigzag::ArenaManifold sourceArena;
  zigzag::vortex::VortexCore sourceCore{sourceArena};
  zigzag::vortex::VortexVM sourceVm{sourceCore};
  Compiler compiler{sourceCore, sourceVm};
  struct Published {
    abi::ModuleSetHandle set;
    abi::InstanceHandle instance;
    abi::ModuleInfo info;
  };
  Published m;

  explicit Prolog(const std::string_view source = kLists) : m(load(source)) {}

  Published load(const std::string_view source) {
    Parser parser(source);
    compiler.compileProgram(parser.parseProgram());
    auto module = compiler.moduleOf("lib:lists", "1");
    if (!module) throw std::runtime_error(module.error().message);
    auto made = module->finish(*context, {});
    if (!made) throw std::runtime_error(made.error().message);
    auto inspected = context->inspect(*made);
    if (!inspected || !inspected->id) throw std::runtime_error("no module id");
    auto done = context->publish(std::nullopt, std::array{*made}, {});
    if (!done) throw std::runtime_error(done.error().message);
    std::ignore = context->release(*made);
    auto inst   = context->instantiate(done->set, *inspected->id, {});
    if (!inst) throw std::runtime_error(inst.error().message);
    return {done->set, *inst, std::move(*inspected)};
  }

  /// Every solution of @p key over @p arguments, each rendered argument by
  /// argument, up to @p limit pulls; the stream is closed with Abandon.
  std::vector<std::vector<std::string>>
  solutions(const PredicateKey &key, std::span<const abi::QueryArgument> args,
            const std::size_t limit = 100,
            const std::string &path = "lib:lists") {
    auto predicate = context->resolve(m.set, path, key);
    EXPECT_TRUE(predicate) << predicate.error().message;
    if (!predicate) return {};
    auto scope = context->beginScope({});
    EXPECT_TRUE(scope);
    auto stream = context->query(*scope, {.predicate    = *predicate,
                                          .instance     = m.instance,
                                          .arguments    = args,
                                          .budget       = {},
                                          .cancellation = {}});
    EXPECT_TRUE(stream) << stream.error().message;
    if (!stream) return {};
    std::vector<std::vector<std::string>> out;
    while (out.size() < limit) {
      const auto pulled = context->pull(*stream, {});
      const auto *item  = std::get_if<abi::Item>(&pulled.outcome);
      if (item == nullptr) {
        EXPECT_TRUE(std::holds_alternative<abi::End>(pulled.outcome))
            << std::get<abi::Failed>(pulled.outcome).fault.message;
        break;
      }
      std::vector<std::string> row;
      for (const auto &value : item->values) {
        const auto *ref = std::get_if<abi::Reference>(&value.view());
        EXPECT_NE(ref, nullptr);
        if (ref == nullptr) continue;
        auto text = context->renderTerm(ref->target);
        EXPECT_TRUE(text) << text.error().message;
        row.push_back(text ? *text : std::string{});
      }
      out.push_back(std::move(row));
    }
    EXPECT_TRUE(context->close(*stream, abi::CloseMode::Abandon));
    EXPECT_TRUE(scope->end(abi::ScopeEnd::Rollback));
    std::ignore = context->release(*predicate);
    return out;
  }
};

TEST(VprologModuleTest, EachFunctorAndArityIsItsOwnPredicateSetExport) {
  Prolog f;
  std::vector<PredicateKey> keys;
  for (const auto &exported : f.m.info.exports) {
    EXPECT_EQ(exported.kind, abi::SymbolKind::PredicateSet);
    ASSERT_TRUE(std::holds_alternative<PredicateKey>(exported.key));
    keys.push_back(std::get<PredicateKey>(exported.key));
  }
  for (const PredicateKey &key :
       {PredicateKey{"join", 2}, PredicateKey{"join", 3},
        PredicateKey{"count", 2}, PredicateKey{"len", 2},
        PredicateKey{"deep", 1}, PredicateKey{"colour", 1}})
    EXPECT_NE(std::ranges::find(keys, key), keys.end()) << key.display();
  EXPECT_EQ(keys.size(), 6U);
  // std:logic is a dependency by its exact id.
  ASSERT_EQ(f.m.info.dependencies.size(), 1U);
  const auto logic = f.context->lookup(f.m.set, "std:logic");
  ASSERT_TRUE(logic) << logic.error().message;
  EXPECT_EQ(*logic, f.m.info.dependencies.front().id);
}

TEST(VprologModuleTest, JoinOfTwoAndOfThreeCoexist) {
  Prolog f;
  const std::array<abi::QueryArgument, 2> two{abi::Unbound{}, abi::Unbound{}};
  EXPECT_EQ(f.solutions({"join", 2}, two),
            (std::vector<std::vector<std::string>>{
                {"[]", "[1, 2]"}, {"[1]", "[2]"}, {"[1, 2]", "[]"}}));
  // join/3 with every argument unbound enumerates without end: the
  // stream is abandoned after three answers.
  const std::array<abi::QueryArgument, 3> three{abi::Unbound{}, abi::Unbound{},
                                                abi::Unbound{}};
  const auto open = f.solutions({"join", 3}, three, 3);
  ASSERT_EQ(open.size(), 3U);
  EXPECT_EQ(open.front().front(), "[]");
}

TEST(VprologModuleTest, ClausesAnswerInSourceOrder) {
  Prolog f;
  const std::array<abi::QueryArgument, 1> one{abi::Unbound{}};
  EXPECT_EQ(
      f.solutions({"colour", 1}, one),
      (std::vector<std::vector<std::string>>{{"red"}, {"green"}, {"blue"}}));
}

TEST(VprologModuleTest, AMissingPredicateIsNotAPredicateWithNoSolution) {
  Prolog f;
  auto missing =
      f.context->resolve(f.m.set, "lib:lists", PredicateKey{"len", 3});
  ASSERT_FALSE(missing);
  EXPECT_EQ(missing.error().kind, FaultKind::MissingSymbol);

  auto scope = f.context->beginScope({});
  ASSERT_TRUE(scope);
  auto purple = f.context->makeScalar(*scope, std::int64_t{7});
  ASSERT_TRUE(purple);
  const std::array<abi::QueryArgument, 1> seven{
      abi::Value{abi::Reference{*purple}}};
  auto colour =
      f.context->resolve(f.m.set, "lib:lists", PredicateKey{"colour", 1});
  ASSERT_TRUE(colour);
  auto stream = f.context->query(*scope, {.predicate    = *colour,
                                          .instance     = f.m.instance,
                                          .arguments    = seven,
                                          .budget       = {},
                                          .cancellation = {}});
  ASSERT_TRUE(stream) << stream.error().message;
  EXPECT_TRUE(
      std::holds_alternative<abi::End>(f.context->pull(*stream, {}).outcome));
  ASSERT_TRUE(f.context->close(*stream, abi::CloseMode::Abandon));
}

// Clauses with variables are module cells (Vlog's d.vars rank is bookkeeping
// to the closure walk, OAF-16, and the import leaves the rank's tail off the
// module), so a list recursion runs from the published cells under the logic
// limits (§16.1 "Budgets"). The depth is 2,000, not 10,000: the solver's
// time grows with the square of the depth (1,000 deep 1 s, 4,000 deep 19 s
// in the vprolog binary), so 10,000 deep, which returns 10000 too, takes
// three minutes.
TEST(VprologModuleTest, AListRecursionTwoThousandDeepReturnsItsSolution) {
  Prolog f;
  const std::array<abi::QueryArgument, 1> one{abi::Unbound{}};
  EXPECT_EQ(f.solutions({"deep", 1}, one),
            (std::vector<std::vector<std::string>>{{"2000"}}));
}

TEST(VprologModuleTest, AModuleUsesTheLibraryAndItsOwnPredicatesOfItsNames) {
  // reverse/2 is in the library too: the module's own answers its goals, once
  // each, and the library's keeps answering term_variables/2, which bagof/3
  // stands on.
  Prolog f;
  Compiler(f.core, f.vm).installLibrary();
  Compiler used{f.sourceCore, f.sourceVm};
  Parser parser("score(ann, 3).\nscore(bob, 1).\nscore(cat, 2).\n"
                "reverse(L, back(L)).\n"
                "ranked(X) :- findall(S - P, score(P, S), Ps), msort(Ps, X).\n"
                "turned(X) :- maplist(reverse, [a], X).\n"
                "who(X) :- bagof(P, S ^ (score(P, S), S > 1), X).\n"
                "best(X) :- aggregate_all(max(S, P), score(P, S), max(_, X)).");
  used.compileProgram(parser.parseProgram());
  auto module = used.moduleOf("lib:scores", "1");
  ASSERT_TRUE(module) << module.error().message;
  auto made = module->finish(*f.context, {});
  ASSERT_TRUE(made) << made.error().message;
  auto inspected = f.context->inspect(*made);
  ASSERT_TRUE(inspected && inspected->id);
  auto done = f.context->publish(std::nullopt, std::array{*made}, {});
  ASSERT_TRUE(done) << done.error().message;
  std::ignore   = f.context->release(*made);
  auto instance = f.context->instantiate(done->set, *inspected->id, {});
  ASSERT_TRUE(instance) << instance.error().message;
  f.m = {done->set, *instance, *inspected};
  const std::array<abi::QueryArgument, 1> open{abi::Unbound{}};
  using Rows      = std::vector<std::vector<std::string>>;
  const auto rows = [&](const std::string &name) {
    return f.solutions({name, 1}, open, 100, "lib:scores");
  };
  EXPECT_EQ(rows("ranked"), (Rows{{"[-(1, bob), -(2, cat), -(3, ann)]"}}));
  EXPECT_EQ(rows("turned"), (Rows{{"[back(a)]"}}));
  EXPECT_EQ(rows("who"), (Rows{{"[ann, cat]"}}));
  EXPECT_EQ(rows("best"), (Rows{{"ann"}}));
}

TEST(VprologModuleTest, TheSameProgramHashesToOneModuleId) {
  Prolog first;
  zigzag::ArenaManifold arena;
  zigzag::vortex::VortexCore core{arena};
  zigzag::vortex::VortexVM vm{core};
  Compiler again{core, vm};
  Parser parser(kLists);
  again.compileProgram(parser.parseProgram());
  auto module = again.moduleOf("lib:lists", "another label");
  ASSERT_TRUE(module) << module.error().message;
  const auto built = module->build();
  ASSERT_TRUE(built) << built.error().message;
  EXPECT_EQ(built->id, first.m.info.id);
}

} // namespace
} // namespace xanadu::vprolog
