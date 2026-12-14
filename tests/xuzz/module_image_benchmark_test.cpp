/**
 * @file module_image_benchmark_test.cpp
 * @brief The image gate of the module ABI (vortex-module-abi.md §7.10,
 *        U-Q19): instantiate, run and unload an image-class module of 10,000
 *        and of 200,000 cells, with a one-export image and with an image of
 *        the whole module, and report each term of the price separately.
 *
 * The large module is 199,900 chain cells, the largest that fits the
 * default closure bound with its records. Both regimes are measured: a
 * generation built in the context (checks 1, 3 and 5) and one promoted into a
 * store that a context mounts as its base (checks 1, 2 and 4), with the
 * collection trigger's cost while several large images are live. The pass
 * lines are the owner's, so nothing fails on time. Check (1), the cell count
 * an image mints, is exact and is asserted.
 */
#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "../support/vortex_abi_fixture.hpp"
#include "common/xanadu/store.hpp"
#include "common/xanadu/vortex/module_builder.hpp"
#include "common/xanadu/vortex/module_descriptor.hpp"
#include "common/xanadu/vortex/module_identity.hpp"
#include "common/xanadu/vortex/module_loader.hpp"
#include "common/xanadu/vortex/module_promotion.hpp"
#include "common/xanadu/vortex/module_runtime.hpp"
#include "common/xanadu/zigzag/cell_views.hpp"

namespace zigzag::vortex::abi {
namespace {

using Clock = std::chrono::steady_clock;

[[nodiscard]] double millis(const Clock::duration d) {
  return std::chrono::duration<double, std::milli>(d).count();
}

template <class Run> double medianMillis(const int runs, Run &&run) {
  std::vector<double> samples;
  for (int i = 0; i < runs; ++i) {
    const auto start = Clock::now();
    run();
    samples.push_back(millis(Clock::now() - start));
  }
  std::ranges::sort(samples);
  return samples[samples.size() / 2];
}

struct ImageBench : test_support::AbiFixture {
  explicit ImageBench(
      const RuntimeLimits &limits = {.moduleMaxClosureCells = 250'000,
                                     .callMaxCells          = 4'000'000})
      : AbiFixture(limits) {}

  struct Published {
    ModuleSetHandle set;
    ModuleId id;
    CellRef module{noCell};
  };

  /// A module whose Routine `f` is an Add over a cell and a Halt, beside a
  /// chain of @p cells scalars. With @p wholeImage the Add reads the chain's
  /// head, so the image holds the chain; otherwise the chain is a Data
  /// export, which no image copies.
  Published build(const std::string &path, const std::size_t cells,
                  const bool wholeImage) {
    auto b           = ModuleBuilder::create(core, path, "1").value();
    const CellRef hd = arena.makeScalarCell(std::int64_t{1});
    CellRef previous = hd;
    for (std::size_t i = 1; i < cells; ++i) {
      const CellRef cell =
          arena.makeScalarCell(static_cast<std::int64_t>(i % 1000));
      EXPECT_TRUE(arena.link(previous, core.dims().step, DimVector::POS, cell));
      previous = cell;
    }
    const CellRef value =
        wholeImage ? hd : arena.makeScalarCell(std::int64_t{7});
    const CellRef out  = arena.makeCell();
    const CellRef add  = vm.mintOpcode(OpcodeKind::Add, "#ADD");
    const CellRef halt = vm.mintOpcode(OpcodeKind::Halt, "#HALT");
    core.bindInput(add, value);
    core.bindInput(add, value);
    core.bindOutput(add, out);
    EXPECT_TRUE(arena.link(add, core.dims().spin, DimVector::POS, halt));
    const auto def = b.addDefinition(add).value();
    EXPECT_TRUE(b.addOp(add));
    EXPECT_TRUE(b.addOp(halt));
    EXPECT_TRUE(b.addExport({.key        = std::string{"f"},
                             .kind       = SymbolKind::Routine,
                             .definition = def,
                             .routine    = RoutineDescriptor{
                                    .convention = CallConvention::WingRoutine}}));
    if (!wholeImage)
      EXPECT_TRUE(b.addExport({.key        = std::string{"data"},
                               .kind       = SymbolKind::Data,
                               .definition = b.addDefinition(hd).value()}));
    return publish(b, path);
  }

