/**
 * @file module_runtime.cpp
 * @brief The module ABI's Runtime and Context: handles, LIFO scopes, calls,
 *        values, budgets and retention (vortex-module-abi.md §7.2-§7.10,
 *        §7.14).
 *
 * A context owns one WorkerContext. Its open scopes are one LIFO stack of
 * choice points, one per entry, each on its own pooled cursor; a call pushes
 * its own sentinel on the cursor of the next depth, so a failure lands on the
 * call's sentinel and never on the scope's. Every cell the registry names is
 * a (cell, epoch) pair, so a handle never survives a truncation or a
 * collection by accident.
 */
#include "common/xanadu/vortex/module_runtime.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <exception>
#include <iterator>
#include <limits>
#include <mutex>
#include <new>
#include <ranges>
#include <unordered_set>
#include <utility>

#include "common/xanadu/provenance.hpp"
#include "common/xanadu/scalar.hpp"
#include "common/xanadu/vortex/closure_witness.hpp"
#include "common/xanadu/vortex/logic_clause_index.hpp"
#include "common/xanadu/vortex/logic_compile.hpp"
#include "common/xanadu/vortex/module_capability.hpp"
#include "common/xanadu/vortex/module_descriptor.hpp"
#include "common/xanadu/vortex/module_extensions.hpp"
#include "common/xanadu/vortex/module_identity.hpp"
#include "common/xanadu/vortex/module_link.hpp"
#include "common/xanadu/vortex/module_loader.hpp"
#include "common/xanadu/vortex/module_package.hpp"
#include "common/xanadu/vortex/module_sandbox.hpp"
#include "common/xanadu/vortex/module_target.hpp"
#include "common/xanadu/vortex/module_template.hpp"
#include "common/xanadu/vortex/module_verify.hpp"
#include "common/xanadu/vortex/opcode_table.hpp"
#include "common/xanadu/vortex/reclaim_roots.hpp"
#include "common/xanadu/vortex/shape_limits.hpp"
#include "common/xanadu/vortex/signed_call.hpp"
#include "common/xanadu/zigzag/cell_views.hpp"

namespace zigzag::vortex::abi {

namespace {

// Handle bits: the context's tag (12 bits), the slot's generation (20 bits),
// the slot index (32 bits). The tag comes from one process-wide counter, so a
// handle of another context, of any runtime, is told apart until 4096 more
// contexts have been made; the generation tells a reused slot apart.
constexpr std::uint64_t kGenerationMask = 0xF'FFFFULL;
constexpr std::uint64_t kContextMask    = 0xFFFULL;

std::atomic<std::uint32_t> nextContextTag{0};

[[nodiscard]] constexpr std::uint64_t
packHandle(const std::uint16_t context, const std::uint32_t generation,
           const std::uint32_t slot) noexcept {
  return ((std::uint64_t{context} & kContextMask) << 52U) |
         ((std::uint64_t{generation} & kGenerationMask) << 32U) | slot;
}

struct UnpackedHandle {
  std::uint16_t context;
  std::uint32_t generation;
  std::uint32_t slot;
};
[[nodiscard]] constexpr UnpackedHandle
unpackHandle(const std::uint64_t bits) noexcept {
  return {.context = static_cast<std::uint16_t>((bits >> 52U) & kContextMask),
          .generation =
              static_cast<std::uint32_t>((bits >> 32U) & kGenerationMask),
          .slot = static_cast<std::uint32_t>(bits)};
}

/// One snapshot of the d.stdlib rank (§6.7): immutable once built, so a later
/// publish or retire never rewrites it. The path and id indexes are caches
/// derived from the rank order.
struct SetEntry {
  CellRef module;
  ModuleId id;
  ModulePath path;
  /// A module the context's stdlib installed in place (§7.10).
  bool installer{false};
};
struct SetSnapshot {
  std::vector<SetEntry> modules;
  std::unordered_map<ModuleId, std::size_t> byId;
  std::unordered_map<std::string, std::size_t> byPath;
};
using SetRef = std::shared_ptr<const SetSnapshot>;

struct SymbolRecord {
  SetRef set;
  std::size_t module{};
  CellRef symbol;
  CellRef entry;
  ExportKey key;
  /// The kind row.
  std::optional<SymbolKind> kind;
};

/// Where a generator over a wing routine parks (§7.6): its Halt and the cell
/// it writes each item to (absent: the item is `true`).
struct YieldCells {
  CellRef halt;
  std::optional<CellRef> out;
};

/// The image-class export of an instance, entered in the instance image.
struct ImageExport {
  SymbolKind kind{SymbolKind::Routine};
  std::optional<CellRef> entry;
  std::optional<YieldCells> yield;
  /// A GraphEntry's output slots in the image, in program order (§7.6).
  std::vector<CellRef> outputs;
};

/// One instance of a module and the instances of its dependency closure
/// that the root owns (§6.7). The root handle and every dependencyInstance
/// handle share it.
/// Thrown inside the query entry's lowering once a foreign link has set its
/// refusal, so the catch keeps that typed fault.
struct ForeignLinkRefused {};

struct InstanceBody {
  ModuleId id;
  CellRef module;
  bool installer{false};
  /// The image's module cell, for a module with image-class exports.
  std::optional<CellRef> image;
  /// Published symbol cell to its export in the image.
  std::unordered_map<CellRef, ImageExport> exports;
  /// Every cell the image import minted: what a collection keeps.
  std::vector<CellRef> imageCells;
  /// The dependency closure, in topological order, the root itself last.
  std::vector<std::shared_ptr<InstanceBody>> closure;
  bool draining{false};
  bool unloaded{false};
  /// A stream over one of the image's exports is open (§6.7).
  bool activationOpen{false};
  /// The predicate cells of the PredicateSet exports of this module and its
  /// dependencies, collected once here: a query's custom predicates (§7.6).
  std::vector<CellRef> predicates;
  /// A module of the platform (`std:`): its predicates are the library's, so
  /// a query of a program that defines one of the same name finds its own.
  bool library{false};
  /// ext.linked-calls, LinkedValue: the root's own cell for each value cell
  /// that a LinkedValue op of the closure asks an instance's copy of, made
  /// blank when the root was, shared by every body of the root's closure.
  std::shared_ptr<std::unordered_map<CellRef, CellRef>> values;
  /// The frames of this module's predicates that a linked call or another
  /// logic module enters, compiled once when the instance is made, and the
  /// compile's relations when those frames read any.
  std::unordered_map<PredicateKey, CellRef, logic::PredicateKeyHash>
      predicateFrames;
  std::shared_ptr<logic::CompileContext> relations;
  /// The clauses of this module's predicates and their first-argument
  /// indexes, remembered across the queries and calls that compile them.
  std::shared_ptr<logic::ClauseIndexCache> clauseIndexes =
      std::make_shared<logic::ClauseIndexCache>();
  /// ext.sandbox: shared by every body of the root's closure, so a call that
  /// enters through any of them runs under the root's profile and spends the
  /// root's quota (§4.4). Null for an instance with no sandbox.
  std::shared_ptr<SandboxState> sandbox;
};

enum class InstanceState : std::uint8_t { Ready, Draining };
struct InstanceRecord {
  SetRef set;
  std::size_t module{};
  InstanceState state{InstanceState::Ready};
  std::shared_ptr<InstanceBody> body;
  /// Set for a non-owning dependencyInstance handle: its root's handle bits.
  std::optional<std::uint64_t> root;
};

/// How a callable is entered (§7.6): a Host routine through the stdlib, a
/// wing routine in place, and a frame, closure or fragment through a
/// trampoline the call builds in its own cell range.
enum class Convention : std::uint8_t { Host, Wing, Frame, Closure, Fragment };
struct CallableRecord {
  std::uint64_t instance{}; ///< the instance handle's bits
  CellRef module;
  /// A wing routine's entry op; a frame or closure callee's descriptor; a
  /// fragment's head.
  CellRef entry;
  Convention convention{Convention::Wing};
  std::vector<CellRef> inputs;
  std::vector<CellRef> outputs;
  SymbolRef blame;
  /// A Generator over a wing routine: invoke positions it and runs nothing.
  std::optional<YieldCells> yield;
  /// The image it runs in, so a collection can follow its cells.
  std::shared_ptr<InstanceBody> body;
  /// A frame, closure or fragment callee's formals and results (§9.1).
  std::optional<RoutineDescriptor> routine;
  /// createCallable: the closure value CreateClosure minted in the scope,
  /// with its witness.
  std::optional<CellRef> closure;
  ArenaManifold::ReleaseEpoch closureEpoch{};
  /// A fragment's entry dimension, the one RunCall follows from its head.
  std::optional<CellRef> entryDimension;
  /// The instance's sandbox (ext.sandbox), which arm() reads for every call
  /// through this callable, including a frame or closure that has no body.
  std::shared_ptr<SandboxState> sandbox;
};

/// A ViewHandle: the copy of a View export's tree in a scope (§9.5).
struct ViewRecord {
  CellRef cell;
  ArenaManifold::ReleaseEpoch epoch{};
};

/// The instance an answer came from, kept with every handle into the answer, so
/// a part of it that is not evaluated yet runs later as the call itself did:
/// among that instance's images and under its sandbox (ext.lazy).
struct AnswerOrigin {
  std::uint64_t instance{}; ///< the instance handle's bits
  CellRef module;
  /// The root a linked call in the body runs in, or none.
  std::shared_ptr<InstanceBody> root;
  std::shared_ptr<SandboxState> sandbox;
  SymbolRef blame;
  /// The caller asked for a lazy answer, so the answer may have lazy parts.
  /// Without it the origin is kept for the sandbox alone.
  bool lazy{false};
};
using OriginRef = std::shared_ptr<const AnswerOrigin>;

/// A CellHandle, or under HandleKind::Lazy a LazyHandle, whose cell is the lazy
/// value itself.
struct CellRecord {
  CellRef cell;
  ArenaManifold::ReleaseEpoch epoch{};
  /// The entry the handle ends with; absent for a context-level handle
  /// (adopt, makeScalar), which is a root of every collection.
  std::optional<std::uint64_t> scope;
  OriginRef origin;
};

/// A built module: its cells in this arena, roots of every collection until
/// it is published.
struct ModuleRecord {
  CellRef module;
  ModuleId id;
  std::vector<CellRef> cells;
  bool published{false};
};

/// The arena the trail and shadow list held when a call's sentinel was
/// pushed: the start of its write scan (§6.4, PR-22).
struct ScanPosition {
  std::uint32_t trail{};
  std::uint32_t shadows{};
};

enum class StreamState : std::uint8_t { Open, Ended };
/// A backtracking generator, a logic query, or a materialized result: the
/// stream register a frame left in its result slot, or a GraphEntry's
/// outputs, with no activation behind it (§7.6).
enum class StreamKind : std::uint8_t { Generator, Query, Materialized };
struct StreamRecord {
  std::uint64_t entry{}; ///< the LIFO entry's serial
  StreamKind kind{StreamKind::Generator};
  CallableRecord callee;
  std::size_t base{}; ///< the choice depth under the call's sentinel
  ScanPosition scan;
  StreamState state{StreamState::Open};
  /// The terminal outcome a further pull repeats (§7.5 rule 4).
  enum class Terminal : std::uint8_t { None, End, Failed, Cancelled };
  Terminal terminal{Terminal::None};
  Fault terminalFault;
  bool started{false};
  std::vector<std::uint32_t> itemHandles;
  CellRef cursorTail;
  std::vector<std::optional<CellRef>> actuals;
  /// A Materialized stream's cells and the next to hand out.
  std::vector<CellRef> items;
  std::size_t next{};
  /// A query: the variable of each Unbound argument, in argument order, and
  /// the compile context its run reads relations through.
  std::vector<CellRef> variables;
  std::optional<CellRef> resume;
  std::shared_ptr<logic::CompileContext> logic;
  /// Where the first pull starts a backtracking stream.
  std::optional<CellRef> start;
  OriginRef origin;
};

using Payload = std::variant<std::monostate, SetRef, SymbolRecord,
                             InstanceRecord, CallableRecord, CellRecord,
                             ModuleRecord, StreamRecord, ViewRecord>;

/// How a slot's previous generation ended, so a second release reads as a
/// double release and an ended scope's handle as stale.
enum class SlotEnd : std::uint8_t { Never, Released, Expired };

struct Slot {
  std::uint32_t generation{1};
  HandleKind kind{HandleKind::Cell};
  bool live{false};
  SlotEnd lastEnd{SlotEnd::Never};
  Payload payload;
};

/// One LIFO entry (§7.5): its choice point's depth below it, its cursor, its
/// budget remainder, and the handles that end with it.
struct Entry {
  std::uint64_t serial{};
  std::size_t base{};
  CellRef cursor;
  BudgetLimit remainder;
  std::vector<std::uint32_t> handles;
  /// A stream's entry: the slot of its StreamRecord.
  std::optional<std::uint32_t> stream;
};

/// A durable region [lo, hi) and the generations published into it (§7.14).
struct Region {
  std::uint32_t lo{};
  std::uint32_t hi{};
  std::vector<CellRef> modules;
};

/// A generation this context published, with its write range: the cells of
/// S_copy, sorted (§6.4).
struct Generation {
  CellRef module;
  ModuleId id;
  std::vector<CellRef> cells;
  bool retired{false};
};

template <class T>
[[nodiscard]] std::optional<T> smaller(const std::optional<T> a,
                                       const std::optional<T> b) {
  if (!a) return b;
  if (!b) return a;
  return std::min(*a, *b);
}

[[nodiscard]] Fault internalFault(const std::exception &error) {
  if (dynamic_cast<const std::bad_alloc *>(&error) != nullptr)
    return fault(FaultKind::OutOfMemory, error.what());
  if (const auto cause = faultOf(error)) {
    Fault out = fault(cause->kind, error.what());
    if (cause->kind == FaultKind::Budget)
      out.detail = BudgetDetail{cause->dimension};
    return out;
  }
  return fault(FaultKind::Internal, error.what());
}

/// The fault an ExecutionResult failure stands for: its typed kind with the
/// detail its site gave, or Internal with the text only (§7.7).
[[nodiscard]] Fault faultOfResult(const ExecutionResult &result) {
  const auto kind = result.faultKind().value_or(FaultKind::Internal);
  Fault out       = fault(kind, result.errorMessage);
  if (kind == FaultKind::Budget)
    out.detail = BudgetDetail{result.budgetDimension()};
  else if (kind == FaultKind::Contract)
    out.detail = ContractDetail{.kind = result.contractViolation, .clause = {}};
  else if (result.unregisteredOpcode)
    out.detail = RefusalDetail{RefusalReason::OpcodeForbidden};
  return out;
}

/// The write ranges of the generations a ContextBase holds (§6.4): every
/// module on the base's d.stdlib rank that has an id row, instantiated or
/// not, read from the base itself and never from a context's arena.
struct BaseModuleRange {
  CellRef module;
  ModuleId id;
  std::vector<CellRef> cells;
};
struct BaseRanges {
  std::vector<BaseModuleRange> modules;
};

} // namespace

/// What the contexts of one Runtime share: the per-base ranges, each built
/// once by whichever context needs it first, the payload schemas, the enabled
/// extensions, and the implemented targets.
struct Runtime::Shared {
  struct BaseEntry {
    std::once_flag once;
    BaseRanges ranges;
  };
  std::mutex mutex;
  std::unordered_map<const ContextBase *, std::unique_ptr<BaseEntry>> bases;
  std::unordered_map<std::string, std::uint32_t> schemas;
  ExtensionRegistry extensions;
  TargetRegistry targets;
  /// The revocations every context's linked calls check (OAF-23); none
  /// means nothing is revoked.
  std::shared_ptr<RevocationList> revocations;
  /// ext.capabilities (extensions §5, OAF-36): which ScopeKind a host
  /// enforces, one bit each; a GrantSpec or required CapabilityRequest of an
  /// unregistered kind is refused (Refused{ScopeNotEnforced},
  /// Unsupported{ExtensionDetail}).
  std::array<bool, 6> scopes{};

  [[nodiscard]] bool hasScope(const ScopeKind kind) {
    const std::scoped_lock lock{mutex};
    return scopes[static_cast<std::size_t>(kind)];
  }
  void enableScope(const ScopeKind kind) {
    const std::scoped_lock lock{mutex};
    scopes[static_cast<std::size_t>(kind)] = true;
  }

  /// Unsupported, naming the namespace, for the first required block of
  /// @p blocks that has no schema here or a lower version than it asks for.
  template <class Blocks>
  [[nodiscard]] std::optional<Fault>
  unknownRequiredPayload(const Blocks &blocks) {
    const std::scoped_lock lock{mutex};
    for (const auto &payload : blocks) {
      if (!payload.required) continue;
      const auto schema = schemas.find(payload.namespaceId);
      if (schema == schemas.end() || schema->second < payload.version)
        return unsupportedExtension(payload.namespaceId,
                                    "no schema for required payload " +
                                        payload.namespaceId + " " +
                                        std::to_string(payload.version));
    }
    return std::nullopt;
  }

  [[nodiscard]] BaseEntry &entryFor(const ContextBase *base) {
    const std::scoped_lock lock{mutex};
    auto &entry = bases[base];
    if (!entry) entry = std::make_unique<BaseEntry>();
    return *entry;
  }
};

// -- OwnedValue ---------------------------------------------------------------

struct OwnedValue::Storage {
  Value value{Absent{}};
  std::string text;
  std::weak_ptr<Context::Impl> owner;
};

OwnedValue::OwnedValue(std::unique_ptr<Storage> storage) noexcept
    : storage_(std::move(storage)) {}
OwnedValue::OwnedValue(OwnedValue &&) noexcept            = default;
OwnedValue &OwnedValue::operator=(OwnedValue &&) noexcept = default;

const Value &OwnedValue::view() const noexcept {
  static const Value absent{Absent{}};
  return storage_ ? storage_->value : absent;
}

// -- Context::Impl ------------------------------------------------------------

struct Context::Impl : std::enable_shared_from_this<Context::Impl> {
  Impl(const RuntimeLimits &limitsIn, const std::uint16_t tagIn,
       const ContextBase *baseIn, Runtime::Shared *sharedIn)
      : limits(limitsIn), tag(tagIn), base(baseIn), shared(sharedIn),
        worker(std::make_unique<WorkerContext>(
            baseIn != nullptr ? baseIn->manifold : nullptr,
            baseIn != nullptr ? baseIn->reader : nullptr)) {}

  RuntimeLimits limits;
  std::uint16_t tag;
  const ContextBase *base;
  Runtime::Shared *shared;
  std::unique_ptr<WorkerContext> worker;
  /// The generations this context published, with their write ranges.
  std::vector<Generation> generations;
  std::optional<ModuleDimensions> dims;
  std::vector<ProvidedService> services;

  // -- linked calls (ext.linked-calls, OAF-23)
  /// Advanced by publish, retire and every collection, so a cached link is
  /// never used across a change of the rank or a move of its cells.
  std::uint64_t linkEpoch{0};
  struct CachedLink {
    std::uint64_t epoch{};
    std::uint64_t revocations{};
    CellRef descriptor;
    ResolvedLink link;
  };
  std::unordered_map<CellRef, CachedLink> linkCache;
  /// Why the last link refused, for the run that stops on it.
  std::optional<Fault> linkRefusal;

  void linksChanged() {
    ++linkEpoch;
    linkCache.clear();
    lazyOwners.clear();
  }

  /// ext.lazy: what the last look at a lazy value's code found, by its closure
  /// descriptor: the module the code belongs to, or none for code of no module.
  /// Like linkCache, it never outlives a change of the rank, a move of the
  /// cells, or a new revocation.
  struct LazyOwner {
    std::uint64_t revocations{};
    std::optional<std::pair<std::optional<CellRef>, ModuleId>> module;
    std::optional<Fault> refusal;
  };
  std::unordered_map<CellRef, LazyOwner> lazyOwners;

  /// The code cells of an instance that is gone, whose module a lazy value that
  /// outlives the instance still belongs to. A collection drops the cells it
  /// frees. The module is absent once its publication is gone.
  struct LeftCode {
    std::optional<CellRef> module;
    ModuleId id;
    std::vector<CellRef> cells;
  };
  std::vector<LeftCode> leftCode;

  /// The module whose code @p descriptor is: a published cell of it, or a cell
  /// of the image an instance of it runs, or ran, from.
  [[nodiscard]] std::optional<std::pair<std::optional<CellRef>, ModuleId>>
  codeOwner(const CellRef descriptor) {
    if (auto published = publishedOwner(descriptor)) return published;
    const auto among = [&](const InstanceBody &root)
        -> std::optional<std::pair<std::optional<CellRef>, ModuleId>> {
      for (const auto &member : root.closure)
        if (std::ranges::contains(member->imageCells, descriptor))
          return std::pair{member->module, member->id};
      return std::nullopt;
    };
    for (const Slot &slot : slots)
      if (const auto *instance = std::get_if<InstanceRecord>(&slot.payload);
          slot.live && instance != nullptr && instance->body)
        if (auto owner = among(*instance->body)) return owner;
    for (const auto &[module, body] : scratch)
      if (auto owner = among(*body)) return owner;
    for (const LeftCode &left : leftCode)
      if (std::ranges::contains(left.cells, descriptor))
        return std::pair{left.module, left.id};
    return std::nullopt;
  }

  /// Remembers whose the image code of @p root's closure is, where it can
  /// have made a lazy value, as the instance goes.
  void leaveCode(const InstanceBody &root) {
    for (const auto &member : root.closure)
      if (std::ranges::any_of(member->imageCells, [this](const CellRef cell) {
            return vm().getOpcodeKind(cell) == OpcodeKind::Delay;
          }))
        leftCode.push_back({.module = member->module,
                            .id     = member->id,
                            .cells  = member->imageCells});
  }

  /// Follows the cells of leftCode through a collection.
  void moveLeftCode(const ReclaimRootsResult &done) {
    if (leftCode.empty()) return;
    std::unordered_set<CellRef> taken;
    for (const auto &[from, to] : done.reclaimed.moved) taken.insert(to);
    for (LeftCode &left : leftCode) {
      std::vector<CellRef> kept;
      for (const CellRef cell : left.cells)
        if (done.renamed(cell))
          kept.push_back(done.to(cell));
        else if (arena().contains(cell) && !taken.contains(cell))
          kept.push_back(cell);
      left.cells = std::move(kept);
    }
    std::erase_if(leftCode,
                  [](const LeftCode &left) { return left.cells.empty(); });
  }

  /// Why the code of a lazy value made from @p descriptor may not run now, or
  /// nothing. The code of the running instance's own module always may, as a
  /// call to it may; another module's follows the rules a linked call to it
  /// does, now and not when the value was handed over.
  std::optional<VortexVM::ImageLinkFailure>
  lazyOwnerRefusal(const CellRef descriptor) {
    const auto list   = shared->revocations;
    const auto marked = list ? list->version() : 0;
    auto found        = lazyOwners.find(descriptor);
    if (found == lazyOwners.end() || found->second.revocations != marked) {
      LazyOwner owner{.revocations = marked,
                      .module      = codeOwner(descriptor),
                      .refusal     = {}};
      if (owner.module) {
        const auto snapshot = list ? list->snapshot() : nullptr;
        owner.refusal       = versionRefusal(
            core(), *dims, owner.module->first,
            SymbolRef{.module = owner.module->second,
                            .key    = ExportKey{std::string{"a lazy value"}}},
            "a lazy value's code is in", snapshot.get());
      }
      found = lazyOwners.insert_or_assign(descriptor, std::move(owner)).first;
    }
    const LazyOwner &owner = found->second;
    if (!owner.module) return std::nullopt;
    const auto root = activeRoots.empty() ? nullptr : activeRoots.back();
    if (root && root->module == owner.module->first) return std::nullopt;
    if (owner.refusal) {
      linkRefusal = owner.refusal;
      return VortexVM::ImageLinkFailure{.message = owner.refusal->message,
                                        .kind    = owner.refusal->kind,
                                        .steps   = 0};
    }
    // The profile was checked against the ops of the instance's own closure,
    // so a sandboxed instance runs no other module's code.
    if (root && root->sandbox) {
      const auto member =
          std::ranges::find(root->closure, owner.module->first,
                            [](const auto &body) { return body->module; });
      if (member == root->closure.end())
        return VortexVM::ImageLinkFailure{
            .message = "a lazy value's code is in " +
                       (owner.module->first
                            ? std::string{arena().textOf(*owner.module->first)}
                            : std::string{}) +
                       ", which the running instance's sandbox was not "
                       "checked against",
            .kind  = FaultKind::Unsupported,
            .steps = 0};
      if (auto refused = sandboxRefusal(
              (*member)->sandbox.get(),
              SymbolRef{.module = owner.module->second,
                        .key    = ExportKey{std::string{"a lazy value"}}}))
        return VortexVM::ImageLinkFailure{
            .message = refused->message, .kind = refused->kind, .steps = 0};
    }
    return std::nullopt;
  }

  /// The callee @p binding links to now, by this context's rank and the
  /// runtime's revocations; nothing, with linkRefusal set, when it refuses.
  std::optional<CellRef> resolveLinkedCall(const CellRef binding) {
    linkRefusal.reset();
    if (!shared->extensions.has(kLinkedCallsExtension)) {
      linkRefusal =
          unsupportedExtension(std::string{kLinkedCallsExtension},
                               "a linked call needs extension " +
                                   std::string{kLinkedCallsExtension} +
                                   ", which this runtime has not enabled");
      return std::nullopt;
    }
    const auto list   = shared->revocations;
    const auto marked = list ? list->version() : 0;
    if (const auto cached = linkCache.find(binding);
        cached != linkCache.end() && cached->second.epoch == linkEpoch &&
        cached->second.revocations == marked)
      return cached->second.descriptor;
    const auto snapshot = list ? list->snapshot() : nullptr;
    auto resolved       = resolveLink(vm(), *dims, binding, snapshot.get());
    if (!resolved) {
      linkRefusal = std::move(resolved.error());
      return std::nullopt;
    }
    linkCache.insert_or_assign(
        binding, CachedLink{.epoch       = linkEpoch,
                            .revocations = snapshot ? snapshot->version : 0,
                            .descriptor  = resolved->descriptor,
                            .link        = *resolved});
    return resolved->descriptor;
  }

  /// The instance whose code is running: the root of the innermost invoke or
  /// pull, or none (a plain run, or an installer's initializer).
  std::vector<std::shared_ptr<InstanceBody>> activeRoots;
  struct RootScope {
    Impl &impl;
    RootScope(Impl &owner, std::shared_ptr<InstanceBody> root) : impl(owner) {
      impl.activeRoots.push_back(std::move(root));
    }
    RootScope(const RootScope &)            = delete;
    RootScope &operator=(const RootScope &) = delete;
    ~RootScope() { impl.activeRoots.pop_back(); }
  };

  /// What an image call reaches, once the checks every image call makes
  /// pass: the link, the calling instance's image of the module, the export
  /// there and whom a fault blames.
  struct ImageTarget {
    std::shared_ptr<InstanceBody> member;
    ImageExport image;
    SymbolRef blame;
    std::string what;
  };

  /// The checks every call into image code makes, the collecting form and
  /// the hand-back form alike: the link resolves to image code, the argument
  /// count is the callee's, the calling instance holds an image of the
  /// module with the export, and its sandbox allows the call.
  std::expected<ImageTarget, VortexVM::ImageLinkFailure>
  imageTarget(const CellRef binding, const std::size_t argumentCount) {
    using Failure      = VortexVM::ImageLinkFailure;
    const auto refusal = [](std::string message,
                            const FaultKind kind = FaultKind::Unsupported) {
      return std::unexpected(
          Failure{.message = std::move(message), .kind = kind, .steps = 0});
    };
    if (!resolveLinkedCall(binding))
      return refusal("LinkedCall: the link does not resolve",
                     FaultKind::Unresolved);
    const auto cached = linkCache.find(binding);
    if (cached == linkCache.end() || !cached->second.link.image)
      return refusal("LinkedCall: the callee is not image code");
    const ResolvedLink &link = cached->second.link;
    std::string what         = "a linked call into " +
                       std::string(arena().textOf(link.module)) + " " +
                       std::string(arena().textOf(link.symbol));
    if (argumentCount != link.minFormals)
      return refusal(what + " passes " + std::to_string(argumentCount) +
                         " arguments; it takes " +
                         std::to_string(link.minFormals),
                     FaultKind::Malformed);
    auto root = activeRoots.empty() ? nullptr : activeRoots.back();
    if (!root)
      // A plain run: the scratch instance prepared for it, which goes when
      // the run ends.
      for (const auto &[module, body] : scratch)
        if (std::ranges::any_of(body->closure, [&](const auto &candidate) {
              return candidate->module == link.module;
            })) {
          root = body;
          scratchUsed.insert(module);
          break;
        }
    if (!root)
      return refusal(what + " runs in an instance's image of the module, and "
                            "this run has no instance");
    std::shared_ptr<InstanceBody> member;
    for (const auto &candidate : root->closure)
      if (candidate->module == link.module) member = candidate;
    if (!member)
      return refusal(what + ": the calling instance holds no image of it");
    SymbolRef blame{.module = member->id,
                    .key = ExportKey{std::string{arena().textOf(link.symbol)}}};
    if (link.predicate())
      blame.key = PredicateKey{.name = std::string{arena().textOf(link.symbol)},
                               .arity = link.minFormals};
    if (auto refused = sandboxRefusal(member->sandbox.get(), blame))
      return refusal(refused->message, refused->kind);
    if (link.predicate())
      return ImageTarget{.member = member,
                         .image  = ImageExport{.kind    = link.kind,
                                               .entry   = std::nullopt,
                                               .yield   = {},
                                               .outputs = {}},
                         .blame  = std::move(blame),
                         .what   = std::move(what)};
    const auto exported = member->exports.find(link.symbol);
    if (exported == member->exports.end())
      return refusal(what + ": the calling instance's image lacks it");
    return ImageTarget{.member = member,
                       .image  = exported->second,
                       .blame  = std::move(blame),
                       .what   = std::move(what)};
  }

  /// The candidate predicates of a goal of @p body's module: its own, and
  /// those of its closure that no member reaches by an imported predicate's
  /// key. An imported predicate runs among its own module's, so the two
  /// modules' other predicates never answer each other's goals.
  [[nodiscard]] std::vector<std::shared_ptr<InstanceBody>>
  logicMembers(const InstanceBody &body) {
    std::unordered_set<ModuleId> imported;
    for (const auto &member : body.closure)
      for (const CellRef binding : bindingRowsOf(core(), *dims, member->module))
        if (const auto site = readLinkSite(core(), *dims, binding);
            site && std::holds_alternative<PredicateKey>(site->key))
          imported.insert(site->target);
    std::vector<std::shared_ptr<InstanceBody>> out;
    for (const auto &member : body.closure)
      if (member.get() == &body || !imported.contains(member->id))
        out.push_back(member);
    return out;
  }

  /// A compile context over @p body's predicates, its imports linked.
  [[nodiscard]] Result<std::shared_ptr<logic::CompileContext>>
  logicContextOf(const InstanceBody &body) {
    const auto members = logicMembers(body);
    std::vector<CellRef> predicates;
    std::vector<CellRef> library;
    for (const auto &member : members) {
      auto &into = member->library ? library : predicates;
      into.insert(into.end(), member->predicates.begin(),
                  member->predicates.end());
    }
    auto context =
        std::make_shared<logic::CompileContext>(logic::makeCompileContext(
            core(), vm(), stdlib(), predicates, stdlib().logicCycleBudget()));
    context->libraryPredicates.insert(context->libraryPredicates.begin(),
                                      library.begin(), library.end());
    context->clauseCache = body.clauseIndexes;
    if (auto refused = linkForeignPredicates(*context, members))
      return std::unexpected(std::move(*refused));
    return context;
  }

