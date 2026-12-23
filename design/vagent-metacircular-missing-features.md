# VAgent Metacircular Extensions: Ingestion, Manifolds & Swarms

> **Superseded in part (4.1).** `Bool`, `true`, `false`, `Opt<T>`, `Some(v)`, `opt?`, `opt!`, `?.`
> and `??` have since been removed from VAgent: success and failure are the only truth, and a place
> initialised to `none` may be empty. Read the Option and Boolean-tier material below as history;
> see [the goal-directed truth plan](vagent-goal-directed-truth.md).

|           |                                                                                     |
| --------- | ----------------------------------------------------------------------------------- |
| status    | revised post-review Round 1 (all R1 findings addressed)                             |
| companion | `design/vagent-self-hosting-migration.md`, `design/vagent-agent-language.md`,       |
|           | `design/vagent-metacircular-compiler-implementation.md`,                            |
|           | `design/vortex-hyperstructural-runtime.md`, `design/store-slice-convergence.md`     |
| baseline  | commit with Stage 0–7 metacircular compiler, VIcon scanner, and 13 stdlib modules   |
| scope     | engine and language primitives required for 100% self-hosted standalone compilation |

______________________________________________________________________

## 1. Executive Summary & Architectural Mandate

The VAgent self-hosting migration has established sovereign `.vagent` implementations for all
thirteen foundational stdlib modules across lexical analysis, recursive descent parsing into R1 AST
manifolds, macro expansion, symbol resolution, static type checking, Vortex opcode emission,
fragment assembly, declaration lowering, relational mind belief management, BDI intention
arbitration, the staged compiler pipeline, and swarm coordination
(`apps/common/xanadu/vagent/stdlib/*.vagent`, ~2,250 lines, plus `prelude/meta.vagent`; count and
inventory verified against the tree — `compiler.vagent` and `coordinator.vagent` are the only
live/tested units per `design/vagent-stdlib-refactoring-plan.md`).

However, executing an end-to-end compilation lifecycle from the CLI
(`vagent run compiler.vagent --input target.vagent`) entirely within VAgent requires closing seven
distinct capability gaps between the high-level language and the underlying engine:

1. **Epistemic Ingestion & Host Environment Substrate (`std:io`, `std:env`, §2)**: Reading external
   source text from the host filesystem or standard input into ephemeral in-memory strings and
   inspecting invocation arguments (`argv`), governed by the strict Nelsonian invariant that **no
   arbitrary filesystem write primitive is exposed**; the single and exclusive path to permanent
   persistence is **Arena Promotion** into an OSMIC store microversion.
1. **First-Class ZigZag & Manifold Structural Primitives (`std:zigzag`, §3)**: Auditing the existing
   primitives in `VortexStdLib` (`step`, `insert`, `unlink`, `link`, `delete`, `clone_to_chain`,
   `duplicate`) and exposing the missing primitives (`make_cell`, `text_of`, `set_text`,
   `set_value`, `resolve_dim`, and `promote`) so VAgent programs can construct, inspect, mutate, and
   seal unattached cell manifolds natively without sentinels.
1. **Metacircular Pipeline & Swarm Coordination (§4)**: Unifying the eleven isolated stdlib
   components through both an in-turn synchronous pass pipeline (`behavior StagedCompiler`) and a
   distributed multi-agent BDI swarm (`agent CompilerCoordinator`) communicating at
   whole-compilation-unit granularity via immutable `MicroversionId` strings, strictly preserving
   Spool-Mesh memory isolation.
1. **Dynamic Image Spawning & Metacircular Execution (`spawn image`, §5)**: Taking an in-manifold
   program image root emitted by `emitter.vagent`, validating it via `MetaRuntime::validate`,
   promoting it into an immutable microversion, anchoring the rebuilt `Manifold` in a runtime image
   cache, and launching a live actor on `MeshActorRuntime` with an authorized `ActorGrant`.
1. **Algebraic Pattern Matching & Destructuring Surface Syntax (`match ... with`, §6, P30)**:
   Providing ergonomic, declarative tree-rewriting syntax compiling down to deterministic decision
   trees (`#Eq`, `#Branch`, `#Find` rank-walk field projection), completely avoiding
   `#Choice`/`#Fail` choice stack leaks and trail destruction.
1. **Chained Plan Guards & Multi-Arm BDI Deliberation (§7, P36)**: Eliminating verbose goal
   signature duplication by bundling multiple guarded arms under a single plan declaration, lowering
   to contiguous clause cells along the goal's `d.clause` rank with untried-arm reconsideration on
   `#Fail`.
1. **First-Class Tree-Backed `Map<K, V>` on `d.left` & `d.right` (§8, P37)**: Eradicating $O(N)$
   linear cascades throughout compiler tables by introducing a balanced binary search tree manifold
   topology over orthogonal dimensions `d.left` and `d.right` with an invariant in-order rank on
   `+d.step`, achieving $O(\log N)$ search, update, and iteration natively in ZigZag.

Language surface syntax throughout this document adheres to the **VAgent Language Harmonization
Specification** (`design/vagent-language-harmonization.md`, Proposals P31–P35): 1-based indexing
everywhere ($[1, N]$), canonical `Opt<T>` with `opt?` goal-directed failure, lexical disambiguation
of `?` without modal states, banishment of Prolog `;` as disjunction, and strict delimiter
orthogonality (`(...)` tuples, `[...]` lists with `...` spread, `{...}` records, and `where`
declaration guards).

Per `GEMINI.md`:

> *"New C++ code must justify why it isn't being written in Vortex. New Vortex standard library code
> in Vortex must leverage existing Vortex standard library functions unless absolutely necessary."*

This document specifies the exact semantics, grammar, operational lowering, and C++ substrate
changes required to implement these capabilities while strictly upholding Nelsonian hypermedia
purity, append-only Merkle ledger integrity, and capability-bounded actor execution.

______________________________________________________________________

## 2. Epistemic Ingestion & Host Environment Substrate

### 2.1 The Architectural Prohibition of Arbitrary File Writes

In traditional operating system environments, programs manipulate files as mutable, unstructured,
unversioned byte sequences through posix `open`, `write`, `rename`, and `unlink`. In the Nelsonian
Xanadu and ZigZag hyperstructural architecture implemented by `gleditor` and `xuzz`, **the external
filesystem is an obsolete persistence model**:

- **Primedia append-only permanence**: Content bytes exist exclusively on the author's append-only
  permascroll (`apps/common/xanadu/user_permascroll.hpp:98–175`). Primedia once written is immutable
  and globally addressable by span. Existing host-side file reading is implemented in
  `apps/vagent/main.cpp:56–76` (`readSource`), reading files or standard input into memory.
- **Structural operations in Merkle ops spools**: Structural mutations (cells, links, values,
  splices) exist exclusively as 64-byte `CompactOpNode` records (`compact_op.hpp:35–115`) sealed
  into Merkle-piece-aligned segments in `SegmentedOpsSpool` (`segmented_ops_spool.hpp:216–295`).
- **Cryptographic provenance & delegation**: Every microversion commit is sealed with Ed25519
  signatures and X.509 delegation certificates in `AUTHORSHIP.tsv` (`provenance.hpp:30–95`).
- **Distributed Spool-Mesh consensus**: `MeshActorRuntime` (`mesh_actor.hpp:210–310`) distributes
  computation across untrusted peer nodes via cryptographically enforced `ActorGrant` capabilities
  (`maxInstructions`, `maxCells`, `maxOutputBytes`, `immutable`).

```mermaid
flowchart TD
    subgraph Ingestion [Epistemic Ingestion: Read-Only]
        FS[Host Filesystem / Stdin / CLI] -->|std:io:read_file| EphemStr[Ephemeral Memory String]
        EphemStr -->|Tokenize / Parse| EphemCells[ArenaManifold: Ephemeral Cells & Links]
    end

    subgraph Forbidden [Strictly Refused: Uncontrolled Mutation]
        EphemCells -.->|FORBIDDEN: write_file| RawFS[Raw Host Disk: No Provenance, No Merkle Root]
    end

    subgraph PermPersistence [The Single Path to Permanent Persistence]
        EphemCells -->|std:zigzag:promote| PromoteWalk["promote(store, parent, arena, root)"]
        PromoteWalk --> Spool["SegmentedOpsSpool: 64-byte CompactOpNodes"]
        PromoteWalk --> Scroll["UserPermascroll: Append-Only Primedia"]
        Spool --> Seal["MicroversionId Seal + Ed25519 Provenance"]
        Scroll --> Seal
    end
```

Exposing an arbitrary file-writing primitive (`std:io:write_file(path, bytes)`) in VAgent would
severely violate these foundational invariants:

1. It would permit actors to forge side effects outside the Merkle audit log, destroying replay
   reproducibility.
1. It would create unsandboxed disk escape vectors for distributed swarm actors executing under
   `MeshActorRuntime`.
1. It would bypass the edit decision list (EDL) transclusion model and transcopyright accounting.

**Architectural Invariant**: VAgent provides read-only ingestion primitives to import external text
into ephemeral runtime strings. **The single and exclusive mechanism for permanent persistence in
VAgent is Arena Promotion (`std:zigzag:promote`)**, which commits reachable in-manifold cell graphs
into an OSMIC store microversion.

### 2.2 Epistemic Ingestion Specification (`std:io` & `std:env`)

**Landed status — substrate yes, source surface no.** The runtime half of P26 landed:
`VortexStdLib::buildIoModule`/`buildEnvModule` export `read_file`, `read_stdin`, `print`, `eprint`,
`args` and `get_var` host ops (`vortex_stdlib.cpp:8062-8164`), with `setArgs` forwarding CLI
arguments. The VAgent *source-callable* surface did not: `import std:io`/`std:env` is refused by the
checker allowlist (`checker.cpp:3686-3696` admits only `std:agent`/`std:goal`/`std:meta`/
`std:zigzag`/`std:hypertime`/`std:compiler:*`), there are no `std:io`/`std:env` signature rows in
`Checker::function`, and no `std:io`/`std:env` rows exist in the compiler's `moduleCall` table
(`compiler.cpp:329-394`). The signatures below are therefore the *proposed* source contract, not
callable code — and they need one open decision: `IoError` is not an admitted scalar
(`checker.cpp:807-810`), while the runtime signals failure by empty result/`none`, so either admit
an error type or reuse the `ZigzagError`-style scalar pattern. Until the residual lands, VAgent
source cannot call these functions; only the host CLI/runtime can.

