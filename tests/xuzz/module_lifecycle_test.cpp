/**
 * @file module_lifecycle_test.cpp
 * @brief The module ABI's lifecycle: finish, publish, retire, instantiate,
 *        images, initializers, streams and the write scan
 *        (vortex-module-abi.md §6.4, §6.7, §6.9, §7.5, §16.1 "Lifecycle",
 *        "Finish and images", "Write scan", "Scopes and streams").
 */
#include <gtest/gtest.h>

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "../support/vortex_abi_fixture.hpp"
#include "common/xanadu/vortex/module_abi.hpp"
#include "common/xanadu/vortex/module_builder.hpp"
#include "common/xanadu/vortex/module_descriptor.hpp"
#include "common/xanadu/vortex/module_identity.hpp"
#include "common/xanadu/vortex/module_loader.hpp"
#include "common/xanadu/vortex/module_runtime.hpp"
#include "common/xanadu/zigzag/cell_views.hpp"

namespace zigzag::vortex::abi {
namespace {

using test_support::AbiFixture;

struct Lifecycle : AbiFixture {
  using AbiFixture::AbiFixture;

  /// `Add constant constant -> out`, then a Halt: a wing routine that answers
  /// 2 * constant.
  struct Adder {
    CellRef entry, halt, out;
  };
  Adder adder(const std::int64_t constant) {
    const CellRef value = arena.makeScalarCell(constant);
    const CellRef out   = arena.makeCell();
    const CellRef add   = vm.mintOpcode(OpcodeKind::Add, "#ADD");
    core.bindInput(add, value);
    core.bindInput(add, value);
    core.bindOutput(add, out);
    const CellRef halt = vm.mintOpcode(OpcodeKind::Halt, "#HALT");
    EXPECT_TRUE(arena.link(add, core.dims().spin, DimVector::POS, halt));
    return {add, halt, out};
  }

  /// `Add counter one -> counter`, then a Halt: each call counts one more.
  Adder counter() {
    const CellRef count = arena.makeScalarCell(std::int64_t{0});
    const CellRef one   = arena.makeScalarCell(std::int64_t{1});
    const CellRef add   = vm.mintOpcode(OpcodeKind::Add, "#COUNT");
    core.bindInput(add, count);
    core.bindInput(add, one);
    core.bindOutput(add, count);
    const CellRef halt = vm.mintOpcode(OpcodeKind::Halt, "#HALT");
    EXPECT_TRUE(arena.link(add, core.dims().spin, DimVector::POS, halt));
    return {add, halt, count};
  }

  ModuleBuilder builder(const std::string &path) {
    auto made = ModuleBuilder::create(core, path, "1");
    EXPECT_TRUE(made) << made.error().message;
    return std::move(*made);
  }

  /// A module at @p path with one wing-bound Routine `name` over an adder.
  ModuleBuilder routineModule(const std::string &path, const std::int64_t k,
                              const std::string &name = "f") {
    auto b          = builder(path);
    const auto code = adder(k);
    const auto def  = b.addDefinition(code.entry);
    EXPECT_TRUE(def);
    EXPECT_TRUE(b.addOp(code.entry));
    EXPECT_TRUE(b.addOp(code.halt));
    EXPECT_TRUE(b.addExport({.key        = name,
                             .kind       = SymbolKind::Routine,
                             .definition = *def,
                             .routine    = RoutineDescriptor{
                                    .convention = CallConvention::WingRoutine}}));
    return b;
  }

  ModuleHandle finished(ModuleBuilder &b, const LinkOptions &options = {}) {
    auto made = b.finish(*context, options);
    EXPECT_TRUE(made) << made.error().message;
    return *made;
  }

  PublishResult published(const std::vector<ModuleHandle> &modules,
                          std::optional<ModuleSetHandle> base = std::nullopt,
                          const PublishOptions &options       = {}) {
    auto done = context->publish(base, modules, options);
    EXPECT_TRUE(done) << done.error().message;
    return *done;
  }

  InstanceHandle instance(const ModuleSetHandle set, const ModuleId &id) {
    auto made = context->instantiate(set, id, {});
    EXPECT_TRUE(made) << made.error().message;
    return *made;
  }

  CallableHandle bound(const ModuleSetHandle set, const std::string &path,
                       const std::string &name, const InstanceHandle inst) {
    auto symbol = context->resolve(set, path, ExportKey{name});
    EXPECT_TRUE(symbol) << symbol.error().message;
    auto callable = context->bind(*symbol, inst);
    EXPECT_TRUE(callable) << callable.error().message;
    return *callable;
  }

