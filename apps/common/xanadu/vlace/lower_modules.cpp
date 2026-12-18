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
#include <set>
#include <string>
#include <unordered_set>
#include <utility>
#include <variant>
#include <vector>

#include "common/xanadu/vlace/compiler.hpp"
#include "common/xanadu/vlace/lower_cards.hpp"
#include "common/xanadu/vlace/parser.hpp"
#include "common/xanadu/vlace/prelude.hpp"
#include "common/xanadu/vortex/module_descriptor.hpp"
#include "common/xanadu/vortex/module_loader.hpp"
#include "common/xanadu/vortex/opcode_table.hpp"
#include "common/xanadu/zigzag/cell_views.hpp"

namespace xanadu::vlace {

namespace abi = zigzag::vortex::abi;
using zigzag::CellRef;
using zigzag::DimVector;

namespace {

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

} // namespace

namespace lower {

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
  std::set<std::string, std::less<>> bound;
  for (const auto &exported : info->exports) {
    const auto *name = std::get_if<std::string>(&exported.key);
    if (name == nullptr || (!selected.empty() && !selected.contains(*name)))
      continue;
    // A VLACE import binds a value: a function's forced thunk or a
    // constructor record, both Data. Another frontend's Generator, Routine,
    // View, Fragment or predicate set is code a thunk cannot stand for, and
    // calling one from a program is ext.linked-calls' (OAF-23), so it is
    // refused by name instead of being bound as if it were a value.
    if (exported.kind != abi::SymbolKind::Data)
      return fail(CompileError::NotExportable,
                  "export " + *name + " of \"" + d.modulePath + "\" is a " +
                      std::string{abi::symbolKindName(exported.kind)} +
                      "; an import binds only Data exports",
                  loc);
    const auto symbol = abi::resolveExport(core, *dims, *module, exported.key);
    if (!symbol) return std::unexpected(moduleError(symbol.error(), loc));
    const auto entry = abi::exportEntry(core, *symbol);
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
    if (constructor)
      ctx.state().ctors().declare(readConstructor(core, *entry));
    else
      bindTopLevel(ctx, d.alias ? *d.alias + "." + *name : *name, *entry);
    bound.insert(*name);
  }
  for (const auto &name : selected)
    if (!bound.contains(name))
      return fail(CompileError::UnboundIdentifier,
                  "module \"" + d.modulePath + "\" exports no " + name, loc);
  return {};
}

} // namespace lower

std::expected<abi::ModuleBuilder, EvalError>
Compiler::moduleOf(const Program &prog, std::string path,
                   std::string versionLabel) {
  // An importing module's closure would take its dependency's code: the
  // walk stops only at a module cell, not at another module's definitions.
  for (const auto &decl : prog.decls)
    if (const auto *import = std::get_if<ImportDecl>(&decl);
        import != nullptr && import->modulePath != builtinXanaduPath)
      return std::unexpected(
          EvalError{.code   = CompileError::NotExportable,
                    .detail = "vlace: module: a module that imports \"" +
                              import->modulePath +
                              "\" is not built yet; its closure would copy the "
                              "dependency's code",
                    .loc = {}});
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
  try {
    for (const auto &decl : prog.decls)
      if (auto lowered = lower::lowerDecl(ctx, decl); !lowered)
        return std::unexpected(lowered.error());
    std::vector<std::string> functions;
    std::unordered_set<std::string> seen;
    std::vector<lower::CtorInfo> constructors;
    for (const auto &decl : prog.decls) {
      if (const auto *value = std::get_if<ValueDecl>(&decl)) {
        if (seen.insert(value->name).second) functions.push_back(value->name);
      } else if (const auto *data = std::get_if<DataDecl>(&decl)) {
        for (const auto &ctor : data->ctors)
          if (const auto info = lowerState().ctors().find(ctor.name))
            constructors.push_back(*info);
      }
    }
    std::vector<std::pair<std::string, CellRef>> values;
    for (const auto &name : functions) {
      auto cell = lower::exportTopLevel(ctx, name, {});
      if (!cell) return std::unexpected(cell.error());
      values.emplace_back(name, *cell);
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
      if (auto added = made->addExport(
              {.key = name, .kind = abi::SymbolKind::Data, .definition = *def});
          !added)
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
      if (auto added = made->addExport(exported); !added)
        return std::unexpected(moduleError(added.error()));
    }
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
