#include <gtest/gtest.h>

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "common/xanadu/vagent/inlang_checker.hpp"
#include "common/xanadu/vagent/meta.hpp"
#include "common/xanadu/vagent/module.hpp"
#include "common/xanadu/vagent/parser.hpp"
#include "common/xanadu/vagent/r1_ast.hpp"
#include "common/xanadu/vagent/records.hpp"
#include "common/xanadu/vortex/worker_context.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"
#include "common/xanadu/zigzag/cell_views.hpp"

namespace {

using namespace xanadu::vagent;
using zigzag::CellRef;
using zigzag::noCell;
using zigzag::Posward;

struct CheckerHarness {
  zigzag::ArenaManifold arena;
  zigzag::vortex::VortexCore core{arena};
  zigzag::vortex::VortexVM vm{core};
  CellRef programRoot{noCell};
  CellRef agentCell{noCell};
  std::optional<MetaRuntime> meta;

  CheckerHarness() {
    programRoot = arena.makeCell();
    agentCell   = arena.makeCell();
    auto binds  = mintMetaBindSet(arena, core, programRoot, agentCell);
    EXPECT_TRUE(binds.has_value());
    if (binds) {
      meta.emplace(core, vm, *binds);
    }
  }

  MetaRuntime &rt() { return *meta; }

  CellRef makeParamChain(
      std::initializer_list<std::pair<std::string_view, std::string_view>>
          spec) {
    CellRef head = noCell;
    CellRef tail = noCell;
    for (const auto &[name, ty] : spec) {
      const CellRef p = arena.makeCell(name);
      zigzag::expectWritten(
          arena.link(p, core.dims().values, Posward, arena.makeCell(ty)));
      if (head == noCell) {
        head = p;
      } else {
        zigzag::expectWritten(arena.link(tail, core.dims().step, Posward, p));
      }
      tail = p;
    }
    return head;
  }

  InlangCheckResult
  checkExpr(std::string_view source,
            std::initializer_list<std::pair<std::string_view, std::string_view>>
                paramsSpec  = {},
            bool importMeta = true, CellRef *outRoot = nullptr) {
    auto parsed = Parser(source).parseExpression();
    if (!parsed) {
      return InlangCheckResult{.ok = false, .error = "parse failed"};
    }
    auto r1Root = marshalAstToR1(arena, core, **parsed);
    if (!r1Root) {
      return InlangCheckResult{.ok = false, .error = r1Root.error()};
    }
    if (outRoot != nullptr) *outRoot = *r1Root;
    std::optional<CellRef> pArg;
    if (paramsSpec.size() > 0) {
      pArg = makeParamChain(paramsSpec);
    }
    return runInlangChecker(arena, core, vm, rt(), *r1Root, pArg, importMeta);
  }

