#include "common/xanadu/frontend_runner.hpp"

#include <limits>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>

#include "common/xanadu/limit_stop.hpp"
#include "common/xanadu/nesting_limits.hpp"
#include "common/xanadu/source_budget.hpp"
#include "common/xanadu/vlace/compiler.hpp"
#include "common/xanadu/vlace/lexer.hpp"
#include "common/xanadu/vlace/parser.hpp"
#include "common/xanadu/vlace/types.hpp"
#include "common/xanadu/vpl/execution.hpp"
#include "common/xanadu/vpl/lexer.hpp"
#include "common/xanadu/vprolog/compiler.hpp"
#include "common/xanadu/vprolog/lexer.hpp"
#include "common/xanadu/vprolog/parser.hpp"
#include "common/xanadu/vql/execution.hpp"
#include "common/xanadu/vql/vql_engine.hpp"

namespace xanadu::frontend_runner {
namespace {

using namespace zigzag;
using namespace zigzag::vortex;
using mesh::EvaluationBudget;
using mesh::Frontend;
using mesh::ResultBuilder;
using mesh::SyntaxLimits;

/// A source refusal as the mesh layer's own error: the ceiling that stopped
/// the source names its row (`mesh.syntax.max_tokens`, `max_nesting`) as data.
mesh::MeshRefusal meshRefusal(const SourceBudgetStop &stop,
                              const SyntaxLimits &limits) {
  using Bound = SourceBudgetStop::Bound;
  switch (stop.bound) {
  case Bound::Tokens:
    return mesh::limitStop(mesh::limit::syntaxMaxTokens, limits.tokens, stop);
  case Bound::Nesting:
    return mesh::limitStop(mesh::limit::syntaxMaxNesting, limits.nesting, stop);
  case Bound::None:
    break;
  }
  return mesh::MeshRefusal{std::string{stop}};
}

template <class Lexer>
std::expected<void, mesh::MeshRefusal> checkTokens(std::string_view source,
                                                   SyntaxLimits limits) {
  return xanadu::checkTokenBudget<Lexer>(
             source, {.tokens = limits.tokens, .nesting = limits.nesting})
      .transform_error(
          [&](const auto &stop) { return meshRefusal(stop, limits); });
}

std::optional<CellRef> vplCell(ResultBuilder &builder, const vpl::VplView &view,
                               CellRef metadata, std::size_t depth = 0) {
  auto &arena = builder.arena();
  arena.consumeWork();
  if (const auto limit = nestingSnapshot().get()->vplEnclosure; depth >= limit)
    throw LimitStop("VPL enclosure nesting budget exhausted",
                    nesting_key::vplEnclosure,
                    static_cast<std::int64_t>(limit));
  if (view.isEnclosed()) {
    if (!view.enclosedView())
      throw std::runtime_error("VPL enclosure has no value");
    auto box      = arena.makeCell("vpl:enclosed");
    auto enclosed = arena.makeCell("d.mesh.enclosed");
    auto nested   = arena.makeCell("vpl:view");
    builder.link(box, enclosed, nested);
    auto value = vplCell(builder, *view.enclosedView(), nested, depth + 1);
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
  if (shown.isScalar()) {
    if (shown.isString()) return arena.makeCell(shown.scalarString());
    if (shown.isFloat()) return arena.makeScalarCell(shown.scalarFloat());
    return arena.makeScalarCell(shown.scalarInt());
  }
  return shown.origin();
}

// Resolution rolls the arena back after each solution, so retaining a CellRef
// from the callback would retain a dangling name. Capture values before undo.
struct LogicValue {
  CellValue value;
  std::vector<LogicValue> arguments;
};
LogicValue captureLogic(vprolog::Compiler &compiler, CellRef ref,
                        std::unordered_set<CellRef> &active, std::size_t &cells,
                        std::size_t limit) {
  auto &arena = compiler.core().arena();
  arena.consumeWork();
  if (++cells > limit)
    throw std::runtime_error("Prolog result cell budget exhausted");
  if (const auto nesting = nestingSnapshot().get()->prologTerm;
      active.size() >= nesting)
    throw LimitStop("Prolog result nesting budget exhausted",
                    nesting_key::prologTerm,
                    static_cast<std::int64_t>(nesting));
  const auto dereferenced = compiler.stdlib().deref(ref);
  if (!dereferenced) {
    throw std::runtime_error("Prolog result refers to an invalid cell");
  }
  ref = *dereferenced;
  if (!active.insert(ref).second)
    throw std::runtime_error("Cyclic Prolog result is not portable");
  LogicValue result{.value     = compiler.core().render(ref).value(),
                    .arguments = {}};
  const auto args = compiler.stdlib().argumentsOf(ref);
  if (!args.empty()) {
    const auto functor = compiler.stdlib().functorOf(ref);
    if (!functor) {
      throw std::runtime_error("Prolog result has an invalid functor cell");
    }
    result.value = *functor;
    for (auto arg : args)
      result.arguments.push_back(
          captureLogic(compiler, arg, active, cells, limit));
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

CellRef materializeLace(ResultBuilder &builder, vlace::Compiler &compiler,
                        vlace::ValuePtr raw,
                        std::unordered_map<const vlace::Value *, CellRef> &seen,
                        std::size_t depth = 0) {
  builder.arena().consumeWork();
  if (const auto limit = nestingSnapshot().get()->vlaceValue; depth >= limit)
    throw LimitStop("Vlace result nesting budget exhausted",
                    nesting_key::vlaceValue,
                    static_cast<std::int64_t>(limit));
  auto forced = compiler.forceValue(std::move(raw));
  if (!forced) refuse(forced.error().detail, forced.error().limitKey);
  const auto &v = *forced;
  if (!v) throw std::runtime_error("Empty Vlace result");
  if (auto found = seen.find(v.get()); found != seen.end())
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
    seen.emplace(v.get(), root);
    if ((v->tag == "Cell" || v->tag == "Dim") && v->args.size() == 1) {
      auto ref = compiler.forceValue(v->args.front());
      if (!ref || (*ref)->kind != Kind::Int || (*ref)->i < 0 ||
          static_cast<std::uint64_t>((*ref)->i) >
              std::numeric_limits<CellRef>::max() ||
          !builder.arena().contains(static_cast<CellRef>((*ref)->i)))
        throw std::runtime_error("Invalid Vlace cell capability in result");
      builder.linkValue(root, static_cast<CellRef>((*ref)->i));
      return root;
    }
    CellRef tail = root;
    for (const auto &arg : v->args) {
      auto record = builder.arena().makeCell();
      builder.link(tail, builder.arguments(), record);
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

class VplRoute final : public mesh::SourceFrontend {
public:
  std::expected<void, mesh::MeshRefusal>
  checkSyntax(std::string_view source, SyntaxLimits limits) const override {
    return checkTokens<vpl::Lexer>(source, limits);
  }
  void evaluate(WorkerContext &context, ResultBuilder &result, CellRef &tail,
                std::string_view source,
                EvaluationBudget budget) const override {
    vpl::Executor executor(context.core, context.vm);
    auto execution = executor.execute(source, budget.maxCycles);
    if (!execution)
      refuse(execution.error().message, execution.error().limitKey);
    if (auto value = vplCell(result, execution->view, result.root()))
      result.append(tail, *value);
  }
};

class VqueryRoute final : public mesh::SourceFrontend {
public:
  // VQL's token check lives with its lexer, so this layer does not include
  // the VQL tokenizer either.
  std::expected<void, mesh::MeshRefusal>
  checkSyntax(std::string_view source, SyntaxLimits limits) const override {
    return vql::checkSourceSyntax(source, limits.tokens, limits.nesting)
        .transform_error(
            [&](const auto &stop) { return meshRefusal(stop, limits); });
  }
  // QueryExecutor installs VQL's contract executor on the worker VM (§7.9).
  void evaluate(WorkerContext &context, ResultBuilder &result, CellRef &tail,
                std::string_view source,
                EvaluationBudget budget) const override {
    vql::VQLEngine engine(context.core);
    vql::QueryExecutor executor(engine, context.vm,
                                {.mode      = vql::QueryExecutionMode::Vortex,
                                 .maxCycles = budget.maxCycles});
    const auto execution = executor.execute(source);
    if (!execution)
      refuse(execution.error().message, execution.error().limitKey);
    for (auto value : *execution) result.append(tail, value);
  }
};

class VprologRoute final : public mesh::SourceFrontend {
public:
  std::expected<void, mesh::MeshRefusal>
  checkSyntax(std::string_view source, SyntaxLimits limits) const override {
    return checkTokens<vprolog::Lexer>(source, limits);
  }
  void evaluate(WorkerContext &context, ResultBuilder &result, CellRef &tail,
                std::string_view source,
                EvaluationBudget budget) const override {
    vprolog::Parser parser(source);
    auto program = parser.parseProgram();
    vprolog::Compiler compiler(context.core);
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
      compiler.stdlib().solve(
          query.goals,
          [&](const LogicSolution &solution) {
            if (solutions.size() >= budget.maxSolutions)
              throw std::runtime_error("Prolog solution budget exhausted");
            auto &row = solutions.emplace_back();
            for (const auto &[name, ref] : query.variables) {
              std::unordered_set<CellRef> active;
              const auto bound = solution.varMap.find(ref);
              row.push_back(
                  {name,
                   captureLogic(compiler,
                                bound == solution.varMap.end() ? ref
                                                               : bound->second,
                                active, capturedCells, budget.maxCells)});
            }
            return true;
          },
          compiler.customPredicates(), budget.maxSolutions + 1);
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
  std::expected<void, mesh::MeshRefusal>
  checkSyntax(std::string_view source, SyntaxLimits limits) const override {
    return checkTokens<vlace::Lexer>(source, limits);
  }
  void evaluate(WorkerContext &context, ResultBuilder &result, CellRef &tail,
                std::string_view source,
                EvaluationBudget /*budget*/) const override {
    // The evaluator's arena limits bound VLACE; it takes no cycle budget.
    vlace::Parser parser(source);
    auto program = parser.parseProgram();
    if (!program) refuse(program.error().detail, program.error().limitKey);
    vlace::TypeChecker checker;
    auto type = checker.checkProgram(*program);
    if (!type) refuse(type.error().detail, type.error().limitKey);
    vlace::Compiler compiler(context.core, context.vm);
    auto value = compiler.evaluateProgram(*program);
    if (!value) refuse(value.error().detail, value.error().limitKey);
    std::unordered_map<const vlace::Value *, CellRef> seen;
    result.append(tail, materializeLace(result, compiler, *value, seen));
  }
};

} // namespace

const mesh::SourceRoutes &sourceRoutes() {
  static const mesh::SourceRoutes routes = [] {
    mesh::SourceRoutes table;
    table.install(Frontend::Vpl, std::make_shared<VplRoute>())
        ->install(Frontend::Vquery, std::make_shared<VqueryRoute>())
        ->install(Frontend::Vprolog, std::make_shared<VprologRoute>())
        ->install(Frontend::Vlace, std::make_shared<VlaceRoute>());
    return table;
  }();
  return routes;
}

std::expected<mesh::EvaluatedValue, mesh::MeshRefusal>
evaluate(Frontend frontend, std::string_view source, EvaluationBudget budget,
         const Manifold *snapshot, const xanadu::SpanReader *reader,
         SyntaxLimits syntax) {
  return mesh::evaluate(sourceRoutes(), frontend, source, budget, snapshot,
                        reader, syntax);
}

} // namespace xanadu::frontend_runner
