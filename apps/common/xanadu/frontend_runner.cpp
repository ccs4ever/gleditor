#include "common/xanadu/frontend_runner.hpp"

#include <format>
#include <limits>
#include <ranges>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>

#include "common/xanadu/module_host.hpp"
#include "common/xanadu/source_budget.hpp"
#include "common/xanadu/vagent/lexer.hpp"
#include "common/xanadu/vagent/local_run.hpp"
#include "common/xanadu/vicon/compiler.hpp"
#include "common/xanadu/vicon/lexer.hpp"
#include "common/xanadu/vlace/compiler.hpp"
#include "common/xanadu/vlace/lexer.hpp"
#include "common/xanadu/vlace/parser.hpp"
#include "common/xanadu/vlace/run_vm.hpp"
#include "common/xanadu/vlace/types.hpp"
#include "common/xanadu/vortex/kept_term.hpp"
#include "common/xanadu/vortex/module_runtime.hpp"
#include "common/xanadu/vortex/view_cells.hpp"
#include "common/xanadu/vpl/execution.hpp"
#include "common/xanadu/vpl/lexer.hpp"
#include "common/xanadu/vprolog/compiler.hpp"
#include "common/xanadu/vprolog/lexer.hpp"
#include "common/xanadu/vprolog/parser.hpp"
#include "common/xanadu/vql/contract_executor.hpp"
#include "common/xanadu/vql/execution.hpp"
#include "common/xanadu/vql/vql_engine.hpp"
#include "common/xanadu/zigzag/query_scalar.hpp"

