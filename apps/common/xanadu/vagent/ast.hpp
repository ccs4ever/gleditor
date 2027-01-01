#ifndef COMMON_XANADU_VAGENT_AST_HPP
#define COMMON_XANADU_VAGENT_AST_HPP

#include <algorithm>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

#include "common/xanadu/shape_literal.hpp"
#include "common/xanadu/vagent/token.hpp"
#include "common/xanadu/vortex/module_signature.hpp"

/**
 * @file ast.hpp
 * @brief Bounded Frontend AST for vagent.
 *
 * This AST represents the user-facing surface syntax validated by `vagent
 * check` and frontend tools. It is consolidated with the full typed runtime AST
 * (`common/xanadu/vagent/runtime/ast.hpp`) via the bidirectional bridge in
 * `common/xanadu/vagent/ast_bridge.hpp`, allowing frontend programs to be
 * lowered directly into `runtime::Unit` representations for compilation into
 * Vortex graphs.
 */
namespace xanadu::vagent {

struct Type {
  std::string name;
  std::vector<Type> arguments;
  bool operator==(const Type &) const = default;
};

/// The type of a function: its parameters' types, then its result's.
inline constexpr std::string_view kFunctionType = "->";
/// The type of a function of another language that gives several answers, which
/// a call takes as the list its result is. An agent holds one and passes it
/// on, but writes no such type.
inline constexpr std::string_view kSeveralFunctionType = "->*";
[[nodiscard]] inline bool isFunctionType(const Type &type) {
  return (type.name == kFunctionType || type.name == kSeveralFunctionType) &&
         !type.arguments.empty();
}

// A place that may be empty: a `var` or plan `let` whose initializer is
// `none` (`var task: Intention := none`). The checker and the lowering
// wrap the declared type in this marker; no source spelling names it, and
// no value carries it — reading the place yields the inner type or fails.
inline constexpr std::string_view emptiableMarker = "<emptiable>";

[[nodiscard]] inline Type emptiable(Type type) {
  return {std::string(emptiableMarker), {std::move(type)}};
}
[[nodiscard]] inline bool isEmptiable(const Type &type) {
  return type.name == emptiableMarker && type.arguments.size() == 1;
}

[[nodiscard]] inline std::string typeName(const Type &type) {
  if (isFunctionType(type)) {
    std::string parameters;
    for (std::size_t i = 0; i + 1 < type.arguments.size(); ++i)
      parameters += (i == 0 ? "" : ", ") + typeName(type.arguments[i]);
    const auto &result = type.arguments.back();
    if (type.name != kSeveralFunctionType)
      return "(" + parameters + ") -> " + typeName(result);
    return "(" + parameters + ") -> " +
           typeName(result.arguments.empty() ? result
                                             : result.arguments.front()) +
           "*";
  }
  if (isEmptiable(type))
    return typeName(type.arguments.front()) + " (may be empty)";
  if (type.name == "List" && type.arguments.size() == 1) {
    return "[" + typeName(type.arguments.front()) + "]";
  }
  std::string result = type.name;
  if (!type.arguments.empty()) {
    result += '<';
    for (std::size_t i = 0; i < type.arguments.size(); ++i) {
      if (i != 0) result += ", ";
      result += typeName(type.arguments[i]);
    }
    result += '>';
  }
  return result;
}

enum class ExprKind : std::uint8_t {
  Integer,
  Float,
  String,
  Duration,
  None,
  Unit,
  Identifier,
  LogicVariable,
  Unary,
  Binary,
  Range,
  Call,
  Index,
  Field,
  Block,
  List,
  Cells,
  Record,
  If,
  While,
  For,
  ForBelieves,
  Let,
  Term,
  Believes,
  FindAll,
  Emit,
  Tell,
  Untell,
  Believe,
  Forget,
  Revise,
  Spawn,
  Adopt,
  Achieve,
  Ask,
  AwaitTerm,
  AwaitEvent,
  Drop,
  Install,
  Uninstall,
  Mount,
  Unmount,
  Stop,
  Terminate,
  Return,
  Yield,
  Consume,
  Fail,
  Code,
  Splice,
  Static,
  Match,
  MatchArm,
  Map,
  Tuple,
  TuplePattern,
  ListPattern,
  RecordPattern,
  WildcardPattern,
  CtorPattern,
  MicroVersionLiteral,
};

struct Expr;
using ExprPtr = std::unique_ptr<Expr>;

// The resolve-only pass's binding-identity stamp (§5.6 of
// design/vagent-metaprogramming.md). `scope` identifies the scope the node
// resolved in — carried on every Expr, not only Identifier, so expand can
// seed a code"…" body subtree from its literal's own scope — and `ordinal`
// identifies one binding within that scope, present on Identifier and
// LogicVariable nodes. A Code node's ordinal is a *fragment* ordinal
// instead — minted program-wide, it distinguishes two literals that share
// a SourceLocation coordinate space (nested literals in different bodies)
// — so (loc, ordinal) stays a unique fragment identity. Absent until
// resolve runs; cloneExpr and cloneDecl preserve it verbatim because
// kernel side tables key on `const Expr *` — a pointer-keyed stamp table
// would die under cloning.
struct ScopeStamp {
  std::uint64_t scope{0};
  std::optional<std::uint64_t> ordinal;
  bool operator==(const ScopeStamp &) const = default;
};

// The §5.6 fragment-table key: a code"…" literal's SourceLocation plus the
// fragment ordinal its ScopeStamp carries (absent for a literal resolve
// never env-walked — a stampScopeOnly'd subtree — where loc alone is the
// key). cloneExpr preserves both fields, so every clone of one literal
// resolves to the original's record.
struct FragmentKey {
  SourceLocation loc{};
  std::optional<std::uint64_t> ordinal;
};
[[nodiscard]] inline bool operator<(const FragmentKey &left,
                                    const FragmentKey &right) {
  return std::tie(left.loc.line, left.loc.column, left.loc.offset,
                  left.ordinal) < std::tie(right.loc.line, right.loc.column,
                                           right.loc.offset, right.ordinal);
}

// Fixed-role optional expressions avoid positional sentinels for scope,
// recipients, deadline, guard and recovery in actions. Ordinary operands are
// ordered in children; record names are parallel to their value children.
struct Expr {
  ExprKind kind{ExprKind::Unit};
  std::string text;
  SourceLocation loc{};
  std::vector<ExprPtr> children;
  std::vector<std::string> names;
  std::optional<Type> annotation;
  ExprPtr scope;
  ExprPtr recipients;
  ExprPtr deadline;
  ExprPtr guard;
  ExprPtr recovery;
  std::optional<std::string> binding;
  std::optional<ScopeStamp> stamp;
};

/// Whether @p expr is the call a shape or dimension literal is written as.
[[nodiscard]] inline bool isLiteralCall(const Expr &expr) {
  return expr.kind == ExprKind::Call && !expr.children.empty() &&
         ShapeRoutines::isLocal(expr.children.front()->text);
}
/// Whether there is such a call in @p expr.
[[nodiscard]] inline bool makesLiteral(const Expr &expr) {
  return isLiteralCall(expr) ||
         std::ranges::any_of(expr.children, [](const ExprPtr &child) {
           return child && makesLiteral(*child);
         });
}

struct Parameter {
  std::string name;
  Type type;
  bool key{false};
  SourceLocation loc{};
  // What code calls it, where that is not its name: a handler's head takes the
  // fields of its event by their names, which its body does not know (§6.1).
  // Empty for one that no code names.
  std::optional<std::string> called{};

