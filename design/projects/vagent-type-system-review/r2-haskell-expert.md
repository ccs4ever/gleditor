# Round 2 critique: Haskell Expert (vagent-type-system-rationalization.md)

Paths below are relative to the repo root. Tally: 0 BLOCKING, 1 MAJOR, 5 MINOR.

## Status of previous BLOCKING/MAJOR findings (Rounds 2+ only)

Round 1 ran free-form for this reviewer (no severity-tagged findings); disposition of my r1
positions against the amended document:

- D2-now / D3-end-state / scoped-D4-later / reject-D5: **RESOLVED** — adopted verbatim as §7.2's
  three phases; D5 rejection unanimous (§7.1).
- `cast_cell<T>(c): Opt<T>` proposal: **RESOLVED** — landed in Phase 2 as "evaluate in Phase 2
  design" (§7.2, doc lines 357-359), matching the r1-disposition deferral (§2.5).
- Comparison-typing keep-and-document: **PARTLY** — kept in the deliberate list (doc lines 311-312)
  but simultaneously contested into §7.4-Q7; ruled below.
- `Result` restrict-vs-real: **PARTLY** — Phase-1 item 11 offers "Ok/Err ctor-patterns OR restrict
  to host signatures"; my Q3 ruling refines this (neither yet — see below).
- `promote` resolve: **OPEN** — correctly escalated to §7.4-Q8 with three candidates; ruled below.

## BLOCKING

None.

## MAJOR

### 1. (§2.4C, §7.2 item 4) `ZigzagError`/`Result` misclassified; "zero doc presence" false

Full title: `ZigzagError`/`Result` misclassified as accretion; "zero doc presence" is false

**Problem:** §2.4C catalogs `ZigzagError` as an opaque tenant that "appears only as `promote`'s
`Result` error parameter; not in the user guide, zero doc presence," and Phase-1 item 4 calls the
checked⊋lowerable tenants "accretion." Both claims are wrong on the evidence: `ZigzagError` has
extensive design-doc presence — `design/vagent-metacircular-missing-features.md:239-284` designs
`Result<T, ZigzagError>` return signatures for the *entire* `std:zigzag` surface (`make_cell`,
`text_of`, `set_text`, `set_value`, `resolve_dim`, `promote`), and
`design/vagent-agent-language.md:2158` specifies it in `promote`'s signature. `Result`+`ZigzagError`
are not stray accretion; they are a *designed-but-deferred* `Either`-style error package awaiting
the value-level `Result` story (D4b) and the P26 `std:io` verbs. The misclassification matters
because it feeds §7.4-Q3/Q8: an implementer reading "accretion / zero doc presence" would treat
`Result` as cleanup candidates, when the correct frame is "deferred design with named future
consumers" (P26 `read_file`/ `read_stdin`, spec lines 2120-2121, which are spec'd
`Result<Str, IoError>` but entirely absent from checker.cpp and compiler.cpp — verified by grep).

**Evidence:** Doc quotes above; counter-evidence
`design/vagent-metacircular-missing-features.md:239-244` (six `Result<_, ZigzagError>` rows),
`:266-284` (planned `Err(ZigzagError:…)` failure signaling),
`design/vagent-agent-language.md:2120-2121,2158`. In-code, `ZigzagError` is a declared scalar
(`checker.cpp:853-856`) used only at `checker.cpp:1248` — that part of the catalog is accurate; only
the "zero doc presence" and "accretion" framing is false.

**Fix:** Rewrite §2.4C's `ZigzagError` bullet to "appears only as `promote`'s `Result` error
parameter in shipped code; designed as the `std:zigzag` error channel in
`vagent-metacircular-missing-features.md` (deferred, not accreted)"; reword Phase-1 item 4's
"accretion" to "designed-deferred tenants" and keep the action (unspellable until `promote`'s
signature resolves) — the action was right, the rationale was wrong. Cost: two sentences. What it
refuses: letting Phase-3's D4b evaluation proceed on the false premise that `Result` has no designed
consumer.

## MINOR

