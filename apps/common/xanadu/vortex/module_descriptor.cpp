/**
 * @file module_descriptor.cpp
 * @brief The module cell projection: minting its dimensions, the one writer
 *        (ModuleBuilder) and the one reader (vortex-module-abi.md §6.2, §9.1).
 */
#include "common/xanadu/vortex/module_descriptor.hpp"

#include <algorithm>
#include <limits>
#include <map>
#include <ranges>
#include <stdexcept>
#include <string>
#include <unordered_set>
#include <utility>

#include "common/xanadu/foreign_op_handle.hpp"
#include "common/xanadu/vortex/closure_witness.hpp"
#include "common/xanadu/vortex/module_builder.hpp"
#include "common/xanadu/vortex/module_capability.hpp"
#include "common/xanadu/vortex/module_identity.hpp"
#include "common/xanadu/vortex/module_loader.hpp"
#include "common/xanadu/vortex/module_target.hpp"
#include "common/xanadu/vortex/module_template.hpp"
#include "common/xanadu/vortex/opcode_table.hpp"
#include "common/xanadu/vortex/vortex_stdlib.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"
#include "common/xanadu/zigzag/cell_views.hpp"

namespace zigzag::vortex::abi {

namespace {

[[nodiscard]] std::string_view nameOf(const ModuleDim dim) {
  return kModuleDimensionNames[static_cast<std::size_t>(dim)];
}

[[nodiscard]] Fault descriptorFault(std::string message) {
  return malformed(RefusalReason::MalformedDescriptor, std::move(message));
}

} // namespace

// -- vocabulary --------------------------------------------------------------

namespace {

// The module dimensions already on @p core's d.dims rank, and the rank's
// tail, read in one pass: a lookup by name per dimension reads every text of
// the rank once for each of the thirty-three, and every context start pays
// this (§7.10).
struct NamedModuleDimensions {
  std::array<std::optional<DimRef>, kModuleDimensionNames.size()> dims{};
  DimRef tail;
};

NamedModuleDimensions namedModuleDimensions(const VortexCore &core) {
  NamedModuleDimensions out{.dims = {}, .tail = core.dims().dims};
  for (const DimRef dim :
       zigzag::rank(core.arena(), core.dims().dims, core.dims().dims)) {
    out.tail               = dim;
    const std::string name = core.arena().textOf(dim);
    const auto at          = std::ranges::find(kModuleDimensionNames, name);
    if (at == kModuleDimensionNames.end()) continue;
    auto &slot = out.dims[static_cast<std::size_t>(
        std::distance(kModuleDimensionNames.begin(), at))];
    if (!slot) slot = dim; // the first of a name, as findDimension answers
  }
  return out;
}

} // namespace

Result<ModuleDimensions> ensureModuleDimensions(VortexCore &core) {
  auto named = namedModuleDimensions(core);
  // A base may already name them off this arena's own rank; finding one there
  // mints nothing, so it needs no free mark.
  if (const auto *base = core.arena().base()) {
    for (std::size_t i = 0; i < kModuleDimensionNames.size(); ++i)
      if (!named.dims[i])
        named.dims[i] = base->dimensionNamed(kModuleDimensionNames[i]);
  }
  const bool complete = std::ranges::all_of(
      named.dims, [](const auto &dim) { return dim.has_value(); });
  if (!complete && core.arena().outstandingMarks() != 0)
    return std::unexpected(
        fault(FaultKind::OpenScope,
              "the module dimensions cannot be minted while a mark is "
              "outstanding: release() would un-name them"));
  std::array<DimRef, kModuleDimensionNames.size()> dims{};
  for (std::size_t i = 0; i < kModuleDimensionNames.size(); ++i) {
    if (!named.dims[i] && core.arena().base() != nullptr) {
      // A base may name the dimension off this arena's rank; the core's own
      // minting looks there first.
      named.dims[i] = core.findOrMintDimension(kModuleDimensionNames[i]);
    } else if (!named.dims[i]) {
      // A missing name is appended to the rank's tail, the one place
      // findDimension reads (VortexCore::mintDimension's rule); the pass
      // above already read the whole rank, so it is not read again.
      const CellRef dim = core.arena().makeCell(kModuleDimensionNames[i]);
      zigzag::expectWritten(
          core.arena().link(named.tail, core.dims().dims, DimVector::POS, dim));
      named.tail    = dim;
      named.dims[i] = dim;
    }
    dims[i] = *named.dims[i];
  }
  return ModuleDimensions(dims);
}

std::optional<ModuleDimensions> findModuleDimensions(const VortexCore &core) {
  const auto named = namedModuleDimensions(core);
  std::array<DimRef, kModuleDimensionNames.size()> dims{};
  for (std::size_t i = 0; i < kModuleDimensionNames.size(); ++i) {
    if (!named.dims[i]) return std::nullopt;
    dims[i] = *named.dims[i];
  }
  return ModuleDimensions(dims);
}

std::vector<CellRef> dimensionRank(const VortexCore &core) {
  std::vector<CellRef> out{core.dims().dims};
  for (const CellRef dim :
       zigzag::rankAfter(core.arena(), core.dims().dims, core.dims().dims))
    out.push_back(dim);
  return out;
}

// -- reader ------------------------------------------------------------------

std::optional<CellRef> exportEntry(const VortexCore &core,
                                   const CellRef symbol) {
  const auto &arena = core.arena();
  const auto entry  = arena.linked(symbol, core.dims().values, DimVector::POS);
  if (!entry) return std::nullopt;
  if (arena.valueKindOf(*entry) == xanadu::ValueKind::OpHandle)
    return arena.handleTarget(*entry);
  return entry;
}

std::optional<CellRef> payloadRoot(const VortexCore &core,
                                   const ModuleDimensions &dims,
                                   const CellRef owner,
                                   const std::string_view namespaceId) {
  const auto &arena = core.arena();
  for (const CellRef block :
       recordChain(arena, owner, dims[ModuleDim::Payload], core.dims().step)) {
    if (arena.textOf(block) != namespaceId) continue;
    const auto root =
        arena.linked(block, dims[ModuleDim::PayloadRoot], DimVector::POS);
    if (!root) return std::nullopt;
    if (arena.valueKindOf(*root) == xanadu::ValueKind::OpHandle)
      return arena.handleTarget(*root);
    return root;
  }
  return std::nullopt;
}

std::vector<CellRef> recordChain(const ArenaManifold &arena,
                                 const CellRef owner, const DimRef dim,
                                 const DimRef step) {
  std::vector<CellRef> out;
  const auto head = arena.linked(owner, dim, DimVector::POS);
  if (!head) return out;
  out.push_back(*head);
  for (const CellRef cell : zigzag::rankAfter(arena, *head, step))
    out.push_back(cell);
  return out;
}

namespace {

[[nodiscard]] ParamClass classOfPort(const FramePortKind kind) {
  switch (kind) {
  case FramePortKind::Cell:
    return ParamClass::Cell;
  case FramePortKind::Stream:
    return ParamClass::Stream;
  case FramePortKind::Groups:
    return ParamClass::Groups;
  }
  return ParamClass::Cell;
}

[[nodiscard]] std::vector<ResultPort> resultsOf(const FrameDescriptor &frame) {
  std::vector<ResultPort> out;
  for (const auto &port : frame.resultPorts)
    out.push_back(
        {.cls = classOfPort(port.kind), .arity = ResultArity::ExactlyOne});
  return out;
}

} // namespace

Result<RoutineDescriptor> deriveFrameRoutine(const VortexVM &vm,
                                             const CellRef descriptor) {
  RoutineDescriptor routine{.convention = CallConvention::FrameRoutine};
  if (const auto frame = vm.frameDescriptor(descriptor)) {
    for (const auto &port : frame->argumentPorts)
      routine.parameters.push_back({.name         = {},
                                    .cls          = classOfPort(port.kind),
                                    .presence     = Presence::Required,
                                    .defaultEntry = {}});
    routine.results = resultsOf(*frame);
    return routine;
  }
  const auto closure = vm.closureDescriptor(descriptor);
  if (!closure || !closure->frameDescriptor)
    return std::unexpected(
        descriptorFault("signature cell " + std::to_string(descriptor) +
                        " names neither a frame nor a closure descriptor"));
  const auto frame = vm.frameDescriptor(*closure->frameDescriptor);
  if (!frame) return std::unexpected(descriptorFault(frame.error().message));
  // Each formal takes the class of the frame port its Applied input feeds;
  // Context, Capture and presence-flag inputs are the runtime's (§9.1).
  routine.parameters.resize(closure->maxFormalCount);
  for (std::size_t port = 0; port < closure->frameInputs.size(); ++port) {
    const auto &input = closure->frameInputs[port];
    if (port >= frame->argumentPorts.size()) break;
    const auto kind = frame->argumentPorts[port].kind;
    using Source    = ClosureInputSource;
    if (input.source == Source::Applied &&
        input.index < closure->maxFormalCount)
      routine.parameters[input.index].cls = classOfPort(kind);
    else if ((input.source == Source::AppliedRest ||
              input.source == Source::AppliedRestGroups) &&
             closure->variadicFormalIndex &&
             *closure->variadicFormalIndex < closure->maxFormalCount)
      routine.parameters[*closure->variadicFormalIndex].cls =
          input.source == Source::AppliedRestGroups ? ParamClass::Groups
                                                    : classOfPort(kind);
  }
  for (std::size_t k = 0; k < routine.parameters.size(); ++k) {
    auto &formal = routine.parameters[k];
    if (closure->formalNames && k < closure->formalNames->size())
      formal.name = (*closure->formalNames)[k];
    if (closure->variadicFormalIndex == k)
      formal.presence = Presence::Variadic;
    else if (k >= closure->minFormalCount)
      formal.presence = Presence::Optional;
  }
  for (std::size_t i = 0; i < closure->captureStreamCount; ++i)
    routine.captures.push_back({.name = {}});
  routine.namedActuals =
      closure->formalNames ? NamedActuals::Accept : NamedActuals::Refuse;
  routine.results = resultsOf(*frame);
  return routine;
}

Result<RoutineDescriptor> deriveFragment(const VortexCore &core,
                                         const CellRef head) {
  const auto &arena     = core.arena();
  const auto &dims      = core.dims();
  const auto descriptor = arena.contains(head)
                              ? arena.linked(head, dims.values, DimVector::POS)
                              : std::nullopt;
  if (!descriptor ||
      !arena.linked(*descriptor, dims.fragmentResult, DimVector::POS))
    return std::unexpected(
        descriptorFault("fragment head " + std::to_string(head) +
                        " has no descriptor with a d.fragment-result record"));
  RoutineDescriptor routine{.convention = CallConvention::Fragment};
  // RunCall's caller-bindable signature: the descriptor's +d.grab chain on
  // +d.step, each +d.name-labelled. Every parameter on it is an argument; a
  // parameter the callee binds itself is not on the chain (§11.3).
  for (auto cell = arena.linked(*descriptor, dims.grab, DimVector::POS);
       cell && arena.contains(*cell);
       cell = arena.linked(*cell, dims.step, DimVector::POS)) {
    const auto label = arena.linked(*cell, dims.name, DimVector::POS);
    std::optional<std::string> name;
    if (label) name = arena.textOf(*label);
    routine.parameters.push_back({.name         = std::move(name),
                                  .cls          = ParamClass::Cell,
                                  .presence     = Presence::Required,
                                  .defaultEntry = {}});
  }
  routine.results.push_back(
      {.cls = ParamClass::Cell, .arity = ResultArity::ExactlyOne});
  return routine;
}

std::vector<bool> cellParameters(const VortexCore &core, const CellRef head) {
  const auto &arena     = core.arena();
  const auto &dims      = core.dims();
  const auto descriptor = arena.linked(head, dims.values, DimVector::POS);
  std::vector<bool> out;
  if (!descriptor) return out;
  for (const CellRef record :
       recordChain(arena, *descriptor, dims.grab, dims.step)) {
    const auto type = arena.linked(record, dims.values, DimVector::POS);
    out.push_back(type && arena.textOf(*type) == cellParameterType);
  }
  return out;
}

std::optional<CellRef> signatureDescriptor(const VortexCore &core,
                                           const ModuleDimensions &dims,
                                           const CellRef symbol) {
  const auto &arena = core.arena();
  const auto signature =
      arena.linked(symbol, dims[ModuleDim::Signature], DimVector::POS);
  if (!signature ||
      arena.valueKindOf(*signature) != xanadu::ValueKind::OpHandle)
    return std::nullopt;
  return arena.handleTarget(*signature);
}

std::vector<CellRef> graphOutputs(const VortexCore &core,
                                  const ModuleDimensions &dims,
                                  const CellRef symbol) {
  std::vector<CellRef> out;
  for (const CellRef record : recordChain(
           core.arena(), symbol, dims[ModuleDim::Output], core.dims().step))
    if (const auto target = core.arena().handleTarget(record))
      out.push_back(*target);
  return out;
}

namespace {

class ModuleReader {
public:
  ModuleReader(const VortexVM &vm, const ModuleDimensions &dims)
      : vm_(vm), core_(vm.core()), arena_(core_.arena()), dims_(dims) {}

