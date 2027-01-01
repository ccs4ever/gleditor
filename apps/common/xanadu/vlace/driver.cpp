/**
 * @file driver.cpp
 * @brief Implementation of the vlace driver.
 */
#include "common/xanadu/vlace/driver.hpp"

#include <algorithm>
#include <format>
#include <istream>
#include <ostream>

#include "common/xanadu/vlace/compiler.hpp"
#include "common/xanadu/vlace/lower_cards.hpp"
#include "common/xanadu/vlace/lower_context.hpp"
#include "common/xanadu/vlace/parser.hpp"
#include "common/xanadu/vlace/types.hpp"
#include "common/xanadu/vortex/worker_context.hpp"

namespace xanadu::vlace {

std::string Driver::formatError(const DriverError &e) {
  return std::format("vlace: {}:{}: {}: {}", e.loc.line, e.loc.column,
                     compileErrorName(e.code), e.detail);
}

EngineLimits Driver::limitsInForce() const {
  auto limits           = limits_;
  limits.frame.maxDepth = std::max<decltype(limits.frame.maxDepth)>(
      limits.frame.maxDepth, lower::evaluationNestingBudget);
  return limits;
}

namespace {

std::expected<Program, DriverError> parsed(const std::string_view source) {
  auto prog = Parser(source).parseProgram();
  if (prog) return std::move(*prog);
  const auto &pe = prog.error();
  return std::unexpected(DriverError{
      .code = pe.code, .detail = pe.detail, .loc = pe.loc, .phase = "parse"});
}

} // namespace

std::expected<std::string, DriverError>
Driver::check(const Program &prog) const {
  if (!typeCheck_) return std::string{};
  const auto refuse = [](const auto &te) {
    return std::unexpected(DriverError{
        .code = te.code, .detail = te.detail, .loc = te.loc, .phase = "type"});
  };
  TypeChecker checker;
  if (worker_ != nullptr)
    if (auto declared = Compiler(worker_->core, worker_->vm)
                            .declareImportTypes(checker, prog);
        !declared)
      return refuse(declared.error());
  auto type = checker.checkProgram(prog);
  if (!type) return refuse(type.error());
  return *type;
}

std::expected<std::string, DriverError>
Driver::typeOf(std::string_view source) {
  const auto prog = parsed(source);
  if (!prog) return std::unexpected(prog.error());
  return check(*prog);
}

std::expected<DriverResult, DriverError> Driver::run(std::string_view source) {
  const auto prog = parsed(source);
  if (!prog) return std::unexpected(prog.error());
  // Normative: an ill-typed program is rejected before evaluation.
  auto type = check(*prog);
  if (!type) return std::unexpected(std::move(type.error()));
  return lower::driverEvaluate(
      *prog, DriverResult{.type = std::move(*type), .value = {}}, limits_,
      worker_);
}

std::expected<DriverResult, DriverError>
Driver::runIO(std::string_view source, std::istream &in, std::ostream &out) {
  const auto prog = parsed(source);
  if (!prog) return std::unexpected(prog.error());
  auto type = check(*prog);
  if (!type) return std::unexpected(std::move(type.error()));
  return lower::driverEvaluateIO(
      *prog, DriverResult{.type = std::move(*type), .value = {}}, in, out,
      limits_, worker_);
}

} // namespace xanadu::vlace
