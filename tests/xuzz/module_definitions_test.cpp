/**
 * @file module_definitions_test.cpp
 * @brief A module is the definitions of its file: importing one runs nothing,
 *        each language exports every definition it can, and one that it cannot
 *        is refused with the reason
 *        (design/vortex-module-abi-extensions.md §9.3). The calls run the
 *        real programs under build/ as child processes.
 */
#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "../support/program_run.hpp"
#include "common/xanadu/vpl/module_parts.hpp"
#include "common/xanadu/vpl/parser.hpp"

namespace {

using testing::AllOf;
using testing::ElementsAre;
using testing::HasSubstr;
using testing::Not;

class ModuleDefinitionsTest : public test_support::ProgramTest {
protected:
  /// What a VQL program that imports @p names from `lib:it` answers for
  /// @p query.
  [[nodiscard]] std::string ask(const std::string &names,
                                const std::string &query) const {
    return run("vquery", fromLibrary() + " -f",
               "import \"lib:it\" (" + names + "); " + query)
        .output;
  }
  /// What a Vicon program of @p body that imports @p names prints.
  [[nodiscard]] std::string icon(const std::string &names,
                                 const std::string &body) const {
    return run("vicon", fromLibrary(),
               "import \"lib:it\" (" + names + ")\n" + body + "\n")
        .output;
  }
  /// What `vagent run` says of a program of @p body that imports @p names.
  [[nodiscard]] std::string agent(const std::string &names,
                                  const std::string &body) const {
    return run("vagent", fromLibrary() + " run",
               "module app:ask\nimport lib:it (" + names + ")\n" + body)
        .output;
  }
};

// -- VPL ----------------------------------------------------------------------

constexpr std::string_view kVplFile = "base ← 40\n"
                                      "inc ← {⍵ + 1}\n"
                                      "plus ← {⍺ + ⍵ × base}\n"
                                      "alias ← inc\n"
                                      "twice ← {⍺⍺ ⍺⍺ ⍵}\n"
                                      "list ← ⍳3\n"
                                      "total ← +/ list\n"
                                      "axis ← d.1\n"
                                      "wrong ← nosuch + 1\n"
                                      "shifted ← ⍵ + base\n"
                                      "base ← base + 2\n"
                                      "base + 1\n";

TEST_F(ModuleDefinitionsTest, AVplFileExportsEveryNameItSets) {
  add("it.vpl", kVplFile);
  EXPECT_EQ(ask("inc", "inc(41)"), "42\n");
  // A name keeps the value it had where the function was written.
  EXPECT_EQ(ask("plus", "plus(2, 1)"), "42\n");
  EXPECT_EQ(ask("alias", "alias(41)"), "42\n");
  EXPECT_EQ(ask("total", "total()"), "6\n");
  EXPECT_EQ(ask("shifted", "shifted(2)"), "42\n");
  // A name set twice is what the file leaves in it.
  EXPECT_EQ(ask("base", "base()"), "42\n");
  EXPECT_EQ(ask("main", "main()"), "43\n");
  EXPECT_EQ(icon("inc, twice", "twice(inc, 40)"), "42\n");
}

TEST_F(ModuleDefinitionsTest, EveryLanguageCallsAFunctionAVplFileNames) {
  add("it.vpl", kVplFile);
  EXPECT_EQ(icon("inc", "inc(41)"), "42\n");
  EXPECT_THAT(
      run("vlace", fromLibrary(), "import \"lib:it\" (inc);\ninc 41\n").output,
      HasSubstr("42"));
  EXPECT_EQ(
      run("vpl", fromLibrary(), "import 'lib:it' (inc base)\n(inc 41), base\n")
          .output,
      "42 42\n");
  EXPECT_THAT(run("vprolog", fromLibrary() + " -e 'ask(Y).'",
                  ":- import(\"lib:it\", [inc]).\nask(Y) :- inc(41, Y).\n")
                  .output,
              HasSubstr("Y = 42."));
  EXPECT_THAT(run("vagent", fromLibrary() + " run",
                  "module app:ask\nimport lib:it (inc)\nagent Ask {\n"
                  "  var found: Int := 0\n"
                  "  on Initialize { found := inc(41) }\n}\n")
                  .output,
              HasSubstr("var found = 42"));
}

TEST_F(ModuleDefinitionsTest, AVplNameSetsNothingInItsCaller) {
  add("it.vpl", kVplFile);
  EXPECT_EQ(icon("base as held, plus", "base := 7\nn := held()\nplus(base, n)"),
            "1687\n");
}

TEST_F(ModuleDefinitionsTest, AVplNameThatCannotBeExportedSaysWhy) {
  add("it.vpl", kVplFile);
  EXPECT_THAT(ask("axis", "axis()"),
              AllOf(HasSubstr("does not export axis"), HasSubstr("dimension")));
  EXPECT_THAT(ask("wrong", "wrong()"),
              AllOf(HasSubstr("does not export wrong"), HasSubstr("nosuch")));
  EXPECT_THAT(
      run("vlace", fromLibrary(), "import \"lib:it\" (axis);\naxis\n").output,
      AllOf(HasSubstr("does not export axis"), HasSubstr("dimension")));
}

TEST_F(ModuleDefinitionsTest, AVplFileOfDefinitionsHasNoMain) {
  add("it.vpl", "inc ← {⍵ + 1}\n");
  EXPECT_EQ(ask("inc", "inc(41)"), "42\n");
  EXPECT_THAT(ask("main", "main()"), HasSubstr("exports no main"));
  add("it.vpl", "main ← 3\nmain + 1\n");
  EXPECT_THAT(ask("main", "main()"), HasSubstr("give the name another one"));
}

/// The parts of @p source, each as its name and how many statements and
/// arguments it has.
std::vector<std::string> partsOf(const std::string_view source) {
  std::vector<std::string> out;
  const auto file = xanadu::vpl::Parser(source).parseProgram();
  for (const auto &part : xanadu::vpl::modulePartsOf(*file, "main"))
    out.push_back(part.name + " " +
                  std::to_string(part.program.expressions().size()) + " " +
                  std::to_string(part.program.arguments().size()));
  return out;
}

TEST(VplModulePartsTest, EachExportHoldsOnlyWhatItReads) {
  EXPECT_THAT(partsOf("a ← 1\nb ← 2\nc ← a + 1\nc"),
              ElementsAre("a 2 0", "b 2 0", "c 3 0", "main 3 0"));
  // An assignment inside an expression sets a name too.
  EXPECT_THAT(partsOf("x ← 1 + y ← 2"), ElementsAre("x 2 0", "y 2 0"));
  EXPECT_THAT(partsOf("f ← {⍺ + ⍵ × n}\nn ← 3"), ElementsAre("f 1 2", "n 2 0"));
  EXPECT_THAT(partsOf("n ← 3\nf ← {⍵ × n}\nn ← 4"),
              ElementsAre("n 2 0", "f 2 1"));
  // The file's own argument is not the one in the braces.
  EXPECT_THAT(partsOf("n ← ⍵\nf ← {⍵ × n}"), ElementsAre("n 2 1", "f 3 1"));
}

// -- Vicon --------------------------------------------------------------------

constexpr std::string_view kIconFile =
    "global base := first(20) * 2, count, limit := base + 1\n"
    "procedure first(n) n | 99 end\n"
    "procedure add(n) base + n end\n"
    "procedure tick() count := count + 1 end\n"
    "procedure keep(n) secret := n end\n"
    "procedure room() limit end\n"
    "write(\"ran\")\n";

TEST_F(ModuleDefinitionsTest, AViconGlobalIsWorkedOutWhenItIsRead) {
  add("it.icn", kIconFile);
  EXPECT_EQ(ask("add", "add(2)"), "42\n");
  EXPECT_EQ(ask("base", "base()"), "40\n");
  EXPECT_EQ(ask("room", "room()"), "41\n");
  EXPECT_EQ(icon("tick", "tick()\ntick()\ntick()"), "3\n");
  EXPECT_EQ(run("vpl", fromLibrary(), "import 'lib:it' (add)\nadd 2\n").output,
            "42\n");
  EXPECT_THAT(run("vprolog", fromLibrary() + " -e 'ask(Y).'",
                  ":- import(\"lib:it\", [add]).\nask(Y) :- add(2, Y).\n")
                  .output,
              HasSubstr("Y = 42."));
}

TEST_F(ModuleDefinitionsTest, AViconModulesVariablesAreItsOwn) {
  add("it.icn", kIconFile);
  // The importer's variable of the same name is neither read nor written.
  EXPECT_EQ(icon("add", "base := 7\nadd(2) + base"), "49\n");
  EXPECT_EQ(icon("keep", "secret := 5\nkeep(9)\nsecret"), "5\n");
}

TEST_F(ModuleDefinitionsTest, AViconProgramReadsItsGlobalsToo) {
  const auto answer = [&](const std::string &source) {
    return run("vicon", "", source).output;
  };
  EXPECT_EQ(answer("global base := 40\nprocedure add(n) base + n end\nadd(2)"),
            "42\n");
  // An assignment before the first read takes the initial value's place.
  EXPECT_EQ(answer("global base := 40\nprocedure add(n) base + n end\n"
                   "base := 1\nadd(2)"),
            "3\n");
  // A global keeps what a procedure gave it; another variable is the call's.
  EXPECT_EQ(answer("global base\nprocedure set(n) base := n; own := n end\n"
                   "own := 1\nset(5)\nbase + own"),
            "6\n");
  EXPECT_THAT(answer("global a := b, b := a\na"), HasSubstr("a"));
  EXPECT_THAT(answer("procedure p() global x end\np()"),
              HasSubstr("top level"));
}

TEST_F(ModuleDefinitionsTest, AViconProceduresParametersAreItsOwn) {
  const auto answer = [&](const std::string &source) {
    return run("vicon", "", source).output;
  };
  EXPECT_EQ(answer("procedure first(n) n end\n"
                   "procedure add(n) first(20) + n end\nadd(2)"),
            "22\n");
  EXPECT_EQ(answer("procedure up(n) n := n + 1; n end\n"
                   "procedure add(n) up(10) + n end\nn := 7\nadd(1) + n"),
            "19\n");
  // A default reads the parameters of its own procedure.
  EXPECT_EQ(answer("procedure g(x) x * 100 end\n"
                   "procedure d(x, y := g(x) + 1) y + x end\nd(3)"),
            "304\n");
}

TEST_F(ModuleDefinitionsTest,
       AViconProcedureThatNeedsTheTopOfItsFileIsRefused) {
  add("it.icn", "base := 40\nprocedure add(n) base + n end\nadd(1)\n");
  EXPECT_THAT(ask("add", "add(2)"), AllOf(HasSubstr("procedure add reads base"),
                                          HasSubstr("global base := ...")));
  add("it.icn", "base := 40\nprocedure add(n) base := 2; base + n end\n");
  EXPECT_EQ(ask("add", "add(40)"), "42\n");
}

// -- VQL ----------------------------------------------------------------------

TEST_F(ModuleDefinitionsTest, AVqlModuleHoldsNothingOfTheFilesQuery) {
  add("it.vql", "def pure inc($a: Int): Int := $a + 1;\n"
                "nosuchfunction(1)\n");
  // The query would not compile, and is no part of the module.
  EXPECT_EQ(ask("inc", "inc(41)"), "42\n");
}

TEST_F(ModuleDefinitionsTest, AVqlDefThatCannotBeExportedSaysWhy) {
  add("it.vql", "def pure inc($a: Int): Int := $a + 1;\n"
                "def shift($a) := $a + $step;\n");
  EXPECT_EQ(ask("inc", "inc(41)"), "42\n");
  EXPECT_THAT(ask("shift", "shift(1)"),
              AllOf(HasSubstr("does not export shift"),
                    HasSubstr("captures $step from each call site")));
}

// -- Vprolog ------------------------------------------------------------------

TEST_F(ModuleDefinitionsTest, AVprologDirectiveThatWouldNotRunIsRefused) {
  const std::string source =
      "inc(X, Y) :- Y is X + 1.\n:- initialization(main).\n";
  add("it.pl", source);
  const auto why =
      AllOf(HasSubstr("line 2"), HasSubstr(":- initialization(main)."));
  EXPECT_THAT(ask("inc", "inc(1, _)"), why);
  EXPECT_THAT(run("vprolog", "-e 'inc(1, Y).'", source).output, why);
}

// -- VAgent -------------------------------------------------------------------

TEST_F(ModuleDefinitionsTest, ADefStandsOutsideAnAgent) {
  add("it.vagent", "module lib:it\n"
                   "def double(n: Int): Int { n * 2 }\n"
                   "def quad(n: Int): Int { double(double(n)) }\n");
  EXPECT_EQ(ask("quad", "quad(3)"), "12\n");
  EXPECT_EQ(icon("quad, double", "quad(3) + double(1)"), "14\n");
  EXPECT_THAT(agent("quad", "agent A {\n  var got: Int := 0\n"
                            "  on Initialize { got := quad(3) }\n}\n"),
              HasSubstr("var got = 12"));
}

TEST_F(ModuleDefinitionsTest, EveryDeclarationOfAFileCallsItsOutsideDefs) {
  const auto ran = run("vagent", "run --engine=lineage",
                       "module app:ask\n"
                       "def triple(n: Int): Int { n * 3 }\n"
                       "def big(n: Int): Int { n > 3 }\n"
                       "event Ping { n: Int }\n"
                       "goal Done() achieve { succeed when big(marks) }\n"
                       "capacity Cap { def go(n: Int): Int }\n"
                       "skill S implements Cap {\n"
                       "  def go(n: Int): Int { triple(n) + 1 }\n}\n"
                       "agent A {\n  uses Cap\n  install S\n"
                       "  var skilled: Int := 0\n  var hits: Int := 0\n"
                       "  var marks: Int := 0\n"
                       "  plan p for Done { marks := triple(3) }\n"
                       "  on Ping as p [big(p.n)] { hits := hits + 1 }\n"
                       "  on Initialize {\n    skilled := go(2)\n"
                       "    emit Ping{n: 3}\n    emit Ping{n: 4}\n"
                       "    adopt Done()\n  }\n}\n")
                       .output;
  EXPECT_THAT(ran,
              AllOf(HasSubstr("var skilled = 7"), HasSubstr("var hits = 1"),
                    HasSubstr("var marks = 9"), HasSubstr("saw GoalAchieved")));
}

TEST_F(ModuleDefinitionsTest, AnOutsideDefNamesNothingOfAnAgent) {
  const auto told = [&](const std::string &source) {
    return run("vagent", "run --engine=lineage", source).output;
  };
  EXPECT_THAT(told("def f(n: Int): Int { n + base }\n"
                   "agent A { var base: Int := 1 }\n"),
              HasSubstr("unknown name 'base'"));
  EXPECT_THAT(told("def f(n: Int): Int { n + g() }\n"
                   "agent A { def g(): Int { 1 } }\n"),
              HasSubstr("'g'"));
  EXPECT_THAT(told("def f(): Int { 1 }\nagent A { def f(): Int { 2 } }\n"),
              HasSubstr("'f' is a 'def' outside this declaration too"));
  EXPECT_THAT(told("def f(): Int { 1 }\n"), HasSubstr("declares no agent"));
}

TEST_F(ModuleDefinitionsTest, AFieldStartsWithAComputedValue) {
  const std::string source = "agent A {\n"
                             "  var base: Int := 40 + 2\n"
                             "  var more: Int := base * 2 + twice(1)\n"
                             "  def add(n: Int): Int { base + n }\n"
                             "  def deep(n: Int): Int { add(n) + more }\n"
                             "  def bump(n: Int): Int { base := base + n\n"
                             "    base }\n}\n"
                             "def twice(n: Int): Int { n * 2 }\n";
  EXPECT_THAT(run("vagent", "run --engine=lineage", source).output,
              AllOf(HasSubstr("var base = 42"), HasSubstr("var more = 86"),
                    Not(HasSubstr("$"))));
  // No agent runs in an importer, and the values are there all the same.
  add("it.vagent", "module lib:it\n" + source);
  EXPECT_EQ(ask("add", "add(1)"), "43\n");
  EXPECT_EQ(ask("deep", "deep(1)"), "129\n");
  // They are worked out once, so what a def changes stays.
  EXPECT_EQ(icon("bump, add", "bump(3)\nadd(0)"), "45\n");
}

constexpr std::string_view kProtocol =
    "module lib:it\n"
    "event Base { id: Int }\n"
    "event Order extends Base { size: Size, note: Str }\n"
    "event Sale extends Base { wide: Int }\n"
    "record Size { w: Int, h: Int }\n"
    "predicate near(key who: Str, dist: Int)\n"
    "question price(n: Int): Int\n"
    "capacity Named { def one(): Int }\n"
    "capacity Pricing extends Named { def cost(n: Int): Int requires n > 0 }\n"
    "goal Tidy() perform\n"
    "def helper(n: Int): Int { n + 1 }\n";

TEST_F(ModuleDefinitionsTest, AnAgentImportsDeclarations) {
  add("it.vagent", kProtocol);
  const std::string source = "skill S implements Pricing {\n"
                             "  def one(): Int { 7 }\n"
                             "  def cost(n: Int): Int { n * 2 }\n}\n"
                             "agent A {\n  uses Pricing\n  install S\n"
                             "  var id: Int := 0\n  var broad: Int := 0\n"
                             "  var paid: Int := 0\n  var one_: Int := 0\n"
                             "  believe near(\"bob\", 3)\n"
                             "  answer price(n: Int): Int { n * 10 }\n"
                             "  on Sale as s { id := s.id\n"
                             "    broad := s.wide }\n"
                             "  on Initialize {\n    paid := cost(GIVEN)\n"
                             "    one_ := one() + helper(1)\n"
                             "    emit Sale{id: 9, wide: 3}\n  }\n}\n";
  const auto given         = [&](const std::string &value) {
    auto out = source;
    return out.replace(out.find("GIVEN"), 5, value);
  };
  const auto names = "Sale, near, price, Pricing, helper";
  EXPECT_THAT(agent(names, given("4")),
              AllOf(HasSubstr("var id = 9"), HasSubstr("var broad = 3"),
                    HasSubstr("var paid = 8"), HasSubstr("var one_ = 9")));
  // The condition came with the capacity.
  EXPECT_THAT(agent(names, given("0")), Not(HasSubstr("var paid = 0\n"
                                                      "var one_ = 9")));
}

TEST_F(ModuleDefinitionsTest, ADeclarationThatCannotBeImportedSaysWhy) {
  add("it.vagent", kProtocol);
  EXPECT_THAT(agent("Tidy", "agent A { }\n"),
              HasSubstr("Tidy is no 'def'; of the other declarations"));
  EXPECT_THAT(agent("Order as Sale", "agent A { }\n"),
              HasSubstr("import it as Order alone"));
  // `Order` brings `Size`, which this program may declare the same way only.
  EXPECT_THAT(agent("Order", "record Size { w: Int }\nagent A { }\n"),
              HasSubstr("brings its own 'Size'"));
  EXPECT_THAT(
      agent("Order, Size", "record Size { w: Int, h: Int }\nagent A { }\n"),
      HasSubstr("ran 1 turns"));
}

TEST_F(ModuleDefinitionsTest, ADefThatNeedsAnInstalledSkillSaysSo) {
  add("it.vagent", "module lib:it\n"
                   "capacity Scale { def adjust(n: Int): Int }\n"
                   "skill Double implements Scale {\n"
                   "  def adjust(n: Int): Int { n * 2 }\n}\n"
                   "agent A {\n  uses Scale\n  install Double\n"
                   "  def begun(n: Int): Int { adjust(n) }\n"
                   "  def plain(n: Int): Int { n + 1 }\n}\n");
  EXPECT_EQ(ask("plain", "plain(1)"), "2\n");
  EXPECT_THAT(ask("begun", "begun(1)"),
              AllOf(HasSubstr("does not export begun"), HasSubstr("'adjust'")));
}

// -- Saved modules ------------------------------------------------------------

TEST_F(ModuleDefinitionsTest, WithTakesAModuleThatWasSaved) {
  const auto saved = [&](const std::string_view compiler,
                         const std::string &path, const std::string &folder,
                         const std::string &source) {
    const auto to = (root_ / folder).string();
    const auto ran =
        run(compiler, "--module " + path + " -o '" + to + "'", source);
    EXPECT_EQ(ran.exitCode, 0) << ran.output;
    return "--with '" + path + "=" + to + "'";
  };
  const auto geo  = saved("vqueryc", "lib:geo", "geo",
                          "def pure inc($a: Int): Int := $a + 1;\ninc(1)\n");
  const auto view = saved("vplc", "lib:view", "view",
                          "base ← 40\nplus ← {⍵ + base}\nplus[1]\n");
  EXPECT_EQ(run("vicon", geo, "import \"lib:geo\" (inc)\ninc(41)\n").output,
            "42\n");
  EXPECT_EQ(
      run("vquery", view + " -f", "import \"lib:view\" (plus); plus(2)").output,
      "42\n");
  EXPECT_THAT(run("vprolog", geo + " " + view + " -e 'ask(Y).'",
                  ":- import(\"lib:geo\", [inc]).\n"
                  ":- import(\"lib:view\", [plus]).\n"
                  "ask(Y) :- plus(1, X), inc(X, Y).\n")
                  .output,
              HasSubstr("Y = 42."));
  // A saved module keeps the path it was saved under.
  EXPECT_THAT(run("vicon",
                  "--with 'lib:other=" + (root_ / "geo").string() + "'",
                  "import \"lib:other\" (inc)\ninc(41)\n")
                  .output,
              HasSubstr("it holds lib:geo"));
  EXPECT_THAT(run("vicon", "--with 'lib:geo=" + library().string() + "'",
                  "import \"lib:geo\" (inc)\ninc(41)\n")
                  .output,
              HasSubstr("no module is saved in that folder"));
}

} // namespace
