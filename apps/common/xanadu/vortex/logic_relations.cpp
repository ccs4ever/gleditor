/**
 * @file logic_relations.cpp
 * @brief Card P3: the RelationNext machinery (retry-loop emitter, VM provider
 * adapter) and the stdlib-registry and store providers.
 */
#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include "common/xanadu/ops.hpp"
#include "common/xanadu/store.hpp"
#include "common/xanadu/system_docs.hpp"
#include "common/xanadu/vortex/logic_clause_index.hpp"
#include "common/xanadu/vortex/logic_compile.hpp"
#include "common/xanadu/vortex/logic_relations_internal.hpp"
#include "common/xanadu/vortex/module_descriptor.hpp"
#include "common/xanadu/vortex/vortex_core.hpp"
#include "common/xanadu/vortex/vortex_stdlib.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"

namespace zigzag::vortex::logic {

namespace {

// The widest relation is vortex_param/5; a provider of any greater arity
// would otherwise be skipped here and surface only as a missing provider at run
// time.
inline constexpr std::size_t kMaxProviderArity = 5;

inline constexpr std::string_view kAllRelationNames[] = {
    "vortex_module",      "stdlib_module",
    "vortex_function",    "stdlib_function",
    "vortex_instruction", "vortex_contract",
    "vortex_param",       "setting",
    "setting_shape",      "setting_default",
    "transclude",         "xanalink",
    "cell_value",         "cell_link",
    "cell_span",          "bridge_edge",
};

// =============================================================================
// Helper functions for introspection & settings
// =============================================================================

/// One exported symbol: the module and the symbol are two names read off two
/// cells, never one `module/symbol` string, so a name holding '/' or ',' is
/// an ordinary name and nothing is split on the way back in. @c entry is the
/// symbol's entry op, absent for a symbol that exports none.
struct SymbolEntry {
  std::string module;
  std::string symbol;
  std::optional<CellRef> entry;
};

/// Every symbol of every module, narrowed by the given names. Walks the
/// module rank off home and each module's d.symbols rank directly, so the
/// two names are never joined into one path and split again.
std::vector<SymbolEntry>
symbolEntries(VortexCore &core, const std::optional<std::string> &module,
              const std::optional<std::string> &symbol) {
  auto &arena = core.arena();
  std::vector<SymbolEntry> items;
  for (const CellRef mod : rankAfter(arena, core.home(), core.dims().stdlib)) {
    arena.consumeWork();
    std::string moduleName = arena.textOf(mod);
    if (module && *module != moduleName) continue;
    for (const CellRef sym : rankAfter(arena, mod, core.dims().symbols)) {
      arena.consumeWork();
      std::string symbolName = arena.textOf(sym);
      if (symbol && *symbol != symbolName) continue;
      // A definition with several exports is entered through a per-export
      // reference cell (module ABI §6.3); the entry is what it names.
      items.push_back(
          {moduleName, std::move(symbolName), abi::exportEntry(core, sym)});
    }
  }
  return items;
}

/// The text of a bound relation argument, absent for a variable: the filter a
/// provider hands to symbolEntries.
std::optional<std::string> boundName(const VortexStdLib &stdlib,
                                     const VortexCore &core,
                                     const CellRef argument) {
  const auto bound = stdlib.deref(argument);
  if (!bound || stdlib.isVar(*bound)) return std::nullopt;
  return core.arena().textOf(*bound);
}

struct InstructionItem {
  std::string module;
  std::string symbol;
  std::int64_t step{};
  std::string label;
};

std::vector<InstructionItem>
collectInstructions(VortexCore &core, const std::optional<std::string> &module,
                    const std::optional<std::string> &symbol) {
  std::vector<InstructionItem> items;
  for (const auto &entry : symbolEntries(core, module, symbol)) {
    std::optional<CellRef> curOp = entry.entry;
    std::int64_t stepIdx         = 0;
    std::size_t limit            = core.arena().cellCount() + 1;
    while (curOp && limit-- > 0) {
      core.arena().consumeWork();
      items.push_back(
          {entry.module, entry.symbol, stepIdx++, core.arena().textOf(*curOp)});
      curOp = core.arena().linked(*curOp, core.dims().spin, DimVector::POS);
    }
  }
  return items;
}

/// Which side of an operation a contract guards. The query-visible atom is
/// spelled once, by contractKindName; collection and filtering never compare
/// the spelling.
enum class ContractKind : std::uint8_t { Precondition, Postcondition };

[[nodiscard]] constexpr RelationRole roleOf(const ContractKind kind) noexcept {
  return kind == ContractKind::Precondition ? RelationRole::Precondition
                                            : RelationRole::Postcondition;
}

/// Which wing of a function a parameter belongs to.
enum class ParamSide : std::uint8_t { Input, Output };

[[nodiscard]] constexpr RelationRole roleOf(const ParamSide side) noexcept {
  return side == ParamSide::Input ? RelationRole::Input : RelationRole::Output;
}

/// A provider that answers a role as a d.role cell. The cells are shared by
/// the providers of one registry, so a role is one cell however many
/// relations mention it, and an atom in a query's source names that cell.
class RoleProvider : public CoreBoundProvider {
public:
  explicit RoleProvider(std::span<const RelationRole> allowed)
      : allowed_(allowed) {}

  [[nodiscard]] bool accepts(const ArgKind kind,
                             const CellRef target) const override {
    return kind == ArgKind::Role ? allowedRole(target).has_value()
                                 : CoreBoundProvider::accepts(kind, target);
  }

  [[nodiscard]] std::optional<CellRef>
  resolveName(const ArgKind kind, const std::string_view name) override {
    if (kind != ArgKind::Role || !core_)
      return CoreBoundProvider::resolveName(kind, name);
    for (const RelationRole role : allowed_)
      if (roleName(role) == name)
        return core_->arena().makeReference(core_->roleCell(role));
    return std::nullopt;
  }

protected:
  /// The reference an answer carries for @p role.
  [[nodiscard]] CellRef answerOf(const RelationRole role) {
    return referenceTo(core_->arena(), core_->roleCell(role));
  }

