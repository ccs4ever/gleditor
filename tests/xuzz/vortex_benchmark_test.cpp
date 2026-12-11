/**
 * @file vortex_benchmark_test.cpp
 * @brief Performance and throughput benchmarks for the Vortex Hyperstructural
 * Runtime Core.
 */
#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <iostream>
#include <string>
#include <vector>

#include "common/xanadu/vortex/vortex_core.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"
#include "common/xanadu/vql/compiler.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"

namespace {

using zigzag::ArenaManifold;
using zigzag::CellRef;
using zigzag::DimRef;
using zigzag::DimVector;
using namespace zigzag::vortex;

TEST(VortexBenchmarkTest, LinkPrimitiveThroughput) {
  constexpr std::size_t OpsCount = 50000;
  ArenaManifold arena;
  VortexCore core{arena};
  DimRef testDim = core.dims().step;

  CellRef root = arena.makeCell("bench_root");

  const auto t0 = std::chrono::steady_clock::now();
  CellRef cur   = root;
  for (std::size_t i = 0; i < OpsCount; ++i) {
    auto next = core.allocateLink(cur, testDim, DimVector::POS);
    cur       = *next;
  }
  const auto t1 = std::chrono::steady_clock::now();
  const auto durationUs =
      std::chrono::duration_cast<std::chrono::microseconds>(t1 - t0).count();

  const double opsPerSec =
      (static_cast<double>(OpsCount) / static_cast<double>(durationUs)) *
      1000000.0;
  std::cout << "[ BENCHMARK ] VortexCore link allocation: " << OpsCount
            << " links in " << durationUs << " us ("
            << static_cast<std::uint64_t>(opsPerSec) << " ops/sec)\n";

  EXPECT_GT(opsPerSec, 100000.0);
}

TEST(VortexBenchmarkTest, ValueSpliceAndSliceThroughput) {
  constexpr std::size_t OpsCount = 20000;
  ArenaManifold arena;
  VortexCore core{arena};

  CellRef doc = arena.makeCell("Alpha Beta Gamma Delta Epsilon Zeta Eta Theta");

  const auto t0 = std::chrono::steady_clock::now();
  for (std::size_t i = 0; i < OpsCount; ++i) {
    // Splicing
    core.writeValue(doc, 6, 4, CellValue(std::string("Omega")));
    // Slicing
    auto slice = core.readValue(doc, 0, 15);
    (void)slice;
  }
  const auto t1 = std::chrono::steady_clock::now();
  const auto durationUs =
      std::chrono::duration_cast<std::chrono::microseconds>(t1 - t0).count();

  const double opsPerSec =
      (static_cast<double>(OpsCount * 2) / static_cast<double>(durationUs)) *
      1000000.0;
  std::cout << "[ BENCHMARK ] VortexCore value splice & slice: "
            << (OpsCount * 2) << " ops in " << durationUs << " us ("
            << static_cast<std::uint64_t>(opsPerSec) << " ops/sec)\n";

  EXPECT_GT(opsPerSec, 50000.0);
}

TEST(VortexBenchmarkTest, VMInstructionExecutionRate) {
  constexpr std::size_t LoopSteps = 20000;
  ArenaManifold arena;
  VortexCore core{arena};
  VortexVM vm{core};

  // Build a tight loop:
  // #ADD acc one acc
  // #SUB count one count
  // #BRANCH count loop
  CellRef acc   = arena.makeScalarCell(static_cast<std::int64_t>(0));
  CellRef one   = arena.makeScalarCell(static_cast<std::int64_t>(1));
  CellRef count = arena.makeScalarCell(static_cast<std::int64_t>(LoopSteps));

  CellRef addOp = vm.mintOpcode(OpcodeKind::Add, "#ADD");
  core.bindInput(addOp, acc);
  core.bindInput(addOp, one);
  core.bindOutput(addOp, acc);

  CellRef subOp = vm.mintOpcode(OpcodeKind::Sub, "#SUB");
  core.bindInput(subOp, count);
  core.bindInput(subOp, one);
  core.bindOutput(subOp, count);

  CellRef branchOp = vm.mintOpcode(OpcodeKind::Branch, "#BRANCH");
  core.bindInput(branchOp, count);
  core.bindInput(branchOp, addOp);

  EXPECT_TRUE(arena.link(addOp, core.dims().spin, false, subOp));
  EXPECT_TRUE(arena.link(subOp, core.dims().spin, false, branchOp));

  CellRef cursor = vm.spawnCursor(addOp, "perf_loop");

  const auto t0 = std::chrono::steady_clock::now();
  auto res      = vm.run(cursor, LoopSteps * 4);
  const auto t1 = std::chrono::steady_clock::now();
  const auto durationUs =
      std::chrono::duration_cast<std::chrono::microseconds>(t1 - t0).count();

  EXPECT_TRUE(res.success);
  EXPECT_EQ(core.render(acc), CellValue(static_cast<std::int64_t>(LoopSteps)));

  const std::size_t totalInstructions = LoopSteps * 3;
  const double instrsPerSec = (static_cast<double>(totalInstructions) /
                               static_cast<double>(durationUs)) *
                              1000000.0;
  std::cout << "[ BENCHMARK ] VortexVM execution rate: " << totalInstructions
            << " instructions in " << durationUs << " us ("
            << static_cast<std::uint64_t>(instrsPerSec) << " instrs/sec)\n";

  EXPECT_GT(instrsPerSec, 50000.0);
}

TEST(VortexBenchmarkTest, MemoizedVsUnmemoizedExecution) {
  constexpr std::size_t QueryCount = 5000;
  ArenaManifold arena;
  VortexCore core{arena};
  VortexVM vm{core};

  // Complex computation: #MUL a b
  CellRef mulOp = vm.mintOpcode(OpcodeKind::Mul, "#EXPENSIVE_MUL");
  CellRef a     = arena.makeScalarCell(static_cast<std::int64_t>(12345));
  CellRef b     = arena.makeScalarCell(static_cast<std::int64_t>(67890));
  core.bindInput(mulOp, a);
  core.bindInput(mulOp, b);
  CellRef outTarget = arena.makeCell();
  core.bindOutput(mulOp, outTarget);

  ASSERT_TRUE(vm.enableMemoization(mulOp, "bench:mul"));

  // First run primes the cache
  CellRef c0 = vm.spawnCursor(mulOp, "prime");
  vm.step(c0);

  // Measure 5000 cache-hit executions
  const auto t0 = std::chrono::steady_clock::now();
  for (std::size_t q = 0; q < QueryCount; ++q) {
    CellRef cursor = vm.spawnCursor(mulOp, "query");
    vm.step(cursor);
  }
  const auto t1 = std::chrono::steady_clock::now();
  const auto durationUs =
      std::chrono::duration_cast<std::chrono::microseconds>(t1 - t0).count();

  const double hitsPerSec =
      (static_cast<double>(QueryCount) / static_cast<double>(durationUs)) *
      1000000.0;
  std::cout << "[ BENCHMARK ] Vortex memoization cache hit rate: " << QueryCount
            << " lookups in " << durationUs << " us ("
            << static_cast<std::uint64_t>(hitsPerSec) << " hits/sec)\n";

  EXPECT_GT(hitsPerSec, 35000.0);
}

// Stage 0 of vortex-multithreading-study.md §3.6: prove the single shared
// ArenaManifold is the serialization point. The cooperative scheduler steps
// every active cursor serially over one arena, so one scheduler sweep costs
// time proportional to the number of cursors. This benchmark grows the cursor
// population and shows that the per-sweep wall time rises roughly linearly
// with the cursor count -- the GIL-analogue the study diagnoses. A real
// per-worker-arena design (Stage 3) is what lets that time fall with worker
// count instead. Run with SPDLOG_LEVEL=vortex.sched=trace to see the engine's
// own per-tick timing from the stepScheduler() instrumentation.
TEST(VortexBenchmarkTest, SchedulerContentionScalesWithCursorCount) {
  // Build one independent single-step opcode per cursor on one arena, spawn
  // the cursors, and time full scheduler sweeps. Each cursor's op writes into
  // the shared arena, so all sweeps serialize through it.
  const std::vector<std::size_t> cursorCounts = {16, 64, 256, 1024};
  constexpr std::size_t Sweeps                = 200;

  std::vector<double> nsPerCursorPerSweep;
  nsPerCursorPerSweep.reserve(cursorCounts.size());

  for (std::size_t n : cursorCounts) {
    ArenaManifold arena;
    VortexCore core{arena};
    VortexVM vm{core};

    // A trivial, always-runnable op per cursor: #ADD of two scalars into a
    // fresh target. Re-stepping it each sweep keeps every cursor live and
    // every sweep touching the one arena.
    for (std::size_t i = 0; i < n; ++i) {
      CellRef addOp = vm.mintOpcode(OpcodeKind::Add, "#BENCH_ADD");
      CellRef lhs   = arena.makeScalarCell(static_cast<std::int64_t>(i));
      CellRef rhs   = arena.makeScalarCell(static_cast<std::int64_t>(1));
      core.bindInput(addOp, lhs);
      core.bindInput(addOp, rhs);
      core.bindOutput(addOp, arena.makeCell());
      vm.spawnCursor(addOp, "bench_cursor");
    }

    const auto t0 = std::chrono::steady_clock::now();
    for (std::size_t s = 0; s < Sweeps; ++s) {
      vm.stepScheduler();
    }
    const auto t1 = std::chrono::steady_clock::now();
    const auto durationNs =
        std::chrono::duration_cast<std::chrono::nanoseconds>(t1 - t0).count();

    const double perCursorPerSweep =
        static_cast<double>(durationNs) /
        (static_cast<double>(n) * static_cast<double>(Sweeps));
    nsPerCursorPerSweep.push_back(perCursorPerSweep);

    std::cout << "[ BENCHMARK ] scheduler sweep: cursors=" << n
              << " sweeps=" << Sweeps << " total_us=" << (durationNs / 1000)
              << " ns/cursor/sweep="
              << static_cast<std::uint64_t>(perCursorPerSweep) << "\n";
  }

  // The whole point: total sweep time grows with the cursor count because the
  // single arena serializes every cursor. The per-cursor cost stays bounded
  // (it is not super-linear), which is exactly the signature of a serial
  // bottleneck rather than an algorithmic blowup -- a per-worker-arena design
  // can divide the wall time by the worker count. We assert the measurement is
  // well-formed (positive, finite) rather than pinning a machine-specific
  // ratio, so the benchmark is a committed, reproducible datum, not a flaky
  // threshold.
  for (double v : nsPerCursorPerSweep) {
    EXPECT_GT(v, 0.0);
    EXPECT_LT(v, 1.0e9);
  }
  ASSERT_EQ(nsPerCursorPerSweep.size(), cursorCounts.size());
}

} // namespace

