#include "common/xanadu/vortex/mesh_evaluator.hpp"

#include "common/xanadu/bencode.hpp"
#include "common/xanadu/provenance.hpp"
#include "common/xanadu/vortex/collapse_lazy.hpp"

#include <bit>
#include <charconv>
#include <cmath>
#include <limits>
#include <map>
#include <set>
#include <stdexcept>
#include <tuple>
#include <unordered_set>

namespace zigzag::vortex::mesh {
namespace {

// The bytes and zero checks are the core's; a source route's token count is
// its own front end's (SourceFrontend::checkSyntax), so the runtime includes
// no tokenizer.
std::expected<void, std::string> checkSource(const SourceRoutes &routes,
                                             Frontend frontend,
                                             std::string_view source,
                                             SyntaxLimits limits) {
  const bool artifact = frontend == Frontend::Vortex;
  if (source.size() > limits.bytes || !limits.nesting ||
      !(artifact ? limits.artifactNodes : limits.tokens))
    return std::unexpected("Source parsing budget exhausted");
  if (artifact) return {};
  const auto *route = routes.find(frontend);
  if (!route)
    return std::unexpected("No source route is installed for frontend " +
                           std::to_string(static_cast<int>(frontend)));
  return route->checkSyntax(source, limits);
}

using Wire = xanadu::bencode::Value;

// The decoder is recursive; scan its complete token/depth cost without
// allocating a Value tree first. Byte strings are skipped as opaque payloads.
void artifactPreflight(std::string_view bytes, SyntaxLimits limits) {
  if (bytes.size() > limits.bytes || !limits.artifactNodes || !limits.nesting)
    throw std::runtime_error("Vortex artifact decode budget exhausted");
  const auto tokenLimit =
      limits.artifactNodes > std::numeric_limits<std::size_t>::max() / 32
          ? std::numeric_limits<std::size_t>::max()
          : limits.artifactNodes * 32;
  std::size_t tokens = 0, depth = 0;
  for (std::size_t at = 0; at < bytes.size();) {
    if (++tokens > tokenLimit)
      throw std::runtime_error("Vortex artifact token budget exhausted");
    const char c = bytes[at++];
    if (c == 'l' || c == 'd') {
      if (++depth > std::min<std::size_t>(limits.nesting, 16))
        throw std::runtime_error("Vortex artifact nesting budget exhausted");
    } else if (c == 'e') {
      if (!depth--) throw std::runtime_error("Invalid Vortex artifact nesting");
    } else if (c == 'i') {
      const auto end = bytes.find('e', at);
      if (end == std::string_view::npos || end - at > 20)
        throw std::runtime_error("Invalid Vortex artifact integer");
      at = end + 1;
    } else if (c >= '0' && c <= '9') {
      const auto start = at - 1;
      const auto end   = bytes.find(':', start);
      std::size_t length{};
      if (end == std::string_view::npos)
        throw std::runtime_error("Invalid Vortex artifact string");
      const auto parsed =
          std::from_chars(bytes.data() + start, bytes.data() + end, length);
      if (parsed.ec != std::errc{} || parsed.ptr != bytes.data() + end ||
          length > bytes.size() - end - 1)
        throw std::runtime_error("Invalid Vortex artifact string length");
      at = end + 1 + length;
    } else
      throw std::runtime_error("Invalid Vortex artifact token");
  }
  if (depth) throw std::runtime_error("Incomplete Vortex artifact container");
}

const Wire &required(const Wire &value, std::string_view name) {
  const auto &fields = value.asDict();
  const auto found   = fields.find(std::string(name));
  if (found == fields.end())
    throw std::runtime_error("Missing Vortex artifact field");
  return found->second;
}

void dictionary(const Wire &value, std::size_t fields) {
  if (!value.isDict() || value.asDict().size() != fields)
    throw std::runtime_error("Invalid Vortex artifact dictionary");
}
std::size_t ordinal(const Wire &value) {
  const auto n = value.asInteger();
  if (n < 0 ||
      static_cast<std::uint64_t>(n) > std::numeric_limits<std::size_t>::max())
    throw std::runtime_error("Invalid Vortex artifact ordinal");
  return static_cast<std::size_t>(n);
}
Wire index(std::size_t value) {
  if (value >
      static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()))
    throw std::runtime_error("Vortex artifact ordinal overflow");
  return Wire::integer(static_cast<std::int64_t>(value));
}
Wire indices(const std::vector<std::size_t> &values) {
  xanadu::bencode::List result;
  for (auto value : values) result.push_back(index(value));
  return Wire::list(std::move(result));
}
std::vector<std::size_t> ordinals(const Wire &value) {
  std::vector<std::size_t> result;
  for (const auto &item : value.asList()) result.push_back(ordinal(item));
  return result;
}

// The closed VM instruction set whose effects are limited to its private arena
// is the table's meshRunnable rows. No stdlib/native callback or runIO
// descriptor can be installed through this artifact format.
bool pureOpcode(OpcodeKind opcode) { return opcodeInfo(opcode).meshRunnable; }

void validateProgram(const VortexProgram &program, SyntaxLimits limits) {
  if (program.cells.empty() || program.cells.size() > limits.artifactNodes ||
      program.instructions.empty() ||
      program.instructions.size() > limits.artifactNodes ||
      program.outputs.size() > limits.artifactNodes)
    throw std::runtime_error(
        "Vortex artifact cell/instruction budget exhausted");
  const auto cellIndex = [&](std::size_t cell) {
    if (cell >= program.cells.size())
      throw std::runtime_error("Vortex artifact reference is out of range");
  };
  const auto dimensionName = [](std::string_view name) {
    if (name.empty() || name.size() > 256 ||
        name.find('\0') != std::string_view::npos)
      throw std::runtime_error("Invalid Vortex artifact dimension name");
  };
  std::set<std::size_t> instructions;
  std::size_t edges = 0;
  const auto charge = [&] {
    if (++edges > limits.artifactNodes)
      throw std::runtime_error("Vortex artifact edge budget exhausted");
  };
  for (const auto &instruction : program.instructions) {
    cellIndex(instruction.cell);
    if (std::holds_alternative<VortexReference>(
            program.cells[instruction.cell].value) ||
        std::holds_alternative<VortexDimension>(
            program.cells[instruction.cell].value))
      throw std::runtime_error(
          "Vortex instruction cell cannot alias a reference/dimension");
    // The table names why each non-runnable opcode is refused, so the message
    // and the allowlist cannot disagree.
    if (const auto &row = opcodeInfo(instruction.opcode);
        !row.meshRunnable && row.meshRefusal)
      throw std::runtime_error(std::string{*row.meshRefusal});
    if (!pureOpcode(instruction.opcode) ||
        !instructions.insert(instruction.cell).second)
      throw std::runtime_error(
          "Invalid, effectful or duplicate Vortex artifact instruction");
    for (auto input : instruction.inputs) {
      cellIndex(input);
      charge();
    }
    for (auto output : instruction.outputs) {
      cellIndex(output);
      charge();
    }
  }
  cellIndex(program.entry);
  if (!instructions.contains(program.entry))
    throw std::runtime_error("Vortex artifact entry is not an instruction");
  for (const auto &instruction : program.instructions) {
    if (instruction.next && !instructions.contains(*instruction.next))
      throw std::runtime_error(
          "Vortex artifact successor is not an instruction");
    // The table says which operand is the control target; the artifact names
    // it as an artifact-local reference, which hydration turns into the
    // instruction cell itself.
    // A reference-cell target (JumpIndirect) is a mesh refusal already.
    const auto controlTarget = controlTargetOf(instruction.opcode);
    const std::optional<std::size_t> target =
        controlTarget && !controlTarget->viaReference
            ? std::optional<std::size_t>{controlTarget->operand}
            : std::nullopt;
    if (target) {
      if (instruction.inputs.size() <= *target)
        throw std::runtime_error(
            "Vortex artifact control instruction has no target");
      const auto ref = std::get_if<VortexReference>(
          &program.cells[instruction.inputs[*target]].value);
      if (!ref || !instructions.contains(ref->cell))
        throw std::runtime_error("Vortex artifact control target is not a "
                                 "portable instruction reference");
    }
  }
  for (const auto &cell : program.cells) {
    if (auto ref = std::get_if<VortexReference>(&cell.value))
      cellIndex(ref->cell);
    if (auto dim = std::get_if<VortexDimension>(&cell.value))
      dimensionName(dim->name);
    if (auto literal = std::get_if<CellValue>(&cell.value))
      if (auto real = std::get_if<double>(literal);
          real && !std::isfinite(*real))
        throw std::runtime_error("Non-finite Vortex artifact literal");
    for (const auto &edge : cell.links) {
      charge();
      cellIndex(edge.target);
      dimensionName(edge.dimension);
      if (edge.direction != DimVector::POS && edge.direction != DimVector::NEG)
        throw std::runtime_error("Invalid Vortex artifact direction");
      if (edge.dimension == "d.spin" || edge.dimension == "d.grab" ||
          edge.dimension == "d.contract" || edge.dimension == "d.cache" ||
          edge.dimension == "d.stack")
        throw std::runtime_error(
            "Vortex artifact execution links require instruction descriptors");
    }
  }
  std::map<std::tuple<std::size_t, std::string, DimVector>, std::size_t> links;
  for (std::size_t i = 0; i < program.cells.size(); ++i)
    for (const auto &edge : program.cells[i].links)
      for (const auto &[key, target] :
           {std::pair{std::tuple{i, edge.dimension, edge.direction},
                      edge.target},
            std::pair{std::tuple{edge.target, edge.dimension, -edge.direction},
                      i}}) {
        const auto [found, inserted] = links.emplace(key, target);
        if (!inserted && found->second != target)
          throw std::runtime_error("Conflicting Vortex artifact graph edges");
      }
  for (const auto &output : program.outputs) cellIndex(output.cell);
}

Wire programWire(const VortexProgram &program) {
  xanadu::bencode::List cells;
  for (const auto &cell : program.cells) {
    Wire value;
    if (std::holds_alternative<std::monostate>(cell.value))
      value = Wire::list({Wire::string("empty")});
    else if (auto ref = std::get_if<VortexReference>(&cell.value))
      value = Wire::list({Wire::string("reference"), index(ref->cell)});
    else if (auto dim = std::get_if<VortexDimension>(&cell.value))
      value = Wire::list({Wire::string("dimension"), Wire::string(dim->name)});
    else
      value = std::visit(
          [](const auto &literal) -> Wire {
            using Type = std::remove_cvref_t<decltype(literal)>;
            if constexpr (std::same_as<Type, std::string>)
              return Wire::list({Wire::string("text"), Wire::string(literal)});
            else if constexpr (std::same_as<Type, double>)
              return Wire::list({Wire::string("double"),
                                 Wire::string(std::to_string(
                                     std::bit_cast<std::uint64_t>(literal)))});
            else if constexpr (std::same_as<Type, bool>)
              return Wire::list(
                  {Wire::string("bool"), Wire::integer(literal ? 1 : 0)});
            else if constexpr (std::same_as<Type, CellReference>)
              throw std::invalid_argument(
                  "a mesh program names a cell with VortexReference, not a "
                  "reference value");
            else if constexpr (std::same_as<Type, Absent>)
              throw std::invalid_argument(
                  "a mesh program carries no absent value");
            else
              return Wire::list({Wire::string("int"), Wire::integer(literal)});
          },
          std::get<CellValue>(cell.value));
    xanadu::bencode::List links;
    for (const auto &edge : cell.links)
      links.push_back(Wire::list(
          {Wire::string(edge.dimension), index(edge.target),
           Wire::integer(edge.direction == DimVector::POS ? 1 : -1)}));
    cells.push_back(Wire::dict({{"value", std::move(value)},
                                {"links", Wire::list(std::move(links))}}));
  }
  xanadu::bencode::List instructions;
  for (const auto &instruction : program.instructions) {
    auto next = instruction.next ? Wire::list({index(*instruction.next)})
                                 : Wire::list({});
    instructions.push_back(Wire::dict(
        {{"cell", index(instruction.cell)},
         {"opcode",
          Wire::integer(static_cast<std::int64_t>(instruction.opcode))},
         {"inputs", indices(instruction.inputs)},
         {"outputs", indices(instruction.outputs)},
         {"next", std::move(next)}}));
  }
  xanadu::bencode::List outputs;
  for (const auto &output : program.outputs)
    outputs.push_back(Wire::list(
        {index(output.cell), Wire::integer(output.dereference ? 1 : 0)}));
  return Wire::dict({{"cells", Wire::list(std::move(cells))},
                     {"instructions", Wire::list(std::move(instructions))},
                     {"entry", index(program.entry)},
                     {"outputs", Wire::list(std::move(outputs))}});
}

VortexProgram decodeProgram(std::string_view bytes, SyntaxLimits limits) {
  artifactPreflight(bytes, limits);
  const auto envelope = xanadu::bencode::decode(bytes);
  dictionary(envelope, 4);
  if (required(envelope, "format").asString() != "xanadu-vortex-instructions" ||
      required(envelope, "version").asInteger() != 1 ||
      envelope.encode() != bytes)
    throw std::runtime_error(
        "Invalid Vortex artifact format/version/canonical encoding");
  const auto &body = required(envelope, "body").asString();
  if (required(envelope, "sha256").asString() != xanadu::sha256Hex(body))
    throw std::runtime_error("Vortex artifact content hash mismatch");
  artifactPreflight(body, limits);
  const auto value = xanadu::bencode::decode(body);
  dictionary(value, 4);
  const auto &cells        = required(value, "cells").asList();
  const auto &instructions = required(value, "instructions").asList();
  if (cells.size() > limits.artifactNodes ||
      instructions.size() > limits.artifactNodes)
    throw std::runtime_error(
        "Vortex artifact cell/instruction budget exhausted");
  VortexProgram program;
  program.entry = ordinal(required(value, "entry"));
  for (const auto &item : cells) {
    dictionary(item, 2);
    const auto &literal = required(item, "value").asList();
    if (literal.empty())
      throw std::runtime_error("Empty Vortex artifact value tag");
    const auto &tag = literal[0].asString();
    VortexProgramCell cell;
    if (tag == "empty" && literal.size() == 1)
      cell.value = std::monostate{};
    else if (literal.size() != 2)
      throw std::runtime_error("Invalid Vortex artifact value shape");
    else if (tag == "reference")
      cell.value = VortexReference{ordinal(literal[1])};
    else if (tag == "dimension")
      cell.value = VortexDimension{literal[1].asString()};
    else if (tag == "text")
      cell.value = CellValue{literal[1].asString()};
    else if (tag == "int")
      cell.value = CellValue{literal[1].asInteger()};
    else if (tag == "bool") {
      const auto boolean = literal[1].asInteger();
      if (boolean != 0 && boolean != 1)
        throw std::runtime_error("Invalid Vortex artifact boolean");
      cell.value = CellValue{boolean == 1};
    } else if (tag == "double") {
      const auto &bits = literal[1].asString();
      std::uint64_t number{};
      const auto parsed =
          std::from_chars(bits.data(), bits.data() + bits.size(), number);
      if (parsed.ec != std::errc{} || parsed.ptr != bits.data() + bits.size() ||
          std::to_string(number) != bits)
        throw std::runtime_error("Invalid Vortex artifact scalar bits");
      cell.value = CellValue{std::bit_cast<double>(number)};
    } else
      throw std::runtime_error("Unknown Vortex artifact value/native tag");
    for (const auto &edge : required(item, "links").asList()) {
      const auto &parts = edge.asList();
      if (parts.size() != 3)
        throw std::runtime_error("Invalid Vortex artifact link");
      auto direction = parts[2].asInteger();
      if (direction != 1 && direction != -1)
        throw std::runtime_error("Invalid Vortex artifact link direction");
      cell.links.push_back({parts[0].asString(), ordinal(parts[1]),
                            direction == 1 ? DimVector::POS : DimVector::NEG});
    }
    program.cells.push_back(std::move(cell));
  }
  for (const auto &item : instructions) {
    dictionary(item, 5);
    const auto opcode  = required(item, "opcode").asInteger();
    const auto decoded = opcodeKindAt(opcode);
    if (!decoded) throw std::runtime_error("Unknown Vortex artifact opcode");
    const auto &next = required(item, "next").asList();
    if (next.size() > 1)
      throw std::runtime_error("Invalid Vortex artifact successor");
    program.instructions.push_back(
        {ordinal(required(item, "cell")), *decoded,
         ordinals(required(item, "inputs")),
         ordinals(required(item, "outputs")),
         next.empty() ? std::nullopt
                      : std::optional<std::size_t>(ordinal(next[0]))});
  }
  for (const auto &item : required(value, "outputs").asList()) {
    const auto &parts = item.asList();
    if (parts.size() != 2 ||
        (parts[1].asInteger() != 0 && parts[1].asInteger() != 1))
      throw std::runtime_error("Invalid Vortex artifact output");
    program.outputs.push_back({ordinal(parts[0]), parts[1].asInteger() == 1});
  }
  validateProgram(program, limits);
  if (programWire(program).encode() != body)
    throw std::runtime_error("Noncanonical Vortex instruction graph");
  return program;
}

CellRef scalar(ArenaManifold &arena, const CellValue &value) {
  return makeValueCell(arena, value);
}

// Refuse undefined integer arithmetic before entering the existing VM. The
// VM also accepts numeric text/bools, so match its conversions at this
// boundary.
void checkArithmetic(WorkerContext &context, CellRef instruction,
                     OpcodeKind opcode) {
  const auto inputs = context.core.inputsOf(instruction);
  std::vector<CellValue> values;
  for (auto input : inputs)
    values.push_back(context.core.render(input).value());
  // Overflow is the only thing asked here, so a value with no integer reading
  // (text, which the VM refuses as an operand when the opcode runs) has
  // nothing to check; it is not read as 0.
  const auto integer =
      [](const CellValue &value) -> std::optional<std::int64_t> {
    return std::visit(
        [](const auto &v) -> std::optional<std::int64_t> {
          using Type = std::remove_cvref_t<decltype(v)>;
          if constexpr (std::same_as<Type, double>) {
            if (!std::isfinite(v) || v < -9223372036854775808.0 ||
                v >= 9223372036854775808.0)
              throw std::runtime_error(
                  "Vortex artifact integer conversion overflow");
            return static_cast<std::int64_t>(v);
          } else if constexpr (std::same_as<Type, std::string>) {
            return std::nullopt;
          } else if constexpr (std::same_as<Type, CellReference>) {
            return static_cast<std::int64_t>(v.cell);
          } else if constexpr (std::same_as<Type, Absent>) {
            throw std::runtime_error("Vortex artifact absent operand");
          } else
            return static_cast<std::int64_t>(v);
        },
        value);
  };
  for (const auto &value : values)
    if (auto real = std::get_if<double>(&value); real && !std::isfinite(*real))
      throw std::runtime_error("Vortex artifact non-finite operand");
  const bool realArithmetic =
      !values.empty() &&
      (std::holds_alternative<double>(values[0]) ||
       (values.size() > 1 && std::holds_alternative<double>(values[1])));
  const bool convertsInteger =
      opcode == OpcodeKind::Link || opcode == OpcodeKind::Break ||
      opcode == OpcodeKind::New || opcode == OpcodeKind::Value ||
      opcode == OpcodeKind::Splice || opcode == OpcodeKind::Jump ||
      opcode == OpcodeKind::Branch || opcode == OpcodeKind::Call ||
      opcode == OpcodeKind::Choice || opcode == OpcodeKind::Cut ||
      opcode == OpcodeKind::Bind;
  if (convertsInteger)
    for (const auto &value : values)
      if (std::holds_alternative<double>(value)) (void)integer(value);
  if (!values.empty() &&
      (opcode == OpcodeKind::Neg || opcode == OpcodeKind::Abs ||
       (opcode == OpcodeKind::Sub && values.size() == 1)) &&
      !std::holds_alternative<double>(values[0]) &&
      integer(values[0]) == std::numeric_limits<std::int64_t>::min())
    throw std::runtime_error("Vortex artifact integer arithmetic overflow");
  if (values.size() < 2) return;
  if (opcode == OpcodeKind::Add &&
      std::holds_alternative<std::string>(values[0]) &&
      std::holds_alternative<std::string>(values[1]))
    return;
  if (realArithmetic && opcode != OpcodeKind::DivMod &&
      opcode != OpcodeKind::Mod)
    return;
  const auto leftRead = integer(values[0]), rightRead = integer(values[1]);
  if (!leftRead || !rightRead) return;
  const auto left = *leftRead, right = *rightRead;
  std::int64_t result{};
  bool overflow = false;
  switch (opcode) {
  case OpcodeKind::Add:
    overflow = __builtin_add_overflow(left, right, &result);
    break;
  case OpcodeKind::Sub:
    overflow = __builtin_sub_overflow(left, right, &result);
    break;
  case OpcodeKind::Mul:
    overflow = __builtin_mul_overflow(left, right, &result);
    break;
  case OpcodeKind::Div:
  case OpcodeKind::DivMod:
  case OpcodeKind::Mod:
    overflow = left == std::numeric_limits<std::int64_t>::min() && right == -1;
    break;
  default:
    break;
  }
  if (overflow)
    throw std::runtime_error("Vortex artifact integer arithmetic overflow");
}

void executeProgram(ResultBuilder &builder, WorkerContext &context,
                    const VortexProgram &program, CellRef &resultTail) {
  auto &arena = context.arena;
  std::map<std::string, DimRef> dimensions;
  const auto dimension = [&](const std::string &name) -> DimRef {
    if (auto existing = dimensions.find(name); existing != dimensions.end())
      return existing->second;
    const auto existing = arena.dimensionNamed(name);
    const auto result   = existing ? *existing : arena.makeCell(name);
    dimensions.emplace(name, result);
    return result;
  };
  std::vector<CellRef> cells;
  for (const auto &cell : program.cells) {
    if (auto literal = std::get_if<CellValue>(&cell.value))
      cells.push_back(scalar(arena, *literal));
    else if (auto dim = std::get_if<VortexDimension>(&cell.value))
      cells.push_back(dimension(dim->name));
    else
      cells.push_back(arena.makeCell());
  }
  std::vector<std::pair<CellRef, CellRef>> references;
  for (std::size_t i = 0; i < cells.size(); ++i) {
    if (auto ref = std::get_if<VortexReference>(&program.cells[i].value)) {
      expectWritten(arena.setValueBits(cells[i], xanadu::ValueKind::Int64,
                                       cells[ref->cell]));
      references.emplace_back(cells[i], cells[ref->cell]);
    }
  }
  using Edge = std::tuple<CellRef, DimRef, DimVector>;
  std::map<Edge, CellRef> edges;
  const auto edge = [&](CellRef from, DimRef dim, DimVector dir, CellRef to) {
    for (const auto &[key, target] : {std::pair{Edge{from, dim, dir}, to},
                                      std::pair{Edge{to, dim, -dir}, from}}) {
      auto [found, inserted] = edges.emplace(key, target);
      if (!inserted && found->second != target)
        throw std::runtime_error("Conflicting Vortex artifact graph edges");
    }
  };
  for (std::size_t i = 0; i < cells.size(); ++i)
    for (const auto &link : program.cells[i].links)
      edge(cells[i], dimension(link.dimension), link.direction,
           cells[link.target]);
  std::unordered_set<CellRef> instructions;
  for (const auto &instruction : program.instructions) {
    auto cell = cells[instruction.cell];
    if (!instructions.insert(cell).second)
      throw std::runtime_error("Aliased Vortex artifact instruction cells");
    context.vm.setOpcodeKind(cell, instruction.opcode);
    if (instruction.next)
      edge(cell, context.core.dims().spin, DimVector::POS,
           cells[*instruction.next]);
  }
  for (const auto &[key, target] : edges)
    expectWritten(arena.link(std::get<0>(key), std::get<1>(key),
                             std::get<2>(key), target));
  for (const auto &instruction : program.instructions) {
    const auto op            = cells[instruction.cell];
    const auto controlTarget = controlTargetOf(instruction.opcode);
    for (std::size_t at = 0; at < instruction.inputs.size(); ++at) {
      const auto input = instruction.inputs[at];
      // A control target is the instruction cell, not the reference cell that
      // names it, so the VM finds the opcode where the wing points.
      const auto *named =
          controlTarget && controlTarget->operand == at
              ? std::get_if<VortexReference>(&program.cells[input].value)
              : nullptr;
      const auto operand = named ? cells[named->cell] : cells[input];
      context.core.bindInput(op, operand);
    }
    for (auto output : instruction.outputs) {
      context.core.bindOutput(op, cells[output]);
    }
  }
  auto cursor = context.vm.spawnCursor(cells[program.entry], "mesh:artifact");
  for (;;) {
    auto pc = context.vm.getCursorOpcode(cursor);
    if (!pc) break;
    if (!instructions.contains(*pc))
      throw std::runtime_error("Vortex artifact attempted to execute outside "
                               "its sealed instructions");
    const auto opcode = context.vm.getOpcodeKind(*pc);
    if (!opcode || !pureOpcode(*opcode))
      throw std::runtime_error(
          "Vortex artifact reached an invalid instruction");
    if (*opcode == OpcodeKind::Halt) break;
    if (context.vm.outOfCycles())
      throw std::runtime_error("Vortex artifact cycle budget exhausted");
    arena.consumeWork();
    checkArithmetic(context, *pc, *opcode);
    auto executed = context.vm.step(cursor);
    if (!executed.success) throw std::runtime_error(executed.errorMessage);
  }
  context.vm.cut();
  for (const auto &output : program.outputs) {
    auto cell = cells[output.cell];
    if (output.dereference) {
      auto target = arena.asInt64(cell);
      if (!target || *target < 0 ||
          static_cast<std::uint64_t>(*target) >
              std::numeric_limits<CellRef>::max() ||
          !arena.contains(static_cast<CellRef>(*target)))
        throw std::runtime_error("Invalid Vortex artifact reference result");
      cell = static_cast<CellRef>(*target);
    }
    builder.append(resultTail, cell);
  }
  // Execution uses local numeric operands. Publication uses typed handles so
  // every reference is relocated again by the receiver rather than mistaken
  // for a portable integer literal.
  for (const auto &[cell, originalTarget] : references) {
    (void)originalTarget;
    // Only a reference the artifact carried as a number is re-kinded here:
    // operand slots are reference cells already, and publication follows them
    // by what they name.
    const auto target = cellNumber(arena, cell);
    if (!target || !arena.contains(*target))
      throw std::runtime_error(
          "Vortex artifact reference operand lost its target");
    expectWritten(arena.setValueBits(cell, xanadu::ValueKind::OpHandle,
                                     static_cast<std::uint64_t>(*target)));
  }
}

} // namespace

