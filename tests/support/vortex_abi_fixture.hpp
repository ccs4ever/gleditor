/**
 * @file vortex_abi_fixture.hpp
 * @brief The one test fixture that calls standard-library routines through
 *        the module ABI's Context (vortex-module-abi.md §13.1): `call`,
 *        `has` and `entry`, which replaced the stdlib's first-match path
 *        resolution and its raw call (deleted by OAF-17).
 *
 * A test that built its own arena, core, VM and stdlib holds an AbiFixture
 * instead and reaches the same engine through `core`, `vm`, `stdlib` and
 * `arena`, the context's own. A call resolves the module by path and the
 * export by its whole key, binds it to the installer module's instance, and
 * runs it in a scope of its own that commits, so what the routine wrote stays
 * for the test to read and the call's handles end with the scope.
 */
#ifndef GLEDITOR_TESTS_SUPPORT_VORTEX_ABI_FIXTURE_HPP
#define GLEDITOR_TESTS_SUPPORT_VORTEX_ABI_FIXTURE_HPP

#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
#include <variant>
#include <vector>

#include "common/xanadu/vortex/module_abi.hpp"
#include "common/xanadu/vortex/module_descriptor.hpp"
#include "common/xanadu/vortex/module_loader.hpp"
#include "common/xanadu/vortex/module_runtime.hpp"
#include "common/xanadu/zigzag/cell_views.hpp"

namespace test_support {

/// The entry of export @p name of the last module at @p path on @p core's
/// d.stdlib rank, by the module loader's exact resolver (no first match),
/// for a test whose core belongs to a compiler or engine and not a Context.
inline std::optional<zigzag::CellRef>
exportedEntry(const zigzag::vortex::VortexCore &core,
              const std::string_view path, const std::string_view name) {
  namespace abi    = zigzag::vortex::abi;
  const auto found = abi::findModuleByPath(core, path);
  if (!found) return std::nullopt;
  const auto dims = abi::findModuleDimensions(core);
  if (!dims) {
    // A core that never minted the module dimensions has no arity row, so
    // a name is the whole key of each of its symbols.
    for (const auto symbol :
         zigzag::rankAfter(core.arena(), *found, core.dims().symbols))
      if (core.arena().textOf(symbol) == name)
        return abi::exportEntry(core, symbol);
    return std::nullopt;
  }
  const auto symbol = abi::resolveExport(core, *dims, *found,
                                         abi::ExportKey{std::string{name}});
  if (!symbol) return std::nullopt;
  return abi::exportEntry(core, *symbol);
}

/// The head of a rank of fresh cells holding @p items along @p dim, or
/// nothing for no items.
inline std::optional<zigzag::CellRef>
makeRank(zigzag::vortex::VortexCore &core,
         const std::vector<zigzag::vortex::CellValue> &items,
         const zigzag::DimRef dim) {
  std::optional<zigzag::CellRef> head;
  std::optional<zigzag::CellRef> last;
  for (const auto &item : items) {
    const auto cell = core.arena().makeCell();
    core.writeValue(cell, 0, std::nullopt, item);
    if (last)
      zigzag::expectWritten(
          core.arena().link(*last, dim, zigzag::DimVector::POS, cell));
    if (!head) head = cell;
    last = cell;
  }
  return head;
}

/// The values of the cells on @p head's rank along @p dim, from @p head.
inline std::vector<zigzag::vortex::CellValue>
rankValues(const zigzag::vortex::VortexCore &core, const zigzag::CellRef head,
           const zigzag::DimRef dim) {
  std::vector<zigzag::vortex::CellValue> out;
  for (const auto cell : zigzag::rank(core.arena(), head, dim))
    out.push_back(core.render(cell).value());
  return out;
}

struct AbiFixture {
  explicit AbiFixture(const zigzag::vortex::RuntimeLimits &limits  = {},
                      const zigzag::vortex::abi::ContextBase *base = nullptr)
      : runtime(make(limits)), context(open(*runtime, base)),
        worker(zigzag::vortex::abi::workerOf(*context)), arena(worker.arena),
        core(worker.core), vm(worker.vm), stdlib(worker.stdlib) {
    // Each installer module's one instance, made before any scope opens:
    // instantiate mints, so it is refused under a scope, and a test calls
    // routines from inside scopes.
    const auto set = context->moduleSet();
    if (!set) throw std::runtime_error(set.error().message);
    for (const auto &path : stdlib.modules())
      if (const auto id = context->lookup(*set, path))
        if (const auto made = context->instantiate(*set, *id, {}))
          instances.insert_or_assign(path, *made);
    std::ignore = context->release(*set);
  }

