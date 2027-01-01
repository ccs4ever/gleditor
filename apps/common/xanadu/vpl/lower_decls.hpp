/**
 * @file lower_decls.hpp
 * @brief Seams between the VPL compiler's dispatch and the per-card lowering
 *        files.
 *
 * compiler.cpp decides which verb or form it is looking at and calls exactly
 * one function declared here. Each function lives in its own lower_*.cpp, so a
 * card that lowers a verb edits only that file. Every function receives the
 * AST node plus whatever the dispatch site had already computed, and returns
 * what the site returns. Until its card lands, each one throws the message the
 * dispatch site threw before the split, under the same condition.
 *
 * Cards do not add members to VPLCompiler or functions to this header; if a
 * card needs another accessor on LowerContext, that is a finding to report.
 */
#ifndef COMMON_XANADU_VPL_LOWER_DECLS_HPP
#define COMMON_XANADU_VPL_LOWER_DECLS_HPP

#include <algorithm>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "common/xanadu/vpl/ast.hpp"
#include "common/xanadu/vpl/compiler.hpp"

namespace xanadu::vpl {

/**
 * Narrow public view of a VPLCompiler for the lowering files. Forwarders only:
 * no lowering policy lives here. Cheap to construct, so each dispatch site
 * makes its own.
 */
class LowerContext {
public:
  explicit LowerContext(VPLCompiler &compiler) noexcept : compiler_(compiler) {}

  [[nodiscard]] zigzag::vortex::VortexCore &core() const noexcept {
    return compiler_.core_;
  }
  [[nodiscard]] zigzag::vortex::VortexVM &vm() const noexcept {
    return compiler_.vm_;
  }
  [[nodiscard]] bool optimizing() const noexcept { return compiler_.optimize_; }

  // Compile a sub-expression through the full dispatch.
  std::optional<zigzag::CellRef> compileNode(const AstNode &node) const {
    return compiler_.compileNode(node);
  }
  /// compileNode, but a lazy list comes back unread: see isLazyList.
  std::optional<zigzag::CellRef> compileReached(const AstNode &node) const {
    return compiler_.compileReached(node);
  }
  [[nodiscard]] bool isLazyList(zigzag::CellRef cell) const {
    return compiler_.lazyLists_.contains(cell);
  }
  void markLazyList(zigzag::CellRef cell, std::string verb) const {
    compiler_.lazyLists_.insert_or_assign(cell, std::move(verb));
  }
  /// The verb that answered the lazy list @p cell.
  [[nodiscard]] const std::string &lazyListVerb(zigzag::CellRef cell) const {
    return compiler_.lazyLists_.at(cell);
  }

  // Emission. emitOp appends to the instruction chain at once; mintOpcode
  // makes an opcode that is not in the chain yet (a branch target), and
  // appendOpcode puts a minted one at the chain's tail.
  zigzag::CellRef emitOp(zigzag::vortex::OpcodeKind kind,
                         std::string_view label = {}) const {
    return compiler_.emitOp(kind, label);
  }
  zigzag::CellRef mintOpcode(zigzag::vortex::OpcodeKind kind,
                             std::string_view label = {}) const {
    return compiler_.mintOpcode(kind, label);
  }
  void appendOpcode(zigzag::CellRef op) const { compiler_.appendOpcode(op); }
  /// The program's first opcode.
  [[nodiscard]] zigzag::CellRef entryOpcode() const {
    return compiler_.entryOp_.value();
  }
  void emitInput(zigzag::CellRef op, zigzag::CellRef operand) const {
    compiler_.emitInput(op, operand);
  }
  void emitOutput(zigzag::CellRef op, zigzag::CellRef target) const {
    compiler_.emitOutput(op, target);
  }
  zigzag::CellRef emitConstant(
      const zigzag::vortex::CellValue &value,
      std::optional<zigzag::CellRef> designatedCell = std::nullopt) const {
    return compiler_.emitConstant(value, designatedCell);
  }
  zigzag::CellRef
  emitInputConstant(zigzag::CellRef op,
                    const zigzag::vortex::CellValue &value) const {
    return compiler_.emitInputConstant(op, value);
  }
  [[nodiscard]] zigzag::DimRef resolveDimension(std::string_view name) const {
    return compiler_.resolveDimension(name);
  }

