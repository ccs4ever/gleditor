/**
 * @file signed_call.cpp
 * @brief The frame of a call under a signature.
 */
#include "common/xanadu/vortex/signed_call.hpp"

#include <format>
#include <functional>
#include <stdexcept>
#include <string_view>
#include <utility>

#include "common/xanadu/vortex/module_builder.hpp"
#include "common/xanadu/vortex/module_descriptor.hpp"
#include "common/xanadu/vortex/routine_assembler.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"
#include "common/xanadu/zigzag/query_scalar.hpp"

namespace zigzag::vortex::abi {
namespace {

using Kind  = SignatureType::Kind;
using Label = RoutineAssembler::Label;

/// The functors every language shares for a list.
constexpr std::string_view kPair      = ".";
constexpr std::string_view kEmptyList = "[]";

/// One list term of the values of @p stream, in order.
CellRef listOf(RoutineAssembler &as, const CellRef stream) {
  const CellRef out = as.local();
  as.op(OpcodeKind::MakeTerm, {as.constant(kEmptyList)}, {out});
  as.forEachIn(
      stream,
      [&](const CellRef item) {
        const CellRef made = as.local();
        as.op(OpcodeKind::MakeTerm, {as.constant(kPair), item, out}, {made});
        as.copyRef(made, out);
      },
      /*reversed=*/true);
  return out;
}

struct AnswerForm {
  AnswerMode mode{AnswerMode::Each};
  bool cellForOne{false};
  /// The signature's one list holds every answer, each an element of it.
  bool collects{false};
};

struct SignedCall {
  CellRef descriptor;
  std::vector<CellRef> instructions;
};

class Assembler {
public:
  Assembler(VortexCore &core, VortexVM &vm, const SignedCallee &callee,
            const Signature &signature, const AnswerForm form)
      : core_(core), vm_(vm), callee_(callee), signature_(signature),
        mode_(form.mode), collects_(form.collects),
        cellAnswer_(form.cellForOne && signature.count == AnswerCount::One),
        as_(core, vm, callee.name) {}

  Result<SignedCall> assemble() {
    const auto &link = callee_.link;
    const auto count = signature_.parameters.size();
    // A predicate's last argument is its answer, unless the signature has them
    // all.
    const bool answers = link.predicate() && count + 1 == link.minFormals;
    if (!answers && (count < link.minFormals ||
                     (!link.variadic && count > link.maxFormals)))
      return refused(std::format("takes {} arguments; the signature has {}",
                                 link.minFormals, count));
    if (link.resultPorts != 1)
      return refused(std::format("answers {} results; a call takes one",
                                 link.resultPorts));
    for (std::size_t i = 0; i < count; ++i)
      if (link.image && signature_.parameters[i].several)
        return refused(std::format(
            "takes one value at a time as argument {}; pass a list ([T]) or "
            "one value",
            i + 1));
    if (link.form == CallForm::Frame) {
      auto frame = vm_.frameDescriptor(link.descriptor);
      if (!frame) return refused(frame.error().message);
      for (const auto &port : frame->argumentPorts)
        cellPorts_.push_back(port.kind == FramePortKind::Cell);
    }
    std::vector<CellRef> ports;
    ports.reserve(count);
    for (std::size_t i = 0; i < count; ++i) ports.push_back(as_.listArgument());
    out_   = cellAnswer_ ? as_.result() : as_.listResult();
    opens_ = link.predicate();
    for (std::size_t i = 0; i < count; ++i) ports[i] = gathered(i, ports[i]);
    // The answer's slot, past the arguments, is filled per combination.
    actuals_.resize(count + (answers ? 1 : 0));
    eachCombination(ports, 0);
    const CellRef descriptor = as_.finish();
    return SignedCall{.descriptor   = descriptor,
                      .instructions = as_.instructions()};
  }

private:
  [[nodiscard]] std::unexpected<Fault> refused(const std::string &why) const {
    return std::unexpected(
        fault(FaultKind::Unsupported, callee_.name + " " + why));
  }

  // -- values -----------------------------------------------------------------