The runtime exposes read-only host ingestion and interactive standard diagnostic output streams
(proposed source signatures — see the status note above):

```vagent
module std:io

// Reads the entire contents of a UTF-8 host file into an ephemeral string.
// Returns Ok(content) on success, or Err(IoError) on filesystem/permission failure.
def read_file(path: Str) : Result<Str, IoError>

// Reads from the process standard input until EOF.
def read_stdin() : Result<Str, IoError>

// Writes text to standard output (interactive REPL / diagnostic streaming).
// This does NOT mutate the host filesystem.
def print(text: Str) : ()

// Writes text to standard error.
def eprint(text: Str) : ()
```

```vagent
module std:env

// Returns the process invocation argument vector forwarded from the host CLI.
def args() : [Str]

// Returns the value of an environment variable, or none if unset.
def get_var(key: Str) : Opt<Str>
```

#### Operational Lowering & Resource Accounting

Calls to `std:io:read_file` execute via a host capability gate in `VortexVM`:

- Fuel consumption: `core_.arena().consumeWork()` is called per file ingestion operation,
  decrementing evaluation fuel.
- Memory allocation bounding: Ingested string bytes are interned in the arena's scratch buffer. If
  the buffer exceeds the configured scratch allocation ceiling (`ArenaManifold::setExecutionLimits`,
  `arena_manifold.hpp:475–482`), the read is refused with `ActorError::ResourceLimit`.
- Sandboxing: In networked/mesh deployments, `std:io:read_file` is restricted to paths within the
  node's designated worktree root; path traversal attempts are trapped at the host boundary.
- CLI Argument Forwarding: In `apps/vagent/main.cpp`, unconsumed positional command-line arguments
  are passed into `VortexStdLib::setArgs(std::vector<std::string>)` before executing `runFile`,
  making them queryable via `std:env:args()`.

______________________________________________________________________

## 3. First-Class ZigZag & Manifold Structural Primitives

### 3.1 Codebase Audit of Existing Vortex Stdlib Primitives

A rigorous audit of `apps/common/xanadu/vortex/vortex_stdlib.cpp` (`buildZigzagModule`, ~line 6564)
confirms that `VortexStdLib` **already implements and exports** the following ZigZag primitives
under the `std:zigzag` module:

| Exported Symbol  | Opcode Handler    | C++ Implementation Signature                                     | Purpose                                     |
| :--------------- | :---------------- | :--------------------------------------------------------------- | :------------------------------------------ |
| `step`           | `#ZZ_STEP`        | `zzStep(cursor, dim, dir) -> Opt<CellRef>` (`:7039`)             | Reads neighbor cell along dimension/dir     |
| `insert`         | `#ZZ_INSERT`      | `zzInsert(cursor, dim, dir, text) -> Opt<CellRef>` (`:7048`)     | Mints new cell and links it to cursor       |
| `unlink`         | `#ZZ_UNLINK`      | `zzUnlink(cursor, dim, dir) -> Opt<CellRef>` (`:7057`)           | Breaks link along dimension/dir             |
| `link`           | `#ZZ_LINK`        | `zzLink(cellA, cellB, dim, dir) -> Opt<CellRef>` (`:7065`)       | Establishes link between two existing cells |
| `delete`         | `#ZZ_DELETE`      | `zzDelete(cell) -> Opt<CellRef>` (`:7074`)                       | Severs all links connected to a cell        |
| `clone_to_chain` | `#ZZ_CLONE_CHAIN` | `zzCloneToChain(symbolOp, targetCell) -> Opt<CellRef>` (`:7090`) | Mints clone view cell on `d.clone` rank     |
| `duplicate`      | `#ZZ_DUPLICATE`   | `zzDuplicate(cell) -> Opt<CellRef>` (`:7110`)                    | Copies cell text and scalar value bits      |

#### Audit Finding: `zzCloneToChain` 2-Degree Invariant — RESOLVED

The pre-P27 implementation linked `symbolOp` directly along `+d.clone` to `clone`, so a second clone
minted for the same symbol evicted the first link and severed it from the master. The landed
`zzCloneToChain` (`vortex_stdlib.cpp:7090-7106`) applies the P27 correction described below: it
appends posward to the tail of the master's clone rank via
`zigzag::rankTail(arena, symbolOp, dims().clone)` before linking the new clone.

### 3.2 Missing Primitives Required for Metacircular Manifolds

While `link` and `insert` are present, `zzInsert` requires an existing `cursor` cell to attach to.
An in-language compiler constructing a fresh AST or program manifold from scratch cannot mint an
unattached root cell or mutate cell scalar values directly.

**Status — landed with API deltas.** All six primitives below have since landed in `std:zigzag` —
`zzMakeCell`/`zzTextOf`/`zzSetText`/`zzSetValue`/`zzResolveDim`/`zzPromote` at
`vortex_stdlib.cpp:7949-8038` with `moduleCall` rows at `compiler.cpp:343-361` — plus three the spec
did not anticipate: `follow`, `set_link` and `int_of`. The landed checker-visible signatures differ
from the `Result`-typed spec throughout; the deltas are tabulated below, and the spec signatures
that follow are retained as the design record:

| Primitive     | Spec signature (this section) | Landed signature (`checker.cpp:1182-1203`)                                                        |
| :------------ | :---------------------------- | :------------------------------------------------------------------------------------------------ |
| `make_cell`   | `Result<Cell, ZigzagError>`   | `{Str} → Cell` (bare, impure)                                                                     |
| `text_of`     | `Result<Str, ZigzagError>`    | `{Cell} → Str`                                                                                    |
| `set_text`    | `Result<Cell, ZigzagError>`   | `{Cell, Str} → ()`                                                                                |
| `set_value`   | `Result<Cell, ZigzagError>`   | `{Cell, CellValue} → ()`                                                                          |
| `resolve_dim` | `Result<DimRef, ZigzagError>` | `{Str} → Cell`                                                                                    |
| `promote`     | `Result<Str, ZigzagError>`    | `{Cell, Opt<Int>} → Result<MicroVersion, ZigzagError>`                                            |
| — (unlisted)  | —                             | `follow {Cell, Str} → Opt<Cell>`; `set_link {Cell, Str, Cell} → Bool`; `int_of {Cell} → Opt<Int>` |

Failure signaling also diverged: where the spec returned `Err(ZigzagError:…)`, most landed rows
return bare values or `()` and refuse at the host boundary, and only `promote` keeps a typed
`Result`. Note the qualifier-only binding contract (`checker.cpp:1171-1203`): these names resolve
only through the `std:zigzag` qualifier or alias — never unqualified.

The following six primitives were added to `std:zigzag`:

```mermaid
classDiagram
    class StdZigzagModule {
        <<Existing in vortex_stdlib.cpp>>
        +step(cursor, dim, dir) Opt~Cell~
        +insert(cursor, dim, dir, text) Opt~Cell~
        +unlink(cursor, dim, dir) Opt~Cell~
        +link(cellA, cellB, dim, dir) Opt~Cell~
        +delete(cell) Opt~Cell~
        +clone_to_chain(sym, target) Opt~Cell~
        +duplicate(cell) Opt~Cell~
        <<P27 Extensions — landed; spec signatures above>>
        +make_cell(text) Result~Cell, ZigzagError~
        +text_of(cell) Result~Str, ZigzagError~
        +set_text(cell, text) Result~Cell, ZigzagError~
        +set_value(cell, value) Result~Cell, ZigzagError~
        +resolve_dim(name) Result~DimRef, ZigzagError~
        +promote(root, budget) Result~Str, ZigzagError~
    }
```

1. **`make_cell(text: Str) : Result<Cell, ZigzagError>`**: Mints an isolated, unlinked cell in the
   current arena (`VortexCore::arena().makeCell(text)`). Provides the entry point for creating new
   disconnected subgraphs (such as AST root nodes or program image envelopes).
1. **`text_of(cell: Cell) : Result<Str, ZigzagError>`**: Extracts the primedia string contents of a
   cell (`VortexCore::arena().textOf(cell)`). Returns `Err(ZigzagError:InvalidCell)` if the cell is
   not in the arena.
1. **`set_text(cell: Cell, text: Str) : Result<Cell, ZigzagError>`**: Updates the primedia text
   content of an existing cell by allocating an interned scratch span (`ArenaManifold::setContent`,
   `arena_manifold.hpp:666–667`).
1. **`set_value(cell: Cell, value: CellValue) : Result<Cell, ZigzagError>`**: Updates the scalar
   bits on an existing cell for scalar kinds (`Int64`, `Double`, `Bool`, `Timestamp`, `OpHandle`,
   `None`) via `ArenaManifold::setValueBits` (`arena_manifold.hpp:670–671`). `CellValue` represents
   scalar primitive variants; aggregate structures must be constructed via ZigZag cells and
   dimensions. Does not alter text content.
1. **`resolve_dim(name: Str) : Result<DimRef, ZigzagError>`**: Resolves the integer `DimRef`
   corresponding to a named dimension string via `VortexCore::findOrMintDimension`
   (`vortex_core.hpp:251`) and `ArenaManifold::ensureDimension` (`arena_manifold.hpp:352`).
1. **`promote(root: Cell, budget: Opt<Int>) : Result<Str, ZigzagError>`**: Executes
   `zigzag::promote(store, parentVersion, arena, root, budget, extraRoots)`
   (`arena_manifold.hpp:930–934`). Requires a mutable `xanadu::Store *boundStore_` attached to
   `VortexStdLib`. `parentVersion` is derived from `boundStore_->primaryCurrentVersion()`.
   `extraRoots` explicitly includes the dimension rank `d.dims` (`lineage.cpp:322`) and relocation
   target cells marked with `+d.mesh.relocation -> "cell"`. Following promotion, P16 slot
   restatement is executed to rewrite opcode target handles. Returns the hex-encoded
   `MicroversionId` string on success, or `Err(ZigzagError:PromotionRefused)` on budget exhaustion
   or dangling links.

### 3.3 Strict Preservation of the 2-Degree Topological Invariant

