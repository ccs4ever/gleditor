/**
 * @file module_abi.hpp
 * @brief The consumer surface of the Vortex module ABI: identities, keys,
 *        descriptors and faults (vortex-module-abi.md §6.1, §7, §9).
 *
 * Names no CellRef, DimRef, arena, VM or core, and includes only fault_kind,
 * predicate_key, runtime_limits and the standard library, so a host or
 * frontend can name a module, a symbol, a value or a fault without the engine
 * headers. The Context hides its arena, VM and registry behind Context::Impl
 * (module_runtime.cpp). The producer side, which does name cells, is
 * module_builder.hpp.
 */
#pragma once

#include <array>
#include <chrono>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>
#include <type_traits>
#include <variant>
#include <vector>

#include "common/xanadu/vortex/fault_kind.hpp"
#include "common/xanadu/vortex/predicate_key.hpp"
#include "common/xanadu/vortex/runtime_limits.hpp"

namespace zigzag::vortex::abi {

using zigzag::vortex::BudgetDimension;
using zigzag::vortex::ContractViolationKind;
using zigzag::vortex::FaultKind;
using zigzag::vortex::RuntimeLimits;
using zigzag::vortex::logic::PredicateKey;

struct AbiVersion {
  std::uint32_t major;
  std::uint32_t minor;
  friend constexpr bool operator==(const AbiVersion &,
                                   const AbiVersion &) = default;
};
inline constexpr AbiVersion kAbiVersion{1, 0};

/// The module manifest format: 1 since module packages persist it (§6.8).
inline constexpr std::int64_t kModuleManifestFormat = 1;

/// SHA-256 over a module's canonical manifest and code closure (§6.1, §6.4).
/// Held as bytes here and stored in a cell as 64 lowercase hex characters,
/// because there is no bytes value kind.
struct ModuleId {
  std::array<std::byte, 32> sha256{};
  friend constexpr auto operator<=>(const ModuleId &,
                                    const ModuleId &) = default;
  friend constexpr bool operator==(const ModuleId &,
                                   const ModuleId &)  = default;

  /// The 64 lowercase hex characters the id row stores.
  [[nodiscard]] std::string hex() const {
    static constexpr std::string_view kDigits = "0123456789abcdef";
    std::string out;
    out.reserve(sha256.size() * 2);
    for (const std::byte b : sha256) {
      const auto v = std::to_integer<unsigned>(b);
      out.push_back(kDigits[v >> 4U]);
      out.push_back(kDigits[v & 0xFU]);
    }
    return out;
  }

