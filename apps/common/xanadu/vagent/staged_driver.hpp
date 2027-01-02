#pragma once

// The host half of Pattern A (design/vagent-metacircular-missing-features.md
// §4.1): a driver holding one WorkerContext/ArenaManifold into which every
// pass module lowers, then dispatching StageRequest-named `module:def`
// invocations through symbolNamed → `+d.values` head → runFragment.
//
// A `std:compiler:*` module calls no def of another, so the host driver is what
// invokes the passes, one after the other. Lowering every
// module into the shared context files each `ownModule` on `home +d.stdlib`,
// which is exactly the rank `moduleNamed`/`symbolNamed` walk — the module
// registry the dispatch needs is a side effect of lowering, not a separate
// index.
//
// Scope of this slice: scalar (`+d.entry`) defs only. Agent `var`s with
// literal initializers bake their holder cells at lowering
// (`core.writeValue` in the Field arm), so pass helpers that read charset /
// counter state need no turn to see it. One documented residual bounds
// what `invoke` can reach:
//   * spine-bodied defs (`+d.step` roots — host verbs or member:call
//     statements) report SpineBody; they need the executor's runSpine, which
//     the public surface does not yet expose (§5.2).
//
// Each module gets its own MetaRuntime: `self`/`agent_cell` builtins and
// name-keyed runtime lookups bind the invoked def's own module's primary
// agent rather than the first loaded one.

#include <expected>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "common/xanadu/vagent/decls.hpp"
#include "common/xanadu/vagent/frontend.hpp"
#include "common/xanadu/vagent/meta.hpp"
#include "common/xanadu/vortex/module_abi.hpp"
#include "common/xanadu/vortex/worker_context.hpp"

namespace xanadu {
class Store;
}

namespace xanadu::vagent {

/// The outcome of one `module:def(args)` dispatch.
struct StageInvoke {
  enum class Refusal : std::uint8_t {
    None,
    ModuleNotFound, ///< no module cell on home+stdlib carries the path
    SymbolNotFound, ///< the module's +d.vars has no such def symbol
    SpineBody,      ///< +d.step root — runFragment can't run it (§5.2)
    NotAHead,       ///< symbol's +d.values names no +d.entry/+d.values head
    NoDescriptor,   ///< head lacks the result/produced records
    ArityMismatch,  ///< args.size() != the head's declared arity
    VmFault,        ///< the VM run itself did not succeed
    SoftFail,       ///< produced=false — a choice-structure soft failure
    Unavailable,    ///< the MetaRuntime bind set could not mint
  };
  Refusal refusal{Refusal::None};
  std::optional<zigzag::vortex::CellValue> result;
  /// The produced value's arena cell when the def's declared result type
  /// is ref-typed (Cell/List/Tuple/Map/structured) — `result` then
  /// carries this cell's position as an int64, the same channel
  /// `member:call`'s `refTypedResult` reads. Empty for scalar results
  /// and a bare-`none` position-0 store. An `Opt` `none` still surfaces
  /// its canonical `core.noneCell()` sentinel — the same check
  /// `#OPT_IS_SOME` makes — so a set `resultCell` means "a cell was
  /// produced", with noneCell marking the explicitly-empty case.
  std::optional<zigzag::CellRef> resultCell;
  std::string detail;
};

/// One lowered pass module registered on the shared arena.
struct StagedModule {
  std::string path;
  LoweredImage image;
};

/// One token of a source, as std:compiler:lexer reads it.
struct LexToken {
  std::string kind;
  std::string text;
  SourceLocation loc{}; ///< where the text starts; for a Newline, its line end
};

/// One entry read off a `Map` product's AVL rank. @p key is the node cell
/// itself — the std:map layout renders the node as the key — and @p value
/// is its `+d.values` target. Both stay cells so a ref-typed payload keeps
/// the int64-position convention `resultCell` uses one rank down.
struct MapEntry {
  zigzag::CellRef key{};
  std::optional<zigzag::CellRef> value;
};

class StagedDriver {
public:
  StagedDriver();
  ~StagedDriver();

  StagedDriver(const StagedDriver &)            = delete;
  StagedDriver &operator=(const StagedDriver &) = delete;
  StagedDriver(StagedDriver &&)                 = delete;
  StagedDriver &operator=(StagedDriver &&)      = delete;

