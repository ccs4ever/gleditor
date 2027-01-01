/**
 * @file parser.cpp
 * @brief Implementation of the Prolog Pratt parser.
 */
#include "common/xanadu/vprolog/parser.hpp"

#include <initializer_list>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "common/xanadu/scalar.hpp"
#include "common/xanadu/shape_literal.hpp"

namespace xanadu::vprolog {

ParseError::ParseError(std::string_view message, SourceLocation loc)
    : std::runtime_error(std::string(message) + " at line " +
                         std::to_string(loc.line) + ", col " +
                         std::to_string(loc.column)),
      loc_(loc) {}

namespace {

enum class Assoc {
  XFX, // non-associative infix
  XFY, // right-associative infix
  YFX, // left-associative infix
  FX,  // non-associative prefix
  FY,  // associative prefix
};

struct InfixOp {
  int prec;
  Assoc assoc;
  std::string_view name;
};

struct PrefixOp {
  int prec;
  Assoc assoc;
  std::string_view name;
};

std::optional<InfixOp> getInfixOp(TokenKind kind) {
  switch (kind) {
  case TokenKind::Neck:
    return InfixOp{.prec = 1200, .assoc = Assoc::XFX, .name = ":-"};
  case TokenKind::Semicolon:
    return InfixOp{.prec = 1100, .assoc = Assoc::XFY, .name = ";"};
  case TokenKind::Arrow:
    return InfixOp{.prec = 1050, .assoc = Assoc::XFY, .name = "->"};
  case TokenKind::SoftArrow:
    return InfixOp{.prec = 1050, .assoc = Assoc::XFY, .name = "*->"};
  case TokenKind::Comma:
    return InfixOp{.prec = 1000, .assoc = Assoc::XFY, .name = ","};
  case TokenKind::Equal:
    return InfixOp{.prec = 700, .assoc = Assoc::XFX, .name = "="};
  case TokenKind::NotEqual:
    return InfixOp{.prec = 700, .assoc = Assoc::XFX, .name = "\\="};
  case TokenKind::StrictEqual:
    return InfixOp{.prec = 700, .assoc = Assoc::XFX, .name = "=="};
  case TokenKind::StrictNotEqual:
    return InfixOp{.prec = 700, .assoc = Assoc::XFX, .name = "\\=="};
  case TokenKind::OrderLess:
    return InfixOp{.prec = 700, .assoc = Assoc::XFX, .name = "@<"};
  case TokenKind::OrderGreater:
    return InfixOp{.prec = 700, .assoc = Assoc::XFX, .name = "@>"};
  case TokenKind::OrderNotAfter:
    return InfixOp{.prec = 700, .assoc = Assoc::XFX, .name = "@=<"};
  case TokenKind::OrderNotBefore:
    return InfixOp{.prec = 700, .assoc = Assoc::XFX, .name = "@>="};
  case TokenKind::Univ:
    return InfixOp{.prec = 700, .assoc = Assoc::XFX, .name = "=.."};
  case TokenKind::Is:
    return InfixOp{.prec = 700, .assoc = Assoc::XFX, .name = "is"};
  case TokenKind::EqualArith:
    return InfixOp{.prec = 700, .assoc = Assoc::XFX, .name = "=:="};
  case TokenKind::NotEqualArith:
    return InfixOp{.prec = 700, .assoc = Assoc::XFX, .name = "=\\="};
  case TokenKind::Less:
    return InfixOp{.prec = 700, .assoc = Assoc::XFX, .name = "<"};
  case TokenKind::Greater:
    return InfixOp{.prec = 700, .assoc = Assoc::XFX, .name = ">"};
  case TokenKind::LessEqual:
    return InfixOp{.prec = 700, .assoc = Assoc::XFX, .name = "=<"};
  case TokenKind::GreaterEqual:
    return InfixOp{.prec = 700, .assoc = Assoc::XFX, .name = ">="};
  case TokenKind::Plus:
    return InfixOp{.prec = 500, .assoc = Assoc::YFX, .name = "+"};
  case TokenKind::Minus:
    return InfixOp{.prec = 500, .assoc = Assoc::YFX, .name = "-"};
  case TokenKind::BitAnd:
    return InfixOp{.prec = 500, .assoc = Assoc::YFX, .name = "/\\"};
  case TokenKind::BitOr:
    return InfixOp{.prec = 500, .assoc = Assoc::YFX, .name = "\\/"};
  case TokenKind::Star:
    return InfixOp{.prec = 400, .assoc = Assoc::YFX, .name = "*"};
  case TokenKind::Slash:
    return InfixOp{.prec = 400, .assoc = Assoc::YFX, .name = "/"};
  case TokenKind::IntDiv:
    return InfixOp{.prec = 400, .assoc = Assoc::YFX, .name = "//"};
  case TokenKind::Mod:
    return InfixOp{.prec = 400, .assoc = Assoc::YFX, .name = "mod"};
  case TokenKind::Rem:
    return InfixOp{.prec = 400, .assoc = Assoc::YFX, .name = "rem"};
  case TokenKind::BitShiftLeft:
    return InfixOp{.prec = 400, .assoc = Assoc::YFX, .name = "<<"};
  case TokenKind::BitShiftRight:
    return InfixOp{.prec = 400, .assoc = Assoc::YFX, .name = ">>"};
  case TokenKind::Power:
    return InfixOp{.prec = 200, .assoc = Assoc::XFX, .name = "**"};
  case TokenKind::Caret:
    return InfixOp{.prec = 200, .assoc = Assoc::XFY, .name = "^"};
  default:
    return std::nullopt;
  }
}

std::optional<PrefixOp> getPrefixOp(TokenKind kind) {
  switch (kind) {
  case TokenKind::Neck:
    return PrefixOp{.prec = 1200, .assoc = Assoc::FX, .name = ":-"};
  case TokenKind::Query:
    return PrefixOp{.prec = 1200, .assoc = Assoc::FX, .name = "?-"};
  case TokenKind::Not:
    return PrefixOp{.prec = 900, .assoc = Assoc::FY, .name = "\\+"};
  case TokenKind::Minus:
    return PrefixOp{.prec = 200, .assoc = Assoc::FY, .name = "-"};
  case TokenKind::Plus:
    return PrefixOp{.prec = 200, .assoc = Assoc::FY, .name = "+"};
  default:
    return std::nullopt;
  }
}

/// Whether @p kind ends a term, so that an operator before it stands alone:
/// the `<` of compare(<, X, Y).
bool endsTerm(const TokenKind kind) {
  return kind == TokenKind::Comma || kind == TokenKind::CloseParen ||
         kind == TokenKind::CloseBracket || kind == TokenKind::CloseBrace ||
         kind == TokenKind::Pipe || kind == TokenKind::Dot ||
         kind == TokenKind::EndOfFile;
}

void extractConjunction(const Term &t, std::vector<Term> &out) {
  if (const auto *comp = t.asCompound()) {
    if (comp->functor == "," && comp->args.size() == 2) {
      extractConjunction(comp->args[0], out);
      extractConjunction(comp->args[1], out);
      return;
    }
  }
  out.push_back(t);
}

} // namespace

Parser::Parser(std::string_view source) : lexer_(source) {}
Parser::Parser(Lexer lexer) : lexer_(std::move(lexer)) {}

Token Parser::advance() { return lexer_.nextToken(); }
Token Parser::peek() { return lexer_.peekToken(); }

bool Parser::isAtEnd() { return peek().is(TokenKind::EndOfFile); }

Token Parser::expect(TokenKind kind, std::string_view errMsg) {
  Token tok = advance();
  if (tok.kind != kind) {
    throw ParseError(errMsg, tok.loc);
  }
  return tok;
}

bool Parser::match(TokenKind kind) {
  if (peek().kind == kind) {
    advance();
    return true;
  }
  return false;
}

Program Parser::parseProgram() {
  Program prog;
  while (!isAtEnd()) {
    prog.clauses.push_back(parseClause());
  }
  return prog;
}

Clause Parser::parseClause() {
  SourceLocation startLoc = peek().loc;

  if (match(TokenKind::Query)) {
    Term bodyTerm = parseTerm(1200);
    expect(TokenKind::Dot, "Expected '.' after query");
    std::vector<Term> body;
    extractConjunction(bodyTerm, body);
    return Clause{.head        = Term(),
                  .body        = std::move(body),
                  .isQuery     = true,
                  .isDirective = false,
                  .loc         = startLoc};
  }

  if (peek().is(TokenKind::Neck)) {
    advance();
    Term bodyTerm = parseTerm(1200);
    expect(TokenKind::Dot, "Expected '.' after directive");
    std::vector<Term> body;
    extractConjunction(bodyTerm, body);
    return Clause{.head        = Term(),
                  .body        = std::move(body),
                  .isQuery     = false,
                  .isDirective = true,
                  .loc         = startLoc};
  }

  Term expr = parseTerm(1200);
  expect(TokenKind::Dot, "Expected '.' at end of clause");

  if (const auto *comp = expr.asCompound()) {
    if (comp->functor == ":-" && comp->args.size() == 2) {
      std::vector<Term> body;
      extractConjunction(comp->args[1], body);
      return Clause{.head        = comp->args[0],
                    .body        = std::move(body),
                    .isQuery     = false,
                    .isDirective = false,
                    .loc         = startLoc};
    }
  }

  // Fact
  return Clause{.head        = std::move(expr),
                .body        = {},
                .isQuery     = false,
                .isDirective = false,
                .loc         = startLoc};
}

Term Parser::parseTerm(int maxPrecedence) {
  Token tok = peek();

  // Prefix operator check
  auto prefOp = getPrefixOp(tok.kind);
  Term left;
  int priority = 0;
  if (prefOp && prefOp->prec <= maxPrecedence) {
    advance();
    if (endsTerm(peek().kind)) return Term(Atom{std::string(prefOp->name)});
    int rightPrec =
        (prefOp->assoc == Assoc::FY) ? prefOp->prec : prefOp->prec - 1;
    priority = prefOp->prec;
    Term operand;
    if ((tok.is(TokenKind::Minus) || tok.is(TokenKind::Plus)) &&
        peek().is(TokenKind::OpenParen) &&
        tok.loc.offset + tok.text.size() == peek().loc.offset) {
      advance();
      auto args = parseArgumentList();
      expect(TokenKind::CloseParen, "Expected ')' after arguments");
      // `-(1, 2)` is the operator's name with its arguments.
      if (args.size() != 1)
        return parseInfix(Term(Compound{.functor = std::string(prefOp->name),
                                        .args    = std::move(args)}),
                          0, maxPrecedence);
      operand  = std::move(args.front());
      priority = 0;
    } else {
      operand = parseTerm(rightPrec);
    }
    // `-4` is a negative number, as in ISO Prolog, not the compound -(4): the
    // lowered arithmetic reads a variable's value as a number, and a compound
    // bound to it (classify(-42, C), N < 0) would never compare.
    if (const auto *const literal = operand.asNumber();
        literal != nullptr && prefOp->name == "-") {
      left     = Term(literal->isFloat() ? Number{.value = -literal->asFloat()}
                                         : Number{.value = -literal->asInt()});
      priority = 0;
    } else {
      left = Term(
          Compound{.functor = std::string(prefOp->name), .args = {operand}});
    }
  } else {
    left = parsePrimary();
  }

  return parseInfix(std::move(left), priority, maxPrecedence);
}

Term Parser::parseInfix(Term left, int priority, const int maxPrecedence) {
  while (true) {
    Token nextTok = peek();
    auto infOp    = getInfixOp(nextTok.kind);
    if (!infOp || infOp->prec > maxPrecedence) {
      break;
    }
    // No operator further out can take it either: its left side would hold
    // this one.
    if (priority > (infOp->assoc == Assoc::YFX ? infOp->prec : infOp->prec - 1))
      throw ParseError("'" + std::string(infOp->name) +
                           "' cannot follow an operator of its own priority "
                           "or a wider one; put brackets around one side",
                       nextTok.loc);

    advance(); // Consume operator

    int rightPrec = 0;
    if (infOp->assoc == Assoc::XFY) {
      rightPrec = infOp->prec;
    } else {
      rightPrec = infOp->prec - 1;
    }

    Term right = parseTerm(rightPrec);
    left       = Term(
        Compound{.functor = std::string(infOp->name), .args = {left, right}});
    priority = infOp->prec;
  }

  return left;
}

Term Parser::parsePrimary() {
  Token tok = advance();

  switch (tok.kind) {
  case TokenKind::Variable:
    return Term(Var{.name        = std::string(tok.stringValue),
                    .isAnonymous = (tok.stringValue == "_")});
  case TokenKind::Atom: {
    // Check if directly followed by '(' without whitespace
    if (peek().is(TokenKind::OpenParen) &&
        (tok.loc.offset + tok.text.size() == peek().loc.offset)) {
      advance(); // Consume '('
      std::vector<Term> args = parseArgumentList();
      expect(TokenKind::CloseParen, "Expected ')' after arguments");
      return Term(Compound{.functor = std::string(tok.stringValue),
                           .args    = std::move(args)});
    }
    return Term(Atom{std::string(tok.stringValue)});
  }
  case TokenKind::IntegerLiteral:
    return Term(Number{tok.intValue});
  case TokenKind::FloatLiteral:
    return Term(Number{tok.floatValue});
  case TokenKind::CellReference:
    return Term(Reference{static_cast<std::uint32_t>(tok.intValue)});
  case TokenKind::StringLiteral:
    return Term(String{std::string(tok.stringValue)});
  case TokenKind::Cut:
    return Term(Atom{"!"});
  case TokenKind::OpenBracket:
    return parseList();
  case TokenKind::OpenParen:
    return parseParenthesized();
  case TokenKind::Dimension:
    return dimensionTerm(tok);
  case TokenKind::OpenBrace: {
    if (inShape()) return parseShape();
    Term inner = parseTerm(1200);
    expect(TokenKind::CloseBrace, "Expected '}' after block term");
    return Term(Compound{.functor = "{}", .args = {inner}});
  }
  default:
    // An operator as an atom or by its name with arguments: maplist(<, L),
    // +(1, 2).
    if (tok.kind != TokenKind::Comma &&
        (getInfixOp(tok.kind) || getPrefixOp(tok.kind))) {
      const std::string name{tokenKindName(tok.kind)};
      if (peek().is(TokenKind::OpenParen) &&
          tok.loc.offset + tok.text.size() == peek().loc.offset) {
        advance();
        auto args = parseArgumentList();
        expect(TokenKind::CloseParen, "Expected ')' after arguments");
        return Term(Compound{.functor = name, .args = std::move(args)});
      }
      if (endsTerm(peek().kind)) return Term(Atom{name});
    }
    throw ParseError(std::string("Unexpected token '") + std::string(tok.text) +
                         "'",
                     tok.loc);
  }
}

// -- Shape literals ----------------------------------------------------------

struct Parser::ShapeSyntax {
  using Expr  = Term;
  using Error = ParseError;

