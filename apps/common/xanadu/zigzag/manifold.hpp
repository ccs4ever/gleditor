/**
 * @file manifold.hpp
 * @brief The structure-map replay product: cells on ranks, folded from
 *        OpKind::Structure operations.
 *
 * A Version is what you get by replaying Insert/Delete/Rearrange/Transclude/
 * PageBreak over an ancestral path. A Manifold is what you get by folding
 * OpKind::Structure over the same path. Two replay products of one spool,
 * neither knowing about the other -- see design/store-slice-convergence.md §3.
 *
 * So a cell is not a new kind of object: it *is* an operation. Its identity is
 * that operation's name in hypertime, its content is the PrimediaSpan the
 * operation carries, and its positions are the Structure operations naming it.
 * Everything below is an index over facts the spool already holds, which is
 * why this class stores nothing that cannot be thrown away and rebuilt.
 */
#ifndef ZIGZAG_MANIFOLD_HPP
#define ZIGZAG_MANIFOLD_HPP

#include <cstddef>
#include <cstdint>
#include <expected>
#include <limits>
#include <map>
#include <memory_resource>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include <gleditor/cpp26.hpp>

#include "common/xanadu/compact_op.hpp"
#include "common/xanadu/extern_ref.hpp"
#include "common/xanadu/ops.hpp"
#include "common/xanadu/spool.hpp"
#include "common/xanadu/zigzag/arena_limits.hpp"
#include "common/xanadu/zigzag/dim_vector.hpp"
#include "common/xanadu/zigzag/manifold_lookup.hpp"
#include "common/xanadu/zigzag/prepared_u32_unordered_map.hpp"

namespace xanadu {
class Store;
struct VersionAnnotation;
} // namespace xanadu

namespace zigzag {

enum class DimensionLookupRefusal : std::uint8_t {
  InvalidRequest,
  DirectoryLimitExceeded,
  ContentSpanLimitExceeded,
  ByteLimitExceeded,
  WorkLimitExceeded,
  FuelLimitExceeded,
};

/// The `system://settings` row a refused dimension lookup ran out of, as data
/// (`arena.dimension_lookup.*`); nothing for a refusal that is not a bound of
/// the lookup (a malformed request, or the caller's own fuel).
[[nodiscard]] constexpr std::optional<std::string_view>
limitKeyOf(const DimensionLookupRefusal refusal) noexcept {
  switch (refusal) {
  case DimensionLookupRefusal::DirectoryLimitExceeded:
    return arena_key::lookupDirectoryCells;
  case DimensionLookupRefusal::ContentSpanLimitExceeded:
    return arena_key::lookupContentSpans;
  case DimensionLookupRefusal::ByteLimitExceeded:
    return arena_key::lookupBytes;
  case DimensionLookupRefusal::WorkLimitExceeded:
    return arena_key::lookupWork;
  case DimensionLookupRefusal::InvalidRequest:
  case DimensionLookupRefusal::FuelLimitExceeded:
    break;
  }
  return std::nullopt;
}

struct DimensionLookupBudget {
  explicit DimensionLookupBudget(
      DimensionLookupLimits configured = zigzagLimits().dimensionLookup)
      : limits(configured), directoryCellsRemaining(configured.directoryCells),
        contentSpansRemaining(configured.contentSpans),
        bytesRemaining(configured.bytes), workRemaining(configured.work) {}

  DimensionLookupLimits limits;
  std::size_t directoryCellsRemaining;
  std::size_t contentSpansRemaining;
  std::size_t bytesRemaining;
  std::size_t workRemaining;
};

/// Preflight aggregate declared spans and bytes before invoking @p readSpan.
/// The callback is borrowed for this call and is never retained. A reader may
/// still allocate internally while producing one span's returned string.
[[nodiscard]] std::expected<std::string, DimensionLookupRefusal>
readDimensionTextBounded(
    std::span<const xanadu::PrimediaSpan> spans, DimensionLookupBudget &budget,
    gleditor::cpp26::function_ref<std::string(const xanadu::PrimediaSpan &)>
        readSpan,
    std::optional<gleditor::cpp26::function_ref<bool(std::size_t)>> charge =
        std::nullopt);

class UnrootedRegistryDependency : public std::runtime_error {
public:
  using std::runtime_error::runtime_error;
};

struct ScrollRecord {
  xanadu::ScrollId id{0};
  CellRef cell{noCell};
  std::string globalKey;
  bool operator==(const ScrollRecord &) const = default;
};

struct ScrollRegistry {
  std::vector<ScrollRecord> scrolls;
  std::unordered_map<std::string, xanadu::ScrollId> byKey;
  std::unordered_map<CellRef, xanadu::ScrollId> byCell;
  std::map<xanadu::ExternOpRef, CellRef> byExtern;
  std::unordered_map<CellRef, xanadu::ExternOpRef> externByCell;

  [[nodiscard]] bool empty() const noexcept { return scrolls.empty(); }
  [[nodiscard]] std::size_t size() const noexcept { return scrolls.size(); }

