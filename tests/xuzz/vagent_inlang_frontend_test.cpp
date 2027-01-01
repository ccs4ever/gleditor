#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <format>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "common/xanadu/vagent/frontend.hpp"
#include "common/xanadu/vagent/inlang_parser.hpp"
#include "common/xanadu/vagent/lexer.hpp"
#include "common/xanadu/vagent/parser.hpp"
#include "common/xanadu/vagent/r1_ast.hpp"
#include "common/xanadu/vagent/records.hpp"
#include "common/xanadu/vagent/staged_driver.hpp"
#include "common/xanadu/vagent/token.hpp"
#include "common/xanadu/vortex/vortex_core.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"
#include "common/xanadu/zigzag/cell_views.hpp"
#include "common/xanadu/zigzag/dim_vector.hpp"

namespace {

using namespace xanadu::vagent;

TEST(VAgentInlangFrontendTest, ParseSourceToR1Expression) {
  zigzag::ArenaManifold arena;
  zigzag::vortex::VortexCore core(arena);

  std::string_view source = "total + a.amount";
  auto r1                 = parseSourceToR1(arena, core, source);
  ASSERT_TRUE(r1.has_value()) << r1.error();
  EXPECT_TRUE(arena.contains(*r1));
  EXPECT_EQ(arena.textOf(*r1), "binary");

  auto expr = unmarshalR1ToAst(arena, core, *r1);
  ASSERT_TRUE(expr.has_value()) << expr.error();
  EXPECT_EQ((*expr)->kind, ExprKind::Binary);
  EXPECT_EQ((*expr)->text, "+");
}

TEST(VAgentInlangFrontendTest, ParseProgramToR1Module) {
  zigzag::ArenaManifold arena;
  zigzag::vortex::VortexCore core(arena);

  std::string_view source = R"(
    module test:counter
    import std:meta
    event Tick { delta: Int }
    agent Counter {
      var count: Int := 0
      on Tick as t {
        count := count + t.delta
      }
    }
  )";

  auto r1 = parseProgramToR1(arena, core, source);
  ASSERT_TRUE(r1.has_value()) << r1.error();
  EXPECT_TRUE(arena.contains(*r1));
  EXPECT_EQ(arena.textOf(*r1), "program");

  auto prog = unmarshalR1ToProgram(arena, core, *r1);
  ASSERT_TRUE(prog.has_value()) << prog.error();
  EXPECT_EQ(prog->module, "test:counter");
  ASSERT_EQ(prog->imports.size(), 1u);
  EXPECT_EQ(prog->imports[0].path, "std:meta");
  ASSERT_EQ(prog->declarations.size(), 2u);
  EXPECT_EQ(prog->declarations[0].name, "Tick");
  EXPECT_EQ(prog->declarations[0].kind, DeclKind::Event);
  EXPECT_EQ(prog->declarations[1].name, "Counter");
  EXPECT_EQ(prog->declarations[1].kind, DeclKind::Agent);
}

TEST(VAgentInlangFrontendTest, StdlibPassModulesStayDiagnosticsClean) {
  // P1 gate (design/vagent-stdlib-refactoring-plan.md §8): the
  // std:compiler pass modules must stay diagnostics-clean through the
  // C++ frontend and parse to R1 through the in-language bridge — the
  // baseline every WS1–WS4 phase is measured against. std:agent modules
  // (mind, arbitration) are covered by VAgentCognitiveTest.
  static const char *kModules[] = {
      "ast", "checker", "expr_emitter", "exprparse", "lexer", "program",
  };
  for (const char *name : kModules) {
    const std::string path =
        std::string("apps/common/xanadu/vagent/stdlib/") + name + ".vagent";
    SCOPED_TRACE(path);
    std::ifstream input(path);
    ASSERT_TRUE(input.is_open()) << path;
    const std::string source{std::istreambuf_iterator<char>(input), {}};

    auto artifacts = compileArtifacts(source);
    if (!artifacts) {
      std::string detail;
      for (const auto &d : artifacts.error())
        detail += formatDiagnostic(d) + '\n';
      FAIL() << path << " produced diagnostics:\n" << detail;
    }

    zigzag::ArenaManifold arena;
    zigzag::vortex::VortexCore core(arena);
    auto r1 = parseProgramToR1(arena, core, source);
    ASSERT_TRUE(r1.has_value()) << path << ": " << r1.error();
    EXPECT_TRUE(arena.contains(*r1));
  }
}

