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
#include <format>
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
#include "common/xanadu/vortex/signed_call.hpp"
#include "common/xanadu/vortex/view_cells.hpp"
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
    /// The import that bound it, to bind it again for a bounded form.
    std::string path{};
    std::optional<abi::ImportedName> imported{};
  };
  struct Site {
    CellRef holder;
    abi::ModuleId id;
    abi::ExportKey key;
  };
  std::map<std::string, Foreign, std::less<>> foreign;
  /// The names an import of std:fun bound, and the prelude's name for each.
  std::map<std::string, std::string, std::less<>> prelude;
  bool building{false};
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

[[nodiscard]] EvalError unknownModule(const std::string_view path,
                                      const SourceLocation loc) {
  return {.code   = CompileError::UnknownModule,
          .detail = std::format("no module at path \"{}\"", path),
          .loc    = loc};
}

EvalError typeError(const TypeError &refused) {
  return {.code = refused.code, .detail = refused.detail, .loc = refused.loc};
}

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
  const auto structuralNil = [&](const CellRef cell) {
    // The runtime predicate resolves the nil dimension structurally: a module
    // instantiated beside another core's dimension still recognizes nil.
    const auto refer = ctx.newRegister();
    emitOp(ctx, OpcodeKind::MakeReference, "#vlace_foreign_list_nil_ref",
           {cell}, {refer.cell});
    const auto marked = ctx.newRegister();
    emitOp(ctx, OpcodeKind::Nop, "#IS_EMPTY_LIST", {refer.cell}, {marked.cell});
    return marked;
  };
  const auto append = [&](const CellRef item) {
    emitOp(ctx, OpcodeKind::StreamAppend, "#vlace_foreign_list_item", {item},
           {stream.cell});
  };
  const CellRef again    = ctx.mintLabel("#vlace_foreign_list_loop");
  const CellRef noFields = ctx.mintLabel("#vlace_foreign_list_atom");
  const CellRef other    = ctx.mintLabel("#vlace_foreign_list_other");
  const CellRef single   = ctx.mintLabel("#vlace_foreign_list_single");
  const CellRef done     = ctx.mintLabel("#vlace_foreign_list_done");
  // Only the initial value may stand for itself. Once a cons is consumed the
  // list must end in structural nil, so a bad tail is refused.
  const auto taken = ctx.newRegister();
  lower::emitCopyReference(ctx, ctx.emitConstant(CellValue{false}), taken);
  lower::emitCopyReference(ctx, value, at);
  ctx.placeLabel(again);
  emitOp(ctx, OpcodeKind::Deref, "#vlace_foreign_list_value", {at.cell},
         {cell.cell});
  const auto head = next(cell.cell, grab);
  ctx.branchIfFalse(test(OpcodeKind::SameCell, head.cell, head.cell), noFields);
  ctx.branchIfFalse(test(OpcodeKind::Eq, cell.cell, text(".")), other);
  const auto item = ctx.newRegister();
  emitOp(ctx, OpcodeKind::Deref, "#vlace_foreign_list_value", {head.cell},
         {item.cell});
  append(item.cell);
  lower::emitCopyReference(ctx, ctx.emitConstant(CellValue{true}), taken);
  lower::emitCopyReference(ctx, next(head.cell, step), at);
  ctx.jumpTo(again);
  ctx.placeLabel(noFields);
  ctx.branchIfFalse(structuralNil(cell.cell), other);
  ctx.jumpTo(done);
  ctx.placeLabel(other);
  ctx.branchIfFalse(taken, single);
  const auto refuse =
      ctx.emitOp(OpcodeKind::Assert, "#vlace_foreign_list_open");
  ctx.emitInput(refuse, ctx.emitConstant(CellValue{false}).cell);
  ctx.emitInput(
      refuse,
      ctx
          .emitConstant(CellValue{std::string{
              "VLACE: a list handed to a foreign routine does not end in []"}})
          .cell);
  ctx.placeLabel(single);
  append(cell.cell);
  ctx.placeLabel(done);
  return stream;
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

/// The names @p decl binds the export @p name by: what it lists for it, or
/// the name itself in an import of everything.
std::vector<abi::ImportedName> bindingsOf(const ImportDecl &decl,
                                          const std::string &name) {
  if (decl.names.empty()) return {abi::ImportedName{name}};
  std::vector<abi::ImportedName> out;
  std::ranges::copy_if(
      decl.names, std::back_inserter(out),
      [&](const abi::ImportedName &listed) { return listed.name == name; });
  return out;
}

/// The refusal of @p decl when it gives two exports one name, which would leave
/// one of them unread.
std::optional<EvalError> namedTwice(const ImportDecl &decl) {
  std::map<std::string_view, std::string_view> given;
  for (const auto &listed : decl.names)
    if (const auto [at, fresh] = given.try_emplace(listed.local, listed.name);
        !fresh && at->second != listed.name)
      return EvalError{
          .code   = CompileError::UnexpectedToken,
          .detail = std::format("the import of \"{}\" calls both {} and {} {}",
                                decl.modulePath, at->second, listed.name,
                                listed.local),
          .loc    = {}};
  return std::nullopt;
}

