/**
 * @file vql_fused_steps_test.cpp
 * @brief Read-only dimension steps of a VQL path run as one nest of loops:
 *        each item goes through every step before the next is read, nothing
 *        between the steps is materialized, and count() at the end counts
 *        without keeping what it counts.
 */
#include <gtest/gtest.h>

#include <cstddef>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "common/xanadu/vql/compiler.hpp"
#include "common/xanadu/vql/execution.hpp"
#include "common/xanadu/vql/vql_engine.hpp"

namespace xanadu::vql {
namespace {
using zigzag::CellRef;
using zigzag::DimVector;

/// Two cells on home's d.a rank, each heading a d.b rank of two, so the
/// walk ##/d.a/d.b meets a1's then a2's.
struct Grid {
  zigzag::ArenaManifold arena;
  zigzag::vortex::VortexCore core{arena};
  MultiStoreCoordinator coordinator{core};
  VQLEngine engine{coordinator};
  zigzag::vortex::VortexVM vm{core};
  const zigzag::DimRef a = coordinator.resolveDimension("d.a");
  const zigzag::DimRef b = coordinator.resolveDimension("d.b");
  const CellRef a1       = arena.makeCell("a1");
  const CellRef a2       = arena.makeCell("a2");
  const CellRef b11      = arena.makeScalarCell(std::int64_t{11});
  const CellRef b12      = arena.makeScalarCell(std::int64_t{12});
  const CellRef b21      = arena.makeScalarCell(std::int64_t{21});
  const CellRef b22      = arena.makeScalarCell(std::int64_t{22});

  Grid() {
    zigzag::expectWritten(arena.link(core.home(), a, DimVector::POS, a1));
    zigzag::expectWritten(arena.link(a1, a, DimVector::POS, a2));
    zigzag::expectWritten(arena.link(a1, b, DimVector::POS, b11));
    zigzag::expectWritten(arena.link(b11, b, DimVector::POS, b12));
    zigzag::expectWritten(arena.link(a2, b, DimVector::POS, b21));
    zigzag::expectWritten(arena.link(b21, b, DimVector::POS, b22));
  }

  /// How many times @p label appears in the compiled program of @p query.
  std::size_t occurrences(const std::string &query,
                          const std::string_view label) {
    VQLCompiler compiler(core, vm);
    const auto result = compiler.compile(query);
    EXPECT_TRUE(result.success) << result.errorMessage;
    if (!result.success || !result.entryOpcode) return 0;
    const std::string dis = compiler.disassemble(*result.entryOpcode, 100'000);
    std::size_t count     = 0;
    for (auto at = dis.find(label); at != std::string::npos;
         at      = dis.find(label, at + label.size()))
      ++count;
    return count;
  }
};

TEST(VQLFusedStepsTest, AWalkOfStepsAnswersInTheStageByStageOrder) {
  Grid g;
  QueryExecutor executor(g.engine, g.vm, {.mode = QueryExecutionMode::Vortex});
  for (const auto &[query, expected] :
       std::vector<std::pair<std::string, std::vector<CellRef>>>{
           {"##/d.a", {g.a1, g.a2}},
           {"##/d.a/d.b", {g.b11, g.b12, g.b21, g.b22}},
           {"##/d.a/d.b[. != 12]", {g.b11, g.b21, g.b22}},
           {"##/d.a[. != \"a1\"]/d.b", {g.b21, g.b22}},
           {"##/d.a/d.b[. > 20]", {g.b21, g.b22}},
           {"##/d.absent/d.b", {}},
       }) {
    SCOPED_TRACE(query);
    const auto result = executor.execute(query);
    ASSERT_TRUE(result) << result.error().message;
    EXPECT_EQ(*result, expected);
  }
}

TEST(VQLFusedStepsTest, StepsAndFiltersShareOneStreamAtTheEnd) {
  // One stream is filled, at the end of the walk; no step or filter between
  // fills one of its own.
  Grid g;
  const std::string query = "##/d.a[. != \"a1\"]/d.b[. > 20]";
  EXPECT_EQ(g.occurrences(query, "#FUSED_YIELD"), 1U);
  EXPECT_EQ(g.occurrences(query, "#STREAM_YIELD"), 0U);
}

TEST(VQLFusedStepsTest, CountAtTheEndOfAWalkKeepsNothing) {
  Grid g;
  QueryExecutor executor(g.engine, g.vm, {.mode = QueryExecutionMode::Vortex});
  for (const auto &[query, expected] :
       std::vector<std::pair<std::string, std::int64_t>>{
           {"##/d.a/d.b/count()", 4},
           {"##/d.a/d.b[. > 20]/count()", 2},
           {"##/d.absent/d.b/count()", 0},
       }) {
    SCOPED_TRACE(query);
    const auto result = executor.execute(query);
    ASSERT_TRUE(result) << result.error().message;
    ASSERT_EQ(result->size(), 1U);
    EXPECT_EQ(g.arena.asInt64(result->front()), expected);
  }
  EXPECT_EQ(g.occurrences("##/d.a/d.b/count()", "#FUSED_YIELD"), 0U);
  EXPECT_EQ(g.occurrences("##/d.a/d.b/count()", "#STREAM_YIELD"), 0U);
}

} // namespace
} // namespace xanadu::vql
