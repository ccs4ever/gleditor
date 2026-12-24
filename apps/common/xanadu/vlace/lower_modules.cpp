/**
 * @file lower_modules.cpp
 * @brief Card L9: a vlace program as a module, `import` on the module
 *        resolver, and the prelude as a module (vortex-module-abi.md §11.6).
 *
 * A module's exports are its top-level functions, each the global's forced
 * thunk (a Data export), and its data constructors, each a constructor record
 * (a Data export with a `vlace.constructor` payload). An import finds the
 * module by its exact path and each export by its whole key on the core it
 * compiles into; nothing is matched by a prefix or found by a first match.
 */
#include <algorithm>
#include <map>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <variant>
#include <vector>

#include "common/xanadu/vlace/compiler.hpp"
#include "common/xanadu/vlace/kernel.hpp"
#include "common/xanadu/vlace/lower_cards.hpp"
#include "common/xanadu/vlace/parser.hpp"
#include "common/xanadu/vlace/prelude.hpp"
#include "common/xanadu/vlace/types.hpp"
#include "common/xanadu/vortex/module_descriptor.hpp"
#include "common/xanadu/vortex/module_link.hpp"
#include "common/xanadu/vortex/module_loader.hpp"
#include "common/xanadu/vortex/opcode_table.hpp"
#include "common/xanadu/zigzag/cell_views.hpp"

