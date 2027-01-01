/**
 * @file compiler.hpp
 * @brief VQL Compiler translating VQL AST into Vortex bytecode and zzstructure
 * graphs.
 *
 * Compiles VQL queries into Vortex opcodes chained along +d.spin with dual-wing
 * parameter binding (+d.grab inputs, -d.grab outputs, chained on +d.step).
 * Supports emitting executable stores (home/d.spin ending in Halt) and library
 * stores (home/d.stdlib with exported symbols along +d.symbols/+d.values ending
 * in Return).
 */
#ifndef COMMON_XANADU_VQL_COMPILER_HPP
#define COMMON_XANADU_VQL_COMPILER_HPP

#include <cstddef>
#include <cstdint>
#include <deque>
#include <exception>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <variant>
#include <vector>

#include <gleditor/cpp26.hpp>

#include "common/xanadu/store.hpp"
#include "common/xanadu/vortex/function_value.hpp"
#include "common/xanadu/vortex/module_builder.hpp"
#include "common/xanadu/vortex/module_link.hpp"
#include "common/xanadu/vortex/path_cells.hpp"
#include "common/xanadu/vortex/shape_cells.hpp"
#include "common/xanadu/vortex/shape_frames.hpp"
#include "common/xanadu/vortex/shape_limits.hpp"
#include "common/xanadu/vortex/view_cells.hpp"
#include "common/xanadu/vortex/vortex_core.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"
#include "common/xanadu/vql/ast.hpp"
#include "common/xanadu/vql/frame_eligibility.hpp"
#include "common/xanadu/vql/query_error.hpp"
#include "common/xanadu/vql/static_functor_program.hpp"

namespace xanadu {
class MultiStoreCoordinator;
}

namespace xanadu::vql {

// The cell vocabularies and shape logic live in the lowest shared layer
// (vortex/). VQL is one of their users; these declarations keep its sources
// reading them unqualified, without a second copy of any table.
using zigzag::vortex::carriesForeignViewMarker;
using zigzag::vortex::carriesShapeMarker;
using zigzag::vortex::carriesViewMarker;
using zigzag::vortex::defaultContractMaxEmissions;
using zigzag::vortex::defaultPathMaxSteps;
using zigzag::vortex::defaultReclaimTriggerCells;
using zigzag::vortex::defaultShapeMaxDepth;
using zigzag::vortex::defaultShapeMaxRules;
using zigzag::vortex::dimensionEdgeDimension;
using zigzag::vortex::ensurePathDimensions;
using zigzag::vortex::ensureShapeDimensions;
using zigzag::vortex::findPathDimensions;
using zigzag::vortex::findShapeDimensions;
using zigzag::vortex::findViewDimensions;
using zigzag::vortex::hasLateRule;
using zigzag::vortex::isPathCell;
using zigzag::vortex::linkSharedShape;
using zigzag::vortex::mintPath;
using zigzag::vortex::NestedShape;
using zigzag::vortex::nestedShapeOf;
using zigzag::vortex::pathClampDimension;
using zigzag::vortex::PathDimensions;
using zigzag::vortex::pathMarkerDimension;
using zigzag::vortex::PathRefusal;
using zigzag::vortex::PathRefusalKind;
using zigzag::vortex::pathStepDimension;
using zigzag::vortex::PathStepSpec;
using zigzag::vortex::pathTargetMatches;
using zigzag::vortex::PathWalk;
using zigzag::vortex::PathWalkBudget;
using zigzag::vortex::readDimensionEdge;
using zigzag::vortex::readPath;
using zigzag::vortex::recordShapeWitness;
using zigzag::vortex::refreshPathWitnesses;
using zigzag::vortex::refreshShapeWitnesses;
using zigzag::vortex::ShapeDimensions;
using zigzag::vortex::ShapeFrames;
using zigzag::vortex::shapeKindDefault;
using zigzag::vortex::shapeKindDim;
using zigzag::vortex::shapeKindNested;
using zigzag::vortex::shapeKindWildcard;
using zigzag::vortex::shapeLateDimension;
using zigzag::vortex::ShapeLimits;
using zigzag::vortex::shapeMarkerDimension;
using zigzag::vortex::shapeNestedDimension;
using zigzag::vortex::shapeTargetDimension;
using zigzag::vortex::shapeViaDimension;
using zigzag::vortex::shapeVoidDimension;
using zigzag::vortex::shapeWitnessMissingReason;
using zigzag::vortex::sharedShapeBoxes;
using zigzag::vortex::stalePathReason;
using zigzag::vortex::staleShapeReason;
using zigzag::vortex::viaTargets;
using zigzag::vortex::viewBidirDimension;
using zigzag::vortex::ViewDimensions;
using zigzag::vortex::viewDirDimension;
using zigzag::vortex::ViewEnds;
using zigzag::vortex::viewEpochDimension;
using zigzag::vortex::viewKindComputed;
using zigzag::vortex::viewKindDimension;
using zigzag::vortex::viewKindPivot;
using zigzag::vortex::viewMarkerDimension;
using zigzag::vortex::viewNegDimension;
using zigzag::vortex::viewNoDimensionName;
using zigzag::vortex::viewNumberReusedReason;
using zigzag::vortex::viewOfDimension;
using zigzag::vortex::viewRuleDimension;
using zigzag::vortex::viewToDimension;
using zigzag::vortex::viewWitnessMissingReason;
using zigzag::vortex::walkPath;
using zigzag::vortex::writeDimensionEdge;

/// The value a literal stands for, as a cell holds it.
[[nodiscard]] inline zigzag::vortex::CellValue
constantOf(const ScalarLiteral &literal) {
  return std::visit(
      [](const auto &value) { return zigzag::vortex::CellValue(value); },
      literal.value);
}

struct CompilationOptions {
  struct Limits {
    // Independent per-request ceilings for named frame variants, generated
    // opcodes, frame descriptor records and closed-functor template work. The
    // work ceiling counts template bindings, steps, dimension-name bytes and
    // typed literal-predicate keys; it does not cap all CPU or arena work.
    std::size_t maxNamedFrameVariants{1024};
    std::size_t maxGeneratedOpcodes{100'000};
    std::size_t maxFrameDescriptorRecords{100'000};
    std::size_t maxClosedFunctorTemplateWork{1'000'000};
    // Post-scope-analysis dependency expansion: callsites and callee/capture
    // name bytes. Initial AST/scope walks have their own traversal limits.
    std::size_t maxClosureCaptureWork{1'000'000};
    /// Rule-count and nesting-depth ceilings of a shape; system://settings
    /// holds the values a host passes (see shape_limits.hpp).
    ShapeLimits shape{};
  };

  /// A dimension a session has mounted: a walk along it that finds nothing
  /// continues from `roots` when the step's direction matches (or is both).
  /// One entry per dimension, keyed by `mountKey`: the REPL spelling of a
  /// dimension (`friends` or `d.friends`) is settled once, where a name enters
  /// the table or is looked up in it.
  struct Mount {
    zigzag::DimVector direction{zigzag::DimVector::POS};
    std::vector<zigzag::CellRef> roots;
  };

  /// What the compilation exports as a module (vortex-module-abi.md §11.1,
  /// §13.2). Without it the program is an executable linked off home with a
  /// cursor; with it nothing is linked off home and the result carries an
  /// unbuilt ModuleBuilder that the caller finishes in a context or builds
  /// in place.
  struct ModuleBuild {
    std::string path;
    std::string version{"1"};
    /// The defs exported as Generator symbols, each under its own name. A
    /// def must be frame-eligible and closed; any other is refused by name.
    std::vector<std::string> definitions;
    /// Also export the whole query as the GraphEntry `main`, whose outputs
    /// are the result slots. Without it the module holds no code of the query,
    /// which no importer could reach.
    bool entry{false};
  };

  std::optional<ModuleBuild> module;
  bool optimize{false}; ///< Enable optimizations
  std::vector<zigzag::CellRef> contextCells;
  std::unordered_map<std::string, std::vector<zigzag::CellRef>> initialBindings;
  std::unordered_map<std::string, std::vector<PathStep>> initialFunctors;
  /// The shape handles earlier queries of the session left, handle cell to
  /// expanded shape, so a shape bound once can be projected by a later query.
  CompiledHandleTable initialShapes;
  /// The session's mounts, by dimension name; the compiler consults them for
  /// every dimension step and adds the query's own declarations in order.
  std::unordered_map<std::string, Mount> mounts;
  std::size_t maxContractEmissions{defaultContractMaxEmissions};
  Limits limits{};
};

/// The one spelling a mounted dimension is filed under. A query may write the
/// dimension with or without its `d.` qualifier; both name the same dimension,
/// so the table holds it once instead of under two keys that must be kept in
/// step.
[[nodiscard]] inline std::string mountKey(const std::string_view dimName) {
  return dimName.starts_with("d.") ? std::string{dimName}
                                   : "d." + std::string{dimName};
}

struct CompilationResult {
  struct SessionBinding {
    /// Mount and Unmount are session events in declaration order: `name` is
    /// the dimension, `direction` its direction, and for Mount `slots` are the
    /// root cells resolved while compiling (no run-time cells, no arena cells).
    enum class Kind : std::uint8_t { Stream, Functor, Mount, Unmount };
    std::string name;
    Kind kind{Kind::Stream};
    std::vector<zigzag::CellRef> slots;
    std::vector<PathStep> functor;
    zigzag::DimVector direction{zigzag::DimVector::POS};
  };
  bool success{true};
  std::optional<zigzag::CellRef> entryOpcode;
  std::string errorMessage;
  std::vector<zigzag::CellRef> generatedOpcodes;
  std::string disassembly;
  std::optional<zigzag::CellRef> terminalOpcode;
  std::optional<zigzag::CellRef> cursor;
  std::vector<zigzag::CellRef> resultSlots;
  std::vector<SessionBinding> sessionBindings;
  /// The compile-time shape table at the end of the query: `initialShapes`
  /// plus the handles this query minted. Cells here are program cells until
  /// the executor settles the program, which may re-mint the live ones.
  CompiledHandleTable shapes;
  /// Set exactly when success is false.
  std::optional<QueryErrorCategory> category;
  /// The module CompilationOptions::module asked for, recorded and not yet
  /// built.
  std::optional<zigzag::vortex::abi::ModuleBuilder> module;
};

/// Compares two microversions by causal ancestry: `<` is strict ancestor and
/// `<=` ancestor-or-equal; siblings are unordered. Defined in
/// compile_history.cpp.
bool compareVersionsCausally(CompOp op, const xanadu::MicroversionId &lhs,
                             const xanadu::MicroversionId &rhs);

/// The category of a compile failure, decided by the exception's type alone:
/// QueryRefusal carries its own, ParseError is Parse, TypeContractError is
/// TypeContract, and any other exception is Unsupported. Never reads what().
QueryErrorCategory classifyCompilerFailure(const std::exception &error);

class VQLCompiler {
public:
  VQLCompiler(zigzag::vortex::VortexCore &core, zigzag::vortex::VortexVM &vm);
  VQLCompiler(MultiStoreCoordinator &coordinator, zigzag::vortex::VortexVM &vm);

