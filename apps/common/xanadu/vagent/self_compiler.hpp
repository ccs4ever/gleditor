#ifndef COMMON_XANADU_VAGENT_SELF_COMPILER_HPP
#define COMMON_XANADU_VAGENT_SELF_COMPILER_HPP

/**
 * @file self_compiler.hpp
 * @brief The VAgent compiler that is written in VAgent, for a program that
 *        compiles modules with it.
 *
 * Its stages (stdlib/) are themselves modules, which the C++ compiler makes as
 * they are first needed. They live in a context of their own with the modules
 * that it makes, apart from the program's: a module goes from there into
 * another context as a finished one (ModuleBuilder::finish).
 */

#include <expected>
#include <string>
#include <string_view>
#include <vector>

#include "common/xanadu/vagent/module.hpp"
#include "common/xanadu/vagent/staged_driver.hpp"

namespace xanadu::vagent {

/// Whether @p program has an agent that a runner can start.
[[nodiscard]] bool declaresAgent(const Program &program);

class SelfCompiler {
public:
  /// Where it compiles, and where the modules that a source imports are looked
  /// for: ImportedModules::provide publishes them on the VM.
  [[nodiscard]] zigzag::vortex::WorkerContext &context() noexcept {
    return driver_.context();
  }

  /// Compiles @p source, a whole program, over the modules published on
  /// context(), once the C++ front end finds nothing wrong with it. An error is
  /// "LINE:COLUMN: why", one for each body refused.
  /// A program @p toRun has to declare an agent: the stages give a program of
  /// defs alone one of their own.
  [[nodiscard]] std::expected<LoweredImage, std::vector<std::string>>
  compile(std::string_view source, bool toRun = false);

private:
  /// Makes the stages that read a source, once.
  [[nodiscard]] std::expected<void, std::string> addReaders();

  StagedDriver driver_;
  bool ready_ = false;
};

} // namespace xanadu::vagent

#endif // COMMON_XANADU_VAGENT_SELF_COMPILER_HPP