  void expectRefused(
      std::string_view source,
      std::initializer_list<std::pair<std::string_view, std::string_view>>
          paramsSpec  = {},
      bool importMeta = true) {
    auto parsed = Parser(source).parseExpression();
    ASSERT_TRUE(parsed.has_value())
        << "Test source failed to parse: " << source;
    const auto res = checkExpr(source, paramsSpec, importMeta);
    EXPECT_FALSE(res.ok) << "Expected checker refusal for: " << source;
    EXPECT_FALSE(res.error.empty())
        << "Expected non-empty diagnostic for: " << source;
    EXPECT_EQ(res.error.find("produced no result"), std::string::npos)
        << "Checker aborted with goal failure on: " << source << " ("
        << res.error << ")";
  }
};

constexpr std::string_view kReservedMetaNames[] = {
    "run",           "value_of",       "register",         "register_all",
    "registration",  "dim_named",      "as_body",          "head_of",
    "var_of",        "make_cell",      "boot_writer",      "boot_linker",
    "join_batch",    "build_fragment", "compile_fragment", "grab_of",
    "step_of",       "values_of",      "set_values",       "set_var",
    "link_of",       "links_of",       "set_link",         "append_link",
    "mint_op",       "op_bind_in",     "op_bind_out",      "none_cell",
    "str_to_double",
};

TEST(VAgentInlangCheckerTest, ReservedParameterNamesRejected) {
  CheckerHarness h;
  for (const std::string_view reserved :
       {"result", "produced", "pure", "closed", "arity"}) {
    SCOPED_TRACE(reserved);
    const auto checkRes = h.checkExpr("42", {{reserved, "Int"}}, true);
    EXPECT_FALSE(checkRes.ok);
    EXPECT_NE(checkRes.error.find("reserved"), std::string::npos);
  }
}

TEST(VAgentInlangCheckerTest, UnimportedStdMetaReservedIdentifiersRejected) {
  CheckerHarness h;
  for (const std::string_view name : kReservedMetaNames) {
    SCOPED_TRACE(name);
    const auto identRes = h.checkExpr(name, {}, false);
    EXPECT_FALSE(identRes.ok) << "Expected refusal for unimported " << name;
    EXPECT_EQ(identRes.error.find("produced no result"), std::string::npos)
        << identRes.error;

    const auto paramRes = h.checkExpr("42", {{name, "Int"}}, true);
    EXPECT_FALSE(paramRes.ok) << "Expected shadow refusal for param " << name;
    EXPECT_EQ(paramRes.error.find("produced no result"), std::string::npos)
        << paramRes.error;
  }

  // Local let shadowing std:meta keywords is refused only when std:meta is
  // imported (matching checker.cpp).
  h.expectRefused("{ let make_cell := 1; make_cell }", {}, true);
  const auto unimportedLet =
      h.checkExpr("{ let make_cell := 1; make_cell }", {}, false);
  EXPECT_TRUE(unimportedLet.ok) << unimportedLet.error;
  EXPECT_EQ(unimportedLet.resultType, "Int");
}

TEST(VAgentInlangCheckerTest, PureClosedScalarArithmeticInfersAndAnnotates) {
  CheckerHarness h;
  auto &arena      = h.arena;
  const auto &dims = h.core.dims();

  CellRef r1Root = noCell;
  const auto checkRes =
      h.checkExpr("a + b", {{"a", "Int"}, {"b", "Int"}}, true, &r1Root);
  EXPECT_TRUE(checkRes.ok) << checkRes.error;
  EXPECT_EQ(checkRes.resultType, "Int");
  EXPECT_TRUE(checkRes.pure);
  EXPECT_TRUE(checkRes.closed);
  EXPECT_EQ(checkRes.arity, 2u);

  // Per-node +d.values annotation across the R1 AST tree (Stage 5 reads this)
  const auto val = arena.linked(r1Root, dims.values, Posward);
  ASSERT_TRUE(val.has_value());
  EXPECT_EQ(arena.textOf(*val), "Int");

  const auto lhs = arena.linked(r1Root, dims.grab, Posward);
  ASSERT_TRUE(lhs.has_value());
  const auto lhsTy = arena.linked(*lhs, dims.values, Posward);
  ASSERT_TRUE(lhsTy.has_value());
  EXPECT_EQ(arena.textOf(*lhsTy), "Int");

  const auto rhs = arena.linked(*lhs, dims.step, Posward);
  ASSERT_TRUE(rhs.has_value());
  const auto rhsTy = arena.linked(*rhs, dims.values, Posward);
  ASSERT_TRUE(rhsTy.has_value());
  EXPECT_EQ(arena.textOf(*rhsTy), "Int");

  // Root metadata on +d.vars
  const auto resVar = varsRecord(arena, h.core, r1Root, "result_type", false);
  ASSERT_TRUE(resVar.has_value());
  const auto resVal = arena.linked(*resVar, dims.values, Posward);
  ASSERT_TRUE(resVal.has_value());
  EXPECT_EQ(arena.textOf(*resVal), "Int");

  const auto pureVar = varsRecord(arena, h.core, r1Root, "pure", false);
  ASSERT_TRUE(pureVar.has_value());
  const auto pureVal = arena.linked(*pureVar, dims.values, Posward);
  ASSERT_TRUE(pureVal.has_value());
  EXPECT_EQ(arena.asInt64(*pureVal), std::optional<std::int64_t>{1});

  const auto closedVar = varsRecord(arena, h.core, r1Root, "closed", false);
  ASSERT_TRUE(closedVar.has_value());
  const auto closedVal = arena.linked(*closedVar, dims.values, Posward);
  ASSERT_TRUE(closedVal.has_value());
  EXPECT_EQ(arena.asInt64(*closedVal), std::optional<std::int64_t>{1});

  const auto arityVar = varsRecord(arena, h.core, r1Root, "arity", false);
  ASSERT_TRUE(arityVar.has_value());
  const auto arityVal = arena.linked(*arityVar, dims.values, Posward);
  ASSERT_TRUE(arityVal.has_value());
  EXPECT_EQ(arena.asInt64(*arityVal), std::optional<std::int64_t>{2});
}

TEST(VAgentInlangCheckerTest, UnresolvedVariableCapturesAndFlagsNotClosed) {
  CheckerHarness h;
  auto &arena      = h.arena;
  const auto &dims = h.core.dims();

  // R1 AST: a + y + z (y and z are free/outer -> cap$1 and cap$2)
  CellRef r1Root = noCell;
  const auto checkRes =
      h.checkExpr("(a + y) + z", {{"a", "Int"}}, true, &r1Root);
  EXPECT_TRUE(checkRes.ok) << checkRes.error;
  EXPECT_FALSE(checkRes.closed);
  EXPECT_TRUE(checkRes.pure);
  EXPECT_EQ(checkRes.arity, 1u);

  const auto innerAdd = arena.linked(r1Root, dims.grab, Posward);
  ASSERT_TRUE(innerAdd.has_value());
  const auto lhsA = arena.linked(*innerAdd, dims.grab, Posward);
  ASSERT_TRUE(lhsA.has_value());
  const auto capY = arena.linked(*lhsA, dims.step, Posward);
  ASSERT_TRUE(capY.has_value());
  const auto capYRec = varsRecord(arena, h.core, *capY, "capture", false);
  ASSERT_TRUE(capYRec.has_value());
  const auto capYName = arena.linked(*capYRec, dims.values, Posward);
  ASSERT_TRUE(capYName.has_value());
  EXPECT_EQ(arena.textOf(*capYName), "cap$1");

  const auto capZ = arena.linked(*innerAdd, dims.step, Posward);
  ASSERT_TRUE(capZ.has_value());
  const auto capZRec = varsRecord(arena, h.core, *capZ, "capture", false);
  ASSERT_TRUE(capZRec.has_value());
  const auto capZName = arena.linked(*capZRec, dims.values, Posward);
  ASSERT_TRUE(capZName.has_value());
  EXPECT_EQ(arena.textOf(*capZName), "cap$2");
}

TEST(VAgentInlangCheckerTest, ImpureCallMarksNotPure) {
  CheckerHarness h;

  for (const std::string_view expr :
       {"make_cell(1)", "set_link(c, \"d.step\", c)", "mint_op(\"Add\")",
        "register(c)", "build_fragment(c)", "join_batch(c)"}) {
    SCOPED_TRACE(expr);
    const auto checkRes = h.checkExpr(expr, {{"c", "Cell"}}, true);
    EXPECT_TRUE(checkRes.ok) << checkRes.error;
    EXPECT_FALSE(checkRes.pure);
  }
}

TEST(VAgentInlangCheckerTest, ScalarLiteralsAndArithmeticRules) {
  CheckerHarness h;

  EXPECT_EQ(h.checkExpr("42").resultType, "Int");
  EXPECT_EQ(h.checkExpr("3.5").resultType, "Float");
  EXPECT_EQ(h.checkExpr("true").resultType, "Bool");
  EXPECT_EQ(h.checkExpr("\"hello\"").resultType, "Str");
  EXPECT_EQ(h.checkExpr("()").resultType, "()");

  const auto floatMath = h.checkExpr("x * 2.0 + 1.5", {{"x", "Float"}});
  EXPECT_TRUE(floatMath.ok) << floatMath.error;
  EXPECT_EQ(floatMath.resultType, "Float");

  // Mixed numeric types do not coerce implicitly
  h.expectRefused("1 + 2.0");
  h.expectRefused("1.5 % 1.0");
  h.expectRefused("\"a\" + 1");

  // Comparisons & boolean operators
  const auto cmpOk = h.checkExpr("(x < 10) and (x >= 0)", {{"x", "Int"}});
  EXPECT_TRUE(cmpOk.ok) << cmpOk.error;
  EXPECT_EQ(cmpOk.resultType, "Bool");

  h.expectRefused("1 and 2");
  h.expectRefused("true < false");

  const auto concatStr = h.checkExpr("\"hi\" ++ \"!\"");
  EXPECT_TRUE(concatStr.ok) << concatStr.error;
  EXPECT_EQ(concatStr.resultType, "Str");
}

TEST(VAgentInlangCheckerTest, OptionalsCoalesceUnwrapAndSafeNav) {
  CheckerHarness h;

  const auto coal = h.checkExpr("x ?? 0", {{"x", "Opt<Int>"}});
  EXPECT_TRUE(coal.ok) << coal.error;
  EXPECT_EQ(coal.resultType, "Int");

  // Non-Opt on LHS of ?? is rejected
  h.expectRefused("x ?? 0", {{"x", "Int"}});

  // Soft (?) and hard (!) unwrap on Opt<Str>
  const auto softU = h.checkExpr("s?", {{"s", "Opt<Str>"}});
  EXPECT_TRUE(softU.ok) << softU.error;
  EXPECT_EQ(softU.resultType, "Str");

  const auto hardU = h.checkExpr("s!", {{"s", "Opt<Str>"}});
  EXPECT_TRUE(hardU.ok) << hardU.error;
  EXPECT_EQ(hardU.resultType, "Str");

  // Safe navigation on Opt<Map<Str, Int>> and Map<Str, Int>
  const auto snLen = h.checkExpr("m?.len", {{"m", "Opt<Map<Str, Int>>"}});
  EXPECT_TRUE(snLen.ok) << snLen.error;
  EXPECT_EQ(snLen.resultType, "Opt<Int>");

  const auto snKeys = h.checkExpr("m?.keys", {{"m", "Map<Str, Int>"}});
  EXPECT_TRUE(snKeys.ok) << snKeys.error;
  EXPECT_EQ(snKeys.resultType, "Opt<List<Str>>");
}

TEST(VAgentInlangCheckerTest, BlockLetScopingPromotionAndIfBranches) {
  CheckerHarness h;

  // Let scoping with T -> Opt<T> promotion, none -> Opt<Int>, [] -> List<Int>
  const auto promoted = h.checkExpr(R"({
    let a: Opt<Int> := 42
    let b: Opt<Int> := none
    let xs: List<Int> := []
    let y := a ?? 0
    if y > 0 then y else 0
  })");
  EXPECT_TRUE(promoted.ok) << promoted.error;
  EXPECT_EQ(promoted.resultType, "Int");
  EXPECT_TRUE(promoted.pure);
  EXPECT_TRUE(promoted.closed);

