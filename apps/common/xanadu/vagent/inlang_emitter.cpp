#include "common/xanadu/vagent/inlang_emitter.hpp"

#include <algorithm>
#include <format>
#include <optional>
#include <ranges>
#include <set>
#include <string>
#include <string_view>
#include <utility>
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
  // What a handler tests or does gives no value that is read.
  if (rootRecord(arena, core, root, "place")) return "()";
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

/// The cells that @p note refers to, in order.
std::vector<CellRef> notedCells(ArenaManifold &arena, const VortexCore &core,
                                const CellRef note) {
  std::vector<CellRef> cells;
  if (const auto first = arena.linked(note, core.dims().grab, Posward))
    for (const auto named : zigzag::rank(arena, *first, core.dims().step))
      if (const auto cell = arena.handleTarget(named)) cells.push_back(*cell);
  return cells;
}

/// The lazy value that lower_delay of the emitter noted in @p note, with a
/// frame for its body.
std::expected<PendingDelay, std::string> readDelay(ArenaManifold &arena,
                                                   VortexCore &core,
                                                   zigzag::vortex::VortexVM &vm,
                                                   const CellRef note) {
  const auto &dims = core.dims();
  const auto cells = notedCells(arena, core, note);
  if (cells.size() != 4)
    return std::unexpected("expr_emitter.vagent made no code of a lazy value");
  const auto frame = vm.reserveFrameDescriptor();
  if (!frame) return std::unexpected("lazy: " + frame.error().message);
  PendingDelay made{.frame   = *frame,
                    .entry   = cells[3],
                    .out     = cells[2],
                    .create  = cells[1],
                    .open    = cells[3],
                    .streams = {},
                    .ports   = {}};
  readPlace(arena, core, note, made.loc);
  core.bindInput(cells[0], *frame);
  const auto held = [&](const CellRef name, const DimRef dim) {
    const auto ref = arena.linked(name, dim, Posward);
    return ref ? arena.handleTarget(*ref) : std::nullopt;
  };
  if (const auto names = arena.linked(note, dims.spin, Posward))
    for (const auto name : zigzag::rankAfter(arena, *names, dims.step)) {
      const auto port   = held(name, dims.vars);
      const auto stream = held(name, dims.name);
      if (!port || !stream)
        return std::unexpected("expr_emitter.vagent lost a lazy value's name");
      made.ports.push_back(*port);
      made.streams.push_back(*stream);
    }
  return made;
}

/// One head to build: the body's own, or that of a code literal in it.
struct EmittedCode {
  std::string label;
  CellRef root; ///< the node that says what the checker found
  std::optional<CellRef> params;
  std::optional<CellRef> head;
  CellRef entry;
  CellRef output;
  CellRef produced;
  /// Its cells were made after `from` and, for a literal's, before `till`.
  CellRef from;
  std::optional<CellRef> till;
  std::vector<CellRef> ops{};
  std::vector<CellRef> borrowed{}; ///< of the bodies around it
};

