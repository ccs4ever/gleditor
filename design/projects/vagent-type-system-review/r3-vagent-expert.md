# Round 3 critique: VAgent Expert (vagent-type-system-rationalization.md)

Paths below are relative to the repo root. Tally: 0 BLOCKING, 1 MAJOR, 5 MINOR.

Verification was against the current worktree, which includes `8241ca9c` (the SARL-R3 follow-up:
mapMethod five-method correction, hypertime arity drift added to §2.4D, the nine-question §7.4
heading, and the `Result`/`promote` clarifications). Every R2-disposition fold I re-checked landed;
all new citations in §2.4D, §7.2, and §7.4 were verified against code.

## Status of previous BLOCKING/MAJOR findings (Rounds 2+ only)

- R2.BLOCKING-1 ("VM emits Bool → comparisons never validated" false premise): **RESOLVED** — §2.4E
  (lines 160–169) now states scalar comparisons produce the right operand by construction via
  `gate(matches, copy(output, rightValue, continuation), cells_->fail)` (`compiler.cpp:3274-3279`,
  verified) matching the checker's `return right` (`checker.cpp:2497-2512`) and spec (user
  guide:492-499, `vagent-agent-language.md:865`); MicroVersion comparisons are correctly described
  as genuinely `Bool`-producing through `#HYPER_CMP` (`compiler.cpp:3263-3273`). Q7's
  keep-and-document ruling (lines 543–548) is consistent with the corrected evidence.
- R2.MAJOR-1 (`builtinTypes` extension must carve out `record Result`): **RESOLVED** — Phase-1 item
  (lines 366–373) now carries the carve-out with verified cites (`checker.cpp:860-863` sets
  `builtinResult = type.name == "Result" && !user`; pinned by `vagent_checker_test.cpp:1964-1972`),
  explicit `Option`/`Tuple` decisions, and the sibling `EffectDone` event-name guard hole
  (`checker.cpp:720-723` builtin list vs declaration guard ~`3803-3811`).

R2.MINOR-3 (`Type::operator==` understatement) is also fixed — §2.4A lines 361–364 now read "deep
structural equality over `{name, arguments[]}` (`ast.hpp:19`)". R2.MINOR-2 (§2.4G "ground-terms"
gloss) remains unfixed and is re-reported as MINOR 1 below.

## BLOCKING

None.

## MAJOR

### 1. MV pattern tests are a third, uncatalogued wrong-answer site

Full title: Phase-1 MicroVersion item misses `emitPatternTest`'s literal arm — `match`/`let`
MicroVersion patterns compare `"@…"` literals against bare `str()` op outputs and silently never
match

**Problem:** The Phase-1 MicroVersion item names two defect sites — `boolGate` excluding MV
comparisons in condition positions (`compiler.cpp:654-658`, `#HYPER_CMP` path `3263-3273`) and match
guards using scalar ops on `"@…"` strings (`compiler.cpp:3541-3550`). §2.4E line 166 counts "Two
real defects" next door. There is a third site in the same family that the item does not name:
`emitPatternTest`'s `MicroVersionLiteral` arm (`compiler.cpp:2879-2884`) is grouped with the scalar
literal kinds and emits a scalar string equality:

```cpp
arithmetic(OpcodeKind::Eq, subject, literalCell(literals_.at(&pattern)), matches,
           gate(matches, entry, next))
```

— between the scrutinee's runtime cell and the pattern literal's cell.

That equality is provenance-broken. Pattern literals are required to carry the `"@…"` sigil
(`compiler.cpp:2099-2107` refuses a `MicroVersionLiteral` whose text does not start with `'@'` and
stores `expression.text` verbatim in `literals_`); `vortex_stdlib.cpp:8241-8252`'s `tryParseMv`
comment states the duality outright — "Cells carry the canonical `"@…"` surface form (sigil +
str()); … Op outputs already return bare str()" — and `MicroversionId::str()`
(`apps/common/xanadu/microversion.cpp:177-189`) emits branch-letters+digits with no sigil. Every
`#HYPER_*` module call (`compiler.cpp:373-399`) therefore produces a bare-`str()` cell while every
MV literal pattern produces a `"@…"` cell. `match parent(v) with @a1 → …`,
`let @a1 := parent(v) else …`, and `Some(@a1)`/tuple/record-field payload patterns all type-check
(the checker admits MV literal patterns at `checker.cpp:2195-2197`; `preflightPattern` enforces the
subject scalar at `compiler.cpp:728`) and lower — then the `Eq` is false for every op-produced
scrutinee, silently taking `next`/`else`. Unlike the guard case (ordering semantics), even `==`
fails across provenance, and literal-vs-literal matches still work, so the wrong answer is invisible
until a real hypertime value flows through. Reachable from every pattern position: match arms
(`compiler.cpp:3551`), refutable-let (`compiler.cpp:3356`, `ExprKind::Let` empty-text arm), and
nested payload/field/spread positions (`2856, 2903, 2943, 2978, 2983`).

