# Round 3 critique: SARL Expert (vagent-type-system-rationalization.md)

Paths below are relative to the repo root
(`/data/git/gleditor-restore/.worktrees/metacircular-compiler`). Tally: 0 BLOCKING, 0 MAJOR, 5
MINOR.

## Status of previous BLOCKING/MAJOR findings (Rounds 2+ only)

Round 2 had no BLOCKING/MAJOR; mapping my five MINORs to the revision (doc @ `bca1ad4b`):

- **MINOR-1 (`ZigzagError` "zero doc presence" false)**: RESOLVED — §2.4C now reads "designed-
  deferred, not undocumented" with spec §10.4 (`vagent-agent-language.md:2158`, verified:
  `def promote(root: Cell, budget: Opt<Int>): Result<MicroVersion, ZigzagError>`) and the P27
  `std:zigzag` `Result` proposal (`vagent-metacircular-missing-features.md:239-284`, verified).
  §7.2 item 5 and §7.4-Q3 carry the same reclassification consistently.
- **MINOR-2 (comparison evidence missed the compiler gate)**: RESOLVED — §2.4E rewritten:
  "`compiler.cpp:3274-3279` gates `copy(output, rightValue)` on the internal `matches` Bool temp —
  the VM's `Bool` output never reaches the surface value", matching `checker.cpp:2497-2512`
  (`return right`) and `compiler.cpp:1123-1125` (`type = … rightType`). Verified all three sites.
- **MINOR-3 (`<range>` vestige undercounted)**: RESOLVED — Phase-1 item 10 now names every site:
  `scalarType` (`compiler.cpp:77`), `resultType(Scalar::Range)` (`:108-109`), for-in's
  `iterable.name == "<range>"` arm (`checker.cpp:~2991`, verified), `compiler.cpp:613, 2719`.
- **MINOR-4 (D4b payloads-or-constants axis unstated)**: RESOLVED — Phase-3 D4b now says
  "payloads-or-constants decided at design time (the exact axis SARL harmony — faithfulness to
  the agent-language family's nominal model — turns on)".
- **MINOR-5 (`parseTypeString` round-trip domain unstated)**: RESOLVED and superseded — §7.4-Q5
  rules the canonical cell schema for Stage 6 on exactly the evidence I flagged: `"<any>"` →
  `Type{"",{any}}` and `(T1,T2)` unparseable verified in `r1_ast.cpp:24-57`; the doc adds the
  stronger point that inference-minted `<unknown>`/`<bottom>` make strings disqualifying, not
  merely incomplete. I concede the reversal (see Q5 ruling below).

## BLOCKING

None.

## MAJOR

None.

## MINOR

### 1. (§7.4 line 492) "all eight questions decided" — nine are listed

**Problem:** The §7.4 heading still says "(all eight questions decided; dispositions in
`r2-disposition.md`)" but the section now enumerates nine rulings — Q9 (`let`-promotion) was added
in Round 2 and `r2-disposition.md` §4's table correctly shows Q1–Q9.

**Evidence:** doc line 492 vs items 1–9 at lines 494–535; `r2-disposition.md:167,184`.

**Fix:** "all nine questions decided". Cosmetic, but this is the section implementers will treat
as the decision record.

### 2. (§2.4D line 139) "`mapMethod` table has only `has`" — it has five methods

**Problem:** The method-surface drift bullet says "the compiler's `mapMethod` table has only
`has`". The table actually carries five entries — `get`, `set`, `has`, `keys`, `len`.

**Evidence:** `compiler.cpp:482-489` (`kMethods` initializer) vs doc line 139 and the same claim
in `r2-disposition.md:91`. The operative claim survives: the checker admits `m.contains`,
`opt.unwrap()`, and SafeNav `m?.get`/`opt?.unwrap` (`checker.cpp:1650, 1670-1676, 1686-1720` —
verified) while `contains`/`unwrap` have no `mapMethod` row and the call arm requires a `Field`
callee on a map receiver (`compiler.cpp:1781-1790`, verified), so they still check-pass/
lower-refuse into `emitDeclHead`'s stub.

**Fix:** Reword to "`mapMethod` covers only `get`/`set`/`has`/`keys`/`len` — `contains`, `unwrap`
and the SafeNav forms the checker admits have no lowering". Phase-1 item 3's mandate to diff all
tables means an implementer would discover the real contents anyway; this is evidence precision,
not a wrong destination.

### 3. (§7.4-Q3 line 503 vs §7.2 item 5 line 340) "unspellable" vs "stay spellable per spec"

