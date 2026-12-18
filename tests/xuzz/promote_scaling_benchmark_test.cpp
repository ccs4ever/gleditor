/**
 * @file promote_scaling_benchmark_test.cpp
 * @brief How ArenaManifold's promote() cost grows with the size of its
 *        closure (design/projects/promote-spike.md). `PlainChainIsLinear` is
 *        a gate (OAF-30); the other two cases are the measuring tool and are
 *        DISABLED_, so run them with
 *        `--gtest_also_run_disabled_tests --gtest_filter='PromoteScaling*'`.
 *
 * `GLEDITOR_PROMOTE_SIZES` is a comma list of cell counts (default
 * `5000,10000,20000,40000`). `PlainChain` promotes a chain of scalar cells
 * along one dimension straight into a fresh store. `ModuleExport` is the path
 * the image gate takes: a module built in a Context and written with
 * exportModule(). Each line reports the thread's CPU time, so a build arbiter
 * that stops the process does not count, the cost per cell, and the growth
 * from the previous size: a linear cost grows by the size ratio, a quadratic
 * one by its square.
 */
#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <limits>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

#include "../support/vortex_abi_fixture.hpp"
#include "common/xanadu/store.hpp"
#include "common/xanadu/vortex/module_builder.hpp"
#include "common/xanadu/vortex/module_descriptor.hpp"
#include "common/xanadu/vortex/module_loader.hpp"
#include "common/xanadu/vortex/module_promotion.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"

namespace zigzag::vortex::abi {
namespace {

[[nodiscard]] double cpuMillis() {
  timespec ts{};
  clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts);
  return static_cast<double>(ts.tv_sec) * 1e3 +
         static_cast<double>(ts.tv_nsec) / 1e6;
}

[[nodiscard]] std::vector<std::size_t> sizes() {
  const char *raw = std::getenv("GLEDITOR_PROMOTE_SIZES");
  std::istringstream in(raw != nullptr ? raw : "5000,10000,20000,40000");
  std::vector<std::size_t> out;
  for (std::string part; std::getline(in, part, ',');)
    out.push_back(static_cast<std::size_t>(std::stoull(part)));
  return out;
}

/// Prints one line per size and remembers the previous one for the growth.
struct Report {
  const char *shape;
  double previousMs{0};
  std::size_t previousCells{0};

