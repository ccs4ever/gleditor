/**
 * @file module_conformance_test.cpp
 * @brief The cases of the module ABI's conformance matrix that no card's own
 *        suite carried (vortex-module-abi.md §16.1, §16.2, and the matrix of
 *        §16.4): base-resident modules and the write scan over a base,
 *        handles that cannot be forged, values across contexts over one base,
 *        LIFO entries, retention and budgets over many calls, and a registered
 *        VAgent module cycled through instantiate and unload.
 */
#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <memory>
#include <optional>
#include <stop_token>
#include <string>
#include <type_traits>
#include <variant>
#include <vector>

#include "../support/vortex_abi_fixture.hpp"
#include "common/xanadu/vagent/decls.hpp"
#include "common/xanadu/vagent/frontend.hpp"
#include "common/xanadu/vagent/lineage.hpp"
#include "common/xanadu/vagent/module.hpp"
#include "common/xanadu/vicon/compiler.hpp"
#include "common/xanadu/vortex/module_runtime.hpp"
#include "module_package_support.hpp"
#include "vortex_frame_test_access.hpp"

namespace module_test {
namespace {

using test_support::AbiFixture;

// -- shared shapes -----------------------------------------------------------

void namedByNothing(CellRef, gleditor::cpp26::function_ref<void(CellRef)>) {}
bool anyMayMove(CellRef) { return true; }

[[nodiscard]] std::optional<FaultKind> failedKind(const Invocation &done) {
  if (const auto *failed = std::get_if<Failed>(&done.outcome))
    return failed->fault.kind;
  return std::nullopt;
}

[[nodiscard]] const Fault *failureOf(const Invocation &done) {
  const auto *failed = std::get_if<Failed>(&done.outcome);
  return failed == nullptr ? nullptr : &failed->fault;
}

[[nodiscard]] Invocation invokeIn(Context &context, CallScope &scope,
                                  const CallableHandle callee,
                                  const std::vector<Value> &args = {},
                                  const BudgetLimit &budget      = {}) {
  return context.invoke(scope, CallRequest{.callee       = callee,
                                           .positional   = args,
                                           .named        = {},
                                           .budget       = budget,
                                           .cancellation = {}});
}

/// A Data module of one text cell, `lib:data/table`, built in @p engine.
template <class E> BuiltModule dataModule(E &engine, const std::string &path) {
  auto builder = ModuleBuilder::create(engine.core, path, "1");
  EXPECT_TRUE(builder) << builder.error().message;
  const CellRef text = engine.arena.makeCell(std::string_view{"constant"});
  const auto def     = builder->addDefinition(text);
  EXPECT_TRUE(def);
  EXPECT_TRUE(builder->addExport(
      {.key = "table", .kind = SymbolKind::Data, .definition = *def}));
  auto built = builder->build();
  EXPECT_TRUE(built) << built.error().message;
  return *built;
}

/// A store that holds the modules @p build promotes into it, and a base over
/// its current state.
struct BaseStore {
  Engine engine;
  xanadu::Store store;
  std::vector<BuiltModule> built;
  Manifold manifold;
  ContextBase base;

  template <class Build> explicit BaseStore(Build &&build) {
    for (const BuiltModule &module : build(engine)) {
      built.push_back(module);
      authorStore(engine, module.module, store);
    }
    manifold = store.rebuildManifold(store.primaryCurrentVersion());
    base = ContextBase{.manifold = &manifold, .reader = &store, .setup = {}};
  }
};

/// A call of `std:zigzag/insert` that links a fresh cell after @p target:
/// a write to @p target.
[[nodiscard]] Invocation insertAfter(AbiFixture &f, CallScope &scope,
                                     const CellHandle target) {
  const auto insert = f.callable("std:zigzag", "insert");
  EXPECT_TRUE(insert) << insert.error().message;
  const auto dim = adopt(*f.context, f.core.dims().step);
  EXPECT_TRUE(dim);
  return invokeIn(*f.context, scope, *insert,
                  {Value{Reference{target}}, Value{Reference{*dim}},
                   Value{std::int64_t{1}}, Value{TextRef{"x"}}});
}

[[nodiscard]] CellRef baseEntry(AbiFixture &f, const std::string &path,
                                const std::string &key) {
  const auto set = f.context->moduleSet();
  EXPECT_TRUE(set);
  const auto symbol = f.context->resolve(*set, path, ExportKey{key});
  EXPECT_TRUE(symbol) << symbol.error().message;
  const auto entry = symbolEntry(*f.context, *symbol);
  EXPECT_TRUE(entry) << entry.error().message;
  return *entry;
}

// -- Write scan (§16.1): base-resident generations ---------------------------

// A base-resident module that no context instantiated: a call that writes
// one of its cells fails as PublishedWrite naming it, and is rolled back.
TEST(ModuleConformanceTest,
     AWriteToAnUninstantiatedBaseModuleIsPublishedWrite) {
  BaseStore stored{
      [](Engine &e) { return std::vector{dataModule(e, "lib:data")}; }};
  AbiFixture f({}, &stored.base);
  const CellRef entry = baseEntry(f, "lib:data", "table");
  ASSERT_FALSE(isEphemeral(entry)) << "the export is the base's cell";
  const auto target = adopt(*f.context, entry);
  ASSERT_TRUE(target);
  auto scope = f.context->beginScope({});
  ASSERT_TRUE(scope);
  const auto cells  = f.arena.cellCount();
  const auto wrote  = insertAfter(f, *scope, *target);
  const auto *fault = failureOf(wrote);
  ASSERT_NE(fault, nullptr) << "a write to a base module's cell succeeded";
  EXPECT_EQ(fault->kind, FaultKind::PublishedWrite) << fault->message;
  ASSERT_TRUE(fault->blame);
  EXPECT_EQ(fault->blame->module, stored.built.front().id);
  const auto *detail = std::get_if<WriteDetail>(&fault->detail);
  ASSERT_NE(detail, nullptr);
  EXPECT_EQ(detail->actual, std::optional<std::uint32_t>{0});
  EXPECT_EQ(f.arena.cellCount(), cells);
  EXPECT_FALSE(f.arena.holdsOwn(entry)) << "the shadow was rolled back";
  // The id still recomputes from the base.
  const auto located = locateModule(stored.manifold, stored.store,
                                    {.store       = "base",
                                     .publication = "local",
                                     .module      = stored.built.front().id});
  EXPECT_TRUE(located) << located.error().message;
}

// The same write after the module was instantiated, and a write to a cell
// of the module's header: a dependency record.
TEST(ModuleConformanceTest, AWriteToAnInstantiatedBaseModuleOrItsRecordsFails) {
  BaseStore stored{[](Engine &e) {
    auto leaf = dataModule(e, "lib:leaf");
    // lib:user depends on lib:leaf, so its manifest carries a dependency
    // record.
    auto builder = ModuleBuilder::create(e.core, "lib:user", "1");
    EXPECT_TRUE(builder);
    EXPECT_TRUE(builder->addDependency(leaf.id, {}));
    const CellRef text = e.arena.makeCell(std::string_view{"user"});
    const auto def     = builder->addDefinition(text);
    EXPECT_TRUE(builder->addExport(
        {.key = "table", .kind = SymbolKind::Data, .definition = *def}));
    auto user = builder->build();
    EXPECT_TRUE(user) << user.error().message;
    return std::vector{leaf, *user};
  }};
  AbiFixture f({}, &stored.base);
  const auto set = f.context->moduleSet();
  ASSERT_TRUE(set);
  const auto user = stored.built.back().id;
  ASSERT_TRUE(f.context->instantiate(*set, user, {}));
  const CellRef entry = baseEntry(f, "lib:user", "table");
  const auto target   = adopt(*f.context, entry);
  ASSERT_TRUE(target);
  {
    auto scope = f.context->beginScope({});
    ASSERT_TRUE(scope);
    EXPECT_EQ(failedKind(insertAfter(f, *scope, *target)),
              FaultKind::PublishedWrite);
  }
  // A dependency record: a header cell of the base module that is not one
  // of its definitions.
  const auto dims    = storeDimensionList(stored.manifold);
  const auto modules = storeModuleRank(stored.manifold, stored.store);
  ASSERT_EQ(modules.size(), 2U);
  const auto closure = walkModuleClosure(stored.manifold, stored.store,
                                         {.module     = modules.back(),
                                          .home       = stored.manifold.home(),
                                          .dimensions = dims});
  ASSERT_TRUE(closure) << closure.error().message;
  std::optional<CellRef> record;
  const std::vector<CellRef> digest(closure->digestSet);
  for (const CellRef cell : closure->copySet)
    if (cell != modules.back() && cell != entry &&
        std::ranges::find(digest, cell) == digest.end()) {
      record = cell;
      break;
    }
  ASSERT_TRUE(record) << "the module has header cells outside S";
  const auto header = adopt(*f.context, *record);
  ASSERT_TRUE(header);
  auto scope = f.context->beginScope({});
  ASSERT_TRUE(scope);
  const auto wrote = insertAfter(f, *scope, *header);
  ASSERT_NE(failureOf(wrote), nullptr);
  EXPECT_EQ(failureOf(wrote)->kind, FaultKind::PublishedWrite);
  EXPECT_EQ(failureOf(wrote)->blame->module, user);
}

// The context publishes its installer modules after the base's, so the
// base's tail module cell already has a shadow in the arena: a write to it
// still fails, because the range holds the base ref.
TEST(ModuleConformanceTest, AWriteToTheShadowedTailModuleCellFails) {
  BaseStore stored{
      [](Engine &e) { return std::vector{dataModule(e, "lib:data")}; }};
  AbiFixture f({}, &stored.base);
  const auto modules = storeModuleRank(stored.manifold, stored.store);
  ASSERT_EQ(modules.size(), 1U);
  const CellRef tail = modules.back();
  ASSERT_TRUE(f.arena.holdsOwn(tail)) << "the next module links after it";
  const auto target = adopt(*f.context, tail);
  ASSERT_TRUE(target);
  auto scope = f.context->beginScope({});
  ASSERT_TRUE(scope);
  const auto wrote = insertAfter(f, *scope, *target);
  ASSERT_NE(failureOf(wrote), nullptr);
  EXPECT_EQ(failureOf(wrote)->kind, FaultKind::PublishedWrite);
  EXPECT_EQ(failureOf(wrote)->blame->module, stored.built.front().id);
}

// Two contexts of one runtime over one base: each refuses the write, from
// the one set of ranges the runtime built for that base.
TEST(ModuleConformanceTest, TwoContextsOverOneBaseEachRefuseTheWrite) {
  BaseStore stored{
      [](Engine &e) { return std::vector{dataModule(e, "lib:data")}; }};
  AbiFixture f({}, &stored.base);
  auto second = f.runtime->createContext({.base = &stored.base});
  ASSERT_TRUE(second) << second.error().message;
  for (Context *context : {f.context.get(), second->get()}) {
    const auto set = context->moduleSet();
    ASSERT_TRUE(set);
    const auto symbol =
        context->resolve(*set, std::string{"lib:data"}, ExportKey{"table"});
    ASSERT_TRUE(symbol);
    const auto entry  = symbolEntry(*context, *symbol);
    const auto target = adopt(*context, *entry);
    ASSERT_TRUE(target);
    const auto zid  = context->lookup(*set, std::string{"std:zigzag"});
    const auto inst = context->instantiate(*set, *zid, {});
    ASSERT_TRUE(inst);
    const auto insertSymbol =
        context->resolve(*set, std::string{"std:zigzag"}, ExportKey{"insert"});
    const auto insert = context->bind(*insertSymbol, *inst);
    ASSERT_TRUE(insert);
    auto &worker   = workerOf(*context);
    const auto dim = adopt(*context, worker.core.dims().step);
    auto scope     = context->beginScope({});
    ASSERT_TRUE(scope);
    const auto wrote =
        invokeIn(*context, *scope, *insert,
                 {Value{Reference{*target}}, Value{Reference{*dim}},
                  Value{std::int64_t{1}}, Value{TextRef{"x"}}});
    EXPECT_EQ(failedKind(wrote), FaultKind::PublishedWrite);
  }
}

// -- base-resident variables (OAF-17's deferred row) -------------------------

/// A Data module over a term with @p count Vlog variables.
BuiltModule variableModule(Engine &e, const std::string &path,
                           const std::size_t count) {
  auto builder = ModuleBuilder::create(e.core, path, "1");
  EXPECT_TRUE(builder);
  std::vector<CellRef> args;
  for (std::size_t i = 0; i < count; ++i)
    args.push_back(e.core.vlog().makeVar());
  const CellRef term = e.core.vlog().makeTerm("pattern", args);
  const auto def     = builder->addDefinition(term);
  EXPECT_TRUE(builder->addExport(
      {.key = "x", .kind = SymbolKind::Data, .definition = *def}));
  auto built = builder->build();
  EXPECT_TRUE(built) << built.error().message;
  return *built;
}

// Modules whose cells include Vlog variables, promoted into one store: every
// variable is on the store's d.vars rank once, the rank has no cycle, and it
// ends on a cell of the store's own, so a context over the store links its
// first new variable after that cell and writes no module (OAF-14's export,
// finished for variables as OAF-17 did for importCells).
TEST(ModuleConformanceTest, ABaseModulesVariablesAreOnTheRankAndNotItsTail) {
  BaseStore stored{[](Engine &e) {
    return std::vector{variableModule(e, "lib:two", 2),
                       variableModule(e, "lib:one", 1)};
  }};
  const auto vars = stored.manifold.dimensionNamed("d.vars", stored.store);
  ASSERT_TRUE(vars);
  std::vector<CellRef> variables;
  for (const CellRef module : storeModuleRank(stored.manifold, stored.store)) {
    const auto closure =
        walkModuleClosure(stored.manifold, stored.store,
                          {.module     = module,
                           .home       = stored.manifold.home(),
                           .dimensions = storeDimensionList(stored.manifold)});
    ASSERT_TRUE(closure) << closure.error().message;
    for (const CellRef cell : closure->digestSet)
      if (stored.manifold.linked(cell, *vars, DimVector::NEG))
        variables.push_back(cell);
  }
  ASSERT_EQ(variables.size(), 3U);
  std::vector<CellRef> rank;
  for (auto at = stored.manifold.linked(*vars, *vars, DimVector::POS);
       at && rank.size() <= 64;
       at = stored.manifold.linked(*at, *vars, DimVector::POS))
    rank.push_back(*at);
  ASSERT_LT(rank.size(), 64U) << "the d.vars rank has a cycle";
  for (const CellRef variable : variables)
    EXPECT_EQ(std::ranges::count(rank, variable), 1) << variable;
  ASSERT_FALSE(rank.empty());
  EXPECT_EQ(std::ranges::count(variables, rank.back()), 0)
      << "the store's d.vars rank ends on a module's variable";

  // A context over the store mints a variable inside a call: the call
  // writes no module, and no module variable gains a shadow.
  AbiFixture f({}, &stored.base);
  const auto var = f.callable("std:logic", "var");
  ASSERT_TRUE(var) << var.error().message;
  auto scope = f.context->beginScope({});
  ASSERT_TRUE(scope);
  const auto done = invokeIn(*f.context, *scope, *var);
  EXPECT_TRUE(std::holds_alternative<Returned>(done.outcome))
      << (failureOf(done) ? failureOf(done)->message : "");
  for (const CellRef variable : variables)
    EXPECT_FALSE(f.arena.holdsOwn(variable)) << variable;
}

// -- a kit of small modules -------------------------------------------------

/// An AbiFixture with the module shapes the rows below call: frames, wing
/// routines, a Vicon-shaped generator (a Choice whose alternatives produce
/// and suspend at the yield Halt), and the helpers that finish, publish,
/// instantiate and call them.
struct Kit : AbiFixture {
  using AbiFixture::AbiFixture;

