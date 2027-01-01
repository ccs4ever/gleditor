/**
 * @file parser.hpp
 * @brief Recursive-descent Pratt parser for ISO-style Prolog.
 */
#ifndef COMMON_XANADU_VPROLOG_PARSER_HPP
#define COMMON_XANADU_VPROLOG_PARSER_HPP

#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "common/xanadu/vprolog/ast.hpp"
#include "common/xanadu/vprolog/lexer.hpp"

namespace xanadu::vprolog {

class ParseError : public std::runtime_error {
public:
  ParseError(std::string_view message, SourceLocation loc);

  [[nodiscard]] const SourceLocation &location() const noexcept { return loc_; }

private:
  SourceLocation loc_;
};

class Parser {
public:
  explicit Parser(std::string_view source);
  explicit Parser(Lexer lexer);

  /// Parses an entire Prolog source text into a Program of clauses.
  Program parseProgram();

  /// Parses a single clause, fact, rule, or query ended by '.'.
  Clause parseClause();

  /// Parses an isolated term with given maximum precedence (default 1200).
  Term parseTerm(int maxPrecedence = 1200);

  /// Checks if parser has reached the end of file.
  [[nodiscard]] bool isAtEnd();

private:
  /// The operators after @p left, of at most @p maxPrecedence. @p priority is
  /// that of the operator @p left was made with, 0 for a term of none: an
  /// operator takes a left side only up to its own (xfx and xfy: below it).
  Term parseInfix(Term left, int priority, int maxPrecedence);
  Term parsePrimary();
  Term parseList();
  Term parseParenthesized();
  std::vector<Term> parseArgumentList();
  struct ShapeSyntax; ///< shape_literal.hpp's Syntax over this parser
  /// Whether the braces just opened hold a shape: an item of theirs opens with
  /// a dimension or a wildcard. `{A, B}` stays the term it is.
  [[nodiscard]] bool inShape() const;
  Term parseShape();
  Term dimensionTerm(const Token &token);

  Token advance();
  Token peek();
  Token expect(TokenKind kind, std::string_view errMsg);
  bool match(TokenKind kind);

  Lexer lexer_;
};

} // namespace xanadu::vprolog

#endif // COMMON_XANADU_VPROLOG_PARSER_HPP
