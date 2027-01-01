/**
 * @file vlace_types_test.cpp
 * @brief Stage 5 tests for the vlace Hindley-Milner type checker (§5.5).
 */
#include <gtest/gtest.h>

#include <string>

#include "common/xanadu/vlace/parser.hpp"
#include "common/xanadu/vlace/types.hpp"

namespace {

using namespace xanadu::vlace;

// Type-check a program; return the inferred type string, or "ERR:<Code>".
std::string ty(std::string_view src) {
  Parser parser(src);
  auto prog = parser.parseProgram();
  if (!prog) return "ERR:parse:" + prog.error().detail;
  TypeChecker tc;
  auto r = tc.checkProgram(*prog);
  if (!r) return "ERR:" + std::string(compileErrorName(r.error().code));
  return *r;
}

// Just the error code (or "OK") for rejection tests.
std::string code(std::string_view src) {
  Parser parser(src);
  auto prog = parser.parseProgram();
  if (!prog) return "parse";
  TypeChecker tc;
  auto r = tc.checkProgram(*prog);
  return r ? "OK" : std::string(compileErrorName(r.error().code));
}

// -- Well-typed inference ----------------------------------------------------

TEST(VlaceTypesTest, IntLiteral) { EXPECT_EQ(ty("42"), "Int"); }
TEST(VlaceTypesTest, FloatLiteral) { EXPECT_EQ(ty("3.14"), "Float"); }
TEST(VlaceTypesTest, BoolLiteral) { EXPECT_EQ(ty("True"), "Bool"); }
TEST(VlaceTypesTest, StringLiteral) { EXPECT_EQ(ty("\"hi\""), "String"); }

TEST(VlaceTypesTest, Arithmetic) { EXPECT_EQ(ty("1 + 2 * 3"), "Int"); }
TEST(VlaceTypesTest, FloatArithmetic) { EXPECT_EQ(ty("1.0 + 2.0"), "Float"); }

TEST(VlaceTypesTest, Comparison) { EXPECT_EQ(ty("3 < 5"), "Bool"); }

TEST(VlaceTypesTest, IdentityFunction) { EXPECT_EQ(ty("fn x => x"), "a -> a"); }

TEST(VlaceTypesTest, ConstFunction) {
  // fn x y => x  :  a -> b -> a
  EXPECT_EQ(ty("fn x y => x"), "a -> b -> a");
}

TEST(VlaceTypesTest, Application) { EXPECT_EQ(ty("(fn x => x + 1) 5"), "Int"); }

TEST(VlaceTypesTest, IfExpression) {
  EXPECT_EQ(ty("if 3 < 5 then 1 else 2"), "Int");
}

TEST(VlaceTypesTest, ListType) { EXPECT_EQ(ty("[1, 2, 3]"), "[Int]"); }

TEST(VlaceTypesTest, ConsType) { EXPECT_EQ(ty("1 : []"), "[Int]"); }

TEST(VlaceTypesTest, LetBinding) { EXPECT_EQ(ty("let x = 5 in x + 1"), "Int"); }

TEST(VlaceTypesTest, LetGeneralizationUsedAtTwoTypes) {
  // id is generalized, so it can be used at Int and at Bool in one program.
  const char *src = "let id = fn x => x in if id True then id 1 else id 2";
  EXPECT_EQ(ty(src), "Int");
}

TEST(VlaceTypesTest, RecursiveFunctionType) {
  const char *src = "fact n = if n == 0 then 1 else n * fact (n - 1) ; fact";
  EXPECT_EQ(ty(src), "Int -> Int");
}

TEST(VlaceTypesTest, UserAdtConstructorType) {
  const char *src = "data Shape = Circle Int | Rect Int Int ; Circle";
  EXPECT_EQ(ty(src), "Int -> Shape");
}

TEST(VlaceTypesTest, MapType) {
  const char *src =
      "map f xs = case xs of [] => [] ; (h : t) => f h : map f t ; map";
  // map : (a -> b) -> [a] -> [b]
  EXPECT_EQ(ty(src), "(a -> b) -> [a] -> [b]");
}

// -- Rejections --------------------------------------------------------------

TEST(VlaceTypesTest, RejectIntPlusString) {
  EXPECT_EQ(code("1 + \"x\""), "TypeMismatch");
}

TEST(VlaceTypesTest, RejectNumericTowerMixing) {
  // Int and Float are distinct; 1 + 2.0 is a type error (§4.6).
  EXPECT_EQ(code("1 + 2.0"), "TypeMismatch");
}

TEST(VlaceTypesTest, RejectIfNonBoolCondition) {
  EXPECT_EQ(code("if 1 then 2 else 3"), "TypeMismatch");
}

TEST(VlaceTypesTest, RejectIfBranchesDiffer) {
  EXPECT_EQ(code("if True then 1 else \"x\""), "TypeMismatch");
}

TEST(VlaceTypesTest, RejectOccursCheck) {
  // fn x => x x  requires a = a -> b : the occurs check must fire.
  EXPECT_EQ(code("fn x => x x"), "OccursCheckFailed");
}

TEST(VlaceTypesTest, RejectUnbound) {
  EXPECT_EQ(code("y + 1"), "UnboundIdentifier");
}

TEST(VlaceTypesTest, RejectHeterogeneousList) {
  EXPECT_EQ(code("[1, True]"), "TypeMismatch");
}

} // namespace

