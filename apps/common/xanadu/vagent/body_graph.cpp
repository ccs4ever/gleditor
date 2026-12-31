#include "common/xanadu/vagent/body_graph.hpp"

#include <algorithm>
#include <iterator>
#include <unordered_set>
#include <utility>

#include "common/xanadu/vortex/opcode_table.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"

namespace xanadu::vagent {

namespace {

using zigzag::CellRef;
using zigzag::Posward;
using zigzag::vortex::OpcodeKind;

/// Whether an op of this kind may run code that is not in the graph it is in.
bool runsOtherCode(const OpcodeKind kind) {
  switch (kind) {
  case OpcodeKind::RunCall:
  case OpcodeKind::ApplyClosure:
  case OpcodeKind::LinkedCall:
  case OpcodeKind::LinkedCallEach:
  case OpcodeKind::LinkedValue:
  case OpcodeKind::Collect:
  case OpcodeKind::HostRequest:
  case OpcodeKind::Force:
  case OpcodeKind::ForceDeep:
  case OpcodeKind::UnifyLazy:
    return true;
  default:
    return false;
  }
}

} // namespace

std::vector<CellRef> reachableOps(const zigzag::vortex::VortexCore &core,
                                  const zigzag::vortex::VortexVM &vm,
                                  std::vector<CellRef> entries) {
  std::vector<CellRef> out;
  std::unordered_set<CellRef> seen;
  while (!entries.empty()) {
    const auto op = entries.back();
    entries.pop_back();
    // An op by registration: a number that is data reads as a kind too.
    if (!vm.hasOpcodeKind(op) || !seen.insert(op).second) continue;
    out.push_back(op);
    if (const auto next = core.arena().linked(op, core.dims().spin, Posward))
      entries.push_back(*next);
    std::ranges::copy(core.inputsOf(op), std::back_inserter(entries));
  }
  return out;
}

std::vector<CellRef> readAfterCalls(const zigzag::vortex::VortexCore &core,
                                    const zigzag::vortex::VortexVM &vm,
                                    const CellRef entry,
                                    const std::set<CellRef> &published,
                                    const std::function<bool(CellRef)> &own,
                                    const std::span<const CellRef> borrowed) {
  const auto &arena   = core.arena();
  const auto &dims    = core.dims();
  const auto masterOf = [&](const CellRef cell) {
    return arena.cloneMaster(cell, dims.clone).value_or(cell);
  };
  std::unordered_set<CellRef> written;
  std::vector<CellRef> after;
  bool calls = false;
  for (const auto op : reachableOps(core, vm, {entry})) {
    const auto kind   = *vm.getOpcodeKind(op);
    const auto inputs = core.inputsOf(op);
    std::ranges::for_each(core.outputsOf(op), [&](const CellRef cell) {
      written.insert(masterOf(cell));
    });
    if (kind == OpcodeKind::Value && inputs.size() >= 4)
      written.insert(masterOf(inputs.front()));
    if (!runsOtherCode(kind)) continue;
    calls = true;
    if (const auto next = arena.linked(op, dims.spin, Posward))
      after.push_back(*next);
    std::ranges::copy(inputs, std::back_inserter(after));
  }
  std::vector<CellRef> out;
  std::unordered_set<CellRef> taken;
  std::unordered_set<CellRef> looked;
  const auto take = [&](const CellRef cell) {
    const auto master = masterOf(cell);
    if (written.contains(master) && own(master) &&
        !published.contains(master) && taken.insert(master).second)
      out.push_back(master);
  };
  // An operand, and the cells of the rank or the term it heads or names: a call
  // reads its arguments from one, and a list, a tuple or a record is made of
  // one.
  const auto takeAll = [&](const CellRef operand) {
    std::vector<CellRef> pending{operand};
    if (const auto named = arena.handleTarget(operand);
        named && arena.contains(*named) && !vm.hasOpcodeKind(*named))
      pending.push_back(*named);
    while (!pending.empty()) {
      const auto cell = pending.back();
      pending.pop_back();
      if (!own(cell) || vm.hasOpcodeKind(cell) || !looked.insert(cell).second)
        continue;
      take(cell);
      if (const auto next = arena.linked(cell, dims.step, Posward))
        pending.push_back(*next);
      if (const auto first = arena.linked(cell, dims.grab, Posward))
        pending.push_back(*first);
    }
  };
  for (const auto op : reachableOps(core, vm, std::move(after)))
    for (const auto input : core.inputsOf(op)) {
      take(input);
      takeAll(input);
    }
  if (calls) std::ranges::for_each(borrowed, take);
  return out;
}

} // namespace xanadu::vagent
