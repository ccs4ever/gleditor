#include "common/xanadu/vortex/closure_witness.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"

#include <algorithm>
#include <limits>
#include <optional>
#include <stdexcept>
#include <unordered_set>

#include "common/xanadu/store.hpp"
#include "common/xanadu/vortex/path_cells.hpp"
#include "common/xanadu/zigzag/arena_savepoint.hpp"
#include "common/xanadu/zigzag/arena_topology_copy.hpp"

namespace zigzag::vortex {
namespace {

ExecutionResult invalidStreamOperation(const std::string_view message) {
  return {.success = false, .errorMessage = std::string{message}};
}

} // namespace

void VortexVM::clearTypedRegister(const CellRef slot) {
  streamSlots_.erase(slot);
  iteratorSlots_.erase(slot);
  groupIteratorSlots_.erase(slot);
  streams_.erase(slot);
  iterators_.erase(slot);
  groupIterators_.erase(slot);
}

void VortexVM::copyRegister(const CellRef from, const CellRef to) {
  const auto copyEntry = [&](auto &table) {
    const auto found = table.find(from);
    if (found == table.end()) {
      table.erase(to);
    } else if constexpr (requires { found->second; }) {
      auto held = found->second;
      table.insert_or_assign(to, std::move(held));
    } else {
      table.insert(to);
    }
  };
#define VORTEX_COPY_REGISTER(member, field, type, cls, restore, group,         \
                             backing)                                          \
  VORTEX_CELL_TABLE_##backing(copyEntry(member);)
  VORTEX_VM_CELL_TABLES(VORTEX_COPY_REGISTER)
#undef VORTEX_COPY_REGISTER
  const auto origin = core_.originOf(from);
  core_.writeValue(to, 0, std::nullopt,
                   core_.render(from).value_or(absentAnswer()));
  if (origin) core_.setOrigin(to, *origin);
}

void VortexVM::keepBodyLocals(const CellRef frame, const CellRef head) {
  auto &arena      = core_.arena();
  const auto &dims = core_.dims();
  const auto along = core_.findDimension(bodyLocalsDimensionName);
  const auto descriptor =
      along ? arena.linked(head, dims.values, zigzag::Posward) : std::nullopt;
  if (!descriptor || !arena.linked(*descriptor, *along, zigzag::Posward))
    return;
  const auto names = core_.makeReference(*descriptor);
  if (!names) return;
  zigzag::expectWritten(
      arena.link(frame, dims.values, zigzag::Posward, *names));
  CellRef last = *names;
  for (auto local = arena.linked(*descriptor, *along, zigzag::Posward); local;
       local      = arena.linked(*local, *along, zigzag::Posward)) {
    arena.consumeWork();
    const auto kept = arena.makeCell();
    copyRegister(runtimeSlot(*local), kept);
    zigzag::expectWritten(arena.link(last, dims.step, zigzag::Posward, kept));
    last = kept;
  }
}

void VortexVM::restoreCallerVars(const CellRef cursor,
                                 const std::optional<CellRef> callerVars) {
  auto &arena       = core_.arena();
  const auto &dims  = core_.dims();
  const DimRef vars = dims.vars;
  // The newest binding of each of the program's variables since the call.
  std::vector<CellRef> kept;
  std::unordered_set<std::string_view> names;
  for (const CellRef var : zigzag::rankAfter(arena, cursor, vars)) {
    if (var == callerVars) break;
    if (arena.linked(var, dims.stack, zigzag::Posward) == var &&
        names.insert(arena.textOf(var)).second)
      kept.push_back(var);
  }
  auto head = callerVars;
  // Copies, because a choice point inside the call may still hold the rank the
  // originals stand on.
  for (const CellRef var : kept | std::views::reverse) {
    const auto held = arena.linked(var, dims.values, zigzag::Posward);
    if (!held) continue;
    const CellRef copy  = arena.makeCell(std::string{arena.textOf(var)});
    const CellRef value = arena.makeCell();
    core_.writeValue(value, 0, std::nullopt, core_.render(*held).value());
    if (const auto origin = core_.originOf(*held))
      core_.setOrigin(value, *origin);
    zigzag::expectWritten(
        arena.link(copy, dims.values, zigzag::Posward, value));
    zigzag::expectWritten(arena.link(copy, dims.stack, zigzag::Posward, copy));
    zigzag::expectWritten(arena.link(copy, vars, zigzag::Posward, head));
    head = copy;
  }
  zigzag::expectWritten(arena.link(cursor, vars, zigzag::Posward, head));
}

void VortexVM::restoreBodyLocals(const CellRef frame) {
  auto &arena      = core_.arena();
  const auto &dims = core_.dims();
  const auto names = arena.linked(frame, dims.values, zigzag::Posward);
  if (!names) return;
  const auto along      = core_.findDimension(bodyLocalsDimensionName);
  const auto descriptor = core_.referenceTarget(*names);
  if (!along || !descriptor) return;
  auto kept = arena.linked(*names, dims.step, zigzag::Posward);
  for (auto local = arena.linked(*descriptor, *along, zigzag::Posward);
       local && kept; local = arena.linked(*local, *along, zigzag::Posward)) {
    arena.consumeWork();
    copyRegister(*kept, runtimeSlot(*local));
    eraseBackingKey(*kept);
    kept = arena.linked(*kept, dims.step, zigzag::Posward);
  }
}

