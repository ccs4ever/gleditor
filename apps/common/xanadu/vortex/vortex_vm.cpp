/**
 * @file vortex_vm.cpp
 * @brief Implementation of Spin-Head Virtual Machine for Vortex.
 */
#include "common/xanadu/vortex/vortex_vm.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <expected>
#include <format>
#include <iostream>
#include <limits>
#include <ranges>
#include <stdexcept>
#include <string>
#include <tuple>
#include <unordered_set>

#include <gleditor/logging.hpp>

#include "common/xanadu/multi_store.hpp"
#include "common/xanadu/vql/contract_codec.hpp"
#include "common/xanadu/vql/shape_holds.hpp"
#include "common/xanadu/zigzag/arena_savepoint.hpp"
#include "common/xanadu/zigzag/cell_views.hpp"
#include "common/xanadu/zigzag/vlog.hpp"

namespace zigzag::vortex {

namespace {

constexpr std::size_t maxParameterPipelineInstructions = 1000;

bool sourceMutatingPrimitive(const OpcodeKind kind, const std::size_t arity) {
  const auto from = opcodeInfo(kind).sourceMutatingFrom;
  return from && arity >= *from;
}

// Views borrow snapshot collections so resource preflight never allocates them.
struct ChoiceSnapshotView {
  std::span<const std::uint16_t> deweyPath;
  const CellReferenceMap &cellReferences;
  const StreamMap &streams;
  const IteratorMap &iterators;
  const GroupIteratorMap &groupIterators;
  const GroupOwnerMap &groupOwners;
  const std::unordered_set<CellRef> &streamSlots;
  const std::unordered_set<CellRef> &iteratorSlots;
  const std::unordered_set<CellRef> &groupIteratorSlots;
  const std::unordered_map<CellRef, ActivationStack> &activationFrames;
  const GuardStackMap &guardStacks;
  const PendingGuardMap &pendingGuardChecks;
  const GuardScopeMap &guardScopes;
  const MutationGroupMap &mutationGroups;
};

template <class Snapshot>
std::size_t countSnapshotEntries(const Snapshot &snapshot, ArenaManifold &arena,
                                 const std::size_t limit) {
  std::size_t count = 1;
  const auto add    = [&](const std::size_t amount) {
    if (count > limit || amount > limit - count) {
      throw zigzag::BudgetExhausted(
          "scoped choice snapshot entry limit exceeded");
    }
    for (std::size_t index = 0; index < amount; ++index) {
      arena.consumeWork();
    }
    count += amount;
  };
  add(0);
  arena.consumeWork();
  add(snapshot.deweyPath.size());
  add(snapshot.cellReferences.size());
  add(snapshot.streams.size());
  for (const auto &[slot, stream] : snapshot.streams) {
    (void)slot;
    if (stream) add(stream->size());
  }
  add(snapshot.iterators.size());
  for (const auto &[slot, iterator] : snapshot.iterators) {
    (void)slot;
    if (!iterator) continue;
    if (const auto *rank = std::get_if<RankIteratorState>(iterator.get())) {
      add(rank->seen.size());
    } else if (const auto *sequence =
                   std::get_if<SequenceIteratorState>(iterator.get())) {
      add(sequence->chunks.size());
      for (const auto &chunk : sequence->chunks) {
        if (chunk) add(chunk->size());
      }
    }
  }
  add(snapshot.streamSlots.size());
  add(snapshot.iteratorSlots.size());
  add(snapshot.groupIterators.size());
  add(snapshot.groupOwners.size());
  add(snapshot.groupIteratorSlots.size());
  add(snapshot.activationFrames.size());
  for (const auto &[cursor, stack] : snapshot.activationFrames) {
    (void)cursor;
    add(stack.size());
    for (const auto &frame : stack) {
      if (!frame) continue;
      add(frame->parentResultSlots.size());
      add(frame->localBacking.size());
      add(frame->resultPorts.size());
      add(frame->groupsByBacking.size());
      for (const auto &[backing, payload] : frame->groupsByBacking) {
        (void)backing;
        if (!payload) continue;
        add(payload->groups.size());
        for (const auto &group : payload->groups) add(group.size());
      }
    }
  }
  add(snapshot.guardStacks.size());
  for (const auto &[cursor, guards] : snapshot.guardStacks) {
    (void)cursor;
    if (!guards) continue;
    add(guards->size());
    for (const auto &guard : *guards) {
      add(guard->diagnostic.size());
      add(guard->arguments.size());
      for (const auto &argument : guard->arguments) add(argument.size());
    }
  }
  add(snapshot.pendingGuardChecks.size());
  for (const auto &[cursor, pending] : snapshot.pendingGuardChecks) {
    (void)cursor;
    if (!pending) continue;
    if (!pending->guards) continue;
    add(pending->guards->size());
    for (const auto &guard : *pending->guards) {
      add(guard->diagnostic.size());
      add(guard->arguments.size());
      for (const auto &argument : guard->arguments) add(argument.size());
    }
  }
  add(snapshot.guardScopes.size());
  for (const auto &[cursor, scopes] : snapshot.guardScopes) {
    (void)cursor;
    if (scopes) add(scopes->size());
  }
  add(snapshot.mutationGroups.size());
  for (const auto &[cursor, groups] : snapshot.mutationGroups) {
    (void)cursor;
    if (!groups) continue;
    add(groups->size());
    for (const auto &group : *groups) add(group.participants.size());
  }
  return count;
}

// MakeVar, MakeTerm and Deref return cell identities, so a downstream
// Unify/MakeTerm/InvokeFrame that names the output slot must see the cell, not
// the Int64 box that carries its number. Link/Value/ProbeLink are published
// the same way.
bool publishesLogicReference(const OpcodeKind kind) {
  return opcodeInfo(kind).publishesReference;
}

// Readers of host state (a registered provider, the arena's position, its
// dimension table). Like CurrentTimestamp they cannot run where a graph is
// re-evaluated for its truth value or as a parameter pipeline, and are never
// memoized: the same inputs do not give the same output.
bool readsHostState(const OpcodeKind kind) {
  return opcodeInfo(kind).readsHostState;
}

/// Thrown by toInt/toDouble for a reference: a reference names a cell and is
/// no number, so arithmetic, comparison and sign reads refuse it. Opcodes that
/// mean to read a reference take it as one (resolveCell). The VM catches this
/// at the opcode boundary and reports the ordinary typed Precondition fault.
struct ReferenceIsNotANumber {};

double toDouble(const CellValue &val) {
  if (std::holds_alternative<double>(val)) return std::get<double>(val);
  if (std::holds_alternative<std::int64_t>(val))
    return static_cast<double>(std::get<std::int64_t>(val));
  if (std::holds_alternative<bool>(val)) return std::get<bool>(val) ? 1.0 : 0.0;
  if (std::holds_alternative<CellReference>(val)) throw ReferenceIsNotANumber{};
  try {
    return std::stod(std::get<std::string>(val));
  } catch (...) {
    return 0.0;
  }
}

std::int64_t toInt(const CellValue &val) {
  if (std::holds_alternative<std::int64_t>(val))
    return std::get<std::int64_t>(val);
  if (std::holds_alternative<double>(val))
    return static_cast<std::int64_t>(std::get<double>(val));
  if (std::holds_alternative<bool>(val)) return std::get<bool>(val) ? 1 : 0;
  if (std::holds_alternative<CellReference>(val)) throw ReferenceIsNotANumber{};
  try {
    return std::stoll(std::get<std::string>(val));
  } catch (...) {
    return 0;
  }
}

std::optional<std::int64_t> checkedValueIndex(const CellValue &value) {
  if (const auto *integer = std::get_if<std::int64_t>(&value)) return *integer;
  if (const auto *boolean = std::get_if<bool>(&value)) return *boolean ? 1 : 0;
  if (std::holds_alternative<CellReference>(value)) return std::nullopt;
  if (const auto *number = std::get_if<double>(&value)) {
    // The upper Int64 endpoint rounds to 2^63 as a Double. Check that
    // exclusive bound before converting, rather than overflowing the cast.
    const double limit =
        std::ldexp(1.0, std::numeric_limits<std::int64_t>::digits);
    if (!std::isfinite(*number) || *number < -limit || *number >= limit)
      return std::nullopt;
    return static_cast<std::int64_t>(*number);
  }
  try {
    const auto &text     = std::get<std::string>(value);
    std::size_t consumed = 0;
    const auto index     = std::stoll(text, &consumed);
    if (consumed == text.size()) return index;
  } catch (const std::invalid_argument &) {
  } catch (const std::out_of_range &) {
  }
  return std::nullopt;
}

/// The opcodes whose false output is absentAnswer(), not data. A consumer that
/// must tell that from a cell holding false asks IsAbsent; the truth test reads
/// both as false. Find is not here: its present answer is a rendered value that
/// may itself be false, so it flags its absence explicitly (findAbsent_).
bool answersAbsent(const OpcodeKind kind) {
  switch (kind) {
  case OpcodeKind::Link:
  case OpcodeKind::DimByName:
  case OpcodeKind::Break:
  case OpcodeKind::Value:
  case OpcodeKind::Deref:
  case OpcodeKind::ProbeLink:
  case OpcodeKind::CellOfInt:
  case OpcodeKind::Linked:
  case OpcodeKind::VqlFieldProbe:
    return true;
  default:
    return false;
  }
}

std::optional<CellRef> resolveCell(
    const std::vector<CellRef> &inCells, const std::vector<CellValue> &inputs,
    const std::unordered_map<CellRef, std::optional<CellRef>> &cellReferences,
    const std::size_t idx, const ArenaManifold &arena) {
  if (idx < inCells.size()) {
    CellRef c = inCells[idx];
    if (const auto ref = cellReferences.find(c); ref != cellReferences.end()) {
      if (!ref->second || !arena.contains(*ref->second)) {
        return std::nullopt;
      }
      return *ref->second;
    }
    if (arena.contains(c)) {
      return c;
    }
  }
  if (idx < inputs.size()) {
    if (const auto *reference = std::get_if<CellReference>(&inputs[idx]))
      return arena.contains(reference->cell)
                 ? std::optional<CellRef>{reference->cell}
                 : std::nullopt;
    // An integer is never a cell: a cell operand is a reference cell, so any
    // other value names nothing.
  }
  return std::nullopt;
}

std::optional<std::string> boundedText(const ArenaManifold &arena,
                                       const CellRef cell,
                                       const std::size_t limit) {
  std::size_t bytes = 0;
  const auto spans  = arena.contentOf(cell);
  if (spans.size() > limit) return std::nullopt;
  for (const auto &span : spans) {
    arena.consumeWork();
    if (span.length > limit - std::min(bytes, limit)) return std::nullopt;
    bytes += static_cast<std::size_t>(span.length);
    for (std::uint64_t index = 0; index < span.length; ++index)
      arena.consumeWork();
  }
  return arena.textOf(cell);
}

std::size_t guardCapturedCells(const RuntimeGuardStack &guards,
                               ArenaManifold &arena) {
  std::size_t total = 0;
  if (!guards) return total;
  for (const auto &guard : *guards) {
    arena.consumeWork();
    for (const auto &argument : guard->arguments) {
      arena.consumeWork();
      for (const auto cell : argument) {
        (void)cell;
        arena.consumeWork();
      }
      if (argument.size() > std::numeric_limits<std::size_t>::max() - total)
        throw zigzag::BudgetExhausted("guard captured-cell budget exceeded");
      total += argument.size();
    }
  }
  return total;
}

} // namespace

VortexVM::VortexVM(VortexCore &core) : core_(core) { installWriteGuard(); }

VortexVM::~VortexVM() {
  // The installed predicate captures this VM — releasing the slot keeps
  // a longer-lived core from invoking a dangling guard.
  if (guardInstalled_) {
    core_.setWriteGuard(nullptr);
  }
}

VortexVM *VortexVM::installWriteGuard() {
  // P15 (spec §6.5/M10): the funnel's kind predicate tests *this*
  // context's opcodeMap_ membership of the resolved clone master —
  // masterOf rather than the raw target, because a clone of a
  // registered op is unregistered yet writes the registered master's
  // bits. Fresh cells are never claimed: an unregistered cell's
  // content is its kind and cannot desync the map.
  core_.setWriteGuard([this](const CellRef master) {
    return hasOpcodeKind(master) || groupOwners_.contains(master);
  });
  guardInstalled_ = true;
  return this;
}

std::expected<std::size_t, std::string>
VortexVM::registerProgramOps(std::span<const CellRef> enumeration) {
  std::size_t registered = 0;
  for (const CellRef opCell : enumeration) {
    if (!core_.arena().contains(opCell)) {
      return std::unexpected("registerProgramOps: recorded op cell " +
                             std::to_string(opCell) + " is not in the arena");
    }
    // The kind reads off the recorded cell's own content — safe for a
    // *recorded* cell (spec :2326). Never a value scan: an
    // asInt64 ≤ Find sweep of the band would register dimConstant
    // operand cells and every other small-int data cell too.
    const auto kind    = core_.arena().asInt64(opCell);
    const auto decoded = kind ? opcodeKindAt(*kind) : std::nullopt;
    if (!decoded) {
      return std::unexpected("registerProgramOps: recorded cell " +
                             std::to_string(opCell) +
                             " does not decode to an opcode kind");
    }
    setOpcodeKind(opCell, *decoded);
    ++registered;
  }
  return registered;
}

std::expected<std::size_t, std::string>
VortexVM::registerProgramImage(CellRef imageRecord) {
  if (!core_.arena().contains(imageRecord)) {
    return std::unexpected(
        "registerProgramImage: image record is not an arena cell");
  }
  const auto &dims = core_.dims();
  // The "ops" +d.vars record — fragment.cpp's varsRecord shape: record
  // content is the key verbatim, +d.values the rank head.
  std::optional<CellRef> opsHead;
  for (const auto record :
       zigzag::rankAfter(core_.arena(), imageRecord, dims.vars)) {
    if (core_.arena().textOf(record) == "ops") {
      opsHead = core_.arena().linked(record, dims.values, DimVector::POS);
      break;
    }
  }
  if (!opsHead) {
    return std::unexpected(
        "registerProgramImage: image record carries no \"ops\" rank");
  }
  std::vector<CellRef> enumeration;
  for (const auto member :
       zigzag::rankAfter(core_.arena(), *opsHead, dims.step)) {
    // An op is named by a reference cell, so promote carries the
    // enumeration across a checkpoint without a restatement pass.
    const auto position = core_.arena().handleTarget(member);
    if (!position || !core_.arena().contains(*position)) {
      return std::unexpected(
          "registerProgramImage: ops member does not name a cell");
    }
    enumeration.push_back(*position);
  }
  return registerProgramOps(enumeration);
}

VortexVM *VortexVM::setGuardLimits(const GuardLimits limits) {
  guardLimits_ = limits;
  return this;
}

VortexVM *VortexVM::setProjectionLimits(const ProjectionLimits limits) {
  projectionLimits_ = limits;
  return this;
}

bool VortexVM::hasActiveGuards() const noexcept {
  return !guardStacks_.empty() || !pendingGuardChecks_.empty() ||
         !guardScopes_.empty() || !mutationGroups_.empty() ||
         std::ranges::any_of(choiceStack_, [](const ChoicePoint &choice) {
           return !choice.guardStacks.empty() ||
                  !choice.pendingGuardChecks.empty() ||
                  !choice.guardScopes.empty() || !choice.mutationGroups.empty();
         });
}

std::vector<RuntimeGuardRef>
VortexVM::activeGuards(const CellRef cursor) const {
  const auto found = guardStacks_.find(cursor);
  return found == guardStacks_.end() || !found->second
             ? std::vector<RuntimeGuardRef>{}
             : *found->second;
}

std::vector<RuntimeGuardRef>
VortexVM::ownedParticipatingGuards(const CellRef cursor,
                                   const std::uint64_t activationId) const {
  std::vector<RuntimeGuardRef> result;
  const auto found = mutationGroups_.find(cursor);
  if (found == mutationGroups_.end() || !found->second) return result;
  std::unordered_set<CellRef> seen;
  for (const auto &group : *found->second) {
    for (const auto &guard : group.participants) {
      core_.arena().consumeWork();
      if (guard && guard->ownerActivation == activationId &&
          seen.insert(guard->token).second)
        result.push_back(guard);
    }
  }
  return result;
}

bool VortexVM::hasOwnedMutationGroup(const CellRef cursor,
                                     const std::uint64_t activationId) const {
  const auto found = mutationGroups_.find(cursor);
  return found != mutationGroups_.end() && found->second &&
         std::ranges::any_of(*found->second, [activationId](const auto &group) {
           return group.ownerActivation == activationId;
         });
}

bool VortexVM::mutationGroupActive(const CellRef cursor) const noexcept {
  const auto found = mutationGroups_.find(cursor);
  return found != mutationGroups_.end() && found->second &&
         !found->second->empty();
}

bool VortexVM::hasPendingGuardValidation(const CellRef cursor) const noexcept {
  return pendingGuardChecks_.contains(cursor);
}

void VortexVM::removeValidatedGuardObligations(
    const CellRef cursor, const std::span<const RuntimeGuardRef> guards) {
  if (guards.empty()) return;
  std::unordered_set<CellRef> tokens;
  tokens.reserve(guards.size());
  for (const auto &guard : guards) {
    core_.arena().consumeWork();
    if (guard) tokens.insert(guard->token);
  }
  const auto found = mutationGroups_.find(cursor);
  if (found == mutationGroups_.end() || !found->second) return;
  auto nextGroups =
      std::make_shared<std::vector<MutationGroup>>(*found->second);
  for (auto &group : *nextGroups) {
    std::erase_if(group.participants, [&](const RuntimeGuardRef &guard) {
      return guard && tokens.contains(guard->token);
    });
  }
  auto nextMap = mutationGroups_;
  if (nextGroups->empty())
    nextMap.erase(cursor);
  else
    nextMap[cursor] = std::move(nextGroups);
  mutationGroups_.swap(nextMap);
}

void VortexVM::trimGuardScopes(const CellRef cursor,
                               const std::uint64_t ownerActivation) {
  const auto found = guardScopes_.find(cursor);
  if (found == guardScopes_.end() || !found->second) return;
  auto next = std::make_shared<std::vector<GuardScope>>(*found->second);
  while (!next->empty() && next->back().ownerActivation == ownerActivation)
    next->pop_back();
  // Only this cursor's entry changes, and nothing below can throw, so the entry
  // is replaced in place; copying the whole map to swap it in cost every
  // ReturnFrame the number of cursors that ever held a scope (card VM-FRAME).
  if (next->empty())
    guardScopes_.erase(found);
  else
    found->second = std::move(next);
}

void VortexVM::abortOwnedMutationGroups(
    const CellRef cursor, const std::optional<std::uint64_t> owner) noexcept {
  const auto found = mutationGroups_.find(cursor);
  if (found == mutationGroups_.end() || !found->second ||
      found->second->empty())
    return;
  const auto groupStack = found->second;
  std::optional<std::size_t> groupIndex;
  for (std::size_t index = 0; index < groupStack->size(); ++index) {
    if (!owner || groupStack->at(index).ownerActivation == owner) {
      groupIndex = index;
      break;
    }
  }
  if (!groupIndex) return;
  const auto &group = groupStack->at(*groupIndex);
  if (group.checkpointIndex >= choiceStack_.size() ||
      choiceStack_[group.checkpointIndex].choiceId != group.choiceId)
    return;
  while (choiceStack_.size() > group.checkpointIndex + 1) {
    zigzag::expectMarkOrder(core_.arena().discard(choiceStack_.back().mark));
    choiceStack_.pop_back();
  }
  ChoicePoint saved = std::move(choiceStack_.back());
  choiceStack_.pop_back();
  zigzag::expectMarkOrder(core_.arena().release(saved.mark));
  if (const auto pc = cursorPC_.find(cursor); pc != cursorPC_.end())
    pc->second = saved.altOp;
  cellReferences_.swap(saved.cellReferences);
  streams_.swap(saved.streams);
  iterators_.swap(saved.iterators);
  groupIterators_.swap(saved.groupIterators);
  groupOwners_.swap(saved.groupOwners);
  streamSlots_.swap(saved.streamSlots);
  iteratorSlots_.swap(saved.iteratorSlots);
  groupIteratorSlots_.swap(saved.groupIteratorSlots);
  activationFrames_.swap(saved.activationFrames);
  guardStacks_.swap(saved.guardStacks);
  pendingGuardChecks_.swap(saved.pendingGuardChecks);
  guardScopes_.swap(saved.guardScopes);
  mutationGroups_.swap(saved.mutationGroups);
  currentDeweyPath_.swap(saved.deweyPath);
  streamCursor_ = saved.streamCursor;
  pruneResumeState();
}

std::optional<std::uint64_t>
VortexVM::currentActivationId(const CellRef cursor) const {
  const auto found = activationFrames_.find(cursor);
  if (found == activationFrames_.end() || found->second.empty())
    return std::nullopt;
  return found->second.back()->activationId;
}

CellRef VortexVM::mintOpcode(OpcodeKind op, std::string_view label) {
  CellRef opCell = core_.arena().makeScalarCell(static_cast<std::int64_t>(op));
  opcodeMap_[opCell] = op;
  if (!label.empty()) {
    auto span = core_.arena().intern(label);
    zigzag::expectWritten(core_.arena().setContent(
        opCell, std::span<const xanadu::PrimediaSpan>{&span, 1}));
  }
  return opCell;
}

std::optional<CellRef>
VortexVM::assembleSequence(std::span<const OpcodeKind> ops) {
  if (ops.empty()) return std::nullopt;
  CellRef head = mintOpcode(ops[0]);
  CellRef cur  = head;
  for (std::size_t i = 1; i < ops.size(); ++i) {
    CellRef next = mintOpcode(ops[i]);
    zigzag::expectWritten(
        core_.arena().link(cur, core_.dims().spin, false, next));
    cur = next;
  }
  return head;
}

VortexVM *VortexVM::pruneAssemblyState() {
  std::erase_if(opcodeMap_, [this](const auto &entry) {
    return !core_.arena().contains(entry.first);
  });
  std::erase_if(cursorPC_, [this](const auto &entry) {
    return !core_.arena().contains(entry.first);
  });
  // Whatever else is keyed by a cell the arena no longer holds is stale, and
  // once the arena mints cells again the same key would name a different cell:
  // a finished stream cursor that stays "owner" blocks every later run.
  const auto gone = [this](const CellRef cell) {
    return !core_.arena().contains(cell);
  };
  std::erase_if(cellReferences_, [&](const auto &e) { return gone(e.first); });
  std::erase_if(streams_, [&](const auto &e) { return gone(e.first); });
  std::erase_if(iterators_, [&](const auto &e) { return gone(e.first); });
  std::erase_if(groupIterators_, [&](const auto &e) { return gone(e.first); });
  std::erase_if(groupOwners_, [&](const auto &e) { return gone(e.first); });
  std::erase_if(streamSlots_, gone);
  std::erase_if(iteratorSlots_, gone);
  std::erase_if(groupIteratorSlots_, gone);
  std::erase_if(memoizedOps_, [&](const auto &e) { return gone(e.first); });
  std::erase_if(activationFrames_,
                [&](const auto &e) { return gone(e.first); });
  if (streamCursor_ && gone(*streamCursor_)) streamCursor_.reset();
  pruneResumeState();
  return this;
}

void VortexVM::setOpcodeKind(CellRef opCell, OpcodeKind op) {
  opcodeMap_[opCell] = op;
}

std::optional<OpcodeKind> VortexVM::getOpcodeKind(CellRef opCell) const {
  if (cellReferences_.contains(opCell) || streamSlots_.contains(opCell) ||
      iteratorSlots_.contains(opCell) || groupOwners_.contains(opCell))
    return std::nullopt;
  auto it = opcodeMap_.find(opCell);
  if (it != opcodeMap_.end()) {
    return it->second;
  }
  const auto val = core_.arena().asInt64(opCell);
  return val ? opcodeKindAt(*val) : std::nullopt;
}

std::optional<CellRef> VortexVM::getCursorOpcode(CellRef cursor) const {
  if (const auto it = cursorPC_.find(cursor); it != cursorPC_.end()) {
    return it->second;
  }
  // Cursor cells can arrive through an arena snapshot rather than this VM's
  // cache; the program counter is the instruction the cell's reference names.
  if (const auto named = core_.arena().handleTarget(cursor);
      named && core_.arena().contains(*named))
    return named;
  return std::nullopt;
}

std::optional<CellRef>
VortexVM::cellReferenceOf(const CellRef outputSlot) const {
  if (isGroupsPort(outputSlot))
    throw std::invalid_argument(
        "private Groups port has no public cell reference");
  const auto found = cellReferences_.find(outputSlot);
  if (found == cellReferences_.end()) return std::nullopt;
  return found->second;
}

std::optional<CellRef> VortexVM::resultCell(const CellRef slot) const {
  if (isGroupsPort(slot))
    throw std::invalid_argument("private Groups port cannot be read as a cell");
  if (streamSlots_.contains(slot) || iteratorSlots_.contains(slot))
    return std::nullopt;
  const auto found = cellReferences_.find(slot);
  if (found != cellReferences_.end()) return found->second;
  return core_.arena().contains(slot) ? std::optional{slot} : std::nullopt;
}

void VortexVM::setCursorOpcode(CellRef cursor, std::optional<CellRef> op) {
  if (op && *op == noCell) {
    throw std::invalid_argument(
        "an opcode reference must be a cell or nullopt");
  }
  cursorPC_[cursor] = op;
  if (!op) {
    abortOwnedMutationGroups(cursor, std::nullopt);
    cursorPC_[cursor] = std::nullopt;
    clearResumeState(cursor);
    guardStacks_.erase(cursor);
    guardScopes_.erase(cursor);
    if (const auto pending = pendingGuardChecks_.find(cursor);
        pending != pendingGuardChecks_.end() && pending->second) {
      cellReferences_.erase(pending->second->resultSlot);
      clearTypedRegister(pending->second->resultSlot);
    }
    pendingGuardChecks_.erase(cursor);
    if (const auto found = activationFrames_.find(cursor);
        found != activationFrames_.end()) {
      for (const auto &frame : found->second) {
        for (const auto &[logical, backing] : frame->localBacking) {
          (void)logical;
          cellReferences_.erase(backing);
          streams_.erase(backing);
          iterators_.erase(backing);
          groupIterators_.erase(backing);
          groupOwners_.erase(backing);
          streamSlots_.erase(backing);
          iteratorSlots_.erase(backing);
          groupIteratorSlots_.erase(backing);
        }
      }
      activationFrames_.erase(found);
    }
  }
  writeCursorCell(cursor, op);
}

void VortexVM::writeCursorCell(const CellRef cursor,
                               const std::optional<CellRef> pc) {
  if (!core_.arena().contains(cursor)) return;
  zigzag::expectWritten(core_.arena().setValueBits(
      cursor, pc ? xanadu::ValueKind::OpHandle : xanadu::ValueKind::None,
      pc ? static_cast<std::uint64_t>(*pc) : 0));
}

CellRef VortexVM::spawnCursor(CellRef entryOpcode, std::string_view name) {
  CellRef cursor = core_.arena().makeCell();
  setCursorOpcode(cursor, entryOpcode);
  if (!name.empty()) {
    CellRef nameCell = core_.arena().makeCell(name);
    zigzag::expectWritten(
        core_.arena().link(cursor, core_.dims().name, false, nameCell));
  }

  // Onto the tail of home's +d.cursors rank.
  zigzag::expectWritten(core_.arena().link(
      zigzag::rankTail(core_.arena(), core_.home(), core_.dims().cursors),
      core_.dims().cursors, false, cursor));
  return cursor;
}

std::vector<CellRef> VortexVM::activeCursors() const {
  return zigzag::rankAfter(core_.arena(), core_.home(), core_.dims().cursors) |
         std::ranges::to<std::vector>();
}

void VortexVM::pruneCursors(CellRef keep) {
  const DimRef dim = core_.dims().cursors;
  for (const CellRef member : activeCursors()) {
    if (member == keep) continue;
    // Same-dim rank unlink: forward edge first so the successor's backlink
    // frees before the predecessor repair rewires it.
    const auto pred = core_.arena().linked(member, dim, zigzag::Negward);
    const auto succ = core_.arena().linked(member, dim, zigzag::Posward);
    if (succ)
      zigzag::expectWritten(core_.arena().unlink(member, dim, zigzag::Posward));
    if (pred) {
      if (succ)
        zigzag::expectWritten(
            core_.arena().link(*pred, dim, zigzag::Posward, *succ));
      else
        zigzag::expectWritten(
            core_.arena().unlink(*pred, dim, zigzag::Posward));
    }
  }
}

void VortexVM::enableMemoization(CellRef opcode, std::string_view memoKey) {
  memoizedOps_[opcode] = std::string(memoKey);
}

void VortexVM::writeCellReferences(const std::span<const CellRef> outputSlots,
                                   const std::vector<CellValue> &values,
                                   const bool preserveTypedRegisters,
                                   const bool falseIsAbsent) {
  for (const CellRef slot : outputSlots)
    if (isGroupsPort(slot))
      throw std::invalid_argument(
          "generic output cannot target a private Groups port");
  for (std::size_t i = 0; i < outputSlots.size(); ++i) {
    const CellRef slot = outputSlots[i];
    if (preserveTypedRegisters &&
        (streamSlots_.contains(slot) || iteratorSlots_.contains(slot)))
      continue;
    clearTypedRegister(slot);
    std::optional<CellRef> target;
    if (i < values.size()) {
      if (const auto *const reference =
              std::get_if<CellReference>(&values[i])) {
        if (core_.arena().contains(reference->cell)) target = reference->cell;
      } else if (const auto *const truth = std::get_if<bool>(&values[i]);
                 falseIsAbsent && truth != nullptr && !*truth) {
        // absentAnswer() of Link or DimByName: the slot holds the empty
        // reference, so a later operand read of it finds no cell, and its
        // value is false. Any other opcode's false is data.
        cellReferences_[slot] = std::nullopt;
        core_.writeValue(slot, 0, std::nullopt, values[i]);
        continue;
      } else if (!std::holds_alternative<std::int64_t>(values[i])) {
        // Not a cell, so not a reference to publish: a text, number or
        // boolean is written as itself, never as the absent-cell number.
        cellReferences_.erase(slot);
        core_.writeValue(slot, 0, std::nullopt, values[i]);
        continue;
      } else if (const auto *const raw = std::get_if<std::int64_t>(&values[i]);
                 raw != nullptr && *raw >= 0 &&
                 static_cast<std::uint64_t>(*raw) <=
                     std::numeric_limits<CellRef>::max()) {
        const auto candidate = static_cast<CellRef>(*raw);
        if (core_.arena().contains(candidate)) target = candidate;
      }
    }
    cellReferences_[slot] = target;
    // Keep the reference visible in the output slot for the VM's normal
    // snapshot and postcondition paths; cellReferences_ preserves its handle
    // identity when a later structural opcode consumes the slot. A reference
    // value is written as the reference cell it is, so a later reader takes it
    // for a reference and not for the content of the cell it names.
    const bool isReference = target && i < values.size() &&
                             std::holds_alternative<CellReference>(values[i]);
    core_.writeValue(slot, 0, std::nullopt,
                     isReference ? CellValue{CellReference{*target}}
                                 : CellValue{static_cast<std::int64_t>(
                                       target.value_or(noCell))});
  }
}

std::optional<CellRef> VortexVM::writeOutput(const CellRef slot,
                                             const CellValue &value,
                                             WriteFault *fault,
                                             const bool absent) {
  clearTypedRegister(slot);
  if (absent) {
    // The empty reference: a later operand read finds no cell, and the value
    // is the false of absentAnswer(). A present false is written plainly below.
    cellReferences_[slot] = std::nullopt;
    if (fault != nullptr) *fault = WriteFault::None;
    return core_.writeValue(slot, 0, std::nullopt, value, fault);
  }
  if (std::holds_alternative<CellReference>(value)) {
    const auto slots = std::array{slot};
    writeCellReferences(slots, {value});
    if (fault != nullptr) *fault = WriteFault::None;
    return slot;
  }
  cellReferences_.erase(slot);
  return core_.writeValue(slot, 0, std::nullopt, value, fault);
}

std::optional<CellRef>
VortexVM::referenceOperand(const std::vector<CellRef> &operands,
                           const std::size_t index) const {
  if (index >= operands.size()) return std::nullopt;
  const CellRef operand = operands[index];
  if (const auto published = cellReferences_.find(operand);
      published != cellReferences_.end())
    return published->second && core_.arena().contains(*published->second)
               ? published->second
               : std::nullopt;
  const auto named = core_.referenceTarget(operand);
  return named && core_.arena().contains(*named) ? named : std::nullopt;
}

std::optional<CellRef>
VortexVM::controlTargetCell(const OpcodeKind kind,
                            const std::span<const CellRef> inCells) const {
  const auto target = controlTargetOf(kind);
  if (!target || target->operand >= inCells.size()) return std::nullopt;
  const CellRef operand = inCells[target->operand];
  // JumpIndirect reads the reference cell the operand is; every other control
  // opcode's operand is the instruction itself. No path reads a number.
  const auto named = target->viaReference ? core_.referenceTarget(operand)
                                          : std::optional<CellRef>{operand};
  if (!named || !getOpcodeKind(*named)) return std::nullopt;
  return named;
}

std::optional<CellRef>
VortexVM::handleCellOf(const OpcodeKind kind,
                       const std::vector<CellRef> &inputs) const {
  const auto at = handleOperandOf(kind);
  if (!at) return std::nullopt;
  return resolveCell(inputs, {}, cellReferences_, *at, core_.arena());
}

std::optional<DimRef>
VortexVM::groupDimensionOperand(const OpcodeKind kind,
                                const std::vector<CellRef> &inCells,
                                const std::size_t group) const {
  const auto &row = opcodeInfo(kind);
  if (!row.groupDimensionOperand || row.in.stride == 0) return std::nullopt;
  return resolveCell(inCells, {}, cellReferences_,
                     row.in.fixed + group * row.in.stride +
                         *row.groupDimensionOperand,
                     core_.arena());
}

std::optional<DimRef>
VortexVM::dimensionOperand(const OpcodeKind kind,
                           const std::vector<CellRef> &inCells,
                           const std::size_t nth) const {
  const auto &places = opcodeInfo(kind).dimensionOperands;
  if (nth >= places.size()) return std::nullopt;
  return resolveCell(inCells, {}, cellReferences_, places[nth], core_.arena());
}

CellValue VortexVM::inputValue(const CellRef input) const {
  if (isGroupsPort(input))
    throw std::invalid_argument(
        "private Groups port cannot be read as a scalar");
  if (streamSlots_.contains(input))
    throw std::invalid_argument("a stream register is not a scalar input");
  if (iteratorSlots_.contains(input))
    throw std::invalid_argument("an iterator register is not a scalar input");
  if (const auto resume = resumeValueForInput(input)) return *resume;
  // A reference cell is the value it is: read through it, an operand would be
  // the content of the cell it names.
  if (core_.referenceTarget(input)) {
    if (const auto held = core_.render(input)) return *held;
  }
  if (const auto reference = cellReferences_.find(input);
      reference != cellReferences_.end()) {
    if (reference->second && core_.arena().contains(*reference->second)) {
      return core_.render(*reference->second)
          .value_or(CellValue{static_cast<std::int64_t>(noCell)});
    }
    // An empty reference that holds the false of absentAnswer() reads as it.
    if (const auto held = core_.render(input);
        held && std::holds_alternative<bool>(*held))
      return *held;
    return static_cast<std::int64_t>(noCell);
  }
  return core_.render(input).value_or(
      CellValue{static_cast<std::int64_t>(noCell)});
}

ExecutionResult VortexVM::executeProbeLink(const CellRef opcode,
                                           std::vector<CellValue> &outputs) {
  const auto fail = [opcode](std::string message) {
    return ExecutionResult{.success       = false,
                           .failingClause = opcode,
                           .errorMessage  = std::move(message)};
  };
  try {
    const auto inputs = inputsOf(opcode);
    const auto slots  = outputsOf(opcode);
    if (!acceptsOperands(OpcodeKind::ProbeLink, inputs.size(), slots.size()))
      return fail("ProbeLink expects three inputs and one output");
    if (std::ranges::find(inputs, slots.front()) != inputs.end())
      return fail("ProbeLink output must not alias an input");
    if (isMemoized(opcode)) return fail("ProbeLink cannot be memoized");
    if (!core_.preconditionsOf(opcode).empty() ||
        !core_.postconditionsOf(opcode).empty())
      return fail("ProbeLink does not support pre/postconditions");

    const auto typed = [this](const CellRef slot) {
      return streamSlots_.contains(slot) || iteratorSlots_.contains(slot);
    };
    if (std::ranges::any_of(inputs, typed) || typed(slots.front()))
      return fail("ProbeLink requires scalar reference slots");
    if (std::ranges::any_of(
            inputs,
            [&](const CellRef slot) { return core_.hasPipeline(slot); }) ||
        core_.hasPipeline(slots.front()))
      return fail("ProbeLink does not support parameter pipelines");

    for (const CellRef slot : inputs)
      if (!core_.arena().contains(slot))
        return fail("ProbeLink input slot is missing");
    if (!core_.arena().contains(slots.front()))
      return fail("ProbeLink output slot is missing");

    if (cellReferences_.contains(inputs[2]))
      return fail("ProbeLink direction must be a scalar value");
    const auto dimension = dimensionOperand(OpcodeKind::ProbeLink, inputs);
    if (!dimension)
      return fail("ProbeLink dimension operand must be a dimension cell");
    const auto directionValue = core_.arena().asInt64(inputs[2]);
    if (!directionValue || (*directionValue != 1 && *directionValue != -1))
      return fail("ProbeLink direction must be exactly +1 or -1");

    const auto anchor =
        resolveCell(inputs, {}, cellReferences_, 0, core_.arena());
    core_.arena().consumeWork();
    const auto neighbor =
        anchor ? core_.arena().linkedMinting(
                     *anchor, *dimension,
                     *directionValue > 0 ? DimVector::POS : DimVector::NEG)
               : std::nullopt;
    outputs.emplace_back(neighbor
                             ? CellValue{static_cast<std::int64_t>(*neighbor)}
                             : absentAnswer());
    return {};
  } catch (const std::exception &error) {
    return fail(error.what()).causedBy(error);
  }
}

namespace {

// The shared shape checks of the two conversions; the refusal text names the
// opcode so a malformed graph is diagnosable from the message alone.
std::optional<std::string>
conversionShapeRefusal(const OpcodeKind kind,
                       const std::vector<CellRef> &inputs,
                       const std::vector<CellRef> &slots, const bool memoized,
                       const bool guarded, const bool typed, const bool piped) {
  const std::string_view name = opcodeInfo(kind).identifier;
  if (!acceptsOperands(kind, inputs.size(), slots.size()))
    return std::string{name} + " expects one input and one output";
  if (inputs.front() == slots.front())
    return std::string{name} + " output must not alias an input";
  if (memoized) return std::string{name} + " cannot be memoized";
  if (guarded)
    return std::string{name} + " does not support pre/postconditions";
  if (typed) return std::string{name} + " requires scalar reference slots";
  if (piped) return std::string{name} + " does not support parameter pipelines";
  return std::nullopt;
}

} // namespace

ExecutionResult VortexVM::executeCellOfInt(const CellRef opcode,
                                           std::vector<CellValue> &outputs) {
  const auto fail = [opcode](std::string message) {
    return ExecutionResult{.success       = false,
                           .failingClause = opcode,
                           .errorMessage  = std::move(message)};
  };
  try {
    const auto inputs = inputsOf(opcode);
    const auto slots  = outputsOf(opcode);
    const auto typed  = [this](const CellRef slot) {
      return streamSlots_.contains(slot) || iteratorSlots_.contains(slot);
    };
    const auto hasPipeline = [this](const CellRef slot) {
      return core_.hasPipeline(slot);
    };
    if (const auto refusal = conversionShapeRefusal(
            OpcodeKind::CellOfInt, inputs, slots, isMemoized(opcode),
            !core_.preconditionsOf(opcode).empty() ||
                !core_.postconditionsOf(opcode).empty(),
            std::ranges::any_of(inputs, typed) ||
                std::ranges::any_of(slots, typed),
            std::ranges::any_of(inputs, hasPipeline) ||
                std::ranges::any_of(slots, hasPipeline)))
      return fail(*refusal);
    if (!core_.arena().contains(inputs.front()))
      return fail("CellOfInt input slot is missing");
    if (!core_.arena().contains(slots.front()))
      return fail("CellOfInt output slot is missing");

    // A reference-carrying slot reads through to the cell it names, as
    // Value's output does, so an unwrapped box feeds this directly.
    auto operand = inputValue(inputs.front());
    // A reference already names its cell; the conversion is the identity on it.
    if (const auto *const named = std::get_if<CellReference>(&operand))
      operand = static_cast<std::int64_t>(named->cell);
    const auto *const number = std::get_if<std::int64_t>(&operand);
    if (number == nullptr) return fail("CellOfInt operand must be an Int64");
    if (*number < 0) return fail("CellOfInt operand is negative");
    if (static_cast<std::uint64_t>(*number) >
        std::numeric_limits<CellRef>::max())
      return fail("CellOfInt operand is outside the cell number range");

    core_.arena().consumeWork();
    // contains() also accepts an operation index inside a cell's history (a
    // SetLink on it), which is not the cell: two numbers would name one cell
    // and handle equality by number would break. Only the birth operation is
    // the cell's identity, so any other index is an absent cell. The result is
    // published through writeCellReferences: a reference when the cell exists,
    // noCell otherwise; an absent number is an answer, not a fault.
    const auto candidate = static_cast<CellRef>(*number);
    const auto slot      = core_.arena().slot(candidate);
    const bool canonical = slot && slot->birthOp == candidate;
    outputs.emplace_back(canonical ? CellValue{*number} : absentAnswer());
    return {};
  } catch (const std::exception &error) {
    return fail(error.what()).causedBy(error);
  }
}

ExecutionResult VortexVM::executeIntOfCell(const CellRef opcode,
                                           std::vector<CellValue> &outputs) {
  const auto fail = [opcode](std::string message) {
    return ExecutionResult{.success       = false,
                           .failingClause = opcode,
                           .errorMessage  = std::move(message)};
  };
  try {
    const auto inputs = inputsOf(opcode);
    const auto slots  = outputsOf(opcode);
    const auto typed  = [this](const CellRef slot) {
      return streamSlots_.contains(slot) || iteratorSlots_.contains(slot);
    };
    const auto hasPipeline = [this](const CellRef slot) {
      return core_.hasPipeline(slot);
    };
    if (const auto refusal = conversionShapeRefusal(
            OpcodeKind::IntOfCell, inputs, slots, isMemoized(opcode),
            !core_.preconditionsOf(opcode).empty() ||
                !core_.postconditionsOf(opcode).empty(),
            std::ranges::any_of(inputs, typed) ||
                std::ranges::any_of(slots, typed),
            std::ranges::any_of(inputs, hasPipeline) ||
                std::ranges::any_of(slots, hasPipeline)))
      return fail(*refusal);
    if (!core_.arena().contains(slots.front()))
      return fail("IntOfCell output slot is missing");
    // CellOfInt gets this from inputValue and writeCellReferences; IntOfCell
    // resolves its operand itself, so it asks here.
    if (isGroupsPort(inputs.front()) || isGroupsPort(slots.front()))
      return fail("IntOfCell cannot use a private Groups port");

    // A slot that carries a reference names its target; a bare slot is the
    // cell itself. An absent reference or a cell the arena does not hold is
    // not a cell, and there is no number to give it.
    const auto cell =
        resolveCell(inputs, {}, cellReferences_, 0, core_.arena());
    if (!cell) return fail("IntOfCell operand is not a cell in the arena");
    core_.arena().consumeWork();
    // Raw on purpose: the step writes it as a plain Int64 (not through
    // writeCellReferences), so the result is a number, not a reference.
    outputs.emplace_back(static_cast<std::int64_t>(*cell));
    return {};
  } catch (const std::exception &error) {
    return fail(error.what()).causedBy(error);
  }
}

ExecutionResult VortexVM::executeEpochOfCell(const CellRef opcode,
                                             std::vector<CellValue> &outputs) {
  const auto fail = [opcode](std::string message) {
    return ExecutionResult{.success       = false,
                           .failingClause = opcode,
                           .errorMessage  = std::move(message)};
  };
  try {
    const auto inputs = inputsOf(opcode);
    const auto slots  = outputsOf(opcode);
    const auto typed  = [this](const CellRef slot) {
      return streamSlots_.contains(slot) || iteratorSlots_.contains(slot);
    };
    const auto hasPipeline = [this](const CellRef slot) {
      return core_.hasPipeline(slot);
    };
    if (const auto refusal = conversionShapeRefusal(
            OpcodeKind::EpochOfCell, inputs, slots, isMemoized(opcode),
            !core_.preconditionsOf(opcode).empty() ||
                !core_.postconditionsOf(opcode).empty(),
            std::ranges::any_of(inputs, typed) ||
                std::ranges::any_of(slots, typed),
            std::ranges::any_of(inputs, hasPipeline) ||
                std::ranges::any_of(slots, hasPipeline)))
      return fail(*refusal);
    if (!core_.arena().contains(inputs.front()))
      return fail("EpochOfCell input slot is missing");
    if (!core_.arena().contains(slots.front()))
      return fail("EpochOfCell output slot is missing");
    if (isGroupsPort(inputs.front()) || isGroupsPort(slots.front()))
      return fail("EpochOfCell cannot use a private Groups port");

    // A slot that carries a reference names its target, absent or not; any
    // other slot is read as a cell number, so a cell holding neither is not
    // something this opcode takes.
    const auto input = inputs.front();
    std::optional<CellRef> cell;
    if (const auto reference = cellReferences_.find(input);
        reference != cellReferences_.end()) {
      if (reference->second && core_.arena().contains(*reference->second))
        cell = *reference->second;
    } else {
      const auto operand       = inputValue(input);
      const auto *const number = std::get_if<std::int64_t>(&operand);
      if (number == nullptr)
        return fail("EpochOfCell operand must be a cell reference or an Int64");
      if (*number >= 0 && static_cast<std::uint64_t>(*number) <=
                              std::numeric_limits<CellRef>::max()) {
        // Only the birth operation names a cell (see CellOfInt): another
        // index inside the cell's history is not it.
        const auto candidate = static_cast<CellRef>(*number);
        const auto slot      = core_.arena().slot(candidate);
        if (slot && slot->birthOp == candidate) cell = candidate;
      }
    }
    const auto epoch = cell ? core_.arena().epochOfCell(*cell) : std::nullopt;
    if (!epoch) return fail("EpochOfCell operand is not a cell in the arena");
    core_.arena().consumeWork();
    // Raw on purpose, as IntOfCell's answer is: a number, not a reference.
    outputs.emplace_back(static_cast<std::int64_t>(*epoch));
    return {};
  } catch (const std::exception &error) {
    return fail(error.what()).causedBy(error);
  }
}

ExecutionResult
VortexVM::executeMakeReference(const CellRef opcode,
                               std::vector<CellValue> &outputs) {
  const auto fail = [opcode](std::string message) {
    return ExecutionResult{.success       = false,
                           .failingClause = opcode,
                           .errorMessage  = std::move(message)};
  };
  try {
    const auto inputs = inputsOf(opcode);
    const auto slots  = outputsOf(opcode);
    const auto typed  = [this](const CellRef slot) {
      return streamSlots_.contains(slot) || iteratorSlots_.contains(slot);
    };
    const auto hasPipeline = [this](const CellRef slot) {
      return core_.hasPipeline(slot);
    };
    if (const auto refusal = conversionShapeRefusal(
            OpcodeKind::MakeReference, inputs, slots, isMemoized(opcode),
            !core_.preconditionsOf(opcode).empty() ||
                !core_.postconditionsOf(opcode).empty(),
            std::ranges::any_of(inputs, typed) ||
                std::ranges::any_of(slots, typed),
            std::ranges::any_of(inputs, hasPipeline) ||
                std::ranges::any_of(slots, hasPipeline)))
      return fail(*refusal);
    if (!core_.arena().contains(slots.front()))
      return fail("MakeReference output slot is missing");
    if (isGroupsPort(inputs.front()) || isGroupsPort(slots.front()))
      return fail("MakeReference cannot use a private Groups port");
    // The operand is a cell, read as the cell it is or the one a reference
    // slot names; a number held in a scalar is never taken for a cell, which
    // is what keeps a constant from naming a cell by number.
    const auto target =
        resolveCell(inputs, {}, cellReferences_, 0, core_.arena());
    if (!target)
      return fail("MakeReference operand is not a cell in the arena");
    core_.arena().consumeWork();
    const auto made = core_.makeReference(*target);
    if (!made) return fail("MakeReference operand is not a cell in the arena");
    outputs.emplace_back(static_cast<std::int64_t>(*made));
    return {};
  } catch (const std::exception &error) {
    return fail(error.what()).causedBy(error);
  }
}

ExecutionResult
VortexVM::executeCellOfReference(const CellRef opcode,
                                 std::vector<CellValue> &outputs) {
  const auto fail = [opcode](std::string message) {
    return ExecutionResult{.success       = false,
                           .failingClause = opcode,
                           .errorMessage  = std::move(message)};
  };
  try {
    const auto inputs = inputsOf(opcode);
    const auto slots  = outputsOf(opcode);
    const auto typed  = [this](const CellRef slot) {
      return streamSlots_.contains(slot) || iteratorSlots_.contains(slot);
    };
    const auto hasPipeline = [this](const CellRef slot) {
      return core_.hasPipeline(slot);
    };
    if (const auto refusal = conversionShapeRefusal(
            OpcodeKind::CellOfReference, inputs, slots, isMemoized(opcode),
            !core_.preconditionsOf(opcode).empty() ||
                !core_.postconditionsOf(opcode).empty(),
            std::ranges::any_of(inputs, typed) ||
                std::ranges::any_of(slots, typed),
            std::ranges::any_of(inputs, hasPipeline) ||
                std::ranges::any_of(slots, hasPipeline)))
      return fail(*refusal);
    if (!core_.arena().contains(slots.front()))
      return fail("CellOfReference output slot is missing");
    if (isGroupsPort(inputs.front()) || isGroupsPort(slots.front()))
      return fail("CellOfReference cannot use a private Groups port");
    const auto holder =
        resolveCell(inputs, {}, cellReferences_, 0, core_.arena());
    if (!holder)
      return fail("CellOfReference operand is not a cell in the arena");
    const auto named = core_.referenceTarget(*holder);
    if (!named) return fail("CellOfReference operand is not a reference cell");
    core_.arena().consumeWork();
    // A reference whose cell was released answers the absent reference, as an
    // unknown number does for CellOfInt: whether it is fresh is
    // FreshnessOfCell's question, and the holder asks it.
    outputs.emplace_back(core_.arena().contains(*named)
                             ? static_cast<std::int64_t>(*named)
                             : static_cast<std::int64_t>(noCell));
    return {};
  } catch (const std::exception &error) {
    return fail(error.what()).causedBy(error);
  }
}

ExecutionResult
VortexVM::executeFreshnessOfCell(const CellRef opcode,
                                 std::vector<CellValue> &outputs) {
  const auto fail = [opcode](std::string message) {
    return ExecutionResult{.success       = false,
                           .failingClause = opcode,
                           .errorMessage  = std::move(message)};
  };
  try {
    const auto inputs = inputsOf(opcode);
    const auto slots  = outputsOf(opcode);
    if (!acceptsOperands(OpcodeKind::FreshnessOfCell, inputs.size(),
                         slots.size()))
      return fail("FreshnessOfCell expects two inputs and one output");
    if (std::ranges::find(inputs, slots.front()) != inputs.end())
      return fail("FreshnessOfCell output must not alias an input");
    if (isMemoized(opcode)) return fail("FreshnessOfCell cannot be memoized");
    if (!core_.preconditionsOf(opcode).empty() ||
        !core_.postconditionsOf(opcode).empty())
      return fail("FreshnessOfCell does not support pre/postconditions");
    const auto typed = [this](const CellRef slot) {
      return streamSlots_.contains(slot) || iteratorSlots_.contains(slot);
    };
    if (std::ranges::any_of(inputs, typed) || typed(slots.front()))
      return fail("FreshnessOfCell requires scalar reference slots");
    if (std::ranges::any_of(
            inputs,
            [this](const CellRef slot) { return core_.hasPipeline(slot); }) ||
        core_.hasPipeline(slots.front()))
      return fail("FreshnessOfCell does not support parameter pipelines");
    if (!core_.arena().contains(slots.front()))
      return fail("FreshnessOfCell output slot is missing");
    if (std::ranges::any_of(
            inputs,
            [this](const CellRef slot) { return isGroupsPort(slot); }) ||
        isGroupsPort(slots.front()))
      return fail("FreshnessOfCell cannot use a private Groups port");

    // An absent cell and an absent witness are answers, not faults: the
    // arena's rule names what each means, and the routine refuses by that name.
    const auto named =
        resolveCell(inputs, {}, cellReferences_, 0, core_.arena());
    const auto box = resolveCell(inputs, {}, cellReferences_, 1, core_.arena());
    core_.arena().consumeWork();
    const auto outcome = named ? core_.arena().freshness(*named, box)
                               : ArenaManifold::Freshness::NoCell;
    outputs.emplace_back(std::string{ArenaManifold::toString(outcome)});
    return {};
  } catch (const std::exception &error) {
    return fail(error.what()).causedBy(error);
  }
}

bool VortexVM::chargeCycle() noexcept {
  if (cycleRoom_ && cycleSurcharge_ >= *cycleRoom_) return false;
  ++cycleSurcharge_;
  ++totalCycles_;
  return true;
}

ExecutionResult VortexVM::executeShapeHolds(const CellRef opcode,
                                            std::vector<CellValue> &outputs) {
  const auto fail = [opcode](std::string message) {
    return ExecutionResult{.success       = false,
                           .failingClause = opcode,
                           .errorMessage  = std::move(message)};
  };
  try {
    // The candidate, the shape handle's number and the three ceilings.
    const auto inputs = inputsOf(opcode);
    const auto slots  = outputsOf(opcode);
    if (!acceptsOperands(OpcodeKind::ShapeHolds, inputs.size(), slots.size()) ||
        !outputs.empty())
      return fail("ShapeHolds expects a candidate, a shape handle, the rule, "
                  "depth and path-step ceilings, and one output");
    if (std::ranges::find(inputs, slots.front()) != inputs.end())
      return fail("ShapeHolds output must not alias an input");
    if (isMemoized(opcode)) return fail("ShapeHolds cannot be memoized");
    if (!core_.preconditionsOf(opcode).empty() ||
        !core_.postconditionsOf(opcode).empty())
      return fail("ShapeHolds does not support pre/postconditions");
    const auto typed = [this](const CellRef slot) {
      return streamSlots_.contains(slot) || iteratorSlots_.contains(slot);
    };
    if (std::ranges::any_of(inputs, typed) || typed(slots.front()))
      return fail("ShapeHolds requires scalar reference slots");
    if (std::ranges::any_of(
            inputs,
            [&](const CellRef slot) { return core_.hasPipeline(slot); }) ||
        core_.hasPipeline(slots.front()))
      return fail("ShapeHolds does not support parameter pipelines");
    auto &arena = core_.arena();
    for (const CellRef slot : inputs)
      if (!arena.contains(slot))
        return fail("ShapeHolds input slot is missing");
    if (!arena.contains(slots.front()))
      return fail("ShapeHolds output slot is missing");

    const auto candidate = resolveCell(inputs, {}, cellReferences_, 0, arena);
    if (!candidate) return fail("ShapeHolds candidate is not a cell reference");
    const auto integerAt =
        [&](const std::size_t at) -> std::optional<std::int64_t> {
      if (cellReferences_.contains(inputs[at])) return std::nullopt;
      const auto value = inputValue(inputs[at]);
      if (const auto *held = std::get_if<std::int64_t>(&value)) return *held;
      return std::nullopt;
    };
    const auto handle = handleCellOf(OpcodeKind::ShapeHolds, inputs);
    const auto count = [&](const std::size_t at) -> std::optional<std::size_t> {
      const auto value = integerAt(at);
      if (!value || *value < 0) return std::nullopt;
      return static_cast<std::size_t>(*value);
    };
    const auto maxRules = count(2);
    const auto maxDepth = count(3);
    const auto maxSteps = count(4);
    if (!handle)
      return fail("VQL a handle operand that is not a shape handle: it names "
                  "no cell of this arena (ShapeHolds takes the shape's own "
                  "cell)");
    if (!maxRules || !maxDepth || !maxSteps)
      return fail("ShapeHolds's ceilings must be non-negative Int64 values");
    const auto shapeDims = xanadu::vql::findShapeDimensions(core_);
    const auto pathDims  = xanadu::vql::findPathDimensions(core_);
    if (!shapeDims || !pathDims)
      return fail("VQL a shape handle was tested but no shape was ever made "
                  "here");

    const xanadu::vql::ShapeLimits limits{.maxRules     = *maxRules,
                                          .maxDepth     = *maxDepth,
                                          .maxPathSteps = *maxSteps};
    // The same planner VqlMaskProbe uses, so a wildcard or exact test cannot
    // disagree with the compiled predicate about which links a mask removes.
    const auto probe =
        [this](const CellRef owner, const bool defaultKeep,
               const std::span<const xanadu::vql::ShapeMaskRule> rules)
        -> std::expected<bool, std::string> {
      std::unordered_map<DimRef, std::uint8_t> table;
      table.reserve(rules.size());
      for (const auto &rule : rules) table.emplace(rule.dimension, rule.keep);
      const auto plan =
          planMaskRemovalsFor("ShapeHolds", owner, defaultKeep, table, true);
      if (!plan) return std::unexpected{plan.error().message};
      return !plan->removals.empty();
    };
    // One cycle per rule read, nested rules and path steps included, so the
    // run's cycle budget bounds the evaluation as it bounds every other opcode.
    bool spent        = false;
    const auto charge = [&] {
      if (chargeCycle()) return true;
      spent = true;
      return false;
    };
    const auto answer =
        xanadu::vql::shapeHolds(core_, *shapeDims, *pathDims, *candidate,
                                *handle, limits, probe, charge);
    if (spent)
      return ExecutionResult::budgetFailure(std::string{maxCyclesMessage});
    if (!answer) return fail(answer.error());
    outputs.emplace_back(*answer);
    return {};
  } catch (const std::exception &error) {
    return fail(error.what()).causedBy(error);
  }
}

VortexVM *VortexVM::setRelationProvider(std::string relation,
                                        RelationProvider provider) {
  if (provider)
    relationProviders_.insert_or_assign(std::move(relation),
                                        std::move(provider));
  else
    relationProviders_.erase(relation);
  return this;
}

ExecutionResult VortexVM::executeRelationNext(const CellRef opcode) {
  const auto fail = [opcode](std::string message) {
    return ExecutionResult{.success       = false,
                           .failingClause = opcode,
                           .errorMessage  = std::move(message)};
  };
  // Inputs are the relation, the position, the scan bound, then the goal's
  // arguments; outputs are found, the next position, the bound, then one
  // answer cell per argument.
  constexpr auto kind            = OpcodeKind::RelationNext;
  const std::size_t fixedInputs  = opcodeInfo(kind).in.fixed;
  const std::size_t fixedOutputs = opcodeInfo(kind).out.fixed;
  try {
    const auto inputs = inputsOf(opcode);
    const auto slots  = outputsOf(opcode);
    if (inputs.size() < fixedInputs)
      return fail("RelationNext expects a relation, a position, a limit and "
                  "the goal arguments");
    const std::size_t arity = inputs.size() - fixedInputs;
    if (slots.size() != fixedOutputs + arity)
      return fail("RelationNext expects found, position and limit outputs "
                  "plus one answer slot per argument");
    if (std::ranges::any_of(slots, [&](const CellRef slot) {
          return std::ranges::find(inputs, slot) != inputs.end();
        }))
      return fail("RelationNext outputs must not alias an input");
    if (isMemoized(opcode)) return fail("RelationNext cannot be memoized");
    if (!core_.preconditionsOf(opcode).empty() ||
        !core_.postconditionsOf(opcode).empty())
      return fail("RelationNext does not support pre/postconditions");
    const auto typed = [this](const CellRef slot) {
      return streamSlots_.contains(slot) || iteratorSlots_.contains(slot);
    };
    if (std::ranges::any_of(inputs, typed) || std::ranges::any_of(slots, typed))
      return fail("RelationNext requires scalar reference slots");
    const auto pipelined = [this](const CellRef slot) {
      return core_.hasPipeline(slot);
    };
    if (std::ranges::any_of(inputs, pipelined) ||
        std::ranges::any_of(slots, pipelined))
      return fail("RelationNext does not support parameter pipelines");
    for (const CellRef slot : inputs)
      if (!core_.arena().contains(slot))
        return fail("RelationNext input slot is missing");
    for (const CellRef slot : slots)
      if (!core_.arena().contains(slot))
        return fail("RelationNext output slot is missing");

    const auto relation            = inputValue(inputs[0]);
    const auto *const relationName = std::get_if<std::string>(&relation);
    if (relationName == nullptr || relationName->empty())
      return fail("RelationNext relation must be non-empty text");
    const auto position             = inputValue(inputs[1]);
    const auto limit                = inputValue(inputs[2]);
    const auto *const positionValue = std::get_if<std::int64_t>(&position);
    const auto *const limitValue    = std::get_if<std::int64_t>(&limit);
    if (positionValue == nullptr || limitValue == nullptr)
      return fail("RelationNext position and limit must be Int64 values");
    const auto registered = relationProviders_.find(*relationName);
    if (registered == relationProviders_.end())
      return fail("RelationNext: no relation provider is registered for '" +
                  *relationName + "'");
    // A copy: the provider may legitimately replace itself, which would
    // destroy the function this call is running inside.
    const RelationProvider provider = registered->second;

    std::vector<CellRef> arguments;
    arguments.reserve(arity);
    for (std::size_t i = 0; i < arity; ++i) {
      const auto argument = resolveCell(inputs, {}, cellReferences_,
                                        fixedInputs + i, core_.arena());
      if (!argument)
        return fail("RelationNext argument " + std::to_string(i) +
                    " does not name an arena cell");
      arguments.push_back(*argument);
    }

    core_.arena().consumeWork();
    zigzag::ArenaSavepoint savepoint(core_.arena());
    struct ProviderScope {
      bool &flag;
      explicit ProviderScope(bool &active) : flag(active) { flag = true; }
      ~ProviderScope() { flag = false; }
    };
    std::expected<std::optional<RelationAnswer>, std::string> result;
    {
      ProviderScope scope(relationProviderActive_);
      result = provider(RelationQuery{.relation  = *relationName,
                                      .position  = *positionValue,
                                      .limit     = *limitValue,
                                      .arguments = arguments,
                                      .arena     = core_.arena()});
    }
    if (!result) return fail("RelationNext: " + result.error());
    if (*result && (*result)->answers.size() != arity)
      return fail("RelationNext provider for '" + *relationName +
                  "' returned " + std::to_string((*result)->answers.size()) +
                  " answers for " + std::to_string(arity) + " arguments");
    if (*result)
      for (const CellRef answer : (*result)->answers)
        if (!core_.arena().contains(answer))
          return fail("RelationNext provider for '" + *relationName +
                      "' returned a cell the arena does not hold");

    // Publishing is all-or-nothing: the savepoint undoes the value writes on
    // any failure below, and this restores the reference entries it erases.
    struct SavedReference {
      CellRef slot;
      bool had;
      std::optional<CellRef> target;
    };
    std::vector<SavedReference> saved;
    saved.reserve(slots.size());
    for (const CellRef slot : slots) {
      const auto found = cellReferences_.find(slot);
      saved.push_back(
          {slot, found != cellReferences_.end(),
           found != cellReferences_.end() ? found->second : std::nullopt});
    }
    const auto restoreReferences = [&] {
      for (const auto &entry : saved) {
        if (entry.had)
          cellReferences_[entry.slot] = entry.target;
        else
          cellReferences_.erase(entry.slot);
      }
    };

    const bool found = result->has_value();
    const std::int64_t nextPosition =
        found ? (*result)->nextPosition : *positionValue;
    const std::int64_t nextLimit = found ? (*result)->limit : *limitValue;
    const auto writeScalar = [&](const CellRef slot, const CellValue &value) {
      clearTypedRegister(slot);
      cellReferences_.erase(slot);
      WriteFault fault = WriteFault::None;
      std::ignore      = core_.writeValue(slot, 0, std::nullopt, value, &fault);
      return fault != WriteFault::OpcodeKind;
    };
    if (!writeScalar(slots[0], CellValue{found}) ||
        !writeScalar(slots[1], CellValue{nextPosition}) ||
        !writeScalar(slots[2], CellValue{nextLimit})) {
      restoreReferences();
      return fail("P15: write to a registered opcode cell refused (kind "
                  "immutability)");
    }
    // Exhaustion publishes absent references, so a graph that reads an answer
    // slot after a failed lookup sees no cell instead of a stale one.
    std::vector<CellValue> answers;
    answers.reserve(arity);
    for (std::size_t i = 0; i < arity; ++i)
      answers.emplace_back(
          static_cast<std::int64_t>(found ? (*result)->answers[i] : noCell));
    try {
      writeCellReferences(std::span(slots).subspan(fixedOutputs), answers);
    } catch (...) {
      restoreReferences();
      throw;
    }
    savepoint.commit();
    return {};
  } catch (const std::exception &error) {
    return fail(error.what()).causedBy(error);
  }
}

std::expected<VortexVM::MaskPlan, Refusal>
VortexVM::planMaskRemovals(const OpcodeKind kind,
                           const std::vector<CellRef> &inputs,
                           const bool alwaysSkipStoreRefIndex) {
  const std::string_view name = opcodeInfo(kind).identifier;
  const auto fail             = [name](const std::string_view message) {
    return std::unexpected(
        Refusal{std::string{name} + " " + std::string{message}, std::nullopt});
  };
  try {
    auto &arena = core_.arena();
    if ((inputs.size() - 2) / 2 > projectionLimits_.maxRules)
      return fail("rule limit exceeded");
    for (const auto slot : inputs)
      if (!arena.contains(slot)) return fail("input slot is missing");

    const auto owner = resolveCell(inputs, {}, cellReferences_, 0, arena);
    if (!owner) return fail("owner is not a cell reference");
    if (arena.isQuoteOccurrence(*owner))
      return fail("does not support quote occurrences");
    if (cellReferences_.contains(inputs[1]))
      return fail("default must be a Boolean scalar");
    const auto defaultKeep = arena.asBool(inputs[1]);
    if (!defaultKeep) return fail("default must be Boolean");

    std::unordered_map<DimRef, std::uint8_t> rules;
    rules.reserve((inputs.size() - 2) / 2);
    for (std::size_t index = 2; index < inputs.size(); index += 2) {
      arena.consumeWork();
      if (cellReferences_.contains(inputs[index + 1]))
        return fail("mask must be a scalar value");
      const auto dimension = groupDimensionOperand(
          kind, inputs,
          (index - opcodeInfo(kind).in.fixed) / opcodeInfo(kind).in.stride);
      if (!dimension) return fail("dimension must be a dimension cell");
      const auto rawBits = arena.asInt64(inputs[index + 1]);
      if (!rawBits || *rawBits < 0 || *rawBits > 3)
        return fail("keep bits must be in the range 0..3");
      if (!rules.emplace(*dimension, static_cast<std::uint8_t>(*rawBits))
               .second)
        return fail("dimensions must be unique");
    }

    return planMaskRemovalsFor(name, *owner, *defaultKeep, rules,
                               alwaysSkipStoreRefIndex);
  } catch (const std::exception &error) {
    return std::unexpected(Refusal{error.what(), faultOf(error)});
  }
}

std::expected<VortexVM::MaskPlan, Refusal> VortexVM::planMaskRemovalsFor(
    const std::string_view name, const CellRef ownerCell,
    const bool keepDefault,
    const std::unordered_map<DimRef, std::uint8_t> &rules,
    const bool alwaysSkipStoreRefIndex) {
  const auto fail = [name](const std::string_view message) {
    return std::unexpected(
        Refusal{std::string{name} + " " + std::string{message}, std::nullopt});
  };
  // A spent limit is a budget refusal whichever opcode asked.
  const auto exceeded = [name](const std::string_view message) {
    return std::unexpected(Refusal{
        std::string{name} + " " + std::string{message}, FaultKind::Budget});
  };
  try {
    auto &arena            = core_.arena();
    const auto owner       = std::optional<CellRef>{ownerCell};
    const auto defaultKeep = std::optional<bool>{keepDefault};
    if (arena.isQuoteOccurrence(*owner))
      return fail("does not support quote occurrences");
    const auto foreignOwner = arena.foreignOf(*owner);
    std::vector<MaskRemoval> removals;
    const auto foreignIndexDimension =
        foreignOwner.has_value() ? arena.storeRefsDimension(foreignOwner->space)
                                 : std::nullopt;
    const auto planRow = [&](const DimRef dimension,
                             const std::optional<EffectiveLinkNeighbor> &pos,
                             const std::optional<EffectiveLinkNeighbor> &neg) {
      arena.consumeWork();
      if (!arena.contains(dimension)) {
        throw std::logic_error(std::string{name} +
                               " encountered an unmapped local dimension");
      }
      const auto rule          = rules.find(dimension);
      const auto planDirection = [&](const DimVector direction,
                                     const auto &neighbor,
                                     const std::uint8_t bit) {
        if (!neighbor) return;
        arena.consumeWork();
        if (foreignOwner.has_value() && foreignIndexDimension &&
            dimension == *foreignIndexDimension && rule == rules.end() &&
            (alwaysSkipStoreRefIndex || !rules.empty())) {
          // Wildcard mask on a store proxy preserves the internal store-ref
          // index dimension. A probe never counts it, rules or not: every
          // proxy carries that bookkeeping link, so counting it would make
          // `{}` false on a cell with no user links.
          return;
        }
        const bool keep =
            rule != rules.end() ? (rule->second & bit) != 0 : *defaultKeep;
        if (!keep) removals.push_back({dimension, direction});
      };
      planDirection(DimVector::POS, pos, 1);
      planDirection(DimVector::NEG, neg, 2);
    };

    if (foreignOwner.has_value()) {
      if (projectionLimits_.maxLinksPerOwner == 0 ||
          projectionLimits_.maxLinksPerOwner >
              std::numeric_limits<std::size_t>::max() / 2) {
        return fail("directed endpoint limit is invalid");
      }
      const auto projected = arena.snapshotLinks(
          *owner,
          zigzag::EffectiveLinkLimits{
              .maxCandidates = projectionLimits_.maxSnapshotCandidates,
              .maxLinks      = 2 * projectionLimits_.maxLinksPerOwner,
              .maxWork       = projectionLimits_.maxSnapshotWork},
          zigzag::DimensionDirectory{.head = core_.dims().dims,
                                     .axis = core_.dims().dims});
      if (!projected) {
        switch (projected.error()) {
        case zigzag::EffectiveLinkRefusal::UnknownOwner:
          return fail("effective-link owner is unavailable");
        case zigzag::EffectiveLinkRefusal::UnmappedDimension:
          return fail("encountered an unmapped foreign dimension");
        case zigzag::EffectiveLinkRefusal::AmbiguousDimension:
          return fail("foreign dimension mapping is ambiguous");
        case zigzag::EffectiveLinkRefusal::NameResolutionRequired:
          return fail("requires explicit foreign dimension mappings");
        case zigzag::EffectiveLinkRefusal::LimitExceeded:
          return exceeded("effective-link snapshot limit exceeded");
        case zigzag::EffectiveLinkRefusal::InvalidDimensionDirectory:
          return fail("Vortex dimension directory is invalid");
        }
      }
      if (projected->size() > projectionLimits_.maxLinksPerOwner)
        return exceeded("owner link limit exceeded");
      for (const auto &row : *projected) {
        planRow(row.dim, row.pos, row.neg);
      }
    } else {
      const auto links = arena.dimensionsOf(*owner);
      if (links.size() > projectionLimits_.maxLinksPerOwner)
        return exceeded("owner link limit exceeded");
      const std::vector<DimLink> snapshot(links.begin(), links.end());
      for (const auto &link : snapshot) {
        const auto asNeighbor = [](const std::optional<CellRef> neighbor)
            -> std::optional<EffectiveLinkNeighbor> {
          if (!neighbor) return std::nullopt;
          return EffectiveLinkNeighbor{*neighbor};
        };
        planRow(link.dim, asNeighbor(link.neighbor(DimVector::POS)),
                asNeighbor(link.neighbor(DimVector::NEG)));
      }
    }

    return MaskPlan{.owner        = *owner,
                    .foreignSpace = foreignOwner
                                        ? std::optional{foreignOwner->space}
                                        : std::nullopt,
                    .removals     = std::move(removals)};
  } catch (const std::exception &error) {
    return std::unexpected(Refusal{error.what(), faultOf(error)});
  }
}

ExecutionResult VortexVM::executeVqlMaskLinks(const CellRef opcode,
                                              std::vector<CellValue> &outputs) {
  const auto fail = [opcode](std::string message) {
    return ExecutionResult{.success       = false,
                           .failingClause = opcode,
                           .errorMessage  = std::move(message)};
  };
  try {
    const auto inputs = inputsOf(opcode);
    if (!acceptsOperands(OpcodeKind::VqlMaskLinks, inputs.size(),
                         outputsOf(opcode).size()) ||
        !outputs.empty())
      return fail("VqlMaskLinks expects owner, default, and dimension/mask "
                  "pairs with no outputs");
    if (isMemoized(opcode)) return fail("VqlMaskLinks cannot be memoized");
    if (!core_.preconditionsOf(opcode).empty() ||
        !core_.postconditionsOf(opcode).empty())
      return fail("VqlMaskLinks does not support pre/postconditions");
    if (std::ranges::any_of(inputs, [&](const CellRef slot) {
          return streamSlots_.contains(slot) || iteratorSlots_.contains(slot);
        }))
      return fail("VqlMaskLinks requires scalar reference slots");
    if (std::ranges::any_of(inputs, [&](const CellRef slot) {
          return core_.hasPipeline(slot);
        }))
      return fail("VqlMaskLinks does not support parameter pipelines");

    const auto plan = planMaskRemovals(OpcodeKind::VqlMaskLinks, inputs, false);
    if (!plan) return ExecutionResult::refused(plan.error(), opcode);
    if (const auto refusal = removeMaskedLinks("VqlMaskLinks", *plan))
      return ExecutionResult::refused(*refusal, opcode);
    return {};
  } catch (const std::exception &error) {
    return fail(error.what()).causedBy(error);
  }
}

std::optional<Refusal> VortexVM::removeMaskedLinks(const std::string_view name,
                                                   const MaskPlan &plan) {
  const auto fail = [name](const std::string_view message,
                           const std::optional<FaultKind> kind = std::nullopt) {
    return std::optional<Refusal>{
        Refusal{std::string{name} + " " + std::string{message}, kind}};
  };
  try {
    auto &arena             = core_.arena();
    const auto &owner       = plan.owner;
    const auto &removals    = plan.removals;
    const auto foreignOwner = plan.foreignSpace;

    // The proxy map and this rank's tail cache must remain in agreement. Until
    // unlink maintains that cache, reject the exact index axis before writes.
    if (foreignOwner.has_value() && !removals.empty()) {
      std::size_t preflightWork = 0;
      if (preflightWork >= projectionLimits_.maxSnapshotWork) {
        return fail("store-ref index preflight limit exceeded",
                    FaultKind::Budget);
      }
      preflightWork++;
      arena.consumeWork();
      const auto indexDimension = arena.storeRefsDimension(*foreignOwner);
      if (!indexDimension) {
        return fail("store-ref index identity is unavailable");
      }
      for (const auto &removal : removals) {
        if (preflightWork >= projectionLimits_.maxSnapshotWork) {
          return fail("store-ref index preflight limit exceeded",
                      FaultKind::Budget);
        }
        preflightWork++;
        arena.consumeWork();
        if (removal.dimension == *indexDimension) {
          return fail("cannot remove an internal store-ref index link");
        }
      }
    }

    // Fuel is charged during the complete read/preflight pass above. The
    // savepoint then makes reciprocal edge changes all-or-nothing on refusal.
    zigzag::ArenaSavepoint savepoint(arena);
    for (const auto &removal : removals)
      zigzag::expectWritten(
          arena.unlink(owner, removal.dimension, removal.direction));
    savepoint.commit();
    return std::nullopt;
  } catch (const std::exception &error) {
    return Refusal{error.what(), faultOf(error)};
  }
}

// Polarity: the result is true when the mask is NOT satisfied, that is when at
// least one present link of the owner would be removed. A shape predicate holds
// exactly when this answer is false, so `{}` is "keep nothing" probing false.
ExecutionResult VortexVM::executeVqlMaskProbe(const CellRef opcode,
                                              std::vector<CellValue> &outputs) {
  const auto fail = [opcode](std::string message) {
    return ExecutionResult{.success       = false,
                           .failingClause = opcode,
                           .errorMessage  = std::move(message)};
  };
  try {
    const auto inputs = inputsOf(opcode);
    const auto slots  = outputsOf(opcode);
    if (!acceptsOperands(OpcodeKind::VqlMaskProbe, inputs.size(),
                         slots.size()) ||
        !outputs.empty())
      return fail("VqlMaskProbe expects owner, default, dimension/mask pairs "
                  "and one output");
    if (std::ranges::find(inputs, slots.front()) != inputs.end())
      return fail("VqlMaskProbe output must not alias an input");
    if (isMemoized(opcode)) return fail("VqlMaskProbe cannot be memoized");
    if (!core_.preconditionsOf(opcode).empty() ||
        !core_.postconditionsOf(opcode).empty())
      return fail("VqlMaskProbe does not support pre/postconditions");
    const auto typed = [this](const CellRef slot) {
      return streamSlots_.contains(slot) || iteratorSlots_.contains(slot);
    };
    if (std::ranges::any_of(inputs, typed) || typed(slots.front()))
      return fail("VqlMaskProbe requires scalar reference slots");
    if (std::ranges::any_of(
            inputs,
            [&](const CellRef slot) { return core_.hasPipeline(slot); }) ||
        core_.hasPipeline(slots.front()))
      return fail("VqlMaskProbe does not support parameter pipelines");
    if (!core_.arena().contains(slots.front()))
      return fail("VqlMaskProbe output slot is missing");

    // The same planner as VqlMaskLinks, so the probe and the mask cannot
    // disagree about which links a mask would remove.
    const auto plan = planMaskRemovals(OpcodeKind::VqlMaskProbe, inputs, true);
    if (!plan) return ExecutionResult::refused(plan.error(), opcode);
    outputs.emplace_back(!plan->removals.empty());
    return {};
  } catch (const std::exception &error) {
    return fail(error.what()).causedBy(error);
  }
}

ExecutionResult
VortexVM::executeVqlFieldProbe(const CellRef opcode,
                               std::vector<CellValue> &outputs) {
  const auto fail = [opcode](std::string message) {
    return ExecutionResult{.success       = false,
                           .failingClause = opcode,
                           .errorMessage  = std::move(message)};
  };
  try {
    const auto inputs = inputsOf(opcode);
    const auto slots  = outputsOf(opcode);
    if (!acceptsOperands(OpcodeKind::VqlFieldProbe, inputs.size(),
                         slots.size()))
      return fail("VqlFieldProbe expects owner, dimension name, direction, and "
                  "one output");
    if (std::ranges::find(inputs, slots.front()) != inputs.end())
      return fail("VqlFieldProbe output must not alias an input");
    if (isMemoized(opcode)) return fail("VqlFieldProbe cannot be memoized");
    if (!core_.preconditionsOf(opcode).empty() ||
        !core_.postconditionsOf(opcode).empty())
      return fail("VqlFieldProbe does not support pre/postconditions");

    const auto typed = [this](const CellRef slot) {
      return streamSlots_.contains(slot) || iteratorSlots_.contains(slot);
    };
    if (std::ranges::any_of(inputs, typed) || typed(slots.front()))
      return fail("VqlFieldProbe requires scalar reference slots");
    if (std::ranges::any_of(
            inputs,
            [&](const CellRef slot) { return core_.hasPipeline(slot); }) ||
        core_.hasPipeline(slots.front()))
      return fail("VqlFieldProbe does not support parameter pipelines");
    for (const CellRef slot : inputs) {
      if (!core_.arena().contains(slot))
        return fail("VqlFieldProbe input slot is missing");
    }
    if (!core_.arena().contains(slots.front()))
      return fail("VqlFieldProbe output slot is missing");

    if (cellReferences_.contains(inputs[1]) ||
        cellReferences_.contains(inputs[2]))
      return fail("VqlFieldProbe name and direction must be scalar values");
    if (core_.arena().valueKindOf(inputs[1]) != xanadu::ValueKind::None)
      return fail("VqlFieldProbe dimension name must be text");
    const auto direction = core_.arena().asInt64(inputs[2]);
    if (!direction || (*direction != 1 && *direction != -1))
      return fail("VqlFieldProbe direction must be exactly +1 or -1");

    const xanadu::vql::ContractDescriptorLimits limits{};
    const auto fragments = core_.arena().contentOf(inputs[1]);
    if (fragments.size() > limits.maxBytes)
      return fail("VqlFieldProbe dimension name has too many text fragments");
    std::size_t nameBytes = 0;
    for (const auto &fragment : fragments) {
      core_.arena().consumeWork();
      if (fragment.length > limits.maxBytes - nameBytes)
        return fail("VqlFieldProbe dimension name exceeds the text limit");
      nameBytes += static_cast<std::size_t>(fragment.length);
    }
    for (std::size_t byte = 0; byte < nameBytes; ++byte)
      core_.arena().consumeWork();
    const std::string name = core_.arena().textOf(inputs[1]);
    if (name.empty()) return fail("VqlFieldProbe dimension name is empty");

    const auto owner =
        resolveCell(inputs, {}, cellReferences_, 0, core_.arena());
    zigzag::ArenaSavepoint savepoint(core_.arena());
    xanadu::MultiStoreCoordinator fallback(core_);
    auto &coordinator = contractCoordinator_ ? *contractCoordinator_ : fallback;
    const auto dimension = coordinator.resolveDimension(name);
    const auto neighbor =
        owner ? core_.arena().linkedMinting(*owner, dimension,
                                            *direction > 0 ? DimVector::POS
                                                           : DimVector::NEG)
              : std::nullopt;
    const std::vector<CellValue> reference{
        neighbor ? CellValue{static_cast<std::int64_t>(*neighbor)}
                 : absentAnswer()};
    const auto outputSlot = slots.front();
    const auto prior      = cellReferences_.find(outputSlot);
    const bool hadPrior   = prior != cellReferences_.end();
    const std::optional<CellRef> priorReference =
        hadPrior ? prior->second : std::nullopt;
    try {
      writeCellReferences(slots, reference, false,
                          answersAbsent(OpcodeKind::VqlFieldProbe));
      outputs.emplace_back(reference.front());
    } catch (...) {
      if (hadPrior) {
        if (const auto found = cellReferences_.find(outputSlot);
            found != cellReferences_.end()) {
          found->second = priorReference;
        }
      } else {
        cellReferences_.erase(outputSlot);
      }
      throw;
    }
    savepoint.commit();
    return {};
  } catch (const std::exception &error) {
    return fail(error.what()).causedBy(error);
  }
}

bool VortexVM::isMemoized(CellRef opcode) const {
  return memoizedOps_.contains(opcode);
}

std::optional<std::string> VortexVM::getMemoKey(CellRef opcode) const {
  const auto it = memoizedOps_.find(opcode);
  if (it == memoizedOps_.end()) return std::nullopt;
  return it->second;
}

std::string formatDeweyPath(std::span<const std::uint16_t> path) {
  std::string out;
  for (std::size_t i = 0; i < path.size(); ++i) {
    if (i > 0) {
      out.push_back('.');
    }
    out += std::to_string(path[i]);
  }
  return out;
}

void VortexVM::pushChoicePoint(const std::optional<CellRef> cursor,
                               const CellRef altOp) {
  pushChoicePointImpl(cursor, altOp, false);
}

bool VortexVM::hasScopedChoices() const noexcept {
  return std::ranges::any_of(
      choiceStack_, [](const ChoicePoint &choice) { return choice.scoped; });
}

bool VortexVM::scopedChoicesOwnedBy(
    const std::optional<CellRef> cursor) const noexcept {
  return std::ranges::all_of(choiceStack_, [&](const ChoicePoint &choice) {
    return !choice.scoped || choice.cursor == cursor;
  });
}

void VortexVM::enforceScopedChoiceBudget(const bool addScoped) {
  const auto scopes = static_cast<std::size_t>(std::ranges::count_if(
      choiceStack_, [](const ChoicePoint &choice) { return choice.scoped; }));
  if ((addScoped || scopes != 0) &&
      choiceStack_.size() >= scopedChoiceLimits_.maxDepth) {
    throw zigzag::BudgetExhausted("scoped choice total depth limit exceeded");
  }
  const ChoiceSnapshotView current{
      currentDeweyPath_,   cellReferences_,   streams_,     iterators_,
      groupIterators_,     groupOwners_,      streamSlots_, iteratorSlots_,
      groupIteratorSlots_, activationFrames_, guardStacks_, pendingGuardChecks_,
      guardScopes_,        mutationGroups_};
  // The current view is the prospective snapshot, not an additional copy.
  std::size_t total = countSnapshotEntries(
      current, core_.arena(), scopedChoiceLimits_.maxSnapshotEntries);
  if (!addScoped && (!oraclePath_.empty() || cutCallback_)) {
    if (total == scopedChoiceLimits_.maxSnapshotEntries)
      throw zigzag::BudgetExhausted(
          "scoped choice snapshot entry limit exceeded");
    core_.arena().consumeWork();
    ++total;
  }
  for (const auto &choice : choiceStack_) {
    const auto entries = countSnapshotEntries(
        choice, core_.arena(), scopedChoiceLimits_.maxSnapshotEntries);
    if (entries > scopedChoiceLimits_.maxSnapshotEntries -
                      std::min(total, scopedChoiceLimits_.maxSnapshotEntries)) {
      throw zigzag::BudgetExhausted(
          "scoped choice snapshot entry limit exceeded");
    }
    total += entries;
  }
  if (total > scopedChoiceLimits_.maxSnapshotEntries) {
    throw zigzag::BudgetExhausted(
        "scoped choice snapshot entry limit exceeded");
  }
}

void VortexVM::pushChoicePointImpl(const std::optional<CellRef> cursor,
                                   const CellRef altOp, const bool scoped) {
  if (cursor && *cursor == noCell) {
    throw std::invalid_argument(
        "choice-point cursor must be a cell or nullopt");
  }
  if (altOp == noCell || !core_.arena().contains(altOp) ||
      !getOpcodeKind(altOp)) {
    throw std::invalid_argument("choice point requires a valid alternative");
  }
  if ((scoped || hasScopedChoices()) &&
      (!cursor || !scopedChoicesOwnedBy(cursor))) {
    throw std::invalid_argument(
        "choice point cursor does not match the active scoped choice");
  }
  if (const auto active = std::ranges::find_if(mutationGroups_,
                                               [](const auto &entry) {
                                                 return entry.second &&
                                                        !entry.second->empty();
                                               });
      active != mutationGroups_.end() && (!cursor || active->first != *cursor))
    throw std::invalid_argument(
        "choice point cursor does not match the active mutation group");
  if (scoped || hasScopedChoices()) enforceScopedChoiceBudget(scoped);
  std::optional<CellRef> stackFrame;
  if (cursor && core_.arena().contains(*cursor)) {
    stackFrame = core_.arena().linked(*cursor, core_.dims().stack, false);
  }
  std::vector<std::uint16_t> altDewey;
  auto nextDewey = currentDeweyPath_;
  if (scoped) {
    altDewey = currentDeweyPath_;
  } else if (!oraclePath_.empty() || cutCallback_) {
    altDewey = currentDeweyPath_;
    altDewey.push_back(1);
    nextDewey.push_back(0);
  }
  if (nextChoiceId_ == 0)
    throw std::overflow_error("choice-point identity space exhausted");
  choiceStack_.push_back(ChoicePoint{
      .cursor             = cursor,
      .altOp              = altOp,
      .mark               = {},
      .stackFrame         = stackFrame,
      .cutBarrier         = choiceStack_.size(),
      .deweyPath          = std::move(altDewey),
      .nextAltIndex       = 1,
      .cyclesSinceRoot    = totalCycles_,
      .cellReferences     = cellReferences_,
      .streams            = streams_,
      .iterators          = iterators_,
      .groupIterators     = groupIterators_,
      .groupOwners        = groupOwners_,
      .streamSlots        = streamSlots_,
      .iteratorSlots      = iteratorSlots_,
      .groupIteratorSlots = groupIteratorSlots_,
      .streamCursor       = streamCursor_,
      .activationFrames   = activationFrames_,
      .guardStacks        = guardStacks_,
      .pendingGuardChecks = pendingGuardChecks_,
      .guardScopes        = guardScopes_,
      .mutationGroups     = mutationGroups_,
      .choiceId           = nextChoiceId_++,
      .scoped             = scoped,
  });
  // Finish all allocating snapshots before taking a LIFO arena mark.
  try {
    choiceStack_.back().mark = core_.arena().mark();
  } catch (...) {
    choiceStack_.pop_back();
    throw;
  }
  currentDeweyPath_ = std::move(nextDewey);
}

bool VortexVM::backtrack(const std::optional<CellRef> cursor) {
  if (cursor && *cursor == noCell) {
    throw std::invalid_argument("backtrack cursor must be a cell or nullopt");
  }
  if (hasScopedChoices() && (!cursor || !scopedChoicesOwnedBy(cursor))) {
    throw std::invalid_argument(
        "backtrack cursor does not match the active scoped choice");
  }
  if (const auto active = std::ranges::find_if(mutationGroups_,
                                               [](const auto &entry) {
                                                 return entry.second &&
                                                        !entry.second->empty();
                                               });
      active != mutationGroups_.end() && (!cursor || active->first != *cursor))
    throw std::invalid_argument(
        "backtrack cursor does not match the active mutation group");
  while (!choiceStack_.empty()) {
    if (choiceStack_.back().mutationCheckpointId) return false;
    // A choice point owned by a different activation is never this cursor's
    // to unwind: consuming it would drop its mark (and the rollback it
    // guards) outright. Stop instead -- the caller's own points sit below it.
    if (cursor && choiceStack_.back().cursor &&
        *choiceStack_.back().cursor != *cursor) {
      return false;
    }
    ChoicePoint cp = choiceStack_.back();
    choiceStack_.pop_back();
    if (!cursor || cp.cursor == cursor || !cp.cursor) {
      zigzag::expectMarkOrder(core_.arena().release(cp.mark));
      cellReferences_     = std::move(cp.cellReferences);
      streams_            = std::move(cp.streams);
      iterators_          = std::move(cp.iterators);
      groupIterators_     = std::move(cp.groupIterators);
      groupOwners_        = std::move(cp.groupOwners);
      streamSlots_        = std::move(cp.streamSlots);
      iteratorSlots_      = std::move(cp.iteratorSlots);
      groupIteratorSlots_ = std::move(cp.groupIteratorSlots);
      streamCursor_       = cp.streamCursor;
      activationFrames_   = std::move(cp.activationFrames);
      guardStacks_        = std::move(cp.guardStacks);
      pendingGuardChecks_ = std::move(cp.pendingGuardChecks);
      guardScopes_        = std::move(cp.guardScopes);
      mutationGroups_     = std::move(cp.mutationGroups);
      pruneResumeState();
      if (cp.scoped || !oraclePath_.empty() || cutCallback_) {
        currentDeweyPath_ = cp.deweyPath;
      }
      if (cursor) {
        setCursorOpcode(*cursor, cp.altOp);
        if (cp.stackFrame && core_.arena().contains(*cursor)) {
          zigzag::expectWritten(core_.arena().link(*cursor, core_.dims().stack,
                                                   false, *cp.stackFrame));
        }
      }
      return true;
    }
  }
  return false;
}

void VortexVM::cut(std::size_t cutBarrier) {
  if (activeCursor_) {
    const auto active =
        std::ranges::find_if(mutationGroups_, [](const auto &entry) {
          return entry.second && !entry.second->empty();
        });
    if (active != mutationGroups_.end() && active->first != *activeCursor_)
      throw std::invalid_argument(
          "cut cursor does not match the active mutation group");
  }
  if (activeCursor_ &&
      std::ranges::any_of(
          choiceStack_.begin() + static_cast<std::ptrdiff_t>(
                                     std::min(cutBarrier, choiceStack_.size())),
          choiceStack_.end(), [&](const ChoicePoint &choice) {
            return choice.scoped && choice.cursor != activeCursor_;
          })) {
    throw std::invalid_argument(
        "cut cursor does not match the active scoped choice");
  }
  const auto firstRemoved =
      choiceStack_.begin() +
      static_cast<std::ptrdiff_t>(std::min(cutBarrier, choiceStack_.size()));
  if (std::ranges::any_of(firstRemoved, choiceStack_.end(),
                          [](const ChoicePoint &choice) {
                            return choice.mutationCheckpointId.has_value();
                          }))
    throw std::invalid_argument("cut cannot cross an active mutation group");
  const auto firstScope = std::ranges::find_if(
      choiceStack_, [](const ChoicePoint &choice) { return choice.scoped; });
  const auto scopeBoundary =
      static_cast<std::size_t>(std::distance(choiceStack_.begin(), firstScope));
  bool removedOrdinary = false;
  while (choiceStack_.size() > cutBarrier) {
    const bool internal = choiceStack_.size() > scopeBoundary;
    ChoicePoint cp      = choiceStack_.back();
    choiceStack_.pop_back();
    zigzag::expectMarkOrder(core_.arena().discard(cp.mark));
    removedOrdinary |= !internal;
    if (!internal && cutCallback_ && !cp.deweyPath.empty()) {
      const auto parentSpan =
          std::span<const std::uint16_t>{cp.deweyPath}.subspan(
              0, cp.deweyPath.size() - 1);
      cutCallback_(formatDeweyPath(parentSpan));
    }
  }
  if (removedOrdinary && cutCallback_ && choiceStack_.empty() &&
      !currentDeweyPath_.empty()) {
    const auto parentSpan =
        std::span<const std::uint16_t>{currentDeweyPath_}.subspan(
            0, currentDeweyPath_.size() - 1);
    cutCallback_(formatDeweyPath(parentSpan));
  }
}

VortexVM *VortexVM::abortScopedChoices(const CellRef cursor) noexcept {
  const auto outer =
      std::ranges::find_if(choiceStack_, [cursor](const ChoicePoint &choice) {
        return choice.scoped && choice.cursor == cursor;
      });
  if (outer == choiceStack_.end()) return this;

  const auto outerIndex =
      static_cast<std::size_t>(std::distance(choiceStack_.begin(), outer));
  ChoicePoint saved = std::move(*outer);
  while (choiceStack_.size() > outerIndex + 1) {
    zigzag::expectMarkOrder(core_.arena().discard(choiceStack_.back().mark));
    choiceStack_.pop_back();
  }
  choiceStack_.pop_back();
  zigzag::expectMarkOrder(core_.arena().release(saved.mark));

  cellReferences_.swap(saved.cellReferences);
  streams_.swap(saved.streams);
  iterators_.swap(saved.iterators);
  groupIterators_.swap(saved.groupIterators);
  groupOwners_.swap(saved.groupOwners);
  streamSlots_.swap(saved.streamSlots);
  iteratorSlots_.swap(saved.iteratorSlots);
  groupIteratorSlots_.swap(saved.groupIteratorSlots);
  activationFrames_.swap(saved.activationFrames);
  guardStacks_.swap(saved.guardStacks);
  pendingGuardChecks_.swap(saved.pendingGuardChecks);
  guardScopes_.swap(saved.guardScopes);
  mutationGroups_.swap(saved.mutationGroups);
  currentDeweyPath_.swap(saved.deweyPath);
  streamCursor_ = saved.streamCursor;
  pruneResumeState();
  return this;
}

std::size_t VortexVM::choiceDepth() const noexcept {
  return choiceStack_.size();
}

void VortexVM::clearChoicePoints() { cut(0); }

VortexVM *VortexVM::setScopedChoiceLimits(const ScopedChoiceLimits limits) {
  scopedChoiceLimits_ = limits;
  return this;
}

VortexVM *VortexVM::setOraclePath(std::span<const std::uint16_t> path) {
  oraclePath_.assign(path.begin(), path.end());
  oracleCursor_ = 0;
  currentDeweyPath_.clear();
  return this;
}

VortexVM *VortexVM::setCurrentDeweyPath(std::span<const std::uint16_t> path) {
  currentDeweyPath_.assign(path.begin(), path.end());
  return this;
}

std::optional<ChoicePoint> VortexVM::stealNearRootChoicePoint() {
  if (choiceStack_.empty() || hasScopedChoices() || !streams_.empty() ||
      !iterators_.empty() || hasActiveGuards()) {
    return std::nullopt;
  }
  ChoicePoint stolen = std::move(choiceStack_.front());
  choiceStack_.erase(choiceStack_.begin());
  core_.arena().evictOldestMark();
  for (auto &cp : choiceStack_) {
    if (cp.cutBarrier > 0) {
      cp.cutBarrier--;
    }
  }
  return stolen;
}

VortexVM *
VortexVM::setCutCallback(std::function<void(std::string_view deweyPrefix)> cb) {
  cutCallback_ = std::move(cb);
  return this;
}

ExecutionResult VortexVM::runPipeline(CellRef paramCell) {
  // The funnel's refusal mapped to the per-site typed failure — the
  // executing pipeline op is the failing clause, like the numeric
  // contract faults' convention.
  const auto kindImmutabilityFault = [](CellRef executing) {
    return ExecutionResult{
        .success           = false,
        .contractViolation = ContractViolationKind::KindImmutability,
        .failingClause     = executing,
        .errorMessage      = "P15: pipeline write to a registered "
                             "opcode cell refused (kind immutability)"};
  };
  auto pipeOp = core_.getPipelineHead(paramCell);
  std::unordered_set<CellRef> preflightSeen;
  std::size_t preflightLimit = maxParameterPipelineInstructions;
  auto preflightOp           = pipeOp;
  while (preflightOp && preflightLimit-- > 0) {
    core_.arena().consumeWork();
    if (!preflightSeen.insert(*preflightOp).second)
      throw std::invalid_argument("cyclic parameter pipeline");
    const auto kind = getOpcodeKind(*preflightOp).value_or(OpcodeKind::Nop);
    if (isFrameOrClosure(kind))
      throw std::invalid_argument(
          "frame and closure opcodes cannot run in parameter pipelines");
    const auto pipelineInputs = core_.inputsOf(*preflightOp);
    const bool mutatingPrimitive =
        ((kind == OpcodeKind::Link || kind == OpcodeKind::Value) &&
         pipelineInputs.size() >= 4) ||
        (kind == OpcodeKind::New && pipelineInputs.size() >= 3) ||
        (kind == OpcodeKind::Break && pipelineInputs.size() >= 3) ||
        (kind == OpcodeKind::Splice && pipelineInputs.size() >= 4) ||
        (kind == OpcodeKind::Clone && !pipelineInputs.empty());
    if (mutatingPrimitive && activeCursor_) {
      const auto active  = guardStacks_.find(*activeCursor_);
      const bool guarded = active != guardStacks_.end() && active->second &&
                           !active->second->empty();
      if (guarded && hasPendingGuardValidation(*activeCursor_))
        throw std::invalid_argument(
            "source mutation refused during pending guard validation");
      if (guarded && !mutationGroupActive(*activeCursor_))
        throw std::invalid_argument(
            "guarded source mutation requires an atomic mutation group");
    }
    if (kind == OpcodeKind::Halt || kind == OpcodeKind::Return) {
      preflightOp.reset();
      break;
    }
    if (isGuardOrScope(kind))
      throw std::invalid_argument(
          "guard and mutation-scope opcodes cannot run in parameter pipelines");
    preflightOp =
        core_.arena().linked(*preflightOp, core_.dims().spin, DimVector::POS);
  }
  if (preflightOp)
    throw std::length_error("parameter pipeline length limit exceeded");
  std::size_t limit = maxParameterPipelineInstructions;
  while (pipeOp && limit-- > 0) {
    auto kindOpt    = getOpcodeKind(*pipeOp);
    OpcodeKind kind = kindOpt ? *kindOpt : OpcodeKind::Nop;
    if (kind == OpcodeKind::Halt || kind == OpcodeKind::Return) {
      break;
    }
    if (kind == OpcodeKind::MatchContract ||
        kind == OpcodeKind::RequireContract) {
      throw std::invalid_argument(
          "contract opcodes cannot run in parameter pipelines");
    }
    if (kind == OpcodeKind::ResumeInit || kind == OpcodeKind::ResumeSet) {
      throw std::invalid_argument(
          "resume-state opcodes cannot run in parameter pipelines");
    }
    if (kind == OpcodeKind::ScopedChoice) {
      throw std::invalid_argument(
          "ScopedChoice cannot run in a parameter pipeline");
    }
    if (opcodeInfo(kind).family == Family::Probe) {
      throw std::invalid_argument("ProbeLink/VqlFieldProbe/VqlMaskLinks/"
                                  "VqlMaskProbe cannot run in a parameter "
                                  "pipeline");
    }
    if (opcodeInfo(kind).family == Family::VqlScalar)
      throw std::invalid_argument(
          "VQL scalar opcodes cannot run in a parameter pipeline");
    if (readsHostState(kind))
      throw std::invalid_argument(
          "RelationNext/DimByName/Hypertime/CellOfInt/"
          "IntOfCell/ShapeHolds/EpochOfCell cannot run in "
          "a parameter pipeline");
    if (isFrameOrClosure(kind))
      throw std::invalid_argument(
          "frame and closure opcodes cannot run in parameter pipelines");
    if (opcodeInfo(kind).family == Family::Guard)
      throw std::invalid_argument(
          "guard opcodes cannot run in parameter pipelines");
    if (opcodeInfo(kind).stream) {
      throw std::invalid_argument(
          "stream and iterator opcodes cannot run in parameter pipelines");
    }
    if ((kind == OpcodeKind::CopyCellRefs ||
         kind == OpcodeKind::ClearCellRefs) &&
        std::ranges::any_of(inputsOf(*pipeOp), [&](const CellRef input) {
          return streamSlots_.contains(input) || iteratorSlots_.contains(input);
        })) {
      throw std::invalid_argument(
          "stream and iterator registers cannot run in parameter pipelines");
    }

    std::vector<CellRef> inCells = inputsOf(*pipeOp);
    std::vector<CellValue> inVals;
    if (kind == OpcodeKind::VqlCompare ||
        opcodeInfo(kind).family == Family::VqlScalar) {
      // These VQL scalar leaves resolve raw VM slots themselves.
    } else if (inCells.empty()) {
      inVals.push_back(inputValue(paramCell));
    } else {
      for (CellRef c : inCells) {
        inVals.push_back(inputValue(c));
      }
    }

    std::vector<CellValue> outVals;
    bool jumped = false;
    const auto executed =
        executeOpcodeBody(kind, *pipeOp, inVals, outVals, std::nullopt, jumped);
    // The P15 refusal -- a Value/Splice body inside the chain aiming at a
    // registered op cell -- surfaces per site as a typed fault.
    if (executed.contractViolation == ContractViolationKind::KindImmutability) {
      return executed;
    }
    if (!executed.success) throw std::runtime_error(executed.errorMessage);

    if (activeCursor_) {
      const auto pipelineInputs = core_.inputsOf(*pipeOp);
      const bool mutatingPrimitive =
          ((kind == OpcodeKind::Link || kind == OpcodeKind::Value) &&
           pipelineInputs.size() >= 4) ||
          (kind == OpcodeKind::New && pipelineInputs.size() >= 3) ||
          (kind == OpcodeKind::Break && pipelineInputs.size() >= 3) ||
          (kind == OpcodeKind::Splice && pipelineInputs.size() >= 4) ||
          (kind == OpcodeKind::Clone && !pipelineInputs.empty());
      const auto subject = mutatingPrimitive
                               ? resolveCell(pipelineInputs, {},
                                             cellReferences_, 0, core_.arena())
                               : std::nullopt;
      const auto active  = guardStacks_.find(*activeCursor_);
      if (subject && active != guardStacks_.end() && active->second &&
          !active->second->empty()) {
        auto nextGroups = mutationGroups_;
        auto groups     = std::make_shared<std::vector<MutationGroup>>(
            *nextGroups.at(*activeCursor_));
        for (auto &group : *groups) {
          std::unordered_set<CellRef> known;
          for (const auto &participant : group.participants)
            if (participant) known.insert(participant->token);
          for (const auto &guard : *active->second) {
            core_.arena().consumeWork();
            if (!guard || !known.insert(guard->token).second) continue;
            if (group.participants.size() >= guardLimits_.maxGroupParticipants)
              throw zigzag::BudgetExhausted(
                  "mutation-group participant limit exceeded");
            group.participants.push_back(guard);
          }
        }
        nextGroups[*activeCursor_] = std::move(groups);
        mutationGroups_.swap(nextGroups);
      }
    }

    std::vector<CellRef> outCells = outputsOf(*pipeOp);
    if ((kind == OpcodeKind::Link || kind == OpcodeKind::Break ||
         kind == OpcodeKind::Value || kind == OpcodeKind::CopyCellRefs ||
         kind == OpcodeKind::ClearCellRefs || publishesLogicReference(kind)) &&
        !outCells.empty()) {
      writeCellReferences(outCells, outVals, false, answersAbsent(kind));
    } else if (outCells.empty()) {
      if (!outVals.empty()) {
        WriteFault fault = WriteFault::None;
        std::ignore =
            core_.writeValue(paramCell, 0, std::nullopt, outVals[0], &fault);
        if (fault == WriteFault::OpcodeKind) {
          return kindImmutabilityFault(*pipeOp);
        }
      }
    } else {
      if (kind != OpcodeKind::New && kind != OpcodeKind::Clone &&
          kind != OpcodeKind::Linked) {
        for (std::size_t i = 0; i < std::min(outCells.size(), outVals.size());
             ++i) {
          WriteFault fault = WriteFault::None;
          std::ignore      = writeOutput(outCells[i], outVals[i], &fault,
                                         kind == OpcodeKind::Find && findAbsent_);
          if (fault == WriteFault::OpcodeKind) {
            return kindImmutabilityFault(*pipeOp);
          }
        }
      }
    }

    pipeOp = core_.arena().linked(*pipeOp, core_.dims().spin, false);
  }
  return ExecutionResult{.success           = true,
                         .contractViolation = ContractViolationKind::None,
                         .failingClause     = std::nullopt,
                         .errorMessage      = ""};
}

bool VortexVM::evaluateCondition(CellRef clause,
                                 const std::vector<CellValue> &oldInputs,
                                 const std::vector<CellValue> &outputs) {
  const CellRef actualClause =
      core_.arena().cloneMaster(clause, core_.dims().clone).value_or(clause);
  auto kindOpt = getOpcodeKind(actualClause);
  if (!kindOpt) {
    return core_.isTruthy(actualClause).value_or(false);
  }

  OpcodeKind kind = *kindOpt;
  if (hasActiveGuards() &&
      sourceMutatingPrimitive(kind, inputsOf(actualClause).size()))
    return false;
  if (kind == OpcodeKind::MatchContract ||
      kind == OpcodeKind::RequireContract) {
    return false;
  }
  if (kind == OpcodeKind::ResumeInit || kind == OpcodeKind::ResumeSet) {
    return false;
  }
  if (kind == OpcodeKind::ScopedChoice)
    throw std::invalid_argument("ScopedChoice cannot run as a condition");
  if (opcodeInfo(kind).family == Family::Probe)
    throw std::invalid_argument("ProbeLink/VqlFieldProbe/VqlMaskLinks/"
                                "VqlMaskProbe cannot run as conditions");
  if (opcodeInfo(kind).family == Family::VqlScalar)
    throw std::invalid_argument("scalar opcodes cannot run as conditions");
  if (readsHostState(kind))
    throw std::invalid_argument(
        "RelationNext/DimByName/Hypertime/CellOfInt/"
        "IntOfCell/ShapeHolds/EpochOfCell cannot run as "
        "conditions");
  if (opcodeInfo(kind).family == Family::Frame)
    throw std::invalid_argument(
        "activation-frame opcodes cannot run as conditions");
  if (opcodeInfo(kind).family == Family::Closure)
    throw std::invalid_argument("closure opcodes cannot run as conditions");
  if (isGuardOrScope(kind))
    throw std::invalid_argument("guard opcodes cannot run as conditions");
  std::vector<CellRef> inCells = inputsOf(actualClause);
  std::vector<CellValue> inVals;
  if (kind == OpcodeKind::VqlCompare ||
      opcodeInfo(kind).family == Family::VqlScalar) {
    // Their handlers resolve raw slots and must observe missing references.
  } else if (!inCells.empty()) {
    for (CellRef c : inCells) {
      inVals.push_back(inputValue(c));
    }
  } else {
    if (!outputs.empty()) {
      inVals.push_back(outputs[0]);
    }
    if (!oldInputs.empty()) {
      inVals.push_back(oldInputs[0]);
    }
  }

  std::vector<CellValue> outVals;
  bool jumped       = false;
  const auto result = executeOpcodeBody(kind, actualClause, inVals, outVals,
                                        std::nullopt, jumped);
  if (!result.success) return false;
  if (!outVals.empty()) {
    return VortexCore::evaluateTruthiness(outVals[0]);
  }
  return core_.isTruthy(actualClause).value_or(false);
}

ExecutionResult VortexVM::executeGuardOpcode(const OpcodeKind kind,
                                             const CellRef opcode,
                                             const CellRef cursor) {
  const auto fail = [opcode](std::string message) {
    return ExecutionResult{.success       = false,
                           .failingClause = opcode,
                           .errorMessage  = std::move(message)};
  };
  auto &arena              = core_.arena();
  const auto advanceCursor = [this, &arena,
                              cursor](const std::optional<CellRef> next) {
    auto nextCursorPC    = cursorPC_;
    nextCursorPC[cursor] = next;
    zigzag::ArenaSavepoint savepoint(arena);
    if (arena.contains(cursor)) {
      if (next) {
        zigzag::expectWritten(
            arena.setValueBits(cursor, xanadu::ValueKind::Int64,
                               static_cast<std::uint64_t>(*next)));
      } else {
        zigzag::expectWritten(
            arena.setValueBits(cursor, xanadu::ValueKind::None, 0));
      }
    }
    cursorPC_.swap(nextCursorPC);
    savepoint.commit();
  };
  const auto inputs  = core_.inputsOf(opcode);
  const auto outputs = core_.outputsOf(opcode);
  if (kind == OpcodeKind::PushGuard) {
    if (hasPendingGuardValidation(cursor))
      return fail("PushGuard refused during pending guard validation");
    if (!acceptsOperands(OpcodeKind::PushGuard, inputs.size(), outputs.size()))
      return fail("PushGuard requires descriptor, diagnostic, captures, and "
                  "one token output");
    const CellRef descriptorCell = runtimeSlot(inputs[0]);
    if (cellReferences_.contains(inputs[0]) || !arena.contains(descriptorCell))
      return fail("PushGuard descriptor must be a direct graph reference");
    const auto descriptor = frameDescriptor(descriptorCell);
    if (!descriptor) return fail(descriptor.error().message);
    if (descriptor->resultPorts.size() != 1 ||
        descriptor->resultPorts.front().kind != FramePortKind::Cell)
      return fail("PushGuard validator must have exactly one Cell result");
    if (descriptor->argumentPorts.size() != inputs.size() - 2)
      return fail(
          "PushGuard capture arity does not match its frame descriptor");
    if (std::ranges::any_of(descriptor->argumentPorts,
                            [](const FramePort &port) {
                              return port.kind == FramePortKind::Groups;
                            }))
      return fail("PushGuard cannot capture private Groups ports");
    if (isMemoized(opcode) || !core_.preconditionsOf(opcode).empty() ||
        !core_.postconditionsOf(opcode).empty())
      return fail("guard opcodes do not support conditions or memoization");
    for (const auto slot : inputs)
      if (core_.hasPipeline(slot))
        return fail("guard opcodes do not support parameter pipelines");
    for (const auto slot : outputs)
      if (core_.hasPipeline(slot))
        return fail("guard opcodes do not support parameter pipelines");
    if (guardLimits_.maxGuards == 0 || guardLimits_.maxDiagnosticBytes == 0)
      return fail("guard budget limit is zero").spentBudget();
    const auto current = guardStacks_.find(cursor);
    const RuntimeGuardStack currentStack =
        current == guardStacks_.end()
            ? std::make_shared<const std::vector<RuntimeGuardRef>>()
            : current->second;
    if (!currentStack || currentStack->size() >= guardLimits_.maxGuards)
      return fail("guard count budget limit exceeded").spentBudget();
    const CellRef output = runtimeSlot(outputs.front());
    if (!arena.contains(output) || getOpcodeKind(output) ||
        streamSlots_.contains(output) || iteratorSlots_.contains(output) ||
        std::ranges::any_of(inputs, [this, output](const CellRef slot) {
          return runtimeSlot(slot) == output;
        }))
      return fail(
          "PushGuard token output must be a distinct scalar caller slot");
    const auto continuation = arena.linked(opcode, core_.dims().spin, false);
    if (!continuation)
      return fail(
          "PushGuard requires a continuation so its token can be popped");
    const auto diagnosticCell = runtimeSlot(inputs[1]);
    if (!arena.contains(diagnosticCell) || getOpcodeKind(diagnosticCell))
      return fail("PushGuard diagnostic must be a direct text cell");
    const auto diagnostic =
        boundedText(arena, diagnosticCell, guardLimits_.maxDiagnosticBytes);
    if (!diagnostic || diagnostic->empty())
      return fail("PushGuard diagnostic exceeds its text budget or is empty")
          .spentBudget();

    auto guards = std::make_shared<std::vector<RuntimeGuardRef>>(*currentStack);
    std::size_t captured = guardCapturedCells(currentStack, arena);
    if (const auto pending = pendingGuardChecks_.find(cursor);
        pending != pendingGuardChecks_.end() && pending->second &&
        pending->second->guards) {
      const auto pendingCells =
          guardCapturedCells(pending->second->guards, arena);
      if (pendingCells > guardLimits_.maxCapturedCells -
                             std::min(captured, guardLimits_.maxCapturedCells))
        return fail("guard captured-cell budget limit exceeded").spentBudget();
      captured += pendingCells;
    }
    if (captured > guardLimits_.maxCapturedCells)
      return fail("guard captured-cell budget limit exceeded").spentBudget();
    std::vector<std::vector<CellRef>> arguments;
    arguments.reserve(descriptor->argumentPorts.size());
    for (std::size_t index = 0; index < descriptor->argumentPorts.size();
         ++index) {
      const auto argumentSlot = runtimeSlot(inputs[index + 2]);
      if (iteratorSlots_.contains(argumentSlot))
        return fail("PushGuard iterator captures are unsupported");
      std::vector<CellRef> cells;
      forEachResultCell(argumentSlot, [&](const CellRef cell) {
        arena.consumeWork();
        const auto remaining = guardLimits_.maxCapturedCells - captured;
        if (cells.size() >= remaining)
          throw zigzag::BudgetExhausted(
              "guard captured-cell budget limit exceeded");
        if (descriptor->argumentPorts[index].kind == FramePortKind::Cell &&
            !cells.empty())
          throw std::runtime_error(
              "PushGuard Cell capture resolved to multiple cells");
        cells.push_back(cell);
      });
      if (descriptor->argumentPorts[index].kind == FramePortKind::Cell &&
          cells.size() > 1)
        return fail("PushGuard Cell capture resolved to multiple cells");
      if (cells.size() > guardLimits_.maxCapturedCells -
                             std::min(captured, guardLimits_.maxCapturedCells))
        return fail("guard captured-cell budget limit exceeded").spentBudget();
      captured += cells.size();
      arguments.push_back(std::move(cells));
    }
    zigzag::ArenaSavepoint savepoint(arena);
    try {
      const CellRef token   = arena.makeCell("VORTEX_GUARD/1");
      const auto scopeStack = guardScopes_.find(cursor);
      std::optional<CellRef> ownerScope;
      if (scopeStack != guardScopes_.end() && scopeStack->second &&
          !scopeStack->second->empty() &&
          scopeStack->second->back().ownerActivation ==
              currentActivationId(cursor))
        ownerScope = scopeStack->second->back().token;
      guards->push_back(std::make_shared<const RuntimeGuard>(
          token, descriptorCell, *diagnostic, std::move(arguments),
          currentActivationId(cursor), ownerScope));
      auto nextGuardStacks    = guardStacks_;
      nextGuardStacks[cursor] = std::move(guards);
      auto nextReferences     = cellReferences_;
      nextReferences[output]  = token;
      advanceCursor(continuation);
      guardStacks_.swap(nextGuardStacks);
      cellReferences_.swap(nextReferences);
      savepoint.commit();
      return {};
    } catch (const std::exception &error) {
      return fail(error.what()).causedBy(error);
    }
  }

  if (kind == OpcodeKind::PopGuard) {
    if (!acceptsOperands(OpcodeKind::PopGuard, inputs.size(), outputs.size()))
      return fail("PopGuard requires one token and no outputs");
    if (isMemoized(opcode) || !core_.preconditionsOf(opcode).empty() ||
        !core_.postconditionsOf(opcode).empty())
      return fail("guard opcodes do not support conditions or memoization");
    for (const auto slot : inputs)
      if (core_.hasPipeline(slot))
        return fail("guard opcodes do not support parameter pipelines");
    const auto found = guardStacks_.find(cursor);
    if (found == guardStacks_.end() || !found->second || found->second->empty())
      return fail("PopGuard has no active guard");
    const auto token = resultCell(cursor, runtimeSlot(inputs.front()));
    const auto &top  = found->second->back();
    if (!token || *token != top->token ||
        top->ownerActivation != currentActivationId(cursor))
      return fail("PopGuard token is not the current activation's top guard");
    if (const auto groups = mutationGroups_.find(cursor);
        groups != mutationGroups_.end() && groups->second &&
        std::ranges::any_of(*groups->second, [&](const MutationGroup &group) {
          return std::ranges::any_of(
              group.participants, [&](const RuntimeGuardRef &participant) {
                return participant && participant->token == top->token;
              });
        }))
      return fail("PopGuard cannot remove a dirty guard before validation");
    auto nextGuards =
        std::make_shared<std::vector<RuntimeGuardRef>>(*found->second);
    nextGuards->pop_back();
    const auto continuation = arena.linked(opcode, core_.dims().spin, false);
    auto nextStacks         = guardStacks_;
    if (nextGuards->empty())
      nextStacks.erase(cursor);
    else
      nextStacks[cursor] = std::move(nextGuards);
    try {
      advanceCursor(continuation);
    } catch (const std::exception &error) {
      return fail(error.what()).causedBy(error);
    }
    guardStacks_.swap(nextStacks);
    return {};
  }

  if (!acceptsOperands(OpcodeKind::CheckGuards, inputs.size(), outputs.size()))
    return fail("CheckGuards takes no inputs or outputs");
  if (isMemoized(opcode) || !core_.preconditionsOf(opcode).empty() ||
      !core_.postconditionsOf(opcode).empty())
    return fail("guard opcodes do not support conditions or memoization");
  if (const auto pending = pendingGuardChecks_.find(cursor);
      pending != pendingGuardChecks_.end() &&
      (!pending->second || pending->second->checkOpcode != opcode ||
       pending->second->ownerActivation != currentActivationId(cursor)))
    return fail("recursive CheckGuards is not supported");
  const auto stackIt = guardStacks_.find(cursor);
  const RuntimeGuardStack guards =
      stackIt == guardStacks_.end() || !stackIt->second
          ? std::make_shared<const std::vector<RuntimeGuardRef>>()
          : stackIt->second;
  const auto driven = driveGuardValidation(cursor, opcode, guards);
  if (!driven.execution.success || driven.state == GuardDriveState::Suspended)
    return driven.execution;
  if (guards && !guards->empty() &&
      !arena.linked(opcode, core_.dims().spin, false))
    return fail("cursor finished with an unpopped guard");
  advanceCursor(arena.linked(opcode, core_.dims().spin, false));
  return {};
}

ExecutionResult VortexVM::executeMutationScopeOpcode(const OpcodeKind kind,
                                                     const CellRef opcode,
                                                     const CellRef cursor) {
  const auto fail = [opcode](std::string message) {
    return ExecutionResult{.success       = false,
                           .failingClause = opcode,
                           .errorMessage  = std::move(message)};
  };
  auto &arena             = core_.arena();
  const auto inputs       = inputsOf(opcode);
  const auto outputs      = outputsOf(opcode);
  const auto continuation = arena.linked(opcode, core_.dims().spin, false);
  if (isMemoized(opcode) || !core_.preconditionsOf(opcode).empty() ||
      !core_.postconditionsOf(opcode).empty())
    return fail(
        "mutation-scope opcodes do not support conditions or memoization");
  for (const auto slot : inputs)
    if (core_.hasPipeline(slot))
      return fail("mutation-scope opcodes do not support parameter pipelines");
  for (const auto slot : outputs)
    if (core_.hasPipeline(slot))
      return fail("mutation-scope opcodes do not support parameter pipelines");

  const auto advance = [&] {
    auto nextPC    = cursorPC_;
    nextPC[cursor] = continuation;
    zigzag::ArenaSavepoint savepoint(arena);
    if (arena.contains(cursor)) {
      if (continuation)
        zigzag::expectWritten(
            arena.setValueBits(cursor, xanadu::ValueKind::Int64,
                               static_cast<std::uint64_t>(*continuation)));
      else
        zigzag::expectWritten(
            arena.setValueBits(cursor, xanadu::ValueKind::None, 0));
    }
    cursorPC_.swap(nextPC);
    savepoint.commit();
  };
  const auto validOutput = [&](const CellRef output) {
    return arena.contains(output) && !getOpcodeKind(output) &&
           !streamSlots_.contains(output) && !iteratorSlots_.contains(output);
  };

  if (kind == OpcodeKind::OpenGuardScope) {
    if (!acceptsOperands(OpcodeKind::OpenGuardScope, inputs.size(),
                         outputs.size()) ||
        !continuation)
      return fail("OpenGuardScope requires no inputs, one token output, and a "
                  "continuation");
    const CellRef output = runtimeSlot(outputs.front());
    if (!validOutput(output))
      return fail("OpenGuardScope token output must be a distinct scalar slot");
    const auto scopes = guardScopes_.find(cursor);
    if (guardLimits_.maxGuardScopes == 0 ||
        (scopes != guardScopes_.end() && scopes->second &&
         scopes->second->size() >= guardLimits_.maxGuardScopes))
      return fail("guard-scope depth limit exceeded").spentBudget();
    const auto guards          = guardStacks_.find(cursor);
    const std::size_t baseline = guards == guardStacks_.end() || !guards->second
                                     ? 0
                                     : guards->second->size();
    zigzag::ArenaSavepoint savepoint(arena);
    try {
      const CellRef token = arena.makeCell("VORTEX_GUARD_SCOPE/1");
      auto nextScopes     = guardScopes_;
      auto scopes         = std::make_shared<std::vector<GuardScope>>();
      if (const auto current = guardScopes_.find(cursor);
          current != guardScopes_.end() && current->second)
        *scopes = *current->second;
      scopes->emplace_back(token, baseline, currentActivationId(cursor));
      nextScopes[cursor] = std::move(scopes);
      auto nextRefs      = cellReferences_;
      nextRefs[output]   = token;
      advance();
      guardScopes_.swap(nextScopes);
      cellReferences_.swap(nextRefs);
      savepoint.commit();
      return {};
    } catch (const std::exception &error) {
      return fail(error.what()).causedBy(error);
    }
  }

  if (kind == OpcodeKind::CloseGuardScope) {
    if (!acceptsOperands(OpcodeKind::CloseGuardScope, inputs.size(),
                         outputs.size()))
      return fail("CloseGuardScope requires one scope token and no outputs");
    const auto scopesIt = guardScopes_.find(cursor);
    if (scopesIt == guardScopes_.end() || !scopesIt->second ||
        scopesIt->second->empty())
      return fail("CloseGuardScope has no active scope");
    const auto scope = scopesIt->second->back();
    const auto token = resultCell(cursor, runtimeSlot(inputs.front()));
    if (!token || *token != scope.token ||
        scope.ownerActivation != currentActivationId(cursor))
      return fail(
          "CloseGuardScope token is not the current activation's top scope");
    if (const auto groups = mutationGroups_.find(cursor);
        groups != mutationGroups_.end() && groups->second &&
        std::ranges::any_of(*groups->second, [&](const MutationGroup &group) {
          return group.ownerScope == scope.token;
        }))
      return fail(
          "CloseGuardScope cannot leave a group owned by that scope open");
    if (hasPendingGuardValidation(cursor) &&
        pendingGuardChecks_.at(cursor)->checkOpcode != opcode)
      return fail(
          "CloseGuardScope cannot consume another validation continuation");
    std::vector<RuntimeGuardRef> participants;
    if (const auto groups = mutationGroups_.find(cursor);
        groups != mutationGroups_.end() && groups->second) {
      std::unordered_set<CellRef> seen;
      for (const auto &group : *groups->second)
        for (const auto &guard : group.participants)
          if (guard && guard->ownerScope == scope.token &&
              seen.insert(guard->token).second)
            participants.push_back(guard);
    }
    if (!participants.empty()) {
      auto snapshot =
          std::make_shared<const std::vector<RuntimeGuardRef>>(participants);
      const auto driven = driveGuardValidation(cursor, opcode, snapshot);
      if (!driven.execution.success ||
          driven.state == GuardDriveState::Suspended)
        return driven.execution;
    }
    const auto guards     = guardStacks_.find(cursor);
    const auto guardCount = guards == guardStacks_.end() || !guards->second
                                ? 0
                                : guards->second->size();
    if (guardCount < scope.guardBaseline)
      return fail("CloseGuardScope lost its guard baseline");
    if (guardCount > scope.guardBaseline) {
      for (std::size_t index = scope.guardBaseline; index < guardCount;
           ++index) {
        const auto &guard = guards->second->at(index);
        if (!guard || guard->ownerScope != scope.token ||
            guard->ownerActivation != scope.ownerActivation)
          return fail(
              "CloseGuardScope cannot trim a guard owned by another scope");
      }
    }
    auto nextGuards = guardStacks_;
    if (scope.guardBaseline == 0)
      nextGuards.erase(cursor);
    else {
      auto prefix = std::make_shared<std::vector<RuntimeGuardRef>>(
          guards->second->begin(),
          guards->second->begin() +
              static_cast<std::ptrdiff_t>(scope.guardBaseline));
      nextGuards[cursor] = std::move(prefix);
    }
    auto nextScopes = guardScopes_;
    auto remaining  = std::make_shared<std::vector<GuardScope>>(
        scopesIt->second->begin(), scopesIt->second->end() - 1);
    if (remaining->empty())
      nextScopes.erase(cursor);
    else
      nextScopes[cursor] = std::move(remaining);
    try {
      advance();
    } catch (const std::exception &error) {
      return fail(error.what()).causedBy(error);
    }
    guardStacks_.swap(nextGuards);
    guardScopes_.swap(nextScopes);
    return {};
  }

  if (kind == OpcodeKind::BeginMutationGroup) {
    if (!acceptsOperands(OpcodeKind::BeginMutationGroup, inputs.size(),
                         outputs.size()) ||
        !continuation)
      return fail("BeginMutationGroup requires no inputs, one token output, "
                  "and a continuation");
    if (hasPendingGuardValidation(cursor))
      return fail("BeginMutationGroup refused during pending guard validation");
    if (guardLimits_.maxMutationGroupCycles == 0)
      return fail("mutation-group cycle limit is zero").spentBudget();
    const auto groups = mutationGroups_.find(cursor);
    const auto depth  = groups == mutationGroups_.end() || !groups->second
                            ? 0
                            : groups->second->size();
    if (depth >= guardLimits_.maxMutationGroupDepth)
      return fail("mutation-group depth limit exceeded").spentBudget();
    const CellRef output = runtimeSlot(outputs.front());
    if (!validOutput(output))
      return fail(
          "BeginMutationGroup token output must be a distinct scalar slot");
    if (nextMutationGroupId_ == 0)
      return fail("mutation-group identity space exhausted");
    std::size_t checkpointIndex = choiceStack_.size();
    std::optional<std::uint64_t> checkpointId;
    bool checkpointCreated = false;
    std::optional<CellRef> ownerScope;
    if (const auto scopes = guardScopes_.find(cursor);
        scopes != guardScopes_.end() && scopes->second &&
        !scopes->second->empty() &&
        scopes->second->back().ownerActivation == currentActivationId(cursor))
      ownerScope = scopes->second->back().token;
    try {
      enforceScopedChoiceBudget(true);
      pushChoicePointImpl(cursor, *continuation, false);
      checkpointIndex                          = choiceStack_.size() - 1;
      checkpointId                             = choiceStack_.back().choiceId;
      checkpointCreated                        = true;
      const auto groupId                       = nextMutationGroupId_++;
      choiceStack_.back().mutationCheckpointId = groupId;
      const CellRef token = arena.makeCell("VORTEX_MUTATION_GROUP/1");
      auto nextGroups     = mutationGroups_;
      auto stack          = std::make_shared<std::vector<MutationGroup>>();
      if (const auto current = mutationGroups_.find(cursor);
          current != mutationGroups_.end() && current->second)
        *stack = *current->second;
      stack->emplace_back(groupId, *checkpointId, token, checkpointIndex,
                          currentActivationId(cursor), ownerScope,
                          totalCycles_);
      nextGroups[cursor] = std::move(stack);
      auto nextRefs      = cellReferences_;
      nextRefs[output]   = token;
      advance();
      mutationGroups_.swap(nextGroups);
      cellReferences_.swap(nextRefs);
      return {};
    } catch (const std::exception &error) {
      if (checkpointCreated && choiceStack_.size() == checkpointIndex + 1 &&
          checkpointId && choiceStack_.back().choiceId == *checkpointId) {
        zigzag::expectMarkOrder(
            core_.arena().release(choiceStack_.back().mark));
        choiceStack_.pop_back();
      }
      return fail(error.what()).causedBy(error);
    }
  }

  if (!acceptsOperands(OpcodeKind::EndMutationGroup, inputs.size(),
                       outputs.size()))
    return fail("EndMutationGroup requires one token and no outputs");
  const auto groupsIt = mutationGroups_.find(cursor);
  if (groupsIt == mutationGroups_.end() || !groupsIt->second ||
      groupsIt->second->empty())
    return fail("EndMutationGroup has no active group");
  const auto group      = groupsIt->second->back();
  const auto groupToken = resultCell(cursor, runtimeSlot(inputs.front()));
  if (!groupToken || *groupToken != group.token ||
      group.ownerActivation != currentActivationId(cursor))
    return fail(
        "EndMutationGroup token is not the current activation's top group");
  if (hasPendingGuardValidation(cursor) &&
      pendingGuardChecks_.at(cursor)->checkOpcode != opcode)
    return fail(
        "EndMutationGroup cannot consume another validation continuation");
  if (groupsIt->second->size() == 1 && !group.participants.empty()) {
    const auto snapshot = std::make_shared<const std::vector<RuntimeGuardRef>>(
        group.participants);
    const auto driven = driveGuardValidation(cursor, opcode, snapshot);
    if (!driven.execution.success || driven.state == GuardDriveState::Suspended)
      return driven.execution;
  }
  const auto currentGroups = mutationGroups_.find(cursor);
  if (currentGroups == mutationGroups_.end() || !currentGroups->second ||
      currentGroups->second->empty() ||
      currentGroups->second->back().id != group.id)
    return fail("EndMutationGroup lost its live group state");
  if (group.checkpointIndex >= choiceStack_.size() ||
      choiceStack_[group.checkpointIndex].choiceId != group.choiceId ||
      choiceStack_[group.checkpointIndex].mutationCheckpointId != group.id)
    return fail("EndMutationGroup lost its exact rollback checkpoint");
  if (std::ranges::any_of(choiceStack_.begin() + static_cast<std::ptrdiff_t>(
                                                     group.checkpointIndex + 1),
                          choiceStack_.end(), [](const ChoicePoint &choice) {
                            return choice.scoped;
                          }))
    return fail("EndMutationGroup cannot close across an active scoped choice");
  auto nextGroups = mutationGroups_;
  auto nextStack =
      std::make_shared<std::vector<MutationGroup>>(*currentGroups->second);
  nextStack->pop_back();
  if (!nextStack->empty()) {
    auto &parent = nextStack->back();
    std::unordered_set<CellRef> known;
    for (const auto &participant : parent.participants)
      if (participant) known.insert(participant->token);
    for (const auto &participant : group.participants) {
      arena.consumeWork();
      if (!participant || !known.insert(participant->token).second) continue;
      if (parent.participants.size() >= guardLimits_.maxGroupParticipants)
        return fail("mutation-group participant limit exceeded").spentBudget();
      parent.participants.push_back(participant);
    }
  }
  if (nextStack->empty())
    nextGroups.erase(cursor);
  else
    nextGroups[cursor] = std::move(nextStack);
  try {
    advance();
  } catch (const std::exception &error) {
    return fail(error.what()).causedBy(error);
  }
  while (choiceStack_.size() > group.checkpointIndex + 1) {
    zigzag::expectMarkOrder(core_.arena().discard(choiceStack_.back().mark));
    choiceStack_.pop_back();
  }
  ChoicePoint checkpoint = std::move(choiceStack_.back());
  choiceStack_.pop_back();
  zigzag::expectMarkOrder(core_.arena().discard(checkpoint.mark));
  mutationGroups_.swap(nextGroups);
  return {};
}

GuardDriveResult VortexVM::driveGuardValidation(const CellRef cursor,
                                                const CellRef resumeOpcode,
                                                RuntimeGuardStack guards) {
  const auto fail = [resumeOpcode](std::string message,
                                   const bool violation = false) {
    return GuardDriveResult{
        .execution =
            ExecutionResult{.success = false,
                            .contractViolation =
                                violation ? ContractViolationKind::Postcondition
                                          : ContractViolationKind::None,
                            .failingClause = resumeOpcode,
                            .errorMessage  = std::move(message)},
        .state = GuardDriveState::Complete};
  };
  auto &arena           = core_.arena();
  const auto owner      = currentActivationId(cursor);
  const auto pending    = pendingGuardChecks_.find(cursor);
  std::size_t nextIndex = 0;
  if (pending != pendingGuardChecks_.end()) {
    const auto prior = pending->second;
    if (!prior || prior->checkOpcode != resumeOpcode ||
        prior->ownerActivation != owner)
      return fail("recursive guard validation is not supported");
    pendingGuardChecks_.erase(pending);
    guards            = prior->guards;
    nextIndex         = prior->nextIndex;
    const auto actual = resultCell(cursor, prior->resultSlot);
    const auto isBool = actual && arena.contains(*actual) &&
                        arena.valueKindOf(*actual) == xanadu::ValueKind::Bool;
    const auto value = isBool ? arena.asBool(*actual) : std::nullopt;
    cellReferences_.erase(prior->resultSlot);
    if (!value) {
      const auto diagnostic =
          nextIndex > 0 && guards && nextIndex <= guards->size()
              ? guards->at(nextIndex - 1)->diagnostic
              : std::string("validator did not return one Bool Cell");
      return fail("TypeContractError: " + diagnostic, true);
    }
    if (!*value) {
      const auto diagnostic =
          nextIndex > 0 && guards && nextIndex <= guards->size()
              ? guards->at(nextIndex - 1)->diagnostic
              : std::string("guard validator returned false");
      return fail("TypeContractError: " + diagnostic, true);
    }
  }
  if (!guards || nextIndex >= guards->size()) {
    std::span<const RuntimeGuardRef> validated;
    if (guards) validated = *guards;
    removeValidatedGuardObligations(cursor, validated);
    return {.execution = {}, .state = GuardDriveState::Complete};
  }
  if (!arena.linked(resumeOpcode, core_.dims().spin, false))
    return fail("guard validation requires a continuation");
  if (guards->size() > guardLimits_.maxGuards) {
    auto spent            = fail("guard count budget limit exceeded");
    spent.execution.fault = FaultKind::Budget;
    return spent;
  }
  const auto captured = guardCapturedCells(guards, arena);
  if (captured > guardLimits_.maxCapturedCells) {
    auto spent            = fail("guard captured-cell budget limit exceeded");
    spent.execution.fault = FaultKind::Budget;
    return spent;
  }
  zigzag::ArenaSavepoint scratchSavepoint(arena);
  try {
    const CellRef resultSlot    = arena.makeCell();
    const RuntimeGuardRef guard = guards->at(nextIndex);
    std::vector<CellRef> destinations{resultSlot};
    auto stagedPending    = pendingGuardChecks_;
    stagedPending[cursor] = std::make_shared<const PendingGuardCheck>(
        resumeOpcode, resultSlot, guards, nextIndex + 1, owner);
    const auto invoked =
        invokeFramePrepared(guard->descriptor, guard->arguments, destinations,
                            cursor, resumeOpcode, resumeOpcode);
    if (!invoked.success) {
      cellReferences_.erase(resultSlot);
      return {.execution = invoked, .state = GuardDriveState::Complete};
    }
    pendingGuardChecks_.swap(stagedPending);
    scratchSavepoint.commit();
    return {.execution = {}, .state = GuardDriveState::Suspended};
  } catch (const std::exception &error) {
    pendingGuardChecks_.erase(cursor);
    auto failed = fail(error.what());
    std::move(failed.execution).causedBy(error);
    return failed;
  }
}

ExecutionResult
VortexVM::executeOpcodeBody(OpcodeKind kind, CellRef opcode,
                            const std::vector<CellValue> &inputs,
                            std::vector<CellValue> &outputs,
                            const std::optional<CellRef> cursor, bool &jumped) {
  try {
    return runOpcodeBody(kind, opcode, inputs, outputs, cursor, jumped);
  } catch (const ReferenceIsNotANumber &) {
    return {.success           = false,
            .contractViolation = ContractViolationKind::Precondition,
            .failingClause     = opcode,
            .errorMessage =
                std::format("{}: a reference names a cell and is not a number",
                            opcodeInfo(kind).identifier)};
  }
}

ExecutionResult VortexVM::runOpcodeBody(OpcodeKind kind, CellRef opcode,
                                        const std::vector<CellValue> &inputs,
                                        std::vector<CellValue> &outputs,
                                        const std::optional<CellRef> cursor,
                                        bool &jumped) {
  const auto family = opcodeInfo(kind).family;
  if (family == Family::Frame)
    return {.success      = false,
            .errorMessage = "activation-frame opcodes require a VM cursor"};
  if (family == Family::Closure)
    return {.success      = false,
            .errorMessage = "closure opcodes require a VM cursor"};
  if (isGuardOrScope(kind))
    return {.success = false,
            .errorMessage =
                "guard and mutation-scope opcodes require a VM cursor"};
  const auto overflowFailure = [opcode] {
    return ExecutionResult{.success = false,
                           .contractViolation =
                               ContractViolationKind::Precondition,
                           .failingClause = opcode,
                           .errorMessage = "Signed integer overflow in opcode"};
  };
  // P15's typed refusal (spec §6.5/M10): the funnel reports
  // WriteFault::OpcodeKind when a program-value write aims at an
  // opcodeMap_-registered cell's clone master — surfaced per site as
  // `success=false`, classified like the numeric contract faults.
  const auto kindImmutabilityFault = [opcode] {
    return ExecutionResult{
        .success           = false,
        .contractViolation = ContractViolationKind::KindImmutability,
        .failingClause     = opcode,
        .errorMessage      = "P15: write to a registered opcode cell "
                             "refused (kind immutability)"};
  };
  // A control transfer whose target is not an instruction names the opcode
  // and says which target was wrong; it never falls back to reading a number.
  const auto noControlTarget = [opcode](const OpcodeKind refused) {
    return ExecutionResult{
        .success       = false,
        .failingClause = opcode,
        .errorMessage  = std::format(
            "{}: its control target is not an instruction (a number or a data "
             "cell does not name one)",
            opcodeInfo(refused).identifier)};
  };
  // A dimension operand is the dimension cell (or a reference to one that an
  // instruction computed), never its number, so an operand that names no cell
  // is refused by name and not read as dimension 0.
  const auto noDimension = [opcode, kind] {
    return ExecutionResult{
        .success       = false,
        .failingClause = opcode,
        .errorMessage  = std::format("{}: its dimension operand is not a cell",
                                     opcodeInfo(kind).identifier)};
  };
  constexpr auto minInt = std::numeric_limits<std::int64_t>::min();
  // The stream family is the table's `stream` rows, so a new stream opcode is
  // dispatched here without a case being added.
  if (opcodeInfo(kind).stream)
    return executeStreamOpcode(kind, opcode, outputs, cursor);
  switch (kind) {
  case OpcodeKind::ResumeInit:
    return executeResumeInit(opcode, inputs, cursor);
  case OpcodeKind::ResumeSet:
    return executeResumeSet(opcode, inputs, cursor);
  case OpcodeKind::VqlCompare:
    return executeVqlCompare(opcode, outputs);
  case OpcodeKind::VqlString:
    return executeVqlString(opcode, outputs);
  case OpcodeKind::VqlAdd:
    return executeVqlAdd(opcode, outputs);
  case OpcodeKind::VqlBoxScalar:
    return executeVqlBoxScalar(opcode, outputs);
  case OpcodeKind::CurrentTimestamp:
    return executeCurrentTimestamp(opcode, outputs);
  case OpcodeKind::ProbeLink:
    return executeProbeLink(opcode, outputs);
  case OpcodeKind::RelationNext:
    return executeRelationNext(opcode);
  case OpcodeKind::VqlMaskLinks:
    return executeVqlMaskLinks(opcode, outputs);
  case OpcodeKind::VqlMaskProbe:
    return executeVqlMaskProbe(opcode, outputs);
  case OpcodeKind::CellOfInt:
    return executeCellOfInt(opcode, outputs);
  case OpcodeKind::IntOfCell:
    return executeIntOfCell(opcode, outputs);
  case OpcodeKind::EpochOfCell:
    return executeEpochOfCell(opcode, outputs);
  case OpcodeKind::MakeReference:
    return executeMakeReference(opcode, outputs);
  case OpcodeKind::CellOfReference:
    return executeCellOfReference(opcode, outputs);
  case OpcodeKind::FreshnessOfCell:
    return executeFreshnessOfCell(opcode, outputs);
  case OpcodeKind::ShapeHolds:
    return executeShapeHolds(opcode, outputs);
  case OpcodeKind::CreateClosure:
  case OpcodeKind::ApplyClosure:
  case OpcodeKind::CheckClosureCall:
  case OpcodeKind::RestoreBindings:
    return {.success       = false,
            .failingClause = opcode,
            .errorMessage  = "closure opcodes require a VM cursor"};
  case OpcodeKind::VqlFieldProbe:
    return executeVqlFieldProbe(opcode, outputs);
  case OpcodeKind::Add: {
    if (inputs.size() >= 2) {
      if (std::holds_alternative<std::string>(inputs[0]) &&
          std::holds_alternative<std::string>(inputs[1])) {
        outputs.emplace_back(std::get<std::string>(inputs[0]) +
                             std::get<std::string>(inputs[1]));
      } else if (std::holds_alternative<double>(inputs[0]) ||
                 std::holds_alternative<double>(inputs[1])) {
        outputs.emplace_back(toDouble(inputs[0]) + toDouble(inputs[1]));
      } else {
        std::int64_t result;
        if (__builtin_add_overflow(toInt(inputs[0]), toInt(inputs[1]),
                                   &result)) {
          return overflowFailure();
        }
        outputs.emplace_back(result);
      }
    } else if (inputs.size() == 1) {
      outputs.push_back(inputs[0]);
    }
    break;
  }
  case OpcodeKind::Sub: {
    if (inputs.size() >= 2) {
      if (std::holds_alternative<double>(inputs[0]) ||
          std::holds_alternative<double>(inputs[1])) {
        outputs.emplace_back(toDouble(inputs[0]) - toDouble(inputs[1]));
      } else {
        std::int64_t result;
        if (__builtin_sub_overflow(toInt(inputs[0]), toInt(inputs[1]),
                                   &result)) {
          return overflowFailure();
        }
        outputs.emplace_back(result);
      }
    } else if (inputs.size() == 1) {
      if (std::holds_alternative<double>(inputs[0])) {
        outputs.emplace_back(-std::get<double>(inputs[0]));
      } else {
        const auto value = toInt(inputs[0]);
        if (value == minInt) return overflowFailure();
        outputs.emplace_back(-value);
      }
    }
    break;
  }
  case OpcodeKind::Mul: {
    if (inputs.size() >= 2) {
      if (std::holds_alternative<double>(inputs[0]) ||
          std::holds_alternative<double>(inputs[1])) {
        outputs.emplace_back(toDouble(inputs[0]) * toDouble(inputs[1]));
      } else {
        std::int64_t result;
        if (__builtin_mul_overflow(toInt(inputs[0]), toInt(inputs[1]),
                                   &result)) {
          return overflowFailure();
        }
        outputs.emplace_back(result);
      }
    }
    break;
  }
  case OpcodeKind::Pow: {
    const auto fail = [opcode](std::string message) {
      return ExecutionResult{.success       = false,
                             .failingClause = opcode,
                             .errorMessage  = std::move(message)};
    };
    const auto numeric = [](const CellValue &value) {
      return std::holds_alternative<std::int64_t>(value) ||
             std::holds_alternative<double>(value);
    };
    if (!acceptsInputs(OpcodeKind::Pow, inputs.size()) || !numeric(inputs[0]) ||
        !numeric(inputs[1]))
      return fail("Pow expects a numeric base and a numeric exponent");
    // Exact like Mul while the exponent is a non-negative integer and nothing
    // is a double; every other pair goes through the floating-point power.
    if (std::holds_alternative<std::int64_t>(inputs[0]) &&
        std::holds_alternative<std::int64_t>(inputs[1]) &&
        std::get<std::int64_t>(inputs[1]) >= 0) {
      const auto base   = std::get<std::int64_t>(inputs[0]);
      auto remaining    = std::get<std::int64_t>(inputs[1]);
      std::int64_t acc  = 1;
      std::int64_t step = base;
      while (remaining > 0) {
        if ((remaining & 1) != 0 && __builtin_mul_overflow(acc, step, &acc))
          return overflowFailure();
        remaining >>= 1;
        if (remaining > 0 && __builtin_mul_overflow(step, step, &step))
          return overflowFailure();
      }
      outputs.emplace_back(acc);
      break;
    }
    const double base     = toDouble(inputs[0]);
    const double exponent = toDouble(inputs[1]);
    if (std::isnan(base) || std::isnan(exponent))
      return fail("Pow: operand is NaN");
    if (base == 0.0 && exponent < 0.0)
      return fail("Pow: zero raised to a negative power");
    if (base < 0.0 && std::trunc(exponent) != exponent)
      return fail("Pow: negative base with a non-integer exponent");
    const double result = std::pow(base, exponent);
    if (!std::isfinite(result)) return fail("Pow: result is not finite");
    outputs.emplace_back(result);
    break;
  }
  case OpcodeKind::SameCell: {
    // Arity rules, the same in a step, a pipeline stage and a condition:
    // exactly two input cells, and no more than one output. A step also needs
    // its one output (checked where steps are prepared); a stage or condition
    // legitimately has none, since the parameter or the truth value is its
    // result.
    const auto inCells = inputsOf(opcode);
    if (!acceptsInputs(OpcodeKind::SameCell, inCells.size()))
      return {.success       = false,
              .failingClause = opcode,
              .errorMessage  = "SameCell expects exactly two cell inputs"};
    if (outputsOf(opcode).size() > opcodeInfo(OpcodeKind::SameCell).out.fixed)
      return {.success       = false,
              .failingClause = opcode,
              .errorMessage  = "SameCell expects at most one output"};
    auto &arena = core_.arena();
    arena.consumeWork();
    const auto left  = resolveCell(inCells, inputs, cellReferences_, 0, arena);
    const auto right = resolveCell(inCells, inputs, cellReferences_, 1, arena);
    // Two absent inputs are not the same cell: there is no cell to be.
    if (!left || !right) {
      outputs.emplace_back(false);
      break;
    }
    // A proxy names its foreign cell and a base cell is its own source, so a
    // cell is one identity however many attached folds proxy it; the cell's
    // identity is its operation, not the fold it is read through. Anything
    // with no source (an ephemeral cell) is itself and equals nothing else.
    const auto leftSource  = arena.resolveSourceCell(*left);
    const auto rightSource = arena.resolveSourceCell(*right);
    if (leftSource && rightSource)
      outputs.emplace_back(*leftSource == *rightSource);
    else
      outputs.emplace_back(!leftSource && !rightSource && *left == *right);
    break;
  }
  case OpcodeKind::Hypertime: {
    if (!acceptsInputs(OpcodeKind::Hypertime, inputs.size()))
      return {.success       = false,
              .failingClause = opcode,
              .errorMessage  = "Hypertime expects no inputs"};
    auto &arena = core_.arena();
    arena.consumeWork();
    // Store-backed: the highest operation index the base manifold has folded
    // (cells and operations differ: SetLink/SetValue mint no cell). The
    // arena's own cells are ephemeral and are not operations. Without a base
    // every cell is an operation, as the VPL oracle counted.
    const auto *const base = arena.base();
    outputs.emplace_back(static_cast<std::int64_t>(
        base != nullptr ? base->foldedThrough() : arena.cellCount()));
    break;
  }
  case OpcodeKind::DimByName: {
    const auto fail = [opcode](std::string message) {
      return ExecutionResult{.success       = false,
                             .failingClause = opcode,
                             .errorMessage  = std::move(message)};
    };
    if (!acceptsInputs(OpcodeKind::DimByName, inputs.size()))
      return fail("DimByName expects a name and a mint flag");
    const auto *const name = std::get_if<std::string>(&inputs[0]);
    if (name == nullptr || name->empty())
      return fail("DimByName name must be non-empty text");
    bool mint = false;
    if (const auto *const flag = std::get_if<bool>(&inputs[1]))
      mint = *flag;
    else if (const auto *const number = std::get_if<std::int64_t>(&inputs[1]))
      mint = *number != 0;
    else
      return fail("DimByName mint flag must be a Bool or an Int64");
    auto &arena = core_.arena();
    arena.consumeWork();
    // One name is one dimension whichever side minted it: the core files its
    // dimensions as cells on d.dims, which the arena's own table never sees.
    auto dimension = arena.dimensionNamed(*name);
    if (!dimension) dimension = core_.findDimension(*name);
    if (!dimension && mint) dimension = core_.mintDimension(*name);
    // Absent is the empty reference with a false truth value (see
    // absentAnswer): no number stands for "no dimension".
    outputs.emplace_back(dimension
                             ? CellValue{static_cast<std::int64_t>(*dimension)}
                             : absentAnswer());
    break;
  }
  case OpcodeKind::Div: {
    if (inputs.size() >= 2) {
      double b = toDouble(inputs[1]);
      if (b == 0.0) {
        outputs.emplace_back(0.0);
      } else if (std::holds_alternative<double>(inputs[0]) ||
                 std::holds_alternative<double>(inputs[1])) {
        outputs.emplace_back(toDouble(inputs[0]) / b);
      } else {
        std::int64_t ib = toInt(inputs[1]);
        const auto a    = toInt(inputs[0]);
        if (a == minInt && ib == -1) return overflowFailure();
        outputs.emplace_back(ib != 0 ? a / ib : 0);
      }
    }
    break;
  }
  case OpcodeKind::DivMod: {
    if (inputs.size() >= 2) {
      std::int64_t a = toInt(inputs[0]);
      std::int64_t b = toInt(inputs[1]);
      if (a == minInt && b == -1) return overflowFailure();
      if (b != 0) {
        outputs.emplace_back(a / b);
        outputs.emplace_back(a % b);
      } else {
        outputs.emplace_back(static_cast<std::int64_t>(0));
        outputs.emplace_back(static_cast<std::int64_t>(0));
      }
    }
    break;
  }
  case OpcodeKind::Mod: {
    if (inputs.size() >= 2) {
      std::int64_t b = toInt(inputs[1]);
      const auto a   = toInt(inputs[0]);
      if (a == minInt && b == -1) return overflowFailure();
      outputs.emplace_back(b != 0 ? a % b : 0);
    }
    break;
  }
  case OpcodeKind::Neg: {
    if (!inputs.empty()) {
      if (std::holds_alternative<double>(inputs[0])) {
        outputs.emplace_back(-toDouble(inputs[0]));
      } else {
        const auto value = toInt(inputs[0]);
        if (value == minInt) return overflowFailure();
        outputs.emplace_back(-value);
      }
    }
    break;
  }
  case OpcodeKind::Eq: {
    if (inputs.size() >= 2) {
      outputs.emplace_back(inputs[0] == inputs[1]);
    }
    break;
  }
  case OpcodeKind::Neq: {
    if (inputs.size() >= 2) {
      outputs.emplace_back(inputs[0] != inputs[1]);
    }
    break;
  }
  case OpcodeKind::Lt: {
    if (inputs.size() >= 2) {
      if (std::holds_alternative<std::string>(inputs[0]) &&
          std::holds_alternative<std::string>(inputs[1])) {
        outputs.emplace_back(std::get<std::string>(inputs[0]) <
                             std::get<std::string>(inputs[1]));
      } else if (std::holds_alternative<std::int64_t>(inputs[0]) &&
                 std::holds_alternative<std::int64_t>(inputs[1])) {
        outputs.emplace_back(std::get<std::int64_t>(inputs[0]) <
                             std::get<std::int64_t>(inputs[1]));
      } else {
        outputs.emplace_back(toDouble(inputs[0]) < toDouble(inputs[1]));
      }
    }
    break;
  }
  case OpcodeKind::Lte: {
    if (inputs.size() >= 2) {
      if (std::holds_alternative<std::string>(inputs[0]) &&
          std::holds_alternative<std::string>(inputs[1])) {
        outputs.emplace_back(std::get<std::string>(inputs[0]) <=
                             std::get<std::string>(inputs[1]));
      } else if (std::holds_alternative<std::int64_t>(inputs[0]) &&
                 std::holds_alternative<std::int64_t>(inputs[1])) {
        outputs.emplace_back(std::get<std::int64_t>(inputs[0]) <=
                             std::get<std::int64_t>(inputs[1]));
      } else {
        outputs.emplace_back(toDouble(inputs[0]) <= toDouble(inputs[1]));
      }
    }
    break;
  }
  case OpcodeKind::Gt: {
    if (inputs.size() >= 2) {
      if (std::holds_alternative<std::string>(inputs[0]) &&
          std::holds_alternative<std::string>(inputs[1])) {
        outputs.emplace_back(std::get<std::string>(inputs[0]) >
                             std::get<std::string>(inputs[1]));
      } else if (std::holds_alternative<std::int64_t>(inputs[0]) &&
                 std::holds_alternative<std::int64_t>(inputs[1])) {
        outputs.emplace_back(std::get<std::int64_t>(inputs[0]) >
                             std::get<std::int64_t>(inputs[1]));
      } else {
        outputs.emplace_back(toDouble(inputs[0]) > toDouble(inputs[1]));
      }
    }
    break;
  }
  case OpcodeKind::Gte: {
    if (inputs.size() >= 2) {
      if (std::holds_alternative<std::string>(inputs[0]) &&
          std::holds_alternative<std::string>(inputs[1])) {
        outputs.emplace_back(std::get<std::string>(inputs[0]) >=
                             std::get<std::string>(inputs[1]));
      } else if (std::holds_alternative<std::int64_t>(inputs[0]) &&
                 std::holds_alternative<std::int64_t>(inputs[1])) {
        outputs.emplace_back(std::get<std::int64_t>(inputs[0]) >=
                             std::get<std::int64_t>(inputs[1]));
      } else {
        outputs.emplace_back(toDouble(inputs[0]) >= toDouble(inputs[1]));
      }
    }
    break;
  }
  case OpcodeKind::And: {
    if (inputs.size() >= 2) {
      outputs.emplace_back(VortexCore::evaluateTruthiness(inputs[0]) &&
                           VortexCore::evaluateTruthiness(inputs[1]));
    }
    break;
  }
  case OpcodeKind::Or: {
    if (inputs.size() >= 2) {
      outputs.emplace_back(VortexCore::evaluateTruthiness(inputs[0]) ||
                           VortexCore::evaluateTruthiness(inputs[1]));
    }
    break;
  }
  case OpcodeKind::Not: {
    if (!inputs.empty()) {
      outputs.emplace_back(!VortexCore::evaluateTruthiness(inputs[0]));
    }
    break;
  }
  case OpcodeKind::Link: {
    std::vector<CellRef> inCells = inputsOf(opcode);
    if (inCells.size() >= 3 || inputs.size() >= 3) {
      const auto c =
          resolveCell(inCells, inputs, cellReferences_, 0, core_.arena());
      const auto dimension = dimensionOperand(kind, inCells);
      if (!dimension) return noDimension();
      const DimRef d             = *dimension;
      bool neg                   = inputs.size() >= 3 && toInt(inputs[2]) < 0;
      std::optional<CellRef> tgt = std::nullopt;
      if (inCells.size() >= 4 || inputs.size() >= 4) {
        const auto t =
            resolveCell(inCells, inputs, cellReferences_, 3, core_.arena());
        if (t) {
          tgt = *t;
        }
      }
      if (c) {
        const auto res =
            tgt ? core_.setLink(*c, d, neg, *tgt) : core_.readLink(*c, d, neg);
        outputs.emplace_back(res ? CellValue{static_cast<std::int64_t>(*res)}
                                 : absentAnswer());
      } else {
        outputs.emplace_back(absentAnswer());
      }
    }
    break;
  }
  case OpcodeKind::Break: {
    std::vector<CellRef> inCells = inputsOf(opcode);
    if (inCells.size() >= 3 || inputs.size() >= 3) {
      const auto c =
          resolveCell(inCells, inputs, cellReferences_, 0, core_.arena());
      const auto dimension = dimensionOperand(kind, inCells);
      if (!dimension) return noDimension();
      const DimRef d = *dimension;
      bool neg       = inputs.size() >= 3 && toInt(inputs[2]) < 0;
      if (c) {
        const auto res = core_.breakLink(*c, d, neg);
        outputs.emplace_back(res ? CellValue{static_cast<std::int64_t>(*res)}
                                 : absentAnswer());
      } else {
        outputs.emplace_back(absentAnswer());
      }
    }
    break;
  }
  case OpcodeKind::Linked: {
    // #LINKED subject dim neg [follow] [filterDim filterNeg]: walks the whole
    // rank from the subject and rebuilds, under the bound output head, a
    // +d.grab/+d.step list of ref-boxes (reference cells, each naming a
    // member). With follow, the subject box names the real subject, which is
    // how a stored traversal result feeds a later step. With a filter pair, a
    // member must have its own link on filterDim to be included.
    std::vector<CellRef> inCells  = core_.inputsOf(opcode);
    std::vector<CellRef> outCells = core_.outputsOf(opcode);
    if (inCells.size() >= 3 || inputs.size() >= 3) {
      auto subject =
          resolveCell(inCells, inputs, cellReferences_, 0, core_.arena());
      if (subject && inputs.size() >= 4 &&
          VortexCore::evaluateTruthiness(inputs[3])) {
        // The box a stored traversal answered names the real subject; a
        // number names nothing, so it is a fault, not a cell.
        const auto *const box = std::get_if<CellReference>(&inputs[0]);
        if (box == nullptr)
          return {.success           = false,
                  .contractViolation = ContractViolationKind::Precondition,
                  .failingClause     = opcode,
                  .errorMessage =
                      "Linked: the follow operand must be a reference"};
        subject = core_.arena().contains(box->cell)
                      ? std::optional<CellRef>(box->cell)
                      : std::nullopt;
      }
      const auto dimension = dimensionOperand(kind, inCells);
      if (!dimension) return noDimension();
      const DimRef dim     = *dimension;
      const bool neg       = inputs.size() >= 3 && toInt(inputs[2]) < 0;
      const bool filter    = inputs.size() >= 6;
      const auto filterOwn = filter ? dimensionOperand(kind, inCells, 1)
                                    : std::optional<DimRef>{noCell};
      if (!filterOwn) return noDimension();
      const DimRef filterDim = *filterOwn;
      const bool filterNeg   = filter && toInt(inputs[5]) < 0;
      if (!outCells.empty()) {
        const CellRef head = outCells.front();
        // A previous materialization is replaced: unlink the old ref-boxes.
        // Runs even when the subject is gone, or a re-execution would keep a
        // stale rank instead of yielding an empty list.
        if (const auto first =
                core_.arena().linked(head, core_.dims().grab, false)) {
          for (auto box = std::optional<CellRef>(*first); box;) {
            core_.arena().consumeWork();
            // The successor is read before the unlink: breaking first would
            // orphan the rest of the rank and leak every box after it.
            const auto next =
                core_.arena().linked(*box, core_.dims().step, false);
            core_.breakLink(*box, core_.dims().step, false);
            box = next;
          }
          core_.breakLink(head, core_.dims().grab, false);
        }
        if (subject) {
          CellRef tail = head;
          bool first   = true;
          std::unordered_set<CellRef> seen{*subject};
          for (auto member = core_.arena().linked(*subject, dim, neg);
               member && seen.insert(*member).second;
               member = core_.arena().linked(*member, dim, neg)) {
            core_.arena().consumeWork();
            if (filter && !core_.arena().linked(*member, filterDim, filterNeg))
              continue;
            const CellRef box =
                makeReferenceCell(core_.arena(), CellReference{*member});
            zigzag::expectWritten(core_.arena().link(
                tail, first ? core_.dims().grab : core_.dims().step, false,
                box));
            tail  = box;
            first = false;
          }
          outputs.emplace_back(CellReference{head});
        } else {
          outputs.emplace_back(absentAnswer());
        }
      } else {
        outputs.emplace_back(absentAnswer());
      }
    }
    break;
  }
  case OpcodeKind::Find: {
    // #FIND subject name: the subject operand's int names a term cell;
    // walk its +d.step rank for the member whose +d.name text matches
    // and yield that member's rendered value — `term.field` in one op.
    // A missing member or unbound subject yields false so a guard's
    // `a.missing > n` fails the clause instead of faulting the turn.
    if (inputs.size() >= 2) {
      const auto referenced    = referenceOperand(inputsOf(opcode), 0);
      const std::string wanted = std::holds_alternative<std::string>(inputs[1])
                                     ? std::get<std::string>(inputs[1])
                                     : std::string{};
      CellValue found          = absentAnswer();
      findAbsent_              = true;
      if (referenced) {
        const auto &dims = core_.dims();
        for (const CellRef member :
             zigzag::rankAfter(core_.arena(), *referenced, dims.step)) {
          core_.arena().consumeWork();
          const auto label =
              core_.arena().linked(member, dims.name, DimVector::POS);
          if (label && core_.arena().textOf(*label) == wanted) {
            if (const auto rendered = core_.render(member)) {
              found       = *rendered;
              findAbsent_ = false;
            }
            break;
          }
        }
      }
      outputs.push_back(found);
    }
    break;
  }
  case OpcodeKind::FieldSet: {
    // #FIELD_SET subject name value: Find's write twin — the subject operand's
    // int names a term cell; walk its +d.step rank for the member whose
    // +d.name text matches and replace that member's content. A missing
    // member or unbound subject yields false so the write's caller can
    // fail the clause honestly rather than silently dropping state.
    if (inputs.size() >= 3) {
      const auto referenced    = referenceOperand(inputsOf(opcode), 0);
      const std::string wanted = std::holds_alternative<std::string>(inputs[1])
                                     ? std::get<std::string>(inputs[1])
                                     : std::string{};
      bool wrote               = false;
      if (referenced) {
        const auto &dims = core_.dims();
        for (const CellRef member :
             zigzag::rankAfter(core_.arena(), *referenced, dims.step)) {
          core_.arena().consumeWork();
          const auto label =
              core_.arena().linked(member, dims.name, DimVector::POS);
          if (label && core_.arena().textOf(*label) == wanted) {
            WriteFault fault = WriteFault::None;
            const auto res =
                core_.writeValue(member, 0, std::nullopt, inputs[2], &fault);
            if (fault == WriteFault::OpcodeKind) return kindImmutabilityFault();
            wrote = res.has_value();
            break;
          }
        }
      }
      outputs.push_back(wrote);
    }
    break;
  }
  case OpcodeKind::RunCall: {
    // #RUNCALL head entryDim failTarget argsRank — §6.2's dynamic run: the
    // head operand names a fragment head (or the module symbol whose
    // +d.values lands on one); follow its +d.entry chain to the entry op,
    // descriptor-check the args rank's arity, bind each value by the
    // parameter's +d.name label on the cursor's +d.vars (the #BIND/#RESOLVE
    // channel), push the frame whose successor is the +d.spin target (the
    // RunResume op), and jump. Every §6.2 refusal lands on the fail target
    // instead. Head, fail target and args rank are cells, read as cells; the
    // dimension is the one operand that is a number, as it is for Link.
    if (inputs.size() >= 4 && cursor) {
      const auto &dims    = core_.dims();
      const auto inCells  = inputsOf(opcode);
      const auto failCell = controlTargetCell(kind, inCells);
      if (!failCell) return noControlTarget(kind);
      const CellRef failOp = *failCell;
      const auto failJump  = [&]() {
        setCursorOpcode(*cursor, failOp);
        jumped = true;
      };
      const auto entryDimension = dimensionOperand(kind, inCells);
      if (!entryDimension) return noDimension();
      const DimRef entryDim = *entryDimension;
      const auto argsCell =
          resolveCell(inCells, {}, cellReferences_, 3, core_.arena());
      auto headCell = resolveCell(inCells, {}, cellReferences_,
                                  *opcodeInfo(kind).headOperand, core_.arena());
      if (!headCell || !argsCell) {
        failJump();
        break;
      }
      CellRef head           = *headCell;
      const CellRef argsRank = *argsCell;

      // A member-`def` callsite names the module *symbol*, not the
      // head — the symbol's +d.values lands on the head whenever the
      // method's own walk finished, so a caller lowered before its
      // callee still resolves. Heads are discriminated by +d.entry: a
      // cell carrying one IS the head (dynamic-run shape); a cell
      // lacking one gets the single +d.values hop.
      if (!core_.arena().linked(head, entryDim, zigzag::Posward))
        if (const auto via =
                core_.arena().linked(head, dims.values, zigzag::Posward))
          head = *via;

      // Op first, head second — the same discriminator runFragment
      // applies (meta.cpp): an operand naming an op is the headless-run
      // refusal; a head's +d.entry chain resolves to the graph root,
      // bounded against link cycles like graphRoot's. An op is told by its
      // content, not by this VM's registry, so a program reloaded from a
      // store (whose ops this VM never minted) runs.
      const auto resolved = [&]() -> std::optional<CellRef> {
        if (!core_.arena().contains(head) || getOpcodeKind(head))
          return std::nullopt;
        auto current = head;
        for (std::size_t hops = 0; hops < 16; ++hops) {
          if (getOpcodeKind(current)) return current;
          const auto next =
              core_.arena().linked(current, entryDim, zigzag::Posward);
          if (!next || !core_.arena().contains(*next)) return std::nullopt;
          current = *next;
        }
        return std::nullopt;
      }();
      if (!resolved) {
        failJump();
        break;
      }
      const auto descriptor =
          core_.arena().linked(head, dims.values, zigzag::Posward);
      if (!descriptor || !core_.arena().contains(*descriptor)) {
        failJump();
        break;
      }

      // Ordered signature: the descriptor's +d.grab chain via +d.step —
      // parameterCells' convention — each member +d.name-labelled.
      std::vector<CellRef> params;
      for (auto cell =
               core_.arena().linked(*descriptor, dims.grab, zigzag::Posward);
           cell && core_.arena().contains(*cell);
           cell = core_.arena().linked(*cell, dims.step, zigzag::Posward))
        params.push_back(*cell);

      // §5.8's member convention: a `$owner` param is not an argument —
      // the callee's #RESOLVE prologue finds the caller's own $owner
      // binding on the shared vars rank. Arity and positional binding
      // count the caller-supplied params only.
      std::vector<CellRef> boundParams;
      for (const auto param : params) {
        const auto label =
            core_.arena().linked(param, dims.name, zigzag::Posward);
        if (label && core_.arena().textOf(*label) == "$owner") continue;
        boundParams.push_back(param);
      }

      // The caller-staged values ride the same convention: argsRank's
      // +d.grab chain via +d.step, each member the evaluated cell
      // itself.
      std::vector<CellValue> argValues;
      for (auto cell =
               core_.arena().linked(argsRank, dims.grab, zigzag::Posward);
           cell && core_.arena().contains(*cell);
           cell = core_.arena().linked(*cell, dims.step, zigzag::Posward)) {
        core_.arena().consumeWork();
        argValues.push_back(core_.render(*cell).value_or(CellValue{false}));
      }
      if (argValues.size() != boundParams.size()) {
        failJump();
        break;
      }

      // The §6.2 frame: a reference cell naming the successor op, pushed
      // on the cursor's +d.stack — Call's shape, so the callee's tail
      // Return lands on the RunResume op.
      const auto nextOp =
          core_.arena().linked(opcode, dims.spin, zigzag::Posward);
      if (!nextOp) {
        failJump();
        break;
      }
      const auto frameRef = core_.makeReference(*nextOp);
      if (!frameRef) {
        failJump();
        break;
      }
      const CellRef frame = *frameRef;
      const auto oldStack =
          core_.arena().linked(*cursor, dims.stack, zigzag::Posward);
      zigzag::expectWritten(
          core_.arena().link(*cursor, dims.stack, zigzag::Posward, frame));
      if (oldStack) {
        zigzag::expectWritten(
            core_.arena().link(frame, dims.stack, zigzag::Posward, *oldStack));
      }

      // Bind each value by its parameter's +d.name label — #BIND's
      // name-keyed +d.vars/+d.values channel so the callee's #RESOLVE
      // prologue reads them verbatim; labelOf's argN fallback stands
      // for an unlabelled parameter.
      for (std::size_t i = 0; i < boundParams.size(); ++i) {
        core_.arena().consumeWork();
        const auto label =
            core_.arena().linked(boundParams[i], dims.name, zigzag::Posward);
        const auto name =
            label ? core_.arena().textOf(*label) : "arg" + std::to_string(i);
        CellRef varCell  = core_.arena().makeCell(name);
        CellRef valCell  = core_.arena().makeCell();
        WriteFault fault = WriteFault::None;
        core_.writeValue(valCell, 0, std::nullopt, argValues[i], &fault);
        if (fault == WriteFault::OpcodeKind) return kindImmutabilityFault();
        zigzag::expectWritten(
            core_.arena().link(varCell, dims.values, zigzag::Posward, valCell));
        if (const auto varsHead =
                core_.arena().linked(*cursor, dims.vars, zigzag::Posward))
          zigzag::expectWritten(core_.arena().link(varCell, dims.vars,
                                                   zigzag::Posward, *varsHead));
        zigzag::expectWritten(
            core_.arena().link(*cursor, dims.vars, zigzag::Posward, varCell));
      }

      setCursorOpcode(*cursor, *resolved);
      jumped = true;
    }
    break;
  }
  case OpcodeKind::RunResume: {
    // #RUNRESUME head failTarget → out: the frame successor a RunCall
    // pushes. Read the head's descriptor produced/result cells — the
    // descriptor's +d.vars records textOf-keyed — produced writes the
    // result into the bound output and spins on; unproduced lands on
    // the fail target — §6.2's post-Return gate. Head and fail target are
    // cells, as RunCall's are.
    if (inputs.size() >= 2 && cursor) {
      const auto &dims    = core_.dims();
      const auto inCells  = inputsOf(opcode);
      const auto failCell = controlTargetCell(kind, inCells);
      if (!failCell) return noControlTarget(kind);
      const CellRef failOp = *failCell;
      const auto headCell =
          resolveCell(inCells, {}, cellReferences_,
                      *opcodeInfo(kind).headOperand, core_.arena());
      // A head the run named at run time that names no cell is the same
      // refusal as an unproduced run.
      const CellRef head = headCell.value_or(noCell);
      bool produced      = false;
      CellValue result{false};
      // The box may name a member-`def` *symbol*: its +d.values lands
      // on the head, and only the head's own +d.values is the
      // descriptor. Hop the chain — the first cell whose +d.vars
      // carries produced/result records is the descriptor.
      auto at = head;
      for (std::size_t hops = 0; hops < 2 && !produced; ++hops) {
        if (!core_.arena().contains(at)) break;
        const auto descriptor =
            core_.arena().linked(at, dims.values, zigzag::Posward);
        if (!descriptor || !core_.arena().contains(*descriptor)) break;
        CellRef producedCell{noCell}, resultCell{noCell};
        for (const CellRef record :
             zigzag::rankAfter(core_.arena(), *descriptor, dims.vars)) {
          core_.arena().consumeWork();
          const auto key = core_.arena().textOf(record);
          if (key == "produced")
            producedCell = core_.arena()
                               .linked(record, dims.values, zigzag::Posward)
                               .value_or(noCell);
          else if (key == "result")
            resultCell = core_.arena()
                             .linked(record, dims.values, zigzag::Posward)
                             .value_or(noCell);
        }
        if (core_.arena().contains(producedCell) &&
            core_.arena().contains(resultCell)) {
          produced = VortexCore::evaluateTruthiness(
              core_.render(producedCell).value_or(CellValue{false}));
          result = core_.render(resultCell).value_or(CellValue{false});
        } else {
          at = *descriptor;
        }
      }
      if (produced)
        outputs.emplace_back(result);
      else {
        setCursorOpcode(*cursor, failOp);
        jumped = true;
      }
    }
    break;
  }
  case OpcodeKind::New: {
    std::vector<CellRef> inCells  = inputsOf(opcode);
    std::vector<CellRef> outCells = outputsOf(opcode);
    if (inCells.size() >= 3 || inputs.size() >= 3) {
      auto c = resolveCell(inCells, inputs, cellReferences_, 0, core_.arena());
      const auto dimension = dimensionOperand(kind, inCells);
      if (!dimension) return noDimension();
      const DimRef d = *dimension;
      bool neg       = inputs.size() >= 3 && toInt(inputs[2]) < 0;
      if (c) {
        const bool append = inputs.size() == 4 &&
                            std::holds_alternative<bool>(inputs[3]) &&
                            std::get<bool>(inputs[3]);
        if (append) {
          if (!outCells.empty() &&
              (core_.arena().linked(outCells.front(), d, false) ||
               core_.arena().linked(outCells.front(), d, true))) {
            return ExecutionResult{
                .success = false,
                .errorMessage =
                    "Compiled creation output was already used; compile a "
                    "fresh executable"};
          }
          std::unordered_set<CellRef> seen{*c};
          while (const auto next = core_.arena().linked(*c, d, neg)) {
            core_.arena().consumeWork();
            if (!seen.insert(*next).second) {
              return ExecutionResult{
                  .success = false,
                  .errorMessage =
                      "Compiled append requires an open rank, not a cycle"};
            }
            c = *next;
          }
        }
        if (!outCells.empty()) {
          CellRef fresh = outCells[0];
          core_.setLink(*c, d, neg, fresh);
          outputs.emplace_back(fresh);
        } else {
          auto res = core_.newCell(*c, d, neg);
          outputs.emplace_back(res ? *res : noCell);
        }
      } else {
        outputs.emplace_back(noCell);
      }
    }
    break;
  }
  case OpcodeKind::Value: {
    std::vector<CellRef> inCells = inputsOf(opcode);
    if (!inCells.empty() || !inputs.empty()) {
      const auto c =
          resolveCell(inCells, inputs, cellReferences_, 0, core_.arena());
      const auto off = inputs.size() >= 2 ? checkedValueIndex(inputs[1])
                                          : std::optional<std::int64_t>{0};
      const auto len =
          inputs.size() >= 3 ? checkedValueIndex(inputs[2]) : std::nullopt;
      if (!off || (inputs.size() >= 3 && !len))
        return {.success = false,
                .errorMessage =
                    "Value offset and length must be valid Int64 indices"};
      std::optional<CellValue> repl = inputs.size() >= 4
                                          ? std::optional<CellValue>(inputs[3])
                                          : std::nullopt;
      if (c) {
        if (repl) {
          WriteFault fault = WriteFault::None;
          const auto res   = core_.writeValue(*c, *off, len, *repl, &fault);
          if (fault == WriteFault::OpcodeKind) {
            return kindImmutabilityFault();
          }
          outputs.emplace_back(res ? CellValue{static_cast<std::int64_t>(*res)}
                                   : absentAnswer());
        } else {
          const auto res = core_.readValue(*c, *off, len);
          outputs.emplace_back(res ? CellValue{static_cast<std::int64_t>(*res)}
                                   : absentAnswer());
        }
      } else {
        outputs.emplace_back(absentAnswer());
      }
    }
    break;
  }
  case OpcodeKind::Splice: {
    std::vector<CellRef> inCells = inputsOf(opcode);
    if (inCells.size() >= 4 || inputs.size() >= 4) {
      const auto c =
          resolveCell(inCells, inputs, cellReferences_, 0, core_.arena());
      const auto off = checkedValueIndex(inputs[1]);
      const auto len = checkedValueIndex(inputs[2]);
      if (!off || !len)
        return {.success = false,
                .errorMessage =
                    "Splice offset and length must be valid Int64 indices"};
      if (c) {
        WriteFault fault = WriteFault::None;
        const auto res   = core_.splice(*c, *off, *len, inputs[3], &fault);
        if (fault == WriteFault::OpcodeKind) {
          return kindImmutabilityFault();
        }
        outputs.emplace_back(res ? *res : noCell);
      } else {
        outputs.emplace_back(noCell);
      }
    }
    break;
  }
  case OpcodeKind::Clone: {
    std::vector<CellRef> inCells  = inputsOf(opcode);
    std::vector<CellRef> outCells = outputsOf(opcode);
    if (!inCells.empty() || !inputs.empty()) {
      const auto c =
          resolveCell(inCells, inputs, cellReferences_, 0, core_.arena());
      if (c) {
        CellRef cloneCell =
            !outCells.empty() ? outCells[0] : core_.arena().makeCell();
        CellRef cloneTail  = *c;
        std::size_t cLimit = core_.arena().cellCount() + 1;
        while (cLimit-- > 0) {
          auto next =
              core_.arena().linked(cloneTail, core_.dims().clone, false);
          if (!next) {
            zigzag::expectWritten(core_.arena().link(
                cloneTail, core_.dims().clone, false, cloneCell));
            break;
          }
          if (*next == cloneCell) {
            break;
          }
          cloneTail = *next;
        }
        outputs.emplace_back(cloneCell);
      } else {
        outputs.emplace_back(noCell);
      }
    }
    break;
  }
  case OpcodeKind::MatchContract:
  case OpcodeKind::RequireContract:
    return executeTypeContract(kind, opcode, outputs);
  case OpcodeKind::CopyCellRefs:
  case OpcodeKind::ClearCellRefs: {
    return executeCellRefCopy(kind, opcode, outputs);
  }
  case OpcodeKind::BranchFalseCell: {
    const auto inCells = inputsOf(opcode);
    if (inputs.empty() ||
        !acceptsInputs(OpcodeKind::BranchFalseCell, inCells.size()) ||
        !cursor || !core_.arena().contains(inCells[1])) {
      return {.success = false, .errorMessage = "invalid cell branch operands"};
    }
    if (!VortexCore::evaluateTruthiness(inputs.front())) {
      setCursorOpcode(*cursor, inCells[1]);
      jumped = true;
    }
    break;
  }
  case OpcodeKind::Jump:
  case OpcodeKind::JumpIndirect: {
    if (!inputs.empty() && cursor) {
      const auto targetOp = controlTargetCell(kind, inputsOf(opcode));
      if (!targetOp) return noControlTarget(kind);
      setCursorOpcode(*cursor, *targetOp);
      jumped = true;
    }
    break;
  }
  case OpcodeKind::Branch: {
    if (inputs.size() >= 2 && cursor &&
        VortexCore::evaluateTruthiness(inputs[0])) {
      const auto targetOp = controlTargetCell(kind, inputsOf(opcode));
      if (!targetOp) return noControlTarget(kind);
      setCursorOpcode(*cursor, *targetOp);
      jumped = true;
    }
    break;
  }
  case OpcodeKind::Call: {
    if (!inputs.empty() && cursor) {
      const auto targetOp = controlTargetCell(kind, inputsOf(opcode));
      if (!targetOp) return noControlTarget(kind);
      const auto nextOp =
          core_.arena().linked(opcode, core_.dims().spin, false);
      if (nextOp) {
        // The return address is a reference to the instruction Return resumes
        // at, not its number, so promotion and export relocate it.
        const auto frame = core_.makeReference(*nextOp);
        if (!frame) return noControlTarget(kind);
        const auto oldStack =
            core_.arena().linked(*cursor, core_.dims().stack, false);
        zigzag::expectWritten(
            core_.arena().link(*cursor, core_.dims().stack, false, *frame));
        if (oldStack) {
          zigzag::expectWritten(
              core_.arena().link(*frame, core_.dims().stack, false, *oldStack));
        }
      }
      setCursorOpcode(*cursor, *targetOp);
      jumped = true;
    }
    break;
  }
  case OpcodeKind::Return: {
    if (cursor) {
      const auto frame =
          core_.arena().linked(*cursor, core_.dims().stack, false);
      if (frame) {
        const auto returnOp = core_.referenceTarget(*frame);
        if (!returnOp || !getOpcodeKind(*returnOp))
          return noControlTarget(kind);
        const auto nextStack =
            core_.arena().linked(*frame, core_.dims().stack, false);
        zigzag::expectWritten(
            core_.arena().link(*cursor, core_.dims().stack, false, nextStack));
        setCursorOpcode(*cursor, *returnOp);
        jumped = true;
      }
    }
    break;
  }
  case OpcodeKind::Bind: {
    // #BIND name val: binds var in cursor's scope (+d.vars and +d.values)
    if (inputs.size() >= 2 && cursor) {
      std::string varName = std::holds_alternative<std::string>(inputs[0])
                                ? std::get<std::string>(inputs[0])
                                : std::to_string(toInt(inputs[0]));
      CellRef varCell     = core_.arena().makeCell(varName);
      CellRef valCell     = core_.arena().makeCell();
      core_.writeValue(valCell, 0, std::nullopt, inputs[1]);
      zigzag::expectWritten(
          core_.arena().link(varCell, core_.dims().values, false, valCell));

      const auto firstVar =
          core_.arena().linked(*cursor, core_.dims().vars, false);
      if (!firstVar) {
        zigzag::expectWritten(
            core_.arena().link(*cursor, core_.dims().vars, false, varCell));
      } else {
        zigzag::expectWritten(
            core_.arena().link(varCell, core_.dims().vars, false, *firstVar));
        zigzag::expectWritten(
            core_.arena().link(*cursor, core_.dims().vars, false, varCell));
      }
      outputs.emplace_back(CellReference{valCell});
    }
    break;
  }
  case OpcodeKind::Resolve: {
    // #RESOLVE name: finds var in cursor's scope
    if (!inputs.empty() && cursor) {
      std::string varName = std::holds_alternative<std::string>(inputs[0])
                                ? std::get<std::string>(inputs[0])
                                : std::to_string(toInt(inputs[0]));
      // The first variable in scope with this name and a value; a name
      // declared but never bound is passed over.
      const auto &arena = core_.arena();
      const auto bound  = [&](const CellRef var) {
        return arena.textOf(var) == varName &&
               zigzag::step(arena, var, core_.dims().values).has_value();
      };
      outputs.push_back(
          zigzag::firstOf(zigzag::rankAfter(arena, *cursor, core_.dims().vars) |
                          std::views::filter(bound))
              .and_then(zigzag::hop(arena, core_.dims().values))
              .transform([this](const CellRef value) {
                return core_.render(value).value();
              })
              .value_or(CellValue{false}));
    }
    break;
  }
  case OpcodeKind::Assert: {
    if (inputs.size() > 2 ||
        (inputs.size() == 2 &&
         !std::holds_alternative<std::string>(inputs[1]))) {
      return ExecutionResult{.success           = false,
                             .contractViolation = ContractViolationKind::None,
                             .failingClause     = opcode,
                             .errorMessage =
                                 "Assert accepts an optional text diagnostic"};
    }
    if (inputs.empty() || !VortexCore::evaluateTruthiness(inputs[0])) {
      return ExecutionResult{
          .success           = false,
          .contractViolation = ContractViolationKind::None,
          .failingClause     = opcode,
          .errorMessage = inputs.size() == 2 ? std::get<std::string>(inputs[1])
                                             : "Assertion failed"};
    }
    break;
  }
  case OpcodeKind::Abs: {
    if (!inputs.empty()) {
      if (std::holds_alternative<double>(inputs[0])) {
        outputs.emplace_back(std::abs(std::get<double>(inputs[0])));
      } else {
        std::int64_t v = toInt(inputs[0]);
        if (v == minInt) return overflowFailure();
        outputs.emplace_back(v < 0 ? -v : v);
      }
    }
    break;
  }
  case OpcodeKind::Min: {
    if (inputs.size() >= 2) {
      if (std::holds_alternative<double>(inputs[0]) ||
          std::holds_alternative<double>(inputs[1])) {
        outputs.emplace_back(
            std::min(toDouble(inputs[0]), toDouble(inputs[1])));
      } else {
        outputs.emplace_back(std::min(toInt(inputs[0]), toInt(inputs[1])));
      }
    }
    break;
  }
  case OpcodeKind::Max: {
    if (inputs.size() >= 2) {
      if (std::holds_alternative<double>(inputs[0]) ||
          std::holds_alternative<double>(inputs[1])) {
        outputs.emplace_back(
            std::max(toDouble(inputs[0]), toDouble(inputs[1])));
      } else {
        outputs.emplace_back(std::max(toInt(inputs[0]), toInt(inputs[1])));
      }
    }
    break;
  }
  case OpcodeKind::Clamp: {
    if (inputs.size() >= 3) {
      if (std::holds_alternative<double>(inputs[0]) ||
          std::holds_alternative<double>(inputs[1]) ||
          std::holds_alternative<double>(inputs[2])) {
        double v  = toDouble(inputs[0]);
        double lo = toDouble(inputs[1]);
        double hi = toDouble(inputs[2]);
        outputs.emplace_back(std::clamp(v, lo, hi));
      } else {
        std::int64_t v  = toInt(inputs[0]);
        std::int64_t lo = toInt(inputs[1]);
        std::int64_t hi = toInt(inputs[2]);
        outputs.emplace_back(std::clamp(v, lo, hi));
      }
    }
    break;
  }
  case OpcodeKind::Trim: {
    if (!inputs.empty()) {
      std::string s     = std::holds_alternative<std::string>(inputs[0])
                              ? std::get<std::string>(inputs[0])
                              : std::to_string(toInt(inputs[0]));
      std::size_t start = s.find_first_not_of(" \t\n\r");
      if (start == std::string::npos) {
        outputs.emplace_back(std::string{});
      } else {
        std::size_t end = s.find_last_not_of(" \t\n\r");
        outputs.emplace_back(s.substr(start, end - start + 1));
      }
    }
    break;
  }
  case OpcodeKind::ToLower: {
    if (!inputs.empty()) {
      std::string s = std::holds_alternative<std::string>(inputs[0])
                          ? std::get<std::string>(inputs[0])
                          : std::to_string(toInt(inputs[0]));
      for (char &c : s) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
      }
      outputs.emplace_back(s);
    }
    break;
  }
  case OpcodeKind::ToUpper: {
    if (!inputs.empty()) {
      std::string s = std::holds_alternative<std::string>(inputs[0])
                          ? std::get<std::string>(inputs[0])
                          : std::to_string(toInt(inputs[0]));
      for (char &c : s) {
        c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
      }
      outputs.emplace_back(s);
    }
    break;
  }
  case OpcodeKind::Unify: {
    std::vector<CellRef> inCells = inputsOf(opcode);
    const auto a =
        resolveCell(inCells, inputs, cellReferences_, 0, core_.arena());
    const auto b =
        resolveCell(inCells, inputs, cellReferences_, 1, core_.arena());
    if (a && b) {
      zigzag::Vlog vlog{.m     = core_.arena(),
                        .clone = core_.dims().clone,
                        .grab  = core_.dims().grab,
                        .step  = core_.dims().step,
                        .vars  = core_.dims().vars};
      outputs.emplace_back(vlog.unify(*a, *b).has_value());
    } else {
      outputs.emplace_back(false);
    }
    break;
  }
  case OpcodeKind::IsAbsent: {
    // Identity, not content: the slot's reference entry says whether it names
    // a cell, where its value reads false for absence and for data alike.
    const auto inCells = inputsOf(opcode);
    core_.arena().consumeWork();
    outputs.emplace_back(
        !resolveCell(inCells, inputs, cellReferences_, 0, core_.arena()));
    break;
  }
  case OpcodeKind::IsVar: {
    std::vector<CellRef> inCells = inputsOf(opcode);
    const auto c =
        resolveCell(inCells, inputs, cellReferences_, 0, core_.arena());
    if (c) {
      zigzag::Vlog vlog{.m     = core_.arena(),
                        .clone = core_.dims().clone,
                        .grab  = core_.dims().grab,
                        .step  = core_.dims().step,
                        .vars  = core_.dims().vars};
      outputs.emplace_back(vlog.isUnbound(*c));
    } else {
      outputs.emplace_back(false);
    }
    break;
  }
  case OpcodeKind::MakeVar: {
    zigzag::Vlog vlog{.m     = core_.arena(),
                      .clone = core_.dims().clone,
                      .grab  = core_.dims().grab,
                      .step  = core_.dims().step,
                      .vars  = core_.dims().vars};
    CellRef var = vlog.makeVar();
    outputs.emplace_back(static_cast<std::int64_t>(var));
    break;
  }
  case OpcodeKind::MakeTerm: {
    std::string functor;
    if (!inputs.empty()) {
      if (std::holds_alternative<std::string>(inputs[0])) {
        functor = std::get<std::string>(inputs[0]);
      } else {
        functor = std::to_string(toInt(inputs[0]));
      }
    }
    std::vector<CellRef> inCells = inputsOf(opcode);
    std::vector<CellRef> args;
    std::size_t maxArgs = std::max(inCells.size(), inputs.size());
    for (std::size_t i = 1; i < maxArgs; ++i) {
      const auto argCell =
          resolveCell(inCells, inputs, cellReferences_, i, core_.arena());
      if (argCell) {
        args.push_back(*argCell);
      }
    }
    // Vlog::makeTerm aliases an argument that is already in another term's
    // chain or repeated here, so f(X, X) and a shared sub-term neither steal
    // the cell nor trip the link refusal.
    zigzag::Vlog vlog{.m     = core_.arena(),
                      .clone = core_.dims().clone,
                      .grab  = core_.dims().grab,
                      .step  = core_.dims().step,
                      .vars  = core_.dims().vars};
    const CellRef term = vlog.makeTerm(functor, args);
    outputs.emplace_back(static_cast<std::int64_t>(term));
    break;
  }
  case OpcodeKind::Deref: {
    std::vector<CellRef> inCells = inputsOf(opcode);
    const auto c =
        resolveCell(inCells, inputs, cellReferences_, 0, core_.arena());
    if (c) {
      zigzag::Vlog vlog{.m     = core_.arena(),
                        .clone = core_.dims().clone,
                        .grab  = core_.dims().grab,
                        .step  = core_.dims().step,
                        .vars  = core_.dims().vars};
      outputs.emplace_back(static_cast<std::int64_t>(vlog.deref(*c)));
    } else {
      outputs.emplace_back(absentAnswer());
    }
    break;
  }
  case OpcodeKind::Choice: {
    const auto invalidChoice = [opcode] {
      return ExecutionResult{.success           = false,
                             .contractViolation = ContractViolationKind::None,
                             .failingClause     = opcode,
                             .errorMessage =
                                 "Choice requires a valid alternative opcode"};
    };
    if (inputs.size() != 1) return invalidChoice();
    // The alternative is the opcode cell itself, as Jump's target is; a
    // number or a data cell here is not an alternative.
    const auto alternative = controlTargetCell(kind, inputsOf(opcode));
    if (!alternative) return invalidChoice();
    const CellRef altOp = *alternative;
    if (oracleCursor_ < oraclePath_.size()) {
      const std::uint16_t directive = oraclePath_[oracleCursor_++];
      currentDeweyPath_.push_back(directive);
      if (directive > 0 && cursor) {
        setCursorOpcode(*cursor, altOp);
        jumped = true;
      }
    } else {
      pushChoicePoint(cursor, altOp);
    }
    outputs.emplace_back(true);
    break;
  }
  case OpcodeKind::Fail: {
    if (backtrack(cursor)) {
      jumped = true;
    } else {
      return ExecutionResult{.success           = false,
                             .contractViolation = ContractViolationKind::None,
                             .failingClause     = opcode,
                             .errorMessage =
                                 "Logic failure: no remaining choice points"};
    }
    break;
  }
  case OpcodeKind::ScopedChoice: {
    const auto targets = inputsOf(opcode);
    if (!cursor || !acceptsInputs(OpcodeKind::ScopedChoice, targets.size()) ||
        !core_.arena().contains(targets.front()) ||
        !getOpcodeKind(targets.front())) {
      return {.success       = false,
              .failingClause = opcode,
              .errorMessage  = "ScopedChoice requires one direct opcode target "
                               "and a live cursor"};
    }
    try {
      pushChoicePointImpl(cursor, targets.front(), true);
    } catch (const std::exception &error) {
      return {.success       = false,
              .failingClause = opcode,
              .errorMessage  = error.what(),
              .fault         = faultOf(error)};
    }
    break;
  }
  case OpcodeKind::Cut: {
    std::size_t barrier = 0;
    if (!inputs.empty()) {
      barrier =
          static_cast<std::size_t>(std::max<std::int64_t>(0, toInt(inputs[0])));
    }
    cut(barrier);
    outputs.emplace_back(true);
    break;
  }
  case OpcodeKind::ChoiceDepth:
    outputs.emplace_back(static_cast<std::int64_t>(choiceDepth()));
    break;
  case OpcodeKind::Halt:
  case OpcodeKind::Nop:
  default:
    break;
  }
  return ExecutionResult{.success           = true,
                         .contractViolation = ContractViolationKind::None,
                         .failingClause     = std::nullopt,
                         .errorMessage      = ""};
}

