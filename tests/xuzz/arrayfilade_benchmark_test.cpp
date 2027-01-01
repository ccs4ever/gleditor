/**
 * @file arrayfilade_benchmark_test.cpp
 * @brief Performance and asymptotic benchmarks for the True Arrayfilade.
 */
#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <iostream>
#include <limits>
#include <vector>

#include "common/xanadu/enfilade/arrayfilade.hpp"

namespace {

using xanadu::enfilade::ArrayCellEntry;
using xanadu::enfilade::Arrayfilade;
using xanadu::enfilade::Predicate;
using xanadu::enfilade::QueryPlanStats;

TEST(ArrayfiladeBenchmarkTest, Subscripting10000Cells) {
  constexpr std::size_t CellCount = 10000;
  std::vector<ArrayCellEntry> entries{};
  entries.reserve(CellCount);

  for (std::size_t i = 0; i < CellCount; ++i) {
    entries.push_back(ArrayCellEntry::fromDouble(
        static_cast<zigzag::CellRef>(i + 1), static_cast<std::int64_t>(i),
        static_cast<double>(i * 3)));
  }

  const auto filade = Arrayfilade::fromEntries(entries, 1);
  EXPECT_EQ(filade.count(), CellCount);

  constexpr std::size_t QueryCount = 2000;
  std::vector<std::int64_t> queryIndices{};
  queryIndices.reserve(QueryCount);
  for (std::size_t q = 0; q < QueryCount; ++q) {
    queryIndices.push_back(static_cast<std::int64_t>((q * 7919) % CellCount));
  }

  // Each timing is the fastest of several passes: one pass takes about a
  // millisecond, short enough for one interruption to swamp it.
  constexpr int Passes = 5;
  const auto fastestUs = [&](const auto &pass) {
    auto best = std::numeric_limits<std::int64_t>::max();
    for (int p = 0; p < Passes; ++p) {
      const auto start = std::chrono::steady_clock::now();
      pass();
      best = std::min<std::int64_t>(
          best, std::chrono::duration_cast<std::chrono::microseconds>(
                    std::chrono::steady_clock::now() - start)
                    .count());
    }
    return best;
  };

  // 1. Linear Scan Baseline
  std::uint64_t linearMatches = 0;
  const auto linearDurationUs = fastestUs([&] {
    linearMatches = 0;
    for (const auto idx : queryIndices) {
      for (const auto &entry : entries) {
        if (entry.coords[0] == idx) {
          linearMatches++;
          break;
        }
      }
    }
  });

  // 2. Arrayfilade O(log N) Descent
  std::uint64_t filadeMatches = 0;
  const auto filadeDurationUs = fastestUs([&] {
    filadeMatches = 0;
    for (const auto idx : queryIndices) {
      const auto res = filade.subscript1D(idx);
      if (res.has_value()) {
        filadeMatches++;
      }
    }
  });

  EXPECT_EQ(linearMatches, QueryCount);
  EXPECT_EQ(filadeMatches, QueryCount);

  const double speedup =
      static_cast<double>(linearDurationUs) /
      static_cast<double>(std::max<std::int64_t>(1, filadeDurationUs));

  std::cout << "[ BENCHMARK ] Subscripting " << QueryCount
            << " lookups over 10,000 cells:"
            << "\n  Linear scan:       " << linearDurationUs << " us"
            << "\n  Arrayfilade O(log N): " << filadeDurationUs << " us"
            << "\n  Speedup factor:    " << speedup << "x\n";

  // A scan reads about 5,000 cells a lookup, the descent a few nodes. How far
  // apart that puts them depends on the machine: the CI runners measured
  // 4.7x to 9.7x, as the scan is sequential and cache-friendly. The bar
  // catches a descent that stopped beating the scan, not a slower machine.
  EXPECT_GE(speedup, 3.0);
}

TEST(ArrayfiladeBenchmarkTest, O1ReductionVsLinearScan) {
  constexpr std::size_t CellCount = 10000;
  std::vector<ArrayCellEntry> entries{};
  entries.reserve(CellCount);

  for (std::size_t i = 1; i <= CellCount; ++i) {
    entries.push_back(ArrayCellEntry::fromDouble(
        static_cast<zigzag::CellRef>(i), static_cast<std::int64_t>(i - 1),
        static_cast<double>(i)));
  }

  const auto filade = Arrayfilade::fromEntries(entries, 1);

  constexpr std::size_t Iterations = 50000;

  // 1. Linear scan reduction
  const auto t0    = std::chrono::steady_clock::now();
  double linearSum = 0.0;
  for (std::size_t it = 0; it < 100; ++it) {
    for (const auto &c : entries) {
      linearSum += c.numericValue;
    }
  }
  const auto t1 = std::chrono::steady_clock::now();
  const auto linearDurationUs =
      std::chrono::duration_cast<std::chrono::microseconds>(t1 - t0).count();

  // 2. O(1) Arrayfilade root summary reduction
  const auto t2    = std::chrono::steady_clock::now();
  double filadeSum = 0.0;
  for (std::size_t it = 0; it < Iterations; ++it) {
    filadeSum += filade.sum();
  }
  const auto t3 = std::chrono::steady_clock::now();
  const auto filadeDurationUs =
      std::chrono::duration_cast<std::chrono::microseconds>(t3 - t2).count();

  const double perQueryNs = (static_cast<double>(filadeDurationUs) * 1000.0) /
                            static_cast<double>(Iterations);

  std::cout << "[ BENCHMARK ] Parallel Reduction:"
            << "\n  Linear 100 iterations: " << linearDurationUs << " us"
            << "\n  Arrayfilade 50,000 queries: " << filadeDurationUs << " us"
            << "\n  Per-reduction latency: " << perQueryNs << " ns\n";

  EXPECT_GT(linearSum, 0.0);
  EXPECT_GT(filadeSum, 0.0);
  EXPECT_LT(perQueryNs, 50.0); // O(1) memory lookup < 50 ns
}

TEST(ArrayfiladeBenchmarkTest, VQLPredicatePushdownPruning) {
  constexpr std::size_t CellCount = 10000;
  std::vector<ArrayCellEntry> entries{};
  entries.reserve(CellCount);

  for (std::size_t i = 1; i <= CellCount; ++i) {
    entries.push_back(ArrayCellEntry::fromDouble(
        static_cast<zigzag::CellRef>(i), static_cast<std::int64_t>(i - 1),
        static_cast<double>(i)));
  }

  const auto filade = Arrayfilade::fromEntries(entries, 1);

  // Selective query: value > 9,800 (matches 200 / 10,000 cells)
  const auto pred = Predicate::gt(9800.0);

  constexpr std::size_t BenchmarkIterations = 20;

  const auto timeUs = [](const auto &pass) {
    const auto start = std::chrono::steady_clock::now();
    pass();
    return static_cast<std::int64_t>(
        std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now() - start)
            .count());
  };

