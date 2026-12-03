/**
 * @file vql_program_dimensions_test.cpp
 * @brief A dimension a query names stays named after the query's program is
 * released (vm-restoration-coordinator-plan.md, "ProgramArea dimensions").
 *
 * The arena counts only the dimensions it minted itself; the core files its
 * own as cells on d.dims, which a release takes with the rest of the program.
 */
#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <string>

#include "common/xanadu/vortex/vortex_vm.hpp"
#include "common/xanadu/vql/execution.hpp"
#include "common/xanadu/vql/vql_engine.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"

namespace {

using xanadu::vql::QueryExecutor;
using xanadu::vql::VQLEngine;

struct VQLProgramDimensionsTest : testing::Test {
  zigzag::ArenaManifold arena;
  VQLEngine engine{arena};
  zigzag::vortex::VortexVM vm{engine.core()};
  QueryExecutor executor{engine, vm};

  [[nodiscard]] bool filed(const std::string &name) const {
    return engine.core().findDimension(name).has_value();
  }
};

// A dimension a read names is filed on the core while the query compiles. The
// executor's contract is that a dimension the run named is a name the session
// keeps, whichever side minted it.
TEST_F(VQLProgramDimensionsTest, ADimensionAReadNamesIsStillFiledAfterwards) {
  ASSERT_FALSE(filed("d.novel"));
  const auto read = executor.execute("##/+d.novel/value()");
  ASSERT_TRUE(read) << read.error().message;
  EXPECT_TRUE(filed("d.novel"));
  EXPECT_TRUE(executor.programRetainedBecause().has_value());
  EXPECT_EQ(arena.outstandingMarks(), 0u);
}

// One name is one dimension however often it is named: repeating the query
// neither files it twice nor moves it.
TEST_F(VQLProgramDimensionsTest, NamingItAgainFilesNothingNew) {
  ASSERT_TRUE(executor.execute("##/+d.novel/value()"));
  const auto first = engine.core().findDimension("d.novel");
  ASSERT_TRUE(first.has_value());
  const auto marks = arena.cellCount();
  ASSERT_TRUE(executor.execute("##/+d.novel/value()"));
  EXPECT_EQ(engine.core().findDimension("d.novel"), first);
  EXPECT_EQ(arena.cellCount(), marks);
}

} // namespace
