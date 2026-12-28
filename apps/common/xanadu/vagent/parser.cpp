#include "common/xanadu/vagent/parser.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstdint>
#include <initializer_list>
#include <iterator>
#include <string>
#include <utility>

#include "common/xanadu/vagent/lexer.hpp"

namespace xanadu::vagent {
namespace {

bool isWord(const Token &token) {
  return token.kind == TokenKind::Identifier ||
         token.kind == TokenKind::Keyword || token.kind == TokenKind::KwMap ||
         token.kind == TokenKind::KwMatch || token.kind == TokenKind::KwWith ||
         token.kind == TokenKind::KwDefault || token.kind == TokenKind::KwCase;
}

bool pascalCase(std::string_view name) {
  return !name.empty() && name.front() >= 'A' && name.front() <= 'Z';
}

// The label scan in parseCodeBody runs on literal text before the lexer —
// it needs the identifier charset directly (the lexer's copies live in
// lexer.cpp's own anonymous namespace).
bool identifierStart(char c) noexcept {
  return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
}

bool identifierPart(char c) noexcept {
  return identifierStart(c) || (c >= '0' && c <= '9');
}

struct Operator {
  int precedence;
  bool rightAssociative{false};
  bool nonAssociative{false};
};

// The operational grammar's Expr production, pinned to spec §8.4 (lower
// number binds looser):
//   Assign   ::= Scan [ ':=' | '<-' Assign ]              right-associative (1)
//   Scan     ::= Choice [ '?' Choice ]                    non-associative (2)
//   Choice   ::= Conj { '|' Conj }                        alternation (3)
//   Conj     ::= Cmp { '&' Cmp }                          goal conjunction (4)
//   Cmp      ::= Range [ CmpOp Range ]                    non-associative (8)
//   Range    ::= Add [ 'to' Add [ 'by' Add ] | '..' Add ] non-associative (9)
//   Add      ::= Mul { ('+' | '-' | '++') Mul }           additive/concat (10)
//   Mul      ::= Unary { ('*' | '/' | '%') Unary }        multiplicative (11)
//   Unary/Postfix follow tighter.
// `not` is the one justified deviation from a flat unary reading: it binds at
// the comparison level — operand minimum 8 keeps `not x == 2 | 3` as
// `(not (x == 2)) | 3`.
std::optional<Operator> binaryOperator(const Token &token) {
  switch (token.kind) {
  case TokenKind::Assign:
  case TokenKind::RevAssign:
    return Operator{1, true};
  case TokenKind::Scan:
  case TokenKind::Question:
    return Operator{2, false, true};
  case TokenKind::Alternation:
    return Operator{3};
  case TokenKind::Ampersand:
    return Operator{4};
  case TokenKind::DoubleQuestion:
    return Operator{5};
  case TokenKind::Equal:
  case TokenKind::NotEqual:
  case TokenKind::Less:
  case TokenKind::LessEqual:
  case TokenKind::Greater:
  case TokenKind::GreaterEqual:
    return Operator{8, false, true};
  case TokenKind::DotDot:
    return Operator{9, false, true};
  case TokenKind::Concat:
  case TokenKind::Plus:
  case TokenKind::Minus:
    return Operator{10};
  case TokenKind::Star:
  case TokenKind::Slash:
  case TokenKind::Percent:
    return Operator{11};
  default:
    break;
  }
  if (token.text == "to") return Operator{9, false, true};
  return std::nullopt;
}

bool startsOperand(const Token &tok) {
  switch (tok.kind) {
  case TokenKind::IntegerLiteral:
  case TokenKind::FloatLiteral:
  case TokenKind::StringLiteral:
  case TokenKind::PrefixedStringLiteral:
  case TokenKind::DurationLiteral:
  case TokenKind::MicroVersionLiteral:
  case TokenKind::LogicVariable:
  case TokenKind::Identifier:
  case TokenKind::OpenBrace:
  case TokenKind::OpenBracket:
  case TokenKind::OpenParen:
  case TokenKind::Minus:
  case TokenKind::Bang:
  case TokenKind::Star:
  case TokenKind::KwMap:
  case TokenKind::KwMatch:
    return true;
  case TokenKind::Keyword:
    return tok.text == "none" || tok.text == "if" || tok.text == "while" ||
           tok.text == "for" || tok.text == "believes" ||
           tok.text == "findall" || tok.text == "splice" ||
           tok.text == "static" || tok.text == "not" || tok.text == "scan" ||
           tok.text == "self" || tok.text == "terminate" ||
           tok.text == "yield" || tok.text == "consume" || tok.text == "fail" ||
           tok.text == "return" || tok.text == "emit" || tok.text == "tell" ||
           tok.text == "untell" || tok.text == "believe" ||
           tok.text == "forget" || tok.text == "revise" ||
           tok.text == "spawn" || tok.text == "adopt" ||
           tok.text == "achieve" || tok.text == "ask" || tok.text == "await" ||
           tok.text == "drop" || tok.text == "stop" || tok.text == "install" ||
           tok.text == "uninstall" || tok.text == "mount" ||
           tok.text == "unmount";
  default:
    return false;
  }
}

} // namespace

class Parser::Mode {
public:
  Mode(bool &slot, bool value) : slot_(slot), previous_(slot) { slot_ = value; }
  Mode(const Mode &)            = delete;
  Mode &operator=(const Mode &) = delete;
  ~Mode() { slot_ = previous_; }

private:
  bool &slot_;
  bool previous_;
};

class Parser::Depth {
public:
  explicit Depth(Parser &parser) : parser_(parser) {
    if (parser_.depth_ >= parser_.limits_.maxDepth) {
      parser_.fail("syntax nesting exceeds the configured maxDepth");
    }
    ++parser_.depth_;
  }
  Depth(const Depth &)            = delete;
  Depth &operator=(const Depth &) = delete;
  ~Depth() { --parser_.depth_; }

private:
  Parser &parser_;
};

Parser::Parser(std::string_view source, ParseLimits limits) : limits_(limits) {
  auto tokens = Lexer(source).tokenize();
  if (!tokens) {
    lexicalError_ = std::move(tokens.error());
    tokens_.push_back(Token{});
  } else if (tokens->size() > limits_.maxTokens) {
    lexicalError_ = Diagnostic{DiagnosticCode::Syntax,
                               "token count exceeds the configured maxTokens",
                               tokens->at(limits_.maxTokens).loc};
    tokens_.push_back(Token{});
  } else {
    tokens_ = std::move(*tokens);
  }
}

const Token &Parser::peek(std::size_t ahead) const {
  return tokens_[std::min(position_ + ahead, tokens_.size() - 1)];
}

bool Parser::at(TokenKind kind) const { return peek().kind == kind; }
bool Parser::word(std::string_view spelling) const {
  return isWord(peek()) && peek().text == spelling;
}

Token Parser::take() {
  Token token = peek();
  if (position_ + 1 < tokens_.size()) ++position_;
  return token;
}

void Parser::layout() {
  if (!significantNewlines_) {
    while (at(TokenKind::Newline)) take();
  }
}

void Parser::separators() {
  while (at(TokenKind::Newline) || at(TokenKind::Semicolon)) take();
}

bool Parser::accept(TokenKind kind) {
  layout();
  if (!at(kind)) return false;
  take();
  return true;
}

bool Parser::acceptWord(std::string_view spelling) {
  layout();
  if (!word(spelling)) return false;
  take();
  return true;
}

Token Parser::expect(TokenKind kind, std::string_view description) {
  layout();
  if (!at(kind)) fail("expected " + std::string(description));
  return take();
}

void Parser::expectWord(std::string_view spelling) {
  layout();
  if (!acceptWord(spelling)) fail("expected '" + std::string(spelling) + "'");
}

Token Parser::identifier() {
  return expect(TokenKind::Identifier,
                "an identifier (reserved words are not names)");
}

Token Parser::anyWord() {
  layout();
  if (!isWord(peek())) fail("expected a field or module-path word");
  return take();
}

void Parser::fail(std::string detail, DiagnosticCode code) const {
  throw Diagnostic{code, std::move(detail), peek().loc};
}

bool Parser::startsContinuation(std::size_t position) const {
  const auto &token = tokens_[std::min(position, tokens_.size() - 1)];
  switch (token.kind) {
  case TokenKind::Ampersand:
  case TokenKind::Alternation:
  case TokenKind::Concat:
  case TokenKind::Plus:
  case TokenKind::Slash:
  case TokenKind::Percent:
  case TokenKind::Equal:
  case TokenKind::NotEqual:
  case TokenKind::Less:
  case TokenKind::LessEqual:
  case TokenKind::Greater:
  case TokenKind::GreaterEqual:
  case TokenKind::Dot:
  case TokenKind::DotDot:
  case TokenKind::QuestionDot:
  case TokenKind::DoubleQuestion:
  case TokenKind::Scan:
  case TokenKind::Question:
    return true;
  default:
    break;
  }
  return token.text == "to" || token.text == "by" || token.text == "then" ||
         token.text == "else" || token.text == "do";
}

void Parser::expressionLayout() {
  if (!at(TokenKind::Newline)) return;
  std::size_t after = position_;
  while (tokens_[after].kind == TokenKind::Newline) ++after;
  if (!significantNewlines_ || startsContinuation(after)) position_ = after;
}

bool Parser::expressionEndsHere() const {
  return at(TokenKind::Newline) || at(TokenKind::Semicolon) ||
         at(TokenKind::CloseBrace) || at(TokenKind::CloseParen) ||
         at(TokenKind::CloseBracket) || at(TokenKind::Comma) ||
         at(TokenKind::EndOfFile) || word("else") || word("then") || word("do");
}

ExprPtr Parser::make(ExprKind kind, SourceLocation loc, std::string text) {
  auto result               = std::make_unique<Expr>();
  result->kind              = kind;
  result->text              = std::move(text);
  result->loc               = loc;
  nodeDepths_[result.get()] = 1;
  return result;
}

ExprPtr Parser::finish(ExprPtr node) {
  std::size_t height = 1;
  const auto include = [&](const ExprPtr &child) {
    if (child) height = std::max(height, nodeDepths_.at(child.get()) + 1);
  };
  for (const auto &child : node->children) include(child);
  include(node->scope);
  include(node->recipients);
  include(node->deadline);
  include(node->guard);
  include(node->recovery);
  if (height > limits_.maxDepth) {
    throw Diagnostic{DiagnosticCode::Syntax,
                     "expression tree exceeds the configured maxDepth",
                     node->loc};
  }
  nodeDepths_[node.get()] = height;
  return node;
}

std::expected<Program, Diagnostic> Parser::parseProgram() {
  if (lexicalError_) return std::unexpected(*lexicalError_);
  try {
    Program program;
    layout();
    if (acceptWord("module")) program.module = modulePath();
    layout();
    while (word("import")) {
      Import imported;
      imported.loc  = take().loc;
      imported.path = modulePath();
      if (acceptWord("as")) imported.alias = identifier().text;
      if (accept(TokenKind::OpenParen)) {
        for (bool more = !at(TokenKind::CloseParen); more;
             more      = accept(TokenKind::Comma)) {
          auto &symbol = imported.symbols.emplace_back(anyWord().text);
          if (acceptWord("as")) symbol.local = identifier().text;
          if (at(TokenKind::StringLiteral))
            symbol.signature = take().stringValue;
        }
        expect(TokenKind::CloseParen, "')' after imported symbols");
      }
      program.imports.push_back(std::move(imported));
      layout();
    }
    while (!at(TokenKind::EndOfFile)) {
      program.declarations.push_back(declaration(Context::Top));
      layout();
    }
    if (!literals_.empty())
      program.imports.push_back({.path    = std::string{shapeModulePath},
                                 .alias   = {},
                                 .symbols = literals_.imports()});
    return program;
  } catch (const Diagnostic &diagnostic) {
    return std::unexpected(diagnostic);
  }
}

std::expected<ExprPtr, Diagnostic> Parser::parseExpression() {
  if (lexicalError_) return std::unexpected(*lexicalError_);
  try {
    auto result = expression();
    separators();
    if (!at(TokenKind::EndOfFile)) fail("unexpected input after expression");
    return result;
  } catch (const Diagnostic &diagnostic) {
    return std::unexpected(diagnostic);
  }
}

std::expected<CodeBody, Diagnostic> Parser::parseCodeBody(std::string_view text,
                                                          ParseLimits limits) {
  // §5.1: '#' is not a vagent token, so a leading '#label' is consumed
  // textually before the inner lex runs. The consumed span is blanked
  // rather than removed, so every SourceLocation the inner parse produces
  // stays relative to the literal's own text — the offset the
  // src:m:l:c+o:c diagnostic convention reports.
  std::string source{text};
  std::size_t cursor = 0;
  while (cursor < source.size()) {
    const char c = source[cursor];
    if (c != ' ' && c != '\t' && c != '\v' && c != '\f' && c != '\n' &&
        c != '\r') {
      break;
    }
    ++cursor;
  }
  std::optional<std::string> label;
  if (cursor < source.size() && source[cursor] == '#') {
    // The '#' position, tracked by hand because the inner lexer never
    // sees it — this is the error location if no identifier follows.
    SourceLocation hash{.line = 1, .column = 1, .offset = cursor};
    for (std::size_t i = 0; i < cursor; ++i) {
      const char c = source[i];
      if (c == '\n' ||
          (c == '\r' && (i + 1 >= cursor || source[i + 1] != '\n'))) {
        ++hash.line;
        hash.column = 1;
      } else {
        ++hash.column;
      }
    }
    source[cursor] = ' ';
    ++cursor;
    const auto start = cursor;
    if (cursor >= source.size() || !identifierStart(source[cursor])) {
      return std::unexpected(
          Diagnostic{DiagnosticCode::Syntax,
                     "a '#' label in a code literal is '#' followed by an "
                     "identifier",
                     hash});
    }
    while (cursor < source.size() && identifierPart(source[cursor])) {
      ++cursor;
    }
    label = source.substr(start, cursor - start);
    for (std::size_t i = start; i < cursor; ++i) source[i] = ' ';
  }
  Parser inner(source, limits);
  auto parsed = inner.codeBody();
  if (!parsed) return std::unexpected(std::move(parsed.error()));
  parsed->label = std::move(label);
  return parsed;
}

std::expected<CodeBody, Diagnostic> Parser::codeBody() {
  if (lexicalError_) return std::unexpected(*lexicalError_);
  try {
    CodeBody result;
    layout();
    if (at(TokenKind::Identifier) && peek(1).kind == TokenKind::Colon) {
      // [CodeParams '|'] — a leading 'Ident :' opens the parameter header
      // unambiguously: no Expr can begin with a type annotation, exactly
      // the way 'Ident {' resolves to a record literal (§5.1).
      result.parameters = parameters();
      expect(TokenKind::Alternation, "'|' after the code parameter header");
    }
    result.body = expression();
    separators();
    if (!at(TokenKind::EndOfFile)) {
      fail("unexpected input after a code body expression");
    }
    result.literals = std::move(literals_);
    return result;
  } catch (const Diagnostic &diagnostic) {
    return std::unexpected(diagnostic);
  }
}

std::string Parser::modulePath() {
  auto result = anyWord().text;
  while (accept(TokenKind::Colon)) result += ':' + anyWord().text;
  return result;
}

std::vector<std::string> Parser::identifierList() {
  std::vector<std::string> result;
  result.push_back(identifier().text);
  while (accept(TokenKind::Comma)) result.push_back(identifier().text);
  return result;
}

Type Parser::type() {
  Depth depth(*this);
  // A type has no '?' suffix: no type holds emptiness, and a place that
  // may be empty is a var or let initialised to none. The check runs at
  // every return so `[T]?`, `()?` and `Name<...>?` all refuse.
  const auto rejectQuestionSuffix = [&] {
    layout();
    if (at(TokenKind::Question) || at(TokenKind::DoubleQuestion))
      fail("postfix '?' is not a type suffix; a place that may be empty "
           "is a var initialised to none");
  };
  if (accept(TokenKind::OpenBracket)) {
    Type result{"List", {type()}};
    expect(TokenKind::CloseBracket, "']' after a list type");
    rejectQuestionSuffix();
    return result;
  }
  if (at(TokenKind::OpenParen)) {
    take();
    layout();
    // `()` is the unit type and `(A, B) -> C` that of a function. Otherwise
    // `(T1, T2, …)` is the certified heterogeneous tuple type (P35);
    // `(T)` stays a parenthesized type and `(T,)` a 1-tuple, matching the
    // pattern-side trailing-comma rule.
    std::vector<Type> elements;
    bool trailingComma = false;
    if (!accept(TokenKind::CloseParen)) {
      for (;;) {
        elements.push_back(type());
        layout();
        if (!accept(TokenKind::Comma)) break;
        layout();
        if (at(TokenKind::CloseParen)) {
          trailingComma = true;
          break;
        }
      }
      expect(TokenKind::CloseParen, "')' after a tuple type");
    }
    if (accept(TokenKind::Minus)) {
      expect(TokenKind::Greater, "'->' after a function's parameter types");
      Type function{std::string{kFunctionType}, std::move(elements)};
      function.arguments.push_back(type());
      return function;
    }
    rejectQuestionSuffix();
    if (elements.empty()) return Type{"()", {}};
    if (elements.size() == 1 && !trailingComma) return elements.front();
    return Type{"Tuple", std::move(elements)};
  }
  std::string name;
  if (accept(TokenKind::KwMap) || acceptWord("Map")) {
    name = "Map";
  } else {
    name = identifier().text;
  }
  Type result{std::move(name), {}};
  if (accept(TokenKind::Less)) {
    result.arguments.push_back(type());
    while (accept(TokenKind::Comma)) result.arguments.push_back(type());
    expect(TokenKind::Greater, "'>' after type arguments");
  }
  rejectQuestionSuffix();
  return result;
}

std::vector<Parameter> Parser::parameters(bool fields, bool keyed) {
  Mode newlines(significantNewlines_, false);
  const auto closing = fields ? TokenKind::CloseBrace : TokenKind::CloseParen;
  std::vector<Parameter> result;
  layout();
  if (at(closing)) return result;
  for (;;) {
    Parameter parameter;
    parameter.key   = keyed && acceptWord("key");
    const auto name = fields ? anyWord() : identifier();
    parameter.name  = name.text;
    parameter.loc   = name.loc;
    expect(TokenKind::Colon, "':' after a parameter or field name");
    parameter.type = type();
    result.push_back(std::move(parameter));
    if (!accept(TokenKind::Comma)) break;
    layout();
    if (at(closing)) {
      if (keyed) fail("predicate parameter list cannot end with a comma");
      break;
    }
  }
  return result;
}

ExprPtr Parser::headerExpression() {
  Mode records(allowRecord_, false);
  return expression();
}

Decl Parser::method(bool answer, bool signature) {
  Decl declaration;
  declaration.loc      = peek().loc;
  declaration.kind     = answer ? DeclKind::Answer : DeclKind::Method;
  declaration.effect   = acceptWord("effect");
  declaration.preempts = declaration.effect && acceptWord("preempts");
  expectWord(answer ? "answer" : "def");
  declaration.name = identifier().text;
  expect(TokenKind::OpenParen, "'(' after a method name");
  declaration.parameters = parameters();
  expect(TokenKind::CloseParen, "')' after parameters");
  if (accept(TokenKind::Colon))
    declaration.result = type();
  else if (answer)
    fail("an answer requires an explicit result type");
  if (acceptWord("within")) {
    const auto timeout =
        expect(TokenKind::DurationLiteral, "an effect duration");
    declaration.deadline = make(ExprKind::Duration, timeout.loc, timeout.text);
  }
  while (word("requires") || word("ensures")) {
    const auto keyword = take();
    Contract contract;
    contract.postcondition = keyword.text == "ensures";
    contract.loc           = keyword.loc;
    contract.condition     = headerExpression();
    declaration.contracts.push_back(std::move(contract));
  }
  if (!signature) declaration.body = block();
  return declaration;
}

Decl Parser::handler(Context context) {
  Decl result;
  result.loc = peek().loc;
  expectWord("on");
  if (context == Context::Skill) {
    result.kind = DeclKind::Lifecycle;
    if (!word("install") && !word("uninstall")) {
      fail("a skill lifecycle handler must be 'on install' or 'on uninstall'");
    }
    result.name = take().text;
    result.body = block();
    return result;
  }
  result.kind = DeclKind::Handler;
  if (at(TokenKind::Plus) || at(TokenKind::Minus)) {
    result.name    = take().text;
    result.trigger = term();
  } else {
    const auto name = identifier();
    result.name     = name.text;
    if (acceptWord("as")) {
      result.trigger = make(ExprKind::Identifier, name.loc, name.text);
      result.binding = identifier().text;
    } else if (at(TokenKind::OpenBrace) &&
               ((isWord(peek(1)) && peek(2).kind == TokenKind::Colon) ||
                peek(1).kind == TokenKind::LogicVariable)) {
      take(); // consume '{'
      Mode newlines(significantNewlines_, false);
      Mode records(allowRecord_, true);
      auto pat = make(ExprKind::RecordPattern, name.loc, name.text);
      if (!accept(TokenKind::CloseBrace)) {
        for (;;) {
          if (at(TokenKind::LogicVariable)) {
            auto v = take();
            pat->names.push_back(v.text.starts_with('?') ? v.text.substr(1)
                                                         : v.text);
            pat->children.push_back(
                make(ExprKind::LogicVariable, v.loc, pat->names.back()));
          } else {
            const auto field = anyWord();
            pat->names.push_back(field.text);
            expect(TokenKind::Colon, "':' after field in event destructuring");
            pat->children.push_back(pattern());
          }
          if (!accept(TokenKind::Comma)) break;
          if (accept(TokenKind::CloseBrace)) break;
        }
        expect(TokenKind::CloseBrace, "'}' after event record pattern");
      }
      result.trigger = finish(std::move(pat));
    } else {
      result.trigger = make(ExprKind::Identifier, name.loc, name.text);
    }
  }
  if (acceptWord("where")) {
    // 'on Event where G' takes headerExpression() — record literals stay
    // disabled, matching the single-arm plan guard; the '[G]' bracket
    // guard below and the multi-arm plan/match 'where' guards take
    // expression() instead, so the same keyword admits record literals
    // only in those contexts.
    result.guard = headerExpression();
  } else if (accept(TokenKind::OpenBracket)) {
    Mode newlines(significantNewlines_, false);
    Mode records(allowRecord_, true);
    result.guard = expression();
    expect(TokenKind::CloseBracket, "']' after a handler guard");
  }
  if (acceptWord("priority")) {
    auto priority =
        expect(TokenKind::IntegerLiteral, "an integer handler priority");
    auto spelling = priority.text;
    std::erase(spelling, '_');
    std::string_view digits = spelling;
    int radix               = 10;
    if (digits.starts_with("0x") || digits.starts_with("0X")) {
      digits.remove_prefix(2);
      radix = 16;
    }
    std::int64_t number{};
    const auto converted = std::from_chars(
        digits.data(), digits.data() + digits.size(), number, radix);
    if (converted.ec != std::errc{} ||
        converted.ptr != digits.data() + digits.size()) {
      throw Diagnostic{DiagnosticCode::Syntax,
                       "handler priority is outside the Int range",
                       priority.loc};
    }
    result.priority = number;
  }
  result.body = block();
  return result;
}

Decl Parser::goal() {
  Decl result;
  result.kind = DeclKind::Goal;
  result.loc  = take().loc;
  result.name = identifier().text;
  expect(TokenKind::OpenParen, "'(' after a goal name");
  result.parameters = parameters();
  expect(TokenKind::CloseParen, "')' after goal parameters");
  if (acceptWord("achieve"))
    result.goalKind = GoalKind::Achieve;
  else if (acceptWord("perform"))
    result.goalKind = GoalKind::Perform;
  else if (acceptWord("maintain"))
    result.goalKind = GoalKind::Maintain;
  else
    fail("expected goal kind 'achieve', 'perform' or 'maintain'");
  if (accept(TokenKind::OpenBrace)) {
    while (!accept(TokenKind::CloseBrace)) {
      GoalClause clause;
      clause.loc = peek().loc;
      if (acceptWord("succeed")) {
        expectWord("when");
        clause.kind = GoalClause::Kind::Succeed;
      } else if (acceptWord("drop")) {
        expectWord("when");
        clause.kind = GoalClause::Kind::Drop;
      } else if (acceptWord("holds"))
        clause.kind = GoalClause::Kind::Holds;
      else
        fail("expected 'succeed when', 'drop when' or 'holds' in a goal");
      clause.condition = headerExpression();
      result.goalClauses.push_back(std::move(clause));
    }
  }
  return result;
}

Decl Parser::plan() {
  Decl result;
  result.kind = DeclKind::Plan;
  result.loc  = take().loc;
  result.name = identifier().text;
  expectWord("for");
  const auto goalName = identifier();
  result.target       = goalName.text;
  // GoalPattern ::= Ident [ '(' [ TermPattern { ',' TermPattern } ] ')' ]
  // (design/vagent-metacircular-missing-features.md §plan grammar): the
  // structural form — a CtorPattern whose children are the term patterns
  // (`?x`, `Some(?y)`, `_`, literals) — rides in goalPattern. `target`
  // keeps the goal name and `planBindings` the landed checker-facing
  // spelling: it is populated exactly when the parenthesized arguments
  // are all plain variable patterns (the legacy `G(a, b)` and new
  // `G(?a, ?b)` spellings coincide there), and left absent otherwise so
  // the checker falls back to goal-parameter names — matching the
  // unbound-parameter-visibility rule.
  auto goalPattern = make(ExprKind::CtorPattern, goalName.loc, goalName.text);
  if (accept(TokenKind::OpenParen)) {
    Mode newlines(significantNewlines_, false);
    Mode goalArgs(goalPatternArgs_, true);
    result.planBindings = std::vector<std::string>{};
    std::vector<std::string> names;
    bool uniformVariables = true;
    if (!accept(TokenKind::CloseParen)) {
      for (;;) {
        auto argument = pattern();
        if (argument->kind == ExprKind::LogicVariable)
          names.push_back(argument->text);
        else
          uniformVariables = false;
        goalPattern->children.push_back(std::move(argument));
        if (!accept(TokenKind::Comma)) break;
        if (accept(TokenKind::CloseParen)) break;
      }
      expect(TokenKind::CloseParen, "')' after plan goal pattern");
    }
    if (uniformVariables)
      *result.planBindings = std::move(names);
    else
      result.planBindings.reset();
  }
  result.goalPattern = finish(std::move(goalPattern));
  if (acceptWord("where")) {
    // Single-arm plan guard: headerExpression() — record literals stay
    // disabled here (and in handler guards), unlike the multi-arm plan
    // and match-arm guards below which take expression(). The `where`
    // keyword therefore admits different record-literal behavior per
    // context; that is the landed grammar, kept deliberately.
    result.guard = headerExpression();
    result.body  = block();
    return result;
  }
  expect(TokenKind::OpenBrace, "'{' or 'where' after plan header");
  // Check if multi-arm plan or single-arm body block
  std::size_t look = position_;
  while (look < tokens_.size() && tokens_[look].kind == TokenKind::Newline) {
    ++look;
  }
  bool isMultiArm = false;
  if (look < tokens_.size()) {
    const auto &first = tokens_[look];
    if (first.kind == TokenKind::KwCase || first.text == "case" ||
        first.kind == TokenKind::KwDefault || first.text == "default" ||
        first.text == "where") {
      isMultiArm = true;
    }
  }
  if (isMultiArm) {
    // MultiArmPlan ::= '{' [ PlanArm { (',' | Newline) PlanArm } [','] ] '}'
    // (design/vagent-metacircular-missing-features.md §multi-arm plan
    // EBNF): arms separate on commas and newlines only — a ';' between
    // arms is not grammar and is not skipped here.
    // PlanArm ::= [ 'case' TermPattern [ 'where' Expression ] |
    //              'where' Expression | 'default' ] '=>' Expression
    Mode newlines(significantNewlines_, false);
    while (!accept(TokenKind::CloseBrace) && !at(TokenKind::EndOfFile)) {
      while (at(TokenKind::Newline)) take();
      if (accept(TokenKind::CloseBrace)) break;
      PlanArm arm;
      arm.loc = peek().loc;
      if (accept(TokenKind::KwDefault) || acceptWord("default")) {
        expect(TokenKind::FatArrow, "'=>' after 'default'");
        arm.body = at(TokenKind::OpenBrace) ? block() : expression();
        result.planArms.push_back(std::move(arm));
        while (at(TokenKind::Newline) || at(TokenKind::Comma)) {
          take();
        }
        if (!at(TokenKind::CloseBrace)) {
          fail("'default' arm must be the terminal arm in a multi-arm plan");
        }
        continue;
      }
      if (accept(TokenKind::KwCase) || acceptWord("case")) {
        arm.pattern = pattern();
        if (acceptWord("where")) {
          // Multi-arm plan guards take expression() — record literals
          // stay enabled, unlike the single-arm headerExpression() guard.
          arm.guard = expression();
        }
        expect(TokenKind::FatArrow, "'=>' after plan arm pattern");
        arm.body = at(TokenKind::OpenBrace) ? block() : expression();
        result.planArms.push_back(std::move(arm));
      } else if (acceptWord("where")) {
        arm.guard = expression();
        expect(TokenKind::FatArrow, "'=>' after plan arm guard");
        arm.body = at(TokenKind::OpenBrace) ? block() : expression();
        result.planArms.push_back(std::move(arm));
      } else {
        fail("expected 'case', 'where', or 'default' in plan arm");
      }
      while (at(TokenKind::Comma) || at(TokenKind::Newline)) {
        take();
      }
    }
  } else {
    --position_;
    result.body = block();
  }
  return result;
}

Decl Parser::declaration(Context context) {
  Depth depth(*this);
  layout();
  if (word("on") && context != Context::Top && context != Context::Capacity) {
    return handler(context);
  }
  if (word("def") || word("effect")) {
    if (context == Context::Top)
      fail("methods must be declared in an agent, behavior, skill or capacity");
    return method(false, context == Context::Capacity);
  }
  if (word("answer")) {
    if (context != Context::Agent && context != Context::Behavior) {
      fail("answers must be declared in an agent or behavior");
    }
    return method(true, false);
  }
  if (word("goal") || word("plan")) {
    if (context == Context::Skill || context == Context::Capacity)
      fail("goal/plan declaration is not valid here");
    return word("goal") ? goal() : plan();
  }
  if (context == Context::Capacity)
    fail("a capacity body contains method signatures only");
  Decl result;
  result.loc = peek().loc;
  if (acceptWord("uses")) {
    if (context == Context::Top) fail("'uses' is a member declaration");
    result.kind  = DeclKind::Uses;
    result.names = identifierList();
    return result;
  }
  if (acceptWord("var")) {
    if (context == Context::Top)
      fail("fields must belong to an agent, behavior or skill");
    result.kind = DeclKind::Field;
    result.name = identifier().text;
    expect(TokenKind::Colon, "':' after a field name");
    result.result = type();
    expect(TokenKind::Assign, "':=' and an initial field value");
    result.initializer = expression();
    return result;
  }
  if (word("install") || (word("behavior") && context == Context::Agent)) {
    if (context != Context::Agent)
      fail("install and behavior-use members belong to agents");
    const auto keyword = take();
    result.kind =
        keyword.text == "install" ? DeclKind::Install : DeclKind::BehaviorUse;
    result.initializer = namedCall(false);
    result.name        = result.initializer->children.front()->text;
    return result;
  }
  if (acceptWord("believe")) {
    if (context != Context::Agent) fail("initial beliefs belong to agents");
    result.kind        = DeclKind::Belief;
    result.initializer = term();
    result.name        = result.initializer->text;
    return result;
  }
  if (context != Context::Top) fail("unexpected member declaration");
  if (acceptWord("event") || acceptWord("record")) {
    const bool recordKind = tokens_[position_ - 1].text == "record";
    result.kind           = recordKind ? DeclKind::Record : DeclKind::Event;
    result.name           = identifier().text;
    if (!recordKind && acceptWord("extends"))
      result.names.push_back(identifier().text);
    if (accept(TokenKind::OpenBrace)) {
      result.parameters = parameters(true);
      expect(TokenKind::CloseBrace, "'}' after record/event fields");
    } else if (recordKind)
      fail("a record requires a field block");
    return result;
  }
  if (acceptWord("predicate") || acceptWord("question")) {
    const bool predicate = tokens_[position_ - 1].text == "predicate";
    result.kind          = predicate ? DeclKind::Predicate : DeclKind::Question;
    result.name          = identifier().text;
    expect(TokenKind::OpenParen, "'(' after a predicate/question name");
    result.parameters = parameters(false, predicate);
    expect(TokenKind::CloseParen, "')' after predicate/question parameters");
    if (!predicate) {
      expect(TokenKind::Colon, "':' and a question result type");
      result.result = type();
    }
    return result;
  }
  if (acceptWord("capacity")) {
    result.kind = DeclKind::Capacity;
    result.name = identifier().text;
    if (acceptWord("extends")) result.names = identifierList();
    expect(TokenKind::OpenBrace, "'{' before capacity methods");
    while (!accept(TokenKind::CloseBrace))
      result.members.push_back(declaration(Context::Capacity));
    return result;
  }
  result.native = acceptWord("native");
  if (acceptWord("skill"))
    result.kind = DeclKind::Skill;
  else if (!result.native && acceptWord("behavior"))
    result.kind = DeclKind::Behavior;
  else if (!result.native && acceptWord("agent"))
    result.kind = DeclKind::Agent;
  else
    fail("expected a top-level declaration");
  result.name = identifier().text;
  if (accept(TokenKind::OpenParen)) {
    result.parameters = parameters();
    expect(TokenKind::CloseParen, "')' after declaration parameters");
  }
  if (result.kind == DeclKind::Skill) {
    expectWord("implements");
    result.names = identifierList();
    if (result.native) return result;
  }
  expect(TokenKind::OpenBrace, "'{' before declaration members");
  const auto memberContext = result.kind == DeclKind::Skill ? Context::Skill
                             : result.kind == DeclKind::Agent
                                 ? Context::Agent
                                 : Context::Behavior;
  while (!accept(TokenKind::CloseBrace))
    result.members.push_back(declaration(memberContext));
  return result;
}

std::vector<ExprPtr> Parser::arguments() {
  Mode newlines(significantNewlines_, false);
  Mode records(allowRecord_, true);
  std::vector<ExprPtr> result;
  layout();
  if (accept(TokenKind::CloseParen)) return result;
  for (;;) {
    result.push_back(expression());
    if (!accept(TokenKind::Comma)) break;
    if (accept(TokenKind::CloseParen)) return result;
  }
  expect(TokenKind::CloseParen, "')' after arguments");
  return result;
}

ExprPtr Parser::namedCall(bool required) {
  const auto name = identifier();
  auto result     = make(ExprKind::Call, name.loc);
  result->children.push_back(make(ExprKind::Identifier, name.loc, name.text));
  if (accept(TokenKind::OpenParen)) {
    auto args = arguments();
    for (auto &arg : args) result->children.push_back(std::move(arg));
  } else if (required)
    fail("expected '(' after callable name");
  return finish(std::move(result));
}

ExprPtr Parser::pattern() {
  layout();
  const auto token = peek();
  if (token.text == "_") {
    take();
    return make(ExprKind::WildcardPattern, token.loc, "_");
  }
  if (token.kind == TokenKind::LogicVariable) {
    take();
    const auto varName =
        token.text.starts_with('?') ? token.text.substr(1) : token.text;
    return make(ExprKind::LogicVariable, token.loc, varName);
  }
  if (token.kind == TokenKind::IntegerLiteral) {
    take();
    return make(ExprKind::Integer, token.loc, token.text);
  }
  if (token.kind == TokenKind::FloatLiteral) {
    take();
    return make(ExprKind::Float, token.loc, token.text);
  }
  if (token.kind == TokenKind::StringLiteral) {
    take();
    return make(ExprKind::String, token.loc, token.stringValue);
  }
  if (token.kind == TokenKind::MicroVersionLiteral) {
    take();
    // token.text is the canonical "@…" form the compiler's literals_
    // channel and the hypertime ops expect; stringValue is the bare
    // segment path without the sigil.
    return make(ExprKind::MicroVersionLiteral, token.loc, token.text);
  }
  if (token.kind == TokenKind::OpenParen) {
    take();
    Mode newlines(significantNewlines_, false);
    Mode records(allowRecord_, true);
    if (accept(TokenKind::CloseParen)) {
      return make(ExprKind::Unit, token.loc);
    }
    auto pat = make(ExprKind::TuplePattern, token.loc);
    pat->children.push_back(pattern());
    while (accept(TokenKind::Comma)) {
      if (at(TokenKind::CloseParen)) break;
      pat->children.push_back(pattern());
    }
    expect(TokenKind::CloseParen, "')' after tuple pattern");
    return finish(std::move(pat));
  }
  if (token.kind == TokenKind::OpenBracket) {
    take();
    Mode newlines(significantNewlines_, false);
    Mode records(allowRecord_, true);
    auto pat = make(ExprKind::ListPattern, token.loc);
    if (!accept(TokenKind::CloseBracket)) {
      // `...` spread is tail-only and unique — the pinned grammar is
      // `ListPattern ::= "[" Pattern ("," Pattern)* ["," "..." Pattern] "]"`.
      // Enforced here so misuse is a Syntax diagnostic, not a lowering
      // refusal; expression `List` spreads ([a, ...xs, b]) are unaffected.
      bool spreadSeen = false;
      for (;;) {
        if (accept(TokenKind::Ellipsis)) {
          if (spreadSeen) fail("list pattern allows at most one '...' spread");
          spreadSeen = true;
          auto spread =
              make(ExprKind::Unary, tokens_[position_ - 1].loc, "...");
          spread->children.push_back(pattern());
          pat->children.push_back(std::move(spread));
        } else {
          if (spreadSeen)
            fail("'...' spread must be the last list pattern element");
          pat->children.push_back(pattern());
        }
        if (!accept(TokenKind::Comma)) break;
        if (accept(TokenKind::CloseBracket)) return finish(std::move(pat));
      }
      expect(TokenKind::CloseBracket, "']' after list pattern");
    }
    return finish(std::move(pat));
  }
  if (acceptWord("none")) {
    return make(ExprKind::None, token.loc, "none");
  }
  if (token.kind == TokenKind::Identifier || isWord(token)) {
    const auto name = take();
    // In a GoalPattern argument list a bare identifier is a constructor
    // pattern head (spec §6.1); everywhere else it stays a variable.
    if (pascalCase(name.text) || goalPatternArgs_) {
      if (accept(TokenKind::OpenBrace)) {
        Mode newlines(significantNewlines_, false);
        Mode records(allowRecord_, true);
        auto pat = make(ExprKind::RecordPattern, name.loc, name.text);
        if (!accept(TokenKind::CloseBrace)) {
          for (;;) {
            if (at(TokenKind::LogicVariable)) {
              auto v = take();
              pat->names.push_back(v.text.starts_with('?') ? v.text.substr(1)
                                                           : v.text);
              pat->children.push_back(
                  make(ExprKind::LogicVariable, v.loc, pat->names.back()));
            } else {
              const auto field = anyWord();
              pat->names.push_back(field.text);
              expect(TokenKind::Colon, "':' after field in record pattern");
              pat->children.push_back(pattern());
            }
            if (!accept(TokenKind::Comma)) break;
            if (accept(TokenKind::CloseBrace)) return finish(std::move(pat));
          }
          expect(TokenKind::CloseBrace, "'}' after record pattern");
        }
        return finish(std::move(pat));
      }
      if (accept(TokenKind::OpenParen)) {
        Mode newlines(significantNewlines_, false);
        Mode records(allowRecord_, true);
        auto pat = make(ExprKind::CtorPattern, name.loc, name.text);
        if (!accept(TokenKind::CloseParen)) {
          for (;;) {
            pat->children.push_back(pattern());
            if (!accept(TokenKind::Comma)) break;
            if (accept(TokenKind::CloseParen)) return finish(std::move(pat));
          }
          expect(TokenKind::CloseParen,
                 "')' after constructor pattern arguments");
        }
        return finish(std::move(pat));
      }
      return make(ExprKind::CtorPattern, name.loc, name.text);
    }
    return make(ExprKind::LogicVariable, name.loc, name.text);
  }
  fail("expected a pattern");
}

ExprPtr Parser::block() {
  Depth depth(*this);
  layout();
  const auto open = expect(TokenKind::OpenBrace, "'{' before a body");
  Mode newlines(significantNewlines_, true);
  Mode records(allowRecord_, true);
  auto result = make(ExprKind::Block, open.loc);
  separators();
  while (!accept(TokenKind::CloseBrace)) {
    if (at(TokenKind::EndOfFile)) fail("unterminated block; expected '}'");
    ExprPtr statement;
    if (acceptWord("let")) {
      const auto letLoc = tokens_[position_ - 1].loc;
      const auto &pk    = peek();
      if (pk.text == "_" || pk.kind == TokenKind::LogicVariable ||
          pk.kind == TokenKind::OpenParen ||
          pk.kind == TokenKind::OpenBracket ||
          (pascalCase(pk.text) && (peek(1).kind == TokenKind::OpenParen ||
                                   peek(1).kind == TokenKind::OpenBrace))) {
        auto pat  = pattern();
        statement = make(ExprKind::Let, letLoc);
        statement->children.push_back(std::move(pat));
        expect(TokenKind::Assign, "':=' after a local declaration");
        statement->children.push_back(expression());
        statement = finish(std::move(statement));
      } else {
        const auto name = identifier();
        statement       = make(ExprKind::Let, name.loc, name.text);
        if (accept(TokenKind::Colon)) statement->annotation = type();
        expect(TokenKind::Assign, "':=' after a local declaration");
        statement->children.push_back(expression());
        statement = finish(std::move(statement));
      }
    } else {
      statement = expression();
    }
    // A postfix call cannot own else before resolution: doing so would steal
    // the outer branch in `if c then x := read() else x := 0`.
    expressionLayout();
    if (acceptWord("else")) {
      ExprPtr *call = nullptr;
      if (statement->kind == ExprKind::Call) {
        call = &statement;
      } else if (statement->kind == ExprKind::Let &&
                 statement->children.size() == 1 &&
                 statement->children.front()->kind == ExprKind::Call) {
        call = &statement->children.front();
      } else if (statement->kind == ExprKind::Binary &&
                 statement->text == ":=" && statement->children.size() == 2 &&
                 statement->children[1]->kind == ExprKind::Call) {
        call = &statement->children[1];
      }
      if (!call) {
        if (statement->kind == ExprKind::Let && statement->text.empty()) {
          statement->recovery =
              at(TokenKind::OpenBrace) ? block() : expression();
          statement = finish(std::move(statement));
        } else {
          fail("statement recovery requires a direct call, a ':=' direct-call "
               "RHS, or a let direct-call initializer");
        }
      } else {
        (*call)->recovery = at(TokenKind::OpenBrace) ? block() : expression();
        *call             = finish(std::move(*call));
        statement         = finish(std::move(statement));
      }
    }
    result->children.push_back(std::move(statement));
    if (!at(TokenKind::CloseBrace) && !at(TokenKind::Newline) &&
        !at(TokenKind::Semicolon)) {
      fail(at(TokenKind::Colon) || at(TokenKind::Comma) || at(TokenKind::Scan)
               ? "expected newline or ';' between statements; a shape in a "
                 "body has braces of its own"
               : "expected newline or ';' between statements");
    }
    separators();
  }
  return finish(std::move(result));
}

// -- Shape literals ----------------------------------------------------------

struct Parser::ShapeSyntax {
  using Expr  = ExprPtr;
  using Error = Diagnostic;

