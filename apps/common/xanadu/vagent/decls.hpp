// M0 declaration lowering (design/vagent-actor-executor.md §8): the
// walk that turns a checked Program's Decl tree into the program
// image. The agent/event/goal/predicate symbols hang on the image's
// declaration table (+d.decl); each plan/on/def/method becomes a clause
// or symbol cell whose heads are compileFragment-shaped with declared
// body-head names (§3.5's resume identity). Lowering links nothing to
// home: module.hpp builds the module and registers an image of its agent
// on a home directory (home +d.dirs → dir +d.agents → agent — never
// directly on home, whose promotion frontier would otherwise accrete
// dead cursor twins, review r1, §5.2's sibling).
//
// Every one of the 19 DeclKinds carries an explicit disposition:
// lower (cells emitted), stub (structure reserved, semantics a later
// milestone), or refuse (a Diagnostic — silently dropping a declared
// composition directive would lie about what the image holds).
#ifndef COMMON_XANADU_VAGENT_DECLS_HPP
#define COMMON_XANADU_VAGENT_DECLS_HPP

#include <expected>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "common/xanadu/vagent/ast.hpp"
#include "common/xanadu/vagent/checker.hpp"
#include "common/xanadu/vagent/compiler.hpp"
#include "common/xanadu/vagent/expand.hpp"
#include "common/xanadu/vagent/fragment.hpp"
#include "common/xanadu/vortex/module_link.hpp"
#include "common/xanadu/vortex/signed_call.hpp"
#include "common/xanadu/vortex/vortex_core.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"

