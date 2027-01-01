/**
 * @file function_value.cpp
 * @brief The closures one language hands another as functions.
 */
#include "common/xanadu/vortex/function_value.hpp"

#include <format>
#include <functional>
#include <stdexcept>
#include <utility>

namespace zigzag::vortex::abi {
namespace {

/// The closure descriptor over @p frame, whose ports are @p captures streams
/// and then a stream for each of @p arity arguments.
Result<CellRef> closureOver(VortexVM &vm, const CellRef frame,
                            const std::size_t captures,
                            const std::size_t arity) {
  std::vector<ClosureFrameInput> inputs;
  for (std::size_t i = 0; i < captures; ++i)
    inputs.push_back({.source = ClosureInputSource::Capture, .index = i});
  for (std::size_t i = 0; i < arity; ++i)
    inputs.push_back({.source = ClosureInputSource::Applied, .index = i});
  auto made = vm.makeClosureDescriptor(
      ClosureDescriptorSpec{.frameDescriptor     = frame,
                            .captureStreamCount  = captures,
                            .minFormalCount      = arity,
                            .maxFormalCount      = arity,
                            .frameInputs         = std::move(inputs),
                            .variadicFormalIndex = {},
                            .formalNames         = {}});
  if (!made)
    return std::unexpected(
        fault(FaultKind::Budget, std::move(made.error().message)));
  return *made;
}

/// The signature of a function whose type is @p type.
Signature signatureOf(const SignatureType &type) {
  Signature out{
      .parameters = {}, .answer = type.parts.back(), .count = type.count};
  for (std::size_t i = 0; i + 1 < type.parts.size(); ++i)
    out.parameters.push_back({.type = type.parts[i], .several = false});
  return out;
}

/// Runs @p body with one value of each of @p ports in turn, the last port's
/// varying fastest.
void eachCombination(RoutineAssembler &as, const std::span<const CellRef> ports,
                     std::vector<CellRef> &chosen,
                     const std::function<void()> &body) {
  if (chosen.size() == ports.size()) {
    body();
    return;
  }
  as.forEachIn(ports[chosen.size()], [&](const CellRef item) {
    chosen.push_back(item);
    eachCombination(as, ports, chosen, body);
    chosen.pop_back();
  });
}

} // namespace

SignatureType functionType(const Signature &signature) {
  SignatureType out{.kind  = SignatureType::Kind::Function,
                    .name  = {},
                    .parts = {},
                    .count = signature.count};
  for (const auto &parameter : signature.parameters)
    out.parts.push_back(parameter.several ? SignatureType{} : parameter.type);
  out.parts.push_back(signature.answer);
  return out;
}

Result<FunctionForm> importedFunction(VortexCore &core, VortexVM &vm,
                                      CalleeRequest request,
                                      const SignatureType *expected) {
  auto &written = request.imported.signature;
  if (expected != nullptr && expected->kind != SignatureType::Kind::Function)
    expected = nullptr;
  if (written.empty() && expected != nullptr)
    written = signatureText(signatureOf(*expected));
  if (written.empty()) {
    auto found = findImportTarget(
        vm, request.path, ExportKey{request.imported.name}, request.caller);
    if (!found) return std::unexpected(std::move(found.error()));
    written = signatureText(found->signature.value_or(Signature{
        .parameters = std::vector<SignatureParameter>(found->link.minFormals),
        .answer     = {},
        .count      = AnswerCount::Any}));
  } else if (expected != nullptr) {
    const auto own = parseSignature(written);
    if (own)
      if (const auto conflict = signatureConflict(*own, signatureOf(*expected)))
        return std::unexpected(
            fault(FaultKind::Unsupported,
                  std::format("{} is passed where the call takes {}: {}",
                              request.imported.local, typeText(*expected),
                              *conflict)));
  }
  request.mode           = AnswerMode::Collect;
  request.cellForOne     = false;
  request.listForSeveral = false;
  auto bound             = bindImport(core, vm, request);
  if (!bound) return std::unexpected(std::move(bound.error()));
  const auto arity = bound->target.link.minFormals;
  auto made        = closureOver(vm, bound->target.link.descriptor, 0, arity);
  if (!made) return std::unexpected(std::move(made.error()));
  return FunctionForm{.descriptor   = *made,
                      .arity        = arity,
                      .instructions = std::move(bound->instructions),
                      .holder       = bound->holder,
                      .id           = bound->id,
                      .key          = bound->key};
}

Result<FunctionForm> solutionFunction(VortexCore &core, VortexVM &vm,
                                      const std::string_view name,
                                      const std::size_t captures,
                                      const std::size_t arity,
                                      const SolutionBody body) {
  try {
    RoutineAssembler as(core, vm, name);
    std::vector<CellRef> kept;
    std::vector<CellRef> ports;
    for (std::size_t i = 0; i < captures; ++i)
      kept.push_back(as.listArgument());
    for (std::size_t i = 0; i < arity; ++i) ports.push_back(as.listArgument());
    const CellRef out = as.listResult();
    std::vector<CellRef> captured;
    for (const CellRef port : kept) {
      const CellRef value = as.local();
      as.forEachIn(port, [&](const CellRef item) { as.copyRef(item, value); });
      captured.push_back(value);
    }
    std::vector<CellRef> chosen;
    eachCombination(as, ports, chosen, [&] {
      // What the body changes is undone when its last solution is read, so it
      // may be code that is waiting for this very call.
      const auto drained    = as.label();
      const CellRef answers = as.local();
      as.op(OpcodeKind::Collect,
            {drained.op, as.constant(kCollectTerms), as.zero()}, {answers});
      const CellRef answer = body(as, captured, chosen);
      as.op(OpcodeKind::Keep, {answer});
      as.op(OpcodeKind::Fail, {});
      as.placeLabel(drained);
      as.append(out, answers);
    });
    const CellRef frame = as.finish();
    auto made           = closureOver(vm, frame, captures, arity);
    if (!made) return std::unexpected(std::move(made.error()));
    return FunctionForm{.descriptor   = *made,
                        .arity        = arity,
                        .instructions = as.instructions(),
                        .holder       = std::nullopt,
                        .id           = {},
                        .key          = {}};
  } catch (const std::logic_error &error) {
    return std::unexpected(fault(FaultKind::Budget, error.what()));
  }
}

} // namespace zigzag::vortex::abi
