/**
 * @file library.hpp
 * @brief Prolog's library, written in Prolog: the module std:prolog.
 */
#ifndef COMMON_XANADU_VPROLOG_LIBRARY_HPP
#define COMMON_XANADU_VPROLOG_LIBRARY_HPP

#include <string_view>

#include "common/xanadu/vortex/predicate_key.hpp"

namespace xanadu::vprolog {

/// The path the library is published at.
inline constexpr std::string_view kLibraryPath = "std:prolog";

/// The library's clauses. A name that begins with `$` is the library's own.
[[nodiscard]] std::string_view librarySource() noexcept;

/// Whether the library defines a predicate named @p name, of @p arity
/// arguments, or of any when it is absent. A program may define one itself:
/// its clauses then answer its goals, and the library's keep answering the
/// library's.
[[nodiscard]] bool isLibraryPredicate(std::string_view name);

} // namespace xanadu::vprolog

#endif // COMMON_XANADU_VPROLOG_LIBRARY_HPP
