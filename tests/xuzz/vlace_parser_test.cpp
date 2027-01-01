/**
 * @file vlace_parser_test.cpp
 * @brief Stage 2 unit tests for the vlace parser + AST.
 */
#include <gtest/gtest.h>

#include <string>
#include <variant>

#include "common/xanadu/vlace/parser.hpp"

namespace {

using namespace xanadu::vlace;

// Parse a single expression or fail the test.
Expr parseExpr(std::string_view src) {
  Parser p(src);
  auto r = p.parseExpressionOnly();
  EXPECT_TRUE(r.has_value()) << (r ? "" : r.error().detail);
  return r ? std::move(*r) : nullptr;
}

Program parseProg(std::string_view src) {
  Parser p(src);
  auto r = p.parseProgram();
  EXPECT_TRUE(r.has_value()) << (r ? "" : r.error().detail);
  return r ? std::move(*r) : Program{};
}

TEST(VlaceParserTest, IntegerLiteral) {
  auto e = parseExpr("42");
  ASSERT_TRUE(e);
  ASSERT_TRUE(std::holds_alternative<ELiteral>(e->node));
  EXPECT_EQ(std::get<ELiteral>(e->node).lit.intValue, 42);
}

TEST(VlaceParserTest, ArithmeticPrecedence) {
  // 1 + 2 * 3  parses as  1 + (2 * 3)
  auto e = parseExpr("1 + 2 * 3");
  ASSERT_TRUE(e);
  ASSERT_TRUE(std::holds_alternative<EBinOp>(e->node));
  const auto &top = std::get<EBinOp>(e->node);
  EXPECT_EQ(top.op, "+");
  ASSERT_TRUE(std::holds_alternative<EBinOp>(top.rhs->node));
  EXPECT_EQ(std::get<EBinOp>(top.rhs->node).op, "*");
  // left is the literal 1
  ASSERT_TRUE(std::holds_alternative<ELiteral>(top.lhs->node));
}

TEST(VlaceParserTest, LeftAssocSubtraction) {
  // 10 - 2 - 3  parses as  (10 - 2) - 3
  auto e = parseExpr("10 - 2 - 3");
  ASSERT_TRUE(e);
  ASSERT_TRUE(std::holds_alternative<EBinOp>(e->node));
  const auto &top = std::get<EBinOp>(e->node);
  EXPECT_EQ(top.op, "-");
  ASSERT_TRUE(std::holds_alternative<EBinOp>(top.lhs->node)); // left-nested
  ASSERT_TRUE(std::holds_alternative<ELiteral>(top.rhs->node));
}

TEST(VlaceParserTest, LooserOperatorAfterAComparisonIsKept) {
  // 1 > 2 || 3 < 4  parses as  (1 > 2) || (3 < 4); the tail was once dropped.
  auto e = parseExpr("1 > 2 || 3 < 4");
  ASSERT_TRUE(e);
  ASSERT_TRUE(std::holds_alternative<EBinOp>(e->node));
  const auto &top = std::get<EBinOp>(e->node);
  EXPECT_EQ(top.op, "||");
  ASSERT_TRUE(std::holds_alternative<EBinOp>(top.lhs->node));
  EXPECT_EQ(std::get<EBinOp>(top.lhs->node).op, ">");
  ASSERT_TRUE(std::holds_alternative<EBinOp>(top.rhs->node));
  EXPECT_EQ(std::get<EBinOp>(top.rhs->node).op, "<");
}

TEST(VlaceParserTest, ComparisonOperandMayHoldTighterOperators) {
  // 1 + 2 == 3 * 1 && 4 < 5  parses as  ((1 + 2) == (3 * 1)) && (4 < 5)
  auto e = parseExpr("1 + 2 == 3 * 1 && 4 < 5");
  ASSERT_TRUE(e);
  const auto &top = std::get<EBinOp>(e->node);
  EXPECT_EQ(top.op, "&&");
  const auto &eq = std::get<EBinOp>(top.lhs->node);
  EXPECT_EQ(eq.op, "==");
  EXPECT_EQ(std::get<EBinOp>(eq.lhs->node).op, "+");
  EXPECT_EQ(std::get<EBinOp>(eq.rhs->node).op, "*");
}

TEST(VlaceParserTest, ChainedNonAssociativeOperatorsAreRefused) {
  for (const std::string_view src :
       {"1 < 2 < 3", "1 == 2 /= 3", "1 < 2 + 0 < 3"}) {
    Parser p(src);
    const auto r = p.parseExpressionOnly();
    ASSERT_FALSE(r.has_value()) << src;
    EXPECT_EQ(r.error().code, CompileError::UnexpectedToken) << src;
    EXPECT_NE(r.error().detail.find("non-associative"), std::string::npos)
        << src;
  }
  // Parentheses choose the grouping.
  EXPECT_TRUE(parseExpr("(1 < 2) == (2 < 3)"));
}

TEST(VlaceParserTest, RightAssocCons) {
  // 1 : 2 : [] parses as 1 : (2 : [])
  auto e = parseExpr("1 : 2 : []");
  ASSERT_TRUE(e);
  ASSERT_TRUE(std::holds_alternative<EBinOp>(e->node));
  const auto &top = std::get<EBinOp>(e->node);
  EXPECT_EQ(top.op, ":");
  ASSERT_TRUE(std::holds_alternative<EBinOp>(top.rhs->node)); // right-nested
}

TEST(VlaceParserTest, ApplicationBindsTighterThanOperators) {
  // f x + g y  parses as  (f x) + (g y)
  auto e = parseExpr("f x + g y");
  ASSERT_TRUE(e);
  ASSERT_TRUE(std::holds_alternative<EBinOp>(e->node));
  const auto &top = std::get<EBinOp>(e->node);
  EXPECT_EQ(top.op, "+");
  EXPECT_TRUE(std::holds_alternative<EApp>(top.lhs->node));
  EXPECT_TRUE(std::holds_alternative<EApp>(top.rhs->node));
}

TEST(VlaceParserTest, Application) {
  // f a b  parses as  (f a) b
  auto e = parseExpr("f a b");
  ASSERT_TRUE(e);
  ASSERT_TRUE(std::holds_alternative<EApp>(e->node));
  const auto &outer = std::get<EApp>(e->node);
  EXPECT_TRUE(std::holds_alternative<EApp>(outer.fn->node)); // (f a)
}

TEST(VlaceParserTest, LetExpression) {
  auto e = parseExpr("let x = 1 in x + 2");
  ASSERT_TRUE(e);
  ASSERT_TRUE(std::holds_alternative<ELet>(e->node));
  const auto &lt = std::get<ELet>(e->node);
  EXPECT_FALSE(lt.recursive);
  ASSERT_EQ(lt.bindings.size(), 1u);
  ASSERT_TRUE(std::holds_alternative<PVar>(lt.bindings[0].pattern->node));
  EXPECT_EQ(std::get<PVar>(lt.bindings[0].pattern->node).name, "x");
}

TEST(VlaceParserTest, LetrecExpression) {
  auto e = parseExpr("letrec f = fn n => f n in f 0");
  ASSERT_TRUE(e);
  ASSERT_TRUE(std::holds_alternative<ELet>(e->node));
  EXPECT_TRUE(std::get<ELet>(e->node).recursive);
}

TEST(VlaceParserTest, IfExpression) {
  auto e = parseExpr("if x then 1 else 2");
  ASSERT_TRUE(e);
  EXPECT_TRUE(std::holds_alternative<EIf>(e->node));
}

TEST(VlaceParserTest, LambdaExpression) {
  auto e = parseExpr("fn x y => x + y");
  ASSERT_TRUE(e);
  ASSERT_TRUE(std::holds_alternative<ELambda>(e->node));
  EXPECT_EQ(std::get<ELambda>(e->node).params.size(), 2u);
}

TEST(VlaceParserTest, CaseExpression) {
  auto e = parseExpr("case xs of [] => 0 ; (h : t) => 1");
  ASSERT_TRUE(e);
  ASSERT_TRUE(std::holds_alternative<ECase>(e->node));
  const auto &c = std::get<ECase>(e->node);
  ASSERT_EQ(c.alts.size(), 2u);
  // first alt pattern is Nil constructor
  ASSERT_TRUE(std::holds_alternative<PConstructor>(c.alts[0].pattern->node));
  EXPECT_EQ(std::get<PConstructor>(c.alts[0].pattern->node).ctor, "Nil");
  // second alt pattern is Cons (from h : t)
  ASSERT_TRUE(std::holds_alternative<PConstructor>(c.alts[1].pattern->node));
  EXPECT_EQ(std::get<PConstructor>(c.alts[1].pattern->node).ctor, "Cons");
}

TEST(VlaceParserTest, CaseGuard) {
  auto e = parseExpr("case x of n if n > 0 => 1 ; _ => 0");
  ASSERT_TRUE(e);
  const auto &c = std::get<ECase>(e->node);
  ASSERT_EQ(c.alts.size(), 2u);
  EXPECT_TRUE(c.alts[0].guard.has_value());
  EXPECT_FALSE(c.alts[1].guard.has_value());
}

TEST(VlaceParserTest, ListSugar) {
  // [1, 2, 3] => 1 : 2 : 3 : []
  auto e = parseExpr("[1, 2, 3]");
  ASSERT_TRUE(e);
  ASSERT_TRUE(std::holds_alternative<EBinOp>(e->node));
  EXPECT_EQ(std::get<EBinOp>(e->node).op, ":");
}

TEST(VlaceParserTest, Tuple) {
  auto e = parseExpr("(1, 2, 3)");
  ASSERT_TRUE(e);
  ASSERT_TRUE(std::holds_alternative<ETuple>(e->node));
  EXPECT_EQ(std::get<ETuple>(e->node).elems.size(), 3u);
}

TEST(VlaceParserTest, GroupingVsTuple) {
  auto g = parseExpr("(1 + 2)");
  ASSERT_TRUE(g);
  EXPECT_TRUE(std::holds_alternative<EBinOp>(g->node)); // grouping, not tuple
}

TEST(VlaceParserTest, DataDeclaration) {
  auto prog = parseProg("data Tree a = Leaf a | Node (Tree a) (Tree a) ; Leaf");
  ASSERT_EQ(prog.decls.size(), 1u);
  ASSERT_TRUE(std::holds_alternative<DataDecl>(prog.decls[0]));
  const auto &dd = std::get<DataDecl>(prog.decls[0]);
  EXPECT_EQ(dd.name, "Tree");
  EXPECT_EQ(dd.params.size(), 1u);
  ASSERT_EQ(dd.ctors.size(), 2u);
  EXPECT_EQ(dd.ctors[0].name, "Leaf");
  EXPECT_EQ(dd.ctors[1].name, "Node");
  EXPECT_EQ(dd.ctors[1].argTypes.size(), 2u);
}

TEST(VlaceParserTest, ValueDeclarationWithParams) {
  auto prog = parseProg("square x = x * x ; square 5");
  ASSERT_EQ(prog.decls.size(), 1u);
  ASSERT_TRUE(std::holds_alternative<ValueDecl>(prog.decls[0]));
  const auto &vd = std::get<ValueDecl>(prog.decls[0]);
  EXPECT_EQ(vd.name, "square");
  EXPECT_EQ(vd.params.size(), 1u);
  ASSERT_TRUE(prog.result.has_value());
}

TEST(VlaceParserTest, OperatorAsFunction) {
  auto e = parseExpr("(+)");
  ASSERT_TRUE(e);
  ASSERT_TRUE(std::holds_alternative<EVar>(e->node));
  EXPECT_EQ(std::get<EVar>(e->node).name, "+");
}

TEST(VlaceParserTest, UnexpectedTokenError) {
  Parser p("let x =");
  auto r = p.parseExpressionOnly();
  ASSERT_FALSE(r.has_value());
  EXPECT_EQ(r.error().code, CompileError::UnexpectedToken);
}

TEST(VlaceParserTest, DollarLowestPrecedence) {
  // f $ x + 1  parses as  f (x + 1)  because $ is level 0
  auto e = parseExpr("f $ x + 1");
  ASSERT_TRUE(e);
  ASSERT_TRUE(std::holds_alternative<EBinOp>(e->node));
  const auto &top = std::get<EBinOp>(e->node);
  EXPECT_EQ(top.op, "$");
  EXPECT_TRUE(std::holds_alternative<EBinOp>(top.rhs->node)); // x + 1
}

// Text that no expression can go on with is refused, not dropped.
TEST(VlaceParserTest, NothingMayFollowTheProgramsExpression) {
  for (const std::string_view source :
       {"7 ) 3", "7 ; 3", "1 <+> 2", "f x = x ; f 1 ] 2", "1 ? 2"}) {
    const auto program = Parser(source).parseProgram();
    ASSERT_FALSE(program.has_value()) << source;
    EXPECT_NE(program.error().detail.find("after the program's expression"),
              std::string::npos)
        << source << ": " << program.error().detail;
    EXPECT_FALSE(Parser(source).parseExpressionOnly().has_value()) << source;
  }
  EXPECT_TRUE(Parser("f x = x ; f 1 ;").parseProgram().has_value());
  EXPECT_TRUE(Parser("7 ; -- a comment").parseProgram().has_value());
}

// a `f` b is f a b, binds tighter than the operators of the table and goes
// from left to right.
TEST(VlaceParserTest, AFunctionInBackticksIsAnOperator) {
  const auto argumentOf = [](const Expr &call) -> const Expr & {
    return std::get<EApp>(call->node).arg;
  };
  const auto functionOf = [](const Expr &call) -> const Expr & {
    return std::get<EApp>(call->node).fn;
  };
  auto e = parseExpr("a `f` b `M.g` c * 2");
  ASSERT_TRUE(e);
  ASSERT_TRUE(std::holds_alternative<EBinOp>(e->node));
  const Expr &outer = std::get<EBinOp>(e->node).lhs;
  ASSERT_TRUE(std::holds_alternative<EApp>(outer->node));
  EXPECT_EQ(std::get<EVar>(argumentOf(outer)->node).name, "c");
  EXPECT_EQ(std::get<EVar>(functionOf(functionOf(outer))->node).name, "M.g");
  const Expr &inner = argumentOf(functionOf(outer));
  ASSERT_TRUE(std::holds_alternative<EApp>(inner->node));
  EXPECT_EQ(std::get<EVar>(argumentOf(inner)->node).name, "b");
  EXPECT_EQ(std::get<EVar>(functionOf(functionOf(inner))->node).name, "f");

  for (const std::string_view source : {"1 `2` 3", "1 `f 2", "1 `f`"})
    EXPECT_FALSE(Parser(source).parseExpressionOnly().has_value()) << source;
}

// A guard may hold any expression: what is in it does not end the case.
TEST(VlaceParserTest, AGuardMayHoldALetAFunctionOrACase) {
  for (const std::string_view guard :
       {"(let x = 0 in True)", "let x = 0 in True", "(fn x => x) True",
        "(case n of 0 => True ; _ => False)", "f n"}) {
    const auto source =
        "case 0 of 1 => 2 ; n if " + std::string{guard} + " => 3 ; _ => 4";
    for (const auto &written : {source, "(" + source + ")"}) {
      auto e = parseExpr(written);
      ASSERT_TRUE(e) << written;
      ASSERT_TRUE(std::holds_alternative<ECase>(e->node)) << written;
      EXPECT_EQ(std::get<ECase>(e->node).alts.size(), 3U) << written;
    }
  }
  // What follows the case is still what follows it.
  const auto program =
      parseProg("f n = case n of 0 => 1 ; _ => 2 ; if True then f 0 else 3");
  EXPECT_EQ(program.decls.size(), 1U);
  EXPECT_TRUE(program.result.has_value());
  // A definition that is an `if` has one behind what may be a pattern.
  EXPECT_EQ(parseProg("f n = case n of 0 => 1 ; _ => 2 ; "
                      "x = if True then f 0 else 3 ; x")
                .decls.size(),
            2U);
}

// One let or letrec binds a name once; a let inside may bind it again.
TEST(VlaceParserTest, ALetBindsANameOnce) {
  for (const auto *const source :
       {"let x = 1 ; x = 2 in x", "letrec x = 1 ; y = 2 ; x = 3 in x",
        "let (a, b) = (1, 2) ; b = 3 in b"}) {
    const auto twice = Parser(source).parseExpressionOnly();
    ASSERT_FALSE(twice.has_value()) << source;
    EXPECT_EQ(twice.error().code, CompileError::DuplicateDefinition) << source;
  }
  for (const auto *const source :
       {"let x = 1 in let x = 2 in x", "let _ = 1 ; _ = 2 in 3",
        "let x = (let y = 1 in y) ; y = 2 in x + y"})
    EXPECT_TRUE(Parser(source).parseExpressionOnly().has_value()) << source;
}

// A function is not written in clauses: the second would hide the first.
TEST(VlaceParserTest, ANameIsDefinedOnce) {
  const auto twice =
      Parser("f 0 = 1 ;\nf n = n * f (n - 1) ;\nf 3").parseProgram();
  ASSERT_FALSE(twice.has_value());
  EXPECT_EQ(twice.error().code, CompileError::DuplicateDefinition);
  EXPECT_EQ(twice.error().loc.line, 2U);
  EXPECT_NE(twice.error().detail.find("'f' is defined twice"),
            std::string::npos);
  // A name bound inside is another name.
  EXPECT_TRUE(Parser("f x = x ; g f = f 1 ; g f").parseProgram().has_value());
}

} // namespace
