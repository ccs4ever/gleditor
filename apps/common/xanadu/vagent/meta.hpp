/**
 * @file meta.hpp
 * @brief The `std:meta` non-mutation surface, engine level
 *        (design/vagent-metaprogramming.md §6.1, §6.2, §6.7, §7.2 —
 *        phase 3 of design/vagent-metaprogramming-implementation.md).
 *
 * `std:meta` is a prelude in the `std:agent` style: its routines are Vortex
 * walks over program structure against roots the *adapter* binds (V10's
 * mechanism — data-minted cells and dimensions, never C++ registration).
 * This TU is the kernel-side implementation those routines run: the read
 * group (`program` through `label_of`, `validate`, `weight_of`, `value_of`,
 * `next_rand`), `run`'s `#Call` frame convention, `reify`'s `+d.recipe`
 * replay, and phase 4's mutation surface — the `graft_*` session verbs,
 * their durable `learn_*` twins, `prune`/`unlearn`, `set_weight` and
 * `sprout_synapse`. The `learn_*` verbs write `d.patch` records and
 * `d.code` registrations an incarnation-local EDL can replay; crossing
 * a store boundary is phase 6's transport seam, not this surface.
 *
 * The bind set is harness-supplied in this phase: `mintMetaBindSet` performs
 * the no-marks mint the adapter performs at genesis — the eleven apparatus
 * dims filed on the `d.dims` rank, the `validate` constants as data cells,
 * plus the two non-dim roots (program root, agent cell) bound by hand.
 * Resolvers never mint except through the documented session channels
 * (memo records, wrapper heads, `d.validate` tag cells, `d.clone` capture
 * appends, `d.vars` records and the serial counter).
 */
#ifndef COMMON_XANADU_VAGENT_META_HPP
#define COMMON_XANADU_VAGENT_META_HPP

#include <array>
#include <cstdint>
#include <expected>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "common/xanadu/vagent/p16.hpp"
#include "common/xanadu/vagent/records.hpp"
#include "common/xanadu/vortex/vortex_core.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"
#include "common/xanadu/zigzag/cell_views.hpp"
#include "common/xanadu/zigzag/dim_vector.hpp"

namespace xanadu::vagent {

using zigzag::CellRef;
using zigzag::DimRef;
using zigzag::DimVector;
using zigzag::Negward;
using zigzag::noCell;
using zigzag::Posward;
using zigzag::vortex::CellReference;
using zigzag::vortex::CellValue;
using zigzag::vortex::OpcodeKind;
using zigzag::vortex::VortexCore;
using zigzag::vortex::VortexVM;

/// The durable monotone serial's `d.vars` record key on the agent cell —
/// the one counter `reify`'s `<serial>`, a patch's `ordinal` and
/// `validate`'s pass serial all draw (§6.1, §6.7, §7.2). A `+d.vars → [key]
/// +d.values → Int64` record, minted on first draw.
inline constexpr std::string_view kMetaSerialKey = "meta.serial";

/// The seventeen data-minted apparatus dimensions §6.1 binds — data, never
/// `SystemDimensions` fields, minted through the V10 mechanism on the
/// no-marks path and filed on the persistent `d.dims` rank.
struct MetaDimensions {
  DimRef code{};         ///< d.code — agent → registered fragment heads
  DimRef patch{};        ///< d.patch — agent → patch records (learn EDL)
  DimRef weight{};       ///< d.weight — junction/record scalar edge
  DimRef synapse{};      ///< d.synapse — agent's junction rank
  DimRef entry{};        ///< d.entry — head → entry op
  DimRef patchHead{};    ///< d.patch-head — patch → head-name chain
  DimRef validate{};     ///< d.validate — validate()'s tag-cell dim
  DimRef refs{};         ///< d.refs — head's marking inventory rank
  DimRef ref{};          ///< d.ref — record → the cell it marks
  DimRef recipe{};       ///< d.recipe — head's replay template rank
  DimRef refFor{};       ///< d.refFor — ref-capture record → slot
  DimRef patchClause{};  ///< d.patch-clause — patch → reference cell
                         ///< naming the clause it installed
  DimRef patchSymbol{};  ///< d.patch-symbol — learn_method patch →
                         ///< reference cell naming the symbol it installed
  DimRef patchTarget{};  ///< d.patch-target — learn_where/learn_body patch
                         ///< → reference cell naming the program-original
                         ///< clause it patched
  DimRef patchOver{};    ///< d.patch-over — learn_where/learn_body patch →
                         ///< reference cell naming the patch that
                         ///< installed the learned clause it patched
  DimRef patchFault{};   ///< d.patch-fault — agent rank of fault
                         ///< tombstones, each `+d.ref` → a dropped patch
  DimRef patchUnlearn{}; ///< d.patch-unlearn — agent rank of unlearn
                         ///< tombstones, each `+d.ref` → a retired patch
  DimRef targetModule{}; ///< d.target-module — a patch or a call
                         ///< name-record → reference cell naming the
                         ///< module its symbol target lives on
  DimRef declarations{}; ///< d.decl — declaration table → its
                         ///< declaration symbols (records.hpp)
  DimRef apparatus{};    ///< d.apparatus — a minted label cell → a marker
                         ///< cell: the label is the machine's own
                         ///< (`patch:<n>`, `reify:…`), so no user label
                         ///< can collide with it by spelling
  /// One dim per patch verb, indexed by `PatchVerb`: the patch cell's link
  /// along its verb's dim *is* the verb, so replay dispatches on which dim
  /// the patch leaves by and never on a verb's spelling.
  std::array<DimRef, 5> patchVerb{};
  DimRef lineage{};        ///< d.lineage — reify twin → source head rank
  DimRef kindRegistered{}; ///< d.kind-registered — durable registered heads
  DimRef pendingReg{};     ///< d.pending-reg — trailed pending reg queue
  DimRef astKinds{};       ///< d.ast.kinds — R1 AST kind vocabulary rank
  /// VAgent's fragment descriptor and image fields (records.hpp).
  FragmentRecordDims fragment{};
};

/// The five durable verbs a `d.patch` record can carry. Order is the index
/// into `MetaDimensions::patchVerb`.
enum class PatchVerb : std::uint8_t {
  LearnPlan,
  LearnHandler,
  LearnWhere,
  LearnBody,
  LearnMethod,
};

/// A symbol the caller names as a pair: the module (absent means the agent's
/// own module) and the symbol's own name. The caller states which part is
/// which, so a name containing `:` is never split and no resolution guess
/// ("split only when the qualifier is a module") is needed.
struct SymbolTarget {
  std::optional<std::string_view> module;
  std::string_view name;
};

struct MetaRuntimeLimits {
  std::size_t maxRegisterOps{512};
  std::size_t maxPendingRegisters{64};
  std::size_t maxRegisteredHeads{256};
  std::size_t maxReplayFailures{1};
};

/// `validate`'s adapter-bound constants (§6.1: the enum's integers are
/// serialized data, so they arrive as bound cells, not prelude literals):
///
/// - `linkedCeiling` — an Int64 scalar cell holding the enum's last
///   ordinal, the `int64`-decodes-as-an-op-kind test's bound.
/// - `arityTable` — a cell whose `+d.step` rank lists one `(op, in, out)`
///   Int64 triple per op kind, in the recipe-tuple convention: three
///   consecutive members name the op ordinal, the input-wing arity and the
///   output-wing arity. A visited op kind absent from the table fails,
///   and the refusal names the ordinal. For a kind listed in
///   `variadicKinds` the input arity is a minimum.
/// - `variadicKinds` — a cell whose `+d.step` rank lists `(op, stride,
///   maxInputs)` Int64 triples for the kinds whose input wing is a fixed head
///   followed by repeated groups of `stride` operands (MaskProbe's
///   dimension/mask pairs, ProjectTopology's edge pairs, Linked's one optional
///   filter pair): the input count must be the table's minimum plus a whole
///   number of strides, and no more than `maxInputs`. VAgent's canonical
///   arity stays finite even where the VM's accepted forms are wider.
/// - `impureKinds` — a cell whose `+d.step` rank lists the Int64 op ordinals
///   a `pure`-flagged fragment may not contain.
struct MetaValidateConstants {
  CellRef linkedCeiling{};
  CellRef arityTable{};
  CellRef variadicKinds{};
  CellRef impureKinds{};
};

/// The program-lineage record `learn_*`'s sideness gate consumes
/// (§6.6): `programRef` is the phase-3 bind record's `program()` — a
/// persistent image ref no later than `imageExtent`, the image's op
/// extent — and `imageExtent` is the bound image refs compare against.
/// An ephemeral arena model compares its dense id instead; a
/// persistent incarnation compares the spool position. Absent, every
/// `learn_*` refuses closed as "no program lineage".
struct MetaLineage {
  CellRef programRef{};
  std::uint32_t imageExtent{0};
};

/// `std:meta`'s runtime roots — everything the resolvers start from.
struct MetaBindSet {
  CellRef programRoot{}; ///< `program()` — the program root cell.
  CellRef agentCell{};   ///< `agent_cell()` — this agent's own cell.
  /// The agent's own declaration table (module.hpp) — the home bare
  /// `goal`/`owner` names in `graft_*`/`learn_*` resolve against, and the
  /// rank they rewrite: the instance image's, never the published module's.
  CellRef ownModule{};
  MetaDimensions dims{};
  MetaValidateConstants validate{};
  MetaRuntimeLimits limits{};
  /// `learn_*`'s sideness/closedness gate — absent binds refuse the
  /// durable verbs fail-closed (§6.6).
  std::optional<MetaLineage> lineage;
};

/// The phase-3 harness mint: files the eleven apparatus dims (V10's
/// mechanism — `findOrMintDimension` per name, which resolves a filed name
/// and mints only the missing), then mints the three `validate` constant
/// cells. Refused with a named error while any mark is outstanding:
/// `arenaDims_` is an untrailed map (`arena_manifold.cpp:78-105`), so a
/// session-side mint under live marks desyncs the dim table on release
/// (the P17-class hazard §6.5 names). `arena` must therefore be quiescent.
/// The two non-dim roots arrive by argument — the harness owns which cells
/// play program and agent.
[[nodiscard]] std::expected<MetaBindSet, std::string>
mintMetaBindSet(zigzag::ArenaManifold &arena, VortexCore &core,
                CellRef programRoot, CellRef agentCell);

/// A `run` call's outcome (§6.2). `produced` false is soft expression
/// failure inside the caller's choice structure; `refusal` names the
/// headless/arity/descriptor refusal classes, which are refusals, not
/// failures.
struct MetaRunOutcome {
  enum class Refusal : std::uint8_t {
    None,
    NotAHead,      ///< operand carries no +d.entry / +d.values descriptor
    NoDescriptor,  ///< descriptor lacks the result/produced records
    ArityMismatch, ///< args.size() != descriptor's declared arity
    VmFault,       ///< the VM run itself did not succeed
  };
  Refusal refusal{Refusal::None};
  bool produced{false};
  std::optional<CellValue> result;
  std::string detail;
};

/// `validate`'s report (§7.2): `ok` false names the first failed clause.
struct MetaValidateReport {
  bool ok{false};
  std::string detail;
};

/// `verifyClosed`'s report (§6.6): `closed` false carries the first
/// refusal class in `detail` (an unnamed program-side reference, a
/// fail-forever run-record); `notes` collect the admitted-but-flagged
/// classes — fail-until-resume name-records ride to genesis, they are
/// not refusals.
struct MetaClosedReport {
  bool closed{false};
  std::string detail;
  std::vector<std::string> notes;
};

/// The options §7.2's walk needs from the calling context: whether the
/// graph is `run`-reachable (the Return-tail check)
/// and whether the fragment's descriptor flags it `pure` (the
/// impure-kind-set check).
struct MetaValidateOptions {
  bool runReachable{true};
  bool expectPure{false};
  /// The fragment is the compiler's, which may hold kCompiledKinds too
  /// (opcode_policy.hpp).
  bool compiled{false};
};

/**
 * @brief `std:meta`'s engine-level routines over one bound root set.
 *
 * Every resolver is a read over `binds_` plus the arena; the documented
 * writes are the session channels the spec assigns: memo records and
 * wrapper heads (`test_of`/`body_of`), `d.validate` tag cells
 * (`validate`), `d.vars` records and the serial counter (`weight_of`'s
 * keyed read is a read — `nextSerial` is the only writer of the record),
 * and `reify`'s fresh copy. Refusals come back as `std::expected` errors
 * or `MetaRunOutcome::Refusal`, never as thrown `Diagnostic`s.
 */
class MetaRuntime {
public:
  MetaRuntime(VortexCore &core, VortexVM &vm, MetaBindSet binds)
      : core_(core), vm_(vm), binds_(binds) {
    // Structural nil is a self-link on d.nil; make the dimension available to
    // set_link/append_link before any emitter constructs an empty list.
    core_.findOrMintDimension(zigzag::kNilDimension);
  }

