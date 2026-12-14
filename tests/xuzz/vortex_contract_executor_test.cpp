// The contract-executor seam (vortex-module-abi.md §7.9, PR-4): the VM runs
// MatchContract and RequireContract only through an installed executor, names
// no VQL type, and refuses by name when none is installed.
#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "../support/contract_executor.hpp"
#include "common/ui/vortex_host.hpp"
#include "common/xanadu/multi_store.hpp"
#include "common/xanadu/vortex/contract_executor.hpp"
#include "common/xanadu/vortex/spool_mesh.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"
#include "common/xanadu/vql/compiler.hpp"
#include "common/xanadu/vql/contract_executor.hpp"
#include "common/xanadu/vql/execution.hpp"
#include "common/xanadu/vql/vql_engine.hpp"
#include "contract_cells_test_support.hpp"

namespace {

using zigzag::CellRef;
using zigzag::DimVector;
using zigzag::vortex::CellValue;
using zigzag::vortex::ContractContext;
using zigzag::vortex::ExecutionResult;
using zigzag::vortex::FaultKind;
using zigzag::vortex::OpcodeKind;
using zigzag::vortex::VortexCore;
using zigzag::vortex::VortexVM;

/// One contract instruction followed by Halt: a MatchContract over one
/// subject with a single answer slot, or a RequireContract named "f".
struct ContractProgram {
  CellRef entry;
  CellRef answer;
};

ContractProgram contractProgram(VortexCore &core, VortexVM &vm,
                                const OpcodeKind kind, const CellRef subject) {
  auto &arena      = core.arena();
  const auto entry = vm.mintOpcode(kind);
  const auto halt  = vm.mintOpcode(OpcodeKind::Halt);
  zigzag::expectWritten(
      arena.link(entry, core.dims().spin, DimVector::POS, halt));
  core.bindInput(entry, contract_test::cellsOf(core, "Int"));
  if (kind == OpcodeKind::RequireContract)
    core.bindInput(entry, arena.makeCell("f"));
  core.bindInput(entry, arena.makeScalarCell(std::int64_t{1}));
  core.bindInput(entry, subject);
  const auto answer = arena.makeCell();
  if (kind == OpcodeKind::MatchContract) core.bindOutput(entry, answer);
  return {entry, answer};
}

struct Bare {
  zigzag::ArenaManifold arena;
  VortexCore core{arena};
  VortexVM vm{core};
};

TEST(ContractExecutorTest, ABareVmRefusesBothContractOpcodesByName) {
  for (const auto kind :
       {OpcodeKind::MatchContract, OpcodeKind::RequireContract}) {
    Bare h;
    ASSERT_FALSE(h.vm.hasContractExecutor());
    const auto program = contractProgram(
        h.core, h.vm, kind, h.arena.makeScalarCell(std::int64_t{7}));
    const auto execution =
        h.vm.run(h.vm.spawnCursor(program.entry, "no-executor"), 10);
    EXPECT_FALSE(execution.success);
    EXPECT_EQ(execution.faultKind(), FaultKind::MissingService);
    EXPECT_EQ(execution.failingClause, program.entry);
    EXPECT_NE(execution.errorMessage.find(
                  std::string{zigzag::vortex::opcodeInfo(kind).name}),
              std::string::npos)
        << execution.errorMessage;
    // Never read as "no contract": the answer slot is not written.
    EXPECT_EQ(h.arena.asBool(program.answer), std::nullopt);
  }
}

/// Answers every contract with true and records what it was handed, so the
/// seam is shown to carry no VQL policy of its own.
class RecordingExecutor final : public zigzag::vortex::ContractExecutor {
public:
  mutable std::vector<OpcodeKind> kinds;
  mutable std::vector<std::size_t> inputCounts;