  [[nodiscard]] std::optional<xanadu::ScrollId>
  scrollIdForCell(const CellRef cell) const noexcept {
    const auto it = byCell.find(cell);
    if (it != byCell.end()) {
      return it->second;
    }
    return std::nullopt;
  }

  [[nodiscard]] std::optional<xanadu::ScrollId>
  scrollIdForKey(const std::string_view key) const noexcept {
    const auto it = byKey.find(std::string(key));
    if (it != byKey.end()) {
      return it->second;
    }
    return std::nullopt;
  }

  [[nodiscard]] const ScrollRecord *
  recordForId(const xanadu::ScrollId id) const noexcept {
    if (id == 0 || id > scrolls.size()) {
      return nullptr;
    }
    return &scrolls[id - 1];
  }

  [[nodiscard]] gleditor::cpp26::optional<const ScrollRecord &>
  findRecord(const xanadu::ScrollId id) const noexcept {
    if (id == 0 || id > scrolls.size()) {
      return gleditor::cpp26::nullopt;
    }
    return scrolls[id - 1];
  }

  [[nodiscard]] std::optional<CellRef>
  placeholderForExtern(const xanadu::ExternOpRef &ref) const noexcept {
    const auto it = byExtern.find(ref);
    if (it != byExtern.end()) {
      return it->second;
    }
    return std::nullopt;
  }

  [[nodiscard]] std::optional<xanadu::ExternOpRef>
  externForPlaceholder(const CellRef cell) const noexcept {
    const auto it = externByCell.find(cell);
    if (it != externByCell.end()) {
      return it->second;
    }
    return std::nullopt;
  }

  [[nodiscard]] gleditor::cpp26::optional<const xanadu::ExternOpRef &>
  findExternForPlaceholder(const CellRef cell) const noexcept {
    const auto it = externByCell.find(cell);
    if (it != externByCell.end()) {
      return it->second;
    }
    return gleditor::cpp26::nullopt;
  }
};

// CellRef, DimRef, and noCell are defined in dim_vector.hpp

/// Dead runs a manifold-shaped structure will carry before compact() is
/// worth doing. Bounded by a multiple of what is live rather than by an
/// absolute size, so a slice being built pays a compaction a bounded number
/// of times however large it gets. The same bound for the same reason in
/// both Manifold and ArenaManifold.
inline constexpr std::size_t compactionSlack = 64;

/**
 * @brief The top bit: this cell is derived and no operation backs it.
 *
 * d.meta-dims is the example the model is built around -- a cell's run of
 * dimensions, read sideways as a rank of clone cells -- and it is generated
 * rather than stored, so its cells cannot have an operation index for a name.
 *
 * This does double duty as the byte-level enforcement of R8: applyStructure()
 * refuses a SetLink naming an ephemeral cell, so "a link into a derived cell
 * cannot be persisted" is checked by the encoding rather than trusted to the
 * caller.
 */
inline constexpr CellRef ephemeralBit = 0x8000'0000U;

[[nodiscard]] constexpr bool isEphemeral(const CellRef ref) noexcept {
  return (ref & ephemeralBit) != 0;
}

/**
 * @brief Why Manifold::applyStructure() refused an operation.
 *
 * A fold cannot throw -- it runs over a spool someone else wrote -- but it
 * must not silently mean something else either. refusedOps() was the only
 * trace; this says which rule the operation broke, so a caller that has just
 * minted one can tell its own mistake from a stale fold.
 */
struct StructureBirthInfo {
  std::uint32_t opIndex{0};
  xanadu::StructureKind kind{xanadu::StructureKind::Cell};
  std::uint32_t containerOp{0};
  xanadu::PrimediaSpan nameSpan{};

