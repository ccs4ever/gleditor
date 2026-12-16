# R1 review — Rust type-system expert

Lens: Rust as the discipline benchmark — `enum` payloads as the only heterogeneity,
`Option`/`Result` as coherent carve-outs (they *are* enums), zero implicit conversions,
`!`/`?`/`dyn`/`Any` as named narrow escapes, inference that refuses ambiguity, one type IR consumed
by checker and codegen alike.

All code claims verified against the worktree; two were reproduced live with
`build/vagent check|run` (marked **[verified-live]**).

## Verdict

Endorse **D2 + D3 now, and D4 in a scoped form** — reject D1 and D5. Rust's evidence is that sum
types and discipline coexist cheaply *when there is one type representation*: VAgent's carve-outs
are almost all instances of "two partial oracles disagree about one `Type`" (`isOptType` vs
`scalarType`, checker signature table vs `moduleCall` table, `compatible()` vs `scalarType()`),
which is precisely the bug class Rust's single-IR design makes unrepresentable. `Cell` is the right
*runtime* heterogeneity boundary — the arena graph is inherently untyped and Rust's own `Any` is
deliberately narrow — but it cannot be the only *static* answer, because the self-hosted compiler is
already re-implementing an ADT as kind-tag strings with no exhaustiveness. A restricted `enum`
(non-parametric payloads, cell-graph lowering, `?` stays `Opt`-only) is affordable because the
pattern half already exists; full D5 is not, because VAgent has no traits for it to dispatch over.

## Carve-out adjudication

### Bugs

1. **`Option<T>` alias trap (A1) — BUG, demonstrated end-to-end.** `isOptType` accepts `"Option"`
   (`checker.cpp:26-28`) and `validateType` gives it arity 1 (`checker.cpp:864`), `compatible()`
   treats it as `Opt` (`checker.cpp:758-762`), but `scalarType` matches only `"Opt"`
   (`compiler.cpp:64`) → `nullopt`. **[verified-live]**: `def f(x: Option<Int>): Int { x? }` passes
   `vagent check` and fails `vagent run` with
   `fragment parameter type is outside the scalar lowering subset: Option<Int>`. Rust analogue: a
   `type` alias that changes semantics in one pass but not another — unthinkable, because aliases
   are substituted before any consumer sees them. Fix: delete the `"Option"` arm (zero users in
   tree) or normalize `Option`→`Opt` in `Parser::type()` (`parser.cpp:461-519`) so downstream never
   sees the alias.

1. **`any`/`<any>` spelling duality (A2) — BUG.** One sentinel, two spellings: checker mints
   `Type{"<any>"}` (`checker.cpp:75`), compiler `resultType` produces `Type{"any"}`
   (`compiler.cpp:99,101,105,111`), and `scalarType` accepts both (`compiler.cpp:78`) — the dual
   acceptance is the tell that the boundary is leaky. `any` is also a real builtin name
   (`std:goal any`, `checker.cpp:1157`), which is presumably why the checker spelling is bracketed.
   Fix: `resultType` mints `"<any>"`; audit then drop the bare-`any` arm.

1. **`promote` signature mismatch (D9) — BUG.** Checker:
   `(Cell, Opt<Int>) → Result<MicroVersion, ZigzagError>` (`checker.cpp:1243-1246`); compiler:
   `#ZZ_PROMOTE`, arity 1, result `Cell` (`compiler.cpp:359`). Rust analogue: "the impl doesn't
   match the trait" — except here *both* sides compile because they are two hand-maintained tables
   consulted at different phases, and the checked⊋lowerable gap lets the disagreement ship. Fix: one
   signature source — either generate both tables from one declaration, or add a parity test
   asserting every `std:*` row in `function()`'s qualifier tables has a matching `moduleCall`/
   `bareStdlibCall` entry with equal arity and result-scalar.