  // Unannotated none is rejected
  h.expectRefused("{ let x := none; x }");
  // Annotation mismatch is rejected (scalar and Map<K, V>)
  h.expectRefused("{ let x: Int := \"bad\"; x }");
  h.expectRefused(
      "{ let m: Map<Str, Int> := Map { \"a\": \"not_an_int\" }; m }");
  h.expectRefused("{ let m: Map<Str, Int> := Map { 1: 42 }; m }");
  // Inner let does not leak outside block
  EXPECT_FALSE(h.checkExpr("{ { let inner := 1; inner }; inner }").closed);

  // Return checks its operand expression (annotations, purity, captures)
  CellRef retRoot = noCell;
  const auto retCheck =
      h.checkExpr("{ return make_cell(1) }", {}, true, &retRoot);
  EXPECT_TRUE(retCheck.ok) << retCheck.error;
  EXPECT_EQ(retCheck.resultType, "<bottom>");
  EXPECT_FALSE(retCheck.pure);
  const auto retChild = h.arena.linked(retRoot, h.core.dims().grab, Posward);
  ASSERT_TRUE(retChild.has_value());
  const auto retOperand =
      h.arena.linked(*retChild, h.core.dims().grab, Posward);
  ASSERT_TRUE(retOperand.has_value());
  const auto retOperandTy =
      h.arena.linked(*retOperand, h.core.dims().values, Posward);
  ASSERT_TRUE(retOperandTy.has_value());
  EXPECT_EQ(h.arena.textOf(*retOperandTy), "Cell");

  // One-armed if producing non-() is rejected; mismatched branches rejected
  h.expectRefused("if a > 0 then 1", {{"a", "Int"}});
  h.expectRefused("if a > 0 then 1 else \"s\"", {{"a", "Int"}});
}