  /// Compiles @p key of @p member's module, unless it is compiled: its frame
  /// and what it calls stay with the instance. Why it cannot, or nothing.
  [[nodiscard]] std::optional<Fault>
  compilePredicate(const std::shared_ptr<InstanceBody> &member,
                   const PredicateKey &key) {
    if (member->predicateFrames.contains(key)) return std::nullopt;
    const auto refused = [&](Fault error) {
      error.blame = SymbolRef{.module = member->id, .key = key};
      return std::optional<Fault>{std::move(error)};
    };
    const std::size_t first = arena().cellCount();
    auto context            = logicContextOf(*member);
    if (!context) return refused(std::move(context.error()));
    std::optional<CellRef> frame;
    try {
      const logic::FrameLimitScope raised(vm());
      // Any language may call it, now or later, and pass a lazy value.
      (*context)->lazy = true;
      if (const auto origin =
              logic::predicateOrigin(**context, key, member->library))
        frame = logic::compilePredicateFrame(**context, key, *origin);
    } catch (const logic::LogicRefusal &error) {
      return refused(fault(FaultKind::Unsupported, error.what()));
    }
    if (!frame)
      return refused(fault(FaultKind::Unsupported,
                           key.display() + " has no clauses to call"));
    bool relations = false;
    for (std::size_t dense = first; dense < arena().cellCount(); ++dense) {
      const CellRef cell =
          ArenaManifold::refOf(static_cast<std::uint32_t>(dense));
      member->imageCells.push_back(cell);
      relations =
          relations || vm().getOpcodeKind(cell) == OpcodeKind::RelationNext;
    }
    if (relations && !member->relations) member->relations = *context;
    member->predicateFrames.emplace(key, *frame);
    lazyOwners.clear();
    return std::nullopt;
  }

  /// Compiles every predicate a member of @p root's closure imports, so a
  /// call finds its frame. Dependencies come first in the closure, so an
  /// imported predicate's own imports are ready before it.
  [[nodiscard]] std::optional<Fault>
  compileImportedPredicates(const std::shared_ptr<InstanceBody> &root) {
    for (const auto &member : root->closure)
      for (const CellRef binding :
           bindingRowsOf(core(), *dims, member->module)) {
        const auto site = readLinkSite(core(), *dims, binding);
        if (!site) return std::move(site.error());
        const auto *key = std::get_if<PredicateKey>(&site->key);
        if (key == nullptr) continue;
        const auto callee =
            std::ranges::find(member->closure, site->target, &InstanceBody::id);
        if (callee == member->closure.end())
          return fault(FaultKind::MissingModule,
                       site->callerPath + " imports " + key->display() +
                           " of a module its instance lacks");
        if (auto refused = compilePredicate(*callee, *key)) return refused;
      }
    return std::nullopt;
  }

  /// A call of the predicate @p binding links to: its goal entered in the
  /// callee's own frame, one answer per solution. What a solution gave an open
  /// argument may be lazy: it is evaluated whole for a caller that did not ask
  /// for a lazy answer, and the solution fails when that does.
  std::expected<VortexVM::ImageCallPlan, VortexVM::ImageLinkFailure>
  planPredicate(const ImageTarget &target,
                const std::vector<ImageArgument> &args, const bool lazyAnswer) {
    const auto &key  = std::get<PredicateKey>(target.blame.key);
    const auto frame = target.member->predicateFrames.find(key);
    if (frame == target.member->predicateFrames.end())
      return std::unexpected(VortexVM::ImageLinkFailure{
          .message = target.what + ": the calling instance holds no code for " +
                     key.display(),
          .kind  = FaultKind::Unsupported,
          .steps = 0});
    if (target.member->relations) {
      logic::installRelationProvider(*target.member->relations);
      installedLogic = target.member->relations;
    }
    VortexVM::ImageCallPlan plan;
    std::vector<CellRef> inputs{frame->second};
    for (const auto &[value, from] : args) {
      const auto *reference = std::get_if<CellReference>(&value);
      // A Boolean is the atom Vprolog writes it as.
      const auto *truth = std::get_if<bool>(&value);
      const CellRef term =
          reference != nullptr ? reference->cell
          : truth != nullptr
              ? mintCellValue(CellValue{std::string{*truth ? "true" : "false"}})
              : mintCellValue(value);
      if (from) core().setOrigin(term, *from);
      inputs.push_back(term);
      if (reference != nullptr && holdsVariable(term))
        plan.open.push_back(term);
    }
    Trampoline t;
    append(t, OpcodeKind::InvokeFrame, inputs, {});
    if (!lazyAnswer)
      for (CellRef &open : plan.open) {
        const CellRef whole = arena().makeCell();
        append(t, OpcodeKind::ForceDeep,
               {open, arena().makeScalarCell(
                          static_cast<std::int64_t>(LazyMode::Propagate))},
               {whole});
        open = whole;
      }
    plan.entry    = t.entry;
    plan.stop     = ImageCallStop::Yield;
    plan.stopOp   = append(t, OpcodeKind::Halt, {}, {});
    plan.endOp    = stdlib().goalSentinelOp().value();
    plan.image    = frame->second;
    plan.what     = target.what;
    plan.solution = true;
    return plan;
  }

  /// Whether @p term is an unbound variable or holds one.
  [[nodiscard]] bool holdsVariable(const CellRef term) {
    const auto vlog = core().vlog();
    std::vector<CellRef> pending{vlog.deref(term)};
    std::unordered_set<CellRef> seen;
    while (!pending.empty()) {
      const CellRef cell = pending.back();
      pending.pop_back();
      if (!seen.insert(cell).second) continue;
      arena().consumeWork();
      if (vlog.isUnbound(cell)) return true;
      for (const CellRef arg : vlog.argumentsOf(cell))
        pending.push_back(vlog.deref(arg));
    }
    return false;
  }

  /// A plain run's scratch instances (§9.3, amended 2026-12-23), by the
  /// module each was made for: a plain run has no instance, so a frontend
  /// that compiles a call into image code asks for one before the run, and
  /// it goes when the run that used it ends.
  std::unordered_map<CellRef, std::shared_ptr<InstanceBody>> scratch;
  std::unordered_set<CellRef> scratchUsed;
  /// The grants each scratch instance holds, which go with it.
  std::unordered_map<CellRef, std::vector<std::uint64_t>> scratchGrants;
  /// ContextOptions::grantToPlainRun.
  CapabilityDecision grantToPlainRun;
  /// ContextOptions::hostUsesArena.
  bool hostUsesArena{false};

  /// Makes the scratch instance of @p module for a plain run, unless one is
  /// ready: with the grants the host decides on and nothing else to confine
  /// it, its initializers run. Why it cannot, or nothing.
  [[nodiscard]] std::optional<std::string>
  prepareScratch(const CellRef module) {
    if (scratch.contains(module)) return std::nullopt;
    if (auto refusal = entryRefusal()) return refusal->message;
    if (auto refusal = openScopeRefusal("a plain run's scratch instance"))
      return refusal->message;
    const auto id = recordedModuleId(core(), *dims, module);
    if (!id) return std::string{"the module records no module id"};
    const SetRef set = snapshot();
    const auto found = set->byId.find(*id);
    if (found == set->byId.end())
      return "module " + id->hex() + " is not published here";
    if (auto refusal = linkRefusalOf(module)) return refusal->message;
    std::vector<GrantSpec> specs;
    if (shared->extensions.has(kCapabilitiesExtension)) {
      auto info = readModuleInfo(vm(), *dims, module);
      if (!info) return info.error().message;
      for (const auto &request : info->capabilityRequests) {
        if (grantToPlainRun && grantToPlainRun(info->path, request))
          specs.push_back(
              {.scope = request.scope, .parent = {}, .expiresAt = {}});
        else if (request.required)
          return "module " + info->path + " requires " +
                 describeScope(request.scope) +
                 ", which this run was not granted";
      }
    }
    auto confined = confine(set, found->second, specs, std::nullopt);
    if (!confined) return confined.error().message;
    // A plain run names no binding of this module, so each of its predicates
    // is made ready.
    auto body = makeBody(set, found->second, {}, true);
    if (!body) return body.error().message;
    for (const auto &member : (*body)->closure)
      member->sandbox = confined->sandbox;
    if (auto failed = runInitializers(*body, {}))
      return "an initializer of " + id->hex() + " failed: " + failed->message;
    scratch.emplace(module, std::move(*body));
    scratchGrants.emplace(module, std::move(confined->grants));
    confined->keepGrants();
    return std::nullopt;
  }

  /// Makes the body of an instance of module @p index of @p set, its
  /// initializers not run: its own code and that of what it imports, and with
  /// @p everyPredicate each predicate it exports. The text of that code is held
  /// to @p budget and vortex.call.max_scratch_bytes alone: it is not what the
  /// program that calls it made, so the owner's limit on that does not count
  /// it.
  [[nodiscard]] Result<std::shared_ptr<InstanceBody>>
  makeBody(const SetRef &set, const std::size_t index,
           const BudgetLimit &budget, const bool everyPredicate) {
    struct CodeText {
      ArenaManifold &arena;
      std::size_t start{arena.scratchEnd()};
      explicit CodeText(ArenaManifold &held) : arena(held) {}
      CodeText(const CodeText &)            = delete;
      CodeText &operator=(const CodeText &) = delete;
      ~CodeText() { arena.exemptScratch(start); }
    };
    const CodeText text{arena()};
    auto armed = arm(budget, nullptr);
    arena().setScratchLimit(
        armed.scratchAtEntry +
        static_cast<std::size_t>(*smaller(
            budget.scratchBytes,
            std::optional<std::uint64_t>{limits.callMaxScratchBytes})));
    const Unwind unwind{*this, armed, nullptr};
    std::unordered_map<ModuleId, std::shared_ptr<InstanceBody>> made;
    std::vector<ModuleId> visiting;
    auto body = instantiateBody(set, index, made, visiting);
    std::optional<Fault> refused;
    if (body) refused = makeValueCells(**body);
    if (body && !refused) refused = compileImportedPredicates(*body);
    if (body && !refused && everyPredicate)
      if (auto info = readModuleInfo(vm(), *dims, set->modules[index].module))
        for (const auto &exported : info->exports)
          if (const auto *key = std::get_if<PredicateKey>(&exported.key);
              key != nullptr && !refused)
            refused = compilePredicate(*body, *key);
    restore(armed, sample(armed, 0), nullptr);
    if (refused) return std::unexpected(std::move(*refused));
    return body;
  }

  /// Makes the blank cell @p root keeps for each value cell a LinkedValue op
  /// of its closure asks an instance's copy of (ext.linked-calls), and shares
  /// the table with every body of the closure. The first link that refuses,
  /// or nothing.
  [[nodiscard]] std::optional<Fault> makeValueCells(InstanceBody &root) {
    auto table      = std::make_shared<std::unordered_map<CellRef, CellRef>>();
    const auto list = shared->revocations;
    const auto snapshot = list ? list->snapshot() : nullptr;
    for (const auto &member : root.closure) {
      if (member->installer) continue;
      for (const auto &site : valueSitesOf(core(), *dims, member->module)) {
        if ((site.flags & kLinkedValueInstance) == 0) continue;
        CellRef value = site.target;
        if ((site.flags & kLinkedValueLinked) != 0) {
          auto resolved = resolveValueLink(core(), *dims, site.target,
                                           site.payload, snapshot.get());
          if (!resolved) return std::move(resolved.error());
          value = *resolved;
        }
        if (!table->contains(value)) table->emplace(value, arena().makeCell());
      }
    }
    for (const auto &member : root.closure) member->values = table;
    return std::nullopt;
  }

  /// LinkedValue's answer (ext.linked-calls): the value @p target names, or
  /// for a linked op the value of the export its binding row links, and with
  /// kLinkedValueInstance the running instance's own cell for it. A plain
  /// run's instance is the scratch instance whose closure holds the value.
  std::optional<CellRef> linkValue(const std::int64_t flags,
                                   const CellRef target,
                                   const std::string_view payload) {
    linkRefusal.reset();
    if (!shared->extensions.has(kLinkedCallsExtension)) {
      linkRefusal =
          unsupportedExtension(std::string{kLinkedCallsExtension},
                               "a linked value needs extension " +
                                   std::string{kLinkedCallsExtension} +
                                   ", which this runtime has not enabled");
      return std::nullopt;
    }
    CellRef value = target;
    if ((flags & kLinkedValueLinked) != 0) {
      const auto list     = shared->revocations;
      const auto snapshot = list ? list->snapshot() : nullptr;
      auto resolved =
          resolveValueLink(core(), *dims, target, payload, snapshot.get());
      if (!resolved) {
        linkRefusal = std::move(resolved.error());
        return std::nullopt;
      }
      value = *resolved;
    }
    if ((flags & kLinkedValueInstance) == 0) return value;
    if (!activeRoots.empty()) {
      const auto &table = activeRoots.back()->values;
      if (table)
        if (const auto found = table->find(value); found != table->end())
          return found->second;
    } else {
      for (const auto &[module, body] : scratch)
        if (body->values)
          if (const auto found = body->values->find(value);
              found != body->values->end()) {
            scratchUsed.insert(module);
            return found->second;
          }
    }
    linkRefusal = fault(
        FaultKind::Unsupported,
        activeRoots.empty()
            ? "a plain run reads a module value that needs an instance, and "
              "no scratch instance of its module was made for the run"
            : "the running instance holds no copy of a module value its code "
              "reads: the value came from outside its closure");
    return std::nullopt;
  }

  /// A plain run's own LinkedValue of a value with state: the scratch
  /// instance of the module @p binding links, made if it is not, and its own
  /// cell for the value, made blank if it has none. Why it cannot, or
  /// nothing.
  [[nodiscard]] std::optional<std::string>
  preparePlainValue(const CellRef binding, const std::string_view payload) {
    auto site = readLinkSite(core(), *dims, binding);
    if (!site) return site.error().message;
    const auto module = findModuleById(core(), *dims, site->target);
    if (!module) return site->target.hex() + " is not published here";
    if (auto refused = prepareScratch(*module)) return refused;
    const auto list     = shared->revocations;
    const auto snapshot = list ? list->snapshot() : nullptr;
    auto value =
        resolveValueLink(core(), *dims, binding, payload, snapshot.get());
    if (!value) return value.error().message;
    auto &body = scratch.at(*module);
    if (!body->values) {
      body->values = std::make_shared<std::unordered_map<CellRef, CellRef>>();
      for (const auto &member : body->closure) member->values = body->values;
    }
    if (!body->values->contains(*value))
      body->values->emplace(*value, arena().makeCell());
    return std::nullopt;
  }

  /// Drops the scratch instances a plain run used, once no instance's code
  /// is running and no choice point is left that could resume into one (a
  /// plain run that answers one at a time, as Vicon's driver does, resumes
  /// across runs).
  void releaseScratch() {
    if (!activeRoots.empty() || vm().choiceDepth() != 0) return;
    for (const CellRef module : scratchUsed) {
      leaveCode(*scratch.at(module));
      scratch.erase(module);
      for (const std::uint64_t id : scratchGrants[module]) grants.erase(id);
      scratchGrants.erase(module);
    }
    scratchUsed.clear();
  }

  /// The image-class export @p binding links to (a wing routine or
  /// generator, or a fragment), made ready to run in the calling instance's
  /// image on the calling cursor. Its arguments are written to its inputs (a
  /// fragment's go through a trampoline), and the plan says where its turn
  /// ends. A LinkedCallEach hands each answer back with the callee's writes
  /// standing until the caller backtracks past the call; a LinkedCall
  /// collects every answer, and its sentinel undoes the callee's writes.
  std::expected<VortexVM::ImageCallPlan, VortexVM::ImageLinkFailure>
  planImageLink(const CellRef binding, const std::vector<ImageArgument> &args,
                const bool lazyAnswer) {
    using Failure = VortexVM::ImageLinkFailure;
    auto target   = imageTarget(binding, args.size());
    if (!target) return std::unexpected(std::move(target.error()));
    const ImageExport &image = target->image;
    if (image.kind == SymbolKind::PredicateSet)
      return planPredicate(*target, args, lazyAnswer);
    VortexVM::ImageCallPlan plan;
    plan.endOp = stdlib().goalSentinelOp().value();
    plan.image = target->member->image.value_or(target->member->module);
    plan.what  = target->what;
    if (image.kind == SymbolKind::Fragment) {
      auto routine        = deriveFragment(core(), image.entry.value());
      const auto entryDim = core().findDimension("d.entry");
      if (!routine || !entryDim)
        return std::unexpected(Failure{
            .message = target->what + ": its fragment head is malformed",
            .kind    = FaultKind::Malformed,
            .steps   = 0});
      CallableRecord callee{.instance   = 0,
                            .module     = target->member->module,
                            .entry      = image.entry.value(),
                            .convention = Convention::Fragment,
                            .inputs     = {},
                            .outputs    = {},
                            .blame      = target->blame,
                            .yield      = {},
                            .body       = target->member};
      callee.entryDimension = *entryDim;
      const auto cells      = cellParameters(core(), image.entry.value());
      Actuals actuals;
      for (std::size_t at = 0; at < args.size(); ++at) {
        const auto &[value, from] = args[at];
        // A parameter that is a cell takes the caller's own, by a reference.
        actuals.perFormal.push_back({at < cells.size() && cells[at] && from
                                         ? CellValue{CellReference{*from}}
                                         : value});
        actuals.supplied.push_back(true);
      }
      const Trampoline t = fragmentTrampoline(callee, actuals);
      plan.entry         = t.entry;
      plan.stop          = ImageCallStop::Halt;
      plan.stopOp        = t.halt;
      if (!t.results.empty()) plan.item = t.results.front();
      return plan;
    }
    const auto inputs = core().inputsOf(image.entry.value());
    if (inputs.size() < args.size())
      return std::unexpected(Failure{.message = target->what + " takes " +
                                                std::to_string(inputs.size()) +
                                                " arguments",
                                     .kind  = FaultKind::Malformed,
                                     .steps = 0});
    // The VM writes the arguments to the entry's inputs once the call has
    // begun.
    plan.takesInputs = true;
    plan.entry       = image.entry.value();
    if (image.yield) {
      plan.stop   = ImageCallStop::Yield;
      plan.stopOp = image.yield->halt;
      plan.item   = image.yield->out;
    } else {
      plan.stop    = ImageCallStop::Return;
      plan.outputs = core().outputsOf(image.entry.value());
    }
    return plan;
  }

  /// Adds to @p context the foreign predicates of every member of
  /// @p closure that has predicates: its named bindings resolved by the
  /// runtime's revocations. The first refusal, or nothing.
  [[nodiscard]] std::optional<Fault> linkForeignPredicates(
      logic::CompileContext &context,
      const std::vector<std::shared_ptr<InstanceBody>> &closure) {
    const auto list     = shared->revocations;
    const auto snapshot = list ? list->snapshot() : nullptr;
    for (const auto &member : closure) {
      if (member->predicates.empty()) continue;
      for (const CellRef binding :
           bindingRowsOf(core(), *dims, member->module)) {
        const auto site = readLinkSite(core(), *dims, binding);
        if (!site) return std::move(site.error());
        auto resolved = resolveLink(vm(), *dims, binding, snapshot.get());
        if (!resolved) return std::move(resolved.error());
        const std::string name  = site->localAlias.value_or(keyName(site->key));
        const std::string label = site->callerPath + " imports " + name;
        if (site->signature) {
          // The frame of the call is made with the goals that use it.
          const auto holder = core().makeReference(binding);
          if (!holder)
            return fault(FaultKind::Malformed,
                         label + ", whose binding has no reference");
          auto published = publishedSignature(core(), *dims, resolved->symbol);
          if (!published) return std::move(published.error());
          auto made = signLink(core(), vm(),
                               {.link     = *resolved,
                                .holder   = *holder,
                                .exported = *std::move(published),
                                .name     = label},
                               *site->signature);
          if (!made) return std::move(made.error());
          resolved = made->link;
        }
        auto predicate = logic::foreignPredicateOf(vm(), *resolved, label);
        if (!predicate)
          return fault(FaultKind::Unsupported,
                       site->callerPath + " imports " + name +
                           ", which takes a varying argument list or answers "
                           "on more than one port");
        if (site->signature)
          predicate->whole = true;
        else
          predicate->binding = binding;
        std::optional<Signature> signature;
        if (site->signature) {
          if (auto written = parseSignature(*site->signature))
            signature = std::move(*written);
        } else if (auto published =
                       publishedSignature(core(), *dims, resolved->symbol)) {
          signature = std::move(*published);
        }
        if (signature)

          for (auto &parameter : signature->parameters)
            predicate->parameters.push_back(std::move(parameter.type));
        context.foreign.insert_or_assign(logic::foreignKey(name, *resolved),
                                         std::move(*predicate));
      }
    }
    return std::nullopt;
  }

  /// The first link of @p module that refuses now (§9.3: checked at publish,
  /// at instantiate and at every call), or nothing.
  [[nodiscard]] std::optional<Fault> linkRefusalOf(const CellRef module) {
    const auto sites  = linkSitesOf(core(), *dims, module);
    const auto values = valueSitesOf(core(), *dims, module);
    if (sites.empty() && values.empty()) return std::nullopt;
    const auto list     = shared->revocations;
    const auto snapshot = list ? list->snapshot() : nullptr;
    for (const CellRef binding : sites)
      if (auto resolved = resolveLink(vm(), *dims, binding, snapshot.get());
          !resolved)
        return std::move(resolved.error());
    for (const auto &site : values)
      if ((site.flags & kLinkedValueLinked) != 0)
        if (auto resolved = resolveValueLink(core(), *dims, site.target,
                                             site.payload, snapshot.get());
            !resolved)
          return std::move(resolved.error());
    return std::nullopt;
  }

  /// faultOfResult, typed by the link refusal when the run stopped on one.
  [[nodiscard]] Fault runFault(const ExecutionResult &run) {
    if (linkRefusal && run.faultKind() == FaultKind::Unresolved) {
      Fault out = std::move(*linkRefusal);
      linkRefusal.reset();
      return out;
    }
    return faultOfResult(run);
  }
  std::vector<CellRef> pool;

  std::vector<Slot> slots;
  std::vector<std::uint32_t> freeSlots;
  std::size_t liveSlots{0};

  std::vector<Entry> stack;
  std::uint64_t nextSerial{1};
  bool poisoned{false};

  /// The compile context the VM's relation providers point into: the last
  /// query's, until another query's pull installs its own.
  std::shared_ptr<logic::CompileContext> installedLogic;

  std::vector<Region> regions;
  std::uint32_t kept{0};
  std::uint64_t collections{0};
  std::uint64_t declines{0};
  std::optional<CollectionDecline> lastDecline;

  // -- ext.capabilities (extensions §5, OAF-36): one table per context ------
  std::uint64_t nextGrant{1};
  std::unordered_map<std::uint64_t, ScopeGrant> grants;
  std::unordered_set<std::uint64_t> revokedGrants;
  /// Which instance (its handle bits) each grant id belongs to.
  std::unordered_map<std::uint64_t, std::uint64_t> grantOwner;
  std::unordered_map<std::uint64_t, std::vector<std::uint64_t>>
      grantsOfInstance;

  /// Marks @p id and every grant whose parent chain reaches it revoked.
  void revoke(const std::uint64_t id) {
    revokedGrants.insert(id);
    for (const auto &[gid, grant] : grants)
      if (grant.parent && revokedGrants.contains(*grant.parent) &&
          !revokedGrants.contains(gid))
        revoke(gid);
  }
  [[nodiscard]] bool grantLive(const ScopeGrant &grant) const {
    if (revokedGrants.contains(grant.id)) return false;
    if (grant.expiresAt && *grant.expiresAt <= std::chrono::system_clock::now())
      return false;
    return true;
  }

  [[nodiscard]] ArenaManifold &arena() noexcept { return worker->arena; }
  [[nodiscard]] VortexCore &core() noexcept { return worker->core; }
  [[nodiscard]] VortexVM &vm() noexcept { return worker->vm; }
  [[nodiscard]] VortexStdLib &stdlib() noexcept { return worker->stdlib; }

  /// The VM's stream owner for the stack as it stands (§7.5): the cursor of
  /// the innermost stream entry, or none. A call makes its own cursor the
  /// owner while it runs (`vm().setStreamOwner(cursor)`), which adds its table
  /// rows to the outer entries' and never wipes them, and every end of an
  /// entry settles the owner back here, so a call is legal at any depth and
  /// under any choice point the stack holds.
  void settleStreamOwner() {
    std::optional<CellRef> owner;
    for (auto at = stack.rbegin(); at != stack.rend(); ++at)
      if (at->stream) {
        owner = at->cursor;
        break;
      }
    vm().setStreamOwner(owner);
  }

  // -- entry checks ---------------------------------------------------------

  /// What every ABI entry refuses first: a poisoned context, and a call made
  /// while the VM is executing a step (§7.9, PR-14).
  [[nodiscard]] std::optional<Fault> entryRefusal() const {
    if (poisoned)
      return fault(FaultKind::InvalidState,
                   "the context is poisoned: an unwind left the VM and the "
                   "arena disagreeing");
    if (worker->vm.executing())
      return fault(FaultKind::Reentrancy,
                   "an ABI entry cannot run while the VM is executing a step");
    return std::nullopt;
  }

  [[nodiscard]] std::optional<Fault> openScopeRefusal(const char *what) const {
    if (stack.empty()) return std::nullopt;
    return fault(FaultKind::OpenScope,
                 std::string{what} +
                     " mints cells, which an open scope or stream would "
                     "truncate");
  }

  // -- registry -------------------------------------------------------------

  [[nodiscard]] Result<std::uint64_t>
  issue(const HandleKind kind, Payload payload,
        const std::optional<std::uint64_t> owner = std::nullopt) {
    if (liveSlots >= limits.abiMaxHandles)
      return std::unexpected(Fault{.kind   = FaultKind::Budget,
                                   .detail = BudgetDetail{},
                                   .message =
                                       "the context's handle table is full "
                                       "(vortex.abi.max_handles)"});
    std::uint32_t index{};
    if (!freeSlots.empty()) {
      index = freeSlots.back();
      freeSlots.pop_back();
    } else {
      index = static_cast<std::uint32_t>(slots.size());
      slots.emplace_back();
    }
    Slot &slot   = slots[index];
    slot.kind    = kind;
    slot.live    = true;
    slot.payload = std::move(payload);
    ++liveSlots;
    if (owner)
      for (auto &entry : stack)
        if (entry.serial == *owner) entry.handles.push_back(index);
    return packHandle(tag, slot.generation, index);
  }

  void retire(const std::uint32_t index, const SlotEnd how) {
    Slot &slot = slots[index];
    if (!slot.live) return;
    slot.live    = false;
    slot.lastEnd = how;
    slot.payload = std::monostate{};
    slot.generation =
        static_cast<std::uint32_t>((slot.generation + 1) & kGenerationMask);
    if (slot.generation == 0) slot.generation = 1;
    --liveSlots;
    freeSlots.push_back(index);
  }

  [[nodiscard]] Result<Slot *> find(const std::uint64_t bits,
                                    const HandleKind kind) {
    const auto handle = unpackHandle(bits);
    if (handle.context != tag || handle.slot >= slots.size())
      return std::unexpected(
          fault(FaultKind::InvalidHandle, "the handle is not this context's"));
    Slot &slot = slots[handle.slot];
    if (slot.kind != kind && slot.live && slot.generation == handle.generation)
      return std::unexpected(
          fault(FaultKind::InvalidHandle, "the handle is of another kind"));
    if (!slot.live || slot.generation != handle.generation) {
      const auto previous =
          static_cast<std::uint32_t>((handle.generation + 1) & kGenerationMask);
      if (!slot.live && slot.lastEnd == SlotEnd::Released &&
          previous == slot.generation)
        return std::unexpected(
            fault(FaultKind::InvalidHandle, "the handle was already released"));
      return std::unexpected(fault(FaultKind::Stale, "the handle is stale"));
    }
    if (slot.kind != kind)
      return std::unexpected(
          fault(FaultKind::InvalidHandle, "the handle is of another kind"));
    return &slot;
  }

  template <class Record>
  [[nodiscard]] Result<Record *> record(const std::uint64_t bits,
                                        const HandleKind kind) {
    auto slot = find(bits, kind);
    if (!slot) return std::unexpected(std::move(slot.error()));
    return &std::get<Record>((*slot)->payload);
  }

  [[nodiscard]] Result<CellRecord *>
  cellRecord(const std::uint64_t bits,
             const HandleKind kind = HandleKind::Cell) {
    auto found = record<CellRecord>(bits, kind);
    if (!found) return found;
    if (!arena().witnessHolds((*found)->cell, (*found)->epoch))
      return std::unexpected(
          fault(FaultKind::Stale, "the cell the handle named was released"));
    return found;
  }

  template <class H = CellHandle>
  [[nodiscard]] Result<H> issueCell(const CellRef cell,
                                    const std::optional<std::uint64_t> scope,
                                    OriginRef origin = {}) {
    const auto epoch = arena().epochOfCell(cell);
    if (!epoch)
      return std::unexpected(
          fault(FaultKind::InvalidHandle,
                "the arena holds no cell " + std::to_string(cell)));
    auto bits = issue(std::is_same_v<H, LazyHandle> ? HandleKind::Lazy
                                                    : HandleKind::Cell,
                      CellRecord{.cell   = cell,
                                 .epoch  = *epoch,
                                 .scope  = scope,
                                 .origin = std::move(origin)},
                      scope);
    if (!bits) return std::unexpected(std::move(bits.error()));
    return Context::handleOf<H>(*bits);
  }

  // -- lazy values (ext.lazy, extensions §18.8) -------------------------------

  /// The lazy value @p cell is, or is a variable bound to, while its body has
  /// not run.
  [[nodiscard]] std::optional<CellRef> unevaluated(const CellRef cell) {
    if (!core().thunkDimension()) return std::nullopt;
    const auto lazy = vm().lazyCell(core().vlog().deref(cell));
    if (!lazy || lazy->done()) return std::nullopt;
    return lazy->cell;
  }

  /// Whether a part of the term @p cell is not evaluated yet.
  [[nodiscard]] bool holdsUnevaluated(const CellRef cell) {
    const auto vlog = core().vlog();
    std::vector<CellRef> pending{cell};
    std::unordered_set<CellRef> seen;
    while (!pending.empty()) {
      const CellRef part = vlog.deref(pending.back());
      pending.pop_back();
      if (!seen.insert(part).second) continue;
      arena().consumeWork();
      if (unevaluated(part)) return true;
      if (isClosureValueRoot(core(), part)) continue;
      for (const CellRef argument : vlog.argumentsOf(part))
        pending.push_back(argument);
    }
    return false;
  }

  /// @p cell as a value that ends with @p scope: a LazyHandle while it is not
  /// evaluated, else a Reference to it, or to what it came to.
  [[nodiscard]] Result<OwnedValue>
  issuePart(const CellRef cell, const std::optional<std::uint64_t> scope,
            const OriginRef &origin) {
    if (const auto lazy = unevaluated(cell)) {
      auto handle = issueCell<LazyHandle>(*lazy, scope, origin);
      if (!handle) return std::unexpected(std::move(handle.error()));
      return own(*handle);
    }
    auto handle =
        issueCell(vm().settledValue(cell).value_or(cell), scope, origin);
    if (!handle) return std::unexpected(std::move(handle.error()));
    return own(Reference{*handle});
  }

  /// A cell of an answer from @p origin: with its lazy parts apart where the
  /// caller asked for them, and otherwise as a Reference to the cell itself.
  [[nodiscard]] Result<OwnedValue>
  issueAnswer(const CellRef cell, const std::optional<std::uint64_t> scope,
              const OriginRef &origin) {
    if (origin && origin->lazy) return issuePart(cell, scope, origin);
    auto handle = issueCell(cell, scope, origin);
    if (!handle) return std::unexpected(std::move(handle.error()));
    return own(Reference{*handle});
  }

  /// What the handles into an answer of @p callee keep, for a caller that asked
  /// for it in @p form; nothing where no part of the answer could need it.
  [[nodiscard]] static OriginRef
  originOf(const CallableRecord &callee,
           const std::shared_ptr<InstanceBody> &root,
           const AnswerEvaluation form) {
    if (form == AnswerEvaluation::Full && !callee.sandbox) return {};
    return std::make_shared<const AnswerOrigin>(
        AnswerOrigin{.instance = callee.instance,
                     .module   = callee.module,
                     .root     = root,
                     .sandbox  = callee.sandbox,
                     .blame    = callee.blame,
                     .lazy     = form == AnswerEvaluation::Lazy});
  }

