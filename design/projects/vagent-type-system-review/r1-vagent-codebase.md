# R1 review — VAgent type-system rationalization (codebase-expert lens)

Reviewer lens: deep read of `checker.cpp`, `compiler.cpp`, `decls.cpp`, `materialize.cpp`,
`fragment.cpp`, `frontend.cpp`, `parser.cpp`, `ast.hpp`, `meta.cpp`, `staged_driver.cpp`,
`marshal.hpp`, `stdlib/*.vagent`, `prelude/meta.vagent`, plus the checker/compiler/decls test
suites. Where I probed the built `build/vagent` binary I say so; everything else is
implementation-verified by reading.

## Verdict

Endorse **D2 + D3 as a hybrid**, with one amendment the draft underweights: the checked-vs-lowerable
gap is **two different things wearing one name**. The *boundary* — scalar fragments cannot carry
agent-runtime handles (`Agent`, `Space`, `Timer`, `Event`, user records) because those live in the
spine/host-step lowering regime (`decls.cpp` host verbs + `materialize.cpp` op graphs) — is
deliberate, load-bearing architecture. The *holes inside it* — `Option`, `promote`, `byte_at`,
`pos`, phantom builtin tables, spec-documented `Opt` promotion that `let` refuses — are accumulated
debt and outright bugs. `Cell` is a **coherent** heterogeneity boundary precisely because it is
strict: it is the untyped graph escape, not a missing `Any`. D4 (real enums) is the theoretically
right answer to typed heterogeneous trees but is a multi-layer change whose payoff does not justify
its cost today; D3 formalizes what the metaprogramming surface already does. D5 is correctly
rejected.

## Carve-out adjudication

### Bugs (fix regardless of direction)

1. **`Option<T>` alias** — `isOptType` accepts `"Opt" || "Option"` (`checker.cpp:27`) and
   `compatible()` equates them, but `scalarType` matches only `"Opt"` (`compiler.cpp:57-80`), so
   `Option<Int>` checks and refuses at lowering. Cheapest fix is deleting `"Option"` from
   `isOptType`; adding a `scalarType` arm perpetuates a spelling with zero users (grep: no `Option<`
   in `stdlib/` or `prelude/`).

1. **`promote` signature mismatch — and it is not a table edit.** Checker:
   `promote(Cell, Opt<Int>) → Result<MicroVersion, ZigzagError>` (`checker.cpp:1245-1248`),
   reachable only *qualified* (`zigzagCallable` requires `qualifier == alias`,
   `checker.cpp:1224-1226`). Compiler module table: `#ZZ_PROMOTE`, arity **1**, result `Cell`
   (`compiler.cpp:359`); a *bare* `kBare` entry repeats arity 1 (`compiler.cpp:447`) and
   `materialize.cpp:536` mirrors it — so `promote` exists in three inconsistent arities/results
   across the tables, and the bare form has no checker signature at all (check-refuses /
   compile-accepts). But the runtime op reads `args[1]` via int extraction (`vortex_stdlib.cpp`
   ~7992-8037): an `Opt<Int>` argument arrives as a *cell ref or `noneCell`*, not an int64, so even
   arity-corrected lowering would feed the op a garbage budget. `Result` is return-only and
   uninhabited anyway (no `Ok`/`Err` constructors exist — `checkPattern` knows only `Some`,
   `checker.cpp:2242-2254`; the user guide's `Err("…")` example at
   `docs/vagent-user-guide.md:589-612` does not typecheck). The honest fix is a signature redesign
   (`promote(Cell, Int): MicroVersion` with failure via `#Fail`, or a real `Result` lowering), not
   syncing the tables.

1. **`byte_at` result drift.** Checker: `byte_at(Str, Int) → Opt<Int>` (~`checker.cpp:1128`).
   Compiler preflight types it `Int` (`compiler.cpp:1508-1516`). Consequence: `byte_at(s,i) ?? d`
   *checks* (Opt left operand) but the compiler's own `??` preflight refuses a non-`Opt` left — a
   check-then-compile contradiction of exactly the kind `str_to_int` already had and fixed
   (`compiler.cpp:1543-1548` comment documents that fix; `byte_at` was missed).

