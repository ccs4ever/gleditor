#include "common/xanadu/vortex/held_closure.hpp"

#include <algorithm>
#include <format>
#include <unordered_map>
#include <unordered_set>

#include "common/xanadu/vortex/opcode_table.hpp"
#include "common/xanadu/vql/path_cells.hpp"
#include "common/xanadu/vql/shape_cells.hpp"
#include "common/xanadu/zigzag/arena_savepoint.hpp"
#include "common/xanadu/zigzag/query_scalar.hpp"

namespace zigzag::vortex {
namespace {

/// Carries a refusal out of the walk. Caught at the API boundary only, so a
/// fuel-exhaustion runtime_error from consumeWork() is never mistaken for one.
struct Refused {
  std::string message;
};

[[noreturn]] void refuse(std::string message) {
  throw Refused{std::move(message)};
}

enum class Role : std::uint8_t { Data, Op, Frame, Descriptor, Graph };

constexpr Role roleOf(const HeldNode &node) {
  return static_cast<Role>(node.index());
}
static_assert(
    std::is_same_v<std::variant_alternative_t<0, HeldNode>, HeldDataNode> &&
    std::is_same_v<std::variant_alternative_t<1, HeldNode>, HeldOpNode> &&
    std::is_same_v<std::variant_alternative_t<2, HeldNode>, HeldFrameNode> &&
    std::is_same_v<std::variant_alternative_t<3, HeldNode>,
                   HeldDescriptorNode> &&
    std::is_same_v<std::variant_alternative_t<4, HeldNode>, HeldGraphNode>);

constexpr std::string_view roleName(const Role role) {
  switch (role) {
  case Role::Data:
    return "data";
  case Role::Op:
    return "an instruction";
  case Role::Frame:
    return "a frame descriptor";
  case Role::Descriptor:
    return "a closure descriptor";
  case Role::Graph:
    return "a shape or path cell";
  }
  return "unknown";
}

/// Suspends the arena's work fuel for a scope and puts it back, for the callers
/// that asked for WorkCharge::Uncharged.
class FuelSuspension {
public:
  FuelSuspension(const ArenaManifold &arena, const WorkCharge charge)
      : arena_(arena), fuel_(arena.workRemaining()),
        active_(charge == WorkCharge::Uncharged) {
    if (active_) arena_.restoreWorkRemaining(std::nullopt);
  }
  FuelSuspension(const FuelSuspension &)            = delete;
  FuelSuspension &operator=(const FuelSuspension &) = delete;
  ~FuelSuspension() {
    if (active_) arena_.restoreWorkRemaining(fuel_);
  }

private:
  const ArenaManifold &arena_;
  std::optional<std::size_t> fuel_;
  bool active_;
};

class Capturer {
public:
  Capturer(const VortexVM &vm, const std::size_t nodeLimit)
      : vm_(vm), arena_(vm.core().arena()), nodeLimit_(nodeLimit),
        shapeDims_(xanadu::vql::findShapeDimensions(vm.core())),
        pathDims_(xanadu::vql::findPathDimensions(vm.core())) {}

  HeldClosureImage run(const CellRef root) {
    // First: a stale root's records may read as another closure's.
    if (const auto stale = heldClosureStaleReason(vm_.core(), root))
      refuse(*stale);
    const auto parsed = vm_.closureValue(root);
    if (!parsed)
      refuse(std::format("cell {} is not a closure value: {}", root,
                         parsed.error().message));
    HeldClosureImage image;
    image.descriptor = discover(*parsed->descriptor, Role::Descriptor);
    for (const auto &stream : parsed->captures) {
      auto &indices = image.captures.emplace_back();
      for (const auto cell : stream) indices.push_back(capture(cell));
    }
    drain();
    image.nodes = std::move(nodes_);
    // The callbacks of a lens are two closures; the get root is the lens, so
    // capturing it captures the put root it reaches through the record. The
    // put root is captured on its own (its own witness is checked in run()),
    // which is why a lens needs no change in settle or reclaim.
    if (const auto lens = lensOf(vm_.core(), root)) {
      image.lens = HeldLensPart{};
      if (lens->put)
        image.lens->put = std::make_shared<const HeldClosureImage>(
            Capturer(vm_, nodeLimit_).run(*lens->put));
    }
    return image;
  }

private:
  /// A captured cell is copied on its own, never shared with an operand: by
  /// value means the closure owns that copy, so two captures of one source are
  /// two cells and rebinding one cannot reach the other.
  std::size_t capture(const CellRef cell) {
    if (isRuntimeObject(cell))
      refuse(std::format(
          "captured cell {} is a runtime object (a closure value or bindings "
          "record), which names cells by number; a held closure captures "
          "values only, so a nested closure is refused",
          cell));
    for (const auto &link : arena_.dimensionsOf(cell))
      if (link.neighbor(DimVector::POS) || link.neighbor(DimVector::NEG))
        refuse(std::format(
            "captured cell {} is linked on dimension {}: a held closure "
            "captures a value, and a position in a slice is not one",
            cell, link.dim));
    return add(HeldDataNode{.image = imageOf(cell, "captured")}, std::nullopt);
  }