  [[nodiscard]] const MetaBindSet &binds() const noexcept { return binds_; }
  [[nodiscard]] const MetaRuntimeLimits &limits() const noexcept {
    return binds_.limits;
  }
  MetaRuntime *setLimits(MetaRuntimeLimits limits) noexcept {
    binds_.limits = limits;
    return this;
  }
  [[nodiscard]] VortexCore &core() noexcept { return core_; }
  [[nodiscard]] VortexVM &vm() noexcept { return vm_; }
  [[nodiscard]] zigzag::ArenaManifold &arena() const noexcept {
    return core_.arena();
  }

  // -- Roots -------------------------------------------------------------
  [[nodiscard]] CellRef program() const noexcept { return binds_.programRoot; }
  [[nodiscard]] CellRef agentCell() const noexcept { return binds_.agentCell; }

  // -- The reflect family (§6.1/§6.7) --------------------------------------

  /// `module_named(path)`: the module cell carrying @p path verbatim on the
  /// program root's `+d.stdlib` rank, the first by rank order, or absent.
  [[nodiscard]] std::optional<CellRef> moduleNamed(std::string_view path) const;

  /// `symbol_named(owner, name)`: the `d.symbols` symbol cell on the module
  /// @p owner names whose content is @p name verbatim (a module symbol's
  /// shape — the name lives as cell content, not a `+d.name` edge).
  [[nodiscard]] std::optional<CellRef> symbolNamed(std::string_view owner,
                                                   std::string_view name) const;
  /// The same lookup against a module cell already in hand (a record's
  /// `d.target-module` reference).
  [[nodiscard]] std::optional<CellRef> symbolNamed(CellRef module,
                                                   std::string_view name) const;

