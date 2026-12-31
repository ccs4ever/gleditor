/**
 * @file arena_manifold.hpp
 * @brief The ephemeral half of R8's two-type split: a manifold with no ops.
 *
 * Manifold is ops-backed -- every mutation appends a CompactOpNode and earns a
 * name in hypertime. That is correct and is what makes a document's history
 * navigable, and it is unaffordable for anything that mutates structure a
 * million times to answer one question. A query's intermediate states, a
 * cursor's position, a resolution engine's failed branches: none of them is a
 * change a person made to a document, so none of them may cost an operation.
 *
 * So the same cells and links, in the same CSR arenas, with the ops removed:
 *
 *   class Manifold;      // ops-backed. Every mutation appends a CompactOpNode.
 *   class ArenaManifold; // dense vectors only. No ops. Dies with its owner.
 *
 * Two consequences of there being no ops, both of which make this class
 * *simpler* than Manifold rather than a copy of it:
 *
 * - **A CellRef is an index, not an operation name.** Manifold has to resolve
 *   any index in a cell's micro-history chain (R7) to the cell it belongs to,
 *   which is what its byRef hash map is for. An arena cell has no history, so
 *   denseOf() here is arithmetic and there is no map.
 * - **Arena refs carry ephemeralBit.** Not as a convention: it makes every
 *   existing R8 refusal catch a leak with no new code. Store::setLink() throws
 *   on an ephemeral ref and Manifold::applyStructure() counts one as refused,
 *   so an arena ref that escapes into the persistent side is stopped by
 *   machinery written before this class existed. promote() is the only way
 *   across, and it works by mapping refs rather than by being trusted.
 *
 * See design/store-slice-convergence.md step 21 and R8, and
 * design/vlog-logic-extension.md §5.2-§5.5 for where mark()/release() and the
 * scratch scroll come from.
 *
 * **The overlay.** An arena may be given a base Manifold, and then it is a
 * copy-on-write view of a document rather than a blank space: reads of a cell
 * the arena does not hold fall through to the base, and the first *write* to
 * one shadows it -- the whole cell, its link run and its content run copied
 * into the arena, keeping the base's CellRef as its name. The base is never
 * touched, so resolving against a clause database living in a document costs
 * one copy per cell the evaluation actually writes and nothing for the rest.
 *
 * A shadow's identity is the base cell's ref, which is why CellSlot::birthOp is
 * the honest answer to "which cell is this slot" rather than refOf(dense): an
 * overlaid cell is the same cell, seen from a manifold that is allowed to
 * change its mind about it.
 */
#ifndef ZIGZAG_ARENA_MANIFOLD_HPP
#define ZIGZAG_ARENA_MANIFOLD_HPP

#include <cstdint>
#include <expected>
#include <map>
#include <optional>
#include <set>
#include <source_location>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <variant>
#include <vector>

#include <gleditor/cpp26.hpp>
#include <gleditor/ranges.hpp>

#include "common/xanadu/microversion.hpp"
#include "common/xanadu/ops.hpp"
#include "common/xanadu/spool.hpp"
#include "common/xanadu/zigzag/budget_exhausted.hpp"
#include "common/xanadu/zigzag/manifold.hpp"

namespace xanadu {
class Store;
struct Scroll;
} // namespace xanadu

namespace zigzag {

/**
 * @brief One attached manifold, and what it takes to name a cell of it globally
 * (§5.7).
 */
struct Space {
  const Manifold *manifold{nullptr};
  std::shared_ptr<const Manifold> ownedManifold{nullptr};
  const xanadu::Store *store{nullptr};
  const xanadu::Scroll *sealedAs{
      nullptr}; ///< opRefOf() needs it; may be null locally
  const xanadu::SpanReader *reader{
      nullptr}; ///< owning scroll namespace; lifetime pinned
  std::optional<CellRef> storeCell; ///< its cell on the d.stores rank
  std::string label;
};

using QuoteViewId =
    std::uint32_t; ///< one presentation occurrence, not cell identity

/**
 * @brief What a proxy stands for, or nothing for an ordinary arena cell (§5.7).
 */
struct ForeignRef {
  std::uint32_t space{0};
  CellRef index{noCell};

  bool operator==(const ForeignRef &) const  = default;
  auto operator<=>(const ForeignRef &) const = default;
};

enum class DimensionBindingMode : std::uint8_t {
  Explicit,
  NameMatch,
  SharedIdentity,
};

struct BoundDimensionMember {
  std::uint32_t space{0};
  DimRef dim{noCell};
  DimensionBindingMode mode{DimensionBindingMode::Explicit};
  /// Bound only because no other space holds the name (a name in two or more
  /// spaces is a real binding and stays). release() undoes these along with
  /// the attach that made them, which is why they carry the mark they were
  /// bound under.
  bool solitary{false};
  std::uint64_t boundAfterMark{0};

  bool operator==(const BoundDimensionMember &) const = default;
};

struct BoundDimensionSet {
  std::string name;
  DimRef arenaDim{noCell};
  std::vector<BoundDimensionMember> members;
};

enum class DimensionMappingRefusal : std::uint8_t {
  Ambiguous,
  WorkLimitExceeded,
  FuelLimitExceeded,
};

enum class EffectiveLinkRefusal : std::uint8_t {
  UnknownOwner,
  UnmappedDimension,
  AmbiguousDimension,
  NameResolutionRequired,
  LimitExceeded,
  InvalidDimensionDirectory,
};

struct DimensionDirectory {
  CellRef head;
  DimRef axis;
};

struct EffectiveLinkLimits {
  std::size_t maxCandidates; ///< candidate insertion attempts, before dedupe
  std::size_t maxLinks;      ///< nonempty POS and NEG endpoints in the result
  std::size_t maxWork;       ///< scan work, also charged to active arena fuel
};

using EffectiveLinkNeighbor = std::variant<CellRef, ForeignRef>;

struct EffectiveLinkRow {
  DimRef dim;
  std::optional<EffectiveLinkNeighbor> pos;
  std::optional<EffectiveLinkNeighbor> neg;
};

struct ProxyEntry {
  std::uint32_t space{0};
  CellRef foreignIndex{noCell};
  CellRef proxy{noCell};
};

/**
 * @brief One overwritten CellSlot, and which cell it belonged to.
 *
 * The design note proposed `(cell, dim, negward, old)` -- a link's previous
 * value -- and that is not enough, for a reason only the CSR arena shows: a
 * cell that gains a dimension may have its whole link run *relocated* to the
 * arena's tail, which changes the slot header rather than any DimLink. Undoing
 * that by replaying link values would leave linkOffset pointing above the mark.
 *
 * Saving the slot covers it, and covers content runs, valueBits and lastOp in
 * the same mechanism, at 40 bytes instead of 16. Only cells older than the
 * innermost mark are ever saved, so the common case -- binding a variable this
 * clause activation minted -- still writes nothing.
 */
struct TrailEntry {
  std::uint32_t dense{0}; ///< which slot
  CellSlot saved{};       ///< what it held before the write
};
static_assert(sizeof(TrailEntry) == 40);

/// The cells written, or put back by an undo, since somebody asked for it
/// (ArenaManifold::watchWrites): those above a mark too, which the trail leaves
/// out. A journal that grows past its bound starts over, and whoever has not
/// read that far must take every cell for written.
struct WriteJournal {
  static constexpr std::size_t kMaxEntries = std::size_t{1} << 18;
  /// How many entries were dropped before the first of @p cells.
  std::uint64_t dropped{0};
  std::vector<CellRef> cells;