  Result<ModuleInfo> read(const CellRef module) {
    ModuleInfo info;
    info.path = arena_.textOf(module);
    if (const auto idCell = field(module, ModuleDim::Id)) {
      info.id = ModuleId::fromHex(arena_.textOf(*idCell));
      if (!info.id)
        return std::unexpected(
            descriptorFault("the id row of " + info.path +
                            " is not 64 lowercase hex characters"));
    }
    if (const auto version = field(module, ModuleDim::Version))
      info.version = arena_.textOf(*version);
    // The origin is checked only for parsing: whether the author's op really
    // minted the module needs the author's history (§6.1).
    if (const auto origin = field(module, ModuleDim::Origin)) {
      const auto target = xanadu::foreignOpTarget(arena_, *origin);
      if (!target)
        return std::unexpected(descriptorFault(
            "the origin row of " + info.path + " is not a ForeignOpHandle"));
      info.origin = ModuleOrigin{.scroll   = target->scroll,
                                 .produces = target->produces.str()};
    }
    auto format = intField(module, ModuleDim::Format);
    auto abi    = readAbi(module);
    if (!format) return std::unexpected(format.error());
    if (!abi) return std::unexpected(abi.error());
    info.format = *format;
    info.abi    = *abi;

    definitions_ = chain(module, ModuleDim::Definition);

    for (const CellRef record : chain(module, ModuleDim::Dependency)) {
      DependencyInfo dependency;
      const auto id = ModuleId::fromHex(arena_.textOf(record));
      if (!id)
        return std::unexpected(
            descriptorFault("dependency record " + std::to_string(record) +
                            " does not hold 64 lowercase hex characters"));
      dependency.id = *id;
      for (const CellRef binding : chain(record, ModuleDim::Binding)) {
        auto key = keyOf(binding);
        if (!key) return std::unexpected(key.error());
        ImportBinding row{.remote = std::move(*key), .localAlias = {}};
        if (const auto alias = field(binding, ModuleDim::Alias))
          row.localAlias = arena_.textOf(*alias);
        if (const auto signature = field(binding, ModuleDim::Signature))
          row.signature = arena_.textOf(*signature);
        dependency.bindings.push_back(std::move(row));
      }
      info.dependencies.push_back(std::move(dependency));
    }
    for (const CellRef record : chain(module, ModuleDim::Service)) {
      auto minVersion = intField(record, ModuleDim::MinVersion);
      auto required   = boolField(record, ModuleDim::Required);
      if (!minVersion) return std::unexpected(minVersion.error());
      if (!required) return std::unexpected(required.error());
      info.services.push_back(
          {.service    = arena_.textOf(record),
           .minVersion = static_cast<std::uint32_t>(*minVersion),
           .required   = *required});
    }
    auto extensions = readExtensions(module);
    if (!extensions) return std::unexpected(extensions.error());
    info.extensions = std::move(*extensions);
    auto payloads   = readPayloads(module, "module " + info.path);
    if (!payloads) return std::unexpected(payloads.error());
    info.payloads = std::move(*payloads);
    auto targets  = readTargets(module, info.path);
    if (!targets) return std::unexpected(targets.error());
    info.targets      = std::move(*targets);
    auto capabilities = readCapabilities(module, info.path);
    if (!capabilities) return std::unexpected(capabilities.error());
    info.capabilityRequests = std::move(*capabilities);
    for (const CellRef symbol :
         zigzag::rankAfter(arena_, module, core_.dims().symbols)) {
      auto exported = readExport(symbol);
      if (!exported) return std::unexpected(exported.error());
      info.exports.push_back(std::move(*exported));
    }
    return info;
  }