  /// Compiles a parsed QueryExpression AST into Vortex bytecode.
  CompilationResult compile(const QueryExpression &query,
                            const CompilationOptions &options = {});

  /// Resolves only the mount and unmount declarations of @p query against
  /// the mount table in @p options and returns them as session events. Emits
  /// no operation and mints no cell; throws QueryRefusal like compile().
  [[nodiscard]] std::vector<CompilationResult::SessionBinding>
  declareMounts(const QueryExpression &query,
                const CompilationOptions &options = {});

  /// Lexes, parses, and compiles a query string into Vortex bytecode.
  CompilationResult compile(std::string_view queryString,
                            const CompilationOptions &options = {});

  /// Generates a human-readable disassembly listing of opcodes along +d.spin.
  [[nodiscard]] std::string
  disassemble(std::optional<zigzag::CellRef> entryOpcode,
              std::size_t maxInstructions = 1000) const;

  /// Throws the explicit refusal for a semantic builtin (project, apply_shape,
  /// any, all, none, one, optional_one, first, same_cell) that has no Vortex
  /// graph lowering yet.
  [[noreturn]] static void refuseSemanticBuiltin(std::string_view name);

  /// Which lowering card owns a function name. The dispatch sites test these
  /// and call the matching stub below; each stub lives in its own file.
  [[nodiscard]] static bool isSemanticShapeBuiltin(std::string_view name);
  [[nodiscard]] static bool isSemanticQuantifierBuiltin(std::string_view name);
  [[nodiscard]] static bool isPathFunction(std::string_view name);
  /// lens and its UFCS sugar docs and files (Q5).
  [[nodiscard]] static bool isLensFunction(std::string_view name);
  /// Every name the language specifies but no lowering exists for yet, owned
  /// by a card or not. A refusal for one is Unsupported; any other unbound
  /// name is Unknown.
  [[nodiscard]] static bool isKnownUnloweredFunction(std::string_view name);

  /// Resolves a dimension name to its DimRef, minting if non-existent. A mint
  /// is the program's until the executor decides: ProgramArea keeps the
  /// program when the core's dimensions grew, whoever minted them.
  zigzag::DimRef resolveDimension(std::string_view name);

  /// Exports the compiled ArenaManifold instructions and zzstructure to a
  /// Store.
  xanadu::MicroversionId exportToStore(
      xanadu::Store &store,
      std::optional<xanadu::MicroversionId> parent = std::nullopt) const;

private:
  CompilationResult failCompilation(const std::exception &refused);

  struct ClosedFunctorClampKey {
    std::int64_t start{1};
    std::optional<std::int64_t> end;

    bool operator==(const ClosedFunctorClampKey &) const = default;
  };
  using ClosedFunctorPredicateLiteral =
      std::variant<std::string, std::int64_t, bool, std::uint64_t>;
  struct ClosedFunctorPredicateFactorKey {
    bool negated{false};
    CompOp op{CompOp::Equal};
    bool literalOnLeft{false};
    ClosedFunctorPredicateLiteral literal;

    bool operator==(const ClosedFunctorPredicateFactorKey &) const = default;
  };
  struct ClosedFunctorPredicateTermKey {
    std::vector<ClosedFunctorPredicateFactorKey> factors;

    bool operator==(const ClosedFunctorPredicateTermKey &) const = default;
  };
  struct ClosedFunctorPredicateKey {
    std::vector<ClosedFunctorPredicateTermKey> terms;

    bool operator==(const ClosedFunctorPredicateKey &) const = default;
  };
  struct ClosedFunctorStepKey {
    std::string dimName;
    zigzag::DimVector direction{zigzag::DimVector::POS};
    bool isBidir{false};
    bool derefMaster{false};
    std::optional<ClosedFunctorClampKey> rangeClamp;
    std::vector<ClosedFunctorPredicateKey> predicates;

    bool operator==(const ClosedFunctorStepKey &) const = default;
  };
  struct ClosedFunctorFormalKey {
    std::size_t formalIndex{};
    std::vector<ClosedFunctorStepKey> steps;

    bool operator==(const ClosedFunctorFormalKey &) const = default;
  };
  struct FrameDefinitionKey {
    std::string name;
    // Named static frames specialize typed rest by supplied group count.
    std::optional<std::size_t> restGroupCount;
    // Runtime closures keep one Groups port and loop over any tail length.
    bool runtimeRestGroups{false};
    std::vector<ClosedFunctorFormalKey> functorTemplates;
    std::vector<StaticFunctorProgramKey> staticFunctorPrograms;

    bool operator==(const FrameDefinitionKey &) const = default;
  };
  struct FrameDefinitionKeyHash {
    std::size_t operator()(const FrameDefinitionKey &key) const noexcept {
      const auto nameHash = std::hash<std::string>{}(key.name);
      const auto countHash =
          std::hash<std::optional<std::size_t>>{}(key.restGroupCount);
      std::size_t result = nameHash ^ countHash;
      result ^= std::hash<bool>{}(key.runtimeRestGroups) +
                std::size_t{0x9e3779b9} + (result << 6) + (result >> 2);
      const auto combine = [&result](const std::size_t value) {
        result ^=
            value + std::size_t{0x9e3779b9} + (result << 6) + (result >> 2);
      };
      combine(key.functorTemplates.size());
      for (const auto &formal : key.functorTemplates) {
        combine(std::hash<std::size_t>{}(formal.formalIndex));
        combine(formal.steps.size());
        for (const auto &step : formal.steps) {
          combine(std::hash<std::string>{}(step.dimName));
          combine(std::hash<zigzag::DimVector>{}(step.direction));
          combine(std::hash<bool>{}(step.isBidir));
          combine(std::hash<bool>{}(step.derefMaster));
          combine(step.rangeClamp.has_value());
          if (step.rangeClamp) {
            combine(std::hash<std::int64_t>{}(step.rangeClamp->start));
            combine(step.rangeClamp->end.has_value());
            if (step.rangeClamp->end)
              combine(std::hash<std::int64_t>{}(*step.rangeClamp->end));
          }
          combine(step.predicates.size());
          for (const auto &predicate : step.predicates) {
            combine(predicate.terms.size());
            for (const auto &term : predicate.terms) {
              combine(term.factors.size());
              for (const auto &factor : term.factors) {
                combine(std::hash<bool>{}(factor.negated));
                combine(std::hash<CompOp>{}(factor.op));
                combine(std::hash<bool>{}(factor.literalOnLeft));
                combine(factor.literal.index());
                std::visit(
                    [&combine](const auto &literal) {
                      combine(std::hash<std::decay_t<decltype(literal)>>{}(
                          literal));
                    },
                    factor.literal);
              }
            }
          }
        }
      }
      combine(key.staticFunctorPrograms.size());
      for (const auto &program : key.staticFunctorPrograms) {
        combine(std::hash<std::size_t>{}(program.formalIndex));
        combine(std::hash<std::string>{}(program.structuralIdentity));
      }
      return result;
    }
  };
  // Charge both modifiers on every step, including their default-false state.
  static constexpr std::size_t closedFunctorStepModifierWork = 2;

  // Emission helpers
  zigzag::CellRef mintOpcode(zigzag::vortex::OpcodeKind kind,
                             std::string_view label = {});
  zigzag::CellRef emitOp(zigzag::vortex::OpcodeKind kind,
                         std::string_view label = {});
  /// The scalar in @p value, in a cell made anew each time this runs. A
  /// result has to be one of these: a loop writes @p value itself over again.
  zigzag::CellRef emitBoxed(zigzag::CellRef value);
  void emitInput(zigzag::CellRef op, zigzag::CellRef operand);
  void emitOutput(zigzag::CellRef op, zigzag::CellRef target);
  zigzag::CellRef
  emitConstant(const zigzag::vortex::CellValue &val,
               std::optional<zigzag::CellRef> designatedCell = std::nullopt);
  zigzag::CellRef emitInputConstant(zigzag::CellRef op,
                                    const zigzag::vortex::CellValue &val);

