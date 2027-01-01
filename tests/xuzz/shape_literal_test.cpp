/**
 * @file shape_literal_test.cpp
 * @brief The shape and dimension literals of the languages other than VQL
 *        (shape_literal.hpp), held to VQL's own, cell for cell.
 */
#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "../support/module_jobs.hpp"
#include "../support/shape_text.hpp"
#include "common/xanadu/shape_literal.hpp"

namespace zigzag::vortex::mesh {
namespace {

using testing::Contains;
using testing::HasSubstr;
using testing::IsEmpty;
using testing::Not;

/// A language with literals of its own.
struct Writer {
  Frontend language;
  std::string_view name;
  /// What stands between two rules.
  std::string_view separator{", "};
};
constexpr Writer kWriters[]{
    {Frontend::Vicon, "Vicon"},   {Frontend::Vprolog, "Vprolog"},
    {Frontend::Vlace, "VLACE"},   {Frontend::Vpl, "VPL", "; "},
    {Frontend::Vagent, "VAgent"},
};

class ShapeLiteralTest : public ModuleJobs {
protected:
  /// A program that answers the value of the expression @p literal of
  /// @p language, and the language it is in. A run of Vicon and Vprolog gives
  /// its cells back when it ends and an agent has an arena of its own, so
  /// theirs are modules that a VLACE program calls.
  std::pair<Frontend, std::string> program(const Frontend language,
                                           const std::string &literal) {
    const auto module = [&](const std::string_view file,
                            const std::string &source) {
      add(file, source);
      this->file("lib:made");
      std::filesystem::remove(library_ / file);
      return std::pair{Frontend::Vlace,
                       std::string{"import \"lib:made\" (made \"Int"} +
                           (language == Frontend::Vprolog ? " _" : "") +
                           " -> _\");\nmade 1" +
                           (language == Frontend::Vprolog ? " _" : "") + "\n"};
    };
    switch (language) {
    case Frontend::Vquery:
      return {language, std::format("let $made := {} return $made", literal)};
    case Frontend::Vicon:
      return module("made.icn",
                    std::format("procedure made(n) {} end\n0\n", literal));
    case Frontend::Vprolog:
      return module("made.pl", std::format("made(_, {}).\n", literal));
    case Frontend::Vagent:
      return module("made.vagent",
                    std::format("module lib:made\nevent Boot\nagent A {{\n"
                                "  def made(n: Int): Cell {{ {} }}\n"
                                "  on Boot {{ }}\n}}\n",
                                literal));
    default:
      return {language, literal + "\n"};
    }
  }