In ZigZag, every dimension forms a 2-regular bidirected graph: for any dimension $d$, a cell has at
most one positive neighbor and at most one negative neighbor:

$$
\text{pos}(A, d) = B \iff \text{neg}(B, d) = A
$$

Establishing a link between cell $A$ and cell $B$ on $+d$ automatically breaks any prior link on
$A$'s $+d$ pole and $B$'s $-d$ pole. Any many-to-one relationship (such as multiple AST nodes
referencing the same identifier symbol, or multiple agents sharing a belief type) **must not use
fan-in links on a single dimension**.

Instead, the language runtime enforces:

- **Linear chaining**: Chaining siblings along $+d.\text{step}$.
- **Clone ranks**: Minting clone view cells along $+d.\text{clone}$ via `clone_to_chain`, where each
  reference cell has its own unique Crum identity while sharing the master's semantic target.

______________________________________________________________________

## 4. Metacircular Pipeline & Swarm Coordination Architecture

The eleven stdlib modules implemented in `apps/common/xanadu/vagent/stdlib/*.vagent` represent the
discrete phases of compilation (the tree now also carries `compiler.vagent` and `coordinator.vagent`
— see §4.1/§4.2 status notes). Pass-level landing status — including the
`ResolveIdentsPass`/`DeclCatalogPass` work that postdates this document's pipeline description — is
tracked in `design/vagent-harmonization-and-missing-features-implementation-plan.md`:

```
lexer.vagent     --> Streaming VIcon character-class scanner
parser.vagent    --> 8-level precedence climbing recursive descent parser
ast.vagent       --> R1 AST node taxonomy and classification predicates
expand.vagent    --> Path desugaring and quasi-quote splice peeling
resolve.vagent   --> Lexical scoping stack and symbol resolution
checker.vagent   --> Type lattice inference and purity/descriptor contracts
emitter.vagent   --> 68 Vortex opcodes mapped (kinds 0-56 only; Scan* 57-67 residual, see below),
                     slot allocation, Cut insertion
fragment.vagent  --> Fragment descriptor assembly and link validation
decls.vagent     --> 19-kind declaration matrix, synapse weighting
mind.vagent      --> Relational 5-tuple belief base and percept inbox
arbitration.vagent-> Utility scoring, intention state machine, deadline queue
```

**Opcode-table residual**: `OpcodeKind` now runs 0–67 — 68 enumerators (`vortex_vm.hpp:28-146`,
`kLastOpcodeKind = ScanSubject`) — of which kinds 57–67 are the eleven `Scan*` opcodes the VIcon
scanner lowering emits. `stdlib/emitter.vagent:14-76` still maps only kinds 0–56 under its "57
Vortex Opcodes" header and ends `else 0`, so any unmapped opcode name — including every `Scan*` kind
— silently classifies as `#ADD`. Since `lexer.vagent` is a VIcon scanner built on `?`-scan
expressions, the self-hosted emitter currently cannot compile scan-containing sources: the table
needs kinds 57–67 plus a refuse-on-unknown arm instead of `else 0`.

**Declaration-tag residual**: `DeclKind` has 19 enumerators (`ast.hpp:210-230`), matching the
matrix's 19 rows — `stdlib/decls.vagent`'s own "All 20" comment overcounts. The `decl.*`/`stmt.*`/
`lit.*` string tags the stdlib sources emit are doc-local labels, not the 91 canonical R1 AST tags
(`design/vagent-stdlib-refactoring-plan.md` appendix); the canonical-tag mapping remains a residual.

### 4.1 Pattern A: In-Turn Staged Pipeline (`behavior StagedCompiler`)

For compiling a source unit, inter-agent message serialization introduces unnecessary queueing
overhead, and passing ephemeral `Cell`s across actors violates Ruling V1. The `StagedCompiler`
behavior mounts the deterministic compiler passes into a single agent, executing synchronously
within a single turn inside one `ArenaManifold`.

**Status — scaffold landed**: `stdlib/compiler.vagent` implements `behavior StagedCompiler` as a
`StageRequest{stage, module, agent}` dispatch contract walked over eight pass stages
(`lex`/`parse`/`resolve`/`expand`/`check`/`emit`/`lower`/`assemble`) by guarded
`on CompileRequested` clauses, with `CompileRefused`/`CompileCompleted` bookkeeping events. The
sketch below is the original single-helper design, superseded in shape: member `def`s are
unreachable outside agent scope and host-verb `emit` payloads marshal literals only, so the landed
walk is spelled as flat clause bodies rather than a `def` pipeline. True cross-module member-def
calls remain the metacircular plan's §5.2 residual — sibling `std:compiler:*` imports are capability
gates, not callable exports (`design/vagent-stdlib-refactoring-plan.md`).

```vagent
behavior StagedCompiler {
  uses VAgentLexer
  uses VAgentParser
  uses VAgentChecker
  uses VAgentEmitter
  uses VAgentFragment
  uses VAgentDecls

  def compile_source_to_image(source: Str) : Result<Cell, [Diagnostic]> {
    // 1. Lexical Analysis
    let tokens := lex_source(source)

    // 2. Syntax Analysis -> R1 AST Manifold
    let ast_root := parse_tokens(tokens)
    if ast_root == none then
      return Err([make_diagnostic("Syntax", "Failed to parse source into R1 AST")])

    // 3. Name Resolution & Type Checking
    let check_ok := check_program_ast(ast_root)
    if not check_ok then
      return Err(get_checker_diagnostics())

    // 4. Opcode Graph Emission & Fragment Assembly
    let image_root := emit_program_image(ast_root)
    return Ok(image_root)
  }
}
```

### 4.2 Pattern B: Distributed BDI Multi-Agent Swarm (`agent CompilerCoordinator`)

For collaborative build systems across `MeshActorRuntime`, the compilation pipeline operates at
**whole-compilation-unit granularity**. Independent worker actors compile distinct `.vagent` files
within their private arenas, promote the resulting image locally to the store, and transmit the
sealed, immutable `MicroversionId` string across the mesh. **No naked in-arena `Cell`s cross actor
boundaries.**

**Status — scaffold landed, contract diverged**: `stdlib/coordinator.vagent` implements
`agent CompilerCoordinator` + `agent CompileWorker(path: Str)` with events `CompileAll{units}`,
`CompileUnit`, `UnitCompiled{path, version}`, `CompilationComplete{path, version}` and
`CompileFailed{path, message}`. The landed design is a tally-clause contract: `CompileAll`'s unit
count picks one of several guarded clauses that spawn literal-named workers and emit `CompileUnit`;
it does **not** yet read source files, pass payloads, or deliver reports — the worker→coordinator
report channel is inexpressible today (`tell` demands an `Agent` target while `parent` types
`Opt<Agent>`, and tell/emit payloads marshal literals only), so `UnitCompiled`/
`CompilationComplete` are declared contracts, not yet delivered. The sketch below
(`CompileRequest{path}`, `CoordinateCompilationPlan`, `std:io` reads) is the original design,
superseded by the landed event names — and it additionally depends on the §2.2 residual: no
source-callable `std:io`/`std:env` surface exists, so `std:io:read_file`/`eprint`/`print` cannot
compile as written.

```mermaid
sequenceDiagram
    participant User as CLI / Client
    participant Coord as CompilerCoordinator
    participant Worker as CompilationWorker

    User->>Coord: emit CompileRequest(path: "main.vagent")
    Coord->>Coord: let src := std:io:read_file(path)
    Coord->>Worker: achieve CompileUnit(src, "main.vagent") by Worker within 30s
    Worker->>Worker: compile_source_to_image(src)
    Worker->>Worker: let ver := std:zigzag:promote(image_root, none)
    Worker-->>Coord: tell UnitCompiled("main.vagent", ver)
    Coord->>User: emit CompilationComplete(path: "main.vagent", version: ver)
```

The coordinator agent handles job tracking, retries, and worker lifecycle:

```vagent
agent CompilerCoordinator {
  var active_jobs: [CompileJob] := []

  on CompileRequest { path: ?p } {
    adopt CoordinateCompilation(p)
  }

  plan CoordinateCompilationPlan for CoordinateCompilation(?path) {
    let Ok(?src) := std:io:read_file(path) else {
      std:io:eprint("Failed to read file: " ++ path)
      return
    }
    let worker := spawn CompilationWorker()
    achieve CompileUnit(src, path) by worker within 30s
  }

  on UnitCompiled { path: ?p, version: ?v } {
    std:io:print("Compilation succeeded for " ++ p ++ ". Sealed: " ++ v)
    emit CompilationComplete(path: p, version: v)
  }
}
```

______________________________________________________________________

## 5. Dynamic Image Spawning & Metacircular Execution

Once a program image root is emitted and sealed, the runtime launches that image as an active
process through a host capability seam.

### 5.1 The `spawn image` Performative & Adapter Hook

Rather than placing high-level actor dispatch inside `vortex_stdlib.cpp` (which violates layering),
dynamic actor spawning is exposed in VAgent as an actor performative:

```vagent
let child_pid := spawn image(image_root, grant)!
```

This compiles down to a host step handled by `VagentAdapter` and `executor.cpp`.

