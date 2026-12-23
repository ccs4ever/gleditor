#include "common/xanadu/vortex/vortex_vm.hpp"

#include <string>

#include "common/xanadu/vortex/contract_executor.hpp"
#include "common/xanadu/vortex/opcode_table.hpp"

namespace zigzag::vortex {

VortexVM *
VortexVM::setContractCoordinator(xanadu::MultiStoreCoordinator &coordinator) {
  contractCoordinator_ = &coordinator;
  return this;
}

VortexVM *VortexVM::setContractCoordinator(ContractCoordinator coordinator) {
  contractCoordinator_ = coordinator ? &coordinator->get() : nullptr;
  return this;
}

VortexVM::ContractCoordinator VortexVM::contractCoordinator() const noexcept {
  if (!contractCoordinator_) return std::nullopt;
  return std::ref(*contractCoordinator_);
}

VortexVM *VortexVM::setContractExecutor(const ContractExecutor &executor) {
  contractExecutor_ = &executor;
  return this;
}

VortexCore &ContractContext::core() const noexcept { return vm_.core_; }

std::optional<std::reference_wrapper<xanadu::MultiStoreCoordinator>>
ContractContext::coordinator() const noexcept {
  return vm_.contractCoordinator();
}

bool ContractContext::isScalarSlot(const CellRef slot) const {
  return vm_.core_.arena().contains(slot) && !vm_.streamSlots_.contains(slot) &&
         !vm_.iteratorSlots_.contains(slot);
}

CellValue ContractContext::inputValue(const CellRef input) const {
  return vm_.inputValue(input);
}

void ContractContext::forEachResultCell(
    const CellRef slot,
    gleditor::cpp26::function_ref<void(CellRef)> visitor) const {
  vm_.forEachResultCell(slot, visitor);
}

ExecutionResult ContractContext::prepareOutputs() {
  outputsPrepared_ = true;
  return vm_.prepareTypeContract(kind_, opcode_);
}

void ContractContext::writeCaptures(std::span<const CellRef> slots,
                                    const std::vector<CellValue> &values) {
  vm_.writeCellReferences(slots, values);
}

ContractContext &ContractContext::emit(CellValue value) {
  outputs_.push_back(std::move(value));
  return *this;
}

ExecutionResult VortexVM::executeTypeContract(OpcodeKind kind, CellRef opcode,
                                              std::vector<CellValue> &outputs) {
  if (!contractExecutor_) {
    // Never read as "no contract": the program asked for one to be checked.
    return {.success       = false,
            .failingClause = opcode,
            .errorMessage  = std::string{opcodeInfo(kind).name} +
                            ": no contract executor is installed on this VM",
            .fault = FaultKind::MissingService};
  }
  const auto outputStart = outputs.size();
  ContractContext context(*this, kind, opcode, inputsOf(opcode),
                          outputsOf(opcode), outputs);
  try {
    return contractExecutor_->execute(context);
  } catch (const std::exception &error) {
    outputs.resize(outputStart);
    if (context.outputsPrepared_ && kind == OpcodeKind::MatchContract &&
        context.slots_.size() > 1) {
      for (const auto slot : std::span(context.slots_).subspan(1)) {
        if (const auto found = cellReferences_.find(slot);
            found != cellReferences_.end())
          found->second.reset();
      }
    }
    return {.success       = false,
            .failingClause = opcode,
            .errorMessage  = error.what(),
            .fault         = faultOf(error),
            .limitKey         = zigzag::limitKeyOf(error)};
  }
}

} // namespace zigzag::vortex
