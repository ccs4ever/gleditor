#include "common/xanadu/vql/frame_eligibility.hpp"
#include "common/xanadu/vql/closed_functor_syntax.hpp"
#include "common/xanadu/vql/lazy_syntax.hpp"
#include "common/xanadu/vql/projection_syntax.hpp"
#include "common/xanadu/zigzag/budget_exhausted.hpp"

#include <algorithm>
#include <concepts>
#include <cstdint>
#include <deque>
#include <memory>
#include <optional>
#include <stdexcept>
#include <type_traits>
#include <utility>
#include <variant>

namespace xanadu::vql {
namespace {

using Scope = std::unordered_set<std::string>;

struct CallSite {
  struct FunctorArgumentSource {
    enum class Kind : std::uint8_t {
      Other,
      RuntimeValue,
      ClosedLiteral,
      CallerFormal
    };
    Kind kind{Kind::Other};
    std::optional<std::size_t> callerFormalIndex;
  };

  std::string callee;
  Scope visibleNames;
  std::vector<FunctorArgumentSource> functorArgumentSources;
  bool inParameterDefault{false};
  bool conditionalOnTypedRest{false};
  bool conditionalOnOmittedRestDefault{false};
  bool mayInjectContext{false};
  std::size_t argumentCount{0};
};

struct CaptureDependency {
  std::string caller;
  Scope visibleNames;
  std::vector<CallSite::FunctorArgumentSource> functorArgumentSources;
  bool inParameterDefault{false};
  bool conditionalOnTypedRest{false};
  bool conditionalOnOmittedRestDefault{false};
  bool mayInjectContext{false};
  std::size_t argumentCount{0};
};

using DefinitionIndex = std::unordered_map<std::string, const DefDeclaration *>;

enum class CaptureRequirement : std::uint8_t {
  Free,
  Required,
  ConditionalRequired,
  OmittedRestRequired,
};

struct PendingCapture {
  std::string definition;
  std::string name;
  CaptureRequirement requirement{CaptureRequirement::Free};
};

struct ScanFailure : std::runtime_error {
  using std::runtime_error::runtime_error;
};

FrameEligibilityError eligibilityError(const std::exception &error) {
  return {.message = error.what(),
          .budgetExhausted =
              dynamic_cast<const zigzag::BudgetExhausted *>(&error) != nullptr};
}

struct TraversalBudget {
  explicit TraversalBudget(const FrameEligibilityLimits configured)
      : limits(configured) {
    if (limits.maxNodes == 0 || limits.maxDepth == 0 || limits.maxWork == 0)
      throw zigzag::BudgetExhausted(
          "frame eligibility traversal budget is zero");
  }

  void tick(const std::size_t depth) {
    if (depth > limits.maxDepth)
      throw zigzag::BudgetExhausted(
          "frame eligibility AST depth budget exhausted");
    charge();
  }

  // Keep the original event/node budget semantics for each AST visit. The
  // explicit-amount overload charges only the newer aggregate work budget.
  void charge() {
    if (nodes >= limits.maxNodes)
      throw zigzag::BudgetExhausted(
          "frame eligibility AST node budget exhausted");
    ++nodes;
    chargeWork(1);
  }

  void charge(const std::size_t amount) { chargeWork(amount); }

  void chargeWork(const std::size_t amount) {
    if (amount > limits.maxWork - work)
      throw zigzag::BudgetExhausted(
          "frame eligibility metadata work budget exhausted");
    work += amount;
  }

  [[nodiscard]] std::size_t workUnits() const noexcept { return work; }

  FrameEligibilityLimits limits;
  std::size_t nodes{0};
  std::size_t work{0};
  std::unordered_set<const void *> activePointers;
};

using ClosedDefaultIndices = std::unordered_set<std::size_t>;
using ClosedDefaultIndex =
    std::unordered_map<std::string, ClosedDefaultIndices>;

void chargeClosedLiteralPredicateView(TraversalBudget &budget,
                                      const BooleanExpr &predicate,
                                      const std::size_t depth) {
  budget.tick(depth); // BooleanExpr
  for (const auto &term : predicate.terms) {
    budget.tick(depth + 1); // BooleanTerm
    for (std::size_t index = 0; index < term.factors.size(); ++index) {
      budget.tick(depth + 2); // BooleanFactor
      budget.tick(depth + 3); // ComparisonExpr
      budget.tick(depth + 3); // Comparison operator
      budget.tick(depth + 4); // Left ValueExpr
      budget.tick(depth + 4); // Right ValueExpr
      budget.tick(depth + 5); // Current-context PathExpression
      budget.tick(depth + 5); // ScalarLiteral
    }
  }
}

bool isClosedTraversalFunctorDefault(const ValueExpr &value,
                                     TraversalBudget &budget,
                                     const std::size_t depth) {
  budget.tick(depth);
  const auto *path = std::get_if<std::shared_ptr<PathExpression>>(&value.kind);
  if (!path || !*path) return false;

  const void *identity = path->get();
  if (!budget.activePointers.insert(identity).second)
    throw ScanFailure("frame eligibility found a cyclic AST");
  struct EraseOnExit {
    std::unordered_set<const void *> &set;
    const void *identity;
    ~EraseOnExit() { set.erase(identity); }
  } erase{budget.activePointers, identity};
  budget.tick(depth + 1);

  const auto &expression = **path;
  const auto &anchor     = expression.anchor;
  if (!expression.isFunctor || anchor.kind != AnchorKind::Context ||
      !anchor.name.empty() || anchor.cellId != 0 || anchor.derefMaster ||
      anchor.createValue || anchor.generator || anchor.storeAnchor ||
      anchor.versionPin || !anchor.microversionId.empty() ||
      !expression.anchorPredicates.empty() || expression.anchorProjection ||
      expression.steps.empty() || expression.shapeProjection ||
      expression.cloneTail)
    return false;

  for (const auto &step : expression.steps) {
    budget.tick(depth + 2);
    for (const auto &predicate : step.predicates)
      chargeClosedLiteralPredicateView(budget, predicate, depth + 3);
  }
  return closedTraversalFunctorLiteralSteps(value).has_value();
}

class DefinitionScanner {
public:
  DefinitionScanner(TraversalBudget &budget, const DefinitionIndex &definitions,
                    const ClosedDefaultIndex &closedDefaults,
                    const std::unordered_set<std::string> *imports = nullptr)
      : budget_(budget), definitions_(definitions),
        closedDefaults_(closedDefaults), imports_(imports) {}

  std::optional<std::string> scan(const DefDeclaration &definition) {
    tick(0);
    if (definition.effect == DefDeclaration::Effect::Weave)
      refuse("weave definitions are not reusable frame candidates");

    Scope scope;
    bool contextParameterSeen = false;
    for (std::size_t index = 0; index < definition.params.size(); ++index) {
      const auto &parameter = definition.params[index];
      tick(1);
      if (parameter.isVariadic && index + 1 != definition.params.size())
        refuse("only final variadics are frame eligible");
      if (parameter.defaultValue) {
        const bool prior               = scanningParameterDefault_;
        const bool priorOmittedDefault = scanningOmittedRestDefault_;
        scanningParameterDefault_      = true;
        scanningOmittedRestDefault_ =
            parameter.isVariadic && parameter.defaultValue != nullptr;
        const PathExpression *priorDefaultPath = recognizedDefaultPath_;
        const auto eligibleDefaults = closedDefaults_.find(definition.name);
        if (eligibleDefaults != closedDefaults_.end() &&
            eligibleDefaults->second.contains(index)) {
          const auto *path = std::get_if<std::shared_ptr<PathExpression>>(
              &parameter.defaultValue->kind);
          if (path && *path) recognizedDefaultPath_ = path->get();
        }
        value(*parameter.defaultValue, scope, 2);
        recognizedDefaultPath_      = priorDefaultPath;
        scanningParameterDefault_   = prior;
        scanningOmittedRestDefault_ = priorOmittedDefault;
      }
      const Scope prematchScope = scope;
      if (parameter.type) {
        const bool savedConditional  = scanningConditionalRestType_;
        const bool savedOmitted      = scanningOmittedRestDefault_;
        scanningConditionalRestType_ = parameter.isVariadic;
        scanningOmittedRestDefault_ =
            parameter.isVariadic && parameter.defaultValue != nullptr;
        auto captures                = type(*parameter.type, prematchScope, 2);
        scanningConditionalRestType_ = savedConditional;
        scanningOmittedRestDefault_  = savedOmitted;
        if (!parameter.isVariadic)
          scope.insert(captures.begin(), captures.end());
      }

      if (const auto *name = std::get_if<std::string>(&parameter.target)) {
        if (name->empty() || !scope.insert(*name).second)
          refuse("frame parameters must have unique variable names");
        else if (!parameter.type && !parameter.isVariadic &&
                 (!parameter.defaultValue ||
                  hasClosedDefault(definition.name, index)))
          functorFormalIndicesByName_.emplace(*name, index);
      } else if (std::holds_alternative<bool>(parameter.target)) {
        if (contextParameterSeen)
          refuse("multiple context parameters remain on inline graph lowering");
        contextParameterSeen = true;
      } else {
        const auto &pattern = std::get<DestructurePattern>(parameter.target);
        const bool priorConditional = scanningConditionalRestType_;
        const bool priorOmitted     = scanningOmittedRestDefault_;
        if (parameter.isVariadic) {
          scanningConditionalRestType_ = true;
          scanningOmittedRestDefault_  = parameter.defaultValue != nullptr;
        }
        auto captures = contractPattern(
            pattern, parameter.isVariadic ? prematchScope : scope, 2);
        scanningConditionalRestType_ = priorConditional;
        scanningOmittedRestDefault_  = priorOmitted;
        if (!parameter.isVariadic)
          scope.insert(captures.begin(), captures.end());
      }
    }

    Scope returnScope = scope;
    if (const auto *body =
            std::get_if<std::shared_ptr<ValueExpr>>(&definition.body)) {
      pointer(*body, 1, [&](const ValueExpr &expr, const std::size_t depth) {
        value(expr, scope, depth);
      });
    } else {
      const auto &scriptRoot =
          std::get<std::shared_ptr<ScriptBody>>(definition.body);
      pointer(scriptRoot, 1,
              [&](const ScriptBody &script, const std::size_t depth) {
                returnScope = scriptBody(script, scope, depth);
              });
    }
    if (definition.returnType)
      (void)type(*definition.returnType, returnScope, 1);
    return refusal_;
  }

  [[nodiscard]] const std::unordered_set<std::string> &
  freeCaptureNames() const noexcept {
    return freeCaptureNames_;
  }

  [[nodiscard]] const std::unordered_set<std::string> &
  requiredDefaultCaptureBindings() const noexcept {
    return requiredDefaultCaptureBindings_;
  }

  [[nodiscard]] const std::unordered_set<std::string> &
  conditionalRequiredDefaultCaptureBindings() const noexcept {
    return conditionalRequiredDefaultCaptureBindings_;
  }

  [[nodiscard]] const std::unordered_set<std::string> &
  omittedRestRequiredDefaultCaptureBindings() const noexcept {
    return omittedRestRequiredDefaultCaptureBindings_;
  }

  [[nodiscard]] const std::unordered_set<std::size_t> &
  functorFormalIndices() const noexcept {
    return functorFormalIndices_;
  }

  [[nodiscard]] const std::unordered_set<std::size_t> &
  ordinaryFunctorFormalIndices() const noexcept {
    return ordinaryFunctorFormalIndices_;
  }

  [[nodiscard]] const std::unordered_map<std::size_t, std::vector<Scope>> &
  functorApplicationScopes() const noexcept {
    return functorApplicationScopes_;
  }

