/**
 * @file vortex_call_limits_test.cpp
 * @brief PR-14 and PR-15 of the module ABI (design/vortex-module-abi.md §7.8,
 *        §7.9): the VM knows when a step is executing, VortexStdLib::call
 *        refuses to re-enter it as a Reentrancy fault, and the call and goal
 *        caps are documented settings instead of literals.
 */
#include <gtest/gtest.h>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "common/ui/vortex_host.hpp"
#include "common/xanadu/store.hpp"
#include "common/xanadu/system_docs.hpp"
#include "common/xanadu/vortex/mesh_evaluator.hpp"
#include "common/xanadu/vortex/mesh_value.hpp"
#include "common/xanadu/vortex/runtime_limits.hpp"
#include "common/xanadu/vortex/shape_limits.hpp"
#include "common/xanadu/vortex/worker_context.hpp"

namespace zigzag::vortex {
namespace {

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

TEST(VortexReentrancyTest, AStdlibCallFromInsideAStepIsAReentrancyFault) {
  WorkerContext w;
  w.stdlib.bootstrap();
  std::optional<FaultCause> refusal;
  w.vm.setRelationProvider(
      "reenter", [&](const RelationQuery &) -> RelationResult {
        try {
          (void)w.stdlib.call("std:math/abs", {std::int64_t{-1}});
        } catch (const ReentrancyRefused &error) {
          refusal = faultOf(error);
        }
        return std::optional<RelationAnswer>{};
      });
  ASSERT_TRUE(
      w.vm.run(w.vm.spawnCursor(relationProgram(w, "reenter")), 10).success);
  ASSERT_TRUE(refusal.has_value());
  EXPECT_EQ(refusal->kind, FaultKind::Reentrancy);

  // Between steps the same call runs.
  const auto answer = w.stdlib.call("std:math/abs", {std::int64_t{-1}});
  ASSERT_EQ(answer.size(), 1U);
  EXPECT_EQ(answer.front(), CellValue{std::int64_t{1}});
}

/// An Add whose output is the call's answer, then @p nops Nops and a Halt:
/// a routine that needs nops + 1 steps.
CellRef longRoutine(WorkerContext &w, const std::size_t nops) {
  const auto add = w.vm.mintOpcode(OpcodeKind::Add);
  w.core.bindInput(add, w.arena.makeScalarCell(std::int64_t{0}));
  w.core.bindInput(add, w.arena.makeScalarCell(std::int64_t{0}));
  w.core.bindOutput(add, w.arena.makeCell("sum"));
  auto tail = add;
  for (std::size_t i = 0; i < nops; ++i) {
    const auto nop = w.vm.mintOpcode(OpcodeKind::Nop);
    EXPECT_TRUE(w.arena.link(tail, w.core.dims().spin, DimVector::POS, nop));
    tail = nop;
  }
  const auto halt = w.vm.mintOpcode(OpcodeKind::Halt);
  EXPECT_TRUE(w.arena.link(tail, w.core.dims().spin, DimVector::POS, halt));
  return add;
}

TEST(VortexCallLimitsTest, ARoutineOfMoreThanAHundredStepsRunsUnderTheDefault) {
  WorkerContext w;
  EXPECT_EQ(w.stdlib.callCycleBudget(), RuntimeLimits{}.callMaxCycles);
  const auto routine = longRoutine(w, 150);
  const auto answer =
      w.stdlib.call(routine, {std::int64_t{2}, std::int64_t{3}});
  ASSERT_EQ(answer.size(), 1U);
  EXPECT_EQ(answer.front(), CellValue{std::int64_t{5}});

  w.stdlib.setCallCycleBudget(100);
  EXPECT_TRUE(
      w.stdlib.call(longRoutine(w, 150), {std::int64_t{2}, std::int64_t{3}})
          .empty());
}

TEST(VortexCallLimitsTest, AGoalLoopStopsAtItsIterationBound) {
  WorkerContext w;
  w.stdlib.bootstrap();
  EXPECT_EQ(w.stdlib.goalIterationBound(), RuntimeLimits{}.goalMaxIterations);
  w.stdlib.setGoalIterationBound(7);
  // A condition and body that halt at once: the condition always holds.
  const auto halt = w.vm.mintOpcode(OpcodeKind::Halt);
  const CellValue ref{CellReference{.cell = halt}};
  const auto answer = w.stdlib.call(
      "std:goal/while", {ref, std::int64_t{0}, ref, std::int64_t{0}, ref});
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

TEST(VortexCallLimitsTest,
     TheFourteenLimitsAreSettingsSeededWithTheirDefaults) {
  namespace keys = xanadu::settings;
  const RuntimeLimits limits;
  const auto expect = [](const std::string_view key, const auto value) {
    EXPECT_EQ(settingDefault(key), static_cast<std::int64_t>(value)) << key;
  };
  expect(keys::kVortexModuleMaxClosureCells, limits.moduleMaxClosureCells);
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
  EXPECT_EQ(limits.callMaxFuel,
            10 * static_cast<std::uint64_t>(
                     xanadu::settings::kVortexLogicMaxCyclesDefault));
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
  setting(xanadu::settings::kVortexCallMaxCycles, 7);
  setting(xanadu::settings::kVortexGoalMaxIterations, 3);
  setting(xanadu::settings::kVortexAbiMaxHandles, 0); // not positive: ignored
  store.repointCurrentVersion(head);

  const auto config = VortexHostConfig::fromStore(store);
  EXPECT_EQ(config.runtimeLimits.callMaxCycles, 7U);
  EXPECT_EQ(config.runtimeLimits.goalMaxIterations, 3U);
  EXPECT_EQ(config.runtimeLimits.abiMaxHandles, RuntimeLimits{}.abiMaxHandles);

  VortexHost host;
  host.loadConfigFromStore(store);
  EXPECT_EQ(host.stdlib().callCycleBudget(), 7U);
  EXPECT_EQ(host.stdlib().goalIterationBound(), 3U);
}

TEST(VortexCallLimitsTest, TheMeshArtifactSettingBoundsTheEvaluator) {
  // vortex.mesh.max_artifact_nodes reaches the mesh evaluator through
  // syntaxLimitsFor: a five-cell artifact passes the default and is refused
  // under a four-node cap read from the store.
  xanadu::Store store;
  store.setSystem(true);
  auto head = xanadu::initializeSystemStoreGenesis(
      store, xanadu::SystemDocKind::Settings);
  xanadu::SettingSpec spec;
  spec.name  = std::string{xanadu::settings::kVortexMeshMaxArtifactNodes};
  spec.notes = "test";
  spec.schemas.push_back({{"integer"}, {std::int64_t{4}}});
  head = xanadu::ensureSetting(store, head, spec);
  store.repointCurrentVersion(head);
  const auto config = VortexHostConfig::fromStore(store);
  ASSERT_EQ(config.runtimeLimits.meshMaxArtifactNodes, 4U);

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
  const auto capped = mesh::syntaxLimitsFor(config.runtimeLimits);
  EXPECT_EQ(capped.artifactNodes, 4U);
  EXPECT_EQ(capped.tokens, mesh::SyntaxLimits{}.tokens);
  const auto refused =
      mesh::evaluateArtifact(*sealed, budget, nullptr, nullptr, capped);
  ASSERT_FALSE(refused);
  EXPECT_NE(refused.error().find("budget exhausted"), std::string::npos)
      << refused.error();
  EXPECT_TRUE(mesh::evaluateArtifact(
      *sealed, budget, nullptr, nullptr,
      mesh::syntaxLimitsFor(VortexHostConfig{}.runtimeLimits)));
  EXPECT_FALSE(mesh::sealVortexProgram(addition, capped));
}

} // namespace
} // namespace zigzag::vortex