  CellRef op(const OpcodeKind kind, const std::vector<CellRef> &inputs,
             const std::vector<CellRef> &outputs = {}) {
    const CellRef made = vm.mintOpcode(kind, "#KIT");
    for (const CellRef input : inputs) core.bindInput(made, input);
    for (const CellRef output : outputs) core.bindOutput(made, output);
    ops.push_back(made);
    return made;
  }
  void spin(const CellRef from, const CellRef to) {
    EXPECT_TRUE(arena.link(from, core.dims().spin, DimVector::POS, to));
  }
  CellRef constant(const std::int64_t n) { return arena.makeScalarCell(n); }

  /// `Add a a -> r; ReturnFrame`: twice its Cell argument.
  CellRef doubler() {
    const CellRef a        = arena.makeCell();
    const CellRef r        = arena.makeCell();
    const auto reserved    = vm.reserveFrameDescriptor();
    const CellRef add      = op(OpcodeKind::Add, {a, a}, {r});
    const CellRef returned = op(OpcodeKind::ReturnFrame, {*reserved});
    spin(add, returned);
    const auto done = vm.finalizeFrameDescriptor(
        *reserved, {.entry         = add,
                    .locals        = {a, r},
                    .argumentPorts = {{a, FramePortKind::Cell}},
                    .resultPorts   = {{r, FramePortKind::Cell}}});
    EXPECT_TRUE(done) << done.error().message;
    return *reserved;
  }

  /// `Deref in -> out; Halt`: a wing routine whose input wing takes a
  /// Reference actual, so the image holds a reference to a call's cell. The
  /// VM's Deref answers the cell's number as an Int64 (an open finding of
  /// §16.4), which the tests compare with the actual's cell.
  CellRef dereference() {
    const CellRef in    = arena.makeCell();
    const CellRef out   = arena.makeCell();
    const CellRef deref = op(OpcodeKind::Deref, {in}, {out});
    spin(deref, op(OpcodeKind::Halt, {}));
    return deref;
  }

  /// `Add counter step -> counter; Halt`: each call adds @p step.
  CellRef accumulator(const CellRef counter, const std::int64_t step) {
    const CellRef add =
        op(OpcodeKind::Add, {counter, constant(step)}, {counter});
    spin(add, op(OpcodeKind::Halt, {}));
    return add;
  }

  struct Generator {
    CellRef entry, halt, out, counter;
  };
  /// Two produces of "first" and "second" behind a Choice; the first adds one
  /// to `counter` before it produces, so a commit keeps that write and an
  /// abandon undoes it.
  Generator generator() {
    Generator g;
    g.out              = arena.makeCell();
    g.counter          = constant(0);
    g.halt             = op(OpcodeKind::Halt, {});
    const auto produce = [&](const std::string_view text) {
      const CellRef value = core.makeReference(arena.makeCell(text)).value();
      const CellRef prod =
          op(OpcodeKind::Value, {g.out, constant(0), constant(-1), value});
      const CellRef suspend = op(OpcodeKind::Jump, {g.halt});
      spin(prod, suspend);
      return prod;
    };
    const CellRef first  = produce("first");
    const CellRef second = produce("second");
    const CellRef count =
        op(OpcodeKind::Add, {g.counter, constant(1)}, {g.counter});
    spin(count, first);
    g.entry = op(OpcodeKind::Choice, {second});
    spin(g.entry, count);
    return g;
  }

  struct Built {
    ModuleSetHandle set;
    InstanceHandle instance;
    ModuleId id;
  };
  using Fill = std::function<void(ModuleBuilder &)>;

  ModuleBuilder builder(const std::string &path, const Fill &add) {
    auto b = ModuleBuilder::create(core, path, "1");
    EXPECT_TRUE(b) << b.error().message;
    add(*b);
    for (const CellRef made : ops) EXPECT_TRUE(b->addOp(made));
    ops.clear();
    return std::move(*b);
  }

  /// Finishes, publishes on the current set and instantiates the module.
  Built module(const std::string &path, const Fill &add) {
    auto b    = builder(path, add);
    auto made = b.finish(*context, {});
    EXPECT_TRUE(made) << made.error().message;
    const auto info = context->inspect(*made);
    const auto set  = context->moduleSet();
    auto done       = context->publish(*set, std::array{*made}, {});
    EXPECT_TRUE(done) << done.error().message;
    std::ignore = context->release(*set);
    std::ignore = context->release(*made);
    auto inst   = context->instantiate(done->set, *info->id, {});
    EXPECT_TRUE(inst) << inst.error().message;
    return {done->set, *inst, *info->id};
  }

  static Fill routine(const std::string &name, const SymbolKind kind,
                      const CellRef entry, const bool frameSignature = false,
                      std::optional<RoutineDescriptor> descriptor = {}) {
    return [=](ModuleBuilder &b) {
      const auto def = b.addDefinition(entry);
      EXPECT_TRUE(def);
      EXPECT_TRUE(b.addExport({.key            = name,
                               .kind           = kind,
                               .definition     = *def,
                               .routine        = descriptor,
                               .frameSignature = frameSignature}));
    };
  }
  static Fill wing(const std::string &name, const CellRef entry) {
    return routine(
        name, SymbolKind::Routine, entry, false,
        RoutineDescriptor{.convention = CallConvention::WingRoutine});
  }
  Fill generatorExports(const Generator &g) {
    return [=, this](ModuleBuilder &b) {
      const auto entry = b.addDefinition(g.entry);
      const auto halt  = b.addDefinition(g.halt);
      const auto out   = b.addDefinition(g.out);
      EXPECT_TRUE(b.addExport(
          {.key        = "each",
           .kind       = SymbolKind::Generator,
           .definition = *entry,
           .routine    = RoutineDescriptor{
                  .convention = CallConvention::WingRoutine,
                  .yield      = YieldPoint{.haltOp = *halt, .outCell = *out}}}));
      const auto peek = b.addDefinition(accumulator(g.counter, 0));
      EXPECT_TRUE(b.addExport(
          {.key        = "peek",
           .kind       = SymbolKind::Routine,
           .definition = *peek,
           .routine =
               RoutineDescriptor{.convention = CallConvention::WingRoutine}}));
    };
  }

  CallableHandle bound(const Built &m, const std::string &path,
                       const ExportKey &key) {
    auto symbol = context->resolve(m.set, path, key);
    EXPECT_TRUE(symbol) << symbol.error().message;
    auto callee = context->bind(*symbol, m.instance);
    EXPECT_TRUE(callee) << callee.error().message;
    return *callee;
  }

