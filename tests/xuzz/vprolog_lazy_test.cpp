/**
 * @file vprolog_lazy_test.cpp
 * @brief Lazy goals in Vprolog with no other language involved (ext.lazy):
 *        lazy/2, lazy_value/1, and where a value is evaluated.
 */
#include <gtest/gtest.h>

#include <string>
#include <string_view>
#include <vector>

#include "common/xanadu/vortex/vortex_core.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"
#include "common/xanadu/vprolog/compiler.hpp"
#include "common/xanadu/vprolog/parser.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"

namespace {

using Answers = std::vector<std::string>;

struct Session {
  zigzag::ArenaManifold arena;
  zigzag::vortex::VortexCore core{arena};
  zigzag::vortex::VortexVM vm{core};
  xanadu::vprolog::Compiler compiler{core, vm};
  std::uint64_t bodies{0};

  /// X of each solution, or the refusal as the one answer.
  Answers ask(const std::string_view clauses, const std::string_view goal,
              const std::size_t most = 20) {
    const auto before = vm.lazyCounts().bodies;
    Answers out;
    try {
      const std::string program{clauses};
      xanadu::vprolog::Parser parser(program);
      compiler.compileProgram(parser.parseProgram());
      for (const auto &solution :
           compiler.solve(compiler.compileQuery(std::string{goal}), most)) {
        if (const auto x = solution.formatted.find("X");
            x != solution.formatted.end())
          out.push_back(x->second);
        else
          out.emplace_back("an answer with no X");
      }
    } catch (const std::exception &error) {
      out.emplace_back(error.what());
    }
    bodies = vm.lazyCounts().bodies - before;
    return out;
  }
};

TEST(VprologLazyTest, AGoalRunsWhenItsValueIsRead) {
  Session s;
  EXPECT_EQ(s.ask("", "lazy(_Y, _Y is 6 * 7), X is _Y + 0"), Answers{"42"});
  EXPECT_EQ(s.bodies, 1U);
  // One that nothing reads never runs, whatever it would do.
  EXPECT_EQ(s.ask("", "lazy(_Y, _Y is 1 // 0), X = 5"), Answers{"5"});
  EXPECT_EQ(s.bodies, 0U);
  // Unifying it with a fresh variable reads nothing; with a value it does.
  EXPECT_EQ(s.ask("", "lazy(_Y, _Y = b), _Z = _Y, _Z = b, X = yes"),
            Answers{"yes"});
  EXPECT_EQ(s.bodies, 1U);
  EXPECT_EQ(s.ask("", "lazy(_Y, _Y = b), _Y = c, X = yes"), Answers{});
}

TEST(VprologLazyTest, AnAnswerIsEvaluatedAndAnUnderscoredOneIsNot) {
  Session s;
  EXPECT_EQ(s.ask("", "lazy(X, X is 2 + 3)"), Answers{"5"});
  EXPECT_EQ(s.ask("", "lazy(X, X = f(_A, 2)), X = f(1, _B)"),
            Answers{"f(1, 2)"});
  EXPECT_EQ(s.ask("", "X = 1, lazy(_Y, _Y is 1 // 0)"), Answers{"1"});
}

TEST(VprologLazyTest, AVariableIsNamedWhereverItStandsFirst) {
  Session s;
  EXPECT_EQ(s.ask("p(A, f(A)).\n", "p(X, f(X)), X = 1"), Answers{"1"});
}

TEST(VprologLazyTest, AListWithNoEndIsReadAsFarAsItIsAskedFor) {
  Session s;
  constexpr std::string_view kNats =
      "nats(N, [N | T]) :- lazy(T, (M is N + 1, nats(M, T))).\n"
      "below(L, X) :- nats(1, Xs), member(X, Xs), X < L.\n"
      "nth(0, [X | _], X).\n"
      "nth(N, [_ | T], X) :- N > 0, M is N - 1, nth(M, T, X).\n";
  EXPECT_EQ(s.ask(kNats, "nats(1, _Xs), nth(5, _Xs, X)"), Answers{"6"});
  // The walk also looks at whether there is a list after the element it wants.
  EXPECT_LE(s.bodies, 6U);
  EXPECT_EQ(s.ask("", "nats(3, _Xs), member(X, _Xs)", 3),
            (Answers{"3", "4", "5"}));
}

TEST(VprologLazyTest, BacktrackingForgetsAValueAndOnlyTheFirstSolutionCounts) {
  Session s;
  s.vm.countLazyRepeats(true);
  EXPECT_EQ(s.ask("two(1).\ntwo(2).\n",
                  "lazy(_Y, two(_Y)), two(_Z), X is _Y * 10 + _Z"),
            (Answers{"11", "12"}));
  // Read after the choice, it is evaluated once for each alternative.
  EXPECT_EQ(s.bodies, 2U);
  EXPECT_EQ(s.vm.lazyCounts().repeated, 1U);
  EXPECT_EQ(
      s.ask("", "lazy(_Y, two(_Y)), _W is _Y, two(_Z), X is _Y * 10 + _Z"),
      (Answers{"11", "12"}));
  EXPECT_EQ(s.bodies, 1U);
}

TEST(VprologLazyTest, LazyValueTellsAnUnevaluatedOne) {
  Session s;
  EXPECT_EQ(s.ask("", "lazy(_Y, _Y is 1 + 1), lazy_value(_Y), X = yes"),
            Answers{"yes"});
  EXPECT_EQ(s.bodies, 0U);
  EXPECT_EQ(
      s.ask("", "lazy(_Y, _Y is 1 + 1), _Z is _Y, lazy_value(_Y), X = yes"),
      Answers{});
  EXPECT_EQ(s.ask("", "_Y = 3, lazy_value(_Y), X = yes"), Answers{});
}

TEST(VprologLazyTest, AFailingGoalFailsWhateverReadsIt) {
  Session s;
  EXPECT_EQ(s.ask("only(1).\n", "lazy(_Y, (only(_Y), _Y > 3)), X is _Y"),
            Answers{});
}

TEST(VprologLazyTest, WhatALazyGoalMayNotDo) {
  Session s;
  const auto refused = s.ask("", "lazy(X, (write(a), X = 1))");
  ASSERT_EQ(refused.size(), 1U);
  EXPECT_NE(refused.front().find("which has an effect"), std::string::npos)
      << refused.front();
  const auto unbound = s.ask("", "lazy(X, true)");
  ASSERT_EQ(unbound.size(), 1U);
  EXPECT_NE(unbound.front().find("left its variable unbound"),
            std::string::npos)
      << unbound.front();
}

TEST(VprologLazyTest, AnOrdinaryListIsNotLimited) {
  Session s;
  s.vm.setLazyLimits({.maxDeepNodes = 50});
  EXPECT_EQ(s.ask("up(N, N, [N]).\n"
                  "up(A, B, [A | T]) :- A < B, C is A + 1, up(C, B, T).\n"
                  "end([X], X).\nend([_ | T], X) :- end(T, X).\n",
                  "up(1, 200, _Xs), end(_Xs, X), lazy(_Y, _Y = 1), _Y = 1", 1),
            Answers{"200"});
}

TEST(VprologLazyTest, TheLibraryReadsAsMuchAsItNeeds) {
  Session s;
  // A comparison and a sort read all of it.
  EXPECT_EQ(s.ask("", "lazy(_A, _A is 1 + 1), compare(X, _A, 3)"),
            Answers{"<"});
  EXPECT_EQ(s.ask("", "lazy(_A, _A is 1 + 1), _A == 2, X = yes"),
            Answers{"yes"});
  EXPECT_EQ(s.ask("", "lazy(_A, _A = f(_B)), lazy(_B, _B is 2 * 2), "
                      "_A @> f(3), X = yes"),
            Answers{"yes"});
  EXPECT_EQ(s.ask("", "lazy(_A, _A is 1 + 1), msort([3, _A, 1], X)"),
            Answers{"[1, 2, 3]"});
  EXPECT_EQ(s.ask("", "lazy(_A, _A is 1 + 1), sort([3, _A, 2, 1], X)"),
            Answers{"[1, 2, 3]"});
  EXPECT_EQ(s.ask("by(O, A, B) :- compare(O, B, A).\n",
                  "lazy(_A, _A is 1 + 1), predsort(by, [3, _A, 1], X)"),
            Answers{"[3, 2, 1]"});
  // A type test reads its outermost layer only.
  EXPECT_EQ(s.ask("", "lazy(_A, _A is 1 + 1), integer(_A), X = yes"),
            Answers{"yes"});
  EXPECT_EQ(s.ask("", "lazy(_B, _B is 1 // 0), lazy(_A, _A = f(_B)), "
                      "compound(_A), callable(_A), X = yes"),
            Answers{"yes"});
  EXPECT_EQ(s.ask("", "lazy(_B, _B is 1 // 0), lazy(_A, _A = f(_B)), "
                      "functor(_A, X, _)"),
            Answers{"f"});
  EXPECT_EQ(s.ask("", "lazy(_A, _A = f(7, b)), _A =.. [_, X | _]"),
            Answers{"7"});
  // findall's copy outlives the backtracking that takes the value back.
  EXPECT_EQ(s.ask("", "findall(_Y, (member(_N, [1, 2, 3]), "
                      "lazy(_Y, _Y is _N * 10)), X)"),
            Answers{"[10, 20, 30]"});
  // A goal that is itself lazy is evaluated to be called.
  EXPECT_EQ(s.ask("one(1).\n", "lazy(_G, _G = one(X)), call(_G)"),
            Answers{"1"});
  EXPECT_EQ(s.ask("", "lazy(_L, _L = [4, 5]), last(_L, X)"), Answers{"5"});
}

TEST(VprologLazyTest, AnEffectIsFoundInsideAGoalOfGoals) {
  Session s;
  for (const std::string goal :
       {"(true ; write(a))", "(true -> write(a) ; true)", "once(write(a))",
        "ignore(nl)", "forall(true, write(a))", "call(write(a))",
        "findall(_Z, write(a), _)", "\\+ write(a)"}) {
    const auto said = s.ask("", "lazy(_Y, " + goal + "), X = 1");
    ASSERT_EQ(said.size(), 1U) << goal;
    EXPECT_NE(said.front().find("which has an effect"), std::string::npos)
        << goal << ": " << said.front();
  }
  // Nor may a predicate it calls have one, however far away.
  const std::string clauses = "loud(X) :- write(X).\n"
                              "far(0, X) :- once(loud(X)).\n"
                              "far(N, X) :- N > 0, M is N - 1, far(M, X).\n";
  const auto said = s.ask(clauses, "lazy(_Y, (far(3, a), _Y = 1)), X = 1");
  ASSERT_EQ(said.size(), 1U);
  EXPECT_NE(said.front().find("write/1, called in loud/1, which has an effect"),
            std::string::npos)
      << said.front();
  // A term that only looks like one is no goal.
  EXPECT_EQ(s.ask("", "lazy(_Y, findall(_Z, _Z = write(a), _Y)), X = 1"),
            Answers{"1"});
}

} // namespace
