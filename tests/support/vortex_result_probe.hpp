/**
 * @file vortex_result_probe.hpp
 * @brief Test-only result observer for a compiled Vortex graph.
 *
 * A terminal Halt has no operand wing, so a test that needs to read a
 * program's result after exporting and reloading it attaches the result slots
 * to a Nop probe linked after the terminal. Nop's accepted execution forms
 * allow arbitrary wings, and the probe is test scaffolding: it is added after
 * compilation and is never executed, because the VM stops at the Halt.
 */
#ifndef GLEDITOR_TESTS_SUPPORT_VORTEX_RESULT_PROBE_HPP
#define GLEDITOR_TESTS_SUPPORT_VORTEX_RESULT_PROBE_HPP

#include <initializer_list>
#include <optional>
#include <span>

#include "common/xanadu/vortex/opcode_table.hpp"
#include "common/xanadu/vortex/vortex_core.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"

namespace test_support {

/// Attaches @p resultSlots to a Nop linked immediately after @p terminal.
/// Returns the probe, which the caller can find again after a reload by
/// walking the spin chain past the terminal Halt.
inline zigzag::CellRef
attachResultProbe(zigzag::vortex::VortexCore &core,
                  zigzag::vortex::VortexVM &vm, zigzag::CellRef terminal,
                  std::span<const zigzag::CellRef> resultSlots) {
  const auto probe =
      vm.mintOpcode(zigzag::vortex::OpcodeKind::Nop, "#TEST_RESULT_PORTS");
  for (const auto slot : resultSlots) core.bindInput(probe, slot);
  zigzag::expectWritten(core.arena().link(terminal, core.dims().spin,
                                          zigzag::DimVector::POS, probe));
  return probe;
}

/// Initializer-list spelling for the common one-cell probe.
inline zigzag::CellRef
attachResultProbe(zigzag::vortex::VortexCore &core,
                  zigzag::vortex::VortexVM &vm, zigzag::CellRef terminal,
                  const std::initializer_list<zigzag::CellRef> resultSlots) {
  return attachResultProbe(core, vm, terminal,
                           std::span<const zigzag::CellRef>(
                               resultSlots.begin(), resultSlots.size()));
}

/// The probe linked immediately after @p terminal, if it is the one this
/// header attaches (a Nop labelled `#TEST_RESULT_PORTS`).
[[nodiscard]] inline std::optional<zigzag::CellRef>
resultProbeAfter(const zigzag::vortex::VortexCore &core,
                 const zigzag::vortex::VortexVM &vm, zigzag::CellRef terminal) {
  const auto probe =
      core.arena().linked(terminal, core.dims().spin, zigzag::DimVector::POS);
  if (!probe || vm.getOpcodeKind(*probe) != zigzag::vortex::OpcodeKind::Nop)
    return std::nullopt;
  if (core.arena().textOf(*probe) != "#TEST_RESULT_PORTS") return std::nullopt;
  return probe;
}

[[nodiscard]] inline std::optional<zigzag::CellRef>
resultProbeAtEnd(const zigzag::vortex::VortexCore &core,
                 const zigzag::vortex::VortexVM &vm, zigzag::CellRef entry) {
  auto current = entry;
  while (const auto next = core.arena().linked(current, core.dims().spin,
                                               zigzag::DimVector::POS))
    current = *next;
  if (vm.getOpcodeKind(current) != zigzag::vortex::OpcodeKind::Nop)
    return std::nullopt;
  if (core.arena().textOf(current) != "#TEST_RESULT_PORTS") return std::nullopt;
  return current;
}

} // namespace test_support

#endif // GLEDITOR_TESTS_SUPPORT_VORTEX_RESULT_PROBE_HPP