  /// The two records a runtime must check before it decodes the rest.
  Result<ModuleGate> readGate(const CellRef module) {
    auto abi = readAbi(module);
    if (!abi) return std::unexpected(abi.error());
    auto extensions = readExtensions(module);
    if (!extensions) return std::unexpected(extensions.error());
    return ModuleGate{.abi = *abi, .extensions = std::move(*extensions)};
  }

private:
  /// `abi-major` and `abi-min`, each an Int64 that fits the unsigned member: a
  /// negative or oversized one is a malformed row and not a range to compare.
  Result<AbiVersion> readAbi(const CellRef module) {
    auto abiMin   = intField(module, ModuleDim::AbiMin);
    auto abiMajor = intField(module, ModuleDim::AbiMajor);
    if (!abiMin) return std::unexpected(abiMin.error());
    if (!abiMajor) return std::unexpected(abiMajor.error());
    constexpr std::int64_t kMax = std::numeric_limits<std::uint32_t>::max();
    if (*abiMin < 0 || *abiMin > kMax || *abiMajor < 0 || *abiMajor > kMax)
      return std::unexpected(
          descriptorFault("the abi rows of " + arena_.textOf(module) +
                          " are outside 0.." + std::to_string(kMax)));
    return AbiVersion{static_cast<std::uint32_t>(*abiMajor),
                      static_cast<std::uint32_t>(*abiMin)};
  }

  Result<std::vector<ExtensionRequirement>>
  readExtensions(const CellRef module) {
    std::vector<ExtensionRequirement> out;
    for (const CellRef record : chain(module, ModuleDim::Extension)) {
      auto required = boolField(record, ModuleDim::Required);
      if (!required) return std::unexpected(required.error());
      out.push_back({.id = arena_.textOf(record), .required = *required});
    }
    return out;
  }

  /// The module's `ext.targets` declaration, empty when it has none. A block
  /// of a version this runtime does not read is left to the required-schema
  /// check, which refuses it by name; reading it here would make it Malformed.
  Result<std::vector<std::string>> readTargets(const CellRef module,
                                               const std::string &path) {
    for (const CellRef block : chain(module, ModuleDim::Payload)) {
      if (arena_.textOf(block) != kTargetsExtension) continue;
      auto version  = intField(block, ModuleDim::PayloadVersion);
      auto required = boolField(block, ModuleDim::Required);
      if (!version) return std::unexpected(version.error());
      if (!required) return std::unexpected(required.error());
      if (*version > kTargetsPayloadVersion) return std::vector<std::string>{};
      const auto root = field(block, ModuleDim::PayloadRoot);
      const auto head = root ? arena_.handleTarget(*root) : std::nullopt;
      if (!head)
        return std::unexpected(descriptorFault("the target declaration of " +
                                               path + " has no root"));
      return readTargetIds(arena_, core_.dims().step, *head,
                           static_cast<std::uint32_t>(*version), *required,
                           path);
    }
    return std::vector<std::string>{};
  }

  /// The module's `ext.capabilities` request, empty when it has none. A
  /// block of a version this runtime does not read is left to the
  /// required-schema check; since the block is written `required false`,
  /// nothing refuses it, and it is simply not read (§5.2).
  Result<std::vector<CapabilityRequest>>
  readCapabilities(const CellRef module, const std::string &path) {
    for (const CellRef block : chain(module, ModuleDim::Payload)) {
      if (arena_.textOf(block) != kCapabilitiesExtension) continue;
      auto version = intField(block, ModuleDim::PayloadVersion);
      if (!version) return std::unexpected(version.error());
      if (*version > kCapabilitiesPayloadVersion)
        return std::vector<CapabilityRequest>{};
      const auto root = field(block, ModuleDim::PayloadRoot);
      const auto head = root ? arena_.handleTarget(*root) : std::nullopt;
      if (!head)
        return std::unexpected(descriptorFault("the capability request of " +
                                               path + " has no root"));
      return readCapabilityRequests(arena_, dims_, core_.dims().step, *head,
                                    static_cast<std::uint32_t>(*version), path);
    }
    return std::vector<CapabilityRequest>{};
  }

  /// The payload blocks chained on @p owner (a module or an export symbol);
  /// @p what names the owner in a refusal.
  Result<std::vector<PayloadInfo>> readPayloads(const CellRef owner,
                                                const std::string &what) {
    std::vector<PayloadInfo> out;
    for (const CellRef block : chain(owner, ModuleDim::Payload)) {
      auto version  = intField(block, ModuleDim::PayloadVersion);
      auto required = boolField(block, ModuleDim::Required);
      if (!version) return std::unexpected(version.error());
      if (!required) return std::unexpected(required.error());
      if (const auto opaque = field(block, ModuleDim::Opaque);
          opaque &&
          (arena_.valueKindOf(*opaque) == xanadu::ValueKind::OpHandle ||
           arena_.valueKindOf(*opaque) == xanadu::ValueKind::ForeignOpHandle))
        return std::unexpected(
            descriptorFault("the opaque part of a payload block of " + what +
                            " holds a reference"));
      out.push_back({.namespaceId = arena_.textOf(block),
                     .version     = static_cast<std::uint32_t>(*version),
                     .required    = *required});
    }
    return out;
  }

  [[nodiscard]] std::optional<CellRef> field(const CellRef owner,
                                             const ModuleDim dim) const {
    return arena_.linked(owner, dims_[dim], DimVector::POS);
  }
  [[nodiscard]] std::vector<CellRef> chain(const CellRef owner,
                                           const ModuleDim dim) const {
    return recordChain(arena_, owner, dims_[dim], core_.dims().step);
  }

  Result<std::int64_t> intField(const CellRef owner, const ModuleDim dim) {
    const auto cell  = field(owner, dim);
    const auto value = cell ? arena_.asInt64(*cell) : std::nullopt;
    if (!value)
      return std::unexpected(
          descriptorFault("cell " + std::to_string(owner) + " has no Int64 " +
                          std::string(nameOf(dim)) + " row"));
    return *value;
  }
  Result<bool> boolField(const CellRef owner, const ModuleDim dim) {
    const auto cell  = field(owner, dim);
    const auto value = cell ? arena_.asBool(*cell) : std::nullopt;
    if (!value)
      return std::unexpected(
          descriptorFault("cell " + std::to_string(owner) + " has no Bool " +
                          std::string(nameOf(dim)) + " row"));
    return *value;
  }
  template <class E>
  Result<E> enumField(const CellRef owner, const ModuleDim dim,
                      const std::int64_t count) {
    auto ordinal = intField(owner, dim);
    if (!ordinal) return std::unexpected(ordinal.error());
    return enumFromOrdinal<E>(*ordinal, count, nameOf(dim));
  }

  // A record's key: its text, and a predicate's arity when the record has an
  // arity row. No text is split.
  Result<ExportKey> keyOf(const CellRef record) {
    std::string name = arena_.textOf(record);
    if (!field(record, ModuleDim::Arity)) return ExportKey{std::move(name)};
    auto arity = intField(record, ModuleDim::Arity);
    if (!arity) return std::unexpected(arity.error());
    if (*arity < 0)
      return std::unexpected(
          descriptorFault("the arity of " + name + " is negative"));
    return ExportKey{PredicateKey{.name  = std::move(name),
                                  .arity = static_cast<std::size_t>(*arity)}};
  }

  // The definition-table position of the cell a reference cell names.
  Result<DefinitionRef> definitionNamed(const CellRef reference) {
    const auto target = arena_.handleTarget(reference);
    if (target)
      for (std::size_t i = 0; i < definitions_.size(); ++i)
        if (arena_.handleTarget(definitions_[i]) == target)
          return DefinitionRef{static_cast<std::uint32_t>(i)};
    return std::unexpected(
        descriptorFault("reference cell " + std::to_string(reference) +
                        " names no cell of the definition table"));
  }

