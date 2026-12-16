/**
 * @file xuzz_stdlib.hpp
 * @brief The std:xuzz catalog: the application's keymap actions as a
 *        module, which xuzz installs on its host's primary context at
 *        startup through the public installer (vortex-module-abi.md §13.4,
 *        "Where the UI modules go").
 */
#ifndef XUZZ_XUZZ_STDLIB_HPP
#define XUZZ_XUZZ_STDLIB_HPP

#include <span>

#include "common/xanadu/vortex/vortex_stdlib.hpp"

namespace xuzz {

/// The catalog's module with its installer id.
[[nodiscard]] std::span<const zigzag::vortex::InstallerModuleRow>
xuzzInstallerCatalog();

/// Installs std:xuzz on @p stdlib's core unless it is already there by path
/// and id (PR-11).
void installXuzzModules(zigzag::vortex::VortexStdLib &stdlib);

} // namespace xuzz

#endif // XUZZ_XUZZ_STDLIB_HPP
