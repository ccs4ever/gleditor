/**
 * @file mesh_cycles_test.cpp
 * @brief A mesh job's cycle budget is the VM's own count in every language and
 *        in a sealed artifact: over every run the job takes, and every agent it
 *        starts (design/vortex-module-abi.md §7.8).
 */
#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <ostream>
#include <string>
#include <string_view>

#include "common/xanadu/frontend_runner.hpp"
#include "common/xanadu/vortex/mesh_evaluator.hpp"

namespace zigzag::vortex::mesh {
namespace {

using ::testing::HasSubstr;

constexpr EvaluationBudget roomy{.maxCycles      = 10'000'000,
                                 .maxCells       = 5'000'000,
                                 .maxSolutions   = 1'000,
                                 .maxOutputBytes = 10'000'000};

struct Job {
  std::string_view name;
  Frontend language;
  std::string source;

  friend void PrintTo(const Job &job, std::ostream *out) { *out << job.name; }
};

/// @p steps additions in a row, sealed; without a count, one that goes on to
/// itself for ever.
std::string sealed(const std::optional<std::size_t> steps) {
  VortexProgram program;
  const std::size_t count = steps.value_or(1);
  program.cells.resize(count + 3);
  program.cells[0].value = CellValue{std::int64_t{1}};
  program.cells[1].value = CellValue{std::int64_t{2}};
  for (std::size_t i = 0; i < count; ++i) {
    std::optional<std::size_t> next;
    if (!steps)
      next = 3;
    else if (i + 1 < count)
      next = i + 4;
    program.instructions.push_back({.cell    = i + 3,
                                    .opcode  = OpcodeKind::Add,
                                    .inputs  = {0, 1},
                                    .outputs = {2},
                                    .next    = next});
  }
  program.entry   = 3;
  program.outputs = {{.cell = 2}};
  return sealVortexProgram(program).value();
}

std::expected<EvaluatedValue, std::string> run(const Job &job,
                                               const std::size_t cycles) {
  auto budget      = roomy;
  budget.maxCycles = cycles;
  return xanadu::frontend_runner::evaluate(job.language, job.source, budget);
}

class MeshCyclesTest : public ::testing::TestWithParam<Job> {};

/// However much arena work a cycle does, a job passes on what it costs and is
/// stopped one cycle short of that.
TEST_P(MeshCyclesTest, TheBudgetIsWhatTheVmCounts) {
  const auto measured = run(GetParam(), roomy.maxCycles);
  ASSERT_TRUE(measured) << measured.error();
  const auto cycles =
      roomy.maxCycles - measured->context->vm.cycleAllowance()->left;
  ASSERT_GT(cycles, 1U);
  const auto fits = run(GetParam(), cycles);
  EXPECT_TRUE(fits) << cycles << ": " << fits.error();
  const auto stopped = run(GetParam(), cycles - 1);
  ASSERT_FALSE(stopped) << cycles;
  EXPECT_THAT(stopped.error(), HasSubstr("cycle"));
}

INSTANTIATE_TEST_SUITE_P(
    Jobs, MeshCyclesTest,
    ::testing::Values(
        Job{"Sealed", Frontend::Vortex, sealed(100)},
        Job{"Vpl", Frontend::Vpl, "2 + 3 + 4 + 5"},
        Job{"Vquery", Frontend::Vquery,
            "let $f := \\($n) $n + 1; return $f($f(3))"},
        Job{"Vprolog", Frontend::Vprolog,
            "cnt(0).\ncnt(N) :- N > 0, M is N - 1, cnt(M).\n?- cnt(20).\n"},
        // Each query is a run of its own, and so is each part of a lazy list.
        Job{"VprologQueries", Frontend::Vprolog,
            "p(1).\np(2).\n?- p(X).\n?- p(Y).\n"},
        Job{"VlaceLoop", Frontend::Vlace,
            "count n acc = if n == 0 then acc else count (n - 1) (acc + 1);\n"
            "count 300 0"},
        Job{"VlaceList", Frontend::Vlace,
            "from n = n : from (n + 1);\n"
            "upTo n xs = if n == 0 then [] else (case xs of [] => [] ; "
            "(y : ys) => y : upTo (n - 1) ys);\nupTo 100 (from 1)"},
        Job{"Vicon", Frontend::Vicon, "(1 to 20) * 2\n"},
        Job{"Vagent", Frontend::Vagent,
            "module app:sum\nagent Sum {\n  var total: Int := 0\n"
            "  on Initialize { total := 1 + 2 + 3 }\n}\n"}),
    [](const auto &info) { return std::string{info.param.name}; });

/// A budget the old count, arena work, would have spent long before.
TEST(MeshCyclesTest, AnEndlessJobStopsOnItsCycles) {
  const Job jobs[]{
      {"Sealed", Frontend::Vortex, sealed(std::nullopt)},
      {"Vprolog", Frontend::Vprolog, "p :- p.\n?- p.\n"},
      {"Vicon", Frontend::Vicon, "(1 to 100000000) > 100000000\n"},
      {"Vlace", Frontend::Vlace, "spin n = spin (n + 1);\nspin 0"},
  };
  for (const auto &job : jobs) {
    const auto stopped = run(job, 20'000);
    ASSERT_FALSE(stopped) << job.name;
    EXPECT_THAT(stopped.error(), HasSubstr("cycle")) << job.name;
  }
}

} // namespace
} // namespace zigzag::vortex::mesh