**Problem:** Q3 rules `Result` "becomes unspellable until P26/P27 land real `Result` consumers"
while Phase-1 item 5 rules the same tenants "stay spellable per spec". Read literally, "unspellable"
could mean removing `Result` from `validateType` — which would contradict item 5, the
designed-deferred classification, and the P27 surface the doc itself cites as the reason these
tenants exist.

**Evidence:** doc lines 340-342 vs 502-505. The operative directive is unambiguous — "restrict
`Result` to host-internal signatures" — and `signatureResult` (`checker.cpp:884-885`) is the
existing mechanism; "unspellable" is loose shorthand for "no spellable consumer/producers", not a
`validateType` rejection.

**Fix:** One clause in Q3: "the name stays valid in signature-result position for host builtins;
user `def`s may not declare or consume `Result` until P26/P27". Cost: four words. Refuses: nothing
— it only narrows an ambiguous verb.

### 4. (§2.4D lines 125-127) Hypertime drift lists only the `Opt`-direction mismatches

**Problem:** "Related drift in the same table family" names `parent`/`next`/`jump_ancestor`
(verified: checker non-`Opt` at `checker.cpp:1195-1197` vs compiler `Opt` at
`compiler.cpp:379-384`) and `parse` (checker `Opt` at `checker.cpp:1209-1210` vs compiler non-`Opt`
at `compiler.cpp:399`). The same tables carry additional **arity** drifts the bullet doesn't
mention: `branch` checker-2 (`checker.cpp:1200-1202`) vs compiler-3 (`compiler.cpp:387-388`),
`repoint_head` 1 vs 2 (`checker.cpp:1206-1207` vs `compiler.cpp:396-397`), `latest` 0 vs 1
(`checker.cpp:1203-1204` vs `compiler.cpp:391-392`), `path` 1 vs 2 (`checker.cpp:1186-1187` vs
`compiler.cpp:374-375`).

**Evidence:** citations above; Phase-1 item 3's consistency test ("diff **all** the tables") is
the right fix and will catch these — but §2.4D's "related drift" phrasing reads as exhaustive for
the hypertime family.

**Fix:** Append "plus arity mismatches on `branch`/`repoint_head`/`latest`/`path`" to the bullet,
or drop "related" for "further instances incl.". Gives the Phase-1 diff known initial failures
instead of discovering them cold. Same class as the already-catalogued `byte_at`/`pos` drift
(`checker.cpp:1128-1129` vs `compiler.cpp:1508-1516`; `checker.cpp:1169`).

### 5. (§7.4-Q8 line 525) "`zzPromote` discards the promote error" — there is no error to discard

**Problem:** The refusal rationale says the host "produces no `ZigzagError` value — `zzPromote`
discards the promote error". `zigzag::promote` returns `std::optional<Promoted>`
(`arena_manifold.hpp:955-957`); `VortexStdLib::zzPromote` maps `!promoted` to `std::nullopt`
(`vortex_stdlib.cpp:8025-8037`) — budget-exceeded, bad-root and no-store are conflated in one
`nullopt`, and no error value exists anywhere in the chain to "discard".

**Evidence:** `arena_manifold.hpp:306-310` (`struct Promoted` has `version`/`cells`/`arena`, no
error field), `vortex_stdlib.cpp:7992-8037`.

**Fix:** "the host produces no `ZigzagError` value — `zigzag::promote` reports failure only as
`nullopt`, so every failure mode would collapse to `Err` with no payload distinction". This also
makes the `Opt` choice sharper: under `Opt<MicroVersion>`, `?`→`#Fail` preserves the old
fail-the-goal discipline for callers who want it, and `??`/`!= none` gives value-or-default —
verified `#OPT_*` ops exist (`vortex_stdlib.cpp:3358-3378`).

