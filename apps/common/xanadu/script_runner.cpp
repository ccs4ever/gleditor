/**
 * @file script_runner.cpp
 * @brief Running one program of any frontend (script_runner.hpp).
 */
#include "common/xanadu/script_runner.hpp"

#include <algorithm>
#include <exception>
#include <format>
#include <istream>
#include <ostream>
#include <sstream>
#include <variant>

#include "common/xanadu/program_limits.hpp"
#include "common/xanadu/vicon/driver.hpp"
#include "common/xanadu/vlace/driver.hpp"
#include "common/xanadu/vlace/parser.hpp"
#include "common/xanadu/vortex/result_text.hpp"
#include "common/xanadu/vortex/vortex_stdlib.hpp"
#include "common/xanadu/vpl/compiler.hpp"
#include "common/xanadu/vpl/execution.hpp"
#include "common/xanadu/vpl/parser.hpp"
#include "common/xanadu/vpl/view_text.hpp"
#include "common/xanadu/vprolog/compiler.hpp"
#include "common/xanadu/vprolog/parser.hpp"
#include "common/xanadu/vql/execution.hpp"
#include "common/xanadu/vql/parser.hpp"
#include "common/xanadu/vql/vql_engine.hpp"

namespace xanadu {

namespace {

/// How the VLACE renderer writes the value of an action that returns nothing.
constexpr std::string_view kUnitText = "Unit";
/// The predicate a Prolog program starts at when no goal is given.
constexpr std::string_view kMainPredicate = "main";
/// How many answers of a goal are printed, as vprolog does by default.
constexpr std::size_t kMaxSolutions = 100;

/// What one run has in hand.
struct Run {
  const Script &script;
  const ProgramModules &modules;
  const EngineLimits &limits;
  const ScriptStreams &streams;

