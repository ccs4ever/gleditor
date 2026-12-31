#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "common/xanadu/vagent/inlang_emitter.hpp"
#include "common/xanadu/vagent/meta.hpp"
#include "common/xanadu/vortex/vortex_core.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"

namespace xanadu::vagent {

/// What the in-language checker and emitter made of a program's defs.
struct InlangProgram {
  /// The defs in the order the program has them, each head registered unless
  /// errors names the def.
  std::vector<InlangDef> defs;
  std::vector<std::string> errors; ///< "NAME: why", one per def refused
};

/// Compiles every def of the agents in @p program, an R1 program tree such as
/// StagedDriver::programCells makes, with stdlib/checker.vagent and
/// stdlib/expr_emitter.vagent. The defs call each other through their heads.
/// A tree may be compiled again: what the checker wrote on it stands. Each is
/// registered as @p label, a colon and its name.
[[nodiscard]] InlangProgram
compileInlangProgram(zigzag::ArenaManifold &arena,
                     zigzag::vortex::VortexCore &core,
                     zigzag::vortex::VortexVM &vm, MetaRuntime &meta,
                     std::string_view label, zigzag::CellRef program);

} // namespace xanadu::vagent