1. **First-element anchoring (E/T4) — BUG-adjacent; fix toward Rust's expected-type-then-unify
   rule.** `ExprKind::List` inference anchors on `children[0]` (`checker.cpp:2882-2891`):
   `[optInt, 1]` → `List<Opt<Int>>` passes (Int promotes into `Opt<Int>` via `compatible()`'s
   lifting arm), `[1, optInt]` fails `expected Int, got Opt<Int>`. Same multiset, different answer
   by position — order-sensitivity Rust's constraint unification never produces. Rust's actual rule:
   propagate the expected type into the literal; unify element types; if ambiguous, *refuse with
   "type annotations needed"* — never guess from position 0. Concrete fix below.

1. **`builtinTypes` shadow list (G22) — BUG, and a soundness hole, not just hygiene.** Only 15 names
   guarded (`checker.cpp:3793-3799`); **[verified-live]** `record Cell { x: Int }` passes `check`.
   Worse: `Type` equality and `compatible()` compare by *name string* (`ast.hpp:20` `operator==`
   defaulted; `checker.cpp:781` name check then argument recursion), so a user `record Cell` is
   type-*identical* to the builtin `Cell` scalar — `f(x: Cell)` cannot tell them apart. Rust's
   nominal types have unique identities (DefIds); a user `struct Cell` never equals
   `std::cell::Cell`. Cheap fix now: extend the guard set to every builtin scalar + parameteric name
   (`Cell`, `Tuple`, `CellValue`, `ZigzagError`, `MicroVersion`, `Result`, `Option`, `Event`-family
   already partially covered). Deeper fix: types should carry resolved decl identity, not just
   strings (see Proposal).

1. **`for` vs `deliveryTarget` `Opt`-peeling (E14-part) — BUG (inconsistent boundary rule).**
   `deliveryTarget` peels *all* `Opt` layers and accepts `T`, `[T]`, `List<Opt<T>>`
   (`checker.cpp:796-813`); `for` accepts only bare `List`/`Map`/`<range>` and does not peel
   (`checker.cpp:2986-3000`), so `for x in optList` refuses where `for x in optAgent` delivers. Two
   consumption boundaries, two answers. Pick one rule — recommend `for` adopt the peel (consistency)
   — or document the asymmetry as deliberate.

1. **`<range>` vestigial sentinel (C5-part) — BUG.** `Range` infers `List<Int>` (`checker.cpp:~2559`
   comment confirms intent) yet `scalarType` still maps `"<range>"` (`compiler.cpp:77,109`). Dead
   spelling; delete both arms.

1. **`checker.vagent` drift (G21) — BUG while it claims to check.** `is_meta_reserved` mirrors 24
   names vs C++'s 29 (`checker.vagent:34-58` vs `checker.cpp:158-170`; missing `mint_op`,
   `op_bind_in/out`, `none_cell`, `str_to_double`), and `is_subtype` treats `expected=="Cell"` as
   admit-anything (`checker.vagent:138-142`) — the *opposite* of C++ `compatible()` where `Cell`
   admits only `Cell`/ sentinels. As migration scaffolding this is tolerable only if loudly
   advisory; today it can pass what C++ rejects. Sync or mark check-only-structural in the header.

1. **`ZigzagError` doc-absence + `spawn`/`adopt` stale comment (C7, D10) — BUG (hygiene).**
   `ZigzagError` exists only inside `promote`'s `Result` (zero user-guide presence); the `Opt`
   comment at `checker.cpp:303-307` lies about `spawn`/`adopt` returning `Opt`. Fix with #3.

### Deliberate — keep, but ratify in the spec

- **`Cell` opaque at the checker (C8) — DELIBERATE, and it is the Rust-correct choice.** No literal
  coerces (`expected Cell, got [Str]` via `expectType`→`compatible`→`subtype` fail); construction is
  through named constructors (`zz.make_cell(Str)`, `cells"…"`, record literals,
  `std:meta make_cell`). This is exactly Rust's "no implicit conversions" discipline — `Cell` is the
  `Box<dyn Any>`-shaped boundary: universal at runtime, opaque statically. D3 should *formalize*
  this, not relax it.
- **`run` heterogeneous args / per-element `any` (F16) — DELIBERATE.** The one sanctioned `<any>`
  use, documented "legal here and only here" (`vagent-metaprogramming.md:248-250, 1342-1343`);
  `metaRun` (`checker.cpp:1518-1580`) bypasses list homogeneity and checks each element against
  known fragment params. Rust's `...args`/`dyn Any` analogue: keep it special-cased, keep it
  documented.
