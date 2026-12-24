/**
 * @file driver.hpp
 * @brief The vlace driver: parse -> type-check -> VM compilation gate.
 */
#ifndef COMMON_XANADU_VLACE_DRIVER_HPP
#define COMMON_XANADU_VLACE_DRIVER_HPP

#include <expected>
#include <iosfwd>
#include <string>
#include <string_view>

#include "common/xanadu/limits.hpp"
#include "common/xanadu/vlace/ast.hpp"

namespace zigzag::vortex {
struct WorkerContext;
}

namespace xanadu::vlace {

struct DriverError {
  CompileError code{CompileError::UnexpectedToken};
  std::string detail;
  SourceLocation loc{};
  std::string phase; ///< "parse" | "type" | "eval"
};

struct DriverResult {
  std::string type;  ///< inferred type of the result (empty if no result expr)
  std::string value; ///< rendered value
};

class Driver {
public:
  Driver() = default;

  /// Enable/disable the normative type-check pass. Chainable (AGENTS.md).
  Driver *withTypeChecking(bool on) noexcept {
    typeCheck_ = on;
    return this;
  }

  /// The limits the VM of every later run is given (card L1 of
  /// design/projects/limits-as-settings.md). Chainable.
  Driver *withLimits(const EngineLimits &limits) {
    limits_ = limits;
    return this;
  }

  /// Runs every later program on @p worker, whose core holds the modules the
  /// program may import (module_host.hpp), instead of on an arena of the run's
  /// own. The caller keeps it and gives its VM its limits. Null undoes it.
  /// Chainable.
  Driver *onWorker(zigzag::vortex::WorkerContext *worker) noexcept {
    worker_ = worker;
    return this;
  }

  /// The limits a run is actually under: the configured ones, with the frame
  /// depth raised to the least a lazy recursion needs (a run has at least
  /// `evaluationNestingBudget` frames). For naming the row in a refusal.
  [[nodiscard]] EngineLimits limitsInForce() const;

  /// Parse and type-check without evaluating: the program's type, or the error.
  /// Empty when type checking is off. The runner asks this first so an IO
  /// program is performed, never rendered as a description (rendering forces
  /// every operand, which performs no effect but can fault before one).
  [[nodiscard]] std::expected<std::string, DriverError>
  typeOf(std::string_view source);

  /// Parse and optionally type-check; execution refuses pending VM lowering.
  [[nodiscard]] std::expected<DriverResult, DriverError>
  run(std::string_view source);

  /// Parse and optionally type-check; IO execution refuses pending VM lowering.
  [[nodiscard]] std::expected<DriverResult, DriverError>
  runIO(std::string_view source, std::istream &in, std::ostream &out);

  /// Render a DriverError as "vlace: line:col: Code: detail" (§8.3).
  [[nodiscard]] static std::string formatError(const DriverError &e);

private:
  /// The type of @p prog, its imports typed by the modules they name; empty
  /// when type checking is off.
  [[nodiscard]] std::expected<std::string, DriverError>
  check(const Program &prog) const;

  bool typeCheck_{true};
  EngineLimits limits_{};
  zigzag::vortex::WorkerContext *worker_{nullptr};
};

} // namespace xanadu::vlace

#endif // COMMON_XANADU_VLACE_DRIVER_HPP
