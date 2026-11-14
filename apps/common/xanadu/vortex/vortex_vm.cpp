/**
 * @file vortex_vm.cpp
 * @brief Implementation of Spin-Head Virtual Machine for Vortex.
 */
#include "common/xanadu/vortex/vortex_vm.hpp"

#include <charconv>
#include <chrono>
#include <cmath>
#include <expected>
#include <iostream>
#include <limits>
#include <ranges>
#include <stdexcept>
#include <string>
#include <tuple>
#include <unordered_set>

#include <gleditor/logging.hpp>

#include "common/xanadu/relocation_marks.hpp"
#include "common/xanadu/zigzag/cell_views.hpp"
#include "common/xanadu/zigzag/vlog.hpp"

namespace zigzag::vortex {

namespace {

double toDouble(const CellValue &val) {
  if (std::holds_alternative<double>(val)) return std::get<double>(val);
  if (std::holds_alternative<std::int64_t>(val))
    return static_cast<double>(std::get<std::int64_t>(val));
  if (std::holds_alternative<bool>(val)) return std::get<bool>(val) ? 1.0 : 0.0;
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
  try {
    return std::stoll(std::get<std::string>(val));
  } catch (...) {
    return 0;
  }
}

std::optional<CellRef> resolveCell(const std::vector<CellRef> &inCells,
                                   const std::vector<CellValue> &inputs,
                                   std::size_t idx,
                                   const ArenaManifold &arena) {
  if (idx < inCells.size()) {
    CellRef c = inCells[idx];
    if (arena.contains(c)) {
      return c;
    }
  }
  if (idx < inputs.size()) {
    auto c = static_cast<CellRef>(toInt(inputs[idx]));
    if (arena.contains(c)) {
      return c;
    }
  }
  return std::nullopt;
}

} // namespace

VortexVM::VortexVM(VortexCore &core) : core_(core) { installWriteGuard(); }

VortexVM::~VortexVM() { core_.clearWriteGuard(this); }

VortexVM *VortexVM::installWriteGuard() {
  // P15 (spec §6.5/M10): the funnel's kind predicate tests *this*
  // context's opcodeMap_ membership of the resolved clone master.
  // Fresh cells remain writable because they are absent from this map.
  core_.setWriteGuard(
      this, [this](const CellRef master) { return hasOpcodeKind(master); });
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
    const auto kind = core_.arena().asInt64(opCell);
    if (!kind || !isRegistrableOpcode(*kind)) {
      return std::unexpected("registerProgramOps: recorded cell " +
                             std::to_string(opCell) +
                             " does not decode to an opcode kind");
    }
    setOpcodeKind(opCell, static_cast<OpcodeKind>(*kind));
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
    const auto position = core_.arena().asInt64(member);
    if (!position || *position <= 0 ||
        static_cast<std::uint64_t>(*position) >
            std::numeric_limits<CellRef>::max()) {
      return std::unexpected(
          "registerProgramImage: ops member does not name a cell");
    }
    enumeration.push_back(static_cast<CellRef>(*position));
  }
  return registerProgramOps(enumeration);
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

void VortexVM::setOpcodeKind(CellRef opCell, OpcodeKind op) {
  opcodeMap_[opCell] = op;
}

std::optional<OpcodeKind> VortexVM::getOpcodeKind(CellRef opCell) const {
  auto it = opcodeMap_.find(opCell);
  if (it != opcodeMap_.end()) {
    return it->second;
  }
  auto val = core_.arena().asInt64(opCell);
  if (val && isContentDecodableOpcode(*val)) {
    return static_cast<OpcodeKind>(*val);
  }
  return std::nullopt;
}

std::optional<CellRef> VortexVM::getCursorOpcode(CellRef cursor) const {
  if (const auto it = cursorPC_.find(cursor); it != cursorPC_.end()) {
    return it->second;
  }
  // Cursor cells can arrive through an arena snapshot rather than this VM's
  // cache. Only representable, nonzero operation references name a program.
  if (const auto value = core_.arena().asInt64(cursor);
      value && *value > 0 &&
      static_cast<std::uint64_t>(*value) <=
          std::numeric_limits<CellRef>::max()) {
    return static_cast<CellRef>(*value);
  }
  return std::nullopt;
}

void VortexVM::setCursorOpcode(CellRef cursor, std::optional<CellRef> op) {
  if (op && *op == noCell) {
    throw std::invalid_argument(
        "an opcode reference must be a cell or nullopt");
  }
  cursorPC_[cursor] = op;
  if (core_.arena().contains(cursor)) {
    if (op) {
      zigzag::expectWritten(core_.arena().setValueBits(
          cursor, xanadu::ValueKind::Int64, static_cast<std::uint64_t>(*op)));
    } else {
      zigzag::expectWritten(
          core_.arena().setValueBits(cursor, xanadu::ValueKind::None, 0));
    }
  }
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

void VortexVM::disposeCursor(CellRef cursor) {
  if (cursor == noCell || !core_.arena().contains(cursor)) return;
  const DimRef dim = core_.dims().cursors;
  const auto pred  = core_.arena().linked(cursor, dim, zigzag::Negward);
  const auto succ  = core_.arena().linked(cursor, dim, zigzag::Posward);
  if (succ)
    zigzag::expectWritten(core_.arena().unlink(cursor, dim, zigzag::Posward));
  if (pred) {
    if (succ)
      zigzag::expectWritten(
          core_.arena().link(*pred, dim, zigzag::Posward, *succ));
    else
      zigzag::expectWritten(core_.arena().unlink(*pred, dim, zigzag::Posward));
  }
  cursorPC_.erase(cursor);
  // getCursorOpcode falls back to the cell's Int64 content for cursors
  // arriving through a snapshot — clear it so a disposed cursor never
  // decodes as live.
  zigzag::expectWritten(
      core_.arena().setValueBits(cursor, xanadu::ValueKind::None, 0));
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
  if (cursor && *cursor == noCell) {
    throw std::invalid_argument(
        "choice-point cursor must be a cell or nullopt");
  }
  if (altOp == noCell || !core_.arena().contains(altOp) ||
      !getOpcodeKind(altOp)) {
    throw std::invalid_argument("choice point requires a valid alternative");
  }
  std::optional<CellRef> stackFrame;
  if (cursor && core_.arena().contains(*cursor)) {
    stackFrame = core_.arena().linked(*cursor, core_.dims().stack, false);
  }
  std::vector<std::uint16_t> altDewey;
  if (!oraclePath_.empty() || cutCallback_) {
    altDewey = currentDeweyPath_;
    altDewey.push_back(1);
    currentDeweyPath_.push_back(0);
  }
  choiceStack_.push_back(ChoicePoint{
      .cursor          = cursor,
      .altOp           = altOp,
      .mark            = core_.arena().mark(),
      .stackFrame      = stackFrame,
      .cutBarrier      = choiceStack_.size(),
      .deweyPath       = std::move(altDewey),
      .nextAltIndex    = 1,
      .cyclesSinceRoot = totalCycles_,
  });
}

bool VortexVM::backtrack(const std::optional<CellRef> cursor) {
  if (cursor && *cursor == noCell) {
    throw std::invalid_argument("backtrack cursor must be a cell or nullopt");
  }
  if (choiceStack_.empty()) {
    return false;
  }
  // A choice point owned by a different activation is never this cursor's to
  // unwind: consuming it would drop its mark (and the rollback it guards)
  // outright. Stop instead -- the caller's own points sit below it.
  const ChoicePoint &top = choiceStack_.back();
  if (cursor && top.cursor && *top.cursor != *cursor) {
    return false;
  }
  // Owner isolation in both directions: a disengaged evaluation may
  // only unwind disengaged points — a cursor-owned point below is
  // foreign and must survive untouched — and a cursor run treats a
  // disengaged point as foreign too: its mark sits under allocations
  // the run may already have minted, so releasing it could truncate
  // live work. Detached points are the eval sites' own hygiene to
  // cut, never a cursor's to consume.
  if (!cursor ? top.cursor.has_value() : !top.cursor.has_value()) {
    return false;
  }
  ChoicePoint cp = top;
  choiceStack_.pop_back();
  core_.arena().release(cp.mark);
  if (!oraclePath_.empty() || cutCallback_) {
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

void VortexVM::cut(std::size_t cutBarrier) {
  while (choiceStack_.size() > cutBarrier) {
    ChoicePoint cp = choiceStack_.back();
    choiceStack_.pop_back();
    core_.arena().discard(cp.mark);
    if (cutCallback_ && !cp.deweyPath.empty()) {
      const auto parentSpan =
          std::span<const std::uint16_t>{cp.deweyPath}.subspan(
              0, cp.deweyPath.size() - 1);
      cutCallback_(formatDeweyPath(parentSpan));
    }
  }
  if (cutCallback_ && choiceStack_.empty() && !currentDeweyPath_.empty()) {
    const auto parentSpan =
        std::span<const std::uint16_t>{currentDeweyPath_}.subspan(
            0, currentDeweyPath_.size() - 1);
    cutCallback_(formatDeweyPath(parentSpan));
  }
}

std::size_t VortexVM::choiceDepth() const noexcept {
  return choiceStack_.size();
}

void VortexVM::clearChoicePoints() { cut(0); }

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
  if (choiceStack_.empty()) {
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

VortexVM *VortexVM::setHostOpHandler(HostOpHandler handler) {
  hostOp_ = std::move(handler);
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
  auto pipeOp       = core_.getPipelineHead(paramCell);
  std::size_t limit = 1000;
  while (pipeOp && limit-- > 0) {
    auto kindOpt    = getOpcodeKind(*pipeOp);
    OpcodeKind kind = kindOpt ? *kindOpt : OpcodeKind::Nop;
    if (kind == OpcodeKind::Halt || kind == OpcodeKind::Return) {
      break;
    }

    std::vector<CellRef> inCells = core_.inputsOf(*pipeOp);
    std::vector<CellValue> inVals;
    if (inCells.empty()) {
      inVals.push_back(core_.render(paramCell).value());
    } else {
      for (CellRef c : inCells) {
        inVals.push_back(core_.render(c).value());
      }
    }

    std::vector<CellValue> outVals;
    bool jumped = false;
    const auto execRes =
        executeOpcodeBody(kind, *pipeOp, inVals, outVals, std::nullopt, jumped);
    // Pre-P15 pipeline failures keep the legacy swallowed shape; the
    // P15 refusal — a Value/Splice body inside the chain aiming at a
    // registered op cell — is a real fault and surfaces per site.
    if (execRes.contractViolation == ContractViolationKind::KindImmutability) {
      return execRes;
    }

    std::vector<CellRef> outCells = core_.outputsOf(*pipeOp);
    if (outCells.empty()) {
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
          kind != OpcodeKind::Link && kind != OpcodeKind::Break &&
          kind != OpcodeKind::Linked) {
        for (std::size_t i = 0; i < std::min(outCells.size(), outVals.size());
             ++i) {
          WriteFault fault = WriteFault::None;
          std::ignore      = core_.writeValue(outCells[i], 0, std::nullopt,
                                              outVals[i], &fault);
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

  OpcodeKind kind              = *kindOpt;
  std::vector<CellRef> inCells = core_.inputsOf(actualClause);
  std::vector<CellValue> inVals;
  if (!inCells.empty()) {
    for (CellRef c : inCells) {
      inVals.push_back(core_.render(c).value());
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

ExecutionResult
VortexVM::executeOpcodeBody(OpcodeKind kind, CellRef opcode,
                            const std::vector<CellValue> &inputs,
                            std::vector<CellValue> &outputs,
                            const std::optional<CellRef> cursor, bool &jumped) {
  // A disengaged evaluation (pipeline stage, condition clause) shares
  // the caller's global choice stack: a point it leaves uncut would
  // sit between the caller's own points and corrupt its backtracking.
  // Cut back to the entry depth on every exit — the eval's results are
  // already extracted into `outputs`, so discarding drops retry state
  // while keeping its writes. Cursor-driven bodies keep their points.
  struct DetachedChoiceCut {
    VortexVM &vm;
    std::size_t base;
    bool armed;
    ~DetachedChoiceCut() {
      if (armed) vm.cut(base);
    }
  } detachedCut{*this, choiceStack_.size(), !cursor.has_value()};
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
  constexpr auto minInt = std::numeric_limits<std::int64_t>::min();
  switch (kind) {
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
    std::vector<CellRef> inCells = core_.inputsOf(opcode);
    if (inCells.size() >= 3 || inputs.size() >= 3) {
      const auto c = resolveCell(inCells, inputs, 0, core_.arena());
      DimRef d     = inputs.size() >= 2 ? toInt(inputs[1]) : 0;
      bool neg     = inputs.size() >= 3 && toInt(inputs[2]) < 0;
      std::optional<CellRef> tgt = std::nullopt;
      if (inCells.size() >= 4 || inputs.size() >= 4) {
        const auto t = resolveCell(inCells, inputs, 3, core_.arena());
        if (t) {
          tgt = *t;
        }
      }
      if (c) {
        const auto res =
            tgt ? core_.setLink(*c, d, neg, *tgt) : core_.readLink(*c, d, neg);
        outputs.emplace_back(res ? *res : noCell);
      } else {
        outputs.emplace_back(noCell);
      }
    }
    break;
  }
  case OpcodeKind::Break: {
    std::vector<CellRef> inCells = core_.inputsOf(opcode);
    if (inCells.size() >= 3 || inputs.size() >= 3) {
      const auto c = resolveCell(inCells, inputs, 0, core_.arena());
      DimRef d     = inputs.size() >= 2 ? toInt(inputs[1]) : 0;
      bool neg     = inputs.size() >= 3 && toInt(inputs[2]) < 0;
      if (c) {
        auto res = core_.breakLink(*c, d, neg);
        outputs.emplace_back(res ? *res : noCell);
      } else {
        outputs.emplace_back(noCell);
      }
    }
    break;
  }
  case OpcodeKind::Linked: {
    // #LINKED subject dim neg [follow] [filterDim filterNeg]: walks the whole
    // rank from the subject and rebuilds, under the bound output head, a
    // +d.grab/+d.step list of ref-boxes (int content holding each member's
    // CellRef). With follow, the subject box's int content names the real
    // subject, which is how a stored traversal result feeds a later step.
    // With a filter pair, a member must have its own link on filterDim to be
    // included.
    std::vector<CellRef> inCells  = core_.inputsOf(opcode);
    std::vector<CellRef> outCells = core_.outputsOf(opcode);
    if (inCells.size() >= 3 || inputs.size() >= 3) {
      auto subject = resolveCell(inCells, inputs, 0, core_.arena());
      if (subject && inputs.size() >= 4 &&
          VortexCore::evaluateTruthiness(inputs[3])) {
        const auto referenced = static_cast<CellRef>(toInt(inputs[0]));
        subject               = core_.arena().contains(referenced)
                                    ? std::optional<CellRef>(referenced)
                                    : std::nullopt;
      }
      const DimRef dim       = inputs.size() >= 2 ? toInt(inputs[1]) : 0;
      const bool neg         = inputs.size() >= 3 && toInt(inputs[2]) < 0;
      const bool filter      = inputs.size() >= 6;
      const DimRef filterDim = filter ? toInt(inputs[4]) : 0;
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
            const CellRef box = core_.arena().makeScalarCell(
                static_cast<std::int64_t>(*member));
            zigzag::expectWritten(core_.arena().link(
                tail, first ? core_.dims().grab : core_.dims().step, false,
                box));
            tail  = box;
            first = false;
          }
          outputs.emplace_back(static_cast<std::int64_t>(head));
        } else {
          outputs.emplace_back(noCell);
        }
      } else {
        outputs.emplace_back(noCell);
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
      const auto referenced    = static_cast<CellRef>(toInt(inputs[0]));
      const std::string wanted = std::holds_alternative<std::string>(inputs[1])
                                     ? std::get<std::string>(inputs[1])
                                     : std::string{};
      CellValue found{false};
      if (core_.arena().contains(referenced)) {
        const auto &dims = core_.dims();
        for (const CellRef member :
             zigzag::rankAfter(core_.arena(), referenced, dims.step)) {
          core_.arena().consumeWork();
          const auto label =
              core_.arena().linked(member, dims.name, DimVector::POS);
          if (label && core_.arena().textOf(*label) == wanted) {
            if (const auto rendered = core_.render(member)) found = *rendered;
            break;
          }
        }
      }
      outputs.push_back(found);
    }
    break;
  }
  case OpcodeKind::FieldSet: {
    // #SET subject name value: Find's write twin — the subject operand's
    // int names a term cell; walk its +d.step rank for the member whose
    // +d.name text matches and replace that member's content. A missing
    // member or unbound subject yields false so the write's caller can
    // fail the clause honestly rather than silently dropping state.
    if (inputs.size() >= 3) {
      const auto referenced    = static_cast<CellRef>(toInt(inputs[0]));
      const std::string wanted = std::holds_alternative<std::string>(inputs[1])
                                     ? std::get<std::string>(inputs[1])
                                     : std::string{};
      bool wrote               = false;
      if (core_.arena().contains(referenced)) {
        const auto &dims = core_.dims();
        for (const CellRef member :
             zigzag::rankAfter(core_.arena(), referenced, dims.step)) {
          core_.arena().consumeWork();
          const auto label =
              core_.arena().linked(member, dims.name, DimVector::POS);
          if (label && core_.arena().textOf(*label) == wanted) {
            WriteFault fault = WriteFault::None;
            const auto res =
                core_.writeValue(member, 0, std::nullopt, inputs[2], &fault);
            if (fault == WriteFault::OpcodeKind) return kindImmutabilityFault();
            wrote = res.has_value();
            if (wrote) {
              // P39 deep-marks: the optional fourth input licenses a
              // relocation mark on the written payload — bit0 = the
              // value may be a cell index. writeValue lands on
              // masterOf(member), so the mark and its stale-clear
              // check both address the master. A licensed payload that
              // decodes to an ephemeral cell gets the mark; anything
              // else drops a stale one, or the harvest would read the
              // plain integer as a position at the next fold — the
              // same syncMark discipline mapSet applies per slot.
              const auto marks =
                  inputs.size() >= 4 ? toInt(inputs[3]) : std::int64_t{0};
              const bool licensed = (marks & xanadu::fieldSetMarkValue) != 0;
              const CellRef slot  = core_.arena()
                                       .cloneMaster(member, core_.dims().clone)
                                       .value_or(member);
              const auto target = xanadu::relocationTarget(core_.arena(), slot);
              if (licensed && target && zigzag::isEphemeral(*target)) {
                const auto reloc =
                    core_.findOrMintDimension(xanadu::cellRelocationDimension);
                // markCellRelocation is not idempotent — the linked()
                // guard decides the mint, as in mapSet's syncMark.
                if (!core_.arena().linked(slot, reloc, zigzag::DimVector::POS))
                  xanadu::markCellRelocation(core_.arena(), core_, slot);
              } else if (const auto reloc = xanadu::findDimensionByName(
                             core_.arena(), xanadu::cellRelocationDimension,
                             &core_)) {
                if (const auto stale = core_.arena().linked(
                        slot, *reloc, zigzag::DimVector::POS))
                  zigzag::expectWritten(core_.arena().unlink(
                      slot, *reloc, zigzag::DimVector::POS));
              }
            }
            break;
          }
        }
      }
      outputs.push_back(wrote);
    }
    break;
  }
  case OpcodeKind::RunCall: {
    // #RUNCALL box entryDim failTarget argsRank — §6.2's dynamic run:
    // the box's int names a fragment head; follow its +d.entry chain
    // to the entry op, descriptor-check the args rank's arity, bind
    // each value by the parameter's +d.name label on the cursor's
    // +d.vars (the #BIND/#RESOLVE channel), push the frame whose
    // successor is the +d.spin target (the RunResume op), and jump.
    // Every §6.2 refusal lands on the fail target instead.
    if (inputs.size() >= 4 && cursor) {
      const auto &dims     = core_.dims();
      const CellRef failOp = static_cast<CellRef>(toInt(inputs[2]));
      const auto failJump  = [&]() {
        setCursorOpcode(*cursor, failOp);
        jumped = true;
      };
      CellRef head           = static_cast<CellRef>(toInt(inputs[0]));
      const DimRef entryDim  = toInt(inputs[1]);
      const CellRef argsRank = static_cast<CellRef>(toInt(inputs[3]));

      // A member-`def` callsite names the module *symbol*, not the
      // head — the symbol's +d.values lands on the head whenever the
      // method's own walk finished, so a caller lowered before its
      // callee still resolves. Heads are discriminated by +d.entry: a
      // cell carrying one IS the head (dynamic-run shape); a cell
      // lacking one gets the single +d.values hop.
      if (core_.arena().contains(head) &&
          !core_.arena().linked(head, entryDim, zigzag::Posward))
        if (const auto via =
                core_.arena().linked(head, dims.values, zigzag::Posward))
          head = *via;

      // Op first, head second — the same discriminator runFragment
      // applies (meta.cpp): an operand naming an op is the headless-run
      // refusal; a head's +d.entry chain resolves to the graph root,
      // bounded against link cycles like graphRoot's.
      const auto resolved = [&]() -> std::optional<CellRef> {
        if (!core_.arena().contains(head) ||
            opcodeMap_.find(head) != opcodeMap_.end())
          return std::nullopt;
        auto current = head;
        for (std::size_t hops = 0; hops < 16; ++hops) {
          if (opcodeMap_.find(current) != opcodeMap_.end()) return current;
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
      bool wantsOwner = false;
      for (const auto param : params) {
        const auto label =
            core_.arena().linked(param, dims.name, zigzag::Posward);
        if (label && core_.arena().textOf(*label) == "$owner") {
          wantsOwner = true;
          continue;
        }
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

      // The §6.2 frame: an Int64 cell holding the successor op, pushed
      // on the cursor's +d.stack — Call's shape, so the callee's tail
      // Return lands on the RunResume op.
      const auto nextOp =
          core_.arena().linked(opcode, dims.spin, zigzag::Posward);
      if (!nextOp) {
        failJump();
        break;
      }
      CellRef frame = core_.arena().makeCell();
      zigzag::expectWritten(
          core_.arena().setValueBits(frame, xanadu::ValueKind::Int64,
                                     static_cast<std::uint64_t>(*nextOp)));
      const auto oldStack =
          core_.arena().linked(*cursor, dims.stack, zigzag::Posward);
      zigzag::expectWritten(
          core_.arena().link(*cursor, dims.stack, zigzag::Posward, frame));
      if (oldStack) {
        zigzag::expectWritten(
            core_.arena().link(frame, dims.stack, zigzag::Posward, *oldStack));
      }
      // P18: Record caller vars head on the frame cell along +d.vars so
      // Return and RunResume can restore the caller's variable scope.
      const auto callerVars =
          core_.arena().linked(*cursor, dims.vars, zigzag::Posward);

      // §5.8's member convention, continued: `$owner` is not an argument
      // either — it is the caller's *own* owner binding, captured here
      // before the frame severs this rank and re-bound below so a `run`
      // or member callee that captures owner-relative fields resolves the
      // same instance the caller sees. runFragment binds params name-keyed
      // on this rank, so a member/clause caller already carries `$owner`;
      // a caller without one forwards nothing and the callee's #RESOLVE
      // falls back exactly as before.
      std::optional<CellValue> ownerArg;
      if (wantsOwner) {
        const auto &arena     = core_.arena();
        const auto namedOwner = [&](const CellRef var) {
          return arena.textOf(var) == "$owner" &&
                 zigzag::step(arena, var, dims.values).has_value();
        };
        if (const auto value =
                zigzag::firstOf(zigzag::rankAfter(arena, *cursor, dims.vars) |
                                std::views::filter(namedOwner))
                    .and_then(zigzag::hop(arena, dims.values)))
          ownerArg = core_.render(*value);
      }

      if (callerVars) {
        zigzag::expectWritten(
            core_.arena().link(frame, dims.vars, zigzag::Posward, *callerVars));
      }

      // Bind each value by its parameter's +d.name label — #BIND's
      // name-keyed +d.vars/+d.values channel so the callee's #RESOLVE
      // prologue reads them verbatim; labelOf's argN fallback stands
      // for an unlabelled parameter.
      const auto pushVar = [&](std::string_view name, const CellValue &value) {
        CellRef varCell  = core_.arena().makeCell(name);
        CellRef valCell  = core_.arena().makeCell();
        WriteFault fault = WriteFault::None;
        core_.writeValue(valCell, 0, std::nullopt, value, &fault);
        if (fault == WriteFault::OpcodeKind) return false;
        zigzag::expectWritten(
            core_.arena().link(varCell, dims.values, zigzag::Posward, valCell));
        if (const auto varsHead =
                core_.arena().linked(*cursor, dims.vars, zigzag::Posward))
          zigzag::expectWritten(core_.arena().link(varCell, dims.vars,
                                                   zigzag::Posward, *varsHead));
        zigzag::expectWritten(
            core_.arena().link(*cursor, dims.vars, zigzag::Posward, varCell));
        return true;
      };
      for (std::size_t i = 0; i < boundParams.size(); ++i) {
        core_.arena().consumeWork();
        const auto label =
            core_.arena().linked(boundParams[i], dims.name, zigzag::Posward);
        const auto name =
            label ? core_.arena().textOf(*label) : "arg" + std::to_string(i);
        auto value = argValues[i];
        // Same Str-param deref runFragment applies (meta.cpp): Str
        // scalars arrive as int64 referents to their text cells, and
        // the callee's str ops must read text, not the referent's
        // decimal rendering.
        if (const auto typeCell = core_.arena().linked(
                boundParams[i], dims.values, zigzag::Posward);
            typeCell && core_.arena().textOf(*typeCell) == "Str")
          if (const auto n = std::get_if<std::int64_t>(&value);
              n && core_.arena().contains(static_cast<CellRef>(*n)))
            value = CellValue{
                std::string{core_.arena().textOf(static_cast<CellRef>(*n))}};
        if (!pushVar(name, value)) return kindImmutabilityFault();
      }
      // …and the caller's forwarded `$owner`, innermost like the params —
      // only when the callee declares it and the caller carried one.
      if (wantsOwner && ownerArg && !pushVar("$owner", *ownerArg))
        return kindImmutabilityFault();

      setCursorOpcode(*cursor, *resolved);
      jumped = true;
    }
    break;
  }
  case OpcodeKind::RunResume: {
    // #RUNRESUME box failTarget → out: the frame successor a RunCall
    // pushes. Read the head's descriptor produced/result cells — the
    // descriptor's +d.vars records textOf-keyed — produced writes the
    // result into the bound output and spins on; unproduced lands on
    // the fail target — §6.2's post-Return gate.
    if (inputs.size() >= 2 && cursor) {
      const auto &dims     = core_.dims();
      const CellRef head   = static_cast<CellRef>(toInt(inputs[0]));
      const CellRef failOp = static_cast<CellRef>(toInt(inputs[1]));
      bool produced        = false;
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
        std::optional<CellRef> producedCell;
        std::optional<CellRef> resultVal;
        for (const CellRef record :
             zigzag::rankAfter(core_.arena(), *descriptor, dims.vars)) {
          core_.arena().consumeWork();
          const auto key = core_.arena().textOf(record);
          if (key == "result" && !resultVal) {
            resultVal =
                core_.arena().linked(record, dims.values, zigzag::Posward);
          } else if (key == "produced" && !producedCell) {
            producedCell =
                core_.arena().linked(record, dims.values, zigzag::Posward);
          }
          if (resultVal && producedCell) {
            break;
          }
        }
        if (producedCell && core_.arena().contains(*producedCell) &&
            resultVal && core_.arena().contains(*resultVal)) {
          produced = VortexCore::evaluateTruthiness(
              core_.render(*producedCell).value_or(CellValue{false}));
          result = core_.render(*resultVal).value_or(CellValue{false});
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
  case OpcodeKind::ScanPush: {
    if (!inputs.empty()) {
      CellRef subjCell = noCell;
      if (std::holds_alternative<std::string>(inputs[0])) {
        subjCell = core_.arena().makeCell(std::get<std::string>(inputs[0]));
      } else {
        const auto n = toInt(inputs[0]);
        if (core_.arena().contains(static_cast<CellRef>(n))) {
          subjCell = static_cast<CellRef>(n);
        } else {
          subjCell = core_.arena().makeCell(std::to_string(n));
        }
      }
      const CellRef cursorCell =
          core_.arena().makeScalarCell(static_cast<std::int64_t>(1));
      const CellRef tail =
          zigzag::rankTail(core_.arena(), core_.home(), core_.dims().scan);
      zigzag::expectWritten(core_.arena().link(tail, core_.dims().scan,
                                               DimVector::POS, cursorCell));
      zigzag::expectWritten(core_.arena().link(cursorCell, core_.dims().grab,
                                               DimVector::POS, subjCell));
      outputs.emplace_back(static_cast<std::int64_t>(cursorCell));
    }
    break;
  }
  case OpcodeKind::ScanPop: {
    if (!inputs.empty()) {
      const CellRef cursorCell = static_cast<CellRef>(toInt(inputs[0]));
      if (cursorCell != noCell && core_.arena().contains(cursorCell)) {
        const auto prev = zigzag::step(core_.arena(), cursorCell,
                                       core_.dims().scan, DimVector::NEG);
        const auto next = zigzag::step(core_.arena(), cursorCell,
                                       core_.dims().scan, DimVector::POS);
        zigzag::expectWritten(core_.arena().unlink(
            cursorCell, core_.dims().scan, DimVector::NEG));
        zigzag::expectWritten(core_.arena().unlink(
            cursorCell, core_.dims().scan, DimVector::POS));
        if (prev.has_value() && next.has_value()) {
          zigzag::expectWritten(core_.arena().link(*prev, core_.dims().scan,
                                                   DimVector::POS, *next));
        }
      }
    }
    break;
  }
  case OpcodeKind::ScanTab: {
    if (inputs.size() >= 2) {
      const auto targetPos = toInt(inputs[0]);
      const CellRef failOp = static_cast<CellRef>(toInt(inputs[1]));
      const CellRef tail =
          zigzag::rankTail(core_.arena(), core_.home(), core_.dims().scan);
      const auto subjCell =
          tail != core_.home()
              ? core_.arena().linked(tail, core_.dims().grab, DimVector::POS)
              : std::nullopt;
      if (!subjCell || !core_.arena().contains(*subjCell)) {
        if (cursor) {
          setCursorOpcode(*cursor, failOp);
          jumped = true;
        }
        break;
      }
      const std::string subj    = core_.arena().textOf(*subjCell);
      const std::int64_t curPos = core_.arena().asInt64(tail).value_or(1);
      const std::int64_t len    = static_cast<std::int64_t>(subj.size());
      const std::int64_t target =
          targetPos <= 0 ? (len + 1 + targetPos) : targetPos;
      if (target < 1 || target > len + 1) {
        if (cursor) {
          setCursorOpcode(*cursor, failOp);
          jumped = true;
        }
        break;
      }
      std::ignore             = core_.writeValue(tail, 0, std::nullopt, target);
      const std::int64_t from = std::min(curPos, target);
      const std::int64_t to   = std::max(curPos, target);
      const std::size_t start = static_cast<std::size_t>(from - 1);
      const std::size_t count = static_cast<std::size_t>(to - from);
      outputs.emplace_back(subj.substr(start, count));
    }
    break;
  }
  case OpcodeKind::ScanMove: {
    if (inputs.size() >= 2) {
      const auto delta     = toInt(inputs[0]);
      const CellRef failOp = static_cast<CellRef>(toInt(inputs[1]));
      const CellRef tail =
          zigzag::rankTail(core_.arena(), core_.home(), core_.dims().scan);
      const auto subjCell =
          tail != core_.home()
              ? core_.arena().linked(tail, core_.dims().grab, DimVector::POS)
              : std::nullopt;
      if (!subjCell || !core_.arena().contains(*subjCell)) {
        if (cursor) {
          setCursorOpcode(*cursor, failOp);
          jumped = true;
        }
        break;
      }
      const std::string subj       = core_.arena().textOf(*subjCell);
      const std::int64_t curPos    = core_.arena().asInt64(tail).value_or(1);
      const std::int64_t targetPos = curPos + delta;
      const std::int64_t len       = static_cast<std::int64_t>(subj.size());
      const std::int64_t target =
          targetPos <= 0 ? (len + 1 + targetPos) : targetPos;
      if (target < 1 || target > len + 1) {
        if (cursor) {
          setCursorOpcode(*cursor, failOp);
          jumped = true;
        }
        break;
      }
      std::ignore             = core_.writeValue(tail, 0, std::nullopt, target);
      const std::int64_t from = std::min(curPos, target);
      const std::int64_t to   = std::max(curPos, target);
      const std::size_t start = static_cast<std::size_t>(from - 1);
      const std::size_t count = static_cast<std::size_t>(to - from);
      outputs.emplace_back(subj.substr(start, count));
    }
    break;
  }
  case OpcodeKind::ScanMatch: {
    if (inputs.size() >= 2) {
      const std::string prefix = std::holds_alternative<std::string>(inputs[0])
                                     ? std::get<std::string>(inputs[0])
                                     : std::to_string(toInt(inputs[0]));
      const CellRef failOp     = static_cast<CellRef>(toInt(inputs[1]));
      const CellRef tail =
          zigzag::rankTail(core_.arena(), core_.home(), core_.dims().scan);
      const auto subjCell =
          tail != core_.home()
              ? core_.arena().linked(tail, core_.dims().grab, DimVector::POS)
              : std::nullopt;
      if (!subjCell || !core_.arena().contains(*subjCell)) {
        if (cursor) {
          setCursorOpcode(*cursor, failOp);
          jumped = true;
        }
        break;
      }
      const std::string subj    = core_.arena().textOf(*subjCell);
      const std::int64_t curPos = core_.arena().asInt64(tail).value_or(1);
      if (curPos < 1 || curPos > static_cast<std::int64_t>(subj.size() + 1)) {
        if (cursor) {
          setCursorOpcode(*cursor, failOp);
          jumped = true;
        }
        break;
      }
      const std::size_t offset = static_cast<std::size_t>(curPos - 1);
      if (offset + prefix.size() <= subj.size() &&
          std::string_view(subj).substr(offset, prefix.size()) == prefix) {
        outputs.emplace_back(curPos + static_cast<std::int64_t>(prefix.size()));
      } else {
        if (cursor) {
          setCursorOpcode(*cursor, failOp);
          jumped = true;
        }
      }
    }
    break;
  }
  case OpcodeKind::ScanMany: {
    if (inputs.size() >= 2) {
      const std::string charset = std::holds_alternative<std::string>(inputs[0])
                                      ? std::get<std::string>(inputs[0])
                                      : std::to_string(toInt(inputs[0]));
      const CellRef failOp      = static_cast<CellRef>(toInt(inputs[1]));
      const CellRef tail =
          zigzag::rankTail(core_.arena(), core_.home(), core_.dims().scan);
      const auto subjCell =
          tail != core_.home()
              ? core_.arena().linked(tail, core_.dims().grab, DimVector::POS)
              : std::nullopt;
      if (!subjCell || !core_.arena().contains(*subjCell)) {
        if (cursor) {
          setCursorOpcode(*cursor, failOp);
          jumped = true;
        }
        break;
      }
      const std::string subj    = core_.arena().textOf(*subjCell);
      const std::int64_t curPos = core_.arena().asInt64(tail).value_or(1);
      if (curPos < 1 || curPos > static_cast<std::int64_t>(subj.size())) {
        if (cursor) {
          setCursorOpcode(*cursor, failOp);
          jumped = true;
        }
        break;
      }
      const std::size_t offset = static_cast<std::size_t>(curPos - 1);
      std::size_t count        = 0;
      while (offset + count < subj.size() &&
             charset.find(subj[offset + count]) != std::string::npos) {
        ++count;
      }
      if (count > 0) {
        outputs.emplace_back(curPos + static_cast<std::int64_t>(count));
      } else {
        if (cursor) {
          setCursorOpcode(*cursor, failOp);
          jumped = true;
        }
      }
    }
    break;
  }
  case OpcodeKind::ScanUpto: {
    if (inputs.size() >= 2) {
      const std::string charset = std::holds_alternative<std::string>(inputs[0])
                                      ? std::get<std::string>(inputs[0])
                                      : std::to_string(toInt(inputs[0]));
      const CellRef failOp      = static_cast<CellRef>(toInt(inputs[1]));
      const CellRef tail =
          zigzag::rankTail(core_.arena(), core_.home(), core_.dims().scan);
      const auto subjCell =
          tail != core_.home()
              ? core_.arena().linked(tail, core_.dims().grab, DimVector::POS)
              : std::nullopt;
      if (!subjCell || !core_.arena().contains(*subjCell)) {
        if (cursor) {
          setCursorOpcode(*cursor, failOp);
          jumped = true;
        }
        break;
      }
      const std::string subj    = core_.arena().textOf(*subjCell);
      const std::int64_t curPos = core_.arena().asInt64(tail).value_or(1);
      if (curPos < 1 || curPos > static_cast<std::int64_t>(subj.size() + 1)) {
        if (cursor) {
          setCursorOpcode(*cursor, failOp);
          jumped = true;
        }
        break;
      }
      const std::size_t offset = static_cast<std::size_t>(curPos - 1);
      const auto idx           = subj.find_first_of(charset, offset);
      if (idx != std::string::npos) {
        outputs.emplace_back(static_cast<std::int64_t>(idx + 1));
      } else {
        if (cursor) {
          setCursorOpcode(*cursor, failOp);
          jumped = true;
        }
      }
    }
    break;
  }
  case OpcodeKind::ScanAny: {
    if (inputs.size() >= 2) {
      const std::string charset = std::holds_alternative<std::string>(inputs[0])
                                      ? std::get<std::string>(inputs[0])
                                      : std::to_string(toInt(inputs[0]));
      const CellRef failOp      = static_cast<CellRef>(toInt(inputs[1]));
      const CellRef tail =
          zigzag::rankTail(core_.arena(), core_.home(), core_.dims().scan);
      const auto subjCell =
          tail != core_.home()
              ? core_.arena().linked(tail, core_.dims().grab, DimVector::POS)
              : std::nullopt;
      if (!subjCell || !core_.arena().contains(*subjCell)) {
        if (cursor) {
          setCursorOpcode(*cursor, failOp);
          jumped = true;
        }
        break;
      }
      const std::string subj    = core_.arena().textOf(*subjCell);
      const std::int64_t curPos = core_.arena().asInt64(tail).value_or(1);
      if (curPos < 1 || curPos > static_cast<std::int64_t>(subj.size())) {
        if (cursor) {
          setCursorOpcode(*cursor, failOp);
          jumped = true;
        }
        break;
      }
      const std::size_t offset = static_cast<std::size_t>(curPos - 1);
      if (charset.find(subj[offset]) != std::string::npos) {
        outputs.emplace_back(curPos + 1);
      } else {
        if (cursor) {
          setCursorOpcode(*cursor, failOp);
          jumped = true;
        }
      }
    }
    break;
  }
  case OpcodeKind::ScanFind: {
    if (inputs.size() >= 2) {
      const std::string needle = std::holds_alternative<std::string>(inputs[0])
                                     ? std::get<std::string>(inputs[0])
                                     : std::to_string(toInt(inputs[0]));
      const CellRef failOp     = static_cast<CellRef>(toInt(inputs[1]));
      const CellRef tail =
          zigzag::rankTail(core_.arena(), core_.home(), core_.dims().scan);
      const auto subjCell =
          tail != core_.home()
              ? core_.arena().linked(tail, core_.dims().grab, DimVector::POS)
              : std::nullopt;
      if (!subjCell || !core_.arena().contains(*subjCell)) {
        if (cursor) {
          setCursorOpcode(*cursor, failOp);
          jumped = true;
        }
        break;
      }
      const std::string subj    = core_.arena().textOf(*subjCell);
      const std::int64_t curPos = core_.arena().asInt64(tail).value_or(1);
      if (curPos < 1 || curPos > static_cast<std::int64_t>(subj.size() + 1)) {
        if (cursor) {
          setCursorOpcode(*cursor, failOp);
          jumped = true;
        }
        break;
      }
      const std::size_t offset = static_cast<std::size_t>(curPos - 1);
      const auto idx           = subj.find(needle, offset);
      if (idx != std::string::npos) {
        outputs.emplace_back(static_cast<std::int64_t>(idx + 1));
      } else {
        if (cursor) {
          setCursorOpcode(*cursor, failOp);
          jumped = true;
        }
      }
    }
    break;
  }
  case OpcodeKind::ScanPos: {
    if (!inputs.empty()) {
      const CellRef tail =
          zigzag::rankTail(core_.arena(), core_.home(), core_.dims().scan);
      const auto subjCell =
          tail != core_.home()
              ? core_.arena().linked(tail, core_.dims().grab, DimVector::POS)
              : std::nullopt;
      if (!subjCell || !core_.arena().contains(*subjCell)) {
        const CellRef failOp = static_cast<CellRef>(toInt(inputs.back()));
        if (cursor) {
          setCursorOpcode(*cursor, failOp);
          jumped = true;
        }
        break;
      }
      const std::int64_t curPos = core_.arena().asInt64(tail).value_or(1);
      if (inputs.size() >= 2) {
        const auto targetPos   = toInt(inputs[0]);
        const CellRef failOp   = static_cast<CellRef>(toInt(inputs[1]));
        const std::string subj = core_.arena().textOf(*subjCell);
        const std::int64_t len = static_cast<std::int64_t>(subj.size());
        const std::int64_t target =
            targetPos <= 0 ? (len + 1 + targetPos) : targetPos;
        if (curPos == target) {
          outputs.emplace_back(target);
        } else {
          if (cursor) {
            setCursorOpcode(*cursor, failOp);
            jumped = true;
          }
        }
      } else {
        outputs.emplace_back(curPos);
      }
    }
    break;
  }
  case OpcodeKind::ScanSubject: {
    if (!inputs.empty()) {
      const CellRef tail =
          zigzag::rankTail(core_.arena(), core_.home(), core_.dims().scan);
      const auto subjCell =
          tail != core_.home()
              ? core_.arena().linked(tail, core_.dims().grab, DimVector::POS)
              : std::nullopt;
      if (!subjCell || !core_.arena().contains(*subjCell)) {
        const CellRef failOp = static_cast<CellRef>(toInt(inputs[0]));
        if (cursor) {
          setCursorOpcode(*cursor, failOp);
          jumped = true;
        }
        break;
      }
      outputs.emplace_back(core_.arena().textOf(*subjCell));
    }
    break;
  }
  case OpcodeKind::New: {
    std::vector<CellRef> inCells  = core_.inputsOf(opcode);
    std::vector<CellRef> outCells = core_.outputsOf(opcode);
    if (inCells.size() >= 3 || inputs.size() >= 3) {
      auto c   = resolveCell(inCells, inputs, 0, core_.arena());
      DimRef d = inputs.size() >= 2 ? toInt(inputs[1]) : 0;
      bool neg = inputs.size() >= 3 && toInt(inputs[2]) < 0;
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
    std::vector<CellRef> inCells = core_.inputsOf(opcode);
    if (!inCells.empty() || !inputs.empty()) {
      const auto c     = resolveCell(inCells, inputs, 0, core_.arena());
      std::int64_t off = inputs.size() >= 2 ? toInt(inputs[1]) : 0;
      std::optional<std::int64_t> len =
          inputs.size() >= 3 ? std::optional<std::int64_t>{toInt(inputs[2])}
                             : std::nullopt;
      std::optional<CellValue> repl = inputs.size() >= 4
                                          ? std::optional<CellValue>(inputs[3])
                                          : std::nullopt;
      if (c) {
        if (repl) {
          WriteFault fault = WriteFault::None;
          const auto res   = core_.writeValue(*c, off, len, *repl, &fault);
          if (fault == WriteFault::OpcodeKind) {
            return kindImmutabilityFault();
          }
          outputs.emplace_back(res ? *res : noCell);
        } else {
          const auto res = core_.readValue(*c, off, len);
          outputs.emplace_back(res ? *res : noCell);
        }
      } else {
        outputs.emplace_back(noCell);
      }
    }
    break;
  }
  case OpcodeKind::Splice: {
    std::vector<CellRef> inCells = core_.inputsOf(opcode);
    if (inCells.size() >= 4 || inputs.size() >= 4) {
      const auto c     = resolveCell(inCells, inputs, 0, core_.arena());
      std::int64_t off = toInt(inputs[1]);
      std::int64_t len = toInt(inputs[2]);
      if (c) {
        WriteFault fault = WriteFault::None;
        const auto res   = core_.splice(*c, off, len, inputs[3], &fault);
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
    std::vector<CellRef> inCells  = core_.inputsOf(opcode);
    std::vector<CellRef> outCells = core_.outputsOf(opcode);
    if (!inCells.empty() || !inputs.empty()) {
      const auto c = resolveCell(inCells, inputs, 0, core_.arena());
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
  case OpcodeKind::Jump: {
    if (!inputs.empty() && cursor) {
      CellRef targetOp = toInt(inputs[0]);
      setCursorOpcode(*cursor, targetOp);
      jumped = true;
    }
    break;
  }
  case OpcodeKind::Branch: {
    if (inputs.size() >= 2 && cursor &&
        VortexCore::evaluateTruthiness(inputs[0])) {
      CellRef targetOp = toInt(inputs[1]);
      setCursorOpcode(*cursor, targetOp);
      jumped = true;
    }
    break;
  }
  case OpcodeKind::Call: {
    if (!inputs.empty() && cursor) {
      CellRef targetOp = toInt(inputs[0]);
      const auto nextOp =
          core_.arena().linked(opcode, core_.dims().spin, false);
      if (nextOp) {
        CellRef frame = core_.arena().makeCell();
        zigzag::expectWritten(
            core_.arena().setValueBits(frame, xanadu::ValueKind::Int64,
                                       static_cast<std::uint64_t>(*nextOp)));
        const auto oldStack =
            core_.arena().linked(*cursor, core_.dims().stack, false);
        zigzag::expectWritten(
            core_.arena().link(*cursor, core_.dims().stack, false, frame));
        if (oldStack) {
          zigzag::expectWritten(
              core_.arena().link(frame, core_.dims().stack, false, *oldStack));
        }
        // P18: Record caller vars head on the frame cell along +d.vars
        const auto callerVars =
            core_.arena().linked(*cursor, core_.dims().vars, false);
        if (callerVars) {
          zigzag::expectWritten(
              core_.arena().link(frame, core_.dims().vars, false, *callerVars));
        }
      }
      setCursorOpcode(*cursor, targetOp);
      jumped = true;
    }
    break;
  }
  case OpcodeKind::Return: {
    if (cursor) {
      const auto frame =
          core_.arena().linked(*cursor, core_.dims().stack, false);
      if (frame) {
        auto returnOpVal = core_.arena().asInt64(*frame);
        CellRef returnOp =
            returnOpVal ? static_cast<CellRef>(*returnOpVal) : noCell;
        const auto nextStack =
            core_.arena().linked(*frame, core_.dims().stack, false);
        // P18: Restore caller's +d.vars head recorded on frame
        const auto callerVars =
            core_.arena().linked(*frame, core_.dims().vars, false);
        zigzag::expectWritten(
            core_.arena().link(*cursor, core_.dims().vars, false, callerVars));
        zigzag::expectWritten(
            core_.arena().link(*cursor, core_.dims().stack, false, nextStack));
        setCursorOpcode(*cursor, returnOp);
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
      outputs.emplace_back(valCell);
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
    if (inputs.empty() || !VortexCore::evaluateTruthiness(inputs[0])) {
      return ExecutionResult{.success           = false,
                             .contractViolation = ContractViolationKind::None,
                             .failingClause     = opcode,
                             .errorMessage      = "Assertion failed"};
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
  case OpcodeKind::StrLen: {
    if (!inputs.empty()) {
      const std::string s = std::holds_alternative<std::string>(inputs[0])
                                ? std::get<std::string>(inputs[0])
                                : std::to_string(toInt(inputs[0]));
      outputs.emplace_back(static_cast<std::int64_t>(s.size()));
    }
    break;
  }
  case OpcodeKind::ByteAt: {
    if (inputs.size() >= 2) {
      const std::string s    = std::holds_alternative<std::string>(inputs[0])
                                   ? std::get<std::string>(inputs[0])
                                   : std::to_string(toInt(inputs[0]));
      const std::int64_t idx = toInt(inputs[1]);
      const auto sz          = static_cast<std::int64_t>(s.size());
      std::int64_t eff       = 0;
      bool valid             = false;
      if (idx > 0) {
        eff   = idx;
        valid = (eff <= sz);
      } else if (idx < 0) {
        eff   = sz + 1 + idx;
        valid = (eff >= 1 && eff <= sz);
      }
      if (!valid) {
        if (backtrack(cursor)) {
          jumped = true;
          break;
        }
        return ExecutionResult{.success           = false,
                               .contractViolation = ContractViolationKind::None,
                               .failingClause     = opcode,
                               .errorMessage = "ByteAt index out of bounds"};
      }
      outputs.emplace_back(static_cast<std::int64_t>(
          static_cast<unsigned char>(s[static_cast<std::size_t>(eff - 1)])));
    }
    break;
  }
  case OpcodeKind::StrSlice: {
    if (inputs.size() >= 3) {
      const std::string s = std::holds_alternative<std::string>(inputs[0])
                                ? std::get<std::string>(inputs[0])
                                : std::to_string(toInt(inputs[0]));
      const std::int64_t rawStart = toInt(inputs[1]);
      const std::int64_t rawEnd   = toInt(inputs[2]);
      const auto sz               = static_cast<std::int64_t>(s.size());
      const std::int64_t start    = rawStart < 0 ? sz + 1 + rawStart : rawStart;
      const std::int64_t end      = rawEnd < 0 ? sz + 1 + rawEnd : rawEnd;

      if (end == start - 1) {
        outputs.emplace_back(std::string{});
        break;
      }
      if (start < 1 || end > sz || end < start - 1) {
        if (backtrack(cursor)) {
          jumped = true;
          break;
        }
        return ExecutionResult{.success           = false,
                               .contractViolation = ContractViolationKind::None,
                               .failingClause     = opcode,
                               .errorMessage = "StrSlice index out of bounds"};
      }
      outputs.emplace_back(s.substr(static_cast<std::size_t>(start - 1),
                                    static_cast<std::size_t>(end - start + 1)));
    }
    break;
  }
  case OpcodeKind::IntToStr: {
    if (!inputs.empty()) {
      outputs.emplace_back(std::to_string(toInt(inputs[0])));
    }
    break;
  }
  case OpcodeKind::StrToInt: {
    if (!inputs.empty()) {
      if (std::holds_alternative<std::int64_t>(inputs[0])) {
        outputs.emplace_back(std::get<std::int64_t>(inputs[0]));
        break;
      }
      const auto *s = std::get_if<std::string>(&inputs[0]);
      if (!s || s->empty()) {
        if (backtrack(cursor)) {
          jumped = true;
          break;
        }
        return ExecutionResult{.success           = false,
                               .contractViolation = ContractViolationKind::None,
                               .failingClause     = opcode,
                               .errorMessage = "StrToInt invalid integer text"};
      }
      std::int64_t parsed = 0;
      const auto [ptr, ec] =
          std::from_chars(s->data(), s->data() + s->size(), parsed);
      if (ec != std::errc{} || ptr != s->data() + s->size()) {
        if (backtrack(cursor)) {
          jumped = true;
          break;
        }
        return ExecutionResult{.success           = false,
                               .contractViolation = ContractViolationKind::None,
                               .failingClause     = opcode,
                               .errorMessage = "StrToInt invalid integer text"};
      }
      outputs.emplace_back(parsed);
    }
    break;
  }
  case OpcodeKind::Unify: {
    std::vector<CellRef> inCells = core_.inputsOf(opcode);
    const auto a = resolveCell(inCells, inputs, 0, core_.arena());
    const auto b = resolveCell(inCells, inputs, 1, core_.arena());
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
  case OpcodeKind::IsVar: {
    std::vector<CellRef> inCells = core_.inputsOf(opcode);
    const auto c = resolveCell(inCells, inputs, 0, core_.arena());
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
    std::vector<CellRef> inCells = core_.inputsOf(opcode);
    std::vector<CellRef> args;
    std::size_t maxArgs = std::max(inCells.size(), inputs.size());
    for (std::size_t i = 1; i < maxArgs; ++i) {
      const auto argCell = resolveCell(inCells, inputs, i, core_.arena());
      if (argCell) {
        args.push_back(*argCell);
      }
    }
    CellRef term = core_.arena().makeCell(functor);
    CellRef prev = noCell;
    for (CellRef arg : args) {
      if (prev == noCell) {
        zigzag::expectWritten(
            core_.arena().link(term, core_.dims().grab, false, arg));
      } else {
        zigzag::expectWritten(
            core_.arena().link(prev, core_.dims().step, false, arg));
      }
      prev = arg;
    }
    outputs.emplace_back(static_cast<std::int64_t>(term));
    break;
  }
  case OpcodeKind::Deref: {
    std::vector<CellRef> inCells = core_.inputsOf(opcode);
    const auto c = resolveCell(inCells, inputs, 0, core_.arena());
    if (c) {
      zigzag::Vlog vlog{.m     = core_.arena(),
                        .clone = core_.dims().clone,
                        .grab  = core_.dims().grab,
                        .step  = core_.dims().step,
                        .vars  = core_.dims().vars};
      outputs.emplace_back(static_cast<std::int64_t>(vlog.deref(*c)));
    } else {
      outputs.emplace_back(static_cast<std::int64_t>(noCell));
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
    if (inputs.size() != 1 ||
        !std::holds_alternative<std::int64_t>(inputs.front())) {
      return invalidChoice();
    }
    const auto rawAlt = std::get<std::int64_t>(inputs.front());
    if (rawAlt < 0 || static_cast<std::uint64_t>(rawAlt) >
                          std::numeric_limits<CellRef>::max()) {
      return invalidChoice();
    }
    const auto altOp = static_cast<CellRef>(rawAlt);
    if (altOp == noCell || !core_.arena().contains(altOp) ||
        !getOpcodeKind(altOp)) {
      return invalidChoice();
    }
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
    break;
  case OpcodeKind::Nop: {
    // Track 4C/4E: a Nop whose content is a `#`-labelled stdlib host op
    // is a function descriptor the driver services through the
    // registered handler — the rendered inputs arrive on `inputs` and
    // the produced values land on `outputs`, the same contract
    // `VortexStdLib::call(CellRef, args)` honours for module ops. An
    // unlabelled Nop (or one with no handler) stays inert.
    if (hostOp_) {
      const auto label = core_.arena().textOf(opcode);
      if (label.starts_with("#")) {
        outputs = hostOp_(opcode, inputs);
        if (outputs.empty()) {
          // A host op that produced no value is an `Opt` miss — surface
          // the canonical `none` cell ref so `?`/`??`/`is_some` have a
          // defined payload to test rather than a stale output wing.
          outputs.push_back(static_cast<std::int64_t>(core_.noneCell()));
        }
      }
    }
    break;
  }
  default:
    break;
  }
  return ExecutionResult{.success           = true,
                         .contractViolation = ContractViolationKind::None,
                         .failingClause     = std::nullopt,
                         .errorMessage      = ""};
}

ExecutionResult VortexVM::step(CellRef cursor) {
  const auto op = getCursorOpcode(cursor);
  if (!op) {
    return ExecutionResult{.success           = true,
                           .contractViolation = ContractViolationKind::None,
                           .failingClause     = std::nullopt,
                           .errorMessage      = "Finished"};
  }

  auto kindOpt    = getOpcodeKind(*op);
  OpcodeKind kind = kindOpt ? *kindOpt : OpcodeKind::Nop;
  if (kind == OpcodeKind::Halt) {
    return ExecutionResult{.success           = true,
                           .contractViolation = ContractViolationKind::None,
                           .failingClause     = std::nullopt,
                           .errorMessage      = "Halted"};
  }

  totalCycles_++;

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
  std::vector<CellRef> inputCells = core_.inputsOf(*op);
  std::unordered_set<CellRef> processedIn;
  for (CellRef paramCell : inputCells) {
    if (processedIn.insert(paramCell).second && core_.hasPipeline(paramCell)) {
      const auto pipelineResult = runPipeline(paramCell);
      if (!pipelineResult.success) {
        return pipelineResult;
      }
    }
  }

  // 3. Snapshot-Before-Write
  std::vector<CellValue> oldInputs;
  oldInputs.reserve(inputCells.size());
  for (CellRef paramCell : inputCells) {
    oldInputs.push_back(core_.render(paramCell).value());
  }

  // 4. Memoization Check (d.cache)
  std::vector<CellRef> outCells = core_.outputsOf(*op);
  bool memoHit                  = false;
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

  if (isMemoized(*op)) {
    if (const auto key = getMemoKey(*op)) {
      CellRef pin = core_.getOrCreateMemoPin(*key);
      auto cached = core_.lookupMemo(pin, oldInputs);
      if (cached.has_value()) {
        memoHit    = true;
        newOutputs = *cached;
        for (std::size_t i = 0;
             i < std::min(outCells.size(), newOutputs.size()); ++i) {
          WriteFault fault = WriteFault::None;
          std::ignore      = core_.writeValue(outCells[i], 0, std::nullopt,
                                              newOutputs[i], &fault);
          if (fault == WriteFault::OpcodeKind) {
            return kindImmutabilityFault(*op);
          }
        }
      }
    }
  }

  // 5. Opcode Body Execution & Output Write
  bool jumped = false;
  if (!memoHit) {
    auto execRes =
        executeOpcodeBody(kind, *op, oldInputs, newOutputs, cursor, jumped);
    if (!execRes.success) {
      return execRes;
    }

    // Write outputs for non-structural opcodes

    if (kind != OpcodeKind::New && kind != OpcodeKind::Clone &&
        kind != OpcodeKind::Link && kind != OpcodeKind::Break &&
        kind != OpcodeKind::Linked) {
      for (std::size_t i = 0; i < std::min(outCells.size(), newOutputs.size());
           ++i) {
        WriteFault fault = WriteFault::None;
        std::ignore      = core_.writeValue(outCells[i], 0, std::nullopt,
                                            newOutputs[i], &fault);
        if (fault == WriteFault::OpcodeKind) {
          return kindImmutabilityFault(*op);
        }
      }
    }

    // 6. Output Parameter Postprocessing (-d.grab -> +d.spin)
    std::unordered_set<CellRef> processedOut;
    for (CellRef outCell : outCells) {
      if (processedOut.insert(outCell).second && core_.hasPipeline(outCell)) {
        const auto pipelineResult = runPipeline(outCell);
        if (!pipelineResult.success) {
          return pipelineResult;
        }
      }
    }
  }

  // 7. Postcondition Evaluation (+d.contract)
  std::vector<CellValue> finalOutputs;
  finalOutputs.reserve(outCells.size());
  for (CellRef outCell : outCells) {
    finalOutputs.push_back(core_.render(outCell).value());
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

  // 8. Memoization Record (on Miss)
  if (!memoHit) {
    if (const auto key = getMemoKey(*op)) {
      CellRef pin = core_.getOrCreateMemoPin(*key);
      core_.recordMemo(pin, oldInputs, finalOutputs);
    }
  }

  // 9. Advance Cursor
  if (!jumped) {
    const auto nextOp = core_.arena().linked(*op, core_.dims().spin, false);
    setCursorOpcode(cursor, nextOp);
  }

  return ExecutionResult{.success           = true,
                         .contractViolation = ContractViolationKind::None,
                         .failingClause     = std::nullopt,
                         .errorMessage      = ""};
}

ExecutionResult VortexVM::run(CellRef cursor, std::size_t maxCycles,
                              std::stop_token stopToken) {
  for (std::size_t i = 0; i < maxCycles; ++i) {
    if (stopToken.stop_requested()) {
      return ExecutionResult{.success           = false,
                             .contractViolation = ContractViolationKind::None,
                             .failingClause     = std::nullopt,
                             .errorMessage      = "Cancelled by cut"};
    }
    const auto op = getCursorOpcode(cursor);
    if (!op) {
      return ExecutionResult{.success           = true,
                             .contractViolation = ContractViolationKind::None,
                             .failingClause     = std::nullopt,
                             .errorMessage      = "Finished"};
    }
    auto kind = getOpcodeKind(*op);
    if (kind && *kind == OpcodeKind::Halt) {
      return ExecutionResult{.success           = true,
                             .contractViolation = ContractViolationKind::None,
                             .failingClause     = std::nullopt,
                             .errorMessage      = "Halted"};
    }
    auto res = step(cursor);
    if (!res.success) {
      return res;
    }
  }
  return ExecutionResult{.success           = false,
                         .contractViolation = ContractViolationKind::None,
                         .failingClause     = std::nullopt,
                         .errorMessage      = "Exceeded max cycles"};
}

std::size_t VortexVM::stepScheduler(std::stop_token stopToken) {
  if (stopToken.stop_requested()) {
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
