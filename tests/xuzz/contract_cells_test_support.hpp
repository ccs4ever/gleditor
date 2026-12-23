/**
 * @file contract_cells_test_support.hpp
 * @brief Parses VQL type syntax into the cell tree a contract operand is.
 *
 * Tests spell a contract in VQL because it is short; the VM never sees that
 * text, only the cells these helpers mint.
 */
#ifndef TESTS_XUZZ_CONTRACT_CELLS_TEST_SUPPORT_HPP
#define TESTS_XUZZ_CONTRACT_CELLS_TEST_SUPPORT_HPP

#include <format>
#include <string>
#include <string_view>

#include "common/xanadu/vql/contract_cells.hpp"
#include "common/xanadu/vql/parser.hpp"

namespace contract_test {

inline xanadu::vql::TypeExpr typeOf(const std::string_view syntax) {
  const std::string source =
      std::format("def __contract($value: {}) := $value", syntax);
  const auto query = xanadu::vql::Parser(source).parseQuery();
  return *query.defs.front().params.front().type;
}

inline zigzag::CellRef cellsOf(zigzag::vortex::VortexCore &core,
                               const std::string_view syntax) {
  return xanadu::vql::mintContractCells(core, typeOf(syntax));
}

/// The work a read of the tree at @p root spends, found by asking for the
/// least fuel that suffices: the arena does not report what it has spent.
inline std::size_t readWork(zigzag::ArenaManifold &arena,
                            const zigzag::vortex::VortexCore &core,
                            const zigzag::CellRef root) {
  constexpr std::uint32_t plentyOfCells = 1'000'000'000;
  constexpr std::size_t plentyOfCycles  = 1'000'000;
  for (std::size_t work = 1;; ++work) {
    arena.setExecutionLimits(plentyOfCells, work, plentyOfCycles);
    try {
      (void)xanadu::vql::readContractCells(core, root);
      arena.setExecutionLimits(plentyOfCells, plentyOfCycles, plentyOfCycles);
      return work;
    } catch (const std::runtime_error &) {
    }
  }
}

} // namespace contract_test

#endif // TESTS_XUZZ_CONTRACT_CELLS_TEST_SUPPORT_HPP
