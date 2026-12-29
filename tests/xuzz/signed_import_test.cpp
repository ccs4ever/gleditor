/**
 * @file signed_import_test.cpp
 * @brief Calls between the six languages under a signature
 *        (design/vortex-module-abi-extensions.md §9.3): every type there and
 *        back in every pair, a rename, one answer of several, all of them, and
 *        a value of the wrong type named by its argument.
 */
#include <gtest/gtest.h>

#include <algorithm>
#include <format>
#include <string>
#include <string_view>

#include "../support/module_jobs.hpp"

namespace zigzag::vortex::mesh {
namespace {

constexpr Frontend kLanguages[]{Frontend::Vquery,  Frontend::Vicon,
                                Frontend::Vlace,   Frontend::Vpl,
                                Frontend::Vprolog, Frontend::Vagent};

/// How an agent declares a variable for a value of @p type; for a list, a
/// tuple or a constructor, which it can only pass on, a count of its parts.
std::string agentVariable(const std::string_view type) {
  if (type == "Float") return "Float := 0.0";
  if (type == "Str") return "Str := \"unset\"";
  return "Int := 9";
}
bool isScalar(const std::string_view type) {
  return type == "Int" || type == "Float" || type == "Str";
}

/// A program in each language that passes `value`, which lib:values exports,
/// to `same` of lib:@p module under @p signature, and answers what comes back.
std::string echoIn(const Frontend language, const std::string_view module,
                   const std::string_view value, const std::string_view type) {
  const bool predicate = module == "logic";
  // A VPL module's one export is its result.
  const auto name =
      module == "view" ? std::string{"main as same"} : std::string{"same"};
  const auto signature = predicate ? std::format("{0} _ -> {0}", type)
                                   : std::format("{0} -> {0}", type);
  const auto rest      = predicate ? ", _" : "";
  switch (language) {
  case Frontend::Vquery:
    return std::format(
        "import \"lib:values\" ({0} \"{1}\"); import \"lib:{2}\" "
        "({3} \"{4}\"); same({0}(){5})",
        value, type, module, name, signature, rest);
  case Frontend::Vicon:
    return std::format(
        "import \"lib:values\" ({0} \"{1}\")\nimport \"lib:{2}\" "
        "({3} \"{4}\")\nsame({0}(){5})\n",
        value, type, module, name, signature, rest);
  case Frontend::Vlace:
    return std::format("import \"lib:values\" ({0});\nimport \"lib:{2}\" "
                       "({3} \"{4}\");\nsame {0}{5}\n",
                       value, type, module, name, signature,
                       predicate ? " _" : "");
  case Frontend::Vpl:
    return std::format("import 'lib:values' ({0} '{1}')\nimport 'lib:{2}' ({3} "
                       "'{4}')\n{5}\n",
                       value, type, module, name, signature,
                       predicate ? std::format("same[{};_]", value)
                                 : std::format("same {}", value));
  case Frontend::Vprolog:
    return std::format(":- import(\"lib:values\", [as({0}, {0}, \"{1}\")]).\n"
                       ":- import(\"lib:{2}\", [as({3}, same, \"{4}\")]).\n"
                       "?- {0}(X), same(X, Y).\n",
                       value, type, module, module == "view" ? "main" : "same",
                       signature);
  case Frontend::Vagent:
    return std::format("module app:echo\nimport lib:values ({0} \"{1}\")\n"
                       "import lib:{2} ({3} \"{4}\")\nimport std:term (arity)\n"
                       "agent Echo {{\n  var got: {6}\n"
                       "  on Initialize {{ got := {7}(same({0}(){5})) }}\n}}\n",
                       value, type, module, name, signature, rest,
                       agentVariable(type), isScalar(type) ? "" : "arity");
  case Frontend::Vortex:
    break;
  }
  return {};
}

class SignedImportTest : public ModuleJobs {
protected:
  void SetUp() override {
    ModuleJobs::SetUp();
    add("values.vlace",
        "data Tree = Leaf | Node Tree Int;\nanint = 7;\nafloat = 0.5;\n"
        "yes = 1 < 2;\nno = 2 < 1;\nword = \"abc\";\nblank = \"\";\n"
        "ints = [1, 2, 3];\nempty = [];\nrows = [[1, 2], [3, 4]];\n"
        "pair = (1, \"x\");\nleaf = Leaf;\ntree = Node Leaf 3;\n");
    add("geo.vql", "def same($x) := $x;");
    add("icon.icn", "procedure same(x) x end\n0\n");
    add("fun.vlace", "same x = x;\n");
    add("logic.pl", "same(X, X).\n");
    add("view.vpl", "⍵\n");
  }
  void fileAll() {
    for (const auto *name : {"values", "geo", "icon", "fun", "logic", "view"})
      ASSERT_NO_FATAL_FAILURE(file(std::string{"lib:"} + name));
  }
};

struct Sample {
  std::string_view value;
  std::string_view type;
  std::string_view shown;
};
constexpr Sample kSamples[]{
    {"anint", "Int", "7"},
    {"afloat", "Float", "0.5"},
    {"word", "Str", "abc"},
    {"blank", "Str", ""},
    {"ints", "[Int]", ".(1, .(2, .(3, [])))"},
    {"empty", "[Int]", "[]"},
    {"pair", "(Int, Str)", "Tuple(1, x)"},
    {"leaf", "Tree", "Leaf"},
    {"tree", "Tree", "Node(Leaf, 3)"},
};

TEST_F(SignedImportTest, EveryTypeGoesThereAndBackInEveryPair) {
  ASSERT_NO_FATAL_FAILURE(fileAll());
  for (const auto language : kLanguages)
    for (const auto *module : {"geo", "icon", "fun", "logic", "view"})
      for (const auto &sample : kSamples) {
        const auto got = plain(
            ask(language, echoIn(language, module, sample.value, sample.type)));
        // A list is an array to VPL, which answers its elements.
        const auto want =
            language == Frontend::Vpl && sample.value == "ints"
                ? std::string_view{"1 2 3"}
            : language == Frontend::Vpl && sample.value == "empty"
                ? std::string_view{""}
            : language == Frontend::Vagent && !isScalar(sample.type)
                ? std::string_view{sample.shown.contains('(') ? "2" : "0"}
                : sample.shown;
        EXPECT_EQ(got, want) << static_cast<int>(language) << " asks " << module
                             << " for " << sample.value;
      }
}

TEST_F(SignedImportTest, AViewsListIsOneAnswerOfAnyType) {
  ASSERT_NO_FATAL_FAILURE(fileAll());
  // One answer of any type is the view's one list, so an empty list is one
  // answer, []; every answer is its cells, and an empty list has none.
  const auto call = [&](const Frontend language, const std::string_view value,
                        const std::string_view answer) {
    const auto signature = std::format("[Int] -> {}", answer);
    switch (language) {
    case Frontend::Vlace:
      return plain(ModuleJobs::ask(
          language, std::format("import \"lib:values\" ({0});\n"
                                "import \"lib:view\" (main as same \"{1}\");"
                                "\nsame {0}\n",
                                value, signature)));
    case Frontend::Vprolog:
      return plain(ModuleJobs::ask(
          language,
          std::format(":- import(\"lib:values\", [as({0}, {0}, \"[Int]\")]).\n"
                      ":- import(\"lib:view\", [as(main, same, \"{1}\")]).\n"
                      "?- {0}(X), same(X, Y).\n",
                      value, signature)));
    default:
      return plain(ModuleJobs::ask(
          language, std::format("import \"lib:values\" ({0} \"[Int]\"); "
                                "import \"lib:view\" (main as same \"{1}\"); "
                                "same({0}())",
                                value, signature)));
    }
  };
  for (const auto language :
       {Frontend::Vquery, Frontend::Vlace, Frontend::Vprolog}) {
    EXPECT_EQ(call(language, "empty", "_"), "[]") << static_cast<int>(language);
    EXPECT_EQ(call(language, "ints", "_"), ".(1, .(2, .(3, [])))")
        << static_cast<int>(language);
  }
  EXPECT_EQ(call(Frontend::Vquery, "empty", "[Int]"), "[]");
  EXPECT_EQ(call(Frontend::Vquery, "empty", "_*"), "");
  EXPECT_EQ(call(Frontend::Vquery, "ints", "_*"), "1 2 3");
}

class CallShapeTest : public SignedImportTest {
protected:
  void SetUp() override {
    SignedImportTest::SetUp();
    add("math.vql", "def pure add($a: Int, $b: Int): Int := $a + $b; "
                    "def howmany($xs) := count($xs); "
                    "def pure joined($a: Int, $b: Int): Int := $a + $a + $b;");
    add("gen.icn", "procedure upto(n) 1 to n end\n"
                   "procedure odd_of(n) if n % 2 = 1 then n end\n0\n");
    add("lists.vlace",
        "foldr f z xs = case xs of [] => z ; (h : t) => f h (foldr f z t) ;\n"
        "total xs = foldr (fn a b => a + b) 0 xs;\n"
        "upto n = if n < 1 then [] else upto_from 1 n;\n"
        "upto_from i n = if n < i then [] else i : upto_from (i + 1) n;\n"
        "rows n = [[1, 2], [3, n]];\nragged n = [[1], [2, n]];\n"
        "inc x = x + 1;\npair n = (n, \"x\");\nbig n = n > 10;\n"
        "nats n = n : nats (n + 1);\npick c a b = if c == 0 then a else b;\n");
    add("facts.pl",
        "up(X, Y) :- Y is X + 1.\nthree(X, Y, Z) :- Y is X + Z.\n"
        "even(X) :- 0 is X mod 2.\nsplit(X, A, B) :- A is X - 1, B is X + 1.\n"
        "open(X, f(X, Z)).\n");
    add("sales.vpl", "1 2 ∘.× 10 20 30\n");
    add("scale.vpl", "⍺ × ⍵\n");
    add("second.vpl", "⍵[2]\n");
    for (const auto *name :
         {"math", "gen", "lists", "facts", "sales", "scale", "second"})
      ASSERT_NO_FATAL_FAILURE(file(std::string{"lib:"} + name));
  }
};

TEST_F(CallShapeTest, TwoExportsUnderOneNameAreRefused) {
  constexpr Case kCases[]{
      {Frontend::Vlace,
       "import \"lib:lists\" (total as x, missing as x);\nx [1, 2]\n",
       "error: calls both total and missing x"},
      {Frontend::Vlace,
       "import \"lib:lists\" (total as x, total as y);\nx [1, 2] + y [3]\n",
       "6"},
  };
  expectAll(kCases);
}

TEST_F(CallShapeTest, AListIsOneOfSeveralValuesOrHoldsThem) {
  const std::string_view kHead =
      ":- import(\"lib:math\", [as(howmany, howmany, \"[Int]* -> Int\")]).\n";
  struct {
    std::string_view argument;
    std::string_view answers;
  } const cases[]{
      {"[1, 2, 3]", "1"},
      {"[[1, 2], [3]]", "2"},
      {"[]", "1"},
      {"[a]", "error: argument 1 is not [Int]"},
      // A pair has two fields, so this is no list.
      {"'.'([1], [], [2])", "error: argument 1 is not [Int]"},
      {"[[1], [b]]", "error: argument 1 is not [Int]"},
      {"7", "error: argument 1 is not [Int]"},
  };
  for (const auto &each : cases) {
    const auto got =
        plain(ask(Frontend::Vprolog,
                  std::format("{}?- howmany({}, N).\n", kHead, each.argument)));
    if (each.answers.starts_with("error: "))
      EXPECT_THAT(got, testing::HasSubstr(std::string{each.answers.substr(7)}))
          << each.argument;
    else
      EXPECT_EQ(got, each.answers) << each.argument;
  }
}

TEST_F(CallShapeTest, AnImportMayRenameAndNarrow) {
  constexpr Case kCases[]{
      {Frontend::Vquery,
       "import \"lib:math\" (add as plus \"Int Int -> Int\"); plus(40, 2)",
       "42"},
      {Frontend::Vicon, "import \"lib:math\" (add as plus)\nplus(40 | 41, 2)\n",
       "42 43"},
      {Frontend::Vlace,
       "import \"lib:math\" (add as plus \"Int Int -> Int\", joined \"Int Int "
       "-> "
       "Int\");\nplus (joined 10 20) 2\n",
       "42"},
      {Frontend::Vpl,
       "import 'lib:math' (add as plus 'Int Int -> Int')\n40 plus 2\n", "42"},
      {Frontend::Vprolog,
       ":- import(\"lib:math\", [as(add, plus)]).\n?- plus(40, 2, Y).\n", "42"},
      {Frontend::Vagent,
       "module app:ask\nimport lib:math (add as plus)\nagent Ask {\n  var got: "
       "Int := 0\n  on Initialize { got := plus(40, 2) }\n}\n",
       "42"},
      {Frontend::Vquery,
       "import \"lib:math\" (add \"Str Int -> Int\"); add(1, 2)",
       "error: argument 1 is Int, not Str"},
      {Frontend::Vicon,
       "import \"lib:lists\" (inc \"Int -> Int\")\ninc(\"a\")\n",
       "error: argument 1 is not Int"},
      {Frontend::Vlace,
       "import \"lib:facts\" (up as next \"Int _ -> Str\");\nnext 41 _\n",
       "error: its answer is not Str"},
  };
  expectAll(kCases);
}

TEST_F(CallShapeTest, TheSignatureSaysHowManyAnswersACallTakes) {
  constexpr Case kCases[]{
      {Frontend::Vquery, "import \"lib:gen\" (upto \"Int -> Int\"); upto(3)",
       "1"},
      {Frontend::Vquery, "import \"lib:gen\" (upto \"Int -> Int*\"); upto(3)",
       "1 2 3"},
      {Frontend::Vicon, "import \"lib:gen\" (upto \"Int -> Int\")\nupto(3)\n",
       "1"},
      {Frontend::Vlace, "import \"lib:gen\" (upto \"Int -> Int*\");\nupto 3\n",
       ".(1, .(2, .(3, [])))"},
      {Frontend::Vlace,
       "import \"lib:gen\" (odd_of \"Int -> Int?\");\nodd_of 4\n", "[]"},
      {Frontend::Vquery,
       "import \"lib:gen\" (odd_of \"Int -> Int\"); odd_of(4)",
       "error: it answered nothing"},
      {Frontend::Vlace,
       "import \"lib:math\" (howmany \"Int* -> Int\");\nhowmany [5, 6]\n", "2"},
      {Frontend::Vlace,
       "import \"lib:math\" (howmany \"[Int] -> Int\");\nhowmany [5, 6]\n",
       "1"},
      {Frontend::Vprolog,
       ":- import(\"lib:gen\", [as(upto, upto, \"Int -> [Int]\")]).\n?- "
       "upto(3, Y).\n",
       ".(1, .(2, .(3, [])))"},
  };
  expectAll(kCases);
}

TEST_F(CallShapeTest, VplCallsWithAnyNumberOfArgumentsAndItsAdverbs) {
  constexpr Case kCases[]{
      {Frontend::Vpl, "import 'lib:facts' (three)\nthree[1;_;3]\n", "4"},
      {Frontend::Vpl, "import 'lib:math' (add)\nadd[40;2]\n", "42"},
      {Frontend::Vpl, "import 'lib:lists' (inc 'Int -> Int')\ninc¨ 1 2 3\n",
       "2 3 4"},
      {Frontend::Vpl, "import 'lib:math' (add)\nadd/ 1 2 3 4\n", "10"},
      {Frontend::Vpl, "import 'lib:math' (add)\nadd\\ 1 2 3 4\n", "1 3 6 10"},
      {Frontend::Vpl, "import 'lib:math' (joined)\njoined/ 1 2 3\n", "9"},
      {Frontend::Vpl, "import 'lib:math' (add)\n1 2 ∘.add 10 20\n",
       "11 21 12 22"},
      {Frontend::Vpl, "import 'lib:gen' (upto)\n3 ↑ upto 1000000000\n",
       "1 2 3"},
      {Frontend::Vpl, "import 'lib:lists' (rows 'Int -> [[Int]]')\n⍉ rows 4\n",
       "1 3 2 4"},
      {Frontend::Vpl,
       "import 'lib:lists' (ragged 'Int -> [[Int]]')\nragged 4\n",
       "error: rows of different lengths"},
      {Frontend::Vpl, "import 'lib:math' (howmany)\nhowmany ⊂ 1 2 3\n", "1"},
      {Frontend::Vpl, "import 'lib:sales' (main '[[Int]]')\n⍉ main\n",
       "10 20 20 40 30 60"},
      {Frontend::Vpl, "import 'lib:lists' (pair)\n1 + pair 3\n",
       "error: arithmetic on text"},
      {Frontend::Vpl, "import 'lib:lists' (pair)\npair 3 4\n",
       "Tuple(3, x) Tuple(4, x)"},
      // Each cell of a matrix, which stays one, and the one list a box holds.
      {Frontend::Vpl,
       "import 'lib:lists' (inc 'Int -> Int')\n⍉ inc¨ 1 2 3 ∘.× 10 20\n",
       "11 21 31 21 41 61"},
      {Frontend::Vpl,
       "import 'lib:lists' (inc 'Int -> Int')\ninc¨ ⌽ 1 2 ∘.× 10 20\n",
       "21 41 11 21"},
      {Frontend::Vpl,
       "import 'lib:lists' (total '[Int] -> Int')\ntotal¨ ⊂ 1 2 3\n", "6"},
      {Frontend::Vpl, "import 'lib:lists' (total '[Int] -> Int')\ntotal¨ ⊂ 7\n",
       "7"},
      {Frontend::Vpl, "import 'lib:math' (add)\nadd/ 1 2 ∘.× 10 20\n",
       "error: folds a vector"},
      // A routine that takes one value is not given the first of several.
      {Frontend::Vpl, "import 'std:term' (arity)\narity 1 2 3\n",
       "error: takes one value as argument 1"},
      {Frontend::Vpl, "import 'std:term' (arity)\narity¨ 1 2 3\n", "0 0 0"},
  };
  expectAll(kCases);
}

TEST_F(CallShapeTest, AVplProgramOfItsArgumentsIsAFunction) {
  constexpr Case kCases[]{
      {Frontend::Vquery, "import \"lib:scale\" (main as scale); scale(6, 7)",
       "42"},
      {Frontend::Vlace,
       "import \"lib:scale\" (main as scale \"Int [Int] -> [Int]\");\nscale 2 "
       "[1, 2, 3]\n",
       ".(2, .(4, .(6, [])))"},
      {Frontend::Vpl, "import 'lib:scale' (main as scale)\n6 scale 7\n", "42"},
      {Frontend::Vprolog,
       ":- import(\"lib:second\", [as(main, second, \"[Int] -> Int\")]).\n?- "
       "second([5, 6, 7], Y).\n",
       "7"},
      {Frontend::Vicon, "import \"lib:second\" (main as second)\nsecond(3)\n",
       "error: holds no function to call"},
  };
  expectAll(kCases);
}

TEST_F(CallShapeTest, AVplProgramThatSetsItsArgumentsHasNone) {
  add("set.vpl", "⍵ ← 42\n⍵ + 1\n");
  add("late.vpl", "⍵ ← ⍵ + 1\n⍵ × 2\n");
  add("alias.vpl", "import 'lib:lists' (inc as ⍵ 'Int -> Int')\n⍵ 6\n");
  for (const auto *name : {"set", "late", "alias"})
    ASSERT_NO_FATAL_FAILURE(file(std::string{"lib:"} + name));
  constexpr Case kCases[]{
      {Frontend::Vicon, "import \"lib:set\" (main)\nmain()\n", "43"},
      {Frontend::Vpl, "import 'lib:set' (main)\nmain + 1\n", "44"},
      {Frontend::Vicon, "import \"lib:late\" (main)\nmain(4)\n", "10"},
      {Frontend::Vicon, "import \"lib:alias\" (main)\nmain()\n", "7"},
  };
  expectAll(kCases);
}

TEST_F(CallShapeTest, AViewKeepsItsShapeAsAListOfRows) {
  constexpr Case kCases[]{
      {Frontend::Vlace, "import \"lib:sales\" (main as sales);\nsales\n",
       ".(10, .(20, .(30, .(20, .(40, .(60, []))))))"},
      {Frontend::Vprolog,
       ":- import(\"lib:sales\", [as(main, sales, \"[[Int]]\")]).\n?- "
       "sales(Y).\n",
       ".(.(10, .(20, .(30, []))), .(.(20, .(40, .(60, []))), []))"},
  };
  expectAll(kCases);
}

/// An agent whose one variable takes @p expression.
std::string agentThat(const std::string_view imports,
                      const std::string_view type, const std::string_view start,
                      const std::string_view body) {
  return std::format("module app:ask\n{}\nagent Ask {{\n  var got: {} := {}\n  "
                     "on Initialize {{\n    {}\n  }}\n}}\n",
                     imports, type, start, body);
}

TEST_F(CallShapeTest, AnAgentDefaultsTestsAndTakesSeveralAnswers) {
  struct {
    std::string program;
    std::string_view answers;
  } const cases[]{
      {agentThat("import lib:gen (odd_of)", "Int", "0",
                 "got := odd_of(4) else 9"),
       "9"},
      {agentThat("import lib:gen (odd_of)", "Int", "0",
                 "got := odd_of(5) else 9"),
       "5"},
      {agentThat("import lib:gen (odd_of)", "Int", "0",
                 "if odd_of(5) == 5 then got := 1 else got := 2"),
       "1"},
      {agentThat("import lib:gen (odd_of)", "Int", "0",
                 "if odd_of(4) == 4 then got := 1 else got := 2"),
       "2"},
      {agentThat("import lib:facts (even)", "Int", "0",
                 "if even(4) then got := 1 else got := 2"),
       "1"},
      {agentThat("import lib:facts (even)", "Int", "0",
                 "if even(5) then got := 2 else got := 1"),
       "1"},
      {agentThat("import lib:lists (big)", "Int", "0", "got := big(41)"),
       "1"},
      {agentThat("import lib:lists (big)", "Int", "0", "got := big(5)"),
       "0"},
      {agentThat(
           "import lib:facts (split)\nimport std:term (arg \"Int _ -> Int\")",
           "Int", "0", "let both := split(7, _, _)\n    got := arg(1, both)"),
       "8"},
      {agentThat(
           "import lib:gen (upto \"Int -> Int*\")\nimport lib:lists (total)",
           "Int", "0", "let all := upto(4)\n    got := total(all)"),
       "10"},
      // Nothing takes the value, so the default may be of another type.
      {agentThat("import lib:gen (odd_of \"Int -> Int?\")", "Int", "0",
                 "odd_of(4) else \"none\"\n    got := 5"),
       "5"},
      {agentThat("import lib:gen (odd_of \"Int -> Int\")", "Int", "0",
                 "let f := odd_of\n    f(5) else \"none\"\n    got := 6"),
       "6"},
  };
  for (const auto &each : cases)
    EXPECT_EQ(plain(ask(Frontend::Vagent, each.program)), each.answers)
        << each.program;
}

TEST_F(CallShapeTest, AnAgentReadsTheListACallAnswers) {
  const std::string upto = "import lib:gen (upto \"Int -> Int*\")";
  struct {
    std::string program;
    std::string_view answers;
  } const cases[]{
      {agentThat(upto, "Int", "0", "let all := upto(4)\n    got := all[3]"),
       "3"},
      {agentThat(upto, "Int", "0", "for x in upto(4) do got := got + x"), "10"},
      {agentThat("import lib:lists (rows)", "Int", "0",
                 "let all := rows(4)\n    got := all[2][2]"),
       "4"},
      {agentThat("import lib:lists (nats)", "Int", "0",
                 "let all := nats(1)\n    got := all[6]"),
       "6"},
      {agentThat("import lib:lists (pick)", "Str", "\"\"",
                 "got := pick(0, \"a\", \"b\")"),
       "a"},
  };
  for (const auto &each : cases)
    EXPECT_EQ(plain(ask(Frontend::Vagent, each.program)), each.answers)
        << each.program;
}

TEST_F(CallShapeTest, AnAgentKeepsAnAnswerThatIsAListWhole) {
  add("pairs.pl", "pairs(X, [X, X]).\npairs(X, [X]).\n"
                  "one(X, [X, X]).\n");
  ASSERT_NO_FATAL_FAILURE(file("lib:pairs"));
  const std::string length = "import std:list (length \"_* -> Int\")\n";
  struct {
    std::string program;
    std::string_view answers;
  } const cases[]{
      {agentThat(length + "import lib:pairs (one \"Int _ -> [Int]*\")", "Int",
                 "0", "got := length(one(4, _))"),
       "1"},
      {agentThat(length + "import lib:pairs (pairs \"Int _ -> _*\")", "Int",
                 "0", "got := length(pairs(4, _))"),
       "2"},
      {agentThat("import lib:pairs (pairs \"Int _ -> [Int]*\")", "Int", "0",
                 "let all := pairs(4, _)\n    let second := all[2]\n"
                 "    got := second[1]"),
       "4"},
      // The one list of a function, and the rows of one, are answers too.
      {agentThat(length + "import lib:lists (upto \"Int -> [Int]*\")", "Int",
                 "0", "got := length(upto(4))"),
       "1"},
      {agentThat(length + "import lib:lists (rows \"Int -> [Int]*\")", "Int",
                 "0", "got := length(rows(4))"),
       "2"},
      {agentThat(length + "import lib:lists (upto \"Int -> Int*\")", "Int", "0",
                 "got := length(upto(4))"),
       "4"},
  };
  for (const auto &each : cases)
    EXPECT_EQ(plain(ask(Frontend::Vagent, each.program)), each.answers)
        << each.program;
}

TEST_F(CallShapeTest, AnArgumentNothingLooksAtIsNeverComputed) {
  constexpr Case kCases[]{
      {Frontend::Vquery,
       "import \"lib:lists\" (pick \"Int _ _ -> Int\"); "
       "def spin($n) := spin($n + 1); pick(0, 7, lazy(spin(1)))",
       "7"},
      {Frontend::Vicon,
       "import \"lib:lists\" (pick \"Int _ _ -> Int\")\n"
       "pick(0, 7, delay 1 / 0)\n",
       "7"},
      {Frontend::Vicon,
       "import \"lib:lists\" (pick)\npick(1, 7, delay 6 * 7)\n", "42"},
      {Frontend::Vlace, "import \"lib:lists\" (pick);\npick 0 7 (1 / 0)\n",
       "7"},
  };
  expectAll(kCases);
}

TEST_F(CallShapeTest, ASignedGeneratorRunsOnlyAsFarAsItIsRead) {
  constexpr Case kCases[]{
      {Frontend::Vlace,
       "import \"lib:gen\" (upto \"Int -> Int*\");\n"
       "take 3 (upto 1000000000)\n",
       ".(1, .(2, .(3, [])))"},
      {Frontend::Vlace,
       "import \"lib:gen\" (upto \"Int -> Int*\");\n"
       "head (upto 1000000000)\n",
       "1"},
      {Frontend::Vpl, "import 'lib:lists' (nats)\n3 ↑ nats 5\n", "5 6 7"},
      {Frontend::Vpl, "import 'lib:lists' (rows)\n1 ↑ rows 4\n",
       ".(1, .(2, []))"},
  };
  expectAll(kCases);
}

TEST_F(CallShapeTest, ADelayedExpressionCallsAFunctionItsNamesHold) {
  constexpr Case kCases[]{
      {Frontend::Vicon,
       "procedure inc(x) x + 1 end\nf := inc\nd := delay f(3)\nd + 0\n", "4"},
      {Frontend::Vicon,
       "procedure inc(x) x + 1 end\nprocedure twice(f, x) f(f(x)) end\n"
       "d := delay twice(inc, 3)\nd + 0\n",
       "5"},
      // One that writes is found through the procedure that calls it.
      {Frontend::Vicon,
       "procedure loud(x) write(x) end\nprocedure ap(f) f(7) end\n"
       "d := delay ap(loud)\nd\n",
       "error: it calls loud, which does"},
  };
  expectAll(kCases);
}

// The parameter's guard stands while the callee writes its own cells.
TEST_F(CallShapeTest, ADefWithATypedParameterCallsEveryLanguage) {
  constexpr Case kCases[]{
      {Frontend::Vquery,
       "import \"lib:gen\" (upto); def up($a: Int) := upto($a); up(2)", "1 2"},
      {Frontend::Vquery,
       "import \"lib:gen\" (odd_of \"Int -> Int\"); "
       "def odd($a: Int) := odd_of($a); odd(5)",
       "5"},
      {Frontend::Vquery,
       "import \"lib:lists\" (inc); def up($a: Int) := inc($a); up(41)", "42"},
      {Frontend::Vquery,
       "import \"lib:math\" (howmany \"Int* -> Int\"); "
       "def one($a: Int) := howmany($a); one(41)",
       "1"},
      {Frontend::Vquery,
       "import \"lib:facts\" (up); def next($a: Int) := up($a, _); next(41)",
       "42"},
  };
  expectAll(kCases);
}

TEST_F(CallShapeTest, EveryLanguageTakesATermApart) {
  constexpr Case kCases[]{
      {Frontend::Vquery,
       "import \"std:term\" (make, arg); arg(0, make(\"p\", 7))", "7"},
      {Frontend::Vicon,
       "import \"std:term\" (make, arg)\nt := make(\"p\", 7)\narg(0, t)\n",
       "7"},
      {Frontend::Vlace,
       "import \"std:term\" (args \"_ -> _*\");\ndata P = P Int Int;\n"
       "args (P 1 2)\n",
       ".(1, .(2, []))"},
      {Frontend::Vpl,
       "import 'std:term' (name)\nimport 'lib:lists' (pair)\nname pair 3\n",
       "Tuple"},
      {Frontend::Vprolog,
       ":- import(\"std:term\", [arity]).\n?- arity(f(a, b, c), Y).\n", "3"},
  };
  expectAll(kCases);
}

TEST_F(CallShapeTest, VlaceHoldsAVariableItCanOnlyPassOn) {
  constexpr Case kCases[]{
      {Frontend::Vlace,
       "import \"lib:facts\" (open \"Int _ -> _\");\n"
       "import \"std:term\" (name);\nname (open 1 _)\n",
       "f"},
      {Frontend::Vlace,
       "import \"lib:facts\" (open \"Int _ -> _\");\n"
       "import \"std:term\" (arity);\narity (open 1 _)\n",
       "2"},
  };
  expectAll(kCases);
}

} // namespace
} // namespace zigzag::vortex::mesh
