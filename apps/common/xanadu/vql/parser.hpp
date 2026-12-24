/**
 * @file parser.hpp
 * @brief Recursive-descent parser for VQL v16.0 adhering strictly to formal
 * EBNF.
 */
#ifndef COMMON_XANADU_VQL_PARSER_HPP
#define COMMON_XANADU_VQL_PARSER_HPP

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "common/xanadu/limit_stop.hpp"
#include "common/xanadu/parse_nesting.hpp"
#include "common/xanadu/vql/ast.hpp"
#include "common/xanadu/vql/lexer.hpp"

namespace xanadu::vql {

class ParseError : public std::runtime_error, public xanadu::LimitKeyHolder {
public:
  ParseError(std::string_view message, SourceLocation loc);
  /// A refusal at a bound that is a `system://settings` row: @p key is that
  /// row's key, held as data (`xanadu::limitKeyOf`).
  ParseError(std::string_view message, SourceLocation loc,
             std::string_view key);

  [[nodiscard]] const SourceLocation &location() const noexcept { return loc_; }

private:
  SourceLocation loc_;
};

class Parser {
public:
  explicit Parser(std::string_view source);
  explicit Parser(Lexer lexer);

  /// Parses a complete VQL query expression.
  QueryExpression parseQuery();

  /// Parses a script body (sequence of statements).
  ScriptBody parseScriptBody();

  /// Parses a single statement.
  Statement parseStatement();

  /// Parses a watch statement.
  WatchStatement parseWatchStatement();

  /// Parses a perspective block.
  PerspectiveBlock parsePerspectiveBlock();

  /// Parses a mount declaration.
  MountDeclaration parseMountDeclaration();

  /// Parses an unmount declaration.
  UnmountDeclaration parseUnmountDeclaration();

  /// Parses a weave statement.
  WeaveStatement parseWeaveStatement();

  /// Parses a store anchor.
  StoreAnchor parseStoreAnchor();

  /// Parses a single path expression.
  PathExpression parsePathExpression(bool allowCloneTail = true);

  /// Parses an execution block (FLWOR).
  ExecutionBlock parseExecutionBlock();

  /// Parses a boolean expression.
  BooleanExpr parseBooleanExpr();

private:
  // Grammar parsing helpers
  AnchorNode parseAnchorNode();
  PathStep parsePathStep(bool requireSlash = true);
  StepSelector parseStepSelector();
  RangeClamp parseRangeClamp();
  CloneTail parseCloneTail();
  YieldMode parseYield();

  ForClause parseForClause();
  LetClause parseLetClause();
  WhereClause parseWhereClause();
  ActionClause parseActionClause();
  ReturnClause parseReturnClause();
  EffectClause parseEffectClause();
  ConditionalClause parseConditionalClause();

  BooleanTerm parseBooleanTerm();
  BooleanFactor parseBooleanFactor();
  ComparisonExpr parseComparisonExpr();
  PredicateTest parsePredicateTest();

  ValueExpr parseValueExpr();
  ValueExpr parseValueAtom();
  ValueExpr parseValueOrComparisonExpr();
  FunctionInvocation parseFunctionInvocation();
  std::shared_ptr<RuntimeClosureInvocation> parseRuntimeClosureInvocation();
  ValueExpr parseRuntimeClosureValue();
  std::variant<PathExpression, ValueExpr> parsePathOrApplication();
  std::optional<ValueExpr> parseIndexedCallee();
  std::shared_ptr<RuntimeClosureInvocation>
  parseClosureArguments(ValueExpr callee);
  [[nodiscard]] bool startsApplication();
  ValueExpr applyWhileCalled(ValueExpr callee);

  DefDeclaration parseDefDeclaration();
  ShapeLiteral parseShapeLiteral();
  /// Refuses a `:=` default following a shape rule's target.
  void refuseShapeDefault(const std::string &dimName);
  /// Consumes the `?:` of a shape default, or answers false when the next token
  /// is not `?`. Refuses `?:=`, `?::` and a gap by name.
  bool matchShapeDefaultMarker(const std::string &dimName);
  ShapeRule parseShapeRule();
  VersionPin parseVersionPin();
  VersionExpr parseVersionExpr();
  DestructurePattern parseDestructurePattern();
  DestructureField parseDestructureField();
  TypeExpr parseTypeExpr();
  PrimaryType parsePrimaryType();
  LambdaParam parseLambdaParam();
  std::vector<LambdaParam> parseLambdaParams();
  PathLambda parsePathLambda();
  bool isBlockBody();

  // Token stream navigation
  Token currentToken();
  Token peekToken();
  Token advance();
  [[nodiscard]] bool check(TokenKind kind) const;
  bool match(TokenKind kind);
  Token consume(TokenKind kind, std::string_view errorMessage);
  bool isNextTokenComparisonOperand();
  /// Refuses with `vql.parse.max_nesting` when @p level is past the bound.
  void checkNesting(const xanadu::NestingLevel &level) const;

  Lexer lexer_;
  Token current_;
  std::optional<TokenKind> previousKind_;
  bool hasLookahead_{false};
  Token lookahead_;
  std::size_t nesting_{0}; ///< open guarded productions
};

} // namespace xanadu::vql

#endif // COMMON_XANADU_VQL_PARSER_HPP
