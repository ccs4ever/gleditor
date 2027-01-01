/**
 * @file main.cpp
 * @brief The compiler of every Vortex language (vortexc).
 *
 * Builds modules written in any of the six languages, and the ones they
 * import, which it finds as `vortex` and every other runner does
 * (module_search.hpp). With `-o` it saves each where an import finds it again;
 * without, it says what is wrong with them.
 */
#include <argparse/argparse.hpp>
#include <exception>
#include <filesystem>
#include <format>
#include <iostream>
#include <set>
#include <string>
#include <vector>

#include "common/xanadu/module_host.hpp"
#include "common/xanadu/program_limits.hpp"

namespace {

namespace fs = std::filesystem;
using xanadu::ModuleHost;

/// Whether @p named is a file to build and not the path of a module.
bool namesFile(const std::string &named) {
  std::error_code ignored;
  return fs::exists(named, ignored) || named.find(':') == std::string::npos;
}

/// Builds what @p named names and returns the path it is imported by.
std::expected<std::string, std::string> provide(ModuleHost &host,
                                                const std::string &named,
                                                const std::string &modulePath) {
  if (namesFile(named))
    return host.provideFile(
        named, modulePath.empty() ? std::nullopt : std::optional{modulePath});
  if (auto provided = host.provideModule(named); !provided)
    return std::unexpected(provided.error());
  return named;
}

} // namespace

// Catches std::exception and reports it; anything else (a real bug, not a
// user-facing failure) is deliberately left to terminate with a backtrace
// rather than be swallowed into a generic error message.
// NOLINTNEXTLINE(bugprone-exception-escape)
int main(int argc, char *argv[]) {
  argparse::ArgumentParser program("vortexc", "0.1.0");
  program.add_description(
      "vortexc: builds modules of any Vortex language, with the modules they "
      "import, and says which file each came from");

  program.add_argument("modules")
      .help("Source files (.vql, .vpl, .vlace, .icn or .vicon, .pl or .vlog, "
            ".vagent), or paths of modules to find, such as lib:geo")
      .nargs(argparse::nargs_pattern::at_least_one);

  program.add_argument("-o", "--output")
      .help("Save each module in this folder, lib:a/b in a/b of it. A folder "
            "of saved modules is a --library of them")
      .default_value(std::string{});

  program.add_argument("--module")
      .help("The path the one source file given is imported by; lib: and its "
            "name without this")
      .default_value(std::string{});

  xanadu::addLimitArguments(program);
  xanadu::addModuleArguments(program);

  try {
    program.parse_args(argc, argv);
  } catch (const std::exception &err) {
    std::cerr << err.what() << "\n" << program;
    return 1;
  }

  auto started = xanadu::startLimits("vortexc", xanadu::limitOptionsOf(program),
                                     std::cout, std::cerr);
  if (started.exitCode) return *started.exitCode;
  const auto &limits = started.limits->get();

  const auto complain = [&limits](const std::string &why) {
    std::cerr << "vortexc: " << xanadu::namingTheRow(why, limits) << "\n";
    return 1;
  };

  const auto named      = program.get<std::vector<std::string>>("modules");
  const auto modulePath = program.get<std::string>("--module");
  if (!modulePath.empty() && (named.size() != 1 || !namesFile(named.front())))
    return complain("--module names the path of one source file");

  auto host = ModuleHost::open(xanadu::moduleOptionsOf(program), limits);
  if (!host) return complain(host.error());

  int exitCode = 0;
  std::set<std::string> asked;
  for (const auto &each : named) {
    if (const auto path = provide(**host, each, modulePath))
      asked.insert(*path);
    else
      exitCode = complain(path.error());
  }

  const fs::path output = program.get<std::string>("--output");
  for (const auto &[path, module] : (*host)->provided()) {
    std::cout << path << "  " << module.from.string();
    if (!output.empty() && asked.contains(path)) {
      const auto folder = output / xanadu::moduleName(path);
      const auto saved  = (*host)->save(path, folder);
      if (!saved) {
        std::cout << "\n" << std::flush;
        exitCode = complain(saved.error());
        continue;
      }
      std::cout << "  " << (*saved ? "saved in " : "unchanged in ")
                << folder.string();
    }
    std::cout << "\n" << std::flush;
    if (!asked.contains(path)) continue;
    for (const auto &[name, why] : module.leftOut)
      std::cerr << "  does not export " << name << ": " << why << "\n";
  }
  return exitCode;
}
