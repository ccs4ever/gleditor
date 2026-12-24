/**
 * @file function_value_test.cpp
 * @brief A function of one language called by another
 *        (design/vortex-module-abi-extensions.md §9.3): from and to every
 *        language that has them, back into code that is still waiting, and
 *        nothing of it left when the run has ended.
 */
#include <gtest/gtest.h>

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
       "error: give the name of an import"},
  };
  expectAll(kCases);
}

} // namespace
} // namespace zigzag::vortex::mesh