  [[nodiscard]] std::vector<CallSite> takeCallSites() && {
    return std::move(callSites_);
  }

  [[nodiscard]] bool readOnlyCandidate() const noexcept {
    return readOnlyCandidate_;
  }

  [[nodiscard]] FrameClosureScope scanClosure(const PathLambda &lambda) {
    tick(0);
    pathLambda(lambda, Scope{}, 1, true);
    FrameClosureScope result;
    result.refusalReason                  = refusal_;
    result.usesSelf                       = outermostLambdaUsesSelf_;
    result.freeCaptureNames               = freeCaptureNames_;
    result.requiredDefaultCaptureBindings = requiredDefaultCaptureBindings_;
    result.conditionalRequiredDefaultCaptureBindings =
        conditionalRequiredDefaultCaptureBindings_;
    result.omittedRestRequiredDefaultCaptureBindings =
        omittedRestRequiredDefaultCaptureBindings_;
    auto callSites = std::move(callSites_);
    result.callSites.reserve(callSites.size());
    for (auto &site : callSites)
      result.callSites.push_back({.callee        = std::move(site.callee),
                                  .visibleNames  = std::move(site.visibleNames),
                                  .argumentCount = site.argumentCount,
                                  .mayInjectContext = site.mayInjectContext});
    return result;
  }

  [[nodiscard]] FrameStaticFunctorScope
  scanStaticFunctor(const std::span<const PathStep> steps) {
    tick(0);
    staticFunctorProgramMode_ = true;
    sequence(steps, 0, [&](const PathStep &step, const std::size_t depth) {
      pathStep(step, Scope{}, depth);
    });
    FrameStaticFunctorScope result;
    const auto chargeSetCopy = [this](const auto &names) {
      for (const auto &name : names) {
        budget_.chargeWork(1);
        budget_.charge(name.size());
      }
    };
    chargeSetCopy(freeCaptureNames_);
    chargeSetCopy(requiredDefaultCaptureBindings_);
    chargeSetCopy(conditionalRequiredDefaultCaptureBindings_);
    chargeSetCopy(omittedRestRequiredDefaultCaptureBindings_);
    result.freeCaptureNames               = freeCaptureNames_;
    result.requiredDefaultCaptureBindings = requiredDefaultCaptureBindings_;
    result.conditionalRequiredDefaultCaptureBindings =
        conditionalRequiredDefaultCaptureBindings_;
    result.omittedRestRequiredDefaultCaptureBindings =
        omittedRestRequiredDefaultCaptureBindings_;
    if (refusal_) {
      budget_.chargeWork(1);
      budget_.charge(refusal_->size());
    }
    result.refusalReason = refusal_;
    std::ranges::sort(aliasUses_, [](const auto &left, const auto &right) {
      if (left.name != right.name) return left.name < right.name;
      return left.role < right.role;
    });
    aliasUses_.erase(std::unique(aliasUses_.begin(), aliasUses_.end()),
                     aliasUses_.end());
    result.aliasUses = std::move(aliasUses_);
    auto callSites   = std::move(callSites_);
    result.callSites.reserve(callSites.size());
    for (auto &site : callSites)
      result.callSites.push_back({.callee        = std::move(site.callee),
                                  .visibleNames  = std::move(site.visibleNames),
                                  .argumentCount = site.argumentCount,
                                  .mayInjectContext = site.mayInjectContext});
    result.workUnits = budget_.workUnits();
    return result;
  }

  void validateQueryNodes(const QueryExpression &query) {
    Scope openScope;
    scriptBody(query.body, openScope, 0);
    std::visit(
        [&](const auto &expression) {
          using Expression = std::remove_cvref_t<decltype(expression)>;
          if constexpr (std::same_as<Expression, ExecutionBlock>)
            executionBlock(expression, openScope, 1);
          else
            pathExpression(expression, openScope, 1);
        },
        query.expr);
    sequence(query.mounts, 1,
             [&](const MountDeclaration &mount, const std::size_t depth) {
               storeAnchor(mount.storeAnchor, openScope, depth);
             });
    sequence(
        query.namespaceDeclarations, 1,
        [&](const NamespaceDeclaration &declaration, const std::size_t depth) {
          std::visit(
              [&](const auto &part) {
                using Part = std::remove_cvref_t<decltype(part)>;
                if constexpr (std::same_as<Part, MountDeclaration>)
                  storeAnchor(part.storeAnchor, openScope, depth + 1);
              },
              declaration);
        });
  }

private:
  template <class T, class Action>
  void pointer(const std::shared_ptr<T> &node, const std::size_t depth,
               Action action) {
    if (!node) throw ScanFailure("frame eligibility found a null AST node");
    const void *identity = node.get();
    if (!budget_.activePointers.insert(identity).second)
      throw ScanFailure("frame eligibility found a cyclic AST");
    struct EraseOnExit {
      std::unordered_set<const void *> &set;
      const void *identity;
      ~EraseOnExit() { set.erase(identity); }
    } erase{budget_.activePointers, identity};
    tick(depth);
    action(*node, depth + 1);
  }

  void tick(const std::size_t depth) { budget_.tick(depth); }

  void refuse(std::string message) {
    readOnlyCandidate_ = false;
    if (!refusal_) refusal_ = std::move(message);
  }

  void variable(const std::string &name, const Scope &scope,
                const bool requiredDefaultBinding = false,
                const StaticFunctorAliasUse::Role role =
                    StaticFunctorAliasUse::Role::Value) {
    tick(0);
    if (name.empty()) {
      if (staticFunctorProgramMode_)
        throw ScanFailure("static functor has an empty lexical alias");
      refuse("frame eligibility found an empty lexical variable");
      return;
    }
    // `$self` in a value lambda's body is the closure being applied, unless a
    // binding made inside that lambda shadows it; it is no free alias of the
    // lambda or of the ones around it (they must not capture a name that is
    // each inner closure's own).
    if (name == "self" && !lambdaSelfUses_.empty() && !scope.contains(name)) {
      lambdaSelfUses_.back() = true;
      return;
    }
    if (scope.contains(name) && !shadowedFunctorFormalNames_.contains(name)) {
      if (const auto formal = functorFormalIndicesByName_.find(name);
          formal != functorFormalIndicesByName_.end())
        ordinaryFunctorFormalIndices_.insert(formal->second);
    }
    if (!scope.contains(name)) {
      budget_.chargeWork(1);
      budget_.charge(name.size());
      freeCaptureNames_.insert(name);
      if (staticFunctorProgramMode_) {
        budget_.chargeWork(1);
        budget_.charge(name.size());
        aliasUses_.push_back({.name = name, .role = role});
      }
      if (requiredDefaultBinding) {
        if (scanningConditionalRestType_ && !scanningOmittedRestDefault_) {
          budget_.chargeWork(1);
          budget_.charge(name.size());
          conditionalRequiredDefaultCaptureBindings_.insert(name);
        } else if (scanningOmittedRestDefault_ &&
                   !scanningConditionalRestType_) {
          budget_.chargeWork(1);
          budget_.charge(name.size());
          omittedRestRequiredDefaultCaptureBindings_.insert(name);
        } else {
          budget_.chargeWork(1);
          budget_.charge(name.size());
          requiredDefaultCaptureBindings_.insert(name);
        }
      }
    }
  }

  bool hasClosedDefault(const std::string &definition,
                        const std::size_t index) const {
    const auto found = closedDefaults_.find(definition);
    return found != closedDefaults_.end() && found->second.contains(index);
  }

  CallSite::FunctorArgumentSource
  functorArgumentSource(const ValueExpr &argument, const Scope &scope,
                        const std::size_t depth) {
    if (const auto *name = std::get_if<std::string>(&argument.kind)) {
      if (scope.contains(*name) &&
          !shadowedFunctorFormalNames_.contains(*name)) {
        if (const auto found = functorFormalIndicesByName_.find(*name);
            found != functorFormalIndicesByName_.end())
          return {.kind = CallSite::FunctorArgumentSource::Kind::CallerFormal,
                  .callerFormalIndex = found->second};
        return {.kind = CallSite::FunctorArgumentSource::Kind::RuntimeValue};
      }
      if (inValueLambdaBody_)
        return {.kind = CallSite::FunctorArgumentSource::Kind::RuntimeValue};
      return {};
    }
    if (isClosedTraversalFunctorDefault(argument, budget_, depth))
      return {.kind = CallSite::FunctorArgumentSource::Kind::ClosedLiteral};
    return {};
  }

  void shadowFunctorFormal(const std::string &name,
                           std::vector<std::string> &addedNames) {
    if (!functorFormalIndicesByName_.contains(name)) return;
    budget_.chargeWork(1);
    if (shadowedFunctorFormalNames_.insert(name).second)
      addedNames.push_back(name);
  }

  bool parameterAcceptsStaticFunctor(const LambdaParam &parameter) const {
    return !parameter.type && !parameter.isLazy && !parameter.isVariadic &&
           std::holds_alternative<std::string>(parameter.target);
  }

  template <class T, class Action>
  void sequence(const T &items, const std::size_t depth, Action action) {
    for (const auto &item : items) {
      tick(depth);
      action(item, depth + 1);
    }
  }

  void value(const ValueExpr &expr, const Scope &scope,
             const std::size_t depth) {
    tick(depth);
    std::visit(
        [&](const auto &part) {
          using Part = std::remove_cvref_t<decltype(part)>;
          if constexpr (std::same_as<Part, ScalarLiteral>) {
            return;
          } else if constexpr (std::same_as<Part, std::string>) {
            variable(part, scope);
          } else if constexpr (std::same_as<Part,
                                            std::shared_ptr<PathExpression>>) {
            pointer(
                part, depth + 1,
                [&](const PathExpression &path, const std::size_t childDepth) {
                  pathExpression(path, scope, childDepth);
                });
          } else if constexpr (std::same_as<
                                   Part, std::shared_ptr<FunctionInvocation>>) {
            pointer(part, depth + 1,
                    [&](const FunctionInvocation &call,
                        const std::size_t childDepth) {
                      invocation(call, scope, childDepth);
                    });
          } else if constexpr (std::same_as<
                                   Part,
                                   std::shared_ptr<RuntimeClosureInvocation>>) {
            readOnlyCandidate_ = false;
            pointer(part, depth + 1,
                    [&](const RuntimeClosureInvocation &call,
                        const std::size_t childDepth) {
                      runtimeClosureInvocation(call, scope, childDepth);
                    });
          } else if constexpr (std::same_as<Part,
                                            std::shared_ptr<ShapeLiteral>>) {
            pointer(
                part, depth + 1,
                [&](const ShapeLiteral &shape, const std::size_t childDepth) {
                  shapeLiteral(shape, scope, childDepth);
                });
            refuse("first-class shape values are not frame eligible");
          } else if constexpr (std::same_as<Part,
                                            std::shared_ptr<VersionExpr>>) {
            pointer(
                part, depth + 1,
                [&](const VersionExpr &version, const std::size_t childDepth) {
                  versionExpr(version, scope, childDepth);
                });
          } else if constexpr (std::same_as<Part,
                                            std::shared_ptr<PathLambda>>) {
            readOnlyCandidate_ = false;
            pointer(
                part, depth + 1,
                [&](const PathLambda &lambda, const std::size_t childDepth) {
                  pathLambda(lambda, scope, childDepth, true);
                });
          } else if constexpr (std::same_as<Part,
                                            std::shared_ptr<BooleanExpr>>) {
            pointer(
                part, depth + 1,
                [&](const BooleanExpr &boolean, const std::size_t childDepth) {
                  booleanExpr(boolean, scope, childDepth);
                });
          } else if constexpr (std::same_as<Part,
                                            std::shared_ptr<BinaryValueExpr>>) {
            pointer(part, depth + 1,
                    [&](const BinaryValueExpr &binary,
                        const std::size_t childDepth) {
                      pointer(binary.left, childDepth + 1,
                              [&](const ValueExpr &left,
                                  const std::size_t nestedDepth) {
                                value(left, scope, nestedDepth);
                              });
                      pointer(binary.right, childDepth + 1,
                              [&](const ValueExpr &right,
                                  const std::size_t nestedDepth) {
                                value(right, scope, nestedDepth);
                              });
                    });
          }
        },
        expr.kind);
  }

