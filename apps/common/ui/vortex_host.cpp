/**
 * @file vortex_host.cpp
 * @brief Implementation of the VortexHost standardized public interface.
 */
#include "common/ui/vortex_host.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <filesystem>
#include <format>
#include <fstream>
#include <iostream>
#include <iterator>
#include <limits>
#include <stdexcept>
#include <thread>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>

#include <unistd.h>

#include <gleditor/logging.hpp>

#include "common/ui/vortex_stdlib_ui.hpp"
#include "common/xanadu/identity/standard_crypto_engine.hpp"
#include "common/xanadu/relocation_marks.hpp"
#include "common/xanadu/session_container.hpp"
#include "common/xanadu/system_docs.hpp"
#include "common/xanadu/user_permascroll.hpp"
#include "common/xanadu/vortex/module_descriptor.hpp"
#include "common/xanadu/vortex/module_loader.hpp"
#include "common/xanadu/vortex/program_export.hpp"
#include "common/xanadu/vql/contract_executor.hpp"
#include "common/xanadu/zigzag/cell_views.hpp"
#include "common/xanadu/zigzag/dimension_registry.hpp"

namespace zigzag::vortex {

namespace {
/// Whether @p store's keymap already has its group hierarchy at @p version:
/// a d.groups rank hanging off home. Without one it needs a genesis.
bool hasKeymapGroups(xanadu::Store &store,
                     const xanadu::MicroversionId &version) {
  const auto manifold = store.rebuildManifold(version);
  return DimensionRegistry::instance()
      .get(store, xanadu::kDimGroups)
      .and_then([&](const DimRef groups) {
        return store.homeCell().and_then(
            [&](const CellRef home) { return step(manifold, home, groups); });
      })
      .has_value();
}
} // namespace

VortexHostConfig VortexHostConfig::fromStore(const xanadu::Store &store) {
  VortexHostConfig cfg{};
  const auto model = xanadu::SystemStoreModel::fromStore(store);
  if (!model.isValid()) {
    return cfg;
  }

  const auto budgetVals = xanadu::getSetting(store, "vortex.cycle_budget");
  if (!budgetVals.empty() &&
      std::holds_alternative<std::int64_t>(budgetVals[0])) {
    cfg.schedulerCycleBudget =
        static_cast<std::size_t>(std::get<std::int64_t>(budgetVals[0]));
  }

  const auto gcVals = xanadu::getSetting(store, "vortex.gc_interval_frames");
  if (!gcVals.empty() && std::holds_alternative<std::int64_t>(gcVals[0])) {
    cfg.gcIntervalFrames =
        static_cast<std::size_t>(std::get<std::int64_t>(gcVals[0]));
  }

  const auto promptVals =
      xanadu::getSetting(store, "vortex.command_prompt_hotkey");
  if (!promptVals.empty() &&
      std::holds_alternative<std::string>(promptVals[0])) {
    cfg.commandPromptHotkey = std::get<std::string>(promptVals[0]);
  }

  const auto palVals = xanadu::getSetting(store, "vortex.palette_hotkey");
  if (!palVals.empty() && std::holds_alternative<std::string>(palVals[0])) {
    cfg.paletteHotkey = std::get<std::string>(palVals[0]);
  }

  const auto bundleVals = xanadu::getSetting(store, "vortex.default_bundle");
  if (!bundleVals.empty() &&
      std::holds_alternative<std::string>(bundleVals[0])) {
    cfg.defaultBundle = std::get<std::string>(bundleVals[0]);
  }

  const auto workerVals =
      xanadu::getSetting(store, xanadu::settings::kVortexWorkerThreads);
  if (!workerVals.empty() &&
      std::holds_alternative<std::int64_t>(workerVals[0])) {
    cfg.workerThreads =
        static_cast<std::size_t>(std::get<std::int64_t>(workerVals[0]));
  }

  const auto thresholdVals =
      xanadu::getSetting(store, xanadu::settings::kVortexParallelThreshold);
  if (!thresholdVals.empty() &&
      std::holds_alternative<std::int64_t>(thresholdVals[0])) {
    cfg.parallelThreshold =
        static_cast<std::size_t>(std::get<std::int64_t>(thresholdVals[0]));
  }

  const auto orParVals =
      xanadu::getSetting(store, xanadu::settings::kVortexOrParallelSearch);
  if (!orParVals.empty() && std::holds_alternative<bool>(orParVals[0])) {
    cfg.orParallelSearch = std::get<bool>(orParVals[0]);
  }

  const auto logicVals =
      xanadu::getSetting(store, xanadu::settings::kVortexLogicMaxCycles);
  if (!logicVals.empty() &&
      std::holds_alternative<std::int64_t>(logicVals[0]) &&
      std::get<std::int64_t>(logicVals[0]) > 0) {
    cfg.logicMaxCycles =
        static_cast<std::size_t>(std::get<std::int64_t>(logicVals[0]));
  }

  // A ceiling of zero would refuse every shape, so only a positive setting
  // replaces the default, as logic_max_cycles does.
  const auto positive = [&store](const std::string_view name,
                                 std::size_t &into) {
    const auto values = xanadu::getSetting(store, name);
    if (!values.empty() && std::holds_alternative<std::int64_t>(values[0]) &&
        std::get<std::int64_t>(values[0]) > 0)
      into = static_cast<std::size_t>(std::get<std::int64_t>(values[0]));
  };
  positive(xanadu::settings::kVqlShapeMaxRules, cfg.shapeLimits.maxRules);
  positive(xanadu::settings::kVqlShapeMaxDepth, cfg.shapeLimits.maxDepth);
  positive(xanadu::settings::kVqlPathMaxSteps, cfg.shapeLimits.maxPathSteps);
  positive(xanadu::settings::kVqlReclaimTriggerCells,
           cfg.shapeLimits.reclaimTriggerCells);
  positive(xanadu::settings::kVqlHeldClosureMaxNodes,
           cfg.shapeLimits.heldClosureNodes);

  // The same rule for the module ABI limits: a ceiling of zero would refuse
  // every call, so only a positive setting replaces the default.
  const auto limit = [&store](const std::string_view name, auto &into) {
    using Field       = std::remove_reference_t<decltype(into)>;
    const auto values = xanadu::getSetting(store, name);
    if (!values.empty() && std::holds_alternative<std::int64_t>(values[0]) &&
        std::get<std::int64_t>(values[0]) > 0 &&
        static_cast<std::uint64_t>(std::get<std::int64_t>(values[0])) <=
            std::numeric_limits<Field>::max())
      into = static_cast<Field>(std::get<std::int64_t>(values[0]));
  };
  auto &abi      = cfg.runtimeLimits;
  namespace keys = xanadu::settings;
  limit(keys::kVortexModuleMaxClosureCells, abi.moduleMaxClosureCells);
  limit(keys::kVortexModuleMaxCompilerClosureCells,
        abi.moduleMaxCompilerClosureCells);
  limit(keys::kVortexModuleMaxManifestBytes, abi.moduleMaxManifestBytes);
  limit(keys::kVortexModuleMaxDescriptorRecords,
        abi.moduleMaxDescriptorRecords);
  limit(keys::kVortexModuleMaxDependencies, abi.moduleMaxDependencies);
  limit(keys::kVortexAbiMaxHandles, abi.abiMaxHandles);
  limit(keys::kVortexAbiMaxScopeDepth, abi.abiMaxScopeDepth);
  limit(keys::kVortexAbiReclaimCells, abi.abiReclaimCells);
  limit(keys::kVortexCallMaxFuel, abi.callMaxFuel);
  limit(keys::kVortexCallMaxCells, abi.callMaxCells);
  limit(keys::kVortexCallMaxScratchBytes, abi.callMaxScratchBytes);
  limit(keys::kVortexCallMaxDepth, abi.callMaxDepth);
  limit(keys::kVortexCallMaxCycles, abi.callMaxCycles);
  limit(keys::kVortexGoalMaxIterations, abi.goalMaxIterations);
  limit(keys::kVortexMeshMaxArtifactNodes, abi.meshMaxArtifactNodes);

  return cfg;
}

static_assert(kDefaultLogicCycleBudget ==
                  static_cast<std::size_t>(
                      xanadu::settings::kVortexLogicMaxCyclesDefault),
              "the seeded setting and the engine fallback must agree");

VortexHost::VortexHost(const Manifold *baseManifold)
    : baseManifold_(baseManifold), primary_(baseManifold),
      vqlEngine_(primary_.core),
      vqlCompiler_(vqlEngine_.coordinator(), primary_.vm),
      vplExecutor_(
          std::make_unique<xanadu::vpl::Executor>(primary_.core, primary_.vm)) {
  // The host runs exported and promoted VQL on primary_ with no compile, so
  // its executor must not depend on vqlCompiler_ having been built first.
  xanadu::vql::installContractExecutor(primary_.vm);
  initHostServices();
}

WorkerContext &VortexHost::makeWorkerContext() {
  // Stage 1 (vortex-multithreading-study.md §3.3): hold an additional context
  // over the SAME shared base. Single-threaded still -- this starts no thread;
  // it only lets the host own more than one execution context. unique_ptr in a
  // deque keeps the returned reference stable as more are added.
  extraContexts_.push_back(std::make_unique<WorkerContext>(baseManifold_));
  // A worker runs sealed VQL that no compiler on it ever saw.
  xanadu::vql::installContractExecutor(extraContexts_.back()->vm);
  applyRuntimeLimits(extraContexts_.back()->stdlib);
  return *extraContexts_.back();
}

void VortexHost::applyRuntimeLimits(VortexStdLib &stdlib) const {
  stdlib.setGoalIterationBound(config_.runtimeLimits.goalMaxIterations)
      ->setModuleClosureBound(config_.runtimeLimits.moduleMaxClosureCells);
}

void VortexHost::initHostServices() {
  // The stdlib's constructor installed the core modules (PR-11); the shared
  // UI and bridge modules are the host's own (module ABI §13.4).
  installUiModules(primary_.stdlib);

  if (const auto sweepOp = exportedEntry("std:gc", "sweep")) {
    gcCursor_ = primary_.vm.spawnCursor(*sweepOp, "sys:gc");
  }

  // Register native Vortex routines for keymap actions: each under its
  // legacy name and under the module/symbol spelling the keymap uses.
  auto regPair = [&](std::string_view legacy, std::string_view module,
                     std::string_view symbol) {
    if (const auto op = exportedEntry(module, symbol)) {
      registerActionRoutine(legacy, *op);
      registerActionRoutine(std::string{module} + "/" + std::string{symbol},
                            *op);
    }
  };
  regPair("swap-xy", "std:ui", "swap_axes");
  regPair("cycle-dims-forward", "std:ui", "cycle_dims_forward");
  regPair("cycle-dims-backward", "std:ui", "cycle_dims_backward");
  regPair("bundle-execution", "std:ui", "bundle_execution");
  regPair("bundle-scope", "std:ui", "bundle_scope");
  regPair("bundle-contract", "std:ui", "bundle_contract");
  regPair("bundle-logic", "std:ui", "bundle_logic");
  regPair("bundle-stdlib", "std:ui", "bundle_stdlib");
  regPair("hop-head", "std:nav", "hop_head");
  regPair("hop-tail", "std:nav", "hop_tail");
  regPair("jump-home", "std:nav", "jump_home");
  regPair("duplicate-focus-cell", "std:zigzag", "duplicate");

  // Stage 2: build the data-parallel worker pool from config (defaults until a
  // store is bound) and attach it to the primary stdlib.
  applyParallelConfig();
}

void VortexHost::bindManifold(const Manifold *baseManifold) {
  // Reassign the primary arena in place: primary_.core/vm/stdlib hold
  // references into primary_.arena, and move-assigning the arena replaces its
  // contents while keeping those references valid. Record the base so any
  // worker contexts made afterwards overlay the same one (Stage 1 §3.3).
  vqlEngine_.clearVariables();
  vplExecutor_->clearVariables();
  baseManifold_  = baseManifold;
  primary_.arena = ArenaManifold(baseManifold);
  extraContexts_.clear();
  // The replaced arena holds no module, so the core ones are installed again.
  primary_.stdlib.bootstrap();
  initHostServices();
}

void VortexHost::bindStore(xanadu::Store *store) {
  boundStore_ = store;
  primary_.stdlib.setBoundStore(store);
  if (boundStore_) {
    loadConfigFromStore(*boundStore_);
  }
}

void VortexHost::loadConfigFromStore(const xanadu::Store &store) {
  config_ = VortexHostConfig::fromStore(store);
  applyParallelConfig();
  applyRuntimeLimits(primary_.stdlib);
}

void VortexHost::applyParallelConfig() {
  // Resolve the worker count: 0 => probe hardware_concurrency, else the
  // configured value; a pool of 1 starts no threads (caller-only). Build the
  // pool and attach it to the primary stdlib with the configured threshold.
  std::size_t threads = config_.workerThreads;
  if (threads == 0) {
    const unsigned hw = std::thread::hardware_concurrency();
    threads           = (hw == 0) ? 1 : static_cast<std::size_t>(hw);
  }
  workerPool_ =
      std::make_unique<VortexWorkerPool>(static_cast<std::uint32_t>(threads));
  primary_.stdlib.setWorkerPool(workerPool_.get(), config_.parallelThreshold);
}

std::size_t VortexHost::stepScheduler(std::optional<std::size_t> cycleBudget) {
  const std::size_t budget = cycleBudget.value_or(config_.schedulerCycleBudget);
  std::size_t executed     = 0;
  for (std::size_t i = 0; i < budget; ++i) {
    std::size_t stepCount = primary_.vm.stepScheduler();
    if (stepCount == 0) {
      break;
    }
    executed += stepCount;
  }

  ++frameCount_;
  if (frameCount_ >= config_.gcIntervalFrames) {
    frameCount_ = 0;
    triggerGarbageCollection();
  }

  return executed;
}

std::size_t VortexHost::triggerGarbageCollection() {
  return primary_.stdlib.gcSweep();
}

DimRef VortexHost::resolveDimRef(std::string_view dimName) {
  if (dimName == "d.spin") return primary_.core.dims().spin;
  if (dimName == "d.grab") return primary_.core.dims().grab;
  if (dimName == "d.step") return primary_.core.dims().step;
  if (dimName == "d.contract") return primary_.core.dims().contract;
  if (dimName == "d.clone") return primary_.core.dims().clone;
  if (dimName == "d.cursors") return primary_.core.dims().cursors;
  if (dimName == "d.cache") return primary_.core.dims().cache;
  if (dimName == "d.vars") return primary_.core.dims().vars;
  if (dimName == "d.values") return primary_.core.dims().values;
  if (dimName == "d.pinning-cursors")
    return primary_.core.dims().pinningCursors;
  if (dimName == "d.name") return primary_.core.dims().name;
  if (dimName == "d.stdlib") return primary_.core.dims().stdlib;
  if (dimName == "d.clause") return primary_.core.dims().clause;

  return primary_.core.mintDimension(dimName);
}

bool VortexHost::dispatchAction(const std::string_view actionName) {
  ViewAxisBinding axes{};
  std::optional<CellRef> newFocusOut;
  return dispatchAction(actionName, std::nullopt, axes, newFocusOut);
}

bool VortexHost::dispatchAction(std::string_view actionName,
                                std::optional<CellRef> focusCell,
                                const ViewAxisBinding &axes,
                                std::optional<CellRef> &newFocusOut) {
  ViewAxisBinding mutableAxes = axes;
  return dispatchAction(actionName, focusCell, mutableAxes, newFocusOut);
}

bool VortexHost::dispatchAction(std::string_view actionName,
                                std::optional<CellRef> focusCell,
                                ViewAxisBinding &axes,
                                std::optional<CellRef> &newFocusOut) {
  newFocusOut                      = focusCell;
  const std::string_view canonical = xanadu::canonicalKeymapAction(actionName);

  auto macroIt = macroRegistry_.find(std::string(actionName));
  if (macroIt == macroRegistry_.end() && canonical != actionName) {
    macroIt = macroRegistry_.find(std::string(canonical));
  }
  if (macroIt != macroRegistry_.end()) {
    auto target = navigatePath(macroIt->second, focusCell);
    if (target.has_value()) {
      if (const auto cell = gleditor::fromSentinel<zigzag::noCell>(*target)) {
        newFocusOut = *cell;
        return true;
      }
    }
    auto res = executeScript(macroIt->second, focusCell);
    if (res.success && !res.affectedCells.empty()) {
      newFocusOut = gleditor::fromSentinel<noCell>(res.affectedCells.back());
    }
    return res.success;
  }

  auto customIt = customActionRoutines_.find(std::string(actionName));
  if (customIt == customActionRoutines_.end() && canonical != actionName) {
    customIt = customActionRoutines_.find(std::string(canonical));
  }
  if (customIt != customActionRoutines_.end()) {
    if (const auto routineCell =
            gleditor::fromSentinel<zigzag::noCell>(customIt->second)) {
      CellRef cursor = primary_.vm.spawnCursor(*routineCell, actionName);
      if (const auto ran = primary_.vm.run(cursor, 1000); !ran.success) {
        GLEDITOR_LOG_WARN("vortex.host", "action {} failed: {}", actionName,
                          ran.errorMessage);
      }
    }
  }

  // Application action delegate hook (e.g. apps/xudu, apps/zigzag)
  if (appActionDelegate_ &&
      appActionDelegate_(canonical, focusCell, axes, newFocusOut)) {
    return true;
  }

  if (actionName == "jump-home" || canonical == "std:nav/jump_home") {
    newFocusOut = gleditor::fromSentinel<noCell>(primary_.stdlib.jumpHome());
    return true;
  }

  if (!focusCell) {
    return false;
  }
  const CellRef focusedCell = *focusCell;

  // Navigation actions
  if (actionName == "step-x-pos" || canonical == "std:nav/step_x_pos") {
    newFocusOut = primary_.stdlib.zzStep(
        focusedCell, resolveDimRef(axes.x_dimension), DimVector::POS);
    return true;
  }
  if (actionName == "step-x-neg" || canonical == "std:nav/step_x_neg") {
    newFocusOut = primary_.stdlib.zzStep(
        focusedCell, resolveDimRef(axes.x_dimension), DimVector::NEG);
    return true;
  }
  if (actionName == "step-y-pos" || canonical == "std:nav/step_y_pos") {
    newFocusOut = primary_.stdlib.zzStep(
        focusedCell, resolveDimRef(axes.y_dimension), DimVector::POS);
    return true;
  }
  if (actionName == "step-y-neg" || canonical == "std:nav/step_y_neg") {
    newFocusOut = primary_.stdlib.zzStep(
        focusedCell, resolveDimRef(axes.y_dimension), DimVector::NEG);
    return true;
  }
  if (actionName == "step-z-pos" || canonical == "std:nav/step_z_pos") {
    newFocusOut = primary_.stdlib.zzStep(
        focusedCell, resolveDimRef(axes.z_dimension), DimVector::POS);
    return true;
  }
  if (actionName == "step-z-neg" || canonical == "std:nav/step_z_neg") {
    newFocusOut = primary_.stdlib.zzStep(
        focusedCell, resolveDimRef(axes.z_dimension), DimVector::NEG);
    return true;
  }
  if (actionName == "hop-head" || canonical == "std:nav/hop_head") {
    newFocusOut =
        primary_.stdlib.hopHead(focusedCell, resolveDimRef(axes.x_dimension));
    return true;
  }
  if (actionName == "hop-tail" || canonical == "std:nav/hop_tail") {
    newFocusOut =
        primary_.stdlib.hopTail(focusedCell, resolveDimRef(axes.x_dimension));
    return true;
  }
  // Editing actions
  if (actionName == "insert-cell-x-pos" ||
      canonical == "std:zigzag/insert_cell_x_pos") {
    newFocusOut =
        primary_.stdlib.zzInsert(focusedCell, resolveDimRef(axes.x_dimension),
                                 DimVector::POS, "New Cell");
    return true;
  }
  if (actionName == "insert-cell-x-neg" ||
      canonical == "std:zigzag/insert_cell_x_neg") {
    newFocusOut =
        primary_.stdlib.zzInsert(focusedCell, resolveDimRef(axes.x_dimension),
                                 DimVector::NEG, "New Cell");
    return true;
  }
  if (actionName == "insert-cell-y-pos" ||
      canonical == "std:zigzag/insert_cell_y_pos") {
    newFocusOut =
        primary_.stdlib.zzInsert(focusedCell, resolveDimRef(axes.y_dimension),
                                 DimVector::POS, "New Cell");
    return true;
  }
  if (actionName == "insert-cell-y-neg" ||
      canonical == "std:zigzag/insert_cell_y_neg") {
    newFocusOut =
        primary_.stdlib.zzInsert(focusedCell, resolveDimRef(axes.y_dimension),
                                 DimVector::NEG, "New Cell");
    return true;
  }
  if (actionName == "unlink-x-pos" || canonical == "std:zigzag/unlink_x_pos") {
    primary_.stdlib.zzUnlink(focusedCell, resolveDimRef(axes.x_dimension),
                             DimVector::POS);
    return true;
  }
  if (actionName == "unlink-x-neg" || canonical == "std:zigzag/unlink_x_neg") {
    primary_.stdlib.zzUnlink(focusedCell, resolveDimRef(axes.x_dimension),
                             DimVector::NEG);
    return true;
  }
  if (actionName == "delete-focus-cell" ||
      canonical == "std:zigzag/delete_focus_cell" ||
      canonical == "std:zigzag/delete_focus_cell_bksp") {
    primary_.stdlib.zzDelete(focusedCell);
    return true;
  }
  if (actionName == "duplicate-focus-cell" ||
      canonical == "std:zigzag/duplicate") {
    newFocusOut = primary_.stdlib.zzDuplicate(focusedCell);
    if (boundStore_ && newFocusOut && zigzag::isEphemeral(*newFocusOut)) {
      zigzag::PromotionBudget budget{.maxOps = 1000};
      // P39: marked Int64 payloads name cells only the relocation
      // manifest reaches — harvest their referents as roots and restate
      // each payload at its persistent twin, as every other promote
      // boundary does.
      const auto extraRoots =
          xanadu::harvestRelocationTargetsFor(primary_.arena, *newFocusOut);
      auto promoted =
          zigzag::promote(*boundStore_, boundStore_->primaryCurrentVersion(),
                          primary_.arena, *newFocusOut, budget, extraRoots);
      if (!promoted || promoted->cells.empty()) {
        GLEDITOR_LOG_WARN("vortex.edit",
                          "duplicate promotion refused for arena cell {}: {}",
                          *newFocusOut,
                          promoted ? std::string{"nothing was minted"}
                                   : zigzag::toString(promoted.error()));
        newFocusOut = std::nullopt;
        return false;
      }
      promoted->version = xanadu::restateMarkedSlots(
          *boundStore_, promoted->version, primary_.arena, *promoted);
      boundStore_->repointCurrentVersion(promoted->version);
      // promote() lists newly minted cells in discovery order, root first.
      newFocusOut = promoted->cells.front();
      GLEDITOR_LOG_DEBUG("vortex.edit", "duplicate promoted to {}",
                         *newFocusOut);
    }
    return true;
  }

  if (actionName == "swap-xy" || canonical == "std:ui/swap_axes") {
    primary_.stdlib.swapAxes(axes);
    return true;
  }
  if (actionName == "cycle-dims-forward" ||
      canonical == "std:ui/cycle_dims_forward") {
    primary_.stdlib.cycleDims(axes, true);
    return true;
  }
  if (actionName == "cycle-dims-backward" ||
      canonical == "std:ui/cycle_dims_backward") {
    primary_.stdlib.cycleDims(axes, false);
    return true;
  }
  if (actionName == "bundle-execution" ||
      canonical == "std:ui/bundle_execution") {
    primary_.stdlib.applyBundle(axes, DimensionBundle::Execution);
    return true;
  }
  if (actionName == "bundle-scope" || canonical == "std:ui/bundle_scope") {
    primary_.stdlib.applyBundle(axes, DimensionBundle::Scope);
    return true;
  }
  if (actionName == "bundle-contract" ||
      canonical == "std:ui/bundle_contract") {
    primary_.stdlib.applyBundle(axes, DimensionBundle::Contract);
    return true;
  }
  if (actionName == "bundle-logic" || canonical == "std:ui/bundle_logic") {
    primary_.stdlib.applyBundle(axes, DimensionBundle::Logic);
    return true;
  }
  if (actionName == "bundle-stdlib" || canonical == "std:ui/bundle_stdlib") {
    primary_.stdlib.applyBundle(axes, DimensionBundle::Stdlib);
    return true;
  }
  if (actionName == "bundle-cycle" || canonical == "std:ui/bundle_cycle") {
    DimensionBundle next = DimensionBundle::Execution;
    if (axes.x_dimension == "d.spin" && axes.y_dimension == "d.step") {
      next = DimensionBundle::Scope;
    } else if (axes.x_dimension == "d.lexical" &&
               axes.y_dimension == "d.dynamic") {
      next = DimensionBundle::Contract;
    } else if (axes.x_dimension == "d.require" &&
               axes.y_dimension == "d.ensure") {
      next = DimensionBundle::Logic;
    } else if (axes.x_dimension == "d.clause" &&
               axes.y_dimension == "d.predicate") {
      next = DimensionBundle::Stdlib;
    }
    primary_.stdlib.applyBundle(axes, next);
    return true;
  }

  // Stdlib fallback: check if standard library has a registered routine cell
  const auto stdlibOp = actionEntry(canonical).or_else([&] {
    return canonical != actionName ? actionEntry(actionName) : std::nullopt;
  });
  if (stdlibOp) {
    CellRef cursor = primary_.vm.spawnCursor(*stdlibOp, canonical);
    if (const auto ran = primary_.vm.run(cursor, 1000); !ran.success) {
      GLEDITOR_LOG_WARN("vortex.host", "action {} failed: {}", canonical,
                        ran.errorMessage);
    }
    return true;
  }

  return false;
}

bool VortexHost::dispatchCall(const std::string_view routine,
                              const std::span<const std::string> args,
                              ViewAxisBinding &axes) {
  if (routine == "view" || routine == "std:ui/view") {
    if (args.size() != 3) return false;
    setView(axes, args[0], args[1], args[2]);
    return true;
  }
  return args.empty() && dispatchAction(routine);
}

std::expected<std::vector<CellValue>, std::string>
VortexHost::callRoutine(const std::string_view action,
                        const std::span<const CellValue> args) {
  const auto entry = actionEntry(action);
  if (!entry)
    return std::unexpected("no module exports " + std::string{action});
  // A routine refuses an operand it cannot take by throwing; a command line
  // reports it instead.
  std::expected<std::vector<CellValue>, HostRoutineRefusal> ran;
  try {
    ran = primary_.stdlib.runHostRoutine(*entry, args);
  } catch (const std::exception &error) {
    return std::unexpected(std::string{action} + ": " + error.what());
  }
  if (ran) return std::move(*ran);
  if (ran.error() == HostRoutineRefusal::NoResult)
    return std::unexpected(std::string{action} + " produced no result");
  return std::unexpected(std::string{action} +
                         " is not a native routine; run it through a module "
                         "context");
}

void VortexHost::setView(ViewAxisBinding &axes, std::string_view dimX,
                         std::string_view dimY, std::string_view dimZ) {
  primary_.stdlib.setView(axes, dimX, dimY, dimZ);
}

VortexHost *VortexHost::setLibrarySigner(abi::PackageSigner signer) {
  librarySigner_ = std::move(signer);
  return this;
}

const abi::PackageSigner &VortexHost::librarySigner() {
  if (librarySigner_) return *librarySigner_;
  const auto user  = xanadu::PermascrollRegistry::instance().defaultUser();
  const auto &keys = user->config().deviceKeys;
  abi::PackageSigner signer;
  signer.deviceId =
      user->config().deviceId.empty() || user->config().deviceId == "main"
          ? std::string{"library_device"}
          : user->config().deviceId;
  std::copy_n(keys.secretKey.bytes.begin(), signer.devicePrivateKey.size(),
              signer.devicePrivateKey.begin());
  // The device key is the one the private key signs as.
  xanadu::identity::StandardCryptoEngine engine;
  engine.setPrivateKeyRaw(signer.devicePrivateKey);
  const auto deviceKey = engine.publicKey().bytes;
  const std::string master{user->config().masterIdentity.view()};
  signer.masterFingerprint =
      master.size() == 64 ? master : xanadu::computeSha256Hex(deviceKey);
  // A certificate stamps the time it is made, so the host makes one and
  // reuses it: equal modules then package to equal bytes (§6.8).
  if (auto cert = xanadu::createX509DelegationCertificate(
          deviceKey, signer.devicePrivateKey, signer.deviceId))
    signer.deviceCert = std::move(*cert);
  librarySigner_ = std::move(signer);
  return *librarySigner_;
}

bool VortexHost::exportLibrary(std::string_view moduleName,
                               const std::string &destinationPath) {
  xanadu::Store store;
  if (const auto exported =
          primary_.stdlib.exportModuleToStore(moduleName, store);
      !exported) {
    GLEDITOR_LOG_DEBUG("vortex.library", "{}", exported.error().message);
    return false;
  }
  const auto bytes =
      abi::packModule(store, librarySigner(), config_.runtimeLimits);
  if (!bytes) {
    GLEDITOR_LOG_DEBUG("vortex.library", "{}", bytes.error().message);
    return false;
  }
  std::ofstream out(destinationPath, std::ios::binary | std::ios::trunc);
  out.write(reinterpret_cast<const char *>(bytes->data()),
            static_cast<std::streamsize>(bytes->size()));
  return out.good();
}

bool VortexHost::exportStandardLibrary(const std::string &destinationPath) {
  xanadu::Store store;
  if (const auto exported = primary_.stdlib.exportStandardLibraryToStore(store);
      !exported) {
    GLEDITOR_LOG_DEBUG("vortex.library", "{}", exported.error().message);
    return false;
  }
  try {
    store.save(destinationPath);
    return true;
  } catch (...) {
    return false;
  }
}

bool VortexHost::importLibrary(const std::string &sourcePath) {
  namespace fs = std::filesystem;
  std::error_code ec;
  if (!fs::is_regular_file(sourcePath, ec)) {
    try {
      xanadu::Store store;
      store.load(sourcePath);
      return importLibrary(store);
    } catch (...) {
      return false;
    }
  }
  std::ifstream in(sourcePath, std::ios::binary);
  const std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(in)),
                                        std::istreambuf_iterator<char>());
  // The package's store is materialized in a scratch directory of the
  // host's: the module's cells and text are copied into the arena, so the
  // directory is not needed after the import.
  static std::atomic<std::uint64_t> serial{0};
  const auto directory = fs::temp_directory_path(ec) /
                         ("xuzz-module-" + std::to_string(::getpid()) + "-" +
                          std::to_string(serial.fetch_add(1)));
  const auto removeDirectory = [&] { fs::remove_all(directory, ec); };
  auto loaded =
      abi::loadModulePackage(bytes, directory, {}, config_.runtimeLimits);
  if (!loaded) {
    removeDirectory();
    GLEDITOR_LOG_DEBUG("vortex.library", "{}", loaded.error().message);
    return false;
  }
  const auto &closure = loaded->closure;
  if (!closure.recordedId || *closure.recordedId != closure.id) {
    removeDirectory();
    GLEDITOR_LOG_DEBUG("vortex.library",
                       "the package's module hashes to {}, not its id row",
                       closure.id.hex());
    return false;
  }
  // One generation per id: a module the arena already has is not imported.
  if (const auto dims = abi::findModuleDimensions(primary_.core);
      dims && abi::findModuleById(primary_.core, *dims, closure.id)) {
    removeDirectory();
    return true;
  }
  auto imported =
      abi::importCells(primary_.core, loaded->manifold, *loaded->reader,
                       {.order      = closure.copySet,
                        .dimensions = loaded->dimensions,
                        .sourceHome = loaded->manifold.home()});
  removeDirectory();
  if (!imported || imported->modules.size() != 1) {
    GLEDITOR_LOG_DEBUG("vortex.library", "{}",
                       imported ? std::string{"the package holds no one module"}
                                : imported.error().fault.message);
    return false;
  }
  if (const auto published =
          abi::publishModule(primary_.core, imported->modules.front());
      !published) {
    GLEDITOR_LOG_DEBUG("vortex.library", "{}", published.error().message);
    return false;
  }
  return true;
}