void VortexVM::requireStreamCursor(const CellRef cursor) {
  if (const auto owner = streamCursor_; owner && *owner != cursor) {
    const auto pc       = getCursorOpcode(*owner);
    const auto finished = !pc || getOpcodeKind(*pc) == OpcodeKind::Halt;
    if (!finished) {
      throw std::runtime_error(
          "Vortex VM supports one active stream cursor at a time");
    }
    if (!choiceStack_.empty()) {
      throw std::runtime_error(
          "stream cursor ownership cannot change while choice points remain");
    }
    clearStreamOwnership();
  } else if (!owner && !choiceStack_.empty()) {
    const bool scopedOwner =
        hasScopedChoices() &&
        std::ranges::all_of(choiceStack_, [cursor](const ChoicePoint &choice) {
          return choice.cursor == cursor;
        });
    if (!scopedOwner) {
      throw std::runtime_error("stream cursor ownership cannot start while "
                               "ordinary choice points remain");
    }
  }
  streamCursor_ = cursor;
}

VortexVM *VortexVM::setStreamOwner(const std::optional<CellRef> owner) {
  if (const auto current = streamCursor_; current && current != owner) {
    const auto pc = getCursorOpcode(*current);
    if (pc && getOpcodeKind(*pc) != OpcodeKind::Halt)
      throw std::runtime_error(
          "Vortex VM supports one active stream cursor at a time");
  }
  streamCursor_ = owner;
  return this;
}

std::vector<CellRef> VortexVM::resultCells(const CellRef slot) const {
  std::vector<CellRef> result;
  if (!iteratorSlots_.contains(slot)) {
    if (const auto found = streams_.find(slot);
        found != streams_.end() && found->second)
      result.reserve(found->second->size());
  }
  forEachResultCell(slot, [&](const CellRef cell) { result.push_back(cell); });
  return result;
}

void VortexVM::forEachResultCell(
    const CellRef slot,
    gleditor::cpp26::function_ref<void(CellRef)> visitor) const {
  if (isGroupsPort(slot))
    throw std::runtime_error("private Groups port cannot be read as a cell");
  if (iteratorSlots_.contains(slot)) return;
  if (const auto found = streams_.find(slot); found != streams_.end()) {
    if (found->second)
      for (const CellRef cell : *found->second) visitor(cell);
    return;
  }
  if (streamSlots_.contains(slot)) return;
  if (const auto found = cellReferences_.find(slot);
      found != cellReferences_.end()) {
    if (found->second && core_.arena().contains(*found->second))
      visitor(*found->second);
    return;
  }
  if (core_.arena().contains(slot)) visitor(slot);
}