TEST(VAgentInlangFrontendTest,
     StagedDriverExprCellsFullGrammarParityAndUnmarshalRoundTrip) {
  StagedDriver driver;
  const auto read = [](const char *name) {
    std::ifstream input(std::string("apps/common/xanadu/vagent/stdlib/") +
                        name + ".vagent");
    std::stringstream buffer;
    buffer << input.rdbuf();
    return buffer.str();
  };
  for (const char *name : {"lexer", "exprparse"}) {
    auto modRes = driver.addModule(read(name));
    if (!modRes) {
      std::string detail;
      for (const auto &d : modRes.error()) detail += formatDiagnostic(d) + '\n';
      FAIL() << name << ":\n" << detail;
    }
  }

  auto &ctx        = driver.context();
  const auto &dims = ctx.core.dims();
  const std::function<void(zigzag::CellRef, int, std::vector<std::string> &)>
      walkR1 = [&](zigzag::CellRef node, int depth,
                   std::vector<std::string> &out) {
        const auto name  = ctx.arena.linked(node, dims.name, zigzag::Posward);
        const auto type  = ctx.arena.linked(node, dims.values, zigzag::Posward);
        std::string line = std::to_string(depth) + " " +
                           ctx.arena.textOf(node) + " " +
                           (name ? ctx.arena.textOf(*name) : std::string{});
        if (type) line += " :" + ctx.arena.textOf(*type);
        line += " @" + placeOf(ctx.arena, ctx.core, node);
        out.push_back(std::move(line));
        for (auto child = ctx.arena.linked(node, dims.grab, zigzag::Posward);
             child;
             child = ctx.arena.linked(*child, dims.step, zigzag::Posward))
          walkR1(*child, depth + 1, out);
      };

  const std::function<bool(const Expr &, const Expr &, std::string &)> exprEq =
      [&](const Expr &a, const Expr &b, std::string &why) -> bool {
    if (a.kind != b.kind || a.text != b.text) {
      why = "kind/text mismatch: got (" + std::to_string(int(a.kind)) + ",'" +
            a.text + "') vs want (" + std::to_string(int(b.kind)) + ",'" +
            b.text + "')";
      return false;
    }
    if (a.annotation != b.annotation) {
      why = "annotation mismatch on '" + a.text + "'";
      return false;
    }
    if (a.binding != b.binding) {
      why = "binding mismatch: got '" + a.binding.value_or("<none>") +
            "' vs want '" + b.binding.value_or("<none>") + "'";
      return false;
    }
    if (a.names != b.names) {
      why = "names mismatch on '" + a.text + "'";
      return false;
    }
    if (bool(a.guard) != bool(b.guard)) {
      why = "guard presence mismatch on '" + a.text + "'";
      return false;
    }
    if (a.guard && !exprEq(*a.guard, *b.guard, why)) return false;
    if (a.children.size() != b.children.size()) {
      why = "child count mismatch on '" + a.text +
            "': " + std::to_string(a.children.size()) + " vs " +
            std::to_string(b.children.size());
      return false;
    }
    for (std::size_t i = 0; i < a.children.size(); ++i) {
      if (!exprEq(*a.children[i], *b.children[i], why)) return false;
    }
    return true;
  };

  static constexpr const char *kCorpus[] = {
      // Scalar literals
      "42",
      "1_000",
      "0x1f",
      "3.14",
      "1.5e-2",
      "\"hello\"",
      "\"a\\\"b\\tc\\nd\\\\e\\u{0d}\"",
      "()",
      "none",
      // Unary operators
      "-x * y",
      "not a == b | c",
      "!flag",
      // Binary operators & precedence
      "a * b / c % h + e - f ++ g",
      "1..10",
      "1 to 10",
      "1 to 10 by 2 + 1",
      "a < b & c <= p & e > f & g >= h & i == j & k != l",
      "a & b | c & h | e",
      "s ? (a | b)",
      "a := b := 3",
      // Postfix operators
      "f(a, b)",
      "zz.make_cell(x)",
      "a.b.c",
      "a[i]",
      "s[1..3]",
      "f(x).y[0].z",
      // Collections & records
      "[1, 2, ...xs]",
      "(1, a + 2)",
      "(1,)",
      "Map{\"k\": 1, \"m\": 2}",
      "Point{x: 1, y: 2}",
      // Control & binding forms
      "if c then a else b",
      "if a then 1 else if b then 2 else 3",
      "if c\nthen a\nelse b",
      "{ let x := 1; let y := x + 2; y }",
      "{ let x: Int := 5\n x }",
      "{ let opt: Cell := none\n opt }",
      "{ let m: Map<Str, [Int]> := Map{}\n m }",
      "{ let (a, b) := pair\n a + b }",
      "{ let _ := f()\n 1 }",
      "match x with { 0 => \"zero\"; _ => \"other\" }",
      "match x with { ?v where v > 0 => v\n 0 => 0 }",
      ("match v with { (a, b) => { let s := a + b; s }\n"
       " [h, ...t] => h; _ => 0 }"),
      "match pt with { Point{x: ?px, y: ?py} => px + py }",
      "match(x, y)",
      "while i < n do { i := i + 1 }",
      "for x in xs do { total := total + x }",
      "for (k, v) in m do { acc := acc + v }",
      "cells\"home/d.vars\"",
      "\"\\u{0}\\u{1f}\\u{7F}\\u{80}\\u{e9}\\u{7ff}|\\u{800}\\u{20ac}\\u{ffFF}"
      "\\n\"",
      "\"\\u{10000}\\u{1f600}\\u{10ffff}\\u{000041}\\\"\\\\\\t\"",
      "((a) | b) + -(c - 1)",
  };

  for (const char *source : kCorpus) {
    SCOPED_TRACE(source);
    const auto tokens = driver.lexAll(source);
    ASSERT_TRUE(tokens) << tokens.error().detail;
    const auto cells = driver.exprCells(*tokens);
    ASSERT_TRUE(cells) << cells.error();
    const auto cpp = parseSourceToR1(ctx.arena, ctx.core, source);
    ASSERT_TRUE(cpp) << cpp.error();

    std::vector<std::string> want, got;
    walkR1(*cpp, 0, want);
    walkR1(*cells, 0, got);
    ASSERT_FALSE(got.empty());
    std::size_t at = 0;
    while (at < got.size() && at < want.size() && got[at] == want[at]) ++at;
    EXPECT_TRUE(got == want)
        << "first difference at " << at << ": got "
        << (at < got.size() ? got[at] : "<end>") << " / want "
        << (at < want.size() ? want[at] : "<end>");

    auto unmarshaledGot = unmarshalR1ToAst(ctx.arena, ctx.core, *cells);
    ASSERT_TRUE(unmarshaledGot) << unmarshaledGot.error();
    auto unmarshaledWant = unmarshalR1ToAst(ctx.arena, ctx.core, *cpp);
    ASSERT_TRUE(unmarshaledWant) << unmarshaledWant.error();
    std::string why;
    EXPECT_TRUE(exprEq(**unmarshaledGot, **unmarshaledWant, why)) << why;
  }

  // The retired Opt operators are refused by both front ends.
  static constexpr const char *kRetired[] = {
      "a ?? b", "a?.b", "a?", "(a?) - 1", "x!", "f(x).y[0]?.z",
  };
  for (const char *source : kRetired) {
    SCOPED_TRACE(source);
    const auto tokens = driver.lexAll(source);
    ASSERT_TRUE(tokens) << tokens.error().detail;
    EXPECT_FALSE(driver.exprCells(*tokens));
    EXPECT_FALSE(parseSourceToR1(ctx.arena, ctx.core, source));
  }
}

