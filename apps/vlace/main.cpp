/**
 * @file main.cpp
 * @brief vlace CLI runner and interactive REPL.
 *
 * Evaluates vlace functional-language programs through the shared Driver:
 * parse, optionally type-check (normative Hindley-Milner), evaluate, and
 * render. A positional FILE or -e runs once; otherwise an interactive REPL
 * reads a line at a time and prints "<value> : <type>" or a formatted error.
 */
#include <argparse/argparse.hpp>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>

#include "common/xanadu/frontend_runner.hpp"
#include "common/xanadu/module_host.hpp"
#include "common/xanadu/program_limits.hpp"
#include "common/xanadu/script_runner.hpp"
#include "common/xanadu/vlace/driver.hpp"
#include "common/xanadu/vortex/mesh_cli.hpp"
#include "common/xanadu/zigzag/lens_repl.hpp"

namespace {

using xanadu::vlace::Driver;

std::string readFile(const std::string &path) {
  std::ifstream f(path);
  if (!f.is_open()) {
    throw std::runtime_error("could not open file '" + path + "'");
  }
  std::stringstream ss;
  ss << f.rdbuf();
  return ss.str();
}

/// Builds the modules @p source, a file of @p folder, imports, or says why one
/// cannot be.
bool provideModules(const xanadu::ProgramModules &modules,
                    const std::string &source, std::ostream &errors,
                    const std::filesystem::path &folder = {}) {
  const auto provided =
      modules.provide(xanadu::ModuleLanguage::Vlace, source, folder);
  if (!provided) errors << "vlace: " << provided.error() << "\n";
  return provided.has_value();
}

/// Runs @p source, a file of @p folder, once. Returns the process exit code.
int runOnce(Driver &driver, const xanadu::ProgramModules &modules,
            const std::string &source,
            const std::filesystem::path &folder = {}) {
  if (!provideModules(modules, source, std::cerr, folder)) return 1;
  const xanadu::ScriptStreams streams{
      .in = std::cin, .out = std::cout, .err = std::cerr};
  return xanadu::runVlaceProgram(driver, source, streams) ? 0 : 1;
}

/// Takes a changed settings store's limits, for the runs to come.
void refreshLimits(Driver &driver, const xanadu::ProgramModules &modules,
                   xanadu::ProgramLimits &limits) {
  if (!limits.refresh()) return;
  driver.withLimits(limits.get());
  modules.apply(limits.get());
}

void runREPL(Driver &driver, const xanadu::ProgramModules &modules,
             xanadu::ProgramLimits &limits) {
  std::cout << "vlace 0.1.0 (functional language on Vortex)\n"
            << "Type an expression; :limits shows the limits; :quit, :q, "
               ":exit or EOF to leave.\n\n";

  std::string line;
  zigzag::LensRepl lensRepl;
  while (true) {
    std::cout << "vlace> " << std::flush;
    if (!std::getline(std::cin, line)) {
      std::cout << "\n";
      break;
    }

    const auto start = line.find_first_not_of(" \t\r\n");
    if (start == std::string::npos) {
      continue;
    }
    const auto end     = line.find_last_not_of(" \t\r\n");
    const auto trimmed = line.substr(start, end - start + 1);

    if (trimmed == ":quit" || trimmed == ":q" || trimmed == ":exit") {
      break;
    }
    if (xanadu::isLimitsCommand(trimmed)) {
      refreshLimits(driver, modules, limits);
      std::cout << limits.table();
      continue;
    }
    // vlace holds no open store, so meta: has no fold to bind -- the
    // reply says so.
    if (zigzag::LensRepl::handles(trimmed)) {
      lensRepl.run(trimmed, std::cout);
      continue;
    }

    refreshLimits(driver, modules, limits);
    if (!provideModules(modules, trimmed, std::cout)) continue;
    auto result = driver.run(trimmed);
    if (!result) {
      std::cout << xanadu::namingTheRow(Driver::formatError(result.error()),
                                        driver.limitsInForce())
                << "\n";
      continue;
    }
    std::cout << result->value << " : " << result->type << "\n";
  }
}

} // namespace

// Catches std::exception and reports it; anything else (a real bug, not a
// user-facing failure) is deliberately left to terminate with a backtrace
// rather than be swallowed into a generic error message.
// NOLINTNEXTLINE(bugprone-exception-escape)
int main(int argc, char *argv[]) {
  if (const auto mesh = zigzag::vortex::mesh::runMeshCommand(
          zigzag::vortex::mesh::Frontend::Vlace,
          xanadu::frontend_runner::sourceRoutes(), argc, argv))
    return *mesh;
  argparse::ArgumentParser program("vlace", "0.1.0");
  program.add_description("vlace — a lazy functional language on Vortex");

  program.add_argument("file")
      .help("vlace source file to run")
      .default_value(std::string(""));

  program.add_argument("-e", "--eval")
      .help("Evaluate a vlace expression and exit")
      .default_value(std::string(""));

  program.add_argument("--lens")
      .help("Open a lens URI (path, dir:, git:, sql:, cfg:, log:, journal:, "
            "union:) and print its projected tree")
      .default_value(std::string{});
  program.add_argument("--headless")
      .help("Run the file or -e expression and exit (no interactive prompt)")
      .default_value(false)
      .implicit_value(true);

  program.add_argument("--no-typecheck")
      .help("Skip the normative Hindley-Milner type-check pass")
      .default_value(false)
      .implicit_value(true);

  xanadu::addLimitArguments(program);
  xanadu::addModuleArguments(program);

  try {
    program.parse_args(argc, argv);
  } catch (const std::exception &err) {
    std::cerr << err.what() << "\n" << program;
    return 1;
  }

  {
    const auto lensUri = program.get<std::string>("--lens");
    if (!lensUri.empty()) {
      return zigzag::runLensRaster(lensUri, std::cout);
    }
  }

  auto started = xanadu::startLimits("vlace", xanadu::limitOptionsOf(program),
                                     std::cout, std::cerr);
  if (started.exitCode) return *started.exitCode;
  auto &limits = *started.limits;

  const auto modules = xanadu::ProgramModules::open(
      xanadu::moduleOptionsOf(program), limits.get());
  if (!modules) {
    std::cerr << "vlace: " << modules.error() << "\n";
    return 1;
  }

  Driver driver;
  driver.withTypeChecking(!program.get<bool>("--no-typecheck"))
      ->withLimits(limits.get())
      ->onWorker(modules->worker());

  const auto evalExpr = program.get<std::string>("-e");
  const auto file     = program.get<std::string>("file");

  if (!evalExpr.empty()) {
    return runOnce(driver, *modules, evalExpr);
  }

  if (!file.empty()) {
    try {
      return runOnce(driver, *modules, readFile(file),
                     std::filesystem::path(file).parent_path());
    } catch (const std::exception &err) {
      std::cerr << "Error: " << err.what() << "\n";
      return 1;
    }
  }

  // No source given. --headless with nothing to run is a no-op success; a
  // bare invocation drops into the REPL.
  if (program.get<bool>("--headless")) {
    return 0;
  }

  runREPL(driver, *modules, limits);
  return 0;
}
