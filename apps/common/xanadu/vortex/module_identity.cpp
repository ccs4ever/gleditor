/**
 * @file module_identity.cpp
 * @brief The closure walk and ModuleId digest (vortex-module-abi.md §6.4).
 */
#include "common/xanadu/vortex/module_identity.hpp"

#include <algorithm>
#include <bit>
#include <cstdint>
#include <ranges>
#include <span>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <utility>

#include "common/xanadu/bencode.hpp"
#include "common/xanadu/ops.hpp"
#include "common/xanadu/provenance.hpp"
#include "common/xanadu/spool.hpp"
#include "common/xanadu/vortex/closure_witness.hpp"
#include "common/xanadu/vortex/module_descriptor.hpp"
#include "common/xanadu/vortex/opcode_table.hpp"
#include "common/xanadu/vortex/view_cells.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"
#include "common/xanadu/zigzag/query_scalar.hpp"

namespace zigzag::vortex::abi {

namespace {

using Wire     = xanadu::bencode::Value;
using WireList = xanadu::bencode::List;

// The text of a cell through whatever reader the source needs.
std::string textOf(const Manifold &source, const xanadu::SpanReader *reader,
                   const CellRef cell) {
  return reader != nullptr ? source.textOf(cell, *reader) : std::string{};
}
std::string textOf(const ArenaManifold &source,
                   const xanadu::SpanReader *reader, const CellRef cell) {
  return source.textOf(cell, reader);
}

// One link end of a numbered cell, before its neighbour has an index.
struct Edge {
  std::string dimension;
  DimVector direction;
  CellRef neighbour;
};

// The vouch rule both walks apply: a reference cell is vouched unless it
// names home, which promote maps to the destination's own home unvouched.
template <class Source>
[[nodiscard]] bool vouches(const Source &source, const CellRef cell,
                           const std::optional<CellRef> home) {
  const auto target = source.handleTarget(cell);
  return target && (!home || *target != *home);
}

template <class Source> class ClosureWalker {
public:
  ClosureWalker(const Source &source, const xanadu::SpanReader *reader,
                const ClosureWalkRequest &request)
      : source_(source), reader_(reader), request_(request) {}

  /// The partial walk (§6.4): from @p roots below the module, with the two
  /// extra boundaries, numbering nothing for a digest.
  Result<std::vector<CellRef>>
  runPartial(const std::span<const CellRef> roots) {
    for (const CellRef dim : request_.dimensions)
      dimensionNames_.emplace(dim, textOf(source_, reader_, dim));
    if (auto named = nameDimensions(); !named)
      return std::unexpected(named.error());
    if (auto ops = readOpEnumeration(); !ops)
      return std::unexpected(ops.error());
    partial_ = true;
    for (const CellRef root : roots) partialRoots_.emplace_back(root, "root");
    if (auto walked = walk(); !walked) return std::unexpected(walked.error());
    return visit_;
  }

  Result<ModuleClosure> run() {
    for (const CellRef dim : request_.dimensions)
      dimensionNames_.emplace(dim, textOf(source_, reader_, dim));
    if (!source_.contains(request_.module))
      return std::unexpected(
          fault(FaultKind::MissingModule, "module cell " +
                                              std::to_string(request_.module) +
                                              " is not a cell of the source"));
    if (auto named = nameDimensions(); !named)
      return std::unexpected(named.error());
    if (auto ops = readOpEnumeration(); !ops)
      return std::unexpected(ops.error());

    auto manifest = readManifest();
    if (!manifest) return std::unexpected(manifest.error());
    if (auto walked = walk(); !walked) return std::unexpected(walked.error());

    WireList closure;
    for (const CellRef cell : visit_) {
      auto record = recordOf(cell);
      if (!record) return std::unexpected(record.error());
      closure.push_back(std::move(*record));
    }
    const Wire body   = Wire::dict({{"closure", Wire::list(std::move(closure))},
                                    {"manifest", std::move(*manifest)}});
    const auto digest = ModuleId::fromHex(xanadu::sha256Hex(body.encode()));
    if (!digest)
      return std::unexpected(
          fault(FaultKind::Internal, "the digest is not 64 hex characters"));

    ModuleClosure out;
    out.id        = *digest;
    out.digestSet = visit_;
    out.copySet.push_back(request_.module);
    std::unordered_set<CellRef> copied{request_.module};
    for (const CellRef cell : manifestCells_)
      if (copied.insert(cell).second) out.copySet.push_back(cell);
    for (const CellRef cell : visit_)
      if (copied.insert(cell).second) out.copySet.push_back(cell);
    for (const CellRef cell : out.copySet)
      if (vouches(source_, cell, request_.home)) out.vouched.push_back(cell);
    if (idCell_)
      out.recordedId = ModuleId::fromHex(textOf(source_, reader_, *idCell_));
    return out;
  }

private:
  [[nodiscard]] bool isHome(const CellRef cell) const {
    return request_.home && *request_.home == cell;
  }
  [[nodiscard]] bool isDimension(const CellRef cell) const {
    return dimensionNames_.contains(cell);
  }

  // Finds the dimensions the walk itself steers by. A source missing one of
  // them simply has no edge along it.
  Result<void> nameDimensions() {
    for (const auto &[dim, name] : dimensionNames_) {
      if (name == "d.step")
        step_ = dim;
      else if (name == "d.values")
        values_ = dim;
      else if (name == "d.symbols")
        symbols_ = dim;
      else if (name == "d.spin")
        spin_ = dim;
      else if (name == "d.grab")
        grab_ = dim;
      else if (name == "d.vars")
        vars_ = dim;
      else {
        const auto at = std::ranges::find(kModuleDimensionNames, name);
        if (at != kModuleDimensionNames.end())
          moduleDims_[static_cast<std::size_t>(
              std::distance(kModuleDimensionNames.begin(), at))] = dim;
      }
    }
    return {};
  }

  [[nodiscard]] std::optional<CellRef> along(const CellRef from,
                                             const std::optional<CellRef> dim,
                                             const DimVector dir) const {
    if (!dim) return std::nullopt;
    return source_.linked(from, *dim, dir);
  }
  [[nodiscard]] std::optional<CellRef> field(const CellRef from,
                                             const ModuleDim dim) const {
    return along(from, moduleDims_[static_cast<std::size_t>(dim)],
                 DimVector::POS);
  }
  [[nodiscard]] std::optional<CellRef> moduleDim(const ModuleDim dim) const {
    return moduleDims_[static_cast<std::size_t>(dim)];
  }

  // The cells of `owner +dim` and its `+d.step` chain, bounded by the walk.
  Result<std::vector<CellRef>> chain(const CellRef owner,
                                     const ModuleDim dim) const {
    std::vector<CellRef> out;
    std::unordered_set<CellRef> seen;
    for (auto at = field(owner, dim); at;
         at      = along(*at, step_, DimVector::POS)) {
      if (!seen.insert(*at).second || out.size() > request_.maxCells)
        return std::unexpected(malformed(
            RefusalReason::MalformedDescriptor,
            std::string(kModuleDimensionNames[static_cast<std::size_t>(dim)]) +
                " chain of cell " + std::to_string(owner) + " does not end"));
      out.push_back(*at);
    }
    return out;
  }

  // The op enumeration names the instructions that are this module's own.
  Result<void> readOpEnumeration() {
    const auto record = field(request_.module, ModuleDim::Ops);
    if (!record) return {};
    opsRecord_ = *record;
    std::unordered_set<CellRef> seen;
    for (auto at = along(*record, values_, DimVector::POS); at;
         at      = along(*at, step_, DimVector::POS)) {
      if (!seen.insert(*at).second)
        return std::unexpected(malformed(RefusalReason::MalformedDescriptor,
                                         "the op enumeration does not end"));
      const auto target = source_.handleTarget(*at);
      if (!target)
        return std::unexpected(malformed(RefusalReason::MalformedDescriptor,
                                         "op enumeration member " +
                                             std::to_string(*at) +
                                             " is not a reference cell"));
      ops_.insert(*target);
    }
    return {};
  }

  Result<std::int64_t> intField(const CellRef owner, const ModuleDim dim,
                                const bool optional = false) {
    const auto cell = field(owner, dim);
    if (!cell) {
      if (optional) return std::int64_t{-1};
      return std::unexpected(malformed(
          RefusalReason::MalformedDescriptor,
          "cell " + std::to_string(owner) + " has no " +
              std::string(
                  kModuleDimensionNames[static_cast<std::size_t>(dim)]) +
              " row"));
    }
    manifestCells_.push_back(*cell);
    const auto value = source_.asInt64(*cell);
    if (!value)
      return std::unexpected(malformed(
          RefusalReason::MalformedDescriptor,
          std::string(kModuleDimensionNames[static_cast<std::size_t>(dim)]) +
              " of cell " + std::to_string(owner) + " is not an Int64"));
    return *value;
  }

  Result<bool> boolField(const CellRef owner, const ModuleDim dim) {
    const auto cell = field(owner, dim);
    if (!cell)
      return std::unexpected(malformed(
          RefusalReason::MalformedDescriptor,
          "cell " + std::to_string(owner) + " has no " +
              std::string(
                  kModuleDimensionNames[static_cast<std::size_t>(dim)]) +
              " row"));
    manifestCells_.push_back(*cell);
    const auto value = source_.asBool(*cell);
    if (!value)
      return std::unexpected(malformed(
          RefusalReason::MalformedDescriptor,
          std::string(kModuleDimensionNames[static_cast<std::size_t>(dim)]) +
              " of cell " + std::to_string(owner) + " is not a Bool"));
    return *value;
  }

  // The manifest part of the digest, read straight from its cells and sorted,
  // so the order a producer wrote its records in does not change the id. Its
  // cells, and the header's, join S_copy unnumbered.
  Result<Wire> readManifest() {
    const CellRef module = request_.module;
    for (const ModuleDim header :
         {ModuleDim::Id, ModuleDim::Version, ModuleDim::Origin}) {
      if (const auto cell = field(module, header)) {
        manifestCells_.push_back(*cell);
        if (header == ModuleDim::Id) idCell_ = *cell;
      }
    }
    auto format   = intField(module, ModuleDim::Format);
    auto abiMin   = intField(module, ModuleDim::AbiMin);
    auto abiMajor = intField(module, ModuleDim::AbiMajor);
    if (!format) return std::unexpected(format.error());
    if (!abiMin) return std::unexpected(abiMin.error());
    if (!abiMajor) return std::unexpected(abiMajor.error());

    auto extensions = chain(module, ModuleDim::Extension);
    if (!extensions) return std::unexpected(extensions.error());
    std::vector<std::pair<std::string, bool>> extensionRows;
    for (const CellRef record : *extensions) {
      manifestCells_.push_back(record);
      auto required = boolField(record, ModuleDim::Required);
      if (!required) return std::unexpected(required.error());
      extensionRows.emplace_back(textOf(source_, reader_, record), *required);
    }
    std::ranges::sort(extensionRows);

    auto services = chain(module, ModuleDim::Service);
    if (!services) return std::unexpected(services.error());
    std::vector<std::tuple<std::string, std::int64_t, bool>> serviceRows;
    for (const CellRef record : *services) {
      manifestCells_.push_back(record);
      auto minVersion = intField(record, ModuleDim::MinVersion);
      auto required   = boolField(record, ModuleDim::Required);
      if (!minVersion) return std::unexpected(minVersion.error());
      if (!required) return std::unexpected(required.error());
      serviceRows.emplace_back(textOf(source_, reader_, record), *minVersion,
                               *required);
    }
    std::ranges::sort(serviceRows);

    auto dependencies = chain(module, ModuleDim::Dependency);
    if (!dependencies) return std::unexpected(dependencies.error());
    std::vector<std::pair<std::string, WireList>> dependencyRows;
    for (const CellRef record : *dependencies) {
      manifestCells_.push_back(record);
      auto bindings = chain(record, ModuleDim::Binding);
      if (!bindings) return std::unexpected(bindings.error());
      std::vector<std::tuple<std::string, std::int64_t, std::string>> rows;
      for (const CellRef binding : *bindings) {
        manifestCells_.push_back(binding);
        auto arity = intField(binding, ModuleDim::Arity, true);
        if (!arity) return std::unexpected(arity.error());
        std::string alias;
        if (const auto aliasCell = field(binding, ModuleDim::Alias)) {
          manifestCells_.push_back(*aliasCell);
          alias = "=" + textOf(source_, reader_, *aliasCell);
        }
        if (const auto signature = field(binding, ModuleDim::Signature)) {
          manifestCells_.push_back(*signature);
          alias += ":" + textOf(source_, reader_, *signature);
        }
        rows.emplace_back(textOf(source_, reader_, binding), *arity,
                          std::move(alias));
      }
      std::ranges::sort(rows);
      WireList wireRows;
      for (auto &[name, arity, alias] : rows)
        wireRows.push_back(
            Wire::list({Wire::string(std::move(name)), Wire::integer(arity),
                        Wire::string(std::move(alias))}));
      dependencyRows.emplace_back(textOf(source_, reader_, record),
                                  std::move(wireRows));
    }
    std::ranges::sort(dependencyRows, {},
                      &std::pair<std::string, WireList>::first);

    WireList extensionWire;
    for (auto &[id, required] : extensionRows)
      extensionWire.push_back(Wire::list(
          {Wire::string(std::move(id)), Wire::integer(required ? 1 : 0)}));
    WireList serviceWire;
    for (auto &[id, minVersion, required] : serviceRows)
      serviceWire.push_back(
          Wire::list({Wire::string(std::move(id)), Wire::integer(minVersion),
                      Wire::integer(required ? 1 : 0)}));
    WireList dependencyWire;
    for (auto &[id, bindings] : dependencyRows)
      dependencyWire.push_back(Wire::list(
          {Wire::string(std::move(id)), Wire::list(std::move(bindings))}));
    return Wire::dict({{"abi-major", Wire::integer(*abiMajor)},
                       {"abi-min", Wire::integer(*abiMin)},
                       {"dependencies", Wire::list(std::move(dependencyWire))},
                       {"extensions", Wire::list(std::move(extensionWire))},
                       {"format", Wire::integer(*format)},
                       {"services", Wire::list(std::move(serviceWire))}});
  }

  // A cell's link edges in record order: ascending dimension text, POS before
  // NEG. d.stdlib, d.dims and d.vars are not content, so they are neither
  // recorded nor followed: each is one rank over the whole arena (every
  // module, every dimension, every Vlog variable), so its neighbours are
  // whatever else the arena holds. A variable records its membership instead
  // (recordOf).
  Result<std::vector<Edge>> edgesOf(const CellRef cell) const {
    std::vector<Edge> edges;
    for (const auto &link : source_.dimensionsOf(cell)) {
      if (!present(link.pos) && !present(link.neg)) continue;
      const auto named = dimensionNames_.find(link.dim);
      if (named == dimensionNames_.end())
        return std::unexpected(
            malformed(RefusalReason::MalformedPackage,
                      "cell " + std::to_string(cell) + " links along cell " +
                          std::to_string(link.dim) + " (\"" +
                          textOf(source_, reader_, link.dim) +
                          "\"), which is not on the dimension rank"));
      if (named->second == "d.stdlib" || named->second == "d.dims" ||
          named->second == "d.vars")
        continue;
      if (const auto pos = present(link.pos))
        edges.push_back({named->second, DimVector::POS, *pos});
      if (const auto neg = present(link.neg))
        edges.push_back({named->second, DimVector::NEG, *neg});
    }
    std::ranges::sort(edges, [](const Edge &a, const Edge &b) {
      if (a.dimension != b.dimension) return a.dimension < b.dimension;
      return a.direction == DimVector::POS && b.direction == DimVector::NEG;
    });
    return edges;
  }

  // Another module's cell is any cell other than M with an id row; an
  // instruction is a cell whose value decodes as an opcode and that sits in
  // an instruction chain (a spin or wing edge). A data constant with the
  // same value has neither edge, which is what tells the two apart without
  // the VM's opcode map.
  Result<void> admit(const CellRef cell) const {
    if (moduleDim(ModuleDim::Id) && field(cell, ModuleDim::Id))
      return std::unexpected(
          fault(FaultKind::Unresolved,
                "cell " + std::to_string(cell) + " is another module's cell"));
    if (const auto value = source_.asInt64(cell);
        value && opcodeKindAt(*value) && !ops_.contains(cell)) {
      const bool inChain = along(cell, spin_, DimVector::POS) ||
                           along(cell, spin_, DimVector::NEG) ||
                           along(cell, grab_, DimVector::POS);
      if (inChain)
        return std::unexpected(
            fault(FaultKind::Unresolved,
                  "instruction " + std::to_string(cell) +
                      " is not in this module's op enumeration"));
    }
    return {};
  }

  // Depth first from the roots, numbering each cell on its first visit, with
  // an explicit stack because a +d.step chain may be as long as the bound.
  Result<void> walk() {
    std::vector<std::pair<CellRef, std::string>> roots = partialRoots_;
    if (!partial_)
      for (auto at = along(request_.module, symbols_, DimVector::POS); at;
           at      = along(*at, symbols_, DimVector::POS)) {
        if (roots.size() > request_.maxCells) break;
        roots.emplace_back(*at, "d.symbols");
      }
    if (!partial_)
      for (const ModuleDim dim :
           {ModuleDim::Definition, ModuleDim::Ops, ModuleDim::Payload})
        if (const auto head = field(request_.module, dim))
          roots.emplace_back(
              *head, std::string(
                         kModuleDimensionNames[static_cast<std::size_t>(dim)]));

    std::vector<std::pair<CellRef, std::string>> stack(roots.rbegin(),
                                                       roots.rend());
    while (!stack.empty()) {
      auto [cell, role] = std::move(stack.back());
      stack.pop_back();
      if (index_.contains(cell)) continue;
      if (auto admitted = admit(cell); !admitted) return admitted;
      if (visit_.size() >= request_.maxCells)
        return std::unexpected(
            fault(FaultKind::Budget, "the module closure exceeds " +
                                         std::to_string(request_.maxCells) +
                                         " cells"));
      index_.emplace(cell, static_cast<std::uint32_t>(visit_.size()));
      visit_.push_back(cell);
      roles_.emplace(cell, role);

      auto edges = edgesOf(cell);
      if (!edges) return std::unexpected(edges.error());
      std::vector<std::pair<CellRef, std::string>> next;
      for (const Edge &edge : *edges) {
        const CellRef to = edge.neighbour;
        if (to == request_.module || isDimension(to)) continue;
        // A partial walk takes no sibling export: it does not follow the
        // symbol rank, nor an entry's back edge to the symbol that exports it.
        if (partial_ && edge.dimension == "d.symbols") continue;
        if (partial_ && edge.dimension == "d.values" &&
            edge.direction == DimVector::NEG && field(to, ModuleDim::Kind))
          continue;
        if (isHome(to))
          return std::unexpected(
              fault(FaultKind::Unresolved,
                    "cell " + std::to_string(cell) + " links to home along " +
                        edge.dimension + "; only a reference may name home"));
        next.emplace_back(to, edge.dimension);
      }
      if (const auto target = source_.handleTarget(cell))
        if (*target != request_.module && !isHome(*target) &&
            !isDimension(*target))
          next.emplace_back(*target, "ref");
      for (auto &entry : std::views::reverse(next))
        if (!index_.contains(entry.first)) stack.push_back(std::move(entry));
    }
    return {};
  }

  // How a neighbour is spelled in a record: its visit index, the anchor M,
  // home, or a dimension by name. Never a cell number.
  [[nodiscard]] Wire neighbourOf(const CellRef cell) const {
    if (cell == request_.module) return Wire::string("anchor");
    if (isHome(cell)) return Wire::string("home");
    if (const auto named = dimensionNames_.find(cell);
        named != dimensionNames_.end())
      return Wire::list({Wire::string("dim"), Wire::string(named->second)});
    return Wire::integer(index_.at(cell));
  }

  // A closure value root's freshness witness (closure_witness.hpp): the box
  // its `+d.vortex.epoch` names, holding the epoch the root was minted in. That
  // epoch belongs to the arena the module stands in, not to its code, and an
  // import records it afresh (importCells), so the digest spells it by role:
  // the same module in two arenas, or before and after an import into the
  // arena it was built in, has one id.
  [[nodiscard]] bool isClosureWitness(const CellRef cell) const {
    for (const auto &link : source_.dimensionsOf(cell)) {
      const auto witnessed = present(link.neg);
      if (!witnessed) continue;
      const auto named = dimensionNames_.find(link.dim);
      if (named == dimensionNames_.end() || named->second != viewEpochDimension)
        continue;
      for (const auto &owner : source_.dimensionsOf(*witnessed)) {
        const auto claimed = present(owner.pos);
        if (!claimed) continue;
        const auto claim = dimensionNames_.find(owner.dim);
        if (claim != dimensionNames_.end() &&
            claim->second == runtimeObjectClaimDimensionName &&
            textOf(source_, reader_, *claimed) == closureValueClaimText)
          return true;
      }
    }
    return false;
  }

  Result<Wire> valueOf(const CellRef cell) const {
    const auto slot = source_.slot(cell);
    const auto kind = static_cast<xanadu::ValueKind>(slot->valueKind);
    if (kind == xanadu::ValueKind::Int64 && isClosureWitness(cell))
      return Wire::list({Wire::string("witness")});
    switch (kind) {
    case xanadu::ValueKind::None: {
      const std::string text = textOf(source_, reader_, cell);
      if (text.empty()) return Wire::list({Wire::string("empty")});
      return Wire::list(
          {Wire::string("text"), Wire::string(xanadu::sha256Hex(text))});
    }
    case xanadu::ValueKind::Int64:
      return Wire::list({Wire::string("int"),
                         Wire::integer(source_.asInt64(cell).value_or(0))});
    case xanadu::ValueKind::Bool:
      return Wire::list(
          {Wire::string("bool"),
           Wire::integer(source_.asBool(cell).value_or(false) ? 1 : 0)});
    case xanadu::ValueKind::Double:
      return Wire::list(
          {Wire::string("double"),
           Wire::string(std::to_string(std::bit_cast<std::uint64_t>(
               source_.asDouble(cell).value_or(0.0))))});
    case xanadu::ValueKind::OpHandle: {
      const auto target = source_.handleTarget(cell);
      if (!target)
        return std::unexpected(malformed(
            RefusalReason::MalformedPackage,
            "reference cell " + std::to_string(cell) + " names nothing"));
      return Wire::list({Wire::string("ref"), Wire::string(roles_.at(cell)),
                         neighbourOf(*target)});
    }
    default:
      // A value kind with no portable meaning here (an extern ref, a
      // timestamp, a foreign handle, the arena's absent tag) is hashed by its
      // kind and bits, which is exact and machine-independent.
      return Wire::list({Wire::string("kind"), Wire::integer(slot->valueKind),
                         Wire::string(std::to_string(slot->valueBits))});
    }
  }

  Result<Wire> recordOf(const CellRef cell) const {
    auto value = valueOf(cell);
    if (!value) return std::unexpected(value.error());
    auto edges = edgesOf(cell);
    if (!edges) return std::unexpected(edges.error());
    WireList links;
    for (const Edge &edge : *edges)
      links.push_back(
          Wire::list({Wire::string(edge.dimension),
                      Wire::integer(edge.direction == DimVector::POS ? 1 : -1),
                      neighbourOf(edge.neighbour)}));
    WireList record{Wire::integer(index_.at(cell)), std::move(*value),
                    Wire::list(std::move(links))};
    // Variablehood is membership of the d.vars rank (Vlog), and the rank is
    // not followed, so a variable is marked in its own record.
    if (isVariable(cell)) record.push_back(Wire::string("var"));
    return Wire::list(std::move(record));
  }

  [[nodiscard]] bool isVariable(const CellRef cell) const {
    return vars_ && (source_.linked(cell, *vars_, DimVector::NEG) ||
                     source_.linked(cell, *vars_, DimVector::POS));
  }

  const Source &source_;
  const xanadu::SpanReader *reader_;
  const ClosureWalkRequest &request_;
  std::unordered_map<CellRef, std::string> dimensionNames_;
  std::optional<CellRef> step_, values_, symbols_, spin_, grab_, vars_;
  std::array<std::optional<CellRef>, kModuleDimensionNames.size()>
      moduleDims_{};
  std::optional<CellRef> opsRecord_;
  std::optional<CellRef> idCell_;
  std::unordered_set<CellRef> ops_;
  std::vector<CellRef> manifestCells_;
  std::vector<CellRef> visit_;
  bool partial_{false};
  std::vector<std::pair<CellRef, std::string>> partialRoots_;
  std::unordered_map<CellRef, std::uint32_t> index_;
  std::unordered_map<CellRef, std::string> roles_;
};

} // namespace

std::vector<CellRef>
collectVouchList(const ArenaManifold &source, const CellRef root,
                 const std::span<const CellRef> extraRoots) {
  const auto home = source.homeCell();
  std::vector<CellRef> vouched;
  std::vector<CellRef> frontier{root};
  std::unordered_set<CellRef> queued{root};
  for (const CellRef extra : extraRoots)
    if (source.contains(extra) && !source.isProvenanceCell(extra) &&
        source.holdsOwn(extra) && queued.insert(extra).second)
      frontier.push_back(extra);
  const auto discover = [&](const CellRef next) {
    if (source.contains(next) && !source.isProvenanceCell(next) &&
        queued.insert(next).second)
      frontier.push_back(next);
  };
  for (std::size_t i = 0; i < frontier.size(); ++i) {
    const CellRef current = frontier[i];
    if ((current != root && !isEphemeral(current) &&
         !source.holdsOwn(current)) ||
        source.isProxy(current))
      continue;
    if (source.valueKindOf(current) == xanadu::ValueKind::OpHandle &&
        vouches(source, current, home)) {
      vouched.push_back(current);
      discover(*source.handleTarget(current));
    }
    for (const auto &edge : source.dimensionsOf(current)) {
      if (source.textOf(edge.dim) == "d.dims") continue;
      discover(edge.pos);
      discover(edge.neg);
    }
  }
  return vouched;
}

Result<ModuleClosure> walkModuleClosure(const Manifold &source,
                                        const xanadu::SpanReader &reader,
                                        const ClosureWalkRequest &request) {
  return ClosureWalker<Manifold>(source, &reader, request).run();
}

Result<ModuleClosure> walkModuleClosure(const ArenaManifold &source,
                                        const xanadu::SpanReader *reader,
                                        const ClosureWalkRequest &request) {
  return ClosureWalker<ArenaManifold>(source, reader, request).run();
}

Result<std::vector<CellRef>>
walkPartialClosure(const Manifold &source, const xanadu::SpanReader &reader,
                   const ClosureWalkRequest &request,
                   const std::span<const CellRef> roots) {
  return ClosureWalker<Manifold>(source, &reader, request).runPartial(roots);
}

Result<std::vector<CellRef>> walkPartialClosure(
    const ArenaManifold &source, const xanadu::SpanReader *reader,
    const ClosureWalkRequest &request, const std::span<const CellRef> roots) {
  return ClosureWalker<ArenaManifold>(source, reader, request)
      .runPartial(roots);
}

} // namespace zigzag::vortex::abi
