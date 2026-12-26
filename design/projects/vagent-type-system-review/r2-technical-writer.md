# Round 2 critique: Technical Writer — clarity, consistency, citations

Document under review: `design/vagent-type-system-rationalization.md`.

Paths below are relative to the repo root. Tally: 0 BLOCKING, 2 MAJOR, 5 MINOR.

Verification performed: `mdl` passes on the document under review; `mdformat --check` passes only
*without* the Makefile's extension/wrap flags — with the real CI flag set
(`--extensions gfm --extensions dollarmath --extensions frontmatter --wrap 100`) it fails on §2.1's
grammar paragraph (MINOR-5). ~40 `file:line` citations re-verified against the worktree; every §7
disposition cross-checked against `r1-disposition.md`; §7.4 question count confirmed at eight.

## Status of previous BLOCKING/MAJOR findings (Rounds 2+ only)

R1 was free-form (16 numbered errors, no BLOCKING/MAJOR labels). Status of the substantive items:

- R1-1 (§2.4 numbering broken): **RESOLVED** — catalog regrouped into lettered groups A–G; no
  numeric cross-references exist to break.
- R1-2 (`ZigzagError` "zero doc presence" false): **OPEN** — still asserted at §2.4C and re-asserted
  in the new §7.2 item 4. Reported as MAJOR-1 below.
- R1-3 (tuple-let overclaim): **RESOLVED** — now correctly conditioned on subpattern refutability
  (`checker.cpp:41-57`, `2660-2680` verified).
- R1-4 (`|` citation covers only branch tail): **OPEN (residual)** — still `checker.cpp:2484-2491`;
  actual block is 2471–2493 with `return left` at 2492. Folded into MINOR-1.
- R1-5 (Map-literals citation): **RESOLVED** — now `checker.cpp:886-890` + `2747-2790`, both
  verified.
- R1-6 (missing citations): **PARTLY** — §2.4G and all §7.2 items are now well-cited; §2.2's four
  bullets and several §2.4 items remain uncited. Folded into MINOR-2.
- R1-7 (`CellList` gap): **RESOLVED** — §2.4G bullet + §7.2 coherence fix, `compiler.cpp:58-60`
  verified.
- R1-8 (terminology overload): **PARTLY** — "phantom" reconciled via §7.3 invariant; "Parameterics",
  "(unspellable)", sentinel-value distinction residual. Folded into MINOR-4.
- R1-9 (`any`/`<any>` wildcard asymmetry): **RESOLVED** — §7.2 item 6 now states only `"<any>"`
  wildcards (`checker.cpp:756`; `any = named("<any>")` at `checker.cpp:75` verified).
- R1-10 (stale `Code<T>` comment unremarked): **RESOLVED** — §2.4G bullet + §7.2 coherence fix;
  `compatible()`'s argument recursion at `checker.cpp:782-786` confirms covariance, comment at
  `776-778` is indeed stale.
- R1-11 (T3 had no direction): **RESOLVED** — tension→direction map added at §4 head; T3 → D3/Stage
  6\.
- R1-12 (D1 pre-judges §5b): **OPEN (residual)** — §4 D1 still says "Fix only the bugs". MINOR-4.
- R1-13 (evidence citation wrong): **RESOLVED** — `findings.md` committed and correctly cited.
- R1-14 (undefined jargon): **PARTLY** — `context.result`, `ground-terms`, `zz.`, R1 schema all
  glossed and verified; "Stage 6", "G21", "goal-directed", "StagedDriver", "§1 status table" remain.
  MINOR-3.
- R1-15 ("Unused in tree" absolute): **OPEN (residual)** — §2.4A unchanged. MINOR-4.
- R1-16 (minor wording): **PARTLY** — §1 "`Any`" and "Parameterics" remain; §1 status-table header
  deferred acceptably for a draft. MINOR-4.

## BLOCKING

None.

## MAJOR

### 1. (§2.4C line 92, §7.2 item 4 line 279) `ZigzagError` "zero doc presence" is false

Full title: `ZigzagError` doc-presence claim contradicts the spec that spells it; r1 error unfixed
and re-asserted in new §7.2 text

**Problem:** Two places assert `ZigzagError` has "zero doc presence". The claim is false: the type
name is spelled in the canonical spec's `std:zigzag` signature block and used throughout the
metacircular residual doc. This matters beyond wording — §7.2 item 4 leverages "zero doc presence"
to argue `ZigzagError` "should be unspellable," but the spec's own §10.4 signature
(`Result<MicroVersion, ZigzagError>`) spells it, so unspellability would create a spec/code
divergence in the opposite direction — exactly the kind of divergence this document says is "itself
a finding" (line 9). R1 flagged this exact error; the disposition's amendment list does not record
it as fixed, and the newly added §7.2 item 4 repeats it.

