/**
 * @file parser.cpp
 * @brief Implementation of the VPL right-to-left recursive descent array
 * parser.
 */
#include "common/xanadu/vpl/parser.hpp"

#include <algorithm>
#include <stdexcept>
#include <string>

namespace xanadu::vpl {
namespace {

bool isAssignToken(TokenKind k) noexcept { return k == TokenKind::Assign; }

bool isNounToken(TokenKind k) noexcept {
  return k == TokenKind::Number || k == TokenKind::String ||
         k == TokenKind::Dimension || k == TokenKind::Identifier ||
         k == TokenKind::LParen || k == TokenKind::LBrace;
}

/// ASCII `<` and `>` lex as Enclose and Disclose, the monadic meaning in the
/// glyph table. A verb with a left operand (or one folded by an adverb, which
/// applies it dyadically) is the comparison, as in J.
TokenKind dyadicKindOf(const Token &verb) noexcept {
  if (verb.kind == TokenKind::Enclose && verb.text == "<") {
    return TokenKind::LessThan;
  }
  if (verb.kind == TokenKind::Disclose && verb.text == ">") {
    return TokenKind::GreaterThan;
  }
  return verb.kind;
}

/// What a message calls the verb @p name.
std::string verbText(const std::string_view name) {
  if (isWrittenFunction(name)) return "a function in braces";
  return (isOperandName(name) ? "the function " : "the imported verb ") +
         std::string(name);
}

} // namespace

Parser::Parser(std::string_view source, IsValue isValue)
    : isValue_(std::move(isValue)) {
  Lexer lexer(source);
  tokens_ = lexer.tokenizeAll();
}

Parser::Parser(std::vector<Token> tokens) : tokens_(std::move(tokens)) {}

const Token &Parser::peek(std::size_t offset) const {
  if (current_ + offset >= tokens_.size()) {
    return tokens_.back(); // EndOfFile
  }
  return tokens_[current_ + offset];
}

const Token &Parser::advance() {
  if (!isAtEnd()) {
    current_++;
  }
  return tokens_[current_ - 1];
}

bool Parser::check(TokenKind kind, std::size_t offset) const {
  if (current_ + offset >= tokens_.size()) {
    return kind == TokenKind::EndOfFile;
  }
  return tokens_[current_ + offset].kind == kind;
}

bool Parser::match(TokenKind kind) {
  if (check(kind)) {
    advance();
    return true;
  }
  return false;
}

bool Parser::isAtEnd() const {
  return current_ >= tokens_.size() ||
         tokens_[current_].kind == TokenKind::EndOfFile;
}

bool Parser::isNamedVerb(const Token &token) const {
  return token.kind == TokenKind::Identifier &&
         (isOperandName(token.text) || isWrittenFunction(token.text) ||
          importedVerbs_.contains(std::string(token.text)));
}

void Parser::noteCall(const std::string &name, const std::size_t arguments) {
  if (isOperandName(name)) operandCalls_[name].insert(arguments);
}

bool Parser::isVerbAt(std::size_t offset) const {
  const Token &token = peek(offset);
  return isVerb(token.kind) || isNamedVerbAt(offset);
}

bool Parser::isNamedVerbAt(std::size_t offset) const {
  if (check(TokenKind::LBrace, offset) && isFunctionAt(current_ + offset))
    return !check(TokenKind::LBracket,
                  closingBrace(current_ + offset) + 1 - current_);
  return isNamedVerb(peek(offset)) && !isImportedValue(peek(offset)) &&
         !check(TokenKind::LBracket, offset + 1);
}

bool Parser::isImportedValue(const Token &token) const {
  return token.kind == TokenKind::Identifier &&
         importedValues_.contains(std::string(token.text));
}

// `import 'path' (name name ...)`, names separated by spaces or commas.
ImportDeclaration Parser::parseImport() {
  const Token keyword = advance();
  const auto where    = [&](const Token &token) {
    return " at line " + std::to_string(token.location.line) + ", column " +
           std::to_string(token.location.column);
  };
  if (!check(TokenKind::String))
    throw std::runtime_error("import needs a quoted module path" +
                             where(peek()));
  ImportDeclaration declaration{.modulePath = advance().stringValue,
                                .names      = {},
                                .location   = keyword.location};
  if (!match(TokenKind::LParen))
    throw std::runtime_error("import needs a parenthesised list of names" +
                             where(peek()));
  while (!check(TokenKind::RParen)) {
    if (isAtEnd() || !check(TokenKind::Identifier))
      throw std::runtime_error("import lists names in parentheses" +
                               where(peek()));
    auto &imported =
        declaration.names.emplace_back(std::string{advance().text});
    if (check(TokenKind::Identifier) && peek().text == "as") {
      advance();
      if (!check(TokenKind::Identifier))
        throw std::runtime_error("import needs a name after `as`" +
                                 where(peek()));
      imported.local = std::string{advance().text};
    }
    if (check(TokenKind::String)) imported.signature = advance().stringValue;
    if (!importedVerbs_.insert(imported.local).second)
      throw std::runtime_error("duplicate import of " + imported.local);
    if (isValue_ && isValue_(declaration.modulePath, imported.name))
      importedValues_.insert(imported.local);
    match(TokenKind::Catenate);
  }
  advance(); // )
  if (declaration.names.empty())
    throw std::runtime_error("import names no export" + where(keyword));
  return declaration;
}

bool Parser::readsUnset(const std::string_view name) const {
  // An expression is evaluated from its left end, and an assignment after its
  // value, so the first place that names it decides, or the value given there.
  std::size_t begin = 0;
  std::size_t end   = tokens_.size();
  // A function in braces has arguments of its own.
  const bool own        = name == kLeftArgument || name == kRightArgument;
  const auto inFunction = [&](const std::size_t at) {
    return own && std::ranges::any_of(functionTokens_, [&](const auto &tokens) {
             return tokens.first <= at && at < tokens.second;
           });
  };
  while (true) {
    while (begin < end && (tokens_[begin].text != name || inFunction(begin)))
      ++begin;
    if (begin == end) return false;
    if (begin + 1 == end || !isAssignToken(tokens_[begin + 1].kind))
      return true;
    begin += 2;
    // The value ends with its statement or the brackets around it.
    std::size_t open = 0;
    for (std::size_t at = begin; at < end; ++at) {
      const auto kind = tokens_[at].kind;
      if (kind == TokenKind::LParen || kind == TokenKind::LBracket) ++open;
      const bool closes =
          kind == TokenKind::RParen || kind == TokenKind::RBracket;
      if (kind == TokenKind::Newline ||
          (open == 0 && (closes || kind == TokenKind::Semicolon)))
        end = at;
      else if (closes)
        --open;
    }
  }
}

std::shared_ptr<Program> Parser::parseProgram() {
  SourceLocation loc = peek().location;
  std::vector<std::shared_ptr<AstNode>> stmts;

  while (!isAtEnd()) {
    // Skip extra newlines and semicolons
    while (match(TokenKind::Newline) || match(TokenKind::Semicolon)) {
    }
    if (isAtEnd()) break;

    // Imports come first, so every use of a name follows its import.
    if (check(TokenKind::Import)) {
      if (!stmts.empty())
        throw std::runtime_error(
            "import must come before the program's expressions, at line " +
            std::to_string(peek().location.line));
      imports_.push_back(parseImport());
      while (match(TokenKind::Newline) || match(TokenKind::Semicolon)) {
      }
      continue;
    }

    auto stmt = parseStatement();
    if (stmt) {
      stmts.push_back(std::move(stmt));
    } else if (!isAtEnd()) {
      throw std::runtime_error(
          "Unexpected token '" + std::string(peek().text) + "' at line " +
          std::to_string(peek().location.line) + ", column " +
          std::to_string(peek().location.column));
    }

    // Statements may be delimited by newlines or semicolons
    while (match(TokenKind::Newline) || match(TokenKind::Semicolon)) {
    }
  }

  std::vector<ProgramArgument> arguments;
  for (const auto argument :
       {kLeftOperand, kRightOperand, kLeftArgument, kRightArgument}) {
    // An import may take one of these names, which is then its verb.
    if (importedVerbs_.contains(std::string{argument}) || !readsUnset(argument))
      continue;
    auto &given = arguments.emplace_back(std::string{argument},
                                         isOperandName(argument), std::nullopt);
    if (const auto calls = operandCalls_.find(given.name);
        calls != operandCalls_.end() && calls->second.size() == 1)
      given.arity = *calls->second.begin();
  }
  if (!literals_.empty())
    imports_.push_back({.modulePath = std::string{shapeModulePath},
                        .names      = literals_.imports(),
                        .location   = loc});
  return std::make_shared<Program>(loc, std::move(stmts), std::move(imports_),
                                   std::move(arguments), std::move(functions_));
}

std::shared_ptr<AstNode> Parser::parseExpression() { return parseSubExpr(); }

std::shared_ptr<AstNode> Parser::parseStatement() { return parseSubExpr(); }

std::shared_ptr<AstNode> Parser::parseSubExpr() {
  if (isAtEnd() || check(TokenKind::Newline) || check(TokenKind::Semicolon) ||
      check(TokenKind::RParen) || check(TokenKind::RBracket) ||
      check(TokenKind::RBrace)) {
    return nullptr;
  }

  // 0. A verb alone between brackets is that function: fold[+; 0; v]
  if (isVerb(peek().kind) &&
      (check(TokenKind::RBracket, 1) || check(TokenKind::Semicolon, 1))) {
    const Token &verb = advance();
    return std::make_shared<VerbExpr>(verb.location, dyadicKindOf(verb));
  }

  // 1. Assignment: name ← expr or name =. expr
  if (check(TokenKind::Identifier) && isAssignToken(peek(1).kind)) {
    if (isNamedVerb(peek()))
      throw std::runtime_error("cannot assign to " + verbText(peek().text));
    Token idTok = advance();
    advance(); // consume assignment token
    auto val = parseSubExpr();
    return std::make_shared<AssignExpr>(idTok.location, std::string(idTok.text),
                                        std::move(val));
  }

  // 2. Expression starting directly with a verb or operator
  if (isVerbAt() || peek().kind == TokenKind::OuterProduct ||
      peek().kind == TokenKind::Quad || peek().kind == TokenKind::QuadRead ||
      peek().kind == TokenKind::QuadSplit) {
    return parseVerbOrDerived(nullptr);
  }

  // 3. Expression starting with a noun / strand
  auto leftNoun = parseNounStrand();
  if (!leftNoun) {
    return nullptr;
  }

  // Check if followed by a verb or operator (dyadic)
  if (!isAtEnd() &&
      (isVerbAt() || peek().kind == TokenKind::OuterProduct ||
       peek().kind == TokenKind::Compress || isConjunction(peek().kind))) {
    return parseVerbOrDerived(std::move(leftNoun));
  }

  return leftNoun;
}

std::shared_ptr<AstNode>
Parser::parseVerbOrDerived(std::shared_ptr<AstNode> leftNoun) {
  SourceLocation loc = peek().location;

  // Outer Product conjunction: ∘. or o. or table.
  if (peek().kind == TokenKind::OuterProduct) {
    advance(); // consume ∘.
    if (isAtEnd()) {
      return nullptr;
    }
    Token verbTok = takeVerb();
    std::shared_ptr<AstNode> verb;
    if (isNamedVerb(verbTok)) {
      verb = std::make_shared<IdentifierExpr>(verbTok.location,
                                              std::string(verbTok.text));
      noteCall(std::string(verbTok.text), 2);
    } else {
      verb =
          std::make_shared<VerbExpr>(verbTok.location, dyadicKindOf(verbTok));
    }
    auto derivedVerb = std::make_shared<ConjunctionExpr>(
        loc, TokenKind::OuterProduct, std::move(verb), nullptr);

    auto right = parseSubExpr();
    if (leftNoun) {
      return std::make_shared<DyadicExpr>(loc, derivedVerb, std::move(leftNoun),
                                          std::move(right));
    }
    return std::make_shared<MonadicExpr>(loc, derivedVerb, std::move(right));
  }

  // Direct conjunction after noun (e.g. W ⌸ ≢¨ W or A " 1 B)
  if (leftNoun && isConjunction(peek().kind)) {
    Token conjTok = advance();
    auto right    = parseSubExpr();
    return std::make_shared<ConjunctionExpr>(
        loc, conjTok.kind, std::move(leftNoun), std::move(right));
  }

  // Quad functions
  if (check(TokenKind::QuadRead) || check(TokenKind::QuadSplit) ||
      check(TokenKind::Quad)) {
    Token qTok = advance();
    auto arg   = parseSubExpr();
    return std::make_shared<QuadExpr>(qTok.location, qTok.kind, std::move(arg));
  }

  // Standard verb
  Token verbTok = takeVerb();
  std::shared_ptr<AstNode> customVerb;

  // A named verb is called with one argument (monadic) or two (dyadic, the
  // left first), or once per cell of its operand by ¨, / or \\.
  if (isNamedVerb(verbTok)) {
    customVerb = std::make_shared<IdentifierExpr>(verbTok.location,
                                                  std::string(verbTok.text));
    if (!isAtEnd() &&
        (isConjunction(peek().kind) || peek().kind == TokenKind::Compress))
      throw std::runtime_error(verbText(verbTok.text) +
                               " takes no conjunction but ∘.");
    if (!isAtEnd() && isAdverb(peek().kind)) {
      if (leftNoun)
        throw std::runtime_error(verbText(verbTok.text) +
                                 " takes an adverb with one operand only");
      const Token adverb = advance();
      noteCall(std::string(verbTok.text),
               adverb.kind == TokenKind::Each ? 1 : 2);
      customVerb   = std::make_shared<AdverbExpr>(adverb.location, adverb.kind,
                                                  std::move(customVerb));
      auto operand = parseSubExpr();
      if (!operand)
        throw std::runtime_error("Missing right operand for " +
                                 std::string(verbTok.text));
      return std::make_shared<MonadicExpr>(loc, customVerb, std::move(operand));
    }
  }

  // Check if followed by an adverb: / (reduce), \ (scan), ¨ (each), ⌿
  // (compress)
  if (customVerb) {
    // bound above
  } else if (!isAtEnd() && isAdverb(peek().kind)) {
    Token advTok = advance();
    customVerb   = std::make_shared<AdverbExpr>(
        advTok.location, advTok.kind,
        std::make_shared<VerbExpr>(verbTok.location, dyadicKindOf(verbTok)));
  } else if (!isAtEnd() && isConjunction(peek().kind)) {
    // Followed by conjunction: ⍤ (rank) or ⌸ (key)
    Token conjTok = advance();
    auto conjArg  = parsePrimary();
    customVerb    = std::make_shared<ConjunctionExpr>(
        conjTok.location, conjTok.kind,
        std::make_shared<VerbExpr>(verbTok.location, verbTok.kind),
        std::move(conjArg));
  }

  auto right = parseSubExpr();
  // A name with nothing on either side is a call with no argument, as another
  // program's view is; `⍺⍺` is the function itself.
  if (!right && !leftNoun && isNamedVerb(verbTok)) {
    return std::make_shared<MonadicExpr>(loc, customVerb, nullptr);
  }
  if (!right) {
    throw std::runtime_error("Missing right operand for " +
                             (isWrittenFunction(verbTok.text)
                                  ? verbText(verbTok.text)
                                  : std::string(verbTok.text)));
  }

  if (customVerb && isNamedVerb(verbTok))
    noteCall(std::string(verbTok.text), leftNoun ? 2 : 1);
  if (leftNoun) {
    if (customVerb) {
      return std::make_shared<DyadicExpr>(loc, customVerb, std::move(leftNoun),
                                          std::move(right));
    }
    return std::make_shared<DyadicExpr>(loc, dyadicKindOf(verbTok),
                                        std::move(leftNoun), std::move(right));
  }

  if (customVerb) {
    return std::make_shared<MonadicExpr>(loc, customVerb, std::move(right));
  }
  return std::make_shared<MonadicExpr>(loc, verbTok.kind, std::move(right));
}

std::shared_ptr<AstNode> Parser::parseNounStrand() {
  SourceLocation loc = peek().location;
  auto first         = parsePrimary();
  if (!first) {
    return nullptr;
  }

  std::vector<std::shared_ptr<AstNode>> strand;
  strand.push_back(std::move(first));

  while (!isAtEnd() && isNounToken(peek().kind) && !isNamedVerbAt()) {
    auto next = parsePrimary();
    if (!next) break;
    strand.push_back(std::move(next));
  }

  if (strand.size() == 1) {
    return strand[0];
  }

  return std::make_shared<VectorExpr>(loc, std::move(strand));
}

// -- Shape literals ----------------------------------------------------------

struct Parser::ShapeSyntax {
  using Expr  = std::shared_ptr<AstNode>;
  using Error = std::runtime_error;

