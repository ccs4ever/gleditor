/**
 * @file goal_results.hpp
 * @brief Drives a vicon generator to its end, as the vicon driver does.
 */
#ifndef TESTS_SUPPORT_GOAL_RESULTS_HPP
#define TESTS_SUPPORT_GOAL_RESULTS_HPP

#include <vector>

#include "common/xanadu/vortex/vortex_core.hpp"
#include "common/xanadu/vortex/vortex_stdlib.hpp"

namespace test_support {

/// What the generator at @p entry leaves in @p out at each produce.
inline std::vector<zigzag::vortex::CellValue>
goalResults(zigzag::vortex::VortexCore &core,
            zigzag::vortex::VortexStdLib &stdlib, const zigzag::CellRef entry,
            const zigzag::CellRef out) {
  std::vector<zigzag::vortex::CellValue> results;
  const auto halt = stdlib.goalHaltOp();
  for (auto cursor = stdlib.goalProduce(entry, halt, "test.goal"); cursor;
       cursor      = stdlib.goalResume(*cursor, stdlib.goalFailOp(), halt))
    results.push_back(core.render(out).value());
  return results;
}

} // namespace test_support

#endif // TESTS_SUPPORT_GOAL_RESULTS_HPP
