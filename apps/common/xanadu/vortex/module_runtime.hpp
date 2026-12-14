/**
 * @file module_runtime.hpp
 * @brief The engine side of the module ABI's Runtime and Context
 *        (vortex-module-abi.md §7.2, §7.14): what the producer surface and the
 *        engine's own tests reach behind module_abi.hpp.
 *
 * module_abi.hpp names no engine type, so a Context's arena, VM and stdlib
 * are reached only through this header, which a consumer does not include.
 */
#pragma once

#include <string_view>

#include "common/xanadu/vortex/module_abi.hpp"
#include "common/xanadu/vortex/module_builder.hpp"
#include "common/xanadu/vortex/worker_context.hpp"

namespace zigzag::vortex::abi {

/// The worker a context runs: its arena, core, VM and stdlib. For the
/// producer surface (adopt, ModuleBuilder::finish) and for tests that read
/// the engine state an ABI call left; a host goes through the Context.
[[nodiscard]] WorkerContext &workerOf(Context &context) noexcept;
[[nodiscard]] const WorkerContext &workerOf(const Context &context) noexcept;

/// The ModuleId an installer module (one of the standard library modules a
/// context's VortexStdLib builds in place, which carries no id row) is
/// addressed by: SHA-256 over "vortex.installer/1:" and its path. A constant
/// of the installer generation, never a digest of its cells; OAF-8 replaces it
/// with the recomputed id and the test that checks it (§7.10).
[[nodiscard]] ModuleId installerModuleId(std::string_view path);

/// The cell a CellHandle names, when the handle is live and its witness holds.
[[nodiscard]] Result<CellRef> cellOf(const Context &context,
                                     CellHandle handle) noexcept;

/// The copy of a View export's tree a ViewHandle names (§9.5), while its
/// scope is open.
[[nodiscard]] Result<CellRef> viewOf(const Context &context,
                                     ViewHandle view) noexcept;

/// The entry cell a SymbolHandle resolved to: the cell its export runs from.
[[nodiscard]] Result<CellRef> symbolEntry(const Context &context,
                                          SymbolHandle symbol) noexcept;

} // namespace zigzag::vortex::abi