// next_token gives the tokens of the C++ lexer, at the same places, and refuses
// what it refuses in the same words.
TEST(VAgentInlangFrontendTest, LexerReadsWhatTheCppLexerReads) {
  StagedDriver driver;
  const auto read = [](const std::string_view name) {
    std::ifstream file{
        std::format("apps/common/xanadu/vagent/stdlib/{}.vagent", name)};
    return std::string{std::istreambuf_iterator<char>{file}, {}};
  };
  ASSERT_TRUE(driver.addModule(read("lexer")));

  using enum TokenKind;
  const std::map<TokenKind, std::string_view> names{
      {Identifier, "Identifier"},
      {Keyword, "Keyword"},
      {KwMap, "Keyword"},
      {KwMatch, "Keyword"},
      {KwWith, "Keyword"},
      {KwDefault, "Keyword"},
      {KwCase, "Keyword"},
      {IntegerLiteral, "Integer"},
      {FloatLiteral, "Float"},
      {StringLiteral, "String"},
      {PrefixedStringLiteral, "PrefixedString"},
      {DurationLiteral, "Duration"},
      {Dimension, "Dimension"},
      {Newline, "Newline"},
      {OpenParen, "OpenParen"},
      {CloseParen, "CloseParen"},
      {OpenBracket, "OpenBracket"},
      {CloseBracket, "CloseBracket"},
      {OpenBrace, "OpenBrace"},
      {CloseBrace, "CloseBrace"},
      {Comma, "Comma"},
      {Semicolon, "Semicolon"},
      {Colon, "Colon"},
      {Dot, "Dot"},
      {DotDot, "DotDot"},
      {Ellipsis, "Ellipsis"},
      {Assign, "Assign"},
      {RevAssign, "RevAssign"},
      {Alternation, "Alternation"},
      {Concat, "Concat"},
      {Bang, "Bang"},
      {Plus, "Plus"},
      {Minus, "Minus"},
      {Star, "Star"},
      {Slash, "Slash"},
      {Percent, "Percent"},
      {Equal, "Equal"},
      {NotEqual, "NotEqual"},
      {Less, "Less"},
      {LessEqual, "LessEqual"},
      {Greater, "Greater"},
      {GreaterEqual, "GreaterEqual"},
      {Ampersand, "Ampersand"},
      {FatArrow, "FatArrow"},
      {QuestionDot, "QuestionDot"},
      {DoubleQuestion, "DoubleQuestion"},
      {At, "At"},
      {MicroVersionLiteral, "MicroVersion"},
      {LogicVariable, "LogicVariable"},
      {Question, "Scan"},
  };
  const auto shown = [](const std::string_view kind, const std::string &text,
                        const SourceLocation &loc) {
    return std::format("{} {} {}:{}/{}", kind, kind == "Newline" ? "" : text,
                       loc.line, loc.column, loc.offset);
  };
  const auto same = [&](const std::string &source) {
    std::vector<std::string> want, got;
    if (const auto tokens = Lexer{source}.tokenize()) {
      for (const auto &token : *tokens) {
        // A run of line ends is one Newline of the stage, and no token of it
        // stands for the end.
        if (token.kind == EndOfFile ||
            (token.kind == Newline && !want.empty() &&
             want.back().starts_with("Newline")))
          continue;
        want.push_back(shown(names.at(token.kind), token.text, token.loc));
      }
    } else {
      want.push_back(formatDiagnostic(tokens.error()));
    }
    if (const auto tokens = driver.lexAll(source))
      for (const auto &token : *tokens)
        got.push_back(shown(token.kind, token.text, token.loc));
    else
      got.push_back(formatDiagnostic(tokens.error()));
    EXPECT_EQ(got, want) << source;
  };

  for (const char *const source :
       {"",
        "   ",
        "\n",
        "\r\n x\r y\n\n z",
        " \t\v\f a",
        "// c",
        "// c\nx",
        "# x",
        "a // b\r\nc",
        "/* a */b",
        "/* a\n b */ c",
        "/* a",
        "x /* a\n",
        "/* a * / */ 1",
        "/**/x",
        "/***/x",
        "a/b",
        "a / *b",
        "x.d.y",
        "d.step",
        "-d.step",
        "+d.a.b.c",
        "~d.x",
        "~x",
        "~",
        "- d.x",
        "a.d.b",
        "a. d.b",
        "a.\nd.b",
        "d . x",
        "d.",
        "d.+",
        "-d",
        "ad.x",
        "d.1",
        "d.a. b",
        "x-d.y",
        "d..e",
        "0",
        "42",
        "1_000",
        "1__0",
        "1_",
        "1_ 0",
        "_1",
        "1_a",
        "0x1F",
        "0X_1",
        "0x",
        "0xg",
        "0x1g",
        "0x1_f",
        "0x1_",
        "0x1ms",
        "1.5",
        "1.",
        "1..2",
        "1...2",
        "1.5.2",
        "1.e3",
        "1e3",
        "1e",
        "1e+",
        "1e+5",
        "1E-5",
        "1.5e+3x",
        "1e3ms",
        "5s",
        "5ms",
        "5min",
        "5m",
        "5sec",
        "1_0s",
        "1.5s",
        "1s_foo",
        "1.5_0",
        "1.5_",
        "1.a",
        "007",
        "9223372036854775807",
        "9223372036854775808",
        "9223372036854775809",
        "0009223372036854775808",
        "18446744073709551616",
        "99999999999999999999999",
        "0x7fffffffffffffff",
        "0x8000000000000000",
        "0x8000000000000001",
        "0x00008000000000000000",
        "0xffffffffffffffff",
        "0x10000000000000000",
        "1e308",
        "1e309",
        "1e-400",
        "1.7976931348623157e308",
        "123456789012345678",
        "1234567890123456789",
        "1234567890123456789 ",
        "1234567890123456789.5",
        "\"\"",
        "\"a b\"",
        "\"a\\\"b\"",
        "\"a\\\\\"",
        "\"\\n\\t\"",
        "\"\\q\"",
        "\"\\u{41}\"",
        "\"\\u{1F600}\"",
        "\"\\u{110000}\"",
        "\"\\u{10ffff}\"",
        "\"\\u{d800}\"",
        "\"\\u{dfff}\"",
        "\"\\u{D7FF}\"",
        "\"\\u{e000}\"",
        "\"\\u{0000d800}\"",
        "\"\\u{00d800}\"",
        "\"\\u{}\"",
        "\"\\u{41\"",
        "\"\\u41\"",
        "\"\\u",
        "\"\\u{",
        "\"\\u{1234567}\"",
        "\"\\u{0}\"",
        "\"abc",
        "\"abc\\",
        "\"a\nb\"",
        "\"a\tb\"",
        "\"a\x01"
        "b\"",
        "\"a\x1f"
        "b\"",
        "\"a\x7f"
        "b\"",
        "\"caf\xc3\xa9\" x",
        "\xc3\xa9",
        "x \"\\q\" \"",
        "\"\\0\"",
        "cells\"home/d.x\"",
        "code\"1 + 2\" x",
        "code \"1\"",
        "if\"x\"",
        "a1\"x\"",
        "x\"abc",
        "x\"\\q\"",
        "d\"x\"",
        "( ) [ ] { } , ; : . .. ... := + ++ - * / % ? ?? ?. ! != < <= <- > >= "
        "== => | &",
        "=",
        "= =",
        "a = b",
        "||",
        "a || b",
        "&&",
        "|&",
        "$x",
        "$",
        "'",
        "`",
        "\\",
        "^",
        "->",
        "?x",
        "?x1 ? y",
        "?_",
        "? x",
        "?1",
        "???",
        "??x",
        "?.x",
        "a?b",
        "!x",
        "!==",
        "<<-",
        "===",
        "=>=",
        "....",
        ".....",
        "::=",
        "+++",
        "+=",
        "@",
        "@HEAD",
        "@head",
        "@Head",
        "@1",
        "@0",
        "@a1",
        "@A1b2",
        "@01",
        "@a01b002",
        "@a0",
        "@a",
        "@1b",
        "@1b2c3",
        "@12a",
        "@4294967295",
        "@4294967296",
        "@_",
        "@a_1",
        "@ 1",
        "@zz9",
        "@00",
        "@0a1",
        "match with default case Map match2 _match withx",
        "let if then else while do for in to by none self fail",
        "agent skill Agent true false",
        "a_b C9 _ __ x_"})
    same(source);
  using namespace std::string_literals;
  same("\"a\0b\""s);
  same("a\0b"s);
  // What is longer than the text the stage is given at a time, or ends where
  // that does.
  same("x " + std::string(900, ' ') + "y");
  same('"' + std::string(700, 'q') + "\\n\" z");
  same("// " + std::string(2000, 'c') + "\nx");
  same(std::string(300, 'w') + " " + std::string(255, '1'));
  same(std::string(250, ' ') + "...");
  same(std::string(252, ' ') + "1.5e+3s");
  same(std::string(254, ' ') + "\"ab\"");
  same(std::string(600, '\n') + "$");
  same(read("program"));
}