  /// Compile + lower @p source into the shared arena. The module files on
  /// `home +d.stdlib`, so every image's MetaRuntime resolves it by path.
  /// Returns the module's declared path (`module …`) on success.
  [[nodiscard]] std::expected<std::string, std::vector<Diagnostic>>
  addModule(std::string_view source);

  /// Loads the modules of @p store, which storeModule() wrote, in place of
  /// compiling their sources, and publishes them: a compiler stage among them
  /// (inlang_stage.hpp) is the one that runs here from then on. Returns their
  /// paths. A driver whose modules all came this way, with every stage among
  /// them, compiles without the C++ compiler. Two threads may not read one
  /// store at the same time.
  [[nodiscard]] std::expected<std::vector<std::string>, std::string>
  addStored(const xanadu::Store &store);

  /// Compiles @p source, one module, with the stages written in VAgent alone:
  /// programCells(), then compileInlangModule(). An error names what was
  /// refused. The front end's modules must be loaded. @p imports says what
  /// other modules export, such as moduleImports() of this driver's VM does.
  [[nodiscard]] std::expected<LoweredImage, std::vector<std::string>>
  compileModule(std::string_view source,
                const ImportResolver *imports = nullptr);

  /// Builds the module of @p image, which this driver lowered or compiled, and
  /// writes it to @p store. Returns its id.
  [[nodiscard]] std::expected<zigzag::vortex::abi::ModuleId, std::string>
  storeModule(const LoweredImage &image, xanadu::Store &store);

  /// The lowered modules in load order.
  [[nodiscard]] const std::vector<StagedModule> &modules() const noexcept {
    return modules_;
  }

  /// The shared execution context — one arena/core/vm/stdlib manifold every
  /// module image lives in.
  [[nodiscard]] zigzag::vortex::WorkerContext &context() noexcept {
    return *ctx_;
  }

