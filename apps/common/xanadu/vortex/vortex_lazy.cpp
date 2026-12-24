/**
 * @file vortex_lazy.cpp
 * @brief ext.lazy: making, forcing and unifying lazy values
 *        (lazy_value.hpp holds their shape).
 *
 * Force, ForceDeep and UnifyLazy are one loop each over the values they need,
 * and `demand` is how each asks for one. A value whose body has not run
 * suspends the loop: what is left of it is a LazyRun on the cursor, the body's
 * frame is entered with the op itself as its continuation and the op's result
 * slot as its result, and when the frame returns the op runs again, finds its
 * LazyRun and goes on. So a body is ordinary code on the calling cursor, and
 * any language can force any other's value without a nested run.
 */
#include "common/xanadu/vortex/closure_witness.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"

#include <algorithm>
#include <atomic>
#include <format>
#include <ranges>
#include <utility>

#include "common/xanadu/zigzag/arena_manifold.hpp"

namespace zigzag::vortex {
VortexVM *VortexVM::setLazyOwnerCheck(const LazyOwnerCheck &check) {
  lazyOwnerCheck_ = check;
  return this;
}

std::int64_t VortexVM::nextLazyEpoch() noexcept {
  // One counter for the process, so no two VMs, over one arena or not, ever
  // share an epoch.
  static std::atomic<std::int64_t> next{lazyFirstEpoch};
  return next.fetch_add(1, std::memory_order_relaxed);
}

VortexVM *VortexVM::countLazyRepeats(const bool on) {
  if (on)
    lazySeen_.emplace();
  else
    lazySeen_.reset();
  lazyCounts_ = {};
  return this;
}

std::optional<LazyCell> VortexVM::lazyCell(const CellRef cell) const {
  const auto dim = core_.thunkDimension();
  if (!dim) return std::nullopt;
  const auto &arena = core_.arena();
  if (!arena.contains(cell)) return std::nullopt;
  const CellRef master =
      arena.cloneMaster(cell, core_.dims().clone).value_or(cell);
  const auto code = arena.linked(master, *dim, DimVector::POS);
  if (!code) return std::nullopt;
  return LazyCell{.cell  = master,
                  .state = arena.asInt64(master).value_or(lazySuspended),
                  .code  = *code};
}

std::vector<CellRef> VortexVM::lazyMemo(const LazyCell &lazy) const {
  const auto &arena = core_.arena();
  std::vector<CellRef> cells;
  if (arena.holdsAbsent(lazy.code)) return cells;
  if (core_.referenceTarget(lazy.code)) {
    for (std::optional<CellRef> memo = lazy.code; memo;
         memo = arena.linked(*memo, core_.dims().step, DimVector::POS)) {
      arena.consumeWork();
      if (const auto value = core_.referenceTarget(*memo);
          value && arena.contains(*value))
        cells.push_back(*value);
    }
    return cells;
  }
  if (const auto boxed = closureValue(lazy.code);
      boxed && boxed->captures.size() == 1)
    cells = boxed->captures.front();
  return cells;
}

std::optional<CellRef> VortexVM::settledValue(const CellRef cell) const {
  const auto lazy = lazyCell(cell);
  if (!lazy) return cell;
  if (!lazy->done()) return std::nullopt;
  const auto memo = lazyMemo(*lazy);
  if (memo.size() != 1) return std::nullopt;
  return memo.front();
}

CellRef VortexVM::heldValue(const CellRef cell) const {
  const auto named = core_.referenceTarget(cell);
  if (!named || !core_.arena().contains(*named)) return cell;
  const bool term =
      core_.arena().linked(*named, core_.dims().grab, DimVector::POS) &&
      !getOpcodeKind(*named) && !isClosureValueRoot(core_, *named);
  return term || lazyCell(*named) ? *named : cell;
}

std::optional<KeptTerm> VortexVM::keepTerm(const CellRef cell) const {
  const auto &arena = core_.arena();
  const auto &dims  = core_.dims();
  const auto rootOf = [&](const CellRef part) {
    const CellRef master = arena.cloneMaster(part, dims.clone).value_or(part);
    const CellRef value  = settledValue(master).value_or(master);
    return arena.cloneMaster(value, dims.clone).value_or(value);
  };
  const auto isTerm = [&](const CellRef root) {
    return arena.linked(root, dims.grab, DimVector::POS) &&
           !getOpcodeKind(root) && !isClosureValueRoot(core_, root);
  };
  const CellRef first = rootOf(cell);
  if (!isTerm(first)) return std::nullopt;
  KeptTerm kept;
  std::vector<CellRef> roots{first};
  kept.parts.push_back({.value = core_.render(first), .parent = 0});
  for (std::size_t index = 0; index < roots.size(); ++index) {
    if (!isTerm(roots[index])) continue;
    for (auto field   = arena.linked(roots[index], dims.grab, DimVector::POS);
         field; field = arena.linked(*field, dims.step, DimVector::POS)) {
      // The work budget ends a walk of a term linked into itself.
      arena.consumeWork();
      roots.push_back(rootOf(*field));
      kept.parts.push_back(
          {.value = core_.render(roots.back()), .parent = index});
    }
  }
  return kept;
}

CellRef VortexVM::remintTerm(const KeptTerm &kept) {
  auto &arena      = core_.arena();
  const auto &dims = core_.dims();
  std::vector<CellRef> cells;
  cells.reserve(kept.parts.size());
  for (std::size_t index = 0; index < kept.parts.size(); ++index) {
    const auto &part = kept.parts[index];
    cells.push_back(arena.makeCell());
    if (part.value)
      core_.writeValue(cells.back(), 0, std::nullopt, *part.value);
    if (index == 0) continue;
    // A term's fields stand next to each other, so the one before is either
    // the field before this one or part of another term.
    const bool next = index > 1 && kept.parts[index - 1].parent == part.parent;
    zigzag::expectWritten(next ? arena.link(cells[index - 1], dims.step,
                                            DimVector::POS, cells[index])
                               : arena.link(cells[part.parent], dims.grab,
                                            DimVector::POS, cells[index]));
  }
  return cells.front();
}

CellRef VortexVM::makeLazy(const CellRef code) {
  auto &arena        = core_.arena();
  const DimRef dim   = core_.mintThunkDimension();
  const CellRef lazy = arena.makeScalarCell(lazySuspended);
  // A link evicts what its far end held, so a closure another lazy value
  // already names is named through a reference cell.
  const bool taken    = arena.linked(code, dim, DimVector::NEG).has_value();
  const CellRef named = taken ? core_.makeReference(code).value_or(code) : code;
  zigzag::expectWritten(arena.link(lazy, dim, DimVector::POS, named));
  return lazy;
}

void VortexVM::settleLazy(const std::span<const CellRef> chain,
                          const std::span<const CellRef> cells) {
  auto &arena      = core_.arena();
  const DimRef dim = core_.mintThunkDimension();
  for (const CellRef lazy : chain) {
    const CellRef memo = arena.makeCell();
    if (cells.empty()) {
      core_.writeValue(memo, 0, std::nullopt, CellValue{Absent{}});
    } else {
      core_.setReference(memo, cells.front());
      CellRef last = memo;
      for (const CellRef cell : cells.subspan(1)) {
        const CellRef more = arena.makeCell();
        core_.setReference(more, cell);
        zigzag::expectWritten(
            arena.link(last, core_.dims().step, DimVector::POS, more));
        last = more;
      }
    }
    zigzag::expectWritten(arena.link(lazy, dim, DimVector::POS, memo));
    core_.writeValue(lazy, 0, std::nullopt, CellValue{lazyDone});
    if (lazySeen_) lazySeen_->insert_or_assign(lazy, arena.epochOfCell(lazy));
  }
}

const LazyRun *VortexVM::lazyRun(const CellRef cursor) const noexcept {
  const auto found = lazyRuns_.find(cursor);
  return found == lazyRuns_.end() ? nullptr : found->second.get();
}

void VortexVM::refuseTrappedFailure(const CellRef cursor) const {
  // Every run whose body holds no choice point of its own ends with this
  // failure, from the inside out.
  for (const auto *run = lazyRun(cursor);
       run != nullptr && choiceStack_.size() <= run->base;
       run = run->outer.get())
    if (run->trap) throw LazyBodyFailed();
}

std::expected<VortexVM::LazyAnswer, ExecutionResult>
VortexVM::demand(LazyRun &run, CellRef cell, const CellRef slot,
                 const CellRef cursor) {
  auto &arena       = core_.arena();
  const auto refuse = [&run](std::string message, const FaultKind kind) {
    return std::unexpected(ExecutionResult{.success       = false,
                                           .failingClause = run.op,
                                           .errorMessage  = std::move(message),
                                           .fault         = FaultCause{kind}});
  };
  arena.consumeWork();
  if (run.heldOperand) cell = heldValue(cell);
  auto lazy = lazyCell(cell);
  std::optional<std::vector<CellRef>> memo;
  // What a body of such a language gave may itself be held in a cell.
  while (lazy && lazy->done()) {
    memo = lazyMemo(*lazy);
    if (!run.heldOperand || memo->size() != 1) break;
    const CellRef named = heldValue(memo->front());
    if (named == memo->front()) break;
    cell = named;
    lazy = lazyCell(cell);
    memo.reset();
  }
  if (!lazy || lazy->done()) {
    std::vector<CellRef> cells =
        memo ? std::move(*memo) : std::vector<CellRef>{cell};
    settleLazy(run.chain, cells);
    run.chain.clear();
    return LazyAnswer{.ready = true, .cells = std::move(cells)};
  }
  if (lazy->state == lazyEpoch_)
    return refuse("evaluation budget exhausted: <<loop>> (a lazy value "
                  "demanded its own value)",
                  FaultKind::Loop);
  const CellRef code = core_.referenceTarget(lazy->code).value_or(lazy->code);
  if (lazyOwnerCheck_)
    if (const auto closure = closureValue(code); closure && closure->descriptor)
      if (auto refused = lazyOwnerCheck_(*closure->descriptor))
        return refuse(std::move(refused->message),
                      refused->kind.value_or(FaultKind::Unsupported));
  ++lazyCounts_.bodies;
  if (lazySeen_)
    if (const auto seen = lazySeen_->find(lazy->cell);
        seen != lazySeen_->end() &&
        seen->second == arena.epochOfCell(lazy->cell))
      ++lazyCounts_.repeated;
  core_.writeValue(lazy->cell, 0, std::nullopt, CellValue{lazyEpoch_});
  run.bindings = arena.linked(cursor, core_.dims().vars, DimVector::POS);
  // The body answers in the op's own result slot and returns to the op.
  auto entered =
      applyClosureValue({.who = opcodeInfo(*getOpcodeKind(run.op)).identifier,
                         .handle    = code,
                         .mode      = ClosureCallMode::Explicit,
                         .context   = noCell,
                         .arguments = {},
                         .nameSlots = nullptr,
                         .tail      = false},
                        {slot}, run.op, cursor, run.op);
  if (!entered.success) return std::unexpected(std::move(entered));
  run.chain.push_back(lazy->cell);
  return LazyAnswer{};
}

std::expected<bool, ExecutionResult>
VortexVM::forceParts(LazyRun &run, const CellRef slot, const CellRef cursor) {
  auto &arena      = core_.arena();
  const auto &dims = core_.dims();
  while (!run.parts.empty()) {
    const auto part = run.parts.back();
    const auto lazy = lazyCell(part.cell);
    auto answer     = demand(run, part.cell, slot, cursor);
    if (!answer) return std::unexpected(std::move(answer.error()));
    if (!answer->ready) return false;
    run.parts.pop_back();
    const bool counted = part.lazy || lazy;
    for (const CellRef value : answer->cells) {
      const CellRef root = arena.cloneMaster(value, dims.clone).value_or(value);
      if (!run.seen.insert(root).second) continue;
      if (counted && ++run.partCount > lazyLimits_.maxDeepNodes)
        return std::unexpected(ExecutionResult::budgetFailure(
            std::format("a value has more than {} parts to evaluate "
                        "(vortex.lazy.max_deep_nodes; it may be infinite); "
                        "take a prefix of it first",
                        lazyLimits_.maxDeepNodes),
            std::nullopt, run.op));
      if (isClosureValueRoot(core_, root)) continue;
      std::vector<CellRef> fields;
      std::unordered_set<CellRef> walked;
      for (auto field = arena.linked(root, dims.grab, DimVector::POS);
           field && walked.insert(*field).second;
           field = arena.linked(*field, dims.step, DimVector::POS)) {
        arena.consumeWork();
        fields.push_back(*field);
      }
      if (fields.empty()) {
        // A lazy part that came to a scalar becomes the scalar, so a reader
        // that knows nothing of lazy values reads it.
        if (lazy && answer->cells.size() == 1)
          if (const auto held = core_.render(value);
              held && !std::holds_alternative<CellReference>(*held)) {
            zigzag::expectWritten(arena.link(lazy->cell,
                                             *core_.thunkDimension(),
                                             DimVector::POS, std::nullopt));
            core_.writeValue(lazy->cell, 0, std::nullopt, *held);
          }
        continue;
      }
      // VLACE opens a term's rank with a header that holds its length
      // (vlace/lower_data.cpp): shape, not a part.
      const bool header = arena.asInt64(fields.front()) ==
                              static_cast<std::int64_t>(fields.size()) &&
                          !lazyCell(fields.front());
      for (std::size_t index = fields.size(); index-- > (header ? 1U : 0U);)
        run.parts.push_back({.cell = fields[index], .lazy = counted});
    }
  }
  return true;
}

ExecutionResult VortexVM::executeLazyOpcode(const OpcodeKind kind,
                                            const CellRef opcode,
                                            const CellRef cursor) {
  const std::string_view who = opcodeInfo(kind).identifier;
  const auto fail            = [&](const std::string_view message) {
    return ExecutionResult{.success       = false,
                                      .failingClause = opcode,
                                      .errorMessage  = std::format("{} {}", who, message)};
  };
  const auto inputs  = inputsOf(opcode);
  const auto outputs = outputsOf(opcode);
  if (inputs.size() != 2 || outputs.empty())
    return fail("takes two operands and one result");
  const CellRef slot = outputs.front();

  std::shared_ptr<LazyRun> run;
  // One value, for a language that holds it as the content of a cell: a term
  // or a lazy value as a reference to it, and a scalar as itself. A lazyKeep
  // that does not hold it so names it, a scalar in a fresh cell.
  const auto writeHeld = [&](const CellRef value) {
    auto &arena = core_.arena();
    const CellRef named =
        value == noCell
            ? noCell
            : arena.cloneMaster(value, core_.dims().clone).value_or(value);
    const bool compound =
        named != noCell &&
        (lazyCell(named) ||
         (arena.linked(named, core_.dims().grab, DimVector::POS) &&
          !getOpcodeKind(named)));
    const auto content = [&] {
      return value == noCell ? CellValue{Absent{}}
                             : core_.render(value).value_or(Absent{});
    };
    for (const CellRef to : outputs) {
      clearTypedRegister(to);
      cellReferences_.erase(to);
      if (run->heldResult) {
        if (compound)
          core_.setReference(to, named);
        else
          core_.writeValue(to, 0, std::nullopt, content());
      } else if (compound) {
        cellReferences_[to] = named;
      } else {
        const CellRef own = arena.makeCell();
        core_.writeValue(own, 0, std::nullopt, content());
        cellReferences_[to] = own;
      }
    }
    setCursorOpcode(cursor,
                    arena.linked(opcode, core_.dims().spin, DimVector::POS));
  };

  // A body returned: this op's own run is on top, and it is waiting.
  const auto activation = currentActivationId(cursor);
  auto held             = lazyRuns_.find(cursor);
  const bool resuming   = held != lazyRuns_.end() && held->second &&
                        held->second->op == opcode &&
                        held->second->activation == activation;
  std::vector<CellRef> returned;
  if (resuming) {
    run = std::move(held->second);
    if (run->outer)
      held->second = run->outer;
    else
      lazyRuns_.erase(held);
    returned = resultCells(slot);
    if (const DimRef vars = core_.dims().vars;
        core_.arena().linked(cursor, vars, DimVector::POS) != run->bindings)
      zigzag::expectWritten(
          core_.arena().link(cursor, vars, DimVector::POS, run->bindings));
    // Its first answer is its answer. The choice points it left go, and with
    // them their hold on this run, unless a cut floor kept one.
    if (choiceStack_.size() > run->base) cut(run->base);
    if (run.use_count() > 1) run = std::make_shared<LazyRun>(*run);
  } else {
    run             = std::make_shared<LazyRun>();
    run->op         = opcode;
    run->activation = activation;
    run->base       = choiceStack_.size();
    if (kind == OpcodeKind::UnifyLazy) {
      const auto left  = resultCell(inputs[0]);
      const auto right = resultCell(inputs[1]);
      if (left && right)
        run->pairs.emplace_back(*left, *right);
      else {
        writeOutput(slot, CellValue{false}, nullptr);
        setCursorOpcode(cursor, core_.arena().linked(opcode, core_.dims().spin,
                                                     DimVector::POS));
        return {};
      }
    } else {
      constexpr std::int64_t held = lazyHeldOperand | lazyHeldResult | lazyKeep;
      const auto raw              = core_.arena().asInt64(inputs[1]);
      const auto mode = raw ? std::optional{*raw & ~held} : std::nullopt;
      if (mode != static_cast<std::int64_t>(LazyMode::Propagate) &&
          mode != static_cast<std::int64_t>(LazyMode::Trap))
        return fail("takes mode 0 (a failure fails here) or 1 (it is a "
                    "fault), and may add 2, 4 and 8 to it");
      if (outputs.size() > 1 && (*raw & lazyKeep) == 0)
        return fail("gives several results only as it keeps a value (8)");
      if (iteratorSlots_.contains(inputs[0]))
        return fail("cannot force an iterator register");
      run->trap        = mode == static_cast<std::int64_t>(LazyMode::Trap);
      run->heldOperand = (*raw & lazyHeldOperand) != 0;
      run->heldResult  = (*raw & lazyHeldResult) != 0;
      run->stream      = streamSlots_.contains(inputs[0]);
      run->items       = resultCells(inputs[0]);
      if ((*raw & lazyKeep) != 0) {
        if (run->stream || run->items.size() > 1)
          return fail("keeps one value as it is, not a stream");
        CellRef value = run->items.empty() ? noCell : run->items.front();
        if (value != noCell && run->heldOperand) value = heldValue(value);
        writeHeld(value);
        return {};
      }
    }
  }

  // Leaves the op waiting for the body just started.
  const auto wait = [&] {
    auto &top  = lazyRuns_[cursor];
    run->outer = std::move(top);
    top        = std::move(run);
    return ExecutionResult{};
  };

  // What the body answered is the value of the lazy cells waiting for it. One
  // more lazy value is not yet an answer: its body runs next.
  std::optional<std::vector<CellRef>> answer;
  if (resuming) {
    if (returned.size() == 1) {
      auto asked = demand(*run, returned.front(), slot, cursor);
      if (!asked) return std::move(asked.error());
      if (!asked->ready) return wait();
      answer = std::move(asked->cells);
    } else {
      settleLazy(run->chain, returned);
      run->chain.clear();
      answer = std::move(returned);
    }
  }

  auto &arena = core_.arena();
  if (kind == OpcodeKind::UnifyLazy) {
    auto vlog       = core_.vlog();
    const auto done = [&](const bool unified) {
      writeOutput(slot, CellValue{unified}, nullptr);
      setCursorOpcode(cursor,
                      arena.linked(opcode, core_.dims().spin, DimVector::POS));
      return ExecutionResult{};
    };
    while (!run->pairs.empty()) {
      const auto [left, right] = run->pairs.back();
      const CellRef x          = vlog.deref(left);
      const CellRef y          = vlog.deref(right);
      // A variable takes a lazy value as it is.
      if (x == y || vlog.isUnbound(x) || vlog.isUnbound(y)) {
        run->pairs.pop_back();
        if (x == y) continue;
        if (vlog.isUnbound(x))
          vlog.bind(x, y);
        else
          vlog.bind(y, x);
        continue;
      }
      // Finished values are read through; an unfinished one suspends the
      // loop here, and this pair is met again when its body has answered.
      std::array<CellRef, 2> sides{x, y};
      for (CellRef &side : sides) {
        auto asked = demand(*run, side, slot, cursor);
        if (!asked) return std::move(asked.error());
        if (!asked->ready) return wait();
        if (asked->cells.size() != 1) return done(false);
        side = asked->cells.front();
      }
      run->pairs.pop_back();
      if (sides[0] != x || sides[1] != y) {
        run->pairs.emplace_back(sides[0], sides[1]);
        continue;
      }
      auto parts = vlog.unifyLayer(x, y);
      if (!parts) return done(false);
      run->pairs.insert(run->pairs.end(), parts->rbegin(), parts->rend());
    }
    return done(true);
  }

  const bool deep = kind == OpcodeKind::ForceDeep;
  while (true) {
    // A deep force looks at an item's parts before it asks for the next item.
    // The answer a part's body gave is remembered in the part by now, so the
    // walk meets it again as a finished value.
    if (!run->parts.empty()) {
      const auto walked = forceParts(*run, slot, cursor);
      if (!walked) return walked.error();
      if (!*walked) return wait();
      answer.reset();
    }
    if (run->next == run->items.size()) break;
    if (!answer) {
      auto asked = demand(*run, run->items[run->next], slot, cursor);
      if (!asked) return std::move(asked.error());
      if (!asked->ready) return wait();
      answer = std::move(asked->cells);
    }
    ++run->next;
    run->values.insert(run->values.end(), answer->begin(), answer->end());
    if (deep)
      for (const CellRef cell : *answer | std::views::reverse)
        run->parts.push_back({.cell = cell, .lazy = false});
    answer.reset();
  }

  if (run->heldResult) {
    const CellRef value =
        run->values.empty() ? noCell : heldValue(run->values.front());
    writeHeld(value);
    return {};
  }
  if (run->stream || run->values.size() > 1) {
    requireStreamCursor(cursor);
    clearTypedRegister(slot);
    cellReferences_.erase(slot);
    streamSlots_.insert(slot);
    streams_[slot] =
        std::make_shared<std::vector<CellRef>>(std::move(run->values));
  } else {
    clearTypedRegister(slot);
    cellReferences_[slot] =
        run->values.empty() ? std::nullopt : std::optional{run->values.front()};
  }
  setCursorOpcode(cursor,
                  arena.linked(opcode, core_.dims().spin, DimVector::POS));
  return {};
}

} // namespace zigzag::vortex