  std::optional<std::vector<PathStep>>
  functorArgument(const ValueExpr &argument);
  std::optional<std::vector<PathStep>>
  functorArgument(const PathExpression &path);
  [[nodiscard]] bool isFunctorArgument(const ValueExpr &argument) const;
  [[nodiscard]] std::optional<std::span<const PathStep>>
  closedFunctorArgumentSteps(const ValueExpr &argument) const;
  void chargeClosedFunctorTemplateWork(std::size_t amount);
  [[nodiscard]] static std::size_t closedFunctorClampWork(bool hasEnd) noexcept;
  [[nodiscard]] static std::size_t
  closedFunctorPredicateWork(const BooleanExpr &predicate) noexcept;
  [[nodiscard]] static std::size_t closedFunctorPredicateWork(
      const ClosedFunctorPredicateKey &predicate) noexcept;
  [[nodiscard]] std::size_t closedFunctorTemplateWork(
      std::span<const ClosedFunctorFormalKey> templates) const;
  [[nodiscard]] std::optional<ClosedFunctorFormalKey>
  normalizeClosedFunctorTemplate(std::span<const PathStep> steps,
                                 std::size_t formalIndex);

  void appendOpcode(zigzag::CellRef opcode);
  zigzag::CellRef emitStreamClear();
  void emitAppendStream(zigzag::CellRef output,
                        std::span<const zigzag::CellRef> inputs);
  std::vector<zigzag::CellRef>
  emitClamp(std::span<const zigzag::CellRef> inputs, const RangeClamp &clamp);
  void
  emitIteratorLoop(zigzag::CellRef iterator,
                   gleditor::cpp26::function_ref<void(zigzag::CellRef)> body);
  zigzag::CellRef emitReverse(std::span<const zigzag::CellRef> inputs);
  zigzag::CellRef emitDereference(zigzag::CellRef candidate);
  zigzag::CellRef emitExtreme(zigzag::CellRef anchor, zigzag::DimRef dimension,
                              zigzag::DimVector direction);
  zigzag::CellRef emitExistingTargetClone(zigzag::CellRef target);
  zigzag::CellRef emitRank(zigzag::CellRef anchor, zigzag::DimRef dimension,
                           zigzag::DimVector direction);
  void emitRankInto(zigzag::CellRef result, zigzag::CellRef anchor,
                    zigzag::DimRef dimension, zigzag::DimVector direction);
  std::vector<zigzag::CellRef>
  emitMap(std::span<const zigzag::CellRef> inputs,
          gleditor::cpp26::function_ref<
              std::vector<zigzag::CellRef>(zigzag::CellRef)>
              body);
  /// One per-item stage of a fused path: a step's selector, a master
  /// dereference, or a predicate, compiled for the one item it is handed.
  /// A linked generator's call `backtracks`: its emit answers one of the
  /// generator's answers each time it succeeds, and the next comes when the
  /// nest fails back into it, so the nest runs inside a Collect.
  /// Set while first() compiles a path argument: that path's walk need
  /// answer only its first item. compilePathExpression takes it.
  bool firstOnly_{false};
  /// The limit compileSteps puts on its walk's last nest (0: none), set for
  /// one call by compilePathExpression.
  std::int64_t finalStepsLimit_{0};
  struct FusedStage {
    std::function<std::vector<zigzag::CellRef>(zigzag::CellRef)> emit;
    bool backtracks{false};
    /// What it answers may hold lazy values (ext.lazy): each later stage's
    /// items are evaluated to their outermost layer before anything reads
    /// them, and what is kept is evaluated in full.
    bool lazy{false};
    /// A step from an argument of a term to its neighbour or its term: that
    /// link is the position's, the cell a lazy argument stands in, and not
    /// its value's, so nothing is evaluated for it.
    bool position{false};
    /// Answers the item it was given or nothing, so what a later step starts
    /// from is that item's own cell, not the value the stage looked at.
    bool keepsItem{false};
  };
  /// Evaluates the lazy value @p item may be, whole when @p deep; one whose
  /// body fails goes on to the next answer, as an empty step does.
  zigzag::CellRef emitForce(zigzag::CellRef item, bool deep);
  /// The stages run as one nest of loops over @p source: each item goes
  /// through every stage before the next is read, and what comes out of the
  /// last stage goes to @p sink. No stream between stages is materialized.
  /// A backtracking stage is a loop of its own: a choice point whose
  /// alternative is past it, then a Fail after its items for its next
  /// answer, so @p sink must keep what it is handed with Keep.
  void emitFused(std::span<const zigzag::CellRef> source,
                 std::span<const FusedStage> stages,
                 gleditor::cpp26::function_ref<void(zigzag::CellRef)> sink);
  /// Whether any of @p stages backtracks.
  [[nodiscard]] static bool fusedBacktracks(std::span<const FusedStage> stages);
  /// emitFused inside a Collect whose result @p mode (0: the cells, 1: how
  /// many) is answered, with Keep as the sink; @p limit (0: none) ends the
  /// nest early.
  zigzag::CellRef emitFusedCollect(std::span<const zigzag::CellRef> source,
                                   std::span<const FusedStage> stages,
                                   std::int64_t mode, std::int64_t limit);
  /// emitFused whose sink appends to one stream, which it answers. With a
  /// backtracking stage the stream is a Collect's, ending after @p limit
  /// items when it is not 0.
  std::vector<zigzag::CellRef>
  emitFusedStream(std::span<const zigzag::CellRef> source,
                  std::span<const FusedStage> stages, std::int64_t limit = 0);
  /// count() at the end of a fused path: the items are counted as they come
  /// out of the last stage, and none is kept.
  std::vector<zigzag::CellRef>
  emitFusedCount(std::span<const zigzag::CellRef> source,
                 std::span<const FusedStage> stages);
  std::vector<zigzag::CellRef> compileSteps(std::span<const PathStep> steps,
                                            std::vector<zigzag::CellRef> stream,
                                            bool hasContext,
                                            bool allowInitialEmptyCall = false);
  std::vector<zigzag::CellRef> compileSelector(const PathStep &step,
                                               zigzag::CellRef current,
                                               bool hasContext);
  std::unordered_set<zigzag::CellRef> dynamicStreams_;
  /// The streams that hold a lazy value no step has looked at.
  std::unordered_set<zigzag::CellRef> lazyStreams_;
  /// Mounts in force while compiling: the session's, then the query's own.
  std::unordered_map<std::string, CompilationOptions::Mount> mounts_;
  /// The query's mount and unmount declarations as session events.
  std::vector<CompilationResult::SessionBinding> mountBindings_;
  /// Continues a dimension step's walk from its mount's roots when the walk
  /// found nothing, as a branch on the emitted stream.
  std::vector<zigzag::CellRef>
  emitMountFallback(const SignedDimensionStep &step,
                    std::vector<zigzag::CellRef> walked);
  /// Constant cells that hold a resolved microversion, and the version each
  /// holds. A `let` binds its variable to such a cell, so membership is how a
  /// variable is known to be version-valued (the oracle kept the same map in
  /// versionValues_); the let handling itself is not this file's to edit.
  std::unordered_map<zigzag::CellRef, xanadu::MicroversionId> versionVars_;
  /// Cells written by emitConstant and the session's bound cells: the only
  /// ones whose value is known while compiling.
  std::unordered_set<zigzag::CellRef> constantCells_;

  /// Steps that consume the whole incoming walk instead of one cell at a time
  /// (a per-cell emitMap cannot express a count or a quantifier). Called from
  /// compileSteps ahead of the per-cell dispatch, only for names that are not
  /// user definitions.
  [[nodiscard]] static bool isWholeWalkStep(const FunctionInvocation &fn);
  std::vector<zigzag::CellRef>
  compileWholeWalkStep(const FunctionInvocation &fn,
                       std::span<const zigzag::CellRef> stream,
                       bool hasContext);

