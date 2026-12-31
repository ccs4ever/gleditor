# R1 review — Haskell type-system lens

Reviewer lens: Haskell's type system as the reference for principled ADTs —
`data Maybe a = Nothing | Just a`, `data Either e a`, GADTs, typeclasses as the only ad-hoc
polymorphism, `Void`/`()` for emptiness, no subtyping, exhaustiveness checking, and
`Data.Dynamic`/`Any` as the acknowledged unsafe escape. Code citations are to the worktree; doc
claims cite the spec/user-guide; my inferences are marked as such.

## Verdict

**D2 now, D3 as the architectural end-state, a *scoped* D4 as optional follow-on, D5 rejected.**
Haskell's evidence says VAgent already has the two cleanly-separated axes a typed language needs:
total algebraic pattern matching (`match`, deterministic, E310-exhaustive — user guide §"Algebraic
pattern matching", `checker.cpp:2833-2877`) and goal-directed failure (`?`/`!`/`|`/`&`, which
Haskell lacks entirely). General ADTs would strengthen the first axis but do nothing for the second
— and VAgent's motivating problems (exprparse trees, type-syntax-as-data, stage products) are
*open-graph* problems that only the `Cell` boundary solves, not closed-sum problems. The coherent
end-state is the Haskell shape: nominal types + parametric generics + exactly one blessed dynamic
escape (`Cell`, formalized per D3) + closed enums for typed sums (scoped D4, later) — with D2's
coherence fixes as the prerequisite. D5 asks for Haskell's most expensive 90% (typeclasses, full
variance) with no demonstrated need.

## The Haskell mapping (what each construct actually is)

