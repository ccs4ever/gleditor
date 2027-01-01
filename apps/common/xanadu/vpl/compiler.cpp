/**
 * @file compiler.cpp
 * @brief Implementation of VPL Compiler translating AST to Vortex bytecode.
 */
#include "common/xanadu/vpl/compiler.hpp"
#include "common/xanadu/vortex/assembly_transaction.hpp"
#include "common/xanadu/vortex/program_export.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <iomanip>
#include <limits>
#include <ranges>
#include <sstream>
#include <unordered_set>

#include "common/xanadu/vpl/lexer.hpp"
#include "common/xanadu/vpl/lower_decls.hpp"
#include "common/xanadu/vpl/lower_support.hpp"
#include "common/xanadu/vpl/parser.hpp"

namespace xanadu::vpl {

using zigzag::CellRef;
using zigzag::DimRef;
using zigzag::DimVector;
using zigzag::vortex::CellValue;
using zigzag::vortex::OpcodeKind;

namespace {

std::string_view verbName(TokenKind kind) noexcept {
  switch (kind) {
  case TokenKind::Catenate:
    return ",";
  case TokenKind::Iota:
    return "⍳ (i.)";
  case TokenKind::Rho:
    return "⍴ ($)";
  case TokenKind::Transpose:
    return "⍉ (|:)";
  case TokenKind::ReverseFirst:
    return "⌽ (|.)";
  case TokenKind::ReverseLast:
    return "⊖ (|..)";
  case TokenKind::Take:
    return "↑ ({.)";
  case TokenKind::Drop:
    return "↓ (}.)";
  case TokenKind::Enclose:
    return "⊂ (<)";
  case TokenKind::Disclose:
    return "⊃ (>)";
  case TokenKind::Member:
    return "∊ (e.)";
  case TokenKind::Where:
    return "⍸ (I.)";
  case TokenKind::Match:
    return "≡ (-:)";
  case TokenKind::Tally:
    return "≢ (#)";
  case TokenKind::GradeUp:
    return "⍋ (/:)";
  case TokenKind::GradeDown:
    return "⍒ (\\:)";
  case TokenKind::Plus:
    return "+";
  case TokenKind::Minus:
    return "-";
  case TokenKind::Times:
    return "× (*)";
  case TokenKind::Divide:
    return "÷ (%)";
  case TokenKind::Power:
    return "* (^)";
  case TokenKind::Magnitude:
    return "|";
  case TokenKind::Ceiling:
    return "⌈ (>.)";
  case TokenKind::Floor:
    return "⌊ (<.)";
  case TokenKind::Equal:
    return "=";
  case TokenKind::NotEqual:
    return "≠ (~=)";
  case TokenKind::LessThan:
    return "<";
  case TokenKind::LessEqual:
    return "≤ (<=)";
  case TokenKind::GreaterThan:
    return ">";
  case TokenKind::GreaterEqual:
    return "≥ (>=)";
  case TokenKind::Not:
    return "∼ (~)";
  case TokenKind::And:
    return "∧ (&)";
  case TokenKind::Or:
    return "∨ (|)";
  case TokenKind::Reduce:
    return "/";
  case TokenKind::Scan:
    return "\\";
  case TokenKind::Each:
    return "¨ (each.)";
  case TokenKind::Compress:
    return "⌿ (copy.)";
  case TokenKind::OuterProduct:
    return "∘. (o.)";
  case TokenKind::RankOp:
    return "⍤ (\")";
  case TokenKind::Key:
    return "⌸ (key.)";
  case TokenKind::Hypertime:
    return "⍟ (time.)";
  case TokenKind::Scrub:
    return "⍫ (scrub.)";
  case TokenKind::Transclude:
    return "⌺ (trans.)";
  case TokenKind::Assign:
    return "← (=.)";
  case TokenKind::QuadRead:
    return "⎕READ";
  case TokenKind::QuadSplit:
    return "⎕SPLIT";
  case TokenKind::Quad:
    return "⎕";
  default:
    return "unknown";
  }
}

void formatASTNode(std::ostringstream &oss, const AstNode &node,
                   const std::string &indent, bool isLast) {
  oss << indent << (isLast ? "└── " : "├── ");
  std::string nextIndent = indent + (isLast ? "    " : "│   ");

  if (const auto *prog = dynamic_cast<const Program *>(&node)) {
    oss << "Program (" << prog->expressions().size() << " statements)\n";
    const auto &exprs = prog->expressions();
    for (std::size_t i = 0; i < exprs.size(); ++i) {
      if (exprs[i]) {
        formatASTNode(oss, *exprs[i], nextIndent, i + 1 == exprs.size());
      }
    }
  } else if (const auto *sc = dynamic_cast<const ScalarExpr *>(&node)) {
    oss << "ScalarExpr: ";
    if (sc->isString()) {
      oss << "\"" << sc->stringValue() << "\"\n";
    } else if (sc->isFloat()) {
      oss << sc->floatValue() << "\n";
    } else {
      oss << sc->intValue() << "\n";
    }
  } else if (const auto *vec = dynamic_cast<const VectorExpr *>(&node)) {
    oss << "VectorExpr (" << vec->elements().size() << " elements)\n";
    const auto &elems = vec->elements();
    for (std::size_t i = 0; i < elems.size(); ++i) {
      if (elems[i]) {
        formatASTNode(oss, *elems[i], nextIndent, i + 1 == elems.size());
      }
    }
  } else if (const auto *dim = dynamic_cast<const DimensionExpr *>(&node)) {
    oss << "DimensionExpr: " << (dim->negward() ? "-" : "") << dim->name()
        << "\n";
  } else if (const auto *id = dynamic_cast<const IdentifierExpr *>(&node)) {
    oss << "IdentifierExpr: " << id->name() << "\n";
  } else if (const auto *vb = dynamic_cast<const VerbExpr *>(&node)) {
    oss << "VerbExpr: " << verbName(vb->verb()) << "\n";
  } else if (const auto *mon = dynamic_cast<const MonadicExpr *>(&node)) {
    if (mon->hasCustomVerb()) {
      oss << "MonadicExpr (custom):\n";
      formatASTNode(oss, *mon->customVerb(), nextIndent, !mon->right());
    } else {
      oss << "MonadicExpr: " << verbName(mon->verb()) << "\n";
    }
    if (mon->right()) {
      formatASTNode(oss, *mon->right(), nextIndent, true);
    }
  } else if (const auto *dya = dynamic_cast<const DyadicExpr *>(&node)) {
    if (dya->hasCustomVerb()) {
      oss << "DyadicExpr (custom):\n";
      formatASTNode(oss, *dya->customVerb(), nextIndent, false);
    } else {
      oss << "DyadicExpr: " << verbName(dya->verb()) << "\n";
    }
    if (dya->left()) {
      formatASTNode(oss, *dya->left(), nextIndent, false);
    }
    if (dya->right()) {
      formatASTNode(oss, *dya->right(), nextIndent, true);
    }
  } else if (const auto *adv = dynamic_cast<const AdverbExpr *>(&node)) {
    oss << "AdverbExpr: " << verbName(adv->adverb()) << "\n";
    if (adv->operand()) {
      formatASTNode(oss, *adv->operand(), nextIndent, true);
    }
  } else if (const auto *conj = dynamic_cast<const ConjunctionExpr *>(&node)) {
    oss << "ConjunctionExpr: " << verbName(conj->conjunction()) << "\n";
    if (conj->left()) {
      formatASTNode(oss, *conj->left(), nextIndent, false);
    }
    if (conj->right()) {
      formatASTNode(oss, *conj->right(), nextIndent, true);
    }
  } else if (const auto *asg = dynamic_cast<const AssignExpr *>(&node)) {
    oss << "AssignExpr: " << asg->target() << "\n";
    if (asg->value()) {
      formatASTNode(oss, *asg->value(), nextIndent, true);
    }
  } else if (const auto *idx = dynamic_cast<const IndexingExpr *>(&node)) {
    oss << "IndexingExpr (" << idx->indices().size() << " indices)\n";
    if (idx->target()) {
      formatASTNode(oss, *idx->target(), nextIndent, idx->indices().empty());
    }
    const auto &inds = idx->indices();
    for (std::size_t i = 0; i < inds.size(); ++i) {
      if (inds[i]) {
        formatASTNode(oss, *inds[i], nextIndent, i + 1 == inds.size());
      }
    }
  } else if (const auto *qd = dynamic_cast<const QuadExpr *>(&node)) {
    oss << "QuadExpr: " << verbName(qd->quadKind()) << "\n";
    if (qd->arg()) {
      formatASTNode(oss, *qd->arg(), nextIndent, true);
    }
  } else {
    oss << "AstNode (unknown)\n";
  }
}

} // namespace

VPLCompiler::VPLCompiler(zigzag::vortex::VortexCore &core,
                         zigzag::vortex::VortexVM &vm)
    : core_(core), vm_(vm) {}

std::vector<CellRef> VPLCompiler::dependenciesOf(const CellRef cell) const {
  if (const auto found = cellDependencies_.find(cell);
      found != cellDependencies_.end()) {
    return found->second;
  }
  if (core_.arena().resolveForeign(cell)) return {cell};
  return {};
}

std::vector<CellRef> VPLCompiler::rankDependenciesOf(const CellRef cell) const {
  if (const auto found = rankDependencies_.find(cell);
      found != rankDependencies_.end()) {
    return found->second;
  }
  return dependenciesOf(cell);
}

CellRef VPLCompiler::mintOpcode(OpcodeKind kind, std::string_view label) {
  return vm_.mintOpcode(kind, label);
}

CellRef VPLCompiler::emitOp(OpcodeKind kind, std::string_view label) {
  CellRef op = mintOpcode(kind, label);
  appendOpcode(op);
  return op;
}

void VPLCompiler::appendOpcode(CellRef op) {
  if (!entryOp_) {
    entryOp_ = op;
  }
  if (currentOp_) {
    zigzag::expectWritten(
        core_.arena().link(*currentOp_, core_.dims().spin, false, op));
  }
  currentOp_ = op;
  allOps_.push_back(op);
}

void VPLCompiler::emitInput(CellRef op, CellRef operand) {
  core_.bindInput(op, operand);
  mergeDependencies(cellDependencies_[op], dependenciesOf(operand));
}

void VPLCompiler::emitOutput(CellRef op, CellRef target) {
  core_.bindOutput(op, target);
  cellDependencies_[target] = dependenciesOf(op);
}

CellRef VPLCompiler::emitConstant(const CellValue &val,
                                  std::optional<CellRef> designatedCell) {
  CellRef c = designatedCell ? *designatedCell : core_.arena().makeCell();
  core_.writeValue(c, 0, std::nullopt, val);
  return c;
}

CellRef VPLCompiler::emitInputConstant(CellRef op, const CellValue &val) {
  CellRef c = emitConstant(val);
  emitInput(op, c);
  return c;
}

DimRef VPLCompiler::resolveDimension(std::string_view name) {
  return core_.resolveDimension(name);
}

std::optional<CellValue>
VPLCompiler::tryFoldConstant(const AstNode &node) const {
  if (const auto *sc = dynamic_cast<const ScalarExpr *>(&node)) {
    if (sc->isString()) return sc->stringValue();
    if (sc->isFloat()) return sc->floatValue();
    return sc->intValue();
  }

  if (const auto *mon = dynamic_cast<const MonadicExpr *>(&node)) {
    if (!mon->right()) return std::nullopt;
    auto foldedR = tryFoldConstant(*mon->right());
    if (!foldedR) return std::nullopt;

    if (mon->verb() == TokenKind::Plus) {
      return foldedR;
    }
    if (mon->verb() == TokenKind::Minus) {
      if (std::holds_alternative<double>(*foldedR)) {
        return -std::get<double>(*foldedR);
      }
      if (std::holds_alternative<std::int64_t>(*foldedR)) {
        return -std::get<std::int64_t>(*foldedR);
      }
    }
    if (mon->verb() == TokenKind::Magnitude) {
      if (std::holds_alternative<double>(*foldedR)) {
        return std::abs(std::get<double>(*foldedR));
      }
      if (std::holds_alternative<std::int64_t>(*foldedR)) {
        const auto value = std::get<std::int64_t>(*foldedR);
        if (value != std::numeric_limits<std::int64_t>::min())
          return std::abs(value);
      }
    }
    // Anything but 0 and 1 is left for the emitted check to refuse.
    if (mon->verb() == TokenKind::Not &&
        (std::holds_alternative<bool>(*foldedR) ||
         *foldedR == CellValue{std::int64_t{0}} ||
         *foldedR == CellValue{std::int64_t{1}})) {
      return !zigzag::vortex::VortexCore::evaluateTruthiness(*foldedR);
    }
  }

  if (const auto *dya = dynamic_cast<const DyadicExpr *>(&node)) {
    if (!dya->left() || !dya->right()) return std::nullopt;
    auto lVal = tryFoldConstant(*dya->left());
    auto rVal = tryFoldConstant(*dya->right());
    if (!lVal || !rVal) return std::nullopt;
    if (std::holds_alternative<std::string>(*lVal) ||
        std::holds_alternative<std::string>(*rVal)) {
      return std::nullopt;
    }

    bool isFloat = std::holds_alternative<double>(*lVal) ||
                   std::holds_alternative<double>(*rVal);

    auto toD = [](const CellValue &v) -> double {
      if (std::holds_alternative<double>(v)) return std::get<double>(v);
      if (std::holds_alternative<std::int64_t>(v))
        return static_cast<double>(std::get<std::int64_t>(v));
      if (std::holds_alternative<bool>(v)) return std::get<bool>(v) ? 1.0 : 0.0;
      return 0.0;
    };

    auto toI = [](const CellValue &v) -> std::int64_t {
      if (std::holds_alternative<std::int64_t>(v))
        return std::get<std::int64_t>(v);
      if (std::holds_alternative<double>(v))
        return static_cast<std::int64_t>(std::get<double>(v));
      if (std::holds_alternative<bool>(v)) return std::get<bool>(v) ? 1 : 0;
      return 0;
    };

    switch (dya->verb()) {
    case TokenKind::Plus: {
      if (!isFloat) {
        std::int64_t result{};
        if (__builtin_add_overflow(toI(*lVal), toI(*rVal), &result))
          return std::nullopt;
        return result;
      }
      return isFloat ? CellValue(toD(*lVal) + toD(*rVal))
                     : CellValue(toI(*lVal) + toI(*rVal));
    }
    case TokenKind::Minus: {
      if (!isFloat) {
        std::int64_t result{};
        if (__builtin_sub_overflow(toI(*lVal), toI(*rVal), &result))
          return std::nullopt;
        return result;
      }
      return isFloat ? CellValue(toD(*lVal) - toD(*rVal))
                     : CellValue(toI(*lVal) - toI(*rVal));
    }
    case TokenKind::Times: {
      if (!isFloat) {
        std::int64_t result{};
        if (__builtin_mul_overflow(toI(*lVal), toI(*rVal), &result))
          return std::nullopt;
        return result;
      }
      return isFloat ? CellValue(toD(*lVal) * toD(*rVal))
                     : CellValue(toI(*lVal) * toI(*rVal));
    }
    case TokenKind::Divide: {
      double r = toD(*rVal);
      if (r == 0.0) return std::nullopt;
      return CellValue(toD(*lVal) / r);
    }
    case TokenKind::Magnitude: {
      std::int64_t mod = toI(*rVal);
      if (mod == 0 ||
          (toI(*lVal) == std::numeric_limits<std::int64_t>::min() && mod == -1))
        return std::nullopt;
      return CellValue(toI(*lVal) % mod);
    }
    case TokenKind::Ceiling:
      return isFloat ? CellValue(std::max(toD(*lVal), toD(*rVal)))
                     : CellValue(std::max(toI(*lVal), toI(*rVal)));
    case TokenKind::Floor:
      return isFloat ? CellValue(std::min(toD(*lVal), toD(*rVal)))
                     : CellValue(std::min(toI(*lVal), toI(*rVal)));
    // Two numbers are equal by value, as the emitted comparison does: the int
    // 2 and the double 2.0 are one number.
    case TokenKind::Equal:
      return CellValue(toD(*lVal) == toD(*rVal));
    case TokenKind::NotEqual:
      return CellValue(toD(*lVal) != toD(*rVal));
    case TokenKind::LessThan:
      return CellValue(toD(*lVal) < toD(*rVal));
    case TokenKind::LessEqual:
      return CellValue(toD(*lVal) <= toD(*rVal));
    case TokenKind::GreaterThan:
      return CellValue(toD(*lVal) > toD(*rVal));
    case TokenKind::GreaterEqual:
      return CellValue(toD(*lVal) >= toD(*rVal));
    case TokenKind::And:
      return CellValue(zigzag::vortex::VortexCore::evaluateTruthiness(*lVal) &&
                       zigzag::vortex::VortexCore::evaluateTruthiness(*rVal));
    case TokenKind::Or:
      return CellValue(zigzag::vortex::VortexCore::evaluateTruthiness(*lVal) ||
                       zigzag::vortex::VortexCore::evaluateTruthiness(*rVal));
    default:
      break;
    }
  }

  return std::nullopt;
}

std::optional<CellRef> VPLCompiler::compileNode(const AstNode &node) {
  const auto cell = compileReached(node);
  if (!cell || !lazyLists_.contains(*cell)) return cell;
  LowerContext ctx(*this);
  return lower::readLazyList(ctx, *cell, std::nullopt);
}

std::optional<CellRef> VPLCompiler::compileReached(const AstNode &node) {
  if (optimize_) {
    auto folded = tryFoldConstant(node);
    if (folded) {
      return emitConstant(*folded);
    }
  }

  if (const auto *prog = dynamic_cast<const Program *>(&node)) {
    return compileProgram(*prog);
  }
  if (const auto *sc = dynamic_cast<const ScalarExpr *>(&node)) {
    return compileScalar(*sc);
  }
  if (const auto *vec = dynamic_cast<const VectorExpr *>(&node)) {
    return compileVector(*vec);
  }
  if (const auto *dim = dynamic_cast<const DimensionExpr *>(&node)) {
    return compileDimension(*dim);
  }
  if (const auto *id = dynamic_cast<const IdentifierExpr *>(&node)) {
    return compileIdentifier(*id);
  }
  if (const auto *vb = dynamic_cast<const VerbExpr *>(&node)) {
    return compileVerb(*vb);
  }
  if (const auto *mon = dynamic_cast<const MonadicExpr *>(&node)) {
    return compileMonadic(*mon);
  }
  if (const auto *dya = dynamic_cast<const DyadicExpr *>(&node)) {
    return compileDyadic(*dya);
  }
  if (const auto *adv = dynamic_cast<const AdverbExpr *>(&node)) {
    return compileAdverb(*adv);
  }
  if (const auto *conj = dynamic_cast<const ConjunctionExpr *>(&node)) {
    return compileConjunction(*conj);
  }
  if (const auto *asg = dynamic_cast<const AssignExpr *>(&node)) {
    return compileAssign(*asg);
  }
  if (const auto *idx = dynamic_cast<const IndexingExpr *>(&node)) {
    return compileIndexing(*idx);
  }
  if (const auto *qd = dynamic_cast<const QuadExpr *>(&node)) {
    return compileQuad(*qd);
  }

  throw std::invalid_argument("unsupported VPL AST node in VM compiler");
}

void VPLCompiler::recordResultFacts(const CellRef cell) {
  lastResultEnclosed_ = enclosedCells_.contains(cell);
  if (const auto dims = dimensionValues_.find(cell);
      dims != dimensionValues_.end()) {
    lastResultDimensionValues_ = dims->second;
  } else {
    lastResultDimensionValues_.reset();
  }
}

std::optional<CellRef> VPLCompiler::compileProgram(const Program &prog) {
  std::optional<CellRef> lastRes;
  for (const auto &expr : prog.expressions()) {
    if (!expr)
      throw std::invalid_argument("VPL program contains a missing expression");
    // Only the last expression's value leaves the program, so only it is read
    // to the end.
    lastRes = expr == prog.expressions().back() ? compileNode(*expr)
                                                : compileReached(*expr);
    if (!lastRes)
      throw std::invalid_argument("VPL expression has no VM-compiled result");
    lastResultCells_.clear();
    lastResultCells_.push_back(*lastRes);
    lastResultAxes_.clear();
    lastResultReversed_.clear();
    lastResultBounds_.clear();
    if (const auto axes = rankAxes_.find(*lastRes); axes != rankAxes_.end()) {
      lastResultAxes_ = axes->second;
    }
    if (const auto flags = rankReversed_.find(*lastRes);
        flags != rankReversed_.end()) {
      lastResultReversed_ = flags->second;
    }
    if (const auto stops = rankBounds_.find(*lastRes);
        stops != rankBounds_.end()) {
      lastResultBounds_ = stops->second;
    }
    lastResultDependencies_ = rankDependenciesOf(*lastRes);
    recordResultFacts(*lastRes);
  }
  return lastRes;
}

CellRef VPLCompiler::compileScalar(const ScalarExpr &expr) {
  if (expr.isString()) {
    return emitConstant(expr.stringValue());
  }
  if (expr.isFloat()) {
    return emitConstant(expr.floatValue());
  }
  return emitConstant(expr.intValue());
}

std::optional<CellRef> VPLCompiler::compileVector(const VectorExpr &expr) {
  const auto &elements = expr.elements();
  if (elements.empty())
    throw std::invalid_argument("empty VPL vectors are unsupported by the VM");

  std::vector<CellRef> cells;
  cells.reserve(elements.size());
  for (const auto &elem : elements) {
    if (!elem)
      throw std::invalid_argument("VPL vector contains a missing element");
    const auto cell = compileNode(*elem);
    if (!cell)
      throw std::invalid_argument("VPL vector element has no VM result");
    cells.push_back(*cell);
  }

  if (cells.empty())
    throw std::invalid_argument("VPL vector has no VM-compiled elements");

  if (std::ranges::all_of(cells, [&](const CellRef cell) {
        return dimensionValues_.contains(cell);
      })) {
    LowerContext ctx(*this);
    return lower::lowerDimensionVector(ctx, expr, cells);
  }
  if (std::ranges::any_of(cells, [&](const CellRef cell) {
        return rankAxes_.contains(cell);
      })) {
    LowerContext ctx(*this);
    return lower::lowerVectorOfRanks(ctx, expr, cells);
  }
  LowerContext ctx(*this);
  // A literal's cell is its own already, and rankOfCells copies each value
  // into a new cell in the body of a function.
  if (!inWritten_)
    for (std::size_t index = 0; index < cells.size(); ++index)
      if (dynamic_cast<const ScalarExpr *>(elements[index].get()) == nullptr)
        cells[index] = lower::ownCell(ctx, cells[index]);
  const auto first   = lower::rankOfCells(ctx, cells, core_.dims().step);
  auto &dependencies = rankDependencies_[first];
  for (const auto cell : cells) {
    core_.arena().consumeWork();
    mergeDependencies(dependencies, dependenciesOf(cell));
  }

  return first;
}

CellRef VPLCompiler::compileDimension(const DimensionExpr &expr) {
  LowerContext ctx(*this);
  return lower::lowerDimension(ctx, expr);
}

std::optional<CellRef>
VPLCompiler::compileIdentifier(const IdentifierExpr &expr) {
  if (expr.name() == "H") return core_.home();
  if (isWrittenFunction(expr.name())) return compileWritten(expr.name(), {});
  auto it = varBindings_.find(expr.name());
  if (it != varBindings_.end()) {
    if (it->second) {
      if (const auto axes = varAxes_.find(expr.name());
          axes != varAxes_.end() && !axes->second.empty()) {
        rankAxes_[*it->second] = axes->second;
      }
      // Two variables can name one origin cell across programs (a reversed
      // view and the array it views), so the flags are set on every use.
      if (const auto flags = varReversed_.find(expr.name());
          flags != varReversed_.end()) {
        rankReversed_[*it->second] = flags->second;
      } else {
        rankReversed_.erase(*it->second);
      }
      if (const auto stops = varBounds_.find(expr.name());
          stops != varBounds_.end()) {
        rankBounds_[*it->second] = stops->second;
      } else {
        rankBounds_.erase(*it->second);
      }
      if (varEnclosed_.contains(expr.name())) {
        enclosedCells_.insert(*it->second);
      }
      if (const auto dims = varDimensionValues_.find(expr.name());
          dims != varDimensionValues_.end()) {
        dimensionValues_[*it->second] = dims->second;
      }
    } else if (const auto dims = varDimensionValues_.find(expr.name());
               dims != varDimensionValues_.end()) {
      // A dimension value of an earlier program.
      LowerContext ctx(*this);
      return lower::dimensionValue(ctx, dims->second);
    } else if (const auto axes = varAxes_.find(expr.name());
               axes != varAxes_.end() && !axes->second.empty()) {
      // A binding with axes and no cell is an empty array.
      throw std::invalid_argument(
          "VPL variable '" + expr.name() +
          "' holds an empty array from an earlier program, which the VM cannot "
          "reuse across programs");
    }
    return it->second;
  }

  throw std::invalid_argument("unbound VPL identifier '" + expr.name() + "'");
}

CellRef VPLCompiler::compileVerb(const VerbExpr &expr) {
  (void)expr;
  throw std::invalid_argument("VPL first-class verb values are unsupported");
}

std::optional<CellRef> VPLCompiler::compileAssign(const AssignExpr &expr) {
  // Naming a list another module gave lazily reads none of it.
  std::optional<CellRef> valCell =
      expr.value() ? compileReached(*expr.value()) : std::nullopt;
  if (!valCell)
    throw std::invalid_argument("VPL assignment requires a compiled value");
  // Nothing reads the name at run time in a module, whose code runs on its
  // caller's cursor: there a Bind would give the caller's own variable of that
  // name another value.
  if (!buildingModule_) {
    CellRef bindOp = emitOp(OpcodeKind::Bind, "#BIND " + expr.target());
    emitInputConstant(bindOp, expr.target());
    emitInput(bindOp, *valCell);
  }
  varBindings_[expr.target()] = valCell;
  const auto axes             = rankAxes_.find(*valCell);
  const std::vector<zigzag::DirectedDim> bindingAxes =
      axes == rankAxes_.end() ? std::vector<zigzag::DirectedDim>{}
                              : axes->second;
  AxisReversed bindingReversed;
  if (const auto flags = rankReversed_.find(*valCell);
      flags != rankReversed_.end()) {
    bindingReversed = flags->second;
  }
  AxisBounds bindingBounds;
  if (const auto stops = rankBounds_.find(*valCell);
      stops != rankBounds_.end()) {
    bindingBounds = stops->second;
  }
  if (bindingBounds.empty()) {
    varBounds_.erase(expr.target());
  } else {
    varBounds_[expr.target()] = bindingBounds;
  }
  if (bindingAxes.empty()) {
    varAxes_.erase(expr.target());
  } else {
    varAxes_[expr.target()] = bindingAxes;
  }
  if (bindingReversed.empty()) {
    varReversed_.erase(expr.target());
  } else {
    varReversed_[expr.target()] = bindingReversed;
  }
  const bool enclosed = enclosedCells_.contains(*valCell);
  if (enclosed) {
    varEnclosed_.insert(expr.target());
  } else {
    varEnclosed_.erase(expr.target());
  }
  std::optional<std::vector<zigzag::DirectedDim>> dimensionValues;
  if (const auto dims = dimensionValues_.find(*valCell);
      dims != dimensionValues_.end()) {
    dimensionValues                    = dims->second;
    varDimensionValues_[expr.target()] = dims->second;
  } else {
    varDimensionValues_.erase(expr.target());
  }
  assignedBindings_[expr.target()] = {
      .cell            = *valCell,
      .axes            = bindingAxes,
      .reversed        = std::move(bindingReversed),
      .bounds          = std::move(bindingBounds),
      .dependencies    = rankDependenciesOf(*valCell),
      .enclosed        = enclosed,
      .dimensionValues = std::move(dimensionValues),
  };
  return valCell;
}

namespace {

/// The name @p node is when it is an imported one with nothing to call it with.
const IdentifierExpr *nameAlone(const AstNode &node) {
  const auto *call = dynamic_cast<const MonadicExpr *>(&node);
  return call != nullptr && !call->right()
             ? dynamic_cast<const IdentifierExpr *>(call->customVerb().get())
             : dynamic_cast<const IdentifierExpr *>(&node);
}

} // namespace

CellRef VPLCompiler::compileImportedArgument(const std::string &verb,
                                             const std::size_t index,
                                             const std::size_t count,
                                             const AstNode &argument) {
  const auto found = importedVerbs_.find(verb);
  // A signature says which argument is a function to call, and an import's
  // name stands for one there.
  const zigzag::vortex::abi::SignatureType *function = nullptr;
  if (found != importedVerbs_.end())
    if (const auto &signature = found->second.forArguments(count).signature;
        signature && index < signature->parameters.size() &&
        signature->parameters[index].type.kind ==
            zigzag::vortex::abi::SignatureType::Kind::Function)
      function = &signature->parameters[index].type;
  if (function != nullptr)
    if (const auto *name = nameAlone(argument); name != nullptr) {
      if (importRequests_.contains(name->name()))
        return compileNamedFunction(name->name(), *function);
      if (isWrittenFunction(name->name()))
        return compileWritten(name->name(), function->parts.size() - 1);
    }
  if (const auto *own = dynamic_cast<const VerbExpr *>(&argument))
    return compileVerbFunction(own->verb(), function);
  if (found != importedVerbs_.end() && found->second.link.predicate())
    if (const auto *name = dynamic_cast<const IdentifierExpr *>(&argument);
        name != nullptr && name->name() == zigzag::vortex::abi::kOpenArgument) {
      const CellRef open = core_.arena().makeCell();
      emitOutput(emitOp(OpcodeKind::MakeVar, "#OPEN_ARGUMENT"), open);
      return open;
    }
  // What one import answers straight to another keeps its cell and its links.
  // A lazy answer is read, as compileNode does.
  if (const auto called = compileImportedCall(argument, 0, true)) {
    if (!lazyLists_.contains(*called)) return *called;
    LowerContext ctx(*this);
    return lower::readLazyList(ctx, *called, std::nullopt);
  }
  return requireCompiledCell(compileNode(argument));
}

std::optional<CellRef>
VPLCompiler::compileImportedCall(const AstNode &node, const std::int64_t limit,
                                 const bool handOver) {
  const AstNode *verb = nullptr;
  std::vector<const AstNode *> arguments;
  if (const auto *monadic = dynamic_cast<const MonadicExpr *>(&node)) {
    verb = monadic->customVerb().get();
    if (monadic->right()) arguments = {monadic->right().get()};
  } else if (const auto *dyadic = dynamic_cast<const DyadicExpr *>(&node)) {
    verb      = dyadic->customVerb().get();
    arguments = {dyadic->left().get(), dyadic->right().get()};
  } else if (const auto *bracketed =
                 dynamic_cast<const IndexingExpr *>(&node)) {
    verb = bracketed->target().get();
    for (const auto &argument : bracketed->indices())
      arguments.push_back(argument.get());
  }
  const auto *name = dynamic_cast<const IdentifierExpr *>(verb);
  if (name == nullptr ||
      (!importedVerbs_.contains(name->name()) && !isOperandName(name->name()) &&
       !isWrittenFunction(name->name())))
    return std::nullopt;
  if (std::ranges::contains(arguments, nullptr))
    throw std::invalid_argument("VPL verb " + name->name() +
                                " is called with an argument missing");
  std::vector<CellRef> operands;
  for (std::size_t index = 0; index < arguments.size(); ++index)
    operands.push_back(compileImportedArgument(
        name->name(), index, arguments.size(), *arguments[index]));
  LowerContext ctx(*this);
  // `⍺⍺` alone is the function itself, to pass on or answer; `⍺⍺[]` calls it.
  if (dynamic_cast<const IndexingExpr *>(&node) == nullptr && operands.empty())
    if (const auto given = ctx.operand(name->name())) return given;
  return lower::lowerImportedCall(ctx, name->name(), operands, limit, handOver);
}

std::optional<CellRef> VPLCompiler::compileFirst(const AstNode &node,
                                                 const std::int64_t limit) {
  if (const auto called = compileImportedCall(node, limit)) return called;
  return compileReached(node);
}

std::optional<CellRef> VPLCompiler::compileMonadic(const MonadicExpr &expr) {
  if (expr.hasCustomVerb()) {
    LowerContext ctx(*this);
    if (const auto called = compileImportedCall(expr, 0)) return called;
    if (const auto *adv =
            dynamic_cast<const AdverbExpr *>(expr.customVerb().get()))
      if (const auto *imported =
              dynamic_cast<const IdentifierExpr *>(adv->operand().get())) {
        const auto operand = requireCompiledCell(compileNode(*expr.right()));
        return adv->adverb() == TokenKind::Each
                   ? lower::lowerImportedEach(ctx, imported->name(), operand)
                   : lower::lowerImportedFold(ctx, imported->name(), operand,
                                              adv->adverb() == TokenKind::Scan);
      }
    if (const auto *adv =
            dynamic_cast<const AdverbExpr *>(expr.customVerb().get());
        adv != nullptr && adv->adverb() == TokenKind::Each) {
      return lower::lowerEachMonadic(ctx, expr, *adv);
    }
    if (const auto *conj =
            dynamic_cast<const ConjunctionExpr *>(expr.customVerb().get())) {
      if (conj->conjunction() == TokenKind::OuterProduct) {
        return lower::lowerOuterProductMonadic(ctx, expr, *conj);
      }
      return lower::lowerConjunctionMonadic(ctx, expr, *conj);
    }
    return lower::lowerFoldMonadic(ctx, expr);
  }

  {
    LowerContext ctx(*this);
    switch (expr.verb()) {
    case TokenKind::Iota:
      return lower::lowerIotaMonadic(ctx, expr);
    case TokenKind::Rho:
      return lower::lowerRhoMonadic(ctx, expr);
    case TokenKind::Transpose:
      return lower::lowerTransposeMonadic(ctx, expr);
    case TokenKind::ReverseFirst:
    case TokenKind::ReverseLast:
      return lower::lowerReverseMonadic(ctx, expr);
    case TokenKind::Power:
      return lower::lowerPowerMonadic(ctx, expr);
    case TokenKind::Times:
      return lower::lowerSignumMonadic(ctx, expr);
    case TokenKind::Floor:
      return lower::lowerFloorMonadic(ctx, expr);
    case TokenKind::Ceiling:
      return lower::lowerCeilingMonadic(ctx, expr);
    case TokenKind::Catenate:
      return lower::lowerRavelMonadic(ctx, expr);
    case TokenKind::Enclose:
      return lower::lowerEncloseMonadic(ctx, expr);
    case TokenKind::Disclose:
      return lower::lowerDiscloseMonadic(ctx, expr);
    default:
      break;
    }
  }

  if (!expr.right())
    throw std::invalid_argument("VPL monadic verb requires an operand");

  const std::optional<CellRef> rCell = compileNode(*expr.right());
  if (!rCell)
    throw std::invalid_argument("VPL monadic operand has no VM result");

  {
    LowerContext ctx(*this);
    switch (expr.verb()) {
    case TokenKind::Tally:
      return lower::lowerTallyMonadic(ctx, expr, *rCell);
    case TokenKind::GradeUp:
    case TokenKind::GradeDown:
      return lower::lowerGradeMonadic(ctx, expr, *rCell);
    case TokenKind::Where:
      return lower::lowerWhereMonadic(ctx, expr, *rCell);
    case TokenKind::Match:
      return lower::lowerMatchMonadic(ctx, expr, *rCell);
    case TokenKind::Hypertime:
      return lower::lowerHypertimeMonadic(ctx, expr, *rCell);
    case TokenKind::Transclude:
      return lower::lowerTranscludeMonadic(ctx, expr, *rCell);
    case TokenKind::Scrub:
      return lower::lowerScrubMonadic(ctx, expr, *rCell);
    default:
      break;
    }
    const bool isRank = rankAxes_.contains(*rCell);
    const bool isSpecial =
        dimensionValues_.contains(*rCell) || enclosedCells_.contains(*rCell);
    if (expr.verb() != TokenKind::Plus && (isRank || isSpecial)) {
      switch (expr.verb()) {
      case TokenKind::Minus:
      case TokenKind::Magnitude:
      case TokenKind::Not:
      case TokenKind::Divide:
        return lower::lowerMonadicArithmeticOnRank(ctx, expr, *rCell);
      default:
        // No card owns this verb on a rank (Member, Take, Drop, Compress,
        // comparisons, ... used monadically): keep today's refusal.
        lower::refuse(lower::msg::monadicOnRank);
      }
    }
  }

  switch (expr.verb()) {
  case TokenKind::Plus:
    // Identity
    return rCell;

  // A scalar operand only: a rank, an empty one included, took the
  // elementwise walk above, so Neg, Abs and Not always carry their input.
  case TokenKind::Minus: {
    LowerContext guardCtx(*this);
    lower::assertNumeric(guardCtx, *rCell, "#NEG_NUMBER",
                         lower::textArithmeticMessage(TokenKind::Minus));
    CellRef op  = emitOp(OpcodeKind::Neg, "#NEG");
    CellRef out = core_.arena().makeCell();
    emitInput(op, *rCell);
    emitOutput(op, out);
    return out;
  }
  case TokenKind::Magnitude: {
    LowerContext guardCtx(*this);
    lower::assertNumeric(guardCtx, *rCell, "#ABS_NUMBER",
                         lower::textArithmeticMessage(TokenKind::Magnitude));
    CellRef op  = emitOp(OpcodeKind::Abs, "#ABS");
    CellRef out = core_.arena().makeCell();
    emitInput(op, *rCell);
    emitOutput(op, out);
    return out;
  }
  case TokenKind::Not: {
    LowerContext scalarCtx(*this);
    return lower::emitNot(scalarCtx, *rCell);
  }
  case TokenKind::Divide: {
    // Reciprocal on doubles, refusing a zero and text as the dyadic form does.
    LowerContext scalarCtx(*this);
    lower::assertNumeric(scalarCtx, *rCell, "#RECIPROCAL_NUMBER",
                         lower::textArithmeticMessage(TokenKind::Divide));
    return lower::emitReciprocal(scalarCtx, *rCell);
  }
  default:
    lower::refuse(lower::msg::monadicUnsupported);
  }
}

CellRef VPLCompiler::compileDyadic(const DyadicExpr &expr) {
  LowerContext ctx(*this);
  // A custom verb has verb() == Error, so the plain-verb list below never
  // matches it. Its operands are compiled and checked in the same order as for
  // a plain verb, so every message is the one the generic path always gave.
  if (!expr.hasCustomVerb()) {
    switch (expr.verb()) {
    case TokenKind::Iota:
      return lower::lowerIotaDyadic(ctx, expr);
    case TokenKind::Rho:
      return isDimensionOperand(expr.right().get())
                 ? lower::lowerRhoViewDyadic(ctx, expr)
                 : lower::lowerRhoDyadic(ctx, expr);
    case TokenKind::Take:
      return lower::lowerTakeDyadic(ctx, expr);
    case TokenKind::Drop:
      return lower::lowerDropDyadic(ctx, expr);
    case TokenKind::Power:
      return lower::lowerPowerDyadic(ctx, expr);
    case TokenKind::Catenate:
      return lower::lowerCatenateDyadic(ctx, expr);
    case TokenKind::Scrub:
      return lower::lowerScrubDyadic(ctx, expr);
    default:
      break;
    }
  }

  if (!expr.left() || !expr.right())
    throw std::invalid_argument("VPL dyadic verb requires two operands");
  if (const auto called = compileImportedCall(expr, 0)) return *called;
  const auto lCell = compileNode(*expr.left());
  const auto rCell = compileNode(*expr.right());
  if (!lCell || !rCell)
    throw std::invalid_argument("VPL dyadic operands must compile to values");

  // A text literal is no operand of arithmetic: the VM would read "x" as 0.
  if (!expr.hasCustomVerb() && lower::isArithmeticVerb(expr.verb())) {
    for (const auto *side : {expr.left().get(), expr.right().get()}) {
      if (const auto *scalar = dynamic_cast<const ScalarExpr *>(side);
          scalar != nullptr && scalar->isString()) {
        lower::refuse(lower::textArithmeticMessage(expr.verb()));
      }
    }
  }

  if (expr.hasCustomVerb()) {
    const AstNode *custom = expr.customVerb().get();
    if (const auto *adv = dynamic_cast<const AdverbExpr *>(custom)) {
      if (adv->adverb() == TokenKind::Each)
        return lower::lowerEachDyadic(ctx, expr, *adv, *lCell, *rCell);
      if (adv->adverb() == TokenKind::Reduce ||
          adv->adverb() == TokenKind::Scan)
        return lower::lowerFoldDyadic(ctx, expr, *adv, *lCell, *rCell);
    } else if (const auto *conj =
                   dynamic_cast<const ConjunctionExpr *>(custom)) {
      if (conj->conjunction() == TokenKind::OuterProduct)
        return lower::lowerOuterProductDyadic(ctx, expr, *conj, *lCell, *rCell);
      return lower::lowerConjunctionDyadic(ctx, expr, *conj, *lCell, *rCell);
    }
    // An adverb no card owns (Compress used as an adverb): today's refusal.
    if (rankAxes_.contains(*lCell) || rankAxes_.contains(*rCell)) {
      lower::refuse(lower::msg::dyadicOnRank);
    }
    lower::refuse(lower::msg::dyadicUnsupported);
  }

  switch (expr.verb()) {
  case TokenKind::Transpose:
    return lower::lowerTransposeDyadic(ctx, expr, *lCell, *rCell);
  case TokenKind::Member:
    return lower::lowerMemberDyadic(ctx, expr, *lCell, *rCell);
  case TokenKind::Match:
    return lower::lowerMatchDyadic(ctx, expr, *lCell, *rCell);
  case TokenKind::Compress:
    return lower::lowerCompressDyadic(ctx, expr, *lCell, *rCell);
  default:
    break;
  }
  const bool hasRank = rankAxes_.contains(*lCell) || rankAxes_.contains(*rCell);
  const bool hasSpecial =
      dimensionValues_.contains(*lCell) || dimensionValues_.contains(*rCell) ||
      enclosedCells_.contains(*lCell) || enclosedCells_.contains(*rCell);
  if (hasRank || hasSpecial) {
    switch (expr.verb()) {
    case TokenKind::Plus:
    case TokenKind::Minus:
    case TokenKind::Times:
    case TokenKind::Divide:
    case TokenKind::Magnitude:
    case TokenKind::Ceiling:
    case TokenKind::Floor:
    case TokenKind::Equal:
    case TokenKind::NotEqual:
    case TokenKind::LessThan:
    case TokenKind::LessEqual:
    case TokenKind::GreaterThan:
    case TokenKind::GreaterEqual:
    case TokenKind::And:
    case TokenKind::Or:
      return lower::lowerDyadicArithmeticOnRank(ctx, expr, *lCell, *rCell);
    default:
      // No card owns this verb on ranks (Where, Tally, Hypertime, ...):
      // keep today's refusal, naming the verb.
      lower::refuse(lower::namedRefusal(lower::msg::dyadicOnRank,
                                        tokenKindToString(expr.verb())));
    }
  }

  const auto scalarVerb = lower::scalarDyadicVerb(expr.verb());
  if (!scalarVerb) {
    lower::refuse(lower::namedRefusal(lower::msg::dyadicUnsupported,
                                      tokenKindToString(expr.verb())));
  }
  return lower::emitScalarDyadic(ctx, expr.verb(), *scalarVerb, *lCell, *rCell);
}

CellRef VPLCompiler::compileAdverb(const AdverbExpr &expr) {
  (void)expr;
  throw std::invalid_argument("unsupported VPL adverb in VM compiler");
}

CellRef VPLCompiler::compileConjunction(const ConjunctionExpr &expr) {
  LowerContext ctx(*this);
  return lower::lowerConjunctionExpr(ctx, expr);
}

std::optional<CellRef> VPLCompiler::compileIndexing(const IndexingExpr &expr) {
  if (const auto called = compileImportedCall(expr, 0)) return called;
  LowerContext ctx(*this);
  return lower::lowerIndexing(ctx, expr);
}

std::optional<CellRef> VPLCompiler::compileQuad(const QuadExpr &expr) {
  LowerContext ctx(*this);
  return lower::lowerQuad(ctx, expr);
}

CellRef VPLCompiler::linkAsExecutable(CellRef entryOp) {
  // Link posward off home along +d.spin
  zigzag::expectWritten(
      core_.arena().link(core_.home(), core_.dims().spin, false, entryOp));
  // Spawn main execution cursor
  return vm_.spawnCursor(entryOp, "main");
}

CompilationResult VPLCompiler::compile(const Program &program,
                                       const CompilationOptions &options) {
  skippedVersions_.clear();
  refusal_.clear();
  auto result = compileOnce(program, options);
  // A function that has no meaning for one shape of its arguments, as an index
  // into a single value has none, is one for the other shapes. One that has
  // none for any says so, which is no meaning for the function around it.
  while (!result.success && !version_.empty() &&
         skippedVersions_.insert(version_).second)
    result = compileOnce(program, options);
  return result;
}

void VPLCompiler::start(const CompilationOptions &options) {
  entryOp_.reset();
  currentOp_.reset();
  varBindings_.clear();
  varAxes_.clear();
  varReversed_.clear();
  varBounds_.clear();
  lazyLists_.clear();
  rankAxes_.clear();
  rankReversed_.clear();
  rankBounds_.clear();
  rankDependencies_.clear();
  cellDependencies_.clear();
  assignedBindings_.clear();
  enclosedCells_.clear();
  handedOver_.clear();
  writtenValues_.clear();
  dimensionValues_.clear();
  varEnclosed_.clear();
  varDimensionValues_.clear();
  printRequested_     = false;
  lastResultEnclosed_ = false;
  lastResultDimensionValues_.reset();
  lastResultCells_.clear();
  lastResultAxes_.clear();
  lastResultReversed_.clear();
  lastResultBounds_.clear();
  lastResultDependencies_.clear();
  version_.clear();
  innerCode_.clear();
  inWritten_ = false;

  for (const auto &[name, binding] : options.initialBindings) {
    std::optional<CellRef> cell = binding.origin();
    if (!cell && binding.isScalar()) {
      if (binding.isString()) {
        cell = emitConstant(binding.scalarString());
      } else if (binding.isFloat()) {
        cell = emitConstant(binding.scalarFloat());
      } else {
        cell = emitConstant(binding.scalarInt());
      }
    }
    if (binding.isDimensions()) {
      varBindings_[name].reset();
      varDimensionValues_[name] = binding.axes();
      continue;
    }
    varBindings_[name]                    = cell;
    varAxes_[name]                        = binding.axes();
    std::vector<CellRef> rankDependencies = binding.dependencies();
    if (cell) {
      auto members = binding.collectCells(core_.arena());
      if (members.empty()) members.push_back(*cell);
      for (const auto member : members) {
        core_.arena().consumeWork();
        std::vector<CellRef> memberDependencies;
        if (binding.axes().empty()) {
          memberDependencies = binding.dependencies();
        }
        if (core_.arena().resolveForeign(member)) {
          const std::vector<CellRef> source{member};
          mergeDependencies(memberDependencies, source);
        }
        if (!memberDependencies.empty()) {
          mergeDependencies(cellDependencies_[member], memberDependencies);
        }
        mergeDependencies(rankDependencies, memberDependencies);
      }
      if (!binding.axes().empty()) {
        rankDependencies_[*cell] = std::move(rankDependencies);
      }
    }
    if (cell && !binding.axes().empty()) {
      rankAxes_[*cell] = binding.axes();
      if (!binding.reversed().empty()) {
        rankReversed_[*cell] = binding.reversed();
        varReversed_[name]   = binding.reversed();
      }
      // A stored bound is the bound cell itself, used as its own register as
      // an origin is.
      if (!binding.bounds().empty()) {
        rankBounds_[*cell] = binding.bounds();
        varBounds_[name]   = binding.bounds();
      }
    }
    // A name from an earlier program may still hold a list lazily: its cell
    // holds a reference to it.
    if (cell && binding.axes().empty() && vm_.heldValue(*cell) != *cell)
      lazyLists_.insert_or_assign(*cell, name);
    if (cell && binding.isEnclosed()) {
      enclosedCells_.insert(*cell);
      varEnclosed_.insert(name);
    }
  }
}

void VPLCompiler::compileResult(const Program &program) {
  const auto resultCell = compileProgram(program);
  if (!lastResultCells_.empty() || !resultCell) return;
  lastResultCells_.push_back(*resultCell);
  if (const auto axes = rankAxes_.find(*resultCell); axes != rankAxes_.end())
    lastResultAxes_ = axes->second;
  if (const auto flags = rankReversed_.find(*resultCell);
      flags != rankReversed_.end())
    lastResultReversed_ = flags->second;
  if (const auto stops = rankBounds_.find(*resultCell);
      stops != rankBounds_.end())
    lastResultBounds_ = stops->second;
  lastResultDependencies_ = rankDependenciesOf(*resultCell);
  recordResultFacts(*resultCell);
}

CompilationResult VPLCompiler::compileOnce(const Program &program,
                                           const CompilationOptions &options) {
  // The module and payload dimensions are minted before the compilation's
  // mark, which a refusal releases and so would un-name them (§6.2).
  std::optional<ViewPayloadDimensions> viewFields;
  if (options.module) {
    if (const auto dims = zigzag::vortex::abi::ensureModuleDimensions(core_);
        !dims)
      return CompilationResult{
          .success          = false,
          .entryOpcode      = std::nullopt,
          .errorMessage     = "Compilation error: " + dims.error().message,
          .generatedOpcodes = {},
          .disassembly      = "",
      };
    viewFields = ensureViewPayloadDimensions(core_);
  }
  zigzag::vortex::AssemblyTransaction transaction(vm_);
  allOps_.clear();
  pendingLinkSites_.clear();
  importedVerbs_.clear();
  optimize_       = options.optimize;
  buildingModule_ = options.module.has_value();
  written_        = &program.functions();
  mayHoldTerms_   = !options.initialBindings.empty() ||
                  !program.imports().empty() || !written_->empty();
  start(options);

  try {
    resolveImports(program);
    std::optional<CellRef> terminal;
    std::optional<CellRef> cursor;
    // A module is read through the module ABI, so nothing links it off
    // home: a link to home would put home in its closure (§6.4).
    std::optional<ModuleParts> parts;
    if (options.module) {
      parts    = compileModule(program, options, viewFields.value());
      terminal = parts->halt;
    } else {
      compileResult(program);
      // Halt is a 0-in/0-out terminal. The program's results travel in
      // resultSlots, not through an operand wing on the Halt.
      terminal = emitOp(OpcodeKind::Halt, "#HALT");
      cursor   = linkAsExecutable(entryOp_.value());
    }

    std::string dis = disassemble(entryOp_);
    CompilationResult result{
        .success               = true,
        .entryOpcode           = entryOp_,
        .errorMessage          = "",
        .generatedOpcodes      = allOps_,
        .disassembly           = std::move(dis),
        .terminalOpcode        = terminal,
        .cursor                = cursor,
        .resultSlots           = lastResultCells_,
        .resultAxes            = lastResultAxes_,
        .resultReversed        = lastResultReversed_,
        .resultBounds          = lastResultBounds_,
        .resultDependencies    = lastResultDependencies_,
        .cellDependencies      = cellDependencies_,
        .assignedBindings      = assignedBindings_,
        .resultEnclosed        = lastResultEnclosed_,
        .resultPrint           = printRequested_,
        .resultDimensionValues = lastResultDimensionValues_,
        .module =
            parts ? std::optional{std::move(parts->module)} : std::nullopt,
        .leftOut = parts ? std::move(parts->leftOut)
                         : std::vector<zigzag::vortex::abi::LeftOut>{},
    };
    transaction.commit();
    return result;
  } catch (const std::exception &err) {
    refusal_ = err.what();
    entryOp_.reset();
    currentOp_.reset();
    allOps_.clear();
    lastResultCells_.clear();
    lastResultAxes_.clear();
    lastResultReversed_.clear();
    lastResultDependencies_.clear();
    cellDependencies_.clear();
    rankDependencies_.clear();
    assignedBindings_.clear();
    enclosedCells_.clear();
    dimensionValues_.clear();
    lastResultEnclosed_ = false;
    lastResultDimensionValues_.reset();
    printRequested_ = false;
    return CompilationResult{
        .success          = false,
        .entryOpcode      = std::nullopt,
        .errorMessage     = std::string("Compilation error: ") + err.what(),
        .generatedOpcodes = {},
        .disassembly      = "",
    };
  }
}

CompilationResult VPLCompiler::compile(const AstNode &ast,
                                       const CompilationOptions &options) {
  if (const auto *prog = dynamic_cast<const Program *>(&ast)) {
    return compile(*prog, options);
  }
  std::vector<std::shared_ptr<AstNode>> exprs;
  exprs.push_back(
      std::shared_ptr<AstNode>(const_cast<AstNode *>(&ast), [](AstNode *) {}));
  Program prog(ast.location(), std::move(exprs));
  return compile(prog, options);
}

CompilationResult VPLCompiler::compile(std::string_view source,
                                       const CompilationOptions &options) {
  try {
    Parser parser(source, importedValues(vm_));
    auto program = parser.parseProgram();
    if (!program) {
      return CompilationResult{
          .success          = false,
          .entryOpcode      = std::nullopt,
          .errorMessage     = "Parser returned null AST",
          .generatedOpcodes = {},
          .disassembly      = "",
      };
    }
    return compile(*program, options);
  } catch (const std::exception &err) {
    return CompilationResult{
        .success          = false,
        .entryOpcode      = std::nullopt,
        .errorMessage     = std::string("Compilation error: ") + err.what(),
        .generatedOpcodes = {},
        .disassembly      = "",
    };
  }
}

std::string VPLCompiler::disassemble(std::optional<CellRef> entryOp,
                                     std::size_t maxInstructions) const {
  if (!entryOp) return "(empty opcode stream)";

  std::ostringstream out;
  CellRef cur = *entryOp;
  std::unordered_set<CellRef> visited;

  while (maxInstructions-- > 0) {
    if (!visited.insert(cur).second) {
      out << "  ... (cycle detected to cell " << cur << ")\n";
      break;
    }

    auto kindOpt                = vm_.getOpcodeKind(cur);
    const std::string_view mnem = kindOpt
                                      ? zigzag::vortex::opcodeMnemonic(*kindOpt)
                                      : zigzag::vortex::unnamedOpcodeText;

    std::string label = core_.arena().textOf(cur);

    out << "  [0x" << std::hex << std::setw(4) << std::setfill('0') << cur
        << std::dec << "] #" << std::left << std::setw(8) << std::setfill(' ')
        << mnem;

    if (!label.empty()) {
      out << " \"" << label << "\"";
    }

    // Inputs
    std::vector<CellRef> inCells = core_.inputsOf(cur);
    if (!inCells.empty()) {
      out << " in: [";
      for (std::size_t i = 0; i < inCells.size(); ++i) {
        if (i > 0) out << ", ";
        CellRef inC = inCells[i];
        out << "c#" << inC;
        std::string txt = core_.arena().textOf(inC);
        if (!txt.empty()) {
          out << "(\"" << txt << "\")";
        } else if (auto iVal = core_.arena().asInt64(inC)) {
          out << "(" << *iVal << ")";
        } else if (auto dVal = core_.arena().asDouble(inC)) {
          out << "(" << *dVal << ")";
        }
      }
      out << "]";
    }

    // Outputs
    std::vector<CellRef> outCells = core_.outputsOf(cur);
    if (!outCells.empty()) {
      out << " -> out: [";
      for (std::size_t i = 0; i < outCells.size(); ++i) {
        if (i > 0) out << ", ";
        out << "c#" << outCells[i];
      }
      out << "]";
    }

    out << "\n";

    const auto next = core_.arena().linked(cur, core_.dims().spin, false);
    if (!next) break;
    cur = *next;
  }

  return out.str();
}

std::string VPLCompiler::renderAST(const AstNode &node) {
  std::ostringstream oss;
  formatASTNode(oss, node, "", true);
  return oss.str();
}

xanadu::MicroversionId
VPLCompiler::exportToStore(xanadu::Store &store,
                           const xanadu::MicroversionId &parent) const {
  return zigzag::vortex::exportProgram(core_, vm_, allOps_, store,
                                       parent.isZero() ? std::nullopt
                                                       : std::optional{parent});
}

} // namespace xanadu::vpl
