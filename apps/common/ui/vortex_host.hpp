/**
 * @file vortex_host.hpp
 * @brief Standardized public interface bridging the Vortex runtime, standard
 * library, and VQL into Zigzag and Xuzz applications.
 */
#ifndef COMMON_UI_VORTEX_HOST_HPP
#define COMMON_UI_VORTEX_HOST_HPP

#include <cstdint>
#include <deque>
#include <expected>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <variant>
#include <vector>

#include "common/xanadu/microversion.hpp"
#include "common/xanadu/store.hpp"
#include "common/xanadu/system_docs.hpp"
#include "common/xanadu/vortex/module_package.hpp"
#include "common/xanadu/vortex/runtime_limits.hpp"
#include "common/xanadu/vortex/vortex_core.hpp"
#include "common/xanadu/vortex/vortex_stdlib.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"
#include "common/xanadu/vortex/vortex_worker_pool.hpp"
#include "common/xanadu/vortex/worker_context.hpp"
#include "common/xanadu/vpl/execution.hpp"
#include "common/xanadu/vprolog/compiler.hpp"
#include "common/xanadu/vql/compiler.hpp"
#include "common/xanadu/vql/execution.hpp"
#include "common/xanadu/vql/vql_engine.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"
#include "common/xanadu/zigzag/manifold.hpp"
#include "common/xanadu/zigzag/zzstructure.hpp"

namespace zigzag::vortex {

using AppActionDelegate = std::function<bool(
    std::string_view action, std::optional<CellRef> focusCell,
    ViewAxisBinding &axes, std::optional<CellRef> &newFocusOut)>;

/// Why a logic query produced no answer at all, as opposed to no solutions.
struct LogicQueryError {
  std::string message;
  bool operator==(const LogicQueryError &) const = default;
};

/// promoteAndAttachToStore() was given no entry opcode, or one the host's
/// arena does not hold.
struct MissingEntryOpcode {
  std::optional<CellRef> entry; ///< what it was given, when it was a cell
};
/// The walk that finds what a program's reference cells name refused; what()
/// of the refusal says which cell no road can carry.
struct RelocationCollectionFailed {
  std::string what;
};
/// promote() succeeded and minted no cell for the program.
struct NothingPromoted {};

/// Why promoteAndAttachToStore() wrote nothing: the host's own cases, or
/// promote()'s typed refusal unwrapped.
using HostPromoteError =
    std::variant<MissingEntryOpcode, RelocationCollectionFailed,
                 NothingPromoted, PromoteRefusal>;

/// A sentence naming the reason, for logs and messages.
[[nodiscard]] std::string toString(const HostPromoteError &error);

struct VortexHostConfig {
  std::size_t schedulerCycleBudget{1000};
  std::size_t gcIntervalFrames{300};
  std::string commandPromptHotkey{":"};
  std::string paletteHotkey{"F4"};
  std::string defaultBundle{"Execution"};
  /// Worker thread count for data-parallel execution; 0 probes
  /// std::thread::hardware_concurrency(), 1 is caller-only (no threads).
  std::size_t workerThreads{0};
  /// Minimum element count before map/filter/fold fans across workers;
  /// smaller arrays run serially.
  std::size_t parallelThreshold{1024};

  /// Opt-in: run vprolog OR-parallel logic search across worker contexts.
  /// Default false; serial search is unchanged (vortex-multithreading-study.md
  /// §6.4 / design/vicon-andor-parallelism.md).
  bool orParallelSearch{false};

  /// VM cycles one logic solve may spend (`vortex.logic_max_cycles`).
  std::size_t logicMaxCycles{kDefaultLogicCycleBudget};

  /// Ceilings every VQL shape and rootless path this host compiles is held to
  /// (`vql.shape.max_rules`, `vql.shape.max_depth`, `vql.path.max_steps`).
  zigzag::vortex::ShapeLimits shapeLimits{};

  /// The module ABI's fourteen limits (`vortex.module.*`, `vortex.abi.*`,
  /// `vortex.call.*`, `vortex.goal.max_iterations`,
  /// `vortex.mesh.max_artifact_nodes`). The host applies the two its stdlib
  /// reads, call cycles and goal iterations, to every context it holds.
  zigzag::vortex::RuntimeLimits runtimeLimits{};

  /// Activation frames a VM of this host may nest
  /// (`vortex.frame.max_depth`).
  std::size_t frameMaxDepth{zigzag::vortex::defaultFrameMaxDepth};