ExecutionResult VortexVM::step(CellRef cursor) {
  if (relationProviderActive_)
    return {.success = false,
            .errorMessage =
                "a relation provider cannot re-enter the VM (step or run)"};
  if (const auto groups = mutationGroups_.find(cursor);
      groups != mutationGroups_.end() && groups->second &&
      !groups->second->empty() && guardLimits_.maxMutationGroupCycles == 0) {
    abortOwnedMutationGroups(cursor, std::nullopt);
    return ExecutionResult::budgetFailure(
        "mutation-group cycle limit exceeded");
  }
  if (const auto groups = mutationGroups_.find(cursor);
      groups != mutationGroups_.end() && groups->second &&
      std::ranges::any_of(*groups->second, [&](const MutationGroup &group) {
        return totalCycles_ >= group.startTotalCycles &&
               totalCycles_ - group.startTotalCycles >=
                   guardLimits_.maxMutationGroupCycles;
      })) {
    abortOwnedMutationGroups(cursor, std::nullopt);
    return ExecutionResult::budgetFailure(
        "mutation-group cycle limit exceeded");
  }
  ExecutionResult result;
  try {
    result = stepImpl(cursor);
  } catch (const std::exception &error) {
    result = {.success      = false,
              .errorMessage = error.what(),
              .fault        = faultOf(error)};
  }
  if (!result.success) abortOwnedMutationGroups(cursor, std::nullopt);
  return result;
}

