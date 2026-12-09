/**
 * @file held_closure.hpp
 * @brief A closure kept by the session, assembled outside any program area.
 *
 * A closure's descriptor, frame, body and captured environment are arena cells,
 * and a program area releases every cell minted after its mark, so a closure a
 * query made dies with the query (or pins the whole program, which is what
 * settle does today). A *held* closure is the same object assembled from a
 * by-value image of the closure, at a point where no mark is outstanding: every
 * cell of it sits below the next program's mark, so a release cannot take it
 * and the VM calls it with the ordinary ApplyClosure.
 *
 * Capture and assembly are two steps because the source dies with its program:
 * capture() is read-only and may run inside the program area, assemble() runs
 * after the release and refuses while a mark is outstanding. hold() is the two
 * together for a source that is still there.
 *
 * Captures are by value. A captured cell becomes a fresh cell with the same
 * content and value and no links; what may and may not be captured is listed
 * on capture() and each refusal names its cell. The image owns copies and no
 * cell number, so it stays valid whatever happens to the source.
 *
 * A shape or path a body applies (the handle operand of ApplyPath, ShapeHolds,
 * ApplyShape and ShapeProject) is copied by value too, with the rules, boxes,
 * nested shapes and path steps it owns, and the copy is given a witness of its
 * own. That is the by-value ruling of computed shape rules (route (a): a value
 * is copied where it is made, never shared), applied to the handle; a shape is
 * not held by reference because a reference to a cell the source's program
 * minted would dangle at the release this image exists to survive.
 *
 * Cells and dimensions, not a blob. A held closure is the closure value the
 * VM already reads, plus one link on d.vortex.held from its root to a box cell
 * holding the release epoch the root was minted in. The box is a cell of its
 * own, as d.vql.dim's boxes are, so the link cannot evict a neighbour; the
 * epoch is the witness a later card (copy-out and reclaim of a held closure)
 * reads to tell the closure it recorded from a number reused after a release.
 *
 * Not mesh-pure: a held closure is applied by ApplyClosure or CheckClosureCall,
 * whose rows in opcode_table.hpp refuse the mesh. It is exportable: it is
 * ordinary cells, so exportProgram writes it with the rest and a loaded arena
 * finds it fresh (its cells are base cells); only a stale one is refused.
 *
 * Settle carries a closure a query made out by capture() before the release and
 * assemble() after it, and reclaim moves a held closure the same way (capture,
 * collect, assemble): a move is a new assembly, so its witness is the new
 * epoch. A held closure whose witness no longer matches is refused by name
 * wherever it is applied (heldClosureStaleReason). A closure captured by a
 * held closure is copied into the image as a closure node, except one an
 * earlier assembly already held and the arena keeps in place, which the image
 * names (HeldExternalClosure, the d.vortex.uses rank) so it stays the same
 * closure. See vql-shape-dispatch-design.md sections 11.12 and 11.13 and
 * vortex-nested-closures.md sections 14 to 16.
 */
#ifndef COMMON_XANADU_VORTEX_HELD_CLOSURE_HPP
#define COMMON_XANADU_VORTEX_HELD_CLOSURE_HPP

#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include "common/xanadu/vortex/held_closure_limits.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"

