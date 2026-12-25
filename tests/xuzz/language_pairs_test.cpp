/**
 * @file language_pairs_test.cpp
 * @brief Every ordered pair of the six languages: a function one hands
 *        another, a function one answers another, and a shape one makes for
 *        another (design/vortex-module-abi-extensions.md §9.3).
 *
 * Each language has one module, `lib:` and its name, with the same exports,
 * and one way to write a program that uses them. A test runs every program
 * over every module, so a language added to the tables is tested against all
 * the others.
 */
#include <gtest/gtest.h>

#include <format>
#include <string>
#include <string_view>
#include <utility>

#include "../support/module_jobs.hpp"

namespace zigzag::vortex::mesh {
namespace {

/// A language as a caller.
struct Caller {
  Frontend language;
  std::string_view name;
};
constexpr Caller kCallers[]{
    {Frontend::Vquery, "VQL"},      {Frontend::Vicon, "Vicon"},
    {Frontend::Vprolog, "Vprolog"}, {Frontend::Vlace, "VLACE"},
    {Frontend::Vpl, "VPL"},         {Frontend::Vagent, "VAgent"},
};
constexpr std::string_view kModules[]{"path", "icon",  "logic",
                                      "big",  "array", "agent"};

class LanguagePairsTest : public ModuleJobs {
protected:
  /// `name as local "signature"` for an import, as every language but VPL and
  /// Vprolog writes it.
  static std::string imports(const std::string_view module,
                             const std::string_view name,
                             const std::string_view local,
                             const std::string_view signature,
                             const char quote = '"') {
    return std::format("import {2}lib:{0}{2} ({1} as {3} {2}{4}{2})", module,
                       name, quote, local, signature);
  }
  static std::string logicImport(const std::string_view module,
                                 const std::string_view name,
                                 const std::string_view local,
                                 const std::string_view signature = {}) {
    if (signature.empty())
      return std::format(":- import(\"lib:{}\", [as({}, {})]).\n", module, name,
                         local);
    return std::format(":- import(\"lib:{}\", [as({}, {}, \"{}\")]).\n", module,
                       name, local, signature);
  }
  static std::string agentImport(const std::string_view module,
                                 const std::string_view name,
                                 const std::string_view local,
                                 const std::string_view signature) {
    return std::format("import lib:{} ({} as {} \"{}\")\n", module, name, local,
                       signature);
  }
  /// The export @p name of @p module, which a VPL module calls `main`.
  static std::string exportOf(const std::string_view module,
                              const std::string_view name) {
    return std::string{module.starts_with("array") ? "main" : name};
  }
  /// @p signature with the open argument a predicate's answer stands in.
  static std::string typed(const std::string_view module,
                           const std::string_view arguments,
                           const std::string_view answer) {
    return std::format("{}{} -> {}", arguments, module == "logic" ? " _" : "",
                       answer);
  }
  static std::string open(const std::string_view module,
                          const std::string_view between = ", ") {
    return module == "logic" ? std::format("{}_", between) : std::string{};
  }
};

/// Each module calls the function it is given twice.
class PassedFunctionTest : public LanguagePairsTest {
protected:
  void SetUp() override {
    LanguagePairsTest::SetUp();
    add("path.vql", "def twice($f, $x) := $f($f($x));");
    add("icon.icn", "procedure twice(f, x) f(f(x)) end\n0\n");
    add("logic.pl", "twice(F, X, Y) :- call(F, X, Z), call(F, Z, Y).\n");
    add("big.vlace", "twice f x = f (f x) + 0;\n");
    add("array.vpl", "⍺⍺ ⍺⍺ ⍵\n");
    add("agent.vagent", "module lib:agent\nevent Boot\nagent A {\n"
                        "  def twice(f: (Int) -> Int, x: Int): Int {\n"
                        "    f(f(x))\n  }\n  on Boot { }\n}\n");
    add("up.icn", "procedure triple(n) n * 3 end\n0\n");
    for (const auto name : kModules)
      ASSERT_NO_FATAL_FAILURE(file("lib:" + std::string{name}));
    ASSERT_NO_FATAL_FAILURE(file("lib:up"));
  }

