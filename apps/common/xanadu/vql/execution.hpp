/**
 * @file execution.hpp
 * @brief Frontend-neutral compilation and VM execution of VQL.
 */
#ifndef COMMON_XANADU_VQL_EXECUTION_HPP
#define COMMON_XANADU_VQL_EXECUTION_HPP

#include <expected>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "common/xanadu/vortex/shape_limits.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"
#include "common/xanadu/vql/ast.hpp"
#include "common/xanadu/vql/contracts.hpp"
#include "common/xanadu/vql/query_error.hpp"
#include "common/xanadu/vql/run_limits.hpp"

namespace xanadu {
class MultiStoreCoordinator;
}

namespace xanadu::vql {

using zigzag::vortex::ShapeLimits;

class VQLEngine;

enum class QueryExecutionMode : std::uint8_t { Direct, Vortex };

/// The executor reports the same typed error as VQLEngine::tryExecute.
using QueryExecutionError = QueryError;

struct QueryExecutionOptions {
  QueryExecutionMode mode{QueryExecutionMode::Vortex};
  /// VM steps one query may take: the default of `vql.run.max_cycles`; a
  /// host replaces it with the row (`EngineLimits::apply`).
  std::size_t maxCycles{VqlRunLimits{}.maxCycles};
  /// Used when the executor has no session; a session's own limits win, so a
  /// host sets them in one place.
  ShapeLimits shape{};
};

/// Compiles VQL to instructions and runs them on the Vortex VM.
class QueryExecutor {
public:
  QueryExecutor(MultiStoreCoordinator &coordinator,
                zigzag::vortex::VortexVM &vm,
                QueryExecutionOptions options = {},
                ContractBindings bindings     = {});
  QueryExecutor(VQLEngine &session, zigzag::vortex::VortexVM &vm,
                QueryExecutionOptions options = {});

  [[nodiscard]] std::expected<std::vector<zigzag::CellRef>, QueryExecutionError>
  execute(std::string_view source,
          const std::vector<zigzag::CellRef> &contextCells = {});
  [[nodiscard]] std::expected<std::vector<zigzag::CellRef>, QueryExecutionError>
  execute(const QueryExpression &query,
          const std::vector<zigzag::CellRef> &contextCells = {});
  /// Why the last run left its program's cells in the arena, when it did: the
  /// result shape that could not be copied out exactly, by name. Empty when the
  /// program was released and the arena is as it was before the run.
  [[nodiscard]] const std::optional<std::string> &
  programRetainedBecause() const noexcept {
    return programRetained_;
  }

  [[nodiscard]] std::string_view disassembly() const noexcept {
    return disassembly_;
  }

private:
  [[nodiscard]] std::expected<std::vector<zigzag::CellRef>, QueryExecutionError>
  executeVortex(const QueryExpression &query,
                const std::vector<zigzag::CellRef> &contextCells);

  MultiStoreCoordinator &coordinator_;
  ContractBindings bindings_;
  std::optional<std::reference_wrapper<const ContractBindings>> bindingSource_;
  VQLEngine *session_{nullptr};
  zigzag::vortex::VortexVM &vm_;
  QueryExecutionOptions options_;
  std::string disassembly_;
  std::optional<std::string> programRetained_;
};

} // namespace xanadu::vql

#endif // COMMON_XANADU_VQL_EXECUTION_HPP
