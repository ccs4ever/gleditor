/**
 * @file main.cpp
 * @brief Standalone vicon compiler (viconc).
 *
 * Compiles a vicon program without running it: parses, lowers, and reports
 * the entry opcode of the compiled stream. Mirrors apps/vlacec.
 */
#include <argparse/argparse.hpp>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>

#include "common/xanadu/module_host.hpp"
#include "common/xanadu/program_limits.hpp"
#include "common/xanadu/vicon/compiler.hpp"
#include "common/xanadu/vicon/parser.hpp"

namespace {

std::string readFile(const std::string &path) {
  std::ifstream f(path);
  if (!f.is_open()) {
    throw std::runtime_error("could not open file '" + path + "'");
  }
  std::stringstream ss;
  ss << f.rdbuf();
  return ss.str();
}

} // namespace

// Catches std::exception and reports it; anything else (a real bug, not a
// user-facing failure) is deliberately left to terminate with a backtrace
// rather than be swallowed into a generic error message.
// NOLINTNEXTLINE(bugprone-exception-escape)
int main(int argc, char *argv[]) {
  argparse::ArgumentParser program("viconc", "0.1.0");
  program.add_description("viconc — vicon compiler");

  program.add_argument("file")
      .help("Path to vicon source file")
      .default_value(std::string(""));

  program.add_argument("-e", "--eval")
      .help("Compile an inline vicon expression")
      .default_value(std::string(""));

  program.add_argument("--emit")
      .help("Print the compiled entry opcode and exported procedures")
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

  auto started = xanadu::startLimits("viconc", xanadu::limitOptionsOf(program),
                                     std::cout, std::cerr);
  if (started.exitCode) return *started.exitCode;
  auto &limits = *started.limits;

  std::string source = program.get<std::string>("-e");
  std::filesystem::path folder;
  if (source.empty()) {
    const auto file = program.get<std::string>("file");
    if (file.empty()) {
      std::cerr << "viconc: no input file (use -e for inline source)\n";
      return 1;
    }
    try {
      source = readFile(file);
      folder = std::filesystem::path(file).parent_path();
    } catch (const std::exception &e) {
      std::cerr << e.what() << "\n";
      return 1;
    }
  }

  const auto modules = xanadu::ProgramModules::open(
      xanadu::moduleOptionsOf(program), limits.get());
  if (!modules) {
    std::cerr << "viconc: " << modules.error() << "\n";
    return 1;
  }
  if (const auto provided =
          modules->provide(xanadu::ModuleLanguage::Vicon, source, folder);
      !provided) {
    std::cerr << "viconc: " << provided.error() << "\n";
    return 1;
  }
  xanadu::vicon::Compiler compiler(modules->core(), modules->vm());
  limits.get().apply(compiler.stdlib());

  auto compiled = compiler.compileSource(source);
  if (!compiled) {
    const auto &f = compiled.error();
    std::cerr << "viconc: " << f.loc.line << ":" << f.loc.column << ": "
              << static_cast<int>(f.code) << ": "
              << xanadu::namingTheRow(f.detail, limits.get()) << "\n";
    return 1;
  }
  if (program.get<bool>("--emit")) {
    std::cout << "entry: cell " << compiled->entry << "\n";
    std::cout << "result cell: " << compiled->resultCell << "\n";
    for (const auto &[name, op] : compiled->procedures) {
      std::cout << "procedure " << name << ": cell " << op << "\n";
    }
  }
  return 0;
}