  std::optional<std::int64_t> intOf(const OwnedValue &value) {
    const Value &v = value.view();
    if (const auto *i = std::get_if<std::int64_t>(&v)) return *i;
    const auto *ref = std::get_if<Reference>(&v);
    if (ref == nullptr) return std::nullopt;
    auto read = context->read(ref->target);
    if (!read) return std::nullopt;
    if (const auto *i = std::get_if<std::int64_t>(&read->view())) return *i;
    return std::nullopt;
  }
  std::optional<std::int64_t> returnedInt(const Invocation &done) {
    const auto *returned = std::get_if<Returned>(&done.outcome);
    if (returned == nullptr || returned->values.empty()) return std::nullopt;
    return intOf(returned->values[0]);
  }
  std::string itemText(const StreamPull &pulled) {
    const auto *item = std::get_if<Item>(&pulled.outcome);
    if (item == nullptr || item->values.empty()) return "<none>";
    const auto *ref = std::get_if<Reference>(&item->values[0].view());
    if (ref == nullptr) return "<not a reference>";
    const auto cell = cellOf(*context, ref->target);
    return cell ? arena.textOf(*cell) : "<stale>";
  }

  /// A closure template over `StreamAppend capture argument -> result`.
  CellRef appendClosure() {
    const CellRef c      = arena.makeCell();
    const CellRef a      = arena.makeCell();
    const CellRef r      = arena.makeCell();
    const auto reserved  = vm.reserveFrameDescriptor();
    const CellRef append = op(OpcodeKind::StreamAppend, {c, a}, {r});
    spin(append, op(OpcodeKind::ReturnFrame, {*reserved}));
    EXPECT_TRUE(vm.finalizeFrameDescriptor(
        *reserved, {.entry         = append,
                    .locals        = {c, a, r},
                    .argumentPorts = {{c, FramePortKind::Stream},
                                      {a, FramePortKind::Stream}},
                    .resultPorts   = {{r, FramePortKind::Stream}}}));
    const auto closure = vm.makeClosureDescriptor(
        {.frameDescriptor     = *reserved,
         .captureStreamCount  = 1,
         .minFormalCount      = 1,
         .maxFormalCount      = 1,
         .frameInputs         = {{ClosureInputSource::Capture, 0},
                                 {ClosureInputSource::Applied, 0}},
         .variadicFormalIndex = {},
         .formalNames         = std::vector<std::optional<std::string>>{"x"}});
    EXPECT_TRUE(closure) << closure.error().message;
    return *closure;
  }

