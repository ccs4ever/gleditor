/**
 * @file vprolog_library_test.cpp
 * @brief Prolog's library: the control goals, call/N, the standard order and
 * the predicates std:prolog holds as clauses.
 */
#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

#include "common/xanadu/vortex/logic_compile.hpp"
#include "common/xanadu/vortex/result_text.hpp"
#include "common/xanadu/vortex/vortex_core.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"
#include "common/xanadu/vprolog/compiler.hpp"
#include "common/xanadu/vprolog/parser.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"

namespace {

using testing::ElementsAre;
using testing::HasSubstr;
using testing::IsEmpty;

struct Prolog {
  zigzag::ArenaManifold arena;
  zigzag::vortex::VortexCore core{arena};
  zigzag::vortex::VortexVM vm{core};
  xanadu::vprolog::Compiler compiler{core, vm};

  explicit Prolog(const std::string_view source = "") {
    xanadu::vprolog::Parser parser(source);
    compiler.compileProgram(parser.parseProgram());
  }
  /// What @p goals binds X to, a solution each; "yes" where X is not in them,
  /// and the error's text when they stop with one.
  std::vector<std::string> x(const std::string_view goals,
                             const std::size_t most = 50) {
    std::vector<std::string> out;
    try {
      for (const auto &solution :
           compiler.solve(compiler.compileQuery(goals), most)) {
        const auto found = solution.formatted.find("X");
        out.push_back(found == solution.formatted.end() ? "yes"
                                                        : found->second);
      }
    } catch (const std::exception &error) {
      out.push_back(std::string{"error: "} + error.what());
    }
    return out;
  }
};

using Case = std::pair<std::string_view, std::vector<std::string>>;

void expectAll(Prolog &prolog, const std::vector<Case> &cases) {
  for (const auto &[goal, answers] : cases)
    EXPECT_EQ(prolog.x(goal), answers) << goal;
}

} // namespace

TEST(VprologLibraryTest, BranchesChooseAndCommit) {
  Prolog p("sign(N, S) :- ( N < 0 -> S = minus ; N =:= 0 -> S = zero ; "
           "S = plus ).\n"
           "pick(X) :- ( X = a ; X = b ), true.\n"
           "cutout(X) :- ( member(X, [1, 2, 3]), X > 1, ! ; X = 9 ).\n"
           "cutout(10).\n");
  expectAll(p, {
                   {"sign(-3, X)", {"minus"}},
                   {"sign(0, X)", {"zero"}},
                   {"sign(8, X)", {"plus"}},
                   {"pick(X)", {"a", "b"}},
                   {"cutout(X)", {"2"}},
                   {"( member(X, [1, 2]) -> true )", {"1"}},
                   {"( fail -> X = 1 )", {}},
                   {"once(member(X, [a, b]))", {"a"}},
                   {"ignore(fail), X = 1", {"1"}},
                   {"ignore(member(X, [a, b]))", {"a"}},
                   {"forall(member(Y, [1, 2]), Y > 0)", {"yes"}},
                   {"forall(member(Y, [1, 2]), Y > 1)", {}},
                   {"\\+ (member(Y, [1, 2]), Y > 1)", {}},
               });
}

TEST(VprologLibraryTest, CallFindsAGoalByNameWhenItRuns) {
  Prolog p("double(A, B) :- B is A * 2.\n"
           "color(red).\ncolor(blue).\n"
           "run(G) :- G.\nrun(G, A) :- call(G, A).\n");
  expectAll(
      p, {
             {"G = color(X), call(G)", {"red", "blue"}},
             {"G = color, call(G, X)", {"red", "blue"}},
             {"run(color(X))", {"red", "blue"}},
             {"run(double(4), X)", {"8"}},
             {"G = member(X), call(G, [1, 2])", {"1", "2"}},
             {"G = (color(X), X \\= red), call(G)", {"blue"}},
             {"G = (color(X) ; X = green), call(G)", {"red", "blue", "green"}},
             {"G = (color(X), !), call(G)", {"red"}},
             {"G = findall(Y, color(Y), X), call(G)", {"[red, blue]"}},
             {"G = is(X), call(G, 1 + 2)", {"3"}},
             {"call(call, color(X))", {"red", "blue"}},
         });
  EXPECT_THAT(p.x("G = nowhere(1), call(G)"),
              ElementsAre(HasSubstr("no predicate nowhere")));
  EXPECT_THAT(p.x("call(G)"), ElementsAre(HasSubstr("unbound")));
}

