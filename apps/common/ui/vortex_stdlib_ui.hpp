/**
 * @file vortex_stdlib_ui.hpp
 * @brief The shared UI and bridge modules a VortexHost installs on its
 *        primary context: std:ui, std:nav-actions, std:bridge and
 *        std:zigzag-actions (vortex-module-abi.md §13.4, "Where the UI
 *        modules go").
 *
 * They are host routines whose effect the host owns (an Acknowledge routine
 * only acknowledges a raw call) and keymap actions the host dispatches by
 * name, so they live above the engine and are installed through the public
 * installer like any core module.
 */
#ifndef COMMON_UI_VORTEX_STDLIB_UI_HPP
#define COMMON_UI_VORTEX_STDLIB_UI_HPP

#include <span>

#include "common/xanadu/vortex/vortex_stdlib.hpp"

namespace zigzag::vortex {

/// The UI catalog's modules, in rank order, with their installer ids.
[[nodiscard]] std::span<const InstallerModuleRow> uiInstallerCatalog();

/// Installs every module of uiInstallerCatalog() on @p stdlib's core that is
/// not already there by path and id (PR-11).
void installUiModules(VortexStdLib &stdlib);

} // namespace zigzag::vortex

#endif // COMMON_UI_VORTEX_STDLIB_UI_HPP
