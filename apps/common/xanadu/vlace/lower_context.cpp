/**
 * @file lower_context.cpp
 * @brief The shared lowering helpers (card L0): emission, scopes, tables, and
 *        the run-time error encoding. Nothing here is card-specific.
 */
#include "common/xanadu/vlace/lower_context.hpp"

#include <algorithm>
#include <format>

#include "common/xanadu/zigzag/arena_manifold.hpp"

namespace xanadu::vlace::lower {

using zigzag::CellRef;
using zigzag::vortex::CellValue;
using zigzag::vortex::OpcodeKind;

namespace {

/// The text of LoweringBudgetExceeded.
constexpr std::string_view loweringBudgetText =
    "VLace lowering cell budget exhausted";

/// The CompileError a stored code stands for, nullopt when the number names
/// none: the code travels as a scalar cell, so it is checked as a number.
std::optional<CompileError> codeFromInt(std::int64_t value) {
  constexpr auto first = static_cast<std::int64_t>(CompileError::LexicalError);
  constexpr auto last  = static_cast<std::int64_t>(CompileError::NotExportable);
  if (value < first || value > last) return std::nullopt;
  return static_cast<CompileError>(value);
}

} // namespace

// -- CtorTable ----------------------------------------------------------------

CtorTable *CtorTable::declare(CtorInfo info) {
  for (const auto &field : info.fields) fieldOwners_[field] = info.name;
  ctors_[info.name] = std::move(info);
  return this;
}

std::optional<CtorInfo> CtorTable::find(std::string_view ctor) const {
  const auto it = ctors_.find(std::string(ctor));
  if (it == ctors_.end()) return std::nullopt;
  return it->second;
}

std::optional<std::string> CtorTable::fieldOwner(std::string_view field) const {
  const auto it = fieldOwners_.find(std::string(field));
  if (it == fieldOwners_.end()) return std::nullopt;
  return it->second;
}

std::optional<std::size_t> CtorTable::fieldIndex(std::string_view ctor,
                                                 std::string_view field) const {
  const auto info = find(ctor);
  if (!info) return std::nullopt;
  for (std::size_t i = 0; i < info->fields.size(); ++i) {
    if (info->fields[i] == field) return i;
  }
  return std::nullopt;
}

// -- LowerState ---------------------------------------------------------------

const LowerState::KernelDims &
LowerState::kernelDims(zigzag::vortex::VortexCore &core) {
  if (!kernelDims_) {
    kernelDims_ =
        KernelDims{.thunk      = core.findOrMintDimension("d.thunk"),
                   .failCode   = core.findOrMintDimension("d.failcode"),
                   .failLine   = core.findOrMintDimension("d.failline"),
                   .failColumn = core.findOrMintDimension("d.failcolumn")};
  }
  return *kernelDims_;
}

// -- LowerContext -------------------------------------------------------------

LowerContext::LowerContext(Compiler &compiler)
    : compiler_(compiler), core_(compiler.core()), vm_(compiler.vm()),
      state_(compiler.lowerState()) {
  scopes_.push_back(Scope{.kind = ScopeKind::Frame, .names = {}});
}

void LowerContext::chargeCells(std::size_t count) {
  generatedCells_ += count;
  if (generatedCells_ > maxGeneratedCells) {
    throw LoweringBudgetExceeded(budgetError(loweringBudgetText));
  }
}

CellRef LowerContext::emitOp(OpcodeKind kind, std::string_view label) {
  chargeCells(1);
  const CellRef op = vm_.mintOpcode(kind, label);
  state_.noteOp(op);
  placeLabel(op);
  return op;
}

CellRef LowerContext::mintLabel(std::string_view name) {
  chargeCells(1);
  const CellRef label = vm_.mintOpcode(OpcodeKind::Nop, name);
  state_.noteOp(label);
  return label;
}

void LowerContext::placeLabel(CellRef label) {
  if (!block_.entry) block_.entry = label;
  if (block_.tail) {
    zigzag::expectWritten(
        core_.arena().link(*block_.tail, core_.dims().spin, false, label));
  }
  block_.tail = label;
}

CellRef LowerContext::branchIfFalse(Operand cond, CellRef label) {
  const CellRef branch = emitOp(OpcodeKind::BranchFalseCell, "#vlace_branch");
  emitInput(branch, cond.cell);
  emitInput(branch, label);
  return branch;
}

CellRef LowerContext::branchIfAbsent(Operand slot, CellRef label) {
  const CellRef test = emitOp(OpcodeKind::IsAbsent, "#vlace_is_absent");
  emitInput(test, slot.cell);
  const Operand absent = newRegister();
  emitOutput(test, absent.cell);
  const CellRef branch = emitOp(OpcodeKind::Branch, "#vlace_branch_absent");
  emitInput(branch, absent.cell);
  emitInput(branch, label);
  return branch;
}

CellRef LowerContext::jumpTo(CellRef label) {
  return branchIfFalse(emitConstant(CellValue{false}), label);
}

void LowerContext::abandonTail() {
  chargeCells(1);
  block_.tail = core_.arena().makeCell();
}

void LowerContext::emitInput(CellRef op, CellRef operand) {
  core_.bindInput(op, operand);
}

void LowerContext::emitOutput(CellRef op, CellRef target) {
  core_.bindOutput(op, target);
  block_.locals.push_back(target);
}

Operand LowerContext::emitConstant(const CellValue &value) {
  chargeCells(1);
  const CellRef cell = core_.arena().makeCell();
  // Offset 0 with no length replaces the cell's whole value.
  core_.writeValue(cell, 0, std::nullopt, value);
  return Operand(cell, Evaluation::Whnf);
}

Operand LowerContext::newRegister() {
  chargeCells(1);
  const CellRef cell = core_.arena().makeCell();
  block_.locals.push_back(cell);
  return Operand(cell, Evaluation::Unknown);
}

Block LowerContext::swapBlock(Block next) noexcept {
  return std::exchange(block_, std::move(next));
}

CellRef LowerContext::emitRuntimeFailure(CompileError code, SourceLocation loc,
                                         std::string_view detail) {
  const CellRef op = emitOp(OpcodeKind::Assert, "#vlace_fail");
  emitInput(op, emitConstant(CellValue{false}).cell);
  // The Assert's diagnostic is the detail text. Code and position ride beside
  // it as scalar cells, so reading them back never parses the text.
  const auto &dims    = state_.kernelDims(core_);
  const CellRef where = emitConstant(CellValue{std::string(detail)}).cell;
  chargeCells(3);
  auto &arena       = core_.arena();
  const auto attach = [&](const zigzag::DimRef dim, const std::int64_t value) {
    zigzag::expectWritten(
        arena.link(where, dim, false, arena.makeScalarCell(value)));
  };
  attach(dims.failCode, static_cast<std::int64_t>(code));
  attach(dims.failLine, static_cast<std::int64_t>(loc.line));
  attach(dims.failColumn, static_cast<std::int64_t>(loc.column));
  emitInput(op, where);
  return op;
}

LowerContext::ScopeGuard LowerContext::pushScope(ScopeKind kind) {
  scopes_.push_back(Scope{.kind = kind, .names = {}});
  return ScopeGuard(this);
}

void LowerContext::popScope() noexcept { scopes_.pop_back(); }

LowerContext *LowerContext::addCapture(std::string name, Operand outer,
                                       Operand inner) {
  auto frame = std::ranges::find_if(
      scopes_.rbegin(), scopes_.rend(),
      [](const Scope &s) { return s.kind == ScopeKind::Frame; });
  frame->names.insert_or_assign(name, inner);
  frame->captures.push_back(
      Capture{.name = std::move(name), .outer = outer, .inner = inner});
  return this;
}

std::span<const LowerContext::Capture> LowerContext::captures() const {
  const auto frame = std::ranges::find_if(
      scopes_.rbegin(), scopes_.rend(),
      [](const Scope &s) { return s.kind == ScopeKind::Frame; });
  return frame->captures;
}

LowerContext *LowerContext::bind(std::string name, Operand operand) {
  scopes_.back().names.insert_or_assign(std::move(name), operand);
  return this;
}

std::optional<ScopeHit> LowerContext::lookup(std::string_view name) const {
  const std::string key(name);
  std::size_t frames = 0;
  for (auto it = scopes_.rbegin(); it != scopes_.rend(); ++it) {
    const auto hit = it->names.find(key);
    if (hit != it->names.end())
      return ScopeHit{.operand = hit->second, .frameDepth = frames};
    if (it->kind == ScopeKind::Frame) ++frames;
  }
  return std::nullopt;
}

// -- Errors -------------------------------------------------------------------

std::unexpected<EvalError> fail(CompileError code, std::string detail,
                                SourceLocation loc) {
  return std::unexpected(
      EvalError{.code = code, .detail = std::move(detail), .loc = loc});
}

std::unexpected<EvalError> notLowered(std::string_view what,
                                      SourceLocation loc) {
  return fail(CompileError::UnexpectedToken,
              std::format("VM lowering is not implemented for VLace {}", what),
              loc);
}

EvalError budgetError(std::string_view what) {
  return EvalError{
      .code   = CompileError::BudgetExhausted,
      .detail = std::format("Vlace evaluation budget exhausted: {}", what),
      .loc    = {}};
}

std::optional<EvalError> budgetErrorOf(const std::exception &error) {
  if (dynamic_cast<const zigzag::BudgetExhausted *>(&error) == nullptr)
    return std::nullopt;
  return budgetError(error.what());
}

std::optional<EvalError>
readRuntimeFailure(const zigzag::vortex::ExecutionResult &r,
                   zigzag::vortex::VortexCore &core, LowerState &state) {
  if (!r.failingClause) return std::nullopt;
  const auto operands = core.inputsOf(*r.failingClause);
  if (operands.size() != 2) return std::nullopt;
  auto &arena      = core.arena();
  const auto &dims = state.kernelDims(core);
  const auto read =
      [&](const zigzag::DimRef dim) -> std::optional<std::int64_t> {
    const auto cell = arena.linked(operands[1], dim, zigzag::DimVector::POS);
    if (!cell) return std::nullopt;
    return arena.asInt64(*cell);
  };
  const auto code   = read(dims.failCode);
  const auto line   = read(dims.failLine);
  const auto column = read(dims.failColumn);
  if (!code || !line || !column || *line < 0 || *column < 0)
    return std::nullopt;
  const auto known = codeFromInt(*code);
  if (!known) return std::nullopt;
  return EvalError{
      .code   = *known,
      .detail = r.errorMessage,
      .loc    = SourceLocation{.line   = static_cast<std::size_t>(*line),
                               .column = static_cast<std::size_t>(*column)}};
}

EvalError failureToEval(const zigzag::vortex::ExecutionResult &r,
                        zigzag::vortex::VortexCore &core, LowerState &state) {
  if (auto typed = readRuntimeFailure(r, core, state)) return *typed;
  if (r.budgetExhausted()) return budgetError(r.errorMessage);
  // A thunk that demands its own value never finishes: the program ran out
  // of evaluation, not of a setting.
  if (r.faultKind() == zigzag::vortex::FaultKind::Loop)
    return EvalError{.code   = CompileError::BudgetExhausted,
                     .detail = r.errorMessage,
                     .loc    = {}};
  return EvalError{.code = CompileError::UnexpectedToken,
                   .detail =
                       std::format("vlace: VM failure: {}", r.errorMessage),
                   .loc = {}};
}

} // namespace xanadu::vlace::lower
