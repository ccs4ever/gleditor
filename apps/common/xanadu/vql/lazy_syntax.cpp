/**
 * @file lazy_syntax.cpp
 * @brief The pass that marks a VQL program's lazy values (lazy_syntax.hpp).
 */
#include "common/xanadu/vql/lazy_syntax.hpp"

#include <algorithm>
#include <memory>
#include <ranges>
#include <string>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <variant>

#include "common/xanadu/vql/query_error.hpp"

namespace xanadu::vql {
namespace {

/// Levels the marker spends on each term of an expression chain (measured:
/// three, the binary node, its operand and the value that holds it; four
/// allowed), and the levels the program itself adds around the chain (the
/// query, a def or block, a statement and its value). Together they bound
/// `vql.expression.max_depth` terms.
constexpr std::size_t levelsPerTerm = 4;
constexpr std::size_t programLevels = 16;

/// The one call @p value is, whichever way it was parsed: `f(x)` in a value
/// and `f(x)` as a path whose only step is the call.
FunctionInvocation *soleCall(ValueExpr &value) {
  if (auto *call =
          std::get_if<std::shared_ptr<FunctionInvocation>>(&value.kind))
    return call->get();
  auto *path = std::get_if<std::shared_ptr<PathExpression>>(&value.kind);
  if (!path || !*path || !(*path)->isInvocationRoot ||
      (*path)->steps.size() != 1 || (*path)->shapeProjection ||
      (*path)->cloneTail)
    return nullptr;
  auto &step = (*path)->steps.front();
  if (step.derefMaster || !step.predicates.empty() ||
      !step.shapePredicates.empty() || step.projectionAfter ||
      step.rangeClamp || step.versionPin ||
      step.yieldMode != YieldMode::Default)
    return nullptr;
  return std::get_if<FunctionInvocation>(&step.selector);
}

const std::string *bareVariable(const PathExpression &path) {
  const bool bare = path.anchor.kind == AnchorKind::Variable &&
                    !path.isFunctor && !path.anchor.derefMaster &&
                    !path.anchor.versionPin && path.anchorPredicates.empty() &&
                    !path.anchorProjection && path.steps.empty() &&
                    !path.shapeProjection && !path.cloneTail;
  return bare ? &path.anchor.name : nullptr;
}

const std::string *bareVariable(const ValueExpr &value) {
  if (const auto *name = std::get_if<std::string>(&value.kind)) return name;
  const auto *path = std::get_if<std::shared_ptr<PathExpression>>(&value.kind);
  return path && *path ? bareVariable(**path) : nullptr;
}

FunctionInvocation callOf(const std::string_view name,
                          std::vector<ValueExpr> arguments) {
  FunctionInvocation call{.name = std::string{name},
                          .args = std::move(arguments)};
  call.argNames.resize(call.args.size());
  return call;
}

ValueExpr valueOf(FunctionInvocation call) {
  return ValueExpr{.kind =
                       std::make_shared<FunctionInvocation>(std::move(call))};
}

/// One walk over a copy of a program. A walk that only looks for effects is
/// the same walk with `findingEffects_` set, over a copy that is dropped.
class LazyMarker {
public:
  explicit LazyMarker(const QueryExpression &query, const std::size_t maxTerms)
      : maxDepth_(maxTerms * levelsPerTerm + programLevels) {
    for (const auto &definition : query.defs)
      definitions_.emplace(definition.name, &definition);
  }

  /// Whether any part of the program is lazy.
  [[nodiscard]] bool found() const noexcept { return found_; }
  /// Whether a closure was handed a lazy value, so that any lambda of the
  /// program may be the one that receives it.
  [[nodiscard]] bool lazyToClosure() const noexcept { return lazyToClosure_; }
  void lambdasMayReceive() noexcept { lambdasMayReceive_ = true; }

  void query(QueryExpression &query) {
    for (auto &definition : query.defs) this->definition(definition);
    script(query.body);
    std::visit([this](auto &part) { statementPart(part); }, query.expr);
  }

private:
  /// A lazy variable: its declared type, if any.
  struct LazyName {
    std::shared_ptr<TypeExpr> type;
  };
  using Names = std::unordered_map<std::string, LazyName>;