bool VortexHost::importLibrary(const xanadu::Store &store) {
  const auto imported = primary_.stdlib.importModuleFromStore(store);
  if (!imported) {
    GLEDITOR_LOG_DEBUG("vortex.library", "{}", imported.error().message);
    return false;
  }
  // The importer publishes nothing; each module becomes visible by its one
  // link onto the d.stdlib rank, in the library's rank order.
  for (const CellRef module : *imported) {
    if (const auto published = abi::publishModule(primary_.core, module);
        !published) {
      GLEDITOR_LOG_DEBUG("vortex.library", "{}", published.error().message);
      return false;
    }
  }
  return true;
}

bool VortexHost::hasCustomAction(std::string_view actionName) const {
  return customActionRoutines_.contains(std::string(actionName)) ||
         macroRegistry_.contains(std::string(actionName));
}

void VortexHost::registerActionRoutine(std::string_view actionName,
                                       CellRef routineOp) {
  customActionRoutines_[std::string(actionName)] = routineOp;
}

void VortexHost::registerActionMacro(std::string_view actionName,
                                     std::string_view vqlExpr) {
  macroRegistry_[std::string(actionName)] = std::string(vqlExpr);
}

std::optional<CellRef>
VortexHost::exportedEntry(const std::string_view module,
                          const std::string_view symbol) const {
  const auto &core = primary_.core;
  const auto dims  = abi::findModuleDimensions(core);
  if (!dims) return std::nullopt;
  const auto cell = abi::findModuleByPath(core, module);
  if (!cell) return std::nullopt;
  const auto found =
      abi::resolveExport(core, *dims, *cell, std::string{symbol});
  if (!found) return std::nullopt;
  return abi::exportEntry(core, *found);
}

