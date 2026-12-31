#include "common/xanadu/vagent/inlang_emitter.hpp"

#include <algorithm>
#include <format>
#include <optional>
#include <ranges>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "common/xanadu/vagent/body_graph.hpp"
#include "common/xanadu/vagent/inlang_stage.hpp"
#include "common/xanadu/vagent/opcode_policy.hpp"
#include "common/xanadu/vagent/r1_ast.hpp"
#include "common/xanadu/vagent/records.hpp"
#include "common/xanadu/zigzag/cell_views.hpp"
#include "common/xanadu/zigzag/dim_vector.hpp"

namespace xanadu::vagent {

namespace {

using zigzag::ArenaManifold;
using zigzag::CellRef;
using zigzag::DimRef;
using zigzag::Negward;
using zigzag::Posward;
using zigzag::vortex::CellReference;
using zigzag::vortex::CellValue;
using zigzag::vortex::OpcodeKind;
using zigzag::vortex::VortexCore;

constexpr InlangStage kEmitter{.module    = "std:compiler:expr_emitter",
                               .file      = "expr_emitter",
                               .entry     = "emit_fragment",
                               .kept      = {},
                               .maxCycles = 200'000'000};

/// What the checker left on the root under @p key.
std::optional<CellRef> rootRecord(ArenaManifold &arena, VortexCore &core,
                                  const CellRef root,
                                  const std::string_view key) {
  const auto record = varsRecord(arena, core, root, key, false);
  return record ? arena.linked(*record, core.dims().values, Posward)
                : std::nullopt;
}

bool rootFlag(ArenaManifold &arena, VortexCore &core, const CellRef root,
              const std::string_view key) {
  const auto cell = rootRecord(arena, core, root, key);
  return !cell || arena.asInt64(*cell).value_or(1) != 0;
}

std::string rootType(ArenaManifold &arena, VortexCore &core,
                     const CellRef root) {
  const auto written = arena.linked(root, core.dims().values, Posward);
  const auto type =
      written ? written : rootRecord(arena, core, root, "result_type");
  return type ? std::string{arena.textOf(*type)} : "Cell";
}

void unlinkBoth(ArenaManifold &arena, const CellRef cell, const DimRef dim,
                const zigzag::DimVector way) {
  if (arena.linked(cell, dim, way))
    zigzag::expectWritten(arena.unlink(cell, dim, way));
}

} // namespace

CellRef inlangDefTable(ArenaManifold &arena, const VortexCore &core,
                       const std::span<const InlangDef> defs) {
  const auto &dims = core.dims();
  const auto table = arena.makeCell();
  auto last        = table;
  for (const auto &def : defs) {
    const auto entry = arena.makeCell(def.name);
    zigzag::expectWritten(arena.link(last, dims.step, Posward, entry));
    zigzag::expectWritten(
        arena.link(entry, dims.values, Posward, arena.makeCell(def.result)));
    zigzag::expectWritten(arena.link(entry, dims.vars, Posward, def.head));
    auto along = dims.grab;
    auto prev  = entry;
    for (const auto &type : def.parameters) {
      const auto cell = arena.makeCell(type);
      zigzag::expectWritten(arena.link(prev, along, Posward, cell));
      prev  = cell;
      along = dims.step;
    }
    last = entry;
  }
  return table;
}

void nameInlangDefs(ArenaManifold &arena, VortexCore &core,
                    const CellRef r1Root, const CellRef table) {
  if (const auto record = varsRecord(arena, core, r1Root, "defs", true))
    zigzag::expectWritten(
        arena.link(*record, core.dims().values, Posward, table));
}

InlangEmitResult runInlangEmitter(
    ArenaManifold &arena, VortexCore &core, zigzag::vortex::VortexVM &vm,
    MetaRuntime &meta, const std::string_view label, const CellRef r1Root,
    const std::optional<CellRef> params, const std::optional<CellRef> head) {
  InlangEmitResult result;
  result.label = std::string(label);
  if (!arena.contains(r1Root) || arena.textOf(r1Root).empty()) {
    result.error = "invalid R1 AST root cell";
    return result;
  }
  const auto &dims = core.dims();
  const bool hasParams =
      params.has_value() && zigzag::present(*params) && arena.contains(*params);

  // Every cell of the body is made after this one.
  const auto before = arena.makeCell();
  std::vector<CellValue> args;
  args.reserve(3);
  args.emplace_back(CellReference{r1Root});
  args.emplace_back(CellReference{hasParams ? *params : r1Root});
  args.emplace_back(static_cast<std::int64_t>(hasParams ? 1 : 0));
  const auto made = runInlangStage(arena, core, vm, meta, kEmitter, args);
  if (!made) {
    result.error = made.error();
    return result;
  }
  if (const auto why = arena.textOf(*made); !why.empty()) {
    result.error =
        std::format("expr_emitter.vagent has no lowering for {}", why);
    result.place = placeOf(arena, core, *made);
    return result;
  }
  std::vector<CellRef> cells;
  if (const auto first = arena.linked(*made, dims.grab, Posward))
    for (const auto named : zigzag::rank(arena, *first, dims.step))
      if (const auto cell = arena.handleTarget(named)) cells.push_back(*cell);
  if (cells.size() != 4) {
    result.error = "expr_emitter.vagent produced no head";
    return result;
  }
  const auto entry = cells[0], output = cells[1], produced = cells[2],
             context = cells[3];

  // The body stands on its own: the emitter's context and its table of names
  // let go of the cells they share with it.
  for (const auto dim :
       {dims.grab, dims.step, dims.name, dims.spin, dims.values, dims.vars})
    unlinkBoth(arena, context, dim, Posward);
  const auto ops = reachableOps(core, vm, {entry});
  // Code that nothing leads to may go on to code that is reached: what follows
  // a loop's body that always fails, say. It is no part of the fragment.
  const std::set reached(ops.begin(), ops.end());
  for (const auto op : ops)
    if (const auto from = arena.linked(op, dims.spin, Negward);
        from && !reached.contains(*from) && vm.hasOpcodeKind(*from))
      zigzag::expectWritten(arena.unlink(*from, dims.spin, Posward));
  // A body that writes is not pure, whatever its tree was marked. A Value of
  // one input copies, and one of four fills a cell: the body's own is no write.
  const bool writes = std::ranges::any_of(ops, [&](const CellRef op) {
    const auto kind = vm.getOpcodeKind(op);
    if (!kind || !vagentImpure(*kind)) return false;
    const auto inputs = core.inputsOf(op);
    if (vagentReadsLink(*kind, inputs.size())) return false;
    if (kind != OpcodeKind::Value) return true;
    return inputs.size() != 1 && (inputs.size() != 4 || inputs[0] <= before);
  });
  for (const auto op : ops)
    for (const auto &operands : {core.inputsOf(op), core.outputsOf(op)})
      for (const auto operand : operands)
        if (operand > before && !vm.hasOpcodeKind(operand))
          unlinkBoth(arena, operand, dims.values, Negward);

  MetaRuntime::FragmentParts parts{
      .label      = result.label,
      .head       = head,
      .entry      = entry,
      .result     = output,
      .produced   = produced,
      .resultType = rootType(arena, core, r1Root),
      .pure       = !writes && rootFlag(arena, core, r1Root, "pure"),
      .closed     = rootFlag(arena, core, r1Root, "closed"),
      .params     = {},
      .refs       = {},
      .locals =
          readAfterCalls(core, vm, entry, {output, produced},
                         [&](const CellRef cell) { return cell > before; })};
  if (hasParams)
    for (const auto param : zigzag::rank(
             arena, arena.linked(*params, dims.grab, Posward).value_or(*params),
             dims.step)) {
      const auto type = arena.linked(param, dims.values, Posward);
      parts.params.push_back(
          {.name = std::string{arena.textOf(param)},
           .type = type ? std::string{arena.textOf(*type)} : "Cell"});
    }
  // The recipe covers the instructions and the body's cells they write: a write
  // to one of these is no effect.
  std::set<CellRef> covered;
  const auto cover = [&](const CellRef cell) {
    if (cell > before && covered.insert(cell).second)
      parts.refs.push_back(
          {.cell = cell, .name = std::nullopt, .role = std::nullopt});
  };
  for (const auto op : ops) {
    cover(op);
    if (const auto inputs = core.inputsOf(op);
        vm.getOpcodeKind(op) == OpcodeKind::Value && inputs.size() == 4)
      cover(inputs.front());
  }

  const auto built = meta.buildFragment(parts);
  if (const auto valid = meta.validate(built); !valid.ok) {
    result.error = std::format("validate failed: {}", valid.detail);
    return result;
  }
  if (const auto registered = meta.registerCode(built); !registered) {
    result.error = std::format("register failed: {}", registered.error());
    return result;
  }
  result.ok   = true;
  result.head = built;
  return result;
}

} // namespace xanadu::vagent
