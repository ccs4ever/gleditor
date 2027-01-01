# Round 2 critique: VAgent Expert (vagent-type-system-rationalization.md)

Paths below are relative to the repo root. Tally: 1 BLOCKING, 1 MAJOR, 5 MINOR.

## Status of previous BLOCKING/MAJOR findings

Round 1 ran free-form (no severity-tagged findings to re-check). Disposition-landing verification
against `r1-disposition.md` §2.2/§3: every vagent-expert recommendation landed in doc §7 — `promote`
uncallable→Phase-1 item 2 (correctly expanded: "NOT fixable by table-edit alone", host impl
`Str`-or-none verified at `vortex_stdlib.cpp:3159-3169`, `zzPromote`→`version.str()` at
`vortex_stdlib.cpp:8037`, 2 inputs bound at `:6727-6738`); `Option` alias→item 5; `checker.vagent`
drift→item 8; `<range>`→item 9; `any`/`<any>`→item 6; `spawn`/`adopt` stale comment→item 10
(verified `checker.cpp:303-307`); `Result` no-consumption→item 11 (verified `CtorPattern` knows only
`Some` + record/event names, `checker.cpp:2241-2280`); constructor expressions→item 12 (verified
`Some(3)` appears only in pattern positions in tests); type-as-data→§7.2 bullet + §7.4-Q5;
Opt-peeling and `m[k]` asymmetry→"Deliberate — document" + §7.4-Q6. **Two gaps:** the `builtinTypes`
item dropped my explicit `Result`-shadow carve-out (now MAJOR-1), and the comparison-typing
"contested" framing imported a false code claim from vortex-codebase (now BLOCKING-1).

## BLOCKING

### 1. (§2.4E, §7.4-Q7) "VM emits Bool → never validated" is false

Full title: The contested comparison-typing claim misreads the lowering — the produced value IS the
right operand, so no validation gap exists

**Problem:** §2.4E asserts comparisons yield the right operand's type per the checker, "Contested:
the VM emits `Bool` unconditionally (`vortex_vm.cpp:714-789`), so the declared type is never
validated against the produced value", and §7.4-Q7 repeats the premise while asking Round 2 to rule
keep-vs-refuse-vs-change. The inference is false: the Eq/Lt opcodes do emit Bool, but that Bool is
an internal gate input, never the comparison expression's value. The canonical lowering discards it
and yields `rightValue` — exactly the type the checker declares. There is no declared-vs-produced
mismatch to contest; the "bug" vortex-codebase hypothesized does not exist in `compiler.cpp`.

**Evidence:** `compiler.cpp:3274-3280` — a scalar comparison emits

```cpp
arithmetic(operation(op), leftValue, rightValue, matches,
           gate(matches, copy(output, rightValue, continuation), cells_->fail))
```

`matches` receives the Eq-Bool, `gate` (`compiler.cpp:2526-2532`, a `Branch` op) copies `rightValue`
to `output` on match and `#Fail`s otherwise. The expression's produced value is `rightValue`, typed
as the right operand — matching `checker.cpp:2512` (`return right`). MicroVersion comparisons
produce Bool on both sides (`compiler.cpp:3263-3273`; `checker.cpp:2498-2500`
`return named("Bool")`). `&`→right (`compiler.cpp:3174-3189`; `checker.cpp:2496`), `|`→left-anchored
(`compiler.cpp:3117-3142`; `checker.cpp:2484-2492` with `expectType(right, left)` keeping the
produced value inside the declared type). Conditions test success, not value truthiness
(`compiler.cpp:3381-3388`; `checker.cpp:1888-1906` `condition()` exempts comparisons from the
`== true` rule; match guards consume the Eq-Bool as a pure test at `compiler.cpp:3541-3549`, typed
`Scalar::Bool` at `:1324`). The behavior is spec'd: user guide `docs/vagent-user-guide.md:492-494`
("a comparison succeeds with its right operand"), spec `design/vagent-agent-language.md:865-866`
("`<=` yields the right operand's value, not a Bool"),
`design/vagent-language-harmonization.md:600`.