  void add(const CellRef cell) {
    if (cells.size() == kMaxEntries) {
      dropped += cells.size();
      cells.clear();
    }
    cells.push_back(cell);
  }
  [[nodiscard]] std::uint64_t end() const { return dropped + cells.size(); }
};

/**
 * @brief A choice point: the arena's high-water marks and undo journals.
 *
 * Undo truncates arena vectors and journals to these sizes. A choice point
 * stays constant-size; its floor stack may grow as marks are nested.
 *
 * liveLinks and liveContent are carried rather than recomputed so that
 * release() is O(trail) instead of O(cells): every slot above the mark is
 * discarded and every slot below it is restored, so the live counts return to
 * exactly what they were and can simply be assigned back.
 */
struct Mark {
  std::uint32_t cellCount{0};
  std::uint32_t linkSize{0};
  std::uint32_t contentSize{0};
  std::uint32_t scratchSize{0};
  std::uint32_t trailSize{0};
  std::uint32_t liveLinks{0};
  std::uint32_t liveContent{0};
  /// How many base cells had been shadowed. Release drops the shadows taken
  /// under the mark, so a cell the branch wrote to reverts to reading through
  /// the base -- which is the undo, for an overlaid cell.
  std::uint32_t shadowCount{0};
  std::uint32_t proxyCount{0};
  std::uint32_t quoteOccurrenceCount{0};
  std::uint32_t proxyShadowedEdgeCount{0};
  std::uint32_t quoteSpaceCount{0};
  std::uint32_t dimensionCount{0};
  /// How many spaces were attached. Release detaches the later ones, so a
  /// failed branch that pinned a historical space leaves none behind; discard
  /// keeps them, as it keeps the cells.
  std::uint32_t spaceCount{0};
  /// Which choice point this is, so release() and discard() can tell the
  /// innermost one from an earlier one. Counts and sizes cannot: two marks
  /// taken with nothing between them are equal in every other field. Not part
  /// of the APF2 prefix wire (a hydrated arena adopts whatever its mark says).
  std::uint64_t serial{0};
};

/// Why release() or discard() changed nothing: marks are a stack.
struct MarkRefusal {
  enum class Reason : std::uint8_t {
    LaterMarkOutstanding, ///< a mark taken after the requested one is live
    NotOutstanding,       ///< the requested mark was already released,
                          ///< discarded or evicted, or never taken here
  };
  Reason reason{Reason::NotOutstanding};
  std::uint64_t requested{0};
  /// The innermost outstanding mark, absent when none is.
  std::optional<std::uint64_t> outstanding;
};

/// A sentence that names both marks, for logs and exceptions.
[[nodiscard]] std::string toString(const MarkRefusal &refusal);

/// What promote() refuses above, so that a runaway evaluation cannot write an
/// unbounded number of operations into a document.
/// Why an ArenaManifold write changed nothing.
enum class ArenaRefusal : std::uint8_t {
  UnknownCell,       ///< the subject is not a cell this arena can reach
  UnknownDimension,  ///< the dimension is not a cell this arena can reach
  UnknownTarget,     ///< the far end is not a cell this arena can reach
  MarksOutstanding,  ///< compaction or hydration would invalidate live undo
  ContentRunTooLong, ///< a cell's CSR content count does not fit CellSlot
  MalformedPrefix,   ///< a prefix snapshot has inconsistent floors or ranges
  UnsupportedPrefixState, ///< the prefix would omit foreign identity state
  PrefixLimitExceeded,    ///< the prefix exceeds the APF2 decoder's size limits
};

class ArenaManifold;

/// The value kind of an arena cell that holds the VM's Absent. It is one past
/// the three bits an operation's flags give a ValueKind, so no operation can
/// carry it and no store can hold it: it exists in an arena slot only, and
/// promote() decides what becomes of such a cell. A distinct tag rather than a
/// reserved Bool or Int64 payload, so no ordinary value can be mistaken for it.
inline constexpr auto absentValueKind = static_cast<xanadu::ValueKind>(
    (xanadu::valueKindMask >> xanadu::valueKindShift) + 1);
static_assert(static_cast<std::uint8_t>(absentValueKind) >
              (xanadu::valueKindMask >> xanadu::valueKindShift));

/// The name of the dimension an absent stored cell links to itself along. One
/// spelling, shared with VortexCore's genesis and the lineage filing table.
inline constexpr std::string_view absentDimensionName = "d.absent";

/// An arena write: pointer to the arena on success for fluid chaining, refusal
/// reason if not.
using ArenaResult = std::expected<ArenaManifold *, ArenaRefusal>;

/// release() and discard(): the arena on success, the named refusal if not.
using MarkResult = std::expected<ArenaManifold *, MarkRefusal>;

[[nodiscard]] constexpr std::string_view
toString(const ArenaRefusal refusal) noexcept {
  switch (refusal) {
  case ArenaRefusal::UnknownCell:
    return "unknown cell";
  case ArenaRefusal::UnknownDimension:
    return "unknown dimension";
  case ArenaRefusal::UnknownTarget:
    return "unknown target";
  case ArenaRefusal::MarksOutstanding:
    return "marks outstanding";
  case ArenaRefusal::ContentRunTooLong:
    return "content run too long";
  case ArenaRefusal::MalformedPrefix:
    return "malformed arena prefix";
  case ArenaRefusal::UnsupportedPrefixState:
    return "unsupported arena prefix state";
  case ArenaRefusal::PrefixLimitExceeded:
    return "arena prefix exceeds codec limits";
  }
  return "unknown refusal";
}

/// Log a refused release() or discard(). Callers that unwind (destructors,
/// catch blocks) cannot recover from one, and the arena is unchanged, so the
/// refusal is made loud instead of dropped.
void expectMarkOrder(
    const MarkResult &result,
    std::source_location where = std::source_location::current()) noexcept;

/**
 * @brief Accept a write the caller has already made valid -- linking cells it
 *        just minted, say -- where a refusal would be the caller's bug.
 *
 * The alternative at such a site was to drop the result, which is exactly the
 * silence ArenaResult exists to end. A refusal here is logged on
 * `zigzag.arena` with the call site, so the bug shows up under SPDLOG_LEVEL
 * rather than as a structure quietly missing an edge.
 */
void expectWritten(
    const ArenaResult &result,
    std::source_location where = std::source_location::current()) noexcept;

/// What a shadowed persistent cell may emit during promote(), per cell.
/// Flags compose: a caller may allow clears but not values, or vice versa.
/// See design/arena-promotion-delta-completeness.md §4.0.
enum class ShadowCommit : std::uint8_t {
  Additive = 0,      ///< adds + repoints only (the legacy behavior)
  Clears   = 1 << 0, ///< + edge clears (e.pos == noCell on a changed edge)
  Values   = 1 << 1, ///< + value/content restatement (the deferred stage)
  Suppress = 1 << 2, ///< emit nothing for this cell (not even adds)
};

[[nodiscard]] constexpr ShadowCommit operator|(const ShadowCommit a,
                                               const ShadowCommit b) noexcept {
  return static_cast<ShadowCommit>(static_cast<std::uint8_t>(a) |
                                   static_cast<std::uint8_t>(b));
}
[[nodiscard]] constexpr ShadowCommit operator&(const ShadowCommit a,
                                               const ShadowCommit b) noexcept {
  return static_cast<ShadowCommit>(static_cast<std::uint8_t>(a) &
                                   static_cast<std::uint8_t>(b));
}
[[nodiscard]] constexpr ShadowCommit operator~(const ShadowCommit a) noexcept {
  return static_cast<ShadowCommit>(
      static_cast<std::uint8_t>(~static_cast<std::uint8_t>(a)) &
      0x0fU); // mask to the defined bits
}
constexpr ShadowCommit &operator|=(ShadowCommit &a,
                                   const ShadowCommit b) noexcept {
  return a = a | b;
}
constexpr ShadowCommit &operator&=(ShadowCommit &a,
                                   const ShadowCommit b) noexcept {
  return a = a & b;
}

/// Is flag `f` set in flag set `p`?
[[nodiscard]] constexpr bool policyHas(const ShadowCommit p,
                                       const ShadowCommit f) noexcept {
  return (p & f) != ShadowCommit::Additive;
}

/// The common per-cell policy: state-side cells (a ref above the program-image
/// `extent`) commit edge-clears; image-side and everything else stays
/// additive. `ref > extent` is the same sideness test regenesisCycle applies
/// when seeding extraRoots (lineage.cpp). isEphemeral/isProxy/!holdsOwn cells
/// never reach the predicate -- promote() consults it only for persistent
/// shadowed cells, so an ephemeralBit-set ref cannot read "> extent" here.
[[nodiscard]] inline auto commitStateSide(const CellRef extent) noexcept {
  return [extent](const CellRef ref) noexcept {
    return ref > extent ? ShadowCommit::Clears : ShadowCommit::Additive;
  };
}

struct PromotionBudget {
  std::uint32_t maxOps{65536}; ///< reachable-cell bound (NOT an op count)
  /// Whether a text that spells a value stays text. A store takes a new
  /// cell's text for the value it spells ("42", "yes"), which suits what a
  /// user typed. A program means the text, and its name in a module's id.
  bool keepsTexts{false};
  /// Per-cell emission policy for shadowed persistent cells.
  /// std::nullopt (the default) is the legacy additive-everything path,
  /// bit-identical to the behavior before this field existed. When set, it
  /// governs all emission for a shadowed cell: Additive = adds/repoints,
  /// Clears = +clears, Values = +value/content, Suppress = nothing.
  /// Borrowed, not owned -- call-scoped only.
  gleditor::cpp26::optional<
      gleditor::cpp26::function_ref<ShadowCommit(CellRef)>>
      commitShadowed{};
  /// Ephemeral reference cells (OpHandle) the caller vouches name a cell of
  /// this walk, relocated like a marked relocation handle. A reference cell
  /// made by a layer that writes no marker (Vortex's makeReference) is
  /// otherwise refused; the caller, which knows what the cell is for, says so
  /// here instead of promote guessing from an OpHandle's kind alone.
  std::span<const CellRef> relocatedHandles{};
  /// Dimensions the caller says the promoted cells depend on by name although
  /// no written link runs along them (a program's opcode finds its dimensions
  /// on the d.dims rank at run time). Each ephemeral one is minted and filed
  /// on the destination's rank like a dimension a link runs along, or
  /// re-found there by name when the rank already has it.
  std::span<const CellRef> carriedDimensions{};
  /// The walk's boundary: asked before the walk discovers a `pos` or `neg`
  /// neighbour, with the edge's dimension and direction, and before it adds
  /// a relocated handle's target, with no dimension. A neighbour it rejects
  /// is not discovered, so a link to it is not written and a reference to it
  /// is refused as ReferenceTargetOutsideWalk. Empty: every edge is followed.
  /// A module export passes "the target is in the closure's copy set", which
  /// keeps the walk off the shared d.stdlib rank (module ABI §6.9).
  /// Borrowed, not owned -- call-scoped only.
  gleditor::cpp26::optional<gleditor::cpp26::function_ref<bool(
      CellRef from, std::optional<DimRef> dim, DimVector dir, CellRef to)>>
      followEdge{};
  /// Include the d.dims registry rank during promotion. The d.lineage rank
  /// remains excluded. Appended to preserve existing aggregate initializers.
  bool wholeSpace{false};
};

/// What promote() produced: the state the store reached, and the real CellRef
/// for each arena cell it wrote, in the order they were minted. `arena` is
/// the same order's ephemeral side — `cells[i]` is `real.at(arena[i])` — so
/// a caller that recorded arena refs (an op enumeration's Int64 positions)
/// can find each one's persistent twin. Base cells never appear: they were
/// not minted.
struct Promoted {
  xanadu::MicroversionId version;
  std::vector<CellRef> cells;
  std::vector<CellRef> arena;
  std::unordered_map<CellRef, CellRef> mapping{};
};

/// Why promote() wrote nothing. Every refusal is decided before the first
/// operation is written, so the store is exactly as it was.
enum class PromoteReason : std::uint8_t {
  RootNotInArena, ///< the root, or the target a handle names, is not a cell of
                  ///< the arena (or is a provenance cell)
  BudgetExceeded, ///< the reachable subgraph is larger than maxOps
  HandleWithoutTarget, ///< an ephemeral OpHandle names nothing
  UnvouchedReference,  ///< a reference to an ephemeral cell that the caller did
                       ///< not vouch for in relocatedHandles
  ReferenceTargetOutsideWalk, ///< a vouched reference names an ephemeral cell
                              ///< that no link of the answer reaches
  TargetNotInDestination,  ///< a reference names a stored cell that is not an
                           ///< operation of the destination store
  ForeignTargetUnnameable, ///< a foreign reference's operation has no name
                           ///< outside its own store
  QuotedBytesNotCarriable, ///< quoted bytes of another store cannot be named
                           ///< from the destination
  BaseStoreMismatch,       ///< commitShadowed was asked for, but the base
                           ///< manifold's store is not the destination
};

/// Why promote() refused: the reason, the cell that refused when one did, and
/// the cell that cell names when the reason is about that target.
struct PromoteRefusal {
  PromoteReason reason{PromoteReason::RootNotInArena};
  std::optional<CellRef> cell;
  std::optional<CellRef> target;
};

/// A sentence that names the reason and the cells, for logs and messages.
[[nodiscard]] std::string toString(const PromoteRefusal &refusal);

/// Why reclaim() changed nothing.
enum class ReclaimRefusal : std::uint8_t {
  MarksOutstanding,    ///< a mark is live: moving cells would corrupt its undo
  Unmovable,           ///< a cell the walk reached must keep its number
  LinkedFromOlderCell, ///< a cell that is not moving links to one that would
};

struct ReclaimRefused {
  ReclaimRefusal reason{ReclaimRefusal::MarksOutstanding};
  /// The cell that refused, when one did.
  std::optional<CellRef> cell;
};

[[nodiscard]] constexpr std::string_view
toString(const ReclaimRefusal refusal) noexcept {
  switch (refusal) {
  case ReclaimRefusal::MarksOutstanding:
    return "a mark is outstanding";
  case ReclaimRefusal::Unmovable:
    return "a reachable cell must keep its number";
  case ReclaimRefusal::LinkedFromOlderCell:
    return "a cell that keeps its number links to a cell that would move";
  }
  return "unknown refusal";
}

/// How reclaim() treats what it cannot see the owner of.
struct ReclaimOptions {
  /// A link end or reference value that a cell below the floor holds into the
  /// cells that would move makes its target a root, instead of refusing with
  /// LinkedFromOlderCell. For a caller that owns every holder below the floor
  /// and renames the rest from Reclaimed::moved: the copy rewrites the older
  /// cell's link or value as it does for any holder (module ABI §7.14, PR-21).
  bool olderLinksOwned{false};
};

/// What reclaim() did. Cells below @ref floor kept their numbers and epochs.
struct Reclaimed {
  std::uint32_t floor{0};
  std::size_t cellsBefore{0};
  std::size_t cellsAfter{0};
  /// Old number to new, for each survivor whose number changed.
  std::unordered_map<CellRef, CellRef> moved;
};

/**
 * @class ArenaManifold
 * @brief Cells and links in dense vectors, with choice points and no history.
 */
class ArenaManifold {
public:
  ArenaManifold()                                 = default;
  ArenaManifold(const ArenaManifold &)            = default;
  ArenaManifold &operator=(const ArenaManifold &) = default;
  ArenaManifold(ArenaManifold &&other) noexcept;
  ArenaManifold &operator=(ArenaManifold &&other) noexcept;