  bool operator==(const StructureBirthInfo &) const = default;
};

enum class FoldRefusal : std::uint8_t {
  ScratchAddress,   ///< content names scratchScroll (R8, address side)
  DuplicateCell,    ///< a second Make at one operation index
  UnknownSubject,   ///< the R7 chain reaches no cell this fold holds
  UnknownDimension, ///< a SetLink along a dimension this fold does not hold
  EphemeralTarget,  ///< a SetLink into a derived cell (R8, ref side)
  UnknownTarget,    ///< a SetLink to a cell this fold does not hold
  UnknownVerb,      ///< a StructureVerb this build does not know
  InvalidMakeKind,  ///< Reserved StructureKind, or invalid fields/value on
                    ///< Slice/Xanadoc Make
  WrongContextKind, ///< Operation applied to an incompatible context kind (e.g.
                    ///< PageBreak on Cell)
  ContentRunTooLong,         ///< A cell's content count does not fit CellSlot
  LookupCapacityUnavailable, ///< Lookup storage could not be prepared
  InvalidOperationIndex,     ///< Operation zero cannot name a fold step
};

[[nodiscard]] constexpr std::string_view
toString(const FoldRefusal refusal) noexcept {
  switch (refusal) {
  case FoldRefusal::ScratchAddress:
    return "scratch address";
  case FoldRefusal::DuplicateCell:
    return "duplicate cell";
  case FoldRefusal::UnknownSubject:
    return "unknown subject";
  case FoldRefusal::UnknownDimension:
    return "unknown dimension";
  case FoldRefusal::EphemeralTarget:
    return "ephemeral target";
  case FoldRefusal::UnknownTarget:
    return "unknown target";
  case FoldRefusal::UnknownVerb:
    return "unknown verb";
  case FoldRefusal::InvalidMakeKind:
    return "invalid make kind";
  case FoldRefusal::WrongContextKind:
    return "wrong context kind";
  case FoldRefusal::ContentRunTooLong:
    return "content run too long";
  case FoldRefusal::LookupCapacityUnavailable:
    return "lookup capacity unavailable";
  case FoldRefusal::InvalidOperationIndex:
    return "invalid operation index";
  }
  return "unknown refusal";
}

/// Why Manifold::advance() could not step. A refused fold is carried through
/// as the FoldRefusal that caused it rather than flattened to "false".
struct AdvanceError {
  enum class Kind : std::uint8_t {
    UnknownVersion, ///< the version names no operation in the spool
    MissingNode,    ///< the spool indexes it but holds no compact node
    Refused,        ///< the node was there and the fold refused it
  };
  Kind kind{Kind::UnknownVersion};
  FoldRefusal refusal{FoldRefusal::UnknownVerb}; ///< meaningful for Refused

  bool operator==(const AdvanceError &) const = default;
};

/// The outcome of folding or stepping: nothing on success, the reason if not.
class ManifoldCapacityUnavailable final : public std::exception {
public:
  explicit ManifoldCapacityUnavailable(std::uint32_t opIndex = 0) noexcept
      : opIndex_(opIndex) {}
  [[nodiscard]] std::uint32_t opIndex() const noexcept { return opIndex_; }
  [[nodiscard]] const char *what() const noexcept override {
    return "manifold lookup capacity unavailable";
  }

private:
  std::uint32_t opIndex_;
};

using FoldResult    = std::expected<void, FoldRefusal>;
using AdvanceResult = std::expected<void, AdvanceError>;

/**
 * @brief A cell's two neighbours along one dimension.
 *
 * No dimension is privileged: `dim` is an ordinary CellRef, so a dimension VQL
 * minted this frame costs exactly what d.1 costs. An earlier draft kept a
 * fixed inline array of eight well-known dimensions, which put the privilege
 * back at the storage layer one level down where it is harder to see. It
 * measured 2.7x faster per hop and was removed anyway -- see R12 for the
 * arithmetic, and for the traversal size at which that ruling should be
 * revisited.
 */
struct DimLink {
  DimRef dim{noCell};  ///< the dimension cell
  CellRef pos{noCell}; ///< posward neighbour, noCell if none
  CellRef neg{noCell}; ///< negward neighbour, noCell if none

  [[nodiscard]] constexpr std::optional<CellRef>
  neighbor(const DimVector dir) const noexcept {
    const auto encoded = dir == DimVector::POS ? pos : neg;
    return encoded == noCell ? std::nullopt : std::optional{encoded};
  }

  /// Mutable packed-field access for the storage adapter only.
  [[nodiscard]] constexpr CellRef &
  encodedNeighbor(const DimVector dir) noexcept {
    return dir == DimVector::POS ? pos : neg;
  }

  bool operator==(const DimLink &) const = default;
};
static_assert(sizeof(DimLink) == 12);

/**
 * @brief What is known about one cell, without its links.
 *
 * The links are a contiguous run in the manifold's one arena, addressed by
 * @ref linkOffset and @ref linkCount -- which is also this cell's d.meta-dims,
 * exactly and without a cap.
 */
struct CellSlot {
  /**
   * @brief This cell's content, as a **run** of spans in the manifold's content
   *        arena -- not one inline span.
   *
   * One span could not survive an edit. `setCellText()` had to re-spool the
   * whole content and repoint the cell, so changing one byte of a thousand
   * moved all thousand to a new address and severed every transclusion that
   * shared the old one -- the measurement is in U3. A run keeps the addresses
   * of the text that did not change, which is what makes an edit an edit rather
   * than a replacement.
   *
   * The run is a piece table with `Version`'s semantics and none of its
   * storage: `Version` holds a `std::vector` per document, which at one per
   * cell is the per-cell heap block §6.2 measured a 122x rank-hop penalty for.
   * The spans live in one arena shared by every cell, addressed here the same
   * way the links are.
   */
  std::uint32_t spanOffset{0};  ///< 4: first span of this cell's content run
  std::uint16_t spanCount{0};   ///< 2: length of that run
  std::uint16_t formatFlags{0}; ///< 2: cached presentation format flags