| VAgent                                                               | Haskell analog                                               | Assessment                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                |
| -------------------------------------------------------------------- | ------------------------------------------------------------ | --------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `Opt<T>`/`Some`/`none`, `?`/`!`/`??`/`?.`                            | `Maybe a`/`Just`/`Nothing` + `maybe`/`fromMaybe`             | `?` is *not* `fromJust` — `fromJust` crashes; `opt?` emits `#Fail` and backtracks (`checker.cpp:2427-2437`, compiler lowering confirmed). Closest Haskell analog is `MaybeT`/`LogicT` in a backtracking monad, or Prolog's unification. `Opt` is the one type that legitimately has *both* a total matcher (`match`) and a goal-directed unwrap (`?`) — that duality is why it's special.                                                                                                                                                                 |
| `Result<T,E>`                                                        | `Either e a`                                                 | Haskell's `Either` is a first-class type usable in any position. VAgent's is signature-return-only (`checker.cpp:884-885`, `signatureResult` at `3474-3477`) and never lowers — a host-call convention, not a value type. Half an ADT.                                                                                                                                                                                                                                                                                                                    |
| `(T1,…,)` tuples, `[T]` lists, `Map<K,V>`                            | `(a,b,…)`, `[a]`, `Data.Map k v`                             | Faithful. Map's closed key domain (\`Str                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                  |
| `Cell`                                                               | `IORef Dynamic` / `StablePtr` + the heap                     | The acknowledged escape — but *untyped*, closer to `IORef Dynamic` than `IORef a`. VAgent's discipline is *stricter* than typical `Dynamic` use: no implicit coercion (`expected Cell, got [Str]` via `expectType`, `checker.cpp:789`), smart constructors only (`make_cell`, `cells"…"`, record/term literals), `==` is identity (`ast.hpp`-level `Cell` semantics, spec §8.7). This is the `Data.Dynamic` quarantine done deliberately.                                                                                                                 |
| `<any>`/`any`                                                        | `Data.Dynamic` / `GHC.Any`                                   | Unchecked wildcard — `compatible()` admits it *both directions* (`checker.cpp:757-759`), i.e. `unsafeCoerce`-level, not `fromDynamic`'s checked `Maybe`. But its use is quarantined: `run`'s heterogeneous arg list is "legal here and only here" (`vagent-metaprogramming.md:250,893-894`), and `metaRun` re-checks statically-known fragments element-wise (`checker.cpp:1545-1560`) — that *is* the `fromDynamic :: Dynamic -> Maybe a` pattern. `value_of(Cell) → <any>` (`prelude/meta.vagent:13-16`) is the unsafe direction, correctly unwritable. |
| `<bottom>`/`<unknown>`/`<none>`/`<range>`                            | `Void` / inference variable / `Nothing`-pre-wrap / dead code | Conflated but mostly internal. `<bottom>` ≈ diverged/empty; `<unknown>` is an *inference artifact* (GHC's unification variable) leaking into the type representation; `<none>` is `none`'s pre-`Opt` type — the same trick as `Nothing :: Maybe a` being polymorphic; `<range>` is dead.                                                                                                                                                                                                                                                                  |
| `CellValue`                                                          | `data CellValue = CVStr Str \| CVInt Int \| …`               | **Already a closed ADT** — `{Str,Int,Float,Bool}` with "members fit the union slot, union never fits members" (`checker.cpp:769-774`), i.e. implicit `from` without `un`. Missing only constructors/patterns.                                                                                                                                                                                                                                                                                                                                             |
| `Event` supertype                                                    | `SomeException` / existential + `cast`, or `class Event`     | The *only* nominal subtyping (`checker.cpp:729-734`). Haskell has no subtyping; its answer to open sets is existentials/typeclasses. `Event` is defensible as VAgent's one open sum.                                                                                                                                                                                                                                                                                                                                                                      |
| comparisons yield right operand's type                               | **Not** `Eq.==` — Prolog `=`/compare-as-goal                 | Spec'd (§8.2: "`a < b` produces `b` or fails"); the compiler literally emits `gate(matches, copy(output, rightValue,…), fail)` (`compiler.cpp:3268-3275`). The checker typing it as RHS type is *honest*, not a leak — see adjudication.                                                                                                                                                                                                                                                                                                                  |
| signature invariance (`signaturesEquivalent`, `checker.cpp:144-153`) | Haskell nominal type equality                                | **Correct.** Haskell has no subtyping; `data` type equality is nominal + parametric. `Type::operator==` (`ast.hpp:19`) for declaration identity is exactly right.                                                                                                                                                                                                                                                                                                                                                                                         |
| value-position covariance via `compatible()`                         | implicit `pure`/`fmap pure`                                  | The Opt-lift (`T → Opt<T>`, incl. multi-level `Int → Opt<Opt<Int>>`) is `pure`-lifting, *not* subtyping — it's one-directional and composes like `Applicative`. The pairwise argument recursion (`checker.cpp:783-787`) makes `List<Int>` fit `List<Opt<Int>>` = `fmap pure`. Haskell would want this *explicit* (`fmap Just`); VAgent makes it implicit — pragmatic, but it should be documented as "promotion" not "subtype" (user guide:328 already says "Subtype promotion" — wrong word; it's `pure`-lifting).                                       |
| `match` exhaustiveness (E310)                                        | GHC `-Wincomplete-patterns` / `case`                         | Already Haskell-grade: `coveredConstructors` tracked per arm (`checker.cpp:2162-2316`), Bool needs `true`+`false`, Opt needs `Some`+`none`, else unguarded wildcard (`2833-2877`); compiles to deterministic decision trees, **zero choice points** (user guide:591-598).                                                                                                                                                                                                                                                                                 |
| `for` vs `deliveryTarget` Opt-peeling                                | `forM_` needs `Traversable`                                  | `for` correctly does *not* peel (`checker.cpp:2986-3000`) — `Maybe [a]` isn't a list in Haskell either; you unwrap first. `deliveryTarget` peeling all Opts (`checker.cpp:796-813`) is delivery sugar. Different boundaries, different rules — needs a *documented policy*, not unification.                                                                                                                                                                                                                                                              |
| `m[k]` read `Opt<V>` / write `V`                                     | `Map.lookup :: k → Maybe v` / `insert :: k → v → Map`        | **Exact analog — correct.** Reads produce `Maybe` (absence is `none`, you `?` it); writes take the bare value (insert always has one). The "asymmetry" is principled.                                                                                                                                                                                                                                                                                                                                                                                     |
| `run`/`reify`/`static`/`code"…"`/`cells"…"`                          | TH `Q`/`TExp`, `lift`/splice, quasiquotes                    | Deliberate special forms. `Code<T>` ≈ typed hole; bare `Code` ≈ `Q Exp` untyped. `run`'s heterogeneous args are the single sanctioned `Any` — correctly quarantined.                                                                                                                                                                                                                                                                                                                                                                                      |
| phantom surfaces (`tab_end`, `bal`, `for believes`, …)               | `error "TODO"` / missing instances                           | Type-checked but un-executable — partial functions with signatures. Haskell's culture bans exactly this.                                                                                                                                                                                                                                                                                                                                                                                                                                                  |

