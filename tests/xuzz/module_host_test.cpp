/**
 * @file module_host_test.cpp
 * @brief Every standalone program runs code of modules written in all six
 *        languages, found with `--with` and `--library`
 *        (apps/common/xanadu/module_host.hpp), and refuses the ones it cannot
 *        have by saying why. The calls run the real binaries under build/ as
 *        child processes, so the wiring in each `main` is what is tested.
 */
#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>

#include "../support/polyglot_callees.hpp"
#include "../support/program_run.hpp"
#include "common/xanadu/module_host.hpp"

namespace {

namespace fs = std::filesystem;
using testing::AllOf;
using testing::ElementsAre;
using testing::HasSubstr;
using testing::Not;
using xanadu::ModuleHost;
using xanadu::ModuleLanguage;

using namespace test_support::polyglot;

class ModuleHostTest : public test_support::ProgramTest {
protected:
  void addCallees() {
    for (const auto &callee : kCallees) add(callee.file, callee.source);
  }
};

TEST_F(ModuleHostTest, VqueryCallsEveryLanguage) {
  addCallees();
  for (const auto &callee : kCallees) {
    const auto ran = run("vquery", fromLibrary() + " -f",
                         importOf(callee, "import \"", "\" (") +
                             exportOf(callee) + "); " + callOf(callee));
    EXPECT_EQ(ran.exitCode, 0) << callee.name;
    EXPECT_EQ(ran.output, "42\n") << callee.name;
  }
}

TEST_F(ModuleHostTest, ViconCallsEveryLanguage) {
  addCallees();
  for (const auto &callee : kCallees) {
    const auto ran = run("vicon", fromLibrary(),
                         importOf(callee, "import \"", "\" (") +
                             exportOf(callee) + ")\n" + callOf(callee) + "\n");
    EXPECT_EQ(ran.exitCode, 0) << callee.name;
    EXPECT_EQ(ran.output, "42\n") << callee.name;
  }
}

TEST_F(ModuleHostTest, VlaceCallsEveryLanguage) {
  addCallees();
  for (const auto &callee : kCallees) {
    const std::string call = callee.form == Callee::Form::View ? "main"
                             : callee.form == Callee::Form::Predicate
                                 ? "inc 41 _"
                                 : "inc 41";
    const auto ran         = run("vlace", fromLibrary(),
                                 importOf(callee, "import \"", "\" (") +
                                     exportOf(callee) + ");\n" + call + "\n");
    EXPECT_EQ(ran.exitCode, 0) << callee.name;
    // A stream answer is a list; another VLACE module's function answers
    // its value.
    EXPECT_THAT(ran.output, AllOf(HasSubstr("42"), Not(HasSubstr("vlace:"))))
        << callee.name;
  }
}

TEST_F(ModuleHostTest, VplCallsEveryLanguage) {
  addCallees();
  for (const auto &callee : kCallees) {
    const std::string call = callee.form == Callee::Form::View ? "main"
                             : callee.form == Callee::Form::Predicate
                                 ? "41 inc _"
                                 : "inc 41";
    const auto ran         = run("vpl", fromLibrary(),
                                 importOf(callee, "import '", "' (") +
                                     exportOf(callee) + ")\n" + call + "\n");
    EXPECT_EQ(ran.exitCode, 0) << callee.name;
    EXPECT_EQ(ran.output, "42\n") << callee.name;
  }
}

TEST_F(ModuleHostTest, VprologCallsEveryLanguage) {
  addCallees();
  for (const auto &callee : kCallees) {
    const std::string goal =
        callee.form == Callee::Form::View ? "main(Y)" : "inc(41, Y)";
    const auto ran =
        run("vprolog", fromLibrary() + " -e 'ask(Y).'",
            importOf(callee, ":- import(\"", "\", [") + exportOf(callee) +
                "]).\nask(Y) :- " + goal + ".\n");
    EXPECT_EQ(ran.exitCode, 0) << callee.name;
    EXPECT_THAT(ran.output, HasSubstr("Y = 42.")) << callee.name;
  }
}

TEST_F(ModuleHostTest, ARunningAgentCallsEveryLanguage) {
  addCallees();
  for (const auto &callee : kCallees) {
    const auto source = "module app:ask\n" + importOf(callee, "import ", " (") +
                        exportOf(callee) +
                        ")\nagent Ask {\n  var found: Int := 0\n"
                        "  on Initialize { found := " +
                        callOf(callee) + " }\n}\n";
    const auto checked = run("vagent", fromLibrary() + " check", source);
    EXPECT_EQ(checked.exitCode, 0) << callee.name << ": " << checked.output;
    const auto ran = run("vagent", fromLibrary() + " run", source);
    EXPECT_EQ(ran.exitCode, 0) << callee.name;
    EXPECT_THAT(ran.output, HasSubstr("var found = 42")) << callee.name;
  }
}

TEST_F(ModuleHostTest, EveryProgramReachesTheStandardLibraryUnasked) {
  EXPECT_EQ(run("vlace", "",
                "import \"std:list\" (map);\nmap (fn x => x * 3) [1, 2]\n")
                .output,
            "[3, 6]\n");
  EXPECT_EQ(
      run("vpl", "", "import 'std:list' (reverse)\nreverse 1 2 3\n").output,
      "3 2 1\n");
  EXPECT_EQ(run("vquery", "-f",
                "import \"std:list\" (range, length); length(range(4))")
                .output,
            "4\n");
  // std:math has no list in it, and its routines run where they stand:
  // clamp's upper bound is not an operand of its first op.
  EXPECT_EQ(run("vquery", "-f",
                "import \"std:math\" (abs, max, clamp); "
                "##/+d.i%1%2%3; for $x in ##/+d.i "
                "return (max(clamp($x, 0, 2), abs(-2)) + $x)")
                .output,
            "3\n4\n5\n");
  EXPECT_EQ(run("vicon", "",
                "import \"std:math\" (abs, max, clamp)\n"
                "every write(max(1 to 3, abs(-2)))\nwrite(clamp(9, 0, 5))\n")
                .output,
            "2\n2\n3\n5\n");
  EXPECT_EQ(run("vlace", "",
                "import \"std:math\" (abs, max, clamp);\n"
                "(max 3 2, clamp 9 0 5, abs (0 - 3))\n")
                .output,
            "([3], [5], [3])\n");
  EXPECT_EQ(
      run("vpl", "", "import 'std:math' (abs max)\n(abs ¯3 1) max 2\n").output,
      "3 2\n");
  EXPECT_THAT(run("vprolog", "-e 'ask(Y).'",
                  ":- import(\"std:math\", [max]).\n"
                  "ask(Y) :- max(1, 2, Y).\n")
                  .output,
              HasSubstr("Y = 2."));
  EXPECT_THAT(run("vprolog", "-e 'ask(Y).'",
                  ":- import(\"std:list\", [length]).\n"
                  "ask(Y) :- length([a, b], Y).\n")
                  .output,
              HasSubstr("Y = 2."));
  // A shape literal is calls of the library that no import names.
  const std::string agent = "module app:ask\nagent Ask {\n"
                            "  var seen: Int := 0\n"
                            "  on Initialize {\n"
                            "    let shape := { +d.step: 2, !d.tag }\n"
                            "    seen := 42\n  }\n}\n";
  EXPECT_THAT(run("vagent", "check", agent).output, HasSubstr(": checked"));
  // The default engine's own parser has no shape literals.
  EXPECT_THAT(run("vagent", "run --engine=lineage", agent).output,
              HasSubstr("var seen = 42"));
}

TEST_F(ModuleHostTest, WhatAModuleWritesIsPrintedByEveryProgram) {
  add("say.icn",
      "procedure say(n) (write(\"hi\") & write(n) & n + 1) end\n0\n");
  add("greet.vlace", "greet n = putStrLn (\"hello \" ++ n) >> pure 5;\n0\n");
  EXPECT_EQ(
      run("vquery", fromLibrary() + " -f", "import \"lib:say\" (say); say(7)")
          .output,
      "hi\n7\n8\n");
  EXPECT_EQ(
      run("vpl", fromLibrary(), "import 'lib:greet' (greet)\ngreet 'vpl'\n")
          .output,
      "hello vpl\n5\n");
  EXPECT_THAT(run("vprolog", fromLibrary() + " -e 'ask(Y).'",
                  ":- import(\"lib:say\", [say]).\nask(Y) :- say(1, Y).\n")
                  .output,
              AllOf(HasSubstr("hi\n1\n"), HasSubstr("Y = 2.")));
  add("show.pl", "show(X, Y) :- writeln(got(X, [a, Z])), Y is X + 1.\n");
  EXPECT_THAT(
      run("vicon", fromLibrary(), "import \"lib:show\" (show)\nshow(1, _)\n")
          .output,
      AllOf(HasSubstr("got(1, [a, "), HasSubstr("])\n2\n")));
  // An agent's turn has written nothing until it finishes.
  const auto ran = run("vagent", fromLibrary() + " run",
                       "module app:ask\nimport lib:say (say)\nagent Ask {\n"
                       "  var found: Int := 0\n"
                       "  on Initialize { found := say(41) }\n}\n");
  EXPECT_EQ(ran.exitCode, 0);
  EXPECT_THAT(ran.output,
              AllOf(HasSubstr("hi\n41\n"), HasSubstr("var found = 42")));
}

TEST_F(ModuleHostTest, AnAgentCallsItsModuleOnEveryTurn) {
  // What one turn made ready is there, or made again, for the next.
  addCallees();
  const auto ran = run("vagent", fromLibrary() + " run",
                       "module app:sum\nimport lib:icon (inc)\n"
                       "event Add { amount: Int }\nagent Sum {\n"
                       "  var total: Int := 0\n"
                       "  on Add as a { total := inc(total + a.amount) }\n}\n",
                       "--send 'Add{amount: 1}' --send 'Add{amount: 2}' "
                       "--send 'Add{amount: 3}'");
  EXPECT_EQ(ran.exitCode, 0);
  EXPECT_THAT(ran.output, HasSubstr("var total = 9"));
}

TEST_F(ModuleHostTest, AModuleReachesTheOnesItImports) {
  // app -> top (VQL) -> mid (Vicon) -> low (Vprolog), each found in the
  // library as it is needed.
  add("low.pl", "inc(X, Y) :- Y is X + 1.\n");
  add("deep/mid.icn", "import \"lib:low\" (inc)\n"
                      "procedure two(n) inc(inc(n, _), _) end\ntwo(1)\n");
  add("top.vql", "import \"lib:deep/mid\" (two); def up($a) := two($a) + 1;");
  EXPECT_EQ(
      run("vquery", fromLibrary() + " -f", "import \"lib:top\" (up); up(39)")
          .output,
      "42\n");
  EXPECT_EQ(
      run("vicon", fromLibrary(), "import \"lib:top\" (up)\nup(39)\n").output,
      "42\n");
  EXPECT_EQ(run("vpl", fromLibrary(), "import 'lib:top' (up)\nup 39\n").output,
            "42\n");
  EXPECT_THAT(
      run("vlace", fromLibrary(), "import \"lib:top\" (up);\nup 39\n").output,
      HasSubstr("42"));
  EXPECT_THAT(run("vprolog", fromLibrary() + " -e 'up(39, Y).'",
                  ":- import(\"lib:top\", [up]).\n")
                  .output,
              HasSubstr("Y = 42."));
  EXPECT_THAT(run("vagent", fromLibrary() + " run",
                  "module app:ask\nimport lib:top (up)\nagent Ask {\n"
                  "  var found: Int := 0\n"
                  "  on Initialize { found := up(39) }\n}\n")
                  .output,
              HasSubstr("var found = 42"));
}

TEST_F(ModuleHostTest, ASessionCallsAModuleAgainAndAgain) {
  addCallees();
  const auto ran = run("vprolog", fromLibrary() + " -t -e 'ask(1, Y).'",
                       ":- import(\"lib:icon\", [inc]).\n"
                       "ask(X, Y) :- inc(X, Y).\n",
                       "<<'END'\nask(2, Y).\nask(41, Y).\nhalt.\nEND\n#");
  EXPECT_THAT(ran.output, AllOf(HasSubstr("Y = 2."), HasSubstr("Y = 3."),
                                HasSubstr("Y = 42.")));
}

TEST_F(ModuleHostTest, WithNamesOneFile) {
  const auto file =
      add("any-name.vql", "def pure inc($a: Int): Int := $a + 1;");
  const auto with = "--with 'my:geo=" + file.string() + "'";
  EXPECT_EQ(run("vicon", with, "import \"my:geo\" (inc)\ninc(41)\n").output,
            "42\n");
  EXPECT_EQ(
      run("vquery", with + " -f", "import \"my:geo\" (inc); inc(41)").output,
      "42\n");
}

TEST_F(ModuleHostTest, AModuleThatCannotBeHadIsNamed) {
  const std::string program = "import \"lib:geo\" (inc)\ninc(41)\n";
  // No module options at all: the refusal says which there are.
  auto ran = run("vicon", "", program);
  EXPECT_EQ(ran.exitCode, 1);
  EXPECT_THAT(ran.output, AllOf(HasSubstr("lib:geo"), HasSubstr("--with"),
                                HasSubstr("--library")));
  ran = run("vicon", fromLibrary(), program);
  EXPECT_EQ(ran.exitCode, 1);
  EXPECT_THAT(ran.output, HasSubstr("no module \"lib:geo\""));
  // Two files answer to one path.
  add("geo.vql", "def pure inc($a: Int): Int := $a + 1;");
  add("geo.pl", "inc(X, Y) :- Y is X + 1.\n");
  ran = run("vicon", fromLibrary(), program);
  EXPECT_EQ(ran.exitCode, 1);
  EXPECT_THAT(ran.output, AllOf(HasSubstr("geo.vql"), HasSubstr("geo.pl"),
                                HasSubstr("--with lib:geo=")));
}

class ModuleHostOpenTest : public ModuleHostTest {
protected:
  [[nodiscard]] std::unique_ptr<ModuleHost>
  open(const std::vector<std::string> &files = {}) {
    auto host = ModuleHost::open(
        {.files = files, .libraries = {library().string()}}, {});
    EXPECT_TRUE(host) << (host ? "" : host.error());
    return host ? std::move(*host) : nullptr;
  }
  [[nodiscard]] std::string refusalOf(const std::string &program) {
    const auto host = open();
    if (!host) return "no host";
    const auto provided = host->provide(ModuleLanguage::Vql, program);
    return provided ? std::string{} : provided.error();
  }
};

TEST_F(ModuleHostOpenTest, ACircleIsRefusedWithItsWholePath) {
  add("a.vql", "import \"lib:b\" (g); def f($a: Int) := g($a);");
  add("b.icn", "import \"lib:c\" (h)\nprocedure g(n) h(n) end\ng(1)\n");
  add("c.pl", ":- import(\"lib:a\", [f]).\nh(X, Y) :- f(X, Y).\n");
  EXPECT_EQ(refusalOf("import \"lib:a\" (f); f(1)"),
            "modules cannot import each other in a circle: \"lib:a\" imports "
            "\"lib:b\" imports \"lib:c\" imports \"lib:a\"");
}

TEST_F(ModuleHostOpenTest, AModuleThatDoesNotCompileNamesItsFile) {
  add("bad.vlace", "inc x = x + ;\n");
  EXPECT_THAT(refusalOf("import \"lib:bad\" (inc); inc(1)"),
              AllOf(HasSubstr("lib:bad"), HasSubstr("bad.vlace")));
  // An agent's own `module` line has to agree with the path.
  add("agent.vagent", "module lib:other\nevent Boot\nagent A {\n"
                      "  def inc(x: Int): Int { x + 1 }\n  on Boot { }\n}\n");
  EXPECT_THAT(refusalOf("import \"lib:agent\" (inc); inc(1)"),
              HasSubstr("`module lib:other`"));
}

TEST_F(ModuleHostOpenTest, APathStaysInsideItsLibrary) {
  std::ofstream(root_ / "outside.vql") << "def pure f($a: Int): Int := $a;";
  EXPECT_THAT(refusalOf("import \"lib:../outside\" (f); f(1)"),
              HasSubstr("no module"));
  EXPECT_THAT(
      refusalOf("import \"" + (root_ / "outside").string() + "\" (f); f(1)"),
      HasSubstr("no module"));
}

TEST_F(ModuleHostOpenTest, AVqlFileExportsTheDefsThatCanBe) {
  // `far` cannot be exported, which keeps no other def of the file from it.
  add("geo.vql", "def pure inc($a: Int): Int := $a + 1; "
                 "def far() := ##/nowhere; inc(1)");
  const auto host = open();
  ASSERT_TRUE(host);
  EXPECT_TRUE(
      host->provide(ModuleLanguage::Vql, "import \"lib:geo\" (inc); inc(1)"));
}

TEST_F(ModuleHostOpenTest, WhatAProgramMadeOutlivesALaterImport) {
  // A session's compiler keeps cells of its own in the context's arena, which
  // no handle of the context names.
  addCallees();
  const auto host = open();
  ASSERT_TRUE(host);
  auto &arena     = host->worker().arena;
  const auto mine = arena.makeCell("the program's own");
  for (const auto &callee : kCallees) {
    const auto provided = host->provide(ModuleLanguage::Vql,
                                        importOf(callee, "import \"", "\" (") +
                                            exportOf(callee) + "); ##");
    EXPECT_TRUE(provided) << (provided ? "" : provided.error());
  }
  ASSERT_TRUE(arena.contains(mine));
  EXPECT_EQ(arena.textOf(mine), "the program's own");
}

TEST_F(ModuleHostOpenTest, ABadOptionIsRefusedAtTheStart) {
  const auto refusal = [](const xanadu::ModuleOptions &options) {
    const auto host = ModuleHost::open(options, {});
    return host ? std::string{} : host.error();
  };
  const auto file = add("notes.txt", "x");
  EXPECT_THAT(refusal({.files = {"lib:geo"}, .libraries = {}}),
              HasSubstr("path=file"));
  EXPECT_THAT(refusal({.files = {"lib:geo=nowhere.vql"}, .libraries = {}}),
              HasSubstr("no such file"));
  EXPECT_THAT(refusal({.files = {"lib:geo=" + file.string()}, .libraries = {}}),
              HasSubstr("names no language"));
  EXPECT_THAT(refusal({.files = {}, .libraries = {"nowhere"}}),
              HasSubstr("no such folder"));
}

TEST(ModuleImportsTest, EveryLanguagesImportsAreRead) {
  EXPECT_THAT(xanadu::importsOf(
                  ModuleLanguage::Vql,
                  "import \"a:b\" (f); import \"c\" (g); def h() := f();"),
              ElementsAre("a:b", "c"));
  EXPECT_THAT(xanadu::importsOf(ModuleLanguage::Vpl, "import 'a:b' (f)\nf 1"),
              ElementsAre("a:b"));
  EXPECT_THAT(xanadu::importsOf(ModuleLanguage::Vlace,
                                "import \"a:b\" (f);\ng x = f x;\n"),
              ElementsAre("a:b"));
  EXPECT_THAT(
      xanadu::importsOf(ModuleLanguage::Vicon, "import \"a:b\" (f)\nf(1)"),
      ElementsAre("a:b"));
  EXPECT_THAT(xanadu::importsOf(ModuleLanguage::Vprolog,
                                ":- import(\"a:b\", [f]).\ng(X) :- f(X).\n"),
              ElementsAre("a:b"));
  EXPECT_THAT(xanadu::importsOf(ModuleLanguage::Vagent,
                                "module m\nimport a:b (f)\nagent A { }\n"),
              ElementsAre("a:b"));
}

} // namespace