  std::uint32_t birthOp{0};    ///< 4: the MakeCell index; == this CellRef
  std::uint32_t lastOp{0};     ///< 4: head of the micro-history chain (R7)
  std::uint32_t linkOffset{0}; ///< 4: first DimLink of this cell's run
  std::uint16_t linkCount{0};  ///< 2: length of the run
  std::uint8_t valueKind{0};   ///< 1: xanadu::ValueKind of @ref valueBits
  std::uint8_t flags{0};       ///< 1: unclaimed
  std::uint64_t valueBits{0};  ///< 8: canonical scalar bits (R6)

  bool operator==(const CellSlot &) const = default;
};
// Thirty-two, down from forty-eight: an inline 24-byte PrimediaSpan became a
// six-byte reference into an arena. A cell with one span is therefore 32 + 24
// against the 48 it was, and every span after the first costs 24 rather than
// being impossible.
static_assert(sizeof(CellSlot) == 32);

/// Physical CellSlot layout bound; a run cannot contain more entries than its
/// spanCount field can name.
inline constexpr std::size_t maxCellContentSpanCount =
    std::numeric_limits<decltype(CellSlot::spanCount)>::max();
/// A cell's dimension run cannot exceed its 16-bit linkCount field.
inline constexpr std::size_t maxCellLinkRunCount =
    std::numeric_limits<decltype(CellSlot::linkCount)>::max();

/// A borrowed cell slot, or nothing: what slot() answers. A reference into the
/// manifold's slot array, so valid until the next fold or write grows it.
using SlotRef = gleditor::cpp26::optional<const CellSlot &>;

/**
 * @class Manifold
 * @brief A zzstructure over one store's cells: an explicitly materialised view.
 *
 * Not a pretend-pure replay product. Folding Structure over an ancestral path
 * is O(history), and store.hpp guarantees that nothing caches versions, so
 * this one says out loud what it is: fold once from the ancestral path
 * (Store::rebuildManifold), then drive it one operation at a time with
 * advance() or applyStructure(). verifyAgainstFullRebuild() is the honesty
 * mechanism that keeps the incremental state from drifting away from a cold
 * fold the way UnifiedTransclusionEngine::cells_ can. See R9.
 *
 * Nothing in the tree consumes this yet.
 */
class Manifold {
public:
  Manifold();
  explicit Manifold(std::pmr::memory_resource *lookupResource);
  ~Manifold();
  Manifold(const Manifold &other);
  Manifold &operator=(const Manifold &other);
  Manifold(Manifold &&other) noexcept;
  Manifold &operator=(Manifold &&other) noexcept;

  // -- read path: no allocation, no locks, no Store access -------------------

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

  /// Establish or break a link between @p from and @p to along @p dim in @p
  /// dir. If @p to is nullopt, unlinks @p from in that direction. Returns this
  /// pointer for fluent chaining.
  Manifold *link(CellRef from, DimRef dim, DimVector dir,
                 std::optional<CellRef> to = std::nullopt);
  Manifold *link(CellRef from, DirectedDim target,
                 std::optional<CellRef> to = std::nullopt) {
    return link(from, target.dim, target.dir, to);
  }
  Manifold *link(CellRef from, DimRef dim, bool negward,
                 std::optional<CellRef> to = std::nullopt) {
    return link(from, dim, fromNegward(negward), to);
  }

  /// Remove link along @p dim in @p dir from @p from.
  Manifold *unlink(CellRef from, DimRef dim, DimVector dir) {
    return link(from, dim, dir, std::nullopt);
  }

  /// Whether @p cell is a member of @p anchor's rank along @p dim.
  [[nodiscard]] bool rankContains(CellRef anchor, CellRef cell,
                                  DimRef dim) const noexcept;

  /// Insert @p cell into @p anchor's rank along @p dim in @p dir without
  /// severing links. Idempotent if @p cell is already in the rank. Returns this
  /// pointer for fluent chaining.
  Manifold *insertIntoRank(CellRef cell, CellRef anchor, DimRef dim,
                           DimVector dir = DimVector::POS);

  /**
   * @brief The slot for @p ref, or nullptr.
   *
   * Accepts any operation index in a cell's micro-history chain, not only its
   * birth op: a SetLink names its subject by chaining to the previous
   * operation on the same cell (R7), so resolving a chain index to the cell it
   * belongs to is something this class has to be able to do anyway.
   */
  [[nodiscard]] SlotRef slot(CellRef ref) const noexcept;

  /// Whether @p ref names a cell this manifold holds.
  [[nodiscard]] bool contains(CellRef ref) const noexcept {
    return slot(ref).has_value();
  }

  /// How many cells there are.
  [[nodiscard]] std::size_t cellCount() const noexcept { return slots.size(); }

  /// How many cells a walk through this manifold could visit: RankView's
  /// cycle bound. The same as cellCount() here; ArenaManifold's differs.
  [[nodiscard]] std::size_t traversalBound() const noexcept {
    return slots.size();
  }

  /// Every cell, in the order the fold minted them.
  [[nodiscard]] std::span<const CellSlot> cells() const noexcept {
    return slots;
  }