  /// The role a bound argument names, nullopt when it names none of ours.
  [[nodiscard]] std::optional<RelationRole> wanted(const CellRef bound) const {
    const auto target = cellRefArgument(core_->arena(), bound);
    return target ? allowedRole(*target) : std::nullopt;
  }

private:
  [[nodiscard]] std::optional<RelationRole>
  allowedRole(const CellRef target) const {
    if (!core_) return std::nullopt;
    const auto role = core_->roleOf(target);
    return role && std::ranges::find(allowed_, *role) != allowed_.end()
               ? role
               : std::nullopt;
  }

  std::span<const RelationRole> allowed_;
};

inline constexpr std::array<RelationRole, 2> kContractRoles{
    RelationRole::Precondition, RelationRole::Postcondition};
inline constexpr std::array<RelationRole, 2> kParamRoles{RelationRole::Input,
                                                         RelationRole::Output};

struct ContractItem {
  std::string module;
  std::string symbol;
  ContractKind kind{ContractKind::Precondition};
  std::string label;
};

std::vector<ContractItem>
collectContracts(VortexCore &core, const std::optional<std::string> &module,
                 const std::optional<std::string> &symbol) {
  std::vector<ContractItem> items;
  for (const auto &entry : symbolEntries(core, module, symbol)) {
    std::optional<CellRef> curOp = entry.entry;
    std::size_t limit            = core.arena().cellCount() + 1;
    while (curOp && limit-- > 0) {
      core.arena().consumeWork();
      for (const CellRef p : core.preconditionsOf(*curOp)) {
        core.arena().consumeWork();
        items.push_back({entry.module, entry.symbol, ContractKind::Precondition,
                         core.arena().textOf(p)});
      }
      for (const CellRef p : core.postconditionsOf(*curOp)) {
        core.arena().consumeWork();
        items.push_back({entry.module, entry.symbol,
                         ContractKind::Postcondition, core.arena().textOf(p)});
      }
      curOp = core.arena().linked(*curOp, core.dims().spin, DimVector::POS);
    }
  }
  return items;
}

struct ParamItem {
  std::string module;
  std::string symbol;
  ParamSide side{ParamSide::Input};
  std::int64_t slotIndex{};
  CellRef target{};
};

// A symbol's parameter cells by side: the ports of a frame or closure
// descriptor, the operand wings of anything else.
struct ParamCells {
  std::vector<CellRef> inputs;
  std::vector<CellRef> outputs;
};

ParamCells paramCellsOf(const VortexVM &vm, const VortexCore &core,
                        const CellRef entry) {
  auto descriptor = entry;
  if (const auto closure = vm.closureDescriptor(entry);
      closure && closure->frameDescriptor)
    descriptor = *closure->frameDescriptor;
  const auto frame = vm.frameDescriptor(descriptor);
  if (!frame)
    return {.inputs = core.inputsOf(entry), .outputs = core.outputsOf(entry)};
  ParamCells out;
  for (const auto &port : frame->argumentPorts) out.inputs.push_back(port.slot);
  for (const auto &port : frame->resultPorts) out.outputs.push_back(port.slot);
  return out;
}

std::vector<ParamItem> collectParams(const VortexVM &vm, VortexCore &core,
                                     const std::optional<std::string> &module,
                                     const std::optional<std::string> &symbol) {
  std::vector<ParamItem> items;
  for (const auto &entry : symbolEntries(core, module, symbol)) {
    if (!entry.entry) continue;
    const auto [inCells, outCells] = paramCellsOf(vm, core, *entry.entry);
    for (std::size_t i = 0; i < inCells.size(); ++i) {
      core.arena().consumeWork();
      items.push_back({entry.module, entry.symbol, ParamSide::Input,
                       static_cast<std::int64_t>(i), inCells[i]});
    }
    for (std::size_t i = 0; i < outCells.size(); ++i) {
      core.arena().consumeWork();
      items.push_back({entry.module, entry.symbol, ParamSide::Output,
                       static_cast<std::int64_t>(i), outCells[i]});
    }
  }
  return items;
}

CellRef makeSettingValueCell(VortexCore &core, VortexStdLib &stdlib,
                             const xanadu::SettingValue &val) {
  if (val.elements.empty()) {
    return core.arena().makeCell("");
  }
  if (val.elements.size() == 1) {
    const auto &el = val.elements[0];
    if (std::holds_alternative<double>(el)) {
      return core.arena().makeScalarCell(std::get<double>(el));
    }
    if (std::holds_alternative<std::int64_t>(el)) {
      return core.arena().makeScalarCell(std::get<std::int64_t>(el));
    }
    if (std::holds_alternative<bool>(el)) {
      return core.arena().makeScalarCell(std::get<bool>(el));
    }
    return core.arena().makeCell(std::get<std::string>(el));
  }
  std::vector<CellRef> elCells;
  elCells.reserve(val.elements.size());
  for (const auto &el : val.elements) {
    core.arena().consumeWork();
    if (std::holds_alternative<double>(el)) {
      elCells.push_back(core.arena().makeScalarCell(std::get<double>(el)));
    } else if (std::holds_alternative<std::int64_t>(el)) {
      elCells.push_back(
          core.arena().makeScalarCell(std::get<std::int64_t>(el)));
    } else if (std::holds_alternative<bool>(el)) {
      elCells.push_back(core.arena().makeScalarCell(std::get<bool>(el)));
    } else {
      elCells.push_back(core.arena().makeCell(std::get<std::string>(el)));
    }
  }
  return stdlib.makeList(elCells);
}

CellRef
makeSettingDefaultCell(VortexCore &core, VortexStdLib &stdlib,
                       const std::vector<xanadu::CellValue> &defaultValues) {
  if (defaultValues.empty()) {
    return core.arena().makeCell("");
  }
  if (defaultValues.size() == 1) {
    const auto &el = defaultValues[0];
    if (std::holds_alternative<double>(el)) {
      return core.arena().makeScalarCell(std::get<double>(el));
    }
    if (std::holds_alternative<std::int64_t>(el)) {
      return core.arena().makeScalarCell(std::get<std::int64_t>(el));
    }
    if (std::holds_alternative<bool>(el)) {
      return core.arena().makeScalarCell(std::get<bool>(el));
    }
    return core.arena().makeCell(std::get<std::string>(el));
  }
  std::vector<CellRef> defCells;
  defCells.reserve(defaultValues.size());
  for (const auto &el : defaultValues) {
    core.arena().consumeWork();
    if (std::holds_alternative<double>(el)) {
      defCells.push_back(core.arena().makeScalarCell(std::get<double>(el)));
    } else if (std::holds_alternative<std::int64_t>(el)) {
      defCells.push_back(
          core.arena().makeScalarCell(std::get<std::int64_t>(el)));
    } else if (std::holds_alternative<bool>(el)) {
      defCells.push_back(core.arena().makeScalarCell(std::get<bool>(el)));
    } else {
      defCells.push_back(core.arena().makeCell(std::get<std::string>(el)));
    }
  }
  return stdlib.makeList(defCells);
}

// =============================================================================
// Relation Providers
// =============================================================================

std::atomic<std::size_t> gSettingsModelBuilds{0};

// The settings model of the bound store, built on first use after a solve
// begins. A solve mints no store operations, so one build serves every answer
// and every settings relation of that solve; rebuilding per answer made an
// enumeration quadratic in the number of settings.
class SettingsModelCache {
public:
  [[nodiscard]] const xanadu::SystemStoreModel &
  get(const xanadu::Store &store) {
    if (!model_) {
      model_.emplace(xanadu::SystemStoreModel::fromStore(store));
      gSettingsModelBuilds.fetch_add(1, std::memory_order_relaxed);
    }
    return *model_;
  }
  void reset() noexcept { model_.reset(); }

private:
  std::optional<xanadu::SystemStoreModel> model_;
};

// Module names carry a colon ("std:math"), which the Prolog lexer reads as an
// operator, so a goal spells one as a quoted atom: vortex_module('std:math').
// Teaching the lexer an unquoted module-qualified atom would claim `:` before
// the language decides what module-qualified calls mean.
class VortexModuleProvider : public CoreBoundProvider {
public:
  explicit VortexModuleProvider(VortexStdLib &stdlib) : stdlib_(stdlib) {}

