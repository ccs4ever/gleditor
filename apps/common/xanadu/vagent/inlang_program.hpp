#pragma once

#include <expected>
#include <string>
#include <string_view>
#include <vector>

#include "common/xanadu/vagent/decls.hpp"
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
  std::vector<std::string> errors; ///< "LINE:COLUMN: NAME: why", one per
                                   ///< def refused
  /// The heads of the code literals in them.
  std::vector<zigzag::CellRef> nested;
  /// The table the defs were compiled with (inlangDefTable).
  zigzag::CellRef table{};
};

/// Compiles every def of the agents in @p program, an R1 program tree such as
/// StagedDriver::programCells makes, with stdlib/checker.vagent and
/// stdlib/expr_emitter.vagent. The defs call each other through their heads.
/// A program with code literals goes through stdlib/expand.vagent first, once
/// their text is read to trees (StagedDriver::readCode). A tree may be compiled
/// again: what the stages wrote on it stands. Each def is registered as
/// @p label, a colon and its name.
[[nodiscard]] InlangProgram
compileInlangProgram(zigzag::ArenaManifold &arena,
                     zigzag::vortex::VortexCore &core,
                     zigzag::vortex::VortexVM &vm, MetaRuntime &meta,
                     std::string_view label, zigzag::CellRef program);

/// Compiles @p program, a tree as compileInlangProgram takes it, to the module
/// image lowerProgram makes of the same source: its defs as above, and with
/// stdlib/program.vagent its declaration table and its agent. What the host
/// adds is the record of the instructions and the Initializer. Only a module of
/// one agent with nothing but defs is taken. An error names what was refused.
[[nodiscard]] std::expected<LoweredImage, std::vector<std::string>>
compileInlangModule(zigzag::ArenaManifold &arena,
                    zigzag::vortex::VortexCore &core,
                    zigzag::vortex::VortexVM &vm, MetaRuntime &meta,
                    zigzag::CellRef program);

} // namespace xanadu::vagent