  /// A program of @p language that has @p module call a function of its own,
  /// three times its argument, on 5.
  static std::string program(const Frontend language,
                             const std::string_view module) {
    const auto name = exportOf(module, "twice");
    const auto type = typed(module, "(Int -> Int) Int", "Int");
    switch (language) {
    case Frontend::Vquery:
      return std::format("{}; twice(\\($x) $x + $x + $x, 5{})",
                         imports(module, name, "twice", type), open(module));
    case Frontend::Vicon:
      return std::format("{}\nprocedure triple(x) x * 3 end\n"
                         "twice(triple, 5{})\n",
                         imports(module, name, "twice", type), open(module));
    case Frontend::Vprolog:
      // The answer is the argument after the ones an import's signature has.
      return std::format(
          "{}triple(X, Y) :- Y is X * 3.\n"
          "?- twice(triple, 5, Y).\n",
          logicImport(module, name, "twice", "(Int -> Int) Int -> Int"));
    case Frontend::Vlace:
      return std::format("{};\ntwice (fn x => x * 3) 5{}\n",
                         imports(module, name, "twice", type),
                         open(module, " "));
    case Frontend::Vpl:
      // A program of arrays has verbs and imports to pass, no functions of
      // its own.
      return std::format("{}\nimport 'lib:up' (triple)\ntwice[triple; 5{}]\n",
                         imports(module, name, "twice", type, '\''),
                         open(module, "; "));
    default:
      return std::format(
          "module app:ask\n{}agent Ask {{\n"
          "  var got: Int := 0\n"
          "  def triple(x: Int): Int {{ x * 3 }}\n"
          "  on Initialize {{ got := twice(triple, 5{}) }}\n}}\n",
          agentImport(module, name, "twice", type), open(module));
    }
  }
};

TEST_F(PassedFunctionTest, EveryLanguageCallsAFunctionOfEveryLanguage) {
  for (const auto &caller : kCallers)
    for (const auto module : kModules) {
      const auto source = program(caller.language, module);
      EXPECT_EQ(plain(ask(caller.language, source)), "45")
          << caller.name << " with lib:" << module << "\n"
          << source;
    }
}

/// Each module answers a function.
class AnsweredFunctionTest : public LanguagePairsTest {
protected:
  void SetUp() override {
    LanguagePairsTest::SetUp();
    add("path.vql", "def adder($n) := \\($x) $x + $n;");
    add("icon.icn", "procedure two(x) x + 2 end\n"
                    "procedure adder(n) two end\n0\n");
    // Vprolog and VPL make no function: they answer the one they are given.
    add("logic.pl", ":- import(\"lib:big\", [as(adder, made)]).\n"
                    "adder(N, F) :- made(N, F).\n");
    add("big.vlace", "adder n = fn x => x + n;\n");
    add("array.vpl", "import 'lib:big' (adder 'Int -> (Int -> Int)')\n"
                     "adder ⍵\n");
    add("agent.vagent", "module lib:agent\nevent Boot\nagent A {\n"
                        "  def two(x: Int): Int { x + 2 }\n"
                        "  def adder(n: Int): (Int) -> Int { two }\n"
                        "  on Boot { }\n}\n");
    for (const auto name : kModules)
      ASSERT_NO_FATAL_FAILURE(file("lib:" + std::string{name}));
  }

  /// A program of @p language that calls the function `adder(2)` of @p module
  /// on 5.
  static std::string program(const Frontend language,
                             const std::string_view module) {
    const auto name = exportOf(module, "adder");
    const auto type = typed(module, "Int", "(Int -> Int)");
    switch (language) {
    case Frontend::Vquery:
      return std::format("{}; (adder(2{}))(5) + 0",
                         imports(module, name, "adder", type), open(module));
    case Frontend::Vicon:
      return std::format("{}\nf := adder(2{})\nf(5)\n",
                         imports(module, name, "adder", type), open(module));
    case Frontend::Vprolog:
      return std::format(
          "{}sum(Y) :- adder(2, F), call(F, 5, Y).\n"
          "?- sum(Y).\n",
          logicImport(module, name, "adder", "Int -> (Int -> Int)"));
    case Frontend::Vlace:
      return std::format("{};\n(adder 2{}) 5 + 0\n",
                         imports(module, name, "adder", type),
                         open(module, " "));
    case Frontend::Vpl:
      return std::format("{}\nf ← adder[2{}]\nf[5]\n",
                         imports(module, name, "adder", type, '\''),
                         open(module, "; "));
    default:
      return std::format("module app:ask\n{}agent Ask {{\n"
                         "  var got: Int := 0\n  on Initialize {{\n"
                         "    let f := adder(2{})\n    got := f(5)\n  }}\n}}\n",
                         agentImport(module, name, "adder", type),
                         open(module));
    }
  }
};

TEST_F(AnsweredFunctionTest, EveryLanguageCallsAFunctionEveryOneAnswers) {
  for (const auto &caller : kCallers)
    for (const auto module : kModules) {
      const auto source = program(caller.language, module);
      EXPECT_EQ(plain(ask(caller.language, source)), "7")
          << caller.name << " with lib:" << module << "\n"
          << source;
    }
}

/// Each module makes the shape of a cell whose next along d.step is a value.
class SharedShapeTest : public LanguagePairsTest {
protected:
  void SetUp() override {
    LanguagePairsTest::SetUp();
    add("path.vql", "import \"std:shape\" (has_value); "
                    "def before($v) := has_value(\"d.step\", $v);");
    add("icon.icn", "import \"std:shape\" (has_value)\n"
                    "procedure before(v) has_value(\"d.step\", v) end\n0\n");
    add("logic.pl", ":- import(\"std:shape\", [has_value]).\n"
                    "before(V, S) :- has_value('d.step', V, S).\n");
    add("big.vlace", "import \"std:shape\" (has_value);\n"
                     "before v = has_value \"d.step\" v;\n");
    add("array.vpl", "import 'std:shape' (has_value)\n'd.step' has_value ⍵\n");
    add("agent.vagent", "module lib:agent\nimport std:shape (has_value)\n"
                        "event Boot\nagent A {\n"
                        "  def before(v: Int): Cell {\n"
                        "    has_value(\"d.step\", v)\n  }\n"
                        "  on Boot { }\n}\n");
    for (const auto name : kModules)
      ASSERT_NO_FATAL_FAILURE(file("lib:" + std::string{name}));
  }