**Status — surface residual**: no parser/checker/compiler path produces an image spawn today.
`spawn image(root, grant)` parses as an ordinary `spawn` of a call named `image` and checks as an
agent construction (`checker.cpp:3017-3022` resolves the callee as `DeclKind::Agent`), which fails
unless an agent `image` is declared. The landed substrate is `ImageSpawner::spawnCell`/
`spawnVersion` (`image_spawn.cpp:103,191`) plus the adapter `"image"` outbox arm
(`adapter.cpp:813-837`, gated on the parent's `mayPromote` grant) — a host-injected spawn path, not
a source-callable one. The `(root, grant)!` spelling is kept consistently with §9.4; the
`as "worker" with grant` suffix from the original sketch is dropped (no such spawn syntax exists).
Closing this residual is P29.

### 5.2 Operational Lifecycle of Dynamic Image Spawning

```mermaid
flowchart TD
    EmitRoot["emitter.vagent: programRoot Cell"] --> Validate["1. MetaRuntime::validate(programRoot)"]
    Validate --> Reloc["2. Mark d.mesh.relocation & harvest extraRoots"]
    Reloc --> Promote["3. std:zigzag:promote(programRoot) -> MicroversionId"]
    Promote --> P16["4. P16 slot restatement on opcode target handles"]
    P16 --> CacheFold["5. Store::rebuildManifold(version) -> anchored in ImageCache"]
    CacheFold --> MeshSpawn["6. MeshActorRuntime::spawn(identity, request, now, ActorLineage)"]
    MeshSpawn --> P4Wake["7. runtime.wake(childPid): queue cooperative Initialize turn"]
```

1. **Static Opcode Validation (`MetaRuntime::validate`, `meta.cpp:510`)**: `MetaRuntime::validate`
   audits the emitted opcode graph:
   - Verifies that all opcodes belong to valid bands (Band A content-decodable, Band B runtime).
   - Verifies that wing slots adhere to input/output arities (`kArity`).
   - Ensures no unbound forward jumps or dangling relative offsets exist.
1. **Relocation & Dimension Grounding**: Intra-image opcode target handles are verified to carry
   `+d.mesh.relocation -> "cell"`. `extraRoots` is assembled containing `d.dims` and relocation
   targets.
1. **Microversion Sealing via Promotion**: `zigzag::promote` commits the image cells into the
   `Store`. This creates an immutable snapshot so execution cannot tamper with the canonical code
   manifold.
1. **P16 Relocation Restatement**: Relocation targets in the sealed image are restated using
   `promoted->cells` mappings (`lineage.cpp:327–349`).
1. **Image Cache Anchoring**: `Store::rebuildManifold(version)` constructs a
   `std::unique_ptr<Manifold>` which is retained in an actor runtime image cache keyed by
   `MicroversionId`. This guarantees that `WorkerContext::baseManifold` never dangles.
1. **Actor Genesis (`MeshActorRuntime::spawn`)**: Dispatches
   `MeshActorRuntime::spawn(identity, request, wallNow, ActorLineage{cachedFold.get(), store})`.
   Generates a unique `ActorPid` and initializes member mailboxes.
1. **Cooperative Activation**: `spawn image` queues a P4 wake (`runtime.wake(childPid)`) and returns
   `Result<ActorPid, ActorError>` to the parent actor. The child executes its `Initialize` handler
   cooperatively on subsequent runtime turns, preserving turn atomicity.

______________________________________________________________________

## 6. Algebraic Pattern Matching & Destructuring Surface Syntax

### 6.1 Surface Grammar (EBNF)

We introduce `match ... with` expressions and structured pattern destructuring to the VAgent
grammar:

```ebnf
MatchExpr        ::= "match" Expr "with" "{" (MatchArm (";" | "\n")*)* "}"
MatchArm         ::= Pattern ("where" Expr)? "=>" (Expr | Block)

Pattern          ::= LiteralPattern
                   | WildcardPattern
                   | VariablePattern
                   | CtorPattern
                   | TuplePattern
                   | ListPattern
                   | RecordPattern

LiteralPattern   ::= IntLiteral | FloatLiteral | StringLiteral | BoolLiteral | "none"
                   | MicroVersionLiteral
WildcardPattern  ::= "_"
VariablePattern  ::= "?" Ident
CtorPattern      ::= Ident ("(" (Pattern ("," Pattern)*)? ")")?
TuplePattern     ::= "(" (Pattern ("," Pattern)*)? ")"
ListPattern      ::= "[" (Pattern ("," Pattern)*)? (",..." Pattern)? "]"
RecordPattern    ::= Ident "{" (FieldPattern ("," FieldPattern)*)? "}"
FieldPattern     ::= Ident ":" Pattern | VariablePattern

DestructureLet   ::= "let" Pattern ":=" Expr ("else" Block)?
```

- Delimiter Orthogonality: In strict adherence to the VAgent Language Harmonization specification
  (`design/vagent-language-harmonization.md` §6), delimiters are orthogonally partitioned: `(...)`
  for fixed-arity tuples, `[...]` for dynamic lists (with `...` spread), and `{...}` for named
  records.
- Single-Element Tuples: A 1-element tuple pattern requires a trailing comma: `(?a,)`,
  distinguishing it from parenthesized grouping `(?a)`.
- Disambiguation: The mandatory `with` keyword distinguishes `match Expr with {` from record
  literals (`Point { x: 1.0 }`).
- Variable binding: Patterns explicitly use `?var` for binding new variables (consistent with VAgent
  belief pattern syntax `TermArg ::= '?' Ident | Expr`), while bare identifiers represent nullary
  tags or constructors.
- Arm separators: Arms are separated by newlines or semicolons `;` — never commas (a literal `,`
  between match arms is a parse error; this deliberately differs from multi-arm *plans*, whose arms
  take commas/newlines and reject `;`, §7.2).
- Refutable patterns: A `let Pattern := Expr` statement requires an irrefutable pattern or an
  explicit `else { ... }` diverging block (e.g. `else { return Err(...) }`). Binding a refutable
  pattern without an `else` block produces diagnostic
  `E313: Refutable pattern in let binding requires else clause`.

### 6.2 Worked Examples in Compiler Passes

#### AST Node Decomposition

```vagent
def stringify_ast(node: Cell) : Str {
  match get_ast_descriptor(node) with {
    AgentDecl(?name, ?behaviors, ?members) =>
      "agent " ++ name ++ " with " ++ str(members);
    PlanDecl(?goal, ?guard, ?body) where guard != none =>
      "plan for " ++ goal ++ " with guard";
    PlanDecl(?goal, _, _) =>
      "plan for " ++ goal ++ " (unconditional)";
    VarDecl(?name, ?type_spec, ?init) =>
      "var " ++ name ++ ": " ++ type_spec;
    _ => "unknown_ast_node"
  }
}
```

#### Tuple Destructuring in Scoping and Resolution

```vagent
def lookup_scope(stack: [ScopeItem], sym: Str) : Opt<SymbolBinding> {
  for item in stack do {
    let (?scope_id, ?bindings, ?parent_id) := item
    if scope_has(bindings, sym) then {
      return Some(scope_get(bindings, sym))
    }
  }
  return none
}
```

### 6.3 Dimension Topology & Operational Lowering

- **Topological Mapping**:
  - Tuple patterns `(?a, ?b)` and list patterns `[?a, ?b]` map to sequential cell ranks along
    `+d.step`.
  - Constructor patterns `Ctor(a, b)` check the Crum's string tag against `"Ctor"`, walk to the
    first child along `+d.grab`, and traverse subsequent arguments along `+d.step`
    (`r1_ast.hpp:27–32`).
  - Record patterns `Point { x: ?x, y: ?y }` map to member lookup along `+d.step` and `+d.name`.
- **Deterministic Lowering**:
  - Pattern matching compiles down to deterministic decision trees using the `Eq`, `Branch` and
    `Find` opcodes (`OpcodeKind` names; there is no `Equal` or `ExtractField` kind). Record-pattern
    field projection lowers through `#Find` rank walks over `+d.step`/`+d.name`
    (`compiler.cpp:774-796`); nested record patterns are refused today — "nested record patterns
    await cell-ref field extraction" — a documented residual, not silent misbehavior.
  - **No `#Choice`/`#Fail` opcodes are used**. This guarantees zero choice points leak onto
    `choiceStack_` across returns and prevents any trail rollback destruction of arm side effects.
  - Exhaustiveness is verified statically by `checker.vagent`; non-exhaustive matches emit
    compile-time diagnostic `E310: Non-exhaustive match`.

______________________________________________________________________

## 7. Chained Plan Guards & Multi-Arm BDI Deliberation (P36)

### 7.1 Motivation & Boilerplate Elimination

In BDI multi-agent systems, complex goals often demand distinct handling strategies depending on
environmental belief states. Previously, declaring multiple applicable strategies required
duplicating the entire goal signature:

```vagent
// BEFORE: Redundant goal binding duplication for each guard
plan RouteDrone for DeliverPackage(?pkg, ?dest) where pkg.weight <= 5 and drone_available() {
  achieve FlyTo(dest)
}

plan RouteTruck for DeliverPackage(?pkg, ?dest) where pkg.weight > 5 and truck_available() {
  achieve DriveTo(dest)
}

plan RouteDelay for DeliverPackage(?pkg, ?dest) where true {
  emit DeliveryDelayed(pkg.id)
}
```

This redundancy obscures the intentional cohesion of the goal's plan family, bloats AST memory, and
complicates dynamic goal instrumentation.

### 7.2 Surface Grammar (EBNF)

We introduce multi-arm plan declarations, permitting multiple guarded arms under a single plan
header. Every arm is disambiguated by an explicit discriminator keyword (`where`, `case`, or
`default`), providing an unambiguous LL(1) parse decision:

```ebnf
PlanDecl         ::= "plan" Ident "for" GoalPattern PlanBody
PlanBody         ::= SinglePlanBody | MultiArmPlanBody
SinglePlanBody   ::= ("where" Expr)? Block
MultiArmPlanBody ::= "{" PlanArmList "}"
PlanArmList      ::= (PlanArm ("," | "\n")*)+
PlanArm          ::= GuardedArm | CaseArm | DefaultArm
GuardedArm       ::= "where" Expr "=>" Block
CaseArm          ::= "case" Pattern ("where" Expr)? "=>" Block
DefaultArm       ::= "default" "=>" Block

GoalPattern      ::= Ident ("(" (TermPattern ("," TermPattern)*)? ")")?
TermPattern      ::= VariablePattern | Pattern
```

#### Worked Example 1: Multi-Arm Plan Block with Guarded and Fallback Arms

```vagent
plan RouteCargo for DeliverPackage(?pkg, ?dest) {
  where pkg.weight <= 5 and drone_available() => {
    achieve FlyTo(dest)
  },
  where pkg.weight > 5 and truck_available() => {
    achieve DriveTo(dest)
  },
  default => {
    emit DeliveryDelayed(pkg.id)
  }
}
```

#### Worked Example 2: Pattern Specialization Across Structural Variants

When different strategies inspect distinct structural variants of the goal, pattern specialization
is embedded directly in the arms using constructor and record patterns (§6.1):

```vagent
plan ProcessTokenPlan for ProcessToken(?tok) {
  case Token { kind: Ident, text: ?t } where is_keyword(t) => {
    emit KeywordFound(t)
  },
  case Token { kind: Ident, text: ?t } => {
    emit IdentifierFound(t)
  },
  case Token { kind: Number, text: ?t } => {
    emit NumberFound(str_to_int(t))
  },
  default => {
    emit UnknownToken(tok)
  }
}
```

### 7.3 BDI Deliberation Semantics, Scoping & Turn Atomicity

1. **Applicability Selection**: When a goal is adopted, the BDI deliberation engine evaluates plan
   arms in declaration order. The first arm whose pattern matches and whose `where` guard evaluates
   to `true` (or an unconditional `default =>` arm) is selected for execution.
1. **Matching Target & Scoping**:
   - For an $N$-ary goal ($N \ge 1$), `case Pattern` matches against the goal's argument payload: if
     $N = 1$, `Pattern` matches the single argument value directly; if $N > 1$, `Pattern` matches
     the argument tuple `(?arg1, ..., ?argN)`. Attempting to match a pattern on a nullary goal
     ($N = 0$) emits compile diagnostic
     `E315: Cannot match pattern on nullary goal; use where or default`.
   - Variables bound by `?ident` within a `case Pattern` arm are lexically scoped strictly to that
     arm's guard and body block. They are inaccessible in sibling arms.
1. **Turn Atomicity & Intra-Arm Speculative Boundary**:
   - When executing an arm body within a turn, the executor captures an arm-scoped arena mark:
     `m_arm = arena.mark()`.
   - If an arm body fails prior to irrevocable external commit (e.g. subgoal failure, expired
     deadline, or explicit `#Fail`), the executor calls `arena.release(m_arm)`. This rolls back
     speculative arena cells and un-stages any pending `+d.outbox` entries before advancing to the
     next untried arm, preventing phantom message transmission across branches.
   - In accordance with Griswold's Principle of Bounded Expressions, choice points generated within
     an arm are cut at statement boundaries (`#CutChoiceDepth`, compiled via the `bounded()`
     sequence of `OpcodeKind::ChoiceDepth` and `OpcodeKind::Cut`).
1. **Untried Arm Reconsideration in Intention Scheduler**:
   - When an arm body fails during execution, the failure does not fault the actor.
   - The executor (`executor.cpp:~3344-3355`) appends the failed clause cell to the intention's
     `tried` rank along `+d.step`.
   - The scheduler calls `MetaRuntime::selectClause` (`meta.cpp:1283`) passing the updated `tried`
     set.
   - If an untried arm matches, the intention's `plan` field is updated, `step` is reset to 0,
     `faulted` is cleared, and `ready` is set to 1.
   - If `selectClause` returns `nullopt` (no untried plans remain), execution escalates to the
     standard goal failure ladder (`GoalFailed`).

### 7.4 Substrate Lowering onto `d.clause` Ranks

In the VAgent AST pipeline and ZigZag manifold (`apps/common/xanadu/vagent/ast.hpp` —
`PlanArm`/`planArms` now landed at `:203,254` — plus `decls.cpp`'s `buildPlanArm`/`planArms`
lowering, `resolve.cpp`'s goal-condition scoping, and `checker.cpp`'s arm checking):

- **AST Node Representation**:

  ```cpp
  struct PlanArm {
    ExprPtr pattern;
    ExprPtr guard;
    ExprPtr body;
    SourceLocation loc{};
  };
  ```

  Added to `ast.hpp`, with `std::vector<PlanArm> planArms;` stored in `Decl`.

- **Manifold Lowering in `decls.cpp`**:

  - A multi-arm plan with $M$ arms compiles into $M$ sequential clause cells along the goal host's
    `+d.clause` rank.
  - The primary (first) arm is labelled `PlanName`, and auxiliary arms are labelled `PlanName$2`
    through `PlanName$M`. This ensures `MetaRuntime::planNamed(PlanName)` resolves the entry clause
    of the plan family verbatim, while sequential `+d.clause` links permit the intention scheduler
    to traverse all arms.
  - Each clause cell has:
    - `+d.grab` pointing to the preflighted guard graph (evaluating both the pattern test graph and
      the boolean guard expression).
    - `+d.spin` pointing to the compiled body instruction graph. Pattern variable bindings are
      emitted into the body fragment prologue as well as the guard preflight, ensuring bound
      variables are available within the body.

- **Cost**: 0 extra runtime bytes or VM instructions beyond standard plan clauses; lowers to the
  identical execution manifold while eliminating ~70% of AST and source boilerplate.

______________________________________________________________________

## 8. First-Class Tree-Backed `Map<K, V>` on `d.left` & `d.right` (P37)

### 8.1 Motivation: Eradicating $O(N)$ Linear Cascades

Throughout the VAgent compiler and standard library
(`apps/common/xanadu/vagent/stdlib/checker.vagent:13–85`, `lexer.vagent:70–135`), lexical
categorization and keyword lookups currently rely on massive 25+ line `if/else if` cascades. While
association lists `[(K, V)]` exist in `vortex_stdlib.cpp:2650–2695`, lookups perform an $O(N)$
linear walk along `+d.vars`. A high-performance, logarithmic associative container is required for
self-hosting compiler symbol tables, token registries, and route tables.

### 8.2 Manifold Topology: 2-Degree Binary Search Tree on Orthogonal Dimensions `d.left` & `d.right`

In Nelsonian ZigZag, every dimension is strictly a 2-regular graph: each cell possesses at most one
link in direction `POS` and at most one link in direction `NEG`. Furthermore, ZigZag links are
strictly reciprocal edges: `linked(A, dim, POS) == B` if and only if `linked(B, dim, NEG) == A`.

Because an internal node in a binary tree has 3 incident edges (parent, left child, right child),
attempting to embed both left and right children along a single dimension `d.branch` (e.g. `NEG` for
left and `POS` for right) violates 2-degree reciprocity. When a child links in an alternating
direction, `ArenaManifold::link` displaces the reciprocal backlink, severing the ancestral link to
the parent.

To strictly preserve Nelsonian 2-degree rank invariants, we allocate **two orthogonal branching
dimensions**:

- `+d.left`: Parent links `POS` to left child ($< \text{key}$); left child reciprocally links `NEG`
  back to parent (`-d.left`).
- `+d.right`: Parent links `POS` to right child ($> \text{key}$); right child reciprocally links
  `NEG` back to parent (`-d.right`).
- `+d.values`: Links from each key node cell to its associated value cell.
- `+d.step`: Links all key node cells in symmetric in-order traversal, allowing $O(N)$ sequential
  iteration over keys/values without recursion.
- `CompactOpNode::text`: Stores the string key payload directly in the key node cell.

#### Container Cell Anchor & Rotation Invariance

Every map is anchored by a persistent container cell `mapRoot` (text `"map"`, minted by
`createMap()`):

- `mapRoot` links along `+d.grab` to the current BST root key cell (or `noCell` if empty). Tree
  balancing rotations (AVL / Red-Black) update only `mapRoot`'s `+d.grab` link and branch pointers,
  guaranteeing that external variable handles (`let m: Map<K, V>`) remain stable.
- `mapRoot` links along `+d.step` to the minimum key cell (head of the in-order rank).
- **Rotation Invariance**: In a binary search tree, tree rotations modify parent-child branch
  pointers on `d.left` and `d.right`, but **the in-order sequence of keys is strictly invariant**.
  Therefore, tree rotations **never modify `+d.step` links**, ensuring active sequential iterators
  and spatial transclusions are never disturbed by tree rebalancing.

```text
                       mapRoot Container Cell ["map"]
                      /                          \
               (+d.grab)                      (+d.step)
                  /                                \
          Root Cell ["pure"]                Min Key Cell ["closed"]
         /                  \                         |
    (+d.left)            (+d.right)               (+d.step)
      /                        \                      |
Left Child ["closed"]     Right Child ["result"]     ...
   (+d.values)                 (+d.values)
        |                           |
   Value Cell                  Value Cell
```

### 8.3 Operational Complexity & Fuel Expenditure (`consumeWork`)

- **Search (`map[key]`, `map.get(key)`)**: $O(\log N)$ descent along `d.left` and `d.right`.
- **Insertion (`map[key] := val`)**: $O(\log N)$ descent, linking the key cell to its parent along
  `+d.left` or `+d.right`, attaching `+d.values`, and splicing the key cell into the `+d.step` rank
  between its in-order predecessor and successor (or `mapRoot` if it is the new minimum key).
- **Iteration (`for (k, v) in map`)**: $O(N)$ linear walk along `+d.step`.
- **Fuel Accounting**: In accordance with Spool-Mesh turn limits, every node descent step along
  `d.left` or `d.right` during search (`mapGet`, `mapHas`, `mapKeyCell`) and insertion (`mapSet`),
  and every step along `+d.step` during iteration (`mapKeys`, `for (k, v) in map`), calls
  `core_.arena().consumeWork()`.
- **Store Promotion**: `d.left` and `d.right` are pre-filed in `VortexCore::dims()` and included in
  `VagentLineage::standardDimensions()`, guaranteeing they are preserved during
  `std:zigzag:promote`.

### 8.4 Surface Language Syntax & Ergonomics (EBNF)

```ebnf
MapType             ::= "Map" "<" Type "," Type ">"
MapLiteral          ::= "Map" "{" MapEntryList? "}"
MapEntryList        ::= MapEntry ("," MapEntry)* [","]
MapEntry            ::= Expr ":" Expr
SubscriptAssignStmt ::= Expr "[" Expr "]" ":=" Expr
```

- **Entry separators**: `Map {…}` entries require literal commas — layout newlines and semicolons
  may appear *around* the commas but never replace them (a newline-separated entry list fails to
  parse). A trailing comma before `}` is accepted.

- **Reserved Keyword**: `Map` is a reserved keyword (`TokenKind::KwMap`), guaranteeing zero
  lookahead ambiguity between map literals (`Map { ... }`) and record literals (`Record { ... }`).
  Empty map literals `Map {}` are valid and type-inferred from context.

- **Key/value domain**: `K` is restricted to `Str`, `Int`, `Bool`, or `Cell` — enforced at both
  `Map<K,V>` literal formation and `Map` type admission (`checker.cpp` `mapKeyType`). `V` admits
  every type `validateType` accepts (full-range), but a value whose lowering has not landed yet
  refuses at store time — type admission is not immediate storability. A cell-backed `V` is stored
  by root index (reference semantics); scalar `K`/`V` take the `CellValue` path.

- **Tripartite Lookup Semantics**:

  1. **Goal-Directed Failure (`map[key]?`)**: Evaluates key lookup; if absent, emits `#Fail` and
     backtracks to the nearest choice point.
  1. **Assertive Subscript (`map[key]`, `map[key]!`)**: Evaluates key lookup; if absent, raises
     `ActorError::ContractViolation` (or `KeyNotFound`), halting execution.
  1. **Safe Option Lookup (`map.get(key)`)**: Returns `Opt<V>` (`Some(val)` if present, `none` if
     absent).

- **Subscript Lowering**: Subscript access lowers to `std:map:get(map, key)`
  (`VortexStdLib::mapGet`), which executes the logarithmic descent along `d.left`/`d.right`. It does
  NOT use `#Find` (which performs an $O(N)$ linear scan over records).

- **Destructuring Iteration**: `for (k, v) in map do { ... }` walks `+d.step`, unpacking the key
  text and `+d.values` into a 2-tuple per iteration.

#### Worked Examples

```vagent
// Map literal declaration
let reserved_params: Map<Str, Bool> := Map {
  "result": true,
  "produced": true,
  "pure": true,
  "closed": true,
  "arity": true
}

// Goal-directed lookup with soft unwrap
let handler := route_table[path]?

// Safe Option pattern match
match route_table.get(path) with {
  Some(?handler) => achieve Dispatch(handler, req);
  none           => emit RouteNotFound(path)
}

// Mutation
route_table[path] := new_handler

// In-order traversal
for (k, v) in reserved_params do {
  print(k ++ ": " ++ str(v))
}
```

______________________________________________________________________

## 9. First-Class MicroVersion Literals & Hypertime Substrate (P38)

### 9.1 Motivation & Conceptual Architecture

In Nelsonian hypermedia, historical state names are not arbitrary strings or monotonic integer
commit counters: they are **OSMIC microversions**, structured as alternating sequences of integers
and bijective base-26 branch letters ($2 \to 2\text{a}1 \to 2\text{a}2 \to 2\text{a}4\text{b}1$)
rooted in `apps/common/xanadu/microversion.hpp`. Each microversion name is an immutable recipe
encoding the exact replay path from the genesis state `@0` to that state.

Prior to Proposal P38, VAgent lacked native version literals and treated versions as
"stringly-typed" `Str` values. This created two serious architectural defects:

1. **Spool-Mesh Actor Isolation Weakness**: When the System Architect analyzed `spawn image`
   (`MAJOR-ARCH-03`), workers exchanging image identities across Spool-Mesh boundaries were forced
   to pass raw strings (`"2a4"`), leaving version syntax and valid store commits unverified until
   runtime spool lookups failed.
1. **Hypertime Disconnection**: VAgent programs could not perform hypertime operations—such as
   calculating the Lowest Common Ancestor (LCA) between two document versions, enumerating replay
   paths, or inspecting branch topologies—without shelling out or writing ad-hoc string parsers,
   even though the underlying engine possesses the high-performance `Chronofilade` ($O(\log N)$
   binary lifting).

Proposal P38 introduces **first-class `MicroVersion` literals (`@<id>`)** and a sovereign hypertime
substrate module (`std:hypertime`), directly exposing `Chronofilade` and `Store` hypertime methods
to VAgent. The type is named `MicroVersion` specifically to distinguish Nelsonian hypertime
identities from traditional semantic versions (`SemVer`).

### 9.2 Surface Syntax & Grammar

- **Punctuation Token**: `TokenKind::At` (`@`).
- **Literal Syntax**: `@<microversion-spec>`
  - `@0`: Genesis state / empty document (state zero).
  - `@1`, `@2`, `@42`: States on the primary trunk.
  - `@2a4`: State 4 on branch `a` diverging from state 2.
  - `@2a4b1`: State 1 on sub-branch `b` diverging from state `2a4`.
  - `@HEAD`, `@head`: The active tip of the author's primary branch.
- **Lexical Rule in `Lexer::punctuation()`**: When `@` is encountered:
  1. Scan subsequent alphanumeric identifier `[0-9a-zA-Z_]+`.
  1. If matching `HEAD` or `head`, emit `TokenKind::MicroVersionLiteral` with
     `stringValue = "HEAD"`.
  1. Otherwise, validate the specifier against Nelsonian OSMIC rules via
     `xanadu::MicroversionId::parse()`. If invalid, emit compile-time diagnostic
     `E105: Invalid MicroVersion literal syntax: '@<text>'`.
  1. Emit `TokenKind::MicroVersionLiteral` with parsed canonical string representation.

#### EBNF Grammar

```ebnf
MicroVersionLiteral ::= "@" ( [0-9]+ [a-z0-9]* | "HEAD" | "head" )
TypeAnnotation      ::= ... | "MicroVersion"
```

### 9.3 Type System & Semantics

- **Primitive Type**: `MicroVersion` (`Type{"MicroVersion"}`).
- **Subtyping & Distinctness**: `MicroVersion` is an unforgeable primitive type strictly distinct
  from `Str` and `Int`. An arbitrary string `"2a4"` cannot be implicitly passed to a parameter
  expecting `MicroVersion`.
- **Relational Comparisons**:
  - Equality: `@v1 == @v2`, `@v1 != @v2` -> `Bool`.
  - Hypertime Precedence: `@v1 < @v2`, `@v1 <= @v2`, `@v1 > @v2`, `@v1 >= @v2` -> `Bool`.
  - Ordering is evaluated via `MicroversionId::operator<=>`, reflecting the historical replay order
    of operations rather than raw lexicographical byte comparison.
- **Pattern Matching**: Microversion literals are first-class patterns in `match ... with`:

```vagent
match v with {
  @0         => emit GenesisReached();
  @2a4       => emit StableMilestone();
  ?divergent => emit DivergentBranch(divergent)
}
```

### 9.4 Actor Spawning Integration (`spawn image`)

Dynamic image spawning cleanly overloads to accept either an in-arena `Cell` graph root or an
immutable store `MicroVersion`:

```vagent
// Spawning from an active in-arena graph (promotes and anchors):
let pid1 := spawn image(graphRoot, grant)!

// Spawning from an immutable store microversion across Spool-Mesh boundaries:
let pid2 := spawn image(@2a4, grant)!
let pid3 := spawn image(workerVersion, grant)!
```

Passing an arbitrary string (`"foo"`) is statically rejected at compile time.

**Status — proposed surface, unwired**: these spellings are the §5.1 contract, not landed frontend
behavior — `spawn image(…)` has no checker/compiler lowering today (see §5.1's status note); only
the `ImageSpawner` substrate and the adapter `"image"` arm exist.

### 9.5 The Hypertime Substrate API (`std:hypertime`)

The standard library module `std:hypertime` bridges VAgent directly to `xanadu::Store`,
`xanadu::MicroversionId`, and `xanadu::enfilade::Chronofilade`:

| Function Signature                                           | Underlying Substrate Method            | Computational Complexity | Description                                                                                                                                                                                                   |
| :----------------------------------------------------------- | :------------------------------------- | :----------------------- | :------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------ |
| `path(v: MicroVersion) -> [MicroVersion]`                    | `MicroversionId::path()`               | $O(\text{depth})$        | Ordered list of all states from `@0` to `@v` required to replay state `v`.                                                                                                                                    |
| `lca(a: MicroVersion, b: MicroVersion) -> MicroVersion`      | `Chronofilade::lowestCommonAncestor()` | $O(\log N)$              | Lowest Common Ancestor state using binary lifting table (`up_`).                                                                                                                                              |
| `is_ancestor_of(a: MicroVersion, d: MicroVersion) -> Bool`   | `MicroversionId::isAncestorOf()`       | $O(\text{segments})$     | True if state `a` lies along the replay path of state `d`.                                                                                                                                                    |
| `parent(v: MicroVersion) -> MicroVersion`                    | `MicroversionId::parent()`             | $O(1)$                   | Immediate ancestral predecessor along the chain (`@2a4` $\to$ `@2a3`, `@2a1` $\to$ `@2`, `@0` $\to$ `@0`).                                                                                                    |
| `next(v: MicroVersion) -> MicroVersion`                      | `MicroversionId::next()`               | $O(1)$                   | Immediate successor state along the same branch chain (`@2a4` $\to$ `@2a5`).                                                                                                                                  |
| `jump_ancestor(v: MicroVersion, steps: Int) -> MicroVersion` | `Chronofilade::jumpAncestor()`         | $O(\log \text{steps})$   | Jumps up `steps` ancestral generations via binary lifting.                                                                                                                                                    |
| `depth(v: MicroVersion) -> Int`                              | `Chronofilade::depth()`                | $O(1)$                   | Ancestral distance from genesis `@0`.                                                                                                                                                                         |
| `children(v: MicroVersion) -> [MicroVersion]`                | `Store::children()`                    | $O(\text{branches})$     | All immediate child states that have branched or stepped from `v` in the store.                                                                                                                               |
| `branch(v: MicroVersion, ordinal: Int) -> MicroVersion`      | `MicroversionId::branch()`             | $O(1)$                   | First state of a new branch off `v` (e.g. `@2.branch(1)` $\to$ `@2a1`).                                                                                                                                       |
| `branch_letters(ordinal: Int) -> Str`                        | `MicroversionId::branchLetters()`      | $O(1)$                   | Converts ordinal to bijective base-26 string (1 $\to$ `"a"`, 26 $\to$ `"z"`, 27 $\to$ `"aa"`).                                                                                                                |
| `latest() -> MicroVersion`                                   | `Store::latest()`                      | $O(1)$                   | Most recently appended state in the bound store spool.                                                                                                                                                        |
| `head() -> MicroVersion`                                     | `Store::primaryCurrentVersion()`       | $O(1)$                   | Active working head version of the current store branch.                                                                                                                                                      |
| `heads() -> [MicroVersion]`                                  | `Store::currentVersions()`             | $O(1)$                   | All active concurrent working heads.                                                                                                                                                                          |
| `repoint_head(v: MicroVersion) -> ()`                        | `Store::repointCurrentVersion()`       | $O(1)$                   | Advances the store working head to `v`.                                                                                                                                                                       |
| `to_str(v: MicroVersion) -> Str`                             | `MicroversionId::str()`                | $O(\text{segments})$     | Formats microversion into canonical text string (`@2a4` $\to$ `"2a4"`, `@0` $\to$ `"0"`).                                                                                                                     |
| `parse(s: Str) -> Opt<MicroVersion>`                         | `MicroversionId::parse()`              | $O(\text{length})$       | Parses and validates an external string into a `MicroVersion` (`none` on malformed input — the landed row is `Opt`, not `Result`; `HypertimeError` is not an admitted type, `checker.cpp:807-810,1163-1164`). |

*Compile-verified caveat*: this table records the checker's signatures. The compiler's `moduleCall`
arities run systematically +1 against them (e.g. `std:hypertime/path` arity 2 vs the checker's
1-parameter row; `latest`/`head` arity 1 vs 0 — `compiler.cpp:363-389`), so the table must not be
read as compile-verified until that discrepancy is reconciled.

#### Worked Example: Swarm Branch Consolidation & LCA Analysis

*Illustrative — partially residual*. The import and handler syntax below is current (`import`, not
`use`; handler destructuring binds `?var` patterns or `as name`, with no `do` keyword), but two
lines remain unwired: `spawn image` has no frontend path (§5.1/§9.4) and the original sketch's
`std:io` prints have no source-callable surface (§2.2) — reports here go through `emit` to declared
events instead. `import std:hypertime` exposes its selected names unqualified, matching the checker
rows above.

```vagent
module std:compiler:coordinator

import std:hypertime (lca, path, depth, is_ancestor_of)

event ReconcileUnits { base: MicroVersion, feature: MicroVersion }
event DivergenceFound { point: MicroVersion, depth: Int }
event FastForwardMerge { feature: MicroVersion }
event MergeRefused { ancestor: MicroVersion }
event MergeTarget { base: MicroVersion }

goal ReconcileOutcome(common: MicroVersion, base: MicroVersion,
                      feature: MicroVersion) achieve
goal ThreeWayMerge(ancestor: MicroVersion, base: MicroVersion,
                   feature: MicroVersion) achieve

agent BranchMerger(spawn_grant: Cell) {
  on ReconcileUnits as r {
    // Calculate lowest common ancestor in O(log N) via Chronofilade
    let common_base := lca(r.base, r.feature)
    emit DivergenceFound{point: common_base, depth: depth(common_base)}
    adopt ReconcileOutcome(common_base, r.base, r.feature)
  }

  // Host verbs (emit/adopt/tell) lower only as top-level clause
  // statements — nesting them in `if` stubs silently — so the branch
  // decision rides a multi-arm plan (§7.2) instead of an inline if.
  plan ReconcileOutcomePlan for ReconcileOutcome(?c, ?b, ?f) {
    where c == b => {
      emit FastForwardMerge{feature: f}
    },
    default => {
      // Three-way reconciliation required:
      let base_divergence := path(b)
      let feature_divergence := path(f)
      adopt ThreeWayMerge(c, b, f)
    }
  }

  plan ReconcilePlan for ThreeWayMerge(?anc, ?b, ?f) {
    where is_ancestor_of(anc, b) and is_ancestor_of(anc, f) => {
      // Spawn clean worker from base image — RESIDUAL (§5.1): `spawn image`
      // has no checker/compiler lowering yet; `tell` payload channels are
      // likewise literal-only today.
      let worker := spawn image(f, spawn_grant)!
      tell worker MergeTarget(b)
    }
    default => {
      emit MergeRefused{ancestor: anc}
      fail
    }
  }
}
```

______________________________________________________________________

## 10. Numbered Proposal Register (P26–P30, P36–P39)

The following proposals isolate all required modifications to the engine substrate. Proposals
P31–P35 are reserved for the VAgent Language Harmonization register:

| ID      | Files Touched & Line Anchors                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                      | Specification & Mechanism                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                             | Cost & Mechanical Sympathy                                                                                                | Fallback if Refused                                                                            |
| :------ | :------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------ | :-------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- | :------------------------------------------------------------------------------------------------------------------------ | :--------------------------------------------------------------------------------------------- |
| **P26** | `apps/common/xanadu/vortex/vortex_stdlib.hpp`, `vortex_stdlib.cpp`, `apps/vagent/main.cpp:56–76, 337–426`                                                                                                                                                                                                                                                                                                                                                                                                                                                                                         | Expose `std:io:read_file`, `std:io:read_stdin`, `std:env:args`, `std:io:print`, and `std:io:eprint`. Add `setArgs` to `VortexStdLib`. Enforce scratch buffer allocation caps and `ActorError::ResourceLimit`. Prohibit disk writes. **Status: runtime substrate landed** (`buildEnvModule`/`buildIoModule`, `vortex_stdlib.cpp:8062-8164`) — the VAgent source surface (import-gate entry, checker signatures, compiler `moduleCall` rows) is the §2.2 residual.                                                                                                                                                                                                                                                                                                                                                                                                                                                      | $O(\text{filesize})$ scratch allocation; cycle fuel checked via `consumeWork`.                                            | Host CLI must pass all sources through `--send` percept strings.                               |
| **P27** | `apps/common/xanadu/vortex/vortex_stdlib.cpp:4634–4760`, `vortex_stdlib.hpp:317–330, 505`                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                         | Add `make_cell`, `text_of`, `set_text`, `set_value`, `resolve_dim`, and `promote` to `std:zigzag` returning typed `Result`. Make `boundStore_` mutable `Store*`. Fix `zzCloneToChain` 2-degree rank end append. Include `d.dims`. **Status: landed with API deltas** — all six plus `follow`/`set_link`/`int_of` exist (`vortex_stdlib.cpp:7039-8038`; `buildZigzagModule` now ~`:6564`); landed checker-visible signatures differ from the `Result`-typed spec — see §3.2's delta table.                                                                                                                                                                                                                                                                                                                                                                                                                             | 0 bytes extra overhead; leverages existing `VortexCore::arena().makeCell` and `zigzag::promote`.                          | Manifold manipulation remains locked in C++ `lowerProgram`.                                    |
| **P28** | `apps/common/xanadu/vagent/stdlib/compiler.vagent`, `apps/common/xanadu/vagent/stdlib/*.vagent`                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                   | Implement `behavior StagedCompiler` for single-turn intra-file compilation and `agent CompilerCoordinator` for module-level distributed mesh compilation exchanging `MicroversionId` strings. **Status: scaffold landed** — both units exist (`stdlib/compiler.vagent`, `stdlib/coordinator.vagent`) as the only live/tested stdlib units; residuals are cross-module member-def dispatch (metacircular plan §5.2), literal-only event payloads, and the §2.2 `std:io` source surface.                                                                                                                                                                                                                                                                                                                                                                                                                                | 0 C++ lines; 100% sovereign VAgent code. Zero cross-arena `Cell` leaks.                                                   | Compiler passes remain fragmented modules without an orchestrator.                             |
| **P29** | `apps/vagent/main.cpp:275–296`, `apps/common/xanadu/vagent/adapter.cpp:144`, `adapter.hpp`, `executor.cpp`                                                                                                                                                                                                                                                                                                                                                                                                                                                                                        | Expose `spawn image(...)` performative in `VagentAdapter` dispatching through `MeshActorRuntime::spawn` with cached `ActorLineage{fold, store}` and cooperative P4 wake. **Status: substrate landed, surface residual** — `ImageSpawner::spawnCell`/`spawnVersion` and the adapter `"image"` outbox arm (`adapter.cpp:813-837`) exist; no parser/checker/compiler path produces an image spawn (§5.1).                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                | 1 `ActorPid` allocation; capability authorization verified against caller grant. Rebuilt `Manifold` anchored in cache.    | Standalone execution must exit to host C++ `main.cpp` runner to spawn actors.                  |
| **P30** | `apps/common/xanadu/vagent/token.hpp:15–53`, `token.cpp`, `lexer.cpp`, `stdlib/lexer.vagent`, `parser.cpp`, `stdlib/parser.vagent`, `ast.hpp`, `r1_ast.hpp/.cpp`, `stdlib/ast.vagent`, `checker.cpp`, `stdlib/checker.vagent`, `compiler.cpp`, `stdlib/emitter.vagent`                                                                                                                                                                                                                                                                                                                            | Implement `match ... with` and `let Pattern := Expr` syntax, grammar rules, R1 AST kinds, exhaustiveness checking, and lowering to deterministic `#Eq`/`#Branch`/`#Find` decision trees. **Status: landed** — `match … with` and pattern-led `let` parse (`parser.cpp:1474-1522, 1136-1157`), check (`checker.cpp` `checkPattern`) and lower (`compiler.cpp:3413`); arm separators are `;`/newline per §6.1.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                          | 0 runtime bytes; eliminates choice points and trail destruction. Prevents indexing bugs in tree rewrites.                 | Continue using nested `if/then/else` and positional numeric list indexing `node[0]`.           |
| **P36** | `apps/common/xanadu/vagent/parser.cpp:560–615`, `ast.hpp`, `ast_clone.cpp`, `r1_ast.cpp`, `resolve.cpp:763–782`, `checker.cpp:2747–2782`, `decls.cpp:1268–1301, 1979–2000`, `executor.cpp:3030–3090`, `meta.cpp:1270–1360`, `stdlib/checker.vagent`                                                                                                                                                                                                                                                                                                                                               | Implement multi-arm `where =>`, `case =>`, and `default =>` plan declarations. Compile to sequential `d.clause` ranks (`PlanName`, `PlanName$2`..`$M`) in `decls.cpp`. Implement intra-turn arm rollback with `m_arm` and BDI untried-arm reconsideration loop. **Status: landed** — `PlanArm`/`planArms` in `ast.hpp:203,254`, arm parsing `parser.cpp:782-828`, lowering `decls.cpp` `buildPlanArm`/`planArms`, tried-rank reconsideration `executor.cpp:~3344`, `selectClause` `meta.cpp:1283`.                                                                                                                                                                                                                                                                                                                                                                                                                    | 0 runtime bytes; lowers directly to native `d.clause` cells while eliminating ~70% of plan AST boilerplate.               | Developers must continue duplicating full `plan P for G` signatures for every guard.           |
| **P37** | `apps/common/xanadu/vortex/vortex_core.hpp:45–65`, `vortex_core.cpp:52–72`, `vortex_stdlib.hpp:170–190`, `vortex_stdlib.cpp:2650–2695, 2785–2791`, `apps/common/xanadu/vagent/token.hpp`, `parser.cpp:880–915, 1080–1088`, `ast.hpp`, `checker.cpp:1380–1400, 2060–2085`                                                                                                                                                                                                                                                                                                                          | Add orthogonal dimensions `d.left` and `d.right` (`DimRef`), implement 2-degree BST in `VortexStdLib` with stable `mapRoot` container cell, rotation-invariant `+d.step` rank, fuel tracking (`consumeWork()`), reserved keyword `Map`, and subscripting. **Status: landed** — `d.left`/`d.right` dims, `buildMapModule` (`vortex_stdlib.cpp:8167+`), `Map{…}` literal (`parser.cpp:1524-1548`), `map.get/set/has/keys/len` + `Map<K,V>` admission (`checker.cpp:1567-1597`, `mapKeyType`); `import std:map` itself remains checker-refused (module-checking plan).                                                                                                                                                                                                                                                                                                                                                   | 2 dimension allocations (`d.left`, `d.right`); $O(\log N)$ traversal replaces $O(N)$ linear scans.                        | Continue using $O(N)$ association lists `[(K, V)]` or 25-line `if/else if` cascades.           |
| **P38** | `apps/common/xanadu/vagent/token.hpp`, `token.cpp`, `lexer.cpp:267–339`, `ast.hpp`, `ast_clone.cpp`, `r1_ast.hpp/.cpp`, `checker.cpp`, `vortex_stdlib.hpp/.cpp`, `store.hpp`, `enfilade/chronofilade.hpp`                                                                                                                                                                                                                                                                                                                                                                                         | Add `TokenKind::At`, `TokenKind::MicroVersionLiteral` (`@<id>`), `ExprKind::MicroVersionLiteral`, primitive type `MicroVersion`, `spawn image` overloading, and `std:hypertime` module hooking into `Chronofilade` ($O(\log N)$ LCA, depth, jump) and `Store`. **Status: landed except `spawn image` overload** — `MicroVersion` scalar + `@` literals + all `std:hypertime` rows exist (`checker.cpp:807-810,1125-1165`; `compiler.cpp:363-389`; `parser.cpp:1439-1441`); the `spawn image` surface remains the P29 residual (§9.4).                                                                                                                                                                                                                                                                                                                                                                                 | 0 runtime bytes; wraps `MicroversionId` and `Chronofilade` directly. Eliminates stringly-typed hypertime errors.          | Versions remain plain unvalidated strings `Str` without static validation or LCA.              |
| **P39** | `apps/common/xanadu/vagent/checker.cpp`, `compiler.cpp`, `marshal.hpp`, `decls.cpp`, `apps/common/xanadu/vortex/vortex_stdlib.cpp`, `vortex_stdlib.hpp`, `vortex_vm.cpp`, `mesh_value.cpp` (publish *and* `importValue`/`mergeValues` receive side), `p16.cpp`, `publication.cpp`, `lineage.cpp`, `relocation_marks.hpp`, `foreign_op_handle.hpp` (marks-bitmask `constexpr` home); `executor.cpp`/`fragment.cpp`/`meta.cpp`/`bootstrap.cpp` only if the eight hand-rolled mint sites consolidate; conditionally `ast.hpp`/`parser.cpp`/`resolve.cpp` if Cell-valued leaves need a new `ExprKind` | Full-range `Map<K,V>` values: `V` admits every `validateType` type plus inferred-only `Tuple`/`Bottom`, minus deferred agent-handle/`Result` categories; store/read contract — cell-backed `V` stores by root index (reference semantics; V11 exception-list amendment); value slot stores scalar `CellValue` or marked cell index per the emit channel (not the type name); deep-marks discipline — every payload write of cell-backed data carries the `+d.mesh.relocation` mark, with mark-clearing on scalar overwrite; nested structures self-heal via dimension-agnostic promote BFS + `markedRelocationSlots`; session-scope recursive per map instance; checkpoint publish gains the same harvest+restate (`publishValueImpl` harvest+restate *and* P16 inventory widened to the dims-agnostic scan) plus the `importValue`/`mergeValues` receive-side marked-referent discovery + Int64 payload translation. | 0 extra dims; marks are per-slot bits on existing payload cells; storability gated by value-expression lowering coverage. | `V` restricted to scalar `CellValue` + `Cell`; compound values require external serialization. |

______________________________________________________________________

## 11. Refused Alternatives & Negative Evidence

### 11.1 Refused: Arbitrary Host File Writing (`std:io:write_file`)

- **Proposal**: Exposing `std:io:write_file(path, content)` to let VAgent scripts save output
  directly to disk.
- **Reason for Refusal**: Direct disk writes bypass the append-only Merkle ops spool, violate
  cryptographic provenance sealing in `AUTHORSHIP.tsv`, destroy transclusion tracking, and create
  unbounded local execution vulnerabilities in distributed actor swarms. Permanent storage must go
  through `std:zigzag:promote`.

### 11.2 Refused: Cross-Arena Ephemeral `Cell` Transmission in Swarm Messaging

- **Proposal**: Allowing `CompilerCoordinator` to pass raw in-arena `ast_root` and `image_root` cell
  handles across worker actors.
- **Reason for Refusal**: Violates Ruling V1 and `MeshActorRuntime` memory isolation. Each actor
  inhabits an isolated `WorkerContext` with its own `ArenaManifold`. A `Cell` is a local vector
  index that cannot be dereferenced or promoted by a foreign actor. Inter-actor communication must
  exchange immutable `MicroversionId` strings or serialized percept payloads.

### 11.3 Refused: Backtracking `#Choice`/`#Fail` Lowering for Pattern Matching

- **Proposal**: Lowering `match` guards and pattern tests using `#Choice` and `#Fail`.
- **Reason for Refusal**: `#Choice` captures an arena mark on `choiceStack_`. If `#Cut` is not
  executed, choice points leak across returns; subsequent `#Fail` backtracks into the match and
  calls `arena.release(mark)`, destroying all cells minted in the arm body and subsequent
  computation. Deterministic decision trees using `#Eq`, `#Branch` and `#Find` guarantee trail
  safety.

### 11.4 Refused: Sentinel Integer Values in Surface APIs

- **Proposal**: Returning `-1` or `noCell` from `make_cell`, `step`, or `spawn image` to indicate
  errors or missing nodes.
- **Reason for Refusal**: Strictly prohibited by `AGENTS.md` ("No sentinels outside the wire and
  on-disk formats"). All fallible operations return `Result<T, E>` or `Opt<T>`.

### 11.5 Refused: AST Encoding via JSON/Bencode Blobs in Scalar Cells

- **Proposal**: Serializing AST subtrees as JSON strings inside a single scalar cell's text payload
  to avoid minting many ZigZag cells.
- **Reason for Refusal**: Violates Nelsonian hypermedia rules and the R1 AST specification. AST
  nodes must be first-class ZigZag cells connected via orthogonal dimensions (`d.grab`, `d.step`,
  `d.kind`), allowing spatial visualization and cross-document transclusion.

### 11.6 Refused: Cross-Statement Backtracking of Side Effects in Multi-Arm Plans

- **Proposal**: Allowing failure in plan arm 2 to backtrack and undo external side effects (such as
  emitted messages or spawned actors) executed during plan arm 1.
- **Reason for Refusal**: Violates actor turn isolation and Spool-Mesh distributed consensus. Choice
  points are strictly bounded by statement boundaries (`ChoiceDepth` + `Cut` via `bounded()`).
  Intra-turn speculative isolation captures an arm-scoped mark `m_arm = arena.mark()`, releasing
  uncommitted cells and un-staging `+d.outbox` entries on arm failure before advancing to the next
  untried arm. Once an action commits or a turn finishes, side effects are irrevocable.

### 11.7 Refused: Flat C++ `std::unordered_map` Side Table for In-Manifold Maps

- **Proposal**: Implementing `Map<K, V>` using an opaque pointer to a host C++ `std::unordered_map`
  wrapped in a scalar cell.
- **Reason for Refusal**: Violates Nelsonian spatial transparency and persistence invariants. Opaque
  heap pointers cannot be promoted to `Store` ops spools, cannot be visualized in ZigZag views, and
  become invalid upon cross-node transmission or deserialization. Maps must be represented as
  spatial cell topologies over orthogonal dimensions `(d.left, d.right)`, `+d.values`, and
  `+d.step`.

______________________________________________________________________

## 12. Open Questions & Convergence Disposition

| #   | Question                                                                                   | Proposed Resolution                                                                                     | Disposition |
| --- | :----------------------------------------------------------------------------------------- | :------------------------------------------------------------------------------------------------------ | :---------- |
| 1   | How does `std:io:read_file` behave in distributed headless nodes without local filesystem? | Nodes without local filesystem capabilities return `Err(IoError:NotSupported)` or delegate to gateway.  | Accepted    |
| 2   | Should `std:zigzag:promote` accept an explicit `budget` parameter from VAgent?             | Yes, defaulting to the actor's remaining `maxCells` quota to prevent runaway sprawl.                    | Accepted    |
| 3   | Does `spawn image` require root incarnation permissions?                                   | Yes, child actors inherit a sub-grant bounded by the parent's `ActorGrant`.                             | Accepted    |
| 4   | Should `Map` keys support arbitrary composite types (tuples, records)?                     | Initial release supports `Str`, `Int`, `Bool`, and `Cell`; composite key hashing deferred to follow-up. | Accepted    |
| 5   | How does `Map` handle invariance during tree rotations or empty initialization?            | Maps are anchored by a persistent `mapRoot` container cell linking to root key and min key on `d.step`. | Accepted    |
| 6   | Does plan arm failure rollback affect committed external actions?                          | No; uncommitted in-turn cells are rolled back via `m_arm`, but committed actions trigger BDI fault.     | Accepted    |
