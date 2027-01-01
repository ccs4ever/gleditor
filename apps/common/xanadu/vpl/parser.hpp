/**
 * @file parser.hpp
 * @brief Right-to-left recursive descent array parser for VPL.
 *
 * Implements APL right-to-left evaluation order, dynamic valence resolution,
 * vector stranding, adverb and conjunction operator derivations, and
 * assignments.
 */
#ifndef COMMON_XANADU_VPL_PARSER_HPP
#define COMMON_XANADU_VPL_PARSER_HPP

#include <cstddef>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

#include "common/xanadu/shape_literal.hpp"
#include "common/xanadu/vpl/ast.hpp"
#include "common/xanadu/vpl/lexer.hpp"
#include "common/xanadu/vpl/token.hpp"

namespace xanadu::vpl {

class Parser {
public:
  /// Whether the export of a name in the module at a path takes no argument,
  /// so the name is a value and no verb: another program's view. Without one,
  /// every imported name is a verb.
  using IsValue =
      std::function<bool(const std::string &path, const std::string &name)>;
  explicit Parser(std::string_view source, IsValue isValue = {});
  explicit Parser(std::vector<Token> tokens);

  /// Parse entire source into a Program containing statements/expressions.
  std::shared_ptr<Program> parseProgram();

  /// Parse a single expression.
  std::shared_ptr<AstNode> parseExpression();

private:
  [[nodiscard]] const Token &peek(std::size_t offset = 0) const;
  const Token &advance();
  [[nodiscard]] bool check(TokenKind kind, std::size_t offset = 0) const;
  bool match(TokenKind kind);
  [[nodiscard]] bool isAtEnd() const;

  std::shared_ptr<AstNode> parseStatement();
  std::shared_ptr<AstNode> parseSubExpr();
  std::shared_ptr<AstNode>
  parseVerbOrDerived(std::shared_ptr<AstNode> leftNoun);
  std::shared_ptr<AstNode> parseNounStrand();
  std::shared_ptr<AstNode> parsePrimary();
  struct ShapeSyntax; ///< shape_literal.hpp's Syntax over this parser
  std::shared_ptr<AstNode> parseDimension();
  std::shared_ptr<AstNode> parseShape();
  /// Where the brace at token @p open is closed; the end of the program where
  /// it is not.
  [[nodiscard]] std::size_t closingBrace(std::size_t open) const;
  /// Whether token @p open starts a function in braces: braces with no rule of
  /// a shape in them.
  [[nodiscard]] bool isFunctionAt(std::size_t open) const;
  /// Reads the function in braces at the cursor and answers its name.
  std::string_view parseFunction();
  /// The verb at the cursor, a function in braces by its name.
  Token takeVerb();
  /// Takes the bracket that closes @p open, which the program has to have.
  void close(TokenKind closing, const Token &open);
  /// `[a; b]` after @p node, however often.
  std::shared_ptr<AstNode> parseBrackets(std::shared_ptr<AstNode> node,
                                         const std::string *name);
  void skipNewlines();
  ImportDeclaration parseImport();

  /// A verb token, or a name that is a verb: one an `import` bound, `⍺⍺` or
  /// `⍵⍵`.
  [[nodiscard]] bool isVerbAt(std::size_t offset = 0) const;
  [[nodiscard]] bool isNamedVerb(const Token &token) const;
  /// A named verb at the cursor that is applied to its left or right, not
  /// called as `f[a; b]`, which is a noun.
  [[nodiscard]] bool isNamedVerbAt(std::size_t offset = 0) const;
  [[nodiscard]] bool isImportedValue(const Token &token) const;

  /// Notes a call of @p name, when it is `⍺⍺` or `⍵⍵`, with @p arguments.
  void noteCall(const std::string &name, std::size_t arguments);

  /// Whether the program reads @p name before it gives it a value: it is then
  /// an argument.
  [[nodiscard]] bool readsUnset(std::string_view name) const;

  std::vector<Token> tokens_;
  std::size_t current_{0};
  std::vector<ImportDeclaration> imports_;
  std::unordered_set<std::string> importedVerbs_;
  std::unordered_set<std::string> importedValues_;
  IsValue isValue_;
  ShapeRoutines literals_;
  WrittenFunctions functions_;
  /// The tokens of each function in braces: its first and the one after it.
  std::vector<std::pair<std::size_t, std::size_t>> functionTokens_;
  /// How many arguments the calls of `⍺⍺` and of `⍵⍵` pass.
  std::map<std::string, std::set<std::size_t>> operandCalls_;
};

} // namespace xanadu::vpl

#endif // COMMON_XANADU_VPL_PARSER_HPP
