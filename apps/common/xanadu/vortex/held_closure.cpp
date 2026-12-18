#include "common/xanadu/vortex/held_closure.hpp"

#include <algorithm>
#include <format>
#include <unordered_map>
#include <unordered_set>

#include "common/xanadu/vortex/opcode_table.hpp"
#include "common/xanadu/vortex/path_cells.hpp"
#include "common/xanadu/vortex/shape_cells.hpp"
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

enum class Role : std::uint8_t {
  Data,
  Op,
  Frame,
  Descriptor,
  Graph,
  Closure,
  External,
  Dimension
};

constexpr Role roleOf(const HeldNode &node) {
  return static_cast<Role>(node.index());
}
static_assert(
    std::is_same_v<std::variant_alternative_t<0, HeldNode>, HeldDataNode> &&
    std::is_same_v<std::variant_alternative_t<1, HeldNode>, HeldOpNode> &&
    std::is_same_v<std::variant_alternative_t<2, HeldNode>, HeldFrameNode> &&
    std::is_same_v<std::variant_alternative_t<3, HeldNode>,
                   HeldDescriptorNode> &&
    std::is_same_v<std::variant_alternative_t<4, HeldNode>, HeldGraphNode> &&
    std::is_same_v<std::variant_alternative_t<5, HeldNode>, HeldClosureNode> &&
    std::is_same_v<std::variant_alternative_t<6, HeldNode>,
                   HeldExternalClosure> &&
    std::is_same_v<std::variant_alternative_t<7, HeldNode>, HeldDimensionNode>);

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
  case Role::Closure:
    return "a closure value";
  case Role::External:
    return "a reference to a held closure";
  case Role::Dimension:
    return "a dimension";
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

/// Settle and reclaim assemble closures as the engine's bookkeeping after a
/// program, so an Uncharged assembly spends none of any program's closure
/// budget and is not refused by a program that has spent it all: the count is
/// put aside for the call and restored, as the work fuel is.
class ClosureSpendSuspension {
public:
  ClosureSpendSuspension(VortexVM &vm, const WorkCharge charge)
      : vm_(vm), spent_(vm.closureSpend()),
        active_(charge == WorkCharge::Uncharged) {
    if (active_) vm_.beginProgram();
  }
  ClosureSpendSuspension(const ClosureSpendSuspension &)            = delete;
  ClosureSpendSuspension &operator=(const ClosureSpendSuspension &) = delete;
  ~ClosureSpendSuspension() {
    if (active_) vm_.restoreClosureSpend(spent_);
  }

private:
  VortexVM &vm_;
  VortexVM::ClosureSpend spent_;
  bool active_;
};

class Capturer {
public:
  Capturer(const VortexVM &vm, const std::size_t nodeLimit,
           const std::optional<std::uint32_t> referableBelow)
      : vm_(vm), arena_(vm.core().arena()), nodeLimit_(nodeLimit),
        referableBelow_(referableBelow),
        shapeDims_(zigzag::vortex::findShapeDimensions(vm.core())),
        pathDims_(zigzag::vortex::findPathDimensions(vm.core())) {}

  /// Every root through the one memo, so a closure two roots share, or one
  /// root captures from another, is one node. A root that is refused is rolled
  /// back by itself: the nodes it alone discovered leave with it and every
  /// other root keeps its own, which is what lets reclaim move the roots that
  /// can move.
  JointCapture run(const std::span<const CellRef> roots) {
    JointCapture out;
    // Sized once and filled by position rather than grown: growing a vector
    // of std::expected makes libc++ (Xcode's included) compare the
    // reverse_iterators it relocates with, and expected's own operator==
    // template is found for that comparison and recurses until the
    // constraint check fails to compile.
    out.perRoot = std::vector<std::expected<std::size_t, HeldClosureRefusal>>(
        roots.size(), std::unexpected(HeldClosureRefusal{}));
    roots_.insert(roots.begin(), roots.end());
    for (std::size_t at = 0; at < roots.size(); ++at) {
      const Snapshot snapshot{.nodes      = nodes_.size(),
                              .pending    = pending_.size(),
                              .order      = order_.size(),
                              .references = referenceLog_.size()};
      try {
        out.image.roots.push_back(captureRoot(roots[at], snapshot));
        out.perRoot[at] = out.image.roots.size() - 1;
      } catch (const Refused &refused) {
        rollback(snapshot);
        out.perRoot[at] = std::unexpected(HeldClosureRefusal{refused.message});
      }
    }
    out.image.closureOrder = std::move(order_);
    out.image.nodes        = std::move(nodes_);
    return out;
  }

private:
  struct Snapshot {
    std::size_t nodes{};
    std::size_t pending{};
    std::size_t order{};
    std::size_t references{};
  };