  ExecutionResult execute(ContractContext &context) const override {
    kinds.push_back(context.kind());
    inputCounts.push_back(context.inputs().size());
    if (!context.required()) context.emit(true);
    return {};
  }
};

TEST(ContractExecutorTest, AnInstalledExecutorRunsTheOpcode) {
  const RecordingExecutor executor;
  Bare h;
  h.vm.setContractExecutor(executor);
  const auto subject = h.arena.makeScalarCell(std::int64_t{7});
  const auto match =
      contractProgram(h.core, h.vm, OpcodeKind::MatchContract, subject);
  ASSERT_TRUE(h.vm.run(h.vm.spawnCursor(match.entry, "match"), 10).success);
  const auto require =
      contractProgram(h.core, h.vm, OpcodeKind::RequireContract, subject);
  ASSERT_TRUE(h.vm.run(h.vm.spawnCursor(require.entry, "require"), 10).success);
  EXPECT_EQ(executor.kinds, (std::vector{OpcodeKind::MatchContract,
                                         OpcodeKind::RequireContract}));
  EXPECT_EQ(executor.inputCounts, (std::vector<std::size_t>{3, 4}));
}

TEST(ContractExecutorTest, TheVqlExecutorMatchesAndReportsItsService) {
  Bare h;
  const auto services = xanadu::vql::installContractExecutor(h.vm);
  ASSERT_EQ(services.size(), 1U);
  EXPECT_EQ(services.front().service, "vql.contract-executor");
  EXPECT_EQ(services.front().version, 1U);
  const auto good = contractProgram(h.core, h.vm, OpcodeKind::MatchContract,
                                    h.arena.makeScalarCell(std::int64_t{7}));
  ASSERT_TRUE(h.vm.run(h.vm.spawnCursor(good.entry, "good"), 100).success);
  EXPECT_EQ(h.arena.asBool(good.answer), true);
  const auto bad = contractProgram(h.core, h.vm, OpcodeKind::RequireContract,
                                   h.arena.makeCell("seven"));
  const auto refused = h.vm.run(h.vm.spawnCursor(bad.entry, "bad"), 100);
  EXPECT_FALSE(refused.success);
  EXPECT_EQ(refused.faultKind(), FaultKind::Contract);
  EXPECT_EQ(refused.errorMessage,
            "f() returned a value outside its declared type");
}

TEST(ContractExecutorTest, VqlFrontendConstructorsInstallTheExecutor) {
  {
    Bare h;
    const xanadu::vql::VQLCompiler compiler(h.core, h.vm);
    EXPECT_TRUE(h.vm.hasContractExecutor());
  }
  {
    Bare h;
    xanadu::MultiStoreCoordinator coordinator(h.core);
    const xanadu::vql::VQLCompiler compiler(coordinator, h.vm);
    EXPECT_TRUE(h.vm.hasContractExecutor());
  }
  {
    zigzag::ArenaManifold arena;
    xanadu::vql::VQLEngine engine(arena);
    VortexVM vm(engine.core());
    const xanadu::vql::QueryExecutor executor(engine, vm);
    EXPECT_TRUE(vm.hasContractExecutor());
  }
}

TEST(ContractExecutorTest, TheHostInstallsOnItsPrimaryAndEveryWorker) {
  zigzag::vortex::VortexHost host;
  EXPECT_TRUE(host.vm().hasContractExecutor());
  auto &worker = host.makeWorkerContext();
  ASSERT_TRUE(worker.vm.hasContractExecutor());
  const auto program =
      contractProgram(worker.core, worker.vm, OpcodeKind::MatchContract,
                      worker.arena.makeScalarCell(std::int64_t{7}));
  ASSERT_TRUE(worker.vm.run(worker.vm.spawnCursor(program.entry, "worker"), 100)
                  .success);
  EXPECT_EQ(worker.arena.asBool(program.answer), true);
}

TEST(ContractExecutorTest, AMeshNodeRunsItsVmSetup) {
  using zigzag::vortex::mesh::MeshNode;
  using zigzag::vortex::mesh::NodeId;
  std::size_t calls = 0;
  MeshNode node(NodeId{"node", "key", 1}, nullptr, [&](VortexVM &vm) {
    ++calls;
    return xanadu::vql::installContractExecutor(vm);
  });
  EXPECT_EQ(calls, 1U);
  EXPECT_TRUE(node.context().vm.hasContractExecutor());
  EXPECT_FALSE(
      MeshNode(NodeId{"bare", "key", 1}).context().vm.hasContractExecutor());
}

TEST(ContractExecutorTest, VortexIncludesVqlOnlyWhereALaterCardRemovesIt) {
  // PR-4 removed the contract include edge, and OAF-7 moved VortexHost, the
  // composition root that installs the executor, to apps/common/ui/. What
  // remains leaves with OAF-6 (mesh_evaluator's source runner); OAF-10's check
  // then allows none.
  namespace fs = std::filesystem;
  const fs::path root =
      fs::path(__FILE__).parent_path().parent_path().parent_path() /
      "apps/common/xanadu/vortex";
  ASSERT_TRUE(fs::exists(root)) << root;
  EXPECT_FALSE(fs::exists(root / "vortex_host.hpp"));
  EXPECT_FALSE(fs::exists(root / "vortex_host.cpp"));
  const std::set<std::string> allowed{"mesh_evaluator.cpp"};
  std::set<std::string> including;
  for (const auto &entry : fs::directory_iterator(root)) {
    std::ifstream in(entry.path());
    const std::string text((std::istreambuf_iterator<char>(in)), {});
    if (text.find("#include \"common/xanadu/vql/") != std::string::npos)
      including.insert(entry.path().filename().string());
  }
  for (const auto &name : including)
    EXPECT_TRUE(allowed.contains(name)) << name << " includes vql/";
  EXPECT_FALSE(including.contains("vortex_contracts.cpp"));
  EXPECT_FALSE(including.contains("worker_context.hpp"));
}

} // namespace
