/**
 * @file compiler.hpp
 * @brief VPL Bytecode Compiler translating VPL AST into Vortex bytecode.
 *
 * Compiles VPL array expressions into Vortex opcodes chained along +d.spin with
 * dual-wing parameter binding (+d.grab inputs, -d.grab outputs, chained on
 * +d.step). Emits an executable (home/d.spin ending in Halt, with a cursor)
 * or a module whose one export is the result as a View with a `vpl.view`
 * payload (vortex-module-abi.md §11.2).
 */
#ifndef COMMON_XANADU_VPL_COMPILER_HPP
#define COMMON_XANADU_VPL_COMPILER_HPP

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "common/xanadu/store.hpp"
#include "common/xanadu/vortex/function_value.hpp"
#include "common/xanadu/vortex/module_builder.hpp"
#include "common/xanadu/vortex/module_link.hpp"
#include "common/xanadu/vortex/vortex_core.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"
#include <set>

#include "common/xanadu/vpl/ast.hpp"
#include "common/xanadu/vpl/module_parts.hpp"
#include "common/xanadu/vpl/parser.hpp"
#include "common/xanadu/vpl/view.hpp"

namespace xanadu::vpl {

/// The `vpl.view` payload block a View export carries (§9.5, §11.2): a
/// record whose fields are the dimensions below, all VPL's own.
inline constexpr std::string_view kViewPayload{"vpl.view"};
inline constexpr std::uint32_t kViewPayloadVersion{1};

/// The fields of a `vpl.view` record. The record's `origin` row is a
/// reference cell naming the result register; its `axis` row is the first of
/// a `+d.step` chain of reference cells, each naming an axis's dimension and
/// carrying `negward` and `reversed` Bool rows and an optional `bound`
/// reference to the axis's bound register; `enclosed` is a Bool; and
/// `dependency` heads a `+d.step` chain of reference cells naming the source
/// cells the value was computed from.
struct ViewPayloadDimensions {
  zigzag::DimRef origin;
  zigzag::DimRef axis;
  zigzag::DimRef negward;
  zigzag::DimRef reversed;
  zigzag::DimRef bound;
  zigzag::DimRef enclosed;
  zigzag::DimRef dependency;
};
/// Names the record's dimensions in @p core, minting those it lacks.
[[nodiscard]] ViewPayloadDimensions
ensureViewPayloadDimensions(zigzag::vortex::VortexCore &core);

/// Registers VPL's payload schemas with @p runtime, so its contexts accept a
/// VPL module and readExport reads its View (§6.2, §9.5).
void registerPayloadSchemas(zigzag::vortex::abi::Runtime &runtime);

struct CompilationOptions {
  /// What the compilation exports as a module (§11.2, §13.2). Without it the
  /// program is an executable linked off home with a cursor; with it nothing
  /// is linked off home and the result carries an unbuilt ModuleBuilder.
  struct ModuleBuild {
    std::string path;
    std::string version{"1"};
    /// What the value the program ends with is exported as. Every name the
    /// program sets is exported as itself.
    std::string view{"main"};
  };

