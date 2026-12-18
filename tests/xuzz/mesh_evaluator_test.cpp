#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>

#include "common/xanadu/frontend_runner.hpp"
#include "common/xanadu/store.hpp"
#include "common/xanadu/vortex/mesh_evaluator.hpp"
#include "common/xanadu/vortex/mesh_result.hpp"

namespace zigzag::vortex::mesh {
namespace {
constexpr EvaluationBudget budget{1'000'000, 100'000, 100, 1'000'000};

CellRef along(const ArenaManifold &arena, CellRef root, std::string_view name) {
  for (const auto &edge : arena.dimensionsOf(root))
    if (arena.textOf(edge.dim) == name) return edge.pos;
  return noCell;
}
CellRef firstValue(const EvaluatedValue &result) {
  const auto values = readResultCells(result);
  if (!values) throw std::runtime_error(values.error());
  return values->empty() ? noCell : values->front();
}
CellRef valueAlong(const ArenaManifold &arena, CellRef cell,
                   std::string_view name) {
  const auto wrapper = along(arena, cell, name);
  if (wrapper == noCell) return noCell;
  const auto value = readOccurrenceTarget(arena, wrapper);
  if (!value) throw std::runtime_error(value.error());
  return *value;
}

TEST(MeshEvaluatorTest, AllFrontendsUsePrivateOwnedContexts) {
  const std::pair<Frontend, std::string_view> programs[] = {
      {Frontend::Vpl, "1 + 2"},
      {Frontend::Vquery, "##/d.remote%\"three\""},
      {Frontend::Vprolog, "answer(3). ?- answer(X)."},
      {Frontend::Vlace, "1 + 2"},
      {Frontend::Vicon, "1 + 2"},
  };
  for (auto [frontend, source] : programs) {
    SCOPED_TRACE(source);
    auto first = xanadu::frontend_runner::evaluate(frontend, source, budget);
    ASSERT_TRUE(first) << first.error();
    auto second = xanadu::frontend_runner::evaluate(frontend, source, budget);
    ASSERT_TRUE(second) << second.error();
    EXPECT_NE(first->context.get(), second->context.get());
    auto value = firstValue(*first);
    ASSERT_NE(value, noCell);
    const auto &arena = first->context->arena;
    if (frontend == Frontend::Vpl || frontend == Frontend::Vlace ||
        frontend == Frontend::Vicon)
      EXPECT_EQ(arena.asInt64(value), 3);
    if (frontend == Frontend::Vquery) EXPECT_EQ(arena.textOf(value), "three");
  }
}

TEST(MeshEvaluatorTest, VplPreservesArrayTopologyAndAxes) {
  auto result =
      xanadu::frontend_runner::evaluate(Frontend::Vpl, "3 ⍳ d.1", budget);
  ASSERT_TRUE(result) << result.error();
  auto &arena = result->context->arena;
  auto axis   = along(arena, result->root, "d.mesh.axes");
  ASSERT_NE(axis, noCell);
  auto dimension = along(arena, axis, "d.mesh.axis");
  auto value     = firstValue(*result);
  ASSERT_EQ(arena.asInt64(value), 1);
  auto next = arena.linked(value, dimension, DimVector::POS);
  ASSERT_TRUE(next);
  ASSERT_EQ(arena.asInt64(*next), 2);
  next = arena.linked(*next, dimension, DimVector::POS);
  ASSERT_TRUE(next);
  ASSERT_EQ(arena.asInt64(*next), 3);
}

TEST(MeshEvaluatorTest, PrologKeepsSolutionsAfterBacktracking) {
  auto result = xanadu::frontend_runner::evaluate(
      Frontend::Vprolog,
      "answer(pair(1, 2)). answer(pair(3, 4)). ?- answer(X).", budget);
  ASSERT_TRUE(result) << result.error();
  const auto &arena    = result->context->arena;
  const auto solutions = readResultCells(*result);
  ASSERT_TRUE(solutions) << solutions.error();
  ASSERT_EQ(solutions->size(), 2U);
  for (std::size_t i = 0; i < solutions->size(); ++i) {
    const std::int64_t expected = i == 0 ? 1 : 3;
    const auto solution         = (*solutions)[i];
    auto bindingRecord          = along(arena, solution, "d.mesh.items");
    auto binding = valueAlong(arena, bindingRecord, "d.mesh.value");
    EXPECT_EQ(arena.textOf(binding), "X");
    auto pair = valueAlong(arena, binding, "d.mesh.value");
    EXPECT_EQ(arena.textOf(pair), "pair");
    auto arg = along(arena, pair, "d.mesh.arguments");
    EXPECT_EQ(arena.asInt64(valueAlong(arena, arg, "d.mesh.value")), expected);
  }
}

TEST(MeshEvaluatorTest, VlacePreservesConstructorFields) {
  auto result = xanadu::frontend_runner::evaluate(
      Frontend::Vlace, "(1, True, \"three\")", budget);
  ASSERT_TRUE(result) << result.error();
  const auto &arena = result->context->arena;
  auto tuple        = firstValue(*result);
  EXPECT_EQ(arena.textOf(tuple), "Tuple");
  auto arg = along(arena, tuple, "d.mesh.arguments");
  EXPECT_EQ(arena.asInt64(valueAlong(arena, arg, "d.mesh.value")), 1);
  arg = along(arena, arg, "d.mesh.arguments");
  EXPECT_EQ(arena.asBool(valueAlong(arena, arg, "d.mesh.value")), true);
  arg = along(arena, arg, "d.mesh.arguments");
  EXPECT_EQ(arena.textOf(valueAlong(arena, arg, "d.mesh.value")), "three");
}

TEST(MeshEvaluatorTest, SnapshotWritesStayPrivate) {
  xanadu::Store store;
  auto version  = store.sliceGenesis({});
  auto snapshot = store.rebuildManifold(version);
  auto count    = snapshot.cells().size();
  auto result   = xanadu::frontend_runner::evaluate(
      Frontend::Vquery, "##/d.remote%\"private\"", budget, &snapshot, &store);
  ASSERT_TRUE(result) << result.error();
  EXPECT_EQ(snapshot.cells().size(), count);
  EXPECT_FALSE(snapshot.dimensionNamed("d.remote", store));
  auto again = xanadu::frontend_runner::evaluate(
      Frontend::Vquery, "##/d.remote", budget, &snapshot, &store);
  ASSERT_TRUE(again) << again.error();
  EXPECT_EQ(firstValue(*again), noCell);
}

TEST(MeshEvaluatorTest, MalformedProgramsAndEmptyBudgetsRefuse) {
  for (auto frontend : {Frontend::Vpl, Frontend::Vquery, Frontend::Vprolog,
                        Frontend::Vlace, Frontend::Vicon, Frontend::Vagent}) {
    EXPECT_FALSE(xanadu::frontend_runner::evaluate(frontend, "(", budget));
    EXPECT_FALSE(xanadu::frontend_runner::evaluate(
        frontend, "1", EvaluationBudget{0, 100, 1, 100}));
    EXPECT_FALSE(xanadu::frontend_runner::evaluate(
        frontend, "1", EvaluationBudget{100, 1, 1, 100}));
  }
}

TEST(MeshEvaluatorTest, RecursiveEvaluationConsumesFuel) {
  auto limited      = budget;
  limited.maxCycles = 50'000;
  auto result       = xanadu::frontend_runner::evaluate(
      Frontend::Vlace, "loop x = loop x ; loop 0", limited);
  ASSERT_FALSE(result);
  EXPECT_NE(result.error().find("budget"), std::string::npos) << result.error();
}

TEST(MeshEvaluatorTest, OutputAndSolutionsAreBounded) {
  auto limited           = budget;
  limited.maxOutputBytes = 10;
  EXPECT_FALSE(xanadu::frontend_runner::evaluate(
      Frontend::Vlace, "\"a long string result\"", limited));
  limited              = budget;
  limited.maxSolutions = 1;
  EXPECT_FALSE(xanadu::frontend_runner::evaluate(
      Frontend::Vprolog, "p(1). p(2). ?- p(X).", limited));
}

TEST(MeshEvaluatorTest, ParsingIsBoundedBeforeRecursiveLanguageConsumers) {
  const std::string deep(2000, '(');
  for (auto frontend : {Frontend::Vpl, Frontend::Vquery, Frontend::Vprolog,
                        Frontend::Vlace, Frontend::Vicon, Frontend::Vagent}) {
    EXPECT_FALSE(xanadu::frontend_runner::evaluate(
        frontend, deep + "1" + std::string(2000, ')'), budget));
    EXPECT_FALSE(xanadu::frontend_runner::evaluate(
        frontend, std::string(3000, 'a') + "(", budget));
  }
  EXPECT_TRUE(xanadu::frontend_runner::evaluate(Frontend::Vlace,
                                                "\"(a string)\"", budget));
}

TEST(MeshEvaluatorTest, AViconGeneratorAnswersEveryResultInOrder) {
  auto result = xanadu::frontend_runner::evaluate(
      Frontend::Vicon, "(1 to 3) | \"done\"", budget);
  ASSERT_TRUE(result) << result.error();
  const auto rows = readResultCells(*result);
  ASSERT_TRUE(rows) << rows.error();
  const auto &arena = result->context->arena;
  ASSERT_EQ(rows->size(), 4U);
  EXPECT_EQ(arena.asInt64((*rows)[0]), 1);
  EXPECT_EQ(arena.asInt64((*rows)[1]), 2);
  EXPECT_EQ(arena.asInt64((*rows)[2]), 3);
  EXPECT_EQ(arena.textOf((*rows)[3]), "done");
}

TEST(MeshEvaluatorTest, AFailingViconProgramAnswersNoResults) {
  auto result =
      xanadu::frontend_runner::evaluate(Frontend::Vicon, "1 = 2", budget);
  ASSERT_TRUE(result) << result.error();
  const auto rows = readResultCells(*result);
  ASSERT_TRUE(rows) << rows.error();
  EXPECT_TRUE(rows->empty());
}

TEST(MeshEvaluatorTest, ViconResultsAndCyclesAreBounded) {
  auto limited         = budget;
  limited.maxSolutions = 2;
  const auto many =
      xanadu::frontend_runner::evaluate(Frontend::Vicon, "1 to 3", limited);
  ASSERT_FALSE(many);
  EXPECT_NE(many.error().find("result budget"), std::string::npos)
      << many.error();
  EXPECT_TRUE(
      xanadu::frontend_runner::evaluate(Frontend::Vicon, "1 to 2", limited));
  limited           = budget;
  limited.maxCycles = 5'000;
  const auto loop   = xanadu::frontend_runner::evaluate(
      Frontend::Vicon, "procedure spin(n) return spin(n + 1) end\nspin(0)",
      limited);
  ASSERT_FALSE(loop);
}

constexpr std::string_view counterAgent = R"(agent Counter {
  var count: Int := 0
  var ready: Bool := false
  var label: Str := "start"
  on Initialize {
    count := 41 + 1
    ready := true
    label := "done"
  }
}
)";

TEST(MeshEvaluatorTest, AVagentRunAnswersTheAgentsVariables) {
  auto result =
      xanadu::frontend_runner::evaluate(Frontend::Vagent, counterAgent, budget);
  ASSERT_TRUE(result) << result.error();
  const auto rows = readResultCells(*result);
  ASSERT_TRUE(rows) << rows.error();
  const auto &arena = result->context->arena;
  ASSERT_EQ(rows->size(), 3U);
  EXPECT_EQ(arena.textOf((*rows)[0]), "count");
  EXPECT_EQ(arena.asInt64(valueAlong(arena, (*rows)[0], "d.mesh.value")), 42);
  EXPECT_EQ(arena.textOf((*rows)[1]), "ready");
  EXPECT_EQ(arena.asBool(valueAlong(arena, (*rows)[1], "d.mesh.value")), true);
  EXPECT_EQ(arena.textOf((*rows)[2]), "label");
  EXPECT_EQ(arena.textOf(valueAlong(arena, (*rows)[2], "d.mesh.value")),
            "done");
}

TEST(MeshEvaluatorTest, AVagentVariableHoldingAnAgentAnswersNoValue) {
  auto result = xanadu::frontend_runner::evaluate(
      Frontend::Vagent,
      "agent Holder {\n  var peer: Opt<Agent> := none\n  var n: Int := 7\n}\n",
      budget);
  ASSERT_TRUE(result) << result.error();
  const auto rows = readResultCells(*result);
  ASSERT_TRUE(rows) << rows.error();
  const auto &arena = result->context->arena;
  ASSERT_EQ(rows->size(), 2U);
  EXPECT_EQ(arena.textOf((*rows)[0]), "peer");
  EXPECT_EQ(arena.textOf((*rows)[1]), "n");
  EXPECT_EQ(arena.asInt64(valueAlong(arena, (*rows)[1], "d.mesh.value")), 7);
}

TEST(MeshEvaluatorTest, AVagentProgramThatDoesNotCheckRefuses) {
  const auto result = xanadu::frontend_runner::evaluate(
      Frontend::Vagent, "agent Broken {\n  var n: Int := \"text\"\n}\n",
      budget);
  ASSERT_FALSE(result);
  EXPECT_FALSE(result.error().empty());
}

TEST(MeshEvaluatorTest, VplEnclosuresKeepTheNestedArrayTopology) {
  auto result =
      xanadu::frontend_runner::evaluate(Frontend::Vpl, "⊂ 3 ⍳ d.1", budget);
  ASSERT_TRUE(result) << result.error();
  auto &arena = result->context->arena;
  auto box    = firstValue(*result);
  EXPECT_EQ(arena.textOf(box), "vpl:enclosed");
  auto nested = along(arena, box, "d.mesh.enclosed");
  ASSERT_NE(nested, noCell);
  auto item = valueAlong(arena, nested, "d.mesh.value");
  EXPECT_EQ(arena.asInt64(item), 1);
  auto axis       = along(arena, nested, "d.mesh.axes");
  auto dim        = along(arena, axis, "d.mesh.axis");
  const auto next = arena.linked(item, dim, DimVector::POS);
  ASSERT_TRUE(next);
  EXPECT_EQ(arena.asInt64(*next), 2);
}

TEST(MeshEvaluatorTest, RemoteEffectsAndFunctionsRefuse) {
  EXPECT_FALSE(xanadu::frontend_runner::evaluate(Frontend::Vpl, "⎕ 3", budget));
  EXPECT_FALSE(xanadu::frontend_runner::evaluate(
      Frontend::Vlace, "putStrLn \"remote\"", budget));
  EXPECT_FALSE(
      xanadu::frontend_runner::evaluate(Frontend::Vlace, "fn x => x", budget));
  EXPECT_FALSE(evaluateArtifact("arbitrary source", budget));
}

TEST(MeshEvaluatorTest, VquerySourceBudgetRunsThroughTheFrontend) {
  const auto ok = xanadu::frontend_runner::evaluate(
      Frontend::Vquery, "##/d.remote%\"three\"", budget);
  ASSERT_TRUE(ok) << ok.error();
  const auto tight = xanadu::frontend_runner::evaluate(
      Frontend::Vquery, "##/d.remote%\"three\"", budget, nullptr, nullptr,
      SyntaxLimits{.bytes = 1024 * 1024, .tokens = 2, .nesting = 64});
  ASSERT_FALSE(tight);
  EXPECT_NE(tight.error().find("token budget"), std::string::npos);
}

TEST(MeshEvaluatorTest, ASourceRouteKeepsTheParserTokenBound) {
  // The artifact cap does not bound a source; its route's token count does.
  EXPECT_TRUE(xanadu::frontend_runner::evaluate(
      Frontend::Vpl, "1 + 2", budget, nullptr, nullptr,
      SyntaxLimits{.artifactNodes = 1}));
  const auto tight =
      xanadu::frontend_runner::evaluate(Frontend::Vpl, "1 + 2", budget, nullptr,
                                        nullptr, SyntaxLimits{.tokens = 2});
  ASSERT_FALSE(tight);
  EXPECT_NE(tight.error().find("token budget"), std::string::npos)
      << tight.error();
}

TEST(MeshEvaluatorTest, TheEvaluatorDoesNotIncludeTheVqlLexer) {
  namespace fs = std::filesystem;
  const fs::path source =
      fs::path(__FILE__).parent_path().parent_path().parent_path() /
      "apps/common/xanadu/vortex/mesh_evaluator.cpp";
  std::ifstream in(source);
  ASSERT_TRUE(in) << source;
  const std::string text((std::istreambuf_iterator<char>(in)), {});
  EXPECT_EQ(text.find("vql/lexer.hpp"), std::string::npos);
  EXPECT_EQ(text.find("vql::Lexer"), std::string::npos);
}
} // namespace
} // namespace zigzag::vortex::mesh