## Would general ADTs serve VAgent? (the D4/D5 question)

**D4, scoped: yes, eventually — but it is not the fix for the stated problems.**

Haskell's evidence cuts both ways:

*For D4:* `Opt`, `Bool`, `CellValue`, `Result` are already de-facto enums; `CtorPattern` already
parses `Some(?v)`/`Ok(?v)`/`Err(?e)` and record/event positional constructors
(`checker.cpp:2238-2279`); `coveredConstructors` already tracks constructor coverage generically;
E310 exhaustiveness already exists. A user `enum E { A(T) | B }` would slot into machinery that is
~80% built. The real gap it fills: **multi-constructor sums in value position** — `Result` is
return-only and never lowers, `Opt` is binary, so today a `def parse(s): ParseResult` with three
outcomes is inexpressible. That is a genuine hole.

*Against full D4 / for D5:* the motivating cases don't need it. exprparse's tree is an *open* graph
— 91 node kinds is not an enum, it's a cell schema (findings: "no type-system change needed",
`/tmp/vagent_types_findings.md`). Type-syntax-as-data needs a `record TypeExpr {name, args}` (what
C++ `ast.hpp:16-20` already is), not ADTs. And VAgent's *primary* sum-consumption idiom is
goal-directed — `?`-unwrap #Fails, `|` alternates — whereas Haskell's ADTs assume total `case`
matching. Giving every enum a `?`-unwrap would require goal-directed pattern failure (Prolog clause
semantics), which is a *semantics* project, not a type one. Keep `?` Opt-only; enums get total
`match` only.

**D5: reject on Haskell's own evidence.** Typeclasses are how Haskell does all ad-hoc polymorphism
(`Eq`, `Show`, `Functor`) — and they are the reason Haskell took decades and a research community.
VAgent shows no `Eq`/`Show`/`Functor` pressure; its polymorphism is parametric generics plus one
Opt-lift. There is nothing for a typeclass to abstract.

**The heterogeneity question (T1) resolves cleanly in Haskell's terms:** Haskell's answer to
"self-modifying/open structure" is *not* ADTs — it's `Data.Dynamic`, existentials, and
finally-tagged/`syb`-style generics, all of which are quarantined escapes. VAgent's `Cell` is
exactly that escape, already stricter than typical `Dynamic` discipline (no implicit coercion, smart
constructors, identity `==`). "Cells are untyped graphs" and "types are static summaries of cell
structures" (SKILL.md) is coherent *once you stop calling it a leak* — which is what D3 formalizes.
Trying to eliminate `Cell` with ADTs would be Haskell trying to delete `Dynamic`: you can't, and you
shouldn't.

## Carve-out adjudication (bug vs deliberate)

**Bugs:**