  [[nodiscard]] std::size_t arity() const noexcept override { return 1; }

  [[nodiscard]] std::span<const ArgKind> signature() const noexcept override {
    static constexpr std::array<ArgKind, 1> kKinds{ArgKind::Atom};
    return kKinds;
  }

  [[nodiscard]] std::optional<RelationAnswer>
  next(const RelationRequest &request) override {
    if (!core_) return std::nullopt;
    const auto mods   = stdlib_.modules();
    const auto limit  = request.limit.value_or(mods.size());
    const auto bound0 = stdlib_.deref(request.arguments[0]);
    const bool isVar0 = !bound0 || stdlib_.isVar(*bound0);

    for (std::size_t i = request.position; i < limit && i < mods.size(); ++i) {
      core_->arena().consumeWork();
      const auto &modName = mods[i];
      if (!isVar0 && core_->arena().textOf(*bound0) != modName) continue;
      const CellRef mCell = core_->arena().makeCell(modName);
      return RelationAnswer{
          .nextPosition = i + 1,
          .limit        = limit,
          .cells        = {mCell},
      };
    }
    return std::nullopt;
  }

private:
  VortexStdLib &stdlib_;
};

class VortexFunctionProvider1 : public CoreBoundProvider {
public:
  explicit VortexFunctionProvider1(VortexStdLib &stdlib) : stdlib_(stdlib) {}

  [[nodiscard]] std::size_t arity() const noexcept override { return 1; }

  [[nodiscard]] std::span<const ArgKind> signature() const noexcept override {
    static constexpr std::array<ArgKind, 1> kKinds{ArgKind::Atom};
    return kKinds;
  }

  [[nodiscard]] std::optional<RelationAnswer>
  next(const RelationRequest &request) override {
    if (!core_) return std::nullopt;
    const auto items  = symbolEntries(*core_, std::nullopt, std::nullopt);
    const auto limit  = request.limit.value_or(items.size());
    const auto bound0 = stdlib_.deref(request.arguments[0]);
    const bool isVar0 = !bound0 || stdlib_.isVar(*bound0);

    for (std::size_t i = request.position; i < limit && i < items.size(); ++i) {
      core_->arena().consumeWork();
      const auto &item = items[i];
      if (!isVar0 && core_->arena().textOf(*bound0) != item.symbol) continue;
      const CellRef fCell = core_->arena().makeCell(item.symbol);
      return RelationAnswer{
          .nextPosition = i + 1,
          .limit        = limit,
          .cells        = {fCell},
      };
    }
    return std::nullopt;
  }

private:
  VortexStdLib &stdlib_;
};

class VortexFunctionProvider2 : public CoreBoundProvider {
public:
  explicit VortexFunctionProvider2(VortexStdLib &stdlib) : stdlib_(stdlib) {}

  [[nodiscard]] std::size_t arity() const noexcept override { return 2; }

  [[nodiscard]] std::span<const ArgKind> signature() const noexcept override {
    static constexpr std::array<ArgKind, 2> kKinds{ArgKind::Atom,
                                                   ArgKind::Atom};
    return kKinds;
  }