  // Static array facts. Valence is axes().size(); a cell with no entry is a
  // scalar.
  [[nodiscard]] bool isRank(zigzag::CellRef cell) const {
    return compiler_.rankAxes_.contains(cell);
  }
  [[nodiscard]] const std::vector<zigzag::DirectedDim> *
  axesOf(zigzag::CellRef cell) const {
    const auto found = compiler_.rankAxes_.find(cell);
    return found == compiler_.rankAxes_.end() ? nullptr : &found->second;
  }
  /// Which axes of `cell` are read in reverse (parallel to axesOf), or nullptr
  /// when none is.
  [[nodiscard]] const AxisReversed *reversedOf(zigzag::CellRef cell) const {
    const auto found = compiler_.rankReversed_.find(cell);
    return found == compiler_.rankReversed_.end() ? nullptr : &found->second;
  }
  [[nodiscard]] bool isReversed(zigzag::CellRef cell, std::size_t index) const {
    const auto *flags = reversedOf(cell);
    return flags != nullptr && index < flags->size() && (*flags)[index];
  }
  /// The far-end bound register of axis `index` of `cell`, when it has one.
  [[nodiscard]] std::optional<zigzag::CellRef>
  boundOf(zigzag::CellRef cell, std::size_t index) const {
    const auto found = compiler_.rankBounds_.find(cell);
    if (found == compiler_.rankBounds_.end() || index >= found->second.size()) {
      return std::nullopt;
    }
    return found->second[index];
  }
  [[nodiscard]] bool isBounded(zigzag::CellRef cell) const {
    return compiler_.rankBounds_.contains(cell);
  }
  [[nodiscard]] const AxisBounds *boundsOf(zigzag::CellRef cell) const {
    const auto found = compiler_.rankBounds_.find(cell);
    return found == compiler_.rankBounds_.end() ? nullptr : &found->second;
  }
  [[nodiscard]] std::size_t valenceOf(zigzag::CellRef cell) const {
    const auto *axes = axesOf(cell);
    return axes == nullptr ? 0U : axes->size();
  }
  /// Makes @p cell stand for @p answer, which only another call takes: the
  /// cells themselves, not copies of their values.
  void handOver(zigzag::CellRef cell, const HandedOver answer) const {
    compiler_.handedOver_.insert_or_assign(cell, answer);
  }
  /// The answer handOver() made @p cell stand for.
  [[nodiscard]] std::optional<HandedOver>
  handedOver(zigzag::CellRef cell) const {
    const auto found = compiler_.handedOver_.find(cell);
    return found == compiler_.handedOver_.end() ? std::nullopt
                                                : std::optional{found->second};
  }
  [[nodiscard]] bool isEnclosed(zigzag::CellRef cell) const {
    return compiler_.enclosedCells_.contains(cell);
  }
  void markEnclosed(zigzag::CellRef cell) const {
    compiler_.enclosedCells_.insert(cell);
  }
  [[nodiscard]] const std::vector<zigzag::DirectedDim> *
  dimensionValuesOf(zigzag::CellRef cell) const {
    const auto found = compiler_.dimensionValues_.find(cell);
    return found == compiler_.dimensionValues_.end() ? nullptr : &found->second;
  }
  void setDimensionValues(zigzag::CellRef cell,
                          std::vector<zigzag::DirectedDim> dims) const {
    compiler_.dimensionValues_[cell] = std::move(dims);
  }
  /// Whether a cell of an array may stand for another language's term: the
  /// program imports, or goes on from one that may have.
  [[nodiscard]] bool mayHoldTerms() const noexcept {
    return compiler_.mayHoldTerms_;
  }
  /// compileNode() of @p node, asking an imported verb it calls for its first
  /// @p limit answers only.
  std::optional<zigzag::CellRef> compileFirst(const AstNode &node,
                                              std::int64_t limit) const {
    return compiler_.compileFirst(node, limit);
  }
  /// The export an `import` bound to `name`, or nullptr.
  [[nodiscard]] const zigzag::vortex::abi::ImportTarget *
  importedVerb(const std::string &name) const {
    const auto found = compiler_.importedVerbs_.find(name);
    return found == compiler_.importedVerbs_.end() ? nullptr : &found->second;
  }
  /// The cell of the function a caller passed as @p name, `⍺⍺` or `⍵⍵`, or of
  /// the one written in braces, made for a call with @p arguments where that is
  /// known; nothing for another name, or in a program no other calls.
  [[nodiscard]] std::optional<zigzag::CellRef>
  operand(const std::string &name,
          const std::optional<std::size_t> arguments = std::nullopt) const {
    if (isWrittenFunction(name))
      return compiler_.compileWritten(name, arguments);
    if (!isOperandName(name)) return std::nullopt;
    const auto found = compiler_.varBindings_.find(name);
    return found == compiler_.varBindings_.end() ? std::nullopt : found->second;
  }
  /// What the function in braces that @p cell holds answers; nullptr where it
  /// is not known to hold one.
  [[nodiscard]] const WrittenAnswers *
  writtenAnswers(const zigzag::CellRef cell) const {
    const auto found = compiler_.writtenValues_.find(cell);
    return found == compiler_.writtenValues_.end() ? nullptr : &found->second;
  }
  /// Whether what is compiled now is the body of a function in braces.
  [[nodiscard]] bool inWritten() const noexcept { return compiler_.inWritten_; }
  /// True when the compilation builds a module, whose calls link.
  [[nodiscard]] bool buildingModule() const noexcept {
    return compiler_.buildingModule_;
  }
  /// Records that `holder` is a LinkedCall's link site for `key` of `id`.
  void addLinkSite(zigzag::CellRef holder,
                   const zigzag::vortex::abi::ModuleId &id,
                   const zigzag::vortex::abi::ExportKey &key) const {
    compiler_.pendingLinkSites_.push_back(
        {.holder = holder, .id = id, .key = key});
  }
  /// Records that the program asked for `⎕ x`; surfaces as
  /// CompilationResult::resultPrint.
  void requestPrint() const { compiler_.printRequested_ = true; }