  Result<RoutineDescriptor> readSignature(const CellRef record) {
    RoutineDescriptor routine;
    auto convention = enumField<CallConvention>(record, ModuleDim::Convention,
                                                kCallConventionCount);
    auto named      = enumField<NamedActuals>(record, ModuleDim::NamedActuals,
                                              kNamedActualsCount);
    if (!convention) return std::unexpected(convention.error());
    if (!named) return std::unexpected(named.error());
    routine.convention   = *convention;
    routine.namedActuals = *named;
    for (const CellRef param : chain(record, ModuleDim::Param)) {
      FormalParameter formal;
      if (std::string name = arena_.textOf(param); !name.empty())
        formal.name = std::move(name);
      auto cls =
          enumField<ParamClass>(param, ModuleDim::Class, kParamClassCount);
      auto presence =
          enumField<Presence>(param, ModuleDim::Presence, kPresenceCount);
      if (!cls) return std::unexpected(cls.error());
      if (!presence) return std::unexpected(presence.error());
      formal.cls      = *cls;
      formal.presence = *presence;
      if (const auto byDefault = field(param, ModuleDim::Default)) {
        auto entry = definitionNamed(*byDefault);
        if (!entry) return std::unexpected(entry.error());
        formal.defaultEntry = *entry;
      }
      routine.parameters.push_back(std::move(formal));
    }
    for (const CellRef result : chain(record, ModuleDim::Result)) {
      auto cls =
          enumField<ParamClass>(result, ModuleDim::Class, kParamClassCount);
      auto arity = enumField<ResultArity>(result, ModuleDim::ResultArity,
                                          kResultArityCount);
      if (!cls) return std::unexpected(cls.error());
      if (!arity) return std::unexpected(arity.error());
      routine.results.push_back({.cls = *cls, .arity = *arity});
    }
    for (const CellRef capture : chain(record, ModuleDim::Capture))
      routine.captures.push_back({.name = arena_.textOf(capture)});
    return routine;
  }

  Result<ExportInfo> readExport(const CellRef symbol) {
    auto key = keyOf(symbol);
    if (!key) return std::unexpected(key.error());
    auto kind =
        enumField<SymbolKind>(symbol, ModuleDim::Kind, kSymbolKindCount);
    if (!kind) return std::unexpected(kind.error());
    const bool predicate = std::holds_alternative<PredicateKey>(*key);
    if (predicate != (*kind == SymbolKind::PredicateSet))
      return std::unexpected(descriptorFault(
          "export " + keyName(*key) +
          (predicate ? " has a predicate key but is not a PredicateSet"
                     : " is a PredicateSet without a predicate key")));
    ExportInfo info{.key = std::move(*key), .kind = *kind};
    const auto entry = exportEntry(core_, symbol);
    if (const auto signature = field(symbol, ModuleDim::Signature)) {
      if (arena_.valueKindOf(*signature) == xanadu::ValueKind::OpHandle) {
        // Form A: the executable descriptor is the truth, so it is derived,
        // never stored a second time (§9.1).
        const auto target = arena_.handleTarget(*signature);
        if (!target || !arena_.contains(*target))
          return std::unexpected(descriptorFault(
              "the signature of " + keyName(info.key) + " names no cell"));
        auto routine = deriveFrameRoutine(vm_, *target);
        if (!routine) return std::unexpected(routine.error());
        info.routine = std::move(*routine);
      } else {
        auto routine = readSignature(*signature);
        if (!routine) return std::unexpected(routine.error());
        info.routine = std::move(*routine);
      }
    } else if (info.kind == SymbolKind::Fragment) {
      if (!entry)
        return std::unexpected(descriptorFault("fragment " + keyName(info.key) +
                                               " names no head"));
      auto routine = deriveFragment(core_, *entry);
      if (!routine) return std::unexpected(routine.error());
      info.routine = std::move(*routine);
    } else if (entry && (info.kind == SymbolKind::Routine ||
                         info.kind == SymbolKind::Generator ||
                         info.kind == SymbolKind::Initializer ||
                         info.kind == SymbolKind::HostRoutine)) {
      // Form B: the entry opcode's input and output wings are the
      // parameter cells, as routineBindings_ held them. An installer's host
      // routine binds its operands the same way, so it is read the same way.
      RoutineDescriptor routine{.convention =
                                    info.kind == SymbolKind::HostRoutine
                                        ? CallConvention::Host
                                        : CallConvention::WingRoutine};
      for (const auto &slot : core_.wingSlots(*entry, DimVector::POS)) {
        (void)slot;
        routine.parameters.push_back({});
      }
      for (const auto &slot : core_.wingSlots(*entry, DimVector::NEG)) {
        (void)slot;
        routine.results.push_back({});
      }
      info.routine = std::move(routine);
    }
    if (const auto yield = field(symbol, ModuleDim::Yield)) {
      auto halt = definitionNamed(*yield);
      if (!halt) return std::unexpected(halt.error());
      YieldPoint point{.haltOp = *halt, .outCell = {}};
      if (const auto out =
              arena_.linked(*yield, core_.dims().step, DimVector::POS)) {
        auto cell = definitionNamed(*out);
        if (!cell) return std::unexpected(cell.error());
        point.outCell = *cell;
      }
      if (!info.routine)
        return std::unexpected(descriptorFault("export " + keyName(info.key) +
                                               " has a yield row but no "
                                               "signature"));
      info.routine->yield = point;
    }
    if (info.kind == SymbolKind::PredicateSet) info.logic = LogicDescriptor{};
    auto payloads = readPayloads(symbol, keyName(info.key));
    if (!payloads) return std::unexpected(payloads.error());
    info.payloads = std::move(*payloads);
    return info;
  }