1. (§2.4D, line 101) `promote` checker cite `checker.cpp:1243-1246` is off by two lines — the
   signature spans `checker.cpp:1245-1248` (`if (name == "promote")` at 1245; 1243-1244 is
   `int_of`). Phase-1 item 2's `1245-48` is correct; align §2.4D.
1. (§2.1, line 33) Stray `| 'MicroVersion'` at the start of the line after the grammar production —
   a formatting artifact that breaks the paragraph (renders as a table row / orphan text).
1. (§2.4E lines 113-117 + §7.2 lines 311-312) The contested comparison note cites only the VM side
   (`vortex_vm.cpp:714-789`); it should also cite the surface emission (`compiler.cpp:3274-3279`
   gate+`copy(output, rightValue,…)`) so the §7.4-Q7 ruling has both sides' evidence in one place —
   see Open-question ruling Q7, where the VM-Bool premise is shown to be a category error. Also mark
   the deliberate-list bullet "(pending §7.4-Q7)" so an implementer doesn't land the §8.7 doc fix
   before the ruling.
1. (§7.2 Phase 3, lines 365-376) Header "D4-lite, only if earned" overclaims for D4a, which the body
   calls "small, clearly needed" and which Phase-1 item 12 already half-commits (`Some(v)` + `none`
   expressions). Clarify the gate binds D4b; D4a is justified by the construct/destructure asymmetry
   itself.
1. (§7.2 type-as-data, lines 336-340) The `typeName`/`parseTypeString` option needs a caveat: it
   cannot round-trip sentinel types — `typeName(Type{"<any>"})` is `"<any>"` and
   `parseTypeString("<any>")` returns `Type{"", {Type{"any"}}}` (empty name + spurious argument,
   `r1_ast.cpp:34-55`). Strings are display-only; the cell schema is the only round-trip-safe
   encoding (see Q5 ruling).

## Open-question rulings

**Q1 — Spellable `Any`:** Keep `<any>` internal and unspellable through Phase 2; revisit only when
Stage 6 forces it. Haskell's evidence is that `Data.Dynamic`/`GHC.Any` are real but quarantined —
spellability is how quarantines erode. The Phase-1 duality fix already canonicalizes the internal
name; every load-bearing use (`run`'s heterogeneous args, `value_of`'s result, map values) is a
special form or builtin signature that does not need source spelling — `prelude/meta.vagent:13-16`
already documents `value_of`'s `<any>` result in a comment precisely because it can't be spelled,
and that is acceptable. If the self-hosted checker must name the wildcard, the Q5 type-as-data
encoding is the forcing function and the natural decision point — decide it there, as one name. Note
for whoever picks the name later: `<any>` is a bidirectional gradual wildcard (closer to `Dynamic`
than to `Any`); if it becomes spellable, `Any` is the better surface name but must be documented as
the dynamic escape, not a top type.

**Q2 — `cast_cell<T>`:** Endorse the Phase-2 deferral, with two sharpened acceptance criteria for
that evaluation. First, it must return `Opt<T>` — a bare `T` return would be `unsafeCoerce`/
`fromJust` (bottom on mismatch), which violates the sentinel/partiality discipline; the
`fromDynamic :: Dynamic -> Maybe a` shape is the only admissible one, matching `follow`/`int_of`'s
existing `Opt` returns (`checker.cpp:1238-1244`). Second, it is only implementable once types exist
as runtime-checkable data: either the Q5 cell-schema encoding yields a `Type` value the cast can
compare cell shape against, or the feature collapses to per-kind predicates — and for scalar
payloads those already exist (`int_of(Cell)→Opt<Int>`, `text_of`, `follow→Opt<Cell>` *are* the
checked narrowings; `cast_cell<Int>` adds nothing over `int_of`). So the real Phase-2 question is
whether the D3 cell schema + type-as-data encoding carry enough structure for a *generic* checked
cast over composite types (records/terms/tuples); if not, the per-payload readers suffice and the
verb should not be added. Naming note: `cast_` suggests Haskell's unsafe `cast`; `cell_as<T>` or
`as_cell<T>` returning `Opt<T>` is less misleading.

