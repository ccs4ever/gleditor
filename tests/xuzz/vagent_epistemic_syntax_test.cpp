/**
 * @file vagent_epistemic_syntax_test.cpp
 * @brief P19 I4-5: query syntax (`believes [Modifier] ... [with uncertainty:
 * ?v]`, `for believes [Modifier] ...`) and static checks
 *        (`UnsupportedRiskModel`, `EpistemicInReadOnly`, `ImpureRankedBody`,
 *        `Variance`, and `CompileError::Unsupported` stub).
 */
#include <gtest/gtest.h>

#include <algorithm>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "common/xanadu/vagent/runtime/ast.hpp"
#include "common/xanadu/vagent/runtime/checker.hpp"
#include "common/xanadu/vagent/runtime/compiler.hpp"
#include "common/xanadu/vagent/runtime/epistemic_policy.hpp"
#include "common/xanadu/vagent/runtime/parser.hpp"
#include "common/xanadu/vagent/runtime/program.hpp"

namespace xanadu::vagent::runtime {
namespace {

constexpr std::string_view kDiscreteDecls = R"vagent(
predicate door(key id: Str, open: Bool)
  arbitrated by truest(model: "beta_reputation", min_confidence: 0.5,
    prior_alpha: 1, prior_beta: 1, clock: "wall", max_age: 5s)
predicate alerts(key id: Str, level: Int)
  arbitrated by ranked(model: "beta_reputation", min_confidence: 0.5,
    prior_alpha: 1, prior_beta: 1, clock: "wall", max_age: 5s)
predicate door_untested(key id: Str, open: Bool)
  arbitrated by truest(model: "beta_reputation", min_confidence: 0.5,
    prior_alpha: 1, prior_beta: 1, clock: "wall", max_age: 5s,
    allow_untested: true)
)vagent";

constexpr std::string_view kContinuousDecls = R"vagent(
predicate at(key who: Str, x: Float)
  arbitrated by truest(model: "beta_reputation", min_confidence: 0.7,
    prior_alpha: 1, prior_beta: 1, clock: "wall", max_age: 5s,
    cluster_tolerance: 0.25, frame: "map_enu", units: "metres",
    min_variance: 0.001, max_variance: 100.0)
predicate at_untested(key who: Str, x: Float)
  arbitrated by truest(model: "beta_reputation", min_confidence: 0.7,
    prior_alpha: 1, prior_beta: 1, clock: "wall", max_age: 5s,
    allow_untested: true, cluster_tolerance: 0.25, frame: "map_enu",
    units: "metres", min_variance: 0.001, max_variance: 100.0)
)vagent";

std::expected<CheckedUnit, std::vector<CheckError>>
checkSource(std::string_view source) {
  auto parsed = parseUnit(source);
  if (!parsed) {
    ADD_FAILURE() << formatParseError(parsed.error());
    return std::unexpected(std::vector<CheckError>{});
  }
  return check(*parsed);
}

bool hasError(const std::expected<CheckedUnit, std::vector<CheckError>> &res,
              CheckErrorCode code) {
  if (res) return false;
  return std::ranges::any_of(
      res.error(), [code](const CheckError &e) { return e.code == code; });
}

std::string withHandler(std::string_view decls, std::string_view body) {
  return std::string(decls) + "\nevent Go { }\nagent A {\n  on Go {\n    " +
         std::string(body) + "\n  }\n}\n";
}