  [[nodiscard]] static VortexHostConfig fromStore(const xanadu::Store &store);
};

/**
 * @class VortexHost
 * @brief Standardized public interface coordinating VortexCore, VortexVM,
 *        VortexStdLib, VQLEngine, and VQLCompiler over an ArenaManifold
 * overlay.
 */
class VortexHost {
public:
  explicit VortexHost(const Manifold *baseManifold = nullptr);
  ~VortexHost() = default;

  VortexHost(const VortexHost &)            = delete;
  VortexHost &operator=(const VortexHost &) = delete;
  VortexHost(VortexHost &&)                 = delete;
  VortexHost &operator=(VortexHost &&)      = delete;

  // -- Binding & Overlay Lifecycle --------------------------------------------
  void bindManifold(const Manifold *baseManifold);
  void bindStore(xanadu::Store *store);

  [[nodiscard]] const ArenaManifold &arena() const noexcept {
    return primary_.arena;
  }
  [[nodiscard]] ArenaManifold &arena() noexcept { return primary_.arena; }
  [[nodiscard]] const VortexCore &core() const noexcept {
    return primary_.core;
  }
  [[nodiscard]] VortexCore &core() noexcept { return primary_.core; }
  [[nodiscard]] const VortexVM &vm() const noexcept { return primary_.vm; }
  [[nodiscard]] VortexVM &vm() noexcept { return primary_.vm; }
  [[nodiscard]] const VortexStdLib &stdlib() const noexcept {
    return primary_.stdlib;
  }
  [[nodiscard]] VortexStdLib &stdlib() noexcept { return primary_.stdlib; }

  // -- Stage 1: movable worker contexts ---------------------------------------
  /// The host's primary worker context: the one the caller runs on today.
  /// Every existing accessor above delegates to it, so single-context
  /// behaviour is unchanged (vortex-multithreading-study.md §3.3).
  [[nodiscard]] WorkerContext &primaryContext() noexcept { return primary_; }
  [[nodiscard]] const WorkerContext &primaryContext() const noexcept {
    return primary_;
  }

  /// Construct an additional worker context overlaying the SAME shared base
  /// Manifold as the primary (copy-on-write), owned by the host and returned
  /// by reference. Stage 1 only lets the host *hold* more than one; it starts
  /// no thread and the caller still drives execution. The worker pool
  /// (Stage 2/3) is what will step these concurrently. The returned reference
  /// is stable (the contexts live in a node-stable container).
  WorkerContext &makeWorkerContext();

  /// How many worker contexts the host holds, including the primary (>= 1).
  [[nodiscard]] std::size_t workerContextCount() const noexcept {
    return 1 + extraContexts_.size();
  }
  [[nodiscard]] const xanadu::vql::VQLEngine &vqlEngine() const noexcept {
    return vqlEngine_;
  }
  [[nodiscard]] xanadu::vql::VQLEngine &vqlEngine() noexcept {
    return vqlEngine_;
  }
  [[nodiscard]] const xanadu::vql::VQLCompiler &vqlCompiler() const noexcept {
    return vqlCompiler_;
  }
  [[nodiscard]] xanadu::vql::VQLCompiler &vqlCompiler() noexcept {
    return vqlCompiler_;
  }
  [[nodiscard]] const xanadu::vpl::Executor &vplExecutor() const noexcept {
    return *vplExecutor_;
  }
  [[nodiscard]] xanadu::vpl::Executor &vplExecutor() noexcept {
    return *vplExecutor_;
  }

  VortexHost *setAppActionDelegate(AppActionDelegate delegate) {
    appActionDelegate_ = std::move(delegate);
    return this;
  }
  [[nodiscard]] const AppActionDelegate &appActionDelegate() const noexcept {
    return appActionDelegate_;
  }

  // -- Configuration ----------------------------------------------------------
  VortexHost *setConfig(VortexHostConfig config) {
    config_ = std::move(config);
    vqlEngine_.setShapeLimits(config_.shapeLimits);
    // Rebuild the data-parallel worker pool so a worker_threads change takes
    // effect immediately (Stage 2/4).
    applyParallelConfig();
    applyRuntimeLimits(primary_.stdlib);
    applyFrameDepth(primary_.vm);
    return this;
  }
  [[nodiscard]] const VortexHostConfig &config() const noexcept {
    return config_;
  }
  void loadConfigFromStore(const xanadu::Store &store);

