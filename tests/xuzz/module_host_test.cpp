/**
 * @file module_host_test.cpp
 * @brief Every standalone program runs code of modules written in all six
 *        languages, found by the search path
 *        (apps/common/xanadu/module_search.hpp), and refuses the ones it cannot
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
#include "common/xanadu/user_permascroll.hpp"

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

TEST_F(ModuleHostTest, AnImportIsFoundBesideItsProgram) {
  // `program` is written in root_, and no option says where geo is.
  std::ofstream(root_ / "geo.vql") << "def pure inc($a: Int): Int := $a + 1;";
  EXPECT_EQ(run("vicon", "", "import \"my:geo\" (inc)\ninc(41)\n").output,
            "42\n");
  EXPECT_EQ(run("vquery", "-f", "import \"my:geo\" (inc); inc(41)").output,
            "42\n");
  EXPECT_EQ(run("vpl", "", "import 'my:geo' (inc)\ninc 41\n").output, "42\n");
  EXPECT_EQ(run("vlace", "", "import \"my:geo\" (inc);\ninc 41\n").output,
            "[42]\n");
  EXPECT_THAT(run("vprolog", "-e 'ask(Y).'",
                  ":- import(\"my:geo\", [inc]).\nask(Y) :- inc(41, Y).\n")
                  .output,
              HasSubstr("Y = 42."));
  // An agent that imports a module runs on the engine that loads them.
  EXPECT_THAT(run("vagent", "run",
                  "module app:ask\nimport my:geo (inc)\nagent Ask {\n"
                  "  var found: Int := 0\n"
                  "  on Initialize { found := inc(41) }\n}\n")
                  .output,
              HasSubstr("var found = 42"));
}

TEST_F(ModuleHostTest, AModuleThatCannotBeHadIsNamed) {
  const std::string program = "import \"lib:geo\" (inc)\ninc(41)\n";
  // The refusal says where it was looked for, and how to say where it is.
  auto ran = run("vicon", "", program);
  EXPECT_EQ(ran.exitCode, 1);
  EXPECT_THAT(ran.output,
              AllOf(HasSubstr("no module \"lib:geo\""),
                    HasSubstr(root_.string()), HasSubstr("--library"),
                    HasSubstr("VORTEX_PATH")));
  ran = run("vicon", fromLibrary(), program);
  EXPECT_EQ(ran.exitCode, 1);
  EXPECT_THAT(ran.output, HasSubstr(library().string()));
  // Two files of one folder answer to one path.
  add("geo.vql", "def pure inc($a: Int): Int := $a + 1;");
  add("geo.pl", "inc(X, Y) :- Y is X + 1.\n");
  ran = run("vicon", fromLibrary(), program);
  EXPECT_EQ(ran.exitCode, 1);
  EXPECT_THAT(ran.output, AllOf(HasSubstr("geo.vql"), HasSubstr("geo.pl")));
  // Its extension says which is meant.
  EXPECT_EQ(
      run("vicon", fromLibrary(), "import \"lib:geo.pl\" (inc)\ninc(41, _)\n")
          .output,
      "42\n");
}

class ModuleHostOpenTest : public ModuleHostTest {
protected:
  [[nodiscard]] std::unique_ptr<ModuleHost> open() {
    auto host = ModuleHost::open({.libraries = {library().string()}}, {});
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
  EXPECT_THAT(refusal({.libraries = {"nowhere"}}), HasSubstr("no such folder"));
  EXPECT_THAT(refusal({.grants = {"lib:geo"}}), HasSubstr("path=service"));
  // A folder of the environment need not be there, as in PATH.
  EXPECT_EQ(refusal({.environment = {"nowhere"}}), "");
}

TEST_F(ModuleHostOpenTest, TwoFilesAtOnePathAreNotOneModule) {
  // Each importer has a `low` of its own beside it.
  add("a/low.vql", "def low($n: Int) := 1;");
  add("a/top.vql", "import \"lib:low\" (low); def a($n: Int) := low($n);");
  add("b/low.vql", "def low($n: Int) := 2;");
  add("b/top.vql", "import \"lib:low\" (low); def b($n: Int) := low($n);");
  EXPECT_THAT(refusalOf("import \"lib:a/top\" (a); import \"lib:b/top\" (b); "
                        "a(1)"),
              AllOf(HasSubstr("\"lib:low\" is "), HasSubstr("a/low.vql"),
                    HasSubstr("b/low.vql")));
  EXPECT_EQ(refusalOf("import \"lib:b/top\" (b); b(1)"), "");
}

// -- Saving (ModuleHost::save) ------------------------------------------------

class ModuleSaveTest : public ModuleHostOpenTest {
protected:
  [[nodiscard]] fs::path saved(const std::string_view name) const {
    return root_ / "saved" / name;
  }
  /// Builds the module at @p path from the library and saves it as @p name:
  /// "saved", "unchanged", or why not.
  std::string save(const std::string &path, const std::string_view name) {
    const auto host = open();
    if (!host) return "no host";
    if (const auto provided = host->provideModule(path); !provided)
      return provided.error();
    const auto done = host->save(path, saved(name));
    return !done ? done.error() : *done ? "saved" : "unchanged";
  }
  /// What a program that finds only the saved modules is refused for.
  [[nodiscard]] std::string fromSaved(const std::string &program) const {
    auto host =
        ModuleHost::open({.libraries = {(root_ / "saved").string()}}, {});
    if (!host) return host.error();
    const auto provided = (*host)->provide(ModuleLanguage::Vql, program);
    return provided ? std::string{} : provided.error();
  }
};

TEST_F(ModuleSaveTest, SavingWhatHasNotChangedWritesNothing) {
  add("geo.vql", "def pure inc($a: Int): Int := $a + 1;");
  EXPECT_EQ(save("lib:geo", "geo"), "saved");
  const auto text = [] {
    return xanadu::PermascrollRegistry::instance().defaultUser()->size();
  };
  const auto before = text();
  EXPECT_EQ(save("lib:geo", "geo"), "unchanged");
  // A comment changes the file and not the module.
  add("geo.vql", "// next\ndef pure inc($a: Int): Int := $a + 1;");
  EXPECT_EQ(save("lib:geo", "geo"), "unchanged");
  EXPECT_EQ(text(), before);
  add("geo.vql", "def pure inc($a: Int): Int := $a + 2;");
  EXPECT_EQ(save("lib:geo", "geo"), "saved");
  EXPECT_EQ(fromSaved("import \"lib:geo\" (inc); inc(1)"), "");
}

TEST_F(ModuleSaveTest, AnotherModulesFolderIsLeftAlone) {
  add("geo.vql", "def pure inc($a: Int): Int := $a + 1;");
  add("other.vql", "def pure dec($a: Int): Int := $a + 3;");
  EXPECT_EQ(save("lib:geo", "geo"), "saved");
  EXPECT_THAT(save("lib:other", "geo"), HasSubstr("it holds something else"));
  EXPECT_EQ(save("lib:geo", "geo"), "unchanged");
}

TEST_F(ModuleSaveTest, ASavedModuleIsOfOneVersionOfWhatItImports) {
  add("low.vql", "def pure inc($a: Int): Int := $a + 1;");
  add("top.vql", "import \"lib:low\" (inc); def up($a: Int) := inc($a);");
  EXPECT_EQ(save("lib:top", "top"), "saved");
  // What it was saved over came with it.
  EXPECT_EQ(fromSaved("import \"lib:top\" (up); up(1)"), "");
  EXPECT_EQ(save("lib:low", "low"), "saved");
  EXPECT_EQ(fromSaved("import \"lib:top\" (up); up(1)"), "");
  // The one it imports is saved again, changed, and it is not.
  add("low.vql", "def pure inc($a: Int): Int := $a + 2;");
  EXPECT_EQ(save("lib:low", "low"), "saved");
  EXPECT_THAT(
      fromSaved("import \"lib:top\" (up); up(1)"),
      AllOf(HasSubstr("another version of \"lib:low\""), HasSubstr("vortexc")));
  EXPECT_EQ(save("lib:top", "top"), "saved");
  EXPECT_EQ(fromSaved("import \"lib:top\" (up); up(1)"), "");
}

// -- The search (ModuleSearch) ------------------------------------------------

class ModuleSearchTest : public ModuleHostTest {
protected:
  void SetUp() override {
    ModuleHostTest::SetUp();
    for (const auto *folder : {"own", "first", "second"})
      fs::create_directories(library() / folder);
  }
  [[nodiscard]] std::string find(const std::string &path) const {
    const xanadu::ModuleSearch search{
        {library() / "first", library() / "second"}};
    const auto found = search.find(path, library() / "own");
    return found ? found->lexically_relative(library()).generic_string()
                 : found.error();
  }
};

TEST_F(ModuleSearchTest, TheFirstFolderWithTheSourceWins) {
  add("second/geo.vql", "");
  EXPECT_EQ(find("lib:geo"), "second/geo.vql");
  add("first/geo.pl", "");
  EXPECT_EQ(find("lib:geo"), "first/geo.pl");
  add("own/geo.icn", "");
  EXPECT_EQ(find("lib:geo"), "own/geo.icn");
  EXPECT_EQ(find("geo"), "own/geo.icn");
  add("second/deep/geo.vicon", "");
  EXPECT_EQ(find("lib:deep/geo"), "second/deep/geo.vicon");
}

TEST_F(ModuleSearchTest, ASourceIsTakenBeforeAnySavedModule) {
  add("first/geo/ops.nodes", "");
  EXPECT_EQ(find("lib:geo"), "first/geo");
  add("second/geo.vql", "");
  EXPECT_EQ(find("lib:geo"), "second/geo.vql");
}

TEST_F(ModuleSearchTest, WhatIsNotAModuleIsNotFound) {
  // A folder is a module only when one was saved in it.
  add("first/geo/notes.txt", "");
  EXPECT_THAT(find("lib:geo"), HasSubstr("no module \"lib:geo\""));
  add("first/notes.txt", "");
  EXPECT_THAT(find("lib:notes.txt"), HasSubstr("no module"));
  add("second/geo.vql", "");
  EXPECT_THAT(find("lib:../second/geo"), HasSubstr("no module"));
  EXPECT_THAT(find("lib:"), HasSubstr("no module"));
}

TEST_F(ModuleSearchTest, AFilesPathIsItsPlaceInTheFolders) {
  const xanadu::ModuleSearch search{{library() / "first"}};
  EXPECT_EQ(search.pathOf(add("first/deep/mid.icn", "")), "lib:deep/mid");
  EXPECT_EQ(search.pathOf(add("second/deep/mid.icn", "")), "lib:mid");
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