  std::optional<ModuleBuild> module;
  bool optimize{false}; ///< Enable optimizations
  std::unordered_map<std::string, VplView> initialBindings;
};

struct CompiledBinding {
  zigzag::CellRef cell;
  std::vector<zigzag::DirectedDim> axes;
  /// Which axes are read in reverse (card V4b); empty when none is.
  AxisReversed reversed;
  /// The far-end bound of each axis, as the graph registers that hold the
  /// bound cells at run time (see AxisBounds); empty when none is bounded.
  AxisBounds bounds;
  std::vector<zigzag::CellRef> dependencies;
  /// The bound value is an enclosed array: a box cell whose content hangs off
  /// `d.enclosure`. Valence stays `axes.size()`; enclosure is static because a
  /// cell cannot carry the flag at run time (card V10).
  bool enclosed{false};
  /// Set when the bound value is a dimension (or a vector of dimensions): such
  /// a value is pure compile-time structure and has no cells (card V4).
  std::optional<std::vector<zigzag::DirectedDim>> dimensionValues{};
};

struct CompilationResult {
  bool success{true};
  std::optional<zigzag::CellRef> entryOpcode;
  std::string errorMessage;
  std::vector<zigzag::CellRef> generatedOpcodes;
  std::string disassembly;
  std::optional<zigzag::CellRef> terminalOpcode;
  std::optional<zigzag::CellRef> cursor;
  std::vector<zigzag::CellRef> resultSlots;
  std::vector<zigzag::DirectedDim> resultAxes;
  /// The result's reversed axes (see CompiledBinding).
  AxisReversed resultReversed;
  /// The result's far-end bound registers (see CompiledBinding).
  AxisBounds resultBounds;
  std::vector<zigzag::CellRef> resultDependencies;
  std::unordered_map<zigzag::CellRef, std::vector<zigzag::CellRef>>
      cellDependencies;
  std::unordered_map<std::string, CompiledBinding> assignedBindings;
  /// The final result is an enclosed array (see CompiledBinding::enclosed).
  bool resultEnclosed{false};
  /// A `⎕ x` print marker was compiled: the host prints the final result after
  /// the run. The VM itself performs no I/O (card V13).
  bool resultPrint{false};
  /// Set when the final result is a dimension or a vector of dimensions.
  std::optional<std::vector<zigzag::DirectedDim>> resultDimensionValues{};
  /// The module CompilationOptions::module asked for, recorded and not yet
  /// built.
  std::optional<zigzag::vortex::abi::ModuleBuilder> module{};
  /// The names the program sets that the module does not export, with why.
  std::vector<zigzag::vortex::abi::LeftOut> leftOut{};
};

/// The Generator a module exports beside its view, so that a call can read
/// it: where it is entered, the Halt it yields at and the cell it yields.
struct ViewCells {
  zigzag::CellRef entry;
  /// The entry that yields the cells as one list.
  zigzag::CellRef listEntry;
  zigzag::CellRef halt;
  zigzag::CellRef out;
  /// The ops the entries lead with, which the program's own run never reaches.
  std::vector<zigzag::CellRef> ops;
};

class LowerContext;
namespace lower {
class FunctionBody;
}

/// How many axes the answer of a function in braces has, by the version of it
/// that a call enters (compileVersions); nothing for one that does not compile.
using WrittenAnswers = std::vector<std::optional<std::size_t>>;

/// What one import answers straight to another.
struct HandedOver {
  zigzag::CellRef stream;
  bool several{false};
};

/// Which imported names stand for values: those whose export, in the modules
/// on @p vm's core, takes no argument, as another program's view does.
[[nodiscard]] Parser::IsValue
importedValues(const zigzag::vortex::VortexVM &vm);

class VPLCompiler {
public:
  VPLCompiler(zigzag::vortex::VortexCore &core, zigzag::vortex::VortexVM &vm);

  /// Compiles a parsed Program AST into Vortex bytecode.
  CompilationResult compile(const Program &program,
                            const CompilationOptions &options = {});

  /// Compiles a single AST node into Vortex bytecode.
  CompilationResult compile(const AstNode &ast,
                            const CompilationOptions &options = {});

  /// Lexes, parses, and compiles a VPL source string into Vortex bytecode.
  CompilationResult compile(std::string_view source,
                            const CompilationOptions &options = {});

  /// Generates a human-readable disassembly listing of opcodes along +d.spin.
  [[nodiscard]] std::string
  disassemble(std::optional<zigzag::CellRef> entryOpcode,
              std::size_t maxInstructions = 1000) const;

  /// Resolves a dimension name to its DimRef, minting if non-existent.
  zigzag::DimRef resolveDimension(std::string_view name);

  /// Exports the compiled ArenaManifold instructions and zzstructure to a
  /// Store.
  xanadu::MicroversionId
  exportToStore(xanadu::Store &store,
                const xanadu::MicroversionId &parent = {}) const;

  /// Pretty-prints the AST hierarchy in human-readable ASCII tree format.
  [[nodiscard]] static std::string renderAST(const AstNode &node);

private:
  /// The per-card lowering files (lower_*.cpp, graph_emit.cpp) reach the
  /// emission helpers and the static side tables only through LowerContext
  /// (lower_decls.hpp), so a card never edits this header.
  friend class LowerContext;

  // Emission helpers
  zigzag::CellRef mintOpcode(zigzag::vortex::OpcodeKind kind,
                             std::string_view label = {});
  void appendOpcode(zigzag::CellRef op);
  void recordResultFacts(zigzag::CellRef cell);
  zigzag::CellRef emitOp(zigzag::vortex::OpcodeKind kind,
                         std::string_view label = {});
  void emitInput(zigzag::CellRef op, zigzag::CellRef operand);
  void emitOutput(zigzag::CellRef op, zigzag::CellRef target);
  zigzag::CellRef
  emitConstant(const zigzag::vortex::CellValue &val,
               std::optional<zigzag::CellRef> designatedCell = std::nullopt);
  zigzag::CellRef emitInputConstant(zigzag::CellRef op,
                                    const zigzag::vortex::CellValue &val);