  /// An arena over @p base: reads fall through, writes shadow. @p base must
  /// outlive this, and must not be mutated while it is being read through --
  /// a shadow copies a cell, not a promise about one.
  explicit ArenaManifold(const Manifold *base) : ArenaManifold(base, nullptr) {}

  /// Store-backed arena construction (§5.4 phase 4): overlays @p base and
  /// projects the authenticated publication provenance view as ephemeral
  /// cells if @p store holds verified provenance.
  ArenaManifold(const Manifold *base, const xanadu::Store *store);
  ArenaManifold(const Manifold *base, const xanadu::Store &store)
      : ArenaManifold(base, &store) {}

  ArenaManifold *
  setDefaultSpanReader(const xanadu::SpanReader *reader) noexcept {
    defaultReader_ = reader;
    if (base_ != nullptr && reader != nullptr) {
      for (const auto dim : base_->dimensions()) {
        std::string name = base_->textOf(dim, *reader);
        if (!name.empty() && !arenaDims_.contains(name)) {
          arenaDims_.emplace(std::move(name), dim);
        }
      }
    }
    return this;
  }
  [[nodiscard]] const Manifold *base() const noexcept { return base_; }
  [[nodiscard]] const xanadu::Store *store() const noexcept {
    return store_ != nullptr ? store_
                             : (base_ != nullptr ? base_->store() : nullptr);
  }
  /// Persistent home cell from the base manifold, when one exists.
  [[nodiscard]] std::optional<CellRef> home() const noexcept;
  [[nodiscard]] std::optional<CellRef> homeCell() const noexcept {
    return home();
  }

  [[nodiscard]] std::vector<DimRef> dimensions() const;

  [[nodiscard]] std::optional<DimRef>
  dimensionNamed(std::string_view name,
                 const xanadu::SpanReader *reader = nullptr) const;
  [[nodiscard]] std::optional<DimRef>
  dimensionNamed(std::string_view name, const xanadu::SpanReader &reader) const;
  [[nodiscard]] DimensionLookupLimits dimensionLookupLimits() const noexcept {
    return dimensionLookupLimits_;
  }
  ArenaManifold *
  setDimensionLookupLimits(DimensionLookupLimits limits) noexcept {
    dimensionLookupLimits_ = limits;
    return this;
  }
  DimRef ensureDimension(std::string_view name);

  /// Provenance root projected into this arena, when verified provenance is
  /// available.
  [[nodiscard]] std::optional<CellRef> authorshipRoot() const noexcept {
    return authorshipRoot_;
  }
  [[nodiscard]] bool isProvenanceCell(CellRef ref) const noexcept {
    return provenanceCells_.contains(ref);
  }
  ArenaManifold *projectProvenance(const xanadu::Store &store);

  // -- Federation (§5.7) ----------------------------------------------------

  /// Attach @p space: mints its store cell on d.stores and answers its 1-based
  /// id.
  std::uint32_t attach(Space space);

  [[nodiscard]] gleditor::cpp26::optional<const Space &>
  spaceAt(std::uint32_t id) const noexcept;
  [[nodiscard]] gleditor::cpp26::optional<Space &>
  spaceAt(std::uint32_t id) noexcept;

  /// The exact arena dimension used by this space's proxy index, if the
  /// attached identity is still valid. This never resolves the axis by name.
  [[nodiscard]] std::optional<DimRef>
  storeRefsDimension(std::uint32_t space) const noexcept;

  [[nodiscard]] std::size_t spaceCount() const noexcept {
    return spaces_.size();
  }

  /// The proxy naming (@p space, @p foreignIndex), minting it on first ask.
  /// One canonical identity proxy per foreign cell; presentation is separate.
  /// Throws if @p foreignIndex is noCell.
  CellRef proxyFor(std::uint32_t space, CellRef foreignIndex);

  /// Find existing proxy for (@p space, @p foreignIndex) without allocating.
  [[nodiscard]] std::optional<CellRef>
  findExistingProxy(std::uint32_t space, CellRef foreignIndex) const noexcept;

  /// Whether @p ref is a canonical federation proxy.
  [[nodiscard]] bool isProxy(CellRef ref) const noexcept;