/// The tree under @p node, a line for each node: its kind, name, type and
/// place, without the @p outer that all places start with, and its records.
void showTree(const zigzag::ArenaManifold &arena,
              const zigzag::vortex::VortexCore &core,
              const zigzag::CellRef node, const std::string &outer,
              const std::size_t depth, std::vector<std::string> &out) {
  const auto &dims = core.dims();
  const auto along = [&](const zigzag::CellRef from, const zigzag::DimRef dim) {
    const auto cell = arena.linked(from, dim, zigzag::Posward);
    return cell ? std::string{arena.textOf(*cell)} : "-";
  };
  auto place = placeOf(arena, core, node);
  if (place.starts_with(outer)) place.erase(0, outer.size());
  out.push_back(std::format("{}{} {} {} {}", std::string(depth, ' '),
                            arena.textOf(node), along(node, dims.name),
                            along(node, dims.values), place));
  if (const auto keys = core.findDimension(kRecordKeyDimName))
    for (const auto record : zigzag::rankAfter(arena, node, *keys)) {
      out.push_back(std::format("{}.{}", std::string(depth, ' '),
                                arena.textOf(record)));
      if (const auto value = arena.linked(record, dims.values, zigzag::Posward))
        showTree(arena, core, *value, outer, depth + 1, out);
    }
  if (const auto first = arena.linked(node, dims.grab, zigzag::Posward))
    for (const auto child : zigzag::rank(arena, *first, dims.step))
      showTree(arena, core, child, outer, depth + 1, out);
}

TEST(VAgentInlangFrontendTest, ReadsTheTextOfACodeLiteralAsCppDoes) {
  StagedDriver driver;
  for (const char *name : {"lexer", "exprparse"}) {
    std::ifstream file{
        std::format("apps/common/xanadu/vagent/stdlib/{}.vagent", name)};
    const std::string source{std::istreambuf_iterator<char>{file}, {}};
    ASSERT_TRUE(driver.addModule(source)) << name;
  }
  auto &ctx        = driver.context();
  auto &arena      = ctx.arena;
  const auto &dims = ctx.core.dims();
  // The literal, as the text between its quotes is written.
  const auto literalOf = [&](const std::string_view text) {
    std::string quoted;
    for (const char c : text)
      if (c == '\n')
        quoted += "\\n";
      else if (c == '"' || c == '\\')
        (quoted += '\\') += c;
      else
        quoted += c;
    const auto tree = driver.programCells(
        std::format("agent A {{\n  def f(): Cell {{ code\"{}\" }}\n}}", quoted));
    EXPECT_TRUE(tree) << tree.error();
    auto cell = *tree;
    while (arena.textOf(cell) != "code")
      cell = *arena.linked(cell, dims.grab, zigzag::Posward);
    return cell;
  };
  const std::string outer = "2:19+";

  for (const std::string_view text :
       {"1 + 2", "n: Int | n + 1", "a: Int, b: Map<Str, List<Int>> | b",
        "a: Int,\n b: Int |\n a\n+ b", "\n\n  1\n\n", "f(1, x); ;",
        "#label 1", "  #l2 n: Int | n", "c: Code<Int> | splice c + 1",
        "{ let x := 7\nx + 1 }",
        "match n with { 1 => 2\nm where m > 2 => m\n_ => fail }",
        "p: (Int, Str) | { let (a, b) := p else fail\na }",
        "{ for (k, v) in m do { t := t + v }\nt }", "cells\"$x/+d.a\"",
        "x: Cell | code\"y + 1\"", "s ? { tab(upto(\"=\")) }"}) {
    SCOPED_TRACE(text);
    const auto cpp = Parser::parseCodeBody(text);
    ASSERT_TRUE(cpp) << formatDiagnostic(cpp.error());
    const auto node = literalOf(text);
    ASSERT_EQ(driver.readCode(node).value_or(0),
              text.contains("code\"") ? 2 : 1);

    std::vector<zigzag::CellRef> under;
    for (const auto cell :
         zigzag::rank(arena, *arena.linked(node, dims.grab, zigzag::Posward),
                      dims.step))
      under.push_back(cell);
    ASSERT_EQ(under.size(), cpp->parameters.size() + 1);
    for (std::size_t at = 0; at < cpp->parameters.size(); ++at) {
      const auto &want = cpp->parameters[at];
      EXPECT_EQ(arena.textOf(under[at]), "param");
      EXPECT_EQ(arena.textOf(*arena.linked(under[at], dims.name,
                                           zigzag::Posward)),
                want.name);
      const auto type = parseTypeString(arena.textOf(
          *arena.linked(under[at], dims.values, zigzag::Posward)));
      ASSERT_TRUE(type);
      EXPECT_EQ(typeName(*type), typeName(want.type));
      EXPECT_EQ(placeOf(arena, ctx.core, under[at]),
                std::format("{}{}:{}", outer, want.loc.line, want.loc.column));
    }
    std::vector<std::string> got, wanted;
    showTree(arena, ctx.core, under.back(), outer, 0, got);
    const auto body = marshalAstToR1(arena, ctx.core, *cpp->body);
    ASSERT_TRUE(body) << body.error();
    showTree(arena, ctx.core, *body, "", 0, wanted);
    // C++ leaves the text in a literal inside this one for later.
    if (text.contains("code\"")) got.resize(1);
    EXPECT_EQ(got, wanted);
  }

  for (const std::string_view text :
       {"", "1 +", "1 2", "n: Int n", "n: Int", "n: | n", "a: Int, | a",
        "a: Int, 5 | a", "# 1", "#1 2", "@", "\"abc", "if x then"}) {
    SCOPED_TRACE(text);
    const auto cpp = Parser::parseCodeBody(text);
    ASSERT_FALSE(cpp);
    const auto read = driver.readCode(literalOf(text));
    ASSERT_FALSE(read);
    EXPECT_EQ(read.error(), outer + formatDiagnostic(cpp.error()));
  }
}

