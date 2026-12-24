// The installer seam of the module ABI (vortex-module-abi.md §6.7, §7.10,
// PR-11): the core, UI and application catalogs install ordinary module
// generations whose ids are the digests of their cells, a second
// installation is a no-op, and the tables an installer module does not need
// at start are built at its first export or digest.
#include <gtest/gtest.h>

#include <map>
#include <set>
#include <string>
#include <vector>

#include "../support/vortex_abi_fixture.hpp"
#include "common/ui/vortex_host.hpp"
#include "common/ui/vortex_stdlib_ui.hpp"
#include "common/xanadu/store.hpp"
#include "common/xanadu/vortex/module_builder.hpp"
#include "common/xanadu/vortex/module_descriptor.hpp"
#include "common/xanadu/vortex/module_loader.hpp"
#include "common/xanadu/vortex/worker_context.hpp"
#include "common/xanadu/zigzag/cell_views.hpp"
#include "xuzz/xuzz_stdlib.hpp"

namespace zigzag::vortex {
namespace {

namespace abi = zigzag::vortex::abi;

/// Each catalog row's recorded id against the digest of its cells on a
/// context that has run nothing. A mismatch prints the row to put in the
/// catalog, since a changed builder changes its module's id.
void expectRecomputedIds(WorkerContext &worker,
                         const std::span<const InstallerModuleRow> catalog) {
  for (const auto &row : catalog) {
    const auto module = abi::findModuleByPath(worker.core, row.path);
    ASSERT_TRUE(module) << row.path;
    const auto id = abi::recomputeInstallerModuleId(worker.stdlib, *module);
    ASSERT_TRUE(id) << row.path << ": " << id.error().message;
    EXPECT_EQ(id->hex(), row.id)
        << "    {\"" << row.path << "\", \"" << id->hex() << "\"},";
    const auto dims = abi::findModuleDimensions(worker.core);
    ASSERT_TRUE(dims);
    EXPECT_EQ(abi::recordedModuleId(worker.core, *dims, *module), *id);
  }
}

TEST(ModuleInstallerTest, CoreIdsAreTheDigestsOfTheirCells) {
  WorkerContext worker;
  expectRecomputedIds(worker, VortexStdLib::installerCatalog());
}

TEST(ModuleInstallerTest, UiIdsAreTheDigestsOfTheirCells) {
  WorkerContext worker;
  installUiModules(worker.stdlib);
  expectRecomputedIds(worker, uiInstallerCatalog());
}

TEST(ModuleInstallerTest, XuzzIdsAreTheDigestsOfTheirCells) {
  WorkerContext worker;
  xuzz::installXuzzModules(worker.stdlib);
  expectRecomputedIds(worker, xuzz::xuzzInstallerCatalog());
}

TEST(ModuleInstallerTest, ARoutineRunInPlaceRefusesTheRecomputation) {
  test_support::AbiFixture f;
  const auto module = abi::findModuleByPath(f.core, "std:math");
  ASSERT_TRUE(module);
  ASSERT_FALSE(
      f.call("std:math", "add", {std::int64_t{2}, std::int64_t{3}}).empty());
  const auto id = abi::recomputeInstallerModuleId(f.stdlib, *module);
  ASSERT_FALSE(id);
  EXPECT_EQ(id.error().kind, abi::FaultKind::Unsupported);
}

/// Every (module path, symbol) pair on @p core's rank, with how many times
/// it appears.
std::map<std::pair<std::string, std::string>, int>
exportCounts(const VortexCore &core) {
  std::map<std::pair<std::string, std::string>, int> out;
  for (const CellRef module :
       rankAfter(core.arena(), core.home(), core.dims().stdlib))
    for (const CellRef symbol :
         rankAfter(core.arena(), module, core.dims().symbols))
      ++out[{core.arena().textOf(module), core.arena().textOf(symbol)}];
  return out;
}

// PR-11's test: one export per (module, symbol) after a host plus one worker
// context, and a second installation writes no cell.
TEST(ModuleInstallerTest, OneExportPerSymbolAfterAHostAndAWorker) {
  VortexHost host;
  WorkerContext &worker = host.makeWorkerContext();
  for (const VortexCore *core : {&host.core(), &worker.core})
    for (const auto &[key, count] : exportCounts(*core))
      EXPECT_EQ(count, 1) << key.first << "/" << key.second;

  const auto before = host.arena().cellCount();
  host.stdlib().bootstrap();
  installUiModules(host.stdlib());
  EXPECT_EQ(host.arena().cellCount(), before);
  std::set<std::string> paths;
  for (const CellRef module :
       rankAfter(host.arena(), host.core().home(), host.core().dims().stdlib))
    EXPECT_TRUE(paths.insert(host.arena().textOf(module)).second);
  EXPECT_TRUE(paths.contains("std:ui"));
  EXPECT_FALSE(abi::findModuleByPath(worker.core, "std:ui"));
}

// The core stdlib no longer carries the host's and the application's modules
// (§13.4); std:nav keeps its three native routines.
TEST(ModuleInstallerTest, TheCoreCatalogHoldsNoUiModule) {
  WorkerContext worker;
  for (const auto path : {"std:ui", "std:bridge", "std:xuzz", "std:xudu",
                          "std:nav-actions", "std:zigzag-actions"})
    EXPECT_FALSE(abi::findModuleByPath(worker.core, path)) << path;
  EXPECT_EQ(worker.stdlib.symbolsInModule("std:nav"),
            (std::vector<std::string>{"hop_head", "hop_tail", "jump_home"}));
}

// The definition table and op enumeration of an installer module are built
// at its first export, once (§7.10).
TEST(ModuleInstallerTest, TablesAreBuiltAtTheFirstExport) {
  WorkerContext worker;
  const auto module = abi::findModuleByPath(worker.core, "std:math");
  ASSERT_TRUE(module);
  const auto dims = abi::findModuleDimensions(worker.core);
  ASSERT_TRUE(dims);
  const auto definitions = [&] {
    return abi::recordChain(worker.arena, *module,
                            (*dims)[abi::ModuleDim::Definition],
                            worker.core.dims().step);
  };
  EXPECT_TRUE(definitions().empty());
  xanadu::Store store;
  const auto exported = worker.stdlib.exportModuleToStore("std:math", store);
  ASSERT_TRUE(exported) << exported.error().message;
  std::size_t symbols = 0;
  for (const CellRef symbol :
       rankAfter(worker.arena, *module, worker.core.dims().symbols)) {
    (void)symbol;
    ++symbols;
  }
  EXPECT_EQ(definitions().size(), symbols);
  EXPECT_TRUE(worker.arena.linked(*module, (*dims)[abi::ModuleDim::Ops],
                                  DimVector::POS));
  const auto cells = worker.arena.cellCount();
  ASSERT_TRUE(abi::materializeInstallerTables(worker.stdlib, *module));
  EXPECT_EQ(worker.arena.cellCount(), cells);
}

// The installer refuses a second export of one name.
TEST(ModuleInstallerTest, ADuplicateExportIsRefused) {
  WorkerContext worker;
  const auto id = abi::ModuleId::fromHex(std::string(64, 'a'));
  ASSERT_TRUE(id);
  auto installer =
      abi::ModuleInstaller::create(worker.stdlib, "test:dup", "1", *id);
  ASSERT_TRUE(installer);
  const CellRef op = worker.vm.mintOpcode(OpcodeKind::Nop, "#DUP");
  ASSERT_TRUE(installer->addExport("f", op));
  const auto again = installer->addExport("f", op);
  ASSERT_FALSE(again);
  EXPECT_EQ(again.error().kind, abi::FaultKind::DuplicateExport);
}

} // namespace
} // namespace zigzag::vortex
