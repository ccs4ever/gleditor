# Round 2 critique: Vortex/ZigZag Codebase (`vagent-type-system-rationalization.md`)

Paths below are relative to the repo root
(`/data/git/gleditor-restore/.worktrees/metacircular-compiler`). Tally: 0 BLOCKING, 1 MAJOR, 4
MINOR.

## Status of previous BLOCKING/MAJOR findings (Rounds 2+ only)

Round 1 was free-form (no severity tags). One R1 position is **overturned by new evidence** and
corrected here rather than re-litigated: I argued comparisons-typing "is a bug, not a leak" because
"the VM emits `Bool` unconditionally … the declared type is never validated against the produced
value." Reading the emit side (`compiler.cpp:3259-3280`) shows the produced value *is* the right
operand — the VM's bool is an internal gate input, never the expression's value. The checker's
`return right` is correct. Details under MAJOR-1 and the Q7 ruling.

## BLOCKING

None.

## MAJOR

### 1. (§2.4E, §7.4-Q7) "Declared type never validated" is false — produced value IS the operand

Full title: Comparison-typing contested note misreads the emit path; Q7's "change inference to Bool"
option would break goal-directed conditions

**Problem:** §2.4E states comparisons yielding the right operand's type is "the goal-directed
semantics leaking into the type system" and that "the VM emits `Bool` unconditionally
(`vortex_vm.cpp:714-789`), so the declared type is never validated against the produced value." Both
halves are wrong about what value the expression produces. For every non-MicroVersion comparison the
compiler emits
`arithmetic(op, left, right, matches, gate(matches, copy(output, rightValue, continuation), fail))`
(`compiler.cpp:3274-3279`): the VM opcode's bool feeds a `#Branch` gate that either copies
**`rightValue`** into the output cell or fails the goal. The produced value is literally the right
operand — exactly what the checker declares (`return right`, `checker.cpp:2512`). Match guards
consume the bool internally as a pure test (`compiler.cpp:3541-3549`), and MicroVersion comparisons
are Bool end-to-end (`#HYPER_CMP`→sign→scalar compare→`Bool` output, `compiler.cpp:3263-3273`; typed
`Bool` at `checker.cpp:2498-2500`). There is no declared/produced mismatch anywhere; no runtime
validation is needed because the emission guarantees it. This is not a "leak" — it is the spec'd
semantics ("A comparison succeeds with its right operand when it matches and fails otherwise", user
guide ~:495; spec `vagent-agent-language.md:865` "`<=` yields the right operand's value, not a
Bool") faithfully reflected in the type system.

The error matters because §7.4-Q7 offers "change inference to `Bool`" and "refuse comparisons in
value position" as live options. Either would break the adopted direction unless emission changes
accompany them: `if`/`while`/`&`/`|` rely on comparison *failure* for control flow — `boolGate`
excludes comparisons by text precisely because they are not Bool-valued (`compiler.cpp:654-659`),
and the non-boolGate condition path treats success/failure as the branch (`compiler.cpp:3381-3388`,
`3409-3415`). Retyping comparisons `Bool` without touching emission makes `if a < b` always-true;
refusing them in value position breaks `let x := a < b` binding `x` to the right operand — both
violate the §7.3 goal-directed invariant the document itself adopts.

**Evidence:** doc §2.4E (lines ~113-117) and §7.4-Q7 (lines ~399-403); `compiler.cpp:3274-3279`,
`compiler.cpp:654-659`, `compiler.cpp:3381-3388`, `compiler.cpp:3541-3549`,
`compiler.cpp:3263-3273`; `checker.cpp:2497-2512`; `vortex_vm.cpp:714-789` (opcode emits bool — true
but irrelevant to the produced value); user guide "Conditions test success" (~:492-499);
`vagent-agent-language.md:865`.

**Fix:** Rewrite the §2.4E bullet: comparisons are goal-directed tests — non-MicroVersion
comparisons succeed-with-right-operand-or-fail (typed as the right operand, matching emission),
MicroVersion comparisons are Bool-valued end-to-end. Resolve Q7 as **keep-and-document**, noting the
doc fix is one §8.7 line. Explicitly warn that "infer Bool"/"refuse in value position" are not
checker-only changes — they require emission redesign and would break §7.3 invariants; do not
schedule them under D2.

## MINOR

1. **Adjacent code hole found while verifying Q7 (hand to `vagent-codebase`):** a MicroVersion
   comparison in `if`/`while` condition position takes the non-`boolGate` path
   (`compiler.cpp:3386-3387`, `3413-3414`) which discards the produced `Bool` and continues
   unconditionally — `boolGate` excludes *all* comparison Binaries including the Bool-typed MV case
   (`compiler.cpp:654-659`), and MV comparisons never fail on mismatch, so `if mvA < mvB` always
   takes the true arm. Scalar comparisons are fine (they fail on mismatch); this is specific to the
   MV carve-out. Not a doc defect — flagged because Q7's ruling makes the comparison regime
   explicit.
1. **§2.4D promote cite range:** "host impl `Str`-or-none (`vortex_stdlib.cpp:3152-3169`)" —
   `#ZZ_PROMOTE`'s case is `:3159-3169`; `:3152-3158` is `#ZZ_RESOLVE_DIM`. The impl body is
   `zzPromote` at `:7991-8038` returning `std::optional<std::string>` (`:7991-7992`, `:8037`).
1. **§2.4D "triple spelling":** the space form `std:zigzag promote` appears only in this catalog's
   own prose; the real spellings are `std:zigzag:promote` (user guide
   `docs/vagent-user-guide.md:1862`, spec `vagent-agent-language.md:114,2158`) and the compiler's
   internal `std:zigzag/promote` key (`compiler.cpp:359`, `materialize.cpp:536`). Say "two spellings
   plus prose shorthand" or adopt `std:zigzag:promote` as canonical.
1. **§7.3 "`Cell` values are session-local":** tighten to "Cell *refs* are arena-session-local;
   content persists only via `promote()`" — promote's whole purpose is persisting reachable content
   as store microversions (`arena_manifold.hpp:920-958`), so the unqualified phrasing reads as
   contradicting it.
1. **Phase-2 schema spec should name the sniffing rule it replaces:** `rankElements`
   (`vortex_stdlib.cpp:4027-4048`) decides container-head vs chain-list by "does the head have a
   `+d.grab` occupant beyond itself" (`:4036-4043`) — a stray `+d.grab` link on a chain-list cell
   silently flips its interpretation rather than being rejected. When D3 writes "ONE specified
   schema per product kind," state which dim means first-child vs next-sibling vs payload so the
   canonical schema forecloses exactly this ambiguity.

## Open-question rulings

**Q1 — Spellable `Any`: keep `<any>` internal/unspellable.** The runtime has no any-tag: `CellValue`
is a closed four-arm variant (`vortex_core.hpp:30`) and every value is a scalar payload or an int64
ref-box. `any`/`<any>` is already load-bearing in exactly two sanctioned places — `run`'s
heterogeneous arg list and the `std:map` lowering table's `any` type arguments
(`compiler.cpp:346-351`) — and a spellable `Any` would accrete a second heterogeneity boundary
beside `Cell`, the direction D3 explicitly rejects. `List<Any>` would additionally pretend a
homogeneity the rank representation does not enforce: `rankElements` renders whatever cells the rank
holds (`vortex_stdlib.cpp:4027-4048`). Heterogeneous sequences are Cell graphs under the D3 schema,
not `List<Any>`. Fix only the `any`/`<any>` *spelling* duality in Phase 1; keep the sentinel
unwritable.

**Q2 — `cast_cell<T>`: defer; do not commit surface now.** For scalar `T` it duplicates existing
verbs — `int_of→Opt<Int>`, `text_of→Str`, `follow→Opt<Cell>` already are the checked narrowing
reads. For compound `T` (`List`, `Map`, `Opt`, records) the substrate carries no type tags on cells:
a "cast" could only validate *shape*, and the shape it would validate against is the D3 cell schema
that does not exist yet. `Opt`-returning follow-style verbs cover today's needs; revisit
`cast_cell<T>` in Phase-2 design once the per-product-kind schema exists, where it means "validate
this cell against schema S, yield `T` or `none`" — honest because it checks a specified shape, not a
nominal type the graph cannot carry.

**Q3 — `Result`: restrict to host signatures + add `Ok`/`Err` ctor-patterns in Phase 1; defer
value-position `Result` to the D4b gate.** There is no runtime sum-type opcode — `Result` is checker
metadata over the `Opt`/none conventions, and its only in-tree producer (`promote`) is being
re-signatured to `Opt<MicroVersion>` under Q8, removing the sole consumer of the `Result` claim.
`Ok`/`Err` ctor-patterns are cheap (`CtorPattern` extension) and needed regardless for spec-example
parity (`let Ok(?ver) := promote(...)`, `vagent-agent-language.md:3510`). Promoting `Result` to a
real sum now would accrete exactly the checked⊋lowerable debt Phase 1 exists to remove; wait for a
concrete consumer (D4b's stated gate).

**Q4 — `lowerable()` belongs in the checker API as a predicate single-sourced with `scalarType`, not
as a signature attribute.** Lowerability is a pure function of the `Type`
(`scalarType: Type → optional<Scalar>`, `compiler.cpp:57-80`): `Opt<Code<T>>` lowers while `Code<T>`
refuses — a fact no per-signature attribute can express without re-encoding the whole type grammar
in attribute syntax. A signature-level attribute would create a second source of truth, the same
drift Phase-1 item 3 is eliminating across the ≥5 hand-duplicated signature sites. Concretely: one
table generates both the lowering decision and the checker's `lowerable(Type) -> Bool` query, so
"check-but-can't-run is marked" falls out of the same table rather than a parallel spec surface.

**Q5 — Type-as-data: decide *with* the D3 schema; it is the same decision, not two.** `typeName()`
strings round-trip through `parseTypeString` (`r1_ast.cpp:24-57`) and are the cheap interim for
Stage 6, but blessing strings as canonical adds a second serialization convention beside the cell
schema — the plural-conventions problem Phase 2 exists to fix (term step-chains vs head+grab/step
trees vs stdlib chain lists already coexist; `rankElements` sniffs between two of them,
`vortex_stdlib.cpp:4027-4048`). A canonical cell schema — functor/`name` as content, `args` on a
rank, the shape `marshalTermExpr` already emits (`marshal.hpp:93-117`) — nests under grab/step with
no new dims and is what an in-language checker pattern-matches anyway. Rule: cell schema is the
end-state; `typeName`+`parseTypeString` acceptable only as a documented, time-boxed Stage-6 interim.

**Q6 — `Opt`-peeling: two deliberate rules, documented as position-classes — not one unified rule.**
`for` binds collection *elements* (`List<T>`→`T` directly, `checker.cpp:2986-3000`) and `Opt` is not
a collection; `deliveryTarget` answers "can this value reach a recipient of shape `base`" and
peeling all `Opt` layers is correct there because `Opt<Agent>` *is* an acceptable recipient
(`checker.cpp:796-813`). The runtime is indifferent — `Opt` is the noneCell/engaged convention
either way (`vortex_core.hpp:289-294`) — so this is purely a checker-discipline question. Document
the principle: "`Opt` is peeled at recipient/target boundaries (`deliveryTarget` and kin), never at
collection boundaries (`for`, indexing, rank ops)." Unifying them would force `for x in optList` to
silently iterate-or-skip, which is worse than requiring the explicit `?? []`.

**Q7 — Comparison operand typing: keep-and-document; correct the doc's premise (see MAJOR-1).** The
checker's `return right` (`checker.cpp:2512`) is correct: the produced value *is* the right operand
via the emit-side gate (`compiler.cpp:3274-3279`), MicroVersion comparisons are Bool end-to-end
(`compiler.cpp:3263-3273`, `checker.cpp:2498-2500`), and match guards consume the bool internally
(`compiler.cpp:3541-3549`). This is spec'd goal-directed semantics, not a leak. The "refuse in value
position" and "infer `Bool`" options are not checker-only changes — they break `if`/`while`/`&`/`|`
control flow that depends on comparison failure (`compiler.cpp:654-659`, `3381-3388`) and violate
the §7.3 goal-directed invariant; do not schedule them under D2. Doc fix: rewrite §2.4E's contested
note and resolve Q7 as deliberate; the §8.7 documentation line already planned suffices.

**Q8 — `promote` coherent signature: pick `promote(Cell, Opt<Int>) → Opt<MicroVersion>` for Phase
1.** The host op already returns exactly this shape: `zzPromote` yields `optional<string>` —
version-or-none (`vortex_stdlib.cpp:7991-8038`, `:8037`), `#ZZ_PROMOTE` returns the string or
`{}`→`noneCell` (`vortex_stdlib.cpp:3159-3169`, `vortex_vm.cpp:2283-2288`), and MicroVersion's
runtime representation *is* that version string — every `#HYPER_*` op takes and returns
`strArg`/`mv->str()` (`vortex_stdlib.cpp:8241-8245`, `:8403-8441`), so `Opt<MicroVersion>` is
honest, not a `Str` in disguise, and it composes with `?.`/`match` today. It preserves the spec's
"may fail" intent through the sanctioned `Opt` channel and keeps arity 2 — the stdlib export already
binds `{root, maxOps}` (`vortex_stdlib.cpp:6727-6738`). Required changes: checker
`Result<MicroVersion, ZigzagError>`→`Opt<MicroVersion>`; compiler arity 1→2 and result `Cell`→`Opt`
at both tables (`compiler.cpp:359`, `:447`, `materialize.cpp:536`); and a host-side guard so a
`none` budget — which arrives as the `noneCell` ref int64, `ephemeralBit|dense` =
`0x8000'0000|dense` ≈ 2.1×10⁹ (`manifold.hpp:154`, `compiler.cpp:4443-4449`) — does not become a
bogus `maxOps` (today `toInt64(args[1]) > 0` accepts it, `vortex_stdlib.cpp:3163-3165`). Refused:
the spec's `Result<MicroVersion, ZigzagError>` — `Result` has no consumption syntax (Phase-1 item
11\) and `ZigzagError` exists nowhere in the impl, so the declared type is uninspectable; and
`(Cell, Int) → MicroVersion` + `#Fail` — promote failure is routine (no bound store, budget exceeded
at `vortex_stdlib.cpp:7993-7995`, `:8028-8030`), not a goal failure, and `Opt<Int>` is the spec'd
budget shape.

VERDICT: NOT CONVERGED
