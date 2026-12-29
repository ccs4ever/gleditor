#include "common/xanadu/vortex/routine_assembler.hpp"

#include <stdexcept>
#include <utility>

#include "common/xanadu/zigzag/zzstructure.hpp"

namespace zigzag::vortex {

namespace {

// A refusal here is a defect of the library's own tables, so it throws.
template <typename T, typename E>
T built(std::expected<T, E> made, const std::string &name) {
  if (!made)
    throw std::logic_error("assembling " + name + ": " + made.error().message);
  return *std::move(made);
}

} // namespace

RoutineAssembler::RoutineAssembler(VortexCore &core, VortexVM &vm,
                                   const std::string_view name)
    : core_(core), vm_(vm), name_(name),
      descriptor_(built(vm.reserveFrameDescriptor(), name_)),
      zero_(core.arena().makeScalarCell(std::int64_t{0})),
      one_(core.arena().makeScalarCell(std::int64_t{1})),
      minusOne_(core.arena().makeScalarCell(std::int64_t{-1})) {}

CellRef RoutineAssembler::argument() {
  if (required_ != arguments_.size() || rest_)
    throw std::logic_error(name_ + ": a required argument after an optional");
  const CellRef slot = local();
  arguments_.emplace_back(slot, FramePortKind::Cell);
  ++required_;
  return slot;
}

CellRef RoutineAssembler::optionalArgument(const CellRef fallback) {
  if (rest_)
    throw std::logic_error(name_ + ": an argument after the rest arguments");
  const CellRef given = local();
  const CellRef slot  = local();
  arguments_.emplace_back(given, FramePortKind::Cell);
  const Label chosen = label();
  copyRef(fallback, slot);
  branchUnless(present(given), chosen);
  copyRef(given, slot);
  placeLabel(chosen);
  return slot;
}

CellRef RoutineAssembler::restArguments() {
  if (rest_)
    throw std::logic_error(name_ + ": an argument after the rest arguments");
  const CellRef slot = local();
  arguments_.emplace_back(slot, FramePortKind::Stream);
  rest_ = true;
  return slot;
}

CellRef RoutineAssembler::capture() {
  if (captures_ != arguments_.size())
    throw std::logic_error(name_ + ": a captured value after an argument");
  const CellRef slot = local();
  arguments_.emplace_back(slot, FramePortKind::Stream);
  ++captures_;
  const CellRef iterator = local();
  const CellRef named    = local();
  op(OpcodeKind::StreamBegin, {slot}, {iterator});
  op(OpcodeKind::IteratorNext, {iterator}, {named, local()});
  return named;
}

CellRef RoutineAssembler::closure(const CellRef descriptor,
                                  const std::span<const CellRef> captured) {
  std::vector<CellRef> inputs{descriptor};
  for (const CellRef value : captured) {
    const CellRef stream = emptyList();
    const Label none     = label();
    branchUnless(present(value), none);
    append(stream, value);
    placeLabel(none);
    inputs.push_back(stream);
  }
  const CellRef made = local();
  const CellRef call = emit(OpcodeKind::CreateClosure, {}, {made});
  for (const CellRef input : inputs) core_.bindInput(call, input);
  chain(call);
  return made;
}

CellRef RoutineAssembler::listArgument() {
  const CellRef slot = local();
  arguments_.emplace_back(slot, FramePortKind::Stream);
  ++required_;
  return slot;
}

CellRef RoutineAssembler::listResult() {
  const CellRef slot = local();
  results_.emplace_back(slot, FramePortKind::Stream);
  op(OpcodeKind::StreamClear, {}, {slot});
  return slot;
}

CellRef RoutineAssembler::falsity() {
  const CellRef answer = local();
  op(OpcodeKind::Lt, {zero_, zero_}, {answer});
  return answer;
}

CellRef RoutineAssembler::truth() {
  const CellRef answer = local();
  op(OpcodeKind::Eq, {zero_, zero_}, {answer});
  return answer;
}

CellRef RoutineAssembler::emptyList() {
  const CellRef slot = local();
  op(OpcodeKind::StreamClear, {}, {slot});
  return slot;
}

RoutineAssembler &RoutineAssembler::append(const CellRef stream,
                                           const CellRef item) {
  op(OpcodeKind::StreamAppend, {item}, {stream});
  return *this;
}

CellRef RoutineAssembler::result() {
  const CellRef slot = local();
  results_.emplace_back(slot, FramePortKind::Cell);
  return slot;
}

CellRef RoutineAssembler::local() {
  return locals_.emplace_back(core_.arena().makeCell());
}

CellRef RoutineAssembler::constant(const std::int64_t value) {
  return core_.arena().makeScalarCell(value);
}

CellRef RoutineAssembler::constant(const double value) {
  return core_.arena().makeScalarCell(value);
}

CellRef RoutineAssembler::constant(const std::string_view text) {
  return core_.arena().makeCell(text);
}

CellRef RoutineAssembler::truth(const bool value) {
  return core_.arena().makeScalarCell(value);
}

CellRef RoutineAssembler::emit(const OpcodeKind kind,
                               const std::span<const CellRef> inputs,
                               const std::span<const CellRef> outputs) {
  const CellRef made = instructions_.emplace_back(vm_.mintOpcode(kind, name_));
  for (const CellRef input : inputs) core_.bindInput(made, input);
  for (const CellRef output : outputs) core_.bindOutput(made, output);
  return made;
}

void RoutineAssembler::chain(const CellRef instruction) {
  if (tail_)
    zigzag::expectWritten(core_.arena().link(*tail_, core_.dims().spin,
                                             DimVector::POS, instruction));
  else
    entry_ = instruction;
  tail_ = instruction;
}

CellRef RoutineAssembler::namedOp(const std::string_view name,
                                  const OpcodeKind kind,
                                  const std::span<const CellRef> inputs,
                                  const std::span<const CellRef> outputs) {
  const CellRef made = instructions_.emplace_back(vm_.mintOpcode(kind, name));
  for (const CellRef input : inputs) core_.bindInput(made, input);
  for (const CellRef output : outputs) core_.bindOutput(made, output);
  chain(made);
  return made;
}

CellRef RoutineAssembler::op(const OpcodeKind kind,
                             const std::span<const CellRef> inputs,
                             const std::span<const CellRef> outputs) {
  return namedOp(name_, kind, inputs, outputs);
}

RoutineAssembler::Label RoutineAssembler::label() {
  return {.op = emit(OpcodeKind::Nop, {}, {})};
}

RoutineAssembler &RoutineAssembler::placeLabel(const Label label) {
  chain(label.op);
  return *this;
}

RoutineAssembler &RoutineAssembler::jump(const Label target) {
  op(OpcodeKind::Jump, {target.op});
  return *this;
}

RoutineAssembler &RoutineAssembler::branchUnless(const CellRef condition,
                                                 const Label target) {
  op(OpcodeKind::BranchFalseCell, {condition, target.op});
  return *this;
}

RoutineAssembler &RoutineAssembler::copyRef(const CellRef from,
                                            const CellRef to) {
  op(OpcodeKind::CopyCellRefs, {from}, {to});
  return *this;
}

CellRef RoutineAssembler::structuralNil(const CellRef cell,
                                        const DimRef roleDim) {
  // Ask the runtime's structural predicate: the nil dimension may differ
  // after a module or arena crossing, so a local link test is not enough.
  // The operand has to arrive as a reference to the cell. A text cell read
  // directly as a host-op input would render as its content, and a structural
  // nil's content is the string "[]", which the predicate must not accept.
  static_cast<void>(roleDim);
  const CellRef refer = local();
  op(OpcodeKind::MakeReference, {cell}, {refer});
  const CellRef marked = local();
  const CellRef in[1]  = {refer};
  const CellRef out[1] = {marked};
  namedOp("#IS_EMPTY_LIST", OpcodeKind::Nop, in, out);
  return marked;
}

CellRef RoutineAssembler::present(const CellRef slot) {
  // SameCell finds no cell equal to an absent one, itself included.
  const CellRef held = local();
  op(OpcodeKind::SameCell, {slot, slot}, {held});
  return held;
}

RoutineAssembler &RoutineAssembler::require(const CellRef condition,
                                            const std::string_view message) {
  op(OpcodeKind::Assert,
     {condition, constant(name_ + ": " + std::string{message})});
  return *this;
}

RoutineAssembler &RoutineAssembler::forEachFrom(const CellRef first,
                                                const CellRef dimension,
                                                const CellRef direction,
                                                const Body body) {
  const CellRef item     = local();
  const CellRef iterator = local();
  const CellRef held     = local();
  const Label again      = label();
  const Label done       = label();
  branchUnless(present(first), done);
  copyRef(first, item);
  op(OpcodeKind::RankBegin, {first, dimension, direction}, {iterator});
  placeLabel(again);
  body(item);
  op(OpcodeKind::IteratorNext, {iterator}, {item, held});
  branchUnless(held, done);
  jump(again);
  placeLabel(done);
  return *this;
}

RoutineAssembler &RoutineAssembler::forEachIn(const CellRef stream,
                                              const Body body,
                                              const bool reversed) {
  const CellRef item     = local();
  const CellRef iterator = local();
  const CellRef held     = local();
  const Label again      = label();
  const Label done       = label();
  op(reversed ? OpcodeKind::StreamReverseBegin : OpcodeKind::StreamBegin,
     {stream}, {iterator});
  placeLabel(again);
  op(OpcodeKind::IteratorNext, {iterator}, {item, held});
  branchUnless(held, done);
  body(item);
  jump(again);
  placeLabel(done);
  return *this;
}

CellRef RoutineAssembler::copyOf(const CellRef from) {
  const CellRef fresh = local();
  op(OpcodeKind::BoxScalar, {constant(std::string_view{})}, {fresh});
  op(OpcodeKind::Value, {fresh, zero_, minusOne_, from});
  return fresh;
}

CellRef RoutineAssembler::apply(const CellRef fn,
                                const std::span<const CellRef> arguments,
                                const bool single) {
  const CellRef answer = local();
  applyInto(answer, fn, arguments);
  return firstAnswer(answer, single);
}

void RoutineAssembler::applyInto(const CellRef answer, const CellRef fn,
                                 const std::span<const CellRef> arguments) {
  if (!emptyContext_) emptyContext_ = local();
  // Cleared at each call: the instruction before it may be in another branch.
  op(OpcodeKind::StreamClear, {}, {*emptyContext_});
  const CellRef call = emit(
      OpcodeKind::ApplyClosure,
      {fn, constant(static_cast<std::int64_t>(ClosureCallMode::Explicit)),
       *emptyContext_, constant(static_cast<std::int64_t>(arguments.size()))},
      {answer});
  for (const CellRef argument : arguments) {
    core_.bindInput(call, constant(std::string_view{}));
    core_.bindInput(call, argument);
  }
  chain(call);
}

CellRef RoutineAssembler::firstAnswer(const CellRef answer, const bool single) {
  // One reading for a cell and for a stream: the first cell, or none.
  const CellRef answers  = local();
  const CellRef iterator = local();
  const CellRef first    = local();
  const CellRef held     = local();
  op(OpcodeKind::StreamClear, {}, {answers});
  op(OpcodeKind::StreamAppend, {answer}, {answers});
  op(OpcodeKind::StreamBegin, {answers}, {iterator});
  op(OpcodeKind::IteratorNext, {iterator}, {first, held});
  if (single) {
    const CellRef further = local();
    const CellRef alone   = local();
    op(OpcodeKind::IteratorNext, {iterator}, {local(), further});
    op(OpcodeKind::Not, {further}, {alone});
    require(alone, "the function answers a list; one value is needed");
  }
  return first;
}

CellRef RoutineAssembler::firstOf(const CellRef fn) {
  // A function that fails backtracks here, and one with further answers
  // leaves them behind; the cut drops both ways back into it.
  const CellRef first = local();
  const CellRef depth = local();
  const Label done    = label();
  op(OpcodeKind::ClearCellRefs, {}, {first});
  op(OpcodeKind::ChoiceDepth, {}, {depth});
  op(OpcodeKind::Choice, {done.op});
  copyRef(apply(fn, {}), first);
  op(OpcodeKind::Cut, {depth});
  placeLabel(done);
  return first;
}

RoutineAssembler::Rank::Rank(RoutineAssembler &as, const CellRef dimension)
    : as_(as), dimension_(dimension), anchor_(as.local()), tail_(as.local()) {
  // The rank grows after a cell of its own, so appending needs no test for
  // the first cell; headInto() cuts it off again.
  as_.op(OpcodeKind::BoxScalar, {as_.constant(std::string_view{})}, {anchor_});
  as_.copyRef(anchor_, tail_);
}

RoutineAssembler::Rank &RoutineAssembler::Rank::append(const CellRef cell) {
  as_.op(OpcodeKind::Link, {tail_, dimension_, as_.one(), cell});
  as_.copyRef(cell, tail_);
  return *this;
}

RoutineAssembler::Rank &RoutineAssembler::Rank::headInto(const CellRef slot) {
  as_.op(OpcodeKind::Link, {anchor_, dimension_, as_.one()}, {slot});
  as_.op(OpcodeKind::Break, {anchor_, dimension_, as_.one()});
  return *this;
}

CellRef RoutineAssembler::finish() {
  op(OpcodeKind::ReturnFrame, {descriptor_});
  built(vm_.finalizeFrameDescriptor(descriptor_, {.entry         = entry_,
                                                  .locals        = locals_,
                                                  .argumentPorts = arguments_,
                                                  .resultPorts   = results_}),
        name_);
  if (required_ == arguments_.size()) return descriptor_;
  const std::size_t formals = arguments_.size() - captures_;
  ClosureDescriptorSpec spec{
      .frameDescriptor     = descriptor_,
      .captureStreamCount  = captures_,
      .minFormalCount      = required_,
      .maxFormalCount      = formals,
      .frameInputs         = {},
      .variadicFormalIndex = {},
      .formalNames         = {},
  };
  for (std::size_t i = 0; i < captures_; ++i)
    spec.frameInputs.push_back(
        {.source = ClosureInputSource::Capture, .index = i});
  for (std::size_t i = 0; i < formals; ++i)
    spec.frameInputs.push_back(
        {.source = ClosureInputSource::Applied, .index = i});
  if (rest_) {
    spec.frameInputs.back()  = {.source = ClosureInputSource::AppliedRest,
                                .index  = formals - 1};
    spec.variadicFormalIndex = formals - 1;
  }
  return built(vm_.makeClosureDescriptor(spec), name_);
}

} // namespace zigzag::vortex