The real divergence runs the other way and goes unrecorded: the **in-language emitters** produce
Bool where the checker declares right-operand typing — `inlang_emitter.cpp:181-202` maps `==`→`Eq`,
`&`→`And`, `|`→`Or` raw ops (pinned: `tests/xuzz/vagent_emitter_test.cpp:100-105` expects `a > b` →
`std::get<bool>`), `stdlib/expr_emitter.vagent:245-256` maps `==`→`"Eq"` etc., and
`materialize.cpp:215-220` (`binaryOpcode`) plus the `emitBinary` tail (`materialize.cpp:288-297`)
emit the raw opcode result — Bool — as the expression value. That is an emitter-fidelity gap (a G21
instance), to be fixed in the emitters — not evidence against the checker's typing.

**Fix:** Rewrite §2.4E's parenthetical and §7.4-Q7 to state the truth: "the canonical lowering
yields the right operand's value (`compiler.cpp:3274-3280`), so declared type = produced type; the
in-language emitters (`inlang_emitter.cpp`, `expr_emitter.vagent`, `materialize.cpp`) currently
lower comparisons to Bool-valued ops — an emitter-fidelity gap to close under the self-hosting
mirrorability bound, not a checker bug." Q7's ruling then becomes keep-and-document (my ruling
below). Cost: two paragraph edits plus one new carve-out line for the emitter divergence; refuses: a
semantics change that would contradict spec'd goal-directed typing (§7.3 invariant) and break the
correct canonical lowering.

## MAJOR

### 1. (§7.2 Phase-1 item 7, lines 289-291) `builtinTypes` extension must carve out `Result`

Full title: Extending the shadow guard to "all scalar/builtin names" breaks the deliberate, tested
`record Result` shadow