std::size_t arenaWork(const EvaluationBudget &budget) noexcept {
  // A cycle does some units of work in a sealed artifact and some hundred in
  // VLACE; a compiler works before the first of them.
  constexpr std::size_t compiling = 10'000'000;
  constexpr std::size_t perCycle  = 10'000;
  constexpr auto most             = std::numeric_limits<std::size_t>::max();
  if (budget.maxCycles > (most - compiling) / perCycle) return most;
  return compiling + budget.maxCycles * perCycle;
}

SyntaxLimits syntaxLimitsFor(const RuntimeLimits &limits) {
  return {.artifactNodes = limits.meshMaxArtifactNodes};
}

ResultBuilder::ResultBuilder(ArenaManifold &arena, CellRef root)
    : arena_(arena), root_(root), items_(arena.makeCell("d.mesh.items")),
      value_(arena.makeCell("d.mesh.value")),
      count_(arena.makeCell("d.mesh.count")),
      relocation_(arena.makeCell("d.mesh.relocation")),
      arguments_(arena.makeCell("d.mesh.arguments")),
      next_(arena.makeCell("d.mesh.next")) {}

void ResultBuilder::link(CellRef from, DimRef dim, CellRef to) {
  expectWritten(arena_.link(from, dim, DimVector::POS, to));
}
void ResultBuilder::linkValue(CellRef from, CellRef target) {
  if (!arena_.contains(target))
    throw std::runtime_error("Result value target is absent");
  arena_.consumeWork();
  const auto wrapper = arena_.makeCell();
  arena_.consumeWork();
  const auto marker = arena_.makeCell("cell");
  arena_.consumeWork();
  expectWritten(
      arena_.setValueBits(wrapper, xanadu::ValueKind::OpHandle, target));
  link(wrapper, relocation_, marker);
  link(from, value_, wrapper);
}
void ResultBuilder::append(CellRef &tail, CellRef cell) {
  if (itemCount_ >=
      static_cast<std::size_t>(std::numeric_limits<std::int64_t>::max()))
    throw std::runtime_error("Result item count is not representable");
  appendToRank(tail, cell);
  ++itemCount_;
}
void ResultBuilder::appendNested(CellRef &tail, CellRef cell) {
  appendToRank(tail, cell);
}
void ResultBuilder::finish() {
  const auto countCell =
      arena_.makeScalarCell(static_cast<std::int64_t>(itemCount_));
  link(root_, count_, countCell);
}
void ResultBuilder::appendToRank(CellRef &tail, CellRef cell) {
  auto record = arena_.makeCell();
  link(tail, items_, record);
  linkValue(record, cell);
  tail = record;
}

