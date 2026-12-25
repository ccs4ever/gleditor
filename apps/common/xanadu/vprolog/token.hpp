/**
 * @file token.hpp
 * @brief Token definitions for Prolog on Vortex / Vlog.
 */
#ifndef COMMON_XANADU_VPROLOG_TOKEN_HPP
#define COMMON_XANADU_VPROLOG_TOKEN_HPP

#include <cstdint>
#include <string>
#include <string_view>

#include "common/xanadu/scanner_base.hpp"

namespace xanadu::vprolog {

using SourceLocation = ::xanadu::SourceLocation;

enum class TokenKind : std::uint8_t {
  EndOfFile,
  Error,

  // Identifiers & Literals
  Atom,           ///< Lowercase identifier or quoted atom (e.g. cat, 'foo bar')
  Variable,       ///< Uppercase identifier or underscore (e.g. X, _Var, _)
  IntegerLiteral, ///< e.g. 42, -5
  FloatLiteral,   ///< e.g. 3.14159
  StringLiteral,  ///< e.g. "text"
  CellReference,  ///< e.g. #42, a cell of the arena named by number
  Dimension,      ///< e.g. d.step, -d.step (shape_literal.hpp)

  // Delimiters
  OpenParen,    ///< "("
  CloseParen,   ///< ")"
  OpenBracket,  ///< "["
  CloseBracket, ///< "]"
  OpenBrace,    ///< "{"
  CloseBrace,   ///< "}"
  Comma,        ///< "," (conjunction)
  Dot,          ///< "." (clause / query terminator)
  Pipe,         ///< "|" (list head/tail divider)
  Semicolon,    ///< ";" (disjunction)

  // What a shape literal's rules use beside a dimension
  Colon,      ///< ":" (the value a rule links)
  Default,    ///< "?:" (the value a rule links where there is none)
  ColonEqual, ///< ":=" (VQL's computed dimension, refused by name)

  // Operators & Control
  Neck,           ///< ":-" (rule neck)
  Query,          ///< "?-" (query prompt)
  Cut,            ///< "!"
  Arrow,          ///< "->" (if-then)
  SoftArrow,      ///< "*->" (soft if-then)
  Not,            ///< "\+" (negation by failure)
  Equal,          ///< "=" (unification)
  NotEqual,       ///< "\=" (not unifiable)
  StrictEqual,    ///< "==" (identical)
  StrictNotEqual, ///< "\==" (not identical)
  OrderLess,      ///< "@<" (before in the standard order)
  OrderGreater,   ///< "@>" (after)
  OrderNotAfter,  ///< "@=<" (before or identical)
  OrderNotBefore, ///< "@>=" (after or identical)
  Univ,           ///< "=.." (univ decomposer)
  Is,             ///< "is" (arithmetic evaluation)
  EqualArith,     ///< "=:=" (arithmetic equal)
  NotEqualArith,  ///< "=\=" (arithmetic not equal)
  Less,           ///< "<"
  Greater,        ///< ">"
  LessEqual,      ///< "=<"
  GreaterEqual,   ///< ">="
  Plus,           ///< "+"
  Minus,          ///< "-"
  Star,           ///< "*"
  Slash,          ///< "/"
  IntDiv,         ///< "//"
  Mod,            ///< "mod"
  Rem,            ///< "rem"
  Power,          ///< "**"
  Caret,          ///< "^" (a power, or a variable bagof/3 leaves open)
  BitAnd,         ///< "/\"
  BitOr,          ///< "\/"
  BitShiftLeft,   ///< "<<"
  BitShiftRight,  ///< ">>"
};

struct Token {
  TokenKind kind{TokenKind::EndOfFile};
  std::string_view text;
  SourceLocation loc{};
  std::int64_t intValue{0};
  double floatValue{0.0};
  // NOLINTLINE
  std::string stringValue;

  [[nodiscard]] bool is(TokenKind k) const noexcept { return kind == k; }
};

[[nodiscard]] std::string_view tokenKindName(TokenKind kind) noexcept;

} // namespace xanadu::vprolog

#endif // COMMON_XANADU_VPROLOG_TOKEN_HPP