  std::size_t add(HeldNode node, const std::optional<CellRef> memo) {
    if (nodes_.size() >= nodeLimit_)
      refuse(std::format("closure image exceeds its limit of {} cells",
                         nodeLimit_));
    arena_.consumeWork();
    nodes_.push_back(std::move(node));
    const auto index = nodes_.size() - 1;
    if (memo) {
      memo_.emplace(*memo, index);
      pending_.push_back({index, *memo});
    }
    return index;
  }

  std::size_t discover(const CellRef cell, const Role role) {
    if (const auto found = memo_.find(cell); found != memo_.end()) {
      if (roleOf(nodes_[found->second]) != role)
        refuse(std::format("cell {} is used as {} and as {}", cell,
                           roleName(roleOf(nodes_[found->second])),
                           roleName(role)));
      return found->second;
    }
    if (!arena_.contains(cell))
      refuse(std::format("cell {} is not a cell of this arena", cell));
    switch (role) {
    case Role::Data:
      return add(HeldDataNode{}, cell);
    case Role::Op:
      return add(HeldOpNode{}, cell);
    case Role::Frame:
      return add(HeldFrameNode{}, cell);
    case Role::Descriptor:
      return add(HeldDescriptorNode{}, cell);
    case Role::Graph:
      return add(HeldGraphNode{}, cell);
    }
    refuse("unknown node role");
  }

  void drain() {
    // An index loop: filling a node discovers more, which appends.
    for (std::size_t at = 0; at < pending_.size(); ++at) {
      const auto [index, cell] = pending_[at];
      switch (roleOf(nodes_[index])) {
      case Role::Data:
        fillData(index, cell);
        break;
      case Role::Op:
        fillOp(index, cell);
        break;
      case Role::Frame:
        fillFrame(index, cell);
        break;
      case Role::Descriptor:
        fillDescriptor(index, cell);
        break;
      case Role::Graph:
        fillGraph(index, cell);
        break;
      }
    }
  }

  [[nodiscard]] bool isRuntimeObject(const CellRef cell) const {
    const auto dimension = vm_.core().dims().runtimeObjectClaim;
    if (!dimension || arena_.valueKindOf(cell) != xanadu::ValueKind::None)
      return false;
    return zigzag::classifyRuntimeObjectRoot(arena_, cell, *dimension) ==
           zigzag::RuntimeObjectClaimResult::Claimed;
  }

  HeldCellImage imageOf(const CellRef cell, const std::string_view what) const {
    const auto slot = arena_.slot(cell);
    if (!slot) refuse(std::format("{} cell {} has no slot", what, cell));
    const auto kind = static_cast<xanadu::ValueKind>(slot->valueKind);
    switch (kind) {
    case xanadu::ValueKind::None:
    case xanadu::ValueKind::Double:
    case xanadu::ValueKind::Bool:
    case xanadu::ValueKind::Int64:
    case xanadu::ValueKind::Timestamp:
      break;
    default:
      refuse(std::format("{} cell {} holds a handle value, which names a "
                         "cell or an object by number",
                         what, cell));
    }
    // After the kind: a handle-valued cell also reads as a proxy, and the
    // handle is the more useful name.
    if (arena_.isProxy(cell))
      refuse(std::format("{} cell {} is a foreign proxy", what, cell));
    if (arena_.isQuoteOccurrence(cell) || arena_.quotedContent(cell))
      refuse(std::format("{} cell {} quotes store bytes by address, which a "
                         "copy by value does not carry",
                         what, cell));
    return HeldCellImage{
        .kind = kind, .bits = slot->valueBits, .text = arena_.textOf(cell)};
  }