  /// The id spelled by @p text: exactly 64 lowercase hex characters, else
  /// nothing. Uppercase is refused so one id has one spelling.
  [[nodiscard]] static std::optional<ModuleId>
  fromHex(const std::string_view text) {
    if (text.size() != 64) return std::nullopt;
    const auto nibble = [](const char c) -> std::optional<unsigned> {
      if (c >= '0' && c <= '9') return static_cast<unsigned>(c - '0');
      if (c >= 'a' && c <= 'f') return static_cast<unsigned>(c - 'a' + 10);
      return std::nullopt;
    };
    ModuleId id;
    for (std::size_t i = 0; i < id.sha256.size(); ++i) {
      const auto hi = nibble(text[2 * i]);
      const auto lo = nibble(text[(2 * i) + 1]);
      if (!hi || !lo) return std::nullopt;
      id.sha256[i] = static_cast<std::byte>((*hi << 4U) | *lo);
    }
    return id;
  }
};

/// The programRef a module-backed actor's admission adapter writes into
/// ActorGrant::programRef (§6.10): the root ModuleId as 64 lowercase hex.
/// The id commits to its exact dependency ids, so it pins the closure; the
/// actor runtime compares programRef for equality only, and the wire keeps
/// it an opaque string (no wire change, U-Q3).
[[nodiscard]] inline std::string moduleProgramRef(const ModuleId &id) {
  return id.hex();
}
/// The module a programRef names, when it is the 64-hex form above. A job's
/// programRef is an encoded ImmutableJob, never a module (§6.10).
[[nodiscard]] inline std::optional<ModuleId>
programRefModule(const std::string_view programRef) {
  return ModuleId::fromHex(programRef);
}

/// A module that lives in another store (§6.9): the host's names for the
/// store and for the publication it is read under, and the exact ModuleId
/// the bytes there must hash to. A read-only mounted module stays in its
/// verified store; a writable destination receives a promoted copy.
struct StoreModuleLocator {
  std::string store;
  std::string publication;
  ModuleId module;
  friend bool operator==(const StoreModuleLocator &,
                         const StoreModuleLocator &) = default;
};

/// A module's logical label, such as `std:vql`. Never identity.
using ModulePath = std::string;

/// A name, or the predicate key for a logic predicate (§6.1).
using ExportKey = std::variant<std::string, PredicateKey>;

/// The functor or name an export key carries, for ordering and display.
[[nodiscard]] inline const std::string &keyName(const ExportKey &key) {
  if (const auto *name = std::get_if<std::string>(&key)) return *name;
  return std::get<PredicateKey>(key).name;
}

/// The arity of a predicate key, absent for a name.
[[nodiscard]] inline std::optional<std::size_t> keyArity(const ExportKey &key) {
  if (const auto *predicate = std::get_if<PredicateKey>(&key))
    return predicate->arity;
  return std::nullopt;
}

/// The canonical export order `verify` requires of the `d.symbols` rank:
/// bytewise by name, then a name before a predicate, then by arity (§6.4).
[[nodiscard]] inline bool canonicalBefore(const ExportKey &a,
                                          const ExportKey &b) {
  const int byName = keyName(a).compare(keyName(b));
  if (byName != 0) return byName < 0;
  const auto aa = keyArity(a);
  const auto ba = keyArity(b);
  if (aa.has_value() != ba.has_value()) return !aa.has_value();
  return aa.value_or(0) < ba.value_or(0);
}

struct SymbolRef {
  ModuleId module;
  ExportKey key;
  friend bool operator==(const SymbolRef &, const SymbolRef &) = default;
};

// -- Closed enumerations (§6.2: stored as Int64 ordinal scalars) ------------
// Ordinals are the zero-based declaration order and append-only per ABI
// major. A reader range-checks against the matching k...Count.

/// The kinds of §6.6, in table order.
enum class SymbolKind : std::uint8_t {
  GraphEntry,
  Routine,
  HostRoutine,
  ClosureTemplate,
  Fragment,
  Generator,
  PredicateSet,
  View,
  Data,
  Initializer,
};
inline constexpr std::int64_t kSymbolKindCount = 10;

/// The kind's name as the table spells it, for a refusal that names it.
[[nodiscard]] constexpr std::string_view
symbolKindName(const SymbolKind kind) noexcept {
  switch (kind) {
  case SymbolKind::GraphEntry:
    return "GraphEntry";
  case SymbolKind::Routine:
    return "Routine";
  case SymbolKind::HostRoutine:
    return "HostRoutine";
  case SymbolKind::ClosureTemplate:
    return "ClosureTemplate";
  case SymbolKind::Fragment:
    return "Fragment";
  case SymbolKind::Generator:
    return "Generator";
  case SymbolKind::PredicateSet:
    return "PredicateSet";
  case SymbolKind::View:
    return "View";
  case SymbolKind::Data:
    return "Data";
  case SymbolKind::Initializer:
    return "Initializer";
  }
  return "an unknown kind";
}

/// §7.6. InlineTemplate is `ext.inline-templates` (OAF-19): a module that
/// names it requires the extension, and it has no runtime entry.
enum class CallConvention : std::uint8_t {
  FrameRoutine,
  WingRoutine,
  Fragment,
  Host,
  InlineTemplate,
};
inline constexpr std::int64_t kCallConventionCount = 5;

/// Cell, Stream and Groups are FramePortKind (vortex_vm.hpp). Slot is the
/// compiler's raw operand slot of an InlineTemplate (`ext.inline-templates`).
enum class ParamClass : std::uint8_t { Cell, Stream, Groups, Slot };
inline constexpr std::int64_t kParamClassCount = 4;
/// At most one Variadic, last.
enum class Presence : std::uint8_t { Required, Optional, Variadic };
inline constexpr std::int64_t kPresenceCount = 3;
enum class ResultArity : std::uint8_t { ExactlyOne, ZeroOrOne };
inline constexpr std::int64_t kResultArityCount = 2;
enum class NamedActuals : std::uint8_t { Refuse, Accept };
inline constexpr std::int64_t kNamedActualsCount = 2;
/// LogicalUpdate and Transactional are reserved (§9.4, §17).
enum class UpdateView : std::uint8_t { Snapshot };

/// A rank position in `M +d.module.definition` (§6.2).
struct DefinitionRef {
  std::uint32_t index;
  friend constexpr bool operator==(const DefinitionRef &,
                                   const DefinitionRef &) = default;
};

struct FormalParameter {
  std::optional<std::string> name;
  ParamClass cls{ParamClass::Cell};
  Presence presence{Presence::Required};
  std::optional<DefinitionRef> defaultEntry; ///< evaluated in callee scope
  friend bool operator==(const FormalParameter &,
                         const FormalParameter &) = default;
};

/// A Stream result port is one stream and must be ExactlyOne.
struct ResultPort {
  ParamClass cls{ParamClass::Cell};
  ResultArity arity{ResultArity::ExactlyOne};
  friend bool operator==(const ResultPort &, const ResultPort &) = default;
};

/// The snapshot of membership, the one core capture mode (§9.1).
struct CaptureSlot {
  std::string name;
  friend bool operator==(const CaptureSlot &, const CaptureSlot &) = default;
};

/// Where a producing wing-bound activation parks and what it wrote (§7.6).
struct YieldPoint {
  DefinitionRef haltOp;
  std::optional<DefinitionRef> outCell; ///< absent: the item is `true`
  friend bool operator==(const YieldPoint &, const YieldPoint &) = default;
};

struct RoutineDescriptor {
  CallConvention convention{CallConvention::WingRoutine};
  std::vector<FormalParameter> parameters;
  std::vector<ResultPort> results;
  std::vector<CaptureSlot> captures;
  NamedActuals namedActuals{NamedActuals::Refuse};
  std::optional<YieldPoint> yield;
  friend bool operator==(const RoutineDescriptor &,
                         const RoutineDescriptor &) = default;
};

struct LogicDescriptor {
  UpdateView updateView{UpdateView::Snapshot};
  friend bool operator==(const LogicDescriptor &,
                         const LogicDescriptor &) = default;
};

/// The consumer's read-only view of a payload block (§6.2): no payload root.
struct PayloadInfo {
  std::string namespaceId;
  std::uint32_t version{};
  bool required{};
  friend bool operator==(const PayloadInfo &, const PayloadInfo &) = default;
};

/// A read-only snapshot of one export record (§7.13).
struct ExportInfo {
  ExportKey key;
  SymbolKind kind{SymbolKind::Routine};
  std::optional<RoutineDescriptor> routine;
  std::optional<LogicDescriptor> logic;
  std::vector<PayloadInfo> payloads;
};

/// One source binding of a dependency record (§6.2, §6.5).
struct ImportBinding {
  ExportKey remote;
  std::optional<std::string> localAlias;
  /// The signature the import wrote, for a module whose calls are compiled
  /// where it runs (Vprolog's): others hold the call's frame itself.
  std::optional<std::string> signature{};
  friend bool operator==(const ImportBinding &,
                         const ImportBinding &) = default;
};

struct DependencyInfo {
  ModuleId id;
  std::vector<ImportBinding> bindings;
  friend bool operator==(const DependencyInfo &,
                         const DependencyInfo &) = default;
};

struct ServiceRequirement {
  std::string service;
  std::uint32_t minVersion{};
  bool required{true};
  friend bool operator==(const ServiceRequirement &,
                         const ServiceRequirement &) = default;
};

struct ExtensionRequirement {
  std::string id;
  bool required{};
  friend bool operator==(const ExtensionRequirement &,
                         const ExtensionRequirement &) = default;
};

/// Who first minted a module (§6.1): the GlobalOpRef of the author's
/// MakeCell of the module cell, spelled as the ForeignOpHandle row carries
/// it. Attribution only, and an unverified assertion until a trust root
/// exists (U-Q12); it plays no part in identity.
struct ModuleOrigin {
  std::string scroll;   ///< the author's scroll key
  std::string produces; ///< the microversion the MakeCell produced
  friend bool operator==(const ModuleOrigin &, const ModuleOrigin &) = default;
};

// -- Capability scopes (ext.capabilities, extensions §5, OAF-36) ------------

/// What a scope is over. The ordinal of each enumerator is the `Scope`
/// variant's index, so `kindOf` casts one to the other.
enum class ScopeKind : std::uint8_t {
  Store,
  Publication,
  Span,
  Endpoint,
  Service,
  Target
};
enum class Access : std::uint8_t { Read, Write }; // Write includes Read
enum class Scheme : std::uint8_t { Https, Tcp, Udp };

/// A structured scope: no field is a prefix or a pattern. @p store is the
/// host's own name for a store.
struct StoreScope {
  std::string store;
  Access access{Access::Read};
  friend bool operator==(const StoreScope &, const StoreScope &) = default;
};
struct PublicationScope {
  std::string publisher; ///< 64 lowercase hex characters
  std::string salt;
  Access access{Access::Read};
  friend bool operator==(const PublicationScope &,
                         const PublicationScope &) = default;
};
struct SpanScope {
  std::string scroll;
  std::uint64_t start{};
  std::uint64_t length{};
  Access access{Access::Read};
  friend bool operator==(const SpanScope &, const SpanScope &) = default;
};
struct EndpointScope {
  Scheme scheme{Scheme::Https};
  std::string host;
  std::uint16_t port{};
  friend bool operator==(const EndpointScope &,
                         const EndpointScope &) = default;
};
struct ServiceScope {
  std::string service;
  friend bool operator==(const ServiceScope &, const ServiceScope &) = default;
};
struct TargetScope {
  std::string target; ///< an ext.targets id (extensions §6)
  friend bool operator==(const TargetScope &, const TargetScope &) = default;
};
/// Order matches ScopeKind's ordinals.
using Scope = std::variant<StoreScope, PublicationScope, SpanScope,
                           EndpointScope, ServiceScope, TargetScope>;
static_assert(std::variant_size_v<Scope> ==
              static_cast<std::size_t>(ScopeKind::Target) + 1);

[[nodiscard]] constexpr ScopeKind kindOf(const Scope &scope) noexcept {
  return static_cast<ScopeKind>(scope.index());
}

/// What a module asks for, read from a module-level payload (§5.2): advisory
/// only, never a grant. @p required makes an unenforceable kind Unsupported
/// at instantiate; an optional one is recorded and never satisfied.
struct CapabilityRequest {
  Scope scope;
  bool required{};
  friend bool operator==(const CapabilityRequest &,
                         const CapabilityRequest &) = default;
};
/// What a host granted, chosen at instantiate: the context assigns the id.
struct ScopeGrant {
  std::uint64_t id{};
  Scope scope;
  std::optional<std::uint64_t> parent; ///< the live grant it was narrowed from
  std::optional<std::chrono::system_clock::time_point> expiresAt;
};
/// What a host asks the context to grant at instantiate.
struct GrantSpec {
  Scope scope;
  std::optional<std::uint64_t> parent;
  std::optional<std::chrono::system_clock::time_point> expiresAt;
};

/// A read-only snapshot of a module's records (§7.13).
struct ModuleInfo {
  std::optional<ModuleId> id; ///< absent before the id row is written
  ModulePath path;
  std::string version;
  std::optional<ModuleOrigin> origin; ///< absent for a module minted locally
  std::int64_t format{kModuleManifestFormat};
  AbiVersion abi{kAbiVersion};
  std::vector<DependencyInfo> dependencies;
  std::vector<ExportInfo> exports;
  std::vector<ServiceRequirement> services;
  std::vector<ExtensionRequirement> extensions;
  /// The module-level payload blocks, `+d.module.payload` on the module cell
  /// (§6.2), in canonical order (by namespace). An export's blocks are on
  /// ExportInfo.
  std::vector<PayloadInfo> payloads;
  /// The execution targets the module declares (`ext.targets`, module-level
  /// payload block of that namespace), in the order declared; empty for a
  /// module with no declaration, which is written for `vortex.vm`.
  std::vector<std::string> targets;
  /// The module's capability requests (`ext.capabilities`, module-level
  /// payload block of that namespace), in the order declared; empty for a
  /// module with no request, which has the ModuleId it had before OAF-36.
  std::vector<CapabilityRequest> capabilityRequests;
};

// -- Faults (§7.7) -----------------------------------------------------------

enum class RefusalReason : std::uint8_t {
  WrongValueClass,
  ArityMismatch,
  PresenceMismatch,
  NamedActualRefused,
  UnsupportedPort,
  CommitAboveStream,
  CyclicTerm,
  UnboundVariable,
  ActivationOpen,
  ScalarOverflow,
  InexactConversion,
  MalformedDescriptor,
  MalformedPackage,
  WritesPublishedCode,
  /// ext.sandbox: an opcode the instance's profile does not admit, at
  /// instantiate or, for a cell that is not a registered opcode, at a step.
  OpcodeForbidden,
  /// ext.sandbox: an opcode row reaches a service the profile does not list.
  ServiceForbidden,
  /// ext.capabilities: a GrantSpec or a required CapabilityRequest names a
  /// ScopeKind this runtime has not registered (Runtime::enableScope).
  ScopeNotEnforced,
  /// ext.capabilities: a GrantSpec's scope is not contained in its parent's.
  NotAttenuated,
};

/// Legal on Refused, Malformed and Unsupported.
struct RefusalDetail {
  RefusalReason reason;
};
/// Unsupported: the extension id.
struct ExtensionDetail {
  std::string id;
};
/// Unsupported: the ABI range a module asks for (`abi-major`, `abi-min`) and
/// the range this runtime has (§7.11).
struct AbiDetail {
  AbiVersion required;
  AbiVersion have;
  friend constexpr bool operator==(const AbiDetail &,
                                   const AbiDetail &) = default;
};
/// Unsupported: a module declares only execution targets this runtime does not
/// implement (ext.targets). Both lists are sorted.
struct TargetDetail {
  std::vector<std::string> declared;
  std::vector<std::string> available;
  friend bool operator==(const TargetDetail &, const TargetDetail &) = default;
};
/// DependentsLive: one live dependent.
struct DependentDetail {
  ModuleId dependent;
};

/// Budget: the counter that ran out, absent where the site did not say.
struct BudgetDetail {
  std::optional<BudgetDimension> dimension;
};
/// Contract: which contract refused.
struct ContractDetail {
  ContractViolationKind kind{ContractViolationKind::None};
  std::optional<SymbolRef> clause;
};
enum class WriteVia : std::uint8_t { Link, Value, Content };
/// PublishedWrite, built on the failure path (§6.4).
struct WriteDetail {
  /// The cell's visit order in its generation's walk; absent for a header or
  /// manifest cell.
  std::optional<std::uint32_t> ordinal;
  /// Absent if the write restored the old value.
  std::optional<WriteVia> via;
  /// The index of the call's actual that named a published cell.
  std::optional<std::uint32_t> actual;
};

/// ext.linked-calls (OAF-23): why a revocation record revokes a generation.
enum class ModuleRevocationReason : std::uint8_t {
  Vulnerable,
  Superseded,
  Withdrawn,
  Malicious,
};
inline constexpr std::int64_t kModuleRevocationReasonCount = 4;

/// ext.linked-calls: why a link to a dependency does not resolve.
enum class LinkRefusal : std::uint8_t {
  /// The host's revocation list names the id.
  Revoked,
  /// The id is not the live generation at its path: a later one was published
  /// there, or the id is no longer on the rank at all.
  Superseded,
};

/// Unresolved: a linked call, or a module that holds one, names a dependency
/// generation the version rule refuses (extensions design §9.2).
struct LinkDetail {
  ModuleId target; ///< the id the link names
  LinkRefusal why{LinkRefusal::Superseded};
  /// Superseded: the id that is current at the path, when one is.
  std::optional<ModuleId> current;
  /// Revoked: the record's reason.
  std::optional<ModuleRevocationReason> reason;
  friend bool operator==(const LinkDetail &, const LinkDetail &) = default;
};

using FaultDetail =
    std::variant<std::monostate, BudgetDetail, ContractDetail, RefusalDetail,
                 ExtensionDetail, DependentDetail, WriteDetail, AbiDetail,
                 TargetDetail, LinkDetail>;

/// Supplied by the frontend, never inferred.
struct SourceSpan {
  std::string sourceName;
  std::uint32_t line{}, column{}, length{};
};

struct Fault {
  FaultKind kind{FaultKind::Internal};
  FaultDetail detail;
  std::optional<SymbolRef> blame; ///< module and export, where known
  std::optional<SourceSpan> source;
  std::string message; ///< display only; never classify by this
  std::shared_ptr<const Fault> cause;
};

template <class T> using Result = std::expected<T, Fault>;

/// A fault with no detail.
[[nodiscard]] inline Fault fault(const FaultKind kind, std::string message) {
  return Fault{.kind = kind, .detail = {}, .message = std::move(message)};
}

/// `Malformed` with @p reason (§7.7: MalformedDescriptor or MalformedPackage).
[[nodiscard]] inline Fault malformed(const RefusalReason reason,
                                     std::string message) {
  return Fault{.kind    = FaultKind::Malformed,
               .detail  = RefusalDetail{reason},
               .message = std::move(message)};
}

/// `Refused` with @p reason: the Refused{R} of §7.7.
[[nodiscard]] inline Fault refused(const RefusalReason reason,
                                   std::string message) {
  return Fault{.kind    = FaultKind::Refused,
               .detail  = RefusalDetail{reason},
               .message = std::move(message)};
}

/// The RefusalReason a fault carries, if any.
[[nodiscard]] inline std::optional<RefusalReason>
refusalOf(const Fault &fault) noexcept {
  if (const auto *detail = std::get_if<RefusalDetail>(&fault.detail))
    return detail->reason;
  return std::nullopt;
}

/// The dimension a Budget fault names, if it names one.
[[nodiscard]] inline std::optional<BudgetDimension>
budgetDimensionOf(const Fault &fault) noexcept {
  if (const auto *detail = std::get_if<BudgetDetail>(&fault.detail))
    return detail->dimension;
  return std::nullopt;
}

// -- Handles (§7.2, §7.4) ----------------------------------------------------

class Context;
class CallScope;
/// The engine side's way in (module_runtime.cpp); a consumer has none.
struct ContextAccess;

/// A slot index and a generation, never an address or a cell number. Absence
/// is std::optional<OpaqueHandle>; ordering has no meaning beyond map keys.
template <class Tag> class OpaqueHandle {
  std::uint64_t bits_;
  constexpr explicit OpaqueHandle(const std::uint64_t bits) noexcept
      : bits_(bits) {}
  friend class Context;
  friend struct ContextAccess;
  friend struct std::hash<OpaqueHandle>;

public:
  OpaqueHandle()                                          = delete;
  friend constexpr auto operator<=>(const OpaqueHandle &,
                                    const OpaqueHandle &) = default;
  friend constexpr bool operator==(const OpaqueHandle &,
                                   const OpaqueHandle &)  = default;
};
using ModuleHandle    = OpaqueHandle<struct ModuleTag>;
using ModuleSetHandle = OpaqueHandle<struct ModuleSetTag>;
using SymbolHandle    = OpaqueHandle<struct SymbolTag>;
using InstanceHandle  = OpaqueHandle<struct InstanceTag>;
using CallableHandle  = OpaqueHandle<struct CallableTag>;
using StreamHandle    = OpaqueHandle<struct StreamTag>;
using ViewHandle      = OpaqueHandle<struct ViewTag>;
using CellHandle      = OpaqueHandle<struct CellTag>;
using LazyHandle      = OpaqueHandle<struct LazyTag>;

// -- Values (§7.3) -----------------------------------------------------------

/// One numbering, shared with the ScalarKind opcode (§12).
enum class ValueClass : std::uint8_t {
  Absent,
  Int64,
  Double,
  Bool,
  Text,
  Reference,
  Stream,
  Callable,
  View,
  Lazy
};
/// No value. False, zero, empty text and an empty stream are not Absent.
struct Absent {
  friend constexpr bool operator==(const Absent &, const Absent &) = default;
};
/// Non-owning, and only ever an input: valid for the call it is passed to.
struct TextRef {
  std::string_view utf8;
};
/// A cell as a reference, never as an Int64; it always has a target.
struct Reference {
  CellHandle target;
};
/// A LazyHandle is a value that is not evaluated yet (ext.lazy): a part of an
/// answer the caller asked for with AnswerEvaluation::Lazy. Context::force and
/// forceDeep evaluate it. It is valid as long as a Reference in the same answer
/// would be.
using Value =
    std::variant<Absent, std::int64_t, double, bool, TextRef, Reference,
                 StreamHandle, CallableHandle, ViewHandle, LazyHandle>;
static_assert(std::variant_size_v<Value> ==
              static_cast<std::size_t>(ValueClass::Lazy) + 1);

[[nodiscard]] constexpr ValueClass classOf(const Value &value) noexcept {
  return static_cast<ValueClass>(value.index());
}

/// A value with its text copied into owned storage. A handle it holds is
/// released when it is destroyed; a value of a destroyed context is inert.
class OwnedValue {
public:
  OwnedValue(OwnedValue &&) noexcept;
  OwnedValue &operator=(OwnedValue &&) noexcept;
  ~OwnedValue();
  OwnedValue(const OwnedValue &)            = delete;
  OwnedValue &operator=(const OwnedValue &) = delete;