1. **`Option<T>` alias** (`checker.cpp:26-28` `isOptType`; `scalarType` `compiler.cpp:64-66` matches
   only `"Opt"`) — BUG. Haskell `type Option a = Maybe a` is a *transparent* synonym erased before
   compilation; an alias that survives into lowering is an implementation leak. Fix: canonicalize
   `Option`→`Opt` inside `validateType` (or delete the alias arm) so exactly one name exists
   post-check.
1. **`any` vs `<any>` duality** (`checker.cpp:75` mints `Type{"<any>"}`; `compiler.cpp`
   `resultType`/`scalarType:78` uses `Type{"any"}`) — BUG, and worse than cosmetic:
   `Type::operator==` is defaulted on the name string (`ast.hpp:16-19`), so
   `Type{"any"} != Type{"<any>"}` — two *nominally distinct* types that `compatible()` treats as one
   wildcard only when the checker-side `<any>` is involved. Any future cross-stage comparison
   (`signaturesEquivalent`, staged-driver type checks) silently disagrees. Fix: one canonical
   internal name.
1. **`promote` signature mismatch** — BUG. Checker:
   `(Cell, Opt<Int>) → Result<MicroVersion, ZigzagError>` (`checker.cpp:1242-1245`); compiler:
   `#ZZ_PROMOTE → Cell`, arity 1 (`compiler.cpp:359`). In Haskell terms the declared type and the
   implementation's type disagree — like `f :: A -> B -> Either E C` defined as `f = g` where
   `g :: A -> C`. One is phantom; the checker's `Result` return is the informative one (names the
   error channel), so suspect the compiler table is stale — but verify against `#ZZ_PROMOTE`'s
   actual op semantics before choosing.