// -- Record patterns resolve fields by name -----------------------------------

namespace {
// The checker's error as "<Code>: <detail>", or "OK:<type>".
std::string verdict(std::string_view src) {
  Parser parser(src);
  auto prog = parser.parseProgram();
  if (!prog) return "parse:" + prog.error().detail;
  TypeChecker tc;
  auto r = tc.checkProgram(*prog);
  if (!r) {
    return std::string(compileErrorName(r.error().code)) + ": " +
           r.error().detail;
  }
  return "OK:" + *r;
}
constexpr const char *kQ = "data Q = Q { n :: Int, s :: String } ; ";
} // namespace

TEST(VlaceRecordPatternTypesTest, OutOfOrderFieldsAreCheckedByName) {
  // `a` is the String field however the pattern is written, so a + 1 is
  // ill-typed. The positional reading typed it as Int and it ran, printing 1.
  EXPECT_EQ(
      code(std::string(kQ) + "f (Q { s = a, n = b }) = a + 1 ; f (Q 1 \"hi\")"),
      "TypeMismatch");
  // The mirror, well-typed, was refused with "cannot unify String with Int".
  EXPECT_EQ(verdict(std::string(kQ) +
                    "f (Q { s = a, n = b }) = b + 1 ; f (Q 1 \"hi\")"),
            "OK:Int");
}

TEST(VlaceRecordPatternTypesTest, UnlistedFieldsAreWildcards) {
  EXPECT_EQ(verdict(std::string(kQ) + "f (Q { s = a }) = a ; f (Q 1 \"hi\")"),
            "OK:String");
  EXPECT_EQ(
      verdict(std::string(kQ) + "f (Q { n = b }) = b + 1 ; f (Q 1 \"hi\")"),
      "OK:Int");
  EXPECT_EQ(verdict(std::string(kQ) + "f (Q { }) = 7 ; f (Q 1 \"hi\")"),
            "OK:Int");
  // A partial pattern still types the value as the data type, not a function.
  EXPECT_EQ(code(std::string(kQ) + "f (Q { n = b }) = b + 1 ; f 5"),
            "TypeMismatch");
}

TEST(VlaceRecordPatternTypesTest, FieldPatternTypesComeFromTheDeclaration) {
  // The literal 1 cannot match the String field.
  EXPECT_EQ(code(std::string(kQ) + "f (Q { s = 1 }) = 0 ; f (Q 1 \"hi\")"),
            "TypeMismatch");
  EXPECT_EQ(code(std::string(kQ) + "f (Q { n = \"x\" }) = 0 ; f (Q 1 \"hi\")"),
            "TypeMismatch");
}

TEST(VlaceRecordPatternTypesTest, UnknownFieldIsNamed) {
  const std::string v =
      verdict(std::string(kQ) + "f (Q { z = a }) = a ; f (Q 1 \"hi\")");
  EXPECT_NE(v.find("UnboundIdentifier"), std::string::npos) << v;
  EXPECT_NE(v.find("record 'Q' has no field 'z'"), std::string::npos) << v;
}