  // AST compilation subroutines
  std::optional<zigzag::CellRef> compileNode(const AstNode &node);
  /// compileNode, except that a list another module gave lazily (ext.lazy)
  /// comes back unread, as a cell of lazyLists_: for a use that reads only
  /// part of it, or none.
  std::optional<zigzag::CellRef> compileReached(const AstNode &node);
  std::optional<zigzag::CellRef> compileProgram(const Program &prog);
  zigzag::CellRef compileScalar(const ScalarExpr &expr);
  std::optional<zigzag::CellRef> compileVector(const VectorExpr &expr);
  zigzag::CellRef compileDimension(const DimensionExpr &expr);
  std::optional<zigzag::CellRef> compileIdentifier(const IdentifierExpr &expr);
  zigzag::CellRef compileVerb(const VerbExpr &expr);
  std::optional<zigzag::CellRef> compileMonadic(const MonadicExpr &expr);
  zigzag::CellRef compileDyadic(const DyadicExpr &expr);
  zigzag::CellRef compileAdverb(const AdverbExpr &expr);
  zigzag::CellRef compileConjunction(const ConjunctionExpr &expr);
  std::optional<zigzag::CellRef> compileAssign(const AssignExpr &expr);
  std::optional<zigzag::CellRef> compileIndexing(const IndexingExpr &expr);
  std::optional<zigzag::CellRef> compileQuad(const QuadExpr &expr);

  // Optimization helpers
  std::optional<zigzag::vortex::CellValue>
  tryFoldConstant(const AstNode &node) const;

  // Library / Executable structure emission
  zigzag::CellRef linkAsExecutable(zigzag::CellRef entryOp);
  /// Forgets what an earlier program, or an earlier export of this one, left
  /// here, and gives the names their first values.
  void start(const CompilationOptions &options);
  /// Compiles @p program and records what it answers as the last result.
  void compileResult(const Program &program);
  struct ModuleParts {
    zigzag::vortex::abi::ModuleBuilder module;
    /// The Halt of the last export.
    zigzag::CellRef halt;
    std::vector<zigzag::vortex::abi::LeftOut> leftOut;
  };
  /// Compiles each export of @p program (modulePartsOf) by itself, so that a
  /// call of one runs none of the others, and records the module: a value as a
  /// View whose definition is its `vpl.view` record, a function as a
  /// Generator, and every op.
  ModuleParts compileModule(const Program &program,
                            const CompilationOptions &options,
                            const ViewPayloadDimensions &fields);
  /// One export: the cells a call reads, and its Halt.
  std::pair<ViewCells, zigzag::CellRef> compilePart(const ModulePart &part);
  void recordPart(zigzag::vortex::abi::ModuleBuilder &builder,
                  const ModulePart &part, const ViewCells &cells,
                  const ViewPayloadDimensions &fields);
  void recordView(zigzag::vortex::abi::ModuleBuilder &builder,
                  const std::string &name, const ViewPayloadDimensions &fields);
  /// One attempt at compile(), which leaves out the versions of a function
  /// that are in skippedVersions_.
  CompilationResult compileOnce(const Program &program,
                                const CompilationOptions &options);
  /// The program as a function of its arguments, one version for each shape
  /// of them.
  ViewCells compileFunction(const std::string &name, const Program &program);
  /// The function @p name, which the program writes in braces, for a call with
  /// @p arguments or, without them, with as many as it reads.
  zigzag::CellRef compileWritten(const std::string &name,
                                 std::optional<std::size_t> arguments);
  /// Compiles @p body once for each version of the function @p name: each of
  /// its @p names a list where the version says so, which only those in
  /// @p shaped may be. Every version starts from what the names of the program
  /// hold now, and leaves them so.
  WrittenAnswers
  compileVersions(const std::string &name, lower::FunctionBody &body,
                  const std::vector<std::string> &names,
                  const std::vector<std::size_t> &shaped,
                  gleditor::cpp26::function_ref<zigzag::CellRef()> result);
  /// The version compileVersions is compiling, by the names and numbers of the
  /// functions around it, and those that do not compile, with why the last did
  /// not.
  std::string version_;
  std::set<std::string> skippedVersions_;
  std::string refusal_;
  /// The functions the program writes in braces, and whether one's body is
  /// being compiled.
  const WrittenFunctions *written_{nullptr};
  bool inWritten_{false};
  /// Where in allOps_ the code is of each function in braces directly inside
  /// the one being compiled: its first op and the one after its last.
  std::vector<std::pair<std::size_t, std::size_t>> innerCode_;
  /// The values that are such a function, and what each answers.
  std::unordered_map<zigzag::CellRef, WrittenAnswers> writtenValues_;
  /// The cell of argument @p index of a call of the named verb @p verb with
  /// @p count of them: a fresh unbound variable for the `_` a call of a
  /// predicate leaves open, and a function for the name of an import where the
  /// verb's signature takes one, or for a verb written alone.
  zigzag::CellRef compileImportedArgument(const std::string &verb,
                                          std::size_t index, std::size_t count,
                                          const AstNode &argument);
  /// The closure of the imported verb @p name, for a parameter of the function
  /// type @p type.
  zigzag::CellRef
  compileNamedFunction(const std::string &name,
                       const zigzag::vortex::abi::SignatureType &type);
  /// The verb @p verb of the language as a function, for a parameter of the
  /// type @p type, or one that takes two arguments.
  zigzag::CellRef
  compileVerbFunction(TokenKind verb,
                      const zigzag::vortex::abi::SignatureType *type);
  /// The function @p form, whose code this program now holds.
  zigzag::CellRef functionOf(const zigzag::vortex::abi::FunctionForm &form);
  /// The result of @p node when it is a call of a named verb, `f x`, `x f y`
  /// or `f[a; b]`, or the function that `⍺⍺` or `⍵⍵` alone names; nothing for
  /// any other node.
  /// With @p handOver the call is an argument of another, which takes the cell
  /// it answers as it is.
  std::optional<zigzag::CellRef> compileImportedCall(const AstNode &node,
                                                     std::int64_t limit,
                                                     bool handOver = false);
  std::optional<zigzag::CellRef> compileFirst(const AstNode &node,
                                              std::int64_t limit);