TEST(VprologLibraryTest, SolutionsAreGatheredAsCopies) {
  Prolog p("age(ann, 30).\nage(bob, 25).\nage(cat, 30).\n"
           "likes(ann, tea).\nlikes(bob, tea).\nlikes(ann, jam).\n");
  expectAll(
      p, {
             {"findall(P, age(P, _), X)", {"[ann, bob, cat]"}},
             {"findall(A - P, age(P, A), X)",
              {"[-(30, ann), -(25, bob), -(30, cat)]"}},
             {"findall(P, age(P, 99), X)", {"[]"}},
             // A cell older than the goal is copied as it was, not as it is.
             {"T = f(Y), findall(T, member(Y, [1, 2]), X)", {"[f(1), f(2)]"}},
             {"findall(I, findall(J, member(J, [1, 2]), I), X)", {"[[1, 2]]"}},
             {"findall(P, age(P, 25), X, [end])", {"[bob, end]"}},
             {"aggregate_all(count, age(_, _), X)", {"3"}},
             {"aggregate_all(sum(A), age(_, A), X)", {"85"}},
             {"aggregate_all(max(A), age(_, A), X)", {"30"}},
             {"aggregate_all(max(A, P), age(P, A), max(_, X))", {"ann"}},
             {"aggregate_all(min(A), age(_, A), X)", {"25"}},
             {"aggregate_all(set(A), age(_, A), X)", {"[25, 30]"}},
             {"bagof(P, age(P, 30), X)", {"[ann, cat]"}},
             {"bagof(P, age(P, 99), X)", {}},
             {"bagof(D, likes(P, D), X)", {"[tea, jam]", "[tea]"}},
             {"setof(D, P ^ likes(P, D), X)", {"[jam, tea]"}},
         });
}

TEST(VprologLibraryTest, TermsAreTestedTakenApartAndBuilt) {
  Prolog p;
  for (const auto goal :
       {"atom(a)", "atom([])", "atomic(1)", "atomic(a)", "number(1.5)",
        "integer(3)", "float(3.0)", "compound(f(x))", "callable(a)",
        "callable(f(x))", "is_list([a, b])", "ground(f(a, [1]))"})
    EXPECT_THAT(p.x(goal), ElementsAre("yes")) << goal;
  for (const auto goal :
       {"atom(1)", "atom(f(x))", "atom(Y)", "atomic(f(x))", "atomic(Y)",
        "number(a)", "integer(3.0)", "float(3)", "compound(a)", "compound(Y)",
        "callable(1)", "callable(Y)", "is_list([a | T])", "is_list(a)",
        "ground(f(Y))"})
    EXPECT_THAT(p.x(goal), IsEmpty()) << goal;
  expectAll(p, {
                   {"functor(point(1, 2), X, _)", {"point"}},
                   {"functor(point(1, 2), _, X)", {"2"}},
                   {"functor(a, X, 0)", {"a"}},
                   {"functor(T, f, 2), T = f(1, 2), arg(2, T, X)", {"2"}},
                   {"arg(1, f(a, b), X)", {"a"}},
                   {"arg(X, f(a, b), b)", {"2"}},
                   {"f(a, b) =.. X", {"[f, a, b]"}},
                   {"X =.. [g, 1, 2]", {"g(1, 2)"}},
                   {"X =.. [a]", {"a"}},
                   {"copy_term(f(Y, Y), f(1, X))", {"1"}},
                   {"Y = 1, copy_term(f(Y), X)", {"f(1)"}},
               });
}

