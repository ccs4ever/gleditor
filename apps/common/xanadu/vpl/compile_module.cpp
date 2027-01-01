/**
 * @file compile_module.cpp
 * @brief A VPL compilation as a module (vortex-module-abi.md §9.5, §11.2):
 *        the result as a View export whose definition is its `vpl.view`
 *        record, so axes, reversed flags, bounds, enclosure and dependencies
 *        travel as cells and references and are never flattened.
 */
#include <algorithm>
#include <iterator>
#include <map>
#include <numeric>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <unordered_set>
#include <utility>
#include <vector>

#include "common/xanadu/vortex/assembly_transaction.hpp"
#include "common/xanadu/vortex/function_value.hpp"
#include "common/xanadu/vortex/lazy_value.hpp"
#include "common/xanadu/vortex/module_builder.hpp"
#include "common/xanadu/vpl/compiler.hpp"
#include "common/xanadu/vpl/lower_decls.hpp"
#include "common/xanadu/vpl/lower_support.hpp"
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

std::pair<ViewCells, CellRef> VPLCompiler::compilePart(const ModulePart &part) {
  const auto cells = [&] {
    if (!part.program.arguments().empty())
      return compileFunction(part.name, part.program);
    compileResult(part.program);
    if (lastResultDimensionValues_)
      throw std::invalid_argument(
          "a dimension value is compile-time structure with no cells to export "
          "as a view");
    if (lastResultCells_.size() != 1)
      throw std::invalid_argument("a VPL module exports exactly one result");
    LowerContext ctx(*this);
    return lower::emitViewCells(ctx, lastResultCells_.front());
  }();
  return {cells, emitOp(zigzag::vortex::OpcodeKind::Halt, "#HALT")};
}

VPLCompiler::ModuleParts
VPLCompiler::compileModule(const Program &program,
                           const CompilationOptions &options,
                           const ViewPayloadDimensions &fields) {
  const auto &build = *options.module;
  const auto parts  = modulePartsOf(program, build.view);
  auto builder =
      checked(abi::ModuleBuilder::create(core_, build.path, build.version));
  std::optional<CellRef> halt;
  std::vector<abi::LeftOut> leftOut;
  const bool terms = mayHoldTerms_;
  for (const auto &part : parts) {
    mayHoldTerms_      = terms || !part.program.arguments().empty();
    const auto opCount = allOps_.size();
    const auto sites   = std::ssize(pendingLinkSites_);
    // Repeated while a version of a function has no meaning (compile).
    std::optional<std::pair<ViewCells, CellRef>> compiled;
    for (bool again = true; std::exchange(again, false);) {
      zigzag::vortex::AssemblyTransaction attempt(vm_);
      start(options);
      try {
        compiled = compilePart(part);
        attempt.commit();
      } catch (const std::exception &error) {
        refusal_ = error.what();
        allOps_.resize(opCount);
        pendingLinkSites_.erase(std::next(pendingLinkSites_.begin(), sites),
                                pendingLinkSites_.end());
        again = !version_.empty() && skippedVersions_.insert(version_).second;
      }
    }
    if (compiled) {
      recordPart(builder, part, compiled->first, fields);
      halt = compiled->second;
    } else {
      // The others can still be called.
      leftOut.push_back({.name = part.name, .why = refusal_});
    }
  }
  version_.clear();
  if (!halt) throw std::invalid_argument(leftOut.front().why);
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
  return {.module  = std::move(builder),
          .halt    = *halt,
          .leftOut = std::move(leftOut)};
}

void VPLCompiler::recordPart(abi::ModuleBuilder &builder,
                             const ModulePart &part, const ViewCells &cells,
                             const ViewPayloadDimensions &fields) {
  const auto &arguments = part.program.arguments();
  if (arguments.empty()) recordView(builder, part.name, fields);
  for (const CellRef op : cells.ops) checked(builder.addOp(op));
  const auto halt      = checked(builder.addDefinition(cells.halt));
  const auto out       = checked(builder.addDefinition(cells.out));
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
          .payloads = signature
                          ? std::vector{abi::signaturePayload(core_, *signature)}
                          : std::vector<abi::PayloadBlock>{}}));
  };
  generate(arguments.empty() ? abi::viewCellsKey(part.name) : part.name,
           cells.entry);
  generate(abi::viewListKey(part.name), cells.listEntry);
}

void VPLCompiler::recordView(abi::ModuleBuilder &builder,
                             const std::string &name,
                             const ViewPayloadDimensions &fields) {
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
      builder.addExport({.key        = name,
                         .kind       = abi::SymbolKind::View,
                         .definition = entry,
                         .payloads = {{.namespaceId = std::string{kViewPayload},
                                       .version     = kViewPayloadVersion,
                                       .required    = true,
                                       .root        = record,
                                       .opaque      = {}}}}));
}