std::optional<CellRef>
VortexHost::actionEntry(const std::string_view action) const {
  // The keymap spells an action as a module path, "/", and an export name.
  // A path may hold "/" itself, so the action is matched against each live
  // module's path rather than split at a separator.
  for (const CellRef module : rankAfter(primary_.arena, primary_.core.home(),
                                        primary_.core.dims().stdlib)) {
    const std::string path = primary_.arena.textOf(module);
    if (action.size() <= path.size() || !action.starts_with(path) ||
        action[path.size()] != '/')
      continue;
    if (const auto entry = exportedEntry(path, action.substr(path.size() + 1)))
      return entry;
  }
  return std::nullopt;
}

std::vector<std::string> VortexHost::availableModules() const {
  return primary_.stdlib.modules();
}

std::vector<std::string>
VortexHost::symbolsInModule(std::string_view modulePath) const {
  return primary_.stdlib.symbolsInModule(modulePath);
}

std::optional<CellRef>
VortexHost::cloneSymbolToChain(std::string_view symbolPath,
                               CellRef targetCell) {
  // An opcode of the palette becomes a real opcode cell, which a text cell
  // spelled like one never was.
  if (const auto row = opcodeInfoLabelled(symbolPath)) {
    const CellRef op = primary_.vm.mintOpcode(row->kind, symbolPath);
    if (targetCell != noCell && primary_.arena.contains(targetCell)) {
      primary_.core.setLink(targetCell, primary_.core.dims().step,
                            DimVector::POS, op);
    }
    return op;
  }
  return actionEntry(symbolPath).and_then([&](const CellRef sym) {
    return primary_.stdlib.zzCloneToChain(sym, targetCell);
  });
}