  Parser &parser;
  SourceLocation loc;

  bool take(const ShapeMark mark) {
    switch (mark) {
    case ShapeMark::All:
      return take({TokenKind::Star});
    case ShapeMark::Nothing:
      return take({TokenKind::Cut, TokenKind::Star});
    case ShapeMark::Not:
      return take({TokenKind::Cut});
    case ShapeMark::Value:
      return take({TokenKind::Colon});
    case ShapeMark::Default:
      return take({TokenKind::Default});
    case ShapeMark::Computed:
      return take({TokenKind::ColonEqual});
    case ShapeMark::Pivot:
      return take({TokenKind::LessEqual, TokenKind::Greater});
    }
    return false;
  }
  std::optional<std::string> dimension() {
    if (!parser.peek().is(TokenKind::Dimension)) return std::nullopt;
    return std::string{parser.advance().text};
  }
  std::expected<Expr, Error> value() { return parser.parseTerm(999); }
  static bool plain(const Expr &value) {
    // Vprolog's truth values are two atoms; any other names a predicate.
    const auto *atom = std::get_if<Atom>(&value.node);
    return std::holds_alternative<Number>(value.node) ||
           std::holds_alternative<String>(value.node) ||
           (atom != nullptr && (atom->name == "true" || atom->name == "false"));
  }
  static Expr text(std::string text) { return String{std::move(text)}; }
  static Expr call(const std::string_view routine, std::vector<Expr> args) {
    return Compound{.functor = std::string{routine},
                    .args    = std::move(args),
                    .literal = true};
  }
  [[nodiscard]] Error error(const std::string &message) const {
    return {message, loc};
  }

private:
  bool take(const std::initializer_list<TokenKind> kinds) {
    Lexer ahead = parser.lexer_;
    for (const auto kind : kinds)
      if (!ahead.nextToken().is(kind)) return false;
    parser.lexer_ = std::move(ahead);
    return true;
  }
};

Term Parser::dimensionTerm(const Token &token) {
  ShapeSyntax syntax{*this, token.loc};
  return dimensionValue(syntax, std::string{token.text});
}

bool Parser::inShape() const {
  Lexer ahead       = lexer_;
  std::size_t depth = 1;
  Token token       = ahead.nextToken();
  for (bool opens = true; depth > 0;) {
    if (token.is(TokenKind::EndOfFile) || token.is(TokenKind::Error))
      return false;
    Token next = ahead.nextToken();
    if (opens && (token.is(TokenKind::Dimension) ||
                  (token.is(TokenKind::Star) && endsTerm(next.kind)) ||
                  (token.is(TokenKind::Cut) && (next.is(TokenKind::Dimension) ||
                                                next.is(TokenKind::Star)))))
      return true;
    if (token.is(TokenKind::OpenParen) || token.is(TokenKind::OpenBracket) ||
        token.is(TokenKind::OpenBrace))
      ++depth;
    if (token.is(TokenKind::CloseParen) || token.is(TokenKind::CloseBracket) ||
        token.is(TokenKind::CloseBrace))
      --depth;
    opens = depth == 1 && token.is(TokenKind::Comma);
    token = std::move(next);
  }
  return false;
}

Term Parser::parseShape() {
  ShapeSyntax syntax{*this, peek().loc};
  std::vector<Term> rules;
  do {
    syntax.loc = peek().loc;
    auto rule  = readShapeRule(syntax);
    if (!rule) throw ParseError(rule.error());
    rules.push_back(std::move(*rule));
  } while (match(TokenKind::Comma));
  expect(TokenKind::CloseBrace, "Expected ',' or '}' after a shape rule");
  return combinedShape(syntax, std::move(rules));
}

std::vector<Term> Parser::parseArgumentList() {
  std::vector<Term> args;
  if (peek().is(TokenKind::CloseParen)) {
    return args;
  }
  while (true) {
    args.push_back(parseTerm(999));
    if (match(TokenKind::Comma)) {
      continue;
    }
    break;
  }
  return args;
}

Term Parser::parseList() {
  // Opening '[' was already consumed
  if (match(TokenKind::CloseBracket)) {
    return Term(Atom{"[]"});
  }

  std::vector<Term> elements;
  std::shared_ptr<Term> tail = nullptr;

  while (true) {
    elements.push_back(parseTerm(999));
    if (match(TokenKind::Comma)) {
      continue;
    }
    if (match(TokenKind::Pipe)) {
      tail = std::make_shared<Term>(parseTerm(999));
      expect(TokenKind::CloseBracket, "Expected ']' after list tail");
      return Term(List{.elements = std::move(elements), .tail = tail});
    }
    break;
  }

  expect(TokenKind::CloseBracket, "Expected ']' at end of list");
  return Term(List{.elements = std::move(elements), .tail = nullptr});
}

Term Parser::parseParenthesized() {
  // Opening '(' was already consumed
  Term inner = parseTerm(1200);
  expect(TokenKind::CloseParen, "Expected ')' matching '('");
  return inner;
}

// -- Writing -----------------------------------------------------------------
//
// What is written reads back as the same term, so each choice here (a quote, a
// bracket, a space) asks the lexer and the operator tables of the reader.

namespace {

constexpr int clausePriority   = 1200;
constexpr int argumentPriority = 999;

/// A term as written, and the priority it reads back with: that of the
/// operator it is made with, 0 for one of none.
struct Written {
  std::string text;
  int priority{0};
};

Written write(const Term &term);

/// @p term where an operator takes one of at most @p most.
std::string within(const Term &term, const int most) {
  auto written = write(term);
  return written.priority > most ? "(" + written.text + ")"
                                 : std::move(written.text);
}

/// What the whole of @p name reads as, unless it is not one token.
std::optional<TokenKind> nameKind(const std::string_view name) {
  const auto token = Lexer{name}.nextToken();
  if (token.text.size() != name.size()) return std::nullopt;
  return token.kind;
}

std::optional<InfixOp> infixNamed(const std::string_view name) {
  const auto kind = nameKind(name);
  const auto op   = kind ? getInfixOp(*kind) : std::nullopt;
  return op && op->name == name ? op : std::nullopt;
}

std::optional<PrefixOp> prefixNamed(const std::string_view name) {
  const auto kind = nameKind(name);
  const auto op   = kind ? getPrefixOp(*kind) : std::nullopt;
  return op && op->name == name ? op : std::nullopt;
}

std::string quoted(const std::string_view text, const char quote) {
  std::string out{quote};
  for (const char c : text) {
    switch (c) {
    case '\\':
      out += "\\\\";
      break;
    case '\n':
      out += "\\n";
      break;
    case '\t':
      out += "\\t";
      break;
    case '\r':
      out += "\\r";
      break;
    case '\b':
      out += "\\b";
      break;
    case '\f':
      out += "\\f";
      break;
    case '\0':
      out += "\\0";
      break;
    default:
      if (c == quote) out += quote;
      out += c;
    }
  }
  return out + quote;
}

/// @p name where anything may follow: bare only if it is no operator.
std::string writtenName(const std::string_view name) {
  const auto token = Lexer{name}.nextToken();
  return token.is(TokenKind::Atom) && token.text.size() == name.size() &&
                 token.stringValue == name
             ? std::string{name}
             : quoted(name, '\'');
}

/// An atom that is a whole argument, element or goal: an operator stands
/// there by itself.
std::string writtenAtom(const std::string_view name) {
  if (name == "!") return std::string{name};
  if (name != "," && (infixNamed(name) || prefixNamed(name)))
    return std::string{name};
  return writtenName(name);
}

/// An operator's side: an operator's name is no operand unless it is quoted.
std::string operand(const Term &term, const int most) {
  const auto *atom = term.asAtom();
  return atom != nullptr && atom->name != "!" ? writtenName(atom->name)
                                              : within(term, most);
}

std::string listed(const std::vector<Term> &terms) {
  std::string out;
  for (const auto &term : terms) {
    if (!out.empty()) out += ", ";
    out += within(term, argumentPriority);
  }
  return out;
}

TokenKind firstToken(const std::string_view text) {
  return Lexer{text}.nextToken().kind;
}

/// Whether @p text, an item in braces, would make a shape of what they hold.
bool opensShape(const std::string_view text) {
  const auto kind = firstToken(text);
  return kind == TokenKind::Dimension || kind == TokenKind::Star;
}

/// Makes the calls that combinedShape() makes.
struct ShapeCalls {
  using Expr = Term;