WrittenAnswers VPLCompiler::compileVersions(
    const std::string &name, lower::FunctionBody &body,
    const std::vector<std::string> &names,
    const std::vector<std::size_t> &shaped,
    const gleditor::cpp26::function_ref<CellRef()> result) {
  // Each version starts from what the program starts from.
  const auto around     = version_;
  const auto bindings   = varBindings_;
  const auto axes       = varAxes_;
  const auto reversed   = varReversed_;
  const auto bounds     = varBounds_;
  const auto enclosed   = varEnclosed_;
  const auto dimensions = varDimensionValues_;
  const auto restore    = [&] {
    varBindings_        = bindings;
    varAxes_            = axes;
    varReversed_        = reversed;
    varBounds_          = bounds;
    varEnclosed_        = enclosed;
    varDimensionValues_ = dimensions;
  };
  WrittenAnswers out(std::size_t{1} << shaped.size());
  for (std::size_t version = 0; version < out.size(); ++version) {
    auto called = around + "/" + name + "/" + std::to_string(version);
    if (skippedVersions_.contains(called)) continue;
    version_ = std::move(called);
    std::vector<bool> ranks(names.size());
    for (std::size_t bit = 0; bit < shaped.size(); ++bit)
      ranks[shaped[bit]] = (version >> bit & 1U) != 0;
    restore();
    const auto values = body.begin(names, ranks);
    for (std::size_t index = 0; index < names.size(); ++index) {
      const auto &argument   = names[index];
      varBindings_[argument] = values[index];
      varReversed_.erase(argument);
      varBounds_.erase(argument);
      varEnclosed_.erase(argument);
      varDimensionValues_.erase(argument);
      if (const auto found = rankAxes_.find(values[index]);
          found != rankAxes_.end())
        varAxes_[argument] = found->second;
      else
        varAxes_.erase(argument);
    }
    const CellRef answer = result();
    body.end(answer);
    const auto found = rankAxes_.find(answer);
    out[version]     = found == rankAxes_.end() ? 0 : found->second.size();
  }
  restore();
  version_ = around;
  if (std::ranges::none_of(
          out, [](const auto &valence) { return valence.has_value(); }))
    throw std::invalid_argument(refusal_);
  return out;
}

ViewCells VPLCompiler::compileFunction(const std::string &name,
                                       const Program &program) {
  std::vector<std::string> names;
  // The arguments that may each be one value or a list.
  std::vector<std::size_t> shaped;
  for (const auto &argument : program.arguments()) {
    if (!argument.function) shaped.push_back(names.size());
    names.push_back(argument.name);
  }
  LowerContext ctx(*this);
  lower::FunctionBody body(ctx, names.size());
  std::ignore = compileVersions(name, body, names, shaped, [&] {
    const auto result = compileProgram(program);
    if (!result || lastResultDimensionValues_)
      throw std::invalid_argument("a VPL function answers an array");
    return *result;
  });
  return body.finish();
}