  std::vector<CellRef> ops;
};

// -- Handles (§16.1) ---------------------------------------------------------

// A handle is opaque: a consumer cannot build one, and bits that no context
// issued are refused, never read.
TEST(ModuleConformanceTest, AFabricatedHandleIsRefused) {
  static_assert(!std::is_default_constructible_v<CellHandle>);
  static_assert(!std::is_constructible_v<CellHandle, std::uint64_t>);
  AbiFixture f;
  const auto made = f.context->makeScalar(Value{std::int64_t{1}});
  ASSERT_TRUE(made);
  const auto bits = std::bit_cast<std::uint64_t>(*made);
  const std::array<std::uint64_t, 4> forgeries{std::uint64_t{0},
                                               ~std::uint64_t{0}, bits + 1,
                                               bits ^ (std::uint64_t{1} << 63)};
  for (const std::uint64_t forged : forgeries) {
    const auto read = f.context->read(std::bit_cast<CellHandle>(forged));
    ASSERT_FALSE(read) << std::hex << forged;
    EXPECT_TRUE(read.error().kind == FaultKind::InvalidHandle ||
                read.error().kind == FaultKind::Stale)
        << read.error().message;
  }
  EXPECT_EQ(std::get<std::int64_t>(f.context->read(*made)->view()), 1);
}

// bind refuses an instance that was not made from the symbol's module.
TEST(ModuleConformanceTest, BindWithAnInstanceOfAnotherModuleIsInvalidHandle) {
  AbiFixture f;
  const auto set = f.context->moduleSet();
  ASSERT_TRUE(set);
  const auto abs =
      f.context->resolve(*set, std::string{"std:math"}, ExportKey{"abs"});
  ASSERT_TRUE(abs);
  const auto array = f.context->lookup(*set, std::string{"sys:array"});
  ASSERT_TRUE(array);
  const auto other = f.context->instantiate(*set, *array, {});
  ASSERT_TRUE(other);
  const auto bound = f.context->bind(*abs, *other);
  ASSERT_FALSE(bound);
  EXPECT_EQ(bound.error().kind, FaultKind::InvalidHandle);
}

// 10,000 cycles of finish, publish (replacing the path), instantiate,
// unload and release run in a handle table of 64 slots: no cycle leaks one.
TEST(ModuleConformanceTest,
     TenThousandPublishInstantiateUnloadCyclesLeakNoHandle) {
  RuntimeLimits limits;
  limits.abiMaxHandles = 64;
  Kit f{limits};
  auto set = f.context->moduleSet();
  ASSERT_TRUE(set);
  for (int cycle = 0; cycle < 10'000; ++cycle) {
    const CellRef counter = f.constant(cycle);
    auto b = f.builder("lib:churn", Kit::wing("f", f.accumulator(counter, 1)));
    auto made = b.finish(*f.context, {});
    ASSERT_TRUE(made) << cycle << ": " << made.error().message;
    const auto info = f.context->inspect(*made);
    ASSERT_TRUE(info);
    auto done = f.context->publish(*set, std::array{*made},
                                   {.replaceExistingPath = true});
    ASSERT_TRUE(done) << cycle << ": " << done.error().message;
    set = done->set;
    ASSERT_TRUE(f.context->release(*made));
    const auto inst = f.context->instantiate(*set, *info->id, {});
    ASSERT_TRUE(inst) << cycle << ": " << inst.error().message;
    ASSERT_TRUE(f.context->unload(*inst));
  }
  EXPECT_EQ(f.context->retention().declines, 0U);
}

// A stream item's reference ends at close as well as at the next pull.
TEST(ModuleConformanceTest, AStreamItemIsStaleAfterClose) {
  Kit f;
  const auto g    = f.generator();
  const auto m    = f.module("lib:gen", f.generatorExports(g));
  const auto each = f.bound(m, "lib:gen", ExportKey{"each"});
  auto scope      = f.context->beginScope({});
  ASSERT_TRUE(scope);
  const auto open   = invokeIn(*f.context, *scope, each);
  const auto stream = std::get<Yielded>(open.outcome).stream;
  const auto one    = f.context->pull(stream, {});
  ASSERT_EQ(f.itemText(one), "first");
  const auto ref =
      std::get<Reference>(std::get<Item>(one.outcome).values[0].view()).target;
  ASSERT_TRUE(f.context->close(stream, CloseMode::Commit));
  const auto stale = cellOf(*f.context, ref);
  ASSERT_FALSE(stale);
  EXPECT_EQ(stale.error().kind, FaultKind::Stale);
}

// -- Values (§16.1) ----------------------------------------------------------

// A number's bits and the text that spells it are different values.
TEST(ModuleConformanceTest, TypedBitsAreNotText) {
  AbiFixture f;
  const auto readBack = [&](const Value &value) {
    const auto made = f.context->makeScalar(value);
    EXPECT_TRUE(made);
    auto read = f.context->read(*made);
    EXPECT_TRUE(read);
    return std::move(*read);
  };
  const auto five = readBack(Value{std::int64_t{5}});
  EXPECT_EQ(classOf(five.view()), ValueClass::Int64);
  const auto text = readBack(Value{TextRef{"5"}});
  ASSERT_EQ(classOf(text.view()), ValueClass::Text);
  EXPECT_EQ(std::get<TextRef>(text.view()).utf8, "5");
  const auto real = readBack(Value{5.0});
  EXPECT_EQ(classOf(real.view()), ValueClass::Double);
}

// A reference to a base cell crosses to another context over the same base,
// until one of the two arenas holds its own copy of the cell.
TEST(ModuleConformanceTest, CopyForOfAShadowedBaseCellRefuses) {
  BaseStore stored{
      [](Engine &e) { return std::vector{dataModule(e, "lib:data")}; }};
  AbiFixture a({}, &stored.base);
  AbiFixture b({}, &stored.base);
  const CellRef cell = baseEntry(a, "lib:data", "table");
  const auto inA     = adopt(*a.context, cell);
  ASSERT_TRUE(inA);
  const auto value = a.context->copyValue(Value{Reference{*inA}});
  ASSERT_TRUE(value);
  const auto crossed = value->copyFor(*b.context);
  ASSERT_TRUE(crossed) << crossed.error().message;

  // b shadows the cell: a copy into b refuses.
  ASSERT_TRUE(b.arena.link(cell, b.core.dims().step, DimVector::POS,
                           b.arena.makeCell()));
  ASSERT_TRUE(b.arena.holdsOwn(cell));
  const auto intoShadow = value->copyFor(*b.context);
  ASSERT_FALSE(intoShadow);
  EXPECT_EQ(intoShadow.error().kind, FaultKind::NonPortable);
  // a shadows it too: a copy out of a refuses.
  AbiFixture c({}, &stored.base);
  ASSERT_TRUE(a.arena.link(cell, a.core.dims().step, DimVector::POS,
                           a.arena.makeCell()));
  const auto fromShadow = value->copyFor(*c.context);
  ASSERT_FALSE(fromShadow);
  EXPECT_EQ(fromShadow.error().kind, FaultKind::NonPortable);
}

// -- Scopes and streams (§16.1) ----------------------------------------------

// Closing a stream that is not innermost is refused and leaves both open.
TEST(ModuleConformanceTest, AnOutOfOrderCloseIsNotInnermost) {
  Kit f;
  const auto g      = f.generator();
  const auto m      = f.module("lib:gen", f.generatorExports(g));
  const auto second = f.context->instantiate(m.set, m.id, {});
  ASSERT_TRUE(second);
  const auto each  = f.bound(m, "lib:gen", ExportKey{"each"});
  auto symbol      = f.context->resolve(m.set, "lib:gen", ExportKey{"each"});
  const auto each2 = f.context->bind(*symbol, *second);
  ASSERT_TRUE(each2);
  auto outer   = f.context->beginScope({});
  const auto a = std::get<Yielded>(invokeIn(*f.context, *outer, each).outcome);
  auto inner   = f.context->beginScope({});
  const auto b =
      std::get<Yielded>(invokeIn(*f.context, *inner, *each2).outcome);
  const auto refused = f.context->close(a.stream, CloseMode::Abandon);
  ASSERT_FALSE(refused);
  EXPECT_EQ(refused.error().kind, FaultKind::NotInnermost);
  EXPECT_EQ(f.itemText(f.context->pull(b.stream, {})), "first");
  ASSERT_TRUE(f.context->close(b.stream, CloseMode::Abandon));
  ASSERT_TRUE(inner->end(ScopeEnd::Rollback));
  EXPECT_EQ(f.itemText(f.context->pull(a.stream, {})), "first");
  EXPECT_TRUE(f.context->close(a.stream, CloseMode::Abandon));
}

// The arena's compact() and reclaim() refuse while a stream holds its mark,
// and reclaim runs again once the stream and its scope have ended.
TEST(ModuleConformanceTest, CompactAndReclaimRefuseWhileAStreamIsOpen) {
  Kit f;
  const auto g    = f.generator();
  const auto m    = f.module("lib:gen", f.generatorExports(g));
  const auto each = f.bound(m, "lib:gen", ExportKey{"each"});
  {
    auto scope = f.context->beginScope({});
    const auto stream =
        std::get<Yielded>(invokeIn(*f.context, *scope, each).outcome).stream;
    ASSERT_EQ(f.itemText(f.context->pull(stream, {})), "first");
    const auto compacted = f.arena.compact();
    EXPECT_FALSE(compacted) << "compact under an open stream";
    const auto pinned = static_cast<std::uint32_t>(f.arena.cellCount());
    const auto reclaimed =
        f.arena.reclaim(pinned, {}, namedByNothing, anyMayMove);
    ASSERT_FALSE(reclaimed);
    EXPECT_EQ(reclaimed.error().reason, ReclaimRefusal::MarksOutstanding);
    ASSERT_TRUE(f.context->close(stream, CloseMode::Abandon));
    ASSERT_TRUE(scope->end(ScopeEnd::Rollback));
  }
  const auto pinned = static_cast<std::uint32_t>(f.arena.cellCount());
  EXPECT_TRUE(f.arena.reclaim(pinned, {}, namedByNothing, anyMayMove))
      << "nothing moves above the pin";
}

// An early return with a stream open: the scope's destructor closes the
// stream and unwinds, and the context takes the next call.
TEST(ModuleConformanceTest,
     AnEarlyReturnWithAStreamOpenLeavesTheContextUsable) {
  Kit f;
  const auto g         = f.generator();
  const auto m         = f.module("lib:gen", f.generatorExports(g));
  const auto each      = f.bound(m, "lib:gen", ExportKey{"each"});
  const auto peek      = f.bound(m, "lib:gen", ExportKey{"peek"});
  const auto firstOnly = [&]() -> std::string {
    auto scope = f.context->beginScope({});
    const auto stream =
        std::get<Yielded>(invokeIn(*f.context, *scope, each).outcome).stream;
    return f.itemText(f.context->pull(stream, {}));
  };
  EXPECT_EQ(firstOnly(), "first");
  EXPECT_EQ(f.vm.choiceDepth(), 0U);
  auto scope = f.context->beginScope({});
  ASSERT_TRUE(scope);
  EXPECT_EQ(f.returnedInt(invokeIn(*f.context, *scope, peek)), 0)
      << "the abandoned stream's write was undone";
  EXPECT_EQ(firstOnly(), "first");
}

// Each entry point that targets a scope or a stream is NotInnermost while an
// entry sits above its target; releasing a handle of another kind is not.
TEST(ModuleConformanceTest, EveryScopedEntryIsNotInnermostUnderAnotherEntry) {
  Kit f;
  const auto g        = f.generator();
  const CellRef table = f.arena.makeCell(std::string_view{"table"});
  const auto m        = f.module("lib:gen", [&](ModuleBuilder &b) {
    f.generatorExports(g)(b);
    const auto def = b.addDefinition(table);
    EXPECT_TRUE(b.addExport(
        {.key = "table", .kind = SymbolKind::Data, .definition = *def}));
  });
  const auto each     = f.bound(m, "lib:gen", ExportKey{"each"});
  const auto data = f.context->resolve(m.set, "lib:gen", ExportKey{"table"});
  ASSERT_TRUE(data);
  const auto lambda =
      f.module("lib:lambda", Kit::routine("plus", SymbolKind::ClosureTemplate,
                                          f.appendClosure(), true));
  const auto plus =
      f.context->resolve(lambda.set, "lib:lambda", ExportKey{"plus"});
  ASSERT_TRUE(plus);
  auto outer = f.context->beginScope({});
  const auto stream =
      std::get<Yielded>(invokeIn(*f.context, *outer, each).outcome).stream;
  auto inner = f.context->beginScope({});
  ASSERT_TRUE(inner);
  const auto read = f.context->readExport(*outer, *data, m.instance);
  ASSERT_FALSE(read);
  EXPECT_EQ(read.error().kind, FaultKind::NotInnermost);
  const std::array<Value, 1> captures{std::int64_t{1}};
  const auto made =
      f.context->createCallable(*outer, *plus, lambda.instance, captures);
  ASSERT_FALSE(made);
  EXPECT_EQ(made.error().kind, FaultKind::NotInnermost);
  const auto released = f.context->release(stream);
  ASSERT_FALSE(released);
  EXPECT_EQ(released.error().kind, FaultKind::NotInnermost);
  const auto scalar = f.context->makeScalar(*outer, Value{std::int64_t{1}});
  ASSERT_FALSE(scalar);
  EXPECT_EQ(scalar.error().kind, FaultKind::NotInnermost);
  // A symbol handle is no LIFO entry: releasing it works under any entry.
  EXPECT_TRUE(f.context->release(*data));
  ASSERT_TRUE(inner->end(ScopeEnd::Rollback));
  EXPECT_TRUE(f.context->release(stream)) << "innermost again";
}

// close(Commit) keeps what the stream wrote up to its last item, and
// close(Abandon) undoes it; after either, the stream produces nothing more.
TEST(ModuleConformanceTest, CloseCommitKeepsTheGeneratorsFirstWrite) {
  for (const auto mode : {CloseMode::Commit, CloseMode::Abandon}) {
    Kit f;
    const auto g    = f.generator();
    const auto m    = f.module("lib:gen", f.generatorExports(g));
    const auto each = f.bound(m, "lib:gen", ExportKey{"each"});
    const auto peek = f.bound(m, "lib:gen", ExportKey{"peek"});
    auto scope      = f.context->beginScope({});
    const auto stream =
        std::get<Yielded>(invokeIn(*f.context, *scope, each).outcome).stream;
    ASSERT_EQ(f.itemText(f.context->pull(stream, {})), "first");
    ASSERT_TRUE(f.context->close(stream, mode));
    const auto after = f.context->pull(stream, {});
    ASSERT_TRUE(std::holds_alternative<Failed>(after.outcome));
    EXPECT_EQ(std::get<Failed>(after.outcome).fault.kind,
              FaultKind::InvalidHandle);
    EXPECT_EQ(f.returnedInt(invokeIn(*f.context, *scope, peek)),
              mode == CloseMode::Commit ? 1 : 0);
  }
}

// After Failed and after Cancelled a pull repeats the outcome, and close
// succeeds once.
TEST(ModuleConformanceTest, APullAfterFailedOrCancelledRepeatsIt) {
  Kit f;
  const auto g    = f.generator();
  const auto m    = f.module("lib:gen", f.generatorExports(g));
  const auto each = f.bound(m, "lib:gen", ExportKey{"each"});
  {
    auto scope = f.context->beginScope({});
    const auto stream =
        std::get<Yielded>(invokeIn(*f.context, *scope, each).outcome).stream;
    ASSERT_EQ(f.itemText(f.context->pull(stream, {})), "first");
    // The resumed generator runs out of cycles: Failed, never End.
    const auto failed =
        f.context->pull(stream, {.budget = {.cycles = 1}, .cancellation = {}});
    ASSERT_TRUE(std::holds_alternative<Failed>(failed.outcome));
    EXPECT_EQ(std::get<Failed>(failed.outcome).fault.kind, FaultKind::Budget);
    const auto again = f.context->pull(stream, {});
    ASSERT_TRUE(std::holds_alternative<Failed>(again.outcome));
    EXPECT_EQ(std::get<Failed>(again.outcome).fault.kind, FaultKind::Budget);
    EXPECT_TRUE(f.context->close(stream, CloseMode::Abandon));
    EXPECT_FALSE(f.context->close(stream, CloseMode::Abandon));
  }
  {
    auto scope = f.context->beginScope({});
    const auto stream =
        std::get<Yielded>(invokeIn(*f.context, *scope, each).outcome).stream;
    std::stop_source stop;
    stop.request_stop();
    const auto cancelled = f.context->pull(
        stream, {.budget = {}, .cancellation = stop.get_token()});
    EXPECT_TRUE(std::holds_alternative<Cancelled>(cancelled.outcome));
    EXPECT_TRUE(
        std::holds_alternative<Cancelled>(f.context->pull(stream, {}).outcome));
    EXPECT_TRUE(f.context->close(stream, CloseMode::Commit));
    EXPECT_FALSE(f.context->close(stream, CloseMode::Commit));
  }
}

// -- Minting under open (§16.1) ----------------------------------------------

// verifyAndLink mints, so an open scope refuses it before the package is
// read; bind and release do not mint.
TEST(ModuleConformanceTest, VerifyAndLinkIsOpenScopeAndBindIsNot) {
  AbiFixture f;
  const auto set = f.context->moduleSet();
  ASSERT_TRUE(set);
  const auto abs =
      f.context->resolve(*set, std::string{"std:math"}, ExportKey{"abs"});
  ASSERT_TRUE(abs);
  const auto math = f.context->instantiate(
      *set, *f.context->lookup(*set, std::string{"std:math"}), {});
  ASSERT_TRUE(math);
  auto scope = f.context->beginScope({});
  ASSERT_TRUE(scope);
  const auto linked = f.context->verifyAndLink({}, {});
  ASSERT_FALSE(linked);
  EXPECT_EQ(linked.error().kind, FaultKind::OpenScope);
  const auto bound = f.context->bind(*abs, *math);
  ASSERT_TRUE(bound) << bound.error().message;
  EXPECT_TRUE(f.context->release(*bound));
  EXPECT_TRUE(f.context->release(*abs));
}

// -- Budgets (§16.1) ---------------------------------------------------------

// The activation depth exhausts on its own, as Budget with its dimension.
TEST(ModuleConformanceTest, TheActivationDepthExhaustsWithItsDimension) {
  Kit f;
  const auto m =
      f.module("lib:frame",
               Kit::routine("twice", SymbolKind::Routine, f.doubler(), true));
  const auto twice = f.bound(m, "lib:frame", ExportKey{"twice"});
  auto scope       = f.context->beginScope({});
  const auto done  = invokeIn(*f.context, *scope, twice,
                              {Value{std::int64_t{2}}}, {.activationDepth = 0});
  ASSERT_NE(failureOf(done), nullptr) << "a frame ran at depth 0";
  EXPECT_EQ(failureOf(done)->kind, FaultKind::Budget);
  EXPECT_EQ(budgetDimensionOf(*failureOf(done)), BudgetDimension::Depth);
  EXPECT_EQ(f.returnedInt(
                invokeIn(*f.context, *scope, twice, {Value{std::int64_t{2}}})),
            4);
}

// An initializer that never ends fails the instantiate as
// InitializationFailed with its budget cause, and leaves no instance.
TEST(ModuleConformanceTest, AnInitializerThatLoopsForeverLeavesNoInstance) {
  Kit f;
  const CellRef loop = f.op(OpcodeKind::Nop, {});
  f.spin(loop, loop);
  auto b    = f.builder("lib:spin", [&](ModuleBuilder &builder) {
    const auto def = builder.addDefinition(loop);
    EXPECT_TRUE(builder.addExport(
        {.key        = "init",
            .kind       = SymbolKind::Initializer,
            .definition = *def,
            .routine = RoutineDescriptor{.convention = CallConvention::WingRoutine,
                                         .results    = {ResultPort{}}}}));
  });
  auto made = b.finish(*f.context, {});
  ASSERT_TRUE(made) << made.error().message;
  const auto id   = *f.context->inspect(*made)->id;
  const auto done = f.context->publish(std::nullopt, std::array{*made}, {});
  ASSERT_TRUE(done);
  const auto cells = f.arena.cellCount();
  const auto inst =
      f.context->instantiate(done->set, id, {.budget = {.cycles = 10'000}});
  ASSERT_FALSE(inst);
  EXPECT_EQ(inst.error().kind, FaultKind::InitializationFailed);
  ASSERT_TRUE(inst.error().cause);
  EXPECT_EQ(inst.error().cause->kind, FaultKind::Budget);
  // The instance set is unchanged: the module instantiates again under a
  // budget that lets nothing run, and fails the same way, and a context
  // that grew by the failed image's cells still collects them.
  const auto again =
      f.context->instantiate(done->set, id, {.budget = {.cycles = 10'000}});
  ASSERT_FALSE(again);
  EXPECT_EQ(again.error().kind, FaultKind::InitializationFailed);
  EXPECT_LT(f.arena.cellCount(), cells + 64);
}

// An instantiate whose image import passes the call's cell allowance fails
// as Budget with the Cells dimension and leaves no instance.
TEST(ModuleConformanceTest, AnImageImportOverItsCellAllowanceIsBudget) {
  Kit f;
  const CellRef counter = f.constant(0);
  const auto m = f.module("lib:acc", Kit::wing("f", f.accumulator(counter, 1)));
  const auto cells = f.arena.cellCount();
  const auto inst =
      f.context->instantiate(m.set, m.id, {.budget = {.cells = 1}});
  ASSERT_FALSE(inst);
  EXPECT_EQ(inst.error().kind, FaultKind::Budget) << inst.error().message;
  EXPECT_EQ(budgetDimensionOf(inst.error()), BudgetDimension::Cells);
  // At most the one cell the allowance let it mint is left, unreachable, and
  // the owner's ceiling is back: the next instantiate mints freely.
  EXPECT_LE(f.arena.cellCount(), cells + 1);
  const auto retry = f.context->instantiate(m.set, m.id, {});
  EXPECT_TRUE(retry) << retry.error().message;
}

// A mint that stops at its scope's cell allowance puts the owner's ceiling
// back: the next scope mints freely (the stop throws out of C++ minting,
// past the call's own restore).
TEST(ModuleConformanceTest, AFailedMintRestoresTheOwnersCeiling) {
  AbiFixture f;
  const auto ceiling = f.arena.allocationLimit();
  {
    auto scope = f.context->beginScope({.budget = {.cells = 0}});
    ASSERT_TRUE(scope);
    const auto refused = f.context->makeScalar(*scope, Value{TextRef{"x"}});
    ASSERT_FALSE(refused);
    EXPECT_EQ(refused.error().kind, FaultKind::Budget);
  }
  EXPECT_EQ(f.arena.allocationLimit(), ceiling);
  auto scope = f.context->beginScope({});
  EXPECT_TRUE(f.context->makeScalar(*scope, Value{TextRef{"y"}}));
}

// 10,000 frame calls on one context each succeed; none fails on the VM's
// lifetime backing-cell total, which the context lifts (§7.8).
TEST(ModuleConformanceTest, TenThousandFrameCallsNeverFailOnBackingCells) {
  RuntimeLimits limits;
  limits.abiReclaimCells = 1'024;
  Kit f{limits};
  const auto m =
      f.module("lib:frame",
               Kit::routine("twice", SymbolKind::Routine, f.doubler(), true));
  const auto twice  = f.bound(m, "lib:frame", ExportKey{"twice"});
  const auto pinned = f.context->retention().pinned;
  for (int i = 0; i < 10'000; ++i) {
    auto scope = f.context->beginScope({});
    const auto done =
        invokeIn(*f.context, *scope, twice, {Value{std::int64_t{i}}});
    ASSERT_EQ(f.returnedInt(done), 2 * i)
        << i << ": " << (failureOf(done) ? failureOf(done)->message : "");
  }
  const auto info = f.context->retention();
  EXPECT_GE(info.collections, 1U);
  EXPECT_EQ(info.declines, 0U);
  EXPECT_LT(info.cells, pinned + 3 * limits.abiReclaimCells);
}

// Closure creation stops on the VM's closure-value cap and on fuel, each a
// Budget fault of createCallable.
TEST(ModuleConformanceTest, ClosureCreationStopsOnItsCapAndOnFuelAsBudget) {
  Kit f;
  const CellRef closure = f.appendClosure();
  const auto m =
      f.module("lib:lambda", Kit::routine("plus", SymbolKind::ClosureTemplate,
                                          closure, true));
  const auto symbol =
      f.context->resolve(m.set, "lib:lambda", ExportKey{"plus"});
  ASSERT_TRUE(symbol);
  const std::array<Value, 1> captures{std::int64_t{7}};

  auto limits             = f.vm.closureLimits();
  const auto saved        = limits;
  limits.maxValuesCreated = 0;
  f.vm.setClosureLimits(limits);
  {
    auto scope = f.context->beginScope({});
    const auto capped =
        f.context->createCallable(*scope, *symbol, m.instance, captures);
    ASSERT_FALSE(capped);
    EXPECT_EQ(capped.error().kind, FaultKind::Budget) << capped.error().message;
  }
  f.vm.setClosureLimits(saved);
  {
    auto scope = f.context->beginScope({.budget = {.fuel = 1}});
    const auto starved =
        f.context->createCallable(*scope, *symbol, m.instance, captures);
    ASSERT_FALSE(starved);
    EXPECT_EQ(starved.error().kind, FaultKind::Budget)
        << starved.error().message;
  }
  auto scope = f.context->beginScope({});
  EXPECT_TRUE(f.context->createCallable(*scope, *symbol, m.instance, captures));
}

// -- Retention (§16.1) -------------------------------------------------------

// 10,000 calls of an image wing routine that writes a Reference into its
// output wing (a cell below the floor naming one above it) stay flat and
// decline no collection.
TEST(ModuleConformanceTest, TenThousandImageCallsWritingAReferenceStayFlat) {
  RuntimeLimits limits;
  limits.abiReclaimCells = 512;
  Kit f{limits};
  const auto m     = f.module("lib:deref", Kit::wing("deref", f.dereference()));
  const auto deref = f.bound(m, "lib:deref", ExportKey{"deref"});
  const auto pinned = f.context->retention().pinned;
  for (int i = 0; i < 10'000; ++i) {
    auto scope      = f.context->beginScope({});
    const auto made = f.context->makeScalar(*scope, Value{std::int64_t{i}});
    ASSERT_TRUE(made);
    const auto done =
        invokeIn(*f.context, *scope, deref, {Value{Reference{*made}}});
    ASSERT_TRUE(std::holds_alternative<Returned>(done.outcome))
        << (failureOf(done) ? failureOf(done)->message : "");
  }
  const auto info = f.context->retention();
  EXPECT_GE(info.collections, 1U);
  EXPECT_EQ(info.declines, 0U);
  EXPECT_LT(info.cells, pinned + 3 * limits.abiReclaimCells);
}

// A committed call wrote a reference into the image's input wing and
// another advanced its counter; a collection (publish collects) moves what
// they hold; the same calls then read their own state, and the published
// template still hashes to its id.
TEST(ModuleConformanceTest, AnImageRegisterSurvivesACollection) {
  Kit f;
  const CellRef counter = f.constant(0);
  const auto m          = f.module("lib:state", [&](ModuleBuilder &b) {
    Kit::wing("deref", f.dereference())(b);
    Kit::wing("count", f.accumulator(counter, 1))(b);
  });
  const auto deref      = f.bound(m, "lib:state", ExportKey{"deref"});
  const auto count      = f.bound(m, "lib:state", ExportKey{"count"});
  {
    auto scope      = f.context->beginScope({});
    const auto made = f.context->makeScalar(*scope, Value{std::int64_t{41}});
    ASSERT_TRUE(std::holds_alternative<Returned>(
        invokeIn(*f.context, *scope, deref, {Value{Reference{*made}}})
            .outcome));
    ASSERT_EQ(f.returnedInt(invokeIn(*f.context, *scope, count)), 1);
  }
  const auto before = f.context->retention().collections;
  std::ignore =
      f.module("lib:other", Kit::wing("f", f.accumulator(f.constant(0), 1)));
  ASSERT_GT(f.context->retention().collections, before);
  EXPECT_EQ(f.context->retention().declines, 0U);
  {
    auto scope = f.context->beginScope({});
    EXPECT_EQ(f.returnedInt(invokeIn(*f.context, *scope, count)), 2)
        << "the image's register kept its value through the collection";
    const auto made = f.context->makeScalar(*scope, Value{std::int64_t{42}});
    EXPECT_TRUE(std::holds_alternative<Returned>(
        invokeIn(*f.context, *scope, deref, {Value{Reference{*made}}})
            .outcome));
  }
  const auto module =
      findModuleById(f.core, *findModuleDimensions(f.core), m.id);
  ASSERT_TRUE(module);
  const auto closure = walkModuleClosure(f.arena, nullptr,
                                         {.module     = *module,
                                          .home       = f.core.home(),
                                          .dimensions = dimensionRank(f.core)});
  ASSERT_TRUE(closure) << closure.error().message;
  EXPECT_EQ(closure->id, m.id);
}

// retire of the top generation, once nothing names it, frees its cells at
// the next collection; retire of a generation below a live one frees nothing
// and collections keep running.
TEST(ModuleConformanceTest, RetiringTheTopGenerationFreesItsCells) {
  Kit f;
  const auto publishOne = [&](const std::string &path, const std::int64_t k,
                              const ModuleSetHandle base) {
    auto b = f.builder(path, Kit::wing("f", f.accumulator(f.constant(0), k)));
    auto made = b.finish(*f.context, {});
    EXPECT_TRUE(made) << made.error().message;
    const auto id = *f.context->inspect(*made)->id;
    auto done     = f.context->publish(base, std::array{*made}, {});
    EXPECT_TRUE(done) << done.error().message;
    EXPECT_TRUE(f.context->release(*made));
    EXPECT_TRUE(f.context->release(base));
    return std::pair{id, done->set};
  };
  const auto [low, afterLow] =
      publishOne("lib:low", 1, *f.context->moduleSet());
  const auto cellsWithLow    = f.arena.cellCount();
  const auto [top, afterTop] = publishOne("lib:top", 2, afterLow);
  const auto cellsWithTop    = f.arena.cellCount();
  ASSERT_GT(cellsWithTop, cellsWithLow);
  const auto retired = f.context->retire(afterTop, top);
  ASSERT_TRUE(retired) << retired.error().message;
  ASSERT_TRUE(f.context->release(afterTop));
  // The next publication collects first.
  const auto [next, afterNext] = publishOne("lib:next", 3, *retired);
  EXPECT_LT(f.arena.cellCount(),
            cellsWithTop + (cellsWithTop - cellsWithLow) / 2)
      << "the retired generation's cells stayed";
  // lib:low sits below lib:next: retiring it frees nothing now, and the
  // next collection still runs and declines nothing.
  const auto collections = f.context->retention().collections;
  const auto below       = f.context->retire(afterNext, low);
  ASSERT_TRUE(below) << below.error().message;
  ASSERT_TRUE(f.context->release(afterNext));
  const auto cellsBelow = f.arena.cellCount();
  const auto last       = publishOne("lib:last", 4, *below);
  EXPECT_GE(f.arena.cellCount(), cellsBelow) << "a lower generation moved";
  EXPECT_GT(f.context->retention().collections, collections);
  EXPECT_EQ(f.context->retention().declines, 0U);
  std::ignore = next;
  std::ignore = last;
}

// -- Serialization (§16.1) ---------------------------------------------------

// A module's id does not depend on what was built before it in its core, nor
// on the order its dimensions were minted in.
TEST(ModuleConformanceTest, SiblingsAndDimensionOrderLeaveTheIdAlone) {
  Engine one;
  std::ignore     = oneRoutine(one, "lib:sibling", "f", 1).build();
  const auto lone = dataModule(one, "lib:m");
  Engine three;
  for (std::int64_t k = 1; k <= 3; ++k)
    std::ignore =
        oneRoutine(three, "lib:sibling" + std::to_string(k), "f", k).build();
  const auto crowded = dataModule(three, "lib:m");
  EXPECT_EQ(lone.id, crowded.id);

  Engine reordered;
  for (const auto *name : {"d.values", "d.module.kind", "d.module.id",
                           "d.module.definition", "d.symbols"})
    std::ignore = reordered.core.findOrMintDimension(name);
  EXPECT_EQ(dataModule(reordered, "lib:m").id, lone.id);
}

// An image-class module changes only its image when it runs: after three
// calls that change its register, the published template exports to the id
// it was published under.
TEST(ModuleConformanceTest, ThreeImageCallsLeaveTheTemplatesIdForExport) {
  Kit f;
  const CellRef counter = f.constant(0);
  const auto m =
      f.module("lib:count", Kit::wing("f", f.accumulator(counter, 1)));
  const auto callee = f.bound(m, "lib:count", ExportKey{"f"});
  for (std::int64_t i = 1; i <= 3; ++i) {
    auto scope = f.context->beginScope({});
    EXPECT_EQ(f.returnedInt(invokeIn(*f.context, *scope, callee)), i);
  }
  const auto module =
      findModuleById(f.core, *findModuleDimensions(f.core), m.id);
  ASSERT_TRUE(module);
  xanadu::Store store;
  const auto exported = exportModule(f.core, *module, store, {});
  ASSERT_TRUE(exported) << exported.error().message;
  EXPECT_EQ(exported->id, m.id);
}

// -- Finish and images (§16.1) -----------------------------------------------

// finish and an image import add no dimension and move none.
TEST(ModuleConformanceTest, FinishAndAnImageImportLeaveTheDimensionsAlone) {
  Kit f;
  const auto before  = f.arena.dimensions().size();
  const auto symbols = f.arena.dimensionNamed("d.symbols");
  Engine compiler;
  auto b    = oneRoutine(compiler, "lib:far");
  auto made = b.finish(*f.context, {});
  ASSERT_TRUE(made) << made.error().message;
  EXPECT_EQ(f.arena.dimensions().size(), before);
  EXPECT_EQ(f.arena.dimensionNamed("d.symbols"), symbols);
  const auto id   = *f.context->inspect(*made)->id;
  const auto done = f.context->publish(std::nullopt, std::array{*made}, {});
  ASSERT_TRUE(done);
  ASSERT_TRUE(f.context->instantiate(done->set, id, {}));
  EXPECT_EQ(f.arena.dimensions().size(), before);
  EXPECT_EQ(f.arena.dimensionNamed("d.symbols"), symbols);
}

// A module whose text its compiler's reader cannot supply is refused at
// finish, before the context is written.
TEST(ModuleConformanceTest, AnUnreadableTextIsMalformedPackageAtFinish) {
  xanadu::Store source;
  auto version       = source.sliceGenesis({});
  version            = source.makeCell(version, std::string_view{"only here"});
  const CellRef text = *source.cellRefOf(version);
  const auto fold    = source.rebuildManifold(version);
  xanadu::Store elsewhere;
  WorkerContext compiler{&fold, &elsewhere};
  auto b = ModuleBuilder::create(compiler.core, "lib:unread", "1");
  ASSERT_TRUE(b);
  const auto def = b->addDefinition(text);
  ASSERT_TRUE(
      b->addExport({.key = "t", .kind = SymbolKind::Data, .definition = *def}));
  AbiFixture f;
  const auto cells = f.arena.cellCount();
  const auto made  = b->finish(*f.context, {});
  ASSERT_FALSE(made);
  EXPECT_EQ(made.error().kind, FaultKind::Malformed) << made.error().message;
  EXPECT_EQ(refusalOf(made.error()), RefusalReason::MalformedPackage);
  EXPECT_EQ(f.arena.cellCount(), cells);
}

// -- Images and import (§16.1) -----------------------------------------------

// A host write to an arena-built template before its first instance is
// IdentityMismatch at instantiate, with nothing built.
TEST(ModuleConformanceTest,
     AHostWriteToATemplateIsIdentityMismatchAtInstantiate) {
  Kit f;
  const CellRef counter = f.constant(5);
  auto b = f.builder("lib:tampered", Kit::wing("f", f.accumulator(counter, 1)));
  auto made = b.finish(*f.context, {});
  ASSERT_TRUE(made);
  const auto id   = *f.context->inspect(*made)->id;
  const auto done = f.context->publish(std::nullopt, std::array{*made}, {});
  ASSERT_TRUE(done);
  const auto module = findModuleById(f.core, *findModuleDimensions(f.core), id);
  ASSERT_TRUE(module);
  const auto closure = walkModuleClosure(f.arena, nullptr,
                                         {.module     = *module,
                                          .home       = f.core.home(),
                                          .dimensions = dimensionRank(f.core)});
  ASSERT_TRUE(closure);
  std::optional<CellRef> five;
  for (const CellRef cell : closure->digestSet)
    if (f.arena.asInt64(cell) == 5) five = cell;
  ASSERT_TRUE(five);
  ASSERT_TRUE(f.arena.setValueBits(*five, xanadu::ValueKind::Int64, 6));
  const auto cells = f.arena.cellCount();
  const auto inst  = f.context->instantiate(done->set, id, {});
  ASSERT_FALSE(inst);
  EXPECT_EQ(inst.error().kind, FaultKind::IdentityMismatch);
  EXPECT_EQ(f.arena.cellCount(), cells);
}

// -- Lifecycle (§16.1) -------------------------------------------------------

// A callable bound to the old generation keeps running it after a replacing
// publish, which therefore collects nothing; a new instance runs the new one.
TEST(ModuleConformanceTest, ACallableBoundToTheOldGenerationKeepsRunningIt) {
  Kit f;
  const auto v1 =
      f.module("lib:hot", Kit::wing("f", f.accumulator(f.constant(10), 0)));
  const auto old = f.bound(v1, "lib:hot", ExportKey{"f"});
  auto b =
      f.builder("lib:hot", Kit::wing("f", f.accumulator(f.constant(20), 0)));
  auto made = b.finish(*f.context, {});
  ASSERT_TRUE(made);
  const auto id2  = *f.context->inspect(*made)->id;
  const auto done = f.context->publish(v1.set, std::array{*made},
                                       {.replaceExistingPath = true});
  ASSERT_TRUE(done) << done.error().message;
  EXPECT_FALSE(done->oldGenerationCollected);
  const auto inst2 = f.context->instantiate(done->set, id2, {});
  ASSERT_TRUE(inst2);
  const auto symbol = f.context->resolve(done->set, "lib:hot", ExportKey{"f"});
  const auto fresh  = f.context->bind(*symbol, *inst2);
  ASSERT_TRUE(fresh);
  auto scope = f.context->beginScope({});
  EXPECT_EQ(f.returnedInt(invokeIn(*f.context, *scope, old)), 10);
  EXPECT_EQ(f.returnedInt(invokeIn(*f.context, *scope, *fresh)), 20);
}

// unload mints nothing but ends an image, so an open scope refuses it.
TEST(ModuleConformanceTest, UnloadIsOpenScopeUnderAnOpenScope) {
  Kit f;
  const auto m =
      f.module("lib:u", Kit::wing("f", f.accumulator(f.constant(1), 1)));
  {
    auto scope         = f.context->beginScope({});
    const auto refused = f.context->unload(m.instance);
    ASSERT_FALSE(refused);
    EXPECT_EQ(refused.error().kind, FaultKind::OpenScope);
  }
  EXPECT_TRUE(f.context->unload(m.instance));
}

// A module published after the old generation sits above it, so a replacing
// publish cannot collect the old one; with a dependent held it stays live.
TEST(ModuleConformanceTest, AGenerationBelowALiveOneOrWithADependentStays) {
  Kit f;
  auto set           = *f.context->moduleSet();
  const auto publish = [&](const std::string &path, const std::int64_t k,
                           const bool replace, const LinkOptions &link = {}) {
    auto b = f.builder(path, Kit::wing("f", f.accumulator(f.constant(k), 0)));
    auto made = b.finish(*f.context, link);
    EXPECT_TRUE(made) << made.error().message;
    const auto id = *f.context->inspect(*made)->id;
    auto done     = f.context->publish(set, std::array{*made},
                                       {.replaceExistingPath = replace});
    EXPECT_TRUE(done) << done.error().message;
    if (!replace) EXPECT_TRUE(f.context->release(set));
    set = done->set;
    return std::pair{id, done->oldGenerationCollected};
  };
  const auto [hot1, c1] = publish("lib:hot", 1, false);
  std::ignore           = publish("lib:above", 2, false);
  const auto [hot2, c2] = publish("lib:hot", 3, true);
  EXPECT_FALSE(c2) << "lib:above sits on the old generation";
  EXPECT_NE(hot1, hot2);

  // A dependent names the leaf's generation: replacing the leaf keeps it.
  const auto [leaf1, c3] = publish("lib:leaf", 4, false);
  auto user              = f.builder("lib:user", [&](ModuleBuilder &b) {
    EXPECT_TRUE(b.addDependency(leaf1, {}));
    Kit::wing("f", f.accumulator(f.constant(5), 0))(b);
  });
  auto made              = user.finish(*f.context, {.against = set});
  ASSERT_TRUE(made) << made.error().message;
  const auto userId = *f.context->inspect(*made)->id;
  auto done         = f.context->publish(set, std::array{*made}, {});
  ASSERT_TRUE(done);
  set                    = done->set;
  const auto [leaf2, c4] = publish("lib:leaf", 6, true);
  EXPECT_FALSE(c4);
  const auto inst = f.context->instantiate(set, userId, {});
  ASSERT_TRUE(inst) << inst.error().message;
  EXPECT_TRUE(f.context->dependencyInstance(*inst, leaf1))
      << "the dependent's leaf is the old generation";
  std::ignore = std::tuple{c1, c3, leaf2};
}

// -- Topology (§16.1) --------------------------------------------------------

// A module that depends on std:math and std:* itself share the leaf: the
// dependent's instantiate leaves std:math resolvable and running.
TEST(ModuleConformanceTest, ADependentAndTheStdlibShareOneLeaf) {
  Kit f;
  const auto set  = f.context->moduleSet();
  const auto math = f.context->lookup(*set, std::string{"std:math"});
  ASSERT_TRUE(math);
  const auto m = f.module("lib:uses-math", [&](ModuleBuilder &b) {
    EXPECT_TRUE(b.addDependency(*math, {}));
    Kit::wing("f", f.accumulator(f.constant(1), 1))(b);
  });
  EXPECT_TRUE(f.context->dependencyInstance(m.instance, *math));
  const auto after = f.context->moduleSet();
  EXPECT_EQ(f.context->lookup(*after, std::string{"std:math"}).value(), *math);
  const auto abs = f.callable("std:math", "abs");
  ASSERT_TRUE(abs);
  auto scope = f.context->beginScope({});
  EXPECT_EQ(f.returnedInt(
                invokeIn(*f.context, *scope, *abs, {Value{std::int64_t{-3}}})),
            3);
}

// -- Tables (§16.1) ----------------------------------------------------------

// A guardScopes_ entry with an empty stack is still state: the VM is not
// quiescent, so no collection rekeys under it.
TEST(ModuleConformanceTest, AnEmptyGuardScopeStackIsNotQuiescent) {
  WorkerContext w;
  ASSERT_TRUE(w.vm.isQuiescent());
  FrameTestAccess::seedUnrelated(w.vm, 1, w.arena.makeCell());
  EXPECT_FALSE(w.vm.isQuiescent());
}

// invoke, then finish, then publish (which collects): the module published
// last runs, and so does the one called before the collection.
TEST(ModuleConformanceTest, APublishThatCollectsLeavesEveryModuleRunnable) {
  Kit f;
  const auto first =
      f.module("lib:first", Kit::wing("f", f.accumulator(f.constant(1), 1)));
  const auto one = f.bound(first, "lib:first", ExportKey{"f"});
  {
    auto scope = f.context->beginScope({});
    EXPECT_EQ(f.returnedInt(invokeIn(*f.context, *scope, one)), 2);
  }
  const auto collections = f.context->retention().collections;
  const auto second =
      f.module("lib:second", Kit::wing("f", f.accumulator(f.constant(7), 1)));
  EXPECT_GT(f.context->retention().collections, collections);
  const auto two = f.bound(second, "lib:second", ExportKey{"f"});
  auto scope     = f.context->beginScope({});
  EXPECT_EQ(f.returnedInt(invokeIn(*f.context, *scope, two)), 8);
  EXPECT_EQ(f.returnedInt(invokeIn(*f.context, *scope, one)), 3);
}

// -- Cut and choices (§16.1) and Vicon (§16.2) -------------------------------

// A Vicon `until` called in a scope above an open stream cuts only to the
// depth it read at its entry: the scope's sentinel and the stream's choice
// points survive, and the stream resumes where it stood.
TEST(ModuleConformanceTest, AViconUntilAboveAnOpenStreamLeavesItIntact) {
  AbiFixture f;
  ArenaManifold sourceArena;
  VortexCore sourceCore{sourceArena};
  zigzag::vortex::VortexVM sourceVm{sourceCore};
  xanadu::vicon::Compiler compiler{sourceCore, sourceVm};
  compiler.withExports();
  auto compiled = compiler.compileSource(
      "procedure upto(n) 1 to n end\n"
      "procedure climb(n) i := 0; until i >= n do i := i + 1; i end\n"
      "1\n");
  ASSERT_TRUE(compiled) << compiled.error().detail;
  auto module = compiler.moduleOf(*compiled, "lib:vicon", "1");
  ASSERT_TRUE(module) << module.error().message;
  auto made = module->finish(*f.context, {});
  ASSERT_TRUE(made) << made.error().message;
  const auto id   = *f.context->inspect(*made)->id;
  const auto done = f.context->publish(std::nullopt, std::array{*made}, {});
  ASSERT_TRUE(done);
  const auto a = f.context->instantiate(done->set, id, {});
  const auto b = f.context->instantiate(done->set, id, {});
  ASSERT_TRUE(a && b);
  const auto bind = [&](const std::string &name, const InstanceHandle inst) {
    auto symbol = f.context->resolve(done->set, "lib:vicon", ExportKey{name});
    EXPECT_TRUE(symbol) << symbol.error().message;
    auto callee = f.context->bind(*symbol, inst);
    EXPECT_TRUE(callee) << callee.error().message;
    return *callee;
  };
  const auto intItem =
      [&](const StreamPull &pulled) -> std::optional<std::int64_t> {
    const auto *item = std::get_if<Item>(&pulled.outcome);
    if (item == nullptr) return std::nullopt;
    const Value &v = item->values.at(0).view();
    if (const auto *i = std::get_if<std::int64_t>(&v)) return *i;
    if (const auto *ref = std::get_if<Reference>(&v))
      if (auto read = f.context->read(ref->target))
        if (const auto *i = std::get_if<std::int64_t>(&read->view())) return *i;
    return std::nullopt;
  };
  auto outer = f.context->beginScope({});
  const auto stream =
      std::get<Yielded>(invokeIn(*f.context, *outer, bind("upto", *a),
                                 {Value{std::int64_t{3}}})
                            .outcome)
          .stream;
  ASSERT_EQ(intItem(f.context->pull(stream, {})), 1);
  const auto depth = f.vm.choiceDepth();
  {
    auto inner = f.context->beginScope({});
    ASSERT_TRUE(inner);
    const auto climb    = invokeIn(*f.context, *inner, bind("climb", *b),
                                   {Value{std::int64_t{4}}});
    const auto *yielded = std::get_if<Yielded>(&climb.outcome);
    ASSERT_NE(yielded, nullptr)
        << (failureOf(climb) ? failureOf(climb)->message : "");
    EXPECT_EQ(intItem(f.context->pull(yielded->stream, {})), 4);
    ASSERT_TRUE(f.context->close(yielded->stream, CloseMode::Commit));
    ASSERT_TRUE(inner->end(ScopeEnd::Rollback));
  }
  EXPECT_EQ(f.vm.choiceDepth(), depth);
  EXPECT_EQ(intItem(f.context->pull(stream, {})), 2);
  EXPECT_EQ(intItem(f.context->pull(stream, {})), 3);
  EXPECT_TRUE(std::holds_alternative<End>(f.context->pull(stream, {}).outcome));
}

// -- VAgent (§16.1 Retention, §16.2) -----------------------------------------

constexpr std::string_view kStaticAgent =
    "module demo\nevent Tick\nevent Done\n"
    "goal Work() perform\n"
    "agent A {\n"
    "  var v: Int := 0\n"
    "  on Tick { let x := static (2 * 3)\n"
    "            let y := x\n"
    "            v := static (y + 1)\n"
    "            adopt Work() }\n"
    "  plan p for Work { emit Done{} }\n"
    "}";

/// A VAgent program lowered in a compile context over a filed lineage fold
/// and loaded the way the runner loads it (finish, publish, instantiate,
/// register the instance image) in an ABI context over the same fold.
struct LoadedAgent {
  xanadu::Store lineage;
  ArenaManifold stage;
  std::optional<xanadu::vagent::DimensionFiling> filed;
  std::unique_ptr<WorkerContext> compile;
  std::optional<xanadu::vagent::LoweredImage> image;
  std::optional<xanadu::vagent::AgentHost> host;

  explicit LoadedAgent(const std::string_view source) {
    auto files = xanadu::vagent::fileDimensionVocabulary(lineage, stage, {});
    EXPECT_TRUE(files) << (files ? "" : files.error());
    filed.emplace(std::move(*files));
    compile        = std::make_unique<WorkerContext>(&filed->fold, &lineage);
    auto artifacts = xanadu::vagent::compileArtifacts(source);
    EXPECT_TRUE(artifacts);
    auto lowered = xanadu::vagent::lowerProgram(
        artifacts->program, compile->core, compile->vm, {},
        &artifacts->expansion, &artifacts->fragmentInfo);
    EXPECT_TRUE(lowered);
    image.emplace(std::move(*lowered));
    auto loaded = xanadu::vagent::loadAgentImage(&filed->fold, &lineage,
                                                 compile->core, *image);
    EXPECT_TRUE(loaded) << (loaded ? "" : loaded.error());
    host.emplace(std::move(*loaded));
  }
};

// 3,000 cycles of a registered VAgent module, each instantiated,
// registered, unregistered (the runner's teardown) and unloaded, decline no
// collection and stay flat: the registration's records are home cells below
// the floor that name the image above it (PR-21). The arena's cell count is a
// sawtooth of about 2,500 cycles (the reclaim threshold at ~7 cells a cycle),
// the settling point; ten thousand only repeated it.
// point; ten thousand only repeated it.
TEST(ModuleConformanceTest, ThreeThousandRegisteredVagentCyclesStayFlat) {
  LoadedAgent loaded{"module demo\nevent Tick\nagent A {\n  on Tick { }\n}"};
  ASSERT_TRUE(loaded.host);
  auto &host    = *loaded.host;
  auto &context = *host.context;
  auto &arena   = host.vm->core().arena();
  auto &core    = host.vm->core();
  ASSERT_TRUE(xanadu::vagent::unloadAgentImage(host));
  const auto set = context.moduleSet();
  ASSERT_TRUE(set);
  std::optional<std::size_t> settled;
  for (int cycle = 0; cycle < 3'000; ++cycle) {
    const auto inst = context.instantiate(*set, host.id, {});
    ASSERT_TRUE(inst) << cycle << ": " << inst.error().message;
    const auto image = imageModule(context, *inst);
    ASSERT_TRUE(image);
    const auto reg = xanadu::vagent::registerAgentImage(arena, core, *image);
    ASSERT_TRUE(reg) << cycle << ": " << reg.error();
    xanadu::vagent::unregisterAgentImage(arena, core, *reg);
    ASSERT_TRUE(context.unload(*inst));
    if (cycle == 200) settled = arena.cellCount();
  }
  const auto info = context.retention();
  EXPECT_GE(info.collections, 1U);
  EXPECT_EQ(info.declines, 0U);
  EXPECT_LT(arena.cellCount(), *settled + 2 * RuntimeLimits{}.abiReclaimCells)
      << "the arena grew with the cycles";
}

// The values a `static` folds at lowering are scalars in the module's own
// cells: every reference the module's code holds names a cell of its closure,
// home or a dimension, so no static capture names a compile-arena cell, and
// the module finished into a context over the fold.
TEST(ModuleConformanceTest, NoStaticCaptureNamesACompileArenaCell) {
  LoadedAgent loaded{kStaticAgent};
  ASSERT_TRUE(loaded.host);
  auto &core        = loaded.host->vm->core();
  auto &arena       = core.arena();
  const auto dims   = findModuleDimensions(core);
  const auto module = findModuleById(core, *dims, loaded.host->id);
  ASSERT_TRUE(module);
  const auto rank    = dimensionRank(core);
  const auto closure = walkModuleClosure(
      arena, loaded.compile ? nullptr : nullptr,
      {.module = *module, .home = core.home(), .dimensions = rank});
  ASSERT_TRUE(closure) << closure.error().message;
  const std::vector<CellRef> inside(closure->copySet);
  bool six   = false;
  bool seven = false;
  for (const CellRef cell : closure->copySet) {
    if (arena.asInt64(cell) == 6) six = true;
    if (arena.asInt64(cell) == 7) seven = true;
    const auto value = core.render(cell);
    if (!value) continue;
    const auto *ref = std::get_if<CellReference>(&*value);
    if (ref == nullptr) continue;
    const bool known = std::ranges::find(inside, ref->cell) != inside.end() ||
                       ref->cell == core.home() ||
                       std::ranges::find(rank, ref->cell) != rank.end();
    EXPECT_TRUE(known) << "cell " << cell << " names " << ref->cell
                       << ", outside the module";
    EXPECT_FALSE(loaded.compile->arena.contains(ref->cell) &&
                 isEphemeral(ref->cell) &&
                 std::ranges::find(inside, ref->cell) == inside.end());
  }
  EXPECT_TRUE(six) << "static (2 * 3) folded into the module";
  EXPECT_TRUE(seven) << "static (y + 1) folded into the module";
}

// -- Serialization: the static write checks (§16.1) -------------------------

/// Finishes a module whose one export is the frame @p body builds over its
/// locals @p locals, and returns the refusal.
Fault frameRefusal(Kit &f, const std::vector<CellRef> &locals,
                   const std::function<CellRef(CellRef)> &body,
                   const std::vector<CellRef> &outside) {
  const auto reserved = f.vm.reserveFrameDescriptor();
  const CellRef entry = body(*reserved);
  EXPECT_TRUE(f.vm.finalizeFrameDescriptor(*reserved, {.entry         = entry,
                                                       .locals        = locals,
                                                       .argumentPorts = {},
                                                       .resultPorts   = {}}));
  auto b          = f.builder("lib:writes", [&](ModuleBuilder &builder) {
    Kit::routine("w", SymbolKind::Routine, *reserved, true)(builder);
    for (const CellRef cell : outside) EXPECT_TRUE(builder.addDefinition(cell));
  });
  const auto made = b.finish(*f.context, {});
  EXPECT_FALSE(made) << "a frame that writes outside its locals finished";
  return made ? Fault{} : made.error();
}

// verify refuses, before publication, a frame whose Link writes a target
// outside its locals, one that Calls a subroutine that writes outside them,
// one whose contract clause writes outside them, and one whose operand
// carries a parameter pipeline.
TEST(ModuleConformanceTest, VerifyRefusesEachStaticWriteOutsideTheLocals) {
  {
    Kit f;
    const CellRef local  = f.arena.makeCell();
    const CellRef global = f.arena.makeCell();
    const auto refused =
        frameRefusal(f, {local},
                     [&](const CellRef self) {
                       const CellRef link =
                           f.op(OpcodeKind::Link, {local, f.core.dims().step,
                                                   f.constant(1), global});
                       f.spin(link, f.op(OpcodeKind::ReturnFrame, {self}));
                       return link;
                     },
                     {global});
    EXPECT_EQ(refusalOf(refused), RefusalReason::WritesPublishedCode);
    EXPECT_NE(refused.message.find("Link target"), std::string::npos)
        << refused.message;
  }
  {
    Kit f;
    const CellRef local  = f.arena.makeCell();
    const CellRef global = f.arena.makeCell();
    const auto refused =
        frameRefusal(f, {local},
                     [&](const CellRef self) {
                       const CellRef sub =
                           f.op(OpcodeKind::Add, {local, local}, {global});
                       f.spin(sub, f.op(OpcodeKind::Return, {}));
                       const CellRef call = f.op(OpcodeKind::Call, {sub});
                       f.spin(call, f.op(OpcodeKind::ReturnFrame, {self}));
                       return call;
                     },
                     {global});
    EXPECT_EQ(refusalOf(refused), RefusalReason::WritesPublishedCode);
  }
  {
    Kit f;
    const CellRef local  = f.arena.makeCell();
    const CellRef global = f.arena.makeCell();
    const auto refused =
        frameRefusal(f, {local},
                     [&](const CellRef self) {
                       const CellRef add =
                           f.op(OpcodeKind::Add, {local, local}, {local});
                       const CellRef clause =
                           f.op(OpcodeKind::Add, {local, local}, {global});
                       f.core.attachPrecondition(add, clause);
                       f.spin(add, f.op(OpcodeKind::ReturnFrame, {self}));
                       return add;
                     },
                     {global});
    EXPECT_EQ(refusalOf(refused), RefusalReason::WritesPublishedCode);
  }
  {
    Kit f;
    const CellRef local = f.arena.makeCell();
    const auto refused =
        frameRefusal(f, {local},
                     [&](const CellRef self) {
                       const CellRef add =
                           f.op(OpcodeKind::Add, {local, local}, {local});
                       f.core.attachPipeline(local, f.op(OpcodeKind::Nop, {}));
                       f.spin(add, f.op(OpcodeKind::ReturnFrame, {self}));
                       return add;
                     },
                     {});
    EXPECT_EQ(refusalOf(refused), RefusalReason::WritesPublishedCode);
    EXPECT_NE(refused.message.find("pipeline"), std::string::npos)
        << refused.message;
  }
}

// -- Retention: registrations through a collection (§16.1) -------------------

// An adopted op cell and a built, unpublished module keep their op
// registrations through a collection, and the module then publishes and
// runs.
TEST(ModuleConformanceTest,
     AdoptedOpsAndAnUnpublishedModuleSurviveACollection) {
  RuntimeLimits limits;
  limits.abiReclaimCells = 256;
  Kit f{limits};
  const CellRef loose = f.vm.mintOpcode(OpcodeKind::Add, "#LOOSE");
  const auto adopted  = adopt(*f.context, loose);
  ASSERT_TRUE(adopted);
  auto b =
      f.builder("lib:pending", Kit::wing("f", f.accumulator(f.constant(3), 1)));
  auto made = b.finish(*f.context, {});
  ASSERT_TRUE(made) << made.error().message;
  const auto id          = *f.context->inspect(*made)->id;
  const auto collections = f.context->retention().collections;
  const auto iota        = f.callable("sys:array", "iota");
  ASSERT_TRUE(iota);
  for (int i = 0; i < 200 && f.context->retention().collections == collections;
       ++i) {
    auto scope = f.context->beginScope({});
    ASSERT_TRUE(std::holds_alternative<Returned>(
        invokeIn(*f.context, *scope, *iota, {Value{std::int64_t{20}}})
            .outcome));
  }
  ASSERT_GT(f.context->retention().collections, collections);
  EXPECT_EQ(f.context->retention().declines, 0U);
  const auto now = cellOf(*f.context, *adopted);
  ASSERT_TRUE(now);
  EXPECT_EQ(f.vm.getOpcodeKind(*now), std::optional{OpcodeKind::Add});
  const auto done = f.context->publish(std::nullopt, std::array{*made}, {});
  ASSERT_TRUE(done) << done.error().message;
  const auto inst = f.context->instantiate(done->set, id, {});
  ASSERT_TRUE(inst) << inst.error().message;
  const auto symbol =
      f.context->resolve(done->set, "lib:pending", ExportKey{"f"});
  const auto callee = f.context->bind(*symbol, *inst);
  ASSERT_TRUE(callee);
  auto scope = f.context->beginScope({});
  EXPECT_EQ(f.returnedInt(invokeIn(*f.context, *scope, *callee)), 4);
}

// -- Scopes and streams: a query closed with Commit (§16.1) ------------------

// close(Commit) of a query after one Item ends the stream there: the scope
// is back at its own depth and the stream gives nothing more.
TEST(ModuleConformanceTest, CloseCommitOfAQueryAfterOneItemEndsIt) {
  Kit f;
  auto vlog      = f.core.vlog();
  const auto nil = [&] { return f.arena.makeCell(std::string_view{"[]"}); };
  const CellRef predicate = f.arena.makeCell(std::string_view{"list"});
  for (const CellRef list :
       {nil(), vlog.makeTerm(".", std::vector<CellRef>{f.constant(1), nil()})})
    f.stdlib.addClause(predicate,
                       vlog.makeTerm("list", std::vector<CellRef>{list}));
  const logic::PredicateKey key{"list", 1};
  const auto m      = f.module("lib:list", [&](ModuleBuilder &b) {
    const auto def = b.addDefinition(predicate);
    EXPECT_TRUE(b.addExport({.key        = key,
                                  .kind       = SymbolKind::PredicateSet,
                                  .definition = *def,
                                  .logic      = LogicDescriptor{}}));
  });
  const auto symbol = f.context->resolve(m.set, "lib:list", key);
  ASSERT_TRUE(symbol);
  auto scope       = f.context->beginScope({});
  const auto depth = f.vm.choiceDepth();
  const std::array<QueryArgument, 1> args{Unbound{}};
  const auto stream = f.context->query(*scope, {.predicate    = *symbol,
                                                .instance     = m.instance,
                                                .arguments    = args,
                                                .budget       = {},
                                                .cancellation = {}});
  ASSERT_TRUE(stream) << stream.error().message;
  const auto one = f.context->pull(*stream, {});
  ASSERT_TRUE(std::holds_alternative<Item>(one.outcome));
  ASSERT_TRUE(f.context->close(*stream, CloseMode::Commit));
  EXPECT_EQ(f.vm.choiceDepth(), depth) << "the query's choice points are cut";
  const auto after = f.context->pull(*stream, {});
  ASSERT_TRUE(std::holds_alternative<Failed>(after.outcome));
  EXPECT_EQ(std::get<Failed>(after.outcome).fault.kind,
            FaultKind::InvalidHandle);
  EXPECT_TRUE(scope->end(ScopeEnd::Commit));
}

// -- Lifecycle: drain (§16.1) ------------------------------------------------

// drain rejects new activations of the instance and of its closure, and a
// drained instance still unloads.
TEST(ModuleConformanceTest, ADrainedInstanceTakesNoNewCallAndUnloads) {
  Kit f;
  const auto m =
      f.module("lib:drain", Kit::wing("f", f.accumulator(f.constant(1), 1)));
  const auto callee = f.bound(m, "lib:drain", ExportKey{"f"});
  {
    auto scope = f.context->beginScope({});
    EXPECT_EQ(f.returnedInt(invokeIn(*f.context, *scope, callee)), 2);
  }
  ASSERT_TRUE(f.context->drain(m.instance));
  {
    auto scope = f.context->beginScope({});
    EXPECT_EQ(failedKind(invokeIn(*f.context, *scope, callee)),
              FaultKind::InvalidState);
  }
  EXPECT_TRUE(f.context->unload(m.instance));
}

// -- Budgets: each pull of a logic stream (§16.1) ----------------------------

// A query's budget is each pull's own allowance: pulls that each fit it all
// succeed although together they spend more than it.
TEST(ModuleConformanceTest, EachPullOfALogicStreamArmsItsOwnAllowance) {
  Kit f;
  auto vlog               = f.core.vlog();
  const CellRef predicate = f.arena.makeCell(std::string_view{"colour"});
  for (const auto *name : {"red", "green", "blue"})
    f.stdlib.addClause(
        predicate,
        vlog.makeTerm("colour", std::vector<CellRef>{
                                    f.arena.makeCell(std::string_view{name})}));
  const logic::PredicateKey key{"colour", 1};
  const auto m      = f.module("lib:colour", [&](ModuleBuilder &b) {
    const auto def = b.addDefinition(predicate);
    EXPECT_TRUE(b.addExport({.key        = key,
                                  .kind       = SymbolKind::PredicateSet,
                                  .definition = *def,
                                  .logic      = LogicDescriptor{}}));
  });
  const auto symbol = f.context->resolve(m.set, "lib:colour", key);
  ASSERT_TRUE(symbol);
  const std::array<QueryArgument, 1> args{Unbound{}};
  const auto pulls = [&](const BudgetLimit &budget) {
    std::vector<std::uint64_t> cycles;
    auto scope        = f.context->beginScope({});
    const auto stream = f.context->query(*scope, {.predicate    = *symbol,
                                                  .instance     = m.instance,
                                                  .arguments    = args,
                                                  .budget       = budget,
                                                  .cancellation = {}});
    EXPECT_TRUE(stream) << stream.error().message;
    for (;;) {
      const auto pulled = f.context->pull(*stream, {});
      if (!std::holds_alternative<Item>(pulled.outcome)) {
        EXPECT_TRUE(std::holds_alternative<End>(pulled.outcome))
            << std::get<Failed>(pulled.outcome).fault.message;
        break;
      }
      cycles.push_back(pulled.usage.cycles);
    }
    EXPECT_TRUE(f.context->close(*stream, CloseMode::Abandon));
    return cycles;
  };
  const auto free = pulls({});
  ASSERT_EQ(free.size(), 3U);
  const auto most     = *std::ranges::max_element(free);
  std::uint64_t total = 0;
  for (const auto c : free) total += c;
  ASSERT_GT(total, most);
  EXPECT_EQ(pulls({.cycles = most + 8}).size(), 3U)
      << "a bound each pull fits stopped the stream";
}

} // namespace
} // namespace module_test