  /// Dispatch `module:def(args)`: resolve the symbol on the named module's
  /// +d.vars, follow its +d.values to the head, and runFragment it. Scalar
  /// (`+d.entry`) defs run; spine-bodied (`+d.step`) defs report SpineBody.
  /// @p maxCycles bounds the VM cycle budget (defaults to 100,000, matching
  /// MetaRuntime::runFragment).
  [[nodiscard]] StageInvoke
  invoke(std::string_view module, std::string_view def,
         std::vector<zigzag::vortex::CellValue> args = {},
         std::uint64_t maxCycles                     = 100'000);

  /// The tokens of @p source: `next_token` of std:compiler:lexer, which must be
  /// loaded, for one after another. They are what Lexer::tokenize() gives, but
  /// that a run of blank lines and comments is one Newline and that nothing
  /// stands for the end.
  [[nodiscard]] std::expected<std::vector<LexToken>, Diagnostic>
  lexAll(std::string_view source);

  /// The expression-cell product of the exprparse stage: makes
  /// @p tokens a chain of cells — Newline ones too, since blocks make
  /// newlines significant and the stage's nl flag mirrors
  /// Parser::significantNewlines_ — and runs
  /// `parse_stage` in std:compiler:exprparse, which returns a
  /// (next token, root cell) pair whose tree is already laid out as
  /// marshalAstToR1 lays out an expression: kind tag on the node, text
  /// on +d.name even when empty, first child on +d.grab, siblings
  /// chained on +d.step. Refuses when the call refuses, an "error" node
  /// appears anywhere in the tree, or the next token is not
  /// the end. Runs exprparse inside an arena mark, snapshots the
  /// compact R1 tree out, releases the mark to reclaim the parser's string and
  /// frame temporaries, and re-materializes just the live R1 cells. The
  /// exprparse module must already be loaded via `addModule`. @p maxCycles sets
  /// the VM cycle budget (defaults to 2,000,000 so long real compiler def
  /// bodies parse cleanly).
  [[nodiscard]] std::expected<zigzag::CellRef, std::string>
  exprCells(std::span<const LexToken> tokens,
            std::uint64_t maxCycles = 2'000'000);

  /// The R1 tree of @p source, a whole program, as parseProgramToR1 makes it:
  /// `lexAll`, then `parse_piece` of
  /// std:compiler:exprparse for one declaration after another, whose members it
  /// hangs under the declaration around them. A def, field, event or record
  /// comes with all it holds, and what holds members with its parameters and
  /// names. Of any other declaration only the kind and the name are kept.
  /// @p exprMaxCycles is the budget for one piece. The modules `lexer` and
  /// `exprparse` must be loaded.
  [[nodiscard]] std::expected<zigzag::CellRef, std::string>
  programCells(std::string_view source,
               std::uint64_t exprMaxCycles = 2'000'000);

  /// The element cells of a sequence product — a `List`/`Tuple` a `def`
  /// returned, surfaced through `StageInvoke::resultCell`. Two producers
  /// lay sequences out differently, the same split
  /// `VortexStdLib::rankElements` normalizes: `emitSequence`→`materialize`
  /// (literals, tuples) hangs a container head off `+d.grab`→e0 then
  /// e0 `-step→` e1…, so the head is *not* an element; stdlib chain lists
  /// (`createList`/`#RANGE_LIST`/`#MAP_KEYS`/`pushBack`) head the chain
  /// themselves — head IS e0 `-step→` e1… — with no container or grab.
  /// A VAgent `List` is neither: it is a Vlog cons term, `.`(e0, `.`(e1, …
  /// `[]`)), read argument by argument. The walk tells a cons term by its
  /// `.` functor and the other two by the presence of a `+d.grab` rank.
  /// Elements are returned as cells: a scalar element reads through
  /// `arena.asInt64`/`textOf`, a nested collection through its own head.
  /// Empty for no cell, a non-sequence head, or the canonical empty list
  /// (which carries neither shape).
  [[nodiscard]] std::vector<zigzag::CellRef>
  sequenceElements(std::optional<zigzag::CellRef> head) const;

  /// The entries of a `Map` product — the sorted AVL `std:map`/`Map{…}`
  /// literals build. `mapRoot +d.step` ranks every key node in order (the
  /// same walk `VortexStdLib::mapKeys`/`mapLen` take; rotations preserve
  /// the in-order chain) while `+d.grab` names only the tree root. Each
  /// node IS its key — `core.render` reads it — and `node +d.values`
  /// names the value cell. Sorted order, matching `mapKeys`. Empty for
  /// no cell, a non-map head, or the canonical empty map (no step rank).
  [[nodiscard]] std::vector<MapEntry>
  mapEntries(std::optional<zigzag::CellRef> mapRoot) const;

  /// Reads the text of every code literal under @p root, a tree as programCells
  /// makes it, and hangs its parameters and its expression under it, the ones
  /// in its text too. Their places are those in the text after the literal's
  /// own, "12:4+1:3". Answers how many there are. The modules `lexer` and
  /// `exprparse` must be loaded.
  [[nodiscard]] std::expected<std::size_t, std::string>
  readCode(zigzag::CellRef root);

private:
  /// The same for the one literal @p node. An error's place is in its text.
  [[nodiscard]] std::expected<void, std::string>
  codeCells(zigzag::CellRef node);

  /// Runs the entry @p def of std:compiler:exprparse on @p tokens, after which
  /// comes @p end, and answers how many of them it took and its tree.
  [[nodiscard]] std::expected<std::pair<std::size_t, zigzag::CellRef>,
                              Diagnostic>
  runExprParseStage(std::string_view def, std::span<const LexToken> tokens,
                    SourceLocation end, std::uint64_t maxCycles,
                    std::vector<zigzag::vortex::CellValue> more = {});

  /// The load-order index of the module declaring @p path, or
  /// modules_.size() when no loaded module matches.
  [[nodiscard]] std::size_t moduleIndex(std::string_view path) const;

  /// Lazily mint the shared bind set: home as programRoot, the first
  /// loaded module's primary agent as the mint's agentCell stand-in.
  /// agentCell/ownModule are per-module — metaFor clones and overrides
  /// them — so every module's MetaRuntime resolves `self`/`agent_cell`
  /// and name-keyed runtime lookups against its own image. Refused while
  /// the arena holds outstanding marks.
  [[nodiscard]] const MetaBindSet *baseBinds();

  /// The lazily-created MetaRuntime for modules_[index] — nullopt until
  /// first use, and permanently so once the bind mint has refused.
  [[nodiscard]] std::optional<MetaRuntime> &metaFor(std::size_t index);

  std::unique_ptr<zigzag::vortex::WorkerContext> ctx_;
  std::vector<StagedModule> modules_;
  /// Parallel to modules_: metas_[i] is module i's MetaRuntime, created
  /// on first invoke of that module's defs.
  std::vector<std::optional<MetaRuntime>> metas_;
  /// What compileModule() registers code with.
  std::optional<MetaRuntime> compiler_;
  std::optional<MetaBindSet> baseBinds_;
  bool bindsFailed_{false};
};

} // namespace xanadu::vagent
