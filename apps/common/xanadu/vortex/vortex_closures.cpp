#include "common/xanadu/vortex/closure_witness.hpp"
#include "common/xanadu/vortex/lens_record.hpp"
#include "common/xanadu/vortex/table_undo.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"

#include <algorithm>
#include <array>
#include <limits>
#include <ranges>
#include <stdexcept>
#include <unordered_set>

#include "common/xanadu/zigzag/arena_savepoint.hpp"
#include "common/xanadu/zigzag/query_scalar.hpp"
#include <gleditor/cpp26.hpp>

namespace zigzag::vortex {
namespace {

constexpr std::string_view closureDescriptorTag = zigzag::closureDescriptorKind;
constexpr std::string_view closureValueTag      = closureValueClaimText;
constexpr std::string_view frameReferenceRole   = "ref.frame-descriptor";
constexpr std::string_view captureCountRole     = "count.capture-streams";
constexpr std::string_view minFormalRole        = "count.min-formals";
constexpr std::string_view maxFormalRole        = "count.max-formals";
constexpr std::string_view variadicFormalRole   = "index.variadic-formal";
constexpr std::string_view formalNamesPresentRole = "flag.formal-names";
// The name is a cell on d.name off the record, not spelled into its role.
constexpr std::string_view formalNameRole        = "name.formal";
constexpr std::string_view presenceTrueRole      = "ref.presence-true";
constexpr std::string_view presenceFalseRole     = "ref.presence-false";
constexpr std::string_view captureInputRole      = "input.capture";
constexpr std::string_view appliedInputRole      = "input.applied";
constexpr std::string_view contextInputRole      = "input.context";
constexpr std::string_view presenceInputRole     = "input.applied-presence";
constexpr std::string_view restInputRole         = "input.applied-rest";
constexpr std::string_view restGroupsInputRole   = "input.applied-rest-groups";
constexpr std::string_view selfInputRole         = "input.self";
constexpr std::string_view valueDescriptorRole   = "ref.descriptor";
constexpr std::string_view environmentStreamRole = "env.stream";
constexpr std::string_view environmentMemberRole = "ref.environment-member";

ClosureDescriptorError
closureError(std::string message,
             const std::optional<LimitKey> limitKey = std::nullopt) {
  return {.message = std::move(message), .limitKey = limitKey};
}

/// The stream-count row a descriptor exceeds, when it is a limit that it
/// exceeds and not a malformed arity.
std::optional<LimitKey> streamLimitKey(const std::size_t captures,
                                       const std::size_t maxFormals,
                                       const std::size_t minFormals,
                                       const bool variadic,
                                       const LogicalClosureLimits &limits) {
  if (captures > limits.maxCaptureStreams)
    return limit_key::kClosureMaxCaptureStreams;
  if (maxFormals > limits.maxAppliedStreams ||
      (variadic && minFormals > limits.maxAppliedStreams))
    return limit_key::kClosureMaxAppliedStreams;
  return std::nullopt;
}

std::optional<std::string> boundedText(const ArenaManifold &arena,
                                       const CellRef cell,
                                       const std::size_t byteLimit) {
  if (!arena.contains(cell)) return std::nullopt;
  std::size_t bytes = 0;
  const auto spans  = arena.contentOf(cell);
  if (spans.size() > byteLimit) return std::nullopt;
  for (const auto &span : spans) {
    arena.consumeWork();
    if (span.length > byteLimit - std::min(bytes, byteLimit))
      return std::nullopt;
    bytes += static_cast<std::size_t>(span.length);
  }
  auto text = arena.textOf(cell);
  if (text.size() != bytes) return std::nullopt;
  return text;
}

std::expected<std::optional<CellRef>, ClosureDescriptorError>
boundedMetadataLink(const ArenaManifold &arena, const CellRef cell,
                    const DimRef dimension, const DimVector direction,
                    const std::size_t relationLimit) {
  const auto links = arena.dimensionsOf(cell);
  if (links.size() > relationLimit)
    return std::unexpected(
        closureError("closure metadata cell exceeds its relation limit",
                     limit_key::kClosureMaxMetadataRelations));
  std::optional<CellRef> target;
  for (const auto &link : links) {
    arena.consumeWork();
    if (link.dim != dimension) continue;
    const auto neighbor = link.neighbor(direction);
    if (!neighbor) continue;
    if (target)
      return std::unexpected(
          closureError("closure metadata has duplicate directed links"));
    target = *neighbor;
  }
  return target;
}

std::optional<std::string> claimedTag(const VortexCore &core,
                                      const CellRef root,
                                      const std::size_t byteLimit,
                                      const std::size_t relationLimit) {
  const auto &arena    = core.arena();
  const auto dimension = core.dims().runtimeObjectClaim;
  if (!dimension || !arena.contains(root) ||
      arena.valueKindOf(root) != xanadu::ValueKind::None)
    return std::nullopt;
  const auto probe = boundedText(arena, root, byteLimit);
  if (!probe || *probe != zigzag::runtimeObjectProbeText) return std::nullopt;
  if (arena.dimensionsOf(root).size() > relationLimit) return std::nullopt;
  const auto claim = zigzag::classifyRuntimeObjectRoot(
      arena, root, *dimension,
      {.maxRootRelations = relationLimit,
       .maxMappingWork =
           byteLimit > SIZE_MAX / 4
               ? SIZE_MAX
               : std::max<std::size_t>(
                     zigzag::zigzagLimits().runtimeObject.maxMappingWork,
                     byteLimit * 4)});
  if (claim == zigzag::RuntimeObjectClaimResult::FuelExhausted)
    throw zigzag::BudgetExhausted("Vortex evaluation work budget exhausted");
  if (claim != zigzag::RuntimeObjectClaimResult::Claimed) return std::nullopt;
  const auto kindCell = arena.linked(root, *dimension, DimVector::POS);
  if (!kindCell) return std::nullopt;
  const auto text = boundedText(arena, *kindCell, byteLimit);
  if (!text || (*text != closureDescriptorTag && *text != closureValueTag))
    return std::nullopt;
  return text;
}

std::expected<std::vector<CellRef>, ClosureDescriptorError>
closureWing(const VortexCore &core, const CellRef opcode, const DimVector side,
            const std::size_t portLimit, const std::size_t relationLimit) {
  const auto &arena = core.arena();
  auto head =
      boundedMetadataLink(arena, opcode, core.dims().grab, side, relationLimit);
  if (!head) return std::unexpected(head.error());
  auto current = *head;
  std::vector<CellRef> operands;
  std::unordered_set<CellRef> visited;
  while (current) {
    arena.consumeWork();
    if (operands.size() >= portLimit || !visited.insert(*current).second)
      return std::unexpected(closureError(
          "closure operand wing exceeds its port limit or cycles"));
    const auto target = slotTarget(arena, *current);
    if (!target || !arena.contains(*target))
      return std::unexpected(
          closureError("closure operand wing requires reference-cell slots"));
    operands.push_back(*target);
    auto next = boundedMetadataLink(arena, *current, core.dims().step,
                                    DimVector::POS, relationLimit);
    if (!next) return std::unexpected(next.error());
    current = *next;
  }
  return operands;
}

bool closureOperandHasPipeline(const VortexCore &core, const CellRef cell) {
  if (cell == core.home()) return false;
  // Actual data cells may have many dimensions. Charge their inspection
  // without imposing the metadata relation cap on the captured data itself.
  for (const auto &link : core.arena().dimensionsOf(cell)) {
    core.arena().consumeWork();
    if (link.dim == core.dims().spin)
      return !link.neighbor(DimVector::NEG) && link.neighbor(DimVector::POS);
  }
  return false;
}

CellRef makeClaimedRoot(VortexCore &core, const std::string_view tag,
                        const std::size_t metadataLimit) {
  if (tag.size() > metadataLimit ||
      zigzag::runtimeObjectProbeText.size() > metadataLimit)
    throw zigzag::LimitExceeded("closure metadata tag exceeds its byte limit",
                                limit_key::kClosureMaxMetadataBytes);
  const auto dimension = core.dims().runtimeObjectClaim;
  if (!dimension)
    throw std::runtime_error("Vortex runtime-object dimension is unavailable");
  auto &arena        = core.arena();
  const CellRef root = arena.makeCell();
  const auto probe   = arena.intern(zigzag::runtimeObjectProbeText);
  expectWritten(
      arena.setContent(root, std::span<const xanadu::PrimediaSpan>{&probe, 1}));
  expectWritten(arena.setValueBits(root, xanadu::ValueKind::None, 0));
  const CellRef kindCell = arena.makeCell(tag);
  expectWritten(arena.setValueBits(kindCell, xanadu::ValueKind::None, 0));
  expectWritten(arena.link(root, *dimension, DimVector::POS, kindCell));
  return root;
}

void addRecord(VortexCore &core, const CellRef root,
               const std::string_view role, const std::uint64_t value,
               std::optional<CellRef> &tail) {
  auto &arena          = core.arena();
  const CellRef record = arena.makeCell(role);
  expectWritten(arena.setValueBits(record, xanadu::ValueKind::Int64, value));
  expectWritten(arena.link(tail.value_or(root),
                           tail ? core.dims().step : core.dims().grab,
                           DimVector::POS, record));
  tail = record;
}

/// A record that names a cell: the record is itself a reference cell, so the
/// arena renumbers, copies out and exports it by what it names.
void addReferenceRecord(VortexCore &core, const CellRef root,
                        const std::string_view role, const CellRef target,
                        std::optional<CellRef> &tail) {
  auto &arena          = core.arena();
  const CellRef record = arena.makeCell(role);
  expectWritten(arena.setValueBits(record, xanadu::ValueKind::OpHandle,
                                   static_cast<std::uint64_t>(target)));
  expectWritten(arena.link(tail.value_or(root),
                           tail ? core.dims().step : core.dims().grab,
                           DimVector::POS, record));
  tail = record;
}

/// A record whose value is an index and whose name is a cell of its own on
/// d.name, so a formal's name is read as a cell and never cut out of a role.
void addNamedRecord(VortexCore &core, const CellRef root,
                    const std::string_view role, const std::uint64_t value,
                    const std::string_view name, std::optional<CellRef> &tail) {
  addRecord(core, root, role, value, tail);
  auto &arena = core.arena();
  expectWritten(
      arena.link(*tail, core.dims().name, false, arena.makeCell(name)));
}

bool addWithin(std::size_t &total, std::size_t amount, std::size_t limit);

std::expected<void, ClosureDescriptorError>
validateClosureSpec(const VortexVM &vm, const ClosureDescriptorSpec &spec) {
  const auto fail =
      [](std::string message,
         const std::optional<LimitKey> key =
             std::nullopt) -> std::expected<void, ClosureDescriptorError> {
    return std::unexpected(closureError(std::move(message), key));
  };
  const auto limits = vm.closureLimits();
  if (limits.maxCaptureStreams > closureStreamCapacity ||
      limits.maxAppliedStreams > closureStreamCapacity ||
      limits.maxMetadataRelations > closureMetadataRelationCapacity)
    return fail("closure limits exceed their fixed capacities");
  const std::size_t minFormalCount =
      spec.minFormalCount.value_or(spec.maxFormalCount);
  if (spec.captureStreamCount > limits.maxCaptureStreams ||
      spec.maxFormalCount > limits.maxAppliedStreams ||
      (spec.variadicFormalIndex ? minFormalCount > limits.maxAppliedStreams
                                : minFormalCount > spec.maxFormalCount) ||
      (spec.variadicFormalIndex &&
       (*spec.variadicFormalIndex >= spec.maxFormalCount ||
        *spec.variadicFormalIndex + 1 != spec.maxFormalCount)) ||
      (spec.formalNames && spec.formalNames->size() != spec.maxFormalCount))
    return fail("closure descriptor exceeds its stream-count limit",
                streamLimitKey(spec.captureStreamCount, spec.maxFormalCount,
                               minFormalCount,
                               spec.variadicFormalIndex.has_value(), limits));
  std::unordered_set<std::string> formalNames;
  if (spec.formalNames) {
    std::size_t nameBytes = 0;
    for (const auto &name : *spec.formalNames) {
      if (!name) continue;
      if (name->empty() || name->size() > limits.maxMetadataBytes ||
          !addWithin(nameBytes, name->size(), limits.maxMetadataBytes) ||
          !formalNames.insert(*name).second)
        return fail("closure formal names are empty, duplicated, or oversized");
    }
  }
  std::optional<FrameDescriptor> frame;
  if (spec.frameDescriptor) {
    const auto parsed = vm.frameDescriptor(*spec.frameDescriptor);
    if (!parsed)
      return fail("closure frame descriptor: " + parsed.error().message);
    frame = *parsed;
  } else if (!spec.frameInputs.empty()) {
    return fail("closure without a frame cannot map frame inputs");
  }
  const std::size_t framePorts = frame ? frame->argumentPorts.size() : 0;
  if (spec.frameInputs.size() != framePorts)
    return fail("closure source map must cover every frame argument port");
  std::size_t recordCount = 5;
  if (recordCount > limits.maxDescriptorRecords)
    return fail("closure descriptor exceeds the descriptor-record limit",
                limit_key::kClosureMaxDescriptorRecords);
  const auto formalNameRecords =
      spec.formalNames ? static_cast<std::size_t>(std::ranges::count_if(
                             *spec.formalNames,
                             [](const auto &name) { return name.has_value(); }))
                       : 0;
  if ((spec.frameDescriptor &&
       !addWithin(recordCount, 1, limits.maxDescriptorRecords)) ||
      (spec.variadicFormalIndex &&
       !addWithin(recordCount, 1, limits.maxDescriptorRecords)) ||
      (spec.formalNames &&
       !addWithin(recordCount, 1, limits.maxDescriptorRecords)) ||
      !addWithin(recordCount, spec.frameInputs.size(),
                 limits.maxDescriptorRecords) ||
      !addWithin(recordCount, formalNameRecords, limits.maxDescriptorRecords))
    return fail("closure descriptor exceeds the descriptor-record limit",
                limit_key::kClosureMaxDescriptorRecords);

  std::vector<bool> captureUsed(spec.captureStreamCount, false);
  std::vector<bool> appliedUsed(spec.maxFormalCount, false);
  std::vector<bool> presenceUsed(spec.maxFormalCount, false);
  std::size_t restSourceCount = 0;
  std::size_t selfSourceCount = 0;
  for (std::size_t portIndex = 0; portIndex < spec.frameInputs.size();
       ++portIndex) {
    const auto &input       = spec.frameInputs[portIndex];
    const auto portKind     = frame->argumentPorts[portIndex].kind;
    std::vector<bool> *used = nullptr;
    switch (input.source) {
    case ClosureInputSource::Capture:
      if (input.index < captureUsed.size()) used = &captureUsed;
      break;
    case ClosureInputSource::Applied:
      if (input.index < appliedUsed.size() &&
          input.index != spec.variadicFormalIndex.value_or(SIZE_MAX))
        used = &appliedUsed;
      break;
    case ClosureInputSource::Context:
      if (input.index != 0 || portKind != FramePortKind::Stream)
        return fail("closure context source must map to a Stream port");
      continue;
    case ClosureInputSource::AppliedPresence:
      if (input.index < presenceUsed.size()) used = &presenceUsed;
      break;
    case ClosureInputSource::Self:
      // One cell, the closure applied: a Stream port would make "self" a
      // sequence and a second source would name the same cell twice.
      if (input.index != 0 || portKind != FramePortKind::Cell ||
          ++selfSourceCount > 1)
        return fail("closure self source must map once to a Cell port");
      continue;
    case ClosureInputSource::AppliedRest:
    case ClosureInputSource::AppliedRestGroups:
      if (spec.variadicFormalIndex && input.index == *spec.variadicFormalIndex)
        ++restSourceCount;
      if (spec.variadicFormalIndex &&
          input.index == *spec.variadicFormalIndex &&
          ((input.source == ClosureInputSource::AppliedRest &&
            portKind == FramePortKind::Stream) ||
           (input.source == ClosureInputSource::AppliedRestGroups &&
            portKind == FramePortKind::Groups)))
        continue;
      return fail("closure rest source must map once to the final rest formal");
    }
    if (used == nullptr)
      return fail("closure source map contains an out-of-range source");
    if ((input.source == ClosureInputSource::AppliedPresence &&
         portKind != FramePortKind::Cell) ||
        (input.source == ClosureInputSource::Context &&
         portKind != FramePortKind::Stream) ||
        (input.source != ClosureInputSource::AppliedRestGroups &&
         portKind == FramePortKind::Groups))
      return fail("closure source kind does not match its frame port kind");
    (*used)[input.index] = true;
  }
  if (std::ranges::any_of(captureUsed, [](bool used) { return !used; }) || [&] {
        for (std::size_t index = 0; index < appliedUsed.size(); ++index)
          if (index != spec.variadicFormalIndex.value_or(SIZE_MAX) &&
              !appliedUsed[index])
            return true;
        return false;
      }())
    return fail("every closure source stream must be used by the frame");
  if (restSourceCount > 1)
    return fail("closure rest source is mapped more than once");
  if (spec.variadicFormalIndex && restSourceCount != 1)
    return fail("closure variadic formal requires exactly one rest source");
  for (std::size_t index = 0; index < presenceUsed.size(); ++index) {
    if (presenceUsed[index] &&
        std::ranges::count_if(spec.frameInputs, [index](const auto &input) {
          return input.source == ClosureInputSource::AppliedPresence &&
                 input.index == index;
        }) != 1)
      return fail("closure presence source is mapped more than once");
  }
  return {};
}

bool addWithin(std::size_t &total, const std::size_t amount,
               const std::size_t limit) {
  if (total > limit || amount > limit - total) return false;
  total += amount;
  return true;
}

struct ClosureActualMapping {
  std::vector<std::optional<std::size_t>> actualFormals;
  std::vector<std::size_t> restActuals;
  std::vector<bool> formalAssigned;
};

std::expected<ClosureActualMapping, ClosureDescriptorError>
mapClosureActualNames(ArenaManifold &arena,
                      const ParsedClosureDescriptor &descriptor,
                      const std::vector<std::string> &names) {
  const auto fail = [](std::string message,
                       const std::optional<LimitKey> key = std::nullopt)
      -> std::expected<ClosureActualMapping, ClosureDescriptorError> {
    return std::unexpected(closureError(std::move(message), key));
  };
  ClosureActualMapping mapping;
  mapping.actualFormals.resize(names.size());
  mapping.formalAssigned.resize(descriptor.maxFormalCount, false);
  const std::size_t fixedCount =
      descriptor.variadicFormalIndex.value_or(descriptor.maxFormalCount);
  std::size_t nextFixed = 0;
  bool namedSeen        = false;
  bool namedRestSeen    = false;
  std::unordered_set<std::string> seenLabels;
  for (std::size_t actual = 0; actual < names.size(); ++actual) {
    const auto &name = names[actual];
    if (name.empty()) {
      if (namedSeen)
        return fail("closure positional actual follows a named actual");
      if (nextFixed < fixedCount) {
        mapping.actualFormals[actual]     = nextFixed;
        mapping.formalAssigned[nextFixed] = true;
        ++nextFixed;
      } else if (descriptor.variadicFormalIndex) {
        mapping.restActuals.push_back(actual);
        mapping.formalAssigned[*descriptor.variadicFormalIndex] = true;
      } else {
        return fail("closure call supplies more actuals than formal slots");
      }
      continue;
    }

    namedSeen = true;
    if (!seenLabels.insert(name).second)
      return fail("closure call repeats a named label");
    if (!descriptor.formalNames)
      return fail("closure named actual targets an unnamed signature");
    std::optional<std::size_t> target;
    for (std::size_t formal = 0; formal < descriptor.formalNames->size();
         ++formal) {
      arena.consumeWork();
      if ((*descriptor.formalNames)[formal] == name) {
        target = formal;
        break;
      }
    }
    if (!target) return fail("closure call names an unknown formal");
    if (descriptor.variadicFormalIndex == target) {
      if (namedRestSeen)
        return fail(
            "closure call supplies the named rest formal more than once");
      namedRestSeen = true;
      mapping.restActuals.push_back(actual);
      mapping.formalAssigned[*target] = true;
      continue;
    }
    if (mapping.formalAssigned[*target])
      return fail("closure call assigns a fixed formal more than once");
    mapping.actualFormals[actual]   = *target;
    mapping.formalAssigned[*target] = true;
  }
  return mapping;
}

template <typename OpcodeLookup, typename GroupsPortCheck>
std::expected<std::vector<std::string>, ClosureDescriptorError>
readClosureActualNames(ArenaManifold &arena,
                       const std::span<const CellRef> nameSlots,
                       const std::size_t byteLimit,
                       const std::size_t relationLimit,
                       const std::optional<DimRef> runtimeObjectClaim,
                       const std::unordered_set<CellRef> &streamSlots,
                       const std::unordered_set<CellRef> &iteratorSlots,
                       const OpcodeLookup &getOpcodeKind,
                       const GroupsPortCheck &isGroupsPort) {
  std::vector<std::string> names;
  names.reserve(nameSlots.size());
  std::size_t totalBytes = 0;
  for (const CellRef slot : nameSlots) {
    arena.consumeWork();
    if (!arena.contains(slot) || getOpcodeKind(slot) ||
        streamSlots.contains(slot) || iteratorSlots.contains(slot) ||
        isGroupsPort(slot) ||
        arena.valueKindOf(slot) != xanadu::ValueKind::None)
      return std::unexpected(
          closureError("closure actual name must be a plain String cell"));
    const auto name = boundedText(arena, slot, byteLimit);
    if (!name)
      return std::unexpected(
          closureError("closure actual name exceeds its byte limit",
                       limit_key::kClosureMaxMetadataBytes));
    if (!addWithin(totalBytes, name->size(), byteLimit))
      return std::unexpected(closureError(
          "closure actual names exceed their aggregate byte limit"));
    if (*name == zigzag::runtimeObjectProbeText && runtimeObjectClaim) {
      const std::size_t mappingWork =
          byteLimit > SIZE_MAX / 4
              ? SIZE_MAX
              : std::max<std::size_t>(
                    zigzag::zigzagLimits().runtimeObject.maxMappingWork,
                    byteLimit * 4);
      const auto claim = zigzag::classifyRuntimeObjectRoot(
          arena, slot, *runtimeObjectClaim,
          {.maxRootRelations = relationLimit, .maxMappingWork = mappingWork});
      if (claim == zigzag::RuntimeObjectClaimResult::FuelExhausted)
        throw zigzag::BudgetExhausted(
            "Vortex evaluation work budget exhausted");
      if (claim != zigzag::RuntimeObjectClaimResult::NoClaim)
        return std::unexpected(closureError(
            "closure actual name must be an unclaimed plain String cell"));
    }
    names.push_back(*name);
  }
  return names;
}

} // namespace

VortexVM *VortexVM::setClosureLimits(const LogicalClosureLimits limits) {
  if (limits.maxCaptureStreams > closureStreamCapacity ||
      limits.maxAppliedStreams > closureStreamCapacity ||
      limits.maxMetadataRelations > closureMetadataRelationCapacity)
    throw std::invalid_argument("closure limits exceed their fixed capacities");
  closureLimits_ = limits;
  return this;
}

std::expected<CellRef, ClosureDescriptorError>
VortexVM::makeClosureDescriptor(const ClosureDescriptorSpec &spec) try {
  auto &arena = core_.arena();
  if (const auto valid = validateClosureSpec(*this, spec); !valid)
    return std::unexpected(valid.error());
  const auto limits = closureLimits_;
  const std::size_t minFormalCount =
      spec.minFormalCount.value_or(spec.maxFormalCount);
  std::size_t recordCount = 5;
  if (recordCount > limits.maxDescriptorRecords)
    return std::unexpected(
        closureError("closure descriptor exceeds the descriptor-record limit",
                     limit_key::kClosureMaxDescriptorRecords));
  if ((spec.frameDescriptor &&
       !addWithin(recordCount, 1, limits.maxDescriptorRecords)) ||
      (spec.variadicFormalIndex &&
       !addWithin(recordCount, 1, limits.maxDescriptorRecords)) ||
      (spec.formalNames &&
       !addWithin(recordCount, 1, limits.maxDescriptorRecords)) ||
      !addWithin(recordCount, spec.frameInputs.size(),
                 limits.maxDescriptorRecords) ||
      (spec.formalNames &&
       !addWithin(recordCount,
                  static_cast<std::size_t>(std::ranges::count_if(
                      *spec.formalNames,
                      [](const auto &name) { return name.has_value(); })),
                  limits.maxDescriptorRecords)))
    return std::unexpected(
        closureError("closure descriptor exceeds the descriptor-record limit",
                     limit_key::kClosureMaxDescriptorRecords));
  const auto roleTooLong = [&](const std::string_view role) {
    return role.size() > limits.maxMetadataBytes;
  };
  if (roleTooLong(frameReferenceRole) || roleTooLong(captureCountRole) ||
      roleTooLong(minFormalRole) || roleTooLong(maxFormalRole) ||
      roleTooLong(variadicFormalRole) || roleTooLong(formalNamesPresentRole) ||
      roleTooLong(formalNameRole) || roleTooLong(presenceTrueRole) ||
      roleTooLong(presenceFalseRole) || roleTooLong(captureInputRole) ||
      roleTooLong(appliedInputRole) || roleTooLong(contextInputRole) ||
      roleTooLong(presenceInputRole) || roleTooLong(restInputRole) ||
      roleTooLong(restGroupsInputRole) || roleTooLong(selfInputRole) ||
      zigzag::runtimeObjectProbeText.size() > limits.maxMetadataBytes ||
      closureDescriptorTag.size() > limits.maxMetadataBytes)
    return std::unexpected(
        closureError("closure descriptor metadata exceeds its byte limit",
                     limit_key::kClosureMaxMetadataBytes));
  if (spec.formalNames)
    for (const auto &name : *spec.formalNames)
      if (name && name->size() > limits.maxMetadataBytes)
        return std::unexpected(
            closureError("closure formal name exceeds its byte limit",
                         limit_key::kClosureMaxMetadataBytes));
  if (spec.frameDescriptor &&
      *spec.frameDescriptor >
          static_cast<CellRef>(std::numeric_limits<std::int64_t>::max()))
    return std::unexpected(closureError(
        "closure frame descriptor reference is not representable"));
  for (std::size_t index = 0; index < recordCount; ++index) arena.consumeWork();
  arena.consumeWork();
  arena.consumeWork();
  try {
    zigzag::ArenaSavepoint savepoint(arena);
    const CellRef trueCell  = arena.makeScalarCell(true);
    const CellRef falseCell = arena.makeScalarCell(false);
    if (trueCell >
            static_cast<CellRef>(std::numeric_limits<std::int64_t>::max()) ||
        falseCell >
            static_cast<CellRef>(std::numeric_limits<std::int64_t>::max()))
      return std::unexpected(
          closureError("closure presence reference is not representable"));
    const CellRef root =
        makeClaimedRoot(core_, closureDescriptorTag, limits.maxMetadataBytes);
    std::optional<CellRef> tail;
    if (spec.frameDescriptor)
      addReferenceRecord(core_, root, frameReferenceRole, *spec.frameDescriptor,
                         tail);
    addRecord(core_, root, captureCountRole,
              static_cast<std::uint64_t>(spec.captureStreamCount), tail);
    addRecord(core_, root, minFormalRole,
              static_cast<std::uint64_t>(minFormalCount), tail);
    addRecord(core_, root, maxFormalRole,
              static_cast<std::uint64_t>(spec.maxFormalCount), tail);
    addReferenceRecord(core_, root, presenceTrueRole, trueCell, tail);
    addReferenceRecord(core_, root, presenceFalseRole, falseCell, tail);
    if (spec.variadicFormalIndex)
      addRecord(core_, root, variadicFormalRole,
                static_cast<std::uint64_t>(*spec.variadicFormalIndex), tail);
    if (spec.formalNames) {
      addRecord(core_, root, formalNamesPresentRole, 1, tail);
      for (std::size_t index = 0; index < spec.formalNames->size(); ++index) {
        const auto &name = (*spec.formalNames)[index];
        if (!name) continue;
        addNamedRecord(core_, root, formalNameRole,
                       static_cast<std::uint64_t>(index), *name, tail);
      }
    }
    for (const auto &input : spec.frameInputs) {
      std::string_view role;
      switch (input.source) {
      case ClosureInputSource::Capture:
        role = captureInputRole;
        break;
      case ClosureInputSource::Applied:
        role = appliedInputRole;
        break;
      case ClosureInputSource::Context:
        role = contextInputRole;
        break;
      case ClosureInputSource::AppliedPresence:
        role = presenceInputRole;
        break;
      case ClosureInputSource::AppliedRest:
        role = restInputRole;
        break;
      case ClosureInputSource::AppliedRestGroups:
        role = restGroupsInputRole;
        break;
      case ClosureInputSource::Self:
        role = selfInputRole;
        break;
      }
      addRecord(core_, root, role, static_cast<std::uint64_t>(input.index),
                tail);
    }
    savepoint.commit();
    return root;
  } catch (const std::exception &error) {
    return std::unexpected(
        closureError(error.what(), zigzag::limitKeyOf(error)));
  }
} catch (const std::exception &error) {
  return std::unexpected(closureError(error.what(), zigzag::limitKeyOf(error)));
}

std::expected<ParsedClosureDescriptor, ClosureDescriptorError>
VortexVM::closureDescriptor(const CellRef root) const try {
  const auto &arena = core_.arena();
  const auto fail   = [](std::string message,
                       const std::optional<LimitKey> key = std::nullopt)
      -> std::expected<ParsedClosureDescriptor, ClosureDescriptorError> {
    return std::unexpected(closureError(std::move(message), key));
  };
  const auto tag = claimedTag(core_, root, closureLimits_.maxMetadataBytes,
                              closureLimits_.maxMetadataRelations);
  if (!tag || *tag != closureDescriptorTag)
    return fail("invalid Vortex closure descriptor header or version");

  ParsedClosureDescriptor parsed;
  std::optional<std::size_t> captureCount;
  std::optional<std::size_t> minFormalCount;
  std::optional<std::size_t> maxFormalCount;
  std::optional<std::size_t> variadicFormalIndex;
  std::optional<bool> hasFormalNames;
  std::optional<CellRef> presenceTrue;
  std::optional<CellRef> presenceFalse;
  std::vector<std::pair<ClosureInputSource, std::size_t>> mappedInputs;
  std::vector<std::pair<std::size_t, std::string>> formalNameRecords;
  std::size_t formalNameBytes = 0;
  std::unordered_set<CellRef> visited;
  auto firstRecord =
      boundedMetadataLink(arena, root, core_.dims().grab, DimVector::POS,
                          closureLimits_.maxMetadataRelations);
  if (!firstRecord)
    return fail(firstRecord.error().message, firstRecord.error().limitKey);
  auto record = *firstRecord;
  while (record) {
    arena.consumeWork();
    if (visited.size() >= closureLimits_.maxDescriptorRecords)
      return fail("closure descriptor exceeds the descriptor-record limit",
                  limit_key::kClosureMaxDescriptorRecords);
    if (!visited.insert(*record).second)
      return fail("closure descriptor contains a record cycle");
    if (!arena.contains(*record))
      return fail("closure descriptor record has an invalid value type");
    const auto role =
        boundedText(arena, *record, closureLimits_.maxMetadataBytes);
    if (!role)
      return fail("closure descriptor role exceeds its byte limit",
                  limit_key::kClosureMaxMetadataBytes);
    // The roles that name a cell are reference cells; every other record is a
    // count or an index, which is data.
    const bool namesCell = *role == frameReferenceRole ||
                           *role == presenceTrueRole ||
                           *role == presenceFalseRole;
    std::optional<std::int64_t> value{0};
    std::optional<CellRef> named;
    if (namesCell) {
      named = arena.handleTarget(*record);
      if (!named)
        return fail("closure descriptor record has an invalid value type");
    } else {
      if (arena.valueKindOf(*record) != xanadu::ValueKind::Int64)
        return fail("closure descriptor record has an invalid value type");
      value = arena.asInt64(*record);
      if (!value || *value < 0)
        return fail("closure descriptor record has an invalid integer");
    }
    if (*role == frameReferenceRole) {
      if (parsed.frameDescriptor)
        return fail("closure frame descriptor reference is invalid");
      const CellRef target = *named;
      if (!arena.contains(target))
        return fail("closure frame descriptor reference is missing");
      parsed.frameDescriptor = target;
    } else if (*role == captureCountRole) {
      if (captureCount || static_cast<std::uint64_t>(*value) > SIZE_MAX)
        return fail("closure capture stream count is duplicated or invalid");
      captureCount = static_cast<std::size_t>(*value);
    } else if (*role == minFormalRole || *role == maxFormalRole) {
      auto &count = *role == minFormalRole ? minFormalCount : maxFormalCount;
      if (count || static_cast<std::uint64_t>(*value) > SIZE_MAX)
        return fail("closure formal count is duplicated or invalid");
      count = static_cast<std::size_t>(*value);
    } else if (*role == variadicFormalRole) {
      if (variadicFormalIndex || static_cast<std::uint64_t>(*value) > SIZE_MAX)
        return fail("closure variadic formal index is duplicated or invalid");
      variadicFormalIndex = static_cast<std::size_t>(*value);
    } else if (*role == formalNamesPresentRole) {
      if (hasFormalNames || *value != 1)
        return fail(
            "closure formal-name table marker is duplicated or invalid");
      hasFormalNames = true;
    } else if (*role == presenceTrueRole || *role == presenceFalseRole) {
      auto &reference =
          *role == presenceTrueRole ? presenceTrue : presenceFalse;
      if (reference)
        return fail("closure presence reference is duplicated or invalid");
      const CellRef target = *named;
      const auto boolean   = arena.asBool(target);
      if (!boolean || *boolean != (*role == presenceTrueRole))
        return fail("closure presence reference has an invalid Bool value");
      reference = target;
    } else if (*role == formalNameRole) {
      if (static_cast<std::uint64_t>(*value) > SIZE_MAX)
        return fail("closure formal-name index is not representable");
      const auto nameCell =
          boundedMetadataLink(arena, *record, core_.dims().name, DimVector::POS,
                              closureLimits_.maxMetadataRelations);
      if (!nameCell)
        return fail(nameCell.error().message, nameCell.error().limitKey);
      if (!*nameCell)
        return fail("closure formal-name record has no name cell");
      const auto name =
          boundedText(arena, **nameCell, closureLimits_.maxMetadataBytes);
      if (!name || name->empty())
        return fail("closure formal name is empty or exceeds its byte limit");
      const auto nameIndex = static_cast<std::size_t>(*value);
      if (!addWithin(formalNameBytes, name->size(),
                     closureLimits_.maxMetadataBytes) ||
          std::ranges::any_of(formalNameRecords, [&](const auto &item) {
            return item.first == nameIndex || item.second == *name;
          }))
        return fail(
            "closure formal name is duplicate or exceeds its byte limit");
      formalNameRecords.emplace_back(nameIndex, *name);
    } else if (*role == captureInputRole || *role == appliedInputRole ||
               *role == contextInputRole || *role == presenceInputRole ||
               *role == restInputRole || *role == restGroupsInputRole ||
               *role == selfInputRole) {
      if (static_cast<std::uint64_t>(*value) > SIZE_MAX)
        return fail("closure source index is not representable");
      const auto source =
          *role == captureInputRole    ? ClosureInputSource::Capture
          : *role == appliedInputRole  ? ClosureInputSource::Applied
          : *role == contextInputRole  ? ClosureInputSource::Context
          : *role == presenceInputRole ? ClosureInputSource::AppliedPresence
          : *role == restInputRole     ? ClosureInputSource::AppliedRest
          : *role == selfInputRole     ? ClosureInputSource::Self
                                       : ClosureInputSource::AppliedRestGroups;
      mappedInputs.emplace_back(source, static_cast<std::size_t>(*value));
    } else {
      return fail("closure descriptor contains an unknown record role");
    }
    const auto next =
        boundedMetadataLink(arena, *record, core_.dims().step, DimVector::POS,
                            closureLimits_.maxMetadataRelations);
    if (!next) return fail(next.error().message, next.error().limitKey);
    record = *next;
  }
  if (!captureCount || !minFormalCount || !maxFormalCount || !presenceTrue ||
      !presenceFalse)
    return fail("closure descriptor is missing required counts or references");
  if (*captureCount > closureLimits_.maxCaptureStreams ||
      *maxFormalCount > closureLimits_.maxAppliedStreams ||
      (variadicFormalIndex ? *minFormalCount > closureLimits_.maxAppliedStreams
                           : *minFormalCount > *maxFormalCount))
    return fail("closure descriptor exceeds its stream-count limit",
                streamLimitKey(*captureCount, *maxFormalCount, *minFormalCount,
                               variadicFormalIndex.has_value(),
                               closureLimits_));
  parsed.captureStreamCount  = *captureCount;
  parsed.minFormalCount      = *minFormalCount;
  parsed.maxFormalCount      = *maxFormalCount;
  parsed.variadicFormalIndex = variadicFormalIndex;
  parsed.presenceTrue        = *presenceTrue;
  parsed.presenceFalse       = *presenceFalse;
  parsed.frameInputs.reserve(mappedInputs.size());
  for (const auto &[source, index] : mappedInputs)
    parsed.frameInputs.push_back({.source = source, .index = index});
  if (hasFormalNames.value_or(false)) {
    parsed.formalNames.emplace(*maxFormalCount);
    for (const auto &[index, name] : formalNameRecords) {
      if (index >= parsed.formalNames->size())
        return fail(
            "closure formal-name table contains duplicate or invalid entries");
      (*parsed.formalNames)[index] = name;
    }
  } else if (!formalNameRecords.empty()) {
    return fail("closure formal-name record has no table marker");
  }

  ClosureDescriptorSpec spec{.frameDescriptor     = parsed.frameDescriptor,
                             .captureStreamCount  = parsed.captureStreamCount,
                             .minFormalCount      = parsed.minFormalCount,
                             .maxFormalCount      = parsed.maxFormalCount,
                             .frameInputs         = parsed.frameInputs,
                             .variadicFormalIndex = parsed.variadicFormalIndex,
                             .formalNames         = parsed.formalNames};
  if (const auto valid = validateClosureSpec(*this, spec); !valid)
    return fail(valid.error().message, valid.error().limitKey);
  return parsed;
} catch (const std::exception &error) {
  return std::unexpected(closureError(error.what(), zigzag::limitKeyOf(error)));
}

std::expected<CellRef, ClosureDescriptorError> VortexVM::makeClosureValue(
    const CellRef descriptor,
    const std::span<const std::vector<CellRef>> resolvedActuals) try {
  auto &arena = core_.arena();
  const auto fail =
      [](std::string message,
         const std::optional<LimitKey> key =
             std::nullopt) -> std::expected<CellRef, ClosureDescriptorError> {
    return std::unexpected(closureError(std::move(message), key));
  };
  const auto parsed = closureDescriptor(descriptor);
  if (!parsed) return fail(parsed.error().message, parsed.error().limitKey);
  if (parsed->captureStreamCount != resolvedActuals.size())
    return fail("closure capture arity does not match its descriptor");
  // The two lifetime caps are budget stops a host may raise or reset, so they
  // are typed; the per-call caps below stay descriptor refusals.
  const auto spent =
      [](std::string message,
         const std::optional<LimitKey> key =
             std::nullopt) -> std::expected<CellRef, ClosureDescriptorError> {
    return std::unexpected(ClosureDescriptorError{.message = std::move(message),
                                                  .fault   = FaultKind::Budget,
                                                  .limitKey = key});
  };
  if (closureValuesCreated_ >= closureLimits_.maxValuesCreated)
    return spent("closure value creation limit exceeded",
                 limit_key::kClosureMaxValuesCreated);
  std::size_t capturedRefs = 0;
  for (const auto &actual : resolvedActuals) {
    if (!addWithin(capturedRefs, actual.size(), closureLimits_.maxCapturedRefs))
      return fail("closure captured-reference limit exceeded",
                  limit_key::kClosureMaxCapturedRefs);
    for (const auto cell : actual) {
      arena.consumeWork();
      if (!arena.contains(cell) ||
          cell > static_cast<CellRef>(std::numeric_limits<std::int64_t>::max()))
        return fail("closure capture refers to a missing cell");
      // A closure captured by reference is the closure that was meant, not
      // whatever its number names now.
      if (const auto stale = closureStaleReason(core_, cell))
        return fail("closure capture: " + *stale);
    }
  }
  std::size_t recordCount = 0;
  if (!addWithin(recordCount, 1, closureLimits_.maxValueRecords) ||
      !addWithin(recordCount, parsed->captureStreamCount,
                 closureLimits_.maxValueRecords) ||
      !addWithin(recordCount, capturedRefs, closureLimits_.maxValueRecords))
    return fail("closure value exceeds its record limit",
                limit_key::kClosureMaxValueRecords);
  std::size_t environmentRecords = 0;
  if (!addWithin(environmentRecords, parsed->captureStreamCount,
                 closureLimits_.maxEnvironmentRecords) ||
      !addWithin(environmentRecords, capturedRefs,
                 closureLimits_.maxEnvironmentRecords))
    return fail("closure environment exceeds its record limit",
                limit_key::kClosureMaxEnvironmentRecords);
  std::size_t valueCells = 0;
  if (!addWithin(valueCells, 3, SIZE_MAX) ||
      !addWithin(valueCells, parsed->captureStreamCount, SIZE_MAX) ||
      !addWithin(valueCells, capturedRefs, SIZE_MAX))
    return fail("closure environment cell count is not representable");
  if (valueCells > closureLimits_.maxEnvironmentCellsCreated -
                       std::min(closureEnvironmentCellsCreated_,
                                closureLimits_.maxEnvironmentCellsCreated))
    return spent("closure environment-cell creation limit exceeded",
                 limit_key::kClosureMaxEnvironmentCells);
  if (valueDescriptorRole.size() > closureLimits_.maxMetadataBytes ||
      environmentStreamRole.size() > closureLimits_.maxMetadataBytes ||
      environmentMemberRole.size() > closureLimits_.maxMetadataBytes ||
      closureValueTag.size() > closureLimits_.maxMetadataBytes)
    return fail("closure value metadata exceeds its byte limit",
                limit_key::kClosureMaxMetadataBytes);
  for (std::size_t index = 0; index < recordCount; ++index) arena.consumeWork();
  try {
    zigzag::ArenaSavepoint savepoint(arena);
    const CellRef root = makeClaimedRoot(core_, closureValueTag,
                                         closureLimits_.maxMetadataBytes);
    std::optional<CellRef> tail;
    addReferenceRecord(core_, root, valueDescriptorRole, descriptor, tail);
    for (std::size_t index = 0; index < resolvedActuals.size(); ++index) {
      addRecord(core_, root, environmentStreamRole,
                static_cast<std::uint64_t>(index), tail);
      const auto &actual = resolvedActuals[index];
      for (const auto cell : actual)
        addReferenceRecord(core_, root, environmentMemberRole, cell, tail);
    }
    // The number is the closure's identity for every holder that keeps it as
    // one, so the root records the epoch it was minted in beside itself.
    witnessClosureRoot(core_, root);
    savepoint.commit();
    ++closureValuesCreated_;
    closureEnvironmentCellsCreated_ += valueCells;
    return root;
  } catch (const std::exception &error) {
    // A spent budget is no descriptor fault; let it reach the typed channel.
    if (faultOf(error)) throw;
    return fail(error.what());
  }
} catch (const std::exception &error) {
  // Kept, not dropped: a fuel or cell stop while the value is minted is a
  // budget stop with its dimension, and CreateClosure forwards it.
  return std::unexpected(
      ClosureDescriptorError{.message  = error.what(),
                             .fault    = faultOf(error),
                             .limitKey = zigzag::limitKeyOf(error)});
}

std::expected<ClosureValue, ClosureDescriptorError>
VortexVM::closureValue(const CellRef root) const try {
  const auto &arena = core_.arena();
  const auto fail   = [](std::string message,
                       const std::optional<LimitKey> key = std::nullopt)
      -> std::expected<ClosureValue, ClosureDescriptorError> {
    return std::unexpected(closureError(std::move(message), key));
  };
  const auto tag = claimedTag(core_, root, closureLimits_.maxMetadataBytes,
                              closureLimits_.maxMetadataRelations);
  if (!tag || *tag != closureValueTag)
    return fail("invalid Vortex closure value header or version");
  std::unordered_set<CellRef> visited;
  std::optional<CellRef> descriptor;
  std::vector<std::vector<CellRef>> environment;
  std::optional<std::size_t> currentStream;
  std::optional<ParsedClosureDescriptor> parsedClosure;
  std::size_t environmentRecords = 0;
  std::size_t environmentRefs    = 0;
  auto firstRecord =
      boundedMetadataLink(arena, root, core_.dims().grab, DimVector::POS,
                          closureLimits_.maxMetadataRelations);
  if (!firstRecord)
    return fail(firstRecord.error().message, firstRecord.error().limitKey);
  auto record = *firstRecord;
  while (record) {
    arena.consumeWork();
    if (visited.size() >= closureLimits_.maxValueRecords)
      return fail("closure value exceeds its record limit",
                  limit_key::kClosureMaxValueRecords);
    if (!visited.insert(*record).second)
      return fail("closure value contains a record cycle");
    if (!arena.contains(*record))
      return fail("closure value record has an invalid value type");
    const auto role =
        boundedText(arena, *record, closureLimits_.maxMetadataBytes);
    if (!role)
      return fail("closure value role exceeds its byte limit",
                  limit_key::kClosureMaxMetadataBytes);
    const bool namesCell =
        *role == valueDescriptorRole || *role == environmentMemberRole;
    std::optional<std::int64_t> value{0};
    std::optional<CellRef> named;
    if (namesCell) {
      named = arena.handleTarget(*record);
      if (!named) return fail("closure value record has an invalid value type");
    } else {
      if (arena.valueKindOf(*record) != xanadu::ValueKind::Int64)
        return fail("closure value record has an invalid value type");
      value = arena.asInt64(*record);
      if (!value || *value < 0)
        return fail("closure value record has an invalid integer");
    }
    if (*role == valueDescriptorRole) {
      if (descriptor) return fail("closure value has duplicate descriptors");
      const CellRef target = *named;
      if (!arena.contains(target))
        return fail("closure value descriptor is missing");
      const auto parsedDescriptor = closureDescriptor(target);
      if (!parsedDescriptor)
        return fail("closure value descriptor: " +
                    parsedDescriptor.error().message);
      parsedClosure = *parsedDescriptor;
      descriptor    = target;
    } else if (*role == environmentStreamRole) {
      if (!descriptor)
        return fail("closure environment precedes its descriptor");
      if (static_cast<std::uint64_t>(*value) > SIZE_MAX ||
          static_cast<std::size_t>(*value) != environment.size())
        return fail("closure environment stream order is invalid");
      if (!parsedClosure ||
          environment.size() >= parsedClosure->captureStreamCount)
        return fail("closure environment has too many streams");
      if (!addWithin(environmentRecords, 1,
                     closureLimits_.maxEnvironmentRecords))
        return fail("closure environment exceeds its record limit",
                    limit_key::kClosureMaxEnvironmentRecords);
      environment.emplace_back();
      currentStream = environment.size() - 1;
    } else if (*role == environmentMemberRole) {
      if (!currentStream)
        return fail("closure environment member has no stream");
      const CellRef target = *named;
      if (!arena.contains(target))
        return fail("closure environment refers to a missing cell");
      if (!addWithin(environmentRecords, 1,
                     closureLimits_.maxEnvironmentRecords) ||
          !addWithin(environmentRefs, 1, closureLimits_.maxCapturedRefs))
        return fail("closure environment exceeds its reference limit",
                    limit_key::kClosureMaxCapturedRefs);
      if (!currentStream ||
          environment[*currentStream].size() >= closureLimits_.maxCapturedRefs)
        return fail("closure environment exceeds its reference limit",
                    limit_key::kClosureMaxCapturedRefs);
      environment[*currentStream].push_back(target);
    } else {
      return fail("closure value contains an unknown record role");
    }
    const auto next =
        boundedMetadataLink(arena, *record, core_.dims().step, DimVector::POS,
                            closureLimits_.maxMetadataRelations);
    if (!next) return fail(next.error().message, next.error().limitKey);
    record = *next;
  }
  if (!descriptor) return fail("closure value has no descriptor reference");
  if (!parsedClosure)
    return fail("closure value descriptor could not be parsed");
  if (environment.size() != parsedClosure->captureStreamCount)
    return fail("closure environment stream arity is invalid");
  ClosureValue result{.descriptor = descriptor,
                      .captures   = std::move(environment)};
  return result;
} catch (const std::exception &error) {
  return std::unexpected(closureError(error.what(), zigzag::limitKeyOf(error)));
}

namespace {

/// One closure record read without charging work: its role text and what it
/// holds, a cell it names (a reference record) or an integer (a count).
struct UnchargedRecord {
  std::string role;
  std::uint64_t value{};
  std::optional<CellRef> named;
};

/// The text of @p cell if it fits @p byteLimit, read without consumeWork().
std::optional<std::string> unchargedText(const ArenaManifold &arena,
                                         const CellRef cell,
                                         const std::size_t byteLimit) {
  if (!arena.contains(cell)) return std::nullopt;
  std::size_t bytes = 0;
  for (const auto &span : arena.contentOf(cell)) {
    if (span.length > byteLimit - std::min(bytes, byteLimit))
      return std::nullopt;
    bytes += static_cast<std::size_t>(span.length);
  }
  return arena.textOf(cell);
}

/// The single cell @p cell links to along @p dimension in @p direction.
std::expected<std::optional<CellRef>, ClosureDescriptorError>
unchargedLink(const ArenaManifold &arena, const CellRef cell,
              const DimRef dimension, const DimVector direction,
              const std::size_t relationLimit) {
  const auto links = arena.dimensionsOf(cell);
  if (links.size() > relationLimit)
    return std::unexpected(
        closureError("closure metadata cell exceeds its relation limit",
                     limit_key::kClosureMaxMetadataRelations));
  for (const auto &link : links)
    if (link.dim == dimension) return link.neighbor(direction);
  return std::optional<CellRef>{};
}

/// Visit the integer records chained from @p root (grab, then step).
std::expected<void, ClosureDescriptorError> forEachClosureRecord(
    const VortexCore &core, const CellRef root,
    const LogicalClosureLimits &limits, const std::size_t recordLimit,
    gleditor::cpp26::function_ref<
        std::expected<void, ClosureDescriptorError>(const UnchargedRecord &)>
        visit) {
  const auto &arena = core.arena();
  auto next = unchargedLink(arena, root, core.dims().grab, DimVector::POS,
                            limits.maxMetadataRelations);
  if (!next) return std::unexpected(next.error());
  std::unordered_set<CellRef> visited;
  for (auto record = *next; record;) {
    if (visited.size() >= recordLimit || !visited.insert(*record).second)
      return std::unexpected(
          closureError("closure records exceed their limit or cycle"));
    const auto role = unchargedText(arena, *record, limits.maxMetadataBytes);
    if (!role)
      return std::unexpected(closureError("closure record is malformed"));
    // A record that names a cell is a reference cell; any other is a count.
    if (const auto named = arena.handleTarget(*record)) {
      if (const auto done = visit({.role = *role, .named = named}); !done)
        return done;
    } else {
      if (arena.valueKindOf(*record) != xanadu::ValueKind::Int64)
        return std::unexpected(
            closureError("closure record has an invalid value type"));
      const auto value = arena.asInt64(*record);
      if (!value || *value < 0)
        return std::unexpected(closureError("closure record is malformed"));
      if (const auto done = visit(
              {.role = *role, .value = static_cast<std::uint64_t>(*value)});
          !done)
        return done;
    }
    auto following = unchargedLink(arena, *record, core.dims().step,
                                   DimVector::POS, limits.maxMetadataRelations);
    if (!following) return std::unexpected(following.error());
    record = *following;
  }
  return {};
}

} // namespace

std::expected<std::vector<CellRef>, ClosureDescriptorError>
VortexVM::closureReferences(const CellRef root) const try {
  const auto &arena = core_.arena();
  const auto fail   = [](std::string message,
                       const std::optional<LimitKey> key = std::nullopt)
      -> std::expected<std::vector<CellRef>, ClosureDescriptorError> {
    return std::unexpected(closureError(std::move(message), key));
  };
  const auto claim = core_.dims().runtimeObjectClaim;
  if (!claim || !arena.contains(root) ||
      arena.valueKindOf(root) != xanadu::ValueKind::None)
    return fail("cell is not a Vortex closure value");
  const auto kindCell = arena.linked(root, *claim, DimVector::POS);
  const auto probe =
      unchargedText(arena, root, closureLimits_.maxMetadataBytes);
  const auto tag = kindCell ? unchargedText(arena, *kindCell,
                                            closureLimits_.maxMetadataBytes)
                            : std::nullopt;
  if (!probe || *probe != zigzag::runtimeObjectProbeText || !tag ||
      *tag != closureValueTag)
    return fail("cell is not a Vortex closure value");

  std::vector<CellRef> references;
  std::unordered_set<CellRef> seen;
  const auto add = [&](const std::optional<CellRef> named)
      -> std::expected<CellRef, ClosureDescriptorError> {
    if (!named || !arena.contains(*named))
      return std::unexpected(closureError("closure refers to a missing cell"));
    if (seen.insert(*named).second) references.push_back(*named);
    return *named;
  };
  std::optional<CellRef> descriptor;
  const auto walked = forEachClosureRecord(
      core_, root, closureLimits_, closureLimits_.maxValueRecords,
      [&](const UnchargedRecord &record)
          -> std::expected<void, ClosureDescriptorError> {
        if (record.role == valueDescriptorRole) {
          if (descriptor)
            return std::unexpected(
                closureError("closure value has duplicate descriptors"));
          const auto cell = add(record.named);
          if (!cell) return std::unexpected(cell.error());
          descriptor = *cell;
        } else if (record.role == environmentMemberRole) {
          if (const auto cell = add(record.named); !cell)
            return std::unexpected(cell.error());
        } else if (record.role != environmentStreamRole) {
          return std::unexpected(
              closureError("closure value contains an unknown record role"));
        }
        return {};
      });
  if (!walked) return std::unexpected(walked.error());
  if (!descriptor) return fail("closure value has no descriptor reference");

  // The descriptor's own cell references: its frame descriptor and the two
  // Bool cells it hands back for argument presence.
  const auto descriptorWalk = forEachClosureRecord(
      core_, *descriptor, closureLimits_, closureLimits_.maxDescriptorRecords,
      [&](const UnchargedRecord &record)
          -> std::expected<void, ClosureDescriptorError> {
        if (record.role == frameReferenceRole ||
            record.role == presenceTrueRole ||
            record.role == presenceFalseRole) {
          if (const auto cell = add(record.named); !cell)
            return std::unexpected(cell.error());
        }
        return {};
      });
  if (!descriptorWalk) return std::unexpected(descriptorWalk.error());
  return references;
} catch (const std::exception &error) {
  return std::unexpected(closureError(error.what(), zigzag::limitKeyOf(error)));
}

ExecutionResult VortexVM::executeClosureOpcode(const OpcodeKind kind,
                                               const CellRef opcode,
                                               const CellRef cursor) {
  return executeClosureOpcodeBody(kind, opcode, cursor);
}

ExecutionResult VortexVM::executeClosureOpcodeBody(const OpcodeKind kind,
                                                   const CellRef opcode,
                                                   const CellRef cursor) {
  const auto fail = [opcode](std::string message,
                             const std::optional<LimitKey> key = std::nullopt) {
    return ExecutionResult{.success       = false,
                           .failingClause = opcode,
                           .errorMessage  = std::move(message),
                           .limitKey      = key};
  };
  auto &arena                  = core_.arena();
  const std::size_t inputLimit = kind == OpcodeKind::CreateClosure
                                     ? 1 + closureLimits_.maxCaptureStreams
                                 : kind == OpcodeKind::CheckClosureCall
                                     ? 3 + closureLimits_.maxAppliedStreams
                                 : kind == OpcodeKind::ApplyLens
                                     ? applyLensPutInputs
                                     : 4 + 2 * closureLimits_.maxAppliedStreams;
  const auto rawInputWing =
      closureWing(core_, opcode, DimVector::POS, inputLimit,
                  closureLimits_.maxMetadataRelations);
  if (!rawInputWing)
    return fail(rawInputWing.error().message, rawInputWing.error().limitKey);
  const auto rawOutputWing =
      closureWing(core_, opcode, DimVector::NEG,
                  kind == OpcodeKind::CreateClosure ||
                          kind == OpcodeKind::CheckClosureCall ||
                          kind == OpcodeKind::ApplyLens
                      ? 1
                      : frameLimits_.maxDescriptorRecords,
                  closureLimits_.maxMetadataRelations);
  if (!rawOutputWing)
    return fail(rawOutputWing.error().message, rawOutputWing.error().limitKey);
  const auto &rawInputs = *rawInputWing;
  auto inputs           = rawInputs;
  auto outputs          = *rawOutputWing;
  for (auto &input : inputs) input = runtimeSlot(input);
  for (auto &output : outputs) output = runtimeSlot(output);
  const auto continuation =
      arena.linked(opcode, core_.dims().spin, DimVector::POS);
  if (isMemoized(opcode) ||
      arena.linked(opcode, core_.dims().contract, DimVector::POS) ||
      arena.linked(opcode, core_.dims().contract, DimVector::NEG))
    return fail("closure opcodes do not support conditions or memoization");
  for (const auto slot : rawInputs)
    if (closureOperandHasPipeline(core_, slot))
      return fail("closure opcodes do not support parameter pipelines");
  for (const auto slot : *rawOutputWing)
    if (closureOperandHasPipeline(core_, slot))
      return fail("closure opcodes do not support parameter pipelines");

  if (kind == OpcodeKind::ApplyLens)
    return executeApplyLens(opcode, cursor, inputs, outputs, continuation);

  if (kind == OpcodeKind::CreateClosure) {
    if (!acceptsOperands(OpcodeKind::CreateClosure, inputs.size(),
                         outputs.size()))
      return fail("CreateClosure requires a descriptor, capture sources, and "
                  "one output");
    if (cellReferences_.contains(rawInputs.front()) ||
        !arena.contains(rawInputs.front()))
      return fail("CreateClosure descriptor must be a direct graph reference");
    const auto descriptor = closureDescriptor(rawInputs.front());
    if (!descriptor)
      return fail(descriptor.error().message, descriptor.error().limitKey);
    if (inputs.size() - 1 != descriptor->captureStreamCount)
      return fail("CreateClosure capture arity does not match its descriptor");
    const CellRef output = outputs.front();
    if (!arena.contains(output) || getOpcodeKind(output) ||
        streamSlots_.contains(output) || iteratorSlots_.contains(output) ||
        output == rawInputs.front() ||
        std::ranges::any_of(
            inputs, [output](CellRef input) { return input == output; }))
      return fail("CreateClosure output must be a distinct scalar caller slot");

    std::array<std::size_t, closureStreamCapacity> captureCounts{};
    std::size_t captureCountIndex = 0;
    std::size_t capturedCount     = 0;
    for (std::size_t index = 1; index < inputs.size(); ++index) {
      const CellRef source = inputs[index];
      if (iteratorSlots_.contains(source))
        return fail("CreateClosure iterator captures are unsupported");
      std::size_t sourceCount = 0;
      forEachResultCell(source, [&](const CellRef cell) {
        arena.consumeWork();
        if (!arena.contains(cell) ||
            !addWithin(sourceCount, 1, closureLimits_.maxCapturedRefs) ||
            !addWithin(capturedCount, 1, closureLimits_.maxCapturedRefs))
          throw zigzag::LimitExceeded(
              "closure captured-reference limit exceeded",
              limit_key::kClosureMaxCapturedRefs);
      });
      captureCounts[captureCountIndex++] = sourceCount;
    }
    std::vector<std::vector<CellRef>> captures;
    captures.reserve(descriptor->captureStreamCount);
    for (std::size_t index = 1; index < inputs.size(); ++index) {
      auto &capture = captures.emplace_back();
      capture.reserve(captureCounts[index - 1]);
      forEachResultCell(inputs[index], [&](const CellRef cell) {
        arena.consumeWork();
        capture.push_back(cell);
      });
    }
    // The opcode writes its output slots' references and the cursor's program
    // counter, so those entries are journalled; copying both tables made every
    // closure creation cost everything earlier runs had left in them (card
    // VM-FRAME). Closing the cursor (no continuation) also erases the entries
    // of its guards and frames, which only a whole-table copy can undo.
    MapUndo<CellReferenceMap> references(cellReferences_, frameProbe_);
    MapUndo<std::unordered_map<CellRef, std::optional<CellRef>>>
        programCounters(cursorPC_, frameProbe_);
    std::optional<CellReferenceMap> closingReferences;
    if (!continuation) {
      closingReferences = cellReferences_;
      frameProbe_.entries += cellReferences_.size();
    }
    for (const CellRef slot : outputs) references.touch(slot);
    programCounters.touch(cursor);
    const auto priorValuesCreated           = closureValuesCreated_;
    const auto priorEnvironmentCellsCreated = closureEnvironmentCellsCreated_;
    try {
      zigzag::ArenaSavepoint savepoint(arena);
      const auto value = makeClosureValue(rawInputs.front(), captures);
      if (!value) {
        auto refused     = fail(value.error().message, value.error().limitKey);
        refused.fault    = value.error().fault;
        refused.limitKey = value.error().limitKey;
        return refused;
      }
      // A reference, not the number: a copy of the slot's value takes the
      // reference, which a release re-numbers and a copy-out re-points
      // (REUSEWITNESS, arena-moves section 15).
      writeCellReferences(outputs, {CellValue{CellReference{*value}}});
      setCursorOpcode(cursor, continuation);
      savepoint.commit();
      return {};
    } catch (const std::exception &error) {
      references.rollback();
      programCounters.rollback();
      if (closingReferences) cellReferences_.swap(*closingReferences);
      closureValuesCreated_           = priorValuesCreated;
      closureEnvironmentCellsCreated_ = priorEnvironmentCellsCreated;
      return fail(error.what()).causedBy(error);
    }
  }

  if (kind == OpcodeKind::CheckClosureCall) {
    if (!acceptsOperands(OpcodeKind::CheckClosureCall, inputs.size(),
                         outputs.size()))
      return fail(
          "CheckClosureCall requires callee, mode, count and one output");
    const CellRef calleeSlot = inputs[0];
    const CellRef modeSlot   = inputs[1];
    const CellRef countSlot  = inputs[2];
    const CellRef output     = outputs.front();
    if (!arena.contains(output) || getOpcodeKind(output) ||
        streamSlots_.contains(output) || iteratorSlots_.contains(output) ||
        isGroupsPort(output) ||
        std::ranges::find(inputs, output) != inputs.end() ||
        streamSlots_.contains(modeSlot) || iteratorSlots_.contains(modeSlot) ||
        isGroupsPort(modeSlot) || streamSlots_.contains(countSlot) ||
        iteratorSlots_.contains(countSlot) || isGroupsPort(countSlot))
      return fail(
          "CheckClosureCall requires scalar operands and a distinct output");
    const auto rawMode  = arena.asInt64(modeSlot);
    const auto rawCount = arena.asInt64(countSlot);
    if (!rawMode ||
        (*rawMode != static_cast<std::int64_t>(ClosureCallMode::Explicit) &&
         *rawMode != static_cast<std::int64_t>(ClosureCallMode::Contextual)))
      return fail("CheckClosureCall has an invalid call mode");
    if (!rawCount || *rawCount < 0 ||
        static_cast<std::uint64_t>(*rawCount) >
            closureLimits_.maxAppliedStreams ||
        static_cast<std::uint64_t>(*rawCount) > SIZE_MAX - 3)
      return fail("CheckClosureCall has an invalid explicit argument count");
    const auto rawArgumentCount = static_cast<std::size_t>(*rawCount);
    if (inputs.size() != 3 + rawArgumentCount)
      return fail(
          "CheckClosureCall operand count does not match its actual count");
    const auto mode = static_cast<ClosureCallMode>(*rawMode);
    if (mode == ClosureCallMode::Contextual && *rawCount != 0)
      return fail("Contextual CheckClosureCall cannot have explicit arguments");

    std::optional<CellRef> handle;
    std::size_t handleCount = 0;
    try {
      forEachResultCell(calleeSlot, [&](const CellRef cell) {
        arena.consumeWork();
        if (handleCount != 0)
          throw std::length_error(
              "CheckClosureCall requires exactly one closure handle");
        if (!arena.contains(cell))
          throw std::invalid_argument("CheckClosureCall: " +
                                      *closureStaleReason(core_, cell));
        handle = cell;
        ++handleCount;
      });
    } catch (const std::exception &error) {
      return fail(error.what()).causedBy(error);
    }
    if (!handle)
      return fail("CheckClosureCall requires exactly one closure handle");
    if (const auto stale = closureStaleReason(core_, *handle))
      return fail("CheckClosureCall: " + *stale);
    if (*handle >
        static_cast<CellRef>(std::numeric_limits<std::int64_t>::max()))
      return fail("CheckClosureCall handle reference is not representable");
    const auto value = closureValue(*handle);
    if (!value) return fail(value.error().message, value.error().limitKey);
    if (!value->descriptor)
      return fail("CheckClosureCall closure has no descriptor");
    const auto descriptor = closureDescriptor(*value->descriptor);
    if (!descriptor)
      return fail(descriptor.error().message, descriptor.error().limitKey);
    if (!descriptor->frameDescriptor)
      return fail("CheckClosureCall descriptor has no frame");
    const auto frame = frameDescriptor(*descriptor->frameDescriptor);
    if (!frame) return fail(frame.error().message, frame.error().limitKey);
    const auto names = readClosureActualNames(
        arena, std::span<const CellRef>{inputs}.subspan(3),
        closureLimits_.maxMetadataBytes, closureLimits_.maxMetadataRelations,
        core_.dims().runtimeObjectClaim, streamSlots_, iteratorSlots_,
        [this](const CellRef cell) { return getOpcodeKind(cell); },
        [this](const CellRef cell) { return isGroupsPort(cell); });
    if (!names) return fail(names.error().message, names.error().limitKey);
    const auto mapping = mapClosureActualNames(arena, *descriptor, *names);
    if (!mapping)
      return fail(mapping.error().message, mapping.error().limitKey);
    const std::size_t effectiveArguments =
        mode == ClosureCallMode::Contextual
            ? static_cast<std::size_t>(descriptor->maxFormalCount != 0)
            : rawArgumentCount;
    if (effectiveArguments < descriptor->minFormalCount ||
        (!descriptor->variadicFormalIndex &&
         effectiveArguments > descriptor->maxFormalCount))
      return fail(
          "CheckClosureCall argument count is outside the closure arity");

    std::size_t snapshotRecords = 0;
    if (!addWithin(snapshotRecords, cellReferences_.size(),
                   closureLimits_.maxInvocationRefs) ||
        !addWithin(snapshotRecords, cursorPC_.size(),
                   closureLimits_.maxInvocationRefs))
      return fail("CheckClosureCall snapshot limit exceeded",
                  limit_key::kClosureMaxInvocationRefs);
    for (std::size_t index = 0; index < snapshotRecords; ++index)
      arena.consumeWork();
    // Journalled as in CreateClosure. The metering above still charges the
    // table sizes: that is the opcode's documented budget, not its cost.
    MapUndo<CellReferenceMap> references(cellReferences_, frameProbe_);
    MapUndo<std::unordered_map<CellRef, std::optional<CellRef>>>
        programCounters(cursorPC_, frameProbe_);
    std::optional<CellReferenceMap> closingReferences;
    if (!continuation) {
      closingReferences = cellReferences_;
      frameProbe_.entries += cellReferences_.size();
    }
    for (const CellRef slot : outputs) references.touch(slot);
    programCounters.touch(cursor);
    try {
      zigzag::ArenaSavepoint savepoint(arena);
      writeCellReferences(outputs, {CellValue{CellReference{*handle}}});
      setCursorOpcode(cursor, continuation);
      savepoint.commit();
      return {};
    } catch (const std::exception &error) {
      references.rollback();
      programCounters.rollback();
      if (closingReferences) cellReferences_.swap(*closingReferences);
      return fail(error.what()).causedBy(error);
    }
  }

  const bool tail = kind == OpcodeKind::TailApplyClosure;
  const std::string who{opcodeInfo(kind).identifier};
  // A tail application replaces the active frame, so its results are the
  // replaced frame's: it has no outputs and no successor of its own.
  if (tail) {
    if (continuation)
      return fail(who + " cannot have a successor: it ends its frame");
    if (!outputs.empty())
      return fail(who +
                  " has no outputs: the callee fills the replaced frame's "
                  "result slots");
    const auto target = tailTarget(cursor, who);
    if (!target) return fail(target.error());
    outputs = (*target)->parentResultSlots;
  }
  if (inputs.size() < 4)
    return fail(who + " requires handle, mode, hidden context and count");
  const CellRef modeSlot = inputs[1];
  if (streamSlots_.contains(modeSlot) || iteratorSlots_.contains(modeSlot) ||
      isGroupsPort(modeSlot))
    return fail(who + " mode must be an Int64 cell");
  const auto rawMode = arena.asInt64(modeSlot);
  if (!rawMode ||
      (*rawMode != static_cast<std::int64_t>(ClosureCallMode::Explicit) &&
       *rawMode != static_cast<std::int64_t>(ClosureCallMode::Contextual)))
    return fail(who + " has an invalid call mode");
  const auto mode = static_cast<ClosureCallMode>(*rawMode);
  if (streamSlots_.contains(inputs[3]) || iteratorSlots_.contains(inputs[3]) ||
      isGroupsPort(inputs[3]))
    return fail(who + " count must be an Int64 cell");
  const auto rawCount = arena.asInt64(inputs[3]);
  if (!rawCount || *rawCount < 0 ||
      static_cast<std::uint64_t>(*rawCount) >
          closureLimits_.maxAppliedStreams ||
      static_cast<std::uint64_t>(*rawCount) > (SIZE_MAX - 4) / 2)
    return fail(who + " has an invalid explicit argument count");
  const std::size_t rawArgumentCount = static_cast<std::size_t>(*rawCount);
  if (inputs.size() != 4 + 2 * rawArgumentCount)
    return fail(who + " operand count does not match its actual count");
  if (mode == ClosureCallMode::Contextual && rawArgumentCount != 0)
    return fail("Contextual " + who + " cannot have explicit arguments");

  std::optional<CellRef> handle;
  std::size_t handleCount = 0;
  try {
    forEachResultCell(inputs.front(), [&](const CellRef cell) {
      arena.consumeWork();
      if (handleCount != 0)
        throw std::length_error(
            who + " requires exactly one closure handle; input has "
                  "multiple values");
      if (!arena.contains(cell))
        throw std::invalid_argument(who + ": " +
                                    *closureStaleReason(core_, cell));
      handle = cell;
      ++handleCount;
    });
  } catch (const std::exception &error) {
    return fail(error.what()).causedBy(error);
  }
  if (!handle)
    return fail(who + " requires exactly one closure handle; input is empty");
  std::vector<CellRef> nameSlots;
  std::vector<CellRef> applicationArguments;
  nameSlots.reserve(rawArgumentCount);
  applicationArguments.reserve(rawArgumentCount);
  for (std::size_t index = 0; index < rawArgumentCount; ++index) {
    nameSlots.push_back(inputs[4 + index * 2]);
    applicationArguments.push_back(inputs[5 + index * 2]);
  }
  return applyClosureValue({.who       = who,
                            .handle    = *handle,
                            .mode      = mode,
                            .context   = inputs[2],
                            .arguments = applicationArguments,
                            .nameSlots = &nameSlots,
                            .tail      = tail},
                           outputs, opcode, cursor, continuation);
}

ExecutionResult
VortexVM::applyClosureValue(const ClosureApplication &application,
                            const std::vector<CellRef> &outputs,
                            const CellRef opcode, const CellRef cursor,
                            const std::optional<CellRef> continuation) {
  const std::string who{application.who};
  const auto fail = [opcode](std::string message,
                             const std::optional<LimitKey> key = std::nullopt) {
    return ExecutionResult{.success       = false,
                           .failingClause = opcode,
                           .errorMessage  = std::move(message),
                           .limitKey      = key};
  };
  auto &arena     = core_.arena();
  const auto mode = application.mode;
  // Every apply is here (ApplyClosure, TailApplyClosure, and the callbacks of
  // ApplyLens), so one check refuses a stale closure for all of them before
  // the number is read as a value.
  if (const auto stale = closureStaleReason(core_, application.handle))
    return fail(who + ": " + *stale);
  const auto value = closureValue(application.handle);
  if (!value) return fail(value.error().message, value.error().limitKey);
  if (!value->descriptor) return fail(who + " closure has no descriptor");
  const auto descriptor = closureDescriptor(*value->descriptor);
  if (!descriptor)
    return fail(descriptor.error().message, descriptor.error().limitKey);
  const std::size_t rawArgumentCount = application.arguments.size();
  const auto names =
      application.nameSlots
          ? readClosureActualNames(
                arena, *application.nameSlots, closureLimits_.maxMetadataBytes,
                closureLimits_.maxMetadataRelations,
                core_.dims().runtimeObjectClaim, streamSlots_, iteratorSlots_,
                [this](const CellRef cell) { return getOpcodeKind(cell); },
                [this](const CellRef cell) { return isGroupsPort(cell); })
          : std::expected<std::vector<std::string>, ClosureDescriptorError>{
                std::vector<std::string>(rawArgumentCount)};
  if (!names) return fail(names.error().message, names.error().limitKey);
  auto actualMapping = mapClosureActualNames(arena, *descriptor, *names);
  if (!actualMapping)
    return fail(actualMapping.error().message, actualMapping.error().limitKey);
  const std::size_t effectiveArgumentCount =
      mode == ClosureCallMode::Contextual
          ? static_cast<std::size_t>(descriptor->maxFormalCount != 0)
          : rawArgumentCount;
  if (effectiveArgumentCount < descriptor->minFormalCount ||
      (!descriptor->variadicFormalIndex &&
       effectiveArgumentCount > descriptor->maxFormalCount))
    return fail(who + " argument count is outside the closure arity");
  if (!descriptor->frameDescriptor)
    return fail(who + " descriptor has no frame");
  const auto frame = frameDescriptor(*descriptor->frameDescriptor);
  if (!frame) return fail(frame.error().message, frame.error().limitKey);
  if (outputs.size() != frame->resultPorts.size())
    return fail(who + " output arity does not match frame results");
  if (std::ranges::any_of(outputs, [this](const CellRef output) {
        return isGroupsPort(output);
      }))
    return fail(who + " output cannot target a private Groups port");

  const CellRef contextSlot = application.context;
  if (iteratorSlots_.contains(contextSlot))
    return fail(who + " hidden context iterator is unsupported");
  std::array<std::size_t, closureStreamCapacity> sourceCounts{};
  std::size_t contextCount = 0;
  std::size_t sourceRefs   = 0;
  const auto countStream   = [&](const CellRef source, std::size_t &count) {
    forEachResultCell(source, [&](const CellRef cell) {
      arena.consumeWork();
      if (!arena.contains(cell) ||
          !addWithin(count, 1, closureLimits_.maxInvocationRefs))
        throw zigzag::LimitExceeded(who +
                                          " invocation-reference limit exceeded",
                                      limit_key::kClosureMaxInvocationRefs);
    });
  };
  try {
    countStream(contextSlot, contextCount);
    if (!addWithin(sourceRefs, contextCount, closureLimits_.maxInvocationRefs))
      return fail(who + " invocation-reference limit exceeded",
                  limit_key::kClosureMaxInvocationRefs);
    for (std::size_t index = 0; index < rawArgumentCount; ++index) {
      const CellRef source = application.arguments[index];
      if (iteratorSlots_.contains(source))
        return fail(who + " iterator arguments are unsupported");
      countStream(source, sourceCounts[index]);
      if (!addWithin(sourceRefs, sourceCounts[index],
                     closureLimits_.maxInvocationRefs))
        return fail(who + " invocation-reference limit exceeded",
                    limit_key::kClosureMaxInvocationRefs);
    }
  } catch (const std::exception &error) {
    return fail(error.what()).causedBy(error);
  }
  const bool contextualRest = mode == ClosureCallMode::Contextual &&
                              descriptor->variadicFormalIndex &&
                              *descriptor->variadicFormalIndex == 0;
  const bool contextualFormal = mode == ClosureCallMode::Contextual &&
                                descriptor->maxFormalCount != 0 &&
                                !contextualRest;
  if (contextualRest)
    actualMapping->formalAssigned[0] = true;
  else if (contextualFormal)
    actualMapping->formalAssigned[0] = true;
  std::size_t groupHeaders = actualMapping->restActuals.size();
  if (contextualRest &&
      !addWithin(groupHeaders, 1, closureLimits_.maxInvocationRefs))
    return fail(who + " invocation-reference limit exceeded",
                limit_key::kClosureMaxInvocationRefs);
  if (std::ranges::any_of(descriptor->frameInputs, [](const auto &input) {
        return input.source == ClosureInputSource::AppliedRestGroups;
      })) {
    std::size_t payloadUnits = groupHeaders;
    for (const auto actual : actualMapping->restActuals)
      if (!addWithin(payloadUnits, sourceCounts[actual],
                     frameLimits_.maxRetainedGroupsReferences))
        return fail(who + " retained-Groups reference limit exceeded",
                    limit_key::kFrameMaxRetainedGroups);
    if (contextualRest && !addWithin(payloadUnits, contextCount,
                                     frameLimits_.maxRetainedGroupsReferences))
      return fail(who + " retained-Groups reference limit exceeded",
                  limit_key::kFrameMaxRetainedGroups);
  }
  std::size_t capturedRefs = 0;
  for (const auto &source : value->captures)
    if (!addWithin(capturedRefs, source.size(),
                   closureLimits_.maxInvocationRefs))
      return fail(who + " invocation-reference limit exceeded",
                  limit_key::kClosureMaxInvocationRefs);
  if (!addWithin(sourceRefs, capturedRefs, closureLimits_.maxInvocationRefs))
    return fail(who + " invocation-reference limit exceeded",
                limit_key::kClosureMaxInvocationRefs);

  std::size_t fanoutRefs = 0;
  for (std::size_t index = 0; index < descriptor->frameInputs.size(); ++index) {
    const auto &frameMapping = descriptor->frameInputs[index];
    std::size_t count        = 0;
    switch (frameMapping.source) {
    case ClosureInputSource::Capture:
      count = value->captures.at(frameMapping.index).size();
      break;
    case ClosureInputSource::Applied:
      count = contextualFormal && frameMapping.index == 0 ? contextCount : 0;
      if (mode == ClosureCallMode::Explicit) {
        for (std::size_t actual = 0; actual < rawArgumentCount; ++actual)
          if (actualMapping->actualFormals[actual] == frameMapping.index &&
              !addWithin(count, sourceCounts[actual],
                         closureLimits_.maxInvocationRefs))
            return fail(who + " mapped-reference limit exceeded",
                        limit_key::kClosureMaxInvocationRefs);
      }
      break;
    case ClosureInputSource::Context:
      count = contextCount;
      break;
    case ClosureInputSource::AppliedPresence:
    case ClosureInputSource::Self:
      count = 1;
      break;
    case ClosureInputSource::AppliedRest:
      for (const auto actual : actualMapping->restActuals)
        if (!addWithin(count, sourceCounts[actual],
                       closureLimits_.maxInvocationRefs))
          return fail(who + " mapped-reference limit exceeded",
                      limit_key::kClosureMaxInvocationRefs);
      if (contextualRest &&
          !addWithin(count, contextCount, closureLimits_.maxInvocationRefs))
        return fail(who + " mapped-reference limit exceeded",
                    limit_key::kClosureMaxInvocationRefs);
      break;
    case ClosureInputSource::AppliedRestGroups:
      count = groupHeaders;
      for (const auto actual : actualMapping->restActuals)
        if (!addWithin(count, sourceCounts[actual],
                       closureLimits_.maxInvocationRefs))
          return fail(who + " mapped-reference limit exceeded",
                      limit_key::kClosureMaxInvocationRefs);
      if (contextualRest &&
          !addWithin(count, contextCount, closureLimits_.maxInvocationRefs))
        return fail(who + " mapped-reference limit exceeded",
                    limit_key::kClosureMaxInvocationRefs);
      break;
    }
    if (frame->argumentPorts[index].kind == FramePortKind::Cell && count > 1)
      return fail(who + " cell frame source contains multiple cells");
    if (!addWithin(fanoutRefs, count, closureLimits_.maxInvocationRefs))
      return fail(who + " mapped-reference limit exceeded",
                  limit_key::kClosureMaxInvocationRefs);
  }
  std::size_t retainedAndMappedRefs = sourceRefs;
  if (!addWithin(retainedAndMappedRefs, groupHeaders,
                 closureLimits_.maxInvocationRefs))
    return fail(who + " invocation-reference limit exceeded",
                limit_key::kClosureMaxInvocationRefs);
  if (!addWithin(retainedAndMappedRefs, fanoutRefs,
                 closureLimits_.maxInvocationRefs))
    return fail(who + " aggregate-reference limit exceeded",
                limit_key::kClosureMaxInvocationRefs);
  for (std::size_t index = 0; index < sourceRefs; ++index) arena.consumeWork();
  for (std::size_t index = 0; index < fanoutRefs; ++index) arena.consumeWork();

  std::vector<CellRef> context;
  context.reserve(contextCount);
  forEachResultCell(contextSlot, [&](const CellRef cell) {
    arena.consumeWork();
    context.push_back(cell);
  });
  std::vector<std::vector<CellRef>> applied(descriptor->maxFormalCount);
  std::vector<std::vector<CellRef>> restGroups;
  restGroups.reserve(groupHeaders);
  for (std::size_t index = 0; index < rawArgumentCount; ++index) {
    const auto formal = actualMapping->actualFormals[index];
    if (!formal) restGroups.emplace_back();
    auto &target = formal ? applied.at(*formal) : restGroups.back();
    target.reserve(sourceCounts[index]);
    forEachResultCell(application.arguments[index], [&](const CellRef cell) {
      arena.consumeWork();
      target.push_back(cell);
    });
  }
  if (mode == ClosureCallMode::Contextual && descriptor->maxFormalCount != 0) {
    if (contextualRest)
      restGroups.push_back(context);
    else {
      applied[0] = context;
    }
  }

  std::vector<PreparedFrameArgument> arguments;
  arguments.reserve(descriptor->frameInputs.size());
  for (std::size_t port = 0; port < descriptor->frameInputs.size(); ++port) {
    const auto &source = descriptor->frameInputs[port];
    PreparedFrameArgument argument;
    argument.kind = frame->argumentPorts[port].kind;
    switch (source.source) {
    case ClosureInputSource::Capture:
      argument.cells = value->captures.at(source.index);
      break;
    case ClosureInputSource::Applied:
      argument.cells = applied.at(source.index);
      break;
    case ClosureInputSource::Context:
      argument.cells = context;
      break;
    case ClosureInputSource::AppliedPresence:
      argument.cells = {actualMapping->formalAssigned[source.index]
                            ? *descriptor->presenceTrue
                            : *descriptor->presenceFalse};
      break;
    case ClosureInputSource::Self:
      // The handle this apply came through: the stale check at the top of
      // applyClosureValue has already vouched for it, so a closure never
      // receives a number it was refused for.
      argument.cells = {application.handle};
      break;
    case ClosureInputSource::AppliedRest:
      for (const auto &group : restGroups)
        argument.cells.insert(argument.cells.end(), group.begin(), group.end());
      break;
    case ClosureInputSource::AppliedRestGroups:
      for (const auto &group : restGroups)
        argument.groups.emplace_back(std::span<const CellRef>{group});
      break;
    }
    arguments.push_back(std::move(argument));
  }
  if (application.tail)
    return tailInvokeFramePrepared(
        *descriptor->frameDescriptor, *frame,
        std::span<const PreparedFrameArgument>{arguments}, cursor, opcode, who);
  return invokeFramePrepared(*descriptor->frameDescriptor, *frame,
                             std::span<const PreparedFrameArgument>{arguments},
                             outputs, cursor, continuation, opcode);
}

} // namespace zigzag::vortex
