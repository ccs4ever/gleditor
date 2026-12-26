# Round 2 critique: SARL Expert (vagent-type-system-rationalization.md)

Paths below are relative to the repo root
(`/data/git/gleditor-restore/.worktrees/metacircular-compiler`). Tally: 0 BLOCKING, 0 MAJOR, 5
MINOR.

## Status of previous BLOCKING/MAJOR findings (Rounds 2+ only)

Round 1 was free-form (no numbered findings); mapping my recommendations to §7 dispositions:

- **D2 wholesale + D3-as-formalization + reject D4-as-drafted/D5**: RESOLVED — §7.2 Phase 1–3 (lines
  254–376) adopt exactly this shape; D5 rejected unanimously.
- **Opaque-type tenants (`ZigzagError` unspellable until `promote` resolves; `CellValue` documented
  or folded into an enum story)**: RESOLVED — Phase-1 item 4 (lines 278–282).
- **No-spellable-`any`/`Object`/union invariant**: PARTLY — correctly demoted from invariant to
  §7.4-Q1 for a deliberate ruling; ruled below (keep `<any>` internal).
- **`checker.vagent` admit-anything `Cell` arm as the canary**: RESOLVED — Phase-1 item 8 (lines
  292–295) plus the §7.3 mirrorability invariant (line 384).
- **`Opt`-peeling rule + operator-result-type documentation**: RESOLVED as dispositions — Phase-1
  "Deliberate — document, don't change" (lines 311–318) and §7.4-Q6; the actual §8.7/§8.2 spec edits
  remain implementation work, correctly out of this document's scope.

## BLOCKING

None.

## MAJOR

None.

## MINOR

### 1. (§2.4C line 91, §7.2 item 4 line 279) "ZigzagError … zero doc presence" is false

**Problem:** The catalog claims `ZigzagError` has "zero doc presence". It is absent from the user
guide (`docs/vagent-user-guide.md` — true), but it is the spec'd error parameter of `promote` at
`design/vagent-agent-language.md:2158` and the proposed error type for the *entire* `std:zigzag`
surface in `design/vagent-metacircular-missing-features.md:239-271` (`Result<Str, ZigzagError>`,
`Err(ZigzagError:InvalidCell)`, etc.).

**Evidence:** doc lines 91–92 and 279–280 vs `vagent-agent-language.md:2158` and
`vagent-metacircular-missing-features.md:239-284`.

**Fix:** Reword to "absent from the user guide; spec'd only as `promote`'s error parameter and
proposed for the wider `std:zigzag` surface". The Phase-1 action (unspellable until Q8 resolves) is
unchanged — but the corrected fact matters for the §7.4-Q8 ruling below, where it strengthens the
spec-signature candidate.

### 2. (§2.4E lines 113–117, §7.4-Q7 lines 399–403) Comparison evidence misses the compiler gate

**Problem:** The contested note says "the VM emits `Bool` unconditionally (`vortex_vm.cpp:714-789`),
so the declared type is never validated against the produced value." True at the opcode level, but
incomplete: the compiler wraps the Bool in a gate that yields the right operand —
`gate(matches, copy(output, rightValue, continuation), cells_->fail)` at `compiler.cpp:3275-3279`.
The produced value IS `rightValue`; the declared `rightType` is validated by construction.

**Evidence:** `compiler.cpp:3275-3279` (emission), `compiler.cpp:1123-1125` (`type = rightType`),
`checker.cpp:2512` (`return right`), `vortex_vm.cpp:714-789` (opcode emits C++ `bool` — internal
signal only).

