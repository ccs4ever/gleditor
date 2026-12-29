/**
 * @file lazy_syntax.hpp
 * @brief Where a VQL program's lazy values are made and looked at.
 *
 * A lazy value lives in three places: a `lazy` parameter, a `let` whose value
 * is written `lazy(...)`, and an argument written `lazy(...)`. This pass marks
 * each place that makes one, and each reference that looks at one, as a call of
 * an internal function the compiler lowers to the operations of `ext.lazy`; no
 * other part of the compiler has to know which cells may be lazy. A program
 * without lazy syntax is left as it is.
 */
#ifndef COMMON_XANADU_VQL_LAZY_SYNTAX_HPP
#define COMMON_XANADU_VQL_LAZY_SYNTAX_HPP

#include "common/xanadu/vortex/shape_limits.hpp"
#include "common/xanadu/vql/ast.hpp"

#include <cstddef>
#include <optional>
#include <string_view>

namespace xanadu::vql {

/// `lazy(e)` where a lazy value may stand: makes one.
inline constexpr std::string_view kDelayCall = "#delay";
/// A lazy variable passed on unlooked at.
inline constexpr std::string_view kPassLazyCall = "#lazy";
/// A lazy variable looked at. A second argument is a lambda whose formal
/// carries the declared type, checked when the value is.
inline constexpr std::string_view kLookCall = "#look";

/// `lazy` and `force`, and the internal calls above. None writes a cell.
[[nodiscard]] bool isLazyFunction(std::string_view name) noexcept;

/// @p query with its lazy values marked, or nothing when it has none.
/// @throws QueryRefusal for a delayed expression that has an effect, and for
/// one nested too deeply.
[[nodiscard]] std::optional<QueryExpression>
markLazyValues(const QueryExpression &query,
               std::size_t maxTerms = zigzag::vortex::defaultExpressionMaxDepth);

} // namespace xanadu::vql

#endif // COMMON_XANADU_VQL_LAZY_SYNTAX_HPP