  void ordinaryArgumentValue(const ValueExpr &argument, const Scope &scope,
                             const std::size_t depth,
                             const bool allowLeadingSlashPath) {
    if (allowLeadingSlashPath) {
      if (const auto *path =
              std::get_if<std::shared_ptr<PathExpression>>(&argument.kind);
          path && *path && (*path)->isFunctor) {
        pointer(*path, depth,
                [&](const PathExpression &expression,
                    const std::size_t childDepth) {
                  pathExpression(expression, scope, childDepth, true);
                });
        return;
      }
    }
    value(argument, scope, depth);
  }

  void invocation(const FunctionInvocation &call, const Scope &scope,
                  const std::size_t depth,
                  const bool mayInjectContext = false) {
    tick(depth);
    budget_.chargeWork(1);
    budget_.charge(call.name.size());
    Scope visibleNames;
    for (const auto &name : scope) {
      budget_.chargeWork(1);
      budget_.charge(name.size());
      visibleNames.insert(name);
    }
    CallSite callSite{.callee                 = call.name,
                      .visibleNames           = std::move(visibleNames),
                      .inParameterDefault     = scanningParameterDefault_,
                      .conditionalOnTypedRest = scanningConditionalRestType_,
                      .conditionalOnOmittedRestDefault =
                          scanningOmittedRestDefault_,
                      .mayInjectContext = mayInjectContext,
                      .argumentCount    = call.args.size()};
    if (call.isSliceRead) refuse("slice reads are not reusable frame calls");
    if (std::ranges::any_of(call.argNames, [](const std::string &name) {
          return !name.empty();
        }))
      refuse("named function arguments are not reusable frame calls");
    const auto target = definitions_.find(call.name);
    if (target == definitions_.end() && isLazyFunction(call.name)) {
      if (call.args.empty()) return;
      value(call.args.front(), scope, depth + 1);
      // A look's second argument stands for its declared type: a lambda whose
      // one parameter has it (lazy_syntax.cpp). The check runs here.
      if (call.args.size() > 1)
        if (const auto *typed =
                std::get_if<std::shared_ptr<PathLambda>>(&call.args[1].kind);
            typed && *typed && !(*typed)->params.empty() &&
            (*typed)->params.front().type)
          type(*(*typed)->params.front().type, scope, depth + 1);
      return;
    }
    if (target == definitions_.end() && call.name != "string" &&
        call.name != "now")
      readOnlyCandidate_ = false;
    for (std::size_t index = 0; index < call.args.size(); ++index) {
      tick(depth + 1);
      const auto &argument = call.args[index];
      const auto source    = functorArgumentSource(argument, scope, depth + 2);
      callSite.functorArgumentSources.push_back(source);
      bool literalPosition      = false;
      bool ordinaryPathPosition = false;
      if (target != definitions_.end()) {
        const auto &params = target->second->params;
        const bool injectContext =
            mayInjectContext && params.size() > call.args.size();
        const auto classify = [&](const std::size_t formalIndex) {
          std::optional<std::size_t> resolvedIndex;
          if (formalIndex < params.size()) {
            resolvedIndex = formalIndex;
          } else if (!params.empty() && params.back().isVariadic) {
            resolvedIndex = params.size() - 1;
          }
          if (!resolvedIndex) return;
          const auto &parameter = params[*resolvedIndex];
          if (parameterAcceptsStaticFunctor(parameter) &&
              (!parameter.defaultValue ||
               hasClosedDefault(call.name, *resolvedIndex))) {
            literalPosition = true;
            if (source.kind ==
                    CallSite::FunctorArgumentSource::Kind::CallerFormal &&
                source.callerFormalIndex) {
              Scope visibleAtUse;
              for (const auto &name : scope) {
                budget_.chargeWork(1);
                budget_.chargeWork(name.size());
                visibleAtUse.insert(name);
              }
              functorApplicationScopes_[*source.callerFormalIndex].push_back(
                  std::move(visibleAtUse));
            }
          } else {
            ordinaryPathPosition = true;
          }
        };
        classify(index + static_cast<std::size_t>(injectContext));
        if (injectContext) classify(index);
        if (source.kind != CallSite::FunctorArgumentSource::Kind::Other &&
            injectContext && literalPosition && ordinaryPathPosition)
          refuse("context-injected functor argument maps to different formals");
      }
      if (source.kind == CallSite::FunctorArgumentSource::Kind::ClosedLiteral &&
          literalPosition)
        continue;
      if (source.kind == CallSite::FunctorArgumentSource::Kind::CallerFormal &&
          literalPosition && !ordinaryPathPosition) {
        // A bound static argument is forwarding, not an ordinary value read.
        // Keep the ValueExpr and variable visits in the shared syntax budget.
        tick(depth + 2);
        tick(0);
        continue;
      }
      // Another module's routine reads a shape as the cells it is, which one
      // body can hold for every call of it.
      if (const auto *shape =
              std::get_if<std::shared_ptr<ShapeLiteral>>(&argument.kind);
          shape && *shape && imports_ && imports_->contains(call.name) &&
          !staticFunctorProgramMode_ && isBodyShape(**shape)) {
        pointer(*shape, depth + 2,
                [&](const ShapeLiteral &rules, const std::size_t childDepth) {
                  bodyShape(rules, scope, childDepth);
                });
        continue;
      }
      ordinaryArgumentValue(argument, scope, depth + 2,
                            ordinaryPathPosition && !literalPosition);
    }
    callSites_.push_back(std::move(callSite));
  }

  void runtimeClosureInvocation(const RuntimeClosureInvocation &call,
                                const Scope &scope, const std::size_t depth) {
    tick(depth);
    readOnlyCandidate_ = false;
    if (staticFunctorProgramMode_)
      refuse("runtime closure calls are not static functor programs");
    const bool malformedNames = call.argNames.size() != call.args.size();
    value(call.callee, scope, depth + 1);
    for (std::size_t index = 0; index < call.args.size(); ++index) {
      tick(depth + 1);
      budget_.chargeWork(1);
      if (index < call.argNames.size())
        budget_.charge(call.argNames[index].size());
      value(call.args[index], scope, depth + 2);
    }
    for (std::size_t index = call.args.size(); index < call.argNames.size();
         ++index) {
      budget_.chargeWork(1);
      budget_.charge(call.argNames[index].size());
    }
    if (malformedNames)
      throw ScanFailure(
          "runtime closure invocation argument-name count is inconsistent");
  }

  void versionExpr(const VersionExpr &expr, const Scope &scope,
                   const std::size_t depth) {
    tick(depth);
    if (expr.op == VersionExpr::Op::Variable) variable(expr.versionStr, scope);
    if (expr.left)
      pointer(expr.left, depth + 1,
              [&](const VersionExpr &left, const std::size_t childDepth) {
                versionExpr(left, scope, childDepth);
              });
    if (expr.right)
      pointer(expr.right, depth + 1,
              [&](const VersionExpr &right, const std::size_t childDepth) {
                versionExpr(right, scope, childDepth);
              });
  }

  void versionPin(const VersionPin &pin, const Scope &scope,
                  const std::size_t depth) {
    sequence(pin.versions, depth,
             [&](const VersionExpr &version, const std::size_t childDepth) {
               versionExpr(version, scope, childDepth);
             });
    refuse("historical version pins are not frame eligible");
  }

  void createValue(const CreateValue &create, const Scope &scope,
                   const std::size_t depth) {
    tick(depth);
    if (create.kind == CreateValue::Kind::Expression) {
      if (!create.expr) throw ScanFailure("create expression is missing");
      pointer(create.expr, depth + 1,
              [&](const ValueExpr &expr, const std::size_t childDepth) {
                value(expr, scope, childDepth);
              });
    }
    // A lambda is a closure value, applied where it is held; a write in it
    // lands in the applier's arena (design/projects/vortex-export-relocation.md
    // section 27). A def frame is a reusable program shape and still refuses.
    if (!inValueLambdaBody_)
      refuse("creation expressions are not reusable frame bodies");
  }

  void storeAnchor(const StoreAnchor &anchor, const Scope &scope,
                   const std::size_t depth) {
    sequence(anchor.args, depth,
             [&](const ValueExpr &arg, const std::size_t childDepth) {
               value(arg, scope, childDepth);
             });
    if (!anchor.sliceName.empty())
      refuse("store slice anchors are not reusable frame bodies");
  }

  /// Whether the cells of @p shape are the same for every run of a body but for
  /// what answers its computed rules, which a run makes for itself.
  static bool isBodyShape(const ShapeLiteral &shape,
                          const bool nested = false) {
    const auto plain = [](const std::shared_ptr<ValueExpr> &value) {
      return value && std::holds_alternative<ScalarLiteral>(value->kind);
    };
    return std::ranges::all_of(shape.rules, [&](const ShapeRule &entry) {
      if (std::holds_alternative<ShapeWildcard>(entry.rule) ||
          std::holds_alternative<DimensionPivotRule>(entry.rule))
        return true;
      if (const auto *fallback = std::get_if<DimensionDefaultRule>(&entry.rule))
        return plain(fallback->expr);
      if (std::holds_alternative<VirtualDimensionDefRule>(entry.rule))
        return !nested;
      const auto *rule = std::get_if<DimensionShapeRule>(&entry.rule);
      if (!rule) return false;
      if (!rule->targetValue || plain(rule->targetValue)) return true;
      const auto *inner =
          std::get_if<std::shared_ptr<ShapeLiteral>>(&rule->targetValue->kind);
      return inner && *inner && isBodyShape(**inner, true);
    });
  }

  /// The parts of a shape isBodyShape() holds for that a run evaluates.
  void bodyShape(const ShapeLiteral &shape, const Scope &scope,
                 const std::size_t depth) {
    readOnlyCandidate_ = false;
    sequence(shape.rules, depth + 1,
             [&](const ShapeRule &rule, const std::size_t childDepth) {
               const auto *computed =
                   std::get_if<VirtualDimensionDefRule>(&rule.rule);
               if (!computed || !computed->expr ||
                   std::holds_alternative<ScalarLiteral>(computed->expr->kind))
                 return;
               if (std::holds_alternative<std::shared_ptr<PathLambda>>(
                       computed->expr->kind)) {
                 value(*computed->expr, scope, childDepth);
                 return;
               }
               // The expression is the body of a function of the cell.
               pathLambda(PathLambda{.params = {LambdaParam{.target = true}},
                                     .body   = computed->expr},
                          scope, childDepth, true);
             });
  }

  void projectionShape(const ShapeLiteral &shape, const Scope &scope,
                       const std::size_t depth) {
    // A projection writes: it links its rules' targets into the projected
    // cell, so a definition that applies one is not read-only.
    readOnlyCandidate_ = false;
    if (!staticFunctorProgramMode_ && isBodyShape(shape) &&
        std::ranges::any_of(shape.rules, [](const ShapeRule &entry) {
          return std::holds_alternative<DimensionPivotRule>(entry.rule) ||
                 std::holds_alternative<VirtualDimensionDefRule>(entry.rule);
        })) {
      // A view: what answers its computed rules is made at each run.
      bodyShape(shape, scope, depth);
      return;
    }
    shapeLiteral(shape, scope, depth, true);
    if (!isStaticShapeProjectionSyntax(shape))
      refuse("shape projection is outside the native frame subset");
    for (const ShapeRule &entry : shape.rules) {
      const auto *rule = std::get_if<DimensionShapeRule>(&entry.rule);
      if (rule && rule->targetValue && rule->dimName == "d.clone" &&
          !std::holds_alternative<ScalarLiteral>(rule->targetValue->kind))
        refuse("nonliteral clone-dimension projection is not frame eligible");
    }
  }