TEST(VAgentInlangCheckerTest, ControlFlowWhileMatchAndAggregates) {
  CheckerHarness h;

  const auto whileOk = h.checkExpr(R"({
    let i := 0
    while i < 10 do {
      i := i + 1
    }
    i
  })");
  EXPECT_TRUE(whileOk.ok) << whileOk.error;
  EXPECT_EQ(whileOk.resultType, "Int");
  // Local let assignment stays pure
  EXPECT_TRUE(whileOk.pure);

  // Match on Opt<Int> with Some pattern, wildcard, and guard
  const auto matchOk = h.checkExpr(R"(
    match x with {
      Some(?v) where v > 0 => v + 1
      _ => 0
    }
  )",
                                   {{"x", "Opt<Int>"}});
  EXPECT_TRUE(matchOk.ok) << matchOk.error;
  EXPECT_EQ(matchOk.resultType, "Int");

  // Indexing on Str, List<Int>, Map<Str, Int>
  EXPECT_EQ(h.checkExpr("s[1]", {{"s", "Str"}}).resultType, "Str");
  EXPECT_EQ(h.checkExpr("xs[2]", {{"xs", "List<Int>"}}).resultType, "Int");
  EXPECT_EQ(h.checkExpr("m[\"k\"]", {{"m", "Map<Str, Int>"}}).resultType,
            "Opt<Int>");
  // 1-based indexing rejects index 0
  h.expectRefused("xs[0]", {{"xs", "List<Int>"}});

  // Map field access & list/map/range literals
  EXPECT_EQ(h.checkExpr("m.len", {{"m", "Map<Str, Int>"}}).resultType, "Int");
  EXPECT_EQ(h.checkExpr("m.keys", {{"m", "Map<Str, Int>"}}).resultType,
            "List<Str>");
  EXPECT_EQ(h.checkExpr("[1, 2, 3]").resultType, "List<Int>");
  EXPECT_EQ(h.checkExpr("1 to 5").resultType, "List<Int>");
  EXPECT_EQ(h.checkExpr("Map{\"a\": 1, \"b\": 2}").resultType, "Map<Str, Int>");
}

TEST(VAgentInlangCheckerTest, ConditionPositionValidation) {
  CheckerHarness h;

  // Expression-level conditions (`if` / `while`) accept bare Bool literals,
  // bare Bool identifiers, comparisons, negated Bool, & chains, and
  // goal-directed tests (matching checker.cpp's `allowBareBool = true`).
  const auto ifTrue = h.checkExpr("if true then 1 else 2");
  EXPECT_TRUE(ifTrue.ok) << ifTrue.error;
  EXPECT_EQ(ifTrue.resultType, "Int");

  const auto ifFalse = h.checkExpr("if false then 1 else 2");
  EXPECT_TRUE(ifFalse.ok) << ifFalse.error;
  EXPECT_EQ(ifFalse.resultType, "Int");

  const auto ifFlag = h.checkExpr("if flag then 1 else 2", {{"flag", "Bool"}});
  EXPECT_TRUE(ifFlag.ok) << ifFlag.error;
  EXPECT_EQ(ifFlag.resultType, "Int");

  const auto whileTrue = h.checkExpr("while true do { () }");
  EXPECT_TRUE(whileTrue.ok) << whileTrue.error;
  EXPECT_EQ(whileTrue.resultType, "()");

  const auto whileFlag =
      h.checkExpr("while running do { () }", {{"running", "Bool"}});
  EXPECT_TRUE(whileFlag.ok) << whileFlag.error;
  EXPECT_EQ(whileFlag.resultType, "()");

  EXPECT_TRUE(h.checkExpr("if flag & other then 1 else 2",
                          {{"flag", "Bool"}, {"other", "Bool"}})
                  .ok);
  EXPECT_TRUE(h.checkExpr("if flag | other then 1 else 2",
                          {{"flag", "Bool"}, {"other", "Bool"}})
                  .ok);
  EXPECT_TRUE(h.checkExpr("if a > 0 then 1 else 2", {{"a", "Int"}}).ok);
  EXPECT_TRUE(
      h.checkExpr("if flag == true then 1 else 2", {{"flag", "Bool"}}).ok);
  EXPECT_TRUE(h.checkExpr("if not flag then 1 else 2", {{"flag", "Bool"}}).ok);
  EXPECT_TRUE(h.checkExpr("if (a > 0) & (b < 10) then 1 else 2",
                          {{"a", "Int"}, {"b", "Int"}})
                  .ok);
  EXPECT_TRUE(h.checkExpr("while i < 10 do { () }", {{"i", "Int"}}).ok);

  // Goal-directed conditions (`?` scan and soft unwrap `x?`) pass in if/while.
  const auto ifScan =
      h.checkExpr("if s ? any(\"0123456789\") then 1 else 2", {{"s", "Str"}});
  EXPECT_TRUE(ifScan.ok) << ifScan.error;
  EXPECT_EQ(ifScan.resultType, "Int");

  const auto ifSoft = h.checkExpr("if x? then 1 else 2", {{"x", "Opt<Int>"}});
  EXPECT_TRUE(ifSoft.ok) << ifSoft.error;
  EXPECT_EQ(ifSoft.resultType, "Int");

  // Direct bare Bool parameter chain and exact `lexer:number_kind` body.
  const auto numKindShort = h.checkExpr(
      "if is_hex then \"Integer\" else if is_dur then \"Duration\" else "
      "\"Float\"",
      {{"is_hex", "Bool"}, {"is_dur", "Bool"}});
  EXPECT_TRUE(numKindShort.ok) << numKindShort.error;
  EXPECT_EQ(numKindShort.resultType, "Str");

  const auto numKindFull = h.checkExpr(R"({
    let n := str_len(tok)
    let p2 := if n >= 2 then str_slice(tok, 0, 2) else ""
    let is_hex := if p2 == "0x" then true else if p2 == "0X" then true else false
    if is_hex then {
      "Integer"
    } else {
      let tail1 := if n >= 1 then str_slice(tok, n - 1, n) else ""
      let tail3 := if n >= 3 then str_slice(tok, n - 3, n) else ""
      let is_dur := if tail1 == "s" then true else if tail3 == "min" then true else false
      if is_dur then {
        "Duration"
      } else {
        let pre := tok ? (tab(upto(".eE")) | tok)
        if str_len(pre) < n then "Float" else "Integer"
      }
    }
  })",
                                       {{"tok", "Str"}});
  EXPECT_TRUE(numKindFull.ok) << numKindFull.error;
  EXPECT_EQ(numKindFull.resultType, "Str");
  EXPECT_TRUE(numKindFull.pure);
  EXPECT_TRUE(numKindFull.closed);
  EXPECT_EQ(numKindFull.arity, 1u);

  // Non-Bool bare literals, identifiers, and non-goal expressions are refused
  // in `if` and `while` conditions.
  h.expectRefused("if 42 then 1 else 2");
  h.expectRefused("if 1 then 1 else 2");
  h.expectRefused("if \"abc\" then 1 else 2");
  h.expectRefused("if n then 1 else 2", {{"n", "Int"}});
  h.expectRefused("if 1 + 2 then 1 else 2");
  h.expectRefused("while 42 do { () }");
  h.expectRefused("while n do { () }", {{"n", "Int"}});

  // `match ... where` guards keep the strict Bool gate (matching
  // checker.cpp's `RejectsBareBoolMatchGuardsAndContracts`): bare Bool
  // identifiers and literals are refused, while comparisons and predicates
  // are accepted.
  h.expectRefused("match x with {\n  ?n where flag => n\n  _ => 0\n}",
                  {{"x", "Int"}, {"flag", "Bool"}});
  h.expectRefused("match x with {\n  ?n where true => n\n  _ => 0\n}",
                  {{"x", "Int"}});
  h.expectRefused("match x with {\n  ?n where false => n\n  _ => 0\n}",
                  {{"x", "Int"}});
  h.expectRefused("match x with {\n  ?n where 1 => n\n  _ => 0\n}",
                  {{"x", "Int"}});
  h.expectRefused("match x with {\n  ?n where (n > 0) & flag => n\n  _ => 0\n}",
                  {{"x", "Int"}, {"flag", "Bool"}});

  const auto matchEq =
      h.checkExpr("match x with {\n  ?n where flag == true => n\n  _ => 0\n}",
                  {{"x", "Int"}, {"flag", "Bool"}});
  EXPECT_TRUE(matchEq.ok) << matchEq.error;
  EXPECT_EQ(matchEq.resultType, "Int");

  const auto matchCmp = h.checkExpr(
      "match x with {\n  ?n where n > 0 => n\n  _ => 0\n}", {{"x", "Int"}});
  EXPECT_TRUE(matchCmp.ok) << matchCmp.error;
  EXPECT_EQ(matchCmp.resultType, "Int");

  const auto matchChain = h.checkExpr(
      "match x with {\n  ?n where (n > 0) & (flag == true) => n\n  _ => 0\n}",
      {{"x", "Int"}, {"flag", "Bool"}});
  EXPECT_TRUE(matchChain.ok) << matchChain.error;
  EXPECT_EQ(matchChain.resultType, "Int");

  const auto matchPred =
      h.checkExpr("match x with {\n  ?n where bool_not(flag) => n\n  _ => 0\n}",
                  {{"x", "Int"}, {"flag", "Bool"}});
  EXPECT_TRUE(matchPred.ok) << matchPred.error;
  EXPECT_EQ(matchPred.resultType, "Int");
}