  /// The routine `symbol` of the module at `path`, called with positional
  /// `args`: its results, or nothing when it failed, as the stdlib's own
  /// call answered.
  std::vector<zigzag::vortex::CellValue>
  call(const std::string_view path, const std::string_view symbol,
       const std::vector<zigzag::vortex::CellValue> &args,
       const zigzag::vortex::abi::BudgetLimit &budget = {}) {
    const auto outcome = invoke(path, symbol, args, budget);
    if (!outcome) return {};
    return *outcome;
  }

  /// The call's outcome with its fault, for a test that asserts on the kind.
  std::expected<std::vector<zigzag::vortex::CellValue>,
                zigzag::vortex::abi::Fault>
  invoke(const std::string_view path, const std::string_view symbol,
         const std::vector<zigzag::vortex::CellValue> &args,
         const zigzag::vortex::abi::BudgetLimit &budget = {}) {
    namespace abi = zigzag::vortex::abi;
    auto callee   = callable(path, symbol);
    if (!callee) return std::unexpected(callee.error());
    auto scope = context->beginScope({});
    if (!scope) return std::unexpected(scope.error());
    std::vector<std::string> texts;
    texts.reserve(args.size());
    std::vector<abi::Value> values;
    values.reserve(args.size());
    for (const auto &arg : args) {
      auto value = toValue(arg, texts);
      if (!value) return std::unexpected(value.error());
      values.push_back(*value);
    }
    const auto done =
        context->invoke(*scope, abi::CallRequest{.callee       = *callee,
                                                 .positional   = values,
                                                 .named        = {},
                                                 .budget       = budget,
                                                 .cancellation = {}});
    for (const auto &value : values)
      if (const auto *ref = std::get_if<abi::Reference>(&value))
        std::ignore = context->release(ref->target);
    if (const auto *failed = std::get_if<abi::Failed>(&done.outcome))
      return std::unexpected(failed->fault);
    const auto *returned = std::get_if<abi::Returned>(&done.outcome);
    if (returned == nullptr)
      return std::unexpected(abi::fault(zigzag::vortex::FaultKind::Internal,
                                        "the call did not return"));
    std::vector<zigzag::vortex::CellValue> results;
    for (const auto &owned : returned->values)
      results.push_back(cellValue(owned));
    // Read before the scope ends: a Reference names a cell of the scope.
    std::ignore = scope->end(abi::ScopeEnd::Commit);
    return results;
  }

  /// Whether the module at `path` exists, and with `symbol` whether it
  /// exports that name.
  bool has(const std::string_view path,
           const std::optional<std::string_view> symbol = std::nullopt) {
    const auto set = context->moduleSet();
    if (!set) return false;
    bool found = false;
    if (!symbol) {
      found = context->lookup(*set, std::string{path}).has_value();
    } else if (const auto resolved = context->resolve(
                   *set, std::string{path},
                   zigzag::vortex::abi::ExportKey{std::string{*symbol}})) {
      found       = true;
      std::ignore = context->release(*resolved);
    }
    std::ignore = context->release(*set);
    return found;
  }

  /// The entry cell the export runs from, for a test that drives the VM.
  std::optional<zigzag::CellRef> entry(const std::string_view path,
                                       const std::string_view symbol) {
    const auto set = context->moduleSet();
    if (!set) return std::nullopt;
    const auto resolved =
        context->resolve(*set, std::string{path},
                         zigzag::vortex::abi::ExportKey{std::string{symbol}});
    std::ignore = context->release(*set);
    if (!resolved) return std::nullopt;
    const auto cell = zigzag::vortex::abi::symbolEntry(*context, *resolved);
    std::ignore     = context->release(*resolved);
    if (!cell) return std::nullopt;
    return *cell;
  }

