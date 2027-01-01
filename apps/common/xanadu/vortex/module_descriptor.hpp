/**
 * @file module_descriptor.hpp
 * @brief The module cell projection: the `d.module.*` vocabulary, its
 *        minting, and the one reader of a module's records
 *        (vortex-module-abi.md §6.2, §6.3, §9.1).
 *
 * A module is cells. Every field is a dimension or a typed scalar cell, never
 * text parsed back out; a closed enumeration is an Int64 ordinal on the record
 * that owns it, range-checked by the reader. The writer is ModuleBuilder
 * (module_builder.hpp), so there is one serializer and this one reader.
 *
 * Producer-internal: names CellRef and the core, so module_abi.hpp does not
 * include it.
 */
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

#include "common/xanadu/vortex/module_abi.hpp"
#include "common/xanadu/vortex/vortex_core.hpp"

namespace zigzag::vortex {
class VortexVM;
}

namespace zigzag::vortex::abi {

/// The module fields, one dimension each. The order is the order of
/// kModuleDimensionNames and carries no meaning beyond indexing it.
enum class ModuleDim : std::uint8_t {
  // The record table of §6.2.
  Id,
  Format,
  AbiMin,
  AbiMajor,
  Version,
  Origin,
  Dependency,
  Binding,
  Arity,
  Alias,
  Service,
  MinVersion,
  Required,
  Extension,
  Definition,
  Ops,
  Kind,
  Signature,
  Output,
  Payload,
  PayloadVersion,
  PayloadRoot,
  Opaque,
  Yield,
  // The signature record of §9.1.
  Convention,
  NamedActuals,
  Param,
  Result,
  Capture,
  Class,
  Presence,
  Default,
  ResultArity,
  // ext.capabilities (extensions §5, OAF-36): the request records.
  Capability,
  ScopeField,
};

/// The thirty-three names PR-12 files in the lineage vocabulary, plus the two
/// ext.capabilities appended (OAF-36). The one table: the lineage sweep and
/// the minting both read it.
inline constexpr std::array<std::string_view, 35> kModuleDimensionNames{
    "d.module.id",
    "d.module.format",
    "d.module.abi-min",
    "d.module.abi-major",
    "d.module.version",
    "d.module.origin",
    "d.module.dependency",
    "d.module.binding",
    "d.module.arity",
    "d.module.alias",
    "d.module.service",
    "d.module.min-version",
    "d.module.required",
    "d.module.extension",
    "d.module.definition",
    "d.module.ops",
    "d.module.kind",
    "d.module.signature",
    "d.module.output",
    "d.module.payload",
    "d.module.payload-version",
    "d.module.payload-root",
    "d.module.opaque",
    "d.module.yield",
    "d.module.convention",
    "d.module.named-actuals",
    "d.module.param",
    "d.module.result",
    "d.module.capture",
    "d.module.class",
    "d.module.presence",
    "d.module.default",
    "d.module.result-arity",
    "d.module.capability",
    "d.module.scope-field",
};

/// The module dimensions of one core, found or minted once.
class ModuleDimensions {
public:
  explicit ModuleDimensions(
      const std::array<DimRef, kModuleDimensionNames.size()> &dims)
      : dims_(dims) {}
  [[nodiscard]] DimRef operator[](const ModuleDim dim) const noexcept {
    return dims_[static_cast<std::size_t>(dim)];
  }

private:
  std::array<DimRef, kModuleDimensionNames.size()> dims_;
};

/// Finds every module dimension, minting the missing ones. Minting is refused
/// with OpenScope while a mark is outstanding, because release() un-names a
/// dimension minted under a mark (§6.2); with every dimension present it
/// mints nothing and succeeds under a mark.
[[nodiscard]] Result<ModuleDimensions> ensureModuleDimensions(VortexCore &core);

/// The module dimensions when every one is already named, else nothing.
[[nodiscard]] std::optional<ModuleDimensions>
findModuleDimensions(const VortexCore &core);

/// @p ordinal as an enumerator of E when it is below @p count, else a
/// Malformed{MalformedDescriptor} naming @p field.
template <class E>
[[nodiscard]] Result<E> enumFromOrdinal(const std::int64_t ordinal,
                                        const std::int64_t count,
                                        const std::string_view field) {
  if (ordinal < 0 || ordinal >= count)
    return std::unexpected(
        malformed(RefusalReason::MalformedDescriptor,
                  std::string(field) + " ordinal " + std::to_string(ordinal) +
                      " is outside 0.." + std::to_string(count - 1)));
  return static_cast<E>(ordinal);
}

/// Every dimension of @p core: its d.dims cell and the rank after it. The
/// list importCells and the closure walk take for an arena source (§6.9).
[[nodiscard]] std::vector<CellRef> dimensionRank(const VortexCore &core);

/// The entry an export's symbol cell names: the target of its `+d.values`
/// reference cell when the definition has several exports, else the
/// `+d.values` neighbour itself (§6.2, §6.3). Absent for a symbol that
/// exports none.
[[nodiscard]] std::optional<CellRef> exportEntry(const VortexCore &core,
                                                 CellRef symbol);

/// The root of the payload block @p namespaceId chained on @p owner (a
/// module or an export symbol): the cell its `+d.module.payload-root`
/// reference names. Absent when @p owner carries no such block.
[[nodiscard]] std::optional<CellRef> payloadRoot(const VortexCore &core,
                                                 const ModuleDimensions &dims,
                                                 CellRef owner,
                                                 std::string_view namespaceId);

/// The cells of `M +dim` followed by its `+d.step` chain.
[[nodiscard]] std::vector<CellRef>
recordChain(const ArenaManifold &arena, CellRef owner, DimRef dim, DimRef step);

/// Reads a module's records, range-checking every ordinal. A record whose
/// shape or ordinal is wrong is Malformed{MalformedDescriptor}. A routine
/// descriptor is read from its storage form (§9.1): a signature record (D),
/// or derived from the frame or closure descriptor the signature row names
/// (A), the entry's wings (B), or the fragment fields (C). The VM parses the
/// frame and closure descriptors, so the reader takes it.
[[nodiscard]] Result<ModuleInfo> readModuleInfo(const VortexVM &vm,
                                                const ModuleDimensions &dims,
                                                CellRef module);

/// The frame or closure descriptor a form-A signature row of @p symbol
/// names, if its signature row is a reference cell.
[[nodiscard]] std::optional<CellRef>
signatureDescriptor(const VortexCore &core, const ModuleDimensions &dims,
                    CellRef symbol);

/// The routine descriptor of a frame or closure descriptor cell (form A):
/// a frame's argument ports are its formals; a closure's Context, Capture
/// and AppliedPresence inputs are bound by the runtime and are not formals
/// (§9.1). Malformed{MalformedDescriptor} for a cell that is neither.
[[nodiscard]] Result<RoutineDescriptor> deriveFrameRoutine(const VortexVM &vm,
                                                           CellRef descriptor);

/// What a module says about the runtime it needs, read before anything else of
/// its records is decoded (§17, OAF-34): an enumerator an extension appended is
/// Malformed to readModuleInfo, so the extension that owns it has to be named
/// first.
struct ModuleGate {
  AbiVersion abi;
  std::vector<ExtensionRequirement> extensions;
};

/// The ABI range and extension records of @p module. Nothing else is read, so
/// this succeeds on a module whose exports use an enumerator past the core's.
/// Malformed{MalformedDescriptor} for a record whose shape is wrong.
[[nodiscard]] Result<ModuleGate> readModuleGate(const VortexVM &vm,
                                                const ModuleDimensions &dims,
                                                CellRef module);

/// The type a fragment's parameter record names for one that takes a cell: a
/// caller gives a reference to it, and the links of the cell come along.
inline constexpr std::string_view cellParameterType = "Cell";
/// Which parameters of the fragment @p head are of that type, in order.
[[nodiscard]] std::vector<bool> cellParameters(const VortexCore &core,
                                               CellRef head);

/// The fragment head an export's entry names: the entry itself when it
/// carries the `+d.values` descriptor RunCall reads (§9.1 form C).
[[nodiscard]] Result<RoutineDescriptor> deriveFragment(const VortexCore &core,
                                                       CellRef head);

/// A GraphEntry symbol's output slots, in program order (§6.2).
[[nodiscard]] std::vector<CellRef> graphOutputs(const VortexCore &core,
                                                const ModuleDimensions &dims,
                                                CellRef symbol);

} // namespace zigzag::vortex::abi