  /// Light, view-local presentation cell; content and identity delegate to
  /// proxy. Its own ZigZag slots hold only edges induced by that quotation's
  /// selector.
  CellRef quoteOccurrence(QuoteViewId view, CellRef canonicalProxy);

  [[nodiscard]] bool isQuoteOccurrence(CellRef ref) const noexcept;
  [[nodiscard]] std::optional<CellRef>
  canonicalProxyOf(CellRef occurrence) const noexcept;

  /// What a proxy stands for, or nothing for an ordinary arena cell.
  [[nodiscard]] gleditor::cpp26::optional<ForeignRef>
  foreignOf(CellRef ref) const noexcept;

  /// The (store, local ref) a proxy names — what promote() and opRefOf() want.
  [[nodiscard]] gleditor::cpp26::optional<
      std::pair<const xanadu::Store *, CellRef>>
  resolveForeign(CellRef ref) const noexcept;

  /// Authored identity of a base cell or federation proxy; scratch content
  /// alone does not identify an authored cell.
  [[nodiscard]] gleditor::cpp26::optional<
      std::pair<const xanadu::Store *, CellRef>>
  resolveSourceCell(CellRef ref) const noexcept;

  /// The store a cell belongs to and the operation that made it there.
  struct CellOwner {
    const xanadu::Store *store{nullptr};
    CellRef op{noCell};
    bool operator==(const CellOwner &) const = default;
  };

  /**
   * @brief Which store owns @p ref, and its operation in that store.
   *
   * A proxy is walked to the foreign cell it stands for and through its space
   * to that space's store; a base cell's store is the arena's own, since a
   * promoted or stored cell keeps its number. Nothing for a cell the
   * evaluation minted, which no store holds until promote() writes it. This is
   * the one place an arena cell becomes a store's identity, so a writer asks
   * here instead of carrying that identity beside the cell.
   */
  [[nodiscard]] std::optional<CellOwner> ownerOf(CellRef ref) const noexcept;

  /**
   * @brief Mint a cell quoting @p content, addressed in @p space's scrolls.
   *
   * What a query answers with when what it found is no cell -- a line of a
   * document's prose: the bytes stay where they are, in the scroll they were
   * typed into, and this cell names them. Read through that space's reader,
   * since a span's scroll id means something only in the store it came from.
   */
  CellRef makeQuote(std::uint32_t space,
                    std::span<const xanadu::PrimediaSpan> content);

  /// Explicit content namespace for proxies, occurrences and quotations.
  /// Native arena/base content has no namespace override.
  [[nodiscard]] std::optional<std::uint32_t>
  contentSpaceOf(CellRef ref) const noexcept;

  /// Spans in a store's own scroll namespace, and the store.
  struct QuotedContent {
    const xanadu::Store *store{nullptr};
    std::vector<xanadu::PrimediaSpan> spans;
  };

  /**
   * @brief Where @p ref's content already lives: a proxy's cell in its store,
   *        a makeQuote() cell's spans, a base cell's in the base document.
   *
   * Nothing for content the evaluation constructed -- any scratch span --
   * which has no address outside this arena until promote() gives it one.
   */
  [[nodiscard]] std::optional<QuotedContent> quotedContent(CellRef ref) const;

  /// Resolves the corresponding dimension in @p space for @p dim.
  [[nodiscard]] std::optional<DimRef> dimIn(std::uint32_t space,
                                            DimRef dim) const noexcept;

  /// Resolve explicit/raw-member bindings without allocating. Each map or
  /// member inspection consumes one unit from the caller-owned budget.
  [[nodiscard]] std::expected<std::optional<DimRef>, DimensionMappingRefusal>
  checkedDimensionMapping(
      std::uint32_t space, DimRef dim, std::size_t &workRemaining,
      std::optional<gleditor::cpp26::function_ref<bool(std::size_t)>> charge =
          std::nullopt) const noexcept;

  /// Read effective edges without minting proxies or changing overlays.
  /// Limits must be positive. A one-space proxy may use the supplied bounded
  /// dimension directory to resolve authored names; the head itself is part
  /// of that rank. Local and quotation snapshots ignore the descriptor.
  /// Each result row has at least one nonempty endpoint.
  [[nodiscard]] std::expected<std::vector<EffectiveLinkRow>,
                              EffectiveLinkRefusal>
  snapshotLinks(
      CellRef owner, const EffectiveLinkLimits &limits,
      std::optional<DimensionDirectory> directory = std::nullopt) const;

  /// Resolves the arena dimension bound to @p foreignDim in @p space.
  /// An absent space searches every attached space and accepts an arena-local
  /// dimension as itself.
  [[nodiscard]] std::optional<DimRef>
  arenaDimFor(std::optional<std::uint32_t> space,
              DimRef foreignDim) const noexcept;

  /// Explicitly bind @p arenaDim to @p foreignDim in @p space.
  ArenaManifold *
  bindDimension(DimRef arenaDim, std::uint32_t space, DimRef foreignDim,
                DimensionBindingMode mode = DimensionBindingMode::Explicit);

  /// Groups dimensions across attached spaces sharing the same published
  /// GlobalOpRef into BoundDimensionSet with SharedIdentity mode (§5.11 §5).
  ArenaManifold *bindSharedIdentities();

  /// Groups dimensions across attached spaces sharing matching labels
  /// into BoundDimensionSet with NameMatch mode (§5.11 §5).
  ArenaManifold *bindDimensionsByNameMatch();

  [[nodiscard]] gleditor::cpp26::optional<const BoundDimensionSet &>
  boundDimensionSet(DimRef dim) const noexcept;

  /// Pre-mints a frontier of canonical proxies along @p foreignDim starting at
  /// @p foreignHead.
  ArenaManifold *materializeFrontier(std::uint32_t space, CellRef foreignHead,
                                     DimRef foreignDim,
                                     DimVector dir        = DimVector::POS,
                                     std::size_t maxSteps = 100);

  /// Limits remain active across choice-point rollback: failed work costs fuel.
  ArenaManifold *setExecutionLimits(std::uint32_t cells, std::size_t work,
                                    std::size_t scratchBytes) noexcept {
    allocationLimit_ = cells;
    workRemaining_   = work;
    scratchLimit_    = scratchBytes;
    return this;
  }
  [[nodiscard]] bool executionLimited() const noexcept {
    return workRemaining_.has_value();
  }
  /// The work fuel left, or nullopt when work is unlimited. Read and restored
  /// by the callers that must not spend the run's fuel.
  [[nodiscard]] std::optional<std::size_t> workRemaining() const noexcept {
    return workRemaining_;
  }
  /// Const as consumeWork() is: the fuel is accounting, not the arena's cells.
  void
  restoreWorkRemaining(const std::optional<std::size_t> work) const noexcept {
    workRemaining_ = work;
  }
  [[nodiscard]] std::optional<std::size_t>
  remainingExecutionWork() const noexcept {
    return workRemaining_;
  }
  [[nodiscard]] std::optional<std::size_t>
  remainingScratchBytes() const noexcept {
    if (!scratchLimit_) return std::nullopt;
    return scratch_.size() < *scratchLimit_ ? *scratchLimit_ - scratch_.size()
                                            : 0;
  }
  [[nodiscard]] std::size_t remainingCellAllowance() const noexcept {
    return slots_.size() < allocationLimit_ ? allocationLimit_ - slots_.size()
                                            : 0;
  }
  void consumeWork() const {
    if (workRemaining_) {
      if (*workRemaining_ == 0)
        throw BudgetExhausted("Vortex evaluation work budget exhausted",
                              BudgetDimension::Fuel);
      --*workRemaining_;
    }
  }

  /// The absolute cell ceiling: mintSlot refuses once cellCount() reaches it.
  /// "This call may mint N cells" is setCellCeiling(cellCount() + N); the
  /// caller saves allocationLimit() first and restores it after, since unlike
  /// setExecutionLimits this leaves fuel and scratch alone.
  ArenaManifold *setCellCeiling(const std::uint32_t ceiling) noexcept {
    allocationLimit_ = ceiling;
    return this;
  }
  [[nodiscard]] std::uint32_t allocationLimit() const noexcept {
    return allocationLimit_;
  }
  /// The scratch-text limit, or nullopt when scratch is unlimited.
  [[nodiscard]] std::optional<std::size_t> scratchLimit() const noexcept {
    return scratchLimit_;
  }
  /// Bytes of scratch text held now, without what exemptScratch() left out; a
  /// limit is compared against this, so a call that may add N bytes sets
  /// scratchBytes() + N.
  [[nodiscard]] std::size_t scratchBytes() const noexcept {
    return scratch_.size() - exemptBytes_;
  }
  /// Where the next scratch text will start.
  [[nodiscard]] std::size_t scratchEnd() const noexcept {
    return scratch_.size();
  }
  /// Leaves the scratch text from @p start on out of what a limit counts, as
  /// the text of a module's code is: it is not what a program made. It counts
  /// nowhere again, and an undo that takes the text takes this with it.
  ArenaManifold *exemptScratch(std::size_t start);
  /// Sets only the scratch limit, so a caller can restore a parent's limit,
  /// unlimited included, without overwriting fuel and the cell ceiling.
  ArenaManifold *
  setScratchLimit(const std::optional<std::size_t> limit) noexcept {
    scratchLimit_ = limit;
    return this;
  }