  /// The cell and the origin of @p value when it is an actual that may have a
  /// part not evaluated yet: a LazyHandle, or a Reference into a lazy answer.
  struct MaybeLazy {
    CellRef cell;
    OriginRef origin;
  };
  [[nodiscard]] Result<std::optional<MaybeLazy>> maybeLazy(const Value &value) {
    if (const auto *lazy = std::get_if<LazyHandle>(&value)) {
      auto found = cellRecord(Context::bitsOf(*lazy), HandleKind::Lazy);
      if (!found) return std::unexpected(std::move(found.error()));
      return MaybeLazy{.cell = (*found)->cell, .origin = (*found)->origin};
    }
    if (const auto *reference = std::get_if<Reference>(&value)) {
      auto found = cellRecord(Context::bitsOf(reference->target));
      if (!found) return std::unexpected(std::move(found.error()));
      if ((*found)->origin && (*found)->origin->lazy)
        return MaybeLazy{.cell = (*found)->cell, .origin = (*found)->origin};
    }
    return std::nullopt;
  }

  /// Why @p value cannot go where nothing evaluates it, if it cannot.
  [[nodiscard]] std::optional<Fault>
  unevaluatedRefusal(const Value &value, const std::string_view what) {
    auto found = maybeLazy(value);
    if (!found) return std::move(found.error());
    if (!*found || !holdsUnevaluated((*found)->cell)) return std::nullopt;
    return refused(RefusalReason::WrongValueClass,
                   std::string{what} +
                       " takes an evaluated value, and this one has a part "
                       "that is not; forceDeep evaluates it");
  }

  /// Runs Force, or with @p deep ForceDeep, on @p cell as one call on the
  /// innermost entry (§7.5). What it came to ends with that entry, or, on a
  /// stream that backtracks, with the item it was forced under.
  [[nodiscard]] Invocation forceCell(const CellRef cell,
                                     const OriginRef &origin, const bool deep,
                                     const BudgetLimit &budget,
                                     const std::stop_token &cancel) {
    const auto root = origin ? origin->root : nullptr;
    const RootScope active{*this, root};
    CallableRecord body{.instance   = origin ? origin->instance : 0,
                        .module     = origin ? origin->module : cell,
                        .entry      = cell,
                        .convention = Convention::Frame,
                        .inputs     = {},
                        .outputs    = {},
                        .blame      = origin ? origin->blame : SymbolRef{},
                        .yield      = {},
                        .body       = {},
                        .sandbox    = origin ? origin->sandbox : nullptr};
    // Everything a lazy value came to may have lazy parts of its own.
    auto parts = originOf(body, root, AnswerEvaluation::Lazy);
    auto done  = runTrampoline(
        stack.back(), body, budget, cancel, {},
        [&] {
          Trampoline t;
          const CellRef subject =
              itemOperand(t, CellValue{CellReference{.cell = cell}});
          const CellRef mode =
              keep(t, arena().makeScalarCell(
                          static_cast<std::int64_t>(LazyMode::Propagate)));
          t.results.push_back(keep(t, arena().makeCell()));
          append(t, deep ? OpcodeKind::ForceDeep : OpcodeKind::Force,
                  {subject, mode}, t.results);
          t.halt = append(t, OpcodeKind::Halt, {}, {});
          return t;
        },
        Harvest::Parts, parts);
    if (auto *failed = std::get_if<Failed>(&done.outcome);
        failed != nullptr && failed->fault.kind == FaultKind::NoSolution)
      failed->fault.message = "the lazy value's body failed";
    claimParts(stack.back());
    return done;
  }

  /// The handles issued into @p entry since its last item end with that item
  /// where the entry is a stream that backtracks: its next pull releases what
  /// they name.
  void claimParts(Entry &entry) {
    if (!entry.stream) return;
    auto &stream = std::get<StreamRecord>(slots[*entry.stream].payload);
    if (stream.kind != StreamKind::Materialized)
      claimItemHandles(stream, entry);
  }

  /// Whether @p callee reads its formal @p at lazily (ResolvedLink::takesLazy).
  [[nodiscard]] bool takesLazy(const CallableRecord &callee,
                               const std::size_t at) {
    if (callee.convention == Convention::Closure)
      if (const auto closure = vm().closureDescriptor(callee.entry);
          closure &&
          std::ranges::any_of(closure->frameInputs, [](const auto &input) {
            return input.source == ClosureInputSource::AnswerMode;
          }))
        return true;
    const auto target = resolveCallTarget(vm(), *dims, callee.module,
                                          callee.blame.key, "a host's call");
    return target && target->takesLazy(at);
  }

  /// What is left of @p asked, a call's budget, once @p used of it is spent.
  [[nodiscard]] BudgetLimit remaining(const BudgetLimit &asked,
                                      const Usage &used) const {
    const auto left = [](const auto want, const auto root, const auto spent) {
      const auto whole = std::min<std::uint64_t>(want.value_or(root), root);
      return static_cast<typename decltype(want)::value_type>(
          whole - std::min<std::uint64_t>(whole, spent));
    };
    return {.fuel   = left(asked.fuel, limits.callMaxFuel, used.fuel),
            .cycles = left(asked.cycles, limits.callMaxCycles, used.cycles),
            .cells  = left(asked.cells, limits.callMaxCells, used.cells),
            .scratchBytes = left(asked.scratchBytes, limits.callMaxScratchBytes,
                                 used.scratchBytes),
            .activationDepth = asked.activationDepth};
  }

  static void add(Usage &total, const Usage &more) {
    total.fuel += more.fuel;
    total.cycles += more.cycles;
    total.cells += more.cells;
    total.scratchBytes += more.scratchBytes;
  }

  /// A call's actuals with each one the callee cannot take unevaluated
  /// evaluated in full, under the call's own budget (extensions §18.6).
  struct Evaluated {
    std::vector<Value> positional;
    std::vector<NamedArg> named;
    std::vector<OwnedValue> held; ///< what the new References are released by
    Usage usage;
    /// Why the call cannot go on: Cancelled or Failed.
    std::optional<CallOutcome> stopped;
  };
  [[nodiscard]] Evaluated evaluateActuals(const CallableRecord &callee,
                                          const CallRequest &request) {
    Evaluated out{
        .positional = {request.positional.begin(), request.positional.end()},
        .named      = {request.named.begin(), request.named.end()},
        .held       = {},
        .usage      = {},
        .stopped    = {}};
    const auto evaluate = [&](Value &value, const std::size_t at) {
      auto lazy = maybeLazy(value);
      if (!lazy) {
        out.stopped = Failed{std::move(lazy.error())};
        return;
      }
      if (!*lazy || !holdsUnevaluated((*lazy)->cell) || takesLazy(callee, at))
        return;
      // Nothing runs for a call that its actuals do not fit.
      if (callee.routine && out.held.empty())
        if (auto fits = matchActuals(*callee.routine, request); !fits) {
          out.stopped = Failed{std::move(fits.error())};
          return;
        }
      auto done =
          forceCell((*lazy)->cell, (*lazy)->origin, true,
                    remaining(request.budget, out.usage), request.cancellation);
      add(out.usage, done.usage);
      auto *returned = std::get_if<Returned>(&done.outcome);
      if (returned == nullptr) {
        out.stopped = std::move(done.outcome);
        return;
      }
      if (returned->values.size() > 1) {
        out.stopped = Failed{refused(RefusalReason::WrongValueClass,
                                     "a lazy actual came to several values")};
        return;
      }
      value = Absent{};
      if (returned->values.empty()) return;
      value = returned->values.front().view();
      out.held.push_back(std::move(returned->values.front()));
    };
    std::span<const FormalParameter> formals;
    if (callee.routine) formals = callee.routine->parameters;
    for (std::size_t at = 0; at < out.positional.size() && !out.stopped; ++at)
      evaluate(out.positional[at],
               formals.empty() ? at : std::min(at, formals.size() - 1));
    for (auto &arg : out.named) {
      if (out.stopped) break;
      const auto found =
          std::ranges::find(formals, std::optional<std::string>{arg.formal},
                            &FormalParameter::name);
      evaluate(arg.value, static_cast<std::size_t>(
                              std::ranges::distance(formals.begin(), found)));
    }
    return out;
  }

  // -- values ---------------------------------------------------------------

  [[nodiscard]] OwnedValue own(Value value, std::string text = {}) {
    auto storage   = std::make_unique<OwnedValue::Storage>();
    storage->text  = std::move(text);
    storage->value = std::move(value);
    if (std::holds_alternative<TextRef>(storage->value))
      storage->value = TextRef{storage->text};
    storage->owner = weak_from_this();
    return OwnedValue{std::move(storage)};
  }

  /// A CellValue as an OwnedValue, a cell as a handle that ends with
  /// @p scope (§7.3: a Reference outlives nothing).
  [[nodiscard]] Result<OwnedValue>
  fromCellValue(const CellValue &value,
                const std::optional<std::uint64_t> scope,
                const OriginRef &origin = {}) {
    return std::visit(
        [&](const auto &alternative) -> Result<OwnedValue> {
          using T = std::decay_t<decltype(alternative)>;
          if constexpr (std::is_same_v<T, std::string>)
            return own(TextRef{}, alternative);
          else if constexpr (std::is_same_v<T, CellReference>) {
            if (!arena().contains(alternative.cell)) return own(Absent{});
            return issueAnswer(alternative.cell, scope, origin);
          } else if constexpr (std::is_same_v<T, zigzag::vortex::Absent>)
            return own(Absent{});
          else
            return own(alternative);
        },
        value);
  }

  /// The one place a Value becomes a CellValue (§7.3). A lazy value is a
  /// reference to its cell; a caller that hands it to code which may not
  /// evaluate it asks unevaluatedRefusal first. Any other handle than a cell
  /// reference refuses: a nested stream would be a second LIFO entry.
  [[nodiscard]] Result<CellValue> toCellValue(const Value &value) {
    return std::visit(
        [&](const auto &alternative) -> Result<CellValue> {
          using T = std::decay_t<decltype(alternative)>;
          if constexpr (std::is_same_v<T, Absent>)
            return CellValue{zigzag::vortex::Absent{}};
          else if constexpr (std::is_same_v<T, TextRef>)
            return CellValue{std::string{alternative.utf8}};
          else if constexpr (std::is_same_v<T, double>) {
            if (xanadu::isSignallingNaN(alternative))
              return std::unexpected(refused(RefusalReason::WrongValueClass,
                                             "a signalling NaN is refused"));
            return CellValue{alternative};
          } else if constexpr (std::is_same_v<T, Reference>) {
            auto cell = cellRecord(Context::bitsOf(alternative.target));
            if (!cell) return std::unexpected(std::move(cell.error()));
            return CellValue{CellReference{.cell = (*cell)->cell}};
          } else if constexpr (std::is_same_v<T, LazyHandle>) {
            auto lazy =
                cellRecord(Context::bitsOf(alternative), HandleKind::Lazy);
            if (!lazy) return std::unexpected(std::move(lazy.error()));
            return CellValue{CellReference{.cell = (*lazy)->cell}};
          } else if constexpr (std::is_same_v<T, std::int64_t> ||
                               std::is_same_v<T, bool>)
            return CellValue{alternative};
          else
            return std::unexpected(
                refused(RefusalReason::WrongValueClass,
                        "a stream, callable or view handle is not a cell "
                        "value"));
        },
        value);
  }

  /// The origin of the cell @p value names, if it names one: a cell that holds
  /// the value goes on knowing it.
  [[nodiscard]] OriginRef originOfValue(const Value &value) {
    const auto *reference = std::get_if<Reference>(&value);
    const auto *lazy      = std::get_if<LazyHandle>(&value);
    if (reference == nullptr && lazy == nullptr) return {};
    const auto found =
        reference != nullptr
            ? cellRecord(Context::bitsOf(reference->target))
            : cellRecord(Context::bitsOf(*lazy), HandleKind::Lazy);
    return found ? (*found)->origin : OriginRef{};
  }

  /// Mints one cell holding @p value.
  [[nodiscard]] Result<CellRef> mintValue(const Value &value) {
    auto cellValue = toCellValue(value);
    if (!cellValue) return std::unexpected(std::move(cellValue.error()));
    return std::visit(
        [&](const auto &alternative) -> Result<CellRef> {
          using T = std::decay_t<decltype(alternative)>;
          if constexpr (std::is_same_v<T, std::string>)
            return arena().makeCell(std::string_view{alternative});
          else if constexpr (std::is_same_v<T, CellReference>)
            return makeReferenceCell(arena(), alternative);
          else if constexpr (std::is_same_v<T, zigzag::vortex::Absent>) {
            const CellRef cell = arena().makeCell();
            core().writeValue(cell, 0, std::nullopt, CellValue{alternative});
            return cell;
          } else
            return arena().makeScalarCell(alternative);
        },
        *cellValue);
  }

  // -- budgets (§7.8) ---------------------------------------------------------

  /// What a call saved and armed: the owner's limits, restored at exit, and
  /// the entry values usage is sampled against.
  struct Armed {
    std::uint32_t ceiling{};
    std::optional<std::size_t> scratchLimit;
    std::optional<std::size_t> fuel;
    FrameLimits frames;
    VortexVM::ClosureSpend spend;
    LogicalClosureLimits closureLimits;
    std::optional<std::size_t> fuelArmed;
    std::uint64_t cycles{};
    std::size_t cellsAtEntry{};
    std::size_t scratchAtEntry{};
    /// ext.sandbox: the state this call spends from, whether strict decoding
    /// was already on, and which dimensions the instance quota bound.
    SandboxState *sandbox{nullptr};
    bool strictOpcodes{false};
    std::optional<std::span<const std::string>> hostServices;
    QuotaBound quota;
  };

  /// ext.capabilities (extensions §5, OAF-36): re-derives
  /// `sandbox->profile.services` from the live grant table before every
  /// service check, instead of the list instantiate computed once. A grant
  /// revoked or expired since then drops out of the live set here, which is
  /// what makes the next `invoke`/`run`/`pull` (the only callers of
  /// `sandboxRefusal`) see the change (§5.2's "Revocation" and
  /// "Enforcement"). A no-op when this instance never had a capability
  /// grant.
  void refreshCapabilityServices(SandboxState &sandbox) const {
    if (!sandbox.capabilityGated) return;
    std::vector<std::string> live;
    for (const auto &[id, service] : sandbox.capabilityServiceGrants) {
      const auto grant = grants.find(id);
      if (grant != grants.end() && grantLive(grant->second))
        live.push_back(service);
    }
    std::ranges::sort(live);
    live.erase(std::ranges::unique(live).begin(), live.end());
    if (sandbox.baselineServices) {
      std::vector<std::string> baseline = *sandbox.baselineServices;
      std::ranges::sort(baseline);
      std::vector<std::string> intersected;
      std::ranges::set_intersection(baseline, live,
                                    std::back_inserter(intersected));
      sandbox.profile.services = std::move(intersected);
    } else {
      sandbox.profile.services = std::move(live);
    }
  }

  /// Why a call of a sandboxed instance cannot start: a service its code
  /// reaches is no longer listed, or a dimension of its quota is spent. Checked
  /// before arm() and before anything runs (§4.2).
  [[nodiscard]] std::optional<Fault> sandboxRefusal(SandboxState *sandbox,
                                                    const SymbolRef &blame) {
    if (sandbox == nullptr) return std::nullopt;
    refreshCapabilityServices(*sandbox);
    auto refusal = checkServices(*sandbox);
    if (!refusal) refusal = spentQuota(*sandbox);
    if (refusal) refusal->blame = blame;
    return refusal;
  }

  /// Arms one call's allowance. @p rootCycles replaces vortex.call.max_cycles
  /// as the root cycle allowance: a query pull's is the logic run's (§7.8).
  /// @p sandbox, for a call of a sandboxed instance, adds the instance's
  /// remaining quota to the allowances the call takes the smaller of, and
  /// turns strict opcode decoding on until restore() (§4.2).
  [[nodiscard]] Armed
  arm(const BudgetLimit &request, const Entry *scope,
      const std::optional<std::uint64_t> rootCycles = std::nullopt,
      SandboxState *sandbox                         = nullptr) {
    Armed armed{.ceiling        = arena().allocationLimit(),
                .scratchLimit   = arena().scratchLimit(),
                .fuel           = arena().workRemaining(),
                .frames         = vm().frameLimits(),
                .spend          = vm().closureSpend(),
                .closureLimits  = vm().closureLimits(),
                .fuelArmed      = {},
                .cycles         = {},
                .cellsAtEntry   = arena().cellCount(),
                .scratchAtEntry = arena().scratchBytes(),
                .sandbox        = sandbox,
                .strictOpcodes  = vm().strictOpcodes(),
                .hostServices   = {},
                .quota          = {}};
    const BudgetLimit inherited =
        scope != nullptr ? scope->remainder : BudgetLimit{};
    const BudgetLimit quota =
        sandbox != nullptr ? sandbox->remainder : BudgetLimit{};
    // What the call would have without the instance quota, to tell afterwards
    // whether a stop was the quota's.
    BudgetLimit without;
    std::optional<std::uint64_t> fuel =
        smaller(smaller(request.fuel, inherited.fuel),
                std::optional<std::uint64_t>{limits.callMaxFuel});
    if (armed.fuel) fuel = std::min<std::uint64_t>(*fuel, *armed.fuel);
    without.fuel    = fuel;
    fuel            = smaller(fuel, quota.fuel);
    armed.fuelArmed = static_cast<std::size_t>(*fuel);
    arena().restoreWorkRemaining(armed.fuelArmed);

    without.cells    = *smaller(smaller(request.cells, inherited.cells),
                                std::optional<std::uint32_t>{limits.callMaxCells});
    const auto cells = *smaller(without.cells, quota.cells);
    const std::uint64_t ceiling =
        std::min<std::uint64_t>(std::uint64_t{armed.ceiling},
                                armed.cellsAtEntry + std::uint64_t{cells});
    arena().setCellCeiling(static_cast<std::uint32_t>(ceiling));

    without.scratchBytes =
        *smaller(smaller(request.scratchBytes, inherited.scratchBytes),
                 std::optional<std::uint64_t>{limits.callMaxScratchBytes});
    const auto scratch = *smaller(without.scratchBytes, quota.scratchBytes);
    std::size_t scratchCeiling =
        armed.scratchAtEntry + static_cast<std::size_t>(scratch);
    if (armed.scratchLimit)
      scratchCeiling = std::min(scratchCeiling, *armed.scratchLimit);
    arena().setScratchLimit(scratchCeiling);

    FrameLimits frames = armed.frames;
    without.activationDepth =
        *smaller(smaller(request.activationDepth, inherited.activationDepth),
                 std::optional<std::uint32_t>{limits.callMaxDepth});
    frames.maxDepth = *smaller(without.activationDepth, quota.activationDepth);
    // A lifetime total the VM never decrements: the cell ceiling bounds the
    // backing cells, which are arena cells, so as a cap it would only make a
    // long-lived context fail for good (§7.8).
    frames.maxBackingCells = std::numeric_limits<std::size_t>::max();
    vm().setFrameLimits(frames);
    vm().beginProgram();

    without.cycles = *smaller(smaller(request.cycles, inherited.cycles),
                              std::optional<std::uint64_t>{
                                  rootCycles.value_or(limits.callMaxCycles)});
    armed.cycles   = *smaller(without.cycles, quota.cycles);
    if (sandbox != nullptr) {
      armed.quota = quotaBound(quota, without);
      vm().setStrictOpcodes(true);
      armed.hostServices =
          vm().setAllowedHostServices(effectiveServices(*sandbox));
    }
    return armed;
  }

  [[nodiscard]] Usage sample(const Armed &armed,
                             const std::uint64_t steps) const {
    Usage usage;
    const auto left = worker->arena.workRemaining();
    if (armed.fuelArmed && left)
      usage.fuel = *armed.fuelArmed - std::min(*armed.fuelArmed, *left);
    usage.cycles     = steps;
    const auto cells = worker->arena.cellCount();
    usage.cells      = static_cast<std::uint32_t>(
        cells > armed.cellsAtEntry ? cells - armed.cellsAtEntry : 0);
    const auto scratch = worker->arena.scratchBytes();
    usage.scratchBytes =
        scratch > armed.scratchAtEntry ? scratch - armed.scratchAtEntry : 0;
    return usage;
  }

  /// Puts the owner's limits back when the code between arm() and restore()
  /// throws, as a cell-ceiling or fuel stop in C++ minting does: without it
  /// the call's ceiling stays armed and every later mint of the context
  /// meets it (§7.8).
  struct Unwind {
    Impl &impl;
    const Armed &armed;
    Entry *scope;
    int pending{std::uncaught_exceptions()};
    Unwind(Impl &owner, const Armed &limits, Entry *entry) noexcept
        : impl(owner), armed(limits), scope(entry) {}
    Unwind(const Unwind &)            = delete;
    Unwind &operator=(const Unwind &) = delete;
    ~Unwind() {
      if (std::uncaught_exceptions() > pending)
        impl.restore(armed, impl.sample(armed, 0), scope);
    }
  };

  void restore(const Armed &armed, const Usage &usage, Entry *scope) {
    arena().setCellCeiling(armed.ceiling);
    arena().setScratchLimit(armed.scratchLimit);
    // Spent fuel is not refunded by rollback: the owner pays what was spent.
    if (armed.fuel)
      arena().restoreWorkRemaining(
          *armed.fuel - std::min<std::size_t>(*armed.fuel, usage.fuel));
    else
      arena().restoreWorkRemaining(std::nullopt);
    vm().setFrameLimits(armed.frames);
    vm().setClosureLimits(armed.closureLimits);
    vm().restoreClosureSpend(armed.spend);
    vm().setStrictOpcodes(armed.strictOpcodes);
    if (armed.sandbox != nullptr) {
      vm().setAllowedHostServices(armed.hostServices);
      spendQuota(armed.sandbox->remainder, usage);
    }
    if (scope == nullptr) return;
    const auto spend = [](std::optional<std::uint64_t> &left,
                          const std::uint64_t used) {
      if (left) *left -= std::min(*left, used);
    };
    spend(scope->remainder.fuel, usage.fuel);
    spend(scope->remainder.cycles, usage.cycles);
    spend(scope->remainder.scratchBytes, usage.scratchBytes);
    if (scope->remainder.cells)
      *scope->remainder.cells -= std::min(*scope->remainder.cells, usage.cells);
  }

  // -- LIFO entries (§7.5)
  // ------------------------------------------------------

  [[nodiscard]] Entry *entryOf(const std::uint64_t serial) {
    for (auto &entry : stack)
      if (entry.serial == serial) return &entry;
    return nullptr;
  }

  void poison() noexcept { poisoned = true; }

  /// Pops choice points down to @p base. A step that stops short leaves the
  /// VM and the arena disagreeing, which poisons the context.
  ///
  /// The VM pops a point only for its owner: a call's points belong to the
  /// pooled cursor that ran it, a detached evaluation's to no cursor. Each
  /// step names the top point's own owner, so the unwind reaches @p base
  /// whichever ran above it; the caller idles the cursors afterwards.
  void unwindTo(const std::size_t base) {
    const auto floor = vm().cutFloor();
    vm().setCutFloor(0);
    while (vm().choiceDepth() > base) {
      const auto owner = vm().choiceStack().back().cursor;
      // The owner's run is over, and a point may bring back a part of it. What
      // it left half done goes first: unwinding past the body of a lazy value
      // is not that body's failure, which some callers could not go back over.
      if (owner) vm().setCursorOpcode(*owner, std::nullopt);
      if (!vm().backtrack(owner)) break;
    }
    vm().setCutFloor(floor);
    if (vm().choiceDepth() != base) poison();
  }

  /// Cuts to @p base: writes stand, every mark above it is discarded.
  void commitTo(const std::size_t base) {
    const auto floor = vm().cutFloor();
    vm().setCutFloor(0);
    vm().cut(base);
    vm().setCutFloor(floor);
    if (vm().choiceDepth() != base) poison();
  }

  /// Clears a pooled cursor's program counter and every link on it but its
  /// d.cursors rank links: `Call` and the run leave a +d.stack link and an
  /// OpHandle value naming cells of the call (§7.14 call ends, step 2).
  void idleCursor(const CellRef cursor) {
    if (!arena().contains(cursor)) return;
    vm().setCursorOpcode(cursor, std::nullopt);
    const DimRef cursors = core().dims().cursors;
    std::vector<std::pair<DimRef, DimVector>> drop;
    for (const auto &link : arena().dimensionsOf(cursor)) {
      if (link.dim == cursors) continue;
      if (present(link.pos)) drop.emplace_back(link.dim, DimVector::POS);
      if (present(link.neg)) drop.emplace_back(link.dim, DimVector::NEG);
    }
    for (const auto &[dim, dir] : drop)
      zigzag::expectWritten(arena().unlink(cursor, dim, dir));
  }

  /// Unlinks every cursor spawned onto home +d.cursors after @p tail: the
  /// goal drivers' named cursors, which become garbage (§7.14, step 3).
  void dropForeignCursors(const CellRef tail) {
    if (!arena().contains(tail)) return;
    const DimRef cursors = core().dims().cursors;
    if (arena().linked(tail, cursors, DimVector::POS))
      zigzag::expectWritten(arena().unlink(tail, cursors, DimVector::POS));
  }

  [[nodiscard]] CellRef cursorTail() {
    return zigzag::rankTail(arena(), core().home(), core().dims().cursors);
  }

  void expireHandles(Entry &entry) {
    for (const auto index : entry.handles) retire(index, SlotEnd::Expired);
    entry.handles.clear();
  }

  /// Ends the top entry with @p how. Commit cuts to its base; Rollback
  /// backtracks to it, truncating every cell it minted. A stream entry is
  /// closed with Abandon.
  void endTop(const ScopeEnd how) {
    if (stack.back().stream) {
      closeTop(CloseMode::Abandon);
      return;
    }
    Entry &entry = stack.back();
    try {
      if (how == ScopeEnd::Commit) {
        commitTo(entry.base);
      } else {
        unwindTo(entry.base);
        vm().pruneAssemblyState();
      }
      idleCursor(entry.cursor);
    } catch (const std::exception &) {
      poison();
    }
    expireHandles(entry);
    stack.pop_back();
    try {
      settleStreamOwner();
    } catch (const std::exception &) {
      poison();
    }
  }

  [[nodiscard]] Result<void> endScope(const std::uint64_t serial,
                                      const ScopeEnd how) {
    std::size_t at = 0;
    for (; at < stack.size(); ++at)
      if (stack[at].serial == serial) break;
    if (at == stack.size()) return {}; // already ended, perhaps by an outer end
    if (poisoned)
      return std::unexpected(
          fault(FaultKind::InvalidState, "the context is poisoned"));
    // A Commit above an open stream would be undone by the stream's next
    // backtrack, so it is refused before any entry is touched (§7.5 rule 3).
    if (how == ScopeEnd::Commit)
      for (std::size_t below = 0; below < at; ++below)
        if (stack[below].stream)
          return std::unexpected(
              refused(RefusalReason::CommitAboveStream,
                      "a scope above an open stream ends only with Rollback"));
    // An entry above the target ends first: a stream with Abandon, a nested
    // scope with Rollback, because its owner never committed it.
    while (stack.size() > at + 1) endTop(ScopeEnd::Rollback);
    endTop(how);
    if (stack.empty()) maybeCollect(false);
    return {};
  }

  // -- retention (§7.14)
  // --------------------------------------------------------

  [[nodiscard]] std::uint32_t pinned() const noexcept {
    return regions.empty() ? 0 : regions.back().hi;
  }

  [[nodiscard]] std::uint32_t trigger() const {
    const auto floor = std::max(pinned(), worker->arena.identityFloor());
    return floor + kept + limits.abiReclaimCells;
  }

  /// Whether any live handle names the generation whose module is @p module:
  /// a snapshot that holds it, a symbol, an instance, a callable, a stream,
  /// or a ModuleHandle (§7.14).
  [[nodiscard]] bool
  named(const CellRef module,
        const std::optional<std::uint32_t> except = {}) const {
    for (std::uint32_t index = 0; index < slots.size(); ++index) {
      const Slot &slot = slots[index];
      if (!slot.live || (except && *except == index)) continue;
      const bool names = std::visit(
          [&](const auto &record) {
            using T = std::decay_t<decltype(record)>;
            if constexpr (std::is_same_v<T, SetRef>)
              return std::ranges::any_of(record->modules,
                                         [&](const SetEntry &entry) {
                                           return entry.module == module;
                                         });
            else if constexpr (std::is_same_v<T, SymbolRecord>)
              return record.set->modules[record.module].module == module;
            else if constexpr (std::is_same_v<T, InstanceRecord>)
              return std::ranges::any_of(
                  record.body->closure,
                  [&](const auto &body) { return body->module == module; });
            else if constexpr (std::is_same_v<T, CallableRecord>)
              return record.module == module;
            else if constexpr (std::is_same_v<T, StreamRecord>)
              return record.callee.module == module;
            else if constexpr (std::is_same_v<T, ModuleRecord>)
              return record.module == module;
            else
              return false;
          },
          slot.payload);
      if (names) return true;
    }
    return false;
  }

  /// Pops publication regions from the top while every generation of the
  /// top one is retired and nothing names it; the next collection then frees
  /// their cells, and their write ranges go with them. True when one popped.
  bool popRegions() {
    bool popped = false;
    while (regions.size() > 1) {
      const Region &top = regions.back();
      const bool free   = std::ranges::all_of(top.modules, [&](CellRef module) {
        const auto generation =
            std::ranges::find(generations, module, &Generation::module);
        return generation != generations.end() && generation->retired &&
               !named(module);
      });
      if (!free) break;
      for (const CellRef module : top.modules) {
        std::erase_if(generations, [&](const Generation &generation) {
          return generation.module == module;
        });
        for (LeftCode &left : leftCode)
          if (left.module == module) left.module.reset();
      }
      regions.pop_back();
      popped = true;
    }
    return popped;
  }

  /// Every cell a CellRef field of the registry holds above the floor, so a
  /// collection keeps it and the registry can follow its move.
  void forEachRegistryCell(const std::function<void(CellRef &)> &visit) {
    std::unordered_set<const InstanceBody *> bodies;
    const auto body = [&](const std::shared_ptr<InstanceBody> &held) {
      if (!held) return;
      for (const auto &member : held->closure) {
        if (!bodies.insert(member.get()).second) continue;
        if (member->image) visit(*member->image);
        for (auto &[symbol, exported] : member->exports) {
          if (exported.entry) visit(*exported.entry);
          if (exported.yield) {
            visit(exported.yield->halt);
            if (exported.yield->out) visit(*exported.yield->out);
          }
          for (auto &output : exported.outputs) visit(output);
        }
        for (auto &cell : member->imageCells) visit(cell);
        for (auto &cell : member->predicates) visit(cell);
        for (auto &[key, frame] : member->predicateFrames) visit(frame);
      }
    };
    const auto callable = [&](CallableRecord &record) {
      if (!record.body || !record.body->image) return;
      visit(record.entry);
      for (auto &cell : record.inputs) visit(cell);
      for (auto &cell : record.outputs) visit(cell);
      if (record.yield) {
        visit(record.yield->halt);
        if (record.yield->out) visit(*record.yield->out);
      }
    };
    for (auto &slot : slots) {
      if (!slot.live) continue;
      if (auto *instance = std::get_if<InstanceRecord>(&slot.payload))
        body(instance->body);
      else if (auto *record = std::get_if<CallableRecord>(&slot.payload))
        callable(*record);
      else if (auto *module = std::get_if<ModuleRecord>(&slot.payload)) {
        if (module->published) continue;
        visit(module->module);
        for (auto &cell : module->cells) visit(cell);
      }
    }
  }