  CellRef test(const OpcodeKind kind, const CellRef a, const CellRef b) {
    const CellRef out = as_.local();
    as_.op(kind, {a, b}, {out});
    return out;
  }
  CellRef negated(const CellRef of) {
    const CellRef out = as_.local();
    as_.op(OpcodeKind::Not, {of}, {out});
    return out;
  }
  CellRef isNumber(const CellRef cell) {
    const CellRef out = as_.local();
    as_.op(OpcodeKind::IsNumber, {cell}, {out});
    return out;
  }
  CellRef isOpen(const CellRef cell) {
    const CellRef out = as_.local();
    as_.op(OpcodeKind::IsVar, {cell}, {out});
    return out;
  }
  CellRef bound(const CellRef cell) {
    const CellRef out = as_.local();
    as_.op(OpcodeKind::Deref, {cell}, {out});
    return out;
  }
  /// The first field of the term @p cell, absent for any other value.
  CellRef fieldsOf(const CellRef cell) { return next(cell, core_.dims().grab); }
  CellRef next(const CellRef cell, const CellRef dimension) {
    const CellRef out = as_.local();
    as_.op(OpcodeKind::Link, {cell, dimension, as_.one()}, {out});
    return out;
  }
  /// Goes to @p otherwise unless @p cell is a list: structural nil, or a pair,
  /// which has two fields.
  void requireList(const CellRef cell, const Label otherwise) {
    const Label pair   = as_.label();
    const Label known  = as_.label();
    const CellRef some = as_.present(fieldsOf(cell));
    as_.branchUnless(negated(some), pair);
    as_.branchUnless(as_.structuralNil(cell, core_.dims().role), otherwise);
    as_.jump(known).placeLabel(pair);
    as_.branchUnless(test(OpcodeKind::Eq, cell, as_.constant(kPair)),
                     otherwise);
    const CellRef tail = next(fieldsOf(cell), core_.dims().step);
    as_.branchUnless(as_.present(tail), otherwise);
    as_.branchUnless(negated(as_.present(next(tail, core_.dims().step))),
                     otherwise);
    as_.placeLabel(known);
  }

  /// Runs @p body for each element of the list term @p list; what is no list,
  /// or ends in no list, goes to @p otherwise.
  void forEachElement(const CellRef list, const Label otherwise,
                      const std::function<void(CellRef)> &body) {
    const CellRef at  = as_.local();
    const Label again = as_.label();
    const Label done  = as_.label();
    as_.copyRef(list, at).placeLabel(again);
    const CellRef cell = bound(at);
    requireList(cell, otherwise);
    const CellRef first = fieldsOf(cell);
    as_.branchUnless(as_.present(first), done);
    body(bound(first));
    as_.copyRef(next(first, core_.dims().step), at);
    as_.jump(again).placeLabel(done);
  }