1. **`pos` arity drift.** Checker admits `pos()` with 0 params (~`checker.cpp:1169`); compiler
   allows `arity <= 1` (`compiler.cpp:1666-1674`). `pos(x)` checks-fails / compiles-accepts — masked
   only because check runs first (`frontend.cpp:27-47`).

1. **Signature tables duplicated across ≥5 sites, already drifted.** The builtin surface is
   hand-maintained in: checker `function()` (~`checker.cpp:1026-1377`, import/qualifier-sensitive
   arms for unqualified/`std:zigzag`/`std:meta`/`std:goal`/`std:agent`/`std:env`/
   `std:time`/`std:logging`/`std:accepts`), compiler `isBuiltinCall` (`compiler.cpp:319-329`) + the
   bare-`kBare` table (`compiler.cpp` ~430-468, unqualified names after symbol-imports — hypertime +
   zigzag

   - map ops) + the module-call table (~`compiler.cpp:331-390`), and `materialize.cpp` `kMapMethods`
     (455-459) / `kStdCalls` (477-505) / `kModuleCalls` (522-564) — whose comments say they mirror
     compiler.cpp. They have *already* diverged (items 2-4, plus bare `promote` having a lowering
     but no checker signature). This is the highest-leverage fix in the whole review: one shared
     signature source (or a generated table
   - a sync test) prevents an unbounded drift farm.

1. **`record Cell`/`record Tuple` shadow collisions.** `declaration()` treats more decl kinds as
   type-name providers than `validateType()`'s lookup; the `builtinTypes` guard covers only 15 names
   (`checker.cpp:3793-3799`), so `record Cell {…}` is declarable and collides with the scalar.
   Accidental, not designed.

1. **Spec-documented `Opt` promotion vs `let`.** The user guide
   (`docs/vagent-user-guide.md:328-331`) documents `T → Opt<T>` promotion; the checker admits it via
   `compatible()` (`checker.cpp:758-766`). For `let x: Opt<Int> = 1`, the compiler's `Let` arm runs
   `requireSame` on scalars and refuses `Int` vs `Opt`. *Inference:* if `Opt<T>` shares `T`'s
   runtime representation (value cell vs `noneCell` — plausible given `compatible` treats bare `T`
   as `Opt<T>` and `deliveryTarget` peels freely), the refusal is an artificial `Scalar`-tag
   mismatch, cheaply fixable; for `var` fields the literal-initializer path (`decls.cpp:3785-3805`)
   mints a bare `CellValue` — which is *correct* iff bare-`T`-is-`Some(T)` holds at runtime. **Needs
   runtime verification before claiming either way** — flagging as the one item I could not fully
   close by reading.

1. **Phantom builtin surface.** `tab_end`, `bal`, `for believes`, `Clock.now`, `Schedules.*`,
   `Logging.*`, `Accepts.accepts`, `std:env.*`, `std:agent` structure reads, `std:goal` scan ops
   beyond the lowered subset: admitted by the checker's signature tables but absent from
   `compiler.cpp` `isBuiltinCall`/module tables, `materialize.cpp` tables, *and* the spine host-verb
   set (`decls.cpp:307-333` — verbs are `ExprKind`-level: `Believe`/`Emit`/`Spawn`/…, plus capacity
   and meta calls, not named builtins). Unused in `stdlib/` today (grep: no call sites), so latent —
   but any future use hits the silent-stub path below.

### Deliberate architecture (document, don't remove)

1. **The scalar-fragment subset itself.** `scalarType()` (`compiler.cpp:57-80`) marking "what a
   `code"…"`/pure-`def` fragment can carry" is load-bearing: rich values ride `resultTypes_` as
   graph structures, not scalar payloads (compiler comments ~599-615), and agent-runtime handles
   belong to the spine/`+d.step` regime. The subset is a *boundary*, not an oversight. What is
   missing is a name for it and a checker-visible predicate — today users discover it only via
   "outside the scalar lowering subset" at compile time or, worse, item 10.