  /// What the rules of each shape say that is there once @p literal has run:
  /// the one it answers and the ones that went into it.
  std::vector<std::string> shapesOf(const Frontend language,
                                    const std::string &literal) {
    const auto [runs, source] = program(language, literal);
    const auto answer = evaluate(xanadu::frontend_runner::sourceRoutes(), runs,
                                 source, kJobBudget, fold_.get(), &store_, {});
    if (!answer) return {"error: " + answer.error()};
    const auto &core  = answer->context->core;
    const auto &arena = core.arena();
    const auto shaped = core.findDimension(shapeMarkerDimension);
    std::vector<std::string> out;
    for (std::uint32_t i = 0; shaped && i < arena.cellCount(); ++i)
      if (const auto cell = ArenaManifold::refOf(i);
          arena.contains(cell) && arena.linked(cell, *shaped, DimVector::POS)) {
        auto &text = out.emplace_back();
        for (const auto &rule : test_support::shapeRules(core, cell))
          text += rule + "\n";
      }
    return out;
  }
  /// The one shape VQL makes for @p literal, or the last of the ones it needs.
  std::string vqlShape(const std::string &literal) {
    const auto shapes = shapesOf(Frontend::Vquery, literal);
    EXPECT_THAT(shapes, Not(IsEmpty())) << literal;
    return shapes.empty() ? "none" : shapes.back();
  }
  /// @p rules in braces, as @p writer sets them apart.
  static std::string braces(const Writer &writer,
                            const std::vector<std::string_view> &rules) {
    std::string out;
    for (const auto rule : rules)
      out += (out.empty() ? "{ " : std::string{writer.separator}) +
             std::string{rule};
    return out + " }";
  }
};

TEST(DimensionLiteralTest, NamesJoinedByDotsAfterASignOrNone) {
  using xanadu::dimensionLiteralLength;
  EXPECT_EQ(dimensionLiteralLength("d.step"), 6U);
  EXPECT_EQ(dimensionLiteralLength("-d.step, 2"), 7U);
  EXPECT_EQ(dimensionLiteralLength("~d.a.b_2.c"), 10U);
  EXPECT_EQ(dimensionLiteralLength("+d.1"), 4U);
  EXPECT_EQ(dimensionLiteralLength("d.a. b"), 3U);
  EXPECT_EQ(dimensionLiteralLength("d.a.\nnext."), 3U);
  for (const auto other :
       {"", "d", "d.", "d. x", "d .x", "- d.x", "--d.x", "do.x", "!d.x", "+"})
    EXPECT_EQ(dimensionLiteralLength(other), 0U) << other;
}

TEST_F(ShapeLiteralTest, EveryLanguageMakesTheCellsVqlMakes) {
  const std::vector<std::vector<std::string_view>> shapes{
      {"+d.tag"},
      {"-d.tag"},
      {"~d.tag"},
      {"!d.tag"},
      {"!-d.tag"},
      {"*"},
      {"!*"},
      {"+d.tag: 2"},
      {"-d.tag: \"red\""},
      {"+d.tag ?: 7"},
      {"-d.tag ?: \"green\""},
      {"+d.tag: 2", "!d.x", "~d.y", "-d.z ?: 4", "*"},
      {"!*", "+d.a.b", "+d.c_1", "-d.2"},
      {"d.x <=> d.tag"},
      {"+d.tag := 2"},
      {"-d.tag := \"red\""},
      {"d.x <=> d.a.b", "+d.tag", "+d.n := 4", "-d.z ?: 4", "*"},
  };
  for (const auto &rules : shapes) {
    const auto vql = vqlShape(braces({Frontend::Vquery, "VQL"}, rules));
    for (const auto &writer : kWriters)
      EXPECT_THAT(shapesOf(writer.language, braces(writer, rules)),
                  Contains(vql))
          << writer.name << " " << braces(writer, rules);
  }
}

TEST_F(ShapeLiteralTest, AShapeStandsInAShape) {
  const auto nested = vqlShape("{ +d.tag: { +d.sub: 3, !d.x }, !d.y }");
  const auto added  = vqlShape("{ +d.sub: 3, !d.x, !d.y }");
  for (const auto &writer : kWriters) {
    const auto inner  = braces(writer, {"+d.sub: 3", "!d.x"});
    const auto tagged = "+d.tag: " + inner;
    EXPECT_THAT(shapesOf(writer.language, braces(writer, {tagged, "!d.y"})),
                Contains(nested))
        << writer.name;
    // One that is no rule's value adds its rules.
    EXPECT_THAT(shapesOf(writer.language, braces(writer, {inner, "!d.y"})),
                Contains(added))
        << writer.name;
  }
}

TEST_F(ShapeLiteralTest, ARuleGoesOnOverLines) {
  const auto vql = vqlShape("{ +d.tag: 2, !d.x, +d.y ?: 7 }");
  for (const auto &writer : kWriters) {
    const auto lines =
        braces(writer, {"\n+d.tag\n:\n2\n", "\n!d.x\n", "\n+d.y\n?: 7\n"});
    EXPECT_THAT(shapesOf(writer.language, lines), Contains(vql)) << writer.name;
  }
}

TEST_F(ShapeLiteralTest, ADimensionIsAValue) {
  // Without a sign, or with +, it is the dimension's own cell; - and ~ give
  // the way along it too, as a path of one step.
  for (const auto &writer : kWriters) {
    const auto valued = [&](const std::string_view value) {
      return shapesOf(writer.language, std::format("{{ +d.v: {} }}", value));
    };
    EXPECT_THAT(valued("d.tag"), Contains("d.v 'dim' no no 1 'd.tag' edge\n"))
        << writer.name;
    EXPECT_THAT(valued("+d.tag"), Contains("d.v 'dim' no no 1 'd.tag' edge\n"))
        << writer.name;
    EXPECT_THAT(valued("-d.tag"),
                Contains("d.v 'dim' no no 1 - edge via /-d.tag\n"))
        << writer.name;
    EXPECT_THAT(valued("~d.a.b"),
                Contains("d.v 'dim' no no 1 - edge via /~d.a.b\n"))
        << writer.name;
  }
}

/// The program @p body of @p language, with the routines it needs.
std::string withLibrary(const Frontend language, const std::string_view body) {
  switch (language) {
  case Frontend::Vquery:
    return std::format("import \"std:shape\" (apply, holds, reach, step); "
                       "import \"sys:array\" (iota); {}",
                       body);
  case Frontend::Vicon:
    return std::format("import \"std:shape\" (apply, holds, reach, step)\n"
                       "import \"sys:array\" (iota)\n{}\n",
                       body);
  case Frontend::Vprolog:
    return std::format(
        ":- import(\"std:shape\", [apply, holds, reach, step]).\n"
        ":- import(\"sys:array\", [as(iota, iota, "
        "\"Int -> _\")]).\n{}\n",
        body);
  case Frontend::Vlace:
    return std::format("import \"std:shape\" (apply \"_ _ -> _\", holds, "
                       "reach, step);\n"
                       "import \"sys:array\" (iota \"Int -> _\");\n{}\n",
                       body);
  case Frontend::Vpl:
    return std::format("import 'std:shape' (apply holds reach step)\n"
                       "import 'sys:array' (iota 'Int -> _')\n{}\n",
                       body);
  default:
    return std::format("module app:ask\nimport std:shape (apply \"_ _ -> _\", "
                       "holds, reach \"_ _ -> Int\", step)\n"
                       "import sys:array (iota \"Int -> _\")\n{}\n",
                       body);
  }
}

/// A value and a default a shape's rules give a cell, from every language: 7
/// is there, so 8 takes its place and the default 9 does not; along d.b
/// nothing is there, so the default is.
TEST_F(ShapeLiteralTest, EveryLanguageGivesDefaultsAndOverrides) {
  struct Program {
    Frontend language;
    /// Its text, with the last shape and the dimension to look along.
    std::string_view text;
  };
  constexpr Program programs[]{
      {Frontend::Vquery, "let $c := apply(iota(1), {{ +d.a: 7 }}) "
                         "return reach(apply($c, {0}), step(\"d.{1}\"))"},
      {Frontend::Vicon,
       "reach(apply(apply(iota(1), {{ +d.a: 7 }}), {0}), step(d.{1}))"},
      {Frontend::Vprolog,
       "ask(Y) :- iota(1, C), apply(C, {{ +d.a: 7 }}, D), apply(D, {0}, E), "
       "step(d.{1}, P), reach(E, P, Y).\n?- ask(Y)."},
      {Frontend::Vlace,
       "case reach (apply (apply (iota 1) {{ +d.a: 7 }}) {0}) (step d.{1}) of "
       "[] => \"nothing\" ; x : _ => x"},
      {Frontend::Vpl,
       "reach[apply[apply[iota[1]; {{ +d.a: 7 }}]; {0}]; step[d.{1}]]"},
      {Frontend::Vagent,
       "agent Ask {{\n  var got: Int := 0\n  on Initialize {{ got := "
       "reach(apply(apply(iota(1), {{ +d.a: 7 }}), {0}), step(d.{1})) "
       "}}\n}}"},
  };
  for (const auto &[language, text] : programs)
    for (const auto &[shape, dimension, answer] : {
             std::tuple{"{ +d.a ?: 9 }", "a", "7"},
             {"{ +d.a: 8 }", "a", "8"},
             {"{ +d.b ?: 9 }", "b", "9"},
             {"{ +d.b: 8 }", "b", "8"},
         }) {
      const auto source = withLibrary(
          language,
          std::vformat(text, std::make_format_args(shape, dimension)));
      if (const std::string_view wanted = answer; !wanted.empty())
        EXPECT_EQ(plain(ask(language, source)), wanted) << source;
    }
}

/// A name of a language that keeps values in cells of its own stands for the
/// cell a call answered, links and all, until it is given another value.
TEST_F(ShapeLiteralTest, ANameKeepsTheLinksOfTheCellACallAnswered) {
  struct Program {
    Frontend language;
    std::string_view text;
    std::string_view answer;
  };
  constexpr Program programs[]{
      {Frontend::Vicon, "c := apply(iota(1), { +d.x: 7 })\nreach(c, step(d.x))",
       "7"},
      {Frontend::Vicon,
       "procedure f(c) holds(c, { +d.step: 2 }) end\nf(iota(4))", "true"},
      {Frontend::Vicon,
       "holds(if 1 = 1 then iota(4) else iota(2), { +d.step: 2 })", "true"},
      {Frontend::Vicon,
       "c := iota(4)\ne := c\nc := 9\nholds(e, { +d.step: 2 })", "true"},
      // A sum of its content is a new value, and so is another number.
      {Frontend::Vicon, "c := iota(4)\nc := c + 0\nholds(c, { +d.step: 2 })",
       "false"},
      {Frontend::Vicon, "c := iota(4)\nc := 1\nholds(c, { +d.step: 2 })",
       "false"},
      // What a routine links is there for every copy.
      {Frontend::Vicon,
       "c := iota(1)\nl := apply(c, { *, +d.x: 7 })\nreach(c, step(d.x))", "7"},
      {Frontend::Vicon,
       "c := delay apply(iota(1), { +d.x: 7 })\nreach(c, step(d.x)) + c", "8"},
      {Frontend::Vlace, "let c = iota 4 in holds c { +d.step: 2 }", "true"},
      {Frontend::Vlace, "let f = fn c => holds c { +d.step: 2 } in f (iota 4)",
       "true"},
      {Frontend::Vlace,
       "case [iota 4, iota 1] of a : b => (if holds a { +d.step: 2 } then "
       "\"yes\" else \"no\") ; [] => \"none\"",
       "yes"},
      {Frontend::Vlace, "let c = iota 4 in holds (c + 0) { +d.step: 2 }",
       "false"},
      {Frontend::Vpl, "c ← iota[4]\nholds[c; { +d.step: 2 }]", "1"},
      {Frontend::Vpl, "c ← iota[4]\ne ← c + 0\nholds[e; { +d.step: 2 }]", "0"},
      {Frontend::Vpl, "c ← apply[iota[1]; { +d.x: 7 }]\nreach[c; step[d.x]]",
       "7"},
      {Frontend::Vagent,
       "agent Ask {\n  var got: Int := 0\n  on Initialize { let c := "
       "iota(4)\n got := holds(c, { +d.step: 2 }) }\n}",
       "1"},
  };
  for (const auto &[language, text, answer] : programs) {
    const auto source = withLibrary(language, text);
    EXPECT_EQ(plain(ask(language, source)), answer) << source;
  }
}

/// The links a cell has cross from module to module with it, through a
/// language that keeps it in a cell of its own.
TEST_F(ShapeLiteralTest, TheLinksCrossThroughAModuleThatKeepsTheCell) {
  add("keep.icn", "import \"std:shape\" (apply)\n"
                  "import \"sys:array\" (iota)\n"
                  "procedure keep(c) { e := c; e } end\n"
                  "procedure give(n) apply(iota(1), { +d.x: n }) end\n0\n");
  file("lib:keep");
  add("hold.vlace", "hold c = let e = c in e;\n");
  file("lib:hold");
  add("same.pl", "same(C, C).\n");
  file("lib:same");
  std::filesystem::remove(library_ / "keep.icn");
  std::filesystem::remove(library_ / "hold.vlace");
  std::filesystem::remove(library_ / "same.pl");
  const Case cases[]{
      {Frontend::Vquery,
       "import \"std:shape\" (holds, has_value); import \"sys:array\" (iota); "
       "import \"lib:keep\" (keep); "
       "return holds(keep(iota(4)), has_value(\"d.step\", 2))",
       "true"},
      {Frontend::Vquery,
       "import \"std:shape\" (holds, has_value); import \"sys:array\" (iota); "
       "import \"lib:hold\" (hold); "
       "return holds(hold(iota(4)), has_value(\"d.step\", 2))",
       "true"},
      {Frontend::Vicon,
       "import \"std:shape\" (holds)\nimport \"sys:array\" (iota)\n"
       "import \"lib:same\" (same)\n"
       "holds(same(iota(4), _), { +d.step: 2 })",
       "true"},
      {Frontend::Vquery,
       "import \"lib:hold\" (hold); import \"sys:array\" (iota); "
       "return hold(iota(4))/+d.step",
       "2 3 4"},
  };
  expectAll(cases);
}

/// A call that gathers its callee's answers undoes what the callee made to
/// find the next one. The cells it linked are answered again, linked as they
/// were when each was answered.
TEST_F(ShapeLiteralTest, GatheredAnswersKeepTheirLinks) {
  add("made.icn",
      "import \"std:shape\" (apply, reach, step)\n"
      "import \"sys:array\" (iota)\n"
      "procedure one(n) apply(iota(1), { +d.x: n }) end\n"
      "procedure many(n) apply(iota(1), { +d.x: 1 to n }) end\n"
      "procedure moves(n) { c := iota(1); apply(c, { +d.x: 1 to n }) } end\n"
      "procedure walk(n) { c := iota(n); c | reach(c, step(d.step)) } end\n"
      "procedure back(n) { c := iota(3); "
      "(e := (c | reach(c, step(d.step)))) & apply(e, { *, +d.x: 1 to n }) } "
      "end\n"
      "procedure far(n) { c := iota(3); (e := reach(c, step(d.step))) & "
      "(c | (apply(e, { *, +d.x: 1 to n }) & c)) } end\n"
      "procedure ring() { c := iota(2); reach(c, step(d.step)) | c | "
      "reach(c, step(d.step)) | apply(c, { *, +d.z: 4 }) | "
      "reach(c, step(d.step)) } end\n"
      "procedure under(c) apply(iota(1), { +d.up: c }) end\n"
      "procedure on(c) apply(c, { *, +d.x: 7 }) end\n0\n");
  file("lib:made");
  add("told.pl", ":- import(\"std:shape\", [apply]).\n"
                 ":- import(\"sys:array\", [as(iota, iota, \"Int -> _\")]).\n"
                 "one(N, C) :- iota(1, A), apply(A, { +d.x: N }, C).\n"
                 "some(C) :- one(1, C).\nsome(C) :- one(2, C).\n"
                 "pair(N, p(C, D)) :- one(N, C), M is N + 1, one(M, D).\n"
                 "all(L) :- findall(C, some(C), L).\n");
  file("lib:told");
  std::filesystem::remove(library_ / "made.icn");
  std::filesystem::remove(library_ / "told.pl");
  const auto vql = [](const std::string_view names,
                      const std::string_view body) {
    return withLibrary(Frontend::Vquery, std::format("{}; {}", names, body));
  };
  const auto made = [&](const std::string_view name,
                        const std::string_view body) {
    return vql(std::format("import \"lib:made\" ({})", name), body);
  };
  const auto one    = made("one", "return one(5)/+d.x");
  const auto many   = made("many", "return many(3)/+d.x");
  const auto moves  = made("moves", "return moves(3)/+d.x");
  const auto walk   = made("walk", "return walk(4)/+d.step");
  const auto length = made("walk", "return count(walk(3000))");
  // What was written since the last answer was given is seen in the next.
  const auto back = made("back", "return back(2)/+d.x");
  const auto far  = made("far", "return far(2)/+d.step/+d.x");
  const auto ring = made("ring", "return ring()/+d.z");
  // A cell from before the call is linked to the one the call made, and what
  // the call changed about it is undone.
  const auto under = made("under", "return under(iota(1))/+d.up/-d.up");
  const auto on    = made("on", "return on(iota(1))/+d.x");
  const auto some  = vql("import \"lib:told\" (some)", "return some(_)/+d.x");
  const Case cases[]{
      {Frontend::Vquery, one, "5"},
      {Frontend::Vquery, many, "1 2 3"},
      {Frontend::Vquery, moves, "1 2 3"},
      {Frontend::Vquery, walk, "2 3 4 3 4 4"},
      {Frontend::Vquery, length, "3000"},
      {Frontend::Vquery, back, "1 2 1 2 1 2"},
      {Frontend::Vquery, far, "1 2 1 2"},
      {Frontend::Vquery, ring, "4"},
      {Frontend::Vquery, under, "1"},
      {Frontend::Vquery, on, ""},
      {Frontend::Vquery, some, "1 2"},
      {Frontend::Vlace,
       "import \"lib:made\" (one \"Int -> _\");\n"
       "import \"std:shape\" (holds);\nholds (one 5) { +d.x: 5 }\n",
       "true"},
      {Frontend::Vpl,
       "import 'lib:made' (many)\nimport 'std:shape' (reach step)\n"
       "reach[many[3]; step[d.x]]\n",
       "1 2 3"},
      {Frontend::Vprolog,
       ":- import(\"lib:told\", [pair]).\n:- import(\"std:shape\", "
       "[holds]).\n?- pair(5, p(A, B)), holds(A, { +d.x: 5 }, true), "
       "holds(B, { +d.x: 6 }, Y).\n",
       "true"},
      {Frontend::Vprolog,
       ":- import(\"lib:told\", [all]).\n:- import(\"std:shape\", "
       "[holds]).\n?- all([A, B]), holds(A, { +d.x: 1 }, true), "
       "holds(B, { +d.x: 2 }, Y).\n",
       "true"},
  };
  expectAll(cases);
}

/// A logic variable bound to a cell is no link of it: a shape does not see
/// one, and one that is closed does not cut it.
TEST_F(ShapeLiteralTest, AClosedShapeLeavesTheVariableBoundToTheCell) {
  const auto held = [](const std::string_view body) {
    return withLibrary(Frontend::Vprolog, body);
  };
  const auto kept = held("ask(C) :- iota(1, C), "
                         "apply(C, { +d.x: 7, -d.back: 5 }, _).\n?- ask(Y).");
  const auto back =
      held("ask(Y) :- iota(1, C), apply(C, { +d.x: 7, -d.back: 5 }, _), "
           "reach(C, -d.back, Y).\n?- ask(Y).");
  const auto none =
      held("ask(Y) :- iota(1, C), holds(C, { !* }, Y).\n?- ask(Y).");
  constexpr auto prolog = Frontend::Vprolog;
  const Case cases[]{
      {prolog, kept, "1"}, {prolog, back, "5"}, {prolog, none, "true"}};
  expectAll(cases);
}

/// A dimension stands for the path of one step along it.
TEST_F(ShapeLiteralTest, ReachTakesADimension) {
  constexpr std::pair<Frontend, std::string_view> programs[]{
      {Frontend::Vquery, "return reach(apply(iota(1), { +d.x: 7 }), \"d.x\")"},
      {Frontend::Vicon, "reach(apply(iota(1), { +d.x: 7 }), d.x)"},
      {Frontend::Vprolog, "ask(Y) :- iota(1, C), apply(C, { +d.x: 7 }, D), "
                          "reach(D, d.x, Y).\n?- ask(Y)."},
      {Frontend::Vlace, "case reach (apply (iota 1) { +d.x: 7 }) d.x of "
                        "[] => 0 ; x : _ => x"},
      {Frontend::Vpl, "reach[apply[iota[1]; { +d.x: 7 }]; d.x]"},
      {Frontend::Vagent,
       "agent Ask {\n  var got: Int := 0\n  on Initialize { got := "
       "reach(apply(iota(1), { +d.x: 7 }), d.x) }\n}"},
  };
  for (const auto &[language, text] : programs) {
    const auto source = withLibrary(language, text);
    EXPECT_EQ(plain(ask(language, source)), "7") << source;
  }
  for (const std::string_view other : {"{ +d.x }", "5", "\"\""})
    EXPECT_THAT(ask(Frontend::Vicon,
                    withLibrary(Frontend::Vicon,
                                std::format("reach(iota(1), {})", other))),
                HasSubstr("error: "))
        << other;
}

/// What each language's own grammar makes of the braces and of the names.
TEST_F(ShapeLiteralTest, ViconBracesAreABlockOrAShape) {
  constexpr auto icon = Frontend::Vicon;
  const auto held     = [](const std::string_view body) {
    return withLibrary(Frontend::Vicon, body);
  };
  // Every line of a shape may be one of its own, and `d` stays a variable's.
  const auto lines =
      held("d := 5\ns := {\n  +d.step: 2,\n  !d.tag\n}\nholds(iota(4), s) & d");
  const auto made  = held("procedure s(v) { +d.step: v } end\n"
                           "if holds(iota(4), s(2)) then { 1; 2 } else { 3 }");
  const auto other = held("holds(iota(4), { +d.step: 3 })");
  const Case cases[]{
      {icon, "{ 1; 2 }", "2"},
      {icon, "{ -1; 5 }", "5"},
      {icon, "d := 4\nd-1", "3"},
      {icon, "x := 1\n+d.step", "d.step"},
      {icon, lines, "5"},
      {icon, made, "2"},
      {icon, other, "false"},
      {icon, "s := { +d.a }\n{ s, { +d.b } }", "<shape>"},
      {icon, "{ +d.a; +d.b }",
       "error: expected ',' or '}' after a shape rule, got 'Dimension'"},
  };
  expectAll(cases);
}

TEST_F(ShapeLiteralTest, VprologKeepsItsAtomAndItsTerms) {
  constexpr auto prolog = Frontend::Vprolog;
  const auto held       = [](const std::string_view body) {
    return withLibrary(Frontend::Vprolog, body);
  };
  // A literal is made where its goal runs, so it sees what that has bound.
  const auto each =
      held("ask(L) :- iota(4, C), findall(V, (member(V, [1, 2, 3]), "
           "holds(C, { +d.step: V }, true)), L).\n?- ask(L).");
  const auto unless = held("ask(Y) :- iota(4, C), "
                           "( \\+ holds(C, { +d.step: 3 }, true) -> Y = yes "
                           "; Y = no ).\n?- ask(Y).");
  const auto given  = held("two(C, { +d.step: V }) :- V = 2.\n"
                            "ask(V) :- iota(4, C), two(C, S), "
                            "holds(C, S, V).\n?- ask(V).");
  const auto head   = held("wanted(V, { +d.step: V, !d.tag }).\n"
                             "ask(Y) :- iota(4, C), wanted(2, S), "
                             "holds(C, { S, !d.x }, Y).\n?- ask(Y).");
  const Case cases[]{
      {prolog, "p(d).\nq(X) :- X = d.\n?- p(X), q(X).", "d"},
      {prolog, "?- X = {a, b}.", "{}(,(a, b))"},
      {prolog, "?- X = {a, !}.", "{}(,(a, !))"},
      {prolog, "?- X = f(d.a.b, 3).", "f(d.a.b, 3)"},
      {prolog, each, ".(2, [])"},
      {prolog, unless, "yes"},
      {prolog, head, "true"},
      {prolog, "?- findall({ +d.step: V }, member(V, [1, 2]), L).",
       ".(<shape>, .(<shape>, []))"},
      {prolog, "?- bagof({ +d.step: V }, member(V, [1, 2]), L).",
       ".(<shape>, .(<shape>, []))"},
      {prolog, "?- S = { +d.step: 1 }, setof(V, member(V, [2, 1]), L).",
       ".(1, .(2, []))"},
      {prolog, "{ +d.a }.\n?- true.",
       "error: a shape or a dimension is a value, not a predicate"},
  };
  expectAll(cases);
}

TEST_F(ShapeLiteralTest, VlaceDimensionsAreItsOwnToo) {
  constexpr auto lace = Frontend::Vlace;
  const auto wanted =
      withLibrary(Frontend::Vlace,
                  "wanted v = { +d.step: v, !d.x };\n"
                  "(holds (iota 4) (wanted 2), holds (iota 4) (wanted 3))");
  // makeText "a" and "b", linked along @p made and looked for along @p sought.
  const auto linked = [](const std::string_view made,
                         const std::string_view from,
                         const std::string_view sought) {
    return std::format(
        "let a = makeText \"a\" in let b = makeText \"b\" in "
        "let u = setLink a {} b in case u of Unit => case linked {} {} of "
        "Some c => cellText c ; None => \"none\"",
        made, from, sought);
  };
  const auto forth = linked("d.x", "a", "d.x");
  const auto back  = linked("d.x", "b", "-d.x");
  const auto made  = linked("-d.x", "b", "+d.x");
  const auto both  = linked("d.x", "a", "~d.x");
  const Case cases[]{
      {lace, wanted, "Tuple(true, false)"},
      {lace, forth, "b"},
      {lace, back, "a"},
      {lace, made, "a"},
      {lace, both, "error: "},
      {lace, "let d = 5 in d - 1", "4"},
      {lace, "[d.a, makeDim \"d.b\"]", ".(Dim=d.a, .(Dim=d.b, []))"},
      {lace, "d.x + 1", "error: cannot unify Dim with Int"},
      {lace, "{}",
       "error: an empty shape is written {!*}: a cell with no "
       "links"},
      {lace, "{ !{ +d.a } }",
       "error: a '!' in a shape stands before a "
       "dimension"},
  };
  expectAll(cases);
}

TEST_F(ShapeLiteralTest, VplDimensionsStayAxes) {
  constexpr auto array = Frontend::Vpl;
  const auto held      = [](const std::string_view body) {
    return withLibrary(Frontend::Vpl, body);
  };
  const auto kept = held("s ← { +d.step: 1 + 1 }\nholds[iota[4]; { s; !d.x }]");
  const auto infix = held("iota[4] holds { +d.step: 3 }");
  const auto way   = held("w ← -d.x\nreach[apply[iota[1]; { -d.x: 7 }]; w]");
  const Case cases[]{
      {array, kept, "1"},
      {array, infix, "0"},
      {array, way, "7"},
      {array, "3-1", "2"},
      {array, "3 ⍳ d.step", "1 2 3"},
      {array, "+/ 3 ⍳ -d.x", "6"},
      {array, "{ 3 }",
       "error: Compilation error: Braces hold a shape, and this one names no "
       "dimension and no wildcard at line 1, column 1"},
  };
  expectAll(cases);
}

TEST_F(ShapeLiteralTest, VagentReservesTheNameButForFields) {
  constexpr auto agent = Frontend::Vagent;
  const auto with      = [](const std::string_view members,
                       const std::string_view then) {
    return withLibrary(Frontend::Vagent,
                            std::format("record R {{ d: Int }}\n"
                                             "agent Ask {{\n  {}\n"
                                             "  on Initialize {{ {} }}\n}}",
                                        members, then));
  };
  const auto truth = [&](const std::string_view members,
                         const std::string_view value) {
    return with(std::format("var got: Int := 0\n  {}", members),
                std::format("got := {}", value));
  };
  const auto number = [&](const std::string_view then) {
    return with("var got: Int := 0", then);
  };
  const auto answered = with("var got: Int := 0\n"
                             "  def s(v: Int): Cell { { +d.step: v } }",
                             "let shape := s(2)\n"
                             "    got := holds(iota(4), { shape, !d.tag })");
  const auto lines =
      truth("", "holds(iota(4), {\n    +d.step: 2,\n    !d.tag\n  })");
  const auto code  = truth("", "splice code\"holds(iota(4), { +d.step: 3 })\"");
  const auto field = number("let r := R { d: 7 }\n got := r.d");
  const auto block = number("got := { let x := 3\n x * 2 }");
  const auto named = number("let d := 3\n got := 3");
  // A field may start with one.
  const auto starts = with("var got: Int := 0\n"
                           "  var kept: Cell := { +d.step: 2 }",
                           "got := holds(iota(4), kept)");
  const auto along  = with("var got: Int := 0\n  var way: Cell := -d.x",
                           "got := reach(apply(iota(1), { -d.x: 7 }), way)");
  const auto later  = withLibrary(
      Frontend::Vagent,
      "event Next\nagent Ask {\n  var got: Int := 0\n"
       "  var kept: Cell := { +d.step: 2 }\n  on Initialize { emit Next{} }\n"
       "  on Next { got := holds(iota(4), kept) }\n}");
  // So may a skill's, which its members then read and write.
  const auto skill = [](const std::string_view first) {
    return withLibrary(
        Frontend::Vagent,
        std::format("capacity Look {{ def seen(): Int }}\n"
                    "skill Eye implements Look {{\n"
                    "  var kept: Cell := {{ +d.step: 2 }}\n"
                    "  def seen(): Int {{ {} holds(iota(4), kept) }}\n}}\n"
                    "agent Ask {{\n  var got: Int := 0\n"
                    "  install Eye()\n  uses Look\n"
                    "  on Initialize {{ got := Look.seen() }}\n}}",
                    first));
  };
  const auto owned   = skill("");
  const auto rewrote = skill("kept := { +d.step: 3 }\n");
  const auto bare    = truth("def s(v: Int): Cell { +d.step: v }", "1");
  const Case cases[]{
      {agent, answered, "1"},
      {agent, lines, "1"},
      {agent, code, "0"},
      {agent, field, "7"},
      {agent, block, "6"},
      {agent, starts, "1 kept"},
      {agent, along, "7 way"},
      {agent, later, "1 kept"},
      {agent, owned, "1"},
      {agent, rewrote, "0"},
      {agent, named,
       "error: 7:23: InvalidIdentifier: 'd' is reserved: d.NAME is the "
       "dimension of that name; declarations and bindings may not shadow it"},
      {agent, bare, "error: a shape in a body has braces of its own"},
  };
  expectAll(cases);
}

TEST_F(ShapeLiteralTest, APivotAndAComputedRuleGoOneWay) {
  const auto refused = [&](const Writer &writer, const std::string_view rule) {
    const auto shape = braces(writer, {rule, "!d.y"});
    return ask(writer.language,
               writer.language == Frontend::Vprolog
                   ? std::format("made({}).\n?- true.", shape)
               : writer.language == Frontend::Vagent
                   ? std::format("module app:ask\nagent Ask {{\n"
                                 "  on Initialize {{ let s := {} }}\n}}",
                                 shape)
                   : shape);
  };
  for (const auto &writer : kWriters) {
    SCOPED_TRACE(writer.name);
    EXPECT_THAT(refused(writer, "!d.x := 1"),
                HasSubstr("the shape rule '!d.x' says there is no link, so it "
                          "has no value"));
    EXPECT_THAT(refused(writer, "~d.x := 1"),
                HasSubstr("goes both ways; a computed dimension goes one"));
    EXPECT_THAT(refused(writer, "!d.x <=> d.z"),
                HasSubstr("goes along no other dimension"));
    EXPECT_THAT(refused(writer, "d.x <=> -d.z"),
                HasSubstr("a pivot names two dimensions, not a way along "
                          "either: '-d.z'"));
    EXPECT_THAT(refused(writer, "d.x <=> 1"),
                HasSubstr("goes along another dimension, written after it"));
  }
}

} // namespace
} // namespace zigzag::vortex::mesh
