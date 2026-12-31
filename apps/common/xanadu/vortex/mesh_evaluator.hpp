#ifndef COMMON_XANADU_VORTEX_MESH_EVALUATOR_HPP
#define COMMON_XANADU_VORTEX_MESH_EVALUATOR_HPP

#include <expected>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "common/xanadu/vortex/runtime_limits.hpp"
#include "common/xanadu/vortex/worker_context.hpp"

namespace zigzag::vortex::mesh {

/// The source-language tag a mesh job carries (ImmutableJob::frontend). The
/// numbers are on the job wire and never change. The core evaluates only
/// `Vortex`, a sealed artifact; every other tag runs through a SourceFrontend
/// that the composition layer installs (SourceRoutes), so the core names no
/// front end. A tag is only ever added at the end.
enum class Frontend { Vortex, Vpl, Vquery, Vprolog, Vlace, Vicon, Vagent };

struct EvaluationBudget {
  /// VM cycles. A VLACE job is held to this many and to nothing else of the
  /// name. A sealed artifact and the other source routes may do no more arena
  /// work than this number either (SourceFrontend::arenaWork), which nearly
  /// every program reaches first, since one cycle is many units of work.
  std::size_t maxCycles;
  std::size_t maxCells;
  std::size_t maxSolutions;
  std::size_t maxOutputBytes;
};

/// Parsing has its own structural ceilings before recursive AST consumers run.
/// Hosts may choose a tighter policy without changing the language parser.
struct SyntaxLimits {
  std::size_t bytes{1024 * 1024};
  /// A source route's parser token bound.
  std::size_t tokens{512};
  std::size_t nesting{64};
  /// Cells, and instructions, one sealed artifact may hold
  /// (`vortex.mesh.max_artifact_nodes`). Decode memory is linear in it, so it
  /// is the artifact's own cap, not the parser's token bound.
  std::size_t artifactNodes{RuntimeLimits{}.meshMaxArtifactNodes};
};

/// The mesh syntax limits a host's settings ask for: the sealed-artifact cap
/// comes from `vortex.mesh.max_artifact_nodes`.
[[nodiscard]] SyntaxLimits syntaxLimitsFor(const RuntimeLimits &limits);

/// References are artifact-local ordinals, relocated on each worker. They
/// never carry the sender's CellRef or a native callback/program counter.
struct VortexReference {
  std::size_t cell;
};
struct VortexDimension {
  std::string name;
};
using VortexLiteral =
    std::variant<std::monostate, CellValue, VortexReference, VortexDimension>;
struct VortexLink {
  std::string dimension;
  std::size_t target;
  DimVector direction{DimVector::POS};
};
struct VortexProgramCell {
  VortexLiteral value;
  std::vector<VortexLink> links;
};
struct VortexInstruction {
  std::size_t cell;
  OpcodeKind opcode;
  std::vector<std::size_t> inputs;
  std::vector<std::size_t> outputs;
  std::optional<std::size_t> next;
};
struct VortexOutput {
  std::size_t cell;
  bool dereference{false};
};
struct VortexProgram {
  std::vector<VortexProgramCell> cells;
  std::vector<VortexInstruction> instructions;
  std::size_t entry;
  std::vector<VortexOutput> outputs;
};

/// Validate and seal a closed, pure VM instruction graph into canonical,
/// content-hashed bytes suitable for publishProgram/Frontend::Vortex. The
/// limits' artifact cap, bytes and nesting bound decoding before any graph or
/// recursive bencode allocation.
[[nodiscard]] std::expected<std::string, std::string>
sealVortexProgram(const VortexProgram &program, SyntaxLimits limits = {});

struct EvaluatedValue {
  /// Keeps alive whatever the context runs in, a module context included.
  std::shared_ptr<WorkerContext> context;
  CellRef root;
};

/// Writes the mesh:result/v2 graph in the worker's arena: d.mesh.items orders
/// the item records, each d.mesh.value link targets a fresh typed occurrence
/// wrapper, and finish() writes the d.mesh.count. Source routes add their
/// language's records through it so every route writes the same shape.
class ResultBuilder {
public:
  ResultBuilder(ArenaManifold &arena, CellRef root);

  [[nodiscard]] ArenaManifold &arena() const noexcept { return arena_; }
  [[nodiscard]] CellRef root() const noexcept { return root_; }
  /// d.mesh.arguments, which orders a compound value's argument records.
  [[nodiscard]] DimRef arguments() const noexcept { return arguments_; }