  /// @p value as a value of @p type; one of another type goes to @p otherwise.
  CellRef admitted(const CellRef value, const SignatureType &type,
                   const Label otherwise) {
    if (type.kind == Kind::Any) return value;
    const CellRef cell = bound(value);
    if (opens_) {
      // An argument a call of a predicate leaves open has no type yet.
      const CellRef out = as_.local();
      const Label given = as_.label();
      const Label done  = as_.label();
      as_.branchUnless(isOpen(cell), given);
      as_.copyRef(cell, out).jump(done).placeLabel(given);
      as_.copyRef(typed(cell, type, otherwise), out).placeLabel(done);
      return out;
    }
    return typed(cell, type, otherwise);
  }
  /// admitted() of the bound @p cell.
  CellRef typed(const CellRef cell, const SignatureType &type,
                const Label otherwise) {
    switch (type.kind) {
    case Kind::Any:
      return cell;
    case Kind::Int:
    case Kind::Float: {
      as_.branchUnless(isNumber(cell), otherwise);
      // Eq tells a float from the integer it equals.
      const CellRef asFloat = as_.local();
      as_.op(OpcodeKind::Add, {cell, as_.constant(0.0)}, {asFloat});
      as_.branchUnless(
          test(type.kind == Kind::Int ? OpcodeKind::Neq : OpcodeKind::Eq, cell,
               asFloat),
          otherwise);
      return cell;
    }
    case Kind::Bool: {
      // Vprolog writes truth as an atom.
      const CellRef out = as_.local();
      const Label done  = as_.label();
      as_.branchUnless(negated(isOpen(cell)), otherwise);
      as_.branchUnless(negated(as_.present(fieldsOf(cell))), otherwise);
      for (const bool truth : {true, false})
        for (const CellRef spelled :
             {as_.truth(truth),
              as_.constant(truth ? std::string_view{"true"}
                                 : std::string_view{"false"})}) {
          const Label other = as_.label();
          as_.branchUnless(test(OpcodeKind::Eq, cell, spelled), other);
          as_.op(OpcodeKind::BoxScalar, {as_.truth(truth)}, {out});
          as_.jump(done).placeLabel(other);
        }
      as_.jump(otherwise).placeLabel(done);
      return out;
    }
    case Kind::Str:
      requireText(cell, otherwise);
      as_.branchUnless(negated(as_.present(fieldsOf(cell))), otherwise);
      return cell;
    case Kind::Named:
      requireText(cell, otherwise);
      return cell;
    case Kind::Function:
      as_.branchUnless(test(OpcodeKind::Eq, cell,
                            as_.constant(zigzag::runtimeObjectProbeText)),
                       otherwise);
      return cell;
    case Kind::List:
      forEachElement(cell, otherwise, [&](const CellRef element) {
        std::ignore = admitted(element, type.parts.front(), otherwise);
      });
      return cell;
    case Kind::Tuple: {
      as_.branchUnless(
          test(OpcodeKind::Eq, cell, as_.constant(kTupleTermFunctor)),
          otherwise);
      CellRef field = fieldsOf(cell);
      for (const auto &part : type.parts) {
        as_.branchUnless(as_.present(field), otherwise);
        std::ignore = admitted(field, part, otherwise);
        field       = next(field, core_.dims().step);
      }
      as_.branchUnless(negated(as_.present(field)), otherwise);
      return cell;
    }
    }
    return cell;
  }
  /// Goes to @p otherwise unless @p cell holds text: a text, or a term's name.
  void requireText(const CellRef cell, const Label otherwise) {
    as_.branchUnless(negated(isNumber(cell)), otherwise);
    as_.branchUnless(negated(isOpen(cell)), otherwise);
    for (const bool truth : {true, false})
      as_.branchUnless(negated(test(OpcodeKind::Eq, cell, as_.truth(truth))),
                       otherwise);
  }

  /// admitted(), stopping the run with @p what when it is not.
  CellRef checked(const CellRef value, const SignatureType &type,
                  const std::string &what) {
    if (type.kind == Kind::Any) return value;
    const Label wrong = as_.label();
    const Label good  = as_.label();
    const CellRef out = admitted(value, type, wrong);
    as_.jump(good).placeLabel(wrong);
    as_.require(as_.falsity(),
                std::format("{} is not {}", what, typeText(type)));
    as_.placeLabel(good);
    return out;
  }

  CellRef listOf(const CellRef stream) {
    return vortex::abi::listOf(as_, stream);
  }
  /// A stream of @p value alone.
  CellRef streamOf(const CellRef value) {
    const CellRef out = as_.local();
    as_.op(OpcodeKind::StreamClear, {}, {out});
    as_.append(out, value);
    return out;
  }

  /// A register naming the one value of @p stream when it has exactly one and
  /// that is a list, else absent.
  CellRef soleList(const CellRef stream) {
    const CellRef iterator = as_.local();
    const CellRef first    = as_.local();
    const CellRef held     = as_.local();
    const CellRef further  = as_.local();
    const CellRef out      = as_.local();
    const Label no         = as_.label();
    as_.op(OpcodeKind::ClearCellRefs, {}, {out});
    as_.op(OpcodeKind::StreamBegin, {stream}, {iterator});
    as_.op(OpcodeKind::IteratorNext, {iterator}, {first, held});
    as_.branchUnless(held, no);
    as_.op(OpcodeKind::IteratorNext, {iterator}, {as_.local(), further});
    as_.branchUnless(negated(further), no);
    const CellRef cell = bound(first);
    requireList(cell, no);
    as_.copyRef(cell, out).placeLabel(no);
    return out;
  }

  // -- arguments --------------------------------------------------------------