  /// The spans @p ref's content is assembled from, in order. Empty for a cell
  /// with no content. The addresses are what a transclusion shares, so this is
  /// the honest answer to "what is this cell made of" -- textOf() is the
  /// convenience over it.
  [[nodiscard]] std::span<const xanadu::PrimediaSpan>
  contentOf(CellRef ref) const noexcept;

  /**
   * @brief Splice @p inserted into an existing span run using fold semantics.
   *
   * This is the canonical piece-table transform shared with Store-side
   * capacity checks. It preserves the existing split, insertion placement,
   * empty-piece removal, and contiguous-address coalescing rules.
   */
  [[nodiscard]] static std::vector<xanadu::PrimediaSpan>
  splicedContent(std::span<const xanadu::PrimediaSpan> existing,
                 std::uint64_t at, std::uint64_t removing,
                 const xanadu::PrimediaSpan &inserted);

  /// The content of @p ref, read through @p reader.
  ///
  /// Answers std::string rather than the string_view the design sketched:
  /// SpanReader::read() returns by value, because content can come from a
  /// torrent rather than from memory this process already has mapped.
  [[nodiscard]] std::string textOf(CellRef ref,
                                   const xanadu::SpanReader &reader) const;

  /// The typed value of @p ref, when it carries bits of that kind -- and
  /// nothing when it carries another, rather than converting. A cell holding
  /// the integer 1 and a cell holding `true` render differently and mean
  /// different things, so reading one as the other is the caller's decision to
  /// state rather than this class's to make.
  ///
  /// Never parses the cell's text: the whole point of R6 carrying both halves
  /// is that a query reads the bits. textOf() is the other half.
  [[nodiscard]] std::optional<double> asDouble(CellRef ref) const noexcept;
  [[nodiscard]] std::optional<bool> asBool(CellRef ref) const noexcept;
  [[nodiscard]] std::optional<std::int64_t> asInt64(CellRef ref) const noexcept;

  /// The target operation index of @p ref, when it is an OpHandle cell -- and
  /// nothing when it is not.
  [[nodiscard]] std::optional<CellRef> handleTarget(CellRef ref) const noexcept;

  /// Which of the above would answer, or ValueKind::None for a cell whose
  /// content is just content.
  [[nodiscard]] xanadu::ValueKind valueKindOf(CellRef ref) const noexcept;

  /**
   * @brief The group master of @p ref, following @p cloneDim negward.
   *
   * Takes the dimension rather than assuming one: d.clone is a cell like every
   * other dimension (R2), so there is no compiled-in ordinal to reach for.
   * dimensionNamed() is how a caller finds it by name.
   *
   * A rank that loops answers the cell it started from rather than spinning,
   * the same way zzcore's findCloneMaster() does. nullopt when this manifold
   * does not hold @p ref -- a cell it has never heard of has no master.
   */
  [[nodiscard]] std::optional<CellRef>
  cloneMaster(CellRef ref, DimRef cloneDim) const noexcept;

  /**
   * @brief The dimensions @p ref links on -- d.meta-dims, read off the run.
   *
   * Exact and uncapped; the fixed array this replaced could only ever report
   * its first eight. The rank of ephemeral clone cells R12 describes is the
   * same information spelled in the manifold's own vocabulary, and is not
   * materialised here because nothing traverses it yet.
   */
  [[nodiscard]] std::span<const DimLink>
  dimensionsOf(CellRef ref) const noexcept;

  /// Every dimension in the slice: the d.dims rank, walked posward from home.
  [[nodiscard]] std::span<const DimRef> dimensions() const;

  /// The dimension whose content reads as @p name, or nullopt. A linear walk
  /// of the d.dims rank, which is a dozen cells in a slice rather than a lookup
  /// worth indexing.
  [[nodiscard]] std::optional<DimRef>
  dimensionNamed(std::string_view name, const xanadu::SpanReader &reader) const;

  /// Bounded shared name matcher. Does not populate the lazy directory cache
  /// or register a dimension name. The optional callback charges caller fuel.
  [[nodiscard]] std::expected<std::optional<DimRef>, DimensionLookupRefusal>
  dimensionNamedBounded(
      std::string_view name, const xanadu::SpanReader &reader,
      const DimensionLookupLimits &limits,
      std::optional<gleditor::cpp26::function_ref<bool(std::size_t)>> charge =
          std::nullopt) const;
  [[nodiscard]] std::expected<std::optional<DimRef>, DimensionLookupRefusal>
  dimensionNamedBounded(
      std::string_view name, const xanadu::SpanReader &reader,
      DimensionLookupBudget &budget,
      std::optional<gleditor::cpp26::function_ref<bool(std::size_t)>> charge =
          std::nullopt) const;

  /// Find a dimension by name using the associated Store as the reader;
  /// nullopt too when no Store is attached.
  [[nodiscard]] std::optional<DimRef>
  dimensionNamed(std::string_view name) const;

  /// The backing Store for this manifold view, or nullptr if unattached.
  [[nodiscard]] xanadu::Store *store() const noexcept { return store_; }
  Manifold *setStore(xanadu::Store *s) noexcept;

