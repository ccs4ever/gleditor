#include <gtest/gtest.h>

#include <fstream>
#include <iterator>
#include <string>
#include <string_view>

#include "common/xanadu/vagent/frontend.hpp"
#include "common/xanadu/vagent/inlang_parser.hpp"
#include "common/xanadu/vagent/r1_ast.hpp"
#include "common/xanadu/vagent/token.hpp"
#include "common/xanadu/vortex/vortex_core.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"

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
      "ast",       "checker",  "compiler", "coordinator", "decls",
      "emitter",   "expand",   "fragment", "lexer",       "parser",
      "resolve",   "exprparse",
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

} // namespace
