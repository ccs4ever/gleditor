// P31–P35 coverage: the harmonized surface end to end — 1-based
// indexing with literal-0 refusal, Opt soft-unwrap/coalesce/safe-nav
// through the erased-Opt host ops, delimiter orthogonality for tuple/
// list/record literals, and the goal-alternation/sequence tiers.
// List positional indexing stays a named residual: it lowers through
// #RANK_AT, which the runtime does not service yet (the same gap that
// keeps tuple/list patterns refused).

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include <gtest/gtest.h>

#include "common/xanadu/vagent/compiler.hpp"
#include "common/xanadu/vagent/parser.hpp"
#include "common/xanadu/vortex/worker_context.hpp"

namespace {

using namespace xanadu::vagent;
using zigzag::CellRef;
using zigzag::vortex::CellValue;

struct HarmHarness {
  zigzag::ArenaManifold arena;
  zigzag::vortex::VortexCore core{arena};
  zigzag::vortex::VortexVM vm{core};
  Compiler compiler{core, vm};

  std::expected<CompiledStatement, Diagnostic>
  compile(std::string_view source, const CompilerBindings &bindings = {}) {
    auto expression = Parser(source).parseExpression();
    if (!expression) return std::unexpected(expression.error());
    return compiler.compileStatement(**expression, bindings, ResultUse::Value);
  }

  void run(const CompiledStatement &statement) {
    const auto cursor = vm.spawnCursor(statement.entry);
    vm.setCursorOpcode(cursor, statement.entry);
    const auto result = vm.run(cursor);
    EXPECT_TRUE(result.success) << result.errorMessage;
  }

  bool produced(const CompiledStatement &statement) {
    return arena.asBool(statement.produced).value_or(false);
  }