  // -- Process Scheduler & Services -------------------------------------------
  /// Steps all active cursors along d.cursors within the cycle budget.
  std::size_t
  stepScheduler(std::optional<std::size_t> cycleBudget = std::nullopt);

  /// Daemon cursor for background reachability GC.
  [[nodiscard]] std::optional<CellRef> gcCursor() const noexcept {
    return gcCursor_;
  }

  /// Triggers an immediate topological GC sweep and compaction pass.
  std::size_t triggerGarbageCollection();

  // -- Keymap Action Dispatching ----------------------------------------------
  /**
   * @brief Dispatches a named action through native Vortex standard library
   *        routines or registered VQL macros.
   *
   * @param actionName The action identifier (e.g. "step-x-pos", "insert-cell").
   * @param focusCell The currently focused cell, if the visualizer has one.
   * @param axes The active X, Y, Z view axis bindings.
   * @param newFocusOut Out parameter populated with updated focus cell if
   * moved.
   * @return true if the action was handled by a Vortex routine or macro.
   */
  bool dispatchAction(std::string_view actionName);
  bool dispatchAction(std::string_view actionName,
                      std::optional<CellRef> focusCell, ViewAxisBinding &axes,
                      std::optional<CellRef> &newFocusOut);
  bool dispatchAction(std::string_view actionName,
                      std::optional<CellRef> focusCell,
                      const ViewAxisBinding &axes,
                      std::optional<CellRef> &newFocusOut);
  /**
   * @brief Runs a routine whose arguments are separate values, as a keymap
   *        binding stores them (one cell each on d.args).
   *
   * `view` (also `std:ui/view`) takes exactly three axis names. A routine given
   * arguments it does not take is refused, not run with them dropped; one with
   * none is an ordinary action.
   */
  bool dispatchCall(std::string_view routine, std::span<const std::string> args,
                    ViewAxisBinding &axes);
  /**
   * @brief Runs the native routine an action names over @p args, for the
   *        `:call` command (`std:array/tally`, `std:zigzag/step`, ...).
   *
   * The action is matched against each module's path, as actionEntry does,
   * and the export resolved by its whole key. A routine that is not a native
   * one is refused by name: running a wing routine under budgets and faults
   * is a module Context's work (vortex-module-abi.md §13.1).
   */
  [[nodiscard]] std::expected<std::vector<CellValue>, std::string>
  callRoutine(std::string_view action, std::span<const CellValue> args);
  void setView(ViewAxisBinding &axes, std::string_view dimX,
               std::string_view dimY, std::string_view dimZ);

  // -- Sovereign Store Library Packaging (Zero YAML) --------------------------
  /// Writes one module as a `.xuzzpkg` module package (module ABI §6.8):
  /// promoted into a store of its own, its text bundled as fragments, signed
  /// with librarySigner(). Exporting an installer module builds its tables
  /// first (§7.10), so it writes to the primary arena.
  bool exportLibrary(std::string_view moduleName,
                     const std::string &destinationPath);
  /// Writes every module, one promote and one publication link each, into a
  /// library store directory.
  bool exportStandardLibrary(const std::string &destinationPath);
  /// Imports a `.xuzzpkg` module package (a file), through the loader's
  /// seven checks, or a library store directory, and publishes its modules.
  bool importLibrary(const std::string &sourcePath);
  bool importLibrary(const xanadu::Store &store);
  /// Who signs library packages. Unset, the host signs with the default
  /// user permascroll's device key under a certificate it makes once, so
  /// two exports of one module give equal bytes.
  VortexHost *setLibrarySigner(abi::PackageSigner signer);
  [[nodiscard]] const abi::PackageSigner &librarySigner();

  [[nodiscard]] bool hasCustomAction(std::string_view actionName) const;

  void registerActionRoutine(std::string_view actionName, CellRef routineOp);
  void registerActionMacro(std::string_view actionName,
                           std::string_view vqlExpr);

  // -- Opcode & Library Palette -----------------------------------------------
  [[nodiscard]] std::vector<std::string> availableModules() const;
  [[nodiscard]] std::vector<std::string>
  symbolsInModule(std::string_view modulePath) const;