  // -- store-backed queries: need the associated Store -----------------------

  /**
   * @brief Every operation that shaped @p cell in this folded state,
   *        chronological (oldest first).
   *
   * Empty for an unattached manifold, an absent cell, or a malformed chain.
   */
  [[nodiscard]] std::vector<std::uint32_t> historyOf(CellRef cell) const;

  /**
   * @brief Content of @p cell as of @p op, which must be in its chain.
   *
   * Empty if @p op is not in @p cell's history.
   */
  [[nodiscard]] std::vector<xanadu::PrimediaSpan>
  contentAsOf(CellRef cell, std::uint32_t op) const;

  struct Edition {
    CellRef cell{noCell};
    std::string name;
    std::optional<CellRef> handle;
    std::optional<std::uint32_t> targetOp;
  };

  /**
   * @brief All editions designated in this folded state on d.editions,
   *        in rank order.
   *
   * Empty for an unattached manifold, or when d.editions has no cells.
   */
  [[nodiscard]] std::vector<Edition> editions() const;

  /**
   * @brief Lookup an edition by name in this folded state.
   */
  [[nodiscard]] std::optional<Edition>
  editionNamed(std::string_view name) const;

  /// The CellRef of an OpHandle targeting @p targetOp, if any.
  [[nodiscard]] std::optional<CellRef>
  findOpHandle(std::uint32_t targetOp) const noexcept;

  /// Look up the VersionAnnotation associated with @p targetOp in this folded
  /// state.
  [[nodiscard]] std::optional<xanadu::VersionAnnotation>
  versionAnnotation(std::uint32_t targetOp) const;
  [[nodiscard]] std::optional<xanadu::VersionAnnotation>
  versionAnnotation(std::uint32_t targetOp, const xanadu::Store &store) const;

  /// Look up the VersionAnnotation associated with handle cell @p handle.
  [[nodiscard]] std::optional<xanadu::VersionAnnotation>
  versionAnnotationForHandle(CellRef handle) const;
  [[nodiscard]] std::optional<xanadu::VersionAnnotation>
  versionAnnotationForHandle(CellRef handle, const xanadu::Store &store) const;

  /// All aliases recorded in this folded state (both on d.editions and
  /// d.alias), paired with their target operation index.
  [[nodiscard]] std::vector<std::pair<std::string, CellRef>> aliases() const;
  [[nodiscard]] std::vector<std::pair<std::string, CellRef>>
  aliases(const xanadu::Store &store) const;

  /**
   * @brief Replay product index of the scroll registry (§5.4).
   *
   * Walks d.scrolls and d.scroll-refs to map scroll cells and placeholders
   * to derived local ScrollIds and global keys.
   */
  [[nodiscard]] ScrollRegistry
  scrollRegistry(const xanadu::SpanReader &reader) const;

  [[nodiscard]] ScrollRegistry scrollRegistry() const;

  [[nodiscard]] std::vector<ScrollRecord> scrolls() const;

  /**
   * @brief Replay product index of links (§5.4).
   *
   * Walks d.links off home, decoding endpoints on d.from and d.to,
   * link type on d.linktype, tier on d.linktier, owner on d.owner,
   * and curator on d.curator.
   */
  [[nodiscard]] std::map<CellRef, xanadu::Link>
  links(const xanadu::SpanReader &reader) const;

  [[nodiscard]] std::map<CellRef, xanadu::Link> links() const;

  /**
   * @brief Collect all cells within @p radius hops from @p start along any
   *        dimension link.
   *
   * If @p start is absent, defaults to home() if valid, or the first cell.
   * If @p radius is absent, returns every cell. Negative radii are refused.
   */
  [[nodiscard]] std::vector<CellRef>
  cellsWithinRadius(std::optional<CellRef> start = std::nullopt,
                    std::optional<int> radius    = 3) const;

  [[nodiscard]] std::unordered_set<CellRef>
  cellsWithinRadiusSet(std::optional<CellRef> start = std::nullopt,
                       std::optional<int> radius    = 3) const;

  /// Set presentation formatting flags on @p ref.
  Manifold *setFormatFlags(CellRef ref, std::uint16_t flags) noexcept;

  /// The two cells genesis mints by fiat: the first two cells folded, in the
  /// order Store::sliceGenesis() mints them. Absent if genesis was never
  /// called. See R5 and R12.
  [[nodiscard]] std::optional<CellRef> home() const noexcept { return home_; }
  [[nodiscard]] std::optional<DimRef> dimsDimension() const noexcept {
    return dimsDim_;
  }

  /// The highest operation index this fold has seen. What
  /// verifyAgainstFullRebuild() re-folds from.
  [[nodiscard]] std::uint32_t foldedThrough() const noexcept {
    return foldedThrough_;
  }

  /// How many operations applyStructure() refused. Nonzero means the spool
  /// holds a Structure operation this manifold could not make sense of -- an
  /// unknown subject, an ephemeral target -- and the count is the only trace,
  /// since folding cannot throw.
  [[nodiscard]] std::uint32_t refusedOps() const noexcept {
    return refusedOps_;
  }