TEST(VAgentInlangFrontendTest, DurationLiteralsAndEffectPreemptsParity) {
  StagedDriver driver;
  const auto read = [](const char *name) {
    std::ifstream input(std::string("apps/common/xanadu/vagent/stdlib/") +
                        name + ".vagent");
    std::stringstream buffer;
    buffer << input.rdbuf();
    return buffer.str();
  };
  for (const char *name : {"lexer", "exprparse"}) {
    auto modRes = driver.addModule(read(name));
    ASSERT_TRUE(modRes) << name;
  }

  auto &ctx        = driver.context();
  const auto &dims = ctx.core.dims();

  // Duration literals lex as Duration and parse as lit.duration matching C++.
  for (const char *dur : {"50ms", "2s", "5min", "1.5s", "1_000ms"}) {
    SCOPED_TRACE(dur);
    const auto tokens = driver.lexAll(dur);
    ASSERT_TRUE(tokens) << tokens.error().detail;
    ASSERT_EQ(tokens->size(), 1u);
    EXPECT_EQ(tokens->at(0).kind, "Duration");
    EXPECT_EQ(tokens->at(0).text, dur);

    const auto cells = driver.exprCells(*tokens);
    ASSERT_TRUE(cells) << cells.error();
    const auto cpp = parseSourceToR1(ctx.arena, ctx.core, dur);
    ASSERT_TRUE(cpp) << cpp.error();

    EXPECT_EQ(ctx.arena.textOf(*cells), ctx.arena.textOf(*cpp));
    EXPECT_EQ(ctx.arena.textOf(*cells), "lit.duration");
    const auto gotName  = ctx.arena.linked(*cells, dims.name, zigzag::Posward);
    const auto wantName = ctx.arena.linked(*cpp, dims.name, zigzag::Posward);
    ASSERT_TRUE(gotName && wantName);
    EXPECT_EQ(ctx.arena.textOf(*gotName), ctx.arena.textOf(*wantName));
  }

  // `effect preempts def` round-trips through programCells matching C++
  // parseProgramToR1 (C++ parser.cpp admits `effect` on `def` only).
  // Include `requires x < 10` and `ensures x >= 0` contracts to verify `<` in
  // a contract condition never confuses the body-brace slicer.
  const std::string src = R"vagent(
module test:preempts

agent Worker {
  effect preempts def run(x: Int): Int within 50ms {
    x + 1
  }
  def bounded(x: Int): Int requires x < 10 ensures x >= 0 {
    x + 1
  }
  answer query(k: Str): Str {
    k == "ok"
  }
}
)vagent";
  const auto gotRoot    = driver.programCells(src);
  ASSERT_TRUE(gotRoot) << gotRoot.error();
  const auto cppRoot = parseProgramToR1(ctx.arena, ctx.core, src);
  ASSERT_TRUE(cppRoot) << cppRoot.error();

  auto gotProg  = unmarshalR1ToProgram(ctx.arena, ctx.core, *gotRoot);
  auto wantProg = unmarshalR1ToProgram(ctx.arena, ctx.core, *cppRoot);
  ASSERT_TRUE(gotProg) << gotProg.error();
  ASSERT_TRUE(wantProg) << wantProg.error();
  ASSERT_EQ(gotProg->declarations.size(), 1u);
  ASSERT_EQ(gotProg->declarations[0].members.size(), 3u);
  const auto &m0 = gotProg->declarations[0].members[0];
  const auto &w0 = wantProg->declarations[0].members[0];
  EXPECT_EQ(m0.kind, DeclKind::Method);
  EXPECT_EQ(m0.name, w0.name);
  EXPECT_TRUE(m0.effect);
  EXPECT_TRUE(m0.preempts);
  ASSERT_TRUE(m0.deadline);
  EXPECT_EQ(m0.deadline->kind, ExprKind::Duration);
  EXPECT_EQ(m0.deadline->text, "50ms");
  ASSERT_TRUE(m0.result && w0.result);
  EXPECT_EQ(typeName(*m0.result), typeName(*w0.result));
  const auto &m1 = gotProg->declarations[0].members[1];
  const auto &w1 = wantProg->declarations[0].members[1];
  EXPECT_EQ(m1.kind, DeclKind::Method);
  EXPECT_EQ(m1.name, "bounded");
  ASSERT_EQ(m1.contracts.size(), 2u);
  ASSERT_EQ(w1.contracts.size(), 2u);
  EXPECT_FALSE(m1.contracts[0].postcondition);
  EXPECT_TRUE(m1.contracts[1].postcondition);
  ASSERT_TRUE(m1.contracts[0].condition && w1.contracts[0].condition);
  EXPECT_EQ(m1.contracts[0].condition->kind, w1.contracts[0].condition->kind);
  EXPECT_EQ(m1.contracts[0].condition->text, "<");
  ASSERT_TRUE(m1.contracts[1].condition && w1.contracts[1].condition);
  EXPECT_EQ(m1.contracts[1].condition->kind, w1.contracts[1].condition->kind);
  EXPECT_EQ(m1.contracts[1].condition->text, ">=");
  ASSERT_TRUE(m1.body && w1.body);
  EXPECT_EQ(m1.body->kind, w1.body->kind);
  const auto &m2 = gotProg->declarations[0].members[2];
  const auto &w2 = wantProg->declarations[0].members[2];
  EXPECT_EQ(m2.kind, DeclKind::Answer);
  EXPECT_EQ(m2.name, w2.name);
  ASSERT_TRUE(m2.result && w2.result);
  EXPECT_EQ(typeName(*m2.result), typeName(*w2.result));

  // The stage takes `effect preempts` before `answer` too.
  const auto answer = driver.programCells(
      "agent A {\n  effect preempts answer q(k: Str): Str { k }\n}\n");
  ASSERT_TRUE(answer) << answer.error();
  const auto owner = ctx.arena.linked(*answer, dims.grab, zigzag::Posward);
  ASSERT_TRUE(owner);
  const auto member = ctx.arena.linked(*owner, dims.grab, zigzag::Posward);
  ASSERT_TRUE(member);
  EXPECT_EQ(ctx.arena.textOf(*member), "decl.answer");
}

