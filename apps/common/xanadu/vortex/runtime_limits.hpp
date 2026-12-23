/**
 * @file runtime_limits.hpp
 * @brief The defaults of the module ABI's fifteen `system://settings` limits
 *        (design/vortex-module-abi.md §7.8), in one place below every reader:
 *        system_docs seeds the settings from these, and the engine falls back
 *        to them when no store supplies a setting.
 *
 * Standard library only (limit_row.hpp is too), so the ABI's consumer header
 * can include it. The rows beside the struct are the seeded settings, the
 * reader and the notes (limits.hpp composes them); the key of each is written
 * once, here.
 */
#ifndef COMMON_XANADU_VORTEX_RUNTIME_LIMITS_HPP
#define COMMON_XANADU_VORTEX_RUNTIME_LIMITS_HPP

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

#include "common/xanadu/limit_row.hpp"

namespace zigzag::vortex {

/// The key of `RuntimeLimits::meshMaxArtifactNodes`, written once so the mesh
/// layer's refusal can name the row as data.
inline constexpr std::string_view kMeshMaxArtifactNodesKey =
    "vortex.mesh.max_artifact_nodes";

/// Activation frames a VM may nest before a call stops with a Depth budget
/// stop. The default of `vortex.frame.max_depth`: a host that has read the row
/// hands its value to the VM by setFrameLimits (FrameLimits::maxDepth), and a
/// program with no store keeps this.
inline constexpr std::size_t defaultFrameMaxDepth = 128;

/// One field per §7.8 setting, each defaulted to that table's value. The
/// setting keys are in system_docs.hpp (xanadu::settings).
struct RuntimeLimits {
  /// `vortex.module.max_closure_cells`: cells one module's closure walk and
  /// promotion may copy.
  std::uint32_t moduleMaxClosureCells{200'000};
  /// `vortex.module.max_compiler_closure_cells`: the same bound for the
  /// self-hosted compiler's own modules (paths under `std:compiler:`), whose
  /// emitters are several times an ordinary module's size.
  /// TODO: a performance and code size pass on the self-hosted compiler; the
  /// expression emitter alone is about 1M cells, which is high for one
  /// component. Lower this bound once that pass shrinks it.
  std::uint32_t moduleMaxCompilerClosureCells{2'000'000};
  /// `vortex.module.max_manifest_bytes`: bound on a manifest before decode.
  std::uint64_t moduleMaxManifestBytes{4'194'304};
  /// `vortex.module.max_descriptor_records`: preflight records per module.
  std::uint32_t moduleMaxDescriptorRecords{65'536};
  /// `vortex.module.max_dependencies`: dependencies one module may name.
  std::uint32_t moduleMaxDependencies{1024};
  /// `vortex.abi.max_handles`: live handle slots per context.
  std::uint32_t abiMaxHandles{1'048'576};
  /// `vortex.abi.max_scope_depth`: open scopes and streams per context.
  std::uint32_t abiMaxScopeDepth{128};
  /// `vortex.abi.reclaim_cells`: new cells between collections.
  std::uint32_t abiReclaimCells{16'384};
  /// `vortex.call.max_fuel`: arena work one top-level call may spend.
  std::uint64_t callMaxFuel{100'000'000};
  /// `vortex.call.max_cells`: cells one call may mint above its entry.
  std::uint32_t callMaxCells{1'048'576};
  /// `vortex.call.max_scratch_bytes`: scratch text one call may add.
  std::uint64_t callMaxScratchBytes{67'108'864};
  /// `vortex.call.max_depth`: activation frames one call may nest.
  std::uint32_t callMaxDepth{static_cast<std::uint32_t>(defaultFrameMaxDepth)};
  /// `vortex.call.max_cycles`: VM steps one module ABI call may take when its
  /// BudgetLimit leaves cycles unset (the root allowance, §7.8).
  std::uint64_t callMaxCycles{100'000};
  /// `vortex.goal.max_iterations`: condition re-entries of one std:goal
  /// `while` or `until` loop.
  std::uint64_t goalMaxIterations{100'000};
  /// `vortex.mesh.max_artifact_nodes`: cells, and instructions, one sealed
  /// mesh artifact may hold.
  std::uint32_t meshMaxArtifactNodes{512};
  /// The closure bound for the module at @p path: the compiler bound for a
  /// self-hosted compiler module, the ordinary bound for every other.
  [[nodiscard]] constexpr std::uint32_t
  closureCellsFor(const std::string_view path) const noexcept {
    return path.starts_with(kCompilerModulePrefix)
               ? moduleMaxCompilerClosureCells
               : moduleMaxClosureCells;
  }

  /// The path prefix of the self-hosted compiler's modules.
  static constexpr std::string_view kCompilerModulePrefix = "std:compiler:";

  bool operator==(const RuntimeLimits &) const = default;
};

/// The fourteen module ABI settings (design/vortex-module-abi.md §7.8), in the
/// order they are seeded. A ceiling of zero would refuse every call, so each
/// has the default minimum of one.
inline constexpr std::array kRuntimeLimitRows{
    xanadu::limitRow<&RuntimeLimits::moduleMaxClosureCells>(
        "vortex.module.max_closure_cells", "cells",
        "the most cells one module's closure walk and promotion may copy",
        "a module that needs more is refused. The walk and the copy are "
        "linear in cells"),
    xanadu::limitRow<&RuntimeLimits::moduleMaxCompilerClosureCells>(
        "vortex.module.max_compiler_closure_cells", "cells",
        "the closure bound for the self-hosted compiler's modules",
        "compiler modules have larger emitters than ordinary modules"),
    xanadu::limitRow<&RuntimeLimits::moduleMaxManifestBytes>(
        "vortex.module.max_manifest_bytes", "bytes",
        "the largest module manifest read",
        "bounds decoding before anything is allocated"),
    xanadu::limitRow<&RuntimeLimits::moduleMaxDescriptorRecords>(
        "vortex.module.max_descriptor_records", "records",
        "the most descriptor records one module may carry",
        "bounds the preflight work per module"),
    xanadu::limitRow<&RuntimeLimits::moduleMaxDependencies>(
        "vortex.module.max_dependencies", "modules",
        "the most modules one module may depend on",
        "preflight is one id lookup per dependency"),
    xanadu::limitRow<&RuntimeLimits::abiMaxHandles>(
        "vortex.abi.max_handles", "slots",
        "live handle slots per module ABI context",
        "16 bytes per slot, 16 MiB at the default"),
    xanadu::limitRow<&RuntimeLimits::abiMaxScopeDepth>(
        "vortex.abi.max_scope_depth", "LIFO entries",
        "open scopes and streams per module ABI context",
        "each holds one choice-point snapshot and one pooled cursor"),
    xanadu::limitRow<&RuntimeLimits::abiReclaimCells>(
        "vortex.abi.reclaim_cells", "cells",
        "cells a module ABI context may mint after its last collection "
        "before it collects again",
        "a collection costs O(cells + links)"),
    xanadu::limitRow<&RuntimeLimits::callMaxFuel>(
        "vortex.call.max_fuel", "fuel",
        "arena work one top-level module ABI call may spend before it stops "
        "with a budget fault"),
    xanadu::limitRow<&RuntimeLimits::callMaxCells>(
        "vortex.call.max_cells", "cells",
        "cells one module ABI call may mint above the count at its entry"),
    xanadu::limitRow<&RuntimeLimits::callMaxScratchBytes>(
        "vortex.call.max_scratch_bytes", "bytes",
        "scratch text one module ABI call may add"),
    xanadu::limitRow<&RuntimeLimits::callMaxDepth>(
        "vortex.call.max_depth", "frames",
        "activation frames one module ABI call may nest",
        "a logic query runs under the raised logic limits instead"),
    xanadu::limitRow<&RuntimeLimits::callMaxCycles>(
        "vortex.call.max_cycles", "VM steps",
        "VM steps one host call of a Vortex routine may take before it stops "
        "with a budget fault"),
    xanadu::limitRow<&RuntimeLimits::goalMaxIterations>(
        "vortex.goal.max_iterations", "iterations",
        "how many times one std:goal while or until loop re-enters its "
        "condition"),
    xanadu::limitRow<&RuntimeLimits::meshMaxArtifactNodes>(
        kMeshMaxArtifactNodesKey, "nodes",
        "the most cells, and the most instructions, one sealed mesh artifact "
        "may hold",
        "decode memory is linear in nodes"),
};

} // namespace zigzag::vortex

#endif // COMMON_XANADU_VORTEX_RUNTIME_LIMITS_HPP