1. **Silent stubbing of unlowerable member defs — deliberate mechanism, observability bug.**
   `emitDeclHead` (`decls.cpp:250-265`): when the scalar emitter refuses a member-def body, the head
   is emitted over a placeholder literal and the decl is filed in `LoweredImage::stubbed`
   (`decls.hpp:86`) — *unless* `bodyHasHostVerb` (`decls.cpp:503-509`), in which case stubbing is by
   design because `+d.step` spine segments carry the verbs. Tests confirm both arms: a
   `while`+`emit` def "silently does nothing at run time — audited degradation, not a fault"
   (`tests/xuzz/vagent_executor_test.cpp:786-809`), and `Duration` literals "type-check but the
   scalar lowering has no `ExprKind::Duration` case … the gap stubs both f and g"
   (`tests/xuzz/vagent_decls_test.cpp` ~370). **The gap: `vagent run` never prints `stubbed`** —
   `apps/vagent/main.cpp:138-147` reports only `image.error()`. A checked program can run with
   member defs silently no-op'd. My probe (`/tmp/vagent_probe/t3.vagent`: `def f` with
   `xs[1] := 99`, called from `on Initialize`) passed `check`, ran, and surfaced only an ambiguous
   `DeliveryFailed` — consistent with the stub path, though I could not isolate the cause further.
   This is the single most user-hostile consequence of the checked/lowerable gap and the cheapest
   high-value fix: surface `image.stubbed` as a warning.

1. **`Result` return-only + uninhabited.** Admitted only in signature-result position
   (`checker.cpp:880-885`), has no value-level constructors, and never lowers. Half-built feature,
   not a coherent design — but harmless because nothing can produce one. The doc examples promising
   `Err(...)` are spec-debt.

1. **`CellValue` input-only funnel.** Closed `{Str,Int,Float,Bool}` variant (`checker.cpp:768-775`)
   that *admits members where expected* (`zz.set_value(Cell, CellValue)` at `checker.cpp:1234-1235`;
   record fields) but no expression yields it — you can pass `5` where `CellValue` is expected yet
   cannot return or compute one. Deliberate as the surface spelling of the VM's scalar-variant
   payload; document it as such or it reads as a broken sum type.

1. **`m[k]` read `Opt<V>` / write `V` asymmetry.** Coherent, not a bug: reads can miss (absent key →
   `none`), writes always land. `place()` returns the value type for `:=` (`checker.cpp:1791-1794`)
   while `infer` returns `Opt<V>` for reads (~`checker.cpp:2591`). Same shape as `for` vs
   `deliveryTarget` `Opt`-peeling (item 15): different consumption contracts, undocumented.

1. **First-element list/map literal anchoring.** `[optInt,1]`→`List<Opt<Int>>` passes, `[1,optInt]`
   fails (`checker.cpp` ~2747-2791). Pragmatic inference, matches ML-ish "first element fixes the
   type"; the real gap is that `context.result` expected-type propagation reaches `return []` and
   `f([])` but not literal element unification. Debt, not bug.

1. **`for` vs `deliveryTarget` `Opt` peeling.** `for` iterates `List<T>`→`T` without peeling
   (~`checker.cpp:2986-3000`); `deliveryTarget` peels *all* `Opt` layers and admits `T`/`[T]`/
   `List<Opt<T>>` (`checker.cpp:796-813`). Different contracts (iteration vs optional-reference
   delivery) — coherent once stated, currently undocumented. Note the `spawn`/`adopt` "yield Opt"
   comment at `checker.cpp:303-307` is stale: `construct` returns bare `Agent`/`Intention`
   (~3093/3097); the peeling exists for *user* optional values, not the constructors.