  /// A program of @p language that asks whether the first of 1 to 4 has the
  /// shape @p module makes for @p value.
  static std::string program(const Frontend language,
                             const std::string_view module, const int value) {
    const auto name = exportOf(module, "before");
    const auto type = typed(module, "Int", "_");
    switch (language) {
    case Frontend::Vquery:
      return std::format("{}; import \"std:shape\" (holds); "
                         "import \"sys:array\" (iota); "
                         "holds(iota(4), before({}{}))",
                         imports(module, name, "before", type), value,
                         open(module));
    case Frontend::Vicon:
      return std::format("{}\nimport \"std:shape\" (holds)\n"
                         "import \"sys:array\" (iota)\n"
                         "holds(iota(4), before({}{}))\n",
                         imports(module, name, "before", type), value,
                         open(module));
    case Frontend::Vprolog:
      return std::format(
          "{}:- import(\"std:shape\", [holds]).\n"
          ":- import(\"sys:array\", [as(iota, iota, "
          "\"Int -> _\")]).\n"
          "ask(Y) :- iota(4, C), before({}, S), holds(C, S, Y).\n"
          "?- ask(Y).\n",
          logicImport(module, name, "before"), value);
    case Frontend::Vlace:
      return std::format("{};\nimport \"std:shape\" (holds);\n"
                         "import \"sys:array\" (iota \"Int -> _\");\n"
                         "holds (iota 4) (before {}{})\n",
                         imports(module, name, "before", type), value,
                         open(module, " "));
    case Frontend::Vpl:
      return std::format("{}\nimport 'std:shape' (holds)\n"
                         "import 'sys:array' (iota 'Int -> _')\n"
                         "holds[iota[4]; before[{}{}]]\n",
                         imports(module, name, "before", type, '\''), value,
                         open(module, "; "));
    default:
      return std::format(
          "module app:ask\n{}import std:shape (holds)\n"
          "import sys:array (iota \"Int -> _\")\n"
          "agent Ask {{\n  var got: Bool := false\n"
          "  on Initialize {{ got := holds(iota(4), before({}{})) }}\n}}\n",
          agentImport(module, name, "before", type), value, open(module));
    }
  }
};

/// A predicate's last argument is its answer when a signature leaves it out.
TEST_F(PassedFunctionTest, APredicatesLastArgumentIsItsAnswer) {
  const std::vector<Case> cases{
      {Frontend::Vquery,
       "import \"lib:logic\" (twice \"(Int -> Int) Int -> Int\"); "
       "twice(\\($x) $x + 1, 5)",
       "7"},
      {Frontend::Vicon,
       "import \"lib:logic\" (twice \"(Int -> Int) Int -> Int\")\n"
       "procedure up(x) x + 1 end\ntwice(up, 5)\n",
       "7"},
      {Frontend::Vlace,
       "import \"lib:logic\" (twice \"(Int -> Int) Int -> Int\");\n"
       "twice (fn x => x + 1) 5\n",
       "7"},
      {Frontend::Vpl,
       "import 'lib:logic' (twice '(Int -> Int) Int -> Int')\n"
       "import 'lib:up' (triple 'Int -> Int')\ntwice[triple; 5]\n",
       "45"},
      {Frontend::Vagent,
       "module app:ask\n"
       "import lib:logic (twice \"(Int -> Int) Int -> Int\")\n"
       "agent Ask {\n  var got: Int := 0\n"
       "  def up(x: Int): Int { x + 1 }\n"
       "  on Initialize { got := twice(up, 5) }\n}\n",
       "7"},
      // Two arguments fewer is still a mistake.
      {Frontend::Vicon,
       "import \"lib:logic\" (twice \"Int -> Int\")\ntwice(5)\n",
       "error: takes 3 arguments; the signature has 1"},
  };
  expectAll(cases);
}

/// The other routines of std:shape, and shapes a language makes and keeps.
TEST_F(SharedShapeTest, EveryLanguageBuildsAndAnswersShapes) {
  const std::vector<Case> cases{
      {Frontend::Vlace,
       "import \"std:shape\" (combine, has, has_value, holds);\n"
       "import \"sys:array\" (iota \"Int -> _\");\n"
       "let s = combine (has \"d.step\") (has_value \"d.step\" 2)\n"
       "in holds (iota 4) s\n",
       "true"},
      {Frontend::Vlace,
       "import \"std:shape\" (has, lacks, select);\n"
       "import \"sys:array\" (iota \"Int -> _\");\n"
       "(select (iota 4) (has \"d.step\"), select (iota 4) (lacks "
       "\"d.step\"))\n",
       "Tuple(.(1, []), [])"},
      {Frontend::Vpl,
       "import 'std:shape' (combine has has_value holds)\n"
       "import 'sys:array' (iota 'Int -> _')\n"
       "s ← combine[has['d.step']; has_value['d.step'; 2]]\n"
       "holds[iota[4]; s]\n",
       "1"},
      {Frontend::Vpl,
       "import 'std:shape' (has select)\nimport 'sys:array' (iota 'Int -> _')\n"
       "select[iota[4]; has['d.step']]\n",
       "1"},
      // What a routine chooses goes on to the next as the cells it is.
      {Frontend::Vpl,
       "import 'std:shape' (has select)\nimport 'sys:array' (iota 'Int -> _')\n"
       "select[select[iota[4]; has['d.step']]; has['d.step']]\n",
       "1"},
      {Frontend::Vagent,
       "module app:ask\nimport std:shape (combine, has, has_value, holds)\n"
       "import sys:array (iota \"Int -> _\")\n"
       "agent Ask {\n  var got: Bool := false\n"
       "  def wanted(v: Int): Cell {\n"
       "    combine(has(\"d.step\"), has_value(\"d.step\", v))\n  }\n"
       "  on Initialize { got := holds(iota(4), wanted(2)) }\n}\n",
       "true"},
      // Paths too.
      {Frontend::Vlace,
       "import \"std:shape\" (join, reach, step);\n"
       "import \"sys:array\" (iota \"Int -> _\");\n"
       "reach (iota 4) (join (step \"d.step\") (step \"d.step\"))\n",
       ".(3, .(4, .(4, [])))"},
      {Frontend::Vpl,
       "import 'std:shape' (join reach step)\n"
       "import 'sys:array' (iota 'Int -> _')\n"
       "p ← join[step['d.step']; step['d.step']]\nreach[iota[4]; p]\n",
       "3 4 4"},
      {Frontend::Vagent,
       "module app:ask\nimport std:shape (join, reach \"_ _ -> Int\", step)\n"
       "import sys:array (iota \"Int -> _\")\n"
       "agent Ask {\n  var got: Int := 0\n"
       "  def two(): Cell { join(step(\"d.step\"), step(\"d.step\")) }\n"
       "  on Initialize { got := reach(iota(4), two()) }\n}\n",
       "3"},
      // What a shape is made of are cells of the run, so it reads as its kind.
      {Frontend::Vquery, "import \"std:shape\" (has); has(\"d.step\")",
       "<shape>"},
      {Frontend::Vicon, "import \"std:shape\" (has)\nhas(\"d.step\")\n",
       "<shape>"},
      {Frontend::Vprolog,
       ":- import(\"std:shape\", [has]).\n?- has('d.step', S).\n", "<shape>"},
      {Frontend::Vlace, "import \"std:shape\" (has);\nhas \"d.step\"\n",
       "<shape>"},
      {Frontend::Vpl, "import 'std:shape' (has)\nhas 'd.step'\n", "<shape>"},
  };
  expectAll(cases);
}

TEST_F(SharedShapeTest, EveryLanguageUsesAShapeEveryOneMakes) {
  for (const auto &caller : kCallers)
    for (const auto module : kModules)
      for (const auto &[value, answer] :
           {std::pair{2, "true"}, std::pair{9, "false"}}) {
        const auto source = program(caller.language, module, value);
        // VPL shows a truth value as a number.
        const std::string_view shown = caller.language != Frontend::Vpl ? answer
                                       : value == 2                     ? "1"
                                                                        : "0";
        EXPECT_EQ(plain(ask(caller.language, source)), shown)
            << caller.name << " with lib:" << module << "\n"
            << source;
      }
}

} // namespace
} // namespace zigzag::vortex::mesh