TEST(VprologLibraryTest, TheStandardOrderIsAFunctionOfTwoTerms) {
  Prolog p;
  for (const auto goal :
       {"f(Y) == f(Y)", "f(Y) \\== f(Z)", "Y @< 1", "1 @< a", "a @< f(a)",
        "1.0 @< 1", "1 @< 1.5", "a @< b", "f(b) @< g(a)", "z(1) @< a(1, 2)",
        "f(1, 2) @< f(1, 3)", "[1, 2] @< [1, 3]", "a @=< a", "b @>= a",
        "b @> a", "\\+ 1 == 1.0"})
    EXPECT_THAT(p.x(goal), ElementsAre("yes")) << goal;
  expectAll(
      p, {
             {"compare(X, 1, 2)", {"<"}},
             {"compare(X, b, a)", {">"}},
             {"compare(X, f(1), f(1))", {"="}},
             {"compare(<, 1, 2), X = 1", {"1"}},
             {"msort([b, 1, a, 2.0, f(x), 1], X)", {"[1, 1, 2, a, b, f(x)]"}},
             {"sort([c, a, b, a], X)", {"[a, b, c]"}},
             {"sort(0, @>=, [1, 3, 2, 3], X)", {"[3, 3, 2, 1]"}},
             {"sort(0, @>, [1, 3, 2, 3], X)", {"[3, 2, 1]"}},
             {"sort(1, @<, [f(2, a), f(1, b), f(2, c)], X)",
              {"[f(1, b), f(2, a)]"}},
             {"keysort([b - 1, a - 2, b - 0, a - 1], X)",
              {"[-(a, 2), -(a, 1), -(b, 1), -(b, 0)]"}},
         });
  Prolog q("shorter(O, A, B) :- length(A, M), length(B, N), "
           "( M < N -> O = (<) ; M > N -> O = (>) ; compare(O, A, B) ).\n");
  EXPECT_THAT(q.x("predsort(shorter, [[1, 2], [3], [], [3], [0]], X)"),
              ElementsAre("[[], [0], [3], [1, 2]]"));
  EXPECT_THAT(q.x("msort([a | T], X)"), ElementsAre(HasSubstr("open end")));
  EXPECT_THAT(q.x("msort(a, X)"), ElementsAre(HasSubstr("list is needed")));
}

TEST(VprologLibraryTest, TheListPredicates) {
  Prolog p("even(N) :- 0 is N mod 2.\nadd(X, A, B) :- B is A + X.\n"
           "inc(A, B) :- B is A + 1.\n");
  expectAll(
      p, {
             {"between(1, 3, X)", {"1", "2", "3"}},
             {"between(3, 1, X)", {}},
             {"between(1, 3, 2), X = in", {"in"}},
             {"between(1, inf, X), X > 3, !", {"4"}},
             {"succ(3, X)", {"4"}},
             {"succ(X, 4)", {"3"}},
             {"plus(1, X, 5)", {"4"}},
             {"memberchk(X, [a, b])", {"a"}},
             {"reverse([1, 2, 3], X)", {"[3, 2, 1]"}},
             {"nth0(1, [a, b, c], X)", {"b"}},
             {"nth1(1, [a, b, c], X)", {"a"}},
             {"nth1(X, [a, b, a], a)", {"1", "3"}},
             {"nth0(5, [a], X)", {}},
             {"last([1, 2, 3], X)", {"3"}},
             {"select(b, [a, b, c], X)", {"[a, c]"}},
             {"permutation([1, 2, 3], X)",
              {"[1, 2, 3]", "[1, 3, 2]", "[2, 1, 3]", "[2, 3, 1]", "[3, 1, 2]",
               "[3, 2, 1]"}},
             {"length([a, b], X)", {"2"}},
             {"length(L, 2), L = [X, _], X = one", {"one"}},
             {"length([a | T], 3), T = [_, X], X = end", {"end"}},
             {"length(L, X), X > 1, !", {"2"}},
             {"flatten([1, [2, [3, []]], 4], X)", {"[1, 2, 3, 4]"}},
             {"numlist(2, 5, X)", {"[2, 3, 4, 5]"}},
             {"sum_list([1, 2, 3.5], X)", {"6.5"}},
             {"max_list([2, 9, 4], X)", {"9"}},
             {"min_list([2, 9, 4], X)", {"2"}},
             {"list_to_set([a, b, a, c, b], X)", {"[a, b, c]"}},
             {"delete([a, b, a], a, X)", {"[b]"}},
             {"subtract([a, b, c], [b], X)", {"[a, c]"}},
             {"intersection([a, b, c], [c, a], X)", {"[a, c]"}},
             {"union([a, b], [b, c], X)", {"[a, b, c]"}},
             {"include(even, [1, 2, 3, 4], X)", {"[2, 4]"}},
             {"exclude(even, [1, 2, 3, 4], X)", {"[1, 3]"}},
             {"partition(even, [1, 2, 3], X, _)", {"[2]"}},
             {"maplist(even, [2, 4]), X = all", {"all"}},
             {"maplist(even, [2, 3])", {}},
             {"maplist(inc, [1, 2, 3], X)", {"[2, 3, 4]"}},
             {"maplist(inc, X, [2, 3])",
              {"error: Prolog resolution failed: instantiation error: A is "
               "unbound in is(B, +(A, 1))"}},
             {"maplist(plus(10), [1, 2], X)", {"[11, 12]"}},
             {"foldl(add, [1, 2, 3], 0, X)", {"6"}},
             {"pairs_keys_values(X, [a, b], [1, 2])", {"[-(a, 1), -(b, 2)]"}},
         });
}