/// Builds and registers the heads of @p codes, each after those inside it.
/// @p shared are the cells that all of them use and none owns.
std::expected<void, std::string> buildHeads(ArenaManifold &arena,
                                            VortexCore &core,
                                            zigzag::vortex::VortexVM &vm,
                                            MetaRuntime &meta,
                                            std::vector<EmittedCode> &codes,
                                            const std::set<CellRef> &shared) {
  const auto &dims  = core.dims();
  const auto within = [](const EmittedCode &code, const CellRef cell) {
    return cell > code.from && (!code.till || cell < *code.till);
  };
  for (std::size_t i = 0; i < codes.size(); ++i) {
    auto &code     = codes[i];
    const auto own = [&](const CellRef cell) {
      return within(code, cell) &&
             std::ranges::none_of(codes | std::views::take(i),
                                  [&](const EmittedCode &inner) {
                                    return within(code, inner.from) &&
                                           within(inner, cell);
                                  });
    };
    // What the code in it reads of its cells, and of those around both.
    std::vector<CellRef> lent;
    for (const auto &inner : codes | std::views::take(i))
      if (within(code, inner.from))
        for (const auto cell : inner.borrowed)
          (own(cell) ? lent : code.borrowed).push_back(cell);

    code.ops = reachableOps(core, vm, {code.entry});
    // Code that nothing leads to may go on to code that is reached: what
    // follows a loop's body that always fails, say. It is no part of the
    // fragment.
    const std::set reached(code.ops.begin(), code.ops.end());
    for (const auto op : code.ops)
      if (const auto from = arena.linked(op, dims.spin, Negward);
          from && !reached.contains(*from) && vm.hasOpcodeKind(*from))
        zigzag::expectWritten(arena.unlink(*from, dims.spin, Posward));
    // A body that writes is not pure, whatever its tree was marked. A Value of
    // one input copies, and one of four fills a cell: the body's own is no
    // write.
    const bool writes =
        std::ranges::any_of(code.ops, [&](const CellRef op) {
          const auto kind = vm.getOpcodeKind(op);
          if (!kind || !vagentImpure(*kind)) return false;
          const auto inputs = core.inputsOf(op);
          if (vagentReadsLink(*kind, inputs.size())) return false;
          if (kind != OpcodeKind::Value) return true;
          return inputs.size() != 1 &&
                 (inputs.size() != 4 || !own(inputs.front()));
        });
    for (const auto op : code.ops)
      for (const auto &operands : {core.inputsOf(op), core.outputsOf(op)})
        for (const auto operand : operands) {
          if (vm.hasOpcodeKind(operand)) continue;
          if (operand > codes.back().from)
            unlinkBoth(arena, operand, dims.values, Negward);
          if (code.till && operand > codes.back().from &&
              !within(code, operand) && !shared.contains(operand))
            code.borrowed.push_back(operand);
        }

    MetaRuntime::FragmentParts parts{
        .label      = code.label,
        .head       = code.head,
        .entry      = code.entry,
        .result     = code.output,
        .produced   = code.produced,
        .resultType = {},
        .pure       = !writes && rootFlag(arena, core, code.root, "pure"),
        .closed     = code.till ? code.borrowed.empty()
                                : rootFlag(arena, core, code.root, "closed"),
        .params     = {},
        .refs       = {},
        .locals     = readAfterCalls(core, vm, code.entry,
                                     {code.output, code.produced}, own, lent)};
    if (code.till) {
      const auto gives = rootRecord(arena, core, code.root, "result_type");
      parts.resultType = gives ? std::string{arena.textOf(*gives)} : "Cell";
      if (const auto first = arena.linked(code.root, dims.grab, Posward))
        for (const auto param : zigzag::rank(arena, *first, dims.step)) {
          if (arena.textOf(param) != "param") break;
          const auto name = arena.linked(param, dims.name, Posward);
          const auto type = arena.linked(param, dims.values, Posward);
          parts.params.push_back(
              {.name = name ? std::string{arena.textOf(*name)} : "",
               .type = type ? std::string{arena.textOf(*type)} : "Cell"});
        }
    } else {
      parts.resultType = rootType(arena, core, code.root);
      if (code.params)
        for (const auto param : zigzag::rank(
                 arena,
                 arena.linked(*code.params, dims.grab, Posward)
                     .value_or(*code.params),
                 dims.step)) {
          const auto type = arena.linked(param, dims.values, Posward);
          parts.params.push_back(
              {.name = std::string{arena.textOf(param)},
               .type = type ? std::string{arena.textOf(*type)} : "Cell"});
        }
    }
    // The recipe covers the instructions and the body's cells they write: a
    // write to one of these is no effect.
    std::set<CellRef> covered;
    const auto cover = [&](const CellRef cell) {
      if (own(cell) && covered.insert(cell).second)
        parts.refs.push_back(
            {.cell = cell, .name = std::nullopt, .role = std::nullopt});
    };
    for (const auto op : code.ops) {
      cover(op);
      if (const auto inputs = core.inputsOf(op);
          vm.getOpcodeKind(op) == OpcodeKind::Value && inputs.size() == 4)
        cover(inputs.front());
    }

    code.head = meta.buildFragment(parts);
    if (const auto valid = meta.validate(*code.head, {.compiled = true});
        !valid.ok)
      return std::unexpected(std::format("validate failed: {}", valid.detail));
    if (const auto registered = meta.registerCode(*code.head, true);
        !registered)
      return std::unexpected(
          std::format("register failed: {}", registered.error()));
  }
  return {};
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
  const auto cells = notedCells(arena, core, *made);
  if (cells.size() != 4) {
    result.error = "expr_emitter.vagent produced no head";
    return result;
  }
  const auto context = cells[3];

  // What the emitter noted of each code literal, the inner ones first.
  std::vector<EmittedCode> codes;
  const auto noteDim = core.findOrMintDimension(kRecordKeyDimName);
  for (const auto note : zigzag::rankAfter(arena, context, noteDim)) {
    if (arena.textOf(note) == "def") {
      const auto create = notedCells(arena, core, note);
      const auto name   = arena.linked(note, dims.name, Posward);
      if (create.size() != 1 || !name) {
        result.error = "expr_emitter.vagent made no code of a function";
        return result;
      }
      auto &made = result.functions.emplace_back(
          std::string{arena.textOf(*name)}, create.front());
      readPlace(arena, core, note, made.loc);
      continue;
    }
    if (const auto kind = arena.textOf(note);
        kind == "link" || kind == "import" || kind == "list") {
      const auto text = [&](const DimRef dim) {
        const auto held = arena.linked(note, dim, Posward);
        return held ? std::string{arena.textOf(*held)} : std::string{};
      };
      const auto cell = notedCells(arena, core, note);
      const auto with = arena.linked(note, dims.values, Posward);
      if (cell.size() != 1) {
        result.error = "expr_emitter.vagent made no code of a linked call";
        return result;
      }
      auto &made = result.links.emplace_back(
          std::string{kind}, text(dims.name), cell.front(), text(dims.values),
          text(dims.vars), with ? arena.handleTarget(*with) : std::nullopt);
      readPlace(arena, core, note, made.loc);
      continue;
    }
    if (arena.textOf(note) == "lazy") {
      auto delay = readDelay(arena, core, vm, note);
      if (!delay) {
        result.error = delay.error();
        return result;
      }
      result.delays.push_back(std::move(*delay));
      continue;
    }
    const auto held = notedCells(arena, core, note);
    if (held.size() != 6) {
      result.error = "expr_emitter.vagent made no code of a literal";
      return result;
    }
    const auto named = rootRecord(arena, core, held[0], "label");
    codes.push_back(
        {.label    = named ? std::string{arena.textOf(*named)}
                           : std::format("{}:{}+o{}", label,
                                         placeOf(arena, core, held[0]),
                                         codes.size()),
         .root     = held[0],
         .params   = std::nullopt,
         .head     = held[2],
         .entry    = held[3],
         .output   = held[4],
         .produced = held[5],
         .from     = held[1],
         .till     = note});
  }
  codes.push_back({.label    = result.label,
                   .root     = r1Root,
                   .params   = hasParams ? params : std::nullopt,
                   .head     = head,
                   .entry    = cells[0],
                   .output   = cells[1],
                   .produced = cells[2],
                   .from     = before,
                   .till     = std::nullopt});

  // The body stands on its own: the emitter's context and its table of names
  // let go of the cells they share with it.
  std::set<CellRef> shared;
  for (const auto dim : {dims.grab, dims.step, dims.name, dims.spin})
    if (const auto cell = arena.linked(context, dim, Posward))
      shared.insert(*cell);
  for (const auto dim : {dims.grab, dims.step, dims.name, dims.spin,
                         dims.values, dims.vars, noteDim})
    unlinkBoth(arena, context, dim, Posward);
  // The bodies of lazy values stand apart, so they let go of the tree here.
  for (const auto &delay : result.delays)
    for (const auto op : reachableOps(core, vm, {delay.entry}))
      for (const auto &operands : {core.inputsOf(op), core.outputsOf(op)})
        for (const auto operand : operands)
          if (!vm.hasOpcodeKind(operand) && operand > before)
            unlinkBoth(arena, operand, dims.values, Negward);
  if (const auto built = buildHeads(arena, core, vm, meta, codes, shared);
      !built) {
    result.error = built.error();
    return result;
  }
  for (const auto &code : codes | std::views::take(codes.size() - 1))
    result.nested.push_back(*code.head);
  result.ok   = true;
  result.head = *codes.back().head;
  return result;
}

} // namespace xanadu::vagent
