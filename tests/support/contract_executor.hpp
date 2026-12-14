/**
 * @file contract_executor.hpp
 * @brief The one place a test installs VQL's contract executor on a VM that
 *        no VQLCompiler or QueryExecutor touched (vortex-module-abi.md §7.9).
 *
 * A test that reloads an exported program into a fresh VortexVM, or hand
 * builds MatchContract / RequireContract instructions on a bare VM, runs
 * those opcodes through this executor, as a composition root would.
 */
#ifndef GLEDITOR_TESTS_SUPPORT_CONTRACT_EXECUTOR_HPP
#define GLEDITOR_TESTS_SUPPORT_CONTRACT_EXECUTOR_HPP

#include "common/xanadu/vortex/vortex_vm.hpp"
#include "common/xanadu/vql/contract_executor.hpp"

namespace test_support {

/// Install VQL's contract executor on @p vm and return it, so a test can
/// write `withContractExecutor(vm).run(...)`.
inline zigzag::vortex::VortexVM &
withContractExecutor(zigzag::vortex::VortexVM &vm) {
  (void)xanadu::vql::installContractExecutor(vm);
  return vm;
}

} // namespace test_support

#endif // GLEDITOR_TESTS_SUPPORT_CONTRACT_EXECUTOR_HPP