namespace xanadu::frontend_runner {
namespace {

using namespace zigzag;
using namespace zigzag::vortex;
using mesh::EvaluationBudget;
using mesh::Frontend;
using mesh::ResultBuilder;
using mesh::SyntaxLimits;
namespace abi = zigzag::vortex::abi;

template <class Lexer>
std::expected<void, std::string> checkTokens(std::string_view source,
                                             SyntaxLimits limits) {
  return xanadu::checkTokenBudget<Lexer>(
      source, {.tokens = limits.tokens, .nesting = limits.nesting});
}

/// Refuses a function: it names cells of the run that made it.
void requirePortable(const std::string_view text) {
  if (text == zigzag::runtimeObjectProbeText)
    throw std::runtime_error("a function is not a portable result");
}

/// How an answer that is a shape or a path reads: what it is made of are cells
/// of the run that made it.
std::string shownHandle(const std::string_view kind) {
  return std::format("<{}>", kind);
}

// Resolution rolls the arena back after each solution, so retaining a CellRef
// from the callback would retain a dangling name. Capture values before undo.
struct LogicValue {
  zigzag::vortex::CellValue value;
  std::vector<LogicValue> arguments;
};
LogicValue captureLogic(VortexCore &core, VortexStdLib &stdlib, CellRef ref,
                        std::unordered_set<CellRef> &active, std::size_t &cells,
                        std::size_t limit) {
  auto &arena = core.arena();
  arena.consumeWork();
  if (++cells > limit || active.size() >= 512)
    throw std::runtime_error("term result cell budget exhausted");
  const auto dereferenced = stdlib.deref(ref);
  if (!dereferenced) {
    throw std::runtime_error("term result refers to an invalid cell");
  }
  ref = zigzag::vortex::viewedCell(core, *dereferenced);
  requirePortable(arena.textOf(ref));
  if (const auto kind = zigzag::vortex::handleKind(core, ref))
    return {.value = shownHandle(*kind), .arguments = {}};
  if (!active.insert(ref).second)
    throw std::runtime_error("a cyclic term result is not portable");
  LogicValue result{.value = core.render(ref).value(), .arguments = {}};
  const auto args = stdlib.argumentsOf(ref);
  if (!args.empty()) {
    const auto functor = stdlib.functorOf(ref);
    if (!functor) {
      throw std::runtime_error("term result has an invalid functor cell");
    }
    result.value = *functor;
    for (auto arg : args)
      result.arguments.push_back(
          captureLogic(core, stdlib, arg, active, cells, limit));
  }
  active.erase(ref);
  return result;
}
CellRef materializeLogic(ResultBuilder &builder, const LogicValue &v) {
  auto root    = makeValueCell(builder.arena(), v.value);
  CellRef tail = root;
  for (const auto &arg : v.arguments) {
    auto record = builder.arena().makeCell();
    builder.link(tail, builder.arguments(), record);
    builder.linkValue(record, materializeLogic(builder, arg));
    tail = record;
  }
  return root;
}

std::optional<CellRef> vplCell(WorkerContext &context, ResultBuilder &builder,
                               const vpl::VplView &view, CellRef metadata,
                               const std::size_t maxCells,
                               std::size_t depth = 0) {
  auto &arena = builder.arena();
  arena.consumeWork();
  if (depth >= 64)
    throw std::runtime_error("VPL enclosure nesting budget exhausted");
  if (view.isEnclosed()) {
    if (!view.enclosedView())
      throw std::runtime_error("VPL enclosure has no value");
    auto box      = arena.makeCell("vpl:enclosed");
    auto enclosed = arena.makeCell("d.mesh.enclosed");
    auto nested   = arena.makeCell("vpl:view");
    builder.link(box, enclosed, nested);
    auto value = vplCell(context, builder, *view.enclosedView(), nested,
                         maxCells, depth + 1);
    if (value) builder.linkValue(nested, *value);
    return box;
  }
  // The wire carries an origin, directions and extents and no reversed flag,
  // so a reversed view is exported as the unreversed walk that reads the same
  // cells in the same order (origin at the far end, axis flipped). A ragged
  // array may have none; that is refused by name rather than exported wrong.
  std::optional<vpl::VplView> walked;
  if (!view.reversed().empty()) {
    walked = view.walkable(arena);
    if (!walked)
      throw std::runtime_error(
          "VPL mesh export of a reversed ragged array is unsupported");
  }
  const vpl::VplView &shown = walked ? *walked : view;
  if (!shown.axes().empty()) {
    auto axes        = arena.makeCell("d.mesh.axes");
    auto dimension   = arena.makeCell("d.mesh.axis");
    auto extent      = arena.makeCell("d.mesh.extent");
    auto direction   = arena.makeCell("d.mesh.direction");
    CellRef axisTail = metadata;
    for (std::size_t i = 0; i < shown.axes().size(); ++i) {
      auto axis = arena.makeCell();
      builder.link(axisTail, axes, axis);
      builder.link(axis, dimension, shown.axes()[i].dim);
      builder.link(axis, direction,
                   arena.makeScalarCell(shown.axes()[i].dir == DimVector::POS));
      if (i < shown.extents().size())
        builder.link(axis, extent,
                     arena.makeScalarCell(
                         static_cast<std::int64_t>(shown.extents()[i])));
      axisTail = axis;
    }
  }
  std::size_t captured = 0;
  const auto termAt    = [&](const CellRef cell) -> std::optional<CellRef> {
    const auto term = vpl::heldTermOf(context.core, cell);
    if (!term) return std::nullopt;
    std::unordered_set<CellRef> active;
    return materializeLogic(builder,
                               captureLogic(context.core, context.stdlib, *term,
                                            active, captured, maxCells));
  };
  if (shown.isScalar()) {
    if (const auto cell = shown.origin())
      if (const auto seen = zigzag::vortex::viewedCell(context.core, *cell);
          seen != *cell)
        return makeValueCell(arena, context.core.render(seen).value());
    if (const auto cell = shown.origin())
      if (const auto kind = zigzag::vortex::handleKind(context.core, *cell))
        return arena.makeCell(shownHandle(*kind));
    if (const auto cell = shown.origin())
      if (const auto term = termAt(*cell)) return term;
    if (shown.isString()) {
      requirePortable(shown.scalarString());
      return arena.makeCell(shown.scalarString());
    }
    if (shown.isFloat()) return arena.makeScalarCell(shown.scalarFloat());
    return arena.makeScalarCell(shown.scalarInt());
  }
  // An element that stands for a term has it as its value on the wire.
  for (const CellRef element : shown.collectCells(arena))
    if (const auto term = termAt(element)) builder.linkValue(element, *term);
  return shown.origin();
}

/// The copy of each constructor already copied out, by the arena cell it was
/// read from: a value read twice is two objects over one cell.
using LaceCells = std::unordered_map<CellRef, CellRef>;

CellRef materializeLace(ResultBuilder &builder, vlace::Compiler &compiler,
                        vlace::ValuePtr raw, LaceCells &seen,
                        std::size_t depth = 0);

/// Copies out one constructor, or a value that is none. Its last argument is
/// not copied but left in @p rest, with the record that waits for it in
/// @p last, for the caller to go on with.
CellRef materializeLayer(ResultBuilder &builder, vlace::Compiler &compiler,
                         vlace::ValuePtr raw, LaceCells &seen,
                         const std::size_t depth, vlace::ValuePtr &rest,
                         std::optional<CellRef> &last) {
  builder.arena().consumeWork();
  auto forced = compiler.forceValue(std::move(raw));
  if (!forced) throw std::runtime_error(forced.error().detail);
  const auto &v = *forced;
  if (!v) throw std::runtime_error("Empty Vlace result");
  if (v->cell)
    if (const auto found = seen.find(*v->cell); found != seen.end())
      return found->second;
  using Kind = vlace::Value::Kind;
  switch (v->kind) {
  case Kind::Int:
    return builder.arena().makeScalarCell(v->i);
  case Kind::Float:
    return builder.arena().makeScalarCell(v->f);
  case Kind::Str:
    return builder.arena().makeCell(v->s);
  case Kind::Bool:
    return builder.arena().makeScalarCell(v->b);
  case Kind::Ctor: {
    if (v->args.size() != v->ctorArity || v->tag.starts_with("IO."))
      throw std::runtime_error(
          "Effect or partial constructor is not a portable result");
    auto root = builder.arena().makeCell(v->tag);
    if (v->cell) seen.emplace(*v->cell, root);
    // VLACE builds Cell and Dim over a reference to the cell (never its
    // number as data), so the capability is a Reference value.
    if ((v->tag == "Cell" || v->tag == "Dim") && v->args.size() == 1) {
      auto ref = compiler.forceValue(v->args.front());
      if (!ref || !*ref || (*ref)->kind != Kind::Reference ||
          !builder.arena().contains((*ref)->reference.cell))
        throw std::runtime_error("Invalid Vlace cell capability in result");
      builder.linkValue(root, (*ref)->reference.cell);
      return root;
    }
    CellRef tail = root;
    for (const auto &arg : v->args) {
      auto record = builder.arena().makeCell();
      builder.link(tail, builder.arguments(), record);
      if (&arg == &v->args.back()) {
        rest = arg;
        last = record;
        break;
      }
      builder.linkValue(
          record, materializeLace(builder, compiler, arg, seen, depth + 1));
      tail = record;
    }
    return root;
  }
  default:
    throw std::runtime_error(
        "Function or native value is not a portable result");
  }
}

/// Copies a value out, evaluating what it holds. A constructor's last argument
/// is the next turn of a loop, not a level of nesting: a list's tail is one, so
/// the job's cycles and cells bound how long a list may be, and only what
/// nests in the other arguments counts against the depth.
CellRef materializeLace(ResultBuilder &builder, vlace::Compiler &compiler,
                        vlace::ValuePtr raw, LaceCells &seen,
                        const std::size_t depth) {
  if (depth >= 512)
    throw std::runtime_error("Vlace result nesting budget exhausted");
  // Each record that waits, and the copy it waits for. They are linked last to
  // first, as returning from a call for each would, so the cells of a result
  // are numbered in one order however long it is.
  std::vector<std::pair<CellRef, CellRef>> waiting;
  std::optional<CellRef> first;
  std::optional<CellRef> record;
  while (raw) {
    vlace::ValuePtr rest;
    std::optional<CellRef> last;
    const CellRef made = materializeLayer(builder, compiler, std::move(raw),
                                          seen, depth, rest, last);
    if (record)
      waiting.emplace_back(*record, made);
    else
      first = made;
    record = last;
    raw    = std::move(rest);
  }
  if (!first) throw std::runtime_error("Empty Vlace result");
  for (const auto &[from, to] : waiting | std::views::reverse)
    builder.linkValue(from, to);
  return *first;
}

class VplRoute final : public mesh::SourceFrontend {
public:
  std::expected<void, std::string>
  checkSyntax(std::string_view source, SyntaxLimits limits) const override {
    return checkTokens<vpl::Lexer>(source, limits);
  }
  void evaluate(WorkerContext &context, ResultBuilder &result, CellRef &tail,
                std::string_view source,
                EvaluationBudget budget) const override {
    vpl::Executor executor(context.core, context.vm);
    auto execution = executor.execute(source, budget.maxCycles);
    if (!execution) throw std::runtime_error(execution.error().message);
    if (auto value = vplCell(context, result, execution->view, result.root(),
                             budget.maxCells))
      result.append(tail, *value);
  }
};

class VqueryRoute final : public mesh::SourceFrontend {
public:
  // VQL's token check lives with its lexer, so this layer does not include
  // the VQL tokenizer either.
  std::expected<void, std::string>
  checkSyntax(std::string_view source, SyntaxLimits limits) const override {
    return vql::checkSourceSyntax(source, limits.tokens, limits.nesting);
  }
  // QueryExecutor installs VQL's contract executor on the worker VM (§7.9).
  void evaluate(WorkerContext &context, ResultBuilder &result, CellRef &tail,
                std::string_view source,
                EvaluationBudget budget) const override {
    vql::VQLEngine engine(context.core);
    vql::QueryExecutor executor(engine, context.vm,
                                {.mode      = vql::QueryExecutionMode::Vortex,
                                 .maxCycles = budget.maxCycles});
    const CellRef before = ephemeralBit | context.arena.cellCount();
    const auto execution = executor.execute(source);
    if (!execution) throw std::runtime_error(execution.error().message);
    std::size_t captured = 0;
    for (const CellRef value : *execution) {
      requirePortable(context.arena.textOf(value));
      if (const auto seen = zigzag::vortex::viewedCell(context.core, value);
          seen != value) {
        // Of a term, its arguments too, as below.
        if (!context.stdlib.argumentsOf(seen).empty()) {
          std::unordered_set<CellRef> active;
          result.append(
              tail,
              materializeLogic(
                  result, captureLogic(context.core, context.stdlib, seen,
                                       active, captured, budget.maxCells)));
          continue;
        }
        result.append(tail, makeValueCell(context.arena,
                                          context.core.render(seen).value()));
        continue;
      }
      if (const auto kind = zigzag::vortex::handleKind(context.core, value)) {
        result.append(tail, context.arena.makeCell(shownHandle(*kind)));
        continue;
      }
      // A term the query made, as a call answers one, crosses whole; any
      // other cell is named.
      if (value < before || context.stdlib.argumentsOf(value).empty()) {
        result.append(tail, value);
        continue;
      }
      std::unordered_set<CellRef> active;
      result.append(
          tail, materializeLogic(
                    result, captureLogic(context.core, context.stdlib, value,
                                         active, captured, budget.maxCells)));
    }
  }
};

class VprologRoute final : public mesh::SourceFrontend {
public:
  std::expected<void, std::string>
  checkSyntax(std::string_view source, SyntaxLimits limits) const override {
    return checkTokens<vprolog::Lexer>(source, limits);
  }
  void evaluate(WorkerContext &context, ResultBuilder &result, CellRef &tail,
                std::string_view source,
                EvaluationBudget budget) const override {
    vprolog::Parser parser(source);
    auto program = parser.parseProgram();
    vprolog::Compiler compiler(context.core, context.vm);
    compiler.compileProgram(program);
    struct Binding {
      std::string name;
      LogicValue value;
    };
    std::vector<std::vector<Binding>> solutions;
    std::size_t capturedCells = 0;
    bool queried              = false;
    for (const auto &clause : program.clauses) {
      if (!clause.isQuery) continue;
      queried    = true;
      auto query = compiler.compileQuery(clause);
      compiler.stdlib().setLogicCycleBudget(budget.maxCycles);
      compiler.eachSolution(
          query,
          [&](const LogicSolution &solution) {
            if (solutions.size() >= budget.maxSolutions)
              throw std::runtime_error("Prolog solution budget exhausted");
            auto &row = solutions.emplace_back();
            for (const auto &[name, ref] : query.variables) {
              std::unordered_set<CellRef> active;
              const auto bound = solution.varMap.find(ref);
              row.push_back(
                  {name,
                   captureLogic(context.core, compiler.stdlib(),
                                bound == solution.varMap.end() ? ref
                                                               : bound->second,
                                active, capturedCells, budget.maxCells)});
            }
            return true;
          },
          budget.maxSolutions + 1);
    }
    if (!queried)
      throw std::runtime_error(
          "Prolog remote program requires an explicit query");
    for (const auto &row : solutions) {
      auto solution       = context.arena.makeCell("solution");
      CellRef bindingTail = solution;
      for (const auto &binding : row) {
        auto record = context.arena.makeCell(binding.name);
        result.appendNested(bindingTail, record);
        result.linkValue(record, materializeLogic(result, binding.value));
      }
      result.append(tail, solution);
    }
  }
};

class VlaceRoute final : public mesh::SourceFrontend {
public:
  std::expected<void, std::string>
  checkSyntax(std::string_view source, SyntaxLimits limits) const override {
    return checkTokens<vlace::Lexer>(source, limits);
  }
  /// VLACE's cycles are counted by the VM, whose steps do some hundred units
  /// of work each; its compiler works before the first of them.
  std::size_t arenaWork(const EvaluationBudget &budget) const override {
    constexpr std::size_t compiling = 10'000'000;
    constexpr std::size_t perCycle  = 10'000;
    constexpr auto most             = std::numeric_limits<std::size_t>::max();
    if (budget.maxCycles > (most - compiling) / perCycle) return most;
    return compiling + budget.maxCycles * perCycle;
  }
  void evaluate(WorkerContext &context, ResultBuilder &result, CellRef &tail,
                std::string_view source,
                EvaluationBudget budget) const override {
    vlace::Parser parser(source);
    auto program = parser.parseProgram();
    if (!program) throw std::runtime_error(program.error().detail);
    vlace::Compiler compiler(context.core, context.vm);
    // The runs that copying a lazy value out makes spend the same budget.
    vlace::lower::setCycleBudget(compiler, budget.maxCycles);
    vlace::TypeChecker checker;
    if (auto declared = compiler.declareImportTypes(checker, *program);
        !declared)
      throw std::runtime_error(declared.error().detail);
    auto type = checker.checkProgram(*program);
    if (!type) throw std::runtime_error(type.error().detail);
    // Copying a lazy value out runs more of the program.
    const VortexVM::RunGroup group{context.vm};
    auto value = compiler.evaluateProgram(*program);
    if (!value) throw std::runtime_error(value.error().detail);
    LaceCells seen;
    result.append(tail, materializeLace(result, compiler, *value, seen));
  }
};

// The token check's lexer interface, over Vicon's lexer (which names its step
// next()).
struct ViconTokens {
  explicit ViconTokens(std::string_view source) : lexer(source) {}
  vicon::Token nextToken() { return lexer.next(); }
  vicon::Lexer lexer;
};

/// Drives the program's top-level generator to exhaustion, one mesh item per
/// result, in order. The resume loop is std:goal's (goalProduce/goalResume)
/// run by hand, so a fault or a spent cycle budget is reported instead of
/// read as Icon failure: the generator ran dry when the drain lands on the
/// sentinel beneath it. Resuming backtracks, which undoes every write made
/// since the generator's choice points, so each result is captured as a value
/// and the items are written only once the generator is done.
class ViconRoute final : public mesh::SourceFrontend {
public:
  std::expected<void, std::string>
  checkSyntax(std::string_view source, SyntaxLimits limits) const override {
    return checkTokens<ViconTokens>(source, limits);
  }
  void evaluate(WorkerContext &context, ResultBuilder &result, CellRef &tail,
                std::string_view source,
                EvaluationBudget budget) const override {
    vicon::Compiler compiler(context.core, context.vm);
    const auto program = compiler.compileSource(source);
    if (!program) throw std::runtime_error(program.error().detail);
    auto &vm            = context.vm;
    const CellRef entry = vm.spawnCursor(program->entry, "vicon:mesh");
    // As goalProduce does: a stream's owner is settled before any choice.
    if (const auto owner = vm.streamOwner();
        !owner || !vm.getCursorOpcode(*owner))
      vm.setStreamOwner(entry);
    vm.pushChoicePoint(entry, compiler.stdlib().goalSentinelOp().value());
    std::size_t cycles = budget.maxCycles;
    std::vector<LogicValue> results;
    std::size_t captured = 0;
    // A term, or any cell the generator made, is gone once it is backtracked
    // out of, so it is captured whole; a cell that was there before is named.
    const CellRef before = ephemeralBit | context.arena.cellCount();
    const auto capture   = [&](const CellRef cell) -> LogicValue {
      auto value      = context.core.render(cell);
      const auto *ref = value ? std::get_if<CellReference>(&*value) : nullptr;
      const CellRef named = ref != nullptr ? ref->cell : cell;
      if (!value) throw std::runtime_error("Vicon result has no value");
      requirePortable(context.arena.textOf(named));
      if (context.stdlib.argumentsOf(named).empty() &&
          (ref == nullptr || (named & ephemeralBit) == 0 || named < before))
        return {.value = std::move(*value), .arguments = {}};
      std::unordered_set<CellRef> active;
      return captureLogic(context.core, context.stdlib, named, active, captured,
                            budget.maxCells);
    };
    // What the program writes is a result in its place, as its value.
    std::ignore = vm.setHostService(
        std::string{zigzag::vortex::kOutputService},
        [&](const zigzag::vortex::HostRequest &request)
            -> zigzag::vortex::HostAnswer {
          if (results.size() >= budget.maxSolutions)
            return std::unexpected("Vicon result budget exhausted");
          if (request.core.render(request.arguments.front()))
            results.push_back(capture(request.arguments.front()));
          return std::nullopt;
        });
    for (;;) {
      const auto run = vm.run(entry, cycles);
      if (!run.success)
        throw std::runtime_error(run.errorMessage.empty()
                                     ? "Vicon program faulted"
                                     : run.errorMessage);
      cycles -= std::min<std::size_t>(cycles, run.steps);
      if (vm.getCursorOpcode(entry) != program->haltOp) break;
      if (results.size() >= budget.maxSolutions)
        throw std::runtime_error("Vicon result budget exhausted");
      results.push_back(capture(program->resultCell));
      if (cycles == 0) throw std::runtime_error(std::string{maxCyclesMessage});
      vm.setCursorOpcode(entry, program->failOp);
    }
    vm.clearChoicePoints();
    vm.setCursorOpcode(entry, std::nullopt);
    if (program->importing) vm.setStreamOwner(std::nullopt);
    for (const auto &value : results)
      result.append(tail, materializeLogic(result, value));
  }
};

// The token check's lexer interface over VAgent's lexer, which tokenizes the
// whole source at once and reports a bad token as a diagnostic: only the
// delimiters matter to the check, so every other token reads as Other.
class VagentTokens {
public:
  enum class Kind {
    EndOfFile,
    Error,
    OpenParen,
    CloseParen,
    OpenBracket,
    CloseBracket,
    OpenBrace,
    CloseBrace,
    Other
  };
  struct Token {
    Kind kind;
  };
  explicit VagentTokens(std::string_view source) {
    auto tokens = vagent::Lexer(source).tokenize();
    if (!tokens) {
      kinds_.push_back(Kind::Error);
      return;
    }
    using vagent::TokenKind;
    for (const auto &token : *tokens) switch (token.kind) {
      case TokenKind::EndOfFile:
        kinds_.push_back(Kind::EndOfFile);
        break;
      case TokenKind::OpenParen:
        kinds_.push_back(Kind::OpenParen);
        break;
      case TokenKind::CloseParen:
        kinds_.push_back(Kind::CloseParen);
        break;
      case TokenKind::OpenBracket:
        kinds_.push_back(Kind::OpenBracket);
        break;
      case TokenKind::CloseBracket:
        kinds_.push_back(Kind::CloseBracket);
        break;
      case TokenKind::OpenBrace:
        kinds_.push_back(Kind::OpenBrace);
        break;
      case TokenKind::CloseBrace:
        kinds_.push_back(Kind::CloseBrace);
        break;
      default:
        kinds_.push_back(Kind::Other);
        break;
      }
  }
  Token nextToken() {
    if (next_ >= kinds_.size()) return {Kind::EndOfFile};
    return {kinds_[next_++]};
  }

private:
  std::vector<Kind> kinds_;
  std::size_t next_{0};
};

/// Runs the program's agent on a single-node actor runtime until it goes
/// quiescent, as `vagent run` does, and answers one item per variable of the
/// root member, in rank order: a cell named by the variable's key whose
/// d.mesh.value is the variable's value (none when it is unset). The job's
/// budget is the grant every incarnation runs under. A turn that fails takes
/// the actor down, so the run is refused rather than answered from what was
/// left.
class VagentRoute final : public mesh::SourceFrontend {
public:
  explicit VagentRoute(std::shared_ptr<abi::RevocationList> revocations)
      : revocations_(std::move(revocations)) {}