TEST(VAgentInlangCheckerTest, BuiltinsScanMetaAndZigZagPurity) {
  CheckerHarness h;

  // Pure data builtins
  const auto dataOk = h.checkExpr(R"({
    let n := str_len(s)
    let sub := str_slice(s, 0, n)
    let ch := byte_at(sub, 1)
    let txt := int_to_str(ch ?? 0)
    let parsed := str_to_int(txt)
    let b := bool_not(parsed == none)
    b
  })",
                                  {{"s", "Str"}});
  EXPECT_TRUE(dataOk.ok) << dataOk.error;
  EXPECT_EQ(dataOk.resultType, "Bool");
  EXPECT_TRUE(dataOk.pure);

  // Scan builtins inside '?'
  const auto scanOk = h.checkExpr(R"(
    s ? {
      let start := pos()
      let _ := any("abc")
      let _ := many("xyz")
      let _ := upto(":")
      let _ := match(":")
      let _ := find("end")
      let _ := move(1)
      let _ := tab(start + 1)
      subject()
    }
  )",
                                  {{"s", "Str"}});
  EXPECT_TRUE(scanOk.ok) << scanOk.error;
  EXPECT_EQ(scanOk.resultType, "Str");
  EXPECT_TRUE(scanOk.pure);

  // Read-only zz.* vs mutating zz.*
  const auto zzRead = h.checkExpr("zz.text_of(c)", {{"c", "Cell"}});
  EXPECT_TRUE(zzRead.ok) << zzRead.error;
  EXPECT_EQ(zzRead.resultType, "Str");
  EXPECT_TRUE(zzRead.pure);

  const auto zzWrite = h.checkExpr("zz.make_cell(\"x\")");
  EXPECT_TRUE(zzWrite.ok) << zzWrite.error;
  EXPECT_EQ(zzWrite.resultType, "Cell");
  EXPECT_FALSE(zzWrite.pure);

  // Non-local assignment is impure
  const auto nonLocalAssign = h.checkExpr("p := 10", {{"p", "Int"}});
  EXPECT_TRUE(nonLocalAssign.ok) << nonLocalAssign.error;
  EXPECT_FALSE(nonLocalAssign.pure);

  // Pure vs mutating cells"..." paths
  const auto pureCells =
      h.checkExpr("cells\"$root+d.step\"", {{"root", "Cell"}});
  EXPECT_TRUE(pureCells.ok) << pureCells.error;
  EXPECT_EQ(pureCells.resultType, "List<Cell>");
  EXPECT_TRUE(pureCells.pure);

  const auto mutCells =
      h.checkExpr("cells\"$root+d.step:'x'\"", {{"root", "Cell"}});
  EXPECT_TRUE(mutCells.ok) << mutCells.error;
  EXPECT_EQ(mutCells.resultType, "List<Cell>");
  EXPECT_FALSE(mutCells.pure);
}