xanadu::vql::CompilationResult VortexHost::compileAndAttachVQL(
    std::string_view queryString, CellRef targetCell,
    std::string_view attachDimension, DimVector dir, bool spawnThread) {
  const xanadu::vql::CompilationOptions options;
  auto result = vqlCompiler_.compile(queryString, options);
  if (!result.success || !result.entryOpcode) {
    return result;
  }

  if (targetCell != noCell && primary_.arena.contains(targetCell)) {
    const DimRef dim = resolveDimRef(attachDimension);
    primary_.core.setLink(targetCell, dim, dir, *result.entryOpcode);
  }

  if (spawnThread) {
    primary_.vm.spawnCursor(*result.entryOpcode, "vql_exec");
  }

  return result;
}

std::string toString(const HostPromoteError &error) {
  return std::visit(
      [](const auto &reason) -> std::string {
        using Reason = std::decay_t<decltype(reason)>;
        if constexpr (std::is_same_v<Reason, MissingEntryOpcode>) {
          return reason.entry
                     ? "entry opcode " + std::to_string(*reason.entry) +
                           " is not a cell of the host's arena"
                     : std::string{"no entry opcode"};
        } else if constexpr (std::is_same_v<Reason,
                                            RelocationCollectionFailed>) {
          return "cannot promote program: " + reason.what;
        } else if constexpr (std::is_same_v<Reason, NothingPromoted>) {
          return "promote wrote no cell for the program";
        } else {
          return zigzag::toString(reason);
        }
      },
      error);
}

