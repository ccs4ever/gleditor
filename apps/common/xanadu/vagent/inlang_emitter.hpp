#pragma once

#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "common/xanadu/vagent/fragment.hpp"
#include "common/xanadu/vagent/meta.hpp"
#include "common/xanadu/vortex/vortex_core.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"

namespace xanadu::vagent {

/// A def that the code names as a value, and the CreateClosure that waits for
/// its function.
struct InlangFunction {
  std::string name;
  zigzag::CellRef create{};
  SourceLocation loc{};
};

/// What the code leaves to the host about other modules, for
/// InlangImports::link.
struct InlangLink {
  std::string kind;       ///< "link", "import" or "list"
  std::string name;       ///< the import's
  zigzag::CellRef cell{}; ///< the holder, or the op that waits
  std::string type;       ///< of the function, or how many arguments
  std::string goesTo;     ///< which argument of what it is, where that says
  std::optional<zigzag::CellRef> with{}; ///< the stream of a "list"
  SourceLocation loc{};
};

struct InlangEmitResult {
  bool ok{false};
  std::optional<zigzag::CellRef> head{std::nullopt};
  std::string label{};
  std::string error{};
  std::string place{}; ///< where the error is, "line:column", if known
  /// The heads of the code literals in it, each after those inside it.
  std::vector<zigzag::CellRef> nested{};
  std::vector<InlangFunction> functions{};
  std::vector<InlangLink> links{};
  /// The bodies of the lazy values in it, for finishDelays (late_code.hpp) once
  /// every def they may call has its code.
  std::vector<PendingDelay> delays{};
};

/// A def that the bodies of a program may call.
struct InlangDef {
  std::string name;
  std::vector<std::string> parameters; ///< the type of each
  std::string result;                  ///< "<any>" where the def names none
  /// Its head, which may still be blank: a call refers to it, so the defs of a
  /// program can call each other in any order.
  zigzag::CellRef head;
};

/// The table of @p defs as the compiler stages read it.
[[nodiscard]] zigzag::CellRef
inlangDefTable(zigzag::ArenaManifold &arena,
               const zigzag::vortex::VortexCore &core,
               std::span<const InlangDef> defs);

/// Says that the body @p r1Root may call the defs of @p table. A table serves
/// one body at a time: naming it for the next takes it from the last.
void nameInlangDefs(zigzag::ArenaManifold &arena,
                    zigzag::vortex::VortexCore &core, zigzag::CellRef r1Root,
                    zigzag::CellRef table);

/// Compiles the body @p r1Root, an R1 tree the in-language checker has typed,
/// with the parameters @p params into a fragment, and registers it.
/// stdlib/expr_emitter.vagent makes the instructions; the head around them is
/// made here, as @p head where the caller has one other code refers to.
[[nodiscard]] InlangEmitResult
runInlangEmitter(zigzag::ArenaManifold &arena, zigzag::vortex::VortexCore &core,
                 zigzag::vortex::VortexVM &vm, MetaRuntime &meta,
                 std::string_view label, zigzag::CellRef r1Root,
                 std::optional<zigzag::CellRef> params = std::nullopt,
                 std::optional<zigzag::CellRef> head   = std::nullopt);

} // namespace xanadu::vagent