TEST(VAgentInlangCheckerTest, FullMultiNodeAnnotationWalkIsExhaustive) {
  CheckerHarness h;
  auto &arena      = h.arena;
  const auto &dims = h.core.dims();

  CellRef r1Root = noCell;
  const auto checkRes =
      h.checkExpr("if (x > 0) & (y < 10) then x + y else 0",
                  {{"x", "Int"}, {"y", "Int"}}, true, &r1Root);
  ASSERT_TRUE(checkRes.ok) << checkRes.error;
  EXPECT_EQ(checkRes.resultType, "Int");

  // BFS/DFS verify every expression node reachable via +d.grab/+d.step
  // carries a non-empty +d.values type cell for Stage 5 ExprEmitter.
  std::vector<CellRef> stack{r1Root};
  std::size_t annotatedCount = 0;
  while (!stack.empty()) {
    const CellRef node = stack.back();
    stack.pop_back();
    const auto ty = arena.linked(node, dims.values, Posward);
    ASSERT_TRUE(ty.has_value())
        << "Missing +d.values type annotation on R1 node kind '"
        << arena.textOf(node) << "'";
    EXPECT_FALSE(arena.textOf(*ty).empty());
    ++annotatedCount;
    for (auto child = arena.linked(node, dims.grab, Posward); child.has_value();
         child      = arena.linked(*child, dims.step, Posward)) {
      stack.push_back(*child);
    }
  }
  EXPECT_GE(annotatedCount, 12u);
}

TEST(VAgentInlangCheckerTest,
     PreservesWorkerContextHostOpHandlerAndCoexistsWithStreamPass) {
  zigzag::vortex::WorkerContext ctx;
  auto &arena      = ctx.arena;
  const auto &dims = ctx.core.dims();

  const CellRef programRoot = arena.makeCell();
  const CellRef agentCell   = arena.makeCell();
  auto binds = mintMetaBindSet(arena, ctx.core, programRoot, agentCell);
  ASSERT_TRUE(binds.has_value());
  MetaRuntime meta(ctx.core, ctx.vm, *binds);

  auto parsed1 = Parser("a + 1").parseExpression();
  ASSERT_TRUE(parsed1.has_value());
  auto r1 = marshalAstToR1(arena, ctx.core, **parsed1);
  ASSERT_TRUE(r1.has_value());

  const CellRef pA = arena.makeCell("a");
  zigzag::expectWritten(
      arena.link(pA, dims.values, Posward, arena.makeCell("Int")));

  const auto res1 =
      runInlangChecker(arena, ctx.core, ctx.vm, meta, *r1, pA, true);
  EXPECT_TRUE(res1.ok) << res1.error;
  EXPECT_EQ(res1.resultType, "Int");

  // Stream-pass defs and R1 defs coexist on std:compiler:checker's
  // declaration table, parked on home's +d.lineage.
  CellRef checkerMod = noCell;
  for (const CellRef table : zigzag::rankAfter(
           arena, ctx.core.home(), ctx.core.findOrMintDimension("d.lineage"))) {
    if (arena.textOf(table) == "std:compiler:checker") {
      checkerMod = table;
      break;
    }
  }
  ASSERT_NE(checkerMod, noCell);
  const auto declared = [&](std::string_view name) {
    return xanadu::vagent::declarationNamed(arena, ctx.core, checkerMod, name);
  };
  const bool hasCheckStream = declared("check_stream").has_value();
  const bool hasRunStage    = declared("run_stage").has_value();
  const bool hasCheckR1     = declared("check_r1").has_value();
  CellRef probeHead         = noCell;
  if (const auto sym = declared("r1_probe_host"))
    if (auto h = arena.linked(*sym, dims.values, Posward))
      probeHead = arena.handleTarget(*h).value_or(*h);
  EXPECT_TRUE(hasCheckStream);
  EXPECT_TRUE(hasRunStage);
  EXPECT_TRUE(hasCheckR1);
  ASSERT_NE(probeHead, noCell);

  // WorkerContext's HostOpHandler must remain active after runInlangChecker.
  const auto probeOut = meta.runFragment(probeHead, {});
  EXPECT_TRUE(probeOut.produced);
  ASSERT_TRUE(probeOut.result.has_value());
  // A Cell result is a reference: an integer is never a cell.
  EXPECT_TRUE(
      std::holds_alternative<zigzag::vortex::CellReference>(*probeOut.result));
}

