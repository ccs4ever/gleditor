# R1 review — VAgent expert (language-as-documented lens)

Scope: `design/vagent-type-system-rationalization.md` judged against
`design/vagent-agent-language.md` (§1 status table, §8.7, §8.9, §8.10, §13),
`docs/vagent-user-guide.md`, `design/vagent-metaprogramming.md`,
`design/vagent-language-harmonization.md`, `design/vagent-metacircular-compiler.md`,
`design/vagent-metacircular-compiler-implementation.md`,
`design/vagent-metacircular-missing-features.md`, and the cited checker/compiler code. All code
citations verified in this worktree.

## Verdict

**D2 as the spine, plus D3's documentation half — and explicitly not D4/D5.** The type system's
accretion is mostly hygiene debt (a dead alias, a stale comment, a drifted mirror list, vestigial
sentinels) plus two real coherence bugs (`promote`'s checker/compiler signature split — which makes
it *uncallable* today — and the `Option` alias), not a design crisis. The documented philosophy —
nominal types, sentinels banished, `Cell` as the one non-copied reference, heterogeneity quarantined
— is coherent and the implementation mostly honors it. What the self-hosting roadmap actually needs
is a **stable type lattice and a defined type-data encoding** for Stage 6 checker-in-language,
neither of which requires sum types; both argue for landing D2 *before* the verification moat is
built, since `checker.vagent` already mirrors C++ bugs (its `is_subtype` admits anything to `Cell` —
the exact opposite of the canonical checker).

## Carve-out adjudication

### Bugs (not spec'd, not deliberate)

1. **`std:zigzag promote` — worse than the draft says: uncallable end-to-end.** Checker signature
   `(Cell, Opt<Int>) → Result<MicroVersion, ZigzagError>` (`checker.cpp:1245-1248`) matches the
   *documented landed* signature (`vagent-metacircular-missing-features.md` §3.2 delta table;
   `vagent-agent-language.md` §10.4 two-arg form). But the compiler's moduleCall row declares
   `{"#ZZ_PROMOTE", Type{"Cell",{}}, 1}` — arity **1**, result `Cell` (`compiler.cpp:359`), and
   lowering refuses `argc != arity` (`compiler.cpp:1704-1708`). The host op itself takes two inputs
   (`vortex_stdlib.cpp:6727-6738` binds `root` + `maxOps`; dispatch reads `args[0]`/`args[1]` at
   `:3159-3167`). So the checker demands 2 args, the lowering demands 1: no program can call
   `promote` through the checked pipeline. The compiler row is stale (pre-`budget`); fix arity to 2
   and give the result an honest channel — `Result` does not lower, so today the `MicroVersion`
   payload would ride whatever scalar the row declares.
1. **`Option<T>` alias** — `isOptType` accepts `"Opt" || "Option"` (`checker.cpp:26-28`),
   `compatible()` treats them equal, but `scalarType` matches only `"Opt"` (`compiler.cpp:65`) →
   validates, refuses lowering. Harmonization §3 says the nominal type is "strictly `Opt<T>`";
   `Option` is undocumented drift, unused in tree. Remove the alias arm (preferred) or add
   `"Option"` to `scalarType`.
1. **`builtinTypes` shadow list incomplete** (`checker.cpp:3793-3799`, 15 names) — missing `Cell`,
   `MicroVersion`, `Tuple`, `Option`, `Result`, `CellValue`, `ZigzagError`. `record Cell {…}` /
   `record Tuple {…}` are declarable and collide with scalar type names: a `Cell{...}` record
   literal would type as scalar `Cell` yet construct a record — channel confusion at lowering.
   Accidental except `record Result`, whose shadowing is deliberate and commented
   (`checker.cpp:857-863`: "A user declaration shadows the builtin Result generic").
