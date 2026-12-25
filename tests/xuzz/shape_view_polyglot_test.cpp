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
  /// `seen`, a view with that shape of a cell that has 7 along d.a and 5 along
  /// d.b: the cell it is given, or a copy of it with those links where a call
  /// into the language passes a value and not the links.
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
                 "procedure total(c) c + 5 end\n"
                 "procedure seen(c) view(apply(c, "
                 "{{ +d.a: 7, +d.b: 5 }}), {0}) end\n"
                 "procedure shaped(c) {0} end\n0\n",
     .program  = "import \"std:shape\" (apply, reach, step, view)\n"
                 "import \"sys:array\" (iota)\n"
                 "procedure total(c) c + 5 end\n"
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
                 "total(C, Y) :- step(d.b, P), reach(C, P, X), Y is X + 1.\n"
                 "seen(C, V) :- apply(C, {{ +d.a: 7, +d.b: 5 }}, T), "
                 "view(T, {0}, V).\n"
                 "shaped(_, {0}).\n",
     .program  = ":- import(\"std:shape\", [apply, reach, step, view]).\n"
                 ":- import(\"sys:array\", [as(iota, iota, \"Int -> _\")]).\n"
                 "total(C, Y) :- step(d.b, P), reach(C, P, X), Y is X + 1.\n"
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
     .module   = "import \"std:shape\" (apply \"_ _ -> _\", view);\n"
                 "import \"sys:array\" (iota \"Int -> _\");\n"
                 "total c = c + 5;\n"
                 "seen c = view (apply c {{ +d.a: 7, +d.b: 5 }}) "
                 "{0};\nshaped c = {0};\n",
     .program  = "import \"std:shape\" (apply \"_ _ -> _\", reach, step, "
                 "view);\nimport \"sys:array\" (iota \"Int -> _\");\n"
                 "total c = c + 5;\n"
                 "case reach (view (apply (iota 1) {{ +d.a: 7, +d.b: 5 }}) "
                 "{0}) (step {1}) of [] => \"\" ; x : _ => x\n",
     .imported = "import \"lib:made\" (shaped \"_ -> _\");\n",
     .shaped   = "(shaped 1)",
     .reader   = "import \"lib:made\" (seen \"_ -> _\");\n"
                 "import \"std:shape\" (apply \"_ _ -> _\", reach, step);\n"
                 "import \"sys:array\" (iota \"Int -> _\");\n"
                 "case reach (seen (apply (iota 1) {{ +d.a: 7, +d.b: 5 }})) "
                 "(step {0}) of [] => \"\" ; x : _ => x\n"},
    {.language  = Frontend::Vpl,
     .name      = "VPL",
     .file      = "made.vpl",
     .module    = "import 'std:shape' (apply view)\n"
                  "import 'sys:array' (iota 'Int -> _')\n"
                  "import 'lib:up' (total)\n"
                  "view[apply[⍵; {{ +d.a: 7; +d.b: 5 }}]; {0}]\n",
     .program   = "import 'std:shape' (apply reach step view)\n"
                  "import 'sys:array' (iota 'Int -> _')\n"
                  "import 'lib:up' (total)\n"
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
                 "import std:shape (apply \"_ _ -> _\", view)\nevent Boot\n"
                 "agent A {{\n  def total(c: Int): Int {{ c + 5 }}\n"
                 "  def seen(c: Int): Cell {{ view(apply(c, "
                 "{{ +d.a: 7, +d.b: 5 }}), {0}) }}\n"
                 "  def shaped(n: Int): Cell {{ {0} }}\n"
                 "  on Boot {{ }}\n}}\n",
     .program  = "module app:ask\nimport std:shape (apply \"_ _ -> _\", "
                 "reach \"_ _ -> Int\", step, view)\n"
                 "import sys:array (iota \"Int -> _\")\nagent Ask {{\n"
                 "  var got: Int := 0\n"
                 "  def total(c: Int): Int {{ c + 5 }}\n"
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
  void SetUp() override {
    ModuleJobs::SetUp();
    // VPL writes no function in a rule's place, so it names another's.
    add("up.vql", "def total($c) := $c/+d.b/value() + 1;");
    ASSERT_NO_FATAL_FAILURE(file("lib:up"));
  }
  static std::string braces(const Writer &writer,
                            const std::vector<std::string_view> &rules) {
    std::string out;
    for (const auto rule : rules)
      out += (out.empty() ? "{ " : std::string{writer.separator}) +
             std::string{rule};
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
                         ? "import 'lib:up' (total)\n" +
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