  struct Deeper {
    explicit Deeper(LazyMarker &marker) : marker(marker) {
      if (++marker.depth_ > marker.maxDepth_) {
        --marker.depth_;
        throw QueryRefusal(QueryErrorCategory::Budget,
                           "a VQL program is nested more than " +
                               std::to_string(marker.maxDepth_) +
                               " levels deep, past the vql.expression."
                               "max_depth terms of one expression");
      }
    }
    ~Deeper() { --marker.depth_; }
    Deeper(const Deeper &)            = delete;
    Deeper &operator=(const Deeper &) = delete;
    LazyMarker &marker;
  };

  template <class T, class Action>
  void own(std::shared_ptr<T> &node, Action action) {
    if (!node) return;
    const Deeper deeper{*this};
    node = std::make_shared<T>(*node);
    action(*node);
  }

  void effect(const std::string_view what) {
    if (effect_.empty()) effect_ = what;
  }

  /// Notes the effects of a call of @p name that gives its first @p given
  /// parameters.
  void noteEffectsOf(const std::string &name, const std::size_t given) {
    if (!findingEffects_) return;
    const auto found = definitions_.find(name);
    if (found == definitions_.end()) {
      if (name == "sort_into") effect("sort_into");
      return;
    }
    if (found->second->effect == DefDeclaration::Effect::Weave)
      effect("the weave def " + name);
    if (!entered_.insert(name + "/" + std::to_string(given)).second) return;
    // A default runs in the call that leaves its argument out.
    for (const auto &param : found->second->params | std::views::drop(given))
      if (param.defaultValue && !param.isLazy) {
        ValueExpr left = *param.defaultValue;
        this->value(left);
      }
    auto body = found->second->body;
    this->body(body);
  }

  /// Refuses an expression that would run at an unknown time, or twice, and
  /// writes when it does.
  void requirePure(const ValueExpr &delayed) {
    if (findingEffects_) return;
    LazyMarker finder{*this};
    finder.findingEffects_ = true;
    finder.effect_.clear();
    finder.entered_.clear();
    ValueExpr copy = delayed;
    finder.value(copy);
    if (!finder.effect_.empty())
      throw QueryRefusal(
          QueryErrorCategory::Unsupported,
          "a lazy VQL expression runs when its value is first needed, or not "
          "at all, so it cannot have an effect; this one has " +
              finder.effect_);
  }

  [[nodiscard]] const LazyName *lazyName(const std::string *name) const {
    if (!name) return nullptr;
    const auto found = names_.find(*name);
    return found == names_.end() ? nullptr : &found->second;
  }

  [[nodiscard]] bool isDefined(const std::string &name) const {
    return definitions_.contains(name);
  }

  [[nodiscard]] FunctionInvocation look(const std::string &name) const {
    std::vector<ValueExpr> arguments;
    arguments.reserve(2);
    arguments.push_back(ValueExpr{.kind = name});
    if (const auto &type = names_.at(name).type)
      arguments.push_back(ValueExpr{
          .kind = std::make_shared<PathLambda>(PathLambda{
              .params = {LambdaParam{.target = name, .type = type}},
              .body = std::make_shared<ValueExpr>(ValueExpr{.kind = name})})});
    return callOf(kLookCall, std::move(arguments));
  }

  /// Makes @p value a lazy value of the expression it was.
  void delay(ValueExpr &value) {
    found_ = true;
    requirePure(value);
    this->value(value);
    value = valueOf(callOf(kDelayCall, {std::move(value)}));
  }

  /// Marks @p value if it is itself a lazy value: a lazy variable, or a
  /// written `lazy(...)`.
  bool passesLazy(ValueExpr &value) {
    if (const auto *name = bareVariable(value); lazyName(name)) {
      value = valueOf(
          callOf(kPassLazyCall, {ValueExpr{.kind = std::string{*name}}}));
      return true;
    }
    if (auto *call = soleCall(value);
        call && call->name == "lazy" && !isDefined("lazy")) {
      requireOne(*call);
      ValueExpr delayed = call->args.front();
      delay(delayed);
      value = std::move(delayed);
      return true;
    }
    return false;
  }

  /// An actual of a lazy formal: the call need not say `lazy`.
  void lazyActual(ValueExpr &value) {
    if (passesLazy(value) || std::holds_alternative<ScalarLiteral>(value.kind))
      return;
    delay(value);
  }

  static void requireOne(const FunctionInvocation &call) {
    if (call.args.size() != 1 ||
        std::ranges::any_of(call.argNames, [](const std::string &name) {
          return !name.empty();
        }))
      throw QueryRefusal(QueryErrorCategory::Malformed,
                         call.name + "() takes one expression");
  }

