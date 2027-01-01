/**
 * @file shape_view_polyglot_test.cpp
 * @brief Views, pivots and computed dimensions in every language, and a view
 *        of one language stepped through by another.
 */
#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <format>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

#include "../support/module_jobs.hpp"

namespace zigzag::vortex::mesh {
namespace {

/// A language, how it writes the cell, the view and the step, and a function
/// of its own that computes from a cell.
struct Writer {
  Frontend language;
  std::string_view name;
  /// The file of a module of it that exports `shaped`, the shape {0}, and
  /// `seen`, a view with that shape of the cell it is given.
  std::string_view file;
  std::string_view module;
  /// A program that answers what is along {1} of such a view.
  std::string_view program;
  /// The import of `shaped` of lib:made, which answers a shape, and the call.
  std::string_view imported;
  std::string_view shaped;
  /// A program that answers what is along {0} of `seen` of lib:made.
  std::string_view reader;
  /// What stands between two rules.
  std::string_view separator{", "};
};

constexpr Writer kWriters[]{
    {.language = Frontend::Vquery,
     .name     = "VQL",
     .file     = "made.vql",
     .module   = "import \"std:shape\" (combine, lacks, view); "
                 "def total($c) := $c/+d.b/value() + 1; "
                 "def seen($c) := view($c, {0}); "
                 "def shaped($c) := combine({0}, lacks(\"d.none\"));",
     .program  = "import \"std:shape\" (apply, reach, step, view); "
                 "import \"sys:array\" (iota); "
                 "def total($c) := $c/+d.b/value() + 1; "
                 "let $c := apply(iota(1), {{ +d.a: 7, +d.b: 5 }}) "
                 "return reach(view($c, {0}), step(\"{1}\"))",
     .imported = "import \"lib:made\" (shaped \"_ -> _\"); ",
     .shaped   = "shaped(1)",
     .reader   = "import \"lib:made\" (seen \"_ -> _\"); "
                 "import \"std:shape\" (apply, reach, step); "
                 "import \"sys:array\" (iota); "
                 "reach(seen(apply(iota(1), {{ +d.a: 7, +d.b: 5 }})), "
                 "step(\"{0}\"))"},
    {.language = Frontend::Vicon,
     .name     = "Vicon",
     .file     = "made.icn",
     .module   = "import \"std:shape\" (apply, reach, step, view)\n"
                 "import \"sys:array\" (iota)\n"
                 "procedure total(c) reach(c, d.b) + 1 end\n"
                 "procedure seen(c) view(c, {0}) end\n"
                 "procedure shaped(c) {0} end\n0\n",
     .program  = "import \"std:shape\" (apply, reach, step, view)\n"
                 "import \"sys:array\" (iota)\n"
                 "procedure total(c) reach(c, d.b) + 1 end\n"
                 "reach(view(apply(iota(1), {{ +d.a: 7, +d.b: 5 }}), {0}), "
                 "step({1}))\n",
     .imported = "import \"lib:made\" (shaped \"_ -> _\")\n",
     .shaped   = "shaped(1)",
     .reader   = "import \"lib:made\" (seen \"_ -> _\")\n"
                 "import \"std:shape\" (apply, reach, step)\n"
                 "import \"sys:array\" (iota)\n"
                 "reach(seen(apply(iota(1), {{ +d.a: 7, +d.b: 5 }})), "
                 "step({0}))\n"},
    {.language = Frontend::Vprolog,
     .name     = "Vprolog",
     .file     = "made.pl",
     .module   = ":- import(\"std:shape\", [apply, reach, step, view]).\n"
                 ":- import(\"sys:array\", [as(iota, iota, \"Int -> _\")]).\n"
                 "total(C, Y) :- reach(C, d.b, X), Y is X + 1.\n"
                 "seen(C, V) :- view(C, {0}, V).\n"
                 "shaped(_, {0}).\n",
     .program  = ":- import(\"std:shape\", [apply, reach, step, view]).\n"
                 ":- import(\"sys:array\", [as(iota, iota, \"Int -> _\")]).\n"
                 "total(C, Y) :- reach(C, d.b, X), Y is X + 1.\n"
                 "ask(Y) :- iota(1, C), apply(C, {{ +d.a: 7, +d.b: 5 }}, T), "
                 "view(T, {0}, V), step({1}, P), reach(V, P, Y).\n"
                 "?- ask(Y).\n",
     .imported = ":- import(\"lib:made\", [as(shaped, shaped, \"_ -> _\")]).\n",
     .shaped   = "S",
     .reader   = ":- import(\"lib:made\", [as(seen, seen, \"_ -> _\")]).\n"
                 ":- import(\"std:shape\", [apply, reach, step]).\n"
                 ":- import(\"sys:array\", [as(iota, iota, \"Int -> _\")]).\n"
                 "?- iota(1, C), apply(C, {{ +d.a: 7, +d.b: 5 }}, T), "
                 "seen(T, V), step({0}, P), reach(V, P, Y).\n"},
    {.language = Frontend::Vlace,
     .name     = "VLACE",
     .file     = "made.vlace",
     .module   = "import \"std:shape\" (reach, view);\n"
                 "import \"sys:array\" (iota \"Int -> _\");\n"
                 "total c = case reach c d.b of [] => 0 ; x : _ => x + 1;\n"
                 "seen c = view c {0};\nshaped c = {0};\n",
     .program  = "import \"std:shape\" (apply \"_ _ -> _\", reach, step, "
                 "view);\nimport \"sys:array\" (iota \"Int -> _\");\n"
                 "total c = case reach c d.b of [] => 0 ; x : _ => x + 1;\n"
                 "case reach (view (apply (iota 1) {{ +d.a: 7, +d.b: 5 }}) "
                 "{0}) (step {1}) of [] => \"\" ; x : _ => x\n",
     .imported = "import \"lib:made\" (shaped \"_ -> _\");\n",
     .shaped   = "(shaped 1)",
     .reader   = "import \"lib:made\" (seen \"_ -> _\");\n"
                 "import \"std:shape\" (apply \"_ _ -> _\", reach, step);\n"
                 "import \"sys:array\" (iota \"Int -> _\");\n"
                 "case reach (seen (apply (iota 1) {{ +d.a: 7, +d.b: 5 }})) "
                 "(step {0}) of [] => \"\" ; x : _ => x\n"},
    {.language = Frontend::Vpl,
     .name     = "VPL",
     .file     = "made.vpl",
     .module   = "import 'std:shape' (reach view)\n"
                 "import 'sys:array' (iota 'Int -> _')\n"

               "view[⍵; {0}]\n",
     .program = "import 'std:shape' (apply reach step view)\n"
                "import 'sys:array' (iota 'Int -> _')\n"

                "reach[view[apply[iota[1]; {{ +d.a: 7; +d.b: 5 }}]; {0}]; "
                "step[{1}]]\n",
     .imported  = "import 'lib:made' (shaped '_ -> _')\n",
     .shaped    = "shaped[1]",
     .reader    = "import 'lib:made' (seen '_ -> _')\n"
                  "import 'std:shape' (apply reach step)\n"
                  "import 'sys:array' (iota 'Int -> _')\n"
                  "reach[seen[apply[iota[1]; {{ +d.a: 7; +d.b: 5 }}]]; "
                  "step[{0}]]\n",
     .separator = "; "},
    {.language = Frontend::Vagent,
     .name     = "VAgent",
     .file     = "made.vagent",
     .module   = "module lib:made\n"
                 "import std:shape (reach \"_ _ -> Int\", view)\nevent Boot\n"
                 "agent A {{\n  def total(c: Cell): Int {{ reach(c, d.b) + 1 }}\n"
                 "  def seen(c: Cell): Cell {{ view(c, {0}) }}\n"
                 "  def shaped(n: Int): Cell {{ {0} }}\n"
                 "  on Boot {{ }}\n}}\n",
     .program  = "module app:ask\nimport std:shape (apply \"_ _ -> _\", "
                 "reach \"_ _ -> Int\", step, view)\n"
                 "import sys:array (iota \"Int -> _\")\nagent Ask {{\n"
                 "  var got: Int := 0\n"
                 "  def total(c: Cell): Int {{ reach(c, d.b) + 1 }}\n"
                 "  on Initialize {{ got := reach(view(apply(iota(1), "
                 "{{ +d.a: 7, +d.b: 5 }}), {0}), step({1})) }}\n}}\n",
     .imported = "import lib:made (shaped \"_ -> _\")\n",
     .shaped   = "shaped(1)",
     .reader   = "module app:ask\nimport lib:made (seen \"_ -> _\")\n"
                 "import std:shape (apply \"_ _ -> _\", "
                 "reach \"_ _ -> Int\", step)\n"
                 "import sys:array (iota \"Int -> _\")\n"
                 "agent Ask {{\n  var got: Int := 0\n"
                 "  on Initialize {{ got := reach(seen(apply(iota(1), "
                 "{{ +d.a: 7, +d.b: 5 }})), step({0})) }}\n}}\n"},
};

class ShapeViewPolyglotTest : public ModuleJobs {
protected:
  static std::string braces(const Writer &writer,
                            const std::vector<std::string_view> &rules) {
    std::string out;
    for (const auto rule : rules)
      out += (out.empty() ? "{ " : std::string{writer.separator}) +
             std::string{rule};
    // VPL gives a function no name.
    if (const auto at = out.find("total");
        at != std::string::npos && writer.language == Frontend::Vpl)
      out.replace(at, 5, "{1 + reach[⍵; d.b]}");
    return out + " }";
  }
  static std::string filled(const std::string_view text,
                            const std::string_view first,
                            const std::string_view second = "") {
    return std::vformat(text, std::make_format_args(first, second));
  }
  /// Files the module of @p writer that answers a view with @p shape.
  void make(const Writer &writer, const std::string_view shape,
            const bool alone = false) {
    for (const auto &other : kWriters)
      std::filesystem::remove(library_ / other.file);
    add(writer.file, alone && writer.language == Frontend::Vpl
                         ? "import 'std:shape' (reach)\n" +
                               std::string{shape.substr(0, shape.size() - 1)} +
                               "; +d.w ?: ⍵ }\n"
                         : filled(writer.module, shape));
    file("lib:made");
    ofVpl_ = writer.language == Frontend::Vpl;
  }
  /// What @p source answers, which calls the module made last.
  std::string read(const Frontend language, std::string source) {
    // A VPL module is one function, `main`.
    if (ofVpl_)
      for (const std::string name : {"seen", "shaped"}) {
        if (const auto at = source.find("as(" + name + ", " + name);
            at != std::string::npos)
          source.replace(at + 3, name.size(), "main");
        else if (const auto at = source.find("made\" (" + name);
                 at != std::string::npos)
          source.insert(at + 7, "main as ");
        else if (const auto at = source.find("made' (" + name);
                 at != std::string::npos)
          source.insert(at + 7, "main as ");
        else if (const auto at = source.find("lib:made (" + name);
                 at != std::string::npos)
          source.insert(at + 10, "main as ");
      }
    return plain(ask(language, source));
  }

private:
  bool ofVpl_{false};
};

TEST_F(ShapeViewPolyglotTest, EveryLanguageStepsThroughItsView) {
  const struct {
    std::vector<std::string_view> rules;
    std::vector<std::pair<std::string_view, std::string_view>> reached;
  } kCases[]{
      {{"d.x <=> d.a"}, {{"d.x", "7"}, {"d.a", "7"}, {"d.b", "5"}}},
      {{"d.x <=> d.b", "+d.a"}, {{"d.x", "5"}, {"d.a", "7"}, {"d.b", ""}}},
      {{"+d.x := 3", "!d.a"}, {{"d.x", "3"}, {"-d.x", ""}, {"d.a", ""}}},
      {{"+d.x := total"}, {{"d.x", "6"}, {"d.b", "5"}}},
      {{"+d.x := total", "d.y <=> d.x", "+d.z ?: 4", "+d.a"},
       {{"d.x", "6"}, {"d.y", ""}, {"d.z", "4"}, {"d.a", "7"}, {"d.b", ""}}},
  };
  for (const auto &writer : kWriters)
    for (const auto &[rules, reached] : kCases)
      for (const auto &[dimension, answer] : reached) {
        const auto source =
            filled(writer.program, braces(writer, rules), dimension);
        const auto got = plain(ask(writer.language, source));
        if (!answer.empty() || writer.language != Frontend::Vagent)
          EXPECT_EQ(got, answer) << writer.name << "\n" << source;
        else
          // A call that must answer and does not fails the agent's turn.
          EXPECT_THAT(got, testing::HasSubstr("turn failed"))
              << writer.name << "\n"
              << source;
      }
}

/// A function written in the rule, where a language has such.
TEST_F(ShapeViewPolyglotTest, AComputedRuleHoldsAFunctionInPlace) {
  const std::pair<std::size_t, std::string_view> kRules[]{
      {0, "{ +d.x := ./+d.b/value() + 1, +d.a }"},
      {3, "{ +d.x := fn t => total t + 0, +d.a }"},
      {4, "{ +d.x := {1 + reach[⍵; d.b]}; +d.a }"}};
  for (const auto &[at, shape] : kRules)
    for (const auto &[dimension, answer] :
         {std::pair{"d.x", "6"}, {"d.a", "7"}}) {
      const auto source = filled(kWriters[at].program, shape, dimension);
      EXPECT_EQ(plain(ask(kWriters[at].language, source)), answer) << source;
    }
}

/// A value every cell has, where it is not a literal's token alone: a sign
/// before a number, and a truth value that is a name.
TEST_F(ShapeViewPolyglotTest, AComputedRuleHoldsAValue) {
  const std::tuple<std::size_t, std::string_view, std::string_view> kRules[]{
      {0, "-3", "-3"},       {0, "true", "true"}, {1, "-3", "-3"},
      {2, "-3", "-3"},       {2, "true", "true"}, {3, "True", "true"},
      {3, "False", "false"}, {4, "¯3", "-3"},     {5, "-3", "-3"}};
  for (const auto &[at, value, answer] : kRules) {
    const auto source = filled(kWriters[at].program,
                               std::format("{{ +d.x := {} }}", value), "d.x");
    EXPECT_EQ(plain(ask(kWriters[at].language, source)), answer) << source;
  }
}

TEST_F(ShapeViewPolyglotTest, AShapePassesBetweenEveryTwoLanguages) {
  for (const auto &maker : kWriters) {
    ASSERT_NO_FATAL_FAILURE(make(
        maker, braces(maker, {"d.x <=> d.a", "+d.y := total", "+d.z ?: 4"}),
        true))
        << maker.name;
    for (const auto &reader : kWriters)
      for (const auto &[dimension, answer] :
           {std::pair{"d.x", "7"}, {"d.y", "6"}, {"d.z", "4"}}) {
        auto source = filled(reader.program, reader.shaped, dimension);
        // An import comes after the line that names an agent's module, and a
        // goal gives Vprolog's variable its shape.
        const auto start = reader.language == Frontend::Vagent
                               ? source.find('\n') + 1
                               : std::size_t{0};
        source.insert(start, reader.imported);
        if (const auto at = source.find("view(T, S"); at != std::string::npos)
          source.insert(at, "shaped(1, S), ");
        EXPECT_EQ(read(reader.language, source), answer)
            << maker.name << " to " << reader.name << "\n"
            << source;
      }
  }
}

TEST_F(ShapeViewPolyglotTest, AViewPassesBetweenEveryTwoLanguages) {
  for (const auto &maker : kWriters) {
    ASSERT_NO_FATAL_FAILURE(make(
        maker, braces(maker, {"d.x <=> d.a", "+d.y := total", "+d.z ?: 4"})))
        << maker.name;
    for (const auto &reader : kWriters)
      for (const auto &[dimension, answer] :
           {std::pair{"d.x", "7"}, {"d.y", "6"}, {"d.z", "4"}})
        EXPECT_EQ(read(reader.language, filled(reader.reader, dimension)),
                  answer)
            << maker.name << " to " << reader.name << " along " << dimension;
  }
}

/// What a call made is undone when the language that called gathers its
/// answers first. A view it answers takes the cell it is over along.
TEST_F(ShapeViewPolyglotTest, AViewTakesTheCellItsCallMadeAlong) {
  const std::pair<std::string_view, std::string_view> kMakers[]{
      {"made.vql", "import \"std:shape\" (apply, view); "
                   "import \"sys:array\" (iota); "
                   "def seen($c) := view(apply(iota(1), { +d.a: 7, "
                   "+d.b: 5 }), { d.x <=> d.a, +d.y := ./+d.b/value() + 1 });"},
      {"made.icn", "import \"std:shape\" (apply, reach, view)\n"
                   "procedure total(c) reach(c, d.b) + 1 end\n"
                   "procedure seen(c) view(apply(8, { +d.a: 7, +d.b: 5 }), "
                   "{ d.x <=> d.a, +d.y := total }) end\n0\n"},
      {"made.pl", ":- import(\"std:shape\", [apply, reach, view]).\n"
                  "total(C, Y) :- reach(C, d.b, X), Y is X + 1.\n"
                  "seen(_, V) :- apply(8, { +d.a: 7, +d.b: 5 }, T), "
                  "view(T, { d.x <=> d.a, +d.y := total }, V).\n"}};
  for (const auto &[name, module] : kMakers) {
    for (const auto &other : kWriters)
      std::filesystem::remove(library_ / other.file);
    add(name, module);
    ASSERT_NO_FATAL_FAILURE(file("lib:made")) << name;
    for (const auto &reader : kWriters)
      for (const auto &[dimension, answer] :
           {std::pair{"d.x", "7"}, {"d.y", "6"}})
        EXPECT_EQ(read(reader.language, filled(reader.reader, dimension)),
                  answer)
            << name << " to " << reader.name << " along " << dimension;
  }
}

/// What a gathered view is over goes with all that is linked to it, a term
/// with its arguments too.
TEST_F(ShapeViewPolyglotTest, AViewTakesATermBesideItsCellAlong) {
  for (const auto &other : kWriters)
    std::filesystem::remove(library_ / other.file);
  add("made.pl",
      ":- import(\"std:shape\", [apply, reach, view]).\n"
      ":- import(\"std:zigzag\", [as(link, link, \"_ _ _ Int -> _\")]).\n"
      "seen(_, V) :- apply(8, { +d.a: 7 }, T), reach(T, d.a, A), "
      "link(A, f(1, g(2)), d.t, 1, _), view(T, { * }, V).\n"
      "over(_, V) :- link(f(1, g(2)), 7, d.a, 1, A), reach(A, -d.a, T), "
      "view(T, { * }, V).\n"
      "twice(X, V) :- seen(X, W), view(W, { d.x <=> d.a }, V).\n");
  ASSERT_NO_FATAL_FAILURE(file("lib:made"));
  const auto asked = [&](const std::string_view call) {
    return plain(
        ask(Frontend::Vquery,
            std::format("import \"lib:made\" (seen \"_ -> _\", over \"_ -> "
                        "_\", twice \"_ -> _\"); import \"std:shape\" "
                        "(reach, source); {}",
                        call)));
  };
  EXPECT_EQ(asked("reach(reach(seen(1), \"d.a\"), \"d.t\")"), "f(1, g(2))");
  EXPECT_EQ(asked("reach(reach(twice(1), \"d.x\"), \"d.t\")"), "f(1, g(2))");
  EXPECT_EQ(asked("reach(twice(1), \"d.x\")"), "7");
  EXPECT_EQ(asked("reach(source(twice(1)), \"d.a\")"), "7");
  EXPECT_EQ(asked("source(over(1))"), "f(1, g(2))");
  EXPECT_EQ(asked("reach(over(1), \"d.a\")"), "7");
}

/// A cell reached through a view is a view, and what VLACE links is the cell.
TEST_F(ShapeViewPolyglotTest, ALinkToAReachedCellGoesToTheCell) {
  EXPECT_EQ(plain(ask(Frontend::Vlace,
                      "import \"std:shape\" (apply \"_ _ -> _\", view);\n"
                      "import \"sys:array\" (iota \"Int -> _\");\n"
                      "case view (apply (iota 1) { +d.a: 7 }) { d.k <=> d.k2 } "
                      "of v => case linked v d.a of None => \"no next\" ; "
                      "Some n => case setLink v d.k n of Unit => "
                      "case linked v d.k of None => \"no link\" ; Some m => "
                      "case linked m (-d.k2) of None => \"no way back\" ; "
                      "Some b => cellText b\n")),
            "1");
}

/// The steps VQL and VLACE have of their own see a view too; VAgent's are
/// ShapeViewTest.AnAgentsCellsFollowAView's.
TEST_F(ShapeViewPolyglotTest, ALanguagesOwnStepsFollowAView) {
  for (const auto &maker : kWriters) {
    ASSERT_NO_FATAL_FAILURE(make(
        maker, braces(maker, {"d.x <=> d.a", "+d.y := total", "+d.z ?: 4"})))
        << maker.name;
    for (const auto &[dimension, answer] :
         {std::pair{"d.x", "7"}, {"d.y", "6"}, {"d.z", "4"}, {"d.b", "none"}}) {
      SCOPED_TRACE(std::format("{} along {}", maker.name, dimension));
      EXPECT_EQ(read(Frontend::Vquery,
                     std::format("import \"lib:made\" (seen \"_ -> _\"); "
                                 "import \"std:shape\" (apply); "
                                 "import \"sys:array\" (iota); "
                                 "seen(apply(iota(1), {{ +d.a: 7, +d.b: 5 }}))"
                                 "/+{}/value()",
                                 dimension)),
                answer == std::string_view{"none"} ? "" : answer);
      EXPECT_EQ(read(Frontend::Vlace,
                     std::format("import \"lib:made\" (seen \"_ -> _\");\n"
                                 "import \"std:shape\" (apply \"_ _ -> _\");\n"
                                 "import \"sys:array\" (iota \"Int -> _\");\n"
                                 "case linked (seen (apply (iota 1) "
                                 "{{ +d.a: 7, +d.b: 5 }})) {} of "
                                 "Some c => cellText c ; None => \"none\"\n",
                                 dimension)),
                answer);
    }
  }
}

} // namespace
} // namespace zigzag::vortex::mesh