TEST(VagentEpistemicSyntax, ParsesModifiersFromAndUncertainty) {
  {
    auto expr = parseExpression("believes truest door(\"a\", ?o)");
    ASSERT_TRUE(expr) << formatParseError(expr.error());
    const auto *b = std::get_if<EBelieves>(&(*expr)->node);
    ASSERT_NE(b, nullptr);
    EXPECT_EQ(b->modifier, QueryModifier::Truest);
    EXPECT_EQ(b->term.name, "door");
    EXPECT_EQ(b->from, nullptr);
    EXPECT_FALSE(b->uncertaintyVar.has_value());
  }
  {
    auto expr =
        parseExpression("believes ranked alerts(\"a\", ?lvl) from self");
    ASSERT_TRUE(expr) << formatParseError(expr.error());
    const auto *b = std::get_if<EBelieves>(&(*expr)->node);
    ASSERT_NE(b, nullptr);
    EXPECT_EQ(b->modifier, QueryModifier::Ranked);
    EXPECT_EQ(b->term.name, "alerts");
    EXPECT_NE(b->from, nullptr);
    EXPECT_FALSE(b->uncertaintyVar.has_value());
  }
  {
    auto expr = parseExpression(
        "believes consensus at(\"a\", ?x) from \"s1\" with uncertainty: ?v");
    ASSERT_TRUE(expr) << formatParseError(expr.error());
    const auto *b = std::get_if<EBelieves>(&(*expr)->node);
    ASSERT_NE(b, nullptr);
    EXPECT_EQ(b->modifier, QueryModifier::Consensus);
    EXPECT_EQ(b->term.name, "at");
    EXPECT_NE(b->from, nullptr);
    ASSERT_TRUE(b->uncertaintyVar.has_value());
    EXPECT_EQ(*b->uncertaintyVar, "v");
  }
  {
    auto expr = parseExpression(
        "for believes ranked alerts(\"a\", ?lvl) from self do ()");
    ASSERT_TRUE(expr) << formatParseError(expr.error());
    const auto *f = std::get_if<EFor>(&(*expr)->node);
    ASSERT_NE(f, nullptr);
    EXPECT_EQ(f->believesModifier, QueryModifier::Ranked);
    ASSERT_TRUE(f->believesTerm.has_value());
    EXPECT_EQ(f->believesTerm->name, "alerts");
    EXPECT_NE(f->believesFrom, nullptr);
  }
}

TEST(VagentEpistemicSyntax, ContextualModifiersPreservePredicateAndVarNames) {
  {
    auto expr = parseExpression("believes truest(?x)");
    ASSERT_TRUE(expr) << formatParseError(expr.error());
    const auto *b = std::get_if<EBelieves>(&(*expr)->node);
    ASSERT_NE(b, nullptr);
    EXPECT_FALSE(b->modifier.has_value());
    EXPECT_EQ(b->term.name, "truest");
  }
  {
    auto expr = parseExpression("believes truest truest(?x)");
    ASSERT_TRUE(expr) << formatParseError(expr.error());
    const auto *b = std::get_if<EBelieves>(&(*expr)->node);
    ASSERT_NE(b, nullptr);
    EXPECT_EQ(b->modifier, QueryModifier::Truest);
    EXPECT_EQ(b->term.name, "truest");
  }
  {
    auto expr = parseExpression("for believes consensus(?x) do ()");
    ASSERT_TRUE(expr) << formatParseError(expr.error());
    const auto *f = std::get_if<EFor>(&(*expr)->node);
    ASSERT_NE(f, nullptr);
    EXPECT_FALSE(f->believesModifier.has_value());
    ASSERT_TRUE(f->believesTerm.has_value());
    EXPECT_EQ(f->believesTerm->name, "consensus");
  }
  constexpr std::string_view source = R"vagent(
predicate truest(id: Str)
predicate ranked(id: Str)
predicate consensus(id: Str)
event Go { }
agent A {
  var with: Int := 1
  var uncertainty: Int := 2
  on Go {
    let truest := with + uncertainty
    if believes truest("a") & believes ranked("b") & believes consensus("c") then ()
    for believes truest(?id) do { let x := truest }
  }
}
)vagent";
  EXPECT_TRUE(checkSource(source));
}

TEST(VagentEpistemicSyntax, UnarbitratedModifierOrUncertaintyIsInvalidPolicy) {
  const std::string decls = "predicate plain(x: Float)\n";
  EXPECT_TRUE(hasError(
      checkSource(withHandler(decls, "if believes truest plain(?x) then ()")),
      CheckErrorCode::InvalidEpistemicPolicy));
  EXPECT_TRUE(hasError(
      checkSource(withHandler(
          decls, "if believes plain(?x) with uncertainty: ?v then ()")),
      CheckErrorCode::InvalidEpistemicPolicy));
  EXPECT_TRUE(hasError(
      checkSource(withHandler(decls, "for believes ranked plain(?x) do ()")),
      CheckErrorCode::InvalidEpistemicPolicy));
}

