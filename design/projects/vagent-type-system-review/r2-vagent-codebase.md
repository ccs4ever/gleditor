# Round 2 critique: VAgent codebase (vagent-type-system-rationalization.md)

Paths below are relative to the repo root. Tally: 0 BLOCKING, 1 MAJOR, 5 MINOR.

## Status of previous BLOCKING/MAJOR findings (Rounds 2+ only)

My Round 1 report (`r1-vagent-codebase.md`) issued prose positions rather than numbered findings;
the positions below are that report's bug list, deliberate list, and proposal, mapped onto the
amended document.

- R1.1 (D2+D3 hybrid, defer D4, reject D5): RESOLVED — adopted verbatim in §7.2; D5 rejected
  unanimously and the doc's Phase 3 gates D4-lite on a real consumer, matching my position.
- R1.2 (`Option` alias trap): RESOLVED — Phase-1 item 5 schedules the fix; the doc keeps both fixes
  open where I recommended removal, which is acceptable since no `Option<` users exist in `stdlib/`
  or `prelude/` and either fix is cheap.
- R1.3 (`promote` three-way mismatch is not a table edit): RESOLVED — Phase-1 item 2 names all three
  representations and correctly warns it is "NOT fixable by table-edit alone"; §7.4 Q8 now carries
  the signature decision, ruled below.
- R1.4 (`byte_at` result drift): RESOLVED — named explicitly in Phase-1 item 3 with the
  `compiler.cpp:1508-1516` vs checker `Opt<Int>` cites.
- R1.5 (`pos` arity drift): RESOLVED — covered by Phase-1 item 3's "`pos` arity".
- R1.6 (signature tables duplicated across ≥5 sites, already drifted): RESOLVED — Phase-1 item 3
  mandates single-sourcing or a consistency test; my Round-2 verification found the drift is *worse*
  than catalogued (see MAJOR 1), which strengthens rather than weakens the item.
- R1.7 (`record Cell`/`record Tuple` shadow collisions): RESOLVED — Phase-1 item 7 extends the
  `builtinTypes` guard; a sibling hole in the event-name guard is reported as MINOR 4.
- R1.8 (spec-documented `Opt` promotion vs `let`): OPEN — still absent from Phase-1 (correctly,
  since the bare-`T`-is-`Some(T)` runtime question is unverified) but also absent from §7.4, so it
  has no ruling slot; reported as MINOR 5.
- R1.9 (phantom builtin surface): RESOLVED — Phase-1 item 1 (silent stubbing) plus the `lowerable()`
  coherence fix encode the deliberate-bound-plus-debt split I argued for, and §7.3 keeps
  phantom/deferred marking.
- R1.10 (deliberate architecture: scalar-fragment subset, checked⊋lowerable boundary): RESOLVED —
  §7.2's deliberate list and the "two things wearing one name" refinement are adopted nearly
  verbatim in the coherence fixes.
- R1.11 (spec-debt divergences: stale `Code<T>` comment, `<range>` vestige, spawn/adopt comment,
  `checker.vagent` drift, `Result` consumption, missing ctor expressions): RESOLVED — all six landed
  as Phase-1 items 8–14; completeness gaps in two of them are MINOR 3 and MINOR 4.
- R1.12 (invariants must not change): RESOLVED — §7.3 reproduces the invariant set, including
  signature invariance + value covariance and the G21 mirrorability bound.

## BLOCKING

None.

## MAJOR

### 1. (§2.4D, lines ~103–108) Coverage asymmetry misses `std:map` and method-surface drift

**Problem:** §2.4D catalogs exactly one coverage asymmetry — `std:zigzag` (16 lowerable vs 9
checkable verbs). Verification against the code finds the gap is materially larger and undecided in
kind. (a) `std:map` is the biggest instance: `compiler.cpp:343-352` module-call entries,
`compiler.cpp:435-441` `kBare` names, and `materialize.cpp` `kModuleCalls`/`kStdCalls`/
`kMapMethods` mirrors implement six map verbs, while `checker.cpp` contains **no** `std:map`
anywhere — no signature block in `function()` (~1026–1476) and no `std:map` in the import whitelist
(~3764–3773), so `import std:map` is refused at check time. The verbs are reachable only through
hand-built staged manifests fed directly to `materializeFragment`
(`tests/xuzz/vagent_executor_test.cpp:14945+`), which bypass `check()` entirely; every real source
path runs `compileArtifacts` → `check()` (`frontend.cpp:41`, via `staged_driver.cpp:21-38`
`addModule`), so no `.vagent` program can call them. Whether `std:map` is a dead lowering table, a
missing checker surface, or staged-pipeline-internal is undecided — and the three readings have
three different fixes. (b) A live method-surface drift feeds the silent-stub path Phase-1 item 1
targets: the checker admits `m.contains`/`m.has` (`checker.cpp:1650`), `opt.unwrap()`/`o.unwrap()`
(`checker.cpp:1670-1676`, ~1716-1720), and SafeNav forms `m?.get`/`opt?.unwrap`
(`checker.cpp:1686-1720`), but the compiler's `mapMethod` table has only `has`
(`compiler.cpp:481-490`) and its call arm requires a `Field` callee (`compiler.cpp:1781-1790`), so
`contains`, `unwrap`, and every SafeNav method call pass check, refuse at lowering, and land in
`emitDeclHead`'s stub (`decls.cpp:250-265`) — check-pass / lower-refuse contradictions of exactly
the `byte_at`/`pos` class Phase-1 item 3 exists to kill.