ExecutionResult VortexVM::stepImpl(CellRef cursor) {
  const auto activeGroup =
      std::ranges::find_if(mutationGroups_, [](const auto &entry) {
        return entry.second && !entry.second->empty();
      });
  if (activeGroup != mutationGroups_.end() && activeGroup->first != cursor)
    return {.success = false,
            .errorMessage =
                "execution cursor does not match the active mutation group"};
  const auto foreignStack = [cursor](const auto &entry) {
    return entry.first != cursor && entry.second && !entry.second->empty();
  };
  if (std::ranges::any_of(guardStacks_, foreignStack) ||
      std::ranges::any_of(guardScopes_, foreignStack) ||
      std::ranges::any_of(pendingGuardChecks_, [cursor](const auto &entry) {
        return entry.first != cursor && entry.second;
      }))
    return {.success = false,
            .errorMessage =
                "Vortex VM supports one active guarded cursor at a time"};
  if (hasScopedChoices() && !scopedChoicesOwnedBy(cursor)) {
    return {.success = false,
            .errorMessage =
                "execution cursor does not match the active scoped choice"};
  }
  const auto op = getCursorOpcode(cursor);
  if (!op) {
    if (hasScopedChoices()) {
      return {.success      = false,
              .errorMessage = "cursor finished with an active scoped choice"};
    }
    if (activationDepth(cursor) != 0)
      return {.success      = false,
              .errorMessage = "activation frame lost its cursor continuation"};
    if (const auto guards = guardStacks_.find(cursor);
        guards != guardStacks_.end() && guards->second &&
        !guards->second->empty())
      return {.success      = false,
              .errorMessage = "cursor finished with an active guard"};
    if (pendingGuardChecks_.contains(cursor))
      return {.success      = false,
              .errorMessage = "cursor finished with pending guard validation"};
    if (mutationGroupActive(cursor))
      return {.success      = false,
              .errorMessage = "cursor finished with an active mutation group"};
    if (guardScopes_.contains(cursor))
      return {.success      = false,
              .errorMessage = "cursor finished with an active guard scope"};
    return ExecutionResult{.success           = true,
                           .contractViolation = ContractViolationKind::None,
                           .failingClause     = std::nullopt,
                           .errorMessage      = "Finished"};
  }

  auto kindOpt    = getOpcodeKind(*op);
  OpcodeKind kind = kindOpt ? *kindOpt : OpcodeKind::Nop;
  if (kind == OpcodeKind::Halt) {
    if (hasScopedChoices()) {
      return {.success      = false,
              .errorMessage = "Halt reached with an active scoped choice"};
    }
    if (activationDepth(cursor) != 0)
      return {.success      = false,
              .errorMessage = "Halt reached with an active activation frame"};
    if (const auto guards = guardStacks_.find(cursor);
        guards != guardStacks_.end() && guards->second &&
        !guards->second->empty())
      return {.success       = false,
              .failingClause = *op,
              .errorMessage  = "Halt reached with an active guard"};
    if (pendingGuardChecks_.contains(cursor))
      return {.success       = false,
              .failingClause = *op,
              .errorMessage  = "Halt reached with pending guard validation"};
    if (mutationGroupActive(cursor))
      return {.success       = false,
              .failingClause = *op,
              .errorMessage  = "Halt reached with an active mutation group"};
    if (guardScopes_.contains(cursor))
      return {.success       = false,
              .failingClause = *op,
              .errorMessage  = "Halt reached with an active guard scope"};
    return ExecutionResult{.success           = true,
                           .contractViolation = ContractViolationKind::None,
                           .failingClause     = std::nullopt,
                           .errorMessage      = "Halted"};
  }

  if (activationDepth(cursor) != 0 && kind != OpcodeKind::ReturnFrame &&
      !transferTargetOperand(kind) &&
      !core_.arena().linked(*op, core_.dims().spin, DimVector::POS)) {
    return {.success      = false,
            .errorMessage = "activation-frame body ended without ReturnFrame"};
  }

  struct ActiveCursorScope {
    std::optional<CellRef> &active;
    std::optional<CellRef> prior;
    ~ActiveCursorScope() { active = prior; }
  } activeScope{activeCursor_, activeCursor_};
  activeCursor_ = cursor;

  if (streamCursor_ && *streamCursor_ != cursor) {
    const auto ownerOpcode = getCursorOpcode(*streamCursor_);
    const bool ownerActive =
        ownerOpcode && getOpcodeKind(*ownerOpcode) != OpcodeKind::Halt;
    if (ownerActive) {
      return {.success = false,
              .errorMessage =
                  "Vortex VM supports one active stream cursor at a time"};
    }
  }

  if (opcodeInfo(kind).family == Family::Frame) {
    ++totalCycles_;
    try {
      core_.arena().consumeWork();
      return executeFrameOpcode(kind, *op, cursor);
    } catch (const std::exception &error) {
      return {.success      = false,
              .errorMessage = error.what(),
              .fault        = faultOf(error)};
    }
  }

  if (opcodeInfo(kind).family == Family::Closure &&
      kind != OpcodeKind::RestoreBindings) {
    ++totalCycles_;
    try {
      const auto closureInputs  = inputsOf(*op);
      const auto closureOutputs = outputsOf(*op);
      if (std::ranges::any_of(
              closureInputs,
              [this](const CellRef slot) { return isGroupsPort(slot); }) ||
          std::ranges::any_of(closureOutputs, [this](const CellRef slot) {
            return isGroupsPort(slot);
          }))
        return {.success       = false,
                .failingClause = *op,
                .errorMessage =
                    "closure opcodes cannot access private Groups ports"};
      core_.arena().consumeWork();
      return executeClosureOpcode(kind, *op, cursor);
    } catch (const std::exception &error) {
      return {.success       = false,
              .failingClause = *op,
              .errorMessage  = error.what(),
              .fault         = faultOf(error)};
    }
  }
  if (kind == OpcodeKind::RestoreBindings) {
    ++totalCycles_;
    try {
      core_.arena().consumeWork();
      return executeRestoreBindings(*op, cursor);
    } catch (const std::exception &error) {
      return {.success       = false,
              .failingClause = *op,
              .errorMessage  = error.what(),
              .fault         = faultOf(error)};
    }
  }

  if (isGuardOrScope(kind)) {
    ++totalCycles_;
    try {
      const auto guardInputs  = inputsOf(*op);
      const auto guardOutputs = outputsOf(*op);
      if (std::ranges::any_of(
              guardInputs,
              [this](const CellRef slot) { return isGroupsPort(slot); }) ||
          std::ranges::any_of(guardOutputs, [this](const CellRef slot) {
            return isGroupsPort(slot);
          }))
        return {.success       = false,
                .failingClause = *op,
                .errorMessage =
                    "guard opcodes cannot access private Groups ports"};
      core_.arena().consumeWork();
      if (opcodeInfo(kind).family == Family::Scope)
        return executeMutationScopeOpcode(kind, *op, cursor);
      return executeGuardOpcode(kind, *op, cursor);
    } catch (const std::exception &error) {
      return {.success       = false,
              .failingClause = *op,
              .errorMessage  = error.what(),
              .fault         = faultOf(error)};
    }
  }

  const bool mayTransferControl = controlTargetOf(kind).has_value() ||
                                  kind == OpcodeKind::Return ||
                                  kind == OpcodeKind::Fail;
  if (!mayTransferControl &&
      !core_.arena().linked(*op, core_.dims().spin, DimVector::POS)) {
    const auto guards = guardStacks_.find(cursor);
    if (guards != guardStacks_.end() && guards->second &&
        !guards->second->empty())
      return {.success       = false,
              .failingClause = *op,
              .errorMessage  = "opcode would finish with an active guard"};
  }

  const auto inputCells = inputsOf(*op);
  const auto outCells   = outputsOf(*op);
  if (kind != OpcodeKind::GroupBegin &&
      std::ranges::any_of(inputCells, [this](const CellRef slot) {
        return isGroupsPort(slot);
      }))
    return {.success       = false,
            .failingClause = *op,
            .errorMessage = "generic opcode cannot read a private Groups port"};
  if (std::ranges::any_of(
          outCells, [this](const CellRef slot) { return isGroupsPort(slot); }))
    return {.success       = false,
            .failingClause = *op,
            .errorMessage =
                "generic opcode cannot write a private Groups port"};
  if (kind == OpcodeKind::VqlMaskLinks) {
    if (!acceptsOperands(OpcodeKind::VqlMaskLinks, inputCells.size(),
                         outCells.size()))
      return {.success       = false,
              .failingClause = *op,
              .errorMessage  = "VqlMaskLinks expects owner, default, and "
                               "dimension/mask pairs with no outputs"};
    if (isMemoized(*op) || !core_.preconditionsOf(*op).empty() ||
        !core_.postconditionsOf(*op).empty())
      return {.success       = false,
              .failingClause = *op,
              .errorMessage =
                  "VqlMaskLinks does not support conditions or memoization"};
    if (std::ranges::any_of(inputCells, [&](const CellRef input) {
          return core_.hasPipeline(input);
        }))
      return {.success       = false,
              .failingClause = *op,
              .errorMessage =
                  "VqlMaskLinks does not support parameter pipelines"};
    const auto active  = guardStacks_.find(cursor);
    const bool guarded = active != guardStacks_.end() && active->second &&
                         !active->second->empty();
    if (guarded && hasPendingGuardValidation(cursor))
      return {.success       = false,
              .failingClause = *op,
              .errorMessage =
                  "source mutation refused during pending guard validation"};
    if (guarded && !mutationGroupActive(cursor))
      return {.success       = false,
              .failingClause = *op,
              .errorMessage =
                  "guarded source mutation requires an atomic mutation group"};
  }
  const auto hasMutatingCondition = [this](const auto &clauses) {
    return std::ranges::any_of(clauses, [this](const CellRef clause) {
      const CellRef actual = core_.arena()
                                 .cloneMaster(clause, core_.dims().clone)
                                 .value_or(clause);
      const auto conditionKind = getOpcodeKind(actual);
      return conditionKind &&
             sourceMutatingPrimitive(*conditionKind, inputsOf(actual).size());
    });
  };
  if (hasActiveGuards() && (hasMutatingCondition(core_.preconditionsOf(*op)) ||
                            hasMutatingCondition(core_.postconditionsOf(*op))))
    return {.success       = false,
            .failingClause = *op,
            .errorMessage  = "source-mutating conditions are refused while "
                             "guard state is active"};
  const bool sourceMutation = sourceMutatingPrimitive(kind, inputCells.size());
  const auto mutationSubject =
      sourceMutation
          ? resolveCell(inputCells, {}, cellReferences_, 0, core_.arena())
          : std::nullopt;
  // ApplyShape's subjects are a stream, which names no one cell here, but it
  // writes whatever it is given: a guarded run needs its group all the same.
  const bool executesSourceMutation =
      sourceMutation && (mutationSubject || kind == OpcodeKind::ApplyShape);
  std::optional<MutationGroupMap> stagedParticipants;
  if (executesSourceMutation) {
    const auto active  = guardStacks_.find(cursor);
    const bool guarded = active != guardStacks_.end() && active->second &&
                         !active->second->empty();
    if (guarded && hasPendingGuardValidation(cursor))
      return {.success       = false,
              .failingClause = *op,
              .errorMessage =
                  "source mutation refused during pending guard validation"};
    if (guarded && !mutationGroupActive(cursor))
      return {.success       = false,
              .failingClause = *op,
              .errorMessage =
                  "guarded source mutation requires an atomic mutation group"};
    if (guarded) {
      const auto guards  = active->second;
      stagedParticipants = mutationGroups_;
      auto groups        = std::make_shared<std::vector<MutationGroup>>(
          *stagedParticipants->at(cursor));
      for (auto &group : *groups) {
        std::unordered_set<CellRef> known;
        for (const auto &participant : group.participants)
          if (participant) known.insert(participant->token);
        for (const auto &guard : *guards) {
          if (!guard || !known.insert(guard->token).second) continue;
          if (group.participants.size() >= guardLimits_.maxGroupParticipants)
            return ExecutionResult::budgetFailure(
                "mutation-group participant limit exceeded", *op);
          group.participants.push_back(guard);
        }
      }
      (*stagedParticipants)[cursor] = std::move(groups);
    }
  }
  // Checked here, not in the body: a pipeline stage or condition runs the body
  // with the parameter cell standing for the output.
  if (kind == OpcodeKind::SameCell && outCells.size() != 1)
    return {.success       = false,
            .failingClause = *op,
            .errorMessage  = "SameCell expects exactly one output"};
  if (kind == OpcodeKind::ScopedChoice) {
    const auto failScoped = [op](const std::string_view message) {
      return ExecutionResult{.success       = false,
                             .failingClause = *op,
                             .errorMessage  = std::string{message}};
    };
    if (inputCells.size() != 1 || !outCells.empty()) {
      return failScoped(
          "ScopedChoice requires one direct opcode target and no outputs");
    }
    if (!core_.preconditionsOf(*op).empty() ||
        !core_.postconditionsOf(*op).empty() || isMemoized(*op)) {
      return failScoped(
          "ScopedChoice does not support conditions or memoization");
    }
    if (!core_.arena().contains(inputCells.front()) ||
        !getOpcodeKind(inputCells.front())) {
      return failScoped("ScopedChoice target must be a direct opcode cell");
    }
    if (streamSlots_.contains(inputCells.front()) ||
        iteratorSlots_.contains(inputCells.front()) ||
        cellReferences_.contains(inputCells.front())) {
      return failScoped("ScopedChoice target cannot be a register");
    }
  }
  const bool stateful = opcodeInfo(kind).stream;
  const bool contractOp =
      kind == OpcodeKind::MatchContract || kind == OpcodeKind::RequireContract;
  const bool resumeStateOp =
      kind == OpcodeKind::ResumeInit || kind == OpcodeKind::ResumeSet;
  const bool probeLinkOp           = kind == OpcodeKind::ProbeLink;
  const bool fieldProbeOp          = kind == OpcodeKind::VqlFieldProbe;
  const bool maskLinksOp           = kind == OpcodeKind::VqlMaskLinks;
  const auto hasProbeLinkCondition = [this](const auto &clauses) {
    return std::ranges::any_of(clauses, [this](const CellRef clause) {
      const CellRef actual = core_.arena()
                                 .cloneMaster(clause, core_.dims().clone)
                                 .value_or(clause);
      const auto clauseKind = getOpcodeKind(actual);
      return clauseKind && opcodeInfo(*clauseKind).family == Family::Probe;
    });
  };
  const auto hasVqlScalarCondition = [this](const auto &clauses) {
    return std::ranges::any_of(clauses, [this](const CellRef clause) {
      const CellRef actual = core_.arena()
                                 .cloneMaster(clause, core_.dims().clone)
                                 .value_or(clause);
      const auto kind = getOpcodeKind(actual);
      return kind && opcodeInfo(*kind).family == Family::VqlScalar;
    });
  };
  const auto hasHostStateCondition = [this](const auto &clauses) {
    return std::ranges::any_of(clauses, [this](const CellRef clause) {
      const CellRef actual = core_.arena()
                                 .cloneMaster(clause, core_.dims().clone)
                                 .value_or(clause);
      const auto conditionKind = getOpcodeKind(actual);
      return conditionKind && readsHostState(*conditionKind);
    });
  };
  const auto hasFrameCondition = [this](const auto &clauses) {
    return std::ranges::any_of(clauses, [this](const CellRef clause) {
      const CellRef actual = core_.arena()
                                 .cloneMaster(clause, core_.dims().clone)
                                 .value_or(clause);
      const auto conditionKind = getOpcodeKind(actual);
      return conditionKind == OpcodeKind::InvokeFrame ||
             conditionKind == OpcodeKind::ReturnFrame ||
             conditionKind == OpcodeKind::GroupBegin ||
             conditionKind == OpcodeKind::GroupNext;
    });
  };
  const auto hasClosureCondition = [this](const auto &clauses) {
    return std::ranges::any_of(clauses, [this](const CellRef clause) {
      const CellRef actual = core_.arena()
                                 .cloneMaster(clause, core_.dims().clone)
                                 .value_or(clause);
      const auto conditionKind = getOpcodeKind(actual);
      return conditionKind == OpcodeKind::CreateClosure ||
             conditionKind == OpcodeKind::ApplyClosure ||
             conditionKind == OpcodeKind::CheckClosureCall ||
             conditionKind == OpcodeKind::RestoreBindings;
    });
  };
  const auto hasScopedChoiceCondition = [this](const auto &clauses) {
    return std::ranges::any_of(clauses, [this](const CellRef clause) {
      const CellRef actual = core_.arena()
                                 .cloneMaster(clause, core_.dims().clone)
                                 .value_or(clause);
      return getOpcodeKind(actual) == OpcodeKind::ScopedChoice;
    });
  };
  const auto hasGuardCondition = [this](const auto &clauses) {
    return std::ranges::any_of(clauses, [this](const CellRef clause) {
      const CellRef actual = core_.arena()
                                 .cloneMaster(clause, core_.dims().clone)
                                 .value_or(clause);
      const auto conditionKind = getOpcodeKind(actual);
      return conditionKind == OpcodeKind::PushGuard ||
             conditionKind == OpcodeKind::PopGuard ||
             conditionKind == OpcodeKind::CheckGuards ||
             conditionKind == OpcodeKind::OpenGuardScope ||
             conditionKind == OpcodeKind::CloseGuardScope ||
             conditionKind == OpcodeKind::BeginMutationGroup ||
             conditionKind == OpcodeKind::EndMutationGroup;
    });
  };
  if (hasGuardCondition(core_.preconditionsOf(*op)) ||
      hasGuardCondition(core_.postconditionsOf(*op))) {
    return {.success       = false,
            .failingClause = *op,
            .errorMessage  = "guard opcodes cannot run as conditions"};
  }
  if (hasProbeLinkCondition(core_.preconditionsOf(*op)) ||
      hasProbeLinkCondition(core_.postconditionsOf(*op))) {
    return {
        .success = false,
        .errorMessage =
            "ProbeLink/VqlFieldProbe/VqlMaskLinks/VqlMaskProbe cannot run as "
            "conditions"};
  }
  if (hasVqlScalarCondition(core_.preconditionsOf(*op)) ||
      hasVqlScalarCondition(core_.postconditionsOf(*op))) {
    return {.success      = false,
            .errorMessage = "VQL scalar opcodes cannot run as conditions"};
  }
  if (hasHostStateCondition(core_.preconditionsOf(*op)) ||
      hasHostStateCondition(core_.postconditionsOf(*op))) {
    return {.success      = false,
            .errorMessage = "RelationNext/DimByName/Hypertime/CellOfInt/"
                            "IntOfCell/ShapeHolds/EpochOfCell cannot run as "
                            "conditions"};
  }
  if (kind == OpcodeKind::RelationNext) {
    if (!core_.preconditionsOf(*op).empty() ||
        !core_.postconditionsOf(*op).empty())
      return {.success       = false,
              .failingClause = *op,
              .errorMessage  = "RelationNext does not support "
                               "pre/postconditions"};
    if (std::ranges::any_of(
            inputCells,
            [&](const CellRef input) { return core_.hasPipeline(input); }) ||
        std::ranges::any_of(outCells, [&](const CellRef output) {
          return core_.hasPipeline(output);
        }))
      return {.success       = false,
              .failingClause = *op,
              .errorMessage  = "RelationNext does not support parameter "
                               "pipelines"};
  }
  if (hasFrameCondition(core_.preconditionsOf(*op)) ||
      hasFrameCondition(core_.postconditionsOf(*op))) {
    return {.success = false,
            .errorMessage =
                "activation-frame opcodes cannot run as conditions"};
  }
  if (hasClosureCondition(core_.preconditionsOf(*op)) ||
      hasClosureCondition(core_.postconditionsOf(*op))) {
    return {.success      = false,
            .errorMessage = "closure opcodes cannot run as conditions"};
  }
  if (hasScopedChoiceCondition(core_.preconditionsOf(*op)) ||
      hasScopedChoiceCondition(core_.postconditionsOf(*op))) {
    return {.success      = false,
            .errorMessage = "ScopedChoice cannot run as a condition"};
  }
  if (probeLinkOp || fieldProbeOp) {
    if (!core_.preconditionsOf(*op).empty() ||
        !core_.postconditionsOf(*op).empty()) {
      return {.success = false,
              .errorMessage =
                  "ProbeLink/VqlFieldProbe do not support pre/postconditions"};
    }
    if (std::ranges::any_of(
            inputCells,
            [&](const CellRef input) { return core_.hasPipeline(input); }) ||
        std::ranges::any_of(outCells, [&](const CellRef output) {
          return core_.hasPipeline(output);
        })) {
      return {.success = false,
              .errorMessage =
                  "ProbeLink/VqlFieldProbe do not support parameter pipelines"};
    }
    const auto isTypedSlot = [this](const CellRef slot) {
      return streamSlots_.contains(slot) || iteratorSlots_.contains(slot);
    };
    if (std::ranges::any_of(inputCells, isTypedSlot) ||
        std::ranges::any_of(outCells, isTypedSlot)) {
      return {.success = false,
              .errorMessage =
                  "ProbeLink/VqlFieldProbe require scalar reference slots"};
    }
    if (isMemoized(*op))
      return {.success      = false,
              .errorMessage = "ProbeLink/VqlFieldProbe cannot be memoized"};
  }
  if (maskLinksOp && std::ranges::any_of(inputCells, [&](const CellRef input) {
        return streamSlots_.contains(input) || iteratorSlots_.contains(input);
      }))
    return {.success       = false,
            .failingClause = *op,
            .errorMessage  = "VqlMaskLinks requires scalar reference slots"};
  if (opcodeInfo(kind).family == Family::VqlScalar) {
    if (!core_.preconditionsOf(*op).empty() ||
        !core_.postconditionsOf(*op).empty()) {
      return {.success = false,
              .errorMessage =
                  "VQL scalar opcodes do not support pre/postconditions"};
    }
    if (std::ranges::any_of(
            inputCells,
            [&](const CellRef input) { return core_.hasPipeline(input); }) ||
        std::ranges::any_of(outCells, [&](const CellRef output) {
          return core_.hasPipeline(output);
        })) {
      return {.success      = false,
              .errorMessage = "VQL scalar opcodes do not support pipelines"};
    }
    if (isMemoized(*op))
      return {.success      = false,
              .errorMessage = "VQL scalar opcodes cannot be memoized"};
  }
  if (contractOp) {
    if (!core_.preconditionsOf(*op).empty() ||
        !core_.postconditionsOf(*op).empty()) {
      return {.success = false,
              .errorMessage =
                  "contract opcodes do not support pre/postconditions"};
    }
    if (std::ranges::any_of(
            inputCells,
            [&](const CellRef input) { return core_.hasPipeline(input); }) ||
        std::ranges::any_of(outCells, [&](const CellRef output) {
          return core_.hasPipeline(output);
        })) {
      return {.success      = false,
              .errorMessage = "contract opcodes do not support pipelines"};
    }
  }
  if (resumeStateOp) {
    if (!core_.preconditionsOf(*op).empty() ||
        !core_.postconditionsOf(*op).empty()) {
      return {.success = false,
              .errorMessage =
                  "resume-state opcodes do not support pre/postconditions"};
    }
    if (std::ranges::any_of(
            inputCells,
            [&](const CellRef input) { return core_.hasPipeline(input); }) ||
        std::ranges::any_of(outCells, [&](const CellRef output) {
          return core_.hasPipeline(output);
        })) {
      return {.success      = false,
              .errorMessage = "resume-state opcodes do not support pipelines"};
    }
    const auto isTypedSlot = [this](const CellRef slot) {
      return streamSlots_.contains(slot) || iteratorSlots_.contains(slot);
    };
    if (std::ranges::any_of(inputCells, isTypedSlot) ||
        std::ranges::any_of(outCells, isTypedSlot)) {
      return {.success = false,
              .errorMessage =
                  "resume-state opcodes require scalar arena slots"};
    }
    if (isMemoized(*op)) {
      return {.success      = false,
              .errorMessage = "resume-state opcodes cannot be memoized"};
    }
  }
  totalCycles_++;
  const bool streamRefOp =
      kind == OpcodeKind::CopyCellRefs || kind == OpcodeKind::ClearCellRefs ||
      kind == OpcodeKind::MatchContract || kind == OpcodeKind::RequireContract;
  const auto hasStateSlot = [this](const CellRef slot) {
    return streamSlots_.contains(slot) || iteratorSlots_.contains(slot);
  };
  const bool typedStreamUse =
      streamRefOp && (std::ranges::any_of(inputCells, hasStateSlot) ||
                      std::ranges::any_of(outCells, hasStateSlot));
  if (stateful && (!core_.preconditionsOf(*op).empty() ||
                   !core_.postconditionsOf(*op).empty())) {
    return {.success = false,
            .errorMessage =
                "stream and iterator opcodes do not support contracts"};
  }
  if (stateful || typedStreamUse) {
    if (std::ranges::any_of(
            inputCells,
            [&](const CellRef input) { return core_.hasPipeline(input); }) ||
        std::ranges::any_of(outCells, [&](const CellRef output) {
          return core_.hasPipeline(output);
        })) {
      return {.success = false,
              .errorMessage =
                  "stream and iterator opcodes do not support pipelines"};
    }
  }
  if (typedStreamUse) {
    try {
      requireStreamCursor(cursor);
    } catch (const std::exception &error) {
      return {.success      = false,
              .errorMessage = error.what(),
              .fault        = faultOf(error)};
    }
  }

  // 1. Precondition Evaluation (-d.contract)
  std::vector<CellRef> preconds = core_.preconditionsOf(*op);
  for (CellRef clause : preconds) {
    if (!evaluateCondition(clause, {}, {})) {
      return ExecutionResult{
          .success           = false,
          .contractViolation = ContractViolationKind::Precondition,
          .failingClause     = clause,
          .errorMessage      = "Precondition violation: assertion failed"};
    }
  }

  // 2. Input Parameter Preprocessing (+d.grab -> +d.spin)
  std::unordered_set<CellRef> processedIn;
  for (std::size_t index = 0; index < inputCells.size(); ++index) {
    const CellRef paramCell = inputCells[index];
    // A control target is an instruction, and an instruction has a successor,
    // which would read as a parameter pipeline.
    if (const auto target = controlTargetOf(kind);
        target && !target->viaReference && target->operand == index)
      continue;
    if (processedIn.insert(paramCell).second && core_.hasPipeline(paramCell)) {
      try {
        const auto pipelineResult = runPipeline(paramCell);
        if (!pipelineResult.success) {
          return pipelineResult;
        }
      } catch (const std::exception &error) {
        return {.success      = false,
                .errorMessage = error.what(),
                .fault        = faultOf(error)};
      }
    }
  }

  // 3. Snapshot-Before-Write
  std::vector<CellValue> oldInputs;
  oldInputs.reserve(inputCells.size());
  try {
    for (CellRef paramCell : inputCells) {
      if (stateful || kind == OpcodeKind::CopyCellRefs ||
          kind == OpcodeKind::ClearCellRefs ||
          kind == OpcodeKind::MatchContract ||
          kind == OpcodeKind::RequireContract ||
          kind == OpcodeKind::VqlCompare ||
          opcodeInfo(kind).family == Family::VqlScalar ||
          opcodeInfo(kind).family == Family::Probe ||
          kind == OpcodeKind::CellOfInt || kind == OpcodeKind::IntOfCell ||
          kind == OpcodeKind::EpochOfCell || kind == OpcodeKind::ShapeHolds ||
          kind == OpcodeKind::MakeReference ||
          kind == OpcodeKind::CellOfReference ||
          kind == OpcodeKind::FreshnessOfCell ||
          kind == OpcodeKind::ScopedChoice ||
          kind == OpcodeKind::VqlFieldProbe ||
          kind == OpcodeKind::RelationNext) {
        oldInputs.emplace_back(false);
      } else {
        oldInputs.push_back(inputValue(paramCell));
      }
    }
  } catch (const std::exception &error) {
    return {.success      = false,
            .errorMessage = error.what(),
            .fault        = faultOf(error)};
  }

  // 4. Memoization Check (d.cache)
  bool memoHit = false;
  std::vector<CellValue> newOutputs;

  // P15's typed refusal (spec §6.5/M10): a funnel write aimed at an
  // opcodeMap_-registered cell's clone master fails the step — the
  // executing op is the failing clause, matching the numeric faults.
  const auto kindImmutabilityFault = [](CellRef executing) {
    return ExecutionResult{
        .success           = false,
        .contractViolation = ContractViolationKind::KindImmutability,
        .failingClause     = executing,
        .errorMessage      = "P15: write to a registered opcode cell "
                             "refused (kind immutability)"};
  };

  // These operations return cell identities. Content-only memo keys cannot
  // preserve the identity of a current neighbor or an ephemeral value slice.
  const bool memoizable =
      kind != OpcodeKind::Link && kind != OpcodeKind::Break &&
      kind != OpcodeKind::Value && kind != OpcodeKind::MatchContract &&
      kind != OpcodeKind::RequireContract && kind != OpcodeKind::CopyCellRefs &&
      kind != OpcodeKind::ClearCellRefs &&
      kind != OpcodeKind::BranchFalseCell && kind != OpcodeKind::VqlCompare &&
      opcodeInfo(kind).family != Family::VqlScalar &&
      // Identity, not content: equal content must not share a memo entry.
      kind != OpcodeKind::SameCell && kind != OpcodeKind::ScopedChoice &&
      kind != OpcodeKind::ResumeInit && kind != OpcodeKind::ResumeSet &&
      opcodeInfo(kind).family != Family::Probe && !readsHostState(kind) &&
      !publishesLogicReference(kind) && !stateful;
  if (memoizable && isMemoized(*op)) {
    if (const auto key = getMemoKey(*op)) {
      CellRef pin = core_.getOrCreateMemoPin(*key);
      auto cached = core_.lookupMemo(pin, oldInputs);
      if (cached.has_value()) {
        memoHit    = true;
        newOutputs = *cached;
        if (kind == OpcodeKind::Link || kind == OpcodeKind::Break ||
            kind == OpcodeKind::Value || kind == OpcodeKind::CopyCellRefs ||
            kind == OpcodeKind::ClearCellRefs) {
          writeCellReferences(outCells, newOutputs, false, answersAbsent(kind));
        } else {
          for (std::size_t i = 0;
               i < std::min(outCells.size(), newOutputs.size()); ++i) {
            WriteFault fault = WriteFault::None;
            std::ignore      = writeOutput(outCells[i], newOutputs[i], &fault);
            if (fault == WriteFault::OpcodeKind) {
              return kindImmutabilityFault(*op);
            }
          }
        }
      }
    }
  }

  // 5. Opcode Body Execution & Output Write
  std::optional<Mark> boxScalarMark;
  std::optional<CellRef> boxScalarOutput;
  bool boxReferenceSnapshotTaken = false;
  bool hadBoxOutputReference     = false;
  std::optional<CellRef> priorBoxOutputReference;
  if (kind == OpcodeKind::VqlBoxScalar ||
      kind == OpcodeKind::CurrentTimestamp) {
    if (outCells.size() != 1 || !core_.arena().contains(outCells.front()) ||
        streamSlots_.contains(outCells.front()) ||
        iteratorSlots_.contains(outCells.front())) {
      return {.success       = false,
              .failingClause = *op,
              .errorMessage =
                  "scalar-producing opcode output must be one arena slot"};
    }
    boxScalarOutput = outCells.front();
    try {
      boxScalarMark = core_.arena().mark();
    } catch (const std::exception &error) {
      return {.success       = false,
              .failingClause = *op,
              .errorMessage  = error.what(),
              .fault         = faultOf(error)};
    }
  }
  const auto rollbackBoxScalar = [&] {
    if (!boxScalarMark) return;
    zigzag::expectMarkOrder(core_.arena().release(*boxScalarMark));
    boxScalarMark.reset();
    if (boxReferenceSnapshotTaken) {
      if (hadBoxOutputReference) {
        if (const auto found = cellReferences_.find(*boxScalarOutput);
            found != cellReferences_.end()) {
          found->second = priorBoxOutputReference;
        }
      } else {
        cellReferences_.erase(*boxScalarOutput);
      }
    }
  };
  bool jumped = false;
  if (!memoHit) {
    ExecutionResult execRes;
    try {
      execRes =
          executeOpcodeBody(kind, *op, oldInputs, newOutputs, cursor, jumped);
    } catch (const std::exception &error) {
      rollbackBoxScalar();
      return {.success      = false,
              .errorMessage = error.what(),
              .fault        = faultOf(error)};
    }
    if (!execRes.success) {
      rollbackBoxScalar();
      return execRes;
    }

    // Structural reads and value reads return cell handles. Preserve identity
    // so later operations consume the target cell, not the result slot.
    if (kind == OpcodeKind::MatchContract || kind == OpcodeKind::ResumeInit ||
        kind == OpcodeKind::ResumeSet || kind == OpcodeKind::VqlFieldProbe ||
        kind == OpcodeKind::VqlMaskLinks || kind == OpcodeKind::RelationNext) {
      // These handlers atomically publish their reference or scalar outputs.
    } else if (stateful) {
      // Stateful registers write their runtime state and output refs directly.
    } else if (kind == OpcodeKind::Link || kind == OpcodeKind::Break ||
               kind == OpcodeKind::Value || kind == OpcodeKind::CopyCellRefs ||
               kind == OpcodeKind::ClearCellRefs ||
               kind == OpcodeKind::ProbeLink || kind == OpcodeKind::CellOfInt ||
               publishesLogicReference(kind) ||
               kind == OpcodeKind::VqlBoxScalar ||
               kind == OpcodeKind::CurrentTimestamp) {
      if (kind == OpcodeKind::VqlBoxScalar ||
          kind == OpcodeKind::CurrentTimestamp) {
        if (const auto found = cellReferences_.find(*boxScalarOutput);
            found != cellReferences_.end()) {
          hadBoxOutputReference   = true;
          priorBoxOutputReference = found->second;
        }
        boxReferenceSnapshotTaken = true;
        try {
          writeCellReferences(outCells, newOutputs);
          zigzag::expectMarkOrder(core_.arena().discard(*boxScalarMark));
          boxScalarMark.reset();
        } catch (const std::exception &error) {
          rollbackBoxScalar();
          return {.success       = false,
                  .failingClause = *op,
                  .errorMessage  = error.what(),
                  .fault         = faultOf(error)};
        }
      } else {
        writeCellReferences(outCells, newOutputs,
                            kind == OpcodeKind::CopyCellRefs ||
                                kind == OpcodeKind::ClearCellRefs,
                            answersAbsent(kind));
      }
    } else if (kind != OpcodeKind::New && kind != OpcodeKind::Clone &&
               kind != OpcodeKind::Linked) {
      for (std::size_t i = 0; i < std::min(outCells.size(), newOutputs.size());
           ++i) {
        WriteFault fault = WriteFault::None;
        std::ignore      = writeOutput(outCells[i], newOutputs[i], &fault,
                                       kind == OpcodeKind::Find && findAbsent_);
        if (fault == WriteFault::OpcodeKind) {
          return kindImmutabilityFault(*op);
        }
      }
    }

    // 6. Output Parameter Postprocessing (-d.grab -> +d.spin)
    if (!stateful) {
      std::unordered_set<CellRef> processedOut;
      for (CellRef outCell : outCells) {
        if (processedOut.insert(outCell).second && core_.hasPipeline(outCell)) {
          try {
            const auto pipelineResult = runPipeline(outCell);
            if (!pipelineResult.success) {
              return pipelineResult;
            }
          } catch (const std::exception &error) {
            return {.success      = false,
                    .errorMessage = error.what(),
                    .fault        = faultOf(error)};
          }
        }
      }
    }
  }

  // 7. Postcondition Evaluation (+d.contract)
  std::vector<CellValue> finalOutputs;
  if (!stateful) {
    finalOutputs.reserve(outCells.size());
    for (CellRef outCell : outCells) {
      finalOutputs.push_back(core_.render(outCell).value());
    }
  }

  std::vector<CellRef> postconds = core_.postconditionsOf(*op);
  for (CellRef clause : postconds) {
    if (!evaluateCondition(clause, oldInputs, finalOutputs)) {
      return ExecutionResult{
          .success           = false,
          .contractViolation = ContractViolationKind::Postcondition,
          .failingClause     = clause,
          .errorMessage      = "Postcondition violation: assertion failed"};
    }
  }

  if (stagedParticipants) mutationGroups_.swap(*stagedParticipants);

  // 8. Memoization Record (on Miss)
  if (!memoHit && memoizable) {
    if (const auto key = getMemoKey(*op)) {
      CellRef pin = core_.getOrCreateMemoPin(*key);
      core_.recordMemo(pin, oldInputs, finalOutputs);
    }
  }

  // 9. Advance Cursor
  if (!jumped) {
    const auto nextOp = core_.arena().linked(*op, core_.dims().spin, false);
    if (!nextOp && activationDepth(cursor) != 0)
      return {.success = false,
              .errorMessage =
                  "activation-frame body ended without ReturnFrame"};
    if (!nextOp) {
      const auto guards = guardStacks_.find(cursor);
      if (guards != guardStacks_.end() && guards->second &&
          !guards->second->empty())
        return {.success       = false,
                .failingClause = *op,
                .errorMessage  = "cursor finished with an active guard"};
      if (mutationGroupActive(cursor))
        return {.success       = false,
                .failingClause = *op,
                .errorMessage =
                    "cursor finished with an active mutation group"};
      if (guardScopes_.contains(cursor))
        return {.success       = false,
                .failingClause = *op,
                .errorMessage  = "cursor finished with an active guard scope"};
    }
    setCursorOpcode(cursor, nextOp);
  }

  return ExecutionResult{.success           = true,
                         .contractViolation = ContractViolationKind::None,
                         .failingClause     = std::nullopt,
                         .errorMessage      = ""};
}