  Parser &parser;
  SourceLocation loc{parser.peek().loc};

  bool take(const ShapeMark mark) {
    parser.layout();
    switch (mark) {
    case ShapeMark::All:
      return take({TokenKind::Star});
    case ShapeMark::Nothing:
      return take({TokenKind::Bang, TokenKind::Star});
    case ShapeMark::Not:
      return take({TokenKind::Bang});
    case ShapeMark::Value:
      return take({TokenKind::Colon});
    case ShapeMark::Default:
      // `?` is a Question token; the Scan spelling is the older name.
      return take({TokenKind::Question, TokenKind::Colon}) ||
             take({TokenKind::Scan, TokenKind::Colon});
    case ShapeMark::Computed:
      return take({TokenKind::Assign});
    case ShapeMark::Pivot:
      return take({TokenKind::LessEqual, TokenKind::Greater});
    }
    return false;
  }
  std::optional<std::string> dimension() {
    parser.layout();
    if (!parser.at(TokenKind::Dimension)) return std::nullopt;
    return parser.take().text;
  }
  std::expected<Expr, Error> value() { return parser.expression(); }
  static bool plain(const Expr &value) {
    // A sign before a number.
    if (value->kind == ExprKind::Unary && value->text == "-")
      return plain(value->children.front());
    return value->kind == ExprKind::Integer || value->kind == ExprKind::Float ||
           value->kind == ExprKind::String;
  }
  [[nodiscard]] Expr text(std::string text) const {
    return parser.make(ExprKind::String, loc, std::move(text));
  }
  Expr call(const std::string_view routine, std::vector<Expr> arguments) const {
    auto out = parser.make(ExprKind::Call, loc);
    out->children.push_back(
        parser.make(ExprKind::Identifier, loc, parser.literals_.use(routine)));
    std::ranges::move(arguments, std::back_inserter(out->children));
    return parser.finish(std::move(out));
  }
  [[nodiscard]] Error error(std::string message) const {
    return {DiagnosticCode::Syntax, std::move(message), loc, {}};
  }

private:
  bool take(const std::initializer_list<TokenKind> kinds) {
    std::size_t ahead = 0;
    for (const auto kind : kinds)
      if (parser.peek(ahead++).kind != kind) return false;
    parser.position_ += kinds.size();
    return true;
  }
};

bool Parser::opensShape() const {
  std::size_t at   = 1;
  const auto after = [&](std::size_t from) {
    while (peek(from).kind == TokenKind::Newline) ++from;
    return from;
  };
  at = after(at);
  // `{ *x }` and `{ !xs }` are blocks of a prefixed expression.
  const auto wildcard = [&](const std::size_t star) {
    const auto next = peek(after(star + 1)).kind;
    return peek(star).kind == TokenKind::Star &&
           (next == TokenKind::Comma || next == TokenKind::CloseBrace);
  };
  if (peek(at).kind == TokenKind::Dimension || wildcard(at) ||
      (peek(at).kind == TokenKind::Bang &&
       (peek(at + 1).kind == TokenKind::Dimension || wildcard(at + 1))))
    return true;
  for (std::size_t depth = 0;; ++at) {
    switch (peek(at).kind) {
    case TokenKind::OpenParen:
    case TokenKind::OpenBracket:
    case TokenKind::OpenBrace:
      ++depth;
      break;
    case TokenKind::CloseParen:
    case TokenKind::CloseBracket:
    case TokenKind::CloseBrace:
      if (depth == 0) return false;
      --depth;
      break;
    case TokenKind::Less:
      // `Map<K, V>`: the comma separates type arguments, not shape rules.
      if (depth == 0 && at > 0 &&
          (peek(at - 1).kind == TokenKind::KwMap ||
           (peek(at - 1).kind == TokenKind::Identifier &&
            peek(at - 1).text == "Map"))) {
        for (std::size_t angle = 0;; ++at) {
          const auto kind = peek(at).kind;
          if (kind == TokenKind::Less) ++angle;
          if (kind == TokenKind::Greater && --angle == 0) break;
          if (kind == TokenKind::EndOfFile) return false;
        }
      }
      break;
    case TokenKind::Comma:
      if (depth == 0) return true;
      break;
    case TokenKind::Newline:
    case TokenKind::Semicolon:
      if (depth == 0) return false;
      break;
    case TokenKind::EndOfFile:
      return false;
    default:
      break;
    }
  }
}

ExprPtr Parser::braces() { return opensShape() ? shape() : block(); }

ExprPtr Parser::shape() {
  Depth depth(*this);
  ShapeSyntax syntax{*this};
  const auto open = take();
  Mode newlines(significantNewlines_, false);
  Mode records(allowRecord_, true);
  Mode scans(allowScan_, true);
  std::vector<ExprPtr> rules;
  do {
    layout();
    syntax.loc = peek().loc;
    auto rule  = readShapeRule(syntax);
    if (!rule) throw rule.error();
    rules.push_back(std::move(*rule));
  } while (accept(TokenKind::Comma));
  expect(TokenKind::CloseBrace, "',' or '}' after a shape rule");
  syntax.loc = open.loc;
  return combinedShape(syntax, std::move(rules));
}

ExprPtr Parser::expression(int minimum) {
  Depth depth(*this);
  while (at(TokenKind::Newline)) take();
  auto left = prefix();
  for (;;) {
    expressionLayout();
    const auto op = binaryOperator(peek());
    if (!op || op->precedence < minimum) break;
    const auto token = take();
    ExprPtr result;
    if (token.kind == TokenKind::DoubleQuestion) {
      fail("'?\?' is gone: write 'a | b', which takes b when a fails");
    } else if (token.text == "to" || token.kind == TokenKind::DotDot) {
      // `to … by` and `..` share the level-9 Range node; '..' is also the
      // slice operator — an Index whose index child is a Range.
      result = make(ExprKind::Range, left->loc, token.text);
    } else {
      result = make(ExprKind::Binary, left->loc, token.text);
    }
    result->children.push_back(std::move(left));
    result->children.push_back(
        expression(op->precedence + (op->rightAssociative ? 0 : 1)));
    // The `by` step is an arithmetic operand — concat-and-tighter keeps
    // `1 to 10 by 2 + 1` spelling `2 + 1` while comparisons, ranges and
    // looser forms cannot appear as a step.
    if (token.text == "to" && acceptWord("by"))
      result->children.push_back(expression(10));
    if (op->nonAssociative) {
      expressionLayout();
      const auto next = binaryOperator(peek());
      if (next && next->precedence == op->precedence)
        fail("operator '" + token.text +
             "' does not chain; use parentheses or '&'");
    }
    left = finish(std::move(result));
  }
  return finish(std::move(left));
}

ExprPtr Parser::prefix() {
  layout();
  const auto token = peek();
  if (word("not") || at(TokenKind::Minus) || at(TokenKind::Bang) ||
      at(TokenKind::Star)) {
    take();
    auto result = make(ExprKind::Unary, token.loc, token.text);
    // Unary operands bind tighter than every binary operator — `-x * y`
    // is `(-x) * y` and `!x & y` is `(!x) & y`. `not` alone keeps its
    // comparison-level binding (see binaryOperator's comment) — operand
    // minimum 8 admits comparisons and everything tighter.
    result->children.push_back(expression(token.text == "not" ? 8 : 13));
    return finish(std::move(result));
  }
  // `lazy e` and `force e` (ext.lazy). No declaration may have either name, so
  // here each is the operator. Like `not`, each takes everything up to a `|`,
  // a `to`, an assignment or a `&`.
  if (word("lazy") || word("force")) {
    take();
    auto result = make(ExprKind::Unary, token.loc, token.text);
    result->children.push_back(expression(6));
    return finish(std::move(result));
  }
  return postfix(primary());
}

ExprPtr Parser::postfix(ExprPtr base, TokenKind *lastSuffix) {
  TokenKind last = TokenKind::EndOfFile;
  for (;;) {
    expressionLayout();
    if (accept(TokenKind::OpenParen)) {
      auto call = make(ExprKind::Call, base->loc);
      call->children.push_back(std::move(base));
      auto args = arguments();
      for (auto &arg : args) call->children.push_back(std::move(arg));
      base = finish(std::move(call));
      // Assigned after the nested parses so a postfix chain inside an
      // argument or index cannot masquerade as this chain's outermost
      // suffix — 'splice' peeling reads only this level's answer.
      last = TokenKind::OpenParen;
    } else if (accept(TokenKind::OpenBracket)) {
      Mode newlines(significantNewlines_, false);
      Mode records(allowRecord_, true);
      auto indexed = make(ExprKind::Index, base->loc);
      indexed->children.push_back(std::move(base));
      indexed->children.push_back(expression());
      expect(TokenKind::CloseBracket, "']' after index");
      base = finish(std::move(indexed));
      last = TokenKind::OpenBracket;
    } else if (accept(TokenKind::Dot)) {
      const auto field = anyWord();
      auto accessed    = make(ExprKind::Field, base->loc, field.text);
      accessed->children.push_back(std::move(base));
      base = finish(std::move(accessed));
      last = TokenKind::Dot;
    } else if (at(TokenKind::QuestionDot)) {
      fail("'?.' is gone: a value is always present, so write '.' and let "
           "a read of an empty place fail");
    } else if (at(TokenKind::Bang)) {
      // Prefix `!expr` is generation and never reaches here; a `!` after
      // an operand was the old unwrap.
      fail("postfix '!' is gone: a value is always present, and reading "
           "an empty place already fails");
    } else if (at(TokenKind::Question) && !startsOperand(peek(1))) {
      // A `?` followed by an operand is the infix scan `s ? e`; one that
      // ends the operand was the old unwrap.
      fail("postfix '?' is gone: a value is always present, and reading "
           "an empty place already fails");
    } else
      break;
  }
  if (lastSuffix != nullptr) *lastSuffix = last;
  return finish(std::move(base));
}

ExprPtr Parser::operand() {
  while (at(TokenKind::Newline)) take();
  return postfix(primary());
}

ExprPtr Parser::list() {
  const auto open = take();
  Mode newlines(significantNewlines_, false);
  Mode records(allowRecord_, true);
  auto result = make(ExprKind::List, open.loc);
  if (!accept(TokenKind::CloseBracket)) {
    for (;;) {
      if (at(TokenKind::Ellipsis)) {
        const auto el = take();
        auto spread   = make(ExprKind::Unary, el.loc, "...");
        spread->children.push_back(expression());
        result->children.push_back(std::move(spread));
      } else {
        result->children.push_back(expression());
      }
      if (!accept(TokenKind::Comma)) break;
      if (accept(TokenKind::CloseBracket)) return finish(std::move(result));
    }
    expect(TokenKind::CloseBracket, "']' after a list");
  }
  return finish(std::move(result));
}

ExprPtr Parser::record(Token name) {
  expect(TokenKind::OpenBrace, "'{' after a record type");
  Mode newlines(significantNewlines_, false);
  Mode records(allowRecord_, true);
  auto result = make(ExprKind::Record, name.loc, name.text);
  if (!accept(TokenKind::CloseBrace)) {
    for (;;) {
      result->names.push_back(anyWord().text);
      expect(TokenKind::Colon, "':' after a record field name");
      // A `?name` field value is a capture slot — the same termArgument
      // arm predicate positions carry, so a record in a believes/
      // forget pattern spells capture points field by field.
      if (at(TokenKind::LogicVariable)) {
        const auto var = take();
        result->children.push_back(
            make(ExprKind::LogicVariable, var.loc, var.stringValue));
      } else if (accept(TokenKind::Scan) || accept(TokenKind::Question)) {
        const auto var = identifier();
        result->children.push_back(
            make(ExprKind::LogicVariable, var.loc, var.text));
      } else {
        result->children.push_back(expression());
      }
      if (!accept(TokenKind::Comma)) break;
      if (accept(TokenKind::CloseBrace)) return finish(std::move(result));
    }
    expect(TokenKind::CloseBrace, "'}' after record fields");
  }
  return finish(std::move(result));
}

ExprPtr Parser::termArgument() {
  if (at(TokenKind::LogicVariable)) {
    const auto var = take();
    return make(ExprKind::LogicVariable, var.loc, var.stringValue);
  }
  if (accept(TokenKind::Scan) || accept(TokenKind::Question)) {
    const auto name = identifier();
    return make(ExprKind::LogicVariable, name.loc, name.text);
  }
  return expression();
}

ExprPtr Parser::term() {
  const auto name = identifier();
  auto result     = make(ExprKind::Term, name.loc, name.text);
  expect(TokenKind::OpenParen, "'(' after a predicate name");
  Mode newlines(significantNewlines_, false);
  Mode records(allowRecord_, true);
  if (!accept(TokenKind::CloseParen)) {
    for (;;) {
      result->children.push_back(termArgument());
      if (!accept(TokenKind::Comma)) break;
    }
    expect(TokenKind::CloseParen, "')' after predicate arguments");
  }
  return finish(std::move(result));
}

ExprPtr Parser::primary() {
  layout();
  const auto token = peek();
  switch (token.kind) {
  case TokenKind::IntegerLiteral:
    take();
    return make(ExprKind::Integer, token.loc, token.text);
  case TokenKind::FloatLiteral:
    take();
    return make(ExprKind::Float, token.loc, token.text);
  case TokenKind::StringLiteral:
    take();
    return make(ExprKind::String, token.loc, token.stringValue);
  case TokenKind::PrefixedStringLiteral: {
    take();
    const auto quote  = token.text.find('"');
    const auto prefix = token.text.substr(0, quote);
    if (prefix == "cells")
      return make(ExprKind::Cells, token.loc, token.stringValue);
    // §5.1: code"…" keeps the decoded inner text raw — expand runs
    // parseCodeBody per literal, so a malformed body is a diagnostic at
    // the literal's own position, not a parse error here.
    if (prefix == "code") {
      // Its shape literals call what the program imports for its own.
      if (const auto body = parseCodeBody(token.stringValue, limits_))
        literals_.add(body->literals);
      return make(ExprKind::Code, token.loc, token.stringValue);
    }
    fail("unknown string prefix '" + std::string(prefix) +
         "' (supported: cells, code)");
  }
  case TokenKind::DurationLiteral:
    take();
    return make(ExprKind::Duration, token.loc, token.text);
  case TokenKind::Dimension: {
    ShapeSyntax syntax{*this};
    return dimensionValue(syntax, *syntax.dimension());
  }
  case TokenKind::MicroVersionLiteral:
    take();
    return make(ExprKind::MicroVersionLiteral, token.loc, token.text);
  case TokenKind::LogicVariable:
    take();
    return make(ExprKind::LogicVariable, token.loc, token.stringValue);
  case TokenKind::OpenBrace:
    return braces();
  case TokenKind::OpenBracket:
    return list();
  case TokenKind::OpenParen: {
    take();
    Mode newlines(significantNewlines_, false);
    Mode records(allowRecord_, true);
    if (accept(TokenKind::CloseParen)) return make(ExprKind::Unit, token.loc);
    auto first = expression();
    if (accept(TokenKind::Comma)) {
      auto tuple = make(ExprKind::Tuple, token.loc);
      tuple->children.push_back(std::move(first));
      if (!accept(TokenKind::CloseParen)) {
        for (;;) {
          tuple->children.push_back(expression());
          if (!accept(TokenKind::Comma)) break;
          if (accept(TokenKind::CloseParen)) return finish(std::move(tuple));
        }
        expect(TokenKind::CloseParen, "')' after tuple elements");
      }
      return finish(std::move(tuple));
    }
    expect(TokenKind::CloseParen, "')' after expression");
    return finish(std::move(first));
  }
  default:
    break;
  }
  if (at(TokenKind::KwMatch) || word("match")) {
    if (peek(1).kind == TokenKind::OpenParen) {
      std::size_t depth = 1;
      std::size_t i     = position_ + 2;
      while (i < tokens_.size() && depth > 0) {
        if (tokens_[i].kind == TokenKind::OpenParen)
          ++depth;
        else if (tokens_[i].kind == TokenKind::CloseParen)
          --depth;
        ++i;
      }
      while (i < tokens_.size() && tokens_[i].kind == TokenKind::Newline) ++i;
      if (i >= tokens_.size() ||
          (tokens_[i].kind != TokenKind::KwWith && tokens_[i].text != "with")) {
        const auto matchTok = take();
        return make(ExprKind::Identifier, matchTok.loc, matchTok.text);
      }
    }
    const auto matchTok = take();
    auto result         = make(ExprKind::Match, matchTok.loc);
    result->children.push_back(expression());
    expressionLayout();
    if (!accept(TokenKind::KwWith)) {
      expectWord("with");
    }
    expect(TokenKind::OpenBrace, "'{' after 'with'");
    Mode newlines(significantNewlines_, false);
    Mode records(allowRecord_, true);
    while (!accept(TokenKind::CloseBrace)) {
      separators();
      if (accept(TokenKind::CloseBrace)) break;
      auto arm = make(ExprKind::MatchArm, peek().loc);
      arm->children.push_back(pattern());
      expressionLayout();
      if (acceptWord("where")) {
        arm->guard = expression();
      }
      expressionLayout();
      expect(TokenKind::FatArrow, "'=>' after match pattern");
      // MatchArm ::= TermPattern [ 'where' Expression ] '=>' Expression —
      // the arm body is a bare expression unless it opens with '{', which
      // stays the block form (a leading '{' is unambiguous: an expression
      // block and the arm block produce the same ExprKind::Block).
      arm->children.push_back(at(TokenKind::OpenBrace) ? block()
                                                       : expression());
      result->children.push_back(finish(std::move(arm)));
      separators();
    }
    return finish(std::move(result));
  }
  if (at(TokenKind::KwMap) || word("Map")) {
    const auto mapTok = take();
    if (at(TokenKind::OpenBrace)) {
      take();
      Mode newlines(significantNewlines_, false);
      Mode records(allowRecord_, true);
      auto result = make(ExprKind::Map, mapTok.loc);
      if (!accept(TokenKind::CloseBrace)) {
        for (;;) {
          separators();
          if (accept(TokenKind::CloseBrace)) break;
          auto key = expression();
          expect(TokenKind::Colon, "':' after map key");
          auto val = expression();
          result->children.push_back(std::move(key));
          result->children.push_back(std::move(val));
          if (!accept(TokenKind::Comma)) break;
          separators();
          if (accept(TokenKind::CloseBrace)) return finish(std::move(result));
        }
        expect(TokenKind::CloseBrace, "'}' after map entries");
      }
      return finish(std::move(result));
    }
    return make(ExprKind::Identifier, mapTok.loc, mapTok.text);
  }
  if (word("scan")) {
    const auto scanTok = take();
    auto subject       = expression();
    expressionLayout();
    if (!accept(TokenKind::KwWith)) {
      expectWord("with");
    }
    auto body   = at(TokenKind::OpenBrace) ? block() : expression();
    auto result = make(ExprKind::Binary, scanTok.loc, "?");
    result->children.push_back(std::move(subject));
    result->children.push_back(std::move(body));
    return finish(std::move(result));
  }
  // Record the spelling: marshalAstToR1
  // carries expr.text onto the lit.unit node's d.name, and Unit and None
  // share that kindTag — without "none" here an expression-position none
  // marshals byte-identical to () and the metacircular emitter cannot
  // tell them apart (the pattern parser already passes "none").
  if (acceptWord("none")) return make(ExprKind::None, token.loc, token.text);
  if (acceptWord("if")) {
    auto result = make(ExprKind::If, token.loc);
    result->children.push_back(expression());
    expressionLayout();
    expectWord("then");
    result->children.push_back(expression());
    expressionLayout();
    if (acceptWord("else")) result->children.push_back(expression());
    return finish(std::move(result));
  }
  if (acceptWord("while")) {
    auto result = make(ExprKind::While, token.loc);
    result->children.push_back(expression());
    expressionLayout();
    expectWord("do");
    result->children.push_back(expression());
    return finish(std::move(result));
  }
  if (acceptWord("for")) {
    if (acceptWord("believes")) {
      auto result = make(ExprKind::ForBelieves, token.loc);
      result->children.push_back(term());
      expressionLayout();
      expectWord("do");
      result->children.push_back(expression());
      return finish(std::move(result));
    }
    auto result = make(ExprKind::For, token.loc);
    if (accept(TokenKind::OpenParen)) {
      // for (k, v) in collection — destructuring binds exactly two names;
      // the checker reads Expr::names (size 2 = key/value for maps,
      // element positions otherwise). A single-name loop keeps the
      // landed `binding` field instead.
      Mode newlines(significantNewlines_, false);
      result->names = identifierList();
      expect(TokenKind::CloseParen, "')' after 'for' destructuring names");
      if (result->names.size() != 2)
        fail("'for' destructuring binds exactly two names");
    } else {
      result->binding = identifier().text;
    }
    expectWord("in");
    result->children.push_back(expression());
    expressionLayout();
    expectWord("do");
    result->children.push_back(expression());
    return finish(std::move(result));
  }
  if (acceptWord("believes")) {
    auto result = make(ExprKind::Believes, token.loc);
    result->children.push_back(term());
    if (acceptWord("from")) result->scope = operand();
    return finish(std::move(result));
  }
  if (acceptWord("findall")) {
    auto result = make(ExprKind::FindAll, token.loc);
    expect(TokenKind::OpenParen, "'(' after findall");
    Mode newlines(significantNewlines_, false);
    result->children.push_back(termArgument());
    expect(TokenKind::Comma, "',' between findall template and term");
    result->children.push_back(term());
    expect(TokenKind::CloseParen, "')' after findall");
    return finish(std::move(result));
  }
  // §5.1: 'splice' and 'static' are contextual prefix forms wherever an
  // operand can follow — they stay legal as member names after '.' and
  // everywhere an identifier cannot reach, but a bare one in operand
  // position is a parse error. The decl/binding name refusals that makes
  // permanent are the checker's reservedName, not this production's.
  if (word("splice")) {
    const auto splice = take();
    if (expressionEndsHere()) fail("'splice' requires an operand");
    // 'splice' Postfix — and when the operand's outermost postfix ends in
    // '( args )' the arglist belongs to the splice (the peeling rule):
    // splice inc(count) instantiates inc with count rather than splicing
    // a call result; any other call-shaped operand is a check error.
    TokenKind last = TokenKind::EndOfFile;
    auto operand   = postfix(primary(), &last);
    if (operand->kind == ExprKind::Call && last == TokenKind::OpenParen) {
      operand->kind = ExprKind::Splice;
      operand->loc  = splice.loc;
      return operand;
    }
    auto result = make(ExprKind::Splice, splice.loc);
    result->children.push_back(std::move(operand));
    return finish(std::move(result));
  }
  if (word("static")) {
    const auto staged = take();
    if (expressionEndsHere()) fail("'static' requires an operand");
    // 'static' Unary — the operand binds at unary level, so the folded
    // form is written parenthesized: static (60 * 1000) folds the product
    // while static 60 * 1000 folds 60 and multiplies the result (§5.5).
    // Minimum 13 sits above every binary level, leaving only the
    // prefix/postfix operand — the same bound prefix() gives `-`/`!`/`*`.
    auto result = make(ExprKind::Static, staged.loc);
    result->children.push_back(expression(13));
    return finish(std::move(result));
  }
  if (token.kind == TokenKind::Keyword && token.text != "self") {
    return action(take());
  }
  if (token.kind == TokenKind::Identifier || token.text == "self") {
    take();
    layout();
    if (token.text == "d")
      throw Diagnostic{DiagnosticCode::InvalidIdentifier,
                       "'d' is reserved: d.NAME is the dimension of that name",
                       token.loc,
                       {}};
    if (pascalCase(token.text) && allowRecord_ && at(TokenKind::OpenBrace))
      return record(token);
    return make(ExprKind::Identifier, token.loc, token.text);
  }
  fail("expected an expression");
}

ExprPtr Parser::action(Token keyword) {
  const auto &name = keyword.text;
  if (name == "terminate") return make(ExprKind::Terminate, keyword.loc);
  if (name == "yield") return make(ExprKind::Yield, keyword.loc);
  if (name == "consume") return make(ExprKind::Consume, keyword.loc);
  if (name == "fail") return make(ExprKind::Fail, keyword.loc);
  if (name == "return") {
    auto result = make(ExprKind::Return, keyword.loc);
    if (!expressionEndsHere()) result->children.push_back(expression());
    return finish(std::move(result));
  }
  if (name == "emit") {
    auto result = make(ExprKind::Emit, keyword.loc);
    result->children.push_back(operand());
    if (acceptWord("in")) result->scope = operand();
    if (acceptWord("for")) result->recipients = operand();
    return finish(std::move(result));
  }
  if (name == "tell" || name == "untell") {
    auto result =
        make(name == "tell" ? ExprKind::Tell : ExprKind::Untell, keyword.loc);
    result->children.push_back(operand());
    result->children.push_back(term());
    return finish(std::move(result));
  }
  if (name == "believe" || name == "forget" || name == "revise") {
    const auto kind = name == "believe"  ? ExprKind::Believe
                      : name == "forget" ? ExprKind::Forget
                                         : ExprKind::Revise;
    auto result     = make(kind, keyword.loc);
    result->children.push_back(term());
    return finish(std::move(result));
  }
  if (name == "spawn" || name == "adopt" || name == "achieve" ||
      name == "install" || name == "mount") {
    const auto kind = name == "spawn"     ? ExprKind::Spawn
                      : name == "adopt"   ? ExprKind::Adopt
                      : name == "achieve" ? ExprKind::Achieve
                      : name == "install" ? ExprKind::Install
                                          : ExprKind::Mount;
    auto result     = make(kind, keyword.loc);
    result->children.push_back(
        namedCall(name == "spawn" || name == "adopt" || name == "achieve"));
    expressionLayout();
    if (name == "spawn" && acceptWord("in")) result->scope = operand();
    if (name == "achieve") {
      if (acceptWord("by")) {
        result->recipients = operand();
        expectWord("within");
        result->deadline = operand();
      }
      expressionLayout();
      if (acceptWord("else")) result->recovery = expression();
    }
    return finish(std::move(result));
  }
  if (name == "uninstall" || name == "unmount") {
    auto result =
        make(name == "uninstall" ? ExprKind::Uninstall : ExprKind::Unmount,
             keyword.loc);
    const auto target = identifier();
    result->text      = target.text;
    result->children.push_back(
        make(ExprKind::Identifier, target.loc, target.text));
    return finish(std::move(result));
  }
  if (name == "drop" || name == "stop") {
    auto result =
        make(name == "drop" ? ExprKind::Drop : ExprKind::Stop, keyword.loc);
    result->children.push_back(operand());
    return finish(std::move(result));
  }
  if (name == "ask") {
    auto result = make(ExprKind::Ask, keyword.loc);
    result->children.push_back(operand());
    expectWord("within");
    result->deadline = operand();
    expressionLayout();
    if (acceptWord("else")) result->recovery = expression();
    return finish(std::move(result));
  }
  if (name == "await") {
    const auto target = identifier();
    auto result       = make(ExprKind::AwaitTerm, keyword.loc);
    if (word("as")) {
      take();
      result->kind    = ExprKind::AwaitEvent;
      result->text    = target.text;
      result->binding = identifier().text;
    } else {
      --position_;
      result->children.push_back(term());
    }
    if (accept(TokenKind::OpenBracket)) {
      Mode newlines(significantNewlines_, false);
      Mode records(allowRecord_, true);
      result->guard = expression();
      expect(TokenKind::CloseBracket, "']' after await guard");
    }
    expectWord("within");
    result->deadline = operand();
    expressionLayout();
    if (acceptWord("else")) result->recovery = expression();
    return finish(std::move(result));
  }
  fail("unexpected keyword '" + name + "' in an expression");
}

} // namespace xanadu::vagent