  void pathExpression(const PathExpression &path, const Scope &scope,
                      const std::size_t depth,
                      const bool allowLeadingSlashPath = false) {
    tick(depth);
    if (path.isFunctor) readOnlyCandidate_ = false;
    if (path.isFunctor && !allowLeadingSlashPath &&
        &path != recognizedDefaultPath_)
      refuse("partial path functors are not reusable frame bodies");
    if (path.anchor.kind == AnchorKind::Variable)
      variable(path.anchor.name, scope);
    if (path.anchor.kind == AnchorKind::NamedStore ||
        path.anchor.kind == AnchorKind::Cursor ||
        path.anchor.kind == AnchorKind::NamedCursor ||
        path.anchor.kind == AnchorKind::AllCursors ||
        path.anchor.kind == AnchorKind::AllNamedCursors ||
        path.anchor.kind == AnchorKind::StoreGenerator ||
        path.anchor.kind == AnchorKind::StoreAnchor ||
        path.anchor.kind == AnchorKind::Microversion)
      refuse("dynamic or historical anchors are not frame eligible");
    if (path.anchor.kind == AnchorKind::Create)
      refuse("creation anchors are not reusable frame bodies");
    if (path.anchor.createValue)
      createValue(*path.anchor.createValue, scope, depth + 1);
    if (path.anchor.generator) {
      sequence(path.anchor.generator->args, depth + 1,
               [&](const ValueExpr &arg, const std::size_t childDepth) {
                 value(arg, scope, childDepth);
               });
      refuse("store generators are not reusable frame bodies");
    }
    if (path.anchor.storeAnchor) {
      storeAnchor(*path.anchor.storeAnchor, scope, depth + 1);
      refuse("store anchors are not reusable frame bodies");
    }
    if (path.anchor.versionPin)
      versionPin(*path.anchor.versionPin, scope, depth + 1);
    sequence(path.anchorPredicates, depth + 1,
             [&](const BooleanExpr &predicate, const std::size_t childDepth) {
               booleanExpr(predicate, scope, childDepth);
             });
    if (path.anchorProjection)
      projectionShape(*path.anchorProjection, scope, depth + 1);
    sequence(path.steps, depth + 1,
             [&](const PathStep &step, const std::size_t childDepth) {
               pathStep(step, scope, childDepth);
             });
    if (path.shapeProjection)
      projectionShape(*path.shapeProjection, scope, depth + 1);
    if (path.cloneTail) {
      refuse("clone tails are not reusable frame bodies");
      sequence(path.cloneTail->operands, depth + 1,
               [&](const CloneOperand &operand, const std::size_t childDepth) {
                 if (operand.path)
                   pointer(operand.path, childDepth,
                           [&](const PathExpression &nested,
                               const std::size_t nestedDepth) {
                             pathExpression(nested, scope, nestedDepth);
                           });
                 if (operand.bareCreate)
                   createValue(*operand.bareCreate, scope, childDepth);
               });
    }
  }

  void signedStep(const SignedDimensionStep &step, const Scope &scope,
                  const std::size_t depth) {
    if (step.dimName.starts_with('$')) {
      readOnlyCandidate_ = false;
      const auto name    = step.dimName.substr(1);
      if (const auto found = functorFormalIndicesByName_.find(name);
          found != functorFormalIndicesByName_.end() && scope.contains(name) &&
          !shadowedFunctorFormalNames_.contains(name)) {
        if (inValueLambdaBody_) {
          variable(name, scope);
          return;
        }
        functorFormalIndices_.insert(found->second);
        Scope visibleNames;
        for (const auto &name : scope) {
          budget_.chargeWork(1);
          budget_.charge(name.size());
          visibleNames.insert(name);
        }
        functorApplicationScopes_[found->second].push_back(
            std::move(visibleNames));
        return;
      }
      variable(name, scope, false, StaticFunctorAliasUse::Role::Functor);
      if (!inValueLambdaBody_ && !scope.contains(name))
        if (!staticFunctorProgramMode_)
          refuse("path-functor applications require an untyped named formal");
    }
    sequence(step.creates, depth,
             [&](const CreateValue &create, const std::size_t childDepth) {
               createValue(create, scope, childDepth);
             });
  }

  void pathStep(const PathStep &step, const Scope &scope,
                const std::size_t depth) {
    tick(depth);
    const bool replacedSelector =
        staticFunctorProgramMode_ && step.capturedFunctor;
    if (replacedSelector) {
      const auto *dimension = std::get_if<SignedDimensionStep>(&step.selector);
      const bool canonical = dimension && dimension->dimName.starts_with('$') &&
                             dimension->direction == zigzag::DimVector::POS &&
                             !dimension->isBidir &&
                             dimension->placement == Placement::Default &&
                             dimension->creates.empty();
      if (!canonical) {
        refuse("captured static functor has a noncanonical selector");
        std::visit(
            [&](const auto &selector) {
              using Selector = std::remove_cvref_t<decltype(selector)>;
              if constexpr (std::same_as<Selector, SignedDimensionStep>) {
                signedStep(selector, scope, depth + 1);
              } else if constexpr (std::same_as<
                                       Selector,
                                       std::shared_ptr<MacroDimensionGroup>>) {
                pointer(selector, depth + 1,
                        [&](const MacroDimensionGroup &macro,
                            const std::size_t childDepth) {
                          sequence(macro.steps, childDepth,
                                   [&](const PathStep &nested,
                                       const std::size_t nestedDepth) {
                                     pathStep(nested, scope, nestedDepth);
                                   });
                        });
              } else if constexpr (std::same_as<Selector, FunctionInvocation>) {
                invocation(selector, scope, depth + 1, true);
              } else if constexpr (std::same_as<
                                       Selector,
                                       std::shared_ptr<
                                           RuntimeClosureInvocation>>) {
                readOnlyCandidate_ = false;
                pointer(selector, depth + 1,
                        [&](const RuntimeClosureInvocation &call,
                            const std::size_t childDepth) {
                          runtimeClosureInvocation(call, scope, childDepth);
                        });
              } else if constexpr (std::same_as<Selector, SliceSelectorStep> ||
                                   std::same_as<Selector, DocSelectorStep>) {
                if (selector.predicateFilter)
                  pointer(selector.predicateFilter, depth + 1,
                          [&](const BooleanExpr &predicate,
                              const std::size_t childDepth) {
                            booleanExpr(predicate, scope, childDepth);
                          });
              } else if constexpr (std::same_as<Selector, PathMorphism>) {
                sequence(
                    selector.targets, depth + 1,
                    [&](const ValueExpr &target, const std::size_t childDepth) {
                      value(target, scope, childDepth);
                    });
              } else if constexpr (std::same_as<Selector,
                                                VirtualDimensionStep>) {
                signedStep(selector.dimStep, scope, depth + 1);
                value(selector.expr, scope, depth + 1);
              } else if constexpr (std::same_as<Selector, PerspectiveStep>) {
                if (selector.targetStep)
                  pointer(selector.targetStep, depth + 1,
                          [&](const PathStep &nested,
                              const std::size_t childDepth) {
                            pathStep(nested, scope, childDepth);
                          });
              } else if constexpr (std::same_as<Selector,
                                                std::shared_ptr<PathLambda>>) {
                readOnlyCandidate_ = false;
                pointer(selector, depth + 1,
                        [&](const PathLambda &lambda,
                            const std::size_t childDepth) {
                          pathLambda(lambda, scope, childDepth);
                        });
              }
            },
            step.selector);
      }
      pointer(step.capturedFunctor, depth + 1,
              [&](const std::vector<PathStep> &captured,
                  const std::size_t childDepth) {
                sequence(
                    captured, childDepth,
                    [&](const PathStep &nested, const std::size_t nestedDepth) {
                      pathStep(nested, scope, nestedDepth);
                    });
              });
    } else {
      std::visit(
          [&](const auto &selector) {
            using Selector = std::remove_cvref_t<decltype(selector)>;
            if constexpr (std::same_as<Selector, SignedDimensionStep>) {
              signedStep(selector, scope, depth + 1);
            } else if constexpr (std::same_as<
                                     Selector,
                                     std::shared_ptr<MacroDimensionGroup>>) {
              pointer(selector, depth + 1,
                      [&](const MacroDimensionGroup &macro,
                          const std::size_t childDepth) {
                        sequence(macro.steps, childDepth,
                                 [&](const PathStep &nested,
                                     const std::size_t nestedDepth) {
                                   pathStep(nested, scope, nestedDepth);
                                 });
                      });
            } else if constexpr (std::same_as<Selector, FunctionInvocation>) {
              invocation(selector, scope, depth + 1, true);
            } else if constexpr (std::same_as<Selector,
                                              std::shared_ptr<
                                                  RuntimeClosureInvocation>>) {
              readOnlyCandidate_ = false;
              pointer(selector, depth + 1,
                      [&](const RuntimeClosureInvocation &call,
                          const std::size_t childDepth) {
                        runtimeClosureInvocation(call, scope, childDepth);
                      });
            } else if constexpr (std::same_as<Selector, GenesisSelector> ||
                                 std::same_as<Selector, DimensionPivotStep> ||
                                 std::same_as<Selector, RootSelectorStep>) {
              return;
            } else if constexpr (std::same_as<Selector, SliceSelectorStep> ||
                                 std::same_as<Selector, DocSelectorStep>) {
              if (selector.predicateFilter)
                pointer(selector.predicateFilter, depth + 1,
                        [&](const BooleanExpr &predicate,
                            const std::size_t childDepth) {
                          booleanExpr(predicate, scope, childDepth);
                        });
              refuse("document and slice selectors are not frame eligible");
            } else if constexpr (std::same_as<Selector, PathMorphism>) {
              sequence(
                  selector.targets, depth + 1,
                  [&](const ValueExpr &target, const std::size_t childDepth) {
                    value(target, scope, childDepth);
                  });
              refuse("path morphisms are not frame eligible");
            } else if constexpr (std::same_as<Selector, VirtualDimensionStep>) {
              signedStep(selector.dimStep, scope, depth + 1);
              value(selector.expr, scope, depth + 1);
              refuse("virtual dimensions are not frame eligible");
            } else if constexpr (std::same_as<Selector, PerspectiveStep>) {
              if (selector.targetStep)
                pointer(
                    selector.targetStep, depth + 1,
                    [&](const PathStep &nested, const std::size_t childDepth) {
                      pathStep(nested, scope, childDepth);
                    });
              refuse("perspective selectors are not frame eligible");
            } else if constexpr (std::same_as<Selector,
                                              std::shared_ptr<PathLambda>>) {
              readOnlyCandidate_ = false;
              pointer(
                  selector, depth + 1,
                  [&](const PathLambda &lambda, const std::size_t childDepth) {
                    pathLambda(lambda, scope, childDepth);
                  });
            }
          },
          step.selector);
    }

    sequence(step.predicates, depth + 1,
             [&](const BooleanExpr &predicate, const std::size_t childDepth) {
               booleanExpr(predicate, scope, childDepth);
             });
    sequence(step.shapePredicates, depth + 1,
             [&](const ShapeLiteral &shape, const std::size_t childDepth) {
               shapeLiteral(shape, scope, childDepth);
             });
    if (step.versionPin) versionPin(*step.versionPin, scope, depth + 1);
    if (!staticFunctorProgramMode_ && (step.yieldMode == YieldMode::Both ||
                                       step.yieldMode == YieldMode::Last))
      refuse("non-default path yield modes are not frame eligible");
    if (step.capturedFunctor && !staticFunctorProgramMode_) {
      readOnlyCandidate_ = false;
      refuse("captured path functors are not frame eligible");
      const auto &captured = step.capturedFunctor;
      const void *identity = captured.get();
      if (!budget_.activePointers.insert(identity).second)
        throw ScanFailure("frame eligibility found a cyclic AST");
      struct EraseOnExit {
        std::unordered_set<const void *> &set;
        const void *identity;
        ~EraseOnExit() { set.erase(identity); }
      } erase{budget_.activePointers, identity};
      sequence(*captured, depth + 1,
               [&](const PathStep &nested, const std::size_t childDepth) {
                 pathStep(nested, scope, childDepth);
               });
    }
    if (step.projectionAfter)
      projectionShape(*step.projectionAfter, scope, depth + 1);
  }

