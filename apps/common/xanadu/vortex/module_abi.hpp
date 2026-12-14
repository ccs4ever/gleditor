/**
 * @file module_abi.hpp
 * @brief The consumer surface of the Vortex module ABI: identities, keys,
 *        descriptors and faults (vortex-module-abi.md §6.1, §7, §9).
 *
 * Names no CellRef, DimRef, arena, VM or core, and includes only fault_kind,
 * predicate_key and the standard library, so a host or frontend can name a
 * module, a symbol, a descriptor or a fault without the engine headers. The
 * producer side, which does name cells, is module_builder.hpp.
 *
 * OAF-11b declares the value types the module data layer reads and writes;
 * the Runtime, Context and handle surface of §7.2 joins them in OAF-11c.
 */
#pragma once

#include <array>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "common/xanadu/vortex/fault_kind.hpp"
#include "common/xanadu/vortex/predicate_key.hpp"

namespace zigzag::vortex::abi {

using zigzag::vortex::ContractViolationKind;
using zigzag::vortex::FaultKind;
using zigzag::vortex::logic::PredicateKey;

struct AbiVersion {
  std::uint32_t major;
  std::uint32_t minor;
  friend constexpr bool operator==(const AbiVersion &,
                                   const AbiVersion &) = default;
};
inline constexpr AbiVersion kAbiVersion{1, 0};

/// The module manifest format (§15: format 0 with OAF-11, nothing persists it).
inline constexpr std::int64_t kModuleManifestFormat = 0;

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

/// §7.6.
enum class CallConvention : std::uint8_t {
  FrameRoutine,
  WingRoutine,
  Fragment,
  Host,
};
inline constexpr std::int64_t kCallConventionCount = 4;

/// Cell, Stream and Groups are FramePortKind (vortex_vm.hpp).
enum class ParamClass : std::uint8_t { Cell, Stream, Groups };
inline constexpr std::int64_t kParamClassCount = 3;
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

/// A read-only snapshot of a module's records (§7.13).
struct ModuleInfo {
  std::optional<ModuleId> id; ///< absent before the id row is written
  ModulePath path;
  std::string version;
  std::int64_t format{kModuleManifestFormat};
  AbiVersion abi{kAbiVersion};
  std::vector<DependencyInfo> dependencies;
  std::vector<ExportInfo> exports;
  std::vector<ServiceRequirement> services;
  std::vector<ExtensionRequirement> extensions;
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
};

/// Legal on Refused, Malformed and Unsupported.
struct RefusalDetail {
  RefusalReason reason;
};
/// Unsupported: the extension id.
struct ExtensionDetail {
  std::string id;
};
/// DependentsLive: one live dependent.
struct DependentDetail {
  ModuleId dependent;
};

/// BudgetDetail, ContractDetail and WriteDetail join with the context's fault
/// mapping in OAF-11c.
using FaultDetail = std::variant<std::monostate, RefusalDetail, ExtensionDetail,
                                 DependentDetail>;

struct Fault {
  FaultKind kind{FaultKind::Internal};
  FaultDetail detail;
  std::optional<SymbolRef> blame; ///< module and export, where known
  std::string message;            ///< display only; never classify by this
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

/// The RefusalReason a fault carries, if any.
[[nodiscard]] inline std::optional<RefusalReason>
refusalOf(const Fault &fault) noexcept {
  if (const auto *detail = std::get_if<RefusalDetail>(&fault.detail))
    return detail->reason;
  return std::nullopt;
}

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
