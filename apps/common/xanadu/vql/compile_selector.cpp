#include "common/xanadu/vql/compiler.hpp"

#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>

#include "common/xanadu/vql/invocation.hpp"
#include "common/xanadu/vql/lazy_syntax.hpp"

namespace xanadu::vql {
using zigzag::CellRef;
using zigzag::DimRef;
using zigzag::vortex::OpcodeKind;

namespace {

constexpr std::string_view linkSyntax = "link(+d.name, target) or "
                                        "link(-d.name, target)";

// `link`'s first argument is a signed dimension written in the grammar. The
// old string form ("+x") is refused by name rather than parsed, so a
// dimension is never a value that has to be split apart at compile time.
const SignedDimensionStep &signedLinkDimension(const ValueExpr &argument) {
  if (std::holds_alternative<ScalarLiteral>(argument.kind)) {
    throw QueryRefusal(
        QueryErrorCategory::Malformed,
        "VQL link takes a signed dimension, not a string: write " +
            std::string(linkSyntax));
  }
  const auto *path =
      std::get_if<std::shared_ptr<PathExpression>>(&argument.kind);
  const bool single = path && *path && (*path)->steps.size() == 1 &&
                      (*path)->anchorPredicates.empty() &&
                      !(*path)->shapeProjection && !(*path)->cloneTail;
  const auto *dimension =
      single ? std::get_if<SignedDimensionStep>(&(*path)->steps[0].selector)
             : nullptr;
  if (!dimension) {
    throw QueryRefusal(QueryErrorCategory::Malformed,
                       "VQL link's first argument must be one signed "
                       "dimension: write " +
                           std::string(linkSyntax));
  }
  const PathStep &step = (*path)->steps[0];
  if (dimension->dimName.starts_with('$') || !dimension->creates.empty() ||
      dimension->isBidir || dimension->placement != Placement::Default ||
      !step.predicates.empty() || !step.shapePredicates.empty() ||
      step.projectionAfter || step.capturedFunctor ||
      step.yieldMode != YieldMode::Default) {
    throw QueryRefusal(QueryErrorCategory::Malformed,
                       "VQL link's dimension must be a plain d.name with a "
                       "sign and no modifiers: write " +
                           std::string(linkSyntax));
  }
  // A dimension is named d.*; anything else would be minted as a new
  // dimension called after a typo.
  if (!dimension->dimName.starts_with("d.") || dimension->dimName.size() <= 2) {
    throw QueryRefusal(QueryErrorCategory::Malformed,
                       "VQL link names '" + dimension->dimName +
                           "', which is not a dimension; dimensions are "
                           "spelled d.name, as in " +
                           std::string(linkSyntax));
  }
  return *dimension;
}

} // namespace

CellRef VQLCompiler::emitExistingTargetClone(const CellRef target) {
  const auto cloneTail =
      emitExtreme(target, core_.dims().clone, zigzag::DimVector::POS);
  const auto cloneOp = emitOp(OpcodeKind::New, "#CLONE_GENERATOR");
  emitInput(cloneOp, cloneTail);
  emitInput(cloneOp, core_.dims().clone);
  emitInputConstant(cloneOp, std::int64_t{1});

  const auto cloneRead = emitOp(OpcodeKind::Link, "#CLONE_RESULT");
  emitInput(cloneRead, cloneTail);
  emitInput(cloneRead, core_.dims().clone);
  emitInputConstant(cloneRead, std::int64_t{1});
  const CellRef cloneCell = core_.arena().makeCell();
  emitOutput(cloneRead, cloneCell);
  return cloneCell;
}

std::vector<CellRef>
VQLCompiler::compileDimensionCreation(CellRef current,
                                      const SignedDimensionStep &sd,
                                      const DimOperand &dimension) {
  const CellRef group = beginMutationGroup("#CREATE_CELL_GROUP");
  std::vector<CellRef> createdCells;
  CellRef attachPoint = emitExtreme(current, dimension, zigzag::DimVector::POS);
  emitRefuseCycle(attachPoint, dimension, zigzag::DimVector::POS,
                  "VQL append refused: the rank is a cycle, so it has no "
                  "end to append at");
  for (const auto &createVal : sd.creates) {
    std::optional<CellRef> initialValue;
    if (createVal.kind == CreateValue::Kind::Expression && createVal.expr)
      initialValue = compileValueExpr(*createVal.expr, current);
    CellRef newOp = emitOp(OpcodeKind::New, "#MINT_CELL");
    emitInput(newOp, attachPoint);
    bindDimension(newOp, dimension);
    emitInputConstant(newOp, std::int64_t{1});

    // An output-less New mints on each execution. Read the resulting
    // neighbor into a reference register instead of reusing a graph cell.
    const auto read = emitOp(OpcodeKind::Link, "#MINT_RESULT");
    emitInput(read, attachPoint);
    bindDimension(read, dimension);
    emitInputConstant(read, std::int64_t{1});
    CellRef freshCell = core_.arena().makeCell();
    emitOutput(read, freshCell);

    if (createVal.kind == CreateValue::Kind::Literal) {
      CellRef valOp = emitOp(OpcodeKind::Value, "#INIT_VALUE");
      emitInput(valOp, freshCell);
      emitInputConstant(valOp, static_cast<std::int64_t>(0));
      emitInputConstant(valOp, static_cast<std::int64_t>(-1));
      emitInputConstant(valOp, constantOf(createVal.literal));
    } else if (createVal.kind == CreateValue::Kind::Expression &&
               createVal.expr) {
      if (initialValue) {
        CellRef valOp = emitOp(OpcodeKind::Value, "#INIT_VALUE");
        emitInput(valOp, freshCell);
        emitInputConstant(valOp, static_cast<std::int64_t>(0));
        emitInputConstant(valOp, static_cast<std::int64_t>(-1));
        emitInput(valOp, *initialValue);
      }
    }
    createdCells.push_back(freshCell);
    attachPoint = freshCell;
  }
  endMutationGroup(group, "#CREATE_CELL_GROUP_END");
  return createdCells;
}

std::vector<CellRef> VQLCompiler::compileSelector(const PathStep &step,
                                                  CellRef current,
                                                  bool hasContext) {
  const std::vector<CellRef> stream{current};
  std::vector<CellRef> nextStream;
  if (const auto *lambda =
          std::get_if<std::shared_ptr<PathLambda>>(&step.selector)) {
    if (!*lambda) throw std::invalid_argument("null VQL path lambda selector");
    if ((*lambda)->params.size() > 1)
      throw std::invalid_argument(
          "path-step lambdas support at most one parameter");
    if (!(*lambda)->params.empty() && (*lambda)->params.front().isVariadic)
      throw std::invalid_argument("variadic path-step lambdas are unsupported");

    DefDeclaration inlineLambda{
        .name   = "#vql-inline-path-lambda-" + std::to_string(allOps_.size()),
        .params = (*lambda)->params,
        .body   = (*lambda)->body,
    };
    nextStream = compileCall(inlineLambda, {}, current, true, false);
  } else if (const auto *invocation =
                 std::get_if<std::shared_ptr<RuntimeClosureInvocation>>(
                     &step.selector)) {
    if (!*invocation)
      throw std::invalid_argument("null runtime closure path invocation");
    nextStream = compileClosureInvocation(
        **invocation,
        hasContext ? std::optional<CellRef>{current} : std::nullopt,
        zigzag::vortex::ClosureCallMode::Explicit);
  } else if (std::holds_alternative<SignedDimensionStep>(step.selector)) {
    const auto &sd = std::get<SignedDimensionStep>(step.selector);
    DimRef dim     = resolveDimension(sd.dimName);

    if (!sd.creates.empty() &&
        (sd.placement != Placement::Default || sd.isBidir))
      throw std::invalid_argument("placed creation requires stream lowering");
    if (sd.creates.empty()) {
      if (sd.placement == Placement::Rank) {
        const auto head = emitExtreme(current, dim, zigzag::DimVector::NEG);
        nextStream.push_back(head);
        nextStream.push_back(emitRank(head, dim, zigzag::DimVector::POS));
        if (sd.direction == zigzag::DimVector::NEG)
          nextStream = {emitReverse(nextStream)};
      } else if (sd.placement == Placement::Head ||
                 sd.placement == Placement::Tail) {
        nextStream.push_back(emitExtreme(current, dim,
                                         sd.placement == Placement::Head
                                             ? zigzag::DimVector::NEG
                                             : zigzag::DimVector::POS));
      } else if (sd.isBidir) {
        nextStream.push_back(emitRank(current, dim, zigzag::DimVector::POS));
        nextStream.push_back(emitRank(current, dim, zigzag::DimVector::NEG));
      } else {
        nextStream.push_back(emitRank(current, dim, sd.direction));
      }
    } else {
      nextStream =
          compileDimensionCreation(current, sd, DimOperand::constant(dim));
    }
  } else if (std::holds_alternative<FunctionInvocation>(step.selector)) {
    const auto &fn = std::get<FunctionInvocation>(step.selector);
    if (fn.name == "value") {
      if (fn.args.size() > 3)
        throw QueryRefusal(QueryErrorCategory::Unsupported,
                           "VQL value takes at most three arguments");
      for (CellRef current : stream) {
        if (fn.isSliceRead || fn.args.empty()) {
          std::optional<CellRef> offset;
          std::optional<CellRef> length;
          if (fn.args.size() >= 2) {
            offset = compileValueExpr(fn.args[1], current);
            if (!offset) continue;
          }
          if (fn.args.size() >= 3) {
            length = compileValueExpr(fn.args[2], current);
            if (!length) continue;
          }
          CellRef valOp = emitOp(OpcodeKind::Value, "#VALUE");
          emitInput(valOp, current);
          if (offset) emitInput(valOp, *offset);
          if (length) emitInput(valOp, *length);
          CellRef result = core_.arena().makeCell();
          emitOutput(valOp, result);
          nextStream.push_back(result);
        } else {
          const CellRef group    = beginMutationGroup("#VALUE_REPLACE_GROUP");
          const auto replacement = compileValueExpr(fn.args[0], current);
          std::optional<CellRef> offset;
          std::optional<CellRef> length;
          if (replacement && fn.args.size() >= 2)
            offset = compileValueExpr(fn.args[1], current);
          if (replacement && (fn.args.size() < 2 || offset) &&
              fn.args.size() >= 3)
            length = compileValueExpr(fn.args[2], current);
          if (replacement && (fn.args.size() < 2 || offset) &&
              (fn.args.size() < 3 || length)) {
            CellRef valOp = emitOp(OpcodeKind::Value, "#VALUE");
            emitInput(valOp, current);
            if (offset) {
              emitInput(valOp, *offset);
            } else {
              emitInputConstant(valOp, static_cast<std::int64_t>(0));
            }
            if (length) {
              emitInput(valOp, *length);
            } else {
              emitInputConstant(valOp,
                                std::numeric_limits<std::int64_t>::max());
            }
            emitInput(valOp, *replacement);
            nextStream.push_back(current);
          }
          endMutationGroup(group, "#VALUE_REPLACE_GROUP_END");
        }
      }
    } else if (fn.name == "link" && fn.args.size() >= 2) {
      // Existing-Target Fan-Out (§4.7)
      const SignedDimensionStep linkDimension = signedLinkDimension(fn.args[0]);
      const std::string &dimName              = linkDimension.dimName;
      const zigzag::DimVector direction       = linkDimension.direction;

      // A link joins two cells, so its far end is a cell identity. A literal
      // number or text would be minted into a fresh cell and linked as if the
      // author had named one, which reads as success and wires the wrong cell.
      if (std::holds_alternative<ScalarLiteral>(fn.args[1].kind)) {
        throw QueryRefusal(
            QueryErrorCategory::Unsupported,
            "VQL link(" + dimName +
                ", ...) takes a cell identity as its target; a numeric or "
                "text literal is not a cell, so the link is refused");
      }
      DimRef dim            = resolveDimension(dimName);
      const CellRef group   = beginMutationGroup("#CLONE_FANOUT_GROUP");
      const auto targetCell = compileValueExpr(fn.args[1], core_.home());

      std::vector<CellRef> attachedClones;
      if (targetCell) {
        for (CellRef current : stream) {
          const CellRef cloneCell = emitExistingTargetClone(*targetCell);

          CellRef linkOp = emitOp(OpcodeKind::Link, "#LINK_ATTACH " + dimName);
          emitInput(linkOp, current);
          emitInput(linkOp, dim);
          emitInputConstant(linkOp,
                            static_cast<std::int64_t>(toSign(direction)));
          emitInput(linkOp, cloneCell);
          attachedClones.push_back(cloneCell);
        }
      }

      nextStream = std::move(attachedClones);
      endMutationGroup(group, "#CLONE_FANOUT_GROUP_END");
    } else if (!definitions_.contains(fn.name) &&
               (fn.name == "string" || isLazyFunction(fn.name))) {
      for (const auto current : stream) {
        const auto result = compileBuiltinInvocation(
            fn, hasContext ? std::optional{current} : std::nullopt);
        if (!result)
          throw std::logic_error("string builtin dispatch unexpectedly failed");
        nextStream.push_back(*result);
      }
    } else if (!definitions_.contains(fn.name) && isImported(fn.name)) {
      for (const auto current : stream) {
        auto results = compileImportedCall(
            fn.name, fn, hasContext ? std::optional{current} : std::nullopt,
            true);
        nextStream.insert(nextStream.end(), results.begin(), results.end());
      }
    } else if (const auto definition = definitions_.find(fn.name);
               definition != definitions_.end()) {
      requirePositionalArguments(fn);
      for (const auto current : stream) {
        auto results = compileCall(
            definition->second, fn.args,
            hasContext ? std::optional{current} : std::nullopt, true);
        nextStream.insert(nextStream.end(), results.begin(), results.end());
      }
    } else {
      if (isSemanticShapeBuiltin(fn.name)) {
        nextStream = compileSemanticShapeStep(step, current, hasContext);
      } else if (isSemanticQuantifierBuiltin(fn.name)) {
        nextStream = compileSemanticQuantifierStep(step, current, hasContext);
      } else if (isLensFunction(fn.name)) {
        nextStream = compileLensStep(step, current, hasContext);
      } else if (isPathFunction(fn.name)) {
        nextStream = compilePathFunctionStep(step, current, hasContext);
      } else {
        // Specified names with no owning card (delta, the store generators)
        // are Unsupported; any other name is not a VQL function at all.
        throwUnresolvedFunction(fn, isKnownUnloweredFunction(fn.name)
                                        ? QueryErrorCategory::Unsupported
                                        : QueryErrorCategory::Unknown);
      }
    }
  } else if (std::holds_alternative<RootSelectorStep>(step.selector) ||
             std::holds_alternative<GenesisSelector>(step.selector) ||
             std::holds_alternative<PerspectiveStep>(step.selector) ||
             std::holds_alternative<std::shared_ptr<MacroDimensionGroup>>(
                 step.selector)) {
    nextStream = compileRootSelectorStep(step, current, hasContext);
  } else if (std::holds_alternative<PathMorphism>(step.selector)) {
    nextStream = compilePathMorphismStep(step, current, hasContext);
  } else {
    throw std::invalid_argument(
        "this VQL path selector does not have Vortex graph lowering yet");
  }

  return nextStream;
}
} // namespace xanadu::vql
