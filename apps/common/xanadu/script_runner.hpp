/**
 * @file script_runner.hpp
 * @brief Runs a whole program of any frontend once and prints what it answers,
 *        as that frontend's own runner does.
 *
 * Device-free. `vortex` runs every script through runScript(); `vquery`,
 * `vprolog`, `vlace` and `vicon` print through the parts of it they share, so
 * an answer reads the same whichever program ran it.
 */
#ifndef COMMON_XANADU_SCRIPT_RUNNER_HPP
#define COMMON_XANADU_SCRIPT_RUNNER_HPP

#include <filesystem>
#include <iosfwd>
#include <optional>
#include <string>
#include <string_view>

#include "common/xanadu/limits.hpp"
#include "common/xanadu/module_host.hpp"

namespace zigzag::vortex {
struct LogicSolution;
}

namespace xanadu {

namespace vicon {
class Driver;
}
namespace vlace {
class Driver;
}
namespace vprolog {
struct CompiledQuery;
}

/// Where a program reads and writes.
struct ScriptStreams {
  std::istream &in;
  std::ostream &out;
  std::ostream &err;
};

struct Script {
  ModuleLanguage language{ModuleLanguage::Vql};
  std::string source;
  /// The folder its own imports are looked for in first; the current one when
  /// empty.
  std::filesystem::path folder;
  /// The Prolog goal to prove once the program is read, in place of `main`.
  std::string goal;
};

/// Builds what @p script imports, runs it on @p modules and prints its answer.
/// A program of definitions alone prints nothing. A Prolog program proves its
/// goal, or `main` when it defines one, and fails when that does; without
/// either it is refused. An agent is not run here but by `vagent run`, and is
/// refused. True when the program ran; what went wrong is on the error stream.
[[nodiscard]] bool runScript(const Script &script,
                             const ProgramModules &modules,
                             const EngineLimits &limits,
                             const ScriptStreams &streams);

/// Runs a Vicon program on @p driver, each result on its line as it comes,
/// among what the program writes.
[[nodiscard]] bool runViconProgram(vicon::Driver &driver,
                                   std::string_view source,
                                   const EngineLimits &limits,
                                   const ScriptStreams &streams);

/// Runs a VLACE program on @p driver. One whose type is an IO action is
/// performed, and any other is evaluated and its value printed.
[[nodiscard]] bool runVlaceProgram(vlace::Driver &driver,
                                   const std::string &source,
                                   const ScriptStreams &streams);

/// How a VQL result @p cell reads on a line of its own, or nothing for a cell
/// with no value to show.
[[nodiscard]] std::optional<std::string>
vqlResultText(zigzag::vortex::VortexCore &core, zigzag::CellRef cell);

/// What @p solution binds the variables of @p query to, `X = 1, Y = [a]`; empty
/// for a query with none.
[[nodiscard]] std::string
solutionText(const vprolog::CompiledQuery &query,
             const zigzag::vortex::LogicSolution &solution);

} // namespace xanadu

#endif // COMMON_XANADU_SCRIPT_RUNNER_HPP
