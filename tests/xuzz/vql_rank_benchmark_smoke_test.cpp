/**
 * @file vql_rank_benchmark_smoke_test.cpp
 * @brief The vql-rank-benchmark tool still compiles and runs a rank query.
 *
 * The tool is not part of any other suite, so a change to the compiler's
 * result convention (Halt is 0-in/0-out; results travel in resultSlots) broke
 * it unnoticed once. This runs the built binary at a tiny size and asserts it
 * reports success with every rank member read back.
 */
#include <gtest/gtest.h>

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <sys/wait.h>

namespace {

namespace fs = std::filesystem;

struct ProcessResult {
  int exitCode{-1};
  std::string output;
};

ProcessResult runBenchmark(const std::string &args) {
  const std::string binary = "./build/vql-rank-benchmark";
  if (!fs::exists(binary))
    return {-1, "vql-rank-benchmark binary not found at " + binary};
  const std::string root = fs::current_path().string();
  const std::string cmd  = "SDL_VIDEODRIVER=offscreen SDL_AUDIODRIVER=dummy "
                           "LIBGL_ALWAYS_SOFTWARE=1 XDG_DATA_HOME=" +
                          root + "/build/xdg/data XDG_CONFIG_HOME=" + root +
                          "/build/xdg/config XDG_CACHE_HOME=" + root +
                          "/build/xdg/cache " + binary + " " + args + " 2>&1";
  FILE *pipe = popen(cmd.c_str(), "r");
  if (pipe == nullptr) return {-1, "Failed to popen: " + cmd};
  ProcessResult result;
  char buffer[256];
  while (fgets(buffer, sizeof(buffer), pipe) != nullptr)
    result.output += buffer;
  const int status = pclose(pipe);
  result.exitCode  = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
  return result;
}

TEST(VqlRankBenchmarkSmokeTest, ARankQueryRunsAndReadsBackEveryMember) {
  const auto run = runBenchmark("--rank-size 8 --repeats 2");
  EXPECT_EQ(run.exitCode, 0) << run.output;
  EXPECT_NE(run.output.find("\"status\":\"success\""), std::string::npos)
      << run.output;
  EXPECT_NE(run.output.find("\"output_count\":8"), std::string::npos)
      << run.output;
  EXPECT_NE(run.output.find("\"repeats_completed\":2"), std::string::npos)
      << run.output;
}

TEST(VqlRankBenchmarkSmokeTest, TheFunctorVariantsRunToo) {
  for (const char *flag : {"--functor", "--annotated"}) {
    const auto run =
        runBenchmark(std::string{"--rank-size 8 --repeats 2 "} + flag);
    EXPECT_EQ(run.exitCode, 0) << flag << ": " << run.output;
    EXPECT_NE(run.output.find("\"output_count\":8"), std::string::npos)
        << flag << ": " << run.output;
  }
}

} // namespace