/// The refusal of an import of @p name, which the module at @p path has not.
EvalError notExported(const zigzag::vortex::VortexVM &vm,
                      const std::string &path, const std::string &name) {
  const auto why = vm.whyLeftOut(path, name);
  return EvalError{
      .code   = CompileError::UnboundIdentifier,
      .detail = why ? std::format("module \"{}\" does not export {}: {}", path,
                                  name, *why)
                    : std::format("module \"{}\" exports no {}", path, name),
      .loc    = {}};
}

/// @p target's callee for the import @p imported of @p path.
abi::Result<abi::BoundImport>
boundImport(zigzag::vortex::VortexCore &core, zigzag::vortex::VortexVM &vm,
            const std::string &path, const abi::ImportedName &imported,
            const bool building, const abi::AnswerMode mode) {
  return abi::bindImport(core, vm,
                         {.path       = path,
                          .imported   = imported,
                          .building   = building,
                          .mode       = mode,
                          .cellForOne = true,
                          .caller     = "this program"});
}

/// Gives the frame @p bound calls its import by, if any, to the program.
void noteImport(lower::LowerContext &ctx, const abi::BoundImport &bound) {
  for (const CellRef op : bound.instructions) ctx.state().noteOp(op);
  if (bound.holder)
    modules(ctx).sites.push_back(
        {.holder = *bound.holder, .id = bound.id, .key = bound.key});
}

/// The scheme of a function of @p signature, as TypeChecker::declareImport
/// reads one. A type of another module's has no name here, so it and `_` are
/// any type; several answers, or at most one, are a list.
std::string schemeOf(const abi::Signature &signature) {
  std::size_t open = 0;
  using Kind       = abi::SignatureType::Kind;
  const auto text  = [&](this const auto &self,
                        const abi::SignatureType &type) -> std::string {
    switch (type.kind) {
    case Kind::Any:
    case Kind::Named:
      return "a" + std::to_string(open++);
    case Kind::List:
      return "(List " + self(type.parts.front()) + ")";
    case Kind::Tuple: {
      std::string out = "(Tuple";
      for (const auto &part : type.parts) out += " " + self(part);
      return out + ")";
    }
    case Kind::Function: {
      std::string out;
      for (std::size_t i = 0; i + 1 < type.parts.size(); ++i)
        out += "(-> " + self(type.parts[i]) + " ";
      const auto answer = self(type.parts.back());
      out += type.count == abi::AnswerCount::One ? answer
                                                  : "(List " + answer + ")";
      return out + std::string(type.parts.size() - 1, ')');
    }
    case Kind::Str:
      return "String";
    default:
      return abi::typeText(type);
    }
  };
  std::string out;
  for (const auto &parameter : signature.parameters) {
    const auto type = text(parameter.type);
    out += "(-> " +
           (parameter.several && parameter.type.kind != Kind::List
                ? "(List " + type + ")"
                : type) +
           " ";
  }
  const auto answer = text(signature.answer);
  out += signature.count == abi::AnswerCount::One ? answer
                                                  : "(List " + answer + ")";
  return out + std::string(signature.parameters.size(), ')');
}