  // Lowering stubs, one file per card. Each throws today's refusal until its
  // card fills it in. "Step" stubs are called from compileSelector with the
  // step, the one cell flowing through it and whether a context exists, and
  // return the next stream; "call" stubs are called where a function is used
  // as a value or argument and return the cells it produces.
  /// Q1, compile_path_functions.cpp: sort_into, find, contains, count.
  std::vector<zigzag::CellRef> compilePathFunctionStep(const PathStep &step,
                                                       zigzag::CellRef current,
                                                       bool hasContext);
  std::vector<zigzag::CellRef>
  compilePathFunctionCall(const FunctionInvocation &fn,
                          std::optional<zigzag::CellRef> context);
  /// find(needle): a RelationNext scan over the host's find provider, one
  /// stream of hits; an absent needle answers an empty stream.
  std::vector<zigzag::CellRef>
  compileFind(const FunctionInvocation &fn,
              std::optional<zigzag::CellRef> context);
  std::optional<zigzag::CellRef>
  compilePathFunctionValue(const FunctionInvocation &fn,
                           zigzag::CellRef ctxCell);
  /// Q1, compile_path_functions.cpp: argument-free count() over the whole walk.
  std::vector<zigzag::CellRef>
  compilePathFunctionWalk(const FunctionInvocation &fn,
                          std::span<const zigzag::CellRef> stream);
  /// Q2, compile_root_selectors.cpp: RootSelectorStep, GenesisSelector,
  /// PerspectiveStep, MacroDimensionGroup.
  std::vector<zigzag::CellRef> compileRootSelectorStep(const PathStep &step,
                                                       zigzag::CellRef current,
                                                       bool hasContext);
  /// Q10, compile_path_morphism.cpp: `$p/+d.x => [ ... ]`, in or out of a
  /// perspective block.
  std::vector<zigzag::CellRef> compilePathMorphismStep(const PathStep &step,
                                                       zigzag::CellRef current,
                                                       bool hasContext);
  /// Q3, compile_history.cpp.
  std::vector<zigzag::CellRef>
  compileVersionPinnedStep(const PathStep &step,
                           std::vector<zigzag::CellRef> stream, bool hasContext,
                           bool allowInitialEmptyCall = false);
  std::optional<zigzag::CellRef>
  compileVersionPinnedPath(const PathExpression &path, zigzag::CellRef ctxCell);
  /// Refuses a watch baseline no attached store has: a pin at such a version
  /// answers nothing, but a baseline that is an empty snapshot would report
  /// every live cell as new.
  void requireWatchBaseline(const VersionExpr &since);
  std::optional<zigzag::CellRef>
  compileHistoricalAnchor(const AnchorNode &anchor);
  std::optional<zigzag::CellRef> compileVersionValue(const VersionExpr &version,
                                                     zigzag::CellRef ctxCell);
  /// Q4, compile_watch.cpp.
  std::optional<zigzag::CellRef>
  compileWatchOrPerspectiveStatement(const Statement &statement);
  void compileMountDeclarations(const QueryExpression &query);
  /// Q5, compile_dynamic_view.cpp.
  void compileDynamicShapeProjection(const ShapeLiteral &shape);
  /// V12, compile_dynamic_view.cpp and compile_view_steps.cpp. A view is data
  /// (view_cells.hpp): a cell over the cell it is made of and over its rules,
  /// which are a shape's cells. A step on a stream that may hold views asks
  /// each cell whether it is one and steps those with the frames every
  /// language's steps use (shape_frames.hpp), so the view need not be known
  /// while compiling, and the cell it is over is never given a link.
  static bool isDynamicViewShape(const ShapeLiteral &shape);
  std::vector<zigzag::CellRef>
  lowerDynamicView(const ShapeLiteral &shape,
                   std::span<const zigzag::CellRef> owners);
  /// The rules of a view as the cells of a shape, whose computed rules that are
  /// not a literal have nothing to answer them yet.
  /// A copy of the shape @p shape whose open computed rules, @p open in order,
  /// are answered by values of the run.
  zigzag::CellRef
  bindShape(zigzag::CellRef shape,
            std::span<const VirtualDimensionDefRule *const> open);
  zigzag::CellRef makeViewShape(const ShapeLiteral &shape);
  /// @p handle, or, when it is a shape made in a loop or a body whose computed
  /// rules nothing answers yet, one made at this point of the run that has
  /// what answers them. @p named says that a variable holds it, so its own
  /// variables may be out of reach here.
  zigzag::CellRef answeredShape(zigzag::CellRef handle, bool named);
  /// What answers the computed rule @p rule where a view with it is made: a
  /// function of the cell, a value, or the rule of a held shape.
  zigzag::CellRef computedAnswer(const VirtualDimensionDefRule &rule);
  /// What a table-lookup site is looking at. Every site that asks the table
  /// "what is this cell?" asks this instead, so a view handle (which the
  /// table does not hold) is never taken for a plain cell.
  enum class HandleKind : std::uint8_t {
    None,
    Shape,
    /// Carries the shape marker but is not in the table: cleared, or made by
    /// another session or engine. Its shape is unknown, so it refuses.
    UnrecordedShape,
    Lens,
    ViewHandle,
    /// A first-class rootless path (RP2, path_cells.hpp): the path cell, marked
    /// by an edge. It is applied with ApplyPath and is not a shape or a view.
    PathHandle
  };
  [[nodiscard]] HandleKind handleKindOf(zigzag::CellRef cell) const;
  /// The path dimensions when a path was ever made in this core.
  [[nodiscard]] std::optional<PathDimensions> pathDimensions() const;
  /// RP2: a closed functor as a value. Mints @p steps as a path cell under the
  /// step ceiling of this compile and refuses by name what cannot be one (a
  /// free variable, which is a closure and V6's). @p name is the binding the
  /// refusal names.
  /// RP2: the steps of a variable that holds exactly one path value, read
  /// back from its cells, so a def that is given the handle is specialised as
  /// it is for a closed functor. The handle is immutable and was witnessed when
  /// read, so expanding it here is the copy case of sharing: the steps are
  /// copied into the call and the handle itself is not named by the program.
  [[nodiscard]] std::optional<std::vector<PathStep>>
  pathHandleSteps(const std::string &name) const;
  zigzag::CellRef mintPathValue(std::span<const PathStep> steps,
                                const std::string &name);
  /// RP2: applies the path value @p path to @p subjects, one ApplyPath op.
  std::vector<zigzag::CellRef>
  emitApplyPath(std::span<const zigzag::CellRef> subjects,
                zigzag::CellRef path);
  /// Refuses, by name, a handle used where the graph would compute with a
  /// value; @p op is the operator.
  void refuseHandleOperand(HandleKind kind, std::string_view op) const;

  /// A marked shape handle may be read only where a shape is consumed (a shape
  /// rule or target, a predicate, any/all/none, project/apply_shape, a call
  /// argument or let that passes it on, a top-level return). Every other read
  /// of a variable that holds one refuses through refuseShapeCells with this
  /// one message family. A consumer says so for the very next read only:
  /// compileArgument and compilePathExpression take the flag on entry, so
  /// nothing nested inherits it.
  struct ShapeUse {
    bool consumes{false};
    std::string_view use{"a value here"};
  };
  ShapeUse shapeUse_{};
  ShapeUse takeShapeUse() {
    const ShapeUse taken = shapeUse_;
    shapeUse_            = {};
    return taken;
  }
  struct ShapeUseScope {
    ShapeUseScope(VQLCompiler &compiler, const bool consumes,
                  const std::string_view use)
        : compiler_(compiler), saved_(compiler.shapeUse_) {
      compiler.shapeUse_ = {consumes, use};
    }
    ~ShapeUseScope() { compiler_.shapeUse_ = saved_; }
    ShapeUseScope(const ShapeUseScope &)            = delete;
    ShapeUseScope &operator=(const ShapeUseScope &) = delete;