  void fillData(const std::size_t index, const CellRef cell) {
    if (isRuntimeObject(cell))
      refuse(std::format("operand cell {} is a runtime object (a closure "
                         "value or bindings record), which names cells by "
                         "number",
                         cell));
    if (referenceCells_.contains(cell)) {
      // The one handle value a copy carries: its bits are rewritten to the
      // copy of the instruction it names when the cells are assembled.
      HeldDataNode reference{
          .image = HeldCellImage{.kind = xanadu::ValueKind::OpHandle,
                                 .bits = 0,
                                 .text = arena_.textOf(cell)}};
      reference.names = discover(*vm_.core().referenceTarget(cell), Role::Op);
      nodes_[index]   = std::move(reference);
      return;
    }
    HeldDataNode node{.image = imageOf(cell, "operand")};
    const auto spin = vm_.core().dims().spin;
    for (const auto &link : arena_.dimensionsOf(cell)) {
      const auto pos = link.neighbor(DimVector::POS);
      const auto neg = link.neighbor(DimVector::NEG);
      if (!pos && !neg) continue;
      if (link.dim == spin && pos && !neg) {
        node.pipeline = discover(*pos, Role::Op);
        continue;
      }
      refuse(std::format(
          "operand cell {} is linked on dimension {}: a held closure copies "
          "a cell by value and cannot name a live cell with a position",
          cell, link.dim));
    }
    nodes_[index] = std::move(node);
  }

  [[nodiscard]] Role operandRole(const OpcodeKind kind, const std::size_t at,
                                 const CellRef operand) const {
    if (const auto target = controlTargetOf(kind);
        target && target->operand == at) {
      if (target->viaReference) {
        // The operand is a reference cell, copied by what it names so the copy
        // jumps within the copy; a cell that names no instruction would be
        // copied as a bare number.
        const auto named = vm_.core().referenceTarget(operand);
        if (!named || !vm_.getOpcodeKind(*named))
          refuse(std::format("{} operand cell {} is not a reference to an "
                             "instruction",
                             opcodeInfo(kind).identifier, operand));
        referenceCells_.insert(operand);
        return Role::Data;
      }
      // A number written at run time would be copied as data and keep naming
      // an instruction of the source.
      if (!vm_.getOpcodeKind(operand))
        refuse(std::format("{} operand cell {} is a computed control target, "
                           "not an instruction cell",
                           opcodeInfo(kind).identifier, operand));
      return Role::Op;
    }
    if ((kind == OpcodeKind::InvokeFrame || kind == OpcodeKind::ReturnFrame ||
         kind == OpcodeKind::PushGuard) &&
        at == 0)
      return Role::Frame;
    if (handleOperandOf(kind) == at && carriesHandleMarker(operand))
      return Role::Graph;
    if (isRuntimeObject(operand)) {
      if (!vm_.closureDescriptor(operand))
        refuse(std::format(
            "operand cell {} is a closure value or bindings record, which "
            "names cells by number",
            operand));
      return Role::Descriptor;
    }
    return Role::Data;
  }

  void fillOp(const std::size_t index, const CellRef cell) {
    const auto kind = vm_.getOpcodeKind(cell);
    if (!kind) refuse(std::format("cell {} is not an instruction", cell));
    const auto &info = opcodeInfo(*kind);
    if (!info.exportable())
      refuse(std::format("instruction cell {} ({}): {}", cell, info.identifier,
                         *info.exportRefusal));
    if (info.captureRefusal)
      refuse(std::format("instruction cell {} ({}): {}", cell, info.identifier,
                         *info.captureRefusal));
    if (vm_.isMemoized(cell))
      refuse(std::format("instruction cell {} ({}) is memoized by cell "
                         "number",
                         cell, info.identifier));
    HeldOpNode node{.kind = *kind, .image = imageOf(cell, "instruction")};
    const auto &core = vm_.core();
    if (const auto next = arena_.linked(cell, core.dims().spin, DimVector::POS))
      node.next = discover(*next, Role::Op);
    const auto inputs = core.inputsOf(cell);
    for (std::size_t at = 0; at < inputs.size(); ++at)
      node.inputs.push_back(
          discover(inputs[at], operandRole(*kind, at, inputs[at])));
    for (const auto output : core.outputsOf(cell))
      node.outputs.push_back(discover(output, Role::Data));
    for (const auto condition : core.preconditionsOf(cell))
      node.preconditions.push_back(discover(condition, Role::Op));
    for (const auto condition : core.postconditionsOf(cell))
      node.postconditions.push_back(discover(condition, Role::Op));
    nodes_[index] = std::move(node);
  }

