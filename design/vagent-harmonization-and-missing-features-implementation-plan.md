# VAgent Harmonization & Missing Features Implementation Plan

> **Superseded in part (4.1).** `Bool`, `true`, `false`, `Opt<T>`, `Some(v)`, `opt?`, `opt!`, `?.`
> and `??` have since been removed from VAgent: success and failure are the only truth, and a place
> initialised to `none` may be empty. Read the Option and Boolean-tier material below as history;
> see [the goal-directed truth plan](vagent-goal-directed-truth.md).

**Companion Documents**:

- `design/vagent-metacircular-missing-features.md` (Proposals P26–P30, P36–P39)
- `design/vagent-language-harmonization.md` (Proposals P31–P35)
- `design/vagent-metacircular-compiler-implementation.md` (Metacircular Pipeline Foundation)
- `design/vagent-metaprogramming.md` (V10 Substrate Architecture)
- `design/vagent-stdlib-refactoring-plan.md` — converged stdlib decisions; its **Appendix A is the
  canonical vocabulary contract** for builtin/operator names (and §9.1 rules the `?` sigils retained
  — any `?`-removal proposal is SUPERSEDED)

______________________________________________________________________

## 1. Scope, Architectural Mandates & System Invariants

This document establishes the authoritative, phased engineering plan to implement the complete suite
of fourteen numbered proposals (**P26 through P39**) spanning the VAgent metacircular runtime,
language harmonization, BDI execution model, Nelsonian hypertime substrate, and standard library.

Executing this plan transitions VAgent from a hybrid system dependent on C++ lowering passes into a
fully self-hosting, sovereign hypermedia language operating natively within Nelsonian ZigZag
manifolds.

```mermaid
flowchart TD
  subgraph Phase1["Phase 1: Engine Core & Substrate (C++23)"]
    P26["P26: Epistemic Ingestion (std:io, std:env)"]
    P27["P27: ZigZag Primitives (make_cell, promote)"]
    P37sub["P37: 2-Degree BST on d.left & d.right"]
    P38sub["P38: std:hypertime & Chronofilade Substrate"]
  end

  subgraph Phase2["Phase 2: Frontend Syntax & Grammar"]
    P33["P33: Lexical Disambiguation of ?, ?., ??, scan with"]
    P34["P34: 4-Tier Operators & Banish ;"]
    P35["P35: Delimiter Orthogonality ((...), [...], {...})"]
    P30fe["P30: Pattern Matching (match ... with, let ... else)"]
    P36fe["P36: Multi-Arm Plans (where, case, default)"]
    P37fe["P37: Map Syntax (Map { ... }, map[k]?)"]
    P38fe["P38: MicroVersion Literals (@<id>) & Types"]
  end

  subgraph Phase3["Phase 3: Semantics, Type Checking & Indexing"]
    subgraph P31sub["Sub-Phase 3.1: Types, Collections & Options"]
      P31["P31: 1-Based Indexing Everywhere ([1, N])"]
      P32["P32: Canonical Opt<T> & Safe Navigation (?., ??)"]
      P37sem["P37/P39: Map<K, V> Checking & Full-Range Values"]
      P38sem["P38: MicroVersion Type Checking & LCA Typing"]
    end
    subgraph P32sub["Sub-Phase 3.2: Patterns & Declarations"]
      P30sem["P30: Pattern Typing & Exhaustiveness (E310, E313)"]
      P36sem["P36: Plan Scoping & Goal Pattern Typing (E315)"]
    end
    P31sub --> P32sub
  end

  subgraph Phase4["Phase 4: Runtime Lowering & Intention Scheduling"]
    P30low["P30: Deterministic Eq/Branch Trees"]
    P36low["P36: vm.cut + m_arm Rollback & bodyName Consistency"]
    P37low["P37/P39: Map Subscripting, Marks & Fuel"]
    P29["P29/P38: Dynamic Image Spawning (spawn image Cell|MicroVersion)"]
    P38low["P38: Hypertime Chronofilade & Store Lowering"]
  end

  subgraph Phase5["Phase 5: Metacircular Pipeline & Stdlib Migration"]
    P51["Sub-Phase 5.1: Compiler Passes (lexer..decls.vagent)"]
    P52["Sub-Phase 5.2: StagedCompiler (compiler.vagent)"]
    P53["Sub-Phase 5.3: Runtime Modules (mind, arbitration.vagent)"]
    P54["Sub-Phase 5.4: Swarm Coordinator (coordinator.vagent)"]
    P51 --> P52 --> P53 --> P54
  end

  subgraph Phase6["Phase 6: Testing & Quine Validation"]
    UnitTests["C++ & VAgent Test Battery"]
    QuineTest["Metacircular Quine: Graph Isomorphism & Fixpoint I2 == I3"]
  end

  Phase1 --> Phase2
  Phase2 --> Phase3
  Phase3 --> Phase4
  Phase4 --> Phase5
  Phase5 --> Phase6
```

### 1.1 Non-Negotiable System Invariants

Every phase of this implementation plan strictly adheres to five fundamental invariants:

1. **Nelsonian Persistence Invariant**: VAgent exposes **zero arbitrary host filesystem write
   primitives**. Programs can ingest source text via ephemeral read-only streams
   (`std:io:read_file`, `std:io:read_stdin`), capped at 64 MiB and deducting fuel via
   `core_.arena().consumeWork()`. The single and exclusive path to permanent storage is **Arena
   Promotion** (`std:zigzag:promote`) into an OSMIC append-only Merkle ops spool. Promotion must
   traverse dimension roots via `extraRoots` to prevent link stripping and must advance hypertime
   via `boundStore_->repointCurrentVersion()`.

1. **Strict 2-Degree Manifold Topology**: Every dimension in ZigZag is a 2-regular graph with
   reciprocal links ($A \\xrightarrow{+D} B \\iff B \\xrightarrow{-D} A$). Tree-backed maps use
   **two orthogonal branching dimensions** (`d.left` and `d.right`) anchored by a persistent
   `mapRoot` container cell. Tree rotations modify only branch pointers; the symmetric in-order
   traversal rank on `+d.step` is strictly rotation-invariant ($\\text{InOrder}(R(T)) \\equiv
   \\text{InOrder}(T)$), guaranteeing that active sequential iterators are never disturbed by tree
   rebalancing.

1. **Spool-Mesh Actor Isolation & Turn Atomicity**: Actors inhabit isolated `WorkerContext`
   instances with independent `ArenaManifold` heaps. No raw `CellRef` pointers are transmitted
   across actors; distributed swarm workers exchange immutable `MicroVersion` identities (e.g.
   `@2a4`) — a `Cell` or a typed `MicroVersion` value (literal `@<id>`, produced by
   `std:hypertime:parse`, or received via `tell`), never a raw string. Dynamic image spawning
   (`spawn image`) accepts both in-arena `Cell` and typed `MicroVersion`. Intra-turn plan arm
   speculation runs each arm attempt on a **fresh cursor** (`std::nullopt`, letting `runFragment`
   spawn one — the `selectClause` guard precedent at `meta.cpp:1341`), captures an arm-scoped mark
   `m_arm = arena.mark()` and choice depth `cp_arm = vm.choiceStack().size()`, and on *every* arm
   exit executes `vm.cut(cp_arm)` before `arena.discard(m_arm)` (success) or `arena.release(m_arm)`
   (failure). This prevents VM choice stack / trail desynchronization — including cascades that
   would consume choice points below `cp_arm` — while un-staging speculative `+d.outbox` entries.

1. **Universal 1-Based Indexing & Delimiter Orthogonality**: All user-facing sequences (strings,
   lists, grids) use 1-based indexing ($[1, N]$), with $N+1$ designating the append point and
   literal index 0 statically rejected via `E101`. Delimiters are orthogonally partitioned: `(...)`
   for fixed-arity tuples, `[...]` for dynamic lists (with `...` spread), and `{...}` for named
   records and event payloads.

1. **Vortex Stdlib Image Parity**: VAgent consumes the Vortex standard library exclusively through
   registered `std:*` module operations and is agnostic to how the library materialized — C++
   `bootstrap()`, a grafted prebuilt OSMIC store image (`StdlibMode::Image` / `ImageThenCpp`,
   `assets/vortex-stdlib`, `stdlib_image.{hpp,cpp}`, `ensureStdlib`/`graftImage`/`rebindInstance`),
   or `StdlibMode::Cpp`. An arena carrying a `stdlib.image` record must present the complete
   dimension manifest the image's ops reference (including non-genesis dims such as `d.params`,
   minted lazily by `persistRoutineBinding` at `vortex_stdlib.cpp:1700`): graft installs the
   manifest via `d.dims`, and `rebindInstance` (`vortex_stdlib.cpp:2127`) must never execute against
   an incomplete manifest — missing dims are minted or the rebind refuses cleanly. All vagent test
   and CLI paths must pass under every `StdlibMode`.

______________________________________________________________________

## 2. Phase 1: Engine Core & Substrate Extensions (C++23 Infrastructure)

**Objective**: Equip the underlying C++23 engine with epistemic ingestion, missing manifold
primitives, 2-degree orthogonal tree dimensions, and the hypertime substrate bridging to
`Chronofilade`.

> **Implementation status (re-baselined at `0a9369ff`)**: Tracks 1A–1D are **LANDED** —
> `std:env`/`std:io` (`vortex_stdlib.cpp:7302–7426`), `std:zigzag` primitives
> (`vortex_stdlib.cpp:7225–7300`, decls `vortex_stdlib.hpp:347–353`), mutable `boundStore_`/
> `cliArgs_` (`vortex_stdlib.hpp:645–646`), `zzCloneToChain` rank-tail appends
> (`vortex_stdlib.cpp:6366–6382`), `zzPromote` `extraRoots`+`repointCurrentVersion`
> (`vortex_stdlib.cpp:7267–7300`), `std:map` BST (`vortex_stdlib.cpp:3677–3856`, module
> `7429–7497`), `std:hypertime` (`vortex_stdlib.cpp:7499–7727`), and `d.left`/`d.right`
> (`vortex_core.hpp:58–59`, minted `vortex_core.cpp:73–74`, registered `lineage.hpp:51–52`). Track
> 1E (Vortex stdlib image parity, Invariant 5) is **LANDED** — `d.params` rebind resolved via
> signature-edge/`graftDimension` (`vortex_stdlib.cpp:2239–2264`, `d83f8eba`), mode-agnostic access
> audited clean, all three `StdlibMode`s covered by `vagent_stdlib_image_test.cpp`. The deliverables
> below are retained as the specification of record; **LANDED** marks verify work, and residual
> hardening items are enumerated explicitly. Signature note: the landed C++ API uses sentinel-free
> `std::optional` returns (`zzMakeCell`, `zzTextOf`, `zzPromote(root, std::optional<std::size_t>)`);
> the `Result<T, E>` notation below denotes the surface-level typed-error contract and maps onto
> `std::optional<T>` at the C++ boundary — typed `ZigzagError`/`IoError` variants remain an optional
> refinement, not a blocker.

### 2.1 Track 1A: Epistemic Ingestion & Host Environment Substrate (P26) — LANDED

#### Target Files (Track 1A)

- `apps/common/xanadu/vortex/vortex_stdlib.hpp:355–367, 646` (landed: `setArgs`/`args`/
  `envArgs`/`envGetVar`, `cliArgs_`)
- `apps/common/xanadu/vortex/vortex_stdlib.cpp:7302–7426` (landed: `buildEnvModule`/`buildIoModule`)
- `apps/vagent/main.cpp:137, 206` (landed: `setArgs` wiring)

#### Deliverables (Track 1A)

1. **LANDED**: `std::vector<std::string> cliArgs_` member and `setArgs`/`args()`/`envArgs()`/
   `envGetVar()` (`std:env:args`, `std:env:get_var`) in `vortex_stdlib.hpp:355–361`;
   `buildEnvModule`/`buildIoModule` registered in `moduleBuilders_` (`vortex_stdlib.hpp:623`).
1. **LANDED**: `std:io:read_file`/`read_stdin` capped at 64 MiB — whole-file `consumeWork` for
   `read_file`, per-chunk for `read_stdin` (`vortex_stdlib.cpp:7345–7386`), `print`/`eprint`
   (`7391–7426`). Residual hardening: state explicitly that ingest is bounded by the actor's
   configured scratch quota — refuse when the arena's remaining cell/work budget cannot hold the
   payload — and that the host-side 64 MiB buffer is freed on return while the cell-side text is
   subject to normal arena reclamation.
1. **LANDED**: no `write_file` primitive exists in `VortexStdLib`; arbitrary host disk writing is
   strictly prohibited (verify-only).
1. **LANDED**: positional CLI arguments forwarded via `stdlib.setArgs(argv)`
   (`apps/vagent/main.cpp:137, 206`).

### 2.2 Track 1B: First-Class ZigZag & Manifold Structural Primitives (P27) — LANDED

#### Target Files (Track 1B)

- `apps/common/xanadu/vortex/vortex_stdlib.hpp:347–353, 645` (landed: `zz*` decls, mutable
  `boundStore_`)
- `apps/common/xanadu/vortex/vortex_stdlib.cpp:7225–7300` (landed: `zz*` impls, `zzPromote`)
- `apps/common/xanadu/vortex/vortex_core.hpp:35–60` (landed: `SystemDimensions`)

#### Deliverables (Track 1B)

1. **LANDED**: mutable `xanadu::Store *boundStore_` with `setBoundStore`/`boundStore()` accessors
   (`vortex_stdlib.hpp:254–258, 645`).
1. **LANDED**: `std:zigzag` primitives `zzMakeCell`/`zzTextOf`/`zzSetText`/`zzSetValue`/
   `zzResolveDim`/`zzPromote(root, std::optional<std::size_t> maxOps)` returning `std::optional`
   (`vortex_stdlib.hpp:347–353`, impls `7225–7300`). **LANDED**: the capability story is now
   explicit — `ActorGrant::mayPromote` (`mesh_actor.hpp`) gates image-spawn promotes at three
   `image_spawn.cpp` sites, reconciled with `immutable`'s redispatch-only requirement; the stdlib
   `zzPromote` path has no dead `grant.immutable` check (real quota stays
   `PromotionBudget::maxOps`).
1. **LANDED**: `zzPromote` passes `extraRoots` = `d.dims` head + `shadowOrder()` + relocation
   targets and calls `boundStore_->repointCurrentVersion(promoted->version)`. Residual **LANDED**:
   `zzPromote` now appends `harvestRelocationTargetsFor(arena, root)` to `extraRoots`
   (`vortex_stdlib.cpp` ~:7743) — marked Int64 payloads naming ephemeral referents (incl. `Cell` map
   keys via `refCell()` marks and `var.slot` holders carrying the `d.mesh.relocation`→`"cell"`
   manifest) become promote roots through the same discovery walk promote runs; the POS-link chase
   still seeds the marker cell itself. Scoped `For` is deliberate (arena-wide sweeps pull
   stdlib-internal refCells into unrelated publishes — `MeshActorResumeTest` regression); the
   `wholeSpace` image-grade option is exercised by `seedProgramImage`'s arena-wide
   `harvestRelocationTargets`.
1. **LANDED**: `zzCloneToChain` appends via `rankTail` on both `d.clone` and `d.spin`
   (`vortex_stdlib.cpp:6366–6382`).

### 2.3 Track 1C: Orthogonal Tree Dimensions & 2-Degree BST Substrate (P37, P39) — PARTIALLY LANDED

#### Target Files (Track 1C)

- `apps/common/xanadu/vortex/vortex_core.hpp:35–60` (landed: `SystemDimensions` + `left`/`right`)
- `apps/common/xanadu/vortex/vortex_core.cpp:32–75` (landed: `initGenesis` mints `d.left`/`d.right`
  at `:73–74`)
- `apps/common/xanadu/vagent/lineage.hpp:46–53` (landed: `"d.left"`/`"d.right"` at `:51–52`)
- `apps/common/xanadu/vortex/vortex_stdlib.hpp:369–398` (landed: `std:map` decls)
- `apps/common/xanadu/vortex/vortex_stdlib.cpp:3677–3856, 7429–7497` (landed: BST impl + module)

#### Deliverables (Track 1C)

1. **LANDED**: `DimRef left`/`right` in `SystemDimensions` (`vortex_core.hpp:58–59`), minted in
   `initGenesis` (`vortex_core.cpp:73–74`), registered in `kGenesisDimensionNames`
   (`lineage.hpp:51–52`).
1. **LANDED**: module `std:map` registered in `moduleBuilders_` (`vortex_stdlib.hpp:623–626`)
   exporting `create`/`set`/`get`/`has`/`keys`/`len` (`buildMapModule`,
   `vortex_stdlib.cpp:7429–7497`).
1. **LANDED**: `createMap()` mints container cell `mapRoot` with text `"map"`
   (`vortex_stdlib.cpp:3677`).
1. **LANDED**: type-aware `CellValue` key operations — `mapSet`/`mapGet`/`mapHas`/`mapKeyCell`
   descend `d.left`/`d.right` with `compareCellValues` (`vortex_stdlib.cpp:99–139, 3679–3856`),
   lexicographical `Str`, numeric `Int64`, `Bool`; `+d.step` splicing with predecessor/successor
   tracking and minimum-key anchor via `mapRoot`. (`CellValue` has no `Cell` alternative,
   `vortex_core.hpp:30` — `Cell` payloads ride the int64 slot channel with relocation marks, spec'd
   below.)