**Evidence:**

- Doc: "`ZigzagError` — appears only as `promote`'s `Result` error parameter; not in the user guide,
  zero doc presence." (§2.4C, lines 91–92)
- Doc: "`ZigzagError` is user-spellable with zero doc presence (`checker.cpp:853-856`)" (§7.2
  Phase-1 item 4, line 279)
- Reality: `design/vagent-agent-language.md:2158` —
  `def promote(root: Cell, budget: Opt<Int>): Result<MicroVersion, ZigzagError>` (spec §10.4);
  `design/vagent-metacircular-missing-features.md:147, 239–247, 266–271` — `ZigzagError` used across
  the proposed `std:zigzag` signature table. Zero hits in `docs/` is true but is a weaker claim than
  "zero doc presence."

**Fix:** Replace "zero doc presence" with the accurate claim: "absent from the user guide; spelled
in spec §10.4 (`vagent-agent-language.md:2158`) and the metacircular residual doc." Then re-examine
item 4's recommendation: "unspellable" should be restated as "keep it out of *new* spellings until
`promote` resolves" or the spec signature must be amended in the same change — pick one and say
which doc moves.

### 2. (§7.2 vs §2.4E/§7.4-Q7) Comparison typing: "Deliberate" AND "Contested"

Full title: §7.2 deliberate list was not updated when comparison typing moved to open questions —
same carve-out carries contradictory statuses

**Problem:** The same carve-out carries two contradictory statuses. §2.4E marks it "Contested …
Ruled on in §7.4"; §7.4-Q7 says "R2 must rule: keep-and- document, refuse comparisons in value
position, or change inference to `Bool`." But §7.2's "Deliberate — document, don't change" list
still contains it verbatim with "Doc fix: one §8.7 line, not semantics." The disposition
(`r1-disposition.md` §2.3) explicitly states the item was "Moved to §7.4 open questions for Round-2
ruling **rather than silently kept as deliberate**" — the deliberate-list entry is the "silently
kept" residue. An implementer reading §7.2 top-down would classify comparison typing as settled and
skip the ruling; one reading §7.4 would treat it as open. Two of Q7's three options ("refuse in
value position", "change inference to `Bool`") are *not* "document, don't change," so the lists
cannot both be right.

**Evidence:**

- Doc §7.2, under header "Deliberate — document, don't change:" (line 309): "- Comparisons yield
  right operand's type; `&`→right, `|`→left-anchored, `++` on Str+List — spec'd goal-directed typing
  (§8.2, user guide:492-499). Doc fix: one §8.7 line, not semantics." (lines 311–312)
- Doc §2.4E (lines 113–117): "Contested: the VM emits `Bool` unconditionally
  (`vortex_vm.cpp:714-789`) … Ruled on in §7.4 (comparison-typing question)."
- Doc §7.4-Q7 (lines 399–403): "R2 must rule: keep-and-document, refuse comparisons in value
  position, or change inference to `Bool`."
- `r1-disposition.md` §2.3: "Moved to §7.4 open questions for Round-2 ruling rather than silently
  kept as deliberate."

**Fix:** Remove the comparison bullet from the "Deliberate — document, don't change" list (or
annotate it "(contested — pending §7.4-Q7)"). If the intent is "status quo pending ruling," say so
in the header: e.g., split the list into "Deliberate — document, don't change" and "Contested — see
§7.4-Q6/Q7." Cost: one-line edit; refuses nothing — the §2.4E contested note and Q7 already carry
the correct status.

## MINOR

1. **MINOR-1 — residual citation imprecision (r1-flagged, unfixed).** §2.4E `|`→left-anchored cites
   `checker.cpp:2484-2491`, but the `|` block runs 2471–2493 and the load-bearing `return left` is
   at 2492 — outside the range (verified: `if (expression.text == "|")` at 2471, `return left` at
   2492). §2.4D cites promote at `checker.cpp:1243-1246`, which captures `int_of` and clips the
   signature's argument/result lines (actual block 1245–1248; §7.2's `1245-48` is correct —
   reconcile the two). §2.4E comparisons cite `2498-2512`; the `comparison()` block opens at 2497.
   None invert a claim; all are adjacent-line misses.
