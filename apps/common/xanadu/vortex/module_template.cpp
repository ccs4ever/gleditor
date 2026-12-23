/**
 * @file module_template.cpp
 * @brief Inline templates (OAF-19): the template reader and its checks, the
 *        descriptor rules, verify's hook, and the compiler entry
 *        `expandTemplate` (vortex-vql-scalar-extraction.md §3, §4).
 */
#include "common/xanadu/vortex/module_template.hpp"

#include <algorithm>
#include <array>
#include <exception>
#include <ranges>
#include <unordered_map>
#include <unordered_set>

#include "common/xanadu/vortex/module_builder.hpp"
#include "common/xanadu/vortex/module_runtime.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"
#include "common/xanadu/zigzag/cell_views.hpp"

namespace zigzag::vortex::abi {

namespace {

[[nodiscard]] Fault templateFault(const std::string_view name,
                                  const std::string &what) {
  return malformed(RefusalReason::MalformedDescriptor,
                   "template " + std::string{name} + ": " + what);
}

/// A constant of the template: a scalar or text that nothing in it writes.
/// An empty cell, a reference and an extern are not one; they would be a free
/// reference to something the template does not own.
[[nodiscard]] bool isConstant(const ArenaManifold &arena, const CellRef cell) {
  switch (arena.valueKindOf(cell)) {
  case xanadu::ValueKind::Double:
  case xanadu::ValueKind::Bool:
  case xanadu::ValueKind::Int64:
    return true;
  case xanadu::ValueKind::None:
    return !arena.textOf(cell).empty();
  default:
    return false;
  }
}

/// Whether operand @p slot of @p op names a cell by its identity (a handle, a
/// head, a dimension, a cell a program must compute) and so can never be a
/// constant of the template.
[[nodiscard]] bool namesCellByIdentity(const TemplateOp &op,
                                       const std::size_t slot) {
  const auto &row = opcodeInfo(op.kind);
  return operandNamesDimension(op.kind, op.inputs.size(), op.outputs.size(),
                               slot) ||
         groupDimensionOperandAt(op.kind, op.inputs.size(), op.outputs.size(),
                                 slot) ||
         row.handleOperand == slot || row.headOperand == slot ||
         row.computedOperand == slot;
}

/// An Assert whose condition is a constant false: the template refuses there,
/// so no path that completes goes through it.
[[nodiscard]] bool alwaysRefuses(const ArenaManifold &arena,
                                 const TemplateOp &op,
                                 const std::unordered_set<CellRef> &computed) {
  if (op.kind != OpcodeKind::Assert || op.inputs.empty()) return false;
  const CellRef condition = op.inputs.front();
  return !computed.contains(condition) &&
         arena.valueKindOf(condition) == xanadu::ValueKind::Bool &&
         arena.asBool(condition) == false;
}

/// How often a path from an instruction to the end writes one result slot.
struct WriteRange {
  bool completes{false}; ///< some path from here ends without refusing
  int least{0};
  int most{0};
};

} // namespace

Result<TemplateGraph> readTemplate(const VortexVM &vm, const CellRef head,
                                   const std::string_view name) {
  const auto &core  = vm.core();
  const auto &arena = core.arena();
  const auto bad    = [&](const std::string &what) {
    return std::unexpected(templateFault(name, what));
  };
  try {
    if (vm.getOpcodeKind(head) != OpcodeKind::Nop)
      return bad("its entry is not the Nop head that carries its slots");
    TemplateGraph graph{.head = head};
    graph.formals = core.inputsOf(head);
    graph.results = core.outputsOf(head);
    std::unordered_set<CellRef> formals;
    std::unordered_set<CellRef> results;
    for (const CellRef cell : graph.formals)
      if (!formals.insert(cell).second)
        return bad("a formal slot is listed twice");
    for (const CellRef cell : graph.results)
      if (!results.insert(cell).second || formals.contains(cell))
        return bad("a result slot is listed twice or is also a formal");

    // The body is the head's spin chain: layout order.
    std::unordered_map<CellRef, std::size_t> position;
    std::vector<CellRef> chain;
    for (auto next = arena.linked(head, core.dims().spin, DimVector::POS); next;
         next      = arena.linked(*next, core.dims().spin, DimVector::POS)) {
      if (!position.emplace(*next, chain.size()).second)
        return bad("its instruction chain loops");
      chain.push_back(*next);
    }
    if (chain.empty()) return bad("it has no instruction");

    for (std::size_t at = 0; at < chain.size(); ++at) {
      const CellRef cell = chain[at];
      const auto kind    = vm.getOpcodeKind(cell);
      if (!kind)
        return bad("cell " + std::to_string(cell) + " of its chain is no op");
      const auto &row = opcodeInfo(*kind);
      const std::string op =
          "op #" + std::to_string(at) + " " + std::string{row.name};
      if (const auto why = templateRefusal(row))
        return bad(op + " is not legal in a template: " +
                   std::string{templateRefusalName(*why)});
      TemplateOp entry{.cell    = cell,
                       .kind    = *kind,
                       .inputs  = core.inputsOf(cell),
                       .outputs = core.outputsOf(cell),
                       .target  = std::nullopt};
      if (!acceptsOperands(*kind, entry.inputs.size(), entry.outputs.size()))
        return bad(op + " has an operand count its row does not accept");
      if (!core.preconditionsOf(cell).empty() ||
          !core.postconditionsOf(cell).empty())
        return bad(op + " carries a pre- or postcondition");
      for (const CellRef operand : entry.inputs)
        if (core.hasPipeline(operand))
          return bad(op + " carries a parameter pipeline");
      for (const CellRef operand : entry.outputs)
        if (core.hasPipeline(operand))
          return bad(op + " carries a parameter pipeline");
      graph.body.push_back(std::move(entry));
    }
    if (graph.body.back().kind != OpcodeKind::Nop)
      return bad("its last instruction is not the Nop join");

    // A control target is a later cell of the body: forward only, so the
    // control flow is static and every path ends.
    for (std::size_t at = 0; at < graph.body.size(); ++at) {
      auto &op        = graph.body[at];
      const auto &row = opcodeInfo(op.kind);
      if (!row.controlTarget) continue;
      const auto found = position.find(op.inputs[row.controlTarget->operand]);
      if (found == position.end())
        return bad("op #" + std::to_string(at) + " " + std::string{row.name} +
                   " has a control target outside the template");
      if (found->second <= at)
        return bad("op #" + std::to_string(at) + " " + std::string{row.name} +
                   " has a control target that is not a later instruction");
      op.target = found->second;
    }

    // Every operand is a formal, a slot the template writes, or a constant.
    std::unordered_set<CellRef> computed;
    for (const auto &op : graph.body)
      computed.insert(op.outputs.begin(), op.outputs.end());
    std::unordered_set<CellRef> seenPrivate;
    std::unordered_set<CellRef> seenConstant;
    for (std::size_t at = 0; at < graph.body.size(); ++at) {
      const auto &op  = graph.body[at];
      const auto &row = opcodeInfo(op.kind);
      const std::string who =
          "op #" + std::to_string(at) + " " + std::string{row.name};
      for (const CellRef operand : op.outputs) {
        if (formals.contains(operand))
          return bad(who + " writes a formal slot");
        if (!results.contains(operand) && seenPrivate.insert(operand).second)
          graph.privateSlots.push_back(operand);
      }
      for (std::size_t slot = 0; slot < op.inputs.size(); ++slot) {
        if (op.target && row.controlTarget &&
            slot == row.controlTarget->operand)
          continue;
        const CellRef operand = op.inputs[slot];
        if (formals.contains(operand) || computed.contains(operand)) continue;
        if (namesCellByIdentity(op, slot) || !isConstant(arena, operand))
          return bad(who + " reads cell " + std::to_string(operand) +
                     ", a free reference: it is not a formal, a slot the "
                     "template writes, or a constant");
        if (seenConstant.insert(operand).second)
          graph.constants.push_back(operand);
      }
    }

    // Every path that does not refuse writes each result slot exactly once.
    // Control only goes forward, so one pass from the end counts them all.
    const auto count = graph.body.size();
    for (std::size_t slot = 0; slot < graph.results.size(); ++slot) {
      std::vector<WriteRange> range(count);
      for (std::size_t at = count; at-- > 0;) {
        const auto &op = graph.body[at];
        int own        = 0;
        for (const CellRef out : op.outputs)
          if (out == graph.results[slot]) ++own;
        std::vector<std::size_t> onward;
        if (op.kind == OpcodeKind::Jump) {
          onward.push_back(*op.target);
        } else {
          if (at + 1 < count) onward.push_back(at + 1);
          if (op.kind == OpcodeKind::Branch) onward.push_back(*op.target);
        }
        WriteRange here;
        if (alwaysRefuses(arena, op, computed)) {
          here.completes = false;
        } else if (at + 1 == count) {
          here = {.completes = true, .least = 0, .most = 0};
        } else {
          for (const std::size_t next : onward) {
            if (!range[next].completes) continue;
            here.least = here.completes
                             ? std::min(here.least, range[next].least)
                             : range[next].least;
            here.most  = here.completes ? std::max(here.most, range[next].most)
                                        : range[next].most;
            here.completes = true;
          }
        }
        if (here.completes) {
          // Two is already too many, so a larger count is not kept.
          here.least = std::min(here.least + own, 2);
          here.most  = std::min(here.most + own, 2);
        }
        range[at] = here;
      }
      if (!range.front().completes)
        return bad("no path through it ends without refusing");
      if (range.front().least != 1 || range.front().most != 1)
        return bad("result slot " + std::to_string(slot) +
                   " is not written exactly once on every path that does not "
                   "refuse");
    }
    return graph;
  } catch (const std::exception &error) {
    return bad(std::string{"its graph is malformed: "} + error.what());
  }
}

std::optional<std::string>
templateDescriptorFault(const SymbolKind kind,
                        const RoutineDescriptor &routine) {
  if (routine.convention != CallConvention::InlineTemplate) {
    const auto isSlot = [](const auto &port) {
      return port.cls == ParamClass::Slot;
    };
    if (std::ranges::any_of(routine.parameters, isSlot) ||
        std::ranges::any_of(routine.results, isSlot))
      return "a Slot port belongs to an InlineTemplate";
    return std::nullopt;
  }
  if (kind != SymbolKind::Routine) return "an InlineTemplate is a Routine";
  for (const auto &formal : routine.parameters) {
    if (formal.cls != ParamClass::Slot)
      return "every formal of an InlineTemplate is a Slot";
    if (formal.presence != Presence::Required)
      return "every formal of an InlineTemplate is Required";
    if (formal.defaultEntry)
      return "a formal of an InlineTemplate has no default";
  }
  for (const auto &result : routine.results) {
    if (result.cls != ParamClass::Slot)
      return "every result of an InlineTemplate is a Slot";
    if (result.arity != ResultArity::ExactlyOne)
      return "every result of an InlineTemplate is ExactlyOne";
  }
  if (!routine.captures.empty()) return "an InlineTemplate captures nothing";
  if (routine.namedActuals != NamedActuals::Refuse)
    return "an InlineTemplate refuses named actuals";
  if (routine.yield) return "an InlineTemplate has no yield point";
  return std::nullopt;
}

bool namesTemplateEnumerator(const RoutineDescriptor &routine) {
  const auto isSlot = [](const auto &port) {
    return port.cls == ParamClass::Slot;
  };
  return routine.convention == CallConvention::InlineTemplate ||
         std::ranges::any_of(routine.parameters, isSlot) ||
         std::ranges::any_of(routine.results, isSlot);
}

std::optional<Fault> verifyInlineTemplates(const VortexVM &vm,
                                           const CellRef module,
                                           const ModuleInfo &info) {
  const auto &core = vm.core();
  const bool listed =
      std::ranges::any_of(info.extensions, [](const ExtensionRequirement &e) {
        return e.required && e.id == kInlineTemplatesExtension;
      });
  const auto symbols =
      zigzag::rankAfter(core.arena(), module, core.dims().symbols) |
      std::ranges::to<std::vector>();
  for (std::size_t at = 0; at < info.exports.size() && at < symbols.size();
       ++at) {
    const ExportInfo &exported = info.exports[at];
    if (!exported.routine || !namesTemplateEnumerator(*exported.routine))
      continue;
    const std::string name = keyName(exported.key);
    if (!listed)
      return malformed(RefusalReason::MalformedDescriptor,
                       "export " + name +
                           " names InlineTemplate or Slot, which a module "
                           "holds only when it requires " +
                           std::string{kInlineTemplatesExtension});
    if (const auto why =
            templateDescriptorFault(exported.kind, *exported.routine))
      return malformed(RefusalReason::MalformedDescriptor,
                       "export " + name + ": " + *why);
    if (exported.routine->convention != CallConvention::InlineTemplate)
      continue;
    const auto entry = exportEntry(core, symbols[at]);
    if (!entry)
      return malformed(RefusalReason::MalformedDescriptor,
                       "template " + name + " names no entry");
    auto graph = readTemplate(vm, *entry, name);
    if (!graph) return std::move(graph.error());
    if (graph->formals.size() != exported.routine->parameters.size() ||
        graph->results.size() != exported.routine->results.size())
      return malformed(
          RefusalReason::MalformedDescriptor,
          "template " + name + ": its head carries " +
              std::to_string(graph->formals.size()) + " formal and " +
              std::to_string(graph->results.size()) +
              " result slots, and its descriptor names " +
              std::to_string(exported.routine->parameters.size()) + " and " +
              std::to_string(exported.routine->results.size()));
  }
  return std::nullopt;
}

Result<TemplateExpansion>
expandTemplate(const Context &owner, const SymbolHandle tmpl, VortexCore &into,
               const TemplateActuals &actuals) noexcept {
  try {
    auto source = symbolSource(owner, tmpl);
    if (!source) return std::unexpected(std::move(source.error()));
    const auto &worker = workerOf(owner);
    const auto dims    = findModuleDimensions(worker.core);
    if (!dims)
      return std::unexpected(
          fault(FaultKind::Internal, "the context has no module dimensions"));
    auto info = readModuleInfo(worker.vm, *dims, source->module);
    if (!info) return std::unexpected(std::move(info.error()));
    const auto found =
        std::ranges::find(info->exports, source->key, &ExportInfo::key);
    const std::string name = keyName(source->key);
    if (found == info->exports.end() || !found->routine ||
        found->routine->convention != CallConvention::InlineTemplate)
      return std::unexpected(
          fault(FaultKind::Unsupported,
                "export " + name + " is not an InlineTemplate"));
    const RoutineDescriptor &routine = *found->routine;
    if (actuals.operands.size() != routine.parameters.size())
      return std::unexpected(
          refused(RefusalReason::ArityMismatch,
                  "template " + name + " takes " +
                      std::to_string(routine.parameters.size()) +
                      " operand slots, and " +
                      std::to_string(actuals.operands.size()) + " were given"));
    if (actuals.results.size() != routine.results.size())
      return std::unexpected(refused(
          RefusalReason::ArityMismatch,
          "template " + name + " has " +
              std::to_string(routine.results.size()) + " result slots, and " +
              std::to_string(actuals.results.size()) + " were given"));
    auto &destination = into.arena();
    for (const auto list : {actuals.operands, actuals.results})
      for (const CellRef actual : list)
        if (!destination.contains(actual))
          return std::unexpected(
              refused(RefusalReason::WrongValueClass,
                      "an actual slot of template " + name +
                          " is not a cell of the compiler's core"));
    auto graph = readTemplate(worker.vm, source->entry, name);
    if (!graph) return std::unexpected(std::move(graph.error()));

    // Everything is checked; from here on the compiler's core is written.
    const auto &from = worker.arena;
    std::unordered_map<CellRef, CellRef> made;
    for (std::size_t i = 0; i < graph->formals.size(); ++i)
      made.emplace(graph->formals[i], actuals.operands[i]);
    for (std::size_t i = 0; i < graph->results.size(); ++i)
      made.emplace(graph->results[i], actuals.results[i]);
    for (const CellRef cell : graph->privateSlots)
      made.emplace(cell, destination.makeCell());
    // A constant is copied as its kind and bits and its text, so the compiler
    // never holds a cell of the template and two expansions share none.
    const auto copy = [&](const CellRef cell) {
      const auto text = from.textOf(cell);
      const CellRef out =
          text.empty() ? destination.makeCell() : destination.makeCell(text);
      if (const auto slot = from.slot(cell);
          slot && static_cast<xanadu::ValueKind>(slot->valueKind) !=
                      xanadu::ValueKind::None)
        zigzag::expectWritten(destination.setValueBits(
            out, static_cast<xanadu::ValueKind>(slot->valueKind),
            slot->valueBits));
      return out;
    };
    for (const CellRef cell : graph->constants) made.emplace(cell, copy(cell));
    std::vector<CellRef> ops;
    ops.reserve(graph->body.size());
    for (const auto &op : graph->body) {
      // An instruction is its kind's ordinal as an Int64, labelled as its
      // source is; the compiler's VM reads the ordinal.
      const CellRef cell = copy(op.cell);
      zigzag::expectWritten(destination.setValueBits(
          cell, xanadu::ValueKind::Int64,
          static_cast<std::uint64_t>(static_cast<std::int64_t>(op.kind))));
      ops.push_back(cell);
    }
    for (std::size_t at = 0; at < graph->body.size(); ++at) {
      const auto &op  = graph->body[at];
      const auto &row = opcodeInfo(op.kind);
      for (std::size_t slot = 0; slot < op.inputs.size(); ++slot)
        into.bindInput(ops[at], op.target && slot == row.controlTarget->operand
                                    ? ops[*op.target]
                                    : made.at(op.inputs[slot]));
      for (const CellRef out : op.outputs)
        into.bindOutput(ops[at], made.at(out));
      if (at > 0)
        zigzag::expectWritten(destination.link(ops[at - 1], into.dims().spin,
                                               DimVector::POS, ops[at]));
    }
    return TemplateExpansion{.first = ops.front(), .last = ops.back()};
  } catch (const std::exception &error) {
    return std::unexpected(fault(FaultKind::Internal, error.what()));
  }
}

} // namespace zigzag::vortex::abi