  // Functional enumeration APIs leveraging C++26 function_ref
  void forEachSpace(
      gleditor::cpp26::function_ref<void(std::uint32_t, const Space &)> visitor)
      const;
  void forEachProxy(
      std::uint32_t space,
      gleditor::cpp26::function_ref<void(CellRef proxy, CellRef foreignIndex)>
          visitor) const;
  void forEachQuoteOccurrence(QuoteViewId view,
                              gleditor::cpp26::function_ref<void(
                                  CellRef occurrence, CellRef canonicalProxy)>
                                  visitor) const;

  /// Whether @p ref is a cell this arena minted or has shadowed, as opposed to
  /// one it is merely reading through. What promote() uses to decide whether a
  /// cell needs minting or already has a name.
  [[nodiscard]] bool holdsOwn(CellRef ref) const noexcept;

  /// Number of base cells shadowed in this arena.
  [[nodiscard]] std::size_t shadowCount() const noexcept {
    return shadowOrder_.size();
  }

  /// The base cells this arena has shadowed, in write order. A promote()
  /// call folding session mutations passes this as @p extraRoots so a
  /// shadowed cell reachable only through an unshadowed base cell's
  /// persistent edges — which the root walk deliberately does not
  /// traverse — still folds.
  [[nodiscard]] std::span<const CellRef> shadowOrder() const noexcept {
    return shadowOrder_;
  }

  /**
   * @brief Whether any cell that existed when @p older was taken has been
   *        written since @p since (by default, since @p older itself): a
   *        link, a content run, a value, or a base cell shadowed.
   *
   * release(older) undoes exactly those writes, so a caller that would release
   * a run it wants to keep the effects of asks this first. Cells minted under
   * the mark do not count: truncation removes them. A write that restored the
   * old value still counts, because the trail records writes, not changes.
   *
   * @p since is a later, still-outstanding or just-discarded mark taken
   * inside @p older, for a caller whose own set-up writes older cells on
   * purpose and only the writes after it are in question. It must be a mark
   * taken after the set-up, because a cell already copied out under one mark
   * is not trailed again under it. Answers about a mark that was released are
   * unspecified.
   */
  [[nodiscard]] bool wroteOlderCellSince(
      const Mark &older,
      const std::optional<Mark> &since = std::nullopt) const noexcept;

  // -- read path: the same questions Manifold answers ------------------------

  /// The dense id for @p ref, or nullopt. Arithmetic, not a lookup: an arena
  /// ref is ephemeralBit | dense and there are no chain indices to resolve.
  [[nodiscard]] std::optional<std::uint32_t>
  denseOf(CellRef ref) const noexcept;

  /// The ref for dense id @p dense. Public because promote() and a test both
  /// need to talk about "the n-th cell this arena minted".
  [[nodiscard]] static constexpr CellRef refOf(std::uint32_t dense) noexcept {
    return ephemeralBit | dense;
  }

  [[nodiscard]] SlotRef slot(CellRef ref) const noexcept;

  [[nodiscard]] bool contains(CellRef ref) const noexcept {
    return slot(ref).has_value();
  }

  [[nodiscard]] std::size_t cellCount() const noexcept { return slots_.size(); }

  /// Live arena-local cells for the grant's `vagent.max_live_cells` bound —
  /// minted minus rolled-back (release() truncates dead tail slots). Durable
  /// base cells are not live allocations, so the count stays arena-local.
  [[nodiscard]] std::size_t liveCells() const noexcept { return cellCount(); }

  /// How many cells a walk through this arena could visit: its own and every
  /// base cell it reads through. cellCount() alone would cut a walk over base
  /// cells short at the arena's own size.
  [[nodiscard]] std::size_t traversalBound() const noexcept {
    return slots_.size() + (nullptr == base_ ? 0 : base_->cellCount());
  }

  [[nodiscard]] std::span<const CellSlot> cells() const noexcept {
    return slots_;
  }

  /**
   * @brief linked(), minting the proxy for a neighbour in a foreign space
   *        that has none yet.
   *
   * linked() is a read and answers nullopt for a foreign neighbour nobody has
   * proxied, so the first step from a store's cell into the rest of that
   * store found nothing: a query walking a loaded store stopped at its home.
   * A query evaluating in the arena is allowed to mint, and walks with this.
   */
  OptionalCell linkedMinting(CellRef from, DimRef dim,
                             DimVector dir = DimVector::POS);

  /// The cell @p from's neighbour along @p dim, or nullopt.
  [[nodiscard]] OptionalCell
  linked(CellRef from, DimRef dim,
         DimVector dir = DimVector::POS) const noexcept;
  [[nodiscard]] OptionalCell linked(CellRef from,
                                    DirectedDim target) const noexcept {
    return linked(from, target.dim, target.dir);
  }
  [[nodiscard]] OptionalCell linked(CellRef from, DimRef dim,
                                    bool negward) const noexcept {
    return linked(from, dim, fromNegward(negward));
  }

  /// The dimensions @p ref links on -- d.meta-dims, read off the run.
  [[nodiscard]] std::span<const DimLink>
  dimensionsOf(CellRef ref) const noexcept;

  /// The spans @p ref's content is assembled from. Some may name scratchScroll.
  [[nodiscard]] std::span<const xanadu::PrimediaSpan>
  contentOf(CellRef ref) const noexcept;

  /**
   * @brief The group master of @p ref, following @p cloneDim negward.
   *
   * Vlog's `deref`, and the reason that document asks the core for so little:
   * this is Manifold::cloneMaster() over the arena's slots, cycle guard
   * included, because a rational term is a rank that loops and an engine over
   * one meets cycles in ordinary operation.
   */
  [[nodiscard]] std::optional<CellRef>
  cloneMaster(CellRef ref, DimRef cloneDim) const noexcept;

  [[nodiscard]] xanadu::ValueKind valueKindOf(CellRef ref) const noexcept;
  [[nodiscard]] std::optional<double> asDouble(CellRef ref) const noexcept;
  [[nodiscard]] std::optional<bool> asBool(CellRef ref) const noexcept;
  [[nodiscard]] std::optional<std::int64_t> asInt64(CellRef ref) const noexcept;
  /// The cell a reference cell names. A proxy of a stored reference answers
  /// the proxy of its target, when that proxy exists.
  [[nodiscard]] std::optional<CellRef> handleTarget(CellRef ref) const noexcept;

  /// handleTarget(), minting the target's proxy when @p ref is a proxy of a
  /// stored reference whose target nobody has asked for yet. A read of a
  /// loaded store's reference cell must answer a reference whether or not its
  /// target was reached before, as linkedMinting() does for a neighbour.
  [[nodiscard]] std::optional<CellRef> handleTargetMinting(CellRef ref);

  /// @p ref's content as bytes. Scratch spans are read from this arena's own
  /// buffer; any other span needs @p reader, and is skipped when it is null.
  [[nodiscard]] std::string
  textOf(CellRef ref, const xanadu::SpanReader *reader = nullptr) const;
  [[nodiscard]] std::string textOf(CellRef ref,
                                   const xanadu::SpanReader &reader) const {
    return textOf(ref, &reader);
  }

  /// The bytes @p span names, when it is a scratch span this arena holds.
  [[nodiscard]] std::string_view
  scratchTextOf(const xanadu::PrimediaSpan &span) const noexcept;

  // -- write path: no operations, no names -----------------------------------

  /// Mint a bare cell -- no content, no value. A Vlog variable is one of these
  /// and nothing more; §3.2's "value_is_empty" is what makes it unbound.
  CellRef makeCell();

  /// Mint a cell quoting @p content, which already has an address somewhere.
  CellRef makeCell(const xanadu::PrimediaSpan &content);

  /// Mint a cell holding @p text, interned into the scratch buffer. The one
  /// operation that allocates bytes (vlog §5.5): atom_concat and friends.
  CellRef makeCell(std::string_view text);

  /**
   * @brief Mint a cell carrying a number, a flag or an integer -- bits only.
   *
   * Deliberately *not* both halves of R6. Store::makeScalarCell() spools the
   * shortest round-trip rendering as well, because a persisted scalar has to be
   * a link endpoint and a transclusion source; unification and arithmetic read
   * only the bits, so in an arena the rendering is deferred to promote(), and
   * an arithmetic-heavy evaluation allocates no content at all. The two halves
   * being independent is R6's, and this is the use it did not anticipate.
   */
  CellRef makeScalarCell(double value);
  CellRef makeScalarCell(bool value);
  CellRef makeScalarCell(std::int64_t value);

  /**
   * @brief Mint a cell of its own whose value is a reference to @p target.
   *
   * The xanadulogical form of "a cell that names another cell": it holds no
   * number a reader could mistake for data, evicts nothing (a link would, since
   * a cell has one neighbour a side), and is carried wherever references are
   * (reclaim() renumbers it, a copy-out re-points it, export and promote
   * relocate it). nullopt when @p target is no cell of this arena.
   */
  [[nodiscard]] std::optional<CellRef> makeReference(CellRef target);