  /**
   * @brief Clones a symbol or opcode from d.stdlib into targetCell along
   * +d.spin or a specified dimension.
   */
  std::optional<CellRef> cloneSymbolToChain(std::string_view symbolPath,
                                            CellRef targetCell);

  // -- Stage 2: In-App VQL Translation & Chain Attachment ---------------------
  /**
   * @brief Compiles a VQL expression and attaches the generated Vortex opcodes
   *        along attachDimension (defaulting to +d.spin) from targetCell.
   */
  xanadu::vql::CompilationResult
  compileAndAttachVQL(std::string_view queryString, CellRef targetCell,
                      std::string_view attachDimension = "d.spin",
                      DimVector dir = DimVector::POS, bool spawnThread = false);

  /**
   * @brief Promotes a compiled opcode subgraph rooted at entryOpcode into a
   * Store, and links it to persistentTarget along attachDimension in direction
   * dir.
   * @return the promotion, or why nothing was written: promote()'s own typed
   *         refusal, or one of the host's three (see HostPromoteError).
   */
  std::expected<zigzag::Promoted, HostPromoteError>
  promoteAndAttachToStore(CellRef entryOpcode, CellRef persistentTarget,
                          std::string_view attachDimension, DimVector dir,
                          xanadu::Store &store,
                          const xanadu::MicroversionId &parent);

  // -- Stage 3: Interactive VQL Execution & Macro Persistence -----------------
  struct ScriptResult {
    bool success{false};
    std::string message;
    std::vector<CellRef> affectedCells;
  };

  /**
   * @brief Executes an arbitrary VQL query or weave statement.
   *
   * The session collects its arena at a query boundary once it has grown by
   * `vql.reclaim.trigger_cells`, which renumbers cells. A cell number kept
   * between queries stays valid only if it is passed back here in
   * @p contextCells (those are pinned), bound to a variable, or registered
   * with `vqlEngine().registerRoot`; otherwise raise the trigger. See
   * VQLEngine::beginQuery and design/projects/vql-shape-dispatch-design.md
   * section 7.4.
   */
  std::vector<CellRef>
  executeVQL(std::string_view queryOrWeave,
             const std::vector<CellRef> &contextCells = {});
  VortexHost *
  setVQLExecutionOptions(xanadu::vql::QueryExecutionOptions options);
  [[nodiscard]] std::expected<std::vector<CellRef>,
                              xanadu::vql::QueryExecutionError>
  executeVQLChecked(std::string_view query,
                    const std::vector<CellRef> &contextCells = {});

  /// Stage 4 (vortex-multithreading-study.md §6.3): run a batch of independent
  /// VQL queries in parallel, one per worker context over the shared frozen
  /// base, and return their result sets in submission (query) order regardless
  /// of completion order. Each query runs on its own ArenaManifold/VortexCore/
  /// VQLEngine, so the runs share no mutable state and create no persistent
  /// cross-store link; results are deterministic and identically ordered for
  /// any worker count. @p prepare is called once per worker context (with its
  /// query index) before its query, to populate the ephemeral per-worker cells
  /// the query reads (the overlay keeps the shared base read-only). Falls back
  /// to serial when no pool or a single query.
  std::vector<std::vector<std::string>> executeVQLBatchParallel(
      const std::vector<std::string> &queries,
      gleditor::cpp26::function_ref<void(WorkerContext &, std::size_t)>
          prepare);

  /**
   * @brief Evaluates a VQL path relative to currentFocus (or ##), returning the
   * destination cell if reached. A missing focus leaves `##` unbound.
   */
  std::optional<CellRef> navigatePath(std::string_view pathExpr,
                                      std::optional<CellRef> currentFocus);

  /**
   * @brief Runs an arbitrary VQL script or weave block, promoting created cells
   * into store if provided.
   */
  ScriptResult executeScript(std::string_view script,
                             std::optional<CellRef> contextCell = std::nullopt,
                             xanadu::Store *store               = nullptr);

  /**
   * @brief Evaluates an arbitrary VPL expression and formats the array view.
   */
  ScriptResult executeVPL(std::string_view expr);

  /**
   * @brief Solves a first-order logic goal query using VProlog and Vlog.
   * A query that cannot be answered (a parse error, a refused goal, a spent
   * cycle budget, a type or instantiation error) is an error naming the cause;
   * an empty vector means the query ran and had no solutions.
   */
  std::expected<std::vector<LogicSolution>, LogicQueryError>
  solveLogic(std::string_view goalQuery, std::size_t maxSolutions = 50);