  /// `clauses_of(cell)`: the cell's `+d.clause` rank — plans of a goal,
  /// handlers of an event type.
  [[nodiscard]] std::vector<CellRef> clausesOf(CellRef cell) const;
  /// Whether @p patch is the patch @p cell is about: the clause or symbol it
  /// installed, or the clause a `learn_where`/`learn_body` patch re-attached.
  /// Matched by cell, never by label text.
  [[nodiscard]] bool patchConcerns(CellRef patch, CellRef cell) const;
  /// The live clause a `learn_where`/`learn_body` @p patch targets — through
  /// its `d.patch-over` patch or its `d.patch-target` cell — or nullopt when
  /// that clause left its rank or was unlearned.
  [[nodiscard]] std::optional<CellRef> patchTargetClause(CellRef patch) const;
  /// The patch record's `d.vars`/`+d.values` field texts, and the
  /// `+d.patch-head` chain's recorded head names in order.
  [[nodiscard]] std::optional<std::string>
  patchField(CellRef patch, std::string_view key, bool descriptor) const;
  /// A scalar field of the patch cell's own `d.vars` (ordinal, priority),
  /// read as the value it is.
  [[nodiscard]] std::optional<std::int64_t>
  patchInt(CellRef patch, std::string_view key) const;
  /// The verb @p patch left by, from which verb dim it links along.
  [[nodiscard]] std::optional<PatchVerb> patchVerb(CellRef patch) const;
  /// The module @p patch's symbol target lives on.
  [[nodiscard]] std::optional<CellRef> patchModule(CellRef patch) const;
  /// The registered heads @p patch installed, in chain order (a `+d.ref` per
  /// record); cells, so a rename or a same-labelled image head cannot fool a
  /// reader.
  [[nodiscard]] std::vector<CellRef> patchHeads(CellRef patch) const;
  /// Mark @p label, a `+d.name` cell the machine minted, as apparatus: lookups
  /// by user label skip it, which is what keeps a user spelling from
  /// colliding with `patch:<n>`/`reify:…` without reserving a prefix.
  void markApparatus(CellRef label) const;
  /// Whether @p cell's `+d.name` label is the machine's own.
  [[nodiscard]] bool apparatusLabelled(CellRef cell) const;

  /// Whether @p patch carries a `d.patch-fault` or `d.patch-unlearn`
  /// tombstone: genesis does not replay it.
  [[nodiscard]] bool patchRetired(CellRef patch) const;

  /// `test_of(clause)` / `body_of(clause)`: wrap the clause's `+d.grab` /
  /// `+d.spin` graph in a session-side head (`+d.entry → the wrapped root
  /// op`), memoized clause-side per §6.1: the `clause +d.code → +d.step`
  /// record chain `{+d.values → wrapper, +d.name → kind label, +d.grab →
  /// scalar key cell}`, keyed by the attach cell's `+d.name` text. A
  /// label-less attach never memo-hits and gets no record.
  [[nodiscard]] std::optional<CellRef> testOf(CellRef clause);
  [[nodiscard]] std::optional<CellRef> bodyOf(CellRef clause);

  /// `plan_named(label)`: the clause whose `+d.name` label equals @p label
  /// verbatim — declared labels are the qualified spelling, opaque text.
  /// @p module narrows the walk to one module's symbols; absent walks every
  /// module. Clauses carrying a machine-minted label (`d.apparatus`) are
  /// skipped, so a user label spelled like `patch:3` finds the user's clause.
  [[nodiscard]] std::optional<CellRef>
  planNamed(std::string_view label,
            std::optional<CellRef> module = std::nullopt) const;

  /// `code_named(label)`: the agent's `+d.code` rank first (the
  /// `learn`-registered heads), then on a miss the program-image label
  /// walk — a bounded outbound walk over the program's structural dim
  /// vocabulary for a `+d.entry`-bearing head whose `+d.name` text is
  /// @p label verbatim. No first-`:` split: head labels only.
  [[nodiscard]] std::optional<CellRef> codeNamed(std::string_view label) const;
  /// @p head on the agent's `+d.code` rank?
  [[nodiscard]] bool codeRegistered(CellRef head) const;

  /// `label_of(cell)`: the cell's `+d.name` label text, or absent.
  [[nodiscard]] std::optional<std::string> labelOf(CellRef cell) const;

  // -- Reads ---------------------------------------------------------------

  /// `validate(c)`: the §7.2 bounded well-formedness walk — op `int64`s
  /// decode in `[0, ceiling]` off the bound ceiling cell, wing arities
  /// match the bound table, control-op targets resolve to ops, `+d.spin`
  /// tails in `run`-reachable graphs are
  /// `Return`, and a `pure`-flagged graph holds no bound-impure op.
  /// Tag-cells on `d.validate` carry the pass serial off the agent
  /// cell's `d.vars` counter.
  [[nodiscard]] MetaValidateReport
  validate(CellRef graphRoot, MetaValidateOptions options = {}) const;

  /// `weight_of(cell)`: a junction reads its own `+d.weight` scalar; a
  /// `+d.name`-bearing non-junction reads the agent's `d.vars` record
  /// keyed by the label verbatim; everything else disengages.
  [[nodiscard]] std::optional<double> weightOf(CellRef cell) const;

  /// `value_of(cell)`: the cell's rendered content — the `Code<Cell>`
  /// companion read.
  [[nodiscard]] std::optional<CellValue> valueOf(CellRef cell) const;

  /// `next_rand(seed)`: the §8.6 modulus LCG over the seed cell's `Int`
  /// content — 32-bit halves reassembled, no step exceeding `Int64`
  /// (the C++ form of the prelude's `DivMod`/`Mod` routine). A
  /// non-`Int` seed cell draws the mix of 0.
  [[nodiscard]] std::int64_t nextRand(CellRef seed) const;

  // -- run / reify ---------------------------------------------------------

  /// The head-vs-op discriminator (§6.1 :1141-1144): a clause's attach
  /// cell resolves to its graph root directly when it decodes as an op
  /// (`int64` in `[0, Linked]` against the bound ceiling), and by
  /// following `+d.entry` exactly once when it is a head. Everything else
  /// — a bare data cell — is absent.
  [[nodiscard]] std::optional<CellRef> graphRoot(CellRef attach) const;

