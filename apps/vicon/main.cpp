/**
 * @file main.cpp
 * @brief vicon CLI runner and interactive REPL.
 *
 * Runs vicon programs and expressions over the Vortex runtime: every
 * expression is a generator; results print one per line as the generator is
 * resumed. Mirrors apps/vprolog/main.cpp.
 */
#include <argparse/argparse.hpp>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>

#include "common/xanadu/frontend_runner.hpp"
#include "common/xanadu/module_host.hpp"
#include "common/xanadu/program_limits.hpp"
#include "common/xanadu/vicon/driver.hpp"
#include "common/xanadu/vortex/mesh_cli.hpp"

namespace {

using xanadu::vicon::Driver;

std::string readFile(const std::string &path) {
  std::ifstream f(path);
  if (!f.is_open()) {
    throw std::runtime_error("could not open file '" + path + "'");
  }
  std::stringstream ss;
  ss << f.rdbuf();
  return ss.str();
}

void printHelp() {
  std::cout
      << "vicon Interactive REPL Commands:\n"
      << "  <expr>               Compile and run; results print one per line\n"
      << "  every <expr>         Drive a generator to exhaustion\n"
      << "  :load <file>         Run a vicon source file\n"
      << "  :limits              Show every limit, its value and its source\n"
      << "  :help                Show this help\n"
      << "  :quit                Exit\n";
}

/// Hands the effective limits to what the driver built.
void applyLimits(Driver &driver, const xanadu::ProgramModules &modules,
                 const xanadu::EngineLimits &limits) {
  modules.apply(limits);
  limits.apply(driver.vm());
  limits.apply(driver.stdlib());
}

void printResults(Driver &driver) {
  driver.every([](std::string_view text) {
    if (!text.empty()) {
      std::cout << text << "\n";
    }
  });
}

/// Runs @p source, each result printed on its line as it comes, among what the
/// program writes; false when it was refused or stopped, with why printed.
bool runProgram(Driver &driver, const std::string &source,
                const xanadu::EngineLimits &limits) {
  const auto complain = [&](const xanadu::vicon::DriverError &error) {
    std::cerr << xanadu::namingTheRow(Driver::formatError(error), limits)
              << "\n";
    return false;
  };
  if (const auto started = driver.start(source); !started)
    return complain(started.error());
  driver.every([](std::string_view text) { std::cout << text << "\n"; });
  return driver.failure() ? complain(*driver.failure()) : true;
}

/// Builds the modules @p source imports, or says why one cannot be.
bool provideModules(const xanadu::ProgramModules &modules,
                    const std::string &source) {
  const auto provided = modules.provide(xanadu::ModuleLanguage::Vicon, source);
  if (!provided) std::cerr << "vicon: " << provided.error() << "\n";
  return provided.has_value();
}

void runRepl(Driver &driver, const xanadu::ProgramModules &modules,
             xanadu::ProgramLimits &limits) {
  std::cout << "vicon 0.1.0 (goal-directed evaluation on Vortex)\n"
            << "Type ':help' for commands. ':quit' to exit.\n\n";
  while (true) {
    std::cout << ">> " << std::flush;
    std::string line;
    if (!std::getline(std::cin, line)) {
      std::cout << "\n";
      break;
    }
    auto last = line.find_last_not_of(" \t\r\n");
    if (last == std::string::npos) continue;
    line = line.substr(0, last + 1);
    if (line == ":quit" || line == ":exit") break;
    if (line == ":help") {
      printHelp();
      continue;
    }
    if (xanadu::isLimitsCommand(line)) {
      if (limits.refresh()) applyLimits(driver, modules, limits.get());
      std::cout << limits.table();
      continue;
    }
    if (line.starts_with(":load ")) {
      try {
        line = readFile(line.substr(6));
      } catch (const std::exception &e) {
        std::cerr << e.what() << "\n";
        continue;
      }
    }
    if (limits.refresh()) applyLimits(driver, modules, limits.get());
    if (!provideModules(modules, line)) continue;
    auto started = driver.start(line);
    if (!started) {
      std::cerr << xanadu::namingTheRow(Driver::formatError(started.error()),
                                        limits.get())
                << "\n";
      continue;
    }
    printResults(driver);
    if (const auto &failure = driver.failure())
      std::cerr << xanadu::namingTheRow(Driver::formatError(*failure),
                                        limits.get())
                << "\n";
  }
}

} // namespace

// Catches std::exception and reports it; anything else (a real bug, not a
// user-facing failure) is deliberately left to terminate with a backtrace
// rather than be swallowed into a generic error message.
// NOLINTNEXTLINE(bugprone-exception-escape)
int main(int argc, char *argv[]) {
  if (const auto mesh = zigzag::vortex::mesh::runMeshCommand(
          zigzag::vortex::mesh::Frontend::Vicon,
          xanadu::frontend_runner::sourceRoutes(), argc, argv))
    return *mesh;
  argparse::ArgumentParser program("vicon", "0.1.0");
  program.add_description(
      "vicon — Icon-shaped goal-directed language on the Vortex runtime");

  program.add_argument("-e", "--eval")
      .help("Evaluate a vicon expression/program and exit")
      .default_value(std::string(""));

  program.add_argument("-t", "--top-level")
      .help("Enter the interactive REPL even after evaluating files")
      .default_value(false)
      .implicit_value(true);

  program.add_argument("--headless")
      .help("Run without touching display devices")
      .default_value(false)
      .implicit_value(true);

  program.add_argument("files")
      .help("vicon source files (.icn / .vicon) to run")
      .default_value(std::vector<std::string>{})
      .remaining();

  xanadu::addLimitArguments(program);
  xanadu::addModuleArguments(program);

  try {
    program.parse_args(argc, argv);
  } catch (const std::exception &err) {
    std::cerr << err.what() << "\n" << program;
    return 1;
  }

  auto started = xanadu::startLimits("vicon", xanadu::limitOptionsOf(program),
                                     std::cout, std::cerr);
  if (started.exitCode) return *started.exitCode;
  auto &limits = *started.limits;

  const auto modules = xanadu::ProgramModules::open(
      xanadu::moduleOptionsOf(program), limits.get());
  if (!modules) {
    std::cerr << "vicon: " << modules.error() << "\n";
    return 1;
  }
  Driver driver(modules->core(), modules->vm());
  applyLimits(driver, *modules, limits.get());
  const auto eval  = program.get<std::string>("-e");
  const auto files = program.get<std::vector<std::string>>("files");

  for (const auto &file : files) {
    std::string source;
    try {
      source = file == "-" ? ([&] {
        std::stringstream ss;
        ss << std::cin.rdbuf();
        return ss.str();
      })()
                           : readFile(file);
    } catch (const std::exception &e) {
      std::cerr << e.what() << "\n";
      return 1;
    }
    if (!provideModules(*modules, source)) return 1;
    if (!runProgram(driver, source, limits.get())) return 1;
  }

  if (!eval.empty()) {
    if (!provideModules(*modules, eval)) return 1;
    if (!runProgram(driver, eval, limits.get())) return 1;
    return 0;
  }

  if (program.get<bool>("-t") || (files.empty() && eval.empty())) {
    runRepl(driver, *modules, limits);
  }
  return 0;
}
