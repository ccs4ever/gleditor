#include "common/xanadu/vortex/module_capability.hpp"

#include <algorithm>
#include <concepts>
#include <limits>
#include <type_traits>
#include <utility>

#include "common/xanadu/zigzag/cell_views.hpp"

namespace zigzag::vortex::abi {

namespace {

[[nodiscard]] Fault declarationFault(std::string message) {
  return malformed(RefusalReason::MalformedDescriptor, std::move(message));
}

[[nodiscard]] bool accessContained(const Access parent,
                                   const Access child) noexcept {
  // Write includes Read, so a Read parent cannot contain a Write child.
  return parent == Access::Write || child == Access::Read;
}

} // namespace

std::string_view scopeKindName(const ScopeKind kind) noexcept {
  switch (kind) {
  case ScopeKind::Store:
    return "store";
  case ScopeKind::Publication:
    return "publication";
  case ScopeKind::Span:
    return "span";
  case ScopeKind::Endpoint:
    return "endpoint";
  case ScopeKind::Service:
    return "service";
  case ScopeKind::Target:
    return "target";
  }
  return "an unknown kind";
}

std::optional<ScopeKind>
scopeKindFromName(const std::string_view name) noexcept {
  for (const ScopeKind kind :
       {ScopeKind::Store, ScopeKind::Publication, ScopeKind::Span,
        ScopeKind::Endpoint, ScopeKind::Service, ScopeKind::Target})
    if (scopeKindName(kind) == name) return kind;
  return std::nullopt;
}

std::string describeScope(const Scope &scope) {
  const auto named = std::visit(
      []<class T>(const T &each) -> std::string {
        if constexpr (std::is_same_v<T, StoreScope>)
          return each.store;
        else if constexpr (std::is_same_v<T, PublicationScope>)
          return each.publisher;
        else if constexpr (std::is_same_v<T, SpanScope>)
          return each.scroll;
        else if constexpr (std::is_same_v<T, EndpointScope>)
          return each.host;
        else if constexpr (std::is_same_v<T, ServiceScope>)
          return each.service;
        else
          return each.target;
      },
      scope);
  return "the " + std::string{scopeKindName(kindOf(scope))} + " \"" + named +
         "\"";
}

bool isContained(const Scope &parent, const Scope &child) {
  if (kindOf(parent) != kindOf(child)) return false;
  switch (kindOf(parent)) {
  case ScopeKind::Store: {
    const auto &p = std::get<StoreScope>(parent);
    const auto &c = std::get<StoreScope>(child);
    return p.store == c.store && accessContained(p.access, c.access);
  }
  case ScopeKind::Publication: {
    const auto &p = std::get<PublicationScope>(parent);
    const auto &c = std::get<PublicationScope>(child);
    return p.publisher == c.publisher && p.salt == c.salt &&
           accessContained(p.access, c.access);
  }
  case ScopeKind::Span: {
    const auto &p = std::get<SpanScope>(parent);
    const auto &c = std::get<SpanScope>(child);
    return p.scroll == c.scroll && c.start >= p.start &&
           c.start + c.length <= p.start + p.length &&
           accessContained(p.access, c.access);
  }
  case ScopeKind::Endpoint: {
    const auto &p = std::get<EndpointScope>(parent);
    const auto &c = std::get<EndpointScope>(child);
    return p.scheme == c.scheme && p.host == c.host && p.port == c.port;
  }
  case ScopeKind::Service: {
    const auto &p = std::get<ServiceScope>(parent);
    const auto &c = std::get<ServiceScope>(child);
    return p.service == c.service;
  }
  case ScopeKind::Target: {
    const auto &p = std::get<TargetScope>(parent);
    const auto &c = std::get<TargetScope>(child);
    return p.target == c.target;
  }
  }
  return false;
}

// -- the request ---------------------------------------------------------

namespace {

/// The number of scope-field cells a kind writes, in order, so the reader
/// can check a field chain's length before it reads each field's type.
[[nodiscard]] std::size_t fieldCount(const ScopeKind kind) noexcept {
  switch (kind) {
  case ScopeKind::Store:
    return 2;
  case ScopeKind::Publication:
    return 3;
  case ScopeKind::Span:
    return 4;
  case ScopeKind::Endpoint:
    return 3;
  case ScopeKind::Service:
  case ScopeKind::Target:
    return 1;
  }
  return 0;
}

} // namespace

Result<void>
declareCapabilities(ModuleBuilder &builder, VortexCore &source,
                    const ModuleDimensions &dims,
                    const std::span<const CapabilityRequest> requests) {
  if (requests.empty())
    return std::unexpected(
        declarationFault("the capability request of the module is empty"));
  auto &arena       = source.arena();
  const DimRef step = source.dims().step;

  const auto text = [&](const std::string_view value) {
    return arena.makeCell(value);
  };
  const auto integer = [&](const std::int64_t value) {
    return arena.makeScalarCell(value);
  };
  const auto boolean = [&](const bool value) {
    return arena.makeScalarCell(value);
  };
  const auto link = [&](const CellRef from, const DimRef dim,
                        const CellRef to) {
    zigzag::expectWritten(arena.link(from, dim, DimVector::POS, to));
  };
  const auto stepLink = [&](const CellRef from, const CellRef to) {
    zigzag::expectWritten(arena.link(from, step, DimVector::POS, to));
  };

  std::vector<CellRef> records;
  for (const CapabilityRequest &request : requests) {
    const CellRef record = text(scopeKindName(kindOf(request.scope)));
    link(record, dims[ModuleDim::Required], boolean(request.required));

    std::vector<CellRef> fields;
    std::visit(
        [&](const auto &scope) {
          using T = std::remove_cvref_t<decltype(scope)>;
          if constexpr (std::same_as<T, StoreScope>) {
            fields.push_back(text(scope.store));
            fields.push_back(integer(static_cast<std::int64_t>(scope.access)));
          } else if constexpr (std::same_as<T, PublicationScope>) {
            fields.push_back(text(scope.publisher));
            fields.push_back(text(scope.salt));
            fields.push_back(integer(static_cast<std::int64_t>(scope.access)));
          } else if constexpr (std::same_as<T, SpanScope>) {
            fields.push_back(text(scope.scroll));
            fields.push_back(integer(static_cast<std::int64_t>(scope.start)));
            fields.push_back(integer(static_cast<std::int64_t>(scope.length)));
            fields.push_back(integer(static_cast<std::int64_t>(scope.access)));
          } else if constexpr (std::same_as<T, EndpointScope>) {
            fields.push_back(integer(static_cast<std::int64_t>(scope.scheme)));
            fields.push_back(text(scope.host));
            fields.push_back(integer(static_cast<std::int64_t>(scope.port)));
          } else if constexpr (std::same_as<T, ServiceScope>) {
            fields.push_back(text(scope.service));
          } else if constexpr (std::same_as<T, TargetScope>) {
            fields.push_back(text(scope.target));
          }
        },
        request.scope);
    for (std::size_t i = 0; i < fields.size(); ++i) {
      if (i == 0)
        link(record, dims[ModuleDim::ScopeField], fields[i]);
      else
        stepLink(fields[i - 1], fields[i]);
    }
    records.push_back(record);
  }
  const CellRef root = arena.makeCell();
  link(root, dims[ModuleDim::Capability], records.front());
  for (std::size_t i = 1; i < records.size(); ++i)
    stepLink(records[i - 1], records[i]);

  return builder.addPayload({.namespaceId = std::string{kCapabilitiesExtension},
                             .version     = kCapabilitiesPayloadVersion,
                             .required    = false,
                             .root        = root,
                             .opaque      = std::nullopt});
}

namespace {

[[nodiscard]] Result<std::int64_t> intFieldAt(const ArenaManifold &arena,
                                              const CellRef cell,
                                              const std::string &path,
                                              const std::string_view what) {
  const auto value = arena.asInt64(cell);
  if (!value)
    return std::unexpected(declarationFault("the capability request of " +
                                            path + " has a non-Int64 " +
                                            std::string(what)));
  return *value;
}

[[nodiscard]] Result<Access> accessAt(const ArenaManifold &arena,
                                      const CellRef cell,
                                      const std::string &path) {
  auto ordinal = intFieldAt(arena, cell, path, "access field");
  if (!ordinal) return std::unexpected(ordinal.error());
  return enumFromOrdinal<Access>(*ordinal, 2, "d.module.scope-field");
}

[[nodiscard]] Result<Scope> readScope(const ArenaManifold &arena,
                                      const ScopeKind kind,
                                      const std::vector<CellRef> &fields,
                                      const std::string &path) {
  if (fields.size() != fieldCount(kind))
    return std::unexpected(
        declarationFault("the capability request of " + path + " holds a " +
                         std::string(scopeKindName(kind)) + " scope with " +
                         std::to_string(fields.size()) + " fields, and " +
                         std::to_string(fieldCount(kind)) + " are expected"));
  switch (kind) {
  case ScopeKind::Store: {
    auto access = accessAt(arena, fields[1], path);
    if (!access) return std::unexpected(access.error());
    return Scope{
        StoreScope{.store = arena.textOf(fields[0]), .access = *access}};
  }
  case ScopeKind::Publication: {
    auto access = accessAt(arena, fields[2], path);
    if (!access) return std::unexpected(access.error());
    return Scope{PublicationScope{.publisher = arena.textOf(fields[0]),
                                  .salt      = arena.textOf(fields[1]),
                                  .access    = *access}};
  }
  case ScopeKind::Span: {
    auto start  = intFieldAt(arena, fields[1], path, "start field");
    auto length = intFieldAt(arena, fields[2], path, "length field");
    auto access = accessAt(arena, fields[3], path);
    if (!start) return std::unexpected(start.error());
    if (!length) return std::unexpected(length.error());
    if (!access) return std::unexpected(access.error());
    if (*start < 0 || *length < 0)
      return std::unexpected(declarationFault(
          "the capability request of " + path +
          " holds a span scope whose start or length does not fit an "
          "Int64"));
    return Scope{SpanScope{.scroll = arena.textOf(fields[0]),
                           .start  = static_cast<std::uint64_t>(*start),
                           .length = static_cast<std::uint64_t>(*length),
                           .access = *access}};
  }
  case ScopeKind::Endpoint: {
    auto scheme = intFieldAt(arena, fields[0], path, "scheme field");
    auto port   = intFieldAt(arena, fields[2], path, "port field");
    if (!scheme) return std::unexpected(scheme.error());
    if (!port) return std::unexpected(port.error());
    auto decoded = enumFromOrdinal<Scheme>(*scheme, 3, "d.module.scope-field");
    if (!decoded) return std::unexpected(decoded.error());
    if (*port < 0 || *port > std::numeric_limits<std::uint16_t>::max())
      return std::unexpected(declarationFault(
          "the capability request of " + path +
          " holds an endpoint scope whose port does not fit a uint16"));
    return Scope{EndpointScope{.scheme = *decoded,
                               .host   = arena.textOf(fields[1]),
                               .port   = static_cast<std::uint16_t>(*port)}};
  }
  case ScopeKind::Service:
    return Scope{ServiceScope{.service = arena.textOf(fields[0])}};
  case ScopeKind::Target:
    return Scope{TargetScope{.target = arena.textOf(fields[0])}};
  }
  return std::unexpected(
      declarationFault("the capability request of " + path +
                       " holds a scope kind this runtime does not read"));
}

} // namespace

Result<std::vector<CapabilityRequest>>
readCapabilityRequests(const ArenaManifold &arena, const ModuleDimensions &dims,
                       const DimRef step, const CellRef root,
                       const std::uint32_t version, const std::string &path) {
  if (version != kCapabilitiesPayloadVersion)
    return std::unexpected(declarationFault(
        "the capability request of " + path + " is version " +
        std::to_string(version) + ", and this runtime reads version " +
        std::to_string(kCapabilitiesPayloadVersion)));
  const auto records =
      recordChain(arena, root, dims[ModuleDim::Capability], step);
  if (records.empty())
    return std::unexpected(declarationFault("the capability request of " +
                                            path + " has no record"));
  std::vector<CapabilityRequest> out;
  for (const CellRef record : records) {
    const auto kind = scopeKindFromName(arena.textOf(record));
    if (!kind)
      return std::unexpected(declarationFault("the capability request of " +
                                              path + " names an unknown kind " +
                                              arena.textOf(record)));
    const auto requiredCell =
        arena.linked(record, dims[ModuleDim::Required], DimVector::POS);
    const auto required =
        requiredCell ? arena.asBool(*requiredCell) : std::nullopt;
    if (!required)
      return std::unexpected(declarationFault(
          "the capability request of " + path + " has no Bool required row"));
    const auto fields =
        recordChain(arena, record, dims[ModuleDim::ScopeField], step);
    auto scope = readScope(arena, *kind, fields, path);
    if (!scope) return std::unexpected(scope.error());
    out.push_back({.scope = std::move(*scope), .required = *required});
  }
  return out;
}

Result<std::vector<CapabilityRequest>> declaredCapabilityRequests(
    const ArenaManifold &arena, const ModuleDimensions &dims, const DimRef step,
    const std::span<const PayloadBlock> blocks, const std::string &path) {
  for (const PayloadBlock &block : blocks)
    if (block.namespaceId == kCapabilitiesExtension)
      return readCapabilityRequests(arena, dims, step, block.root,
                                    block.version, path);
  return std::vector<CapabilityRequest>{};
}

} // namespace zigzag::vortex::abi