  [[nodiscard]] const Value &view() const noexcept;
  /// The value in @p target (§7.3's table): scalars, text and Absent by
  /// value; a Reference only between contexts of one ContextBase and never
  /// for a cell either arena holds its own copy of (NonPortable); a stream,
  /// callable or lazy handle is InvalidHandle and a view NonPortable.
  [[nodiscard]] Result<OwnedValue> copyFor(Context &target) const noexcept;

private:
  friend class Context;
  struct Storage;
  explicit OwnedValue(std::unique_ptr<Storage> storage) noexcept;
  std::unique_ptr<Storage> storage_;
};

// -- Budgets (§7.8) ----------------------------------------------------------

/// nullopt inherits the enclosing remainder: the scope's, else the root
/// allowance of one call.
struct BudgetLimit {
  std::optional<std::uint64_t> fuel;
  std::optional<std::uint64_t> cycles;
  std::optional<std::uint32_t> cells;        ///< cells this call may mint
  std::optional<std::uint64_t> scratchBytes; ///< bytes this call may add
  std::optional<std::uint32_t> activationDepth;
};
/// Sampled at the return of the run, before the context unwinds, so it is
/// present on failure.
struct Usage {
  std::uint64_t fuel{}, cycles{};
  std::uint32_t cells{};
  std::uint64_t scratchBytes{};
};

// -- Options and records (§7.2) -----------------------------------------------

struct RuntimeOptions {
  RuntimeLimits limits; ///< §7.8: read from system://settings by the host
};
struct ContextBase; ///< module_builder.hpp: a Manifold, its reader, a hook
/// Whether the host grants what the module at a path requests to a plain run
/// that calls into it (extensions §9.3). A plain run has no instantiate to
/// carry grants, so the context asks, once for each request.
using CapabilityDecision =
    std::function<bool(const ModulePath &, const CapabilityRequest &)>;
/// One base, fixed for the context; none for a base-less arena.
struct ContextOptions {
  const ContextBase *base{nullptr};
  /// None: every request is refused, and with a required one the call.
  CapabilityDecision grantToPlainRun;
  /// The host works in this context's arena itself, as a program's compiler
  /// and plain runs do: a cell no handle names may be in use, so the context
  /// never reclaims one.
  bool hostUsesArena{false};
};
/// Which opcodes an instance may run (ext.sandbox, extensions §4.3). The
/// predicate is one function (module_sandbox.hpp), shared with ext.targets.
enum class OpcodeProfile : std::uint8_t {
  /// The rows a sealed mesh artifact may hold, minus any row that needs an
  /// extension or a service.
  Sealed,
  /// The rows the golden file tests/samples/vortex/sandbox_isolated.txt
  /// allows: code that may call, loop, backtrack and build its own cells, and
  /// reads nothing from the host. A row the file does not list is denied.
  Isolated,
  /// Every row, except one whose service is not listed or whose extension is
  /// not enabled.
  Full,
};
/// What a host lets an instance do (ext.sandbox). A module does not name it:
/// a module cannot enforce its own confinement.
struct SandboxProfile {
  OpcodeProfile opcodes{OpcodeProfile::Isolated};
  /// A row that names a service (OpcodeInfo::requiresService) runs only if
  /// the service is listed.
  std::vector<std::string> services;
  /// Spent across every call of the instance, whose root allowance each call
  /// also keeps (§7.8). A dimension left empty is unbounded; the activation
  /// depth is a cap on each call and is not spent.
  BudgetLimit lifetime;
};
/// An execution target a runtime implements (ext.targets, extensions §6): the
/// rows its code may hold, by the same profile predicate the sandbox uses, and
/// the export kinds it can hold. Append-only.
struct TargetInfo {
  std::string id; ///< "vortex.vm", "vortex.mesh-sealed"
  OpcodeProfile opcodes{OpcodeProfile::Full};
  std::vector<SymbolKind> kinds; ///< empty: any kind
};
struct InstanceOptions {
  BudgetLimit budget; ///< bounds the image imports and initializers (§6.7)
  /// Set on a runtime that has not enabled ext.sandbox, instantiate is
  /// Unsupported and nothing runs: never an unconfined instance.
  std::optional<SandboxProfile> sandbox;
  /// What the host grants this instance (ext.capabilities, extensions §5): a
  /// GrantSpec of a ScopeKind this runtime has not registered
  /// (Runtime::enableScope) is Refused{ScopeNotEnforced}; one with a parent
  /// not contained in it is Refused{NotAttenuated}. Nothing is instantiated
  /// on either refusal.
  std::vector<GrantSpec> grants;
};
/// With replaceExistingPath the `base` handle is consumed (§6.7, §7.14).
struct PublishOptions {
  bool replaceExistingPath{false};
};
struct PublishResult {
  ModuleSetHandle set;
  bool oldGenerationCollected{false};
};
/// Dependencies resolve in `against`, else in the context's current set.
struct LinkOptions {
  std::optional<ModuleSetHandle> against;
};
/// A `.xuzzpkg` module package (§6.8): its bytes, borrowed for the call;
/// the host's directory the package's store is written to; and what the
/// host vouches for, which the container checks (check 1).
struct PackageView {
  std::span<const std::uint8_t> bytes;
  std::filesystem::path directory;
  std::optional<std::string> expectedMasterFingerprint;
  std::optional<std::array<std::uint8_t, 32>> masterPublicKey;
  std::string passphrase;
};
enum class ScopeEnd : std::uint8_t { Commit, Rollback };
/// A sub-ceiling that each call inside takes the smaller of with its own.
struct ScopeOptions {
  BudgetLimit budget;
};

enum class CollectionDecline : std::uint8_t { LinkedFromOlderCell, Unmovable };
/// Always available, so a host can see a bound failing and recycle (§7.14).
struct RetentionInfo {
  std::uint32_t cells{}, pinned{}, regions{}, trigger{};
  std::uint64_t collections{}, declines{};
  std::optional<CollectionDecline> lastDecline;
};

// -- Calls (§7.6, §7.7)
// --------------------------------------------------------

struct NamedArg {
  std::string_view formal;
  Value value;
};
/// A query argument left free: a fresh variable whose binding each solution
/// reports (§7.6).
struct Unbound {};
using QueryArgument = std::variant<Value, Unbound>;

/// How much of its answer a call evaluates (ext.lazy, extensions §18.8).
enum class AnswerEvaluation : std::uint8_t {
  /// All of it, up to vortex.lazy.max_deep_nodes: the answer holds no lazy
  /// value.
  Full,
  /// Its outermost layer. A part that is not evaluated yet is a LazyHandle. A
  /// callee that makes no lazy values answers as it does under Full.
  Lazy,
};

/// A LazyHandle among the actuals goes to the callee as it is where the callee
/// reads that formal lazily, and is evaluated in full first where it does not,
/// under this call's budget. So does a Reference to a term that has a part not
/// evaluated yet.
struct CallRequest {
  CallableHandle callee; ///< from `bind` or `createCallable`
  std::span<const Value> positional;
  std::span<const NamedArg> named;
  BudgetLimit budget;
  std::stop_token cancellation;
  AnswerEvaluation answer{AnswerEvaluation::Full};
};
/// A GraphEntry export of @p instance: run to its Halt, its output slots'
/// cells the items of the stream it returns (§7.6).
struct RunRequest {
  SymbolHandle entry;
  InstanceHandle instance;
  BudgetLimit budget;
  std::stop_token cancellation;
};
/// A PredicateSet export of @p instance, one argument per position of its
/// key's arity. Each pull arms its own budget (§7.8).
struct QueryRequest {
  SymbolHandle predicate;
  InstanceHandle instance;
  std::span<const QueryArgument> arguments;
  BudgetLimit budget;
  std::stop_token cancellation;
};

/// Exactly the declared result arity.
struct Returned {
  std::vector<OwnedValue> values;
};
/// A suspension, not a completion.
struct Yielded {
  StreamHandle stream;
};
struct Cancelled {};
struct Failed {
  Fault fault;
};
using CallOutcome = std::variant<Returned, Yielded, Cancelled, Failed>;
struct Invocation {
  CallOutcome outcome;
  Usage usage;
};

// -- Runtime, scopes, context (§7.2, §7.5)
// -------------------------------------

struct PullOptions {
  BudgetLimit budget;
  std::stop_token cancellation;
};
struct ForceOptions {
  BudgetLimit budget;
  std::stop_token cancellation;
};
/// A compound term taken apart: its functor and its arguments in order. An
/// argument is a Reference, or a LazyHandle where it is not evaluated yet.
struct Term {
  std::string functor;
  std::vector<OwnedValue> arguments;
};
/// One value for a generator or a frame result; for a query, one value per
/// Unbound argument, in argument order. A Reference in it lives until the
/// next pull or close of the stream (§7.3).
struct Item {
  std::vector<OwnedValue> values;
};
struct End {};
using StreamOutcome = std::variant<Item, End, Cancelled, Failed>;
struct StreamPull {
  StreamOutcome outcome;
  Usage usage;
};
enum class CloseMode : std::uint8_t { Abandon, Commit };

/// Move-only owner of one LIFO scope entry (§7.5). The destructor ends it
/// with Commit, and with Rollback when Commit is refused above an open
/// stream; code that must see a failure calls end() itself.
class CallScope {
public:
  CallScope(CallScope &&other) noexcept;
  CallScope &operator=(CallScope &&other) noexcept;
  ~CallScope();
  CallScope(const CallScope &)            = delete;
  CallScope &operator=(const CallScope &) = delete;
  /// Commit above an open stream is Refused{CommitAboveStream} before any
  /// entry is touched, and the scope stays open. Otherwise ends every entry
  /// above it first, innermost first, then this one. A second end succeeds
  /// and does nothing.
  Result<void> end(ScopeEnd how = ScopeEnd::Commit) noexcept;

private:
  friend class Context;
  CallScope(Context &context, std::uint64_t serial) noexcept
      : context_(&context), serial_(serial) {}
  Context *context_;
  std::uint64_t serial_;
};

class Runtime;
class RevocationList;

class Context {
public:
  ~Context();
  Context(const Context &)            = delete;
  Context &operator=(const Context &) = delete;