  /// Collects when no entry is open and the arena has grown past the
  /// trigger, or always when @p force. A declined collection is counted and
  /// never an error to the caller. True when it collected.
  bool maybeCollect(const bool force) {
    if (!stack.empty() || poisoned || hostUsesArena) return false;
    popRegions();
    if (!force && arena().cellCount() < trigger()) return false;
    std::vector<CellRef> roots;
    std::vector<std::uint32_t> rooted;
    for (std::uint32_t index = 0; index < slots.size(); ++index) {
      const Slot &slot = slots[index];
      if (!slot.live) continue;
      if (const auto *cell = std::get_if<CellRecord>(&slot.payload)) {
        if (cell->scope) continue;
        if (!arena().witnessHolds(cell->cell, cell->epoch)) continue;
        roots.push_back(cell->cell);
        rooted.push_back(index);
      }
    }
    forEachRegistryCell([&](CellRef &cell) {
      if (arena().contains(cell)) roots.push_back(cell);
    });
    const auto noNames = [](CellRef,
                            gleditor::cpp26::function_ref<void(CellRef)>) {};
    try {
      auto done = reclaimRoots(vm().core(), &vm(),
                               {.pinned  = pinned(),
                                .roots   = roots,
                                .namedBy = noNames,
                                .options = {.olderLinksOwned = true}});
      if (!done) {
        if (done.error().reason == ReclaimRefusal::MarksOutstanding)
          return false;
        ++declines;
        lastDecline = done.error().reason == ReclaimRefusal::Unmovable
                          ? CollectionDecline::Unmovable
                          : CollectionDecline::LinkedFromOlderCell;
        // The next try comes after another vortex.abi.reclaim_cells cells.
        const auto floor = std::max(pinned(), arena().identityFloor());
        kept             = static_cast<std::uint32_t>(arena().cellCount()) -
               std::min<std::uint32_t>(
                   floor, static_cast<std::uint32_t>(arena().cellCount()));
        return false;
      }
      ++collections;
      linksChanged();
      for (const auto index : rooted) {
        auto &cell = std::get<CellRecord>(slots[index].payload);
        if (!done->renamed(cell.cell)) continue;
        cell.cell  = done->to(cell.cell);
        cell.epoch = arena().epochOfCell(cell.cell).value_or(cell.epoch);
      }
      forEachRegistryCell([&](CellRef &cell) { cell = done->to(cell); });
      moveLeftCode(*done);
      for (auto &slot : slots)
        if (auto *module = std::get_if<ModuleRecord>(&slot.payload);
            module != nullptr && slot.live && !module->published)
          std::ranges::sort(module->cells);
      kept = static_cast<std::uint32_t>(arena().cellCount()) -
             done->reclaimed.floor;
      // The rekey cleared the stream owner, and no stream entry is open.
      return true;
    } catch (const std::exception &) {
      poison();
      return false;
    }
  }

  // -- module sets (§6.7) -----------------------------------------------------

  [[nodiscard]] SetRef snapshot() {
    auto set = std::make_shared<SetSnapshot>();
    for (const CellRef module :
         rankAfter(arena(), core().home(), core().dims().stdlib)) {
      // A module with no id row is not a module of this ABI (a library
      // store's, linked as it is); it has no id to be addressed by.
      const auto id = recordedModuleId(core(), *dims, module);
      if (!id) continue;
      SetEntry entry{.module    = module,
                     .id        = *id,
                     .path      = arena().textOf(module),
                     .installer = stdlib().isInstallerModule(module)};
      const auto index = set->modules.size();
      set->byId.try_emplace(entry.id, index);
      set->byPath.insert_or_assign(entry.path, index);
      set->modules.push_back(std::move(entry));
    }
    return set;
  }

  [[nodiscard]] Result<SetRef> setOf(const std::uint64_t bits) {
    auto found = record<SetRef>(bits, HandleKind::ModuleSet);
    if (!found) return std::unexpected(std::move(found.error()));
    return **found;
  }

  // -- calls (§7.6)
  // -------------------------------------------------------------

  // -- the write scan (§6.4) -------------------------------------------------

  [[nodiscard]] ScanPosition scanPosition() const {
    return {.trail   = static_cast<std::uint32_t>(worker->arena.trailSize()),
            .shadows = static_cast<std::uint32_t>(worker->arena.shadowCount())};
  }

  /// The generation whose write range holds @p cell, if any: a generation
  /// this context published, then a base-resident one of its ContextBase.
  [[nodiscard]] std::optional<std::pair<CellRef, ModuleId>>
  publishedOwner(const CellRef cell) {
    for (const auto &generation : generations)
      if (std::ranges::binary_search(generation.cells, cell))
        return std::pair{generation.module, generation.id};
    if (!isEphemeral(cell) && base != nullptr && base->manifold != nullptr)
      if (const auto *ranges = baseRanges())
        for (const auto &[module, id, cells] : ranges->modules)
          if (std::ranges::binary_search(cells, cell))
            return std::pair{module, id};
    return std::nullopt;
  }

  /// The per-base ranges, built on first use under the Runtime's once flag.
  [[nodiscard]] const BaseRanges *baseRanges();

  /// The first write since @p from to a cell of a published generation, as
  /// the PublishedWrite fault, built on the failure path only, before the
  /// rollback erases the evidence. A trail entry is named by its birthOp,
  /// which is the base ref for a shadow slot; a dense number is never
  /// compared.
  [[nodiscard]] std::optional<Fault>
  scanWrites(const ScanPosition from,
             std::span<const std::optional<CellRef>> actuals) {
    std::optional<CellRef> hit;
    std::optional<std::pair<CellRef, ModuleId>> owner;
    std::optional<WriteVia> via;
    for (const auto &entry : arena().trailSince(from.trail)) {
      const CellRef name = entry.saved.birthOp;
      if (auto found = publishedOwner(name)) {
        hit   = name;
        owner = std::move(found);
        if (const auto now = arena().slot(name)) {
          if (now->valueKind != entry.saved.valueKind ||
              now->valueBits != entry.saved.valueBits)
            via = WriteVia::Value;
          else if (now->linkCount != entry.saved.linkCount)
            via = WriteVia::Link;
          else if (now->spanCount != entry.saved.spanCount)
            via = WriteVia::Content;
        }
        break;
      }
    }
    if (!hit) {
      const auto shadows = arena().shadowOrder();
      for (std::size_t at = from.shadows; at < shadows.size(); ++at)
        if (auto found = publishedOwner(shadows[at])) {
          hit   = shadows[at];
          owner = std::move(found);
          break;
        }
    }
    if (!hit) return std::nullopt;
    WriteDetail detail{.ordinal = {}, .via = via, .actual = {}};
    for (std::size_t at = 0; at < actuals.size(); ++at)
      if (actuals[at] && publishedOwner(*actuals[at])) {
        detail.actual = static_cast<std::uint32_t>(at);
        break;
      }
    std::optional<SymbolRef> blame;
    blameFor(owner->first, owner->second, *hit, detail, blame);
    Fault out{.kind    = FaultKind::PublishedWrite,
              .detail  = detail,
              .blame   = std::move(blame),
              .source  = {},
              .message = "the call wrote cell " + std::to_string(*hit) +
                         " of published module " + owner->second.hex(),
              .cause = {}};
    return out;
  }

  /// The ordinal of @p cell in its generation's visit order and the export
  /// whose entry closure first reaches it.
  void blameFor(const CellRef module, const ModuleId &id, const CellRef cell,
                WriteDetail &detail, std::optional<SymbolRef> &blame) {
    const auto dims = dimensionRank(core());
    const ClosureWalkRequest request{
        .module     = module,
        .home       = core().home(),
        .dimensions = dims,
        .maxCells   = limits.closureCellsFor(arena().textOf(module))};
    if (const auto closure = walkModuleClosure(arena(), nullptr, request)) {
      const auto at = std::ranges::find(closure->digestSet, cell);
      if (at != closure->digestSet.end())
        detail.ordinal = static_cast<std::uint32_t>(
            std::distance(closure->digestSet.begin(), at));
    }
    for (const CellRef symbol :
         rankAfter(arena(), module, core().dims().symbols)) {
      const std::array<CellRef, 1> roots{symbol};
      const auto reached = walkPartialClosure(arena(), nullptr, request, roots);
      if (reached && std::ranges::find(*reached, cell) != reached->end()) {
        blame = SymbolRef{.module = id, .key = arena().textOf(symbol)};
        return;
      }
    }
    blame = SymbolRef{.module = id, .key = std::string{}};
  }

  // -- calls (§7.6)
  // -------------------------------------------------------------

  /// The cells a call's Reference actuals name, for WriteDetail::actual.
  [[nodiscard]] static std::vector<std::optional<CellRef>>
  actualCells(const std::vector<CellValue> &args) {
    std::vector<std::optional<CellRef>> out;
    for (const auto &arg : args)
      if (const auto *ref = std::get_if<CellReference>(&arg))
        out.push_back(ref->cell);
      else
        out.push_back(std::nullopt);
    return out;
  }

  [[nodiscard]] Invocation invoke(Entry &scope, const CallableRecord &callee,
                                  const std::vector<CellValue> &args,
                                  const CallRequest &request,
                                  const OriginRef &origin) {
    if (auto refusal = sandboxRefusal(callee.sandbox.get(), callee.blame))
      return Invocation{.outcome = Failed{std::move(*refusal)}, .usage = {}};
    const CellRef cursor = pool[stack.size()];
    Armed armed =
        arm(request.budget, &scope, std::nullopt, callee.sandbox.get());
    const ScanPosition from  = scanPosition();
    const std::size_t base   = vm().choiceDepth();
    const CellRef tail       = cursorTail();
    const auto outerFloor    = vm().cutFloor();
    const auto cyclesAtEntry = vm().totalCycles();
    std::uint64_t steps      = 0;
    bool kept                = false;
    bool entered             = false;
    CallOutcome outcome{Cancelled{}};
    std::vector<CellValue> results;
    try {
      vm().pushChoicePoint(cursor, stdlib().goalSentinelOp().value());
      entered = true;
      // A barrier-0 Cut in the callee cannot pop below the call's sentinel.
      vm().setCutFloor(vm().choiceDepth());
      vm().setStreamOwner(cursor);
      if (callee.convention == Convention::Host) {
        auto ran = stdlib().runHostRoutine(callee.entry, args);
        steps    = vm().totalCycles() - cyclesAtEntry;
        if (ran) {
          results = std::move(*ran);
          kept    = true;
        } else if (ran.error() == HostRoutineRefusal::NoResult) {
          outcome = Failed{
              fault(FaultKind::NoSolution, "the routine produced no result")};
        } else {
          outcome = Failed{fault(FaultKind::Internal,
                                 "a Host export names no native routine")};
        }
      } else {
        // A wing routine with no image is an installer's, run in place.
        if (!callee.body) stdlib().noteRanInPlace();
        for (std::size_t i = 0; i < args.size(); ++i)
          core().writeValue(callee.inputs[i], 0, std::nullopt, args[i]);
        if (callee.yield) {
          // A generator runs nothing until its first pull: the call's entry
          // becomes the stream's (§7.5 rule 2).
          vm().setCutFloor(outerFloor);
          restore(armed, sample(armed, 0), &scope);
          // The cursor is positioned at the first pull: a pooled cursor
          // parked off a Halt would stop every other cursor's step while it
          // owns the stream tables (VortexVM::setStreamOwner).
          return openStream(scope, StreamRecord{.kind   = StreamKind::Generator,
                                                .callee = callee,
                                                .base   = base,
                                                .scan   = from,
                                                .cursorTail = tail,
                                                .actuals    = actualCells(args),
                                                .resume = stdlib().goalFailOp(),
                                                .start  = callee.entry,
                                                .origin = origin});
        }
        vm().setCursorOpcode(cursor, callee.entry);
        const auto run =
            vm().run(cursor, static_cast<std::size_t>(armed.cycles),
                     request.cancellation);
        steps = run.steps;
        if (run.stopped) {
          outcome = Cancelled{};
        } else if (!run.success) {
          outcome = Failed{runFault(run)};
        } else if (vm().getCursorOpcode(cursor) == stdlib().goalSentinelOp()) {
          outcome = Failed{
              fault(FaultKind::NoSolution, "the call ended on its sentinel")};
        } else {
          for (const CellRef out : callee.outputs)
            results.push_back(core().render(out).value_or(
                CellValue{zigzag::vortex::Absent{}}));
          kept = true;
        }
      }
      if (kept)
        if (auto written = scanWrites(from, actualCells(args))) {
          outcome = Failed{std::move(*written)};
          kept    = false;
        }
    } catch (const std::exception &error) {
      outcome = Failed{internalFault(error)};
      kept    = false;
    }
    const Usage usage = sample(armed, steps);
    if (kept) {
      Returned returned;
      for (const auto &value : results) {
        auto owned = fromCellValue(value, scope.serial, origin);
        if (!owned) {
          outcome = Failed{std::move(owned.error())};
          kept    = false;
          break;
        }
        returned.values.push_back(std::move(*owned));
      }
      if (kept) outcome = std::move(returned);
    }
    if (auto *failed = std::get_if<Failed>(&outcome); failed != nullptr) {
      if (!failed->fault.blame) failed->fault.blame = callee.blame;
      noteQuota(failed->fault, armed.quota);
    }
    try {
      vm().setCutFloor(0);
      if (entered) {
        if (kept) {
          commitTo(base);
        } else {
          unwindTo(base);
          vm().pruneAssemblyState();
        }
      }
      idleCursor(cursor);
      dropForeignCursors(tail);
      settleStreamOwner();
      vm().setCutFloor(outerFloor);
    } catch (const std::exception &) {
      poison();
    }
    restore(armed, usage, &scope);
    return Invocation{.outcome = std::move(outcome), .usage = usage};
  }

  /// A frame or closure export's entry and descriptor (§9.1 forms A and D):
  /// what bind and createCallable call through.
  struct SharedEntry {
    Convention convention{Convention::Frame};
    CellRef entry;
    RoutineDescriptor routine;
    SymbolKind kind{SymbolKind::Routine};
  };
  [[nodiscard]] Result<SharedEntry> sharedCallable(const SetRef &set,
                                                   const std::size_t module,
                                                   const CellRef symbol,
                                                   const ExportKey &key,
                                                   const CellRef entry) {
    const SetEntry &owner = set->modules[module];
    auto info             = readModuleInfo(vm(), *dims, owner.module);
    if (!info) return std::unexpected(std::move(info.error()));
    const auto exported =
        std::ranges::find(info->exports, key, &ExportInfo::key);
    if (exported == info->exports.end())
      return std::unexpected(fault(FaultKind::MissingSymbol,
                                   owner.path + " exports no " + keyName(key)));
    if (exported->routine &&
        exported->routine->convention == CallConvention::InlineTemplate)
      return std::unexpected(
          fault(FaultKind::Unsupported,
                "export " + keyName(key) + " of " + owner.path +
                    " is an InlineTemplate: it has no runtime entry, and a "
                    "compiler expands it with expandTemplate"));
    if (!exported->routine ||
        exported->routine->convention != CallConvention::FrameRoutine)
      return std::unexpected(
          fault(FaultKind::Unsupported,
                "export " + keyName(key) + " of " + owner.path +
                    " has no routine entry; GraphEntry, PredicateSet, View "
                    "and Data are entered with run, query and readExport"));
    const CellRef descriptor =
        signatureDescriptor(core(), *dims, symbol).value_or(entry);
    SharedEntry out{.convention = vm().frameDescriptor(descriptor)
                                      ? Convention::Frame
                                      : Convention::Closure,
                    .entry      = descriptor,
                    .routine    = *exported->routine,
                    .kind       = exported->kind};
    return out;
  }

  // -- trampolines (§7.6)
  // ------------------------------------------------------

  /// What a call built in its own cell range: the op it starts at, the Halt
  /// it ends on (none for a GraphEntry, which ends on any Halt of its own or
  /// off the graph), the result slots it reads, and every cell, which the
  /// call end forgets as table keys (§7.14).
  struct Trampoline {
    CellRef entry;
    std::optional<CellRef> halt;
    std::vector<CellRef> results;
    std::vector<CellRef> cells;
    std::optional<CellRef> tail;
  };

  CellRef keep(Trampoline &t, const CellRef cell) {
    t.cells.push_back(cell);
    return cell;
  }

  /// Appends one op to @p t's chain on +d.spin.
  CellRef append(Trampoline &t, const OpcodeKind kind,
                 const std::vector<CellRef> &inputs,
                 const std::vector<CellRef> &outputs) {
    const CellRef op = keep(t, vm().mintOpcode(kind, "#ABI"));
    for (const CellRef input : inputs) core().bindInput(op, input);
    for (const CellRef output : outputs) core().bindOutput(op, output);
    if (t.tail)
      zigzag::expectWritten(
          arena().link(*t.tail, core().dims().spin, DimVector::POS, op));
    else
      t.entry = op;
    t.tail = op;
    return op;
  }

  /// A cell holding @p value (§7.3's conversion, cell side).
  [[nodiscard]] CellRef mintCellValue(const CellValue &value) {
    return std::visit(
        [&](const auto &alternative) -> CellRef {
          using T = std::decay_t<decltype(alternative)>;
          if constexpr (std::is_same_v<T, std::string>)
            return arena().makeCell(std::string_view{alternative});
          else if constexpr (std::is_same_v<T, CellReference>)
            return makeReferenceCell(arena(), alternative);
          else if constexpr (std::is_same_v<T, zigzag::vortex::Absent>) {
            const CellRef cell = arena().makeCell();
            core().writeValue(cell, 0, std::nullopt, CellValue{alternative});
            return cell;
          } else
            return arena().makeScalarCell(alternative);
        },
        value);
  }

  /// An operand that resolves to @p value as a cell: a fresh cell holding a
  /// scalar or text, or for a reference the register CellOfReference points
  /// at the referenced cell, so the callee receives that cell itself.
  CellRef itemOperand(Trampoline &t, const CellValue &value) {
    if (const auto *reference = std::get_if<CellReference>(&value)) {
      const auto holder = core().makeReference(reference->cell);
      if (!holder)
        throw std::runtime_error("the actual names a cell the arena lacks");
      keep(t, *holder);
      const CellRef slot = keep(t, arena().makeCell());
      append(t, OpcodeKind::CellOfReference, {*holder}, {slot});
      return slot;
    }
    return keep(t, mintCellValue(value));
  }

  /// The operand for one port (§7.6): one value as itself, which a Stream
  /// port takes as a one-item stream; none as an empty stream, which a Cell
  /// port reads as no cell; several (a Variadic formal) as a stream of them.
  CellRef portOperand(Trampoline &t, const std::vector<CellValue> &values) {
    if (values.size() == 1) return itemOperand(t, values.front());
    std::vector<CellRef> items;
    for (const auto &value : values) items.push_back(itemOperand(t, value));
    const CellRef slot = keep(t, arena().makeCell());
    append(t, OpcodeKind::StreamClear, {}, {slot});
    if (!items.empty()) append(t, OpcodeKind::StreamAppend, items, {slot});
    return slot;
  }

  /// The values each formal of @p routine receives, after the positional
  /// and named actuals are matched and checked, before any cell is written
  /// (§7.6). An Absent actual to an Optional or Variadic formal is no actual.
  struct Actuals {
    std::vector<std::vector<CellValue>> perFormal;
    std::vector<bool> supplied;
  };
  [[nodiscard]] Result<Actuals> matchActuals(const RoutineDescriptor &routine,
                                             const CallRequest &request) {
    const auto &formals = routine.parameters;
    for (const auto &formal : formals)
      if (formal.cls == ParamClass::Groups)
        return std::unexpected(
            refused(RefusalReason::UnsupportedPort,
                    "a Groups port is not callable from a host (U-Q5)"));
    if (!request.named.empty() && routine.namedActuals == NamedActuals::Refuse)
      return std::unexpected(
          refused(RefusalReason::NamedActualRefused,
                  "the routine accepts positional actuals only"));
    Actuals out{.perFormal =
                    std::vector<std::vector<CellValue>>(formals.size()),
                .supplied = std::vector<bool>(formals.size(), false)};
    const auto give = [&](const std::size_t at,
                          const Value &value) -> std::optional<Fault> {
      if (classOf(value) == ValueClass::Absent) {
        if (formals[at].presence == Presence::Required)
          return refused(RefusalReason::PresenceMismatch,
                         "Absent is no actual for a Required formal");
        return std::nullopt;
      }
      auto converted = toCellValue(value);
      if (!converted) return std::move(converted.error());
      out.perFormal[at].push_back(std::move(*converted));
      out.supplied[at] = true;
      return std::nullopt;
    };
    std::size_t at = 0;
    for (const auto &value : request.positional) {
      while (at < formals.size() &&
             formals[at].presence != Presence::Variadic && out.supplied[at])
        ++at;
      if (at >= formals.size())
        return std::unexpected(refused(
            RefusalReason::ArityMismatch,
            "the routine takes at most " + std::to_string(formals.size()) +
                " actuals, not " + std::to_string(request.positional.size())));
      if (auto refusal = give(at, value)) return std::unexpected(*refusal);
      if (formals[at].presence != Presence::Variadic) ++at;
    }
    for (const auto &named : request.named) {
      const auto found = std::ranges::find_if(formals, [&](const auto &formal) {
        return formal.name && *formal.name == named.formal;
      });
      if (found == formals.end())
        return std::unexpected(
            refused(RefusalReason::ArityMismatch,
                    "the routine has no formal " + std::string{named.formal}));
      const auto index =
          static_cast<std::size_t>(std::distance(formals.begin(), found));
      if (out.supplied[index])
        return std::unexpected(
            refused(RefusalReason::ArityMismatch,
                    "formal " + std::string{named.formal} + " has an actual"));
      if (auto refusal = give(index, named.value))
        return std::unexpected(*refusal);
    }
    for (std::size_t i = 0; i < formals.size(); ++i)
      if (formals[i].presence == Presence::Required && !out.supplied[i])
        return std::unexpected(
            refused(RefusalReason::ArityMismatch,
                    "Required formal " + std::to_string(i) + " has no actual"));
    return out;
  }

  /// The values of @p value where a Stream formal takes a list: the elements
  /// of a cons list, or the one value anything else is. Structural nil is no
  /// values. This is the ABI's counterpart of the compilers' list marshalling,
  /// so a direct call reads a list the same way a language does. Only the
  /// initial value may stand for itself: once a cons is consumed, the list
  /// must end in structural nil, and an open or cyclic tail is refused.
  [[nodiscard]] std::optional<std::vector<CellValue>>
  streamItems(VortexCore &core, const CellRef cell) {
    auto vlog           = core.vlog();
    auto &arena         = core.arena();
    const auto at       = [&](const CellRef ref) { return vlog.deref(ref); };
    const auto improper = [] {
      return std::runtime_error(
          "a Stream formal's list does not end in structural nil");
    };
    std::vector<CellValue> items;
    std::unordered_set<CellRef> seen;
    CellRef cursor = at(cell);
    while (arena.contains(cursor)) {
      // Only a formal read lazily is given a list whose end is not evaluated,
      // and it takes the list as the one value it is.
      if (unevaluated(cursor)) return std::nullopt;
      if (vlog.isNil(cursor) || cursor == core.emptyListCell()) return items;
      const auto head = arena.linked(cursor, core.dims().grab, DimVector::POS);
      if (!head || arena.textOf(cursor) != ".") {
        if (!items.empty()) throw improper();
        items.push_back(CellReference{cursor});
        return items;
      }
      if (!seen.insert(cursor).second) throw improper();
      items.push_back(CellReference{at(*head)});
      const auto next = arena.linked(*head, core.dims().step, DimVector::POS);
      if (!next) throw improper();
      cursor = at(*next);
    }
    if (!items.empty()) throw improper();
    return std::nullopt;
  }

  /// One InvokeFrame naming the descriptor and one operand per argument
  /// port, its result slots fresh, then a Halt of its own.
  [[nodiscard]] Trampoline frameTrampoline(const CallableRecord &callee,
                                           const Actuals &actuals) {
    Trampoline t;
    const auto frame = vm().frameDescriptor(callee.entry);
    if (!frame) throw std::runtime_error(frame.error().message);
    std::vector<CellRef> inputs{callee.entry};
    for (std::size_t i = 0; i < frame->argumentPorts.size(); ++i) {
      const auto &given = actuals.perFormal[i];
      // A Stream formal takes a list's values. A host call passes one Value,
      // so a reference to a cons list (or structural nil) is expanded here
      // exactly as a language compiler marshals it; anything else is the one
      // value it is.
      if (frame->argumentPorts[i].kind == FramePortKind::Stream &&
          given.size() == 1) {
        if (const auto *ref = std::get_if<CellReference>(&given.front())) {
          if (auto items = streamItems(core(), ref->cell)) {
            inputs.push_back(portOperand(t, *items));
            continue;
          }
        }
      }
      inputs.push_back(portOperand(t, given));
    }
    for (std::size_t i = 0; i < frame->resultPorts.size(); ++i)
      t.results.push_back(keep(t, arena().makeCell()));
    append(t, OpcodeKind::InvokeFrame, inputs, t.results);
    t.halt = append(t, OpcodeKind::Halt, {}, {});
    return t;
  }

  /// An ApplyClosure over the callable's closure value, or over one a
  /// CreateClosure without captures makes first for a closure-described
  /// export: the closure's own mapping binds its context, capture and
  /// presence ports (§9.1). An actual after a formal with none goes by name.
  /// The mode operand asks for a lazy answer where @p answer does.
  [[nodiscard]] Trampoline closureTrampoline(const CallableRecord &callee,
                                             const Actuals &actuals,
                                             const AnswerEvaluation answer) {
    Trampoline t;
    const auto parsed = vm().closureDescriptor(callee.entry);
    if (!parsed || !parsed->frameDescriptor)
      throw std::runtime_error("the callee names no closure descriptor");
    const auto frame = vm().frameDescriptor(*parsed->frameDescriptor);
    if (!frame) throw std::runtime_error(frame.error().message);
    const CellRef handle = keep(t, arena().makeCell());
    if (callee.closure) {
      const auto holder = core().makeReference(*callee.closure);
      if (!holder) throw std::runtime_error("the closure value is gone");
      keep(t, *holder);
      append(t, OpcodeKind::CellOfReference, {*holder}, {handle});
    } else {
      append(t, OpcodeKind::CreateClosure, {callee.entry}, {handle});
    }
    const CellRef mode =
        keep(t, arena().makeScalarCell(
                    static_cast<std::int64_t>(ClosureCallMode::Explicit) |
                    (answer == AnswerEvaluation::Lazy ? callAnswerLazy
                                                      : std::int64_t{0})));
    const CellRef context = keep(t, arena().makeCell());
    append(t, OpcodeKind::StreamClear, {}, {context});
    std::vector<CellRef> pairs;
    bool gap            = false;
    const auto &formals = callee.routine->parameters;
    for (std::size_t k = 0; k < actuals.perFormal.size(); ++k) {
      if (!actuals.supplied[k]) {
        gap = true;
        continue;
      }
      const bool variadic = formals[k].presence == Presence::Variadic;
      const std::string name =
          gap && formals[k].name ? *formals[k].name : std::string{};
      if (gap && (name.empty() || variadic))
        throw std::runtime_error("an actual after an omitted formal needs "
                                 "the formal's name");
      // A variadic formal takes each value as one positional actual.
      if (variadic) {
        for (const auto &value : actuals.perFormal[k]) {
          pairs.push_back(keep(t, arena().makeCell(std::string_view{})));
          pairs.push_back(portOperand(t, {value}));
        }
        continue;
      }
      pairs.push_back(keep(t, arena().makeCell(std::string_view{name})));
      pairs.push_back(portOperand(t, actuals.perFormal[k]));
    }
    const CellRef count = keep(
        t, arena().makeScalarCell(static_cast<std::int64_t>(pairs.size() / 2)));
    std::vector<CellRef> inputs{handle, mode, context, count};
    inputs.insert(inputs.end(), pairs.begin(), pairs.end());
    for (std::size_t i = 0; i < frame->resultPorts.size(); ++i)
      t.results.push_back(keep(t, arena().makeCell()));
    append(t, OpcodeKind::ApplyClosure, inputs, t.results);
    t.halt = append(t, OpcodeKind::Halt, {}, {});
    return t;
  }

  /// RunCall on the fragment head with the actuals on an args rank, then
  /// RunResume into a fresh result slot, then a Halt (§7.6). Both fail
  /// targets are a Fail, which backtracks onto the call's sentinel.
  [[nodiscard]] Trampoline fragmentTrampoline(const CallableRecord &callee,
                                              const Actuals &actuals) {
    Trampoline t;
    const auto &dims   = core().dims();
    const CellRef args = keep(t, arena().makeCell());
    std::optional<CellRef> previous;
    for (const auto &values : actuals.perFormal) {
      const CellRef value = keep(
          t, mintCellValue(values.empty() ? CellValue{zigzag::vortex::Absent{}}
                                          : values.front()));
      zigzag::expectWritten(arena().link(previous.value_or(args),
                                         previous ? dims.step : dims.grab,
                                         DimVector::POS, value));
      previous = value;
    }
    const CellRef fail = keep(t, vm().mintOpcode(OpcodeKind::Fail, "#ABI"));
    append(t, OpcodeKind::RunCall,
           {callee.entry, *callee.entryDimension, fail, args}, {});
    t.results.push_back(keep(t, arena().makeCell()));
    append(t, OpcodeKind::RunResume, {callee.entry, fail}, t.results);
    t.halt = append(t, OpcodeKind::Halt, {}, {});
    return t;
  }

  /// What a successful trampoline run hands back: values for Returned, the
  /// cells of a materialized stream, a closure value, or every cell of the
  /// results with its lazy parts apart (forceCell).
  enum class Harvest : std::uint8_t { Returned, Materialized, Closure, Parts };