  std::optional<CellValue> result(const CompiledStatement &statement) {
    return core.render(statement.result);
  }
};

TEST(VAgentHarmonizationTest, StringIndexingIsOneBasedWithNegativeWrap) {
  HarmHarness h;
  const struct {
    const char *source;
    CellValue expected;
  } cases[] = {
      {"\"abc\"[1]", CellValue(std::string("a"))},
      {"\"abc\"[2]", CellValue(std::string("b"))},
      {"\"abc\"[3]", CellValue(std::string("c"))},
      {"\"abc\"[-1]", CellValue(std::string("c"))},
      {"\"abc\"[-2]", CellValue(std::string("b"))},
      {"\"abc\"[-3]", CellValue(std::string("a"))},
      {"\"abc\"[1 + 1]", CellValue(std::string("b"))},
  };
  for (const auto &testCase : cases) {
    SCOPED_TRACE(testCase.source);
    auto statement = h.compile(testCase.source);
    ASSERT_TRUE(statement) << (statement ? ""
                                         : formatDiagnostic(statement.error()));
    h.run(*statement);
    EXPECT_TRUE(h.produced(*statement));
    EXPECT_EQ(h.result(*statement), testCase.expected);
    EXPECT_EQ(h.vm.choiceDepth(), 0U);
    EXPECT_EQ(h.arena.outstandingMarks(), 0U);
  }
}

TEST(VAgentHarmonizationTest, StringIndexOutOfBoundsFailsGoalDirected) {
  HarmHarness h;
  // Past either end — and the spec's forbidden 0 reached dynamically —
  // fails the statement rather than faulting the VM.
  for (const char *source :
       {"\"abc\"[4]", "\"abc\"[-4]", "\"abc\"[0 + 0]", "\"\"[1]"}) {
    SCOPED_TRACE(source);
    auto statement = h.compile(source);
    ASSERT_TRUE(statement) << (statement ? ""
                                         : formatDiagnostic(statement.error()));
    h.run(*statement);
    EXPECT_FALSE(h.produced(*statement));
    EXPECT_EQ(h.vm.choiceDepth(), 0U);
    EXPECT_EQ(h.arena.outstandingMarks(), 0U);
  }
}

TEST(VAgentHarmonizationTest, ListIndexReadsThroughRankAt) {
  // #RANK_AT is a `#`-labelled host op — it needs the stdlib handler a
  // WorkerContext registers, not the bare harness VM.
  zigzag::vortex::WorkerContext ctx;
  Compiler compiler{ctx.core, ctx.vm};
  const auto compileRun = [&](std::string_view source) {
    auto expression = Parser(source).parseExpression();
    if (!expression) return CompiledStatement{};
    auto statement =
        compiler.compileStatement(**expression, {}, ResultUse::Value);
    EXPECT_TRUE(statement.has_value())
        << (statement ? "" : formatDiagnostic(statement.error()));
    if (!statement) return CompiledStatement{};
    const auto cursor = ctx.vm.spawnCursor(statement->entry);
    ctx.vm.setCursorOpcode(cursor, statement->entry);
    const auto ran = ctx.vm.run(cursor);
    EXPECT_TRUE(ran.success) << ran.errorMessage;
    return *statement;
  };
  // 1-based positional reads over the +d.step rank. Out-of-domain
  // indices answer the none cell rather than failing — the Opt-wrap
  // residual documented in the plan until list indexing grows spec
  // failure semantics.
  const struct {
    const char *source;
    CellValue expected;
  } cases[] = {
      {"[10, 20, 30][1]", CellValue(std::int64_t{10})},
      {"[10, 20, 30][2]", CellValue(std::int64_t{20})},
      {"[10, 20, 30][3]", CellValue(std::int64_t{30})},
      {"[10, 20, 30][1 + 1]", CellValue(std::int64_t{20})},
  };
  for (const auto &testCase : cases) {
    SCOPED_TRACE(testCase.source);
    auto statement = compileRun(testCase.source);
    EXPECT_TRUE(ctx.arena.asBool(statement.produced).value_or(false));
    EXPECT_EQ(ctx.core.render(statement.result), testCase.expected);
    EXPECT_EQ(ctx.vm.choiceDepth(), 0U);
    EXPECT_EQ(ctx.arena.outstandingMarks(), 0U);
  }
}

TEST(VAgentHarmonizationTest, LiteralZeroIndexIsAStaticRefusal) {
  HarmHarness h;
  for (const char *source :
       {"\"abc\"[0]", "[1, 2, 3][0]", "Map{\"a\": 1}[0]"}) {
    SCOPED_TRACE(source);
    auto statement = h.compile(source);
    EXPECT_FALSE(statement.has_value()) << source;
  }
}

TEST(VAgentHarmonizationTest, CoalesceYieldsPayloadOrFallback) {
  zigzag::vortex::WorkerContext ctx;
  Compiler compiler{ctx.core, ctx.vm};
  const auto compileRun = [&](std::string_view source,
                              const CompilerBindings &bindings = {}) {
    auto expression = Parser(source).parseExpression();
    if (!expression) return CompiledStatement{};
    auto statement =
        compiler.compileStatement(**expression, bindings, ResultUse::Value);
    EXPECT_TRUE(statement.has_value())
        << (statement ? "" : formatDiagnostic(statement.error()));
    if (!statement) return CompiledStatement{};
    const auto cursor = ctx.vm.spawnCursor(statement->entry);
    ctx.vm.setCursorOpcode(cursor, statement->entry);
    const auto ran = ctx.vm.run(cursor);
    EXPECT_TRUE(ran.success) << ran.errorMessage;
    return *statement;
  };
  const auto produced = [&](const CompiledStatement &s) {
    return ctx.arena.asBool(s.produced).value_or(false);
  };

  // `none ?? v` yields the fallback; a map hit yields the payload.
  auto fallback = compileRun("none ?? 42");
  ASSERT_TRUE(produced(fallback));
  EXPECT_EQ(ctx.core.render(fallback.result), CellValue(std::int64_t{42}));

  auto hit = compileRun("Map{\"a\": 41}[\"a\"] ?? 0");
  ASSERT_TRUE(produced(hit));
  EXPECT_EQ(ctx.core.render(hit.result), CellValue(std::int64_t{41}));

  auto miss = compileRun("Map{\"a\": 41}[\"b\"] ?? 7");
  ASSERT_TRUE(produced(miss));
  EXPECT_EQ(ctx.core.render(miss.result), CellValue(std::int64_t{7}));
  EXPECT_EQ(ctx.vm.choiceDepth(), 0U);
  EXPECT_EQ(ctx.arena.outstandingMarks(), 0U);
}

TEST(VAgentHarmonizationTest, SafeNavPropagatesNoneWithoutUnwrapping) {
  // `none?.field` never faults: the none arm yields the none term.
  HarmHarness h;
  auto statement = h.compile("none?.anything");
  ASSERT_TRUE(statement) << (statement ? ""
                                       : formatDiagnostic(statement.error()));
  h.run(*statement);
  EXPECT_TRUE(h.produced(*statement));
  EXPECT_EQ(h.vm.choiceDepth(), 0U);
  EXPECT_EQ(h.arena.outstandingMarks(), 0U);
}

TEST(VAgentHarmonizationTest, DelimiterOrthogonalityTupleListRecord) {
  HarmHarness h;
  // `(...)`, `[...]` and `S{...}` are distinct shapes: each compiles to
  // a produced cell ref, never a parse ambiguity.
  for (const char *source : {"(1, \"x\")", "[1, 2, 3]", "Point{x: 1, y: 2}"}) {
    SCOPED_TRACE(source);
    auto statement = h.compile(source);
    ASSERT_TRUE(statement) << (statement ? ""
                                         : formatDiagnostic(statement.error()));
    h.run(*statement);
    EXPECT_TRUE(h.produced(*statement));
    const auto value = h.result(*statement);
    ASSERT_TRUE(value.has_value());
    // A compound value renders as a typed reference to its root cell.
    EXPECT_TRUE(std::holds_alternative<zigzag::vortex::CellReference>(*value));
    EXPECT_EQ(h.vm.choiceDepth(), 0U);
    EXPECT_EQ(h.arena.outstandingMarks(), 0U);
  }
}

TEST(VAgentHarmonizationTest, GoalTiersSequenceAndAlternation) {
  HarmHarness h;
  const struct {
    const char *source;
    CellValue expected;
  } cases[] = {
      // `&` sequences: the right operand's value is the result.
      {"1 & 2", CellValue(std::int64_t{2})},
      // `|` alternates over successes: a failing left yields the right.
      {"(1 == 2) | 5", CellValue(std::int64_t{5})},
      {"1 | 5", CellValue(std::int64_t{1})},
  };
  for (const auto &testCase : cases) {
    SCOPED_TRACE(testCase.source);
    auto statement = h.compile(testCase.source);
    ASSERT_TRUE(statement) << (statement ? ""
                                         : formatDiagnostic(statement.error()));
    h.run(*statement);
    EXPECT_TRUE(h.produced(*statement));
    EXPECT_EQ(h.result(*statement), testCase.expected);
    EXPECT_EQ(h.vm.choiceDepth(), 0U);
    EXPECT_EQ(h.arena.outstandingMarks(), 0U);
  }
}

} // namespace