TEST(VagentEpistemicSyntax, UnsupportedRiskModelOnLcbWithOnlineSgd) {
  constexpr std::string_view source = R"vagent(
predicate p(key k: Str, v: Bool)
  arbitrated by truest(model: "online_sgd", risk: "lcb", min_confidence: 0.5,
    prior_alpha: 1, prior_beta: 1, clock: "wall", max_age: 5s)
agent A { var n: Int := 0 }
)vagent";
  const auto res                    = checkSource(source);
  EXPECT_TRUE(hasError(res, CheckErrorCode::UnsupportedRiskModel));
}

TEST(VagentEpistemicSyntax, OverrideAndUncertaintyValidation) {
  // Valid overrides + `from` + `with uncertainty`.
  EXPECT_TRUE(checkSource(
      withHandler(kDiscreteDecls,
                  "if believes ranked door(\"a\", ?o) from \"src1\" then ()")));
  EXPECT_TRUE(checkSource(withHandler(
      kContinuousDecls,
      "if believes consensus at(\"a\", ?x) with uncertainty: ?v then ()")));

  // `consensus` override on discrete predicate is refused.
  EXPECT_TRUE(hasError(
      checkSource(withHandler(kDiscreteDecls,
                              "if believes consensus door(\"a\", ?o) then ()")),
      CheckErrorCode::InvalidEpistemicPolicy));

  // `consensus` override when `allow_untested: true` is refused.
  EXPECT_TRUE(
      hasError(checkSource(withHandler(
                   kContinuousDecls,
                   "if believes consensus at_untested(\"a\", ?x) then ()")),
               CheckErrorCode::InvalidEpistemicPolicy));

  // `with uncertainty` on `truest` or `ranked` is refused with TypeMismatch.
  EXPECT_TRUE(
      hasError(checkSource(withHandler(
                   kContinuousDecls,
                   "if believes at(\"a\", ?x) with uncertainty: ?v then ()")),
               CheckErrorCode::TypeMismatch));
  EXPECT_TRUE(hasError(
      checkSource(withHandler(
          kContinuousDecls,
          "if believes ranked at(\"a\", ?x) with uncertainty: ?v then ()")),
      CheckErrorCode::TypeMismatch));
}

TEST(VagentEpistemicSyntax, VarianceIsNotInterchangeableWithFloat) {
  const auto checkWithVar = [](std::string_view use) {
    return checkSource(withHandler(
        kContinuousDecls,
        "if believes consensus at(\"a\", ?x) with uncertainty: ?v then { " +
            std::string(use) + " }"));
  };
  EXPECT_TRUE(checkWithVar("let ok: Variance := v"));
  EXPECT_TRUE(hasError(checkWithVar("let f: Float := v"),
                       CheckErrorCode::TypeMismatch));
  EXPECT_TRUE(hasError(checkWithVar("let bad: Variance := 1.0"),
                       CheckErrorCode::TypeMismatch));
  EXPECT_TRUE(
      hasError(checkWithVar("let s := v + 1.0"), CheckErrorCode::TypeMismatch));
  EXPECT_TRUE(
      hasError(checkWithVar("let s := v + v"), CheckErrorCode::TypeMismatch));
  EXPECT_TRUE(
      hasError(checkWithVar("let s := -v"), CheckErrorCode::TypeMismatch));
  EXPECT_TRUE(hasError(checkWithVar("if v < 1.0 then ()"),
                       CheckErrorCode::TypeMismatch));
  EXPECT_TRUE(
      hasError(checkWithVar("if v < v then ()"), CheckErrorCode::TypeMismatch));
  EXPECT_TRUE(hasError(checkWithVar("if v == 1.0 then ()"),
                       CheckErrorCode::TypeMismatch));
}