  // -- modules ------------------------------------------------------------
  /// Runs the package loader's seven checks, then imports the module into
  /// this arena by importCells (§6.9): a built, unpublished ModuleHandle.
  /// The id is recomputed before any cell is written, so a package whose id
  /// the context already holds writes nothing and returns that generation.
  /// Malformed{MalformedPackage} for a failed check; IdentityMismatch when
  /// the cells hash to an id other than their id row; MissingModule for a
  /// dependency outside the set; OpenScope while a scope is open.
  [[nodiscard]] Result<ModuleHandle>
  verifyAndLink(const PackageView &package,
                const LinkOptions &options) noexcept;
  /// An immutable snapshot of this context's d.stdlib rank.
  [[nodiscard]] Result<ModuleSetHandle> moduleSet() const noexcept;
  [[nodiscard]] Result<ModuleId> lookup(ModuleSetHandle set,
                                        const ModulePath &path) const noexcept;
  [[nodiscard]] Result<SymbolHandle> resolve(ModuleSetHandle set,
                                             const SymbolRef &symbol) noexcept;
  /// Looks the path up, then resolves the key. No string is split.
  [[nodiscard]] Result<SymbolHandle> resolve(ModuleSetHandle set,
                                             const ModulePath &path,
                                             const ExportKey &key) noexcept;
  /// Registry-only, so legal at any time (§7.14).
  [[nodiscard]] RetentionInfo retention() const noexcept;
  /// Publishes @p modules (built by ModuleBuilder::finish) with one link each,
  /// after collecting, and returns the new snapshot. With replaceExistingPath
  /// @p base is consumed and the old generation at each path is retired first
  /// when nothing names it (§7.14). OpenScope while a scope is open.
  [[nodiscard]] Result<PublishResult>
  publish(std::optional<ModuleSetHandle> base,
          std::span<const ModuleHandle> modules,
          const PublishOptions &options) noexcept;
  /// One plain unlink. DependentsLive, writing nothing, while a live
  /// published module depends on @p module. Older snapshots are untouched.
  [[nodiscard]] Result<ModuleSetHandle> retire(ModuleSetHandle base,
                                               const ModuleId &module) noexcept;
  [[nodiscard]] Result<ExportInfo> describe(ModuleSetHandle set,
                                            const SymbolRef &symbol) noexcept;
  [[nodiscard]] Result<ModuleInfo> inspect(ModuleHandle module) noexcept;