  /// A shape or a path, by the marker's self-link. A handle operand that
  /// carries none is read as any operand is, and refused if it is linked.
  [[nodiscard]] bool carriesHandleMarker(const CellRef cell) const {
    if (!arena_.contains(cell)) return false;
    return (shapeDims_ &&
            arena_.linked(cell, shapeDims_->marker, DimVector::POS)) ||
           (pathDims_ &&
            arena_.linked(cell, pathDims_->marker, DimVector::POS));
  }

  [[nodiscard]] bool isHandleDimension(const DimRef dimension) const {
    const auto in = [&](const auto &dims, const auto... members) {
      return dims && (((*dims).*members == dimension) || ...);
    };
    return in(shapeDims_, &xanadu::vql::ShapeDimensions::marker,
              &xanadu::vql::ShapeDimensions::rule,
              &xanadu::vql::ShapeDimensions::kind,
              &xanadu::vql::ShapeDimensions::to,
              &xanadu::vql::ShapeDimensions::neg,
              &xanadu::vql::ShapeDimensions::bidir,
              &xanadu::vql::ShapeDimensions::dir,
              &xanadu::vql::ShapeDimensions::target,
              &xanadu::vql::ShapeDimensions::voided,
              &xanadu::vql::ShapeDimensions::nested,
              &xanadu::vql::ShapeDimensions::late,
              &xanadu::vql::ShapeDimensions::via,
              &xanadu::vql::ShapeDimensions::dim,
              &xanadu::vql::ShapeDimensions::epoch) ||
           in(pathDims_, &xanadu::vql::PathDimensions::marker,
              &xanadu::vql::PathDimensions::step,
              &xanadu::vql::PathDimensions::dir,
              &xanadu::vql::PathDimensions::bidir,
              &xanadu::vql::PathDimensions::clamp,
              &xanadu::vql::PathDimensions::dim,
              &xanadu::vql::PathDimensions::epoch);
  }

  [[nodiscard]] bool isEpochDimension(const DimRef dimension) const {
    return (shapeDims_ && shapeDims_->epoch == dimension) ||
           (pathDims_ && pathDims_->epoch == dimension);
  }