ExecutionResult VortexVM::prepareTypeContract(OpcodeKind kind, CellRef opcode) {
  if (kind != OpcodeKind::MatchContract) return {.success = true};
  const auto slots = outputsOf(opcode);
  if (slots.empty()) {
    return {.success = false, .errorMessage = "invalid contract output slots"};
  }
  try {
    for (const auto slot : std::span(slots).subspan(1)) {
      if (const auto found = cellReferences_.find(slot);
          found != cellReferences_.end()) {
        found->second.reset();
      } else {
        cellReferences_.emplace(slot, std::nullopt);
      }
    }
    const bool invalidOutput =
        std::ranges::any_of(slots, [this](const CellRef slot) {
          return !core_.arena().contains(slot) || streamSlots_.contains(slot) ||
                 iteratorSlots_.contains(slot);
        });
    if (invalidOutput) {
      return {.success = false,
              .errorMessage =
                  "contract output slots must be scalar arena cells"};
    }
    cellReferences_.erase(slots.front());
    clearTypedRegister(slots.front());
    core_.writeValue(slots.front(), 0, std::nullopt, CellValue{false});
  } catch (const std::exception &error) {
    for (const auto slot : std::span(slots).subspan(1)) {
      if (const auto found = cellReferences_.find(slot);
          found != cellReferences_.end())
        found->second.reset();
    }
    return {.success      = false,
            .errorMessage = error.what(),
            .fault        = faultOf(error)};
  }
  return {.success = true};
}

