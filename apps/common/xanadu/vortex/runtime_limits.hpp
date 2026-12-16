/**
 * @file runtime_limits.hpp
 * @brief The defaults of the module ABI's fifteen `system://settings` limits
 *        (design/vortex-module-abi.md §7.8), in one place below every reader:
 *        system_docs seeds the settings from these, and the engine falls back
 *        to them when no store supplies a setting.
 *
 * Standard library only, so the ABI's consumer header can include it.
 */
#ifndef COMMON_XANADU_VORTEX_RUNTIME_LIMITS_HPP
#define COMMON_XANADU_VORTEX_RUNTIME_LIMITS_HPP

#include <cstdint>
#include <string_view>

namespace zigzag::vortex {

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
  std::uint32_t callMaxDepth{128};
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
};

} // namespace zigzag::vortex

#endif // COMMON_XANADU_VORTEX_RUNTIME_LIMITS_HPP