  // The side tables themselves, for code that already writes them directly.
  std::unordered_map<zigzag::CellRef, std::vector<zigzag::DirectedDim>> &
  rankAxes() const {
    return compiler_.rankAxes_;
  }
  std::unordered_map<zigzag::CellRef, AxisReversed> &rankReversed() const {
    return compiler_.rankReversed_;
  }
  std::unordered_map<zigzag::CellRef, AxisBounds> &rankBounds() const {
    return compiler_.rankBounds_;
  }
  std::unordered_map<zigzag::CellRef, std::vector<zigzag::CellRef>> &
  rankDependencies() const {
    return compiler_.rankDependencies_;
  }
  std::unordered_map<zigzag::CellRef, std::vector<zigzag::CellRef>> &
  cellDependencies() const {
    return compiler_.cellDependencies_;
  }
  [[nodiscard]] std::vector<zigzag::CellRef>
  dependenciesOf(zigzag::CellRef cell) const {
    return compiler_.dependenciesOf(cell);
  }
  [[nodiscard]] std::vector<zigzag::CellRef>
  rankDependenciesOf(zigzag::CellRef cell) const {
    return compiler_.rankDependenciesOf(cell);
  }

private:
  VPLCompiler &compiler_;
};

/// Appends the cells of `from` that `into` lacks, keeping first-seen order.
inline void mergeDependencies(std::vector<zigzag::CellRef> &into,
                              const std::vector<zigzag::CellRef> &from) {
  for (const auto cell : from) {
    if (std::ranges::find(into, cell) == into.end()) into.push_back(cell);
  }
}

inline zigzag::CellRef
requireCompiledCell(const std::optional<zigzag::CellRef> result) {
  if (!result) {
    throw std::invalid_argument("VPL expression has no compiled cell");
  }
  return *result;
}

/// True for a bare dimension (`d.1`) or a nonempty vector of dimensions
/// (`(d.1 d.2 d.3)`): the right operand shape of the view form of dyadic ⍴.
[[nodiscard]] inline bool isDimensionOperand(const AstNode *node) {
  if (node == nullptr) return false;
  if (dynamic_cast<const DimensionExpr *>(node) != nullptr) return true;
  const auto *vec = dynamic_cast<const VectorExpr *>(node);
  if (vec == nullptr || vec->elements().empty()) return false;
  return std::ranges::all_of(vec->elements(), [](const auto &element) {
    return element && dynamic_cast<const DimensionExpr *>(element.get());
  });
}

namespace lower {

using zigzag::CellRef;
using Maybe = std::optional<zigzag::CellRef>;

/// The refusal texts shared by many stubs. One copy each, so a card cannot
/// drift a duplicate; tests match substrings of these.
namespace msg {
inline constexpr std::string_view monadicUnsupported =
    "unsupported VPL monadic verb in VM compiler";
inline constexpr std::string_view monadicOnRank =
    "VPL scalar monadic arithmetic on a rank requires array lowering";
inline constexpr std::string_view dyadicUnsupported =
    "unsupported VPL dyadic verb in VM compiler";
inline constexpr std::string_view dyadicOnRank =
    "VPL scalar dyadic arithmetic on ranks requires array lowering";
inline constexpr std::string_view customUnsupported =
    "unsupported VPL custom verb in VM compiler";
inline constexpr std::string_view reduceScanVerbs =
    "VPL VM reduce/scan supports only +, *, maximum, minimum, and, and or";
inline constexpr std::string_view eachUnsupported =
    "VPL VM each adverb is unsupported";
inline constexpr std::string_view dimensionValues =
    "VPL dimension values require typed-handle VM lowering";
inline constexpr std::string_view indexing =
    "VPL indexing is unsupported by the VM";
inline constexpr std::string_view conjunctions =
    "VPL conjunctions are unsupported by the VM";
inline constexpr std::string_view quad = "VPL quad IO is unsupported by the VM";
inline constexpr std::string_view notNeedsTruth =
    "VPL not (~) takes 0 and 1 only (DOMAIN ERROR)";
inline constexpr std::string_view nestedRanks =
    "VPL strand of ranks (a nested array) is unsupported by the VM: it awaits "
    "enclose-based nesting, and joining ranks takes ,";
} // namespace msg

[[noreturn]] inline void refuse(std::string_view message) {
  throw std::invalid_argument(std::string(message));
}

/// A shared refusal text with the verb it was raised for appended, so the
/// message names the form; tests still match the shared text as a substring.
[[nodiscard]] inline std::string namedRefusal(std::string_view message,
                                              std::string_view verb) {
  return std::string(message) + ": " + std::string(verb);
}

/// Post-operand monadic refusal: the rank message for a rank operand, else the
/// generic unsupported-verb message.
[[noreturn]] inline void refuseMonadicOperand(const LowerContext &ctx,
                                              CellRef operand) {
  refuse(ctx.isRank(operand) ? msg::monadicOnRank : msg::monadicUnsupported);
}

/// Post-operand dyadic refusal: the rank message if either operand is a rank.
[[noreturn]] inline void refuseDyadicOperands(const LowerContext &ctx,
                                              CellRef left, CellRef right) {
  refuse(ctx.isRank(left) || ctx.isRank(right) ? msg::dyadicOnRank
                                               : msg::dyadicUnsupported);
}

// ---------------------------------------------------------------------------
// Monadic verbs refused before the operand is compiled (compileMonadic).
// The stub receives the unevaluated node: compile expr.right() yourself.
// ---------------------------------------------------------------------------
Maybe lowerIotaMonadic(LowerContext &ctx, const MonadicExpr &expr);      // V3
Maybe lowerRhoMonadic(LowerContext &ctx, const MonadicExpr &expr);       // V3
Maybe lowerTransposeMonadic(LowerContext &ctx, const MonadicExpr &expr); // V4
/// ReverseFirst (⌽) and ReverseLast (⊖); tell them apart by expr.verb().
Maybe lowerReverseMonadic(LowerContext &ctx, const MonadicExpr &expr);  // V4
Maybe lowerPowerMonadic(LowerContext &ctx, const MonadicExpr &expr);    // V6
Maybe lowerSignumMonadic(LowerContext &ctx, const MonadicExpr &expr);   // V6
Maybe lowerFloorMonadic(LowerContext &ctx, const MonadicExpr &expr);    // V6
Maybe lowerCeilingMonadic(LowerContext &ctx, const MonadicExpr &expr);  // V6
Maybe lowerRavelMonadic(LowerContext &ctx, const MonadicExpr &expr);    // V8
Maybe lowerEncloseMonadic(LowerContext &ctx, const MonadicExpr &expr);  // V10
Maybe lowerDiscloseMonadic(LowerContext &ctx, const MonadicExpr &expr); // V10

// ---------------------------------------------------------------------------
// Monadic verbs after the operand is compiled (rCell). Each stub handles the
// rank operand and the scalar operand alike: today it throws the rank message
// when ctx.isRank(rCell), otherwise the generic unsupported-verb message.
// ---------------------------------------------------------------------------
Maybe lowerTallyMonadic(LowerContext &ctx, const MonadicExpr &expr,
                        CellRef rCell); // V7
/// GradeUp (⍋) and GradeDown (⍒); tell them apart by expr.verb().
Maybe lowerGradeMonadic(LowerContext &ctx, const MonadicExpr &expr,
                        CellRef rCell); // V11
Maybe lowerWhereMonadic(LowerContext &ctx, const MonadicExpr &expr,
                        CellRef rCell); // V11
Maybe lowerMatchMonadic(LowerContext &ctx, const MonadicExpr &expr,
                        CellRef rCell); // V11
Maybe lowerHypertimeMonadic(LowerContext &ctx, const MonadicExpr &expr,
                            CellRef rCell); // V12
Maybe lowerTranscludeMonadic(LowerContext &ctx, const MonadicExpr &expr,
                             CellRef rCell); // V12
Maybe lowerScrubMonadic(LowerContext &ctx, const MonadicExpr &expr,
                        CellRef rCell); // V13
/// Minus, Magnitude, Not, Divide on a rank operand. Scalar operands stay
/// lowered in compileMonadic; this is called only when ctx.isRank(rCell).
Maybe lowerMonadicArithmeticOnRank(LowerContext &ctx, const MonadicExpr &expr,
                                   CellRef rCell); // V6

/// What a function in braces takes with it of the value @p cell of the name
/// @p name: a stream of one value, a list for a vector and a list of rows for a
/// matrix.
CellRef capturedStream(LowerContext &ctx, const std::string &name,
                       CellRef cell);
/// The value of @p name inside such a function, from the cell @p held it was
/// given in, with as many axes as it had outside.
CellRef capturedValue(LowerContext &ctx, const std::string &name, CellRef held,
                      std::size_t valence);
/// The value of an array that is the function @p function.
CellRef functionValue(LowerContext &ctx, CellRef function);
/// A cell of its own for the value @p cell holds when the program runs. An
/// operand may be a register that names a cell of another rank (an element
/// picked out of it, a function's answer) or the cell of a name; to link that
/// into a new rank would read or change the rank it is in.
CellRef ownCell(LowerContext &ctx, CellRef cell);
/// @p cells, whose values are known only as the program runs, as one rank along
/// @p dimension. In a function each call has cells of its own, so they are
/// linked as it runs.
CellRef rankOfCells(LowerContext &ctx, std::span<const CellRef> cells,
                    zigzag::DimRef dimension);

// ---------------------------------------------------------------------------
// Monadic custom verbs (expr.hasCustomVerb()).
// ---------------------------------------------------------------------------
/// `f¨ x` (adverb Each). Today: the reduce/scan verb check, then the each
/// refusal.
Maybe lowerEachMonadic(LowerContext &ctx, const MonadicExpr &expr,
                       const AdverbExpr &adverb); // V6
/// `f/ x`, `f\ x`, and every custom verb that is not Each or a conjunction.
/// The reduce/scan lowering that exists today lives here, unchanged.
Maybe lowerFoldMonadic(LowerContext &ctx, const MonadicExpr &expr); // V7
/// The elements of the lazy list @p list as a rank on d.1, evaluated as far as
/// they are read: the first @p count, a whole number no less than 0, stopping
/// with @p tooFew when there are not so many, or all of them, up to the
/// setting vortex.lazy.max_deep_nodes.
zigzag::CellRef readLazyList(LowerContext &ctx, zigzag::CellRef list,
                             std::optional<zigzag::CellRef> count,
                             std::string_view tooFew = {});
/// `f`, `f x`, `x f y` and `f[a; b; c]` for a verb `f` an `import` bound
/// (OAF-23 step 2), or a function a caller passed as `⍺⍺` or `⍵⍵`: each
/// argument passes as a stream of its cells, left first,
/// and several answers become a fresh rank on d.1. @p limit, where it is not
/// zero, is how many answers the callee is asked for. With @p handOver the
/// answer is another call's argument, and one cell is passed as it is.
Maybe lowerImportedCall(LowerContext &ctx, const std::string &name,
                        std::span<const CellRef> operands,
                        std::int64_t limit = 0, bool handOver = false);
/// A call of the function a register names, its answers a fresh rank on d.1.
/// @p name is what a message calls it.
/// @p written, where the function is one in braces, says what it answers: it
/// takes a vector whole, as APL's do, and any other one value of it at a time.
CellRef lowerFunctionCall(LowerContext &ctx, const std::string &name,
                          CellRef function, std::span<const CellRef> operands,
                          const WrittenAnswers *written = nullptr);
/// `v[a; b]` for a single value @p value that holds a function: a call of it.
/// The run stops when it holds anything else.
CellRef lowerHeldCall(LowerContext &ctx, CellRef value,
                      std::span<const CellRef> operands);
/// `f¨ x`, `f/ x` and `f\\ x` for a named verb: a call per cell.
Maybe lowerImportedEach(LowerContext &ctx, const std::string &name,
                        CellRef operand);
Maybe lowerImportedFold(LowerContext &ctx, const std::string &name,
                        CellRef operand, bool scan);
/// The value a cell of `a ∘.f b` holds for one pair.
CellRef importedPairAnswer(LowerContext &ctx, const std::string &name,
                           CellRef left, CellRef right);
/// Emits, at the end of a module's program, the Generators that yield the
/// cells @p view presents, in its order, and the list they make with a
/// matrix's rows as lists. The program's own run skips them. An enclosed
/// @p view yields its one list either way.
ViewCells emitViewCells(LowerContext &ctx, CellRef view);
/// A module's program that reads `⍺⍺`, `⍵⍵`, `⍺` or `⍵` is a function of them,
/// called as a Generator whose arguments are the inputs of its entry. The
/// first two hold a function to call. Each of the others holds one value, or a
/// list, which is a rank: the program is compiled once for each shape of these
/// arguments, and the call takes the one that fits.
class FunctionBody {
public:
  /// @p called says that it is only ever entered by a call, for its cells.
  FunctionBody(LowerContext &ctx, std::size_t arguments, bool called = false);
  /// Starts the version for arguments that are lists where @p ranks says so,
  /// and answers the value of each argument.
  [[nodiscard]] std::vector<CellRef>
  begin(const std::vector<std::string> &names, const std::vector<bool> &ranks);
  /// Ends it with its result, whose cells are the call's answers.
  void end(CellRef result);
  /// Ends the function, after the last version.
  [[nodiscard]] ViewCells finish();
  /// Ends it as a subroutine that a frame of this program calls, and answers
  /// the stream it leaves its answers in.
  [[nodiscard]] CellRef finishCall();
  /// The cells its arguments are given in.
  [[nodiscard]] const std::vector<CellRef> &arguments() const noexcept {
    return arguments_;
  }

private:
  LowerContext &ctx_;
  std::vector<CellRef> arguments_;
  CellRef wanted_;
  bool called_;
  CellRef answers_;
  CellRef yield_;
  std::optional<CellRef> next_;
};
Maybe lowerOuterProductMonadic(LowerContext &ctx, const MonadicExpr &expr,
                               const ConjunctionExpr &conjunction); // V9
/// Every other conjunction: RankOp (⍤), Key (⌸), ...
Maybe lowerConjunctionMonadic(LowerContext &ctx, const MonadicExpr &expr,
                              const ConjunctionExpr &conjunction); // V13

// ---------------------------------------------------------------------------
// Dyadic verbs refused before the operands are compiled (compileDyadic).
// ---------------------------------------------------------------------------
CellRef lowerIotaDyadic(LowerContext &ctx, const DyadicExpr &expr); // V3
/// Dyadic ⍴ whose right operand is a dimension or vector of dimensions
/// (isDimensionOperand): `H ⍴ (d.1 d.2 d.3)`.
///
/// The test is purely syntactic. `H ⍴ D` with D bound to a dimension value, or
/// a vector mixing dimensions and other elements, takes the other branch and
/// reaches lowerRhoDyadic, which must consult ctx.dimensionValuesOf(rCell)
/// after compiling its operands and, for a dimension value, call
/// lowerRhoViewCompiled.
CellRef lowerRhoViewDyadic(LowerContext &ctx, const DyadicExpr &expr); // V4
/// V4's view logic on already compiled operands (rCell carries dimension
/// values). The entry point V9 calls from lowerRhoDyadic so it never edits
/// V4's file; lowerRhoViewDyadic may call it too. Today: throws
/// msg::dyadicUnsupported.
CellRef lowerRhoViewCompiled(LowerContext &ctx, const DyadicExpr &expr,
                             CellRef lCell, CellRef rCell); // V4
/// Every other dyadic ⍴: link form and reshape form. Must route a right
/// operand with dimension values to lowerRhoViewCompiled (see above).
CellRef lowerRhoDyadic(LowerContext &ctx, const DyadicExpr &expr);      // V9
CellRef lowerTakeDyadic(LowerContext &ctx, const DyadicExpr &expr);     // V5
CellRef lowerDropDyadic(LowerContext &ctx, const DyadicExpr &expr);     // V5
CellRef lowerPowerDyadic(LowerContext &ctx, const DyadicExpr &expr);    // V6
CellRef lowerCatenateDyadic(LowerContext &ctx, const DyadicExpr &expr); // V8
CellRef lowerScrubDyadic(LowerContext &ctx, const DyadicExpr &expr);    // V13

// ---------------------------------------------------------------------------
// Dyadic verbs after both operands are compiled (lCell, rCell). Same rule as
// the monadic post-operand group: rank message if either operand is a rank,
// else the generic unsupported-verb message.
// ---------------------------------------------------------------------------
CellRef lowerTransposeDyadic(LowerContext &ctx, const DyadicExpr &expr,
                             CellRef lCell, CellRef rCell); // V4
CellRef lowerMemberDyadic(LowerContext &ctx, const DyadicExpr &expr,
                          CellRef lCell, CellRef rCell); // V11
CellRef lowerMatchDyadic(LowerContext &ctx, const DyadicExpr &expr,
                         CellRef lCell, CellRef rCell); // V11
/// `mask ⌿ w` parses as a plain DyadicExpr with verb Compress.
CellRef lowerCompressDyadic(LowerContext &ctx, const DyadicExpr &expr,
                            CellRef lCell, CellRef rCell); // V13
/// Plus, Minus, Times, Divide, Magnitude, Ceiling, Floor, Equal, NotEqual,
/// LessThan, LessEqual, GreaterThan, GreaterEqual, And, Or when either
/// operand is a rank. Two scalars stay lowered in compileDyadic.
CellRef lowerDyadicArithmeticOnRank(LowerContext &ctx, const DyadicExpr &expr,
                                    CellRef lCell, CellRef rCell); // V6

// ---------------------------------------------------------------------------
// Dyadic custom verbs (expr.hasCustomVerb()), checked first in compileDyadic.
// Operands are compiled and checked exactly as for a plain verb, then one of
// these runs; each throws the rank or generic message as above.
// ---------------------------------------------------------------------------
CellRef lowerEachDyadic(LowerContext &ctx, const DyadicExpr &expr,
                        const AdverbExpr &adverb, CellRef lCell,
                        CellRef rCell); // V6
/// Adverb Reduce or Scan with a left operand.
CellRef lowerFoldDyadic(LowerContext &ctx, const DyadicExpr &expr,
                        const AdverbExpr &adverb, CellRef lCell,
                        CellRef rCell); // V7
CellRef lowerOuterProductDyadic(LowerContext &ctx, const DyadicExpr &expr,
                                const ConjunctionExpr &conjunction,
                                CellRef lCell, CellRef rCell); // V9
CellRef lowerConjunctionDyadic(LowerContext &ctx, const DyadicExpr &expr,
                               const ConjunctionExpr &conjunction,
                               CellRef lCell, CellRef rCell); // V13

// ---------------------------------------------------------------------------
// Other forms.
// ---------------------------------------------------------------------------
/// The value of @p dimensions, as a program that did not write them has it.
CellRef dimensionValue(LowerContext &ctx,
                       std::vector<zigzag::DirectedDim> dimensions);
/// A bare dimension `d.1`. A dimension value has no cells, so this returns an
/// alias register (emit::aliasRegister of a cleared register) on which it calls
/// ctx.setDimensionValues({dimension, POS}). Today: throws
/// msg::dimensionValues.
CellRef lowerDimension(LowerContext &ctx, const DimensionExpr &expr); // V4
/// A literal vector whose every compiled element carries dimension values
/// (`(d.1 d.2 d.3)` standalone). Returns an alias register carrying the
/// concatenated dimension values via ctx.setDimensionValues. Unreachable until
/// V4 makes lowerDimension succeed (the element compile throws first); today it
/// throws msg::dimensionValues, the same message the element compile gives.
Maybe lowerDimensionVector(LowerContext &ctx, const VectorExpr &expr,
                           const std::vector<CellRef> &cells); // V4
/// A literal vector with at least one element that is itself a rank. `cells`
/// are the compiled elements, in order.
Maybe lowerVectorOfRanks(LowerContext &ctx, const VectorExpr &expr,
                         const std::vector<CellRef> &cells);      // V8
Maybe lowerIndexing(LowerContext &ctx, const IndexingExpr &expr); // V11
/// A standalone ConjunctionExpr (`A ⍤ 1 B`, `W ⌸ f W`).
CellRef lowerConjunctionExpr(LowerContext &ctx,
                             const ConjunctionExpr &expr); // V13
/// ⎕ (print marker), ⎕READ and ⎕SPLIT: tell them apart by expr.quadKind().
Maybe lowerQuad(LowerContext &ctx, const QuadExpr &expr); // V13

} // namespace lower
} // namespace xanadu::vpl

#endif // COMMON_XANADU_VPL_LOWER_DECLS_HPP