  /// Argument @p index as its parameter takes it: a list of its values as one
  /// value, the values of a list, each as the parameter's type has it, or
  /// @p port as it is.
  CellRef gathered(const std::size_t index, const CellRef port) {
    const auto &parameter = signature_.parameters[index];
    const bool list       = parameter.type.kind == Kind::List;
    const CellRef out     = as_.local();
    const auto take       = [&](const CellRef item) {
      as_.append(out, checked(item, parameter.type,
                                    std::format("argument {}", index + 1)));
    };
    if (list && !parameter.several) {
      const Label many = as_.label();
      const Label done = as_.label();
      as_.op(OpcodeKind::StreamClear, {}, {out});
      const CellRef sole = soleList(port);
      as_.branchUnless(as_.present(sole), many);
      as_.append(out, sole).jump(done).placeLabel(many);
      as_.append(out, listOf(port)).placeLabel(done);
      return out;
    }
    if (parameter.several) {
      const Label many = as_.label();
      const Label done = as_.label();
      as_.op(OpcodeKind::StreamClear, {}, {out});
      const CellRef sole = soleList(port);
      as_.branchUnless(as_.present(sole), many);
      if (list) {
        // One list is one value of the parameter, or a list of its values.
        const Label values = as_.label();
        as_.append(out, admitted(sole, parameter.type, values));
        as_.jump(done).placeLabel(values);
      }
      const Label broken = as_.label();
      forEachElement(sole, broken, take);
      as_.jump(done).placeLabel(broken);
      as_.require(as_.falsity(),
                  std::format("argument {} is a list with no end", index + 1));
      as_.placeLabel(many);
      as_.forEachIn(port, take);
      as_.placeLabel(done);
      return out;
    }
    return port;
  }

  /// Calls the export for each combination of the values of the arguments that
  /// take one, the last argument's varying fastest.
  void eachCombination(const std::vector<CellRef> &ports,
                       const std::size_t index) {
    if (index == ports.size()) {
      if (actuals_.size() > ports.size()) {
        const CellRef open = as_.local();
        const CellRef one  = as_.local();
        as_.op(OpcodeKind::MakeVar, {}, {open});
        as_.op(OpcodeKind::StreamClear, {}, {one});
        as_.append(one, open);
        actuals_.back() = one;
      }
      call();
      return;
    }
    const auto &parameter = signature_.parameters[index];
    if (parameter.several) {
      actuals_[index] = ports[index];
      eachCombination(ports, index + 1);
      return;
    }
    const auto pass = [&](const CellRef item) {
      const CellRef value =
          checked(item, parameter.type, std::format("argument {}", index + 1));
      if (index < cellPorts_.size() && cellPorts_[index]) {
        actuals_[index] = value;
      } else {
        const CellRef one = as_.local();
        as_.op(OpcodeKind::StreamClear, {}, {one});
        as_.append(one, value);
        actuals_[index] = one;
      }
      eachCombination(ports, index + 1);
    };
    if (mode_ != AnswerMode::Each) {
      as_.forEachIn(ports[index], pass);
      return;
    }
    // Each value is a way on: the next is taken when the caller backtracks
    // past every answer for this one. The last leaves nothing behind.
    const CellRef iterator = as_.local();
    const CellRef item     = as_.local();
    const CellRef held     = as_.local();
    const CellRef after    = as_.local();
    const CellRef more     = as_.local();
    const Label some       = as_.label();
    const Label onward     = as_.label();
    const Label last       = as_.label();
    as_.op(OpcodeKind::StreamBegin, {ports[index]}, {iterator});
    as_.op(OpcodeKind::IteratorNext, {iterator}, {item, held});
    as_.branchUnless(negated(held), some);
    as_.op(OpcodeKind::Fail, {});
    as_.placeLabel(onward);
    as_.copyRef(after, item);
    as_.placeLabel(some);
    as_.op(OpcodeKind::IteratorNext, {iterator}, {after, more});
    as_.branchUnless(more, last);
    as_.op(OpcodeKind::Choice, {onward.op});
    as_.placeLabel(last);
    pass(item);
  }

  // -- the call ---------------------------------------------------------------

  /// Whether the export answers a list an element at a time, as a VLACE
  /// function does: the answers are then the elements of the one list.
  [[nodiscard]] bool splitsList() const {
    return callee_.exported && !callee_.link.image &&
           callee_.exported->count != AnswerCount::Any &&
           callee_.exported->answer.kind == Kind::List;
  }
  /// The type of one answer.
  [[nodiscard]] const SignatureType &oneAnswer() const {
    return collects_ ? signature_.answer.parts.front() : signature_.answer;
  }
  /// Whether the one list that the export splits is one of the several answers
  /// the call takes, rather than all of them.
  [[nodiscard]] bool listIsOneAnswer() const {
    return splitsList() && oneAnswer().kind == Kind::List &&
           !signatureConflict({.answer = callee_.exported->answer},
                              {.answer = oneAnswer()});
  }
  /// Whether the call takes every answer as one list.
  [[nodiscard]] bool wantsWholeList() const {
    return signature_.count != AnswerCount::Any &&
           (signature_.answer.kind == Kind::List ||
            (signature_.answer.kind == Kind::Any && splitsList()));
  }

