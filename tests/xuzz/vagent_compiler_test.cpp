#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include <gtest/gtest.h>

#include "common/xanadu/vagent/compiler.hpp"
#include "common/xanadu/vagent/parser.hpp"
#include "common/xanadu/vortex/worker_context.hpp"

namespace {

using namespace xanadu::vagent;
using zigzag::CellRef;
using zigzag::vortex::CellValue;
using zigzag::vortex::ContractViolationKind;
using zigzag::vortex::OpcodeKind;

struct ScalarHarness {
  zigzag::ArenaManifold arena;
  zigzag::vortex::VortexCore core{arena};
  zigzag::vortex::VortexVM vm{core};
  Compiler compiler{core, vm};

  std::expected<CompiledStatement, Diagnostic>
  compile(std::string_view source, const CompilerBindings &bindings = {},
          ResultUse use = ResultUse::Value) {
    auto expression = Parser(source).parseExpression();
    if (!expression) return std::unexpected(expression.error());
    return compiler.compileStatement(**expression, bindings, use);
  }

  CellRef run(const CompiledStatement &statement,
              std::optional<CellRef> existing = std::nullopt) {
    const auto cursor = existing ? *existing : vm.spawnCursor(statement.entry);
    vm.setCursorOpcode(cursor, statement.entry);
    const auto result = vm.run(cursor);
    EXPECT_TRUE(result.success) << result.errorMessage;
    const auto pc = vm.getCursorOpcode(cursor);
    EXPECT_TRUE(pc);
    if (pc) EXPECT_EQ(vm.getOpcodeKind(*pc), OpcodeKind::Halt);
    return cursor;
  }

  bool produced(const CompiledStatement &statement) {
    const auto value = arena.asBool(statement.produced);
    EXPECT_TRUE(value.has_value());
    return value.value_or(false);
  }
};

// The WorkerContext twin of ScalarHarness: identical compile/run/produced
// surface, but its VortexVM carries the stdlib host-op handler, so `#`-labelled
// Nop ops (#RANK_SIZE/#RANK_AT/#MAP_*/module calls) actually execute instead
// of sitting inert. Lowerings that read ranks or call std:* need this harness.
struct HostHarness {
  zigzag::vortex::WorkerContext ctx;
  Compiler compiler{ctx.core, ctx.vm};

  std::expected<CompiledStatement, Diagnostic>
  compile(std::string_view source, const CompilerBindings &bindings = {},
          ResultUse use = ResultUse::Value) {
    auto expression = Parser(source).parseExpression();
    if (!expression) return std::unexpected(expression.error());
    return compiler.compileStatement(**expression, bindings, use);
  }

  void run(const CompiledStatement &statement) {
    const auto cursor = ctx.vm.spawnCursor(statement.entry);
    ctx.vm.setCursorOpcode(cursor, statement.entry);
    const auto result = ctx.vm.run(cursor);
    EXPECT_TRUE(result.success) << result.errorMessage;
  }