TEST(VAgentInlangCheckerTest, RecursiveNestedBracketTypeNormalization) {
  CheckerHarness h;

  // Opt<[Int]> -> Opt<List<Int>>
  const auto optListParam = h.checkExpr("x", {{"x", "Opt<[Int]>"}});
  EXPECT_TRUE(optListParam.ok) << optListParam.error;
  EXPECT_EQ(optListParam.resultType, "Opt<List<Int>>");

  const auto optListLet = h.checkExpr(R"({
    let x: Opt<[Int]> := [1, 2]
    let y: Opt<[Int]> := none
    x ?? (y ?? [3])
  })");
  EXPECT_TRUE(optListLet.ok) << optListLet.error;
  EXPECT_EQ(optListLet.resultType, "List<Int>");

  // Map<Str, [Int]> -> Map<Str, List<Int>>
  const auto mapListParam = h.checkExpr("m[\"k\"]", {{"m", "Map<Str, [Int]>"}});
  EXPECT_TRUE(mapListParam.ok) << mapListParam.error;
  EXPECT_EQ(mapListParam.resultType, "Opt<List<Int>>");

  const auto mapListLet = h.checkExpr(R"({
    let m: Map<Str, [Int]> := Map { "a": [1, 2], "b": [] }
    m
  })");
  EXPECT_TRUE(mapListLet.ok) << mapListLet.error;
  EXPECT_EQ(mapListLet.resultType, "Map<Str, List<Int>>");

  // [[Int]] and [ [Int] ] -> List<List<Int>>
  const auto nestedListParam = h.checkExpr("xss", {{"xss", "[ [Int] ]"}});
  EXPECT_TRUE(nestedListParam.ok) << nestedListParam.error;
  EXPECT_EQ(nestedListParam.resultType, "List<List<Int>>");

  const auto nestedListLet = h.checkExpr(R"({
    let xss: [[Int]] := [[1, 2], [3]]
    xss[1]
  })");
  EXPECT_TRUE(nestedListLet.ok) << nestedListLet.error;
  EXPECT_EQ(nestedListLet.resultType, "List<Int>");

  // Code<[Int]> -> Code<List<Int>>
  const auto codeList = h.checkExpr("run(c)", {{"c", "Code<[Int]>"}});
  EXPECT_TRUE(codeList.ok) << codeList.error;
  EXPECT_EQ(codeList.resultType, "List<Int>");

  // Tuple types ([Int], Opt<[Str]>) and Tuple<[Int], [Str]>
  const auto tupleParam = h.checkExpr("p", {{"p", "([Int], Opt<[Str]>)"}});
  EXPECT_TRUE(tupleParam.ok) << tupleParam.error;
  EXPECT_EQ(tupleParam.resultType, "Tuple<List<Int>, Opt<List<Str>>>");

  const auto tupleLet = h.checkExpr(R"({
    let p: ([Int], Str) := ([], "ok")
    p
  })");
  EXPECT_TRUE(tupleLet.ok) << tupleLet.error;
  EXPECT_EQ(tupleLet.resultType, "Tuple<List<Int>, Str>");

  // Deep nesting: Opt<Map<Str, [[Int]]>>
  const auto deepParam = h.checkExpr("d", {{"d", "Opt<Map<Str, [[Int]]>>"}});
  EXPECT_TRUE(deepParam.ok) << deepParam.error;
  EXPECT_EQ(deepParam.resultType, "Opt<Map<Str, List<List<Int>>>>");
}

TEST(VAgentInlangCheckerTest, SafeNavMethodCallsLiftWithoutDoubleWrapping) {
  CheckerHarness h;
  auto &arena      = h.arena;
  const auto &dims = h.core.dims();

  // m?.get("k") on Opt<Map<Str, Int>> -> Opt<Int> (no Opt<Opt<Int>>)
  CellRef getRoot  = noCell;
  const auto snGet = h.checkExpr("m?.get(\"k\")", {{"m", "Opt<Map<Str, Int>>"}},
                                 true, &getRoot);
  EXPECT_TRUE(snGet.ok) << snGet.error;
  EXPECT_EQ(snGet.resultType, "Opt<Int>");
  const auto getCallee = arena.linked(getRoot, dims.grab, Posward);
  ASSERT_TRUE(getCallee.has_value());
  EXPECT_EQ(arena.textOf(*getCallee), "safenav");
  const auto getCalleeTy = arena.linked(*getCallee, dims.values, Posward);
  ASSERT_TRUE(getCalleeTy.has_value());
  EXPECT_EQ(arena.textOf(*getCalleeTy), "Opt<Int>");

  // Non-Opt Map receiver also lifts cleanly
  const auto snGetRaw =
      h.checkExpr("m?.get(\"k\")", {{"m", "Map<Str, [Int]>"}});
  EXPECT_TRUE(snGetRaw.ok) << snGetRaw.error;
  EXPECT_EQ(snGetRaw.resultType, "Opt<List<Int>>");

  // m?.len(), m?.has("k"), m?.contains("k"), m?.keys()
  CellRef lenRoot = noCell;
  const auto snLen =
      h.checkExpr("m?.len()", {{"m", "Opt<Map<Str, Int>>"}}, true, &lenRoot);
  EXPECT_TRUE(snLen.ok) << snLen.error;
  EXPECT_EQ(snLen.resultType, "Opt<Int>");
  const auto lenCallee = arena.linked(lenRoot, dims.grab, Posward);
  ASSERT_TRUE(lenCallee.has_value());
  const auto lenCalleeTy = arena.linked(*lenCallee, dims.values, Posward);
  ASSERT_TRUE(lenCalleeTy.has_value());
  EXPECT_EQ(arena.textOf(*lenCalleeTy), "Opt<Int>");

  const auto snHas =
      h.checkExpr("m?.has(\"k\")", {{"m", "Opt<Map<Str, Int>>"}});
  EXPECT_TRUE(snHas.ok) << snHas.error;
  EXPECT_EQ(snHas.resultType, "Opt<Bool>");

  const auto snContains =
      h.checkExpr("m?.contains(\"k\")", {{"m", "Opt<Map<Str, Int>>"}});
  EXPECT_TRUE(snContains.ok) << snContains.error;
  EXPECT_EQ(snContains.resultType, "Opt<Bool>");

  const auto snKeys = h.checkExpr("m?.keys()", {{"m", "Opt<Map<Str, Int>>"}});
  EXPECT_TRUE(snKeys.ok) << snKeys.error;
  EXPECT_EQ(snKeys.resultType, "Opt<List<Str>>");

  const auto snUnwrap = h.checkExpr("o?.unwrap()", {{"o", "Opt<Opt<Int>>"}});
  EXPECT_TRUE(snUnwrap.ok) << snUnwrap.error;
  EXPECT_EQ(snUnwrap.resultType, "Opt<Int>");

  // Mismatched key type, wrong arity, and unknown method are refused
  h.expectRefused("m?.get(123)", {{"m", "Opt<Map<Str, Int>>"}});
  h.expectRefused("m?.len(1)", {{"m", "Opt<Map<Str, Int>>"}});
  h.expectRefused("m?.missing()", {{"m", "Opt<Map<Str, Int>>"}});
}