  void call() {
    const auto &link  = callee_.link;
    const bool single = signature_.count != AnswerCount::Any;
    // An image's answers come one at a time, unless all are wanted: as a list,
    // or by a caller that takes them all. A predicate's list is one answer.
    const bool everyAnswer =
        wantsWholeList() && (collects_ || !link.predicate());
    const bool each =
        link.image && !everyAnswer &&
        (mode_ == AnswerMode::Each || (mode_ == AnswerMode::Keep && single));
    const bool first  = each && single;
    const CellRef got = as_.local();
    as_.op(OpcodeKind::StreamClear, {}, {got});
    const CellRef depth = as_.local();
    const Label none    = as_.label();
    if (first) {
      as_.op(OpcodeKind::ChoiceDepth, {}, {depth});
      as_.op(OpcodeKind::Choice, {none.op});
    }
    emitCall(each, got);
    if (first) as_.op(OpcodeKind::Cut, {depth});
    as_.placeLabel(none);
    answer(got);
  }

  void emitCall(const bool each, const CellRef got) {
    const auto &link  = callee_.link;
    const bool linked = callee_.holder.has_value();
    const auto linkedOp =
        each ? OpcodeKind::LinkedCallEach : OpcodeKind::LinkedCall;
    const CellRef result = as_.local();
    std::vector<CellRef> inputs;
    if (link.form == CallForm::Frame) {
      inputs.push_back(linked ? *callee_.holder : link.descriptor);
      inputs.insert(inputs.end(), actuals_.begin(), actuals_.end());
      if (!answersCell()) as_.op(OpcodeKind::StreamClear, {}, {result});
      as_.op(linked ? linkedOp : OpcodeKind::InvokeFrame, inputs,
             std::vector{result});
    } else {
      CellRef callee = linked ? *callee_.holder : as_.local();
      if (!linked)
        as_.op(OpcodeKind::CreateClosure, {link.descriptor}, {callee});
      inputs = {
          callee,
          as_.constant(static_cast<std::int64_t>(ClosureCallMode::Explicit)),
          as_.emptyList(),
          as_.constant(static_cast<std::int64_t>(actuals_.size()))};
      for (const CellRef actual : actuals_) {
        inputs.push_back(as_.constant(std::string_view{}));
        inputs.push_back(actual);
      }
      as_.op(linked ? linkedOp : OpcodeKind::ApplyClosure, inputs,
             std::vector{result});
    }
    // One reading of a cell and of a stream.
    as_.append(got, result);
  }
  [[nodiscard]] bool answersCell() const {
    const auto frame = vm_.frameDescriptor(callee_.link.descriptor);
    return frame && frame->resultPorts.front().kind == FramePortKind::Cell;
  }

  /// Gives @p value as the call's answer, or the next of them.
  void give(const CellRef value) {
    if (cellAnswer_)
      as_.copyRef(value, *out_);
    else
      as_.append(*out_, value);
  }

  /// Hands the answers in @p got on as the signature has them.
  void answer(const CellRef got) {
    const std::string what = "its answer";
    if (wantsWholeList()) {
      CellRef list;
      const auto element = oneAnswer().kind;
      if (splitsList()) {
        list = listOf(got);
        if (collects_ && listIsOneAnswer()) list = listOf(streamOf(list));
      } else if (collects_ && (element == Kind::List || element == Kind::Any)) {
        // One answer that is a list is still one of them.
        list = listOf(got);
      } else {
        list               = as_.local();
        const Label many   = as_.label();
        const Label done   = as_.label();
        const CellRef sole = soleList(got);
        as_.branchUnless(as_.present(sole), many);
        as_.copyRef(sole, list).jump(done).placeLabel(many);
        as_.copyRef(listOf(got), list).placeLabel(done);
      }
      give(checked(list, signature_.answer, what));
      return;
    }
    if (signature_.count == AnswerCount::Any) {
      if (listIsOneAnswer()) {
        give(checked(listOf(got), signature_.answer, what));
        return;
      }
      as_.forEachIn(got, [&](const CellRef item) {
        give(checked(item, signature_.answer, what));
      });
      return;
    }
    const CellRef iterator = as_.local();
    const CellRef item     = as_.local();
    const CellRef held     = as_.local();
    const Label none       = as_.label();
    as_.op(OpcodeKind::StreamBegin, {got}, {iterator});
    as_.op(OpcodeKind::IteratorNext, {iterator}, {item, held});
    if (signature_.count == AnswerCount::One)
      as_.require(held, std::format("it answered nothing; the signature says "
                                    "{}, and {}? allows none",
                                    typeText(signature_.answer),
                                    typeText(signature_.answer)));
    else
      as_.branchUnless(held, none);
    give(checked(item, signature_.answer, what));
    as_.placeLabel(none);
  }