  // -- instances ----------------------------------------------------------
  [[nodiscard]] Result<InstanceHandle>
  instantiate(ModuleSetHandle set, const ModuleId &module,
              const InstanceOptions &options) noexcept;
  /// Registry-only: a non-owning handle for a member of the root's
  /// dependency closure, valid until the root's unload (§6.7).
  [[nodiscard]] Result<InstanceHandle>
  dependencyInstance(InstanceHandle root, const ModuleId &module) noexcept;
  /// Rejects new activations of the instance and of its closure.
  [[nodiscard]] Result<void> drain(InstanceHandle instance) noexcept;
  /// OpenScope while any scope or stream is open.
  [[nodiscard]] Result<void> unload(InstanceHandle instance) noexcept;

  // -- capabilities (ext.capabilities, extensions §5, OAF-36) --------------
  /// Marks @p grant and every grant narrowed from it, in whichever instance,
  /// revoked. The effect is at the next entry (arm re-reads the instance's
  /// grants); a call already running is not interrupted. InvalidHandle for a
  /// grant id this context never assigned.
  [[nodiscard]] Result<void> revokeGrant(std::uint64_t grant) noexcept;
  /// The grants instantiate assigned to @p instance, in the order granted.
  [[nodiscard]] std::vector<ScopeGrant>
  grants(InstanceHandle instance) const noexcept;

