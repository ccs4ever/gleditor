/**
 * @file promote_scaling_benchmark_test.cpp
 * @brief OAF-30 spike: how ArenaManifold's promote() cost grows with the size
 *        of its closure. A reusable measurement, not a gate: every case is
 *        DISABLED_, so run it with
 *        `--gtest_also_run_disabled_tests --gtest_filter='PromoteScaling*'`.
 *
 * `GLEDITOR_PROMOTE_SIZES` is a comma list of cell counts (default
 * `5000,10000,20000,50000`). Two shapes are measured. `PlainChain` promotes a
 * chain of scalar cells along one dimension straight into a fresh store.
 * `ModuleExport` is the path the image gate takes: a module built in a Context
 * and written with exportModule().
 */
#include <gtest/gtest.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <ctime>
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

namespace xanadu {
// Defined in store.cpp on the spike branch only.
extern std::uint64_t spikePutOpSteps, spikeXanadocSteps, spikeLastOpSteps;
extern bool spikeSkipReach, spikeSkipXanadoc;
} // namespace xanadu

namespace zigzag {
// Defined in arena_manifold.cpp on the spike branch only.
extern double promoteSpikeMs[16];
extern std::uint64_t promoteSpikeCount[8];
} // namespace zigzag

namespace zigzag::vortex::abi {
namespace {

/// Thread CPU time in ms: a build arbiter that stops this process does not
/// count, which wall-clock time would.
double cpuMillis() {
  timespec ts{};
  clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts);
  return static_cast<double>(ts.tv_sec) * 1e3 +
         static_cast<double>(ts.tv_nsec) / 1e6;
}

std::vector<std::size_t> sizes() {
  const char *raw = std::getenv("GLEDITOR_PROMOTE_SIZES");
  std::istringstream in(raw != nullptr ? raw : "5000,10000,20000,50000");
  std::vector<std::size_t> out;
  for (std::string part; std::getline(in, part, ',');)
    out.push_back(static_cast<std::size_t>(std::stoull(part)));
  return out;
}

/// Reads GLEDITOR_PROMOTE_SKIP once at load, so the image gate's own
/// DISABLED_ cases can be run with the switches too.
const bool spikeEnvRead = [] {
  const char *skip        = std::getenv("GLEDITOR_PROMOTE_SKIP");
  const std::string flags = skip != nullptr ? skip : "";
  xanadu::spikeSkipReach   = flags.find("reach") != std::string::npos;
  xanadu::spikeSkipXanadoc = flags.find("xanadoc") != std::string::npos;
  return true;
}();

void resetProbe() {
  const char *skip = std::getenv("GLEDITOR_PROMOTE_SKIP");
  const std::string flags = skip != nullptr ? skip : "";
  xanadu::spikeSkipReach   = flags.find("reach") != std::string::npos;
  xanadu::spikeSkipXanadoc = flags.find("xanadoc") != std::string::npos;
  xanadu::spikePutOpSteps = xanadu::spikeXanadocSteps =
      xanadu::spikeLastOpSteps = 0;
  for (auto &ms : promoteSpikeMs) ms = 0;
  for (auto &n : promoteSpikeCount) n = 0;
}

void report(const char *shape, const std::size_t cells, const double wholeMs) {
  const auto *p = promoteSpikeMs;
  std::printf(
      "[promote-scaling] shape=%s cells=%zu total_ms=%.1f | walk=%.1f "
      "classify=%.1f prechecks=%.1f refile=%.1f mint=%.1f labelled=%.1f "
      "cyclic=%.1f lists=%.1f rebuild=%.1f absent=%.1f setlink_pre=%.1f "
      "setlink=%.1f advance=%.1f dimsfile=%.1f | links=%llu order=%llu "
      "putop_steps=%llu xanadoc_steps=%llu lastop_steps=%llu skip=%d%d\n",
      shape, cells, wholeMs, p[0], p[1], p[2], p[3], p[4], p[5], p[6], p[7],
      p[8], p[9], p[14], p[11], p[12], p[13],
      static_cast<unsigned long long>(promoteSpikeCount[1]),
      static_cast<unsigned long long>(promoteSpikeCount[0]),
      static_cast<unsigned long long>(xanadu::spikePutOpSteps),
      static_cast<unsigned long long>(xanadu::spikeXanadocSteps),
      static_cast<unsigned long long>(xanadu::spikeLastOpSteps),
      xanadu::spikeSkipReach ? 1 : 0, xanadu::spikeSkipXanadoc ? 1 : 0);
  std::fflush(stdout);
}

TEST(PromoteScaling, DISABLED_PlainChain) {
  for (const std::size_t cells : sizes()) {
    ArenaManifold arena;
    const DimRef step = arena.makeCell("d.step");
    const CellRef head = arena.makeScalarCell(std::int64_t{1});
    CellRef previous   = head;
    for (std::size_t i = 1; i < cells; ++i) {
      const CellRef cell =
          arena.makeScalarCell(static_cast<std::int64_t>(i % 1000));
      ASSERT_TRUE(arena.link(previous, step, DimVector::POS, cell));
      previous = cell;
    }
    xanadu::Store store;
    auto at = store.sliceGenesis(xanadu::MicroversionId{});
    resetProbe();
    const auto start    = cpuMillis();
    const auto promoted =
        promote(store, at, arena, head,
                PromotionBudget{.maxOps = static_cast<std::uint32_t>(cells + 16)});
    const double ms     = cpuMillis() - start;
    ASSERT_TRUE(promoted.has_value());
    report("plain", cells, ms);
  }
}

TEST(PromoteScaling, DISABLED_ModuleExport) {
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
    resetProbe();
    const auto start    = cpuMillis();
    const auto exported = exportModule(
        f.core, module, store, {.maxClosureCells = limits.moduleMaxClosureCells});
    const double ms     = cpuMillis() - start;
    ASSERT_TRUE(exported) << exported.error().message;
    report("module", cells, ms);
  }
}

/// Whether Chronofilade's binary lifting answers a jump of more than 2^18
/// hops (MaxLiftingPower = 18): the candidate for an O(log depth) ancestor
/// test in Store::putOp has to, because a 199,900-cell module is a chain of
/// about 400,000 operations.
TEST(PromoteScaling, DISABLED_LiftingLimit) {
  xanadu::spikeSkipReach   = true;
  xanadu::spikeSkipXanadoc = true;
  xanadu::Store store;
  auto at = store.sliceGenesis(xanadu::MicroversionId{});
  for (int i = 0; i < 300'000; ++i) at = store.makeCell(at, std::string_view{});
  const auto *chrono = store.chronofilade();
  ASSERT_NE(chrono, nullptr);
  const auto tip   = store.segmentedOps().indexOf(at).value();
  const auto depth = chrono->depth(tip).value();
  for (const std::uint32_t steps : {1000U, 131'072U, 262'143U, 262'144U,
                                    280'000U, 299'000U}) {
    const auto got = chrono->jumpAncestor(tip, steps);
    std::printf("[promote-scaling] lifting tip=%u depth=%u steps=%u "
                "expected=%u got=%u %s\n",
                tip, depth, steps, tip - steps, got.value_or(0),
                got && *got == tip - steps ? "ok" : "WRONG");
  }
  xanadu::spikeSkipReach   = false;
  xanadu::spikeSkipXanadoc = false;
}

} // namespace
} // namespace zigzag::vortex::abi