  /// A bound callable for the export, cached per (path, symbol) together
  /// with the installer module's one instance.
  std::expected<zigzag::vortex::abi::CallableHandle, zigzag::vortex::abi::Fault>
  callable(const std::string_view path, const std::string_view symbol) {
    namespace abi  = zigzag::vortex::abi;
    const auto key = std::string{path} + '\n' + std::string{symbol};
    if (const auto found = callables.find(key); found != callables.end())
      return found->second;
    auto set = context->moduleSet();
    if (!set) return std::unexpected(set.error());
    auto id = context->lookup(*set, std::string{path});
    if (!id) return std::unexpected(id.error());
    auto symbolHandle = context->resolve(*set, std::string{path},
                                         abi::ExportKey{std::string{symbol}});
    if (!symbolHandle) return std::unexpected(symbolHandle.error());
    auto instance = instanceOf(*set, *id, std::string{path});
    if (!instance) return std::unexpected(instance.error());
    auto bound  = context->bind(*symbolHandle, *instance);
    std::ignore = context->release(*symbolHandle);
    std::ignore = context->release(*set);
    if (!bound) return std::unexpected(bound.error());
    callables.insert_or_assign(key, *bound);
    return *bound;
  }

  std::unique_ptr<zigzag::vortex::abi::Runtime> runtime;
  std::unique_ptr<zigzag::vortex::abi::Context> context;
  zigzag::vortex::WorkerContext &worker;
  zigzag::ArenaManifold &arena;
  zigzag::vortex::VortexCore &core;
  zigzag::vortex::VortexVM &vm;
  zigzag::vortex::VortexStdLib &stdlib;

protected:
  static std::unique_ptr<zigzag::vortex::abi::Runtime>
  make(const zigzag::vortex::RuntimeLimits &limits) {
    auto made = zigzag::vortex::abi::Runtime::create({.limits = limits});
    if (!made) throw std::runtime_error(made.error().message);
    return std::move(*made);
  }
  static std::unique_ptr<zigzag::vortex::abi::Context>
  open(zigzag::vortex::abi::Runtime &runtime,
       const zigzag::vortex::abi::ContextBase *base) {
    auto made = runtime.createContext({.base = base});
    if (!made) throw std::runtime_error(made.error().message);
    return std::move(*made);
  }

  std::expected<zigzag::vortex::abi::InstanceHandle, zigzag::vortex::abi::Fault>
  instanceOf(const zigzag::vortex::abi::ModuleSetHandle set,
             const zigzag::vortex::abi::ModuleId &id, const std::string &path) {
    if (const auto found = instances.find(path); found != instances.end())
      return found->second;
    auto made = context->instantiate(set, id, {});
    if (!made) return std::unexpected(made.error());
    instances.insert_or_assign(path, *made);
    return *made;
  }

  std::expected<zigzag::vortex::abi::Value, zigzag::vortex::abi::Fault>
  toValue(const zigzag::vortex::CellValue &arg,
          std::vector<std::string> &texts) {
    namespace abi = zigzag::vortex::abi;
    using zigzag::vortex::CellReference;
    if (const auto *text = std::get_if<std::string>(&arg)) {
      texts.push_back(*text);
      return abi::Value{abi::TextRef{texts.back()}};
    }
    if (const auto *ref = std::get_if<CellReference>(&arg)) {
      auto handle = abi::adopt(*context, ref->cell);
      if (!handle) return std::unexpected(handle.error());
      return abi::Value{abi::Reference{*handle}};
    }
    if (std::holds_alternative<zigzag::vortex::Absent>(arg))
      return abi::Value{abi::Absent{}};
    if (const auto *i = std::get_if<std::int64_t>(&arg)) return abi::Value{*i};
    if (const auto *d = std::get_if<double>(&arg)) return abi::Value{*d};
    return abi::Value{std::get<bool>(arg)};
  }

  zigzag::vortex::CellValue
  cellValue(const zigzag::vortex::abi::OwnedValue &owned) {
    namespace abi           = zigzag::vortex::abi;
    const abi::Value &value = owned.view();
    if (const auto *text = std::get_if<abi::TextRef>(&value))
      return std::string{text->utf8};
    if (const auto *ref = std::get_if<abi::Reference>(&value)) {
      const auto cell = abi::cellOf(*context, ref->target);
      if (!cell) return zigzag::vortex::Absent{};
      return zigzag::vortex::CellReference{.cell = *cell};
    }
    if (const auto *i = std::get_if<std::int64_t>(&value)) return *i;
    if (const auto *d = std::get_if<double>(&value)) return *d;
    if (const auto *b = std::get_if<bool>(&value)) return *b;
    return zigzag::vortex::Absent{};
  }

  std::unordered_map<std::string, zigzag::vortex::abi::CallableHandle>
      callables;
  std::unordered_map<std::string, zigzag::vortex::abi::InstanceHandle>
      instances;
};

} // namespace test_support

#endif // GLEDITOR_TESTS_SUPPORT_VORTEX_ABI_FIXTURE_HPP