SourceRoutes *
SourceRoutes::install(Frontend frontend,
                      std::shared_ptr<const SourceFrontend> route) {
  if (frontend == Frontend::Vortex)
    throw std::invalid_argument(
        "the sealed-artifact route is the mesh core's own");
  if (!route) throw std::invalid_argument("a source route is required");
  routes_.insert_or_assign(frontend, std::move(route));
  return this;
}
SourceRoutes *SourceRoutes::runIn(JobContextFactory factory) {
  contexts_ = std::move(factory);
  return this;
}
const SourceFrontend *SourceRoutes::find(Frontend frontend) const {
  const auto found = routes_.find(frontend);
  return found == routes_.end() ? nullptr : found->second.get();
}

std::expected<std::string, std::string>
sealVortexProgram(const VortexProgram &program, SyntaxLimits limits) {
  try {
    validateProgram(program, limits);
    const auto body = programWire(program).encode();
    auto bytes =
        Wire::dict({{"format", Wire::string("xanadu-vortex-instructions")},
                    {"version", Wire::integer(1)},
                    {"body", Wire::string(body)},
                    {"sha256", Wire::string(xanadu::sha256Hex(body))}})
            .encode();
    (void)decodeProgram(bytes, limits);
    return bytes;
  } catch (const std::exception &error) {
    return std::unexpected(std::string(error.what()));
  }
}