  /// One cell of a handle's graph. By value like every other node: the shape
  /// is copied with its rules and boxes, so the closure owns what it reads and
  /// the source may be released, reclaimed or edited. The graph is closed over
  /// the shape and path dimensions only; a link on any other dimension is a
  /// position in a slice or a store, which a value does not have.
  void fillGraph(const std::size_t index, const CellRef cell) {
    HeldGraphNode node;
    if (arena_.valueKindOf(cell) == xanadu::ValueKind::OpHandle) {
      // A box: a rule's or step's d.vql.dim names a dimension, a shared nested
      // shape names another handle. Neither is a number in the image.
      const auto named = arena_.handleTarget(cell);
      if (!named || !arena_.contains(*named))
        refuse(std::format("shape reference cell {} names no cell", cell));
      node.image = HeldCellImage{.kind = xanadu::ValueKind::OpHandle,
                                 .bits = 0,
                                 .text = arena_.textOf(cell)};
      // A dimension is a cell on the d.dims rank, found again by its name.
      const auto rank = vm_.core().dims().dims;
      if (arena_.linked(*named, rank, DimVector::POS) ||
          arena_.linked(*named, rank, DimVector::NEG))
        node.namesDimension = arena_.textOf(*named);
      else
        node.names = discover(*named, Role::Graph);
    } else {
      node.image = imageOf(cell, "shape");
    }
    std::optional<CellRef> witness;
    bool marked = false;
    for (const auto &link : arena_.dimensionsOf(cell)) {
      const auto pos = link.neighbor(DimVector::POS);
      const auto neg = link.neighbor(DimVector::NEG);
      if (!pos && !neg) continue;
      if (!isHandleDimension(link.dim))
        refuse(std::format(
            "shape cell {} is linked on dimension {} ({}): a held closure "
            "copies a shape or path with its own dimensions and cannot name "
            "a live cell with a position",
            cell, link.dim, arena_.textOf(link.dim)));
      if ((shapeDims_ && link.dim == shapeDims_->marker) ||
          (pathDims_ && link.dim == pathDims_->marker))
        marked = true;
      if (isEpochDimension(link.dim)) {
        witness = pos;
        continue;
      }
      if (neg) static_cast<void>(discover(*neg, Role::Graph));
      if (pos)
        node.edges.push_back(
            HeldGraphEdge{.dimension = arena_.textOf(link.dim),
                          .target    = discover(*pos, Role::Graph)});
    }
    if (marked || witness) {
      // The arena's own rule: a cell it made is fresh while the epoch it was
      // minted in is the recorded one, a base cell always, and a cell with no
      // witness is refused.
      const auto fresh = arena_.freshness(cell, witness);
      if (fresh != ArenaManifold::Freshness::Fresh)
        refuse(std::format(
            "shape or path cell {} is stale ({}): its number was released "
            "and reused, or it was not made by a query of this session",
            cell, ArenaManifold::toString(fresh)));
      node.witnessed = true;
    }
    nodes_[index] = std::move(node);
  }

  void fillFrame(const std::size_t index, const CellRef cell) {
    const auto parsed = vm_.frameDescriptor(cell);
    if (!parsed)
      refuse(std::format("cell {} is not a frame descriptor: {}", cell,
                         parsed.error().message));
    HeldFrameNode node;
    node.entry = discover(*parsed->entry, Role::Op);
    for (const auto local : parsed->locals)
      node.locals.push_back(discover(local, Role::Data));
    const auto port = [&](const FramePort &p) {
      return HeldFramePort{.slot = discover(p.slot, Role::Data),
                           .kind = p.kind};
    };
    for (const auto &p : parsed->argumentPorts)
      node.argumentPorts.push_back(port(p));
    for (const auto &p : parsed->resultPorts)
      node.resultPorts.push_back(port(p));
    nodes_[index] = std::move(node);
  }

  void fillDescriptor(const std::size_t index, const CellRef cell) {
    const auto parsed = vm_.closureDescriptor(cell);
    if (!parsed)
      refuse(std::format("cell {} is not a closure descriptor: {}", cell,
                         parsed.error().message));
    HeldDescriptorNode node{.captureStreamCount  = parsed->captureStreamCount,
                            .minFormalCount      = parsed->minFormalCount,
                            .maxFormalCount      = parsed->maxFormalCount,
                            .frameInputs         = parsed->frameInputs,
                            .variadicFormalIndex = parsed->variadicFormalIndex,
                            .formalNames         = parsed->formalNames};
    if (parsed->frameDescriptor)
      node.frame = discover(*parsed->frameDescriptor, Role::Frame);
    nodes_[index] = std::move(node);
  }

