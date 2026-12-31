#ifndef COMMON_XANADU_VAGENT_BODY_GRAPH_HPP
#define COMMON_XANADU_VAGENT_BODY_GRAPH_HPP

/// What a finished body's instruction graph says of itself. Both compilers ask:
/// the C++ one of the graphs it emits, and the host of those
/// std:compiler:expr_emitter makes.

#include <functional>
#include <set>
#include <span>
#include <vector>

#include "common/xanadu/vortex/vortex_core.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"

namespace xanadu::vagent {

/// The instructions that can run from @p entries on, each once.
[[nodiscard]] std::vector<zigzag::CellRef>
reachableOps(const zigzag::vortex::VortexCore &core,
             const zigzag::vortex::VortexVM &vm,
             std::vector<zigzag::CellRef> entries);

/// The cells that @p own holds and that the graph from @p entry writes, and
/// reads after an instruction that may run it again, in the order they are
/// first read, but for @p published, which the caller reads. A run of the body
/// inside a run of it must leave these as they were. @p borrowed are cells of
/// the body that code it makes reads: one that may run after such an
/// instruction is among them.
[[nodiscard]] std::vector<zigzag::CellRef>
readAfterCalls(const zigzag::vortex::VortexCore &core,
               const zigzag::vortex::VortexVM &vm, zigzag::CellRef entry,
               const std::set<zigzag::CellRef> &published,
               const std::function<bool(zigzag::CellRef)> &own,
               std::span<const zigzag::CellRef> borrowed = {});

} // namespace xanadu::vagent

#endif // COMMON_XANADU_VAGENT_BODY_GRAPH_HPP