**Q3 — `Result`:** Neither promote-to-full-sum now nor `Ok`/`Err` ctor-patterns only. The
missing-features doc proves `Result<T,ZigzagError>` returns were the *designed* error channel for
the whole `std:zigzag` surface (see MAJOR-1), so `Result` is deferred design, not accretion — but
with `promote` moved to `Opt<MicroVersion>` (Q8 ruling), it has zero builtin producers, and
ctor-patterns for unproducible types are dead machinery (worse, `checkPattern`'s else-arm at
`checker.cpp:2279-2280` already pushes *any* unknown constructor name into `coveredConstructors`
without checking the scrutinee type — real `Ok`/`Err` arms added now would deepen that phantom).
Keep `Result` signature-return-only and unproduced through Phase 2; the earned consumer is P26's
`read_file`/`read_stdin` (spec lines 2120-2121), and when those land, D4b-lite — `Ok`/`Err`
constructors *and* patterns together, cell-graph-lowered, `match`-exhaustive, no `?`-unwrap — should
be implemented *with* them. That is exactly the Phase-3 gate working as drawn: the gate is correctly
drawn, and its named candidate ("Result value position") has a designed future consumer in P26
rather than being a phantom hope.

**Q4 — `lowerable()` placement:** Checker API predicate, not a spec-marked signature attribute.
Lowerability is a function of the *type* — `Code<T>`, `Result`, `CellValue`, user record/event names
— not of the declaration, and `scalarType` (`compiler.cpp:57-80`) already computes the set; expose
it checker-side as `lowerable(Type) -> Bool` so check-but-can't-run is marked, per the phantom
discipline. A per-signature attribute cannot express the position sensitivity that makes the gap
coherent (a `Result` return is legal on a host signature and illegal in a `let`/field/ parameter),
and it would accrete per-decl metadata for a type-level property. The attribute/diagnostic surfacing
— printing which defs are phantom in `check` output — is a separate UX layer the predicate feeds;
predicate first, marking second.

**Q5 — Type-as-data:** Canonical cell schema, not `typeName` strings. `Type{name, arguments[]}` is a
rose tree and Haskell's `TypeRep` is a tree for the same reason: `typeName()` + `parseTypeString`
(`r1_ast.cpp:24-57`) round-trips `()`, `[T]` and `Name<args>` but breaks on the sentinel types the
in-language checker must represent — `typeName(Type{"<any>"})` is `"<any>"`, and
`parseTypeString("<any>")` returns `Type{"", {Type{"any"}}}` because the leading `<` is parsed as
the argument bracket (r1_ast.cpp:34-55). `<any>`/`<unknown>`/`<bottom>` are load-bearing
(`value_of`'s result, `run`'s unknown, diverging bodies), so strings are display-only. Design the
cell encoding (`+d.name` text plus ordered argument children, aligned with the D3 R1 schema so types
and terms share one discipline) before `checker.vagent` grows real inference — this is also the
natural forcing point for Q1's spellable-`Any` decision and Q2's `cast_cell<T>` feasibility.

**Q6 — `for`/`deliveryTarget` `Opt`-peeling:** Two deliberate rules, documented as a boundary policy
— not one rule. There is no single coherent "peel" in the Haskell analog either: `forM_` does not
auto-unwrap `Maybe [a]` (you unwrap first), which is exactly why `for` correctly refuses
`Opt<List<T>>` — its element type is `unknown` and it reports "for-in requires a list, map or range"
(`checker.cpp:2986-3000`) — while `deliveryTarget`'s peel-all is a recipient-shape adaptation where
absence has a defined meaning (`Opt<Agent>` delivers when it carries payload, accepting
`T`/`[T]`/`List<Opt<T>>` shapes, `checker.cpp:796-813`). The documented policy: "`Opt` peels at
consumption boundaries that define an absence meaning — delivery targets, `?.`/`??`, expected-type
positions via the pure-lift; it does not peel at iteration or indexing" (`m[k]` reads `Opt<V>`
exactly like `Map.lookup`). Forcing one rule would either make `for` silently iterate opt-wrapped
lists (hiding `none`) or strip deliveryTarget's documented sugar; no semantic change, just the
two-boundary writeup the doc already prescribes.