**Fix:** Amend the §2.4E contested note (and Q7's framing) to cite the gate-and-yield lowering; the
"never validated" claim should read "no runtime type check — the value is constructed to have the
declared type". Ruled below: keep-and-document.

### 3. (§2.4C lines 87–88, Phase-1 `<range>` item lines 296–297) Vestige undercounts sites

**Problem:** The fix item names only "the `scalarType` mapping and sentinel", but the dead chain is
wider: `checker.cpp:2991` (`for` inference still has an `iterable.name == "<range>"` arm),
`compiler.cpp:108-109` (`resultType(Scalar::Range)`), and the `Scalar::Range` emission arms at
`compiler.cpp:613` and `compiler.cpp:2719`. Nothing produces a `<range>` `Type` anymore —
`ExprKind::Range` infers `list(Int)` (`checker.cpp:2547-2557`, comment: "the `<range>` pseudo-type
is gone").

**Evidence:** `checker.cpp:2547-2557, 2991`; `compiler.cpp:77, 108-109, 613, 2719`.

**Fix:** Extend the Phase-1 item to "remove the `<range>` type name, `Scalar::Range`, and every arm
that matches it (`scalarType`, `resultType`, `checker.cpp:2991`, `compiler.cpp:613, 2719`) — or
document why each stays." A partial removal leaves dead-but-compiled arms, the same accretion
pattern the item exists to end.

### 4. (§7.2 Phase 3, D4b lines 373–376) "Non-parametric closed enums" doesn't say payloads-or-not

**Problem:** D4b is ambiguous on exactly the axis Round 1 adjudicated: SARL's own `enum` is
constants-only (no methods, no attributes — SARL Language Reference, Enumeration), while "rust-lite"
reads as payload-carrying constructors (`enum E { A(Int), B }`). "Non-parametric" excludes
`enum E<T>` but says nothing about `A(T)` payloads.

**Evidence:** doc line 373 vs r1-sarl-expert.md "if an `enum` decl is ever added it should be
SARL-shaped: constants only"; the skill notes VAgent has "no `union`/`enum`/`type` decl keywords"
(`.claude/skills/vagent-expert/SKILL.md`).

**Fix:** One clause — e.g. "constants-only (`enum Color { Red, Green }`, SARL-shaped)" or
"constructors may carry payloads (rust-shaped)". Since the item is gated on a real consumer, this is
a wording fix now, not a design commitment; but the payload question IS the SARL-harmony decision,
so it should be written down before Phase 3 rather than discovered during it.

### 5. (§7.2 type-as-data lines 336–340) `parseTypeString` round-trips only user-writable types

**Problem:** The option "bless `typeName()` strings round-tripped through `parseTypeString`"
(`r1_ast.cpp:24-57`) is sound for signatures but has an unstated domain limit: sentinel spellings
(`<any>`, `<bottom>`, `<none>`, `<range>`) do not round-trip — `parseTypeString("<any>")` falls
through to a bare-name `Type` with a garbage argument list — and the surface `(T1, T2)` tuple
spelling is not parsed either (harmless: `typeName()` renders `Tuple` as `Tuple<T1, T2>`,
`ast.hpp:22-36`, so it never appears in the encoding).

**Evidence:** `r1_ast.cpp:24-57` (handles `()`, `[T]`, `Name<args>`, bare names only);
`ast.hpp:22-36`; sentinels minted at `checker.cpp:72-76`.

**Fix:** State the domain in the option — "round-trips every type expressible in source; internal
sentinels are out of domain by construction (they cannot appear in signatures)". Ruled below:
strings-first is still the right choice; the caveat just needs to be written.

## Open-question rulings

**Q1 — Spellable `Any`: keep `<any>` internal and unwritable.** SARL's `Object` is the cautionary
tale this design already beat: a spellable top type makes heterogeneity ambient — every value
silently fits and failure surfaces far from the cause (Java's `ClassCastException`). VAgent's
discipline is the opposite and worth defending: heterogeneity is *paid for with a name* — opt-in
`Cell` construction (`zz.make_cell`, `cells"…"`, record/term literals, the single
`std:meta make_cell(any)` valve at `checker.cpp:1306`), `run`'s arg list as the one quarantined
heterogeneous position, and `value_of`'s `<any>` result (`checker.cpp:1292`) that cannot be written
back into typed code. A spellable `Any` would be julia's bidirectional gradual wildcard, but VAgent
has no runtime type tags to check against — the promise would be unkeepable — and VQL's `T|U`/`Any`
is a deliberate non-port (`.claude/skills/vagent-expert/SKILL.md`: "VQL *does* have `T | U` unions
and `Any` — VAgent deliberately does not"). What Phase 1 should finish instead is the *internal*
unification the doc already mandates: one sentinel spelling (`<any>`), dropping the compiler's bare
`any` arms (`compiler.cpp:78`, `resultType` mints at `compiler.cpp:99-111`) so `Type::operator==`
name-equality stops distinguishing twins. Cost: the staged checker mirrors one more sentinel name —
trivial, it is a `Type{name}` string like every other. Refused: `Any` as alias,
`Object`/`dynamic`/`union` spellings — each is the SARL/Java status quo VAgent improved on, and the
`Option`/`Opt` dual-spelling bug (`checker.cpp:26-28` vs `compiler.cpp:64`) is the standing
precedent for what accreted spellings cost.

**Q2 — `cast_cell<T>`: right shape, wrong mechanism, defer.** The Opt-returning checked-narrowing
instinct is exactly the `follow`/`int_of`/`link_of`/`grab_of` family discipline — absence typed as
`none`, never a thrown cast — and `value_of(Cell)→<any>` (`checker.cpp:1292`) is the unchecked
direction it would discipline. But as proposed it has three problems: (a) `cast_cell<T>` would be
the language's only ad-hoc-polymorphic builtin — VAgent has no user generics and no type-application
syntax, so `T` at the call site is new machinery, not a signature-table row; (b) "cell has type T"
is only statable once D3's cell schema gives payloads a checkable type witness — a Cell's content is
text/value/links, and whether it *encodes* a `List<Int>` is a graph-shape question the schema must
define first; (c) the scalar cases are already covered by `int_of`/`text_of`/`follow` — the marginal
value is compound T, which is precisely what (b) blocks. Ruling: do not add it in Phase 1 or as a
bare Phase-2 item; revisit only if the D3 schema yields a type witness AND a consumer emerges. If it
lands, the signature must be `cast_cell<T>(c: Cell): Opt<T>` — explicit, Opt-returning, never
implicit — and must refuse `Cell` and `<any>` targets (no Cell→Cell "cast", no narrowing into the
wildcard), preserving both the Cell opt-in and `<any>`-unwritable invariants.

**Q3 — `Result`: restrict to signature returns + add `Ok`/`Err` ctor-patterns.** This is the doc's
own Phase-1 item-11 first option and the SARL-consistent minimal step: `Opt` already proves the
shape — `Some`/`none` ctor-patterns with real exhaustiveness (`checker.cpp:2853-2872`) — and the
spec's only `Result` uses are signature returns consumed by patterns:
`let Ok(?ver) := promote(image_root, none) else {…}` (`vagent-agent-language.md:3510`) and
`let Ok(?src) := read_file(…)` (3523). Those examples need *destructuring*, not construction or
value-position storage — so extending `CtorPattern`/`checkPattern` (`checker.cpp:2241-2280`, which
today knows only `Some` + record/event names) with `Ok`/`Err` arms plus exhaustiveness makes
`promote`/ `read_file` inspectable without accreting a general enum. Keep `Result`
signature-return-only (the `signatureResult` flag, `checker.cpp:884-885`; `deferredMapValueCategory`
already refuses it in map values, `checker.cpp:892-898`) — the perimeter is already drawn. `?`/`!`
unwrap stays `Opt`-only → `#Fail`/`ContractViolation` (invariant); `Result` is consumed through
match/let-else patterns only. Full D4b promotion (user-constructed `Ok`/`Err` expressions, `Result`
in lets/params/fields) waits for a consumer — and if it lands, `Result` should be *reimplemented as*
whatever sum machinery wins, not coexist with it.

**Q4 — `lowerable()`: checker-side predicate, not a signature attribute.** Lowerability is a
property of the *type*, not the def — `Result<MicroVersion, ZigzagError>` refuses at lowering
wherever it appears (`scalarType` → `nullopt`, `compiler.cpp:57-80`), so a per-signature mark would
be hand-maintained metadata duplicating `scalarType`'s table — the exact drift class Phase-1 item 3
exists to kill (builtin signatures are already hand-duplicated across ≥5 sites and have diverged:
`byte_at`, `pos`, `promote`, `Option`). The predicate must be single-sourced: derived from
`scalarType` or diff-tested against it, the same discipline the doc proposes for the builtin table.
A spec attribute also cannot express the deliberate/debt split the doc names — the deliberate
boundary is "scalar fragments can't carry agent-runtime handles" (types describe cell structures;
`scalarType` is the fragment subset), while the debt is the accreted tenants Phase-1 removes; a
predicate encodes the boundary as a function, an attribute would encode it as N annotations to keep
in sync. It belongs in the checker API so `vagent check` and the staged pipeline can query "checked
but can't run" *before* lowering — and it must be mirrorable: `checker.vagent` implements the same
predicate over type-name strings once Q5 lands, another reason it cannot be a C++-only attribute.

**Q5 — type-as-data: `typeName()` strings first; cell schema refused for now.** The string encoding
is already the de-facto convention: `MetaRuntime::signatureOf` carries `sig.resultType` as text and
`resultIsRefTyped` (`meta.cpp:2054-2067`) string-matches it (`starts_with("Opt<")`, scalar-name
lists); `parser.vagent sig_scan` joins signature type expressions into `sig` record text as plain
source; and `parseTypeString` (`r1_ast.cpp:24-57`) already round-trips everything `typeName()` emits
for user-writable types — `()`, `[T]`→`List`, `Name<args>` including `Tuple<…>` (`typeName` renders
`Tuple` as `Tuple<T1, T2>`, `ast.hpp:22-36`, so the `(T1,T2)` surface spelling never appears in the
encoding). Two domain limits to write down (MINOR-5): sentinels (`<any>`, `<bottom>`, `<none>`,
`<range>`) do NOT round-trip, and they must never need to — they cannot appear in user signatures;
and diagnostics needing source spans should keep reading the raw `sig` text rather than re-deriving
positions from the encoding. A canonical cell schema (`name` + `args` children) is a *second*
encoding of the same concept — the `Option`/`Opt` dual-spelling lesson says one encoding per
concept; adopt it only if strings prove insufficient for the staged checker. Cost of strings: O(n)
re-parse per signature — trivial at signature sizes.

**Q6 — `for`/`deliveryTarget` `Opt`-peeling: two deliberate rules, documented.** These are different
domains and unifying them would break one side: iteration is strict — `for x in optList` should fail
loudly (unwrap first with `opt?`, the idiomatic path) rather than silently iterate nothing; delivery
is lenient — `parent: Opt<Agent>` is a first-class binding and `tell parent …` must
deliver-or-absent without forcing every send site through `?`. The checker already implements
exactly this split: `for` requires bare `List`/`Map`/range and refuses `Opt<List<T>>` outright
(`checker.cpp:2986-3027` — the element falls to `unknown` → refuse), while `deliveryTarget` peels
*all* `Opt` layers then defers to `compatible()` (`checker.cpp:796-813`). The rule to write down is
one sentence — "`Opt` is peeled at delivery boundaries, never at iteration; iterate an `Opt` by
unwrapping explicitly first" — in §8.2/§8.7, not a semantic change. Refused: making `for` peel
(hides absence at the most common iteration site) or making delivery strict (breaks `Opt<Agent>`
parents, the designed shape).

**Q7 — comparison operand typing: keep-and-document; the contested "bug" evidence is incomplete.**
The doc's §2.4E note — "the VM emits `Bool` unconditionally (`vortex_vm.cpp:714-789`), so the
declared type is never validated" — is true at the opcode level but misses the compiler wrapper:
scalar comparisons lower to `matches = left OP right` (a Bool) feeding
`gate(matches, copy(output, rightValue, continuation), cells_->fail)` (`compiler.cpp:3275-3279`) —
on success the produced value IS `rightValue`, the right operand's value, exactly what the checker
declares (`return right`, `checker.cpp:2512`; `type = rightType`, `compiler.cpp:1123-1125`). The VM
Bool is an internal gate signal never exposed as the expression's value, so the declared type *is*
validated — by construction, not by a runtime check. This is spec'd goal-directed semantics
(§8.2:1332 "`a < b` produces `b` or fails"; user guide:492-494 "A comparison succeeds with its right
operand… it does not convert the expression's value to a Boolean"), an §7.3 invariant, and condition
positions already handle it correctly (non-Bool-typed comparisons take the success/failure channel
with the yielded value discarded — `compiler.cpp:3385-3388`). Ruling: keep right-operand typing and
write the §8.7 line the doc already schedules; refuse both alternatives — "refuse comparisons in
value position" breaks the spec's core idiom and goal-directed truth, and "infer `Bool`" would
mis-type what the program actually produces (the RHS value). MicroVersion comparisons stay `Bool`
via `#HYPER_CMP` (`compiler.cpp:3263-3273`) — the one documented exception, already correct.

**Q8 — `promote` signature: keep the spec's `(Cell, Opt<Int>) → Result<MicroVersion, ZigzagError>`;
fix lowering to match.** First, a correction that strengthens the spec side: `ZigzagError` is not
"zero doc presence" (MINOR-1) — it is the spec'd error parameter at `vagent-agent-language.md:2158`
and the proposed error type for the whole `std:zigzag` surface in
`vagent-metacircular-missing-features.md:239-271`; absent only from the *user guide*. The spec
signature is also the only candidate consistent with the spec's own usage —
`let Ok(?ver) := promote(image_root, none) else {…}` (3510) consumes a `Result` by pattern, which
neither `Opt<Str>` nor `MicroVersion`+#Fail can express — and with P27's stated direction
("`promote` … returning typed `Result`", `vagent-agent-language.md:2365`) and the sentinel-free API
principle (3670: "APIs use nominal `Opt<T>` … and typed `Result<T, E>`"). The alternatives lose real
information: `Opt<Str>` demotes the version to untyped "@…" text (MicroVersion's runtime repr, but
without the nominal type — ordered comparison and `spawn image(@v)` need it) and mis-models failure,
since the host *fails the goal* (`return {}` on `nullopt`, `vortex_stdlib.cpp:3166-3168`) rather
than producing `none`; `(Cell, Int): MicroVersion`+#Fail contradicts P27 and the spec examples, and
an `Int` budget reintroduces a 0-means-unbounded sentinel convention `Opt<Int>` exists to banish.
Phase-1 implementation, in order: (a) land item 11's `Ok`/`Err` ctor-patterns FIRST or together —
without consumption the `Result` is uninspectable; (b) align the compiler table to arity 2 and
reported result `Result<MicroVersion, ZigzagError>` (`compiler.cpp:359` and the bare `promote` row
at `compiler.cpp:447` — pick ONE module spelling while there, per §2.4D's triple-spelling note); (c)
marshal `Opt<Int>` → (absent|int64) at the `#ZZ_PROMOTE` boundary — the host reads
`toInt64(args[1])` (`vortex_stdlib.cpp:3163-3165`) and an `Opt` cell payload is not an int64, so
even a corrected 2-arity call would silently drop the budget; (d) the host keeps returning
version-str-or-fail until `Result` has a runtime encoding (D4-lite scope) — the let-else `else` arm
already does the right thing on `#Fail`. If item 11 instead chooses "restrict `Result` to
host-internal signatures", the signature stands but stays uninspectable — Q8's answer then
effectively defers consumption to D4-lite; either way the *declared* contract should be the spec's.
Once Q8 lands, the Phase-1 "unspellable" interim for `ZigzagError` lifts: it becomes
documented-by-signature, and the missing-features proposal gives it a designed future.

VERDICT: CONVERGED

______________________________________________________________________

### Domain summary for the orchestrator

D2→D3→D4-lite preserves SARL harmony: D2's items all enforce one-name-per-type and
single-source-of-truth (the Java/SARL nominal discipline); D3 formalizes `Cell` as the opt-in
heterogeneity boundary — the honest `Object` analog — with construction discipline written as
prohibitions; D4-lite is gated on a consumer and D4b needs only the payload clarification (MINOR-4).
No metamodel decl (`agent`/`capacity`/`skill`/`behavior`/`predicate`/`question`) leaks into the type
system anywhere in the document — §2.2 states the record/event-only rule, §7.3 makes it an
invariant, and D4b's `enum` is a *type* decl, not a metamodel one. All eight §7.4 questions ruled
above; the two contested items (Q7, Q8) resolve in favor of the spec'd, goal-directed readings with
`file:line` evidence. </content> </invoke>