TEST(VAgentInlangFrontendTest,
     StagedDriverExprCellsParsesLongRealCompilerDefBodiesWithinCycleBudget) {
  StagedDriver driver;
  const auto read = [](const char *name) {
    std::ifstream input(std::string("apps/common/xanadu/vagent/stdlib/") +
                        name + ".vagent");
    std::stringstream buffer;
    buffer << input.rdbuf();
    return buffer.str();
  };
  for (const char *name : {"lexer", "exprparse"}) {
    auto modRes = driver.addModule(read(name));
    ASSERT_TRUE(modRes) << name;
  }

  auto &ctx        = driver.context();
  const auto &dims = ctx.core.dims();
  const std::function<void(zigzag::CellRef, int, std::vector<std::string> &)>
      walkR1 = [&](zigzag::CellRef node, int depth,
                   std::vector<std::string> &out) {
        const auto name  = ctx.arena.linked(node, dims.name, zigzag::Posward);
        const auto type  = ctx.arena.linked(node, dims.values, zigzag::Posward);
        std::string line = std::to_string(depth) + " " +
                           ctx.arena.textOf(node) + " " +
                           (name ? ctx.arena.textOf(*name) : std::string{});
        if (type) line += " :" + ctx.arena.textOf(*type);
        line += " @" + placeOf(ctx.arena, ctx.core, node);
        out.push_back(std::move(line));
        for (auto child = ctx.arena.linked(node, dims.grab, zigzag::Posward);
             child;
             child = ctx.arena.linked(*child, dims.step, zigzag::Posward))
          walkR1(*child, depth + 1, out);
      };

  // Extract the raw `{ ... }` body of a named `def` from a stdlib module
  // source so we exercise exprCells directly on real, long compiler bodies.
  const auto extractDefBody = [](const std::string &src,
                                 std::string_view defName) -> std::string {
    const std::string needle = "def " + std::string{defName} + "(";
    const auto pos           = src.find(needle);
    if (pos == std::string::npos) return {};
    const auto open = src.find('{', pos);
    if (open == std::string::npos) return {};
    int depth     = 0;
    bool inString = false;
    bool escape   = false;
    for (std::size_t i = open; i < src.size(); ++i) {
      const char c = src[i];
      if (inString) {
        if (escape)
          escape = false;
        else if (c == '\\')
          escape = true;
        else if (c == '"')
          inString = false;
        continue;
      }
      if (c == '"') {
        inString = true;
      } else if (c == '{') {
        ++depth;
      } else if (c == '}') {
        --depth;
        if (depth == 0) return src.substr(open, i - open + 1);
      }
    }
    return {};
  };

  struct Case {
    const char *module;
    const char *def;
  };
  static constexpr Case kCases[] = {
      {"lexer", "number"},
      {"lexer", "string_from"},
      {"checker", "infer_binary_type"},
      {"checker", "r1_check_scan_builtin"},
      {"checker", "r1_infer_call"},
      {"exprparse", "parse_type"},
  };

  for (const auto &c : kCases) {
    SCOPED_TRACE(std::string{c.module} + ":" + c.def);
    const std::string body = extractDefBody(read(c.module), c.def);
    ASSERT_FALSE(body.empty()) << "failed to extract body";

    const auto tokens = driver.lexAll(body);
    ASSERT_TRUE(tokens) << tokens.error().detail;
    const auto cells = driver.exprCells(*tokens);
    ASSERT_TRUE(cells) << cells.error();
    const auto cpp = parseSourceToR1(ctx.arena, ctx.core, body);
    ASSERT_TRUE(cpp) << cpp.error();

    std::vector<std::string> want, got;
    walkR1(*cpp, 0, want);
    walkR1(*cells, 0, got);
    std::size_t at = 0;
    while (at < got.size() && at < want.size() && got[at] == want[at]) ++at;
    EXPECT_TRUE(got == want)
        << "first difference at " << at << ": got "
        << (at < got.size() ? got[at] : "<end>") << " / want "
        << (at < want.size() ? want[at] : "<end>");
  }
}