  // 1. Linear scan
  std::vector<ArrayCellEntry> linearResults{};
  const auto linearPass = [&] {
    for (std::size_t it = 0; it < BenchmarkIterations; ++it) {
      linearResults.clear();
      for (const auto &c : entries) {
        if (pred.matches(c)) {
          linearResults.push_back(c);
        }
      }
    }
  };

  // 2. Query planning with predicate pushdown
  QueryPlanStats stats{};
  std::vector<ArrayCellEntry> plannedResults{};
  const auto plannedPass = [&] {
    for (std::size_t it = 0; it < BenchmarkIterations; ++it) {
      stats          = {};
      plannedResults = filade.planQueryWithStats(pred, stats);
    }
  };

  // Each timing is the fastest of many passes, and the two take turns. A
  // planned pass takes about 50 us, so a few in a row fit inside one slow spell
  // of a shared CI runner, which then counts against the plan alone.
  constexpr int Rounds  = 200;
  auto linearDurationUs = std::numeric_limits<std::int64_t>::max();
  auto planDurationUs   = std::numeric_limits<std::int64_t>::max();
  for (int round = 0; round < Rounds; ++round) {
    linearDurationUs = std::min(linearDurationUs, timeUs(linearPass));
    planDurationUs   = std::min(planDurationUs, timeUs(plannedPass));
  }

  EXPECT_EQ(linearResults.size(), plannedResults.size());
  EXPECT_EQ(plannedResults.size(), 200U);
  EXPECT_GT(stats.subtreesPruned, 0U);

  const double speedup =
      static_cast<double>(linearDurationUs) /
      static_cast<double>(std::max<std::int64_t>(1, planDurationUs));

  std::cout << "[ BENCHMARK ] VQL Predicate Pushdown (val > 9800 on 10k cells):"
            << "\n  Linear scan duration: " << linearDurationUs << " us"
            << "\n  Planned scan duration: " << planDurationUs << " us"
            << "\n  Subtrees examined:   " << stats.subtreesExamined
            << "\n  Subtrees pruned:     " << stats.subtreesPruned
            << "\n  Leaves examined:     " << stats.leavesExamined
            << "\n  Leaves matched:      " << stats.leavesMatched
            << "\n  Planning speedup:    " << speedup << "x\n";

  EXPECT_GT(stats.subtreesPruned, 0U);
  EXPECT_LE(stats.leavesExamined, CellCount / 10);
  EXPECT_GE(speedup, 3.0);
}

} // namespace