TEST(VprologLibraryTest, AProgramsOwnPredicateAnswersItsGoalsAlone) {
  // The library's reverse/2 is what its term_variables/2 uses; the program's
  // is what the program's goals use, and each answers once.
  Prolog p("reverse(L, mine(L)).\nmember(X, bag(X)).\n");
  expectAll(p, {
                   {"reverse([1, 2], X)", {"mine([1, 2])"}},
                   {"member(X, bag(3))", {"3"}},
                   {"member(X, [1])", {}},
                   {"memberchk(X, [1])", {"1"}},
                   {"maplist(reverse, [a], X)", {"[mine(a)]"}},
                   {"bagof(Z, member(Z, bag(1)), X)", {"[1]"}},
               });
  xanadu::vprolog::Parser parser("findall(_, _, _).");
  EXPECT_THROW(p.compiler.compileProgram(parser.parseProgram()),
               zigzag::vortex::logic::LogicRefusal);
}

TEST(VprologLibraryTest, AnImportComesBeforeTheLibrary) {
  // std:list's reverse/1 answers as reverse/2, one value for each it holds.
  Prolog p(":- import(\"std:list\", [reverse, range]).\n");
  expectAll(p, {{"reverse(7, X)", {"7"}}, {"range(3, X)", {"1", "2", "3"}}});
}

// "a" and a are one text to read and to compare, as a text that another
// language made has to be; only the type tests tell them apart.
TEST(VprologLibraryTest, AStringIsATextThatIsNoAtom) {
  Prolog p(R"PL(
held("so").
held(so).
in(f("so", ["a", b])).
many(1, "s").
many(2, s).
many(3, "s").
many(4, s).
many(5, s).
many(6, s).
many(7, s).
many(8, "s").
many(9, s).
many(10, s).
)PL");
  expectAll(
      p, {
             {R"(string("a"))", {"yes"}},
             {R"(string(""))", {"yes"}},
             {"string(a)", {}},
             {"string(1)", {}},
             {"string(_)", {}},
             {R"(string(f("a")))", {}},
             {"string([])", {}},
             {R"(atom("a"))", {}},
             {"atom(a)", {"yes"}},
             {"atom([])", {"yes"}},
             {R"(callable("a"))", {}},
             {"callable(a)", {"yes"}},
             {R"(atomic("a"))", {"yes"}},
             {R"(compound("a"))", {}},
             {R"("a" = a)", {"yes"}},
             {R"("a" == a)", {"yes"}},
             {R"("a" = b)", {}},
             // It stays one in a clause, a fact, a term and a copy.
             {"held(X), string(X)", {"so"}},
             {"held(X), atom(X)", {"so"}},
             {"in(f(X, _)), string(X)", {"so"}},
             {"in(f(_, L)), member(X, L), string(X)", {"a"}},
             {"many(3, S), string(S), X = S", {"s"}},
             {"findall(N, (many(N, S), string(S)), X)", {"[1, 3, 8]"}},
             {"findall(S, held(S), L), member(X, L), string(X)", {"so"}},
             {"findall(f(S), held(S), L), member(f(X), L), string(X)", {"so"}},
             {R"(copy_term("a", X), string(X))", {"a"}},
             {R"(maplist(string, ["a", "b"]))", {"yes"}},
             {R"(include(string, ["a", b, "c"], X))", {"[a, c]"}},
         });
}