std::expected<zigzag::Promoted, HostPromoteError>
VortexHost::promoteAndAttachToStore(CellRef entryOpcode,
                                    CellRef persistentTarget,
                                    std::string_view attachDimension,
                                    DimVector dir, xanadu::Store &store,
                                    const xanadu::MicroversionId &parent) {
  if (entryOpcode == noCell || !primary_.arena.contains(entryOpcode)) {
    return std::unexpected(MissingEntryOpcode{
        .entry = entryOpcode == noCell ? std::nullopt
                                       : std::optional<CellRef>{entryOpcode}});
  }

  // An operand slot is a reference cell naming its operand, which no link
  // reaches, and so is every cell that names another (descriptor records, a
  // cursor's program counter). exportProgram's walk finds what each reference
  // cell names (and refuses, by name, what no road can carry), so the two
  // persistence roads share one relocation map instead of each growing its
  // own.
  ProgramRelocations relocations;
  try {
    const std::array<CellRef, 1> entry{entryOpcode};
    relocations = collectProgramRelocations(primary_.core, primary_.vm, entry);
  } catch (const std::runtime_error &refusal) {
    GLEDITOR_LOG_WARN("vortex.edit", "cannot promote program: {}",
                      refusal.what());
    return std::unexpected(RelocationCollectionFailed{refusal.what()});
  }
  // A reference cell, an operand slot among them, is vouched for: promote
  // follows it to what it names when a link reaches the holder, so a program's
  // operands and a shape's boxes travel with it and unreachable ones are left
  // behind.
  std::vector<CellRef> holders;
  for (const auto &[holder, target] : relocations.referenceHolders)
    holders.push_back(holder);
  // The opcodes find their dimensions by name on the d.dims rank, which
  // export carries whole with the arena; promote has the dimensions this
  // session minted onto the store's rank so a core over the reload finds them.
  // The arena's own rank is the one list of them: a dimension is a cell.
  std::vector<CellRef> carried;
  for (const CellRef dim :
       zigzag::rankAfter(primary_.arena, primary_.core.dims().dims,
                         primary_.core.dims().dims))
    if (zigzag::isEphemeral(dim)) carried.push_back(dim);
  auto promoted =
      zigzag::promote(store, parent, primary_.arena, entryOpcode,
                      zigzag::PromotionBudget{
                          .maxOps = config_.runtimeLimits.moduleMaxClosureCells,
                          .relocatedHandles  = holders,
                          .carriedDimensions = carried});
  if (!promoted) {
    GLEDITOR_LOG_WARN("vortex.edit", "cannot promote program: {}",
                      zigzag::toString(promoted.error()));
    return std::unexpected(promoted.error());
  }
  if (promoted->cells.empty()) return std::unexpected(NothingPromoted{});
  if (persistentTarget != noCell && persistentTarget != zigzag::noCell) {
    auto manifold     = store.rebuildManifold(promoted->version);
    const auto attach = zigzag::DimensionRegistry::instance().getOrCreate(
        store, promoted->version, manifold, attachDimension);
    if (!attach) {
      // The program is persisted either way; with no dimension to hang it
      // on it stays unattached rather than linked along noCell, which is an
      // operation every fold would refuse.
      GLEDITOR_LOG_WARN("vortex.edit", "cannot attach promoted program: {}",
                        zigzag::toString(attach.error()));
      return std::move(*promoted);
    }
    const DimRef dimRef = *attach;
    manifold.advanceOrRefold(store, promoted->version);
    const CellRef persistentEntryOp = promoted->cells.front();
    promoted->version = store.setLink(promoted->version, persistentTarget,
                                      dimRef, dir, persistentEntryOp);
  }

  return std::move(*promoted);
}

