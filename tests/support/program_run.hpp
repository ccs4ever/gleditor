/**
 * @file program_run.hpp
 * @brief Runs the standalone programs of build/ over a library folder of
 *        modules, for the tests of what each `main` wires up.
 */
#pragma once

#include <gtest/gtest.h>

#include <sys/wait.h>

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>

#include "scratch_dir.hpp"

namespace test_support {

namespace fs = std::filesystem;

struct Ran {
  int exitCode{-1};
  std::string output; ///< stdout and stderr, interleaved
};

/// Runs the standalone programs under build/ as child processes over a
/// library folder of modules.
class ProgramTest : public ::testing::Test {
protected:
  void SetUp() override {
    root_ = scratchDir("programs");
    fs::create_directories(root_ / "data");
    fs::create_directories(library());
  }

  [[nodiscard]] fs::path library() const { return root_ / "library"; }

  /// Writes @p source to @p name under the library folder.
  fs::path add(const std::string_view name, const std::string_view source) {
    const auto file = library() / name;
    fs::create_directories(file.parent_path());
    std::ofstream(file) << source;
    return file;
  }
  /// Runs build/@p program over @p source as a file, with @p options before
  /// it and @p rest after it.
  [[nodiscard]] Ran run(const std::string_view program,
                        const std::string &options, const std::string &source,
                        const std::string &rest = "") const {
    const auto file = root_ / "program";
    std::ofstream(file) << source;
    return command(program, options + " '" + file.string() + "' " + rest);
  }
  /// Runs build/@p program with @p arguments, as a shell reads them, after the
  /// shell lines @p before.
  [[nodiscard]] Ran command(const std::string_view program,
                            const std::string &arguments,
                            const std::string &before = "") const {
    const auto binary = fs::current_path() / "build" / std::string{program};
    if (!fs::exists(binary)) return {-1, binary.string() + " not found"};
    const auto script = root_ / "run.sh";
    {
      std::ofstream out(script);
      out << "export XUZZ_CONFIG='" << (root_ / "config.tsv").string()
          << "' XDG_DATA_HOME='" << (root_ / "data").string()
          << "' XDG_CONFIG_HOME='" << (root_ / "xdg-config").string()
          << "' XDG_CACHE_HOME='" << (root_ / "xdg-cache").string()
          << "' SDL_VIDEODRIVER=offscreen SDL_AUDIODRIVER=dummy "
             "LIBGL_ALWAYS_SOFTWARE=1\nunset XUDU_CONFIG VORTEX_PATH\n"
          << before << "\nexec '" << binary.string() << "' </dev/null "
          << arguments << "\n";
    }
    FILE *pipe = popen(("sh '" + script.string() + "' 2>&1").c_str(), "r");
    if (pipe == nullptr) return {-1, "popen failed"};
    std::string out;
    char buffer[512];
    while (fgets(buffer, sizeof(buffer), pipe) != nullptr) out += buffer;
    const int status = pclose(pipe);
    return {WIFEXITED(status) ? WEXITSTATUS(status) : -1, out};
  }

  [[nodiscard]] std::string fromLibrary() const {
    return "--library '" + library().string() + "'";
  }

  fs::path root_;
};

} // namespace test_support