  /// All external reference placeholder cells folded in this manifold.
  [[nodiscard]] std::span<const CellRef> externalCells() const noexcept {
    return externalCells_;
  }

  /// How many unresolved external cell references exist in this folded state.
  [[nodiscard]] std::uint32_t unresolvedExternals() const noexcept {
    return unresolvedExternals_;
  }

  /// Whether @p op is a live Cell in this manifold.
  [[nodiscard]] bool isCell(const CellRef op) const noexcept {
    return contains(op);
  }

  /// Whether @p op is a recognized structure birth (Cell, Slice, or Xanadoc).
  [[nodiscard]] bool isStructureBirth(const std::uint32_t op) const noexcept {
    return structureBirths_.contains(op);
  }

  /// The StructureKind of birth @p op, or nullopt if not a structure birth.
  [[nodiscard]] std::optional<xanadu::StructureKind>
  structureKind(const std::uint32_t op) const noexcept {
    const auto it = structureBirths_.find(op);
    if (it != structureBirths_.end()) {
      return it->second.kind;
    }
    return std::nullopt;
  }

  /// The immediate container birth of @p op (0 for top-level), or nullopt if
  /// not a birth.
  [[nodiscard]] std::optional<std::uint32_t>
  containerOf(const std::uint32_t op) const noexcept {
    const auto it = structureBirths_.find(op);
    if (it != structureBirths_.end()) {
      return it->second.containerOp;
    }
    return std::nullopt;
  }

  /// The birth name span of @p op, or nullopt if not a birth.
  [[nodiscard]] std::optional<xanadu::PrimediaSpan>
  structureNameSpan(const std::uint32_t op) const noexcept {
    const auto it = structureBirths_.find(op);
    if (it != structureBirths_.end()) {
      return it->second.nameSpan;
    }
    return std::nullopt;
  }

  /// The structure birth info for @p op, or nullopt.
  [[nodiscard]] std::optional<StructureBirthInfo>
  structureBirth(const std::uint32_t op) const noexcept {
    const auto it = structureBirths_.find(op);
    if (it != structureBirths_.end()) {
      return it->second;
    }
    return std::nullopt;
  }

  /// All structure birth operations folded in this manifold.
  [[nodiscard]] std::vector<std::uint32_t> structureBirths() const;

  /// All structure birth operations of a specific kind.
  [[nodiscard]] std::vector<std::uint32_t>
  structureBirths(xanadu::StructureKind kind) const;

  /// Walk containment edges up from birth @p birthOp to top-level, returning
  /// the sequence from top-level root down to @p birthOp, or empty if
  /// invalid/broken.
  [[nodiscard]] std::vector<std::uint32_t>
  containmentPath(std::uint32_t birthOp) const;

  /// Whether birth @p birthOp has a valid, unbroken, non-cyclic containment
  /// path to a recognized top-level root.
  [[nodiscard]] bool validateContainment(std::uint32_t birthOp) const;

  // -- fold path: driven only by Store ---------------------------------------

  /**
   * @brief Fold one Structure operation in.
   *
   * Refuses, without throwing and without mutating anything, an operation it
   * cannot make sense of: a SetLink or SetValue whose subject chain does not
   * reach a cell this manifold holds, a second MakeCell at one index, or --
   * R8's boundary as a bit rather than a convention -- a link whose target or
   * dimension isEphemeral(). Authored semantic refusals bump refusedOps(); a
   * lookup-capacity refusal leaves the logical fold position and counters
   * unchanged so the caller can retry or abort.
   *
   * Anything that is not OpKind::Structure is ignored -- and answers success,
   * since there was nothing to refuse -- so a caller may hand over every node
   * on a path without filtering first.
   */
  FoldResult applyStructure(std::uint32_t opIndex,
                            const xanadu::CompactOpNode &node) noexcept;

  /**
   * @brief Fold in the one operation that reaches @p version from the state
   *        this manifold already represents.
   *
   * The Manifold half of Store::advance(): incremental application is the
   * whole reason R9 tolerates a materialised view, and this is what a caller
   * that has just recorded a Structure operation calls instead of re-folding.
   *
   * @return an AdvanceError when @p version names no operation (the caller's
   *         cue to rebuild, the manifold untouched) or when the fold refused
   *         the operation it names.
   */
  AdvanceResult advance(const xanadu::Store &store,
                        const xanadu::MicroversionId &version);

  /**
   * @brief advance(), or a full fold at @p version when the step is refused.
   *
   * For a caller that needs this manifold at @p version whatever happened --
   * one about to hand it to Store::setLink() as the fold `known` at its
   * parent, where a manifold left behind is a programming error nothing can
   * detect. A refusal is logged, not swallowed.
   */
  Manifold *advanceOrRefold(const xanadu::Store &store,
                            const xanadu::MicroversionId &version);

