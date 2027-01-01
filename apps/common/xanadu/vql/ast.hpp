/**
 * @file ast.hpp
 * @brief Abstract Syntax Tree (AST) node representations for VQL v16.0.
 */
#ifndef COMMON_XANADU_VQL_AST_HPP
#define COMMON_XANADU_VQL_AST_HPP

#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>

#include "common/xanadu/scanner_base.hpp"
#include "common/xanadu/vortex/module_signature.hpp"
#include "common/xanadu/vortex/range_clamp.hpp"
#include "common/xanadu/zigzag/dim_vector.hpp"

namespace xanadu::vql {

/// The `[start, end]` window a VQL step writes. VQL counts from 1 and from -1
/// at the end; the Vortex path cells count from 0 (vortex/range_clamp.hpp), so
/// the two conversions below are the one place the base changes.
struct RangeClamp {
  std::int64_t start{1};
  std::optional<std::int64_t> end{std::nullopt};
};

namespace detail {
/// One written bound as a path cell holds it: a place from 1 becomes one from
/// 0; a place counted from the end, and the 0 the clamp already read as the
/// first, stay.
[[nodiscard]] constexpr std::int64_t toCellBound(const std::int64_t bound) {
  return bound > 0 ? bound - 1 : bound < 0 ? bound : 0;
}
/// One path cell bound as VQL writes it.
[[nodiscard]] constexpr std::int64_t fromCellBound(const std::int64_t bound) {
  return bound >= 0 && bound < std::numeric_limits<std::int64_t>::max()
             ? bound + 1
             : bound;
}
} // namespace detail

/// @p clamp as the 0-based clamp a path cell holds.
[[nodiscard]] constexpr zigzag::vortex::RangeClamp
toCellClamp(const RangeClamp &clamp) {
  return {.start = detail::toCellBound(clamp.start),
          .end   = clamp.end ? std::optional{detail::toCellBound(*clamp.end)}
                             : std::nullopt};
}

/// A path cell's 0-based @p clamp as VQL writes it.
[[nodiscard]] constexpr RangeClamp
fromCellClamp(const zigzag::vortex::RangeClamp &clamp) {
  return {.start = detail::fromCellBound(clamp.start),
          .end   = clamp.end ? std::optional{detail::fromCellBound(*clamp.end)}
                             : std::nullopt};
}

// -- Enums -------------------------------------------------------------------

enum class Placement : std::uint8_t {
  Default,
  From,
  Rank,
  Head,
  Tail,
};

enum class YieldMode : std::uint8_t {
  Default, ///< "!new"
  New,     ///< "!new"
  Last,    ///< "!last"
  Both,    ///< "!both"
  Keep,    ///< "!keep" or "!"
};

enum class Repetition : std::uint8_t {
  Once,
  ZeroOrMore, ///< "*"
  OneOrMore,  ///< "+"
  ZeroOrOne,  ///< "?"
};

enum class CompOp : std::uint8_t {
  Equal,
  NotEqual,
  LessThan,
  GreaterThan,
  LessEqual,
  GreaterEqual,
};

enum class AnchorKind : std::uint8_t {
  Home,            ///< "##"
  NamedStore,      ///< "##NAME"
  Root,            ///< "#"
  Cursor,          ///< "^"
  NamedCursor,     ///< "^NAME"
  AllCursors,      ///< "^^"
  AllNamedCursors, ///< "^^NAME"
  Variable,        ///< "$var"
  LiteralCellId,
  Context,        ///< "."
  Create,         ///< "%" or "%VALUE"
  StoreGenerator, ///< "current()", "local(...) ", "topic(...)", etc.
  StoreAnchor,    ///< "##btpk(...)", "##topic(...)", etc.
  Microversion,   ///< "@2a9", "@88"
};

enum class ShapeWildcard : std::uint8_t {
  Everything, ///< "*"
  Nothing,    ///< "!*"
};

// -- Forward Declarations ----------------------------------------------------

struct PathExpression;
struct FunctionInvocation;
struct ActionClause;
struct EffectClause;
struct ShapeLiteral;
struct VersionExpr;
struct PathLambda;
struct RuntimeClosureInvocation;
struct BinaryValueExpr;
struct Statement;
struct ScriptBody;
struct TypeExpr;

// -- Literals and Value Expressions ------------------------------------------

struct ScalarLiteral {
  std::variant<std::string, double, std::int64_t, bool> value;
};

struct VersionExpr {
  enum class Op : std::uint8_t {
    Literal,  ///< raw microversion string
    Variable, ///< $var
    Next,     ///< + 1
    Parent,   ///< - 1
    Branch,   ///< / "branch"
    Range,    ///< ..
  };
  Op op{Op::Literal};
  std::string versionStr;
  std::shared_ptr<VersionExpr> left{nullptr};
  std::shared_ptr<VersionExpr> right{nullptr};
  std::int64_t stepOffset{0};
  std::string branchName;
};

struct VersionPin {
  std::vector<VersionExpr> versions;
  bool isRange{false}; ///< whether specified with ".."
};

struct BooleanExpr;

struct ValueExpr {
  std::variant<std::shared_ptr<PathExpression>, ScalarLiteral,
               std::string /*VariableRef*/, std::shared_ptr<FunctionInvocation>,
               std::shared_ptr<RuntimeClosureInvocation>,
               std::shared_ptr<ShapeLiteral>, std::shared_ptr<VersionExpr>,
               std::shared_ptr<PathLambda>, std::shared_ptr<BooleanExpr>,
               std::shared_ptr<BinaryValueExpr>>
      kind;
};

struct BinaryValueExpr {
  std::shared_ptr<ValueExpr> left;
  std::shared_ptr<ValueExpr> right;
};

struct FunctionInvocation {
  std::string name;
  std::vector<ValueExpr> args;
  std::vector<std::string> argNames;
  bool isSliceRead{false};
};

/// A call through a first-class runtime closure value. The callee is an
/// ordinary expression so bounded walkers can validate it before lowering.
struct RuntimeClosureInvocation {
  ValueExpr callee;
  std::vector<ValueExpr> args;
  std::vector<std::string> argNames;
};

// -- First-Class Shapes -------------------------------------------------------

struct DimensionShapeRule {
  bool negated{false}; ///< "!"
  bool isBidir{false}; ///< "~"
  zigzag::DimVector direction{zigzag::DimVector::POS};
  std::string dimName;
  std::shared_ptr<ValueExpr> targetValue{nullptr}; ///< optional ": expr"
};

struct DimensionPivotRule {
  std::string fromDim;
  std::string toDim;
};

struct VirtualDimensionDefRule {
  std::string dimName;
  zigzag::DimVector direction{zigzag::DimVector::POS};
  std::shared_ptr<ValueExpr> expr{nullptr};
  /// Set while a shape that names another is expanded: the rule's own cell in
  /// the shape a variable holds, which has what answers it.
  std::optional<zigzag::CellRef> held{};
  /// The rule was written in a scope that is not the one it is read in, and
  /// nothing kept what its variables were there.
  bool detached{false};
};

/// `+d.x ?: expr`: links the value to the subject only where the subject has
/// no edge on that signed dimension. A rule of its own and not a flag on
/// DimensionShapeRule, so a consumer that has not learned it reaches its
/// "supports only wildcard and dimension rules" refusal instead of reading a
/// default as a set and overwriting.
struct DimensionDefaultRule {
  std::string dimName;
  zigzag::DimVector direction{zigzag::DimVector::POS};
  std::shared_ptr<ValueExpr> expr{nullptr};
};

struct ShapeRule {
  std::variant<ShapeWildcard, std::string /*VariableRef $shape*/,
               std::shared_ptr<FunctionInvocation>, DimensionShapeRule,
               DimensionPivotRule, VirtualDimensionDefRule,
               std::shared_ptr<ShapeLiteral>, DimensionDefaultRule>
      rule;
};

struct ShapeLiteral {
  std::vector<ShapeRule> rules;
};

// -- Boolean & Predicate Logic -----------------------------------------------

struct ComparisonExpr {
  std::shared_ptr<ValueExpr> left{nullptr};
  CompOp op{CompOp::Equal};
  std::shared_ptr<ValueExpr> right{nullptr};
};

struct PredicateTest {
  std::variant<std::shared_ptr<PathExpression>, bool /*ContextDot*/,
               std::shared_ptr<ValueExpr> /*ExtendedTruthiness*/,
               std::shared_ptr<FunctionInvocation>,
               std::shared_ptr<ShapeLiteral> /*ShapePredicate*/>
      kind;
};

struct BooleanFactor {
  bool negated{false};
  std::variant<ComparisonExpr, PredicateTest> test;
};

struct BooleanTerm {
  std::vector<BooleanFactor> factors; ///< AND conjunction
};

struct BooleanExpr {
  std::vector<BooleanTerm> terms; ///< OR disjunction
};

// -- Path Steps & Creation ----------------------------------------------------

struct CreateValue {
  enum class Kind : std::uint8_t { Empty, Literal, Expression };
  Kind kind{Kind::Empty};
  ScalarLiteral literal; ///< `%3` a number, `%"3"` and `%three` text
  /// A number as the source spells it, for VAgent, whose cells hold texts.
  std::string spelled;
  std::shared_ptr<ValueExpr> expr{nullptr};
};

// -- Anchors & Range Clamps --------------------------------------------------

struct StoreGeneratorCall {
  std::string opName; ///< "current", "local", "topic", "btpk", "citing",
                      ///< "backlinks", "find", "system", "btih", "ledger"
  std::vector<ValueExpr> args;
};

struct StoreAnchor {
  std::string method; ///< "btpk", "topic", etc.
  std::vector<ValueExpr> args;
  std::string sliceName;
  bool derefMaster{false};
};
using StoreAnchorSpec = StoreAnchor;

struct AnchorNode {
  AnchorKind kind{AnchorKind::Home};
  std::string name;
  std::uint64_t cellId{0};
  bool derefMaster{false}; ///< Suffixed with ">"
  std::optional<CreateValue> createValue{std::nullopt};
  std::optional<StoreGeneratorCall> generator{std::nullopt};
  std::optional<StoreAnchorSpec> storeAnchor{std::nullopt};
  std::optional<VersionPin> versionPin{std::nullopt};
  std::string microversionId;
};

struct SignedDimensionStep {
  std::string dimName;
  zigzag::DimVector direction{zigzag::DimVector::POS};
  bool isBidir{false}; ///< "~d.tag"
  Placement placement{Placement::Default};
  std::vector<CreateValue> creates;
};

struct MacroDimensionGroup;

struct GenesisSelector {}; ///< "/##"

struct SliceSelectorStep {
  std::optional<std::string> nameFilter{std::nullopt};
  std::shared_ptr<BooleanExpr> predicateFilter{nullptr};
};

struct DocSelectorStep {
  std::optional<std::string> nameFilter{std::nullopt};
  std::shared_ptr<BooleanExpr> predicateFilter{nullptr};
};

struct PathMorphism {
  enum class Op : std::uint8_t { Arrow, Transclude };
  Op op{Op::Arrow};
  std::string perspective; ///< optional "@persp:"
  /// The `+d.x` / `-d.x` step written before `=>`; absent means d.content.
  std::optional<SignedDimensionStep> dimension;
  std::vector<ValueExpr> targets; ///< Sprout list or single ValueExpr
  bool isSproutList{false};
};

struct DimensionPivotStep {
  std::string fromDim;
  std::string toDim;
};

struct VirtualDimensionStep {
  SignedDimensionStep dimStep;
  ValueExpr expr;
};

struct PathStep;

struct RootSelectorStep {
  enum class Kind : std::uint8_t {
    Genesis,
    RootMetacells,
    ActiveCursor,
    AllCursors,
    NamedCursor,
    AllNamedCursors,
  };
  Kind kind{Kind::Genesis};
  std::string name;
};

struct PerspectiveStep {
  std::string perspective;
  std::shared_ptr<PathStep> targetStep{nullptr};
};

using StepSelector =
    std::variant<SignedDimensionStep, std::shared_ptr<MacroDimensionGroup>,
                 FunctionInvocation, GenesisSelector, SliceSelectorStep,
                 DocSelectorStep, PathMorphism, DimensionPivotStep,
                 VirtualDimensionStep, RootSelectorStep, PerspectiveStep,
                 std::shared_ptr<PathLambda>,
                 std::shared_ptr<RuntimeClosureInvocation>>;

struct PathStep {
  StepSelector selector;
  bool derefMaster{false}; ///< Suffixed with ">"
  std::vector<BooleanExpr> predicates;
  std::vector<ShapeLiteral> shapePredicates; ///< "[{ ... }]"
  std::optional<ShapeLiteral>
      projectionAfter; ///< Applied before the next step.
  std::optional<RangeClamp> rangeClamp{std::nullopt};
  std::optional<VersionPin> versionPin{std::nullopt};
  YieldMode yieldMode{YieldMode::Default};
  // Internal lexical capture; nested AST nodes are read-only after parsing.
  // Executable export lowers this body to instructions, never serializes it.
  std::shared_ptr<const std::vector<PathStep>> capturedFunctor;
};

struct MacroDimensionGroup {
  std::vector<PathStep> steps;
  Repetition repetition{Repetition::Once};
};

struct CloneOperand {
  std::shared_ptr<PathExpression> path{nullptr};
  std::optional<CreateValue> bareCreate{std::nullopt};
};

struct CloneTail {
  std::vector<CloneOperand> operands;
};

struct PathExpression {
  AnchorNode anchor{};
  /// `/+d.parent` with no anchor: a PartialPathFunctor (§4.12.3). Evaluated
  /// in place it reads from the context, as it always did; bound by `let` or
  /// passed as an argument it is kept as steps and applied later.
  bool isFunctor{false};
  /// A bare named or runtime-closure invocation at the path root. This keeps
  /// its one-shot call control distinct from an explicitly rooted context walk.
  bool isInvocationRoot{false};
  /// No anchor is written, as in `d.child` and unlike `./d.child`.
  bool implicitContext{false};
  /// `#[...]`: predicates on the anchor's own cells, before any step.
  std::vector<BooleanExpr> anchorPredicates;
  std::optional<ShapeLiteral>
      anchorProjection; ///< Applied before the first step.
  std::vector<PathStep> steps;
  std::optional<ShapeLiteral> shapeProjection{std::nullopt}; ///< "$path{ ... }"
  std::optional<CloneTail> cloneTail{std::nullopt};
};

// -- FLWOR & Action Clauses --------------------------------------------------

struct FieldWeave {
  std::vector<PathStep> steps;
};

struct ReturnValue {
  ValueExpr expression;
};

struct ReturnItem {
  std::variant<PathExpression, FieldWeave, ReturnValue> item;
};

struct ReturnClause {
  std::vector<ReturnItem> items;
};

/// One field of a shape contract: `+d.fps: $fps: Int := 60`. Every part
/// after the dimension is optional, so the same field serves a pure contract
/// (`+d.fps: Int`), a pure binding (`+d.fps: $fps`) and both (§4.12.2).
struct DestructureField {
  bool isContext{false}; ///< "."
  std::string dimName;   ///< e.g. "d.tag"
  zigzag::DimVector direction{zigzag::DimVector::POS};
  bool isBidir{false};
  std::string varName;                     ///< "$t"; empty binds nothing
  std::shared_ptr<TypeExpr> type{nullptr}; ///< ": String"
  std::shared_ptr<ValueExpr> defaultValue{nullptr}; ///< `:= "note"`
};

struct DestructurePattern {
  std::vector<DestructureField> fields;
};

// -- Gradual Structural Types (§4.12.1) --------------------------------------

struct BasicType {
  enum class Kind : std::uint8_t {
    Cell,
    Dim,
    Store,
    Slice,
    Version,
    Int,
    Float,
    String,
    Bool,
    Any,
    Contextual, ///< a ContextualTypeIdent; `name` holds it
  };
  Kind kind{Kind::Any};
  std::string name;
};

/// `Stream<T>`, or a contextual identifier applied to arguments.
struct GenericType {
  std::string name;
  std::vector<std::shared_ptr<TypeExpr>> args;
};

/// `{ +d.title: String, ... }`: a cell carrying these dimensions. Its fields
/// are destructure fields, which is what lets a contract bind (Mode 4).
struct ShapeType {
  DestructurePattern pattern;
};

struct PrimaryType {
  std::variant<BasicType, GenericType, ShapeType,
               std::shared_ptr<TypeExpr> /*ParenType*/>
      kind;
  /// `Cell { ... }`: a basic or generic type refined by a shape.
  std::optional<ShapeType> refinement{std::nullopt};
  bool isOptional{false}; ///< "?": absence is also accepted
};

struct UnionType {
  std::vector<PrimaryType> members; ///< separated by "|"
};

struct TypeExpr {
  UnionType unionType;
};

struct ForClause {
  std::string varName;
  std::optional<DestructurePattern> destructurePattern{std::nullopt};
  PathExpression inPath{};
};

struct LetClause {
  std::string varName;
  std::variant<PathExpression, ValueExpr> target;
};

struct EffectItem {
  std::variant<LetClause, PathExpression,
               std::pair<ForClause, std::shared_ptr<EffectClause>>>
      item;
};

struct EffectClause {
  std::vector<EffectItem> items;
};

struct ConditionalClause {
  BooleanExpr condition{};
  std::shared_ptr<ActionClause> thenClause{nullptr};
  std::shared_ptr<ActionClause> elseClause{nullptr};
};

struct ActionClause {
  std::variant<ReturnClause, EffectClause, ConditionalClause> clause;
};

struct WhereClause {
  BooleanExpr condition{};
};

struct ExecutionBlock {
  std::vector<std::variant<ForClause, LetClause>> bindings;
  std::optional<WhereClause> where{std::nullopt};
  ActionClause action{};
};

struct WatchStatement {
  PathExpression targetPath;
  std::optional<std::string> asVar{std::nullopt};
  std::optional<DestructurePattern> asPattern{std::nullopt};
  std::optional<VersionExpr> sinceVersion{std::nullopt};
  std::optional<BooleanExpr> untilCondition{std::nullopt};
  std::shared_ptr<ScriptBody> body{nullptr};
};

struct PerspectiveBlock {
  std::string perspectiveName;
  /// The name was written as `$variable`, so perspectiveName is the
  /// variable's name and not a perspective's.
  bool perspectiveIsVariable{false};
  std::shared_ptr<ScriptBody> body{nullptr};
};

struct MountDeclaration {
  StoreAnchor storeAnchor;
  std::string dimName;
  zigzag::DimVector direction{zigzag::DimVector::POS};
};

struct UnmountDeclaration {
  std::string dimName;
  zigzag::DimVector direction{zigzag::DimVector::POS};
};

using NamespaceDeclaration = std::variant<MountDeclaration, UnmountDeclaration>;

struct WeaveStatement {
  EffectClause effect;
};

struct Statement : std::variant<ExecutionBlock, WatchStatement, WeaveStatement,
                                PerspectiveBlock, PathExpression> {
  using variant::variant;
};

struct ScriptBody {
  std::vector<Statement> statements;
};

struct LambdaParam {
  std::variant<std::string /*$var*/, bool /*ContextDot*/, DestructurePattern>
      target;
  std::shared_ptr<TypeExpr> type{nullptr}; ///< "$p: Cell { ... }"
  std::shared_ptr<ValueExpr> defaultValue{nullptr};
  bool isVariadic{false};
  /// `$x: lazy Int`: the actual is evaluated when the body first looks at it.
  bool isLazy{false};
};

struct PathLambda {
  std::vector<LambdaParam> params;
  std::variant<std::shared_ptr<ValueExpr>, std::shared_ptr<ScriptBody>> body;
};

/// The two callbacks of `lens(get:, put:)`. They are syntax kept by the
/// compiler, never data the VM reads: each is compiled at the step that
/// applies the lens, so binding one runs neither (put is absent for a
/// get-only lens).
struct LensPair {
  std::shared_ptr<const PathLambda> get;
  std::shared_ptr<const PathLambda> put;
};

/// What a cell stands for in the compile-time table (decision D4 of the VM
/// restoration): an expanded shape or a lens pair. Both are syntax the compiler
/// resolves while lowering, so one table, one lifetime rule and one session
/// persistence serve them. This is a deliberate exception to "cells and
/// dimensions, not side tables"; moving shapes and lenses into cells is a later
/// card.
///
/// A view is not in the table: it is cells, its computed rules too
/// (view_cells.hpp).
using CompiledHandle      = std::variant<ShapeLiteral, LensPair>;
using CompiledHandleTable = std::unordered_map<zigzag::CellRef, CompiledHandle>;

struct DefDeclaration {
  enum class Effect : std::uint8_t { Inferred, Pure, Weave };
  Effect effect{Effect::Inferred};
  std::string name;
  std::vector<LambdaParam> params;
  std::shared_ptr<TypeExpr> returnType{nullptr}; ///< "): Int :="
  std::variant<std::shared_ptr<ValueExpr>, std::shared_ptr<ScriptBody>> body;
};

/// `import "path" (name, ...);` (OAF-23 step 2): each name is an export of
/// the module current at the path, a Routine or Generator, called as a def
/// is. The list is never empty: a query names what it calls. A name may be
/// written `add as plus "Int Int -> Int"` (vortex/module_signature.hpp).
struct ImportDeclaration {
  std::string modulePath;
  std::vector<zigzag::vortex::abi::ImportedName> names;
  ::xanadu::SourceLocation loc{};
};

struct QueryExpression {
  std::vector<ImportDeclaration> imports;
  std::vector<DefDeclaration> defs;
  std::vector<MountDeclaration> mounts;
  std::vector<NamespaceDeclaration> namespaceDeclarations;
  ScriptBody body;
  std::variant<ExecutionBlock, PathExpression> expr;
};

} // namespace xanadu::vql

#endif // COMMON_XANADU_VQL_AST_HPP