  // -- scopes and calls ---------------------------------------------------
  [[nodiscard]] Result<CallScope>
  beginScope(const ScopeOptions &options) noexcept;
  /// Registry-only. InvalidHandle if the instance was not instantiated from
  /// the symbol's module. Routine, HostRoutine, Fragment and Generator; a
  /// ClosureTemplate is called through createCallable.
  [[nodiscard]] Result<CallableHandle> bind(SymbolHandle symbol,
                                            InstanceHandle instance) noexcept;
  [[nodiscard]] Invocation invoke(CallScope &scope,
                                  const CallRequest &request) noexcept;
  /// A GraphEntry: always Yielded over its output slots' cells, in order
  /// (§7.6), or Failed{NoSolution} when it ends on its sentinel.
  [[nodiscard]] Invocation run(CallScope &scope,
                               const RunRequest &request) noexcept;
  /// A PredicateSet: opens a logic stream and runs nothing until the first
  /// pull. One Item per solution, one Reference per Unbound argument.
  [[nodiscard]] Result<StreamHandle>
  query(CallScope &scope, const QueryRequest &request) noexcept;
  /// A ClosureTemplate with @p captures, one per CaptureSlot, by the
  /// snapshot of membership (§9.3): a Reference is shared live, a scalar or
  /// text is copied into a fresh cell of the scope. Ends with the scope.
  [[nodiscard]] Result<CallableHandle>
  createCallable(CallScope &scope, SymbolHandle closureTemplate,
                 InstanceHandle instance,
                 std::span<const Value> captures) noexcept;
  /// A Data export: a scalar or text by value, or a copy of its cell tree in
  /// the scope's cells (§7.3), never an alias into the module. A View export
  /// is a ViewHandle over such a copy, when its payload's schema is
  /// registered (§9.5).
  [[nodiscard]] Result<OwnedValue> readExport(CallScope &scope,
                                              SymbolHandle symbol,
                                              InstanceHandle instance) noexcept;
  /// The stream must be the innermost entry (§7.5).
  [[nodiscard]] StreamPull pull(StreamHandle stream,
                                const PullOptions &options) noexcept;
  /// Runs no write scan (§6.4). Succeeds once; a second close is
  /// InvalidHandle.
  [[nodiscard]] Result<void> close(StreamHandle stream,
                                   CloseMode mode) noexcept;

