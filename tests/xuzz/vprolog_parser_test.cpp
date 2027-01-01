/**
 * @file vprolog_parser_test.cpp
 * @brief Unit tests for Prolog Stage 0 Core Parser & Tokenizer.
 */
#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <exception>
#include <memory>
#include <random>
#include <string>
#include <vector>

#include "common/xanadu/vprolog/lexer.hpp"
#include "common/xanadu/vprolog/parser.hpp"

namespace {

using namespace xanadu::vprolog;

TEST(VPrologParserTest, LexerAtomsAndVariables) {
  Lexer lexer("cat 'hello world' X _ _Var apple_123");
  auto tokens = lexer.tokenizeAll();

  ASSERT_GE(tokens.size(), 6U);
  EXPECT_EQ(tokens[0].kind, TokenKind::Atom);
  EXPECT_EQ(tokens[0].stringValue, "cat");

  EXPECT_EQ(tokens[1].kind, TokenKind::Atom);
  EXPECT_EQ(tokens[1].stringValue, "hello world");

  EXPECT_EQ(tokens[2].kind, TokenKind::Variable);
  EXPECT_EQ(tokens[2].stringValue, "X");

  EXPECT_EQ(tokens[3].kind, TokenKind::Variable);
  EXPECT_EQ(tokens[3].stringValue, "_");

  EXPECT_EQ(tokens[4].kind, TokenKind::Variable);
  EXPECT_EQ(tokens[4].stringValue, "_Var");

  EXPECT_EQ(tokens[5].kind, TokenKind::Atom);
  EXPECT_EQ(tokens[5].stringValue, "apple_123");
}

TEST(VPrologParserTest, LexerNumbersAndStrings) {
  Lexer lexer("42 -100 3.14159 \"quoted string\"");
  auto tokens = lexer.tokenizeAll();

  ASSERT_GE(tokens.size(), 4U);
  EXPECT_EQ(tokens[0].kind, TokenKind::IntegerLiteral);
  EXPECT_EQ(tokens[0].intValue, 42);

  EXPECT_EQ(tokens[1].kind, TokenKind::Minus);
  EXPECT_EQ(tokens[2].kind, TokenKind::IntegerLiteral);
  EXPECT_EQ(tokens[2].intValue, 100);

  EXPECT_EQ(tokens[3].kind, TokenKind::FloatLiteral);
  EXPECT_NEAR(tokens[3].floatValue, 3.14159, 1e-5);

  EXPECT_EQ(tokens[4].kind, TokenKind::StringLiteral);
  EXPECT_EQ(tokens[4].stringValue, "quoted string");
}

TEST(VPrologParserTest, TwoQuotesStandForOneInsideQuotes) {
  for (const auto &[source, value] :
       {std::pair{"'don''t'", "don't"}, std::pair{"''''", "'"},
        std::pair{R"("say ""so""")", R"(say "so")"},
        std::pair{R"('a"b')", R"(a"b)"}, std::pair{"''", ""}}) {
    const auto tokens = Lexer(source).tokenizeAll();
    ASSERT_EQ(tokens.size(), 2U) << source;
    EXPECT_EQ(tokens[0].stringValue, value) << source;
    EXPECT_EQ(tokens[0].text, source);
  }
  EXPECT_THROW((void)Parser("'don''t.").parseTerm(), ParseError);
  // A quoted name right before its arguments is still a functor.
  EXPECT_NE(Parser("'it''s'(1)").parseTerm().asCompound(), nullptr);
}

TEST(VPrologParserTest, ACharacterCodeIsItsNumber) {
  for (const auto &[source, code] :
       {std::pair{"0'a", 97}, std::pair{"0' ", 32}, std::pair{"0'''", 39},
        std::pair{"0'\"", 34}, std::pair{R"(0'\n)", 10},
        std::pair{R"(0'\\)", 92}, std::pair{"0'\u00e9", 0xE9},
        std::pair{"0'\u20ac", 0x20AC}, std::pair{"0'\U0001F600", 0x1F600}}) {
    const auto tokens = Lexer(source).tokenizeAll();
    ASSERT_EQ(tokens.size(), 2U) << source;
    EXPECT_EQ(tokens[0].kind, TokenKind::IntegerLiteral) << source;
    EXPECT_EQ(tokens[0].intValue, code) << source;
  }
  EXPECT_EQ(Parser("-0'a").parseTerm().asNumber()->asInt(), -97);
  for (const auto *const source : {"0'", "0''", "0'\xff", "0'\xc3("})
    EXPECT_THROW((void)Parser(source).parseTerm(), ParseError) << source;
}

// An xfx operator takes neither side of its own priority, xfy and yfx take one,
// and a term in brackets fits anywhere.
TEST(VPrologParserTest, AnOperatorTakesOnlyTheSidesItsTypeAllows) {
  for (const auto *const source :
       {"a = b = c", "1 < 2 < 3", "a = b == c", "X is Y is 1", "2 ** 3 ** 4",
        "a :- b :- c", R"(\+ a = b = c)"})
    EXPECT_THROW((void)Parser(source).parseTerm(), ParseError) << source;
  const auto same = [](const std::string_view one, const std::string_view two) {
    EXPECT_EQ(Parser(one).parseTerm(), Parser(two).parseTerm()) << one;
  };
  same("1 - 2 - 3", "(1 - 2) - 3");
  same("2 ^ 3 ^ 4", "2 ^ (3 ^ 4)");
  same("a , b , c", "a , (b , c)");
  same("a -> b ; c -> d ; e", "(a -> b) ; ((c -> d) ; e)");
  same(R"(\+ a = b , c)", R"((\+ (a = b)) , c)");
  same("-(a) ^ 2", "(-(a)) ^ 2");
  same("X = 1 - 2 , Y", "(X = (1 - 2)) , Y");
  EXPECT_NO_THROW((void)Parser("(a = b) = c").parseTerm());
  EXPECT_NO_THROW((void)Parser("a = (b = c)").parseTerm());
}

TEST(VPrologParserTest, LexerComments) {
  std::string src = R"(
    % This is a line comment
    foo(bar). /* This is a
                 multiline comment */
    baz.
  )";
  Lexer lexer(src);
  auto tokens = lexer.tokenizeAll();

  std::vector<TokenKind> kinds;
  for (const auto &t : tokens) {
    if (t.kind != TokenKind::EndOfFile) {
      kinds.push_back(t.kind);
    }
  }

  // foo ( bar ) . baz .
  std::vector<TokenKind> expected = {TokenKind::Atom, TokenKind::OpenParen,
                                     TokenKind::Atom, TokenKind::CloseParen,
                                     TokenKind::Dot,  TokenKind::Atom,
                                     TokenKind::Dot};
  EXPECT_EQ(kinds, expected);
}

TEST(VPrologParserTest, ParseFactsAndSimpleRules) {
  std::string src = R"(
    parent(bob, alice).
    parent(alice, charlie).
    grandparent(X, Z) :- parent(X, Y), parent(Y, Z).
  )";
  Parser parser(src);
  Program prog = parser.parseProgram();

  ASSERT_EQ(prog.clauses.size(), 3U);

  // Fact 1: parent(bob, alice).
  EXPECT_TRUE(prog.clauses[0].isFact());
  const auto *h0 = prog.clauses[0].head.asCompound();
  ASSERT_NE(h0, nullptr);
  EXPECT_EQ(h0->functor, "parent");
  ASSERT_EQ(h0->args.size(), 2U);
  EXPECT_EQ(h0->args[0].asAtom()->name, "bob");
  EXPECT_EQ(h0->args[1].asAtom()->name, "alice");

  // Rule: grandparent(X, Z) :- parent(X, Y), parent(Y, Z).
  EXPECT_TRUE(prog.clauses[2].isRule());
  const auto *h2 = prog.clauses[2].head.asCompound();
  ASSERT_NE(h2, nullptr);
  EXPECT_EQ(h2->functor, "grandparent");
  ASSERT_EQ(prog.clauses[2].body.size(), 2U);

  const auto *b0 = prog.clauses[2].body[0].asCompound();
  ASSERT_NE(b0, nullptr);
  EXPECT_EQ(b0->functor, "parent");
  EXPECT_EQ(b0->args[0].asVar()->name, "X");
  EXPECT_EQ(b0->args[1].asVar()->name, "Y");

  const auto *b1 = prog.clauses[2].body[1].asCompound();
  ASSERT_NE(b1, nullptr);
  EXPECT_EQ(b1->functor, "parent");
  EXPECT_EQ(b1->args[0].asVar()->name, "Y");
  EXPECT_EQ(b1->args[1].asVar()->name, "Z");
}

TEST(VPrologParserTest, ParseListsAndAppendRules) {
  std::string src = R"(
    append([], L, L).
    append([H|T], L, [H|R]) :- append(T, L, R).
  )";
  Parser parser(src);
  Program prog = parser.parseProgram();

  ASSERT_EQ(prog.clauses.size(), 2U);

  // Fact: append([], L, L).
  const auto *h0 = prog.clauses[0].head.asCompound();
  ASSERT_NE(h0, nullptr);
  EXPECT_EQ(h0->functor, "append");
  ASSERT_EQ(h0->args.size(), 3U);
  EXPECT_TRUE(h0->args[0].isAtom());
  EXPECT_EQ(h0->args[0].asAtom()->name, "[]");
  EXPECT_EQ(h0->args[1].asVar()->name, "L");
  EXPECT_EQ(h0->args[2].asVar()->name, "L");

  // Rule: append([H|T], L, [H|R]) :- append(T, L, R).
  const auto *h1 = prog.clauses[1].head.asCompound();
  ASSERT_NE(h1, nullptr);
  EXPECT_EQ(h1->functor, "append");
  ASSERT_EQ(h1->args.size(), 3U);

  const auto *list1 = h1->args[0].asList();
  ASSERT_NE(list1, nullptr);
  ASSERT_EQ(list1->elements.size(), 1U);
  EXPECT_EQ(list1->elements[0].asVar()->name, "H");
  ASSERT_NE(list1->tail, nullptr);
  EXPECT_EQ(list1->tail->asVar()->name, "T");

  const auto *list3 = h1->args[2].asList();
  ASSERT_NE(list3, nullptr);
  ASSERT_EQ(list3->elements.size(), 1U);
  EXPECT_EQ(list3->elements[0].asVar()->name, "H");
  ASSERT_NE(list3->tail, nullptr);
  EXPECT_EQ(list3->tail->asVar()->name, "R");

  ASSERT_EQ(prog.clauses[1].body.size(), 1U);
  const auto *b0 = prog.clauses[1].body[0].asCompound();
  ASSERT_NE(b0, nullptr);
  EXPECT_EQ(b0->functor, "append");
  EXPECT_EQ(b0->args[0].asVar()->name, "T");
  EXPECT_EQ(b0->args[1].asVar()->name, "L");
  EXPECT_EQ(b0->args[2].asVar()->name, "R");
}

TEST(VPrologParserTest, ParseQueriesAndDirectives) {
  std::string src = R"(
    ?- append(X, [c], [a, b, c]).
    :- dynamic(foo/2).
  )";
  Parser parser(src);

  Clause q = parser.parseClause();
  EXPECT_TRUE(q.isQuery);
  ASSERT_EQ(q.body.size(), 1U);
  const auto *qGoal = q.body[0].asCompound();
  ASSERT_NE(qGoal, nullptr);
  EXPECT_EQ(qGoal->functor, "append");

  Clause d = parser.parseClause();
  EXPECT_TRUE(d.isDirective);
  ASSERT_EQ(d.body.size(), 1U);
  const auto *dGoal = d.body[0].asCompound();
  ASSERT_NE(dGoal, nullptr);
  EXPECT_EQ(dGoal->functor, "dynamic");
  ASSERT_EQ(dGoal->args.size(), 1U);
  const auto *slashTerm = dGoal->args[0].asCompound();
  ASSERT_NE(slashTerm, nullptr);
  EXPECT_EQ(slashTerm->functor, "/");
}

TEST(VPrologParserTest, OperatorPrecedenceAndArithmetic) {
  std::string src = "X is 1 + 2 * 3.";
  Parser parser(src);
  Clause c = parser.parseClause();

  const auto *h = c.head.asCompound();
  ASSERT_NE(h, nullptr);
  EXPECT_EQ(h->functor, "is");
  EXPECT_EQ(h->args[0].asVar()->name, "X");

  // Expect '+' ( 1, '*' ( 2, 3 ) ) because '*' has tighter precedence than '+'
  const auto *arith = h->args[1].asCompound();
  ASSERT_NE(arith, nullptr);
  EXPECT_EQ(arith->functor, "+");
  EXPECT_EQ(arith->args[0].asNumber()->asInt(), 1);

  const auto *mul = arith->args[1].asCompound();
  ASSERT_NE(mul, nullptr);
  EXPECT_EQ(mul->functor, "*");
  EXPECT_EQ(mul->args[0].asNumber()->asInt(), 2);
  EXPECT_EQ(mul->args[1].asNumber()->asInt(), 3);
}

TEST(VPrologParserTest, CutAndFormattingRoundtrip) {
  std::string src = "max(X, Y, X) :- X >= Y, !.";
  Parser parser(src);
  Clause c = parser.parseClause();

  ASSERT_EQ(c.body.size(), 2U);
  EXPECT_EQ(c.body[1].asAtom()->name, "!");

  std::string formatted = formatClause(c);
  EXPECT_EQ(formatted, "max(X, Y, X) :- X >= Y, !.");
}

// -- Writing -----------------------------------------------------------------

/// What @p source is written as, which reads back as the same clause.
std::string rewritten(const std::string &source) {
  const auto read    = Parser(source).parseClause();
  const auto written = formatClause(read);
  try {
    const auto again = Parser(written).parseClause();
    EXPECT_TRUE(again.head == read.head && again.body == read.body &&
                again.isQuery == read.isQuery &&
                again.isDirective == read.isDirective)
        << source << " is written " << written;
  } catch (const std::exception &error) {
    ADD_FAILURE() << source << " is written " << written << ": "
                  << error.what();
  }
  EXPECT_FALSE(written.contains('\n')) << written;
  return written;
}

TEST(VPrologParserTest, ANameIsWrittenWithTheQuotesItNeeds) {
  EXPECT_EQ(rewritten("p('don''t')."), "p('don''t').");
  EXPECT_EQ(rewritten("p('plain', 'Upper', 'two words', '')."),
            "p(plain, 'Upper', 'two words', '').");
  EXPECT_EQ(rewritten("'my pred'(X) :- 'Other'(X)."),
            "'my pred'(X) :- 'Other'(X).");
  EXPECT_EQ(rewritten("p('42', '_x', 'a.b', 'd.x', '#3', '%', '/* */', ',')."),
            "p('42', '_x', 'a.b', 'd.x', '#3', '%', '/* */', ',').");
  EXPECT_EQ(rewritten(R"(p('a\nb\\c', "say ""hi""\t").)"),
            R"(p('a\nb\\c', "say ""hi""\t").)");
  EXPECT_EQ(rewritten("p([], '[]', '{}'(x), '{}', 'é')."),
            "p([], [], {x}, '{}', 'é').");
}

TEST(VPrologParserTest, AnOperatorIsWrittenWithTheBracketsItNeeds) {
  EXPECT_EQ(rewritten("p((a = b) = c)."), "p((a = b) = c).");
  EXPECT_EQ(rewritten("p(a - (b - c), (a - b) - c)."),
            "p(a - (b - c), a - b - c).");
  EXPECT_EQ(rewritten("p((1 + 2) * 3, 1 + 2 * 3)."),
            "p((1 + 2) * 3, 1 + 2 * 3).");
  EXPECT_EQ(rewritten("p((2 ^ 3) ^ 4, 2 ^ 3 ^ 4)."),
            "p((2 ^ 3) ^ 4, 2 ^ 3 ^ 4).");
  EXPECT_EQ(rewritten("p((a, b), [(c, d) | T])."), "p((a, b), [(c, d) | T]).");
  EXPECT_EQ(rewritten("a :- b, (c ; d -> e), \\+ (f, g)."),
            "a :- b, (c ; d -> e), \\+ (f, g).");
  EXPECT_EQ(rewritten("a :- b ; c."), "a :- b ; c.");
  EXPECT_EQ(rewritten("a :- X \\== Y, X =.. L, X @< Y."),
            "a :- X \\== Y, X =.. L, X @< Y.");
  EXPECT_EQ(rewritten("p((a :- b))."), "p((a :- b)).");
}

TEST(VPrologParserTest, AnOperatorsNameIsWrittenAsAnAtom) {
  EXPECT_EQ(rewritten("p(<, [+, is], ;, -)."), "p(<, [+, is], ;, -).");
  EXPECT_EQ(rewritten("p('+' = '-')."), "p('+' = '-').");
  EXPECT_EQ(rewritten("p('+'(1, 2, 3), '<'(a), '='())."),
            "p('+'(1, 2, 3), '<'(a), '='()).");
  EXPECT_EQ(rewritten("p('\\\\+'(a, b))."), "p('\\\\+'(a, b)).");
}

TEST(VPrologParserTest, ASignIsWrittenAsItWasRead) {
  EXPECT_EQ(rewritten("p(-1, - a, -(-(a)), '-'(-1), '-'(1), +(1))."),
            "p(-1, -a, - -a, '-'(-1), '-'(1), +1).");
  EXPECT_EQ(rewritten("p((-1) ^ 2, 2 ** (-1), 2 - -1, -(2 ^ X))."),
            "p((-1) ^ 2, 2 ** (-1), 2 - -1, -2 ^ X).");
  EXPECT_EQ(rewritten("p(-(a + b), -((a, b)))."), "p(- (a + b), - (a, b)).");
}

TEST(VPrologParserTest, AFractionIsWrittenWithEveryDigitAndStaysOne) {
  EXPECT_EQ(rewritten("p(1.0, 1234567.5, 0.1, -2.0, 1e30, 3)."),
            "p(1.0, 1234567.5, 0.1, -2.0, 1e+30, 3).");
}

TEST(VPrologParserTest, AShapeIsWrittenAsALiteral) {
  EXPECT_EQ(rewritten("p(d.x, +d.x, -d.x, ~d.x, - (d.x), a - (-d.x))."),
            "p(d.x, d.x, -d.x, ~d.x, - d.x, a - -d.x).");
  EXPECT_EQ(rewritten("p({+d.step: 2, !d.tag, *})."),
            "p({+d.step: 2, !d.tag, *}).");
  EXPECT_EQ(rewritten("p({!*}, {d.a := f, d.b := 1, d.c ?: X, d.d <=> d.e})."),
            "p({!*}, {d.a := f, d.b := 1, d.c ?: X, d.d <=> d.e}).");
  EXPECT_EQ(
      rewritten("p({d.a, {d.b, d.c}}, {{d.a, d.b}, d.c}, {S, d.a: {*}})."),
      "p({d.a, {d.b, d.c}}, {d.a, d.b, d.c}, {S, d.a: {*}}).");
  EXPECT_EQ(rewritten("p({d.a, ('*'), (!), (d.b)})."),
            "p({d.a, (*), (!), (d.b)}).");
  // The call by name is no literal.
  EXPECT_EQ(rewritten("p(has(\"d.x\"))."), "p(has(\"d.x\")).");
  // Braces around what opens as a shape does would be one.
  EXPECT_EQ(rewritten("p('{}'(d.x), '{}'((a, '*')), {!, a})."),
            "p('{}'(d.x), '{}'((a, '*')), {!, a}).");
}

/// Terms of every kind, from a seed.
class TermMaker {
public:
  explicit TermMaker(const unsigned seed) : random_(seed) {}

  Term term(const int depth) {
    switch (pick(depth > 0 ? 9 : 5)) {
    case 0:
      return Var{.name = pick(2) == 0 ? "X" : "_y"};
    case 1:
      return Atom{name()};
    case 2:
      return Number{static_cast<std::int64_t>(pick(5)) - 2};
    case 3:
      return Number{(pick(9) - 4) * 0.5};
    case 4:
      return String{name()};
    case 5: {
      List list;
      for (int i = pick(3); i >= 0; --i)
        list.elements.push_back(term(depth - 1));
      if (pick(3) == 0) list.tail = std::make_shared<Term>(term(depth - 1));
      return list;
    }
    default: {
      Compound call{.functor = name()};
      for (int i = pick(8) == 0 ? 3 : 1 + pick(2); i > 0; --i)
        call.args.push_back(term(depth - 1));
      // Written as the list it is, which reads back as a List.
      if (call.functor == "." && call.args.size() == 2) call.functor = "dot";
      return call;
    }
    }
  }

private:
  int pick(const int below) {
    return std::uniform_int_distribution<int>{0, below - 1}(random_);
  }
  std::string name() {
    static const std::vector<std::string> names{
        "a", "foo", "don't", "",   "A",   "\\",  "\"",  "\n", "[]",  "{}",
        "!", ",",   "|",     ".",  ":-",  "?-",  ";",   "->", "*->", "\\+",
        "=", "\\=", "==",    "@<", "=..", "is",  "=:=", "<",  "=<",  "<=",
        "+", "-",   "*",     "/",  "//",  "mod", "**",  "^",  "/\\", ">>",
        ":", "d.x", "0'a",   "/*", "é",   "1",   "a b", "~",  "%",   "-d.x"};
    return names[static_cast<std::size_t>(
        pick(static_cast<int>(names.size())))];
  }
  std::mt19937 random_;
};

TEST(VPrologParserTest, EveryTermReadsBackAsItself) {
  for (unsigned seed = 0; seed < 20000; ++seed) {
    TermMaker make(seed);
    const auto wanted  = make.term(4);
    const auto written = formatTerm(wanted);
    try {
      Parser parser(written);
      ASSERT_TRUE(parser.parseTerm() == wanted)
          << "seed " << seed << ": " << written;
      ASSERT_TRUE(parser.isAtEnd()) << "seed " << seed << ": " << written;
    } catch (const ParseError &error) {
      FAIL() << "seed " << seed << ": " << written << ": " << error.what();
    }
  }
}

} // namespace