/// Why the export @p symbol does not fit the signature @p imported wrote.
abi::Result<void> agreesTo(const zigzag::vortex::VortexCore &core,
                           const abi::ModuleDimensions &dims,
                           const CellRef symbol,
                           const abi::ImportedName &imported) {
  const auto written = abi::parseSignature(imported.signature);
  if (!written)
    return std::unexpected(
        abi::fault(zigzag::vortex::FaultKind::Unsupported, written.error()));
  const auto published = abi::publishedSignature(core, dims, symbol);
  if (!published) return std::unexpected(published.error());
  if (!*published) return {};
  const auto conflict = abi::signatureConflict(**published, *written);
  if (!conflict) return {};
  return std::unexpected(abi::fault(zigzag::vortex::FaultKind::Unsupported,
                                    "the export's signature is \"" +
                                        abi::signatureText(**published) +
                                        "\": " + *conflict));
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

/// The argument @p formal of a call of @p target, as the term every frontend
/// shares: evaluated, but for a formal that takes a lazy value.
lower::Lowered<lower::Operand> foreignArgument(lower::LowerContext &ctx,
                                               const abi::ImportTarget &target,
                                               const std::size_t formal,
                                               const lower::Operand argument,
                                               const SourceLocation loc) {
  // A signature says which argument is a function to call.
  const auto *type =
      target.signature && formal < target.signature->parameters.size()
          ? &target.signature->parameters[formal].type
          : nullptr;
  if (type != nullptr && type->kind == abi::SignatureType::Kind::Function)
    return lower::passFunction(ctx, argument, *type, loc);
  // A formal that takes a lazy value gets the argument as it is, so a callee
  // that never looks at it never computes it.
  return target.link.takesLazy(formal) ? lower::toForeignLazily(ctx, argument)
                                       : lower::toForeign(ctx, argument, loc);
}

/// The arguments of a call of @p target, each as foreignArgument gives it.
lower::Lowered<std::vector<lower::Operand>>
foreignArguments(lower::LowerContext &ctx, const abi::ImportTarget &target,
                 std::span<const lower::Operand> args,
                 const SourceLocation loc) {
  std::vector<lower::Operand> values;
  for (std::size_t formal = 0; formal < args.size(); ++formal) {
    auto term = foreignArgument(ctx, target, formal, args[formal], loc);
    if (!term) return std::unexpected(term.error());
    values.push_back(*term);
  }
  return values;
}

/// The saturated call of @p foreign with @p values: a LinkedCall in a module
/// build, the callee's descriptor entered directly in a plain run. Each
/// argument passes as a stream of its one value, or for a frame as the value
/// itself where the port takes a cell and as a list where it takes a stream.
/// The answer is as the callee gives it, a stream where answersWithStream says
/// so; with @p each, a stream of the next answer alone, the one after it on
/// backtracking into the call.
lower::Lowered<lower::Operand>
emitForeignCall(lower::LowerContext &ctx, const std::string &name,
                const ModulesState::Foreign &foreign,
                std::span<const lower::Operand> values, const bool each,
                const SourceLocation loc) {
  auto &state      = modules(ctx);
  const auto &link = foreign.target.link;
  // A plain run calls image code through a link site of its own, in a
  // scratch instance made for the run.
  const bool plainImage = link.image && !state.building;
  const bool linked = (state.building && !foreign.target.local) || plainImage;
  const auto linkedKind =
      each ? OpcodeKind::LinkedCallEach : OpcodeKind::LinkedCall;
  CellRef holder;
  if (plainImage) {
    auto site = abi::plainImageLink(ctx.vm(), foreign.target);
    if (!site)
      return lower::fail(CompileError::NotExportable,
                         "vlace: import: " + name + ": " + site.error().message,
                         loc);
    holder = *site;
  } else {
    if (!state.building && !foreign.target.local)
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
      // A signed call's frame takes a list as the one value it is.
      actuals.push_back(cellPort ? values[i].cell
                        : foreign.target.local
                            ? streamOf(ctx, values[i]).cell
                            : listItems(ctx, values[i]).cell);
    }
    if (streamResult) result = freshStream(ctx, "#vlace_foreign_results");
    const CellRef call =
        ctx.emitOp(linked ? linkedKind : OpcodeKind::InvokeFrame, label);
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
    const CellRef call =
        ctx.emitOp(linked ? linkedKind : OpcodeKind::ApplyClosure, label);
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
  return lower::Operand(result.cell, lower::Evaluation::Whnf);
}

/// The same call as a VLACE value: a stream of answers is a list.
lower::Lowered<lower::Operand>
foreignValue(lower::LowerContext &ctx, const std::string &name,
             const ModulesState::Foreign &foreign,
             std::span<const lower::Operand> values, const SourceLocation loc) {
  auto result = emitForeignCall(ctx, name, foreign, values, false, loc);
  if (!result) return result;
  const auto &signature = foreign.target.signature;
  if (answersWithStream(ctx.vm(), foreign.target.link))
    return lower::listOfStream(ctx, *result, loc,
                               signature ? &signature->answer : nullptr);
  // A signature says that the answer is a function to call.
  auto value =
      signature && signature->answer.kind == abi::SignatureType::Kind::Function
          ? lower::receiveFunction(ctx, *result, signature->answer, loc)
          : lower::fromForeign(ctx, *result, loc);
  return value ? lower::forceOperand(ctx, *value, loc) : value;
}

lower::Lowered<lower::Operand>
lowerForeignCall(lower::LowerContext &ctx, const std::string &name,
                 const ModulesState::Foreign &foreign,
                 std::span<const lower::Operand> args,
                 const SourceLocation loc) {
  const auto values = foreignArguments(ctx, foreign.target, args, loc);
  if (!values) return std::unexpected(values.error());
  return foreignValue(ctx, name, foreign, *values, loc);
}

/// A saturated application of a name: `f a b`, and `f a $ b`.
struct Application {
  std::string name;
  std::vector<const ExprNode *> args;
};

std::optional<Application> applicationOf(const ExprNode &e) {
  std::vector<const ExprNode *> reversed;
  const ExprNode *head = &e;
  while (true) {
    if (const auto *app = std::get_if<EApp>(&head->node)) {
      reversed.push_back(app->arg.get());
      head = app->fn.get();
    } else if (const auto *dollar = std::get_if<EBinOp>(&head->node);
               dollar && dollar->op == "$" && reversed.empty()) {
      reversed.push_back(dollar->rhs.get());
      head = dollar->lhs.get();
    } else {
      break;
    }
  }
  const auto *name = std::get_if<EVar>(&head->node);
  if (name == nullptr || reversed.empty()) return std::nullopt;
  return Application{.name = name->name,
                     .args = {reversed.rbegin(), reversed.rend()}};
}

/// The list functions that read a generator's answers as they come.
enum class BoundedForm : std::uint8_t { Take, Head, Any, Fold, Length };

struct BoundedName {
  std::string_view name;
  BoundedForm form;
  std::size_t arity;
};

constexpr std::array boundedNames{
    BoundedName{"take", BoundedForm::Take, 2},
    BoundedName{"head", BoundedForm::Head, 1},
    BoundedName{"any", BoundedForm::Any, 2},
    BoundedName{"fold", BoundedForm::Fold, 3},
    BoundedName{"foldl", BoundedForm::Fold, 3},
    BoundedName{"length", BoundedForm::Length, 1},
};

/// The form @p name stands for here: the prelude's function of that name, or
/// the name itself where the program gives it no meaning of its own.
const BoundedName *boundedForm(lower::LowerContext &ctx,
                               const std::string &name) {
  if (ctx.lookup(name) || modules(ctx).foreign.contains(name)) return nullptr;
  const auto &prelude = modules(ctx).prelude;
  const auto imported = prelude.find(name);
  const bool declared = lower::isDeclaredHere(ctx, name);
  if (declared || (imported == prelude.end() && lower::isTopLevel(ctx, name)))
    return nullptr;
  const std::string_view plain =
      imported == prelude.end() ? std::string_view{name} : imported->second;
  const auto found = std::ranges::find(boundedNames, plain, &BoundedName::name);
  return found == boundedNames.end() ? nullptr : &*found;
}

/// The import @p call calls with all its arguments, none of them left open;
/// null for any other application.
const ModulesState::Foreign *foreignOf(lower::LowerContext &ctx,
                                       const Application &call) {
  if (ctx.lookup(call.name) || lower::isTopLevel(ctx, call.name))
    return nullptr;
  const auto &foreign = modules(ctx).foreign;
  const auto found    = foreign.find(call.name);
  if (found == foreign.end() || found->second.arity != call.args.size() ||
      found->second.target.link.predicate() ||
      std::ranges::any_of(call.args, [](const ExprNode *argument) {
        const auto *name = std::get_if<EVar>(&argument->node);
        return name != nullptr && name->name == abi::kOpenArgument;
      }))
    return nullptr;
  return &found->second;
}

/// The call @p node makes when it is one of an import that answers one cell,
/// for another import to take as it is.
std::optional<Application> handedOver(lower::LowerContext &ctx,
                                      const ExprNode &node) {
  auto call = applicationOf(node);
  if (!call) return std::nullopt;
  const auto *foreign = foreignOf(ctx, *call);
  if (foreign == nullptr || foreign->target.link.lazyAnswers ||
      foreign->target.link.form != abi::CallForm::Frame ||
      answersWithStream(ctx.vm(), foreign->target.link))
    return std::nullopt;
  return call;
}

/// The arguments of @p call of @p foreign as the call passes them: what
/// another import answers straight to this one goes as the cell it is, with
/// its links, and any other as foreignArguments gives it.
lower::Lowered<std::vector<lower::Operand>>
directArguments(lower::LowerContext &ctx, const ModulesState::Foreign &foreign,
                const Application &call, const SourceLocation loc) {
  std::vector<lower::Operand> values;
  for (std::size_t formal = 0; formal < call.args.size(); ++formal) {
    const auto &argument = *call.args[formal];
    if (!foreign.target.link.takesLazy(formal))
      if (const auto inner = handedOver(ctx, argument)) {
        const auto callee = *foreignOf(ctx, *inner);
        const auto given  = directArguments(ctx, callee, *inner, argument.loc);
        if (!given) return std::unexpected(given.error());
        auto answer = emitForeignCall(ctx, abi::keyName(callee.target.key),
                                      callee, *given, false, argument.loc);
        if (!answer) return std::unexpected(answer.error());
        values.push_back(*answer);
        continue;
      }
    auto lazy = lower::lowerLazy(ctx, argument);
    if (!lazy) return std::unexpected(lazy.error());
    auto value = foreignArgument(ctx, foreign.target, formal, *lazy, loc);
    if (!value) return std::unexpected(value.error());
    values.push_back(*value);
  }
  return values;
}

} // namespace

