/**
 * @file vlace_lexer_test.cpp
 * @brief Stage 1 unit tests for the vlace tokenizer.
 */
#include <gtest/gtest.h>

#include <cstdint>
#include <limits>
#include <string_view>
#include <vector>

#include "common/xanadu/vlace/lexer.hpp"

namespace {

using namespace xanadu::vlace;

std::vector<TokenKind> kinds(std::string_view src) {
  Lexer lex(src);
  std::vector<TokenKind> out;
  for (const auto &t : lex.tokenizeAll()) {
    out.push_back(t.kind);
  }
  return out;
}

TEST(VlaceLexerTest, IdentifiersConstructorsKeywords) {
  Lexer lex("foldr Cons let x");
  auto t0 = lex.nextToken();
  EXPECT_EQ(t0.kind, TokenKind::Identifier);
  EXPECT_EQ(t0.text, "foldr");
  auto t1 = lex.nextToken();
  EXPECT_EQ(t1.kind, TokenKind::Constructor);
  EXPECT_EQ(t1.text, "Cons");
  auto t2 = lex.nextToken();
  EXPECT_EQ(t2.kind, TokenKind::KwLet);
  auto t3 = lex.nextToken();
  EXPECT_EQ(t3.kind, TokenKind::Identifier);
  EXPECT_EQ(t3.text, "x");
}

TEST(VlaceLexerTest, AllKeywords) {
  auto k = kinds("let letrec in if then else case of fn data type import as "
                 "infixl infixr infix");
  const std::vector<TokenKind> want = {
      TokenKind::KwLet,   TokenKind::KwLetrec, TokenKind::KwIn,
      TokenKind::KwIf,    TokenKind::KwThen,   TokenKind::KwElse,
      TokenKind::KwCase,  TokenKind::KwOf,     TokenKind::KwFn,
      TokenKind::KwData,  TokenKind::KwType,   TokenKind::KwImport,
      TokenKind::KwAs,    TokenKind::KwInfixl, TokenKind::KwInfixr,
      TokenKind::KwInfix, TokenKind::EndOfFile};
  EXPECT_EQ(k, want);
}

TEST(VlaceLexerTest, ReservedSymbolsVsOperators) {
  // Reserved symbols get their own kinds; other operator runs are Operator.
  auto k                            = kinds("= => | :: -> . + ++ >>= < <= &&");
  const std::vector<TokenKind> want = {
      TokenKind::Equals,      TokenKind::FatArrow,  TokenKind::Bar,
      TokenKind::DoubleColon, TokenKind::ThinArrow, TokenKind::Dot,
      TokenKind::Operator, // +
      TokenKind::Operator, // ++
      TokenKind::Operator, // >>=
      TokenKind::Operator, // <
      TokenKind::Operator, // <=
      TokenKind::Operator, // &&
      TokenKind::EndOfFile};
  EXPECT_EQ(k, want);
}

TEST(VlaceLexerTest, StructuralPunctuation) {
  auto k                            = kinds("( ) [ ] { } , ; _ @");
  const std::vector<TokenKind> want = {
      TokenKind::OpenParen,    TokenKind::CloseParen, TokenKind::OpenBracket,
      TokenKind::CloseBracket, TokenKind::OpenBrace,  TokenKind::CloseBrace,
      TokenKind::Comma,        TokenKind::Semicolon,  TokenKind::Underscore,
      TokenKind::At,           TokenKind::EndOfFile};
  EXPECT_EQ(k, want);
}

TEST(VlaceLexerTest, IntegerLiterals) {
  Lexer lex("42 0xFF 0o17 0b1010");
  auto a = lex.nextToken();
  EXPECT_EQ(a.kind, TokenKind::IntegerLiteral);
  EXPECT_EQ(a.intValue, 42);
  auto b = lex.nextToken();
  EXPECT_EQ(b.kind, TokenKind::IntegerLiteral);
  EXPECT_EQ(b.intValue, 255);
  auto c = lex.nextToken();
  EXPECT_EQ(c.kind, TokenKind::IntegerLiteral);
  EXPECT_EQ(c.intValue, 15);
  auto d = lex.nextToken();
  EXPECT_EQ(d.kind, TokenKind::IntegerLiteral);
  EXPECT_EQ(d.intValue, 10);
}

TEST(VlaceLexerTest, FloatLiteral) {
  Lexer lex("3.14 1.0e-9");
  auto a = lex.nextToken();
  EXPECT_EQ(a.kind, TokenKind::FloatLiteral);
  EXPECT_DOUBLE_EQ(a.floatValue, 3.14);
  auto b = lex.nextToken();
  EXPECT_EQ(b.kind, TokenKind::FloatLiteral);
  EXPECT_DOUBLE_EQ(b.floatValue, 1.0e-9);
}

TEST(VlaceLexerTest, StringAndCharLiterals) {
  Lexer lex("\"hello\" 'a' '\\n'");
  auto s = lex.nextToken();
  EXPECT_EQ(s.kind, TokenKind::StringLiteral);
  EXPECT_EQ(s.stringValue, "hello");
  auto c = lex.nextToken();
  EXPECT_EQ(c.kind, TokenKind::CharLiteral);
  EXPECT_EQ(c.stringValue, "a");
  auto nl = lex.nextToken();
  EXPECT_EQ(nl.kind, TokenKind::CharLiteral);
  EXPECT_EQ(nl.stringValue, "\n");
}

TEST(VlaceLexerTest, LineCommentsAreSkipped) {
  auto k                            = kinds("x -- this is ignored\ny");
  const std::vector<TokenKind> want = {
      TokenKind::Identifier, TokenKind::Identifier, TokenKind::EndOfFile};
  EXPECT_EQ(k, want);
}

TEST(VlaceLexerTest, PeekDoesNotAdvance) {
  Lexer lex("let x");
  auto p = lex.peekToken();
  EXPECT_EQ(p.kind, TokenKind::KwLet);
  auto n = lex.nextToken();
  EXPECT_EQ(n.kind, TokenKind::KwLet);
  auto n2 = lex.nextToken();
  EXPECT_EQ(n2.kind, TokenKind::Identifier);
}

TEST(VlaceLexerTest, PrimedIdentifier) {
  Lexer lex("x' acc1");
  auto a = lex.nextToken();
  EXPECT_EQ(a.kind, TokenKind::Identifier);
  EXPECT_EQ(a.text, "x'");
  auto b = lex.nextToken();
  EXPECT_EQ(b.kind, TokenKind::Identifier);
  EXPECT_EQ(b.text, "acc1");
}

// A `-` right before a digit is the sign of a literal where a value is wanted,
// and subtracts after one.
TEST(VlaceLexerTest, NegativeLiterals) {
  const auto ofLiterals = [](const std::string_view source) {
    std::vector<std::int64_t> out;
    for (const auto &token : Lexer(source).tokenizeAll())
      if (token.is(TokenKind::IntegerLiteral)) out.push_back(token.intValue);
    return out;
  };
  using Values = std::vector<std::int64_t>;
  EXPECT_EQ(ofLiterals("= -1"), (Values{-1}));
  EXPECT_EQ(ofLiterals("(-1, -2) [-3] => -4 ; -5 in -6"),
            (Values{-1, -2, -3, -4, -5, -6}));
  EXPECT_EQ(ofLiterals("3 - -4"), (Values{3, -4}));
  EXPECT_EQ(ofLiterals("3 -4 x-5 (x) -6 [x]-7"), (Values{3, 4, 5, 6, 7}));
  EXPECT_EQ(ofLiterals("= - 1"), (Values{1}));
  constexpr auto lowest = std::numeric_limits<std::int64_t>::min();
  EXPECT_EQ(ofLiterals("= -9223372036854775808"), (Values{lowest}));
  EXPECT_EQ(ofLiterals("= -0x8000000000000000, -0xFF"), (Values{lowest, -255}));
  EXPECT_EQ(ofLiterals("= 0x8000000000000000, 9223372036854775808"), Values{});

  Lexer fraction("-1.5e1");
  const auto token = fraction.nextToken();
  EXPECT_EQ(token.kind, TokenKind::FloatLiteral);
  EXPECT_DOUBLE_EQ(token.floatValue, -15.0);
}

TEST(VlaceLexerTest, ACharacterByItsNumber) {
  Lexer lex(R"('\u00e9' '\u0041' '\u20AC')");
  const auto accented = lex.nextToken();
  EXPECT_EQ(accented.kind, TokenKind::CharLiteral);
  EXPECT_EQ(accented.intValue, 0xE9);
  EXPECT_EQ(accented.stringValue, "\xC3\xA9");
  const auto letter = lex.nextToken();
  EXPECT_EQ(letter.intValue, 'A');
  EXPECT_EQ(letter.stringValue, "A");
  const auto euro = lex.nextToken();
  EXPECT_EQ(euro.intValue, 0x20AC);
  EXPECT_EQ(euro.stringValue, "\xE2\x82\xAC");

  for (const std::string_view wrong :
       {R"('\u')", R"('\u00e')", R"('\u00eg')", R"('\ud800')", R"('\u00e99')"})
    EXPECT_EQ(Lexer(wrong).nextToken().kind, TokenKind::Error) << wrong;
}

TEST(VlaceLexerTest, ACharacterAsItIs) {
  Lexer lex("'\xC3\xA9' '\xE2\x82\xAC' '\xF0\x9F\x98\x80' 'a'");
  for (const auto &[code, text] :
       {std::pair{0xE9, "\xC3\xA9"}, std::pair{0x20AC, "\xE2\x82\xAC"},
        std::pair{0x1F600, "\xF0\x9F\x98\x80"}, std::pair{'a' + 0, "a"}}) {
    const auto token = lex.nextToken();
    EXPECT_EQ(token.kind, TokenKind::CharLiteral) << text;
    EXPECT_EQ(token.intValue, code);
    EXPECT_EQ(token.stringValue, text);
  }
  // Two characters, and bytes that are none.
  for (const std::string_view wrong :
       {"'ab'", "'\xC3\xA9x'", "'\xC3'", "'\xA9'", "'\xC0\x80'",
        "'\xED\xA0\x80'", "'\xF4\x90\x80\x80'", "'\xFF'"})
    EXPECT_EQ(Lexer(wrong).nextToken().kind, TokenKind::Error) << wrong;
}

TEST(VlaceLexerTest, ATextNamesCharactersByTheirNumber) {
  Lexer lex(R"("caf\u00e9 \u20AC\n" "\\u0041")");
  EXPECT_EQ(lex.nextToken().stringValue, "caf\xC3\xA9 \xE2\x82\xAC\n");
  EXPECT_EQ(lex.nextToken().stringValue, "\\u0041");
  for (const std::string_view wrong :
       {R"("\u12")", R"("\u")", R"("\uzzzz")", R"("\ud800")"}) {
    const auto token = Lexer(wrong).nextToken();
    EXPECT_EQ(token.kind, TokenKind::Error) << wrong;
    EXPECT_NE(token.stringValue.find("four hexadecimal digits"),
              std::string::npos);
  }
}

} // namespace