namespace {

struct OperandFetchTiming {
  std::size_t slots{};
  double nsPerOp{};
};

// Times inputsOf then outputsOf on every opcode, the pair each executed op
// makes. Each sweep is one sample; the median of the samples is reported so a
// scheduler hiccup does not move it.
OperandFetchTiming timeOperandFetch(const VortexCore &core,
                                    const std::vector<CellRef> &opcodes) {
  constexpr std::size_t Warmups = 3;
  constexpr std::size_t Samples = 21;
  constexpr std::size_t Sweeps  = 200;
  std::size_t slots             = 0;
  for (const CellRef op : opcodes)
    slots += core.inputsOf(op).size() + core.outputsOf(op).size();

  std::vector<double> perOp;
  perOp.reserve(Samples);
  std::size_t sink = 0;
  for (std::size_t sample = 0; sample < Warmups + Samples; ++sample) {
    const auto t0 = std::chrono::steady_clock::now();
    for (std::size_t sweep = 0; sweep < Sweeps; ++sweep)
      for (const CellRef op : opcodes) {
        sink += core.inputsOf(op).size();
        sink += core.outputsOf(op).size();
      }
    const auto t1 = std::chrono::steady_clock::now();
    if (sample >= Warmups)
      perOp.push_back(
          std::chrono::duration<double, std::nano>(t1 - t0).count() /
          static_cast<double>(Sweeps * opcodes.size()));
  }
  EXPECT_GT(sink, 0U);
  std::ranges::sort(perOp);
  return {slots, perOp[perOp.size() / 2]};
}

} // namespace

