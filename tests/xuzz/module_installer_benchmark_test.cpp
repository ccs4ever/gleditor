// Worker-start gate of the module ABI (vortex-module-abi.md §7.10): the time
// to construct a WorkerContext, whose VortexStdLib installs the core modules,
// the arena cells it holds afterwards, the cells the installer writes against
// the formula's installer terms, the cells the lazy tables add, and the time
// registerProgramOps takes over the op enumerations. Reports numbers; the
// worker-start bound is judged against the baseline recorded in the design,
// so nothing here fails on time.
#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <memory>
#include <vector>

#include "common/ui/vortex_stdlib_ui.hpp"
#include "common/xanadu/vortex/module_builder.hpp"
#include "common/xanadu/vortex/module_descriptor.hpp"
#include "common/xanadu/vortex/module_loader.hpp"
#include "common/xanadu/vortex/worker_context.hpp"
#include "common/xanadu/zigzag/cell_views.hpp"
#include "xuzz/xuzz_stdlib.hpp"

namespace zigzag::vortex {
namespace {

namespace abi = zigzag::vortex::abi;
using Clock   = std::chrono::steady_clock;

[[nodiscard]] double micros(const Clock::duration d) {
  return std::chrono::duration<double, std::micro>(d).count();
}

[[nodiscard]] double median(std::vector<double> samples) {
  std::ranges::sort(samples);
  return samples[samples.size() / 2];
}

TEST(ModuleInstallerBenchmarkTest, WorkerStart) {
  constexpr int kRuns = 101;
  std::vector<double> times;
  std::size_t cells = 0;
  for (int i = 0; i < kRuns; ++i) {
    const auto start = Clock::now();
    auto worker      = std::make_unique<WorkerContext>();
    times.push_back(micros(Clock::now() - start));
    cells = worker->arena.cellCount();
  }
  std::ranges::sort(times);
  std::printf("[worker-start] median_us=%.1f p10_us=%.1f p90_us=%.1f "
              "cells=%zu\n",
              times[kRuns / 2], times[kRuns / 10], times[kRuns * 9 / 10],
              cells);
  EXPECT_GT(cells, 0U);

  // The same modules the core stdlib installed before the UI and
  // application catalogs left it: the like-for-like comparison.
  times.clear();
  for (int i = 0; i < kRuns; ++i) {
    const auto start = Clock::now();
    auto worker      = std::make_unique<WorkerContext>();
    installUiModules(worker->stdlib);
    xuzz::installXuzzModules(worker->stdlib);
    times.push_back(micros(Clock::now() - start));
    cells = worker->arena.cellCount();
  }
  std::ranges::sort(times);
  std::printf("[worker-start+catalogs] median_us=%.1f p10_us=%.1f "
              "p90_us=%.1f cells=%zu\n",
              times[kRuns / 2], times[kRuns / 10], times[kRuns * 9 / 10],
              cells);
}

/// The installer terms of §7.10's formula for one installed module, read
/// back from its records: the module cell and its five header rows, one
/// symbol and one kind row per export, the reference cell of an export whose
/// entry is shared, and the signature cells.
struct InstallerTerms {
  std::size_t exports{0};
  std::size_t signatureCells{0};
  std::size_t sharedReferences{0};
  [[nodiscard]] std::size_t total() const {
    return 1 + 5 + 2 * exports + sharedReferences + signatureCells;
  }
};

InstallerTerms termsOf(const WorkerContext &worker, const CellRef module) {
  const auto &core  = worker.core;
  const auto &arena = worker.arena;
  const auto dims   = abi::findModuleDimensions(core).value();
  InstallerTerms terms;
  const auto chainLength = [&](const CellRef owner, const abi::ModuleDim dim) {
    return abi::recordChain(arena, owner, dims[dim], core.dims().step).size();
  };
  for (const CellRef symbol : rankAfter(arena, module, core.dims().symbols)) {
    ++terms.exports;
    if (const auto entry =
            arena.linked(symbol, core.dims().values, DimVector::POS);
        entry && arena.valueKindOf(*entry) == xanadu::ValueKind::OpHandle)
      ++terms.sharedReferences;
    const auto record =
        arena.linked(symbol, dims[abi::ModuleDim::Signature], DimVector::POS);
    if (!record) continue;
    // The record, its convention and named-actuals rows, three cells a
    // formal (name, class, presence) and three a result port.
    terms.signatureCells += 3 +
                            3 * chainLength(*record, abi::ModuleDim::Param) +
                            3 * chainLength(*record, abi::ModuleDim::Result);
  }
  return terms;
}

// The cells install() writes equal the formula's installer terms exactly,
// for an export of each shape the installer writes (§7.10).
TEST(ModuleInstallerBenchmarkTest,
     InstalledCellsEqualTheFormulasInstallerTerms) {
  WorkerContext worker;
  auto &core    = worker.core;
  auto &arena   = worker.arena;
  auto &lib     = worker.stdlib;
  const auto id = abi::ModuleId::fromHex(std::string(64, 'b')).value();
  auto installer =
      abi::ModuleInstaller::create(lib, "test:shapes", "1", id).value();
  // A host routine with two formals and a result; a wing routine whose
  // wings are its parameters; one whose parameters reach past its entry; a
  // data cell exported twice (one reference cell per export).
  const CellRef in0 = arena.makeCell(), in1 = arena.makeCell();
  const CellRef out  = arena.makeCell();
  const CellRef host = lib.mintAcknowledgement("#TEST_HOST");
  core.bindInput(host, in0);
  core.bindInput(host, in1);
  core.bindOutput(host, out);
  lib.registerWingRoutine(host, {in0, in1}, {out});
  const CellRef wing    = worker.vm.mintOpcode(OpcodeKind::Nop, "#TEST_WING");
  const CellRef wingOut = arena.makeCell();
  core.bindOutput(wing, wingOut);
  lib.registerWingRoutine(wing, {}, {wingOut});
  const CellRef far = worker.vm.mintOpcode(OpcodeKind::Nop, "#TEST_FAR");
  lib.registerWingRoutine(far, {arena.makeCell()}, {arena.makeCell()});
  const CellRef data = arena.makeCell("data");
  ASSERT_TRUE(installer.addExport("host", host));
  ASSERT_TRUE(installer.addExport("wing", wing));
  ASSERT_TRUE(installer.addExport("far", far));
  ASSERT_TRUE(installer.addExport("data", data));
  ASSERT_TRUE(installer.addExport("data2", data));
  const auto before = arena.cellCount();
  const auto module = installer.install();
  ASSERT_TRUE(module) << module.error().message;
  const auto written = arena.cellCount() - before;
  const auto terms   = termsOf(worker, *module);
  std::printf("[installer-terms] exports=%zu signature_cells=%zu "
              "shared_refs=%zu formula=%zu written=%zu\n",
              terms.exports, terms.signatureCells, terms.sharedReferences,
              terms.total(), written);
  EXPECT_EQ(written, terms.total());
  // The host routine is read from its wings (form B); "far" stores its
  // signature (one formal, one result).
  EXPECT_EQ(terms.signatureCells, 3U + 3U + 3U);
  EXPECT_EQ(terms.sharedReferences, 2U);
}

// What the core catalog, the UI catalog and the application catalog cost at
// start, module by module, and what the lazy tables add at the first export.
TEST(ModuleInstallerBenchmarkTest, CatalogCellsAndLazyTables) {
  WorkerContext worker;
  installUiModules(worker.stdlib);
  xuzz::installXuzzModules(worker.stdlib);
  const auto dims            = abi::findModuleDimensions(worker.core).value();
  std::size_t installerCells = 0, exports = 0, lazyCells = 0;
  std::vector<CellRef> ops;
  for (const CellRef module :
       rankAfter(worker.arena, worker.core.home(), worker.core.dims().stdlib)) {
    const auto terms = termsOf(worker, module);
    installerCells += terms.total();
    exports += terms.exports;
    const auto before = worker.arena.cellCount();
    ASSERT_TRUE(abi::materializeInstallerTables(worker.stdlib, module));
    const auto added = worker.arena.cellCount() - before;
    lazyCells += added;
    const auto definitions =
        abi::recordChain(worker.arena, module, dims[abi::ModuleDim::Definition],
                         worker.core.dims().step)
            .size();
    std::size_t moduleOps = 0;
    if (const auto record = worker.arena.linked(
            module, dims[abi::ModuleDim::Ops], DimVector::POS))
      if (const auto head = worker.arena.linked(
              *record, worker.core.dims().values, DimVector::POS))
        for (const CellRef member :
             rank(worker.arena, *head, worker.core.dims().step)) {
          ++moduleOps;
          ops.push_back(worker.arena.handleTarget(member).value());
        }
    std::printf("[catalog] %s exports=%zu signature_cells=%zu "
                "installer_cells=%zu lazy_cells=%zu (n_def=%zu n_op=%zu)\n",
                worker.arena.textOf(module).c_str(), terms.exports,
                terms.signatureCells, terms.total(), added, definitions,
                moduleOps);
    // n_def + n_op reference cells, and the ops record that holds them.
    EXPECT_EQ(added, definitions + moduleOps + (moduleOps > 0 ? 1 : 0));
  }
  std::vector<double> times;
  for (int i = 0; i < 51; ++i) {
    const auto start = Clock::now();
    ASSERT_TRUE(worker.vm.registerProgramOps(ops));
    times.push_back(micros(Clock::now() - start));
  }
  std::printf("[catalog] all exports=%zu installer_cells=%zu "
              "extra_per_export=%.2f lazy_cells=%zu register_ops=%zu "
              "register_program_ops_median_us=%.1f total_cells=%zu\n",
              exports, installerCells,
              static_cast<double>(installerCells) /
                  static_cast<double>(exports),
              lazyCells, ops.size(), median(times),
              static_cast<std::size_t>(worker.arena.cellCount()));
}

} // namespace
} // namespace zigzag::vortex