ExecutionResult VortexVM::run(CellRef cursor, std::size_t maxCycles,
                              std::stop_token stopToken) {
  if (hasScopedChoices() && !scopedChoicesOwnedBy(cursor)) {
    return {.success = false,
            .errorMessage =
                "execution cursor does not match the active scoped choice"};
  }
  // A run nested in an opcode meters its own steps and hands the outer step's
  // room back.
  struct RoomRestore {
    VortexVM &vm;
    std::optional<std::uint64_t> room;
    std::uint64_t surcharge;
    ~RoomRestore() {
      vm.cycleRoom_      = room;
      vm.cycleSurcharge_ = surcharge;
    }
  } const restoreRoom{*this, cycleRoom_, cycleSurcharge_};
  for (std::size_t i = 0; i < maxCycles; ++i) {
    if (stopToken.stop_requested()) {
      abortOwnedMutationGroups(cursor, std::nullopt);
      return ExecutionResult{.success           = false,
                             .contractViolation = ContractViolationKind::None,
                             .failingClause     = std::nullopt,
                             .errorMessage      = "Cancelled by cut"};
    }
    const auto op = getCursorOpcode(cursor);
    if (!op) {
      if (mutationGroupActive(cursor)) {
        abortOwnedMutationGroups(cursor, std::nullopt);
        return {.success = false,
                .errorMessage =
                    "cursor finished with an active mutation group"};
      }
      if (hasScopedChoices()) {
        return {.success      = false,
                .errorMessage = "cursor finished with an active scoped choice"};
      }
      if (activationDepth(cursor) != 0)
        return {.success = false,
                .errorMessage =
                    "activation frame lost its cursor continuation"};
      if (const auto guards = guardStacks_.find(cursor);
          guards != guardStacks_.end() && guards->second &&
          !guards->second->empty())
        return {.success      = false,
                .errorMessage = "cursor finished with an active guard"};
      if (pendingGuardChecks_.contains(cursor))
        return {.success = false,
                .errorMessage =
                    "cursor finished with pending guard validation"};
      if (guardScopes_.contains(cursor))
        return {.success      = false,
                .errorMessage = "cursor finished with an active guard scope"};
      return ExecutionResult{.success           = true,
                             .contractViolation = ContractViolationKind::None,
                             .failingClause     = std::nullopt,
                             .errorMessage      = "Finished"};
    }
    auto kind = getOpcodeKind(*op);
    if (kind && *kind == OpcodeKind::Halt) {
      if (mutationGroupActive(cursor)) {
        abortOwnedMutationGroups(cursor, std::nullopt);
        return {.success      = false,
                .errorMessage = "Halt reached with an active mutation group"};
      }
      if (hasScopedChoices()) {
        return {.success      = false,
                .errorMessage = "Halt reached with an active scoped choice"};
      }
      if (activationDepth(cursor) != 0)
        return {.success      = false,
                .errorMessage = "Halt reached with an active activation frame"};
      if (const auto guards = guardStacks_.find(cursor);
          guards != guardStacks_.end() && guards->second &&
          !guards->second->empty())
        return {.success      = false,
                .errorMessage = "Halt reached with an active guard"};
      if (pendingGuardChecks_.contains(cursor))
        return {.success      = false,
                .errorMessage = "Halt reached with pending guard validation"};
      if (guardScopes_.contains(cursor))
        return {.success      = false,
                .errorMessage = "Halt reached with an active guard scope"};
      return ExecutionResult{.success           = true,
                             .contractViolation = ContractViolationKind::None,
                             .failingClause     = std::nullopt,
                             .errorMessage      = "Halted"};
    }
    cycleRoom_      = maxCycles - i - 1;
    cycleSurcharge_ = 0;
    auto res        = step(cursor);
    if (!res.success) {
      return res;
    }
    i += static_cast<std::size_t>(cycleSurcharge_);
  }
  return ExecutionResult::budgetFailure(std::string{maxCyclesMessage});
}

