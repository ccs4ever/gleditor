#include "common/xanadu/vql/compiler.hpp"
#include "common/xanadu/vql/invocation.hpp"

#include <algorithm>
#include <functional>
#include <memory>
#include <stdexcept>
#include <type_traits>
#include <utility>

namespace xanadu::vql {
namespace {

template <class Action> struct RestoreScope {
  Action action;
  ~RestoreScope() { action(); }
};

TypeExpr optionalAnyType() {
  return TypeExpr{.unionType = UnionType{
                      .members = {PrimaryType{
                          .kind       = BasicType{.kind = BasicType::Kind::Any},
                          .isOptional = true}}}};
}

TypeExpr destructureContract(const DestructurePattern &source) {
  auto pattern = source;
  for (auto &field : pattern.fields) {
    if (!field.isContext && !field.type) {
      // Shape contracts refuse missing fields; Optional Any retains VQL's
      // BindEmpty behavior for untyped destructuring fields.
      field.type = std::make_shared<TypeExpr>(optionalAnyType());
    }
  }
  TypeExpr contract{
      .unionType =
          UnionType{.members = {PrimaryType{
                        .kind = ShapeType{.pattern = std::move(pattern)}}}}};
  return contract;
}

} // namespace

std::optional<zigzag::CellRef>
VQLCompiler::compileExecutionBlock(const ExecutionBlock &block) {
  using zigzag::CellRef;
  using zigzag::vortex::OpcodeKind;

  // The last statement of a frame body: its returns are tail positions unless
  // it loops, which needs the frame after the call. A `where` is a filter
  // before the action, the shape of an `if` without `else`: on a pass the
  // action is the last thing that runs, on a fail the block ends with no
  // result.
  const bool tailBlock =
      std::exchange(tailBlock_, nullptr) == &block &&
      std::ranges::none_of(block.bindings, [](const auto &binding) {
        return std::holds_alternative<ForClause>(binding);
      });
  const CellRef resultStream = emitStreamClear();
  lastResultCells_           = {resultStream};

  const auto bindLet = [&](const LetClause &let,
                           const bool inLoop) -> std::vector<CellRef> {
    const auto *functorPath  = std::get_if<PathExpression>(&let.target);
    const auto *functorValue = std::get_if<ValueExpr>(&let.target);
    const auto functor = functorPath != nullptr ? functorArgument(*functorPath)
                         : functorValue != nullptr
                             ? functorArgument(*functorValue)
                             : std::nullopt;
    if (functor) {
      functorBindings_[let.varName] = *functor;
      varBindings_.erase(let.varName);
      streamBindings_.erase(let.varName);
      return {};
    }

    functorBindings_.erase(let.varName);
    std::vector<CellRef> values;
    // `let $t := $s` passes a shape on; anything else reading it is a use.
    if (functorPath) {
      const ShapeUseScope passesOn{*this, namesBareVariable(*functorPath),
                                   "a let source"};
      compilePathExpression(*functorPath, core_.home());
      values = lastResultCells_;
    } else if (functorValue) {
      const ShapeUseScope passesOn{*this, namesBareVariable(*functorValue),
                                   "a let source"};
      values = compileArgument(*functorValue, ambientContext_);
    }
    streamBindings_[let.varName] = values;
    const std::optional<CellRef> value =
        values.empty() ? std::nullopt : std::optional{values.front()};
    varBindings_[let.varName] = value;
    if (value && dynamicStreams_.contains(*value)) return values;

    if (!inLoop) {
      const CellRef bind = emitOp(OpcodeKind::Bind, "#BIND " + let.varName);
      emitInputConstant(bind, let.varName);
      if (value) emitInput(bind, *value);
    }
    return values;
  };

  // Returns whether every path of @p action ended in a tail row.
  std::function<bool(const ActionClause &, bool, bool)> compileAction;
  compileAction = [&](const ActionClause &action, const bool inLoop,
                      const bool tail) -> bool {
    return std::visit(
        [&](const auto &clause) -> bool {
          using Clause = std::decay_t<decltype(clause)>;
          if constexpr (std::is_same_v<Clause, ReturnClause>) {
            if (tail && clause.items.size() == 1)
              if (const auto *bare =
                      std::get_if<PathExpression>(&clause.items.front().item)) {
                // `return f(...)`, written with no parentheses, is a path
                // whose only step is the call. It is the same call as the
                // parenthesised value when nothing else rides on the path and
                // the actuals cover every formal, so the call needs no
                // receiver from the context.
                const auto *call = bare->steps.size() == 1
                                       ? std::get_if<FunctionInvocation>(
                                             &bare->steps.front().selector)
                                       : nullptr;
                const auto definition =
                    call ? definitions_.find(call->name) : definitions_.end();
                const auto &step = bare->steps.front();
                if (call && definition != definitions_.end() &&
                    reusableFrameDefinitions_.contains(call->name) &&
                    bare->isInvocationRoot && !bare->isFunctor &&
                    bare->anchor.kind == AnchorKind::Context &&
                    !bare->anchor.derefMaster && !bare->anchor.versionPin &&
                    bare->anchorPredicates.empty() && !bare->anchorProjection &&
                    !bare->shapeProjection && !bare->cloneTail &&
                    step.predicates.empty() && step.shapePredicates.empty() &&
                    !step.projectionAfter && !step.rangeClamp &&
                    !step.versionPin && !step.derefMaster &&
                    !step.capturedFunctor &&
                    step.yieldMode == YieldMode::Default &&
                    call->args.size() >= definition->second.params.size()) {
                  const ValueExpr asValue{
                      .kind = std::make_shared<FunctionInvocation>(*call)};
                  std::vector<CellRef> values;
                  requirePositionalArguments(*call);
                  if (compileTailValue(asValue, ambientContext_, values))
                    return true;
                  // Not lowered as a tail call (the callee is not a frame):
                  // the compile above already emitted it as a value call.
                  emitAppendStream(resultStream, values);
                  return false;
                }
              }
            if (tail && clause.items.size() == 1)
              if (const auto *value =
                      std::get_if<ReturnValue>(&clause.items.front().item);
                  value &&
                  (std::holds_alternative<std::shared_ptr<FunctionInvocation>>(
                       value->expression.kind) ||
                   std::holds_alternative<
                       std::shared_ptr<RuntimeClosureInvocation>>(
                       value->expression.kind))) {
                std::vector<CellRef> values;
                const ShapeUseScope returned{
                    *this,
                    activeCalls_.empty() &&
                        namesBareVariable(value->expression),
                    "a definition's returned value"};
                if (compileTailValue(value->expression, ambientContext_,
                                     values))
                  return true;
                emitAppendStream(resultStream, values);
                return false;
              }
            for (const auto &item : clause.items) {
              if (const auto *path = std::get_if<PathExpression>(&item.item)) {
                // Returning the handle itself is allowed at the top of the
                // query; inside a definition it would be a copy of the cell.
                const ShapeUseScope returned{
                    *this, activeCalls_.empty() && namesBareVariable(*path),
                    "a definition's returned value"};
                compilePathExpression(*path, core_.home());
                emitAppendStream(resultStream, lastResultCells_);
              } else if (const auto *value =
                             std::get_if<ReturnValue>(&item.item)) {
                const auto *path = std::get_if<std::shared_ptr<PathExpression>>(
                    &value->expression.kind);
                const bool functorPath =
                    path && *path &&
                    ((*path)->isFunctor ||
                     ((*path)->anchor.kind == AnchorKind::Variable &&
                      functorBindings_.contains((*path)->anchor.name)));
                if (functorPath || isFunctorArgument(value->expression)) {
                  throw std::invalid_argument(
                      "path functors cannot be returned as values");
                }
                const ShapeUseScope returned{
                    *this,
                    activeCalls_.empty() &&
                        namesBareVariable(value->expression),
                    "a definition's returned value"};
                const auto values =
                    compileArgument(value->expression, ambientContext_);
                emitAppendStream(resultStream, values);
              } else {
                compileFieldWeave(std::get<FieldWeave>(item.item),
                                  resultStream);
              }
            }
            return false;
          } else if constexpr (std::is_same_v<Clause, EffectClause>) {
            const CellRef group = beginMutationGroup("#EXPLICIT_WEAVE_GROUP");
            for (const auto &item : clause.items) {
              std::visit(
                  [&](const auto &effect) {
                    using Effect = std::decay_t<decltype(effect)>;
                    if constexpr (std::is_same_v<Effect, PathExpression>) {
                      compilePathExpression(effect, core_.home());
                      emitAppendStream(resultStream, lastResultCells_);
                    } else if constexpr (std::is_same_v<Effect, LetClause>) {
                      const auto values = bindLet(effect, inLoop);
                      emitAppendStream(resultStream, values);
                    } else {
                      throw std::invalid_argument(
                          "nested weave loops require Vortex control lowering");
                    }
                  },
                  item.item);
            }
            endMutationGroup(group, "#EXPLICIT_WEAVE_GROUP_END");
            return false;
          } else if constexpr (std::is_same_v<Clause, ConditionalClause>) {
            // An if has no candidate for a shape to be tested against.
            refuseShapeConditions(clause.condition, "an if condition");
            const auto condition = compileBooleanExpr(
                clause.condition, ambientContext_.value_or(core_.home()));
            if (!condition) {
              throw std::invalid_argument(
                  "conditional action has no compiled predicate");
            }
            const CellRef otherwise = mintOpcode(OpcodeKind::Nop, "#IF_ELSE");
            const CellRef branch =
                emitOp(OpcodeKind::BranchFalseCell, "#IF_FALSE");
            emitInput(branch, *condition);
            emitInput(branch, otherwise);
            const auto compileScopedAction =
                [&](const ActionClause &nested) -> bool {
              auto variables     = varBindings_;
              auto streams       = streamBindings_;
              auto functors      = functorBindings_;
              const auto context = ambientContext_;
              const RestoreScope restore{[&] {
                varBindings_     = std::move(variables);
                streamBindings_  = std::move(streams);
                functorBindings_ = std::move(functors);
                ambientContext_  = context;
              }};
              return compileAction(nested, inLoop, tail);
            };
            // An arm that ended in a tail row has no successor to jump from,
            // so it needs no jump to the join either.
            const bool thenEnded =
                clause.thenClause && compileScopedAction(*clause.thenClause);
            if (clause.elseClause) {
              const CellRef done = mintOpcode(OpcodeKind::Nop, "#IF_DONE");
              if (!thenEnded) {
                const CellRef join =
                    emitOp(OpcodeKind::BranchFalseCell, "#IF_JOIN");
                emitInputConstant(join, false);
                emitInput(join, done);
              }
              appendOpcode(otherwise);
              const bool elseEnded = compileScopedAction(*clause.elseClause);
              appendOpcode(done);
              return thenEnded && elseEnded;
            }
            appendOpcode(otherwise);
            return false;
          } else {
            throw std::invalid_argument("unsupported VQL action clause");
          }
        },
        action.clause);
  };

  std::function<void(std::size_t, bool)> compileBindings;
  compileBindings = [&](const std::size_t index, const bool inLoop) {
    if (index == block.bindings.size()) {
      if (!block.where) {
        compileAction(block.action, inLoop, tailBlock && !inLoop);
        return;
      }
      const auto predicate = compileBooleanExpr(
          block.where->condition, ambientContext_.value_or(core_.home()));
      if (!predicate) {
        throw std::invalid_argument("where clause has no compiled predicate");
      }
      const CellRef skip = mintOpcode(OpcodeKind::Nop, "#WHERE_SKIP");
      const CellRef branch =
          emitOp(OpcodeKind::BranchFalseCell, "#WHERE_FALSE");
      emitInput(branch, *predicate);
      emitInput(branch, skip);
      compileAction(block.action, inLoop, tailBlock && !inLoop);
      appendOpcode(skip);
      return;
    }

    const auto &binding = block.bindings[index];
    if (const auto *let = std::get_if<LetClause>(&binding)) {
      (void)bindLet(*let, inLoop);
      compileBindings(index + 1, inLoop);
      return;
    }

    const auto &loop = std::get<ForClause>(binding);
    compilePathExpression(loop.inPath, core_.home());
    std::vector<CellRef> source = lastResultCells_;
    refuseViewHandles(source, "a for loop source");
    const CellRef iterator = core_.arena().makeCell();
    const CellRef begin    = emitOp(OpcodeKind::StreamBegin, "#FOR_BEGIN");
    for (const auto cell : source) emitInput(begin, cell);
    emitOutput(begin, iterator);
    emitIteratorLoop(iterator, [&](const CellRef item) {
      auto variables     = varBindings_;
      auto streams       = streamBindings_;
      auto functors      = functorBindings_;
      const auto context = ambientContext_;
      const RestoreScope restore{[&] {
        varBindings_     = std::move(variables);
        streamBindings_  = std::move(streams);
        functorBindings_ = std::move(functors);
        ambientContext_  = context;
      }};
      ambientContext_ = item;
      functorBindings_.erase(loop.varName);
      streamBindings_[loop.varName] = {item};
      varBindings_[loop.varName]    = item;

      std::optional<CellRef> skip;
      if (loop.destructurePattern) {
        const auto contract = destructureContract(*loop.destructurePattern);
        const CellRef matched =
            emitContractMatch(contract, std::span{&item, std::size_t{1}}, true);
        skip = mintOpcode(OpcodeKind::Nop, "#FOR_PATTERN_SKIP");
        const CellRef branch =
            emitOp(OpcodeKind::BranchFalseCell, "#FOR_PATTERN_FALSE");
        emitInput(branch, matched);
        emitInput(branch, *skip);
      }
      compileBindings(index + 1, true);
      if (skip) appendOpcode(*skip);
    });
  };

  compileBindings(0, false);
  lastResultCells_ = {resultStream};
  return resultStream;
}

} // namespace xanadu::vql