**Related precision (same item):** the return path already conforms to `Opt` — `#ZZ_PROMOTE`'s
`return {}` on `!ver` (`vortex_stdlib.cpp:3166-3168`) is not goal failure: the VM's Nop arm
converts empty host-op outputs to `core_.noneCell()` (`vortex_vm.cpp:2284-2289`, "A host op that
produced no value is an `Opt` miss"). Phase-1 item 2's host-side work is therefore the `Opt<Int>`
*input* marshal (the `noneCell`-reads-as-`maxOps≈2.1e9` hazard the doc already names), not the
return encoding — worth one clause so the implementer doesn't go looking for a failure channel
that isn't there.

## Open-question rulings

**Q1 — Spellable `Any`: concur — keep `<any>` internal/unspellable.** The doc's §7.4-Q1 matches
my R2 ruling verbatim in substance. SARL harmony check: a spellable top type is the `Object`
status quo VAgent deliberately beat; `<any>` stays a bidirectional gradual wildcard confined to
`value_of`/`run`'s quarantined positions (`checker.cpp:1292, 1306` verified adjacent). The
single-sourced-spelling Phase-1 item correctly attacks the `any`/`<any>` duality
(`compiler.cpp:78` accepts both; `resultType` mints `Type{"any"}` at `:108-111`) without minting
a user-facing escape hatch.

**Q2 — `cast_cell<T>`: concur — defer to Phase-2 design evaluation.** The adopted shape
(`Opt<T>` return, never `#Fail`, closed codomain, single-sourced signature table) is exactly the
`int_of`/`follow` absence-as-data discipline. It stays gated: no consumer exists, and the
"five-name union" codomain (CellValue's four members `{Str,Int,Float,Bool}` — `system_docs.hpp:749`,
`vortex_core.hpp:30` — plus `Cell` refs per Phase-2's "member set plus `Cell` refs") is bounded
enough that the ad-hoc-polymorphism concern I raised in R2 stays theoretical until a real type
witness exists via the D3 cell schema.

**Q3 — `Result`: concur — restrict to host-internal signatures.** With Q8's `Opt` promote, `Result`
has zero producers, so deferring `Ok`/`Err` ctor-patterns is the coherent consequence — my R2
position (add the patterns now) was premised on `promote` keeping `Result`, which Q8 reversed.
"Patterns for an unproducible type recreate the construct/destructure asymmetry in miniature" is
the right call and preserves the nominal-model discipline: `Opt` already proves the
constructor-pattern machinery (`checker.cpp:2241-2280` verified — `Some` + record/event names
only, `Ok`/`Err` absent as claimed). See MINOR-3 for the "unspellable" wording.

**Q4 — `lowerable()`: concur — checker-side predicate single-sourced WITH `scalarType`.**
Lowerability is a property of the type, not the def; a per-signature attribute would duplicate
`scalarType`'s table — the exact drift class Phase-1 item 3 exists to kill (the builtin tables
have already diverged across ≥5 hand-maintained sites, all verified). The head-only caveat
(`Opt<CellValue>` reports lowerable while arguments degrade) is honest scoping, and mark/warn-not-
refuse correctly preserves the deliberate checked-vs-lowerable boundary (`compiler.cpp:200-205`
"outside the scalar lowering subset" verified).

**Q5 — Type-as-data: I concede — canonical cell schema is right; my R2 "strings first" was
under-scoped.** My R2 analysis weighed `typeName()`/`parseTypeString` round-tripping *signature*
types only. The doc's decisive evidence is that the in-language checker must also represent
*inferred* types, where `<unknown>`/`<bottom>` are minted pervasively (`checker.cpp:72-76` region,
`return unknown` arms throughout `infer`) — sentinels strings cannot round-trip at all, not merely
edge cases. A second encoding of the same concept is the `Option`/`Opt` dual-spelling lesson
applied correctly: one encoding per concept, and the cell schema (`name` atom + ordered arg
children on R1 `+d.*` conventions) is the one that carries the full `Type` tree including
sentinels. `resultIsRefTyped`'s string-matching (`meta.cpp:2054-2067`, verified) remains a debug
surface, which is all strings should be.

**Q6 — `Opt`-peeling: concur — two deliberate rules, documented.** `for` refusing `Opt`
(`checker.cpp:2986-3000` verified — `Opt<List<T>>` falls to `unknown`→refuse) vs `deliveryTarget`
peeling all layers (`checker.cpp:796-813` verified) are different domains; unifying them would
either hide absence at the most common iteration site or break `Opt<Agent>` parents — the designed
shape. One documented sentence in §8.2/§8.7, no semantic change. SARL-wise this is the nominal
model applied consistently: `Opt` is peeled exactly where absence is meaningful (delivery) and
nowhere it isn't (iteration).

**Q7 — Comparison operand typing: concur — keep-and-document; I withdraw nothing, the R2 evidence
fix landed correctly.** Verified the full chain: scalar comparisons emit
`gate(matches, copy(output, rightValue, continuation), cells_->fail)` (`compiler.cpp:3274-3279`),
`type = rightType` (`:1123-1125`), checker `return right` (`checker.cpp:2511`), spec'd at
`vagent-agent-language.md:865` and user guide:492-499. MV comparisons genuinely produce `Bool`
via `#HYPER_CMP` with no gate (`compiler.cpp:3263-3273` — verified the `hostCall`→`arithmetic`
path has no `gate(`), matching the checker's `named("Bool")` arm (`checker.cpp:2499-2501`). The
`condition()` Bool-gate idiom (`checker.cpp:1899-1904`) and the non-Bool condition channel
(`compiler.cpp:3385-3388`, verified — produced value discarded, success/failure drives `cut`)
are correctly cited as the reason "infer `Bool`"/"refuse in value position" both lose. The real
defects correctly moved to Phase-1 items 14-15 (MV gating verified: `boolGate` at
`compiler.cpp:654-658` excludes all comparisons; match guards use scalar `Lt` at
`compiler.cpp:3541-3550`; emitter `Bool` divergence verified at `inlang_emitter.cpp:181-202`,
`expr_emitter.vagent:245-256`, `materialize.cpp:215-220, 288-297`).

**Q8 — `promote` signature: I concede — `Opt<MicroVersion>` is correct, and my R2 objection was
premised on a misreading I should correct explicitly.** In R2 I argued the host "fails the goal
(`return {}` on `nullopt`) rather than producing `none`". That was wrong: `return {}` from a `#`-
host-op dispatch is the designed Opt-miss channel — `vortex_vm.cpp:2284-2289` converts empty
outputs to `core_.noneCell()` so "`?`/`??`/`is_some` have a defined payload to test". `#ZZ_PROMOTE`
already returns version-string-or-none at the VM boundary; `MicroversionId::str()` output is
exactly what every `#HYPER_*` op emits for MicroVersion values (`vortex_stdlib.cpp:8037`,
`tryParseMv`'s "op outputs already return bare str()" comment at `:8241-8252`). So `Opt<
MicroVersion>` is payload-exact *and* behavior-exact, `std:hypertime` verbs stay applicable
(`parent`/`next`/`to_str` take the unwrapped `MicroVersion`), and `Opt` supplies both failure
disciplines. The spec-side costs I raised are handled: spec §10.4, the user guide (incl. the
verified stale four-arg `promote(store, parent, arena, root)` at `docs/vagent-user-guide.md:1884`),
and the `Ok(?ver)` examples (`vagent-agent-language.md:3510,3523` — verified) all amend in the
same Phase-1 change, so no lasting spec/code divergence. P27's "`promote` … returning typed
`Result`" direction is superseded by an explicit recorded refusal — the honest reading, since
`zigzag::promote` yields `optional<Promoted>` with no error value (MINOR-5). SARL harmony holds:
`Opt` is the nominal absence type; nothing about the choice leaks heterogeneity or weakens the
sentinels-banished discipline.

**Q9 — `let`-promotion: concur — verify before assuming.** The check-pass/compile-refuse class is
real and correctly scoped: `compatible()` admits `T → Opt<T>` (the `Opt` arm in `compatible()`,
`checker.cpp:754-788` region) and the guide documents it (`docs/vagent-user-guide.md:328-331`,
verified — `var current_target: Opt<Str> := "base_station" // Promotes to Some(...)`), while the
compiler's annotated-let path `requireSame`s (`compiler.cpp:1226-1231`, verified). Whether
`Opt<T>`'s runtime rep admits bare-`T` promotion is a representation question only the Phase-1
verification can answer; ruling "relax `requireSame` or remove the lift + guide claim" covers both
branches without presuming the answer.

VERDICT: CONVERGED

______________________________________________________________________

### Domain summary for the orchestrator

All five R2 MINORs landed; every spot-checked citation in the revised §2.4/§7.2/§7.4 verified
against code (promote triple-table + host, comparison gate chain, `CtorPattern` surface,
`record Result` shadow + its pin, both shadow-guard holes incl. the `EffectDone` asymmetry,
`deferredMapValueCategory`, `std:map` zero-checker + staged-manifest reachability, 16-vs-9
`std:zigzag` asymmetry, hypertime `Opt` drift, all `<range>` sites, `parseTypeString` defects,
24-vs-29 reserved names, ground-term marshal boundary, `resultIsRefTyped`/`resultCell` channel,
`emitDeclHead` stub audit, `frontend.cpp:41`→`check()` path, and every spec/guide citation).
SARL invariants intact: metamodel decls never types (§2.2 + §7.3), nominal model preserved
(invariance + value covariance kept; D4b `enum` is a *type* decl with the payload axis explicitly
deferred), actor isolation untouched (Spool-Mesh refs-never-cross restated in Phase 2),
goal-directed `#Fail` unwrap semantics preserved (`?` stays `Opt`-only; `Opt` supplies both
failure disciplines for the new `promote`). The two rulings that reversed my R2 positions — Q5
(cell schema over strings) and Q8 (`Opt<MicroVersion>` over spec's `Result`) — are both correct on
better evidence than I credited; I concede both explicitly above, including the correction that
`return {}` is the VM's none-cell channel, not goal failure. Five MINORs recorded, all wording/
evidence-precision class; none blocks implementation.
