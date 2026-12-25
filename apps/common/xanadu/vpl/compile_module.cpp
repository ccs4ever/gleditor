/**
 * @file compile_module.cpp
 * @brief A VPL compilation as a module (vortex-module-abi.md §9.5, §11.2):
 *        the result as a View export whose definition is its `vpl.view`
 *        record, so axes, reversed flags, bounds, enclosure and dependencies
 *        travel as cells and references and are never flattened.
 */
#include <algorithm>
#include <map>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "common/xanadu/vortex/module_builder.hpp"
#include "common/xanadu/vpl/compiler.hpp"
#include "common/xanadu/vpl/lower_decls.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"

namespace xanadu::vpl {

using zigzag::CellRef;
using zigzag::DimVector;
namespace abi = zigzag::vortex::abi;

namespace {

template <class T> T checked(abi::Result<T> result) {
  if (!result) throw std::invalid_argument(result.error().message);
  if constexpr (!std::is_void_v<T>) return std::move(*result);
}

/// What a function that takes functions publishes, so a caller passes one
/// where it has a name alone; nothing when it takes none, or calls one with
/// different numbers of arguments.
std::optional<abi::Signature>
signatureOf(const std::span<const ProgramArgument> arguments) {
  if (std::ranges::none_of(arguments, &ProgramArgument::function))
    return std::nullopt;
  abi::Signature out{
      .parameters = {}, .answer = {}, .count = abi::AnswerCount::Any};
  for (const auto &argument : arguments) {
    abi::SignatureType type;
    if (argument.function) {
      if (!argument.arity) return std::nullopt;
      // Its parameters, then its answer.
      type = {.kind  = abi::SignatureType::Kind::Function,
              .name  = {},
              .parts = std::vector<abi::SignatureType>(*argument.arity + 1),
              .count = abi::AnswerCount::Any};
    }
    out.parameters.push_back({.type = std::move(type), .several = false});
  }
  return out;
}

} // namespace

ViewPayloadDimensions
ensureViewPayloadDimensions(zigzag::vortex::VortexCore &core) {
  return {.origin     = core.resolveDimension("d.vpl.view-origin"),
          .axis       = core.resolveDimension("d.vpl.view-axis"),
          .negward    = core.resolveDimension("d.vpl.view-negward"),
          .reversed   = core.resolveDimension("d.vpl.view-reversed"),
          .bound      = core.resolveDimension("d.vpl.view-bound"),
          .enclosed   = core.resolveDimension("d.vpl.view-enclosed"),
          .dependency = core.resolveDimension("d.vpl.view-dependency")};
}

void registerPayloadSchemas(abi::Runtime &runtime) {
  runtime.registerPayloadSchema(std::string{kViewPayload}, kViewPayloadVersion);
}

abi::ModuleBuilder
VPLCompiler::recordModule(const CompilationOptions::ModuleBuild &build,
                          const ViewPayloadDimensions &fields,
                          const std::optional<ViewCells> &cells,
                          const std::span<const ProgramArgument> arguments) {
  auto builder =
      checked(abi::ModuleBuilder::create(core_, build.path, build.version));
  if (arguments.empty()) recordView(builder, build, fields);
  if (cells) {
    for (const CellRef op : cells->ops) checked(builder.addOp(op));
    const auto halt      = checked(builder.addDefinition(cells->halt));
    const auto out       = checked(builder.addDefinition(cells->out));
    const auto signature = signatureOf(arguments);
    const auto generate  = [&](std::string key, const CellRef entry) {
      checked(builder.addExport(
          {.key        = std::move(key),
            .kind       = abi::SymbolKind::Generator,
            .definition = checked(builder.addDefinition(entry)),
            .routine =
               abi::RoutineDescriptor{
                    .convention = abi::CallConvention::WingRoutine,
                    .parameters =
                       std::vector<abi::FormalParameter>(arguments.size()),
                    .results      = {abi::ResultPort{}},
                    .captures     = {},
                    .namedActuals = abi::NamedActuals::Refuse,
                    .yield = abi::YieldPoint{.haltOp = halt, .outCell = out}},
            .payloads =
               signature ? std::vector{abi::signaturePayload(core_, *signature)}
                          : std::vector<abi::PayloadBlock>{}}));
    };
    generate(arguments.empty() ? abi::viewCellsKey(build.view) : build.view,
             cells->entry);
    generate(abi::viewListKey(build.view), cells->listEntry);
  }
  // Each imported verb's call is a LinkedCall whose holder names a binding
  // row of its dependency (OAF-23): one dependency per module, one binding
  // per distinct export, then a link site per call.
  std::vector<abi::ModuleId> order;
  std::map<abi::ModuleId, std::vector<abi::ExportKey>> keys;
  for (const auto &site : pendingLinkSites_) {
    auto [it, fresh] = keys.try_emplace(site.id);
    if (fresh) order.push_back(site.id);
    if (std::ranges::find(it->second, site.key) == it->second.end())
      it->second.push_back(site.key);
  }
  for (const auto &id : order) {
    std::vector<abi::ImportBinding> bindings;
    for (const auto &key : keys.at(id))
      bindings.push_back({.remote = abi::ExportKey{key}, .localAlias = {}});
    checked(builder.addDependency(id, bindings));
  }
  for (const auto &site : pendingLinkSites_)
    checked(
        builder.addLinkSite(site.holder, site.id, abi::ExportKey{site.key}));
  for (const CellRef op : allOps_) checked(builder.addOp(op));
  return builder;
}

void VPLCompiler::recordView(abi::ModuleBuilder &builder,
                             const CompilationOptions::ModuleBuild &build,
                             const ViewPayloadDimensions &fields) {
  if (lastResultDimensionValues_)
    throw std::invalid_argument(
        "a dimension value is compile-time structure with no cells to export "
        "as a view");
  if (lastResultCells_.size() != 1)
    throw std::invalid_argument("a VPL module exports exactly one result");
  auto &arena      = core_.arena();
  const auto &dims = core_.dims();
  const auto link  = [&](const CellRef from, const zigzag::DimRef dim,
                        const CellRef to) {
    zigzag::expectWritten(arena.link(from, dim, DimVector::POS, to));
  };
  const auto reference = [&](const CellRef target) {
    const auto made = core_.makeReference(target);
    if (!made)
      throw std::invalid_argument("cell " + std::to_string(target) +
                                  " of the view cannot be referenced");
    return *made;
  };
  // Links @p cells as `owner +dim`, then a +d.step chain.
  const auto chain = [&](const CellRef owner, const zigzag::DimRef dim,
                         const std::vector<CellRef> &cells) {
    for (std::size_t i = 0; i < cells.size(); ++i)
      link(i == 0 ? owner : cells[i - 1], i == 0 ? dim : dims.step, cells[i]);
  };

  const CellRef record = arena.makeCell();
  link(record, fields.origin, reference(lastResultCells_.front()));
  std::vector<CellRef> axes;
  for (std::size_t index = 0; index < lastResultAxes_.size(); ++index) {
    const auto &axis   = lastResultAxes_[index];
    const CellRef cell = reference(axis.dim);
    link(cell, fields.negward, arena.makeScalarCell(axis.isNegward()));
    link(cell, fields.reversed,
         arena.makeScalarCell(index < lastResultReversed_.size() &&
                              lastResultReversed_[index]));
    if (index < lastResultBounds_.size() && lastResultBounds_[index])
      link(cell, fields.bound, reference(*lastResultBounds_[index]));
    axes.push_back(cell);
  }
  chain(record, fields.axis, axes);
  link(record, fields.enclosed, arena.makeScalarCell(lastResultEnclosed_));
  std::vector<CellRef> dependencies;
  for (const CellRef source : lastResultDependencies_)
    dependencies.push_back(reference(source));
  chain(record, fields.dependency, dependencies);

  const auto entry = checked(builder.addDefinition(record));
  checked(
      builder.addExport({.key        = build.view,
                         .kind       = abi::SymbolKind::View,
                         .definition = entry,
                         .payloads = {{.namespaceId = std::string{kViewPayload},
                                       .version     = kViewPayloadVersion,
                                       .required    = true,
                                       .root        = record,
                                       .opaque      = {}}}}));
}

ViewCells VPLCompiler::compileFunction(const Program &program) {
  std::vector<std::string> names;
  // The arguments that may each be one value or a list.
  std::vector<std::size_t> shaped;
  for (const auto &argument : program.arguments()) {
    if (!argument.function) shaped.push_back(names.size());
    names.push_back(argument.name);
  }
  LowerContext ctx(*this);
  lower::FunctionBody body(ctx, names.size());
  // Each version starts from what the program starts from.
  const auto bindings   = varBindings_;
  const auto axes       = varAxes_;
  const auto reversed   = varReversed_;
  const auto bounds     = varBounds_;
  const auto enclosed   = varEnclosed_;
  const auto dimensions = varDimensionValues_;
  for (std::size_t version = 0; version < (std::size_t{1} << shaped.size());
       ++version) {
    if (skippedVersions_.contains(version)) continue;
    version_ = version;
    std::vector<bool> ranks(names.size());
    for (std::size_t bit = 0; bit < shaped.size(); ++bit)
      ranks[shaped[bit]] = (version >> bit & 1U) != 0;
    varBindings_        = bindings;
    varAxes_            = axes;
    varReversed_        = reversed;
    varBounds_          = bounds;
    varEnclosed_        = enclosed;
    varDimensionValues_ = dimensions;
    const auto values   = body.begin(names, ranks);
    for (std::size_t index = 0; index < names.size(); ++index) {
      varBindings_[names[index]] = values[index];
      if (const auto found = rankAxes_.find(values[index]);
          found != rankAxes_.end())
        varAxes_[names[index]] = found->second;
    }
    const auto result = compileProgram(program);
    if (!result || lastResultDimensionValues_)
      throw std::invalid_argument("a VPL function answers an array");
    body.end(*result);
  }
  version_.reset();
  return body.finish();
}

} // namespace xanadu::vpl
