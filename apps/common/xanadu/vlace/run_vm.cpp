/**
 * @file run_vm.cpp
 * @brief Card L1: the run loop. Build a LowerContext, lower, run the block on
 *        the VM, read the result back; and the Driver's evaluation half.
 */
#include "common/xanadu/vlace/run_vm.hpp"
#include "common/xanadu/vlace/kernel.hpp"
#include "common/xanadu/vlace/render_error.hpp"

#include <algorithm>
#include <exception>
#include <functional>
#include <limits>

#include "common/xanadu/zigzag/arena_manifold.hpp"

namespace xanadu::vlace::lower {

namespace {

/// The Compiler-level run limit, kept in the Scalars card slot.
struct RunState {
  std::optional<std::size_t> maxCycles;
  /// What is left of a budget over every run (setCycleBudget).
  std::optional<std::size_t> cyclesLeft;
  /// The cursor every run of this Compiler uses. spawnCursor appends to the
  /// tail of home's cursor rank, a walk over every cursor ever spawned, and
  /// each finished run left its cursor there, so a fresh cursor per run made
  /// each run slower than the one before. One cursor is re-pointed instead.
  std::optional<zigzag::CellRef> cursor;
};

/// Every run is capped, even when the arena has its own work fuel: the arena
/// is a second governor, not a replacement for the cycle cap.
std::size_t cycleBudget(LowerContext &ctx) {
  const auto &state = ctx.state().cardState<RunState>(Card::Scalars);
  // A run needs one turn more than its steps, to see that it has ended.
  if (state.cyclesLeft)
    return std::min(*state.cyclesLeft, defaultMaxCycles) + 1;
  return std::min(state.maxCycles.value_or(defaultMaxCycles), defaultMaxCycles);
}

/// Releases a run's cursor on every exit, failure included, as the VQL request
/// scope does: its choice points are dropped and its opcode is cleared, so a
/// failed evaluation leaves nothing live for the next one.
class CursorRelease {
public:
  CursorRelease(zigzag::vortex::VortexVM &vm, zigzag::CellRef cursor) noexcept
      : vm_(vm), cursor_(cursor) {}
  CursorRelease(const CursorRelease &)            = delete;
  CursorRelease &operator=(const CursorRelease &) = delete;
  ~CursorRelease() {
    vm_.abortScopedChoices(cursor_);
    vm_.setCursorOpcode(cursor_, std::nullopt);
  }

private:
  zigzag::vortex::VortexVM &vm_;
  zigzag::CellRef cursor_;
};

/// The VM's own safety limits are sized for small programs: its frame depth
/// (128) is below what lazy recursion needs, it refuses to create more than
/// 65,536 closure values (a lazy program makes two per thunk), and it counts
/// backing cells over its whole lifetime (see backingCellCeiling). Raise them
/// for one run and restore the caller's on every exit, failure included, so a
/// VLace run leaves no trace in a VM shared with other languages. The cycle
/// and frame-depth budgets are what bound a VLace run; the closure ceilings
/// only keep the VM's limits from firing first.
inline constexpr std::size_t closureValueCeiling       = 1U << 24;
inline constexpr std::size_t closureEnvironmentCeiling = 1U << 28;

/// The VM counts every backing cell its frames ever allocate, across all runs
/// of its lifetime, against FrameLimits::maxBackingCells (1,048,576 by
/// default): a lazy list or an IO loop of a few thousand steps spends about 250
/// per step and was refused with "activation frame backing-cell limit
/// exceeded" long before the cycle budget. The ceiling a VLace run raises it to
/// is the most one run can allocate: a run executes at most defaultMaxCycles
/// opcodes, an InvokeFrame is one opcode, and it allocates at most
/// maxLocalsPerFrame cells. The cycle cap and the arena's own work fuel are
/// what bound a run; this ceiling only keeps the VM's lifetime counter from
/// firing first. Saturates on a platform whose size_t cannot hold the product.
[[nodiscard]] constexpr std::size_t
backingCellCeiling(const std::size_t maxLocalsPerFrame) noexcept {
  if (maxLocalsPerFrame != 0 &&
      defaultMaxCycles >
          std::numeric_limits<std::size_t>::max() / maxLocalsPerFrame)
    return std::numeric_limits<std::size_t>::max();
  return defaultMaxCycles * maxLocalsPerFrame;
}

class RunLimits {
public:
  explicit RunLimits(zigzag::vortex::VortexVM &vm)
      : vm_(vm), frame_(vm.frameLimits()), closure_(vm.closureLimits()) {
    auto frame = frame_;
    // A lazy recursion needs more than the VM's default depth, so a run has at
    // least `evaluationNestingBudget`; a setting that raises the depth beyond
    // it is honoured.
    frame.maxDepth        = std::max(frame.maxDepth, evaluationNestingBudget);
    frame.maxBackingCells = std::max(
        frame.maxBackingCells, backingCellCeiling(frame.maxLocalsPerFrame));
    vm_.setFrameLimits(frame);
    auto closure = closure_;
    closure.maxValuesCreated =
        std::max(closure.maxValuesCreated, closureValueCeiling);
    closure.maxEnvironmentCellsCreated =
        std::max(closure.maxEnvironmentCellsCreated, closureEnvironmentCeiling);
    vm_.setClosureLimits(closure);
  }
  RunLimits(const RunLimits &)            = delete;
  RunLimits &operator=(const RunLimits &) = delete;
  ~RunLimits() {
    vm_.setFrameLimits(frame_);
    vm_.setClosureLimits(closure_);
  }

private:
  zigzag::vortex::VortexVM &vm_;
  zigzag::vortex::FrameLimits frame_;
  zigzag::vortex::LogicalClosureLimits closure_;
};

/// A thrown arena fuel or lowering failure as an EvalError.
EvalError exceptionToEval(const std::exception &error) {
  if (const auto *render = dynamic_cast<const RenderFailure *>(&error))
    return render->error();
  if (auto budget = budgetErrorOf(error)) return *budget;
  return EvalError{.code   = CompileError::UnexpectedToken,
                   .detail = std::string("vlace: ") + error.what(),
                   .loc    = {}};
}

/// Which stage failed, so the driver can name the phase.
struct StagedError {
  EvalError error;
  bool compilePhase{false};
};

/// Lower with @p lowerBody, run, read back. Lowering failures are the compile
/// phase; VM failures and read-back failures are the eval phase.
std::expected<ValuePtr, StagedError> evaluateStaged(
    Compiler &compiler,
    std::function<Lowered<std::optional<Operand>>(LowerContext &)> lowerBody) {
  const auto compileFailure = [](EvalError e) {
    return std::unexpected(
        StagedError{.error = std::move(e), .compilePhase = true});
  };
  const auto evalFailure = [](EvalError e) {
    return std::unexpected(
        StagedError{.error = std::move(e), .compilePhase = false});
  };
  LowerContext ctx(compiler);
  std::optional<Operand> result;
  try {
    auto lowered = lowerBody(ctx);
    if (!lowered) return compileFailure(std::move(lowered.error()));
    // A program with no result expression evaluates to 0, as it always has.
    result = lowered->value_or(ctx.emitConstant(std::int64_t{0}));
  } catch (const LoweringBudgetExceeded &budget) {
    return compileFailure(budget.error());
  } catch (const std::exception &error) {
    return compileFailure(exceptionToEval(error));
  }
  try {
    auto ran = runBlock(ctx, ctx.swapBlock(Block{}), *result);
    if (!ran) return evalFailure(std::move(ran.error()));
    auto value = readbackCell(compiler, ran->cell);
    if (!value) return evalFailure(std::move(value.error()));
    return *value;
  } catch (const std::exception &error) {
    return evalFailure(exceptionToEval(error));
  }
}

} // namespace

Compiler *setCycleLimit(Compiler &compiler, std::optional<std::size_t> cycles) {
  compiler.lowerState().cardState<RunState>(Card::Scalars).maxCycles = cycles;
  return &compiler;
}

Compiler *setCycleBudget(Compiler &compiler,
                         std::optional<std::size_t> cycles) {
  compiler.lowerState().cardState<RunState>(Card::Scalars).cyclesLeft = cycles;
  return &compiler;
}

Lowered<Operand> runBlock(LowerContext &ctx, Block block, Operand result) {
  if (!block.entry) return result; // nothing to execute: constants only
  auto &vm = ctx.vm();
  const RunLimits limits(vm);
  auto &state = ctx.state().cardState<RunState>(Card::Scalars);
  if (!state.cursor || !ctx.arena().contains(*state.cursor)) {
    state.cursor = vm.spawnCursor(*block.entry, "vlace_eval");
  } else {
    vm.setCursorOpcode(*state.cursor, *block.entry);
  }
  const auto cursor = *state.cursor;
  const CursorRelease release(vm, cursor);
  zigzag::vortex::ExecutionResult run;
  try {
    run = vm.run(cursor, cycleBudget(ctx));
  } catch (const std::exception &error) {
    return std::unexpected(exceptionToEval(error));
  }
  if (state.cyclesLeft)
    *state.cyclesLeft -= std::min(*state.cyclesLeft, run.steps);
  if (!run.success)
    return std::unexpected(failureToEval(run, ctx.core(), ctx.state()));
  return result;
}

std::expected<ValuePtr, EvalError> evaluateExpressionOnVm(Compiler &compiler,
                                                          const Expr &expr) {
  auto value = evaluateStaged(
      compiler, [&expr](LowerContext &ctx) -> Lowered<std::optional<Operand>> {
        auto r = lowerExpr(ctx, *expr);
        if (!r) return std::unexpected(r.error());
        return std::optional<Operand>{*r};
      });
  if (!value) return std::unexpected(std::move(value.error().error));
  return *value;
}

std::expected<ValuePtr, EvalError> evaluateProgramOnVm(Compiler &compiler,
                                                       const Program &prog) {
  auto value = evaluateStaged(
      compiler, [&prog](LowerContext &ctx) { return lowerProgram(ctx, prog); });
  if (!value) return std::unexpected(std::move(value.error().error));
  return *value;
}

std::expected<DriverResult, DriverError>
driverEvaluate(const Program &prog, DriverResult partial,
               const EngineLimits &limits,
               zigzag::vortex::WorkerContext *worker) {
  std::optional<RunMachine> own;
  if (worker == nullptr) limits.apply(own.emplace().vm);
  auto &core = own ? own->core : worker->core;
  auto &vm   = own ? own->vm : worker->vm;
  Compiler compiler(core, vm);
  const auto driverFailure = [](const EvalError &e, std::string_view phase) {
    return std::unexpected(DriverError{.code   = e.code,
                                       .detail = e.detail,
                                       .loc    = e.loc,
                                       .phase  = std::string(phase)});
  };
  // Rendering a lazy value runs more of the program.
  const zigzag::vortex::VortexVM::RunGroup group{vm};
  auto value = evaluateStaged(
      compiler, [&prog](LowerContext &ctx) { return lowerProgram(ctx, prog); });
  if (!value)
    return driverFailure(value.error().error,
                         value.error().compilePhase ? "compile" : "eval");
  try {
    partial.value = compiler.render(*value);
  } catch (const std::exception &error) {
    return driverFailure(exceptionToEval(error), "eval");
  }
  return partial;
}

} // namespace xanadu::vlace::lower