  Parser &parser;
  SourceLocation location{parser.peek().location};
  /// Whether a rule named a dimension or a wildcard.
  bool named{false};

  bool take(const ShapeMark mark) {
    parser.skipNewlines();
    switch (mark) {
    case ShapeMark::All:
      return parser.peek().text == "*" && take(TokenKind::Times);
    case ShapeMark::Nothing:
      return parser.check(TokenKind::Times, 1) && take(TokenKind::Bang) &&
             take(TokenKind::Times);
    case ShapeMark::Not:
      return take(TokenKind::Bang);
    case ShapeMark::Value:
      return take(TokenKind::Colon);
    case ShapeMark::Default:
      return take(TokenKind::Default);
    case ShapeMark::Computed:
      return parser.peek().text == ":=" && take(TokenKind::Assign);
    case ShapeMark::Pivot:
      // `<=` and `>` are verbs elsewhere, which a rule's dimension has none of.
      return parser.check(TokenKind::Disclose, 1) &&
             parser.peek().text == "<=" && take(TokenKind::LessEqual) &&
             take(TokenKind::Disclose);
    }
    return false;
  }
  std::optional<std::string> dimension() {
    if (!parser.check(TokenKind::Dimension)) return std::nullopt;
    named = true;
    return parser.advance().stringValue;
  }
  std::expected<Expr, Error> value() {
    parser.skipNewlines();
    auto out = parser.parseSubExpr();
    if (!out) return std::unexpected(error("a shape rule lacks its value"));
    return out;
  }
  static bool plain(const Expr &value) {
    return dynamic_cast<const ScalarExpr *>(value.get()) != nullptr;
  }
  [[nodiscard]] Expr text(std::string text) const {
    return std::make_shared<ScalarExpr>(location, std::move(text));
  }
  [[nodiscard]] Expr call(const std::string_view routine,
                          std::vector<Expr> arguments) const {
    return std::make_shared<IndexingExpr>(
        location,
        std::make_shared<IdentifierExpr>(location,
                                         parser.literals_.use(routine)),
        std::move(arguments));
  }
  [[nodiscard]] Error error(const std::string &message) const {
    return Error(message + " at line " + std::to_string(location.line) +
                 ", column " + std::to_string(location.column));
  }

private:
  bool take(const TokenKind kind) {
    named = named || kind == TokenKind::Times;
    return parser.match(kind);
  }
};

void Parser::skipNewlines() {
  while (match(TokenKind::Newline)) {
  }
}

std::shared_ptr<AstNode> Parser::parseDimension() {
  ShapeSyntax syntax{*this};
  std::string written = *syntax.dimension();
  // Either way along a dimension is no axis, only a step of a path.
  if (written.starts_with('~'))
    return dimensionValue(syntax, std::move(written));
  const bool negward = written.starts_with('-');
  // What another language gets for it, which has no axes.
  if (negward) literals_.use("step");
  if (negward || written.starts_with('+')) written.erase(0, 1);
  return std::make_shared<DimensionExpr>(syntax.location, std::move(written),
                                         negward);
}

std::shared_ptr<AstNode> Parser::parseShape() {
  ShapeSyntax syntax{*this};
  const auto location = syntax.location;
  advance(); // {
  skipNewlines();
  if (check(TokenKind::RBrace))
    throw syntax.error(std::string{emptyShapeMessage});
  std::vector<std::shared_ptr<AstNode>> rules;
  do {
    skipNewlines();
    syntax.location = peek().location;
    auto rule       = readShapeRule(syntax);
    if (!rule) throw rule.error();
    rules.push_back(std::move(*rule));
    skipNewlines();
  } while (match(TokenKind::Semicolon));
  syntax.location = peek().location;
  if (!match(TokenKind::RBrace))
    throw syntax.error("Expected ';' or '}' after a shape rule");
  syntax.location = location;
  if (!syntax.named && rules.size() == 1)
    throw syntax.error("Braces hold a shape, and this one names no dimension "
                       "and no wildcard");
  return combinedShape(syntax, std::move(rules));
}

// -- Functions in braces -----------------------------------------------------

std::size_t Parser::closingBrace(const std::size_t open) const {
  std::size_t depth = 0;
  for (std::size_t at = open; at < tokens_.size(); ++at) {
    if (tokens_[at].kind == TokenKind::LBrace) ++depth;
    if (tokens_[at].kind == TokenKind::RBrace && --depth == 0) return at;
  }
  return tokens_.size();
}

bool Parser::isFunctionAt(const std::size_t open) const {
  const auto end     = closingBrace(open);
  std::size_t inside = 0;
  std::size_t count  = 0;
  const Token *first = nullptr;
  for (std::size_t at = open + 1; at < end; ++at) {
    const auto kind = tokens_[at].kind;
    if (kind == TokenKind::Newline) continue;
    if (inside == 0) {
      // What only the rules of a shape have.
      if (kind == TokenKind::Semicolon || kind == TokenKind::Colon ||
          kind == TokenKind::Default || kind == TokenKind::Bang)
        return false;
      if (kind == TokenKind::Dimension && at + 2 < end &&
          (tokens_[at + 1].text == ":=" ||
           (tokens_[at + 1].text == "<=" &&
            tokens_[at + 2].kind == TokenKind::Disclose)))
        return false;
    }
    if (first == nullptr) first = &tokens_[at];
    ++count;
    if (kind == TokenKind::LParen || kind == TokenKind::LBracket) ++inside;
    if ((kind == TokenKind::RParen || kind == TokenKind::RBracket) &&
        inside != 0)
      --inside;
    if (kind == TokenKind::LBrace) at = closingBrace(at);
  }
  // `{d.x}` and `{*}` are shapes too, and one value alone is neither.
  return first != nullptr &&
         (count > 1 || first->kind == TokenKind::Identifier);
}

std::string_view Parser::parseFunction() {
  const auto open     = current_;
  const auto end      = closingBrace(open);
  const auto location = peek().location;
  const auto refuse   = [&](const std::string &why) {
    throw std::runtime_error("a function in braces " + why + ", at line " +
                               std::to_string(location.line) + ", column " +
                               std::to_string(location.column));
  };
  if (end == tokens_.size()) refuse("lacks its '}'");
  WrittenFunction out;
  std::size_t inner = open;
  for (std::size_t at = open + 1; at < end; ++at) {
    const auto &token = tokens_[at];
    if (isAssignToken(token.kind))
      refuse("is one expression, which gives no name a value");
    if (token.kind == TokenKind::Quad || token.kind == TokenKind::QuadRead ||
        token.kind == TokenKind::QuadSplit)
      refuse("reads and prints nothing");
    if (token.kind == TokenKind::LBrace && at > inner && isFunctionAt(at))
      inner = closingBrace(at);
    if (token.kind != TokenKind::Identifier) continue;
    if (token.text != kLeftArgument && token.text != kRightArgument)
      out.names.emplace(token.text);
    // The arguments of a function inside it are that one's.
    else if (at > inner && token.text == kLeftArgument)
      out.dyadic = true;
  }
  advance(); // {
  skipNewlines();
  out.body = parseSubExpr();
  skipNewlines();
  if (!out.body) refuse("lacks its expression");
  if (current_ != end) refuse("is one expression");
  advance(); // }
  functionTokens_.emplace_back(open, end + 1);
  return functions_
      .insert_or_assign(std::string{kWrittenFunction} +
                            std::to_string(location.line) + ":" +
                            std::to_string(location.column),
                        std::move(out))
      .first->first;
}

Token Parser::takeVerb() {
  if (!check(TokenKind::LBrace) || !isFunctionAt(current_)) return advance();
  Token out{.kind = TokenKind::Identifier, .text = {}};
  out.location    = peek().location;
  out.text        = parseFunction();
  out.stringValue = std::string{out.text};
  return out;
}

void Parser::close(const TokenKind closing, const Token &open) {
  if (match(closing)) return;
  throw std::runtime_error(
      "Expected '" + std::string(closing == TokenKind::RParen ? ")" : "]") +
      "' for the '" + std::string(open.text) + "' at line " +
      std::to_string(open.location.line) + ", column " +
      std::to_string(open.location.column));
}

std::shared_ptr<AstNode> Parser::parseBrackets(std::shared_ptr<AstNode> node,
                                               const std::string *name) {
  const auto location = node->location();
  for (; check(TokenKind::LBracket); name = nullptr) {
    const Token open = advance();
    std::vector<std::shared_ptr<AstNode>> indices;
    if (!check(TokenKind::RBracket)) {
      indices.push_back(parseSubExpr());
      while (match(TokenKind::Semicolon)) indices.push_back(parseSubExpr());
    }
    close(TokenKind::RBracket, open);
    // Brackets after the first are on what the call answers.
    if (name != nullptr) noteCall(*name, indices.size());
    node = std::make_shared<IndexingExpr>(location, std::move(node),
                                          std::move(indices));
  }
  return node;
}

std::shared_ptr<AstNode> Parser::parsePrimary() {
  if (isAtEnd()) {
    return nullptr;
  }

  Token tok = peek();

  if (tok.kind == TokenKind::Number) {
    advance();
    if (tok.isFloat) {
      return std::make_shared<ScalarExpr>(tok.location, tok.floatValue, true);
    }
    return std::make_shared<ScalarExpr>(tok.location, tok.intValue);
  }

  if (tok.kind == TokenKind::String) {
    advance();
    return std::make_shared<ScalarExpr>(tok.location, tok.stringValue);
  }

  if (tok.kind == TokenKind::Dimension) return parseDimension();
  if (tok.kind == TokenKind::LBrace) {
    if (!isFunctionAt(current_)) return parseShape();
    const std::string name{parseFunction()};
    // A call of it, as only brackets after it make it a noun.
    return parseBrackets(std::make_shared<IdentifierExpr>(tok.location, name),
                         &name);
  }

  if (tok.kind == TokenKind::Identifier && isImportedValue(tok)) {
    advance();
    // `(main)[2]` indexes it; `main[]` is the call it already is.
    if (check(TokenKind::LBracket) && check(TokenKind::RBracket, 1)) {
      advance();
      advance();
    }
    return std::make_shared<MonadicExpr>(
        tok.location,
        std::make_shared<IdentifierExpr>(tok.location, std::string(tok.text)),
        nullptr);
  }

  if (tok.kind == TokenKind::Identifier) {
    advance();
    return parseBrackets(
        std::make_shared<IdentifierExpr>(tok.location, tok.stringValue),
        &tok.stringValue);
  }

  if (match(TokenKind::LParen)) {
    auto inner = parseSubExpr();
    close(TokenKind::RParen, tok);
    if (!inner) return nullptr;
    // Parenthesized expression could also be indexed: (expr)[index]
    return parseBrackets(std::move(inner), nullptr);
  }

  return nullptr;
}

} // namespace xanadu::vpl
