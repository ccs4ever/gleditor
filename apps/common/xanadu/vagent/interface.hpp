/**
 * @file interface.hpp
 * @brief The declarations a VAgent module shares: its events, records,
 *        predicates, questions and capacities.
 *
 * They hold no code, so a program that imports one declares it for itself: the
 * compiler puts the declaration, and those of the same module it needs, among
 * the program's own. The module carries each as cells, on the payload of its
 * export (vortex-module-abi.md §11.3).
 */
#ifndef COMMON_XANADU_VAGENT_INTERFACE_HPP
#define COMMON_XANADU_VAGENT_INTERFACE_HPP

#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "common/xanadu/vagent/ast.hpp"
#include "common/xanadu/vortex/vortex_core.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"

namespace xanadu::vagent {

/// The payload block that carries a declaration on its Data export.
inline constexpr std::string_view kDeclarationPayload = "vagent.declaration";
inline constexpr std::uint32_t kDeclarationPayloadVersion = 1;

/// Whether another program can import a declaration of @p kind.
[[nodiscard]] bool isShared(DeclKind kind) noexcept;

/// @p decl as cells of @p core, for its payload; none when a condition of it
/// is written with code that no condition of a capacity needs.
[[nodiscard]] std::optional<zigzag::CellRef>
declarationCells(zigzag::vortex::VortexCore &core, const Decl &decl);

/// The declaration that the module current at @p path exports as @p name, and
/// each of the module's others that it names, itself first; empty when the
/// export is none.
[[nodiscard]] std::expected<std::vector<Decl>, std::string>
sharedDeclarations(const zigzag::vortex::VortexCore &core,
                   const std::string &path, const std::string &name);

/// Says that @p decl and all in it stand at @p loc, the import that brought
/// it: a diagnostic about it points into the program that imports it.
void placeAt(Decl &decl, SourceLocation loc);

/// Whether @p left and @p right declare the same, wherever they stand.
[[nodiscard]] bool sameDeclaration(const Decl &left, const Decl &right);

} // namespace xanadu::vagent

#endif // COMMON_XANADU_VAGENT_INTERFACE_HPP
