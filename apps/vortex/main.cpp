/**
 * @file main.cpp
 * @brief The runner of every Vortex language (vortex).
 *
 * Runs a script written in any of the six languages, told by its extension or
 * by `--language`. What it imports, in whichever languages, is found and built
 * first (module_search.hpp). An agent is handed to `vagent run`, which has the
 * engines agents run on.
 */
#include <argparse/argparse.hpp>
#include <cerrno>
#include <cstring>
#include <exception>
#include <filesystem>
#include <iostream>
#include <iterator>
#include <optional>
#include <string>
#include <unistd.h>
#include <utility>
#include <vector>

#include "common/xanadu/module_host.hpp"
#include "common/xanadu/program_limits.hpp"
#include "common/xanadu/script_runner.hpp"

namespace {

namespace fs = std::filesystem;
using xanadu::ModuleLanguage;

constexpr const char *kAgentRunner = "vagent";

/// Becomes `vagent run` of @p file with what the command line said about
/// limits, modules and the script's own arguments. Returns only when that
/// cannot be started.
int runAgent(const char *self, const std::string &file,
             const xanadu::LimitOptions &limits,
             const xanadu::ModuleOptions &modules,
             const std::vector<std::string> &scriptArgs) {
  // The one built beside this program, or else the one on the PATH.
  const fs::path beside = fs::path(self).parent_path() / kAgentRunner;
  std::error_code ignored;
  const std::string runner =
      fs::path(self).has_parent_path() && fs::exists(beside, ignored)
          ? beside.string()
          : kAgentRunner;
  std::vector<std::string> words{runner};
  const auto add = [&words](const std::string &flag, const std::string &value) {
    words.push_back(flag);
    words.push_back(value);
  };
  if (!limits.settingsPath.empty()) add("--settings", limits.settingsPath);
  if (limits.noSettings) words.emplace_back("--no-settings");
  for (const auto &row : limits.overrides) add("--limit", row);
  for (const auto &folder : modules.libraries) add("--library", folder);
  for (const auto &grant : modules.grants) add("--grant", grant);
  add("run", file);
  if (!scriptArgs.empty()) words.emplace_back("--");
  words.insert(words.end(), scriptArgs.begin(), scriptArgs.end());
  std::vector<char *> arguments;
  arguments.reserve(words.size() + 1);
  for (auto &word : words) arguments.push_back(word.data());
  arguments.push_back(nullptr);
  std::cout.flush();
  execvp(runner.c_str(), arguments.data());
  std::cerr << "vortex: an agent runs with " << kAgentRunner
            << ", which did not start: " << std::strerror(errno) << "\n";
  return 1;
}

} // namespace

// Catches std::exception and reports it; anything else (a real bug, not a
// user-facing failure) is deliberately left to terminate with a backtrace
// rather than be swallowed into a generic error message.
// NOLINTNEXTLINE(bugprone-exception-escape)
int main(int argc, char *argv[]) {
  argparse::ArgumentParser program("vortex", "0.1.0");
  program.add_description(
      "vortex: runs a script of any Vortex language, with the modules it "
      "imports from any of them");

  program.add_argument("script")
      .help("Source file to run (.vql, .vpl, .vlace, .icn or .vicon, .pl or "
            ".vlog, .vagent), or - for standard input; what follows it is "
            "handed to the script")
      .remaining();

  program.add_argument("-e", "--eval")
      .help("Run this program instead of a file; needs --language")
      .default_value(std::string{});

  program.add_argument("-l", "--language")
      .help("The language of the script, whatever its extension: " +
            xanadu::moduleLanguageNames())
      .default_value(std::string{});

  program.add_argument("-g", "--goal")
      .help("For a Prolog script: the goal to prove and print the answers of. "
            "Without it the script's own `main` is proved")
      .default_value(std::string{});

  xanadu::addLimitArguments(program);
  xanadu::addModuleArguments(program);

  try {
    program.parse_args(argc, argv);
  } catch (const std::exception &err) {
    std::cerr << err.what() << "\n" << program;
    return 1;
  }

  const auto limitOptions = xanadu::limitOptionsOf(program);
  auto started =
      xanadu::startLimits("vortex", limitOptions, std::cout, std::cerr);
  if (started.exitCode) return *started.exitCode;
  const auto &limits = started.limits->get();

  const auto complain = [](const std::string &why) {
    std::cerr << "vortex: " << why << "\n";
    return 1;
  };

  auto words = program.present<std::vector<std::string>>("script").value_or(
      std::vector<std::string>{});
  auto source       = program.get<std::string>("--eval");
  const bool inLine = program.is_used("--eval");
  std::string file;
  if (!inLine) {
    if (words.empty()) {
      std::cerr << program;
      return 1;
    }
    file = words.front();
    words.erase(words.begin());
  }

  std::optional<ModuleLanguage> language;
  if (const auto name = program.get<std::string>("--language"); !name.empty()) {
    language = xanadu::moduleLanguageNamed(name);
    if (!language)
      return complain("no language \"" + name + "\"; it is one of " +
                      xanadu::moduleLanguageNames());
  } else if (!file.empty()) {
    language = xanadu::moduleLanguageOf(file);
  }
  if (!language)
    return complain((inLine ? std::string{"--eval"} : file) +
                    " does not say its language; give --language, one of " +
                    xanadu::moduleLanguageNames());

  const auto moduleOptions = xanadu::moduleOptionsOf(program);
  if (*language == ModuleLanguage::Vagent) {
    if (inLine) return complain("an agent is run from a file");
    return runAgent(argv[0], file, limitOptions, moduleOptions, words);
  }

  if (file == "-") {
    source.assign(std::istreambuf_iterator<char>(std::cin), {});
    xanadu::dropInterpreterLine(source);
  } else if (!inLine) {
    auto read = xanadu::readSourceFile(file);
    if (!read) return complain(read.error());
    source = std::move(*read);
  }

  const auto modules = xanadu::ProgramModules::open(moduleOptions, limits);
  if (!modules) return complain(modules.error());
  modules->worker()->stdlib.setArgs(std::move(words));

  const bool ran = xanadu::runScript(
      {.language = *language,
       .source   = std::move(source),
       .folder   = fs::path(file).parent_path(),
       .goal     = program.get<std::string>("--goal")},
      *modules, limits, {.in = std::cin, .out = std::cout, .err = std::cerr});
  return ran ? 0 : 1;
}