  [[nodiscard]] std::optional<RelationAnswer>
  next(const RelationRequest &request) override {
    if (!core_) return std::nullopt;
    const auto items  = symbolEntries(*core_, std::nullopt, std::nullopt);
    const auto limit  = request.limit.value_or(items.size());
    const auto bound0 = stdlib_.deref(request.arguments[0]);
    const bool isVar0 = !bound0 || stdlib_.isVar(*bound0);
    const auto bound1 = stdlib_.deref(request.arguments[1]);
    const bool isVar1 = !bound1 || stdlib_.isVar(*bound1);

    for (std::size_t i = request.position; i < limit && i < items.size(); ++i) {
      core_->arena().consumeWork();
      const auto &item = items[i];
      if (!isVar0 && core_->arena().textOf(*bound0) != item.module) continue;
      if (!isVar1 && core_->arena().textOf(*bound1) != item.symbol) continue;
      const CellRef mCell = core_->arena().makeCell(item.module);
      const CellRef fCell = core_->arena().makeCell(item.symbol);
      return RelationAnswer{
          .nextPosition = i + 1,
          .limit        = limit,
          .cells        = {mCell, fCell},
      };
    }
    return std::nullopt;
  }

private:
  VortexStdLib &stdlib_;
};

class VortexInstructionProvider : public CoreBoundProvider {
public:
  explicit VortexInstructionProvider(VortexStdLib &stdlib) : stdlib_(stdlib) {}

  [[nodiscard]] std::size_t arity() const noexcept override { return 4; }

  [[nodiscard]] std::span<const ArgKind> signature() const noexcept override {
    static constexpr std::array<ArgKind, 4> kKinds{
        ArgKind::Atom, ArgKind::Atom, ArgKind::Integer, ArgKind::Atom};
    return kKinds;
  }

  [[nodiscard]] std::optional<RelationAnswer>
  next(const RelationRequest &request) override {
    if (!core_) return std::nullopt;
    const auto items = collectInstructions(
        *core_, boundName(stdlib_, *core_, request.arguments[0]),
        boundName(stdlib_, *core_, request.arguments[1]));
    const auto limit = request.limit.value_or(items.size());

    const auto bound2 = stdlib_.deref(request.arguments[2]);
    const bool isVar2 = !bound2 || stdlib_.isVar(*bound2);
    const auto bound3 = stdlib_.deref(request.arguments[3]);
    const bool isVar3 = !bound3 || stdlib_.isVar(*bound3);

    for (std::size_t i = request.position; i < limit && i < items.size(); ++i) {
      core_->arena().consumeWork();
      const auto &item = items[i];
      if (!isVar2) {
        const auto stepVal = core_->arena().asInt64(*bound2);
        if (!stepVal || *stepVal != item.step) continue;
      }
      if (!isVar3 && core_->arena().textOf(*bound3) != item.label) continue;

      const CellRef mCell   = core_->arena().makeCell(item.module);
      const CellRef sCell   = core_->arena().makeCell(item.symbol);
      const CellRef idxCell = core_->arena().makeScalarCell(item.step);
      const CellRef lblCell = core_->arena().makeCell(item.label);
      return RelationAnswer{
          .nextPosition = i + 1,
          .limit        = limit,
          .cells        = {mCell, sCell, idxCell, lblCell},
      };
    }
    return std::nullopt;
  }

private:
  VortexStdLib &stdlib_;
};

class VortexContractProvider : public RoleProvider {
public:
  explicit VortexContractProvider(VortexStdLib &stdlib)
      : RoleProvider(kContractRoles), stdlib_(stdlib) {}

  [[nodiscard]] std::size_t arity() const noexcept override { return 4; }

  [[nodiscard]] std::span<const ArgKind> signature() const noexcept override {
    static constexpr std::array<ArgKind, 4> kKinds{
        ArgKind::Atom, ArgKind::Atom, ArgKind::Role, ArgKind::Atom};
    return kKinds;
  }

  [[nodiscard]] std::optional<RelationAnswer>
  next(const RelationRequest &request) override {
    if (!core_) return std::nullopt;
    const auto items = collectContracts(
        *core_, boundName(stdlib_, *core_, request.arguments[0]),
        boundName(stdlib_, *core_, request.arguments[1]));
    const auto limit = request.limit.value_or(items.size());

    const auto bound2 = stdlib_.deref(request.arguments[2]);
    const auto wantedKind =
        bound2 && !stdlib_.isVar(*bound2) ? wanted(*bound2) : std::nullopt;
    const auto bound3 = stdlib_.deref(request.arguments[3]);
    const bool isVar3 = !bound3 || stdlib_.isVar(*bound3);

    for (std::size_t i = request.position; i < limit && i < items.size(); ++i) {
      core_->arena().consumeWork();
      const auto &item = items[i];
      if (wantedKind && *wantedKind != roleOf(item.kind)) continue;
      if (!isVar3 && core_->arena().textOf(*bound3) != item.label) continue;

      const CellRef mCell    = core_->arena().makeCell(item.module);
      const CellRef sCell    = core_->arena().makeCell(item.symbol);
      const CellRef typeCell = answerOf(roleOf(item.kind));
      const CellRef lblCell  = core_->arena().makeCell(item.label);
      return RelationAnswer{
          .nextPosition = i + 1,
          .limit        = limit,
          .cells        = {mCell, sCell, typeCell, lblCell},
      };
    }
    return std::nullopt;
  }

private:
  VortexStdLib &stdlib_;
};

class VortexParamProvider : public RoleProvider {
public:
  explicit VortexParamProvider(VortexStdLib &stdlib)
      : RoleProvider(kParamRoles), stdlib_(stdlib) {}

  [[nodiscard]] std::size_t arity() const noexcept override { return 5; }