  VortexCore &core_;
  VortexVM &vm_;
  const SignedCallee &callee_;
  const Signature &signature_;
  AnswerMode mode_;
  bool collects_;
  bool cellAnswer_;
  RoutineAssembler as_;
  /// Which of a frame's argument ports takes a cell, not a stream.
  std::vector<bool> cellPorts_;
  std::vector<CellRef> actuals_;
  /// Whether a value under check may be an open variable.
  bool opens_{false};
  /// The answer cell, set once the call's frame is prepared.
  std::optional<CellRef> out_;
};

} // namespace

namespace {

/// The signature an import writes, once the export it names, called by
/// @p link, agrees to it.
Result<Signature> agreedSignature(const std::string_view text,
                                  std::optional<Signature> exported,
                                  const ResolvedLink &link) {
  auto signature = parseSignature(text);
  if (!signature)
    return std::unexpected(
        fault(FaultKind::Unsupported, std::move(signature.error())));
  // A predicate declares its answer apart from its arguments; an import may
  // pass that one open among them.
  if (exported && link.predicate() &&
      signature->parameters.size() == exported->parameters.size() + 1)
    exported->parameters.emplace_back();
  if (exported)
    if (const auto conflict = signatureConflict(*exported, *signature))
      return std::unexpected(
          fault(FaultKind::Unsupported,
                std::format("the export's signature is \"{}\": {}",
                            signatureText(*exported), *conflict)));
  return *std::move(signature);
}

Result<SignedLink> assembleSigned(VortexCore &core, VortexVM &vm,
                                  const SignedCallee &callee,
                                  Signature signature, const AnswerForm form) {
  try {
    auto made = Assembler{core, vm, callee, signature, form}.assemble();
    if (!made) return std::unexpected(std::move(made.error()));
    auto link        = callee.link;
    link.descriptor  = made->descriptor;
    link.form        = CallForm::Frame;
    link.minFormals  = signature.parameters.size();
    link.maxFormals  = signature.parameters.size();
    link.variadic    = false;
    link.resultPorts = 1;
    link.image       = false;
    link.lazyAnswers = false;
    // A predicate whose last argument is left to be the answer is called as a
    // function.
    if (callee.link.predicate() && link.minFormals < callee.link.minFormals)
      link.kind = SymbolKind::Routine;
    // An argument of a type is looked at here, so only one of any type goes on
    // unevaluated.
    link.lazyFormals.clear();
    for (std::size_t i = 0; i < signature.parameters.size(); ++i)
      link.lazyFormals.push_back(!signature.parameters[i].several &&
                                 signature.parameters[i].type.kind ==
                                     Kind::Any &&
                                 callee.link.takesLazy(i));
    return SignedLink{.link         = link,
                      .signature    = std::move(signature),
                      .instructions = std::move(made->instructions)};
  } catch (const std::logic_error &error) {
    // The assembler's own refusal of a frame past the VM's limits.
    return std::unexpected(fault(FaultKind::Budget, error.what()));
  }
}

} // namespace

Result<ListFrame> listFrame(VortexCore &core, VortexVM &vm) {
  try {
    RoutineAssembler as(core, vm, "every answer as a list");
    const CellRef values = as.listArgument();
    const CellRef out    = as.result();
    as.copyRef(listOf(as, values), out);
    const CellRef descriptor = as.finish();
    return ListFrame{.descriptor   = descriptor,
                     .instructions = as.instructions()};
  } catch (const std::logic_error &error) {
    // The assembler's own refusal of a frame past the VM's limits.
    return std::unexpected(fault(FaultKind::Budget, error.what()));
  }
}

Result<SignedLink> signLink(VortexCore &core, VortexVM &vm,
                            const SignedCallee &callee,
                            const std::string_view signature) {
  auto agreed = agreedSignature(signature, callee.exported, callee.link);
  if (!agreed) return std::unexpected(std::move(agreed.error()));
  return assembleSigned(core, vm, callee, *std::move(agreed), {});
}

Result<ImportTarget> findSignedTarget(const VortexVM &vm,
                                      const std::string &path,
                                      const std::string &name,
                                      const Signature &signature,
                                      const std::string &caller) {
  // A view answers its cells one by one, or the one list they make. A call
  // that takes one answer, a list or of any type, takes the list: its first
  // cell, or none for an empty list, would answer another value. A call that
  // takes every answer takes the cells.
  if (signature.count != AnswerCount::Any &&
      (signature.answer.kind == Kind::List ||
       signature.answer.kind == Kind::Any)) {
    auto listed =
        findImportTarget(vm, path, ExportKey{viewListKey(name)}, caller);
    if (listed) return listed;
  }
  auto found = findImportTarget(vm, path, ExportKey{name}, caller);
  if (!found) return found;
  // Only its arguments pick a predicate among those of one name: all of them,
  // or all but its answer.
  const auto count  = signature.parameters.size();
  const auto &exact = found->forArguments(count);
  return exact.link.minFormals == count ? exact
                                        : found->forArguments(count + 1);
}

std::optional<Signature> declaredSignature(const ImportTarget &target) {
  return target.link.predicate() && target.overloads.empty() ? target.signature
                                                             : std::nullopt;
}

Result<BoundImport> bindImport(VortexCore &core, VortexVM &vm,
                               const CalleeRequest &request) {
  const auto &imported = request.imported;
  auto text            = imported.signature;
  if (text.empty())
    if (const auto named = findImportTarget(
            vm, request.path, ExportKey{imported.name}, request.caller))
      if (const auto declared = declaredSignature(*named))
        text = signatureText(*declared);
  const auto written = parseSignature(text);
  auto found         = !text.empty() && written
                           ? findSignedTarget(vm, request.path, imported.name, *written,
                                              request.caller)
                           : findImportTarget(vm, request.path,
                                              ExportKey{imported.name}, request.caller);
  if (!found) return std::unexpected(std::move(found.error()));
  auto target = *std::move(found);
  if (text.empty())
    return BoundImport{.target       = std::move(target),
                       .instructions = {},
                       .holder       = std::nullopt,
                       .id           = {},
                       .key          = {}};
  auto signature = agreedSignature(text, target.signature, target.link);
  if (!signature) return std::unexpected(std::move(signature.error()));
  AnswerForm form{.mode = request.mode, .cellForOne = request.cellForOne};
  if (request.listForSeveral && signature->count == AnswerCount::Any) {
    signature->answer = SignatureType{.kind  = Kind::List,
                                      .name  = {},
                                      .parts = {std::move(signature->answer)}};
    signature->count  = AnswerCount::One;
    form.collects     = true;
  }
  BoundImport out{.target       = {},
                  .instructions = {},
                  .holder       = std::nullopt,
                  .id           = target.id,
                  .key          = target.key};
  std::optional<CellRef> holder;
  if (request.building) {
    holder = out.holder = core.arena().makeCell();
  } else if (target.link.image) {
    auto site = plainImageLink(vm, target);
    if (!site) return std::unexpected(std::move(site.error()));
    holder = *site;
  } else if (auto ready = preparePlainCall(vm, target); !ready) {
    return std::unexpected(std::move(ready.error()));
  }
  auto made = assembleSigned(
      core, vm,
      {.link     = target.link,
       .holder   = holder,
       .exported = target.signature,
       .name     = std::format("{} from \"{}\"", imported.local, target.path)},
      *std::move(signature), form);
  if (!made) return std::unexpected(std::move(made.error()));
  target.link      = made->link;
  target.signature = std::move(made->signature);
  target.local     = true;
  target.overloads.clear();
  out.target       = std::move(target);
  out.instructions = std::move(made->instructions);
  return out;
}

PayloadBlock signaturePayload(VortexCore &core, const Signature &signature) {
  return {.namespaceId = std::string{kSignaturePayload},
          .version     = kSignaturePayloadVersion,
          .required    = false,
          .root        = core.arena().makeCell(signatureText(signature)),
          .opaque      = std::nullopt};
}

} // namespace zigzag::vortex::abi