namespace zigzag::vortex {

/// The dimension a held closure's root links on, to its epoch box.
inline constexpr std::string_view heldClosureDimensionName = "d.vortex.held";

/// The dimension a held closure's references to closures an earlier assembly
/// already held are filed on: from the root, a rank of alternating cells, a
/// reference cell naming the held closure and then the scalar box holding the
/// epoch that closure's number was taken in. See HeldExternalClosure.
inline constexpr std::string_view heldClosureUsesDimensionName =
    "d.vortex.uses";

/// The dimension a lens's get root links on, to its lens record. See
/// lensOf().
inline constexpr std::string_view heldLensDimensionName = "d.vortex.lens";

/// ApplyLens's operand counts: the lens and the subject read through get, and
/// the replacement as a third writes through put.
inline constexpr std::size_t applyLensGetInputs = 2;
inline constexpr std::size_t applyLensPutInputs = 3;

/// Whether capturing or assembling charges the arena's work fuel. A direct
/// caller pays, one unit per node. Settle and reclaim are the engine's own
/// bookkeeping after a run: fuel they spent would be taken from whatever reads
/// the run's results next (the mesh evaluators run settle under execution
/// limits and then read the answer), and an exhausted budget after the release
/// would lose a closure already read. They ask for Uncharged, which suspends
/// the fuel for the call and restores it; the walk is still bounded by the
/// node limit.
enum class WorkCharge : std::uint8_t { Charged, Uncharged };

/// Why a closure could not be held, in words that name the cell or the rule.
struct HeldClosureRefusal {
  std::string message;
};

/// A cell copied by value: content, kind and bits, and no links.
struct HeldCellImage {
  xanadu::ValueKind kind{xanadu::ValueKind::None};
  std::uint64_t bits{};
  std::string text;
};

/// A plain operand, local or captured cell. A pipeline head rides on it when
/// the cell heads one (the +d.spin link a parameter cell carries).
struct HeldDataNode {
  HeldCellImage image;
  std::optional<std::size_t> pipeline;
  /// The instruction node a reference cell (a JumpIndirect's operand) names,
  /// so the copy points at its own copy of the instruction and not the
  /// source's.
  std::optional<std::size_t> names;
};

/// An instruction cell and its code edges, by node index.
struct HeldOpNode {
  OpcodeKind kind{};
  HeldCellImage image;
  std::optional<std::size_t> next;
  std::vector<std::size_t> inputs;
  std::vector<std::size_t> outputs;
  std::vector<std::size_t> preconditions;
  std::vector<std::size_t> postconditions;
};

struct HeldFramePort {
  std::size_t slot{};
  FramePortKind kind{FramePortKind::Cell};
};

struct HeldFrameNode {
  std::size_t entry{};
  std::vector<std::size_t> locals;
  std::vector<HeldFramePort> argumentPorts;
  std::vector<HeldFramePort> resultPorts;
};

struct HeldDescriptorNode {
  std::optional<std::size_t> frame;
  std::size_t captureStreamCount{};
  std::size_t minFormalCount{};
  std::size_t maxFormalCount{};
  std::vector<ClosureFrameInput> frameInputs;
  std::optional<std::size_t> variadicFormalIndex;
  std::optional<std::vector<std::optional<std::string>>> formalNames;
};

/// One cell of a shape or path handle's graph (the rules, their boxes, the
/// nested shapes, the path steps), copied by value. A handle is its cells, so
/// the image carries them as it carries an operand: content and value, and the
/// links between the copies named by the dimension's text, since the image
/// holds no cell number of any arena.
struct HeldGraphEdge {
  std::string dimension;
  std::size_t target{};
};

struct HeldGraphNode {
  HeldCellImage image;
  /// Positive-direction links only: the negative end of each is the other
  /// copy's own entry.
  std::vector<HeldGraphEdge> edges;
  /// A reference cell (a shared nested shape): the graph node it names.
  std::optional<std::size_t> names;
  /// A reference cell naming a dimension (a rule's or step's d.vql.dim box):
  /// the dimension's name, found again where the image is assembled.
  std::optional<std::string> namesDimension;
  /// The cell carried a freshness witness (it is a shape or a path). The copy
  /// is a new cell, so it is given a witness of its own at assembly and the
  /// source's box is not copied.
  bool witnessed{false};
};

/// A lens is its get callback (the closure itself) plus a record cell the
/// callback's root links to; the record links on to the put callback's root
/// when there is one. The put callback is a closure node of the same image
/// (so it shares the image's one node limit and its memo), and a lens moves
/// and settles through the same capture and assembly a closure does.
struct HeldLensPart {
  /// The closure node of the put callback.
  std::optional<std::size_t> put;
};

/// A closure value nested in the image, copied by value: its own descriptor
/// and captures by node index, and the lens record when it is a lens's get.
/// Memoised by source cell like every node, so a closure two others capture is
/// one node, and assembled inner-first (HeldClosureImage::closureOrder) with a
/// witness box of its own, because ApplyClosure checks only the handle it
/// applies and a nested closure is applied from a body.
struct HeldClosureNode {
  std::size_t descriptor{};
  std::vector<std::vector<std::size_t>> captures;
  std::optional<HeldLensPart> lens;
};

/// A closure captured by a closure that an earlier assembly already held, and
/// that cannot move: the image names it instead of copying it, so the new
/// closure captures that very closure (N3). The one node that holds a cell
/// number; it holds the epoch the number was taken in beside it, and assembly
/// refuses by name when that epoch no longer holds. It is a leaf of the
/// closure graph: no walk goes through it, so it adds one node to the count
/// whatever it holds, and it takes no part in a cycle (it is older than every
/// closure that names it).
struct HeldExternalClosure {
  CellRef cell{};
  ArenaManifold::ReleaseEpoch epoch{};
};

/// A dimension an instruction names as an operand. A dimension is shared, never
/// copied: the copy's operand is the dimension of that name in the arena that
/// assembles the image, so the image carries the name and no cell number.
struct HeldDimensionNode {
  std::string name;
};

using HeldNode =
    std::variant<HeldDataNode, HeldOpNode, HeldFrameNode, HeldDescriptorNode,
                 HeldGraphNode, HeldClosureNode, HeldExternalClosure,
                 HeldDimensionNode>;

/// An owned, by-value copy of one or more closure values: no cell number of
/// any arena. The roots are closure nodes like any other, so a closure one
/// root captures from another is that other's node, and the image assembles it
/// once (joint capture, N2).
struct HeldClosureImage {
  std::vector<HeldNode> nodes;
  /// The closure node of each root, in the order the roots were accepted.
  std::vector<std::size_t> roots;
  /// The indices of the closure nodes, inner first: every closure a node
  /// captures, or puts, comes before it. Computed iteratively at capture (the
  /// same pass refuses a cycle), so assembly follows it with no recursion.
  std::vector<std::size_t> closureOrder;
};

/// What captureClosures() read: one image, and for each root asked for either
/// its position in image.roots or the refusal that kept it out. A refused root
/// leaves nothing in the image, so the others stay held.
struct JointCapture {
  HeldClosureImage image;
  std::vector<std::expected<std::size_t, HeldClosureRefusal>> perRoot;
};

/**
 * @brief Read every root of @p roots into one image through one memo, so a
 * closure that several roots share (or that one root captures from another)
 * becomes one held closure, and one assembly gives every root the same cell
 * for it. Everything captureClosure() refuses is refused here, per root. The
 * node limit applies to each root separately and counts the nodes that root
 * adds beyond what earlier roots already hold, so joining roots refuses
 * nothing a root alone would have been held with.
 *
 * @p referableBelow is the dense cell count under which a closure the arena
 * keeps in place may be referenced instead of copied (N3): settle passes its
 * mark's count and reclaim the floor it does not move cells below. A captured
 * closure under it that is a held closure with a current witness, or a cell of
 * the base, becomes a HeldExternalClosure and stays the same closure; nullopt
 * (the default) copies every captured closure, as N1 and N2 did. A root is
 * always copied, and so is a closure that is also a root.
 */
[[nodiscard]] JointCapture
captureClosures(const VortexVM &vm, std::span<const CellRef> roots,
                std::size_t nodeLimit = defaultHeldClosureNodeLimit,
                WorkCharge charge     = WorkCharge::Charged,
                std::optional<std::uint32_t> referableBelow = std::nullopt);

/**
 * @brief Read @p closureValue into an image. Read-only: legal inside a program
 * area, which is where the source usually still is.
 *
 * Copied by value: the closure's descriptor, its frame descriptors (the frame
 * and every frame or closure descriptor the body names), the body's
 * instructions and their code edges, and every operand, local and captured
 * cell. Refused, each naming its cell:
 *  - a captured or operand cell that has any link (a live cell of a store or
 *    a slice: its position is not a value), other than a pipeline head on an
 *    operand;
 *  - a captured cell or operand that is a bindings record (it names cells
 *    by number). A closure value is not refused: it is copied as a closure
 *    node with its own captures, so a closure may hold closures to any depth;
 *    a closure that captures itself, directly or through others, is refused
 *    by name;
 *  - a cell that is a proxy, a quote occurrence, quotes store bytes, or holds
 *    a handle (OpHandle, ExternRef, ForeignOpHandle, or any kind that is not
 *    None, Bool, Int64, Double or Timestamp);
 *  - an instruction whose opcode-table row refuses export, or that is
 *    memoized or whose row carries a captureRefusal;
 *  - a shape or path handle (the handle operand of ApplyPath, ShapeHolds,
 *    ApplyShape and ShapeProject) is the one linked operand a closure may
 *    hold: it is copied with every cell it owns (rules, boxes, nested shapes,
 *    path steps) and given a witness of its own, and refused when the source
 *    is not fresh (ArenaManifold::freshness) or links on a dimension that is
 *    not one of the shape or path dimensions;
 *  - a control-flow instruction (Jump, Branch, Call, Choice and the cell
 *    forms) whose target is a number written at run time and not the
 *    instruction cell: the same copy would keep naming the source. A target
 *    that is the instruction cell is copied with the body and relocated;
 *  - a cell used as an instruction in one place and as data in another;
 *  - an image larger than @p nodeLimit, all nested closures counted.
 */
[[nodiscard]] std::expected<HeldClosureImage, HeldClosureRefusal>
captureClosure(const VortexVM &vm, CellRef closureValue,
               std::size_t nodeLimit = defaultHeldClosureNodeLimit,
               WorkCharge charge     = WorkCharge::Charged,
               std::optional<std::uint32_t> referableBelow = std::nullopt);

/**
 * @brief Mint @p image as session-owned cells and return the closure value.
 *
 * Refused while a mark is outstanding: a cell minted under a mark is that
 * program's, which is exactly what this exists to avoid. All or nothing: a
 * refusal leaves the arena as it was (the dimension d.vortex.held, named on
 * first use, stays; it is a name, not a cell of the closure).
 */
[[nodiscard]] std::expected<CellRef, HeldClosureRefusal>
assembleClosure(VortexVM &vm, const HeldClosureImage &image,
                WorkCharge charge = WorkCharge::Charged);

/// assembleClosure() for an image of any number of roots: the closure value of
/// each, in image.roots order, over the one copy of whatever they share.
[[nodiscard]] std::expected<std::vector<CellRef>, HeldClosureRefusal>
assembleClosures(VortexVM &vm, const HeldClosureImage &image,
                 WorkCharge charge = WorkCharge::Charged);

/// captureClosure() then assembleClosure(), for a source that is still there
/// and a point where no mark is outstanding.
[[nodiscard]] std::expected<CellRef, HeldClosureRefusal>
holdClosure(VortexVM &vm, CellRef closureValue,
            std::size_t nodeLimit = defaultHeldClosureNodeLimit);

/// The two callbacks of a lens: the get closure's root (the lens itself, as a
/// value is passed around) and the put closure's root when there is one.
struct LensParts {
  CellRef get{};
  std::optional<CellRef> put;
};

/// The dimension d.vortex.lens, if any lens was ever made in this arena.
[[nodiscard]] std::optional<DimRef> heldLensDimension(const VortexCore &core);

/// What @p cell is as a lens: its callbacks when it is a get closure root that
/// carries a lens record, nullopt for any other cell. Reads two links; callers
/// that charge cycles charge them. Does not check the held witness (see
/// heldClosureStaleReason, which ApplyLens asks of each root).
[[nodiscard]] std::optional<LensParts> lensOf(const VortexCore &core,
                                              CellRef cell);

/// The dimension d.vortex.held, if any closure was ever held in this arena.
[[nodiscard]] std::optional<DimRef>
heldClosureDimension(const VortexCore &core);

/// Whether @p cell is the root of a held closure, and the epoch it was minted
/// in when it is. @p heldDimension is heldClosureDimension() of the same core,
/// passed in so a scan of many cells resolves it once.
[[nodiscard]] std::optional<ArenaManifold::ReleaseEpoch>
heldClosureEpoch(const ArenaManifold &arena, DimRef heldDimension,
                 CellRef cell);

/// True when the held closure @p cell is still the cell it was assembled as:
/// its recorded epoch is the one the arena reports for it now.
[[nodiscard]] bool heldClosureIsCurrent(const ArenaManifold &arena,
                                        DimRef heldDimension, CellRef cell);

/**
 * @brief Why @p cell, a held closure's root, may not be applied or carried:
 * nullopt for a cell that is not held (an ordinary closure value, which has no
 * witness) and for a held closure that is current and whose references to
 * earlier held closures (d.vortex.uses) all still name the cells they were
 * taken for.
 *
 * The one reading of the witness every consumer shares: ApplyClosure and
 * CheckClosureCall refuse a stale held closure with this message, and capture
 * refuses to copy one, so a number that now names other cells is never run or
 * duplicated.
 */
[[nodiscard]] std::optional<std::string>
heldClosureStaleReason(const VortexCore &core, CellRef cell);

} // namespace zigzag::vortex

#endif // COMMON_XANADU_VORTEX_HELD_CLOSURE_HPP