ExecutionResult VortexVM::executeCellRefCopy(const OpcodeKind kind,
                                             const CellRef opcode,
                                             std::vector<CellValue> &outputs) {
  const auto sourceSlots = inputsOf(opcode);
  const auto targetSlots = outputsOf(opcode);
  const auto refuse      = [opcode](std::string message) {
    return ExecutionResult{.success       = false,
                                .failingClause = opcode,
                                .errorMessage  = std::move(message)};
  };
  for (const CellRef target : targetSlots)
    if (isGroupsPort(target))
      return refuse("generic copy output cannot target a private Groups port");
  struct SourceSnapshot {
    enum class Kind {
      Scalar,
      Stream,
      Iterator,
      GroupIterator
    } kind{Kind::Scalar};
    std::optional<CellRef> scalar;
    std::shared_ptr<std::vector<CellRef>> stream;
    std::shared_ptr<IteratorState> iterator;
    std::shared_ptr<GroupIteratorState> groupIterator;
  };
  std::vector<SourceSnapshot> sources;
  if (kind == OpcodeKind::CopyCellRefs) {
    sources.reserve(targetSlots.size());
    for (std::size_t index = 0; index < targetSlots.size(); ++index) {
      if (index >= sourceSlots.size()) {
        sources.push_back({.scalar = std::nullopt});
        continue;
      }
      const CellRef source = sourceSlots[index];
      if (isGroupsPort(source))
        return refuse("generic copy cannot read a private Groups port");
      if (groupIteratorSlots_.contains(source)) {
        const auto found = groupIterators_.find(source);
        sources.push_back({.kind          = SourceSnapshot::Kind::GroupIterator,
                           .groupIterator = found != groupIterators_.end()
                                                ? found->second
                                                : nullptr});
      } else if (streamSlots_.contains(source)) {
        const auto found = streams_.find(source);
        sources.push_back(
            {.kind   = SourceSnapshot::Kind::Stream,
             .stream = found != streams_.end()
                           ? found->second
                           : std::make_shared<std::vector<CellRef>>()});
      } else if (iteratorSlots_.contains(source)) {
        const auto found = iterators_.find(source);
        sources.push_back(
            {.kind     = SourceSnapshot::Kind::Iterator,
             .iterator = found != iterators_.end() ? found->second : nullptr});
      } else {
        sources.push_back({.scalar = resultCell(source)});
      }
    }
  } else {
    for (const CellRef source : sourceSlots)
      if (isGroupsPort(source))
        return refuse("generic clear cannot read a private Groups port");
  }
  outputs.reserve(targetSlots.size());
  for (std::size_t index = 0; index < targetSlots.size(); ++index) {
    const CellRef target = targetSlots[index];
    if (kind == OpcodeKind::ClearCellRefs) {
      cellReferences_.erase(target);
      if (streamSlots_.contains(target))
        streams_[target] = std::make_shared<std::vector<CellRef>>();
      if (iteratorSlots_.contains(target)) iterators_.erase(target);
      if (groupIteratorSlots_.contains(target)) groupIterators_.erase(target);
      groupIteratorSlots_.erase(target);
      outputs.emplace_back(registerOf(std::nullopt));
      continue;
    }

    const auto &source = sources[index];
    if (source.kind == SourceSnapshot::Kind::Stream) {
      streamSlots_.insert(target);
      iteratorSlots_.erase(target);
      groupIteratorSlots_.erase(target);
      groupIterators_.erase(target);
      cellReferences_.erase(target);
      streams_.insert_or_assign(target, source.stream);
      iterators_.erase(target);
      outputs.emplace_back(registerOf(std::nullopt));
    } else if (source.kind == SourceSnapshot::Kind::GroupIterator) {
      iteratorSlots_.insert(target);
      groupIteratorSlots_.insert(target);
      groupIterators_.erase(target);
      if (source.groupIterator)
        groupIterators_.insert_or_assign(target, source.groupIterator);
      cellReferences_.erase(target);
      streamSlots_.erase(target);
      streams_.erase(target);
      iterators_.erase(target);
      outputs.emplace_back(registerOf(std::nullopt));
    } else if (source.kind == SourceSnapshot::Kind::Iterator) {
      iteratorSlots_.insert(target);
      groupIteratorSlots_.erase(target);
      groupIterators_.erase(target);
      cellReferences_.erase(target);
      if (source.iterator)
        iterators_.insert_or_assign(target, source.iterator);
      else
        iterators_.erase(target);
      streamSlots_.erase(target);
      streams_.erase(target);
      outputs.emplace_back(registerOf(std::nullopt));
    } else {
      clearTypedRegister(target);
      // A source slot that names no cell copies as absent, a value, so the
      // copy keeps what the source said instead of a number standing for it.
      outputs.emplace_back(
          source.scalar ? CellValue{static_cast<std::int64_t>(*source.scalar)}
                        : absentAnswer());
    }
  }
  return {};
}

ExecutionResult VortexVM::projectStream(const CellRef in,
                                        const EdgeSelection &selection,
                                        const CellRef slot,
                                        const std::string_view name) {
  std::vector<CellRef> subjects;
  if (iteratorSlots_.contains(in)) {
    return invalidStreamOperation(
        "an iterator register cannot be projected as a stream");
  }
  if (const auto found = streams_.find(in); found != streams_.end()) {
    if (found->second)
      subjects.insert(subjects.end(), found->second->begin(),
                      found->second->end());
  } else if (streamSlots_.contains(in)) {
    // empty stream
  } else if (const auto cell = resultCell(in)) {
    subjects.push_back(*cell);
  }

  // One cycle for each cell the copy will mint, asked as the walk finds it so
  // that a run out of cycles stops before the first copy is made: the cost of
  // a copy is the size of what it copies, and a single cycle for the step hid
  // that.
  bool spent        = false;
  const auto charge = [&] {
    if (chargeCycle()) return true;
    spent = true;
    return false;
  };
  std::vector<CellRef> minted;
  auto copied =
      copyTopology(core_.arena(), subjects, selection, core_.dims().clone,
                   core_.dims().runtimeObjectClaim, charge, &minted);
  if (!copied) {
    if (spent)
      return ExecutionResult::budgetFailure(std::string{maxCyclesMessage},
                                            BudgetDimension::Cycles);
    return invalidStreamOperation(std::string{name} +
                                  " refused: " + toString(copied.error()));
  }
  // A copied closure is a new identity: the box the copy carried records the
  // epoch of the cell it was copied from.
  refreshClosureWitnesses(core_, minted);
  streamSlots_.insert(slot);
  iteratorSlots_.erase(slot);
  cellReferences_.erase(slot);
  iterators_.erase(slot);
  streams_[slot] = std::make_shared<std::vector<CellRef>>(std::move(*copied));
  return {};
}