  private:
    VQLCompiler &compiler_;
    ShapeUse saved_;
  };
  void refuseShapeCells(std::span<const zigzag::CellRef> cells,
                        std::string_view use) const;
  /// True for `$name` alone, as a value or as a path with nothing after it.
  static bool namesBareVariable(const ValueExpr &expression);
  /// `$self` is bound only inside a lambda body (as the closure being
  /// applied); read anywhere else it would be an empty stream like any
  /// unbound name, and is refused by name instead.
  void refuseUnboundSelf(std::string_view name) const;
  static bool namesBareVariable(const PathExpression &path);
  /// Refuses a bare shape variable among the factors of @p condition, where no
  /// candidate exists for it to be tested against.
  void refuseShapeConditions(const BooleanExpr &condition,
                             std::string_view use) const;
  /// Why a step cannot be taken through a handle, or nothing when it can:
  /// only dimension steps, value() and count() follow a view.
  [[nodiscard]] std::optional<std::string>
  viewStepRefusal(const PathStep &step) const;
  /// Whether a step is one the guarded fold takes (a dimension step, or
  /// value()/count() without arguments); any other step refuses handles.
  [[nodiscard]] bool isViewFollowableStep(const PathStep &step) const;
  /// Refuses, for a handle known while compiling, and otherwise at run time,
  /// a view handle used where its provenance would be lost.
  void refuseViewHandles(std::span<const zigzag::CellRef> cells,
                         const std::string &where) const;
  [[nodiscard]] static std::string viewHandleRefusal(const std::string &where);
  /// Refuses a view another core made. Its source and shape are named on
  /// dimensions this core has no number for, so walking it as a plain cell
  /// would answer nothing and say nothing. Only a cell the compiler holds can
  /// be seen, so this is asked where a variable is read.
  void refuseForeignViews(std::span<const zigzag::CellRef> cells) const;
  /// Run-time half of refuseViewHandles for cells the compiler cannot see.
  void rejectViewHandlesAtRunTime(std::span<const zigzag::CellRef> cells,
                                  const std::string &message);
  /// Whether @p query may meet a view made before it or by what it imports.
  [[nodiscard]] bool viewsMayBeMet(const QueryExpression &query) const;
  /// The dimension that tells a view from a plain cell, when a step compiled
  /// now must ask; otherwise notes that one did not.
  std::optional<zigzag::DimRef> viewMarker();
  /// Emits a call of one of the frames that make and step views.
  zigzag::CellRef callShapeFrame(zigzag::CellRef (ShapeFrames::*frame)(),
                                 std::string_view label,
                                 std::span<const zigzag::CellRef> arguments,
                                 std::span<const zigzag::CellRef> results);
  using EmitBody = gleditor::cpp26::function_ref<void()>;
  /// Emits what is done with @p item when it is a view and when it is not.
  void emitWhenView(zigzag::CellRef item, zigzag::DimRef marker,
                    EmitBody whenView, EmitBody whenPlain);
  /// The cells the step @p step reaches from the view @p view, into the stream
  /// @p into.
  void emitViewWalk(zigzag::CellRef view, const SignedDimensionStep &step,
                    zigzag::CellRef into);
  /// A dimension step of a fused walk, from one cell that may be a view.
  std::vector<zigzag::CellRef> emitGuardedWalk(const PathStep &step,
                                               zigzag::CellRef item,
                                               bool hasContext,
                                               zigzag::DimRef marker);
  /// One step of @p stream, whose cells may be views: a plain cell is stepped
  /// as ever, a view by its rules. Every cell a view's step reaches is given as
  /// a view of the same rules.
  std::vector<zigzag::CellRef>
  emitViewStep(const PathStep &step, std::span<const zigzag::CellRef> stream,
               bool hasContext, zigzag::DimRef marker);
  zigzag::CellRef emitLinkRead(zigzag::CellRef from, zigzag::DimRef dimension);
  /// Whether @p value is the empty reference: how a probe (Link, DimByName)
  /// is asked whether it found nothing, by kind and not by the truth of the
  /// cell it found.
  zigzag::CellRef emitIsAbsent(zigzag::CellRef value, std::string_view label);
  void emitRequire(zigzag::CellRef condition, const std::string &message);
  void emitJump(zigzag::CellRef target);
  /// What emitted steps do to a dimension: a number the program knows or a
  /// slot the graph computes (a view's pivot target, read from its rule).
  struct DimOperand {
    std::optional<zigzag::DimRef> fixed;
    zigzag::CellRef slot{};
    static DimOperand constant(zigzag::DimRef dimension) {
      return DimOperand{.fixed = dimension, .slot = {}};
    }
    static DimOperand fromSlot(zigzag::CellRef cell) {
      return DimOperand{.fixed = std::nullopt, .slot = cell};
    }
  };
  void bindDimension(zigzag::CellRef op, const DimOperand &dimension);
  zigzag::CellRef emitExtreme(zigzag::CellRef anchor,
                              const DimOperand &dimension,
                              zigzag::DimVector direction);
  void emitRefuseCycle(zigzag::CellRef extreme, const DimOperand &dimension,
                       zigzag::DimVector direction, std::string_view what);
  /// The creation chain of a `+d.x%...` step: one fresh cell per value at the
  /// end of the rank, each in a mutation group of its own.
  std::vector<zigzag::CellRef>
  compileDimensionCreation(zigzag::CellRef current,
                           const SignedDimensionStep &step,
                           const DimOperand &dimension);
  /// Thrown while compiling when a view is made after a step was compiled that
  /// does not ask for one; the compile then restarts with every step asking.
  struct ViewsMetLater {};
  CompilationResult compileOnce(const QueryExpression &query,
                                const CompilationOptions &options,
                                bool viewsMet);
  std::unordered_set<zigzag::CellRef> sessionCells_;
  /// Whether steps of the path being compiled may meet a handle: its anchor is
  /// a variable or a context, or a projection made it.
  bool guardSteps_{false};
  bool viewGuardsSkipped_{false};
  /// Whether a cell a step of this query meets may be a view.
  bool viewsMet_{false};
  std::optional<zigzag::DimRef> viewMarker_;
  /// The frames of this program that make and step views, and how many of
  /// their instructions are listed among the program's.
  std::optional<ShapeFrames> shapeFrames_;
  std::size_t shapeFrameOps_{0};
  mutable std::optional<PathDimensions> pathDimensions_;
  zigzag::CellRef emitRawCopy(zigzag::CellRef value);
  zigzag::CellRef emitReferenceCopy(zigzag::CellRef reference);
  std::vector<zigzag::CellRef> compileLensStep(const PathStep &step,
                                               zigzag::CellRef current,
                                               bool hasContext);
  std::vector<zigzag::CellRef>
  compileLensCall(const FunctionInvocation &fn,
                  std::optional<zigzag::CellRef> context);
  std::optional<zigzag::CellRef> compileLensValue(const FunctionInvocation &fn,
                                                  zigzag::CellRef ctxCell);
  /// Q-LENS. A lens is a pair of callback lambdas the compiler keeps under a
  /// handle cell (the shape table); applying `$source/$lens` compiles get, and
  /// `$source/$lens%value` compiles put, at that step.
  zigzag::CellRef registerLens(LensPair pair);
  /// The lens variable @p name is bound to, if it is bound to one.
  std::optional<LensPair> lensBoundTo(const std::string &name) const;
  std::vector<zigzag::CellRef>
  compileLensApplication(const SignedDimensionStep &step, const LensPair &lens,
                         zigzag::CellRef source, bool hasContext);
  /// V6 item 3. A lens that is a value at run time, not syntax: its callbacks
  /// are closures (captures taken at creation), the get closure's root carries
  /// a lens record that reaches the put closure's root, and
  /// applying it emits ApplyLens. Chosen when a callback captures a variable or
  /// the lens is made inside a def or closure; any other lens stays static.
  zigzag::CellRef compileRuntimeLens(const LensPair &pair,
                                     const std::vector<std::string> &captured);
  /// Whether @p cell is known, now, to be a run-time lens: made by this
  /// compile, or a session cell that carries a lens record.
  [[nodiscard]] bool isRuntimeLens(zigzag::CellRef cell) const;
  /// `$source/$lens` and `$source/$lens%value` over run-time lens cells. The
  /// same refusals as compileLensApplication, by the same words.
  std::vector<zigzag::CellRef>
  compileRuntimeLensApplication(const SignedDimensionStep &step,
                                std::span<const zigzag::CellRef> lens,
                                zigzag::CellRef source, bool hasContext);
  std::vector<zigzag::CellRef>
  emitApplyLens(std::span<const zigzag::CellRef> lens, zigzag::CellRef source,
                std::optional<zigzag::CellRef> replacement);
  /// Cells this compile made as run-time lenses (their slots hold the root).
  std::unordered_set<zigzag::CellRef> runtimeLensSlots_;
  std::optional<zigzag::CellRef> compileShapeValue(const ShapeLiteral &shape,
                                                   zigzag::CellRef ctxCell);
  /// Q-SHAPEVAR, compile_shape_value.cpp. A shape is syntax: it is expanded
  /// (variables, shape-returning calls and nested literals concatenated, right
  /// most rule last) while compiling and handed to the static projection
  /// paths. `registerShape` gives an expanded shape a handle cell.
  /// A shape value is a handle that heads its rules as cells (shape_cells.hpp).
  /// A Binding is the handle a shape function's parameter is bound to while the
  /// body expands: it is made from a shape the caller already holds, so no
  /// target is evaluated for it.
  /// A View is the rules of a view: a computed rule stays one, for each cell.
  enum class ShapeMint : std::uint8_t { Value, Binding, View };
  zigzag::CellRef registerShape(ShapeLiteral expanded,
                                ShapeMint mint = ShapeMint::Value);
  /// compile_shape_cells.cpp. The handle, among those the session or this
  /// query already holds, that stands for exactly @p expanded, when its cells
  /// follow from its text alone and the held handle's witness still holds.
  /// The lowest such cell, so the answer does not depend on table order.
  [[nodiscard]] std::optional<zigzag::CellRef>
  heldShapeEqualTo(const ShapeLiteral &expanded) const;
  /// compile_shape_cells.cpp. Writes @p expanded's rules under @p shape as
  /// cells; @p rulesLeft is the rule budget the whole tree shares.
  void fillShapeCells(zigzag::CellRef shape, const ShapeLiteral &expanded,
                      const ShapeDimensions &dims, ShapeMint mint,
                      std::size_t depth, std::size_t &rulesLeft);
  /// Captures one rule's target onto @p rule as the data its kind names; see
  /// shape_cells.hpp for the four forms.
  /// True when the target is a nested shape.
  /// The one shape handle variable @p name holds, when a rule may link to it
  /// instead of copying its rules: a single, witnessed, not-late handle.
  std::optional<zigzag::CellRef> singleHeldShape(const std::string &name) const;
  /// Links @p rule's nested edge to the held @p handle, charging the ceilings
  /// as copying @p inner (its expansion) would have.
  void shareHeldShape(zigzag::CellRef rule, zigzag::CellRef handle,
                      const ShapeLiteral &inner, const ShapeDimensions &dims,
                      std::size_t depth, std::size_t &rulesLeft);
  bool captureShapeTarget(zigzag::CellRef rule, const DimensionShapeRule &spec,
                          const ShapeDimensions &dims, ShapeMint mint,
                          std::size_t depth, std::size_t &rulesLeft);
  /// Emits the graph that evaluates a computed target once and writes a fresh
  /// scalar copy (or the void marker) onto @p rule.
  /// The handle @p held stands for when only the run-time reader can test it:
  /// one of its rules has a path target (d.vortex.via), which no static
  /// lowering can read, or shares another handle by a box (d.vortex.nested),
  /// which the compile-time table holds only as the name of a variable in the
  /// scope it was made in. Absent when neither does, so the literal lowering
  /// stands. Refuses by name what the reader would refuse at run time.
  std::optional<zigzag::CellRef>
  runTimeShapeHandle(std::span<const zigzag::CellRef> held,
                     const std::string &name);
  /// The handle the second argument of apply_shape (@p projects false) or of
  /// project (@p projects true) stands for when only the run-time opcode
  /// (ApplyShape, ShapeProject) can read it: a bare variable holding exactly
  /// one shape handle the compile-time table has no record of (another session
  /// or engine, a cleared session), or one that shares another handle by a
  /// box. Absent when the static lowering can read the shape, which then
  /// stands: a recorded literal, a path target, a composition. Refuses by
  /// name, where the query is compiled, whatever the opcode would refuse when
  /// it runs, so a query that cannot use the shape stops before it has changed
  /// or minted anything.
  std::optional<zigzag::CellRef>
  runTimeApplyShapeHandle(const ValueExpr &expression, bool projects);
  /// apply_shape of the handle @p handle by one ApplyShape op, in one mutation
  /// group; the stream of subjects it answers is the static lowering's.
  /// project of the handle @p handle by one ShapeProject op; the stream of
  /// subjects it answers is compileProject's.
  std::vector<zigzag::CellRef>
  compileShapeProjectOpcode(const FunctionInvocation &fn,
                            zigzag::CellRef handle,
                            std::optional<zigzag::CellRef> context);
  std::vector<zigzag::CellRef>
  compileApplyShapeOpcode(const FunctionInvocation &fn, zigzag::CellRef handle,
                          std::optional<zigzag::CellRef> context);
  /// The cells variable @p name holds, whichever way it is bound.
  std::vector<zigzag::CellRef> cellsHeldBy(const std::string &name) const;
  /// One ShapeHolds op testing @p candidate against the handle @p handle.
  zigzag::CellRef emitShapeHolds(zigzag::CellRef candidate,
                                 zigzag::CellRef handle);
  /// The bare test `[$x]` or `[f(...)]` of a value known when the query runs:
  /// ShapeHolds when it is a shape, wherever it was made, and @p truth
  /// otherwise.
  zigzag::CellRef emitValueTest(std::span<const zigzag::CellRef> value,
                                zigzag::CellRef truth,
                                zigzag::CellRef candidate);
  /// Whether @p expression may be a shape this compiler has not seen made: it
  /// is a variable or a call, in code that a caller runs or that calls an
  /// imported routine, or a call of a function value.
  [[nodiscard]] bool mayBeUnseenShape(const ValueExpr &expression) const;
  /// The bare test of @p expression, a shape or a value, for @p candidate.
  std::optional<zigzag::CellRef> compileBareTest(const ValueExpr &expression,
                                                 zigzag::CellRef candidate);
  /// ShapeHolds for @p held when runTimeShapeHandle says it needs one.
  std::optional<zigzag::CellRef>
  emitShapeHoldsForRunTimeShape(std::span<const zigzag::CellRef> held,
                                zigzag::CellRef candidate,
                                const std::string &name);
  /// A rule's path target (d.vortex.via): a rule-owned copy of @p steps.
  void linkPathTarget(zigzag::CellRef rule, const DimensionShapeRule &spec,
                      const ShapeDimensions &dims,
                      std::span<const PathStepSpec> steps);
  /// The same for a path value held by a variable: its witness is checked now.
  void linkPathValue(zigzag::CellRef rule, const DimensionShapeRule &spec,
                     const ShapeDimensions &dims, zigzag::CellRef source,
                     const std::string &name);
  /// How emitShapeTargetCapture treats a target that yields nothing: a plain
  /// rule's is the void rule (it never matches); a computed rule's is refused.
  /// A default's is refused too, and names itself as one.
  enum class TargetCapture : std::uint8_t { Plain, Computed, Default };
  void emitShapeTargetCapture(zigzag::CellRef rule,
                              const DimensionShapeRule &spec,
                              const ShapeDimensions &dims,
                              TargetCapture mode = TargetCapture::Plain);
  /// True when a computed rule (`+d.x := expr`) of a shape being made is
  /// captured by value now (route (a), section 8 of the shape design): it reads
  /// no candidate and is not made where one handle serves many turns. Refuses
  /// by name a value that is a shape, a closure, a handle or an unbound name.
  bool capturesByValue(const VirtualDimensionDefRule &rule, ShapeMint mint);
  /// Refuses by name a default (`+d.x ?: v`) whose value is not closed: a
  /// shape, a closure, a path, a name that holds one or none, or anything read
  /// from the subject. @p mint decides whether names are looked up (a scratch
  /// binding evaluates nothing). Returns true when the value is a scalar
  /// literal, which needs no evaluation.
  bool requireClosedDefault(const DimensionDefaultRule &rule, ShapeMint mint);
  /// Writes a default's rule cell: the dimension edge and one captured scalar.
  void captureDefaultRule(zigzag::CellRef rule,
                          const DimensionDefaultRule &spec,
                          const ShapeDimensions &dims, ShapeMint mint);
  /// A cell of its own with the value of @p literal.
  zigzag::CellRef scalarCell(const ScalarLiteral &literal);
  /// Links @p rule to what answers the computed rule @p computed, when that is
  /// known where the shape is made; a view made of the shape gives it
  /// otherwise.
  void answerComputedRule(zigzag::CellRef rule,
                          const VirtualDimensionDefRule &computed,
                          const ShapeDimensions &dims, ShapeMint mint);
  /// Whether @p rule, of the shape a variable holds, has what answers it: this
  /// compile gave it one, or an earlier query did.
  [[nodiscard]] bool ruleIsAnswered(zigzag::CellRef rule) const;
  /// The computed rules this compile emits an answer for.
  std::unordered_set<zigzag::CellRef> answeredRules_;
  /// True when the table records @p handle with a computed rule, at any depth.
  bool holdsComputedRule(zigzag::CellRef handle) const;
  void appendShapeRules(ShapeLiteral &result, const ShapeLiteral &from);
  ShapeLiteral shapeOfVariable(const std::string &name);
  /// @p shape, the rules of the held shape @p handle, whose computed rules name
  /// the cells that hold what answers them.
  [[nodiscard]] ShapeLiteral withHeldAnswers(ShapeLiteral shape,
                                             zigzag::CellRef handle) const;
  /// Records the path cell of each of @p cell's path-target rules against the
  /// target expression of the table rule it was made from, for apply_shape.
  /// Refuses by name a path that is stale or not rootless, and a path target
  /// that is not on a top-level rule (a nested shape is not assigned).
  void recordViaPaths(zigzag::CellRef cell, const ShapeLiteral &table,
                      const std::string &name);
  /// The one cell @p stream holds, or a run-time assertion naming @p what.
  zigzag::CellRef emitExactlyOneCell(zigzag::CellRef stream,
                                     const std::string &what);
  /// The rules a marked handle stands for; refuses a handle with no record.
  const ShapeLiteral &shapeOfHandle(zigzag::CellRef cell,
                                    const std::string &name);
  ShapeLiteral expandShape(const ShapeLiteral &shape);
  ShapeLiteral staticShapeOfCall(const FunctionInvocation &call);
  /// A literal, a variable or a call of a shape-returning definition as a
  /// shape; nullopt when @p expression is none of those.
  std::optional<ShapeLiteral> resolveShapeValue(const ValueExpr &expression);
  /// The handle of a call to a definition whose body is a shape literal;
  /// nullopt when @p call names no such definition.
  std::optional<zigzag::CellRef>
  compileShapeCall(const FunctionInvocation &call);
  /// Q9, compile_field_weave.cpp.
  void compileFieldWeave(const FieldWeave &weave, zigzag::CellRef resultStream);
  /// S1, compile_semantic_shape.cpp: project, apply_shape.
  std::vector<zigzag::CellRef> compileSemanticShapeStep(const PathStep &step,
                                                        zigzag::CellRef current,
                                                        bool hasContext);
  std::vector<zigzag::CellRef>
  compileSemanticShapeCall(const FunctionInvocation &fn,
                           std::optional<zigzag::CellRef> context);
  std::vector<zigzag::CellRef>
  compileProject(const FunctionInvocation &fn, const ShapeLiteral &shape,
                 std::optional<zigzag::CellRef> context);
  std::optional<zigzag::CellRef>
  compileSemanticShapeValue(const FunctionInvocation &fn,
                            zigzag::CellRef ctxCell);
  /// S2, compile_semantic_quantifiers.cpp: any, all, none, one, optional_one,
  /// first, same_cell.
  std::vector<zigzag::CellRef>
  compileSemanticQuantifierStep(const PathStep &step, zigzag::CellRef current,
                                bool hasContext);
  std::vector<zigzag::CellRef>
  compileSemanticQuantifierCall(const FunctionInvocation &fn,
                                std::optional<zigzag::CellRef> context);
  std::optional<zigzag::CellRef>
  compileSemanticQuantifierValue(const FunctionInvocation &fn,
                                 zigzag::CellRef ctxCell);
  /// Argument-free any(), all(), none(), one(), optional_one(), first() over
  /// the whole incoming walk.
  std::vector<zigzag::CellRef>
  compileSemanticQuantifierWalk(const FunctionInvocation &fn,
                                std::span<const zigzag::CellRef> stream,
                                bool hasContext);