  /// Prints why the program did not run.
  [[nodiscard]] bool refuse(const std::string &why) const {
    streams.err << moduleLanguageName(script.language) << ": "
                << namingTheRow(why, limits) << "\n";
    return false;
  }
};

bool runVql(const Run &run) {
  const auto query =
      vql::Parser(std::string_view{run.script.source}).parseQuery();
  auto &core = run.modules.core();
  vql::VQLEngine engine(core);
  run.limits.apply(engine);
  vql::QueryExecutor executor(engine, run.modules.vm());
  const auto results = executor.execute(query);
  if (!results) return run.refuse(results.error().message);
  for (const zigzag::CellRef cell : *results)
    if (const auto text = vqlResultText(core, cell))
      run.streams.out << *text << "\n";
  return true;
}

bool runVpl(const Run &run) {
  auto &vm = run.modules.vm();
  // A name whose export takes no argument is a value, not a verb.
  const auto program =
      vpl::Parser(run.script.source, vpl::importedValues(vm)).parseProgram();
  if (!program) return run.refuse("it does not parse");
  vpl::Executor executor(run.modules.core(), vm);
  const auto execution = executor.execute(*program);
  if (!execution) return run.refuse(execution.error().message);
  const bool defines =
      std::ranges::all_of(program->expressions(), [](const auto &statement) {
        return dynamic_cast<const vpl::AssignExpr *>(statement.get()) !=
               nullptr;
      });
  if (!defines)
    run.streams.out << vpl::viewText(execution->view, run.modules.core())
                    << "\n";
  return true;
}

bool runVlace(const Run &run) {
  vlace::Driver driver;
  driver.withLimits(run.limits)->onWorker(run.modules.worker());
  return runVlaceProgram(driver, run.script.source, run.streams);
}

bool runVicon(const Run &run) {
  vicon::Driver driver(run.modules.core(), run.modules.vm());
  run.limits.apply(driver.stdlib());
  return runViconProgram(driver, run.script.source, run.limits, run.streams);
}

bool runVprolog(const Run &run) {
  vprolog::Compiler compiler(run.modules.core(), run.modules.vm());
  run.limits.apply(compiler.stdlib());
  const auto program = vprolog::Parser(run.script.source).parseProgram();
  compiler.compileProgram(program);
  const bool startsAtMain =
      std::ranges::any_of(program.clauses, [](const vprolog::Clause &clause) {
        const auto *name = clause.head.asAtom();
        return (clause.isFact() || clause.isRule()) && name != nullptr &&
               name->name == kMainPredicate;
      });
  auto goal = run.script.goal;
  if (goal.empty()) {
    if (!startsAtMain)
      return run.refuse(std::format(
          "the program defines no {}, so say what to prove with --goal",
          kMainPredicate));
    // What it writes is its output, as a program's is.
    if (compiler.solveOnce(
            compiler.compileQuery(std::format("{}.", kMainPredicate))))
      return true;
    return run.refuse(std::format("{} failed", kMainPredicate));
  }
  if (!goal.ends_with('.')) goal += '.';
  const auto query     = compiler.compileQuery(goal);
  const auto solutions = compiler.solve(query, kMaxSolutions);
  if (solutions.empty()) {
    run.streams.out << "false.\n";
    return false;
  }
  if (query.variables.empty()) {
    run.streams.out << "true.\n";
    return true;
  }
  for (std::size_t at = 0; at < solutions.size(); ++at)
    run.streams.out << solutionText(query, solutions[at])
                    << (at + 1 < solutions.size() ? " ;\n" : ".\n");
  return true;
}

} // namespace

std::optional<std::string> vqlResultText(zigzag::vortex::VortexCore &core,
                                         const zigzag::CellRef cell) {
  const auto value = core.render(cell);
  if (!value) return std::nullopt;
  if (auto term = zigzag::vortex::compoundText(core, cell)) return term;
  if (const auto *text = std::get_if<std::string>(&*value)) return *text;
  if (const auto *number = std::get_if<std::int64_t>(&*value))
    return std::to_string(*number);
  if (const auto *number = std::get_if<double>(&*value)) {
    std::ostringstream out;
    out << *number;
    return out.str();
  }
  if (const auto *truth = std::get_if<bool>(&*value))
    return *truth ? "true" : "false";
  if (const auto *named = std::get_if<zigzag::vortex::CellReference>(&*value))
    return zigzag::vortex::referenceText(*named);
  return std::nullopt;
}

std::string solutionText(const vprolog::CompiledQuery &query,
                         const zigzag::vortex::LogicSolution &solution) {
  std::string out;
  for (const auto &[name, cell] : query.variables) {
    const auto found = solution.formatted.find(name);
    out += std::format("{}{} = {}", out.empty() ? "" : ", ", name,
                       found != solution.formatted.end() ? found->second
                                                         : std::string{"_"});
  }
  return out;
}

bool runViconProgram(vicon::Driver &driver, const std::string_view source,
                     const EngineLimits &limits, const ScriptStreams &streams) {
  const auto complain = [&](const vicon::DriverError &error) {
    streams.err << namingTheRow(vicon::Driver::formatError(error), limits)
                << "\n";
    return false;
  };
  if (const auto started = driver.start(source); !started)
    return complain(started.error());
  driver.every(
      [&](const std::string_view text) { streams.out << text << "\n"; });
  return driver.failure() ? complain(*driver.failure()) : true;
}

// A program whose type is an IO action is performed at the boundary, its
// console wired to the streams, and not rendered: the pure run would force
// every operand of the description and could fault before an earlier effect
// happened. The action's final value is then printed, as the REPL of a typed IO
// language does, except `()` (Unit), which every putStrLn-style program ends in
// and which carries nothing. Any other program is evaluated and its value
// rendered.
bool runVlaceProgram(vlace::Driver &driver, const std::string &source,
                     const ScriptStreams &streams) {
  const auto report = [&](const vlace::DriverError &error) {
    streams.err << namingTheRow(vlace::Driver::formatError(error),
                                driver.limitsInForce())
                << "\n";
    return false;
  };
  const auto type = driver.typeOf(source);
  if (!type) return report(type.error());
  // With type checking off there is no type to ask; the rendered description's
  // IO. prefix is then the only sign, so the pure run is unavoidable.
  std::optional<vlace::DriverResult> pure;
  bool isIO = type->starts_with("IO ") || *type == "IO";
  if (type->empty()) {
    auto result = driver.run(source);
    if (!result) return report(result.error());
    isIO = result->value.starts_with("IO.");
    pure = std::move(*result);
  }
  if (isIO) {
    const auto done = driver.runIO(source, streams.in, streams.out);
    if (!done) return report(done.error());
    if (done->value != kUnitText) streams.out << done->value << "\n";
    return true;
  }
  if (!pure) {
    auto result = driver.run(source);
    if (!result) return report(result.error());
    pure = std::move(*result);
  }
  // A program of definitions alone has no value to show.
  const auto program = vlace::Parser(source).parseProgram();
  if (!program || program->result) streams.out << pure->value << "\n";
  return true;
}

bool runScript(const Script &script, const ProgramModules &modules,
               const EngineLimits &limits, const ScriptStreams &streams) {
  const Run run{.script  = script,
                .modules = modules,
                .limits  = limits,
                .streams = streams};
  try {
    if (const auto provided =
            modules.provide(script.language, script.source, script.folder);
        !provided)
      return run.refuse(provided.error());
    switch (script.language) {
    case ModuleLanguage::Vql:
      return runVql(run);
    case ModuleLanguage::Vpl:
      return runVpl(run);
    case ModuleLanguage::Vlace:
      return runVlace(run);
    case ModuleLanguage::Vicon:
      return runVicon(run);
    case ModuleLanguage::Vprolog:
      return runVprolog(run);
    case ModuleLanguage::Vagent:
      return run.refuse("an agent runs with `vagent run`");
    }
  } catch (const std::exception &error) {
    return run.refuse(error.what());
  }
  return false;
}

} // namespace xanadu