  /// Discard the arena's dead runs, leaving every cell's links contiguous in
  /// dense order. A full fold ends with one of these, so a freshly rebuilt
  /// manifold has a tight arena and the per-cell cost R12 quotes.
  Manifold *compact();

  // -- honesty ---------------------------------------------------------------

  /**
   * @brief Whether this incrementally-driven state equals a cold fold.
   *
   * Re-folds @p store from scratch through foldedThrough() and compares what
   * it means rather than how it is laid out: dense ids and arena offsets are
   * allowed to differ, cells and their links are not.
   *
   * This is the mechanism R9 puts in place of a promise. A view that is
   * cheaper than the thing it is a view of is a view that can drift, and the
   * only defence is to be able to ask.
   */
  [[nodiscard]] bool verifyAgainstFullRebuild(const xanadu::Store &store) const;

  /// Whether two manifolds hold the same cells with the same links, however
  /// their arenas are laid out.
  [[nodiscard]] bool equivalentTo(const Manifold &other) const;

private:
  [[nodiscard]] std::expected<std::optional<DimRef>, DimensionLookupRefusal>
  dimensionNamedImpl(
      std::string_view name, const xanadu::SpanReader &reader,
      DimensionLookupBudget &budget,
      std::optional<gleditor::cpp26::function_ref<bool(std::size_t)>> charge,
      bool legacyMode) const;

  friend struct ManifoldTestAccess;
  friend class xanadu::Store;
  Manifold *setOpCountHint(std::size_t hint) noexcept {
    byRef.setOpCountHint(hint);
    return this;
  }
  /// Count @p why and hand it back as the fold's answer.
  FoldResult refuse(const FoldRefusal why) noexcept {
    refusedOps_++;
    return std::unexpected{why};
  }

  /// The dense id for @p ref, or nullopt. Resolves chain indices as slot()
  /// does.
  [[nodiscard]] std::optional<std::uint32_t>
  denseOf(CellRef ref) const noexcept;

  /// @p cell's link to @p dim, appending an entry to its run if it has none.
  /// Returns nullptr only if the run cannot be grown.
  [[nodiscard]] DimLink *linkFor(std::uint32_t dense, DimRef dim);

  /// @p cell's existing link to @p dim, or nullptr.
  [[nodiscard]] DimLink *existingLink(std::uint32_t dense, DimRef dim) noexcept;

  void setOneSide(std::uint32_t dense, DimRef dim, DimVector dir, CellRef to);

  /// Replace @p dense's content run with @p spans, growing or relocating the
  /// arena as needed.
  FoldResult setContent(std::uint32_t dense,
                        std::span<const xanadu::PrimediaSpan> spans);

  /// Replace [@p at, @p at + @p removing) of @p dense's content with
  /// @p inserted, keeping the addresses of everything either side.
  FoldResult spliceContent(std::uint32_t dense, std::uint64_t at,
                           std::uint64_t removing,
                           const xanadu::PrimediaSpan &inserted);
  FoldResult
  applyStructureImpl(std::uint32_t opIndex, const xanadu::CompactOpNode &node,
                     std::optional<std::uint32_t> resolvedCellDense) noexcept;

  std::vector<CellSlot> slots;
  /// The CSR arena. A cell's run is grown in place when it is the arena's
  /// tail and relocated to the end otherwise, so the arena accumulates dead
  /// runs while a slice is being built and compact() reclaims them. There is
  /// no per-cell spare-capacity field on purpose: CellSlot is 48 bytes by
  /// assertion, and spending four of them on a capacity would have made the
  /// run design cost exactly what the fixed array it replaced cost (R12's
  /// 108 bytes per cell against 112), which is most of why the run won.
  std::vector<DimLink> links_;
  /// The content arena, run per cell, grown and compacted exactly as @ref links
  /// is. Separate from the links because the two grow independently: a cell
  /// gains dimensions and gains text at different times, and interleaving them
  /// in one arena would relocate a run every time the other kind was appended.
  std::vector<xanadu::PrimediaSpan> content;
  std::size_t liveContent{0};
  /// Operation index -> dense id, for every operation in a cell's chain and
  /// not only for its birth op -- see slot().
  detail::ManifoldOpIndexMap byRef;
  /// Live entries in @ref links. The difference against links.size() is the
  /// dead runs compact() would reclaim.
  std::size_t liveLinks{0};

  std::optional<CellRef> home_;
  std::optional<DimRef> dimsDim_;
  std::uint32_t foldedThrough_{0};
  std::uint32_t refusedOps_{0};
  std::vector<CellRef> externalCells_;
  std::uint32_t unresolvedExternals_{0};
  detail::PreparedU32UnorderedMap<StructureBirthInfo> structureBirths_;

  /// dimensions() is a rank walk, and a span has to point at something.
  mutable std::vector<DimRef> dimsCache;
  mutable bool dimsCacheStale{true};

  xanadu::Store *store_{nullptr};
};

} // namespace zigzag

#endif // ZIGZAG_MANIFOLD_HPP