  Invocation callIn(CallScope &scope, const CallableHandle callee,
                    const std::vector<Value> &args = {}) {
    return context->invoke(scope, CallRequest{.callee       = callee,
                                              .positional   = args,
                                              .named        = {},
                                              .budget       = {},
                                              .cancellation = {}});
  }

  std::int64_t intOf(const Invocation &done) {
    const auto *returned = std::get_if<Returned>(&done.outcome);
    if (returned == nullptr) {
      if (const auto *failed = std::get_if<Failed>(&done.outcome))
        ADD_FAILURE() << "failed: " << failed->fault.message;
      return -1;
    }
    if (returned->values.empty()) return -1;
    const auto *value = std::get_if<std::int64_t>(&returned->values[0].view());
    return value == nullptr ? -1 : *value;
  }

  std::int64_t callOnce(const CallableHandle callee) {
    auto scope = context->beginScope({});
    EXPECT_TRUE(scope);
    return intOf(callIn(*scope, callee));
  }

  std::optional<ModuleId> idOf(const ModuleHandle module) {
    const auto info = context->inspect(module);
    if (!info) return std::nullopt;
    return info->id;
  }

  /// The module's id recomputed from its cells in the context.
  std::optional<ModuleId> recomputed(const CellRef module) {
    const auto dims    = dimensionRank(core);
    const auto closure = walkModuleClosure(
        arena, nullptr,
        {.module = module, .home = core.home(), .dimensions = dims});
    if (!closure) return std::nullopt;
    return closure->id;
  }
};

TEST(ModuleLifecycleTest, FinishPublishInstantiateAndCallAnImageRoutine) {
  Lifecycle f;
  auto b          = f.routineModule("lib:add", 7);
  const auto made = f.finished(b);
  const auto id   = f.idOf(made);
  ASSERT_TRUE(id);
  const auto done = f.published({made});
  EXPECT_FALSE(done.oldGenerationCollected);
  const auto looked = f.context->lookup(done.set, "lib:add");
  ASSERT_TRUE(looked);
  EXPECT_EQ(*looked, *id);
  const auto inst = f.instance(done.set, *id);
  const auto call = f.bound(done.set, "lib:add", "f", inst);
  EXPECT_EQ(f.callOnce(call), 14);

  // The image is the instance's and the published cells never ran: the
  // template still hashes to its id, and the image is a cell of its own.
  const auto image = imageModule(*f.context, inst);
  ASSERT_TRUE(image) << image.error().message;
  const auto module =
      findModuleById(f.core, *findModuleDimensions(f.core), *id);
  ASSERT_TRUE(module);
  EXPECT_NE(*image, *module);
  EXPECT_EQ(f.recomputed(*module), id);
  EXPECT_FALSE(f.arena.linked(*image, f.core.dims().stdlib, DimVector::NEG))
      << "an image is never published";
}

TEST(ModuleLifecycleTest, AModuleBuiltInAnotherCoreFinishesAndRunsHere) {
  Lifecycle f;
  WorkerContext compiler;
  auto b = ModuleBuilder::create(compiler.core, "lib:far", "1");
  ASSERT_TRUE(b) << b.error().message;
  const CellRef value = compiler.arena.makeScalarCell(std::int64_t{5});
  const CellRef out   = compiler.arena.makeCell();
  const CellRef add   = compiler.vm.mintOpcode(OpcodeKind::Add, "#ADD");
  compiler.core.bindInput(add, value);
  compiler.core.bindInput(add, value);
  compiler.core.bindOutput(add, out);
  const CellRef halt = compiler.vm.mintOpcode(OpcodeKind::Halt, "#HALT");
  ASSERT_TRUE(compiler.arena.link(add, compiler.core.dims().spin,
                                  DimVector::POS, halt));
  const auto def = b->addDefinition(add);
  ASSERT_TRUE(def);
  ASSERT_TRUE(b->addOp(add));
  ASSERT_TRUE(b->addOp(halt));
  ASSERT_TRUE(b->addExport({.key        = "g",
                            .kind       = SymbolKind::Routine,
                            .definition = *def,
                            .routine    = RoutineDescriptor{
                                   .convention = CallConvention::WingRoutine}}));
  const auto made = b->finish(*f.context, {});
  ASSERT_TRUE(made) << made.error().message;
  const auto done = f.published({*made});
  const auto id   = f.context->lookup(done.set, "lib:far");
  ASSERT_TRUE(id);
  // The id recomputed in the context equals the compiler's.
  const auto there =
      findModuleById(compiler.core, *findModuleDimensions(compiler.core), *id);
  EXPECT_FALSE(there) << "building never publishes in the compiler's core";
  const auto inst = f.instance(done.set, *id);
  EXPECT_EQ(f.callOnce(f.bound(done.set, "lib:far", "g", inst)), 10);
}

TEST(ModuleLifecycleTest, MintingLifecycleCallsAreRefusedUnderAnOpenScope) {
  Lifecycle f;
  auto b     = f.routineModule("lib:a", 1);
  auto scope = f.context->beginScope({});
  ASSERT_TRUE(scope);
  const auto refused = b.finish(*f.context, {});
  ASSERT_FALSE(refused);
  EXPECT_EQ(refused.error().kind, FaultKind::OpenScope);
  const auto set = f.context->moduleSet();
  ASSERT_TRUE(set);
  const auto publish = f.context->publish(std::nullopt, {}, {});
  ASSERT_FALSE(publish);
  EXPECT_EQ(publish.error().kind, FaultKind::OpenScope);
  const auto retire = f.context->retire(*set, ModuleId{});
  ASSERT_FALSE(retire);
  EXPECT_EQ(retire.error().kind, FaultKind::OpenScope);
}

TEST(ModuleLifecycleTest, OneIdHasOneGenerationAndAnEqualPublishIsANoOp) {
  Lifecycle f;
  auto first      = f.routineModule("lib:same", 3);
  const auto made = f.finished(first);
  const auto done = f.published({made});
  auto again      = f.routineModule("lib:same", 3);
  const auto twin = f.finished(again);
  EXPECT_EQ(f.idOf(twin), f.idOf(made));
  const auto redo   = f.published({twin}, done.set);
  std::size_t count = 0;
  for ([[maybe_unused]] const CellRef module :
       rankAfter(f.arena, f.core.home(), f.core.dims().stdlib))
    if (f.arena.textOf(module) == "lib:same") ++count;
  EXPECT_EQ(count, 1U);
  EXPECT_TRUE(f.context->lookup(redo.set, "lib:same"));
}

TEST(ModuleLifecycleTest, RetireUnderALiveDependentWritesNothing) {
  Lifecycle f;
  auto leaf          = f.routineModule("lib:leaf", 1);
  const auto leafMod = f.finished(leaf);
  const auto leafId  = *f.idOf(leafMod);
  const auto first   = f.published({leafMod});
  auto user          = f.routineModule("lib:user", 2);
  ASSERT_TRUE(user.addDependency(leafId, {}));
  const auto userMod = f.finished(user, {.against = first.set});
  const auto userId  = *f.idOf(userMod);
  const auto second  = f.published({userMod}, first.set);

  const auto cells = f.arena.cellCount();
  const auto live  = f.context->retire(second.set, leafId);
  ASSERT_FALSE(live);
  EXPECT_EQ(live.error().kind, FaultKind::DependentsLive);
  const auto *dependent = std::get_if<DependentDetail>(&live.error().detail);
  ASSERT_NE(dependent, nullptr);
  EXPECT_EQ(dependent->dependent, userId);
  EXPECT_EQ(f.arena.cellCount(), cells);

  // Dependents first, then the leaf; the older snapshot still resolves.
  const auto without = f.context->retire(second.set, userId);
  ASSERT_TRUE(without) << without.error().message;
  const auto gone = f.context->retire(*without, leafId);
  ASSERT_TRUE(gone) << gone.error().message;
  EXPECT_FALSE(f.context->lookup(*gone, "lib:leaf"));
  EXPECT_TRUE(f.context->resolve(second.set, "lib:leaf", ExportKey{"f"}));
}

TEST(ModuleLifecycleTest, ADependencyIsInstantiatedFirstAndOncePerRoot) {
  Lifecycle f;
  auto dep        = f.builder("lib:dep");
  const auto code = f.counter();
  const auto def  = dep.addDefinition(code.entry);
  ASSERT_TRUE(def);
  ASSERT_TRUE(dep.addOp(code.entry));
  ASSERT_TRUE(dep.addOp(code.halt));
  ASSERT_TRUE(dep.addExport({.key        = "count",
                             .kind       = SymbolKind::Routine,
                             .definition = *def,
                             .routine    = RoutineDescriptor{
                                    .convention = CallConvention::WingRoutine}}));
  ASSERT_TRUE(dep.addExport(
      {.key        = "init",
       .kind       = SymbolKind::Initializer,
       .definition = *def,
       .routine = RoutineDescriptor{.convention = CallConvention::WingRoutine,
                                    .results    = {ResultPort{}}}}));
  const auto depMod = f.finished(dep);
  const auto depId  = *f.idOf(depMod);
  const auto first  = f.published({depMod});
  auto root         = f.routineModule("lib:root", 1);
  ASSERT_TRUE(root.addDependency(depId, {}));
  const auto rootMod = f.finished(root, {.against = first.set});
  const auto rootId  = *f.idOf(rootMod);
  const auto done    = f.published({rootMod}, first.set);

  const auto a    = f.instance(done.set, rootId);
  const auto b    = f.instance(done.set, rootId);
  const auto depA = f.context->dependencyInstance(a, depId);
  const auto depB = f.context->dependencyInstance(b, depId);
  ASSERT_TRUE(depA) << depA.error().message;
  ASSERT_TRUE(depB);
  const auto countA = f.bound(done.set, "lib:dep", "count", *depA);
  const auto countB = f.bound(done.set, "lib:dep", "count", *depB);
  // Each root's image of the dependency ran its initializer once.
  EXPECT_EQ(f.callOnce(countA), 2);
  EXPECT_EQ(f.callOnce(countA), 3);
  EXPECT_EQ(f.callOnce(countB), 2);

  const auto unloadDep = f.context->unload(*depA);
  ASSERT_FALSE(unloadDep);
  EXPECT_EQ(unloadDep.error().kind, FaultKind::InvalidState);
  const auto drainDep = f.context->drain(*depA);
  ASSERT_FALSE(drainDep);
  EXPECT_EQ(drainDep.error().kind, FaultKind::InvalidState);
  ASSERT_TRUE(f.context->unload(a));
  const auto stale = f.context->dependencyInstance(a, depId);
  ASSERT_FALSE(stale);
  EXPECT_EQ(stale.error().kind, FaultKind::Stale);
  auto scope = f.context->beginScope({});
  ASSERT_TRUE(scope);
  const auto after = f.callIn(*scope, countA);
  ASSERT_TRUE(std::holds_alternative<Failed>(after.outcome));
  EXPECT_EQ(std::get<Failed>(after.outcome).fault.kind, FaultKind::Stale);
}

TEST(ModuleLifecycleTest, AFailingInitializerLeavesNoInstance) {
  Lifecycle f;
  auto b             = f.builder("lib:broken");
  const CellRef fail = f.vm.mintOpcode(OpcodeKind::Fail, "#FAIL");
  const auto def     = b.addDefinition(fail);
  ASSERT_TRUE(def);
  ASSERT_TRUE(b.addOp(fail));
  ASSERT_TRUE(b.addExport(
      {.key        = "init",
       .kind       = SymbolKind::Initializer,
       .definition = *def,
       .routine = RoutineDescriptor{.convention = CallConvention::WingRoutine,
                                    .results    = {ResultPort{}}}}));
  const auto made = f.finished(b);
  const auto id   = *f.idOf(made);
  const auto done = f.published({made});
  const auto inst = f.context->instantiate(done.set, id, {});
  ASSERT_FALSE(inst);
  EXPECT_EQ(inst.error().kind, FaultKind::InitializationFailed);
  ASSERT_TRUE(inst.error().cause);
  EXPECT_EQ(inst.error().cause->kind, FaultKind::NoSolution);
}

TEST(ModuleLifecycleTest, MissingServiceAndUnknownExtensionsRefuseAtFinish) {
  Lifecycle f;
  auto needs = f.routineModule("lib:svc", 1);
  ASSERT_TRUE(needs.addService(
      {.service = "vql.contract-executor", .minVersion = 1, .required = true}));
  const auto missing = needs.finish(*f.context, {});
  ASSERT_FALSE(missing);
  EXPECT_EQ(missing.error().kind, FaultKind::MissingService);

  const ContextBase withExecutor{
      .manifold = nullptr, .reader = nullptr, .setup = [](VortexVM &) {
        return std::vector<ProvidedService>{{"vql.contract-executor", 1}};
      }};
  Lifecycle g{{}, &withExecutor};
  auto served = g.routineModule("lib:svc", 1);
  ASSERT_TRUE(served.addService(
      {.service = "vql.contract-executor", .minVersion = 1, .required = true}));
  EXPECT_TRUE(served.finish(*g.context, {}));

  auto ext = f.routineModule("lib:ext", 1);
  ASSERT_TRUE(ext.addExtension("ext.sandbox", true));
  const auto unknown = ext.finish(*f.context, {});
  ASSERT_FALSE(unknown);
  EXPECT_EQ(unknown.error().kind, FaultKind::Unsupported);
  const auto *detail = std::get_if<ExtensionDetail>(&unknown.error().detail);
  ASSERT_NE(detail, nullptr);
  EXPECT_EQ(detail->id, "ext.sandbox");
}

TEST(ModuleLifecycleTest, AReplaceCycleCollectsTheOldGenerationAndStaysFlat) {
  Lifecycle f;
  std::optional<ModuleSetHandle> set;
  std::optional<std::size_t> settled;
  for (int cycle = 0; cycle < 1'000; ++cycle) {
    auto b          = f.routineModule("lib:hot", cycle);
    const auto made = f.finished(b);
    auto done =
        f.context->publish(set, {&made, 1}, {.replaceExistingPath = true});
    ASSERT_TRUE(done) << done.error().message;
    if (cycle > 0) EXPECT_TRUE(done->oldGenerationCollected) << cycle;
    ASSERT_TRUE(f.context->release(made));
    set = done->set;
    if (cycle == 10) settled = f.arena.cellCount();
  }
  ASSERT_TRUE(settled);
  EXPECT_LE(f.arena.cellCount(), *settled + 64);
  EXPECT_EQ(f.context->retention().declines, 0U);
}

TEST(ModuleLifecycleTest, AHeldSnapshotKeepsTheOldGenerationLive) {
  Lifecycle f;
  auto b1          = f.routineModule("lib:kept", 1);
  const auto m1    = f.finished(b1);
  const auto first = f.published({m1});
  ASSERT_TRUE(f.context->release(m1));
  const auto held = f.context->moduleSet(); // a second snapshot names it
  ASSERT_TRUE(held);
  auto b2       = f.routineModule("lib:kept", 2);
  const auto m2 = f.finished(b2);
  const auto next =
      f.context->publish(first.set, {&m2, 1}, {.replaceExistingPath = true});
  ASSERT_TRUE(next) << next.error().message;
  EXPECT_FALSE(next->oldGenerationCollected);
  EXPECT_TRUE(f.context->resolve(*held, "lib:kept", ExportKey{"f"}));
}

TEST(ModuleLifecycleTest, ACallThatWritesPublishedCodeFailsAndRollsBack) {
  Lifecycle f;
  auto b             = f.builder("lib:data");
  const CellRef text = f.arena.makeCell(std::string_view{"constant"});
  const auto def     = b.addDefinition(text);
  ASSERT_TRUE(def);
  ASSERT_TRUE(b.addExport(
      {.key = "table", .kind = SymbolKind::Data, .definition = *def}));
  const auto made = f.finished(b);
  const auto id   = *f.idOf(made);
  std::ignore     = f.published({made});
  const auto module =
      findModuleById(f.core, *findModuleDimensions(f.core), id).value();
  const auto entry = test_support::exportedEntry(f.core, "lib:data", "table");
  ASSERT_TRUE(entry);

  // A host passes a published cell back to a routine that links next to it.
  const auto insert = f.callable("std:zigzag", "insert");
  ASSERT_TRUE(insert) << insert.error().message;
  const auto target = adopt(*f.context, *entry);
  ASSERT_TRUE(target);
  const auto dim = adopt(*f.context, f.core.dims().step);
  ASSERT_TRUE(dim);
  auto scope = f.context->beginScope({});
  ASSERT_TRUE(scope);
  const auto cells = f.arena.cellCount();
  const auto wrote =
      f.callIn(*scope, *insert,
               {Value{Reference{*target}}, Value{Reference{*dim}},
                Value{std::int64_t{1}}, Value{TextRef{"x"}}});
  const auto *failed = std::get_if<Failed>(&wrote.outcome);
  ASSERT_NE(failed, nullptr);
  EXPECT_EQ(failed->fault.kind, FaultKind::PublishedWrite);
  const auto *detail = std::get_if<WriteDetail>(&failed->fault.detail);
  ASSERT_NE(detail, nullptr);
  EXPECT_EQ(detail->actual, std::optional<std::uint32_t>{0});
  ASSERT_TRUE(failed->fault.blame);
  EXPECT_EQ(failed->fault.blame->module, id);
  // Rolled back: the next read finds the original code and the id holds.
  EXPECT_EQ(f.arena.cellCount(), cells);
  EXPECT_FALSE(f.arena.linked(*entry, f.core.dims().step, DimVector::POS));
  EXPECT_EQ(f.recomputed(module), id);
  // The same routine on a cell that is no module's is fine.
  const auto free = f.context->makeScalar(*scope, Value{TextRef{"mine"}});
  ASSERT_TRUE(free);
  const auto fine = f.callIn(*scope, *insert,
                             {Value{Reference{*free}}, Value{Reference{*dim}},
                              Value{std::int64_t{1}}, Value{TextRef{"y"}}});
  EXPECT_TRUE(std::holds_alternative<Returned>(fine.outcome));
}

TEST(ModuleLifecycleTest, ReadExportCopiesATreeAndReadsALeafByValue) {
  Lifecycle f;
  auto b             = f.builder("lib:tables");
  const CellRef leaf = f.arena.makeScalarCell(std::int64_t{42});
  const CellRef root = f.arena.makeCell(std::string_view{"root"});
  const CellRef kid  = f.arena.makeCell(std::string_view{"kid"});
  ASSERT_TRUE(f.arena.link(root, f.core.dims().step, DimVector::POS, kid));
  const auto leafDef = b.addDefinition(leaf);
  const auto treeDef = b.addDefinition(root);
  ASSERT_TRUE(leafDef && treeDef);
  ASSERT_TRUE(b.addExport(
      {.key = "answer", .kind = SymbolKind::Data, .definition = *leafDef}));
  ASSERT_TRUE(b.addExport(
      {.key = "tree", .kind = SymbolKind::Data, .definition = *treeDef}));
  const auto made = f.finished(b);
  const auto id   = *f.idOf(made);
  const auto done = f.published({made});
  const auto inst = f.instance(done.set, id);
  auto scope      = f.context->beginScope({});
  ASSERT_TRUE(scope);
  const auto answer =
      f.context->resolve(done.set, "lib:tables", ExportKey{"answer"});
  ASSERT_TRUE(answer);
  const auto value = f.context->readExport(*scope, *answer, inst);
  ASSERT_TRUE(value) << value.error().message;
  EXPECT_EQ(std::get<std::int64_t>(value->view()), 42);

  const auto tree =
      f.context->resolve(done.set, "lib:tables", ExportKey{"tree"});
  ASSERT_TRUE(tree);
  const auto before = f.arena.cellCount();
  const auto copy   = f.context->readExport(*scope, *tree, inst);
  ASSERT_TRUE(copy) << copy.error().message;
  EXPECT_EQ(f.arena.cellCount(), before + 2) << "exactly the tree's cells";
  const auto *ref = std::get_if<Reference>(&copy->view());
  ASSERT_NE(ref, nullptr);
  const auto cell = cellOf(*f.context, ref->target);
  ASSERT_TRUE(cell);
  EXPECT_NE(*cell, test_support::exportedEntry(f.core, "lib:tables", "tree"));
  EXPECT_EQ(f.arena.textOf(*cell), "root");
}

TEST(ModuleLifecycleTest, InstantiateAndUnloadCyclesStayFlatInHandlesAndCells) {
  RuntimeLimits limits;
  limits.abiReclaimCells = 1'024;
  Lifecycle f{limits};
  auto b          = f.routineModule("lib:cycle", 2);
  const auto made = f.finished(b);
  const auto id   = *f.idOf(made);
  const auto done = f.published({made});
  ASSERT_TRUE(f.context->release(made));
  std::optional<std::size_t> settled;
  for (int cycle = 0; cycle < 10'000; ++cycle) {
    const auto inst = f.instance(done.set, id);
    const auto call = f.bound(done.set, "lib:cycle", "f", inst);
    ASSERT_EQ(f.callOnce(call), 4) << cycle;
    ASSERT_TRUE(f.context->release(call));
    ASSERT_TRUE(f.context->unload(inst));
    if (cycle == 100) settled = f.arena.cellCount();
  }
  ASSERT_TRUE(settled);
  const auto info = f.context->retention();
  EXPECT_GE(info.collections, 1U);
  EXPECT_EQ(info.declines, 0U);
  EXPECT_LT(f.arena.cellCount(), *settled + 2 * limits.abiReclaimCells);
}

/// A generator over two cells, as a vicon produce is: Choice (alternative:
/// the second produce), then the first; each produce writes a reference into
/// `out` and jumps to the module's own Halt.
struct GeneratorCode {
  CellRef entry, halt, out, first, second, secondProduce;
  std::vector<CellRef> ops;
};
GeneratorCode generator(Lifecycle &f) {
  GeneratorCode g;
  g.out              = f.arena.makeCell();
  g.halt             = f.vm.mintOpcode(OpcodeKind::Halt, "#YIELD_HALT");
  g.first            = f.arena.makeCell(std::string_view{"first"});
  g.second           = f.arena.makeCell(std::string_view{"second"});
  const auto produce = [&](const CellRef cell) {
    const CellRef value   = f.core.makeReference(cell).value();
    const CellRef prod    = f.vm.mintOpcode(OpcodeKind::Value, "#PRODUCE");
    const CellRef suspend = f.vm.mintOpcode(OpcodeKind::Jump, "#SUSPEND");
    f.core.bindInput(prod, g.out);
    f.core.bindInput(prod, f.arena.makeScalarCell(std::int64_t{0}));
    f.core.bindInput(prod, f.arena.makeScalarCell(std::int64_t{-1}));
    f.core.bindInput(prod, value);
    f.core.bindInput(suspend, g.halt);
    EXPECT_TRUE(
        f.arena.link(prod, f.core.dims().spin, DimVector::POS, suspend));
    g.ops.push_back(prod);
    g.ops.push_back(suspend);
    return prod;
  };
  const CellRef a      = produce(g.first);
  g.secondProduce      = produce(g.second);
  const CellRef choice = f.vm.mintOpcode(OpcodeKind::Choice, "#ALT");
  f.core.bindInput(choice, g.secondProduce);
  EXPECT_TRUE(f.arena.link(choice, f.core.dims().spin, DimVector::POS, a));
  g.entry = choice;
  g.ops.push_back(choice);
  g.ops.push_back(g.halt);
  return g;
}

struct StreamModule {
  ModuleSetHandle set;
  InstanceHandle instance;
  CallableHandle gen;
  CallableHandle add;
};
StreamModule streamModule(Lifecycle &f) {
  auto b           = f.builder("lib:gen");
  const auto g     = generator(f);
  const auto add   = f.adder(4);
  const auto entry = b.addDefinition(g.entry);
  const auto halt  = b.addDefinition(g.halt);
  const auto out   = b.addDefinition(g.out);
  const auto adds  = b.addDefinition(add.entry);
  EXPECT_TRUE(entry && halt && out && adds);
  for (const CellRef op : g.ops) EXPECT_TRUE(b.addOp(op));
  EXPECT_TRUE(b.addOp(add.entry));
  EXPECT_TRUE(b.addOp(add.halt));
  EXPECT_TRUE(b.addExport(
      {.key        = "each",
       .kind       = SymbolKind::Generator,
       .definition = *entry,
       .routine    = RoutineDescriptor{
              .convention = CallConvention::WingRoutine,
              .yield      = YieldPoint{.haltOp = *halt, .outCell = *out}}}));
  EXPECT_TRUE(b.addExport({.key        = "plus",
                           .kind       = SymbolKind::Routine,
                           .definition = *adds,
                           .routine    = RoutineDescriptor{
                                  .convention = CallConvention::WingRoutine}}));
  const auto made = f.finished(b);
  const auto id   = *f.idOf(made);
  const auto done = f.published({made});
  const auto inst = f.instance(done.set, id);
  return {done.set, inst, f.bound(done.set, "lib:gen", "each", inst),
          f.bound(done.set, "lib:gen", "plus", inst)};
}

[[nodiscard]] std::string itemText(Lifecycle &f, const StreamPull &pulled) {
  const auto *item = std::get_if<Item>(&pulled.outcome);
  if (item == nullptr || item->values.empty()) return "<none>";
  const auto *ref = std::get_if<Reference>(&item->values[0].view());
  if (ref == nullptr) return "<not a reference>";
  const auto cell = cellOf(*f.context, ref->target);
  return cell ? f.arena.textOf(*cell) : "<stale>";
}

TEST(ModuleStreamTest, AGeneratorYieldsEachItemThenEndAndEndRepeats) {
  Lifecycle f;
  const auto m = streamModule(f);
  auto scope   = f.context->beginScope({});
  ASSERT_TRUE(scope);
  const auto cells    = f.arena.cellCount();
  const auto open     = f.callIn(*scope, m.gen);
  const auto *yielded = std::get_if<Yielded>(&open.outcome);
  ASSERT_NE(yielded, nullptr);
  EXPECT_EQ(f.arena.cellCount(), cells) << "invoke runs nothing";
  const auto one = f.context->pull(yielded->stream, {});
  EXPECT_EQ(itemText(f, one), "first");
  const auto *firstItem = std::get_if<Item>(&one.outcome);
  ASSERT_NE(firstItem, nullptr);
  const auto firstRef = std::get<Reference>(firstItem->values[0].view()).target;
  const auto two      = f.context->pull(yielded->stream, {});
  EXPECT_EQ(itemText(f, two), "second");
  // The previous item's reference ended with the pull.
  const auto stale = cellOf(*f.context, firstRef);
  ASSERT_FALSE(stale);
  EXPECT_EQ(stale.error().kind, FaultKind::Stale);
  EXPECT_TRUE(std::holds_alternative<End>(
      f.context->pull(yielded->stream, {}).outcome));
  EXPECT_TRUE(std::holds_alternative<End>(
      f.context->pull(yielded->stream, {}).outcome));
  EXPECT_TRUE(f.context->close(yielded->stream, CloseMode::Abandon));
  const auto again = f.context->close(yielded->stream, CloseMode::Abandon);
  ASSERT_FALSE(again);
  EXPECT_EQ(again.error().kind, FaultKind::InvalidHandle);
  // Open, pull to End, close, and open another in one scope.
  const auto reopened = f.callIn(*scope, m.gen);
  ASSERT_TRUE(std::holds_alternative<Yielded>(reopened.outcome));
  EXPECT_TRUE(f.context->close(std::get<Yielded>(reopened.outcome).stream,
                               CloseMode::Commit));
}

TEST(ModuleStreamTest, AnOpenActivationRefusesTheInstancesOtherImageCalls) {
  Lifecycle f;
  const auto m = streamModule(f);
  auto scope   = f.context->beginScope({});
  ASSERT_TRUE(scope);
  const auto open = f.callIn(*scope, m.gen);
  ASSERT_TRUE(std::holds_alternative<Yielded>(open.outcome));
  const auto stream = std::get<Yielded>(open.outcome).stream;
  ASSERT_TRUE(
      std::holds_alternative<Item>(f.context->pull(stream, {}).outcome));
  // A nested scope above the stream can call, but not the same image.
  auto nested = f.context->beginScope({});
  ASSERT_TRUE(nested);
  const auto refused = f.callIn(*nested, m.add);
  ASSERT_TRUE(std::holds_alternative<Failed>(refused.outcome));
  EXPECT_EQ(refusalOf(std::get<Failed>(refused.outcome).fault),
            RefusalReason::ActivationOpen);
  // Commit above an open stream is refused and changes nothing.
  const auto commit = nested->end(ScopeEnd::Commit);
  ASSERT_FALSE(commit);
  EXPECT_EQ(refusalOf(commit.error()), RefusalReason::CommitAboveStream);
  EXPECT_TRUE(nested->end(ScopeEnd::Rollback));
  // The outer scope is not innermost while the stream is open.
  const auto blocked = f.callIn(*scope, m.add);
  ASSERT_TRUE(std::holds_alternative<Failed>(blocked.outcome));
  EXPECT_EQ(std::get<Failed>(blocked.outcome).fault.kind,
            FaultKind::NotInnermost);
  EXPECT_TRUE(f.context->close(stream, CloseMode::Commit));
  EXPECT_EQ(f.intOf(f.callIn(*scope, m.add)), 8);
}

TEST(ModuleStreamTest, TwoStreamsInOneContextCannotInterleave) {
  Lifecycle f;
  const auto m = streamModule(f);
  // A second instance, so the two streams are over different images.
  const auto id    = *f.context->lookup(m.set, "lib:gen");
  const auto other = f.instance(m.set, id);
  const auto gen2  = f.bound(m.set, "lib:gen", "each", other);
  auto scope       = f.context->beginScope({});
  ASSERT_TRUE(scope);
  const auto a = std::get<Yielded>(f.callIn(*scope, m.gen).outcome).stream;
  auto inner   = f.context->beginScope({});
  ASSERT_TRUE(inner);
  const auto b = std::get<Yielded>(f.callIn(*inner, gen2).outcome).stream;
  const auto interleaved = f.context->pull(a, {});
  ASSERT_TRUE(std::holds_alternative<Failed>(interleaved.outcome));
  EXPECT_EQ(std::get<Failed>(interleaved.outcome).fault.kind,
            FaultKind::NotInnermost);
  EXPECT_EQ(itemText(f, f.context->pull(b, {})), "first");
  // Ending the outer scope closes everything above it, innermost first.
  EXPECT_TRUE(scope->end(ScopeEnd::Rollback));
  EXPECT_EQ(f.vm.choiceDepth(), 0U);
  const auto closed = f.context->close(a, CloseMode::Abandon);
  ASSERT_FALSE(closed);
}

} // namespace
} // namespace zigzag::vortex::abi