1. **First-element inference anchoring** (`checker.cpp:2881-2892`: `element` set from first child,
   `expectType` on the rest) — DELIBERATE mechanism, WRONG default. Haskell's list literals are
   homogeneous and GHC propagates the expected type in bidirectionally; `let x = []` is *ambiguous*
   in Haskell too (VAgent's "bare `[]`/`none` need annotation" is the same discipline — good). The
   fix is D2's: thread `context.result`/expected element type into `ExprKind::List` inference so
   `[1, optInt]` checks against `List<Opt<Int>>` when expected — exactly what already works for
   `return []` and `f([])`.
1. **Phantom surfaces** — BUG-class. Checked-but-refused is `undefined` with a type signature;
   Haskell's partial-function culture says implement or remove. D2's `lowerable` predicate (expose
   `scalarType`'s accepted set to the checker) is the right shape — the type system should know the
   executable subset, or mark phantoms behind an explicit flag.
1. **`checker.vagent` drift** — BUG. `is_subtype` treating `expected=="Cell"` as admit-anything is
   the *opposite* of C++ (`checker.cpp:754-797`); 24 vs 29 reserved names (`checker.cpp:158-170`)
   means the staged checker accepts programs the canonical one rejects — a fidelity hole in the
   self-hosting oracle. Its `is_subtype`/`infer_*` are dead code over bare strings; either delete
   them or label the file honestly (it is a *structural* checker, not a typechecker).
1. **`record Cell`/`record Tuple` declarable** (`builtinTypes` guards only 15 names,
   `checker.cpp:3793-3799`) — minor BUG. The scalar `Cell` wins in `validateType`
   (`scalars.contains` short-circuits), so the record is a dead decl. Haskell *does* allow
   `data Int = …` shadowing, but there the shadow actually takes effect; here it silently doesn't.
   Reject the decl or resolve consistently.
1. **`Ok`/`Err` ctor patterns advertised but unbacked** (user guide:589; `checkPattern`
   `checker.cpp:2279-2280` pushes *any* unknown ctor name into `coveredConstructors` without
   checking the scrutinee type) — BUG/doc-gap. The pattern vocabulary anticipates ADTs that don't
   exist; either scoped-D4 lands or the docs walk it back.
1. **`spawn`/`adopt` stale Opt comment** (`checker.cpp:303-307`) — doc bug.
1. **`<range>` sentinel** — dead code; `scalarType` still maps it (`compiler.cpp:77`). Delete.

**Deliberate (ratify, document better):**

- **Comparisons yield right operand's type** (`checker.cpp:2497-2512`) — spec'd goal semantics (§8.2
  "produces `b` or fails"), lowering-confirmed. The type is *honest*; the only wart is the
  MicroVersion→`Bool` exception (`checker.cpp:2499-2503`), a lowering artifact (`#HYPER_CMP` yields
  an Int sign, `compiler.cpp:3262-3267`). Keep; document that `==`/`<` are goal-producers, not
  `Bool` functions — Haskell would rename them, but the semantics rule.
- **`&`→right / `|`→left-anchored** (`checker.cpp:2484-2491`) — same goal-directed truth;
  consistent.
- **`m[k]` read/write asymmetry** — `Map.lookup`/`insert` analog; correct.
- **`for` not peeling Opt** — `forM_`-correct; the inconsistency with `deliveryTarget` is a *policy*
  question: document "Opt peels at consumption boundaries that are opt-aware (delivery targets,
  `?.`/`??`, expected-type positions via the lift); it does not peel at iteration or indexing."
- **Signature invariance vs value covariance** — Haskell-consistent (no subtyping; nominal equality
  \+ parametric polymorphism + the `pure`-lift). The value-position rule is "compatible modulo
  Opt-lifting and sentinels" — rename the doc's "subtype promotion" to promotion/`pure`-lifting; it
  is *not* a subtyping relation (one-directional, composes like `Applicative`).
- **`Result` return-only** — deliberate host-call convention, but see objection: as-is it's a
  signature that user code can declare yet never produce. Restrict to builtin signatures or let
  scoped-D4 make it real.
- **`CellValue` member-fits-union** — an ADT's `from`-without-`un`; deliberate as the zigzag payload
  union. Scoped-D4 could give it real constructors.
- **`run`/`reify`/`static`/`code"…"`/`cells"…"`/tuple-let** — all deliberate; `run`'s arg list is
  the correctly-quarantined single `Any`.
- **`marshalTermExpr` whitelist / ground-term literals** — marshaling-safety gate; implementation
  restriction, acceptable if documented.

## Proposal (concrete end-state)

1. **Now — D2 coherence pass:** canonicalize `any`/`<any>` to one internal name (fixes the
   `operator==` divergence); erase `Option`→`Opt` at `validateType`; resolve `promote` (align
   `compiler.cpp:359` with `checker.cpp:1242-1245` after checking `#ZZ_PROMOTE`'s real signature);
   thread expected element type into `ExprKind::List` inference (`checker.cpp:2881-2892`) so
   `[1, optInt]` works under `List<Opt<Int>>` expectation; add a checker-visible `lowerable`
   predicate (or check-time diagnostic) for the `scalarType` subset; document the Opt-peel policy
   and the comparison-yields-RHS typing; delete `<range>` and stale comments; fix the
   `checker.vagent` reserved-name drift and either delete or quarantine its inverted `is_subtype`.
1. **End-state architecture — D3 Cell-formalized:** ratify "types are static summaries of cell
   structures; `Cell` is the heterogeneity boundary" as the design statement. Specify the R1 cell
   schema as the canonical tree encoding; document the discipline as Haskell documents `Dynamic`:
   smart constructors (`make_cell`, `zz.*`, `cells"…"`, record/term literals) in, checked
   eliminators out (`text_of`, `int_of`/`follow`→`Opt`, and `value_of`→`<any>` explicitly marked the
   unsafe direction). **Concrete addition:** a checked cast `cast_cell<T>(c: Cell): Opt<T>` — the
   `fromDynamic :: Dynamic -> Maybe a` analog — as the principled narrowing path, future work
   alongside the existing `run_checked` idea (findings D7).
1. **Later, optional — scoped D4:** `enum Name { Ctor(T,…) | … }` over *existing* scalar/record/Cell
   types only. Reuse `CtorPattern` + `coveredConstructors` + E310 (add an enum-constructor
   exhaustiveness arm at `checker.cpp:2833-2877`); runtime repr via the record-cell marshaling path
   plus a ctor tag; **no `?`-unwrap sugar** — goal-directed pattern failure is a separate semantics
   project. `Result` either becomes a builtin enum or stays host-signature-only (reserve the name
   against `record Result` shadowing, `checker.cpp:870-873`). `CellValue` may migrate to enum later.
1. **Reject D5** — no typeclasses, no full parametric-ADT variance machinery.

## Invariants (must not change)

- **Goal-directed truth:** `?`→`#Fail`, `opt!`→`ContractViolation`, comparisons produce RHS-or-fail,
  `&`/`|`/`not`/`??`/`?.` semantics, the four-tier evaluation hierarchy (§8.2). The type system must
  keep *describing* these honestly — "fixing" comparison typing to `Bool` would be a lie about the
  machine.
- **`match` stays deterministic and total** — zero choice points, E310 exhaustiveness (user
  guide:591-598). Do not make patterns goal-directed.
- **`Cell` identity semantics** — `==`/`!=` compare identity; ordered comparison is a type error;
  session-local handle (spec §8.7).
- **The `run` heterogeneous-args quarantine** — the single sanctioned `Any`, special-form only,
  re-checked when the fragment is statically known.
- **Sentinels banished** — `Opt<T>`/`none`, never `""`/`-1`/`0` for absence.
- **No subtyping beyond `Event` inheritance** — and the Opt-lift stays a *promotion* (`pure`), not a
  subtype relation. Do not let `compatible()` grow a real subtyping lattice; Haskell's evidence is
  that implicit conversions are the complexity sink.
- **Nominal records/events; 1-based indexing; `()` unit; turn boundaries, Spool-Mesh isolation, the
  `StagedDriver` migration seam** — untouched.
- **`Opt`/`Some`/`none` + `?`/`!`/`??`/`?.` stay canonical surface syntax** — the Rust
  `Option`/`Result` precedent the draft cites is apt: even Rust keeps them special. An `enum` must
  not demote them to sugar that loses `?`.

## Objections

- **To D1:** "status quo + docs" leaves a real soundness hole — the checker admits a strictly larger
  set than the compiler executes, and the `Option`/ `promote`/`any` bugs show the gap already bites.
  Documentation cannot fix a checked-vs-lowerable divergence.
- **To D4-as-drafted:** it overclaims — "subsumes `Opt`/`Result` over time" is fine, but D4 does not
  solve §1's motivating problems (those are open-graph/Cell problems), and unscoped it invites
  goal-directed unwrap pressure the semantics isn't ready for. Scope it as proposed or defer it.
- **To the draft's T1 framing:** "is `Cell` the blessed boundary or a leak to close?" is a false
  dichotomy — in Haskell's terms `Cell` *is* the `Dynamic`, and `Dynamic` is not a leak, it's the
  acknowledged escape you formalize and quarantine. D3 is the answer; "close it" was never
  available.
- **To treating `Result` as just another pseudo-type:** it's worse — a user-declarable signature
  (`record Result` may shadow, `checker.cpp:870-873`) that no value position can produce is a trap,
  not a convention. Restrict it to builtin signatures now; let scoped-D4 decide its fate.
- **Anticipated disagreement (compiler/PL lens):** they may argue the checked⊋lowerable gap is
  "types are descriptions, lowering is separate" — but Haskell's lesson is that a type system which
  admits what the machine cannot run is *unsound at the boundary*, and the `lowerable` predicate is
  cheap insurance. Also expect pushback on my "comparisons are honest" ruling: the counter is that
  `let b := x == y` binding `b` to `y`'s type is bizarre — my reply is that it's spec'd (§8.2) and
  tier-dependent; if anything the fix is contextual typing (Bool in Tier-1 value positions), which
  is a D2-class refinement, not a reversal.
