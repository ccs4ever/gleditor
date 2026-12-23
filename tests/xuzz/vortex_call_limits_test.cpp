/**
 * @file vortex_call_limits_test.cpp
 * @brief PR-14 and PR-15 of the module ABI (design/vortex-module-abi.md §7.8,
 *        §7.9): the VM knows when a step is executing, a module ABI call
 *        refuses to re-enter it as a Reentrancy fault, and the call and goal
 *        caps are documented settings instead of literals.
 */
#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "../support/vortex_abi_fixture.hpp"
#include "common/ui/vortex_host.hpp"
#include "common/xanadu/store.hpp"
#include "common/xanadu/system_docs.hpp"
#include "common/xanadu/vortex/mesh_evaluator.hpp"
#include "common/xanadu/vortex/mesh_value.hpp"
#include "common/xanadu/vortex/module_builder.hpp"
#include "common/xanadu/vortex/runtime_limits.hpp"
#include "common/xanadu/vortex/shape_limits.hpp"
#include "common/xanadu/vortex/worker_context.hpp"

namespace zigzag::vortex {
namespace {

namespace abi = zigzag::vortex::abi;

/// A RelationNext over @p relation with no arguments, then Halt.
CellRef relationProgram(WorkerContext &w, const std::string_view relation) {
  const auto op = w.vm.mintOpcode(OpcodeKind::RelationNext);
  w.core.bindInput(op, w.arena.makeCell(relation));
  w.core.bindInput(op, w.arena.makeScalarCell(std::int64_t{0}));
  w.core.bindInput(op, w.arena.makeScalarCell(std::int64_t{0}));
  for (const auto *name : {"found", "next position", "next limit"})
    w.core.bindOutput(op, w.arena.makeCell(name));
  const auto halt = w.vm.mintOpcode(OpcodeKind::Halt);
  EXPECT_TRUE(w.arena.link(op, w.core.dims().spin, DimVector::POS, halt));
  return op;
}

TEST(VortexReentrancyTest, TheVmKnowsWhenAStepIsExecuting) {
  WorkerContext w;
  EXPECT_FALSE(w.vm.executing());
  std::optional<std::size_t> depthInside;
  w.vm.setRelationProvider("probe",
                           [&](const RelationQuery &) -> RelationResult {
                             depthInside = w.vm.executingDepth();
                             return std::optional<RelationAnswer>{};
                           });
  const auto result =
      w.vm.run(w.vm.spawnCursor(relationProgram(w, "probe")), 10);
  ASSERT_TRUE(result.success) << result.errorMessage;
  EXPECT_EQ(depthInside, std::optional<std::size_t>{1});
  EXPECT_EQ(w.vm.executingDepth(), 0U);
}

TEST(VortexReentrancyTest, ACallFromInsideAStepIsAReentrancyFault) {
  test_support::AbiFixture f;
  std::optional<abi::Fault> refusal;
  f.vm.setRelationProvider(
      "reenter", [&](const RelationQuery &) -> RelationResult {
        const auto inside = f.invoke("std:math", "abs", {std::int64_t{-1}});
        if (!inside) refusal = inside.error();
        return std::optional<RelationAnswer>{};
      });
  ASSERT_TRUE(
      f.vm.run(f.vm.spawnCursor(relationProgram(f.worker, "reenter")), 10)
          .success);
  ASSERT_TRUE(refusal.has_value());
  EXPECT_EQ(refusal->kind, FaultKind::Reentrancy);

  // Between steps the same call runs.
  const auto answer = f.call("std:math", "abs", {std::int64_t{-1}});
  ASSERT_EQ(answer.size(), 1U);
  EXPECT_EQ(answer.front(), CellValue{std::int64_t{1}});
}

/// An Add whose output is the call's answer, then @p nops Nops and a Halt:
/// a routine that needs nops + 1 steps, exported as `lib:long/sum`, bound to
/// its instance.
abi::CallableHandle longRoutine(test_support::AbiFixture &f,
                                const std::size_t nops) {
  std::vector<CellRef> ops;
  const auto add = f.vm.mintOpcode(OpcodeKind::Add);
  ops.push_back(add);
  f.core.bindInput(add, f.arena.makeScalarCell(std::int64_t{0}));
  f.core.bindInput(add, f.arena.makeScalarCell(std::int64_t{0}));
  f.core.bindOutput(add, f.arena.makeCell("sum"));
  auto tail = add;
  for (std::size_t i = 0; i < nops; ++i) {
    const auto nop = f.vm.mintOpcode(OpcodeKind::Nop);
    ops.push_back(nop);
    EXPECT_TRUE(f.arena.link(tail, f.core.dims().spin, DimVector::POS, nop));
    tail = nop;
  }
  const auto halt = f.vm.mintOpcode(OpcodeKind::Halt);
  ops.push_back(halt);
  EXPECT_TRUE(f.arena.link(tail, f.core.dims().spin, DimVector::POS, halt));
  auto builder = abi::ModuleBuilder::create(f.core, "lib:long", "1");
  if (!builder) throw std::runtime_error(builder.error().message);
  const auto def = builder->addDefinition(add);
  EXPECT_TRUE(def);
  for (const CellRef op : ops) EXPECT_TRUE(builder->addOp(op));
  EXPECT_TRUE(builder->addExport(
      {.key = "sum", .kind = abi::SymbolKind::Routine, .definition = *def}));
  auto made = builder->finish(*f.context, {});
  if (!made) throw std::runtime_error(made.error().message);
  const auto info = f.context->inspect(*made);
  auto done       = f.context->publish(std::nullopt, std::array{*made}, {});
  if (!done) throw std::runtime_error(done.error().message);
  auto instance = f.context->instantiate(done->set, *info->id, {});
  if (!instance) throw std::runtime_error(instance.error().message);
  auto symbol =
      f.context->resolve(done->set, "lib:long", abi::ExportKey{"sum"});
  if (!symbol) throw std::runtime_error(symbol.error().message);
  auto bound = f.context->bind(*symbol, *instance);
  if (!bound) throw std::runtime_error(bound.error().message);
  return *bound;
}

/// One call of @p callee with 2 and 3 in a scope of its own.
abi::Invocation sum(test_support::AbiFixture &f,
                    const abi::CallableHandle callee) {
  auto scope = f.context->beginScope({});
  EXPECT_TRUE(scope);
  const std::vector<abi::Value> args{std::int64_t{2}, std::int64_t{3}};
  auto done = f.context->invoke(*scope, {.callee       = callee,
                                         .positional   = args,
                                         .named        = {},
                                         .budget       = {},
                                         .cancellation = {}});
  EXPECT_TRUE(scope->end(abi::ScopeEnd::Rollback));
  return done;
}

TEST(VortexCallLimitsTest, ARoutineOfMoreThanAHundredStepsRunsUnderTheDefault) {
  test_support::AbiFixture f;
  const auto done = sum(f, longRoutine(f, 150));
  ASSERT_TRUE(std::holds_alternative<abi::Returned>(done.outcome))
      << std::get<abi::Failed>(done.outcome).fault.message;

  RuntimeLimits limits;
  limits.callMaxCycles = 100;
  test_support::AbiFixture capped{limits};
  const auto stopped = sum(capped, longRoutine(capped, 150));
  const auto *failed = std::get_if<abi::Failed>(&stopped.outcome);
  ASSERT_NE(failed, nullptr);
  EXPECT_EQ(failed->fault.kind, FaultKind::Budget);
}

TEST(VortexCallLimitsTest, AGoalLoopStopsAtItsIterationBound) {
  RuntimeLimits limits;
  limits.goalMaxIterations = 7;
  test_support::AbiFixture f{limits};
  EXPECT_EQ(RuntimeLimits{}.goalMaxIterations,
            test_support::AbiFixture{}.stdlib.goalIterationBound());
  // A condition and body that halt at once: the condition always holds.
  const auto halt = f.vm.mintOpcode(OpcodeKind::Halt);
  const CellValue ref{CellReference{.cell = halt}};
  const auto answer = f.call("std:goal", "while",
                             {ref, std::int64_t{0}, ref, std::int64_t{0}, ref});
  ASSERT_EQ(answer.size(), 1U);
  EXPECT_EQ(answer.front(), CellValue{std::int64_t{7}});
}

std::optional<std::int64_t> settingDefault(const std::string_view name) {
  for (const auto &spec :
       xanadu::defaultSettingSpecs(xanadu::SystemDocKind::Settings))
    if (spec.name == name && !spec.schemas.empty() &&
        !spec.schemas.front().defaultValues.empty())
      if (const auto *value = std::get_if<std::int64_t>(
              &spec.schemas.front().defaultValues.front()))
        return *value;
  return std::nullopt;
}

TEST(VortexCallLimitsTest, TheFifteenLimitsAreSettingsSeededWithTheirDefaults) {
  namespace keys = xanadu::settings;
  const RuntimeLimits limits;
  const auto expect = [](const std::string_view key, const auto value) {
    EXPECT_EQ(settingDefault(key), static_cast<std::int64_t>(value)) << key;
  };
  expect(keys::kVortexModuleMaxClosureCells, limits.moduleMaxClosureCells);
  expect(keys::kVortexModuleMaxCompilerClosureCells,
         limits.moduleMaxCompilerClosureCells);
  expect(keys::kVortexModuleMaxManifestBytes, limits.moduleMaxManifestBytes);
  expect(keys::kVortexModuleMaxDescriptorRecords,
         limits.moduleMaxDescriptorRecords);
  expect(keys::kVortexModuleMaxDependencies, limits.moduleMaxDependencies);
  expect(keys::kVortexAbiMaxHandles, limits.abiMaxHandles);
  expect(keys::kVortexAbiMaxScopeDepth, limits.abiMaxScopeDepth);
  expect(keys::kVortexAbiReclaimCells, limits.abiReclaimCells);
  expect(keys::kVortexCallMaxFuel, limits.callMaxFuel);
  expect(keys::kVortexCallMaxCells, limits.callMaxCells);
  expect(keys::kVortexCallMaxScratchBytes, limits.callMaxScratchBytes);
  expect(keys::kVortexCallMaxDepth, limits.callMaxDepth);
  expect(keys::kVortexCallMaxCycles, limits.callMaxCycles);
  expect(keys::kVortexGoalMaxIterations, limits.goalMaxIterations);
  expect(keys::kVortexMeshMaxArtifactNodes, limits.meshMaxArtifactNodes);
}

// Each default is the existing limit it inherits (§7.8), so moving a literal
// into a setting changes no behaviour.
TEST(VortexCallLimitsTest, EachDefaultIsTheLimitItInherits) {
  const RuntimeLimits limits;
  const mesh::ValueLimits values;
  EXPECT_EQ(limits.moduleMaxManifestBytes, values.manifestBytes);
  EXPECT_EQ(limits.moduleMaxDescriptorRecords, values.operations);
  EXPECT_EQ(limits.callMaxScratchBytes, values.payloadBytes);
  EXPECT_EQ(limits.abiMaxScopeDepth, ScopedChoiceLimits{}.maxDepth);
  EXPECT_EQ(limits.abiReclaimCells, defaultReclaimTriggerCells);
  EXPECT_EQ(limits.callMaxCells, FrameLimits{}.maxBackingCells);
  EXPECT_EQ(limits.callMaxDepth, FrameLimits{}.maxDepth);
  EXPECT_EQ(
      limits.callMaxFuel,
      10 * static_cast<std::uint64_t>(zigzag::vortex::LogicLimits{}.maxCycles));
  EXPECT_EQ(limits.meshMaxArtifactNodes, mesh::SyntaxLimits{}.artifactNodes);
}

TEST(VortexCallLimitsTest, AHostReadsTheLimitsFromItsStoreAndAppliesThem) {
  xanadu::Store store;
  store.setSystem(true);
  auto head = xanadu::initializeSystemStoreGenesis(
      store, xanadu::SystemDocKind::Settings);
  const auto setting = [&](const std::string_view name,
                           const std::int64_t value) {
    xanadu::SettingSpec spec;
    spec.name  = std::string{name};
    spec.notes = "test";
    spec.schemas.push_back({{"integer"}, {value}});
    head = xanadu::ensureSetting(store, head, spec);
  };
  setting("vortex.call.max_cycles", 7);
  setting("vortex.goal.max_iterations", 3);
  setting("vortex.abi.max_handles", 0); // not positive: ignored
  store.repointCurrentVersion(head);

  const auto config = VortexHostConfig::fromStore(store);
  EXPECT_EQ(config.limits.abi.callMaxCycles, 7U);
  EXPECT_EQ(config.limits.abi.goalMaxIterations, 3U);
  EXPECT_EQ(config.limits.abi.abiMaxHandles, RuntimeLimits{}.abiMaxHandles);

  VortexHost host;
  host.loadConfigFromStore(store);
  EXPECT_EQ(host.stdlib().goalIterationBound(), 3U);
}

TEST(VortexCallLimitsTest, TheMeshArtifactSettingBoundsTheEvaluator) {
  // vortex.mesh.max_artifact_nodes reaches the mesh evaluator through the live
  // mesh limits (`EngineLimits::applyMesh`): a five-cell artifact passes the
  // default and is refused under a four-node cap read from the store.
  xanadu::Store store;
  store.setSystem(true);
  auto head = xanadu::initializeSystemStoreGenesis(
      store, xanadu::SystemDocKind::Settings);
  xanadu::SettingSpec spec;
  spec.name  = std::string{"vortex.mesh.max_artifact_nodes"};
  spec.notes = "test";
  spec.schemas.push_back({{"integer"}, {std::int64_t{4}}});
  head = xanadu::ensureSetting(store, head, spec);
  store.repointCurrentVersion(head);
  const auto config = VortexHostConfig::fromStore(store);
  ASSERT_EQ(config.limits.abi.meshMaxArtifactNodes, 4U);

  const mesh::VortexProgram addition{
      .cells        = {{},
                       {},
                       {CellValue{std::int64_t{20}}, {}},
                       {CellValue{std::int64_t{22}}, {}},
                       {}},
      .instructions = {{0, OpcodeKind::Add, {2, 3}, {4}, 1},
                       {1, OpcodeKind::Halt, {}, {}, {}}},
      .entry        = 0,
      .outputs      = {{4}}};
  const auto sealed = mesh::sealVortexProgram(addition);
  ASSERT_TRUE(sealed) << sealed.error();
  constexpr mesh::EvaluationBudget budget{10'000, 10'000, 1, 1 << 20};
  const mesh::ScopedMeshLimits scope{*mesh::meshLimits()};
  config.limits.applyMesh();
  const auto capped = mesh::meshLimits()->syntax;
  EXPECT_EQ(capped.artifactNodes, 4U);
  EXPECT_EQ(capped.tokens, mesh::SyntaxLimits{}.tokens);
  // No limits are passed: the evaluator reads the ones in force.
  const auto refused = mesh::evaluateArtifact(*sealed, budget);
  ASSERT_FALSE(refused);
  EXPECT_NE(refused.error().find("budget exhausted"), std::string::npos)
      << refused.error();
  EXPECT_EQ(refused.error().limit, "vortex.mesh.max_artifact_nodes");
  EXPECT_FALSE(mesh::sealVortexProgram(addition));
  VortexHostConfig{}.limits.applyMesh();
  EXPECT_TRUE(mesh::evaluateArtifact(*sealed, budget));
}

} // namespace
} // namespace zigzag::vortex