VortexHost *
VortexHost::setVQLExecutionOptions(xanadu::vql::QueryExecutionOptions options) {
  vqlOptions_ = options;
  return this;
}

std::expected<std::vector<CellRef>, xanadu::vql::QueryExecutionError>
VortexHost::executeVQLChecked(std::string_view query,
                              const std::vector<CellRef> &contextCells) {
  xanadu::vql::QueryExecutor executor(vqlEngine_, primary_.vm, vqlOptions_);
  return executor.execute(query, contextCells);
}

std::vector<CellRef>
VortexHost::executeVQL(std::string_view queryOrWeave,
                       const std::vector<CellRef> &contextCells) {
  auto result = executeVQLChecked(queryOrWeave, contextCells);
  if (result) return std::move(*result);
  GLEDITOR_LOG_WARN("vql.execute", "{}", result.error().message);
  return {};
}

std::vector<std::vector<std::string>> VortexHost::executeVQLBatchParallel(
    const std::vector<std::string> &queries,
    gleditor::cpp26::function_ref<void(WorkerContext &, std::size_t)> prepare) {
  std::vector<std::vector<std::string>> results(queries.size());
  if (queries.empty()) {
    return results;
  }

  // One worker context per query, each overlaying the shared frozen base.
  // Building them up front (serially) keeps makeWorkerContext single-threaded;
  // the parallel phase only touches each context's own arena.
  std::vector<WorkerContext *> contexts;
  contexts.reserve(queries.size());
  for (std::size_t i = 0; i < queries.size(); ++i) {
    contexts.push_back(&makeWorkerContext());
  }

  // Runs query i on context i: populate its ephemeral cells, then evaluate the
  // query on a VQLEngine bound to that context's core, rendering results to
  // context-independent strings so the batch is comparable and deterministic.
  const auto runOne = [&](std::size_t i) {
    WorkerContext &ctx = *contexts[i];
    prepare(ctx, i);
    xanadu::vql::VQLEngine engine(ctx.core);
    engine.setShapeLimits(config_.shapeLimits);
    xanadu::vql::QueryExecutor executor(engine, ctx.vm, vqlOptions_);
    const auto execution = executor.execute(queries[i]);
    const auto cells     = execution ? *execution : std::vector<CellRef>{};
    std::vector<std::string> rendered;
    rendered.reserve(cells.size());
    for (const CellRef c : cells) {
      // Render each result cell to a context-independent string so the batch
      // is comparable across worker arenas and deterministic.
      const CellValue v = ctx.core.render(c).value();
      rendered.push_back(std::visit(
          [](const auto &held) -> std::string {
            using T = std::remove_cvref_t<decltype(held)>;
            if constexpr (std::is_same_v<T, std::string>) {
              return held;
            } else if constexpr (std::is_same_v<T, bool>) {
              return held ? "true" : "false";
            } else if constexpr (std::is_same_v<T, CellReference>) {
              return "#" + std::to_string(held.cell);
            } else if constexpr (std::is_same_v<T, Absent>) {
              return std::string{absentText};
            } else {
              return std::to_string(held);
            }
          },
          v));
    }
    results[i] = std::move(rendered);
  };

  if (workerPool_ != nullptr && queries.size() > 1 &&
      workerPool_->parallelism() > 1) {
    workerPool_->run(static_cast<std::uint32_t>(queries.size()),
                     [&](std::uint32_t i) { runOne(i); });
  } else {
    for (std::size_t i = 0; i < queries.size(); ++i) {
      runOne(i);
    }
  }
  return results;
}