1. **`checker.vagent` drift** — `is_meta_reserved` mirrors 24 names vs C++'s 29
   (`isStdMetaReservedName`, `checker.cpp:158-170`): `mint_op`, `op_bind_in/out`, `none_cell`,
   `str_to_double` unflagged staged-side → false negatives in staged diagnostics (the C++ `Checker`
   at `StagedDriver::addModule` still catches them, so this is a fidelity gap, not a soundness
   hole). Its `is_subtype` treats `expected=="Cell"` as admit-anything (`checker.vagent:140`) — the
   *opposite* of C++ — and `infer_binary_type`/`infer_ordered_type`/ `infer_unary_type` are **dead
   code** (defined at `checker.vagent:138-200`, no callers in the tree). Latent bugs that Stage 6
   will inherit if not fixed.
1. **`spawn`/`adopt` stale comment** (`checker.cpp:303-307`) claims they yield
   `Opt<Agent>`/`Opt<Intention>`; the bare `Agent`/`Intention` signatures are spec-correct (§8.6:
   "the name is known at once"). The `deliveryTarget` Opt-peeling itself is *needed* — for
   user-declared `Opt<Agent>` peer fields (the user guide is full of `var courier: Opt<Agent>`), not
   for spawn/adopt. Comment bug only.
1. **`<range>` vestigial** — `ExprKind::Range` now infers `List<Int>` (`checker.cpp:2547-2556`,
   comment: "the `<range>` pseudo-type is gone"), but `scalarType` (`compiler.cpp:77`),
   `resultType(Scalar::Range)` (`compiler.cpp:109`), and `for`'s dead branch (`checker.cpp:2991`)
   still carry it. Dead code.
1. **`any`/`<any>` spelling duality** — checker mints `Type{"<any>"}` (`checker.cpp:75`); compiler
   `resultType` produces `Type{"any"}`; `scalarType` accepts both (`compiler.cpp:78`). Contained but
   should unify on the unspellable `<any>`.
1. **Draft missed: `Result<T,E>` has no consumption syntax.** `CtorPattern` recognizes only `Some`
   and record/event decls (`checker.cpp:2241-2280`); `Ok`/`Err` are not constructors;
   `?`/`!`/`??`/`?.` are `Opt`-only; `match` on a `Result` falls through to "needs wildcard" and
   cannot extract payloads. `promote`'s `MicroVersion` result is literally uninspectable in-language
   — `Result` is a write-only boundary fiction. This is the sharpest finding for the
   rationalization: either document `Result` as host-boundary-only (status quo, honest but useless
   to callers) or give the two builtin sums constructor patterns — a *small* change through the
   existing `CtorPattern` machinery (register `Ok`/`Err`-style ctor names per sum type, type
   payloads, extend the exhaustiveness table at `checker.cpp:2833-2877`), not D4-scale.

### Spec'd-but-unimplemented (phantom/deferred — do NOT "fix")

Per the §1 status table and §9.1/§10, all deliberate:

- `tab_end`, `bal` — "checker-admitted but compiler-refused (phantom)" (header line 9);
  vicon-specified scanning prerequisites.
- `for believes`, `findall`, `believes` in conditions — phantom; the clause-walk design is specified
  (§6.1, §9.1); only `holds believes … from self` on `maintain` `holds` clauses lowers
  (`decls.cpp`).
- `spawn image(root, grant)` — "specified but unlowered" (P29, P38 approved).
- Actor executor/adapter — the entire runtime half is unbuilt (§1 status, §11.1); most lowering is
  staged/outbox-only by design.
- `Result<T,E>` in value position — explicitly deferred: "the deferred value-position use Track 1C
  item 5 reserves" (`checker.cpp:881-885`).
- `Map` value categories `Agent`/`Space`/`Intention`/`Timer`/`Event`/`Result` — deferred P39
  "pending a residency review" (`checker.cpp:835-849`); `deferredMapValueCategory` is deliberate
  machinery, not an accident.