TEST(VAgentInlangFrontendTest,
     StagedDriverProgramCellsMatchesCppAcrossCompilerModules) {
  StagedDriver driver;
  const auto read = [](const char *name) {
    std::ifstream input(std::string("apps/common/xanadu/vagent/stdlib/") +
                        name + ".vagent");
    std::stringstream buffer;
    buffer << input.rdbuf();
    return buffer.str();
  };
  for (const char *name : {"lexer", "exprparse"}) {
    auto modRes = driver.addModule(read(name));
    if (!modRes) {
      std::string detail;
      for (const auto &d : modRes.error()) detail += formatDiagnostic(d) + '\n';
      FAIL() << name << ":\n" << detail;
    }
  }

  auto &ctx          = driver.context();
  const auto &dims   = ctx.core.dims();
  const auto records = recordKeyDim(ctx.core);

  // Walk any expression/decl subtree in preorder recording kind, +d.name,
  // +d.values, its place and AST-bearing record slots.
  const std::function<void(zigzag::CellRef, int, std::vector<std::string> &)>
      walkTree = [&](zigzag::CellRef node, int depth,
                     std::vector<std::string> &out) {
        const auto kind  = ctx.arena.textOf(node);
        const auto name  = ctx.arena.linked(node, dims.name, zigzag::Posward);
        const auto val   = ctx.arena.linked(node, dims.values, zigzag::Posward);
        std::string line = std::to_string(depth) + " " + kind + " " +
                           (name ? ctx.arena.textOf(*name) : std::string{});
        if (val) line += " :" + ctx.arena.textOf(*val);
        line += " @" + placeOf(ctx.arena, ctx.core, node);
        out.push_back(std::move(line));
        // For decl.handler we compare the skeleton only (handlers use `emit`
        // and trigger/guard clauses not yet lowered by exprparse).
        if (kind == "decl.handler") return;
        for (const auto rec : zigzag::rankAfter(ctx.arena, node, records)) {
          const auto rk = ctx.arena.textOf(rec);
          const auto rv = ctx.arena.linked(rec, dims.values, zigzag::Posward);
          if (rk == "initializer" || rk == "guard" || rk == "deadline") {
            out.push_back(std::to_string(depth + 1) + " @" + rk);
            if (rv) walkTree(*rv, depth + 2, out);
          } else {
            out.push_back(std::to_string(depth + 1) + " @" + rk + "=" +
                          (rv ? ctx.arena.textOf(*rv) : std::string{}));
          }
        }
        for (auto child = ctx.arena.linked(node, dims.grab, zigzag::Posward);
             child;
             child = ctx.arena.linked(*child, dims.step, zigzag::Posward))
          walkTree(*child, depth + 1, out);
      };

  for (const char *module : {"ast", "lexer", "program", "checker"}) {
    SCOPED_TRACE(module);
    const std::string source = read(module);
    const auto cpp           = parseProgramToR1(ctx.arena, ctx.core, source);
    ASSERT_TRUE(cpp) << cpp.error();
    const auto cells = driver.programCells(source);
    ASSERT_TRUE(cells) << cells.error()
                       << " (arena cells=" << ctx.arena.cellCount() << ")";

    std::vector<std::string> want, got;
    walkTree(*cpp, 0, want);
    walkTree(*cells, 0, got);
    ASSERT_FALSE(got.empty());
    std::size_t at = 0;
    while (at < got.size() && at < want.size() && got[at] == want[at]) ++at;
    EXPECT_TRUE(got == want)
        << "first difference at " << at << ": got "
        << (at < got.size() ? got[at] : "<end>") << " / want "
        << (at < want.size() ? want[at] : "<end>");

    // Also confirm unmarshalR1ToProgram round-trips cleanly and every def
    // matches on name, parameter names/types, and return type.
    const auto gotProg  = unmarshalR1ToProgram(ctx.arena, ctx.core, *cells);
    const auto wantProg = unmarshalR1ToProgram(ctx.arena, ctx.core, *cpp);
    ASSERT_TRUE(gotProg) << gotProg.error();
    ASSERT_TRUE(wantProg) << wantProg.error();
    EXPECT_EQ(gotProg->module, wantProg->module);
    EXPECT_EQ(gotProg->imports.size(), wantProg->imports.size());
    ASSERT_EQ(gotProg->declarations.size(), wantProg->declarations.size());
    std::size_t fnCount = 0;
    for (std::size_t d = 0; d < wantProg->declarations.size(); ++d) {
      const auto &gd = gotProg->declarations[d];
      const auto &wd = wantProg->declarations[d];
      EXPECT_EQ(gd.kind, wd.kind);
      EXPECT_EQ(gd.name, wd.name);
      ASSERT_EQ(gd.members.size(), wd.members.size());
      for (std::size_t m = 0; m < wd.members.size(); ++m) {
        const auto &gm = gd.members[m];
        const auto &wm = wd.members[m];
        EXPECT_EQ(gm.kind, wm.kind);
        EXPECT_EQ(gm.name, wm.name);
        if (wm.kind == DeclKind::Method) {
          ++fnCount;
          ASSERT_EQ(gm.parameters.size(), wm.parameters.size()) << wm.name;
          for (std::size_t p = 0; p < wm.parameters.size(); ++p) {
            EXPECT_EQ(gm.parameters[p].name, wm.parameters[p].name) << wm.name;
            EXPECT_EQ(typeName(gm.parameters[p].type),
                      typeName(wm.parameters[p].type))
                << wm.name;
          }
          EXPECT_EQ(gm.result.has_value(), wm.result.has_value()) << wm.name;
          if (gm.result && wm.result) {
            EXPECT_EQ(typeName(*gm.result), typeName(*wm.result)) << wm.name;
          }
          EXPECT_TRUE(gm.body != nullptr) << wm.name;
        }
      }
    }
    EXPECT_GT(fnCount, 0u);
  }
}

