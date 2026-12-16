/**
 * @file projection_syntax.hpp
 * @brief Pure syntactic checks for the bounded native shape-projection form.
 */
#ifndef COMMON_XANADU_VQL_PROJECTION_SYNTAX_HPP
#define COMMON_XANADU_VQL_PROJECTION_SYNTAX_HPP

#include <vector>

#include "common/xanadu/vql/ast.hpp"

namespace xanadu::vql {

/// Whether a path uses only the read-only selectors supported by a projection
/// target. Binding and arena checks belong to the compiler.
[[nodiscard]] bool isSimpleProjectionPath(const PathExpression &path) noexcept;

/// Checks only the top-level rule syntax. Nested AST validation and bounded
/// traversal remain the caller's responsibility.
[[nodiscard]] bool
isStaticShapeProjectionSyntax(const ShapeLiteral &shape) noexcept;

/// For each rule of @p shape, whether it is a default that still applies after
/// the later rules (`+d.x ?: v`); false for every other rule. In source order:
/// a wildcard drops every pending default, a later rule on the same signed
/// edge replaces an earlier default (a plain `+d.x` keeps the edge and
/// assigns nothing), a negation of the dimension drops a default of either
/// sign, and a default after a set or another default on its edge is dropped
/// (the edge will exist). A default after a negation or a wildcard stands.
[[nodiscard]] std::vector<bool> survivingDefaults(const ShapeLiteral &shape);

} // namespace xanadu::vql

#endif // COMMON_XANADU_VQL_PROJECTION_SYNTAX_HPP
