/**
 * @file lexer.cpp
 * @brief Implementation of the Prolog tokenizer using ScannerBase.
 */
#include "common/xanadu/vprolog/lexer.hpp"

#include <bit>
#include <cctype>
#include <cstdint>
#include <limits>

#include "common/xanadu/shape_literal.hpp"
#include "common/xanadu/zigzag/dim_vector.hpp"

namespace xanadu::vprolog {

std::string_view tokenKindName(TokenKind kind) noexcept {
  switch (kind) {
  case TokenKind::EndOfFile:
    return "EOF";
  case TokenKind::Error:
    return "Error";
  case TokenKind::Atom:
    return "Atom";
  case TokenKind::Variable:
    return "Variable";
  case TokenKind::IntegerLiteral:
    return "Integer";
  case TokenKind::FloatLiteral:
    return "Float";
  case TokenKind::StringLiteral:
    return "String";
  case TokenKind::CellReference:
    return "CellReference";
  case TokenKind::Dimension:
    return "Dimension";
  case TokenKind::Colon:
    return ":";
  case TokenKind::Default:
    return "?:";
  case TokenKind::ColonEqual:
    return ":=";
  case TokenKind::OpenParen:
    return "(";
  case TokenKind::CloseParen:
    return ")";
  case TokenKind::OpenBracket:
    return "[";
  case TokenKind::CloseBracket:
    return "]";
  case TokenKind::OpenBrace:
    return "{";
  case TokenKind::CloseBrace:
    return "}";
  case TokenKind::Comma:
    return ",";
  case TokenKind::Dot:
    return ".";
  case TokenKind::Pipe:
    return "|";
  case TokenKind::Semicolon:
    return ";";
  case TokenKind::Neck:
    return ":-";
  case TokenKind::Query:
    return "?-";
  case TokenKind::Cut:
    return "!";
  case TokenKind::Arrow:
    return "->";
  case TokenKind::SoftArrow:
    return "*->";
  case TokenKind::Not:
    return "\\+";
  case TokenKind::Equal:
    return "=";
  case TokenKind::NotEqual:
    return "\\=";
  case TokenKind::StrictEqual:
    return "==";
  case TokenKind::StrictNotEqual:
    return "\\==";
  case TokenKind::OrderLess:
    return "@<";
  case TokenKind::OrderGreater:
    return "@>";
  case TokenKind::OrderNotAfter:
    return "@=<";
  case TokenKind::OrderNotBefore:
    return "@>=";
  case TokenKind::Univ:
    return "=..";
  case TokenKind::Is:
    return "is";
  case TokenKind::EqualArith:
    return "=:=";
  case TokenKind::NotEqualArith:
    return "=\\=";
  case TokenKind::Less:
    return "<";
  case TokenKind::Greater:
    return ">";
  case TokenKind::LessEqual:
    return "=<";
  case TokenKind::GreaterEqual:
    return ">=";
  case TokenKind::Plus:
    return "+";
  case TokenKind::Minus:
    return "-";
  case TokenKind::Star:
    return "*";
  case TokenKind::Slash:
    return "/";
  case TokenKind::IntDiv:
    return "//";
  case TokenKind::Mod:
    return "mod";
  case TokenKind::Rem:
    return "rem";
  case TokenKind::Power:
    return "**";
  case TokenKind::Caret:
    return "^";
  case TokenKind::BitAnd:
    return "/\\";
  case TokenKind::BitOr:
    return "\\/";
  case TokenKind::BitShiftLeft:
    return "<<";
  case TokenKind::BitShiftRight:
    return ">>";
  }
  return "Unknown";
}

Lexer::Lexer(std::string_view source) : ScannerBase(source) {}

void Lexer::skipWhitespaceAndComments() {
  while (pos_ < source_.size()) {
    char c = peekChar().value();
    if (std::isspace(static_cast<unsigned char>(c))) {
      advanceChar();
      continue;
    }

    // Line comment: % ...
    if (c == '%') {
      advanceChar();
      while (pos_ < source_.size() && peekChar() != '\n') {
        advanceChar();
      }
      continue;
    }

    // Block comment: /* ... */
    if (c == '/' && peekChar(1) == '*') {
      advanceChar();
      advanceChar();
      while (pos_ < source_.size()) {
        if (peekChar() == '*' && peekChar(1) == '/') {
          advanceChar();
          advanceChar();
          break;
        }
        advanceChar();
      }
      continue;
    }

    break;
  }
}

Token Lexer::peekToken() {
  if (!hasPeeked_) {
    peekedToken_ = nextToken();
    hasPeeked_   = true;
  }
  return peekedToken_;
}

std::vector<Token> Lexer::tokenizeAll() {
  std::vector<Token> tokens;
  while (true) {
    Token tok = nextToken();
    tokens.push_back(tok);
    if (tok.is(TokenKind::EndOfFile) || tok.is(TokenKind::Error)) {
      break;
    }
  }
  return tokens;
}

Token Lexer::nextToken() {
  if (hasPeeked_) {
    hasPeeked_ = false;
    return peekedToken_;
  }

  skipWhitespaceAndComments();

  if (pos_ >= source_.size()) {
    return Token{
        .kind = TokenKind::EndOfFile, .text = {}, .loc = currentLocation()};
  }

  const SourceLocation startLoc = currentLocation();
  const std::size_t startPos    = pos_;
  if (const auto length = dimensionLiteralLength(source_.substr(pos_));
      length != 0) {
    while (pos_ < startPos + length) advanceChar();
    return Token{.kind = TokenKind::Dimension,
                 .text = source_.substr(startPos, length),
                 .loc  = startLoc};
  }
  const char c = advanceChar().value();

  // Delimiters
  switch (c) {
  case '(':
    return Token{.kind = TokenKind::OpenParen,
                 .text = source_.substr(startPos, 1),
                 .loc  = startLoc};
  case ')':
    return Token{.kind = TokenKind::CloseParen,
                 .text = source_.substr(startPos, 1),
                 .loc  = startLoc};
  case '[':
    if (match(']')) {
      return Token{.kind        = TokenKind::Atom,
                   .text        = source_.substr(startPos, 2),
                   .loc         = startLoc,
                   .stringValue = "[]"};
    }
    return Token{.kind = TokenKind::OpenBracket,
                 .text = source_.substr(startPos, 1),
                 .loc  = startLoc};
  case ']':
    return Token{.kind = TokenKind::CloseBracket,
                 .text = source_.substr(startPos, 1),
                 .loc  = startLoc};
  case '{':
    return Token{.kind = TokenKind::OpenBrace,
                 .text = source_.substr(startPos, 1),
                 .loc  = startLoc};
  case '}':
    return Token{.kind = TokenKind::CloseBrace,
                 .text = source_.substr(startPos, 1),
                 .loc  = startLoc};
  case ',':
    return Token{.kind = TokenKind::Comma,
                 .text = source_.substr(startPos, 1),
                 .loc  = startLoc};
  case ';':
    return Token{.kind = TokenKind::Semicolon,
                 .text = source_.substr(startPos, 1),
                 .loc  = startLoc};
  case '|':
    return Token{.kind = TokenKind::Pipe,
                 .text = source_.substr(startPos, 1),
                 .loc  = startLoc};
  case '!':
    return Token{.kind = TokenKind::Cut,
                 .text = source_.substr(startPos, 1),
                 .loc  = startLoc};
  case '.':
    if (peekIsDigit()) {
      backupChar();
      auto numRes = scanNumberLiteral();
      if (!numRes) {
        return Token{.kind        = TokenKind::Error,
                     .text        = source_.substr(startPos, pos_ - startPos),
                     .loc         = startLoc,
                     .stringValue = numRes.error()};
      }
      return Token{.kind       = TokenKind::FloatLiteral,
                   .text       = numRes->text,
                   .loc        = startLoc,
                   .floatValue = numRes->floatValue};
    }
    return Token{.kind = TokenKind::Dot,
                 .text = source_.substr(startPos, 1),
                 .loc  = startLoc};
  case ':':
    if (match('-')) {
      return Token{.kind = TokenKind::Neck,
                   .text = source_.substr(startPos, 2),
                   .loc  = startLoc};
    }
    if (match('=')) {
      return Token{.kind = TokenKind::ColonEqual,
                   .text = source_.substr(startPos, 2),
                   .loc  = startLoc};
    }
    return Token{.kind = TokenKind::Colon,
                 .text = source_.substr(startPos, 1),
                 .loc  = startLoc};
  case '?':
    if (match('-')) {
      return Token{.kind = TokenKind::Query,
                   .text = source_.substr(startPos, 2),
                   .loc  = startLoc};
    }
    if (match(':')) {
      return Token{.kind = TokenKind::Default,
                   .text = source_.substr(startPos, 2),
                   .loc  = startLoc};
    }
    break;
  case '-':
    if (match('>')) {
      return Token{.kind = TokenKind::Arrow,
                   .text = source_.substr(startPos, 2),
                   .loc  = startLoc};
    }
    return Token{.kind = TokenKind::Minus,
                 .text = source_.substr(startPos, 1),
                 .loc  = startLoc};
  case '+':
    return Token{.kind = TokenKind::Plus,
                 .text = source_.substr(startPos, 1),
                 .loc  = startLoc};
  case '*':
    if (match('*')) {
      return Token{.kind = TokenKind::Power,
                   .text = source_.substr(startPos, 2),
                   .loc  = startLoc};
    }
    if (match('-')) {
      if (match('>')) {
        return Token{.kind = TokenKind::SoftArrow,
                     .text = source_.substr(startPos, 3),
                     .loc  = startLoc};
      }
      backupChar();
    }
    return Token{.kind = TokenKind::Star,
                 .text = source_.substr(startPos, 1),
                 .loc  = startLoc};
  case '/':
    if (match('/')) {
      return Token{.kind = TokenKind::IntDiv,
                   .text = source_.substr(startPos, 2),
                   .loc  = startLoc};
    }
    if (match('\\')) {
      return Token{.kind = TokenKind::BitAnd,
                   .text = source_.substr(startPos, 2),
                   .loc  = startLoc};
    }
    return Token{.kind = TokenKind::Slash,
                 .text = source_.substr(startPos, 1),
                 .loc  = startLoc};
  case '\\':
    if (match('+')) {
      return Token{.kind = TokenKind::Not,
                   .text = source_.substr(startPos, 2),
                   .loc  = startLoc};
    }
    if (match('/')) {
      return Token{.kind = TokenKind::BitOr,
                   .text = source_.substr(startPos, 2),
                   .loc  = startLoc};
    }
    if (match('=')) {
      if (match('=')) {
        return Token{.kind = TokenKind::StrictNotEqual,
                     .text = source_.substr(startPos, 3),
                     .loc  = startLoc};
      }
      return Token{.kind = TokenKind::NotEqual,
                   .text = source_.substr(startPos, 2),
                   .loc  = startLoc};
    }
    break;
  case '=':
    if (match('.')) {
      if (match('.')) {
        return Token{.kind = TokenKind::Univ,
                     .text = source_.substr(startPos, 3),
                     .loc  = startLoc};
      }
      // backtrack '.'
      backupChar();
    } else if (match('=')) {
      return Token{.kind = TokenKind::StrictEqual,
                   .text = source_.substr(startPos, 2),
                   .loc  = startLoc};
    } else if (match(':')) {
      if (match('=')) {
        return Token{.kind = TokenKind::EqualArith,
                     .text = source_.substr(startPos, 3),
                     .loc  = startLoc};
      }
      backupChar();
    } else if (match('\\')) {
      if (match('=')) {
        return Token{.kind = TokenKind::NotEqualArith,
                     .text = source_.substr(startPos, 3),
                     .loc  = startLoc};
      }
      backupChar();
    } else if (match('<')) {
      return Token{.kind = TokenKind::LessEqual,
                   .text = source_.substr(startPos, 2),
                   .loc  = startLoc};
    }
    return Token{.kind = TokenKind::Equal,
                 .text = source_.substr(startPos, 1),
                 .loc  = startLoc};
  case '^':
    return Token{.kind = TokenKind::Caret,
                 .text = source_.substr(startPos, 1),
                 .loc  = startLoc};
  case '@': {
    const auto order = [&](const TokenKind kind, const std::size_t length) {
      return Token{.kind = kind,
                   .text = source_.substr(startPos, length),
                   .loc  = startLoc};
    };
    if (match('<')) return order(TokenKind::OrderLess, 2);
    if (match('>'))
      return match('=') ? order(TokenKind::OrderNotBefore, 3)
                        : order(TokenKind::OrderGreater, 2);
    if (match('=')) {
      if (match('<')) return order(TokenKind::OrderNotAfter, 3);
      backupChar();
    }
    break;
  }
  case '<':
    if (match('<')) {
      return Token{.kind = TokenKind::BitShiftLeft,
                   .text = source_.substr(startPos, 2),
                   .loc  = startLoc};
    }
    if (match('=')) {
      return Token{.kind = TokenKind::LessEqual,
                   .text = source_.substr(startPos, 2),
                   .loc  = startLoc};
    }
    return Token{.kind = TokenKind::Less,
                 .text = source_.substr(startPos, 1),
                 .loc  = startLoc};
  case '>':
    if (match('>')) {
      return Token{.kind = TokenKind::BitShiftRight,
                   .text = source_.substr(startPos, 2),
                   .loc  = startLoc};
    }
    if (match('=')) {
      return Token{.kind = TokenKind::GreaterEqual,
                   .text = source_.substr(startPos, 2),
                   .loc  = startLoc};
    }
    return Token{.kind = TokenKind::Greater,
                 .text = source_.substr(startPos, 1),
                 .loc  = startLoc};
  default:
    // Every character not one of the delimiters/operators above falls
    // through to the checks below (quoted atoms, numbers, identifiers, ...).
    break;
  }

  if (c == '\'' || c == '"') return scanQuoted(c, startLoc);

  // Cell reference literal: '#' then decimal digits. Prolog gives '#' no
  // meaning of its own (it is neither an operator nor a comment character in
  // this dialect), so the spelling is the one every other front end prints.
  if (c == '#') {
    std::int64_t cell = 0;
    bool any          = false;
    bool overflow     = false;
    while (pos_ < source_.size() &&
           std::isdigit(static_cast<unsigned char>(peekChar().value()))) {
      const int digit = advanceChar().value() - '0';
      any             = true;
      if (cell > (std::numeric_limits<zigzag::CellRef>::max() - digit) / 10)
        overflow = true;
      else
        cell = cell * 10 + digit;
    }
    if (!any || overflow) {
      return Token{.kind        = TokenKind::Error,
                   .text        = source_.substr(startPos, pos_ - startPos),
                   .loc         = startLoc,
                   .stringValue = any ? "Cell reference is out of range"
                                      : "Expected a cell number after '#'"};
    }
    return Token{.kind     = TokenKind::CellReference,
                 .text     = source_.substr(startPos, pos_ - startPos),
                 .loc      = startLoc,
                 .intValue = cell};
  }

  // Character code: 0'a is the number 97.
  if (c == '0' && match('\'')) return scanCharacterCode(startLoc);

  // Numbers
  if (std::isdigit(static_cast<unsigned char>(c))) {
    backupChar();
    auto numRes = scanNumberLiteral();
    if (!numRes) {
      return Token{.kind        = TokenKind::Error,
                   .text        = source_.substr(startPos, pos_ - startPos),
                   .loc         = startLoc,
                   .stringValue = numRes.error()};
    }
    if (numRes->isFloat) {
      return Token{.kind       = TokenKind::FloatLiteral,
                   .text       = numRes->text,
                   .loc        = startLoc,
                   .floatValue = numRes->floatValue};
    }
    return Token{.kind     = TokenKind::IntegerLiteral,
                 .text     = numRes->text,
                 .loc      = startLoc,
                 .intValue = numRes->intValue};
  }

  // Variables and Atoms
  if (std::isalpha(static_cast<unsigned char>(c)) || c == '_') {
    backupChar();
    return scanIdentifierOrKeyword();
  }

  return Token{.kind        = TokenKind::Error,
               .text        = source_.substr(startPos, 1),
               .loc         = startLoc,
               .stringValue = "Unexpected character"};
}

Token Lexer::scanQuoted(const char quote, const SourceLocation startLoc) {
  std::string value;
  while (true) {
    auto part       = scanQuotedString(quote);
    const auto text = source_.substr(startLoc.offset, pos_ - startLoc.offset);
    if (!part.success)
      return Token{.kind        = TokenKind::Error,
                   .text        = text,
                   .loc         = startLoc,
                   .stringValue = std::move(part.errorMessage)};
    value += part.value;
    // Two quotes stand for one inside quotes: what follows is more of it.
    if (!match(quote))
      return Token{.kind        = quote == '"' ? TokenKind::StringLiteral
                                               : TokenKind::Atom,
                   .text        = text,
                   .loc         = startLoc,
                   .stringValue = std::move(value)};
    value += quote;
  }
}

Token Lexer::scanCharacterCode(const SourceLocation startLoc) {
  const auto token = [&](const TokenKind kind) {
    return Token{.kind = kind,
                 .text =
                     source_.substr(startLoc.offset, pos_ - startLoc.offset),
                 .loc = startLoc};
  };
  const auto refuse = [&](const std::string_view why) {
    auto refused        = token(TokenKind::Error);
    refused.stringValue = why;
    return refused;
  };
  const auto first = advanceChar();
  if (!first) return refuse("Expected a character after 0'");
  auto code = static_cast<std::uint32_t>(static_cast<unsigned char>(*first));
  if (*first == '\\') {
    const auto letter = advanceChar();
    if (!letter) return refuse("Expected a character after 0'\\");
    code = static_cast<unsigned char>(unescaped(*letter));
  } else if (*first == '\'') {
    // As inside quotes, the quote is written twice.
    if (!match('\'')) return refuse("The code of a quote is written 0'''");
  } else if (code >= 0x80) {
    // The lead byte's high ones count the bytes of a UTF-8 character.
    const auto length = static_cast<std::size_t>(
        std::countl_one(static_cast<unsigned char>(code)));
    if (length < 2 || length > 4)
      return refuse("Expected a character after 0'");
    code &= 0x7FU >> length;
    for (std::size_t i = 1; i < length; ++i) {
      const auto next = advanceChar();
      const auto byte = static_cast<unsigned char>(next.value_or('\0'));
      if (std::countl_one(byte) != 1)
        return refuse("Expected a character after 0'");
      code = (code << 6U) | (byte & 0x3FU);
    }
  }
  auto number     = token(TokenKind::IntegerLiteral);
  number.intValue = code;
  return number;
}

Token Lexer::scanIdentifierOrKeyword() {
  const SourceLocation startLoc = currentLocation();
  const std::size_t startPos    = pos_;
  char first                    = advanceChar().value();

  while (pos_ < source_.size()) {
    char c = peekChar().value();
    if (std::isalnum(static_cast<unsigned char>(c)) || c == '_') {
      advanceChar();
    } else {
      break;
    }
  }

  std::string_view identText = source_.substr(startPos, pos_ - startPos);

  // Variables start with uppercase A-Z or underscore _
  if (std::isupper(static_cast<unsigned char>(first)) || first == '_') {
    return Token{.kind        = TokenKind::Variable,
                 .text        = identText,
                 .loc         = startLoc,
                 .stringValue = std::string(identText)};
  }

  // Keywords / built-in operator atoms
  if (identText == "is") {
    return Token{.kind        = TokenKind::Is,
                 .text        = identText,
                 .loc         = startLoc,
                 .stringValue = "is"};
  }
  if (identText == "mod") {
    return Token{.kind        = TokenKind::Mod,
                 .text        = identText,
                 .loc         = startLoc,
                 .stringValue = "mod"};
  }
  if (identText == "rem") {
    return Token{.kind        = TokenKind::Rem,
                 .text        = identText,
                 .loc         = startLoc,
                 .stringValue = "rem"};
  }

  // Standard atoms
  return Token{.kind        = TokenKind::Atom,
               .text        = identText,
               .loc         = startLoc,
               .stringValue = std::string(identText)};
}

} // namespace xanadu::vprolog
