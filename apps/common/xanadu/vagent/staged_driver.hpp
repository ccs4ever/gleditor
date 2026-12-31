#pragma once

// The host half of Pattern A (design/vagent-metacircular-missing-features.md
// §4.1): a driver holding one WorkerContext/ArenaManifold into which every
// pass module lowers, then dispatching StageRequest-named `module:def`
// invocations through symbolNamed → `+d.values` head → runFragment.
//
// This is the C++ orchestration seam the in-.vagent StagedCompiler contract
// (stdlib/compiler.vagent) names but cannot yet reach: sibling
// `std:compiler:*` imports are capability gates, not callable exports, so the
// host driver is what actually invokes a pass def today. Lowering every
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

/// One lexed token — the host driver's stand-in for the stage product a
/// `.vagent` `lex` def will eventually return as an arena manifold.
/// `runFragment` surfaces only scalar `CellValue`s, so the driver carries
/// the token stream as plain strings until stage products are cells.
struct LexToken {
  std::string kind;
  std::string text;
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
  /// them, compiles without the C++ compiler.
  [[nodiscard]] std::expected<std::vector<std::string>, std::string>
  addStored(const xanadu::Store &store);

  /// Compiles @p source, one module, with the stages written in VAgent alone:
  /// programCells(), then compileInlangModule(). An error names what was
  /// refused. The front end's modules must be loaded.
  [[nodiscard]] std::expected<LoweredImage, std::vector<std::string>>
  compileModule(std::string_view source);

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

  /// Pattern A's lex stage: compose the lexer's scalar helpers
  /// (`skip_whitespace_and_comments` → `next_token_kind`/`next_token_text`)
  /// into a token stream for @p source. This is the orchestration half the
  /// in-.vagent `StagedCompiler` contract cannot express yet — the loop
  /// lives host-side while the lexing primitives stay in `.vagent`. The
  /// lexer module must already be loaded via `addModule`. ASCII input is
  /// assumed: the position advance is the token text's byte length, which
  /// equals the `.vagent` `str_len` the helpers measure for single-byte
  /// source.
  [[nodiscard]] std::expected<std::vector<LexToken>, StageInvoke>
  lexAll(std::string_view source);

  /// The parse stage over @p tokens: serializes them the way the lexer
  /// stage does, then runs `parse_stream` in chunks of @p chunkLines
  /// stream lines, each cut at a Newline record so the
  /// recursion fits one fragment's cycle budget. Depth is carried across
  /// chunks host-side — the same host-orchestrated seam as `lexAll`.
  /// The parser module must already be loaded via `addModule`.
  [[nodiscard]] std::expected<std::string, StageInvoke>
  parseAll(std::span<const LexToken> tokens, std::size_t chunkLines = 24);

  /// The expand and resolve stages over a parse product: both are
  /// per-line streams, so @p product is cut every @p chunkLines lines and
  /// each chunk runs `expand_stream` / `resolve_stream` in its own
  /// fragment run, the outputs concatenated. The checker is not chunked
  /// here — its packed bracket depth is a result the stream def does not
  /// return, so a cut would lose it.
  [[nodiscard]] std::expected<std::string, StageInvoke>
  expandAll(std::string_view product, std::size_t chunkLines = 24);
  [[nodiscard]] std::expected<std::string, StageInvoke>
  resolveAll(std::string_view product, std::size_t chunkLines = 24);

  /// The checker stage over a resolve product, chunked like the others.
  /// `check_stream` carries its packed bracket depth as an argument and
  /// reports the unclosed residue only at end of input, so the host mirrors
  /// the depth update across `tok` bracket records to seed the next chunk
  /// and drops the end-of-input residue record from every chunk but the
  /// last.
  [[nodiscard]] std::expected<std::string, StageInvoke>
  checkAll(std::string_view product, std::size_t chunkLines = 24);

  /// The AST-cell product of the declaration skeleton: builds the R1 cell
  /// schema (`program` root; `import` and `decl.*` nodes with `+d.name`,
  /// children on `+d.grab`/`+d.step`) in the shared arena from a parse or
  /// resolve product's `decl` records, nesting each decl under the nearest
  /// preceding one of lesser brace depth. Expression bodies are not in the
  /// text product, so the skeleton stops at declarations; it is the first
  /// cell-shaped hand-off the later stages can walk instead of text.
  /// The `module` record names the root.
  [[nodiscard]] std::expected<zigzag::CellRef, std::string>
  astProduct(std::string_view product);

  /// The expression-cell product of the exprparse stage: serializes
  /// @p tokens as `kind\ttext\n` lines — Newline records kept with an
  /// empty text field, since blocks make newlines significant and the
  /// stage's nl flag mirrors Parser::significantNewlines_ — runs
  /// `parse_stage` in std:compiler:exprparse, which returns a
  /// (next position, root cell) pair whose tree is already laid out as
  /// marshalAstToR1 lays out an expression: kind tag on the node, text
  /// on +d.name even when empty, first child on +d.grab, siblings
  /// chained on +d.step. Refuses when the call refuses, an "error" node
  /// appears anywhere in the tree, or the reported position stops short
  /// of the stream's end. Runs exprparse inside an arena mark, snapshots the
  /// compact R1 tree out, releases the mark to reclaim the parser's string and
  /// frame temporaries, and re-materializes just the live R1 cells. The
  /// exprparse module must already be loaded via `addModule`. @p maxCycles sets
  /// the VM cycle budget (defaults to 2,000,000 so long real compiler def
  /// bodies parse cleanly).
  [[nodiscard]] std::expected<zigzag::CellRef, std::string>
  exprCells(std::span<const LexToken> tokens,
            std::uint64_t maxCycles = 2'000'000);

  /// Full-module R1 AST assembly through the in-language frontend stages:
  /// `std:compiler:lexer` (`lexAll`) -> `std:compiler:parser` (`parseAll` /
  /// `astProduct` for the module/import/declaration skeleton) +
  /// `std:compiler:exprparse` (`parse_def_stage`, `parse_var_stage`,
  /// `parse_fields_decl_stage`) so every `decl.fn`/`decl.answer` carries its
  /// full parameter list, return type, modifiers and parsed R1 expression body,
  /// every `decl.field` carries its type and initializer, and every
  /// `decl.event`/`decl.record` carries its field parameters. Parser
  /// temporaries are reclaimed per declaration so large modules leave only the
  /// live R1 cell tree in the shared arena. All three modules (`lexer`,
  /// `parser`, `exprparse`) must already be loaded via `addModule`.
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

private:
  /// invoke() inside an arena mark that is released afterwards — for the
  /// host loops, whose defs are pure and whose results are rendered values.
  [[nodiscard]] StageInvoke
  invokeScoped(std::string_view module, std::string_view def,
               std::vector<zigzag::vortex::CellValue> args,
               std::uint64_t maxCycles = 100'000);

  [[nodiscard]] std::expected<std::pair<std::int64_t, zigzag::CellRef>,
                              std::string>
  runExprParseStage(std::string_view def, std::span<const LexToken> tokens,
                    std::uint64_t maxCycles, bool requireFullConsume,
                    std::string_view contextLabel);

  [[nodiscard]] std::expected<std::string, StageInvoke>
  runLineStage(std::string_view module, std::string_view def,
               std::string_view product, std::size_t chunkLines);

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