  const VortexVM &vm_;
  const VortexCore &core_;
  const ArenaManifold &arena_;
  const ModuleDimensions &dims_;
  std::vector<CellRef> definitions_;
};

} // namespace

Result<ModuleInfo> readModuleInfo(const VortexVM &vm,
                                  const ModuleDimensions &dims,
                                  const CellRef module) {
  if (!vm.core().arena().contains(module))
    return std::unexpected(
        fault(FaultKind::MissingModule, "cell " + std::to_string(module) +
                                            " is not a cell of the arena"));
  return ModuleReader(vm, dims).read(module);
}

Result<ModuleGate> readModuleGate(const VortexVM &vm,
                                  const ModuleDimensions &dims,
                                  const CellRef module) {
  if (!vm.core().arena().contains(module))
    return std::unexpected(
        fault(FaultKind::MissingModule, "cell " + std::to_string(module) +
                                            " is not a cell of the arena"));
  return ModuleReader(vm, dims).readGate(module);
}

// -- writer: ModuleBuilder ---------------------------------------------------

Result<ModuleBuilder> ModuleBuilder::create(VortexCore &source, ModulePath path,
                                            std::string versionLabel) {
  if (path.empty())
    return std::unexpected(
        descriptorFault("a module path is a non-empty name"));
  auto dims = ensureModuleDimensions(source);
  if (!dims) return std::unexpected(dims.error());
  return ModuleBuilder(source, *dims, std::move(path), std::move(versionLabel));
}

Result<DefinitionRef> ModuleBuilder::addDefinition(const CellRef entry) {
  if (!source_->arena().contains(entry))
    return std::unexpected(
        descriptorFault("definition " + std::to_string(entry) +
                        " is not a cell of the source arena"));
  // One position per cell, so a reader maps a reference back to one index.
  if (const auto at = std::ranges::find(definitions_, entry);
      at != definitions_.end())
    return DefinitionRef{
        static_cast<std::uint32_t>(std::distance(definitions_.begin(), at))};
  definitions_.push_back(entry);
  return DefinitionRef{static_cast<std::uint32_t>(definitions_.size() - 1)};
}

Result<void> ModuleBuilder::addOp(const CellRef instruction) {
  if (!source_->arena().contains(instruction))
    return std::unexpected(
        descriptorFault("instruction " + std::to_string(instruction) +
                        " is not a cell of the source arena"));
  // build() drops repeats: a scan here would cost a large module the square of
  // its op count.
  ops_.push_back(instruction);
  // A module that holds a row of one of these needs the extension, whichever
  // front end wrote it.
  const auto number = source_->arena().asInt64(instruction);
  const auto kind   = number ? opcodeKindAt(*number) : std::nullopt;
  if (!kind) return {};
  const auto needed = opcodeInfo(*kind).extension;
  if ((needed == kLazyExtension || needed == kLinkedCallsExtension) &&
      std::ranges::find(extensions_, needed, &ExtensionRequirement::id) ==
          extensions_.end())
    return addExtension(std::string{needed}, true);
  return {};
}

Result<void>
ModuleBuilder::addDependency(const ModuleId &id,
                             const std::span<const ImportBinding> bindings) {
  if (std::ranges::any_of(dependencies_, [&](const DependencyInfo &known) {
        return known.id == id;
      }))
    return std::unexpected(
        descriptorFault("module " + path_ + " already depends on " + id.hex()));
  for (std::size_t i = 0; i < bindings.size(); ++i) {
    if (keyName(bindings[i].remote).empty())
      return std::unexpected(
          descriptorFault("an import binding names an empty export"));
    for (std::size_t j = 0; j < i; ++j)
      if (bindings[j].remote == bindings[i].remote)
        return std::unexpected(descriptorFault("two bindings of " + id.hex() +
                                               " import " +
                                               keyName(bindings[i].remote)));
  }
  dependencies_.push_back(
      {.id = id, .bindings = {bindings.begin(), bindings.end()}});
  return {};
}

Result<void> ModuleBuilder::addService(const ServiceRequirement &service) {
  if (service.service.empty() ||
      std::ranges::any_of(services_, [&](const ServiceRequirement &known) {
        return known.service == service.service;
      }))
    return std::unexpected(descriptorFault("service " + service.service +
                                           " is empty or already required"));
  services_.push_back(service);
  return {};
}

std::optional<Fault>
ModuleBuilder::checkPayload(const PayloadBlock &block,
                            const std::string &owner) const {
  if (block.namespaceId.empty() || !source_->arena().contains(block.root))
    return descriptorFault("a payload block of " + owner +
                           " has no namespace or a root outside the source "
                           "arena");
  return std::nullopt;
}

Result<void> ModuleBuilder::addPayload(const PayloadBlock &block) {
  if (auto refusal = checkPayload(block, "module " + path_))
    return std::unexpected(std::move(*refusal));
  if (std::ranges::any_of(payloads_, [&](const PayloadBlock &known) {
        return known.namespaceId == block.namespaceId;
      }))
    return std::unexpected(descriptorFault("module " + path_ +
                                           " already has a payload block of " +
                                           block.namespaceId));
  payloads_.push_back(block);
  return {};
}

Result<void> ModuleBuilder::addExtension(std::string id, const bool required) {
  if (id.empty() ||
      std::ranges::any_of(extensions_, [&](const ExtensionRequirement &known) {
        return known.id == id;
      }))
    return std::unexpected(
        descriptorFault("extension " + id + " is empty or already named"));
  extensions_.push_back({.id = std::move(id), .required = required});
  return {};
}

Result<void> ModuleBuilder::addLinkSite(const CellRef holder,
                                        const ModuleId &id,
                                        const ExportKey &key) {
  if (!source_->arena().contains(holder))
    return std::unexpected(descriptorFault(
        "link site " + std::to_string(holder) + " is not in the source arena"));
  const auto dependency =
      std::ranges::find(dependencies_, id, &DependencyInfo::id);
  if (dependency == dependencies_.end() ||
      std::ranges::find(dependency->bindings, key, &ImportBinding::remote) ==
          dependency->bindings.end())
    return std::unexpected(
        descriptorFault("module " + path_ + " links " + keyName(key) + " of " +
                        id.hex() + " without a dependency binding for it"));
  if (std::ranges::any_of(linkSites_, [&](const LinkSiteRecord &known) {
        return known.holder == holder;
      }))
    return std::unexpected(descriptorFault("cell " + std::to_string(holder) +
                                           " is already a link site"));
  if (std::ranges::none_of(extensions_, [](const ExtensionRequirement &known) {
        return known.id == kLinkedCallsExtension;
      }))
    extensions_.push_back(
        {.id = std::string(kLinkedCallsExtension), .required = true});
  linkSites_.push_back({.holder = holder, .id = id, .key = key});
  return {};
}

namespace {

// §9.1's validity table: which conventions a kind may carry.
[[nodiscard]] bool conventionAllowed(const SymbolKind kind,
                                     const CallConvention convention) {
  switch (kind) {
  case SymbolKind::Routine:
    return convention == CallConvention::FrameRoutine ||
           convention == CallConvention::WingRoutine ||
           convention == CallConvention::InlineTemplate;
  case SymbolKind::Generator:
    return convention == CallConvention::FrameRoutine ||
           convention == CallConvention::WingRoutine;
  case SymbolKind::HostRoutine:
    return convention == CallConvention::Host;
  case SymbolKind::ClosureTemplate:
    return convention == CallConvention::FrameRoutine;
  case SymbolKind::Fragment:
    return convention == CallConvention::Fragment;
  case SymbolKind::Initializer:
    return convention == CallConvention::WingRoutine;
  case SymbolKind::GraphEntry:
  case SymbolKind::PredicateSet:
  case SymbolKind::View:
  case SymbolKind::Data:
    return false;
  }
  return false;
}

[[nodiscard]] bool hasRoutineDescriptor(const SymbolKind kind) {
  return kind != SymbolKind::GraphEntry && kind != SymbolKind::PredicateSet &&
         kind != SymbolKind::View && kind != SymbolKind::Data;
}

} // namespace

Result<void> ModuleBuilder::addExport(const Export &record) {
  const std::string &name = keyName(record.key);
  if (name.empty())
    return std::unexpected(descriptorFault("an export name is non-empty"));
  if (std::ranges::any_of(exports_, [&](const Export &known) {
        return known.key == record.key;
      })) {
    auto refusal = fault(FaultKind::DuplicateExport,
                         "module " + path_ + " already exports " +
                             (std::holds_alternative<PredicateKey>(record.key)
                                  ? std::get<PredicateKey>(record.key).display()
                                  : name));
    return std::unexpected(std::move(refusal));
  }
  const bool predicate = std::holds_alternative<PredicateKey>(record.key);
  if (predicate != (record.kind == SymbolKind::PredicateSet))
    return std::unexpected(descriptorFault(
        "export " + name + ": a predicate key is for a PredicateSet only"));
  if (record.definition.index >= definitions_.size())
    return std::unexpected(
        descriptorFault("export " + name + " names definition " +
                        std::to_string(record.definition.index) + " of " +
                        std::to_string(definitions_.size())));
  if (record.logic && record.kind != SymbolKind::PredicateSet)
    return std::unexpected(
        descriptorFault("export " + name + " carries a logic descriptor"));
  if (record.kind == SymbolKind::Initializer &&
      std::ranges::any_of(exports_, [](const Export &known) {
        return known.kind == SymbolKind::Initializer;
      }))
    return std::unexpected(
        descriptorFault("module " + path_ + " has a second Initializer"));

  if (record.frameSignature &&
      (record.routine || (record.kind != SymbolKind::Routine &&
                          record.kind != SymbolKind::Generator &&
                          record.kind != SymbolKind::ClosureTemplate)))
    return std::unexpected(descriptorFault(
        "export " + name +
        ": a descriptor signature (form A) is for a Routine, Generator or "
        "ClosureTemplate with no stored signature"));
  if (record.kind == SymbolKind::ClosureTemplate && !record.frameSignature &&
      !record.routine)
    return std::unexpected(descriptorFault("closure template " + name +
                                           " names no closure descriptor"));
  if (!record.outputs.empty() && record.kind != SymbolKind::GraphEntry)
    return std::unexpected(descriptorFault(
        "export " + name + ": only a GraphEntry has output slots"));
  for (const auto output : record.outputs)
    if (output.index >= definitions_.size())
      return std::unexpected(descriptorFault(
          "export " + name + " names an output outside the table"));
  if (record.routine && !hasRoutineDescriptor(record.kind))
    return std::unexpected(descriptorFault(
        "export " + name + " is of a kind that has no routine descriptor"));
  if (const auto &routine = record.routine) {
    if (!conventionAllowed(record.kind, routine->convention))
      return std::unexpected(descriptorFault(
          "export " + name + " carries a convention its kind does not allow"));
    if (const auto why = templateDescriptorFault(record.kind, *routine))
      return std::unexpected(descriptorFault("export " + name + ": " + *why));
    const auto inRange = [&](const DefinitionRef ref) {
      return ref.index < definitions_.size();
    };
    for (std::size_t i = 0; i < routine->parameters.size(); ++i) {
      const auto &formal = routine->parameters[i];
      if (formal.presence == Presence::Variadic &&
          i + 1 != routine->parameters.size())
        return std::unexpected(descriptorFault(
            "export " + name + ": a variadic formal must be the last"));
      if (formal.name && formal.name->empty())
        return std::unexpected(
            descriptorFault("export " + name + " has an empty formal name"));
      if (formal.defaultEntry && !inRange(*formal.defaultEntry))
        return std::unexpected(descriptorFault(
            "export " + name + " names a default outside the table"));
    }
    for (const auto &result : routine->results) {
      if (result.cls != ParamClass::Stream) continue;
      if (result.arity != ResultArity::ExactlyOne)
        return std::unexpected(descriptorFault(
            "export " + name + ": a Stream result port is ExactlyOne"));
      if (record.kind == SymbolKind::Routine)
        return std::unexpected(descriptorFault(
            "export " + name +
            ": a Stream result port makes the routine a Generator"));
    }
    const bool needsYield = record.kind == SymbolKind::Generator &&
                            routine->convention == CallConvention::WingRoutine;
    if (needsYield != routine->yield.has_value())
      return std::unexpected(descriptorFault(
          "export " + name +
          (needsYield
               ? ": a wing-bound Generator carries a yield point"
               : ": only a wing-bound Generator carries a yield point")));
    if (routine->yield &&
        (!inRange(routine->yield->haltOp) ||
         (routine->yield->outCell && !inRange(*routine->yield->outCell))))
      return std::unexpected(descriptorFault(
          "export " + name + " names a yield cell outside the table"));
    if (record.kind == SymbolKind::Initializer &&
        (!routine->parameters.empty() || routine->results.size() != 1 ||
         !routine->captures.empty()))
      return std::unexpected(descriptorFault(
          "initializer " + name +
          " has parameters, captures, or other than one result"));
  }
  for (const auto &block : record.payloads)
    if (auto refusal = checkPayload(block, name))
      return std::unexpected(std::move(*refusal));
  exports_.push_back(record);
  return {};
}

namespace {

// Writes one module's cells. Every record is its own cell, every field one
// dimension, and every enumeration an Int64 on the record (§6.3).
class ModuleWriter {
public:
  ModuleWriter(VortexCore &core, const ModuleDimensions &dims)
      : core_(core), arena_(core.arena()), dims_(dims) {}