  void call(FunctionInvocation &call, const bool mayInjectContext) {
    const auto definition = definitions_.find(call.name);
    const std::size_t shift =
        definition != definitions_.end() && mayInjectContext &&
                definition->second->params.size() > call.args.size()
            ? 1
            : 0;
    noteEffectsOf(call.name, call.args.size() + shift);
    if (definition == definitions_.end() &&
        (call.name == "lazy" || call.name == "force")) {
      requireOne(call);
      found_ = true;
      // Looked at at once, a lazy value is only its expression.
      if (call.name == "lazy" || !passesLazy(call.args.front()))
        value(call.args.front());
      return;
    }
    if (definition == definitions_.end()) {
      // An import may take an argument unevaluated; the compiler asks its
      // export (compileImportedCall). A built-in looks at what it is given,
      // and is known by name only there, so both are told.
      for (auto &argument : call.args) {
        auto *written = soleCall(argument);
        if (written && written->name == "lazy" && !isDefined("lazy"))
          passesLazy(argument);
        else if (const auto *name = bareVariable(argument); lazyName(name))
          argument = valueOf(look(std::string{*name}));
        else
          value(argument);
      }
      return;
    }
    const auto &params = definition->second->params;
    for (std::size_t index = 0; index < call.args.size(); ++index) {
      const LambdaParam *formal = nullptr;
      if (index + shift < params.size())
        formal = &params[index + shift];
      else if (!params.empty() && params.back().isVariadic)
        formal = &params.back();
      if (formal && formal->isLazy)
        lazyActual(call.args[index]);
      else
        value(call.args[index]);
    }
  }

  void value(ValueExpr &value) {
    const Deeper deeper{*this};
    if (const auto *name = bareVariable(value); lazyName(name)) {
      value = valueOf(look(std::string{*name}));
      return;
    }
    std::visit(
        [this](auto &part) {
          using Part = std::decay_t<decltype(part)>;
          if constexpr (std::is_same_v<Part, std::shared_ptr<PathExpression>>) {
            own(part, [this](PathExpression &node) { path(node); });
          } else if constexpr (std::is_same_v<
                                   Part, std::shared_ptr<FunctionInvocation>>) {
            own(part, [this](FunctionInvocation &node) { call(node, false); });
          } else if constexpr (std::is_same_v<
                                   Part,
                                   std::shared_ptr<RuntimeClosureInvocation>>) {
            own(part,
                [this](RuntimeClosureInvocation &node) { closureCall(node); });
          } else if constexpr (std::is_same_v<Part,
                                              std::shared_ptr<ShapeLiteral>>) {
            own(part, [this](ShapeLiteral &node) { shape(node); });
          } else if constexpr (std::is_same_v<Part,
                                              std::shared_ptr<PathLambda>>) {
            own(part, [this](PathLambda &node) { lambda(node); });
          } else if constexpr (std::is_same_v<Part,
                                              std::shared_ptr<BooleanExpr>>) {
            own(part, [this](BooleanExpr &node) { boolean(node); });
          } else if constexpr (std::is_same_v<
                                   Part, std::shared_ptr<BinaryValueExpr>>) {
            own(part, [this](BinaryValueExpr &node) {
              valuePointer(node.left);
              valuePointer(node.right);
            });
          }
        },
        value.kind);
  }

  void valuePointer(std::shared_ptr<ValueExpr> &node) {
    own(node, [this](ValueExpr &part) { value(part); });
  }

  void closureCall(RuntimeClosureInvocation &call) {
    value(call.callee);
    for (auto &argument : call.args) {
      auto *written = soleCall(argument);
      if (written && written->name == "lazy" && !isDefined("lazy")) {
        lazyToClosure_ = true;
        passesLazy(argument);
      } else {
        value(argument);
      }
    }
  }

  void boolean(BooleanExpr &expression) {
    for (auto &term : expression.terms)
      for (auto &factor : term.factors) {
        if (auto *comparison = std::get_if<ComparisonExpr>(&factor.test)) {
          valuePointer(comparison->left);
          valuePointer(comparison->right);
          continue;
        }
        std::visit(
            [this](auto &part) {
              using Part = std::decay_t<decltype(part)>;
              if constexpr (std::is_same_v<Part,
                                           std::shared_ptr<PathExpression>>)
                own(part, [this](PathExpression &node) { path(node); });
              else if constexpr (std::is_same_v<Part,
                                                std::shared_ptr<ValueExpr>>)
                valuePointer(part);
              else if constexpr (std::is_same_v<
                                     Part, std::shared_ptr<FunctionInvocation>>)
                own(part,
                    [this](FunctionInvocation &node) { call(node, true); });
              else if constexpr (std::is_same_v<Part,
                                                std::shared_ptr<ShapeLiteral>>)
                own(part, [this](ShapeLiteral &node) { shape(node); });
            },
            std::get<PredicateTest>(factor.test).kind);
      }
  }