std::optional<CellRef>
VortexHost::navigatePath(std::string_view pathExpr,
                         std::optional<CellRef> currentFocus) {
  try {
    std::string query(pathExpr);
    while (!query.empty() &&
           std::isspace(static_cast<unsigned char>(query.front()))) {
      query.erase(query.begin());
    }
    while (!query.empty() &&
           std::isspace(static_cast<unsigned char>(query.back()))) {
      query.pop_back();
    }
    if (query.empty()) {
      return std::nullopt;
    }

    std::vector<CellRef> ctx;
    if (currentFocus) ctx.push_back(*currentFocus);
    const auto execution = executeVQLChecked(query, ctx);
    if (!execution) {
      GLEDITOR_LOG_WARN("vql.execute", "{}", execution.error().message);
      return std::nullopt;
    }
    const auto &results = *execution;
    if (!results.empty() && results.front() != noCell) {
      return results.front();
    }
  } catch (const std::exception &err) {
    std::cerr << "VortexHost::navigatePath error: " << err.what() << "\n";
  }
  return std::nullopt;
}

VortexHost::ScriptResult
VortexHost::executeScript(std::string_view script,
                          std::optional<CellRef> contextCell,
                          xanadu::Store *store) {
  ScriptResult res;
  try {
    std::string_view trimmed = script;
    while (!trimmed.empty() &&
           std::isspace(static_cast<unsigned char>(trimmed.front()))) {
      trimmed.remove_prefix(1);
    }
    while (!trimmed.empty() &&
           std::isspace(static_cast<unsigned char>(trimmed.back()))) {
      trimmed.remove_suffix(1);
    }
    if (trimmed.empty()) {
      res.message = "Empty script";
      return res;
    }

    if (trimmed.starts_with(')') || trimmed.starts_with(":vpl ") ||
        trimmed.starts_with("vpl:")) {
      res = executeVPL(trimmed);
      if (store && !res.affectedCells.empty()) {
        for (CellRef c : res.affectedCells) {
          if (zigzag::isEphemeral(c)) {
            if (const auto kept = zigzag::promote(
                    *store, store->primaryCurrentVersion(), primary_.arena, c);
                !kept) {
              // The result stays in the arena, and the store does not have it.
              GLEDITOR_LOG_WARN("vortex.edit",
                                "cell {} was not written to the store: {}", c,
                                zigzag::toString(kept.error()));
            }
          }
        }
      }
      return res;
    }

    if (trimmed.starts_with(":logic ") || trimmed.starts_with(":query ") ||
        trimmed.starts_with(":solve ") || trimmed.starts_with("?- ")) {
      std::string_view q = trimmed;
      if (trimmed.starts_with(":logic ") || trimmed.starts_with(":query ") ||
          trimmed.starts_with(":solve ")) {
        // All three command prefixes happen to be 7 characters; "?- " (the
        // fourth form checked above) is Prolog's own query syntax and is
        // left in place rather than stripped.
        q.remove_prefix(7);
      }
      const auto solutions = solveLogic(q);
      if (!solutions) {
        res.message = "Logic error: " + solutions.error().message;
        return res;
      }
      res.success = !solutions->empty();
      res.message =
          std::format("Logic query returned {} solution(s)", solutions->size());
      for (const auto &sol : *solutions) {
        for (const auto &[name, cell] : sol.bindings) {
          res.affectedCells.push_back(cell);
        }
      }
      return res;
    }

    std::vector<CellRef> ctx;
    if (contextCell) ctx.push_back(*contextCell);
    const auto execution = executeVQLChecked(trimmed, ctx);
    if (!execution) {
      res.message = execution.error().message;
      return res;
    }
    const auto &cells = *execution;

    res.affectedCells = cells;
    res.success       = true;
    res.message = std::format("Executed VQL ({} cells affected)", cells.size());

    if (store && !cells.empty()) {
      for (CellRef c : cells) {
        if (zigzag::isEphemeral(c)) {
          if (const auto kept = zigzag::promote(
                  *store, store->primaryCurrentVersion(), primary_.arena, c);
              !kept) {
            // The result stays in the arena, and the store does not have it.
            GLEDITOR_LOG_WARN("vortex.edit",
                              "cell {} was not written to the store: {}", c,
                              zigzag::toString(kept.error()));
          }
        }
      }
    }
  } catch (const std::exception &err) {
    res.success = false;
    res.message = std::string("Script Error: ") + err.what();
  }
  return res;
}

VortexHost::ScriptResult VortexHost::executeVPL(std::string_view expr) {
  ScriptResult res;
  try {
    std::string_view trimmed = expr;
    while (!trimmed.empty() &&
           std::isspace(static_cast<unsigned char>(trimmed.front()))) {
      trimmed.remove_prefix(1);
    }
    while (!trimmed.empty() &&
           std::isspace(static_cast<unsigned char>(trimmed.back()))) {
      trimmed.remove_suffix(1);
    }
    if (trimmed.starts_with(":vpl ")) {
      trimmed.remove_prefix(5);
    } else if (trimmed.starts_with("vpl:")) {
      trimmed.remove_prefix(4);
    } else if (trimmed.starts_with(')')) {
      trimmed.remove_prefix(1);
    }
    while (!trimmed.empty() &&
           std::isspace(static_cast<unsigned char>(trimmed.front()))) {
      trimmed.remove_prefix(1);
    }
    if (trimmed.empty()) {
      res.message = "Empty VPL expression";
      return res;
    }

    auto execution = vplExecutor_->execute(trimmed);
    if (!execution) {
      res.message = "VPL Error: " + execution.error().message;
      return res;
    }
    auto view         = std::move(execution->view);
    res.affectedCells = view.collectCells(primary_.arena);
    res.success       = true;
    if (view.isScalar()) {
      if (view.isString()) {
        res.message = std::format("VPL Result: \"{}\"", view.scalarString());
      } else if (view.isFloat()) {
        res.message = std::format("VPL Result: {}", view.scalarFloat());
      } else {
        res.message = std::format("VPL Result: {}", view.scalarInt());
      }
    } else {
      auto sh              = view.shape(primary_.arena);
      std::string shapeStr = "[";
      for (std::size_t i = 0; i < sh.size(); ++i) {
        if (i > 0) {
          shapeStr += ", ";
        }
        shapeStr += std::to_string(sh[i]);
      }
      shapeStr += "]";
      res.message = std::format("VPL Result: shape {} ({} cells)", shapeStr,
                                res.affectedCells.size());
    }
  } catch (const std::exception &err) {
    res.success = false;
    res.message = std::string("VPL Error: ") + err.what();
  }
  return res;
}

std::expected<std::vector<LogicSolution>, LogicQueryError>
VortexHost::solveLogic(std::string_view goalQuery, std::size_t maxSolutions) {
  try {
    xanadu::vprolog::Compiler compiler(primary_.core);
    auto query = compiler.compileQuery(goalQuery);
    if (query.goals.empty()) {
      return {};
    }
    primary_.stdlib.setLogicCycleBudget(config_.logicMaxCycles);
    return primary_.stdlib.solveQuery(query.goals, compiler.customPredicates(),
                                      maxSolutions);
  } catch (const std::exception &err) {
    GLEDITOR_LOG_DEBUG("vortex.logic", "solveLogic failed: {}", err.what());
    return std::unexpected(LogicQueryError{err.what()});
  }
}

