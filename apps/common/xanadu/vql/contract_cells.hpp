/**
 * @file contract_cells.hpp
 * @brief A type contract is data: a tree of cells, read by the VM as it is.
 *
 * A contract was once VQL source text in a constant cell that the VM parsed
 * again each time it ran, which made the VM depend on the VQL parser for a
 * fact the compiler already knew. The compiler now writes the type it checked
 * as cells, in the vocabulary shape_cells.hpp uses for a shape's rules:
 *
 *  - a type root carries a one-cell closed rank on d.vql.contract (the same
 *    marker idiom as d.vql.shape), so a type is told from a plain cell by the
 *    cell itself. Text that spells a contract is not one;
 *  - its union members are a rank on d.vql.member. A member's own text is the
 *    basic type's spelling, a contextual or generic type's name, and its
 *    d.vql.kind cell says which: basic, contextual, generic, shape or nested;
 *  - a generic type's arguments are type roots chained on d.vql.arg; a nested
 *    (parenthesised) type is one root on d.vql.nested;
 *  - a shape member heads its fields on d.vql.rule, as a shape does. A
 *    refinement (`Cell { ... }`) is a cell on d.vql.refine heading the same
 *    rank. A field's text is its dimension; its d.vql.kind is `dim` or
 *    `context`; d.vql.dir and d.vql.bidir are scalar cells; d.vql.to holds the
 *    variable it binds; d.vql.type is the root of its type;
 *  - a field default is exactly one of d.vql.default (a typed scalar cell) or
 *    d.vql.alias (the name of a variable the compiler captured);
 *  - d.vql.optional on a member, linked to the member itself, is `?`.
 */
#ifndef COMMON_XANADU_VQL_CONTRACT_CELLS_HPP
#define COMMON_XANADU_VQL_CONTRACT_CELLS_HPP

#include <cstddef>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "common/xanadu/vortex/vortex_core.hpp"
#include "common/xanadu/vql/ast.hpp"
#include "common/xanadu/vql/compile_limits.hpp"

namespace xanadu::vql {

inline constexpr std::string_view contractMarkerDimension   = "d.vql.contract";
inline constexpr std::string_view contractMemberDimension   = "d.vql.member";
inline constexpr std::string_view contractArgDimension      = "d.vql.arg";
inline constexpr std::string_view contractRefineDimension   = "d.vql.refine";
inline constexpr std::string_view contractOptionalDimension = "d.vql.optional";
inline constexpr std::string_view contractTypeDimension     = "d.vql.type";
inline constexpr std::string_view contractDefaultDimension  = "d.vql.default";
inline constexpr std::string_view contractAliasDimension    = "d.vql.alias";

inline constexpr std::string_view contractKindBasic      = "basic";
inline constexpr std::string_view contractKindContextual = "contextual";
inline constexpr std::string_view contractKindGeneric    = "generic";
inline constexpr std::string_view contractKindShape      = "shape";
inline constexpr std::string_view contractKindNested     = "nested";
/// A field of kind shapeKindDim ("dim") names a dimension; this one is `.`.
inline constexpr std::string_view contractFieldContext = "context";

/// A malformed, unencodable or over-limit contract tree.
class ContractDescriptorError : public std::runtime_error {
public:
  using std::runtime_error::runtime_error;
};

/// Bounds are checked while walking, before an imported tree allocates an AST.
/// The defaults are the `vql.contract.*` settings in force when the struct is
/// made (compile_limits.hpp). A tree over either bound stops with that row's
/// key, as a `zigzag::BudgetExhausted`.
struct ContractLimits {
  std::size_t maxNodes{vqlCompileLimits()->contractMaxNodes};
  std::size_t maxNesting{vqlCompileLimits()->contractMaxNesting};
};

/// Whether a default anywhere in the type is computed rather than a literal.
[[nodiscard]] bool hasComputedDefault(const TypeExpr &type);

/// Names every contract dimension, minting those not yet there. The engine
/// does it when it is made, so the first contract does not mint a dimension
/// under a program's mark and keep the whole program (see VQLEngine).
void ensureContractDimensions(zigzag::vortex::VortexCore &core);

/// Writes @p type as a cell tree in the core's arena and returns its root.
/// Refuses by name a type no tree can carry (an empty union, a null argument).
[[nodiscard]] zigzag::CellRef
mintContractCells(zigzag::vortex::VortexCore &core, const TypeExpr &type);

/// Reads the tree at @p root back into a type. Nothing is minted: a dimension
/// the tree needs that the core does not name is a refusal, since no tree
/// could have been written without it.
[[nodiscard]] TypeExpr readContractCells(const zigzag::vortex::VortexCore &core,
                                         zigzag::CellRef root,
                                         ContractLimits limits = {});

/// Return sorted unique variable aliases used by field defaults. Throws when a
/// default requires evaluation beyond a scalar literal or variable alias.
[[nodiscard]] std::vector<std::string>
contractDefaultVariables(const TypeExpr &type);

} // namespace xanadu::vql

#endif // COMMON_XANADU_VQL_CONTRACT_CELLS_HPP
