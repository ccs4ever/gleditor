#include "common/xanadu/vql/contract_executor.hpp"

#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <variant>

#include "common/xanadu/multi_store.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"
#include "common/xanadu/vql/contract_cells.hpp"
#include "common/xanadu/vql/contracts.hpp"
#include "common/xanadu/zigzag/arena_savepoint.hpp"
#include "common/xanadu/zigzag/cell_views.hpp"

namespace xanadu::vql {
namespace {

using zigzag::CellRef;
using zigzag::vortex::CellValue;
using zigzag::vortex::ContractContext;
using zigzag::vortex::ContractViolationKind;
using zigzag::vortex::ExecutionResult;

class VqlContractExecutor final : public zigzag::vortex::ContractExecutor {
public:
  [[nodiscard]] ExecutionResult
  execute(ContractContext &context) const override;
};

ExecutionResult VqlContractExecutor::execute(ContractContext &context) const {
  auto &core                          = context.core();
  const auto inputs                   = context.inputs();
  const auto slots                    = context.outputSlots();
  const bool required                 = context.required();
  const std::size_t subjectCountIndex = required ? 2 : 1;
  const std::size_t firstSubject      = subjectCountIndex + 1;
  if (!required) {
    if (slots.empty())
      throw TypeContractError("contract output slots are missing");
    std::unordered_set<CellRef> seen;
    for (const auto slot : slots) {
      if (!context.isScalarSlot(slot) || !seen.insert(slot).second) {
        throw TypeContractError(
            "contract output slots must be distinct scalar cells");
      }
    }
  } else if (!slots.empty()) {
    throw TypeContractError(
        "required contract opcodes cannot have output slots");
  }
  if (inputs.size() <= subjectCountIndex)
    throw TypeContractError("invalid contract operands");
  // The operand is the contract's own root cell: the compiler wrote the type
  // as cells, so nothing here parses VQL source.
  auto type        = readContractCells(core, inputs[0]);
  const auto names = ContractMatcher::contractCaptureNames(type);
  if (!required && slots.size() != names.size() + 1)
    throw TypeContractError("contract capture slots disagree");
  const auto subjectCountValue = context.inputValue(inputs[subjectCountIndex]);
  const auto *subjectCount     = std::get_if<std::int64_t>(&subjectCountValue);
  if (!subjectCount || *subjectCount < 0 ||
      static_cast<std::uint64_t>(*subjectCount) >
          std::numeric_limits<std::size_t>::max()) {
    throw TypeContractError(
        "contract subject count must be a nonnegative integer");
  }
  const auto subjectCountSize = static_cast<std::size_t>(*subjectCount);
  const auto defaultNames     = contractDefaultVariables(type);
  if (subjectCountSize > inputs.size() - firstSubject ||
      defaultNames.size() != inputs.size() - firstSubject - subjectCountSize) {
    throw TypeContractError(
        "contract subject and default slot counts disagree");
  }
  std::unordered_map<std::string, CellRef> defaultSlots;
  for (std::size_t i = 0; i < defaultNames.size(); ++i) {
    const auto slot = inputs[firstSubject + subjectCountSize + i];
    if (!core.arena().contains(slot) ||
        !defaultSlots.emplace(defaultNames[i], slot).second) {
      throw TypeContractError("contract default alias slots are invalid");
    }
  }
  // A VM with no coordinator matches over its own store only.
  std::optional<MultiStoreCoordinator> local;
  auto &coordinator = context.coordinator() ? context.coordinator()->get()
                                            : local.emplace(core);
  ContractMatcher matcher(core, coordinator);
  std::vector<CellRef> subjects;
  for (std::size_t i = firstSubject; i < firstSubject + subjectCountSize; ++i) {
    core.arena().consumeWork();
    context.forEachResultCell(inputs[i], [&](const CellRef cell) {
      core.arena().consumeWork();
      subjects.push_back(cell);
    });
  }
  if (!required) {
    if (auto prepared = context.prepareOutputs(); !prepared.success)
      return prepared;
  }
  ContractBindings captures;
  const auto defaultValue =
      [&](const ValueExpr &expression,
          std::optional<CellRef>) -> std::vector<CellRef> {
    if (const auto *literal = std::get_if<ScalarLiteral>(&expression.kind)) {
      const auto cell = core.arena().makeCell();
      std::visit(
          [&](const auto &value) {
            core.writeValue(cell, 0, std::nullopt, CellValue{value});
          },
          literal->value);
      return {cell};
    }
    const auto *name = std::get_if<std::string>(&expression.kind);
    if (!name)
      throw TypeContractError(
          "compiled default expression requires an unsupported VM thunk");
    const auto found = defaultSlots.find(*name);
    if (found == defaultSlots.end())
      throw TypeContractError(
          "compiled contract default has no captured alias slot");
    std::vector<CellRef> values;
    context.forEachResultCell(found->second, [&](const CellRef cell) {
      core.arena().consumeWork();
      if (!values.empty())
        throw TypeContractError(
            "contract default alias resolves to more than one cell");
      values.push_back(cell);
    });
    return values;
  };
  zigzag::ArenaSavepoint savepoint(core.arena());
  const bool matched = matcher.match(type, subjects, &captures, defaultValue);
  if (required) {
    savepoint.rollback();
    if (!matched) {
      return {.success           = false,
              .contractViolation = ContractViolationKind::Postcondition,
              .failingClause     = context.opcode(),
              .errorMessage      = core.arena().textOf(inputs[1]) +
                              "() returned a value outside its declared type"};
    }
    return {};
  }
  if (matched) {
    std::vector<CellValue> values;
    for (const auto &name : names) {
      const auto found = captures.find(name);
      const std::optional<zigzag::CellRef> cell =
          found != captures.end() && !found->second.empty()
              ? std::optional{found->second.front()}
              : std::nullopt;
      values.emplace_back(static_cast<std::int64_t>(zigzag::toWire(cell)));
    }
    context.writeCaptures(slots.subspan(1), values);
    context.emit(true);
    core.writeValue(slots.front(), 0, std::nullopt, CellValue{true});
    savepoint.commit();
    return {};
  }
  savepoint.rollback();
  context.emit(false);
  return {};
}

} // namespace

const zigzag::vortex::ContractExecutor &contractExecutor() {
  static const VqlContractExecutor executor;
  return executor;
}

std::vector<zigzag::vortex::abi::ProvidedService>
installContractExecutor(zigzag::vortex::VortexVM &vm) {
  vm.setContractExecutor(contractExecutor());
  return {{.service = std::string{kContractExecutorService},
           .version = kContractExecutorVersion}};
}

} // namespace xanadu::vql
