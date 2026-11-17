# VAgent type-system rationalization

**Status: DRAFT — under multi-expert review** (`design/projects/vagent-type-system-review/`)

This document takes a whole-system look at VAgent's type system: what exists, where the special
cases and carve-outs are, and what a more coherent design would look like. It builds on the verified
investigation in the review brief (`design/projects/vagent-type-system-review/brief-common.md`) and
the code it cites. Where the spec (`vagent-agent-language.md`), the user guide, and the
implementation disagree, the implementation is truth and the divergence is itself a finding.

## 1. Why now

The self-hosting compiler work exposed the type system's fault lines:

- `exprparse.vagent` could not return a parse tree because nothing in the language lets a `def` hand
  back heterogeneous structure ergonomically — `Cell` looked like `Any` but is not one at the
  checker.
- `stdlib/checker.vagent` had to *reimplement* a checker and could only manage a structural pass,
  because the real `Checker`'s rules (recursive `Type` trees, `compatible()`, `validateType`) have
  no in-language representation.
- Every stage product is a flat string inside a `Cell` because there is no typed way to say "a tree
  of nodes".

The type system was designed for the *surface* language — agents, beliefs, events — and the
metaprogramming substrate (`Cell`, `Code<T>`, `cells"…"`, `run`) grew around it as special cases.
The result works, but the seams show.

## 2. Current inventory (verified against code)

### 2.1 The grammar

`Type ::= Ident ['<' Type {',' Type} '>'] | '[' Type ']' | '(' [Type {',' Type}] ')'`
| `'MicroVersion'` (`parser.cpp:461-519`, spec §8.9). `Type{name, arguments[]}` is a recursive
tree (`ast.hpp:16-20`); `typeName()` renders `List<T>` as `[T]`. Nesting is syntactically
unbounded.

### 2.2 What the checker knows

- **Scalars**: `Int`, `Float`, `Str`, `Bool`, `()`, `Duration`, `Time`, `Agent`, `Space`,
  `Intention`, `Timer`, `Cell`, `Event`, `Code`, `MicroVersion`, `CellValue`, `ZigzagError`
  (`checker.cpp:853-856`).
- **Parameterics**: `List`/`Opt`/`Option` (arity 1), `Map`/`Result` (arity 2), `Tuple` (variable),
  `Code` (0-1) (`checker.cpp:857-873`).
- **User types**: only `record` and `event` decls supply type names (`checker.cpp:857-863`).
  `agent`/`predicate`/`question`/`skill`/`behavior`/ `capacity` do not — they are not types.
- **Sentinels** (unspellable): `<bottom>`, `<unknown>`, `<any>` (checker spelling) / `any` (compiler
  `resultType` spelling — a duality), `<none>` (the `none` literal), `<range>` (vestigial; `Range`
  now infers `List<Int>`).
- **Subtyping**: exactly one relation — `Event` inheritance
  (`subtype()`→`inherits(…,DeclKind::Event)`, `checker.cpp:729-734`).
- **Variance**: value positions covariant via pairwise `compatible()` recursion (`List<Int>` fits
  `List<Opt<Int>>`, `Code<Int>` fits `Code<Opt<Int>>`); declaration signatures **invariant**
  (`signaturesEquivalent` uses `Type::operator==`).
- **Literal inference anchors on the first element/arm**: `[optInt, 1]` → `List<Opt<Int>>` passes;
  `[1, optInt]` fails `expected Int, got Opt<Int>`.

### 2.3 What lowers

`scalarType()` (`compiler.cpp:57-80`) admits only `Opt`/`Map`/`Tuple`/`List` parameterized heads
plus bare scalars (`Int Float Str Bool () Cell MicroVersion <any> <range>`). Everything else —
`Code<T>`, `Result`, `CellValue`, `ZigzagError`, `Duration`, `Time`, `Agent`, `Space`, `Intention`,
`Timer`, `Event`, all user record/event names — **checks but refuses at fragment lowering**
("outside the scalar lowering subset", `compiler.cpp:200-205` and siblings). The checked set is
strictly larger than the executable set.

### 2.4 The carve-out catalog