  void shape(ShapeLiteral &literal) {
    const Deeper deeper{*this};
    for (auto &entry : literal.rules)
      std::visit(
          [this](auto &rule) {
            using Rule = std::decay_t<decltype(rule)>;
            if constexpr (std::is_same_v<Rule,
                                         std::shared_ptr<FunctionInvocation>>)
              own(rule, [this](FunctionInvocation &node) { call(node, true); });
            else if constexpr (std::is_same_v<Rule, DimensionShapeRule>)
              valuePointer(rule.targetValue);
            else if constexpr (std::is_same_v<Rule, VirtualDimensionDefRule> ||
                               std::is_same_v<Rule, DimensionDefaultRule>)
              valuePointer(rule.expr);
            else if constexpr (std::is_same_v<Rule,
                                              std::shared_ptr<ShapeLiteral>>)
              own(rule, [this](ShapeLiteral &node) { shape(node); });
          },
          entry.rule);
  }

  void projection(std::optional<ShapeLiteral> &literal) {
    if (!literal) return;
    // A projection links its rules' targets into the projected cell.
    if (std::ranges::any_of(literal->rules, [](const ShapeRule &entry) {
          const auto *rule = std::get_if<DimensionShapeRule>(&entry.rule);
          return (rule && rule->targetValue) ||
                 std::holds_alternative<DimensionDefaultRule>(entry.rule);
        }))
      effect("a projection that links cells");
    shape(*literal);
  }

  void create(CreateValue &created) {
    effect("a cell it creates");
    valuePointer(created.expr);
  }

  void path(PathExpression &path) {
    const Deeper deeper{*this};
    auto &anchor = path.anchor;
    if (anchor.kind == AnchorKind::Variable && lazyName(&anchor.name)) {
      // `$x -> +d.a` reads on from the value: a walk from the look.
      PathStep first{.selector        = look(anchor.name),
                     .derefMaster     = anchor.derefMaster,
                     .predicates      = std::move(path.anchorPredicates),
                     .projectionAfter = std::move(path.anchorProjection),
                     .versionPin      = std::move(anchor.versionPin)};
      path.anchorPredicates.clear();
      path.anchorProjection.reset();
      anchor                = AnchorNode{.kind = AnchorKind::Context};
      path.isInvocationRoot = true;
      path.steps.insert(path.steps.begin(), std::move(first));
      const LookStep skip{*this};
      steps(path);
    } else {
      steps(path);
    }
    if (anchor.createValue) create(*anchor.createValue);
    if (anchor.generator)
      for (auto &argument : anchor.generator->args) value(argument);
    if (anchor.storeAnchor)
      for (auto &argument : anchor.storeAnchor->args) value(argument);
    for (auto &predicate : path.anchorPredicates) boolean(predicate);
    projection(path.anchorProjection);
    projection(path.shapeProjection);
    if (path.cloneTail) {
      effect("a clone it attaches");
      for (auto &operand : path.cloneTail->operands) {
        own(operand.path, [this](PathExpression &node) { this->path(node); });
        if (operand.bareCreate) create(*operand.bareCreate);
      }
    }
  }

  /// The first step is a look this pass made: its arguments are done.
  struct LookStep {
    explicit LookStep(LazyMarker &marker) : marker(marker) {
      marker.madeLook_ = true;
    }
    ~LookStep() { marker.madeLook_ = false; }
    LookStep(const LookStep &)            = delete;
    LookStep &operator=(const LookStep &) = delete;
    LazyMarker &marker;
  };

  void steps(PathExpression &path) {
    for (auto &step : path.steps) this->step(step);
  }