- **`value_of(Cell) → <any>` — DELIBERATE.** The read-back escape (`checker.cpp:~1306`); `<any>`
  stays internal and unspellable.
- **`Result<T,E>` return-only (B3) — DELIBERATE-deferred** (Track 1C item 5,
  `deferredMapValueCategory` `checker.cpp:845`), *but* the user guide already promises
  `Ok(?val)`/`Err(?err)` "tagged variants" (`user-guide:589`) that do not exist —
  **[verified-live]**: no `Ok`/`Err` ctor machinery anywhere. Either implement them under the D4
  mechanism or strike the doc claim.
- **`Code<T>` parameterized never lowers; bare `Code` wildcard (B4) — DELIBERATE** (§6.1 fragment
  identity vs value-level wildcard).
- **`CellValue` closed variant (C6) — DELIBERATE.** Admits `Str|Int|Float|Bool` members, never fits
  a scalar slot (`checker.cpp:771-775`) — a mini sum type used in exactly one position; fine, but it
  "checks but never lowers" → covered by the `lowerable` predicate below.
- **`Event` as sole supertype (`subtype`, `checker.cpp:729-734`) — DELIBERATE.** One nominal
  relation in the whole language — Rust would call it "one trait in the prelude"; acceptable.
- **Covariant value positions vs invariant signatures — DELIBERATE-ish.** `compatible()` recurses
  pairwise (`checker.cpp:781-786`) while `signaturesEquivalent` uses `Type::operator==`
  (`checker.cpp:144-153`). Rust has the same split (covariant `&T`, invariant `Cell<T>`); ratify as
  *the* variance rule in the spec.
- **Comparisons yield the right operand's type; `&`→right, `|`→left, `++`→left (E11-13) — DELIBERATE
  goal-directed semantics.** The yielded value IS the VM success value (`checker.cpp:2492-2523`);
  mirrored in `checker.vagent:144-148`. Rust's `==`→`bool` is the outlier; VAgent's is honest. Keep
  — but write the rule into spec §8.7 explicitly; today it is only implied.
- **`m[k]` read `Opt<V>` vs `m[k] := v` place `V` (E15) — DELIBERATE and Rust-shaped.** Read can
  miss → `Opt`; write upserts → `V`. Identical to Rust's `map.get→Option` vs `map.insert→V`. Keep,
  document.
- **`none`/`[]` need annotation while `return []`/`f([])` pass via `context.result` — DELIBERATE
  direction, uneven coverage (T4).** Rust behaves the same way (`vec![]` needs annotation; expected
  type flows in). Extend `context.result` into literal inference rather than widening first-element
  anchoring.
- **`static` literal-expressible gate (F17), `code"…"`→`Code<T>` (F18), `cells"…"`→`List<Cell>`
  (F19), tuple-let irrefutable / refutable-else (F20), `marshalTermExpr` whitelist (G23), phantom
  surfaces (G24) — all DELIBERATE** with documented reasons; the last two are migration/V1
  constraints, not type-system debt.
- **Checked ⊋ lowerable gap itself (T2) — DELIBERATE two-level design, but it must grow a face.**
  Types-as-descriptions vs a lowering subset is legitimate (Rust separates `type` from `repr`); the
  sin is that the gap is *unqueryable*, which is what let `Option` and `promote` ship. D2's
  `lowerable` predicate is the fix, not elimination of the gap.

## Proposal

**Phase 1 — D2 coherence pass (do first; every item is small):**

1. Remove `"Option"` from `isOptType` (`checker.cpp:26-28`) — or normalize in `Parser::type()`. No
   alias survives to `scalarType`.
1. Unify sentinels: `resultType` mints `"<any>"` (`compiler.cpp:99-111`); delete `<range>`
   (`compiler.cpp:77,109`); keep `<bottom>`/`<unknown>`/ `<none>` internal and unspellable (Rust's
   `!`/inference-variable analogues — correct as-is).
1. Reconcile `promote`: establish ground truth, then add a checker↔compiler `std:*` signature-parity
   test in `make test`.