1. **RESIDUAL — key/value-type reconciliation**: **surface harmonization** — `Cell` is the one
   surface type for cell references (it maps to the internal `zigzag::CellRef`/int64 payload;
   `CellRef` is *not* a surface type name and survives only as the C++ identifier). `std:meta` and
   `std:zigzag` therefore share one cell type by construction — `std:meta`'s verbs already
   produce/consume `Cell`, and §10.4's `std:zigzag` signatures are amended to `Cell` in this change
   (`agent-language.md` §10.4 and `vagent-metacircular-missing-features.md`'s zigzag signature
   surfaces; `CellRef` remains only the C++-internal `zigzag::CellRef` name — see Track 4C item 6).
   The landed checker admits `{Str, Int, Cell, CellRef, MicroVersion, Bool}` keys
   (`checker.cpp:2520–2526`), wider than spec — canonical set is `K ∈ {Str, Int, Bool, Cell}`:
   `Bool` orders correctly under `compareCellValues`; `Cell` keys were *already admitted* — what
   they lack is mark-minting so they persist (below); `MicroVersion` and the dead `CellRef`
   allowlist string are **rejected** — `MicroVersion` values are stringly-typed at the VM boundary
   and order lexicographically, inverting OSMIC names (`@2a10` vs `@2a4`). Narrow `checker.cpp`
   accordingly — the canonical set is enforced both at `Map<K,V>` literal formation and for `Map`
   types arriving through `validateType` annotations (`checker.cpp:753–773`), not only the literal
   path. `Cell`-payload persistence is currently incomplete:
   - **No new type is needed** — `Cell` is already whitelisted (`checker.cpp:754–757`), already
     annotatable, and produced pervasively by `std:meta` verbs; `std:zigzag`'s amended §10.4
     signatures return `Cell` (`make_cell`, `resolve_dim`). The only checker work is the
     `std:zigzag` import allowlist + qualifier-keyed signature table (Track 4C item 6) plus
     `CellValue`/`ZigzagError`/`Result<T,E>` admission — no `CellRef` whitelist entry, no subtype
     rule.
   - **Boundary discrimination is channel-directed at lowering, not runtime** — `CellValue`
     (`vortex_core.hpp:30`) has no `Cell` alternative and `#MAP_SET` args are `CellValue`
     (`vortex_stdlib.cpp:3074–3082`); "ride the int64 slot channel" names the payload convention
     `Int` keys already share, not the trigger. Specify: `std:map:set` gains a `marks: Int` operand
     — bit 0 marks the key slot, bit 1 marks the value slot — and Track 4C's lowering sets each bit
     iff that slot's lowering yields a cell index (bit 0 per `K`'s channel — `Cell` today; bit 1 per
     `V`'s channel per the P39 emit-channel rule below), minting `refCell()` relocation marks on the
     stored slot cells. Read ops (`get`/`has`/`keys`) need no variant: stored payloads restate in
     place (below). The `+d.mesh.relocation` mark *link* (`relocation_marks.hpp:80–86`) remains the
     runtime discriminator — integer shape alone does not declare a reference (`:43–44`). Marks are
     a property of the *storing slot*, not of the `Cell` value: handles copied out (`map.get`,
     `keys`, `make_cell`, `tell`) are plain int64 indices needing no mark; only stored slot cells
     (map key/value cells, image roots harvested via `extraRoots`) carry them, and re-storing a
     `Cell` into a marked slot re-mints the mark. Provenance is lowering-only — `import std:map` is
     rejected by the allowlist (`checker.cpp:3474–3476` admits only
     `std:agent`/`std:goal`/`std:meta`), so no user-facing `std:map.set` signature exists to change.
     (Rejected alternatives: a `CellValue` `Cell` variant — wider blast radius; `*_ref` op siblings
     — cannot express the four K×V combinations without an op family.)
   - **Full-range values (P39)** — `V` admits every type `validateType` accepts
     (`checker.cpp:754–757` + `List`/`Opt`/`Map` + user `Record`/`Event` decls) **plus inferred-only
     `Tuple`/`Bottom`** (`checker.cpp:2494`,`:2948`/`:2964`, `<bottom>` at `:73` — `Map<Str, Tuple>`
     is only ever inferred via literals, never annotated), minus deferred categories below. The
     value slot stores whatever payload the lowering emitted: a scalar `CellValue` for
     scalar-channel values (`marks` bit 1 clear), or a **cell index** for cell-index-channel values
     (`marks` bit 1 set). Bit semantics generalize: a bit records "this slot's payload is a cell
     index needing restatement", not "the type is `Cell`" — `Cell` is simply the base case. The
     discriminator is the value's **emit channel** — not its type name and not even its static type
     alone. `scalarType` (`compiler.cpp:45–57`) covers only seven landed cases
     (`List<Cell>`→`CellList`, `Int`/`Float`/`Str`/`Bool`, `"()"`→`Unit`, `Cell`) and returns
     `nullopt` for the rest; the landed channel convention proves the point — `()`/`Unit` emits an
     *empty-string payload* (`compiler.cpp:1653–1654`, binding check `:381–383`), and
     `Duration`/`Time` classify scalar beside the big four (`executor.cpp:706–708`
     `refTypedResult`), so all three store **plain**. Cell-index channel today: `Cell` ref-boxes
     (`compiler.cpp:387–392`), `CellList` heads, `Record` literals (`compiler.cpp:1826–1833` →
     `CellValue{int64(recordCell)}` via `marshalTermExpr`), `code"…"` fragment heads
     (`compiler.cpp:931–935`). Channels can also be *value-dependent*: `Opt<V>` *map values* encode
     as Track 3B's functor-term cells — uniformly cell-index, non-transitioning — but genuinely
     payload-kind-varying encodings exist (inferred-only `Bottom`-typed results carry whatever
     channel the produced payload has, and the landed var-slot `Opt` fragment-result convention
     stores `none` as scalar `0` vs `Some(ref)` as a marked ref, `storeVarRef`/`storeVar`,
     `executor.cpp:663–691`, `:625–654`), so the marks operand is computed per-store from the actual
     payload kind, and the scalar store clears any prior mark (the `executor.cpp:631–639` idiom).
     Nested structures compose for free: the promote BFS iterates `dimensionsOf` — *all* dims,
     pos+neg (`arena_manifold.cpp:1844–1866`) — so link-encoded interiors (`+d.step` ranks,
     `+d.name` fields, `+d.marshal`, inner-map `d.left`/`d.right`/`d.values`) promote wholesale with
     edges remapped and need **no** marks; a nested `Map`'s root is itself a cell index stored
     marked, and its own slot marks are found by the same dimension-agnostic `markedRelocationSlots`
     scan — recursion is automatic.
   - **Deep-marks discipline** — the one real requirement: *any payload slot holding an
     **ephemeral** cell index carries the relocation mark* (persistent referents store the same
     int64 unmarked — the mint-gate below), generalized from map slots to every payload write of
     cell-backed-typed data. Write paths: `std:map:set` (the `marks` operand, below);
     `marshalTermExpr` Cell-valued term/record leaves — gated on a cell-valued leaf form existing at
     all: the marshal is static (literals + nested terms/records only, `compiler.cpp:836–838`), so
     the leaf-marking deliverable lands with whichever Track-4C item introduces cell-valued literal
     leaves, at which point `marshalTermExpr`'s signature gains the leaf emit-channel or callers
     post-mark the marshaled payload (`decls.cpp:367`/`compiler.cpp:839` callers ripple); the same
     trigger activates the latent position-payload paths — `factValue` returns cell positions
     verbatim into `bindingCell`'s unmarked `makeScalarCell` writes
     (`meta.cpp:1013–1034`/`:1178–1194`), so when cell-valued leaves land, sweep
     `factValue`/`bindingCell`/host-step arg paths for position payloads; the Track-4C-pending
     `List`/`Opt`/`Tuple` construction lowerings (payload-encoded cell elements marked; link-encoded
     elements free); the `writeValue`-family payload setters (`std:zigzag:set_value` → `zzSetValue`
     → `writeValue`, `vortex_stdlib.cpp:2998–3004`/`:7243–7248`), the `VortexCore` payload-write API
     (`writeValue`/`insert`/`append`/`splice`/`newCell`, `vortex_core.cpp:200–305` — the API is
     channel-blind; marks are applied by the *writing call site*, the `storeVar` precedent),
     `OpcodeKind::FieldSet` owner-field writes (`vortex_vm.cpp:895–925`), and list `valueCell`
     payload cells (`pushBack`/`createList`, `vortex_stdlib.cpp:3606–3641`, `:3926–3930`). Channel
     delivery differs per site: `std:map:set` carries the explicit `marks` operand; `FieldSet`/list
     constructors read the field/element type statically; the channel-blind `writeValue`-family
     setters take a marks operand or post-mark at the stdlib boundary — each site's source is named
     at implementation. The `storeVarRef`/`storeVar` var.slot pair (`executor.cpp:662–686`,
     `:625–654`) is the landed precedent implementing *both* halves — `storeVarRef` marks ref
     payloads (`:675–680`), `storeVar` unlinks stale marks on scalar overwrite (`:631–639`, with the
     corruption rationale spelled out). `std:meta.set_values`/`set_var` are **link-encoded**
     (`MetaRuntime::setValues`/`setVar` re-link whole cells on `+d.values`, `meta.cpp:3028–3044`) —
     exempt, like link-encoded interiors. Read side unchanged — marks live on stored slots and
     restate in place. Direct-link values remain rejected — `link` displaces
     (`arena_manifold.cpp:1405–1435`). On `mapSet`'s update path the marks operand is applied to the
     rewritten value slot — `writeValue` (`vortex_stdlib.cpp:3742–3748`) and the fresh-link
     `valueCell` arm (`:3745–3748`) both take the marks — and likewise every
     `valueCell(val)`/`keyCell` payload site on the three insert arms (root-empty `:3726–3727`,
     left-descent `:3766–3767`, right-descent `:3797–3798`); mint the mark only when the slot's
     `+d.mesh.relocation` POS is unmarked (the `linked()` guard idiom, `executor.cpp:678–680`) —
     `markCellRelocation` is *not* idempotent: re-marking mints a fresh `"cell"` marker and `link`
     displacement orphans the old one (`relocation_marks.hpp:68–77`,
     `arena_manifold.cpp:1405–1435`). The converse also holds: a payload write replacing a
     cell-index payload with a scalar unlinks the slot's `+d.mesh.relocation` POS (the
     `executor.cpp:635–639` idiom) — otherwise the stale mark harvests a plain `Int64` as a bogus
     referent; map `V`'s type is fixed per instance but payload-kind-varying encodings
     (`Bottom`-typed results, the var-slot `Opt` fragment-result convention) can still transition
     marked↔scalar per store, so the clearing half is required, not optional — `writeValue`-family
     setters must state it. The deep-marks rule rejects nothing by itself; admission is governed by
     the deferred list — `Map<Str, Agent>`-style annotations fail at `Map<K,V>` formation with a
     diagnostic naming the deferred category, enforced at *both* formation sites: `validateType`'s
     `Map` arm (`checker.cpp:761–772`) and literal inference (`checker.cpp:2519–2528`, whose `K`
     allow-list still carries the `CellRef` surface-name leak to remove). All *new* mark minting
     routes through `markCellRelocation`/`refCell` under the `linked()` guard; the hand-rolled mint
     shape already exists at eight sites — `executor.cpp:677–680`/`:1949–1953`,
     `fragment.cpp:98–99`, `meta.cpp:1729–1730`/`:1737–1738`/ `:1790–1791`/`:3771–3772`,
     `bootstrap.cpp:176–177` — which may consolidate onto the helpers (registered below). The
     `marks` bitmask bits are cross-TU protocol constants — a named `constexpr` beside
     `cellRelocationDimension` (`foreign_op_handle.hpp:24–25`) is their home. Communicated rule:
     *scalar payloads store plain; cell-index payloads store marked.*
   - **Store/read contract (P39)** — cell-backed `V` stores **by root index**: reference semantics,
     the `Cell` contract extended to every cell-index-channel type. `m[k] := v` stores `v`'s own
     root; fetched handles (`map[k]`, `map.get(k)?`, `for (k,v)` bindings) alias the stored
     structure until the slot is overwritten — a later `m[k] :=` detaches prior aliases for that
     slot only. This amends V11's "values are copied when stored — except `Cell`"
     (`agent-language.md:256–261`, `:1483–1484`, cost `:3476`): the exception becomes
     *cell-index-channel values*, carried into the §8.7/§5.9/§10.5 doc-sync and the §9
     refused-alternative entry below. Copy-on-store was rejected — it would need a deep manifold
     clone (new mechanism, O(size) per store) for no gain the marks design doesn't already give; the
     stored structure promotes once and aliases share it. `==`/`!=` on cell-backed `V` is root-index
     identity — the `Cell` contract — *and* a handle copied out before `promote` (`let v := m[k]`,
     `keys()`, `for`-bindings) is a plain int64 index that goes stale while the stored slot
     restates: `v == m[k]` can flip false across a promote boundary for the same logical value. Read
     paths must agree on handle shape: `map.get`'s `Opt<V>` materialization yields the *structure
     root* for cell-backed `V` — the same handle `map[k]` yields — not a ref-box payload, so
     `map[k]` and `map.get(k)?` cannot diverge.
   - **Consumer coverage (P39)** — the deep-marks invariant holds only if *every* promote/publish
     consumer harvests + restates: `zzPromote` (the sweep below), the spawn-image lifecycle (Track
     4D item 2), and the actor checkpoint publish. `publishValueImpl`'s `promote`
     (`mesh_value.cpp:169–170`, `extraRoots` defaulting empty at `arena_manifold.hpp:956–958`) is
     followed by `sealLocalSpool` (`mesh_value.cpp:230`; `publication.cpp:586`,`:689`) with no
     restatement, and the P16 ceremony's marked-cell inventory walks `+d.refs` chains only
     (`p16.cpp:156–196`) — blind to marks on `+d.values`-hung map `valueCell`s, term leaves, and
     element payloads. The fix routes through the consumer-agnostic piece already homed in
     `relocation_marks.hpp`: `publishValueImpl` gains the `markedRelocationSlots`→`extraRoots`
     harvest plus the twin-map `setValue` restate (the `exportImageToStore` pattern) covering
     Int64-kind marks, *and* the P16 inventory widens from `+d.refs` chains to the dims-agnostic
     scan (O(arena cells) — the checkpoint's promote already pays that order) covering the re-kind
     path — each consumer needs its own fix. The receive side needs the same treatment:
     `importValue`/`mergeValues` (`mesh_value.cpp:389–548`, live via `mesh_host.cpp:519`) is a
     promote consumer the enumeration must not miss — its BFS discovers referents only through
     OpHandle handles (`:399–406`) and edge pos/neg (`:407–414`), so an Int64-kind marked slot's
     referent (reachable *only* through its scalar payload — the reason marks exist) is never minted
     into `local`, while non-OpHandle payloads copy `valueBits` verbatim (`:484–495`, `:493`) — a
     source-arena position that names nothing in the destination. Only OpHandle-kind marks get
     re-constructed (`:497–505`). The fix mirrors the publish side: a source-side marked-slot
     discovery equivalent to `markedRelocationSlots` — a `Manifold`-level overload or local scan,
     since the helper is `ArenaManifold`-only (`relocation_marks.hpp:90`) while `importValue`'s
     source is a `Manifold` (`mesh_value.cpp:394`) — pulls marked referents into `order` *and*
     `frontier` (an unexpanded referent leaves its own edges unwalked, and the link pass silently
     skips edges to unminted cells, `mesh_value.cpp:508`), and Int64 payloads translate through
     `local` in a post-mint pass mirroring the OpHandle arm (`:497–505` — in-pass translation at
     `:493` fails for forward references since `local` fills progressively). `mergeValues`' own
     `promote` call (`:541`, default-empty `extraRoots`) likewise gains the
     `markedRelocationSlots`→`extraRoots` harvest + twin-map restate `publishValueImpl` gets —
     promote's BFS is equally blind to payload-only referents. (Alternative: publish marks as
     OpHandle-kind so `:497–505` covers them — but that changes the published format and still
     leaves non-P16 Int64 marks needing the same discovery fix.) Without this, a checkpointed arena
     holding cell-backed `V` promotes the marked slot verbatim and drops its referent — the
     corruption class §9 refuses, with the slot correctly marked (the receive-side vector is a
     *marked* slot whose referent import drops, distinct from §9 item 7's unmarked-payload vector).
     The same enumeration must reconcile `regenesisCycle`'s *existing* harvest loop
     (`lineage.cpp:441–467`), which diverges twice: it skips `!isEphemeral(slot)` marked slots
     (`:457`), silently disabling the durable restate for the routine post-promote write — a
     `valueCell`, record member, or meta payload that survived `promote` (persistent) now holds a
     fresh ephemeral referent whose target never enters `durable`, `restate` finds
     `twinOf(target)==noCell` and skips, and `commitStateSide` grants `Clears` but never `Values`
     (`lineage.cpp:473–475`, `arena_manifold.hpp:278–282`) so the restate `setValue` is the only
     durable channel — the payload silently reverts. And its `d.ref`/`d.refFor` NEG-edge recipe
     exclusion (`:454–462`) is load-bearing — genesis replay re-mints recipe referents — yet absent
     from `harvestRelocationTargets` (`relocation_marks.hpp:106–114`, target-keyed only), so naive
     unification is wrong. The unified harvest is therefore *target-keyed,
     slot-ephemerality-agnostic, recipe-filtered*: `regenesisCycle` drops the `!isEphemeral(slot)`
     check while keeping the recipe exclusion (inline or as a parameter on the shared sweep), and
     `restateRefSlots`'s marked-slot tail (`lineage.cpp:186`) already covers persistent slots once
     twins exist — no restate change needed there.
   - **Deferred V categories** — agent-runtime handle types (`Agent`, `Space`, `Intention`, `Timer`,
     `Event`): mechanically cell-index storable but semantically deferred pending a residency review
     (are runtime handles promotable/meaningful across image boundaries?). The deferred `Event` is
     the builtin supertype (`agent-language.md:1478`) — user-declared event *types* remain admitted
     data. `Result<T,E>` where it is return-type-only — the checker keeps `Result` out of value
     position once Track 4C item 6 admits the type name. `MicroVersion` fits either encoding —
     persistent referents need no marks (`isEphemeral` gate), scalar-channel encodings store plain.
     Everything else is admitted: checker-side now, storability gated by the value expression's
     lowering yielding a cell index — landed today for `Cell`, `CellList`, `Record` literals
     (`marshalTermExpr`), and `code"…"` fragments; `List`/`Tuple`/`Opt`/`Map` literal lowerings are
     Track-4C pending (`preflight` `default:` refusals, `compiler.cpp:2000–2002`, emit `:3045–3047`)
     and gate real usage of those `V` types, not the mechanism. `Bottom`-typed results carry
     whatever channel the produced payload has — `#FIND` yields the member's *render*
     (`vortex_vm.cpp:886`), a cell index only for cell-content members.
   - **Restatement sweep**: `harvestRelocationTargets` promotes referents but nothing restates
     marked slots' `Int64` payloads — `zzPromote` (`vortex_stdlib.cpp:7267–7300`) lacks the twin-map
     \+ `setValue` restate that `exportImageToStore` (`:6846–6857`) and `restateRefSlots`
     (`lineage.cpp:184–186`) perform; without it, `ephemeralBit` (`manifold.hpp:154`) makes stale
     payloads miss deterministically after reload. Add the P16 twin-restatement sweep to the promote
     path (home: `relocation_marks.hpp`, already linked by both `lineage.cpp` and
     `vortex_stdlib.cpp`) — the sweep is dimension-agnostic over *all* marked slots, so key and
     value marks are covered by the same pass.
   - **Sweep ordering**: the restatement pass must be the *generic marked-slot tail* —
     `restateRefSlots` early-returns without vagent dims (`lineage.cpp:149–152`), so the sweep home
     (`relocation_marks.hpp`) needs a dims-agnostic entry point — and `repointCurrentVersion` must
     run *after* the restates (`zzPromote` currently repoints at `:7298` before them).
   - **`Cell`-key ordering is single-generation** — key payloads are the BST sort key
     (`compareCellValues` numeric on the int64 slot, `vortex_stdlib.cpp:105–110`), and restatement
     rewrites them to promotion positions: `promote` mints in BFS discovery order
     (`arena_manifold.cpp:1808–1916`) with referents entering via `extraRoots` in slot-scan order
     (`relocation_marks.hpp:95`), so the restated order can invert the ephemeral-index order the
     persisted `d.left`/`d.right` shape encodes → post-promote (in-session) and post-reload lookups
     on `K=Cell` maps can miss while `+d.step` rank-walk iteration still works (masking the
     corruption). Phase-1 contract: **`Map<Cell,V>` is session-scoped** — after any `promote`/image
     boundary the program rebuilds the map in-session: fresh root, then `keys` + per-key `get`/`set`
     reinsertion under the new payloads (restatement has already healed the key/value slots, so
     `keys`/`get` return correct indices; only the BST *shape* is stale); a promotion-stable sort
     surrogate is deferred. Session-scope is per-map-instance and recursive: a nested `Map<Cell,V2>`
     value is independently session-scoped inside the outer map that self-heals around it. `V`
     values of any cell-backed type carry no such constraint *provided the deep-marks discipline
     holds* — link-encoded interiors remap with the graph, payload-encoded cell indices restate in
     place.
   - **Promote-path completeness**: mark-minting (`refCell`) writes an Int64 payload +
     `+d.mesh.relocation` mark, but `promote`'s BFS follows only OpHandle relocation handles
     (`foreign_op_handle.cpp:109–117`) — the promote path must first harvest `markedRelocationSlots`
     targets into `extraRoots` (the P16 mechanism) or `Cell` referents never promote → silent
     key/value loss on `std:zigzag:promote`. Marks are minted only for `isEphemeral` referents —
     persistent referents need no restatement, and unconditional marking makes `exportImageToStore`
     refuse them (`vortex_stdlib.cpp:6696–6700`). The `marks` operand *licenses* marking but cannot
     see runtime ephemerality (it is computed from the emit channel); each mint site decodes the
     payload to a `CellRef` and gates on `isEphemeral` before `markCellRelocation` — persistent
     referents store the same int64 payload unmarked.
1. **LANDED — AVL balancing**: `d.height` is minted in `initGenesis` (`vortex_core.cpp:75`),
   declared in `SystemDimensions` (`vortex_core.hpp:60`), and registered in `kGenesisDimensionNames`
   (`lineage.hpp:46–53`). Height store-read-recompute, single/double rotations, descent, and marked
   insertion with rebalancing live at `vortex_stdlib.cpp:3992–4373`; `std:map:set` consumes the
   marks bitmask at `:8030–8037`. Pinned by `VagentMapAvlTest.SortedInsertRotatesAndStaysBalanced`
   (`vagent_map_test.cpp:120`), `SingleAndDoubleRotationsBothOccur` (`:244`), and the legacy-height
   test (`:220–239`). Deletion remains deferred beyond Phase 1 (documented caveat below). *(The
   pre-implementation RESIDUAL spec — allocate `d.height`, rotations on `|balance| > 1`, `+d.step`
   rank-invariance — is superseded by the landed code above.)*
1. **RESIDUAL — fuel wording**: `consumeWork(1)` already sits inside both descent loops
   (`vortex_stdlib.cpp:3686` in `mapKeyCell`, `:3737` in `mapSet`; `:3715` is the empty-map
   `!rootNode` fast path, not a descent); `mapSet` performs its own descent and does not call
   `mapKeyCell`. Keep fuel per descent step inside `mapKeyCell`/`mapSet`; if unification is desired,
   make `mapSet` reuse `mapKeyCell` and say so — there is no double counting to eliminate.
1. **LANDED**: `mapGet`/`mapHas` descend `d.left`/`d.right` via `mapKeyCell` while `mapKeys`
   iterates the `+d.step` rank via `rankAfter` (`vortex_stdlib.cpp:3822–3856`).
1. **LANDED**: container stability — rotations (once implemented per item 6) update only
   `mapRoot +d.grab` and branch links, leaving `+d.step` invariant; raw `zzDelete` on a map key cell
   is forbidden without rebalancing; map key deletion deferred beyond Phase 1.

### 2.4 Track 1D: First-Class MicroVersion & Hypertime Substrate Bindings (P38) — LANDED

#### Target Files (Track 1D)

- `apps/common/xanadu/vortex/vortex_stdlib.hpp:400–419` (landed: `std:hypertime` decls)
- `apps/common/xanadu/vortex/vortex_stdlib.cpp:7499–7727` (landed: `buildHypertimeModule` + `hyper*`
  impls)
- `apps/common/xanadu/enfilade/chronofilade.hpp:80–140` (landed: `Chronofilade` LCA/depth/jump)
- `apps/common/xanadu/store.hpp:280–310, 850–890` (landed: `children`/`latest`/
  `currentVersions`/`repointCurrentVersion`)

#### Deliverables (Track 1D)

1. **LANDED**: module `std:hypertime` registered in `moduleBuilders_` (`vortex_stdlib.hpp:626`),
   exporting all sixteen symbols — `lca`, `path`, `is_ancestor_of`, `depth`, `jump_ancestor`,
   `parent`, `next`, `children`, `branch`, `branch_letters`, `latest`, `head`, `heads`,
   `repoint_head`, `to_str`, `parse` (`vortex_stdlib.cpp:7709–7724`, impls `7499+`).
1. **LANDED**: `lca` via `Chronofilade::lowestCommonAncestor` ($O(\\log N)$ binary lifting,
   `MaxLiftingPower = 18`); `path` via `MicroversionId::path()`; `is_ancestor_of`/`depth`/
   `jump_ancestor`/`parent`/`next`/`children`/`branch`/`branch_letters`/`latest`/`head`/`heads`/
   `repoint_head`/`to_str`/`parse` all dispatch to the real `MicroversionId`/`Store`/ `Chronofilade`
   APIs.
1. **RESIDUAL — store-membership validation**: *(corrected r1 — the premise was inverted:
   `hyperLca`/`hyperDepth`/`hyperJumpAncestor`/`hyperChildren` are already store-validated
   fail-closed.)* **LANDED (r2 re-baseline)**: `hyperLca`/`hyperDepth`/`hyperJumpAncestor`/
   `hyperChildren` resolve through `boundStore_->segmentedOps().indexOf`/`.contains` and return
   `nullopt`/empty on any failure — no `path()`/name-prefix fallback exists
   (`vortex_stdlib.cpp:8097–8203`; `hyperChildren` already distinguishes no-bound-store from
   membered-no-children). Residual: document name-arithmetic for `is_ancestor_of`/`path`/
   `parent`/`next`/`branch` (+ `to_str`/`parse`/`branch_letters` naming primitives) and note
   `latest`/`head`/`heads`/`repoint_head` are bound-store-gated (`:8217–8244`).

### 2.5 Track 1E: Vortex Stdlib Image Parity (Invariant 5) — LANDED

The Vortex stdlib ships as a **prebuilt OSMIC store image** (`assets/vortex-stdlib`, generated by
`tools/vortex_stdlib_gen`, loaded via `stdlib_image.{hpp,cpp}`): `ensureStdlib()`
(`vortex_stdlib.cpp:1495`) probes for a `stdlib.image` record on `home +d.vars` and either
`graftImage()`s the image (`:1856`) or `rebindInstance()`s an existing graft (`:2127`) under
`StdlibMode::{ImageThenCpp, Image}`; `StdlibMode::Cpp` skips both and calls `bootstrap()` directly
(`vortex_stdlib.cpp:1520–1524`, `stdlib_image.hpp:24–46`). VAgent must work identically under every
mode.

#### Target Files (Track 1E)

- `apps/common/xanadu/vortex/vortex_stdlib.cpp:1495–1560, 1856–2125, 2127–2352`
- `apps/common/xanadu/vortex/stdlib_image.{hpp,cpp}`
- `apps/common/xanadu/vagent/executor.cpp`, `adapter.cpp`, `genesis.cpp` (arena construction)
- `tests/xuzz/` (vagent suite mode coverage)

#### Deliverables (Track 1E)

1. **LANDED — dimension-manifest completeness on graft/rebind**: an arena carrying a `stdlib.image`
   record must present every dimension the image's ops reference. `d.params` — minted lazily by
   `persistRoutineBinding` (`vortex_stdlib.cpp:1700`), *not* a genesis dim — was the known gap:
   `rebindInstance` now resolves it by scanning authoritative signature edges for a `d.params` name
   match and otherwise falls back to the name-safe `graftDimension` order
   (`vortex_stdlib.cpp:2239–2264`, landed `d83f8eba`), so the old `"missing d.params dimension"`
   refusal is gone and promote → fold → fresh-context rebind succeeds. `graftImage` installs the
   image's full dimension manifest via `d.dims`.
1. **LANDED — mode-agnostic stdlib access**: audited `executor.cpp`/`adapter.cpp`/`meta.cpp`/
   `genesis.cpp`/`compiler.cpp` — vagent consumes stdlib only through registered `std:*` module ops
   and `VortexStdLib` public API (the `#`-dispatch surface `VortexStdLib::call` services), never
   `bootstrap()`-only internals; the only `bootstrap.hpp` include is vagent's own
   `ensureBootstrapPair`, unrelated to the stdlib bootstrap. `Image`, `ImageThenCpp`, and `Cpp` are
   interchangeable by construction.
1. **LANDED — test/CLI coverage under every `StdlibMode`**: `vagent_stdlib_image_test.cpp` drives
   program-image rebind under all three modes (`StdlibMode::{Image, ImageThenCpp, Cpp}` at `:225`);
   the broad vagent suite runs under the `ImageThenCpp` default (`stdlib_image.hpp:33`), so
   image-path coverage is the default, not an opt-in. `build/vagent` inherits the same
   `setStdlibSource` policy.
1. **CONTINUOUS — Phase 5 continuity**: the `.vagent` stdlib modules migrated in Phase 5 link
   against the same `std:*` op surface and remain valid whether the library arrives via C++
   bootstrap or a grafted image; a future `.vagent`-authored stdlib may itself be promoted and
   grafted as an OSMIC image under the same manifest rules. Re-verified at each Phase-5 landing.

______________________________________________________________________

## 3. Phase 2: Lexical Analysis, Token Disambiguation & Surface Grammar (Frontend Syntax)

**Objective**: Extend the lexer, AST, and parser to support harmonized operators, orthogonal
delimiters, algebraic pattern matching, multi-arm plans, first-class map literals, and
`MicroVersion` literals.

### 3.1 Track 2A: Lexer Tokens & Operator Disambiguation (P33–P35, P37–P38) — PARTIALLY LANDED

#### Target Files (Track 2A)

- `apps/common/xanadu/vagent/token.hpp:50–65` (landed: `KwMap`/`KwMatch`/`KwWith`/`KwDefault`/
  `KwCase`/`Ellipsis`/`FatArrow`/`QuestionDot`/`DoubleQuestion`/`At`/`MicroVersionLiteral`/
  `LogicVariable`/`Question`)
- `apps/common/xanadu/vagent/token.cpp:8–77` (landed: `isReservedWord` table)
- `apps/common/xanadu/vagent/lexer.cpp:281–400` (landed: `punctuation()` emits all P33/P35/P38
  tokens)
- `apps/common/xanadu/vagent/parser.cpp:43–78` (landed: `binaryOperator` precedence table — aligned
  to spec §8.4, see item 6)

#### Deliverables (Track 2A)

1. **LANDED**: reserved keyword tokens `TokenKind::KwMap` (`Map`), `KwMatch` (`match`), `KwWith`
   (`with`), `KwDefault` (`default`), `KwCase` (`case`) in `token.hpp`/`token.cpp`.
1. **LANDED**: punctuation tokens `TokenKind::Ellipsis` (`...`), `FatArrow` (`=>`), `QuestionDot`
   (`?.`), `DoubleQuestion` (`??`), `At` (`@`), `MicroVersionLiteral` (`lexer.cpp:371–393`).
1. **LANDED**: `MicroVersion` literal lexing — `@` scans `[0-9a-zA-Z_]+`; `HEAD`/`head` emit the
   literal; otherwise `MicroversionId::parse` validates and canonicalizes; malformed input is a
   lexical diagnostic.
1. **LANDED + residual text correction**: `?` sigil disambiguation. Landed mechanism: prefix
   `?ident` → `TokenKind::LogicVariable`; `?` followed by space → `TokenKind::Question`, which
   `binaryOperator` treats as the infix scan operator (`parser.cpp:50–52`); postfix `expr?` is
   guarded by `!startsOperand(peek(1))` (`parser.cpp:1165`). Structured `scan subject with { }` is
   parsed (`parser.cpp:1401–1413`); `allowScan_` is deleted; scanning state is read via
   `subject()`/`pos()` builtins (`tab_end()`/`bal` are checker-admitted but compiler-refused
   phantoms — `tab(0)` remains the working end-position idiom; see item 8). **LANDED — trap
   documented**: `opt? - 1`, `opt? * 2`, `opt? (e)`, `opt? !e` and `a?[1]` all parse as *scans*
   (`opt ? (-1)` etc.), not unwrap-then-operate; `opt? + 1` parses as `(opt?) + 1` only because `+`
   cannot start an operand; unwrap-then-index needs `(opt?)[1]`; `??`/`?.` lex as single tokens
   first. Written up in `vagent-agent-language.md` (post-Option-operations bullet) and
   `vagent-user-guide.md` (scan-vs-unwrap trap + scanning-section cross-ref). The converged
   call-site idiom for character-class tests — `def is_x(): Int { any(SET) }` with charset `var`s in
   `SCREAMING_CASE`, invoked as `c ? is_x()` — is owned by `vagent-stdlib-refactoring-plan.md` §3/§9
   (its P-R register); `scan_*`/`in_class`/`scan_class` helper spellings are removed there.
1. **LANDED (with phantom caveats)**: four-tier evaluation hierarchy — Tier 1 procedural sequencing
   with `#CutChoiceDepth` via `bounded()`; Tier 2 pure boolean `and`/`or` (Bool-valued negation is
   the `bool_not` builtin, *not* `not` — `not` is Tier-3 goal-directed negation yielding `Unit`, per
   item 6); Tier 3 goal-directed `&`/`|`/`not` (`!`-cut descoped); Tier 4 `believes` over `d.clause`
   — **landed only as `holds believes … from self` in goal `maintain` clauses**; the general
   `believes (…)`/`findall`/`for believes`/scalar `believes` forms are checker-admitted but
   compiler-refused phantoms (Track 4C). `;` banished as a disjunction operator.
1. **LANDED (r1) — operator precedence table**: `binaryOperator` now implements spec §8.4 verbatim
   (`parser.cpp:60–99`): `:=`/`<-` (1, right-assoc); scan `?` (2); `|` (3); `&` (4); `??` (5); `or`
   (6); `and` (7); comparisons (8, non-assoc); `..`/`to…by` (9, non-assoc); `+`/`-`/`++` (10);
   `*`/`/`/`%` (11). The three divergences are corrected — `&` moved from loosest to level 4,
   `..`/`to` from below `|` to above comparisons, `++` merged with `+-`. `not` keeps its documented
   comparison-level operand binding (minimum 8). Migration applied: `mini_04.vagent` + two guide
   examples parenthesize each `<-` goal inside `&` chains (`((budget <- 1) & …)`), and the two
   precedence-pinning parser tests now assert the spec table. **Residuals**: `and`/`or` type
   Bool→Bool AND lower — `#BOOL_AND`/`#BOOL_OR` host ops in `vortex_stdlib.cpp` (strict
   `{bool,int64{0,1}}` domain, shared with `bool_not`), exported as `std:logic/bool_and`/`bool_or`,
   compiler emits them for the word operators (`AndOrExecuteAsBoolValueOps`,
   `BoolAndOrCombineStrictlyAcrossPayloads` dual-mode); they are pure value ops — both Bool operands
   already evaluate — distinct from the goal `&`/`|` combinators; **`not` is goal-directed negation
   returning `Unit`** (`compiler.cpp` `Scalar::Unit`,
   `NegationUsesSuccessAndFailureRatherThanValueTruthiness`) — spec §8.4's "`not` boolean" label is
   wrong for the landed semantics; Bool-valued negation landed as the `bool_not` builtin (§6.5,
   878fe6e4), not a `not` respelling; `to`/`..`/`by` ranges type `<range>` but refuse at lowering;
   `l[1..3]` slice indexing is a `TypeMismatch` (`checker.cpp` Index requires Int).
1. **PARTIAL — new tokens**: `TokenKind::DotDot` and reserved `and`/`or` are landed. The `!`-cut
   form is **descoped pending decision** (r1 ergo B2): prefix `!` is generation on `Str`/`List`
   (`checker.cpp:2321–2331`), postfix `x!` is hard unwrap, and automatic `#CutChoiceDepth` already
   cuts at statement boundaries — three candidate meanings with no disambiguation rule. Either
   declare cut withdrawn or specify position/target semantics.
1. **RESIDUAL — builtins**: `subject()` and `pos()` are real builtins (exported by `std:goal`,
   lowered by the compiler). `tab_end()` (and `bal`) are **checker-admitted but compiler-refused
   phantoms** — the checker builtin table admits them (`checker.cpp:~1117`), but the compiler's
   builtin table has no emit path and `std:goal` exports only `scan`, `subject`, and `pos`.
   `tab_end()` does *not* replace `tab(0)`: `ScanTab` maps non-positive targets to
   `len + 1 + target` (`vortex_vm.cpp:1292`), so `tab(0)`/`tab(-1)` remain the working end/remainder
   idioms.

### 3.2 Track 2B: AST Definitions & Pipeline Infrastructure (P30, P35–P38) — LANDED

#### Target Files (Track 2B)

- `apps/common/xanadu/vagent/ast.hpp:92–103, 196–201, 227–251` (landed: all 12 `ExprKind` variants,
  `struct PlanArm`, `Decl::planArms`)
- `apps/common/xanadu/vagent/ast_clone.cpp:59–66` (landed: `planArms` deep-clone)
- `apps/common/xanadu/vagent/r1_ast.hpp:13–54`, `r1_ast.cpp:78–320, 325–515, 517–620, 659+` (landed:
  kind tags + marshal/unmarshal for all new nodes)
- `apps/common/xanadu/vagent/resolve.cpp:413–764, 850–858` (landed: `walk` covers all new
  `ExprKind`s; `DeclKind::Plan` walks `planArms`)

> **Correction (r2 B-01)**: the earlier draft cited a nonexistent `ast.cpp`/`exprKindName()`. No
> such file or function exists; kind-tag string mappings live in `r1_ast.cpp` (`kindTag`,
> `:223–256`, unmarshal map `:427–453`) and the kind vocabulary in `r1_ast.hpp:13–54` — both already
> updated. No `ast.cpp` deliverable remains.

#### Deliverables (Track 2B)

1. **LANDED**: `struct PlanArm` (`ast.hpp:196–201`) and `std::vector<PlanArm> planArms`
   (`ast.hpp:239`) on `Decl`.
1. **LANDED**: `ExprKind` variants `Match`, `MatchArm`, `SafeNav`, `Coalesce`, `Map`, `Tuple`,
   `TuplePattern`, `ListPattern`, `RecordPattern`, `WildcardPattern`, `CtorPattern`,
   `MicroVersionLiteral` (`ast.hpp:92–103`).
1. **LANDED**: `ast_clone.cpp` deep-clones `planArms` and all new expression kinds;
   `r1_ast.cpp`/`r1_ast.hpp` marshal/unmarshal every new node and `plan.arm` kind tag; `resolve.cpp`
   `walk` is exhaustive over the new kinds.
1. **LANDED (r1 correction)**: `decl.goalPattern` carries full `TermPattern`/`Pattern` forms —
   `Ident`, `Ident(...)`, wildcard `_`, `?v` variables, constructor/record/tuple/list patterns —
   parsed via `pattern()` (`parser.cpp:1066–1068` scopes bare-ident→`CtorPattern`), lowered at
   `decls.cpp:2114`. Residual (r1 ergo M5): *complex* goalPattern args (ctor/record/nested)
   type-check but refuse at lowering — `decls.cpp:2149–2158` admits only variable/wildcard/ literal
   elements; lowering mechanism unowned (r2: the "(see Track 4B residuals)" pointer was dangling —
   Track 4B carries no such residual; owner still unassigned, §6.5).
1. **PARTIAL — unwrap AST nodes**: `ExprKind::HardUnwrap` (postfix `expr!`) and
   `ExprKind::SoftUnwrap` (postfix `expr?`) are **landed** in `ast.hpp` with clone/r1_ast/resolve
   coverage, distinct from prefix `ExprKind::Unary "!"` (Tier-3 generation, `checker.cpp:2321–2331`)
   so `!x` and `x!` cannot collide. Residual: no preflight/emitValue cases — both hit the compiler
   default refusal; Track 4C item 1 owns the emit path + host-op trap channel.

### 3.3 Track 2C: Recursive Descent Parser Extensions (P30, P35–P38) — PARTIALLY LANDED

#### Target Files (Track 2C)

- `apps/common/xanadu/vagent/parser.cpp:449, 488–491, 548–728, 882–1004, 1093–1176`
- `apps/common/xanadu/vagent/parser.cpp:1295–1413, 1435–1451` (landed productions noted per item)

#### Deliverables (Track 2C)

1. **LANDED — Delimiter Orthogonality (P35)**: `(...)` → `ExprKind::Tuple`, `[...]` →
   `ExprKind::List` with `...` spread, `{...}` → `ExprKind::Record`;
   `on Event { field: Pat, ... } where Guard Block` payload destructuring (`parser.cpp:548–577`).
1. **LANDED + residual — Multi-Arm Plans (P36)**: `Parser::plan` (`parser.cpp:650–728`) parses
   `PlanDecl`, `PlanBody`, `SinglePlanBody`, `MultiArmPlanBody`, `PlanArmList` with
   `where`/`case`/`default` arms and terminal-`default` enforcement (`:693–699`). **LANDED (r1)**:
   (a) `GoalPattern` grammar — `Ident ("(" (TermPattern (",") TermPattern)*)? ")")?` with
   `TermPattern ::= VariablePattern | Pattern`, `VariablePattern ::= "?" Ident`, parsed via
   `pattern()` — `?v` args accepted today; residual is only the lowering side (Track 2B item 2); (b)
   `PlanArmList` `Semicolon` separators dropped — `PlanArmsRejectSemicolonSeparators` pins it; (c)
   inline the `PlanArm`/`GuardedArm`/`CaseArm`/`DefaultArm` EBNF (`missing-features.md:582–592`).
1. **LANDED + residual — Pattern Matching (P30)**: `match Expr with { ... }`
   (`parser.cpp: 1330–1374`), `pattern()` (`:882`) covering
   literals/wildcard/`?var`/ctor/tuple/list/record/ `MicroVersionLiteral`,
   `let Pattern := Expr else Block`. **LANDED**: `MatchArm` bare-`Expr` bodies — the parser accepts
   `=> (Expr | Block)` (`parser.cpp:1504–1509`, `{`-led bodies stay blocks, everything else parses
   as a bare expression); the checker infers `children[1]` kind-agnostically and the compiler's arm
   preflight is likewise body-kind agnostic, so both forms share one path.
1. **LANDED — Map Literals (P37)**: `MapType`, `MapLiteral ::= "Map" "{" MapEntryList? "}"`,
   `MapEntry ::= Expr ":" Expr`; `m[k] := v` parses as generic `Binary ":="` — there is no dedicated
   `SubscriptAssignStmt` production (`parser.cpp:1375–1400`); inline `MapEntryList` EBNF
   (`missing-features.md:789`).
1. **LANDED — MicroVersion Literal & Type (P38)**: `@` literal parsing
   (`parser.cpp:907, 1295–1297`), `MicroVersion` type annotation.
1. **LANDED — Safe Navigation, Coalescing & Scanning (P32, P33)**: postfix `base?.field`
   (`parser.cpp:1159–1164`), infix `opt ?? fallback` (`:1093`), `scan subject with { ... }`
   (`:1401–1413`).
1. **RESIDUAL — missing productions**:
   - **LANDED (r1 correction)**: postfix hard unwrap `expr!` → `ExprKind::HardUnwrap` and soft
     unwrap `expr?` → `ExprKind::SoftUnwrap`, distinct from prefix `Unary "!"` (Tier-3 generation,
     `checker.cpp:2321–2331`) — `postfix()` handles `!`/`?` today; residual is emit cases only
     (Track 4C item 1).
   - **LANDED (r1 correction)**: destructuring `for (Ident, Ident) in coll do` — `parser.cpp`
     populates `Expr::names` (exactly two enforced) and `checker.cpp`'s `names.size()==2` branch is
     live key/value inference, not dead code.
   - **PARTIAL**: slice `coll[start..end]` — `TokenKind::DotDot` exists and the parser emits
     `ExprKind::Index` whose index child is `ExprKind::Range` (no dedicated `Slice` node). **`Str`
     slicing LANDED** (checker Index infer → `Str`, preflight bounds→`Int`, `emitIndex`→`StrSlice`;
     see Track 4C); **`Str` and `[T]`/`CellList` slicing LANDED** (`StrSlice` for strings,
     `#RANK_SLICE` for ranks) — map/tuple slicing is the residual.
1. **RESIDUAL — guard/arm context consistency**: state the guard-expression production per
   declaration kind — `headerExpression()` (record literals disabled) for single-arm `plan… where`
   and `on Event where` guards (`parser.cpp:488–491, 662–664`), `expression()` for multi-arm
   `where`/`case` guards and `match` arm guards (`:704–713, 1364–1365`) — so the same `where`
   keyword admits record literals in multi-arm plans but not single-arm plans.
1. **RESIDUAL — type-position `?` rejection**: postfix `T?` is rejected in type declarations to
   reserve `?` for expressions and pattern variables (`vagent-language-harmonization.md: 155–157`);
   `Int?`-style type syntax is unspecified today.

______________________________________________________________________

## 4. Phase 3: Semantic Analysis, Type Checking & Indexing Harmonization

**Objective**: Implement 1-based indexing, canonical `Opt<T>` semantics, exhaustiveness checking for
pattern matches, multi-arm plan scoping, map type synthesis, and `MicroVersion` type checking across
two structured sub-phases.

### 4.1 Sub-Phase 3.1: Types, Collections, Options & Hypertime

> Tracks within Sub-Phase 3.1 share `checker.cpp` at overlapping ranges and are **serialized**
> (executed in track order 3A → 3B → 3E → 3F); parallel execution is not assumed.
>
> **Diagnostic-code note**: `E<nnn>` labels (`E101`, `E105`, `E310`, `E313`, `E315`) are stable
> documentation aliases mapped onto the `DiagnosticCode` enum (`token.hpp:77–91`) — they are not new
> enumerators. Mapping: `E101` → `InvalidPosition` (literal index 0), `E105` → `Lexical`/`Syntax`
> (malformed `@` literal), `E310` → `TypeMismatch` (non-exhaustive match), `E313` → `TypeMismatch`
> (refutable `let` without `else`), `E315` → `InvalidPosition`/ `TypeMismatch` (nullary-goal
> pattern). Tests assert the named `DiagnosticCode`, not the alias.

#### Track 3A: Universal 1-Based Indexing Harmonization (P31) — LANDED

##### Target Files (Track 3A)

- `apps/common/xanadu/vagent/checker.cpp:1568–1573, 2326–2332` (landed: literal-0 rejection +
  `Index` place/infer)
- `apps/common/xanadu/vortex/vortex_vm.cpp:1888–1948` (landed: `ByteAt`/`StrSlice` 1-based closed
  intervals with negative indexing)

##### Deliverables (Track 3A)

1. **LANDED**: 1-based indexing $[1, N]$ for strings, lists, arrays, maps; $N+1$ append.
1. **LANDED**: literal index 0 → `DiagnosticCode::InvalidPosition` "Index 0 is invalid in 1-based
   indexing" (`checker.cpp:1569–1573, 2327–2332`); dynamic OOB emits `#Fail` in goal contexts or
   `ActorError::ContractViolation`.
1. **LANDED**: `ByteAt`/`StrSlice` VM opcodes are 1-based closed-interval with symmetric negative
   indexing (`vortex_vm.cpp:1888–1948`), including the `end == start - 1` empty-slice edge.
1. **LANDED — `s[i]` emit fix**: `emitIndex`'s Str arm previously fed `idx - 1` into `ByteAt`
   (already 1-based → off-by-one, `s[1]` failed, `s[2]` read char 0) and yielded the op's int64 byte
   where the checker types `Str`. It now lowers to `StrSlice(s, k, k)` — the closed interval
   produces the single-char `Str` directly and the op's own `N+1+k` negative wrap plus bounds
   `#Fail` covers the whole index domain with no arithmetic bridge. Pinned by
   `VAgentHarmonizationTest.StringIndexing*` (`tests/xuzz/vagent_harmonization_test.cpp`).
1. **LANDED — canonical empty-list cell**: `VortexCore::emptyListCell()` is minted lazily beside
   `noneCell_` (`vortex_core.cpp`), paralleling the `Opt` sentinel contract — the payload is the ref
   identity and the cell never gains links or content. `[]` literals emit `int64(emptyListCell())`
   through a cached `emptyListRef()` in `emitSequence` (List kind only; a zero-child Tuple keeps the
   materialized head since `()` is Unit), `createList({})` returns the same cell instead of
   collapsing to `nullopt`, and `#RANK_AT`/`#RANK_SIZE` check the identity before shape
   normalization (size 0, reads → `noneCell`). `listToVector`/`listLength` return empty/0 on it, and
   `pushBack`/`popBack`/`popFront` refuse to link or unlink it — the cell is immutable, so
   append/`++` must lower as copy-on-write (still unlowered). Every former
   `createList(...).value_or(noCell)` host-op caller (`#MAP_KEYS`, `#MAP_VALUES`, rank collectors)
   now yields the canonical ref for empty results. Pinned by
   `VAgentCompilerTest.EmptyListIsTheCanonicalCell` (`[]` pattern matches, `[?a]` binds no phantom
   element, `[][1]` → `none`, `keys(Map {})` ≡ `[]`) and the updated
   `VortexStdLibTest.EmptyCollectionsAndInvalidReferencesStayDistinct`.
1. **RESIDUAL — slice edges**: `coll[start..end]` requires `TokenKind::DotDot` (Track 2A item 7);
   specify `end < start - 1` → `#Fail` (goal-directed) and negative slice bounds resolve via
   `N + 1 + k` before the closed-interval check (`text[2..-1]` yields "from character 2 to the end",
   `vagent-agent-language.md:1341–1343`).
1. **PARTIAL — phantom correction**: `subject()`/`pos()` are the landed scanning builtins.
   `tab_end()` (and `bal`) are **checker-admitted but compiler-refused phantoms** — the checker
   builtin table admits them (`checker.cpp:~1117`) but the compiler builtin table has no emit path
   and `std:goal` exports only `scan`/`subject`/`pos`. `tab_end()` does *not* replace `tab(0)`:
   `ScanTab` maps non-positive targets to `len + 1 + target` (`vortex_vm.cpp:1292`), so
   `tab(0)`/`tab(-1)` remain the working end/remainder idioms (Track 2A item 8 owns the registration
   note).

#### Track 3B: Canonical Option, Safe Navigation & Lookup (P32, P33, P37) — LANDED + RESIDUAL

##### Target Files (Track 3B)

- `apps/common/xanadu/vagent/checker.cpp:2188–2208, 2343–2398` (landed: `?`/`!` unwraps, `Index` on
  `Map`, `SafeNav`, `Coalesce`)

##### Deliverables (Track 3B)

1. **LANDED**: `Opt<T>` canonical type with `Some(T)`/`none`; legacy `[]` empty-check banned.
1. **LANDED (r3)**: soft unwrap `opt?` and hard unwrap `opt!` have preflight + emitValue cases
   (`compiler.cpp` `ExprKind::SoftUnwrap`/`HardUnwrap`). `opt?` gates `#OPT_IS_SOME` → unwrap arm vs
   `cells_->fail` (none fails the goal → produced=false halt). `opt!` attaches an `#OPT_IS_SOME`
   `-d.contract` precondition to the `#OPT_UNWRAP_HARD` op — none →
   `ContractViolationKind::Precondition`, a real trap channel without an ABI change. Pinned by
   `VAgentCompilerTest.PostfixUnwrapSoftFailsHardViolates`. `base?.field : Opt<U>`;
   `opt ?? fallback : T` (`checker.cpp:2359–2398`). Residual: the `map[k]?`/`map[k]!`
   flag-on-`Index` parser change and `#OPT_UNWRAP_*`'s none→none degrade are **both contingent on
   the bare-`map[k]` typing decision below** — under the landed `Opt<V>` typing, `m[k]?`/`m[k]!`
   already work correctly as unwrap-of-`Index` (verified: `VagentExecutorTest` `:1696–1719` pins
   miss→noneCell, `??` coalesce, `?`→produced=false, `!`→Precondition), so the flag is only needed
   if bare `map[k]` becomes assertive `V`.
1. **SUPERSEDED — `Opt<T>` runtime encoding**: the functor-term spec below was never landed; the
   canonical encoding is the **erased payload-or-`noneCell`** form (`#OPT_IS_SOME`/
   `#OPT_UNWRAP*`/`#OPT_COALESCE` over `int64(noneCell())`, `vortex_stdlib.cpp:3261–3303`;
   `none`/`[]` literals emit `int64(cell)` refs, `compiler.cpp:3783–3801`). Retained for the record
   — do not implement: `Opt<T>` values are functor-term cells matching the existing
   atom/functor-tree discipline (`meta.cpp:937` equality over `+d.step` children): `none` is a
   nullary term cell bearing text `"none"`; `Some(v)` is a unary term cell bearing text `"Some"`
   (capital-S, matching `vagent-language-harmonization.md:161` and `checker.cpp:2025`) with
   `+d.step → v`. The discriminator is the head text (or arity 0 vs 1) tested via
   `OpcodeKind::Find`/`Linked` — **not** a `tag` field; every `tag == 1` reference in Phase 4 is
   replaced by this discriminator. `#MAP_GET` (or a sibling op) *returns the `none` term cell* on
   miss — never an empty result — so `map.get(k) : Opt<V>` materializes
   (`vortex_stdlib.cpp:3084–3091` currently returns `{}` on miss — an empty result vector that
   callers treat as failure). **Snapshot semantics**: each `Opt` materialization wraps a *fresh*
   `"Some"` term cell — `mapSet` mutates the stored `valueCell` in place (`writeValue`,
   `vortex_stdlib.cpp:3744`), so aliasing it would make `opt = map.get(k); map[k] := v2; opt?`
   silently yield `v2`. **Fan-in precondition**: `ArenaManifold::link` *displaces* rather than
   refuses (`arena_manifold.cpp:1405–1435`) — the `+d.step → v` link is only legal when `v` is
   unranked or freshly copied; materialization copies scalar values and re-`refCell`s cell values so
   an already-ranked `v` never loses its rank predecessor.
1. **RESIDUAL — tripartite map lookup rule (single source, mirrored in Track 4C)**: per
   `vagent-agent-language.md:1506–1507` (and §10.5's `std:map:get` lowering) — *extended here*: the
   spec names `map[key]?`/`map[key]!`/`map.get(key)` but leaves bare `map[k]` unspecified, so
   assigning bare `map[k]` the assertive `V` typing below is a **plan-level decision requiring spec
   sign-off**, not a spec quotation. Bare `map[k]` and `map[k]!` are **assertive** (`V`, fault on
   missing); `map[k]?` is **soft** (`V`, `#Fail` on missing); only `map.get(k)` returns `Opt<V>`.
   `?`/`!` immediately after `]` on a `Map` index are subscript failure modes, not general `Opt`
   unwraps — syntactically they are a `soft`/`assertive` flag recorded on the `Index` node by the
   parser (not an `Unwrap`-of-`Index` special case), since bare `map[k]` already types `V`. The
   landed checker types bare `map[k]` as `Opt<V>` (`checker.cpp:2343–2345`) — narrow it to `V` with
   the assertive lowering of Track 4C.

#### Track 3E: Map Type Synthesis, Methods & Subscript Validation (P37) — LANDED + RESIDUAL

##### Target Files (Track 3E)

- `apps/common/xanadu/vagent/checker.cpp:1431–1459, 2496–2530, 1568–1584, 2724–2766` (landed:
  `ExprKind::Map` infer, bidirectional `Map {}`, method typing, 2-tuple loop inference)

##### Deliverables (Track 3E)

1. **LANDED**: `ExprKind::Map` synthesis unifies key types to $K$ and value types to $V$ →
   `Type{"Map", {K, V}}`; key-type validation per Track 1C item 5 (`{Str, Int, Bool, Cell}`).
1. **LANDED**: bidirectional inference for `Map {}` from expected context type; a no-context
   `Map {}` is a named type error requiring an annotation/expected `Map<K,V>`
   (`checker.cpp:2635–2641`) — `any` propagation cannot defeat key validation silently.
1. **LANDED**: method typing — `map.get(k) : Opt<V>`, `map.has(k) : Bool`, `map.keys() : [K]`,
   `map.len() : Int`. The checker also admits `map.contains(k)` as a `has` alias
   (`checker.cpp:~1577`), but the compiler's map-method table (`compiler.cpp` `mapMethod`) lowers
   only `get`/`set`/`has`/`keys`/`len` — `contains` has no emit path, so `has` is the canonical,
   actually-lowered name (`std:map:has`, `vagent-agent-language.md` §10.5, `buildMapModule`). There
   is no `values()` method — the `#MAP_VALUES` host op is not exposed through the method or
   `std:map` export tables.
1. **LANDED**: `map[key] := val` place validation (mutable map, `key : K`, `val : V`).
1. **LANDED**: `for (k, v) in map do` 2-tuple inference `k : K`, `v : V` — the Track 2C
   `for (Ident, Ident)` parser production landed (`parser.cpp:1585–1594` binds exactly two names;
   `Expr::names` size 2 = key/value for maps, element positions otherwise).

#### Track 3F: `MicroVersion` Type Checking & Hypertime Operators (P38) — LANDED

##### Target Files (Track 3F)

- `apps/common/xanadu/vagent/checker.cpp:1055–1081, 1978, 2281–2293, 3098` (landed)

##### Deliverables (Track 3F)

1. **LANDED**: `ExprKind::MicroVersionLiteral` → `Type{"MicroVersion"}` (`checker.cpp:3098`).
1. **LANDED**: relational comparisons between `MicroVersion` operands yield `Bool`
   (`checker.cpp:2280–2284` — the `named("Bool")` return inside the `comparison()` branch;
   `:2290–2293` is the ordered-comparison operand diagnostic); strict type isolation — no
   `Str`/`Int` coercion.
1. **LANDED**: `std:hypertime` function signatures type-checked (`checker.cpp:1055–1081`).

### 4.2 Sub-Phase 3.2: Patterns & Declarations

#### Track 3C: Pattern Matching Typing & Static Exhaustiveness (P30, P38) — LANDED

##### Target Files (Track 3C)

- `apps/common/xanadu/vagent/checker.cpp:2531–2618` (landed: `ExprKind::Match` infer +
  exhaustiveness)

##### Deliverables (Track 3C)

1. **LANDED**: scrutinee type $T$ unified against arm patterns; `MicroVersionLiteral` patterns on
   `MicroVersion` scrutinees.
1. **LANDED**: static exhaustiveness — all constructors covered or wildcard/variable arm;
   non-exhaustive match → `TypeMismatch` "Non-exhaustive match; missing variants:"
   (`checker.cpp:2587, 2607`) or "…missing wildcard or variable arm" (`:2612`).
1. **LANDED**: `let Pattern := Expr else Block` — refutable pattern without `else` → `TypeMismatch`;
   `else` block must diverge.

#### Track 3D: Multi-Arm Plan Checking & Variable Scoping (P36) — LANDED + RESIDUAL

##### Target Files (Track 3D)

- `apps/common/xanadu/vagent/resolve.cpp:850–858` (landed: `DeclKind::Plan` walks `planArms`)
- `apps/common/xanadu/vagent/checker.cpp:3342–3393` (landed: plan-arm checking, goal-param scope,
  nullary-goal diagnostic)

##### Deliverables (Track 3D)

1. **LANDED**: `Resolver::declaration` case `DeclKind::Plan` walks all `decl.planArms`
   (`resolve.cpp:850–858`).
1. **LANDED (partial)**: `where Expr` guards run through `Checker::condition`
   (`checker.cpp:1677–1689`, called at `:3366`/`:3391`) which enforces purity and requires
   `Bool`-typed conditions to be explicit comparisons — but does **not** require `Bool`, so a
   non-`Bool` guard type-checks silently (**RESIDUAL gap**: decide whether to enforce
   `value.name == "Bool"` or document the permissive semantics); `case Pattern` matched against goal
   parameter types; nullary-goal pattern → `InvalidPosition` "Cannot match pattern on nullary goal;
   use where or default" (`checker.cpp:3368–3393`); goal parameters populate the parent env before
   arm checking (`:3342–3363`).
1. **LANDED — `GoalPattern` positional `TermPattern` binding**: the plan header's `goalPattern`
   children are checked positionally against goal parameters (`checker.cpp` `DeclKind::Plan`): arity
   mismatch → `TypeMismatch`, each argument runs `checkPattern` against its parameter's type, `?v`
   names bind into the env for the whole `PlanBody`, and parameters no pattern names stay visible
   under their declared names. `G()` binds nothing; bare `G` keeps name visibility. Lowering
   (`decls.cpp` `DeclKind::Plan`) rewrites `?v`→parameter renames through guard/body/arm exprs
   (applied after `buildPlanArm` so arm `?v`s shadow) and conjoins literal arguments as
   `param == lit` guard tests; complex patterns refuse until Track 4A's full-pattern lowering.
   Parser scopes bare-ident→ `CtorPattern` to the goal-pattern argument list via `goalPatternArgs_`;
   the ~8 bare-ident sites migrated to `?v` (`vagent_*_test.cpp`, `metaprogramming.md`). Edge
   semantics per spec §6.1/§7.2:
   - **Bare `Ident` is a nullary constructor pattern, not a parameter name** (spec §6.1,
     `missing-features.md:485–487`): `plan direct for Reach(target)` matches only the nullary ctor
     `target`, and existing sites that used bare identifiers as parameter names — `Work(v)`,
     reversed-order `Work(p2999…p0)` across ~8 test sites and `metaprogramming.md:2890,2894` —
     silently change meaning; the migration note is recorded here and the sites are updated to
     `?v`/positional form.
   - **`?v` header bindings scope to the whole `PlanBody`** (all arms), not "that arm's" guard and
     body — the spec worked example binds `pkg`/`dest` across three arms.
   - **Absent-parens `plan P for G` binds parameters by name** (the dominant header idiom — live
     sites `vagent_checker_test.cpp:1800` `Compute(n:Int)`, `vagent_lineage_test.cpp:652`
     `Keep(v:Int)`, spec §12.3 `vagent-agent-language.md:2421` `plan survey for Survey`): a bare
     goal name with no argument list keeps the landed behavior — every goal parameter stays visible
     inside arms under its declared name (the `planBindings`-absent case, `parser.cpp:657–660`,
     `checker.cpp:3345–3363`). This is distinct from `G()` — present-but-empty parens bind *no*
     parameters — and from `G(?x, Some(?y), _)` positional `TermPattern`s. The arity rules (typing
     and mismatch diagnostic) apply only to the parenthesized form.
   - **Unbound-parameter visibility**: goal parameters not bound by any `TermPattern` remain visible
     inside arm guards/bodies as ordinary goal-parameter names (the same visibility rule the
     `planBindings`-absent case already implements, `checker.cpp:3359–3363`); arity mismatch between
     pattern argument count and goal parameter count emits the same `TypeMismatch` diagnostic family
     as `MatchArm` arity errors.

______________________________________________________________________

## 5. Phase 4: Runtime Execution, Bytecode Lowering & BDI Deliberation

**Objective**: Implement deterministic decision tree lowering for pattern matching, multi-arm plan
compilation to `d.clause` ranks with intention scheduler reconsideration, logarithmic map
subscripting, dynamic image spawning from `MicroVersion`, and hypertime bindings.

### 5.1 Track 4A: Deterministic Pattern Lowering (P30, P38) — PARTIALLY LANDED

#### Target Files (Track 4A)

- `apps/common/xanadu/vagent/compiler.cpp:713–788` (landed: scalar `match` preflight — refuses
  `Ctor`/`Tuple`/`List`/`Record` patterns at `:754–757`)
- `apps/common/xanadu/vagent/compiler.cpp:1863–1896` (landed: scalar `ExprKind::Match` emit)

#### Deliverables (Track 4A)

1. **LANDED (scalar subset)**: `match ... with` lowers to deterministic decision trees using
   `OpcodeKind::Eq` + `gate()`→`Branch` chains over literal patterns (`compiler.cpp:1863–1896`),
   with the shared `cells_->fail` as the exhaustion fallthrough — reached only when every arm's
   guard refuses (checker-proven exhaustiveness). `Find`/`Linked` are member-access ops
   (`findOp`/`linkedOp`, `compiler.cpp:1540–1562`), not match ops. Zero `#Choice` for covered scalar
   cases.
1. **PARTIALLY LANDED — extended pattern coverage**: `preflightPattern` + `emitPatternTest`
   (`compiler.cpp`) now lower `none`, `Some(p)` on `Opt<T>` (erased-Opt discrimination via
   `#OPT_IS_SOME`; the payload IS the subject cell), `S{f: p}` record destructuring (per-field
   `#FIND` + recursive sub-pattern tests), and `MicroVersionLiteral` patterns (canonical `"@…"` cell
   `Eq`). Record-field bindings type as `Scalar::Any` — the compiler holds no record-declaration
   metadata, so downstream scalar checks refuse rather than miscompile. **Nested record patterns
   refuse honestly**: `#FIND` yields the member's *rendered* content — a compound field member
   renders as its head-name text, not a cell ref a nested pattern could walk (the same boundary that
   keeps `term.inner.field` chains from lowering) — so `fieldPatternSafe` admits only
   scalar-testable field sub-patterns (literals, `?v`, wildcard, `none`, `Some` of those) and a
   nested `S{…}`/`Some(S{…})` in field position is a named refusal rather than a silent `false`
   binding. `let Pattern := Expr else Block` landed on the same machinery — pattern variables bind
   into the enclosing block scope, the else-block runs on match failure (the checker requires it to
   diverge for refutable patterns; statement failure surfaces as `produced=false` + Halt through the
   wrapper). `scan … with` was never actually missing — it parses to the same `Binary "?"` node as
   the infix scan and lowers through the landed `ScanPush`/`ScanPop` chain. **Tuple patterns
   `(p0, …, pn)` LANDED**: `#RANK_AT` (`vortex_stdlib.cpp`) normalizes both rank shapes reaching it
   — the stdlib's head-as-element `+d.step` chain (`createList`/`pushBack`) and the compiler's
   container-head `+d.grab`→e0 then `+d.step` chain (`materialize`) — before the 1-based positional
   read. `emitPatternTest` reads each position into a temp through `#RANK_AT` ahead of the test
   chain (mirroring the record `#FIND` structure), and `preflightPattern` enforces exact arity
   against the `Tuple<T…>` rich type while flowing per-position element types into sub-patterns.
   Compound elements round-trip through the host op's rendered `CellValue` as int64 refs, so nested
   tuple/record/`Some` patterns lower through the same path — verified by `MatchLowersTuplePatterns`
   (literal, wildcard, all-variable, nested-tuple and record-element arms). **List patterns
   `[p0, …, pn]` LANDED as exact-length**: a new `#RANK_SIZE` host op counts either rank shape on
   the links alone (no per-element render), and `emitPatternTest` gates the whole pattern on
   `size == n` before the `#RANK_AT` positional reads — a short or long list falls through to the
   next arm without binding partial variables. Element types flow from `List<T>`; nested
   list/tuple/record patterns round-trip through the same int64-ref channel — verified by
   `MatchLowersListPatterns` (literal, wildcard, length-mismatch both directions, nested-list).
   **LANDED — `...rest` tail spread**: a trailing `...pattern` relaxes the length gate to
   `#RANK_SIZE >= n` and binds the tail through the new `#RANK_TAIL` host op, which rebuilds
   elements `n…` via `createList` so the tail never aliases the subject's spine (push/pop mutate
   links in place) — an exhausted tail is `emptyListCell()`. The spread's inner pattern recurses
   through `emitPatternTest`, so `...?t`, `..._`, and even nested `[?a, ...?t2]` tails work; `?t`
   binds `List<T>` (the checker's `checkPattern` already typed the spread child against the whole
   `List<T>`). Non-trailing or doubled spreads are **Syntax refusals at parse time** (r1 ergo M6 —
   the parser enforces the pinned
   `ListPattern ::= "[" Pattern {"," Pattern} [","] ["..." Pattern] "]"` grammar; spec
   `vagent-agent-language.md` EBNF updated to match). Pattern variables now also record their rich
   `Type` into `Local.rich`, so `t[i]` indexes and `match t with` re-matches a spread tail. Pinned
   by `MatchLowersListSpread`. **LANDED — positional constructor patterns `S(p1,…,pn)`**: the
   lowerer pre-collects record/event parameter lists into `FragmentContext::ctorParams` before the
   member walk (forward references resolve; kept separate from the order-sensitive `signatures`
   table), `preflightPattern` checks arity and recurses each position against its `Parameter.type`,
   and `emitPatternTest` maps positions to parameter names and shares the named-field `#FIND` chain
   (`emitFieldPatternTests`) with `S{f: p}`. Positional ctors inside record *fields* still refuse —
   `#FIND` renders member content, not a walkable cell ref. Pinned by
   `PositionalCtorPatternsBindByDeclOrder`, `PositionalCtorPatternsRefuseWithoutMetadata`, and
   `PositionalCtorPatternsSeeForwardDeclarations`. **Fixed en route**: `emitPatternTest`'s
   `CellRef tailTemp` was indeterminate on non-spread patterns — `if (tailTemp)` minted a spurious
   `#RANK_TAIL` against a garbage output cell (P15 kind-immutability faults that shifted with code
   layout); it is now value-initialized. Also landed: external `CompilerBindings` now propagate
   their declared `Type` into `resultTypes_` (`binding()`), so `m: Map<K,V>` identifiers keep
   `Opt<V>` payload types instead of degrading to `Opt<any>`; and the parser stores
   `MicroVersionLiteral.text` as the canonical `"@…"` form (`token.text`, not `stringValue`) —
   previously every microversion literal refused preflight's sigil check, so the emit path was dead.
1. **LANDED invariant**: zero `#Choice` for pattern matching — zero choice points on `choiceStack_`,
   arm side effects cannot be destroyed by trailing rollbacks (`#Fail` survives only as the shared
   `cells_->fail` exhaustion fallthrough).
1. **LANDED**: `let Pattern := Expr else Block` lowers through the same
   `preflightPattern`/`emitPatternTest` pair — the initializer evaluates into a subject cell, the
   pattern test branches to the compiled `else` recovery on mismatch (checker requires the else to
   diverge for refutable patterns; statement failure surfaces as `produced=false` + Halt through the
   wrapper). Irrefutable `?x` binds without an else.
1. **LANDED**: `?.`/`??` lower through `#OPT_IS_SOME`/`#OPT_UNWRAP`/`#OPT_COALESCE` host ops on the
   erased-Opt encoding (not `tag == 1`, and not the Track 3B functor-term discriminator — the
   encoding is payload-or-`noneCell`); `scan … with` lowers via `OpcodeKind::ScanPush`/`ScanPop`.

### 5.2 Track 4B: Multi-Arm Plan Lowering & BDI Intention Scheduler (P36) — LANDED

#### Target Files (Track 4B)

- `apps/common/xanadu/vagent/decls.cpp:1223–1297, 2062–2106` (landed: `buildPlanArm` +
  `Name`/`Name$k` clause synthesis)
- `apps/common/xanadu/vagent/executor.cpp` (landed: `runArm` speculative-cursor isolation +
  `!ok`-site intention re-deliberation); `apps/common/xanadu/vagent/meta.cpp` (landed: `runFragment`
  disposes internally spawned cursors); `apps/common/xanadu/vortex/vortex_vm.cpp` (landed:
  `disposeCursor`, bidirectional backtrack owner isolation, detached-eval choice cut)
- `apps/common/xanadu/vagent/meta.cpp:1273–1348, 1395–1455` (landed: `selectClause` + intention
  record fields)

#### Deliverables (Track 4B)

1. **LANDED — Declaration precondition & clause lowering (`decls.cpp`)**: the guard
   `if (!decl.body && decl.planArms.empty())` is live at `decls.cpp:2067`; multi-arm plans lower to
   `Name`/`Name$2`…`Name$M` clauses on `+d.clause` via `buildPlanArm` (`decls.cpp:1223–1297`) and
   the `Plan` case loop (`:2085–2104`); `MetaRuntime::planNamed`/`selectClause` resolve the primary
   arm. Residual: `buildPlanArm` currently binds pattern variables by *renaming* them to goal
   parameter names (`decls.cpp:1246, 1271–1295`) — reconcile with the Track 3D positional
   `TermPattern` binding (emit prologue bindings per the plan's guard/body fragment model).
1. **LANDED — guard/body fragment layout**: each arm emits guard preflight on `+d.grab` and body
   fragment on `+d.spin`; pattern bindings into the body prologue (modulo item 1's reconcile).
1. **LANDED — intra-turn speculative rollback with cursor isolation (`executor.cpp`)**: `runArm`
   (`executor.cpp` plan-step site) mints `m_arm`/`cp_arm`, spawns a fresh `plan_arm` cursor (never
   `exec.cursor`), runs `meta.runFragment`, then `vm.cut(cp_arm)` + `arena.discard(m_arm)` on
   success / `arena.release(m_arm)` on refusal, and `vm.disposeCursor(armCursor)` on every exit
   including the throw path. Supporting VM work: `VortexVM::disposeCursor` unlinks the
   `home+d.cursors` member, erases `cursorPC_`, and clears the serialized Int64 so
   `getCursorOpcode`'s snapshot fallback cannot resurrect it; `backtrack` now refuses owner
   mismatches in both directions (cursor↛detached top, detached↛cursor-owned top);
   `executeOpcodeBody` cuts detached (`nullopt`) evaluations back to their entry choice depth on
   scope exit so pipeline/condition `Choice` points cannot wedge between a caller's own points;
   `MetaRuntime::runFragment` disposes internally spawned cursors so kernel-side runs (guards,
   conditions, arm speculation) stop growing dead `+d.cursors` twins. Regression coverage:
   `VortexLogicTest.DetachedChoicePointsStayIsolatedBothDirections`,
   `VortexLogicTest.DisposeCursorUnlinksTheRankAndForgetsThePc`. Original specification: must not
   run on the shared `exec.cursor` — a deterministic arm `#Fail` can consume choice points *below*
   `cp_arm` (including the per-turn base CP at `executor.cpp:262`), making `backtrack` release a
   mark older than `m_arm` and corrupting `floors_`/`slots_` (`ArenaManifold::release`,
   `arena_manifold.cpp:1674–1766`), while `setCursorOpcode` (`vortex_vm.cpp:340`) redirects
   `exec.cursor` into the stolen alternative. Specify:
   - Run each arm attempt on a **fresh cursor** — pass `std::nullopt` to `meta.runFragment` so it
     spawns one (the `selectClause` guard precedent, `meta.cpp:1341`), so the arm's `#Fail` cascade
     can only consume choice points carrying the arm cursor and is bounded by `cp_arm` (the
     `nullopt`-cursor bypass audited below is the exception to audit, not the norm)
     (`vortex_vm.cpp:330` cursor check).
   - Capture `const auto m_arm = arena.mark(); const auto cp_arm = vm.choiceStack().size();` before
     the attempt.
   - On **every** arm exit — success or failure — execute `vm.cut(cp_arm)` to drop leftover
     arm-cursor choice points (a dead-cursor point would otherwise block later `exec.cursor`
     backtracking via the same top-check).
   - Then `arena.discard(m_arm)` on success (the turn-end invariant requires
     `arena.outstandingMarks() == 0`, checked at `executor.cpp:3354`) or `arena.release(m_arm)` on
     failure, un-staging speculative `+d.outbox` entries. The mark/choice-depth capture and the
     cut-then-discard/release sequence must run under an RAII guard (a `MarkGuard`-style scope exit)
     so a `consumeWork` throw (`arena_manifold.hpp:500`) cannot leak `m_arm` or skip
     `vm.cut(cp_arm)`.
   - **Arm-cursor lifecycle**: the cursor `runFragment` spawns on `std::nullopt` persists on
     `+d.cursors`/`cursorPC_` for the arena's lifetime — today only `compiler.cpp:219–224` unlinks a
     finished cursor and `pruneCursors` (`vortex_vm.cpp:241–260`, called at
     `mesh_actor.cpp:213, 345`) reaps stale ones. Specify disposal (unlink the arm cursor and clear
     `cursorPC_` when it matches) or documented reuse on both success and failure exits.
   - Audit `pushChoicePoint` **and** `backtrack` callers for disengaged (`nullopt`) cursors — the
     two known sites are `runPipeline` (`vortex_vm.cpp:442`) and `evaluateCondition` (`:512`), which
     already pass `std::nullopt` to `executeOpcodeBody`, enabling both nullopt-CP pushes *and*
     `backtrack(nullopt)` pops that bypass the `:330` top-cursor check in both directions. Add a
     pipeline/contract `Choice`/`Fail` regression test covering the audit.
1. **LANDED — intention scheduler arm deliberation (`executor.cpp`)**: the `!ok` site now appends
   the failed clause to the intention's `tried` rank as a `refCell` scalar (the `rankTail`/`link`
   codec `selectClause`'s `tried.contains(clause)` consumes), materializes the set via `+d.step`,
   and calls `selectClause(goalOf(intention), tried, whereFuel, intentionArgs(intention))` *before*
   `faultIntention`. A pick rewrites `plan`/`owner`/`step`/ `faulted`/`ready` and the `bodyName`
   text cell (unlink + relink, the `meta.cpp` `field` precedent) and `continue`s to the next settle;
   exhaustion falls through to `faultIntention(intention, "body")` unchanged. Original
   specification: failure site (the real site is `executor.cpp:3272–3274`,
   `faultIntention(intention, "body")`). Append the failed clause to the intention's `tried` rank
   (the field is minted at `meta.cpp:1446` but never written today) and materialize it into the
   `std::unordered_set<CellRef>` that `selectClause` consumes (`meta.cpp:1273–1278`), then invoke
   `MetaRuntime::selectClause(host, tried, whereFuel, args)` with the **full** argument list —
   `args = intentionArgs(intention)` (the executor-local lambda at `executor.cpp:599–606`, also used
   at `:848, :2625, :2679, :2831, :3121, :3191, :3257, :3267`); omitting `args` makes every
   parameterized goal's guard `ArityMismatch`-refuse. **Ordering vs `faultIntention`**: deliberation
   runs *before* any fault is recorded — on an untried-arm match the re-arm **replaces** the
   `faultIntention` call entirely (no `PlanFailed` event, no `faults++`/`faulted`/`blocked_until`
   write at `executor.cpp:766–781`), because a successful re-selection is not a fault;
   `faultIntention` runs only when `selectClause` finds no untried arm, after which the existing
   faults-cap ladder (`executor.cpp:3038–3095`, `vagent.max_intention_faults`) escalates toward
   `GoalFailed`. **Setter-level mechanics**: `bodyName` is a plain text-cell field — neither
   `setIntentionField` (Int64) nor `setIntentionRef` (refCell) can write it; specify the text-cell
   write path — the landed precedent is `field("bodyName", arena.makeCell(bodyName))` at
   `meta.cpp:1454`. The `tried` rank↔`std::unordered_set<CellRef>` codec is specified (rank cells
   hold clause `CellRef`s; materialize by walking `+d.step`). `host` = the intention's **`goal`
   field cell** (the goal host cell, `meta.cpp:1444` — *not* the `plan` field, which holds the
   clause cell at `meta.cpp:1445`; resolve via the `goalOf` shape at `executor.cpp:2597–2602`) —
   passing `plan` would make `clausesOf(host)` walk an empty `+d.clause` rank so deliberation can
   never find an untried arm; `whereFuel` = the same per-turn budget `selectClause` callers pass
   today (`meta.cpp:1395`). On an untried-arm match: update intention `plan`, **`bodyName`, and
   `owner`** (preventing the `liveName != bodyName` → `"body_replaced"` fault at
   `executor.cpp:3236–3237`), reset `step := 0`, clear `faulted`, set `ready := 1`. The re-armed
   intention executes on the **next settle** — the intention loop is a single pass
   (`executor.cpp:2721–2725`), so "intra-turn" covers rollback + re-selection, not same-turn
   re-execution.
1. **LANDED invariant**: `#CutChoiceDepth` (compiled via `bounded()` = `ChoiceDepth` + `Cut`) cuts
   choice points at statement boundaries, preventing procedural side effects from backtracking.

### 5.3 Track 4C: Map Subscript & Pending Expression Lowering (P31, P37, P39) — PARTIAL

The scalar `Compiler` (`compiler.hpp:158–169`) is a scalar-subset compiler that refuses unsupported
syntax: `preflight` default-refuses at `compiler.cpp:2019–2021` and `emitValue` default-refuses at
`:3124` (r3: cites re-corrected — the r1 anchors pointed at unrelated arms). **LANDED cases already
present**: `Index`, `Map`, `SafeNav`, `Coalesce`, `Tuple`, `MicroVersionLiteral`. Genuinely pending:
`Range`, `For`, `ForBelieves` — the last a **checker-admitted but compiler-refused phantom**
(substrate-blocked; its `default:` refusal is the correct current behavior — see deliverable 1)
(`SoftUnwrap`/`HardUnwrap` landed r3 — `opt?`→gate+`#Fail`, `opt!`→`#OPT_UNWRAP_HARD`+`#OPT_IS_SOME`
`-d.contract` precondition; `While` landed — bounded `ChoiceDepth`-head loop per the design below;
`For` landed for `List`/`CellList` single-binding and `Map` key iteration + `(k,v)` destructuring —
collection-eval-once + `#RANK_SIZE`/`#RANK_AT`/`#MAP_KEYS`/`#MAP_GET` host ops + `scopes_` element
bind over the same bounded loop, `Range` iterables still refused) — real cases must be added at the
default arms (or in the successor emitter).

#### Target Files (Track 4C)

- `apps/common/xanadu/vagent/compiler.cpp:2019–2021, 3124` (the `default:` refusal arms — insertion
  points for pending cases)
- `apps/common/xanadu/vagent/compiler.cpp:1696+` (`Binary` arm region)
- `apps/common/xanadu/vagent/decls.cpp:349–394` + `executor.cpp` (zigzag dispatch classification
  ahead of `metaVerbNameOf`, Track 4C item 6)
- `apps/common/xanadu/vagent/checker.cpp:3652–3656, 806–809, 790–813` (zigzag import allowlist,
  `CellValue`/`ZigzagError`/`Result` type admission, Track 4C item 6)

#### Deliverables (Track 4C)

1. Add real `case` arms for `ExprKind::Range`, `While`, `For` (`ForBelieves` stays refused —
   checker-admitted/compiler-refused phantom pending the Phase-5 query substrate, deliverable note
   below) (`HardUnwrap`/`SoftUnwrap` LANDED r3; `Index`/`Map`/`SafeNav`/
   `Coalesce`/`Tuple`/`MicroVersionLiteral` already have cases) to `preflight()` and `emitValue()` —
   replacing the `default:` refusals. **`While` LANDED** — preflight types it `Unit` (cond pure,
   body `ResultUse::Discard` in the enclosing bounded/pure context) and `emitValue` lowers it per
   the design below; pinned by `VAgentCompilerTest.WhileLoopsUntilItsConditionFails` /
   `WhileWithAFalseConditionNeverRunsItsBody` (block-body side effects retained, choice stack O(1)).

   **Lowering design (derived from the `if` emit pattern, `compiler.cpp:3053–3075`)**: the emitter
   is continuation-passing — `emit(e, out, cont)` returns the entry cell of a graph that reaches
   `cont`; `spin(op, jump(cont))` links ops; `jump(cell)` mints a `Jump`; `gate(cond,onT,onF)` is a
   `Branch`; `cut(depth,onT)` wraps a `#Cut`+`#ChoiceDepth`. A `while` is expressible with **no new
   opcode**: loop-head = a `ChoiceDepth` read cell re-entered each iteration (so `cut(depth)` clears
   that iteration's choice point and the choice stack stays O(1), not O(iterations)); cond emits
   with success→`cut(depth, bodyEntry)` and failure→the outer `continuation` via the `Choice`'s else
   arm; body's `continuation` is `jump(loopHead)` so it re-enters. Emit order: mint
   `readDepth`/`depth`/ `choice`, emit `body` first (continuation=`jump(readDepth)`) to get
   `bodyEntry`, then emit `cond` (continuation=`cut(depth, bodyEntry)`) spinned into `choice`,
   `bindIn(choice, continuation)`, `spin(readDepth, choice)`, return `readDepth`. Result type `Unit`
   (checker `:2878`); termination is fuel-bounded by the VM's per-op `consumeWork`, not a static
   bound. **`For` LANDED (first increment)** — `for x in list do body` over `List`/`CellList` with a
   single binding: preflight scopes `x` via `scopes_`/`localCount_` (element type from `List<T>`),
   refuses destructuring and non-list iterables; emit evaluates the collection once into `collCell`,
   `#RANK_SIZE`→`lenCell`, a 1-based `iCell` counter `Lte`-gates a `ChoiceDepth`-head loop (same
   O(1) choice-stack shape as `while`), `#RANK_AT(collCell,iCell)`→`elemCell`→`copy` into `x`'s
   `localCells_` slot each iteration, body→`iCell+1`→loop-head, exit writes `Unit`. Pinned by
   `VAgentCompilerTest.ForRunsItsBodyOncePerElement` / `ForIteratesAListBindingEachElement` /
   `ForOverAnEmptyListNeverRunsItsBody` — these run under a new `HostHarness` (`WorkerContext`)
   because `#RANK_*` are `#` host ops the bare `ScalarHarness` VM leaves inert. **`For` extended to
   `Map`** — `for k in map` iterates keys (`#MAP_KEYS`→`createList` rank walked by the same
   `#RANK_SIZE`/`#RANK_AT` loop; `forBindings_` now carries `{key,value,overMap}` slots) and
   `for (k, v) in map` additionally `#MAP_GET`s each value into the second slot per iteration;
   destructuring over a non-map still refuses. Pinned by
   `VAgentCompilerTest.ForIteratesMapKeysAndKeyValuePairs`. **`For` extended to inclusive `Int`
   ranges, `by` step and descending included** — `for i in a..b` / `a to b [by c]` iterates
   arithmetically, never materializing a rank: preflight requires a single binding and two or three
   `Int` children (lo, hi, optional step), `forBindings_` gains an `overRange` flag; emit evaluates
   `lo`/`hi`/`step` once (step defaults to literal `1`), runs `curCell` from `lo` advancing by
   `stepCell`, and binds `x := curCell` each iteration on the same bounded `ChoiceDepth`-head loop.
   The continue condition `(hi - cur) * step >= 0 && step != 0` is **direction-agnostic** — it
   admits ascending, descending and stepped forms on the one graph, is inclusive of the endpoint,
   and yields zero iterations when the step cannot reach `hi` or is zero (no count, no division, no
   div-by-zero). Pure `Add`/`Sub`/`Mul`/`Gte`/`Neq`/`And`/`Value`, so it needs **no `#` host op**
   and runs under the bare `ScalarHarness`. Pinned by
   `VAgentCompilerTest.ForIteratesAnInclusiveIntRange` (`1..5`→15, `2 to 4`→3 iters, `1 to 9 by 2`→
   25, `5 to 1 by -1`→15 descending, `5..1` and `1 to 5 by 0`→0 iters). This chose **arithmetic
   iteration over materialize-to-`List`** for the loop path: it keeps `for` self-contained. **The
   Range-as-value question is now RESOLVED toward materialize** — a standalone
   `a..b`/`a to b [by c]` is a first-class `List<Int>` (`2a5896fe`): the `<range>` pseudo-type
   unified into `List<Int>` (it existed only to route for-inference, whose `List` branch already
   binds `Int`), `preflight` types the value `List`, and `emitValue` lowers it to a new
   `#RANGE_LIST` host op that walks `step>0?cur<=hi:cur>=hi` — the loop's
   `(hi-cur)*step>=0&&step!=0` predicate without the multiply, so value and iteration agree. A
   materialized range gets indexing, slicing and nested-`for` free; `for i in a..b` keeps its
   arithmetic loop. Pinned by `RangeLiteralMaterializesToListOfInt`.
   **`str[start..end]`/`str[start to end]` slicing LANDED** — a two-child `Range` index is a slice,
   not a scalar position: the checker (`checker.cpp` Index infer) returns `Str` for a `Str` base and
   the same `List<T>` for a `List`/`CellList` base (map/tuple still refuse), the compiler
   `preflight` preflights the two bounds as `Int` (the `Range` node is consumed as bounds, never
   emitted as a value), and `emitIndex` lowers Str to `StrSlice(str, lo, hi)` — the same 1-based
   inclusive interval single-char `s[k]` uses as `[k,k]`, so negative wrap and the `end == start-1`
   empty / `end < start-1` fail edges come free. **List/CellList slicing LANDED** through a new
   `#RANK_SLICE` host op (`vortex_stdlib.cpp`, beside `#RANK_AT`/`#RANK_TAIL`): `rankElements`→
   vector, StrSlice's bound math (1-based, `N+1+k` negative wrap, `end==start-1`→empty,
   `end<start-1`/OOB→`noneCell` — the same failure channel `#RANK_AT` uses), rebuilt via
   `createList` so the slice never aliases the subject's spine. `emitIndex` lowers it to
   `hostCall("#RANK_SLICE")` like `list[i]`→`#RANK_AT`. Pinned by
   `StringSliceLowersToInclusiveStrSlice` (`"hello"[2..4]`→"ell", `[1 to 2]`→"he", `[3..2]`→"",
   dynamic bound, Map refuses) and `ListSliceLowersToRankSlice` (`[10,20,30,40][2..3]`→s[1]+s[2]=50,
   `[-2..-1]`→70, Tuple refuses). Map/tuple slicing still refuses. **`ForBelieves` is a
   checker-admitted but compiler-refused phantom, substrate-blocked rather than an `emitValue`
   increment** — audited: the parser and checker accept `for believes T do B`, but
   `Term`/`Believes`/`FindAll` marshal to goal cells only inside `decls.cpp`'s declaration/turn path
   (`marshalTermExpr`, `#FIND`/`#SET` hops, `holdsBeliefs`), and solution enumeration runs through
   the `#GOAL_*` backtracking engine + `zigzag::Vlog`/`mesh_evaluator`'s Prolog path — none of which
   exposes a solve→solutions-list result an expression emitter can iterate. Lowering
   `for believes T do B` needs a new expression-context query driver (term→goal lowering +
   per-solution variable capture into `localCells_`), i.e. the belief/term substrate itself —
   Phase-5-scale, correctly deferred. With `While`/`For`(list,map,range) landed, Track 4C's
   scalar-expression lowering scope is otherwise complete; the residual `default:` refusals are
   agent/action/belief forms (`Emit`, `Tell`, `Spawn`, `AwaitTerm`, …) that belong to later phases,
   not this track.

1. **LANDED (r2 correction)**: 1-based indexing is end-to-end — the surface index is already 1-based
   and lowering is identity: `emitIndex` passes the index verbatim into the `#MAP_GET`/`#RANK_AT`
   host calls and string indexing into `ternaryOp(StrSlice)` (`compiler.cpp:3890–3928`, `:3780`),
   and the host ops are 1-based closed-interval (`ByteAt`/`StrSlice`, Track 3A). There is no 0-based
   memory offset in the contract — literal index 0 → `InvalidPosition` (Track 3A item 2).

1. **Tripartite map lookup** (single rule per Track 3B item 4): `map[k]?` lowers to
   `std:map:get(map, key)` branching to `cells_->fail` on the `none` term cell; `map[k]` and
   `map[k]!` lower to `mapGet` with a presence test raising `ActorError::ContractViolation`/
   `KeyNotFound` on `none`; `map.get(k)` materializes `Opt<V>`. Read ops need no channel-directed
   variant — marks live on the *stored* slot cells and restate in place (Track 1C item 5); a lookup
   argument is transient and compares by payload position.

1. **Strict Invariant**: do NOT lower map subscripts via `OpcodeKind::Find` (an $O(N)$ linear scan
   on records); lookup executes the AVL descent along `d.left`/`d.right` ($O(\\log N)$ after Track
   1C item 6).

1. For `map[key] := val`, lower to `std:map:set(map, key, val, marks)` — **channel-directed**:
   `marks` is the bitmask of Track 1C item 5 (bit 0 = key slot holds a cell index, bit 1 = value
   slot holds a cell index), computed per store from the actual payload kind — bit set iff the
   lowering yields a cell index (per P39's channel rule — not a type-name test), clear for
   scalar-payload types; `K` is static so bit 0 follows the checker's `K`, while bit 1 follows the
   per-store channel for value-dependent encodings. Scalar `K`/`V` emit `marks = 0` and take the
   generic `CellValue` path unchanged; cell-backed `V` emits the value's cell index as the payload
   (landed today for `Cell`, `CellList`, `Record` literals, `code"…"` fragments —
   `List`/`Tuple`/`Opt`/`Map` literal lowerings are Track-4C pending). Provenance is lowering-only
   (`std:map` is not importable — Track 1C item 5), so there is no user-facing arity to preserve;
   `buildMapModule`'s `set` binding (`vortex_stdlib.cpp:7438–7452`, `inputParams {root,key,val}` at
   `:7449–7450`) gains the 4th `bindInput`. The same channel-directed marks operand applies at every
   payload write of cell-backed-typed data — the deep-marks discipline of Track 1C item 5:
   `marshalTermExpr` Cell-typed leaves, the `writeValue`-family/`FieldSet`/list-`valueCell` payload
   setters (with mark-clearing on scalar overwrite per the `storeVar` precedent), and the pending
   `List`/`Opt`/`Tuple` construction lowerings (`set_values`/`set_var` are link-encoded and exempt).
   Doc-sync: `vagent-agent-language.md` §10.5's `std:map` section gains the `marks` operand, the `K`
   domain, the full-range `V` rule (admission ≠ immediate storability — `Map<Str, List<Int>>`
   type-checks at formation but stores refuse until the pending lowerings land), the store/read
   contract (reference semantics + the V11 exception-list amendment across *all* V11-attributed
   sites — §8.7, §5.9, §10.5, §13's "Sharing values by reference" refused row
   `agent-language.md:3390`, and §15's "Copy on store" cost bullet `:3476`), identity semantics
   (`==` is root-index identity; copied-out handles go stale across `promote`), the `Map<Cell,V>`
   session-scope note (a rebuild yields a *new* map value — aliases of the stale-shaped map keep the
   stale shape), and the `map.get`/`for` handle-shape rule — plus Track 3B's Opt-materialization
   re-`refCell` rule gains a cell-backed-`V` carve-out (map reads yield the structure root, not a
   ref-box payload); `vagent-metacircular-missing-features.md` §12 row 4's stale `K` set and §8.4's
   missing `K`/`V` domain are synced in the same pass (§12 row 4 fixed in this amendment);
   `vagent-agent-language.md`'s proposal enumerations (`P26–P38`/`P26–P30, P36–P38` at `:10`, `:28`,
   `:34`, `:67`, `:2157`, `:3870`) gain P39, and its §11 register table gains the P39 row with the
   "all twenty-seven proposals" count (`:2159`) bumped, in the same pass.

1. Lower `std:zigzag` calls (`make_cell`, `text_of`, `set_text`, `set_value`, `resolve_dim`,
   `promote`) to the registered `std:zigzag` module ops — `buildZigzagModule`
   (`vortex_stdlib.cpp:5840`, `moduleBuilders_` at `vortex_stdlib.hpp:616`) with impls at
   `:7225–7300` — through the same module-dispatch path Track 4E item 3 specifies for
   `std:hypertime` (one mechanism, two modules). The `#ZZ_*` ops are `OpcodeKind::Nop` names
   dispatched host-side inside `VortexStdLib::call` (`vortex_stdlib.cpp:2899–3023`) and inert in the
   VM (`vortex_vm.cpp:2139–2141`) — lowering emits the host-call form, never raw opcodes.
   Checker-side deliverables (all in `checker.cpp`): widen the import allowlist (`:3474–3476`) to
   admit `std:zigzag`; register the §10.4 signatures in a qualifier-keyed table mirroring
   `std:hypertime` (`:1050–1081`); admit `CellValue`/`ZigzagError` to the `validateType` scalars
   whitelist (`:754–757`) and `Result<T,E>` beside `Opt<T>`/`List<T>` — admitted for signature
   returns only; value-position `Result` use rejects (Track 1C item 5's deferred rule). The
   signature table exposes the §10.4 types; the dispatch adapter marshals `budget: Opt<Int>` →
   `std::optional<std::size_t>`, `set_text`/`set_value`'s `bool` → `()`, and wraps `zzPromote`'s
   return as `Result<MicroVersion, ZigzagError>`; host-side `std::nullopt`/`false` results map to
   the §10.4 error channel (`ZigzagError`/`none`), and `resolve_dim` returns the dimension root's
   `Cell` — dimension roots are manifold cells, no minting (`zzResolveDim`,
   `vortex_stdlib.cpp:7250–7265`). **Call-classification order** *(corrected r2 — the r1 text
   guarded the wrong predicate; cites re-anchored r3)*: `metaVerbNameOf` (`decls.cpp:352`) already
   rejects module-qualified bases (`base.text.find(':')`, `:365–368`), so `std:zigzag.make_cell`
   cannot mint `meta:make_cell`. The live misclassifier was **`isCapacityCall`**
   (`decls.cpp:289–297`): it returned true for *any* `Call` whose callee is `Field` on an
   `Identifier` base — module-qualified (`std:zigzag.make_cell`, `ht.lca`), map methods
   (`m.get`/`has`/`keys`/`len`), opt methods (`o.unwrap()`). `hostVerbOf` (`:381–397`) hoists
   matching `let`/assign inits and `emitSpine` (`:1183+`) routes them to `mintHostStep` (`:541+`),
   minting a `capcall` with `capacity` = base text that the executor can never resolve
   (`executor.cpp:1866–1910`) — a position-dependent mislower in any clause/lifecycle body
   containing a host verb. **Residual — LANDED (r2 follow-up)**: `isCapacityCall` is now a `Lowerer`
   member consulting `capacityNames_` (ctor-populated from `DeclKind::Capacity` names + `extends`
   bases and `Skill` `implements` — the names a `+d.capacity` rank can hold; `Uses` imports are
   deliberately excluded: they lower to `+d.uses`, never `+d.capacity`, and `uses` is member-only so
   the branch could not fire — `decls.cpp:116–132`,`:289–297`,`:1163`); `:`-qualified bases and
   non-capacity receivers (`m.get`, `o.unwrap`, `std:zigzag.*`, `ht.*`) fall through to the scalar
   `run` segment → `emitDeclHead`→`compiler.cpp` `moduleCallee`/`mapMethod` path. Pinned by
   `VagentExecutorTest.MapMethodCallInSpineBodyIsNotACapabilityCall`. Unqualified `make_cell` keeps
   resolving to the landed `std:meta` verb (`decls.cpp:340` → `executor.cpp:1078–1092` —
   scalar-value → int64-index semantics, *different* from §10.4's `Str → Cell`). `resolve_dim` is a
   new name coexisting with the landed `dim_named` (`checker.cpp:1244`, `Str → Opt<Cell>` under
   `std:meta`) — no nominal collision; `std:zigzag.resolve_dim` yields the `Cell`-typed result per
   amended §10.4 while `dim_named` keeps its meta semantics. Checker-side mirror: the zigzag
   signature rows admit `make_cell` **only** under the module qualifier — no hypertime-style
   `!qualifier ||` unqualified admission (`checker.cpp:1124–1163`) — **all six** §10.4 rows are
   qualifier-keyed (calls appear only as `std:zigzag.<name>(...)`; there is no unqualified admission
   for any row), so unqualified `make_cell` keeps the `std:meta` `Cell` signature
   (`checker.cpp:1250`), matching the exec precedence, and `import std:zigzag` is required for every
   row. `CellValue` is admitted as the `{Str,Int,Float,Bool}` scalar-union surface type — §10.4's
   `set_value` signature is its defining use. Doc-sync: `vagent-metacircular-missing-features.md`
   §3.2's proposal sketches still show `Result<DimRef,…>`/`Result<Str,…>`/`Result<Cell,…>` returns —
   §10.4's `Cell`/`Result<MicroVersion,…>` spellings (amended to `Cell` in this change) are
   canonical.

### 5.4 Track 4D: Dynamic Image Spawning Performative (P29, P38) — LANDED

**Status: LANDED.** `image_spawn.cpp`/`image_spawn.hpp` implement the full lifecycle — `spawnCell`
(validate via the `imageRecord.ops` `MetaRuntime::validate` walk → native `zigzag::promote` with
`d.dims`+relocation `extraRoots` → `restateMarkedSlots` P16 restatement → `cachedFold`
`rebuildManifold`) and `spawnVersion` (parse + store-membership check → `cachedFold`), both ending
at `MeshActorRuntime::spawnImage` with `ActorLineage{fold, &store_, fold}` carrying the
`shared_ptr<const Manifold>` `ownedBase` + store `reader`. The cache is a bounded LRU keyed by
`MicroversionId` (`cacheLimit_`); `mayPromote` gates admission and `spawnAdmitted` attenuates the
child grant to the parent's remaining cells/instructions budget (`mesh_actor.cpp`). Verified by
`VagentImageSpawnTest` (MicroVersion/Cell arms, foreign+unlicensed refusal, LRU eviction,
dangling-actor safety).

#### Target Files (Track 4D)

- `apps/vagent/main.cpp:255–292` (landed: `spawnSender`/`spawnRequest.programRef` wiring)
- `apps/common/xanadu/vagent/adapter.hpp:85–115`, `adapter.cpp:140–185`
- `apps/common/xanadu/vagent/executor.cpp:1435–1485, 3426–3440` (landed: `spawn` verb stages a
  member-cell payload; outbox dispatch)
- `apps/common/xanadu/vortex/mesh_actor.cpp:145–193, 837–840` (authorizer-issued grants;
  `redispatch` requires `immutable == true`)
- `apps/common/xanadu/vagent/lineage.cpp:85–188, 240–357` (P16 restatement machinery)

#### Deliverables (Track 4D)

1. Add `spawn image(root: Cell | MicroVersion) -> Result<ActorPid, ActorError>` performative to
   `VagentAdapter`. **No caller-supplied `ActorGrant` parameter** — grants are authorizer-issued
   inside `MeshActorRuntime::spawn` (`mesh_actor.cpp:145–193`), and an "inherited" grant cannot
   satisfy `grant->programRef == request.programRef` for a different image (`:164`). Arbitrary raw
   `Str` is rejected at compile time. Doc-sync note: companion-spec sites still showing
   `spawn image(root, grant)`/`with grant` (`vagent-agent-language.md` ~10 sites incl. its P29
   register row, `missing-features.md`) are updated by P29 — this plan's signature is canonical.
1. If passed `Cell`: validate the image root via `MetaRuntime::validate` (`meta.cpp:506–712`), then
   promote the ephemeral image graph. **Call `zigzag::promote` natively** (as `seedProgramImage`
   does at `lineage.cpp:240–357`) — `zzPromote` (`vortex_stdlib.cpp:7267–7300`) discards the
   `Promoted` twin map that `restateRefSlots` consumes, so pairing `std:zigzag:promote` with P16
   restatement cannot work as written; either the spawn path uses the native API or the stdlib
   surface exposes the twin mapping. `promote → Str → std:hypertime:parse → MicroVersion` is the
   documented conversion before cache keying. Enumerate the full companion §5.2 lifecycle: validate
   → relocation marking/ `extraRoots` → promote → **P16 slot restatement** via the dims-agnostic
   marked-slot sweep in `relocation_marks.hpp` (the sweep home of Track 1C item 5 —
   `restateRefSlots`/`restateScopeArms` at `lineage.cpp:85–188` are the vagent-dims-gated
   *consumer*, early-returning at `:149–152`, not the entry point; `markedRelocationSlots` defined
   at `relocation_marks.hpp:90`, used at `lineage.cpp:186`) → rebuild manifold + cache →
   `MeshActorRuntime::spawn` → P4 wake.
1. If passed `MicroVersion`: resolve and load the immutable microversion directly from the bound
   store spool (`SpanReader`).
1. Anchor the rebuilt `Manifold` in a runtime image cache keyed by `MicroversionId`, bounded (LRU
   cap in cells/manifolds) — an unbounded cache grows without limit across turns. The cache must
   hold **`std::shared_ptr<const Manifold>`** (the `Space::ownedManifold` idiom,
   `arena_manifold.hpp:87`) and the shared ownership must be carried into the spawned actor's
   lineage/context: `ActorLineage.base` is a *non-owning* `const Manifold*` (`mesh_actor.hpp:120`)
   that the child's `ArenaManifold::base_` overlays for its entire life
   (`arena_manifold.hpp:324–327`), so LRU eviction, `unordered_map` rehash moves (`rebuildManifold`
   returns by value), or arena-mark-tied residency (marks govern cells, not `Manifold`s) must never
   free a base a live actor still references.
1. Spawn plumbing: the image-spawn path needs a **new outbox entry kind** carrying the
   `MicroVersion` payload — the existing `spawn` verb stages a member-cell payload
   (`executor.cpp:1435–1485`) and `spawnSender` hardcodes `spawnRequest.programRef`
   (`main.cpp:280–288`); `request.programRef` derives from the `MicroversionId` (e.g.
   `vagent-image:@<id>`). Specify `ActorLineage`: base = the cached image `Manifold`, reader = the
   bound store's `SpanReader`.
1. Child grant: the authorizer issues an **attenuated sub-grant bounded by the parent's remaining
   budget** — `child.maxCells ≤ parent.remainingCells`,
   `child.maxInstructions ≤ parent.remainingInstructions` (proposal Q3, `missing-features.md:1086`)
   — preventing quota multiplication via recursive spawning. The promote-path
   `grant.immutable == false` check is replaced by the real quota (`PromotionBudget::maxOps`);
   reconcile with `redispatch` requiring `immutable == true` (`mesh_actor.cpp:837–840`) via an
   explicit `mayPromote` capability bit carried on `ActorGrant` (home: `mesh_actor.hpp`) — promote
   and migration must not be mutually exclusive.
1. **Plumbing preconditions**: `boundStore_` is currently wired only on the host path
   (`vortex_host.cpp:162`) — actor `WorkerContext`s never receive it, so the `MicroVersion` arm and
   `SpanReader` lineage reader require threading the bound store through actor context creation.
   "Parent remaining budget" is read from the spawning actor's `ActorGrant` consumption counters
   (name the exact fields at implementation); the cache bound is a documented setting (cells +
   manifold count), not a silent constant.
1. The child initializes cooperatively on subsequent runtime turns.

### 5.5 Track 4E: Hypertime Operation Lowering & Chronofilade Dispatch (P38) — LANDED

#### Target Files (Track 4E)

- `apps/common/xanadu/vagent/compiler.cpp` (landed: `MicroVersionLiteral` preflight/emit,
  `#HYPER_CMP` comparison lowering, `std:hypertime` signature table)
- `apps/common/xanadu/vortex/vortex_stdlib.cpp` (landed: `std:hypertime` impls, `#HYPER_*` dispatch,
  `tryParseMv` sigil strip + `resolveMvArg`/`hyperCmp`)

#### Deliverables (Track 4E)

1. ~~Lower `MicroVersionLiteral` expressions~~ — **LANDED**: the lexer canonicalizes `@…` to
   `"@" + MicroversionId::str()` and the compiler copies that cell verbatim (`compiler.cpp`
   `MicroVersionLiteral` emit).
1. ~~Lower relational comparisons between `MicroVersion` values~~ — **LANDED** via `#HYPER_CMP`. The
   checker types every `MicroVersion` comparison `Bool` (`checker.cpp` ~2410), distinct from the
   operand-yielding guard the generic scalar path uses. Ordering goes through
   `MicroversionId::operator<=>` — **not** string comparison, since `str()` is not order-preserving
   (`branchLetters` is bijective base-26: `aa`=27 > `z`=26 ordinally but `"aa" < "z"` lexically;
   unpadded segment numbers invert too). `#HYPER_CMP` decodes both operands and returns the `<=>`
   sign as `Int`; the emit compares that sign against `0` with the surface op → `Bool` for all six
   operators. Verified by `@aa1 > @z1` (true under `<=>`, false under string order).
1. ~~Lower hypertime calls (`lca`, `path`, `parent`, etc.)~~ — **LANDED** in signature-table +
   `#HYPER_*` dispatch (`vortex_stdlib.cpp` `buildHypertimeModule`), subject to the Track 1D
   store-membership validation. The audit surfaced and fixed a latent **`"@…"` sigil decode gap**:
   cells store `"@" + str()` but `tryParseMv`/`parse` never stripped `@`, so every version-arg op
   returned `none` on literal inputs. `tryParseMv` now strips the sigil and all hyper ops route
   through `resolveMvArg`, which additionally resolves the `@HEAD`/`@head` sentinel via
   `boundStore_->primaryCurrentVersion()` — so literal and HEAD arguments now decode correctly.

______________________________________________________________________

## 6. Phase 5: Metacircular Pipeline & Stdlib Migration

**Objective**: Migrate the sovereign `.vagent` standard library modules to harmonized syntax and
deliver the metacircular pipeline via `behavior StagedCompiler` and `agent CompilerCoordinator`
through four cleanly staged sub-phases.

### 6.1 Sub-Phase 5.1: Compiler Passes Migration

Migrate the core compiler passes to harmonized syntax, verified using the C++ bootstrap compiler:

1. `apps/common/xanadu/vagent/stdlib/lexer.vagent`
1. `apps/common/xanadu/vagent/stdlib/parser.vagent`
1. `apps/common/xanadu/vagent/stdlib/ast.vagent`
1. `apps/common/xanadu/vagent/stdlib/expand.vagent`
1. `apps/common/xanadu/vagent/stdlib/resolve.vagent`
1. `apps/common/xanadu/vagent/stdlib/checker.vagent`
1. `apps/common/xanadu/vagent/stdlib/emitter.vagent`
1. `apps/common/xanadu/vagent/stdlib/fragment.vagent`
1. `apps/common/xanadu/vagent/stdlib/decls.vagent`

**Status (r1 correction): these are scaffolds, not migrations.** The nine pass modules are
checker-clean classifier stubs sharing the C++ passes' names — `lexer.vagent` guesses token kinds
per char, `parser.vagent`/`checker.vagent`/`decls.vagent` hold stringly tables, `emitter.vagent`'s
opcode table is stale (57 entries vs the live 68-op enum), `ast.vagent`'s kind tags diverge from
`kR1AstKinds`, and no module declares an `on` clause (agent decls cannot mount; only
`skill`/`behavior` mount). Done-condition per pass: consumes R1 AST cells and produces output
isomorphic to the C++ pass on the test corpus, verified by a parity harness — that work is
unscheduled and is the real content of this sub-phase.

### 6.2 Sub-Phase 5.2: Metacircular Pipeline (`behavior StagedCompiler`) (P28)

#### Target Files (Sub-Phase 5.2)

- `apps/common/xanadu/vagent/stdlib/compiler.vagent`

#### Deliverables (Sub-Phase 5.2)

1. Implement `behavior StagedCompiler` for single-turn intra-file compilation: sequentially executes
   Lexer → Parser → Resolver → Macro Expander → Type Checker → Emitter → Lowerer → Assembler within
   a single `WorkerContext` and `ArenaManifold` — resolve precedes expand because `resolve` produces
   the literal seeds `expand` consumes (`frontend.cpp:15–27`).
1. Mounts `fragment.vagent` for descriptor assembly and link validation.
1. **Bootstrap-verification gate**: `compiler.vagent` is compiled and smoke-executed by the C++
   bootstrap compiler before the sub-phase closes.

**Status: structural orchestrator landed; dispatch residual open.** `compiler.vagent` declares the
five-event turn contract (`CompileRequested`/`StageRequest`/
`StageCompleted`/`CompileRefused`/`CompileCompleted`), the eight-stage dispatch table
(`stage_name`/`stage_module`/`stage_agent`/`stage_count`), and two guarded `on CompileRequested`
clauses that walk all eight stages in-turn — verified end-to-end: a delivered payload drives eight
`StageRequest` emissions plus `CompileCompleted`, and an empty `text` field drives `CompileRefused`
at the lex stage (`VagentExecutorTest.StagedCompiler*`,
`VagentCheckerTest. StdlibCompilerModulesCheckClean`,
`VAgentCognitiveTest.ParseAllStdlibModulesToR1Ast`). Three language gaps surfaced and are recorded
as residuals rather than patched around:

- **Host verbs only lower as top-level spine statements.** `emit` nested in an `if`/`match` arm or a
  `def` body stubs silently at lowering (`emitDeclHead`'s fallback never routes verbs for method
  bodies the way `emitSpine` does for clauses). The walk is therefore spelled as flat guarded
  clauses; giving method bodies the spine+fragment split is the residual that restores
  `compile_source_to_image` as a `def`.
- **Member `def`s are unreachable outside agent scope by design.** `methods = nullptr` in the
  skill/behavior walks is pinned by `VagentLineageTest.MemberDefCallRefusesOutsideAgentScope`;
  behavior-internal flat calls need either a `B.m`-qualified callsite form or an explicit
  internal-dispatch decision — a working per-behavior `methods` table was prototyped and reverted
  when it violated the pinned skill invariant.
- **Cross-module dispatch does not exist.** `import std:compiler:*` are capability gates only;
  `spawn`/`construct` resolve same-program globals. `StageRequest`/`StageCompleted` is the honest
  contract until inter-module def dispatch (or capacity-mediated calls) lands.

### 6.3 Sub-Phase 5.3: Runtime & Decision Modules Migration

Migrate runtime and BDI arbitration modules to harmonized syntax:

1. `apps/common/xanadu/vagent/stdlib/mind.vagent`
1. `apps/common/xanadu/vagent/stdlib/arbitration.vagent` (Utility scoring, intention state machine,
   deadline queue).

**Status (r1 correction): scaffolds, not migrations — and a layer hazard.** Both modules are
fixed-slot toys (`mind.vagent` eight `b*` belief vars, `arbitration.vagent` four `i*` intention
vars) invisible to the engine's real belief banks (`d.clause` ranks) and intention records
(`meta.cpp`). If ever mounted they would shadow, not replace, engine cognition. Done-condition:
rank-based belief/intention stores on `d.*` dims replacing the slot tables — unscheduled.

### 6.4 Sub-Phase 5.4: Swarm Coordinator (`agent CompilerCoordinator`) (P28, P38)

#### Target Files (Sub-Phase 5.4)

- `apps/common/xanadu/vagent/stdlib/coordinator.vagent` — **landed** (stdlib module, checker-clean +
  R1-parseable; smoke-execution blocked, see residuals)

#### Deliverables (Sub-Phase 5.4)

1. Implement `agent CompilerCoordinator` for distributed multi-module compilation: spawns worker
   actors for compilation units (`main.vagent`, `lib.vagent`), workers compile their unit and
   promote to a store microversion, workers send
   `tell UnitCompiled(path: Str, version: MicroVersion)` back to coordinator, coordinator links
   microversions and emits `CompilationComplete(path: Str, version: MicroVersion)` per unit —
   matching the companion `missing-features.md:361,383–385` two-field record. **Status**: the turn
   contract landed — `CompileAll`/`CompileUnit`/`UnitCompiled`/
   `CompilationComplete`/`CompileFailed` events, `agent CompileWorker(path: Str)`, and
   `agent CompilerCoordinator` whose mutually-exclusive `CompileAll` guards spawn one worker per
   unit (`units == 1` → main, `units == 2` → main+lib, `> 2` → honest `CompileFailed`, `<= 0` →
   reset) and tally `UnitCompiled`/`CompileFailed` whenever reports arrive.
1. Preserve Spool-Mesh isolation: zero raw `CellRef` leaks across workers; all coordination occurs
   via strongly-typed `MicroVersion` values. **Holds structurally** — `UnitCompiled`/
   `CompilationComplete` carry `version: MicroVersion`; no cell refs cross decl boundaries.
1. **Bootstrap-verification gate**: `coordinator.vagent` is compiled and smoke-executed by the C++
   bootstrap compiler before the sub-phase closes. **Blocked — three concrete residuals**:
   - **Multi-agent lowering (the headline blocker).** `decls.cpp` refuses a second `Agent` decl per
     program (`decls.cpp:1498`), and `spawn`/`construct` resolve same-program globals only — so
     `CompileWorker` + `CompilerCoordinator` cannot coexist in one lowerable image, and importing
     the module does not merge decls (the frontend compiles one unit; `import` lines are capability
     gates). Distributed compilation needs either multi-agent lowering (N decls → N directory
     members) or member-scoped spawn targets.
   - **Worker→coordinator report channels.** `tell` requires an `Agent` target while `parent` types
     `Opt<Agent>` (checker.cpp `expectType(..., named("Agent"))`), and both tell terms and emit
     payloads marshal through `marshalTermExpr` — literals/terms/records only, no identifiers or
     `MicroVersionLiteral`. `path`/`unit_version` therefore cannot ride `tell` or `emit` today;
     `UnitCompiled` remains the declared contract the coordinator's tally clauses already field.
   - **Dynamic emit payloads.** `CompilationComplete{path, version}` can't echo worker results for
     the same marshal reason; the event is declared, not emitted.

### 6.5 Round-1 Critique Residuals (accepted findings — `…-review/r1-disposition.md`)

Engine-level issues the six-critic round surfaced — recorded, not yet scheduled:

- **`marshalTermExpr` flat `+d.step` encoding is non-injective** (`marshal.hpp:43–97`): compound
  args splice into the parent rank; `+d.marshal` records no arity; distinct nestings collide
  (`g(f(a),b)` ≡ `g(f,a,b)`); `beliefTermEquals`/`termUnifies`/`#FIND` never consult the marks.
  Needs an arity-faithful encoding before term-identity-dependent features (P39 map-`V`, wire codec)
  can be trusted.

- **Canonical-cell `int64` payloads store unmarked** (`compiler.cpp:3783–3801`,
  `executor.cpp:625–715`): `none`/`[]` literals name ephemeral cells through the scalar channel with
  no relocation mark → stale refs across `promote` → `#OPT_*` misreads. Needs a marked-ref channel
  or persistent canonical cells + a promote-boundary test.

- **`d.marshal` is minted lazily but filed in no dimension vocabulary** (`marshal.hpp:89` vs
  `lineage.hpp:46–82`): unfiled session mints fork fold resolution across seal/regenesis — file it
  beside the other vagent dims. **LANDED**: `d.marshal` added to `kMetaDimensionNames`
  (`lineage.hpp`) — verified it was the only unfiled lazily-minted `d.*` dim (cross-checked every
  `findOrMintDimension("d.*")` call site against the three filed arrays);
  `FilingFilesTheWholeVocabularyOnce` now sweeps and resolves it on the filed fold.

- **Spawn-grant attenuation gap**: only the `spawnImage` path attenuates against parent budget
  (`mesh_actor.cpp:183–249`); ordinary `spawn` passes `parentBudget=nullptr`
  (`mesh_actor.cpp:150–155`) — recursive spawn multiplies quota. Also: `units > 2`-style fixed
  ceilings violate the no-arbitrary-ceilings rule; bounds must derive from grants.

- **Pass-module vocabulary divergence**: `.vagent` modules re-encode engine tables (ast kind tags vs
  `kR1AstKinds`, 57-opcode table vs 68-op enum, keyword subsets, precedence tables, a fourth
  meta-verb list) — migration must source these from the canonical cell-resident vocabularies, not
  parallel stringly copies.

- **`emitSpine` does not recurse** (`decls.cpp:1157–1242`): nested host verbs inside `if`/`match`
  arms need recursive segment splitting, not just reuse for `def` bodies.

- **Residual→milestone tags**: the quine path needs qualified-def dispatch + nested-verb lowering +
  pass-module reshape; the swarm path additionally needs multi-agent lowering, dynamic marshal
  channels, and the `tell`/`Opt<Agent>` target fix. The two are not the same blocker set.

- **Bool-valued negation function (user-directed, r1-followup) — LANDED**: `not flag` yields `Unit`
  (goal-negation); Bool→Bool negation is the `bool_not(b: Bool): Bool` builtin, not an operator.
  `#BOOL_NOT` is a Vortex-stdlib host op in `vortex_stdlib.cpp` — strict domain (int64{0,1} or
  bool{true,false} flip; every other payload, including coercible strings, refuses with an empty
  result) — exported as `std:logic/bool_not` via `exportSymbol` in `buildLogicModule`, registered in
  the checker builtin table (`{Bool}→Bool`, `TypeMismatch` on non-Bool), and lowered by
  `compiler.cpp` to a `#BOOL_NOT` `hostCall` — the same op the stdlib export services, so every
  surface shares one implementation. Prefix `!` stays generation/unwrap (NOT free); `!`-cut remains
  descoped. Tests: `VortexStdLibTest.BoolNotFlipsStrictlyAcrossPayloads` (runs under both the
  checked-in image and the C++ bootstrap — the image was regenerated via
  `VORTEX_STDLIB_OUT=<empty-dir> make stdlib-image` then swapped into `assets/vortex-stdlib`; note
  `--out` requires an empty/nonexistent dir, so the checked-in asset cannot be regenerated in
  place), `VAgentCompilerTest.BoolNotExecutesThroughTheVm`,
  `VagentCheckerTest.BoolNotTypesBoolToBool`.

- **`stage_*` defs in `compiler.vagent` are dead code** — the walk hardcodes the table; wire the
  clauses through the defs or delete them. **RESOLVED — deleted**: member `def`s are unreachable
  outside agent scope (`MemberDefCallRefusesOutsideAgentScope`) and emit payloads marshal
  literals/terms/records only, so `stage_name(0)` could never appear in a `StageRequest` — the four
  accessors were unreachable dead parallel copies of the walk's inline table. Removed; a comment
  records why the table lives only in the literals. `StagedCompiler*` +
  `StdlibCompilerModulesCheckClean` + `ParseAllStdlibModulesToR1Ast` pass.

- **`#MAP_SET` marks operand under-marks cell-index payloads** (r2 vortex+codebase, verified
  `compiler.cpp:2368–2372`/`:2801–2805`/`:3889–3893`) — **PARTIALLY LANDED**: `payloadMayBeCellRef`
  (`compiler.cpp`) now computes the bitmask per payload kind at all three `#MAP_SET` sites
  (`emitHostCall`, `map[k] := v`, `emitMapLiteral`):
  `Cell`/`CellList`/`Map`/`Tuple`/`List`/`Any`/`Bottom` mark (r3 codebase MAJOR-1: `Bottom` is
  inferred-only — `term.field`/unknown-`Code` `run` payloads can be cell indices, so it marks like
  `Any`, including as an `Opt` argument); `Opt<V>` marks iff `V` can carry a cell index (nested
  `Opt` always — its none arm is the ephemeral `noneCell`); definite scalars
  (`Int`/`Float`/`Str`/`Bool`/`MicroVersion`/`Range`) stay unmarked because `syncMark` decodes the
  bits as a `CellRef` and a marked scalar int64 could alias an ephemeral index. Pinned by
  `VAgentCompilerTest.MapSetMarksReflectPayloadCellChannels` (List/Map/nested-Map values → 2,
  `Opt<Cell>` → 2, `Opt<Int>`/Int → 0). **FieldSet channel landed**: `#SET` gained an optional
  fourth marks input (`fieldSetMarkValue`, `foreign_op_handle.hpp`) — the compiler binds
  `payloadMayBeCellRef(right)` at owner-field `:=` lowering (`compiler.cpp` ~:2906), the VM marks
  the resolved master slot after `writeValue` with the same mint-gate/stale-clear discipline
  (`vortex_vm.cpp` ~:972), and `meta.cpp` registers both the legacy 3-input and new 4-input shapes.
  Pinned by
  `FieldSet{MarksLicensedCellPayload, LicenseAndClearDiscipline,MarkedPayloadPromotesAndRestates}`
  (VagentMarksTest; real `promote`→`restateMarkedSlots` boundary) and
  `VagentExecutorTest.BehaviorCellFieldWriteCarriesRelocationMark` (end-to-end `c := ev.h` on a
  mounted behavior). Promote-boundary coverage now exists for both real channels —
  `VagentMarksTest.MapSetMarkedPayloadPromotesAndRestates` drives
  `stdlib.mapSet`→harvest→`promote`→`restateMarkedSlots`→twin check, and
  `FieldSetMarkedPayloadPromotesAndRestates` the same for `#SET`. **`writeValue`/`set_value` audited
  safe**: `CellValue` (`vortex_core.hpp:30`) is `variant<string,double,int64_t,bool>` — no
  cell-reference variant — and the checker types `set_value`'s `val` param as `CellValue`
  (`checker.cpp:1188`), so no `Cell`-typed value can reach the channel-blind `writeValue`; cell
  indices only travel the `Cell`/OpHandle channels (FieldSet, `#MAP_SET`, bindInput/bindOutput wings
  — all marked). **Residual**: list `valueCell` constructors and `marshalTermExpr`/host-step
  cell-valued leaves — both blocked on the pending `List`/`Opt`/`Tuple` and cell-leaf lowerings —
  plus nested-content restatement (a marked List head is restated, but cell refs *inside* the list's
  elements need the harvest walk to reach them) and the P16 manifest inventory widening. **r3 zigzag
  MAJOR-1/2 (verified, dispositioned)**: the classifier has a known hole — every `Opt`'s none arm is
  `int64(noneCell())`, an ephemeral ref, for *any* `V`, so `Opt<scalar>` payloads store `none`
  unmarked → stale across `promote` → `#OPT_IS_SOME` misreads. Deeper:
  `noneCell()`/`emptyListCell()` are lazily minted **per arena** (`vortex_core.cpp:363–381`), so
  even a *marked* sentinel restates to a persistent twin that never `==` the fresh per-arena mint —
  `#OPT_*` identity guards miss, `head == emptyListCell()` guards miss, and a `[]` twin makes
  `listToVector` fabricate `["[]"]` while `pushBack` links onto the shared sentinel. **Marks cannot
  heal sentinel identity** — the only remedies are persistent canonical cells or a scalar sentinel
  (the `storeVarRef` `int64{0}` precedent); `Opt<scalar>` deliberately stays unmarked until then
  (marking adds `Some(scalar)` alias risk without healing the none arm). Also queued: a
  promote-boundary test for the map channel (ledger-required, currently only synthetic fixtures) and
  the `types_.at`→find-or-mark fallback (applied).

- **`byte_at`/`str_to_int` three-way type inconsistency** (discovered, decision-blocked): the
  checker types both `Opt<Int>` (`checker.cpp:1082,1087`, since `0a9369ff`), §10.1 documents
  `Opt<Int>` (none on failure), but the compiler scalar-types them `Scalar::Int` +
  `resultTypes_=Int` (`compiler.cpp:1467,1496`) and the VM ops **backtrack/fail** on bad input
  (`vortex_vm.cpp:1989-1997,2047-2068`) rather than producing a `none` cell. Consequence:
  `byte_at(s,i)?` passes the checker (`Opt<Int>` unwraps to `Int`) but the compiler refuses —
  `value != Scalar::Opt` → "unwrap requires an Opt operand" (`compiler.cpp:998`). No test exercises
  the unwrap (latent). Resolution needs the intended semantics decided: (a) ops produce `none` →
  compiler scalar→`Scalar::Opt`/`resultTypes_→Opt<Int>` **and** VM ops emit `noneCell` not fail; or
  (b) ops fail-on-bad-input → checker `Int` not `Opt<Int>` (the `let b: Opt<Int>` assignment still
  works via `Int`→`Opt` promotion). Picking either unilaterally would break the other two layers.

- **Phase-5.1 parity oracle prerequisites — both resolved.** (b) the C++ marshal is
  kind-and-field-faithful — `kR1AstKinds` carries every emitted tag, all 19 `DeclKind`s have
  distinct `decl.*` tags, `marshalAstToR1` is total over all 71 `ExprKind`s, and `Expr`+`Decl`
  optional fields/`contracts`/`goalClauses`/`SourceLocation` line+col round-trip
  (`VAgentR1AstTest.*`; only `offset` remains unmarshal, consistent across both). (a) the `.vagent`
  cell-structure I/O surface — **owner decision: extend `std:meta` verbs** — is now implemented:
  four generic dim-structure verbs `link_of(cell,dim)`/`links_of(cell,dim)`/
  `set_link(cell,dim,val)`/`append_link(cell,dim,val)` resolve a dimension name through `dimNamed`
  and read/write first-links, walk dim ranks, and rank-append
  (`MetaRuntime::linkOf/linksOf/setLink/appendLink`, `executor.cpp` `meta:` dispatch, `checker.cpp`
  signatures + reserved names, `decls.cpp` `kVerbs`, `checker.vagent` `is_impure_call`). Together
  with the existing `make_cell`/`value_of`/`label_of`/`set_var`/
  `var_of`/`dim_named`/`grab_of`/`step_of`/`values_of`/`set_values`/`clauses_of`, a `.vagent` pass
  can author and read the full R1 schema — kind tag (cell content via `value_of`), `+d.name` text
  (`label_of`/`link_of`+`set_link`), children (`grab_of`/`step_of` chain or `set_link`), `+d.values`
  annotations, and `+d.vars` records (`set_var`/`var_of`, enumerated via `links_of(node,"d.vars")`).
  Verified by `VagentExecutorTest.StdMetaCellStructureVerbsReadAndWriteDims` (method-level) and
  `StdMetaCellStructureVerbsLowerFromVagentSource` (end-to-end lowering+dispatch). **Both runtime
  blockers below are now FIXED and verified** — a `.vagent` pass can author, link, and read the full
  R1 schema end-to-end. **`.vagent` R1-reader attempt resolved the `#ZZ_*` mystery into two distinct
  bugs, both now landed.** (1) *Import-alias lowering — FIXED:* `moduleCallee` only recognized
  literal `std:zigzag.make_cell` spellings (base containing `:`), so `import std:zigzag as zz` +
  `zz.make_cell(...)` fell through to `emitRun` and emitted no `#ZZ_*` op — the checker resolved the
  alias but the emitter did not. `FragmentContext` now carries a `moduleAliases` map (canonical
  path→itself, `as` alias→canonical) populated from `Program::imports` in the `Lowerer`, and
  `moduleCallee` resolves the qualifier through it. Verified by
  `VagentExecutorTest.ZigzagOpsExecuteInAgentClause` (`out := zz.text_of(zz.make_cell("hi"))` →
  `"hi"` in an agent `on` clause). (2) *Meta `Opt`/`Cell` result marshaling — FIXED:* two defects,
  both corrected in `executor.cpp`. (a) `bindVal` routed any `int64` satisfying `arena.contains(n)`
  through `storeVarRef` — a relocation-marked cell *reference* — while scalar `:=` assigns store a
  plain `int64` scalar cell, so `Cell`/`Opt<Cell>` meta results (`make_cell`, `link_of`, `grab_of`,
  `values_of`, `var_of`, `step_of`) landed as refs `zz.*` ops could not `toInt64` (`zz.text_of` read
  `""`). Meta verbs return *local* AST cells — not cross-boundary referents like `spawn`/`adopt`
  (which correctly use `storeVarRef`/`refTypedResult` on their own paths) — so `bindVal` now always
  calls `storeVar`, matching scalar-assign semantics. (b) `Opt`-returning verbs encoded none as
  `int64(0)`/`""`/`0.0` but `#OPT_IS_SOME`/`#OPT_COALESCE`/ `#OPT_UNWRAP` compare `args[0]` against
  `noneCell()` (`vortex_stdlib.cpp:3303`), so `??`/`!` read none as *engaged*. Every
  optional-returning dispatch site now routes through `optCell`/`optStr`/ `optDouble` helpers that
  emit engaged→payload (`int64` cellref for `Cell`/`code`, the scalar for `Str`/`Float`) and
  none→`int64(noneCell())` — the canonical erased-Opt encoding; `value_of`'s `any` none likewise
  yields `noneRef` (not `0`, which collides with a real `Int 0`). Verified by
  `VagentExecutorTest.MetaCellResultReadsViaZigzag` (meta `make_cell` → `zz.text_of` → `"alpha"`)
  and `StdMetaOptionalReadsCoalesce` — a full R1-shaped node built via `zz.make_cell`+`set_link`/
  `set_values`/`set_var`, then every `Opt` read (`label_of`/`values_of`/`grab_of`/`var_of`) consumed
  through `??` for *both* engaged and none arms. **Newly-characterized binding rule:** host-verb
  results are agent state and must bind to a declared `var`, never a `let` —
  `let x := hostVerb(...)` hoists a host step that writes *agent* var `x` via `bindVal`, but the
  compiler registers `x` in `localReferences_`/`localCells_`, so a later `x ?? d` reads the
  never-written fragment-local and yields `""`. The working pattern is `var x: Opt<T> := none` then
  `x := verb(...)`, `y := x ?? d`. One residual stands: `Opt`/`List`-returning verbs still only
  lower as bare statement RHS — wrapping the *call itself* in `?`/`??`/call-arg breaks `hostVerbOf`
  hoisting, so unwrapping must go through a `var` intermediate (the pattern above), not
  `f(label_of(c) ?? d)`. `emitSpine`'s segment-local `let` scoping is the same root cause and is now
  understood, not a separate blocker. Baseline comparison: the 34 remaining `Vagent*`/`StdMeta*`
  failures are the pre-existing actor-lifecycle/adapter set, unchanged by this work. **Traversal
  enabler landed — `zz.follow`:** meta verbs are top-level-only (`hostVerbOf` matches clause-spine
  statements, never `def` bodies/loops/nested expressions), so they cannot walk the R1 grab→`step`
  child chain iteratively. `zz.*` ops *are* expression-level and compose in `while`/`for`/recursion,
  but `#ZZ_STEP` returns `int64(noCell)` for an absent link — a sentinel the `Opt` contract cannot
  distinguish from an engaged cellref, and it is shared with the zigzag UI cursor ops so it cannot
  be re-encoded. Added `#ZZ_FOLLOW`/`zz.follow(cell, dimname) -> Opt<Cell>` (`vortex_stdlib.cpp`
  dispatch, `compiler.cpp` `kCalls`, `checker.cpp` signature): it resolves the dim name via
  `zzResolveDim`, reads the Posward link, and encodes engaged→cellref / absent→`noneCell`. One op
  covers every single-link read the meta verbs provide —
  `follow(c,"d.grab")`/`"d.step"`/`"d.name"`/`"d.values"` — in expression position.
  `VagentExecutorTest.ZigzagFollowWalksDimChainInLoop` builds a `grab→step` chain via `set_link` and
  walks it in `while cur != none do { cell := cur!; …; cur := zz.follow(cell,"d.step") }`,
  collecting `zero,one,two,`. **Traversal probe results (this session, verified by focused tests):**
  the full R1 *read* surface is nearly reachable with `zz.follow`+`zz.text_of` alone — a ZigZag rank
  is just a same-dim Posward link chain (`RankView::operator++` follows `linked(cur,dim,dir)`), so
  `+d.vars` records enumerate by looping `follow(rec,"d.vars")` (record text = key via `zz.text_of`,
  value via `follow(rec,"d.values")`); children walk `follow(node,"d.grab")` then
  `follow(c,"d.step")`. Only `line`/`col` are `int64` scalars (`zz.text_of`→`""` — they need a
  value-read op or stay excluded from structural parity); `binding`/`name.N` are text cells and
  `guard`/`recovery`/`scope`/`recipients`/`deadline` are sub-AST nodes needing recursion or a
  key→shape table. **Two `.vagent` execution constraints now characterized:** (1) `var` is
  member-level only — `def`/`on` bodies take immutable `let` locals plus `:=` assigns to agent
  `var`s, so mutable loop cursors/accumulators must be agent `var`s; (2) recursive `def`s are
  **non-reentrant** — a def that reads a param both before and after a nested call sees the deepest
  value (self-recursion consuming the param before recursing, e.g. a chain `count`, works; mutual
  `Int` recursion works; the grab→`step` tree walk returned `a1[a1[a1[],],]` because `walk`'s `node`
  was clobbered). **Mechanism, verified this session
  (`MemberDefDispatchHandlesForwardRefsAndSafeRecursion` + factorial/order probes):** it is *not*
  the parameter binding that is shared — `RunCall` mints a fresh `+d.vars` varCell per param per
  call and `Return` restores the caller's vars head (`vortex_vm.cpp:1144-1163,1799-1802`). What is
  shared is the **compile-time temporary cell**: `temporary()` (`compiler.cpp:2368`) mints a fixed
  arena cell baked into the fragment's opcode graph, so every invocation of the same `def` —
  recursive or not — reads and writes the same temp. A value staged in a temp before a nested call
  (e.g. `n` resolved for `n * fact(n-1)`) is overwritten by the inner call's use of that same temp,
  and the combining op reads the clobbered cell after `Return`. The reentrancy fix is therefore
  per-invocation temp storage (spill live temps to the activation frame, or address them
  frame-relatively), *not* param isolation. Iterative algorithms or that fix are required. A
  `List<Cell>` explicit-stack probe compiled but produced empty output. Correction to an earlier
  read: `#RANK_AT`/`#RANK_SLICE`/`#RANK_TAIL`/`#RANK_SIZE` **are** implemented
  (`vortex_stdlib.cpp:3345+`) and already serve tuple destructuring and `for x in list` — they read
  *rank-shaped* lists via `rankElements` (self-headed `e0 -step→ e1…` or container-head
  `-grab→ e0`). The gap is the *producer* side, now confirmed by a `List<Int>` probe:
  `xs := xs ++ [10]` ×3 then `n := xs[2]` left `n` at its `0` init — `++` list concat does not
  materialize a rank list `#RANK_AT` can index (the scalar `++` path refuses non-`Str`, so list
  concat either faults or lowers to a non-rank shape). Iterative stack via `List` is blocked on a
  working concat/list-literal→rank producer. **Traversal UNBLOCKED — `zz.set_link` + the ZigZag
  cell-chain stack (this session):** added
  `#ZZ_SET_LINK`/`zz.set_link(cell, dimname, target) -> Bool` (`vortex_stdlib.cpp` dispatch,
  `compiler.cpp` `kCalls`, `checker.cpp` signature) — the name-keyed Posward link-write counterpart
  of `zz.follow`, resolving the dim via `zzResolveDim` and returning `Bool` success. With
  `zz.make_cell` + `zz.set_link` + `zz.follow`, `.vagent` builds an explicit **cell-chain stack**:
  each frame is a fresh `make_cell("stk")` whose `d.step` links to the previous top and whose
  `d.values` holds the payload `Cell`, with a sentinel `bottom` cell marking empty. Iterative DFS in
  a single `on`-clause frame (mutable agent `var`s — no recursion, no `List`) pops by
  `top := follow(top,"d.step")!` *before* pushing children so they stack on the remaining chain.
  `VagentExecutorTest.ZigzagCellChainStackWalksTree` builds a `root.grab→A, A.step→B, A.grab→a1`
  tree entirely through `zz.set_link`, walks it, and collects `root,B,A,a1,` — proving read *and*
  write composition in `while` loops. **The first real `.vagent` R1 AST reader is BUILT and verified
  (this session):** `VagentExecutorTest.R1ReaderDumpsExprPreOrder` marshals a parsed `1 + 2 * 3` via
  `marshalAstToR1` into the harness arena, links the root onto the agent cell (`agentCell.d.r1ast`),
  and runs a `.vagent` agent that DFS-walks the grab→step child chain via the cell-chain stack —
  emitting `kind[:name]` pre-order into a var. A C++ reference walker over the same cells produces
  the identical string (`binary:+,binary:*,lit.int:3,lit.int:2,lit.int:1,` — children pop
  last-sibling-first because they push forward onto the stack). **This establishes the
  pass-migration parity harness:** marshal an AST/decl/program into the arena → inject the root cell
  onto the agent → `.vagent` reads it with `zz.follow`/`zz.set_link`/`zz.text_of` → compare against
  a C++ reference walker. The reader currently covers the structural child spine
  (`d.grab`/`d.step`), `d.name`, **and the `+d.vars` keyed-record walk** —
  `VagentExecutorTest.R1ReaderDumpsVarsRecords` marshals `for i in xs do i` and reads the for-node's
  vars rank via `follow(node,"d.vars")`→first record, `follow(rec,"d.vars")`→next (same rank dim),
  `text_of(rec)`=key, `follow(rec,"d.values")`=value, emitting `line=,col=,binding=i,` in marshal
  rank order — no new op needed. **`int64` scalar payloads now read too:** added
  `#ZZ_INT_OF`/`zz.int_of(cell) -> Opt<Int>` (`vortex_stdlib.cpp` dispatch reading `arena.asInt64`,
  `compiler.cpp` `kCalls`, `checker.cpp` signature) — engaged→ the int64 payload,
  non-scalar/absent→`noneCell`, matching the `#OPT_*` contract. The vars test now classifies each
  record's value (`zz.int_of`→`int:N`, else `zz.text_of`→`text:val`) and matches a C++ reference
  walker exactly (`line=int:1,col=int:1,binding=text:i,`). **The `.vagent` R1 read surface is now
  field-complete AND proven end-to-end on a whole program:**
  `VagentExecutorTest.R1ReaderDumpsProgramFieldFaithful` marshals a real
  `module/event/predicate/agent{on}` program via `marshalProgramToR1`, injects the root, and runs
  one `on`-clause DFS that emits `kind[:name][|type][vars],` per node — vars values classified as
  `i<int>` (`zz.int_of`), `a<kind>` (sub-AST cells detected by their `+d.name` link, which every AST
  node carries and bare text cells lack), or `t<text>` — matching a C++ reference dump
  byte-for-byte:

  ```text
  program:demo→decl.agent:A→decl.handler:Tick[trigger=aident]→block→ decl.predicate:weather→param:s|Str→decl.event:Tick
  ```

  (208 chars). **Sub-AST vars values are now recursed into iteratively** — the vars scan pushes any
  value carrying `+d.name` (guard, recovery, trigger, initializer, scope…) back onto the same
  cell-chain stack (`make_cell`→`d.step`→top, `d.values`→node,
  `top := if vnm != none then sn else top`), so they pop after the spine children in reverse
  vars-rank order and their own `d.grab`/`d.step` spines recurse the same way — no def reentrancy
  needed. The fixture's `on Tick where 1 < 2` handler now produces a `guard` (binary, with lit.int
  children) and a `trigger` (ident) sub-AST, both expanded as full node lines; pinned by
  `guard=abinary`/`trigger=aident` markers plus the `binary:<`/`ident:Tick` expansions. **The write
  surface is now proven too:** `VagentExecutorTest.VagentWritesVarsRecordsOntoAstNode` has `.vagent`
  mint vars records (`zz.make_cell(key)` → record text, `zz.set_link(rec,"d.values",val)` → value
  cell) and append each onto a node's `+d.vars` rank by tail-walking `follow(x,"d.vars")` then
  `zz.set_link(tail,"d.vars",rec)` — the same shape `varsRecord(mint)` produces. Records carry no
  `+d.owner`, so they are unscoped and `varsRecord(...,false)` reads them back byte-identically
  (`annot→"resolved:Int"`, `note→"beta"`) alongside the marshal-time `line`/`col` records. This is
  the annotate/transform capability resolve-stamping and type-annotation passes need. Int-scalar
  record values still need a `CellValue`-typed `zz.set_value` path (its arg is `CellValue`, not a
  bare `Int` literal). Remaining `#ZZ_*` dim ops
  (`step`/`insert`/`unlink`/`link`/`delete`/`clone_chain`/`duplicate`) are lowered in `kCalls` but
  lack checker signatures — expose individually once each return type is pinned.

- **First real `.vagent` pass landed — `AstVocabularyValidationPass`** (this session): a
  `behavior`-shaped `on Probe` clause walks a C++-marshaled program AST via the cell-chain stack
  and, for each node, membership-tests its kind tag against the canonical `+d.ast.kinds` rank that
  `ensureR1AstVocabulary` files (91 `kR1AstKinds` entries). It emits `kind:ok`/`kind:MISS` and
  matches a C++ `std::find(kR1AstKinds)` reference byte-for-byte — a spliced `zzz.bogus` leaf is
  correctly reported `MISS` while every real decl/param/block tag is `ok`. This is the first
  end-to-end pass migration: read surface + rank-walk + string membership + verdict emission, all in
  `.vagent`. Two `.vagent` lowering constraints surfaced and are now pinned for pass authors:

  - **Host-verb calls cannot nest inside compound expressions.**
    `inc := if zz.text_of(vc2) == kind then 1 else 0` silently produced empty `out` — the
    `zz.text_of` call as a `==` operand inside an if-condition faults mid-clause, and a faulted
    clause discards its pending `out` var writes (outcome still reports `"ok"`). Hoisting to
    `t2 := zz.text_of(vc2)` then `t2 == kind` works. Rule: bind every `zz.*`/host-verb result to a
    `let`/`var` before using it in `==`, `+`, `++` or an if-condition.
  - **Comparisons are not `Bool`-valued — combine them with goal `&`/`|`, not `and`/`or`.**
    `and`/`or` are the Tier-2 `Bool` operators (both operands must already be `Bool`); every generic
    comparison yields its *right operand's* type (`Str==Str` types `Str`), so `a == b or c == d`
    fails the frontend (`'and'/'or' require Bool operands`) while `(x == y) & (p == q)` and
    `a == "" | b == c` work — `&`/`|` are the goal-directed combinators that consume comparison
    success/failure. With the Bool-truthiness gate (§10.1) a bare `Bool` works in condition
    positions, so `== true` wrappers are redundant there — and `== false`, `!= true`, `!= false`
    remain goal traps: they compare-then-gate rather than express Bool negation. Keep loop guards to
    a single comparison and prefer nested if-else over boolean chains for classification.

- **Second real `.vagent` pass landed — `DeclCatalogPass`** (this session): a spine-only DFS (decls
  never hide in `+d.vars` sub-ASTs) emits `kind:name` for every `decl.*` node, filtered by a
  `is_decl` **member `def`** — a 19-branch nested-if classifier over the canonical `kR1AstKinds`
  `decl.*` tags, i.e. the correct version of the classifier role `ast.vagent`'s stale invented tags
  (`lit.cell`, `dot`, `decl.method`, `decl.param`) diverge from. Member-def dispatch works:
  `isd := is_decl(kind)` is called per-node inside the `while` walk. The emission computes `piece`
  (kind + `:name` + `,`) *before* the `if isd == true` block so the block holds only a pure-`Str`
  append — no host-verb inside the nested statement-`if`. Matches a C++ `decl.*`-prefix reference
  byte-for-byte over a real `module/event/predicate/agent{on where}` program (`decl.agent:A`,
  `decl.handler:Tick`, `decl.event:Tick`, `decl.predicate:weather`, …). This is the declaration
  index — the env-construction artifact resolve's scope walk consumes. Note `#MAP_GET` returns
  `Opt<any>` (not `Opt<Str>`), so `Map`-valued symbol tables fault on `!`-unwrap in this harness; a
  cell-rank symbol table (proven `make_cell`/`set_link`/`follow`/`text_of`) is the reliable
  substrate for resolve.

- **Third real `.vagent` pass landed — `ResolveIdentsPass`** (this session): the first resolve
  slice. Walk1 spine-DFS collects every `decl.*` node's `name→kind` into a **cell-rank symbol
  table** — entries are `zz.make_cell(name)` cells chained `+d.step`, kind text under `+d.values`,
  prepended so the newest binding is found first (last-visited-wins, matching C++ `resolve`'s
  innermost-scope shadowing). Walk2 re-walks the **full field-faithful tree** (spine children
  last-sibling-first, then `+d.vars` sub-ASTs in reverse vars-rank order) and, for each `ident`
  node, rank-walks the table comparing `text_of(entry) == iname`, keeping the first match — emitting
  `name=boundKind` or `name=MISS`. Over a real
  `module/event/predicate/goal/agent{on where; plan…believe}` program it resolves the `on`-trigger
  `ident:Tick` (a `+d.vars` sub-AST) through the member-decl collision to `decl.event` — the
  top-level event visited after the agent's `decl.handler:Tick` — and the `adopt Work()` call callee
  `ident:Work` to `decl.goal`, byte-for-byte against a C++ `std::map` last-wins reference.
  `believe weather("fog")` and `plan … for Work` produce no `ident` nodes (goal-patterns and
  believe-clauses carry their refs as names/patterns, not `Identifier` exprs) — call-callee idents
  are covered because `namedCall` marshals the callee as an `ident` child. Two more pass-authoring
  constraints pinned: **every generic comparison (`<`, `<=`, `>`, `>=`, `==`, `!=`) yields its right
  operand's type, not `Bool`** (`Str==Str` types `Str`; only `MicroVersion` comparisons yield
  `Bool`), so a `Bool` binding must wrap the comparison in `if … then true else false` — conditions
  themselves are lenient (`condition()` only gates decl-level `where`/`when`), but
  `var b: Bool := x == y` is a `TypeMismatch`; and the first-match guard uses nested statement-`if`
  (`if matchf == true then { if found == "" then { … } }`) since `&` is goal-directed — it sequences
  successes but produces no `Bool` value a `var` binding can consume.

- **`@…` MicroVersion literal cannot round-trip through `std:hypertime`** — **RESOLVED `6cf3919b`**
  (decision option b): `tryParseMv` now strips the `@` sigil before `MicroversionId::parse`, and a
  new `resolveMvArg` member resolves the `@HEAD`/`@head` sentinel via
  `boundStore_->primaryCurrentVersion()`; all `#HYPER_*` version-arg ops route through it, so
  `parent(@2a4)`/`to_str(@HEAD)` decode correctly (previously every version-arg op returned `none`
  on literal cells). `#HYPER_CMP` comparison lowering landed in the same commit.

- **Prefix-`!` generation has no lowering owner** (r2 ergo, verified `compiler.cpp:963–971` vs
  `checker.cpp:2326–2328`): checker types `!s: Str→Str`, `!xs: List<T>→T`, `!opt: Opt<T>→T`, but the
  compiler's `Unary "!"` preflight arm requires `Scalar::Opt` and refuses everything else — a
  checker-clean program cannot compile and no doc says whether that's intended (spec
  `agent-language.md` and `vicon-goal-directed-language.md` §5.2 `std:goal/bang` present it as
  live). **Residual**: add a Track-4C item owning generation lowering (vicon `std:goal/bang`
  walk-along-first-axis is the model) including the non-Opt arm and a non-misleading diagnostic — or
  descope generation alongside `!`-cut and narrow the checker's Str/List arms to match.

- **Spec/guide doc-sync for the decided operator surface** (r2 ergo) — **PARTIALLY LANDED**:
  `agent-language.md` Tier-2 row still lists `not` as pure-Boolean (landed: goal-negation →`Unit`),
  §8.4 level-12 still says "`not` boolean", Tier-3 still lists `!` as cut (descoped); `and`/`or`
  lowering has now landed (`#BOOL_AND`/`#BOOL_OR`) so docs showing them as working are accurate;
  `vagent-user-guide.md` `:496–498`/`:510` still teaches bare-Bool rejection though BTG landed;
  `bool_not`, `bool_and`, `bool_or` absent from all three docs. **Landed `9a9e6420`**: corrected the
  `not`/`!`-cut/`and`-`or` semantics across `agent-language.md` (Tier table, V14, §8.4 precedence,
  truthiness bullet), `vagent-language-harmonization.md` (exec summary + Tier table), and
  `vagent-user-guide.md` (Tier table + the "Conditions test success" section — `if enabled` now
  gates via BTG; only `match` arm guards and method contracts still require explicit `==`, verified
  against `allowBareBool` call sites). `bool_and`/ `bool_or`/`bool_not` are named in the corrected
  Tier-2 rows; a dedicated `std:logic` builtin-function table remains open (no such section exists
  yet). **Further landed**: `5e08bcf9` `missing-features.md` §8.4 K/V domain (K=`Str/Int/Bool/Cell`
  via `mapKeyType`, V=full-range `validateType` with admission-vs-storability gating, cell-backed V
  by root index); §12 row 4 verified already matching the landed K set. `f3d3648a` §8.1
  reserved-word list synced exactly to `isReservedWord` (added `and`/`or`/`true`/`false`).
  `866f5948` §10.1 `scalar funcs` row documents the 13 unqualified `std:agent` builtins
  (`abs`…`str_to_int`, `bool_not`) — signatures verified against the checker table
  (`byte_at`/`str_to_int` → `Opt<Int>`). `f51cb810` prefix-`!` generation/force-unwrap truth table
  in spec §8.2 + guide (`!Opt<T>`→`T`, `!List<T>`→element, `!Str`→`Str`, else `TypeMismatch`).
  **Reclassified**: the "§10.x sections for `std:logic`/`std:goal`/`std:collections`/`std:string`/
  `std:meta`" item is **feature-blocked, not doc work** — `compiler.cpp`'s `kCalls` module-call
  table wires only `std:map`/`std:zigzag`/`std:hypertime`; `std:string`/`std:collections`/
  `std:logic` are Vortex-internal modules not yet reachable as `std:<m>.<fn>()` from `.vagent`
  (Track 4C/4E), and `std:meta`/`std:goal` already reach the surface via the builtin/prelude paths
  documented in the user-guide `std:meta` table + §10.1 `functions`/`scalar funcs` rows. Documenting
  unwired modules as §10.x would document unusable surface — defer until the call table grows.
  `if`-Opt spelling verified already correct (`[x]` presence test, §9.3 `[w]` arm).

**C++ pipeline end-state (r1 B2 resolution):** for this iteration the C++ frontend
(`lexer`/`parser`/`expand`/`resolve`/`checker`/`compiler`/`decls`/`frontend`/`ast_clone`/ `r1_ast`,
~15k LoC) is the **permanent stage-0 bootstrap** — the same role a C compiler plays for a
self-hosted language. Retirement (companion P23 shims → P24 deletion) is deferred to the
quine/fixed-point phase, gated on: Stage-1/2/3 images defined, isomorphism criterion justified
against Merkle-root equality, and the `.vagent` emitter producing real opcode graphs via `std:meta`
registration verbs.

______________________________________________________________________

## 7. Phase 6: Testing, Quine Verification & End-to-End Validation

**Objective**: Comprehensive verification of all fourteen proposals through unit, integration,
hypertime, and metacircular quine test suites.

### 7.1 Test Matrix & Deliverables

| Test Suite                 | Test File                                       | Proposals Covered | Pass Criteria                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                      |
| :------------------------- | :---------------------------------------------- | :---------------- | :----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| **Ingestion & Invariants** | `tests/xuzz/vagent_ingestion_test.cpp`          | P26, P27          | File reads capped at 64 MiB; disk writes prohibited; `make_cell`/`text_of`/`promote` work without sentinels; `std:env:args` and CLI argument forwarding verified; fuel deducted via `consumeWork()`; suite passes under `StdlibMode::Image`, `ImageThenCpp`, and `Cpp` (Track 1E).                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                 |
| **Stdlib Image Parity**    | `tests/xuzz/vagent_stdlib_image_test.cpp`       | Track 1E          | Identical suite behavior under `StdlibMode::Image`, `ImageThenCpp`, and `Cpp`; image graft installs the complete dimension manifest (incl. `d.params`); a `stdlib.image` record never reports present while rebind cannot succeed; zero disk writes.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                               |
| **Tree-Backed Map BST**    | `tests/xuzz/vagent_map_test.cpp`                | P37, P39          | $O(\\log N)$ AVL descent on `d.left`/`d.right`/`d.height` — sorted insertion stays logarithmic; `mapRoot` stable across rotations; `+d.step` rotation-invariant; fuel deducted via `consumeWork()`; type-aware scalar comparisons prevent `"10" < "2"` inversion; `K ∈ {Str,Int,Bool,Cell}` — `Cell` keys carry `refCell` marks via the `std:map:set` marks bitmask (keys session-scoped across `promote` — rebuild per Track 1C item 5); full-range `V` — scalar payloads plain, cell-backed values (incl. nested `Map`, `Record`, `CellList`) stored as marked cell indices that self-heal via restatement; store/read contract — `m[k] := v; v[i] := x` reflects through `m[k]` (reference semantics), `==` is root-index identity, copied-out handles go stale across `promote`; `MicroVersion` keys rejected. |
| **Harmonization & Syntax** | `tests/xuzz/vagent_harmonization_test.cpp`      | P31–P35           | 1-based indexing ($[1, N]$); `E101` on literal 0; closed intervals $[start, end]$; `tab(0)`/`tab(-1)` end-position idiom (`ScanTab` non-positive wrap; `tab_end()`/`bal` are checker-admitted/compiler-refused phantoms, not delivered features); `Opt<T>` soft/hard unwraps; `?.` and `??`; `scan subject with { ... }`; 4-tier evaluation operators; delimiter orthogonality `(...)` vs `[...]`.                                                                                                                                                                                                                                                                                                                                                                                                                 |
| **Pattern Matching**       | `tests/xuzz/vagent_pattern_match_test.cpp`      | P30               | Deterministic decision trees; `OpcodeKind::Eq`/`Branch` only (`Find`/`Linked` are member-access ops, not match ops); zero choice points; static exhaustiveness `E310`; refutable let `else` requirement `E313`.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                    |
| **Multi-Arm Plans & BDI**  | `tests/xuzz/vagent_multi_arm_plan_test.cpp`     | P36               | Multi-arm EBNF incl. `GoalPattern` `?v` headers; nullary goal diagnostic `E315`; arm attempts run on fresh cursors with `m_arm` + `cp_arm` — `vm.cut(cp_arm)` on every exit, `arena.discard`/`release` — un-staging outbox; BDI scheduler untried-arm ladder on `#Fail` with consistent `bodyName`, `owner`, `plan`; `GoalPattern` positional `TermPattern` binding.                                                                                                                                                                                                                                                                                                                                                                                                                                               |
| **Dynamic Spawning**       | `tests/xuzz/vagent_image_spawn_test.cpp`        | P29, P38          | `spawn image` accepts `Cell` and `MicroVersion` (no caller grant — authorizer issues an attenuated sub-grant bounded by parent remaining budget); P16 restatement runs between promote and spawn; bounded image cache with `shared_ptr` manifold ownership; `ActorLineage` base=cached manifold, reader=bound `SpanReader`; arbitrary `Str` rejected.                                                                                                                                                                                                                                                                                                                                                                                                                                                              |
| **Hypertime Substrate**    | `tests/xuzz/vagent_hypertime_test.cpp`          | P38               | `@0`, `@1`, `@2a4`, `@HEAD` literal parsing; rejection of malformed literals (`E105`→`Lexical`/`Syntax`); $O(\\log N)$ LCA via `Chronofilade`; stepping (`parent`, `next`, `jump_ancestor`, `depth`); ancestry check `is_ancestor_of`; foreign-store versions return `none`/`HypertimeError`, never fabricated ancestry.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                           |
| **Metacircular Quine**     | `tests/xuzz/vagent_metacircular_quine_test.cpp` | P28, P26–P39      | Stage-1 VAgent compiler compiles Stage-2 VAgent compiler source, and Stage-2 compiles Stage-3; verifies **graph isomorphism of opcode/descriptor manifolds modulo serial labels and base offsets**, identical wing topologies, and functional fixpoint $I_2(P) \\equiv I_3(P)$.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                    |

### 7.2 Headless Execution Gate

All test execution strictly adheres to the headless execution contract in `AGENTS.md`:

```sh
SDL_VIDEODRIVER=offscreen SDL_AUDIODRIVER=dummy LIBGL_ALWAYS_SOFTWARE=1 \
  XDG_DATA_HOME=$PWD/build/xdg/data XDG_CONFIG_HOME=$PWD/build/xdg/config \
  XDG_CACHE_HOME=$PWD/build/xdg/cache make -j$(nproc) test
```

______________________________________________________________________

## 8. Numbered Proposal Register (P26–P39)

The complete register of substrate and surface proposals governed by this implementation plan:

| ID      | Title & Files Touched                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                      | Mechanism & Specification                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                  | Cost & Complexity                                                                                                         |
| :------ | :--------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- | :----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- | :------------------------------------------------------------------------------------------------------------------------ |
| **P26** | Epistemic Ingestion (`vortex_stdlib.cpp`, `main.cpp`)                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                      | Expose `read_file`, `read_stdin`, `args`, `get_var`, `print`, `eprint`. Enforce read-only buffer caps + scratch quota. Prohibit disk writes. Fuel via `consumeWork`. **LANDED** (`std:io`/`std:env`, `vortex_stdlib.cpp:7302–7426`).                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                       | $O(\\text{filesize})$ scratch memory; fuel deducted via `consumeWork`.                                                    |
| **P27** | ZigZag Primitives (`vortex_stdlib.cpp`, `vortex_core.hpp`)                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                 | `make_cell`, `text_of`, `set_text`, `set_value`, `resolve_dim`, `promote(root, budget)` — landed as `std::optional` API. Residual: `harvestRelocationTargets` sweep in `zzPromote`; `mayPromote` capability bit — home `mesh_actor.hpp`, owned by P29.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                     | 0 extra runtime bytes; leverages `ArenaManifold::makeCell`.                                                               |
| **P28** | Metacircular Swarm (`compiler.vagent`, `coordinator.vagent`)                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                               | Implement `behavior StagedCompiler` and `agent CompilerCoordinator` exchanging immutable `MicroVersion` values across Spool-Mesh isolation boundaries; `CompilationComplete(path, version)` per unit.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                      | 0 C++ lines; 100% sovereign VAgent code.                                                                                  |
| **P29** | Dynamic Image Spawning (`adapter.cpp`, `main.cpp`, `executor.cpp`, `mesh_actor.hpp`, `mesh_actor.cpp`, `worker_context.hpp`, `vortex_host.cpp`)                                                                                                                                                                                                                                                                                                                                                                                                                                                            | `spawn image(root: Cell \| MicroVersion)` — no caller grant; authorizer-issued attenuated sub-grant (`MeshActorRuntime::spawn`, `ActorGrant`); `mayPromote` capability bit on `ActorGrant`; `ActorLineage` shared ownership for the `shared_ptr<const Manifold>` cache; bound-store threading through `WorkerContext`; P16 restatement; bounded image cache; new outbox entry kind.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                        | 1 `ActorPid` allocation; capabilities bounded by parent remaining budget.                                                 |
| **P30** | Algebraic Pattern Matching (`parser.cpp`, `compiler.cpp`, `checker.cpp`)                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                   | `match ... with` (scalar subset landed), `let Pattern := Expr else Block`, deterministic `Eq`/`Branch` trees (`Find`/`Linked` are member-access ops, not match ops); full ctor (named `S{f:p}` + positional `S(p1,…,pn)` via `FragmentContext::ctorParams`)/tuple/list (`#RANK_AT`/`#RANK_SIZE`/`#RANK_TAIL`, `...rest` spread)/record coverage landed. `TypeMismatch` exhaustiveness/refutable-let.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                       | 0 runtime bytes; eliminates choice points and trail destruction.                                                          |
| **P31** | 1-Based Indexing Everywhere (`checker.cpp`, `compiler.cpp`, `vortex_vm.cpp`)                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                               | $[1, N]$ indexing, $N+1$ append, `InvalidPosition` on literal 0 (E101 alias), dynamic OOB → `#Fail`/`ContractViolation`; `ByteAt`/`StrSlice` landed. Residual: `..` slices, `end < start-1` → `#Fail`, `N+1+k` negative bounds.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                            | 0 runtime overhead; index offset adjusted by $-1$ at emit time.                                                           |
| **P32** | Canonical Option (`checker.cpp`, `compiler.cpp`, `vortex_stdlib.cpp`)                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                      | `Opt<T>` canonical encoding is **erased payload-or-`noneCell`** (r1: the functor-term spec is SUPERSEDED — Track 3B item 3); soft `opt?`/`?.`/`??` landed via `#OPT_*` ops; residual: `#MAP_GET` miss contract + `#OPT_UNWRAP_HARD` no-fault degradation + bare `map[k]`→`V` narrowing.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                    | 0 overhead; soft unwrap lowers to branch on term discriminator.                                                           |
| **P33** | Sigil Disambiguation & Scanning (`token.hpp`, `lexer.cpp`, `parser.cpp`, `ast.hpp`, `ast_clone.cpp`, `r1_ast.hpp`, `r1_ast.cpp`, `resolve.cpp`, `checker.cpp`, `compiler.cpp`)                                                                                                                                                                                                                                                                                                                                                                                                                             | `?ident` pattern vars, `expr?` soft unwrap, `expr!` hard unwrap (`HardUnwrap`/`SoftUnwrap` `ExprKind`s + clone/unmarshal/resolve coverage; supersedes landed `Unary`-spelling unwrap typing for the *postfix* forms — prefix `!` retains its `Unary "!"` node and Tier-3 generation typing (`checker.cpp:2321–2331`, Track 2C item 7)), `subject()`/`pos()` (`tab_end()`/`bal` are checker-admitted but compiler-refused phantoms — Track 2A item 8/Track 3A); `scan subject with { ... }`; `allowScan_` deleted; `?`-trap documented.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                     | 0 runtime bytes; simplifies lexer lookahead.                                                                              |
| **P34** | Banishment of `;` & 4-Tier Operators (`token.hpp`, `token.cpp`, `lexer.cpp`, `parser.cpp`, `compiler.cpp`)                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                 | `binaryOperator` implements §8.4 verbatim (r1: `:=`/`<-` loosest, `&` at 4, `..`/`to` at 9, `++` merged with `+-`); `TokenKind::DotDot` + reserved `and`/`or` landed; `and`/`or` typed Bool→Bool (eddc4f92) AND lowered via `#BOOL_AND`/`#BOOL_OR` + `std:logic/bool_and`/`bool_or` exports; `not` deliberately goal-negation (`Unit`); Bool-valued negation is the `bool_not` builtin (§6.5, 878fe6e4). Residuals: `to`/`..`/`by` range lowering, `l[1..3]` slice typing, `!`-cut disambiguation (descoped pending decision). `;` restricted to sequencing — `PlanArmList` separator ban stands, statement-separator role stays legal.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                    | 0 runtime overhead; cleaner AST precedence.                                                                               |
| **P35** | Delimiter Orthogonality (`parser.cpp`, `ast.hpp`)                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                          | `(...)` tuples, `[...]` lists with `...` spread, `{...}` records, `on Event { pat } where Guard Block`, `MatchArm` `Block`+bare-`Expr` bodies **LANDED** (`parser.cpp:1504–1509`) — guard-context rule specified.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                          | 0 runtime overhead; eliminates bracket overloading.                                                                       |
| **P36** | Multi-Arm Plan Guards (`decls.cpp`, `executor.cpp`, `meta.cpp`, `parser.cpp`, `ast.hpp`, `ast_clone.cpp`, `r1_ast.hpp`, `r1_ast.cpp`, `checker.cpp`, `resolve.cpp`)                                                                                                                                                                                                                                                                                                                                                                                                                                        | `where`/`case`/`default` arms (lowering landed); `GoalPattern` positional `TermPattern` binding — **grammar + AST landed** (`pattern()` accepts `?v`, `decl.goalPattern` lowered at `decls.cpp:2114`); residual: complex-pattern lowering in `decls.cpp` clause synthesis (`:2149–2158` variable/wildcard/literal only — r1 ergo M5, mechanism unowned) + nested `?v` binding rule; fresh-cursor arm attempts + `vm.cut(cp_arm)` every exit + `discard`/`release`; scheduler deliberation at failure site with full `selectClause` args.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                   | 0 runtime bytes; lowers directly to `d.clause` ranks.                                                                     |
| **P37** | Tree-Backed Map on `d.left`/`d.right`/`d.height` (`vortex_core.hpp`, `vortex_core.cpp`, `vortex_stdlib.cpp`, `vortex_stdlib.hpp`, `checker.cpp`, `compiler.cpp`, `decls.cpp`, `executor.cpp`, `lineage.hpp`, `relocation_marks.hpp`)                                                                                                                                                                                                                                                                                                                                                                       | `d.left`/`d.right`/`d.height` dims (`vortex_core.cpp:73–74` mint site, `lineage.hpp:51–52` genesis names); AVL balancing; stable `mapRoot`; rotation-invariant `+d.step`; `K ∈ {Str, Int, Bool, Cell}` — surface harmonization: `Cell` is the one cell-reference type (`CellRef` stays a C++-internal name only), `std:meta`/`std:zigzag` share it; `std:zigzag` import allowlist + qualifier-keyed signature table (`checker.cpp:3474–3476`, mirroring `:1050–1081`) + `CellValue`/`ZigzagError`/`Result` admission; exec dispatch to `buildZigzagModule` ops (`vortex_stdlib.cpp:5840`/`:7225–7300`) via the Track-4E module path; `make_cell` dual-import precedence (unqualified → `std:meta` verb `decls.cpp:301`/`executor.cpp:1078–1092`; zigzag rows qualifier-only); `std:map:set` `marks: Int` bitmask — bit per cell-index-holding `K`/`V` slot mints `refCell` marks, read ops unchanged; P39 full-range `V` — every `validateType` type plus inferred-only `Tuple`/`Bottom`, minus deferred agent-handle/`Result` categories, stores as scalar `CellValue` or marked cell index per the emit channel (deep-marks discipline: every payload write of cell-backed data marks; store/read contract = reference semantics); `Map<Cell,V>` session-scoped across `promote` (BFS/`extraRoots` order can invert ephemeral-index sort order — rebuild via `keys`/`set`; recursive for nested maps); `MicroVersion` keys rejected; subscript lowering (`compiler.cpp:1250–1252`/`:1923–1925`); P16 twin-restatement sweep home (`relocation_marks.hpp` or zigzag helper — `restateRefSlots` is vagent-local at `lineage.cpp:129–188`). | 3 dimension allocations; $O(\\log N)$ guaranteed (not just expected-case).                                                |
| **P38** | MicroVersion Literals & Hypertime Substrate (`token.hpp`, `lexer.cpp`, `chronofilade.hpp`, `vortex_stdlib.cpp`, `compiler.cpp`)                                                                                                                                                                                                                                                                                                                                                                                                                                                                            | `@<id>` literals (landed), `MicroVersion` type (landed), `spawn image` overload, `std:hypertime` (landed) + store-membership validation on `lca`/`depth`/`jump_ancestor`/`children` (`vortex_stdlib.cpp:7511–7625`) + `MicroVersionLiteral`/hypertime lowering.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                            | 0 runtime bytes; wraps `MicroversionId` and `Chronofilade`. Eliminates stringly-typed hypertime.                          |
| **P39** | Full-Range Map Values (`checker.cpp`, `compiler.cpp`, `marshal.hpp`, `decls.cpp`, `vortex_stdlib.cpp`, `vortex_stdlib.hpp` (`mapSet` decls gain the marks path), `vortex_vm.cpp`, `mesh_value.cpp` (publish *and* `importValue`/`mergeValues` receive side), `p16.cpp`, `publication.cpp`, `lineage.cpp`, `relocation_marks.hpp`, `foreign_op_handle.hpp` (marks-bitmask `constexpr` home); `executor.cpp`/`fragment.cpp`/`meta.cpp`/`bootstrap.cpp` only if the eight hand-rolled mint sites consolidate; conditionally `ast.hpp`/`parser.cpp`/`resolve.cpp` if Cell-valued leaves need a new `ExprKind`) | `V` admits every `validateType` type plus inferred-only `Tuple`/`Bottom`, minus deferred agent-handle/`Result` categories; store/read contract — cell-backed `V` stores by root index (reference semantics; V11 exception-list amendment); value slot stores scalar `CellValue` or marked cell index per the emit channel (not the type name); deep-marks discipline — every payload write of cell-backed data (`std:map:set`, `marshalTermExpr` Cell leaves, `writeValue`-family/`FieldSet`/list-`valueCell` setters, pending `List`/`Opt`/`Tuple` lowerings) carries the mark, with mark-clearing on scalar overwrite (`storeVar` precedent); nested structures self-heal via dimension-agnostic promote BFS (`arena_manifold.cpp:1844–1866`) + `markedRelocationSlots`; session-scope recursive per map instance; checkpoint publish gains the same harvest+restate (`publishValueImpl` harvest+restate *and* P16 inventory widened to the dims-agnostic scan) plus the `importValue`/`mergeValues` receive-side marked-referent discovery + Int64 payload translation.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                 | 0 extra dims; marks are per-slot bits on existing payload cells; storability gated by value-expression lowering coverage. |

Track 1E (Vortex Stdlib Image Parity, Invariant 5) is cross-cutting infrastructure rather than a
numbered proposal: it touches `stdlib_image.hpp`, `stdlib_image.cpp`, `vortex_stdlib.cpp`
(graft/rebind/`d.params` manifest), vagent arena construction, and
`tests/xuzz/vagent_stdlib_image_test.cpp`. The `mayPromote` capability bit is assigned to P29 (home
`mesh_actor.hpp`); bound-store threading to actor `WorkerContext`s likewise lands under P29.

**Status note on `?`**: the `?` sigils — logic variables (`?x`), safe navigation (`?.`),
null-coalescing (`??`), soft unwrap (`opt?`), and the binary scan operator (`subject ? expr`) — are
all **retained**; any proposal to remove or simplify them is SUPERSEDED by the owner ruling in
`vagent-stdlib-refactoring-plan.md` §9.1. P33's `?` items implement these forms; they do not remove
them.

______________________________________________________________________

## 9. Refused Alternatives & Risk Mitigations

1. **Refused: Executing Swarm Coordination via Raw Shared `ArenaManifold` Pointers**:
   - *Risk*: Passing raw `CellRef` pointers across worker actors causes data races, breaks memory
     isolation, and makes cross-node network distribution impossible.
   - *Mitigation*: Workers exchange immutable `MicroVersion` values sealed into store spools.
1. **Refused: Single Dimension `d.branch` for Binary Tree Representation**:
   - *Risk*: Violates Nelsonian 2-degree reciprocity invariant. Linking alternating child nodes
     overwrites parent backlinks, severing the tree into disconnected 2-node components.
   - *Mitigation*: Allocated two orthogonal dimensions (`d.left`, `d.right`) with $O(1)$
     bidirectional navigation.
1. **Refused: Lowering Pattern Matching via Backtracking `#Choice` and `#Fail`**:
   - *Risk*: Uncut choice points leak across returns; subsequent failures backtrack and silently
     destroy arm side effects and allocations via trail rollback.
   - *Mitigation*: Lower strictly to deterministic `OpcodeKind::Eq`/`Branch` decision trees
     (`Find`/`Linked` appear only as member-access ops, e.g. ctor-field reads in full patterns).
1. **Refused: Cross-Statement Backtracking of Procedural Side Effects**:
   - *Risk*: Staged outbox messages emitted before a failed subgoal would be transmitted alongside
     messages from fallback arms.
   - *Mitigation*: Statement-boundary choice cutting via `ChoiceDepth` + `Cut` (`bounded()`), and
     intra-turn speculative arm attempts running on fresh cursors with mark `m_arm` and choice depth
     `cp_arm` — `vm.cut(cp_arm)` on every exit plus `arena.discard(m_arm)` (success) /
     `arena.release(m_arm)` (failure) — un-staging outbox cells.
1. **Refused: Stringly-Typed Microversions in Dynamic Actor Spawning**:
   - *Risk*: Passing unvalidated `Str` strings to `spawn image` delays syntax and existence checks
     to runtime turn execution, making swarm failures untypable and unrecoverable.
   - *Mitigation*: Introduced first-class `MicroVersion` literals (`@<id>`) statically checked at
     compile time and mapped directly to `MicroversionId`.
1. **Refused: Caller-Supplied `ActorGrant` on `spawn image`**:
   - *Risk*: The runtime's grant model is authorizer-issued inside `MeshActorRuntime::spawn`
     (`mesh_actor.cpp:145–193`), and an inherited or forged grant cannot satisfy
     `grant->programRef == request.programRef` for a different image (`:164`); accepting a caller
     grant would let programs escalate capabilities beyond the parent budget.
   - *Mitigation*: `spawn image(root: Cell | MicroVersion)` takes no grant parameter; the authorizer
     issues an attenuated sub-grant bounded by the parent's remaining budget (P29 / proposal Q3),
     with promote-vs-redispatch capability reconciled via an explicit bit.
1. **Refused: Storing compound values without the deep-marks discipline**:
   - *Risk*: A cell index payload written without its `+d.mesh.relocation` mark is invisible to
     `markedRelocationSlots`, so its referent never enters `extraRoots`, is never promoted, and
     restates to a stale ephemeral index that deterministically misses after reload — silent
     corruption indistinguishable from the `Map<Cell,V>` key-ordering hazard.
   - *Mitigation*: P39's rule — *any payload slot holding an ephemeral cell index carries the mark*
     — is enforced at every payload write of cell-backed-typed data (`std:map:set`'s `marks`
     operand, `marshalTermExpr` Cell leaves, `writeValue`-family/`FieldSet`/list-`valueCell` payload
     writes, pending `List`/`Opt`/`Tuple` lowerings); link-encoded interiors need no marks because
     the dimension-agnostic promote BFS (`arena_manifold.cpp:1844–1866`) remaps edges.
1. **Refused: Structural equality for compound `V`**:
   - *Risk*: Users will expect `m[k] == n[k2]` to compare compound contents; root-index comparison
     makes structurally identical values at different roots unequal.
   - *Mitigation*: Documented identity semantics — same contract `Cell` values already carry; `==`
     on cell-backed values is index identity, and deep comparison is a library concern, not a
     map-storage one.
1. **Refused: Copy-on-store for cell-backed map values**:
   - *Risk*: V11 rules "values are copied when stored — except `Cell`"
     (`agent-language.md: 256–261`, `:1483–1484`); storing a cell index by reference silently
     creates a second not-copied class — `m[k] := v; v[i] := x` mutates the stored value through the
     alias.
   - *Mitigation*: Accepted alternative — reference semantics is the `Cell` contract extended to
     every cell-index-channel type (Track 1C item 5's store/read contract); the V11/§8.7/§5.9
     exception list is amended in doc-sync. Copy-on-store was rejected: it needs a deep manifold
     clone (new mechanism, O(size) per store) for no gain the marks design doesn't already give —
     the stored structure promotes once and aliases share it.
1. **Deferred (Phase-1): Agent-runtime handle types (`Agent`/`Space`/`Intention`/`Timer`/`Event`) as
   `V`**:
   - *Risk*: Runtime handles may not be promotable or meaningful across image boundaries; storing
     them could alias live actor state into persisted maps.
   - *Mitigation*: Deferred category — checker admits them only after a residency review; Phase-1
     `V` covers all data types except these five handle types. `Result<T,E>` is likewise excluded
     where it is return-type-only.

## 10. Follow-Up Design Notes

### 10.1 Bool Truthiness Gate — retiring `== true` (LANDED; match guards/contracts stay strict)

**Problem.** Every goal/condition position rejects a `Bool`-typed expression whose outermost
operator is not a comparison: `if flag then`, `flag & x`, `flag | y`, `not flag`, `where flag`,
contract conditions. The required `flag == true` reads as vacuous noise.

**Why the rule exists — it is not vacuous.** Vagent conditions consume the *success channel*, never
value truthiness. `if cond` emits `cond → temp` inside a `Choice(onFalse, cond → cut → onTrue)`:
cond's *failure* takes the else arm, its *success* the then arm, and the yielded value is discarded
(`compiler.cpp:2447–2461`). `a & b` sequences — a's value drops into a temp, only its
success/failure matters (`:2314`). `a | b` is alternation over successes. `not a` inverts success. A
`Bool` expression **always succeeds** — `false` is a successful value
(`VAgentCompilerTest.FalseAndUnitAreSuccessfulValuesRatherThanFailure`). So `if flag` would always
take `then`; `flag & x` would never gate; `not flag` would always fail. `flag == true` is the manual
bridge that converts Bool truthiness into the failure channel: it *fails* when flag is false.
Removing the requirement without adding the bridge would silently invert program meaning.

**The fix — implicit Bool truthiness gate (BTG).** Wherever the checker currently demands "Bool
operand must be a comparison", accept a bare `Bool` and have the emitter insert the gate
automatically: emit the Bool to a temp, then `gate(temp, success-continuation, #Fail)`. This is
literally what `expr == true` compiles to today (`compiler.cpp:2368–2373` —
`arithmetic(Eq, …, matches, gate(matches, …, fail))`), so every newly-accepted program is
runtime-identical to its already-legal verbose form. Zero semantic drift; purely ergonomic.

**Semantics.**

- Bool `false` = failure *in goal/choice positions only*. Value positions (`let b := flag`, call
  args, `:=` RHS, record fields, `Opt<Bool>` payloads) are untouched — `false` remains a successful
  value.
- `if flag` ≡ `if flag == true`; `flag & x` ≡ `flag == true & x`; `flag | y` ≡ `flag == true | y`;
  `not flag` ≡ `not (flag == true)`; `where flag`, `when`, and clause/handler/plan/arm guards
  likewise — **method contracts stay strict** (explicit `== true` required, `checker.cpp:3617`; spec
  §8.2 and this audit agree; an earlier draft of this line wrongly included contracts).
- `flag | y` becomes goal-alternation "first truthy wins, else fail" — it cannot yield `false`,
  matching `|`'s spec status ("NEVER denotes logical disjunction", `agent-language.md:311`).
  Bool-valued disjunction that must *produce* `false` is Tier-2 `or` — landed as an **eager**
  `#BOOL_OR` value op (`53aadc62`). Residual: the spec describes Tier-2 `and`/`or` as
  short-circuiting (`agent-language.md:1269`), but the landed ops evaluate both operands — for
  Bool-typed operands that can *fail* (e.g. failable calls like `is_ancestor_of`),
  `false and failable()` diverges between eager and short-circuit. Whether eager-strict is the
  intended Bool semantics or a real `#And`/`#Or` goal-short-circuit lowering is still owed is a
  semantic/doc decision.
- Non-Bool truthy types (`Int`/`Str`/`Float`) are **not** gated: `if 0` keeps today's always-then
  semantics. Rationale: `Bool` exists solely to carry truth; `Int`/`Str` truthiness is incidental
  C-legacy. Extending the gate to them is a larger semantic change deserving its own proposal —
  flagged as an open question, not assumed.
- `Opt<Bool>` is unaffected — still requires unwrap before any condition position.
- Comparisons keep yielding their right operand on success (unchanged). A Bool-typed comparison
  result already *is* a gate, so the emitter gates only when the operand is `Bool`-typed **and** not
  already a comparison — the same predicate as today's refusal, now emitting instead of refusing.

**Audit surface** — LANDED as designed, with the decl-level gate riding a `condition` flag:

- `checker.cpp`: `condition()` gained `allowBareBool`; `if`/`while` tests, `await`/clause/goal
  conditions, plan + arm + handler guards pass `true`; `not`/`&`/`|` operand diagnostics removed.
  Still strict: `match` arm guards (emit assumes `left OP right` shape — a bare Bool would read
  `children[1]` out of bounds) and method contracts (no gated emission path).
- `compiler.cpp`: `conditionValue` replaced by `boolGate` (Bool-typed, non-comparison); emit gates
  landed at `if` test, `&`/`|` operands, `not` operand — each falsy arm routes to `cells_->fail`/the
  `if` Choice's else arm with choice-depth discipline preserved.
- Decl-level gate: `FragmentInfo::condition` (checker.hpp) set by `decls.cpp::emitHead`'s new
  parameter at the four condition sites (await guard, clause `where` via `lowerClauseBody`, goal
  holdsTest, goal drop/succeed); `fragment.cpp` forwards it on `FragmentBodyRequest`; `emitWrapped`
  gates a Bool-typed non-comparison body root so falsy → `produced=false` — identical to the
  `== true` guard head. Verified A/B: `where enabled` ≡ `where enabled == true` (identical `out`
  across plan-selection runs).
- Tests: `VagentCheckerTest.DeclConditionsTakeTheBoolGate` +
  `RejectsBareBoolMatchGuardsAndContracts` + `AllowsBareBoolExpressionConditions`; compiler-test
  rejection lists updated (`if false`, `true & 1`, `not false` now compile).
- Spec: `agent-language.md` Bool sections rewritten for the two-channel model.
- **Residual — pre-existing, unrelated to BTG**: a plan whose `where` guard precedes an unguarded
  sibling plan leaves a prior `on Event` var write unapplied (`enabled` stayed `false` after `Go`);
  reproduces identically with explicit `== true`, so it predates the gate — track under P36
  multi-arm/plan-selection residuals.

**Rejected alternative — goal-aware Bool production.** Making `Bool` expressions *fail* on `false`
in every goal position (VM-level truthiness) was rejected: `let b := false`, `f(false)`, `x := flag`
must keep yielding `false`, so Bool would need position-sensitive duality leaking into the VM.
Gating at *consumption* keeps Bool a pure value and interprets it only where a test is required —
the minimal iconic/Sarl bridge.