- Composite map keys — deferred (§17 open question: `Str`/`Int`/`Bool`/`Cell` only).
- Marshal-discipline silent stubs and `spawn` arg-dropping — documented current lowering (§8.6,
  §9.1), sharp-edged but deliberate.
- Member-`def` spine host-verb stubs — documented asymmetry.

### Deliberate semantics the draft frames as quirks

- **Comparisons yield the right operand's type** — *documented*: user guide "a comparison succeeds
  with its right operand" (:492-493); harmonization doc states it outright (:600). `&`→right is
  honest (the produced value IS the right's); `|`→left is *checked* — `expectType(right, left)` at
  `checker.cpp:~2490` requires the right branch to fit the left's type, so the left-anchored result
  is sound under value-position covariance. I verified there is no alternation type hole. T5 is
  documentation debt, not a bug.
- **`m[k]` read→`Opt<V>` vs write place→`V`** (`checker.cpp:2591` vs `:1791-1794`) — honest
  asymmetry: a read can fail (absent key → `Opt`), a write is a place. Undocumented; document, don't
  "fix" (narrowing after write would need flow typing the language doesn't have).
- **`for` not peeling `Opt` vs `deliveryTarget` peeling all layers** — `for` strictness is
  defensible (explicit unwrap is the `Opt` discipline); `deliveryTarget` peeling serves `Opt`-typed
  peers where `none` means "deliver nowhere" (comment `checker.cpp:303-306`). The *disagreement* is
  a missing stated rule — doc fix.
- **First-element literal anchoring** — `[1, optInt]` fails where `[optInt, 1]` passes. Defensible:
  there is no union type to join to, so anchoring on the first element is the simple coherent rule;
  expected-type propagation (`context.result`) already covers `return []`/`f([])`. Ergonomic wart;
  "fixing" it toward a join would smuggle in D4 through the back door.
- **`Cell` opaque at the checker** (`expected Cell, got [Str]`) — deliberate: `Cell` is a
  *reference* boundary, not `Any`. The findings' rejected path stands: "dynamic trees, not
  literals."
- **Sentinels** `<bottom>`/`<unknown>`/`<any>`/`<none>` — internal, unspellable, load-bearing:
  `value_of(Cell)→<any>` (`checker.cpp:1292`) and `make_cell(any)` (`:1306`) are the sanctioned meta
  surface; `run`'s per-element `any` arg list is "legal here and only here"
  (`vagent-metaprogramming.md:250,894,1343`). Note the user guide renders `value_of`'s result as
  `any` (:2153) — a doc-visible spelling users cannot write; minor doc bug.
- **`marshalTermExpr` whitelist / ground-term marshal discipline** — documented in §8.6; the *silent
  stub* degradation is the sharp edge, already on record.

## Proposal — recommended end-state

**D2 coherence pass (implement now, before Stage 6 lands):**

1. Fix `promote`: compiler row → arity 2, result channel honest (either `MicroVersion` scalar or
   keep `Cell`-channel with `resultTypes_` carrying the checked `Result` — pick per how
   `refTypedResult` treats it; `Result` itself still cannot lower). Then adjudicate `Result`
   consumption: add `Ok`/`Err` ctor patterns + exhaustiveness for the two builtin sums (small,
   unblocks the sole `Result` user), *or* retype `promote` as `Opt<MicroVersion>` with
   `PromotionRefused` as `#Fail`/statement failure — the idiomatic vagent shape. Status quo
   (uninspectable `Result`) is the worst option.
1. Remove the `Option` alias arm in `isOptType` (or implement `"Option"` in `scalarType` — removal
   preferred; nothing uses it).
1. Extend `builtinTypes` to every builtin type name (`Cell`, `MicroVersion`, `Tuple`, `Option`,
   `Result`, `CellValue`, `ZigzagError`) — keeping `Result`'s deliberate user-shadow semantics
   intact.
1. Sync `checker.vagent`: reserved list to the full 29; fix or delete the dead
   `is_subtype`/`infer_*` defs so Stage 6 doesn't inherit `Cell`-admits-anything.
1. Delete `<range>` arms; unify `any`/`<any>` on `<any>`; fix the `spawn`/`adopt` comment.
1. **Documentation the draft's D2 gestures at but doesn't specify:**
   - The lowering contract is **three-tier**, not two: scalar channel (`scalarType` hit) / `Any`-ref
     channel (non-scalar types degrade to `Scalar::Any` at expression level —
     `compiler.cpp:1711-1713`) / fragment-boundary refusal (`compiler.cpp:200`, `:1885+`).
     `scalarType` is a *channel classifier*, not a lowerability oracle — the draft's §2.3 "checks
     but refuses" overstates it.
   - The `Opt`-peeling rule: delivery targets peel all layers (`none` = deliver nowhere); `for`
     requires a concrete list/map/range; `?`/`!`/`??`/`?.` unwrap exactly one layer.
   - Comparison/`&`/`|` operand typing as spec'd goal-directed behavior (right-operand yield; `|`
     requires right⊑left).
   - `m[k]` read/write asymmetry; first-element anchoring + where expected-type propagation applies.

**D3 documentation half (formalize `Cell` as the reference-level boundary):**

1. Write the `Cell` boundary spec into the docs: construction API
   (`zz.make_cell`/`zz.set_link`/`zz.follow`/`zz.set_value`, `cells"…"`, `std:meta make_cell(any)`,
   record/term literals); session-local handle discipline — bank *names*, re-resolve via
   `code_named`/`plan_named`/ `symbol_named` across checkpoints (user guide :2027-2031 already says
   this — consolidate); promotion only via `std:zigzag:promote` with relocation marks; `==`/`!=`
   identity, ordered comparison a type error; **no checker coercion into `Cell`, ever** —
   formalizing means documenting discipline, not widening admission.
1. Declare the **R1 grab/step cell schema + `std:meta` descriptor records the canonical tree
   encoding** — it already is de facto (91-kind `kR1AstKinds`, `+d.values`→`typeName` cells,
   `compile_fragment`/`build_fragment` Str-based contracts). Cells-ASTs are *compile residue* per
   metacircular D2 — "never part of output" — which IS the checkpoint answer: session-scoped working
   structure.

**Type-data contract for the self-hosting compiler (the piece the draft misses):**

1. Specify how types exist *as data* in-language for Stage 6 (`checker.vagent` → "Type lattice
   inference", implementation doc :338). Today the only encoding is `typeName()` strings in `sig`
   text and `+d.values` cells — workable (the grammar is small and `parseTypeString` round-trips
   nested `<>` commas, `r1_ast.cpp:24-57`) but fragile given the stdlib's thin string surface.
   Better fit for the cells philosophy: a cell-tree `Type` encoding (name text cell +
   `+d.grab`/`+d.step` argument chain, parallel to R1 nodes) — types become introspectable walker
   data like everything else. The sentinels (`<bottom>`/`<unknown>`/`<any>`/`<none>`) are
   unspellable in *source* but trivially minted as reserved data strings — no language change
   required. **Decide this before Stage 6 lands**, or the verification moat is poured on a shifting
   substrate. The lattice itself is ~150 lines of C++ (`checker.cpp:729-900`) and ports mechanically
   once types are data.
1. What self-hosting does **not** need: unions, `Any`, `Cell`-as-`Any`, sum types. `D7` already
   chose `Code<Cell>` + planned `run_checked` (U-M10, open Q6) as the checked-narrow boundary;
   `as_body` is the working precedent (descriptor-verified `Code<Cell>`→`Opt<Code<()>>`,
   `checker.cpp:1302`).

**Explicitly rejected:** D4 (real sum types) and D5 (full ADT) — reasoning in Objections. No
`Cell`→value coercions, no union syntax, no changes to goal-directed operator typing.

## Invariants — what must not change

- **Goal-directed truth semantics**: `?`→`#Fail`, `!`→`ContractViolation`, comparisons yield the
  right operand, `&`/`|` operand typing — all spec'd (§8.2, user guide :492, harmonization :600).
  The type system describes values honestly; it must not promise `Bool` where the VM yields
  operands.
- **Sentinels banished in surface APIs** (P27/P32, §13:3670): `Opt`/`Result` nominal absence only;
  internal `<…>` sentinels stay unspellable.
- **`Cell` identity + session-locality + the V11 copy-on-store exception** — the one non-copied
  value; no literal→`Cell` coercion at the checker.
- **`<any>` stays internal**, sanctioned only in `run`'s arg list and the `value_of`/`make_cell`
  signatures.
- **Phantom surfaces stay checker-admitted/compiler-refused** per §1 — rationalize by documentation,
  not by premature lowering or removal.
- **`StagedDriver` migration seam, the 100k-cycle fragment budget, `invokeScoped` arena-release
  discipline** — untouched.
- **`typeName()`/`parseTypeString` round-trip and the Str-based `compile_fragment`/`build_fragment`
  contract** — or migrate deliberately inside the metacircular plan, not as a side effect of type
  rationalization.
- Four-tier evaluation, delimiter orthogonality, 1-based indexing — orthogonal to all of this.

## Objections

- **To D1-pure**: "status quo" is not coherent — it leaves `promote` uncallable, the `Option`
  footgun armed, `record Cell {…}` declarable, and `checker.vagent` mirroring inverted `Cell`
  semantics into Stage 6. D1+bugfixes is just D2 with less honesty about scope.
- **To D4/D5**: `?`-unwrap is VM `#Fail` on `none` — `Opt`-specific; a general sum has no uniform
  unwrap meaning, so D4 would *not* preserve goal-directed ergonomics, it would bifurcate it
  (`match` is deliberately deterministic per P30 — "must not corrupt the VM choice stack"). `match`
  exhaustiveness is hardcoded to `Bool`/`Opt` + wildcard (`checker.cpp:2833-2877`) and `CtorPattern`
  knows only `Some` + record/event decls — N-ary sums need per-type constructor registries, payload
  typing, and exhaustiveness tables: parser decl kind + checker + compiler + patterns, a
  language-growth project. The payoff the roadmap actually needs — typed AST products and
  in-language type representation — is already served by cells + `typeName` strings (findings
  verdict; metacircular D2/D7). VQL *has* `T | U` and `Any`; vagent's §8.7 closed type table and
  §13's refused-alternatives pattern show the nominal minimalism is deliberate. If a JSON-shaped
  user-data need ever emerges, records + `Cell` + `value_of` cover most of it; a future `enum` decl
  kind is a *growth proposal* to schedule *after* Stage 6 lands — never before, or the in-language
  checker gets written twice.
- **To "`Cell` is just `Any`"**: the checker deliberately refuses literal→`Cell` coercion; runtime
  heterogeneity is real but the *static* boundary is the design. Formalizing `Cell` (D3) means
  documenting construction sites and session discipline — the exprparse investigation proved
  `Cell`/`List<Cell>` already express and lower heterogeneous trees with zero type changes.
- **To the draft's framing**: §2.3 overstates the checked/lowerable gap (the `Any`-channel
  degradation means most rich types *do* lower, untyped — refusal is specific to fragment
  boundaries); §2.4 missed the `Result`-no-consumption finding and under-rated `promote` (dead, not
  merely mismatched); T5's operator typing is spec'd behavior needing documentation, not
  rationalization.
- **On `m[k]` asymmetry and first-element anchoring**: both are honest/defensible under the current
  semantics — document them; "fixing" either drifts toward flow-typing or union types, i.e., D4 by
  accretion.