  void link(CellRef from, DimRef dim, CellRef to);
  /// Links `from` to a typed occurrence wrapper of `target`.
  void linkValue(CellRef from, CellRef target);
  /// Appends one counted item after `tail`, and moves `tail` to it.
  void append(CellRef &tail, CellRef cell);
  /// Appends an uncounted record, for a rank inside one item.
  void appendNested(CellRef &tail, CellRef cell);
  void finish();

private:
  void appendToRank(CellRef &tail, CellRef cell);

  ArenaManifold &arena_;
  CellRef root_;
  DimRef items_;
  DimRef value_;
  DimRef count_;
  DimRef relocation_;
  DimRef arguments_;
  // Minted with the other labels and linked by no record; kept so a result
  // spends the cell budget and numbering it always has.
  [[maybe_unused]] DimRef next_;
  std::size_t itemCount_{0};
};

/// One source language's route through the mesh evaluator. The composition
/// layer above the core implements it for each front end and installs it in
/// a SourceRoutes table, so the core includes no lexer, parser or compiler.
class SourceFrontend {
public:
  virtual ~SourceFrontend() = default;

  /// Refuses a source over the route's token or nesting bound before any
  /// recursive parser runs. The core has already checked bytes and zeroes.
  [[nodiscard]] virtual std::expected<void, std::string>
  checkSyntax(std::string_view source, SyntaxLimits limits) const = 0;

  /// The arena work the job may do: every cell read, link followed or cell
  /// made, by the VM or by the route's own code. A route whose cycles are
  /// bounded by the VM alone answers more than any honest job of that many
  /// cycles does, so that this only stops one that is stuck between two steps.
  [[nodiscard]] virtual std::size_t
  arenaWork(const EvaluationBudget &budget) const {
    return budget.maxCycles;
  }

  /// Runs the source in the worker's private arena and appends its values
  /// after `tail`. Throws a std::exception whose message is the refusal; the
  /// evaluator reports it and discards the context.
  virtual void evaluate(WorkerContext &context, ResultBuilder &result,
                        CellRef &tail, std::string_view source,
                        EvaluationBudget budget) const = 0;
};

/// Makes the context a source job runs in, over the job's snapshot and its
/// reader (either may be null); or why it cannot.
using JobContextFactory =
    std::function<std::expected<std::shared_ptr<WorkerContext>, std::string>(
        const Manifold *snapshot, const xanadu::SpanReader *reader)>;

/// The source routes a host admits, by tag. An empty table evaluates sealed
/// artifacts only; a job for a tag with no route is refused by name.
class SourceRoutes {
public:
  /// Source jobs run in the contexts @p factory makes, whose code may call
  /// the modules of the job's snapshot; without one, in a bare WorkerContext.
  /// A sealed artifact holds no calls into modules and always runs in a bare
  /// one.
  SourceRoutes *runIn(JobContextFactory factory);
  [[nodiscard]] const JobContextFactory &contexts() const noexcept {
    return contexts_;
  }
  /// Installs or replaces the route for `frontend`. `Frontend::Vortex` is the
  /// core's own artifact route and cannot be replaced.
  SourceRoutes *install(Frontend frontend,
                        std::shared_ptr<const SourceFrontend> route);
  [[nodiscard]] const SourceFrontend *find(Frontend frontend) const;

private:
  std::map<Frontend, std::shared_ptr<const SourceFrontend>> routes_;
  JobContextFactory contexts_;
};

/// Evaluate immutable source in a private arena. The snapshot and its reader
/// must outlive the returned context. This entry point never performs IO.
/// Results use mesh:result/v2: d.mesh.count is the Int64 item count and
/// d.mesh.items orders the records. Each d.mesh.value link targets a fresh
/// typed occurrence wrapper; readResultCells decodes the root. A source tag
/// runs through its route in `routes`.
[[nodiscard]] std::expected<EvaluatedValue, std::string>
evaluate(const SourceRoutes &routes, Frontend frontend, std::string_view source,
         EvaluationBudget budget, const Manifold *snapshot = nullptr,
         const xanadu::SpanReader *reader = nullptr, SyntaxLimits syntax = {});

/// evaluate() of a sealed artifact, which needs no source route.
[[nodiscard]] std::expected<EvaluatedValue, std::string>
evaluateArtifact(std::string_view bytes, EvaluationBudget budget,
                 const Manifold *snapshot         = nullptr,
                 const xanadu::SpanReader *reader = nullptr,
                 SyntaxLimits syntax              = {});

} // namespace zigzag::vortex::mesh
#endif