  /// Stage 5 (vortex-multithreading-study.md §6.4,
  /// design/vicon-andor-parallelism.md): opt-in OR-parallel logic search. Runs
  /// a batch of independent logic goal queries, each on its own worker context
  /// (its own ArenaManifold / VortexCore / vprolog compiler / solver) over the
  /// shared frozen base, and returns, per query in submission order, the
  /// solutions rendered to context-independent strings (one string per
  /// solution: its variable bindings joined, so results compare across
  /// arenas). Each branch's arena mark/release and clause-database writes stay
  /// inside its own context -- no mark/release crosses a worker boundary,
  /// which dissolves the multiple-binding problem by isolation rather than a
  /// shared binding store. Gated by config().orParallelSearch: when false
  /// (the default) it runs the queries SERIALLY on the primary context, so
  /// serial vprolog behaviour is unchanged. First-solution-wins is submission
  /// order: query 0's solutions precede query 1's.
  std::vector<std::expected<std::vector<std::string>, LogicQueryError>>
  solveLogicBatchParallel(const std::vector<std::string> &goalQueries,
                          std::size_t maxSolutions = 50);

  /**
   * @brief Persists a named macro into the active sovereign Store
   * (system://keymap).
   */
  bool defineMacro(std::string_view name, std::string_view vqlExpr,
                   xanadu::Store *persistStore = nullptr);

  /**
   * @brief Loads all macro definitions ("macro.*") from system://keymap.
   */
  void loadMacrosFromStore(const xanadu::Store &keymapStore);

  /**
   * @brief Saves a macro definition to keymapStore with microversion tracking.
   */
  xanadu::MicroversionId saveMacroToStore(std::string_view macroName,
                                          std::string_view vqlExpr,
                                          std::string_view keyBinding,
                                          xanadu::Store &keymapStore);

  [[nodiscard]] std::optional<std::string>
  getMacro(std::string_view name) const;
  [[nodiscard]] std::vector<std::string> listMacros() const;

private:
  void initHostServices();
  DimRef resolveDimRef(std::string_view dimName);

  // The base Manifold every worker context overlays (nullptr => blank arenas).
  const Manifold *baseManifold_{nullptr};

  // The primary execution context the host runs on. Declared before the
  // engines because they bind references into its core/vm (Stage 1).
  WorkerContext primary_;

  // Additional worker contexts the host holds, each overlaying baseManifold_.
  // node-stable so references handed out by makeWorkerContext() stay valid.
  std::deque<std::unique_ptr<WorkerContext>> extraContexts_;

  xanadu::vql::VQLEngine vqlEngine_;
  xanadu::vql::VQLCompiler vqlCompiler_;
  xanadu::vql::QueryExecutionOptions vqlOptions_;
  std::unique_ptr<xanadu::vpl::Executor> vplExecutor_;

  AppActionDelegate appActionDelegate_;
  xanadu::Store *boundStore_{nullptr};
  VortexHostConfig config_{};
  std::optional<abi::PackageSigner> librarySigner_;
  std::optional<CellRef> gcCursor_;
  std::size_t frameCount_{0};

  // Stage 2: the host-owned data-parallel worker pool, (re)built from
  // config_.workerThreads and attached to the primary stdlib. unique_ptr so a
  // config change can replace it; the stdlib borrows a raw pointer.
  std::unique_ptr<VortexWorkerPool> workerPool_;
  void applyParallelConfig();
  /// The stdlib-read limits of config_.runtimeLimits, onto @p stdlib.
  void applyRuntimeLimits(VortexStdLib &stdlib) const;
  /// config_.frameMaxDepth onto @p vm, keeping its other frame limits.
  void applyFrameDepth(VortexVM &vm) const;
  /// The entry of export @p symbol of the live module at path @p module,
  /// resolved exactly by both names (module ABI §13.1).
  [[nodiscard]] std::optional<CellRef>
  exportedEntry(std::string_view module, std::string_view symbol) const;
  /// The export a keymap action names in its module/symbol spelling.
  [[nodiscard]] std::optional<CellRef>
  actionEntry(std::string_view action) const;

  std::unordered_map<std::string, CellRef> customActionRoutines_;
  std::unordered_map<std::string, std::string> macroRegistry_;
};

} // namespace zigzag::vortex

#endif // COMMON_UI_VORTEX_HOST_HPP