// parse_piece reads one declaration after another, of every kind. What it only
// outlines keeps its kind and name.
TEST(VAgentInlangFrontendTest, ProgramCellsReadsEveryKindOfDeclaration) {
  StagedDriver driver;
  const auto read = [](const std::string_view name) {
    std::ifstream file{
        std::format("apps/common/xanadu/vagent/stdlib/{}.vagent", name)};
    return std::string{std::istreambuf_iterator<char>{file}, {}};
  };
  for (const auto *const name : {"lexer", "exprparse"})
    ASSERT_TRUE(driver.addModule(read(name))) << name;
  auto &ctx           = driver.context();
  const auto &dims    = ctx.core.dims();
  const auto outlined = [](const std::string &kind) {
    return std::ranges::contains(
        std::to_array<std::string_view>(
            {"decl.goal", "decl.plan", "decl.predicate", "decl.question",
             "decl.belief", "decl.install", "decl.behavioruse"}),
        kind);
  };
  const auto lines = [&](const zigzag::CellRef root) {
    std::vector<std::string> out;
    const auto walk = [&](this const auto &self, const zigzag::CellRef node,
                          const int depth) -> void {
      const std::string kind{ctx.arena.textOf(node)};
      const auto name = ctx.arena.linked(node, dims.name, zigzag::Posward);
      out.push_back(std::format("{} {} {} {}", depth, kind,
                                name ? ctx.arena.textOf(*name) : "",
                                placeOf(ctx.arena, ctx.core, node)));
      if (outlined(kind)) return;
      // The two parsers write a node's records in orders of their own.
      std::map<std::string, std::optional<zigzag::CellRef>> records;
      for (const auto rec :
           zigzag::rankAfter(ctx.arena, node, recordKeyDim(ctx.core)))
        records.emplace(ctx.arena.textOf(rec),
                        ctx.arena.linked(rec, dims.values, zigzag::Posward));
      for (const auto &[label, held] : records) {
        const bool told = label.starts_with("name.") || label == "binding";
        out.push_back(std::format("{} @{} {}", depth, label,
                                  told && held ? ctx.arena.textOf(*held) : ""));
        if (label == "priority" && held)
          out.back() += std::to_string(ctx.arena.asInt64(*held).value_or(-1));
        if (held && holdsTree(label)) self(*held, depth + 1);
      }
      if (const auto first = ctx.arena.linked(node, dims.grab, zigzag::Posward))
        for (const auto child : zigzag::rank(ctx.arena, *first, dims.step))
          self(child, depth + 1);
    };
    walk(root, 0);
    return out;
  };
  const std::string sample = R"vagent(module demo:all
import std:goal (tab, upto as till)
import std:zigzag as zz

event Tick
event Order extends Base { id: Int, by: Str }
record Point { x: Int, y: Int }
predicate fact(key v: Int, w: Str)
question size(v: Str): Map<Str, [Int]>
goal clean(room: Str) achieve {
  succeed when room == "x"
  drop when room == "y"
}
goal idle() maintain
capacity Store extends Kept, Named {
  def put(k: Str): ()
  effect def get(k: Str): Str within 5s requires k != ""

  def last(): Int
}
native skill Disk implements Store, Named
skill Memory(size: Int) implements Store {
  var held: Map<Str, Str> := Map{}
  on install { emit Tick {} }
  on uninstall { () }
  def put(k: Str): () { () }
}
behavior Calm(level: Int) {
  var a: Int := 1
  on Tick where a > 2 priority 3 { a := a + 1 }
  answer size(v: Str): Int { 1 }
}
agent Bot(name: Str) {
  uses Store, Named
  install Memory(3)
  behavior Calm(1)
  believe fact(1, "a")
  var n: Int := 0
  var m: [Int] := [
    1,
    2
  ]
  on Order{id: ?i, by: ?b} where i > 0 {
    let x := { 1 }
    tell parent fact(x)
  }
  on Order [ n > 0 ] { n := n + 1 }
  on +fact(?v, ?w) priority 1 { () }
  on Tick as t { () }
  goal deep(k: Int) perform
  plan p for clean(?r) where r != "" { () }
  plan q for idle {
    case 1 => { () }
    default => ()
  }
  plan r for idle { () }
  def one(): Int { 1 } def two(p: Point): Int { p.x }
  effect preempts def three(): Int { 3 }
  def four(
    a: Int,
    b: Int
  ): Int
    requires a > 1
  {
    a
  }
}
)vagent";
  const std::string actions = R"vagent(module demo:acts
agent Bot {
  on Order{id: ?i, by: "x"} where i > 0 priority 1_0 {
    emit Tick{} in inner for peer
    b := spawn Bot(1, x) in outer
    let j := achieve clean("x") by self within 5s else fail
    let k := ask peer.size("v") within 2s
    let f := await fact(?v, "w") within 1s else none
    await Tick as t within 1s
    drop j
    stop b
    consume
    yield
  }
  on Order as o [ n > 0 ] {
    believe fact(1, "b")
    revise fact(1, "c")
    forget fact(?v, _)
    tell parent fact(x + 1)
    untell o.by fact(1)
    let m := install Memory(3)
    uninstall m
    mount Calm(1)
    unmount Calm
    terminate
  }
  on -fact(1, _) { () }
}
)vagent";
  for (const auto &source :
       {sample, actions, read("mind"), read("arbitration")}) {
    const auto made = driver.programCells(source);
    ASSERT_TRUE(made) << made.error();
    const auto cpp = parseProgramToR1(ctx.arena, ctx.core, source);
    ASSERT_TRUE(cpp) << cpp.error();
    EXPECT_EQ(lines(*made), lines(*cpp));
  }

  const std::pair<std::string_view, std::string_view> refused[] = {
      {"module m\nagent A {", "2:10: Syntax: no '}' ends decl.agent"},
      {"module m\nagent { }", "2:7: Syntax: expected a name after 'agent'"},
      {"module m\nagent A ( ) x",
       "2:13: Syntax: expected '{' before declaration members"},
      {"module m\nagent A { event T }",
       "2:11: Syntax: unexpected member declaration"},
      {"module m\nagent A { on T where x }",
       "2:24: Syntax: expected '{' before a body"},
      {"module m\nagent A { goal g() }",
       "2:20: Syntax: expected goal kind 'achieve', 'perform' or 'maintain'"},
      {"module m\nvary x", "2:1: Syntax: expected a top-level declaration"},
      {"module m\nagent A { } }",
       "2:13: Syntax: expected a top-level declaration"},
      {"agent A { }\nmodule m",
       "2:1: Syntax: 'module' comes before everything else"},
      {"module m\nnative agent A { }",
       "2:8: Syntax: expected 'skill' after 'native'"},
      {"import std:\nagent A { }", "1:12: Syntax: expected a module path"},
      {"module m\nagent A {\n  def f(): Int {\n    let a := [1, 2\n    a\n  "
       "}\n}",
       "5:5: Syntax: expected ']' after a list"},
      {"module m\nagent A {\n  def f(): Int {\n    g(1, a.2)\n  }\n}",
       "4:12: Syntax: expected a field or module-path word"},
      {"module m\nagent A {\n  def f(): Int {\n    if a then b +\n  }\n}",
       "5:3: Syntax: expected an expression"},
      {"module m\nagent A {\n  def f(): Int {\n    x\n  }\n  /* here\n}",
       "6:3: Lexical: unterminated block comment"},
  };
  for (const auto &[source, why] : refused) {
    const auto made = driver.programCells(source);
    ASSERT_FALSE(made) << source;
    EXPECT_EQ(made.error(), why) << source;
  }
}

} // namespace
