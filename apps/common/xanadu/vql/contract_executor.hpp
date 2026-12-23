/**
 * @file contract_executor.hpp
 * @brief VQL's contract executor: what MatchContract and RequireContract mean
 *        for a contract cell tree the VQL compiler wrote
 *        (vortex-module-abi.md §7.9).
 *
 * The VM names no VQL type; it runs these opcodes through the executor a VQL
 * site installs. The VQLCompiler and QueryExecutor constructors install it
 * on the VM they are given. A composition root that runs VQL on a VM no
 * compiler touched (a sealed artifact, a worker context, a resumed image)
 * passes installContractExecutor, which has the VmSetup signature, to the
 * runtime that creates the VM.
 */
#ifndef COMMON_XANADU_VQL_CONTRACT_EXECUTOR_HPP
#define COMMON_XANADU_VQL_CONTRACT_EXECUTOR_HPP

#include <cstdint>
#include <string_view>
#include <vector>

#include "common/xanadu/vortex/contract_executor.hpp"
#include "common/xanadu/vortex/module_builder.hpp"

namespace xanadu::vql {

/// The service id a module that contains contract opcodes requires.
inline constexpr std::string_view kContractExecutorService =
    "vql.contract-executor";
inline constexpr std::uint32_t kContractExecutorVersion = 1;

/// The one VQL executor; stateless, so every VM shares it.
[[nodiscard]] const zigzag::vortex::ContractExecutor &contractExecutor();

/// Install the VQL executor on @p vm and report it as the service it is.
std::vector<zigzag::vortex::abi::ProvidedService>
installContractExecutor(zigzag::vortex::VortexVM &vm);

} // namespace xanadu::vql

#endif // COMMON_XANADU_VQL_CONTRACT_EXECUTOR_HPP
