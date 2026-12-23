/**
 * @file parser_epistemic.cpp
 * @brief P19.4 epistemic query syntax (`believes [Modifier] ... [with
 *        uncertainty: ?v]` and `for believes [Modifier] ...`) with contextual
 *        modifier disambiguation.
 */
#include "common/xanadu/vagent/runtime/parser.hpp"

#include <utility>

namespace xanadu::vagent::runtime {

std::optional<QueryModifier> Parser::parseQueryModifier() {
  if (!at(TokenKind::Identifier)) return std::nullopt;
  std::optional<QueryModifier> mod;
  if (cur().text == "truest") {
    mod = QueryModifier::Truest;
  } else if (cur().text == "ranked") {
    mod = QueryModifier::Ranked;
  } else if (cur().text == "consensus") {
    mod = QueryModifier::Consensus;
  } else {
    return std::nullopt;
  }
  // Contextual modifier: only a modifier when immediately followed by a
  // predicate term `Ident(...)`, so `believes truest(?x)` still parses
  // `truest` as the predicate name.
  if (peek(1).kind != TokenKind::Identifier ||
      peek(2).kind != TokenKind::OpenParen) {
    return std::nullopt;
  }
  advance();
  return mod;
}

ExprPtr Parser::parseBelieves() {
  const SourceLocation loc = expect(TokenKind::Believes, "'believes'").loc;
  EBelieves b;
  b.modifier = parseQueryModifier();
  b.term     = parseTerm();
  if (atWord("from") && !breaksLine()) {
    advance();
    b.from = parsePostfix();
  }
  if (atWord("with") && !breaksLine() &&
      peek(1).kind == TokenKind::Identifier && peek(1).text == "uncertainty") {
    advance();
    advance();
    expect(TokenKind::Colon, "':' after 'with uncertainty'");
    expect(TokenKind::QuestionMark, "'?' before uncertainty variable");
    b.uncertaintyVar = expectName("an uncertainty variable after '?'");
  }
  return std::make_unique<Expr>(std::move(b), loc);
}

void Parser::parseForBelieves(EFor &f) {
  f.believesModifier = parseQueryModifier();
  f.believesTerm     = parseTerm();
  if (atWord("from") && !breaksLine()) {
    advance();
    f.believesFrom = parsePostfix();
  }
}

} // namespace xanadu::vagent::runtime