  const VortexVM &vm_;
  const ArenaManifold &arena_;
  std::size_t nodeLimit_;
  std::optional<xanadu::vql::ShapeDimensions> shapeDims_;
  std::optional<xanadu::vql::PathDimensions> pathDims_;
  std::vector<HeldNode> nodes_;
  std::unordered_map<CellRef, std::size_t> memo_;
  std::vector<std::pair<std::size_t, CellRef>> pending_;
  /// Reference cells found as a JumpIndirect's operand, the only handle-valued
  /// cells a closure may hold.
  mutable std::unordered_set<CellRef> referenceCells_;
};

CellRef makeCopy(ArenaManifold &arena, const HeldCellImage &image) {
  const CellRef cell = arena.makeCell();
  if (!image.text.empty()) {
    const auto span = arena.intern(image.text);
    expectWritten(arena.setContent(
        cell, std::span<const xanadu::PrimediaSpan>{&span, 1}));
  }
  if (image.kind != xanadu::ValueKind::None || image.bits != 0)
    expectWritten(arena.setValueBits(cell, image.kind, image.bits));
  return cell;
}

} // namespace

std::expected<HeldClosureImage, HeldClosureRefusal>
captureClosure(const VortexVM &vm, const CellRef closureValue,
               const std::size_t nodeLimit, const WorkCharge charge) {
  const FuelSuspension fuel(vm.core().arena(), charge);
  try {
    return Capturer(vm, nodeLimit).run(closureValue);
  } catch (const Refused &refused) {
    return std::unexpected(HeldClosureRefusal{refused.message});
  }
}

namespace {

/// The links, the references and the witness of one copied shape or path cell.
/// The dimensions are found by name; assembleClosure names them before its
/// savepoint, so none is minted here.
std::optional<std::string> wireGraph(VortexVM &vm, const HeldGraphNode &node,
                                     const std::vector<CellRef> &cellOf,
                                     const std::size_t at) {
  auto &core        = vm.core();
  auto &arena       = core.arena();
  const CellRef own = cellOf[at];
  if (node.names && !core.setReference(own, cellOf[*node.names]))
    return "a shape reference cell could not be pointed at its copy";
  if (node.namesDimension) {
    const auto dimension = core.findDimension(*node.namesDimension);
    if (!dimension || !core.setReference(own, *dimension))
      return std::format("dimension {} is not named in this arena",
                         *node.namesDimension);
  }
  for (const auto &edge : node.edges) {
    const auto dimension = core.findDimension(edge.dimension);
    if (!dimension)
      return std::format("dimension {} is not named in this arena",
                         edge.dimension);
    expectWritten(
        arena.link(own, *dimension, DimVector::POS, cellOf[edge.target]));
  }
  if (node.witnessed) {
    const auto epoch = core.findDimension(xanadu::vql::viewEpochDimension);
    const auto box   = arena.mintWitness(own);
    if (!epoch || !box) return "a shape cell could not be given a witness";
    expectWritten(arena.link(own, *epoch, DimVector::POS, *box));
  }
  return std::nullopt;
}

/// The names of the dimensions @p image's shapes and paths are made of, so
/// the caller can name them before it takes a savepoint.
void graphDimensionNames(const HeldClosureImage &image,
                         std::vector<std::string> &names) {
  for (const auto &node : image.nodes) {
    const auto *graph = std::get_if<HeldGraphNode>(&node);
    if (!graph) continue;
    for (const auto &edge : graph->edges) names.push_back(edge.dimension);
    if (graph->namesDimension) names.push_back(*graph->namesDimension);
    if (graph->witnessed) names.emplace_back(xanadu::vql::viewEpochDimension);
  }
}

/// The cells of one closure image and the closure value over them, with the
/// witness box. The caller owns the savepoint, the dimension naming and the
/// pruning on a throw.
std::expected<CellRef, HeldClosureRefusal>
assembleOne(VortexVM &vm, const HeldClosureImage &image,
            const DimRef heldDimension) {
  auto &core  = vm.core();
  auto &arena = core.arena();
  std::vector<CellRef> cellOf(image.nodes.size());
  // Data and instruction cells first, then frames (a frame names its entry
  // and locals, and a body may name the frame back, so frames are reserved
  // before any wiring), then descriptors, then the edges.
  for (std::size_t at = 0; at < image.nodes.size(); ++at) {
    arena.consumeWork();
    if (const auto *data = std::get_if<HeldDataNode>(&image.nodes[at]))
      cellOf[at] = makeCopy(arena, data->image);
    else if (const auto *graph = std::get_if<HeldGraphNode>(&image.nodes[at]))
      cellOf[at] = makeCopy(arena, graph->image);
    else if (const auto *op = std::get_if<HeldOpNode>(&image.nodes[at])) {
      cellOf[at] = makeCopy(arena, op->image);
      vm.setOpcodeKind(cellOf[at], op->kind);
    } else if (std::holds_alternative<HeldFrameNode>(image.nodes[at])) {
      const auto reserved = vm.reserveFrameDescriptor();
      if (!reserved)
        return std::unexpected(HeldClosureRefusal{reserved.error().message});
      cellOf[at] = *reserved;
    }
  }
  const auto ports = [&](const std::vector<HeldFramePort> &held) {
    std::vector<FramePort> out;
    for (const auto &p : held) out.emplace_back(cellOf[p.slot], p.kind);
    return out;
  };
  for (std::size_t at = 0; at < image.nodes.size(); ++at) {
    const auto *frame = std::get_if<HeldFrameNode>(&image.nodes[at]);
    if (!frame) continue;
    FrameDescriptorSpec spec{.entry         = cellOf[frame->entry],
                             .argumentPorts = ports(frame->argumentPorts),
                             .resultPorts   = ports(frame->resultPorts)};
    for (const auto local : frame->locals) spec.locals.push_back(cellOf[local]);
    if (const auto done = vm.finalizeFrameDescriptor(cellOf[at], spec); !done)
      return std::unexpected(HeldClosureRefusal{done.error().message});
  }
  const auto specOf = [&](const HeldDescriptorNode &node) {
    ClosureDescriptorSpec spec{.captureStreamCount  = node.captureStreamCount,
                               .minFormalCount      = node.minFormalCount,
                               .maxFormalCount      = node.maxFormalCount,
                               .frameInputs         = node.frameInputs,
                               .variadicFormalIndex = node.variadicFormalIndex,
                               .formalNames         = node.formalNames};
    if (node.frame) spec.frameDescriptor = cellOf[*node.frame];
    return spec;
  };
  for (std::size_t at = 0; at < image.nodes.size(); ++at) {
    const auto *node = std::get_if<HeldDescriptorNode>(&image.nodes[at]);
    if (!node) continue;
    const auto made = vm.makeClosureDescriptor(specOf(*node));
    if (!made) return std::unexpected(HeldClosureRefusal{made.error().message});
    cellOf[at] = *made;
  }
  for (std::size_t at = 0; at < image.nodes.size(); ++at) {
    if (const auto *op = std::get_if<HeldOpNode>(&image.nodes[at])) {
      if (op->next)
        expectWritten(arena.link(cellOf[at], core.dims().spin, DimVector::POS,
                                 cellOf[*op->next]));
      for (const auto input : op->inputs)
        core.bindInput(cellOf[at], cellOf[input]);
      for (const auto output : op->outputs)
        core.bindOutput(cellOf[at], cellOf[output]);
      for (const auto condition : op->preconditions)
        core.attachPrecondition(cellOf[at], cellOf[condition]);
      for (const auto condition : op->postconditions)
        core.attachPostcondition(cellOf[at], cellOf[condition]);
    } else if (const auto *graph =
                   std::get_if<HeldGraphNode>(&image.nodes[at])) {
      if (const auto refused = wireGraph(vm, *graph, cellOf, at))
        return std::unexpected(HeldClosureRefusal{*refused});
    } else if (const auto *data = std::get_if<HeldDataNode>(&image.nodes[at])) {
      if (data->pipeline)
        core.attachPipeline(cellOf[at], cellOf[*data->pipeline]);
      if (data->names && !core.setReference(cellOf[at], cellOf[*data->names]))
        return std::unexpected(HeldClosureRefusal{
            "a reference cell could not be pointed at its copy"});
    }
  }
  std::vector<std::vector<CellRef>> actuals;
  for (const auto &stream : image.captures) {
    auto &cells = actuals.emplace_back();
    for (const auto index : stream) {
      arena.consumeWork();
      cells.push_back(cellOf[index]);
    }
  }
  const auto value = vm.makeClosureValue(cellOf[image.descriptor], actuals);
  if (!value) return std::unexpected(HeldClosureRefusal{value.error().message});
  const auto box = arena.mintWitness(*value);
  if (!box)
    return std::unexpected(
        HeldClosureRefusal{"the closure value is no cell of this arena"});
  expectWritten(arena.link(*value, heldDimension, DimVector::POS, *box));
  return *value;
}

} // namespace

std::expected<CellRef, HeldClosureRefusal>
assembleClosure(VortexVM &vm, const HeldClosureImage &image,
                const WorkCharge charge) {
  auto &core  = vm.core();
  auto &arena = core.arena();
  const FuelSuspension fuel(arena, charge);
  if (arena.outstandingMarks() != 0)
    return std::unexpected(HeldClosureRefusal{
        "a held closure is assembled outside a program area, and a mark is "
        "outstanding: cells minted now would be the program's"});
  // Named before the savepoint: naming writes the d.dims rank's tail, an older
  // cell, which a rollback would undo while the name is meant to stay.
  const DimRef heldDimension =
      core.findOrMintDimension(heldClosureDimensionName);
  const std::optional<DimRef> lensDimension =
      image.lens
          ? std::optional{core.findOrMintDimension(heldLensDimensionName)}
          : std::nullopt;
  std::vector<std::string> graphNames;
  graphDimensionNames(image, graphNames);
  if (image.lens && image.lens->put)
    graphDimensionNames(*image.lens->put, graphNames);
  for (const auto &name : graphNames) core.findOrMintDimension(name);
  try {
    zigzag::ArenaSavepoint savepoint(arena);
    const auto root = assembleOne(vm, image, heldDimension);
    if (!root) return std::unexpected(root.error());
    if (image.lens) {
      // The record is a cell of its own, as the witness box is, so a second
      // link on the root cannot evict a neighbour.
      const CellRef record = arena.makeCell();
      expectWritten(arena.link(*root, *lensDimension, DimVector::POS, record));
      if (image.lens->put) {
        const auto put = assembleOne(vm, *image.lens->put, heldDimension);
        if (!put) return std::unexpected(put.error());
        expectWritten(arena.link(record, *lensDimension, DimVector::POS, *put));
      }
    }
    savepoint.commit();
    return *root;
  } catch (const std::exception &) {
    vm.pruneAssemblyState();
    throw;
  }
}

std::expected<CellRef, HeldClosureRefusal>
holdClosure(VortexVM &vm, const CellRef closureValue,
            const std::size_t nodeLimit) {
  const auto image = captureClosure(vm, closureValue, nodeLimit);
  if (!image) return std::unexpected(image.error());
  return assembleClosure(vm, *image);
}

std::optional<DimRef> heldLensDimension(const VortexCore &core) {
  return core.findDimension(heldLensDimensionName);
}

std::optional<LensParts> lensOf(const VortexCore &core, const CellRef cell) {
  const auto dimension = heldLensDimension(core);
  if (!dimension) return std::nullopt;
  const auto &arena = core.arena();
  if (!arena.contains(cell)) return std::nullopt;
  const auto record = arena.linked(cell, *dimension, DimVector::POS);
  if (!record) return std::nullopt;
  return LensParts{.get = cell,
                   .put = arena.linked(*record, *dimension, DimVector::POS)};
}

std::optional<DimRef> heldClosureDimension(const VortexCore &core) {
  return core.findDimension(heldClosureDimensionName);
}

std::optional<ArenaManifold::ReleaseEpoch>
heldClosureEpoch(const ArenaManifold &arena, const DimRef heldDimension,
                 const CellRef cell) {
  const auto box = arena.linked(cell, heldDimension, DimVector::POS);
  if (!box) return std::nullopt;
  const auto epoch = arena.asInt64(*box);
  if (!epoch) return std::nullopt;
  return static_cast<ArenaManifold::ReleaseEpoch>(*epoch);
}

bool heldClosureIsCurrent(const ArenaManifold &arena,
                          const DimRef heldDimension, const CellRef cell) {
  const auto box = arena.linked(cell, heldDimension, DimVector::POS);
  return box && arena.freshness(cell, box) == ArenaManifold::Freshness::Fresh;
}

std::optional<std::string> heldClosureStaleReason(const VortexCore &core,
                                                  const CellRef cell) {
  const auto dimension = heldClosureDimension(core);
  if (!dimension) return std::nullopt;
  const auto &arena = core.arena();
  if (!arena.contains(cell) || !arena.linked(cell, *dimension, DimVector::POS))
    return std::nullopt;
  if (heldClosureIsCurrent(arena, *dimension, cell)) return std::nullopt;
  const auto recorded = heldClosureEpoch(arena, *dimension, cell);
  const auto now      = arena.epochOfCell(cell);
  return std::format(
      "held closure {} is stale: it was assembled in release epoch {} and "
      "the arena now reports {} for that number, so its cell numbers may "
      "name other cells",
      cell, recorded ? std::to_string(*recorded) : std::string{"(unreadable)"},
      now ? std::to_string(*now) : std::string{"(no cell)"});
}

} // namespace zigzag::vortex