1. Unify `Opt`-peeling: `for` adopts `deliveryTarget`'s rule or the asymmetry is documented as
   deliberate.
1. Replace first-element anchoring with **expected-type-first, then join**: thread
   `context.result`/parameter expected types into `ExprKind::List` inference
   (`checker.cpp:2882-2891`); absent an expected `List<E>`, fold element types pairwise under
   `compatible()`'s partial order (join = the type the other is compatible *into* — `[1, optInt]`
   and `[optInt, 1]` both yield `List<Opt<Int>>`); when no join exists, refuse with an
   annotation-required diagnostic — Rust's "type annotations needed", not a positional guess.
1. Extend `builtinTypes` (`checker.cpp:3793-3799`) to all builtin type names; closes the
   `record Cell` soundness hole immediately.
1. Expose lowerability: a `scalarType`-domain predicate the checker can query (or a documented
   subset list), so `vagent check` can diagnose "checks but does not lower" instead of `run`
   discovering it. Longer term: one `Type → lowering` oracle shared by checker and compiler — the
   Rust single-IR principle applied to VAgent's two phases.
1. Sync `checker.vagent` reserved names and `is_subtype`'s `Cell` rule, or mark the module
   structural-only in its header until parity tests exist.

**Phase 2 — D3, Cell-formalized (parallel; this is the runtime answer):**

- Ratify `Cell` as *the* heterogeneity boundary: document the canonical cell-graph schema for trees
  (ctor/kind tag, children on grab/step — the shape `exprparse` emits and `marshalTermExpr` already
  writes, `marshal.hpp:88-117`), bless the `zz.*` scalar verbs as the construction API, specify
  session-local/checkpoint rules.
- Keep `std:meta make_cell(any)` but document it as the deliberate `dyn Any`-shaped escape — the
  ONLY place `any` is a legal parameter type outside `run` args (`checker.cpp:~1318`).

**Phase 3 — D4-lite, real sum types (the Rust-evidenced direction):**

The evidence for affordability is already in the tree:

- `CtorPattern` parses `Leaf(?x)` positionally (`parser.cpp:1106-1118`); `ctorParamsFor` resolves
  record/event ctor params (`compiler.cpp:664-669`, `decls.cpp:166-172`);
  `emitPatternTest`/`emitFieldPatternTests` lower positional ctor patterns to `#FIND` chains
  (`compiler.cpp:2892-2918`); `coveredConstructors` + the exhaustiveness pass exist
  (`checker.cpp:2241-2270, 2833-2877`) — currently hardcoded to Bool's `true`/`false` and Opt's
  `Some`/`none`.
- **[verified-live]** the *expression* side is the missing half — and it is missing for the one
  built-in sum too: `Some(3)` → `UnknownName: unknown method/function 'Some'`; `Pt(1,2)` → same,
  while `Pt{x:1,y:2}` and `Pt(?a,?b)` patterns work. VAgent can destructure sums it cannot
  construct. D4 fixes exactly this asymmetry.

Concrete shape:

- `enum Name { Ctor(Type,…), … }` decl kind (non-parametric payloads first; `Type{name,args}`
  already carries arguments, and recursive payloads ride `Cell` — which IS Rust's `Box`, since every
  rich value is already a cell ref; no separate indirection type needed).
- Expression ctors `Leaf(3)`/`Node(a,b)`: resolve through a ctor table parallel to `ctorParams`
  inside `call()`/`function()` — no new `ExprKind` needed; a `Call` with an `Identifier` callee
  naming an enum ctor lowers to the term-functor cell shape `marshalTermExpr` already emits (head =
  ctor name, args on `+d.step`, `marshal.hpp:88-117`).
- Exhaustiveness: generalize `checker.cpp:2833-2877` from the two hardcoded pairs to "every ctor of
  the scrutinee's enum covered by name".
- `Result<T,E>` subsumed: `Ok`/`Err` become ordinary ctors — the user guide's `Ok(?val)`/`Err(?err)`
  promise (`user-guide:589`) becomes true, and the return-only pseudo-type retires.