  [[nodiscard]] std::span<const ArgKind> signature() const noexcept override {
    static constexpr std::array<ArgKind, 5> kKinds{
        ArgKind::Atom, ArgKind::Atom, ArgKind::Role, ArgKind::Integer,
        ArgKind::Cell};
    return kKinds;
  }

  [[nodiscard]] std::optional<RelationAnswer>
  next(const RelationRequest &request) override {
    if (!core_) return std::nullopt;
    const auto items = collectParams(
        stdlib_.vm(), *core_, boundName(stdlib_, *core_, request.arguments[0]),
        boundName(stdlib_, *core_, request.arguments[1]));
    const auto limit = request.limit.value_or(items.size());

    const auto bound2 = stdlib_.deref(request.arguments[2]);
    const auto wantedSide =
        bound2 && !stdlib_.isVar(*bound2) ? wanted(*bound2) : std::nullopt;
    const auto bound3 = stdlib_.deref(request.arguments[3]);
    const bool isVar3 = !bound3 || stdlib_.isVar(*bound3);
    const auto bound4 = stdlib_.deref(request.arguments[4]);
    const bool isVar4 = !bound4 || stdlib_.isVar(*bound4);

    for (std::size_t i = request.position; i < limit && i < items.size(); ++i) {
      core_->arena().consumeWork();
      const auto &item = items[i];
      if (wantedSide && *wantedSide != roleOf(item.side)) continue;
      if (!isVar3) {
        const auto slotVal = core_->arena().asInt64(*bound3);
        if (!slotVal || *slotVal != item.slotIndex) continue;
      }
      if (!isVar4) {
        const auto targetVal = cellRefArgument(core_->arena(), *bound4);
        if (!targetVal || *targetVal != item.target) continue;
      }

      const CellRef mCell    = core_->arena().makeCell(item.module);
      const CellRef sCell    = core_->arena().makeCell(item.symbol);
      const CellRef wCell    = answerOf(roleOf(item.side));
      const CellRef idxCell  = core_->arena().makeScalarCell(item.slotIndex);
      const CellRef slotCell = referenceTo(core_->arena(), item.target);
      return RelationAnswer{
          .nextPosition = i + 1,
          .limit        = limit,
          .cells        = {mCell, sCell, wCell, idxCell, slotCell},
      };
    }
    return std::nullopt;
  }

private:
  VortexStdLib &stdlib_;
};

class SettingProvider : public CoreBoundProvider {
public:
  SettingProvider(VortexStdLib &stdlib,
                  std::shared_ptr<SettingsModelCache> cache)
      : stdlib_(stdlib), cache_(std::move(cache)) {}

  void beginSolve() override { cache_->reset(); }

  [[nodiscard]] std::size_t arity() const noexcept override { return 2; }

  [[nodiscard]] std::span<const ArgKind> signature() const noexcept override {
    static constexpr std::array<ArgKind, 2> kKinds{ArgKind::Atom, ArgKind::Any};
    return kKinds;
  }

  [[nodiscard]] std::optional<RelationAnswer>
  next(const RelationRequest &request) override {
    if (!core_) return std::nullopt;
    const auto bound0 = stdlib_.deref(request.arguments[0]);
    const bool isVar0 = !bound0 || stdlib_.isVar(*bound0);

    if (stdlib_.boundStore() != nullptr) {
      const auto &settings = cache_->get(*stdlib_.boundStore()).settings();
      const auto limit     = request.limit.value_or(settings.size());

      for (std::size_t i = request.position; i < limit && i < settings.size();
           ++i) {
        core_->arena().consumeWork();
        const auto &s = settings[i];
        if (!isVar0 && core_->arena().textOf(*bound0) != s.name) continue;

        const CellRef nameCell = core_->arena().makeCell(s.name);
        const CellRef valCell  = makeSettingValueCell(*core_, stdlib_, s.value);
        return RelationAnswer{
            .nextPosition = i + 1,
            .limit        = limit,
            .cells        = {nameCell, valCell},
        };
      }
    } else {
      // Unbound store: walk home() along d.vars
      const DimRef varsDim = core_->dims().vars;
      const DimRef valsDim = core_->dims().values;
      std::vector<std::pair<std::string, CellRef>> entries;
      std::optional<CellRef> curVar =
          core_->arena().linked(core_->home(), varsDim, DimVector::POS);
      std::size_t countLimit = core_->arena().cellCount() + 1;
      while (curVar && countLimit-- > 0) {
        core_->arena().consumeWork();
        const std::string sName = core_->arena().textOf(*curVar);
        const auto curVal =
            core_->arena().linked(*curVar, valsDim, DimVector::POS);
        entries.emplace_back(sName,
                             curVal.value_or(core_->arena().makeCell("")));
        curVar = core_->arena().linked(*curVar, varsDim, DimVector::POS);
      }
      const auto limit = request.limit.value_or(entries.size());
      for (std::size_t i = request.position; i < limit && i < entries.size();
           ++i) {
        core_->arena().consumeWork();
        const auto &entry = entries[i];
        if (!isVar0 && core_->arena().textOf(*bound0) != entry.first) continue;

        const CellRef nameCell = core_->arena().makeCell(entry.first);
        return RelationAnswer{
            .nextPosition = i + 1,
            .limit        = limit,
            .cells        = {nameCell, entry.second},
        };
      }
    }
    return std::nullopt;
  }

private:
  VortexStdLib &stdlib_;
  std::shared_ptr<SettingsModelCache> cache_;
};

class SettingShapeProvider : public CoreBoundProvider {
public:
  SettingShapeProvider(VortexStdLib &stdlib,
                       std::shared_ptr<SettingsModelCache> cache)
      : stdlib_(stdlib), cache_(std::move(cache)) {}

  void beginSolve() override {
    cache_->reset();
    items_.reset();
  }