namespace xanadu::vagent {

// The unqualified spellings records.hpp and the sibling vagent
// headers share — declared here so this header also satisfies the
// include-order contract records.hpp relies on.
using zigzag::CellRef;
using zigzag::DimRef;
using zigzag::DimVector;
using zigzag::Negward;
using zigzag::Posward;
using zigzag::vortex::CellValue;
using zigzag::vortex::OpcodeKind;
using zigzag::vortex::VortexCore;
using zigzag::vortex::VortexVM;

enum class DeclDisposition : std::uint8_t { Lower, Stub, Refuse };

// The M0 disposition table — one ruling per DeclKind:
//
//   Agent/Event/Goal/Predicate/Plan/Method/Answer/Handler → Lower
//   Field/Record/Belief/Question                          → Lower
//   Skill/Capacity/Behavior                               → Lower
//   Uses/Install/BehaviorUse                              → Lower
//   Lifecycle                                             → Stub
//
// Lifecycle lowers inside its owning skill's member loop — the
// disposition only ever meets it as a stub. Stubs mint the symbol so
// the module vocabulary is complete — the deferred semantics are
// M2+'s.
[[nodiscard]] DeclDisposition declDisposition(DeclKind kind) noexcept;

/// The module path of a source unit with no `module` header.
inline constexpr std::string_view kUnnamedModulePath = "vagent:main";

// The roots genesis (c) binds on, plus the emission inventory tests
// inspect. `agentCell` stays unset (zero) when the program declares no agent.
// Lowering writes no cell on home: the declaration table and the agent
// are module cells, and the runner registers an image of them
// (module.hpp).
struct LoweredImage {
  CellRef programRoot{};
  /// The module path: the source unit's `module` header, or
  /// kUnnamedModulePath.
  std::string path;
  /// The declaration table: the payload root of the module's
  /// `vagent.declarations` block, whose `+d.decl` rank holds every
  /// declaration symbol and whose `+d.holder` names the agent.
  CellRef declarations{};
  /// The module cell a member's binds.ownModule reads: the declaration
  /// table, which the runner registers as the module's image.
  CellRef ownModule{};
  // `agentCell` is the *primary* agent — the first `agent` decl, which
  // genesis binds as the actor's self and every external consumer
  // (executor, ImageSpawner, the test suite) reads. `agents` is the
  // full declared-agent set in declaration order, chained on
  // `+d.agents` from the primary. A single-agent program has
  // agents == {agentCell}.
  CellRef agentCell{};
  std::vector<CellRef> agents;
  /// The Initializer's status op (module.hpp).
  CellRef initializer{};
  /// The finalizeProgramImage-shaped record of `ops`, filed on the
  /// declaration table as `imageRecord`.
  CellRef imageRecord{};
  /// The paths the source unit imports.
  std::vector<std::string> imports;
  /// The LinkedCalls its bodies make to module imports (OAF-23), which
  /// agentModule binds to its dependencies.
  std::vector<ImportLinkSite> linkSites;
  /// Every instruction the module's code holds, for its op enumeration.
  std::vector<CellRef> ops;
  /// The agent's `def` heads by name: the module's Fragment exports.
  std::vector<std::pair<std::string, CellRef>> methods;
  /// The signature each `def` publishes, by name.
  std::map<std::string, zigzag::vortex::abi::Signature, std::less<>> signatures;
  std::vector<CellRef> symbols;
  /// The declarations another program can import, by name, as cells
  /// (interface.hpp).
  std::map<std::string, CellRef, std::less<>> shared;
  std::vector<CellRef> clauses;
  std::vector<CellRef> heads;
  // Qualified names of decls that took the Stub disposition — the
  // disposition table's audit trail.
  std::vector<std::string> stubbed;
  /// Something the source says that the image does not do.
  struct Gap {
    /// The kind of declaration it is in.
    DeclKind in;
    Diagnostic why;
    /// Whether a `def` depends on it, which another program can import without
    /// running the agent.
    bool inDef{in == DeclKind::Method};
  };
  /// The defs that call a method of a capacity, and why another program cannot
  /// import one: only a running agent has the skill installed.
  std::vector<zigzag::vortex::abi::LeftOut> needAgent;
  /// Why each body, step or starting value above was replaced by one that does
  /// nothing. A host refuses to run an image for these, since nothing shows
  /// them at run time.
  std::vector<Gap> unlowered;
};

// Walk `program.declarations` into `core`'s arena and assemble the
// image roots. Bodies lower through compileFragmentBody — a body the
// scalar emitter refuses (agent statement kinds; M2 owns real
// segmentation) still gets its named head, with a single-segment
// placeholder graph so run/graft machinery sees a uniform shape.
// `expansion` and `fragmentInfo` are the frontend's side tables: a
// code"…" literal inside any lowered body resolves its fragment-table
// record through them — without them the literal's head cannot emit
// and the body falls back to the placeholder graph. Fragment records
// own their cloned bodies, so lowering *moves* them out of `expansion`
// — pass it only when the tables have no later reader.
// The checker's resolver for module imports over @p vm's core (OAF-23): an
// export is a Routine or Generator of the module current at its path, of a
// fixed arity. @p vm must outlive the resolver.
[[nodiscard]] ImportResolver moduleImports(const zigzag::vortex::VortexVM &vm);

/// The callee of an imported name. A call takes one answer, typed: under the
/// signature the import wrote, or else the one the export publishes.
[[nodiscard]] zigzag::vortex::abi::Result<zigzag::vortex::abi::BoundImport>
importTarget(zigzag::vortex::VortexCore &core, zigzag::vortex::VortexVM &vm,
             const std::string &path, zigzag::vortex::abi::ImportedName symbol,
             const std::string &caller);

/// The signature a `def` publishes. Without a declared @p result it may give
/// any number of answers.
[[nodiscard]] zigzag::vortex::abi::Signature
publishedSignature(std::span<const Type> parameters,
                   const std::optional<Type> &result);

/// Gives @p image, whose declarations and ops are in place, its Initializer and
/// the record of its ops, filed on the declaration table.
void finishImage(zigzag::vortex::VortexCore &core, zigzag::vortex::VortexVM &vm,
                 LoweredImage &image);

[[nodiscard]] std::expected<LoweredImage, std::vector<Diagnostic>>
lowerProgram(const Program &program, zigzag::vortex::VortexCore &core,
             zigzag::vortex::VortexVM &vm, ScalarCompilerLimits limits = {},
             Expansion *expansion                = nullptr,
             const FragmentInfoMap *fragmentInfo = nullptr);

} // namespace xanadu::vagent

#endif // COMMON_XANADU_VAGENT_DECLS_HPP
