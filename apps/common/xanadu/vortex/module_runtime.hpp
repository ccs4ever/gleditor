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

#include "common/xanadu/vortex/module_abi.hpp"
#include "common/xanadu/vortex/module_builder.hpp"
#include "common/xanadu/vortex/worker_context.hpp"

namespace zigzag::vortex::abi {

/// The worker a context runs: its arena, core, VM and stdlib. For the
/// producer surface (adopt, ModuleBuilder::finish) and for tests that read
/// the engine state an ABI call left; a host goes through the Context.
[[nodiscard]] WorkerContext &workerOf(Context &context) noexcept;
[[nodiscard]] const WorkerContext &workerOf(const Context &context) noexcept;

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

/// What a SymbolHandle names, for a producer-side reader: the module cell of
/// its generation, its key, and the entry cell its export runs from.
struct SymbolSource {
  CellRef module{noCell};
  ExportKey key;
  CellRef entry{noCell};
};
[[nodiscard]] Result<SymbolSource> symbolSource(const Context &context,
                                                SymbolHandle symbol) noexcept;

} // namespace zigzag::vortex::abi