  void booleanExpr(const BooleanExpr &expr, const Scope &scope,
                   const std::size_t depth) {
    tick(depth);
    if (staticFunctorProgramMode_ && expr.terms.empty())
      throw ScanFailure("static functor has an empty Boolean expression");
    sequence(expr.terms, depth + 1,
             [&](const BooleanTerm &term, const std::size_t termDepth) {
               if (staticFunctorProgramMode_ && term.factors.empty())
                 throw ScanFailure("static functor has an empty Boolean term");
               sequence(term.factors, termDepth,
                        [&](const BooleanFactor &factor,
                            const std::size_t factorDepth) {
                          booleanFactor(factor, scope, factorDepth);
                        });
             });
  }

  void booleanFactor(const BooleanFactor &factor, const Scope &scope,
                     const std::size_t depth) {
    tick(depth);
    std::visit(
        [&](const auto &test) {
          using Test = std::remove_cvref_t<decltype(test)>;
          if constexpr (std::same_as<Test, ComparisonExpr>) {
            if (staticFunctorProgramMode_ && (!test.left || !test.right))
              throw ScanFailure("static functor has a null comparison operand");
            if (test.left)
              pointer(test.left, depth + 1,
                      [&](const ValueExpr &valueExpr,
                          const std::size_t childDepth) {
                        value(valueExpr, scope, childDepth);
                      });
            if (test.right)
              pointer(test.right, depth + 1,
                      [&](const ValueExpr &valueExpr,
                          const std::size_t childDepth) {
                        value(valueExpr, scope, childDepth);
                      });
          } else {
            predicate(test, scope, depth + 1);
          }
        },
        factor.test);
  }

  void predicate(const PredicateTest &test, const Scope &scope,
                 const std::size_t depth) {
    std::visit(
        [&](const auto &part) {
          using Part = std::remove_cvref_t<decltype(part)>;
          if constexpr (std::same_as<Part, bool>) {
            return;
          } else if constexpr (std::same_as<Part,
                                            std::shared_ptr<PathExpression>>) {
            pointer(
                part, depth,
                [&](const PathExpression &path, const std::size_t childDepth) {
                  pathExpression(path, scope, childDepth);
                });
          } else if constexpr (std::same_as<Part, std::shared_ptr<ValueExpr>>) {
            pointer(part, depth,
                    [&](const ValueExpr &expr, const std::size_t childDepth) {
                      value(expr, scope, childDepth);
                    });
          } else if constexpr (std::same_as<
                                   Part, std::shared_ptr<FunctionInvocation>>) {
            pointer(part, depth,
                    [&](const FunctionInvocation &call,
                        const std::size_t childDepth) {
                      invocation(call, scope, childDepth);
                    });
          } else if constexpr (std::same_as<Part,
                                            std::shared_ptr<ShapeLiteral>>) {
            pointer(
                part, depth,
                [&](const ShapeLiteral &shape, const std::size_t childDepth) {
                  shapeLiteral(shape, scope, childDepth);
                });
          }
        },
        test.kind);
  }

  void shapeLiteral(const ShapeLiteral &shape, const Scope &scope,
                    const std::size_t depth,
                    const bool projectionCandidate = false) {
    tick(depth);
    sequence(
        shape.rules, depth + 1,
        [&](const ShapeRule &rule, const std::size_t childDepth) {
          std::visit(
              [&](const auto &part) {
                using Part = std::remove_cvref_t<decltype(part)>;
                if constexpr (std::same_as<Part, ShapeWildcard>) {
                  return;
                } else if constexpr (std::same_as<Part, std::string>) {
                  variable(part, scope);
                  // A frame holds only the handle cell, and the shape behind
                  // it is resolved while compiling (Q-SHAPEPRED).
                  if (!projectionCandidate && !staticFunctorProgramMode_)
                    refuse("shape rules are not frame eligible");
                } else if constexpr (std::same_as<
                                         Part,
                                         std::shared_ptr<FunctionInvocation>>) {
                  pointer(part, childDepth,
                          [&](const FunctionInvocation &call,
                              const std::size_t nestedDepth) {
                            invocation(call, scope, nestedDepth);
                          });
                  if (!projectionCandidate && !staticFunctorProgramMode_)
                    refuse("shape rules are not frame eligible");
                } else if constexpr (std::same_as<Part, DimensionShapeRule>) {
                  bool literalStaticTarget = !part.targetValue;
                  if (part.targetValue)
                    pointer(
                        part.targetValue, childDepth,
                        [&](const ValueExpr &expr,
                            const std::size_t nestedDepth) {
                          if (std::holds_alternative<ScalarLiteral>(
                                  expr.kind)) {
                            literalStaticTarget = true;
                            return;
                          }
                          if (const auto *nested =
                                  std::get_if<std::shared_ptr<ShapeLiteral>>(
                                      &expr.kind);
                              nested && *nested) {
                            literalStaticTarget = true;
                            pointer(*nested, nestedDepth + 1,
                                    [&](const ShapeLiteral &shape,
                                        const std::size_t shapeDepth) {
                                      shapeLiteral(shape, scope, shapeDepth);
                                    });
                            return;
                          }
                          value(expr, scope, nestedDepth);
                        });
                  if (!projectionCandidate && !staticFunctorProgramMode_)
                    refuse("shape rules are not frame eligible");
                  if (staticFunctorProgramMode_ && !literalStaticTarget)
                    refuse("computed shape targets are not static functors");
                } else if constexpr (std::same_as<Part,
                                                  VirtualDimensionDefRule>) {
                  if (part.expr)
                    pointer(part.expr, childDepth,
                            [&](const ValueExpr &expr,
                                const std::size_t nestedDepth) {
                              value(expr, scope, nestedDepth);
                            });
                  refuse("shape rules are not frame eligible");
                } else if constexpr (std::same_as<Part, DimensionDefaultRule>) {
                  // Captured where the shape is made, which a frame body that
                  // runs many times cannot do for an expression.
                  if (part.expr)
                    pointer(part.expr, childDepth,
                            [&](const ValueExpr &expr,
                                const std::size_t nestedDepth) {
                              value(expr, scope, nestedDepth);
                            });
                  refuse("shape rules are not frame eligible");
                } else if constexpr (std::same_as<Part, DimensionPivotRule>) {
                  refuse("shape rules are not frame eligible");
                } else if constexpr (std::same_as<
                                         Part, std::shared_ptr<ShapeLiteral>>) {
                  pointer(part, childDepth,
                          [&](const ShapeLiteral &nested,
                              const std::size_t nestedDepth) {
                            shapeLiteral(nested, scope, nestedDepth);
                          });
                }
              },
              rule.rule);
        });
  }

  void destructure(const DestructurePattern &pattern, Scope &scope,
                   const std::size_t depth) {
    sequence(
        pattern.fields, depth,
        [&](const DestructureField &field, const std::size_t childDepth) {
          if (field.defaultValue)
            pointer(field.defaultValue, childDepth,
                    [&](const ValueExpr &expr, const std::size_t nestedDepth) {
                      value(expr, scope, nestedDepth);
                    });
          if (field.type)
            pointer(
                field.type, childDepth,
                [&](const TypeExpr &typeExpr, const std::size_t nestedDepth) {
                  type(typeExpr, scope, nestedDepth);
                });
          if (!field.varName.empty()) {
            scope.insert(field.varName);
          }
        });
  }

  void contractDefault(const std::shared_ptr<ValueExpr> &defaultValue,
                       const Scope &scope, const std::size_t depth) {
    if (!defaultValue) throw ScanFailure("contract default is missing");
    pointer(defaultValue, depth,
            [&](const ValueExpr &expr, const std::size_t nestedDepth) {
              const auto *alias = std::get_if<std::string>(&expr.kind);
              if (alias)
                variable(*alias, scope, true);
              else
                value(expr, scope, nestedDepth);
            });
  }

  Scope contractPattern(const DestructurePattern &pattern, const Scope &scope,
                        const std::size_t depth) {
    Scope captures;
    sequence(pattern.fields, depth,
             [&](const DestructureField &field, const std::size_t childDepth) {
               if (field.defaultValue)
                 contractDefault(field.defaultValue, scope, childDepth);
               if (field.type) {
                 pointer(field.type, childDepth,
                         [&](const TypeExpr &typeExpr,
                             const std::size_t nestedDepth) {
                           auto nested = type(typeExpr, scope, nestedDepth);
                           captures.insert(nested.begin(), nested.end());
                         });
               }
               if (field.isContext) captures.insert(".");
               if (!field.varName.empty()) {
                 captures.insert(field.varName);
               }
             });
    return captures;
  }

  Scope primaryType(const PrimaryType &primary, const Scope &scope,
                    const std::size_t depth) {
    tick(depth);
    Scope captures;
    std::visit(
        [&](const auto &kind) {
          using Kind = std::remove_cvref_t<decltype(kind)>;
          if constexpr (std::same_as<Kind, BasicType>) {
            if (kind.kind == BasicType::Kind::Contextual)
              refuse("contextual parameter types are not frame eligible");
          } else if constexpr (std::same_as<Kind, GenericType>) {
            sequence(kind.args, depth + 1,
                     [&](const std::shared_ptr<TypeExpr> &arg,
                         const std::size_t nestedDepth) {
                       pointer(arg, nestedDepth,
                               [&](const TypeExpr &nested,
                                   const std::size_t argDepth) {
                                 type(nested, scope, argDepth);
                               });
                     });
            if (kind.name != "Stream")
              refuse("contextual generic types are not frame eligible");
          } else if constexpr (std::same_as<Kind, ShapeType>) {
            captures = contractPattern(kind.pattern, scope, depth + 1);
          } else if constexpr (std::same_as<Kind, std::shared_ptr<TypeExpr>>) {
            pointer(kind, depth + 1,
                    [&](const TypeExpr &nested, const std::size_t nestedDepth) {
                      auto nestedCaptures = type(nested, scope, nestedDepth);
                      captures.insert(nestedCaptures.begin(),
                                      nestedCaptures.end());
                    });
          }
        },
        primary.kind);
    if (primary.refinement) {
      auto refined =
          contractPattern(primary.refinement->pattern, scope, depth + 1);
      if (!std::holds_alternative<GenericType>(primary.kind))
        captures.insert(refined.begin(), refined.end());
    }
    return captures;
  }

  Scope type(const TypeExpr &expr, const Scope &scope,
             const std::size_t depth) {
    tick(depth);
    Scope captures;
    sequence(expr.unionType.members, depth + 1,
             [&](const PrimaryType &primary, const std::size_t childDepth) {
               auto armCaptures = primaryType(primary, scope, childDepth);
               captures.insert(armCaptures.begin(), armCaptures.end());
             });
    return captures;
  }