  void link(const CellRef from, const ModuleDim dim, const CellRef to) {
    zigzag::expectWritten(arena_.link(from, dims_[dim], DimVector::POS, to));
  }
  void step(const CellRef from, const CellRef to) {
    zigzag::expectWritten(
        arena_.link(from, core_.dims().step, DimVector::POS, to));
  }
  CellRef text(const std::string_view value) { return arena_.makeCell(value); }
  CellRef integer(const std::int64_t value) {
    return arena_.makeScalarCell(value);
  }
  CellRef boolean(const bool value) { return arena_.makeScalarCell(value); }
  CellRef reference(const CellRef target) {
    return core_.makeReference(target).value();
  }

  // `owner +dim` then a `+d.step` chain of @p records.
  void chain(const CellRef owner, const ModuleDim dim,
             const std::span<const CellRef> records) {
    for (std::size_t i = 0; i < records.size(); ++i) {
      if (i == 0)
        link(owner, dim, records[i]);
      else
        step(records[i - 1], records[i]);
    }
  }

  CellRef keyRecord(const ExportKey &key) {
    const CellRef record = text(keyName(key));
    if (const auto arity = keyArity(key))
      link(record, ModuleDim::Arity,
           integer(static_cast<std::int64_t>(*arity)));
    return record;
  }

  void signature(const CellRef symbol, const RoutineDescriptor &routine,
                 const std::vector<CellRef> &definitions) {
    const CellRef record = arena_.makeCell();
    link(symbol, ModuleDim::Signature, record);
    link(record, ModuleDim::Convention,
         integer(static_cast<std::int64_t>(routine.convention)));
    link(record, ModuleDim::NamedActuals,
         integer(static_cast<std::int64_t>(routine.namedActuals)));
    std::vector<CellRef> params;
    for (const auto &formal : routine.parameters) {
      const CellRef param = text(formal.name.value_or(std::string{}));
      link(param, ModuleDim::Class,
           integer(static_cast<std::int64_t>(formal.cls)));
      link(param, ModuleDim::Presence,
           integer(static_cast<std::int64_t>(formal.presence)));
      if (formal.defaultEntry)
        link(param, ModuleDim::Default,
             reference(definitions[formal.defaultEntry->index]));
      params.push_back(param);
    }
    chain(record, ModuleDim::Param, params);
    std::vector<CellRef> results;
    for (const auto &port : routine.results) {
      const CellRef result = arena_.makeCell();
      link(result, ModuleDim::Class,
           integer(static_cast<std::int64_t>(port.cls)));
      link(result, ModuleDim::ResultArity,
           integer(static_cast<std::int64_t>(port.arity)));
      results.push_back(result);
    }
    chain(record, ModuleDim::Result, results);
    std::vector<CellRef> captures;
    for (const auto &capture : routine.captures)
      captures.push_back(text(capture.name));
    chain(record, ModuleDim::Capture, captures);
    if (routine.yield) {
      const CellRef halt = reference(definitions[routine.yield->haltOp.index]);
      link(symbol, ModuleDim::Yield, halt);
      if (routine.yield->outCell)
        step(halt, reference(definitions[routine.yield->outCell->index]));
    }
  }

