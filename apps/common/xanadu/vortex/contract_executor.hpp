/**
 * @file contract_executor.hpp
 * @brief The VM's one service seam: the executor that `MatchContract` (47)
 *        and `RequireContract` (48) run through (vortex-module-abi.md §7.9).
 *
 * The opcodes are generic contract-enforcement slots; what a contract means
 * belongs to the frontend that wrote its cell tree. The VM therefore names no
 * frontend type here. A frontend implements ContractExecutor and installs it
 * with VortexVM::setContractExecutor; a VM with none refuses a contract
 * opcode with FaultKind::MissingService, never by treating it as "no
 * contract".
 */
#pragma once

#include <functional>
#include <optional>
#include <span>
#include <vector>

#include <gleditor/cpp26.hpp>

#include "common/xanadu/vortex/opcode_kind.hpp"
#include "common/xanadu/vortex/vortex_core.hpp"

namespace xanadu {
class MultiStoreCoordinator;
}

namespace zigzag::vortex {

class VortexVM;

/// One contract step as the executor sees it: the instruction's operands and
/// exactly the VM operations the opcode's semantics need, so the VM is not
/// handed out whole.
class ContractContext {
public:
  ContractContext(const ContractContext &)            = delete;
  ContractContext &operator=(const ContractContext &) = delete;

  [[nodiscard]] OpcodeKind kind() const noexcept { return kind_; }
  [[nodiscard]] bool required() const noexcept {
    return kind_ == OpcodeKind::RequireContract;
  }
  [[nodiscard]] CellRef opcode() const noexcept { return opcode_; }
  [[nodiscard]] std::span<const CellRef> inputs() const noexcept {
    return inputs_;
  }
  [[nodiscard]] std::span<const CellRef> outputSlots() const noexcept {
    return slots_;
  }
  [[nodiscard]] VortexCore &core() const noexcept;
  /// The coordinator installed with VortexVM::setContractCoordinator.
  [[nodiscard]] std::optional<
      std::reference_wrapper<xanadu::MultiStoreCoordinator>>
  coordinator() const noexcept;

  /// An arena cell that is neither a stream nor an iterator register.
  [[nodiscard]] bool isScalarSlot(CellRef slot) const;
  [[nodiscard]] CellValue inputValue(CellRef input) const;
  void
  forEachResultCell(CellRef slot,
                    gleditor::cpp26::function_ref<void(CellRef)> visitor) const;

  /// MatchContract only: clears the answer slot to false and the capture
  /// slots to no reference before the match writes them. After it, a failure
  /// also forgets the capture mappings.
  [[nodiscard]] ExecutionResult prepareOutputs();
  /// Publish @p values (cell numbers) as the references of @p slots.
  void writeCaptures(std::span<const CellRef> slots,
                     const std::vector<CellValue> &values);
  /// Append one value to the instruction's outputs.
  ContractContext &emit(CellValue value);

private:
  friend class VortexVM;
  ContractContext(VortexVM &vm, OpcodeKind kind, CellRef opcode,
                  std::vector<CellRef> inputs, std::vector<CellRef> slots,
                  std::vector<CellValue> &outputs)
      : vm_(vm), kind_(kind), opcode_(opcode), inputs_(std::move(inputs)),
        slots_(std::move(slots)), outputs_(outputs) {}

  VortexVM &vm_;
  OpcodeKind kind_;
  CellRef opcode_;
  std::vector<CellRef> inputs_;
  std::vector<CellRef> slots_;
  std::vector<CellValue> &outputs_;
  bool outputsPrepared_{false};
};

/// What a contract opcode runs. An implementation may throw for a malformed
/// contract; the VM turns the exception into a typed failure (with the fault
/// faultOf finds) and discards the outputs the step appended. It must be
/// reentrant: one executor serves every VM it is installed on.
class ContractExecutor {
public:
  ContractExecutor()                                    = default;
  ContractExecutor(const ContractExecutor &)            = delete;
  ContractExecutor &operator=(const ContractExecutor &) = delete;
  virtual ~ContractExecutor()                           = default;

  [[nodiscard]] virtual ExecutionResult
  execute(ContractContext &context) const = 0;
};

} // namespace zigzag::vortex