ExecutionResult
VortexVM::executeStreamOpcode(const OpcodeKind kind, const CellRef opcode,
                              std::vector<CellValue> &outputs,
                              const std::optional<CellRef> cursor) {
  if (!cursor) {
    return invalidStreamOperation(
        "stream and iterator opcodes require a VM cursor");
  }
  if (kind != OpcodeKind::GroupBegin && kind != OpcodeKind::GroupNext)
    requireStreamCursor(*cursor);
  const auto inputs = inputsOf(opcode);
  const auto slots  = outputsOf(opcode);
  if (slots.empty())
    return invalidStreamOperation(
        "stream and iterator opcodes require output registers");

  switch (kind) {
  case OpcodeKind::StreamClear: {
    if (!acceptsOperands(OpcodeKind::StreamClear, inputs.size(), slots.size()))
      return invalidStreamOperation("StreamClear expects one output register");
    const CellRef slot = slots.front();
    streamSlots_.insert(slot);
    iteratorSlots_.erase(slot);
    cellReferences_.erase(slot);
    iterators_.erase(slot);
    streams_[slot] = std::make_shared<std::vector<CellRef>>();
    break;
  }
  case OpcodeKind::StreamAppend: {
    if (!acceptsOutputs(OpcodeKind::StreamAppend, slots.size()))
      return invalidStreamOperation("StreamAppend expects one output register");
    const CellRef target = slots.front();
    struct InputSnapshot {
      std::shared_ptr<const std::vector<CellRef>> cells;
      std::size_t selfCount{0};
    };
    std::vector<InputSnapshot> snapshots;
    snapshots.reserve(inputs.size());
    for (const CellRef input : inputs) {
      if (iteratorSlots_.contains(input))
        return invalidStreamOperation(
            "an iterator register cannot be appended as a stream");
      const auto found = streams_.find(input);
      if (found != streams_.end()) {
        if (input == target) {
          snapshots.push_back(
              {.selfCount = found->second ? found->second->size() : 0});
        } else if (found->second) {
          snapshots.push_back({.cells = found->second});
        } else {
          snapshots.emplace_back();
        }
        continue;
      }
      if (streamSlots_.contains(input)) {
        snapshots.emplace_back();
      } else if (const auto cell = resultCell(input)) {
        snapshots.push_back(
            {.cells = std::make_shared<const std::vector<CellRef>>(1, *cell)});
      } else {
        snapshots.emplace_back();
      }
    }

    for (const auto &snapshot : snapshots) {
      if (snapshot.cells) {
        for (std::size_t i = 0; i < snapshot.cells->size(); ++i)
          core_.arena().consumeWork();
      }
      for (std::size_t i = 0; i < snapshot.selfCount; ++i)
        core_.arena().consumeWork();
    }

    auto accumulated = streams_.find(target);
    std::shared_ptr<std::vector<CellRef>> values =
        accumulated == streams_.end() ? nullptr : accumulated->second;
    const bool sharedWithOtherState = values && values.use_count() > 2;
    if (!values) {
      values = std::make_shared<std::vector<CellRef>>();
    } else if (sharedWithOtherState) {
      values = std::make_shared<std::vector<CellRef>>(*values);
    }
    for (const auto &snapshot : snapshots) {
      if (snapshot.cells) {
        values->insert(values->end(), snapshot.cells->begin(),
                       snapshot.cells->end());
      }
      for (std::size_t i = 0; i < snapshot.selfCount; ++i) {
        const CellRef cell = (*values)[i];
        values->push_back(cell);
      }
    }
    streamSlots_.insert(target);
    iteratorSlots_.erase(target);
    cellReferences_.erase(target);
    iterators_.erase(target);
    streams_[target] = std::move(values);
    break;
  }
  case OpcodeKind::StreamBegin:
  case OpcodeKind::StreamReverseBegin: {
    if (!acceptsOutputs(kind, slots.size()))
      return invalidStreamOperation(
          "StreamBegin expects one iterator register");
    std::vector<std::shared_ptr<const std::vector<CellRef>>> chunks;
    for (const CellRef input : inputs) {
      if (iteratorSlots_.contains(input))
        return invalidStreamOperation(
            "StreamBegin cannot snapshot an iterator register");
      // Each input can create a chunk even when it carries no stream members.
      // Finish this charged preparation before replacing the target iterator.
      core_.arena().consumeWork();
      const auto found = streams_.find(input);
      if (found != streams_.end()) {
        if (found->second) chunks.push_back(found->second);
        continue;
      }
      if (streamSlots_.contains(input)) continue;
      if (const auto cell = resultCell(input)) {
        chunks.push_back(
            std::make_shared<const std::vector<CellRef>>(1, *cell));
      }
    }
    const CellRef target = slots.front();
    iteratorSlots_.insert(target);
    streamSlots_.erase(target);
    streams_.erase(target);
    cellReferences_.erase(target);
    SequenceIteratorState state{.chunks = std::move(chunks)};
    state.reverse = kind == OpcodeKind::StreamReverseBegin;
    if (state.reverse) state.chunkIndex = state.chunks.size();
    iterators_[target] = std::make_shared<IteratorState>(std::move(state));
    break;
  }
  case OpcodeKind::RankBegin: {
    if (!acceptsOperands(OpcodeKind::RankBegin, inputs.size(), slots.size()))
      return invalidStreamOperation(
          "RankBegin expects anchor, dimension, direction, and one iterator");
    const auto anchor    = resultCell(inputs[0]);
    const auto dimension = dimensionOperand(OpcodeKind::RankBegin, inputs);
    const auto dirValue  = inputValue(inputs[2]);
    if (!dimension)
      return invalidStreamOperation(
          "RankBegin dimension must be a dimension cell");
    if (!std::holds_alternative<std::int64_t>(dirValue))
      return invalidStreamOperation("RankBegin direction must be an integer");
    const auto rawDirection = std::get<std::int64_t>(dirValue);
    if (rawDirection != -1 && rawDirection != 1)
      return invalidStreamOperation("RankBegin has an invalid direction");
    RankIteratorState state{
        .current   = anchor,
        .start     = anchor,
        .dimension = *dimension,
        .direction = rawDirection < 0 ? DimVector::NEG : DimVector::POS,
        .done      = !anchor,
    };
    if (anchor) {
      if (!core_.arena().contains(*anchor))
        return invalidStreamOperation("RankBegin anchor is not a cell");
      state.seen.insert(*anchor);
    }
    const CellRef target = slots.front();
    iteratorSlots_.insert(target);
    streamSlots_.erase(target);
    streams_.erase(target);
    cellReferences_.erase(target);
    iterators_[target] = std::make_shared<IteratorState>(std::move(state));
    break;
  }
  case OpcodeKind::IteratorNext: {
    if (!acceptsOperands(OpcodeKind::IteratorNext, inputs.size(), slots.size()))
      return invalidStreamOperation(
          "IteratorNext expects one iterator and item/presence outputs");
    const CellRef source = inputs.front();
    if (source == slots[0] || source == slots[1] || slots[0] == slots[1])
      return invalidStreamOperation(
          "IteratorNext requires distinct iterator, item, and presence slots");
    if (!iteratorSlots_.contains(source))
      return invalidStreamOperation("IteratorNext input is not an iterator");
    const auto found = iterators_.find(source);
    if (found == iterators_.end() || !found->second)
      return invalidStreamOperation("IteratorNext iterator is not initialized");
    if (found->second.use_count() != 1) // unique() is gone in C++20
      found->second = std::make_shared<IteratorState>(*found->second);

    std::optional<CellRef> item;
    if (auto *sequence = std::get_if<SequenceIteratorState>(&*found->second)) {
      while (sequence->reverse
                 ? sequence->chunkIndex > 0
                 : sequence->chunkIndex < sequence->chunks.size()) {
        const auto chunkIndex =
            sequence->reverse ? sequence->chunkIndex - 1 : sequence->chunkIndex;
        const auto &chunk = sequence->chunks[chunkIndex];
        if (chunk && sequence->index < chunk->size()) {
          core_.arena().consumeWork();
          const auto index = sequence->reverse
                                 ? chunk->size() - 1 - sequence->index
                                 : sequence->index;
          item             = (*chunk)[index];
          ++sequence->index;
          break;
        }
        core_.arena().consumeWork();
        if (sequence->reverse)
          --sequence->chunkIndex;
        else
          ++sequence->chunkIndex;
        sequence->index = 0;
      }
    } else {
      auto &rank = std::get<RankIteratorState>(*found->second);
      if (!rank.done && rank.current && rank.dimension) {
        core_.arena().consumeWork();
        const auto next = core_.arena().linkedMinting(
            *rank.current, *rank.dimension, rank.direction);
        if (!next || rank.seen.contains(*next)) {
          rank.done = true;
        } else {
          item         = *next;
          rank.current = *next;
          rank.seen.insert(*next);
        }
      } else {
        rank.done = true;
      }
    }

    const CellRef itemSlot    = slots[0];
    const CellRef presentSlot = slots[1];
    streamSlots_.erase(itemSlot);
    iteratorSlots_.erase(itemSlot);
    streams_.erase(itemSlot);
    iterators_.erase(itemSlot);
    writeCellReferences(std::span<const CellRef>{&itemSlot, 1},
                        {registerOf(item)});
    core_.writeValue(presentSlot, 0, std::nullopt, CellValue{item.has_value()});
    cellReferences_.erase(presentSlot);
    streamSlots_.erase(presentSlot);
    iteratorSlots_.erase(presentSlot);
    streams_.erase(presentSlot);
    iterators_.erase(presentSlot);
    break;
  }
  case OpcodeKind::GroupBegin: {
    if (!acceptsOperands(OpcodeKind::GroupBegin, inputs.size(), slots.size()))
      return invalidStreamOperation(
          "GroupBegin expects one Groups port and one iterator output");
    const CellRef source = inputs.front();
    const CellRef target = slots.front();
    if (target == source || isGroupsPort(target) ||
        !core_.arena().contains(target) || getOpcodeKind(target))
      return invalidStreamOperation(
          "GroupBegin output must be a distinct public iterator slot");
    const auto ownerFound = groupOwners_.find(source);
    if (ownerFound == groupOwners_.end())
      return invalidStreamOperation("GroupBegin input is not a Groups port");
    const auto owner  = ownerFound->second.lock();
    const auto frames = activationFrames_.find(*cursor);
    if (!owner || frames == activationFrames_.end() || frames->second.empty() ||
        frames->second.back() != owner)
      return invalidStreamOperation(
          "GroupBegin requires the Groups port of the top activation");
    const auto payload = owner->groupsByBacking.find(source);
    if (payload == owner->groupsByBacking.end() || !payload->second)
      return invalidStreamOperation("GroupBegin Groups payload is unavailable");
    try {
      requireStreamCursor(*cursor);
    } catch (const std::exception &error) {
      return invalidStreamOperation(error.what()).causedBy(error);
    }
    auto state = std::make_shared<GroupIteratorState>(
        owner, payload->second, owner->activationId, *cursor, source);
    // The call touches one slot in seven tables. Journalling those keys costs
    // what the call changes; the whole-table copies it replaces cost the size
    // of every binding the VM holds.
    SetUndo groupIteratorSlots(groupIteratorSlots_, frameProbe_);
    SetUndo iteratorSlots(iteratorSlots_, frameProbe_);
    MapUndo<GroupIteratorMap> groupIterators(groupIterators_, frameProbe_);
    MapUndo<IteratorMap> iterators(iterators_, frameProbe_);
    SetUndo streamSlots(streamSlots_, frameProbe_);
    MapUndo<StreamMap> streams(streams_, frameProbe_);
    MapUndo<CellReferenceMap> references(cellReferences_, frameProbe_);
    try {
      groupIteratorSlots.insert(target);
      iteratorSlots.insert(target);
      groupIterators.set(target, std::move(state));
      iterators.erase(target);
      streamSlots.erase(target);
      streams.erase(target);
      references.erase(target);
    } catch (...) {
      groupIteratorSlots.rollback();
      iteratorSlots.rollback();
      groupIterators.rollback();
      iterators.rollback();
      streamSlots.rollback();
      streams.rollback();
      references.rollback();
      throw;
    }
    break;
  }
  case OpcodeKind::GroupNext: {
    if (!acceptsOperands(OpcodeKind::GroupNext, inputs.size(), slots.size()))
      return invalidStreamOperation(
          "GroupNext expects one group iterator and stream/presence outputs");
    const CellRef source         = inputs.front();
    const CellRef streamOutput   = slots[0];
    const CellRef presenceOutput = slots[1];
    if (!groupIteratorSlots_.contains(source))
      return invalidStreamOperation("GroupNext input is not a group iterator");
    if (source == streamOutput || source == presenceOutput ||
        streamOutput == presenceOutput || groupOwners_.contains(streamOutput) ||
        groupOwners_.contains(presenceOutput))
      return invalidStreamOperation(
          "GroupNext requires distinct public output slots");
    const auto iteratorFound = groupIterators_.find(source);
    if (iteratorFound == groupIterators_.end() || !iteratorFound->second)
      return invalidStreamOperation("GroupNext iterator is unavailable");
    const auto &current = *iteratorFound->second;
    const auto owner    = current.owner.lock();
    const auto payload  = current.payload.lock();
    const auto frames   = activationFrames_.find(*cursor);
    if (!owner || !payload || current.cursor != *cursor ||
        current.activationId != owner->activationId ||
        frames == activationFrames_.end() || frames->second.empty() ||
        frames->second.back() != owner)
      return invalidStreamOperation(
          "GroupNext iterator does not belong to the top activation");
    const auto backing = owner->groupsByBacking.find(current.backingSlot);
    if (backing == owner->groupsByBacking.end() || backing->second != payload)
      return invalidStreamOperation("GroupNext Groups payload is unavailable");

    auto nextState     = std::make_shared<GroupIteratorState>(current);
    const bool present = nextState->index < payload->groups.size();
    std::vector<CellRef> selected;
    if (present) {
      const auto &group = payload->groups[nextState->index];
      for (const CellRef cell : group) {
        core_.arena().consumeWork();
        if (!core_.arena().contains(cell))
          return invalidStreamOperation(
              "GroupNext group contains a missing cell");
      }
      selected.reserve(group.size());
      selected.insert(selected.end(), group.begin(), group.end());
      ++nextState->index;
    }
    core_.arena().consumeWork();
    if (!core_.arena().contains(streamOutput) ||
        !core_.arena().contains(presenceOutput) ||
        getOpcodeKind(streamOutput) || getOpcodeKind(presenceOutput))
      return invalidStreamOperation("GroupNext output slot is invalid");

    // requireStreamCursor wipes four tables when another, finished cursor owns
    // the streams. The code this replaced took its table copies first and put
    // them back at the end, so a handover left those tables as they were on
    // success and wiped them on failure. Keep exactly that, copying only in the
    // handover case, which is the one cost that does grow with the tables.
    std::optional<StreamOwnership> handover;
    if (streamCursor_ && *streamCursor_ != *cursor)
      handover = copyStreamOwnership();
    try {
      requireStreamCursor(*cursor);
    } catch (const std::exception &error) {
      return invalidStreamOperation(error.what()).causedBy(error);
    }
    if (handover) swapStreamOwnership(*handover);
    MapUndo<StreamMap> streams(streams_, frameProbe_);
    MapUndo<CellReferenceMap> references(cellReferences_, frameProbe_);
    MapUndo<GroupIteratorMap> groupIterators(groupIterators_, frameProbe_);
    SetUndo iteratorSlots(iteratorSlots_, frameProbe_);
    SetUndo groupIteratorSlots(groupIteratorSlots_, frameProbe_);
    SetUndo streamSlots(streamSlots_, frameProbe_);
    MapUndo<IteratorMap> ordinaryIterators(iterators_, frameProbe_);
    zigzag::ArenaSavepoint savepoint(core_.arena());
    try {
      groupIterators.set(source, std::move(nextState));
      streams.set(streamOutput,
                  std::make_shared<std::vector<CellRef>>(std::move(selected)));
      references.erase(streamOutput);
      iteratorSlots.erase(streamOutput);
      groupIteratorSlots.erase(streamOutput);
      ordinaryIterators.erase(streamOutput);
      streamSlots.insert(streamOutput);
      references.erase(presenceOutput);
      streams.erase(presenceOutput);
      iteratorSlots.erase(presenceOutput);
      groupIteratorSlots.erase(presenceOutput);
      ordinaryIterators.erase(presenceOutput);
      streamSlots.erase(presenceOutput);
      core_.writeValue(presenceOutput, 0, std::nullopt, CellValue{present});
    } catch (...) {
      streams.rollback();
      references.rollback();
      groupIterators.rollback();
      iteratorSlots.rollback();
      groupIteratorSlots.rollback();
      streamSlots.rollback();
      ordinaryIterators.rollback();
      if (handover) {
        streams_.clear();
        iterators_.clear();
        groupIterators_.clear();
        groupIteratorSlots_.clear();
      }
      throw;
    }
    savepoint.commit();
    break;
  }
  case OpcodeKind::PinHistorical: {
    if (!acceptsOperands(OpcodeKind::PinHistorical, inputs.size(),
                         slots.size())) {
      return invalidStreamOperation(
          "PinHistorical expects an input stream, a fold constant, and one "
          "output register");
    }
    const CellRef target = slots.front();
    const auto foldInput = inputValue(inputs.back());
    std::optional<std::uint32_t> spaceId;
    if (std::holds_alternative<std::int64_t>(foldInput)) {
      const auto id = std::get<std::int64_t>(foldInput);
      if (id > 0 &&
          static_cast<std::uint64_t>(id) <= core_.arena().spaceCount()) {
        spaceId = static_cast<std::uint32_t>(id);
      }
    } else if (std::holds_alternative<std::string>(foldInput)) {
      const auto &label = std::get<std::string>(foldInput);
      core_.arena().forEachSpace([&](const std::uint32_t id, const Space &sp) {
        if (sp.label == label) spaceId = id;
      });
    }
    if (!spaceId) {
      return invalidStreamOperation(
          "PinHistorical fold constant does not name a valid attached space");
    }
    const auto attached = core_.arena().spaceAt(*spaceId);
    if (!attached || !attached->manifold) {
      return invalidStreamOperation("PinHistorical space manifold is missing");
    }

    std::vector<CellRef> inputCells;
    for (std::size_t i = 0; i + 1 < inputs.size(); ++i) {
      const CellRef in = inputs[i];
      if (iteratorSlots_.contains(in)) {
        return invalidStreamOperation(
            "an iterator register cannot be pinned as a stream");
      }
      if (const auto found = streams_.find(in); found != streams_.end()) {
        if (found->second) {
          inputCells.insert(inputCells.end(), found->second->begin(),
                            found->second->end());
        }
      } else if (streamSlots_.contains(in)) {
        // empty stream
      } else if (const auto cell = resultCell(in)) {
        inputCells.push_back(*cell);
      }
    }

    std::vector<CellRef> pinned;
    for (const CellRef cell : inputCells) {
      core_.arena().consumeWork();
      auto source = core_.arena().resolveSourceCell(cell);
      if (!source) {
        if (const auto master =
                core_.arena().cloneMaster(cell, core_.dims().clone)) {
          source = core_.arena().resolveSourceCell(*master);
        }
      }
      if (source && source->first == attached->store) {
        if (attached->manifold->contains(source->second)) {
          pinned.push_back(core_.arena().proxyFor(*spaceId, source->second));
        }
      } else if (attached->store &&
                 (attached->store->homeCell() == cell ||
                  core_.arena().homeCell() == cell || core_.home() == cell)) {
        if (const auto home = attached->manifold->home()) {
          pinned.push_back(core_.arena().proxyFor(*spaceId, *home));
        }
      }
    }

    auto accumulated = streams_.find(target);
    std::shared_ptr<std::vector<CellRef>> values =
        accumulated == streams_.end() ? nullptr : accumulated->second;
    const bool sharedWithOtherState = values && values.use_count() > 2;
    if (!values) {
      values = std::make_shared<std::vector<CellRef>>();
    } else if (sharedWithOtherState) {
      values = std::make_shared<std::vector<CellRef>>(*values);
    }
    values->insert(values->end(), pinned.begin(), pinned.end());
    streamSlots_.insert(target);
    iteratorSlots_.erase(target);
    cellReferences_.erase(target);
    iterators_.erase(target);
    streams_[target] = std::move(values);
    break;
  }
  case OpcodeKind::ProjectTopology: {
    // Inputs: the subject stream, the wildcard flag, the count of added edges,
    // then (dimension, sign) pairs -- the added edges, then the removed ones
    // to the end. The compiler folded the shape's rules, so none is read here.
    const std::size_t headerInputs =
        opcodeInfo(OpcodeKind::ProjectTopology).in.fixed;
    if (inputs.size() < headerInputs ||
        !acceptsOutputs(OpcodeKind::ProjectTopology, slots.size())) {
      return invalidStreamOperation(
          "ProjectTopology expects a subject stream, a wildcard flag, an "
          "added-edge count, edge pairs and one output register");
    }
    const auto integerAt =
        [&](const std::size_t at) -> std::optional<std::int64_t> {
      const auto value = inputValue(inputs[at]);
      if (const auto *held = std::get_if<std::int64_t>(&value)) return *held;
      return std::nullopt;
    };
    const auto wildcard = integerAt(1);
    const auto added    = integerAt(2);
    const auto pairs    = inputs.size() - headerInputs;
    if (!wildcard || !added || *added < 0 || pairs % 2 != 0 ||
        static_cast<std::uint64_t>(*added) > pairs / 2) {
      return invalidStreamOperation(
          "ProjectTopology edge operands are malformed");
    }
    EdgeSelection selection{.everything = *wildcard != 0};
    for (std::size_t pair = 0; pair < pairs / 2; ++pair) {
      const auto dim =
          groupDimensionOperand(OpcodeKind::ProjectTopology, inputs, pair);
      const auto sign = integerAt(headerInputs + 2 * pair + 1);
      if (!dim || !sign) {
        return invalidStreamOperation(
            "ProjectTopology edge operand does not name a dimension");
      }
      const DirectedDim edge{*dim, fromSign(*sign)};
      (static_cast<std::int64_t>(pair) < *added ? selection.add
                                                : selection.remove)
          .push_back(edge);
    }

    return projectStream(inputs.front(), selection, slots.front(),
                         "ProjectTopology");
  }
  case OpcodeKind::ApplyPath: {
    // Inputs: the subjects, the path handle and the step ceiling (the VM's
    // own when it is left out). This is a
    // stream opcode and not a Vortex loop for the reason walkPath is C++: it
    // is the body of a query step run once per candidate cell, and it needs the
    // arena's linked read, its work budget and its proxy minting.
    if (!acceptsOperands(OpcodeKind::ApplyPath, inputs.size(), slots.size()))
      return invalidStreamOperation(
          "ApplyPath expects subjects, a path handle, a step ceiling and one "
          "output register");
    const auto integerAt =
        [&](const std::size_t at) -> std::optional<std::int64_t> {
      const auto value = inputValue(inputs[at]);
      if (const auto *held = std::get_if<std::int64_t>(&value)) return *held;
      return std::nullopt;
    };
    const auto handle  = handleCellOf(OpcodeKind::ApplyPath, inputs);
    const auto ceiling = inputs.size() > 2
                             ? integerAt(2)
                             : std::optional{static_cast<std::int64_t>(
                                   shapeLimits_.maxPathSteps)};
    if (!handle)
      return invalidStreamOperation(
          "a handle operand that is not a path handle: it names no cell of "
          "this arena (ApplyPath takes the path's own cell)");
    if (!ceiling || *ceiling < 0)
      return invalidStreamOperation(
          "ApplyPath's step ceiling must be a non-negative Int64");
    const auto dims = zigzag::vortex::findPathDimensions(core_);
    if (!dims)
      return invalidStreamOperation(
          "a path handle was applied but no path was ever made here");

    std::vector<CellRef> subjects;
    const CellRef in = inputs.front();
    if (iteratorSlots_.contains(in))
      return invalidStreamOperation(
          "an iterator register cannot be the subject of a path");
    if (const auto found = streams_.find(in); found != streams_.end()) {
      if (found->second)
        subjects.insert(subjects.end(), found->second->begin(),
                        found->second->end());
    } else if (streamSlots_.contains(in)) {
      // empty stream
    } else if (const auto cell = resultCell(in)) {
      subjects.push_back(*cell);
    }

    std::vector<CellRef> reached;
    for (const CellRef subject : subjects) {
      const auto walk = zigzag::vortex::walkPath(
          core_, *dims, subject, *handle,
          {.maxSteps = static_cast<std::size_t>(*ceiling)});
      if (!walk) return invalidStreamOperation(walk.error().message);
      reached.insert(reached.end(), walk->cells.begin(), walk->cells.end());
    }
    const CellRef target = slots.front();
    streamSlots_.insert(target);
    iteratorSlots_.erase(target);
    cellReferences_.erase(target);
    iterators_.erase(target);
    streams_[target] =
        std::make_shared<std::vector<CellRef>>(std::move(reached));
    break;
  }
  case OpcodeKind::ApplyShape:
    return executeApplyShape(opcode, inputs, slots);
  case OpcodeKind::ShapeProject:
    return executeShapeProject(opcode, inputs, slots);
  default:
    return invalidStreamOperation("invalid stream opcode dispatch");
  }

  outputs.clear();
  return {};
}

} // namespace zigzag::vortex
