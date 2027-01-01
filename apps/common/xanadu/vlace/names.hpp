/**
 * @file names.hpp
 * @brief Which names an expression uses and which a pattern binds, and from
 *        these the order in which a set of definitions can be typed (§5.5).
 */
#ifndef COMMON_XANADU_VLACE_NAMES_HPP
#define COMMON_XANADU_VLACE_NAMES_HPP

#include <cstddef>
#include <span>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

#include "common/xanadu/vlace/ast.hpp"

namespace xanadu::vlace {

/// The names that @p pattern binds.
[[nodiscard]] std::vector<std::string_view>
boundNames(const PatternNode &pattern);

/// One definition of a program or a `letrec`: `name params... = body`.
struct Definition {
  std::string_view name;
  std::span<const Pattern> params;
  const ExprNode *body{nullptr};
  SourceLocation loc{};
};

/// The indexes of @p definitions in groups, each of definitions that use one
/// another, in an order where every group comes after those it uses. Without a
/// dependency the order is theirs.
[[nodiscard]] std::vector<std::vector<std::size_t>>
definitionGroups(std::span<const Definition> definitions);

} // namespace xanadu::vlace

#endif // COMMON_XANADU_VLACE_NAMES_HPP