  /// Append @p text to the scratch buffer and answer its span.
  xanadu::PrimediaSpan intern(std::string_view text);

  /// Restate @p cell's content with text interned in scratch.
  ArenaResult setText(CellRef cell, std::string_view text) {
    auto span = intern(text);
    return setContent(cell, std::span<const xanadu::PrimediaSpan>{&span, 1});
  }

  /// Restate @p cell's content as @p spans. A run, not one span: U3's reason
  /// applies here too, and an arena cell can hold one where an op cannot yet.
  ArenaResult setContent(CellRef cell,
                         std::span<const xanadu::PrimediaSpan> spans);

  /// Restate @p cell's typed value, leaving its content alone.
  ArenaResult setValueBits(CellRef cell, xanadu::ValueKind kind,
                           std::uint64_t bits);

  /// Make @p cell hold the VM's Absent: no content, no payload.
  ArenaResult setAbsent(CellRef cell);

  /// Whether @p cell holds the VM's Absent: the in-memory tag
  /// (absentValueKind), or a stored cell that carries no value and links to
  /// itself along the absent dimension (setAbsentDimension), which is how
  /// absence is persisted (design/projects/vortex-operand-references.md
  /// section 28, G9 part 2).
  [[nodiscard]] bool holdsAbsent(CellRef cell) const noexcept;

  /// Name the dimension whose self-link marks a stored cell as absent. The
  /// arena cannot look it up by name on every read, so the VM, which owns the
  /// system dimensions, hands it over once. Chains.
  ArenaManifold *setAbsentDimension(DimRef dim) noexcept {
    absentDimension_ = dim;
    return this;
  }
  [[nodiscard]] std::optional<DimRef> absentDimension() const noexcept {
    return absentDimension_;
  }

  /**
   * @brief Point @p from's @p dim-ward neighbour at @p to. noCell clears it.
   *
   * Maintains both ends and evicts whatever either end held, exactly as
   * Manifold::applyStructure()'s SetLink does -- which is what makes Vlog's
   * "unification is one link" literally one call rather than three and a
   * repair.
   *
   * @return an ArenaRefusal naming the ref this arena does not hold, having
   *         changed nothing.
   */
  ArenaResult link(CellRef from, DimRef dim, DimVector dir,
                   std::optional<CellRef> to = std::nullopt);
  ArenaResult link(CellRef from, DirectedDim target,
                   std::optional<CellRef> to = std::nullopt) {
    return link(from, target.dim, target.dir, to);
  }
  ArenaResult link(CellRef from, DimRef dim, bool negward,
                   std::optional<CellRef> to = std::nullopt) {
    return link(from, dim, fromNegward(negward), to);
  }

  /// Remove link along @p dim in @p dir from @p from.
  ArenaResult unlink(CellRef from, DimRef dim, DimVector dir) {
    return link(from, dim, dir, std::nullopt);
  }

  /// Whether @p cell is a member of @p anchor's rank along @p dim.
  [[nodiscard]] bool rankContains(CellRef anchor, CellRef cell,
                                  DimRef dim) const noexcept;

  /// Insert @p cell into @p anchor's rank along @p dim in @p dir without
  /// severing links. Idempotent if @p cell is already in the rank. Returns this
  /// pointer for fluent chaining.
  ArenaManifold *insertIntoRank(CellRef cell, CellRef anchor, DimRef dim,
                                DimVector dir = DimVector::POS);

  /**
   * @brief Link an existing sequence of cells into a rank along @p dim.
   *
   * Chains @p cells consecutively -- cells[i] @p dir-ward of cells[i-1] --
   * each a single link() that writes both reciprocal ends (RL1). This is the
   * one shared home for "turn a vector of cells into a rank," promoted out of
   * the per-element loops the VPL and VQL front ends used to hand-roll (each
   * of which re-derived the reciprocal edge and could silently build a
   * one-sided chain). noCell entries are skipped. Empty or single-element
   * input is a no-op success. Returns the first refusal, or this arena for
   * fluent chaining.
   */
  ArenaResult linkChain(std::span<const CellRef> cells, DimRef dim,
                        DimVector dir = DimVector::POS);

  // -- choice points ---------------------------------------------------------

  /// Take a choice point by recording the current arena and journal sizes.
  [[nodiscard]] Mark mark();

  /// Undo everything since @p m: replay its trail tail in reverse, then
  /// truncate. Cells minted under the mark are *gone*, not garbage.
  ///
  /// Refused unless @p m is the innermost outstanding mark: unwinding past a
  /// later mark would leave its floor behind and a later release would regrow
  /// the cells this one truncated.
  [[nodiscard]] MarkResult release(const Mark &m) noexcept;

  /// Give up a choice point without undoing it -- success, or a cut. The
  /// bindings made under it stand; only the ability to retry is discarded.
  /// Refused under the same rule as release().
  [[nodiscard]] MarkResult discard(const Mark &m) noexcept;

  /// A release epoch: how many times release() has truncated cells away. A
  /// cell number is reused after such a release, so a number alone does not
  /// name a cell for long; a (number, epoch) pair does. A truncating
  /// release(), hydratePrefix(), and assigning one arena over another (all of
  /// which replace cells) advance it, so across every one of those it only
  /// grows, and an assignment lands strictly above both arenas' epochs: a
  /// witness taken from either arena before the assignment cannot validate a
  /// cell after it. It is arena-local: it says nothing about a copy that has
  /// since diverged.
  using ReleaseEpoch = std::uint64_t;

  /// The epoch cells minted now would be born in.
  [[nodiscard]] ReleaseEpoch releaseEpoch() const noexcept {
    return epochs_.epoch;
  }

  /**
   * @brief The epoch @p ref was minted in, or nullopt when no such cell exists.
   *
   * The witness for a cell number held as a bare Int64 (a ref-box, a table
   * key, a CellOfInt operand): record epochOfCell(n) when the number is taken,
   * and it still names the same cell exactly when epochOfCell(n) is the
   * recorded value. A released cell's number, minted again, answers a later
   * epoch; a number no cell holds answers nullopt.
   *
   * A base cell is permanent (release() cannot truncate it) and answers
   * epoch 0, as does a shadow of one: it is the same cell. compact() moves
   * runs, never cells, so it changes no answer. promote() only reads the
   * arena, so the arena cell it promoted keeps its epoch.
   */
  [[nodiscard]] std::optional<ReleaseEpoch> epochOfCell(CellRef ref) const;

  /**
   * @name The freshness witness (design/projects/vortex-export-relocation.md
   *       section 18)
   *
   * The one facility by which a holder of a cell number (a shape or path
   * handle, a dynamic view handle, a held closure, a query variable) tells
   * that the number still names the cell it was taken for. The holder keeps a
   * scalar box beside the number, minted by mintWitness(); freshness() is the
   * only reader. A cell of the base (a stored cell, which includes every cell
   * of a reloaded program) is fresh by definition: release() cannot
   * truncate it, so its number is never reused, and there is no load step
   * that would have to re-mint what the saved session recorded. A cell this
   * arena minted is fresh exactly while its epoch is the recorded one.
   * @{
   */

  /// What freshness() found.
  enum class Freshness : std::uint8_t {
    Fresh,      ///< the number still names the cell it was taken for
    NoCell,     ///< no cell holds the number: it was released
    Unrecorded, ///< an arena cell with no witness: nothing says which cell it
                ///< was
    NotANumber, ///< the witness box does not hold an Int64
    Released,   ///< the number was released and a later cell took it
  };

  /// The enumerator's own name: what a graph operation answers with, so a
  /// routine compares by name and no number stands for an outcome.
  [[nodiscard]] static constexpr std::string_view
  toString(const Freshness outcome) noexcept {
    switch (outcome) {
    case Freshness::Fresh:
      return "Fresh";
    case Freshness::NoCell:
      return "NoCell";
    case Freshness::Unrecorded:
      return "Unrecorded";
    case Freshness::NotANumber:
      return "NotANumber";
    case Freshness::Released:
      return "Released";
    }
    return {};
  }

  /// Whether @p recorded, taken from epochOfCell(@p ref) earlier, still
  /// names @p ref: a base cell always, an arena cell while its epoch is the
  /// recorded one. For a holder that keeps the epoch in a table of its own.
  [[nodiscard]] bool witnessHolds(CellRef ref, ReleaseEpoch recorded) const;

  /// A new scalar box recording the epoch @p named was minted in, for the
  /// holder to link; nullopt when no cell holds the number.
  [[nodiscard]] std::optional<CellRef> mintWitness(CellRef named);

  /// Records @p named's epoch afresh in the existing witness @p box: for a
  /// cell a program's release re-minted in a later epoch than its box
  /// recorded. Does nothing when no cell holds the number. Chains.
  ArenaManifold *refreshWitness(CellRef box, CellRef named);

  /// Whether the number @p named still names the cell its witness @p box was
  /// taken for; @p box is nullopt when the holder carries none.
  [[nodiscard]] Freshness freshness(CellRef named,
                                    std::optional<CellRef> box) const;
  /// @}

  /// How many choice points are outstanding. Nonzero forbids compaction.
  [[nodiscard]] std::uint32_t outstandingMarks() const noexcept {
    return outstandingMarks_;
  }