  [[nodiscard]] const std::string &nameInCode() const {
    return called ? *called : name;
  }
};

// §5.1's CodeBody (design/vagent-metaprogramming.md) — the parsed inner
// text of a code"…" literal, produced by Parser::parseCodeBody. `label`
// is the optional '#'-prefixed user label on the fragment head (§6.7);
// `parameters` the optional 'Ident : Type {,…} |' template signature;
// `body` the fragment expression. Every SourceLocation inside is a
// literal-relative inner offset — the src:m:l:c+o:c convention qualifies
// them with the literal's own loc at report time (code_path's
// innerDiagnostic).
struct CodeBody {
  std::optional<std::string> label;
  std::vector<Parameter> parameters;
  ExprPtr body;
  /// What the body's shape and dimension literals call of std:shape.
  ShapeRoutines literals;
};

struct Contract {
  bool postcondition{false};
  ExprPtr condition;
  SourceLocation loc{};
};

struct GoalClause {
  enum class Kind : std::uint8_t { Succeed, Drop, Holds };
  Kind kind{Kind::Succeed};
  ExprPtr condition;
  SourceLocation loc{};
};

struct PlanArm {
  ExprPtr pattern{nullptr};
  ExprPtr guard{nullptr};
  ExprPtr body{nullptr};
  SourceLocation loc{};
};

enum class DeclKind : std::uint8_t {
  Event,
  Record,
  Predicate,
  Question,
  Capacity,
  Skill,
  Behavior,
  Agent,
  Goal,
  Plan,
  Method,
  Answer,
  Handler,
  Field,
  Uses,
  Install,
  BehaviorUse,
  Belief,
  Lifecycle,
};

enum class GoalKind : std::uint8_t { Achieve, Perform, Maintain };

struct Decl {
  DeclKind kind{DeclKind::Event};
  std::string name;
  SourceLocation loc{};
  std::vector<Parameter> parameters;
  std::optional<Type> result;
  std::vector<std::string> names;
  std::optional<std::string> target;
  std::optional<GoalKind> goalKind;
  std::optional<std::vector<std::string>> planBindings;
  // The plan header's full GoalPattern — a CtorPattern node named for the
  // target goal whose children are the TermPattern arguments
  // (`plan P for G(?x, Some(?y), _)`). Always present on Plan decls; its
  // arity-zero form covers both bare `G` and explicit `G()` — the
  // present-vs-absent `planBindings` list carries that distinction: the
  // checker reads goalPattern children positionally and consults
  // planBindings only to tell `G()` (binds nothing) from bare `G`.
  ExprPtr goalPattern;
  std::vector<Contract> contracts;
  std::vector<GoalClause> goalClauses;
  std::vector<PlanArm> planArms;
  std::vector<Decl> members;
  ExprPtr body;
  ExprPtr guard;
  ExprPtr initializer;
  ExprPtr trigger;
  std::optional<std::string> binding;
  std::optional<std::int64_t> priority;
  ExprPtr deadline;
  bool native{false};
  bool effect{false};
  bool preempts{false};
};

struct Import {
  std::string path;
  std::optional<std::string> alias;
  /// The names it lists, each perhaps `add as plus "Int Int -> Int"`
  /// (vortex/module_signature.hpp).
  std::vector<zigzag::vortex::abi::ImportedName> symbols;
  SourceLocation loc{};
};

struct Program {
  std::optional<std::string> module;
  std::vector<Import> imports;
  std::vector<Decl> declarations;
};

// The type a `var` declares for its place: emptiable when its initializer
// is `none`.
[[nodiscard]] inline std::optional<Type> placeType(const Decl &field) {
  if (!field.result) return std::nullopt;
  if (field.initializer && field.initializer->kind == ExprKind::None)
    return emptiable(*field.result);
  return field.result;
}

} // namespace xanadu::vagent

#endif // COMMON_XANADU_VAGENT_AST_HPP
