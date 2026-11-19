#include <gtest/gtest.h>

#include <fstream>
#include <functional>
#include <iterator>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include "common/xanadu/vagent/frontend.hpp"
#include "common/xanadu/vagent/inlang_parser.hpp"
#include "common/xanadu/vagent/r1_ast.hpp"
#include "common/xanadu/vagent/staged_driver.hpp"
#include "common/xanadu/vagent/token.hpp"
#include "common/xanadu/vortex/vortex_core.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"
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
  // P1 gate (design/vagent-stdlib-refactoring-plan.md §8): the twelve
  // std:compiler pass modules must stay diagnostics-clean through the
  // C++ frontend and parse to R1 through the in-language bridge — the
  // baseline every WS1–WS4 phase is measured against. std:agent modules
  // (mind, arbitration) are covered by VAgentCognitiveTest.
  static const char *kModules[] = {
      "ast",    "checker",  "compiler", "coordinator", "decls",   "emitter",
      "expand", "fragment", "lexer",    "parser",      "resolve", "exprparse",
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
     StagedDriverDeclSkeletonMatchesCppAcrossAllCompilerModules) {
  StagedDriver driver;
  const auto read = [](const char *name) {
    std::ifstream input(std::string("apps/common/xanadu/vagent/stdlib/") +
                        name + ".vagent");
    std::stringstream buffer;
    buffer << input.rdbuf();
    return buffer.str();
  };
  for (const char *name : {"lexer", "parser"}) {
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
      walk = [&](zigzag::CellRef node, int depth,
                 std::vector<std::string> &out) {
        const auto kind = ctx.arena.textOf(node);
        const bool keep =
            kind == "program" || kind == "import" || kind.starts_with("decl.");
        if (keep) {
          const auto name = ctx.arena.linked(node, dims.name, zigzag::Posward);
          out.push_back(std::to_string(depth) + " " + kind + " " +
                        (name ? ctx.arena.textOf(*name) : std::string{}));
        }
        if (!keep) return;
        for (auto child = ctx.arena.linked(node, dims.grab, zigzag::Posward);
             child;
             child = ctx.arena.linked(*child, dims.step, zigzag::Posward))
          walk(*child, depth + 1, out);
      };

  for (const char *module :
       {"ast", "expand", "resolve", "checker", "lexer", "parser", "fragment",
        "decls", "emitter", "expr_emitter", "exprparse", "compiler",
        "coordinator"}) {
    SCOPED_TRACE(module);
    const std::string source = read(module);
    const auto cpp           = parseProgramToR1(ctx.arena, ctx.core, source);
    ASSERT_TRUE(cpp) << cpp.error();

    const auto tokens = driver.lexAll(source);
    ASSERT_TRUE(tokens) << tokens.error().detail;
    const auto parsed = driver.parseAll(*tokens);
    ASSERT_TRUE(parsed) << parsed.error().detail;
    const auto cells = driver.astProduct(*parsed);
    ASSERT_TRUE(cells) << cells.error();

    std::vector<std::string> want, got;
    walk(*cpp, 0, want);
    walk(*cells, 0, got);
    ASSERT_FALSE(got.empty());
    std::size_t at = 0;
    while (at < got.size() && at < want.size() && got[at] == want[at]) ++at;
    EXPECT_TRUE(got == want)
        << "first difference at " << at << ": got "
        << (at < got.size() ? got[at] : "<end>") << " / want "
        << (at < want.size() ? want[at] : "<end>");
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
      "true",
      "false",
      "\"hello\"",
      "\"a\\\"b\\tc\\nd\\\\e\\u{0d}\"",
      "()",
      "none",
      // Unary operators
      "-x * y",
      "not a == b | c",
      "!flag",
      // Binary operators & precedence
      "a * b / c % d + e - f ++ g",
      "1..10",
      "1 to 10",
      "1 to 10 by 2 + 1",
      "a < b & c <= d & e > f & g >= h & i == j & k != l",
      "a & b | c and d or e",
      "a ?? b ?? c",
      "s ? (a | b)",
      "a := b := 3",
      // Postfix operators
      "f(a, b)",
      "zz.make_cell(x)",
      "a.b.c",
      "a?.b",
      "a?",
      "a? - 1",
      "(a?) - 1",
      "a?.b?",
      "x!",
      "a[i]",
      "s[1..3]",
      "f(x).y[0]?.z!",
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
      "{ let opt: Opt<Cell> := none\n opt }",
      "{ let m: Map<Str, [Int]> := Map{}\n m }",
      "{ let (a, b) := pair\n a + b }",
      "{ let _ := f()\n 1 }",
      "match x with { 0 => \"zero\"; _ => \"other\" }",
      "match opt with { Some(?v) where v > 0 => v\n none => 0 }",
      ("match v with { (a, b) => { let s := a + b; s }\n"
       " [h, ...t] => h; _ => 0 }"),
      "match pt with { Point{x: ?px, y: ?py} => px + py }",
      "match(x, y)",
      "while i < n do { i := i + 1 }",
      "for x in xs do { total := total + x }",
      "for (k, v) in m do { acc := acc + v }",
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
}

} // namespace
