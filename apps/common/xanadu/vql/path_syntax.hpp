/**
 * @file path_syntax.hpp
 * @brief The VQL syntax half of a rootless path value.
 *
 * path_cells.hpp (vortex/) is the cell vocabulary and the walker. Turning a
 * parsed VQL path expression into the steps that vocabulary mints is source
 * parsing, so it stays on this side of the line; nothing here is a cell or a
 * reader of one.
 */
#ifndef COMMON_XANADU_VQL_PATH_SYNTAX_HPP
#define COMMON_XANADU_VQL_PATH_SYNTAX_HPP

#include <expected>
#include <span>
#include <vector>

#include "common/xanadu/vortex/path_cells.hpp"
#include "common/xanadu/vql/ast.hpp"

namespace xanadu::vql {

/// Reads a rootless path expression (`/+d.fwd[1]`, as the parser makes it) as
/// steps. Refuses by name a `$name` (a free variable makes the path a closure),
/// a path anchored on `.` or anywhere else, and every step that is not a plain
/// signed dimension with at most a literal clamp.
[[nodiscard]] std::expected<std::vector<zigzag::vortex::PathStepSpec>,
                            zigzag::vortex::PathRefusal>
classifyFunctorPath(const PathExpression &expression);

/// The same over bare steps, for a path bound by `let` and kept as steps.
[[nodiscard]] std::expected<std::vector<zigzag::vortex::PathStepSpec>,
                            zigzag::vortex::PathRefusal>
classifyFunctorSteps(std::span<const PathStep> steps);

} // namespace xanadu::vql

#endif // COMMON_XANADU_VQL_PATH_SYNTAX_HPP