  /// Runs @p build's trampoline as one call above @p scope (§7.5, §7.6):
  /// its own sentinel, the arming and restoring of §7.8, the write scan, and
  /// the commit or unwind. A materialized result keeps the call's entry as
  /// a stream's instead of committing it.
  [[nodiscard]] Invocation
  runTrampoline(Entry &scope, const CallableRecord &callee,
                const BudgetLimit &budget, const std::stop_token &cancel,
                const std::vector<std::optional<CellRef>> &actuals,
                const std::function<Trampoline()> &build, const Harvest harvest,
                const OriginRef &origin            = {},
                std::optional<CellRef> *closureOut = nullptr) {
    if (auto refusal = sandboxRefusal(callee.sandbox.get(), callee.blame))
      return Invocation{.outcome = Failed{std::move(*refusal)}, .usage = {}};
    const CellRef cursor = pool[stack.size()];
    Armed armed = arm(budget, &scope, std::nullopt, callee.sandbox.get());
    const ScanPosition from = scanPosition();
    const std::size_t base  = vm().choiceDepth();
    const CellRef tail      = cursorTail();
    const auto outerFloor   = vm().cutFloor();
    std::uint64_t steps     = 0;
    bool kept               = false;
    bool entered            = false;
    CallOutcome outcome{Cancelled{}};
    Trampoline t;
    std::vector<CellRef> cells;
    try {
      vm().pushChoicePoint(cursor, stdlib().goalSentinelOp().value());
      entered = true;
      // A barrier-0 Cut in the callee cannot pop below the call's sentinel.
      vm().setCutFloor(vm().choiceDepth());
      vm().setStreamOwner(cursor);
      t = build();
      vm().setCursorOpcode(cursor, t.entry);
      const auto run =
          vm().run(cursor, static_cast<std::size_t>(armed.cycles), cancel);
      steps         = run.steps;
      const auto pc = vm().getCursorOpcode(cursor);
      if (run.stopped) {
        outcome = Cancelled{};
      } else if (!run.success) {
        outcome = Failed{runFault(run)};
      } else if (pc && *pc == stdlib().goalSentinelOp()) {
        outcome = Failed{
            fault(FaultKind::NoSolution, "the call ended on its sentinel")};
      } else if (t.halt && pc != t.halt) {
        outcome = Failed{
            fault(FaultKind::Internal, "the call stopped at an unexpected op")};
      } else {
        for (const CellRef slot : t.results) {
          const auto found = vm().resultCells(slot);
          cells.insert(cells.end(), found.begin(), found.end());
        }
        kept = true;
      }
      if (kept)
        if (auto written = scanWrites(from, actuals)) {
          outcome = Failed{std::move(*written)};
          kept    = false;
        }
    } catch (const std::exception &error) {
      outcome = Failed{internalFault(error)};
      kept    = false;
    }
    const Usage usage = sample(armed, steps);
    bool stream       = false;
    if (kept) {
      if (harvest == Harvest::Materialized) {
        stream = true;
      } else if (harvest == Harvest::Closure) {
        if (cells.size() != 1) {
          outcome = Failed{fault(FaultKind::Internal,
                                 "CreateClosure left no closure value")};
          kept    = false;
        } else if (closureOut != nullptr) {
          *closureOut = cells.front();
          outcome     = Returned{};
        }
      } else {
        auto returned = harvest == Harvest::Parts
                            ? partValues(cells, scope.serial, origin)
                            : returnedValues(callee, t, scope.serial, origin);
        if (!returned) {
          outcome = Failed{std::move(returned.error())};
          kept    = false;
        } else {
          outcome = std::move(*returned);
        }
      }
    }
    if (auto *failed = std::get_if<Failed>(&outcome); failed != nullptr) {
      if (!failed->fault.blame) failed->fault.blame = callee.blame;
      noteQuota(failed->fault, armed.quota);
    }
    try {
      vm().setCutFloor(0);
      if (entered && !stream) {
        if (kept) {
          commitTo(base);
          vm().forgetCells(t.cells);
        } else {
          unwindTo(base);
          vm().pruneAssemblyState();
        }
      }
      idleCursor(cursor);
      if (stream)
        vm().forgetCells(t.cells);
      else
        dropForeignCursors(tail);
      // A materialized stream is not an entry yet, so the owner settles to
      // the entries below it; openStream settles again once it is one.
      settleStreamOwner();
      vm().setCutFloor(outerFloor);
    } catch (const std::exception &) {
      poison();
    }
    restore(armed, usage, &scope);
    if (!stream)
      return Invocation{.outcome = std::move(outcome), .usage = usage};
    auto opened =
        openStream(scope, StreamRecord{.kind       = StreamKind::Materialized,
                                       .callee     = callee,
                                       .base       = base,
                                       .scan       = from,
                                       .cursorTail = tail,
                                       .actuals    = actuals,
                                       .items      = std::move(cells),
                                       .origin     = origin});
    opened.usage = usage;
    return opened;
  }

  /// The values of a returning frame or fragment, by its result ports: a
  /// frame result cell as a Reference to it (the callee's cell, whose
  /// identity a frontend may rely on), a fragment's as the value RunResume
  /// wrote. An empty ExactlyOne result is Absent; an empty ZeroOrOne is no
  /// value (§7.6).
  [[nodiscard]] Result<Returned> returnedValues(const CallableRecord &callee,
                                                const Trampoline &t,
                                                const std::uint64_t scope,
                                                const OriginRef &origin) {
    Returned out;
    for (std::size_t i = 0; i < t.results.size(); ++i) {
      const auto arity = callee.routine && i < callee.routine->results.size()
                             ? callee.routine->results[i].arity
                             : ResultArity::ExactlyOne;
      if (callee.convention == Convention::Fragment) {
        auto value =
            fromCellValue(core()
                              .render(t.results[i])
                              .value_or(CellValue{zigzag::vortex::Absent{}}),
                          scope, origin);
        if (!value) return std::unexpected(std::move(value.error()));
        out.values.push_back(std::move(*value));
        continue;
      }
      const auto cell = vm().resultCell(t.results[i]);
      if (!cell || !arena().contains(*cell)) {
        if (arity == ResultArity::ExactlyOne)
          out.values.push_back(own(Absent{}));
        continue;
      }
      auto value = issueAnswer(*cell, scope, origin);
      if (!value) return std::unexpected(std::move(value.error()));
      out.values.push_back(std::move(*value));
    }
    return out;
  }

  /// @p cells, one value each: what a lazy value came to.
  [[nodiscard]] Result<Returned> partValues(const std::vector<CellRef> &cells,
                                            const std::uint64_t scope,
                                            const OriginRef &origin) {
    Returned out;
    for (const CellRef cell : cells) {
      auto value = issuePart(cell, scope, origin);
      if (!value) return std::unexpected(std::move(value.error()));
      out.values.push_back(std::move(*value));
    }
    return out;
  }

  // -- streams (§7.5, §7.7)
  // -----------------------------------------------------

  /// Makes @p record the stream of a new LIFO entry on the next pooled
  /// cursor, above @p scope: the call's sentinel at its base stays until the
  /// stream closes (§7.5 rule 2).
  [[nodiscard]] Invocation openStream(Entry &scope, StreamRecord record) {
    const auto serial = nextSerial++;
    const auto base   = record.base;
    const auto body   = record.callee.body;
    record.entry      = serial;
    auto bits = issue(HandleKind::Stream, std::move(record), scope.serial);
    if (!bits) {
      unwindTo(base);
      vm().pruneAssemblyState();
      idleCursor(pool[stack.size()]);
      settleStreamOwner();
      return Invocation{.outcome = Failed{std::move(bits.error())},
                        .usage   = {}};
    }
    const auto slot = unpackHandle(*bits).slot;
    stack.push_back(Entry{.serial    = serial,
                          .base      = base,
                          .cursor    = pool[stack.size()],
                          .remainder = scope.remainder,
                          .handles   = {},
                          .stream    = slot});
    if (body) body->activationOpen = true;
    settleStreamOwner();
    return Invocation{.outcome =
                          Yielded{Context::handleOf<StreamHandle>(*bits)},
                      .usage = {}};
  }

  void dropItemHandles(StreamRecord &stream) {
    for (const auto index : stream.itemHandles) retire(index, SlotEnd::Expired);
    stream.itemHandles.clear();
  }

  /// Finishes a stream: its generator's writes undone back to the call's
  /// base, its entry left on the stack for close (§7.5 rule 4).
  void finishStream(StreamRecord &stream, const Entry &entry) {
    unwindTo(stream.base);
    vm().pruneAssemblyState();
    idleCursor(entry.cursor);
    dropForeignCursors(stream.cursorTail);
    // The unwind restored the owner the call's sentinel saw.
    settleStreamOwner();
    stream.state = StreamState::Ended;
  }

  [[nodiscard]] StreamPull pull(StreamRecord &stream, Entry &entry,
                                const PullOptions &options) {
    using Terminal    = StreamRecord::Terminal;
    const auto repeat = [&stream]() -> StreamOutcome {
      switch (stream.terminal) {
      case Terminal::Failed:
        return Failed{stream.terminalFault};
      case Terminal::Cancelled:
        return Cancelled{};
      default:
        return End{};
      }
    };
    if (stream.state == StreamState::Ended || stream.terminal != Terminal::None)
      return StreamPull{.outcome = repeat(), .usage = {}};
    // A materialized stream truncates nothing, so its items' references
    // last until close (§7.3); a backtracking one's end at this pull.
    if (stream.kind == StreamKind::Materialized) return pullItem(stream, entry);
    dropItemHandles(stream);
    if (auto refusal =
            sandboxRefusal(stream.callee.sandbox.get(), stream.callee.blame))
      return StreamPull{.outcome = Failed{std::move(*refusal)}, .usage = {}};
    const CellRef cursor  = entry.cursor;
    const auto outerFloor = vm().cutFloor();
    const bool query      = stream.kind == StreamKind::Query;
    // A query's root cycle allowance is the logic run's (§7.8).
    Armed armed =
        arm(options.budget, &entry,
            query ? std::optional<std::uint64_t>{stdlib().logicCycleBudget()}
                  : std::nullopt,
            stream.callee.sandbox.get());
    std::uint64_t steps = 0;
    StreamOutcome outcome{End{}};
    bool finished = false;
    try {
      // A query keeps the logic run's raised frame limits, lowered again by
      // an explicit activation depth (§7.8).
      std::optional<logic::FrameLimitScope> raised;
      if (query) {
        raised.emplace(vm());
        if (options.budget.activationDepth) {
          FrameLimits frames = vm().frameLimits();
          frames.maxDepth    = *options.budget.activationDepth;
          vm().setFrameLimits(frames);
        }
        if (stream.logic && installedLogic != stream.logic) {
          logic::installRelationProvider(*stream.logic);
          installedLogic = stream.logic;
        }
      }
      vm().setStreamOwner(cursor);
      // A resume backtracks into the generator, truncating the previous
      // item's cells, so the scan starts no later than where it leaves.
      vm().setCursorOpcode(cursor,
                           stream.started ? stream.resume : stream.start);
      stream.started = true;
      vm().setCutFloor(stream.base + 1);
      const auto run = vm().run(cursor, static_cast<std::size_t>(armed.cycles),
                                options.cancellation);
      steps          = run.steps;
      const auto pc  = vm().getCursorOpcode(cursor);
      if (run.stopped) {
        outcome  = Cancelled{};
        finished = true;
      } else if (!run.success) {
        outcome  = Failed{runFault(run)};
        finished = true;
      } else if (pc && *pc == stream.callee.yield->halt) {
        const auto now = scanPosition();
        const ScanPosition from{.trail = std::min(stream.scan.trail, now.trail),
                                .shadows =
                                    std::min(stream.scan.shadows, now.shadows)};
        if (auto written = scanWrites(from, stream.actuals)) {
          outcome  = Failed{std::move(*written)};
          finished = true;
        } else {
          stream.scan = now;
          auto item =
              query ? solution(stream, entry) : generatorItem(stream, entry);
          if (!item) {
            outcome  = Failed{std::move(item.error())};
            finished = true;
          } else {
            outcome = std::move(*item);
          }
        }
      } else if (query && !(pc && *pc == stdlib().goalSentinelOp())) {
        // SolutionDriver's "stopped at an unexpected op" (§7.6).
        outcome  = Failed{fault(FaultKind::Internal,
                                "the query stopped at an unexpected op")};
        finished = true;
      } else {
        // On the sentinel, on another Halt, or off the graph: the body
        // finished without producing (§7.6).
        if (auto written = scanWrites(stream.scan, stream.actuals))
          outcome = Failed{std::move(*written)};
        else
          outcome = End{};
        finished = true;
      }
    } catch (const std::exception &error) {
      outcome  = Failed{internalFault(error)};
      finished = true;
    }
    const Usage usage = sample(armed, steps);
    if (auto *failed = std::get_if<Failed>(&outcome); failed != nullptr) {
      if (!failed->fault.blame) failed->fault.blame = stream.callee.blame;
      noteQuota(failed->fault, armed.quota);
    }
    try {
      vm().setCutFloor(outerFloor);
      if (finished) {
        finishStream(stream, entry);
        if (std::holds_alternative<Cancelled>(outcome))
          stream.terminal = Terminal::Cancelled;
        else if (const auto *failed = std::get_if<Failed>(&outcome)) {
          stream.terminal      = Terminal::Failed;
          stream.terminalFault = failed->fault;
        } else {
          stream.terminal = Terminal::End;
        }
      }
    } catch (const std::exception &) {
      poison();
    }
    restore(armed, usage, &entry);
    return StreamPull{.outcome = std::move(outcome), .usage = usage};
  }

  /// Moves the handles the item minted in @p entry to the stream's item
  /// list, which the next pull or close ends.
  void claimItemHandles(StreamRecord &stream, Entry &entry) {
    for (const auto record : entry.handles)
      stream.itemHandles.push_back(record);
    entry.handles.clear();
  }

  /// A wing-bound generator's item: what it wrote to its out cell, or `true`
  /// for a generator with none (§7.6).
  [[nodiscard]] Result<Item> generatorItem(StreamRecord &stream, Entry &entry) {
    const CellValue value =
        stream.callee.yield->out
            ? core()
                  .render(*stream.callee.yield->out)
                  .value_or(CellValue{zigzag::vortex::Absent{}})
            : CellValue{true};
    auto owned = fromCellValue(value, entry.serial, stream.origin);
    if (!owned) return std::unexpected(std::move(owned.error()));
    claimItemHandles(stream, entry);
    Item item;
    item.values.push_back(std::move(*owned));
    return item;
  }

  /// A query's solution: one Reference per Unbound argument, to the term its
  /// variable dereferences to, in argument order (§7.6).
  [[nodiscard]] Result<Item> solution(StreamRecord &stream, Entry &entry) {
    Item item;
    for (const CellRef variable : stream.variables) {
      const CellRef bound = stdlib().deref(variable).value_or(variable);
      auto value          = issueAnswer(bound, entry.serial, stream.origin);
      if (!value) return std::unexpected(std::move(value.error()));
      item.values.push_back(std::move(*value));
    }
    claimItemHandles(stream, entry);
    return item;
  }

  /// The next cell of a materialized stream, as a Reference that ends at the
  /// next pull or close; End after the last. No VM code runs (§7.6).
  [[nodiscard]] StreamPull pullItem(StreamRecord &stream, Entry &entry) {
    if (stream.next >= stream.items.size()) {
      // The results stay until close, which commits or abandons them.
      stream.terminal = StreamRecord::Terminal::End;
      return StreamPull{.outcome = End{}, .usage = {}};
    }
    const CellRef cell = stream.items[stream.next++];
    if (!arena().contains(cell)) {
      stream.terminal      = StreamRecord::Terminal::Failed;
      stream.terminalFault = fault(FaultKind::Stale, "the item cell is gone");
      return StreamPull{.outcome = Failed{stream.terminalFault}, .usage = {}};
    }
    auto value = issueAnswer(cell, entry.serial, stream.origin);
    if (!value)
      return StreamPull{.outcome = Failed{std::move(value.error())},
                        .usage   = {}};
    claimItemHandles(stream, entry);
    Item item;
    item.values.push_back(std::move(*value));
    return StreamPull{.outcome = std::move(item), .usage = {}};
  }

  /// Pops the top entry, a stream: Commit keeps its writes and the current
  /// item's bindings and drops the remaining alternatives; Abandon undoes
  /// the generator's writes.
  void closeTop(const CloseMode mode) {
    Entry &entry = stack.back();
    auto &stream = std::get<StreamRecord>(slots[*entry.stream].payload);
    try {
      if (stream.state == StreamState::Open) {
        if (mode == CloseMode::Commit) {
          commitTo(stream.base);
        } else {
          unwindTo(stream.base);
          vm().pruneAssemblyState();
        }
        idleCursor(entry.cursor);
        dropForeignCursors(stream.cursorTail);
      }
    } catch (const std::exception &) {
      poison();
    }
    dropItemHandles(stream);
    if (stream.callee.body) stream.callee.body->activationOpen = false;
    expireHandles(entry);
    const auto slot = *entry.stream;
    stack.pop_back();
    retire(slot, SlotEnd::Released);
    try {
      settleStreamOwner();
    } catch (const std::exception &) {
      poison();
    }
  }

  // -- instances and images (§6.7, §6.9)
  // ----------------------------------------

  [[nodiscard]] Result<std::shared_ptr<InstanceBody>> instantiateBody(
      const SetRef &set, std::size_t index,
      std::unordered_map<ModuleId, std::shared_ptr<InstanceBody>> &made,
      std::vector<ModuleId> &visiting);

  /// What confines an instance: its sandbox, if it has one, and the grants it
  /// was given. Grants remain provisional until the instance is published.
  struct Confinement {
    explicit Confinement(Impl &impl) : owner(&impl) {}
    Confinement(Confinement &&other) noexcept
        : sandbox(std::move(other.sandbox)), grants(std::move(other.grants)),
          owner(std::exchange(other.owner, nullptr)) {}
    ~Confinement() {
      if (owner == nullptr) return;
      for (const std::uint64_t id : grants) owner->grants.erase(id);
    }

    void keepGrants() noexcept { owner = nullptr; }

    std::shared_ptr<SandboxState> sandbox;
    std::vector<std::uint64_t> grants;

  private:
    Impl *owner;
  };
  [[nodiscard]] Result<Confinement>
  confine(const SetRef &set, std::size_t index,
          const std::vector<GrantSpec> &specs,
          const std::optional<SandboxProfile> &requested);

  /// ext.sandbox (§4.2): checks every op of every module of the closure under
  /// @p index against the profile in @p state, before any image import or
  /// initializer; records the services their rows reach in @p state; and
  /// registers each module's op enumeration with the VM, because strict
  /// decoding runs only registered ops and a base-resident module's shared
  /// code was never imported by this context.
  [[nodiscard]] std::optional<Fault> checkSandboxClosure(const SetRef &set,
                                                         std::size_t index,
                                                         SandboxState &state);