  bool produced(const CompiledStatement &statement) {
    const auto value = ctx.arena.asBool(statement.produced);
    EXPECT_TRUE(value.has_value());
    return value.value_or(false);
  }
};

TEST(VAgentCompilerTest, ArithmeticExecutesOnTheActualVortexVM) {
  ScalarHarness h;
  auto statement = h.compile("1 + 2 * 3 - 4 / 2");
  ASSERT_TRUE(statement) << (statement ? ""
                                       : formatDiagnostic(statement.error()));
  EXPECT_EQ(statement->resultType, (Type{"Int", {}}));
  EXPECT_EQ(h.vm.getOpcodeKind(statement->entry), OpcodeKind::Value);
  h.run(*statement);
  EXPECT_TRUE(h.produced(*statement));
  EXPECT_EQ(h.core.render(statement->result), CellValue(std::int64_t{5}));
  EXPECT_EQ(h.arena.valueKindOf(statement->result), xanadu::ValueKind::Int64);
  EXPECT_EQ(h.vm.choiceDepth(), 0U);
  EXPECT_EQ(h.arena.outstandingMarks(), 0U);
}

TEST(VAgentCompilerTest, FloatingPointAndStringResultsKeepTheirScalarTypes) {
  ScalarHarness h;
  auto real = h.compile("1.5 * 2.0 + 0.5");
  ASSERT_TRUE(real);
  h.run(*real);
  EXPECT_TRUE(h.produced(*real));
  EXPECT_EQ(h.core.render(real->result), CellValue(3.5));
  EXPECT_EQ(h.arena.valueKindOf(real->result), xanadu::ValueKind::Double);
  auto text = h.compile("\"7\" ++ \" bolts\"");
  ASSERT_TRUE(text);
  h.run(*text);
  EXPECT_EQ(text->resultType, (Type{"Str", {}}));
  EXPECT_EQ(h.core.render(text->result), CellValue(std::string("7 bolts")));
}

TEST(VAgentCompilerTest, FalseAndUnitAreSuccessfulValuesRatherThanFailure) {
  ScalarHarness h;
  for (const auto source : {"false", "false == false", "()", "() == ()"}) {
    SCOPED_TRACE(source);
    auto statement = h.compile(source);
    ASSERT_TRUE(statement) << (statement ? ""
                                         : formatDiagnostic(statement.error()));
    h.run(*statement);
    EXPECT_TRUE(h.produced(*statement));
    if (statement->resultType == Type{"Bool", {}})
      EXPECT_EQ(h.core.render(statement->result), CellValue(false));
    else
      EXPECT_EQ(h.core.render(statement->result), CellValue(std::string{}));
  }
}

TEST(VAgentCompilerTest, ComparisonsProduceTheirRightOperandOrFail) {
  ScalarHarness h;
  auto successful = h.compile("2 < 9");
  ASSERT_TRUE(successful);
  h.run(*successful);
  EXPECT_TRUE(h.produced(*successful));
  EXPECT_EQ(h.core.render(successful->result), CellValue(std::int64_t{9}));
  auto failed = h.compile("9 < 2");
  ASSERT_TRUE(failed);
  h.run(*failed);
  EXPECT_FALSE(h.produced(*failed));
  EXPECT_EQ(h.vm.choiceDepth(), 0U);
}

TEST(VAgentCompilerTest, OrderedIntComparisonsRetainPrecisionBeyondDouble) {
  ScalarHarness h;
  auto statement = h.compile("9007199254740992 < 9007199254740993");
  ASSERT_TRUE(statement);
  h.run(*statement);
  EXPECT_TRUE(h.produced(*statement));
  EXPECT_EQ(h.core.render(statement->result),
            CellValue(std::int64_t{9007199254740993}));
}

TEST(VAgentCompilerTest, AStatementKeepsOnlyItsFirstSuccessfulAlternative) {
  ScalarHarness h;
  auto statement = h.compile("1 | 2 | 3");
  ASSERT_TRUE(statement);
  h.run(*statement);
  EXPECT_TRUE(h.produced(*statement));
  EXPECT_EQ(h.core.render(statement->result), CellValue(std::int64_t{1}));
  EXPECT_EQ(h.vm.choiceDepth(), 0U);
}

TEST(VAgentCompilerTest, AFailingRightOperandRetriesEarlierAlternatives) {
  ScalarHarness h;
  for (const auto source :
       {"(1 | 2) == 2", "2 == (1 | 2)", "((1 | 2) == 2) & 7"}) {
    SCOPED_TRACE(source);
    auto statement = h.compile(source);
    ASSERT_TRUE(statement) << (statement ? ""
                                         : formatDiagnostic(statement.error()));
    h.run(*statement);
    EXPECT_TRUE(h.produced(*statement));
    EXPECT_EQ(h.core.render(statement->result),
              CellValue(std::int64_t{
                  source == std::string_view("((1 | 2) == 2) & 7") ? 7 : 2}));
    EXPECT_EQ(h.vm.choiceDepth(), 0U);
  }
}

TEST(VAgentCompilerTest, ReversibleAssignmentRollsBackTheRejectedArm) {
  ScalarHarness h;
  const auto budget = h.arena.makeScalarCell(std::int64_t{5});
  CompilerBindings bindings{{"budget", {budget, Type{"Int", {}}}}};
  // §8.4 puts assignment at level 1 — loosest — so `budget <- 1 & …` now
  // parses as `budget <- (1 & …)`. The inner parens keep the landed
  // reading `(budget <- 1) & (budget > 2) & "first"` this test means:
  // assign, then fail the comparison, then roll the write back.
  auto statement = h.compile("((budget <- 1) & budget > 2 & \"first\") | "
                             "((budget <- 3) & \"second\")",
                             bindings);
  ASSERT_TRUE(statement) << (statement ? ""
                                       : formatDiagnostic(statement.error()));
  EXPECT_EQ(h.core.render(budget), CellValue(std::int64_t{5}));
  h.run(*statement);
  EXPECT_TRUE(h.produced(*statement));
  EXPECT_EQ(h.core.render(statement->result), CellValue(std::string("second")));
  EXPECT_EQ(h.core.render(budget), CellValue(std::int64_t{3}));
  EXPECT_EQ(h.vm.choiceDepth(), 0U);
}

TEST(VAgentCompilerTest, FailedStatementsUndoWritesAndReturnNoValue) {
  ScalarHarness h;
  const auto value = h.arena.makeScalarCell(std::int64_t{5});
  auto statement =
      h.compile("value <- 1 & fail", {{"value", {value, Type{"Int", {}}}}});
  ASSERT_TRUE(statement);
  EXPECT_FALSE(statement->resultType.has_value());
  h.run(*statement);
  EXPECT_FALSE(h.produced(*statement));
  EXPECT_EQ(h.core.render(value), CellValue(std::int64_t{5}));
  EXPECT_EQ(h.vm.choiceDepth(), 0U);
}

TEST(VAgentCompilerTest, RootAssignmentProducesUnitAndKeepsItsFirstRhsResult) {
  ScalarHarness h;
  const auto value = h.arena.makeScalarCell(std::int64_t{0});
  auto statement =
      h.compile("value := (2 | 3)", {{"value", {value, Type{"Int", {}}}}});
  ASSERT_TRUE(statement);
  h.run(*statement);
  EXPECT_TRUE(h.produced(*statement));
  EXPECT_EQ(statement->resultType, (Type{"()", {}}));
  EXPECT_EQ(h.core.render(value), CellValue(std::int64_t{2}));
  EXPECT_EQ(h.core.render(statement->result), CellValue(std::string{}));
}

TEST(VAgentCompilerTest,
     NegationUsesSuccessAndFailureRatherThanValueTruthiness) {
  ScalarHarness h;
  for (const auto source : {"not fail", "not (1 > 2)"}) {
    auto statement = h.compile(source);
    ASSERT_TRUE(statement);
    h.run(*statement);
    EXPECT_TRUE(h.produced(*statement));
    EXPECT_EQ(statement->resultType, (Type{"()", {}}));
  }
  for (const auto source : {"not ()", "not 0", "not (1 < 2)"}) {
    auto statement = h.compile(source);
    ASSERT_TRUE(statement);
    h.run(*statement);
    EXPECT_FALSE(h.produced(*statement));
  }
}

TEST(VAgentCompilerTest, NegationRollsBackSpeculativeWritesOnEitherPath) {
  ScalarHarness h;
  const auto value = h.arena.makeScalarCell(std::int64_t{5});
  CompilerBindings bindings{{"value", {value, Type{"Int", {}}}}};
  for (const auto source : {"not (value <- 1 & fail)", "not (value <- 1)"}) {
    auto statement = h.compile(source, bindings);
    ASSERT_TRUE(statement);
    h.run(*statement);
    EXPECT_EQ(h.core.render(value), CellValue(std::int64_t{5}));
    EXPECT_EQ(h.vm.choiceDepth(), 0U);
  }
}

TEST(VAgentCompilerTest, SuccessAndFailurePreserveTheCallersChoiceBarrier) {
  for (const auto source : {"value <- 3", "value <- 3 & fail"}) {
    ScalarHarness h;
    const auto value = h.arena.makeScalarCell(std::int64_t{5});
    auto statement   = h.compile(source, {{"value", {value, Type{"Int", {}}}}});
    ASSERT_TRUE(statement);
    const auto outerAlternative = h.vm.mintOpcode(OpcodeKind::Halt);
    const auto cursor           = h.vm.spawnCursor(statement->entry);
    h.vm.pushChoicePoint(cursor, outerAlternative);
    h.run(*statement, cursor);
    EXPECT_EQ(h.vm.choiceDepth(), 1U);
    EXPECT_EQ(h.arena.outstandingMarks(), 1U);
    EXPECT_TRUE(h.vm.backtrack(cursor));
    EXPECT_EQ(h.vm.getCursorOpcode(cursor), outerAlternative);
    EXPECT_EQ(h.core.render(value), CellValue(std::int64_t{5}));
    EXPECT_EQ(h.vm.choiceDepth(), 0U);
  }
}

TEST(VAgentCompilerTest, ExistingGraphsReadFreshBindingValuesOnEachRun) {
  ScalarHarness h;
  const auto value = h.arena.makeScalarCell(std::int64_t{1});
  auto statement =
      h.compile("value + 1", {{"value", {value, Type{"Int", {}}}}});
  ASSERT_TRUE(statement);
  const auto cursor = h.run(*statement);
  EXPECT_EQ(h.core.render(statement->result), CellValue(std::int64_t{2}));
  ASSERT_TRUE(
      h.core.writeValue(value, 0, std::nullopt, CellValue(std::int64_t{9})));
  h.run(*statement, cursor);
  EXPECT_EQ(h.core.render(statement->result), CellValue(std::int64_t{10}));
}

TEST(VAgentCompilerTest, RepeatedFailureDoesNotLeaveAStaleProducedFlag) {
  ScalarHarness h;
  const auto value = h.arena.makeScalarCell(std::int64_t{1});
  auto statement =
      h.compile("value > 0", {{"value", {value, Type{"Int", {}}}}});
  ASSERT_TRUE(statement);
  const auto cursor = h.run(*statement);
  EXPECT_TRUE(h.produced(*statement));
  ASSERT_TRUE(
      h.core.writeValue(value, 0, std::nullopt, CellValue(std::int64_t{-1})));
  h.run(*statement, cursor);
  EXPECT_FALSE(h.produced(*statement));
}

TEST(VAgentCompilerTest, CanonicalLiteralsIncludeSignedMinimumAndNegativeZero) {
  ScalarHarness h;
  auto minimum = h.compile("-0x08000000000000000");
  ASSERT_TRUE(minimum);
  h.run(*minimum);
  EXPECT_EQ(h.core.render(minimum->result),
            CellValue(std::numeric_limits<std::int64_t>::min()));
  auto zero = h.compile("-0.0");
  ASSERT_TRUE(zero);
  h.run(*zero);
  ASSERT_TRUE(h.arena.asDouble(zero->result));
  EXPECT_FALSE(std::signbit(*h.arena.asDouble(zero->result)));
}

TEST(VAgentCompilerTest, DivisionDomainGuardsBecomeOrdinaryFailure) {
  ScalarHarness h;
  for (const auto source :
       {"1 / 0", "1 % 0", "1.0 / 0.0", "-9223372036854775808 / -1",
        "-9223372036854775808 % -1"}) {
    SCOPED_TRACE(source);
    auto statement = h.compile(source);
    ASSERT_TRUE(statement) << (statement ? ""
                                         : formatDiagnostic(statement.error()));
    h.run(*statement);
    EXPECT_FALSE(h.produced(*statement));
    EXPECT_EQ(h.vm.choiceDepth(), 0U);
  }
}

TEST(VAgentCompilerTest,
     NumericContractFaultsFollowTheAdapterBacktrackContract) {
  ScalarHarness h;
  const auto value = h.arena.makeScalarCell(std::int64_t{5});
  auto statement   = h.compile("value <- 2 & (9223372036854775807 + 1)",
                               {{"value", {value, Type{"Int", {}}}}});
  ASSERT_TRUE(statement);
  const auto cursor = h.vm.spawnCursor(statement->entry);
  const auto result = h.vm.run(cursor);
  EXPECT_FALSE(result.success);
  EXPECT_EQ(result.contractViolation, ContractViolationKind::Precondition);
  EXPECT_EQ(h.vm.choiceDepth(), 1U);
  ASSERT_TRUE(h.vm.backtrack(cursor));
  const auto recovered = h.vm.run(cursor);
  EXPECT_TRUE(recovered.success) << recovered.errorMessage;
  EXPECT_FALSE(h.produced(*statement));
  EXPECT_EQ(h.core.render(value), CellValue(std::int64_t{5}));
}

TEST(VAgentCompilerTest, WhileLoopsUntilItsConditionFails) {
  ScalarHarness h;
  const auto counter = h.arena.makeScalarCell(std::int64_t{0});
  const auto total   = h.arena.makeScalarCell(std::int64_t{0});
  auto statement = h.compile("while counter < 5 do { total := total + counter; "
                             "counter := counter + 1 }",
                             {{"counter", {counter, Type{"Int", {}}}},
                              {"total", {total, Type{"Int", {}}}}});
  ASSERT_TRUE(statement.has_value());
  h.run(*statement);
  EXPECT_TRUE(h.produced(*statement));
  EXPECT_EQ(h.core.render(counter), CellValue(std::int64_t{5}));
  EXPECT_EQ(h.core.render(total), CellValue(std::int64_t{10}));
}

TEST(VAgentCompilerTest, WhileWithAFalseConditionNeverRunsItsBody) {
  ScalarHarness h;
  const auto counter = h.arena.makeScalarCell(std::int64_t{0});
  auto statement     = h.compile("while counter < 0 do counter := counter + 1",
                                 {{"counter", {counter, Type{"Int", {}}}}});
  ASSERT_TRUE(statement.has_value());
  h.run(*statement);
  EXPECT_TRUE(h.produced(*statement));
  EXPECT_EQ(h.core.render(counter), CellValue(std::int64_t{0}));
}

// `for x in list` reads its iterable through #RANK_SIZE/#RANK_AT — `#` host
// ops, so these need HostHarness's WorkerContext stdlib handler the bare
// ScalarHarness VM does not register.
TEST(VAgentCompilerTest, ForRunsItsBodyOncePerElement) {
  HostHarness h;
  const auto n   = h.ctx.arena.makeScalarCell(std::int64_t{0});
  auto statement = h.compile("for x in [1, 2, 3, 4] do { n := n + 1 }",
                             {{"n", {n, Type{"Int", {}}}}});
  ASSERT_TRUE(statement.has_value())
      << (statement ? "" : statement.error().detail);
  h.run(*statement);
  EXPECT_EQ(h.ctx.core.render(n), CellValue(std::int64_t{4}));
}

TEST(VAgentCompilerTest, ForIteratesAListBindingEachElement) {
  HostHarness h;
  const auto total = h.ctx.arena.makeScalarCell(std::int64_t{0});
  auto statement = h.compile("for x in [1, 2, 3, 4] do { total := total + x }",
                             {{"total", {total, Type{"Int", {}}}}});
  ASSERT_TRUE(statement.has_value())
      << (statement ? "" : statement.error().detail);
  h.run(*statement);
  EXPECT_TRUE(h.produced(*statement));
  EXPECT_EQ(h.ctx.core.render(total), CellValue(std::int64_t{10}));
}

TEST(VAgentCompilerTest, ForOverAnEmptyListNeverRunsItsBody) {
  HostHarness h;
  const auto n = h.ctx.arena.makeScalarCell(std::int64_t{0});
  // `[]` is List<any>, so `x` binds Any — the body must not depend on x's
  // element type to prove the loop simply never runs.
  auto statement =
      h.compile("for x in [] do { n := n + 1 }", {{"n", {n, Type{"Int", {}}}}});
  ASSERT_TRUE(statement.has_value())
      << (statement ? "" : statement.error().detail);
  h.run(*statement);
  EXPECT_TRUE(h.produced(*statement));
  EXPECT_EQ(h.ctx.core.render(n), CellValue(std::int64_t{0}));
}

// `for k in map` iterates the keys (#MAP_KEYS → the shared rank walk) and
// `for (k, v) in map` additionally binds each value through #MAP_GET —
// both `#` host ops, so HostHarness again.
TEST(VAgentCompilerTest, ForIteratesMapKeysAndKeyValuePairs) {
  HostHarness h;
  const auto mapType = Type{"Map", {Type{"Str", {}}, Type{"Int", {}}}};
  auto mapStmt       = h.compile("Map { \"a\": 1, \"b\": 2, \"c\": 3 }");
  ASSERT_TRUE(mapStmt.has_value()) << (mapStmt ? "" : mapStmt.error().detail);
  h.run(*mapStmt);
  ASSERT_TRUE(h.produced(*mapStmt));
  const CompilerBindings mbind{{"m", {mapStmt->result, mapType}}};

  // Single binding receives each key — three entries, so three bodies.
  const auto n             = h.ctx.arena.makeScalarCell(std::int64_t{0});
  CompilerBindings keyBind = mbind;
  keyBind.emplace("n", CompilerBinding{n, Type{"Int", {}}, false});
  auto keys = h.compile("for k in m do { n := n + 1 }", keyBind);
  ASSERT_TRUE(keys.has_value()) << (keys ? "" : keys.error().detail);
  h.run(*keys);
  EXPECT_TRUE(h.produced(*keys));
  EXPECT_EQ(h.ctx.core.render(n), CellValue(std::int64_t{3}));

  // (k, v) destructures — the Int values sum to 1+2+3.
  const auto total          = h.ctx.arena.makeScalarCell(std::int64_t{0});
  CompilerBindings pairBind = mbind;
  pairBind.emplace("total", CompilerBinding{total, Type{"Int", {}}, false});
  auto pairs = h.compile("for (k, v) in m do { total := total + v }", pairBind);
  ASSERT_TRUE(pairs.has_value()) << (pairs ? "" : pairs.error().detail);
  h.run(*pairs);
  EXPECT_TRUE(h.produced(*pairs));
  EXPECT_EQ(h.ctx.core.render(total), CellValue(std::int64_t{6}));
}

// `for i in a..b` / `a to b [by c]` iterates the inclusive Int range
// arithmetically — no rank and no `#` host op — so ScalarHarness's bare VM
// runs it. The `(hi-cur)*step >= 0 && step != 0` bound admits ascending,
// descending and stepped forms and yields zero iterations when the step
// cannot reach the far bound or is zero.
TEST(VAgentCompilerTest, ForIteratesAnInclusiveIntRange) {
  ScalarHarness h;
  const auto total = h.arena.makeScalarCell(std::int64_t{0});
  auto statement   = h.compile("for i in 1..5 do { total := total + i }",
                               {{"total", {total, Type{"Int", {}}}}});
  ASSERT_TRUE(statement.has_value())
      << (statement ? "" : statement.error().detail);
  h.run(*statement);
  EXPECT_TRUE(h.produced(*statement));
  EXPECT_EQ(h.core.render(total), CellValue(std::int64_t{15}));

  // `to` spells the same inclusive range; expressions evaluate once.
  const auto n = h.arena.makeScalarCell(std::int64_t{0});
  auto counted = h.compile("for i in 2 to 4 do { n := n + 1 }",
                           {{"n", {n, Type{"Int", {}}}}});
  ASSERT_TRUE(counted.has_value()) << (counted ? "" : counted.error().detail);
  h.run(*counted);
  EXPECT_EQ(h.core.render(n), CellValue(std::int64_t{3}));

  // A `by` step strides the same inclusive interval: 1,3,5,7,9.
  const auto stepped = h.arena.makeScalarCell(std::int64_t{0});
  auto byTwo = h.compile("for i in 1 to 9 by 2 do { stepped := stepped + i }",
                         {{"stepped", {stepped, Type{"Int", {}}}}});
  ASSERT_TRUE(byTwo.has_value()) << (byTwo ? "" : byTwo.error().detail);
  h.run(*byTwo);
  EXPECT_EQ(h.core.render(stepped), CellValue(std::int64_t{25}));

  // A negative step walks the interval down: 5,4,3,2,1.
  const auto down = h.arena.makeScalarCell(std::int64_t{0});
  auto backward   = h.compile("for i in 5 to 1 by -1 do { down := down + i }",
                              {{"down", {down, Type{"Int", {}}}}});
  ASSERT_TRUE(backward.has_value())
      << (backward ? "" : backward.error().detail);
  h.run(*backward);
  EXPECT_EQ(h.core.render(down), CellValue(std::int64_t{15}));

  // The default +1 step cannot descend, and a zero step never advances —
  // both run zero iterations rather than looping.
  const auto empty = h.arena.makeScalarCell(std::int64_t{0});
  for (const auto source : {"for i in 5..1 do { empty := empty + 1 }",
                            "for i in 1 to 5 by 0 do { empty := empty + 1 }"}) {
    SCOPED_TRACE(source);
    auto run = h.compile(source, {{"empty", {empty, Type{"Int", {}}}}});
    ASSERT_TRUE(run.has_value()) << (run ? "" : run.error().detail);
    h.run(*run);
  }
  EXPECT_EQ(h.core.render(empty), CellValue(std::int64_t{0}));
}

// `str[start..end]` / `str[start to end]` lowers to StrSlice's 1-based
// inclusive interval — the same op single-char `s[k]` uses as [k,k].
// Map/tuple slicing still refuse (no rank-slice semantics for them).
TEST(VAgentCompilerTest, StringSliceLowersToInclusiveStrSlice) {
  ScalarHarness h;
  auto slice = h.compile(R"("hello"[2..4])");
  ASSERT_TRUE(slice.has_value()) << (slice ? "" : slice.error().detail);
  EXPECT_EQ(slice->resultType, (Type{"Str", {}}));
  h.run(*slice);
  EXPECT_TRUE(h.produced(*slice));
  EXPECT_EQ(h.core.render(slice->result), CellValue(std::string("ell")));

  // `to` spells the same bounds; end == start-1 is the empty slice.
  auto to = h.compile(R"("hello"[1 to 2])");
  ASSERT_TRUE(to.has_value()) << (to ? "" : to.error().detail);
  h.run(*to);
  EXPECT_EQ(h.core.render(to->result), CellValue(std::string("he")));

  auto empty = h.compile(R"("hello"[3..2])");
  ASSERT_TRUE(empty.has_value()) << (empty ? "" : empty.error().detail);
  h.run(*empty);
  EXPECT_EQ(h.core.render(empty->result), CellValue(std::string{}));

  // Bounds are expressions evaluated once; a non-Str/non-List base refuses.
  auto dyn = h.compile(R"({ let lo := 2; "hello"[lo..4] })");
  ASSERT_TRUE(dyn.has_value()) << (dyn ? "" : dyn.error().detail);
  h.run(*dyn);
  EXPECT_EQ(h.core.render(dyn->result), CellValue(std::string("ell")));

  auto mapSlice = h.compile(R"(Map { "a": 1 }[1..2])");
  ASSERT_FALSE(mapSlice);
}

// `list[start..end]` lowers to the #RANK_SLICE host op — the rank analogue
// of StrSlice's 1-based inclusive interval — so like `list[i]` it needs
// HostHarness's WorkerContext stdlib handler. Slice then index to observe
// the elements; the slice itself is a rank head ref, not a scalar.
TEST(VAgentCompilerTest, ListSliceLowersToRankSlice) {
  HostHarness h;
  auto sum = h.compile("{ let s := [10, 20, 30, 40][2..3]; s[1] + s[2] }");
  ASSERT_TRUE(sum.has_value()) << (sum ? "" : sum.error().detail);
  h.run(*sum);
  EXPECT_EQ(h.ctx.core.render(sum->result), CellValue(std::int64_t{50}));

  // `to` spells the same bounds; negative indices wrap from the end.
  auto neg = h.compile("{ let s := [10, 20, 30, 40][-2..-1]; s[1] + s[2] }");
  ASSERT_TRUE(neg.has_value()) << (neg ? "" : neg.error().detail);
  h.run(*neg);
  EXPECT_EQ(h.ctx.core.render(neg->result), CellValue(std::int64_t{70}));

  // Map/tuple Range indexing still refuses before minting.
  EXPECT_FALSE(h.compile(R"(Map { "a": 1 }[1..2])"));
  EXPECT_FALSE(h.compile("(1, 2)[1..2]"));
}

// A standalone `a..b`/`a to b [by c]` is a first-class List<Int> value —
// #RANGE_LIST materializes the same inclusive sequence `for` iterates
// arithmetically, so indexing/slicing/nested-for all reuse list rules.
TEST(VAgentCompilerTest, RangeLiteralMaterializesToListOfInt) {
  HostHarness h;
  auto forward = h.compile("{ let r := 1..5; r[1] + r[5] }");
  ASSERT_TRUE(forward.has_value()) << (forward ? "" : forward.error().detail);
  h.run(*forward);
  EXPECT_EQ(h.ctx.core.render(forward->result), CellValue(std::int64_t{6}));

  // `by c` steps and descending bounds produce the same sequence `for`
  // would walk: 1 to 9 by 2 → [1,3,5,7,9]; 5 to 1 by -1 → [5..1].
  auto stepped = h.compile("{ let r := 1 to 9 by 2; r[1] + r[4] }");
  ASSERT_TRUE(stepped.has_value()) << (stepped ? "" : stepped.error().detail);
  h.run(*stepped);
  EXPECT_EQ(h.ctx.core.render(stepped->result), CellValue(std::int64_t{8}));

  auto down = h.compile("{ let r := 5 to 1 by -1; r[1] + r[5] }");
  ASSERT_TRUE(down.has_value()) << (down ? "" : down.error().detail);
  h.run(*down);
  EXPECT_EQ(h.ctx.core.render(down->result), CellValue(std::int64_t{6}));

  // A materialized range iterates and slices like any List<Int>.
  auto nested = h.compile(
      "{ let r := 1..4; let n := 0; for x in r do { n := n + x }; n }");
  ASSERT_TRUE(nested.has_value()) << (nested ? "" : nested.error().detail);
  h.run(*nested);
  EXPECT_EQ(h.ctx.core.render(nested->result), CellValue(std::int64_t{10}));
}

// MicroVersion comparisons are Bool-valued and order by
// MicroversionId::operator<=> (segment-wise branch-ordinal then number),
// NOT by the lexical order of the "@…" str() cells — "@aa1" (branch 27)
// sorts AFTER "@z1" (branch 26) even though "aa" < "z" as strings. #HYPER_CMP
// is a host op, so this needs the WorkerContext harness.
TEST(VAgentCompilerTest, MicroVersionComparisonsUseMicroversionIdOrder) {
  HostHarness h;
  const auto check = [&](std::string_view source, bool expected) {
    auto statement = h.compile(source);
    ASSERT_TRUE(statement) << (statement ? "" : statement.error().detail);
    EXPECT_EQ(statement->resultType, (Type{"Bool", {}}));
    h.run(*statement);
    EXPECT_EQ(h.ctx.core.render(statement->result), CellValue(expected))
        << source;
  };
  check("@a1 == @a1", true);
  check("@a1 != @b1", true);
  check("@a1 < @b1", true); // branch a(1) < b(2)
  check("@b1 > @a1", true);
  check("@a1 <= @a1", true);
  check("@b1 >= @a1", true);
  check("@a1 >= @b1", false);
  // The case string comparison gets wrong: branch aa is ordinal 27 > z(26),
  // so @aa1 > @z1 even though "@aa1" < "@z1" lexically.
  check("@aa1 > @z1", true);
  check("@z1 < @aa1", true);
  check("@aa1 < @z1", false);
}

TEST(VAgentCompilerTest, UnsupportedSyntaxAndNamesRefuseBeforeMinting) {
  ScalarHarness h;
  // `[1, 2]` (List), `none` (Opt), `while`, single-binding `for x in
  // list`/`map`, `for (k, v) in map`, `for i in a..b`/`a to b [by c]`
  // and standalone range literals (now List<Int> via #RANGE_LIST) all
  // have lowerings — they compile rather than refuse, so they left this
  // list. For-destructuring over a non-map, for-believes, durations and
  // unresolved names still refuse before any cell mints.
  for (const auto source :
       {"unknown", "method()", "for (k, v) in [1] do ()", "1s"}) {
    SCOPED_TRACE(source);
    const auto before = h.arena.cellCount();
    auto statement    = h.compile(source);
    ASSERT_FALSE(statement);
    EXPECT_EQ(h.arena.cellCount(), before);
    EXPECT_EQ(h.vm.choiceDepth(), 0U);
  }
}

TEST(VAgentCompilerTest,
     PreflightRejectsTypeCoercionsAndSpeculativeIrreversibility) {
  ScalarHarness h;
  const auto value = h.arena.makeScalarCell(std::int64_t{5});
  CompilerBindings bindings{{"value", {value, Type{"Int", {}}}}};
  for (const auto source : {"1 + 2.0", "\"1\" + \"2\"", "(value := 1) | ()",
                            "value := \"bad\"", "true < false"}) {
    SCOPED_TRACE(source);
    const auto before = h.arena.cellCount();
    EXPECT_FALSE(h.compile(source, bindings));
    EXPECT_EQ(h.arena.cellCount(), before);
  }
}

TEST(VAgentCompilerTest, BindingDeclarationsAndActualCellKindsMustAgree) {
  ScalarHarness h;
  const auto text   = h.arena.makeCell("42");
  const auto before = h.arena.cellCount();
  EXPECT_FALSE(h.compile("value", {{"value", {text, Type{"Int", {}}}}}));
  EXPECT_FALSE(h.compile("value", {{"value", {text, Type{"Record", {}}}}}));
  EXPECT_FALSE(h.compile(
      "value",
      {{"value", {zigzag::ArenaManifold::refOf(100000), Type{"Int", {}}}}}));
  EXPECT_EQ(h.arena.cellCount(), before);
}

TEST(VAgentCompilerTest,
     CompilationRefusesLiveMarksAndForeignVMsWithoutMinting) {
  ScalarHarness h;
  auto expression = Parser("1").parseExpression();
  ASSERT_TRUE(expression);
  const auto before = h.arena.cellCount();
  const auto mark   = h.arena.mark();
  EXPECT_FALSE(h.compiler.compileStatement(**expression));
  EXPECT_EQ(h.arena.cellCount(), before);
  EXPECT_TRUE(h.arena.release(mark));
  zigzag::ArenaManifold otherArena;
  zigzag::vortex::VortexCore otherCore(otherArena);
  zigzag::vortex::VortexVM otherVM(otherCore);
  EXPECT_FALSE(Compiler(h.core, otherVM).compileStatement(**expression));
  EXPECT_EQ(h.arena.cellCount(), before);
}

TEST(VAgentCompilerTest, MalformedAstAndCompilerBudgetsRefuseBeforeMinting) {
  ScalarHarness h;
  Expr invalid;
  invalid.kind = ExprKind::Unary;
  invalid.text = "-";
  invalid.children.push_back(nullptr);
  const auto before = h.arena.cellCount();
  EXPECT_FALSE(h.compiler.compileStatement(invalid));
  auto expression = Parser("1 + 2").parseExpression();
  ASSERT_TRUE(expression);
  EXPECT_FALSE(Compiler(h.core, h.vm, ScalarCompilerLimits{2, 256})
                   .compileStatement(**expression));
  EXPECT_FALSE(Compiler(h.core, h.vm, ScalarCompilerLimits{100, 1})
                   .compileStatement(**expression));
  EXPECT_EQ(h.arena.cellCount(), before);
}

TEST(VAgentCompilerTest, BlocksTakeEachStatementsFirstResult) {
  ScalarHarness h;
  auto block = h.compile("{ 1 | 2; 3 | 4 }");
  ASSERT_TRUE(block);
  h.run(*block);
  EXPECT_TRUE(h.produced(*block));
  EXPECT_EQ(h.core.render(block->result), CellValue(std::int64_t{3}));
  EXPECT_EQ(h.vm.choiceDepth(), 0U);
  auto noRetry = h.compile("{ 1 | 2 } == 2");
  ASSERT_TRUE(noRetry);
  h.run(*noRetry);
  EXPECT_FALSE(h.produced(*noRetry));
  auto empty = h.compile("{}");
  ASSERT_TRUE(empty);
  h.run(*empty);
  EXPECT_TRUE(h.produced(*empty));
  EXPECT_EQ(empty->resultType, (Type{"()", {}}));
}

TEST(VAgentCompilerTest, LexicalShadowInitializerReadsOuterBinding) {
  ScalarHarness h;
  const auto outer = h.arena.makeScalarCell(std::int64_t{10});
  const CompilerBindings bindings{{"value", {outer, Type{"Int", {}}}}};
  auto block =
      h.compile("{ let value := value + 1; "
                "{ let value: Int := value + 2; value := value + 3 }; value }",
                bindings);
  ASSERT_TRUE(block) << (block ? "" : formatDiagnostic(block.error()));
  h.run(*block);
  EXPECT_TRUE(h.produced(*block));
  EXPECT_EQ(h.core.render(block->result), CellValue(std::int64_t{11}));
  EXPECT_EQ(h.core.render(outer), CellValue(std::int64_t{10}));
}

TEST(VAgentCompilerTest, LocalInitializersAreBoundedAndReinitializedOnRerun) {
  ScalarHarness h;
  const auto outer = h.arena.makeScalarCell(std::int64_t{1});
  const CompilerBindings bindings{{"value", {outer, Type{"Int", {}}}}};
  auto block = h.compile("{ let local := value | 20; local + 1 }", bindings);
  ASSERT_TRUE(block);
  const auto cursor = h.run(*block);
  EXPECT_EQ(h.core.render(block->result), CellValue(std::int64_t{2}));
  ASSERT_TRUE(
      h.core.writeValue(outer, 0, std::nullopt, CellValue(std::int64_t{8})));
  h.run(*block, cursor);
  EXPECT_TRUE(h.produced(*block));
  EXPECT_EQ(h.core.render(block->result), CellValue(std::int64_t{9}));
}

TEST(VAgentCompilerTest, FailedNestedBlockRollsBackItsWholeEnclosingStatement) {
  ScalarHarness h;
  const auto value = h.arena.makeScalarCell(std::int64_t{9});
  const CompilerBindings bindings{{"value", {value, Type{"Int", {}}}}};
  auto block = h.compile("{ value := 1; { value := 2; fail } }", bindings);
  ASSERT_TRUE(block);
  h.run(*block);
  EXPECT_FALSE(h.produced(*block));
  EXPECT_EQ(h.core.render(value), CellValue(std::int64_t{9}));
  EXPECT_EQ(h.vm.choiceDepth(), 0U);
  EXPECT_EQ(h.arena.outstandingMarks(), 0U);
}

TEST(VAgentCompilerTest, BlockFailureAllowsSurroundingAlternative) {
  ScalarHarness h;
  const auto value = h.arena.makeScalarCell(std::int64_t{9});
  const CompilerBindings bindings{{"value", {value, Type{"Int", {}}}}};
  auto block = h.compile("{ value <- 1; fail } | { value <- 2; 3 }", bindings);
  ASSERT_TRUE(block);
  h.run(*block);
  EXPECT_TRUE(h.produced(*block));
  EXPECT_EQ(h.core.render(value), CellValue(std::int64_t{2}));
  EXPECT_EQ(h.core.render(block->result), CellValue(std::int64_t{3}));
}

TEST(VAgentCompilerTest, IfTestsSuccessIncludingSuccessfulFalseComparison) {
  ScalarHarness h;
  for (const auto source :
       {"if 0 then 1 else 2", "if false == false then 1 else 2",
        "if (1 | 2) == 2 then 1 else 2"}) {
    SCOPED_TRACE(source);
    auto branch = h.compile(source);
    ASSERT_TRUE(branch);
    h.run(*branch);
    EXPECT_TRUE(h.produced(*branch));
    EXPECT_EQ(h.core.render(branch->result), CellValue(std::int64_t{1}));
  }
  auto failed = h.compile("if fail then 1 else 2");
  ASSERT_TRUE(failed);
  h.run(*failed);
  EXPECT_EQ(h.core.render(failed->result), CellValue(std::int64_t{2}));
}

TEST(VAgentCompilerTest, SelectedThenFailureNeverRunsElse) {
  ScalarHarness h;
  const auto value = h.arena.makeScalarCell(std::int64_t{9});
  const CompilerBindings bindings{{"value", {value, Type{"Int", {}}}}};
  auto branch =
      h.compile("if 1 then { value := 1; fail } else value := 2", bindings);
  ASSERT_TRUE(branch);
  h.run(*branch);
  EXPECT_FALSE(h.produced(*branch));
  EXPECT_EQ(h.core.render(value), CellValue(std::int64_t{9}));
}

TEST(VAgentCompilerTest, ConditionalCutsConditionAlternativesBeforeItsArm) {
  ScalarHarness h;
  auto branch = h.compile("if 1 | 2 then (3 | 4) else 5");
  ASSERT_TRUE(branch);
  h.run(*branch);
  EXPECT_TRUE(h.produced(*branch));
  EXPECT_EQ(h.core.render(branch->result), CellValue(std::int64_t{3}));
  auto retryArm = h.compile("(if 1 then (3 | 4) else 5) == 4");
  ASSERT_TRUE(retryArm);
  h.run(*retryArm);
  EXPECT_TRUE(h.produced(*retryArm));
  EXPECT_EQ(h.core.render(retryArm->result), CellValue(std::int64_t{4}));
}

TEST(VAgentCompilerTest, ConditionalWithoutElseIsTotalAndUnitTyped) {
  ScalarHarness h;
  auto branch = h.compile("if fail then ()");
  ASSERT_TRUE(branch);
  h.run(*branch);
  EXPECT_TRUE(h.produced(*branch));
  EXPECT_EQ(branch->resultType, (Type{"()", {}}));
}

TEST(VAgentCompilerTest, ScopeAndConditionErrorsMintNoGraph) {
  ScalarHarness h;
  const auto value = h.arena.makeScalarCell(std::int64_t{9});
  const CompilerBindings bindings{{"value", {value, Type{"Int", {}}}}};
  for (const auto source :
       {"{ let local := 1; { let hidden := 2 }; hidden }",
        "{ let local := 1; let local := 2 }", "{ let local: Str := 1; local }",
        "{ let _: Int := 1 }", "if value <- 1 then () else ()",
        "if { value := 1; () } then () else ()", "if 1 then 2",
        "if 1 then 2 else ()", "(if 1 then value := 1 else value := 2) | ()",
        "{ value := 1 } | ()"}) {
    SCOPED_TRACE(source);
    const auto before = h.arena.cellCount();
    EXPECT_FALSE(h.compile(source, bindings));
    EXPECT_EQ(h.arena.cellCount(), before);
    EXPECT_EQ(h.core.render(value), CellValue(std::int64_t{9}));
  }
}

TEST(VAgentCompilerTest, BoundedAssignmentStillParticipatesInOuterRollback) {
  ScalarHarness h;
  const auto value = h.arena.makeScalarCell(std::int64_t{9});
  const CompilerBindings bindings{{"value", {value, Type{"Int", {}}}}};
  auto statement = h.compile("{ value := 1 | 2; value }", bindings);
  ASSERT_TRUE(statement);
  const auto outerHalt = h.vm.mintOpcode(OpcodeKind::Halt);
  const auto cursor    = h.vm.spawnCursor(statement->entry);
  h.vm.pushChoicePoint(cursor, outerHalt);
  h.run(*statement, cursor);
  EXPECT_TRUE(h.produced(*statement));
  EXPECT_EQ(h.core.render(value), CellValue(std::int64_t{1}));
  EXPECT_EQ(h.vm.choiceDepth(), 1U);
  ASSERT_TRUE(h.vm.backtrack(cursor));
  EXPECT_EQ(h.core.render(value), CellValue(std::int64_t{9}));
  EXPECT_EQ(h.vm.choiceDepth(), 0U);
}

TEST(VAgentCompilerTest, DiscardedRootProducesUnitAcrossUnlikeConditionalArms) {
  ScalarHarness h;
  for (const auto source :
       {"if 1 then 2 else ()", "if fail then 2 else false", "false", "3 + 4"}) {
    SCOPED_TRACE(source);
    auto statement = h.compile(source, {}, ResultUse::Discard);
    ASSERT_TRUE(statement);
    h.run(*statement);
    EXPECT_TRUE(h.produced(*statement));
    EXPECT_EQ(statement->resultType, (Type{"()", {}}));
    EXPECT_EQ(h.core.render(statement->result), CellValue(std::string{}));
  }
}

TEST(VAgentCompilerTest,
     NonfinalBlockStatementsDiscardButFinalValuesRemainTyped) {
  ScalarHarness h;
  auto block = h.compile("{ if 1 then 2 else (); 9 }");
  ASSERT_TRUE(block);
  h.run(*block);
  EXPECT_TRUE(h.produced(*block));
  EXPECT_EQ(block->resultType, (Type{"Int", {}}));
  EXPECT_EQ(h.core.render(block->result), CellValue(std::int64_t{9}));
  const auto before = h.arena.cellCount();
  EXPECT_FALSE(h.compile("{ 9; if 1 then 2 else () }"));
  EXPECT_EQ(h.arena.cellCount(), before);
  auto discarded =
      h.compile("{ 9; if 1 then 2 else () }", {}, ResultUse::Discard);
  ASSERT_TRUE(discarded);
  h.run(*discarded);
  EXPECT_TRUE(h.produced(*discarded));
  EXPECT_EQ(discarded->resultType, (Type{"()", {}}));
  EXPECT_EQ(h.core.render(discarded->result), CellValue(std::string{}));
}

TEST(VAgentCompilerTest, DiscardDoesNotChangeFailureOrSelectedArmBehavior) {
  ScalarHarness h;
  for (const auto source :
       {"fail", "if 1 then fail else 2", "{ if 1 then fail else (); 9 }"}) {
    SCOPED_TRACE(source);
    auto statement = h.compile(source, {}, ResultUse::Discard);
    ASSERT_TRUE(statement);
    h.run(*statement);
    EXPECT_FALSE(h.produced(*statement));
    if (source == std::string_view("fail")) EXPECT_FALSE(statement->resultType);
  }
}

TEST(VAgentCompilerTest, DiscardDoesNotPermitAmbiguousOrImpureConditions) {
  ScalarHarness h;
  const auto value = h.arena.makeScalarCell(std::int64_t{1});
  const CompilerBindings bindings{{"value", {value, Type{"Int", {}}}}};
  for (const auto source : {"if value <- 2 then 1 else ()", "if 1 then 2"}) {
    SCOPED_TRACE(source);
    const auto before = h.arena.cellCount();
    EXPECT_FALSE(h.compile(source, bindings, ResultUse::Discard));
    EXPECT_EQ(h.arena.cellCount(), before);
  }
}

TEST(VAgentCompilerTest,
     DiscardingAnOuterBlockDoesNotDiscardItsLocalInitializer) {
  ScalarHarness h;
  const auto value = h.arena.makeScalarCell(std::int64_t{1});
  const CompilerBindings bindings{{"value", {value, Type{"Int", {}}}}};
  auto block = h.compile("{ let local := 8; value := local }", bindings,
                         ResultUse::Discard);
  ASSERT_TRUE(block);
  h.run(*block);
  EXPECT_TRUE(h.produced(*block));
  EXPECT_EQ(h.core.render(value), CellValue(std::int64_t{8}));
}

struct CellsHarness : ScalarHarness {
  // A [Cell] result is a head cell whose +d.grab/+d.step rank holds
  // ref-boxes: scalar cells whose int content names each member.
  std::vector<CellRef> members(CellRef head) {
    std::vector<CellRef> result;
    for (auto box = arena.linked(head, core.dims().grab, false); box;
         box      = arena.linked(*box, core.dims().step, false)) {
      const auto value = core.render(*box).value();
      EXPECT_TRUE(std::holds_alternative<std::int64_t>(value));
      result.push_back(static_cast<CellRef>(std::get<std::int64_t>(value)));
    }
    return result;
  }
};

TEST(VAgentCompilerTest, CellsHomeAnchorYieldsTheHomeCell) {
  CellsHarness h;
  auto statement = h.compile(R"(cells"##")");
  ASSERT_TRUE(statement) << (statement ? ""
                                       : formatDiagnostic(statement.error()));
  EXPECT_EQ(statement->resultType, (Type{"List", {Type{"Cell", {}}}}));
  h.run(*statement);
  EXPECT_TRUE(h.produced(*statement));
  EXPECT_EQ(h.members(statement->result), std::vector<CellRef>{h.core.home()});
}

TEST(VAgentCompilerTest, CellsLiteralAnchorResolvesAPlainCellId) {
  CellsHarness h;
  const auto target = h.arena.makeCell("anchor");
  const auto source = "cells\"" + std::to_string(target) + "\"";
  auto statement    = h.compile(source);
  ASSERT_TRUE(statement);
  h.run(*statement);
  EXPECT_TRUE(h.produced(*statement));
  EXPECT_EQ(h.members(statement->result), std::vector<CellRef>{target});
}

TEST(VAgentCompilerTest, CellsVariableAnchorReadsThroughTheBindingBox) {
  CellsHarness h;
  const auto member = h.arena.makeCell("payload");
  const auto box    = h.arena.makeScalarCell(static_cast<std::int64_t>(member));
  const CompilerBindings bindings{{"target", {box, Type{"Cell", {}}}}};
  auto statement = h.compile(R"(cells"$target")", bindings);
  ASSERT_TRUE(statement);
  h.run(*statement);
  EXPECT_TRUE(h.produced(*statement));
  EXPECT_EQ(h.members(statement->result), std::vector<CellRef>{member});
}

TEST(VAgentCompilerTest, CellsCreationAppendsContentAndReportsMembers) {
  CellsHarness h;
  auto statement = h.compile(R"(cells"##/+d.items%\"first\"%\"second\"")");
  ASSERT_TRUE(statement);
  h.run(*statement);
  EXPECT_TRUE(h.produced(*statement));
  const auto members = h.members(statement->result);
  ASSERT_EQ(members.size(), 2U);
  EXPECT_EQ(h.core.render(members[0]), CellValue(std::string("first")));
  EXPECT_EQ(h.core.render(members[1]), CellValue(std::string("second")));
  const auto items = h.core.findOrMintDimension("d.items");
  EXPECT_EQ(h.arena.linked(h.core.home(), items, false),
            std::optional<CellRef>(members[0]));
  EXPECT_EQ(h.arena.linked(members[0], items, false),
            std::optional<CellRef>(members[1]));
}

TEST(VAgentCompilerTest, CellsTraversalMaterializesTheRankInOrder) {
  CellsHarness h;
  auto plant = h.compile(R"(cells"##/+d.items%\"a\"%\"b\"")");
  ASSERT_TRUE(plant);
  h.run(*plant);
  const auto planted = h.members(plant->result);
  ASSERT_EQ(planted.size(), 2U);

  auto walk = h.compile(R"(cells"##/d.items")");
  ASSERT_TRUE(walk);
  h.run(*walk);
  EXPECT_TRUE(h.produced(*walk));
  EXPECT_EQ(h.members(walk->result), planted);

  // Ranks are not circular: home's negward side is empty, while walking
  // negward from the tail yields the whole prefix including the head.
  auto empty = h.compile(R"(cells"##/-d.items")");
  ASSERT_TRUE(empty);
  h.run(*empty);
  EXPECT_TRUE(h.members(empty->result).empty());

  const auto source = "cells\"" + std::to_string(planted[1]) + "/-d.items\"";
  auto back         = h.compile(source);
  ASSERT_TRUE(back);
  h.run(*back);
  EXPECT_EQ(h.members(back->result),
            (std::vector<CellRef>{planted[0], h.core.home()}));
}

TEST(VAgentCompilerTest, CellsTraversalAfterCreateStepsUsesTheCreatedCell) {
  CellsHarness h;
  // %b hangs off %a's d.next; the traversal that follows starts at %a.
  auto statement = h.compile(R"(cells"##/+d.items%\"a\"/+d.next%\"b\"")");
  ASSERT_TRUE(statement);
  h.run(*statement);
  EXPECT_TRUE(h.produced(*statement));
  const auto members = h.members(statement->result);
  ASSERT_EQ(members.size(), 1U);
  EXPECT_EQ(h.core.render(members[0]), CellValue(std::string("b")));

  const auto items = h.core.findOrMintDimension("d.items");
  const auto a     = h.arena.linked(h.core.home(), items, false);
  ASSERT_TRUE(a.has_value());
  const auto source = "cells\"" + std::to_string(*a) + "/d.next\"";
  auto walk         = h.compile(source);
  ASSERT_TRUE(walk);
  h.run(*walk);
  EXPECT_EQ(h.members(walk->result), members);
}

TEST(VAgentCompilerTest, CellsAStepAfterMultiCreationIsRefused) {
  CellsHarness h;
  const auto before = h.arena.cellCount();
  EXPECT_FALSE(h.compile(R"(cells"##/+d.items%\"a\"%\"b\"/d.next")"));
  EXPECT_EQ(h.arena.cellCount(), before);
}

TEST(VAgentCompilerTest, CellsFilterKeepsOnlyMembersLinkedOnTheFilterDim) {
  CellsHarness h;
  const auto items = h.core.findOrMintDimension("d.items");
  const auto flag  = h.core.findOrMintDimension("d.flag");
  const auto a     = h.arena.makeCell("a");
  const auto b     = h.arena.makeCell("b");
  ASSERT_TRUE(h.arena.link(h.core.home(), items, zigzag::DimVector::POS, a));
  ASSERT_TRUE(h.arena.link(a, items, zigzag::DimVector::POS, b));
  ASSERT_TRUE(h.arena.link(b, flag, zigzag::DimVector::POS,
                           h.arena.makeCell("flagged")));

  auto statement = h.compile(R"(cells"##/d.items[{+d.flag}]")");
  ASSERT_TRUE(statement) << (statement ? ""
                                       : formatDiagnostic(statement.error()));
  h.run(*statement);
  EXPECT_TRUE(h.produced(*statement));
  EXPECT_EQ(h.members(statement->result), std::vector<CellRef>{b});
}

TEST(VAgentCompilerTest, CellsTraversalOfAnEmptyRankProducesAnEmptyList) {
  CellsHarness h;
  auto statement = h.compile(R"(cells"##/d.missing")");
  ASSERT_TRUE(statement);
  h.run(*statement);
  EXPECT_TRUE(h.produced(*statement));
  EXPECT_TRUE(h.members(statement->result).empty());
}

TEST(VAgentCompilerTest, CellsTraversalRebuildsAStaleMaterialization) {
  CellsHarness h;
  const auto items = h.core.findOrMintDimension("d.items");
  const auto a     = h.arena.makeCell("a");
  ASSERT_TRUE(h.arena.link(h.core.home(), items, zigzag::DimVector::POS, a));
  auto statement = h.compile(R"(cells"##/d.items")");
  ASSERT_TRUE(statement);
  const auto cursor = h.run(*statement);
  EXPECT_EQ(h.members(statement->result), std::vector<CellRef>{a});
  const auto stale = h.arena.linked(statement->result, h.core.dims().grab,
                                    zigzag::DimVector::POS);
  ASSERT_TRUE(stale.has_value());

  const auto b = h.arena.makeCell("b");
  ASSERT_TRUE(h.arena.link(a, items, zigzag::DimVector::POS, b));
  h.run(*statement, cursor);
  EXPECT_EQ(h.members(statement->result), (std::vector<CellRef>{a, b}));
  EXPECT_NE(h.arena.linked(statement->result, h.core.dims().grab,
                           zigzag::DimVector::POS),
            stale);
}

TEST(VAgentCompilerTest, CellsBindingsCompareByCellIdentity) {
  CellsHarness h;
  const auto member = h.arena.makeCell("same");
  const auto other  = h.arena.makeCell("different");
  const CompilerBindings bindings{
      {"a",
       {h.arena.makeScalarCell(static_cast<std::int64_t>(member)),
        Type{"Cell", {}}}},
      {"b",
       {h.arena.makeScalarCell(static_cast<std::int64_t>(member)),
        Type{"Cell", {}}}},
      {"c",
       {h.arena.makeScalarCell(static_cast<std::int64_t>(other)),
        Type{"Cell", {}}}}};
  auto same = h.compile("a == b", bindings);
  ASSERT_TRUE(same);
  h.run(*same);
  EXPECT_TRUE(h.produced(*same));
  auto different = h.compile("a != c", bindings);
  ASSERT_TRUE(different);
  h.run(*different);
  EXPECT_TRUE(h.produced(*different));
}

TEST(VAgentCompilerTest, CellsPathsRefuseUnsupportedOrUnboundSources) {
  CellsHarness h;
  const auto before = h.arena.cellCount();
  for (const auto source :
       {R"(cells"##/d.x/d.y")",           // a second traversal step
        R"(cells"##[+d.x]")",             // anchor predicates
        R"(cells"##/d.x{+d.f}")",         // shape projections
        R"(cells"%%")",                   // creation anchors
        R"(cells"$ghost")",               // unbound variable anchor
        R"(cells"18446744073709551615")", // absent literal cell
        R"(cells"$")",                    // malformed embedded source
        R"(cells"#9")",                   // '#' alone is not a literal anchor
        R"(cells")",                      // empty embedded source
        R"x(cells"##")x"
        " == 1"}) {
    SCOPED_TRACE(source);
    EXPECT_FALSE(h.compile(source));
  }
  EXPECT_EQ(h.arena.cellCount(), before);
}

TEST(VAgentCompilerTest, CellsCreationIsImpureInsideConditions) {
  CellsHarness h;
  const auto before = h.arena.cellCount();
  EXPECT_FALSE(h.compile(R"(if cells"##/+d.x%\"y\" then 1 else 2)"));
  EXPECT_FALSE(
      h.compile(R"({ let x := 1; if cells"##/+d.x%\"y\" then x else x })"));
  EXPECT_EQ(h.arena.cellCount(), before);
}

TEST(VAgentCompilerTest, CellsVariableAnchorsCannotCreate) {
  CellsHarness h;
  const auto member = h.arena.makeCell("payload");
  const auto box    = h.arena.makeScalarCell(static_cast<std::int64_t>(member));
  const CompilerBindings bindings{{"target", {box, Type{"Cell", {}}}}};
  const auto before = h.arena.cellCount();
  EXPECT_FALSE(h.compile(R"(cells"$target/+d.x%\"y\"")", bindings));
  EXPECT_EQ(h.arena.cellCount(), before);
}

TEST(VAgentCompilerTest, CellsAssignmentMaterializesUnderTheBindingHead) {
  CellsHarness h;
  const auto items = h.core.findOrMintDimension("d.items");
  const auto a     = h.arena.makeCell("a");
  ASSERT_TRUE(h.arena.link(h.core.home(), items, zigzag::DimVector::POS, a));
  // A [Cell] binding is a head cell; the path writes the rank under it.
  const auto head = h.arena.makeCell();
  const CompilerBindings bindings{
      {"found", {head, Type{"List", {Type{"Cell", {}}}}}}};
  auto statement = h.compile(R"({ found <- cells"##/d.items" })", bindings);
  ASSERT_TRUE(statement) << (statement ? ""
                                       : formatDiagnostic(statement.error()));
  h.run(*statement);
  EXPECT_TRUE(h.produced(*statement));
  EXPECT_EQ(h.members(head), std::vector<CellRef>{a});
}

TEST(VAgentCompilerTest, CellsVariableAnchorTraversesTheReferredCell) {
  CellsHarness h;
  const auto items  = h.core.findOrMintDimension("d.items");
  const auto member = h.arena.makeCell("payload");
  const auto child  = h.arena.makeCell("child");
  ASSERT_TRUE(h.arena.link(member, items, zigzag::DimVector::POS, child));
  const auto box = h.arena.makeScalarCell(static_cast<std::int64_t>(member));
  const CompilerBindings bindings{{"target", {box, Type{"Cell", {}}}}};
  auto statement = h.compile(R"(cells"$target/d.items")", bindings);
  ASSERT_TRUE(statement);
  h.run(*statement);
  EXPECT_TRUE(h.produced(*statement));
  EXPECT_EQ(h.members(statement->result), std::vector<CellRef>{child});
}

// ---- §5.5 'static' staged evaluation -------------------------------------

TEST(VAgentCompilerTest, StaticFoldsScalarValuesIntoTheEnclosingGraph) {
  ScalarHarness h;
  auto folded = h.compile("static (2 * 3) + 1");
  ASSERT_TRUE(folded) << (folded ? "" : formatDiagnostic(folded.error()));
  EXPECT_EQ(folded->resultType, (Type{"Int", {}}));
  h.run(*folded);
  EXPECT_TRUE(h.produced(*folded));
  EXPECT_EQ(h.core.render(folded->result), CellValue(std::int64_t{7}));
  auto text = h.compile(R"(static ("pre" ++ "fix"))");
  ASSERT_TRUE(text);
  h.run(*text);
  EXPECT_EQ(h.core.render(text->result), CellValue(std::string("prefix")));
  auto real = h.compile("static (1.5 * 2.0)");
  ASSERT_TRUE(real);
  h.run(*real);
  EXPECT_EQ(h.core.render(real->result), CellValue(3.0));
  auto truth = h.compile("static (true)");
  ASSERT_TRUE(truth);
  h.run(*truth);
  EXPECT_EQ(h.core.render(truth->result), CellValue(true));
  auto nothing = h.compile("static ()");
  ASSERT_TRUE(nothing);
  h.run(*nothing);
  EXPECT_TRUE(h.produced(*nothing));
  EXPECT_EQ(h.core.render(nothing->result), CellValue(std::string{}));
}

TEST(VAgentCompilerTest, NestedStaticEvaluatesTheInnerStageFirst) {
  ScalarHarness h;
  // static (static (3) + 1): the inner fold lands a literal the outer
  // operand's graph reads — staging composes at check time.
  auto statement = h.compile("static (static (3) + 1)");
  ASSERT_TRUE(statement);
  h.run(*statement);
  EXPECT_TRUE(h.produced(*statement));
  EXPECT_EQ(h.core.render(statement->result), CellValue(std::int64_t{4}));
}

TEST(VAgentCompilerTest, StaticOperandBlocksBindTheirOwnLocals) {
  ScalarHarness h;
  // A block operand's let-bound locals live in the eval graph's own
  // local cells — the fold still reads only the produced result.
  auto statement = h.compile("static { let a := 2; a * 3 }");
  ASSERT_TRUE(statement) << (statement ? ""
                                       : formatDiagnostic(statement.error()));
  h.run(*statement);
  EXPECT_TRUE(h.produced(*statement));
  EXPECT_EQ(h.core.render(statement->result), CellValue(std::int64_t{6}));
}

TEST(VAgentCompilerTest, StaticEvaluationKeepsItsResidueOutOfTheRunState) {
  ScalarHarness h;
  EXPECT_TRUE(h.vm.activeCursors().empty());
  auto statement = h.compile("static (2 * 3) + static (4)");
  ASSERT_TRUE(statement);
  // The staged eval's cursor was unlinked from home's +d.cursors rank —
  // only dead residue stays in the compile arena.
  EXPECT_TRUE(h.vm.activeCursors().empty());
  EXPECT_EQ(h.vm.choiceDepth(), 0U);
  EXPECT_EQ(h.arena.outstandingMarks(), 0U);
  h.run(*statement);
  EXPECT_TRUE(h.produced(*statement));
  EXPECT_EQ(h.core.render(statement->result), CellValue(std::int64_t{10}));
  EXPECT_EQ(h.vm.choiceDepth(), 0U);
  EXPECT_EQ(h.arena.outstandingMarks(), 0U);
}

TEST(VAgentCompilerTest, AStaticOperandThatProducesNoValueIsRefused) {
  ScalarHarness h;
  // 1 / 0 lowers fine but fails at eval: no value to fold in.
  auto refused = h.compile("static (1 / 0)");
  ASSERT_FALSE(refused);
  EXPECT_EQ(refused.error().code, DiagnosticCode::InvalidDeclaration);
  EXPECT_EQ(h.vm.choiceDepth(), 0U);
  EXPECT_EQ(h.arena.outstandingMarks(), 0U);
}

TEST(VAgentCompilerTest, StaticEvaluationHonoursTheFuelBound) {
  ScalarHarness h;
  Compiler starved{h.core, h.vm, ScalarCompilerLimits{.staticFuel = 0}};
  auto operand = Parser("static (1 + 1)").parseExpression();
  ASSERT_TRUE(operand);
  auto refused = starved.compileStatement(**operand);
  ASSERT_FALSE(refused);
  EXPECT_EQ(refused.error().code, DiagnosticCode::InvalidDeclaration);
  // The same operand folds under the default budget.
  auto folded = h.compile("static (1 + 1)");
  ASSERT_TRUE(folded);
  h.run(*folded);
  EXPECT_EQ(h.core.render(folded->result), CellValue(std::int64_t{2}));
}

TEST(VAgentCompilerTest, ResidualCodeAndSpliceAreNamedCompileRefusals) {
  ScalarHarness h;
  auto code = h.compile(R"(code"1 + 2")");
  ASSERT_FALSE(code);
  EXPECT_EQ(code.error().code, DiagnosticCode::InvalidDeclaration);
  auto splice = h.compile("splice x");
  ASSERT_FALSE(splice);
  EXPECT_EQ(splice.error().code, DiagnosticCode::InvalidDeclaration);
}

// ---- §5.3 cap$N capture bindings -----------------------------------------

// A cap$N name never lexes — '$' is reserved — so expand-minted alias
// expressions are hand-built, the same shape the binding table receives.
std::unique_ptr<Expr> makeExpr(ExprKind kind, std::string text = {}) {
  auto expr  = std::make_unique<Expr>();
  expr->kind = kind;
  expr->text = std::move(text);
  return expr;
}

std::unique_ptr<Expr> capIdentifier(std::string alias) {
  return makeExpr(ExprKind::Identifier, std::move(alias));
}

TEST(VAgentCompilerTest, CapAliasesBypassRenderValidationAndKeepIdentity) {
  ScalarHarness h;
  // A capture is unvalued at emit time — the cell fills per activation —
  // so the alias skips the unvalued render check but keeps cell identity:
  // what runs is a read of the capture cell, not a snapshot.
  const auto capture = h.arena.makeCell();
  CompilerBindings bindings{{"cap$0", {capture, Type{"Int", {}}}}};
  auto sum = makeExpr(ExprKind::Binary, "+");
  sum->children.push_back(capIdentifier("cap$0"));
  sum->children.push_back(makeExpr(ExprKind::Integer, "1"));
  auto statement = h.compiler.compileStatement(*sum, bindings);
  ASSERT_TRUE(statement) << (statement ? ""
                                       : formatDiagnostic(statement.error()));
  ASSERT_TRUE(
      h.core.writeValue(capture, 0, std::nullopt, CellValue(std::int64_t{41})));
  h.run(*statement);
  EXPECT_TRUE(h.produced(*statement));
  EXPECT_EQ(h.core.render(statement->result), CellValue(std::int64_t{42}));
}

TEST(VAgentCompilerTest, CapAliasesResolveThroughCellIdentityNotSnapshots) {
  ScalarHarness h;
  const auto capture = h.arena.makeScalarCell(std::int64_t{1});
  CompilerBindings bindings{{"cap$7", {capture, Type{"Int", {}}}}};
  auto product = makeExpr(ExprKind::Binary, "*");
  product->children.push_back(capIdentifier("cap$7"));
  product->children.push_back(makeExpr(ExprKind::Integer, "3"));
  auto statement = h.compiler.compileStatement(*product, bindings);
  ASSERT_TRUE(statement);
  const auto cursor = h.run(*statement);
  EXPECT_EQ(h.core.render(statement->result), CellValue(std::int64_t{3}));
  // Same statement, new capture value — the graph reads the cell again.
  ASSERT_TRUE(
      h.core.writeValue(capture, 0, std::nullopt, CellValue(std::int64_t{9})));
  h.run(*statement, cursor);
  EXPECT_EQ(h.core.render(statement->result), CellValue(std::int64_t{27}));
}

TEST(VAgentCompilerTest, CapAnchorsResolveOnlyOnStateSideCaptures) {
  CellsHarness h;
  const auto items  = h.core.findOrMintDimension("d.items");
  const auto member = h.arena.makeCell("payload");
  const auto child  = h.arena.makeCell("child");
  ASSERT_TRUE(h.arena.link(member, items, zigzag::DimVector::POS, child));
  const auto box = h.arena.makeScalarCell(static_cast<std::int64_t>(member));
  // A frame-bound capture has no emission-time cell to name — the
  // state-side bit is what an anchor requires. `$cap_0` is the anchor
  // spelling of the `cap$0` env alias (vql's $var charset is [alnum_]).
  CompilerBindings frame{{"cap_0", {box, Type{"Cell", {}}}}};
  auto refused = h.compiler.compileStatement(
      *makeExpr(ExprKind::Cells, "$cap_0/d.items"), frame);
  ASSERT_FALSE(refused);
  EXPECT_EQ(refused.error().code, DiagnosticCode::InvalidDeclaration);
  // The same cell marked state-side anchors the traversal.
  CompilerBindings stable{{"cap_0", {box, Type{"Cell", {}}, true}}};
  auto statement = h.compiler.compileStatement(
      *makeExpr(ExprKind::Cells, "$cap_0/d.items"), stable);
  ASSERT_TRUE(statement) << (statement ? ""
                                       : formatDiagnostic(statement.error()));
  h.run(*statement);
  EXPECT_TRUE(h.produced(*statement));
  EXPECT_EQ(h.members(statement->result), std::vector<CellRef>{child});
}

TEST(VAgentCompilerTest, MatchLowersToEqBranchChainWithoutChoicePoints) {
  ScalarHarness h;
  const struct {
    const char *source;
    CellValue expected;
  } cases[] = {
      {"match 2 with { 1 => { 10 }; 2 => { 20 }; _ => { 30 } }",
       CellValue(std::int64_t{20})},
      {"match 9 with { 1 => { 10 }; 2 => { 20 }; _ => { 30 } }",
       CellValue(std::int64_t{30})},
      {"match \"b\" with { \"a\" => { 1 }; \"b\" => { 2 }; _ => { 3 } }",
       CellValue(std::int64_t{2})},
      {"match 7 with { ?n where n > 5 => { n * 2 }; _ => { 0 } }",
       CellValue(std::int64_t{14})},
      {"match 3 with { ?n where n > 5 => { n * 2 }; _ => { 0 } }",
       CellValue(std::int64_t{0})},
  };
  for (const auto &testCase : cases) {
    SCOPED_TRACE(testCase.source);
    auto statement = h.compile(testCase.source);
    ASSERT_TRUE(statement) << (statement ? ""
                                         : formatDiagnostic(statement.error()));
    h.run(*statement);
    EXPECT_TRUE(h.produced(*statement));
    EXPECT_EQ(h.core.render(statement->result), testCase.expected);
    EXPECT_EQ(h.vm.choiceDepth(), 0U);
    EXPECT_EQ(h.arena.outstandingMarks(), 0U);
  }
}

// Track 4A: `none`/`Some(p)` discriminate the erased Opt encoding and
// `S{f: p}` destructures record fields through #FIND — both lowering to
// the same Eq/gate chain with zero #Choice.
TEST(VAgentCompilerTest, MatchLowersOptAndRecordPatterns) {
  ScalarHarness h;
  const struct {
    const char *source;
    CellValue expected;
  } cases[] = {
      // `none`'s payload type is Opt<any> — a bound `?x` is honestly
      // Any, so arms yield literals; payload typing is covered by
      // MatchSomeBindsTheOptPayload's Opt<Int> map index.
      {"match none with { none => { 7 }; Some(?x) => { 3 } }",
       CellValue(std::int64_t{7})},
      {"match none with { Some(?x) => { 3 }; none => { 9 } }",
       CellValue(std::int64_t{9})},
      {"match Point{x: 3, y: 4} with { Point{x: 3, y: 4} => { 42 }; "
       "Point{x: ?a, y: ?b} => { 1 }; _ => { 0 } }",
       CellValue(std::int64_t{42})},
      {"match Point{x: 3, y: 5} with { Point{x: 3, y: 4} => { 42 }; "
       "Point{x: ?a, y: ?b} => { 1 }; _ => { 0 } }",
       CellValue(std::int64_t{1})},
      {"match Point{x: 9, y: 9} with { Point{x: 3, y: 4} => { 42 }; "
       "_ => { 0 } }",
       CellValue(std::int64_t{0})},
      // MicroVersionLiteral patterns compare the canonical "@…" cell.
      {"match @HEAD with { @HEAD => { 1 }; _ => { 0 } }",
       CellValue(std::int64_t{1})},
      {"match @HEAD with { @2a4 => { 1 }; _ => { 0 } }",
       CellValue(std::int64_t{0})},
  };
  for (const auto &testCase : cases) {
    SCOPED_TRACE(testCase.source);
    auto statement = h.compile(testCase.source);
    ASSERT_TRUE(statement) << (statement ? ""
                                         : formatDiagnostic(statement.error()));
    h.run(*statement);
    EXPECT_TRUE(h.produced(*statement));
    EXPECT_EQ(h.core.render(statement->result), testCase.expected);
    EXPECT_EQ(h.vm.choiceDepth(), 0U);
    EXPECT_EQ(h.arena.outstandingMarks(), 0U);
  }
}

// Track 4A residual: `(p0, …, pn)` destructures the sequence rank
// through #RANK_AT — a `#` host op, so this needs the WorkerContext
// stdlib handler the bare ScalarHarness VM does not register. Compound
// elements round-trip as int64 refs, so nested tuple patterns lower
// through the same path.
TEST(VAgentCompilerTest, MatchLowersTuplePatterns) {
  zigzag::vortex::WorkerContext ctx;
  Compiler compiler{ctx.core, ctx.vm};
  const auto compileRun = [&](std::string_view source) {
    auto expression = Parser(source).parseExpression();
    EXPECT_TRUE(expression.has_value());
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
  const struct {
    const char *source;
    CellValue expected;
  } cases[] = {
      {"match (1, \"a\") with { (1, ?s) => { s }; _ => { \"x\" } }",
       CellValue(std::string{"a"})},
      {"match (1, \"a\") with { (2, ?s) => { s }; (1, ?s) => { s }; "
       "_ => { \"x\" } }",
       CellValue(std::string{"a"})},
      {"match (10, 20, 30) with { (?a, ?b, ?c) => { a + b + c }; "
       "_ => { 0 } }",
       CellValue(std::int64_t{60})},
      {"match (1, \"a\") with { (_, \"a\") => { 5 }; _ => { 0 } }",
       CellValue(std::int64_t{5})},
      {"match ((1, 2), 3) with { ((?a, ?b), ?c) => { a + b + c }; "
       "_ => { 0 } }",
       CellValue(std::int64_t{6})},
      // A record element also round-trips as an int64 ref, so a
      // RecordPattern child #FINDs through the same temps cell. Field
      // bindings stay honestly Any (no record-decl metadata), so the
      // arm verifies through literal field tests plus the typed ?n.
      {"match (Point{x: 3, y: 4}, 9) with { (Point{x: 3, y: 4}, ?n) => "
       "{ n }; _ => { 0 } }",
       CellValue(std::int64_t{9})},
      {"match (Point{x: 3, y: 5}, 9) with { (Point{x: 3, y: 4}, ?n) => "
       "{ n }; _ => { 0 } }",
       CellValue(std::int64_t{0})},
  };
  for (const auto &testCase : cases) {
    SCOPED_TRACE(testCase.source);
    auto statement = compileRun(testCase.source);
    ASSERT_TRUE(ctx.arena.asBool(statement.produced).value_or(false));
    EXPECT_EQ(ctx.core.render(statement.result), testCase.expected);
    EXPECT_EQ(ctx.vm.choiceDepth(), 0U);
    EXPECT_EQ(ctx.arena.outstandingMarks(), 0U);
  }
}

// `[p0, …, pn]` is exact-length: #RANK_SIZE must equal n before the
// positional reads run, so a short list falls through without binding
// partial variables. `...rest` spread stays a named refusal until a
// rank-tail host op exists.
TEST(VAgentCompilerTest, MatchLowersListPatterns) {
  zigzag::vortex::WorkerContext ctx;
  Compiler compiler{ctx.core, ctx.vm};
  const auto compileRun = [&](std::string_view source) {
    auto expression = Parser(source).parseExpression();
    EXPECT_TRUE(expression.has_value());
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
  const struct {
    const char *source;
    CellValue expected;
  } cases[] = {
      {"match [10, 20, 30] with { [?a, ?b, ?c] => { a + b + c }; "
       "_ => { 0 } }",
       CellValue(std::int64_t{60})},
      // Wrong length falls through — no partial bindings leak.
      {"match [10, 20] with { [?a, ?b, ?c] => { a + b + c }; "
       "_ => { 7 } }",
       CellValue(std::int64_t{7})},
      {"match [10, 20, 30, 40] with { [?a, ?b, ?c] => { a }; "
       "_ => { 7 } }",
       CellValue(std::int64_t{7})},
      {"match [1, 2, 3] with { [1, ?b, 3] => { b }; _ => { 0 } }",
       CellValue(std::int64_t{2})},
      {"match [\"a\", \"b\"] with { [\"a\", ?s] => { s }; _ => { \"x\" } }",
       CellValue(std::string{"b"})},
      {"match [1, 2] with { [?a, _] => { a * 10 }; _ => { 0 } }",
       CellValue(std::int64_t{10})},
      // A list element that is itself a list round-trips as an int64
      // ref — the nested pattern lowers through the same reads.
      {"match [[1, 2], [3, 4]] with { [[?x, ?y], [?z, ?w]] => "
       "{ x + y + z + w }; _ => { 0 } }",
       CellValue(std::int64_t{10})},
  };
  for (const auto &testCase : cases) {
    SCOPED_TRACE(testCase.source);
    auto statement = compileRun(testCase.source);
    ASSERT_TRUE(ctx.arena.asBool(statement.produced).value_or(false));
    EXPECT_EQ(ctx.core.render(statement.result), testCase.expected);
    EXPECT_EQ(ctx.vm.choiceDepth(), 0U);
    EXPECT_EQ(ctx.arena.outstandingMarks(), 0U);
  }
}

// `[p0, …, pn, ...rest]` — the fixed prefix gates on #RANK_SIZE >= n
// and the tail binds through #RANK_TAIL as a fresh List<T>, so the
// tail can be indexed and re-matched like any list. Malformed spreads
// (non-trailing, doubled) are Syntax refusals at parse time — the
// pinned grammar admits `...` only as the final element, once.
TEST(VAgentCompilerTest, MatchLowersListSpread) {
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
  const struct {
    const char *source;
    CellValue expected;
  } cases[] = {
      // [1,2,3,4] → h=1, t=[2,3,4] → t[1]+t[3]*10 = 2+40 = 42.
      {"match [1, 2, 3, 4] with { [?h, ...?t] => { h + t[1] + t[3] * 10 "
       "- h }; _ => { 0 } }",
       CellValue(std::int64_t{42})},
      // [...?t] alone binds the whole list.
      {"match [4, 5] with { [...?t] => { t[1] + t[2] }; _ => { 0 } }",
       CellValue(std::int64_t{9})},
      // An exhausted tail is the canonical empty list — re-matching it
      // against [] succeeds.
      {"match [1, 2] with { [?a, ?b, ...?t] => { match t with { [] => "
       "{ 9 }; _ => { 0 } } }; _ => { 0 } }",
       CellValue(std::int64_t{9})},
      // Too few elements for the fixed prefix falls through.
      {"match [1] with { [?a, ?b, ...?t] => { a }; _ => { 7 } }",
       CellValue(std::int64_t{7})},
      // `..._` ignores the tail but still relaxes the length gate.
      {"match [1, 2, 3] with { [?a, ..._] => { a * 10 }; _ => { 0 } }",
       CellValue(std::int64_t{10})},
      // The tail is a real List<T>: nested spread re-matches it.
      {"match [1, 2, 3, 4] with { [?h, ...[?a, ...?t2]] => { h + a + "
       "t2[1] }; _ => { 0 } }",
       CellValue(std::int64_t{6})},
      // Spread over the canonical empty list binds [] — no phantom.
      {"match [] with { [...?t] => { match t with { [] => { 3 }; "
       "_ => { 0 } } }; _ => { 0 } }",
       CellValue(std::int64_t{3})},
  };
  for (const auto &testCase : cases) {
    SCOPED_TRACE(testCase.source);
    auto statement = compileRun(testCase.source);
    ASSERT_TRUE(ctx.arena.asBool(statement.produced).value_or(false));
    EXPECT_EQ(ctx.core.render(statement.result), testCase.expected);
    EXPECT_EQ(ctx.vm.choiceDepth(), 0U);
    EXPECT_EQ(ctx.arena.outstandingMarks(), 0U);
  }

  for (const char *bad :
       {"match [1, 2] with { [...?r, ?x] => { x }; _ => { 0 } }",
        "match [1, 2] with { [...?a, ...?b] => { a }; _ => { 0 } }"}) {
    SCOPED_TRACE(bad);
    auto expression = Parser(bad).parseExpression();
    ASSERT_FALSE(expression.has_value());
    EXPECT_EQ(expression.error().code, DiagnosticCode::Syntax);
  }
}

// `[]` names the canonical empty-list cell (plan Track 3A): rank ops
// check the identity before shape normalization, so it reads as length
// 0 — never as a lone unlinked head holding one empty element. Stdlib
// producers (`#MAP_KEYS` on an empty map → `createList({})`) name the
// same cell.
TEST(VAgentCompilerTest, EmptyListIsTheCanonicalCell) {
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
  const struct {
    const char *source;
    CellValue expected;
  } cases[] = {
      // Length 0: the [] pattern matches; [?a] must not bind a phantom
      // empty-string element out of the bare container head. (`[]` is
      // List<any>, so arms that return the binding stay same-typed via
      // a typed [9] scrutinee instead.)
      {"match [] with { [] => { 1 }; _ => { 0 } }", CellValue(std::int64_t{1})},
      {"match [] with { [?a] => { 1 }; _ => { 7 } }",
       CellValue(std::int64_t{7})},
      {"match [9] with { [?a] => { a }; _ => { 0 } }",
       CellValue(std::int64_t{9})},
      // A positional read is the Opt empty arm, same as out-of-range.
      // (`List<any>` indexes as `any`, so the none/Some patterns check;
      // a typed List<Int> index yields Int directly.)
      {"match [][1] with { none => { 5 }; Some(?x) => { 6 } }",
       CellValue(std::int64_t{5})},
      {"[9, 8][2]", CellValue(std::int64_t{8})},
      // `#MAP_KEYS` on an empty map produces the same canonical cell —
      // the [] pattern matches it identically.
      {"match keys(Map {}) with { [] => { 3 }; _ => { 0 } }",
       CellValue(std::int64_t{3})},
      {"match keys(Map { \"a\": 1 }) with { [?k] => { 1 }; "
       "_ => { 0 } }",
       CellValue(std::int64_t{1})},
  };
  for (const auto &testCase : cases) {
    SCOPED_TRACE(testCase.source);
    auto statement = compileRun(testCase.source);
    ASSERT_TRUE(ctx.arena.asBool(statement.produced).value_or(false));
    EXPECT_EQ(ctx.core.render(statement.result), testCase.expected);
    EXPECT_EQ(ctx.vm.choiceDepth(), 0U);
    EXPECT_EQ(ctx.arena.outstandingMarks(), 0U);
  }
}

TEST(VAgentCompilerTest, MatchSomeBindsTheOptPayload) {
  zigzag::vortex::WorkerContext ctx;
  Compiler compiler{ctx.core, ctx.vm};
  const auto compileRun = [&](std::string_view source,
                              const CompilerBindings &bindings = {}) {
    auto expression = Parser(source).parseExpression();
    EXPECT_TRUE(expression.has_value());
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

  auto map = compileRun("Map { 1: 41 }");
  ASSERT_TRUE(produced(map));
  const auto root = ctx.core.render(map.result);
  ASSERT_TRUE(root.has_value());
  ASSERT_TRUE(std::holds_alternative<std::int64_t>(*root));
  const CompilerBindings bindings{
      {"m", {map.result, Type{"Map", {Type{"Int", {}}, Type{"Int", {}}}}}}};

  // `m[1]` hits — Some(?x) binds the payload and `x + 1` runs on it.
  auto hit = compileRun("match m[1] with { Some(?x) => { x + 1 }; "
                        "none => { 0 } }",
                        bindings);
  ASSERT_TRUE(produced(hit));
  EXPECT_EQ(ctx.core.render(hit.result), CellValue(std::int64_t{42}));

  // `m[2]` misses — the none arm wins and Some never binds.
  auto miss = compileRun("match m[2] with { Some(?x) => { x + 1 }; "
                         "none => { 7 } }",
                         bindings);
  ASSERT_TRUE(produced(miss));
  EXPECT_EQ(ctx.core.render(miss.result), CellValue(std::int64_t{7}));
}

// Track 4A residual: `let Pattern := expr else block` reuses the
// match pattern machinery — the pattern test binds on success and the
// else-block runs on failure (the checker requires it to diverge).
TEST(VAgentCompilerTest, LetPatternBindsAndElseDiverges) {
  ScalarHarness h;

  // Irrefutable `?x` needs no else and binds for the rest of the block.
  auto simple = h.compile("{ let ?x := 40 + 2; x + 1 }");
  ASSERT_TRUE(simple) << (simple ? "" : formatDiagnostic(simple.error()));
  h.run(*simple);
  EXPECT_TRUE(h.produced(*simple));
  EXPECT_EQ(h.core.render(simple->result), CellValue(std::int64_t{43}));

  // Record destructuring binds named fields into the block scope.
  // Field bindings honestly type as Any (no record-decl metadata), so
  // the result is the field value itself rather than arithmetic on it.
  auto record = h.compile(
      "{ let Point{x: ?a, y: ?b} := Point{x: 20, y: 22} else { fail }; "
      "a }");
  ASSERT_TRUE(record) << (record ? "" : formatDiagnostic(record.error()));
  h.run(*record);
  EXPECT_TRUE(h.produced(*record));
  EXPECT_EQ(h.core.render(record->result), CellValue(std::int64_t{20}));

  // `Some(?x)` over an Opt<Int> map index needs the WorkerContext's
  // stdlib handler for `Map {…}`/`m[k]` — hit binds, miss fails.
  zigzag::vortex::WorkerContext ctx;
  Compiler ctxCompiler{ctx.core, ctx.vm};
  const auto compileRun = [&](std::string_view source,
                              const CompilerBindings &bindings = {}) {
    auto expression = Parser(source).parseExpression();
    EXPECT_TRUE(expression.has_value());
    auto statement =
        ctxCompiler.compileStatement(**expression, bindings, ResultUse::Value);
    EXPECT_TRUE(statement.has_value())
        << (statement ? "" : formatDiagnostic(statement.error()));
    if (!statement) return CompiledStatement{};
    return *statement;
  };

  auto map             = compileRun("Map { 1: 41 }");
  const auto mapCursor = ctx.vm.spawnCursor(map.entry);
  ctx.vm.setCursorOpcode(mapCursor, map.entry);
  ASSERT_TRUE(ctx.vm.run(mapCursor).success);
  const auto root = ctx.core.render(map.result);
  ASSERT_TRUE(root.has_value());
  ASSERT_TRUE(std::holds_alternative<std::int64_t>(*root));
  const CompilerBindings bindings{
      {"m", {map.result, Type{"Map", {Type{"Int", {}}, Type{"Int", {}}}}}}};

  auto hit =
      compileRun("{ let Some(?x) := m[1] else { fail }; x + 1 }", bindings);
  const auto hitCursor = ctx.vm.spawnCursor(hit.entry);
  ctx.vm.setCursorOpcode(hitCursor, hit.entry);
  ASSERT_TRUE(ctx.vm.run(hitCursor).success);
  EXPECT_EQ(ctx.core.render(hit.result), CellValue(std::int64_t{42}));

  // The statement wrapper turns a body failure into produced=false +
  // Halt — the else-block's `fail` surfaces as an unproduced halt,
  // not a VM error.
  auto miss = compileRun("{ let Some(?x) := m[2] else { fail }; x }", bindings);
  const auto missCursor = ctx.vm.spawnCursor(miss.entry);
  ctx.vm.setCursorOpcode(missCursor, miss.entry);
  ASSERT_TRUE(ctx.vm.run(missCursor).success);
  EXPECT_FALSE(ctx.arena.asBool(miss.produced).value_or(true));
}

// Track 4C/4E: `#`-labelled host ops execute through the WorkerContext's
// stdlib handler — the path `m[k]`, `Map {…}`, `m.len()`, `has(m,k)` and
// the `none`/`??` Opt ops all lower onto.
TEST(VAgentCompilerTest, MapAndStdlibHostOpsExecuteThroughTheVm) {
  zigzag::vortex::WorkerContext ctx;
  Compiler compiler{ctx.core, ctx.vm};
  const auto compileRun = [&](std::string_view source,
                              const CompilerBindings &bindings = {}) {
    auto expression = Parser(source).parseExpression();
    EXPECT_TRUE(expression.has_value());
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

  // `Map { "a": 1, "b": 2 }` lowers to #MAP_CREATE + a #MAP_SET chain.
  const auto mapType = Type{"Map", {Type{"Str", {}}, Type{"Int", {}}}};
  auto map           = compileRun("Map { \"a\": 1, \"b\": 2 }");
  ASSERT_TRUE(produced(map));
  const auto root = ctx.core.render(map.result);
  ASSERT_TRUE(root.has_value());
  ASSERT_TRUE(std::holds_alternative<std::int64_t>(*root));

  const CompilerBindings bindings{{"m", {map.result, mapType}}};

  // `m["a"]` is the logarithmic #MAP_GET — the Opt payload on a hit.
  auto hit = compileRun("m[\"a\"]", bindings);
  ASSERT_TRUE(produced(hit));
  EXPECT_EQ(ctx.core.render(hit.result), CellValue(std::int64_t{1}));

  // A miss carries the canonical `none` cell ref, not a stale wing.
  auto miss = compileRun("m[\"missing\"]", bindings);
  ASSERT_TRUE(produced(miss));
  EXPECT_EQ(ctx.core.render(miss.result),
            CellValue(static_cast<std::int64_t>(ctx.core.noneCell())));

  // `m["missing"] ?? 99` coalesces the none arm to the default.
  auto coal = compileRun("m[\"missing\"] ?? 99", bindings);
  ASSERT_TRUE(produced(coal));
  EXPECT_EQ(ctx.core.render(coal.result), CellValue(std::int64_t{99}));

  // `m.len()` is the map-method host call; `has(m,"a")` the bare import.
  auto len = compileRun("m.len()", bindings);
  ASSERT_TRUE(produced(len));
  EXPECT_EQ(ctx.core.render(len.result), CellValue(std::int64_t{2}));
  auto has = compileRun("has(m, \"a\")", bindings);
  ASSERT_TRUE(produced(has));
  EXPECT_EQ(ctx.core.render(has.result), CellValue(true));
  auto hasMiss = compileRun("has(m, \"zzz\")", bindings);
  ASSERT_TRUE(produced(hasMiss));
  EXPECT_EQ(ctx.core.render(hasMiss.result), CellValue(false));

  // The bare `none` literal is the same noneCell payload.
  auto none = compileRun("none");
  ASSERT_TRUE(produced(none));
  EXPECT_EQ(ctx.core.render(none.result),
            CellValue(static_cast<std::int64_t>(ctx.core.noneCell())));
}

TEST(VAgentCompilerTest, BoolNotExecutesThroughTheVm) {
  zigzag::vortex::WorkerContext ctx;
  Compiler compiler{ctx.core, ctx.vm};
  const auto compileRun = [&](std::string_view source) {
    auto expression = Parser(source).parseExpression();
    EXPECT_TRUE(expression.has_value());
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

  // `bool_not` lowers to the same `#BOOL_NOT` host op std:logic exports.
  auto t = compileRun("bool_not(true)");
  EXPECT_EQ(ctx.core.render(t.result), CellValue(false));
  auto f = compileRun("bool_not(false)");
  EXPECT_EQ(ctx.core.render(f.result), CellValue(true));
  // Nested calls compose — the op's Bool output feeds the next flip.
  auto cmp = compileRun("bool_not(bool_not(false))");
  EXPECT_EQ(ctx.core.render(cmp.result), CellValue(false));
}

TEST(VAgentCompilerTest, AndOrExecuteAsBoolValueOps) {
  // `and`/`or` are Tier-2 Bool value operators (spec §8.4 levels 6–7)
  // lowered to #BOOL_AND/#BOOL_OR — distinct from the goal `&`/`|`
  // combinators, which sequence/choose rather than produce a Bool.
  zigzag::vortex::WorkerContext ctx;
  Compiler compiler{ctx.core, ctx.vm};
  const auto compileRun = [&](std::string_view source) {
    auto expression = Parser(source).parseExpression();
    EXPECT_TRUE(expression.has_value());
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

  EXPECT_EQ(ctx.core.render(compileRun("true and false").result),
            CellValue(false));
  EXPECT_EQ(ctx.core.render(compileRun("true or false").result),
            CellValue(true));
  EXPECT_EQ(ctx.core.render(compileRun("false or false").result),
            CellValue(false));
  // `==` yields the right operand on match (unify-style), so Bool
  // composition comes from literals and bool_not, not comparisons.
  EXPECT_EQ(
      ctx.core.render(compileRun("bool_not(false) and bool_not(true)").result),
      CellValue(false));
  EXPECT_EQ(
      ctx.core.render(compileRun("bool_not(true) or bool_not(false)").result),
      CellValue(true));
}

TEST(VAgentCompilerTest, PostfixUnwrapSoftFailsHardViolates) {
  // P32/P33: `opt?` soft-unwraps — Some yields the payload, none fails the
  // goal (#Fail → the statement wrapper's produced=false halt). `opt!`
  // hard-unwraps — Some yields the payload, none raises a contract
  // violation via a -d.contract precondition on the unwrap op.
  zigzag::vortex::WorkerContext ctx;
  Compiler compiler{ctx.core, ctx.vm};
  const auto compile = [&](std::string_view source,
                           const CompilerBindings &bindings = {}) {
    auto expression = Parser(source).parseExpression();
    EXPECT_TRUE(expression.has_value());
    auto statement =
        compiler.compileStatement(**expression, bindings, ResultUse::Value);
    EXPECT_TRUE(statement.has_value())
        << (statement ? "" : formatDiagnostic(statement.error()));
    return statement;
  };
  const auto run = [&](const CompiledStatement &statement) {
    const auto cursor = ctx.vm.spawnCursor(statement.entry);
    ctx.vm.setCursorOpcode(cursor, statement.entry);
    return ctx.vm.run(cursor);
  };
  const auto produced = [&](const CompiledStatement &s) {
    return ctx.arena.asBool(s.produced).value_or(false);
  };

  auto mapStmt = compile("Map { \"a\": 1, \"b\": 2 }");
  ASSERT_TRUE(mapStmt.has_value());
  ASSERT_TRUE(run(*mapStmt).success);
  const auto mapType = Type{"Map", {Type{"Str", {}}, Type{"Int", {}}}};
  const CompilerBindings bindings{{"m", {mapStmt->result, mapType}}};

  // `?` on a hit unwraps to the payload; on a miss the goal fails —
  // produced=false + Halt, not a VM error.
  auto softHit = compile("m[\"a\"]?", bindings);
  ASSERT_TRUE(softHit.has_value());
  ASSERT_TRUE(run(*softHit).success);
  EXPECT_TRUE(produced(*softHit));
  EXPECT_EQ(ctx.core.render(softHit->result), CellValue(std::int64_t{1}));

  auto softMiss = compile("m[\"missing\"]?", bindings);
  ASSERT_TRUE(softMiss.has_value());
  ASSERT_TRUE(run(*softMiss).success);
  EXPECT_FALSE(produced(*softMiss));

  // `!` on a hit unwraps identically; on a miss the precondition fails —
  // a real ContractViolation, not a graceful produced=false.
  auto hardHit = compile("m[\"a\"]!", bindings);
  ASSERT_TRUE(hardHit.has_value());
  ASSERT_TRUE(run(*hardHit).success);
  EXPECT_TRUE(produced(*hardHit));
  EXPECT_EQ(ctx.core.render(hardHit->result), CellValue(std::int64_t{1}));

  auto hardMiss = compile("m[\"missing\"]!", bindings);
  ASSERT_TRUE(hardMiss.has_value());
  const auto violated = run(*hardMiss);
  EXPECT_FALSE(violated.success);
  EXPECT_EQ(violated.contractViolation, ContractViolationKind::Precondition);
}

TEST(VAgentCompilerTest, MapSetMarksReflectPayloadCellChannels) {
  // r2 vortex/codebase: #MAP_SET's marks bitmask must mark every payload
  // kind that can carry a cell index — Map/Opt(cell)/List/Tuple — not
  // just Scalar::Cell, or ephemeral refs stored through them go stale
  // across promote. Definite scalars must stay unmarked: syncMark decodes
  // the bits as a CellRef, so a marked int64 could alias an ephemeral
  // index.
  ScalarHarness h;
  const auto grab          = h.core.dims().grab;
  const auto step          = h.core.dims().step;
  const auto marksOperands = [&](std::string_view source,
                                 const CompilerBindings &bindings = {}) {
    const auto base = h.compiler.programOps().size();
    auto statement  = h.compile(source, bindings);
    EXPECT_TRUE(statement.has_value());
    if (!statement) return std::vector<std::int64_t>{};
    const auto &ops = h.compiler.programOps();
    std::vector<std::int64_t> marks;
    for (std::size_t i = base; i < ops.size(); ++i) {
      const CellRef op = ops[i];
      if (h.arena.textOf(op) != "#MAP_SET") continue;
      const auto first = h.arena.linked(op, grab, zigzag::DimVector::POS);
      EXPECT_TRUE(first.has_value());
      if (!first) continue;
      // Inputs chain grab(POS)→step(POS); the last slot names the
      // marks literal cell, whose content is the bitmask itself.
      CellRef last = zigzag::noCell;
      for (CellRef slot = *first; slot != zigzag::noCell;
           slot         = h.arena.linked(slot, step, zigzag::DimVector::POS)
                      .value_or(zigzag::noCell))
        last = slot;
      EXPECT_NE(last, zigzag::noCell);
      if (last == zigzag::noCell) continue;
      const auto ref = h.core.render(last);
      EXPECT_TRUE(ref.has_value() &&
                  std::holds_alternative<std::int64_t>(*ref));
      if (!ref || !std::holds_alternative<std::int64_t>(*ref)) continue;
      const auto marksCell = static_cast<CellRef>(std::get<std::int64_t>(*ref));
      const auto value     = h.core.render(marksCell);
      EXPECT_TRUE(value.has_value() &&
                  std::holds_alternative<std::int64_t>(*value));
      if (!value || !std::holds_alternative<std::int64_t>(*value)) continue;
      marks.push_back(std::get<std::int64_t>(*value));
    }
    return marks;
  };

  // A List value payload marks the value channel; the Str key does not.
  EXPECT_EQ(marksOperands("Map { \"k\": [1, 2] }"),
            std::vector<std::int64_t>{2});
  // A scalar value stays unmarked — marking it could alias a cell index.
  EXPECT_EQ(marksOperands("Map { \"k\": 5 }"), std::vector<std::int64_t>{0});
  // A nested Map literal emits its own #MAP_SET chain too — the outer
  // value marks 2, the inner scalar pair marks 0.
  const auto nested = marksOperands("Map { \"k\": Map { \"a\": 1 } }");
  ASSERT_EQ(nested.size(), 2u);
  EXPECT_NE(std::ranges::find(nested, 0), nested.end());
  EXPECT_NE(std::ranges::find(nested, 2), nested.end());

  // Opt<V> marks iff V can carry a cell index: `mc["a"]` is Opt<Cell>
  // (marks), `mi["a"]` is Opt<Int> (scalar payload — unmarked).
  const auto cellMapType = Type{"Map", {Type{"Str", {}}, Type{"Cell", {}}}};
  const auto intMapType  = Type{"Map", {Type{"Str", {}}, Type{"Int", {}}}};
  const auto anchor      = h.arena.makeCell();
  const CompilerBindings bindings{{"mc", {anchor, cellMapType}},
                                  {"mi", {anchor, intMapType}}};
  EXPECT_EQ(marksOperands("Map { \"k\": mc[\"a\"] }", bindings),
            std::vector<std::int64_t>{2});
  EXPECT_EQ(marksOperands("Map { \"k\": mi[\"a\"] }", bindings),
            std::vector<std::int64_t>{0});
}

} // namespace
