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
  /// The names of those whose bodies act. Such a def's head is the root of a
  /// rank of steps, which only a turn of the agent takes.
  std::vector<std::string> acting;
  /// The clause of each handler and plan, which tests and then does what it
  /// says.
  std::vector<zigzag::CellRef> clauses;
  std::vector<std::string> errors; ///< "LINE:COLUMN: NAME: why", one per
                                   ///< body refused
  /// The heads of the code literals in them, and of the pieces of code between
  /// the actions of bodies that act.
  std::vector<zigzag::CellRef> nested;
  /// Where the bodies of lazy values start, and the instructions made for them
  /// that no body holds.
  std::vector<zigzag::CellRef> late;
  /// The cells by which the calls of other modules name what they call.
  std::vector<ImportLinkSite> linkSites;
  /// The declaration table, for a program with actions, or with more than
  /// imports, records and defs: its bodies refer to what is in it.
  std::optional<zigzag::CellRef> declarations;
  /// The table the defs of each agent were compiled with (inlangDefTable).
  std::vector<zigzag::CellRef> tables;
};

/// Compiles every def of the agents in @p program, an R1 program tree such as
/// StagedDriver::programCells makes, with stdlib/checker.vagent and
/// stdlib/expr_emitter.vagent. The defs call each other through their heads.
/// What the code of a handler or around a variable refers to comes from
/// stdlib/program.vagent, as the code of goals, plans and answers does, and
/// stdlib/steps.vagent takes the bodies that act apart. A program with code
/// literals goes through stdlib/expand.vagent first, once their text is read to
/// trees (StagedDriver::readCode). A tree of defs may be compiled again: what
/// the stages wrote on it stands. One with variables, handlers or actions may
/// not. Each def is registered as @p label, a colon and its name. @p imports
/// says what other modules export, as it does for compileArtifacts; without it
/// the program can import only the catalogs.
[[nodiscard]] InlangProgram compileInlangProgram(
    zigzag::ArenaManifold &arena, zigzag::vortex::VortexCore &core,
    zigzag::vortex::VortexVM &vm, MetaRuntime &meta, std::string_view label,
    zigzag::CellRef program, const ImportResolver *imports = nullptr);

/// Compiles @p program, a tree as compileInlangProgram takes it, to the module
/// image lowerProgram makes of the same source: its defs as above, and with
/// stdlib/program.vagent its declaration table and its agent. What the host
/// adds is the record of the instructions, what each agent believes from the
/// start and the Initializer. A module with skills, behaviors or capacities is
/// not taken. An error names what
/// was refused.
[[nodiscard]] std::expected<LoweredImage, std::vector<std::string>>
compileInlangModule(zigzag::ArenaManifold &arena,
                    zigzag::vortex::VortexCore &core,
                    zigzag::vortex::VortexVM &vm, MetaRuntime &meta,
                    zigzag::CellRef program,
                    const ImportResolver *imports = nullptr);

} // namespace xanadu::vagent
