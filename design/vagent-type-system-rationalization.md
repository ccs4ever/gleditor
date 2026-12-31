# VAgent type-system rationalization

> **Superseded in part (4.1).** `Bool`, `true`, `false`, `Opt<T>`, `Some(v)`, `opt?`, `opt!`, `?.`
> and `??` have since been removed from VAgent: success and failure are the only truth, and a place
> initialised to `none` may be empty. Read the Option and Boolean-tier material below as history;
> see [the goal-directed truth plan](vagent-goal-directed-truth.md).

| field     | value                                                                                                                                                                                                                                                                           |
| --------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| version   | 1.1 (see [Appendix](#appendix-versioning-and-change-history))                                                                                                                                                                                                                   |
| status    | revised post-review — five-round multi-expert review converged: every critic's final verdict is CONVERGED with zero BLOCKING/MAJOR findings (`design/projects/vagent-type-system-review/README.md`, `r5-disposition.md`); §7.5 records a post-convergence wire-format amendment |
| companion | `design/projects/vagent-type-system-review/` (review archive: brief, findings, r1–r5 reports and dispositions), `design/vagent-metacircular-missing-features.md`, `design/vagent-metacircular-compiler-implementation.md`, `design/vagent-agent-language.md`                    |
| baseline  | verified code state §2 cites — `apps/common/xanadu/vagent/{checker,compiler,parser}.cpp`, `apps/common/xanadu/vagent/stdlib/*.vagent` (plus the `decls`/`materialize`/VM lowering sites referenced inline)                                                                      |
| scope     | whole-system type-system rationalization: the carve-out catalog (§2.4), the design tensions (§3), directions D1–D5 (§4), the phased disposition plan (§7), and the §7.5 wire-value amendment                                                                                    |

This document takes a whole-system look at VAgent's type system: what exists, where the special
cases and carve-outs are, and what a more coherent design would look like. It builds on the verified
investigation in the review brief (`design/projects/vagent-type-system-review/brief-common.md`) and
the code it cites. Where the spec (`vagent-agent-language.md`), the user guide, and the
implementation disagree, the implementation is truth and the divergence is itself a finding.

______________________________________________________________________

## Contents

- [1. Why now](#1-why-now)
- [2. Current inventory (verified against code)](#2-current-inventory-verified-against-code)
- [3. The design tensions](#3-the-design-tensions)
- [4. Rationalization directions (for expert review)][toc-01]
- [5. What the experts are asked](#5-what-the-experts-are-asked)
- [6. Review records](#6-review-records)
- [7. Disposition (rounds 1–5, converged)](#7-disposition-rounds-15-converged)
- [Appendix: Versioning and Change History](#appendix-versioning-and-change-history)

______________________________________________________________________

## 1. Why now

The self-hosting compiler work exposed the type system's fault lines:

- `exprparse.vagent` could not return a parse tree because nothing in the language lets a `def` hand
  back heterogeneous structure ergonomically — `Cell` looked like an `any` type but is not one at
  the checker.
- `stdlib/checker.vagent` had to *reimplement* a checker and could only manage a structural pass,
  because the real `Checker`'s rules (recursive `Type` trees, `compatible()`, `validateType`) have
  no in-language representation.
- Every stage product is a flat string inside a `Cell` because there is no cheap/ergonomic typed way
  to say "a tree of nodes" (`Cell`/`List<Cell>` express the shape; per-node `zz.*` construction cost
  and the `asString` decode were the real blockers).

The type system was designed for the *surface* language — agents, beliefs, events — and the
metaprogramming substrate (`Cell`, `Code<T>`, `cells"…"`, `run`) grew around it as special cases.
The result works, but the seams show.

______________________________________________________________________

## 2. Current inventory (verified against code)

### 2.1 The grammar

```text
Type ::= Ident ['<' Type {',' Type} '>'] | '[' Type ']' | '(' [Type {',' Type}] ')' | 'MicroVersion'
```

(`parser.cpp:461-519`, spec §8.9). `Type{name, arguments[]}` is a recursive tree (`ast.hpp:16-20`);
`typeName()` renders `List<T>` as `[T]`. Nesting is syntactically unbounded.

### 2.2 What the checker knows

- **Scalars**: `Int`, `Float`, `Str`, `Bool`, `()`, `Duration`, `Time`, `Agent`, `Space`,
  `Intention`, `Timer`, `Cell`, `Event`, `Code`, `MicroVersion`, `CellValue`, `ZigzagError`
  (`checker.cpp:853-856`).
- **Parameterized**: `List`/`Opt`/`Option` (arity 1), `Map`/`Result` (arity 2), `Tuple` (variable),
  `Code` (0-1) (`checker.cpp:857-873`).
- **User types**: only `record` and `event` decls supply type names (`checker.cpp:857-863`).
  `agent`/`predicate`/`question`/`skill`/`behavior`/`capacity` do not — they are not types.
- **Sentinels** (unspellable as type names in source; `<bottom>`/`<unknown>`/`<any>`/`<none>` minted
  at `checker.cpp:73-76` — `<range>` has no mint site, read-only vestige): `<bottom>`, `<unknown>`,
  `<any>` (checker spelling) / `any` (compiler `resultType` spelling — a duality), `<none>`
  (reachable via the `none` literal), `<range>` (vestigial; `Range` now infers `List<Int>`).
- **Subtyping**: exactly one relation — `Event` inheritance
  (`subtype()`→`inherits(…,DeclKind::Event)`, `checker.cpp:729-734`).
- **Variance**: value positions covariant via pairwise `compatible()` recursion (`List<Int>` fits
  `List<Opt<Int>>`, `Code<Int>` fits `Code<Opt<Int>>`; `checker.cpp:754-788`); declaration
  signatures **invariant** (`signaturesEquivalent` uses `Type::operator==`, `checker.cpp:144-153`).
- **Literal inference anchors on the first element/arm**: `[optInt, 1]` → `List<Opt<Int>>` passes;
  `[1, optInt]` fails `expected Int, got Opt<Int>` (`checker.cpp:2882-2892`).

### 2.3 What lowers

`scalarType()` (`compiler.cpp:57-80`) admits only `Opt`/`Map`/`Tuple`/`List` parameterized heads
plus bare scalars (`Int Float Str Bool () Cell MicroVersion <any> <range>`). Everything else —
`Code<T>`, `Result`, `CellValue`, `ZigzagError`, `Duration`, `Time`, `Agent`, `Space`, `Intention`,
`Timer`, `Event`, all user record/event names — **checks but refuses at fragment lowering**
("outside the scalar lowering subset", `compiler.cpp:200-205` and siblings). The checked set is
strictly larger than the executable set. Two routing notes: `<any>`/`any` is admitted as a bare
scalar head in *both* spellings — the checker's `<any>` and the compiler's `any` are distinct `Type`
values (`ast.hpp:19` deep equality) that happen to share one lowering slot; and `List<Cell>` alone
gets a lowering specialization (`Scalar::CellList`) — every other parameterized head lowers
generically or not at all.

### 2.4 The carve-out catalog

Every special case found in the investigation, grouped by kind:

#### A. Alias/dual-spelling traps

- `Option<T>` — checker accepts as `Opt` alias (`isOptType`, `checker.cpp:26-28`) and `compatible()`
  treats them equal, but `scalarType` matches only `"Opt"` → `Option<Int>` refuses at lowering
  (reproduced live). No occurrences found in the tree; a latent footgun.
- `any` vs `<any>` — two spellings of the internal wildcard coexist (checker mints `"<any>"`,
  compiler `resultType` produces `Type{"any"}`); `scalarType` accepts both (`compiler.cpp:78`).

#### B. Return-only / signature-only pseudo-types

- `Result<T,E>` — return types only (`signatureResult` flag, `checker.cpp:884-885`); a user
  `record Result` may shadow the builtin (deliberate, tested — `checker.cpp:860-863`,
  `vagent_checker_test.cpp:1964-1972`). Checks, never lowers, has no consumption syntax — **but it
  is designed-deferred, not accretion**: spec §10.4 spells it (`vagent-agent-language.md:2158`), the
  missing-features doc designs `Result<_, ZigzagError>` returns across the whole `std:zigzag`
  surface (P27, `vagent-metacircular-missing-features.md:239-284`), and `read_file`/`read_stdin` are
  designed `Result`-producing ops (`vagent-agent-language.md:2120-2121`).
- `Code<T>` — neither form lowers (`scalarType` → nullopt for parameterized and bare `Code` alike);
  bare `Code` is the parameter wildcard at the checker.

#### C. Opaque/internal types

- `<bottom>`/`<unknown>`/`<none>`/`<range>` — internal sentinels; `<range>` is vestigial since
  `Range` now infers `List<Int>` but `scalarType` still maps it (`compiler.cpp:77`).
- `CellValue` — closed scalar variant `{Str,Int,Float,Bool}`; admits its members where expected but
  does not itself fit a scalar slot. Checks, never lowers; absent from the user guide's type table.
- `ZigzagError` — appears only as `promote`'s `Result` error parameter; absent from the user guide
  but spelled in spec §10.4 (`vagent-agent-language.md:2158`) and throughout the missing-features
  P27 `std:zigzag` `Result` proposal — designed-deferred, not undocumented.
- `deferredMapValueCategory` — `validateType` refuses `Map` value types `Agent`/`Space`/
  `Intention`/`Timer`/`Event`/`Result` as deferred (`checker.cpp:835-849`, `887-897`; literal
  inference `2783-2790`). Deliberate residency restriction; Phase-2 D3 must extend it explicitly for
  `Cell`-valued maps.
- `Cell` — the de-facto heterogeneous container at runtime, but an opaque nominal scalar at the
  checker: no literal coerces to it (`expected Cell, got [Str]`). Construction requires
  `zz.make_cell` (`checker.cpp:1229-1230`), record/term literals, or `std:meta make_cell(any)`
  (`checker.cpp:1306`; `cells"…"` yields `List<Cell>`, not `Cell` — §2.4F).

#### D. Signature/runtime mismatches

- `std:zigzag promote` — checker: `(Cell, Opt<Int>) → Result<MicroVersion, ZigzagError>`
  (`checker.cpp:1245-1248`); compiler: `#ZZ_PROMOTE → Cell`, arity 1 (`compiler.cpp:359`, also
  `compiler.cpp:447`, `materialize.cpp:536`); host impl returns version-string-or-none
  (`vortex_stdlib.cpp:3159-3169`, bound as `{root, maxOps}` at `:6727-6738`). Uncallable end-to-end.
  **Resolved by §7.4-Q8: signature becomes `(Cell, Opt<Int>) → Opt<MicroVersion>`** — MicroVersion's
  runtime representation IS the version string the host returns. The same verb is spelled
  inconsistently across docs/code: `std:zigzag:promote` (user guide, including a stale four-arg form
  at `docs/vagent-user-guide.md:1884`), `std:zigzag/promote` (`compiler.cpp:359`),
  `std:zigzag promote` (this catalog) — pick one.
- `std:zigzag` coverage asymmetry — the compiler lowers 16 `zz.*` verbs (`compiler.cpp:354-371`) but
  the checker declares only 9 (`checker.cpp:1228-1249`). `step`, `insert`, `unlink`, `link`,
  `delete`, `clone_chain`, `duplicate` are lowerable but not checkable — they fall through to
  `UnknownName`. The inverse direction of the checked-but-not-lowerable gap: here the *checker* is
  narrower than the *lowerer*. Related drift in the same table family is the worst in the system —
  `std:hypertime` has **five declaration sites that disagree**: checker (`checker.cpp:1182-1211`),
  compiler module-call (`compiler.cpp:373-400`), compiler `kBare` duplicates
  (`compiler.cpp:448-468`), materialize mirrors (`materialize.cpp:489-504,548-563`), and VM `regN`
  bindings (`vortex_stdlib.cpp:8473-8488`, which match the *checker* arities). On top of that, spec
  §10.6 (`vagent-agent-language.md:2205-2238`) specifies a **different API** — `path(from,to)`,
  `head(branch: Str)`, `repoint_head(branch, target)`, `heads()→Map<Str,MV>`, `branch(v)→Str` —
  agreeing with the lowering arities on only 3 of 5 disputed verbs and matching none of their
  semantics (it does agree with checker+VM on the ~7 uncontested verbs). There is no oracle: an
  owner ruling must pick the intended API before any consistency test can adjudicate (Phase-1 item
  3). The `Opt` drift is bidirectional — `parent`/`next`/`jump_ancestor` non-`Opt` in checker vs
  `Opt` in compiler+spec (checker is the outlier), `parse` `Opt` in checker+spec vs non-`Opt` in
  compiler. And a third drift class sits underneath: eleven VM handlers return `{}`→`noneCell` for
  versions the bound store doesn't contain (`vortex_stdlib.cpp:3509-3598`), so `lca`, `depth`,
  `children`, `to_str`, `latest`, `head`, `branch` are typed non-`Opt` in *both* checker and
  compiler yet yield `none` — spec §10.6's own prose documents the none-yield while its signatures
  type non-`Opt`, so the spec is internally inconsistent here too. `repoint_head`'s VM handler
  returns `Bool` under a declared `()` (`vortex_stdlib.cpp:3580-3582`), and `heads` is `List` in all
  code vs `Map` in spec.
- `std:map` coverage asymmetry — the largest instance: six compiler module-call entries
  (`compiler.cpp:343-352`), six `kBare` names (`compiler.cpp:435-442`), and materialize mirrors
  implement six map verbs, while the checker has **no** `std:map` anywhere — no signature block and
  no import-whitelist entry, so `import std:map` is refused at check time. The verbs are reachable
  only via hand-built staged manifests fed directly to `materializeFragment`
  (`vagent_executor_test.cpp:14945+`), which bypass `check()`; every real source path runs
  `compileArtifacts` → `check()` (`frontend.cpp:41` via `staged_driver.cpp:21-38`). Status undecided
  — dead table vs missing checker surface vs staged-pipeline-internal; Phase-1 rules it
  staged-internal unless a `.vagent` consumer emerges.
- Method-surface drift — the checker admits `m.contains`/`m.has` (`checker.cpp:1650`),
  `opt.unwrap()`/`o.unwrap()` (`checker.cpp:1670-1676`, ~1716-1720), and SafeNav forms
  `m?.get`/`opt?.unwrap` (`checker.cpp:1686-1720`), but the compiler's `mapMethod` table carries
  only `get`/`set`/`has`/`keys`/`len` (`compiler.cpp:481-490`) — no `contains`, no `unwrap` — and
  its call arm requires a `Field` callee (`compiler.cpp:1781-1790`) — check-pass/lower-refuse that
  feeds `emitDeclHead`'s silent stub.
- `spawn`/`adopt` — yield bare `Agent`/`Intention`; the `Opt` comment at `checker.cpp:303-307` is
  stale.

#### E. Inference/typing quirks

- Comparisons — **resolved in R2, deliberate**: scalar comparisons produce the right operand on
  match and `#Fail` on mismatch (`compiler.cpp:3274-3279` gates `copy(output, rightValue)` on the
  internal `matches` Bool temp — the VM's `Bool` output never reaches the surface value), matching
  the checker's `return right` (`checker.cpp:2497-2512`) and spec (user guide:492-499,
  `vagent-agent-language.md:865`). MicroVersion comparisons genuinely produce `Bool`
  (`compiler.cpp:3263-3273` — `#HYPER_CMP` sign compare, no fail gate), matching the checker's
  `named("Bool")` arm. Real defects live next door (Phase-1): three MicroVersion surface-form
  families — ungated condition comparisons, match guards on `"@…"` strings, pattern tests comparing
  sigil literals to bare-`str()` outputs (item 14) — plus the emitter `Bool` divergence (item 15).
- `&` → right type (`checker.cpp:2496`), `|` → left-anchored result (`checker.cpp:2471-2493`).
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
- `code"…"` literal → `Code<T>` where `T` = body's inferred result; diverging body → `Code<()>`
  (`checker.cpp:3226-3321`).
- `cells"…"` path → `List<Cell>` (`checker.cpp:2893-2910`); creation (`%`) steps are impure.
- Tuple pattern-let with all-irrefutable subpatterns needs no `else`; patterns containing refutable
  subpatterns DO require a diverging `else` (`checker.cpp:41-57`, `2660-2680`).

#### G. Meta/checker drift

- `stdlib/checker.vagent` is structural-only (bracket balance + reserved names, vs C++'s
  `isStdMetaReservedName` 29-name list at `checker.cpp:158-170`); its `is_meta_reserved` mirrors 24
  names vs C++'s 29; its `is_subtype` treats `expected=="Cell"` as admit-anything — the opposite of
  C++. The real type checker has no in-language port.
- `builtinTypes` shadow list guards only 15 names (`checker.cpp:3793-3799`) —
  `record Cell {…}`/`record Tuple {…}` are declarable and collide with scalar type names (likely
  accidental).
- `marshalTermExpr` (`marshal.hpp:60-130`) whitelists child kinds — List/Tuple/Map/Cells/Code
  children refused in record literals (it does recurse Record/Term structure, `marshal.hpp:94-117`);
  expression-position record literals pass no resolver → ground-terms only (literals with no
  identifier/expression children, `compiler.cpp:1390`).
- Phantom/deferred surfaces: `tab_end`, `bal`, `for believes`, belief queries in condition
  positions, actor-executor integration — checker- admitted, compiler-refused, spec-marked.
- `CellList` — `List<Cell>` collapses to a dedicated `Scalar::CellList` (`compiler.cpp:58-60`), a
  lowering special case with no type-level meaning.
- Stale `Code<T>`-invariance comment (`checker.cpp:776-780`) — actual `compatible()` recurses
  covariantly on `Code` arguments too.

______________________________________________________________________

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

**T5. The goal-directed leak.** (Goal-directed = the VM's `#Fail`/backtracking truth semantics, spec
§8.2.) Comparisons returning the right operand's type is honest about those semantics — resolved
deliberate in R2 — but surprising; `for`/`deliveryTarget` disagree about `Opt` peeling. A coherent
rule ("`Opt` is peeled exactly at consumption boundaries X, Y, Z") would help.

**T6. Sum types.** `Opt` and `Result` are hand-rolled sums with dedicated syntax (`?`/`!`/`??`/`?.`,
`match` exhaustiveness). A general `enum`/union decl kind would subsume them — or the special cases
could be documented as the *intended* permanent surface (Rust's `Option`/`Result` precedent).

______________________________________________________________________

## 4. Rationalization directions (for expert review)

*Tension → direction map:* T1 (heterogeneity) → D3/D4; T2 (checked vs lowerable) → D2; T3 (nominal
vs structural) → D3 (type-as-cell-data encoding) and Stage 6 of the metacircular-compiler roadmap
(`design/vagent-metacircular-compiler-implementation.md`); T4 (inference anchoring) → D2; T5
(`Opt`-peeling rule) → D2; T6 (sum types) → D4/D5.

**D1. Status quo + documentation.** Ratify the current design: nominal types, `Cell` as the blessed
heterogeneity boundary, `Opt`/`Result` as the only sums, sentinels as an internal implementation
detail. Fix only the items adjudicated as bugs (candidates: promote, `Option`, reserved names,
shadow list). Lowest risk; leaves the checked/lowerable gap and the in-language type-representation
problem.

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

______________________________________________________________________

## 5. What the experts are asked

Each reviewer addresses: (a) which direction (D1–D5) or hybrid is right for VAgent *given its actual
semantics* — goal-directed evaluation, arena cells, the metaprogramming surface, the self-hosting
goal; (b) concrete carve-outs in §2.4 that are bugs vs deliberate; (c) what a coherent end-state
type system looks like; (d) what must NOT change (invariants: goal-directed truth, cell topology,
turn boundaries, Spool-Mesh isolation, the `StagedDriver` migration seam — the host loop that runs
self-hosted compiler fragments turn-by-turn while the C++ compiler remains canonical).

______________________________________________________________________

## 6. Review records

The archive lives in `design/projects/vagent-type-system-review/`; its `README.md` indexes the
panel, each round's scope and verdicts, and the outcome.

- `design/projects/vagent-type-system-review/brief-common.md` — shared brief
- `design/projects/vagent-type-system-review/findings.md` — the verified investigation (§2's source)
- `design/projects/vagent-type-system-review/r1-*.md` — round-1 expert reviews: `vagent-codebase`,
  `vortex-codebase`, `vagent-expert`, `technical-writer`, `julia-expert`, `haskell-expert`,
  `rust-expert`, `sarl-expert`
- `design/projects/vagent-type-system-review/r1-disposition.md` — round-1 rulings
- `design/projects/vagent-type-system-review/r2-*.md` — round-2 severity critiques (same eight
  critics, vortex-design-critique format)
- `design/projects/vagent-type-system-review/r2-disposition.md` — round-2 rulings; §7.4 records the
  resulting decisions
- `design/projects/vagent-type-system-review/r3-*.md` — round-3 verification of the R2 folds, all
  eight critics
- `design/projects/vagent-type-system-review/r3-disposition.md` — round-3 rulings (five critics
  converged; every MAJOR folded)
- `design/projects/vagent-type-system-review/r4-*.md` — round-4 re-review of the three non-converged
  critics (`julia-expert`, `vagent-codebase`, `vagent-expert`)
- `design/projects/vagent-type-system-review/r4-disposition.md` — round-4 rulings (two converged;
  the `std:hypertime` five-site divergence and the none-yield class folded)
- `design/projects/vagent-type-system-review/r5-vagent-codebase.md` — round-5 re-review of the last
  non-converged critic
- `design/projects/vagent-type-system-review/r5-disposition.md` — round-5 rulings; **CONVERGED —
  gate met**: every critic's final verdict is zero BLOCKING + zero MAJOR

______________________________________________________________________

## 7. Disposition (rounds 1–5, converged)

### 7.1 Convergence

| Reviewer         | Verdict                                                                                       |
| ---------------- | --------------------------------------------------------------------------------------------- |
| vagent-codebase  | D2+D3 hybrid; defer D4; reject D5; checked-superset-of-lowerable = deliberate boundary + debt |
| vortex-codebase  | D2+D3 hybrid; reject D4/D5                                                                    |
| vagent-expert    | D2 + D3's documentation half; reject D4/D5; cell-encoded `Type` for Stage 6                   |
| technical-writer | publishable as draft; 16 errors fixed in §2.4 renumbering + citations                         |
| julia-expert     | D2 + union/`Any` half of D4 ("D2.5"); reject enum decl-kind, D5                               |
| haskell-expert   | D2 now + D3 end-state + scoped-D4 later; reject D5; proposes `cast_cell<T>`                   |
| rust-expert      | D2+D3 now, D4-lite (non-parametric enums) scoped; reject D1/D5                                |
| sarl-expert      | D2 fully + D3 scoped to formalization; reject D4-as-drafted, D5                               |

**Unanimous**: D5 rejected; D2 endorsed by all eight. **Near-unanimous**: D3 (Cell-formalized) —
every reviewer endorses it in some scope; Haskell and Rust want it now, others scoped.
**Contested**: D4 — Haskell allows a scoped version later, Rust a lite version, Julia only the
union/`Any` half, vagent-expert/vortex/the SARL expert (the agent-language family VAgent descends
from, spec §8.10) reject or tightly scope it; vagent-codebase defers it pending the enum-ready
pattern machinery's multi-layer cost.

### 7.2 Adopted direction: D2 now → D3 → D4-lite only if earned

### Phase 1 — D2 minimal coherence (do first, before Stage 6 checker work)

Bugs to fix (all verified, none debatable):

1. **Silent stubbing of unlowerable defs** (vagent-codebase, most serious): `emitDeclHead`
   (`decls.cpp:250-265`) silently stubs member-def bodies whose types can't lower into
   `image.stubbed` (`decls.hpp:86`), which `vagent run` never reports
   (`apps/vagent/main.cpp:138-147`) — a checked program can run with defs silently no-op'd (pinned
   by `vagent_executor_test.cpp:786-809`). Feeder evidence (R2): the method-surface drift in §2.4D —
   `m.contains`/`opt.unwrap()`/SafeNav forms pass check, refuse at lowering, land in the stub.
   Either surface the stub in `run` output or refuse at check time.
1. **`promote` three-way mismatch** — resolved signature per §7.4-Q8:
   `promote(Cell, Opt<Int>) → Opt<MicroVersion>` (was checker
   `(Cell, Opt<Int>) → Result<MicroVersion, ZigzagError>` at `checker.cpp:1245-48`, compiler
   `#ZZ_PROMOTE → Cell` arity 1 at `compiler.cpp:359`/`:447`/`materialize.cpp:536`, host impl
   `Str`-or-none at `vortex_stdlib.cpp:3159-3169`). Align all three tables plus the `Opt<Int>`→int64
   budget marshal at the `#ZZ_PROMOTE` boundary (`none` must encode the host's unbounded sentinel
   explicitly — a raw `noneCell` ref is a lazily-minted arena slot index, mint-order-dependent, so
   as an int64 budget it reads as an arbitrary small-or-large op count), and sync spec §10.4 + user
   guide (including the stale four-arg form at `docs/vagent-user-guide.md:1884` and the promote
   `Ok(?ver)` example at `vagent-agent-language.md:3510` → `Some`/`none`; `:3523`'s `read_file`
   `Ok(?src)` stays `Result` under Q3).
1. **Builtin signature drift** (vagent-codebase): builtin signatures are hand-duplicated across ≥5
   sites (checker `function()`, compiler `isBuiltinCall`/`kBare`/module tables, `materialize.cpp`
   `k*Calls`) and have already drifted — `byte_at`→`Int` vs checker's `Opt<Int>`
   (`compiler.cpp:1508-1516`), `pos` arity, `promote`/`Option` above, the `std:zigzag` *coverage*
   asymmetry (16 lowerable vs 9 checkable, §2.4D), the `std:map` zero-checker gap, the
   method-surface drift, and the five-site `std:hypertime` divergence (§2.4D — checker, module-call,
   `kBare`, materialize, VM `regN`, plus a spec §10.6 that specifies a different API). Prerequisite:
   an owner ruling on the intended hypertime API (spec §10.6's branch-name/path/heads API shape vs
   the implemented name-arithmetic surface — implemented hypertime is itself store-aware for the
   membership verbs, so the axis is API shape, not store-awareness) — the consistency test cannot
   adjudicate semantics. Scope must also cover the VM `regN` binding table and the none-yield class
   (eleven handlers return `noneCell`; seven verbs typed non-`Opt` in both checker and compiler;
   `repoint_head` returns `Bool` under `()`). Single-source the signature table or add a consistency
   test that diffs **all** the tables — module-call, `kBare`, `mapMethod`, materialize mirrors, VM
   `regN`, and declared-types-vs-none-yield — or the largest drift farms stay unmeasured.
1. **`std:map` status ruling** (vagent-codebase, R2): the six map verbs have lowering tables but no
   checker surface and no reachable import — document them as staged-pipeline-internal (checker
   whitelist stays closed) unless a `.vagent` consumer emerges, the same standard Phase 3 applies to
   D4-lite.
1. **Opaque-type tenants** (revised in R2 — designed-deferred, not accretion): the
   checked-but-not-lowerable gap is deliberate, and its tenants are *spec'd-but-unimplemented* —
   `ZigzagError`/`Result` are spelled in spec §10.4 and designed across the P27 `std:zigzag`
   surface; `CellValue` is a v4.0 construct absent from the user guide's type table. Actions:
   `CellValue` gets documented in the user guide or folded into a real enum story (Phase 3);
   `ZigzagError`/`Result` stay spellable as type names per spec §10.4 (unspellable would create
   spec/code divergence) but admit no constructors, patterns, or new user signature uses until
   P26/P27 land real `Result` producers — their coherence arrives via the `promote` resolution (Q8),
   which is what earns D4-lite's `Result` consumption work.
1. **`Option` alias trap** — either implement in `scalarType` or remove from `isOptType`.
   `Option<Int>` passes `check`, fails `run` (reproduced live by rust-expert).
1. **`any`/`<any>` duality** — `Type::operator==` is deep structural equality over
   `{name, arguments[]}` (`ast.hpp:19`), so the two spellings are nominally distinct types that
   `compatible()` treats asymmetrically (only `"<any>"` wildcards, `checker.cpp:756`). Pick one
   spelling; `<any>` internally per §7.4-Q1.
1. **`builtinTypes`/event-name shadow holes** — extend the 15-name type guard
   (`checker.cpp:3793-3799`) to all scalar/builtin names **with a carve-out for the deliberate,
   tested `record Result` shadow** (`checker.cpp:860-863`, pinned
   `vagent_checker_test.cpp:1964-1972`) and explicit `Option`/`Tuple` decisions (interacts with the
   `Option` item); cover the sibling event-name guard which has the same hole — `event()`'s builtin
   list carries `EffectDone` (`checker.cpp:720-723`; the meta reserved-name list is
   `isStdMetaReservedName` at `:158-170`) but the declaration guard omits it (~`3803-3811`), so
   `event EffectDone` collides exactly like `record Cell`.
1. **`checker.vagent` drift** — `is_meta_reserved` 24 vs 29 names; `is_subtype`'s
   `Cell`-admits-anything is inverted vs C++; dead `infer_*` code operates on bare names. Either
   port faithfully (needs the type-as-data encoding, §7.2) or delete the dead defs and document that
   the stage is structural-only.
1. **`<range>` vestige** — `Range` infers `List<Int>`; remove the `scalarType` mapping
   (`compiler.cpp:77`) **and** every dead arm: `resultType(Scalar::Range)` (`compiler.cpp:108-109`),
   `for`-in's `iterable.name == "<range>"` arm (`checker.cpp:~2991`), and the remaining sites
   (`compiler.cpp:613, 2719`, plus `materialize.cpp:621`'s `"Range"` in `mayBeCellRef`'s
   definite-scalar list) — or document why it stays.
1. **`spawn`/`adopt` stale comment** (`checker.cpp:303-307`) — they yield bare `Agent`/`Intention`.
1. **`Result` has no consumption syntax** — CtorPattern knows only `Some` + record/event names
   (`checker.cpp:2241-2280`); spec examples use `Ok(?v)`/`Err` patterns
   (`vagent-agent-language.md:3510,3523`) that don't exist. Per §7.4-Q3: `Result` stays spellable as
   a type name but is restricted to host-internal signature use — after Q8's `Opt` promote it has
   zero producers. `Ok`/`Err` ctor-patterns return only when P26/P27 land a real `Result` producer —
   adding patterns for a type nothing can produce recreates the construct/destructure asymmetry in
   miniature.
1. **Constructor expressions missing** — `Some(3)`/`Pt(1,2)` → `UnknownName` while the corresponding
   *patterns* work (`none` already parses as `ExprKind::None`, `parser.cpp:1070-1071`; the real gap
   is positional ctor-calls). VAgent destructures sums it cannot construct — even for built-in
   `Opt`. Minimum fix: constructor-call expressions for `Some` and records/events (needed anyway);
   full record/event ctor expressions are D4a (ungated — see Phase 3).
1. **MicroVersion surface-form defects** (rust-expert verified live; vagent-expert extended):
   `boolGate` (`compiler.cpp:654-658`) excludes all comparisons assuming they self-gate, but the
   `#HYPER_CMP`→`Lt`→`output` path (`compiler.cpp:3263-3273`) produces a `Bool` with no fail gate —
   `if @b1 < @a1` (false) took the then-branch and `while @b1 < @a1` spun 5396 iterations. Match
   guards bypass `Binary` emit entirely and use scalar `Lt` on `"@…"` strings
   (`compiler.cpp:3541-3550`) — lexical-vs-ordinal wrong answers. Same root cause one level down
   (vagent-expert, verified): `emitPatternTest`'s `MicroVersionLiteral` arm
   (`compiler.cpp:2879-2884`) emits scalar `Eq` against the `"@…"`-sigil literal cell minted at
   `compiler.cpp:2106`, while every `#HYPER_*` op produces bare `MicroversionId::str()`
   (`vortex_stdlib.cpp:7797,8037,8362`) — checked-legal `match`/refutable-let patterns
   (`compiler.cpp:3551,3356`) silently never match (the `==` operator itself is fine — it routes
   through `#HYPER_CMP`; only pattern tests and match guards fail). Fix: canonicalize `literals_` to
   bare `str()` at mint for static versions (keep `@` as source-only sigil — pin the canonical form
   in Q8); the dynamic sentinels `@HEAD`/`@head` (`lexer.cpp:383-386`) have no static
   `MicroversionId` — `MicroversionId::parse("HEAD")` throws — so they keep their sentinel text and
   resolve via `resolveMvArg` at runtime (`vortex_stdlib.cpp:8256-8266`; dynamic-HEAD matching is
   already open owner decision U-MV). Extend `boolGate` (`compiler.cpp:654-658`) to cover MV
   comparisons in condition positions only — do **not** change MV's value-position `Bool` result (Q7
   keep-and-document) — give match guards the `#HYPER_CMP` path, and keep pattern tests on scalar
   `Eq` over canonical forms (the pinned store-less `ScalarHarness` tests lack a `#`-op handler
   entirely — `vagent_compiler_test.cpp:26-62`; `hyperCmp` itself needs `boundStore_` only for
   `HEAD` args).
1. **Emitter `Bool` divergence** (vagent-expert, self-host drift-gate violation): the emitters —
   in-language (`inlang_emitter.cpp:181-202`, pinned `vagent_emitter_test.cpp:100-105`;
   `expr_emitter.vagent:245-256`) and host-side (`materialize.cpp:215-220, 288-297`) — produce
   `Bool` for comparisons where the C++ compiler produces the right operand — fix in the emitters,
   not the checker.
1. **`let`-promotion verification** (vagent-codebase, new Q9): `compatible()` admits `T → Opt<T>`
   and the user guide documents it (`docs/vagent-user-guide.md:328-331`), but the compiler `Let` arm
   `requireSame`-refuses `Int` vs `Opt` (`compiler.cpp:1226-1231`) — a check-pass/ compile-refuse in
   the `byte_at` class. Evidence pre-answer (rust-expert): `Opt`'s runtime rep is payload-identity
   (`vortex_stdlib.cpp:3361-3381`), so `requireSame` relaxation is the likely fix — with a
   `noneCell`-collision caveat to check (a bare `T` payload vs the `none` sentinel must stay
   distinguishable). If payload-identity fails, remove the `compatible()` lift and the guide's
   claim.

Deliberate — document, don't change:

- Scalar comparisons yield the right operand's type (or `#Fail`); MicroVersion comparisons yield
  `Bool`; `&`→right, `|`→left-anchored, `++` on Str+List — spec'd goal-directed typing (§8.2, user
  guide:492-499; evidence corrected in R2 — the produced value is the operand by construction,
  `compiler.cpp:3274-3279`). Doc fix: one §8.7 line, not semantics. The adjacent MV-gating and
  emitter-Bool defects are Phase-1 items above, not type-system changes.
- `for` doesn't peel `Opt` vs `deliveryTarget` peeling all — two deliberate rules (element-type
  strictness vs recipient-shape), documented per §7.4-Q6.
- `m[k]` read `Opt<V>` / write `V` — exactly `Map.lookup`/`insert`.
- Signature invariance + value covariance — nominal-faithful (the agent-language family VAgent
  descends from, spec §8.10, and Java).
- First-element literal anchoring — improve via expected-type propagation (below), but
  `[optInt,1]`-style anchoring is not a bug per se.

Coherence fixes (the "rationalize" half of D2):

- **`lowerable()` predicate** — expose the `scalarType` subset as a queryable predicate
  (checker-side `lowerable(Type) -> Bool` single-sourced *with* `scalarType` per §7.4-Q4 — two
  hand-maintained definitions are how the drift happened); spec already has the "phantom" marking
  discipline — align them so check-but-can't-run is *marked*, not discovered at lowering. Mark/warn,
  not refuse: check-but-can't-run is legal — it is the deliberate boundary between scalar fragments
  and the spine/host-step regime. **Caveat (vagent-codebase):** `scalarType` is head-only for
  parameterized types, so `Opt<CellValue>` or `List<Agent>` report lowerable while nested arguments
  degrade at preflight — `lowerable()` predicts fragment-head lowering, not full type fidelity, and
  must say so or it lies.
- **Expected-type propagation for literals** — `[1, optInt]` should infer `List<Opt<Int>>` via
  pairwise join (julia/rust experts independently proposed); `List<<any>>` already does this for
  `[]`. Elements with no common supertype (`[1, "a"]`) join to `<any>` — the same gradual fallback
  the empty list already takes. Bounded change in `checker.cpp` list-literal inference.
- **`CellList` special case** — document `List<Cell>`→`Scalar::CellList` as the one typed-list
  lowering specialization.
- **`Code<T>` invariance comment** (`checker.cpp:776-780`) is stale — `compatible()` recurses
  covariantly; fix comment.
- **Type-as-data encoding** — for Stage 6 of the metacircular-compiler roadmap (the
  checker-in-language work, `design/vagent-metacircular-compiler-implementation.md`), encode `Type`
  trees as cells. **Ruled in §7.4-Q5: canonical cell schema** (a `name` atom plus ordered argument
  children on the R1 `+d.name`/`+d.grab`/`+d.step` conventions) — `typeName()` strings round-tripped
  through `parseTypeString` (`r1_ast.cpp:24-57`) lose exactly what an in-language checker needs:
  `<…>` sentinels misparsing (`"<any>"` → `Type{"",{any}}`) and `<unknown>`/`<bottom>` unspellable
  while inference mints them pervasively. (`(T1,T2)` source spelling is also unparseable, but
  harmless while producers emit `typeName()`'s `Tuple<…>` rendering — `ast.hpp:21-34` — and blocking
  only if raw source spellings ever ride the channel.) Strings remain acceptable only as an interim
  debug encoding. The self-host drift gate applies: every type-surface feature must be mirrorable
  in-language.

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
- **`cast_cell<T>(c): Opt<T>`** (haskell-expert proposal, shaped by §7.4-Q2): the checked narrowing
  path — `fromDynamic` analog — gives `Cell` a typed read discipline without coercion. Deferred to
  Phase-2 design evaluation; if adopted it must return `Opt<T>` (never `#Fail` — a failed narrowing
  is ordinary data, per the `int_of`/`follow` precedent), cover only the closed `CellValue` member
  set plus `Cell` refs, and enter signatures through the single-sourced table Phase 1 creates.
- **Spellable `Any`?** — ruled in §7.4-Q1: keep `<any>` internal and unspellable. `<any>` is a
  bidirectional gradual wildcard, not a proper top type; spelling it would reintroduce the
  sentinels-banished discipline as a first-class escape hatch, and no consumer exists
  (`value_of(Cell)→<any>` and `run`'s arg list already cover the sanctioned uses).

### Phase 3 — D4-lite, gated per option

The strongest argument (rust/haskell experts): VAgent **destructures sums it cannot construct** —
`Some(?v)`/`Pt(?a,?b)` patterns work, `Some(3)`/`Pt(1,2)` expressions don't; spec promises
`Ok`/`Err` that don't exist. Two scoped options (R2 refined the gating):

- **D4a — constructor expressions only**: `Some(v)`, record/event ctor expressions `Point{x:1,y:2}`
  — closes the construct/destructure asymmetry without new type machinery. **Ungated**
  (haskell/rust): it fixes an existing inconsistency, not a new feature — schedule with Phase 1's
  constructor-expression item.
- **D4b — non-parametric closed enums** (rust-lite): `enum` decl kind, cell-graph-lowered,
  `match`-exhaustive, payloads-or-constants decided at design time (the exact axis SARL harmony —
  faithfulness to the agent-language family's nominal model — turns on), no `?`-unwrap sugar (that
  stays `Opt`-only→`#Fail`). Only if a real consumer emerges — P26/P27's `Result`-returning
  `std:io`/`std:zigzag` verbs are the named candidates. Parametric ADTs (D5) remain rejected —
  unanimous.

### 7.3 Invariants (all reviewers concur)

- No implicit coercion into `Cell`; `Cell` stays checker-opaque.
- Goal-directed `#Fail`/`ContractViolation` unwrap semantics unchanged; `?` stays `Opt`-only.
- Metamodel decls (`agent`/`capacity`/`skill`/etc.) never become types.
- Signature invariance stays; value-position covariance stays as-is.
- Every type-surface addition must be mirrorable by the self-hosted pipeline (the self-host drift
  gate: no surface feature the in-language compiler cannot implement).
- Phantom/deferred discipline (the spec §1 status table) stays the marking mechanism for
  check-but-unimplemented.
- Spool-Mesh isolation: cell refs never cross arenas; `Cell` values are session-local.

### 7.4 Round-2 rulings (all nine questions decided; dispositions in `r2-disposition.md`)

1. **Spellable `Any` — keep `<any>` internal and unspellable.** It is a bidirectional gradual
   wildcard, not a proper top type; spelling it reintroduces the sentinels-banished discipline as a
   first-class escape hatch, and no consumer exists. Both spellings are already unspellable in
   source; Phase-1 unifies the internal spelling first. Revisit only if D4-lite or the type-as-data
   encoding creates a consumer.
1. **`cast_cell<T>` — defer to Phase-2 design evaluation.** If adopted: `cast_cell<T>(c): Opt<T>`,
   Cell→typed direction only, closed codomain of the four `CellValue` scalars plus `Cell`
   passthrough (not real parametricity), `Opt` never `#Fail`, signatures through the single-sourced
   table.
1. **`Result` — spellable but producerless; host-internal signature use until P26/P27.** With Q8's
   `Opt` promote it has zero producers; it stays spellable as a type name per spec §10.4 —
   `validateType` keeps admitting it (`checker.cpp:884-885`; builtins bypass `validateType` via
   `builtin()`, `checker.cpp:1105`, so "host-internal signature use" means builtin tables only, not
   a literal gate that would make `Result` de-facto unspellable) — and `ZigzagError` likewise (its
   only signature reference, `promote`, moves to `Opt<MicroVersion>`) but admits no constructors,
   patterns, or new user signature uses until then. `Ok`/`Err` ctor-patterns return only when a real
   `Result` producer lands — patterns for an unproducible type recreate the construct/destructure
   asymmetry. Full sum promotion is D4b, gated.
1. **`lowerable()` — checker-side predicate single-sourced WITH `scalarType`.** Mark/warn, not
   refuse. Caveat recorded: it predicts fragment-head lowering, not full type fidelity
   (`Opt<CellValue>` reports lowerable while arguments degrade at preflight).
1. **Type-as-data — canonical cell schema** (name atom + ordered argument children on R1
   conventions). `typeName()` strings lose `<…>` sentinels (`"<any>"` → `Type{"",{any}}`) —
   disqualifying on their own; `(T1,T2)` source spelling is unparseable too but only bites if raw
   source text rides the channel (producers emit `typeName()`'s `Tuple<…>` form).
1. **`Opt`-peeling — two deliberate rules, documented.** `for` refuses `Opt` iterables (no
   none-semantics for iteration); `deliveryTarget` peels all `Opt` layers (absent recipient =
   deliver nowhere). One rule cannot state both without inventing semantics.
1. **Comparison operand typing — keep-and-document.** R2 corrected the evidence: scalar comparisons
   produce the right operand by construction (`compiler.cpp:3274-3279`), MicroVersion comparisons
   produce `Bool` — both spec'd. "Infer `Bool`" mistypes the produced value; "refuse in value
   position" breaks goal-directed `if`/`while`/`&`/`|` and the `condition()` Bool-gate idiom
   (`checker.cpp:1899-1904`). The real defects (MV-comparison gating, emitter `Bool` divergence,
   match-guard path) are Phase-1 items.
1. **`promote` signature — `(Cell, Opt<Int>) → Opt<MicroVersion>`.** The host returns
   version-string-or-none and a MicroVersion's runtime representation IS that string — payload-
   exact, keeps `std:hypertime` verbs applicable, and `Opt` provides both failure disciplines
   (`?`→`#Fail`, `??`/`!= none`→value). Canonical form pinned: bare `MicroversionId::str()` for
   static versions — the `"@…"` sigil is source syntax only; dynamic sentinels (`@HEAD`/`@head`)
   keep their sentinel text and resolve via `resolveMvArg` (this is also the Phase-1 pattern-test
   fix's other half). Refused: spec's `Result` (promote failure is value-or-none — `zigzag::promote`
   returns `optional<Promoted>` with no error value, so no `ZigzagError` can be produced — and
   `Result` has no consumption syntax); vortex's `Opt<Str>` (loses MicroVersion typing for zero
   gain); vagent-codebase's R1 `(Cell,Int)`+`#Fail` (converts routine absence into goal
   backtracking); the missing-features doc's `Result<Str,ZigzagError>` variant. Budget stays
   `Opt<Int>` per spec §10.4 with explicit none→unbounded marshal at the boundary; vagent-codebase's
   `(Cell,Int)` alternative (≤0 = unbounded, matching `toInt64(args[1])>0`) is recorded if spec
   churn is preferred. Spec §10.4, user guide (incl. the stale four-arg form), and the `Ok(?ver)`
   examples amend in the same change.
1. **`let`-promotion — verify before assuming.** `compatible()` admits `T → Opt<T>` and the guide
   documents it, but the compiler `Let` arm `requireSame`-refuses (`compiler.cpp:1226-1231`).
   Phase-1 item: verify `Opt<T>`'s runtime representation admits bare-`T` promotion; relax
   `requireSame` or remove the lift and the guide claim.

### 7.5 Post-convergence amendment — structured wire values (bencode)

Recorded after the review gate closed, by owner direction; it interacts with §7.4-Q5 (canonical cell
schema) and Phase 2's one-schema-per-product-kind rule closely enough to live here.

**Decision.** `ActorMessage.value` carries a **bencode-encoded payload** — `libtorrent::entry`, the
same format `actor_wire.cpp` already uses for the envelope itself — in place of the `Name{f: v}`
text codec in `percept_codec.hpp`. No legacy compatibility is required (pre-production); the text
codec and its parser are replaced outright.

**Why bencode.** The wire envelope is already a bencode dictionary; `value` is an opaque byte string
bounded only by size (32 KiB — `boundedText` does not apply to it), so a bencode payload needs no
changes to `actor_wire`, `isValid`, `mesh_actor`, or the identity layer. String parsing is
antithetical to Xanadu; JSON was rejected on the same grounds. Ad-hoc serde libraries were also
rejected: they would create a second type universe parallel to cells and still could not carry cell
topology.

**Wire data algebra.** Native bencode gives `{bytes, int, list, dict}`. The two leaves bencode lacks
— `Float` and `Bool` — ride as minimal tag conventions (single-key dicts such as `{"~f64": "…"}` /
`{"~bool": "…"}`), the only schema the format needs. Everything else is structural: nested lists,
maps, tuples, and record-shaped dicts all cross natively, ending the current codec's scalar-only
limit and its `unmarshalable` refusal of `+d.marshal`-marked compound children
(`adapter.cpp:649-672`). Unnamed/positional term args can ride as lists.

**Decode discipline — the "no cells over the wire" rule holds.** The payload is *data*, not
topology. The receiver decodes into fresh cells in its own arena — the same thing `injectPercept`
does today (`executor.cpp:4236-4280`), with a deeper algebra. No dimension translation, no manifold
serialization, no return to a pre-OSMIC slice representation. Cell-graph payloads — real marks,
relocation markers, arena topology — still refuse on send; `publishValue`/`infoHash` remains their
channel, and the 32 KiB cap keeps `infoHash` the overflow for anything larger.

**Decode target.** The bencode→cell decode mints the same cell shapes the language's own
`List`/`Map`/`Tuple`/record literals produce: dict → named-field record/term shape, list →
step-chain shape, scalars → dual-channel literal cells (typed bits + text, per `marshalTermExpr`'s
convention). This applies §7.4-Q5's canonical cell schema at the wire boundary and is the first
concrete consumer of Phase 2's specified-schema rule — `r.field`, `#FIND`, and sequence reads then
work uniformly whether data arrived as a literal or off the wire.

**Implementation surface.** `percept_codec.hpp` becomes a bencode codec; `PerceptSpec` and
`injectPercept`'s `CellValue` field model become a recursive wire value; the adapter's send-side
child walk admits nested *data* terms while still refusing true topology; `Delivery.payloadCell` on
receive is built by the decoder rather than the flat `perceptField` loop. The metacircular
compiler's agent *messages* (job requests, status percepts) benefit immediately; its AST *products*
remain cell graphs and stay on the `infoHash`/`publishValue` channel.

______________________________________________________________________

## Appendix: Versioning and Change History

**1.0 — Initial draft; five-round review converged.** Initial draft from the verified investigation
in `design/projects/vagent-type-system-review/` (`brief-common.md`, `findings.md`): the §2 code
inventory, the §2.4 carve-out catalog, the §3 design tensions, the D1–D5 rationalization directions
(§4), and the expert-review questions (§5). Revised through five rounds of multi-expert review —
eight critics (`vagent-codebase`, `vortex-codebase`, `vagent-expert`, `technical-writer`,
`julia-expert`, `haskell-expert`, `rust-expert`, `sarl-expert`), tapering to the non-converged
critics in rounds 4–5 — ending CONVERGED with zero BLOCKING and zero MAJOR findings in every
critic's final verdict (`design/projects/vagent-type-system-review/README.md`, `r5-disposition.md`).
The review adopted D2 minimal coherence now → D3 Cell-formalized end-state → D4-lite only if earned,
rejected D5, and produced the 16-item Phase-1 bug list, the Phase-2 plan, and the gated Phase-3
options recorded in §7.

**1.1 — Post-convergence amendment: structured wire values.** Added §7.5 recording the
owner-directed decision to replace the `Name{f: v}` percept text codec with a bencode payload in
`ActorMessage.value` — native `{bytes,int,list,dict}` plus leaf tags for `Float`/`Bool`, decoded
into fresh local cells matching the canonical literal shapes, with cell topology still excluded from
the wire (`publishValue`/`infoHash` remains the channel for cell graphs and bulk data). Metadata
version/status/scope updated to match.

[toc-01]: #4-rationalization-directions-for-expert-review