TEST(VagentEpistemicSyntax, VarianceParameterPassingToDef) {
  const auto checkDefCall = [](std::string_view callExpr) {
    return checkSource(std::string(kContinuousDecls) + R"vagent(
event Go { }
agent A {
  def take_var(u: Variance): Variance { u }
  def take_float(f: Float): Float { f }
  on Go {
    if believes consensus at("a", ?x) with uncertainty: ?v then {
      )vagent" + std::string(callExpr) +
                       R"vagent(
    }
  }
}
)vagent");
  };
  EXPECT_TRUE(checkDefCall("let kept: Variance := take_var(v)"));
  EXPECT_TRUE(hasError(checkDefCall("let bad_f := take_float(v)"),
                       CheckErrorCode::TypeMismatch));
  EXPECT_TRUE(hasError(checkDefCall("let bad_v := take_var(1.0)"),
                       CheckErrorCode::TypeMismatch));
}

TEST(VagentEpistemicSyntax, EpistemicInReadOnlyButAllowedInStrictCondition) {
  const std::string base = std::string(kDiscreteDecls) + R"vagent(
predicate plain(id: Str)
question q(): Bool
event Go { }
)vagent";
  // Allowed in handler strict `if` condition.
  EXPECT_TRUE(checkSource(
      base +
      "\nagent A {\n  on Go { if believes door(\"a\", ?o) then () }\n}\n"));
  // Allowed for plain predicate in `answer`.
  EXPECT_TRUE(checkSource(
      base +
      "\nagent A {\n  answer q(): Bool { believes plain(\"a\")\n true }\n}\n"));
  // Direct arbitrated query in `answer` -> EpistemicInReadOnly.
  EXPECT_TRUE(hasError(
      checkSource(base + "\nagent A {\n  answer q(): Bool { if believes "
                         "door(\"a\", ?o) then true else false }\n}\n"),
      CheckErrorCode::EpistemicInReadOnly));
  EXPECT_TRUE(hasError(
      checkSource(base + "\nagent A {\n  answer q(): Bool { for believes "
                         "ranked alerts(\"a\", ?l) do ()\n true }\n}\n"),
      CheckErrorCode::EpistemicInReadOnly));
  // Transitive `def` calling arbitrated query from `answer` ->
  // EpistemicInReadOnly.
  EXPECT_TRUE(hasError(checkSource(base + R"vagent(
agent A {
  def read_door(): Bool {
    if believes truest door("a", ?o) then o else false
  }
  answer q(): Bool { read_door() }
}
)vagent"),
                       CheckErrorCode::EpistemicInReadOnly));
}