  zigzag::vortex::VortexCore &core_;
  zigzag::vortex::VortexVM &vm_;

  std::optional<zigzag::CellRef> entryOp_;
  std::optional<zigzag::CellRef> currentOp_;
  std::vector<zigzag::CellRef> allOps_;
  /// The names `import` bound as verbs, each with the export it calls
  /// (OAF-23 step 2), and the LinkedCall holders a module build records.
  std::unordered_map<std::string, zigzag::vortex::abi::ImportTarget>
      importedVerbs_;
  /// How each import was asked for, to bind it again as a function.
  std::unordered_map<std::string, zigzag::vortex::abi::CalleeRequest>
      importRequests_;
  bool buildingModule_{false};
  bool mayHoldTerms_{false};
  struct PendingLinkSite {
    zigzag::CellRef holder;
    zigzag::vortex::abi::ModuleId id;
    zigzag::vortex::abi::ExportKey key;
  };
  std::vector<PendingLinkSite> pendingLinkSites_;
  void resolveImports(const Program &program);
  std::vector<zigzag::CellRef> lastResultCells_;
  std::vector<zigzag::DirectedDim> lastResultAxes_;
  AxisReversed lastResultReversed_;
  AxisBounds lastResultBounds_;
  std::vector<zigzag::CellRef> lastResultDependencies_;

  std::unordered_map<std::string, std::optional<zigzag::CellRef>> varBindings_;
  std::unordered_map<std::string, std::vector<zigzag::DirectedDim>> varAxes_;
  std::unordered_map<std::string, AxisReversed> varReversed_;
  std::unordered_map<std::string, AxisBounds> varBounds_;
  std::unordered_map<std::string, CompiledBinding> assignedBindings_;
  std::unordered_map<zigzag::CellRef, std::vector<zigzag::DirectedDim>>
      rankAxes_;
  /// Reversed axes of a view, keyed like rankAxes_; no entry means none is.
  std::unordered_map<zigzag::CellRef, AxisReversed> rankReversed_;
  /// Far-end bound registers of a view, keyed like rankAxes_; no entry means
  /// none is bounded.
  std::unordered_map<zigzag::CellRef, AxisBounds> rankBounds_;
  std::unordered_map<zigzag::CellRef, std::vector<zigzag::CellRef>>
      rankDependencies_;
  std::unordered_map<zigzag::CellRef, std::vector<zigzag::CellRef>>
      cellDependencies_;
  /// Static array facts, keyed like rankAxes_ by the cell a value lives in.
  /// Valence is rankAxes_.at(cell).size(); these two cover what axes cannot.
  std::unordered_set<zigzag::CellRef> enclosedCells_;
  /// The answers that only go on to another call.
  std::unordered_map<zigzag::CellRef, HandedOver> handedOver_;
  std::unordered_map<zigzag::CellRef, std::vector<zigzag::DirectedDim>>
      dimensionValues_;
  std::unordered_set<std::string> varEnclosed_;
  /// Cells that hold a lazy answer: a reference to a list with a lazy spine,
  /// or a value that is no list, each with the verb that answered it. Reading
  /// one gives a rank on d.1.
  std::unordered_map<zigzag::CellRef, std::string> lazyLists_;
  std::unordered_map<std::string, std::vector<zigzag::DirectedDim>>
      varDimensionValues_;
  bool printRequested_{false};
  bool lastResultEnclosed_{false};
  std::optional<std::vector<zigzag::DirectedDim>> lastResultDimensionValues_;
  bool optimize_{false};

  [[nodiscard]] std::vector<zigzag::CellRef>
  dependenciesOf(zigzag::CellRef cell) const;
  [[nodiscard]] std::vector<zigzag::CellRef>
  rankDependenciesOf(zigzag::CellRef cell) const;
};

} // namespace xanadu::vpl

#endif // COMMON_XANADU_VPL_COMPILER_HPP
