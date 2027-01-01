/**
 * @file function_value_test.cpp
 * @brief A function of one language called by another
 *        (design/vortex-module-abi-extensions.md §9.3): from and to every
 *        language that has them, back into code that is still waiting, and
 *        nothing of it left when the run has ended.
 */
#include <gtest/gtest.h>

#include <format>
#include <string>
#include <string_view>

#include "../support/module_jobs.hpp"

namespace zigzag::vortex::mesh {
namespace {

class FunctionValueTest : public ModuleJobs {
protected:
  void SetUp() override {
    ModuleJobs::SetUp();
    // One module in each language that calls the function it is given.
    add("big.vlace",
        "map f xs = case xs of [] => [] ; (h : t) => f h : map f t ;\n"
        "keep p xs = case xs of [] => [] ;\n"
        "  (h : t) => if p h then h : keep p t else keep p t ;\n"
        "fold f z xs = case xs of [] => z ; (h : t) => f h (fold f z t) ;\n"
        "twice f x = f (f x) + 0;\n"
        "adder n = fn x => x + n;\n");
    add("path.vql", "def twice($f, $x) := $f($f($x));");
    add("icon.icn", "procedure ap(f, x) f(x) end\n"
                    "procedure each(f, n) f(1 to n) end\n0\n");
    add("logic.pl", "app(F, X, Y) :- call(F, X, Y).\n"
                    "maps(F, L, M) :- maplist(F, L, M).\n");
    // And functions to give them.
    add("plus.vql", "def pure add($a: Int, $b: Int): Int := $a + $b;");
    add("up.icn", "procedure inc(n) n + 1 end\nprocedure upto(n) 1 to n end\n"
                  "0\n");
    for (const auto *name : {"big", "path", "icon", "logic", "plus", "up"})
      ASSERT_NO_FATAL_FAILURE(file(std::string{"lib:"} + name));
  }
};

constexpr std::string_view kDoubled = ".(2, .(4, .(6, [])))";

TEST_F(FunctionValueTest, VlaceMapsAProcedureOfEveryLanguage) {
  constexpr Case kCases[]{
      {Frontend::Vquery,
       "import \"lib:big\" (map \"(Int -> Int) [Int] -> [Int]\"); "
       "import \"lib:up\" (upto \"Int -> [Int]\"); "
       "map(\\($x) $x + $x, upto(3))",
       kDoubled},
      {Frontend::Vquery,
       "import \"lib:big\" (twice); "
       "def double($x: Int): Int := $x + $x; twice(double, 5)",
       "20"},
      {Frontend::Vicon,
       "import \"lib:big\" (map \"(Int -> Int) [Int] -> [Int]\")\n"
       "import \"lib:up\" (upto \"Int -> [Int]\")\n"
       "procedure double(x) x + x end\nmap(double, upto(3))\n",
       kDoubled},
      {Frontend::Vprolog,
       ":- import(\"lib:big\", [as(map, map, \"(Int -> Int) [Int] -> "
       "[Int]\")]).\ntimes(A, X, Y) :- Y is X * A.\n"
       "?- map(times(2), [1, 2, 3], Y).\n",
       kDoubled},
      {Frontend::Vprolog,
       ":- import(\"lib:big\", [as(keep, keep, \"(Int -> Bool) [Int] -> "
       "[Int]\")]).\neven(X) :- 0 is X mod 2.\n"
       "?- keep(even, [1, 2, 3, 4], Y).\n",
       ".(2, .(4, []))"},
      {Frontend::Vlace,
       "import \"lib:big\" (map);\nimport \"lib:up\" (inc \"Int -> Int\");\n"
       "map inc [1, 3, 5]\n",
       kDoubled},
      {Frontend::Vpl,
       "import 'lib:big' (map '(Int -> Int) [Int] -> [Int]')\n"
       "import 'lib:up' (inc)\nmap[inc; 1 3 5]\n",
       "2 4 6"},
      {Frontend::Vpl,
       "import 'lib:big' (fold '(Int Int -> Int) Int [Int] -> Int')\n"
       "import 'lib:plus' (add)\nfold[add; 0; 1 2 3]\n",
       "6"},
      {Frontend::Vagent,
       "module app:ask\nimport lib:big (twice \"(Int -> Int) Int -> Int\")\n"
       "import lib:up (inc)\nagent Ask {\n  var got: Int := 0\n"
       "  on Initialize { got := twice(inc, 5) }\n}\n",
       "7"},
  };
  expectAll(kCases);
}

TEST_F(FunctionValueTest, EveryLanguageThatCallsOneCallsAVlaceFunction) {
  constexpr Case kCases[]{
      {Frontend::Vlace,
       "import \"lib:path\" (twice \"(Int -> Int) Int -> Int\");\n"
       "let k = 5 in twice (fn x => x + k) 1\n",
       "11"},
      {Frontend::Vlace,
       "import \"lib:icon\" (each \"(Int -> Int) Int -> Int*\");\n"
       "each (fn x => x * 2) 3\n",
       kDoubled},
      {Frontend::Vlace,
       "import \"lib:logic\" (maps \"(Int -> Int) [Int] _ -> [Int]\");\n"
       "maps (fn x => x * 2) [1, 2, 3] _\n",
       kDoubled},
  };
  expectAll(kCases);
}

// An image runs its procedures in cells of its own, so entering one again
// while it waits is only sound because the inner call puts them back.
TEST_F(FunctionValueTest, ACallbackEntersCodeThatIsStillWaiting) {
  constexpr Case kCases[]{
      {Frontend::Vicon,
       "import \"lib:big\" (twice)\nprocedure double(x) x + x end\n"
       "twice(double, 1 to 3) + 100\n",
       "104 108 112"},
      {Frontend::Vicon,
       "import \"lib:big\" (twice \"(Int -> Int) Int -> Int\")\n"
       "procedure inc(x) x + 1 end\n"
       "procedure more(x) twice(inc, x) + x end\ntwice(more, 1 | 10)\n",
       "10 46"},
      {Frontend::Vprolog,
       ":- import(\"lib:big\", [as(twice, twice, \"(Int -> Int) Int -> "
       "Int\")]).\nfact(0, 1).\nfact(N, F) :- N > 0, M is N - 1, "
       "fact(M, G), F is N * G.\n?- member(X, [2, 3]), twice(fact, X, Y).\n",
       "2 720"},
  };
  expectAll(kCases);
}

TEST_F(FunctionValueTest, ACallTakesEveryAnswerOfACallback) {
  constexpr Case kCases[]{
      {Frontend::Vicon,
       "import \"lib:logic\" (app \"(Int -> Int*) Int _ -> Int*\")\n"
       "procedure up(x) 1 to x end\napp(up, 3, _)\n",
       "1 2 3"},
      {Frontend::Vprolog,
       ":- import(\"lib:icon\", [as(each, each, \"(Int -> Int*) Int -> "
       "Int*\")]).\nboth(X, X).\nboth(X, Y) :- Y is X * 10.\n"
       "?- findall(Z, each(both, 2, Z), Y).\n",
       ".(1, .(10, .(2, .(20, []))))"},
  };
  expectAll(kCases);
}

TEST_F(FunctionValueTest, AnAnswerThatIsOneEndsWithTheRun) {
  constexpr std::string_view kRefused = "error: a function is not a portable";
  constexpr Case kCases[]{
      {Frontend::Vicon, "import \"lib:big\" (adder)\nf := adder(2)\nf(3)\n",
       "5"},
      {Frontend::Vlace, "import \"lib:big\" (adder);\nadder 2 3\n", "5"},
      {Frontend::Vicon, "import \"lib:big\" (adder)\nadder(2)\n", kRefused},
      {Frontend::Vquery, "import \"lib:big\" (adder); adder(2)", kRefused},
      {Frontend::Vprolog, ":- import(\"lib:big\", [adder]).\n?- adder(2, F).\n",
       kRefused},
  };
  expectAll(kCases);
}

TEST_F(FunctionValueTest, ItsTypeIsCheckedWhereItIsPassed) {
  constexpr Case kCases[]{
      {Frontend::Vicon,
       "import \"lib:big\" (twice \"(Int -> Int) Int -> Int\")\n"
       "twice(5, 1)\n",
       "error: argument 1 is not (Int -> Int)"},
      {Frontend::Vpl,
       "import 'lib:big' (map '(Str -> Str) [Str] -> [Str]')\n"
       "import 'lib:plus' (add 'Int Int -> Int')\nmap[add; 'a' 'b']\n",
       "error: add"},
      {Frontend::Vagent,
       "module app:ask\nimport lib:big (twice \"(Int -> Int) Int -> Int\")\n"
       "agent Ask {\n  var got: Int := 0\n"
       "  on Initialize { got := twice(4, 5) }\n}\n",
       "error: expected (Int) -> Int, got Int"},
  };
  expectAll(kCases);
}

TEST_F(FunctionValueTest, VplCallsAFunctionAsItCallsAVerb) {
  add("each.vpl", "⍺⍺¨ ⍵\n");
  add("folded.vpl", "⍺⍺/ ⍵\n");
  add("scanned.vpl", "⍺⍺\\ ⍵\n");
  add("table.vpl", "⍺ ∘.⍺⍺ ⍵\n");
  add("after.vpl", "⍺⍺ ⍵⍵ ⍵\n");
  add("between.vpl", "⍺ ⍺⍺ ⍵\n");
  add("three.vpl", "⍺⍺[1; ⍵; 3]\n");
  add("onward.vpl", "import 'lib:big' (map '(Int -> Int) [Int] -> [Int]')\n"
                    "map[⍺⍺; ⍵]\n");
  for (const auto *name : {"each", "folded", "scanned", "table", "after",
                           "between", "three", "onward"})
    ASSERT_NO_FATAL_FAILURE(file(std::string{"lib:"} + name));
  constexpr Case kCases[]{
      {Frontend::Vquery,
       "import \"lib:each\" (main as each \"(Int -> Int) [Int] -> [Int]\"); "
       "import \"lib:up\" (upto \"Int -> [Int]\"); "
       "each(\\($x) $x + $x, upto(3))",
       kDoubled},
      {Frontend::Vlace,
       "import \"lib:folded\" (main as folded \"(Int Int -> Int) [Int] -> "
       "Int\");\nfolded (fn x y => x * 10 + y) [1, 2, 3]\n",
       "33"},
      {Frontend::Vlace,
       "import \"lib:scanned\" (main as scanned \"(Int Int -> Int) [Int] -> "
       "[Int]\");\nscanned (fn x y => x + y) [1, 2, 3]\n",
       ".(1, .(3, .(6, [])))"},
      {Frontend::Vpl,
       "import 'lib:plus' (add)\n"
       "import 'lib:table' (main as table '(Int Int -> Int) [Int] [Int] -> "
       "[[Int]]')\ntable[add; 1 2; 10 20]\n",
       "11 21 12 22"},
      {Frontend::Vicon,
       "import \"lib:after\" (main as after \"(Int -> Int) (Int -> Int) Int -> "
       "Int\")\nprocedure double(x) x + x end\n"
       "procedure more(x) x + 1 end\nafter(double, more, 5)\n",
       "12"},
      {Frontend::Vprolog,
       ":- import(\"lib:between\", [as(main, between, \"(Int Int -> Int) Int "
       "Int -> Int\")]).\nminus(X, Y, Z) :- Z is X - Y.\n"
       "?- between(minus, 9, 2, Y).\n",
       "7"},
      {Frontend::Vlace,
       "import \"lib:three\" (main as three \"(Int Int Int -> Int) Int -> "
       "Int\");\nthree (fn a b c => a * 100 + b * 10 + c) 2\n",
       "123"},
      {Frontend::Vagent,
       "module app:ask\nimport lib:onward (main as onward \"(Int -> Int) "
       "[Int] -> [Int]\")\nimport lib:up (upto \"Int -> [Int]\")\n"
       "agent Ask {\n  var got: Int := 0\n"
       "  def double(x: Int): Int { x + x }\n"
       "  on Initialize { got := onward(double, upto(3))[2] }\n}\n",
       "4"},
      // The export says what it takes, so a name alone is a function there.
      {Frontend::Vicon,
       "import \"lib:each\" (main as each)\n"
       "procedure double(x) x + x end\neach(double, 4)\n",
       "8"},
  };
  expectAll(kCases);
}

TEST_F(FunctionValueTest, VplIndexesWhatAFunctionAnswers) {
  // The second brackets are no call, so the module still says that its
  // function takes two arguments.
  add("picked.vpl", "⍺⍺[⍵; ⍵][1]\n");
  ASSERT_NO_FATAL_FAILURE(file("lib:picked"));
  constexpr Case kCases[]{
      {Frontend::Vlace,
       "import \"lib:picked\" (main as picked);\n"
       "picked (fn a b => [a, a + b, 9]) 4\n",
       ".(8, [])"},
  };
  expectAll(kCases);
}

TEST_F(FunctionValueTest, VplPassesItsOwnVerbs) {
  constexpr Case kCases[]{
      {Frontend::Vpl,
       "import 'lib:big' (fold '(Int Int -> Int) Int [Int] -> Int')\n"
       "fold[+; 0; 1 2 3]\n",
       "6"},
      {Frontend::Vpl,
       "import 'lib:big' (map '(Int -> Int) [Int] -> [Int]')\n"
       "map[-; 1 2 3]\n",
       "-1 -2 -3"},
      {Frontend::Vpl, "import 'std:list' (fold)\nfold[⌈; 0; 4 9 2]\n", "9"},
      {Frontend::Vpl,
       "import 'lib:big' (map '(Int -> Int) [Int] -> [Int]')\n"
       "map[⌽; 1 2 3]\n",
       "error: is no function of 1 argument"},
      // Brackets after one value call it.
      {Frontend::Vpl,
       "import 'lib:big' (adder 'Int -> (Int -> Int)')\n(adder 2)[5]\n", "7"},
      {Frontend::Vpl,
       "import 'lib:big' (adder 'Int -> (Int -> Int)')\nx ← 4\nx[5]\n",
       "error: holds no function to call"},
      {Frontend::Vpl, "⍺⍺ 3\n", "error: is a function a caller passes"},
  };
  expectAll(kCases);
}

TEST_F(FunctionValueTest, AVlaceFunctionMayAnswerOneOfSeveralArguments) {
  add("host.icn", "procedure use(make) g := make(1)\ng(2, 3) end\n"
                  "procedure run(f) f() + 1 end\n"
                  "procedure seven() 7 end\n"
                  "procedure each(make) (g := make(1)) & g(2) end\n"
                  "procedure inc(x) x + 1 end\nprocedure dbl(x) x * 2 end\n"
                  "procedure both(n) inc | dbl end\n0\n");
  ASSERT_NO_FATAL_FAILURE(file("lib:host"));
  constexpr Case kCases[]{
      {Frontend::Vlace,
       "import \"lib:host\" (use \"(Int -> (Int Int -> Int)) -> Int\");\n"
       "use (fn a b c => a * 100 + b * 10 + c)\n",
       "123"},
      // Or several of them, each a function.
      {Frontend::Vlace,
       "import \"lib:host\" (each \"(Int -> (Int -> Int)*) -> Int*\");\n"
       "each (fn n => [fn x => x + n, fn x => x * 10])\n",
       ".(3, .(20, []))"},
      {Frontend::Vlace,
       "import \"lib:host\" (both \"Int -> (Int -> Int)*\");\n"
       "import \"lib:big\" (map);\nmap (fn f => f 7) (both 1)\n",
       ".(8, .(14, []))"},
      // A function of no arguments.
      {Frontend::Vlace,
       "import \"lib:host\" (run \"(-> Int) -> Int\", seven \"-> Int\");\n"
       "run 41 + run seven\n",
       "50"},
      {Frontend::Vicon,
       "import \"lib:host\" (run \"(-> Int) -> Int\", seven)\nrun(seven)\n",
       "8"},
      {Frontend::Vquery,
       "import \"lib:host\" (run \"(-> Int) -> Int\", seven); run(seven)", "8"},
      {Frontend::Vpl,
       "import 'lib:host' (run '(-> Int) -> Int' seven)\nrun[seven]\n", "8"},
  };
  expectAll(kCases);
}

TEST_F(FunctionValueTest, VprologPassesTruthAsABoolean) {
  add("ask.pl", "yes(F, Y) :- call(F, true, Y).\n"
                "no(F, Y) :- X = false, call(F, X, Y).\n");
  ASSERT_NO_FATAL_FAILURE(file("lib:ask"));
  constexpr Case kCases[]{
      {Frontend::Vlace,
       "import \"lib:ask\" (yes \"(Bool -> Int) -> Int\", "
       "no \"(Bool -> Int) -> Int\");\n"
       "yes (fn b => if b then 10 else 20) + no (fn b => if b then 1 else 2)\n",
       "12"},
  };
  expectAll(kCases);
}

TEST_F(FunctionValueTest, OnlyAVqlNameAloneIsAFunction) {
  constexpr Case kCases[]{
      {Frontend::Vquery,
       "import \"lib:up\" (inc); import \"lib:big\" "
       "(twice \"(Int -> Int) Int -> Int\"); twice(inc, 5)",
       "7"},
      {Frontend::Vquery,
       "import \"lib:up\" (inc); import \"lib:big\" "
       "(twice \"(Int -> Int) Int -> Int\"); twice(/inc, 5)",
       "error: a path functor"},
      {Frontend::Vquery,
       "import \"lib:up\" (inc); import \"lib:big\" "
       "(twice \"(Int -> Int) Int -> Int\"); twice(inc[{ +d.x }], 5)",
       "error: context-relative path"},
  };
  expectAll(kCases);
}

TEST_F(FunctionValueTest, AnAgentsLocalHidesAnImportItPassesOn) {
  EXPECT_EQ(plain(ask(Frontend::Vagent,
                      "module app:ask\nimport lib:up (inc \"Int -> Int\")\n"
                      "import lib:big (twice \"(Int -> Int) Int -> Int\")\n"
                      "agent Ask {\n  var got: Int := 0\n"
                      "  def double(x: Int): Int { x + x }\n"
                      "  on Initialize {\n"
                      "    got := { let inc := double\n"
                      "             twice(inc, 5) }\n  }\n}\n")),
            "20");
}

TEST_F(FunctionValueTest, AnAgentTakesEveryAnswerOfAFunctionAsAList) {
  add("made.icn", "procedure from(n) n to n + 2 end\n"
                  "procedure none(n) fail end\n"
                  "procedure pick(n) if n > 0 then from else none end\n0\n");
  add("count.pl", "count(F, X, N) :- findall(Y, call(F, X, Y), L), "
                  "length(L, N).\n");
  ASSERT_NO_FATAL_FAILURE(file("lib:made"));
  ASSERT_NO_FATAL_FAILURE(file("lib:count"));
  const auto got = [&](const std::string_view body) {
    return plain(
        ask(Frontend::Vagent,
            std::format(
                "module app:ask\nimport lib:made (from \"Int -> Int*\", pick "
                "\"Int -> (Int -> Int*)\")\n"
                "import lib:count (count \"(Int -> Int*) Int -> Int\")\n"
                "import std:list (length \"_* -> Int\")\n"
                "agent Ask {{\n  var got: Int := 0\n"
                "  def all(x: Int): List<Int> {{ from(x) }}\n"
                "  def second(f: (Int) -> List<Int>): Int {{ f(4)[1] }}\n"
                "  on Initialize {{ {} }}\n}}\n",
                body)));
  };
  EXPECT_EQ(got("let f := pick(1)\n    got := f(4)[2]"), "5");
  EXPECT_EQ(got("let f := pick(0)\n    got := length(f(4)) + 10"), "10");
  EXPECT_EQ(got("got := count(pick(1), 4)"), "3");
  // The name of an import is a function either way.
  EXPECT_EQ(got("got := count(from, 4)"), "3");
  EXPECT_EQ(got("got := second(from)"), "4");
  EXPECT_EQ(got("got := second(all)"), "4");
  // One list and several answers are not the same function.
  EXPECT_THAT(got("got := second(pick(1))"),
              testing::HasSubstr("expected (Int) -> [Int], got (Int) -> Int*"));
  EXPECT_THAT(got("got := count(all, 4)"),
              testing::HasSubstr("expected (Int) -> Int*, got (Int) -> [Int]"));
}

TEST_F(FunctionValueTest, AnAgentHoldsPassesAndCallsAFunction) {
  const auto agent = [](const std::string_view imports,
                        const std::string_view defs,
                        const std::string_view body) {
    return std::format("module app:ask\n{}agent Ask {{\n  var got: Int := 0\n"
                       "{}  on Initialize {{ {} }}\n}}\n",
                       imports, defs, body);
  };
  const std::string big = "import lib:big (twice \"(Int -> Int) Int -> Int\", "
                          "adder \"Int -> (Int -> Int)\")\n";
  const std::string up  = "import lib:up (inc \"Int -> Int\")\n";
  const std::string defs =
      "  def double(x: Int): Int { x + x }\n"
      "  def apply(f: (Int) -> Int, x: Int): Int { f(x) }\n"
      "  def both(f: (Int, Int) -> Int): Int { f(1, 2) }\n"
      "  def minus(x: Int, y: Int): Int { x - y }\n"
      "  def pick(first: Int): (Int) -> Int {\n"
      "    if first == 1 then double else inc\n  }\n"
      "  def beyond(x: Int): Int { twice(inc, x) + x }\n"
      "  def base(x: Int): Int { got + x }\n"
      "  def odd(x: Int): Int { if x % 2 == 1 then x else fail }\n"
      "  def plus(f: (Int) -> Int, x: Int): Int { let given := f(x)\n"
      "    given + x }\n"
      "  def down(x: Int): Int { if x == 0 then 1 else plus(down, x - 1) * x "
      "}\n"
      "  def store(x: Int): Int { got := x\n    x }\n";
  const auto got = [&](const std::string_view body) {
    return plain(
        ask(Frontend::Vagent, agent(big + up, defs, std::string{body})));
  };
  EXPECT_EQ(got("let f := double\n    got := f(4)"), "8");
  EXPECT_EQ(got("let f: (Int) -> Int := inc\n    got := f(4)"), "5");
  EXPECT_EQ(got("got := apply(double, 4)"), "8");
  EXPECT_EQ(got("got := apply(inc, 4)"), "5");
  EXPECT_EQ(got("got := both(minus)"), "-1");
  EXPECT_EQ(got("let f := pick(1)\n    let g := pick(0)\n"
                "    got := f(10) + g(10)"),
            "31");
  EXPECT_EQ(got("got := twice(double, 3)"), "12");
  EXPECT_EQ(got("got := twice(adder(10), 3)"), "23");
  EXPECT_EQ(got("got := apply(adder(10), 3)"), "13");
  // A def that calls out with a function may itself be one called back.
  EXPECT_EQ(got("got := twice(beyond, 1)"), "10");
  // It reads what the agent holds.
  EXPECT_EQ(got("got := 5\n    got := twice(base, 1)"), "11");
  // A def that is running is called again through the function it is.
  EXPECT_EQ(got("got := down(3)"), "18");
  EXPECT_EQ(got("got := twice(down, 2)"), "84");
  // One that answers nothing fails the call, which may have another answer.
  EXPECT_EQ(got("let f := odd\n    let other := f(4) else 100\n"
                "    got := f(3) + other"),
            "103");

  EXPECT_THAT(got("got := apply(minus, 1)"),
              testing::HasSubstr("expected (Int) -> Int, got (Int, Int) -> "
                                 "Int"));
  EXPECT_THAT(got("got := double"),
              testing::HasSubstr("expected Int, got (Int) -> Int"));
  EXPECT_THAT(ask(Frontend::Vagent,
                  agent("", "  var held: (Int) -> Int := 0\n", "got := 1")),
              testing::HasSubstr("a function lives only in a local"));
}

TEST_F(FunctionValueTest, AnAgentKeepsWhatAFunctionItPassedChanged) {
  add("tries.pl",
      // It backtracks over the calls, and each is undone.
      "each(F, X) :- member(X, [1, 2, 3]), call(F, X, _), fail.\n"
      "each(_, done).\n"
      ":- signature(ap((int -> int), int, int)).\n"
      "ap(F, X, Y) :- call(F, X, Y).\n");
  ASSERT_NO_FATAL_FAILURE(file("lib:tries"));
  const auto got = [&](const std::string_view body,
                       const std::string_view defs = "") {
    const auto fields = plain(
        ask(Frontend::Vagent,
            std::format(
                "module app:ask\n"
                "import lib:big (twice \"(Int -> Int) Int -> Int\", "
                "map \"(Int -> Int) [Int] -> [Int]\")\n"
                "import lib:tries (each \"(Int -> Int) -> Str\", ap)\n"
                "import lib:up (upto \"Int -> [Int]\")\n"
                "agent Ask {{\n  var got: Int := 0\n  var sum: Int := 10\n"
                "  var said: Str := \"\"\n{}"
                "  def store(x: Int): Int {{ got := x\n    x + 1 }}\n"
                "  def add(x: Int): Int {{ sum := sum + x\n    sum }}\n"
                "  def say(x: Int): Int {{ said := said ++ \"!\"\n    x }}\n"
                // Through another def, and through another call out.
                "  def both(x: Int): Int {{ add(x)\n    say(x) }}\n"
                "  def again(x: Int): Int {{ twice(add, x)\n    x }}\n"
                "  def held(f: (Int) -> Int): Int {{ f(1) }}\n"
                "  on Initialize {{ {} }}\n}}\n",
                defs, body)));
    return fields.substr(0, fields.find(" sum="));
  };
  EXPECT_EQ(got("twice(store, 1)"), "2");
  // Each call sees what the one before it left: 11, then 22.
  EXPECT_EQ(got("twice(add, 1)\n    got := sum"), "22");
  EXPECT_EQ(got("got := twice(add, 1)"), "22");
  // The agent's own changes before and after the call hold too.
  EXPECT_EQ(got("sum := 100\n    twice(add, 1)\n    sum := sum + 1\n"
                "    twice(add, 0)\n    got := sum"),
            "406");
  EXPECT_EQ(got("each(add)\n    got := sum"), "16");
  // All of a list is worked out, though the callee gives a lazy one.
  EXPECT_EQ(got("let xs := map(add, upto(3))\n    got := sum * 100 + xs[1]"),
            "1611");
  EXPECT_EQ(got("ap(both, 5)\n    if said == \"!\" then got := sum"), "15");
  EXPECT_EQ(got("twice(again, 1)\n    got := sum"), "46");
  // One held in a name.
  EXPECT_EQ(got("let f := add\n    f(1)\n    f(2)\n    got := sum"), "13");
  EXPECT_EQ(got("held(add)\n    got := sum"), "11");
  EXPECT_EQ(got("over(add, 1)\n    got := sum",
                "  def over(f: (Int) -> Int, x: Int): Int { f(f(x)) }\n"),
            "22");
  // In a condition nothing is kept.
  EXPECT_EQ(got("let f := add\n    if f(1) == 11 then got := sum"), "10");
  EXPECT_EQ(got("let f := add\n    if f(1) == 11 then got := 5\n"
                "    f(2)\n    got := sum"),
            "12");
  EXPECT_THAT(got("if twice(add, 1) == 22 then got := 5"),
              testing::HasSubstr("'add' changes what the agent holds, which a "
                                 "condition or an answer does not"));
  EXPECT_THAT(got("held(grow)", "  var cells: List<Cell> := []\n"
                                "  def grow(x: Int): Int { cells := []\n"
                                "    x }\n"),
              testing::HasSubstr("'grow' makes cells or changes a list"));
}

TEST_F(FunctionValueTest, TheCodeOfALargeModuleIsNoPartOfWhatAnAgentMakes) {
  // Its code alone is far more text than an agent's turn may make.
  std::string source;
  for (int i = 0; i < 40; ++i)
    source += std::format(
        ":- signature(large{0}(int, int)).\n"
        "large{0}(X, Y) :- X > {0}, member(Z, [X, {0}]), Y is Z * 2 + {0}.\n"
        "large{0}(X, {0}) :- X =< {0}.\n",
        i);
  add("large.pl", source);
  ASSERT_NO_FATAL_FAILURE(file("lib:large"));
  const auto got = [&](const std::string_view body) {
    return plain(ask(
        Frontend::Vagent,
        std::format("module app:ask\nimport lib:large (large1, large39)\n"
                    "agent Ask {{\n  var got: Int := 0\n"
                    "  var said: Str := \"0123456789abcdef\"\n"
                    "  def longer(): Int {{ said := said ++ said\n    1 }}\n"
                    "  on Initialize {{ {} }}\n}}\n",
                    body)));
  };
  EXPECT_THAT(got("got := large1(5) + large39(5)"), testing::StartsWith("50 "));
  // What it makes itself still counts.
  std::string much;
  for (int i = 0; i < 12; ++i) much += "longer()\n    ";
  EXPECT_THAT(got(much + "got := large1(5)"),
              testing::HasSubstr("a VAgent turn failed"));
}

TEST_F(FunctionValueTest, WhatASkillChangesStopsADefFromBeingPassed) {
  const auto got = [&](const std::string_view skill,
                       const std::string_view body) {
    return plain(
        ask(Frontend::Vagent,
            std::format("module app:ask\n"
                        "import lib:big (twice \"(Int -> Int) Int -> Int\")\n"
                        "capacity Scale {{ def adjust(value: Int): Int }}\n"
                        "skill Used implements Scale {{\n"
                        "  var seen: Int := 0\n"
                        "  def adjust(value: Int): Int {{ {} }}\n}}\n"
                        "agent Ask {{\n  uses Scale\n  install Used()\n"
                        "  var got: Int := 0\n"
                        "  def near(x: Int): Int {{ adjust(x) }}\n"
                        "  def named(x: Int): Int {{ Scale.adjust(x) }}\n"
                        "  on Initialize {{ {} }}\n}}\n",
                        skill, body)));
  };
  constexpr std::string_view kChanges = "seen := value\n    value * 2";
  for (const std::string_view def : {"near", "named"}) {
    EXPECT_THAT(got(kChanges, std::format("got := twice({}, 3)", def)),
                testing::HasSubstr(std::format("'{}' makes cells", def)));
    EXPECT_THAT(got(kChanges, std::format("if {}(3) == 6 then got := 5", def)),
                testing::HasSubstr("called method is not transitively pure"));
    // The checker lets through one that only answers. No turn calls such a
    // method yet, passed on or not, so its value is not compared.
    EXPECT_THAT(got("value * 2", std::format("got := twice({}, 3)", def)),
                testing::Not(testing::HasSubstr("makes cells")));
  }
}

TEST_F(FunctionValueTest, AnAgentsConditionCallsAFunctionAndUndoesIt) {
  add("count.icn", "procedure bump(n) n + 1 end\n"
                   "procedure from(n) n to n + 2 end\n0\n");
  ASSERT_NO_FATAL_FAILURE(file("lib:count"));
  const auto got = [&](const std::string_view body) {
    return plain(ask(
        Frontend::Vagent,
        std::format("module app:ask\nimport lib:count (bump \"Int -> Int\", "
                    "from \"Int -> Int*\")\n"
                    "agent Ask {{\n  var got: Int := 0\n"
                    "  def double(x: Int): Int {{ x + x }}\n"
                    "  def next(x: Int): Int {{ bump(x) }}\n"
                    "  def odd(x: Int): Int {{ if x % 2 == 1 then x else fail "
                    "}}\n"
                    "  def store(x: Int): Int {{ got := x\n    x }}\n"
                    "  def over(f: (Int) -> Int, x: Int): Int {{\n"
                    "    if f(x) > 5 then 1 else 2\n  }}\n"
                    "  on Initialize {{ {} }}\n}}\n",
                    body)));
  };
  // A held def and a held import.
  EXPECT_EQ(got("got := over(double, 3) * 10 + over(bump, 3)"), "12");
  EXPECT_EQ(got("let f := bump\n    if f(3) == 4 then got := 7"), "7");
  // One that answers nothing fails the condition.
  EXPECT_EQ(got("let f := odd\n    got := if f(4) > 0 then 1 else 2"), "2");
  // Every answer of a function that has several.
  EXPECT_EQ(got("let f := from\n    if f(3)[2] == 4 then got := 6"), "6");
  // The agent's own defs, which may call out themselves.
  EXPECT_EQ(got("if double(3) == 6 then got := 5"), "5");
  EXPECT_EQ(got("if next(3) == 4 then got := 5"), "5");
  EXPECT_EQ(got("if double(next(3)) > 7 then got := next(double(1))"), "3");
  EXPECT_EQ(got("got := if odd(4) > 0 then 1 else 2"), "2");
  EXPECT_THAT(got("if store(3) == 3 then got := 5"),
              testing::HasSubstr("called method is not transitively pure"));
}

TEST_F(FunctionValueTest, APredicateDeclaresTheFunctionItAnswers) {
  add("made.pl", ":- signature(adder(int, (int -> int))).\n"
                 "adder(N, plus(N)).\nplus(N, X, Y) :- Y is X + N.\n"
                 ":- signature(over(int, (int -> bool))).\n"
                 "over(N, above(N)).\nabove(N, X) :- X > N.\n"
                 ":- signature(pick(int, many((int -> int)))).\n"
                 "pick(N, plus(N)).\npick(_, twice).\ntwice(X, Y) :- Y is X "
                 "* 2.\n"
                 // It uses the function itself, and passes one on.
                 "use(N, X, Y) :- adder(N, F), call(F, X, Y).\n"
                 ":- import(\"lib:big\", [as(adder, made, \"Int -> (Int -> "
                 "Int)\")]).\n"
                 ":- signature(other(int, (int -> int))).\n"
                 "other(N, F) :- made(N, F).\n"
                 ":- signature(ap((int -> int), int, int)).\n"
                 "ap(F, X, Y) :- call(F, X, Y).\n"
                 ":- signature(five(([] -> int))).\nfive(is_five).\n"
                 "is_five(5).\n"
                 ":- signature(half(int, maybe(int))).\n"
                 "half(X, Y) :- 0 is X mod 2, Y is X // 2.\n");
  ASSERT_NO_FATAL_FAILURE(file("lib:made"));
  constexpr Case kCases[]{
      // No importer writes a type.
      {Frontend::Vquery, "import \"lib:made\" (adder); (adder(2))(5) + 0", "7"},
      {Frontend::Vicon, "import \"lib:made\" (adder)\nf := adder(2)\nf(5)\n",
       "7"},
      {Frontend::Vlace, "import \"lib:made\" (adder);\n(adder 2) 5 + 0\n", "7"},
      {Frontend::Vlace,
       "import \"lib:made\" (adder);\nimport \"lib:big\" (map);\n"
       "map (adder 10) [1, 2]\n",
       ".(11, .(12, []))"},
      {Frontend::Vpl, "import 'lib:made' (adder)\n(adder 2)[5]\n", "7"},
      {Frontend::Vagent,
       "module app:ask\nimport lib:made (adder)\nagent Ask {\n"
       "  var got: Int := 0\n  on Initialize {\n    let f := adder(2)\n"
       "    got := f(5)\n  }\n}\n",
       "7"},
      {Frontend::Vprolog,
       ":- import(\"lib:made\", [adder, use, ap]).\n"
       "sum(Y) :- adder(2, F), call(F, 5, A), use(3, A, B), ap(half, B, Y).\n"
       "half(X, Y) :- Y is X // 2.\n?- sum(Y).\n",
       "5"},
      // The answer may still be passed open.
      {Frontend::Vlace,
       "import \"lib:made\" (adder \"Int _ -> (Int -> Int)\");\n"
       "(adder 2 _) 5 + 0\n",
       "7"},
      // One that says so by holding, one of several, and one passed on.
      {Frontend::Vlace,
       "import \"lib:made\" (over);\nimport \"lib:big\" (keep);\n"
       "keep (over 2) [1, 2, 3, 4]\n",
       ".(3, .(4, []))"},
      {Frontend::Vlace,
       "import \"lib:made\" (pick);\nimport \"lib:big\" (map);\n"
       "map (fn f => f 7) (pick 1)\n",
       ".(8, .(14, []))"},
      {Frontend::Vicon, "import \"lib:made\" (other)\nf := other(2)\nf(5)\n",
       "7"},
      {Frontend::Vquery, "import \"lib:made\" (five); (five())() + 0", "5"},
      {Frontend::Vagent,
       "module app:ask\nimport lib:made (half)\nagent Ask {\n"
       "  var got: Int := 0\n  on Initialize {\n"
       "    got := half(3) else 9\n  }\n}\n",
       "9"},
      // A name alone is a function where the predicate says it takes one.
      {Frontend::Vicon,
       "import \"lib:made\" (ap)\nprocedure dbl(x) x + x end\nap(dbl, 4)\n",
       "8"},
      // An import may be typed with terms too.
      {Frontend::Vprolog,
       ":- import(\"lib:big\", [as(map, map((int -> int), [int], [int]))]).\n"
       "times(A, X, Y) :- Y is X * A.\n?- map(times(2), [1, 2, 3], Y).\n",
       kDoubled},
      // What a declaration refuses.
      {Frontend::Vprolog,
       ":- signature(f(integer, int)).\nf(1, 2).\n?- f(1, "
       "Y).\n",
       "error: is no type"},
      {Frontend::Vprolog, ":- signature(f(int, int)).\ng(1, 2).\n?- g(1, Y).\n",
       "error: the program has no clause of f/2"},
      {Frontend::Vprolog,
       ":- signature(f(int, (int -> (int -> int)))).\nf(1, g).\n"
       "?- f(1, Y).\n",
       "error: declare the predicate that answers that one"},
      {Frontend::Vprolog, ":- signature(f()).\nf(1).\n?- f(Y).\n",
       "error: f() has no type"},
      {Frontend::Vprolog,
       ":- import(\"lib:big\", [as(map, local())]).\n?- local(Y).\n",
       "error: local() has no type"},
      // The goal that a declaration stands on, written out.
      {Frontend::Vprolog, "f(X, X).\n?- '$function'(f, -1, 1, F).\n",
       "error: a function takes 0 to 255 arguments, not -1"},
      {Frontend::Vprolog, "f(X, X).\n?- '$function'(f, 4000000000000, 0, F).\n",
       "error: a function takes 0 to 255 arguments, not 4000000000000"},
  };
  expectAll(kCases);
}

TEST_F(FunctionValueTest, VplWritesAFunctionInBraces) {
  constexpr Case kCases[]{
      {Frontend::Vpl, "{⍵ + 1}[4]\n", "5"},
      {Frontend::Vpl, "{⍵ + 1} 4\n", "5"},
      {Frontend::Vpl, "10 {⍺ - ⍵} 4\n", "6"},
      {Frontend::Vpl, "f ← {⍵ × ⍵}\nf[7]\n", "49"},
      // What a name holds goes with it, a value, a vector or a matrix.
      {Frontend::Vpl, "n ← 5\nf ← {⍵ + n}\nn ← 100\nf[1]\n", "6"},
      {Frontend::Vpl, "v ← 1 2 3\nf ← {⍵ × v}\nf[10]\n", "10 20 30"},
      {Frontend::Vpl, "m ← 1 2 ∘.× 3 4\nf ← {⍵ + ⍴ m}\nf[1]\n", "3 3"},
      // A vector as an argument, a result of several values.
      {Frontend::Vpl, "{+/ ⍵} 1 2 3\n", "6"},
      {Frontend::Vpl, "{⍵ × 2} 1 2 3\n", "2 4 6"},
      {Frontend::Vpl, "1 2 3 {⍺ × ⍵} 4 5 6\n", "4 10 18"},
      {Frontend::Vpl, "{⍵ , (⍵ + 1)} 4\n", "4 5"},
      {Frontend::Vpl, "{+/ (⍵ + 1) 2 3} 4\n", "10"},
      {Frontend::Vpl, "{+\\ ⍵ 2 3} 4\n", "4 6 9"},
      {Frontend::Vpl, "{⍵[2]} 7 8 9\n", "9"},
      {Frontend::Vpl, "v ← 7 8 9\nv[2]\n", "9"},
      // One answer is a single value, and a matrix one too.
      {Frontend::Vpl, "({+/ ⍵} 1 2 3) + 1 2 3\n", "7 8 9"},
      {Frontend::Vpl, "⍴ {⍵ ∘.× ⍵} 1 2 3\n", "3 3"},
      {Frontend::Vpl, "f ← {+/ ⍵}\ng ← {(f[⍵]) + f[⍵]}\ng[1 2 3]\n", "12"},
      // Under the adverbs, as an operand of ∘. and in each other.
      {Frontend::Vpl, "{⍵ × ⍵}¨ 1 2 3\n", "1 4 9"},
      {Frontend::Vpl, "{⍺ + ⍵ × 2}/ 1 2 3\n", "17"},
      {Frontend::Vpl, "{⍺ × ⍵}\\ 1 2 3\n", "1 2 6"},
      {Frontend::Vpl, "⍴ 1 2 ∘.{⍺ × ⍵} 3 4 5\n", "2 3"},
      {Frontend::Vpl, "{+/ {⍵ × 2}¨ ⍵} 1 2 3\n", "12"},
      {Frontend::Vpl, "n ← 3\n{{⍵ + n} ⍵ × 10} 2\n", "23"},
      {Frontend::Vpl, "2 {⍵ {⍵ {⍺ - ⍵} ⍺} ⍺} 3\n", "-1"},
      // A function is one thing, not the text of its name.
      {Frontend::Vpl, "f ← {⍵ + 1}\n≢ f\n", "1"},
      // The verbs as functions work as the verbs do.
      {Frontend::Vpl,
       "import 'lib:big' (fold '(Int Int -> Int) Int [Int] -> Int')\n"
       "fold[|; 7; ¯3 5]\n",
       "-1"},
      // Passed on, with the arguments the callee gives it.
      {Frontend::Vpl,
       "import 'lib:big' (map '(Int -> Int) [Int] -> [Int]')\nn ← 4\n"
       "map[{⍵ + n}; 1 2 3]\n",
       "5 6 7"},
      {Frontend::Vpl,
       "import 'lib:big' (fold '(Int Int -> Int) Int [Int] -> Int')\n"
       "fold[{⍺ + ⍵}; 0; 1 2 3]\n",
       "6"},
      {Frontend::Vpl,
       "import 'lib:big' (fold '(Int Int -> Int) Int [Int] -> Int')\n"
       "fold[{⍵ + 1}; 0; 1 2 3]\n",
       "3"},
      {Frontend::Vpl, "import 'lib:up' (inc 'Int -> Int')\n{inc (inc ⍵)} 3\n",
       "5"},
      // Braces with a rule in them are still a shape.
      {Frontend::Vpl, "{⍵ + 1}\n", "error: function"},
      {Frontend::Vpl, "{⍺ + ⍵} 3\n", "error: reads ⍺ takes two arguments"},
      {Frontend::Vpl, "{y ← ⍵} 3\n", "error: gives no name a value"},
      {Frontend::Vpl, "{⍵ + y} 3\n", "error: unbound VPL identifier 'y'"},
      {Frontend::Vpl, "f ← {f[⍵]}\nf[1]\n",
       "error: unbound VPL identifier 'f'"},
      {Frontend::Vpl, "{⍴ ⍵} (1 2 ∘.× 3 4 5)\n", "2"},
      {Frontend::Vpl, "{} 3\n", "error: "},
      {Frontend::Vpl, "{⍵ + 1 3\n", "error: "},
  };
  expectAll(kCases);
}

TEST_F(FunctionValueTest, AVplModuleAnswersAFunctionOfItsOwn) {
  add("made.vpl", "import 'lib:up' (inc 'Int -> Int')\nn ← ⍵ × 2\n"
                  "{⍺ + (inc n) × ⍵}\n");
  ASSERT_NO_FATAL_FAILURE(file("lib:made"));
  constexpr Case kCases[]{
      {Frontend::Vquery,
       "import \"lib:made\" (main \"Int -> (Int Int -> Int)\"); "
       "(main(2))(1, 10) + 0",
       "51"},
      {Frontend::Vlace,
       "import \"lib:made\" (main \"Int -> (Int Int -> Int)\");\n"
       "(main 2) 1 10 + 0\n",
       "51"},
      {Frontend::Vpl,
       "import 'lib:made' (main 'Int -> (Int Int -> Int)')\n"
       "(main 2)[1; 10]\n",
       "51"},
  };
  expectAll(kCases);
}

} // namespace
} // namespace zigzag::vortex::mesh