  /// A module whose Routine `f` is a chain of @p writes Adds, each writing a
  /// cell that exists before the call, then a Halt (U-Q19 check 5).
  Published writer(const std::string &path, const std::size_t writes) {
    auto b            = ModuleBuilder::create(core, path, "1").value();
    const CellRef one = arena.makeScalarCell(std::int64_t{1});
    std::optional<CellRef> first, previous;
    for (std::size_t i = 0; i < writes; ++i) {
      const CellRef out = arena.makeScalarCell(std::int64_t{0});
      const CellRef add = vm.mintOpcode(OpcodeKind::Add, "#ADD");
      core.bindInput(add, one);
      core.bindInput(add, one);
      core.bindOutput(add, out);
      EXPECT_TRUE(b.addOp(add));
      if (previous)
        EXPECT_TRUE(
            arena.link(*previous, core.dims().spin, DimVector::POS, add));
      if (!first) first = add;
      previous = add;
    }
    const CellRef halt = vm.mintOpcode(OpcodeKind::Halt, "#HALT");
    EXPECT_TRUE(arena.link(*previous, core.dims().spin, DimVector::POS, halt));
    EXPECT_TRUE(b.addOp(halt));
    const auto def = b.addDefinition(*first).value();
    EXPECT_TRUE(b.addExport({.key        = std::string{"f"},
                             .kind       = SymbolKind::Routine,
                             .definition = def,
                             .routine    = RoutineDescriptor{
                                    .convention = CallConvention::WingRoutine}}));
    return publish(b, path);
  }