  std::expected<void, std::string>
  checkSyntax(std::string_view source, SyntaxLimits limits) const override {
    return checkTokens<VagentTokens>(source, limits);
  }
  void evaluate(WorkerContext &context, ResultBuilder &result, CellRef &tail,
                std::string_view source,
                EvaluationBudget budget) const override {
    std::optional<std::string> downed;
    // The agent runs in contexts of its own, each given the modules it
    // imports from the job's snapshot.
    vagent::ImportedModules imports;
    if (!importsOf(ModuleLanguage::Vagent, source).empty())
      imports = modulesOn(context.core, ModuleLanguage::Vagent, source,
                          RuntimeLimits{}.moduleMaxClosureCells);
    // A module withdrawn from the job's calls is withdrawn from the agent's.
    if (imports.enable && revocations_)
      imports.enable = [enable = std::move(imports.enable),
                        this](abi::Runtime &runtime) {
        enable(runtime);
        runtime.setRevocations(revocations_);
      };
    auto run = vagent::runLocally(
        source,
        {.vmSetup =
             [](VortexVM &vm) { return vql::installContractExecutor(vm); },
         .imports         = std::move(imports),
         .maxInstructions = budget.maxCycles,
         .maxCells        = budget.maxCells,
         .maxOutputBytes  = budget.maxOutputBytes,
         .maxSolutions    = budget.maxSolutions,
         .turnFailed =
             [&downed](const std::string_view why) {
               if (!downed) downed.emplace(why);
             }});
    if (!run) {
      std::string detail;
      for (const auto &error : run.error())
        detail += (detail.empty() ? "" : "; ") + error.detail;
      throw std::runtime_error(detail);
    }
    if (downed)
      throw std::runtime_error("a VAgent turn failed (actor down)" +
                               (downed->empty() ? "" : ": " + *downed));
    for (const auto &var : run->vars) {
      const CellRef record = context.arena.makeCell(var.key);
      // A reference names a cell in the agent's own arena, which is gone
      // once the run ends: such a var reads as a key with no value.
      if (var.value && !std::holds_alternative<CellReference>(*var.value))
        result.linkValue(record, makeValueCell(context.arena, *var.value));
      result.append(tail, record);
    }
  }

private:
  std::shared_ptr<abi::RevocationList> revocations_;
};

/// The module context a source job runs in, and what it borrows. Each job has
/// a runtime of its own: what a runtime keeps about a snapshot is keyed by
/// the snapshot's address, which a later job's may reuse.
struct JobModules {
  abi::ContextBase base;
  std::unique_ptr<abi::Runtime> runtime;
  std::unique_ptr<abi::Context> context;
};

mesh::JobContextFactory
moduleContexts(std::shared_ptr<abi::RevocationList> revocations) {
  return [revocations = std::move(revocations)](
             const Manifold *snapshot, const xanadu::SpanReader *reader)
             -> std::expected<std::shared_ptr<WorkerContext>, std::string> {
    auto job = std::make_shared<JobModules>();
    // A callee may check a VQL contract whatever language calls it.
    job->base = {.manifold = snapshot, .reader = reader, .setup = [](auto &vm) {
                   return vql::installContractExecutor(vm);
                 }};
    auto runtime = abi::Runtime::create({});
    if (!runtime) return std::unexpected(runtime.error().message);
    job->runtime = std::move(*runtime);
    enableModuleCalls(*job->runtime);
    if (revocations) job->runtime->setRevocations(revocations);
    // The program is compiled and run in the context's own arena.
    auto context = job->runtime->createContext(
        {.base = &job->base, .grantToPlainRun = {}, .hostUsesArena = true});
    if (!context) return std::unexpected(context.error().message);
    job->context = std::move(*context);
    auto &worker = abi::workerOf(*job->context);
    return std::shared_ptr<WorkerContext>{std::move(job), &worker};
  };
}

} // namespace

const mesh::SourceRoutes &sourceRoutes() {
  static const mesh::SourceRoutes routes = sourceRoutes(nullptr);
  return routes;
}

mesh::SourceRoutes
sourceRoutes(std::shared_ptr<abi::RevocationList> revocations) {
  mesh::SourceRoutes table;
  table.install(Frontend::Vpl, std::make_shared<VplRoute>())
      ->install(Frontend::Vquery, std::make_shared<VqueryRoute>())
      ->install(Frontend::Vprolog, std::make_shared<VprologRoute>())
      ->install(Frontend::Vlace, std::make_shared<VlaceRoute>())
      ->install(Frontend::Vicon, std::make_shared<ViconRoute>())
      ->install(Frontend::Vagent, std::make_shared<VagentRoute>(revocations))
      ->runIn(moduleContexts(std::move(revocations)));
  return table;
}

std::expected<mesh::EvaluatedValue, std::string>
evaluate(Frontend frontend, std::string_view source, EvaluationBudget budget,
         const Manifold *snapshot, const xanadu::SpanReader *reader,
         SyntaxLimits syntax) {
  return mesh::evaluate(sourceRoutes(), frontend, source, budget, snapshot,
                        reader, syntax);
}

} // namespace xanadu::frontend_runner
