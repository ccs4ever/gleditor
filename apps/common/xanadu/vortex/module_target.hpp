/**
 * @file module_target.hpp
 * @brief ext.targets: a module says which execution targets it is written
 *        for, and a runtime verifies the claim
 *        (vortex-module-abi-extensions.md §6, OAF-37).
 *
 * The declaration is a module-level payload block, namespace `ext.targets`,
 * version 1, required: the first record is the block's root and each next
 * record follows on `+d.step`; a record's text is a target id. A module with
 * no declaration is written for `vortex.vm`, as every module is.
 *
 * Which rows a target admits is not defined here. A target names an
 * OpcodeProfile and the one predicate is rowDenial (module_sandbox.hpp), run
 * through checkOpcodeProfile over the same OpRow list checkOpcodeRows takes,
 * so finish and verifyAndLink make no new walk.
 *
 * Producer-internal: names CellRef, so module_abi.hpp does not include it.
 * module_runtime.cpp makes one call at finish and one at verifyAndLink, and
 * module_descriptor.cpp one when it reads the declaration for inspect.
 */
#pragma once

#include <cstdint>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "common/xanadu/vortex/module_abi.hpp"
#include "common/xanadu/vortex/module_builder.hpp"
#include "common/xanadu/vortex/module_extensions.hpp"

namespace zigzag::vortex::abi {

/// The extension id, which is also the payload namespace of the declaration.
inline constexpr std::string_view kTargetsExtension   = "ext.targets";
inline constexpr std::uint32_t kTargetsPayloadVersion = 1;
/// The targets a runtime built-in names: the full VM, and the sealed mesh
/// artifact (a GraphEntry over the mesh allowlist).
inline constexpr std::string_view kVmTarget         = "vortex.vm";
inline constexpr std::string_view kMeshSealedTarget = "vortex.mesh-sealed";

[[nodiscard]] TargetInfo vmTarget();
[[nodiscard]] TargetInfo meshSealedTarget();
/// The targets a runtime implements. Thread-safe, like ExtensionRegistry.
class TargetRegistry {
public:
  /// std::invalid_argument for an empty id. A second target of one id
  /// replaces the first.
  void enable(TargetInfo target);
  [[nodiscard]] std::optional<TargetInfo> find(std::string_view id) const;
  [[nodiscard]] bool has(std::string_view id) const;
  /// The implemented ids, sorted.
  [[nodiscard]] std::vector<std::string> ids() const;

private:
  mutable std::mutex mutex_;
  std::vector<TargetInfo> targets_;
};

/// Adds the two built-in targets to @p targets, each only if its id is not
/// there yet, so a host that implemented one of them differently keeps its
/// own. Runtime::enableExtension("ext.targets") calls it.
void installBuiltInTargets(TargetRegistry &targets);

// -- the declaration ---------------------------------------------------------

/// Writes the declaration of @p ids into @p source (the builder's core) and
/// records it on @p builder as a required module-level payload block.
/// Malformed{MalformedDescriptor} for an empty list, an empty id, or a
/// repeated id.
[[nodiscard]] Result<void> declareTargets(ModuleBuilder &builder,
                                          VortexCore &source,
                                          std::span<const std::string> ids);

/// The ids of the declaration whose root is @p root, in order. The one
/// reader: the builder's finish, inspect and verifyAndLink all use it, so
/// they agree on what a malformed declaration is. @p required and @p version
/// are the block's own fields: a declaration an older runtime would silently
/// drop (not required) is refused, and so is any version but 1.
/// Malformed{MalformedDescriptor} for those, an empty id, or a repeated id.
[[nodiscard]] Result<std::vector<std::string>>
readTargetIds(const ArenaManifold &arena, DimRef step, CellRef root,
              std::uint32_t version, bool required, const std::string &path);

/// The declaration among @p blocks (the builder's module-level payloads), or
/// an empty list when there is none.
[[nodiscard]] Result<std::vector<std::string>>
declaredTargets(const ArenaManifold &arena, DimRef step,
                std::span<const PayloadBlock> blocks, const std::string &path);

// -- the check ---------------------------------------------------------------

/// One export as the check reads it.
struct TargetExport {
  std::string name;
  SymbolKind kind{SymbolKind::Routine};
};

/// What a module is checked as.
struct TargetSubject {
  const std::string &path;
  std::span<const std::string> declared;
  std::span<const OpRow> ops;
  std::span<const TargetExport> exports;
  /// The module's services: a row that reaches one the module requires is
  /// admitted by a profile that admits services at all (Full).
  std::span<const ServiceRequirement> services;
};

/// Verifies @p subject against every declared target @p targets implements.
/// Nothing declared: nothing to check. Only targets this runtime does not
/// implement: Unsupported with a TargetDetail (declared and available). Else
/// each implemented target must hold, in the order declared: every export
/// kind in `kinds`, and every op allowed by `opcodes`; otherwise
/// Malformed{MalformedDescriptor} naming the target, the export or op, and
/// the row. A declared target the runtime lacks, beside one it has, is not
/// checked.
[[nodiscard]] std::optional<Fault>
checkTargets(const TargetRegistry &targets, const ExtensionRegistry &extensions,
             const TargetSubject &subject, const RowLookup &lookup = tableRow);

} // namespace zigzag::vortex::abi