  void step(PathStep &step) {
    const Deeper deeper{*this};
    std::visit(
        [this](auto &selector) {
          using Selector = std::decay_t<decltype(selector)>;
          if constexpr (std::is_same_v<Selector, SignedDimensionStep>) {
            for (auto &created : selector.creates) create(created);
          } else if constexpr (std::is_same_v<
                                   Selector,
                                   std::shared_ptr<MacroDimensionGroup>>) {
            own(selector, [this](MacroDimensionGroup &group) {
              for (auto &nested : group.steps) this->step(nested);
            });
          } else if constexpr (std::is_same_v<Selector, FunctionInvocation>) {
            if (!std::exchange(madeLook_, false)) call(selector, true);
          } else if constexpr (std::is_same_v<Selector, SliceSelectorStep> ||
                               std::is_same_v<Selector, DocSelectorStep>) {
            own(selector.predicateFilter,
                [this](BooleanExpr &node) { boolean(node); });
          } else if constexpr (std::is_same_v<Selector, PathMorphism>) {
            effect("a link it makes");
            for (auto &target : selector.targets) value(target);
          } else if constexpr (std::is_same_v<Selector, VirtualDimensionStep>) {
            value(selector.expr);
          } else if constexpr (std::is_same_v<Selector, PerspectiveStep>) {
            own(selector.targetStep,
                [this](PathStep &node) { this->step(node); });
          } else if constexpr (std::is_same_v<Selector,
                                              std::shared_ptr<PathLambda>>) {
            own(selector, [this](PathLambda &node) { lambda(node); });
          } else if constexpr (std::is_same_v<
                                   Selector,
                                   std::shared_ptr<RuntimeClosureInvocation>>) {
            own(selector,
                [this](RuntimeClosureInvocation &node) { closureCall(node); });
          }
        },
        step.selector);
    for (auto &predicate : step.predicates) boolean(predicate);
    for (auto &predicate : step.shapePredicates) shape(predicate);
    projection(step.projectionAfter);
  }

  void forget(const DestructurePattern &pattern) {
    for (const auto &field : pattern.fields)
      if (!field.varName.empty()) names_.erase(field.varName);
  }

  void bindParameters(std::vector<LambdaParam> &params, const bool isLambda) {
    for (auto &param : params) {
      if (param.isLazy) {
        found_           = true;
        const auto *name = std::get_if<std::string>(&param.target);
        if (!name || name->empty() || param.isVariadic)
          throw QueryRefusal(QueryErrorCategory::Unsupported,
                             "a lazy VQL parameter is one named variable, not "
                             "a pattern, '.' or a rest parameter");
        if (param.defaultValue)
          own(param.defaultValue,
              [this](ValueExpr &node) { lazyActual(node); });
        // Checked when the value is looked at, not when it is passed.
        names_.insert_or_assign(*name, LazyName{.type = param.type});
        param.type.reset();
        continue;
      }
      valuePointer(param.defaultValue);
      if (const auto *pattern = std::get_if<DestructurePattern>(&param.target))
        forget(*pattern);
      else if (const auto *name = std::get_if<std::string>(&param.target)) {
        if (isLambda && lambdasMayReceive_ && !param.isVariadic) {
          names_.insert_or_assign(*name, LazyName{.type = param.type});
          param.type.reset();
        } else {
          names_.erase(*name);
        }
      }
    }
  }

  void body(std::variant<std::shared_ptr<ValueExpr>,
                         std::shared_ptr<ScriptBody>> &body) {
    if (auto *expression = std::get_if<std::shared_ptr<ValueExpr>>(&body))
      valuePointer(*expression);
    else
      own(std::get<std::shared_ptr<ScriptBody>>(body),
          [this](ScriptBody &node) { script(node); });
  }

  void lambda(PathLambda &lambda) {
    const Names saved = names_;
    bindParameters(lambda.params, true);
    body(lambda.body);
    names_ = saved;
  }

  void definition(DefDeclaration &definition) {
    const Names saved = std::exchange(names_, {});
    bindParameters(definition.params, false);
    body(definition.body);
    names_ = saved;
  }

  void let(LetClause &clause) {
    ValueExpr target =
        std::holds_alternative<ValueExpr>(clause.target)
            ? std::get<ValueExpr>(clause.target)
            : ValueExpr{.kind = std::make_shared<PathExpression>(
                            std::get<PathExpression>(clause.target))};
    std::shared_ptr<TypeExpr> type;
    if (const auto *known = lazyName(bareVariable(target))) type = known->type;
    if (passesLazy(target)) {
      clause.target = std::move(target);
      names_.insert_or_assign(clause.varName, LazyName{.type = type});
      return;
    }
    std::visit(
        [this](auto &part) {
          if constexpr (std::is_same_v<std::decay_t<decltype(part)>, ValueExpr>)
            value(part);
          else
            path(part);
        },
        clause.target);
    names_.erase(clause.varName);
  }

