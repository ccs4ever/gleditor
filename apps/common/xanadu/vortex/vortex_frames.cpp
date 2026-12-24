/**
 * @file vortex_frames.cpp
 * @brief Versioned frame descriptors and cursor-owned activation storage.
 */
#include "common/xanadu/vortex/closure_witness.hpp"
#include "common/xanadu/vortex/table_undo.hpp"
#include "common/xanadu/vortex/vortex_frame_journal.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"

#include <algorithm>
#include <limits>
#include <ranges>
#include <stdexcept>
#include <unordered_set>

#include "common/xanadu/zigzag/arena_savepoint.hpp"

namespace zigzag::vortex {
namespace {

/// A frame descriptor is told from a plain cell by a one-cell closed rank on
/// this dimension, as a shape handle is (d.vortex.shape). Whether it is
/// finished is a second such rank: reserved and finalized are two arrangements
/// of cells, not two spellings of one text. The shape of the records beneath is
/// the ops format's to version, so no version is spelled into either name.
constexpr std::string_view frameMarkerDimension = "d.vortex.frame";
constexpr std::string_view frameSealedDimension = "d.vortex.frame.sealed";
/// A port record's kind, a cell beside its direction: the record's role says
/// argument or result, this edge says Cell, Stream or Groups.
constexpr std::string_view portKindDimension = "d.vortex.port-kind";

constexpr std::string_view entryRole    = "ref.entry";
constexpr std::string_view localRole    = "ref.local";
constexpr std::string_view argumentRole = "ref.argument";
constexpr std::string_view resultRole   = "ref.result";
constexpr std::size_t maxRoleBytes      = 16;

constexpr std::string_view portKindWord(const FramePortKind kind) {
  switch (kind) {
  case FramePortKind::Cell:
    return "cell";
  case FramePortKind::Stream:
    return "stream";
  case FramePortKind::Groups:
    return "groups";
  }
  return {};
}

std::optional<FramePortKind> portKindOf(const std::string_view word) {
  for (const auto kind :
       {FramePortKind::Cell, FramePortKind::Stream, FramePortKind::Groups})
    if (word == portKindWord(kind)) return kind;
  return std::nullopt;
}

/// The retired text tag, kept only so an old descriptor is refused by name.
constexpr std::string_view retiredTagPrefix = "VORTEX_FRAME/";

FrameDescriptorError descriptorError(std::string message) {
  return {.message = std::move(message)};
}

/// Whether @p cell is an instruction, and not a variable whose value is an
/// integer that some opcode has: an instruction sits in a chain or has operands
/// (the rule module_identity.cpp follows).
bool isInstruction(const VortexVM &vm, const CellRef cell) {
  if (!vm.getOpcodeKind(cell)) return false;
  const auto &arena = vm.core().arena();
  const auto &dims  = vm.core().dims();
  return vm.hasOpcodeKind(cell) ||
         arena.linked(cell, dims.spin, DimVector::POS) ||
         arena.linked(cell, dims.spin, DimVector::NEG) ||
         arena.linked(cell, dims.grab, DimVector::POS);
}

bool validPortKind(const FramePortKind kind) {
  return kind == FramePortKind::Cell || kind == FramePortKind::Stream ||
         kind == FramePortKind::Groups;
}

std::expected<void, FrameDescriptorError>
validateFrameSpec(const VortexVM &vm, const FrameDescriptorSpec &spec) {
  const auto &arena = vm.core().arena();
  const auto fail =
      [](std::string message) -> std::expected<void, FrameDescriptorError> {
    return std::unexpected(descriptorError(std::move(message)));
  };
  if (!spec.entry || !arena.contains(*spec.entry) ||
      !vm.getOpcodeKind(*spec.entry))
    return fail("frame descriptor entry is not a valid opcode");
  const auto limits = vm.frameLimits();
  if (spec.locals.size() > limits.maxLocalsPerFrame)
    return fail("frame descriptor exceeds the local-slot limit");
  if (limits.maxDescriptorRecords == 0 ||
      spec.locals.size() > limits.maxDescriptorRecords - 1 ||
      spec.argumentPorts.size() >
          limits.maxDescriptorRecords - 1 - spec.locals.size() ||
      spec.resultPorts.size() > limits.maxDescriptorRecords - 1 -
                                    spec.locals.size() -
                                    spec.argumentPorts.size())
    return fail("frame descriptor exceeds the descriptor-record limit");

  std::unordered_set<CellRef> locals;
  locals.reserve(spec.locals.size());
  for (const auto local : spec.locals) {
    if (local == noCell || !arena.contains(local) ||
        !locals.insert(local).second || isInstruction(vm, local))
      return fail("frame descriptor locals must be unique non-opcode cells");
  }
  const auto validPorts = [&locals](const std::vector<FramePort> &ports) {
    std::unordered_set<CellRef> seen;
    for (const auto &port : ports)
      if (!validPortKind(port.kind) || !locals.contains(port.slot) ||
          !seen.insert(port.slot).second)
        return false;
    return true;
  };
  if (!validPorts(spec.argumentPorts))
    return fail("frame argument ports must uniquely name local slots");
  if (!validPorts(spec.resultPorts))
    return fail("frame result ports must uniquely name local slots");
  for (const auto &argument : spec.argumentPorts)
    if (argument.kind == FramePortKind::Groups &&
        std::ranges::any_of(spec.resultPorts,
                            [&argument](const FramePort &port) {
                              return port.slot == argument.slot;
                            }))
      return fail("Groups argument slots cannot also be frame result ports");
  if (std::ranges::any_of(spec.resultPorts, [](const FramePort &port) {
        return port.kind == FramePortKind::Groups;
      }))
    return fail("frame result ports cannot use the private Groups kind");
  return {};
}

void appendDescriptorRecords(VortexCore &core, const CellRef descriptor,
                             const FrameDescriptorSpec &spec) {
  auto &arena          = core.arena();
  CellRef tail         = descriptor;
  bool first           = true;
  const auto kindDim   = core.findOrMintDimension(portKindDimension);
  const auto addRecord = [&](const std::string_view role, const CellRef target,
                             const std::optional<FramePortKind> kind) {
    const CellRef record = arena.makeCell(role);
    // The record is a reference cell, so the arena relocates it by what it
    // names.
    zigzag::expectWritten(
        arena.setValueBits(record, xanadu::ValueKind::OpHandle,
                           static_cast<std::uint64_t>(target)));
    zigzag::expectWritten(
        arena.link(tail, first ? core.dims().grab : core.dims().step,
                   DimVector::POS, record));
    if (kind)
      zigzag::expectWritten(
          arena.link(record, kindDim, false,
                     arena.makeCell(std::string{portKindWord(*kind)})));
    first = false;
    tail  = record;
  };
  addRecord(entryRole, *spec.entry, std::nullopt);
  for (const auto local : spec.locals)
    addRecord(localRole, local, std::nullopt);
  for (const auto &port : spec.argumentPorts)
    addRecord(argumentRole, port.slot, port.kind);
  for (const auto &port : spec.resultPorts)
    addRecord(resultRole, port.slot, port.kind);
}

/// A program reloaded over a base manifold has no reader for the d.dims rank's
/// text, so the arena's own name table answers where the rank cannot.
std::optional<DimRef> namedDimension(const VortexCore &core,
                                     const std::string_view name) {
  return core.findDimension(name).or_else(
      [&] { return core.arena().dimensionNamed(name); });
}

/// Marks @p cell as the frame descriptor it is, or as finished.
void linkSelf(VortexCore &core, const CellRef cell,
              const std::string_view dimension) {
  zigzag::expectWritten(core.arena().link(
      cell, core.findOrMintDimension(dimension), DimVector::POS, cell));
}

bool linksSelf(const VortexCore &core, const CellRef cell,
               const std::string_view dimension) {
  const auto dim = namedDimension(core, dimension);
  return dim && core.arena().linked(cell, *dim, DimVector::POS) == cell;
}

std::optional<std::string> boundedCellText(const zigzag::ArenaManifold &arena,
                                           const CellRef cell,
                                           const std::size_t limit) {
  std::size_t bytes = 0;
  const auto spans  = arena.contentOf(cell);
  if (spans.size() > limit) return std::nullopt;
  for (const auto &span : spans) {
    arena.consumeWork();
    if (span.length > limit - bytes) return std::nullopt;
    bytes += static_cast<std::size_t>(span.length);
    for (std::uint64_t index = 0; index < span.length; ++index)
      arena.consumeWork();
  }
  return arena.textOf(cell);
}

} // namespace

void ensureFrameDimensions(VortexCore &core) {
  for (const auto name :
       {frameMarkerDimension, frameSealedDimension, portKindDimension})
    (void)core.findOrMintDimension(name);
}

VortexVM *VortexVM::setFrameLimits(const FrameLimits limits) {
  frameLimits_ = limits;
  retainedGroupsAccounting_->maximum.store(limits.maxRetainedGroupsReferences,
                                           std::memory_order_relaxed);
  return this;
}

std::size_t VortexVM::retainedGroupsReferences() const noexcept {
  return retainedGroupsAccounting_->retained.load(std::memory_order_relaxed);
}

std::expected<CellRef, FrameDescriptorError>
VortexVM::makeFrameDescriptor(const FrameDescriptorSpec &spec) {
  auto &arena = core_.arena();
  const auto fail =
      [](std::string message) -> std::expected<CellRef, FrameDescriptorError> {
    return std::unexpected(descriptorError(std::move(message)));
  };
  if (const auto valid = validateFrameSpec(*this, spec); !valid)
    return fail(valid.error().message);

  try {
    zigzag::ArenaSavepoint savepoint(core_.arena());
    const CellRef descriptor = arena.makeCell();
    linkSelf(core_, descriptor, frameMarkerDimension);
    appendDescriptorRecords(core_, descriptor, spec);
    linkSelf(core_, descriptor, frameSealedDimension);
    savepoint.commit();
    return descriptor;
  } catch (const std::exception &error) {
    // A spent budget is no descriptor fault; let it reach the typed channel.
    if (faultOf(error)) throw;
    return fail(error.what());
  }
}

std::expected<CellRef, FrameDescriptorError>
VortexVM::reserveFrameDescriptor() {
  try {
    zigzag::ArenaSavepoint savepoint(core_.arena());
    const CellRef descriptor = core_.arena().makeCell();
    linkSelf(core_, descriptor, frameMarkerDimension);
    savepoint.commit();
    return descriptor;
  } catch (const std::exception &error) {
    return std::unexpected(descriptorError(error.what()));
  }
}

std::expected<VortexVM *, FrameDescriptorError>
VortexVM::finalizeFrameDescriptor(const CellRef reserved,
                                  const FrameDescriptorSpec &spec) {
  auto &arena     = core_.arena();
  const auto fail = [](std::string message)
      -> std::expected<VortexVM *, FrameDescriptorError> {
    return std::unexpected(descriptorError(std::move(message)));
  };
  if (!arena.contains(reserved))
    return fail("frame descriptor root is not reserved or was finalized");
  if (!linksSelf(core_, reserved, frameMarkerDimension) ||
      linksSelf(core_, reserved, frameSealedDimension) ||
      arena.linked(reserved, core_.dims().grab, DimVector::POS))
    return fail("frame descriptor root is not reserved or was finalized");
  if (const auto valid = validateFrameSpec(*this, spec); !valid)
    return fail(valid.error().message);
  if (std::ranges::find(spec.locals, reserved) != spec.locals.end())
    return fail("frame descriptor cannot list its own root as a local");
  try {
    zigzag::ArenaSavepoint savepoint(arena);
    appendDescriptorRecords(core_, reserved, spec);
    linkSelf(core_, reserved, frameSealedDimension);
    savepoint.commit();
    return this;
  } catch (const std::exception &error) {
    // A spent budget is no descriptor fault; let it reach the typed channel.
    if (faultOf(error)) throw;
    return fail(error.what());
  }
}

std::expected<FrameDescriptor, FrameDescriptorError>
VortexVM::frameDescriptor(const CellRef descriptor) const {
  const auto &arena = core_.arena();
  const auto fail   = [](std::string message)
      -> std::expected<FrameDescriptor, FrameDescriptorError> {
    return std::unexpected(descriptorError(std::move(message)));
  };
  if (!arena.contains(descriptor))
    return fail("invalid Vortex frame descriptor header or version");
  if (!linksSelf(core_, descriptor, frameMarkerDimension)) {
    if (const auto old =
            boundedCellText(arena, descriptor, retiredTagPrefix.size() + 16);
        old && old->starts_with(retiredTagPrefix))
      return fail("invalid Vortex frame descriptor header or version: " +
                  old->substr(0, old->find('\n')) +
                  " is the retired text-tagged form");
    return fail("invalid Vortex frame descriptor header or version");
  }
  if (!linksSelf(core_, descriptor, frameSealedDimension))
    return fail("Vortex frame descriptor is reserved and not finalized");
  const auto kindDim = namedDimension(core_, portKindDimension);

  FrameDescriptor result;
  std::unordered_set<CellRef> records;
  std::unordered_set<CellRef> locals;
  std::unordered_set<CellRef> argumentSlots;
  std::unordered_set<CellRef> resultSlots;
  bool foundEntry = false;
  auto record     = arena.linked(descriptor, core_.dims().grab, DimVector::POS);
  while (record) {
    arena.consumeWork();
    if (records.size() >= frameLimits_.maxDescriptorRecords)
      return fail("frame descriptor exceeds the descriptor-record limit");
    if (!records.insert(*record).second)
      return fail("frame descriptor contains a record cycle");
    if (!arena.contains(*record))
      return fail("frame descriptor refers to a missing record");
    const auto named = arena.handleTarget(*record);
    if (!named || !arena.contains(*named))
      return fail("frame descriptor record has no valid target");
    const CellRef target = *named;
    const auto label     = boundedCellText(arena, *record, maxRoleBytes);
    if (!label)
      return fail("frame descriptor record label exceeds its byte limit");
    const auto &role    = *label;
    const auto portKind = [&]() -> std::optional<FramePortKind> {
      if (!kindDim) return std::nullopt;
      const auto kindCell = arena.linked(*record, *kindDim, DimVector::POS);
      if (!kindCell) return std::nullopt;
      const auto word = boundedCellText(arena, *kindCell, maxRoleBytes);
      return word ? portKindOf(*word) : std::nullopt;
    };
    if (role == entryRole) {
      if (foundEntry || !getOpcodeKind(target))
        return fail("frame descriptor entry record is invalid");
      result.entry = target;
      foundEntry   = true;
    } else if (role == localRole) {
      if (!locals.insert(target).second || isInstruction(*this, target))
        return fail("frame descriptor local record is invalid or duplicated");
      result.locals.push_back(target);
    } else if (role == argumentRole) {
      const auto kind = portKind();
      if (!kind) return fail("frame descriptor port has no valid kind");
      if (!argumentSlots.insert(target).second)
        return fail("frame descriptor argument slot is duplicated");
      result.argumentPorts.emplace_back(target, *kind);
    } else if (role == resultRole) {
      const auto kind = portKind();
      if (!kind) return fail("frame descriptor port has no valid kind");
      if (*kind == FramePortKind::Groups)
        return fail("frame result ports cannot use the private Groups kind");
      if (!resultSlots.insert(target).second)
        return fail("frame descriptor result slot is duplicated");
      result.resultPorts.emplace_back(target, *kind);
    } else {
      return fail("frame descriptor contains an unknown record role");
    }
    record = arena.linked(*record, core_.dims().step, DimVector::POS);
  }
  if (!foundEntry) return fail("frame descriptor has no entry record");
  if (result.locals.size() > frameLimits_.maxLocalsPerFrame)
    return fail("frame descriptor exceeds the local-slot limit");
  const auto portLocals = [&locals](const std::vector<FramePort> &ports) {
    return std::ranges::all_of(ports, [&locals](const FramePort &port) {
      return locals.contains(port.slot);
    });
  };
  if (!portLocals(result.argumentPorts) || !portLocals(result.resultPorts))
    return fail("frame descriptor port does not refer to a local slot");
  for (const auto &argument : result.argumentPorts)
    if (argument.kind == FramePortKind::Groups &&
        std::ranges::any_of(result.resultPorts,
                            [&argument](const FramePort &port) {
                              return port.slot == argument.slot;
                            }))
      return fail("Groups argument slots cannot also be frame result ports");
  return result;
}

std::size_t VortexVM::activationDepth(const CellRef cursor) const noexcept {
  const auto found = activationFrames_.find(cursor);
  return found == activationFrames_.end() ? 0 : found->second.size();
}

bool VortexVM::hasActiveFrames() const noexcept {
  return std::ranges::any_of(activationFrames_, [](const auto &entry) {
    return !entry.second.empty();
  });
}

bool VortexVM::hasLiveGroupsState() const noexcept {
  return std::ranges::any_of(
             groupOwners_,
             [](const auto &entry) { return !entry.second.expired(); }) ||
         std::ranges::any_of(groupIterators_, [](const auto &entry) {
           return entry.second && !entry.second->owner.expired() &&
                  !entry.second->payload.expired();
         });
}

std::optional<CellRef> VortexVM::resultCell(const CellRef cursor,
                                            const CellRef slot) const {
  const auto found = activationFrames_.find(cursor);
  if (found != activationFrames_.end()) {
    for (auto frame = found->second.rbegin(); frame != found->second.rend();
         ++frame) {
      const auto backing = (*frame)->localBacking.find(slot);
      if (backing != (*frame)->localBacking.end())
        return resultCell(backing->second);
    }
  }
  return resultCell(slot);
}

std::vector<CellRef> VortexVM::resultCells(const CellRef cursor,
                                           const CellRef slot) const {
  const auto found = activationFrames_.find(cursor);
  if (found != activationFrames_.end()) {
    for (auto frame = found->second.rbegin(); frame != found->second.rend();
         ++frame) {
      const auto backing = (*frame)->localBacking.find(slot);
      if (backing != (*frame)->localBacking.end())
        return resultCells(backing->second);
    }
  }
  return resultCells(slot);
}

CellRef VortexVM::runtimeSlot(const CellRef slot) const {
  if (!activeCursor_) return slot;
  const auto frames = activationFrames_.find(*activeCursor_);
  if (frames == activationFrames_.end() || frames->second.empty()) return slot;
  const auto found = frames->second.back()->localBacking.find(slot);
  return found == frames->second.back()->localBacking.end() ? slot
                                                            : found->second;
}

std::optional<CellValue> VortexVM::renderFrameCell(const CellRef cell) const {
  const CellRef slot = runtimeSlot(cell);
  if (slot == cell) return core_.render(cell);
  const auto held = resultCell(slot);
  return held ? core_.render(*held) : std::nullopt;
}

bool VortexVM::isGroupsPort(const CellRef slot) const {
  if (groupOwners_.contains(slot)) return true;
  const auto master = core_.arena().cloneMaster(slot, core_.dims().clone);
  return master && groupOwners_.contains(*master);
}

std::vector<CellRef> VortexVM::inputsOf(const CellRef opcode) const {
  auto slots = core_.inputsOf(opcode);
  for (auto &slot : slots) slot = runtimeSlot(slot);
  return slots;
}

std::vector<CellRef> VortexVM::outputsOf(const CellRef opcode) const {
  auto slots = core_.outputsOf(opcode);
  for (auto &slot : slots) slot = runtimeSlot(slot);
  return slots;
}

ExecutionResult VortexVM::invokeFramePrepared(
    const CellRef descriptorCell,
    const std::span<const PreparedFrameArgument> arguments,
    const std::span<const CellRef> resultSlots, const CellRef cursor,
    const std::optional<CellRef> continuation,
    const std::optional<CellRef> failureOp) {
  const auto parsed = frameDescriptor(descriptorCell);
  if (!parsed)
    return ExecutionResult{.success       = false,
                           .failingClause = failureOp,
                           .errorMessage  = parsed.error().message};
  return invokeFramePrepared(descriptorCell, *parsed, arguments, resultSlots,
                             cursor, continuation, failureOp);
}

ExecutionResult VortexVM::invokeFramePrepared(
    const CellRef descriptorCell, const FrameDescriptor &descriptor,
    const std::span<const PreparedFrameArgument> arguments,
    const std::span<const CellRef> resultSlots, const CellRef cursor,
    const std::optional<CellRef> continuation,
    const std::optional<CellRef> failureOp,
    const std::span<const FramePortKind> expectedKinds) {
  const auto fail = [failureOp](std::string message) {
    return ExecutionResult{.success       = false,
                           .failingClause = failureOp,
                           .errorMessage  = std::move(message)};
  };
  auto &arena         = core_.arena();
  const auto framesIt = activationFrames_.find(cursor);
  const std::size_t depth =
      framesIt == activationFrames_.end() ? 0 : framesIt->second.size();
  if (depth >= frameLimits_.maxDepth)
    return fail("activation frame depth limit exceeded")
        .spentBudget(BudgetDimension::Depth);
  if (frameBackingCellsAllocated_ > frameLimits_.maxBackingCells ||
      descriptor.locals.size() >
          frameLimits_.maxBackingCells - frameBackingCellsAllocated_)
    return fail("activation frame backing-cell limit exceeded");
  if (arguments.size() != descriptor.argumentPorts.size() ||
      resultSlots.size() != descriptor.resultPorts.size())
    return fail("InvokeFrame port arity does not match its descriptor");
  std::unordered_set<CellRef> uniqueDestinations;
  for (const auto slot : resultSlots)
    if (!arena.contains(slot) || isGroupsPort(slot) || getOpcodeKind(slot) ||
        !uniqueDestinations.insert(slot).second || slot == descriptorCell)
      return fail("InvokeFrame result destinations must be caller slots");
  for (const auto local : descriptor.locals)
    if (core_.hasPipeline(local))
      return fail("frame descriptor locals cannot have pipelines");
  if (depth > 0 && !continuation)
    return fail("nested InvokeFrame requires a caller continuation");
  if (nextActivationId_ == std::numeric_limits<std::uint64_t>::max())
    return fail("activation identity limit exceeded");
  std::size_t retainedUnits = 0;
  for (std::size_t index = 0; index < arguments.size(); ++index) {
    const auto &argument = arguments[index];
    if (argument.kind != descriptor.argumentPorts[index].kind)
      return fail("prepared frame argument kind does not match its port");
    if (argument.kind == FramePortKind::Cell && argument.cells.size() > 1)
      return fail("InvokeFrame cell argument resolved to multiple cells");
    if (argument.kind != FramePortKind::Groups && !argument.groups.empty())
      return fail("non-Groups frame argument contains group data");
    if (argument.kind == FramePortKind::Groups && !argument.cells.empty())
      return fail("Groups frame argument contains ordinary cells");
    if (argument.kind != FramePortKind::Groups) continue;
    for (const auto group : argument.groups) {
      if (retainedUnits == std::numeric_limits<std::size_t>::max())
        return fail("retained Groups reference budget arithmetic overflow");
      ++retainedUnits;
      if (group.size() >
          std::numeric_limits<std::size_t>::max() - retainedUnits)
        return fail("retained Groups reference budget arithmetic overflow");
      retainedUnits += group.size();
      for (const CellRef cell : group)
        if (!arena.contains(cell) || isGroupsPort(cell))
          return fail("Groups argument contains a missing or private cell");
    }
  }
  const auto retained =
      retainedGroupsAccounting_->retained.load(std::memory_order_relaxed);
  const auto retainedMaximum =
      retainedGroupsAccounting_->maximum.load(std::memory_order_relaxed);
  if (retained > retainedMaximum || retainedUnits > retainedMaximum - retained)
    return fail("retained Groups reference budget exceeded").spentBudget();
  const auto guards = guardStacks_.find(cursor);
  const std::size_t guardBaseline =
      guards == guardStacks_.end() || !guards->second ? 0
                                                      : guards->second->size();
  if (!continuation && guardBaseline != 0)
    return fail("InvokeFrame requires a continuation for active caller guards");
  if (!continuation) {
    const auto scopes = guardScopes_.find(cursor);
    if ((scopes != guardScopes_.end() && scopes->second &&
         !scopes->second->empty()) ||
        mutationGroupActive(cursor))
      return fail(
          "InvokeFrame requires a continuation for caller scopes/groups");
  }
  ActivationFrame frame(descriptorCell, nextActivationId_, guardBaseline);
  frame.returnOpcode = continuation;
  frame.parentResultSlots.assign(resultSlots.begin(), resultSlots.end());
  frame.resultPorts = descriptor.resultPorts;
  frame.expectedKinds.assign(expectedKinds.begin(), expectedKinds.end());
  // Rollback design (card VM-FRAME). A call changes: the backing cells of its
  // locals (fresh cells, but a stale key from a released arena may name one, so
  // the prior entry is still recorded), the argument slots among them, the
  // calling cursor's frame stack and program counter, and, when a stream or
  // Groups port is involved, the stream-cursor owner. Everything else in the
  // VM tables belongs to other cells and cannot be affected, so those entries
  // are logged and restored on failure instead of copying each table.
  // The one exception is requireStreamCursor handing the stream-cursor role
  // over, which clears four whole tables; only then are they copied.
  bool committed = false;
  MapUndo<CellReferenceMap> references(cellReferences_, frameProbe_);
  MapUndo<StreamMap> streams(streams_, frameProbe_);
  MapUndo<GroupOwnerMap> groupOwners(groupOwners_, frameProbe_);
  SetUndo streamSlots(streamSlots_, frameProbe_);
  MapUndo<std::unordered_map<CellRef, std::optional<CellRef>>> programCounters(
      cursorPC_, frameProbe_);
  const auto previousStreamCursor = streamCursor_;
  const std::size_t previousDepth = depth;
  bool pushedFrame                = false;
  std::optional<StreamOwnership> ownership;
  const auto rollBack = [&] {
    references.rollback();
    streams.rollback();
    groupOwners.rollback();
    streamSlots.rollback();
    programCounters.rollback();
    if (pushedFrame) {
      auto &stack = activationFrames_.at(cursor);
      stack.pop_back();
      if (previousDepth == 0) activationFrames_.erase(cursor);
    }
    if (ownership) swapStreamOwnership(*ownership);
    streamCursor_ = previousStreamCursor;
  };
  if (std::ranges::any_of(descriptor.argumentPorts,
                          [](const FramePort &port) {
                            return port.kind != FramePortKind::Cell;
                          }) ||
      std::ranges::any_of(descriptor.resultPorts,
                          [](const FramePort &port) {
                            return port.kind == FramePortKind::Stream;
                          }) ||
      std::ranges::any_of(expectedKinds, [](const FramePortKind kind) {
        return kind == FramePortKind::Stream;
      })) {
    if (streamCursor_ && *streamCursor_ != cursor)
      ownership = copyStreamOwnership();
    try {
      requireStreamCursor(cursor);
    } catch (const std::exception &error) {
      return fail(error.what()).causedBy(error);
    }
  }
  zigzag::Mark mark;
  try {
    frameProbe_.hit(); // after the stream-cursor handover, before any change
    mark = arena.mark();
  } catch (const std::exception &error) {
    rollBack();
    return fail(error.what()).causedBy(error);
  }
  try {
    frame.localBacking.reserve(descriptor.locals.size());
    for (const auto logical : descriptor.locals) {
      arena.consumeWork();
      const CellRef backing = arena.makeCell();
      frameProbe_.hit();
      frame.localBacking.emplace(logical, backing);
      references.set(backing, std::nullopt);
    }
    for (std::size_t index = 0; index < descriptor.argumentPorts.size();
         ++index) {
      const CellRef target =
          frame.localBacking.at(descriptor.argumentPorts[index].slot);
      const auto &argument = arguments[index];
      if (argument.kind == FramePortKind::Groups) {
        std::size_t portUnits = 0;
        for (const auto group : argument.groups) {
          ++portUnits;
          portUnits += group.size();
          for (const CellRef cell : group) {
            arena.consumeWork();
            if (!arena.contains(cell))
              throw std::runtime_error(
                  "InvokeFrame Groups argument contains a missing cell");
          }
        }
        auto lease     = portUnits == 0
                             ? std::shared_ptr<const RetainedGroupsLease>{}
                             : std::make_shared<const RetainedGroupsLease>(
                               retainedGroupsAccounting_, portUnits);
        auto payload   = std::make_shared<RetainedGroupsPayload>();
        payload->lease = std::move(lease);
        payload->groups.reserve(argument.groups.size());
        for (const auto group : argument.groups)
          payload->groups.emplace_back(group.begin(), group.end());
        frame.groupsByBacking.emplace(target, std::move(payload));
        continue;
      }
      auto values = std::make_shared<std::vector<CellRef>>();
      values->reserve(argument.cells.size());
      for (const CellRef cell : argument.cells) {
        arena.consumeWork();
        if (!arena.contains(cell))
          throw std::runtime_error(
              "InvokeFrame argument contains a missing cell");
        values->push_back(cell);
      }
      if (descriptor.argumentPorts[index].kind == FramePortKind::Stream) {
        streams.set(target, std::move(values));
        streamSlots.insert(target);
      } else {
        if (values->size() > 1)
          throw std::runtime_error(
              "InvokeFrame cell argument resolved to multiple cells");
        references.set(target, values->empty()
                                   ? std::nullopt
                                   : std::optional{values->front()});
      }
    }
    auto frameOwner = std::make_shared<const ActivationFrame>(std::move(frame));
    for (const auto &[backing, payload] : frameOwner->groupsByBacking) {
      (void)payload;
      groupOwners.set(backing, frameOwner);
    }
    activationFrames_[cursor].push_back(std::move(frameOwner));
    // Nothing that can throw may sit between the push_back above and this
    // flag, or rollBack() would not know to pop the frame.
    pushedFrame = true;
    frameProbe_.hit();
    programCounters.touch(cursor);
    setCursorOpcode(cursor, descriptor.entry.value());
    frameProbe_.hit();
    zigzag::expectMarkOrder(arena.discard(mark));
    frameBackingCellsAllocated_ += descriptor.locals.size();
    ++nextActivationId_;
    committed = true;
    return {};
  } catch (const std::exception &error) {
    if (!committed) {
      rollBack();
      zigzag::expectMarkOrder(arena.release(mark));
    }
    return fail(error.what()).causedBy(error);
  }
}

std::expected<std::vector<PreparedFrameArgument>, std::string>
VortexVM::prepareFrameArguments(
    const FrameDescriptor &descriptor,
    const std::span<const std::vector<CellRef>> arguments,
    const std::string_view who) {
  if (std::ranges::any_of(descriptor.argumentPorts, [](const FramePort &port) {
        return port.kind == FramePortKind::Groups;
      }))
    return std::unexpected("Groups ports require typed ApplyClosure entry");
  if (arguments.size() != descriptor.argumentPorts.size())
    return std::unexpected(std::string{who} +
                           " port arity does not match its descriptor");
  std::vector<PreparedFrameArgument> prepared;
  prepared.reserve(arguments.size());
  for (std::size_t index = 0; index < arguments.size(); ++index)
    prepared.push_back({.kind  = descriptor.argumentPorts[index].kind,
                        .cells = arguments[index]});
  return prepared;
}

ExecutionResult VortexVM::invokeFramePrepared(
    const CellRef descriptorCell,
    const std::span<const std::vector<CellRef>> arguments,
    const std::span<const CellRef> resultSlots, const CellRef cursor,
    const std::optional<CellRef> continuation,
    const std::optional<CellRef> failureOp) {
  const auto descriptor = frameDescriptor(descriptorCell);
  if (!descriptor)
    return ExecutionResult{.success       = false,
                           .failingClause = failureOp,
                           .errorMessage  = descriptor.error().message};
  const auto prepared =
      prepareFrameArguments(*descriptor, arguments, "InvokeFrame");
  if (!prepared)
    return ExecutionResult{.success       = false,
                           .failingClause = failureOp,
                           .errorMessage  = prepared.error()};
  return invokeFramePrepared(descriptorCell, *descriptor, *prepared,
                             resultSlots, cursor, continuation, failureOp);
}

VortexVM *VortexVM::setLinkResolver(const LinkResolver &resolver) {
  linkResolver_ = resolver;
  return this;
}

VortexVM *VortexVM::setValueLinker(const ValueLinker &linker) {
  valueLinker_ = linker;
  return this;
}

ExecutionResult
VortexVM::executeLinkedValue(const CellRef opcode,
                             const std::vector<CellValue> &inputs,
                             std::vector<CellValue> &outputs) {
  const auto fail = [opcode](std::string message,
                             const std::optional<FaultCause> cause = {}) {
    return ExecutionResult{.success       = false,
                           .failingClause = opcode,
                           .errorMessage  = std::move(message),
                           .fault         = cause};
  };
  const auto cells = core_.inputsOf(opcode);
  if (cells.size() < 3 || inputs.size() < 3)
    return fail("LinkedValue takes its flags, a reference and a payload name");
  const auto *flags = std::get_if<std::int64_t>(&inputs[0]);
  if (flags == nullptr || *flags < 0 ||
      (*flags & ~(kLinkedValueLinked | kLinkedValueInstance)) != 0)
    return fail("LinkedValue operand 0 must be its flags, an Int64 of 0 to 3");
  const auto target = core_.referenceTarget(cells[1]);
  if (!target || !core_.arena().contains(*target))
    return fail("LinkedValue operand 1 must be a reference to a cell");
  const auto *payload = std::get_if<std::string>(&inputs[2]);
  if (!valueLinker_) {
    // With no module context a module's own value is the cell it was built
    // in, read in place as before modules had instances; another module's
    // value needs the context's links.
    if ((*flags & kLinkedValueLinked) == 0) {
      outputs.emplace_back(static_cast<std::int64_t>(*target));
      return {};
    }
    return fail("LinkedValue needs a module context: ext.linked-calls is not "
                "enabled here",
                FaultKind::Unsupported);
  }
  const auto value =
      valueLinker_(*flags, *target, payload != nullptr ? *payload : "");
  if (!value || !core_.arena().contains(*value))
    return fail("LinkedValue: the value does not resolve",
                FaultKind::Unresolved);
  outputs.emplace_back(static_cast<std::int64_t>(*value));
  return {};
}

VortexVM *VortexVM::setImageLinkPlanner(const ImageLinkPlanner &planner) {
  imageLinkPlanner_ = planner;
  return this;
}

VortexVM *VortexVM::setPlainImagePreparer(const PlainImagePreparer &preparer) {
  plainImagePreparer_ = preparer;
  return this;
}

std::optional<std::string> VortexVM::preparePlainImage(const CellRef module) {
  if (!plainImagePreparer_)
    return std::string{"a plain run calls image code only on a VM a module "
                       "context runs"};
  return plainImagePreparer_(module);
}

VortexVM *VortexVM::setPlainValuePreparer(const PlainValuePreparer &preparer) {
  plainValuePreparer_ = preparer;
  return this;
}

std::optional<std::string>
VortexVM::preparePlainValue(const CellRef binding,
                            const std::string_view payload) {
  if (!plainValuePreparer_)
    return std::string{"a plain run reads a module value with state only on "
                       "a VM a module context runs"};
  return plainValuePreparer_(binding, payload);
}

VortexVM *VortexVM::setRunEndHook(const RunEndHook &hook) {
  runEndHook_ = hook;
  return this;
}

namespace {

/// Whether @p cell is a value whose content alone does not say it: a term
/// with arguments, or an unbound variable.
[[nodiscard]] bool isStructured(VortexCore &core, const CellRef cell) {
  if (core.vlog().isUnbound(cell)) return true;
  if (!core.arena().linked(cell, core.dims().grab, DimVector::POS))
    return false;
  const auto functor = core.render(cell);
  return !functor || std::holds_alternative<std::string>(*functor);
}

/// What a call passes for the argument cell @p cell: the value it holds, or
/// a reference to the term or variable it is.
[[nodiscard]] CellValue argumentValue(VortexCore &core, const CellRef cell) {
  const CellRef bound = core.vlog().deref(cell);
  if (isStructured(core, bound)) return CellReference{.cell = bound};
  return core.render(bound).value_or(CellValue{Absent{}});
}

/// The cell that holds the value of @p cell, through the variables bound to it
/// and a lazy value already evaluated; nothing for one that is not.
[[nodiscard]] std::optional<CellRef>
valueCell(const VortexVM &vm, VortexCore &core, const CellRef cell) {
  const auto held = vm.settledValue(core.vlog().deref(cell));
  return held ? std::optional{core.vlog().deref(*held)} : std::nullopt;
}

/// The term at @p root, copied, with what its lazy parts gave; nothing when it
/// reaches itself (the copy would not end) or a part is not evaluated.
[[nodiscard]] std::shared_ptr<const KeptTerm>
copyTerm(const VortexVM &vm, VortexCore &core, const CellRef root) {
  auto &arena     = core.arena();
  const auto vlog = core.vlog();
  if (!arena.contains(root)) return nullptr;
  auto kept        = std::make_shared<KeptTerm>();
  const auto first = valueCell(vm, core, root);
  if (!first) return nullptr;
  std::vector<CellRef> cells{*first};
  kept->nodes.emplace_back();
  const std::size_t bound = arena.cellCount() + 1;
  for (std::size_t at = 0; at < cells.size(); ++at) {
    arena.consumeWork();
    const CellRef cell = cells[at];
    if (vlog.isUnbound(cell)) {
      kept->nodes[at].variable = cell;
      continue;
    }
    kept->nodes[at].value = core.render(cell).value_or(CellValue{Absent{}});
    for (const CellRef position : vlog.argumentsOf(cell)) {
      if (cells.size() > bound) return nullptr;
      kept->nodes[at].args.push_back(cells.size());
      const auto part = valueCell(vm, core, position);
      if (!part) return nullptr;
      cells.push_back(*part);
      kept->nodes.emplace_back();
      if (const auto field = vlog.fieldNameOf(position))
        kept->nodes.back().field = std::string{*field};
    }
  }
  return kept;
}

/// copyTerm of a term with arguments or an unbound variable; nothing for a
/// value that its content alone says.
[[nodiscard]] std::shared_ptr<const KeptTerm>
keepTerm(const VortexVM &vm, VortexCore &core, const CellRef root) {
  if (!core.arena().contains(root)) return nullptr;
  const auto held = valueCell(vm, core, root);
  if (!held || !isStructured(core, *held)) return nullptr;
  return copyTerm(vm, core, *held);
}

/// @p kept as fresh cells: its root.
[[nodiscard]] CellRef mintTerm(VortexCore &core, const KeptTerm &kept) {
  auto &arena = core.arena();
  auto vlog   = core.vlog();
  std::vector<CellRef> made(kept.nodes.size(), noCell);
  std::unordered_map<CellRef, CellRef> variables;
  // Every argument stands after its term, so from the last to the first each
  // term finds its arguments made.
  for (std::size_t at = kept.nodes.size(); at-- > 0;) {
    arena.consumeWork();
    const auto &node = kept.nodes[at];
    if (!node.value) {
      const auto [known, fresh] = variables.try_emplace(node.variable, noCell);
      if (fresh) known->second = vlog.makeVar();
      made[at] = known->second;
      continue;
    }
    if (node.args.empty()) {
      made[at] = arena.makeCell();
      core.writeValue(made[at], 0, std::nullopt, *node.value);
      continue;
    }
    std::vector<zigzag::Argument> args;
    args.reserve(node.args.size());
    for (const std::size_t arg : node.args)
      args.push_back(
          {.value = made[arg],
           .name  = kept.nodes[arg].field
                        ? std::optional<std::string_view>{*kept.nodes[arg].field}
                        : std::nullopt});
    const auto *functor = std::get_if<std::string>(&*node.value);
    const auto record   = vlog.makeRecord(
        functor != nullptr ? std::string_view{*functor} : std::string_view{},
        std::span<const zigzag::Argument>{args});
    if (!record) throw std::runtime_error("a kept term cannot be made again");
    made[at] = *record;
    if (functor == nullptr)
      core.writeValue(made[at], 0, std::nullopt, *node.value);
  }
  return made.front();
}

} // namespace

ExecutionResult VortexVM::executeCollect(const CellRef opcode,
                                         const std::optional<CellRef> cursor,
                                         const std::vector<CellValue> &inputs) {
  const auto refuse = [opcode](const std::string &message) {
    return ExecutionResult{.success       = false,
                           .failingClause = opcode,
                           .errorMessage  = "Collect " + message};
  };
  if (!cursor) return refuse("needs a VM cursor");
  const auto operands = inputsOf(opcode);
  const auto slots    = outputsOf(opcode);
  if (operands.size() != 3 || inputs.size() != 3 || slots.size() != 1)
    return refuse("takes its end, a mode and a limit, and one result");
  const auto end = controlTargetCell(OpcodeKind::Collect, operands);
  if (!end) return refuse("needs its end as an op");
  const auto *mode  = std::get_if<std::int64_t>(&inputs[1]);
  const auto *limit = std::get_if<std::int64_t>(&inputs[2]);
  if (!mode || *mode < kCollectCells || *mode > kCollectTerms)
    return refuse("takes mode 0 (the kept cells), 1 (how many) or 2 (the kept "
                  "terms, copied)");
  if (!limit || *limit < 0)
    return refuse("takes a limit that is a count, or 0 for none");
  const std::size_t base = choiceStack_.size();
  auto &open             = collections_[*cursor];
  // One whose sentinel is gone (a run that stopped inside it) can never
  // finish.
  std::erase_if(open,
                [base](const Collection &stale) { return stale.base >= base; });
  pushChoicePoint(cursor, *end);
  open.push_back(Collection{
      .kind         = *mode == kCollectCells   ? CollectionKind::Cells
                      : *mode == kCollectCount ? CollectionKind::Count
                                               : CollectionKind::Terms,
      .base         = base,
      .endOp        = *end,
      .sentinel     = choiceStack_.back().choiceId,
      .slot         = slots.front(),
      .continuation = *end,
      .values       = {},
      .epochs       = {},
      .fallbacks    = {},
      .terms        = {},
      .count        = 0,
      .limit        = static_cast<std::uint64_t>(*limit),
      .op           = opcode,
      .what         = "Collect",
  });
  return ExecutionResult{.success = true};
}

ExecutionResult VortexVM::executeKeep(const CellRef opcode,
                                      const std::optional<CellRef> cursor,
                                      bool &jumped) {
  const auto refuse = [opcode](const std::string &message,
                               const std::optional<FaultCause> cause = {}) {
    return ExecutionResult{.success       = false,
                           .failingClause = opcode,
                           .errorMessage  = "Keep " + message,
                           .fault         = cause};
  };
  if (!cursor) return refuse("needs a VM cursor");
  const auto found = collections_.find(*cursor);
  if (found != collections_.end()) {
    auto &open = found->second;
    // A collection is open while its sentinel is where it was pushed.
    while (!open.empty() &&
           (open.back().base >= choiceStack_.size() ||
            choiceStack_[open.back().base].choiceId != open.back().sentinel))
      open.pop_back();
  }
  if (found == collections_.end() || found->second.empty() ||
      found->second.back().kind == CollectionKind::Image)
    return refuse("has no Collect open on its cursor", FaultKind::Unsupported);
  Collection &collection = found->second.back();
  auto &arena            = core_.arena();
  bool cyclic            = false;
  const auto keep        = [&](const CellRef cell) {
    arena.consumeWork();
    ++collection.count;
    if (collection.kind == CollectionKind::Terms) {
      auto term = copyTerm(*this, core_, cell);
      cyclic    = cyclic || !term;
      collection.values.emplace_back(CellReference{.cell = cell});
      collection.terms.emplace(collection.values.size() - 1, std::move(term));
      return;
    }
    if (collection.kind != CollectionKind::Cells) return;
    collection.values.emplace_back(CellReference{.cell = cell});
    collection.epochs.push_back(arena.epochOfCell(cell));
    if (auto term = keepTerm(*this, core_, cell))
      collection.terms.emplace(collection.values.size() - 1, std::move(term));
    const auto held = valueCell(*this, core_, cell);
    std::optional<CellValue> fallback =
        held ? core_.render(*held) : std::nullopt;
    if (fallback && std::holds_alternative<CellReference>(*fallback))
      fallback.reset();
    collection.fallbacks.push_back(std::move(fallback));
  };
  // Read as StreamAppend reads its operands: a stream for its cells, and any
  // other operand for the cell it holds.
  for (const CellRef input : inputsOf(opcode)) {
    if (iteratorSlots_.contains(input))
      return refuse("cannot keep an iterator register");
    if (const auto stream = streams_.find(input); stream != streams_.end()) {
      if (stream->second)
        for (const CellRef cell : *stream->second) keep(cell);
      continue;
    }
    if (streamSlots_.contains(input)) continue;
    if (const auto cell = resultCell(input)) keep(*cell);
  }
  if (cyclic)
    return refuse("cannot copy a term that contains itself or a value not "
                  "evaluated yet",
                  FaultKind::Unsupported);
  if (collection.limit == 0 || collection.count < collection.limit)
    return ExecutionResult{.success = true};
  // The limit is met: nothing after the sentinel is wanted, so its choice
  // points go and backtracking lands on it.
  const std::uint64_t sentinel = collection.sentinel;
  cut(collection.base + 1);
  if (choiceStack_.size() != collection.base + 1 ||
      choiceStack_.back().choiceId != sentinel)
    return refuse("cannot end its collection at the limit: a choice point "
                  "above the collection cannot be cut",
                  FaultKind::Unsupported);
  if (!backtrack(*cursor))
    return refuse("lost its collection's sentinel", FaultKind::Internal);
  jumped = true;
  return ExecutionResult{.success = true};
}

const ImageCallStack *VortexVM::liveImageCalls(const CellRef cursor) const {
  const auto found = imageCalls_.find(cursor);
  if (found == imageCalls_.end() || !found->second || found->second->empty())
    return nullptr;
  return found->second.get();
}

std::size_t VortexVM::imageCallDepth(const CellRef cursor) const noexcept {
  const auto found = imageCalls_.find(cursor);
  return found == imageCalls_.end() || !found->second ? 0
                                                      : found->second->size();
}

std::size_t VortexVM::calleeCutFloor() const noexcept {
  if (!activeCursor_) return 0;
  const auto *lazy  = lazyRun(*activeCursor_);
  const auto *calls = liveImageCalls(*activeCursor_);
  return std::max(lazy ? lazy->base : 0, calls ? calls->back().base : 0);
}

namespace {

/// The one-value arguments of a call into image code, read from the actuals
/// after mode, hidden context and count; or why they cannot be read.
template <class Unsupported, class Each, class Lazy>
std::expected<std::vector<std::vector<CellValue>>, std::string>
imageArguments(VortexCore &core, const std::vector<CellRef> &inputs,
               Unsupported &&unsupported, Each &&forEachCell, Lazy &&lazy) {
  auto &arena = core.arena();
  if (inputs.size() < 4)
    return std::unexpected(std::string{
        "LinkedCall to image code requires mode, hidden context and count"});
  const auto rawMode = arena.asInt64(inputs[1]);
  if (!rawMode || callModeOf(*rawMode) != ClosureCallMode::Explicit)
    return std::unexpected(
        std::string{"LinkedCall to image code takes its arguments explicitly"});
  const auto rawCount = arena.asInt64(inputs[3]);
  if (!rawCount || *rawCount < 0 ||
      inputs.size() != 4 + 2 * static_cast<std::size_t>(*rawCount))
    return std::unexpected(std::string{
        "LinkedCall operand count does not match its actual count"});
  // Each argument's values; the callee is called once for each combination.
  std::vector<std::vector<CellValue>> arguments;
  for (std::size_t index = 0; index < static_cast<std::size_t>(*rawCount);
       ++index) {
    const CellRef slot = inputs[5 + index * 2];
    if (unsupported(slot))
      return std::unexpected(
          std::string{"LinkedCall iterator arguments are unsupported"});
    std::vector<CellValue> values;
    forEachCell(slot, [&](const CellRef cell) {
      arena.consumeWork();
      auto value = lazy(cell);
      values.push_back(value ? *std::move(value) : argumentValue(core, cell));
    });
    arguments.push_back(std::move(values));
  }
  return arguments;
}

} // namespace

ExecutionResult VortexVM::enterImageLinkCall(
    const CellRef opcode, const CellRef cursor, const CellRef binding,
    const std::vector<CellRef> &inputs, const std::vector<CellRef> &outputs,
    const std::optional<CellRef> continuation, const bool collect) {
  const auto fail = [opcode](std::string message,
                             const std::optional<FaultCause> cause = {}) {
    return ExecutionResult{.success       = false,
                           .failingClause = opcode,
                           .errorMessage  = std::move(message),
                           .fault         = cause};
  };
  if (!imageLinkPlanner_)
    return fail("LinkedCall: the callee is neither a frame nor a closure "
                "descriptor, and nothing here runs image code");
  if (outputs.size() > 1)
    return fail("LinkedCall to image code answers on one output");
  const std::optional<CellRef> slot =
      outputs.empty() ? std::nullopt : std::optional<CellRef>{outputs.front()};
  // An argument may hold several values, or none: the callee is called once
  // for each combination, the last argument's values varying fastest, as
  // goal-directed evaluation resumes the last generator first. The next
  // combination waits on a choice point whose alternative is this op, so the
  // callee's exhaustion (or, for a collecting call, its last answer kept)
  // lands there and the call goes on with it.
  std::vector<std::vector<CellValue>> lists;
  std::size_t index = 0;
  std::size_t total = 1;
  bool resuming     = false;
  if (const auto resume = imageCallResumes_.find(lastBacktrackedChoice_);
      resume != imageCallResumes_.end() && resume->second.cursor == cursor &&
      resume->second.op == opcode &&
      resume->second.depth == choiceStack_.size()) {
    lists    = std::move(resume->second.lists);
    index    = resume->second.index;
    total    = resume->second.total;
    resuming = true;
    imageCallResumes_.erase(resume);
  } else {
    auto arguments = imageArguments(
        core_, inputs,
        [this](const CellRef cell) {
          return iteratorSlots_.contains(cell) || isGroupsPort(cell);
        },
        [this](const CellRef cell, auto &&visit) {
          forEachResultCell(cell, visit);
        },
        [this](const CellRef cell) -> std::optional<CellValue> {
          // Image code takes values. One that is lazy still is named by a
          // reference, as a language of image code holds one; one already
          // evaluated is its value.
          const auto lazy = lazyCell(heldValue(cell));
          if (!lazy) return std::nullopt;
          const auto value = settledValue(lazy->cell);
          if (!value) return CellValue{CellReference{lazy->cell}};
          return argumentValue(core_, *value);
        });
    if (!arguments) return fail(std::move(arguments.error()));
    lists = std::move(*arguments);
    for (const auto &values : lists) {
      if (values.empty()) {
        total = 0;
        break;
      }
      if (total > std::numeric_limits<std::size_t>::max() / values.size())
        return fail("its arguments' values make more combinations than can "
                    "be counted",
                    FaultKind::Unsupported);
      total *= values.size();
    }
  }
  // A waiting combination whose choice point is gone (cut, or a run that
  // stopped) is never resumed.
  std::erase_if(imageCallResumes_, [this](const auto &entry) {
    return entry.second.depth >= choiceStack_.size() ||
           choiceStack_[entry.second.depth].choiceId != entry.first;
  });
  if (total == 0) {
    // No combination: a collecting call answers nothing, and the hand-back
    // form fails.
    if (collect) {
      if (slot) {
        streamSlots_.insert(*slot);
        iteratorSlots_.erase(*slot);
        cellReferences_.erase(*slot);
        iterators_.erase(*slot);
        streams_[*slot] = std::make_shared<std::vector<CellRef>>();
      }
      setCursorOpcode(cursor, continuation);
      return ExecutionResult{.success = true};
    }
    if (!backtrack(cursor))
      return fail("Logic failure: no remaining choice points");
    return ExecutionResult{.success = true};
  }
  std::vector<CellValue> arguments(lists.size());
  for (std::size_t rest = index, at = lists.size(); at-- > 0;) {
    arguments[at] = lists[at][rest % lists[at].size()];
    rest /= lists[at].size();
  }
  // A call running on this cursor holds the depth an activation frame
  // would, so the frame budget bounds how deep they nest.
  if (imageCallDepth(cursor) + activationDepth(cursor) >= frameLimits_.maxDepth)
    return ExecutionResult::budgetFailure(
        "calls into image code nest deeper than vortex.frame.max_depth",
        BudgetDimension::Depth);
  const auto mode = core_.arena().asInt64(inputs[1]).value_or(0);
  const bool lazy = (mode & callAnswerLazy) != 0;
  auto plan       = imageLinkPlanner_(binding, arguments, lazy);
  if (!plan) {
    std::optional<FaultCause> cause;
    if (plan.error().kind) cause = *plan.error().kind;
    return fail(plan.error().message, cause);
  }
  if (!core_.arena().contains(plan->entry) || !getOpcodeKind(plan->entry))
    return fail(plan->what + ": its entry is not an op");
  // An image keeps its state in its own cells. A collecting call puts back
  // every one its callee writes, so code from an image that is still running
  // can be entered again by one; a call that hands its answers back leaves
  // those writes standing, which the waiting code would then read.
  const auto *live = liveImageCalls(cursor);
  if (!collect && live &&
      std::ranges::any_of(*live, [&](const ImageCall &call) {
        return call.image == plan->image;
      }))
    return fail(plan->what + " re-enters an image whose code is running; a "
                             "call that collects its answers may",
                FaultKind::Unsupported);
  if (collect && !resuming) {
    if (!core_.arena().contains(plan->endOp) || !getOpcodeKind(plan->endOp))
      return fail(plan->what + ": its plan has no end op");
    // The sentinel the callee's exhaustion lands on; its snapshot holds the
    // live calls without this one.
    const std::size_t base = choiceStack_.size();
    auto &collections      = collections_[cursor];
    // A collection whose sentinel is gone (a run that stopped inside its
    // callee) can never finish.
    std::erase_if(collections, [base](const Collection &stale) {
      return stale.base >= base;
    });
    pushChoicePoint(cursor, plan->endOp);
    collections.push_back(Collection{
        .base         = base,
        .endOp        = plan->endOp,
        .sentinel     = choiceStack_.back().choiceId,
        .slot         = slot,
        .continuation = continuation,
        .values       = {},
        .epochs       = {},
        .op           = opcode,
        .what         = plan->what,
    });
  }
  if (index + 1 < total) {
    pushChoicePoint(cursor, opcode);
    imageCallResumes_.emplace(choiceStack_.back().choiceId,
                              ImageCallResume{
                                  .cursor = cursor,
                                  .op     = opcode,
                                  .index  = index + 1,
                                  .total  = total,
                                  .lists  = std::move(lists),
                                  .depth  = choiceStack_.size() - 1,
                              });
  }
  auto next = live ? std::make_shared<ImageCallStack>(*live)
                   : std::make_shared<ImageCallStack>();
  next->push_back(ImageCall{
      .stop         = plan->stop,
      .collect      = collect,
      .stopOp       = plan->stopOp,
      .item         = plan->item,
      .outputs      = std::move(plan->outputs),
      .slot         = slot,
      .continuation = continuation,
      .base         = choiceStack_.size(),
      .callerStack =
          core_.arena().contains(cursor)
              ? core_.arena().linked(cursor, core_.dims().stack, false)
              : std::nullopt,
      .frameDepth = activationDepth(cursor),
      .image      = plan->image,
      .op         = opcode,
      .what       = std::move(plan->what),
      .solution   = plan->solution,
      .open       = std::move(plan->open),
  });
  imageCalls_[cursor] = std::move(next);
  // A wing routine's arguments are its entry's inputs, written past the
  // sentinel, so a call of a routine that is waiting gives them back too.
  if (plan->takesInputs) {
    const auto formals = core_.inputsOf(plan->entry);
    for (std::size_t at = 0; at < arguments.size() && at < formals.size(); ++at)
      writeOutput(formals[at], arguments[at], nullptr);
  }
  setCursorOpcode(cursor, plan->entry);
  return ExecutionResult{.success = true};
}

std::optional<ExecutionResult>
VortexVM::imageCallStep(const CellRef cursor, const std::optional<CellRef> op) {
  auto &arena       = core_.arena();
  const auto answer = [&](const std::optional<CellRef> slot,
                          std::vector<CellRef> cells,
                          const std::optional<CellRef> continuation) {
    if (slot) {
      streamSlots_.insert(*slot);
      iteratorSlots_.erase(*slot);
      cellReferences_.erase(*slot);
      iterators_.erase(*slot);
      streams_[*slot] =
          std::make_shared<std::vector<CellRef>>(std::move(cells));
    }
    setCursorOpcode(cursor, continuation);
    return ExecutionResult{.success = true};
  };

  // A finished collection: backtracking reached its sentinel, which undid
  // everything after it (a collecting call's callee exhausted, or a
  // Collect's last answer read or its limit met), and what it kept goes to
  // the caller.
  if (const auto found = collections_.find(cursor);
      found != collections_.end() && !found->second.empty()) {
    auto &collections = found->second;
    // One whose sentinel is gone (a run that stopped inside it) can never
    // finish.
    while (!collections.empty() &&
           collections.back().base > choiceStack_.size())
      collections.pop_back();
    if (!collections.empty() &&
        collections.back().base == choiceStack_.size() &&
        collections.back().sentinel == lastBacktrackedChoice_ && op &&
        *op == collections.back().endOp) {
      Collection done = std::move(collections.back());
      collections.pop_back();
      if (collections.empty()) collections_.erase(found);
      if (done.kind == CollectionKind::Count) {
        if (done.slot) {
          streamSlots_.erase(*done.slot);
          iteratorSlots_.erase(*done.slot);
          cellReferences_.erase(*done.slot);
          iterators_.erase(*done.slot);
          streams_.erase(*done.slot);
          core_.writeValue(*done.slot, 0, std::nullopt,
                           CellValue{static_cast<std::int64_t>(done.count)});
        }
        setCursorOpcode(cursor, done.continuation);
        return ExecutionResult{.success = true};
      }
      std::vector<CellRef> cells;
      cells.reserve(done.values.size());
      for (std::size_t index = 0; index < done.values.size(); ++index) {
        arena.consumeWork();
        if (done.kind == CollectionKind::Terms) {
          cells.push_back(mintTerm(core_, *done.terms.at(index)));
          continue;
        }
        const auto &value = done.values[index];
        if (const auto *reference = std::get_if<CellReference>(&value)) {
          if (arena.contains(reference->cell) &&
              arena.epochOfCell(reference->cell) == done.epochs[index]) {
            cells.push_back(reference->cell);
            continue;
          }
          if (const auto term = done.terms.find(index);
              term != done.terms.end()) {
            cells.push_back(mintTerm(core_, *term->second));
            continue;
          }
          // A cell made after the sentinel is gone with everything else made
          // there; a value it held is minted again.
          if (index < done.fallbacks.size() && done.fallbacks[index]) {
            const CellRef cell = arena.makeCell();
            core_.writeValue(cell, 0, std::nullopt, *done.fallbacks[index]);
            cells.push_back(cell);
            continue;
          }
          return ExecutionResult{
              .success       = false,
              .failingClause = done.op,
              .errorMessage =
                  done.kind == CollectionKind::Image
                      ? done.what +
                            " answers a cell it made, which is gone after "
                            "the call"
                      : done.what +
                            " keeps a cell made after it began that holds no "
                            "value, which backtracking has released",
              .fault = FaultCause{FaultKind::Unsupported}};
        }
        const CellRef cell = arena.makeCell();
        core_.writeValue(cell, 0, std::nullopt, value);
        cells.push_back(cell);
      }
      return answer(done.slot, std::move(cells), done.continuation);
    }
  }

  const auto *live = liveImageCalls(cursor);
  if (!live) return std::nullopt;
  const ImageCall &call = live->back();
  switch (call.stop) {
  case ImageCallStop::Yield:
  case ImageCallStop::Halt:
    if (!op || *op != call.stopOp) return std::nullopt;
    break;
  case ImageCallStop::Return:
    if (op && getOpcodeKind(*op) != OpcodeKind::Halt) return std::nullopt;
    break;
  }
  const auto fail = [&call](std::string message,
                            const std::optional<FaultCause> cause = {}) {
    return ExecutionResult{.success       = false,
                           .failingClause = call.op,
                           .errorMessage  = call.what + ": " + message,
                           .fault         = cause};
  };
  if (activationDepth(cursor) != call.frameDepth)
    return fail("its answer came from inside a frame it entered",
                FaultKind::Unsupported);
  std::vector<CellValue> values;
  if (call.stop == ImageCallStop::Return) {
    for (const CellRef out : call.outputs)
      values.push_back(core_.render(out).value_or(CellValue{Absent{}}));
  } else if (call.solution && !call.open.empty()) {
    // A solution answers the arguments the call left open, as they stand now
    // that the predicate has bound them.
    auto vlog         = core_.vlog();
    const auto opened = [this](const CellRef slot) {
      return resultCell(slot).value_or(slot);
    };
    if (call.open.size() == 1) {
      // The atoms `true` and `false` are Vprolog's Booleans.
      auto value       = argumentValue(core_, opened(call.open.front()));
      const auto *atom = std::get_if<std::string>(&value);
      if (atom != nullptr && (*atom == "true" || *atom == "false"))
        value = CellValue{*atom == "true"};
      values.push_back(std::move(value));
    } else {
      std::vector<CellRef> parts;
      for (const CellRef open : call.open)
        parts.push_back(vlog.deref(opened(open)));
      values.push_back(CellReference{
          .cell = vlog.makeTerm(kTupleTermFunctor,
                                std::span<const CellRef>{parts})});
    }
  } else if (call.item) {
    values.push_back(argumentValue(core_, *call.item));
  } else {
    values.push_back(CellValue{true});
  }
  const ImageCall done = call;
  // The call is no longer running: it leaves the live stack before any cut,
  // so its own floor does not hold the cut back.
  auto rest = std::make_shared<ImageCallStack>(live->begin(), live->end() - 1);
  if (rest->empty())
    imageCalls_.erase(cursor);
  else
    imageCalls_[cursor] = std::move(rest);
  // Only a generator answers again: anything else commits its choice points.
  if (done.stop != ImageCallStop::Yield && choiceStack_.size() > done.base)
    cut(done.base);

  if (done.collect) {
    auto found = collections_.find(cursor);
    if (found == collections_.end() || found->second.empty() ||
        found->second.back().base >= done.base)
      return fail("its collection is lost", FaultKind::Internal);
    auto &collection = found->second.back();
    for (const auto &value : values) {
      arena.consumeWork();
      std::optional<std::uint64_t> epoch;
      if (const auto *reference = std::get_if<CellReference>(&value)) {
        epoch = arena.epochOfCell(reference->cell);
        if (auto term = keepTerm(*this, core_, reference->cell))
          collection.terms.emplace(collection.values.size(), std::move(term));
      }
      collection.values.push_back(value);
      collection.epochs.push_back(epoch);
    }
    // Resume the callee for its next answer; its exhaustion lands on the
    // sentinel, below every choice point of its own.
    if (!backtrack(cursor))
      return fail("its sentinel is lost", FaultKind::Internal);
    return ExecutionResult{.success = true};
  }

  std::vector<CellRef> cells;
  cells.reserve(values.size());
  for (const auto &value : values) {
    arena.consumeWork();
    if (const auto *reference = std::get_if<CellReference>(&value)) {
      if (!arena.contains(reference->cell))
        return fail("its answer names a cell that is gone");
      cells.push_back(reference->cell);
      continue;
    }
    const CellRef cell = arena.makeCell();
    core_.writeValue(cell, 0, std::nullopt, value);
    cells.push_back(cell);
  }
  if (arena.contains(cursor) &&
      arena.linked(cursor, core_.dims().stack, false) != done.callerStack) {
    if (done.callerStack)
      zigzag::expectWritten(
          arena.link(cursor, core_.dims().stack, false, *done.callerStack));
    else
      zigzag::expectWritten(
          arena.unlink(cursor, core_.dims().stack, DimVector::POS));
  }
  return answer(done.slot, std::move(cells), done.continuation);
}

ExecutionResult VortexVM::executeLinkedCall(const CellRef opcode,
                                            const CellRef cursor,
                                            const bool each) {
  const auto fail = [opcode](std::string message,
                             const std::optional<FaultCause> cause = {}) {
    return ExecutionResult{.success       = false,
                           .failingClause = opcode,
                           .errorMessage  = std::move(message),
                           .fault         = cause};
  };
  auto &arena = core_.arena();
  if (!linkResolver_)
    return fail("LinkedCall needs a link resolver: ext.linked-calls is not "
                "enabled here",
                FaultKind::Unsupported);
  auto inputs        = core_.inputsOf(opcode);
  const auto outputs = outputsOf(opcode);
  if (inputs.empty())
    return fail("LinkedCall requires a reference to a binding record");
  const auto binding = core_.referenceTarget(inputs.front());
  if (!binding || !arena.contains(*binding))
    return fail("LinkedCall operand 0 must be a reference to a binding record");
  for (std::size_t index = 1; index < inputs.size(); ++index)
    inputs[index] = runtimeSlot(inputs[index]);
  const auto continuation =
      arena.linked(opcode, core_.dims().spin, DimVector::POS);
  // The resolver decides by the context's rank and revocation list; a
  // refusal is typed by the context from its own record of why.
  const auto descriptor = linkResolver_(*binding);
  if (!descriptor || !arena.contains(*descriptor))
    return fail("LinkedCall: the link does not resolve", FaultKind::Unresolved);

  if (frameDescriptor(*descriptor)) {
    std::vector<std::vector<CellRef>> arguments;
    arguments.reserve(inputs.size() - 1);
    for (std::size_t index = 1; index < inputs.size(); ++index) {
      if (iteratorSlots_.contains(inputs[index]))
        return fail("LinkedCall iterator arguments are unsupported");
      auto &values = arguments.emplace_back();
      forEachResultCell(inputs[index], [&](const CellRef cell) {
        arena.consumeWork();
        // A lazy value kept as a reference in a cell of the caller is passed
        // as itself.
        const CellRef held = heldValue(cell);
        values.push_back(lazyCell(held) ? held : cell);
      });
    }
    return invokeFramePrepared(*descriptor, arguments, outputs, cursor,
                               continuation, opcode);
  }

  const auto parsed = closureDescriptor(*descriptor);
  if (!parsed) {
    // Neither form: code that runs from an instance's image, which the
    // context runs for the call.
    return enterImageLinkCall(opcode, cursor, *binding, inputs, outputs,
                              continuation, !each);
  }
  if (parsed->captureStreamCount != 0)
    return fail("LinkedCall: the callee's closure descriptor takes captures");
  // The operands after the binding are ApplyClosure's after its handle.
  if (inputs.size() < 4)
    return fail("LinkedCall to a closure requires mode, hidden context and "
                "count");
  const CellRef modeSlot = inputs[1];
  if (streamSlots_.contains(modeSlot) || iteratorSlots_.contains(modeSlot) ||
      isGroupsPort(modeSlot))
    return fail("LinkedCall mode must be an Int64 cell");
  const auto rawMode = arena.asInt64(modeSlot);
  const auto parsedMode =
      rawMode ? callModeOf(*rawMode) : std::optional<ClosureCallMode>{};
  if (!parsedMode) return fail("LinkedCall has an invalid call mode");
  const auto mode = *parsedMode;
  if (streamSlots_.contains(inputs[3]) || iteratorSlots_.contains(inputs[3]) ||
      isGroupsPort(inputs[3]))
    return fail("LinkedCall count must be an Int64 cell");
  const auto rawCount = arena.asInt64(inputs[3]);
  if (!rawCount || *rawCount < 0 ||
      static_cast<std::uint64_t>(*rawCount) >
          closureLimits_.maxAppliedStreams ||
      inputs.size() != 4 + 2 * static_cast<std::size_t>(*rawCount))
    return fail("LinkedCall operand count does not match its actual count");
  if (mode == ClosureCallMode::Contextual && *rawCount != 0)
    return fail("Contextual LinkedCall cannot have explicit arguments");
  std::vector<CellRef> nameSlots;
  std::vector<CellRef> arguments;
  for (std::size_t index = 0; index < static_cast<std::size_t>(*rawCount);
       ++index) {
    nameSlots.push_back(inputs[4 + index * 2]);
    arguments.push_back(inputs[5 + index * 2]);
  }
  // The host's own call of a closure-described export is a CreateClosure
  // without captures, then an Explicit ApplyClosure (module_runtime.cpp's
  // closure trampoline); the closure value here is the call's own.
  const auto handle = makeClosureValue(*descriptor, {});
  if (!handle) {
    auto refused  = fail(handle.error().message);
    refused.fault = handle.error().fault;
    return refused;
  }
  return applyClosureValue({.who       = "LinkedCall",
                            .handle    = *handle,
                            .mode      = mode,
                            .modeCell  = modeSlot,
                            .context   = inputs[2],
                            .arguments = arguments,
                            .nameSlots = &nameSlots,
                            .tail      = false},
                           outputs, opcode, cursor, continuation);
}

ExecutionResult VortexVM::executeFrameOpcode(const OpcodeKind kind,
                                             const CellRef opcode,
                                             const CellRef cursor) {
  const auto fail = [opcode](std::string message) {
    return ExecutionResult{.success       = false,
                           .failingClause = opcode,
                           .errorMessage  = std::move(message)};
  };
  const auto rejectEffects = [this, opcode]() -> std::optional<std::string> {
    if (isMemoized(opcode)) return "frame opcodes cannot be memoized";
    if (!core_.preconditionsOf(opcode).empty() ||
        !core_.postconditionsOf(opcode).empty())
      return "frame opcodes do not support pre/postconditions";
    for (const auto slot : core_.inputsOf(opcode))
      if (core_.hasPipeline(slot))
        return "frame opcodes do not support parameter pipelines";
    for (const auto slot : core_.outputsOf(opcode))
      if (core_.hasPipeline(slot))
        return "frame opcodes do not support parameter pipelines";
    return std::nullopt;
  };
  if (const auto error = rejectEffects()) return fail(*error);
  if (kind == OpcodeKind::LinkedCall || kind == OpcodeKind::LinkedCallEach)
    return executeLinkedCall(opcode, cursor,
                             kind == OpcodeKind::LinkedCallEach);
  if (kind == OpcodeKind::Force || kind == OpcodeKind::ForceDeep ||
      kind == OpcodeKind::UnifyLazy)
    return executeLazyOpcode(kind, opcode, cursor);
  auto &arena = core_.arena();
  if (kind == OpcodeKind::InvokeFrame || kind == OpcodeKind::TailInvokeFrame) {
    // A tail call (ext.tail-call) reads its actuals as a call does and then
    // replaces the active frame instead of stacking on it.
    const bool tail            = kind == OpcodeKind::TailInvokeFrame;
    const std::string_view who = opcodeInfo(kind).identifier;
    if (tail) {
      if (arena.linked(opcode, core_.dims().spin, DimVector::POS))
        return fail(std::string{who} +
                    " cannot have a successor: it ends its frame");
      if (!core_.outputsOf(opcode).empty())
        return fail(std::string{who} +
                    " has no outputs: the callee fills the replaced frame's "
                    "result slots");
    }
    auto graphInputs        = core_.inputsOf(opcode);
    const auto graphOutputs = outputsOf(opcode);
    for (std::size_t index = 1; index < graphInputs.size(); ++index)
      graphInputs[index] = runtimeSlot(graphInputs[index]);
    if (graphInputs.empty())
      return fail(std::string{who} + " requires a descriptor");
    if (cellReferences_.contains(graphInputs.front()))
      return fail(std::string{who} +
                  " descriptor must be a direct graph reference");
    std::vector<std::vector<CellRef>> arguments;
    arguments.reserve(graphInputs.size() - 1);
    for (std::size_t index = 1; index < graphInputs.size(); ++index) {
      if (iteratorSlots_.contains(graphInputs[index]))
        return fail(std::string{who} + " iterator arguments are unsupported");
      auto &values = arguments.emplace_back();
      forEachResultCell(graphInputs[index], [&](const CellRef cell) {
        arena.consumeWork();
        values.push_back(cell);
      });
    }
    if (tail) {
      const auto callee = frameDescriptor(graphInputs.front());
      if (!callee) return fail(callee.error().message);
      const auto prepared = prepareFrameArguments(*callee, arguments, who);
      if (!prepared) return fail(prepared.error());
      return tailInvokeFramePrepared(graphInputs.front(), *callee, *prepared,
                                     cursor, opcode, who);
    }
    return invokeFramePrepared(
        graphInputs.front(), arguments, graphOutputs, cursor,
        arena.linked(opcode, core_.dims().spin, DimVector::POS), opcode);
  }

  const auto graphInputs = core_.inputsOf(opcode);
  if (graphInputs.size() != 1 || !activationDepth(cursor))
    return fail("ReturnFrame requires an active frame and descriptor");
  const auto frameOwner = activationFrames_.at(cursor).back();
  const auto &frame     = *frameOwner;
  if (graphInputs.front() != frame.descriptor)
    return fail("ReturnFrame descriptor does not match active frame");
  if (frame.parentResultSlots.size() != frame.resultPorts.size())
    return fail("ReturnFrame result arity does not match its descriptor");

  if (hasOwnedMutationGroup(cursor, frame.activationId))
    return fail("ReturnFrame cannot leave an owned mutation group open");
  if (!frame.returnOpcode) {
    const auto scopes = guardScopes_.find(cursor);
    if (scopes != guardScopes_.end() && scopes->second &&
        std::ranges::any_of(*scopes->second, [&](const GuardScope &scope) {
          return scope.ownerActivation != frame.activationId;
        }))
      return fail("ReturnFrame ended with an active caller guard scope");
  }

  auto participating = ownedParticipatingGuards(cursor, frame.activationId);
  const auto pending = pendingGuardChecks_.find(cursor);
  const bool returningValidation =
      pending != pendingGuardChecks_.end() && pending->second &&
      pending->second->checkOpcode == opcode &&
      pending->second->ownerActivation == frame.activationId;
  if (!participating.empty() || returningValidation) {
    const auto validation = driveGuardValidation(
        cursor, opcode,
        std::make_shared<const std::vector<RuntimeGuardRef>>(
            std::move(participating)));
    if (!validation.execution.success ||
        validation.state == GuardDriveState::Suspended)
      return validation.execution;
  }

  const auto guards     = guardStacks_.find(cursor);
  const auto guardCount = guards == guardStacks_.end() || !guards->second
                              ? 0
                              : guards->second->size();
  if (guardCount < frame.guardBaseline)
    return fail("ReturnFrame lost caller guard state");
  if (!frame.returnOpcode && frame.guardBaseline != 0)
    return fail("ReturnFrame ended with active caller guards");
  std::optional<RuntimeGuardStack> retainedGuards;
  if (guardCount > frame.guardBaseline) {
    for (std::size_t index = frame.guardBaseline; index < guardCount; ++index)
      if ((*guards->second)[index]->ownerActivation != frame.activationId)
        return fail("ReturnFrame cannot remove another activation's guards");
    retainedGuards = std::make_shared<const std::vector<RuntimeGuardRef>>(
        guards->second->begin(),
        guards->second->begin() +
            static_cast<std::ptrdiff_t>(frame.guardBaseline));
  }

  struct ResultSnapshot {
    FramePortKind kind;
    std::vector<CellRef> cells;
  };
  std::vector<ResultSnapshot> results;
  results.reserve(frame.resultPorts.size());
  for (std::size_t index = 0; index < frame.resultPorts.size(); ++index) {
    const auto &port      = frame.resultPorts[index];
    const CellRef backing = frame.localBacking.at(port.slot);
    if (iteratorSlots_.contains(backing))
      return fail("ReturnFrame iterator results are unsupported");
    std::vector<CellRef> cells;
    forEachResultCell(backing, [&](const CellRef cell) {
      arena.consumeWork();
      cells.push_back(cell);
    });
    if (port.kind == FramePortKind::Cell && cells.size() > 1)
      return fail("ReturnFrame cell result contains multiple cells");
    // Written as the caller reads it, which a tail call may have adapted from
    // the callee's own kind (a Cell result is a stream of at most one).
    results.push_back({frame.resultKind(index), std::move(cells)});
  }

  // Rollback design (card VM-FRAME): see InvokeFrame. A return changes the
  // destination slots in the caller's registers, the frame's own backing cells
  // (erased), the cursor's frame stack, program counter and guard state; each
  // change is journalled on its key and replayed backwards on failure. The pop
  // itself is the journal's, which a tail call (ext.tail-call) shares.
  FrameJournal journal(*this, cursor, frameOwner);
  auto &guardScopes        = journal.guardScopes;
  auto &guardStacks        = journal.guardStacks;
  auto &references         = journal.references;
  auto &streams            = journal.streams;
  auto &iteratorSlots      = journal.iteratorSlots;
  auto &groupIterators     = journal.groupIterators;
  auto &iterators          = journal.iterators;
  auto &streamSlots        = journal.streamSlots;
  auto &groupIteratorSlots = journal.groupIteratorSlots;
  auto &programCounters    = journal.programCounters;
  const auto clearTyped = [&](const CellRef slot) { journal.clearTyped(slot); };
  zigzag::Mark mark;
  try {
    mark = arena.mark();
  } catch (const std::exception &error) {
    return fail(error.what()).causedBy(error);
  }
  try {
    for (std::size_t i = 0; i < results.size(); ++i) {
      const auto destination = frame.parentResultSlots[i];
      if (results[i].kind == FramePortKind::Stream) {
        auto stream = std::make_shared<std::vector<CellRef>>(results[i].cells);
        streams.set(destination, std::move(stream));
        streamSlots.insert(destination);
        iteratorSlots.erase(destination);
        groupIteratorSlots.erase(destination);
        groupIterators.erase(destination);
        iterators.erase(destination);
        references.erase(destination);
      } else {
        references.set(destination,
                       results[i].cells.empty()
                           ? std::nullopt
                           : std::optional{results[i].cells.front()});
        clearTyped(destination);
      }
    }

    if (guardScopes_.contains(cursor)) guardScopes.touch(cursor);
    trimGuardScopes(cursor, frame.activationId);
    frameProbe_.hit();
    if (retainedGuards) {
      guardStacks.touch(cursor);
      if ((*retainedGuards)->empty())
        guardStacks_.erase(cursor);
      else
        guardStacks_[cursor] = *retainedGuards;
      frameProbe_.hit();
    }
    const auto returnOpcode = frame.returnOpcode;
    journal.pop();
    programCounters.touch(cursor);
    cursorPC_[cursor] = returnOpcode;
    frameProbe_.hit();
    writeCursorCell(cursor, returnOpcode);
    frameProbe_.hit();
    zigzag::expectMarkOrder(arena.discard(mark));
  } catch (const std::exception &error) {
    zigzag::expectMarkOrder(arena.release(mark));
    journal.rollBack();
    return fail(error.what()).causedBy(error);
  }
  return {};
}

} // namespace zigzag::vortex