TEST(VlaceRecordPatternTypesTest, RepeatedFieldInAPatternIsRefused) {
  const std::string v =
      verdict(std::string(kQ) + "f (Q { n = a, n = b }) = a ; f (Q 1 \"hi\")");
  EXPECT_NE(v.find("TypeMismatch"), std::string::npos) << v;
  EXPECT_NE(v.find("repeats field 'n'"), std::string::npos) << v;
}

TEST(VlaceRecordPatternTypesTest, RecordPatternOnAPlainConstructorIsRefused) {
  const std::string v =
      verdict("data P = P Int ; f (P { x = a }) = a ; f (P 1)");
  EXPECT_NE(v.find("'P' is not a record constructor"), std::string::npos) << v;
}

TEST(VlaceRecordPatternTypesTest, DuplicateFieldDeclarationIsRefused) {
  const std::string v = verdict("data S = A { v :: Int, v :: Int } ; 1");
  EXPECT_NE(v.find("TypeMismatch"), std::string::npos) << v;
  EXPECT_NE(v.find("declares field 'v' twice"), std::string::npos) << v;
}

// -- Text and booleans are not numbers ---------------------------------------
// The VM reads text as zero in arithmetic, so only the checker keeps these from
// running; each must be refused before evaluation.

TEST(VlaceTextIsNotNumericTest, ArithmeticOnNonNumbersIsRejected) {
  EXPECT_EQ(code("\"hi\" + 1"), "TypeMismatch");
  EXPECT_EQ(code("1 + \"hi\""), "TypeMismatch");
  EXPECT_EQ(code("True + 1"), "TypeMismatch");
  EXPECT_EQ(code("1 - False"), "TypeMismatch");
  EXPECT_EQ(code("\"a\" * \"b\""), "TypeMismatch");
  EXPECT_EQ(code("\"a\" < 1"), "TypeMismatch");
  EXPECT_EQ(code("(fn a => a + 1) \"hi\""), "TypeMismatch");
  EXPECT_EQ(code("f a = a + 1 ; f \"hi\""), "TypeMismatch");
  EXPECT_EQ(code("f a = a + 1 ; f True"), "TypeMismatch");
  EXPECT_EQ(code("1 / \"x\""), "TypeMismatch");
  EXPECT_EQ(code("0 - \"x\""), "TypeMismatch");
}

// -- Definitions are typed one after the other (§5.5) -------------------------

// A function that another one uses at one type is still general for the rest,
// wherever each of them stands.
TEST(VlaceTypesTest, ADefinitionKeepsItsGenerality) {
  EXPECT_EQ(ty("i x = x ; g y = i 1 ; i \"a\""), "String");
  EXPECT_EQ(ty("g y = i 1 ; i x = x ; i \"a\""), "String");
  EXPECT_EQ(ty("letrec i = fn x => x ; g = fn y => i 1 in i \"a\""), "String");
  // As std:fun has them: reverse uses foldl and flip at list types.
  const std::string library =
      "flip f x y = f y x ; "
      "foldl f z xs = case xs of [] => z ; (h : t) => foldl f (f z h) t ; "
      "reverse xs = foldl (flip cons) [] xs ; cons h t = h : t ; ";
  EXPECT_EQ(ty(library + "flip"), "(a -> b -> c) -> b -> a -> c");
  EXPECT_EQ(ty(library + "foldl (fn a b => a + b) 0 [1, 2]"), "Int");
}

// Definitions that use each other have one type among themselves.
TEST(VlaceTypesTest, DefinitionsThatNeedEachOtherAreTypedTogether) {
  EXPECT_EQ(ty("even n = if n == 0 then True else odd (n - 1) ; "
               "odd n = if n == 0 then False else even (n - 1) ; odd"),
            "Int -> Bool");
  EXPECT_EQ(code("f x = g 1 ; g y = f \"a\" ; f 1"), "TypeMismatch");
  // A name bound inside is no use of the definition.
  EXPECT_EQ(ty("f x = (fn g => g 1) (fn n => n) ; g y = f y ; (f \"a\", g 1)"),
            "Tuple Int Int");
}