**Evidence:** doc §2.4D (~lines 103–108) names only `std:zigzag`; `grep std:map checker.cpp` returns
nothing; `compiler.cpp:343-352`, `435-441`; `materialize.cpp` k-tables; method cites above;
`frontend.cpp:41` vs `vagent_executor_test.cpp:14945+`.

**Fix:** Extend §2.4D (or add §2.4H) to catalog `std:map` explicitly and rule its status — recommend
documenting it as staged-pipeline-internal (checker whitelist stays closed; the module-call tables
are the staged front-end's surface) unless a `.vagent` consumer emerges, which is the same standard
Phase 3 applies to D4-lite. Add the `contains`/`unwrap`/SafeNav drift instances to Phase-1 item 3's
list (or item 1's stub-feeder list), and state that item 3's consistency test must diff the
module-call/`kBare`/`mapMethod` tables — not only the `std:zigzag` verb set — or the largest drift
farm stays unmeasured. Cost: doc edits plus one scope clause on the consistency test; refuses
leaving the single biggest checked-vs-lowerable gap uncatalogued while claiming the catalog is
verified.

## MINOR

### 1. (§2.4C ~line 91; §7.2 item 4 ~lines 279–282) "ZigzagError … zero doc presence" is false

**Problem:** The doc claims `ZigzagError` has "zero doc presence" and is "user-spellable with zero
doc presence." It is absent from the *user guide*, but it is named in the canonical spec —
`design/vagent-agent-language.md:2158` gives `promote`'s signature as
`Result<MicroVersion, ZigzagError>` — and
`design/vagent-metacircular-missing-features.md:147, 239-284` proposes `Result<_, ZigzagError>`
across the `zz.*` surface.

**Fix:** Reword to "absent from the user guide; named only in the spec's `promote` signature and the
metacircular-missing-features proposal." The underlying ruling — unspellable until `promote`'s
signature resolves — is unaffected. Cost: wording only.

### 2. (§2.4 catalog) `deferredMapValueCategory` carve-out is uncatalogued

**Problem:** `validateType` refuses `Map` value types `Agent`/`Space`/`Intention`/`Timer`/`Event`/
`Result` as deferred (`checker.cpp:835-849` definition, `887-897` Map arm), and list/map literal
inference enforces the same list (`checker.cpp:2783-2790`). It is deliberate (residency review), but
§2.4 does not catalog it — and it is exactly the adjudication point Phase-2 D3 needs, since
`Map<Str, Cell>` is the sanctioned heterogeneous-value map and every future value type must be added
to or exempted from this list.

**Fix:** Add a §2.4 item (or a clause under the opaque-type-tenants item) naming
`deferredMapValueCategory` and its two enforcement sites, and note Phase-2 must extend it explicitly
for `Cell`-valued maps. Cost: doc lines only; refuses discovering the restriction mid-D3-design.

### 3. (§7.2 Phase-1 item 10 ~line 296) `<range>` removal misses the `for`-in arm

**Problem:** Item 10 says remove the `scalarType` mapping and sentinel (`compiler.cpp:77`), but
`checker.cpp:~2991` `for`-in inference still special-cases `iterable.name == "<range>"`. Removing
the sentinel without that arm silently changes `for`-in typing.

**Fix:** Item 10 should name both sites — compiler `scalarType` and the checker `for`-in arm — or
state the sentinel stays until both are handled. Cost: one clause.

### 4. (§7.2 Phase-1 item 7 ~lines 289–291) `builtinTypes` fix must also cover the event-name guard

**Problem:** Item 7 extends the 15-name `builtinTypes` guard (`checker.cpp:3793-3799`) to all
scalar/builtin names, but the sibling guard for event names has the same hole: `event()`'s builtin
list carries 15 names including `EffectDone` (`checker.cpp:720-723`) while the declaration guard
omits it (~`checker.cpp:3803-3811`), so `event EffectDone` is declarable and collides exactly like
`record Cell`.

**Fix:** Item 7 should cover both guards — type names and event builtin names — or add a second
item; item 3's consistency test should diff them. Cost: item wording; refuses fixing half the shadow
hole.

### 5. (§7.2/§7.4) `let x: Opt<Int> = 1` promotion refusal has no ruling slot

**Problem:** `compatible()` admits `T → Opt<T>` (`checker.cpp:758-766`) and the user guide documents
the promotion (`docs/vagent-user-guide.md:328-331`), but the compiler `Let` arm runs `requireSame`
and refuses `Int` vs `Opt` (`compiler.cpp:1226-1231`) — a check-pass / compile-refuse contradiction
in the same class as `byte_at`, absent from Phase-1 (correctly, since whether bare-`T`-is-`Some(T)`
holds at runtime is unverified) and absent from §7.4 (incorrectly — it needs a ruling slot so
expected-type-propagation work does not assume `let`-promotion already functions).

**Fix:** Add a §7.4 question or Phase-2 coherence item: verify `Opt<T>`'s runtime representation
admits bare-`T` promotion at `let`/`return`/argument positions; if yes, relax `requireSame`; if no,
remove the `compatible()` lift and the guide's claim. Cost: one doc line now plus a bounded compiler
change later; refuses letting the coherence work build on an unverified assumption.

## Open-question rulings

**1. Spellable `Any`.** Keep `<any>` internal through Phase 2; do not introduce a spellable `Any`
yet. Both spellings are already unspellable in source — the parser rejects `<`, and `any` fails
`validateType` as an unknown type — so nothing is lost today; the wildcard's only sanctioned uses
are internal (`value_of` → `<any>`, `run`'s heterogeneous argument list, and the empty-literal
fallbacks `List<<any>>`/`Map<any,any>` around `checker.cpp:2755-2759`). Phase-1 item 6 must still
pick one internal spelling first, because `Type::operator==` is name-string equality (`ast.hpp:19`)
and the two current spellings are already nominally distinct types that `compatible()` treats
asymmetrically (only `"<any>"` wildcards, `checker.cpp:756`). If a spelling is ever added it must
alias that same sentinel — one name, documented boundaries — and it must be mirrorable by
`checker.vagent`, whose bare-name type tags cannot express `<any>` today (the G21 drift bound). A
spellable top type with no consumer is the accretion this review exists to cure; revisit only when
D4-lite or the type-as-data encoding creates one.

**2. `cast_cell<T>`.** Defer to Phase-2 design; if adopted, shape it `cast_cell<T>(c: Cell): Opt<T>`
over the closed `CellValue` member set (`Str`/`Int`/`Float`/`Bool`) plus `Cell` refs — `CellValue`
is a closed five-name union (`checker.cpp:~768-775`), so a "generic" cast has a five-name codomain,
not real parametricity. It must return `Opt`, never `#Fail` — the `int_of`/`follow` precedent
(`checker.cpp:~1241-1244`) reserves goal-directed failure for contract violations, and a failed
narrowing is ordinary data. It must enter signatures through the single-sourced table Phase-1 item 3
creates, or it becomes drift-site eight. Records and terms are cell-graph structures; their "cast"
is unmarshal/`marshalTermExpr` territory, not a scalar verb. Until a typed-read consumer exists,
`Opt`-returning `follow`-style verbs are sufficient.

**3. `Result`.** Restrict to host-internal signatures in Phase 1. `Result` is return-only
(`validateType`'s signature-result arm, `checker.cpp:~884-886`), uninhabited — no `Ok`/`Err`
constructor expressions exist, and `CtorPattern`'s fallthrough silently absorbs unknown constructor
names without binding children (`checker.cpp:~2278-2281`) — and never lowers (`scalarType` returns
`nullopt` on parameterized arguments). Its only user is `promote`, which Q8 redesigns to an `Opt`
return; after that, `Result` has zero users and should become unspellable like `ZigzagError`. Adding
`Ok`/`Err` ctor-patterns alone would recreate the construct/destructure asymmetry for a type nothing
can produce — the "Result mistake" in miniature. Full sum promotion is D4b, correctly gated on a
real consumer.

**4. Placement of `lowerable()`.** Checker-side predicate, single-sourced *with* `scalarType` — the
unified table Phase-1 item 3 mandates should generate both directions; two hand-maintained
definitions are how items 2–4 drifted in the first place. Expose it as mark/warn, not refuse:
check-but-can't-run is legal, it is the deliberate boundary between scalar fragments and the
spine/host-step regime. One caveat the doc must record: `scalarType` is head-only for parameterized
types (`compiler.cpp:~61-68`), so `Opt<CellValue>` or `List<Agent>` report lowerable while nested
arguments degrade at preflight (`value_or(Any)` paths around `compiler.cpp:749, 781, 830, 849`) —
`lowerable()` predicts fragment-head lowering, not full type fidelity, and the predicate must say so
or it lies. The spec-attribute alternative is rejected: N annotations duplicating one table is the
drift disease being cured.

**5. Type-as-data encoding.** Canonical cell schema — a `name` atom plus ordered argument children —
not `typeName()` strings. `parseTypeString` (`r1_ast.cpp:24-57`) mangles sentinels (`"<any>"`
round-trips to `Type{"",{any}}`, `"any"` to `Type{"any"}` which is *not* `"<any>"`), and
`<unknown>`/`<bottom>` have no spelling at all while inference mints them pervasively — a
self-hosted checker cannot be built on a representation that loses exactly the types inference
produces. The cell schema mirrors the R1 AST conventions (`+d.name`/`+d.grab`/`+d.step`), keeps
sentinels as opaque atoms, and round-trips losslessly. Cost is roughly one encoder/decoder pair
before Stage 6; the refused alternative (string reuse) is lossy precisely where it matters.

**6. `Opt` peeling.** Two deliberate rules — keep both and document the distinction. `for` refuses
`Opt` iterables outright (`checker.cpp:~2986-3000`, "for-in requires a list, map or range") because
none-semantics do not exist for iteration: skip-on-none is a silent bug and error-on-none is the
current behavior, so there is no third option to pick. `deliveryTarget` peels all `Opt` layers
(`checker.cpp:~796-813`) because an absent optional recipient legitimately means "deliver nowhere."
One rule cannot state `for`'s none-behavior without inventing semantics; two documented rules is the
honest encoding, and the doc's deliberate list already says this — the §8.7 line should name both
sites.

**7. Comparison operand typing.** Keep-and-document — rule the contested item *for* deliberate. The
VM emits `Bool` unconditionally (`vortex_vm.cpp:714-789`); the compiler deliberately mirrors
operand-yield (`compiler.cpp:~1106-1126`, with the MicroVersion→`Bool` exception); and the yield is
load-bearing: `condition()`'s `Bool` gate (`checker.cpp:~1899-1904`) refuses bare-`Bool` decl
conditions unless the expression is a comparison, so `where (a==b)&(c==d)` only typechecks via the
operand-typed `&`-result — `Bool`-ifying comparisons makes the gate fire on `&`-chains and breaks
the idiom. Refusing comparisons in value position is not cheaply implementable (`let`/`return`/call
arguments are pervasive, and the produced `Bool` is a perfectly good value), and changing inference
to `Bool` would force the `&`/`|` truth combinators to re-derive operand types anyway. The
declared-type-vs-produced-`Bool` leak is inherent to goal-directed truth-combinator typing; document
"comparison results are truth values" in §8.7 and, if desired later, lint operand-position leaks —
but the inference stays.

**8. `promote` coherent signature.** Adopt an `Opt`-return direction corrected to host truth:
`(Cell, Int) → Opt<MicroVersion>`, arity 2. The host already implements (root cellref, int64 budget)
→ version-or-none: the binding exports `{root, maxOps}` (`vortex_stdlib.cpp:~6726-6739`, impl
~3158-3169) and reads `args[1]` through integer extraction, so `Int` — not `Opt<Int>` — is the
honest budget type, with ≤0 meaning unbounded matching `toInt64(args[1])>0`. The `Opt` wrapper fixes
the third table error for free: all three lowering tables currently declare result `Cell`
(`compiler.cpp:359`, `compiler.cpp:447`, `materialize.cpp:536`) while the host returns
value-or-none. Reject the spec's `Result` (it needs D4 consumption to be inspectable — correctly
deferred — and the host returns *none*, not an error value, so `Result`'s error channel has no
producer) and reject my own Round-1 `(Cell, Int): MicroVersion` + `#Fail` (it converts routine
value-absence into goal backtracking — wrong for a checkpoint/promotion call inside plan bodies;
`#Fail` is for contract violations, not "no promotion possible"). If verification shows the host's
success value is not `MicroVersion`-representable, fall back to vortex-codebase's `Opt<Str>`
spelling — but prefer `MicroVersion`, the spec'd semantic, since `scalarType` already admits it.
Phase-1 cost: one checker signature row, three table arity/result edits, and spec + user-guide sync
(`vagent-agent-language.md:2158`; the `promote(image_root, none)` example at
`vagent-agent-language.md:~3510` must become an `Int` budget); the host op is unchanged.

The MAJOR is a catalog-completeness gap with a concrete fix scope, not a directional disagreement —
once §2.4D/§7.2 item 3 are extended as prescribed, this lane converges. Open-question rulings are
all decided above; none requires re-litigating a Refused disposition.

VERDICT: NOT CONVERGED\<|end_message|>\<|message_model|>read\<|content_invoke_tool_json|>{