**Problem:** The phase item says "extend the 15-name guard (`checker.cpp:3793-3799`) to all
scalar/builtin names". `Result` is a builtin type constructor, so a literal reading bans
`record Result {…}` — but that shadow is deliberate and pinned: `checker.cpp:860-863` ("A user
declaration shadows the builtin Result generic the way it shadows Event"), tested at
`tests/xuzz/vagent_checker_test.cpp:1964-1972` ("A user declaration named Result shadows the builtin
generic and stays an ordinary value type"), and documented as current behavior in the doc's own
§2.4B ("a user `record Result` may shadow the builtin", lines 80-81). A Phase-1 fix implemented
without the carve-out introduces incoherence with both the test suite and the catalog.

**Evidence:** `checker.cpp:3793-3799` (the 15-name guard), `checker.cpp:853-873` (`scalars` set +
`builtinResult` path), `checker.cpp:860-863` (deliberate-shadow comment),
`vagent_checker_test.cpp:1964-1972` (pinning test), doc §2.4B vs §7.2-item-7 internal tension.

**Fix:** Append to item 7: "…to all scalar/builtin names **except `Result`, whose user-shadow is
deliberate (`checker.cpp:860-863`, pinned by `vagent_checker_test.cpp:1964-1972`); decide `Option`
and `Tuple` explicitly — `Option`'s status depends on item 5's alias decision, `Tuple` is a
parameterized head like `List`/`Map`/`Opt`**." Cost: one clause; refuses: silently breaking a tested
deliberate feature or leaving the exception to implementer guessing. (Interaction worth noting:
after item 5 removes `"Option"` from `isOptType`, `Option<…>` stops being a builtin type entirely,
so `record Option`/`Option<T>` handling changes — the two items should be specced together.)

## MINOR

1. **§1 line 22** — "no typed way to say 'a tree of nodes'" overstates: `Cell`/`List<Cell>` already
   express and lower heterogeneous trees (the verified findings verdict); the blocker was per-node
   `zz.*` construction cost and the `asString` decode, not absence of a type. "No *cheap/ergonomic*
   typed way" is accurate.
1. **§2.4G lines 149-150** — the "ground-terms only (literals with no identifier/expression
   children)" gloss is imprecise: `marshalTermExpr` recurses `Record`/`Term` children
   (`marshal.hpp:94-117`), so nested terms are allowed; the real boundary is no resolver
   (identifiers refused) plus the kind whitelist (List/Tuple/Map/Cells/Code/binary →
   `std::unexpected`).
1. **§7.2 item 6, line 286** — "`Type::operator==` is name-string equality" understates: the
   defaulted `operator==` (`ast.hpp:19`) is deep structural equality over `{name, arguments[]}`;
   leaf names compare as strings but arguments are compared too (`List<Int>` ≠ `List<Str>`). The
   `any`/`<any>` asymmetry point stands.
1. **Undefined review-local terms** — "G21" (lines 339, 384), "SARL" (line 316; referent is spec
   §8.10), "Stage 6" (lines 296, 337, 396; metacircular stage numbering lives in
   `vagent-metacircular-compiler*.md`), and the "⊋" notation (line 279) are used without local
   glosses; one-line definitions would make the doc standalone-readable.
1. **§7.2 Type-as-data bullet / §7.4-Q5** — the two options are presented as roughly equal, but the
   `typeName()`-string option has a demonstrated defect the doc doesn't mention: `parseTypeString`
   (`r1_ast.cpp:24-57`) cannot round-trip `<…>` sentinel spellings — `parseTypeString("<any>")`
   yields `Type{"", {Type{"any"}}}` (empty name, spurious argument), and it cannot parse surface
   `(T1,T2)` tuple syntax at all. Sentinels are load-bearing for an in-language checker, so this
   bears directly on the Q5 ruling below.

## Open-question rulings

**Q1 — Spellable `Any`: keep `<any>` internal; do not make `Any` spellable.** The sentinels-banished
discipline (P27/P32; spec §13) is documented intent, and `<any>` is the one type that *is* a
sentinel — spelling it would reintroduce exactly the "reserved value for absence" the design
banished, now as a first-class escape hatch. SARL harmony argues the same way: SARL's nominal type
system has no `Any`/`Object` escape either, and VAgent's `Cell` is deliberately checker-opaque, not
`Any`. G21 is neutral (a spellable alias is trivially mirrorable), but mirrorability is not the
binding constraint — the constraint is that no consumer exists: `value_of(Cell)→<any>` and `run`'s
arg list already cover the sanctioned uses, and `Cell`+records cover heterogeneous data. Julia's
union/`Any` half was already refused in §2.5 for lacking a consumer; spelling `Any` without unions
delivers none of the benefit anyway. If a real consumer emerges it is a growth proposal gated like
D4 — not a Phase-1/2 item.

**Q2 — `cast_cell<T>`: defer to Phase-2 design evaluation, exactly as scoped; if adopted it must be
`cast_cell<T>(c): Opt<T>` in the Cell→typed direction only.** This is a new type-surface feature, so
the G21 bound applies — and it is mirrorable (one builtin signature + host verb, portable like every
`zz.*` row), so mirrorability is not the obstacle; *semantics* is. What `cast_cell<T>` means depends
on the D3 cell schema (does it check kind tags? required `+d.name` fields? payload shape?), which
does not exist yet — evaluating it before the schema is specified would guess at the contract.
Documented intent supports the *direction*: `Cell` stays the blessed heterogeneity boundary, and a
checked narrowing read (`fromDynamic` analog) is the honest complement to the existing unchecked
reads (`value_of`→`<any>`, `text_of`→`Str`). It must return `Opt<T>` — never bare `T` — so failure
is `none` composed through `?`/`!`/`??`/`?.` per goal-directed discipline, and it must never become
a coercion *into* `Cell` (the §7.3 invariant is directional). `Opt`-returning `follow`-style verbs
are not sufficient alone because they only reach `+d.step` links, not arbitrary cell payloads.

**Q3 — `Result`: restrict to host signatures; add `Ok`/`Err` ctor-patterns only if `promote` keeps
the `Result` signature — the two questions are coupled, rule them together.** Documented intent
(spec §10.4, `vagent-agent-language.md:2158`; spec example `:3510`) does give `promote` a
`Result<MicroVersion, ZigzagError>` signature consumed via `Ok(?v)` patterns that don't exist
(`checker.cpp:2241-2280`). But `Result` has exactly one user, doesn't lower (`scalarType`→nullopt),
and its error payload `ZigzagError` is an opaque type with zero doc presence — accreting consumption
syntax for one verb repeats the `Result` mistake the review exists to stop. D4b (full enum) is not
earned: there is no second consumer. The coherent Phase-1/2 shape is therefore: restrict `Result` to
host-boundary signatures *and* — only if Q8 keeps `promote` on `Result` — add minimal `Ok`/`Err`
ctor-pattern support through the existing `CtorPattern` machinery (`checker.cpp:2241-2280`,
exhaustiveness table `:2833-2877`). If Q8 moves `promote` to `Opt<MicroVersion>` (my ruling),
`Result` loses its only user: document it as reserved-for-D4-lite, add no `Ok`/`Err` work now, and
let the phantom discipline mark it.

**Q4 — `lowerable()` belongs in the checker API as `lowerable(Type) -> Bool`, single-sourced with
`scalarType`; refuse spec-marked signature attributes.** G21 decides this: the self-hosted
`checker.vagent` must reproduce whatever rule the C++ checker enforces, and a pure type→Bool
predicate is trivially mirrorable once types are data (Q5) — a signature *attribute* would create a
second, user-visible source of truth that can drift from `scalarType`, the exact failure mode the
review catalogues. The cleanest form derives both from one table (or has `scalarType` consult the
predicate) so they cannot diverge. Scope note: lowerability is a property of *types* here — the
`scalarType` subset — not of whole defs; def-level lowering gaps (host-verb spine stubs, marshal
discipline) remain the stub audit's job (Phase-1 item 1 surfaces them). That matches vagent-
codebase's two-part refinement already adopted: the predicate encodes the deliberate boundary
(scalar fragments can't carry agent-runtime handles), the debt is what the bug fixes remove.

**Q5 — Type-as-data: canonical cell schema; `typeName()` strings are scaffolding, not the
contract.** G21 is decisive and the evidence favors cells twice over. First, the string option has a
demonstrated defect: `parseTypeString` (`r1_ast.cpp:24-57`) cannot round-trip `<…>` sentinels —
`parseTypeString("<any>")` produces `Type{"", {any}}` — and cannot parse surface `(T1,T2)` syntax;
sentinels (`<bottom>`/`<unknown>`/`<any>`/`<none>`) are unspellable in source but *must* exist as
data for an in-language checker (`value_of`→`<any>`, `make_cell(any)`, literal inference). Second,
the stdlib's string surface is thin (`str_slice` backtracks on out-of-range — a known pitfall), so
hand-rolled type-string parsing in `.vagent` is fragile where a cell walker is native. A canonical
schema — name text cell + `+d.grab`/`+d.step` argument chain, parallel to R1 nodes and the D3 cell
schema Phase 2 specifies anyway — makes types introspectable walker data like everything else, and
sentinel minting is trivial (reserved name cells). `typeName()`/`parseTypeString` must remain
regardless for diagnostics and user-facing rendering; they are also the honest fallback if Stage 6
lands before the schema is specified — but the schema should be the stated target, decided before
`checker.vagent` grows real inference, per the doc's own sequencing.

**Q6 — `for`/`deliveryTarget` `Opt`-peeling: two deliberate rules; document both.** The two sites
answer different questions. `for` asks "what is the element type of this iterable" — `Opt<List<T>>`
is not iterable and must be unwrapped explicitly (`?`/`!`/`??`), consistent with the language's
explicit-unwrap discipline; auto-peeling would silently iterate nothing on `none` and hide the
absence case. `deliveryTarget` asks "does this expression's type admit delivery to agent/space X" —
an `Opt<Agent>` peer field IS a valid target (`none` = deliver nowhere), which is why it peels all
layers and accepts `T`, `[T]`, `List<Opt<T>>` shapes (`checker.cpp:796-813`); the user guide is full
of `var courier: Opt<Agent>` declarations this serves. One rule cannot cover both without butchering
one: "peel everywhere" breaks `for`'s explicit-unwrap contract, "peel nowhere" rejects the
documented peer pattern. The doc's "coherent domain difference (element-type vs recipient-shape)"
framing is correct — the fix is a stated rule: Opt is peeled exactly at delivery-target checks (and
the `?`/`!`/`??`/`?.` unwrap sites), never at `for`.

**Q7 — Comparison operand typing: keep-and-document; the contested premise is false — correct the
record and record the emitter divergence instead.** As BLOCKING-1 details: the checker types
comparisons as the right operand's type (`checker.cpp:2497-2512`, Bool for MicroVersion) *and* the
canonical lowering produces exactly that value (`compiler.cpp:3274-3280` gate→`rightValue`;
MicroVersion→Bool at `:3263-3273`). Spec'd behavior (user guide :492-494; spec :865-866;
harmonization :600). Changing inference to `Bool` would contradict the spec and break the correct
lowering; refusing comparisons in value position would break goal-directed composition (`&` chains
yield operand values used in expressions). The genuine finding is the inverse of what the doc
recorded: the in-language emitters (`inlang_emitter.cpp:181-202` — test-pinned Bool at
`vagent_emitter_test.cpp:100-105`; `expr_emitter.vagent:245-256`; `materialize.cpp:215-220`,
`:288-297`) produce Bool-valued comparisons where the checker declares right-operand typing — an
emitter-fidelity gap that belongs on the self-hosting worklist under the G21 bound, not a
type-system ruling. Keep the deliberate classification; fix §2.4E/§7.4-Q7's evidence.

**Q8 — `promote` coherent signature: Phase 1 implements
`promote(Cell, Opt<Int>) → Opt<MicroVersion>`; amend spec §10.4 in the same commit; defer
`Result`+`ZigzagError` to the D4-lite evaluation.** Documented intent is the spec signature
(`vagent-agent-language.md:2158`), but the spec's own example (`:3510`
`let Ok(?ver) := promote(image_root, none)`) needs only success/failure plus the version — and the
lowering+host layer already implements the idiom for exactly this: the compiler table types
`jump_ancestor`/`parent`/`next` as `Opt<MicroVersion>` (`compiler.cpp:379-384`) and the host ops
return empty-on-failure (`vortex_stdlib.cpp` `#HYPER_*` dispatch), while the checker's own `parse`
row agrees `Opt<MicroVersion>` (`checker.cpp:1209-1210`) — `Opt` is the one sanctioned sum with
`?`/`!`/`??`/`?.` composing for free (`promote(root, budget)?` yields `MicroVersion` or `#Fail` —
goal-directed failure for "promotion refused", the honest shape). (The checker is itself drifted on
`parent`/`next`/`jump_ancestor` — it declares non-`Opt` `MicroVersion` at `checker.cpp:1192-1196`
against the compiler's `Opt` rows — one more instance for Phase-1 item 3's consistency test, and
further evidence `Opt<MicroVersion>` is the de-facto convention.) Host reality agrees: `zzPromote`
returns `version.str()` string-or-none (`vortex_stdlib.cpp:8037`, dispatch `:3159-3169`), and
`tryParseMv`/`resolveMvArg` accept both `@…`-sigil and bare `str()` forms (`:8241-8266`), so the
payload is already a valid MicroVersion surface form — recommend the host emit the `@`-sigil form
for canonical `text()`/literal consistency. This rejects the alternatives on the merits:
vortex-codebase's `Opt<Str>` loses the unforgeable MicroVersion typing that is P38's entire point
(`spawn image(root: Cell | MicroVersion)`, spec :1165-1181); vagent-codebase's
`(Cell, Int): MicroVersion` + `#Fail` drops the budget param's optionality, misclassifies a
resource/budget failure as search failure (`#Fail` backtracks into alternate plan arms — wrong for
"budget exceeded"), and contradicts both spec and Opt convention; keeping `Result` requires
consumption syntax (Q3) for a payload nobody inspects. Implementation note carried from Phase-1 item
2: the `Opt<Int>` budget arg must be decoded against `#ZZ_PROMOTE`'s int64 `maxOps` contract
(`toInt64(args[1]) > 0`, `vortex_stdlib.cpp:3163`) — specify the none→unlimited decode explicitly;
`none` currently reaches the host as the noneCell ref whose positive index reads as a huge budget
(works by accident, must be made deliberate). Cost: checker signature + compiler row + host output
normalization + spec §10.4 amendment; refuses: new `Result` consumption machinery for one verb.

VERDICT: NOT CONVERGED