CellRef
VPLCompiler::compileWritten(const std::string &name,
                            const std::optional<std::size_t> arguments) {
  using zigzag::vortex::OpcodeKind;
  using zigzag::vortex::RoutineAssembler;
  const auto &function = written_->find(name)->second;
  const std::size_t reads{function.dyadic ? 2U : 1U};
  const std::size_t arity = arguments.value_or(reads);
  if (arity < reads || arity > 2)
    throw std::invalid_argument(
        "VPL: a function in braces that reads " +
        std::string{function.dyadic ? "⍺ takes two arguments, and "
                                    : "no ⍺ takes one argument or two, and "} +
        std::to_string(arity) + (arity == 1 ? " is" : " are") + " passed here");

  LowerContext ctx(*this);
  // What the names it reads hold now goes with it, by value. A dimension is no
  // value of the run, so it stays the name's.
  struct Captured {
    std::string name;
    CellRef stream;
    std::size_t valence{0};
    CellRef cell;
    /// What it answers, where it is such a function itself.
    std::optional<WrittenAnswers> written;
  };
  std::vector<Captured> captured;
  for (const auto &each : function.names) {
    const auto bound = varBindings_.find(each);
    if (bound == varBindings_.end() || !bound->second ||
        varDimensionValues_.contains(each))
      continue;
    const auto cell =
        requireCompiledCell(compileNode(IdentifierExpr({}, each)));
    const auto *written = ctx.writtenAnswers(cell);
    captured.push_back(
        {.name    = each,
         .stream  = lower::capturedStream(ctx, each, cell),
         .valence = ctx.valenceOf(cell),
         .cell    = core_.arena().makeCell(),
         .written = written ? std::optional{*written} : std::nullopt});
  }

  // Its code is a subroutine that a frame of its own calls, which the run of
  // the program never comes to.
  const auto around = std::exchange(currentOp_, std::nullopt);
  auto beside       = std::exchange(innerCode_, {});
  const auto first  = entryOp_;
  const auto begin  = allOps_.size();
  const auto entry  = emitOp(OpcodeKind::Nop, "#FUNCTION_IN_BRACES");
  const std::vector<std::string> names =
      arity == 1 ? std::vector{std::string{kRightArgument}}
                 : std::vector{std::string{kLeftArgument},
                               std::string{kRightArgument}};
  std::vector<std::size_t> shaped(arity);
  std::ranges::iota(shaped, 0);
  lower::FunctionBody body(ctx, arity, true);
  const bool inside = std::exchange(inWritten_, true);
  const auto outer  = std::tuple{varBindings_, varAxes_, varReversed_,
                                varBounds_, varEnclosed_};
  for (const auto &each : captured) {
    const CellRef value =
        lower::capturedValue(ctx, each.name, each.cell, each.valence);
    if (each.written) writtenValues_[value] = *each.written;
    varBindings_[each.name] = value;
    varReversed_.erase(each.name);
    varBounds_.erase(each.name);
    if (const auto axes = rankAxes_.find(value); axes != rankAxes_.end())
      varAxes_[each.name] = axes->second;
    else
      varAxes_.erase(each.name);
  }
  auto answered = compileVersions(name, body, names, shaped, [&] {
    const auto result = compileNode(*function.body);
    if (!result || dimensionValues_.contains(*result))
      throw std::invalid_argument("a VPL function answers an array");
    return *result;
  });
  std::tie(varBindings_, varAxes_, varReversed_, varBounds_, varEnclosed_) =
      outer;
  inWritten_         = inside;
  const auto answers = body.finishCall();
  const auto end     = allOps_.size();
  // Inside a frame the VM refuses an op with nothing after it.
  emitOp(OpcodeKind::Nop, "#FUNCTION_NEVER");
  beside.emplace_back(begin, allOps_.size());
  currentOp_ = around;
  entryOp_   = first;

  // Every cell the code writes is the call's own. The functions inside it run
  // in frames of their own, which own theirs: this one would otherwise need
  // slots for all of them, once for each of its versions.
  std::vector<CellRef> owned = body.arguments();
  for (const auto &each : captured) owned.push_back(each.cell);
  std::unordered_set<CellRef> known(owned.begin(), owned.end());
  std::vector<CellRef> content;
  std::unordered_set<CellRef> opened;
  auto inner = innerCode_.begin();
  for (std::size_t index = begin; index < end; ++index) {
    if (inner != innerCode_.end() && index == inner->first) {
      index = inner++->second - 1;
      continue;
    }
    const CellRef op = allOps_[index];
    for (const CellRef cell : core_.outputsOf(op))
      if (known.insert(cell).second) owned.push_back(cell);
    const auto inputs = core_.inputsOf(op);
    if (vm_.getOpcodeKind(op) != OpcodeKind::Value || inputs.size() != 4)
      continue;
    if (known.insert(inputs.front()).second) owned.push_back(inputs.front());
    if (opened.insert(inputs.front()).second) content.push_back(inputs.front());
  }
  const auto call = [&](RoutineAssembler &as,
                        const std::span<const CellRef> kept,
                        const std::span<const CellRef> given) {
    for (const CellRef cell : owned) as.own(cell);
    // The code writes the content of its cells, which a frame gives no cell to
    // write until this op has.
    if (!content.empty())
      as.op(OpcodeKind::Force,
            std::array{as.zero(), as.constant(zigzag::vortex::lazyHeldResult |
                                              zigzag::vortex::lazyKeep)},
            content);
    for (std::size_t i = 0; i < captured.size(); ++i)
      as.copyRef(kept[i], captured[i].cell);
    for (std::size_t i = 0; i < given.size(); ++i)
      as.copyRef(given[i], body.arguments()[i]);
    as.op(OpcodeKind::Call, {entry});
    // One solution for each answer.
    const CellRef iterator = as.local();
    const CellRef item     = as.local();
    const CellRef there    = as.local();
    const auto next        = as.label();
    const auto none        = as.label();
    const auto found       = as.label();
    as.op(OpcodeKind::StreamBegin, {answers}, {iterator});
    as.placeLabel(next);
    as.op(OpcodeKind::IteratorNext, {iterator}, {item, there});
    as.branchUnless(there, none);
    as.op(OpcodeKind::Choice, {next.op});
    as.jump(found).placeLabel(none);
    as.op(OpcodeKind::Fail, {});
    as.placeLabel(found);
    return item;
  };
  innerCode_      = std::move(beside);
  const auto made = abi::solutionFunction(core_, vm_, "in braces",
                                          captured.size(), arity, call);
  if (!made)
    throw std::invalid_argument("VPL: a function in braces: " +
                                made.error().message);
  const CellRef value  = functionOf(*made);
  const CellRef create = *currentOp_;
  for (const auto &each : captured) emitInput(create, each.stream);
  const CellRef held   = lower::functionValue(ctx, value);
  writtenValues_[held] = std::move(answered);
  return held;
}

} // namespace xanadu::vpl