TEST(VagentEpistemicSyntax, ImpureRankedBodyRules) {
  const std::string base = std::string(kDiscreteDecls) + R"vagent(
predicate plain(id: Str)
event Go { }
capacity Cap { effect def ping() within 1s }
goal G() perform
question q(): Int
agent Worker { }
)vagent";
  const auto checkBody   = [&](std::string_view loopStmt) {
    return checkSource(base + "\nagent A {\n  var count: Int := 0\n" +
                         "  def impure_leaf(): () { count := count + 1 }\n" +
                         "  def impure_mid(): () { impure_leaf() }\n" +
                         "  def pure_leaf(x: Int): Int { let tmp := x\n tmp <- "
                           "tmp + 1\n tmp }\n" +
                         "  on Go {\n    let outside := 0\n    " +
                         std::string(loopStmt) + "\n  }\n}\n");
  };

  // Pure local operations (both `:=` and `<-` on locals) and pure `def` calls
  // succeed.
  EXPECT_TRUE(checkBody(
      "for believes alerts(\"a\", ?l) do { let local := pure_leaf(l)\n"
      " local := local + 1\n local <- local + 1 }"));
  EXPECT_TRUE(
      checkBody("for believes ranked door(\"a\", ?o) do { let local := 0\n"
                " local := local + 1\n local <- local + 1 }"));
  // Override from `ranked` to `truest` does not trigger ranked-body purity.
  EXPECT_TRUE(checkBody(
      "for believes truest alerts(\"a\", ?l) do { count := count + 1 }"));

  // Actions: emit, spawn, believe/forget/revise/assert/retract.
  EXPECT_TRUE(hasError(
      checkBody("for believes ranked door(\"a\", ?o) do { emit Go{} }"),
      CheckErrorCode::ImpureRankedBody));
  EXPECT_TRUE(hasError(
      checkBody(
          "for believes alerts(\"a\", ?l) do { spawn Worker() in inner }"),
      CheckErrorCode::ImpureRankedBody));
  EXPECT_TRUE(hasError(
      checkBody(
          "for believes ranked door(\"a\", ?o) do { believe plain(\"x\") }"),
      CheckErrorCode::ImpureRankedBody));
  EXPECT_TRUE(hasError(
      checkBody(
          "for believes ranked door(\"a\", ?o) do { forget plain(\"x\") }"),
      CheckErrorCode::ImpureRankedBody));
  EXPECT_TRUE(hasError(
      checkBody(
          "for believes ranked door(\"a\", ?o) do { revise plain(\"x\") }"),
      CheckErrorCode::ImpureRankedBody));
  EXPECT_TRUE(hasError(checkBody("for believes ranked door(\"a\", ?o) do { "
                                 "assert plain(\"x\") from self }"),
                       CheckErrorCode::ImpureRankedBody));
  EXPECT_TRUE(hasError(checkBody("for believes ranked door(\"a\", ?o) do { "
                                 "retract plain(\"x\") from self }"),
                       CheckErrorCode::ImpureRankedBody));

  // Field and non-local writes (irreversible and reversible).
  EXPECT_TRUE(hasError(
      checkBody("for believes alerts(\"a\", ?l) do { count := count + 1 }"),
      CheckErrorCode::ImpureRankedBody));
  EXPECT_TRUE(
      hasError(checkBody("for believes alerts(\"a\", ?l) do { count <- l }"),
               CheckErrorCode::ImpureRankedBody));
  EXPECT_TRUE(
      hasError(checkBody("for believes alerts(\"a\", ?l) do { outside := l }"),
               CheckErrorCode::ImpureRankedBody));
  EXPECT_TRUE(
      hasError(checkBody("for believes alerts(\"a\", ?l) do { outside <- l }"),
               CheckErrorCode::ImpureRankedBody));

  // Transitive impure `def` call.
  EXPECT_TRUE(
      hasError(checkBody("for believes alerts(\"a\", ?l) do { impure_mid() }"),
               CheckErrorCode::ImpureRankedBody));

  // Suspensions and effects inside a plan's `for believes ranked`.
  const std::string planSource = base + R"vagent(
agent A {
  uses Cap
  on Go { () }
  plan P for G {
    for believes ranked door("a", ?o) do { yield }
  }
}
)vagent";
  EXPECT_TRUE(
      hasError(checkSource(planSource), CheckErrorCode::ImpureRankedBody));

  const std::string effectSource = base + R"vagent(
agent A {
  uses Cap
  on Go {
    for believes ranked door("a", ?o) do { ping() }
  }
}
)vagent";
  EXPECT_TRUE(
      hasError(checkSource(effectSource), CheckErrorCode::ImpureRankedBody));
}

TEST(VagentEpistemicSyntax, CompilerReturnsUnsupportedUntilI46) {
  const std::string believesSrc =
      withHandler(kDiscreteDecls, "if believes truest door(\"a\", ?o) then ()");
  auto res1 = CompiledProgram::fromSource(believesSrc);
  ASSERT_FALSE(res1);
  EXPECT_NE(res1.error().find("Unsupported"), std::string::npos);

  const std::string forSrc = withHandler(
      kDiscreteDecls, "for believes ranked alerts(\"a\", ?l) do ()");
  auto res2 = CompiledProgram::fromSource(forSrc);
  ASSERT_FALSE(res2);
  EXPECT_NE(res2.error().find("Unsupported"), std::string::npos);
}

} // namespace
} // namespace xanadu::vagent::runtime