  /// Live caller-owned marks, excluding an explicitly tracked hydration floor.
  [[nodiscard]] std::uint32_t liveMarks() const noexcept;

  /// Entries the conditional trail holds. Stays at zero through a
  /// deterministic call that only binds variables it minted itself.
  [[nodiscard]] std::size_t trailSize() const noexcept { return trail_.size(); }

  /// The trail entries recorded since the trail held @p trailSize entries: one
  /// per older cell first written since then, its pre-write slot in
  /// TrailEntry::saved (whose birthOp names the cell). Empty when @p trailSize
  /// is at or past the end, as after a reclaim, which clears the trail. The
  /// span is invalidated by the next write.
  [[nodiscard]] std::span<const TrailEntry>
  trailSince(const std::uint32_t trailSize) const noexcept {
    if (trailSize >= trail_.size()) return {};
    return std::span<const TrailEntry>{trail_}.subspan(trailSize);
  }

  /// The journal of the writes from here on, kept while anybody holds it.
  [[nodiscard]] std::shared_ptr<const WriteJournal> watchWrites() {
    if (!writes_) writes_ = std::make_shared<WriteJournal>();
    return writes_;
  }

  /**
   * @brief Discard dead runs, leaving every cell's runs contiguous.
   *
   * **Refused while a mark is outstanding**, and this is load-bearing rather
   * than cautious: compaction moves every run, which is exactly what makes an
   * offset recorded in a Mark meaningless. An arena that compacted inside a
   * choice point would corrupt undo silently. Nothing is lost by waiting --
   * release() truncates the dead runs away by itself, so the runs a failed
   * branch left behind cost nothing to reclaim.
   *
   * @return ArenaRefusal::MarksOutstanding if it refused.
   */
  ArenaResult compact();

  /// The cell count below which a cell is named by the arena's own structures
  /// (dimensions, spaces, proxies, shadows, provenance) and so can never be
  /// renumbered; reclaim() never moves a cell under it.
  [[nodiscard]] std::uint32_t identityFloor() const noexcept;

  /**
   * @brief Copy what @p roots reach into fresh storage and swap it in, so the
   *        cells nothing reaches are gone and the survivors close the gap.
   *
   * release() can only truncate a tail, and a cell below a later live cell
   * cannot be freed on its own; this is the collection that can. Cells below
   * max(@p pinned, identityFloor()) keep their numbers and epochs. Above it,
   * a cell survives when a root, a cell it links to or from, or a reference
   * @p namedBy reports (an integer box naming a cell, which the arena cannot
   * see) reaches it; survivors keep their order and are renumbered densely
   * from the floor. Every renumbered cell, and every number a dead cell held,
   * is a later release epoch, so a witness taken before the swap fails by
   * name rather than naming the cell that now sits at its number. The caller
   * rewrites what it keyed by number from Reclaimed::moved.
   *
   * **Refused while a mark is outstanding**, like compact(), and refused,
   * changing nothing, when @p mayMove says a reached cell must keep its
   * number (a runtime object names cells by integer) or when a cell below the
   * floor links into the cells that would move: its owner may hold the number.
   * ReclaimOptions::olderLinksOwned lifts the last refusal for a caller that
   * owns those holders.
   * Costs O(cells + links); the ops, stores and permascroll are untouched
   * (R8).
   */
  [[nodiscard]] std::expected<Reclaimed, ReclaimRefused>
  reclaim(std::uint32_t pinned, std::span<const CellRef> roots,
          gleditor::cpp26::function_ref<void(
              CellRef, gleditor::cpp26::function_ref<void(CellRef)>)> namedBy,
          gleditor::cpp26::function_ref<bool(CellRef)> mayMove,
          ReclaimOptions options = {});

  /// Dead entries compact() would reclaim, for a test or a diagnostic.
  [[nodiscard]] std::size_t deadLinks() const noexcept {
    return links_.size() - liveLinks_;
  }

  /**
   * @brief Contiguous [0..mark) prefix snapshot of an ArenaManifold for
   *        Model 2 Shadow-Delta OR-parallel branch hydration at depth > 1.
   */
  struct PrefixSnapshot {
    Mark mark;
    std::vector<CellSlot> slots;
    std::vector<DimLink> links;
    std::vector<xanadu::PrimediaSpan> content;
    std::string scratch;
    std::vector<CellRef> shadowOrder;
    std::unordered_map<std::string, DimRef> arenaDims;
  };

  /// Export the exact [0..m) arena prefix as of @p m without mutating this
  /// arena, replaying any newer trail entries in reverse onto the exported
  /// slot copy. Refuses marks whose prefix contains state this snapshot cannot
  /// represent.
  [[nodiscard]] std::expected<PrefixSnapshot, ArenaRefusal>
  exportPrefix(const Mark &m) const;

  /// Hydrate a mark-free arena with a parent's prefix snapshot, rebuilding
  /// overlay_ from shadowed base cells and installing one synthetic, evictable
  /// split floor on floors_ so subsequent child branch writes are trailed
  /// properly. A refusal leaves this arena unchanged.
  ArenaResult hydratePrefix(const PrefixSnapshot &snapshot);

  /// Evict the oldest mark floor when a near-root choice point is stolen by
  /// another OR-parallel worker and will never be backtracked locally.
  ArenaManifold *evictOldestMark() noexcept;

private:
  void swap(ArenaManifold &other) noexcept;

  [[nodiscard]] std::expected<std::string, DimensionLookupRefusal>
  boundedTextOf(CellRef ref, DimensionLookupBudget &budget,
                std::optional<gleditor::cpp26::function_ref<bool(std::size_t)>>
                    charge) const;

  [[nodiscard]] bool hasUnsupportedUntrackedPrefixIdentity() const noexcept;
  [[nodiscard]] DimLink *existingLink(std::uint32_t dense, DimRef dim) noexcept;
  [[nodiscard]] DimLink *linkFor(std::uint32_t dense, DimRef dim);
  void setOneSide(std::uint32_t dense, DimRef dim, DimVector dir, CellRef to);
  struct SideWrite {
    CellRef cell;
    DimVector dir;
    std::optional<CellRef> neighbor;
  };
  [[nodiscard]] std::optional<DimLink> localLink(CellRef cell,
                                                 DimRef dim) const;
  void applyLinkWrites(DimRef dim, std::span<const SideWrite> writes);
  void appendLocalLink(CellRef from, DimRef dim, DimVector dir, CellRef to);
  void setContentAt(std::uint32_t dense,
                    std::span<const xanadu::PrimediaSpan> spans);

  /// Save @p dense's slot if it is older than the innermost mark.
  ///
  /// The whole of §5.3's condition, and the WAM's conditional-trailing rule
  /// arrived at from the other direction: a cell younger than the mark is
  /// undone by the truncation that removes it, so trailing it would be
  /// recording an undo for something that will not exist. No attempt is made to
  /// notice a slot already saved under this mark -- a duplicate is harmless,
  /// because replaying in reverse restores the oldest value last, and the WAM
  /// does not deduplicate either.
  void trail(std::uint32_t dense);

  /// The dense slot for @p ref, copying the base's cell into the arena if that
  /// is where it still lives. nullopt if @p ref is a cell of neither.
  ///
  /// Copy-on-write at cell granularity: the whole slot, its links and its
  /// content, so every later read of it is answered from one place and no read
  /// has to merge an override with what it overrides. An evaluation pays one
  /// copy per cell it writes to and nothing for the ones it only reads.
  [[nodiscard]] std::optional<std::uint32_t> shadow(CellRef ref);

  CellRef mintSlot(xanadu::ValueKind kind, std::uint64_t bits,
                   std::span<const xanadu::PrimediaSpan> content);

  std::vector<CellSlot> slots_;
  std::vector<DimLink> links_;
  std::vector<xanadu::PrimediaSpan> content_;
  /// Bytes constructed during evaluation, addressed by scratchScroll spans.
  std::string scratch_;
  /// Text of scratch_ that no limit counts, from start up to end.
  struct ScratchRun {
    std::size_t start{0};
    std::size_t end{0};
  };
  /// In order, and apart from each other.
  std::vector<ScratchRun> exemptScratch_;
  /// The bytes of exemptScratch_.
  std::size_t exemptBytes_{0};
  /// Forgets the exemption of what no longer is in scratch_.
  void trimExemptScratch() noexcept;
  std::vector<TrailEntry> trail_;
  /// Null unless somebody watches (watchWrites).
  std::shared_ptr<WriteJournal> writes_;

  /// The document being read through, or null for a standalone arena.
  const Manifold *base_{nullptr};
  const xanadu::Store *store_{nullptr};
  std::optional<CellRef> authorshipRoot_;
  std::optional<DimRef> absentDimension_;
  std::unordered_set<CellRef> provenanceCells_;
  std::unordered_map<std::string, DimRef> arenaDims_;
  struct DimensionEntry {
    std::string name;
    DimRef dim{noCell};
  };
  /// Dimension-name mappings added under a mark, so release can remove only
  /// entries introduced by the failed branch without copying the whole map.
  std::vector<DimensionEntry> dimensionOrder_;
  /// base CellRef -> the dense slot shadowing it.
  std::unordered_map<CellRef, std::uint32_t> overlay_;
  /// The same refs in the order they were shadowed, so release() can drop the
  /// ones a failed branch took. A map cannot be truncated; this can.
  std::vector<CellRef> shadowOrder_;

