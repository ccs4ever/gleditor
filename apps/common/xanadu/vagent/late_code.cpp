#include "common/xanadu/vagent/late_code.hpp"

#include <algorithm>
#include <array>
#include <iterator>
#include <optional>
#include <span>
#include <string>
#include <unordered_set>
#include <utility>

#include "common/xanadu/vagent/kept_values.hpp"
#include "common/xanadu/vortex/function_value.hpp"
#include "common/xanadu/vortex/lazy_value.hpp"

namespace xanadu::vagent {

namespace {

using zigzag::CellRef;
using zigzag::vortex::OpcodeKind;
using zigzag::vortex::VortexCore;
using zigzag::vortex::VortexVM;

/// Whether a value of @p type is held as a reference to its cell.
bool heldByReference(const Type &type) {
  if (isFunctionType(type) || type == Type{"Cell", {}}) return true;
  if (type.arguments.size() != 1) return false;
  const auto &of = type.arguments.front();
  if (type.name == "Lazy") return heldByReference(of);
  // A [Cell] is a rank of its own.
  return type.name == "Code" || (type.name == "List" && of != Type{"Cell", {}});
}

/// The cells that code writes: every op's outputs, and the ones it writes the
/// content of, which have to be there.
struct ReachedCells {
  std::vector<CellRef> written;
  std::vector<CellRef> opened;
};

/// The cells of every op the code at @p entry can reach, through the defs it
/// calls as well, which it readies to run in a frame: @p ops gets what it adds
/// for that. The refusal says why they are not known.
std::expected<ReachedCells, std::string>
reachedCells(VortexCore &core, VortexVM &vm, const CellRef entry,
             std::vector<CellRef> &ops) {
  const auto &arena  = core.arena();
  const auto &dims   = core.dims();
  const auto entries = core.findOrMintDimension("d.entry");
  ReachedCells out;
  std::vector<CellRef> pending{entry};
  std::unordered_set<CellRef> reached{entry};
  const auto reach = [&](const std::optional<CellRef> op) {
    // By registration: a number that is data reads as a kind too.
    if (op && vm.hasOpcodeKind(*op) && reached.insert(*op).second)
      pending.push_back(*op);
  };
  while (!pending.empty()) {
    const CellRef op = pending.back();
    pending.pop_back();
    const auto kind   = vm.getOpcodeKind(op);
    const auto inputs = core.inputsOf(op);
    // Inside a frame the VM refuses an op with nothing after it, a Fail and
    // a Return too, so each gets a successor that is never reached.
    if ((kind == OpcodeKind::Fail || kind == OpcodeKind::Return) &&
        !arena.linked(op, dims.spin, zigzag::DimVector::POS)) {
      const CellRef never = vm.mintOpcode(OpcodeKind::Nop, "vagent.never");
      ops.push_back(never);
      zigzag::expectWritten(
          core.arena().link(op, dims.spin, zigzag::DimVector::POS, never));
    }
    std::ranges::copy(core.outputsOf(op), std::back_inserter(out.written));
    if (kind == OpcodeKind::Value && inputs.size() == 4)
      out.opened.push_back(inputs.front());
    for (const CellRef cell : inputs) reach(cell);
    reach(arena.linked(op, dims.spin, zigzag::DimVector::POS));
    if (kind != OpcodeKind::RunCall || inputs.empty()) continue;
    std::optional<CellRef> at = inputs.front();
    for (int hops = 0; at && !vm.getOpcodeKind(*at) && hops < 16; ++hops)
      at = arena.linked(*at, entries, zigzag::DimVector::POS);
    if (!at || !vm.getOpcodeKind(*at))
      return std::unexpected("it runs code that is known only when it runs");
    reach(at);
  }
  std::ranges::sort(out.opened);
  const auto repeated = std::ranges::unique(out.opened);
  out.opened.erase(repeated.begin(), repeated.end());
  return out;
}

} // namespace

std::expected<void, Diagnostic>
finishFunctions(VortexCore &core, VortexVM &vm,
                std::vector<PendingFunction> &functions,
                std::vector<CellRef> &ops) {
  using zigzag::vortex::RoutineAssembler;
  const auto &dims   = core.dims();
  const auto entries = core.findOrMintDimension("d.entry");
  for (const auto &each : functions) {
    const auto refuse = [&](const std::string &why) {
      return std::unexpected(
          Diagnostic{DiagnosticCode::InvalidDeclaration,
                     "'" + each.name + "' as a function: " + why, each.loc});
    };
    std::optional<CellRef> entry = each.head;
    for (int hops = 0; entry && !vm.getOpcodeKind(*entry) && hops < 16; ++hops)
      entry = core.arena().linked(*entry, entries, zigzag::DimVector::POS);
    if (!entry || !vm.getOpcodeKind(*entry))
      return refuse("it has no body here");
    const auto reached = reachedCells(core, vm, *entry, ops);
    if (!reached) return refuse(reached.error());
    const auto body = [&](RoutineAssembler &as, std::span<const CellRef>,
                          const std::span<const CellRef> arguments) {
      // The agent's fields are registers here, which are given their values
      // below: a frame writes no cell outside itself.
      std::unordered_set<CellRef> owned;
      std::vector<CellRef> opened = reached->opened;
      for (const auto &field : each.kept)
        if (!std::ranges::contains(opened, field.cell))
          opened.push_back(field.cell);
      for (const auto &cells : {reached->written, opened})
        for (const CellRef cell : cells)
          if (owned.insert(cell).second) as.own(cell);
      // The def writes the content of its cells, which a frame gives no cell
      // to write until this op has.
      as.op(OpcodeKind::Force,
            std::array{as.zero(), as.constant(zigzag::vortex::lazyHeldResult |
                                              zigzag::vortex::lazyKeep)},
            opened);
      // RunCall reads the arguments off a rank of cells linked before the run,
      // as for a call of the def in the agent.
      const CellRef rank = core.arena().makeCell();
      CellRef last       = rank;
      for (std::size_t i = 0; i < arguments.size(); ++i) {
        const CellRef cell = as.local();
        zigzag::expectWritten(core.arena().link(last,
                                                i == 0 ? dims.grab : dims.step,
                                                zigzag::DimVector::POS, cell));
        last = cell;
        if (heldByReference(each.parameters.at(i).type))
          as.op(OpcodeKind::MakeReference, {arguments[i]}, {cell});
        else
          as.copyRef(arguments[i], cell);
      }
      const CellRef kept = as.constant(kKeptService);
      std::vector<CellRef> fields{as.constant(kKeepService)};
      for (const auto &field : each.kept) {
        const CellRef name  = as.constant(field.name);
        const CellRef value = as.local();
        as.op(OpcodeKind::HostRequest, {kept, name}, {value});
        as.op(OpcodeKind::Force,
              {value, as.constant(zigzag::vortex::lazyHeldResult)},
              {field.cell});
        fields.push_back(name);
        fields.push_back(field.cell);
      }
      const CellRef result  = as.local();
      const auto unproduced = as.label();
      const auto produced   = as.label();
      as.op(OpcodeKind::RunCall, {each.head, entries, unproduced.op, rank});
      as.op(OpcodeKind::RunResume, {each.head, unproduced.op}, {result});
      as.jump(produced).placeLabel(unproduced);
      as.op(OpcodeKind::Fail, {});
      as.placeLabel(produced);
      if (!each.kept.empty()) as.op(OpcodeKind::HostRequest, fields, {});
      const CellRef answer = as.local();
      // RunResume makes its output stand for the cell a Cell names.
      if (heldByReference(each.result))
        as.copyRef(result, answer);
      else
        as.op(OpcodeKind::BoxScalar, {result}, {answer});
      return answer;
    };
    const auto made = zigzag::vortex::abi::solutionFunction(
        core, vm, each.name, 0, each.parameters.size(), body);
    if (!made) return refuse(made.error().message);
    for (const CellRef op : made->instructions) ops.push_back(op);
    core.bindInput(each.create, made->descriptor);
  }
  functions.clear();
  return {};
}

std::expected<void, Diagnostic> finishDelays(VortexCore &core, VortexVM &vm,
                                             std::vector<PendingDelay> &delays,
                                             std::vector<CellRef> &ops) {
  using zigzag::vortex::ClosureInputSource;
  using zigzag::vortex::FramePort;
  using zigzag::vortex::FramePortKind;
  for (const auto &delay : delays) {
    const auto refuse = [&](std::string why) {
      return std::unexpected(Diagnostic{DiagnosticCode::InvalidDeclaration,
                                        "lazy: " + std::move(why), delay.loc});
    };
    std::vector<CellRef> locals = delay.ports;
    std::unordered_set<CellRef> known{locals.begin(), locals.end()};
    const auto writes = [&](const CellRef cell) {
      if (known.insert(cell).second) locals.push_back(cell);
    };
    writes(delay.out);
    const auto reached = reachedCells(core, vm, delay.entry, ops);
    if (!reached) return refuse(reached.error());
    std::ranges::for_each(reached->written, writes);
    for (const CellRef cell : reached->opened) {
      writes(cell);
      core.bindOutput(delay.open, cell);
    }
    zigzag::vortex::FrameDescriptorSpec frame{
        .entry         = delay.entry,
        .locals        = std::move(locals),
        .argumentPorts = {},
        .resultPorts   = {FramePort{delay.out, FramePortKind::Cell}}};
    zigzag::vortex::ClosureDescriptorSpec code{.frameDescriptor = delay.frame,
                                               .captureStreamCount =
                                                   delay.ports.size(),
                                               .maxFormalCount = 0};
    for (std::size_t index = 0; index < delay.ports.size(); ++index) {
      frame.argumentPorts.emplace_back(delay.ports[index], FramePortKind::Cell);
      code.frameInputs.push_back(
          {.source = ClosureInputSource::Capture, .index = index});
    }
    if (const auto done = vm.finalizeFrameDescriptor(delay.frame, frame); !done)
      return refuse(done.error().message);
    const auto closure = vm.makeClosureDescriptor(code);
    if (!closure) return refuse(closure.error().message);
    core.bindInput(delay.create, *closure);
    for (const CellRef stream : delay.streams)
      core.bindInput(delay.create, stream);
  }
  delays.clear();
  return {};
}

} // namespace xanadu::vagent