TEST(VlaceTypesTest, ALetDoesNotSeeItself) {
  EXPECT_EQ(ty("let x = \"a\" in let x = (x, 1) in x"), "Tuple String Int");
  EXPECT_EQ(code("let f = fn n => f n in f 1"), "UnboundIdentifier");
  EXPECT_EQ(ty("let a = 1 ; b = (a, a) in b"), "Tuple Int Int");
  EXPECT_EQ(ty("letrec f = fn n => if n == 0 then 0 else f (n - 1) in f"),
            "Int -> Int");
}

// -- A `type` names a type (§5.5) ---------------------------------------------

TEST(VlaceTypesTest, ATypeDeclarationIsAnotherNameForAType) {
  EXPECT_EQ(ty("type N = Int ; data W = W N ; W 3"), "W");
  EXPECT_EQ(ty("data W = W N ; type N = Int ; W"), "Int -> W");
  EXPECT_EQ(ty("type L a = [a] ; type F a b = a -> L b ; "
               "data W = W { f :: F Int Bool } ; f"),
            "W -> Int -> [Bool]");
  EXPECT_EQ(code("type N = Int ; data W = W N ; W \"a\""), "TypeMismatch");
}

TEST(VlaceTypesTest, ATypeDeclarationThatMeansNothingIsRefused) {
  EXPECT_EQ(code("type A = B ; type B = A ; 1"), "OccursCheckFailed");
  EXPECT_EQ(code("type A = [A] ; 1"), "OccursCheckFailed");
  EXPECT_EQ(code("type L a = [a] ; data W = W L ; 1"), "TypeMismatch");
  EXPECT_EQ(code("type N = Int ; data W = W (N Int) ; 1"), "TypeMismatch");
}

// -- A case covers every value (§5.5) -----------------------------------------

// The refusal of @p src, whole, or its type.
std::string refusal(std::string_view src) {
  const auto prog = Parser(src).parseProgram();
  if (!prog) return "parse: " + prog.error().detail;
  const auto type = TypeChecker{}.checkProgram(*prog);
  return type ? *type
              : std::string(compileErrorName(type.error().code)) + ": " +
                    type.error().detail;
}

TEST(VlaceTypesTest, ACaseThatLeavesValuesOutIsRefused) {
  const auto misses = [](const std::string &what) {
    return "NonExhaustiveMatch: case on " + what;
  };
  EXPECT_EQ(refusal("f x = case x of (Some y) => y ; 1"),
            misses("Option a misses None"));
  EXPECT_EQ(refusal("case [1] of [] => 0 ; [x] => 1"),
            misses("[Int] misses (_ : (_ : _))"));
  EXPECT_EQ(refusal("case 1 of 1 => 2"), misses("Int misses _"));
  EXPECT_EQ(refusal("case (1, True) of (1, _) => 1 ; (_, True) => 2"),
            misses("Tuple Int Bool misses (_, False)"));
  EXPECT_EQ(refusal("data T = A | B | C ; f x = case x of A => 1 ; C => 2 ; f"),
            misses("T misses B"));
  EXPECT_EQ(refusal("data P = P { x :: Int, y :: Bool } ; "
                    "f p = case p of P { y = True } => 1 ; f"),
            misses("P misses (P _ False)"));
  // A guard may be false.
  EXPECT_EQ(refusal("f x = case x of Some n if n > 0 => 1 ; None => 2 ; f"),
            misses("Option Int misses (Some _)"));
  EXPECT_EQ(refusal("case 1 of n if True => 1"), misses("Int misses _"));
}

TEST(VlaceTypesTest, ACaseThatCoversItsTypeNeedsNoCatchAll) {
  EXPECT_EQ(ty("case [1] of [] => 0 ; [x] => 1 ; (x : y : t) => 2"), "Int");
  EXPECT_EQ(ty("case (1, True) of (1, _) => 1 ; (_, True) => 2 ; "
               "(n, False) => n"),
            "Int");
  EXPECT_EQ(ty("f x = case x of Some n if n > 0 => 1 ; None => 2 ; "
               "Some _ => 3 ; f"),
            "Option Int -> Int");
  EXPECT_EQ(ty("data T a = L | B (T a) a (T a) ; "
               "f t = case t of L => 0 ; B L _ _ => 1 ; B _ _ L => 2 ; "
               "B (B _ _ _) _ (B _ _ _) => 3 ; f"),
            "T a -> Int");
  EXPECT_EQ(ty("data P = P { x :: Int, y :: Bool } ; "
               "f p = case p of P { y = True } => 1 ; P { x = n } => n ; f"),
            "P -> Int");
}

