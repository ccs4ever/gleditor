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

Driver::Driver() : core_(arena_), vm_(core_), compiler_(core_, vm_) {}

std::expected<void, DriverError> Driver::start(std::string_view source) {
  compiler_.vm().clearChoicePoints();
  if (cursor_) compiler_.vm().setCursorOpcode(*cursor_, std::nullopt);
  cursor_.reset();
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
  if (!started_ || exhausted_) {
    return std::nullopt;
  }
  if (!cursor_) {
    auto cur = compiler_.stdlib().goalProduce(program_.entry, program_.haltOp,
                                              "vicon");
    if (!cur) {
      exhausted_ = true;
      return std::nullopt;
    }
    cursor_ = *cur;
    return program_.resultCell;
  }
  if (!compiler_.stdlib().goalResume(*cursor_, program_.failOp,
                                     program_.haltOp)) {
    compiler_.vm().clearChoicePoints();
    compiler_.vm().setCursorOpcode(*cursor_, std::nullopt);
    exhausted_ = true;
    return std::nullopt;
  }
  return program_.resultCell;
}

Driver &
Driver::every(gleditor::cpp26::function_ref<void(std::string_view)> sink) {
  while (auto cell = resume()) sink(render(*cell));
  return *this;
}

std::expected<std::vector<std::string>, DriverError>
Driver::runAll(std::string_view source) {
  auto started = start(source);
  if (!started) return std::unexpected(started.error());
  std::vector<std::string> out;
  every([&out](std::string_view text) { out.emplace_back(text); });
  return out;
}

std::string Driver::render(zigzag::CellRef cell) const {
  const auto value = core_.render(cell);
  if (!value)
    throw std::invalid_argument("cannot render absent cell " +
                                std::to_string(cell));
  // A term is held as a reference to it; any other reference names a cell.
  if (compiler_.vm().heldValue(cell) != cell)
    return zigzag::vortex::termText(core_, cell);
  return std::visit(
      [](const auto &v) -> std::string {
        using T = std::decay_t<decltype(v)>;
        if constexpr (std::is_same_v<T, std::string>) {
          return v;
        } else if constexpr (std::is_same_v<T, bool>) {
          return v ? "true" : "false";
        } else if constexpr (std::is_same_v<T, zigzag::vortex::CellReference>) {
          return zigzag::vortex::referenceText(v);
        } else if constexpr (std::is_same_v<T, zigzag::vortex::Absent>) {
          return std::string{zigzag::vortex::absentText};
        } else {
          return std::to_string(v);
        }
      },
      *value);
}

std::string Driver::formatError(const DriverError &e) {
  return "vicon: " + e.phase + ": " + std::to_string(e.loc.line) + ":" +
         std::to_string(e.loc.column) + ": " + e.detail;
}

} // namespace xanadu::vicon