std::size_t VortexVM::stepScheduler(std::stop_token stopToken) {
  if (stopToken.stop_requested()) {
    for (const auto cursor : activeCursors())
      abortOwnedMutationGroups(cursor, std::nullopt);
    return 0;
  }
  std::size_t executed         = 0;
  std::vector<CellRef> cursors = activeCursors();

  // Stage 0 instrumentation (vortex-multithreading-study.md §3.6): time one
  // cooperative scheduler tick over all active cursors. Because every cursor
  // steps serially over the one shared arena, this wall time grows linearly
  // with the cursor count -- the measurement that proves the single arena is
  // the serialization point. The guard skips the clock reads when the
  // category is disabled, so an instrumented build pays nothing by default.
  static const auto schedLogger = gleditor::logging::category("vortex.sched");
  const bool trace              = schedLogger->should_log(spdlog::level::trace);
  const auto tickStart          = trace ? std::chrono::steady_clock::now()
                                        : std::chrono::steady_clock::time_point{};

  for (CellRef cursor : cursors) {
    if (stopToken.stop_requested()) {
      for (const auto active : cursors)
        abortOwnedMutationGroups(active, std::nullopt);
      break;
    }
    const auto op = getCursorOpcode(cursor);
    if (op) {
      auto res = step(cursor);
      if (res.success) {
        executed++;
      }
    }
  }

  if (trace) {
    const auto elapsedNs = std::chrono::duration_cast<std::chrono::nanoseconds>(
                               std::chrono::steady_clock::now() - tickStart)
                               .count();
    schedLogger->trace(
        "tick: cursors={} executed={} elapsed_ns={} ns_per_cursor={}",
        cursors.size(), executed, elapsedNs,
        cursors.empty() ? 0
                        : elapsedNs / static_cast<long long>(cursors.size()));
  }

  return executed;
}

} // namespace zigzag::vortex