  /// One root's walk. Its node limit counts the nodes this root added, not the
  /// ones an earlier root already holds: a root pays for what it alone brings,
  /// so joining roots never refuses one that would be held by itself.
  std::size_t captureRoot(const CellRef root, const Snapshot &snapshot) {
    rootStart_      = snapshot.nodes;
    const auto node = discover(root, Role::Closure);
    drain();
    orderNewClosures(node, snapshot.nodes);
    return node;
  }

  void rollback(const Snapshot &snapshot) {
    for (auto at = snapshot.pending; at < pending_.size(); ++at)
      memo_.erase(pending_[at].second);
    pending_.resize(snapshot.pending);
    drained_ = snapshot.pending;
    for (auto at = snapshot.nodes; at < nodes_.size(); ++at)
      closureCells_.erase(at);
    nodes_.erase(nodes_.begin() + static_cast<std::ptrdiff_t>(snapshot.nodes),
                 nodes_.end());
    colour_.resize(std::min(colour_.size(), snapshot.nodes));
    order_.resize(snapshot.order);
    for (auto at = snapshot.references; at < referenceLog_.size(); ++at)
      referenceCells_.erase(referenceLog_[at]);
    referenceLog_.resize(snapshot.references);
  }

  /// A captured cell is copied on its own, never shared with an operand: by
  /// value means the closure owns that copy, so two captures of one source are
  /// two cells and rebinding one cannot reach the other.
  std::size_t capture(const CellRef cell) {
    if (isRuntimeObject(cell)) return closureNode(cell, "captured");
    for (const auto &link : arena_.dimensionsOf(cell))
      if (link.neighbor(DimVector::POS) || link.neighbor(DimVector::NEG))
        refuse(std::format(
            "captured cell {} is linked on dimension {}: a held closure "
            "captures a value, and a position in a slice is not one",
            cell, link.dim));
    return add(HeldDataNode{.image = imageOf(cell, "captured")}, std::nullopt);
  }

  /// The node of a closure value, or a refusal for the other runtime object,
  /// a bindings record, which names its cells by number all the same and has
  /// no assembly that rewrites them.
  std::size_t closureNode(const CellRef cell, const std::string_view what) {
    if (!vm_.closureValue(cell))
      refuse(std::format("{} cell {} is a bindings record or another runtime "
                         "object, which names cells by number; a held "
                         "closure copies closure values and plain values",
                         what, cell));
    if (const auto held = referenceTo(cell)) return *held;
    return discover(cell, Role::Closure);
  }

  /// The node that names @p cell instead of copying it (N3), when it is a
  /// closure an earlier assembly already held and the arena keeps in place:
  /// below the number settle's mark or reclaim's floor leaves alone, and
  /// either a cell of the base (fresh by definition) or a held closure whose
  /// own witness still holds. A stale one is refused by name, as copying it
  /// would be. Never a root, which is copied (a root a closure also captures
  /// is the one node both name), and never a closure with no witness, which
  /// nothing can tell from a reused number: that one is copied as before.
  std::optional<std::size_t> referenceTo(const CellRef cell) {
    if (!referableBelow_ || roots_.contains(cell)) return std::nullopt;
    if (const auto found = memo_.find(cell); found != memo_.end())
      return roleOf(nodes_[found->second]) == Role::External
                 ? std::optional{found->second}
                 : std::nullopt;
    // A cell of the base has no dense number of the arena's own: it never
    // moves, whatever the floor.
    if (const auto dense = arena_.denseOf(cell);
        dense && *dense >= *referableBelow_)
      return std::nullopt;
    if (const auto stale = heldClosureStaleReason(vm_.core(), cell))
      refuse(*stale);
    const auto held = heldClosureDimension(vm_.core());
    const auto box =
        held ? arena_.linked(cell, *held, DimVector::POS) : std::nullopt;
    if (arena_.freshness(cell, box) != ArenaManifold::Freshness::Fresh)
      return std::nullopt;
    return discover(cell, Role::External);
  }