  // -- values -------------------------------------------------------------
  /// Valid until the scope ends; the scope must be innermost.
  [[nodiscard]] Result<CellHandle> makeScalar(CallScope &scope,
                                              const Value &value) noexcept;
  /// OpenScope while a scope is open; valid until released.
  [[nodiscard]] Result<CellHandle> makeScalar(const Value &value) noexcept;
  /// A leaf: text, number, boolean or reference, the text copied out. A
  /// compound term is Refused{WrongValueClass}, an unbound variable
  /// Refused{UnboundVariable}, a reference to a released cell Absent.
  [[nodiscard]] Result<OwnedValue> read(CellHandle cell) noexcept;
  /// Registry-only. Prolog text for a term; a cyclic term is
  /// Refused{CyclicTerm}.
  [[nodiscard]] Result<std::string> renderTerm(CellHandle cell) const noexcept;
  /// Registry-only. A list cell is the term `.` of its head and its tail, and
  /// the end of a list, structural nil, is `[]` with no argument; so a caller
  /// walks a list by reading a cell and forcing its tail. Any other cell with
  /// no argument is a leaf, which `read` answers: Refused{WrongValueClass}, as
  /// a value that is not evaluated yet is. An unbound variable is
  /// Refused{UnboundVariable}. The arguments live as long as @p cell.
  [[nodiscard]] Result<Term> readTerm(CellHandle cell) noexcept;
  [[nodiscard]] Result<OwnedValue> copyValue(const Value &value) noexcept;

  // -- lazy values (ext.lazy, extensions §18.8) -----------------------------
  /// Evaluates @p value, a LazyHandle or a Reference, to its outermost layer,
  /// under a budget as a call has: Returned with a Reference to what it came to
  /// (a LazyHandle for a part of a term, once readTerm takes it apart), or
  /// several for a value that is a stream of them. A body that fails is
  /// Failed{NoSolution}. The value is kept, so a second force runs nothing,
  /// until the entry it was forced under is rolled back. It runs on the
  /// innermost entry, whose end also ends the Reference.
  [[nodiscard]] Invocation force(const Value &value,
                                 const ForceOptions &options) noexcept;
  /// The same, then every part of it, up to vortex.lazy.max_deep_nodes, which
  /// an endless value meets as a Budget fault.
  [[nodiscard]] Invocation forceDeep(const Value &value,
                                     const ForceOptions &options) noexcept;

  /// Releases any handle this context issued; a second release is
  /// InvalidHandle and never a crash. A StreamHandle is closed with Abandon,
  /// so it follows the innermost rule (§7.5).
  template <class Tag>
  [[nodiscard]] Result<void> release(OpaqueHandle<Tag> handle) noexcept {
    if constexpr (std::is_same_v<Tag, StreamTag>)
      return close(handle, CloseMode::Abandon);
    else
      return releaseBits(handle.bits_, kindOf<Tag>());
  }

  struct Impl;

private:
  friend class Runtime;
  friend class CallScope;
  friend class OwnedValue;
  friend struct ContextAccess;
  explicit Context(std::shared_ptr<Impl> impl) noexcept;