namespace xanadu::vlace {

namespace abi = zigzag::vortex::abi;
using zigzag::CellRef;
using zigzag::DimVector;
using zigzag::vortex::CellValue;
using zigzag::vortex::ClosureCallMode;
using zigzag::vortex::FramePortKind;
using zigzag::vortex::OpcodeKind;

namespace {

/// The payload that carries an export's type scheme as text (OAF-23 step 3):
/// an importer's checker reads it, so an imported name is typed by the module
/// it comes from. Not required: a runtime that ignores it still runs the code.
constexpr std::string_view typesPayload     = "vlace.types";
constexpr std::uint32_t typesPayloadVersion = 1;

/// The payload that carries a function's lazy value (§11.6, amended
/// 2026-12-23): its export is a Generator another frontend calls, and a
/// VLACE importer binds the value this names instead, as it binds Data.
constexpr std::string_view valuePayload     = "vlace.value";
constexpr std::uint32_t valuePayloadVersion = 1;

/// Whether @p exported is a VLACE function's: a callable whose value a VLACE
/// importer binds lazily.
bool carriesValue(const abi::ExportInfo &exported) {
  return std::ranges::any_of(exported.payloads,
                             [](const abi::PayloadInfo &payload) {
                               return payload.namespaceId == valuePayload;
                             });
}

/// Another frontend's Routine or Generator that an `import` named, called as
/// a curried function of its arity (OAF-23 step 2), and the call sites a
/// module build links.
struct ModulesState {
  struct Foreign {
    abi::ImportTarget target; ///< a predicate's other arities ride on it
    std::size_t arity{0};
    bool view{false};
  };
  struct Site {
    CellRef holder;
    abi::ModuleId id;
    abi::ExportKey key;
  };
  std::map<std::string, Foreign, std::less<>> foreign;
  bool building{false};
  /// Whether the module's code reads a value through LinkedValue, which
  /// needs ext.linked-calls even with no link site.
  bool linkedValues{false};
  std::vector<Site> sites;
};

ModulesState &modules(lower::LowerContext &ctx) {
  return ctx.state().cardState<ModulesState>(lower::Card::Modules);
}

/// The payload a data-constructor export carries, so an importer tells it
/// from a function by structure, not by the case of its name.
constexpr std::string_view constructorPayload     = "vlace.constructor";
constexpr std::uint32_t constructorPayloadVersion = 1;

/// The std:xanadu verbs are the runtime's built-in table (L7), not a module
/// yet: importing it names what is already in scope (module ABI §13.3).
constexpr std::string_view builtinXanaduPath = "std:xanadu";

[[nodiscard]] EvalError moduleError(const abi::Fault &fault,
                                    const SourceLocation loc = {}) {
  return EvalError{.code   = CompileError::NotExportable,
                   .detail = "vlace: module: " + fault.message,
                   .loc    = loc};
}

/// A constructor record: the cell carries the name, `+d.values` its arity as
/// a scalar, and `+d.grab` then `+d.step` its field names in order.
CellRef constructorRecord(zigzag::vortex::VortexCore &core,
                          const lower::CtorInfo &info) {
  auto &arena          = core.arena();
  const CellRef record = arena.makeCell(info.name);
  zigzag::expectWritten(
      arena.link(record, core.dims().values, DimVector::POS,
                 arena.makeScalarCell(static_cast<std::int64_t>(info.arity))));
  std::optional<CellRef> last;
  for (const auto &field : info.fields) {
    const CellRef cell = arena.makeCell(field);
    zigzag::expectWritten(
        last ? arena.link(*last, core.dims().step, DimVector::POS, cell)
             : arena.link(record, core.dims().grab, DimVector::POS, cell));
    last = cell;
  }
  return record;
}

[[nodiscard]] lower::CtorInfo readConstructor(zigzag::vortex::VortexCore &core,
                                              const CellRef record) {
  const auto &arena = core.arena();
  lower::CtorInfo info{.name = arena.textOf(record), .arity = 0, .fields = {}};
  if (const auto arity =
          arena.linked(record, core.dims().values, DimVector::POS))
    info.arity = static_cast<std::size_t>(arena.asInt64(*arity).value_or(0));
  if (const auto first = arena.linked(record, core.dims().grab, DimVector::POS))
    for (const CellRef field : zigzag::rank(arena, *first, core.dims().step))
      info.fields.push_back(arena.textOf(field));
  return info;
}

CellRef emitOp(lower::LowerContext &ctx, const OpcodeKind kind,
               const std::string_view label, std::initializer_list<CellRef> in,
               std::initializer_list<CellRef> out = {}) {
  const CellRef op = ctx.emitOp(kind, label);
  for (const CellRef cell : in) ctx.emitInput(op, cell);
  for (const CellRef cell : out) ctx.emitOutput(op, cell);
  return op;
}

/// A fresh, empty stream in a register of this activation.
lower::Operand freshStream(lower::LowerContext &ctx, std::string_view label) {
  const auto stream = ctx.newRegister();
  emitOp(ctx, OpcodeKind::StreamClear, label, {}, {stream.cell});
  return stream;
}

/// A stream of the one item @p value.
lower::Operand streamOf(lower::LowerContext &ctx, const lower::Operand value) {
  const auto stream = freshStream(ctx, "#vlace_foreign_argument");
  emitOp(ctx, OpcodeKind::StreamAppend, "#vlace_foreign_argument_item",
         {value.cell}, {stream.cell});
  return stream;
}

/// The stream a routine that takes a list reads: the elements of the logic
/// term @p value when it is a list (toForeign's shape), else that one value.
lower::Operand listItems(lower::LowerContext &ctx, const lower::Operand value) {
  const auto grab   = ctx.core().dims().grab;
  const auto step   = ctx.core().dims().step;
  const auto stream = freshStream(ctx, "#vlace_foreign_list");
  const auto at     = ctx.newRegister();
  const auto cell   = ctx.newRegister();
  const auto test   = [&](const OpcodeKind kind, const CellRef left,
                        const CellRef right) {
    const auto out = ctx.newRegister();
    emitOp(ctx, kind, "#vlace_foreign_list_test", {left, right}, {out.cell});
    return out;
  };
  const auto text = [&](const std::string_view words) {
    return ctx.emitConstant(CellValue{std::string{words}}).cell;
  };
  const auto next = [&](const CellRef from, const zigzag::DimRef dimension) {
    const auto out = ctx.newRegister();
    emitOp(ctx, OpcodeKind::Link, "#vlace_foreign_list_next",
           {from, dimension, ctx.emitConstant(CellValue{std::int64_t{1}}).cell},
           {out.cell});
    return out;
  };
  const auto append = [&](const CellRef item) {
    emitOp(ctx, OpcodeKind::StreamAppend, "#vlace_foreign_list_item", {item},
           {stream.cell});
  };
  const CellRef again    = ctx.mintLabel("#vlace_foreign_list_loop");
  const CellRef noFields = ctx.mintLabel("#vlace_foreign_list_atom");
  const CellRef single   = ctx.mintLabel("#vlace_foreign_list_single");
  const CellRef done     = ctx.mintLabel("#vlace_foreign_list_done");
  lower::emitCopyReference(ctx, value, at);
  ctx.placeLabel(again);
  emitOp(ctx, OpcodeKind::Deref, "#vlace_foreign_list_value", {at.cell},
         {cell.cell});
  const auto head = next(cell.cell, grab);
  ctx.branchIfFalse(test(OpcodeKind::SameCell, head.cell, head.cell), noFields);
  ctx.branchIfFalse(test(OpcodeKind::Eq, cell.cell, text(".")), single);
  const auto item = ctx.newRegister();
  emitOp(ctx, OpcodeKind::Deref, "#vlace_foreign_list_value", {head.cell},
         {item.cell});
  append(item.cell);
  lower::emitCopyReference(ctx, next(head.cell, step), at);
  ctx.jumpTo(again);
  ctx.placeLabel(noFields);
  ctx.branchIfFalse(test(OpcodeKind::Eq, cell.cell, text("[]")), single);
  ctx.jumpTo(done);
  ctx.placeLabel(single);
  append(cell.cell);
  ctx.placeLabel(done);
  return stream;
}

/// The items of @p stream as a VLACE list, in stream order: walked from its
/// end, each consed onto what is built so far.
lower::Lowered<lower::Operand> listOfStream(lower::LowerContext &ctx,
                                            const lower::Operand stream,
                                            const SourceLocation loc) {
  auto nil = lower::makeTerm(ctx, "Nil", {}, loc);
  if (!nil) return nil;
  const auto acc = ctx.newRegister();
  lower::emitCopyReference(ctx, *nil, acc);
  const auto iterator = ctx.newRegister();
  emitOp(ctx, OpcodeKind::StreamReverseBegin, "#vlace_foreign_result",
         {stream.cell}, {iterator.cell});
  const CellRef loop = ctx.mintLabel("#vlace_foreign_result_loop");
  const CellRef done = ctx.mintLabel("#vlace_foreign_result_done");
  ctx.placeLabel(loop);
  const auto item    = ctx.newRegister();
  const auto present = ctx.newRegister();
  emitOp(ctx, OpcodeKind::IteratorNext, "#vlace_foreign_result_item",
         {iterator.cell}, {item.cell, present.cell});
  ctx.branchIfFalse(present, done);
  auto value = lower::fromForeign(
      ctx, lower::Operand(item.cell, lower::Evaluation::Whnf), loc);
  if (!value) return value;
  const std::array fields{*value,
                          lower::Operand(acc.cell, lower::Evaluation::Whnf)};
  auto cons = lower::makeTerm(ctx, "Cons", fields, loc);
  if (!cons) return cons;
  lower::emitCopyReference(ctx, *cons, acc);
  ctx.jumpTo(loop);
  ctx.placeLabel(done);
  return lower::Operand(acc.cell, lower::Evaluation::Whnf);
}

/// The name an import binds @p exported of @p module by: its key, or the name
/// in a predicate's. The Generator a view's cells are read through goes by the
/// view's own name, so it has none.
std::optional<std::string> importedNameOf(const abi::ModuleInfo &module,
                                          const abi::ExportInfo &exported) {
  if (const auto *predicate = std::get_if<abi::PredicateKey>(&exported.key))
    return predicate->name;
  const auto *name = std::get_if<std::string>(&exported.key);
  if (name == nullptr) return std::nullopt;
  const bool cells =
      std::ranges::any_of(module.exports, [&](const abi::ExportInfo &other) {
        const auto *view = std::get_if<std::string>(&other.key);
        return other.kind == abi::SymbolKind::View && view != nullptr &&
               abi::viewCellsKey(*view) == *name;
      });
  return cells ? std::nullopt : std::optional{*name};
}

/// Whether a call of @p link answers with a stream, which VLACE sees as a
/// list: a closure always does, a frame when its one result port is a stream.
bool answersWithStream(const zigzag::vortex::VortexVM &vm,
                       const abi::ResolvedLink &link) {
  if (link.form == abi::CallForm::Closure) return true;
  const auto frame = vm.frameDescriptor(link.descriptor);
  return frame && !frame->resultPorts.empty() &&
         frame->resultPorts.front().kind == FramePortKind::Stream;
}

/// The saturated call of @p foreign with @p args: a LinkedCall in a module
/// build, the callee's descriptor entered directly in a plain run. Each
/// argument passes as a stream of its one value, or for a frame as the value
/// itself where the port takes a cell and as a list where it takes a stream.
lower::Lowered<lower::Operand>
lowerForeignCall(lower::LowerContext &ctx, const std::string &name,
                 const ModulesState::Foreign &foreign,
                 std::span<const lower::Operand> args,
                 const SourceLocation loc) {
  auto &state       = modules(ctx);
  const auto &link  = foreign.target.link;
  // A plain run calls image code through a link site of its own, in a
  // scratch instance made for the run.
  const bool plainImage = link.image && !state.building;
  const bool linked     = state.building || plainImage;
  std::vector<lower::Operand> values;
  for (const auto &arg : args) {
    auto term = lower::toForeign(ctx, arg, loc);
    if (!term) return term;
    values.push_back(*term);
  }
  CellRef holder = zigzag::noCell;
  if (plainImage) {
    auto site = abi::plainImageLink(ctx.vm(), foreign.target);
    if (!site)
      return lower::fail(CompileError::NotExportable,
                         "vlace: import: " + name + ": " + site.error().message,
                         loc);
    holder = *site;
  } else {
    if (!state.building)
      if (auto ready = abi::preparePlainCall(ctx.vm(), foreign.target); !ready)
        return lower::fail(
            CompileError::NotExportable,
            "vlace: import: " + name + ": " + ready.error().message, loc);
    holder = ctx.arena().makeCell();
  }
  const std::string label =
      std::string{linked ? "#LINKED_CALL " : "#IMPORT_CALL "} +
      foreign.target.path + " " + name;
  const bool streamResult = answersWithStream(ctx.vm(), link);
  lower::Operand result   = ctx.newRegister();

  if (link.form == abi::CallForm::Frame) {
    const auto frame = ctx.vm().frameDescriptor(link.descriptor);
    if (!frame)
      return lower::fail(CompileError::NotExportable,
                         "vlace: import: " + frame.error().message, loc);
    std::vector<CellRef> actuals;
    for (std::size_t i = 0; i < values.size(); ++i) {
      const bool cellPort = i < frame->argumentPorts.size() &&
                            frame->argumentPorts[i].kind == FramePortKind::Cell;
      actuals.push_back(cellPort ? values[i].cell
                                 : listItems(ctx, values[i]).cell);
    }
    if (streamResult) result = freshStream(ctx, "#vlace_foreign_results");
    const CellRef call = ctx.emitOp(
        linked ? OpcodeKind::LinkedCall : OpcodeKind::InvokeFrame, label);
    ctx.emitInput(call, linked ? holder : link.descriptor);
    for (const CellRef actual : actuals) ctx.emitInput(call, actual);
    ctx.emitOutput(call, result.cell);
  } else {
    std::vector<CellRef> actuals;
    for (const auto &value : values)
      actuals.push_back(streamOf(ctx, value).cell);
    CellRef callee = holder;
    if (!linked) {
      const auto closure = ctx.newRegister();
      emitOp(ctx, OpcodeKind::CreateClosure, "#vlace_foreign_closure",
             {link.descriptor}, {closure.cell});
      callee = closure.cell;
    }
    // The hidden context is empty. Its op comes before the call: the first
    // stream op of a run clears what an earlier run left, and would clear the
    // answer of a call with no argument.
    const auto context = freshStream(ctx, "#vlace_foreign_no_context");
    const CellRef call = ctx.emitOp(
        linked ? OpcodeKind::LinkedCall : OpcodeKind::ApplyClosure, label);
    ctx.emitInput(call, callee);
    ctx.emitInput(call, ctx.emitConstant(CellValue{static_cast<std::int64_t>(
                                             ClosureCallMode::Explicit)})
                            .cell);
    ctx.emitInput(call, context.cell);
    ctx.emitInput(
        call,
        ctx.emitConstant(CellValue{static_cast<std::int64_t>(actuals.size())})
            .cell);
    for (const CellRef actual : actuals) {
      ctx.emitInput(call, ctx.emitConstant(CellValue{std::string{}}).cell);
      ctx.emitInput(call, actual);
    }
    ctx.emitOutput(call, result.cell);
  }
  if (linked && !plainImage)
    state.sites.push_back(
        {.holder = holder, .id = foreign.target.id, .key = foreign.target.key});
  if (!streamResult)
    return lower::fromForeign(
        ctx, lower::Operand(result.cell, lower::Evaluation::Whnf), loc);
  return listOfStream(ctx, result, loc);
}

} // namespace

namespace lower {

bool buildingModule(LowerContext &ctx) { return modules(ctx).building; }

void noteLinkedValue(LowerContext &ctx) { modules(ctx).linkedValues = true; }

std::optional<Lowered<Operand>> lowerForeignVerb(LowerContext &ctx,
                                                 const std::string_view name,
                                                 const SourceLocation loc) {
  const auto &foreign = modules(ctx).foreign;
  const auto found    = foreign.find(name);
  if (found == foreign.end()) return std::nullopt;
  // The export's key, not the alias the program spells it by.
  const std::string key = abi::keyName(found->second.target.key);
  const auto entry      = found->second;
  if (entry.arity == 0) return lowerForeignCall(ctx, key, entry, {}, loc);
  return buildNativeClosure(
      ctx, entry.arity,
      [key, entry, loc](LowerContext &c,
                        std::span<const Operand> args) -> Lowered<Operand> {
        return lowerForeignCall(c, key, entry, args, loc);
      },
      loc);
}

bool isImportedPredicate(LowerContext &ctx, const std::string_view name,
                         const std::size_t arity) {
  const auto &foreign = modules(ctx).foreign;
  const auto found    = foreign.find(name);
  return found != foreign.end() && found->second.target.link.predicate() &&
         found->second.target.forArguments(arity).link.maxFormals == arity;
}

bool isImportedView(LowerContext &ctx, const std::string_view name) {
  const auto &foreign = modules(ctx).foreign;
  const auto found    = foreign.find(name);
  return found != foreign.end() && found->second.view;
}

Lowered<Operand> lowerPredicate(LowerContext &ctx, const std::string_view name,
                                const std::span<const Operand> args,
                                const SourceLocation loc) {
  const auto &foreign = modules(ctx).foreign;
  const auto found    = foreign.find(name);
  if (found == foreign.end())
    return fail(CompileError::UnboundIdentifier,
                "'" + std::string(name) + "' names no imported predicate", loc);
  auto target = found->second.target.forArguments(args.size());
  return lowerForeignCall(
      ctx, std::string(name),
      ModulesState::Foreign{.target = std::move(target), .arity = args.size()},
      args, loc);
}

Lowered<void> lowerImport(LowerContext &ctx, const ImportDecl &d,
                          const SourceLocation loc) {
  if (d.modulePath == builtinXanaduPath) return {};
  auto &core = ctx.core();
  if (d.modulePath == preludePath && !abi::findModuleByPath(core, preludePath))
    if (auto installed = ctx.compiler().installPrelude(); !installed)
      return std::unexpected(installed.error());
  const auto dims   = abi::findModuleDimensions(core);
  const auto module = dims ? abi::findModuleByPath(core, d.modulePath)
                           : std::optional<CellRef>{};
  if (!module)
    return fail(CompileError::UnknownModule,
                "no module at path \"" + d.modulePath + "\"", loc);
  auto info = abi::readModuleInfo(ctx.vm(), *dims, *module);
  if (!info) return std::unexpected(moduleError(info.error(), loc));

  const std::set<std::string, std::less<>> selected(d.names.begin(),
                                                    d.names.end());
  std::set<std::string, std::less<>> boundNames;
  for (const auto &exported : info->exports) {
    const auto name = importedNameOf(*info, exported);
    if (!name || (!selected.empty() && !selected.contains(*name))) continue;
    // A VLACE import binds a value: a function's forced thunk or a
    // constructor record, both Data. Another frontend's Routine or Generator
    // is code a thunk cannot stand for: it is bound as a curried function of
    // its arity whose saturated application is a linked call (OAF-23). A
    // predicate is one too, every arity of a name under that name, and a
    // View is the list of the cells it presents, read by such a call.
    const std::string bound = d.alias ? *d.alias + "." + *name : *name;
    const bool value        = carriesValue(exported);
    if (!value && (exported.kind == abi::SymbolKind::Routine ||
                   exported.kind == abi::SymbolKind::Generator ||
                   exported.kind == abi::SymbolKind::Fragment ||
                   exported.kind == abi::SymbolKind::PredicateSet ||
                   exported.kind == abi::SymbolKind::View)) {
      if (boundNames.contains(*name)) continue;
      auto target = abi::findImportTarget(
          ctx.vm(), d.modulePath, abi::ExportKey{*name}, "this program");
      if (!target) return std::unexpected(moduleError(target.error(), loc));
      const auto &link = target->link;
      const bool view  = exported.kind == abi::SymbolKind::View;
      if (link.variadic || link.minFormals != link.maxFormals ||
          (link.minFormals == 0 && !view && !link.predicate()))
        return fail(CompileError::NotExportable,
                    "export " + *name + " of \"" + d.modulePath +
                        "\" takes a varying or empty argument list; an "
                        "import calls one of a fixed arity of at least 1",
                    loc);
      if (link.resultPorts > 1)
        return fail(CompileError::NotExportable,
                    "export " + *name + " of \"" + d.modulePath +
                        "\" returns " + std::to_string(link.resultPorts) +
                        " results; a call returns one",
                    loc);
      const std::size_t arity = link.minFormals;
      modules(ctx).foreign.insert_or_assign(
          bound, ModulesState::Foreign{.target = std::move(*target),
                                       .arity  = arity,
                                       .view   = view || arity == 0});
      boundNames.insert(*name);
      continue;
    }
    if (exported.kind != abi::SymbolKind::Data && !value)
      return fail(CompileError::NotExportable,
                  "export " + *name + " of \"" + d.modulePath + "\" is a " +
                      std::string{abi::symbolKindName(exported.kind)} +
                      "; an import binds only Data exports",
                  loc);
    const auto symbol = abi::resolveExport(core, *dims, *module, exported.key);
    if (!symbol) return std::unexpected(moduleError(symbol.error(), loc));
    // A function's export is its callable form; its value rides on it.
    const auto entry =
        value ? abi::payloadRoot(core, *dims, *symbol, valuePayload)
              : abi::exportEntry(core, *symbol);
    if (!entry)
      return fail(CompileError::UnknownModule,
                  "export " + *name + " of \"" + d.modulePath +
                      "\" names no definition",
                  loc);
    const bool constructor = std::ranges::any_of(
        exported.payloads, [](const abi::PayloadInfo &payload) {
          return payload.namespaceId == constructorPayload;
        });
    // A constructor is unqualified even under an alias: `C.Some` is not a
    // form the parser reads.
    // A value with state, a lazy constant whose first force writes it: each
    // instance reads its own cell for it (LinkedValue's instance flag).
    const bool constant = value && exported.kind == abi::SymbolKind::Data;
    const auto id       = abi::recordedModuleId(core, *dims, *module);
    // A plain run in a module context reads a module whose code reads values
    // through LinkedValue in a scratch instance the context makes for it; with
    // no context its values are read in place.
    bool scratchReady = false;
    if (!modules(ctx).building &&
        (constant || !abi::valueSitesOf(core, *dims, *module).empty()))
      scratchReady = !ctx.vm().preparePlainImage(*module);
    if (constant && scratchReady) {
      if (!id)
        return fail(
            CompileError::UnknownModule,
            "the module at \"" + d.modulePath + "\" records no module id", loc);
      bindLinkedTopLevel(
          ctx, bound,
          [id = *id, key = *name, path = d.modulePath,
           value = *entry](LowerContext &c) -> Lowered<Operand> {
            auto holder =
                abi::plainValueLink(c.vm(), id, path, key, valuePayload);
            if (!holder)
              return fail(
                  CompileError::NotExportable,
                  "vlace: import: " + key + ": " + holder.error().message, {});
            const auto slot = c.newRegister();
            emitOp(
                c, OpcodeKind::LinkedValue, "#LINKED_VALUE " + path + " " + key,
                {c.emitConstant(CellValue{zigzag::vortex::kLinkedValueLinked |
                                          zigzag::vortex::kLinkedValueInstance})
                     .cell,
                 *holder,
                 c.emitConstant(CellValue{std::string{valuePayload}}).cell},
                {slot.cell});
            return instanceThunk(c, slot, [value](LowerContext &) {
              return Lowered<Operand>(Operand(value, Evaluation::Unknown));
            });
          });
    } else if (constructor) {
      ctx.state().ctors().declare(readConstructor(core, *entry));
    } else if (modules(ctx).building) {
      // A module's code never holds a dependency's cell (core §6.5): each use
      // reads the value through a LinkedValue whose binding the loader
      // resolves, and gets the very value a plain import binds, still lazy.
      if (!id)
        return fail(
            CompileError::UnknownModule,
            "the module at \"" + d.modulePath + "\" records no module id", loc);
      bindLinkedTopLevel(
          ctx, bound,
          [id = *id, key = *name, path = d.modulePath, constant,
           payload = std::string{value ? valuePayload : std::string_view{}}](
              LowerContext &c) -> Lowered<Operand> {
            // One read of the export's value; with the instance flag too,
            // the instance's own cell for it.
            const auto read = [&c, &id, &key, &path,
                               &payload](const std::int64_t flags) {
              const CellRef holder = c.arena().makeCell();
              const auto out       = c.newRegister();
              emitOp(c, OpcodeKind::LinkedValue,
                     "#LINKED_VALUE " + path + " " + key,
                     {c.emitConstant(CellValue{flags}).cell, holder,
                      c.emitConstant(CellValue{payload}).cell},
                     {out.cell});
              modules(c).sites.push_back(
                  {.holder = holder, .id = id, .key = key});
              return Operand(out.cell, Evaluation::Unknown);
            };
            if (!constant) return read(zigzag::vortex::kLinkedValueLinked);
            const auto slot = read(zigzag::vortex::kLinkedValueLinked |
                                   zigzag::vortex::kLinkedValueInstance);
            return instanceThunk(c, slot, [&read](LowerContext &) {
              return Lowered<Operand>(read(zigzag::vortex::kLinkedValueLinked));
            });
          });
    } else {
      bindTopLevel(ctx, bound, *entry);
    }
    boundNames.insert(*name);
  }
  for (const auto &name : selected)
    if (!boundNames.contains(name))
      return fail(CompileError::UnboundIdentifier,
                  "module \"" + d.modulePath + "\" exports no " + name, loc);
  return {};
}

} // namespace lower

std::expected<abi::ModuleBuilder, EvalError>
Compiler::moduleOf(const Program &prog, std::string path,
                   std::string versionLabel) {
  // An import copies nothing into the module's closure: a call of another
  // module's code is a LinkedCall and a read of its value a LinkedValue, each
  // bound by the loader (OAF-23).
  // A fresh lowering state over the same core and VM, so the op enumeration
  // is this program's code and the kernel frames it calls, whatever this
  // compiler lowered before; equal programs give equal ids.
  Compiler fresh(core_, vm_);
  return fresh.lowerModule(prog, std::move(path), std::move(versionLabel));
}

std::expected<abi::ModuleBuilder, EvalError>
Compiler::lowerModule(const Program &prog, std::string path,
                      std::string versionLabel) {
  lower::LowerContext ctx(*this);
  modules(ctx).building = true;
  // Each export's scheme, when the program type-checks against the types of
  // what it imports. A program the checker refuses still builds, as it
  // evaluates; its exports carry no scheme and an importer types them
  // freely.
  TypeChecker checker;
  bool typed = false;
  if (auto declared = declareImportTypes(checker, prog); !declared)
    return std::unexpected(declared.error());
  typed              = checker.checkProgram(prog).has_value();
  const auto typesOf = [&](const std::string &name) -> std::optional<CellRef> {
    if (!typed) return std::nullopt;
    const auto text = checker.schemeText(name);
    if (!text) return std::nullopt;
    return core_.arena().makeCell(*text);
  };
  const auto withTypes = [&](abi::Export &exported, const std::string &name) {
    if (const auto root = typesOf(name))
      exported.payloads.push_back(
          abi::PayloadBlock{.namespaceId = std::string{typesPayload},
                            .version     = typesPayloadVersion,
                            .required    = false,
                            .root        = *root,
                            .opaque      = std::nullopt});
  };
  try {
    for (const auto &decl : prog.decls)
      if (auto lowered = lower::lowerDecl(ctx, decl); !lowered)
        return std::unexpected(lowered.error());
    std::vector<std::string> functions;
    std::unordered_set<std::string> seen;
    std::unordered_map<std::string, std::size_t> arities;
    std::vector<lower::CtorInfo> constructors;
    for (const auto &decl : prog.decls) {
      if (const auto *value = std::get_if<ValueDecl>(&decl)) {
        if (seen.insert(value->name).second) {
          functions.push_back(value->name);
          arities.emplace(value->name, value->params.size());
        }
      } else if (const auto *data = std::get_if<DataDecl>(&decl)) {
        for (const auto &ctor : data->ctors)
          if (const auto info = lowerState().ctors().find(ctor.name))
            constructors.push_back(*info);
      }
    }
    std::vector<std::pair<std::string, CellRef>> values;
    std::unordered_map<std::string, CellRef> callables;
    std::unordered_map<std::string, CellRef> functionValues;
    std::unordered_set<std::string> constants;
    for (const auto &name : functions) {
      // A lazy constant: its template thunk, which no code forces; each
      // instance reads its own cell for it (LinkedValue, OAF-23).
      if (const auto arity = arities.find(name);
          arity != arities.end() && arity->second == 0) {
        auto cell = lower::exportValueTemplate(ctx, name, {});
        if (!cell) return std::unexpected(cell.error());
        values.emplace_back(name, *cell);
        constants.insert(name);
        continue;
      }
      auto cell = lower::exportTopLevel(ctx, name, {});
      if (!cell) return std::unexpected(cell.error());
      values.emplace_back(name, *cell);
      // Another frontend calls a function through its callable form.
      if (const auto arity = arities.find(name);
          arity != arities.end() && arity->second > 0) {
        std::vector<lower::ParameterShape> shapes(arity->second,
                                                  lower::ParameterShape::Value);
        for (std::size_t index = 0; typed && index < shapes.size(); ++index)
          if (checker.takesList(name, index))
            shapes[index] = lower::ParameterShape::List;
        auto callable = lower::exportCallable(
            ctx, name, shapes, !typed || checker.answersAction(name), {});
        if (!callable) return std::unexpected(callable.error());
        callables.emplace(name, *callable);
        auto function = lower::exportFunctionValue(ctx, name, {});
        if (!function) return std::unexpected(function.error());
        functionValues.emplace(name, *function);
      }
    }

    auto made = abi::ModuleBuilder::create(core_, std::move(path),
                                           std::move(versionLabel));
    if (!made) return std::unexpected(moduleError(made.error()));
    for (const CellRef op : lowerState().ops())
      if (auto added = made->addOp(op); !added)
        return std::unexpected(moduleError(added.error()));
    // A tail row (TailApplyClosure) requires ext.tail-call (module ABI
    // design, §8.2, §8.8); declared only when this program's lowering
    // actually emitted one.
    if (lowerState().usesTailCall())
      if (auto added = made->addExtension(
              std::string{zigzag::vortex::kTailCallExtension}, true);
          !added)
        return std::unexpected(moduleError(added.error()));
    // A read of a value through LinkedValue, the module's own or another's,
    // requires ext.linked-calls; addLinkSite would declare it again.
    if (modules(ctx).linkedValues || !modules(ctx).sites.empty())
      if (auto added = made->addExtension(
              std::string{zigzag::vortex::kLinkedCallsExtension}, true);
          !added)
        return std::unexpected(moduleError(added.error()));
    for (const auto &[name, cell] : values) {
      auto def = made->addDefinition(cell);
      if (!def) return std::unexpected(moduleError(def.error()));
      abi::Export exported{
          .key = name, .kind = abi::SymbolKind::Data, .definition = *def};
      if (constants.contains(name))
        exported.payloads.push_back(
            abi::PayloadBlock{.namespaceId = std::string{valuePayload},
                              .version     = valuePayloadVersion,
                              .required    = false,
                              .root        = cell,
                              .opaque      = std::nullopt});
      // A function is exported as its callable form, a Generator over a
      // frame (form A); its lazy value rides on the export for a VLACE
      // importer.
      if (const auto callable = callables.find(name);
          callable != callables.end()) {
        auto entry = made->addDefinition(callable->second);
        if (!entry) return std::unexpected(moduleError(entry.error()));
        exported = abi::Export{.key            = name,
                               .kind           = abi::SymbolKind::Generator,
                               .definition     = *entry,
                               .routine        = {},
                               .frameSignature = true};
        exported.payloads.push_back(
            abi::PayloadBlock{.namespaceId = std::string{valuePayload},
                              .version     = valuePayloadVersion,
                              .required    = false,
                              .root        = functionValues.at(name),
                              .opaque      = std::nullopt});
      }
      withTypes(exported, name);
      if (auto added = made->addExport(exported); !added)
        return std::unexpected(moduleError(added.error()));
    }
    for (const auto &info : constructors) {
      const CellRef record = constructorRecord(core_, info);
      auto def             = made->addDefinition(record);
      if (!def) return std::unexpected(moduleError(def.error()));
      abi::Export exported{
          .key = info.name, .kind = abi::SymbolKind::Data, .definition = *def};
      exported.payloads.push_back(
          abi::PayloadBlock{.namespaceId = std::string{constructorPayload},
                            .version     = constructorPayloadVersion,
                            .required    = false,
                            .root        = record,
                            .opaque      = std::nullopt});
      withTypes(exported, info.name);
      if (auto added = made->addExport(exported); !added)
        return std::unexpected(moduleError(added.error()));
    }
    // Each call of another module's code is a LinkedCall whose holder names
    // a binding row (OAF-23): one dependency per module with a binding per
    // distinct key, then a link site per call. addLinkSite declares
    // ext.linked-calls.
    const auto &sites = modules(ctx).sites;
    std::vector<abi::ModuleId> order;
    std::map<abi::ModuleId, std::vector<abi::ExportKey>> keys;
    for (const auto &site : sites) {
      auto [it, fresh] = keys.try_emplace(site.id);
      if (fresh) order.push_back(site.id);
      if (std::ranges::find(it->second, site.key) == it->second.end())
        it->second.push_back(site.key);
    }
    for (const auto &id : order) {
      std::vector<abi::ImportBinding> bindings;
      for (const auto &key : keys.at(id))
        bindings.push_back({.remote = abi::ExportKey{key}, .localAlias = {}});
      if (auto added = made->addDependency(id, bindings); !added)
        return std::unexpected(moduleError(added.error()));
    }
    for (const auto &site : sites)
      if (auto added =
              made->addLinkSite(site.holder, site.id, abi::ExportKey{site.key});
          !added)
        return std::unexpected(moduleError(added.error()));
    return std::move(*made);
  } catch (const lower::LoweringBudgetExceeded &budget) {
    return std::unexpected(budget.error());
  }
}

std::expected<CellRef, EvalError>
Compiler::publishModule(const Program &prog, std::string path,
                        std::string versionLabel) {
  auto module = moduleOf(prog, std::move(path), std::move(versionLabel));
  if (!module) return std::unexpected(std::move(module.error()));
  const auto built = module->build();
  if (!built) return std::unexpected(moduleError(built.error()));
  const auto published = abi::publishModule(core_, built->module);
  if (!published) return std::unexpected(moduleError(published.error()));
  return *published;
}

std::expected<void, EvalError>
Compiler::declareImportTypes(TypeChecker &checker, const Program &prog) {
  const auto typeError = [](const TypeError &e) {
    return EvalError{.code = e.code, .detail = e.detail, .loc = e.loc};
  };
  for (const auto &decl : prog.decls) {
    const auto *import = std::get_if<ImportDecl>(&decl);
    if (import == nullptr || import->modulePath == builtinXanaduPath) continue;
    if (import->modulePath == lower::preludePath)
      if (auto installed = installPrelude(); !installed)
        return std::unexpected(installed.error());
    // A module or name that is not there is lowering's to refuse, by name.
    const auto dims = abi::findModuleDimensions(core_);
    if (!dims) continue;
    const auto module = abi::findModuleByPath(core_, import->modulePath);
    if (!module) continue;
    const auto info = abi::readModuleInfo(vm_, *dims, *module);
    if (!info) continue;
    for (const auto &exported : info->exports) {
      const auto name = importedNameOf(*info, exported);
      if (!name) continue;
      if (!import->names.empty() &&
          std::ranges::find(import->names, *name) == import->names.end())
        continue;
      const std::string bound =
          import->alias ? *import->alias + "." + *name : *name;
      const bool value = carriesValue(exported);
      if (!value && (exported.kind == abi::SymbolKind::Routine ||
                     exported.kind == abi::SymbolKind::Generator ||
                     exported.kind == abi::SymbolKind::Fragment ||
                     exported.kind == abi::SymbolKind::PredicateSet ||
                     exported.kind == abi::SymbolKind::View)) {
        const auto target = abi::findImportTarget(
            vm_, import->modulePath, abi::ExportKey{*name}, "this program");
        if (!target) continue;
        if (target->link.predicate()) {
          checker.declarePredicate(bound, target->link.maxFormals);
          for (const auto &overload : target->overloads)
            checker.declarePredicate(bound, overload.link.maxFormals);
          continue;
        }
        checker.declareForeign(bound, target->link.minFormals,
                               answersWithStream(vm_, target->link));
        continue;
      }
      if (exported.kind != abi::SymbolKind::Data && !value) continue;
      const auto symbol =
          abi::resolveExport(core_, *dims, *module, exported.key);
      if (!symbol) continue;
      const auto root = abi::payloadRoot(core_, *dims, *symbol, typesPayload);
      const bool constructor = std::ranges::any_of(
          exported.payloads, [](const abi::PayloadInfo &payload) {
            return payload.namespaceId == constructorPayload;
          });
      if (constructor) {
        const auto entry = abi::exportEntry(core_, *symbol);
        if (!root || !entry) continue;
        const auto ctor = readConstructor(core_, *entry);
        if (auto declared = checker.declareImportedConstructor(
                *name, core_.arena().textOf(*root), ctor.fields);
            !declared)
          return std::unexpected(typeError(declared.error()));
        continue;
      }
      // A value with no scheme (its module did not type-check) is typed
      // freely: a fresh variable, as nothing in the module says more.
      if (auto declared = checker.declareImport(
              bound, root ? core_.arena().textOf(*root) : std::string{"a"});
          !declared)
        return std::unexpected(typeError(declared.error()));
    }
  }
  return {};
}

std::expected<CellRef, EvalError> Compiler::installPrelude() {
  if (const auto installed = abi::findModuleByPath(core_, lower::preludePath))
    return *installed;
  Parser parser(kPrelude);
  const auto prog = parser.parseProgram();
  if (!prog)
    return std::unexpected(EvalError{.code   = prog.error().code,
                                     .detail = prog.error().detail,
                                     .loc    = prog.error().loc});
  return publishModule(*prog, std::string{lower::preludePath}, "prelude/1");
}

} // namespace xanadu::vlace