1. **Goal-directed typing quirks — deliberate.** Comparisons return the right operand's type
   (`checker.cpp:2494-2513`; `&`→right 2496, `|`→ left-anchored 2471-2493, `++` on Str|List 2518+).
   This is the VM's truth-as-value semantics leaking into types; the self-hosted mirror
   `stdlib/checker.vagent:145-190` reproduces it deliberately. Do not "fix" to `Bool` — that would
   break goal-directed composition. `static`'s literal-only outputs (`checker.cpp:3331-3357`),
   `run`'s heterogeneous-arg exception (`checker.cpp:1518-1581`), `code"…"` → `Code<T>` (3290-3321),
   `splice` refusal (3323-3330), `value_of`'s `<any>` escape (`checker.cpp:1292`;
   `prelude/meta.vagent:13-16`) are all documented metaprogramming contracts.

1. **`Cell` strictness is the feature.** No literal coerces to `Cell` (`expected Cell, got [Str]`);
   construction is explicit (`zz.make_cell`, `cells"…"`, `std:meta make_cell(any)` at
   `checker.cpp:1306`). Cells are int64 ref-boxes naming live arena cells (`compiler.cpp` ~615-621
   validates liveness). `Cell` is not "runtime-heterogeneous Any" — it is a *reference identity*
   type whose pointee graph is untyped. The checker correctly refuses to pretend otherwise.
   `stdlib/checker.vagent`'s `is_subtype` admitting `expected=="Cell"`→anything
   (`stdlib/checker.vagent:138-143`) is the *opposite* of C++ and is a known structural-checker
   simplification, not a spec.

1. **`Code` wildcard parameter.** Bare `Code` accepts any `Code<T>` while `Code<T>` is invariant
   (`checker.cpp:776-781`) — fragment polymorphism for `run`/`reify`/graft APIs. Deliberate; the
   stale "invariant" comment (draft item 27) is a comment bug only — `compatible()` recurses
   covariantly on `Code` args like every other generic.

1. **`CellList` scalar collapse.** `List<Cell>` → dedicated `Scalar::CellList`
   (`compiler.cpp:58-60`) — a lowering tag with no type-level meaning. Harmless specialization;
   document or leave.

1. **`<range>` vestige.** `Range` infers `List<Int>` (`checker.cpp` ~2547-2555) but `scalarType`
   still maps `<range>` (`compiler.cpp:77`). Dead routing; remove when convenient.

### Doc/spec vs implementation divergences (spec-debt)

1. `prelude/meta.vagent:109` declares `make_cell(val: Cell): Cell` while the live checker builtin
    is `make_cell(any): Cell` (`checker.cpp:1306`). The prelude header admits "Nothing links this
    yet" (lines 8-9) — declared intent vs live table. Pick one; the `any` version is the real escape
    hatch and should be what the prelude documents.

1. User-guide `Err(...)`/`Ok(...)` constructor examples (`docs/vagent-user-guide.md:589-612`)
    describe unimplemented `Result` syntax. Either implement or strike.

1. `stdlib/checker.vagent` mirrors 24 meta-reserved names vs C++'s 29 (`isStdMetaReservedName`,
    `checker.cpp:158-170`) — `mint_op`, `op_bind_in/out`, `none_cell`, `str_to_double` unflagged
    staged-side. Drift in the safety mirror.

## Proposal

**Recommended end-state: D2 + D3, sequenced.**

**Phase 1 — stop the bleeding (D2 core, ~days):**

- **Unify the signature tables.** Extract one canonical builtin-signature table (name,
  qualifier-key, arity, param types, result type, purity) consumed by checker `function()`, compiler
  `isBuiltinCall`/module tables, and `materialize.cpp`'s `k*Calls`/`kMapMethods`. Failing that, add
  a sync unit test asserting the three tables agree — the drift items 2-5 prove hand-mirroring
  fails. This is the highest-leverage change in the review.
- **Fix confirmed divergences:** delete `"Option"` from `isOptType` (or add the `scalarType` arm —
  prefer deletion); fix `byte_at` → `Opt<Int>` in compiler preflight; align `pos` arity; extend the
  `builtinTypes` shadow guard to every scalar/parametric head `validateType` admits.