**Evidence:** doc lines 396–404 (item scope), 164–169 (§2.4E "Two real defects");
`compiler.cpp:2868` (`emitPatternTest`), `2879-2884` (MV arm → scalar `Eq`), `3356`/`3551` (call
sites), `2099-2107` (`@`-sigil requirement, verbatim store), `3620-3623` (value-position literal
also yields `"@…"`); `checker.cpp:2195-2197`; `vortex_stdlib.cpp:8241-8252`;
`apps/common/xanadu/microversion.cpp:177-189`.

**Fix:** Extend the Phase-1 MV item (or add a sibling) to cover pattern tests: pick one canonical
MicroVersion surface form and make literal cells, op outputs, and pattern equality agree.
Concretely, canonicalize the `literals_` MV entry to bare `str()` at `compiler.cpp:2106` — validate
the `"@…"` spelling at compile time via `MicroversionId::parse`, store `str()` — since every
`#HYPER_*` op already emits bare `str()` and `tryParseMv`/`resolveMvArg`
(`vortex_stdlib.cpp:8241-8267`) accept both forms, so no consumer breaks. The alternative — routing
MV literal tests through an MV-aware equality (`#HYPER_CMP` sign==0 or a dedicated op) — costs a new
host surface for no gain. Either way Q8/§2.4D must record which form is canonical (see MINOR 5).
Cost: ~10 lines plus a ruling clause; refuses leaving a checked-and-legal silent miscompile in the
exact defect family the item exists to fix.

## MINOR

1. **§2.4G lines 200–202 — "ground-terms only" gloss still imprecise (carry-over R2.MINOR-2).**
   `marshalTermExpr` recurses `Record`/`Term` children (`marshal.hpp:94-117`), so nested terms are
   allowed; the real boundary is no resolver (identifiers refused — expression-position calls pass
   none, `compiler.cpp:1390`) plus the child-kind whitelist. One-clause fix.
1. **§7.2 Phase-1 item 2 (line 338) and the `Ok(?ver)` examples cite over-reaches.** Both
   `vagent-agent-language.md:3510` (`promote`'s `Ok(?ver)`) and `:3523` (`read_file`'s `Ok(?src)`)
   are listed as examples to rewrite to `Some`/`none`, but `read_file` keeps `Result<Str,IoError>`
   under Q3 — `Some`/`none` cannot destructure a `Result`, so only `:3510` amends now; `:3523` stays
   broken until `Ok`/`Err` patterns land (D4b-gated). Related precision: Q3's "zero producers"
   should read "zero user-reachable producers" — `read_file`/`read_stdin` already yield `Result` at
   the host boundary (spec `:2120-2121`; the checker admits `Result` as a signature result only,
   `checker.cpp:880-885`).
1. **§7.2 line 324 — `main.cpp:138-147` lacks its path.** The file is `apps/vagent/main.cpp` (the
   `lowerProgram`/`!image` diagnostic block verified at those lines); every sibling cite in the doc
   carries a repo-relative path, and `apps/common/xanadu/vagent/` makes the bare name ambiguous.
1. **§7.2 Phase-1 item 3 (line 344) under-describes its own catalog.** It says "bidirectional
   hypertime `Opt` drift" but §2.4D (lines 133–137) now also records the arity cluster — `path`
   1-vs-2, `branch` 2-vs-3, `latest`/`head` 0-vs-1, `repoint_head` 1-vs-2 (checker
   `checker.cpp:1186-1210` vs compiler `compiler.cpp:373-400`/`448-467`, all verified). Sync the
   phrasing to "`Opt`/arity drift" so the item matches the evidence it cites.
1. **§7.4-Q8 (line 550) — "a MicroVersion's runtime representation IS that string" does not pin
   which string.** Literal cells store the `"@…"` sigil form (`compiler.cpp:2106`, `3620-3623`)
   while every `#HYPER_*` op emits bare `MicroversionId::str()` (`microversion.cpp:177-189`;
   `vortex_stdlib.cpp:8244-8246`); `tryParseMv` normalizes both but pattern `Eq` does not — the
   ambiguity is the root of MAJOR 1. One clause recording the canonical form (recommend bare
   `str()`, with `"@…"` as parse-time surface syntax only) closes it.

## Open-question rulings

**Q1 — Spellable `Any`: concur — keep `<any>` internal/unspellable.** Sentinel discipline is a
documented invariant (§7.3); `<any>` is the one type that *is* a sentinel, and spelling it
reintroduces the banished discipline as an escape hatch. Verified the duality Phase-1 item 6
targets: `scalarType` accepts both `any` and `<any>` (`compiler.cpp:78`), `resultType` mints
`Type{"any"}` (`:108-111`), and `compatible()` wildcards only `"<any>"` (`checker.cpp:756`).
Mirrorable trivially, but no consumer exists — revisit only if D3's cell schema or D4-lite creates
one.

