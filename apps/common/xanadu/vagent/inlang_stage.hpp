#ifndef COMMON_XANADU_VAGENT_INLANG_STAGE_HPP
#define COMMON_XANADU_VAGENT_INLANG_STAGE_HPP

#include <cstddef>
#include <expected>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "common/xanadu/vagent/meta.hpp"
#include "common/xanadu/vortex/vortex_core.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"

namespace xanadu::vagent {

/// A compiler stage written in VAgent: one def of a module of
/// vagent/stdlib/, which the host calls and which answers a cell.
struct InlangStage {
  std::string_view module; ///< its path, "std:compiler:checker"
  std::string_view file;   ///< its source's name, "checker"
  std::string_view entry;  ///< the def the host calls
  /// The defs that stay in the module's table between calls.
  std::span<const std::string_view> kept;
  std::size_t maxCycles;
};

/// The source of the stage whose file is @p file, "checker", which the build put
/// into the program.
[[nodiscard]] std::expected<std::string_view, std::string>
stageSource(std::string_view file);

/// Runs @p stage over @p args and gives the cell it answers, or why it gave
/// none. The module is compiled on the first call and kept, off the ranks that
/// promote() walks, for the next.
[[nodiscard]] std::expected<zigzag::CellRef, std::string>
runInlangStage(zigzag::ArenaManifold &arena, zigzag::vortex::VortexCore &core,
               zigzag::vortex::VortexVM &vm, MetaRuntime &meta,
               const InlangStage &stage,
               const std::vector<zigzag::vortex::CellValue> &args);

/// Makes the defs @p heads, by their names, the module @p module that
/// runInlangStage runs from now on in place of the one it has. This is how a
/// stage that the stages compiled takes over from the one C++ compiled.
void installInlangStage(
    zigzag::ArenaManifold &arena, zigzag::vortex::VortexCore &core,
    std::string_view module,
    std::span<const std::pair<std::string, zigzag::CellRef>> heads);

} // namespace xanadu::vagent

#endif // COMMON_XANADU_VAGENT_INLANG_STAGE_HPP