std::vector<std::expected<std::vector<std::string>, LogicQueryError>>
VortexHost::solveLogicBatchParallel(const std::vector<std::string> &goalQueries,
                                    std::size_t maxSolutions) {
  std::vector<std::expected<std::vector<std::string>, LogicQueryError>> results(
      goalQueries.size());
  if (goalQueries.empty()) {
    return results;
  }

  // Render one solution's variable bindings to a stable, context-independent
  // string so solutions compare across worker arenas: "name=value" pairs
  // sorted by variable name, joined. The strings come from
  // LogicSolution::formatted, which the solver renders while the bindings are
  // live: solve() releases its arena mark before returning, so the binding
  // cells themselves no longer exist by the time this runs.
  const auto renderSolution = [](WorkerContext &,
                                 const LogicSolution &sol) -> std::string {
    std::vector<std::string> parts;
    parts.reserve(sol.formatted.size());
    for (const auto &[name, value] : sol.formatted)
      parts.push_back(name + "=" + value);
    std::ranges::sort(parts);
    std::string joined;
    for (std::size_t i = 0; i < parts.size(); ++i) {
      if (i != 0) {
        joined += ';';
      }
      joined += parts[i];
    }
    return joined;
  };

  // Solve query i on worker context ctx: compile the query in that context's
  // core, solve on that context's stdlib, render each solution. Everything --
  // the clause database, the arena trail, mark/release -- stays inside ctx.
  const auto runOne = [&](std::size_t i, WorkerContext &ctx) {
    std::vector<std::string> rendered;
    try {
      xanadu::vprolog::Compiler compiler(ctx.core);
      auto query = compiler.compileQuery(goalQueries[i]);
      if (query.goals.empty()) {
        results[i] = std::vector<std::string>{};
        return;
      }
      ctx.stdlib.setLogicCycleBudget(config_.logicMaxCycles);
      auto sols = ctx.stdlib.solveQuery(
          query.goals, compiler.customPredicates(), maxSolutions);
      rendered.reserve(sols.size());
      for (const auto &sol : sols) {
        rendered.push_back(renderSolution(ctx, sol));
      }
    } catch (const std::exception &err) {
      GLEDITOR_LOG_DEBUG("vortex.logic", "solveLogicBatchParallel failed: {}",
                         err.what());
      results[i] = std::unexpected(LogicQueryError{err.what()});
      return;
    }
    results[i] = std::move(rendered);
  };

  // Opt-in gate: default off runs serially on the primary context, so serial
  // vprolog behaviour is unchanged. On, with a pool, fans one query per worker
  // context; results stay in submission order regardless of completion order.
  if (config_.orParallelSearch && workerPool_ != nullptr &&
      goalQueries.size() > 1 && workerPool_->parallelism() > 1) {
    std::vector<WorkerContext *> contexts;
    contexts.reserve(goalQueries.size());
    for (std::size_t i = 0; i < goalQueries.size(); ++i) {
      contexts.push_back(&makeWorkerContext());
    }
    workerPool_->run(static_cast<std::uint32_t>(goalQueries.size()),
                     [&](std::uint32_t i) { runOne(i, *contexts[i]); });
  } else {
    for (std::size_t i = 0; i < goalQueries.size(); ++i) {
      runOne(i, primary_);
    }
  }
  return results;
}

namespace {
/// Files a macro as a member of the keymap's `macro` group. The group path is
/// given, not parsed out of the name, so a macro called "a.b" is one macro.
xanadu::MicroversionId persistMacro(xanadu::Store &store,
                                    const xanadu::MicroversionId parent,
                                    const std::string_view name,
                                    const std::string_view vqlExpr) {
  xanadu::SettingSpec spec{
      .name    = std::string(name),
      .notes   = "User macro: " + std::string(name),
      .schemas = {{.expectedTypes = {"string"},
                   .defaultValues = {std::string{vqlExpr}}}},
      .groupPath =
          std::vector<std::string>{std::string{xanadu::kKeymapMacroGroup}}};
  auto version = xanadu::ensureSetting(store, parent, spec);
  const std::array group{std::string{xanadu::kKeymapMacroGroup}};
  return xanadu::setSettingIn(store, version, group, name,
                              std::string(vqlExpr));
}
} // namespace

bool VortexHost::defineMacro(std::string_view name, std::string_view vqlExpr,
                             xanadu::Store *persistStore) {
  macroRegistry_[std::string(name)] = std::string(vqlExpr);

  if (persistStore) {
    try {
      auto parent = persistStore->primaryCurrentVersion();
      if (!persistStore->homeCell()) {
        parent = xanadu::initializeSystemStoreGenesis(
            *persistStore, xanadu::SystemDocKind::Keymap, parent);
      } else {
        if (!hasKeymapGroups(*persistStore, parent)) {
          parent = xanadu::initializeSystemStoreGenesis(
              *persistStore, xanadu::SystemDocKind::Keymap, parent);
        }
      }
      parent = persistMacro(*persistStore, parent, name, vqlExpr);
      persistStore->repointCurrentVersion(parent);
      return true;
    } catch (const std::exception &err) {
      std::cerr << "VortexHost: failed to persist macro " << name << ": "
                << err.what() << "\n";
      return false;
    }
  }
  return true;
}

void VortexHost::loadMacrosFromStore(const xanadu::Store &keymapStore) {
  if (keymapStore.opCount() == 0 || !keymapStore.homeCell()) {
    return;
  }
  const auto model = xanadu::SystemStoreModel::fromStore(keymapStore);
  for (const auto &s : model.settings()) {
    // Membership is the group cell the setting hangs from, not its spelling.
    if (s.groupPath.size() == 1 &&
        s.groupPath.front() == xanadu::kKeymapMacroGroup) {
      macroRegistry_[s.leafName] = s.value.asString(0);
    }
  }
}

xanadu::MicroversionId VortexHost::saveMacroToStore(
    std::string_view macroName, std::string_view vqlExpr,
    std::string_view keyBinding, xanadu::Store &keymapStore) {
  macroRegistry_[std::string(macroName)] = std::string(vqlExpr);
  auto parent                            = keymapStore.primaryCurrentVersion();
  if (!keymapStore.homeCell()) {
    parent = xanadu::initializeSystemStoreGenesis(
        keymapStore, xanadu::SystemDocKind::Keymap, parent);
  } else {
    if (!hasKeymapGroups(keymapStore, parent)) {
      parent = xanadu::initializeSystemStoreGenesis(
          keymapStore, xanadu::SystemDocKind::Keymap, parent);
    }
  }
  parent = persistMacro(keymapStore, parent, macroName, vqlExpr);
  if (!keyBinding.empty()) {
    // Outside every group and taken verbatim, so a macro whose name happens to
    // read like a group path ("macro.x") is still one binding, not a macro.
    xanadu::SettingSpec bindSpec{
        .name      = std::string(macroName),
        .notes     = "Key binding for macro " + std::string(macroName),
        .schemas   = {{.expectedTypes = {"string"},
                       .defaultValues = {std::string{keyBinding}}}},
        .groupPath = std::vector<std::string>{}};
    parent = xanadu::ensureSetting(keymapStore, parent, bindSpec);
    parent = xanadu::setSettingIn(keymapStore, parent, {}, macroName,
                                  std::string(keyBinding));
  }
  keymapStore.repointCurrentVersion(parent);
  return parent;
}

std::optional<std::string> VortexHost::getMacro(std::string_view name) const {
  auto it = macroRegistry_.find(std::string(name));
  if (it != macroRegistry_.end()) {
    return it->second;
  }
  return std::nullopt;
}

std::vector<std::string> VortexHost::listMacros() const {
  std::vector<std::string> names;
  names.reserve(macroRegistry_.size());
  for (const auto &[name, _] : macroRegistry_) {
    names.push_back(name);
  }
  std::ranges::sort(names);
  return names;
}

} // namespace zigzag::vortex