  // AST compilation subroutines
  std::optional<zigzag::CellRef> compileQuery(const QueryExpression &query);
  /// The same for a query whose lazy values lazy_syntax.hpp has marked.
  std::optional<zigzag::CellRef>
  compileMarkedQuery(const QueryExpression &query,
                     const FrameEligibility &frameEligibility);
  /// A variable bound to a lazy value lasts for its query. One that replaces
  /// a variable the session already holds is evaluated in full instead, so the
  /// next query never reads the old value.
  void settleLazyBindings(const CompilationOptions &options);
  std::vector<zigzag::CellRef>
  compileCall(const DefDeclaration &definition,
              const std::vector<ValueExpr> &arguments,
              std::optional<zigzag::CellRef> context, bool ufcs,
              bool entersActiveCallStack = true, bool tailPosition = false);
  std::vector<zigzag::CellRef>
  compileClosureInvocation(const RuntimeClosureInvocation &invocation,
                           std::optional<zigzag::CellRef> context,
                           zigzag::vortex::ClosureCallMode mode,
                           bool tailPosition = false);
  /// Resolves the query's imports on this core (OAF-23 step 2): each name
  /// is a Routine or Generator export of the module current at its path.
  void resolveImports(const QueryExpression &query);
  /// A call of an imported export: a LinkedCall through a binding row of the
  /// module being built, or, in a plain compile, a direct call of the
  /// callee's descriptor, which lives on this core. With @p ufcs and a
  /// context, the context is the first actual when the callee takes more
  /// than the call passes, as for a def.
  /// With @p each, a linked call is a LinkedCallEach, which answers once
  /// per answer of the callee, each a one-item stream.
  std::vector<zigzag::CellRef> compileImportedCall(
      const std::string &name, const FunctionInvocation &invocation,
      std::optional<zigzag::CellRef> context, bool ufcs, bool each = false);
  /// Whether a path step calling @p name can run as a backtracking stage of
  /// a fused nest: an imported generator or routine in an instance's image,
  /// called by a module build.
  [[nodiscard]] bool isLinkedImageCall(const std::string &name) const;
  /// Whether @p name is an import that gives lazy answers (ext.lazy).
  [[nodiscard]] bool isLazyCall(const std::string &name) const;
  [[nodiscard]] bool isImported(const std::string &name) const {
    return importedFunctions_.contains(name);
  }
  std::vector<zigzag::CellRef> compileReusableFrameCall(
      const DefDeclaration &definition, const std::vector<ValueExpr> &arguments,
      std::optional<zigzag::CellRef> context, bool ufcs,
      std::vector<ClosedFunctorFormalKey> functorTemplates,
      std::vector<StaticFunctorProgram> staticFunctorPrograms,
      std::vector<std::string> extraCaptureNames,
      std::vector<std::string> requiredProgramCaptureNames,
      bool tailPosition = false);
  /// Compiles @p value as the whole of a frame's result, where a call may
  /// replace the frame (DEPTHTAIL, vortex-closure-recursion.md section 8.3).
  /// Returns true when the call was lowered to a tail row, which has no
  /// output and ends the path: @p results is then empty and the path is
  /// closed with abandonTail.
  [[nodiscard]] bool compileTailValue(const ValueExpr &value,
                                      std::optional<zigzag::CellRef> context,
                                      std::vector<zigzag::CellRef> &results);
  /// Ends the current instruction path after a tail row, which may have no
  /// `+d.spin` successor: the next opcode is linked from a fresh cell that
  /// nothing reaches (as vlace's LowerContext::abandonTail does), so a label
  /// placed next keeps the predecessor VortexCore::hasPipeline expects.
  void abandonTail();
  void compilePendingFrameDefinitions();
  void compileFrameDefinition(const DefDeclaration &definition,
                              const FrameDefinitionKey &key);
  class IsolatedCompileState;
  struct PreparedContractValidator {
    zigzag::CellRef descriptor;
    std::size_t id;
    std::vector<zigzag::CellRef> frozenStreams;
  };
  PreparedContractValidator
  prepareContractValidator(const TypeExpr &type,
                           std::span<const zigzag::CellRef> subjects);
  zigzag::CellRef
  invokeContractValidator(const PreparedContractValidator &prepared);
  zigzag::CellRef
  compileContractValidator(const TypeExpr &type,
                           std::span<const zigzag::CellRef> subjects);
  zigzag::CellRef openGuardScope(std::string_view label);
  void closeGuardScope(zigzag::CellRef token, std::string_view label);
  void pushContractGuard(const PreparedContractValidator &prepared,
                         std::string_view diagnostic, std::string_view label);
  zigzag::CellRef beginMutationGroup(std::string_view label);
  void endMutationGroup(zigzag::CellRef token, std::string_view label);
  void finalizeNativeFrame(
      zigzag::CellRef descriptor, zigzag::vortex::FrameDescriptorSpec &spec,
      std::optional<FrameDefinitionKey> definitionKey = std::nullopt);
  zigzag::CellRef emitNativeFrameReturn(zigzag::CellRef descriptor,
                                        std::string_view label);
  [[nodiscard]] zigzag::CellRef
  normalizeFrameStream(std::span<const zigzag::CellRef> cells);
  /// The same, known as a stream to what reads it next.
  zigzag::CellRef streamOf(std::span<const zigzag::CellRef> cells);
  std::vector<zigzag::CellRef>
  compileArgument(const ValueExpr &argument,
                  std::optional<zigzag::CellRef> context);
  std::optional<zigzag::CellRef>
  compileBuiltinInvocation(const FunctionInvocation &invocation,
                           std::optional<zigzag::CellRef> context);
  std::vector<zigzag::CellRef> emitContractDefaultSlots(const TypeExpr &type);
  zigzag::CellRef emitContractMatch(const TypeExpr &type,
                                    std::span<const zigzag::CellRef> subjects,
                                    bool bindCaptures);
  zigzag::CellRef
  emitContractGraphMatch(const TypeExpr &type,
                         std::span<const zigzag::CellRef> subjects,
                         bool bindCaptures);
  void validateContractAliases(const TypeExpr &type);
  void emitRequiredContractMatch(const TypeExpr &type,
                                 std::span<const zigzag::CellRef> subjects,
                                 std::string_view functionName);
  void chargeContractEmission();
  zigzag::CellRef mintContractLabel(std::string_view label);
  class ContractGraphBackend;
  std::unordered_map<std::string, DefDeclaration> definitions_;
  std::unordered_map<std::string, std::vector<std::string>>
      frameFreeCaptureNames_;
  /// Why the eligibility analysis kept a def off a reusable frame, by name;
  /// a module export refuses with this text.
  std::unordered_map<std::string, std::string> frameRefusalReasons_;
  /// A closure lambda's shape, path and lens variables, bound in its body as
  /// the handle cell itself (not captured as a stream), by frame name.
  std::unordered_map<std::string,
                     std::vector<std::pair<std::string, zigzag::CellRef>>>
      frameStaticHandles_;
  /// The closure lambdas whose bodies name `$self`, by frame name: their frame
  /// takes the closure's own cell as one more argument port after the captures
  /// (ClosureInputSource::Self).
  std::unordered_set<std::string> frameSelfLambdas_;
  /// Whether @p name, as the body being compiled sees it, is the handle
  /// @p cell its enclosing lambda was bound to (and not a name rebound since).
  [[nodiscard]] bool boundAsLambdaHandle(const std::string &name,
                                         zigzag::CellRef cell) const;
  std::unordered_set<std::string> readOnlyDefinitions_;
  std::unordered_map<std::string, std::vector<std::string>>
      frameRequiredDefaultCaptureBindings_;
  std::unordered_map<std::string, std::vector<std::string>>
      frameConditionalRequiredDefaultCaptureBindings_;
  std::unordered_map<std::string, std::vector<std::string>>
      frameOmittedRestRequiredDefaultCaptureBindings_;
  std::unordered_map<std::string, std::vector<std::size_t>>
      frameFunctorFormalIndices_;
  std::unordered_map<std::string, std::vector<FunctorApplicationScope>>
      frameFunctorApplicationScopes_;
  struct FrameDefinitionState {
    zigzag::CellRef descriptor;
    std::vector<ClosedFunctorFormalKey> functorTemplates;
    std::vector<StaticFunctorProgram> staticFunctorPrograms;
    std::vector<std::string> extraCaptureNames;
    std::vector<std::string> requiredCaptureNames;
    std::optional<std::size_t> functorVariantOrdinal;
    std::optional<zigzag::CellRef> entry;
    bool queued{false};
    bool compiled{false};
  };
  std::unordered_map<FrameDefinitionKey, FrameDefinitionState,
                     FrameDefinitionKeyHash>
      frameDefinitions_;
  std::unordered_set<std::string> reusableFrameDefinitions_;
  std::vector<FrameDefinitionKey> pendingFrameDefinitions_;
  std::unordered_set<zigzag::CellRef> frameMutableSlots_;
  bool compilingFrameDefinition_{false};
  /// How many iterator or quantifier bodies the code being emitted is inside:
  /// a cell the compiler mints once is written once per turn there.
  std::size_t loopDepth_{0};
  /// Shape handles this compile made with a rule marked d.vortex.late, and
  /// whether the one being filled has one. A late handle is read by the
  /// consumers of this query only (shapeOfHandle).
  std::unordered_set<zigzag::CellRef> lateHandles_;
  bool lateTargetMade_{false};
  struct LoopScope {
    explicit LoopScope(VQLCompiler &compiler) : compiler_(compiler) {
      ++compiler_.loopDepth_;
    }
    ~LoopScope() { --compiler_.loopDepth_; }
    LoopScope(const LoopScope &)            = delete;
    LoopScope &operator=(const LoopScope &) = delete;