  /// `run(c, args)`'s engine half: operand is the *head* (the `Code`
  /// value's referent — the caller's slot stays head-valued per §6.2).
  /// Refused when the
  /// operand carries no `+d.entry`/`+d.values` descriptor (the
  /// headless-`run` arm — a `def` symbol's `+d.values` names an entry op,
  /// never a head), on descriptor arity mismatch, or when the descriptor
  /// lacks the `result`/`produced` records. Spills `result`/`produced`,
  /// pushes the `#Call` frame (the `vortex_vm.cpp:854-893` shape: frame
  /// is a reference cell naming the successor op, pushed on the cursor's
  /// `+d.stack`), binds each argument by parameter name on the frame's
  /// `d.vars`/`d.values`, jumps to `+d.entry`, then restores the spill and
  /// reports `produced`. `cursor` absent spawns a fresh cursor — the
  /// kernel-simulable shape.
  [[nodiscard]] MetaRunOutcome
  runFragment(CellRef head, const std::vector<CellValue> &args,
              std::optional<CellRef> cursor = std::nullopt,
              std::size_t maxCycles         = 100'000);

  // -- The belief store (actor-executor §3.1/§3.8)
  // ------------------------------
  //
  // Facts are clause cells on a `d.belief` predicate bank — the same
  // shape the event/goal clause banks use: `agent +d.belief → predicate
  // cell +d.clause → fact`, the fact's head term on `+d.grab`, provenance
  // on `+d.source` (a {peer, turn} record), an optional `+d.evidence`
  // edge to the journaled percept. These are the §3.8 host-routine
  // verbs: the statement-position `believes`/`believe`/`forget`/`revise`
  // call them by name; the fragment-position inlined clause-walk is the
  // compiler's lowering, not duplicated here.

  /// The predicate cell on the agent's `+d.belief` rank whose content is
  /// @p predicate, minted on miss when @p mint.
  [[nodiscard]] std::optional<CellRef> beliefBank(std::string_view predicate,
                                                  bool mint = false);
  /// The fact clauses on @p predicate's bank — the bank's `+d.clause` rank.
  [[nodiscard]] std::vector<CellRef>
  beliefsOf(std::string_view predicate) const;
  /// `believes`: a fact on the bank whose `+d.grab` term equals @p term.
  /// V1 matching is structural term equality (content + `+d.step`
  /// children, recursively); unification of variable-bearing patterns is
  /// the fragment-lowering path's job (§3.8's inlined clause walk).
  [[nodiscard]] bool believes(std::string_view predicate, CellRef term) const;
  /// Whether @p a and @p b unify, by Vlog::unify under a choice point that
  /// is always released: nothing stays bound. Symmetric, so either side may
  /// be an open pattern (Vlog::markOpen) naming a subset of the other's
  /// fields. Replaces the structural equality, existence check and
  /// capturing walk vagent used to carry.
  [[nodiscard]] bool termMatches(CellRef a, CellRef b) const;
  /// Named variables' captured values, in first-appearance order.
  using Captures   = std::vector<std::pair<std::string, CellValue>>;
  using CaptureEnv = std::map<std::string, CellValue, std::less<>>;
  /// The capturing form: what each named variable of @p pattern became, read
  /// off its dereference, or nullopt when the terms do not unify. A
  /// wildcard captures nothing; a field the fact lacks is a failed match,
  /// never a capture.
  [[nodiscard]] std::optional<Captures> match(CellRef pattern,
                                              CellRef fact) const;
  /// match() merged into @p env: a name already there is a constraint (a
  /// plan param or an earlier conjunct's capture) and must agree.
  [[nodiscard]] bool matchInto(CellRef pattern, CellRef fact,
                               CaptureEnv &env) const;
  /// A fact/payload cell's bound value: its typed bits, a reference for a
  /// compound term (the cell itself, so nothing the pattern matched is
  /// lost), else its text. No text is coerced to a number or boolean.
  [[nodiscard]] CellValue factValue(CellRef cell) const;
  /// `believe`: append the fact clause — `+d.grab → term`, `+d.source →`
  /// a `{peer, turn}` record, `+d.evidence →` the journaled percept when
  /// supplied. Clause-bank bounds (`vagent.max_clauses_per_predicate`)
  /// are the caller's to enforce — the verb has no settings channel.
  [[nodiscard]] std::expected<CellRef, std::string>
  believe(std::string_view predicate, CellRef term, CellRef peer,
          std::int64_t turn, std::optional<CellRef> evidence = std::nullopt);
  /// `forget`: retire every live fact clause whose `+d.grab` term matches
  /// @p term; the retired count comes back. Retiring moves a clause off the
  /// live `+d.clause` rank onto the bank's `+d.belief-history` rank (O2): it
  /// is never unlinked into nothing, and no live-path reader sees it again.
  /// @p turn, when the caller has one, is written on the clause as
  /// `+d.retracted`.
  [[nodiscard]] std::size_t
  forget(std::string_view predicate, CellRef term,
         std::optional<std::int64_t> turn = std::nullopt);
  /// `revise`: retire the old term, believe the new — same clause contract,
  /// one call. The new clause names the clause it replaced on `+d.supersedes`
  /// (the first one retired, when @p oldTerm matched several).
  [[nodiscard]] std::expected<CellRef, std::string>
  revise(std::string_view predicate, CellRef oldTerm, CellRef newTerm,
         CellRef peer, std::int64_t turn,
         std::optional<CellRef> evidence = std::nullopt);
  /// The host verb's one-term `revise`: the bank becomes exactly @p newTerm.
  /// Every live clause is retired (each fires its `on -p`), then the term is
  /// believed and names the most recently retired clause on `+d.supersedes`.
  [[nodiscard]] std::expected<CellRef, std::string>
  reviseBank(std::string_view predicate, CellRef newTerm, CellRef peer,
             std::int64_t turn);
  /// What `believe` and `revise` do in an agent (§6.1): @p peer holds @p term
  /// from now on. What it held before with the same first @p keys arguments
  /// goes; so does all it held, if there are no keys and it @p revises. An
  /// event is raised only for a fact that nobody held before or that nobody
  /// holds any more. Returns the clause of @p term.
  [[nodiscard]] std::expected<CellRef, std::string>
  assertFact(std::string_view predicate, CellRef term, CellRef peer,
             std::int64_t turn, std::size_t keys, bool revises);
  /// What `forget` does in an agent: @p peer no longer holds what matches
  /// @p term. A fact that another still holds stays, and raises nothing.
  std::size_t retractFact(std::string_view predicate, CellRef term,
                          CellRef peer, std::int64_t turn);
  /// The retired clauses on @p predicate's bank, most recently retired first.
  /// Nothing but this reads them; scans, `believes`, `await`, `holds` and the
  /// triggers walk the live rank alone.
  [[nodiscard]] std::vector<CellRef>
  beliefHistoryOf(std::string_view predicate) const;
  /// The clause @p clause replaced, when it was written by a revise.
  [[nodiscard]] std::optional<CellRef> supersededBy(CellRef clause) const;
  /// The turn @p clause was retired on, when the retiring caller had one.
  [[nodiscard]] std::optional<std::int64_t> retractedAt(CellRef clause) const;
  /// §belief-trigger staging: walk the agent's and mounted behaviors'
  /// "beliefHandlers" tables for clauses keyed `sign`+`predicate`,
  /// unify each clause's `pattern` against the fact's head, and queue
  /// a +d.pending record per match — bindings marshaled as ordered
  /// +d.step children in the variable names' first-appearance order. The
  /// handler runs under the settle's own drain, never inside the
  /// asserting step.
  void stageBeliefTriggers(std::string_view predicate, std::string_view sign,
                           CellRef factClause);

  // -- §6.3-amended selection (actor-executor §3.4)
  // -----------------------------
  //
  // Virtual weight-order: the weight ledger rides the agent's keyed
  // `d.vars` records, so ordering is a snapshot taken once per
  // selection — O(V + C) over the rank — never an eager order rank.
  // Candidates sort by (weight descending, `+d.clause` rank position
  // ascending); the first not in @p tried whose `+d.grab` head produces
  // a truthy cell is selected. `where` evaluation runs each guard
  // through `runFragment` under @p whereFuel cycles — a refusal counts
  // as a failed guard and skips the clause, never faults selection.
  //
  // `tried` is the caller's — an intention's tried-set in M4; the
  // empty default means nothing tried. `args` binds the host call's
  // values into each candidate's where-guard positionally (clause
  // params are the plan's own bindings — names can differ from the
  // goal's declared parameters, so position is the contract).
  //
  // The result pairs the clause with its runtime owner — the mounted
  // behavior instance whose table contributed it, empty for the
  // agent's own. Two mounts of one behavior share a clause cell, so
  // the owner travels with the candidate, not in a clause-keyed map.
  //
  // Clauses on the host's own `+d.clause` rank are owner-filtered the
  // way `dispatchEvent` filters `on` clauses: each clause's `+d.holder`
  // mark (falling back to the host symbol's first-writer mark, then
  // legacy broadcast when neither exists) must name the bound agent or
  // its agent *type* — the directory/`+d.name` walk that lets a spawned
  // incarnation select its declaration's clauses. Behavior-table
  // candidates skip the filter: the instance walk is already scoped to
  // the bound agent's own mounts, and the clause's `+d.holder` names
  // the behavior's declarer, not the mounting agent.
  [[nodiscard]] std::expected<
      std::optional<std::pair<CellRef, std::optional<CellRef>>>, std::string>
  selectClause(CellRef host, const std::unordered_set<CellRef> &tried = {},
               std::size_t whereFuel              = 256,
               const std::vector<CellValue> &args = {});

  // -- §3.5 intentions — data, not cursors
  // --------------------------------------
  //
  // An intention is a record cell on the agent's `+d.intention` rank —
  // the spec'd closed schema {id,kind,goal,plan,tried,step,waiting,
  // ready,blocked_until,faulted,frame,delegator} as `d.vars` fields —
  // plus `bodyName`, the registered-head name §3.5's resume identity
  // checks against `plan`'s `+d.spin` target on every resume.
  //
  // `adoptGoal` selects (§3.4's order, empty tried-set — a fresh
  // adoption retries everything) and mints the record: `ready=1`,
  // `step=0`, the `bodyName` snapshot taken at adoption. `std::nullopt`
  // when no clause holds; the caller bounds concurrent intentions
  // (`vagent.max_intentions`) since the verb sees no settings. `args`
  // are the goal call's bound values — recorded on the intention's
  // `args` chain in order and bound positionally when any of the
  // clause's heads (guard, condition tests, spine fragments) run.
  /// `argRefs`, when given, aligns with `args`: a ref arg's source
  /// cell so the chain stores a reference — a structured term arg's
  /// Int64 dead-reads verbatim across a fold otherwise. Empty means no arg is a
  /// reference.
  [[nodiscard]] std::expected<CellRef, std::string>
  adoptGoal(CellRef goal, std::int64_t turn, std::size_t whereFuel = 256,
            const std::vector<CellValue> &args = {},
            std::span<const CellRef> argRefs   = {});
  /// Gives @p intention the next plan of its goal, from the start: the first
  /// that it has not tried and whose `where` holds for @p args. The plan it has
  /// now counts as tried. False if there is none, which leaves it as it was.
  [[nodiscard]] std::expected<bool, std::string>
  tryNextPlan(CellRef intention, std::size_t whereFuel,
              const std::vector<CellValue> &args);
  /// The intention record's integer field — `step`, `ready`, `faulted`,
  /// `waiting`, `blocked_until`, `id` — absent field is `std::nullopt`.
  [[nodiscard]] std::optional<std::int64_t>
  intentionField(CellRef intention, std::string_view field) const;

  /// A reference field (owner, goal, plan) read as the cell it names; nullopt
  /// when the intention carries none, which is how an absent owner reads.
  [[nodiscard]] std::optional<CellRef>
  intentionRef(CellRef intention, std::string_view field) const;
  /// Mint-and-repoint the integer field — the serial idiom, never an
  /// in-place scalar write.
  void setIntentionField(CellRef intention, std::string_view field,
                         std::int64_t value);
  /// The ref-valued twin: the field names a live cell — a delegating
  /// intention, a remote member — so it mints through `refCell`, a reference
  /// that promote relocates by what it names across a fold.
  void setIntentionRef(CellRef intention, std::string_view field,
                       std::optional<CellRef> referent);

  /// `reify(c)`'s recipe replay (§6.1): walks the head's `+d.recipe`
  /// chain — `(from, dim, dir, to)` tuples anchored on the `+d.name`-
  /// bearing `dim` member, literal-content members, `+d.refFor` ref-
  /// capture records (internal referents rebound through the old→new
  /// map, external verbatim, `+d.name`-keyed dims re-resolved through
  /// `ensureDimension`'s name arm) — rebuilding every copied cell
  /// `New`/`Link`/`Value` (`Clone` is never used — §11's refusal covers
  /// it as a graph primitive, and the `cap$N` re-clone append is `New` +
  /// `Link` onto the binding's `d.clone` tail). Regenerates the copy's
  /// `+d.refs` (name-records re-link to fresh verbatim name cells;
  /// a nameless record is refused) and a self-describing `+d.recipe` whose
  /// members are reference cells to the mapped cells (a direction and a
  /// dimension anchor stay numbers), and mints the copy's
  /// `reify:<src>:<serial>` label off the agent cell's `d.vars` counter.
  ///
  /// Refused on: operand not a `+d.entry` head; a recipe field naming a
  /// dim the arena cannot resolve (and `ensureDimension`'s name arm is
  /// *resolve-only under live marks* — a would-be mint with marks
  /// outstanding is this refusal, the `arenaDims_` desync §6.5 rules
  /// out); a recipe member outside the stated taxonomy.
  [[nodiscard]] std::expected<CellRef, std::string> reify(CellRef head);

  /// The durable serial off the agent cell's `d.vars` counter —
  /// `kMetaSerialKey`'s record, minted at 0 on first draw, post-increment
  /// per call. The one counter `reify:<src>:<serial>`, `patch:<n>` and
  /// `validate`'s pass serial share.
  [[nodiscard]] std::expected<std::int64_t, std::string> nextSerial() const;

  /// The head's declared result type spelling off its `+d.values`
  /// descriptor — `std::nullopt` when the head carries no descriptor.
  /// The executor reads it to classify a produced Int64 as a cell
  /// position versus a plain scalar at the durable-store boundary —
  /// `CellValue` alone cannot say which side the bits sit on.
  [[nodiscard]] std::optional<std::string> resultTypeOf(CellRef head) const;

  /// Whether the head's declared result type carries cell refs — the
  /// Int64-position vs Int64-literal disambiguation `member:call`'s
  /// `refTypedResult` and the staged driver's product transport share.
  /// Plain scalars (`Int`/`Float`/`Str`/`Bool`/`()`/`Duration`/`Time`)
  /// and untyped results (`<any>`/absent descriptor) never mint a
  /// referent cell, so their Int64 is always a literal. `Opt<X>`
  /// inherits X's answer — the wrapper adds no referent of its own;
  /// whether a `none` payload rides position 0 or the `noneCell`
  /// sentinel is the producer's encoding, not this classification's.
  [[nodiscard]] bool resultIsRefTyped(CellRef head) const;

  // -- Mutation surface (§6.1's phase-4 half) ------------------------------

  /// Unit-returning mutation arms name their refusal class in the
  /// error string, never a thrown `Diagnostic`.
  using MetaMutation = std::expected<void, std::string>;

  /// `graft_plan(goal, name, test, body)`: append a `+d.name`-labelled
  /// clause at the goal symbol's `+d.clause` rank tail — `+d.grab` the
  /// test head, `+d.spin` the body head. The test must be pure and its
  /// descriptor signature must match the goal's canonical clause
  /// formals; the body must be `Code<()>`-shaped. Session-only: no
  /// `d.patch` record, no `d.code` registration.
  [[nodiscard]] std::expected<CellRef, std::string>
  graftPlan(const SymbolTarget &goal, std::string_view name, CellRef test,
            CellRef body);

  /// `graft_handler(event, name, guard, body, priority)`: the event arm
  /// of `graft_plan` — appends additive (no alias dedupe) and carries
  /// `priority` as a `d.vars` record on the minted clause.
  [[nodiscard]] std::expected<CellRef, std::string>
  graftHandler(const SymbolTarget &event, std::string_view name, CellRef guard,
               CellRef body, std::int64_t priority);

  /// `graft_where(clause, test)`: one trailed re-point of the clause's
  /// `+d.grab` at the test head. The old graph stays allocated but
  /// detached. The test is pure-required.
  [[nodiscard]] MetaMutation graftWhere(CellRef clause, CellRef test);

  /// `graft_body(clause, body)`: one trailed re-point of `+d.spin` at
  /// the `Code<()>`-shaped body head.
  [[nodiscard]] MetaMutation graftBody(CellRef clause, CellRef body);

  /// `graft_method(owner, name, code)`: unlink any existing
  /// `owner.name` symbol on the resolved module's `d.symbols` (redefinition
  /// is replacement — symbol lookup is first-match-wins), then mint a
  /// symbol cell whose content is the dotted `Agent.member` spelling and
  /// whose `+d.values` names the head.
  [[nodiscard]] std::expected<CellRef, std::string>
  graftMethod(const SymbolTarget &owner, std::string_view name, CellRef code);

  /// `prune(clause)`: unlink a clause off its `d.clause` rank with
  /// predecessor→successor repair; the clause and its attach graphs
  /// stay allocated but unranked.
  [[nodiscard]] MetaMutation prune(CellRef clause);

  /// `learn_plan(goal, alias, test, body)`: the durable twin —
  /// re-verify lineage and `closed`, reify a registered head per
  /// argument (reused when the argument is already `d.code`-registered)
  /// plus a fresh installed copy, dedupe the alias verbatim against the
  /// goal's own clause labels, install under a minted `patch:<n>`
  /// label, and append a `d.patch` record carrying the alias.
  [[nodiscard]] std::expected<CellRef, std::string>
  learnPlan(const SymbolTarget &goal, std::string_view alias, CellRef test,
            CellRef body);

  /// `learn_handler(event, alias, guard, body, priority)`: additive
  /// like `graft_handler`; the record carries `priority` beside the
  /// alias.
  [[nodiscard]] std::expected<CellRef, std::string>
  learnHandler(const SymbolTarget &event, std::string_view alias, CellRef guard,
               CellRef body, std::int64_t priority);

  /// `learn_where(clause, test)`: reify a registered plus an installed
  /// test copy, re-point `+d.grab` at the copy, and record the install
  /// — the patch's `+d.patch-head` chain names the registered head and
  /// any prior learned head the same clause carried. A clause with no
  /// `+d.name` is refused (the durable record needs a resolvable key).
  [[nodiscard]] MetaMutation learnWhere(CellRef clause, CellRef test);

  /// `learn_body(clause, body)`: the `+d.spin` twin of `learn_where`.
  [[nodiscard]] MetaMutation learnBody(CellRef clause, CellRef body);

  /// `learn_method(owner, name, code)`: `graft_method`'s durable twin —
  /// `name` is the functional lookup name verbatim (never minted), the
  /// record's `target` is the dotted `Agent.member` symbol name and its module
  /// is a `d.target-module` reference, never a joined `module:` spelling.
  [[nodiscard]] std::expected<CellRef, std::string>
  learnMethod(const SymbolTarget &owner, std::string_view name, CellRef code);

  /// `unlearn(clause_or_symbol)`: undo the latest `d.patch` whose
  /// recorded target is the argument's name — a `+d.name`-bearing cell
  /// reads as a clause key, a `d.symbols` symbol composes `module:content`
  /// off its rank head. Refuses a `d.patch` record argument by its
  /// `-d.patch` backlink. Clause arms unlink the learned clause or
  /// symbol; replace arms re-point through a reified prior head (a
  /// program-original attachment simply detaches — genesis restores
  /// it), then the patch drops and the `d.code` registration it solely
  /// named follows. A dead patch drops with a fault record.
  [[nodiscard]] MetaMutation unlearn(CellRef clauseOrSymbol);

  /// `set_weight(cell, w)`: a `+d.weight`-bearing cell takes a fresh
  /// scalar on that edge; a `+d.name`-bearing cell finds-or-mints the
  /// agent's `d.vars` record keyed by the label and re-points its value
  /// slot — the mint-and-repoint discipline, never an in-place write.
  /// A name-less, weight-less target is refused.
  [[nodiscard]] MetaMutation setWeight(CellRef cell, double weight);

  /// `sprout_synapse(from, to, w)`: mint a junction on the agent's
  /// `+d.synapse` rank carrying `from`/`to` qualified-name strings and
  /// its own `+d.weight` scalar.
  [[nodiscard]] std::expected<CellRef, std::string>
  sproutSynapse(std::string_view from, std::string_view to, double weight);

  /// `learn_*`'s closedness re-verification (§6.6): walks the head's
  /// `+d.refs`/`+d.recipe` frontier — name-records resolve by label,
  /// ref-records must name internal recipe positions or state-side
  /// cells, cap$N bindings must be state-side. Run-role records
  /// classify fail-until-resume (admitted, rides to genesis) versus
  /// fail-forever (refused — a guaranteed-dead patch).
  [[nodiscard]] MetaClosedReport verifyClosed(CellRef head) const;

  // -- Stage 2 & Stage 4 Metacircular Registration & Synthesis ---------------

  /// Whether @p head is committed on `agentCell +d.kind-registered`.
  [[nodiscard]] bool kindRegistered(CellRef head) const;

  /// `registration(h)`: `"absent"` | `"pending"` | `"committed"`.
  [[nodiscard]] std::string_view registration(CellRef head) const;

  /// `dim_named(name)`: resolve a filed dimension by name without minting.
  [[nodiscard]] std::optional<CellRef> dimNamed(std::string_view name) const;

  /// `as_body(c)`: narrow a `Code<T>` head to `Code<()>` after verifying its
  /// descriptor declares `arity == 0` and `result == "()"`.
  [[nodiscard]] std::optional<CellRef> asBody(CellRef head) const;

  /// `var_of(owner, key)`: read `owner`'s `+d.vars` value cell for `key`.
  [[nodiscard]] std::optional<CellRef> varOf(CellRef owner,
                                             std::string_view key) const;

  /// Collect and verify the op cells covered by @p head's `+d.recipe` and
  /// `+d.refs` against its `+d.entry` control-flow reachability.
  [[nodiscard]] std::expected<std::vector<CellRef>, std::string>
  collectCoveredOps(CellRef head) const;

  /// `register(h)`: atomic verification (`headShape` + `validate` +
  /// `verifyClosed` + recipe coverage) and registration. Queues onto
  /// `agentCell +d.pending-reg` when marks or scoped frames are live;
  /// commits immediately to `d.kind-registered`, `d.code`, and `opcodeMap_`
  /// when quiescent. @p compiled says that the compiler made the code
  /// (MetaValidateOptions::compiled).
  [[nodiscard]] std::expected<CellRef, std::string>
  registerCode(CellRef head, bool compiled = false);

  /// Hands @p head, which registerCode() took, to a module: off this agent's
  /// ranks of registered heads, so that it is linked to nothing but its own
  /// cells, and without the recipe that only `reify` reads. Its instructions
  /// keep their kinds, so it still runs.
  void giveToModule(CellRef head);

  /// `register_all(hs)`: mutually-recursive atomic batch registration.
  [[nodiscard]] std::expected<std::vector<CellRef>, std::string>
  registerAll(std::span<const CellRef> heads);

  /// Two-pass post-commit drain of `agentCell +d.pending-reg` at `marks == 0`.
  [[nodiscard]] std::size_t drainPendingRegisters();

  /// Stage 4 2-degree-safe batched value/link join verb (`join_batch`).
  [[nodiscard]] bool joinBatch(CellRef batch);

  /// Stage 4 R2 fragment apparatus builder (`build_fragment`).
  [[nodiscard]] std::optional<CellRef> buildFragmentFromSpec(CellRef spec);

  /// What a fragment is built from.
  struct FragmentParts {
    struct Param {
      std::string name;
      std::string type;
    };
    /// A cell of the body that its recipe covers, by name where another run
    /// must find it again.
    struct Ref {
      CellRef cell;
      std::optional<std::string> name;
      std::optional<std::string> role;
    };
    std::string label;
    /// The head to build, for a caller other code refers to already.
    std::optional<CellRef> head;
    CellRef entry;
    CellRef result;
    CellRef produced;
    std::string resultType = "()";
    bool pure{false};
    bool closed{true};
    std::vector<Param> params;
    std::vector<Ref> refs;
    /// What a run of the body inside a run of it must leave as it was.
    std::vector<CellRef> locals;
  };
  /// The head of the fragment @p parts, whose cells are all in the arena.
  [[nodiscard]] CellRef buildFragment(const FragmentParts &parts);

  /// 2-degree AST & metadata navigation and annotation.
  [[nodiscard]] std::optional<CellRef> grabOf(CellRef cell) const;
  [[nodiscard]] std::optional<CellRef> stepOf(CellRef cell) const;
  [[nodiscard]] std::optional<CellRef> valuesOf(CellRef cell) const;
  bool setValues(CellRef cell, CellRef val);
  bool setVar(CellRef owner, std::string_view key, CellRef val);

  /// Generic dim-structure I/O — the verbs a `.vagent` pass needs to
  /// author/read cell graphs the dedicated grab/step/values accessors do
  /// not name (the R1 AST schema's `+d.name` text, its `+d.vars` records,
  /// and rank appends). `dim` is a dimension name resolved through
  /// dimNamed (`"d.name"`, `"d.grab"`, `"d.vars"`, …); an unknown name
  /// refuses. `linksOf` walks the dim's rank ring and excludes @p cell
  /// itself — the vars-record enumeration shape.
  [[nodiscard]] std::optional<CellRef> linkOf(CellRef cell,
                                              std::string_view dim) const;
  [[nodiscard]] std::vector<CellRef> linksOf(CellRef cell,
                                             std::string_view dim) const;
  /// `linkOr` is `linkOf`'s guard-free sibling for spine-bodied defs:
  /// member:call'd def guards evaluate through scalar `runFragment`s
  /// that cannot carry an `Opt<Cell>` payload, so `link_of`'s optional
  /// result deadlocks any `if`/`??`/`!` that consumes it there. This
  /// returns the Posward target or @p fallback — a plain `Cell` the
  /// spine can branch on via `zz.text_of`/equality without unwrapping.
  [[nodiscard]] CellRef linkOr(CellRef cell, std::string_view dim,
                               CellRef fallback) const;
  bool setLink(CellRef cell, std::string_view dim, CellRef val);
  bool appendLink(CellRef cell, std::string_view dim, CellRef val);

  /// Opcode-graph authoring — the primitives an in-language emitter
  /// needs that plain dim links can't express: `mintOp*` registers a
  /// fresh opcode cell in this VM's opcodeMap_ (the only channel that
  /// names kinds above the content-decodable ceiling, e.g. the scan
  /// ops), and `bindOp*` wire operands through the core's OpHandle slot
  /// protocol (`+d.grab`/`+d.step` rank of relocation-marked slots).
  /// `bindOp*` refuse cells the arena doesn't contain; spin links stay
  /// ordinary `setLink(…, "d.spin", …)` edges.
  [[nodiscard]] std::optional<CellRef> mintOpKind(std::int64_t kind,
                                                  std::string_view label = {});
  [[nodiscard]] std::optional<CellRef> mintOpNamed(std::string_view name,
                                                   std::string_view label = {});
  bool bindOpInput(CellRef op, CellRef operand);
  bool bindOpOutput(CellRef op, CellRef target);

  /// Append @p head on the agent's `d.code` rank; refuses a second
  ///  head carrying an existing `d.name` label.
  [[nodiscard]] MetaMutation registerHead(CellRef head) const;

  /// Stamp a dynamically minted clause's `+d.holder` owner to the bound
  /// agent — the same scalar-int64 channel Lowerer::mintClause writes, so
  /// dispatchEvent's per-clause owner filter isolates learned/grafted
  /// clauses to their learner exactly like declared `on` clauses. Public
  /// so genesis replay — which re-mints learn_plan/learn_handler clauses
  /// directly rather than through those verbs — stamps the same owner.
  /// A no-op when no agent cell is bound (pure-meta contexts).
  void stampClauseOwner(CellRef clause) const;

private:
  /// A descriptor's declared signature: ordered `(name, type)` pairs
  /// off the `+d.grab → +d.step` parameter chain, the `result` record's
  /// `+d.name` type spelling, and the `pure` flag.
  struct MetaSignature {
    bool descriptor{false};
    std::vector<std::pair<std::string, std::string>> params;
    std::string resultType;
    bool pure{false};
  };
  /// The two reified copies a `learn_*` installs: `registered` lives on
  /// the agent's `d.code`, `installed` is the session-attached twin.
  struct MetaLearnCopies {
    CellRef registered{};
    CellRef installed{};
  };

  /// Read @p head's descriptor signature; `descriptor` false when the
  /// head carries no `+d.values` descriptor (a reflect wrapper).
  [[nodiscard]] MetaSignature signatureOf(CellRef head) const;
  /// The module cell @p target names, or the agent's own module when it
  /// names none.
  [[nodiscard]] std::expected<CellRef, std::string>
  moduleOf(const SymbolTarget &target) const;
  /// Resolve a `goal`/`event` target to its clause-rank host: the symbol
  /// named on the target's module's `d.symbols`.
  [[nodiscard]] std::expected<CellRef, std::string>
  clauseHost(const SymbolTarget &target) const;
  /// The shared fragment-head shape gate: the operand must be an arena
  /// cell, must carry `+d.entry` (a head, never an op-cell attach — op
  /// wings are single-occupancy), and `pureRequired` arms need the
  /// descriptor's `pure` flag.
  [[nodiscard]] MetaMutation headShape(CellRef head, bool pureRequired,
                                       std::string_view role) const;
  /// `graft_*`'s head gate: `headShape` plus M14's consumption test and
  /// `validate` — the run-reachability arm belongs here, not in
  /// `learnGate`, because a grafted head runs in-session while a
  /// learned one's unresolved `run` records are §6.6's
  /// fail-until-resume class.
  [[nodiscard]] MetaMutation graftable(CellRef head, bool pureRequired,
                                       std::string_view role) const;
  /// `learn_*`'s head gate: `headShape`, the M14 consumption test
  /// (`learn` of an installed head refuses exactly like a second
  /// `graft_*`), and `learnable` — lineage plus closedness
  /// re-verified at accept (§6.6). Deliberately no `validate`: a
  /// `run`-role name-record unresolved in-session is deferred work
  /// the durable arm admits, never the structural invalidity
  /// `validate` judges.
  [[nodiscard]] MetaMutation learnGate(CellRef head, bool pureRequired,
                                       std::string_view role) const;
  /// The goal/event's canonical clause formals: the first clause whose
  /// `+d.grab` attach carries a descriptor — a plan's clauses share one
  /// formal list. `descriptor` false when nothing comparable exists.
  [[nodiscard]] MetaSignature clauseFormals(CellRef host) const;
  /// A replace-arm signature check: the candidate's declared params
  /// and result must match the clause's current attach on @p dim when
  /// that attach carries a descriptor (the clause's standard formals);
  /// a descriptor-less attach leaves the check unverifiable and the
  /// candidate's own declaration stands.
  [[nodiscard]] MetaMutation matchAttach(CellRef clause, DimRef dim,
                                         CellRef head,
                                         std::string_view role) const;
  /// Whether @p head is already installed — M14's occupancy test
  /// verbatim: any of the `-d.grab`/`-d.spin`/`-d.values` install-dim
  /// backlinks is occupied. The `+d.values` arm is the `graft_method`
  /// symbol convention (and a `test_of` memo record's `+d.values →
  /// wrapper` edge marks the wrapper installed — correct, since a
  /// reflect wrapper is already wired in). A `code"…"` literal's head
  /// keeps no backlink: emission anchors it through an int64 ref-box,
  /// never a direct `+d.values` edge, so a fresh literal stays
  /// graftable. Replacement (`learn_method`'s unlink-first) does not
  /// free the consumed head: the dead symbol's stale `+d.values` edge
  /// keeps the backlink occupied, which is exactly "install is
  /// occupancy, not destruction".
  [[nodiscard]] bool installed(CellRef head) const;
  /// The install candidate: reify first when @p head is `d.code`-
  /// registered (a registered head is never mutated in place).
  [[nodiscard]] std::expected<CellRef, std::string> installable(CellRef head);
  /// `learn_*`'s two reifications — the `d.code`-registered argument
  /// reuse carve-out installs a single fresh copy.
  [[nodiscard]] std::expected<MetaLearnCopies, std::string>
  learnCopies(CellRef head);
  /// The durable-verb preconditions: program lineage, then per-head
  /// `closed` re-verification.
  [[nodiscard]] MetaMutation learnable(CellRef head) const;
  /// `true` while a bound lineage record names an image-bound `program()`.
  [[nodiscard]] bool hasProgramLineage() const;
  /// An image-side ref — inside `imageExtent` (dense id for ephemeral
  /// refs, the persistent spool position otherwise).
  [[nodiscard]] bool imageRef(CellRef cell) const;
  /// The program-side cells: `imageRef` plus everything `program()`
  /// reaches outbound over the structural-dimension vocabulary.
  [[nodiscard]] std::set<CellRef> programCells() const;
  /// Unlink @p cell off a same-dim rank with predecessor→successor
  /// repair (the `prune`/`unlearn` unlink idiom).
  void unlinkRank(CellRef cell, DimRef dim) const;
  /// The declaration table's rank dimension: the bound one, else found or
  /// minted (a bind set built by hand names none).
  [[nodiscard]] DimRef declDim() const;
  [[nodiscard]] bool sameValue(const CellValue &a, const CellValue &b) const;
  /// Retire @p clause off @p bank's live rank onto its history rank, firing
  /// `on -p` first if it @p raises.
  void retireClause(std::string_view predicate, CellRef bank, CellRef clause,
                    std::optional<std::int64_t> turn, bool raises = true);
  /// believe(), which fires `on +p` only if it @p raises.
  [[nodiscard]] std::expected<CellRef, std::string>
  appendFact(std::string_view predicate, CellRef term, CellRef peer,
             std::int64_t turn, std::optional<CellRef> evidence, bool raises);
  /// The name of the head that a plan's body starts at.
  [[nodiscard]] std::string bodyNameOf(CellRef clause) const;
  /// The agent that holds the fact of @p clause.
  [[nodiscard]] std::optional<CellRef> sourceOf(CellRef clause) const;
  /// Whether anyone else's clause says what @p clause does.
  [[nodiscard]] bool heldElsewhere(std::string_view predicate,
                                   CellRef clause) const;
  /// Retire every live clause matching @p term (all when absent), oldest
  /// first; the retired clauses come back in that order.
  [[nodiscard]] std::vector<CellRef>
  retireMatching(std::string_view predicate, std::optional<CellRef> term,
                 std::optional<std::int64_t> turn);
  /// The display name a serial is minted under: the patch record's and a
  /// plan/handler clause's `+d.name`. Written once, never parsed — the
  /// serial's own cell is the patch's `ordinal` field, and a clause is
  /// recognised by the patch's `d.patch-clause` reference, not by this text.
  [[nodiscard]] static std::string patchLabel(std::int64_t serial) {
    return std::format("patch:{}", serial);
  }
  /// Append a `+d.name` record on the agent's `d.patch` rank: descriptor
  /// `{target, parent?}`, the verb as the patch's link along its verb dim, the
  /// symbol's module as a `d.target-module` reference, a `+d.patch-head` chain
  /// of records each referencing a registered head by `+d.ref`, `d.vars`
  /// `{ordinal, alias?, priority?}` with ordinal and priority as scalar cells.
  /// The caller draws the serial so a clause-installing patch shares one
  /// display name with its clause.
  [[nodiscard]] std::expected<CellRef, std::string> mintPatch(
      std::int64_t ordinal, PatchVerb verb, std::string_view target,
      std::optional<std::string_view> parent, std::optional<CellRef> module,
      std::optional<std::string_view> alias,
      std::optional<std::int64_t> priority, std::span<const CellRef> heads);
  /// The registered head a prior patch on @p clause left attached on
  /// @p attachDim (`d.grab`/`d.spin`), for `learn_where`/`learn_body`'s
  /// prior-head recording. The patch is matched by cell (`patchConcerns`).
  [[nodiscard]] std::optional<CellRef> priorAttachHead(CellRef clause,
                                                       DimRef attachDim) const;
  /// Point a `learn_where`/`learn_body` @p patch at @p clause: by the patch
  /// that installed it when it is a learned clause (re-minted at each
  /// genesis, so only its patch is stable), else by the program clause's own
  /// cell (an image cell, stable across geneses of one lineage).
  void linkPatchTarget(CellRef patch, CellRef clause) const;
  /// Undo one patch: clause arms unlink, replace arms re-point through
  /// a reified prior or detach, then the patch drops and un-named
  /// `d.code` registrations follow.
  [[nodiscard]] MetaMutation undoPatch(CellRef patch);
  /// `name` reserved for apparatus labels (`patch:<n>` is minted, never
  /// an argument).
  [[nodiscard]] static bool reservedName(std::string_view name) noexcept {
    return name.starts_with("patch:");
  }

  /// The bound agent's *type* cell — records.hpp's `agentTypeCellOf`
  /// directory walk over `binds_.agentCell`, so a spawned incarnation
  /// matches the declaring agent its clauses' `+d.holder` marks name.
  /// Nullopt when no agent is bound, `d.dirs`/`d.agents` are unfiled,
  /// or the member sits on no directory — the exact `agentCell` match
  /// then stands alone.
  [[nodiscard]] std::optional<CellRef> agentTypeCell() const;
  /// A descriptor's `+d.vars` record whose content is @p key verbatim.
  [[nodiscard]] std::optional<CellRef>
  descriptorField(CellRef descriptor, std::string_view key) const;
  /// The descriptor's field record along @p fieldDim (d.fragment-result,
  /// d.fragment-produced, d.fragment-arity, d.fragment-pure, ...). The
  /// dimension is the field's identity; no key text is read.
  [[nodiscard]] std::optional<CellRef> descriptorField(CellRef descriptor,
                                                       DimRef fieldDim) const;
  /// The descriptor's parameter cells — `+d.step` chain off `+d.grab` in
  /// declaration order — each `+d.name`-labelled, `+d.values`-typed.
  [[nodiscard]] std::vector<CellRef> parameterCells(CellRef descriptor) const;
  /// Whether @p cell decodes as an op under the bound ceiling.
  [[nodiscard]] bool isOpCell(CellRef cell) const;
  /// `ensureDimension`'s name arm, marks-aware: resolves a filed/bound
  /// name; mints only with no marks outstanding; else a named refusal.
  [[nodiscard]] std::expected<DimRef, std::string>
  resolveDimension(std::string_view name) const;
  /// Mint or find the `+d.vars` record keyed @p key on @p owner.
  [[nodiscard]] std::optional<CellRef>
  varsRecord(CellRef owner, std::string_view key, bool mint) const;
  /// Tombstone @p patch on the agent's `d.patch-unlearn` rank, which the
  /// genesis tombstone arm and the name surfaces consult. Promote never
  /// commits a removal, so an unlearned patch/clause/symbol physically
  /// resurrects on the next fold — this cell, not the unlink, is the durable
  /// retirement, and it keys the patch's own cell, which every genesis finds
  /// again (the clause or symbol it installed is re-minted).
  void markUnlearned(CellRef patch) const;
  /// Tombstone @p patch on the agent's `d.patch-fault` rank with @p why.
  void markFaulted(CellRef patch, std::string_view why) const;
  /// Whether an unlearned patch installed @p clause / @p symbol.
  [[nodiscard]] bool clauseRetired(CellRef clause) const;
  [[nodiscard]] bool symbolRetired(CellRef symbol) const;
  /// A clause that is on a rank and not retired.
  [[nodiscard]] bool liveClause(CellRef clause) const;
  /// The live patch that installed @p clause, newest first.
  [[nodiscard]] std::optional<CellRef> patchInstalling(CellRef clause) const;
  /// The `test_of`/`body_of` shared wrap+memo walk.
  [[nodiscard]] std::optional<CellRef> wrap(CellRef clause, DimRef attachDim,
                                            std::string_view memoKind);

  VortexCore &core_;
  VortexVM &vm_;
  MetaBindSet binds_;
};

// ---------------------------------------------------------------------------
// P16 — the checkpoint ceremony's construction seam
// ---------------------------------------------------------------------------
//
// `vagent/p16.hpp` pins the hook contract the mesh's `pumpOne` drives
// (flag → publish, plus the every-exit-path drain); p16.cpp holds the
// concrete object this factory hands back. The adapter installs one per
// actor (`MeshActorRuntime::setCheckpointCeremony`) and drives the three hooks
// from its `Executor` callback frame.

/// The publish command `onFlaggedTurnEnd` issues synchronously from the
/// flagged turn's end-of-callback window — the mesh binds its own
/// `publishValue` (lineage `Store`, parent id, state root, keys, origin)
/// at install.
using P16Publish = std::function<std::expected<void, std::string>()>;

/// Construct the session-side ceremony object around one publish command.
[[nodiscard]] std::unique_ptr<CheckpointCeremony>
makeP16Ceremony(P16Publish publish);

} // namespace xanadu::vagent

#endif // COMMON_XANADU_VAGENT_META_HPP