std::expected<EvaluatedValue, std::string>
evaluate(const SourceRoutes &routes, Frontend frontend, std::string_view source,
         EvaluationBudget budget, const Manifold *snapshot,
         const xanadu::SpanReader *reader, SyntaxLimits syntax) {
  if (!budget.maxCycles || !budget.maxCells || !budget.maxSolutions ||
      !budget.maxOutputBytes || budget.maxCells >= ephemeralBit)
    return std::unexpected(
        "Evaluation budgets must be positive and representable");
  if (auto valid = checkSource(routes, frontend, source, syntax); !valid)
    return std::unexpected(valid.error());
  try {
    std::shared_ptr<WorkerContext> context;
    if (frontend != Frontend::Vortex && routes.contexts()) {
      auto made = routes.contexts()(snapshot, reader);
      if (!made) return std::unexpected(std::move(made.error()));
      context = std::move(*made);
    } else {
      context = std::make_shared<WorkerContext>(snapshot, reader);
    }
    auto &arena = context->arena;
    // The budget is what the program may add: the library's own cells and
    // text do not count against it.
    const auto genesis = arena.cellCount();
    if (budget.maxCells >= ephemeralBit - genesis)
      return std::unexpected(
          "Evaluation budgets must be positive and representable");
    arena.setExecutionLimits(
        static_cast<std::uint32_t>(genesis + budget.maxCells),
        arenaWork(budget), arena.scratchBytes() + budget.maxOutputBytes);
    context->vm.setCycleAllowance(
        std::make_shared<CycleAllowance>(budget.maxCycles));
    auto root = arena.makeCell("mesh:result/v2");
    ResultBuilder builder{arena, root};
    CellRef tail = root;
    if (frontend == Frontend::Vortex) {
      auto artifactLimits = syntax;
      artifactLimits.artifactNodes =
          std::min(artifactLimits.artifactNodes, budget.maxCells);
      auto program = decodeProgram(source, artifactLimits);
      executeProgram(builder, *context, program, tail);
    } else {
      routes.find(frontend)->evaluate(*context, builder, tail, source, budget);
    }
    builder.finish();
    // Count the complete graph, including base spans and dimension labels,
    // before exposing an answer. Scratch limits alone do not cover quotations.
    std::unordered_set<CellRef> visited;
    std::vector<CellRef> pending;
    // A cell the arena began with (the library's, or a dimension of the core)
    // is no part of the answer: it is read where the answer names it, and what
    // a program linked to it is followed, but not its place in the library.
    const auto given = [&](const CellRef cell) {
      return (cell & ephemeralBit) != 0 && (cell & ~ephemeralBit) < genesis;
    };
    std::size_t counted = 0;
    auto enqueue        = [&](CellRef cell) {
      if (visited.insert(cell).second) {
        if (!given(cell) && ++counted > budget.maxCells)
          throw std::runtime_error("Result graph cell budget exhausted");
        pending.push_back(cell);
      }
    };
    enqueue(root);
    std::size_t bytes = 0;
    while (!pending.empty()) {
      arena.consumeWork();
      auto cell = pending.back();
      pending.pop_back();
      for (const auto &span : arena.contentOf(cell)) {
        if (span.length > budget.maxOutputBytes - bytes)
          throw std::runtime_error("Result graph byte budget exhausted");
        bytes += static_cast<std::size_t>(span.length);
      }
      const bool library = given(cell);
      // A lazy value the program evaluated leaves as the value it came to.
      if (!library) collapseLazy(context->vm, cell);
      if (auto target = arena.handleTarget(cell)) enqueue(*target);
      for (const auto &edge : arena.dimensionsOf(cell))
        for (const auto next :
             {present(edge.dim), present(edge.pos), present(edge.neg)})
          if (next && (!library || !given(*next))) enqueue(*next);
    }
    return EvaluatedValue{.context = std::move(context), .root = root};
  } catch (const std::exception &error) {
    return std::unexpected(std::string(error.what()));
  }
}

std::expected<EvaluatedValue, std::string>
evaluateArtifact(std::string_view bytes, EvaluationBudget budget,
                 const Manifold *snapshot, const xanadu::SpanReader *reader,
                 SyntaxLimits syntax) {
  return evaluate(SourceRoutes{}, Frontend::Vortex, bytes, budget, snapshot,
                  reader, syntax);
}
} // namespace zigzag::vortex::mesh
