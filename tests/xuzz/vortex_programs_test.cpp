/**
 * @file vortex_programs_test.cpp
 * @brief `vortex` runs a script of any of the six languages and `vortexc`
 *        builds and saves a module of any of them, with what they import found
 *        by the search path (apps/common/xanadu/module_search.hpp). The tests
 *        run the real programs under build/ as child processes.
 */
#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "../support/polyglot_callees.hpp"
#include "../support/program_run.hpp"

namespace {

namespace fs = std::filesystem;
using testing::AllOf;
using testing::HasSubstr;
using testing::Not;

using namespace test_support::polyglot;

class VortexProgramsTest : public test_support::ProgramTest {
protected:
  /// Writes @p source to @p name in the folder of scripts.
  fs::path script(const std::string_view name,
                  const std::string_view source) const {
    const auto file = root_ / "scripts" / name;
    fs::create_directories(file.parent_path());
    std::ofstream(file) << source;
    return file;
  }
  static std::string quoted(const fs::path &file) {
    return "'" + file.string() + "'";
  }
  [[nodiscard]] fs::path built() const { return root_ / "built"; }

  /// A script in each language that imports @p callee from `lib:` and asks it
  /// for 42: the script's file name, its text, and the options before it.
  struct Caller {
    std::string file;
    std::string source;
    std::string options{};
  };
  static std::vector<Caller> callersOf(const Callee &callee) {
    const bool view      = callee.form == Callee::Form::View;
    const bool predicate = callee.form == Callee::Form::Predicate;
    const auto import    = [&](const std::string_view before,
                            const std::string_view after) {
      return importOf(callee, before, after) + exportOf(callee);
    };
    const std::string goal = view ? "main(Y)" : "inc(41, Y)";
    return {
        {"ask.vql", import("import \"", "\" (") + "); " + callOf(callee)},
        {"ask.icn",
         import("import \"", "\" (") + ")\n" + callOf(callee) + "\n"},
        {"ask.vlace", import("import \"", "\" (") + ");\n" +
                          (view        ? "main"
                           : predicate ? "inc 41 _"
                                       : "inc 41") +
                          "\n"},
        {"ask.vpl", import("import '", "' (") + ")\n" +
                        (view        ? "main"
                         : predicate ? "41 inc _"
                                     : "inc 41") +
                        "\n"},
        {"ask.pl",
         import(":- import(\"", "\", [") + "]).\nask(Y) :- " + goal + ".\n",
         "--goal 'ask(Y)' "},
        {"ask.vagent", "module app:ask\n" + import("import ", " (") +
                           ")\nagent Ask {\n  var found: Int := 0\n"
                           "  on Initialize { found := " +
                           callOf(callee) + " }\n}\n"},
    };
  }
  /// Runs every caller of every callee with vortex and expects 42 of each.
  void everyLanguageAsksEveryOther(const std::string &options) {
    for (const auto &callee : kCallees)
      for (const auto &caller : callersOf(callee)) {
        const auto ran =
            command("vortex", options + " " + caller.options +
                                  quoted(script(caller.file, caller.source)));
        EXPECT_EQ(ran.exitCode, 0)
            << caller.file << " of " << callee.name << ": " << ran.output;
        EXPECT_THAT(ran.output,
                    AllOf(HasSubstr("42"), Not(HasSubstr("no module"))))
            << caller.file << " of " << callee.name;
      }
  }
};

// -- vortex -------------------------------------------------------------------

TEST_F(VortexProgramsTest, AScriptOfEveryLanguageImportsFromEveryOther) {
  for (const auto &callee : kCallees) add(callee.file, callee.source);
  everyLanguageAsksEveryOther(fromLibrary());
}

TEST_F(VortexProgramsTest, AnAnswerReadsAsTheLanguagesOwnProgramPrintsIt) {
  const auto answer = [&](const std::string_view name,
                          const std::string_view source) {
    return command("vortex", quoted(script(name, source))).output;
  };
  EXPECT_EQ(answer("a.vql", "def f($a) := $a + 1; f(1.5)"), "2.5\n");
  EXPECT_EQ(answer("a.vpl", "1 2 3 + 1\n"), "2 3 4\n");
  EXPECT_EQ(answer("a.icn", "1 to 3\n"), "1\n2\n3\n");
  EXPECT_EQ(answer("a.vlace", "[1, 2]\n"), "[1, 2]\n");
  EXPECT_EQ(answer("b.vlace", "putStrLn \"hello\"\n"), "hello\n");
}

TEST_F(VortexProgramsTest, AScriptOfDefinitionsPrintsNothing) {
  for (const auto &[name, source] :
       {std::pair{"d.vql", "def pure inc($a: Int): Int := $a + 1;"},
        std::pair{"d.vpl", "base ← 40\ninc ← {⍵ + 1}\n"},
        std::pair{"d.vlace", "inc x = x + 1;\n"},
        std::pair{"d.icn", "procedure inc(n) n + 1 end\n"}}) {
    const auto ran = command("vortex", quoted(script(name, source)));
    EXPECT_EQ(ran.exitCode, 0) << name;
    EXPECT_EQ(ran.output, "") << name;
  }
}

TEST_F(VortexProgramsTest, APrologScriptProvesItsMainOrTheGoalItIsGiven) {
  const auto greets =
      quoted(script("greet.pl", "main :- writeln(hello).\np(1).\np(2).\n"));
  EXPECT_EQ(command("vortex", greets).output, "hello\n");
  EXPECT_EQ(command("vortex", "--goal 'p(X)' " + greets).output,
            "X = 1 ;\nX = 2.\n");
  EXPECT_EQ(command("vortex", "--goal 'p(2).' " + greets).output, "true.\n");
  auto ran = command("vortex", "--goal 'p(3)' " + greets);
  EXPECT_EQ(ran.exitCode, 1);
  EXPECT_EQ(ran.output, "false.\n");
  ran = command("vortex", quoted(script("fails.pl", "main :- 1 > 2.\n")));
  EXPECT_EQ(ran.exitCode, 1);
  EXPECT_THAT(ran.output, HasSubstr("main failed"));
  ran = command("vortex", quoted(script("facts.pl", "p(1).\n")));
  EXPECT_EQ(ran.exitCode, 1);
  EXPECT_THAT(ran.output, HasSubstr("--goal"));
}

TEST_F(VortexProgramsTest, AScriptMayNameItsInterpreter) {
  // A first line #! is no part of the program, in any language, and the line
  // numbers after it stay.
  const std::string first = "#!/usr/bin/env vortex\n";
  for (const auto &[name, source] :
       {std::pair{"s.vql", "def f() := 42; f()"}, std::pair{"s.vpl", "42\n"},
        std::pair{"s.vlace", "42\n"}, std::pair{"s.icn", "42\n"},
        std::pair{"s.pl", "main :- writeln(42).\n"}})
    EXPECT_EQ(command("vortex", quoted(script(name, first + source))).output,
              "42\n")
        << name;
  EXPECT_THAT(
      command("vortex", quoted(script("bad.vlace", first + "x = ;\n"))).output,
      HasSubstr("2:"));
}

TEST_F(VortexProgramsTest, TheLanguageIsToldWhereNoExtensionSaysIt) {
  add("geo.vql", "def pure inc($a: Int): Int := $a + 1;");
  const std::string program = "import \"lib:geo\" (inc)\ninc(41)\n";
  const auto file           = quoted(script("ask", program));
  auto ran                  = command("vortex", fromLibrary() + " " + file);
  EXPECT_EQ(ran.exitCode, 1);
  EXPECT_THAT(ran.output, HasSubstr("--language"));
  EXPECT_EQ(
      command("vortex", fromLibrary() + " --language vicon " + file).output,
      "42\n");
  EXPECT_EQ(
      command("vortex", fromLibrary() + " --language vicon - <" + file).output,
      "42\n");
  // A program of the command line is looked for from the current folder.
  EXPECT_EQ(command("vortex", "--language vicon -e '" + program + "'",
                    "cd '" + library().string() + "'")
                .output,
            "42\n");
  ran = command("vortex", "--language cobol " + file);
  EXPECT_EQ(ran.exitCode, 1);
  EXPECT_THAT(ran.output, HasSubstr("vprolog"));
}

TEST_F(VortexProgramsTest, TheSearchGoesOwnFolderThenLibraryThenEnvironment) {
  const auto answers = [](const int number) {
    return "def pure which($a: Int): Int := " + std::to_string(number) + ";";
  };
  const auto asks =
      quoted(script("ask.icn", "import \"lib:geo\" (which)\nwhich(0)\n"));
  fs::create_directories(root_ / "far");
  std::ofstream(root_ / "far/geo.vql") << answers(3);
  const auto far = "export VORTEX_PATH='" + (root_ / "nowhere").string() + ":" +
                   (root_ / "far").string() + "'";
  EXPECT_EQ(command("vortex", asks, far).output, "3\n");
  add("geo.vql", answers(2));
  EXPECT_EQ(command("vortex", fromLibrary() + " " + asks, far).output, "2\n");
  script("geo.vql", answers(1));
  EXPECT_EQ(command("vortex", fromLibrary() + " " + asks, far).output, "1\n");
}

TEST_F(VortexProgramsTest, AnAgentIsHandedItsArgumentsAndLimits) {
  script("geo.vql", "def pure inc($a: Int): Int := $a + 1;");
  const auto agent =
      quoted(script("args.vagent", "module app:args\nimport lib:geo (inc)\n"
                                   "agent Args {\n  var found: Int := 0\n"
                                   "  on Initialize { found := inc(41) }\n"
                                   "}\n"));
  EXPECT_THAT(command("vortex", agent + " one --two").output,
              HasSubstr("var found = 42"));
  const auto refused = command("vortex", "--limit no.such.row=1 " + agent);
  EXPECT_NE(refused.exitCode, 0);
  EXPECT_THAT(refused.output, HasSubstr("no.such.row"));
}

// Standard input can be read once, and its imports pick the engine.
TEST_F(VortexProgramsTest, AnAgentFromStandardInputMayImport) {
  const auto folder =
      script("geo.vql", "def pure inc($a: Int): Int := $a + 1;").parent_path();
  const auto agent =
      script("in.vagent", "#!/usr/bin/env vortex\n"
                          "module app:in\nimport lib:geo (inc)\n"
                          "agent In {\n  var found: Int := 0\n"
                          "  on Initialize { found := inc(41) }\n"
                          "}\n");
  EXPECT_THAT(command("vortex", "--language vagent - < " + quoted(agent),
                      "cd " + quoted(folder))
                  .output,
              HasSubstr("var found = 42"));
}

// -- vortexc ------------------------------------------------------------------

TEST_F(VortexProgramsTest, AModuleOfEveryLanguageIsSavedAndImportedBack) {
  std::string files;
  for (const auto &callee : kCallees)
    files += " " + quoted(add(callee.file, callee.source));
  const auto made =
      command("vortexc", fromLibrary() + " -o " + quoted(built()) + files);
  EXPECT_EQ(made.exitCode, 0) << made.output;
  for (const auto &callee : kCallees) {
    EXPECT_THAT(made.output, HasSubstr("lib:" + std::string{callee.name}));
    EXPECT_TRUE(fs::exists(built() / callee.name / "ops.nodes")) << callee.name;
  }
  // No source is found from here on.
  everyLanguageAsksEveryOther("--library " + quoted(built()));
}

TEST_F(VortexProgramsTest, AModuleIsSavedWithWhatItImports) {
  add("low.pl", "inc(X, Y) :- Y is X + 1.\n");
  add("deep/mid.icn", "import \"lib:low\" (inc)\n"
                      "procedure two(n) inc(inc(n, _), _) end\n");
  add("top.vql", "import \"lib:deep/mid\" (two); def up($a) := two($a) + 1;");
  // By its path, found as an import is; every file used is named.
  const auto made =
      command("vortexc", fromLibrary() + " -o " + quoted(built()) + " lib:top");
  EXPECT_EQ(made.exitCode, 0) << made.output;
  EXPECT_THAT(made.output, AllOf(HasSubstr("low.pl"), HasSubstr("deep/mid.icn"),
                                 HasSubstr("top.vql"), HasSubstr("saved in")));
  const auto asks =
      quoted(script("ask.vlace", "import \"lib:top\" (up);\nup 39\n"));
  const auto from = "--library " + quoted(built()) + " ";
  EXPECT_EQ(command("vortex", from + asks).output, "[42]\n");
  EXPECT_THAT(
      command("vortexc", fromLibrary() + " -o " + quoted(built()) + " lib:top")
          .output,
      HasSubstr("unchanged in"));
}

/// The standard library is on every core, under sys: as under std:, so no
/// folder is asked for it and none of it is saved.
TEST_F(VortexProgramsTest, AModuleMayImportAnyOfTheStandardLibrary) {
  add("row.icn", "import \"sys:array\" (iota)\n"
                 "import \"std:shape\" (reach, step)\n"
                 "procedure row(n) { c := iota(n); c | reach(c, step(d.step)) "
                 "} end\n");
  const auto asks =
      quoted(script("ask.vql", "import \"lib:row\" (row); return row(3)"));
  EXPECT_EQ(command("vortex", fromLibrary() + " " + asks).output, "1\n2\n3\n");
  const auto made =
      command("vortexc", fromLibrary() + " -o " + quoted(built()) + " lib:row");
  EXPECT_EQ(made.exitCode, 0) << made.output;
  EXPECT_FALSE(fs::exists(built() / "array"));
  EXPECT_EQ(
      command("vortex", "--library " + quoted(built()) + " " + asks).output,
      "1\n2\n3\n");
}

TEST_F(VortexProgramsTest, AChangedModuleIsSavedAgainAndItsNewCodeRuns) {
  const auto build = [&](const std::string &body) {
    const auto file =
        add("geo.vql", "def pure inc($a: Int): Int := " + body + ";");
    return command("vortexc", "-o " + quoted(built()) + " " + quoted(file))
        .output;
  };
  const auto asks =
      quoted(script("ask.icn", "import \"lib:geo\" (inc)\ninc(40)\n"));
  const auto ask = [&] {
    return command("vortex", "--library " + quoted(built()) + " " + asks)
        .output;
  };
  EXPECT_THAT(build("$a + 1"), HasSubstr("saved in"));
  EXPECT_EQ(ask(), "41\n");
  EXPECT_THAT(build("$a + 2"), HasSubstr("saved in"));
  EXPECT_EQ(ask(), "42\n");
  // Back to what it was first.
  EXPECT_THAT(build("$a + 1"), HasSubstr("saved in"));
  EXPECT_EQ(ask(), "41\n");
  EXPECT_THAT(build("$a + 1"), HasSubstr("unchanged in"));
}

TEST_F(VortexProgramsTest, WhatCannotBeBuiltIsSaidAndTheRestIsBuilt) {
  const auto good = quoted(add("good.vql", "def pure f($a: Int): Int := $a;"));
  const auto bad  = quoted(add("bad.vlace", "inc x = x + ;\n"));
  const auto half = quoted(add("half.vql", "def pure g($a: Int): Int := $a; "
                                           "def far($a) := $a + $step;"));
  const auto made = command("vortexc", "-o " + quoted(built()) + " " + bad +
                                           " " + good + " " + half + " lib:no");
  EXPECT_EQ(made.exitCode, 1);
  EXPECT_THAT(made.output,
              AllOf(HasSubstr("bad.vlace"), HasSubstr("no module \"lib:no\""),
                    HasSubstr("does not export far")));
  EXPECT_TRUE(fs::exists(built() / "good" / "ops.nodes"));
  EXPECT_TRUE(fs::exists(built() / "half" / "ops.nodes"));
  EXPECT_FALSE(fs::exists(built() / "bad"));
}

TEST_F(VortexProgramsTest, AModuleTakesThePathItIsGiven) {
  const auto file =
      quoted(add("any-name.vql", "def pure inc($a: Int): Int := $a + 1;"));
  const auto to = " -o " + quoted(built()) + " ";
  EXPECT_EQ(command("vortexc", "--module my:geo" + to + file).exitCode, 0);
  EXPECT_EQ(command("vortex",
                    "--library " + quoted(built()) + " " +
                        quoted(script("ask.icn",
                                      "import \"my:geo\" (inc)\ninc(41)\n")))
                .output,
            "42\n");
  EXPECT_EQ(command("vortexc", "--module my:geo " + file + " " + file).exitCode,
            1);
}

// A module is saved in the folder given and nowhere else.
TEST_F(VortexProgramsTest, AModuleIsNotSavedOutsideTheFolderGiven) {
  const auto file    = add("geo.vql", "def pure inc($a: Int): Int := $a + 1;");
  const auto outside = root_ / "outside";
  const auto to      = " -o " + quoted(built()) + " ";
  for (const auto &arguments :
       {"--module lib:../outside" + to + quoted(file),
        "--module 'lib:" + outside.string() + "'" + to + quoted(file),
        "--module lib:. " + to + quoted(file),
        "--module lib: " + to + quoted(file)}) {
    const auto made = command("vortexc", arguments);
    EXPECT_EQ(made.exitCode, 1) << arguments;
    EXPECT_THAT(made.output, HasSubstr("inside a folder of modules"))
        << arguments;
  }
  EXPECT_FALSE(fs::exists(outside));
  EXPECT_FALSE(fs::exists(built()));
}

// The library predicates a Prolog module uses are a module that its compiler
// adds, which no other language's program has.
TEST_F(VortexProgramsTest, ASavedModuleBringsTheLibraryItsCompilerAdds) {
  add("has.pl", "has(X, Y) :- memberchk(X, [1, 2, 3]), Y is X + 40.\n");
  const auto made =
      command("vortexc", fromLibrary() + " -o " + quoted(built()) + " lib:has");
  EXPECT_EQ(made.exitCode, 0) << made.output;
  const auto from = "--library " + quoted(built()) + " ";
  EXPECT_EQ(command("vortex",
                    from + quoted(script("ask.icn", "import \"lib:has\" (has)\n"
                                                    "has(2, _)\n")))
                .output,
            "42\n");
  EXPECT_EQ(
      command("vortex",
              from + quoted(script("ask.pl",
                                   ":- import(\"lib:has\", [has]).\n"
                                   "main :- has(2, Y), memberchk(Y, [42]),"
                                   " writeln(Y).\n")))
          .output,
      "42\n");
}

TEST_F(VortexProgramsTest, ASavedModuleIsRefusedOverTwoSourcesOfOnePath) {
  add("low.vql", "def pure inc($a: Int): Int := $a + 1;");
  add("top.icn", "import \"lib:low\" (inc)\nprocedure up(n) inc(n) end\n");
  EXPECT_EQ(
      command("vortexc", fromLibrary() + " -o " + quoted(built()) + " lib:top")
          .exitCode,
      0);
  const auto asks =
      quoted(script("ask.vql", "import \"lib:top\" (up); return up(41)"));
  const auto ask = [&] {
    return command("vortex", "--library " + quoted(built()) + " " + asks)
        .output;
  };
  EXPECT_EQ(ask(), "42\n");
  script("low.vql", "def pure inc($a: Int): Int := $a + 1;");
  script("low.pl", "inc(X, Y) :- Y is X + 1.\n");
  const auto said =
      command("vortex", "--library " + quoted(built()) + " --library " +
                            quoted(root_ / "scripts") + " " + asks)
          .output;
  EXPECT_THAT(said, AllOf(HasSubstr("low.vql"), HasSubstr("low.pl")));
}

// A module that is one value is imported as that value, not as a function.
TEST_F(VortexProgramsTest, VplcTakesAnImportedValue) {
  add("four.vql", "def base() := 4;");
  const auto asks =
      quoted(add("ask.vpl", "import 'lib:four' (base)\nbase + 1\n"));
  EXPECT_EQ(command("vortex", asks).output, "5\n");
  const auto made = command("vplc", asks);
  EXPECT_EQ(made.exitCode, 0) << made.output;
}

} // namespace