  void payloads(const CellRef symbol, const std::vector<PayloadBlock> &blocks) {
    std::vector<CellRef> records;
    for (const auto &block : blocks) {
      const CellRef record = text(block.namespaceId);
      link(record, ModuleDim::PayloadVersion,
           integer(static_cast<std::int64_t>(block.version)));
      link(record, ModuleDim::Required, boolean(block.required));
      link(record, ModuleDim::PayloadRoot, reference(block.root));
      if (block.opaque)
        link(record, ModuleDim::Opaque,
             std::visit(
                 [&](const auto &value) -> CellRef {
                   using T = std::remove_cvref_t<decltype(value)>;
                   if constexpr (std::same_as<T, std::string>)
                     return text(value);
                   else
                     return arena_.makeScalarCell(value);
                 },
                 *block.opaque));
      records.push_back(record);
    }
    chain(symbol, ModuleDim::Payload, records);
  }

private:
  VortexCore &core_;
  ArenaManifold &arena_;
  const ModuleDimensions &dims_;
};

} // namespace

Result<BuiltModule> ModuleBuilder::build() {
  if (built_)
    return std::unexpected(
        fault(FaultKind::InvalidState, "module " + path_ + " is built"));
  auto &arena = source_->arena();
  if (arena.outstandingMarks() != 0)
    return std::unexpected(fault(
        FaultKind::OpenScope,
        "module " + path_ +
            " cannot be built while a mark is outstanding: release() would "
            "truncate its cells"));
  for (const CellRef cell : definitions_)
    if (!arena.contains(cell))
      return std::unexpected(descriptorFault(
          "definition " + std::to_string(cell) + " is no longer in the arena"));
  built_ = true;

  ModuleWriter write(*source_, dims_);
  const CellRef module = write.text(path_);
  write.link(module, ModuleDim::Format, write.integer(kModuleManifestFormat));
  write.link(module, ModuleDim::AbiMin,
             write.integer(static_cast<std::int64_t>(kAbiVersion.minor)));
  write.link(module, ModuleDim::AbiMajor,
             write.integer(static_cast<std::int64_t>(kAbiVersion.major)));
  write.link(module, ModuleDim::Version, write.text(version_));

  // Manifest records in canonical order, so a reader and the digest see one
  // order whatever order the producer added them in.
  auto dependencies = dependencies_;
  std::ranges::sort(dependencies, {},
                    [](const DependencyInfo &d) { return d.id.hex(); });
  std::vector<CellRef> records;
  for (const auto &dependency : dependencies) {
    const CellRef record = write.text(dependency.id.hex());
    std::vector<CellRef> bindings;
    for (const auto &binding : dependency.bindings) {
      const CellRef row = write.keyRecord(binding.remote);
      if (binding.localAlias)
        write.link(row, ModuleDim::Alias, write.text(*binding.localAlias));
      if (binding.signature)
        write.link(row, ModuleDim::Signature, write.text(*binding.signature));
      bindings.push_back(row);
      // A link site names its binding row before the id is computed, so
      // the call site's target is part of the module's identity.
      for (const auto &site : linkSites_)
        if (site.id == dependency.id && site.key == binding.remote)
          source_->setReference(site.holder, row);
    }
    write.chain(record, ModuleDim::Binding, bindings);
    records.push_back(record);
  }
  write.chain(module, ModuleDim::Dependency, records);

  auto services = services_;
  std::ranges::sort(services, {}, &ServiceRequirement::service);
  records.clear();
  for (const auto &service : services) {
    const CellRef record = write.text(service.service);
    write.link(record, ModuleDim::MinVersion,
               write.integer(static_cast<std::int64_t>(service.minVersion)));
    write.link(record, ModuleDim::Required, write.boolean(service.required));
    records.push_back(record);
  }
  write.chain(module, ModuleDim::Service, records);

  auto extensions = extensions_;
  std::ranges::sort(extensions, {}, &ExtensionRequirement::id);
  records.clear();
  for (const auto &extension : extensions) {
    const CellRef record = write.text(extension.id);
    write.link(record, ModuleDim::Required, write.boolean(extension.required));
    records.push_back(record);
  }
  write.chain(module, ModuleDim::Extension, records);

  auto payloads = payloads_;
  std::ranges::sort(payloads, {}, &PayloadBlock::namespaceId);
  write.payloads(module, payloads);

  records.clear();
  for (const CellRef entry : definitions_)
    records.push_back(write.reference(entry));
  write.chain(module, ModuleDim::Definition, records);

  if (!ops_.empty()) {
    const CellRef opsRecord = arena.makeCell();
    write.link(module, ModuleDim::Ops, opsRecord);
    records.clear();
    std::unordered_set<CellRef> written;
    for (const CellRef op : ops_)
      if (written.insert(op).second) records.push_back(write.reference(op));
    zigzag::expectWritten(arena.link(opsRecord, source_->dims().values,
                                     DimVector::POS, records.front()));
    for (std::size_t i = 1; i < records.size(); ++i)
      write.step(records[i - 1], records[i]);
  }

  // A definition that several exports share, or whose entry another record
  // already reaches along -d.values, is entered through a reference cell per
  // export, so no two +d.values edges meet at one cell (§6.3).
  std::map<std::uint32_t, std::size_t> sharers;
  for (const auto &record : exports_) ++sharers[record.definition.index];
  auto exports = exports_;
  std::ranges::stable_sort(exports, [](const Export &a, const Export &b) {
    return canonicalBefore(a.key, b.key);
  });
  std::optional<CellRef> previous;
  for (const auto &record : exports) {
    const CellRef symbol = write.keyRecord(record.key);
    const CellRef entry  = definitions_[record.definition.index];
    const bool direct =
        sharers.at(record.definition.index) == 1 &&
        !arena.linked(entry, source_->dims().values, DimVector::NEG);
    zigzag::expectWritten(arena.link(symbol, source_->dims().values,
                                     DimVector::POS,
                                     direct ? entry : write.reference(entry)));
    write.link(symbol, ModuleDim::Kind,
               write.integer(static_cast<std::int64_t>(record.kind)));
    if (record.routine)
      write.signature(symbol, *record.routine, definitions_);
    else if (record.frameSignature)
      write.link(symbol, ModuleDim::Signature, write.reference(entry));
    std::vector<CellRef> outputs;
    for (const auto output : record.outputs)
      outputs.push_back(write.reference(definitions_[output.index]));
    write.chain(symbol, ModuleDim::Output, outputs);
    write.payloads(symbol, record.payloads);
    zigzag::expectWritten(arena.link(previous.value_or(module),
                                     source_->dims().symbols, DimVector::POS,
                                     symbol));
    previous = symbol;
  }

  const auto dimensions = dimensionRank(*source_);
  auto closure =
      walkModuleClosure(arena, nullptr,
                        {.module     = module,
                         .home       = source_->home(),
                         .dimensions = dimensions,
                         .maxCells   = RuntimeLimits{}.closureCellsFor(path_)});
  if (!closure) return std::unexpected(closure.error());
  // A closure value among the cells is the module's from here on, and the
  // digest reads its witness.
  if (settleModuleWitnesses(*source_, closure->copySet)) {
    closure = walkModuleClosure(
        arena, nullptr,
        {.module = module, .home = source_->home(), .dimensions = dimensions});
    if (!closure) return std::unexpected(closure.error());
  }
  // The id row is written after the digest it records, and the digest does
  // not read it, so nothing is circular.
  write.link(module, ModuleDim::Id, write.text(closure->id.hex()));
  return BuiltModule{.module = module, .id = closure->id};
}

// -- the installer (§7.10, PR-11) --------------------------------------------

Result<ModuleInstaller> ModuleInstaller::create(VortexStdLib &stdlib,
                                                ModulePath path,
                                                std::string versionLabel,
                                                const ModuleId &id) {
  if (path.empty())
    return std::unexpected(
        descriptorFault("a module path is a non-empty name"));
  auto dims = ensureModuleDimensions(stdlib.core());
  if (!dims) return std::unexpected(dims.error());
  return ModuleInstaller(stdlib, *dims, std::move(path),
                         std::move(versionLabel), id);
}

ModuleInstaller ModuleInstaller::create(VortexStdLib &stdlib,
                                        const ModuleDimensions &dims,
                                        ModulePath path,
                                        std::string versionLabel,
                                        const ModuleId &id) {
  return ModuleInstaller(stdlib, dims, std::move(path), std::move(versionLabel),
                         id);
}

std::optional<CellRef> ModuleInstaller::installed() const {
  const auto &core = stdlib_->core();
  const auto found = findModuleById(core, dims_, id_);
  if (found && core.arena().textOf(*found) == path_) return found;
  return std::nullopt;
}

Result<void> ModuleInstaller::adopt(const CellRef existing) {
  const auto &core = stdlib_->core();
  for (const auto &[name, entry, frame, signature] : exports_) {
    const auto symbol = resolveExport(core, dims_, existing, ExportKey{name});
    if (!symbol) return std::unexpected(symbol.error());
    const auto target = exportEntry(core, *symbol);
    if (!target)
      return std::unexpected(descriptorFault("export " + name + " of " + path_ +
                                             " names no entry"));
    if (*target == entry) continue;
    if (!stdlib_->mirrorRoutine(entry, *target))
      return std::unexpected(descriptorFault(
          "export " + name + " of " + path_ +
          " has another shape on the rank than this library built"));
  }
  return {};
}

Result<void> ModuleInstaller::addExport(std::string name, const CellRef entry) {
  if (name.empty())
    return std::unexpected(descriptorFault("an export name is non-empty"));
  if (!stdlib_->core().arena().contains(entry))
    return std::unexpected(descriptorFault(
        "export " + name + " names a cell the arena does not hold"));
  if (std::ranges::any_of(
          exports_, [&](const Entry &known) { return known.name == name; }))
    return std::unexpected(
        fault(FaultKind::DuplicateExport,
              "module " + path_ + " already exports " + name));
  exports_.push_back({.name = std::move(name), .entry = entry});
  return {};
}

Result<void> ModuleInstaller::addFrameExport(std::string name,
                                             const CellRef descriptor,
                                             const std::string_view signature) {
  if (const auto routine = deriveFrameRoutine(stdlib_->vm(), descriptor);
      !routine)
    return std::unexpected(routine.error());
  std::optional<Signature> typed;
  if (!signature.empty()) {
    auto read = parseSignature(signature);
    if (!read)
      return std::unexpected(
          fault(FaultKind::Unsupported, name + ": " + read.error()));
    typed = *std::move(read);
  }
  if (auto added = addExport(std::move(name), descriptor); !added) return added;
  exports_.back().frame     = true;
  exports_.back().signature = std::move(typed);
  return {};
}

namespace {

// How many slots one wing of @p entry holds.
[[nodiscard]] std::size_t wingCount(const VortexCore &core, const CellRef entry,
                                    const DimVector side) {
  std::size_t count = 0;
  for (const CellRef slot : core.wingSlots(entry, side)) {
    (void)slot;
    ++count;
  }
  return count;
}

} // namespace

Result<CellRef> ModuleInstaller::install() {
  auto &core  = stdlib_->core();
  auto &arena = core.arena();
  if (installed_)
    return std::unexpected(
        fault(FaultKind::InvalidState, "module " + path_ + " is installed"));
  if (arena.outstandingMarks() != 0)
    return std::unexpected(
        fault(FaultKind::OpenScope,
              "module " + path_ +
                  " cannot be installed while a mark is outstanding: release() "
                  "would truncate its cells"));
  installed_ = true;

  ModuleWriter write(core, dims_);
  const CellRef module = write.text(path_);
  write.link(module, ModuleDim::Format, write.integer(kModuleManifestFormat));
  write.link(module, ModuleDim::AbiMin,
             write.integer(static_cast<std::int64_t>(kAbiVersion.minor)));
  write.link(module, ModuleDim::AbiMajor,
             write.integer(static_cast<std::int64_t>(kAbiVersion.major)));
  write.link(module, ModuleDim::Version, write.text(version_));

  // The symbol rank in canonical order (§6.4), and a reference cell for an
  // entry several exports share or another record already enters, so no two
  // +d.values edges meet at one cell (§6.3).
  std::map<CellRef, std::size_t> sharers;
  for (const auto &record : exports_) ++sharers[record.entry];
  auto exports = exports_;
  std::ranges::stable_sort(exports, {}, &Entry::name);
  std::optional<CellRef> previous;
  for (const auto &record : exports) {
    const CellRef symbol = write.text(record.name);
    const bool direct =
        sharers.at(record.entry) == 1 &&
        !arena.linked(record.entry, core.dims().values, DimVector::NEG);
    zigzag::expectWritten(
        arena.link(symbol, core.dims().values, DimVector::POS,
                   direct ? record.entry : write.reference(record.entry)));
    SymbolKind kind   = SymbolKind::Data;
    const auto params = stdlib_->wingParameters(record.entry);
    if (stdlib_->routineOf(record.entry))
      kind = SymbolKind::HostRoutine;
    else if (params || record.frame)
      kind = SymbolKind::Routine;
    write.link(symbol, ModuleDim::Kind,
               write.integer(static_cast<std::int64_t>(kind)));
    // A routine whose entry's wings are its parameters is read from them
    // (form B); one whose parameters reach past its entry op (clamp's hi is
    // an operand of its second op) stores its signature (form D).
    if (record.frame) {
      write.link(symbol, ModuleDim::Signature, write.reference(record.entry));
    } else if (kind != SymbolKind::Data &&
               (!params ||
                wingCount(core, record.entry, DimVector::POS) !=
                    params->inputs.size() ||
                wingCount(core, record.entry, DimVector::NEG) !=
                    params->outputs.size())) {
      RoutineDescriptor routine{.convention =
                                    kind == SymbolKind::HostRoutine
                                        ? CallConvention::Host
                                        : CallConvention::WingRoutine};
      if (params) {
        routine.parameters.resize(params->inputs.size());
        routine.results.resize(params->outputs.size());
      }
      write.signature(symbol, routine, {});
    }
    if (record.signature)
      write.payloads(symbol, {signaturePayload(core, *record.signature)});
    zigzag::expectWritten(arena.link(previous.value_or(module),
                                     core.dims().symbols, DimVector::POS,
                                     symbol));
    previous = symbol;
  }
  write.link(module, ModuleDim::Id, write.text(id_.hex()));

  auto published = publishModule(core, dims_, module);
  if (!published) return std::unexpected(std::move(published.error()));
  // One id is one module (§6.7): a catalog whose cells hash to a module
  // already on the rank under another path would leave this path unbound.
  if (*published != module)
    return std::unexpected(
        fault(FaultKind::IdentityMismatch, path_ + " hashes to the id of " +
                                               arena.textOf(*published) +
                                               ", which is already installed"));
  stdlib_->noteInstallerModule(*published);
  return *published;
}

CellRef installModule(VortexStdLib &stdlib, const InstallerModuleRow &row,
                      const std::function<void(ModuleInstaller &)> &build) {
  const auto refusal = [&](const Fault &error) {
    return std::logic_error("installing " + std::string{row.path} + ": " +
                            error.message);
  };
  const auto id = ModuleId::fromHex(row.id);
  if (!id)
    throw std::logic_error("installer id of " + std::string{row.path} +
                           " is not 64 hex characters");
  auto installer = ModuleInstaller::create(stdlib, std::string{row.path},
                                           std::string{kInstallerVersion}, *id);
  if (!installer) throw refusal(installer.error());
  if (const auto existing = installer->installed()) return *existing;
  build(*installer);
  auto done = installer->install();
  if (!done) throw refusal(done.error());
  return *done;
}

namespace {

// An instruction as the closure walk tells it from a data constant (§6.4):
// an Int64 that decodes as an opcode and sits in an instruction chain.
[[nodiscard]] bool instructionShaped(const VortexCore &core,
                                     const CellRef cell) {
  const auto &arena = core.arena();
  const auto value  = arena.asInt64(cell);
  if (!value || !opcodeKindAt(*value)) return false;
  return arena.linked(cell, core.dims().spin, DimVector::POS) ||
         arena.linked(cell, core.dims().spin, DimVector::NEG) ||
         arena.linked(cell, core.dims().grab, DimVector::POS);
}

} // namespace

Result<void> materializeInstallerTables(VortexStdLib &stdlib,
                                        const CellRef module) {
  auto &core  = stdlib.core();
  auto &arena = core.arena();
  auto dims   = ensureModuleDimensions(core);
  if (!dims) return std::unexpected(dims.error());
  if (arena.linked(module, (*dims)[ModuleDim::Definition], DimVector::POS) ||
      arena.linked(module, (*dims)[ModuleDim::Ops], DimVector::POS))
    return {};
  if (arena.outstandingMarks() != 0)
    return std::unexpected(
        fault(FaultKind::OpenScope,
              "the tables of " + arena.textOf(module) +
                  " cannot be built while a mark is outstanding"));

  std::vector<CellRef> symbols;
  std::vector<CellRef> entries;
  for (const CellRef symbol :
       zigzag::rankAfter(arena, module, core.dims().symbols)) {
    symbols.push_back(symbol);
    if (const auto entry = exportEntry(core, symbol);
        entry && std::ranges::find(entries, *entry) == entries.end())
      entries.push_back(*entry);
  }

  // Every instruction the exports reach, by the closure walk's own edges, up
  // to another module's cells, where that walk stops too (§6.4).
  const auto dimensionList = dimensionRank(core);
  const std::unordered_set<CellRef> isDimension(dimensionList.begin(),
                                                dimensionList.end());
  std::vector<CellRef> ops;
  std::unordered_set<CellRef> seen;
  std::vector<CellRef> stack(symbols.rbegin(), symbols.rend());
  while (!stack.empty()) {
    const CellRef cell = stack.back();
    stack.pop_back();
    if (cell == module || cell == core.home() || isDimension.contains(cell) ||
        !seen.insert(cell).second)
      continue;
    if (arena.linked(cell, (*dims)[ModuleDim::Id], DimVector::POS)) continue;
    if (instructionShaped(core, cell)) ops.push_back(cell);
    for (const auto &link : arena.dimensionsOf(cell)) {
      if (link.dim == core.dims().stdlib || link.dim == core.dims().dims)
        continue;
      if (const auto pos = present(link.pos)) stack.push_back(*pos);
      if (const auto neg = present(link.neg)) stack.push_back(*neg);
    }
    if (const auto target = arena.handleTarget(cell)) stack.push_back(*target);
  }
  std::ranges::sort(ops);

  ModuleWriter write(core, *dims);
  std::vector<CellRef> records;
  for (const CellRef entry : entries) records.push_back(write.reference(entry));
  write.chain(module, ModuleDim::Definition, records);
  if (!ops.empty()) {
    const CellRef opsRecord = arena.makeCell();
    write.link(module, ModuleDim::Ops, opsRecord);
    records.clear();
    for (const CellRef op : ops) records.push_back(write.reference(op));
    zigzag::expectWritten(arena.link(opsRecord, core.dims().values,
                                     DimVector::POS, records.front()));
    for (std::size_t i = 1; i < records.size(); ++i)
      write.step(records[i - 1], records[i]);
  }
  return {};
}

Result<ModuleId> recomputeInstallerModuleId(VortexStdLib &stdlib,
                                            const CellRef module) {
  if (stdlib.ranRoutineInPlace())
    return std::unexpected(
        fault(FaultKind::Unsupported,
              "an installer routine has run in place here, so the cells of " +
                  stdlib.core().arena().textOf(module) +
                  " are no longer the installer generation's"));
  if (auto tables = materializeInstallerTables(stdlib, module); !tables)
    return std::unexpected(std::move(tables.error()));
  auto &core            = stdlib.core();
  const auto dimensions = dimensionRank(core);
  auto closure          = walkModuleClosure(
      core.arena(), nullptr,
      {.module = module, .home = core.home(), .dimensions = dimensions});
  if (!closure) return std::unexpected(std::move(closure.error()));
  return closure->id;
}

} // namespace zigzag::vortex::abi