  [[nodiscard]] std::size_t arity() const noexcept override { return 2; }

  [[nodiscard]] std::span<const ArgKind> signature() const noexcept override {
    static constexpr std::array<ArgKind, 2> kKinds{ArgKind::Atom, ArgKind::Any};
    return kKinds;
  }

  [[nodiscard]] std::optional<RelationAnswer>
  next(const RelationRequest &request) override {
    if (!core_ || stdlib_.boundStore() == nullptr) return std::nullopt;

    if (!items_) {
      items_.emplace();
      for (const auto &s : cache_->get(*stdlib_.boundStore()).settings()) {
        core_->arena().consumeWork();
        for (const auto &alt : s.schema.alternatives) {
          core_->arena().consumeWork();
          items_->push_back({s.name, alt.expectedTypes});
        }
      }
    }
    const auto &items = *items_;

    const auto limit  = request.limit.value_or(items.size());
    const auto bound0 = stdlib_.deref(request.arguments[0]);
    const bool isVar0 = !bound0 || stdlib_.isVar(*bound0);

    for (std::size_t i = request.position; i < limit && i < items.size(); ++i) {
      core_->arena().consumeWork();
      const auto &item = items[i];
      if (!isVar0 && core_->arena().textOf(*bound0) != item.name) continue;

      const CellRef nameCell = core_->arena().makeCell(item.name);
      std::vector<CellRef> typeCells;
      typeCells.reserve(item.types.size());
      for (const auto &t : item.types) {
        core_->arena().consumeWork();
        typeCells.push_back(core_->arena().makeCell(t));
      }
      const CellRef shapeCell = stdlib_.makeList(typeCells);
      return RelationAnswer{
          .nextPosition = i + 1,
          .limit        = limit,
          .cells        = {nameCell, shapeCell},
      };
    }
    return std::nullopt;
  }

private:
  VortexStdLib &stdlib_;
  std::shared_ptr<SettingsModelCache> cache_;
  struct ShapeItem {
    std::string name;
    std::vector<std::string> types;
  };
  std::optional<std::vector<ShapeItem>> items_;
};

class SettingDefaultProvider : public CoreBoundProvider {
public:
  SettingDefaultProvider(VortexStdLib &stdlib,
                         std::shared_ptr<SettingsModelCache> cache)
      : stdlib_(stdlib), cache_(std::move(cache)) {}

  void beginSolve() override {
    cache_->reset();
    items_.reset();
  }

  [[nodiscard]] std::size_t arity() const noexcept override { return 2; }

  [[nodiscard]] std::span<const ArgKind> signature() const noexcept override {
    static constexpr std::array<ArgKind, 2> kKinds{ArgKind::Atom, ArgKind::Any};
    return kKinds;
  }

  [[nodiscard]] std::optional<RelationAnswer>
  next(const RelationRequest &request) override {
    if (!core_ || stdlib_.boundStore() == nullptr) return std::nullopt;

    if (!items_) {
      items_.emplace();
      for (const auto &s : cache_->get(*stdlib_.boundStore()).settings()) {
        core_->arena().consumeWork();
        for (const auto &alt : s.schema.alternatives) {
          core_->arena().consumeWork();
          items_->push_back({s.name, alt.defaultValues});
        }
      }
    }
    const auto &items = *items_;

    const auto limit  = request.limit.value_or(items.size());
    const auto bound0 = stdlib_.deref(request.arguments[0]);
    const bool isVar0 = !bound0 || stdlib_.isVar(*bound0);

    for (std::size_t i = request.position; i < limit && i < items.size(); ++i) {
      core_->arena().consumeWork();
      const auto &item = items[i];
      if (!isVar0 && core_->arena().textOf(*bound0) != item.name) continue;

      const CellRef nameCell = core_->arena().makeCell(item.name);
      const CellRef defCell =
          makeSettingDefaultCell(*core_, stdlib_, item.defaults);
      return RelationAnswer{
          .nextPosition = i + 1,
          .limit        = limit,
          .cells        = {nameCell, defCell},
      };
    }
    return std::nullopt;
  }

private:
  VortexStdLib &stdlib_;
  std::shared_ptr<SettingsModelCache> cache_;
  struct DefaultItem {
    std::string name;
    std::vector<xanadu::CellValue> defaults;
  };
  std::optional<std::vector<DefaultItem>> items_;
};

class TranscludeProvider : public CoreBoundProvider {
public:
  explicit TranscludeProvider(VortexStdLib &stdlib) : stdlib_(stdlib) {}

  [[nodiscard]] std::size_t arity() const noexcept override { return 3; }

  [[nodiscard]] std::span<const ArgKind> signature() const noexcept override {
    static constexpr std::array<ArgKind, 3> kKinds{ArgKind::Atom, ArgKind::Atom,
                                                   ArgKind::Atom};
    return kKinds;
  }

  [[nodiscard]] std::optional<RelationAnswer>
  next(const RelationRequest &request) override {
    if (!core_ || stdlib_.boundStore() == nullptr) return std::nullopt;

    const auto &store = *stdlib_.boundStore();
    const auto limit  = request.limit.value_or(store.opCount());

    for (std::size_t i = request.position; i < limit && i < store.opCount();
         ++i) {
      core_->arena().consumeWork();
      const auto *cop = store.getCompactOp(static_cast<std::uint32_t>(i));
      if (cop != nullptr && cop->kind == xanadu::OpKind::Transclude) {
        const CellRef oDocCell    = core_->arena().makeCell("store");
        const std::string spanStr = "[" + std::to_string(cop->spanStart) + "," +
                                    std::to_string(cop->spanLength) + "]";
        const CellRef spanCell = core_->arena().makeCell(spanStr);
        const CellRef tDocCell = core_->arena().makeCell("active");
        return RelationAnswer{
            .nextPosition = i + 1,
            .limit        = limit,
            .cells        = {oDocCell, spanCell, tDocCell},
        };
      }
    }
    return std::nullopt;
  }

private:
  VortexStdLib &stdlib_;
};

class XanalinkProvider : public CoreBoundProvider {
public:
  explicit XanalinkProvider(VortexStdLib &stdlib) : stdlib_(stdlib) {}

