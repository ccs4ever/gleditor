/**
 * @file source_budget.hpp
 * @brief The lexical budget a source text is held to before it is parsed.
 *
 * A mesh worker is handed source over the wire and must bound the work of
 * reading it before a front end sees it: a token ceiling and a delimiter
 * nesting ceiling. The tokens are the front end's own, so a caller supplies
 * the lexer and this template supplies the one counting rule. It lives above
 * the front ends so a runtime can use it without including any of them.
 */
#ifndef COMMON_XANADU_SOURCE_BUDGET_HPP
#define COMMON_XANADU_SOURCE_BUDGET_HPP

#include <cstddef>
#include <expected>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace xanadu {

/// The token and nesting ceilings of one source. Zero means "none allowed",
/// as the source-size ceiling does at the caller.
struct SourceBudget {
  std::size_t tokens{0};
  std::size_t nesting{0};
};

/// Why a source was refused, as the message it always carried plus which
/// ceiling stopped it as data, so a caller that holds a row for that ceiling
/// can name the row without matching the text.
struct SourceBudgetStop : std::string {
  enum class Bound { None, Tokens, Nesting };
  Bound bound{Bound::None};

  SourceBudgetStop(const char *message) : std::string(message) {}
  SourceBudgetStop(const char *message, const Bound which)
      : std::string(message), bound(which) {}
};

/// Counts @p source's tokens and balanced delimiters against @p limits.
/// Quoting, comments and operator spellings are the lexer's, so the budget
/// counts exactly what that front end would parse.
template <class Lexer>
[[nodiscard]] std::expected<void, SourceBudgetStop>
checkTokenBudget(std::string_view source, SourceBudget limits) {
  Lexer lexer(source);
  std::vector<char> brackets;
  for (std::size_t count = 0;; ++count) {
    auto token = lexer.nextToken();
    using Kind = decltype(token.kind);
    if (token.kind == Kind::EndOfFile) break;
    if (token.kind == Kind::Error)
      return std::unexpected("Invalid source token");
    if (count >= limits.tokens)
      return std::unexpected(SourceBudgetStop{"Source token budget exhausted",
                                              SourceBudgetStop::Bound::Tokens});
    std::optional<char> delimiter;
    if constexpr (requires { Kind::OpenParen; }) {
      if (token.kind == Kind::OpenParen) delimiter = '(';
      if (token.kind == Kind::CloseParen) delimiter = ')';
      if (token.kind == Kind::OpenBracket) delimiter = '[';
      if (token.kind == Kind::CloseBracket) delimiter = ']';
      if (token.kind == Kind::OpenBrace) delimiter = '{';
      if (token.kind == Kind::CloseBrace) delimiter = '}';
    } else {
      if (token.kind == Kind::LParen) delimiter = '(';
      if (token.kind == Kind::RParen) delimiter = ')';
      if (token.kind == Kind::LBracket) delimiter = '[';
      if (token.kind == Kind::RBracket) delimiter = ']';
    }
    if (!delimiter) continue;
    if (*delimiter == '(' || *delimiter == '[' || *delimiter == '{') {
      brackets.push_back(*delimiter);
      if (brackets.size() > limits.nesting)
        return std::unexpected(
            SourceBudgetStop{"Source nesting budget exhausted",
                             SourceBudgetStop::Bound::Nesting});
    } else {
      const char opening = *delimiter == ')'   ? '('
                           : *delimiter == ']' ? '['
                                               : '{';
      if (brackets.empty() || brackets.back() != opening)
        return std::unexpected("Unbalanced source delimiters");
      brackets.pop_back();
    }
  }
  if (!brackets.empty()) return std::unexpected("Unbalanced source delimiters");
  return {};
}

} // namespace xanadu

#endif // COMMON_XANADU_SOURCE_BUDGET_HPP