  std::size_t liveLinks_{0};
  std::size_t liveContent_{0};
  std::uint32_t outstandingMarks_{0};
  /// The oldest floor is synthetic iff this explicit flag is set.
  bool hasHydrationFloor_{false};

  /// One outstanding mark's arena lengths: §5.3's comparands. `cells` is what
  /// decides whether a cell is old enough to trail; `links` and `content` are
  /// what decide whether it has already been copied out under this mark.
  ///
  /// A stack rather than one value, because the condition is about the
  /// *innermost* mark and nesting is how a resolution engine uses these. Marks
  /// are assumed well nested: release() and discard() pop.
  struct Floors {
    std::uint64_t serial{0};
    std::uint32_t cells{0};
    std::uint32_t links{0};
    std::uint32_t content{0};
  };
  std::vector<Floors> floors_;
  std::uint64_t lastMarkSerial_{0};

  /// Cells [firstDense, next run's firstDense) were minted in `epoch`; cells
  /// before the first run (and base cells) were minted in `floor`. Runs ascend
  /// by firstDense. One is added only when a release truncates, so the cost is
  /// one entry per truncating release above a live cell, not a word per cell.
  struct EpochRun {
    std::uint32_t firstDense{0};
    ReleaseEpoch epoch{0};
  };
  /// Its own type so that the defaulted copy/move assignment of the arena
  /// replaces cells *and* moves the epoch strictly forward, instead of
  /// restarting it at 0 and letting an old witness validate a new cell.
  struct EpochState {
    ReleaseEpoch epoch{0};
    ReleaseEpoch floor{0};
    std::vector<EpochRun> runs;

    EpochState()                       = default;
    EpochState(const EpochState &)     = default;
    EpochState(EpochState &&) noexcept = default;
    EpochState &operator=(const EpochState &other) noexcept {
      return replacedBy(other);
    }
    EpochState &operator=(EpochState &&other) noexcept {
      return replacedBy(other);
    }
    ~EpochState() = default;

  private:
    EpochState &replacedBy(const EpochState &other) noexcept {
      if (this == &other) return *this;
      epoch = std::max(epoch, other.epoch) + 1;
      floor = epoch;
      runs.clear();
      return *this;
    }
  };
  EpochState epochs_;

  /// The refusal for releasing or discarding @p m now, if any.
  [[nodiscard]] std::optional<MarkRefusal>
  markOrderRefusal(const Mark &m) const noexcept;
  /// Whether @p m would consume the sole hydration floor without being the
  /// mark that floor was hydrated under.
  [[nodiscard]] bool staleAgainstHydrationFloor(const Mark &m) const noexcept;

  // Federation storage (§5.7)
  std::vector<Space> spaces_;
  /// Whether attaching each space is what first gave this arena its base or
  /// store, so detaching it can hand them back.
  struct SpaceAdoption {
    bool base{false};
    bool store{false};
  };
  std::vector<SpaceAdoption> spaceAdoptions_;
  std::vector<std::unordered_map<CellRef, CellRef>> spaceProxies_;
  /// The foreign cell a proxy stands for and the manifold that holds it.
  struct ForeignCell {
    const Manifold *manifold{nullptr};
    ForeignRef ref;
  };
  [[nodiscard]] std::optional<ForeignCell>
  foreignCellOf(CellRef ref) const noexcept;

  std::vector<ProxyEntry> proxyOrder_;
  std::vector<CellRef> spaceStoreRefsTail_;
  std::vector<std::optional<DimRef>> spaceStoreRefsDimensions_;

  std::unordered_map<CellRef, CellRef> occurrenceToCanonical_;
  std::unordered_map<CellRef, QuoteViewId> occurrenceToView_;
  std::map<std::pair<QuoteViewId, CellRef>, CellRef> viewCanonicalToOccurrence_;
  std::vector<CellRef> quoteOccurrenceOrder_;

  /// makeQuote() cells -> the space their spans are addressed in, and the
  /// order they were minted in, so release() can drop a failed branch's.
  std::unordered_map<CellRef, std::uint32_t> quoteSpace_;
  std::vector<CellRef> quoteSpaceOrder_;

  std::unordered_map<DimRef, BoundDimensionSet> boundDimensions_;

  struct ShadowEdgeKey {
    std::uint32_t dense{0};
    DimRef dim{noCell};
    DimVector dir{DimVector::POS};
    bool operator==(const ShadowEdgeKey &) const  = default;
    auto operator<=>(const ShadowEdgeKey &) const = default;
  };
  std::set<ShadowEdgeKey> proxyShadowedEdges_;
  std::vector<ShadowEdgeKey> proxyShadowedEdgeOrder_;
  std::optional<CellRef> storesRankTail_;
  std::uint32_t allocationLimit_{ephemeralBit};
  const xanadu::SpanReader *defaultReader_{nullptr};
  mutable std::optional<std::size_t> workRemaining_;
  std::optional<std::size_t> scratchLimit_;
  DimensionLookupLimits dimensionLookupLimits_{};
};

/**
 * @brief Whether @p text, inferred as user text, is @p cell's typed value.
 *
 * True when inferTextValue() gives @p cell's own kind and canonical bits. The
 * copy-to-store roads (promote(), promoteOverlay(), VQL export) ask this to
 * decide between keeping a typed cell's spelling and rendering its bits: R6
 * keeps the spelling, and a cell whose bits were restated without its text no
 * longer reads as what it holds. False for a cell with no scalar kind.
 */
[[nodiscard]] bool textReadsAsValue(const ArenaManifold &arena, CellRef cell,
                                    std::string_view text);

/**
 * @brief Write an arena's answer into a document, as operations.
 *
 * The one road from the ephemeral side to the persistent one, and it works by
 * *mapping* refs rather than by being trusted with them: every arena ref is
 * ephemeralBit-tagged, so a promotion that forgot to translate one would be
 * refused by Store::setLink() rather than quietly persisting a dangling edge.
 *
 * Three things happen per reachable cell, in this order:
 *
 * 1. **A scratch span acquires a permanent address.** Constructed bytes are
 *    spooled into the author's permascroll and the span is rewritten to name
 *    it. This is where vlog §5.5's deferral is paid off.
 * 2. **A deferred scalar rendering is written.** An arena scalar carries bits
 *    only; Store::makeScalarCell() restores R6's other half. A typed cell
 *    that has text of its own keeps it instead -- its store span, address and
 *    all, or its scratch bytes -- whenever textReadsAsValue() holds, so a
 *    user's "1e3" or "007" survives any number of promotions. Text that no
 *    longer reads as the bits is rendered like a computed scalar.
 * 3. **The links are minted**, after every cell exists, because a link needs
 *    both of its ends.
 *
 * @param root the cell the answer hangs off. Only what is reachable from it
 *        along any dimension is promoted -- a failed branch's cells are not
 *        reachable from an answer, which is what makes "promote the answer,
 *        not the search" a graph walk rather than a bookkeeping problem.
 * @param extraRoots additional cells to promote as if reachable. Only cells
 *        this arena holds (minted or shadowed) qualify; an unshadowed base
 *        cell is skipped because expanding it would walk the base document
 *        the walk is written to avoid. Session-mutation folding passes
 *        shadowOrder(): a rank append sitting on a shadowed cell behind
 *        unshadowed base records is invisible to the root walk alone.
 * @return the refusal, having written nothing, when the walk cannot be
 *         promoted; PromoteRefusal names the reason and the offending cell.
 *
 * A cell whose content is a run of several spans is promoted as its first span
 * plus a splice per span after it, since one operation carries one span until
 * U3.4's CompactBinaryV4.
 */
[[nodiscard]] std::expected<Promoted, PromoteRefusal>
promote(xanadu::Store &store, const xanadu::MicroversionId &parent,
        const ArenaManifold &from, CellRef root, PromotionBudget budget = {},
        std::span<const CellRef> extraRoots = {});

/**
 * @brief Write only the overlay cells reachable from @p root into @p
 * targetStore, seeding canonical dimensions in segment 0 so all intra-state
 * links validate locally.
 */
[[nodiscard]] std::optional<Promoted> promoteOverlay(
    const ArenaManifold &arena, CellRef root, xanadu::Store *targetStore,
    const xanadu::MicroversionId &parent = {}, PromotionBudget budget = {});

[[nodiscard]] std::optional<Promoted> promoteOverlay(
    const ArenaManifold &arena, CellRef root, xanadu::Store &targetStore,
    const xanadu::MicroversionId &parent = {}, PromotionBudget budget = {});

[[nodiscard]] std::string
encodeArenaPrefix(const ArenaManifold::PrefixSnapshot &snapshot);

[[nodiscard]] std::optional<ArenaManifold::PrefixSnapshot>
decodeArenaPrefix(std::string_view bytes);

} // namespace zigzag

#endif // ZIGZAG_ARENA_MANIFOLD_HPP