- `Opt` MAY be re-expressed as `enum Opt<T> { Some(T), None }` *internally* later, but its erased
  encoding (`#OPT_IS_SOME`/`#OPT_UNWRAP`, `compiler.cpp:3083-3112, 4443-4449`) should stay —
  re-encoding it buys nothing.
- **`?`/`!`/`?.`/`??` stay `Opt`-only.** P32's contract is `?`→`#Fail` backtrack,
  `!`→`ContractViolation`; a general enum has no designated "failure ctor". Goal-directed enum
  dispatch composes as `match` (already deterministic, zero choice points — user-guide
  §"Deterministic lowering") inside `|`/`&` chains. Do NOT borrow Rust's `?`-as-early-return here —
  see Invariants.
- Payoff that justifies it: the self-hosted compiler's AST is *already* an ADT encoded as kind-tag
  strings (`ast.vagent` maps 91 `kR1AstKinds`; `exprparse` returns `"<kind>\t<text>\tnkids"`
  records) with no exhaustiveness anywhere. `enum R1Expr { … }` gives the staged checker something
  real to check — the same reason Rust programmers reach for `enum` on day one.

**Rejected:** D1 (ships verified live bugs), D5 (parametric ADTs + type-class dispatch — VAgent has
no traits; capacities/skills are nominal decl kinds with member tables, not bounds; nothing to
dispatch over).

## Invariants — must not change

- **Goal-directed truth.** `#Fail` backtracks to the saved choicepoint; `?` stays
  soft-unwrap→`#Fail`, `!` stays `ContractViolation`. No Rust-style early-return `?` on enums or
  anywhere else — that would break the `|`/`&` choicepoint algebra the whole language is built on.
- **`Cell` identity semantics**: `==`/`!=` by identity, the one value not copied on store,
  session-local (spec §8.7/V11).
- **Cell topology, arena marks, turn boundaries, Spool-Mesh isolation, the `StagedDriver` migration
  seam** (draft §5.d).
- **`Opt`'s erased encoding** — `?.`/`??`/`match`-on-`Opt` are cheap *because* of it; new enums do
  not force re-encoding.
- **No new implicit conversions.** The sanctioned set stays exactly: `T → Opt<T>` promotion (the
  `compatible()` lifting arm, `checker.cpp:758-762`), `<any>` inside `run` args, `Cell` via named
  constructors only. Each must be named in the spec.
- **Sentinels stay unspellable**; `<bottom>` ≈ Rust's `!` is fine internal.
- **`match` stays deterministic** — zero choice points; enum exhaustiveness must not introduce
  backtracking into patterns.
- 1-based indexing; P35 delimiter orthogonality.

## Objections

- **To D1**: it leaves live, demonstrated bugs — the `Option` trap fails at `run` after passing
  `check` (verified), `promote` disagrees with itself across checker/compiler, and `record Cell`
  type-checks into a name-string collision. "Status quo + docs" cannot document away a soundness
  hole.
- **To D4-as-written** ("subsumes `Opt`/`Result` over time; large change"): the feared cost is
  overstated — the pattern half exists and the missing half is *expression-side ctor calls*, which
  records lack too. But scope it: non-parametric first, enums lower through the existing
  `resultTypes_`/cell-graph channel, `?` stays `Opt`-only. "Subsumes over time" is right; "large
  change across all four" is not — it is medium.
- **To "heterogeneity lives in cells, so no sum types needed"**: Rust's counter-evidence is that its
  `enum` is also "just" a tagged union — the payoff is *checker-visible* structure. VAgent's
  kind-tag strings ARE an un-type-checked enum; `Cell` answers "how is it stored", `enum` answers
  "what shape is guaranteed". Both are needed, at different layers — which is exactly D3+D4-lite,
  not either alone.
- **To borrowing Rust's ownership/borrowing**: no GC-less arena exists to protect — the ZigZag arena
  *is* the memory manager, and cells already give shared mutability with mark-based undo across
  `#Fail`. Borrowck would fight goal-directed rollback for zero gain.
- **To borrowing trait coherence rules**: VAgent has no traits — capacities/skills are nominal decls
  resolved through member tables, not type-class dispatch, so overlap/coherence has no purchase. The
  applicable Rust principle is narrower and already in D2: **one compatibility oracle consulted
  everywhere** — today `compatible()`, `scalarType()`, `signaturesEquivalent()`,
  `deferredMapValueCategory()`, `isOptType()`, `mapKeyType()`, `deliveryTarget()` are ~7 partial
  oracles that disagree at the margins.