  template <class Tag> static constexpr std::uint8_t kindOf() noexcept;
  template <class H> static H handleOf(std::uint64_t bits) noexcept {
    return H{bits};
  }
  template <class H> static std::uint64_t bitsOf(const H handle) noexcept {
    return handle.bits_;
  }
  Result<void> releaseBits(std::uint64_t bits, std::uint8_t kind) noexcept;
  Invocation forceValue(const Value &value, const ForceOptions &options,
                        bool deep) noexcept;

  std::shared_ptr<Impl> impl_;
};

/// The registry tag of each handle kind, so a handle of one kind presented
/// as another is InvalidHandle.
enum class HandleKind : std::uint8_t {
  Module,
  ModuleSet,
  Symbol,
  Instance,
  Callable,
  Stream,
  View,
  Cell,
  Lazy,
};

template <class Tag> constexpr std::uint8_t Context::kindOf() noexcept {
  using K = HandleKind;
  if constexpr (std::is_same_v<Tag, ModuleTag>)
    return static_cast<std::uint8_t>(K::Module);
  else if constexpr (std::is_same_v<Tag, ModuleSetTag>)
    return static_cast<std::uint8_t>(K::ModuleSet);
  else if constexpr (std::is_same_v<Tag, SymbolTag>)
    return static_cast<std::uint8_t>(K::Symbol);
  else if constexpr (std::is_same_v<Tag, InstanceTag>)
    return static_cast<std::uint8_t>(K::Instance);
  else if constexpr (std::is_same_v<Tag, CallableTag>)
    return static_cast<std::uint8_t>(K::Callable);
  else if constexpr (std::is_same_v<Tag, StreamTag>)
    return static_cast<std::uint8_t>(K::Stream);
  else if constexpr (std::is_same_v<Tag, ViewTag>)
    return static_cast<std::uint8_t>(K::View);
  else if constexpr (std::is_same_v<Tag, LazyTag>)
    return static_cast<std::uint8_t>(K::Lazy);
  else
    return static_cast<std::uint8_t>(K::Cell);
}

/// The factory of contexts and the owner of limits. Outlives its contexts.
class Runtime {
public:
  /// Refuses a limit of zero as Malformed: every §7.8 limit is a positive
  /// bound, and zero would read as "nothing may run".
  [[nodiscard]] static Result<std::unique_ptr<Runtime>>
  create(const RuntimeOptions &options) noexcept;
  /// Builds the WorkerContext, runs ContextBase::setup on its VM, mints the
  /// module dimensions, spawns the cursor pool and closes the base region,
  /// all before any mark exists (§7.14).
  [[nodiscard]] Result<std::unique_ptr<Context>>
  createContext(const ContextOptions &options) noexcept;
  [[nodiscard]] const RuntimeLimits &limits() const noexcept { return limits_; }
  /// Registers the schema of a frontend payload namespace (§6.2): a module
  /// whose required payload block names an unregistered namespace, or a
  /// higher version, is refused at finish. Call before creating contexts.
  Runtime *registerPayloadSchema(std::string namespaceId,
                                 std::uint32_t version);
  /// Marks extension @p id as implemented (§17). A module that requires an
  /// extension the runtime has not enabled is refused by name
  /// (Unsupported with an ExtensionDetail), at finish, verifyAndLink and
  /// instantiate; an optional one is ignored. Nothing is enabled by default:
  /// the extension's own installer calls this, from the composition root,
  /// before any context is created. std::invalid_argument for an empty id.
  Runtime *enableExtension(std::string id);
  [[nodiscard]] bool hasExtension(std::string_view id) const noexcept;
  /// The signed revocations every context's linked calls check
  /// (ext.linked-calls, OAF-23). The list only grows, and every context
  /// sees an addition, or a list set later, at its next call.
  Runtime *setRevocations(std::shared_ptr<RevocationList> list);
  [[nodiscard]] std::shared_ptr<RevocationList> revocations() const noexcept;
  /// Implements an execution target (ext.targets, extensions §6): a module that
  /// declares it is verified against its profile and kinds at finish and
  /// verifyAndLink. It turns the extension `ext.targets` on and registers the
  /// declaration's payload schema, since one id is the gate, but it does not
  /// add the two built-in targets: a host that names one target gets that one.
  /// enableExtension("ext.targets") is the call that adds `vortex.vm` and
  /// `vortex.mesh-sealed`. A second target of one id replaces the first.
  /// std::invalid_argument for an empty id. Call before creating contexts.
  Runtime *enableTarget(TargetInfo target);
  [[nodiscard]] bool hasTarget(std::string_view id) const noexcept;
  /// Marks @p kind as enforced (ext.capabilities, extensions §5): a
  /// GrantSpec of an unregistered kind is Refused{ScopeNotEnforced} at
  /// instantiate, and so is a required CapabilityRequest of one, as
  /// Unsupported with an ExtensionDetail. Enabling "ext.capabilities"
  /// registers ScopeKind::Service, the one kind this runtime enforces today
  /// (extensions §5.1); call enableScope directly for any other kind, which
  /// is accepted and attenuated but enforces nothing beyond bookkeeping.
  /// Call before creating contexts.
  Runtime *enableScope(ScopeKind kind);
  [[nodiscard]] bool hasScope(ScopeKind kind) const noexcept;
  ~Runtime();
  Runtime(const Runtime &)            = delete;
  Runtime &operator=(const Runtime &) = delete;

  /// The per-ContextBase write ranges of base-resident generations (§6.4),
  /// built once under a std::once_flag and shared by its contexts, the payload
  /// schemas, and the enabled extensions. Engine-side: defined in
  /// module_runtime.cpp.
  struct Shared;

private:
  explicit Runtime(const RuntimeLimits &limits);
  RuntimeLimits limits_;
  std::unique_ptr<Shared> shared_;
};

} // namespace zigzag::vortex::abi

template <> struct std::hash<zigzag::vortex::abi::ModuleId> {
  [[nodiscard]] std::size_t
  operator()(const zigzag::vortex::abi::ModuleId &id) const noexcept {
    // The id is already a uniform digest, so its leading bytes are a hash.
    std::size_t out = 0;
    for (std::size_t i = 0; i < sizeof(std::size_t); ++i)
      out = (out << 8U) | std::to_integer<std::size_t>(id.sha256[i]);
    return out;
  }
};

template <class Tag> struct std::hash<zigzag::vortex::abi::OpaqueHandle<Tag>> {
  [[nodiscard]] std::size_t operator()(
      const zigzag::vortex::abi::OpaqueHandle<Tag> &handle) const noexcept {
    return std::hash<std::uint64_t>{}(handle.bits_);
  }
};