**Q2 — `cast_cell<T>`: concur — defer to Phase-2 design evaluation.** The scoped shape (`Opt<T>`,
never `#Fail`, closed codomain) matches the `int_of`/`follow` absence-as-data precedent, and
Phase-2's "member set plus `Cell` refs" reads as the same five-name union Q8's codomain implies —
bounded enough that the ad-hoc-polymorphism concern stays theoretical until a type witness exists
via the D3 schema.

**Q3 — `Result`: concur — spellable, host-internal, producerless *to users*.** With Q8's `Opt`
promote there are no new user producers, so deferring `Ok`/`Err` ctor-patterns is coherent and
preserves the construct/destructure asymmetry argument. Precision noted in MINOR 2: `Result` is not
literally unproduced — `read_file`/`read_stdin` already return it at the host boundary — so "until a
real `Result` producer lands" should be read as "until consumption syntax is worth building", i.e.,
the P26/P27/D4b gate, not producer existence.

**Q4 — `lowerable()`: concur — checker-side predicate single-sourced WITH `scalarType`.**
Lowerability is a property of the type, not the signature; a per-def attribute would duplicate the
very table Phase-1 item 3 exists to unify (the builtin signature tables have already drifted across
≥5 hand-maintained sites). Mark/warn-not-refuse correctly preserves the deliberate
checked-vs-lowerable boundary (`compiler.cpp:200-205` "outside the scalar lowering subset").

**Q5 — Type-as-data: concur — canonical cell schema.** `parseTypeString` (`r1_ast.cpp:24-57`) cannot
round-trip `<any>`-class sentinels (`parseTypeString("<any>")` yields an empty name with a spurious
argument) or surface `(T1,T2)` tuples — disqualifying for an in-language checker that must also
represent inferred `<unknown>`/`<bottom>` types. Name-atom-plus-ordered-argument-children on R1
conventions is the one encoding that carries the full `Type` tree; `typeName()` strings remain debug
scaffolding only.

**Q6 — `Opt`-peeling: concur — two deliberate rules, documented.** `for` refusing `Opt` iterables
(`checker.cpp:2986-3000`) and `deliveryTarget` peeling all `Opt` layers (`checker.cpp:796-813`) are
verified as distinct, deliberate semantics; one rule cannot state both without inventing
none-iteration semantics the language deliberately lacks.

**Q7 — Comparison operand typing: concur — keep-and-document.** The corrected §2.4E is factually
right: scalar comparisons yield the right operand by construction (`compiler.cpp:3274-3279`), MV
comparisons yield `Bool` (`3263-3273`), and the checker's arms match (`checker.cpp:2497-2512`,
MV→`named("Bool")`). "Infer `Bool`" mistypes the produced value; refusing in value position breaks
goal-directed `if`/`while`/`&`/`|`. The residual real defects are Phase-1 items — but see MAJOR 1:
the item list is incomplete (pattern tests), and MINOR 5: Q8 should pin the MV canonical form the
pattern fix needs.

**Q8 — `promote`: concur — `(Cell, Opt<Int>) → Opt<MicroVersion>`.** Verified end-to-end:
`zigzag::promote` returns `std::optional<Promoted>` with no error channel
(`apps/common/xanadu/zigzag/arena_manifold.hpp:955`), the host returns the version string or empty
output (`vortex_stdlib.cpp:3159-3169`, `:8037`), and the VM maps empty host output to `noneCell`
(`vortex_vm.cpp:2283-2288`) — value-or-none is exact, so `Result`/`ZigzagError` has nothing to
carry. Payload-exactness holds because a MicroVersion's runtime representation is the version
string; `Opt` supplies both failure disciplines. Two implementation notes the doc already half-
records: the host reads `toInt64(args[1]) > 0` for the budget (`vortex_stdlib.cpp:3161-3164`), so
the `Opt<Int>` marshal must encode `none` as non-positive explicitly; and per MINOR 5, "that string"
should be pinned to bare `str()` (the form every `#HYPER_*` op emits) with `"@…"` demoted to
parse-time surface syntax — which is also the fix MAJOR 1 needs.

**Q9 — `let`-promotion: concur — verify before assuming.** `compatible()` admits `T → Opt<T>` and
the guide documents it (`docs/vagent-user-guide.md:328-331`), while the `Let` arm `requireSame`s
scalar heads (`compiler.cpp:1226-1231`) — a check-pass/compile-refuse in the `byte_at` class.
Sequencing note the doc implies but should state: `Opt`'s runtime representation can only be
verified once `Some(v)` constructor expressions exist (Phase-1 item, lines 392–395) — there is
currently no in-language way to produce the `Some` side to test against — so item order is
ctor-expressions → runtime-rep verification → `requireSame` relax-or-remove.

VERDICT: NOT CONVERGED
