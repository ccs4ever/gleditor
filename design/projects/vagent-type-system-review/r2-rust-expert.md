# Round 2 critique: Rust Expert (vagent-type-system-rationalization.md)

Paths below are relative to the repo root. Tally: 0 BLOCKING, 1 MAJOR, 4 MINOR.

## Direction assessment (requested)

**D2 → D3 → D4-lite matches Rust's lessons, and the enum gate is right.** Rust's evidence is that
sum types and discipline coexist cheaply *because there is one type IR* — VAgent's carve-outs are
instances of "two partial oracles disagree about one `Type`", which D2's `lowerable()` predicate,
expected-type propagation, and signature-parity test attack at the root. D3 formalizes `Cell` as the
`Box<dyn Any>`-shaped boundary: universal at runtime, opaque statically, with a *named* read
discipline (`cast_cell<T>`) rather than implicit coercion — exactly Rust's "the escape is spelled"
rule. The D4-lite gate — "only if a real consumer emerges" — is correct Rust discipline: Rust added
`enum`/`?`/`Result` because they had consumers on day one; VAgent already has `Cell` + `Tuple` +
`Opt`/`Result` covering heterogeneity, and D4a (constructor expressions for sums that already exist)
is properly separated from D4b (a new `enum` decl kind). D5's rejection is right — parametric ADTs
dispatch over nothing here because VAgent has no traits; capacities/skills are nominal decls
resolved through member tables. One refinement: D4a should not be consumer-gated at all — it closes
a demonstrated construct/destructure asymmetry and is "small, clearly needed" per the doc's own
words; only D4b needs the gate (see MINOR-3).

## Status of round-1 findings

Round 1 was free-form (no severity tags); mapping my adjudicated items to their §7 disposition:

- `Option` alias trap → **RESOLVED**: Phase-1 item 5 (`checker.cpp:26-28` vs `compiler.cpp:64`).
- `any`/`<any>` duality → **RESOLVED as item**: Phase-1 item 6; spellable-`Any` correctly deferred
  to §7.4-Q1 (ruled below).
- `promote` three-way mismatch → **RESOLVED as item**: Phase-1 item 2 correctly notes it is not
  table-edit-fixable; the signature *direction* is now ruled in §7.4-Q8 below.
- First-element anchoring → **RESOLVED**: coherence fix "expected-type propagation for literals" is
  precisely the expected-type-then-unify rule I proposed (pairwise join under `compatible()`'s
  partial order, refuse-with-annotation when no join — `checker.cpp:2882-2891` is the anchor site).
- `builtinTypes` shadow hole → **RESOLVED**: Phase-1 item 7.
- `for` vs `deliveryTarget` `Opt`-peeling → **PARTLY**: kept deliberate, moved to §7.4-Q6 — I now
  accept two-documented-rules (ruled below; my r1 lean toward unifying was too strong given the
  explicit `?`/`??` escapes).
- `<range>` vestige, `checker.vagent` drift, `ZigzagError`/`spawn`-`adopt` hygiene → **RESOLVED**:
  Phase-1 items 9, 8, 4, 10.
- `Cell` checker-opacity, `run` heterogeneous args, `value_of`→`<any>`, `make_cell(any)`, `Result`
  return-only, `Code<T>` wildcard, `CellValue` closed variant, `Event` sole supertype,
  covariance/invariance split, `m[k]` read/write asymmetry, sanctioned sentinels → **RESOLVED** as
  deliberate/rationale'd in §7.2–§7.3 (small invariant-list gaps noted as MINOR-1).
- D4-lite scoped enums, `cast_cell<T>`, expected-type-then-unify → **RESOLVED**: landed as Phase-3
  D4b, Phase-2 `cast_cell` evaluation, and the coherence fix respectively.

## BLOCKING

None.

## MAJOR

### 1. (§2.4E, §7.4-Q7) Comparison carve-out misdiagnosed; real defect uncatalogued

