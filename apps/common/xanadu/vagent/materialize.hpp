#pragma once

#include <cstddef>
#include <expected>
#include <map>
#include <optional>
#include <string>
#include <string_view>

#include "common/xanadu/vagent/manifest.hpp"
#include "common/xanadu/vagent/meta.hpp"
#include "common/xanadu/vortex/vortex_core.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"

namespace xanadu::vagent {

struct ManifestEmitResult {
  bool ok{false};
  std::optional<zigzag::CellRef> head{std::nullopt};
  std::string label{};
  std::string error{};
};

/// Materialize one manifest frag — the `decl.fn`-shaped declarations the
/// staged pipeline emits — into a registered fragment: the frag's `sig`
/// supplies parameter descriptors, its body extent segments into
/// `let` bindings plus a final expression, `emitExpr` lowers each
/// `ManifestExpr` to the opcode DAG `buildFragmentFromSpec` consumes,
/// and the spec cell goes through `validate` + `registerCode` exactly
/// as `runInlangEmitter`'s tail does. Expression kinds without an
/// opcode mapping refuse with a named error rather than emit silently
/// wrong bytecode. `callTargets` maps bare callee names to already-
/// registered fragment heads for user `def` calls — builtins always
/// win the name first, matching compiler.cpp's precedence.
[[nodiscard]] ManifestEmitResult materializeFragment(
    zigzag::ArenaManifold &arena, zigzag::vortex::VortexCore &core,
    zigzag::vortex::VortexVM &vm, MetaRuntime &meta,
    const StagedManifest &manifest, std::size_t fragIndex,
    const std::map<std::string, zigzag::CellRef> *callTargets = nullptr);

} // namespace xanadu::vagent