  void line(const std::size_t cells, const double ms) {
    const double grew = previousMs > 0 ? ms / previousMs : 0.0;
    const double asked =
        previousCells > 0
            ? static_cast<double>(cells) / static_cast<double>(previousCells)
            : 0.0;
    std::printf("[promote-scaling] shape=%s cells=%zu cpu_ms=%.1f "
                "us_per_cell=%.2f time_x=%.2f for size_x=%.2f\n",
                shape, cells, ms, ms * 1e3 / static_cast<double>(cells), grew,
                asked);
    std::fflush(stdout);
    previousMs    = ms;
    previousCells = cells;
  }
};

/// Promote a chain of @p cells scalar cells into a fresh store and return
/// the thread CPU milliseconds the promote took; nullopt when it failed.
[[nodiscard]] std::optional<double> promotePlainChain(const std::size_t cells) {
  ArenaManifold arena;
  const DimRef step  = arena.makeCell("d.step");
  const CellRef head = arena.makeScalarCell(std::int64_t{1});
  CellRef previous   = head;
  for (std::size_t i = 1; i < cells; ++i) {
    const CellRef cell =
        arena.makeScalarCell(static_cast<std::int64_t>(i % 1000));
    if (!arena.link(previous, step, DimVector::POS, cell)) return std::nullopt;
    previous = cell;
  }
  xanadu::Store store;
  const auto at       = store.sliceGenesis(xanadu::MicroversionId{});
  const double start  = cpuMillis();
  const auto promoted = promote(
      store, at, arena, head,
      PromotionBudget{.maxOps = static_cast<std::uint32_t>(cells + 16)});
  const double ms = cpuMillis() - start;
  if (!promoted.has_value() || promoted->cells.size() != cells + 1)
    return std::nullopt;
  return ms;
}

TEST(PromoteScaling, DISABLED_PlainChain) {
  Report report{.shape = "plain"};
  for (const std::size_t cells : sizes()) {
    const auto ms = promotePlainChain(cells);
    ASSERT_TRUE(ms.has_value()) << cells << " cells";
    report.line(cells, *ms);
  }
}

// promote writes a mint and a link per cell, and each write used to walk the
// chain so far twice (OAF-30), so 4x the cells cost about 16x the time. A
// ratio of CPU times stays true under load where an absolute time would not;
// linear growth gives about 4 (3.6 to 4.2 measured), the old code 16 or more.
// The best of three runs per size keeps one slow run from deciding it.
TEST(PromoteScaling, PlainChainIsLinear) {
  constexpr std::size_t small = 20'000;
  constexpr std::size_t large = 4 * small;
  const auto best             = [](const std::size_t cells) {
    double least = std::numeric_limits<double>::max();
    for (int run = 0; run < 3; ++run) {
      const auto ms = promotePlainChain(cells);
      EXPECT_TRUE(ms.has_value()) << cells << " cells";
      if (!ms) return std::numeric_limits<double>::max();
      least = std::min(least, *ms);
    }
    return least;
  };
  const double ratio = best(large) / best(small);
  std::printf("[promote-scaling] 4x cells (%zu to %zu) cost x%.2f\n", small,
              large, ratio);
  EXPECT_LT(ratio, 8.0);
}

TEST(PromoteScaling, DISABLED_ModuleExport) {
  Report report{.shape = "module"};
  for (const std::size_t cells : sizes()) {
    const RuntimeLimits limits{.moduleMaxClosureCells = 250'000,
                               .callMaxCells          = 4'000'000};
    test_support::AbiFixture f(limits);
    const std::string path = "bench:promote" + std::to_string(cells);
    auto b                 = ModuleBuilder::create(f.core, path, "1").value();
    const CellRef hd       = f.arena.makeScalarCell(std::int64_t{1});
    CellRef previous       = hd;
    for (std::size_t i = 1; i < cells; ++i) {
      const CellRef cell =
          f.arena.makeScalarCell(static_cast<std::int64_t>(i % 1000));
      ASSERT_TRUE(
          f.arena.link(previous, f.core.dims().step, DimVector::POS, cell));
      previous = cell;
    }
    const CellRef value = f.arena.makeScalarCell(std::int64_t{7});
    const CellRef out   = f.arena.makeCell();
    const CellRef add   = f.vm.mintOpcode(OpcodeKind::Add, "#ADD");
    const CellRef halt  = f.vm.mintOpcode(OpcodeKind::Halt, "#HALT");
    f.core.bindInput(add, value);
    f.core.bindInput(add, value);
    f.core.bindOutput(add, out);
    ASSERT_TRUE(f.arena.link(add, f.core.dims().spin, DimVector::POS, halt));
    const auto def = b.addDefinition(add).value();
    ASSERT_TRUE(b.addOp(add));
    ASSERT_TRUE(b.addOp(halt));
    ASSERT_TRUE(b.addExport({.key        = std::string{"f"},
                             .kind       = SymbolKind::Routine,
                             .definition = def,
                             .routine    = RoutineDescriptor{
                                    .convention = CallConvention::WingRoutine}}));
    // The chain is a Data export, so the closure holds all of it.
    ASSERT_TRUE(b.addExport({.key        = std::string{"data"},
                             .kind       = SymbolKind::Data,
                             .definition = b.addDefinition(hd).value()}));
    const auto made = b.finish(*f.context, {});
    ASSERT_TRUE(made) << made.error().message;
    const std::vector<ModuleHandle> modules{*made};
    const auto done = f.context->publish(std::nullopt, modules, {});
    ASSERT_TRUE(done) << done.error().message;
    const auto id = f.context->lookup(done->set, path).value();
    const auto module =
        findModuleById(f.core, findModuleDimensions(f.core).value(), id)
            .value();

    xanadu::Store store;
    const double start = cpuMillis();
    const auto exported =
        exportModule(f.core, module, store,
                     {.maxClosureCells = limits.moduleMaxClosureCells});
    const double ms = cpuMillis() - start;
    ASSERT_TRUE(exported) << exported.error().message;
    report.line(cells, ms);
  }
}

} // namespace
} // namespace zigzag::vortex::abi