**Problem:** §2.4E records comparisons yielding the right operand's type as "the goal-directed
semantics leaking into the type system" and asserts the contested evidence: "the VM emits `Bool`
unconditionally (`vortex_vm.cpp:714-789`), so the declared type is never validated against the
produced value." Both halves of that evidence are wrong — and the actual defects in the same code
family are worse than anything the doc contemplates: Bool-valued MicroVersion comparisons are
*ungated* in `if`/`while` conditions (a false comparison succeeds unconditionally) and *mis-lowered*
in `match` guards (scalar `Lt` on `"@…"` strings gives lexical, not `MicroversionId`, ordering). An
implementer resolving Q7 from this text could pick "change inference to `Bool`" (mistypes the
produced value) or "refuse comparisons in value position" (breaks the mechanism
`if`/`while`/match-guards run on); the real fixes are compiler corrections the doc does not name.

**Evidence:** For scalar comparisons the produced value IS the right operand, by construction:
`compiler.cpp:3275-3279` emits

```cpp
arithmetic(op, leftValue, rightValue, matches,
           gate(matches, copy(output, rightValue, continuation), cells_->fail))
```

— the VM's `Bool` lands in the internal `matches` temp, `#Branch` (`vortex_vm.cpp:1795-1803`,
`evaluateTruthiness`) routes to `copy(output, rightValue, …)` on match or `cells_->fail` on
mismatch. The checker's `return right` (`checker.cpp:2512`) and the compiler's `type = rightType`
(`compiler.cpp:1123-1125`) therefore describe exactly what is produced — this is spec'd semantics,
not a leak: "A comparison succeeds with its right operand when it matches and fails otherwise"
(`docs/vagent-user-guide.md:493`; `design/vagent-agent-language.md:865` "`<=` yields the right
operand's value"). For MicroVersion comparisons the opposite holds and it is a bug:
`compiler.cpp:3263-3273` routes `#HYPER_CMP`→sign→
`arithmetic(op, sign, zero, output, continuation)` — a raw `Bool` written to `output` with **no gate
and no `#Fail`** — while `boolGate` (`compiler.cpp:654-658`) excludes *all* comparisons on the
assumption they self-gate. So in condition position the `Bool` is copied into a discarded
`temporary()` and `cut(depth, onTrue)` runs unconditionally (`compiler.cpp:3381-3388`, same shape at
3409-3415 for `while`). **Verified live** (`build/vagent`, this worktree):
`if @b1 < @a1 then result := "then2" else result := "else2"` produced `"then2"` — a *false*
comparison (`@b1 > @a1` is true per `vagent_compiler_test.cpp:614`) took the then-branch; and
`while @b1 < @a1 do ticks := ticks + 1` iterated **5396 times** on a false condition until the turn
budget cut it. The third consumption position is broken differently: match guards bypass the
`Binary` emit entirely — `compiler.cpp:3546-3549` emits `arithmetic(operation(guard.text), …)`
directly, i.e. the scalar `Lt`/`Eq` opcodes on the rendered `"@…"` strings, so ordering is lexical
not `MicroversionId` (`#HYPER_CMP` exists precisely because "the '@…' str() cells are NOT
order-preserving", `compiler.cpp:3264-3268`). **Verified live**:
`match 1 with { _ where @aa1 < @z1 => "guard-then"; _ => "guard-else" }` produced `"guard-then"` —
lexical `"@aa1" < "@z1"` is true, but ordinal branch aa(27) > z(26) makes the guard false
(`vagent_compiler_test.cpp:619-623`). Declared `Bool`, produced `Bool`, but never *correctly
consumed* — conditions succeed unconditionally and guards compare the wrong order.

**Fix:** (a) Correct §2.4E: scalar comparisons yield `rightValue`-or-`#Fail` (validated by
construction; the `Bool` is an internal gate signal); MicroVersion comparisons yield a real `Bool`
value but are ungated in condition position *and* mis-lowered in match guards — compiler bugs, not
typing questions. (b) Add Phase-1 items: `boolGate` must gate Bool-*typed* comparisons
(MicroVersion), or the checker must require `mv1 < mv2 == true` in conditions — today its
comparison-exclusion assumes every comparison self-gates, which is false exactly for the
`Bool`-valued arm; and the match-guard lowering (`compiler.cpp:3541-3550`) must route MicroVersion
comparisons through `#HYPER_CMP` (or refuse them) rather than emitting scalar `Lt`/`Eq` on `"@…"`
strings. (c) Rule Q7 as keep-and-document for scalar comparisons (see Open-question rulings); do not
adopt vortex-codebase's "refuse in value position" (the comparison's `#Fail` IS the
`if`/`while`/guard else-mechanism — there is no separate condition lowering to refuse from) or
"infer `Bool`" (mistypes `rightValue`).

## MINOR

1. **§7.3 invariant list misses three type-surface invariants in this lane:** the *sanctioned
   conversion set* (only `T → Opt<T>` lifting at `checker.cpp:758-762`, `<any>` inside `run` args /
   `value_of` / `make_cell(any)`, `Cell` via named constructors — each named, per my r1 rule);
   *sentinels stay unspellable* (`<bottom>`/`<unknown>`/`<none>`/`<range>` — `<any>`'s spellability
   is Q1's open question, the rest are not); and *`match`/patterns introduce zero choice points* —
   the property D4b's generalized exhaustiveness must preserve. One line each closes the gap.
1. **D4a / Phase-1-item-12 overstate the missing syntax:** fielded record literals `Pt{x:1,y:2}` and
   the `none` literal already exist (`ExprKind::Record`/`ExprKind::None`, `checker.cpp:2912`, parser
   `None`); the actual gap is *positional ctor-call* syntax `Pt(1,2)` / `Some(3)` → `UnknownName`.
   Reword both places so Phase 1's "minimum fix" is `Some(v)` ctor-call only and D4a is positional
   record/event ctor-calls.
1. **Phase-3 framing:** D4a sits under "only if earned" yet is described as "small, clearly needed"
   — clarify the consumer-gate applies to D4b (`enum` decl kind) only; D4a is a bug-fix-shaped item
   that should not wait for a consumer.
1. **`Event`-as-sole-supertype and `Cell` identity semantics are unratified in §7:** my r1 marked
   both deliberate (one nominal relation; `==`/`!=` by identity, the one non-copied value —
   `checker.cpp:729-734`). §7.3 lists session-locality but not identity semantics; a clause keeps
   the catalog complete.

## Open-question rulings

1. **Spellable `Any`:** Keep `<any>` internal today; if it ever becomes spellable, spell it `Any` as
   an alias of the *same* sentinel with the *same* boundaries (`run` args, `value_of` result,
   `make_cell(any)` parameter, map values) — never a second wildcard and never an implicit- coercion
   target. Rust's `Any` is spellable but deliberately narrow: `'static`-bound, reached only through
   `Box<dyn Any>` plus an explicit `downcast`, and it is not a supertype values coerce into.
   VAgent's `<any>` is a bidirectional gradual wildcard; the `any`/`<any>` duality bug (§2.4A,
   Phase-1 item 6) is what accretion looks like. No consumer needs it — the D4-lite gate applies
   here too — and whatever is decided must round-trip through the Q5 type-as-data encoding (G21
   mirrorability).

1. **`cast_cell<T>`:** Adopt, scoped as `cast_cell<T>(Cell): Opt<T>` — this is Rust's
   `Any::downcast`/`Box<dyn Any>::downcast` shape exactly: explicit, fallible, and `Opt`-returning
   so `?`/`??`/`!= none` compose under existing goal-directed semantics for free. It is the missing
   read-half of "Cell as blessed heterogeneity": `make_cell(any)` writes anything but reads erase to
   `<any>` (`value_of`) or `Opt<Cell>` (`follow`); a typed narrowing completes the discipline
   without coercion. Refuse the alternatives: implicit `Cell → T` coercion (violates §7.3), a
   panicking cast (the `!` hard-unwrap on the returned `Opt` already yields `ContractViolation`),
   and any cast bypassing `Opt`. Cost is one host verb + checker signature + spec line; gate it on
   D3's cell-schema work since it needs a defined "what a Cell may hold" story to check against —
   but the default should be adopt, because Cell-formalization without a typed read is half a
   boundary.

1. **`Result`:** Neither extreme — restrict `Result` to host signatures *and* land `Ok`/`Err`
   ctor-patterns now (Phase-1 item 11's minimum), with `Ok(v)`/`Err(e)` ctor-*expressions* riding
   D4a. `Result<T,E>` is parametric, so D4b's non-parametric enums cannot express it, and a
   non-parametric `Result{Ok(Cell),Err(Cell)}` would erase the `T,E` checking that is the only thing
   making `Result` better than `Cell`. Verified runtime truth: `#ZZ_PROMOTE` returns `version.str()`
   or empty→`noneCell` (`vortex_stdlib.cpp:3159-3168`, `vortex_vm.cpp:2283-2288`) and `zzPromote`
   returns `optional<string>` discarding the promote error entirely — no `ZigzagError` value is
   producible today, so `Result<MicroVersion,ZigzagError>` describes a channel that does not exist.
   `Ok`/`Err` patterns are cheap (the `CtorPattern` machinery already serves `Some` and record/event
   names, `checker.cpp:2241-2280`) and make the spec's `Ok(?v)`/`Err(?err)` promise
   (`docs/vagent-user-guide.md:589`) true; `match`-on-`Result` and `?`-on-`Result` wait for a real
   consumer — the same gate as D4b. This is the Rust lesson applied correctly: Rust's `Result` is
   good because `?`/`match`/`unwrap` exist; a `Result` you cannot inspect is worse than `Opt`
   because it pretends to carry error information it cannot produce.

1. **`lowerable()` placement:** Checker API predicate, not a per-signature attribute — and it must
   be *one* oracle. The attribute approach re-creates the hand-duplicated-table bug class Phase-1
   item 3 exists to kill: builtin signatures already drifted across ≥5 sites and the 15-name
   `builtinTypes` guard is the same shape. Rust's analogue is rustc's query system — `type_of`, mono
   items and friends are computed by shared queries, never re-declared per item. Concretely: a
   `lowerable(Type)` implemented beside `scalarType` (`compiler.cpp:57-80`) and exposed to the
   checker through the existing fragments/`resultTypes_` channel; the deliberate-boundary half
   (agent-runtime handles and friends) gets spec §8.7 text naming which types are check-only by
   design, aligned with the phantom/deferred marking discipline (§7.3). Refuse `@lowerable`
   attributes: accretion, and they would need their own consistency test — the bug again.

1. **Type-as-data:** Canonical cell schema, decided *before* Stage 6 checker-in-language work.
   `typeName()`/`parseTypeString` strings are a serialization, not a representation: making them
   canonical forces every in-language consumer to reimplement the parser — exactly how
   `checker.vagent`'s `infer_*` drifted into the inverted `is_subtype` Cell rule (§2.4G). Rust's
   `ty::Ty` is a structured IR every query shares; VAgent's equivalent is a cell tree — `name` text
   plus `args` children on grab/step, the shape `marshalTermExpr` already emits for term literals
   (`marshal.hpp:93-117`: head cell = functor name, args chained on `d.step`, fields on `d.name`).
   Note `+d.values` today carries only the `typeName()` *string* (`r1_ast.cpp:289-293`) — evidence
   the string encoding is the current stopgap the schema replaces, not a precedent for keeping it.
   Keep `typeName`/`parseTypeString` (`r1_ast.cpp:24-57`) as the display/debug codec — they
   round-trip today, so nothing is lost. Cost: one schema spec plus encode/decode verbs; refuses:
   string round-trip (parser duplication → the §2.4G drift class).

1. **`for`/`deliveryTarget` `Opt`-peeling:** Two deliberate rules — but *both* must be written into
   spec §8.7, because today neither is spec'd and the asymmetry reads as accidental.
   `deliveryTarget` (`checker.cpp:796-813`) is recipient-shape coercion: peel all `Opt` wrappers,
   accept `T`, `[T]`, `List<Opt<T>>` because delivery wants concrete recipients. `for`
   (`checker.cpp:2986-3000`) binds elements as-is; peeling `List<Opt<T>>`'s inner `Opt` would
   silently unwrap what the user may want to test with `?` — a real domain difference. For the
   *outer* peel (`for x in optList`) keep `for` strict: the explicit escapes already exist —
   `for x in maybeList? do …` gives `#Fail`-on-`none` via P32 `?`, `maybeList ?? []` gives
   default-empty — so peeling would add only a silent-empty-iteration path, which is precisely the
   implicit-unwrap magic Rust refuses everywhere. If implementers find the strictness genuinely
   annoying, unify the outer peel only; the burden of proof is on changing semantics, not on
   documenting. The defect today is documentation, not semantics.

1. **Comparison operand typing:** Keep-and-document — with the §2.4E evidence corrected (MAJOR-1).
   Scalar comparisons yield `rightValue`-or-`#Fail` (`compiler.cpp:3275-3279`), so `return right`
   typing is honest goal-directed semantics spec'd at `docs/vagent-user-guide.md:493` and
   `design/vagent-agent-language.md:865`; the VM `Bool` is an internal gate signal. Neither
   contested alternative survives contact with the lowering: "refuse comparisons in value position"
   is nearly unimplementable — one `emit` path serves conditions and values, and the comparison's
   `#Fail` *is* the `if`/`while`/guard else-mechanism — and "infer `Bool`" mistypes the produced
   `rightValue`. The real defects are in the MicroVersion arm, both verified live: the `Bool` it
   produces is ungated in `if`/`while` conditions (`boolGate`'s blanket comparison-exclusion,
   `compiler.cpp:654-658` — a false `@b1 < @a1` took the then-branch, and a `while` on it spun 5396
   iterations) and mis-lowered in match guards, which emit scalar `Lt`/`Eq` on `"@…"` strings
   instead of `#HYPER_CMP` (`compiler.cpp:3541-3550` — an `@aa1 < @z1` guard returned lexical-true
   against ordinal-false). Phase 1 should gate Bool-typed comparisons (or require `== true`) and
   route guard comparisons through `#HYPER_CMP`; neither fix disturbs the scalar typing, which
   should be ratified in spec §8.7 as deliberate.

1. **`promote` coherent signature:** None of the three candidates — the honest signature is
   `promote(Cell, Opt<Int>) → Opt<MicroVersion>`. Verified runtime truth: `#ZZ_PROMOTE`
   (`vortex_stdlib.cpp:3159-3168`) returns `version.str()` on success — and a MicroVersion's runtime
   representation *is* that string (`#HYPER_CMP`/`#HYPER_PARSE` consume `strArg`,
   `vortex_stdlib.cpp:3588-3598`) — or empty→`noneCell` on failure (`vortex_vm.cpp:2283-2288`, the
   canonical `Opt`-miss). `Opt<MicroVersion>` is therefore payload-exact *and* keeps `std:hypertime`
   verbs and MV comparisons applicable without a `parse` round-trip — strictly better than
   vortex-codebase's `Opt<Str>`, which bakes the stringly-typed leak into the signature. Candidate
   (a) `Result<MicroVersion,ZigzagError>` is unimplementable as specified: `zzPromote` returns
   `optional<string>` and discards the promote error, so no `ZigzagError` value can be produced, and
   `Result` has no consumption syntax (Phase-1 item 11). Candidate (c)'s `#Fail`-on-failure would
   change observable semantics — promote-failure is currently a detectable `none`, not a backtrack —
   without evidence it is wanted; `Opt` already provides both via `?` (→`#Fail`) and `??`/`!= none`
   (value-level), which is exactly Rust's `Option` discipline. Budget param: keep `Opt<Int>` but fix
   the lowering contract — `toInt64(args[1])` on a `noneCell` payload is meaningless; encode
   absent-budget explicitly (the host already treats `> 0` as "has maxOps",
   `vortex_stdlib.cpp:3163-3165`). Also collapse the three spellings (`std:zigzag:promote` /
   `std:zigzag/promote` / `std:zigzag promote`) to one, and fix the user guide's four-arg
   `std:zigzag:promote(store, parent, arena, root)` (`docs/vagent-user-guide.md:1884`), which
   matches nothing callable.

VERDICT: NOT CONVERGED