  void forClause(ForClause &clause) {
    path(clause.inPath);
    names_.erase(clause.varName);
    if (clause.destructurePattern) forget(*clause.destructurePattern);
  }

  void effects(EffectClause &clause) {
    effect("a weave");
    const Deeper deeper{*this};
    for (auto &item : clause.items)
      std::visit(
          [this](auto &part) {
            using Part = std::decay_t<decltype(part)>;
            if constexpr (std::is_same_v<Part, LetClause>)
              let(part);
            else if constexpr (std::is_same_v<Part, PathExpression>)
              path(part);
            else {
              const Names saved = names_;
              forClause(part.first);
              own(part.second, [this](EffectClause &node) { effects(node); });
              names_ = saved;
            }
          },
          item.item);
  }

  void action(ActionClause &action) {
    const Deeper deeper{*this};
    std::visit(
        [this](auto &clause) {
          using Clause = std::decay_t<decltype(clause)>;
          if constexpr (std::is_same_v<Clause, ReturnClause>) {
            for (auto &item : clause.items)
              std::visit(
                  [this](auto &part) {
                    using Part = std::decay_t<decltype(part)>;
                    if constexpr (std::is_same_v<Part, PathExpression>)
                      path(part);
                    else if constexpr (std::is_same_v<Part, FieldWeave>)
                      for (auto &nested : part.steps) step(nested);
                    else
                      value(part.expression);
                  },
                  item.item);
          } else if constexpr (std::is_same_v<Clause, EffectClause>) {
            effects(clause);
          } else {
            boolean(clause.condition);
            // What an arm binds is its own, as compileAction has it.
            const Names saved = names_;
            own(clause.thenClause,
                [this](ActionClause &node) { this->action(node); });
            names_ = saved;
            own(clause.elseClause,
                [this](ActionClause &node) { this->action(node); });
            names_ = saved;
          }
        },
        action.clause);
  }

  void statementPart(ExecutionBlock &block) {
    const Deeper deeper{*this};
    const Names saved = names_;
    bool loops        = false;
    for (auto &binding : block.bindings) {
      if (auto *clause = std::get_if<LetClause>(&binding)) {
        let(*clause);
      } else {
        loops = true;
        forClause(std::get<ForClause>(binding));
      }
    }
    if (block.where) boolean(block.where->condition);
    action(block.action);
    // A let outside a loop binds for the statements after it too.
    if (loops) names_ = saved;
  }

  void statementPart(PathExpression &path) { this->path(path); }

  void statementPart(WeaveStatement &weave) { effects(weave.effect); }

  void statementPart(WatchStatement &watch) {
    effect("a watch");
    const Deeper deeper{*this};
    path(watch.targetPath);
    const Names saved = names_;
    if (watch.asVar) names_.erase(*watch.asVar);
    if (watch.asPattern) forget(*watch.asPattern);
    if (watch.untilCondition) boolean(*watch.untilCondition);
    own(watch.body, [this](ScriptBody &node) { script(node); });
    names_ = saved;
  }

  void statementPart(PerspectiveBlock &block) {
    own(block.body, [this](ScriptBody &node) { script(node); });
  }

  void script(ScriptBody &body) {
    for (auto &statement : body.statements)
      std::visit([this](auto &part) { statementPart(part); }, statement);
  }

  std::unordered_map<std::string, const DefDeclaration *> definitions_;
  Names names_;
  std::unordered_set<std::string> entered_;
  std::string effect_;
  std::size_t depth_{0};
  std::size_t maxDepth_;
  bool findingEffects_{false};
  bool found_{false};
  bool lazyToClosure_{false};
  bool lambdasMayReceive_{false};
  bool madeLook_{false};
};

} // namespace

bool isLazyFunction(const std::string_view name) noexcept {
  return name == "lazy" || name == "force" || name == kDelayCall ||
         name == kPassLazyCall || name == kLookCall;
}

std::optional<QueryExpression> markLazyValues(const QueryExpression &query,
                                              const std::size_t maxTerms) {
  QueryExpression marked = query;
  LazyMarker first{query, maxTerms};
  first.query(marked);
  if (!first.found()) return std::nullopt;
  if (!first.lazyToClosure()) return marked;
  marked = query;
  LazyMarker second{query, maxTerms};
  second.lambdasMayReceive();
  second.query(marked);
  return marked;
}

} // namespace xanadu::vql
