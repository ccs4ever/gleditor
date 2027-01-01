/**
 * @file module_capability.hpp
 * @brief ext.capabilities: a module's structured capability requests, host
 *        grants, attenuation and the one enforcement point this card builds,
 *        ScopeKind::Service (vortex-module-abi-extensions.md §5, OAF-36).
 *
 * The request is a module-level payload block, namespace `ext.capabilities`,
 * version 1, required false. Its root carries `+d.module.capability` to the
 * first request record, chained on `+d.step`; a record's text is the kind
 * name and its fields are a chain on `+d.module.scope-field`, in the order
 * and type §5.2 gives for the kind. A module with no request has the
 * ModuleId it had before this card (§5.5).
 *
 * Producer-internal: names CellRef, so module_abi.hpp does not include it.
 * module_descriptor.cpp calls readCapabilityRequests directly for inspect
 * (it already holds the payload block's root cell, not a PayloadBlock);
 * module_runtime.cpp calls isContained and scopeKindName at instantiate.
 * declaredCapabilityRequests is the PayloadBlock-span-based reader the other
 * ext.* extensions use from their builder/finish path; no caller needs it
 * yet because nothing else here walks a span of already-parsed blocks, but
 * it is exercised directly by module_capability_test.cpp and kept for a
 * caller that does.
 */
#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "common/xanadu/vortex/module_abi.hpp"
#include "common/xanadu/vortex/module_builder.hpp"
#include "common/xanadu/vortex/module_descriptor.hpp"

namespace zigzag::vortex::abi {

/// The extension id, which is also the payload namespace of the request.
inline constexpr std::string_view kCapabilitiesExtension   = "ext.capabilities";
inline constexpr std::uint32_t kCapabilitiesPayloadVersion = 1;

[[nodiscard]] std::string_view scopeKindName(ScopeKind kind) noexcept;
/// A scope in words, for a refusal: its kind and what it names, such as
/// `the service "vql.contract-executor"`.
[[nodiscard]] std::string describeScope(const Scope &scope);
[[nodiscard]] std::optional<ScopeKind>
scopeKindFromName(std::string_view name) noexcept;

// -- the request -------------------------------------------------------------

/// Writes the request of @p requests into @p source (the builder's core) and
/// records it on @p builder as an optional module-level payload block (§5.2:
/// `required false`, so an older runtime drops it instead of refusing the
/// module). Malformed{MalformedDescriptor} for an empty request list.
[[nodiscard]] Result<void>
declareCapabilities(ModuleBuilder &builder, VortexCore &source,
                    const ModuleDimensions &dims,
                    std::span<const CapabilityRequest> requests);

/// The requests of the block whose root is @p root, in order. The one
/// reader: the builder's finish, inspect and verifyAndLink all use it.
/// Malformed{MalformedDescriptor} for a version this runtime does not read,
/// a kind no ScopeKind names, or a field chain of the wrong length or type.
[[nodiscard]] Result<std::vector<CapabilityRequest>>
readCapabilityRequests(const ArenaManifold &arena, const ModuleDimensions &dims,
                       DimRef step, CellRef root, std::uint32_t version,
                       const std::string &path);

/// The request among @p blocks (the builder's module-level payloads), or an
/// empty list when there is none.
[[nodiscard]] Result<std::vector<CapabilityRequest>> declaredCapabilityRequests(
    const ArenaManifold &arena, const ModuleDimensions &dims, DimRef step,
    std::span<const PayloadBlock> blocks, const std::string &path);

// -- attenuation (§5.2) -------------------------------------------------------

/// Whether @p child's scope is contained in @p parent's: the same kind,
/// never by string prefix, and an access no wider where the kind carries one
/// (§5.2's containment rule, per kind). false for two scopes of a different
/// kind.
[[nodiscard]] bool isContained(const Scope &parent, const Scope &child);

} // namespace zigzag::vortex::abi