  private:
    VQLCompiler &compiler_;
  };
  std::string compilingFrameDefinitionName_;
  std::vector<std::string> activeCalls_;
  std::size_t maxNamedFrameVariants_{};
  std::size_t remainingClosedFunctorTemplateWork_{};
  std::size_t remainingClosureCaptureWork_{};
  std::size_t nextFunctorVariantOrdinal_{};
  std::size_t nextClosureLambdaId_{};
  std::size_t remainingGeneratedOpcodes_{};
  std::size_t remainingFrameDescriptorRecords_{};
  std::optional<zigzag::CellRef> ambientContext_;
  std::vector<zigzag::CellRef> contextInputs_;
  std::unordered_map<std::string, std::vector<zigzag::CellRef>> streamBindings_;
  std::optional<zigzag::CellRef>
  compileExecutionBlock(const ExecutionBlock &block);
  std::optional<zigzag::CellRef>
  compilePathExpression(const PathExpression &path, zigzag::CellRef ctxCell);
  void validateShapeProjection(const ShapeLiteral &shape);
  void compileShapeProjection(const ShapeLiteral &shape, zigzag::CellRef owner);
  /// @p allowViews is true only where a path projects its own result: a
  /// projection with pivot or computed rules answers view handles there, and
  /// is refused everywhere a projection is a mutation (project, apply_shape).
  std::vector<zigzag::CellRef>
  applyShapeProjection(std::span<const zigzag::CellRef> owners,
                       const ShapeLiteral &shape, bool allowViews = false);
  std::optional<zigzag::CellRef> compileAnchor(const AnchorNode &anchor);
  std::optional<zigzag::CellRef> compilePathStep(const PathStep &step,
                                                 zigzag::CellRef inStreamCell);
  zigzag::CellRef emitFirstCell(zigzag::CellRef input);
  zigzag::CellRef emitCellPresence(zigzag::CellRef candidate);
  /// Probes @p anchor's neighbour on @p dimension and @p direction and branches
  /// past whatever the caller emits next when there is one. Returns the label
  /// the caller appends after that code (appendOpcode). An edge to a cell that
  /// holds Absent is a neighbour, so it is not replaced.
  zigzag::CellRef emitSkipUnlessAbsent(zigzag::CellRef anchor,
                                       zigzag::DimRef dimension,
                                       zigzag::DimVector direction);
  /// Fails the program, naming @p what, when @p extreme still has a neighbour
  /// on @p dimension in @p direction. A rank walk stops at the first repeated
  /// cell, so the "last" cell of a cycle still links onwards; attaching there
  /// would splice into the loop and break the links already in it.
  void emitRefuseCycle(zigzag::CellRef extreme, zigzag::DimRef dimension,
                       zigzag::DimVector direction, std::string_view what);
  zigzag::CellRef
  emitContextFallback(zigzag::CellRef candidate,
                      std::optional<zigzag::CellRef> previousContext);
  zigzag::CellRef emitStreamPresence(std::span<const zigzag::CellRef> inputs);
  std::optional<zigzag::CellRef> compileBooleanExpr(const BooleanExpr &expr,
                                                    zigzag::CellRef ctxCell);
  std::optional<zigzag::CellRef>
  compileCandidatePredicate(const BooleanExpr &expr, zigzag::CellRef candidate);
  std::optional<zigzag::CellRef> compileValueExpr(const ValueExpr &expr,
                                                  zigzag::CellRef ctxCell);
  /// The closure value @p lambda is. With @p fixedContext its body always
  /// reads that cell as `.`, whoever applies it.
  zigzag::CellRef
  compileClosureLambda(const PathLambda &lambda,
                       std::optional<zigzag::CellRef> fixedContext = {});
  /// Whether @p expression is the name of an import or a def, alone.
  [[nodiscard]] bool namesFunction(const ValueExpr &expression) const;
  /// The closure of the import or def @p argument names, for a parameter of
  /// the function type @p type; nothing when it names none.
  std::optional<zigzag::CellRef>
  compileNamedFunction(const ValueExpr &argument,
                       const zigzag::vortex::abi::SignatureType &type);
  /// The calls lazy_syntax.hpp marks: makes, passes on or looks at a lazy
  /// value. The answer is a stream.
  zigzag::CellRef compileLazyCall(const FunctionInvocation &call,
                                  std::optional<zigzag::CellRef> context);
  std::optional<zigzag::CellRef> compileComparison(const ComparisonExpr &comp,
                                                   zigzag::CellRef ctxCell);
  zigzag::CellRef
  compileCartesianComparison(zigzag::vortex::VqlComparisonKind comparison,
                             std::span<const zigzag::CellRef> left,
                             std::span<const zigzag::CellRef> right);
  zigzag::CellRef compileShapePredicate(const ShapeLiteral &shape,
                                        zigzag::CellRef candidate);
  /// Q-SHAPEPRED, compile_shape_predicate.cpp. A predicate that is a shape
  /// held by a variable, or returned by a call, lowers as the literal it
  /// stands for; nullopt when @p expression is neither (an ordinary value, a
  /// functor, a variable bound to no handle), which the caller keeps handling
  /// as before.
  std::optional<zigzag::CellRef>
  compileShapePredicateValue(const ValueExpr &expression,
                             zigzag::CellRef candidate);
  /// @p shape with every variable, call and nested-literal rule (also inside
  /// targets) replaced by the rules it names. Returns @p shape itself when it
  /// names nothing, so a plain literal compiles exactly as before.
  /// The predicate of a compiled cell that turns out to be a shape handle;
  /// nullopt for any other cell.
  std::optional<zigzag::CellRef>
  shapePredicateOfCell(zigzag::CellRef value, zigzag::CellRef candidate);
  const ShapeLiteral &resolvedPredicateShape(const ShapeLiteral &shape);
  ShapeLiteral expandPredicateShape(const ShapeLiteral &shape);
  std::optional<ShapeLiteral> shapeNamedByTarget(const ValueExpr &target);
  bool variableHoldsHandle(const std::string &name) const;
  /// True when @p argument is known while compiling to be a shape: a literal,
  /// a variable bound to a shape handle (recorded or not), or a call of a
  /// definition whose whole body is a shape literal.
  bool argumentNamesShape(const ValueExpr &argument) const;
  /// True when calling @p call returns a shape: the definition's whole body is
  /// a shape literal, names a parameter that was given a shape, or calls a
  /// definition that does, so a definition that returns its argument is
  /// followed instead of its result being read as a value.
  bool callReturnsShape(const FunctionInvocation &call) const;
  bool returnsShapeGiven(const DefDeclaration &definition,
                         const std::vector<bool> &argumentIsShape,
                         std::size_t depth) const;

