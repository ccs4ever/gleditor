// P30 coverage: deterministic pattern lowering. Match and let-pattern
// compile to Eq/gate decision chains — no #Choice is minted, so an
// arm's side effects cannot be undone by a later rollback — and
// unsupported forms refuse at lowering rather than miscompile.

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include <gtest/gtest.h>

#include "common/xanadu/vagent/compiler.hpp"
#include "common/xanadu/vagent/fragment.hpp"
#include "common/xanadu/vagent/parser.hpp"
#include "common/xanadu/vortex/worker_context.hpp"

namespace {

using namespace xanadu::vagent;
using zigzag::CellRef;
using zigzag::vortex::CellValue;

struct PatternHarness {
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
    const auto pc = vm.getCursorOpcode(cursor);
    EXPECT_TRUE(pc.has_value());
    if (pc) EXPECT_EQ(vm.getOpcodeKind(*pc), zigzag::vortex::OpcodeKind::Halt);
  }

  bool produced(const CompiledStatement &statement) {
    return arena.asBool(statement.produced).value_or(false);
  }

  CellValue result(const CompiledStatement &statement) {
    return core.render(statement.result).value_or(CellValue{});
  }
};

TEST(VAgentPatternMatchTest, IntLiteralsSelectDeterministically) {
  PatternHarness h;
  const struct {
    const char *source;
    CellValue expected;
  } cases[] = {
      {"match 1 with { 1 => { 1 }; 0 => { 0 } }",
       CellValue(std::int64_t{1})},
      {"match 0 with { 1 => { 1 }; 0 => { 0 } }",
       CellValue(std::int64_t{0})},
      {"match 1 with { 1 => { 1 }; _ => { 9 } }",
       CellValue(std::int64_t{1})},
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

TEST(VAgentPatternMatchTest, GuardedArmsComposeWithCtorPatterns) {
  // `?x where …` narrows the value before the arm body runs; a refused
  // guard falls through to the next arm. A map read fails on a miss, so
  // `|` supplies the fallback: there is no `Some` or `none` arm.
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

  auto map = compileRun("Map { 1: 41, 2: 7 }");
  ASSERT_TRUE(produced(map));
  const auto root = ctx.core.render(map.result);
  ASSERT_TRUE(root.has_value());
  // A compound value renders as a typed reference to its root cell.
  ASSERT_TRUE(std::holds_alternative<zigzag::vortex::CellReference>(*root));
  const CompilerBindings bindings{
      {"m", {map.result, Type{"Map", {Type{"Int", {}}, Type{"Int", {}}}}}}};

  // 41 passes the guard; the arm binds x and yields it.
  auto hit = compileRun("(match m[1] with { ?x where x > 40 => { x }; "
                        "?x => { 0 } }) | -1",
                        bindings);
  ASSERT_TRUE(produced(hit));
  EXPECT_EQ(ctx.core.render(hit.result), CellValue(std::int64_t{41}));
  EXPECT_EQ(ctx.vm.choiceDepth(), 0U);

  // 7 fails the guard — the unguarded arm wins.
  auto guarded = compileRun("(match m[2] with { ?x where x > 40 => { x }; "
                            "?x => { x * 10 } }) | -1",
                            bindings);
  ASSERT_TRUE(produced(guarded));
  EXPECT_EQ(ctx.core.render(guarded.result), CellValue(std::int64_t{70}));
  EXPECT_EQ(ctx.vm.choiceDepth(), 0U);

  // A missing key fails the read, and `|` yields the fallback.
  auto miss = compileRun("(match m[9] with { ?x where x > 40 => { x }; "
                         "?x => { x * 10 } }) | -1",
                         bindings);
  ASSERT_TRUE(produced(miss));
  EXPECT_EQ(ctx.core.render(miss.result), CellValue(std::int64_t{-1}));
  EXPECT_EQ(ctx.vm.choiceDepth(), 0U);
  EXPECT_EQ(ctx.arena.outstandingMarks(), 0U);
}

TEST(VAgentPatternMatchTest, RecordPatternsDestructureNamedFields) {
  PatternHarness h;
  // Field bindings honestly type as Any (no record-decl metadata), so
  // the arm yields the bound field itself rather than arithmetic. A
  // literal field test and a variable bind share the #FIND chain.
  auto hit = h.compile(
      "match Point{x: 20, y: 22} with { Point{x: 20, y: ?b} => { b } }");
  ASSERT_TRUE(hit) << (hit ? "" : formatDiagnostic(hit.error()));
  h.run(*hit);
  EXPECT_TRUE(h.produced(*hit));
  EXPECT_EQ(h.result(*hit), CellValue(std::int64_t{22}));

  // A literal mismatch exhausts the chain: the shared #Fail surfaces
  // as produced=false, never a VM error.
  auto miss = h.compile(
      "match Point{x: 20, y: 22} with { Point{x: 9, y: ?b} => { b } }");
  ASSERT_TRUE(miss) << (miss ? "" : formatDiagnostic(miss.error()));
  h.run(*miss);
  EXPECT_FALSE(h.produced(*miss));
  EXPECT_EQ(h.vm.choiceDepth(), 0U);
  EXPECT_EQ(h.arena.outstandingMarks(), 0U);
}

TEST(VAgentPatternMatchTest, ExhaustedGuardChainFailsCleanly) {
  // Every arm's guard refuses and no wildcard remains: the chain ends
  // at the shared #Fail, which the statement wrapper reports as a
  // clean halt with produced=false — never a VM error.
  PatternHarness h;
  auto statement = h.compile(
      "match 3 with { ?n where n > 5 => { 1 }; ?n where n > 10 => { 2 } }");
  ASSERT_TRUE(statement) << (statement ? ""
                                       : formatDiagnostic(statement.error()));
  h.run(*statement);
  EXPECT_FALSE(h.produced(*statement));
  EXPECT_EQ(h.vm.choiceDepth(), 0U);
  EXPECT_EQ(h.arena.outstandingMarks(), 0U);
}

TEST(VAgentPatternMatchTest, UnsupportedPatternsRefuseRatherThanMiscompile) {
  PatternHarness h;
  const char *sources[] = {
      // Tuple/list positional patterns await #RANK_AT runtime support.
      "match Point{x: 1, y: 2} with { (?a, ?b) => { a }; _ => { 0 } }",
      "match Point{x: 1, y: 2} with { [?a, ?b] => { a }; _ => { 0 } }",
      // Positional constructor patterns need declaration metadata.
      "match Point{x: 1, y: 2} with { Point(1, 2) => { 1 }; _ => { 0 } }",
      // There is no `Some` pattern; record patterns require their subject
      // kinds.
      "match 5 with { Some(?x) => { x }; _ => { 0 } }",
      "match 5 with { Point{x: ?a} => { a }; _ => { 0 } }",
      // Nested record patterns await cell-ref field extraction: #FIND
      // renders member content, so a compound field cannot be walked.
      "match Outer{inner: Inner{x: 1}} with { "
      "Outer{inner: Inner{x: ?a}} => { a }; _ => { 0 } }",
      "match Outer{inner: Inner{x: 1}} with { "
      "Outer{inner: Some(Inner{x: ?a})} => { a }; _ => { 0 } }",
      // Match-arm guards must stay explicit comparisons.
      "match 5 with { ?n where n => { 1 }; _ => { 0 } }",
  };
  for (const char *source : sources) {
    SCOPED_TRACE(source);
    auto statement = h.compile(source);
    EXPECT_FALSE(statement.has_value()) << "expected refusal: " << source;
  }
}

TEST(VAgentPatternMatchTest, MatchArmsRequireACommonResultType) {
  PatternHarness h;
  auto statement = h.compile("match 1 with { 1 => { 1 }; _ => { \"s\" } }");
  EXPECT_FALSE(statement.has_value());
}

TEST(VAgentPatternMatchTest, LetRecordPatternMissRunsTheElse) {
  // The record-let hit path is covered in vagent_compiler_test; here
  // the field literal mismatches, so the else block's `fail` surfaces
  // as a clean produced=false halt — the binding never escapes.
  PatternHarness h;
  auto miss = h.compile(
      "{ let Point{x: 9, y: ?b} := Point{x: 1, y: 2} else { fail }; b }");
  ASSERT_TRUE(miss) << (miss ? "" : formatDiagnostic(miss.error()));
  h.run(*miss);
  EXPECT_FALSE(h.produced(*miss));
  EXPECT_EQ(h.vm.choiceDepth(), 0U);
  EXPECT_EQ(h.arena.outstandingMarks(), 0U);
}

// Positional `S(p1,…,pn)` resolves position i to the declaration's
// i-th parameter name, then emits the same #FIND chain `S{f: p}`
// produces — parameter types flow into the bindings, so `?a` binds
// Int here where a named record field would honestly type as Any.
TEST(VAgentPatternMatchTest, PositionalCtorPatternsBindByDeclOrder) {
  PatternHarness h;
  const std::map<std::string, std::vector<Parameter>, std::less<>> decls{
      {"Point",
       {Parameter{"x", Type{"Int", {}}, false, {}},
        Parameter{"y", Type{"Int", {}}, false, {}}}}};
  FragmentContext fragments;
  fragments.ctorParams = &decls;
  const auto compileRun = [&](std::string_view source) {
    auto expression = Parser(source).parseExpression();
    EXPECT_TRUE(expression.has_value());
    auto statement = h.compiler.compileStatement(**expression, {},
                                                 ResultUse::Value, &fragments);
    EXPECT_TRUE(statement.has_value())
        << (statement ? "" : formatDiagnostic(statement.error()));
    if (!statement) return CompiledStatement{};
    h.run(*statement);
    return *statement;
  };
  const struct {
    const char *source;
    CellValue expected;
  } cases[] = {
      // a binds x=1, b binds y=2.
      {"match Point{x: 1, y: 2} with { Point(?a, ?b) => { a * 10 + b }; "
       "_ => { 0 } }",
       CellValue(std::int64_t{12})},
      // Literal and wildcard positions mix freely.
      {"match Point{x: 1, y: 2} with { Point(1, ?b) => { b * 100 }; "
       "_ => { 0 } }",
       CellValue(std::int64_t{200})},
      {"match Point{x: 1, y: 2} with { Point(_, 2) => { 5 }; _ => { 0 } }",
       CellValue(std::int64_t{5})},
      // A literal mismatch falls through without binding partials.
      {"match Point{x: 1, y: 2} with { Point(9, ?b) => { b }; "
       "_ => { 7 } }",
       CellValue(std::int64_t{7})},
      // Arm order still decides: the exact literal arm wins over the
      // all-wildcard positional arm.
      {"match Point{x: 3, y: 4} with { Point(3, 4) => { 1 }; "
       "Point(_, _) => { 2 }; _ => { 0 } }",
       CellValue(std::int64_t{1})},
  };
  for (const auto &testCase : cases) {
    SCOPED_TRACE(testCase.source);
    auto statement = compileRun(testCase.source);
    ASSERT_TRUE(h.produced(statement));
    EXPECT_EQ(h.result(statement), testCase.expected);
    EXPECT_EQ(h.vm.choiceDepth(), 0U);
    EXPECT_EQ(h.arena.outstandingMarks(), 0U);
  }
}

TEST(VAgentPatternMatchTest, PositionalCtorPatternsRefuseWithoutMetadata) {
  PatternHarness h;
  const std::map<std::string, std::vector<Parameter>, std::less<>> decls{
      {"Point",
       {Parameter{"x", Type{"Int", {}}, false, {}},
        Parameter{"y", Type{"Int", {}}, false, {}}}}};
  FragmentContext fragments;
  fragments.ctorParams = &decls;
  const auto tryCompile = [&](std::string_view source,
                              const FragmentContext *ctx) {
    auto expression = Parser(source).parseExpression();
    EXPECT_TRUE(expression.has_value());
    return h.compiler.compileStatement(**expression, {}, ResultUse::Value, ctx);
  };
  // No declaration table at all (bare host compile), an unknown
  // constructor name, and arity mismatches all refuse by name.
  EXPECT_FALSE(
      tryCompile("match Point{x: 1, y: 2} with { Point(?a, ?b) => { a }; "
                 "_ => { 0 } }",
                 nullptr)
          .has_value());
  EXPECT_FALSE(tryCompile("match Point{x: 1, y: 2} with { Other(?a) => { a }; "
                          "_ => { 0 } }",
                          &fragments)
                   .has_value());
  EXPECT_FALSE(tryCompile("match Point{x: 1, y: 2} with { Point(?a) => { a }; "
                          "_ => { 0 } }",
                          &fragments)
                   .has_value());
  EXPECT_FALSE(tryCompile("match Point{x: 1, y: 2} with { Point(?a, ?b, ?c) => "
                          "{ a }; _ => { 0 } }",
                          &fragments)
                   .has_value());
  // A positional ctor inside a record field stays refused: #FIND
  // renders member content, not a walkable cell ref.
  EXPECT_FALSE(tryCompile("match Outer{inner: Point{x: 1, y: 2}} with { "
                          "Outer{inner: Point(?a, ?b)} => { a }; _ => { 0 } }",
                          &fragments)
                   .has_value());
}

} // namespace