namespace lower {

std::optional<Lowered<Operand>> lowerHandOver(LowerContext &ctx,
                                              const ExprNode &e) {
  const auto outer = applicationOf(e);
  if (!outer) return std::nullopt;
  const auto *found = foreignOf(ctx, *outer);
  if (found == nullptr ||
      std::ranges::none_of(outer->args, [&](const ExprNode *argument) {
        return handedOver(ctx, *argument).has_value();
      }))
    return std::nullopt;
  const auto foreign = *found;
  const auto values  = directArguments(ctx, foreign, *outer, e.loc);
  if (!values) return std::unexpected(values.error());
  return foreignValue(ctx, abi::keyName(foreign.target.key), foreign, *values,
                      e.loc);
}

bool buildingModule(LowerContext &ctx) { return modules(ctx).building; }

std::optional<Lowered<Operand>> lowerBoundedForm(LowerContext &ctx,
                                                 const ExprNode &e) {
  const auto outer = applicationOf(e);
  if (!outer) return std::nullopt;
  const auto *form = boundedForm(ctx, outer->name);
  if (form == nullptr || outer->args.size() != form->arity) return std::nullopt;
  const auto inner = applicationOf(*outer->args.back());
  if (!inner || ctx.lookup(inner->name) || isTopLevel(ctx, inner->name))
    return std::nullopt;
  const auto &foreign = modules(ctx).foreign;
  const auto found    = foreign.find(inner->name);
  if (found == foreign.end() || found->second.arity != inner->args.size() ||
      !answersWithStream(ctx.vm(), found->second.target.link))
    return std::nullopt;
  auto callee           = found->second;
  const std::string key = abi::keyName(callee.target.key);
  if (callee.target.local && callee.imported) {
    // The frame that calls a signed import takes every answer at once; this
    // one takes the next when it is asked for.
    auto oneByOne =
        boundImport(ctx.core(), ctx.vm(), callee.path, *callee.imported,
                    modules(ctx).building, abi::AnswerMode::Each);
    if (!oneByOne) return std::unexpected(moduleError(oneByOne.error(), e.loc));
    noteImport(ctx, *oneByOne);
    callee.target = std::move(oneByOne->target);
  }

  // The count of a take is evaluated before the first answer. A function, and
  // the start of a fold, stay unevaluated: with no answers nothing asks for
  // the one, and the other is what the fold comes to.
  std::vector<Operand> before;
  for (std::size_t index = 0; index + 1 < outer->args.size(); ++index) {
    auto operand = lowerLazy(ctx, *outer->args[index]);
    if (operand && form->form == BoundedForm::Take)
      operand = forceOperand(ctx, *operand, e.loc);
    if (!operand) return operand;
    before.push_back(*operand);
  }
  const auto result = ctx.newRegister();
  const auto done   = ctx.mintLabel("#vlace_bounded_done");
  const auto finish = [&](const Operand value) {
    emitCopyReference(ctx, value, result);
  };
  const auto constant = [&ctx](const auto value) {
    return ctx.emitConstant(CellValue{value});
  };
  const auto test = [&](const OpcodeKind kind, const CellRef left,
                        const CellRef right) {
    const auto out = ctx.newRegister();
    emitOp(ctx, kind, "#vlace_bounded_test", {left, right}, {out.cell});
    return out;
  };
  if (form->form == BoundedForm::Take) {
    // `take 0` asks for nothing, and a Collect's limit of 0 is no limit.
    const auto some = ctx.mintLabel("#vlace_bounded_some");
    ctx.branchIfFalse(test(OpcodeKind::Lte, before.front().cell,
                           constant(std::int64_t{0}).cell),
                      some);
    auto nil = makeTerm(ctx, "Nil", {}, e.loc);
    if (!nil) return nil;
    finish(*nil);
    ctx.jumpTo(done);
    ctx.placeLabel(some);
  }
  std::vector<Operand> actuals;
  for (const auto *arg : inner->args) {
    auto operand = lowerLazy(ctx, *arg);
    if (!operand) return operand;
    actuals.push_back(*operand);
  }
  const auto values = foreignArguments(ctx, callee.target, actuals, e.loc);
  if (!values) return std::unexpected(values.error());

  // Each answer is read where the generator left it, and only what is kept
  // outlives the backtracking that asks for the next: the end of the answers,
  // or the limit met, goes on at `end` (module ABI extensions,
  // ext.linked-calls).
  const bool counts =
      form->form == BoundedForm::Length || form->form == BoundedForm::Any;
  const auto limit =
      form->form == BoundedForm::Take ? before.front()
      : form->form == BoundedForm::Head || form->form == BoundedForm::Any
          ? constant(std::int64_t{1})
          : constant(std::int64_t{0});
  const auto end   = ctx.mintLabel("#vlace_bounded_end");
  const auto kept  = ctx.newRegister();
  const auto after = ctx.mintLabel("#vlace_bounded_after");
  // A run's first stream op has to come before any choice point.
  std::ignore        = freshStream(ctx, "#vlace_bounded_streams");
  const CellRef open = ctx.emitOp(OpcodeKind::Collect, "#vlace_bounded");
  ctx.emitInput(open, end);
  ctx.emitInput(open, constant(std::int64_t{counts ? 1 : 0}).cell);
  ctx.emitInput(open, limit.cell);
  ctx.emitOutput(open, kept.cell);
  emitOp(ctx, OpcodeKind::Choice, "#vlace_bounded_resume", {after});
  auto answer = emitForeignCall(ctx, key, callee, *values, true, e.loc);
  if (!answer) return answer;
  const auto iterator = ctx.newRegister();
  emitOp(ctx, OpcodeKind::StreamBegin, "#vlace_bounded_answer", {answer->cell},
         {iterator.cell});
  const auto loop = ctx.mintLabel("#vlace_bounded_loop");
  const auto next = ctx.mintLabel("#vlace_bounded_next");
  ctx.placeLabel(loop);
  const auto item    = ctx.newRegister();
  const auto present = ctx.newRegister();
  emitOp(ctx, OpcodeKind::IteratorNext, "#vlace_bounded_item", {iterator.cell},
         {item.cell, present.cell});
  ctx.branchIfFalse(present, next);
  if (form->form == BoundedForm::Any) {
    auto value = fromForeign(ctx, Operand(item.cell, Evaluation::Whnf), e.loc);
    if (!value) return value;
    auto holds = applyOperand(ctx, before.front(), *value, e.loc);
    if (holds) holds = forceOperand(ctx, *holds, e.loc);
    if (!holds) return holds;
    ctx.branchIfFalse(*holds, loop);
  }
  emitOp(ctx, OpcodeKind::Keep, "#vlace_bounded_keep", {item.cell});
  ctx.jumpTo(loop);
  ctx.placeLabel(next);
  emitOp(ctx, OpcodeKind::Fail, "#vlace_bounded_another", {});
  ctx.placeLabel(after);
  emitOp(ctx, OpcodeKind::Fail, "#vlace_bounded_no_more", {});
  ctx.placeLabel(end);

  switch (form->form) {
  case BoundedForm::Length:
    finish(kept);
    break;
  case BoundedForm::Any:
    finish(test(OpcodeKind::Gt, kept.cell, constant(std::int64_t{0}).cell));
    break;
  case BoundedForm::Take: {
    auto list = listOfStream(ctx, kept, e.loc);
    if (!list) return list;
    finish(*list);
    break;
  }
  case BoundedForm::Head: {
    const auto first = ctx.newRegister();
    const auto there = ctx.newRegister();
    const auto walk  = ctx.newRegister();
    const auto some  = ctx.mintLabel("#vlace_bounded_some");
    const auto none  = ctx.mintLabel("#vlace_bounded_none");
    emitOp(ctx, OpcodeKind::StreamBegin, "#vlace_bounded_first", {kept.cell},
           {walk.cell});
    emitOp(ctx, OpcodeKind::IteratorNext, "#vlace_bounded_first_item",
           {walk.cell}, {first.cell, there.cell});
    ctx.branchIfFalse(there, none);
    auto value = fromForeign(ctx, Operand(first.cell, Evaluation::Whnf), e.loc);
    if (!value) return value;
    finish(*value);
    ctx.jumpTo(some);
    ctx.placeLabel(none);
    ctx.emitRuntimeFailure(CompileError::NonExhaustiveMatch, e.loc,
                           "head of no answers: " + inner->name + " gave none");
    ctx.placeLabel(some);
    break;
  }
  case BoundedForm::Fold: {
    // The step may keep any value, so it runs over what was kept, first
    // answer first.
    finish(before[1]);
    const auto walk = ctx.newRegister();
    emitOp(ctx, OpcodeKind::StreamBegin, "#vlace_bounded_fold", {kept.cell},
           {walk.cell});
    const auto step  = ctx.mintLabel("#vlace_bounded_fold_step");
    const auto ended = ctx.mintLabel("#vlace_bounded_fold_done");
    ctx.placeLabel(step);
    const auto value = ctx.newRegister();
    const auto more  = ctx.newRegister();
    emitOp(ctx, OpcodeKind::IteratorNext, "#vlace_bounded_fold_item",
           {walk.cell}, {value.cell, more.cell});
    ctx.branchIfFalse(more, ended);
    auto read = fromForeign(ctx, Operand(value.cell, Evaluation::Whnf), e.loc);
    if (!read) return read;
    auto partial = applyOperand(ctx, before[0], result, e.loc);
    if (partial) partial = forceOperand(ctx, *partial, e.loc);
    if (partial) partial = applyOperand(ctx, *partial, *read, e.loc);
    if (partial) partial = forceOperand(ctx, *partial, e.loc);
    if (!partial) return partial;
    finish(*partial);
    ctx.jumpTo(step);
    ctx.placeLabel(ended);
    break;
  }
  }
  ctx.placeLabel(done);
  return forceOperand(ctx, Operand(result.cell), e.loc);
}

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

bool viewsMayBeMet(LowerContext &ctx) {
  const auto &state = modules(ctx);
  return state.building || !state.foreign.empty() ||
         zigzag::vortex::findViewDimensions(ctx.core());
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
  if (!module) return std::unexpected(unknownModule(d.modulePath, loc));
  auto info = abi::readModuleInfo(ctx.vm(), *dims, *module);
  if (!info) return std::unexpected(moduleError(info.error(), loc));

  if (auto refusal = namedTwice(d))
    return fail(refusal->code, std::move(refusal->detail), loc);

  std::set<std::string, std::less<>> boundNames;
  struct Binding {
    const abi::ExportInfo *exported;
    abi::ImportedName imported;
  };
  std::vector<Binding> bindings;
  for (const auto &exported : info->exports)
    if (const auto name = importedNameOf(*info, exported))
      for (auto &imported : bindingsOf(d, *name))
        bindings.push_back({.exported = &exported, .imported = imported});
  for (const auto &binding : bindings) {
    const auto &exported    = *binding.exported;
    const auto &imported    = binding.imported;
    const std::string *name = &imported.name;
    // A VLACE import binds a value: a function's forced thunk or a
    // constructor record, both Data. Another frontend's Routine or Generator
    // is code a thunk cannot stand for: it is bound as a curried function of
    // its arity whose saturated application is a linked call (OAF-23). A
    // predicate is one too, every arity of a name under that name, and a
    // View is the list of the cells it presents, read by such a call.
    const std::string bound =
        d.alias ? *d.alias + "." + imported.local : imported.local;
    const bool value = carriesValue(exported);
    if (!value && (exported.kind == abi::SymbolKind::Routine ||
                   exported.kind == abi::SymbolKind::Generator ||
                   exported.kind == abi::SymbolKind::Fragment ||
                   exported.kind == abi::SymbolKind::PredicateSet ||
                   exported.kind == abi::SymbolKind::View)) {
      if (boundNames.contains(imported.local)) continue;
      auto target =
          boundImport(core, ctx.vm(), d.modulePath, imported,
                      modules(ctx).building, abi::AnswerMode::Collect);
      if (!target) return std::unexpected(moduleError(target.error(), loc));
      noteImport(ctx, *target);
      const auto &link = target->target.link;
      const bool view  = exported.kind == abi::SymbolKind::View;
      if (link.variadic || link.minFormals != link.maxFormals)
        return fail(CompileError::NotExportable,
                    "export " + *name + " of \"" + d.modulePath +
                        "\" takes a varying argument list; an import calls one "
                        "of a fixed arity",
                    loc);
      if (link.resultPorts > 1)
        return fail(CompileError::NotExportable,
                    "export " + *name + " of \"" + d.modulePath +
                        "\" returns " + std::to_string(link.resultPorts) +
                        " results; a call returns one",
                    loc);
      const std::size_t arity = link.minFormals;
      modules(ctx).foreign.insert_or_assign(
          bound, ModulesState::Foreign{.target   = std::move(target->target),
                                       .arity    = arity,
                                       .view     = view || arity == 0,
                                       .path     = d.modulePath,
                                       .imported = imported});
      boundNames.insert(imported.local);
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
    if (constructor && imported.local != imported.name)
      return fail(CompileError::NotExportable,
                  "constructor " + *name + " of \"" + d.modulePath +
                      "\" keeps its name in an import",
                  loc);
    if (!imported.signature.empty())
      if (auto agreed = agreesTo(core, *dims, *symbol, imported); !agreed)
        return std::unexpected(moduleError(agreed.error(), loc));
    // A constructor is unqualified even under an alias: `C.Some` is not a
    // form the parser reads.
    // A value with state, a lazy constant whose first force writes it: each
    // instance reads its own cell for it (LinkedValue's instance flag).
    const bool constant =
        value && exported.routine && exported.routine->parameters.empty();
    const auto id = abi::recordedModuleId(core, *dims, *module);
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
    if (!constructor) {
      auto &prelude = modules(ctx).prelude;
      if (d.modulePath == preludePath)
        prelude.insert_or_assign(bound, *name);
      else
        prelude.erase(bound);
    }
    boundNames.insert(imported.local);
  }
  for (const auto &listed : d.names)
    if (!boundNames.contains(listed.local)) {
      auto refusal = notExported(ctx.vm(), d.modulePath, listed.name);
      return fail(refusal.code, std::move(refusal.detail), loc);
    }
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
  if (path == lower::preludePath) checker.allowPartialCases();
  const auto checked = checker.checkProgram(prog);
  typed              = checked.has_value();
  // A module with a type error is published without types; one that leaves
  // values out would fail in the program that imports it (§5.5).
  if (!typed && checked.error().code == CompileError::NonExhaustiveMatch)
    return std::unexpected(typeError(checked.error()));
  // A program the checker refuses only because it takes a list of another
  // language's answers for one answer fails when it runs, where the list's
  // cell reads as a string to the arithmetic: refused here, by name.
  if (!typed) {
    TypeChecker relaxed;
    std::vector<std::string> listed;
    if (declareImportTypes(relaxed, prog, &listed) && !listed.empty() &&
        relaxed.checkProgram(prog)) {
      std::string names;
      for (const auto &name : listed)
        names += (names.empty() ? "'" : ", '") + name + "'";
      return std::unexpected(EvalError{
          .code   = checked.error().code,
          .detail = checked.error().detail +
                    "; an import without a "
                    "signature of another language's " +
                    names +
                    " answers the list of its answers: take one with head, "
                    "or import it with a signature such as \"Int -> Int\"",
          .loc = checked.error().loc});
    }
  }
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
        // Another frontend reads it by a call of no arguments.
        auto callable = lower::exportCallable(
            ctx, name, {}, !typed || checker.answersAction(name), {});
        if (!callable) return std::unexpected(callable.error());
        callables.emplace(name, *callable);
        functionValues.emplace(name, *cell);
        constants.insert(name);
        continue;
      }
      auto cell = lower::exportTopLevel(ctx, name, {});
      if (!cell) return std::unexpected(cell.error());
      values.emplace_back(name, *cell);
      // Another frontend calls a function through its callable form.
      if (const auto arity = arities.find(name);
          arity != arities.end() && arity->second > 0) {
        std::vector<abi::SignatureType> parameters(arity->second);
        // An answer the checker typed as a scalar is never a list, which
        // spares its callable the code that walks one.
        bool scalarAnswer = false;
        if (const auto signature =
                typed ? checker.signatureOf(name, arity->second)
                      : std::nullopt) {
          std::ranges::transform(signature->parameters, parameters.begin(),
                                 &abi::SignatureParameter::type);
          using Kind   = abi::SignatureType::Kind;
          scalarAnswer = signature->count == abi::AnswerCount::One &&
                         (signature->answer.kind == Kind::Int ||
                          signature->answer.kind == Kind::Float ||
                          signature->answer.kind == Kind::Bool);
        }
        const bool performs = !typed || checker.answersAction(name);
        auto callable = lower::exportCallable(ctx, name, parameters, performs,
                                              {}, scalarAnswer && !performs);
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
    for (const auto &[name, cell] : values) {
      auto def = made->addDefinition(cell);
      if (!def) return std::unexpected(moduleError(def.error()));
      abi::Export exported{
          .key = name, .kind = abi::SymbolKind::Data, .definition = *def};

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
      if (const auto arity = arities.find(name);
          typed && arity != arities.end())
        if (const auto signature = checker.signatureOf(name, arity->second))
          exported.payloads.push_back(abi::signaturePayload(core_, *signature));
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
Compiler::declareImportTypes(TypeChecker &checker, const Program &prog,
                             std::vector<std::string> *listedAsOne) {
  for (const auto &decl : prog.decls) {
    const auto *import = std::get_if<ImportDecl>(&decl);
    if (import == nullptr || import->modulePath == builtinXanaduPath) continue;
    if (import->modulePath == lower::preludePath)
      if (auto installed = installPrelude(); !installed)
        return std::unexpected(installed.error());
    const auto dims   = abi::findModuleDimensions(core_);
    const auto module = dims ? abi::findModuleByPath(core_, import->modulePath)
                             : std::optional<CellRef>{};
    // Without its module the names it gives would read as unbound.
    if (!module) return std::unexpected(unknownModule(import->modulePath, {}));
    const auto info = abi::readModuleInfo(vm_, *dims, *module);
    if (!info) continue;
    if (auto refusal = namedTwice(*import))
      return std::unexpected(*std::move(refusal));
    // Its uses would read as unbound names.
    for (const auto &listed : import->names)
      if (std::ranges::none_of(info->exports, [&](const auto &exported) {
            return importedNameOf(*info, exported) == listed.name;
          }))
        return std::unexpected(
            notExported(vm_, import->modulePath, listed.name));
    for (const auto &exported : info->exports) {
      const auto name = importedNameOf(*info, exported);
      if (!name) continue;
      const bool constructor = std::ranges::any_of(
          exported.payloads, [](const abi::PayloadInfo &payload) {
            return payload.namespaceId == constructorPayload;
          });
      const auto bindings = bindingsOf(*import, *name);
      // A constructor that the import leaves out is one that a value may still
      // have, so a `case` on its type is to cover it.
      if (constructor && bindings.empty()) {
        const auto symbol =
            abi::resolveExport(core_, *dims, *module, exported.key);
        const auto root =
            symbol ? abi::payloadRoot(core_, *dims, *symbol, typesPayload)
                   : std::nullopt;
        if (root)
          if (auto declared = checker.declareUnseenConstructor(
                  *name, core_.arena().textOf(*root));
              !declared)
            return std::unexpected(typeError(declared.error()));
      }
      for (const auto &imported : bindings) {
        const std::string bound = import->alias
                                      ? *import->alias + "." + imported.local
                                      : imported.local;
        const bool value        = carriesValue(exported);
        if (!value && (exported.kind == abi::SymbolKind::Routine ||
                       exported.kind == abi::SymbolKind::Generator ||
                       exported.kind == abi::SymbolKind::Fragment ||
                       exported.kind == abi::SymbolKind::PredicateSet ||
                       exported.kind == abi::SymbolKind::View)) {
          const auto target = abi::findImportTarget(
              vm_, import->modulePath, abi::ExportKey{*name}, "this program");
          const auto signature = [&] -> std::optional<abi::Signature> {
            if (imported.signature.empty())
              return target ? abi::declaredSignature(*target) : std::nullopt;
            auto written = abi::parseSignature(imported.signature);
            return written ? std::optional{*std::move(written)} : std::nullopt;
          }();
          if (!imported.signature.empty() || signature) {
            if (!signature) continue;
            const auto scheme = schemeOf(*signature);
            if (auto declared =
                    exported.kind == abi::SymbolKind::PredicateSet
                        ? checker.declareSignedPredicate(
                              bound, signature->parameters.size(), scheme)
                        : checker.declareImport(bound, scheme);
                !declared)
              return std::unexpected(typeError(declared.error()));
            continue;
          }
          if (!target) continue;
          if (target->link.predicate()) {
            checker.declarePredicate(bound, target->link.maxFormals);
            for (const auto &overload : target->overloads)
              checker.declarePredicate(bound, overload.link.maxFormals);
            continue;
          }
          const bool listed = answersWithStream(vm_, target->link);
          if (listed && listedAsOne != nullptr &&
              !std::ranges::contains(*listedAsOne, bound))
            listedAsOne->push_back(bound);
          checker.declareForeign(bound, target->link.minFormals,
                                 listed && listedAsOne == nullptr);
          continue;
        }
        if (exported.kind != abi::SymbolKind::Data && !value) continue;
        const auto symbol =
            abi::resolveExport(core_, *dims, *module, exported.key);
        if (!symbol) continue;
        const auto root = abi::payloadRoot(core_, *dims, *symbol, typesPayload);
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