// A long literal and patterns that double the work with each column end.
TEST(VlaceTypesTest, TheCheckOfACaseIsBounded) {
  std::string source  = "case t of ";
  constexpr int width = 24;
  for (int row = 0; row < width; ++row) {
    source += "(";
    for (int column = 0; column < width; ++column)
      source +=
          std::string(column == 0 ? "" : ", ") + (column == row ? "True" : "_");
    source += ") => 1 ; ";
  }
  EXPECT_NE(refusal("f t = " + source + "_ => 0 ; f"), "");
  std::string list = "case [1] of [1";
  for (int i = 0; i < 3000; ++i) list += ", 1";
  EXPECT_NE(refusal(list + "] => 1 ; _ => 0"), "");
}

// -- Long and deep programs do not crash the host ----------------------------

namespace {
// The parser's error code name, or "OK".
std::string parseCode(std::string_view src) {
  Parser parser(src);
  auto prog = parser.parseProgram();
  return prog ? "OK" : std::string(compileErrorName(prog.error().code));
}
std::string intList(std::size_t count) {
  std::string src = "[";
  for (std::size_t i = 0; i < count; ++i) {
    if (i != 0) src += ", ";
    src += std::to_string(i);
  }
  return src + "]";
}
// A parameter has one pattern, so that is to fit every value (spec §5.5).
TEST(VlaceTypesTest, AParameterFitsEveryValue) {
  for (const auto *const source :
       {"f 0 = 1 ; f 0", "fn (Some x) => x", "f (x : t) = x ; f [1]",
        "f (a, True) = a ; f (1, True)"})
    EXPECT_NE(ty(source).find("NonExhaustiveMatch"), std::string::npos)
        << source;
  EXPECT_EQ(ty("f (a, b) _ = a ; f (1, 2) 3"), "Int");
  EXPECT_EQ(ty("data Box a = Box a ; f (Box x) = x ; f (Box 1)"), "Int");
}

} // namespace

// A list literal of n elements used to parse into n nested `:` nodes that the
// checker (and the AST destructor) walked recursively, so about 10,000 elements
// overflowed the host stack. A flat literal is one node.
TEST(VlaceDeepProgramsTest, LongFlatListLiteralsTypeCheck) {
  EXPECT_EQ(ty(intList(10'000)), "[Int]");
  EXPECT_EQ(ty(intList(100'000)), "[Int]");
  EXPECT_EQ(code("[1, 2, \"three\"]"), "TypeMismatch");
}

// Nesting is bounded and refused by name, in the parser and in the checker,
// instead of exhausting the stack.
TEST(VlaceDeepProgramsTest, DeepNestingIsABudgetRefusalNotACrash) {
  const std::string parens =
      std::string(5000, '(') + "1" + std::string(5000, ')');
  EXPECT_EQ(parseCode(parens), "BudgetExhausted");
  std::string lambdas;
  for (int i = 0; i < 5000; ++i) lambdas += "fn x => ";
  lambdas += "1";
  EXPECT_EQ(parseCode(lambdas), "BudgetExhausted");
  std::string cons;
  for (int i = 0; i < 5000; ++i) cons += "1 : ";
  cons += "[]";
  EXPECT_EQ(parseCode(cons), "BudgetExhausted");
  // A long left-nested sum parses in a loop, so the checker's own guard is the
  // one that refuses it; destroying the 100,000-deep tree must not crash
  // either.
  std::string sum = "1";
  for (int i = 0; i < 1500; ++i) sum += " + 1";
  EXPECT_NE(ty(sum).find("BudgetExhausted"), std::string::npos) << ty(sum);
  std::string longSum = "1";
  for (int i = 0; i < 100'000; ++i) longSum += " + 1";
  EXPECT_NE(ty(longSum).find("BudgetExhausted"), std::string::npos);
  // Within the limit still works.
  EXPECT_EQ(ty(std::string(100, '(') + "1" + std::string(100, ')')), "Int");
}