  void pathLambda(const PathLambda &lambda, const Scope &outer,
                  const std::size_t depth, const bool valueLambdaBody = false) {
    std::vector<std::string> shadowedByLambda;
    Scope scope = outer;
    scope.insert(".");
    // The lambda's own `$self` is nearer than any outer binding of the name,
    // so an enclosing formal or `let` called self is not visible in here.
    if (valueLambdaBody) {
      scope.erase("self");
      lambdaSelfUses_.push_back(false);
    }
    for (std::size_t index = 0; index < lambda.params.size(); ++index) {
      tick(depth);
      const auto &param            = lambda.params[index];
      const std::size_t childDepth = depth + 1;
      const Scope prematchScope    = scope;
      if (param.defaultValue) {
        if (const auto *path = std::get_if<std::shared_ptr<PathExpression>>(
                &param.defaultValue->kind);
            path && *path && (*path)->isFunctor)
          refuse("value-lambda defaults cannot capture static path functors");
        const bool prior          = scanningParameterDefault_;
        scanningParameterDefault_ = true;
        pointer(param.defaultValue, childDepth,
                [&](const ValueExpr &expr, const std::size_t nestedDepth) {
                  value(expr, prematchScope, nestedDepth);
                });
        scanningParameterDefault_ = prior;
      }

      Scope typeCaptures;
      if (param.type)
        pointer(param.type, childDepth,
                [&](const TypeExpr &typeExpr, const std::size_t nestedDepth) {
                  typeCaptures = type(typeExpr, prematchScope, nestedDepth);
                });
      const bool groupedRest = param.isVariadic && valueLambdaBody;
      if (!groupedRest) {
        for (const auto &name : typeCaptures)
          shadowFunctorFormal(name, shadowedByLambda);
        scope.insert(typeCaptures.begin(), typeCaptures.end());
      }

      if (const auto *name = std::get_if<std::string>(&param.target)) {
        if (name->empty()) refuse("path lambda parameter name is empty");
        shadowFunctorFormal(*name, shadowedByLambda);
        scope.insert(*name);
      } else if (std::holds_alternative<bool>(param.target)) {
        scope.insert(".");
      } else {
        const auto captures =
            contractPattern(std::get<DestructurePattern>(param.target),
                            groupedRest ? prematchScope : scope, childDepth);
        if (!groupedRest) {
          for (const auto &name : captures)
            shadowFunctorFormal(name, shadowedByLambda);
          scope.insert(captures.begin(), captures.end());
        }
      }
      if (param.isVariadic && !valueLambdaBody)
        refuse("variadic path lambdas are not frame eligible");
    }
    const bool priorValueLambdaBody = inValueLambdaBody_;
    inValueLambdaBody_ |= valueLambdaBody;
    if (const auto *body =
            std::get_if<std::shared_ptr<ValueExpr>>(&lambda.body)) {
      pointer(*body, depth + 1,
              [&](const ValueExpr &expr, const std::size_t childDepth) {
                value(expr, scope, childDepth);
              });
    } else {
      pointer(std::get<std::shared_ptr<ScriptBody>>(lambda.body), depth + 1,
              [&](const ScriptBody &script, const std::size_t childDepth) {
                scriptBody(script, scope, childDepth);
              });
    }
    inValueLambdaBody_ = priorValueLambdaBody;
    if (valueLambdaBody) {
      const bool used = lambdaSelfUses_.back();
      lambdaSelfUses_.pop_back();
      if (lambdaSelfUses_.empty()) outermostLambdaUsesSelf_ = used;
    }
    for (const auto &name : shadowedByLambda)
      shadowedFunctorFormalNames_.erase(name);
  }

  void forClause(const ForClause &clause, Scope &scope,
                 const std::size_t depth) {
    pathExpression(clause.inPath, scope, depth + 1);
    if (clause.destructurePattern) {
      auto captures =
          contractPattern(*clause.destructurePattern, scope, depth + 1);
      scope.insert(captures.begin(), captures.end());
    } else if (!clause.varName.empty()) {
      scope.insert(clause.varName);
    }
  }

  void letClause(const LetClause &clause, Scope &scope,
                 const std::size_t depth) {
    std::visit(
        [&](const auto &target) {
          using Target = std::remove_cvref_t<decltype(target)>;
          if constexpr (std::same_as<Target, PathExpression>) {
            pathExpression(target, scope, depth + 1);
          } else {
            value(target, scope, depth + 1);
          }
        },
        clause.target);
    if (!clause.varName.empty()) {
      scope.insert(clause.varName);
    }
  }

  void returnClause(const ReturnClause &clause, const Scope &scope,
                    const std::size_t depth) {
    sequence(clause.items, depth,
             [&](const ReturnItem &item, const std::size_t childDepth) {
               std::visit(
                   [&](const auto &pathOrWeave) {
                     using Item = std::remove_cvref_t<decltype(pathOrWeave)>;
                     if constexpr (std::same_as<Item, PathExpression>) {
                       pathExpression(pathOrWeave, scope, childDepth);
                     } else if constexpr (std::same_as<Item, FieldWeave>) {
                       refuse("field weaving is not frame eligible");
                       sequence(pathOrWeave.steps, childDepth,
                                [&](const PathStep &step,
                                    const std::size_t nestedDepth) {
                                  pathStep(step, scope, nestedDepth);
                                });
                     } else {
                       value(pathOrWeave.expression, scope, childDepth);
                     }
                   },
                   item.item);
             });
  }

  void effectClause(const EffectClause &clause, Scope &scope,
                    const std::size_t depth) {
    if (!inValueLambdaBody_)
      refuse("effect clauses are not reusable frame bodies");
    sequence(clause.items, depth,
             [&](const EffectItem &item, const std::size_t childDepth) {
               std::visit(
                   [&](const auto &part) {
                     using Part = std::remove_cvref_t<decltype(part)>;
                     if constexpr (std::same_as<Part, LetClause>) {
                       letClause(part, scope, childDepth);
                     } else if constexpr (std::same_as<Part, PathExpression>) {
                       pathExpression(part, scope, childDepth);
                     } else {
                       auto nestedScope = scope;
                       forClause(part.first, nestedScope, childDepth);
                       if (part.second)
                         pointer(part.second, childDepth,
                                 [&](const EffectClause &nested,
                                     const std::size_t nestedDepth) {
                                   effectClause(nested, nestedScope,
                                                nestedDepth);
                                 });
                       else
                         throw ScanFailure("nested effect clause is missing");
                     }
                   },
                   item.item);
             });
  }

  void actionClause(const ActionClause &action, Scope scope,
                    const std::size_t depth) {
    tick(depth);
    std::visit(
        [&](const auto &part) {
          using Part = std::remove_cvref_t<decltype(part)>;
          if constexpr (std::same_as<Part, ReturnClause>) {
            returnClause(part, scope, depth + 1);
          } else if constexpr (std::same_as<Part, EffectClause>) {
            effectClause(part, scope, depth + 1);
          } else {
            booleanExpr(part.condition, scope, depth + 1);
            if (!part.thenClause)
              throw ScanFailure("conditional then branch is missing");
            pointer(
                part.thenClause, depth + 1,
                [&](const ActionClause &branch, const std::size_t childDepth) {
                  actionClause(branch, scope, childDepth);
                });
            if (part.elseClause)
              pointer(part.elseClause, depth + 1,
                      [&](const ActionClause &branch,
                          const std::size_t childDepth) {
                        actionClause(branch, scope, childDepth);
                      });
          }
        },
        action.clause);
  }

  void executionBlock(const ExecutionBlock &block, Scope &scope,
                      const std::size_t depth) {
    Scope workingScope = scope;
    bool loopStarted   = false;
    sequence(block.bindings, depth + 1,
             [&](const auto &binding, const std::size_t childDepth) {
               std::visit(
                   [&](const auto &part) {
                     using Part = std::remove_cvref_t<decltype(part)>;
                     if constexpr (std::same_as<Part, ForClause>) {
                       if (!loopStarted) {
                         scope       = workingScope;
                         loopStarted = true;
                       }
                       forClause(part, workingScope, childDepth);
                     } else {
                       letClause(part, workingScope, childDepth);
                     }
                   },
                   binding);
             });
    if (block.where)
      booleanExpr(block.where->condition, workingScope, depth + 1);
    actionClause(block.action, workingScope, depth + 1);
    if (!loopStarted) scope = std::move(workingScope);
  }

  void statement(const Statement &statement, Scope &scope,
                 const std::size_t depth) {
    std::visit(
        [&](const auto &part) {
          using Part = std::remove_cvref_t<decltype(part)>;
          if constexpr (std::same_as<Part, ExecutionBlock>) {
            executionBlock(part, scope, depth + 1);
          } else if constexpr (std::same_as<Part, PathExpression>) {
            pathExpression(part, scope, depth + 1);
          } else if constexpr (std::same_as<Part, WeaveStatement>) {
            effectClause(part.effect, scope, depth + 1);
          } else if constexpr (std::same_as<Part, WatchStatement>) {
            refuse("watch statements are not reusable frame bodies");
            pathExpression(part.targetPath, scope, depth + 1);
            if (part.sinceVersion)
              versionExpr(*part.sinceVersion, scope, depth + 1);
            if (part.untilCondition)
              booleanExpr(*part.untilCondition, scope, depth + 1);
            auto nestedScope = scope;
            if (part.asPattern)
              destructure(*part.asPattern, nestedScope, depth + 1);
            if (part.asVar) {
              nestedScope.insert(*part.asVar);
            }
            if (part.body)
              pointer(
                  part.body, depth + 1,
                  [&](const ScriptBody &body, const std::size_t childDepth) {
                    scriptBody(body, nestedScope, childDepth);
                  });
          } else if constexpr (std::same_as<Part, PerspectiveBlock>) {
            refuse("perspective blocks are not reusable frame bodies");
            if (part.body)
              pointer(
                  part.body, depth + 1,
                  [&](const ScriptBody &body, const std::size_t childDepth) {
                    scriptBody(body, scope, childDepth);
                  });
          }
        },
        statement);
  }

  Scope scriptBody(const ScriptBody &body, Scope scope,
                   const std::size_t depth) {
    sequence(body.statements, depth + 1,
             [&](const Statement &item, const std::size_t childDepth) {
               statement(item, scope, childDepth);
             });
    return scope;
  }