  [[nodiscard]] std::size_t arity() const noexcept override { return 3; }

  [[nodiscard]] std::span<const ArgKind> signature() const noexcept override {
    static constexpr std::array<ArgKind, 3> kKinds{ArgKind::Atom, ArgKind::Atom,
                                                   ArgKind::Atom};
    return kKinds;
  }

  [[nodiscard]] std::optional<RelationAnswer>
  next(const RelationRequest &request) override {
    if (!core_ || stdlib_.boundStore() == nullptr) return std::nullopt;

    const auto &store = *stdlib_.boundStore();
    std::vector<xanadu::Link> links;
    for (const auto &link : store.linkView()) {
      links.push_back(link);
    }
    const auto limit = request.limit.value_or(links.size());

    for (std::size_t i = request.position; i < limit && i < links.size(); ++i) {
      core_->arena().consumeWork();
      const auto &link = links[i];
      const std::string leftStr =
          link.left.empty() ? "[]"
                            : ("[" + std::to_string(link.left[0].start) + "," +
                               std::to_string(link.left[0].length) + "]");
      const std::string rightStr =
          link.right.empty()
              ? "[]"
              : ("[" + std::to_string(link.right[0].start) + "," +
                 std::to_string(link.right[0].length) + "]");
      const std::string typeStr =
          link.owner.empty() ? std::string(xanadu::linkTypeName(link.type))
                             : link.owner;

      const CellRef lCell = core_->arena().makeCell(leftStr);
      const CellRef tCell = core_->arena().makeCell(typeStr);
      const CellRef rCell = core_->arena().makeCell(rightStr);
      return RelationAnswer{
          .nextPosition = i + 1,
          .limit        = limit,
          .cells        = {lCell, tCell, rCell},
      };
    }
    return std::nullopt;
  }

private:
  VortexStdLib &stdlib_;
};

} // namespace

// =============================================================================
// Registration & Loop Emission
// =============================================================================

void registerStdlibRelations(RelationRegistry &registry, VortexStdLib &stdlib) {
  registry.add("vortex_module", std::make_unique<VortexModuleProvider>(stdlib));
  registry.add("stdlib_module", std::make_unique<VortexModuleProvider>(stdlib));

  registry.add("vortex_function",
               std::make_unique<VortexFunctionProvider1>(stdlib));
  registry.add("vortex_function",
               std::make_unique<VortexFunctionProvider2>(stdlib));
  registry.add("stdlib_function",
               std::make_unique<VortexFunctionProvider1>(stdlib));
  registry.add("stdlib_function",
               std::make_unique<VortexFunctionProvider2>(stdlib));

  registry.add("vortex_instruction",
               std::make_unique<VortexInstructionProvider>(stdlib));
  registry.add("vortex_contract",
               std::make_unique<VortexContractProvider>(stdlib));
  registry.add("vortex_param", std::make_unique<VortexParamProvider>(stdlib));

  const auto settingsModel = std::make_shared<SettingsModelCache>();
  registry.add("setting",
               std::make_unique<SettingProvider>(stdlib, settingsModel));
  registry.add("setting_shape",
               std::make_unique<SettingShapeProvider>(stdlib, settingsModel));
  registry.add("setting_default",
               std::make_unique<SettingDefaultProvider>(stdlib, settingsModel));

  registry.add("transclude", std::make_unique<TranscludeProvider>(stdlib));
  registry.add("xanalink", std::make_unique<XanalinkProvider>(stdlib));
}

namespace {

/// An atom written in a goal where the relation wants a dimension or a role is
/// the name of that cell, and the name is resolved here, as the source is
/// lowered, so the relation only ever compares cells. A name that is nothing
/// is refused here by name, never carried on as text to fail quietly.
CellRef namedArgument(CompileContext &ctx, CoreBoundProvider &provider,
                      const PredicateKey &key, const std::size_t position,
                      const ArgKind kind, const CellRef raw) {
  if (kind != ArgKind::Dimension && kind != ArgKind::Role) return raw;
  const auto actual = ctx.stdlib.deref(raw);
  auto &arena       = ctx.core.arena();
  if (!actual || ctx.stdlib.isVar(*actual) || arena.handleTarget(*actual) ||
      arena.valueKindOf(*actual) != xanadu::ValueKind::None ||
      !ctx.stdlib.argumentsOf(*actual).empty())
    return raw;
  const std::string name = arena.textOf(*actual);
  if (const auto cell = provider.resolveName(kind, name)) return *cell;
  throw LogicRefusal(
      "unknown " +
      std::string(kind == ArgKind::Dimension ? "dimension" : "role") + " '" +
      name + "' in " + key.display() + " argument " +
      std::to_string(position + 1));
}

} // namespace

void emitRelationGoal(CompileContext &ctx, FrameScope &scope, Chain &chain,
                      const PredicateKey &key, const CellRef goal) {
  const auto rawArgs = ctx.stdlib.argumentsOf(goal);
  if (rawArgs.size() != key.arity) {
    throw LogicRefusal("relation " + key.display() + " arity mismatch");
  }

  // 1. Term slots for each argument of the goal.
  auto *bound      = dynamic_cast<CoreBoundProvider *>(ctx.relations.find(key));
  const auto kinds = bound ? bound->signature() : std::span<const ArgKind>{};
  std::vector<CellRef> argSlots;
  argSlots.reserve(key.arity);
  for (std::size_t i = 0; i < rawArgs.size(); ++i) {
    argSlots.push_back(
        emitTerm(ctx, scope, chain,
                 i < kinds.size()
                     ? namedArgument(ctx, *bound, key, i, kinds[i], rawArgs[i])
                     : rawArgs[i]));
  }

  // A provider reads its arguments outside the VM, so a lazy one is evaluated
  // before it is asked.
  if (ctx.lazy)
    for (CellRef &slot : argSlots)
      slot = emitForced(ctx, scope, chain, slot, true);

  // 2. Static constants for relation key and 0.
  const CellRef keyCell  = emitConstant(ctx, chain, key.name);
  const CellRef zeroCell = emitConstant(ctx, chain, std::int64_t{0});

  // 3. Locals for position and limit, initialized to 0.
  const CellRef pos   = newLocal(ctx, scope);
  const CellRef limit = newLocal(ctx, scope);
  const std::array<CellRef, 2> zeroInputs{zeroCell, zeroCell};
  const std::array<CellRef, 1> posOutputs{pos};
  const std::array<CellRef, 1> limitOutputs{limit};
  appendOp(ctx, chain, OpcodeKind::Add, zeroInputs, posOutputs);
  appendOp(ctx, chain, OpcodeKind::Add, zeroInputs, limitOutputs);

  // 4. Loop head label.
  const Label loopLabel = newLabel(ctx);
  placeLabel(ctx, chain, loopLabel);

  // 5. Output slots for RelationNext.
  const CellRef foundSlot     = newLocal(ctx, scope);
  const CellRef nextPosSlot   = newLocal(ctx, scope);
  const CellRef nextLimitSlot = newLocal(ctx, scope);
  std::vector<CellRef> ansSlots;
  ansSlots.reserve(key.arity);
  for (std::size_t i = 0; i < key.arity; ++i) {
    ansSlots.push_back(newLocal(ctx, scope));
  }

  // 6. Append RelationNext opcode.
  std::vector<CellRef> inputs{keyCell, pos, limit};
  inputs.insert(inputs.end(), argSlots.begin(), argSlots.end());

  std::vector<CellRef> outputs{foundSlot, nextPosSlot, nextLimitSlot};
  outputs.insert(outputs.end(), ansSlots.begin(), ansSlots.end());

  appendOp(ctx, chain, OpcodeKind::RelationNext, inputs, outputs);

  // 7. If not found, fail (exhausted).
  emitFailUnless(ctx, scope, chain, foundSlot);

  // 8. Update pos and limit with nextPos and nextLimit.
  const std::array<CellRef, 2> nextPosInputs{nextPosSlot, zeroCell};
  appendOp(ctx, chain, OpcodeKind::Add, nextPosInputs, posOutputs);

  const std::array<CellRef, 2> nextLimitInputs{nextLimitSlot, zeroCell};
  appendOp(ctx, chain, OpcodeKind::Add, nextLimitInputs, limitOutputs);

  // 9. Choice point to retry at loopLabel.
  emitChoice(ctx, chain, loopLabel);

  // 10. Unify each argument slot with its answer slot.
  for (std::size_t i = 0; i < key.arity; ++i) {
    emitUnifyOrFail(ctx, scope, chain, argSlots[i], ansSlots[i]);
  }
}

std::size_t settingsModelBuilds() noexcept {
  return gSettingsModelBuilds.load(std::memory_order_relaxed);
}

void installRelationProvider(CompileContext &ctx) {
  installClauseIndexes(ctx);
  // Taken here, before the query is lowered, so the compiled program and
  // everything the run mints sit above it and stay invisible to a scan.
  const std::size_t scanEnd = ctx.core.arena().cellCount();
  for (const auto nameView : kAllRelationNames) {
    const std::string name(nameView);
    bool hasAny = false;
    for (std::size_t arity = 1; arity <= kMaxProviderArity; ++arity) {
      if (auto *provider = ctx.relations.find(PredicateKey{name, arity})) {
        hasAny = true;
        if (auto *bound = dynamic_cast<CoreBoundProvider *>(provider)) {
          bound->bindCore(&ctx.core);
          bound->bindScan(ctx.stdlib.bootstrapCellCount(), scanEnd);
          bound->beginSolve();
        }
      }
    }
    if (!hasAny) continue;

    ctx.vm.setRelationProvider(
        name,
        [&ctx](const zigzag::vortex::RelationQuery &query)
            -> zigzag::vortex::RelationResult {
          const PredicateKey key{std::string(query.relation),
                                 query.arguments.size()};
          auto *provider = ctx.relations.find(key);
          if (!provider) {
            return std::unexpected("RelationNext: no provider for " +
                                   key.display());
          }
          const RelationRequest req{
              .arguments = query.arguments,
              .position  = static_cast<std::size_t>(
                  std::max<std::int64_t>(0, query.position)),
              .limit = (query.position == 0 && query.limit == 0)
                           ? std::nullopt
                           : std::optional<std::size_t>(
                                 static_cast<std::size_t>(query.limit)),
          };
          if (const auto *bound =
                  dynamic_cast<const CoreBoundProvider *>(provider)) {
            try {
              checkArguments(ctx.stdlib, ctx.core.arena(), key, *bound,
                             query.arguments);
            } catch (const RelationError &err) {
              return std::unexpected(std::string(err.what()));
            }
          }
          const auto ans = provider->next(req);
          if (!ans) {
            return std::optional<zigzag::vortex::RelationAnswer>(std::nullopt);
          }
          return std::optional<zigzag::vortex::RelationAnswer>(
              zigzag::vortex::RelationAnswer{
                  .nextPosition = static_cast<std::int64_t>(ans->nextPosition),
                  .limit        = static_cast<std::int64_t>(ans->limit),
                  .answers      = ans->cells,
              });
        });
  }
}

} // namespace zigzag::vortex::logic