**Q7 — Comparison operand typing:** Keep-and-document; the contested evidence needs correcting. The
premise "the VM emits `Bool` unconditionally, so the declared type is never validated against the
produced value" is a category error: `OpcodeKind::Eq`/`Lt`/etc. do produce `bool`
(`vortex_vm.cpp:714-789`), but the VAgent lowering routes that bool to a `matches` temporary and
produces `rightValue` as the surface result —
`gate(matches, copy(output, rightValue, continuation), cells_->fail)` (`compiler.cpp:3274-3279`) —
and preflight independently types non-MicroVersion comparisons as `rightType`
(`compiler.cpp:1123-1125`). The produced value *is* the declared type; validation trivially agrees.
In condition position the same emission acts as a pure guard with the RHS copied to a throwaway
(`compiler.cpp:3381-3388`). Spec §8.2's "produces `b` or fails" is the semantics, and "change
inference to `Bool`" would lie about the machine (scalar comparisons yield RHS-or-#Fail, not Bool),
while "refuse comparisons in value position" would break spec'd goal-directed semantics — a §7.3
invariant. The one genuine wart is the MicroVersion→`Bool` split (`checker.cpp:2498-2501`), which
honestly reflects a *real* semantic difference: MV comparisons are total Bool predicates with no
gate (`compiler.cpp:3263-3273`) while scalar comparisons are goal-producers. Document both behaviors
— the type split is honest, not a leak. vortex-codebase's bug claim does not survive the
surface-emission evidence.

**Q8 — `promote` coherent signature:** Rule `promote(Cell, Opt<Int>) → Opt<MicroVersion>` for Phase
1 — a refinement of vortex-codebase's `Opt<Str>` candidate, and the direction Phase 1 should
implement. The host `#ZZ_PROMOTE` returns `zzPromote(…) → std::optional<std::string>` —
version-string-or-none (`vortex_stdlib.cpp:3159-3169`, `7992-8038`) — and MicroVersion values are
"@…" str cells at the VM level (`compiler.cpp:3264-3268`, `3621-3623`), a repr the hypertime family
already declares as `→ MicroVersion`/`→ Opt<MicroVersion>` (`compiler.cpp:373-395`). So
`Opt<MicroVersion>` is honest, precedented, and strictly more useful than `Opt<Str>` (no re-parse;
`hypertime/parse` exists for the Str→MV direction anyway). It also dissolves the phantom
`ZigzagError` channel: the impl has no error channel at all — failure is `none`, which `?` unwraps
to `#Fail`, preserving the goal-directed idiom exactly as `follow`/`int_of`→`Opt` do. The spec's
`Result<MicroVersion, ZigzagError>` requires D4b `Result` consumption *and* a real error channel the
host does not implement — that is the earned Phase-3 path if a consumer ever needs error detail.
vagent-codebase's `(Cell, Int): MicroVersion` + `#Fail` conflates environment failure (unbound store
— `zzPromote` returns `nullopt` at `vortex_stdlib.cpp:7993-7995`) with goal failure, producing
silent backtracking on real errors; `Opt` keeps the unwrap choice with the caller. Implementation
note confirming "not table-edit alone": `none` lowers to `int64(noneCell())`
(`compiler.cpp:4443-4450`, `3624-3627`) and `emitHostCall` passes lowered cells unwrapped
(`compiler.cpp:2747-2764`), so `promote(root, none)` would hand the host a positive cell index where
it expects an int64 `maxOps` (`toInt64(args[1]) > 0`, `vortex_stdlib.cpp:3163`) — Phase 1 needs
Opt-scalar argument adaptation at the call boundary (unwrap `Opt<Int>` to payload-int64-or-absent),
a bounded compiler change; arity becomes 2 in `compiler.cpp:359`/`447` and
`materialize.cpp:488`/`536`, result `Opt<MicroVersion>`.

VERDICT: NOT CONVERGED