- **`promote`: redesign, don't sync.** The `Opt<Int>` param cannot lower to the op's int64 contract.
  Either (a) change checker signature to `(Cell, Int) → MicroVersion` and let failure `#Fail`
  (goal-directed honest), or (b) spec a real `Result` value encoding first. Option (a) is cheaper
  and matches how `follow`/`int_of` already signal absence via `Opt` on the *return* side.
- **Surface `image.stubbed`.** Print degraded decls as warnings from `vagent run`/`check`
  (`apps/vagent/main.cpp` already has the image). This converts silent corruption into an auditable
  diagnostic — the mechanism stays, the invisibility goes.
- **Unify `any`/`<any>`:** pick one spelling for `Type` minted by `resultType` (`compiler.cpp`
  ~82-116) and audit `resultIsRefTyped` (`meta.cpp:2054-2067`) treats them identically.

**Phase 2 — name the boundary (D2 documentation + D3 formalization):**

- Add an explicit `lowerable(Type)` predicate (the `scalarType` subset + the dedicated paths: host
  verbs, capacity calls, meta calls, module calls) and document it in the user guide as "the
  scalar-fragment subset". Optionally have the checker warn (not refuse) on checked-but-unlowerable
  annotations in `def` signatures.
- **D3 — bless `Cell` as the graph boundary:** document the R1 cell schema as the canonical
  heterogeneous encoding (`+d.grab`/`+d.step` ranks for sequences, `+d.name` labels, `d.marshal`
  marks for terms, `noneCell`, `CellValue` leaf payloads); bless the `zz.*` scalar verbs
  (`make_cell`/`set_link`/`follow`/`text_of`/`set_value`) as *the* heterogeneous-construction API —
  the exprparse investigation proved they suffice for native cell trees with zero language changes
  (findings.md:117-161); document session-locality (`invoke` not `invokeScoped` for cell-returning
  stages — `staged_driver.cpp:139-170`) and checkpoint discipline. **Do not** add implicit coercion
  into `Cell` — strictness is what makes it a boundary rather than an `Any`.
- Document the `Opt`-peeling rule (peel at delivery/consumption boundaries only), the `m[k]`
  read/write asymmetry, and the first-element anchoring + expected-type propagation limits.

**Phase 3 — deferred:**

- **D4 (enums) — defer, don't reject.** The machinery is closer than the draft implies:
  `checkPattern` already has `CtorPattern` + `coveredConstructors` tracking (`checker.cpp`
  ~2160-2260, 2855-2866) built for `Some`/record/event ctors; `marshalTermExpr`
  (`marshal.hpp:60-130`) already encodes ctor-shaped terms; match exhaustiveness is a per-type-name
  hardcode that generalizes naturally. The real cost is parser decl-kind + checker
  `validateType`/`compatible`
  - compiler lowering for ctor *values* + `?`-unwrap semantics on enums + self-host ripple (stdlib
    `.vagent` signatures are opaque text to the C++ checker but the *self-hosted* `checker.vagent`
    would need the new forms). Justified only when a concrete program needs typed sums —
    `Opt`/`Result` cover the current cases.
- **D5 — reject.** No typeclass need; dispatch is already capacity/installed-instance based
  (`decls.cpp:335-351`).

**On closing the checked/lowerable gap:** do *not* try to make every checked type lowerable — that
would drag agent-runtime handles into the scalar world. Close it by (a) fixing the holes (Phase 1),
(b) naming and documenting the boundary (Phase 2), (c) surfacing stubs. Full closure is neither
possible nor desirable.

## Invariants — must not change

- **Goal-directed truth/backtracking.** `#Fail`-as-false, comparison/ `&`/`|`/`?` result-propagation
  typing (`checker.cpp:2471-2517`), `run`'s heterogeneous args, `static` purity gates. Any type
  change that makes these "more conventional" breaks VM semantics.