  static Expr call(const std::string_view routine, std::vector<Expr> args) {
    return Compound{.functor = std::string{routine},
                    .args    = std::move(args),
                    .literal = true};
  }
};

const Compound *combination(const Term &term) {
  const auto *call = term.asCompound();
  return call != nullptr && call->literal && call->functor == "combine"
             ? call
             : nullptr;
}

/// The shapes @p shape combines, in order.
void combined(const Term &shape, std::vector<Term> &out) {
  const auto *both = combination(shape);
  if (both == nullptr) return out.push_back(shape);
  for (const auto &each : both->args) combined(each, out);
}

/// The rule of a shape literal that @p shape is, or the shape between the
/// others that it is.
std::string writtenRule(const Term &shape) {
  const auto *call = shape.asCompound();
  if (call == nullptr || !call->literal || combination(shape) != nullptr ||
      call->functor == "dimension" || call->functor == "step") {
    auto text = within(shape, argumentPriority);
    // A `!` here says that a dimension is absent.
    return opensShape(text) || firstToken(text) == TokenKind::Cut
               ? "(" + text + ")"
               : text;
  }
  const auto text  = [&] { return call->args.front().asString()->value; };
  const auto value = [&] { return within(call->args[1], argumentPriority); };
  const std::string_view routine = call->functor;
  if (routine == "has_value") return text() + ": " + value();
  if (routine == "fallback") return text() + " ?: " + value();
  if (routine == "constant" || routine == "computed")
    return text() + " := " + value();
  if (routine == "pivot")
    return text() + " <=> " + call->args[1].asString()->value;
  return (routine == "lacks" ? "!" : "") + text();
}

/// A shape or a dimension as the literal it was read from.
std::string writtenLiteral(const Term &literal) {
  const auto &call = *literal.asCompound();
  if (call.functor == "dimension" || call.functor == "step")
    return call.args.front().asString()->value;
  std::vector<Term> rules;
  combined(literal, rules);
  // Rules in braces are combined by halves. Where these were not, some of them
  // stood in braces of their own.
  ShapeCalls syntax;
  if (combination(literal) != nullptr &&
      combinedShape(syntax, rules) != literal)
    rules = call.args;
  std::string out;
  for (const auto &rule : rules)
    out += (out.empty() ? "{" : ", ") + writtenRule(rule);
  return out + "}";
}

/// The term {Inner}, as a call where braces would hold a shape.
std::string writtenBraces(const Term &inner) {
  const Term *rest = &inner;
  for (const auto *more = rest->asCompound();
       more != nullptr && more->functor == "," && more->args.size() == 2;
       more = rest->asCompound()) {
    if (opensShape(write(more->args[0]).text)) rest = nullptr;
    if (rest == nullptr) break;
    rest = &more->args[1];
  }
  if (rest == nullptr || opensShape(write(*rest).text))
    return "'{}'(" + within(inner, argumentPriority) + ")";
  return "{" + write(inner).text + "}";
}

std::string writtenPrefix(const PrefixOp &op, const Term &term) {
  const auto side =
      operand(term, op.assoc == Assoc::FY ? op.prec : op.prec - 1);
  // `-(` opens arguments, `-d.x` is one step and two signs could be one.
  const auto first = firstToken(side);
  const bool close = first == TokenKind::Variable || first == TokenKind::Atom ||
                     first == TokenKind::IntegerLiteral ||
                     first == TokenKind::FloatLiteral;
  return std::string{op.name} + (close ? "" : " ") + side;
}

Written writtenCompound(const Term &term) {
  const auto &call = *term.asCompound();
  if (call.literal) return {.text = writtenLiteral(term)};
  if (call.args.size() == 2) {
    if (call.functor == ".") {
      std::string out  = "[" + within(call.args[0], argumentPriority);
      const Term *rest = &call.args[1];
      for (const auto *more = rest->asCompound();
           more != nullptr && more->functor == "." && more->args.size() == 2;
           more = rest->asCompound()) {
        out += ", " + within(more->args[0], argumentPriority);
        rest = &more->args[1];
      }
      if (const auto *end = rest->asAtom(); end == nullptr || end->name != "[]")
        out += " | " + within(*rest, argumentPriority);
      return {.text = out + "]"};
    }
    if (const auto op = infixNamed(call.functor)) {
      const auto left = operand(
          call.args[0], op->assoc == Assoc::YFX ? op->prec : op->prec - 1);
      const auto right = operand(
          call.args[1], op->assoc == Assoc::XFY ? op->prec : op->prec - 1);
      const std::string between =
          op->name == "," ? ", " : " " + std::string{op->name} + " ";
      return {.text = left + between + right, .priority = op->prec};
    }
  }
  if (call.args.size() == 1) {
    if (call.functor == "{}") return {.text = writtenBraces(call.args[0])};
    // A minus before a number is the number's sign.
    if (const auto op = prefixNamed(call.functor);
        op && !(op->name == "-" && call.args[0].isNumber()))
      return {.text = writtenPrefix(*op, call.args[0]), .priority = op->prec};
  }
  return {.text = writtenName(call.functor) + "(" + listed(call.args) + ")"};
}

Written write(const Term &term) {
  if (const auto *var = term.asVar()) return {.text = var->name};
  if (const auto *atom = term.asAtom())
    return {.text = writtenAtom(atom->name)};
  if (const auto *str = term.asString())
    return {.text = quoted(str->value, '"')};
  if (const auto *ref = term.asReference())
    return {.text = "#" + std::to_string(ref->cell)};
  if (const auto *num = term.asNumber()) {
    auto text = num->isFloat() ? scalarValue(num->asFloat()).text
                               : std::to_string(num->asInt());
    // `1e20` is a fraction as it is, and 2 is an integer.
    if (num->isFloat() && text.find_first_of(".e") == std::string::npos)
      text += ".0";
    // The sign is a prefix operator to the reader: 2 ** (-1).
    const int priority =
        text.starts_with('-') ? getPrefixOp(TokenKind::Minus)->prec : 0;
    return {.text = std::move(text), .priority = priority};
  }
  if (const auto *list = term.asList()) {
    auto out = "[" + listed(list->elements);
    if (list->tail) out += " | " + within(*list->tail, argumentPriority);
    return {.text = out + "]"};
  }
  return writtenCompound(term);
}

/// Goals as a clause's body, which a comma parts.
std::string writtenGoals(const std::vector<Term> &goals) {
  return goals.size() == 1 ? within(goals.front(), clausePriority - 1)
                           : listed(goals);
}

} // namespace

std::string formatTerm(const Term &term) { return write(term).text; }

std::string formatClause(const Clause &clause) {
  if (clause.isQuery) return "?- " + writtenGoals(clause.body) + ".";
  if (clause.isDirective) return ":- " + writtenGoals(clause.body) + ".";
  auto text = within(clause.head, clausePriority - 1);
  if (!clause.body.empty()) text += " :- " + writtenGoals(clause.body);
  return text + ".";
}

} // namespace xanadu::vprolog