  /// Runs every initializer of @p body's closure, dependencies first, each
  /// once, as a call of its own (§6.7).
  [[nodiscard]] std::optional<Fault>
  runInitializers(const std::shared_ptr<InstanceBody> &body,
                  const BudgetLimit &budget);
};

/// ext.capabilities (extensions §5, OAF-36) and ext.sandbox (§4.2) of an
/// instance about to be made of the module at @p index: validates @p specs and
/// reduces them, with the module's own requests, to a granted service list,
/// then checks the closure against the profile, before any cell is created.
Result<Context::Impl::Confinement>
Context::Impl::confine(const SetRef &set, const std::size_t index,
                       const std::vector<GrantSpec> &specs,
                       const std::optional<SandboxProfile> &requested) {
  Confinement confined{*this};
  std::vector<std::pair<std::uint64_t, std::string>> serviceGrants;
  bool requiredServiceGate = false;
  if (!specs.empty() && !shared->extensions.has(kCapabilitiesExtension))
    return std::unexpected(unsupportedExtension(
        std::string{kCapabilitiesExtension},
        "a grant is given, and this runtime has not enabled extension " +
            std::string{kCapabilitiesExtension}));
  if (shared->extensions.has(kCapabilitiesExtension)) {
    auto info = readModuleInfo(vm(), *dims, set->modules[index].module);
    if (!info) return std::unexpected(std::move(info.error()));
    for (const CapabilityRequest &request : info->capabilityRequests) {
      if (abi::kindOf(request.scope) == ScopeKind::Service && request.required)
        requiredServiceGate = true;
      if (request.required && !shared->hasScope(abi::kindOf(request.scope)))
        return std::unexpected(unsupportedExtension(
            std::string{kCapabilitiesExtension} + ".scope." +
                std::string{scopeKindName(abi::kindOf(request.scope))},
            "a required capability request of " + set->modules[index].id.hex() +
                " names a scope kind this runtime does not enforce"));
    }
    for (const GrantSpec &spec : specs) {
      const ScopeKind kind = abi::kindOf(spec.scope);
      if (!shared->hasScope(kind))
        return std::unexpected(refused(
            RefusalReason::ScopeNotEnforced,
            "a grant of scope kind " + std::string{scopeKindName(kind)} +
                " is refused: this runtime does not enforce it"));
      if (spec.parent) {
        const auto parent = grants.find(*spec.parent);
        if (parent == grants.end() || !grantLive(parent->second) ||
            !isContained(parent->second.scope, spec.scope))
          return std::unexpected(refused(RefusalReason::NotAttenuated,
                                         "a grant is not contained in grant " +
                                             std::to_string(*spec.parent)));
      }
      const std::uint64_t id = nextGrant++;
      confined.grants.push_back(id);
      grants.emplace(id, ScopeGrant{.id        = id,
                                    .scope     = spec.scope,
                                    .parent    = spec.parent,
                                    .expiresAt = spec.expiresAt});
      if (kind == ScopeKind::Service)
        serviceGrants.emplace_back(id,
                                   std::get<ServiceScope>(spec.scope).service);
    }
  }

  const bool needsCapabilityGate =
      !serviceGrants.empty() || requiredServiceGate;
  if (requested || needsCapabilityGate) {
    const auto profile = requested.value_or(SandboxProfile{
        .opcodes = OpcodeProfile::Full, .services = {}, .lifetime = {}});
    confined.sandbox   = std::make_shared<SandboxState>(SandboxState{
          .profile = profile, .used = {}, .remainder = profile.lifetime});
    if (needsCapabilityGate) {
      confined.sandbox->capabilityGated = true;
      if (requested) confined.sandbox->baselineServices = profile.services;
      confined.sandbox->capabilityServiceGrants = std::move(serviceGrants);
      refreshCapabilityServices(*confined.sandbox);
    }
    if (auto refusal = checkSandboxClosure(set, index, *confined.sandbox))
      return std::unexpected(std::move(*refusal));
  }
  return confined;
}

// -- Context ------------------------------------------------------------------

Context::Context(std::shared_ptr<Impl> impl) noexcept
    : impl_(std::move(impl)) {}

Context::~Context() {
  if (!impl_) return;
  // Unwind whatever the host left open, innermost first, so the arena's
  // marks are released in order before the worker goes.
  while (!impl_->stack.empty()) impl_->endTop(ScopeEnd::Rollback);
}

namespace {
template <class Body>
[[nodiscard]] auto guarded(Body &&body) noexcept -> decltype(body()) {
  try {
    return body();
  } catch (const std::exception &error) {
    return std::unexpected(internalFault(error));
  }
}
} // namespace

Result<ModuleSetHandle> Context::moduleSet() const noexcept {
  return guarded([&]() -> Result<ModuleSetHandle> {
    if (auto refusal = impl_->entryRefusal())
      return std::unexpected(std::move(*refusal));
    auto bits = impl_->issue(HandleKind::ModuleSet, impl_->snapshot());
    if (!bits) return std::unexpected(std::move(bits.error()));
    return handleOf<ModuleSetHandle>(*bits);
  });
}

Result<ModuleId> Context::lookup(const ModuleSetHandle set,
                                 const ModulePath &path) const noexcept {
  return guarded([&]() -> Result<ModuleId> {
    if (auto refusal = impl_->entryRefusal())
      return std::unexpected(std::move(*refusal));
    auto snapshot = impl_->setOf(bitsOf(set));
    if (!snapshot) return std::unexpected(std::move(snapshot.error()));
    const auto found = (*snapshot)->byPath.find(path);
    if (found == (*snapshot)->byPath.end())
      return std::unexpected(
          fault(FaultKind::MissingModule, "no module at path " + path));
    return (*snapshot)->modules[found->second].id;
  });
}

namespace {
[[nodiscard]] Result<SymbolHandle>
resolveIn(Context::Impl &impl, const SetRef &set, const std::size_t module,
          const ExportKey &key,
          const std::function<SymbolHandle(std::uint64_t)> &wrap) {
  const SetEntry &entry = set->modules[module];
  auto symbol = resolveExport(impl.core(), *impl.dims, entry.module, key);
  if (!symbol) return std::unexpected(std::move(symbol.error()));
  const auto target = exportEntry(impl.core(), *symbol);
  if (!target)
    return std::unexpected(
        fault(FaultKind::MissingSymbol, "export " + keyName(key) + " of " +
                                            entry.path + " names no entry"));
  std::optional<SymbolKind> kind;
  if (const auto row = impl.arena().linked(
          *symbol, (*impl.dims)[ModuleDim::Kind], DimVector::POS))
    if (const auto ordinal = impl.arena().asInt64(*row)) {
      auto decoded = enumFromOrdinal<SymbolKind>(*ordinal, kSymbolKindCount,
                                                 "d.module.kind");
      if (!decoded) return std::unexpected(std::move(decoded.error()));
      kind = *decoded;
    }
  auto bits = impl.issue(HandleKind::Symbol, SymbolRecord{.set    = set,
                                                          .module = module,
                                                          .symbol = *symbol,
                                                          .entry  = *target,
                                                          .key    = key,
                                                          .kind   = kind});
  if (!bits) return std::unexpected(std::move(bits.error()));
  return wrap(*bits);
}
} // namespace

Result<SymbolHandle> Context::resolve(const ModuleSetHandle set,
                                      const SymbolRef &symbol) noexcept {
  return guarded([&]() -> Result<SymbolHandle> {
    if (auto refusal = impl_->entryRefusal())
      return std::unexpected(std::move(*refusal));
    auto snapshot = impl_->setOf(bitsOf(set));
    if (!snapshot) return std::unexpected(std::move(snapshot.error()));
    const auto found = (*snapshot)->byId.find(symbol.module);
    if (found == (*snapshot)->byId.end())
      return std::unexpected(
          fault(FaultKind::MissingModule,
                "no module " + symbol.module.hex() + " in the set"));
    return resolveIn(*impl_, *snapshot, found->second, symbol.key,
                     handleOf<SymbolHandle>);
  });
}

Result<SymbolHandle> Context::resolve(const ModuleSetHandle set,
                                      const ModulePath &path,
                                      const ExportKey &key) noexcept {
  return guarded([&]() -> Result<SymbolHandle> {
    if (auto refusal = impl_->entryRefusal())
      return std::unexpected(std::move(*refusal));
    auto snapshot = impl_->setOf(bitsOf(set));
    if (!snapshot) return std::unexpected(std::move(snapshot.error()));
    const auto found = (*snapshot)->byPath.find(path);
    if (found == (*snapshot)->byPath.end())
      return std::unexpected(
          fault(FaultKind::MissingModule, "no module at path " + path));
    return resolveIn(*impl_, *snapshot, found->second, key,
                     handleOf<SymbolHandle>);
  });
}

RetentionInfo Context::retention() const noexcept {
  const auto &impl = *impl_;
  return RetentionInfo{
      .cells       = static_cast<std::uint32_t>(impl.worker->arena.cellCount()),
      .pinned      = impl.pinned(),
      .regions     = static_cast<std::uint32_t>(impl.regions.size()),
      .trigger     = impl.trigger(),
      .collections = impl.collections,
      .declines    = impl.declines,
      .lastDecline = impl.lastDecline};
}

Result<InstanceHandle>
Context::instantiate(const ModuleSetHandle set, const ModuleId &module,
                     const InstanceOptions &options) noexcept {
  return guarded([&]() -> Result<InstanceHandle> {
    auto &impl = *impl_;
    if (auto refusal = impl.entryRefusal())
      return std::unexpected(std::move(*refusal));
    if (auto refusal = impl.openScopeRefusal("instantiate"))
      return std::unexpected(std::move(*refusal));
    // Never an unconfined instance: a runtime without the extension cannot
    // enforce the profile, so it refuses to make one (§4.2).
    if (options.sandbox && !impl.shared->extensions.has(kSandboxExtension))
      return std::unexpected(
          unsupportedExtension(std::string{kSandboxExtension},
                               "a sandbox profile needs extension " +
                                   std::string{kSandboxExtension} +
                                   ", which this runtime has not enabled"));
    auto snapshot = impl.setOf(bitsOf(set));
    if (!snapshot) return std::unexpected(std::move(snapshot.error()));
    const auto found = (*snapshot)->byId.find(module);
    if (found == (*snapshot)->byId.end())
      return std::unexpected(
          fault(FaultKind::MissingModule,
                "no module " + module.hex() + " in the set"));
    if (auto refusal =
            impl.linkRefusalOf((*snapshot)->modules[found->second].module))
      return std::unexpected(std::move(*refusal));

    auto confined =
        impl.confine(*snapshot, found->second, options.grants, options.sandbox);
    if (!confined) return std::unexpected(std::move(confined.error()));
    // Every image import of the closure shares one call allowance (§6.7,
    // §7.8).
    auto body = impl.makeBody(*snapshot, found->second, options.budget, false);
    if (!body) return std::unexpected(std::move(body.error()));
    for (const auto &member : (*body)->closure)
      member->sandbox = confined->sandbox;
    if (auto failed = impl.runInitializers(*body, options.budget)) {
      // The images the import made are garbage now; nothing names them.
      Fault out = fault(FaultKind::InitializationFailed,
                        "an initializer of " + module.hex() +
                            " failed: " + failed->message);
      out.cause = std::make_shared<const Fault>(std::move(*failed));
      return std::unexpected(std::move(out));
    }
    auto bits = impl.issue(HandleKind::Instance,
                           InstanceRecord{.set    = *snapshot,
                                          .module = found->second,
                                          .state  = InstanceState::Ready,
                                          .body   = std::move(*body),
                                          .root   = {}});
    if (!bits) return std::unexpected(std::move(bits.error()));
    for (const std::uint64_t id : confined->grants) {
      impl.grantOwner[id] = *bits;
      impl.grantsOfInstance[*bits].push_back(id);
    }
    confined->keepGrants();
    return handleOf<InstanceHandle>(*bits);
  });
}

Result<InstanceHandle>
Context::dependencyInstance(const InstanceHandle root,
                            const ModuleId &module) noexcept {
  return guarded([&]() -> Result<InstanceHandle> {
    auto &impl = *impl_;
    if (auto refusal = impl.entryRefusal())
      return std::unexpected(std::move(*refusal));
    auto record =
        impl.record<InstanceRecord>(bitsOf(root), HandleKind::Instance);
    if (!record) return std::unexpected(std::move(record.error()));
    if ((*record)->root)
      return std::unexpected(fault(FaultKind::InvalidHandle,
                                   "a dependency instance is not a root"));
    const auto &closure = (*record)->body->closure;
    const auto member   = std::ranges::find_if(
        closure, [&](const auto &body) { return body->id == module; });
    if (member == closure.end())
      return std::unexpected(
          fault(FaultKind::MissingModule,
                module.hex() + " is not in the instance's closure"));
    const auto index = (*record)->set->byId.find(module);
    if (index == (*record)->set->byId.end())
      return std::unexpected(
          fault(FaultKind::MissingModule, module.hex() + " is not in the set"));
    // Owned by nobody: it ends with the root's unload, which retires it.
    auto bits = impl.issue(HandleKind::Instance,
                           InstanceRecord{.set    = (*record)->set,
                                          .module = index->second,
                                          .state  = InstanceState::Ready,
                                          .body   = *member,
                                          .root   = bitsOf(root)});
    if (!bits) return std::unexpected(std::move(bits.error()));
    return handleOf<InstanceHandle>(*bits);
  });
}

Result<void> Context::drain(const InstanceHandle instance) noexcept {
  return guarded([&]() -> Result<void> {
    if (auto refusal = impl_->entryRefusal())
      return std::unexpected(std::move(*refusal));
    auto record =
        impl_->record<InstanceRecord>(bitsOf(instance), HandleKind::Instance);
    if (!record) return std::unexpected(std::move(record.error()));
    if ((*record)->root)
      return std::unexpected(fault(FaultKind::InvalidState,
                                   "a dependency instance drains with its "
                                   "root"));
    for (const auto &member : (*record)->body->closure) member->draining = true;
    (*record)->state = InstanceState::Draining;
    return {};
  });
}

Result<void> Context::unload(const InstanceHandle instance) noexcept {
  return guarded([&]() -> Result<void> {
    auto &impl = *impl_;
    if (auto refusal = impl.entryRefusal())
      return std::unexpected(std::move(*refusal));
    if (!impl.stack.empty())
      return std::unexpected(fault(FaultKind::OpenScope,
                                   "unload waits until no scope or stream is "
                                   "open"));
    auto record =
        impl.record<InstanceRecord>(bitsOf(instance), HandleKind::Instance);
    if (!record) return std::unexpected(std::move(record.error()));
    if ((*record)->root)
      return std::unexpected(fault(FaultKind::InvalidState,
                                   "a dependency instance unloads with its "
                                   "root"));
    const auto body = (*record)->body;
    for (const auto &member : body->closure) member->unloaded = true;
    impl.leaveCode(*body);
    // The root's dependency handles end with it, and the images are garbage.
    const auto rootBits = bitsOf(instance);
    for (std::uint32_t index = 0; index < impl.slots.size(); ++index)
      if (const auto *other =
              std::get_if<InstanceRecord>(&impl.slots[index].payload);
          other != nullptr && impl.slots[index].live && other->root &&
          *other->root == rootBits)
        impl.retire(index, SlotEnd::Expired);
    impl.retire(unpackHandle(rootBits).slot, SlotEnd::Expired);
    // The stack is empty here, and the context collects whenever it is
    // empty past the trigger (§7.14): without this, a host that only
    // instantiates and unloads never reaches a collection.
    impl.maybeCollect(false);
    return {};
  });
}

Result<void> Context::revokeGrant(const std::uint64_t grant) noexcept {
  return guarded([&]() -> Result<void> {
    auto &impl = *impl_;
    if (auto refusal = impl.entryRefusal())
      return std::unexpected(std::move(*refusal));
    if (!impl.grants.contains(grant))
      return std::unexpected(
          fault(FaultKind::InvalidHandle,
                "grant " + std::to_string(grant) + " is not this context's"));
    impl.revoke(grant);
    return {};
  });
}

std::vector<ScopeGrant>
Context::grants(const InstanceHandle instance) const noexcept {
  auto &impl       = *impl_;
  const auto owned = impl.grantsOfInstance.find(bitsOf(instance));
  std::vector<ScopeGrant> out;
  if (owned == impl.grantsOfInstance.end()) return out;
  out.reserve(owned->second.size());
  for (const std::uint64_t id : owned->second) {
    const auto found = impl.grants.find(id);
    if (found != impl.grants.end()) out.push_back(found->second);
  }
  return out;
}

Result<CallScope> Context::beginScope(const ScopeOptions &options) noexcept {
  return guarded([&]() -> Result<CallScope> {
    if (auto refusal = impl_->entryRefusal())
      return std::unexpected(std::move(*refusal));
    auto &impl = *impl_;
    // Each entry holds one pooled cursor, and a call in the innermost entry
    // takes the next, so the pool bounds the depth (§7.14).
    if (impl.stack.size() + 1 >= impl.pool.size())
      return std::unexpected(
          Fault{.kind    = FaultKind::Budget,
                .detail  = BudgetDetail{BudgetDimension::Depth},
                .message = "the context's scopes and streams are at "
                           "vortex.abi.max_scope_depth"});
    BudgetLimit remainder = options.budget;
    if (!impl.stack.empty()) {
      const auto &outer = impl.stack.back().remainder;
      remainder.fuel    = smaller(remainder.fuel, outer.fuel);
      remainder.cycles  = smaller(remainder.cycles, outer.cycles);
      remainder.cells   = smaller(remainder.cells, outer.cells);
      remainder.scratchBytes =
          smaller(remainder.scratchBytes, outer.scratchBytes);
      remainder.activationDepth =
          smaller(remainder.activationDepth, outer.activationDepth);
    }
    const CellRef cursor   = impl.pool[impl.stack.size()];
    const std::size_t base = impl.vm().choiceDepth();
    impl.vm().pushChoicePoint(cursor, impl.stdlib().goalSentinelOp().value());
    const auto serial = impl.nextSerial++;
    impl.stack.push_back(Entry{.serial    = serial,
                               .base      = base,
                               .cursor    = cursor,
                               .remainder = remainder,
                               .handles   = {}});
    return CallScope{*this, serial};
  });
}

Result<CallableHandle> Context::bind(const SymbolHandle symbol,
                                     const InstanceHandle instance) noexcept {
  return guarded([&]() -> Result<CallableHandle> {
    if (auto refusal = impl_->entryRefusal())
      return std::unexpected(std::move(*refusal));
    auto &impl = *impl_;
    auto sym   = impl.record<SymbolRecord>(bitsOf(symbol), HandleKind::Symbol);
    if (!sym) return std::unexpected(std::move(sym.error()));
    auto inst =
        impl.record<InstanceRecord>(bitsOf(instance), HandleKind::Instance);
    if (!inst) return std::unexpected(std::move(inst.error()));
    const SetEntry &symModule  = (*sym)->set->modules[(*sym)->module];
    const SetEntry &instModule = (*inst)->set->modules[(*inst)->module];
    if (symModule.module != instModule.module)
      return std::unexpected(
          fault(FaultKind::InvalidHandle,
                "the instance was not instantiated from the symbol's module"));
    CallableRecord callable{
        .instance   = bitsOf(instance),
        .module     = symModule.module,
        .entry      = (*sym)->entry,
        .convention = Convention::Wing,
        .inputs     = {},
        .outputs    = {},
        .blame      = SymbolRef{.module = symModule.id, .key = (*sym)->key},
        .yield      = {},
        .body       = {}};
    callable.sandbox = (*inst)->body->sandbox;
    // Shared code: a frame or closure runs from the published cells, its
    // locals per activation, so it needs no image (§6.4).
    const auto bindShared = [&]() -> std::optional<Fault> {
      auto shared =
          impl.sharedCallable((*sym)->set, (*sym)->module, (*sym)->symbol,
                              (*sym)->key, (*sym)->entry);
      if (!shared) return std::move(shared.error());
      if (shared->kind == SymbolKind::ClosureTemplate ||
          !shared->routine.captures.empty())
        return fault(FaultKind::Unsupported,
                     "export " + keyName((*sym)->key) +
                         " captures cells; it is called through "
                         "createCallable");
      callable.convention = shared->convention;
      callable.entry      = shared->entry;
      callable.routine    = std::move(shared->routine);
      return std::nullopt;
    };
    if (!symModule.installer) {
      // A published generation's image-class export runs in the instance's
      // image; the published cells are its template and never execute.
      const auto &body    = (*inst)->body;
      const auto exported = body->exports.find((*sym)->symbol);
      if (exported != body->exports.end() &&
          exported->second.kind == SymbolKind::GraphEntry)
        return std::unexpected(
            fault(FaultKind::Unsupported, "a GraphEntry is entered with run"));
      if (exported != body->exports.end() &&
          exported->second.kind == SymbolKind::Fragment) {
        auto routine =
            deriveFragment(impl.core(), exported->second.entry.value());
        if (!routine) return std::unexpected(std::move(routine.error()));
        const auto entryDim = impl.core().findDimension("d.entry");
        if (!entryDim)
          return std::unexpected(malformed(
              RefusalReason::MalformedDescriptor,
              "fragment " + keyName((*sym)->key) +
                  " is entered along d.entry, which the core does not name"));
        callable.convention     = Convention::Fragment;
        callable.entry          = exported->second.entry.value();
        callable.routine        = std::move(*routine);
        callable.entryDimension = *entryDim;
        callable.body           = body;
      } else if (exported != body->exports.end()) {
        callable.entry   = exported->second.entry.value();
        callable.inputs  = impl.core().inputsOf(callable.entry);
        callable.outputs = impl.core().outputsOf(callable.entry);
        callable.yield   = exported->second.yield;
        callable.body    = body;
      } else {
        if (auto refused = bindShared())
          return std::unexpected(std::move(*refused));
      }
    } else if (impl.stdlib().routineOf((*sym)->entry)) {
      callable.convention = Convention::Host;
    } else if (const auto params =
                   impl.stdlib().wingParameters((*sym)->entry)) {
      callable.inputs.assign(params->inputs.begin(), params->inputs.end());
      callable.outputs.assign(params->outputs.begin(), params->outputs.end());
    } else if (signatureDescriptor(impl.core(), *impl.dims, (*sym)->symbol)) {
      if (auto refused = bindShared())
        return std::unexpected(std::move(*refused));
    } else {
      // No fallback to an opcode's compiler-internal operand slots (§13.1).
      return std::unexpected(
          fault(FaultKind::Unsupported, "export " + keyName((*sym)->key) +
                                            " of " + symModule.path +
                                            " declares no routine parameters"));
    }
    auto bits = impl.issue(HandleKind::Callable, std::move(callable));
    if (!bits) return std::unexpected(std::move(bits.error()));
    return handleOf<CallableHandle>(*bits);
  });
}

Invocation Context::invoke(CallScope &scope,
                           const CallRequest &asked) noexcept {
  const auto failed = [](Fault error) {
    return Invocation{.outcome = Failed{std::move(error)}, .usage = {}};
  };
  try {
    auto &impl = *impl_;
    if (auto refusal = impl.entryRefusal()) return failed(std::move(*refusal));
    if (scope.context_ != this || impl.entryOf(scope.serial_) == nullptr)
      return failed(fault(FaultKind::InvalidState,
                          "the scope is not open in this "
                          "context"));
    if (impl.stack.back().serial != scope.serial_)
      return failed(
          fault(FaultKind::NotInnermost, "an entry sits above the scope"));
    if (impl.stack.size() >= impl.pool.size())
      return failed(Fault{.kind    = FaultKind::Budget,
                          .detail  = BudgetDetail{BudgetDimension::Depth},
                          .message = "no pooled cursor is left for the call"});
    auto callee =
        impl.record<CallableRecord>(bitsOf(asked.callee), HandleKind::Callable);
    if (!callee) return failed(std::move(callee.error()));
    auto instance =
        impl.record<InstanceRecord>((*callee)->instance, HandleKind::Instance);
    if (!instance) return failed(std::move(instance.error()));
    if ((*instance)->state == InstanceState::Draining ||
        ((*instance)->body && (*instance)->body->draining))
      return failed(fault(FaultKind::InvalidState,
                          "the instance is draining and takes no new call"));
    // A linked call into image code runs in this instance's images.
    const Context::Impl::RootScope active{impl, (*instance)->body};
    if ((*callee)->body && (*callee)->body->activationOpen)
      return failed(refused(RefusalReason::ActivationOpen,
                            "a stream over an export of this instance's "
                            "image is open"));
    const CallableRecord callable = **callee;
    auto actual                   = impl.evaluateActuals(callable, asked);
    if (actual.stopped)
      return Invocation{.outcome = std::move(*actual.stopped),
                        .usage   = actual.usage};
    CallRequest request = asked;
    request.positional  = actual.positional;
    request.named       = actual.named;
    if (!actual.held.empty())
      request.budget = impl.remaining(asked.budget, actual.usage);
    const auto origin =
        impl.originOf(callable, impl.activeRoots.back(), request.answer);
    const auto counted = [&](Invocation done) {
      Context::Impl::add(done.usage, actual.usage);
      return done;
    };
    if (callable.routine) {
      if (callable.closure &&
          !impl.arena().witnessHolds(*callable.closure, callable.closureEpoch))
        return failed(fault(FaultKind::Stale, "the closure value is gone"));
      // Every actual is matched and checked before any cell is written.
      auto actuals = impl.matchActuals(*callable.routine, request);
      if (!actuals) return failed(std::move(actuals.error()));
      // ApplyClosure takes actuals in order, so one after an omitted formal
      // must name its formal.
      if (callable.convention == Convention::Closure) {
        bool gap = false;
        for (std::size_t k = 0; k < actuals->supplied.size(); ++k) {
          const auto &formal = callable.routine->parameters[k];
          if (!actuals->supplied[k]) {
            gap = true;
          } else if (gap &&
                     (!formal.name || formal.presence == Presence::Variadic)) {
            return failed(refused(RefusalReason::PresenceMismatch,
                                  "an actual after an omitted formal needs "
                                  "the formal's name"));
          }
        }
      }
      std::vector<std::optional<CellRef>> named;
      const auto cellOfValue =
          [&](const Value &value) -> std::optional<CellRef> {
        if (const auto *ref = std::get_if<Reference>(&value))
          if (auto cell = impl.cellRecord(bitsOf(ref->target)))
            return (*cell)->cell;
        return std::nullopt;
      };
      for (const auto &value : request.positional)
        named.push_back(cellOfValue(value));
      for (const auto &arg : request.named)
        named.push_back(cellOfValue(arg.value));
      const bool materialized = std::ranges::any_of(
          callable.routine->results, [](const ResultPort &port) {
            return port.cls == ParamClass::Stream;
          });
      const auto build = [&]() -> Context::Impl::Trampoline {
        switch (callable.convention) {
        case Convention::Closure:
          return impl.closureTrampoline(callable, *actuals, request.answer);
        case Convention::Fragment:
          return impl.fragmentTrampoline(callable, *actuals);
        default:
          return impl.frameTrampoline(callable, *actuals);
        }
      };
      return counted(
          impl.runTrampoline(impl.stack.back(), callable, request.budget,
                             request.cancellation, named, build,
                             materialized ? Context::Impl::Harvest::Materialized
                                          : Context::Impl::Harvest::Returned,
                             origin));
    }
    if (!request.named.empty())
      return failed(refused(RefusalReason::NamedActualRefused,
                            "the routine accepts positional actuals only"));
    if (callable.convention == Convention::Wing &&
        request.positional.size() > callable.inputs.size())
      return failed(refused(
          RefusalReason::ArityMismatch,
          "the routine takes " + std::to_string(callable.inputs.size()) +
              " actuals, not " + std::to_string(request.positional.size())));
    // Every actual is checked before any cell is written.
    std::vector<CellValue> args;
    args.reserve(request.positional.size());
    for (const auto &value : request.positional) {
      auto converted = impl.toCellValue(value);
      if (!converted) return failed(std::move(converted.error()));
      args.push_back(std::move(*converted));
    }
    return counted(
        impl.invoke(impl.stack.back(), callable, args, request, origin));
  } catch (const std::exception &error) {
    return failed(internalFault(error));
  }
}

Result<CellHandle> Context::makeScalar(CallScope &scope,
                                       const Value &value) noexcept {
  return guarded([&]() -> Result<CellHandle> {
    auto &impl = *impl_;
    if (auto refusal = impl.entryRefusal())
      return std::unexpected(std::move(*refusal));
    if (scope.context_ != this || impl.entryOf(scope.serial_) == nullptr)
      return std::unexpected(fault(FaultKind::InvalidState,
                                   "the scope is not open in this context"));
    if (impl.stack.back().serial != scope.serial_)
      return std::unexpected(
          fault(FaultKind::NotInnermost, "an entry sits above the scope"));
    auto armed = impl.arm(BudgetLimit{}, &impl.stack.back());
    const Impl::Unwind unwind{impl, armed, &impl.stack.back()};
    auto cell       = impl.mintValue(value);
    const auto used = impl.sample(armed, 0);
    impl.restore(armed, used, &impl.stack.back());
    if (!cell) return std::unexpected(std::move(cell.error()));
    return impl.issueCell(*cell, scope.serial_, impl.originOfValue(value));
  });
}

Result<CellHandle> Context::makeScalar(const Value &value) noexcept {
  return guarded([&]() -> Result<CellHandle> {
    auto &impl = *impl_;
    if (auto refusal = impl.entryRefusal())
      return std::unexpected(std::move(*refusal));
    if (auto refusal = impl.openScopeRefusal("makeScalar"))
      return std::unexpected(std::move(*refusal));
    auto armed = impl.arm(BudgetLimit{}, nullptr);
    const Impl::Unwind unwind{impl, armed, nullptr};
    auto cell       = impl.mintValue(value);
    const auto used = impl.sample(armed, 0);
    impl.restore(armed, used, nullptr);
    if (!cell) return std::unexpected(std::move(cell.error()));
    return impl.issueCell(*cell, std::nullopt, impl.originOfValue(value));
  });
}

Result<OwnedValue> Context::read(const CellHandle cell) noexcept {
  return guarded([&]() -> Result<OwnedValue> {
    auto &impl = *impl_;
    if (auto refusal = impl.entryRefusal())
      return std::unexpected(std::move(*refusal));
    auto record = impl.cellRecord(bitsOf(cell));
    if (!record) return std::unexpected(std::move(record.error()));
    const CellRef target = (*record)->cell;
    const auto scope     = (*record)->scope;
    const auto origin    = (*record)->origin;
    if (impl.stdlib().isVar(target))
      return std::unexpected(refused(RefusalReason::UnboundVariable,
                                     "the cell is an unbound variable; "
                                     "renderTerm names it"));
    // A term's arguments hang off d.grab, so a cell that has them is a
    // compound whose functor text alone would misread as an atom (§7.3).
    if (impl.arena().linked(target, impl.core().dims().grab, DimVector::POS))
      return std::unexpected(refused(RefusalReason::WrongValueClass,
                                     "the cell is a compound term; "
                                     "renderTerm renders it"));
    const auto value = impl.core().render(target);
    if (!value) return impl.own(Absent{});
    return impl.fromCellValue(*value, scope, origin);
  });
}

Result<std::string> Context::renderTerm(const CellHandle cell) const noexcept {
  return guarded([&]() -> Result<std::string> {
    auto &impl = *impl_;
    if (auto refusal = impl.entryRefusal())
      return std::unexpected(std::move(*refusal));
    auto record = impl.cellRecord(bitsOf(cell));
    if (!record) return std::unexpected(std::move(record.error()));
    std::unordered_set<CellRef> path;
    std::unordered_set<CellRef> cleared;
    if (logic::isCyclic(impl.stdlib(), (*record)->cell, path, cleared))
      return std::unexpected(
          refused(RefusalReason::CyclicTerm, "the term reaches itself"));
    auto text = impl.stdlib().renderTerm((*record)->cell);
    if (!text)
      return std::unexpected(
          fault(FaultKind::Internal, "the term could not be rendered"));
    return std::move(*text);
  });
}

Result<OwnedValue> Context::copyValue(const Value &value) noexcept {
  return guarded([&]() -> Result<OwnedValue> {
    auto &impl = *impl_;
    if (auto refusal = impl.entryRefusal())
      return std::unexpected(std::move(*refusal));
    return std::visit(
        [&](const auto &alternative) -> Result<OwnedValue> {
          using T = std::decay_t<decltype(alternative)>;
          if constexpr (std::is_same_v<T, TextRef>)
            return impl.own(TextRef{}, std::string{alternative.utf8});
          else if constexpr (std::is_same_v<T, Reference>) {
            auto record = impl.cellRecord(bitsOf(alternative.target));
            if (!record) return std::unexpected(std::move(record.error()));
            auto handle = impl.issueCell((*record)->cell, (*record)->scope,
                                         (*record)->origin);
            if (!handle) return std::unexpected(std::move(handle.error()));
            return impl.own(Reference{*handle});
          } else if constexpr (std::is_same_v<T, LazyHandle>) {
            auto record =
                impl.cellRecord(bitsOf(alternative), HandleKind::Lazy);
            if (!record) return std::unexpected(std::move(record.error()));
            auto handle = impl.issueCell<LazyHandle>(
                (*record)->cell, (*record)->scope, (*record)->origin);
            if (!handle) return std::unexpected(std::move(handle.error()));
            return impl.own(*handle);
          } else if constexpr (std::is_same_v<T, StreamHandle> ||
                               std::is_same_v<T, CallableHandle> ||
                               std::is_same_v<T, ViewHandle>)
            return std::unexpected(refused(
                RefusalReason::WrongValueClass,
                "a stream, callable or view handle is not copied as a value"));
          else
            return impl.own(alternative);
        },
        value);
  });
}

Result<Term> Context::readTerm(const CellHandle cell) noexcept {
  return guarded([&]() -> Result<Term> {
    auto &impl = *impl_;
    if (auto refusal = impl.entryRefusal())
      return std::unexpected(std::move(*refusal));
    auto record = impl.cellRecord(bitsOf(cell));
    if (!record) return std::unexpected(std::move(record.error()));
    const auto scope  = (*record)->scope;
    const auto origin = (*record)->origin;
    const auto vlog   = impl.core().vlog();
    const CellRef top = vlog.deref((*record)->cell);
    if (impl.unevaluated(top))
      return std::unexpected(refused(RefusalReason::WrongValueClass,
                                     "the value is not evaluated yet; force "
                                     "evaluates it"));
    if (vlog.isUnbound(top))
      return std::unexpected(refused(RefusalReason::UnboundVariable,
                                     "the cell is an unbound variable; "
                                     "renderTerm names it"));
    if (vlog.isNil(top) || top == impl.core().emptyListCell())
      return Term{.functor = "[]", .arguments = {}};
    const auto arguments = vlog.argumentsOf(top);
    if (arguments.empty() || impl.vm().getOpcodeKind(top) ||
        isClosureValueRoot(impl.core(), top))
      return std::unexpected(refused(RefusalReason::WrongValueClass,
                                     "the cell is no compound term; read "
                                     "answers a leaf"));
    Term out{.functor = std::string{impl.arena().textOf(top)}, .arguments = {}};
    out.arguments.reserve(arguments.size());
    for (const CellRef argument : arguments) {
      auto part = impl.issuePart(argument, scope, origin);
      if (!part) return std::unexpected(std::move(part.error()));
      out.arguments.push_back(std::move(*part));
    }
    if (scope)
      if (auto *entry = impl.entryOf(*scope)) impl.claimParts(*entry);
    return out;
  });
}

Invocation Context::forceValue(const Value &value, const ForceOptions &options,
                               const bool deep) noexcept {
  const auto failed = [](Fault error) {
    return Invocation{.outcome = Failed{std::move(error)}, .usage = {}};
  };
  try {
    auto &impl = *impl_;
    if (auto refusal = impl.entryRefusal()) return failed(std::move(*refusal));
    const bool lazy = std::holds_alternative<LazyHandle>(value);
    if (!lazy && !std::holds_alternative<Reference>(value))
      return failed(refused(RefusalReason::WrongValueClass,
                            "only a lazy value or a reference is forced"));
    auto record =
        lazy ? impl.cellRecord(bitsOf(std::get<LazyHandle>(value)),
                               HandleKind::Lazy)
             : impl.cellRecord(bitsOf(std::get<Reference>(value).target));
    if (!record) return failed(std::move(record.error()));
    if (impl.stack.empty())
      return failed(fault(FaultKind::InvalidState,
                          "a force runs in a scope, and none is open"));
    if (impl.stack.size() >= impl.pool.size())
      return failed(Fault{.kind    = FaultKind::Budget,
                          .detail  = BudgetDetail{BudgetDimension::Depth},
                          .message = "no pooled cursor is left for the force"});
    const CellRef cell = (*record)->cell;
    const auto origin  = (*record)->origin;
    return impl.forceCell(cell, origin, deep, options.budget,
                          options.cancellation);
  } catch (const std::exception &error) {
    return failed(internalFault(error));
  }
}

Invocation Context::force(const Value &value,
                          const ForceOptions &options) noexcept {
  return forceValue(value, options, false);
}

Invocation Context::forceDeep(const Value &value,
                              const ForceOptions &options) noexcept {
  return forceValue(value, options, true);
}

Result<void> Context::releaseBits(const std::uint64_t bits,
                                  const std::uint8_t kind) noexcept {
  return guarded([&]() -> Result<void> {
    auto &impl = *impl_;
    auto slot  = impl.find(bits, static_cast<HandleKind>(kind));
    if (!slot) return std::unexpected(std::move(slot.error()));
    impl.retire(unpackHandle(bits).slot, SlotEnd::Released);
    return {};
  });
}

// -- lifecycle (§6.7, §6.9)
// ------------------------------------------------------

struct ContextAccess {
  [[nodiscard]] static Context::Impl &impl(const Context &context) noexcept {
    return *context.impl_;
  }
  template <class H>
  [[nodiscard]] static std::uint64_t bits(const H handle) noexcept {
    return handle.bits_;
  }
  template <class H>
  [[nodiscard]] static H handle(const std::uint64_t bits) noexcept {
    return H{bits};
  }
};

const BaseRanges *Context::Impl::baseRanges() {
  if (base == nullptr || base->manifold == nullptr || base->reader == nullptr)
    return nullptr;
  auto &entry            = shared->entryFor(base);
  const Manifold &source = *base->manifold;
  const auto stdlibDim   = core().dims().stdlib;
  const auto idDim       = (*dims)[ModuleDim::Id];
  const auto home        = core().home();
  // Built by whichever context of this base needs it first, while any other
  // waits, and read without a lock afterwards (§6.4).
  std::call_once(entry.once, [&] {
    if (isEphemeral(stdlibDim) || isEphemeral(idDim) || isEphemeral(home))
      return;
    std::vector<CellRef> dimensions(source.dimensions().begin(),
                                    source.dimensions().end());
    if (const auto dimsDim = source.dimsDimension())
      dimensions.push_back(*dimsDim);
    for (const CellRef module : rankAfter(source, home, stdlibDim)) {
      if (!source.linked(module, idDim, DimVector::POS)) continue;
      auto closure =
          walkModuleClosure(source, *base->reader,
                            {.module     = module,
                             .home       = home,
                             .dimensions = dimensions,
                             .maxCells   = limits.closureCellsFor(
                                 source.textOf(module, *base->reader))});
      if (!closure || !closure->recordedId) continue;
      auto cells = closure->copySet;
      std::ranges::sort(cells);
      entry.ranges.modules.push_back({.module = module,
                                      .id     = *closure->recordedId,
                                      .cells  = std::move(cells)});
    }
  });
  return &entry.ranges;
}

namespace {

/// Whether an export of @p kind with @p routine runs from the instance image
/// (§6.4's table): a wing-bound routine, generator or initializer, a graph
/// entry, or a fragment.
[[nodiscard]] bool imageClass(const SymbolKind kind,
                              const std::optional<RoutineDescriptor> &routine) {
  switch (kind) {
  case SymbolKind::GraphEntry:
  case SymbolKind::Fragment:
  case SymbolKind::Initializer:
    return true;
  case SymbolKind::Routine:
  case SymbolKind::Generator:
    return !routine || routine->convention == CallConvention::WingRoutine;
  default:
    return false;
  }
}

/// The cells of a reference-cell chain `owner +dim`, `+d.step`, as their
/// targets.
[[nodiscard]] std::vector<CellRef> referenceTargets(const VortexCore &core,
                                                    const CellRef owner,
                                                    const DimRef dim) {
  std::vector<CellRef> out;
  for (const CellRef record :
       recordChain(core.arena(), owner, dim, core.dims().step))
    if (const auto target = core.arena().handleTarget(record))
      out.push_back(*target);
  return out;
}

/// The instruction cells of a module's op enumeration (§6.2).
[[nodiscard]] std::vector<CellRef> opEnumeration(const VortexCore &core,
                                                 const ModuleDimensions &dims,
                                                 const CellRef module) {
  std::vector<CellRef> out;
  const auto record =
      core.arena().linked(module, dims[ModuleDim::Ops], DimVector::POS);
  if (!record) return out;
  const auto head =
      core.arena().linked(*record, core.dims().values, DimVector::POS);
  if (!head) return out;
  for (const CellRef member :
       zigzag::rank(core.arena(), *head, core.dims().step))
    if (const auto target = core.arena().handleTarget(member))
      out.push_back(*target);
  return out;
}

/// The ABI range and the extension records of @p module, checked before any
/// other record of it is decoded (§3.2 of the extensions design): a module that
/// uses an extension's enumerators cannot be read by readModuleInfo, and is
/// refused here by the extension's name. Every route a module takes into a
/// context reaches this: verifyAndLink and instantiate (finish builds its own
/// rows from this runtime's constants, so it checks only the extension list).
[[nodiscard]] std::optional<Fault> checkModuleGate(Context::Impl &impl,
                                                   const CellRef module,
                                                   const std::string &path) {
  auto gate = readModuleGate(impl.vm(), *impl.dims, module);
  if (!gate) return std::move(gate.error());
  if (auto refusal = checkAbiRange(gate->abi, path)) return refusal;
  return checkExtensions(gate->extensions, path, impl.shared->extensions);
}

} // namespace

std::optional<Fault> Context::Impl::checkSandboxClosure(const SetRef &set,
                                                        const std::size_t index,
                                                        SandboxState &state) {
  std::vector<CellRef> enumerated;
  std::unordered_set<ModuleId> seen;
  std::vector<std::size_t> pending{index};
  while (!pending.empty()) {
    const SetEntry &entry = set->modules[pending.back()];
    pending.pop_back();
    // An installer module's ops are the stdlib's, minted and registered by
    // trusted code, and it has no enumeration to read.
    if (entry.installer || !seen.insert(entry.id).second) continue;
    if (auto refusal = checkModuleGate(*this, entry.module, entry.path))
      return refusal;
    auto info = readModuleInfo(vm(), *dims, entry.module);
    if (!info) return std::move(info.error());
    const auto ops = opEnumeration(core(), *dims, entry.module);
    std::vector<OpRow> rows;
    rows.reserve(ops.size());
    for (const CellRef op : ops) rows.push_back(opRowOf(core(), op));
    auto reached =
        checkOpcodeProfile(rows, entry.path, state.profile, shared->extensions);
    if (!reached) return std::move(reached.error());
    for (auto &service : *reached)
      if (std::ranges::find(state.used, service) == state.used.end())
        state.used.push_back(std::move(service));
    enumerated.insert(enumerated.end(), ops.begin(), ops.end());
    // A dependency the set lacks is instantiateBody's refusal to make.
    for (const auto &dependency : info->dependencies)
      if (const auto found = set->byId.find(dependency.id);
          found != set->byId.end())
        pending.push_back(found->second);
  }
  if (auto registered = vm().registerProgramOps(enumerated); !registered)
    return malformed(RefusalReason::MalformedDescriptor, registered.error());
  return std::nullopt;
}

Result<std::shared_ptr<InstanceBody>> Context::Impl::instantiateBody(
    const SetRef &set, const std::size_t index,
    std::unordered_map<ModuleId, std::shared_ptr<InstanceBody>> &made,
    std::vector<ModuleId> &visiting) {
  const SetEntry &entry = set->modules[index];
  if (const auto found = made.find(entry.id); found != made.end())
    return found->second;
  if (std::ranges::find(visiting, entry.id) != visiting.end())
    return std::unexpected(
        fault(FaultKind::DependencyCycle, entry.path + " depends on itself"));
  auto body       = std::make_shared<InstanceBody>();
  body->id        = entry.id;
  body->module    = entry.module;
  body->installer = entry.installer;
  if (entry.installer) {
    // Built per context and run in place: an installer module's instance is
    // a registry record with no image (§6.4, §7.10).
    body->closure.push_back(body);
    made.emplace(entry.id, body);
    return body;
  }

  // The id at instantiate, one rule (§6.9): a generation built here is
  // walked on every instance; a base-resident one only when a shadow lies in
  // its range.
  bool walk = isEphemeral(entry.module);
  if (!walk && arena().shadowCount() != 0)
    if (const auto *ranges = baseRanges())
      for (const auto &range : ranges->modules)
        if (range.module == entry.module)
          for (const CellRef shadow : arena().shadowOrder())
            if (shadow != entry.module &&
                std::ranges::binary_search(range.cells, shadow))
              walk = true;
  const auto dimensions = dimensionRank(core());
  const ClosureWalkRequest request{
      .module     = entry.module,
      .home       = core().home(),
      .dimensions = dimensions,
      .maxCells   = limits.closureCellsFor(arena().textOf(entry.module))};
  if (walk) {
    auto closure = walkModuleClosure(arena(), nullptr, request);
    if (!closure) return std::unexpected(std::move(closure.error()));
    if (closure->recordedId != closure->id)
      return std::unexpected(
          fault(FaultKind::IdentityMismatch,
                entry.path + "'s cells hash to " + closure->id.hex() +
                    ", not its recorded id: they were written after it was "
                    "computed"));
  }
  if (auto refusal = checkModuleGate(*this, entry.module, entry.path))
    return std::unexpected(std::move(*refusal));
  auto info = readModuleInfo(vm(), *dims, entry.module);
  if (!info) return std::unexpected(std::move(info.error()));
  for (const auto &service : info->services) {
    if (!service.required) continue;
    const auto have =
        std::ranges::find(services, service.service, &ProvidedService::service);
    if (have == services.end() || have->version < service.minVersion)
      return std::unexpected(fault(FaultKind::MissingService,
                                   entry.path + " needs service " +
                                       service.service + " " +
                                       std::to_string(service.minVersion)));
  }

  body->library = entry.path.starts_with("std:");
  // A query's custom predicates: the clause-carrying cells of the
  // PredicateSet exports, collected once here (§7.6).
  {
    std::size_t k = 0;
    for (const CellRef symbol :
         rankAfter(arena(), entry.module, core().dims().symbols)) {
      if (k >= info->exports.size()) break;
      if (info->exports[k++].kind != SymbolKind::PredicateSet) continue;
      if (const auto predicate = exportEntry(core(), symbol))
        body->predicates.push_back(*predicate);
    }
  }

  visiting.push_back(entry.id);
  for (const auto &dependency : info->dependencies) {
    const auto found = set->byId.find(dependency.id);
    if (found == set->byId.end())
      return std::unexpected(
          fault(FaultKind::MissingModule, entry.path + " depends on " +
                                              dependency.id.hex() +
                                              ", which is not in the set"));
    auto dep = instantiateBody(set, found->second, made, visiting);
    if (!dep) return std::unexpected(std::move(dep.error()));
    for (const auto &member : (*dep)->closure)
      if (std::ranges::find(body->closure, member) == body->closure.end())
        body->closure.push_back(member);
  }
  visiting.pop_back();

  // The instance image: the closure of the image-class exports, the partial
  // walk from their symbols plus the module cell, imported privately (§6.9).
  std::vector<CellRef> symbols;
  std::vector<const ExportInfo *> infos;
  std::size_t at = 0;
  for (const CellRef symbol :
       rankAfter(arena(), entry.module, core().dims().symbols)) {
    if (at >= info->exports.size()) break;
    const ExportInfo &exported = info->exports[at++];
    if (!imageClass(exported.kind, exported.routine)) continue;
    symbols.push_back(symbol);
    infos.push_back(&exported);
  }
  if (!symbols.empty()) {
    auto image = walkPartialClosure(arena(), nullptr, request, symbols);
    if (!image) return std::unexpected(std::move(image.error()));
    std::vector<CellRef> order{entry.module};
    order.insert(order.end(), image->begin(), image->end());
    auto imported = importCells(core(), arena(), nullptr,
                                {.order           = order,
                                 .dimensions      = dimensions,
                                 .sourceHome      = core().home(),
                                 .skipSymbolLinks = true});
    if (!imported) return std::unexpected(std::move(imported.error().fault));
    const auto &map = imported->cellMap;
    body->image     = map.at(entry.module);
    for (const auto &[from, to] : map) body->imageCells.push_back(to);
    lazyOwners.clear();
    // The image's symbol rank holds exactly its image-class symbols, in rank
    // order, so graft and learn find them (§11.3).
    CellRef previous = *body->image;
    for (const CellRef symbol : symbols) {
      const CellRef copy = map.at(symbol);
      zigzag::expectWritten(
          arena().link(previous, core().dims().symbols, DimVector::POS, copy));
      previous = copy;
    }
    std::vector<CellRef> ops;
    for (const CellRef op : opEnumeration(core(), *dims, entry.module))
      if (const auto copy = map.find(op); copy != map.end())
        ops.push_back(copy->second);
    if (auto registered = vm().registerProgramOps(ops); !registered)
      return std::unexpected(
          malformed(RefusalReason::MalformedDescriptor, registered.error()));
    const auto definitions =
        referenceTargets(core(), entry.module, (*dims)[ModuleDim::Definition]);
    for (std::size_t i = 0; i < symbols.size(); ++i) {
      const auto source = exportEntry(core(), symbols[i]);
      if (!source || !map.contains(*source)) continue;
      ImageExport exported{.kind    = infos[i]->kind,
                           .entry   = map.at(*source),
                           .yield   = {},
                           .outputs = {}};
      for (const CellRef output : graphOutputs(core(), *dims, symbols[i])) {
        const auto copy = map.find(output);
        if (copy == map.end())
          return std::unexpected(malformed(RefusalReason::MalformedDescriptor,
                                           "an output slot of " +
                                               keyName(infos[i]->key) +
                                               " is not a cell of its image"));
        exported.outputs.push_back(copy->second);
      }
      if (infos[i]->routine && infos[i]->routine->yield) {
        const auto &yield = *infos[i]->routine->yield;
        const auto image  = [&](const DefinitionRef ref) {
          return ref.index < definitions.size() &&
                         map.contains(definitions[ref.index])
                      ? std::optional<CellRef>{map.at(definitions[ref.index])}
                      : std::nullopt;
        };
        const auto halt = image(yield.haltOp);
        if (!halt)
          return std::unexpected(
              malformed(RefusalReason::MalformedDescriptor,
                        "the yield point of " + keyName(infos[i]->key) +
                            " names no instruction of its image"));
        exported.yield = YieldCells{.halt = *halt,
                                    .out = yield.outCell ? image(*yield.outCell)
                                                         : std::nullopt};
      }
      body->exports.emplace(symbols[i], exported);
    }
  }
  body->closure.push_back(body);
  made.emplace(entry.id, body);
  return body;
}

std::optional<Fault>
Context::Impl::runInitializers(const std::shared_ptr<InstanceBody> &root,
                               const BudgetLimit &budget) {
  for (const auto &member : root->closure)
    for (const auto &[symbol, exported] : member->exports) {
      if (exported.kind != SymbolKind::Initializer) continue;
      // Each initializer runs as a call under §7.5, with its own sentinel
      // and mark, and its Returned end is scanned (§6.4).
      const CellRef cursor   = pool[0];
      const std::size_t base = vm().choiceDepth();
      vm().pushChoicePoint(cursor, stdlib().goalSentinelOp().value());
      const auto serial = nextSerial++;
      stack.push_back(Entry{.serial    = serial,
                            .base      = base,
                            .cursor    = cursor,
                            .remainder = budget,
                            .handles   = {},
                            .stream    = {}});
      CallableRecord callee{
          .instance   = 0,
          .module     = member->module,
          .entry      = exported.entry.value(),
          .convention = Convention::Wing,
          .inputs     = {},
          .outputs    = core().outputsOf(exported.entry.value()),
          .blame      = SymbolRef{.module = member->id, .key = std::string{}},
          .yield      = {},
          .body       = member,
          .sandbox    = member->sandbox};
      const auto done =
          invoke(stack.back(), callee, {},
                 CallRequest{.callee     = Context::handleOf<CallableHandle>(0),
                             .positional = {},
                             .named      = {},
                             .budget     = budget,
                             .cancellation = {}},
                 {});
      const auto *failed = std::get_if<Failed>(&done.outcome);
      endTop(failed != nullptr ? ScopeEnd::Rollback : ScopeEnd::Commit);
      if (failed != nullptr) return failed->fault;
      if (!std::holds_alternative<Returned>(done.outcome))
        return fault(FaultKind::Internal, "an initializer did not return");
    }
  return std::nullopt;
}

Result<PublishResult>
Context::publish(const std::optional<ModuleSetHandle> base,
                 const std::span<const ModuleHandle> modules,
                 const PublishOptions &options) noexcept {
  return guarded([&]() -> Result<PublishResult> {
    auto &impl = *impl_;
    if (auto refusal = impl.entryRefusal())
      return std::unexpected(std::move(*refusal));
    if (auto refusal = impl.openScopeRefusal("publish"))
      return std::unexpected(std::move(*refusal));
    std::vector<std::uint32_t> records;
    for (const auto module : modules) {
      auto slot = impl.find(bitsOf(module), HandleKind::Module);
      if (!slot) return std::unexpected(std::move(slot.error()));
      records.push_back(unpackHandle(bitsOf(module)).slot);
    }
    if (base) {
      auto set = impl.setOf(bitsOf(*base));
      if (!set) return std::unexpected(std::move(set.error()));
      // With replaceExistingPath the base is consumed once the arguments
      // are valid, even if a later step is declined (§7.14).
      if (options.replaceExistingPath)
        impl.retire(unpackHandle(bitsOf(*base)).slot, SlotEnd::Released);
    }
    bool retiredOld = false;
    if (options.replaceExistingPath)
      for (const auto index : records) {
        const auto &record = std::get<ModuleRecord>(impl.slots[index].payload);
        const auto path    = impl.arena().textOf(record.module);
        const auto old     = findModuleByPath(impl.core(), path);
        if (!old || *old == record.module) continue;
        const auto oldId = recordedModuleId(impl.core(), *impl.dims, *old);
        if (!oldId || *oldId == record.id) continue;
        // A live dependent, or any handle that names the old generation,
        // keeps it live beside the new one.
        if (impl.named(*old)) continue;
        if (!retireModule(impl.core(), *oldId)) continue;
        if (const auto generation =
                std::ranges::find(impl.generations, *old, &Generation::module);
            generation != impl.generations.end())
          generation->retired = true;
        retiredOld = true;
      }
    const bool popped = retiredOld && impl.popRegions();
    // Collects first, so the region holds the generation and no garbage.
    const bool collected = impl.maybeCollect(true);
    const auto before    = impl.pinned();
    Region region{.lo = before, .hi = before, .modules = {}};
    for (const auto index : records) {
      auto &record = std::get<ModuleRecord>(impl.slots[index].payload);
      if (auto refusal = impl.linkRefusalOf(record.module))
        return std::unexpected(std::move(*refusal));
      auto published = publishModule(impl.core(), record.module);
      if (!published) return std::unexpected(std::move(published.error()));
      if (record.published || *published != record.module) continue;
      record.published = true;
      auto cells       = record.cells;
      std::ranges::sort(cells);
      impl.generations.push_back(Generation{.module  = record.module,
                                            .id      = record.id,
                                            .cells   = std::move(cells),
                                            .retired = false});
      region.modules.push_back(record.module);
    }
    if (!region.modules.empty()) {
      region.hi = static_cast<std::uint32_t>(impl.arena().cellCount());
      impl.regions.push_back(std::move(region));
      impl.kept = 0;
    }
    impl.linksChanged();
    auto set = impl.issue(HandleKind::ModuleSet, impl.snapshot());
    if (!set) return std::unexpected(std::move(set.error()));
    return PublishResult{.set = handleOf<ModuleSetHandle>(*set),
                         .oldGenerationCollected = popped && collected};
  });
}

Result<ModuleSetHandle> Context::retire(const ModuleSetHandle base,
                                        const ModuleId &module) noexcept {
  return guarded([&]() -> Result<ModuleSetHandle> {
    auto &impl = *impl_;
    if (auto refusal = impl.entryRefusal())
      return std::unexpected(std::move(*refusal));
    if (auto refusal = impl.openScopeRefusal("retire"))
      return std::unexpected(std::move(*refusal));
    auto set = impl.setOf(bitsOf(base));
    if (!set) return std::unexpected(std::move(set.error()));
    const auto cell = findModuleById(impl.core(), *impl.dims, module);
    if (auto done = retireModule(impl.core(), module); !done)
      return std::unexpected(std::move(done.error()));
    impl.linksChanged();
    if (cell)
      if (const auto generation =
              std::ranges::find(impl.generations, *cell, &Generation::module);
          generation != impl.generations.end())
        generation->retired = true;
    auto next = impl.issue(HandleKind::ModuleSet, impl.snapshot());
    if (!next) return std::unexpected(std::move(next.error()));
    return handleOf<ModuleSetHandle>(*next);
  });
}

Result<ExportInfo> Context::describe(const ModuleSetHandle set,
                                     const SymbolRef &symbol) noexcept {
  return guarded([&]() -> Result<ExportInfo> {
    auto &impl = *impl_;
    if (auto refusal = impl.entryRefusal())
      return std::unexpected(std::move(*refusal));
    auto snapshot = impl.setOf(bitsOf(set));
    if (!snapshot) return std::unexpected(std::move(snapshot.error()));
    const auto found = (*snapshot)->byId.find(symbol.module);
    if (found == (*snapshot)->byId.end())
      return std::unexpected(
          fault(FaultKind::MissingModule,
                "no module " + symbol.module.hex() + " in the set"));
    const SetEntry &entry = (*snapshot)->modules[found->second];
    auto info             = readModuleInfo(impl.vm(), *impl.dims, entry.module);
    if (!info) return std::unexpected(std::move(info.error()));
    for (auto &exported : info->exports)
      if (exported.key == symbol.key) return std::move(exported);
    return std::unexpected(
        fault(FaultKind::MissingSymbol,
              entry.path + " exports no " + keyName(symbol.key)));
  });
}

Result<ModuleInfo> Context::inspect(const ModuleHandle module) noexcept {
  return guarded([&]() -> Result<ModuleInfo> {
    auto &impl = *impl_;
    if (auto refusal = impl.entryRefusal())
      return std::unexpected(std::move(*refusal));
    auto record = impl.record<ModuleRecord>(bitsOf(module), HandleKind::Module);
    if (!record) return std::unexpected(std::move(record.error()));
    return readModuleInfo(impl.vm(), *impl.dims, (*record)->module);
  });
}

Result<OwnedValue> Context::readExport(CallScope &scope,
                                       const SymbolHandle symbol,
                                       const InstanceHandle instance) noexcept {
  return guarded([&]() -> Result<OwnedValue> {
    auto &impl = *impl_;
    if (auto refusal = impl.entryRefusal())
      return std::unexpected(std::move(*refusal));
    if (scope.context_ != this || impl.entryOf(scope.serial_) == nullptr)
      return std::unexpected(fault(FaultKind::InvalidState,
                                   "the scope is not open in this context"));
    if (impl.stack.back().serial != scope.serial_)
      return std::unexpected(
          fault(FaultKind::NotInnermost, "an entry sits above the scope"));
    auto sym = impl.record<SymbolRecord>(bitsOf(symbol), HandleKind::Symbol);
    if (!sym) return std::unexpected(std::move(sym.error()));
    auto inst =
        impl.record<InstanceRecord>(bitsOf(instance), HandleKind::Instance);
    if (!inst) return std::unexpected(std::move(inst.error()));
    const SetEntry &module = (*sym)->set->modules[(*sym)->module];
    if (module.module != (*inst)->body->module)
      return std::unexpected(
          fault(FaultKind::InvalidHandle,
                "the instance was not instantiated from the symbol's module"));
    const bool view = (*sym)->kind == SymbolKind::View;
    if (!view && (*sym)->kind != SymbolKind::Data)
      return std::unexpected(
          fault(FaultKind::Unsupported,
                "readExport reads a Data or View export; this one is another "
                "kind"));
    if (view) {
      // A view's descriptor is its frontend's payload, which only a runtime
      // that registered the frontend's schema can read (§9.5).
      auto info = readModuleInfo(impl.vm(), *impl.dims, module.module);
      if (!info) return std::unexpected(std::move(info.error()));
      const auto exported =
          std::ranges::find(info->exports, (*sym)->key, &ExportInfo::key);
      if (exported == info->exports.end() || exported->payloads.empty())
        return std::unexpected(malformed(RefusalReason::MalformedDescriptor,
                                         "a View export carries its "
                                         "frontend's payload block"));
      const std::scoped_lock lock{impl.shared->mutex};
      for (const auto &payload : exported->payloads) {
        const auto schema = impl.shared->schemas.find(payload.namespaceId);
        if (schema == impl.shared->schemas.end() ||
            schema->second < payload.version)
          return std::unexpected(
              Fault{.kind    = FaultKind::Unsupported,
                    .detail  = ExtensionDetail{payload.namespaceId},
                    .message = "no validator for view payload " +
                               payload.namespaceId});
      }
    }
    const CellRef entry = (*sym)->entry;
    // A leaf is read by value; a tree is copied into the scope's cells, the
    // partial walk from the entry, so no handle aliases the module (§7.3).
    const auto dimensions = dimensionRank(impl.core());
    const ClosureWalkRequest request{.module     = module.module,
                                     .home       = impl.core().home(),
                                     .dimensions = dimensions,
                                     .maxCells   = impl.limits.closureCellsFor(
                                         impl.arena().textOf(module.module))};
    const std::array<CellRef, 1> roots{entry};
    auto tree = walkPartialClosure(impl.arena(), nullptr, request, roots);
    if (!tree) return std::unexpected(std::move(tree.error()));
    if (!view && tree->size() == 1 && !impl.arena().handleTarget(entry)) {
      const auto value = impl.core().render(entry);
      if (!value) return impl.own(Absent{});
      return impl.fromCellValue(*value, scope.serial_);
    }
    auto armed = impl.arm(BudgetLimit{}, &impl.stack.back(), std::nullopt,
                          (*inst)->body->sandbox.get());
    const Impl::Unwind unwind{impl, armed, &impl.stack.back()};
    auto imported = importCells(impl.core(), impl.arena(), nullptr,
                                {.order           = *tree,
                                 .dimensions      = dimensions,
                                 .sourceHome      = impl.core().home(),
                                 .skipSymbolLinks = true});
    impl.restore(armed, impl.sample(armed, 0), &impl.stack.back());
    if (!imported) return std::unexpected(std::move(imported.error().fault));
    const CellRef copy = imported->cellMap.at(entry);
    if (view) {
      // A ViewHandle over the copy, ending with the scope (§7.4).
      const auto epoch = impl.arena().epochOfCell(copy);
      if (!epoch)
        return std::unexpected(
            fault(FaultKind::Internal, "the view copy has no epoch"));
      auto bits =
          impl.issue(HandleKind::View,
                     ViewRecord{.cell = copy, .epoch = *epoch}, scope.serial_);
      if (!bits) return std::unexpected(std::move(bits.error()));
      return impl.own(handleOf<ViewHandle>(*bits));
    }
    auto handle = impl.issueCell(copy, scope.serial_);
    if (!handle) return std::unexpected(std::move(handle.error()));
    return impl.own(Reference{*handle});
  });
}

namespace {

/// The innermost-scope checks every call-shaped entry makes first (§7.5).
[[nodiscard]] std::optional<Fault>
scopeRefusal(Context::Impl &impl, const bool ours, const std::uint64_t serial) {
  if (auto refusal = impl.entryRefusal()) return refusal;
  if (!ours || impl.entryOf(serial) == nullptr)
    return fault(FaultKind::InvalidState,
                 "the scope is not open in this context");
  if (impl.stack.back().serial != serial)
    return fault(FaultKind::NotInnermost, "an entry sits above the scope");
  if (impl.stack.size() >= impl.pool.size())
    return Fault{.kind    = FaultKind::Budget,
                 .detail  = BudgetDetail{BudgetDimension::Depth},
                 .message = "no pooled cursor is left for the call"};
  return std::nullopt;
}

} // namespace

Invocation Context::run(CallScope &scope, const RunRequest &request) noexcept {
  const auto failed = [](Fault error) {
    return Invocation{.outcome = Failed{std::move(error)}, .usage = {}};
  };
  try {
    auto &impl = *impl_;
    if (auto refusal =
            scopeRefusal(impl, scope.context_ == this, scope.serial_))
      return failed(std::move(*refusal));
    auto sym =
        impl.record<SymbolRecord>(bitsOf(request.entry), HandleKind::Symbol);
    if (!sym) return failed(std::move(sym.error()));
    auto inst = impl.record<InstanceRecord>(bitsOf(request.instance),
                                            HandleKind::Instance);
    if (!inst) return failed(std::move(inst.error()));
    const SetEntry &module = (*sym)->set->modules[(*sym)->module];
    const auto body        = (*inst)->body;
    if (module.module != body->module)
      return failed(fault(FaultKind::InvalidHandle,
                          "the instance was not instantiated from the "
                          "symbol's module"));
    if ((*inst)->state == InstanceState::Draining || body->draining)
      return failed(fault(FaultKind::InvalidState,
                          "the instance is draining and takes no new call"));
    const auto exported = body->exports.find((*sym)->symbol);
    if (exported == body->exports.end() ||
        exported->second.kind != SymbolKind::GraphEntry)
      return failed(fault(FaultKind::Unsupported,
                          "run enters a GraphEntry; this export is another "
                          "kind"));
    if (body->activationOpen)
      return failed(refused(RefusalReason::ActivationOpen,
                            "a stream over an export of this instance's "
                            "image is open"));
    const CallableRecord callee{
        .instance   = bitsOf(request.instance),
        .module     = module.module,
        .entry      = exported->second.entry.value(),
        .convention = Convention::Wing,
        .inputs     = {},
        .outputs    = {},
        .blame      = SymbolRef{.module = module.id, .key = (*sym)->key},
        .yield      = {},
        .body       = body,
        .sandbox    = body->sandbox};
    const auto outputs = exported->second.outputs;
    const auto build   = [&]() {
      // The entry runs in place in the image; it has no trampoline, and it
      // ends on a Halt of its own or off the graph (§7.6).
      Context::Impl::Trampoline t;
      t.entry   = callee.entry;
      t.results = outputs;
      return t;
    };
    return impl.runTrampoline(
        impl.stack.back(), callee, request.budget, request.cancellation, {},
        build, Context::Impl::Harvest::Materialized,
        impl.originOf(callee, body, AnswerEvaluation::Full));
  } catch (const std::exception &error) {
    return failed(internalFault(error));
  }
}

Result<StreamHandle> Context::query(CallScope &scope,
                                    const QueryRequest &request) noexcept {
  return guarded([&]() -> Result<StreamHandle> {
    auto &impl = *impl_;
    if (auto refusal =
            scopeRefusal(impl, scope.context_ == this, scope.serial_))
      return std::unexpected(std::move(*refusal));
    auto sym = impl.record<SymbolRecord>(bitsOf(request.predicate),
                                         HandleKind::Symbol);
    if (!sym) return std::unexpected(std::move(sym.error()));
    auto inst = impl.record<InstanceRecord>(bitsOf(request.instance),
                                            HandleKind::Instance);
    if (!inst) return std::unexpected(std::move(inst.error()));
    const SetEntry &module = (*sym)->set->modules[(*sym)->module];
    const auto body        = (*inst)->body;
    if (module.module != body->module)
      return std::unexpected(
          fault(FaultKind::InvalidHandle,
                "the instance was not instantiated from the symbol's module"));
    const auto *key = std::get_if<PredicateKey>(&(*sym)->key);
    if (key == nullptr || (*sym)->kind != SymbolKind::PredicateSet)
      return std::unexpected(fault(FaultKind::Unsupported,
                                   "query enters a PredicateSet; this export "
                                   "is another kind"));
    if (request.arguments.size() != key->arity)
      return std::unexpected(refused(
          RefusalReason::ArityMismatch,
          key->display() + " takes " + std::to_string(key->arity) +
              " arguments, not " + std::to_string(request.arguments.size())));
    // Every argument is converted before any cell is written.
    std::vector<std::optional<CellValue>> arguments;
    for (const auto &argument : request.arguments) {
      if (std::holds_alternative<Unbound>(argument)) {
        arguments.emplace_back();
        continue;
      }
      if (auto refusal =
              impl.unevaluatedRefusal(std::get<Value>(argument), "query"))
        return std::unexpected(std::move(*refusal));
      auto converted = impl.toCellValue(std::get<Value>(argument));
      if (!converted) return std::unexpected(std::move(converted.error()));
      arguments.emplace_back(std::move(*converted));
    }
    Entry &owner         = impl.stack.back();
    const CellRef cursor = impl.pool[impl.stack.size()];
    auto armed =
        impl.arm(request.budget, &owner, impl.stdlib().logicCycleBudget(),
                 body->sandbox.get());
    const ScanPosition from = impl.scanPosition();
    const std::size_t base  = impl.vm().choiceDepth();
    const CellRef tail      = impl.cursorTail();
    std::vector<CellRef> variables;
    std::shared_ptr<logic::CompileContext> logicContext;
    logic::LoweredQuery lowered;
    std::optional<Fault> refusal;
    try {
      impl.vm().pushChoicePoint(cursor, impl.stdlib().goalSentinelOp().value());
      // The goal term (§7.6): a Value is a constant, a Reference the term
      // cell it names, an Unbound a fresh variable.
      auto vlog = impl.core().vlog();
      std::vector<CellRef> terms;
      for (const auto &argument : arguments) {
        if (!argument) {
          const CellRef variable = vlog.makeVar();
          variables.push_back(variable);
          terms.push_back(variable);
        } else if (const auto *ref = std::get_if<CellReference>(&*argument)) {
          terms.push_back(ref->cell);
        } else {
          terms.push_back(impl.mintCellValue(*argument));
        }
      }
      const CellRef goal = vlog.makeTerm(key->name, terms);
      // A logic module's imports (OAF-23): each binding of a member with
      // predicates resolves now, by this context's revocations. A callable
      // answers as the predicate of its arity plus one, and another logic
      // module's predicate as itself.
      auto made = impl.logicContextOf(*body);
      if (!made) {
        refusal = std::move(made.error());
        throw ForeignLinkRefused{};
      }
      logicContext = std::move(*made);
      {
        const logic::FrameLimitScope raised(impl.vm());
        const std::array<CellRef, 1> goals{goal};
        lowered = logic::lowerQuery(*logicContext, goals);
      }
      if (logicContext->relations.size() != 0) {
        logic::installRelationProvider(*logicContext);
        impl.installedLogic = logicContext;
      }
    } catch (const ForeignLinkRefused &) {
    } catch (const logic::LogicRefusal &error) {
      refusal = fault(FaultKind::Unsupported, error.what());
    } catch (const std::exception &error) {
      refusal = internalFault(error);
    }
    impl.restore(armed, impl.sample(armed, 0), &owner);
    if (refusal) {
      impl.unwindTo(base);
      impl.vm().pruneAssemblyState();
      impl.idleCursor(cursor);
      refusal->blame = SymbolRef{.module = module.id, .key = (*sym)->key};
      return std::unexpected(std::move(*refusal));
    }
    CallableRecord callee{
        .instance   = bitsOf(request.instance),
        .module     = module.module,
        .entry      = lowered.entry,
        .convention = Convention::Wing,
        .inputs     = {},
        .outputs    = {},
        .blame      = SymbolRef{.module = module.id, .key = (*sym)->key},
        .yield      = YieldCells{.halt = lowered.haltOp, .out = std::nullopt},
        .body       = {}};
    callee.sandbox = body->sandbox;
    auto origin    = impl.originOf(callee, callee.body, AnswerEvaluation::Full);
    auto opened =
        impl.openStream(owner, StreamRecord{.kind       = StreamKind::Query,
                                            .callee     = std::move(callee),
                                            .base       = base,
                                            .scan       = from,
                                            .cursorTail = tail,
                                            .variables  = std::move(variables),
                                            .resume     = lowered.failOp,
                                            .logic  = std::move(logicContext),
                                            .start  = lowered.entry,
                                            .origin = std::move(origin)});
    if (auto *failure = std::get_if<Failed>(&opened.outcome))
      return std::unexpected(std::move(failure->fault));
    return std::get<Yielded>(opened.outcome).stream;
  });
}

Result<CallableHandle>
Context::createCallable(CallScope &scope, const SymbolHandle closureTemplate,
                        const InstanceHandle instance,
                        const std::span<const Value> captures) noexcept {
  return guarded([&]() -> Result<CallableHandle> {
    auto &impl = *impl_;
    if (auto refusal =
            scopeRefusal(impl, scope.context_ == this, scope.serial_))
      return std::unexpected(std::move(*refusal));
    auto sym =
        impl.record<SymbolRecord>(bitsOf(closureTemplate), HandleKind::Symbol);
    if (!sym) return std::unexpected(std::move(sym.error()));
    auto inst =
        impl.record<InstanceRecord>(bitsOf(instance), HandleKind::Instance);
    if (!inst) return std::unexpected(std::move(inst.error()));
    const SetEntry &module = (*sym)->set->modules[(*sym)->module];
    if (module.module != (*inst)->body->module)
      return std::unexpected(
          fault(FaultKind::InvalidHandle,
                "the instance was not instantiated from the symbol's module"));
    if ((*sym)->kind != SymbolKind::ClosureTemplate)
      return std::unexpected(fault(FaultKind::Unsupported,
                                   "createCallable takes a ClosureTemplate"));
    auto shared =
        impl.sharedCallable((*sym)->set, (*sym)->module, (*sym)->symbol,
                            (*sym)->key, (*sym)->entry);
    if (!shared) return std::unexpected(std::move(shared.error()));
    if (shared->convention != Convention::Closure)
      return std::unexpected(malformed(RefusalReason::MalformedDescriptor,
                                       "the closure template names no "
                                       "closure descriptor"));
    if (captures.size() != shared->routine.captures.size())
      return std::unexpected(
          refused(RefusalReason::ArityMismatch,
                  "the template captures " +
                      std::to_string(shared->routine.captures.size()) +
                      " values, not " + std::to_string(captures.size())));
    // The snapshot of membership (§9.3): each capture is one stream; a
    // Reference shares the cell live, a scalar or text is a fresh cell.
    std::vector<std::vector<CellValue>> streams;
    for (const auto &capture : captures) {
      auto &stream = streams.emplace_back();
      if (classOf(capture) == ValueClass::Absent) continue;
      if (auto refusal = impl.unevaluatedRefusal(capture, "createCallable"))
        return std::unexpected(std::move(*refusal));
      auto converted = impl.toCellValue(capture);
      if (!converted) return std::unexpected(std::move(converted.error()));
      stream.push_back(std::move(*converted));
    }
    CallableRecord callee{
        .instance   = bitsOf(instance),
        .module     = module.module,
        .entry      = shared->entry,
        .convention = Convention::Closure,
        .inputs     = {},
        .outputs    = {},
        .blame      = SymbolRef{.module = module.id, .key = (*sym)->key},
        .yield      = {},
        .body       = {},
        .routine    = shared->routine,
        .sandbox    = (*inst)->body->sandbox};
    const auto build = [&]() {
      Context::Impl::Trampoline t;
      std::vector<CellRef> inputs{shared->entry};
      for (const auto &stream : streams)
        inputs.push_back(impl.portOperand(t, stream));
      t.results.push_back(impl.keep(t, impl.arena().makeCell()));
      impl.append(t, OpcodeKind::CreateClosure, inputs, t.results);
      t.halt = impl.append(t, OpcodeKind::Halt, {}, {});
      return t;
    };
    std::optional<CellRef> value;
    const auto done =
        impl.runTrampoline(impl.stack.back(), callee, {}, {}, {}, build,
                           Context::Impl::Harvest::Closure, {}, &value);
    if (const auto *failure = std::get_if<Failed>(&done.outcome))
      return std::unexpected(failure->fault);
    if (!value)
      return std::unexpected(
          fault(FaultKind::Internal, "CreateClosure made no closure value"));
    callee.closure      = *value;
    callee.closureEpoch = impl.arena().epochOfCell(*value).value_or(
        ArenaManifold::ReleaseEpoch{});
    auto bits =
        impl.issue(HandleKind::Callable, std::move(callee), scope.serial_);
    if (!bits) return std::unexpected(std::move(bits.error()));
    return handleOf<CallableHandle>(*bits);
  });
}

StreamPull Context::pull(const StreamHandle stream,
                         const PullOptions &options) noexcept {
  const auto failed = [](Fault error) {
    return StreamPull{.outcome = Failed{std::move(error)}, .usage = {}};
  };
  try {
    auto &impl = *impl_;
    if (auto refusal = impl.entryRefusal()) return failed(std::move(*refusal));
    auto record = impl.record<StreamRecord>(bitsOf(stream), HandleKind::Stream);
    if (!record) return failed(std::move(record.error()));
    const auto slot = unpackHandle(bitsOf(stream)).slot;
    if (impl.stack.empty() || impl.stack.back().stream != slot)
      return failed(
          fault(FaultKind::NotInnermost, "an entry sits above the stream"));
    std::shared_ptr<InstanceBody> root;
    if ((*record)->callee.instance != 0)
      if (auto instance = impl.record<InstanceRecord>(
              (*record)->callee.instance, HandleKind::Instance))
        root = (*instance)->body;
    const Context::Impl::RootScope active{impl, std::move(root)};
    return impl.pull(**record, impl.stack.back(), options);
  } catch (const std::exception &error) {
    return failed(internalFault(error));
  }
}

Result<void> Context::close(const StreamHandle stream,
                            const CloseMode mode) noexcept {
  return guarded([&]() -> Result<void> {
    auto &impl = *impl_;
    if (auto refusal = impl.entryRefusal())
      return std::unexpected(std::move(*refusal));
    auto record = impl.record<StreamRecord>(bitsOf(stream), HandleKind::Stream);
    if (!record) return std::unexpected(std::move(record.error()));
    const auto slot = unpackHandle(bitsOf(stream)).slot;
    if (impl.stack.empty() || impl.stack.back().stream != slot)
      return std::unexpected(
          fault(FaultKind::NotInnermost, "an entry sits above the stream"));
    impl.closeTop(mode);
    return {};
  });
}

namespace {

/// `verify`'s checks over a finished module's code in the context (§6.4,
/// §9.1): the derived descriptors parse and fit the validity table, a
/// wing-bound Generator's yield point is reachable with no Return, and no
/// frame provably writes outside its locals.
[[nodiscard]] std::optional<Fault> verifyCode(Context::Impl &impl,
                                              const CellRef module,
                                              const ModuleClosure &closure) {
  auto info = readModuleInfo(impl.vm(), *impl.dims, module);
  if (!info) return std::move(info.error());
  const auto &core   = impl.core();
  const auto symbols = rankAfter(impl.arena(), module, core.dims().symbols) |
                       std::ranges::to<std::vector>();
  const auto defs =
      referenceTargets(core, module, (*impl.dims)[ModuleDim::Definition]);
  std::size_t at = 0;
  for (const CellRef symbol : symbols) {
    if (at >= info->exports.size()) break;
    const ExportInfo &exported = info->exports[at++];
    const std::string name     = keyName(exported.key);
    if (!exported.routine) continue;
    const auto &routine = *exported.routine;
    const bool stream =
        std::ranges::any_of(routine.results, [](const ResultPort &port) {
          return port.cls == ParamClass::Stream;
        });
    if (stream && routine.results.size() != 1)
      return malformed(RefusalReason::MalformedDescriptor,
                       "export " + name +
                           ": a Stream result port is the routine's only "
                           "result");
    if (exported.kind == SymbolKind::Routine && stream)
      return malformed(RefusalReason::MalformedDescriptor,
                       "export " + name +
                           ": a Stream result port makes the routine a "
                           "Generator");
    if (exported.kind == SymbolKind::Generator &&
        routine.convention == CallConvention::FrameRoutine && !stream)
      return malformed(RefusalReason::MalformedDescriptor,
                       "generator " + name +
                           " over a frame has no Stream result port");
    if (exported.kind == SymbolKind::ClosureTemplate) {
      const auto descriptor = signatureDescriptor(core, *impl.dims, symbol);
      if (!descriptor || !impl.vm().closureDescriptor(*descriptor))
        return malformed(RefusalReason::MalformedDescriptor,
                         "closure template " + name +
                             " names no closure descriptor");
    }
    if (routine.yield) {
      const auto entry = exportEntry(core, symbol);
      if (!entry || routine.yield->haltOp.index >= defs.size())
        return malformed(RefusalReason::MalformedDescriptor,
                         "generator " + name + " names no yield Halt");
      if (auto refusal = verifyYieldPoint(
              impl.vm(), *entry, defs[routine.yield->haltOp.index], name))
        return refusal;
    }
  }
  if (auto refusal = verifyInlineTemplates(impl.vm(), module, *info))
    return refusal;
  const auto dimensions = dimensionRank(core);
  const ClosureWalkRequest request{
      .module     = module,
      .home       = core.home(),
      .dimensions = dimensions,
      .maxCells   = impl.limits.closureCellsFor(core.arena().textOf(module))};
  const FrameVerifyNames names{
      .exportOf =
          [&](const CellRef frame) {
            for (const CellRef symbol : symbols) {
              const std::array<CellRef, 1> roots{symbol};
              const auto reached =
                  walkPartialClosure(impl.arena(), nullptr, request, roots);
              if (reached &&
                  std::ranges::find(*reached, frame) != reached->end())
                return impl.arena().textOf(symbol);
            }
            return std::string{};
          },
      .ordinalOf = [&](const CellRef op) -> std::optional<std::uint32_t> {
        const auto found = std::ranges::find(closure.digestSet, op);
        if (found == closure.digestSet.end()) return std::nullopt;
        return static_cast<std::uint32_t>(
            std::distance(closure.digestSet.begin(), found));
      }};
  if (auto refusal = verifyFrameWrites(impl.vm(), closure.digestSet, names)) {
    refusal->blame.reset();
    return refusal;
  }
  if (auto refusal =
          verifyTailCalls(impl.vm(), opEnumeration(core, *impl.dims, module),
                          closure.digestSet, names)) {
    refusal->blame.reset();
    return refusal;
  }
  return std::nullopt;
}

} // namespace

Result<ModuleHandle> ModuleBuilder::finish(Context &context,
                                           const LinkOptions &options) {
  return guarded([&]() -> Result<ModuleHandle> {
    auto &impl = ContextAccess::impl(context);
    if (auto refusal = impl.entryRefusal())
      return std::unexpected(std::move(*refusal));
    if (auto refusal = impl.openScopeRefusal("finish"))
      return std::unexpected(std::move(*refusal));
    if (dependencies_.size() > impl.limits.moduleMaxDependencies)
      return std::unexpected(malformed(
          RefusalReason::MalformedDescriptor,
          path_ +
              " names more dependencies than vortex.module.max_dependencies"));
    if (exports_.size() > impl.limits.moduleMaxDescriptorRecords)
      return std::unexpected(
          malformed(RefusalReason::MalformedDescriptor,
                    path_ + " has more export records than "
                            "vortex.module.max_descriptor_records"));
    // Verify what the module needs before any cell is written (§6.7).
    if (auto refusal =
            checkExtensions(extensions_, path_, impl.shared->extensions))
      return std::unexpected(std::move(*refusal));
    for (const auto &service : services_) {
      if (!service.required) continue;
      const auto have = std::ranges::find(impl.services, service.service,
                                          &ProvidedService::service);
      if (have == impl.services.end() || have->version < service.minVersion)
        return std::unexpected(
            fault(FaultKind::MissingService,
                  path_ + " needs service " + service.service + " " +
                      std::to_string(service.minVersion) +
                      ", which the context's setup did not install"));
    }
    if (auto refusal = impl.shared->unknownRequiredPayload(payloads_))
      return std::unexpected(std::move(*refusal));
    for (const auto &record : exports_)
      if (auto refusal = impl.shared->unknownRequiredPayload(record.payloads))
        return std::unexpected(std::move(*refusal));
    {
      std::vector<OpRow> rows;
      rows.reserve(ops_.size());
      for (const CellRef op : ops_) rows.push_back(opRowOf(*source_, op));
      if (auto refusal = checkOpcodeRows(rows, path_, extensions_, services_))
        return std::unexpected(std::move(*refusal));
      // ext.targets: the declaration is read from the builder's own cells.
      auto declared = declaredTargets(source_->arena(), source_->dims().step,
                                      payloads_, path_);
      if (!declared) return std::unexpected(std::move(declared.error()));
      std::vector<TargetExport> exported;
      exported.reserve(exports_.size());
      for (const auto &record : exports_)
        exported.push_back({.name = keyName(record.key), .kind = record.kind});
      if (auto refusal =
              checkTargets(impl.shared->targets, impl.shared->extensions,
                           {.path     = path_,
                            .declared = *declared,
                            .ops      = rows,
                            .exports  = exported,
                            .services = services_}))
        return std::unexpected(std::move(*refusal));
    }
    SetRef against;
    if (options.against) {
      auto set = impl.setOf(ContextAccess::bits(*options.against));
      if (!set) return std::unexpected(std::move(set.error()));
      against = *set;
    } else {
      against = impl.snapshot();
    }
    for (const auto &dependency : dependencies_)
      if (!against->byId.contains(dependency.id))
        return std::unexpected(
            fault(FaultKind::MissingModule, path_ + " depends on " +
                                                dependency.id.hex() +
                                                ", which is not in the set"));

    auto built = build();
    if (!built) return std::unexpected(std::move(built.error()));
    auto &source          = *source_;
    const auto sourceDims = dimensionRank(source);
    auto closure =
        walkModuleClosure(source.arena(), nullptr,
                          {.module     = built->module,
                           .home       = source.home(),
                           .dimensions = sourceDims,
                           .maxCells   = impl.limits.closureCellsFor(
                               source.arena().textOf(built->module))});
    if (!closure) return std::unexpected(std::move(closure.error()));

    CellRef module = built->module;
    std::vector<CellRef> cells;
    auto armed = impl.arm(BudgetLimit{}, nullptr);
    const Context::Impl::Unwind unwind{impl, armed, nullptr};
    if (&source.arena() == &impl.arena()) {
      cells = closure->copySet;
    } else {
      // The compiler's own core is the source: its dimensions map to the
      // context's by name and its text is copied as text (§6.9).
      auto imported = importCells(impl.core(), source.arena(), nullptr,
                                  {.order           = closure->copySet,
                                   .dimensions      = sourceDims,
                                   .sourceHome      = source.home(),
                                   .skipSymbolLinks = false});
      if (!imported) {
        impl.restore(armed, impl.sample(armed, 0), nullptr);
        return std::unexpected(std::move(imported.error().fault));
      }
      module = imported->cellMap.at(built->module);
      for (const CellRef cell : closure->copySet)
        cells.push_back(imported->cellMap.at(cell));
    }
    impl.restore(armed, impl.sample(armed, 0), nullptr);

    // One generation per id: the module the context already has wins, and
    // the cells built here are left as garbage (§6.7).
    if (const auto existing =
            findModuleById(impl.core(), *impl.dims, built->id)) {
      auto bits =
          impl.issue(HandleKind::Module, ModuleRecord{.module    = *existing,
                                                      .id        = built->id,
                                                      .cells     = {},
                                                      .published = true});
      if (!bits) return std::unexpected(std::move(bits.error()));
      return ContextAccess::handle<ModuleHandle>(*bits);
    }
    // The id recomputed in the context equals the compiler's.
    auto here = walkModuleClosure(
        impl.arena(), nullptr,
        {.module     = module,
         .home       = impl.core().home(),
         .dimensions = dimensionRank(impl.core()),
         .maxCells = impl.limits.closureCellsFor(impl.arena().textOf(module))});
    if (!here) return std::unexpected(std::move(here.error()));
    if (here->id != built->id)
      return std::unexpected(fault(FaultKind::IdentityMismatch,
                                   path_ + " hashes to " + here->id.hex() +
                                       " in the context, not " +
                                       built->id.hex()));
    if (auto registered = impl.vm().registerProgramOps(
            opEnumeration(impl.core(), *impl.dims, module));
        !registered)
      return std::unexpected(
          malformed(RefusalReason::MalformedDescriptor, registered.error()));
    if (auto refusal = verifyCode(impl, module, *here))
      return std::unexpected(std::move(*refusal));
    std::ranges::sort(cells);
    auto bits =
        impl.issue(HandleKind::Module, ModuleRecord{.module = module,
                                                    .id     = built->id,
                                                    .cells  = std::move(cells),
                                                    .published = false});
    if (!bits) return std::unexpected(std::move(bits.error()));
    return ContextAccess::handle<ModuleHandle>(*bits);
  });
}

Result<ModuleHandle>
Context::verifyAndLink(const PackageView &package,
                       const LinkOptions &options) noexcept {
  return guarded([&]() -> Result<ModuleHandle> {
    auto &impl = *impl_;
    if (auto refusal = impl.entryRefusal())
      return std::unexpected(std::move(*refusal));
    if (auto refusal = impl.openScopeRefusal("verifyAndLink"))
      return std::unexpected(std::move(*refusal));
    // The seven checks; the package's store lands in the host's directory,
    // not in this context.
    auto loaded = loadModulePackage(
        package.bytes, package.directory,
        {.expectedMasterFingerprint = package.expectedMasterFingerprint,
         .masterPublicKey           = package.masterPublicKey,
         .passphrase                = package.passphrase},
        impl.limits);
    if (!loaded) return std::unexpected(std::move(loaded.error()));
    const ModuleClosure &closure = loaded->closure;
    const std::string path =
        loaded->manifold.textOf(loaded->module, *loaded->reader);
    // The cells decide identity; a disagreeing id row is IdentityMismatch,
    // and the recompute ran before any cell of this arena is written (§6.7).
    if (!closure.recordedId || *closure.recordedId != closure.id)
      return std::unexpected(
          fault(FaultKind::IdentityMismatch,
                path + " hashes to " + closure.id.hex() + ", not its id row"));
    if (const auto existing =
            findModuleById(impl.core(), *impl.dims, closure.id)) {
      auto bits =
          impl.issue(HandleKind::Module, ModuleRecord{.module    = *existing,
                                                      .id        = closure.id,
                                                      .cells     = {},
                                                      .published = true});
      if (!bits) return std::unexpected(std::move(bits.error()));
      return ContextAccess::handle<ModuleHandle>(*bits);
    }

    auto armed = impl.arm(BudgetLimit{}, nullptr);
    const Impl::Unwind unwind{impl, armed, nullptr};
    auto imported = importCells(impl.core(), loaded->manifold, *loaded->reader,
                                {.order           = closure.copySet,
                                 .dimensions      = loaded->dimensions,
                                 .sourceHome      = loaded->manifold.home(),
                                 .skipSymbolLinks = false});
    impl.restore(armed, impl.sample(armed, 0), nullptr);
    if (!imported) return std::unexpected(std::move(imported.error().fault));
    if (imported->modules.size() != 1)
      return std::unexpected(malformed(
          RefusalReason::MalformedPackage,
          "a module package imports " +
              std::to_string(imported->modules.size()) + " modules, not one"));
    const CellRef module = imported->modules.front();
    std::vector<CellRef> cells;
    cells.reserve(closure.copySet.size());
    for (const CellRef cell : closure.copySet)
      cells.push_back(imported->cellMap.at(cell));

    auto here = walkModuleClosure(
        impl.arena(), nullptr,
        {.module     = module,
         .home       = impl.core().home(),
         .dimensions = dimensionRank(impl.core()),
         .maxCells = impl.limits.closureCellsFor(impl.arena().textOf(module))});
    if (!here) return std::unexpected(std::move(here.error()));
    if (here->id != closure.id)
      return std::unexpected(fault(FaultKind::IdentityMismatch,
                                   path + " hashes to " + here->id.hex() +
                                       " in the context, not " +
                                       closure.id.hex()));
    // The ABI range and the extension records come before the decode of
    // anything else, so a module that uses an extension's enumerators is
    // refused by the extension's name and not as a malformed descriptor.
    if (auto refusal = checkModuleGate(impl, module, path))
      return std::unexpected(std::move(*refusal));
    // What finish checks of its builder, read from the records here.
    auto info = readModuleInfo(impl.vm(), *impl.dims, module);
    if (!info) return std::unexpected(std::move(info.error()));
    if (info->dependencies.size() > impl.limits.moduleMaxDependencies)
      return std::unexpected(malformed(
          RefusalReason::MalformedDescriptor,
          path +
              " names more dependencies than vortex.module.max_dependencies"));
    for (const auto &service : info->services) {
      if (!service.required) continue;
      const auto have = std::ranges::find(impl.services, service.service,
                                          &ProvidedService::service);
      if (have == impl.services.end() || have->version < service.minVersion)
        return std::unexpected(
            fault(FaultKind::MissingService,
                  path + " needs service " + service.service + " " +
                      std::to_string(service.minVersion) +
                      ", which the context's setup did not install"));
    }
    SetRef against;
    if (options.against) {
      auto set = impl.setOf(ContextAccess::bits(*options.against));
      if (!set) return std::unexpected(std::move(set.error()));
      against = *set;
    } else {
      against = impl.snapshot();
    }
    for (const auto &dependency : info->dependencies)
      if (!against->byId.contains(dependency.id))
        return std::unexpected(
            fault(FaultKind::MissingModule, path + " depends on " +
                                                dependency.id.hex() +
                                                ", which is not in the set"));
    if (auto refusal = impl.shared->unknownRequiredPayload(info->payloads))
      return std::unexpected(std::move(*refusal));
    const auto ops = opEnumeration(impl.core(), *impl.dims, module);
    {
      std::vector<OpRow> rows;
      rows.reserve(ops.size());
      for (const CellRef op : ops) rows.push_back(opRowOf(impl.core(), op));
      if (auto refusal =
              checkOpcodeRows(rows, path, info->extensions, info->services))
        return std::unexpected(std::move(*refusal));
      std::vector<TargetExport> exported;
      exported.reserve(info->exports.size());
      for (const auto &record : info->exports)
        exported.push_back({.name = keyName(record.key), .kind = record.kind});
      if (auto refusal =
              checkTargets(impl.shared->targets, impl.shared->extensions,
                           {.path     = path,
                            .declared = info->targets,
                            .ops      = rows,
                            .exports  = exported,
                            .services = info->services}))
        return std::unexpected(std::move(*refusal));
    }
    if (auto registered = impl.vm().registerProgramOps(ops); !registered)
      return std::unexpected(
          malformed(RefusalReason::MalformedDescriptor, registered.error()));
    // OAF-12's static checks, the ones finish runs (§6.4, §9.1).
    if (auto refusal = verifyCode(impl, module, *here))
      return std::unexpected(std::move(*refusal));
    std::ranges::sort(cells);
    auto bits =
        impl.issue(HandleKind::Module, ModuleRecord{.module = module,
                                                    .id     = closure.id,
                                                    .cells  = std::move(cells),
                                                    .published = false});
    if (!bits) return std::unexpected(std::move(bits.error()));
    return ContextAccess::handle<ModuleHandle>(*bits);
  });
}

Result<CellRef> imageModule(Context &context,
                            const InstanceHandle instance) noexcept {
  return guarded([&]() -> Result<CellRef> {
    auto &impl  = ContextAccess::impl(context);
    auto record = impl.record<InstanceRecord>(ContextAccess::bits(instance),
                                              HandleKind::Instance);
    if (!record) return std::unexpected(std::move(record.error()));
    if (!(*record)->body->image)
      return std::unexpected(
          fault(FaultKind::InvalidState, "the instance has no image"));
    return *(*record)->body->image;
  });
}

// -- OwnedValue (needs the Impl) ----------------------------------------------

OwnedValue::~OwnedValue() {
  if (!storage_) return;
  const auto owner = storage_->owner.lock();
  if (!owner) return; // a value of a destroyed context is inert
  std::optional<std::uint64_t> bits;
  if (const auto *reference = std::get_if<Reference>(&storage_->value))
    bits = Context::bitsOf(reference->target);
  else if (const auto *lazy = std::get_if<LazyHandle>(&storage_->value))
    bits = Context::bitsOf(*lazy);
  if (bits) {
    const auto handle = unpackHandle(*bits);
    if (handle.slot < owner->slots.size() && owner->slots[handle.slot].live &&
        owner->slots[handle.slot].generation == handle.generation)
      owner->retire(handle.slot, SlotEnd::Released);
  }
}

Result<OwnedValue> OwnedValue::copyFor(Context &target) const noexcept {
  return guarded([&]() -> Result<OwnedValue> {
    auto &to          = *target.impl_;
    const Value &mine = view();
    return std::visit(
        [&](const auto &alternative) -> Result<OwnedValue> {
          using T = std::decay_t<decltype(alternative)>;
          if constexpr (std::is_same_v<T, TextRef>)
            return to.own(TextRef{}, std::string{alternative.utf8});
          else if constexpr (std::is_same_v<T, Reference>) {
            const auto from = storage_->owner.lock();
            if (!from)
              return std::unexpected(
                  fault(FaultKind::Stale, "the value's context is gone"));
            auto record = from->cellRecord(Context::bitsOf(alternative.target));
            if (!record) return std::unexpected(std::move(record.error()));
            const CellRef cell = (*record)->cell;
            // A shadowed base cell keeps the base's ref and has different
            // content in each arena that holds its own copy, so a reference
            // to it would silently change meaning (§7.3).
            if (from->arena().holdsOwn(cell) || to.arena().holdsOwn(cell))
              return std::unexpected(
                  fault(FaultKind::NonPortable,
                        "the cell has its own copy in one of the arenas"));
            if (from->base == nullptr || from->base != to.base)
              return std::unexpected(
                  fault(FaultKind::NonPortable,
                        "the contexts do not share one ContextBase"));
            auto handle = to.issueCell(cell, std::nullopt);
            if (!handle) return std::unexpected(std::move(handle.error()));
            return to.own(Reference{*handle});
          } else if constexpr (std::is_same_v<T, StreamHandle> ||
                               std::is_same_v<T, CallableHandle> ||
                               std::is_same_v<T, LazyHandle>)
            return std::unexpected(fault(FaultKind::InvalidHandle,
                                         "a handle never crosses contexts"));
          else if constexpr (std::is_same_v<T, ViewHandle>)
            return std::unexpected(fault(FaultKind::NonPortable,
                                         "a view does not cross contexts"));
          else
            return to.own(alternative);
        },
        mine);
  });
}

// -- CallScope
// ------------------------------------------------------------------

CallScope::CallScope(CallScope &&other) noexcept
    : context_(std::exchange(other.context_, nullptr)), serial_(other.serial_) {
}

CallScope &CallScope::operator=(CallScope &&other) noexcept {
  if (this != &other) {
    std::ignore = end();
    context_    = std::exchange(other.context_, nullptr);
    serial_     = other.serial_;
  }
  return *this;
}

CallScope::~CallScope() {
  if (context_ == nullptr) return;
  if (const auto done = end(ScopeEnd::Commit);
      !done && refusalOf(done.error()) == RefusalReason::CommitAboveStream)
    std::ignore = end(ScopeEnd::Rollback);
}

Result<void> CallScope::end(const ScopeEnd how) noexcept {
  if (context_ == nullptr) return {};
  return guarded([&]() -> Result<void> {
    auto &impl = *context_->impl_;
    if (impl.worker->vm.executing())
      return std::unexpected(
          fault(FaultKind::Reentrancy,
                "a scope cannot end while the VM is executing a step"));
    return impl.endScope(serial_, how);
  });
}

// -- Runtime
// --------------------------------------------------------------------

Runtime::Runtime(const RuntimeLimits &limits)
    : limits_(limits), shared_(std::make_unique<Shared>()) {}

Runtime::~Runtime() = default;

Runtime *Runtime::enableExtension(std::string id) {
  // ext.targets names the two built-in targets, so enabling it is enough to
  // accept a declaration of either; enableTarget implements others.
  const bool targets      = id == kTargetsExtension;
  const bool capabilities = id == kCapabilitiesExtension;
  shared_->extensions.enable(std::move(id));
  if (targets) {
    installBuiltInTargets(shared_->targets);
    registerPayloadSchema(std::string{kTargetsExtension},
                          kTargetsPayloadVersion);
    // Target declarations are verified when modules are loaded. Registering
    // the capability scope also requires checking live grants at entry.
  }
  if (capabilities) {
    // The one kind this runtime enforces today (extensions §5.1); a host
    // that wants another calls enableScope directly.
    shared_->enableScope(ScopeKind::Service);
    registerPayloadSchema(std::string{kCapabilitiesExtension},
                          kCapabilitiesPayloadVersion);
  }
  return this;
}

Runtime *Runtime::setRevocations(std::shared_ptr<RevocationList> list) {
  shared_->revocations = std::move(list);
  return this;
}

std::shared_ptr<RevocationList> Runtime::revocations() const noexcept {
  return shared_->revocations;
}

bool Runtime::hasExtension(const std::string_view id) const noexcept {
  return shared_->extensions.has(id);
}

Runtime *Runtime::enableTarget(TargetInfo target) {
  shared_->targets.enable(std::move(target));
  // The id is the gate: a runtime that implements a target understands the
  // declaration, so the extension is on and its payload namespace has a schema.
  // The built-ins are not added: a host that names one target gets that one.
  shared_->extensions.enable(std::string{kTargetsExtension});
  return registerPayloadSchema(std::string{kTargetsExtension},
                               kTargetsPayloadVersion);
}

bool Runtime::hasTarget(const std::string_view id) const noexcept {
  return shared_->targets.has(id);
}

Runtime *Runtime::enableScope(const ScopeKind kind) {
  shared_->enableScope(kind);
  return this;
}

bool Runtime::hasScope(const ScopeKind kind) const noexcept {
  return shared_->hasScope(kind);
}

Runtime *Runtime::registerPayloadSchema(std::string namespaceId,
                                        const std::uint32_t version) {
  const std::scoped_lock lock{shared_->mutex};
  shared_->schemas.insert_or_assign(std::move(namespaceId), version);
  return this;
}

Result<std::unique_ptr<Runtime>>
Runtime::create(const RuntimeOptions &options) noexcept {
  return guarded([&]() -> Result<std::unique_ptr<Runtime>> {
    const RuntimeLimits &l                                = options.limits;
    const std::pair<const char *, std::uint64_t> fields[] = {
        {"vortex.module.max_closure_cells", l.moduleMaxClosureCells},
        {"vortex.module.max_compiler_closure_cells",
         l.moduleMaxCompilerClosureCells},
        {"vortex.module.max_manifest_bytes", l.moduleMaxManifestBytes},
        {"vortex.module.max_descriptor_records", l.moduleMaxDescriptorRecords},
        {"vortex.module.max_dependencies", l.moduleMaxDependencies},
        {"vortex.abi.max_handles", l.abiMaxHandles},
        {"vortex.abi.max_scope_depth", l.abiMaxScopeDepth},
        {"vortex.abi.reclaim_cells", l.abiReclaimCells},
        {"vortex.call.max_fuel", l.callMaxFuel},
        {"vortex.call.max_cells", l.callMaxCells},
        {"vortex.call.max_scratch_bytes", l.callMaxScratchBytes},
        {"vortex.call.max_depth", l.callMaxDepth},
        {"vortex.call.max_cycles", l.callMaxCycles},
        {"vortex.mesh.max_artifact_nodes", l.meshMaxArtifactNodes},
    };
    for (const auto &[key, value] : fields)
      if (value == 0)
        return std::unexpected(
            malformed(RefusalReason::MalformedDescriptor,
                      std::string{key} + " must be positive"));
    // One cursor for the scope and one for its call is the least a context
    // can run.
    if (l.abiMaxScopeDepth < 2)
      return std::unexpected(malformed(
          RefusalReason::MalformedDescriptor,
          "vortex.abi.max_scope_depth must allow a scope and its call"));
    return std::unique_ptr<Runtime>(new Runtime(l));
  });
}

Result<std::unique_ptr<Context>>
Runtime::createContext(const ContextOptions &options) noexcept {
  return guarded([&]() -> Result<std::unique_ptr<Context>> {
    const auto tag = static_cast<std::uint16_t>(
        (nextContextTag.fetch_add(1, std::memory_order_relaxed) + 1) &
        kContextMask);
    auto impl = std::make_shared<Context::Impl>(limits_, tag, options.base,
                                                shared_.get());
    WorkerContext &w = *impl->worker;
    w.stdlib.setModuleClosureBound(limits_.moduleMaxClosureCells);
    impl->grantToPlainRun = options.grantToPlainRun;
    impl->hostUsesArena   = options.hostUsesArena;
    if (options.base != nullptr && options.base->setup)
      impl->services = options.base->setup(w.vm);
    auto dims = ensureModuleDimensions(w.core);
    if (!dims) return std::unexpected(std::move(dims.error()));
    impl->dims = *dims;
    // Always installed: a module whose ops include LinkedCall is refused by
    // the extension gate unless ext.linked-calls is enabled, and the
    // resolver refuses too, so the extension can be enabled after this.
    w.vm.setLinkResolver([weak = std::weak_ptr<Context::Impl>(impl)](
                             const CellRef binding) -> std::optional<CellRef> {
      const auto owner = weak.lock();
      if (!owner) return std::nullopt;
      return owner->resolveLinkedCall(binding);
    });
    w.vm.setValueLinker(
        [weak = std::weak_ptr<Context::Impl>(impl)](
            const std::int64_t flags, const CellRef target,
            const std::string_view payload) -> std::optional<CellRef> {
          const auto owner = weak.lock();
          if (!owner) return std::nullopt;
          return owner->linkValue(flags, target, payload);
        });
    w.vm.setImageLinkPlanner([weak = std::weak_ptr<Context::Impl>(impl)](
                                 const CellRef binding,
                                 const std::vector<ImageArgument> &arguments,
                                 const bool lazyAnswer)
                                 -> std::expected<VortexVM::ImageCallPlan,
                                                  VortexVM::ImageLinkFailure> {
      const auto owner = weak.lock();
      if (!owner)
        return std::unexpected(VortexVM::ImageLinkFailure{
            .message = "the context is gone", .kind = {}, .steps = 0});
      return owner->planImageLink(binding, arguments, lazyAnswer);
    });
    w.vm.setPlainImagePreparer(
        [weak = std::weak_ptr<Context::Impl>(impl)](
            const CellRef module) -> std::optional<std::string> {
          const auto owner = weak.lock();
          if (!owner) return std::string{"the context is gone"};
          return owner->prepareScratch(module);
        });
    w.vm.setPlainValuePreparer(
        [weak = std::weak_ptr<Context::Impl>(impl)](
            const CellRef binding,
            const std::string_view payload) -> std::optional<std::string> {
          const auto owner = weak.lock();
          if (!owner) return std::string{"the context is gone"};
          return owner->preparePlainValue(binding, payload);
        });
    w.vm.setLazyOwnerCheck(
        [weak = std::weak_ptr<Context::Impl>(impl)](const CellRef descriptor)
            -> std::optional<VortexVM::ImageLinkFailure> {
          const auto owner = weak.lock();
          if (!owner) return std::nullopt;
          return owner->lazyOwnerRefusal(descriptor);
        });
    w.vm.setRunEndHook([weak = std::weak_ptr<Context::Impl>(impl)] {
      if (const auto owner = weak.lock()) owner->releaseScratch();
    });
    // One idle cursor per depth, spawned before any mark exists so the pool
    // lies inside the base region and no collection ever moves it.
    impl->pool.reserve(limits_.abiMaxScopeDepth);
    for (std::uint32_t i = 0; i < limits_.abiMaxScopeDepth; ++i) {
      const CellRef cursor =
          w.vm.spawnCursor(w.stdlib.goalSentinelOp().value());
      w.vm.setCursorOpcode(cursor, std::nullopt);
      impl->pool.push_back(cursor);
    }
    impl->regions.push_back(
        Region{.lo = 0, .hi = static_cast<std::uint32_t>(w.arena.cellCount())});
    return std::unique_ptr<Context>(new Context(std::move(impl)));
  });
}

// -- engine-side access
// ---------------------------------------------------------

WorkerContext &workerOf(Context &context) noexcept {
  return *ContextAccess::impl(context).worker;
}
const WorkerContext &workerOf(const Context &context) noexcept {
  return *ContextAccess::impl(context).worker;
}

Result<CellRef> cellOf(const Context &context,
                       const CellHandle handle) noexcept {
  return guarded([&]() -> Result<CellRef> {
    auto record =
        ContextAccess::impl(context).cellRecord(ContextAccess::bits(handle));
    if (!record) return std::unexpected(std::move(record.error()));
    return (*record)->cell;
  });
}

Result<CellRef> symbolEntry(const Context &context,
                            const SymbolHandle symbol) noexcept {
  return guarded([&]() -> Result<CellRef> {
    auto record = ContextAccess::impl(context).record<SymbolRecord>(
        ContextAccess::bits(symbol), HandleKind::Symbol);
    if (!record) return std::unexpected(std::move(record.error()));
    return (*record)->entry;
  });
}

Result<SymbolSource> symbolSource(const Context &context,
                                  const SymbolHandle symbol) noexcept {
  return guarded([&]() -> Result<SymbolSource> {
    auto record = ContextAccess::impl(context).record<SymbolRecord>(
        ContextAccess::bits(symbol), HandleKind::Symbol);
    if (!record) return std::unexpected(std::move(record.error()));
    return SymbolSource{.module =
                            (*record)->set->modules[(*record)->module].module,
                        .key   = (*record)->key,
                        .entry = (*record)->entry};
  });
}

Result<CellRef> viewOf(const Context &context, const ViewHandle view) noexcept {
  return guarded([&]() -> Result<CellRef> {
    auto &impl = ContextAccess::impl(context);
    auto record =
        impl.record<ViewRecord>(ContextAccess::bits(view), HandleKind::View);
    if (!record) return std::unexpected(std::move(record.error()));
    if (!impl.arena().witnessHolds((*record)->cell, (*record)->epoch))
      return std::unexpected(
          fault(FaultKind::Stale, "the view's copy was released"));
    return (*record)->cell;
  });
}

Result<CellHandle> adopt(Context &context, const CellRef cell) noexcept {
  return guarded([&]() -> Result<CellHandle> {
    auto &impl = ContextAccess::impl(context);
    if (auto refusal = impl.entryRefusal())
      return std::unexpected(std::move(*refusal));
    if (!impl.arena().contains(cell))
      return std::unexpected(
          fault(FaultKind::InvalidHandle,
                "the arena holds no cell " + std::to_string(cell)));
    return impl.issueCell(cell, std::nullopt);
  });
}

} // namespace zigzag::vortex::abi