TEST(VAgentInlangCheckerTest, CalleeAndPatternNodesCarryTypeAnnotations) {
  CheckerHarness h;
  auto &arena      = h.arena;
  const auto &dims = h.core.dims();

  // 1. Pattern nodes in match arms (pattern.ctor, ident ?v, lit.unit none,
  //    pattern.wildcard _) all carry +d.values annotations.
  CellRef matchRoot = noCell;
  const auto mRes   = h.checkExpr(R"(
    match x with {
      Some(?v) where v > 0 => v + 1
      none => 0
      _ => -1
    }
  )",
                                  {{"x", "Opt<Int>"}}, true, &matchRoot);
  ASSERT_TRUE(mRes.ok) << mRes.error;
  EXPECT_EQ(mRes.resultType, "Int");

  const auto target = arena.linked(matchRoot, dims.grab, Posward);
  ASSERT_TRUE(target.has_value());
  const auto arm1 = arena.linked(*target, dims.step, Posward);
  ASSERT_TRUE(arm1.has_value());
  const auto pat1 = arena.linked(*arm1, dims.grab, Posward);
  ASSERT_TRUE(pat1.has_value());
  EXPECT_EQ(arena.textOf(*pat1), "pattern.ctor");
  const auto pat1Ty = arena.linked(*pat1, dims.values, Posward);
  ASSERT_TRUE(pat1Ty.has_value());
  EXPECT_EQ(arena.textOf(*pat1Ty), "Opt<Int>");

  const auto pat1Inner = arena.linked(*pat1, dims.grab, Posward);
  ASSERT_TRUE(pat1Inner.has_value());
  EXPECT_EQ(arena.textOf(*pat1Inner), "ident");
  const auto pat1InnerTy = arena.linked(*pat1Inner, dims.values, Posward);
  ASSERT_TRUE(pat1InnerTy.has_value());
  EXPECT_EQ(arena.textOf(*pat1InnerTy), "Int");

  const auto arm2 = arena.linked(*arm1, dims.step, Posward);
  ASSERT_TRUE(arm2.has_value());
  const auto pat2 = arena.linked(*arm2, dims.grab, Posward);
  ASSERT_TRUE(pat2.has_value());
  const auto pat2Ty = arena.linked(*pat2, dims.values, Posward);
  ASSERT_TRUE(pat2Ty.has_value());
  EXPECT_EQ(arena.textOf(*pat2Ty), "Opt<Int>");

  const auto arm3 = arena.linked(*arm2, dims.step, Posward);
  ASSERT_TRUE(arm3.has_value());
  const auto pat3 = arena.linked(*arm3, dims.grab, Posward);
  ASSERT_TRUE(pat3.has_value());
  EXPECT_EQ(arena.textOf(*pat3), "pattern.wildcard");
  const auto pat3Ty = arena.linked(*pat3, dims.values, Posward);
  ASSERT_TRUE(pat3Ty.has_value());
  EXPECT_EQ(arena.textOf(*pat3Ty), "Opt<Int>");

  // 2. Callee ident and field nodes carry +d.values annotations across
  //    unqualified, qualified, and method calls.
  CellRef callUnqRoot = noCell;
  const auto unqRes =
      h.checkExpr("str_len(s)", {{"s", "Str"}}, true, &callUnqRoot);
  ASSERT_TRUE(unqRes.ok) << unqRes.error;
  const auto unqCallee = arena.linked(callUnqRoot, dims.grab, Posward);
  ASSERT_TRUE(unqCallee.has_value());
  const auto unqCalleeTy = arena.linked(*unqCallee, dims.values, Posward);
  ASSERT_TRUE(unqCalleeTy.has_value());
  EXPECT_EQ(arena.textOf(*unqCalleeTy), "Int");

  CellRef callQualRoot = noCell;
  const auto qualRes =
      h.checkExpr("zz.text_of(c)", {{"c", "Cell"}}, true, &callQualRoot);
  ASSERT_TRUE(qualRes.ok) << qualRes.error;
  const auto qualCallee = arena.linked(callQualRoot, dims.grab, Posward);
  ASSERT_TRUE(qualCallee.has_value());
  const auto qualCalleeTy = arena.linked(*qualCallee, dims.values, Posward);
  ASSERT_TRUE(qualCalleeTy.has_value());
  EXPECT_EQ(arena.textOf(*qualCalleeTy), "Str");
  const auto qualBase = arena.linked(*qualCallee, dims.grab, Posward);
  ASSERT_TRUE(qualBase.has_value());
  const auto qualBaseTy = arena.linked(*qualBase, dims.values, Posward);
  ASSERT_TRUE(qualBaseTy.has_value());
  EXPECT_EQ(arena.textOf(*qualBaseTy), "Module");

  CellRef callMethRoot = noCell;
  const auto methRes   = h.checkExpr("m.get(\"k\")", {{"m", "Map<Str, Int>"}},
                                     true, &callMethRoot);
  ASSERT_TRUE(methRes.ok) << methRes.error;
  const auto methCallee = arena.linked(callMethRoot, dims.grab, Posward);
  ASSERT_TRUE(methCallee.has_value());
  const auto methCalleeTy = arena.linked(*methCallee, dims.values, Posward);
  ASSERT_TRUE(methCalleeTy.has_value());
  EXPECT_EQ(arena.textOf(*methCalleeTy), "Opt<Int>");
}

} // namespace