  /// One closure value's records as a node: the descriptor, each captured
  /// stream and the lens put when it is a lens's get. Shared by the image's
  /// root and every nested closure.
  HeldClosureNode readClosure(const CellRef cell) {
    // First: a stale root's records may read as another closure's.
    if (const auto stale = heldClosureStaleReason(vm_.core(), cell))
      refuse(*stale);
    const auto parsed = vm_.closureValue(cell);
    if (!parsed)
      refuse(std::format("cell {} is not a closure value: {}", cell,
                         parsed.error().message));
    HeldClosureNode node;
    node.descriptor = discover(*parsed->descriptor, Role::Descriptor);
    for (const auto &stream : parsed->captures) {
      auto &indices = node.captures.emplace_back();
      for (const auto captured : stream) indices.push_back(capture(captured));
    }
    // The get root is the lens, so capturing it captures the put root it
    // reaches through the record. The put is a closure node like any other
    // and keeps its own witness.
    if (const auto lens = lensOf(vm_.core(), cell)) {
      node.lens = HeldLensPart{};
      if (lens->put) node.lens->put = discover(*lens->put, Role::Closure);
    }
    return node;
  }

  void fillClosure(const std::size_t index, const CellRef cell) {
    nodes_[index] = readClosure(cell);
  }

  /// The closure nodes @p of names: captured closures and the lens put.
  [[nodiscard]] std::vector<std::size_t>
  closureChildren(const std::vector<std::vector<std::size_t>> &captures,
                  const std::optional<HeldLensPart> &lens,
                  const std::vector<HeldNode> &nodes) const {
    std::vector<std::size_t> out;
    for (const auto &stream : captures)
      for (const auto index : stream)
        if (roleOf(nodes[index]) == Role::Closure) out.push_back(index);
    if (lens && lens->put) out.push_back(*lens->put);
    return out;
  }

  /// Extends the inner-first order with the closure nodes @p from onward, by
  /// an iterative three-colour walk (a grey node met again is a cycle, so none
  /// is walked twice and none recurses). Nodes before @p from belong to
  /// earlier roots and are already black, and none of them can name a later
  /// node, so the walk never leaves the new ones.
  void orderNewClosures(const std::size_t root, const std::size_t from) {
    enum : std::uint8_t { White, Grey, Black };
    colour_.resize(nodes_.size(), White);
    struct Visit {
      std::size_t node;
      std::vector<std::size_t> children;
      std::size_t next{};
    };
    std::vector<Visit> stack;
    const auto childrenOf = [&](const std::size_t node) {
      const auto &closure = std::get<HeldClosureNode>(nodes_[node]);
      return closureChildren(closure.captures, closure.lens, nodes_);
    };
    const auto visit = [&](const std::size_t start) {
      if (colour_[start] != White) return;
      colour_[start] = Grey;
      stack.push_back({start, childrenOf(start)});
      while (!stack.empty()) {
        auto &top = stack.back();
        if (top.next == top.children.size()) {
          colour_[top.node] = Black;
          order_.push_back(top.node);
          stack.pop_back();
          continue;
        }
        const auto child = top.children[top.next++];
        if (colour_[child] == Grey) {
          const auto named = closureCells_.at(child);
          const auto by    = closureCells_.at(top.node);
          refuse(named == by ? std::format("closure {} captures itself", named)
                             : std::format("closure {} captures itself through "
                                           "closure {}",
                                           named, by));
        }
        if (colour_[child] != White) continue;
        colour_[child] = Grey;
        stack.push_back({child, childrenOf(child)});
      }
    };
    visit(root);
    // A closure only an instruction's operand names (a closure constant).
    for (std::size_t index = from; index < nodes_.size(); ++index)
      if (closureCells_.contains(index)) visit(index);
  }