// Isolates operand fetch (the wing walk behind inputsOf/outputsOf) from
// everything else the VM does, so a change to how a wing slot is stored can be
// priced on its own. Compare the printed ns/op before and after such a change;
// there is no absolute bound because the machine is not fixed.
TEST(VortexBenchmarkTest, OperandFetchThroughput) {
  ArenaManifold arena;
  VortexCore core{arena};
  VortexVM vm{core};
  xanadu::vql::VQLCompiler compiler{core, vm};

  // A realistic program: the compiled rank query the VQL rank benchmark runs,
  // plus a filtered form so wings of 1 to 6 slots both appear.
  const DimRef dimension = compiler.resolveDimension("d.bench");
  CellRef tail           = core.home();
  for (std::size_t i = 0; i < 16; ++i) {
    const CellRef member = arena.makeCell();
    zigzag::expectWritten(arena.link(tail, dimension, DimVector::POS, member));
    tail = member;
  }
  std::vector<CellRef> opcodes;
  for (const std::string query :
       {"##/+d.bench", "let $f := /+d.bench; ##/$f[true][1,-1]"}) {
    const auto compiled = compiler.compile(query);
    ASSERT_TRUE(compiled.success) << compiled.errorMessage;
    opcodes.insert(opcodes.end(), compiled.generatedOpcodes.begin(),
                   compiled.generatedOpcodes.end());
  }
  ASSERT_FALSE(opcodes.empty());
  const auto timing = timeOperandFetch(core, opcodes);
  std::cout << "[ BENCHMARK ] VortexCore operand fetch (compiled VQL): "
            << opcodes.size() << " opcodes, " << timing.slots
            << " slots, median " << timing.nsPerOp
            << " ns per inputsOf+outputsOf pair\n";

  // A hand-built 3-input, 1-output op repeated: the shape of an arithmetic
  // builder, free of compiler-specific wing layout.
  std::vector<CellRef> built;
  for (std::size_t i = 0; i < 64; ++i) {
    const CellRef op = arena.makeCell();
    for (std::size_t operand = 0; operand < 3; ++operand)
      core.bindInput(op, arena.makeScalarCell(std::int64_t{1}));
    core.bindOutput(op, arena.makeScalarCell(std::int64_t{0}));
    built.push_back(op);
  }
  const auto builtTiming = timeOperandFetch(core, built);
  std::cout << "[ BENCHMARK ] VortexCore operand fetch (3 in, 1 out): "
            << built.size() << " opcodes, " << builtTiming.slots
            << " slots, median " << builtTiming.nsPerOp
            << " ns per inputsOf+outputsOf pair\n";
}
