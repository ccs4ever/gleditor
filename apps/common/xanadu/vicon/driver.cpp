/**
 * @file driver.cpp
 * @brief The vicon resume loop over the compiled generator.
 *
 * The suspension protocol is std:goal's: the first resume spawns the cursor
 * under a sentinel choice point and runs to the first produce (PC ==
 * program_.haltOp); each later resume lands the cursor on program_.failOp,
 * which backtracks into the generator's top choice point. Exhaustion drains
 * to the sentinel — a Halt that is not haltOp — and answers nullopt.
 */
#include "common/xanadu/vicon/driver.hpp"

#include "common/xanadu/vortex/result_text.hpp"

namespace xanadu::vicon {

Driver::Driver()
    : own_(std::make_unique<Machine>()), core_(own_->core), vm_(own_->vm),
      compiler_(core_, vm_) {}

Driver::Driver(zigzag::vortex::VortexCore &core, zigzag::vortex::VortexVM &vm)
    : core_(core), vm_(vm), compiler_(core_, vm_) {}

std::expected<void, DriverError> Driver::start(std::string_view source) {
  auto &vm = compiler_.vm();
  vm.clearChoicePoints();
  if (cursor_) vm.setCursorOpcode(*cursor_, std::nullopt);
  if (program_.importing) vm.setStreamOwner(std::nullopt);
  cursor_.reset();
  failure_.reset();
  started_     = false;
  exhausted_   = false;
  auto program = compiler_.compileSource(source);
  if (!program) {
    return std::unexpected(DriverError{.code   = program.error().code,
                                       .detail = program.error().detail,
                                       .loc    = program.error().loc,
                                       .phase  = "compile"});
  }
  program_   = *program;
  started_   = true;
  exhausted_ = false;
  return {};
}

std::optional<zigzag::CellRef> Driver::resume() {
  if (!started_ || exhausted_) return std::nullopt;
  // std:goal's resume loop (goalProduce, goalResume), run by hand: a program
  // that calls an import owns the VM's streams before any choice point is
  // there, and why a run of it stopped is kept.
  auto &vm = compiler_.vm();
  if (!cursor_) {
    cursor_ = vm.spawnCursor(program_.entry, "vicon");
    if (program_.importing) vm.setStreamOwner(cursor_);
    vm.pushChoicePoint(*cursor_, compiler_.stdlib().goalSentinelOp());
  } else {
    vm.setCursorOpcode(*cursor_, program_.failOp);
  }
  const auto run = vm.run(*cursor_);
  if (run.success && vm.getCursorOpcode(*cursor_) == program_.haltOp)
    return program_.resultCell;
  // Dry when the drain lands on the sentinel. A program of Vicon alone takes a
  // fault for Icon's failure; one that called another language does not, or
  // the answers it lost would look like none.
  if (!run.success &&
      (program_.importing ||
       run.faultKind() == zigzag::vortex::FaultKind::MissingService ||
       run.waiting))
    failure_ = DriverError{.code   = CompileError::UnsupportedConstruct,
                           .detail = run.errorMessage,
                           .loc    = {},
                           .phase  = "run"};
  while (vm.choiceDepth() > 0 && vm.backtrack(*cursor_)) {
  }
  vm.clearChoicePoints();
  vm.setCursorOpcode(*cursor_, std::nullopt);
  if (program_.importing) vm.setStreamOwner(std::nullopt);
  exhausted_ = true;
  return std::nullopt;
}

Driver &
Driver::every(gleditor::cpp26::function_ref<void(std::string_view)> sink) {
  namespace vortex = zigzag::vortex;
  const std::string output{vortex::kOutputService};
  const bool offered = vm_.offersHostService(output);
  if (!offered)
    std::ignore = vm_.setHostService(
        output, [&](const vortex::HostRequest &request) -> vortex::HostAnswer {
          std::string text = vortex::hostText(request);
          if (text.ends_with('\n')) text.pop_back();
          sink(text);
          return std::nullopt;
        });
  while (auto cell = resume()) sink(render(*cell));
  if (!offered) std::ignore = vm_.setHostService(output, {});
  return *this;
}

std::expected<std::vector<std::string>, DriverError>
Driver::runAll(std::string_view source) {
  auto started = start(source);
  if (!started) return std::unexpected(started.error());
  std::vector<std::string> out;
  every([&out](std::string_view text) { out.emplace_back(text); });
  if (failure_) return std::unexpected(*failure_);
  return out;
}

std::string Driver::render(zigzag::CellRef cell) const {
  const auto value = core_.render(cell);
  if (!value)
    throw std::invalid_argument("cannot render absent cell " +
                                std::to_string(cell));
  // A term another language answered is written as a term.
  if (const auto term = zigzag::vortex::compoundText(core_, cell)) return *term;
  return zigzag::vortex::resultText(*value);
}

std::string Driver::formatError(const DriverError &e) {
  if (e.phase == "run") return "vicon: run: " + e.detail;
  return "vicon: " + e.phase + ": " + std::to_string(e.loc.line) + ":" +
         std::to_string(e.loc.column) + ": " + e.detail;
}

} // namespace xanadu::vicon
