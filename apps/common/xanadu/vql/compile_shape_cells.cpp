// V5, the data half: a shape value's rules as cells (shape_cells.hpp).
//
// The compile-time table still holds the expanded ShapeLiteral and still feeds
// the static lowering (compile_shape_predicate.cpp, compile_semantic_shape.cpp
// and compile_projection.cpp), so a program built from a known shape is the
// one it always was. The cells are written beside it, for a reader that has
// only the handle: a stored shape, a result, a value that crossed a query.
#include "common/xanadu/vortex/shape_apply.hpp"
#include "common/xanadu/vortex/shape_project.hpp"
#include "common/xanadu/vql/compiler.hpp"
#include "common/xanadu/vql/path_syntax.hpp"

#include <algorithm>
#include <bit>
#include <format>
#include <stdexcept>
#include <variant>

namespace xanadu::vql {
using zigzag::CellRef;
using zigzag::vortex::OpcodeKind;

namespace {

[[noreturn]] void refuseTarget(const std::string &message) {
  throw QueryRefusal(QueryErrorCategory::Unsupported, message);
}

std::string bareName(const std::string &spelled) {
  return spelled.starts_with('$') ? spelled.substr(1) : spelled;
}

bool relativeToSubject(const ValueExpr &value);

bool relativeToSubject(const PathExpression &path) {
  // A partial path is applied to whatever it is given, so it is the subject's
  // by construction.
  if (path.isFunctor || path.anchor.kind == AnchorKind::Context) return true;
  for (const PathStep &step : path.steps)
    if (const auto *call = std::get_if<FunctionInvocation>(&step.selector))
      for (const ValueExpr &argument : call->args)
        if (relativeToSubject(argument)) return true;
  return false;
}

bool relativeToSubject(const FunctionInvocation &call) {
  for (const ValueExpr &argument : call.args)
    if (relativeToSubject(argument)) return true;
  return false;
}

bool relativeToSubject(const BooleanExpr &condition) {
  for (const BooleanTerm &term : condition.terms)
    for (const BooleanFactor &factor : term.factors) {
      if (const auto *comparison = std::get_if<ComparisonExpr>(&factor.test)) {
        if ((comparison->left && relativeToSubject(*comparison->left)) ||
            (comparison->right && relativeToSubject(*comparison->right)))
          return true;
        continue;
      }
      const auto &test = std::get<PredicateTest>(factor.test);
      if (const auto *dot = std::get_if<bool>(&test.kind)) {
        if (*dot) return true;
      } else if (const auto *path =
                     std::get_if<std::shared_ptr<PathExpression>>(&test.kind)) {
        if (*path && relativeToSubject(**path)) return true;
      } else if (const auto *value =
                     std::get_if<std::shared_ptr<ValueExpr>>(&test.kind)) {
        if (*value && relativeToSubject(**value)) return true;
      } else if (const auto *call =
                     std::get_if<std::shared_ptr<FunctionInvocation>>(
                         &test.kind)) {
        if (*call && relativeToSubject(**call)) return true;
      }
    }
  return false;
}

bool relativeToSubject(const ValueExpr &value) {
  if (const auto *path =
          std::get_if<std::shared_ptr<PathExpression>>(&value.kind))
    return *path && relativeToSubject(**path);
  if (const auto *call =
          std::get_if<std::shared_ptr<FunctionInvocation>>(&value.kind))
    return *call && relativeToSubject(**call);
  if (const auto *binary =
          std::get_if<std::shared_ptr<BinaryValueExpr>>(&value.kind))
    return *binary && (*binary)->left && (*binary)->right &&
           (relativeToSubject(*(*binary)->left) ||
            relativeToSubject(*(*binary)->right));
  if (const auto *boolean =
          std::get_if<std::shared_ptr<BooleanExpr>>(&value.kind))
    return *boolean && relativeToSubject(**boolean);
  return false;
}

/// One rule as cells. The rule cell's text is never empty because DimByName
/// refuses an empty name.
CellRef mintRule(zigzag::ArenaManifold &arena, const ShapeDimensions &dims,
                 const std::string &dimension, const bool negated,
                 const bool bidirectional, const zigzag::DimVector direction) {
  const CellRef rule = arena.makeCell(dimension);
  zigzag::expectWritten(
      arena.link(rule, dims.neg, false, arena.makeScalarCell(negated)));
  zigzag::expectWritten(
      arena.link(rule, dims.bidir, false, arena.makeScalarCell(bidirectional)));
  zigzag::expectWritten(
      arena.link(rule, dims.dir, false,
                 arena.makeScalarCell(
                     static_cast<std::int64_t>(zigzag::toSign(direction)))));
  return rule;
}

/// The kind goes on last: whether a dimension rule is a nested one is known
/// only once its target has been looked at.
void linkKind(zigzag::ArenaManifold &arena, const ShapeDimensions &dims,
              const CellRef rule, const std::string_view kind) {
  zigzag::expectWritten(
      arena.link(rule, dims.kind, false, arena.makeCell(std::string{kind})));
}

bool plainShape(const ShapeLiteral &shape);

/// A target whose cells are decided by the text alone: no target, a literal,
/// or a nested shape that is itself plain. A name is not: it is read from the
/// scope the shape is made in (a bound scalar is captured at run time, a bound
/// handle is nested, an unbound one is a binder), and any other expression is
/// evaluated by the program.
bool plainTarget(const std::shared_ptr<ValueExpr> &target) {
  if (!target) return true;
  if (std::holds_alternative<ScalarLiteral>(target->kind)) return true;
  if (const auto *inner =
          std::get_if<std::shared_ptr<ShapeLiteral>>(&target->kind))
    return *inner && plainShape(**inner);
  return false;
}

/// True when a shape's cells follow from its text alone, so that two equal
/// ones are the same cells. A computed rule is out: its expression is not in
/// the cells but in the compile-time table, which a hit would answer with the
/// earlier query's. A name or a call is out for the reason plainTarget gives.
bool plainShape(const ShapeLiteral &shape) {
  return std::ranges::all_of(shape.rules, [](const ShapeRule &entry) {
    if (std::holds_alternative<ShapeWildcard>(entry.rule) ||
        std::holds_alternative<DimensionPivotRule>(entry.rule))
      return true;
    if (const auto *spec = std::get_if<DimensionShapeRule>(&entry.rule))
      return plainTarget(spec->targetValue);
    // A default's cells follow from its text only when the value is a literal;
    // an expression is evaluated where the shape is made.
    if (const auto *fallback = std::get_if<DimensionDefaultRule>(&entry.rule))
      return fallback->expr &&
             std::holds_alternative<ScalarLiteral>(fallback->expr->kind);
    return false;
  });
}

bool sameScalar(const ScalarLiteral &left, const ScalarLiteral &right) {
  if (left.value.index() != right.value.index()) return false;
  // Bits, not ==: 0.0 and -0.0 compare equal and are two different values to
  // the cell that holds them, and a NaN is never equal to itself.
  if (const auto *real = std::get_if<double>(&left.value))
    return std::bit_cast<std::uint64_t>(*real) ==
           std::bit_cast<std::uint64_t>(std::get<double>(right.value));
  return left.value == right.value;
}

/// Rules in @p shape and in every shape nested in it: what writing them as
/// cells would charge against the ceiling.
std::size_t ruleCount(const ShapeLiteral &shape) {
  std::size_t count = shape.rules.size();
  for (const ShapeRule &entry : shape.rules)
    if (const auto *spec = std::get_if<DimensionShapeRule>(&entry.rule))
      if (spec->targetValue)
        if (const auto *inner = std::get_if<std::shared_ptr<ShapeLiteral>>(
                &spec->targetValue->kind);
            inner && *inner)
          count += ruleCount(**inner);
  return count;
}

/// How many shapes deep @p shape nests below itself: what fillShapeCells
/// would reach as its depth.
std::size_t nestingLevels(const ShapeLiteral &shape) {
  std::size_t deepest = 0;
  for (const ShapeRule &entry : shape.rules)
    if (const auto *spec = std::get_if<DimensionShapeRule>(&entry.rule))
      if (spec->targetValue)
        if (const auto *inner = std::get_if<std::shared_ptr<ShapeLiteral>>(
                &spec->targetValue->kind);
            inner && *inner)
          deepest = std::max(deepest, 1 + nestingLevels(**inner));
  return deepest;
}

/// True when @p shape, or a shape nested in one of its targets, has a computed
/// rule.
bool hasComputedRule(const ShapeLiteral &shape) {
  return std::ranges::any_of(shape.rules, [](const ShapeRule &entry) {
    if (std::holds_alternative<VirtualDimensionDefRule>(entry.rule))
      return true;
    // A default's expression was evaluated where the shape was made, as a
    // computed rule's was; only a literal's value is the table's own.
    if (const auto *fallback = std::get_if<DimensionDefaultRule>(&entry.rule))
      return fallback->expr &&
             !std::holds_alternative<ScalarLiteral>(fallback->expr->kind);
    const auto *spec = std::get_if<DimensionShapeRule>(&entry.rule);
    if (!spec || !spec->targetValue) return false;
    const auto *inner =
        std::get_if<std::shared_ptr<ShapeLiteral>>(&spec->targetValue->kind);
    return inner && *inner && hasComputedRule(**inner);
  });
}

/// Equality of two plain shapes (plainShape holds for both).
bool sameShape(const ShapeLiteral &left, const ShapeLiteral &right) {
  const auto sameTarget = [](const std::shared_ptr<ValueExpr> &one,
                             const std::shared_ptr<ValueExpr> &other) {
    if (!one || !other) return !one && !other;
    if (const auto *scalar = std::get_if<ScalarLiteral>(&one->kind)) {
      const auto *peer = std::get_if<ScalarLiteral>(&other->kind);
      return peer && sameScalar(*scalar, *peer);
    }
    const auto *inner = std::get_if<std::shared_ptr<ShapeLiteral>>(&one->kind);
    const auto *peer = std::get_if<std::shared_ptr<ShapeLiteral>>(&other->kind);
    return inner && peer && *inner && *peer && sameShape(**inner, **peer);
  };
  return std::ranges::equal(
      left.rules, right.rules, [&](const ShapeRule &one, const ShapeRule &two) {
        if (one.rule.index() != two.rule.index()) return false;
        if (const auto *wildcard = std::get_if<ShapeWildcard>(&one.rule))
          return *wildcard == std::get<ShapeWildcard>(two.rule);
        if (const auto *pivot = std::get_if<DimensionPivotRule>(&one.rule)) {
          const auto &other = std::get<DimensionPivotRule>(two.rule);
          return pivot->fromDim == other.fromDim && pivot->toDim == other.toDim;
        }
        if (const auto *fallback =
                std::get_if<DimensionDefaultRule>(&one.rule)) {
          const auto &other = std::get<DimensionDefaultRule>(two.rule);
          return fallback->dimName == other.dimName &&
                 fallback->direction == other.direction &&
                 sameTarget(fallback->expr, other.expr);
        }
        const auto &spec  = std::get<DimensionShapeRule>(one.rule);
        const auto &other = std::get<DimensionShapeRule>(two.rule);
        return spec.dimName == other.dimName && spec.negated == other.negated &&
               spec.isBidir == other.isBidir &&
               spec.direction == other.direction &&
               sameTarget(spec.targetValue, other.targetValue);
      });
}

} // namespace

bool VQLCompiler::holdsComputedRule(const CellRef handle) const {
  const auto found = shapeHandles_.find(handle);
  if (found == shapeHandles_.end()) return false;
  const auto *literal = std::get_if<ShapeLiteral>(&found->second);
  return literal && hasComputedRule(*literal);
}

std::optional<CellRef>
VQLCompiler::heldShapeEqualTo(const ShapeLiteral &expanded) const {
  if (!plainShape(expanded)) return std::nullopt;
  const auto dims = findShapeDimensions(core_);
  if (!dims) return std::nullopt;
  const auto &arena = core_.arena();
  std::optional<CellRef> found;
  // The table is the index: it already holds exactly the shapes the session
  // names, so a handle nothing names is never a candidate and no second
  // structure has to be kept in step with it.
  for (const auto &[cell, held] : shapeHandles_) {
    const auto *literal = std::get_if<ShapeLiteral>(&held);
    if (!literal || (found && *found < cell)) continue;
    if (!arena.contains(cell) || !carriesShapeMarker(arena, cell) ||
        lateHandles_.contains(cell) || !plainShape(*literal) ||
        !sameShape(expanded, *literal))
      continue;
    // A witness must be there and must still be the cell's own epoch: a number
    // reused by a later cell is not the shape it names.
    if (staleShapeReason(arena, *dims, cell, shapeLimits_.maxDepth)) continue;
    found = cell;
  }
  return found;
}

CellRef VQLCompiler::registerShape(ShapeLiteral expanded,
                                   const ShapeMint mint) {
  // A shape written again is the shape held: its cells are immutable once
  // written and a plain shape's follow from its text, so a second copy would
  // only be seven more cells per query that nothing reclaims (RECLAIM, R-E).
  // A Binding is a scratch handle for one body's expansion, not a value.
  if (mint == ShapeMint::Value)
    if (const auto held = heldShapeEqualTo(expanded)) return *held;
  auto &arena          = core_.arena();
  const CellRef handle = arena.makeCell();
  // A one-cell closed rank on the marker dimension: a handle is told from a
  // plain cell by the cell itself, at no cost in cells (a rank holds one
  // neighbour a side, so handles could not share an anchor). The dimension is
  // named when the first shape is made.
  const ShapeDimensions dims = ensureShapeDimensions(core_);
  zigzag::expectWritten(
      arena.link(handle, dims.marker, zigzag::DimVector::POS, handle));
  zigzag::vortex::markHandleWhole(core_, handle);
  std::size_t rulesLeft = shapeLimits_.maxRules;
  lateTargetMade_       = false;
  fillShapeCells(handle, expanded, dims, mint, 0, rulesLeft);
  if (lateTargetMade_) lateHandles_.insert(handle);
  shapeHandles_.emplace(handle, std::move(expanded));
  return handle;
}

void VQLCompiler::fillShapeCells(const CellRef shape,
                                 const ShapeLiteral &expanded,
                                 const ShapeDimensions &dims,
                                 const ShapeMint mint, const std::size_t depth,
                                 std::size_t &rulesLeft) {
  if (depth > shapeLimits_.maxDepth)
    refuseTarget(std::format("VQL shape value exceeds maximum nesting depth {}",
                             shapeLimits_.maxDepth));
  auto &arena = core_.arena();
  const std::string none{viewNoDimensionName};
  CellRef previous = shape;
  for (const ShapeRule &entry : expanded.rules) {
    if (rulesLeft == 0)
      refuseTarget(std::format("VQL shape value exceeds maximum size {} rules",
                               shapeLimits_.maxRules));
    --rulesLeft;
    CellRef rule{};
    if (const auto *wildcard = std::get_if<ShapeWildcard>(&entry.rule)) {
      rule = mintRule(arena, dims, none, *wildcard == ShapeWildcard::Nothing,
                      false, zigzag::DimVector::POS);
      linkKind(arena, dims, rule, shapeKindWildcard);
    } else if (const auto *spec =
                   std::get_if<DimensionShapeRule>(&entry.rule)) {
      rule = mintRule(arena, dims, spec->dimName, spec->negated, spec->isBidir,
                      spec->direction);
      // Named in the core now, minted if need be: a rule made before its
      // dimension exists must still see links written along it later, as the
      // search by text it replaces did.
      writeDimensionEdge(arena, dims.dim, rule,
                         resolveDimension(spec->dimName));
      const bool nested =
          captureShapeTarget(rule, *spec, dims, mint, depth, rulesLeft);
      linkKind(arena, dims, rule, nested ? shapeKindNested : shapeKindDim);
    } else if (const auto *pivot =
                   std::get_if<DimensionPivotRule>(&entry.rule)) {
      rule = mintRule(arena, dims, pivot->fromDim, false, false,
                      zigzag::DimVector::POS);
      linkKind(arena, dims, rule, viewKindPivot);
      writeDimensionEdge(arena, dims.dim, rule,
                         resolveDimension(pivot->fromDim));
      // The dimension it goes to has a cell and an edge of its own.
      const CellRef to = arena.makeCell(pivot->toDim);
      writeDimensionEdge(arena, dims.dim, to, resolveDimension(pivot->toDim));
      zigzag::expectWritten(arena.link(rule, dims.to, false, to));
    } else if (const auto *fallback =
                   std::get_if<DimensionDefaultRule>(&entry.rule)) {
      rule = mintRule(arena, dims, fallback->dimName, false, false,
                      fallback->direction);
      writeDimensionEdge(arena, dims.dim, rule,
                         resolveDimension(fallback->dimName));
      captureDefaultRule(rule, *fallback, dims, mint);
      linkKind(arena, dims, rule, shapeKindDefault);
    } else if (const auto *computed =
                   std::get_if<VirtualDimensionDefRule>(&entry.rule)) {
      rule = mintRule(arena, dims, computed->dimName, false, false,
                      computed->direction);
      writeDimensionEdge(arena, dims.dim, rule,
                         resolveDimension(computed->dimName));
      linkKind(arena, dims, rule, viewKindComputed);
      answerComputedRule(rule, *computed, dims, mint);
    } else {
      throw std::invalid_argument(
          "a shape's rules are expanded before they are written as cells");
    }
    zigzag::expectWritten(arena.link(previous, dims.rule, false, rule));
    previous = rule;
  }
  recordShapeWitness(arena, dims, shape);
}

CellRef VQLCompiler::scalarCell(const ScalarLiteral &literal) {
  return std::visit(
      [&](const auto &value) -> CellRef {
        if constexpr (std::same_as<std::remove_cvref_t<decltype(value)>,
                                   std::string>)
          return core_.arena().makeCell(value);
        else
          return core_.arena().makeScalarCell(value);
      },
      literal.value);
}

void VQLCompiler::answerComputedRule(const CellRef rule,
                                     const VirtualDimensionDefRule &computed,
                                     const ShapeDimensions &dims,
                                     const ShapeMint mint) {
  const auto *literal = computed.expr
                            ? std::get_if<ScalarLiteral>(&computed.expr->kind)
                            : nullptr;
  // Also one of a shape a variable holds: a literal has nothing to look up.
  if (literal) {
    zigzag::expectWritten(
        core_.arena().link(rule, dims.target, false, scalarCell(*literal)));
    answeredRules_.insert(rule);
    return;
  }
  // A view is given what else answers its rules where it is made (bind), and a
  // scratch handle for one body's expansion evaluates nothing.
  if (mint != ShapeMint::Value) return;
  if (!computed.held && capturesByValue(computed, mint)) {
    // Closed, so its value is the same for every cell and is read once, here:
    // a reader of the rule then takes it for one with a value.
    emitShapeTargetCapture(rule,
                           DimensionShapeRule{.direction   = computed.direction,
                                              .dimName     = computed.dimName,
                                              .targetValue = computed.expr},
                           dims, TargetCapture::Computed);
    answeredRules_.insert(rule);
    return;
  }
  // Reads the cell it is asked for, so a function answers it, with the
  // variables it uses as they are now. One cell is the shape for every turn of
  // a loop or call of a body, which would each write a function of their own:
  // there it is left to the view that is made of it.
  if (compilingFrameDefinition_ || !activeCalls_.empty() || loopDepth_ > 0)
    return;
  callShapeFrame(&ShapeFrames::answeredBy, "#SHAPE_FUNCTION",
                 std::array{rule, computedAnswer(computed)}, {});
  answeredRules_.insert(rule);
}

bool VQLCompiler::ruleIsAnswered(const CellRef rule) const {
  if (answeredRules_.contains(rule)) return true;
  const auto dims = findShapeDimensions(core_);
  if (!dims) return false;
  const auto &arena = core_.arena();
  return arena.linked(rule, dims->fn, zigzag::DimVector::POS) ||
         arena.linked(rule, dims->target, zigzag::DimVector::POS);
}

bool VQLCompiler::captureShapeTarget(const CellRef rule,
                                     const DimensionShapeRule &spec,
                                     const ShapeDimensions &dims,
                                     const ShapeMint mint,
                                     const std::size_t depth,
                                     std::size_t &rulesLeft) {
  if (!spec.targetValue) return false;
  auto &arena             = core_.arena();
  const ValueExpr &target = *spec.targetValue;
  const auto nest         = [&](const ShapeLiteral &inner) {
    const CellRef nested = arena.makeCell();
    fillShapeCells(nested, inner, dims, mint, depth + 1, rulesLeft);
    zigzag::expectWritten(arena.link(rule, dims.nested, false, nested));
  };

  if (const auto *literal = std::get_if<ScalarLiteral>(&target.kind)) {
    // A fresh scalar per shape, so a consumer that links a copy to each
    // subject never takes a cell some other shape holds.
    const CellRef scalar = scalarCell(*literal);
    zigzag::expectWritten(arena.link(rule, dims.target, false, scalar));
    return false;
  }
  if (const auto *inner =
          std::get_if<std::shared_ptr<ShapeLiteral>>(&target.kind)) {
    if (*inner) nest(expandShape(**inner));
    return true;
  }
  if (std::holds_alternative<std::shared_ptr<PathLambda>>(target.kind) ||
      std::holds_alternative<std::shared_ptr<RuntimeClosureInvocation>>(
          target.kind))
    refuseTarget("VQL shape rule '" + spec.dimName +
                 "' has a closure as its target: a shape value holds data, and "
                 "a closure is code (only a closed functor path, d.vortex.via, "
                 "is data)");
  if (const auto *path =
          std::get_if<std::shared_ptr<PathExpression>>(&target.kind);
      path && *path && (*path)->isFunctor) {
    const auto steps = classifyFunctorPath(**path);
    if (!steps)
      refuseTarget("VQL shape rule '" + spec.dimName + "' has a path target " +
                   "that is not a closed functor: " + steps.error().message);
    if (mint == ShapeMint::Binding) return false;
    linkPathTarget(rule, spec, dims, *steps);
    return false;
  }
  if (const auto *spelled = std::get_if<std::string>(&target.kind)) {
    const std::string name = bareName(*spelled);
    if (const auto functor = functorBindings_.find(name);
        functor != functorBindings_.end()) {
      if (mint == ShapeMint::Binding) return false;
      const auto steps = classifyFunctorSteps(functor->second);
      if (!steps)
        refuseTarget(
            "VQL shape rule '" + spec.dimName + "' names $" + name +
            ", a path functor that is not closed: " + steps.error().message);
      linkPathTarget(rule, spec, dims, *steps);
      return false;
    }
    const bool bound =
        varBindings_.contains(name) || streamBindings_.contains(name);
    if (!bound) {
      // Not a read: the rule binds what it matches to this name.
      // The name is kept as `$name` text on d.vortex.to, which a pivot rule
      // uses for its dimension; the kind tells them apart. That is enough for a
      // plain binder and deliberately no more: a binder that needs a pattern,
      // a type or a scope would want cells of its own, so this is the place a
      // richer representation would grow from.
      zigzag::expectWritten(
          arena.link(rule, dims.to, false, arena.makeCell("$" + name)));
      return false;
    }
    const auto holdsPath = [&](const CellRef cell) {
      return handleKindOf(cell) == HandleKind::PathHandle;
    };
    std::vector<CellRef> held;
    if (streamBindings_.contains(name))
      held = streamBindings_.at(name);
    else if (varBindings_.contains(name) && varBindings_.at(name))
      held.push_back(*varBindings_.at(name));
    if (std::ranges::any_of(held, holdsPath)) {
      if (held.size() != 1)
        refuseTarget("VQL shape rule '" + spec.dimName + "' names $" + name +
                     ", which holds a path among other values: a path target "
                     "must be exactly one path");
      if (mint == ShapeMint::Binding) return false;
      linkPathValue(rule, spec, dims, held.front(), name);
      return false;
    }
    if (variableHoldsHandle(name)) {
      // Expanded first, whichever way it is nested: this is what refuses a
      // stale, late, path-bearing or mixed handle by name.
      const ShapeLiteral inner = shapeOfVariable(name);
      if (const auto handle = singleHeldShape(name)) {
        shareHeldShape(rule, *handle, inner, dims, depth, rulesLeft);
      } else {
        nest(inner);
      }
      return true;
    }
  }
  if (relativeToSubject(target))
    refuseTarget(
        "VQL shape rule '" + spec.dimName +
        "' has a target relative to the subject: a shape value has no subject "
        "to read it from when it is made. Write the shape where it is "
        "applied, or use a rootless path (d.vortex.via)");
  if (mint == ShapeMint::Binding) return false;
  emitShapeTargetCapture(rule, spec, dims);
  return false;
}

std::optional<CellRef>
VQLCompiler::singleHeldShape(const std::string &name) const {
  const std::vector<CellRef> *cells = nullptr;
  std::vector<CellRef> one;
  if (const auto found = streamBindings_.find(name);
      found != streamBindings_.end()) {
    cells = &found->second;
  } else if (const auto found = varBindings_.find(name);
             found != varBindings_.end() && found->second) {
    one.push_back(*found->second);
    cells = &one;
  }
  // A stream of several handles concatenates their rules into a shape that no
  // one handle holds, so only that is copied.
  if (!cells || cells->size() != 1) return std::nullopt;
  const CellRef cell = cells->front();
  // A handle made where its consumers re-read the target holds no value for
  // it; the copy takes the expression and reads it where it is consumed here.
  if (handleKindOf(cell) != HandleKind::Shape || lateHandles_.contains(cell))
    return std::nullopt;
  const auto dims = findShapeDimensions(core_);
  if (!dims || !carriesShapeMarker(core_.arena(), cell) ||
      staleShapeReason(core_.arena(), *dims, cell, shapeLimits_.maxDepth))
    return std::nullopt;
  return cell;
}

void VQLCompiler::shareHeldShape(const CellRef rule, const CellRef handle,
                                 const ShapeLiteral &inner,
                                 const ShapeDimensions &dims,
                                 const std::size_t depth,
                                 std::size_t &rulesLeft) {
  // The ceilings are the copy's, so a shape refused when it was copied is
  // refused when it is shared: what changes is the cells, not what is allowed.
  if (depth + 1 + nestingLevels(inner) > shapeLimits_.maxDepth)
    refuseTarget(std::format("VQL shape value exceeds maximum nesting depth {}",
                             shapeLimits_.maxDepth));
  const std::size_t rules = ruleCount(inner);
  if (rules > rulesLeft)
    refuseTarget(std::format("VQL shape value exceeds maximum size {} rules",
                             shapeLimits_.maxRules));
  rulesLeft -= rules;
  linkSharedShape(core_.arena(), dims, rule, handle);
}

void VQLCompiler::linkPathTarget(const CellRef rule,
                                 const DimensionShapeRule &spec,
                                 const ShapeDimensions &dims,
                                 const std::span<const PathStepSpec> steps) {
  // A reference cannot be a link, since a cell has one neighbour a side and a
  // shared path would be stolen from its first rule (§8.10's ruling shares by
  // a box). The rule owns a copy of the steps instead: a mint under the
  // ceiling, covered by the shape's own settle copy-out and witness refresh.
  const auto pathDims = ensurePathDimensions(core_);
  for (const PathStepSpec &step : steps) (void)resolveDimension(step.dimension);
  const auto path = mintPath(core_, pathDims, steps, shapeLimits_.maxPathSteps);
  if (!path)
    refuseTarget("VQL shape rule '" + spec.dimName +
                 "': " + path.error().message);
  zigzag::expectWritten(core_.arena().link(rule, dims.via, false, *path));
}

void VQLCompiler::linkPathValue(const CellRef rule,
                                const DimensionShapeRule &spec,
                                const ShapeDimensions &dims,
                                const CellRef source, const std::string &name) {
  // Specialise time: the handle is read now, so a witness that is wrong or
  // missing is the author's error here and not a later reader's.
  const auto pathDims = ensurePathDimensions(core_);
  if (const auto stale = stalePathReason(core_.arena(), pathDims, source))
    refuseTarget(*stale + " (path value $" + name + " as the target of shape " +
                 "rule '" + spec.dimName + "')");
  const auto steps =
      readPath(core_.arena(), pathDims, source, shapeLimits_.maxPathSteps);
  if (!steps)
    refuseTarget(steps.error().message + " (path value $" + name +
                 " as the target of shape rule '" + spec.dimName + "')");
  linkPathTarget(rule, spec, dims, *steps);
}

bool VQLCompiler::boundAsLambdaHandle(const std::string &name,
                                      const CellRef cell) const {
  if (!compilingFrameDefinition_) return false;
  const auto handles = frameStaticHandles_.find(compilingFrameDefinitionName_);
  if (handles == frameStaticHandles_.end()) return false;
  return std::ranges::any_of(handles->second, [&](const auto &entry) {
    return entry.first == name && entry.second == cell;
  });
}

std::vector<CellRef> VQLCompiler::cellsHeldBy(const std::string &name) const {
  if (const auto found = streamBindings_.find(name);
      found != streamBindings_.end())
    return found->second;
  if (const auto found = varBindings_.find(name);
      found != varBindings_.end() && found->second)
    return {*found->second};
  return {};
}

std::optional<CellRef>
VQLCompiler::runTimeShapeHandle(const std::span<const CellRef> held,
                                const std::string &name) {
  // A shape this compiler has no record of (std:shape made it, or another
  // language) has its cells to speak for it, which the reader tests.
  const bool unrecorded = held.size() == 1 && handleKindOf(held.front()) ==
                                                  HandleKind::UnrecordedShape;
  if (held.empty() ||
      (!unrecorded && std::ranges::any_of(held, [&](const CellRef cell) {
        return handleKindOf(cell) != HandleKind::Shape;
      })))
    return std::nullopt;
  const auto dims = findShapeDimensions(core_);
  if (!dims) return std::nullopt;
  const auto &arena = core_.arena();
  std::vector<CellRef> paths;
  bool shares = false;
  // A computed rule's value is held in the cells only (the table keeps the
  // expression for a dynamic view), so the cells' reader tests it.
  const bool computed = std::ranges::any_of(
      held, [&](const CellRef cell) { return holdsComputedRule(cell); });
  for (const CellRef handle : held) {
    const auto found = viaTargets(arena, *dims, handle, shapeLimits_.maxDepth);
    if (!found) refuseTarget(found.error() + " (shape value '$" + name + "')");
    paths.insert(paths.end(), found->begin(), found->end());
    // A rule that shares another handle names it by its box, which the static
    // table cannot follow (it holds the inner shape as a variable's name, in
    // the scope the handle was made in): only the run-time reader does.
    const auto boxes =
        sharedShapeBoxes(arena, *dims, handle, shapeLimits_.maxDepth);
    if (!boxes) refuseTarget(boxes.error() + " (shape value '$" + name + "')");
    shares = shares || !boxes->empty();
  }
  if (!unrecorded && paths.empty() && !computed &&
      (!shares || held.size() != 1) &&
      !(held.size() == 1 && boundAsLambdaHandle(name, held.front())))
    return std::nullopt;
  if (held.size() != 1)
    refuseTarget("VQL shape value '$" + name +
                 "' is several shapes, one with a path target or a computed "
                 "rule: such a shape is tested as a whole, not combined");

  // Specialise time: what a reader would refuse at run time is refused here,
  // where the author is, naming the shape.
  const CellRef handle = held.front();
  if (const auto stale =
          staleShapeReason(arena, *dims, handle, shapeLimits_.maxDepth))
    refuseTarget(*stale + " (shape value '$" + name + "')");
  const auto late = hasLateRule(arena, *dims, handle, shapeLimits_.maxDepth);
  if (!late) refuseTarget(late.error() + " (shape value '$" + name + "')");
  if (*late || lateHandles_.contains(handle))
    refuseTarget("VQL shape value '$" + name +
                 "' is tested by the run-time reader (it has a path target or "
                 "shares another shape) and has a rule whose target is read "
                 "at each use: the cells hold no value for it");
  const auto pathDims = ensurePathDimensions(core_);
  for (const CellRef path : paths) {
    if (!isPathCell(arena, pathDims, path))
      refuseTarget("VQL shape value '$" + name +
                   "' has a path target that is not a rootless path");
    if (const auto stale = stalePathReason(arena, pathDims, path))
      refuseTarget(*stale + " (path target of shape value '$" + name + "')");
  }
  return handle;
}

std::optional<CellRef>
VQLCompiler::runTimeApplyShapeHandle(const ValueExpr &expression,
                                     const bool projects) {
  const auto *spelled = std::get_if<std::string>(&expression.kind);
  if (!spelled) return std::nullopt;
  const std::string name = bareName(*spelled);
  if (functorBindings_.contains(name)) return std::nullopt;
  const auto held = cellsHeldBy(name);
  // A stream of several handles concatenates their rules into a shape no one
  // handle holds; only the static path expands that, and refuses it by name.
  if (held.size() != 1) return std::nullopt;
  const CellRef handle = held.front();
  const auto dims      = findShapeDimensions(core_);
  if (!dims) return std::nullopt;
  bool optional = false;
  switch (handleKindOf(handle)) {
  case HandleKind::UnrecordedShape:
    break;
  case HandleKind::Shape: {
    // A recorded handle is expanded from the table unless it shares another by
    // a box: the table holds that inner shape only as a variable's name, in a
    // scope this query does not have.
    const auto boxes =
        sharedShapeBoxes(core_.arena(), *dims, handle, shapeLimits_.maxDepth);
    if (!boxes) refuseTarget(boxes.error() + " (shape value '$" + name + "')");
    // A computed rule was evaluated once where the shape was made and its
    // value is in the cells; the table's expression would be read again here.
    const bool plain = boxes->empty() && !holdsComputedRule(handle);
    optional         = plain && boundAsLambdaHandle(name, handle);
    if (plain && !optional) return std::nullopt;
    break;
  }
  default:
    return std::nullopt;
  }
  // Specialise time: the plan is read now, with no budget, so whatever the
  // opcode would refuse when it runs (a stale witness, a nested, pivot,
  // computed or late rule, the clone dimension, and for project any target) is
  // refused here by name.
  const auto pathDims = ensurePathDimensions(core_);
  // A shape the opcode would refuse but the table expands (a pivot, say) is
  // still applied statically when the handle only reaches the body as a
  // lambda's captured variable: the opcode is preferred there, never required.
  if (projects) {
    const auto selection = planShapeProject(core_, *dims, pathDims, handle,
                                            shapeLimits_, [] { return true; });
    if (!selection) {
      if (optional) return std::nullopt;
      refuseTarget(selection.error() + " (shape value '$" + name + "')");
    }
    return handle;
  }
  const auto plan = planShapeApply(core_, *dims, pathDims, handle, shapeLimits_,
                                   [] { return true; });
  if (!plan) {
    if (optional) return std::nullopt;
    refuseTarget(plan.error() + " (shape value '$" + name + "')");
  }
  return handle;
}

CellRef VQLCompiler::emitShapeHolds(const CellRef candidate,
                                    const CellRef handle) {
  const CellRef op = emitOp(OpcodeKind::ShapeHolds, "#SHAPE_HOLDS");
  emitInput(op, candidate);
  // The handle's own cell is the operand, so export relocates it with the rest
  // of the graph; the opcode checks it against the shape's own witness each
  // time it runs.
  emitInput(op, handle);
  emitInputConstant(op, static_cast<std::int64_t>(shapeLimits_.maxRules));
  emitInputConstant(op, static_cast<std::int64_t>(shapeLimits_.maxDepth));
  emitInputConstant(op, static_cast<std::int64_t>(shapeLimits_.maxPathSteps));
  const CellRef result = core_.arena().makeCell();
  emitOutput(op, result);
  return result;
}

bool VQLCompiler::mayBeUnseenShape(const ValueExpr &expression) const {
  if (std::holds_alternative<std::shared_ptr<RuntimeClosureInvocation>>(
          expression.kind))
    return true;
  return (std::holds_alternative<std::string>(expression.kind) ||
          std::holds_alternative<std::shared_ptr<FunctionInvocation>>(
              expression.kind)) &&
         (!importedFunctions_.empty() || compilingFrameDefinition_);
}

CellRef VQLCompiler::emitValueTest(const std::span<const CellRef> value,
                                   const CellRef truth,
                                   const CellRef candidate) {
  const auto dims      = ensureShapeDimensions(core_);
  const CellRef answer = core_.arena().makeCell();
  const auto give      = [&](const CellRef from) {
    const auto copy = emitOp(OpcodeKind::CopyCellRefs, "#VALUE_TEST_ANSWER");
    emitInput(copy, from);
    emitOutput(copy, answer);
  };
  // Whether no shape has been met yet: several are refused by name, as they
  // are where the compiler sees them made.
  const CellRef first = core_.arena().makeCell();
  const auto setFirst = [&](const bool to) {
    const auto op = emitOp(OpcodeKind::And, "#VALUE_FIRST_SHAPE");
    emitInputConstant(op, to);
    emitInputConstant(op, true);
    emitOutput(op, first);
  };
  const auto askWhenShape = [&](const CellRef cell) {
    const CellRef end = mintOpcode(OpcodeKind::Nop, "#VALUE_TESTED");
    const auto probe  = emitOp(OpcodeKind::ProbeLink, "#VALUE_SHAPE_MARKER");
    emitInput(probe, cell);
    emitInput(probe, dims.marker);
    emitInputConstant(probe, std::int64_t{1});
    const CellRef marker = core_.arena().makeCell();
    emitOutput(probe, marker);
    const CellRef marked = emitCellPresence(marker);
    const auto skip = emitOp(OpcodeKind::BranchFalseCell, "#VALUE_NO_SHAPE");
    emitInput(skip, marked);
    emitInput(skip, end);
    const auto one = emitOp(OpcodeKind::Assert, "#VALUE_ONE_SHAPE");
    emitInput(one, first);
    emitInputConstant(one, std::string{"a condition names several shapes; "
                                       "expected one"});
    setFirst(false);
    give(emitShapeHolds(candidate, cell));
    appendOpcode(end);
  };
  give(truth);
  setFirst(true);
  // A call's answer is a stream, which a link is not read from.
  const auto begin = emitOp(OpcodeKind::StreamBegin, "#VALUE_CELLS");
  for (const CellRef cell : value) emitInput(begin, cell);
  const CellRef iterator = core_.arena().makeCell();
  emitOutput(begin, iterator);
  emitIteratorLoop(iterator, askWhenShape);
  return answer;
}

std::optional<CellRef>
VQLCompiler::emitShapeHoldsForRunTimeShape(const std::span<const CellRef> held,
                                           const CellRef candidate,
                                           const std::string &name) {
  const auto handle = runTimeShapeHandle(held, name);
  if (!handle) return std::nullopt;
  return emitShapeHolds(candidate, *handle);
}

bool VQLCompiler::requireClosedDefault(const DimensionDefaultRule &rule,
                                       const ShapeMint mint) {
  const std::string &dim = rule.dimName;
  if (!rule.expr)
    refuseTarget("VQL default shape rule '" + dim + "' has no value");
  const ValueExpr &expr = *rule.expr;
  if (std::holds_alternative<ScalarLiteral>(expr.kind)) return true;
  if (std::holds_alternative<std::shared_ptr<ShapeLiteral>>(expr.kind))
    refuseTarget("VQL default shape rule '" + dim +
                 "' has a shape as its value: a default is one value captured "
                 "where the shape is made, and a nested shape is a pattern");
  if (std::holds_alternative<std::shared_ptr<PathLambda>>(expr.kind) ||
      std::holds_alternative<std::shared_ptr<RuntimeClosureInvocation>>(
          expr.kind))
    refuseTarget("VQL default shape rule '" + dim +
                 "' has a closure as its value: a default is data captured "
                 "once, and a closure is code");
  if (const auto *path =
          std::get_if<std::shared_ptr<PathExpression>>(&expr.kind);
      path && *path && (*path)->isFunctor)
    refuseTarget("VQL default shape rule '" + dim +
                 "' has a path as its value: a default is a value; a path is "
                 "read per subject");
  if (relativeToSubject(expr))
    refuseTarget("VQL default shape rule '" + dim +
                 "' has a value relative to the subject: a default is "
                 "captured where the shape is made, when there is no subject "
                 "to read it from");
  if (mint == ShapeMint::Binding) return false;
  if (const auto *spelled = std::get_if<std::string>(&expr.kind)) {
    const std::string name = bareName(*spelled);
    if (functorBindings_.contains(name))
      refuseTarget("VQL default shape rule '" + dim + "' names $" + name +
                   ", a path: a default is a value; a path is read per "
                   "subject");
    if (!varBindings_.contains(name) && !streamBindings_.contains(name))
      refuseTarget("VQL default shape rule '" + dim + "' names $" + name +
                   ", which is not bound: a default reads a value and never "
                   "binds one");
    const auto held = cellsHeldBy(name);
    if (variableHoldsHandle(name) ||
        std::ranges::any_of(held, [&](const CellRef cell) {
          return handleKindOf(cell) == HandleKind::PathHandle;
        }))
      refuseTarget("VQL default shape rule '" + dim + "' names $" + name +
                   ", which holds a path, shape or view handle and not a "
                   "scalar: a default is captured by value as one scalar");
  }
  // One handle cell serves every call of a body or turn of a loop that makes
  // it, so a value written to it would be overwritten by the next.
  if (compilingFrameDefinition_ || !activeCalls_.empty() || loopDepth_ > 0)
    refuseTarget("VQL default shape rule '" + dim +
                 "' is made in a loop or function body with a value that is "
                 "not a literal: a default is captured once where the shape "
                 "is made, which a body that runs many times cannot do");
  return false;
}

void VQLCompiler::captureDefaultRule(const CellRef rule,
                                     const DimensionDefaultRule &spec,
                                     const ShapeDimensions &dims,
                                     const ShapeMint mint) {
  const bool literal = requireClosedDefault(spec, mint);
  auto &arena        = core_.arena();
  if (literal) {
    // A fresh scalar per shape, as a set's literal is, so a consumer that
    // links a copy to each subject never takes a cell some other shape holds.
    const CellRef scalar = scalarCell(std::get<ScalarLiteral>(spec.expr->kind));
    zigzag::expectWritten(arena.link(rule, dims.target, false, scalar));
    return;
  }
  if (mint == ShapeMint::Binding) return;
  emitShapeTargetCapture(rule,
                         DimensionShapeRule{.direction   = spec.direction,
                                            .dimName     = spec.dimName,
                                            .targetValue = spec.expr},
                         dims, TargetCapture::Default);
}

bool VQLCompiler::capturesByValue(const VirtualDimensionDefRule &rule,
                                  const ShapeMint mint) {
  // A scratch handle for one body's expansion evaluates nothing, as a target
  // is not evaluated for it.
  if (mint == ShapeMint::Binding || !rule.expr) return false;
  const ValueExpr &expr = *rule.expr;
  // A shape is the target of a plain rule, not a value of the cell.
  if (std::holds_alternative<std::shared_ptr<ShapeLiteral>>(expr.kind))
    refuseTarget("VQL computed shape rule '" + rule.dimName +
                 "' has a shape as its value: it answers a value of the cell "
                 "(a shape its neighbour has is written `" +
                 rule.dimName + ": { ... }`)");
  // A function answers for each cell, as it is or as what a call answers.
  if (std::holds_alternative<std::shared_ptr<PathLambda>>(expr.kind) ||
      std::holds_alternative<std::shared_ptr<RuntimeClosureInvocation>>(
          expr.kind) ||
      namesFunction(expr))
    return false;
  // Reads the candidate: there is no candidate to read when the shape is made.
  // It stays a dynamic-view rule, which only a path projection answers.
  if (relativeToSubject(expr)) return false;
  // Made where the one handle cell serves many turns or calls: a value written
  // to it would be overwritten by the next, so no value is captured.
  if (compilingFrameDefinition_ || !activeCalls_.empty() || loopDepth_ > 0)
    return false;
  // `+d.x: $t` binds an unbound name; `:=` only reads, so an unbound name has
  // nothing to read and is not taken for a binder.
  if (const auto *spelled = std::get_if<std::string>(&expr.kind)) {
    const std::string name = bareName(*spelled);
    if (!functorBindings_.contains(name) && !varBindings_.contains(name) &&
        !streamBindings_.contains(name))
      refuseTarget("VQL computed shape rule '" + rule.dimName + "' names $" +
                   name +
                   ", which is not bound: a computed rule reads a value and "
                   "never binds one (write `" +
                   rule.dimName + ": $" + name + "` to bind)");
    if (functorBindings_.contains(name) || variableHoldsHandle(name))
      refuseTarget(
          "VQL computed shape rule '" + rule.dimName + "' names $" + name +
          ", which holds a path, shape or view handle and not a scalar: a "
          "computed rule is captured by value as one scalar (a path target is "
          "written `" +
          rule.dimName + ": $" + name + "`)");
  }
  return true;
}

void VQLCompiler::emitShapeTargetCapture(const CellRef rule,
                                         const DimensionShapeRule &spec,
                                         const ShapeDimensions &dims,
                                         const TargetCapture mode) {
  const bool computed = mode != TargetCapture::Plain;
  const std::string_view kind =
      mode == TargetCapture::Default ? "default" : "computed";
  // The handle is one cell for every call of a body or turn of a loop that
  // makes it, so a target written to it at run time would be overwritten by
  // the next one and the earlier shape would silently change. Nothing is
  // written there: the consumers in this query (apply_shape, a predicate,
  // project, a returned handle) read the expression from the compile-time
  // table and evaluate it where they are, as they did before shapes were
  // cells, and the rule says so (d.vortex.late) so a reader of the cells alone
  // refuses it by name instead of taking it for a presence-only rule.
  if (!computed &&
      (compilingFrameDefinition_ || !activeCalls_.empty() || loopDepth_ > 0)) {
    zigzag::expectWritten(core_.arena().link(rule, dims.late, false, rule));
    lateTargetMade_ = true;
    return;
  }
  auto &arena       = core_.arena();
  const auto values = compileArgument(*spec.targetValue, std::nullopt);

  const auto begin = emitOp(OpcodeKind::StreamBegin, "#SHAPE_TARGET_BEGIN");
  for (const CellRef cell : values) emitInput(begin, cell);
  const CellRef iterator = arena.makeCell();
  emitOutput(begin, iterator);
  const auto next = emitOp(OpcodeKind::IteratorNext, "#SHAPE_TARGET_FIRST");
  emitInput(next, iterator);
  const CellRef item    = arena.makeCell();
  const CellRef present = arena.makeCell();
  emitOutput(next, item);
  emitOutput(next, present);
  const auto extra = emitOp(OpcodeKind::IteratorNext, "#SHAPE_TARGET_EXTRA");
  emitInput(extra, iterator);
  const CellRef extraItem    = arena.makeCell();
  const CellRef extraPresent = arena.makeCell();
  emitOutput(extra, extraItem);
  emitOutput(extra, extraPresent);
  const auto single = emitOp(OpcodeKind::Not, "#SHAPE_TARGET_SINGLE");
  emitInput(single, extraPresent);
  const CellRef exactlyOne = arena.makeCell();
  emitOutput(single, exactlyOne);
  const auto assertion = emitOp(OpcodeKind::Assert, "#SHAPE_TARGET_ASSERT");
  emitInput(assertion, exactlyOne);
  emitInputConstant(
      assertion,
      computed ? "one cardinality violation: " + std::string{kind} +
                     " shape rule '" + spec.dimName +
                     "' yields several values; it is captured by value, so "
                     "expected one"
               : "one cardinality violation: the target of shape rule '" +
                     spec.dimName + "' yields several values; expected one");

  const CellRef empty = mintOpcode(OpcodeKind::Nop, "#SHAPE_TARGET_EMPTY");
  const CellRef done  = mintOpcode(OpcodeKind::Nop, "#SHAPE_TARGET_DONE");
  const auto skip = emitOp(OpcodeKind::BranchFalseCell, "#SHAPE_TARGET_SKIP");
  emitInput(skip, present);
  emitInput(skip, empty);

  // A box takes a raw scalar slot, not the reference the iterator hands over.
  const CellRef raw = emitRawCopy(item);
  const auto box    = emitOp(OpcodeKind::BoxScalar, "#SHAPE_TARGET_COPY");
  emitInput(box, raw);
  const CellRef copy = arena.makeCell();
  emitOutput(box, copy);
  const auto write = emitOp(OpcodeKind::Link, "#SHAPE_TARGET_WRITE");
  emitInput(write, rule);
  emitInput(write, dims.target);
  emitInputConstant(write, static_cast<std::int64_t>(1));
  emitInput(write, copy);
  const auto jump = emitOp(OpcodeKind::BranchFalseCell, "#SHAPE_TARGET_JUMP");
  emitInputConstant(jump, false);
  emitInput(jump, done);

  appendOpcode(empty);
  if (computed) {
    // A target that yields nothing is the spec's "never matches" (a void
    // rule), but a computed rule is written as an assertion of a value, so an
    // empty one is an authoring error to refuse, not a rule to keep.
    const auto none = emitOp(OpcodeKind::Assert, "#SHAPE_COMPUTED_EMPTY");
    emitInputConstant(none, false);
    emitInputConstant(none, std::string{kind} + " shape rule '" + spec.dimName +
                                "' yields no value; it is captured by value, "
                                "so expected one");
  } else {
    // The rule is its own marker, as a handle is its own shape marker.
    const auto mark = emitOp(OpcodeKind::Link, "#SHAPE_TARGET_VOID");
    emitInput(mark, rule);
    emitInput(mark, dims.voided);
    emitInputConstant(mark, static_cast<std::int64_t>(1));
    emitInput(mark, rule);
  }
  appendOpcode(done);
}

} // namespace xanadu::vql