  // Library / Executable structure emission
  zigzag::CellRef linkAsExecutable(zigzag::CellRef entryOp);
  /// The frames of the defs CompilationOptions::module exports, reserved
  /// before the pending frames are compiled; refuses a def that is not
  /// frame-eligible and closed, by name.
  std::vector<zigzag::CellRef>
  queueModuleExports(const CompilationOptions::ModuleBuild &build);
  /// Records the module: one closure descriptor per exported def over its
  /// frame, the entry when asked for, every op and the services they need.
  zigzag::vortex::abi::ModuleBuilder
  recordModule(const CompilationOptions &options,
               const std::vector<zigzag::CellRef> &frames);

  zigzag::vortex::VortexCore &core_;
  zigzag::vortex::VortexVM &vm_;
  gleditor::cpp26::optional<MultiStoreCoordinator &> coordinator_;

  std::optional<zigzag::CellRef> entryOp_;
  std::optional<zigzag::CellRef> currentOp_;
  /// The one value expression a call may be lowered as a tail call for, set
  /// by compileTailValue only while it compiles that node; compared by
  /// identity so no argument or operand of it ever matches.
  const ValueExpr *tailCandidate_{nullptr};
  /// The execution block that is the last statement of a frame body, whose
  /// return and if arms are tail positions (consumed on entry).
  const ExecutionBlock *tailBlock_{nullptr};
  /// A call lowering set this when it emitted a tail row for the candidate.
  bool tailRowEmitted_{false};
  /// This compile emitted a tail application of a closure other than the
  /// frame's own `$self`, whose callee may return a Cell: a module holding it
  /// requires ext.tail-call.cell-result.
  bool cellResultTailEmitted_{false};
  /// The imported exports by local name, resolved at the start of a compile.
  std::unordered_map<std::string, zigzag::vortex::abi::ImportTarget>
      importedFunctions_;
  /// How each import was asked for, to bind it again as a function value.
  std::unordered_map<std::string, zigzag::vortex::abi::CalleeRequest>
      importRequests_;
  /// Whether this compile records a module, so an import is a LinkedCall.
  bool buildingModule_{false};
  /// Each LinkedCall's holder and the import it links, in emission order;
  /// recordModule names the dependencies and link sites from them.
  struct PendingLinkSite {
    zigzag::CellRef holder;
    zigzag::vortex::abi::ModuleId id;
    zigzag::vortex::abi::ExportKey key;
  };
  std::vector<PendingLinkSite> pendingLinkSites_;
  /// Whether the frame being compiled may be replaced by a call. A guard it
  /// owes would be skipped (the VM refuses it by name), so a typed or
  /// destructuring formal qualifies only in a definition whose call graph is
  /// read-only, which omits the guard. A return type is a postcondition: the
  /// frame may be replaced only by a call whose callee declares that same type
  /// (`frameReturnType_`), whose own check then discharges it.
  bool frameTailEligible_{false};
  /// The return type the frame being compiled declares, if any.
  const TypeExpr *frameReturnType_{nullptr};
  /// The frame's own `$self` slot, so a call of `$self` is known to apply
  /// this frame's lambda and not a name that shadows it.
  std::optional<zigzag::CellRef> frameSelfSlot_;
  std::vector<zigzag::CellRef> allOps_;
  std::vector<zigzag::CellRef> lastResultCells_;

  std::unordered_map<std::string, std::optional<zigzag::CellRef>> varBindings_;
  std::unordered_map<std::string, std::vector<PathStep>> functorBindings_;
  ShapeLimits shapeLimits_{};
  std::size_t remainingShapeProjectionRules_{defaultShapeMaxRules};
  std::size_t remainingShapePredicateRules_{defaultShapeMaxRules};
  std::size_t remainingShapePredicateValidationNodes_{defaultShapeMaxRules};
  std::size_t remainingContractEmissions_{};
  std::size_t nextContractValidatorId_{};
  bool compilingGraphContract_{false};
  std::unordered_map<const ValueExpr *, zigzag::CellRef> shapeTargetConstants_;
  /// A target expression of an expanded predicate shape that names a handle
  /// only the run-time reader can test; the predicate emits ShapeHolds for the
  /// neighbour instead of inlining the rules.
  std::unordered_map<const ValueExpr *, zigzag::CellRef> shapeHoldsTargets_;
  /// While apply_shape resolves its shape: a handle's path targets
  /// (d.vortex.via) are read from its cells and recorded here instead of
  /// refused. The key is the rule's target expression, which every copy of the
  /// table's rule shares, so the lowering finds the path cell a flattened rule
  /// reads. Any other consumer finds the flag clear and refuses a path target
  /// by name.
  bool shapePathTargetsAllowed_{false};
  std::unordered_map<const ValueExpr *, zigzag::CellRef> shapeViaPaths_;
  /// Handle cell to expanded shape (decision D4: shapes are syntax, so the
  /// compiler resolves them and the VM never holds one). Seeded from
  /// CompilationOptions::initialShapes and grown only by registerShape, so it
  /// is bounded by the distinct shape values one query writes.
  CompiledHandleTable shapeHandles_;
  std::unordered_set<const ShapeLiteral *> shapesExpanding_;
  /// Shapes a predicate expanded; the predicate compiler keys caches by
  /// address, so these must outlive the compile and never move.
  std::deque<ShapeLiteral> expandedPredicateShapes_;
  std::vector<std::string> shapeCallsActive_;
  zigzag::CellRef compileShapePredicateImpl(const ShapeLiteral &shape,
                                            zigzag::CellRef candidate);
};

/// A module of every def of a query that can be one, and why the others cannot.
struct DefinitionsModule {
  /// The compilation of the module, or the first refusal when no def can be
  /// exported.
  CompilationResult compiled;
  std::vector<zigzag::vortex::abi::LeftOut> leftOut;
};
/// Compiles the defs of @p query as the module @p path; the query itself is no
/// part of it. A def that captures from its call sites, say, is left out and
/// the rest are exported.
[[nodiscard]] DefinitionsModule
compileDefinitions(VQLCompiler &compiler, const QueryExpression &query,
                   const std::string &path, const std::string &version,
                   CompilationOptions options = {});

} // namespace xanadu::vql

#endif // COMMON_XANADU_VQL_COMPILER_HPP