  TraversalBudget &budget_;
  const DefinitionIndex &definitions_;
  const ClosedDefaultIndex &closedDefaults_;
  const std::unordered_set<std::string> *imports_;
  std::unordered_map<std::string, std::size_t> functorFormalIndicesByName_;
  std::unordered_map<std::size_t, std::vector<Scope>> functorApplicationScopes_;
  std::unordered_set<std::string> shadowedFunctorFormalNames_;
  bool inValueLambdaBody_{false};
  /// One entry per value lambda being scanned: whether its body named `$self`.
  std::vector<bool> lambdaSelfUses_;
  bool outermostLambdaUsesSelf_{false};
  std::unordered_set<std::string> freeCaptureNames_;
  std::vector<StaticFunctorAliasUse> aliasUses_;
  std::unordered_set<std::size_t> functorFormalIndices_;
  std::unordered_set<std::size_t> ordinaryFunctorFormalIndices_;
  std::unordered_set<std::string> requiredDefaultCaptureBindings_;
  std::unordered_set<std::string> conditionalRequiredDefaultCaptureBindings_;
  std::unordered_set<std::string> omittedRestRequiredDefaultCaptureBindings_;
  std::vector<CallSite> callSites_;
  bool scanningParameterDefault_{false};
  bool scanningConditionalRestType_{false};
  bool scanningOmittedRestDefault_{false};
  bool staticFunctorProgramMode_{false};
  bool readOnlyCandidate_{true};
  const PathExpression *recognizedDefaultPath_{nullptr};
  std::optional<std::string> refusal_;
};

} // namespace

std::expected<FrameEligibility, FrameEligibilityError>
analyzeFrameEligibility(const QueryExpression &query,
                        const FrameEligibilityLimits limits) {
  FrameEligibility result;
  std::unordered_set<std::string> names;
  try {
    TraversalBudget budget(limits);
    std::unordered_map<std::string, std::vector<std::string>> callersByCallee;
    std::unordered_map<std::string, bool> readOnlyDirect;
    std::unordered_map<std::string, std::vector<CaptureDependency>>
        captureCallersByCallee;
    std::unordered_map<std::string, std::string> lazyDefaultRefusals;
    std::unordered_map<std::string, std::unordered_set<std::string>>
        freeCaptureSets;
    std::unordered_map<std::string, std::unordered_set<std::string>>
        requiredDefaultCaptureSets;
    std::unordered_map<std::string, std::unordered_set<std::string>>
        conditionalRequiredDefaultCaptureSets;
    std::unordered_map<std::string, std::unordered_set<std::string>>
        omittedRestRequiredDefaultCaptureSets;
    std::unordered_map<std::string, std::unordered_set<std::size_t>>
        functorFormalSets;
    std::unordered_map<std::string, std::unordered_set<std::size_t>>
        ordinaryFunctorFormalSets;
    ClosedDefaultIndex closedDefaultIndices;
    bool hasClosedFunctorDefaults = false;
    std::unordered_map<std::string, const DefDeclaration *> definitionsByName;
    for (const auto &definition : query.defs) {
      budget.tick(1);
      if (definition.name.empty())
        throw ScanFailure("frame eligibility found an unnamed definition");
      if (!names.insert(definition.name).second)
        throw ScanFailure("frame eligibility found duplicate definition names");
      definitionsByName.emplace(definition.name, &definition);
    }
    for (const auto &definition : query.defs) {
      auto &eligibleDefaults = closedDefaultIndices[definition.name];
      for (std::size_t index = 0; index < definition.params.size(); ++index) {
        budget.tick(1);
        const auto &parameter = definition.params[index];
        if (!parameter.defaultValue || parameter.type || parameter.isVariadic ||
            !std::holds_alternative<std::string>(parameter.target))
          continue;
        if (isClosedTraversalFunctorDefault(*parameter.defaultValue, budget,
                                            2)) {
          eligibleDefaults.insert(index);
          hasClosedFunctorDefaults = true;
        }
      }
    }
    std::unordered_set<std::string> imported;
    for (const auto &declaration : query.imports)
      for (const auto &name : declaration.names) {
        budget.tick(1);
        imported.insert(name.local);
      }
    for (const auto &definition : query.defs) {
      DefinitionScanner scanner(budget, definitionsByName, closedDefaultIndices,
                                &imported);
      const auto reason = scanner.scan(definition);
      freeCaptureSets.emplace(definition.name, scanner.freeCaptureNames());
      requiredDefaultCaptureSets.emplace(
          definition.name, scanner.requiredDefaultCaptureBindings());
      conditionalRequiredDefaultCaptureSets.emplace(
          definition.name, scanner.conditionalRequiredDefaultCaptureBindings());
      omittedRestRequiredDefaultCaptureSets.emplace(
          definition.name, scanner.omittedRestRequiredDefaultCaptureBindings());
      auto &functorFormals = functorFormalSets[definition.name];
      for (const auto index : scanner.functorFormalIndices()) {
        budget.tick(1);
        functorFormals.insert(index);
      }
      auto &applicationScopes =
          result.functorApplicationScopes[definition.name];
      for (const auto &[formalIndex, scopes] :
           scanner.functorApplicationScopes()) {
        budget.tick(1);
        for (const auto &visibleNames : scopes) {
          budget.tick(1);
          FunctorApplicationScope site{.formalIndex = formalIndex};
          for (const auto &name : visibleNames) {
            budget.chargeWork(1);
            budget.chargeWork(name.size());
            site.visibleNames.insert(name);
          }
          applicationScopes.push_back(std::move(site));
        }
      }
      auto &ordinaryFunctorFormals = ordinaryFunctorFormalSets[definition.name];
      for (const auto index : scanner.ordinaryFunctorFormalIndices()) {
        budget.tick(1);
        ordinaryFunctorFormals.insert(index);
      }
      bool readOnly  = scanner.readOnlyCandidate();
      auto callSites = std::move(scanner).takeCallSites();
      for (auto &callSite : callSites) {
        if (names.contains(callSite.callee)) {
          budget.tick(1);
          callersByCallee[callSite.callee].push_back(definition.name);
          captureCallersByCallee[callSite.callee].push_back(
              {.caller       = definition.name,
               .visibleNames = std::move(callSite.visibleNames),
               .functorArgumentSources =
                   std::move(callSite.functorArgumentSources),
               .inParameterDefault     = callSite.inParameterDefault,
               .conditionalOnTypedRest = callSite.conditionalOnTypedRest,
               .conditionalOnOmittedRestDefault =
                   callSite.conditionalOnOmittedRestDefault,
               .mayInjectContext = callSite.mayInjectContext,
               .argumentCount    = callSite.argumentCount});
        } else if (callSite.callee != "string" && callSite.callee != "now" &&
                   callSite.callee != "#vql-current-timestamp") {
          readOnly = false;
        }
      }
      readOnlyDirect[definition.name] = readOnly;
      if (reason)
        result.refusalReasons.emplace(definition.name, *reason);
      else
        result.reusableDefinitions.insert(definition.name);
    }

    for (const auto &[name, eligible] : readOnlyDirect)
      if (eligible) result.readOnlyDefinitions.insert(name);
    bool readOnlyChanged = true;
    while (readOnlyChanged) {
      budget.tick(1);
      readOnlyChanged = false;
      for (const auto &[callee, callers] : callersByCallee) {
        budget.tick(1);
        if (result.readOnlyDefinitions.contains(callee)) continue;
        for (const auto &caller : callers) {
          budget.tick(1);
          readOnlyChanged |= result.readOnlyDefinitions.erase(caller) != 0;
        }
      }
    }

    // Forwarded functor formals become part of the caller's static signature.
    // Selector calls have both a normal context-injected branch and an empty-
    // context fallback, so both actual-to-formal mappings must be static.
    bool functorRequirementsChanged = true;
    while (functorRequirementsChanged) {
      functorRequirementsChanged = false;
      for (const auto &[calleeName, callers] : captureCallersByCallee) {
        const auto required = functorFormalSets.find(calleeName);
        const auto callee   = definitionsByName.find(calleeName);
        if (required == functorFormalSets.end() || required->second.empty() ||
            callee == definitionsByName.end())
          continue;
        const auto &params = callee->second->params;
        std::vector<std::size_t> requiredFormals;
        for (const std::size_t index : required->second) {
          budget.tick(1);
          requiredFormals.push_back(index);
        }
        for (const auto &callSite : callers) {
          budget.tick(1);
          const auto validateArgument = [&](const std::size_t formalIndex,
                                            const std::size_t argumentIndex) {
            if (formalIndex >= params.size() ||
                !std::holds_alternative<std::string>(
                    params[formalIndex].target) ||
                params[formalIndex].type || params[formalIndex].isVariadic ||
                (params[formalIndex].defaultValue &&
                 !closedDefaultIndices[calleeName].contains(formalIndex)) ||
                argumentIndex >= callSite.functorArgumentSources.size())
              return false;
            const auto &source = callSite.functorArgumentSources[argumentIndex];
            if (source.kind ==
                CallSite::FunctorArgumentSource::Kind::ClosedLiteral)
              return true;
            if (source.kind ==
                CallSite::FunctorArgumentSource::Kind::RuntimeValue)
              return true;
            if (source.kind !=
                    CallSite::FunctorArgumentSource::Kind::CallerFormal ||
                !source.callerFormalIndex)
              return false;
            const bool added = functorFormalSets[callSite.caller]
                                   .insert(*source.callerFormalIndex)
                                   .second;
            functorRequirementsChanged |= added;
            return true;
          };

          for (const std::size_t requiredFormal : requiredFormals) {
            budget.tick(1);
            const bool injectContext = callSite.mayInjectContext &&
                                       params.size() > callSite.argumentCount;
            const auto branchBound = [&](const bool contextInjected) {
              if (contextInjected && requiredFormal == 0) return false;
              const std::size_t argumentIndex =
                  contextInjected ? requiredFormal - 1 : requiredFormal;
              if (argumentIndex < callSite.argumentCount)
                return validateArgument(requiredFormal, argumentIndex);
              const auto defaults = closedDefaultIndices.find(calleeName);
              return defaults != closedDefaultIndices.end() &&
                     defaults->second.contains(requiredFormal);
            };
            const bool normalBound   = branchBound(injectContext);
            const bool fallbackBound = !injectContext || branchBound(false);
            if (!normalBound || !fallbackBound) {
              if (result.reusableDefinitions.erase(callSite.caller))
                result.refusalReasons.emplace(
                    callSite.caller,
                    "calls a function requiring a closed functor argument");
            }
          }
        }
      }
    }

    // A static-capable formal can still be consumed as an ordinary value.
    // Propagate those uses after functor requirements settle, including through
    // otherwise reusable no-default helpers, before accepting default bindings.
    bool ordinaryUsesChanged = hasClosedFunctorDefaults;
    while (ordinaryUsesChanged) {
      budget.tick(1);
      ordinaryUsesChanged = false;
      for (const auto &[calleeName, callers] : captureCallersByCallee) {
        budget.tick(1);
        const auto &params   = definitionsByName.at(calleeName)->params;
        const auto &required = functorFormalSets.at(calleeName);
        const auto &ordinary = ordinaryFunctorFormalSets.at(calleeName);
        for (const auto &callSite : callers) {
          budget.tick(1);
          const bool injectContext = callSite.mayInjectContext &&
                                     params.size() > callSite.argumentCount;
          for (std::size_t index = 0;
               index < callSite.functorArgumentSources.size(); ++index) {
            budget.tick(1);
            const auto &source = callSite.functorArgumentSources[index];
            if (source.kind !=
                    CallSite::FunctorArgumentSource::Kind::CallerFormal ||
                !source.callerFormalIndex)
              continue;
            const auto usesValue = [&](const std::size_t formalIndex) {
              budget.tick(1);
              return formalIndex >= params.size() ||
                     params[formalIndex].isVariadic ||
                     !required.contains(formalIndex) ||
                     ordinary.contains(formalIndex);
            };
            bool ordinaryUse =
                usesValue(index + static_cast<std::size_t>(injectContext));
            if (injectContext) ordinaryUse |= usesValue(index);
            if (ordinaryUse) {
              const bool added = ordinaryFunctorFormalSets.at(callSite.caller)
                                     .insert(*source.callerFormalIndex)
                                     .second;
              ordinaryUsesChanged |= added;
            }
          }
        }
      }
    }

    // A closed default is a static binding only when the definition needs
    // that formal as a functor, including when the requirement is forwarded
    // transitively to another reusable definition.
    for (const auto &definition : query.defs) {
      const auto defaults = closedDefaultIndices.find(definition.name);
      const auto required = functorFormalSets.find(definition.name);
      if (defaults == closedDefaultIndices.end() ||
          required == functorFormalSets.end())
        continue;
      bool hasUnusedClosedDefault = false;
      bool hasMixedClosedDefault  = false;
      for (const std::size_t index : defaults->second) {
        budget.tick(1);
        if (!required->second.contains(index)) {
          hasUnusedClosedDefault = true;
          continue;
        }
        const auto ordinary = ordinaryFunctorFormalSets.find(definition.name);
        hasMixedClosedDefault |= ordinary != ordinaryFunctorFormalSets.end() &&
                                 ordinary->second.contains(index);
      }
      if ((hasUnusedClosedDefault || hasMixedClosedDefault) &&
          result.reusableDefinitions.erase(definition.name))
        result.refusalReasons.emplace(
            definition.name,
            hasMixedClosedDefault
                ? "closed-default functor formal is also used as a value"
                : "partial path functors are not reusable frame bodies");
    }

    std::deque<PendingCapture> pendingCaptures;
    std::unordered_map<std::string, std::unordered_set<std::string>>
        queuedFreeCaptures;
    std::unordered_map<std::string, std::unordered_set<std::string>>
        queuedRequiredDefaultCaptures;
    std::unordered_map<std::string, std::unordered_set<std::string>>
        queuedConditionalDefaultCaptures;
    std::unordered_map<std::string, std::unordered_set<std::string>>
        queuedOmittedRestDefaultCaptures;
    const auto enqueueCapture = [&](const std::string &definition,
                                    const std::string &name,
                                    const CaptureRequirement requirement) {
      auto &queued = requirement == CaptureRequirement::Free
                         ? queuedFreeCaptures[definition]
                     : requirement == CaptureRequirement::Required
                         ? queuedRequiredDefaultCaptures[definition]
                     : requirement == CaptureRequirement::ConditionalRequired
                         ? queuedConditionalDefaultCaptures[definition]
                         : queuedOmittedRestDefaultCaptures[definition];
      if (queued.contains(name)) return;
      budget.tick(1);
      queued.insert(name);
      pendingCaptures.push_back({definition, name, requirement});
    };
    for (const auto &definition : query.defs) {
      const auto &freeCaptures = freeCaptureSets.at(definition.name);
      const auto &requiredCaptures =
          requiredDefaultCaptureSets.at(definition.name);
      for (const auto &name : freeCaptures)
        enqueueCapture(definition.name, name, CaptureRequirement::Free);
      for (const auto &name : requiredCaptures)
        enqueueCapture(definition.name, name, CaptureRequirement::Required);
      for (const auto &name :
           conditionalRequiredDefaultCaptureSets.at(definition.name))
        if (!requiredCaptures.contains(name))
          enqueueCapture(definition.name, name,
                         CaptureRequirement::ConditionalRequired);
      for (const auto &name :
           omittedRestRequiredDefaultCaptureSets.at(definition.name))
        if (!requiredCaptures.contains(name))
          enqueueCapture(definition.name, name,
                         CaptureRequirement::OmittedRestRequired);
    }

    while (!pendingCaptures.empty()) {
      budget.tick(1);
      auto current = std::move(pendingCaptures.front());
      pendingCaptures.pop_front();
      const auto callers = captureCallersByCallee.find(current.definition);
      if (callers == captureCallersByCallee.end()) continue;
      for (const auto &callSite : callers->second) {
        budget.tick(1);
        if (callSite.visibleNames.contains(current.name)) continue;

        bool requiredBindingActive =
            current.requirement == CaptureRequirement::Required;
        CaptureRequirement propagatedRequirement = CaptureRequirement::Free;
        if (current.requirement != CaptureRequirement::Free) {
          if (current.requirement == CaptureRequirement::ConditionalRequired ||
              current.requirement == CaptureRequirement::OmittedRestRequired) {
            const auto callee = definitionsByName.find(current.definition);
            if (callee == definitionsByName.end() ||
                callee->second->params.empty() ||
                !callee->second->params.back().isVariadic)
              continue;
            const auto &rest = callee->second->params.back();
            if (current.requirement ==
                    CaptureRequirement::ConditionalRequired &&
                !rest.type &&
                !std::holds_alternative<DestructurePattern>(rest.target))
              continue;
            if (current.requirement ==
                    CaptureRequirement::OmittedRestRequired &&
                !rest.defaultValue)
              continue;
            const std::size_t fixedCount = callee->second->params.size() - 1;
            std::size_t actualCount      = callSite.argumentCount;
            if (callSite.mayInjectContext &&
                callee->second->params.size() > callSite.argumentCount)
              ++actualCount;
            const bool hasRestGroups = actualCount > fixedCount;
            if (current.requirement ==
                    CaptureRequirement::ConditionalRequired &&
                !hasRestGroups)
              continue;
            if (current.requirement ==
                    CaptureRequirement::OmittedRestRequired &&
                hasRestGroups)
              continue;
            if (requiredDefaultCaptureSets.at(current.definition)
                    .contains(current.name))
              continue;
          }
          const bool presentOnly = callSite.conditionalOnTypedRest &&
                                   !callSite.conditionalOnOmittedRestDefault;
          const bool omittedOnly = callSite.conditionalOnOmittedRestDefault &&
                                   !callSite.conditionalOnTypedRest;
          propagatedRequirement =
              presentOnly   ? CaptureRequirement::ConditionalRequired
              : omittedOnly ? CaptureRequirement::OmittedRestRequired
                            : CaptureRequirement::Required;
          requiredBindingActive = true;
        }
        if (requiredBindingActive && callSite.inParameterDefault) {
          lazyDefaultRefusals.try_emplace(
              callSite.caller,
              "a required field-default capture is unavailable inside a "
              "lazy parameter default");
          continue;
        }

        const bool newFreeCapture =
            freeCaptureSets[callSite.caller].insert(current.name).second;
        bool newRequiredCapture = false;
        if (propagatedRequirement == CaptureRequirement::Required) {
          newRequiredCapture = requiredDefaultCaptureSets[callSite.caller]
                                   .insert(current.name)
                                   .second;
          conditionalRequiredDefaultCaptureSets[callSite.caller].erase(
              current.name);
          omittedRestRequiredDefaultCaptureSets[callSite.caller].erase(
              current.name);
        } else if (propagatedRequirement ==
                       CaptureRequirement::ConditionalRequired &&
                   !requiredDefaultCaptureSets[callSite.caller].contains(
                       current.name)) {
          auto &omitted =
              omittedRestRequiredDefaultCaptureSets[callSite.caller];
          if (omitted.erase(current.name) != 0) {
            newRequiredCapture = requiredDefaultCaptureSets[callSite.caller]
                                     .insert(current.name)
                                     .second;
            newRequiredCapture |=
                conditionalRequiredDefaultCaptureSets[callSite.caller].erase(
                    current.name) != 0;
            propagatedRequirement = CaptureRequirement::Required;
          } else {
            newRequiredCapture =
                conditionalRequiredDefaultCaptureSets[callSite.caller]
                    .insert(current.name)
                    .second;
          }
        } else if (propagatedRequirement ==
                       CaptureRequirement::OmittedRestRequired &&
                   !requiredDefaultCaptureSets[callSite.caller].contains(
                       current.name)) {
          auto &conditional =
              conditionalRequiredDefaultCaptureSets[callSite.caller];
          if (conditional.erase(current.name) != 0) {
            newRequiredCapture = requiredDefaultCaptureSets[callSite.caller]
                                     .insert(current.name)
                                     .second;
            newRequiredCapture |=
                omittedRestRequiredDefaultCaptureSets[callSite.caller].erase(
                    current.name) != 0;
            propagatedRequirement = CaptureRequirement::Required;
          } else {
            newRequiredCapture =
                omittedRestRequiredDefaultCaptureSets[callSite.caller]
                    .insert(current.name)
                    .second;
          }
        }
        if (newFreeCapture)
          enqueueCapture(callSite.caller, current.name,
                         CaptureRequirement::Free);
        if (newRequiredCapture)
          enqueueCapture(callSite.caller, current.name, propagatedRequirement);
      }
    }

    for (const auto &definition : query.defs) {
      auto &freeCaptures  = result.freeCaptureNames[definition.name];
      const auto &freeSet = freeCaptureSets.at(definition.name);
      freeCaptures.assign(freeSet.begin(), freeSet.end());
      std::ranges::sort(freeCaptures);

      auto &requiredDefaults =
          result.requiredDefaultCaptureBindings[definition.name];
      const auto &requiredSet = requiredDefaultCaptureSets.at(definition.name);
      requiredDefaults.assign(requiredSet.begin(), requiredSet.end());
      std::ranges::sort(requiredDefaults);

      auto &conditionalDefaults =
          result.conditionalRequiredDefaultCaptureBindings[definition.name];
      const auto &conditionalSet =
          conditionalRequiredDefaultCaptureSets.at(definition.name);
      for (const auto &name : conditionalSet)
        if (!requiredSet.contains(name)) conditionalDefaults.push_back(name);
      std::ranges::sort(conditionalDefaults);

      auto &omittedRestDefaults =
          result.omittedRestRequiredDefaultCaptureBindings[definition.name];
      const auto &omittedRestSet =
          omittedRestRequiredDefaultCaptureSets.at(definition.name);
      for (const auto &name : omittedRestSet)
        if (!requiredSet.contains(name) && !conditionalSet.contains(name))
          omittedRestDefaults.push_back(name);
      std::ranges::sort(omittedRestDefaults);

      auto &functorFormals   = result.functorFormalIndices[definition.name];
      const auto &functorSet = functorFormalSets.at(definition.name);
      for (const auto index : functorSet) {
        budget.tick(1);
        functorFormals.push_back(index);
      }
      std::ranges::sort(functorFormals);
    }

    for (const auto &[caller, reason] : lazyDefaultRefusals) {
      if (result.reusableDefinitions.erase(caller))
        result.refusalReasons.emplace(caller, reason);
    }

    std::deque<std::string> ineligible;
    std::unordered_set<std::string> queued;
    for (const auto &[name, reason] : result.refusalReasons) {
      (void)reason;
      budget.tick(1);
      queued.insert(name);
      ineligible.push_back(name);
    }
    while (!ineligible.empty()) {
      budget.tick(1);
      const auto callee = std::move(ineligible.front());
      ineligible.pop_front();
      const auto callers = callersByCallee.find(callee);
      if (callers == callersByCallee.end()) continue;
      for (const auto &caller : callers->second) {
        budget.tick(1);
        if (!result.reusableDefinitions.erase(caller)) continue;
        result.refusalReasons.emplace(
            caller, "calls an inline-only definition: " + callee);
        if (queued.insert(caller).second) ineligible.push_back(caller);
      }
    }

    DefinitionScanner validator(budget, definitionsByName,
                                closedDefaultIndices);
    validator.validateQueryNodes(query);
  } catch (const std::exception &error) {
    return std::unexpected(eligibilityError(error));
  }
  return result;
}

std::expected<FrameClosureScope, FrameEligibilityError>
analyzeFrameClosureScope(const PathLambda &lambda,
                         const FrameEligibilityLimits limits) {
  try {
    TraversalBudget budget(limits);
    const DefinitionIndex definitions;
    const ClosedDefaultIndex closedDefaults;
    return DefinitionScanner(budget, definitions, closedDefaults)
        .scanClosure(lambda);
  } catch (const std::exception &error) {
    return std::unexpected(eligibilityError(error));
  }
}

std::expected<FrameStaticFunctorScope, FrameEligibilityError>
analyzeFrameStaticFunctorScope(const std::span<const PathStep> steps,
                               const FrameEligibilityLimits limits) {
  try {
    TraversalBudget budget(limits);
    const DefinitionIndex definitions;
    const ClosedDefaultIndex closedDefaults;
    return DefinitionScanner(budget, definitions, closedDefaults)
        .scanStaticFunctor(steps);
  } catch (const std::exception &error) {
    return std::unexpected(eligibilityError(error));
  }
}

} // namespace xanadu::vql