- **Cell topology and identity.** Arena cell refs, `+d.*` rank/dim structure, `noneCell`, grab/step
  sequences, `CellValue` leaf payloads, liveness-validated ref-boxes (`compiler.cpp` ~615-621).
  `Cell` stays a strict reference type — no implicit boxing.
- **Turn boundaries and rollback.** Marks/trails release semantics; `static`/`code` compile-time
  purity; `condition()`/`actionAllowed` read-only enforcement (`checker.cpp:1471-1475`;
  `compiler.cpp:1722-1728` opaque-host-call refusal).
- **Spool-Mesh isolation** and the staged-driver migration seam: `StageInvoke.resultCell` channel
  (`staged_driver.cpp:148-152`), `exprCells` host-rebuild vs future cell-return (`invoke` vs
  `invokeScoped` lifetime, `staged_driver.cpp:139-170`), stage products as `Opt<Cell>`.
- **Checker-first pipeline order** (`frontend.cpp:27-47`: expand → resolve → check → lower). The
  checker is the spec; lowering consumes its output.
- **`Type` recursive tree + `typeName()` spelling** — persisted into R1 descriptors
  (`r1_ast.cpp:24-57, 289-293`) and `+d.values` annotation cells; changing the spelling breaks
  stored images.
- **Internal sentinels stay internal** — `<bottom>`/`<unknown>`/`<any>`/ `<none>` are unspellable in
  source (`parser.cpp` type grammar rejects `<…>`); keep them that way.
- **`Type::operator==` structural equality** for signature invariance — declaration contracts are
  invariant even though value positions are covariant; do not "fix" one to match the other without a
  variance design.

## Objections

- **To "just add `enum`/sum types now" (D4-first):** the checked/lowerable gap is *not* primarily a
  missing-types problem — it is a signature-table-drift + observability problem. Enums would not fix
  `promote`, `byte_at`, `Option`, the phantom builtins, or silent stubs; they would add a fifth
  lowering regime on top of an already-fragile boundary. Sequence: fix the tables, name the
  boundary, *then* revisit D4 with evidence.
- **To treating `Cell` as a leaky `Any` to be closed:** closing it means either implicit boxing
  (destroys reference identity — cells are how the whole metaprogramming surface addresses
  structure) or removing `Cell` from signatures (breaks every `zz.*`/meta API). `Cell`'s strictness
  is the design; D3 formalizes it.
- **To "the checked set should just equal the lowerable set":** impossible without merging the two
  lowering regimes. Agent bodies legitimately use host verbs and handles the scalar emitter cannot
  carry; the subset is the *definition* of a scalar fragment. The gap to close is *unintentional*
  members of the checked set (phantom builtins) and *silent* degradation (stubs), not the boundary
  itself.
- **To syncing `promote` by table-edit alone:** the `Opt<Int>` param is semantically wrong against
  the op's int64 contract (`vortex_stdlib.cpp` ~7992-8037); a naive arity fix would compile code
  that reads garbage budgets. It needs the signature redesign in Proposal Phase 1.
- **To removing silent stubbing entirely:** it is tested, deliberate behavior
  (`vagent_executor_test.cpp:786-809` calls it "audited degradation") covering the spine-shadow case
  where `+d.step` legitimately carries what scalars cannot. The fix is surfacing `stubbed` to users,
  not removing the mechanism.
- **To the draft's D3 phrasing "give `Cell` documented conversion discipline":** agree, but sharpen
  it — the discipline that matters is *session-locality and lifetime* (`invoke` vs `invokeScoped`,
  checkpoint/promotion rules for cell handles), not value conversion. Cells are already the
  canonical encoding; what is undocumented is when a `Cell` may cross a boundary.
- **On `m[k]` asymmetry and `for`/`deliveryTarget` peeling:** I read both as coherent contract
  differences, not bugs — but they are *undocumented* contract differences, which is how they became
  carve-outs. Document the rule ("`Opt` peels at consumption boundaries: delivery targets, `??`,
  `?.`, `!`; never inside `for` iteration or `m[k]` writes") rather than changing behavior.