Every special case found in the investigation, grouped by kind:

#### A. Alias/dual-spelling traps

- `Option<T>` — checker accepts as `Opt` alias (`isOptType`, `checker.cpp:26-28`) and `compatible()`
  treats them equal, but `scalarType` matches only `"Opt"` → `Option<Int>` refuses at lowering.
  Unused in tree; a latent footgun.
- `any` vs `<any>` — two spellings of the internal wildcard coexist (checker mints `"<any>"`,
  compiler `resultType` produces `Type{"any"}`); `scalarType` accepts both (`compiler.cpp:78`).

#### B. Return-only / signature-only pseudo-types

- `Result<T,E>` — return types only (`signatureResult` flag, `checker.cpp:884-885`); a user
  `record Result` may shadow the builtin. Checks, never lowers.
- `Code<T>` — parameterized form never lowers (`scalarType` → nullopt); bare `Code` is the parameter
  wildcard.

#### C. Opaque/internal types

- `<bottom>`/`<unknown>`/`<none>`/`<range>` — internal sentinels; `<range>` is vestigial since
  `Range` now infers `List<Int>` but `scalarType` still maps it (`compiler.cpp:77`).
- `CellValue` — closed scalar variant `{Str,Int,Float,Bool}`; admits its members where expected but
  does not itself fit a scalar slot. Checks, never lowers.
- `ZigzagError` — appears only as `promote`'s `Result` error parameter; not in the user guide, zero
  doc presence.
- `Cell` — the de-facto heterogeneous container at runtime, but an opaque nominal scalar at the
  checker: no literal coerces to it (`expected Cell, got [Str]`). Construction requires `make_cell`,
  `cells"…"`, record/term literals, or `std:meta make_cell(any)`.

#### D. Signature/runtime mismatches

- `std:zigzag promote` — checker: `(Cell, Opt<Int>) → Result<MicroVersion, ZigzagError>`
  (`checker.cpp:1243-1246`); compiler: `#ZZ_PROMOTE → Cell`, arity 1 (`compiler.cpp:359`).
  Unresolved. The same verb is spelled three ways across docs/code: `std:zigzag:promote` (user
  guide), `std:zigzag/promote` (`compiler.cpp:359`), `std:zigzag promote` (this catalog) — pick one.
- `std:zigzag` coverage asymmetry — the compiler lowers 16 `zz.*` verbs (`compiler.cpp:354-371`) but
  the checker declares only 9 (`checker.cpp:1228-1249`). `step`, `insert`, `unlink`, `link`,
  `delete`, `clone_chain`, `duplicate` are lowerable but not checkable — they fall through to
  `UnknownName`. The inverse direction of the checked⊋lowerable gap: here the *checker* is narrower
  than the *lowerer*.
- `spawn`/`adopt` — yield bare `Agent`/`Intention`; the `Opt` comment at `checker.cpp:303-307` is
  stale.

#### E. Inference/typing quirks

- Comparisons yield the **right operand's type**, not `Bool` (except MicroVersion comparisons →
  `Bool`, `checker.cpp:2498-2512`) — this is the goal-directed semantics leaking into the type
  system. Contested: the VM emits `Bool` unconditionally (`vortex_vm.cpp:714-789`), so the declared
  type is never validated against the produced value; vortex-codebase argues this is a bug, not a
  leak. Ruled on in §7.4 (comparison-typing question).
- `&` → right type (`checker.cpp:2496`), `|` → left-anchored result (`checker.cpp:2484-2491`).
- `++` concatenates `Str` **and** `List` (→ left type, `checker.cpp:2518-2523`).
- `for` does not peel `Opt` — `List<T>`→`T` directly (`checker.cpp:2986-3000`); `deliveryTarget`
  peels **all** `Opt` layers and accepts `T`, `[T]`, `List<Opt<T>>` shapes (`checker.cpp:796-813`).
- `m[k]` reads `Opt<V>` but `m[k] := v` place-types `V` (`checker.cpp:2591` vs `1791-1794`) —
  read/write asymmetry.