  Published publish(ModuleBuilder &b, const std::string &path) {
    const auto made = b.finish(*context, {});
    EXPECT_TRUE(made) << made.error().message;
    const std::vector<ModuleHandle> modules{*made};
    const auto done = context->publish(std::nullopt, modules, {});
    EXPECT_TRUE(done) << done.error().message;
    const auto id = context->lookup(done->set, path).value();
    const auto module =
        findModuleById(core, findModuleDimensions(core).value(), id).value();
    return {.set = done->set, .id = id, .module = module};
  }
};

void measure(const std::size_t cells, const bool wholeImage, const int runs) {
  ImageBench f;
  const std::string path =
      "bench:img" + std::to_string(cells) + (wholeImage ? "w" : "o");
  const auto mod        = f.build(path, cells, wholeImage);
  const auto dimensions = dimensionRank(f.core);
  const ClosureWalkRequest request{.module     = mod.module,
                                   .home       = f.core.home(),
                                   .dimensions = dimensions,
                                   .maxCells   = 250'000};
  std::size_t digestCells = 0;
  const double walk       = medianMillis(runs, [&] {
    const auto closure = walkModuleClosure(f.arena, nullptr, request);
    ASSERT_TRUE(closure) << closure.error().message;
    digestCells = closure->digestSet.size();
  });
  const auto symbol =
      resolveExport(f.core, findModuleDimensions(f.core).value(), mod.module,
                    ExportKey{std::string{"f"}})
          .value();
  const std::vector<CellRef> roots{symbol};
  std::vector<CellRef> image;
  const double partial = medianMillis(runs, [&] {
    auto walked = walkPartialClosure(f.arena, nullptr, request, roots);
    ASSERT_TRUE(walked) << walked.error().message;
    image = std::move(*walked);
  });
  std::vector<CellRef> order{mod.module};
  order.insert(order.end(), image.begin(), image.end());
  // B: importCells over the same S_img alone (U-Q19).
  const double baseline = medianMillis(runs, [&] {
    const auto imported = importCells(f.core, f.arena, nullptr,
                                      {.order           = order,
                                       .dimensions      = dimensions,
                                       .sourceHome      = f.core.home(),
                                       .skipSymbolLinks = true});
    ASSERT_TRUE(imported) << imported.error().fault.message;
  });

  std::vector<double> instantiateTimes;
  std::size_t minted = 0;
  double run         = 0;
  for (int i = 0; i < std::max(3, runs / 5); ++i) {
    const auto before = f.arena.cellCount();
    const auto start  = Clock::now();
    const auto inst   = f.context->instantiate(mod.set, mod.id, {});
    instantiateTimes.push_back(millis(Clock::now() - start));
    ASSERT_TRUE(inst) << inst.error().message;
    minted = f.arena.cellCount() - before;
    auto sym =
        f.context->resolve(mod.set, path, ExportKey{std::string{"f"}}).value();
    auto callee         = f.context->bind(sym, *inst).value();
    auto scope          = f.context->beginScope({}).value();
    const auto runStart = Clock::now();
    const auto done     = f.context->invoke(scope, CallRequest{.callee     = callee,
                                                               .positional = {},
                                                               .named      = {},
                                                               .budget     = {},
                                                               .cancellation = {}});
    run                 = millis(Clock::now() - runStart);
    EXPECT_TRUE(std::holds_alternative<Returned>(done.outcome));
    ASSERT_TRUE(scope.end(ScopeEnd::Commit));
    std::ignore = f.context->release(callee);
    std::ignore = f.context->release(sym);
    ASSERT_TRUE(f.context->unload(*inst));
  }
  std::ranges::sort(instantiateTimes);
  const double instantiate = instantiateTimes[instantiateTimes.size() / 2];
  std::printf("[image-gate] cells=%zu image=%s S=%zu S_img=%zu minted=%zu "
              "digest_walk_ms=%.3f partial_walk_ms=%.3f importCells_B_ms=%.3f "
              "instantiate_ms=%.3f run_ms=%.3f check1=%s check3=%s "
              "(instantiate/(walk+2B)=%.2f)\n",
              cells, wholeImage ? "whole" : "one-export", digestCells,
              image.size(), minted, walk, partial, baseline, instantiate, run,
              minted == image.size() + 1 ? "pass" : "FAIL",
              instantiate <= walk + 2 * baseline ? "pass" : "fail",
              instantiate / (walk + 2 * baseline));
  // Check (1) is exact: the image is S_img plus its module cell.
  EXPECT_EQ(minted, image.size() + 1);
}

TEST(ModuleImageBenchmarkTest, TenThousandCellsOneExportImage) {
  measure(10'000, false, 50);
}
TEST(ModuleImageBenchmarkTest, TenThousandCellsWholeModuleImage) {
  measure(10'000, true, 50);
}
// The closure of a module must stay within `vortex.module.max_closure_cells`
// (200,000 by default), which ModuleBuilder::build applies, so the large
// module is the largest chain that fits with its records.
constexpr std::size_t kLarge = 199'900;
TEST(ModuleImageBenchmarkTest, TwoHundredThousandCellsOneExportImage) {
  measure(kLarge, false, 5);
}
TEST(ModuleImageBenchmarkTest, TwoHundredThousandCellsWholeModuleImage) {
  measure(kLarge, true, 5);
}

/// The base-resident regime: the module promoted into a store, which a
/// fresh context mounts as its base. The context's own installer modules
/// follow the base's module on the rank, so its tail module cell is a shadow
/// and the first instantiate builds the per-base ranges; the shadow lies
/// outside S, so no instantiate walks.
void measureBaseResident(const std::size_t cells, const bool wholeImage,
                         const int runs) {
  const RuntimeLimits limits{.moduleMaxClosureCells = 250'000,
                             .callMaxCells          = 4'000'000};
  const std::string path =
      "bench:base" + std::to_string(cells) + (wholeImage ? "w" : "o");
  xanadu::Store store;
  {
    ImageBench author;
    const auto mod = author.build(path, cells, wholeImage);
    const auto exported =
        exportModule(author.core, mod.module, store,
                     {.maxClosureCells = limits.moduleMaxClosureCells});
    ASSERT_TRUE(exported) << exported.error().message;
  }
  const Manifold base = store.rebuildManifold(store.primaryCurrentVersion());
  const ContextBase contextBase{
      .manifold = &base, .reader = &store, .setup = {}};
  const auto module     = storeModuleRank(base, store).front();
  const auto dimensions = storeDimensionList(base);
  const ClosureWalkRequest request{.module     = module,
                                   .home       = base.home(),
                                   .dimensions = dimensions,
                                   .maxCells   = limits.moduleMaxClosureCells};
  // One closure walk of the base's one module, alone: what check (4) is
  // measured against.
  ModuleId id;
  const double walk  = medianMillis(runs, [&] {
    const auto closure = walkModuleClosure(base, store, request);
    ASSERT_TRUE(closure) << closure.error().message;
    id = closure->id;
  });
  const auto symbols = base.dimensionNamed("d.symbols", store);
  ASSERT_TRUE(symbols);
  std::vector<CellRef> roots;
  for (const CellRef symbol : rankAfter(base, module, *symbols))
    if (base.textOf(symbol, store) == "f") roots.push_back(symbol);
  ASSERT_EQ(roots.size(), 1U);
  const auto image = walkPartialClosure(base, store, request, roots);
  ASSERT_TRUE(image) << image.error().message;
  std::vector<CellRef> order{module};
  order.insert(order.end(), image->begin(), image->end());

  auto runtime = Runtime::create({.limits = limits});
  ASSERT_TRUE(runtime);
  auto context = (*runtime)->createContext({.base = &contextBase});
  ASSERT_TRUE(context) << context.error().message;
  // B: importCells over the same S_img from the base, alone, each run into
  // a fresh arena over the base so the context does not keep the copies.
  std::vector<double> imports;
  for (int i = 0; i < runs; ++i) {
    ArenaManifold scratch(&base, store);
    VortexCore scratchCore(scratch);
    const auto start    = Clock::now();
    const auto imported = importCells(scratchCore, base, store,
                                      {.order           = order,
                                       .dimensions      = dimensions,
                                       .sourceHome      = base.home(),
                                       .skipSymbolLinks = true});
    imports.push_back(millis(Clock::now() - start));
    ASSERT_TRUE(imported) << imported.error().fault.message;
  }
  std::ranges::sort(imports);
  const double baseline = imports[imports.size() / 2];
  const auto set        = (*context)->moduleSet();
  ASSERT_TRUE(set);
  ASSERT_EQ((*context)->lookup(*set, path).value(), id);
  ASSERT_FALSE(workerOf(**context).arena.shadowOrder().empty())
      << "the context's modules follow the base's on the rank";
  const auto once = [&] {
    const auto before = workerOf(**context).arena.cellCount();
    const auto start  = Clock::now();
    const auto inst   = (*context)->instantiate(*set, id, {});
    const double took = millis(Clock::now() - start);
    EXPECT_TRUE(inst) << inst.error().message;
    const auto minted = workerOf(**context).arena.cellCount() - before;
    EXPECT_TRUE((*context)->unload(*inst));
    return std::pair{took, minted};
  };
  const auto [first, firstMinted] = once();
  std::vector<double> next;
  std::size_t minted = firstMinted;
  for (int i = 0; i < std::max(3, runs / 5); ++i) {
    const auto [took, made] = once();
    next.push_back(took);
    minted = made;
  }
  std::ranges::sort(next);
  const double later  = next[next.size() / 2];
  const double ranges = std::max(0.0, first - later);
  std::printf("[image-gate] base-resident cells=%zu image=%s S_img=%zu "
              "minted=%zu walk_ms=%.3f importCells_B_ms=%.3f "
              "first_instantiate_ms=%.3f instantiate_ms=%.3f "
              "ranges_ms=%.3f check1=%s check2=%s (instantiate/2B=%.2f) "
              "check4=%s (ranges/1.5walk=%.2f)\n",
              cells, wholeImage ? "whole" : "one-export", image->size(), minted,
              walk, baseline, first, later, ranges,
              minted == image->size() + 1 ? "pass" : "FAIL",
              later <= 2 * baseline ? "pass" : "fail", later / (2 * baseline),
              ranges <= 1.5 * walk ? "pass" : "fail", ranges / (1.5 * walk));
  EXPECT_EQ(firstMinted, image->size() + 1);
  EXPECT_EQ(minted, image->size() + 1);
}

TEST(ModuleImageBenchmarkTest, BaseResidentTenThousandCellsOneExportImage) {
  measureBaseResident(10'000, false, 50);
}
TEST(ModuleImageBenchmarkTest, BaseResidentTenThousandCellsWholeModuleImage) {
  measureBaseResident(10'000, true, 50);
}
// The large base-resident cases promote 199,900 cells into the base store
// first, which takes about six minutes (promote's cost grows faster than its
// closure: 0.33 seconds at 10,000 cells), so they run on request with
// --gtest_also_run_disabled_tests. Their numbers are in §7.10.
TEST(ModuleImageBenchmarkTest,
     DISABLED_BaseResidentTwoHundredThousandCellsOneExport) {
  measureBaseResident(kLarge, false, 5);
}
TEST(ModuleImageBenchmarkTest,
     DISABLED_BaseResidentTwoHundredThousandCellsWhole) {
  measureBaseResident(kLarge, true, 5);
}

// The collection trigger's cost with large images live (§7.10): each live
// whole-module image of 10,000 cells is kept, so the trigger rises by it and
// a collection keeps it. publish collects first, so the publication of a
// small module with one to four images live prices one collection each.
TEST(ModuleImageBenchmarkTest, CollectionTriggerCostWithLargeImagesLive) {
  ImageBench f;
  const auto mod = f.build("bench:collect", 10'000, true);
  std::vector<InstanceHandle> live;
  for (int images = 1; images <= 4; ++images) {
    const auto made = f.context->instantiate(mod.set, mod.id, {});
    ASSERT_TRUE(made) << made.error().message;
    live.push_back(*made);
    std::vector<double> samples;
    const auto before = f.context->retention().collections;
    for (int run = 0; run < 11; ++run) {
      auto b = ModuleBuilder::create(f.core,
                                     "bench:small" + std::to_string(images) +
                                         "_" + std::to_string(run),
                                     "1")
                   .value();
      const CellRef value = f.arena.makeScalarCell(
          static_cast<std::int64_t>(1000 * images + run));
      const CellRef out  = f.arena.makeCell();
      const CellRef add  = f.vm.mintOpcode(OpcodeKind::Add, "#ADD");
      const CellRef halt = f.vm.mintOpcode(OpcodeKind::Halt, "#HALT");
      f.core.bindInput(add, value);
      f.core.bindInput(add, value);
      f.core.bindOutput(add, out);
      ASSERT_TRUE(f.arena.link(add, f.core.dims().spin, DimVector::POS, halt));
      const auto def = b.addDefinition(add).value();
      ASSERT_TRUE(b.addOp(add));
      ASSERT_TRUE(b.addOp(halt));
      ASSERT_TRUE(b.addExport(
          {.key        = std::string{"f"},
           .kind       = SymbolKind::Routine,
           .definition = def,
           .routine =
               RoutineDescriptor{.convention = CallConvention::WingRoutine}}));
      const auto finished = b.finish(*f.context, {});
      ASSERT_TRUE(finished) << finished.error().message;
      const std::vector<ModuleHandle> modules{*finished};
      const auto start = Clock::now();
      const auto done  = f.context->publish(std::nullopt, modules, {});
      samples.push_back(millis(Clock::now() - start));
      ASSERT_TRUE(done) << done.error().message;
      std::ignore = f.context->release(*finished);
      std::ignore = f.context->release(done->set);
    }
    std::ranges::sort(samples);
    const auto info = f.context->retention();
    std::printf("[image-gate] collection: live_images=%zu cells=%u "
                "trigger=%u collections=%llu declines=%llu "
                "publish_with_collection_ms=%.3f\n",
                live.size(), info.cells, info.trigger,
                static_cast<unsigned long long>(info.collections - before),
                static_cast<unsigned long long>(info.declines),
                samples[samples.size() / 2]);
    EXPECT_GT(info.collections, before);
  }
  for (const auto instance : live) ASSERT_TRUE(f.context->unload(instance));
}

// U-Q19 check (5): what the trail copy adds to a call that writes 100 cells
// that exist before it, measured on the image's own entry run bare and under
// a mark, the one difference being the trail's copy-on-write.
TEST(ModuleImageBenchmarkTest, TrailCopyOfACallThatWritesAHundredCells) {
  ImageBench f;
  const auto mod  = f.writer("bench:writer", 100);
  const auto inst = f.context->instantiate(mod.set, mod.id, {});
  ASSERT_TRUE(inst) << inst.error().message;
  const auto image = imageModule(*f.context, *inst);
  ASSERT_TRUE(image) << image.error().message;
  const auto symbol = rankAfter(f.arena, *image, f.core.dims().symbols).begin();
  const auto entry  = exportEntry(f.core, *symbol);
  ASSERT_TRUE(entry);
  const CellRef cursor = f.vm.spawnCursor(*entry, "bench");
  const auto once      = [&] {
    f.vm.setCursorOpcode(cursor, *entry);
    ASSERT_TRUE(f.vm.run(cursor, 10'000).success);
  };
  constexpr int kRuns = 201;
  const double bare   = medianMillis(kRuns, once);
  const double marked = medianMillis(kRuns, [&] {
    const auto mark = f.arena.mark();
    once();
    ASSERT_TRUE(f.arena.discard(mark));
  });
  auto sym =
      f.context->resolve(mod.set, "bench:writer", ExportKey{std::string{"f"}})
          .value();
  auto callee      = f.context->bind(sym, *inst).value();
  const double abi = medianMillis(kRuns, [&] {
    auto scope      = f.context->beginScope({}).value();
    const auto done = f.context->invoke(scope, CallRequest{.callee     = callee,
                                                           .positional = {},
                                                           .named      = {},
                                                           .budget     = {},
                                                           .cancellation = {}});
    ASSERT_TRUE(std::holds_alternative<Returned>(done.outcome));
    ASSERT_TRUE(scope.end(ScopeEnd::Commit));
  });
  std::printf("[image-gate] trail: bare_run_us=%.2f under_mark_us=%.2f "
              "trail_adds=%.1f%% abi_call_us=%.2f check5=%s\n",
              bare * 1000, marked * 1000, 100.0 * (marked - bare) / bare,
              abi * 1000, marked <= 1.25 * bare ? "pass" : "fail");
}

} // namespace
} // namespace zigzag::vortex::abi