- **To Rust's `?` on `Result`**: do not generalize `?` to enums. Rust's `?` early-returns because
  its functions return `Option`/`Result`; VAgent's `?` emits `#Fail` because its functions are
  goals. Different control semantics — keep them different.
- **Sequencing note for the parent**: the exprparse blocker that motivated this review is already
  solved without any type change (scalar `#ZZ_*` path, `/tmp/vagent_types_findings.md` ranked list).
  D4 should be justified by type-system coherence and the self-hosted AST's needs — not by urgency.

## Evidence index (verified this review)

| Claim                                                                                           | Citation                                                                              |
| ----------------------------------------------------------------------------------------------- | ------------------------------------------------------------------------------------- |
| `Option` accepted by checker, refused by `scalarType`; live `check`-pass/run-fail               | `checker.cpp:26-28,864`; `compiler.cpp:64,68`; reproduced                             |
| `Some(3)`/`Pt(1,2)` ctor expressions → `UnknownName`; `Some(?v)`/`Pt(?a,?b)` patterns work      | reproduced; `checker.cpp:2241-2270`; `compiler.cpp:2892-2918`; `parser.cpp:1106-1118` |
| `promote` checker `(Cell,Opt<Int>)→Result<MicroVersion,ZigzagError>` vs compiler arity-1 `Cell` | `checker.cpp:1243-1246`; `compiler.cpp:359`                                           |
| `compatible()` wildcards + Opt-lifting + covariance; `signaturesEquivalent` invariant           | `checker.cpp:754-788,144-153`                                                         |
| First-element list anchor                                                                       | `checker.cpp:2882-2891`                                                               |
| `for` no Opt-peel vs `deliveryTarget` peel-all                                                  | `checker.cpp:2986-3000` vs `796-813`                                                  |
| `m[k]` read `Opt<V>` / place `V`                                                                | `checker.cpp:2590` vs `1791-1794`                                                     |
| `?`→`#Fail` (`#OPT_IS_SOME`+fail continuation); `!`→precondition `ContractViolation`            | `checker.cpp:2426-2450`; `compiler.cpp:3083-3112`                                     |
| Match exhaustiveness hardcoded Bool/Opt                                                         | `checker.cpp:2833-2877`                                                               |
| `run` special form, per-element args, `Code<T>`→`T`/`unknown`                                   | `checker.cpp:1518-1597`                                                               |
| `value_of→<any>`; `make_cell(any)→Cell`                                                         | `checker.cpp:~1306,~1318`                                                             |
| `record Cell` shadow passes check                                                               | `checker.cpp:3793-3799`; reproduced                                                   |
| `checker.vagent` `is_subtype` Cell-admit-any, 24 vs 29 reserved names                           | `checker.vagent:34-58,138-142`; `checker.cpp:158-170`                                 |
| Positional ctor patterns → `#FIND` chains; `ctorParams` table                                   | `compiler.cpp:664-669,2892-2918`; `decls.cpp:166-172`                                 |
| `marshalTermExpr` functor+`+d.step` term encoding (the enum lowering precedent)                 | `marshal.hpp:45-117`                                                                  |
| Opt erased encoding (`noneCell` sentinel; `#OPT_*` ops)                                         | `compiler.cpp:4443-4449,2886-2907`                                                    |
| `std:meta make_cell(any)` is the only non-`run` `any` parameter                                 | `checker.cpp:~1318`                                                                   |
| User guide promises `Ok`/`Err` variants that don't exist                                        | `docs/vagent-user-guide.md:589`; no impl found                                        |
| Deepest in-tree nesting `Opt<List<Code<Cell>>>`                                                 | `prelude/meta.vagent:101`                                                             |
| exprparse returns flat `"<pos>\u{1}<tree>"` strings; `run_stage(c:Cell):Cell` precedent         | `stdlib/exprparse.vagent:20-24`; `stdlib/checker.vagent:365`                          |

— rust-expert, round 1