TEST(VprologLibraryTest, APredicateThatIsNotThereIsAnExistenceError) {
  Prolog p("p :- undefined_thing.\nq(1).\nq(2) :- nosuch(a, b).\n"
           "never :- fail, nosuch.\nchosen(X) :- ( X = 1 ; nosuch ).\n"
           "one(1).\n");
  for (const auto &[goal, name] : {
           std::pair{"undefined_thing(1)", "undefined_thing/1"},
           std::pair{"p", "undefined_thing/0"},
           std::pair{"q(2)", "nosuch/2"},
           std::pair{"\\+ nosuch", "nosuch/0"},
           std::pair{"findall(Y, nosuch(Y), _)", "nosuch/1"},
           // The arity is part of what a predicate is called by.
           std::pair{"one(1, 2)", "one/2"},
           std::pair{"reverse([])", "reverse/1"},
       }) {
    const auto found = p.x(goal);
    ASSERT_FALSE(found.empty()) << goal;
    EXPECT_THAT(found.back(),
                testing::AllOf(HasSubstr("existence error"), HasSubstr(name)))
        << goal;
  }
  // It is the call that is wrong, not the clause that holds it.
  EXPECT_THAT(p.x("never"), IsEmpty());
  EXPECT_THAT(p.x("q(X)", 1), ElementsAre("1"));
  EXPECT_THAT(p.x("chosen(X)", 1), ElementsAre("1"));
  EXPECT_THAT(p.x("one(2)"), IsEmpty());
}

TEST(VprologLibraryTest, WhatIsLeftOutSaysSo) {
  Prolog p;
  for (const auto goal : {"catch(true, _, true)", "assertz(a)", "writeq(a)",
                          "atom_length(a, X)", "( true *-> true ; true )"})
    EXPECT_THAT(p.x(goal), ElementsAre(HasSubstr("is not lowered"))) << goal;
}

TEST(VprologLibraryTest, PrintingAsksTheHostAndIsNotTakenBack) {
  Prolog p("say(X) :- member(X, [1, 2, 3]), write(X), nl, X > 1.\n");
  std::string written;
  std::ignore =
      p.vm.setHostService(std::string{zigzag::vortex::kOutputService},
                          [&](const zigzag::vortex::HostRequest &request)
                              -> zigzag::vortex::HostAnswer {
                            written += zigzag::vortex::hostText(request);
                            return std::nullopt;
                          });
  const auto taken = [&] { return std::exchange(written, {}); };
  EXPECT_THAT(p.x("say(X)", 1), ElementsAre("2"));
  EXPECT_EQ(taken(), "1\n2\n");
  EXPECT_THAT(p.x("X = b, writeln(point(X, [a, X], f(1)))"), ElementsAre("b"));
  EXPECT_EQ(taken(), "point(b, [a, b], f(1))\n");
  EXPECT_THAT(p.x("print(2.5), write(' '), write([]), nl"), ElementsAre("yes"));
  EXPECT_EQ(taken(), "2.5 []\n");
  // Each solution of a goal called by a goal prints as it is found.
  EXPECT_THAT(p.x("forall(member(X, [1, 2]), writeln(X))"), ElementsAre("X"));
  EXPECT_EQ(taken(), "1\n2\n");
  std::ignore =
      p.vm.setHostService(std::string{zigzag::vortex::kOutputService}, {});
  EXPECT_THAT(p.x("write(a)"),
              ElementsAre(HasSubstr("asks its host for output")));
}

TEST(VprologLibraryTest, LongListsStayInOneActivation) {
  Prolog p;
  EXPECT_THAT(p.x("numlist(1, 300, L), msort(L, M), M == L, last(M, X)"),
              ElementsAre("300"));
  EXPECT_THAT(p.x("numlist(1, 200, L), foldl(plus, L, 0, X)"),
              ElementsAre("20100"));
}