  std::size_t add(HeldNode node, const std::optional<CellRef> memo) {
    if (nodes_.size() - rootStart_ >= nodeLimit_)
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
    case Role::Closure: {
      const auto index = add(HeldClosureNode{}, cell);
      closureCells_.emplace(index, cell);
      return index;
    }
    case Role::External:
      // Named by the arena's own answer, which a cell it contains always has.
      return add(
          HeldExternalClosure{.cell  = cell,
                              .epoch = arena_.epochOfCell(cell).value_or(0)},
          cell);
    case Role::Dimension:
      return add(HeldDimensionNode{.name = arena_.textOf(cell)}, cell);
    }
    refuse("unknown node role");
  }

  void drain() {
    // An index loop: filling a node discovers more, which appends.
    for (; drained_ < pending_.size(); ++drained_) {
      const auto [index, cell] = pending_[drained_];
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
      case Role::Closure:
        fillClosure(index, cell);
        break;
      case Role::External:
      case Role::Dimension:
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
      refuse(std::format("operand cell {} is a runtime object read as plain "
                         "data, which names cells by number",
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

  /// Whether @p operand, at place @p at of @p kind, is a dimension the table
  /// says the opcode reads (a constant one: a computed one is a register).
  [[nodiscard]] bool isDimensionOperand(const OpcodeKind kind,
                                        const std::size_t at,
                                        const CellRef operand,
                                        const std::size_t inputCount,
                                        const std::size_t outputCount) const {
    if (!operandNamesDimension(kind, inputCount, outputCount, at)) return false;
    return vm_.core().findDimension(arena_.textOf(operand)) ==
           std::optional{operand};
  }

  [[nodiscard]] Role operandRole(const OpcodeKind kind, const std::size_t at,
                                 const CellRef operand,
                                 const std::size_t inputCount,
                                 const std::size_t outputCount) const {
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
        if (referenceCells_.insert(operand).second)
          referenceLog_.push_back(operand);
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
         kind == OpcodeKind::TailInvokeFrame ||
         kind == OpcodeKind::PushGuard) &&
        at == 0)
      return Role::Frame;
    if (handleOperandOf(kind) == at && carriesHandleMarker(operand))
      return Role::Graph;
    if (isDimensionOperand(kind, at, operand, inputCount, outputCount))
      return Role::Dimension;
    if (isRuntimeObject(operand)) {
      if (vm_.closureDescriptor(operand)) return Role::Descriptor;
      if (vm_.closureValue(operand)) return Role::Closure;
      refuse(std::format("operand cell {} is a bindings record or another "
                         "runtime object, which names cells by number",
                         operand));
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
    const auto inputs  = core.inputsOf(cell);
    const auto outputs = core.outputsOf(cell);
    for (std::size_t at = 0; at < inputs.size(); ++at)
      node.inputs.push_back(
          discover(inputs[at], operandRole(*kind, at, inputs[at], inputs.size(),
                                           outputs.size())));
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
    return in(shapeDims_, &zigzag::vortex::ShapeDimensions::marker,
              &zigzag::vortex::ShapeDimensions::rule,
              &zigzag::vortex::ShapeDimensions::kind,
              &zigzag::vortex::ShapeDimensions::to,
              &zigzag::vortex::ShapeDimensions::neg,
              &zigzag::vortex::ShapeDimensions::bidir,
              &zigzag::vortex::ShapeDimensions::dir,
              &zigzag::vortex::ShapeDimensions::target,
              &zigzag::vortex::ShapeDimensions::voided,
              &zigzag::vortex::ShapeDimensions::nested,
              &zigzag::vortex::ShapeDimensions::late,
              &zigzag::vortex::ShapeDimensions::via,
              &zigzag::vortex::ShapeDimensions::dim,
              &zigzag::vortex::ShapeDimensions::epoch) ||
           in(pathDims_, &zigzag::vortex::PathDimensions::marker,
              &zigzag::vortex::PathDimensions::step,
              &zigzag::vortex::PathDimensions::dir,
              &zigzag::vortex::PathDimensions::bidir,
              &zigzag::vortex::PathDimensions::clamp,
              &zigzag::vortex::PathDimensions::dim,
              &zigzag::vortex::PathDimensions::epoch);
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
  std::optional<std::uint32_t> referableBelow_;
  std::unordered_set<CellRef> roots_;
  std::optional<zigzag::vortex::ShapeDimensions> shapeDims_;
  std::optional<zigzag::vortex::PathDimensions> pathDims_;
  std::vector<HeldNode> nodes_;
  std::unordered_map<CellRef, std::size_t> memo_;
  std::vector<std::pair<std::size_t, CellRef>> pending_;
  /// How much of pending_ is filled in; a refused root resets it.
  std::size_t drained_{};
  /// Where the root being walked began, for its own node limit.
  std::size_t rootStart_{};
  /// Colours and post-order of the closure nodes, across roots.
  std::vector<std::uint8_t> colour_;
  std::vector<std::size_t> order_;
  /// The order reference cells were first seen in, so a refused root can take
  /// back what it added to referenceCells_.
  mutable std::vector<CellRef> referenceLog_;
  /// The source cell of each closure node, to name it in a cycle's refusal.
  std::unordered_map<std::size_t, CellRef> closureCells_;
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

JointCapture
captureClosures(const VortexVM &vm, const std::span<const CellRef> roots,
                const std::size_t nodeLimit, const WorkCharge charge,
                const std::optional<std::uint32_t> referableBelow) {
  const FuelSuspension fuel(vm.core().arena(), charge);
  return Capturer(vm, nodeLimit, referableBelow).run(roots);
}

std::expected<HeldClosureImage, HeldClosureRefusal>
captureClosure(const VortexVM &vm, const CellRef closureValue,
               const std::size_t nodeLimit, const WorkCharge charge,
               const std::optional<std::uint32_t> referableBelow) {
  auto joint = captureClosures(vm, std::span<const CellRef>{&closureValue, 1},
                               nodeLimit, charge, referableBelow);
  if (!joint.perRoot.front())
    return std::unexpected(joint.perRoot.front().error());
  return std::move(joint.image);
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
    const auto epoch = core.findDimension(zigzag::vortex::viewEpochDimension);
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
    if (const auto *dimension = std::get_if<HeldDimensionNode>(&node))
      names.push_back(dimension->name);
    const auto *graph = std::get_if<HeldGraphNode>(&node);
    if (!graph) continue;
    for (const auto &edge : graph->edges) names.push_back(edge.dimension);
    if (graph->namesDimension) names.push_back(*graph->namesDimension);
    if (graph->witnessed)
      names.emplace_back(zigzag::vortex::viewEpochDimension);
  }
}

/// The cells of one closure image and the closure value over them, with the
/// witness box. The caller owns the savepoint, the dimension naming and the
/// pruning on a throw.
std::expected<std::vector<CellRef>, HeldClosureRefusal>
assembleOne(VortexVM &vm, const HeldClosureImage &image,
            const DimRef heldDimension,
            const std::optional<DimRef> lensDimension,
            const std::optional<DimRef> usesDimension) {
  auto &core  = vm.core();
  auto &arena = core.arena();
  std::vector<CellRef> cellOf(image.nodes.size());
  std::size_t closureNodes = 0;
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
    } else if (std::holds_alternative<HeldClosureNode>(image.nodes[at]))
      ++closureNodes;
    else if (const auto *external =
                 std::get_if<HeldExternalClosure>(&image.nodes[at])) {
      // The number was taken at capture. Nothing since may have given it to
      // another cell: refused by name here, so no closure is ever built over
      // a number that no longer names the closure it was read from.
      if (!arena.witnessHolds(external->cell, external->epoch))
        return std::unexpected(HeldClosureRefusal{std::format(
            "closure {} was held when this image was read, and the arena now "
            "reports another epoch for that number",
            external->cell)});
      cellOf[at] = external->cell;
    } else if (const auto *dimension =
                   std::get_if<HeldDimensionNode>(&image.nodes[at])) {
      const auto found = core.findDimension(dimension->name);
      if (!found)
        return std::unexpected(HeldClosureRefusal{std::format(
            "dimension {} is not named in this arena", dimension->name)});
      cellOf[at] = *found;
    }
  }
  if (closureNodes != image.closureOrder.size())
    return std::unexpected(HeldClosureRefusal{
        "the image's closure order does not list each closure node once"});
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
  // The closure value of a node, its witness box and, for a lens's get, the
  // record that reaches its put. Every closure node, a root or not, goes
  // through this one writer.
  const auto closureOver =
      [&](const std::size_t descriptor,
          const std::vector<std::vector<std::size_t>> &captures,
          const std::optional<HeldLensPart> &lens,
          const std::vector<bool> &assembled)
      -> std::expected<CellRef, HeldClosureRefusal> {
    std::vector<std::vector<CellRef>> actuals;
    std::vector<std::size_t> uses;
    for (const auto &stream : captures) {
      auto &cells = actuals.emplace_back();
      for (const auto index : stream) {
        if (std::holds_alternative<HeldExternalClosure>(image.nodes[index]) &&
            std::ranges::find(uses, index) == uses.end())
          uses.push_back(index);
        arena.consumeWork();
        if (!assembled[index])
          return std::unexpected(HeldClosureRefusal{std::format(
              "closure node {} is assembled before a closure it captures",
              index)});
        cells.push_back(cellOf[index]);
      }
    }
    const auto value = vm.makeClosureValue(cellOf[descriptor], actuals);
    if (!value)
      return std::unexpected(HeldClosureRefusal{value.error().message});
    const auto box = arena.mintWitness(*value);
    if (!box)
      return std::unexpected(
          HeldClosureRefusal{"the closure value is no cell of this arena"});
    expectWritten(arena.link(*value, heldDimension, DimVector::POS, *box));
    if (!uses.empty() && !usesDimension)
      return std::unexpected(HeldClosureRefusal{
          "the image references a held closure and names no uses dimension"});
    // The reference cell is the cell form of the number the closure's record
    // holds, so export and promote carry it with the rest; the box beside it
    // is that number's witness for this closure, read where it is applied.
    CellRef last = *value;
    for (const auto index : uses) {
      const CellRef reference = arena.makeCell();
      if (!core.setReference(reference, cellOf[index]))
        return std::unexpected(HeldClosureRefusal{
            "a reference to a held closure could not be pointed at it"});
      const auto witness = arena.mintWitness(cellOf[index]);
      if (!witness)
        return std::unexpected(HeldClosureRefusal{
            "a held closure the image references is no cell of this arena"});
      expectWritten(
          arena.link(last, *usesDimension, DimVector::POS, reference));
      expectWritten(
          arena.link(reference, *usesDimension, DimVector::POS, *witness));
      last = *witness;
    }
    if (lens) {
      // The record is a cell of its own, as the witness box is, so a second
      // link on the root cannot evict a neighbour.
      const CellRef record = arena.makeCell();
      expectWritten(arena.link(*value, *lensDimension, DimVector::POS, record));
      if (lens->put) {
        if (!assembled[*lens->put])
          return std::unexpected(HeldClosureRefusal{std::format(
              "closure node {} is assembled before the lens put it names",
              *lens->put)});
        expectWritten(arena.link(record, *lensDimension, DimVector::POS,
                                 cellOf[*lens->put]));
      }
    }
    return *value;
  };
  // Inner first: every closure a node captures, or puts, is already a cell.
  // Closure values need only descriptors and data cells, so they come before
  // the wiring below, which an instruction's closure operand then names.
  std::vector<bool> assembled(image.nodes.size(), false);
  for (std::size_t at = 0; at < image.nodes.size(); ++at)
    assembled[at] = !std::holds_alternative<HeldClosureNode>(image.nodes[at]);
  for (const auto at : image.closureOrder) {
    const auto *node = at < image.nodes.size()
                           ? std::get_if<HeldClosureNode>(&image.nodes[at])
                           : nullptr;
    if (!node || assembled[at])
      return std::unexpected(HeldClosureRefusal{
          "the image's closure order names a node twice or not a closure"});
    const auto made =
        closureOver(node->descriptor, node->captures, node->lens, assembled);
    if (!made) return std::unexpected(made.error());
    cellOf[at]    = *made;
    assembled[at] = true;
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
  std::vector<CellRef> roots;
  for (const auto at : image.roots) {
    if (at >= image.nodes.size() ||
        !std::holds_alternative<HeldClosureNode>(image.nodes[at]))
      return std::unexpected(HeldClosureRefusal{
          "the image's root names a node that is not a closure"});
    roots.push_back(cellOf[at]);
  }
  return roots;
}

} // namespace

std::expected<std::vector<CellRef>, HeldClosureRefusal>
assembleClosures(VortexVM &vm, const HeldClosureImage &image,
                 const WorkCharge charge) {
  auto &core  = vm.core();
  auto &arena = core.arena();
  const FuelSuspension fuel(arena, charge);
  const ClosureSpendSuspension spend(vm, charge);
  if (arena.outstandingMarks() != 0)
    return std::unexpected(HeldClosureRefusal{
        "a held closure is assembled outside a program area, and a mark is "
        "outstanding: cells minted now would be the program's"});
  // Named before the savepoint: naming writes the d.dims rank's tail, an older
  // cell, which a rollback would undo while the name is meant to stay.
  const DimRef heldDimension =
      core.findOrMintDimension(heldClosureDimensionName);
  const bool usesLens =
      std::ranges::any_of(image.nodes, [](const HeldNode &node) {
        const auto *closure = std::get_if<HeldClosureNode>(&node);
        return closure && closure->lens;
      });
  const std::optional<DimRef> lensDimension =
      usesLens ? std::optional{core.findOrMintDimension(heldLensDimensionName)}
               : std::nullopt;
  // Named with d.vortex.held, whether or not this image references a closure:
  // naming writes the d.dims tail (an older cell), so a collection after it
  // declines once and pins what is below. Naming it on a later query's first
  // reference would cost a session a second such pin; named together, the
  // first hold is the only one.
  const std::optional<DimRef> usesDimension =
      core.findOrMintDimension(heldClosureUsesDimensionName);
  std::vector<std::string> graphNames;
  graphDimensionNames(image, graphNames);
  for (const auto &name : graphNames) core.findOrMintDimension(name);
  try {
    zigzag::ArenaSavepoint savepoint(arena);
    auto roots =
        assembleOne(vm, image, heldDimension, lensDimension, usesDimension);
    if (!roots) return std::unexpected(roots.error());
    savepoint.commit();
    return roots;
  } catch (const std::exception &) {
    vm.pruneAssemblyState();
    throw;
  }
}

std::expected<CellRef, HeldClosureRefusal>
assembleClosure(VortexVM &vm, const HeldClosureImage &image,
                const WorkCharge charge) {
  if (image.roots.size() != 1)
    return std::unexpected(HeldClosureRefusal{std::format(
        "assembleClosure takes an image of one root, this one has {}",
        image.roots.size())});
  auto roots = assembleClosures(vm, image, charge);
  if (!roots) return std::unexpected(roots.error());
  return roots->front();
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

namespace {

/// The first closure @p cell references (d.vortex.uses) whose number no longer
/// names the cell it was taken for: the rank's reference cell names it and the
/// box beside it holds its epoch. The walk is bounded by the arena's cell
/// count, so a rank forged into a ring ends in a refusal and not a hang.
std::optional<std::string> staleReference(const VortexCore &core,
                                          const CellRef cell) {
  const auto dimension = core.findDimension(heldClosureUsesDimensionName);
  if (!dimension) return std::nullopt;
  const auto &arena = core.arena();
  auto at           = arena.linked(cell, *dimension, DimVector::POS);
  for (std::size_t seen = 0; at; ++seen) {
    if (seen > arena.cellCount())
      return std::format("held closure {} has a ring in its references", cell);
    const auto box    = arena.linked(*at, *dimension, DimVector::POS);
    const auto target = arena.handleTarget(*at);
    if (!box || !target)
      return std::format(
          "held closure {} has a reference cell {} that names no closure or "
          "has no witness",
          cell, *at);
    const auto fresh = arena.freshness(*target, box);
    if (fresh != ArenaManifold::Freshness::Fresh)
      return std::format(
          "held closure {} is stale: the closure it captured at cell {} is "
          "{} (its number was released and may name another cell now)",
          cell, *target, ArenaManifold::toString(fresh));
    at = arena.linked(*box, *dimension, DimVector::POS);
  }
  return std::nullopt;
}

} // namespace

std::optional<std::string> heldClosureStaleReason(const VortexCore &core,
                                                  const CellRef cell) {
  const auto dimension = heldClosureDimension(core);
  if (!dimension) return std::nullopt;
  const auto &arena = core.arena();
  if (!arena.contains(cell) || !arena.linked(cell, *dimension, DimVector::POS))
    return std::nullopt;
  if (heldClosureIsCurrent(arena, *dimension, cell))
    return staleReference(core, cell);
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