- Map literals infer key/value from entries; keys restricted to `Str|Int|Bool|Cell`
  (`checker.cpp:886-890`, literal inference `2747-2790`); `none`/`[]` initializers require
  annotation but `return []`/`f([])` pass via the expected-type channel (`context.result`, the
  checker's propagated result type for empty literals) and `List<<any>>` compatibility.

#### F. Language-level special forms

- `run`/`reify` — checker special forms (`checker.cpp:1491-1597`): heterogeneous arg list "legal
  here and only here"; `run` result is `T` of `Code<T>`, `unknown` for bare `Code`.
- `static` — compile-time eval restricted to literal-expressible scalars `Int|Float|Str|Bool|()`
  plus closed/pure gates (`checker.cpp:3351-3356`).
- `code"…"` literal → `Code<T>` where `T` = body's inferred result; diverging body → `Code<()>`.
- `cells"…"` path → `List<Cell>`; creation (`%`) steps are impure.
- Tuple pattern-let with all-irrefutable subpatterns needs no `else`; patterns containing refutable
  subpatterns DO require a diverging `else` (`checker.cpp:41-57`, `2660-2680`).

#### G. Meta/checker drift

- `stdlib/checker.vagent` is structural-only (bracket balance + reserved names); its
  `is_meta_reserved` mirrors 24 names vs C++'s 29; its `is_subtype` treats `expected=="Cell"` as
  admit-anything — the opposite of C++. The real type checker has no in-language port.
- `builtinTypes` shadow list guards only 15 names (`checker.cpp:3793-3799`) —
  `record Cell {…}`/`record Tuple {…}` are declarable and collide with scalar type names (likely
  accidental).
- `marshalTermExpr` (`marshal.hpp:60-130`) whitelists child kinds — List/Tuple/Map/Cells/Code
  children refused in record literals; expression-position record literals pass no resolver →
  ground-terms only (literals with no identifier/expression children, `compiler.cpp:1390`).
- Phantom/deferred surfaces: `tab_end`, `bal`, `for believes`, belief queries in condition
  positions, actor-executor integration — checker- admitted, compiler-refused, spec-marked.
- `CellList` — `List<Cell>` collapses to a dedicated `Scalar::CellList` (`compiler.cpp:58-60`), a
  lowering special case with no type-level meaning.
- Stale `Code<T>`-invariance comment (`checker.cpp:776-780`) — actual `compatible()` recurses
  covariantly on `Code` arguments too.

## 3. The design tensions

**T1. Where does heterogeneity live?** At runtime it lives in the cell graph — untyped, total. At
the type level the language offers `Tuple` (fixed heterogeneous), `List<T>` (homogeneous),
`Opt<T>`/`Result` (two sanctioned sums), `Cell` (opaque escape), `<any>` (internal wildcard, one
sanctioned use). The question: is `Cell` the *blessed* heterogeneity boundary (formalize it) or a
leak to be closed (add real sum/union types)?

**T2. Checked vs lowerable.** Two sets with a gap: everything checks, only the `scalarType` subset
executes. Is the gap deliberate (types are descriptions; lowering is a separate concern) or
accidental (the lowering subset just hasn't grown)? The `Option` alias and `promote` mismatch show
the gap already bites.

**T3. Nominal vs structural.** Records/events are nominal; `Cell` graphs are the ultimate structural
representation. The self-hosted compiler needs to *name* types as data (parse `Opt<Cell>` into a
`Type` tree) — currently impossible in-language.

**T4. Inference anchoring.** First-element anchoring is simple but rejects reasonable code
(`[1, optInt]`); expected-type propagation exists (the same `context.result` channel) but is uneven
(works for `return []`/`f([])`, not list literals).

**T5. The goal-directed leak.** Comparisons returning the right operand's type is honest about VM
semantics but surprising; `for`/`deliveryTarget` disagree about `Opt` peeling. A coherent rule
("`Opt` is peeled exactly at consumption boundaries X, Y, Z") would help.

**T6. Sum types.** `Opt` and `Result` are hand-rolled sums with dedicated syntax (`?`/`!`/`??`/`?.`,
`match` exhaustiveness). A general `enum`/union decl kind would subsume them — or the special cases
could be documented as the *intended* permanent surface (Rust's `Option`/`Result` precedent).

## 4. Rationalization directions (for expert review)

*Tension → direction map:* T1 (heterogeneity) → D3/D4; T2 (checked vs lowerable) → D2; T3 (nominal
vs structural) → D3 (type-as-cell-data encoding) and Stage 6; T4 (inference anchoring) → D2; T5
(`Opt`-peeling rule) → D2; T6 (sum types) → D4/D5.

**D1. Status quo + documentation.** Ratify the current design: nominal types, `Cell` as the blessed
heterogeneity boundary, `Opt`/`Result` as the only sums, sentinels as an internal implementation
detail. Fix only the bugs (promote, Option, reserved names, shadow list). Lowest risk; leaves the
checked/lowerable gap and the in-language type-representation problem.

**D2. Minimal coherence pass.** D1 plus: unify `any`/`<any>` spelling; resolve `Option` (implement
in `scalarType` or remove); fix `promote` signature; close or document the `scalarType` subset
explicitly (e.g. a `lowerable` predicate the checker can query); align first-element anchoring with
expected-type propagation; document the `Opt`-peeling rule.

**D3. Cell-formalized.** D2 plus: make `Cell` a first-class *construction* API for heterogeneous
structure — bless `std:zigzag` (`zz.*`) node-building verbs, specify the R1 cell schema
(`+d.name`/`+d.grab`/`+d.step`) as the canonical tree encoding, give `Cell` documented conversion
discipline (what may/may not be stored across checkpoints — already partially documented as
"session-local"). Matches the metaprogramming philosophy; no sum types needed.

**D4. Real sum types.** Add `enum Name { Ctor(T,…) }` decl kind (or `type` aliases + unions) with
`match` exhaustiveness generalized. Subsumes `Opt`/`Result` over time; large change across
parser/checker/compiler/ patterns; must respect goal-directed semantics (`?`-unwrap is VM `#Fail`,
not just pattern matching).

**D5. Full ADT (Haskell-style).** Parametric ADTs with type-class-like dispatch. Almost certainly
too large; listed for completeness — experts should say why not if they disagree.

## 5. What the experts are asked

Each reviewer addresses: (a) which direction (D1–D5) or hybrid is right for VAgent *given its actual
semantics* — goal-directed evaluation, arena cells, the metaprogramming surface, the self-hosting
goal; (b) concrete carve-outs in §2.4 that are bugs vs deliberate; (c) what a coherent end-state
type system looks like; (d) what must NOT change (invariants: goal-directed truth, cell topology,
turn boundaries, Spool-Mesh isolation, the `StagedDriver` migration seam).

## 6. Review records

- `design/projects/vagent-type-system-review/brief-common.md` — shared brief
- `design/projects/vagent-type-system-review/findings.md` — the verified investigation (§2's source)
- `design/projects/vagent-type-system-review/r1-*.md` — expert reviews: `vagent-codebase`,
  `vortex-codebase`, `vagent-expert`, `technical-writer`, `julia-expert`, `haskell-expert`,
  `rust-expert`, `sarl-expert`

## 7. Disposition (round 1)

### 7.1 Convergence

| Reviewer         | Verdict                                                                           |
| ---------------- | --------------------------------------------------------------------------------- |
| vagent-codebase  | D2+D3 hybrid; defer D4; reject D5; checked⊋lowerable = deliberate boundary + debt |
| vortex-codebase  | D2+D3 hybrid; reject D4/D5                                                        |
| vagent-expert    | D2 + D3's documentation half; reject D4/D5; cell-encoded `Type` for Stage 6       |
| technical-writer | publishable as draft; 16 errors fixed in §2.4 renumbering + citations             |
| julia-expert     | D2 + union/`Any` half of D4 ("D2.5"); reject enum decl-kind, D5                   |
| haskell-expert   | D2 now + D3 end-state + scoped-D4 later; reject D5; proposes `cast_cell<T>`       |
| rust-expert      | D2+D3 now, D4-lite (non-parametric enums) scoped; reject D1/D5                    |
| sarl-expert      | D2 fully + D3 scoped to formalization; reject D4-as-drafted, D5                   |

**Unanimous**: D5 rejected; D2 endorsed by all eight. **Near-unanimous**: D3 (Cell-formalized) —
every reviewer endorses it in some scope; Haskell and Rust want it now, others scoped.
**Contested**: D4 — Haskell allows a scoped version later, Rust a lite version, Julia only the
union/`Any` half, vagent-expert/vortex/SARL reject or tightly scope it; vagent-codebase defers it
pending the enum-ready pattern machinery's multi-layer cost.

### 7.2 Adopted direction: D2 now → D3 → D4-lite only if earned

### Phase 1 — D2 minimal coherence (do first, before Stage 6 checker work)

Bugs to fix (all verified, none debatable):

1. **Silent stubbing of unlowerable defs** (vagent-codebase, most serious): `emitDeclHead`
   (`decls.cpp:250-265`) silently stubs member-def bodies whose types can't lower into
   `image.stubbed` (`decls.hpp:86`), which `vagent run` never reports (`main.cpp:138-147`) — a
   checked program can run with defs silently no-op'd (pinned by
   `vagent_executor_test.cpp:786-809`). Either surface the stub in `run` output or refuse at check
   time.
1. **`promote` three-way mismatch** — checker `(Cell, Opt<Int>) → Result<MicroVersion, ZigzagError>`
   (`checker.cpp:1245-48`, matches spec), compiler `#ZZ_PROMOTE → Cell` arity 1 (`compiler.cpp:359`,
   also `compiler.cpp:447`, `materialize.cpp:536`), host impl `Str`-or-none
   (`vortex_stdlib.cpp:3152-3169`, 2 inputs at :6727-38). **Uncallable end-to-end** — and NOT
   fixable by table-edit alone: the checker's `Opt<Int>` budget param doesn't match `#ZZ_PROMOTE`'s
   int64 contract. Align signature, lowering, and host op together.
1. **Builtin signature drift** (vagent-codebase): builtin signatures are hand-duplicated across ≥5
   sites (checker `function()`, compiler `isBuiltinCall`/`kBare`/module tables, `materialize.cpp`
   `k*Calls`) and have already drifted — `byte_at`→`Int` vs checker's `Opt<Int>`
   (`compiler.cpp:1508-1516`), `pos` arity, `promote`/`Option` above, and the `std:zigzag`
   *coverage* asymmetry (§2.4D: 16 lowerable vs 9 checkable verbs). Single-source the signature
   table or add a consistency test that diffs the two tables.
1. **Opaque-type tenants** (sarl-expert): the checked⊋lowerable gap is deliberate, but its tenants
   are accretion — `ZigzagError` is user-spellable with zero doc presence (`checker.cpp:853-856`),
   `CellValue` is a v4.0 construct absent from the user guide's type table, `Result` is a
   pseudo-type. Until `promote`'s signature is resolved, `ZigzagError` should be unspellable;
   `CellValue` should be documented in the user guide or folded into a real enum story (Phase 3).
1. **`Option` alias trap** — either implement in `scalarType` or remove from `isOptType`.
   `Option<Int>` passes `check`, fails `run` (reproduced live by rust-expert).
1. **`any`/`<any>` duality** — worse than cosmetic: `Type::operator==` is name-string equality
   (`ast.hpp:19`), so the two spellings are nominally distinct types that `compatible()` treats
   asymmetrically (only `"<any>"` wildcards, `checker.cpp:756`). Pick one spelling; recommend
   `<any>` internally, and decide whether `Any` becomes spellable (see §7.4).
1. **`builtinTypes` shadow hole** — extend the 15-name guard (`checker.cpp:3793-3799`) to all
   scalar/builtin names; `record Cell {}` currently passes check and collides with the scalar type
   name.
1. **`checker.vagent` drift** — `is_meta_reserved` 24 vs 29 names; `is_subtype`'s
   `Cell`-admits-anything is inverted vs C++; dead `infer_*` code operates on bare names. Either
   port faithfully (needs the type-as-data encoding, §7.2) or delete the dead defs and document that
   the stage is structural-only.
1. **`<range>` vestige** — `Range` infers `List<Int>`; remove the `scalarType` mapping and sentinel,
   or document why it stays.
1. **`spawn`/`adopt` stale comment** (`checker.cpp:303-307`) — they yield bare `Agent`/`Intention`.
1. **`Result` has no consumption syntax** — CtorPattern knows only `Some` + record/event names
   (`checker.cpp:2241-2280`); spec examples use `Ok(?v)`/`Err` patterns
   (`vagent-agent-language.md:3510,3523`) that don't exist; `promote`'s `Result` is uninspectable
   in-language. Either add `Ok`/`Err` ctor-pattern support for `Result` or restrict `Result` to
   host-internal signatures.
1. **Constructor expressions missing** — `Some(3)`/`Pt(1,2)` → `UnknownName` while the corresponding
   *patterns* work. VAgent destructures sums it cannot construct — even for built-in `Opt`. Minimum
   fix: `Some(v)` and `none` expressions (needed anyway); record/event ctor expressions are the
   D4-lite question.

Deliberate — document, don't change:

- Comparisons yield right operand's type; `&`→right, `|`→left-anchored, `++` on Str+List — spec'd
  goal-directed typing (§8.2, user guide:492-499). Doc fix: one §8.7 line, not semantics.
- `for` doesn't peel `Opt` vs `deliveryTarget` peeling all — coherent domain difference
  (element-type vs recipient-shape); document the rule.
- `m[k]` read `Opt<V>` / write `V` — exactly `Map.lookup`/`insert`.
- Signature invariance + value covariance — nominal-faithful (SARL/Java).
- First-element literal anchoring — improve via expected-type propagation (below), but
  `[optInt,1]`-style anchoring is not a bug per se.

Coherence fixes (the "rationalize" half of D2):

- **`lowerable()` predicate** — expose the `scalarType` subset as a queryable predicate
  (checker-side `lowerable(Type) -> Bool` mirroring `scalarType`); spec already has the "phantom"
  marking discipline — align them so check-but-can't-run is *marked*, not discovered at lowering.
  vagent-codebase's refinement: the gap is **two things** — a deliberate boundary (scalar fragments
  can't carry agent-runtime handles; those live in the spine/`+d.step` regime) plus accumulated debt
  inside it. The predicate should encode the deliberate part; the debt is what Phase-1 bug fixes
  remove.
- **Expected-type propagation for literals** — `[1, optInt]` should infer `List<Opt<Int>>` via
  pairwise join (julia/rust experts independently proposed); `List<<any>>` already does this for
  `[]`. Bounded change in `checker.cpp` list-literal inference.
- **`CellList` special case** — document `List<Cell>`→`Scalar::CellList` as the one typed-list
  lowering specialization.
- **`Code<T>` invariance comment** (`checker.cpp:776-780`) is stale — `compatible()` recurses
  covariantly; fix comment.
- **Type-as-data encoding** — for Stage 6 (in-language checker), encode `Type` trees as cells:
  either bless `typeName()` strings round-tripped through `parseTypeString` (`r1_ast.cpp:24-57`), or
  a canonical cell schema (`name` + `args` children). Decide before checker.vagent grows real
  inference — vagent-expert's G21-drift warning applies: every type-surface feature must be
  mirrorable in-language.

### Phase 2 — D3 Cell-formalized (the end-state)

Unanimous-ish endorsement. Formalize `Cell` as the blessed heterogeneity boundary — the honest
`Object`/`Ref{Any}`/`Dynamic` analog:

- **Specify the cell schema**: grab/step ranks currently carry ≥3 coexisting conventions (term
  step-chains, head+grab/step trees, stdlib chain lists) with nothing rejecting wrong shapes
  (vortex-codebase). D3 requires ONE specified schema per product kind — R1 AST
  (`+d.name`/`+d.grab`/`+d.step`/ `+d.values`) is the first.
- **Construction discipline**: bless the `std:zigzag` (`zz.*`) scalar verbs for tree-building
  (already sufficient for exprparse's `(Int,Cell)` plan); consider a `zz.node(kind,text,kids)`
  convenience but it's optional — `set_link` chains suffice.
- **Lifetime rules documented**: `invokeScoped` mark+release dangles returned cells — `invoke` is
  required for cell-returning staged defs; `promote()` is the only ephemeral→persistent road; refs
  never cross Spool-Mesh. Session-locality already documented; tighten it.
- **`cast_cell<T>(c): Opt<T>`** (haskell-expert proposal): the checked narrowing path —
  `fromDynamic` analog — gives `Cell` a typed read discipline without coercion. Evaluate in Phase 2
  design.
- **Spellable `Any`?** (julia-expert): `<any>` is a bidirectional gradual wildcard, not a proper top
  type. If `Any` becomes spellable it must be the *same* sentinel — one name, documented boundaries
  (run args, `value_of`, map values). SARL-expert cautions: no spellable `any`/`Object`/union beyond
  what's sanctioned — decide deliberately, not by accretion.

### Phase 3 — D4-lite, only if earned

The strongest argument (rust/haskell experts): VAgent **destructures sums it cannot construct** —
`Some(?v)`/`Pt(?a,?b)` patterns work, `Some(3)`/`Pt(1,2)` expressions don't; spec promises
`Ok`/`Err` that don't exist. Two scoped options, pick after Phase 1-2:

- **D4a — constructor expressions only**: `Some(v)`, record/event ctor expressions `Point{x:1,y:2}`
  — closes the construct/destructure asymmetry without new type machinery. Small, clearly needed.
- **D4b — non-parametric closed enums** (rust-lite): `enum` decl kind, cell-graph-lowered,
  `match`-exhaustive, no `?`-unwrap sugar (that stays `Opt`-only→`#Fail`). Only if a real consumer
  emerges (`Result` value position is the candidate). Parametric ADTs (D5) remain rejected —
  unanimous.

### 7.3 Invariants (all reviewers concur)

- No implicit coercion into `Cell`; `Cell` stays checker-opaque.
- Goal-directed `#Fail`/`ContractViolation` unwrap semantics unchanged; `?` stays `Opt`-only.
- Metamodel decls (`agent`/`capacity`/`skill`/etc.) never become types.
- Signature invariance stays; value-position covariance stays as-is.
- Every type-surface addition must be mirrorable by the self-hosted pipeline (G21 drift bound).
- Phantom/deferred discipline (§1 status table) stays the marking mechanism for
  check-but-unimplemented.
- Spool-Mesh isolation: cell refs never cross arenas; `Cell` values are session-local.

### 7.4 Open questions for round 2 / implementation

1. Spellable `Any`: yes-as-sentinel-alias, or keep `<any>` internal? (julia vs sarl split)
1. `cast_cell<T>`: worth the surface, or is `Opt`-returning `follow`-style verbs enough?
1. `Result`: promote to full sum (D4b) or restrict to host signatures + add `Ok`/`Err` ctor-patterns
   only?
1. Does `lowerable()` belong in the checker API or as a spec-marked attribute on signatures?
1. Type-as-data: `typeName` strings vs canonical cell schema — decide before Stage 6
   checker-in-language work begins.
1. `for`/`deliveryTarget` `Opt`-peeling: one documented rule or two deliberate ones?
1. Comparison operand typing (contested): §2.4E records comparisons yielding the right operand's
   type as deliberate goal-directed semantics — but the VM emits `Bool` unconditionally
   (`vortex_vm.cpp:714-789`), so the declared type is never validated against the produced value.
   vortex-codebase leans bug ("gate/condition-only by rule, or `return right` is a leak"); R2 must
   rule: keep-and-document, refuse comparisons in value position, or change inference to `Bool`.
1. `promote` coherent signature (contested): three candidates on the table — spec's
   `(Cell, Opt<Int>) → Result<MicroVersion, ZigzagError>` (requires D4-lite `Result` consumption to
   be useful), vortex-codebase's `promote(Cell, Opt<Int>) → Opt<Str>` (host impl already returns
   string-or-none), vagent-codebase's `(Cell, Int): MicroVersion` with failure via `#Fail`. R2 must
   pick the direction Phase 1 implements.
