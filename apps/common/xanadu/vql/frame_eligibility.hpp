/**
 * @file frame_eligibility.hpp
 * @brief Bounded, conservative eligibility analysis for reusable VQL frames.
 */
#ifndef COMMON_XANADU_VQL_FRAME_ELIGIBILITY_HPP
#define COMMON_XANADU_VQL_FRAME_ELIGIBILITY_HPP

#include <cstddef>
#include <expected>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "common/xanadu/vortex/shape_limits.hpp"
#include "common/xanadu/vql/ast.hpp"
#include "common/xanadu/vql/static_functor_program.hpp"

namespace xanadu::vql {

/// AST levels the frame eligibility walk spends on each term of an expression
/// chain: the term, its value wrapper, its operand and the walk's own two
/// steps. Measured on `a + 1 + 1 ...`, which needed a little over four per
/// term.
inline constexpr std::size_t kFrameLevelsPerTerm = 5;

/// The walk's depth ceiling for expressions of @p terms terms
/// (`vql.expression.max_depth`).
[[nodiscard]] constexpr std::size_t
frameDepthForTerms(const std::size_t terms) noexcept {
  return terms * kFrameLevelsPerTerm;
}

struct FrameEligibilityLimits {
  std::size_t maxNodes{100'000};
  std::size_t maxDepth{
      frameDepthForTerms(zigzag::vortex::defaultExpressionMaxDepth)};
  /// Total AST-node and copied metadata units for one bounded scope walk.
  std::size_t maxWork{1'000'000};
};

struct FunctorApplicationScope {
  std::size_t formalIndex{0};
  std::unordered_set<std::string> visibleNames;
};

struct FrameEligibility {
  std::unordered_set<std::string> reusableDefinitions;
  /// Conservative definitions whose complete owned graph is read-only.
  /// This is intentionally narrower than reusableDefinitions: guarded writes
  /// remain available at ordinary call sites, but not in computed targets.
  std::unordered_set<std::string> readOnlyDefinitions;
  /// Sorted free lexical aliases captured from each call site's current scope.
  std::unordered_map<std::string, std::vector<std::string>> freeCaptureNames;
  /// Formal indices that reusable activations bind as closed functors.
  std::unordered_map<std::string, std::vector<std::size_t>>
      functorFormalIndices;
  /// Lexical aliases visible at each static-formal application site.
  std::unordered_map<std::string, std::vector<FunctorApplicationScope>>
      functorApplicationScopes;
  /// Sorted aliases required by every activation for field-default resolution.
  std::unordered_map<std::string, std::vector<std::string>>
      requiredDefaultCaptureBindings;
  /// Required only by typed-rest validators when at least one rest actual is
  /// present at the named callsite; zero-group variants omit these checks.
  std::unordered_map<std::string, std::vector<std::string>>
      conditionalRequiredDefaultCaptureBindings;
  /// Required only when the final variadic formal consumes its whole-rest
  /// default because no rest actual groups were supplied.
  std::unordered_map<std::string, std::vector<std::string>>
      omittedRestRequiredDefaultCaptureBindings;
  std::unordered_map<std::string, std::string> refusalReasons;
};

struct FrameEligibilityError {
  std::string message;
  /// True when the traversal budget ran out, as against a form it refuses.
  bool budgetExhausted{false};
};

/// One named call encountered while analyzing a closure body. The visible
/// aliases are the lexical bindings at that call, so helper captures already
/// bound by the closure do not become captures of the closure itself.
struct ClosureCallSite {
  std::string callee;
  std::unordered_set<std::string> visibleNames;
  std::size_t argumentCount{0};
  bool mayInjectContext{false};
};

/// Scoped dependencies found inside a named static functor program. Callsite
/// summaries let the compiler propagate helper captures without resolving
/// their values before the frame in which the functor is applied.
struct FrameStaticFunctorScope {
  std::unordered_set<std::string> freeCaptureNames;
  std::unordered_set<std::string> requiredDefaultCaptureBindings;
  std::unordered_set<std::string> conditionalRequiredDefaultCaptureBindings;
  std::unordered_set<std::string> omittedRestRequiredDefaultCaptureBindings;
  std::vector<StaticFunctorAliasUse> aliasUses;
  std::vector<ClosureCallSite> callSites;
  std::optional<std::string> refusalReason;
  std::size_t workUnits{0};
};

/// Scope data collected by the same bounded walker used for reusable frames.
struct FrameClosureScope {
  /// The outermost value lambda's body names `$self` where no binding of its
  /// own shadows it, so the closure takes its own cell as a frame input
  /// (design/projects/vortex-closure-recursion.md section 0). `self` is then
  /// not a free capture of this lambda or of any lambda around it.
  bool usesSelf{false};
  std::unordered_set<std::string> freeCaptureNames;
  std::unordered_set<std::string> requiredDefaultCaptureBindings;
  std::unordered_set<std::string> conditionalRequiredDefaultCaptureBindings;
  std::unordered_set<std::string> omittedRestRequiredDefaultCaptureBindings;
  std::vector<ClosureCallSite> callSites;
  std::optional<std::string> refusalReason;
};

/// Classify definitions safe to lower to reusable activation-frame graphs.
/// Structural contract captures enter lexical scope only after their complete
/// match; aliases used by defaults must already exist before that match.
/// Free captures and required field-default aliases are returned in stable
/// sorted order. Unsupported definitions have a refusal reason.
/// Malformed/cyclic ASTs and traversal-budget exhaustion are hard errors, so
/// they cannot fall through to recursive inline expansion.
[[nodiscard]] std::expected<FrameEligibility, FrameEligibilityError>
analyzeFrameEligibility(const QueryExpression &query,
                        FrameEligibilityLimits limits = {});

/// Analyze a closure's formal scope and body with the frame eligibility
/// walker. Unsupported language forms are returned as a refusal reason;
/// malformed ASTs and exhausted budgets remain hard errors.
[[nodiscard]] std::expected<FrameClosureScope, FrameEligibilityError>
analyzeFrameClosureScope(const PathLambda &lambda,
                         FrameEligibilityLimits limits = {});

/// Analyze a named static functor's borrowed path steps with the same bounded
/// scope walker used for reusable definitions and closure bodies.
[[nodiscard]] std::expected<FrameStaticFunctorScope, FrameEligibilityError>
analyzeFrameStaticFunctorScope(std::span<const PathStep> steps,
                               FrameEligibilityLimits limits = {});

} // namespace xanadu::vql

#endif // COMMON_XANADU_VQL_FRAME_ELIGIBILITY_HPP