1. **MINOR-2 — residual uncited claims.** §2.2's Variance (`compatible()` → `checker.cpp:754-788`),
   literal inference (`2882-2892`), Sentinels (mint sites ~`73-76`), and `signaturesEquivalent`
   (`144-153`) bullets still lack the cites r1 specified; §2.4 items `code"…"` (~`3226-3321`),
   `cells"…"` (~`2893-2908`), `std:meta make_cell(any)` (`1306` — verified), `checker.vagent` drift
   (`stdlib/checker.vagent:34-58` vs `checker.cpp:158-170` — both verified: 24 vs 29 names, inverted
   `Cell` arm at `checker.vagent:138-143`), and phantom surfaces remain uncited. §2.4G and §7.2 are
   now well-cited; finish the job in §2.2/§2.4 for consistency.
1. **MINOR-3 — undefined cross-references for a fresh reader.** "Stage 6" is used five times (lines
   190, 241, 256, 336, 396) but defined only in
   `design/vagent-metacircular-compiler-implementation.md:230, 2310` ("Checker-in-Language
   (`checker.vagent`)") — add the pointer. "G21 drift bound" (lines 339, 384) is review-internal
   shorthand with no definition anywhere in `design/` or the skill file — gloss it ("the self-host
   drift gate") or cite its source. §7.3's "Phantom/deferred discipline (§1 status table)" is
   ambiguous: this document's §1 ("Why now") has no status table; the spec's does
   (`vagent-agent-language.md` header table) — write "spec §1 status table." Also still unglossed at
   first use: "goal-directed" (~line 114; §8.2 is cited only at line 312) and "`StagedDriver`" (line
   223).
1. **MINOR-4 — residual r1 wording items.** "**Parameterics**" (line 42) — spec/docs say
   "parameterized." "Unused in tree" (§2.4A, line 74) — still the absolute claim r1 asked to soften
   to "no occurrences found in the tree." §1's "`Cell` looked like `Any`" (line 16) now actively
   collides with §7.4-Q1's spellable-`Any` question — write "an `any` type." §4 D1's "Fix only the
   bugs (promote, Option, reserved names, shadow list)" (line 195) still pre-judges §5(b) — write
   "items adjudicated as bugs (candidates: …)." §2.2's "Sentinels (unspellable)" (line 46) still
   overclaims — `<none>` is reachable via the `none` literal (noted parenthetically) and `any`
   collides with a builtin function name; tighten to "unspellable as type names in source."
1. **MINOR-5 — fails the project's `make format-check` mdformat gate.** With the Makefile's
   `MDFORMAT_FLAGS` (`gfm`/`dollarmath`/`frontmatter` extensions plus `--wrap 100`), the document is
   *not* formatted: lines 32–35 (§2.1's grammar production plus the `` | `'MicroVersion'` … ``
   continuation) get reflowed — the leading `|` on line 33 renders as a literal pipe in prose and
   the paragraph isn't at mdformat's canonical wrap. (`mdl` passes; bare `mdformat --check` without
   the extension flags passes too — only the CI flag set catches it.) Fix: let `make format` reflow
   the paragraph, or wrap lines 32–34 in a `text` fence (the r1 recommendation), which also removes
   the stray pipe. The §7.1 table's 104-char rows are mdformat-clean; not an issue.

## Open-question rulings

*From the clarity/completeness standpoint only — domain merits belong to the other critics.
"Well-posed" below means an implementer could act on the ruling without further specification.*

**Q1 — Spellable `Any`.** Adequately posed: two concrete options (alias the `<any>` sentinel vs keep
it internal) with the relevant trade-offs already in the Phase-2 paragraph (bidirectional gradual
wildcard, not a proper top; SARL's no-accretion caution). To be maximally actionable the ruling
should name its decision criterion — e.g., "spellable iff a named in-language consumer exists and
the surface stays inside the G21 mirror bound" — rather than leaving "yes/no" unmotivated. Minor
wording dependency: §1's "looked like `Any`" (MINOR-4) should be fixed first so the question doesn't
collide with earlier prose.

**Q2 — `cast_cell<T>`.** Well-posed: Phase 2 already specifies the candidate
(`cast_cell<T>(c): Opt<T>`, the checked `fromDynamic` analog) and the alternative (`Opt`-returning
`follow`-style verbs) is concrete and shipped. An implementer can act — either specify the verb
(failure = `none`; cell→typed narrowing needs a defined validity rule) or document why `follow`
suffices. One completeness gap: the question doesn't bound `T` (any checkable type? scalars only?
user records?). The ruling should either bound `T` or explicitly defer bounding to Phase-2 design.

**Q3 — `Result` promotion vs restriction.** Well-posed but conflates two decision levels. Phase-1
item 11 already forces an either/or on `Ok`/`Err` ctor-*patterns* vs host-internal restriction,
while D4b (non-parametric closed enums) is Phase-3-gated on a real consumer. As phrased ("promote to
full sum (D4b) or restrict to host signatures + add `Ok`/`Err` ctor-patterns only?") the question
merges a near-term fix with a gated direction. A cleaner ruling separates them: "do `Ok`/`Err`
patterns land in Phase 1 regardless?" and "does `Result` ever become a value-position sum (D4b
gate)?" An implementer can still act, but should say which half the ruling answers.

**Q4 — `lowerable()` placement.** The weakest-posed of the eight: §7.2's coherence fix already
specifies "checker-side `lowerable(Type) -> Bool` mirroring `scalarType`" (lines 322–324) and §4-D2
says "a `lowerable` predicate the checker can query" (lines 199–201) — the document pre-answers its
own open question. An implementer cannot tell whether Phase 1 builds the predicate now or waits for
this ruling. Fix by marking the Phase-1 text provisional (predicate placement per §7.4-Q4) or
narrowing Q4 to API-shape detail (queryable function vs spec-marked signature attribute).

**Q5 — Type-as-data encoding.** Well-posed and the best-deadlined of the set: two concrete encodings
(`typeName()`-string round-trip via `parseTypeString`, `r1_ast.cpp:24-57` — verified — vs a
canonical `name`+`args` cell schema), a forcing function (§7.2 item 8: the `checker.vagent` port
needs it), and a deadline (before Stage 6 checker-in-language work). The only gap is the undefined
"Stage 6" itself (MINOR-3); once pointed at `vagent-metacircular-compiler-implementation.md`'s Stage
6, an implementer can spec either encoding.

**Q6 — `for`/`deliveryTarget` `Opt`-peeling.** Well-posed and the easiest: both behaviors are
precisely cited and verified (`checker.cpp:2986-3000` peels none; `796-813` peels all `Opt` layers
and accepts `T`/`[T]`/`List<Opt<T>>`). The question is purely documentation framing. Recommend the
ruling state the spec §8.7 wording explicitly: "two deliberate rules" is only defensible if the
element-type vs recipient-shape rationale is written into the spec, else "one documented rule"
invites a false unification later.

**Q7 — Comparison operand typing.** The question itself is well-posed — three options, evidence
verified (`vortex_vm.cpp:714-789` emits `Bool` for all six comparison opcodes; checker infers the
right operand's type at `checker.cpp:2497-2513`). Two clarity gaps: (a) the document contradicts the
question's openness by keeping the item under §7.2 "Deliberate — document, don't change" (MAJOR-2);
(b) the option "refuse comparisons in value position" treads on §7.3's goal-directed invariant and
spec'd semantics (`vagent-agent-language.md` §8.2; `docs/vagent-user-guide.md:492-499` — "A
comparison succeeds with its right operand"), but the question doesn't flag that choosing it
requires amending spec §8.2/§8.7 *and* arguably §7.3. The ruling should state that cost explicitly
for each option.

**Q8 — `promote` coherent signature.** Well-posed: three concrete candidates with provenance, and
Phase-1 item 2 already frames the work correctly as three-way alignment (signature + lowering + host
impl — all three verified mismatched: checker `Result<MicroVersion, ZigzagError>` at
`checker.cpp:1245-1248`, compiler `#ZZ_PROMOTE → Cell` arity 1 at `compiler.cpp:359`/`447`/
`materialize.cpp:536`, host `optional<string>` at `vortex_stdlib.cpp:3159-3169` with a 2-input
binding at `6727-6738`). Completeness caveat: "three candidates on the table" is not exhaustive —
`design/vagent-metacircular-missing-features.md:239-244, 266-271` floats
`Result<Str, ZigzagError>`-flavored signatures across the `std:zigzag` surface including `promote`,
a Result-returning variant worth folding into candidate 1's design space before ruling. Also note
the interaction with MAJOR-1/§7.2 item 4: candidate 1 keeps `ZigzagError` in a spec-spelled
signature, so "unspellable" and candidate 1 must be reconciled in the same ruling. An implementer
can act once those two doc-internal issues are fixed.

VERDICT: NOT CONVERGED
